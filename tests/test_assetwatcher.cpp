// Tests for noticing that an asset changed on disk.
//
// The engine watched exactly one file - the script plugin - and could not have
// watched any others, because the GPU registries had no way to un-cache
// anything. Editing a texture meant restarting the editor.
//
// Two behaviours here are easy to get wrong in opposite directions: firing for
// files that have not changed (a watcher that reloads everything once at
// startup looks identical to one that is broken), and not firing for files that
// have (which is the whole feature).
//
// S31 added a third: what it COSTS. The watcher takes a clock and a stat function, so the cases below that count stats run
// on a fake disk and a fake clock and assert numbers, not impressions; the cases that were here before run on the real file
// system with only the clock faked, so the default stat function (write time and size) is still what they exercise.

#include "TestHarness.hpp"
#include "core/WeaponEffects.hpp"
#include "core/AssetDatabase.hpp"
#include "core/AnimationGraphSystem.hpp"
#include "core/RagdollSystem.hpp"
#include "core/AssetRefs.hpp"
#include "core/AssetReload.hpp"
#include "core/AssetRepointer.hpp"
#include "core/AssetWatcher.hpp"
#include "core/Beam.hpp"
#include "core/Components.hpp"
#include "core/Decals.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/Log.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SoundCue.hpp"
#include "editor/EditorLayer.hpp"
#include "renderer/EnvironmentSlots.hpp"

#include "imgui.h"
#include "imgui_internal.h"   // SetActiveID: an active widget with no button held

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

namespace fs = std::filesystem;

// Every file of a case lives in a folder of its own under the system's temporary folder, never in the working directory (the suite runs from the repository root).
fs::path scratchFolder(const char* name) {
    const fs::path folder = fs::temp_directory_path() / "supersonic_test_assetwatcher" / name;
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    return folder;
}

void write(const std::string& path, const char* contents) {
    std::ofstream f(path, std::ios::trunc);
    f << contents;
}

// Filesystem timestamps are coarse - on some filesystems 1s, on NTFS ~100ns but
// with a lazily-updated cache. Two writes inside the same tick are
// indistinguishable, so a test that depends on a CHANGE needs the second write to
// LOOK later than the first.
//
// This used to sleep for 1.1 seconds before every edit, which was nearly all of
// this suite's run time and most of the whole test run's. The watcher compares write
// times and sizes, so what it needs is a write time that differs, and setting
// one is exact where waiting for the clock is only likely: the edit is written, then
// its write time is put two seconds after the file's previous one.
void writeAsALaterEdit(const std::string& path, const char* contents) {
    std::error_code ec;
    const auto before = fs::last_write_time(path, ec);
    write(path, contents);
    if (!ec) fs::last_write_time(path, before + std::chrono::seconds(2), ec);
}

// A watcher on a clock the test moves, with a fake disk it can ask about instead of the real one. `realFiles` leaves the default stat function in place (the
// cases that write real files), and the clock is faked either way: a case that waited for real time would be slow and, worse, would not be the same case twice.
constexpr double kFrame = 1.0 / 64.0;   // a power of two, so adding it up is exact and a case's times are the same on every compiler

struct Rig {
    double now{100.0};
    std::map<std::string, AssetStat> files;                  // the fake disk; a path not in it cannot be stat'ed
    std::map<std::string, std::vector<double>> looks;        // when each path was stat'ed
    std::function<void(const std::string&)> beforeStat;      // runs at the start of a stat: a writer that is still writing
    std::vector<std::string> fired;
    std::vector<double> firedAt;
    AssetWatcher watcher;

    explicit Rig(bool realFiles = false, AssetWatcher::Options options = {}) : watcher(options) {
        watcher.SetClock([this] { return now; });
        if (!realFiles) {
            watcher.SetStatFunction([this](const std::string& path, AssetStat& out) {
                looks[path].push_back(now);
                if (beforeStat) beforeStat(path);
                const auto it = files.find(path);
                if (it == files.end()) return false;
                out = it->second;
                return true;
            });
        }
        watcher.SetCallback([this](const std::string& path) {
            fired.push_back(path);
            firedAt.push_back(now);
        });
    }

    // One frame: the clock moves and the watcher is polled. Returns how many it fired.
    size_t frame(double dt = kFrame) {
        now += dt;
        return watcher.Poll();
    }
    // Frames for `seconds`; how many files fired in all.
    size_t runFor(double seconds, double dt = kFrame) {
        size_t total = 0;
        const double end = now + seconds;
        while (now < end - 1e-9) total += frame(dt);
        return total;
    }
    size_t looksOf(const std::string& path) const {
        const auto it = looks.find(path);
        return it == looks.end() ? 0 : it->second.size();
    }
    // Frames until the watcher has looked at `path` once more than it had, for at most `seconds`: the frame that SAW a change, as opposed to the one that acted on it.
    bool frameUntilLooked(const std::string& path, double seconds = 6.0) {
        const size_t before = looksOf(path);
        const double end = now + seconds;
        while (now < end && looksOf(path) == before) frame();
        return looksOf(path) > before;
    }
};

std::string pathN(int i) { return "assets/textures/t" + std::to_string(i) + ".png"; }

} // namespace

// ---- The cost model (S31 step 1) ------------------------------------------------------------------------------------------------------------------------

static void testTheOptionsAreTheDocumentedDefaults() {
    const AssetWatcher::Options options;
    CHECK_NEAR(static_cast<float>(options.interval), 0.25f);
    CHECK_NEAR(static_cast<float>(options.settleInterval), 0.1f);
    CHECK_NEAR(static_cast<float>(options.maxBackoff), 4.0f);
    AssetWatcher watcher;
    CHECK_NEAR(static_cast<float>(watcher.GetOptions().interval), 0.25f);
    AssetWatcher::Options other;
    other.interval = 1.0;
    watcher.SetOptions(other);
    CHECK_NEAR(static_cast<float>(watcher.GetOptions().interval), 1.0f);
}

static void testThePureArithmeticOfTheCostModelHoldsItsBits() {
    // The phase of the n-th path: frac(n * 0.6180339887498949), and any run of them is spread over the interval as evenly as numbers can be.
    CHECK_MSG(AssetWatcher::PhaseOfNthWatch(0) == 0.0, "the zeroth is the start");
    CHECK_MSG(AssetWatcher::PhaseOfNthWatch(1) == 0.6180339887498949, "the first is the golden fraction itself");
    CHECK_MSG(std::abs(AssetWatcher::PhaseOfNthWatch(2) - 0.2360679774997898) < 1e-15, "the second is the next multiple, taken mod 1");
    CHECK_MSG(std::abs(AssetWatcher::PhaseOfNthWatch(3) - 0.8541019662496847) < 1e-15, "and the third");
    std::vector<size_t> sixteenths(16, 0);
    bool inside = true;
    for (uint64_t n = 1; n <= 1000; ++n) {
        const double phase = AssetWatcher::PhaseOfNthWatch(n);
        inside = inside && phase >= 0.0 && phase < 1.0;
        if (phase >= 0.0 && phase < 1.0) ++sixteenths[static_cast<size_t>(phase * 16.0)];
    }
    CHECK_MSG(inside, "every phase is in [0, 1)");
    bool even = true;
    for (size_t count : sixteenths) even = even && count >= 61 && count <= 64;
    CHECK_MSG(even, "a thousand paths put 62 or 63 (61 to 64) in each sixteenth of the interval");

    // The back-off: the interval doubled for each failure in a row, to the ceiling, and never below the interval.
    const AssetWatcher::Options defaults;
    const double expected[] = {0.25, 0.5, 1.0, 2.0, 4.0, 4.0, 4.0};
    for (uint32_t failures = 0; failures < 7; ++failures)
        CHECK_MSG(AssetWatcher::Backoff(defaults, failures) == expected[failures], "failures " + std::to_string(failures) + ": " + std::to_string(AssetWatcher::Backoff(defaults, failures)));
    CHECK_MSG(AssetWatcher::Backoff(defaults, 4000000000u) == 4.0, "and a path that has failed for a year waits what a path that failed six times does");
    AssetWatcher::Options oddCeiling = defaults;
    oddCeiling.maxBackoff = 3.0;
    CHECK_MSG(AssetWatcher::Backoff(oddCeiling, 4) == 3.0 && AssetWatcher::Backoff(oddCeiling, 3) == 2.0, "a ceiling between two doublings is where it stops");
    AssetWatcher::Options underTheInterval = defaults;
    underTheInterval.maxBackoff = 0.1;
    CHECK_MSG(AssetWatcher::Backoff(underTheInterval, 0) == 0.25 && AssetWatcher::Backoff(underTheInterval, 9) == 0.25, "a ceiling under the interval is the interval");
    AssetWatcher::Options everyPoll = defaults;
    everyPoll.interval = 0.0;
    CHECK_MSG(AssetWatcher::Backoff(everyPoll, 0) == 0.0 && AssetWatcher::Backoff(everyPoll, 4000000000u) == 0.0, "an interval of 0 has no back-off");
    {
        // The loop of four billion turns gives the same answer, only seconds later (a 0 doubled stays 0: five seconds at 3 GHz, more anywhere slower), so the answer cannot
        // tell it from the guarded one; the time can. A bound of a whole second is some six orders of magnitude over the guarded call's.
        const auto began = std::chrono::steady_clock::now();
        const double wait = AssetWatcher::Backoff(everyPoll, 4000000000u);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        CHECK_MSG(wait == 0.0 && seconds < 1.0, "an interval of 0 is not a loop of four billion turns: it took " + std::to_string(seconds) + " s");
    }

    // The next of a path's own times after now.
    CHECK_MSG(AssetWatcher::NextRegular(100.0, 0.25, 100.1) == 100.25, "the next place after a look soon after the last");
    CHECK_MSG(AssetWatcher::NextRegular(100.0, 0.25, 100.25) == 100.5, "a look exactly on a place is followed by the next one, not the same");
    CHECK_MSG(AssetWatcher::NextRegular(100.0, 0.25, 100.3) == 100.5, "a look between two");
    CHECK_MSG(AssetWatcher::NextRegular(100.0, 0.25, 1000.1) == 1000.25, "a hitch of fifteen minutes lands on a place of its own, not 0.25 s after the late look");
    CHECK_MSG(AssetWatcher::NextRegular(100.0, 0.25, 99.0) == 99.25, "the places run both ways from the origin");
    CHECK_MSG(AssetWatcher::NextRegular(100.0, 0.0, 100.3) == 100.3 && AssetWatcher::NextRegular(100.0, -1.0, 100.3) == 100.3, "an interval of 0 or less is a look at every poll");
    // Rounding: where the quotient of (now - origin) by a non-binary interval comes out just under the whole number it should be, the product lands ON now, and the place
    // must still be after it. Each of these (origin, interval, now) is a real case found by search: without the last line of the function it answers `now`.
    struct Rounded { double origin, interval, now; };
    const Rounded rounded[] = {{101.18447048926951, 0.3, 160.5844704892695}, {101.30093705098716, 0.1, 130.00093705098715}, {100.72198900038107, 0.05, 213.62198900038106}};
    for (const Rounded& c : rounded) {
        const double next = AssetWatcher::NextRegular(c.origin, c.interval, c.now);
        CHECK_MSG(next > c.now && next <= c.now + c.interval * 1.0000001, "the place after " + std::to_string(c.now) + " is after it, and no more than an interval on: " + std::to_string(next));
    }
}

static void testAThousandPathsCostAboutASixteenthOfThemAFrame() {
    // 16 frames to an interval (a quarter of a second at 64 frames a second), 1,000 paths: each frame looks at 61 to 64 of them, never at 1,000 and never at
    // none after the first interval, and every 16 frames look at each path exactly once.
    Rig rig;
    for (int i = 0; i < 1000; ++i) {
        rig.files[pathN(i)] = {1000 + i, 4096};
        rig.watcher.Watch(pathN(i));
    }
    CHECK_EQ(rig.watcher.WatchedCount(), size_t{1000});
    CHECK_EQ(rig.watcher.TotalStats(), uint64_t{1000});   // Watch reads each path once, to know what was there

    std::vector<size_t> perFrame;
    for (int f = 0; f < 16 * 12; ++f) {
        rig.frame();
        perFrame.push_back(rig.watcher.LastPollStats());
    }

    // The files were just looked at when they were watched: the first interval is quiet.
    size_t firstInterval = 0;
    for (int f = 0; f < 16; ++f) firstInterval += perFrame[f];
    CHECK_MSG(firstInterval == 0, "nothing is looked at in the first interval: " + std::to_string(firstInterval));

    size_t lowest = 1000, highest = 0;
    for (size_t f = 16; f < perFrame.size(); ++f) {
        lowest = std::min(lowest, perFrame[f]);
        highest = std::max(highest, perFrame[f]);
    }
    CHECK_MSG(lowest >= 61 && highest <= 64, "per frame " + std::to_string(lowest) + " to " + std::to_string(highest) + ", expected 61 to 64");

    // Every window of 16 frames looks at every path once. That is what "an interval" means, and what the card means by 1,000 a window.
    size_t worstWindow = 1000, bestWindow = 0;
    for (size_t start = 16; start + 16 <= perFrame.size(); ++start) {
        size_t sum = 0;
        for (size_t f = start; f < start + 16; ++f) sum += perFrame[f];
        worstWindow = std::min(worstWindow, sum);
        bestWindow = std::max(bestWindow, sum);
    }
    CHECK_MSG(worstWindow == 1000 && bestWindow == 1000, "a window of 16 frames looks at 1000 paths, got " + std::to_string(worstWindow) + " to " + std::to_string(bestWindow));
    CHECK_EQ(rig.watcher.TotalStats(), uint64_t{1000 + 1000 * 11});   // frames 16..191: eleven windows

    // A path is looked at once in 16 frames, not once in 15 or 17.
    const std::vector<double>& one = rig.looks[pathN(500)];
    bool evenly = one.size() > 4;
    for (size_t i = 2; i < one.size(); ++i) evenly = evenly && std::abs((one[i] - one[i - 1]) - 0.25) < 1e-9;
    CHECK_MSG(evenly, "one path is looked at every quarter second");

    // The interval 0 of the poll this class was: every path, every poll.
    AssetWatcher::Options legacy;
    legacy.interval = 0.0;
    legacy.settleInterval = 0.0;
    Rig every(false, legacy);
    for (int i = 0; i < 1000; ++i) {
        every.files[pathN(i)] = {1000 + i, 4096};
        every.watcher.Watch(pathN(i));
    }
    for (int f = 0; f < 5; ++f) {
        every.frame();
        CHECK_MSG(every.watcher.LastPollStats() == 1000, "interval 0 looks at every path every poll");
    }
}

static void testAHitchDoesNotPutEveryPathOnOneFrameAgain() {
    Rig rig;
    for (int i = 0; i < 1000; ++i) {
        rig.files[pathN(i)] = {1000 + i, 4096};
        rig.watcher.Watch(pathN(i));
    }
    rig.runFor(2.0);
    // A three second freeze (a breakpoint, a loading screen): every path is late, and all of them are looked at on the frame that ends it.
    rig.frame(3.0);
    CHECK_EQ(rig.watcher.LastPollStats(), size_t{1000});
    // After that the paths go back to their own places in the interval, not to the one frame that was late.
    size_t lowest = 1000, highest = 0;
    for (int f = 0; f < 32; ++f) {
        rig.frame();
        lowest = std::min(lowest, rig.watcher.LastPollStats());
        highest = std::max(highest, rig.watcher.LastPollStats());
    }
    CHECK_MSG(lowest >= 61 && highest <= 64, "after a hitch per frame " + std::to_string(lowest) + " to " + std::to_string(highest));
}

static void testAPathThatNeverStatsBacksOffExponentially() {
    // A texture key that is not a file ("penumbra:variant:path") can never be stat'ed. It used to be tried again on every frame for ever.
    Rig rig;
    const std::string key = "penumbra:wolf:body";
    rig.watcher.Watch(key);   // the file system has no such file
    rig.runFor(60.0);

    const std::vector<double>& at = rig.looks[key];
    // looks[0] is Watch's own. The gaps between the looks of Poll: the first is the interval and its place in it (0.25 to 0.5 s); then the interval doubles
    // with each failure: 0.5, 1, 2, 4, and the cap holds at 4.
    CHECK_MSG(at.size() >= 10, "looks recorded: " + std::to_string(at.size()));
    std::string gaps;
    bool shape = at.size() >= 10;
    for (size_t i = 2; i < at.size() && i < 12; ++i) {
        const double gap = at[i] - at[i - 1];
        gaps += std::to_string(gap) + " ";
        const double expected = i == 2 ? 0.5 : (i == 3 ? 1.0 : (i == 4 ? 2.0 : 4.0));
        shape = shape && std::abs(gap - expected) < 1e-9;
    }
    CHECK_MSG(shape, "the gaps between looks double to the cap: " + gaps);
    CHECK_MSG(at.size() < 25, "sixty seconds cost " + std::to_string(at.size()) + " stats, not the 240 of an interval a look");

    // Stats per four seconds FALL, and settle at one.
    std::vector<size_t> perWindow(15, 0);
    for (size_t i = 1; i < at.size(); ++i) {
        const size_t window = static_cast<size_t>((at[i] - 100.0) / 4.0);
        if (window < perWindow.size()) ++perWindow[window];
    }
    bool falls = perWindow[0] > perWindow[3];
    for (size_t w = 1; w < perWindow.size(); ++w) falls = falls && perWindow[w] <= perWindow[w - 1];
    CHECK_MSG(falls && perWindow[0] >= 3 && perWindow[14] == 1, "stats per four seconds: " + std::to_string(perWindow[0]) + ", " + std::to_string(perWindow[1]) + ", " +
                                                                    std::to_string(perWindow[2]) + " ... " + std::to_string(perWindow[14]));
    CHECK_EQ(rig.fired.size(), size_t{0});
}

static void testAReappearingFileStillFiresWithinTheBackedOffInterval() {
    Rig rig;
    const std::string path = "assets/models/late.gltf";
    rig.watcher.Watch(path);
    rig.runFor(30.0);   // long enough to be at the cap
    CHECK_EQ(rig.fired.size(), size_t{0});

    const double appeared = rig.now;
    rig.files[path] = {5000, 2048};
    rig.runFor(6.0);
    CHECK_EQ(rig.fired.size(), size_t{1});
    // Seen at the next look (at most the cap away), settled one delay later, and not earlier than that.
    const AssetWatcher::Options options;
    const double latency = rig.firedAt.empty() ? 1e9 : rig.firedAt[0] - appeared;
    CHECK_MSG(latency <= options.maxBackoff + options.settleInterval + 2 * kFrame, "fired " + std::to_string(latency) + " s after the file appeared");
    CHECK_MSG(latency >= options.settleInterval - 1e-9, "never before a settle delay: " + std::to_string(latency));
    // And the path is back on the regular interval.
    const size_t before = rig.looksOf(path);
    rig.runFor(2.0);
    CHECK_MSG(rig.looksOf(path) - before >= 7 && rig.looksOf(path) - before <= 9, "back to a look every quarter second: " + std::to_string(rig.looksOf(path) - before) + " in 2 s");
}

static void testABackOffNeverPassesTheCeilingOrUndercutsTheInterval() {
    // The ceiling is a number of seconds and not a power of two times the interval: the doubling alone steps over it (0.25, 0.5, 1, 2, 4).
    {
        AssetWatcher::Options options;
        options.maxBackoff = 3.0;
        Rig rig(false, options);
        rig.watcher.Watch("virtual:key");
        rig.runFor(60.0);
        const std::vector<double>& at = rig.looks["virtual:key"];
        bool capped = at.size() > 10;
        std::string gaps;
        for (size_t i = at.size() < 5 ? 1 : at.size() - 4; i < at.size(); ++i) {
            gaps += std::to_string(at[i] - at[i - 1]) + " ";
            capped = capped && std::abs((at[i] - at[i - 1]) - 3.0) < 1e-9;
        }
        CHECK_MSG(capped, "a ceiling of 3 s holds at 3 s, not at the 4 s the next doubling would give: " + gaps);
    }
    // A ceiling below the interval is no reason to look more often than the interval on a path that cannot be looked at.
    {
        AssetWatcher::Options options;
        options.maxBackoff = 0.1;
        Rig rig(false, options);
        rig.watcher.Watch("virtual:key");
        rig.runFor(10.0);
        const std::vector<double>& at = rig.looks["virtual:key"];
        bool atTheInterval = at.size() > 20;
        std::string gaps;
        for (size_t i = at.size() < 5 ? 1 : at.size() - 4; i < at.size(); ++i) {
            gaps += std::to_string(at[i] - at[i - 1]) + " ";
            atTheInterval = atTheInterval && std::abs((at[i] - at[i - 1]) - options.interval) < 1e-9;
        }
        CHECK_MSG(atTheInterval, "a ceiling under the interval is the interval: " + gaps);
    }
}

static void testASuccessEndsABackOff() {
    // A path that was missing for long enough to be at the ceiling, and then came back and was reloaded, is on the regular interval again: if it goes missing
    // once more, the first wait is the short one and not the ceiling it had reached before.
    Rig rig;
    const std::string path = "assets/models/flaky.gltf";
    rig.watcher.Watch(path);
    rig.runFor(30.0);
    rig.files[path] = {5000, 2048};
    rig.runFor(6.0);
    CHECK_EQ(rig.fired.size(), size_t{1});

    rig.files.erase(path);
    const size_t before = rig.looks[path].size();
    rig.runFor(10.0);
    const std::vector<double>& at = rig.looks[path];
    CHECK_MSG(at.size() >= before + 4, "looked at again after it went: " + std::to_string(at.size() - before));
    if (at.size() >= before + 4) {
        // at[before] is the look that found it gone (the failure that starts the new back-off); the waits after it are 0.5, 1, 2, as for a path never seen before.
        const double first = at[before + 1] - at[before];
        const double second = at[before + 2] - at[before + 1];
        const double third = at[before + 3] - at[before + 2];
        CHECK_MSG(std::abs(first - 0.5) < 1e-9 && std::abs(second - 1.0) < 1e-9 && std::abs(third - 2.0) < 1e-9,
                  "the back-off starts over: " + std::to_string(first) + " " + std::to_string(second) + " " + std::to_string(third));
    }
}

static void testAnEditedFileFiresAfterOneIntervalAndASettleDelayAtMost() {
    Rig rig;
    rig.files["a.png"] = {1000, 10};
    rig.watcher.Watch("a.png");
    rig.runFor(1.0);
    CHECK_EQ(rig.fired.size(), size_t{0});
    const size_t quietLooks = rig.looksOf("a.png");

    const double edited = rig.now;
    rig.files["a.png"] = {1002, 14};
    rig.runFor(1.0);
    CHECK_EQ(rig.fired.size(), size_t{1});
    const AssetWatcher::Options options;
    const double latency = rig.firedAt.empty() ? 1e9 : rig.firedAt[0] - edited;
    CHECK_MSG(latency <= options.interval + options.settleInterval + 2 * kFrame, "an edit fires within an interval and a settle delay, took " + std::to_string(latency));
    // The edit cost two looks: the one that saw it and the one that saw it hold still.
    CHECK_MSG(rig.looksOf("a.png") - quietLooks >= 2, "looks since the edit: " + std::to_string(rig.looksOf("a.png") - quietLooks));
    // And it is adopted: nothing more fires.
    CHECK_EQ(rig.runFor(2.0), size_t{0});
}

static void testTheSweepPacerIsDueFirstEveryEighthAndOnRequest() {
    AssetSweepPacer pacer;
    std::string pattern;
    for (int frame = 0; frame < 20; ++frame) pattern += pacer.Due() ? 'S' : '.';
    // The first frame, then every eighth: nothing between, and not every frame as the sweep used to be.
    CHECK_MSG(pattern == "S.......S.......S...", pattern);

    // A request makes the next frame sweep and starts the count again: a scene load is not followed by a second sweep a frame later.
    pacer.Due();
    pacer.Request();
    pattern.clear();
    for (int frame = 0; frame < 10; ++frame) pattern += pacer.Due() ? 'S' : '.';
    CHECK_MSG(pattern == "S.......S.", pattern);
    // Asking twice before a frame is one sweep.
    pacer.Request();
    pacer.Request();
    CHECK(pacer.Due());
    CHECK(!pacer.Due());

    // Every frame for a pacer of one, and a pacer of none cannot divide by zero.
    AssetSweepPacer every(1);
    CHECK(every.Due() && every.Due() && every.Due());
    AssetSweepPacer none(0);
    CHECK(none.Due() && none.Due());
}

// ---- Settle detection (S31 step 2) ----------------------------------------------------------------------------------------------------------------------

static void testAFileStillBeingWrittenDoesNotFire() {
    Rig rig;
    rig.files["big.png"] = {1000, 100};
    rig.watcher.Watch("big.png");
    rig.runFor(1.0);

    // A writer that grows the file by 100 bytes before each of the next five looks, and then stops.
    int growsLeft = 5;
    rig.beforeStat = [&](const std::string& path) {
        if (path == "big.png" && growsLeft > 0) {
            --growsLeft;
            rig.files[path].size += 100;
            rig.files[path].writeTime += 1;
        }
    };
    const size_t looksBefore = rig.looksOf("big.png");
    size_t frames = 0;
    while (rig.fired.empty() && frames++ < 64 * 8) rig.frame();

    CHECK_EQ(rig.fired.size(), size_t{1});
    // Five looks saw it growing; the sixth saw the same as the fifth, and that is the first that may fire: not one of the five before it.
    CHECK_EQ(rig.looksOf("big.png") - looksBefore, size_t{6});
    {
        // And the looks of a file that is still moving are a settle interval apart, not one a frame: the wait is what lets a writer finish.
        const std::vector<double>& at = rig.looks["big.png"];
        bool apart = at.size() == looksBefore + 6;
        std::string gaps;
        for (size_t i = looksBefore + 1; i < at.size(); ++i) {
            gaps += std::to_string(at[i] - at[i - 1]) + " ";
            apart = apart && at[i] - at[i - 1] >= AssetWatcher::Options{}.settleInterval - 1e-9;
        }
        CHECK_MSG(apart, "the looks at a file being written are a settle interval apart: " + gaps);
    }
    CHECK_MSG(growsLeft == 0, "the writer had finished when it fired");
    CHECK_EQ(rig.files["big.png"].size, uint64_t{600});
    CHECK_EQ(rig.runFor(3.0), size_t{0});
}

static void testAChangeCostsOneExtraLookAndNoMoreAndTheTwoLooksAreASettleIntervalApart() {
    // The same path on the same clock, three ways: never touched, changed and left changed, and changed and put back after the look that saw it. A change costs the look
    // that settles it (or cancels it) and nothing else: the one that saw it was a look the path was owed anyway, and the next owed one comes at its own place.
    const double end = 112.0;
    const auto make = [](Rig& rig) {
        rig.files["x.png"] = {1000, 10};
        rig.watcher.Watch("x.png");
        rig.runFor(2.0);
    };
    Rig quiet;
    make(quiet);
    quiet.runFor(end - quiet.now);

    Rig changed;
    make(changed);
    const double editedAt = changed.now;
    changed.files["x.png"] = {1002, 14};
    changed.runFor(end - changed.now);
    CHECK_EQ(changed.fired.size(), size_t{1});
    CHECK_MSG(changed.looksOf("x.png") == quiet.looksOf("x.png") + 1, "a change that settles costs one look more than none: " + std::to_string(changed.looksOf("x.png")) + " against " + std::to_string(quiet.looksOf("x.png")));

    Rig revoked;
    make(revoked);
    revoked.files["x.png"] = {1002, 14};
    CHECK_MSG(revoked.frameUntilLooked("x.png"), "the change is looked at");
    revoked.files["x.png"] = {1000, 10};
    revoked.runFor(end - revoked.now);
    CHECK_EQ(revoked.fired.size(), size_t{0});
    CHECK_MSG(revoked.looksOf("x.png") == quiet.looksOf("x.png") + 1, "and so does one that is put back: " + std::to_string(revoked.looksOf("x.png")) + " against " + std::to_string(quiet.looksOf("x.png")));

    // The two looks that settle it are a settle interval apart (and not more than a frame over it), and the callback is made on the second.
    const std::vector<double>& at = changed.looks["x.png"];
    size_t first = 0;
    while (first < at.size() && at[first] <= editedAt) ++first;
    CHECK_MSG(first + 1 < at.size() && !changed.firedAt.empty(), "both looks are there");
    if (first + 1 < at.size() && !changed.firedAt.empty()) {
        const double settle = AssetWatcher::Options{}.settleInterval;
        CHECK_MSG(at[first + 1] - at[first] >= settle - 1e-9 && at[first + 1] - at[first] <= settle + kFrame + 1e-9, "the second look is a settle interval after the first: " + std::to_string(at[first + 1] - at[first]));
        CHECK_MSG(changed.firedAt[0] == at[first + 1], "and the callback is made on it");
    }
}

static void testAFileThatChangesUnderAnUnchangedTimeIsStillChanged() {
    // Size alone moving (a coarse clock, a writer that keeps the time) is a change too.
    Rig rig;
    rig.files["same_time.png"] = {1000, 10};
    rig.watcher.Watch("same_time.png");
    rig.runFor(1.0);
    rig.files["same_time.png"].size = 11;
    CHECK_EQ(rig.runFor(1.0), size_t{1});
    // And the time alone.
    rig.files["same_time.png"].writeTime = 1001;
    CHECK_EQ(rig.runFor(1.0), size_t{1});
}

static void testAFailedStatKeepsAChangePending() {
    Rig rig;
    rig.files["swap.png"] = {1000, 10};
    rig.watcher.Watch("swap.png");
    rig.runFor(1.0);

    // Seen changed, then the file is gone for a moment (a tool that writes by replacing), then back as it was written.
    rig.files["swap.png"] = {1002, 14};
    CHECK_MSG(rig.frameUntilLooked("swap.png"), "the change is looked at");   // pending now
    CHECK_EQ(rig.fired.size(), size_t{0});
    const AssetStat written = rig.files["swap.png"];
    rig.files.erase("swap.png");
    rig.runFor(0.5);
    CHECK_MSG(rig.fired.empty(), "a stat that fails is not a change and not a settle");
    rig.files["swap.png"] = written;
    rig.runFor(5.0);
    CHECK_MSG(rig.fired.size() == 1, "it was pending, and the file came back as it was seen: it fires, once");
}

static void testAChangedBackFileDoesNotFire() {
    Rig rig;
    rig.files["flip.png"] = {1000, 10};
    rig.watcher.Watch("flip.png");
    rig.runFor(1.0);

    const AssetStat original = rig.files["flip.png"];
    rig.files["flip.png"] = {1002, 14};
    CHECK_MSG(rig.frameUntilLooked("flip.png"), "the change is looked at");   // pending now, and the settle look is a tenth of a second away
    rig.files["flip.png"] = original;
    rig.runFor(3.0);
    CHECK_MSG(rig.fired.empty(), "a file seen changed and then seen as it was has nothing to reload");
    // It is not deafened by that.
    rig.files["flip.png"] = {1010, 20};
    CHECK_EQ(rig.runFor(1.0), size_t{1});
}

static void testAChangeSeenAgainAfterItWasCancelledNeedsItsOwnSettling() {
    // A file seen at a new state and then back at its old one, and then at the new one again: the first sighting of the second change settles like any other. It does not
    // fire on the strength of the look that saw the first.
    Rig rig;
    rig.files["flip.png"] = {1000, 10};
    rig.watcher.Watch("flip.png");
    rig.runFor(1.0);
    const AssetStat changed{1002, 14};
    rig.files["flip.png"] = changed;
    CHECK_MSG(rig.frameUntilLooked("flip.png"), "the change is looked at");
    rig.files["flip.png"] = {1000, 10};
    CHECK_MSG(rig.frameUntilLooked("flip.png"), "and the file is seen back as it was");
    rig.files["flip.png"] = changed;
    CHECK_MSG(rig.frameUntilLooked("flip.png"), "and changed once more");
    CHECK_MSG(rig.fired.empty(), "that look fires nothing");
    CHECK_EQ(rig.runFor(1.0), size_t{1});
}

static void testAFileThatWentAndCameBackAsItWasIsAFileThatCameBack() {
    // A failed look is a file that is not there, and the file that is there again after it is NEW, whatever its time and size say: several art tools save by deleting and
    // writing again, and the second write can have the first one's stat.
    Rig rig;
    rig.files["tool.png"] = {1000, 10};
    rig.watcher.Watch("tool.png");
    rig.runFor(1.0);
    rig.files.erase("tool.png");
    rig.runFor(1.0);
    CHECK_EQ(rig.fired.size(), size_t{0});
    rig.files["tool.png"] = {1000, 10};
    CHECK_MSG(rig.runFor(6.0) == size_t{1}, "it fires, once");
}

static void testAZeroSizedFileNeverSettles() {
    // A writer that truncates first and writes after: the file of no bytes is what it looks like in the middle, as it is for the script plugin.
    Rig rig;
    rig.files["trunc.png"] = {1000, 10};
    rig.watcher.Watch("trunc.png");
    rig.runFor(1.0);

    rig.files["trunc.png"] = {1002, 0};
    rig.runFor(3.0);
    CHECK_MSG(rig.fired.empty(), "a file of no bytes is never settled, however long it stays that way");
    rig.files["trunc.png"] = {1003, 12};
    // Once it had been looked at for a while it is looked at less often (review of S31: a file of no bytes that nobody writes cost ten stats a second for ever), so the
    // bytes are noticed at the next look, which is at most the ceiling away, and settled an interval after: testAPathThatStaysPendingIsLookedAtLessOften... holds the bound.
    CHECK_EQ(rig.runFor(AssetWatcher::Options{}.maxBackoff + AssetWatcher::Options{}.interval + 3 * kFrame), size_t{1});
}

// ---- A path that stays pending (review of S31) ------------------------------------------------------------------------------------------------------

static void testTheWaitAfterAnUnsettledLookIsHeldToItsBits() {
    const AssetWatcher::Options defaults;   // 0.25, 0.1, 4
    CHECK_EQ(AssetWatcher::kQuickLooks, uint32_t{8});
    for (uint32_t looks : {0u, 1u, 2u, 7u, 8u}) {
        CHECK_MSG(AssetWatcher::UnsettledWait(defaults, looks, false) == 0.1 && AssetWatcher::UnsettledWait(defaults, looks, true) == 0.1,
                  "the first eight looks at a path that did not settle are a settle interval apart, moving or held (look " + std::to_string(looks) + ")");
    }
    for (uint32_t looks : {9u, 10u, 100u, 4000000000u}) {
        CHECK_MSG(AssetWatcher::UnsettledWait(defaults, looks, false) == 0.25, "after them, a file still MOVING is looked at once an interval (look " + std::to_string(looks) + ")");
    }
    const double held[] = {0.5, 1.0, 2.0, 4.0, 4.0};
    for (uint32_t i = 0; i < 5; ++i) CHECK_MSG(AssetWatcher::UnsettledWait(defaults, 9 + i, true) == held[i], "and one that has held the same state backs off as a path that cannot be stat'ed does (look " + std::to_string(9 + i) + ")");
    CHECK_MSG(AssetWatcher::UnsettledWait(defaults, 4000000000u, true) == 4.0, "to the ceiling, however long it has been");

    // The options are the caller's: a settle interval longer than the interval is the floor of both, a ceiling under it is the interval, and 0, 0, 0 is the old poll.
    const AssetWatcher::Options slowSettle{0.25, 0.5, 4.0};
    CHECK_MSG(AssetWatcher::UnsettledWait(slowSettle, 9, false) == 0.5 && AssetWatcher::UnsettledWait(slowSettle, 9, true) == 0.5 && AssetWatcher::UnsettledWait(slowSettle, 10, true) == 1.0,
              "never below the settle interval");
    const AssetWatcher::Options quick{0.05, 0.1, 1.0};
    CHECK_MSG(AssetWatcher::UnsettledWait(quick, 9, false) == 0.1 && AssetWatcher::UnsettledWait(quick, 12, true) == 0.8 && AssetWatcher::UnsettledWait(quick, 13, true) == 1.0 &&
                  AssetWatcher::UnsettledWait(quick, 14, true) == 1.0,
              "and never past the ceiling");
    const AssetWatcher::Options oldPoll{0.0, 0.0, 0.0};
    CHECK_MSG(AssetWatcher::UnsettledWait(oldPoll, 1, false) == 0.0 && AssetWatcher::UnsettledWait(oldPoll, 9, true) == 0.0 && AssetWatcher::UnsettledWait(oldPoll, 4000000000u, true) == 0.0,
              "an interval of 0 is every poll, held or not");
}

static void testAPathThatStaysPendingIsLookedAtLessOftenAndStillFiresWhenItSettles() {
    // A file of no bytes, touched once and left (a tool that truncated it and was killed; a placeholder an export writes first): it can never settle, and the watcher used to
    // look at it every settle interval for ever, ten stats a second against the quiet path's four.
    {
        Rig rig;
        rig.files["empty.png"] = {1000, 10};
        rig.watcher.Watch("empty.png");
        rig.runFor(1.0);
        rig.files["empty.png"] = {1002, 0};
        const size_t before = rig.looksOf("empty.png");
        Log::Clear();
        rig.runFor(60.0);
        const size_t looks = rig.looksOf("empty.png") - before;
        CHECK_MSG(looks >= 20 && looks <= 30, "a file of no bytes left alone for a minute is looked at about 25 times, not 600: " + std::to_string(looks));
        CHECK_MSG(rig.fired.empty(), "and never fires");

        // The looks: eight a settle interval apart, then a wait that doubles to the ceiling, none longer than that.
        const std::vector<double>& at = rig.looks["empty.png"];
        double longest = 0.0;
        bool shortOnly = true;
        for (size_t i = before + 1; i < at.size(); ++i) {
            const double gap = at[i] - at[i - 1];
            longest = std::max(longest, gap);
            if (i > before + 12) shortOnly = shortOnly && gap > 3.9;
        }
        CHECK_MSG(longest <= 4.0 + 2 * kFrame, "no wait is longer than the ceiling: " + std::to_string(longest));
        CHECK_MSG(shortOnly, "and once it has backed off the looks are the ceiling's apart");

        size_t said = 0;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.category == "AssetWatcher" && entry.message.find("empty.png") != std::string::npos && entry.message.find("has not held still") != std::string::npos) ++said;
        }
        CHECK_MSG(said == size_t{1}, "and says so once, not at every look: " + std::to_string(said));

        // It gets its bytes: noticed within the ceiling and one more interval.
        const double wrote = rig.now;
        rig.files["empty.png"] = {1003, 12};
        while (rig.fired.empty() && rig.now < wrote + 10.0) rig.frame();
        CHECK_EQ(rig.fired.size(), size_t{1});
        CHECK_MSG(!rig.firedAt.empty() && rig.firedAt[0] - wrote <= 4.0 + 0.25 + 3 * kFrame, "a file that gets its bytes fires within the ceiling and an interval: " + std::to_string(rig.firedAt.empty() ? -1.0 : rig.firedAt[0] - wrote));
    }

    // A file that is still MOVING for half a minute: after the quick looks, once an interval (not ten a second), and the moment the writer stops it settles within an interval.
    {
        Rig rig;
        rig.files["export.png"] = {1000, 100};
        rig.watcher.Watch("export.png");
        rig.runFor(1.0);
        const double writerStops = rig.now + 30.0;
        rig.beforeStat = [&](const std::string& path) {
            if (path == "export.png" && rig.now < writerStops) {
                rig.files[path].size += 10;
                rig.files[path].writeTime += 1;
            }
        };
        const size_t before = rig.looksOf("export.png");
        rig.runFor(30.0);
        const size_t looks = rig.looksOf("export.png") - before;
        CHECK_MSG(looks >= 100 && looks <= 130, "a file written for half a minute is looked at about 120 times, not 300: " + std::to_string(looks));
        CHECK_MSG(rig.fired.empty(), "and does not fire while it moves");
        while (rig.fired.empty() && rig.now < writerStops + 5.0) rig.frame();
        CHECK_EQ(rig.fired.size(), size_t{1});
        CHECK_MSG(!rig.firedAt.empty() && rig.firedAt[0] - writerStops <= 0.25 + 0.25 + 3 * kFrame, "and fires within two intervals of the writer stopping: " + std::to_string(rig.firedAt.empty() ? -1.0 : rig.firedAt[0] - writerStops));
    }

    // The case that has always held: a writer that finishes within the quick looks is decided at the settle interval, as before (testAFileStillBeingWrittenDoesNotFire's five growths).
    {
        Rig rig;
        rig.files["quick.png"] = {1000, 100};
        rig.watcher.Watch("quick.png");
        rig.runFor(1.0);
        int growsLeft = 6;
        rig.beforeStat = [&](const std::string& path) {
            if (path == "quick.png" && growsLeft > 0) {
                --growsLeft;
                rig.files[path].size += 100;
                rig.files[path].writeTime += 1;
            }
        };
        Log::Clear();
        const size_t looksBefore = rig.looksOf("quick.png");
        while (rig.fired.empty() && rig.now < 200.0) rig.frame();
        CHECK_MSG(rig.fired.size() == size_t{1} && rig.looksOf("quick.png") - looksBefore == size_t{7}, "seven looks decide a writer that stops after six growths");
        bool complained = false;
        for (const Log::Entry& entry : Log::Snapshot()) complained = complained || entry.message.find("has not held still") != std::string::npos;
        CHECK_MSG(!complained, "and a path that settled quickly is not complained of");
    }
}

// The count of looks that did not settle a change belongs to ONE change: a path that took long to settle once is not looked at slowly the next time it is edited. (A statement
// sweep deleted the resets at a settle, a revert and an Acknowledge, each redundant with the reset that starts a change, and showed that the one that starts a change is the
// only one a test could miss: this is that test.)
static void testTheCountOfUnsettledLooksStartsOverWithEachChange() {
    Rig rig;
    rig.files["art.png"] = {1000, 100};
    rig.watcher.Watch("art.png");
    rig.runFor(1.0);

    // First change: a writer that moves for three seconds, so that the count passes the quick looks many times over, then stops.
    const double firstStops = rig.now + 3.0;
    rig.beforeStat = [&](const std::string& path) {
        if (path == "art.png" && rig.now < firstStops) {
            rig.files[path].size += 10;
            rig.files[path].writeTime += 1;
        }
    };
    while (rig.fired.empty() && rig.now < firstStops + 5.0) rig.frame();
    CHECK_EQ(rig.fired.size(), size_t{1});

    // Second change: five growths at the settle interval, then it holds. It is decided at the settle interval, as a first change would be.
    rig.runFor(1.0);
    int growsLeft = 5;
    rig.beforeStat = [&](const std::string& path) {
        if (path == "art.png" && growsLeft > 0) {
            --growsLeft;
            rig.files[path].size += 10;
            rig.files[path].writeTime += 1;
        }
    };
    const double started = rig.now;
    while (rig.fired.size() < 2 && rig.now < started + 6.0) rig.frame();
    CHECK_EQ(rig.fired.size(), size_t{2});
    const double took = rig.firedAt.size() < 2 ? -1.0 : rig.firedAt[1] - started;
    // Five growths and then a look that agrees: six looks a settle interval apart, 0.56 s measured. With the count the first change ended on (more than the quick looks) every
    // look of the second is an interval apart and it takes 1.13 s: the bound is between the two (a mutant that kept the count showed the first bound, 1.2, was above both).
    CHECK_MSG(took > 0.0 && took <= 0.75, "a second change is looked at as a first one is (quick looks, not the interval the first one ended on): fired after " + std::to_string(took));
}

// A change that arrives before the look that would have ended the last one's pending state is a change of its own too: the settle rule's two looks a settle interval apart, and a
// count of unsettled looks that starts again. (A statement sweep showed `entry.pending = false` at the settle of the Poll deletable: the next look then took a fresh change for a
// still-moving old one and carried its count, which only a change made inside one interval of the last settle can show.)
static void testAChangeRightAfterASlowOneIsDecidedAtTheSettleInterval() {
    Rig rig;
    rig.files["art.png"] = {1000, 100};
    rig.watcher.Watch("art.png");
    rig.runFor(1.0);

    // A writer that moves for three seconds, so that the count passes the quick looks many times over, then stops and settles.
    const double firstStops = rig.now + 3.0;
    rig.beforeStat = [&](const std::string& path) {
        if (path == "art.png" && rig.now < firstStops) {
            rig.files[path].size += 10;
            rig.files[path].writeTime += 1;
        }
    };
    while (rig.fired.empty() && rig.now < firstStops + 5.0) rig.frame();
    CHECK_EQ(rig.fired.size(), size_t{1});
    rig.beforeStat = nullptr;

    // The same frame it fired in, somebody saves it again: the next look is at the path's own next place, less than an interval away.
    rig.files["art.png"] = {900000, 7777};
    const size_t looksAtTheFire = rig.looksOf("art.png");
    while (rig.fired.size() < 2 && rig.now < firstStops + 15.0) rig.frame();
    CHECK_EQ(rig.fired.size(), size_t{2});
    const std::vector<double>& looks = rig.looks["art.png"];
    CHECK_MSG(looks.size() == looksAtTheFire + 2, "two looks decide it, the one that sees it and the one that agrees: " + std::to_string(looks.size() - looksAtTheFire));
    if (looks.size() >= looksAtTheFire + 2) {
        const double gap = looks[looksAtTheFire + 1] - looks[looksAtTheFire];
        CHECK_MSG(gap > 0.0 && gap <= 0.125, "and they are a settle interval apart (0.1 s and a frame), not the interval a long write ended on: " + std::to_string(gap));
    }
}

static void testAFolderIsWatchedPerExtension() {
    // `WatchDirectory(dir, ext)` called a second time for the same folder with another extension used to answer 0 and ignore the second extension without a word: a folder
    // that holds prefabs and a second kind of file asked for later was half watched.
    Rig rig;
    std::map<std::string, std::vector<std::string>> listing;
    rig.watcher.SetListFunction([&](const std::string& directory, const std::string& extension) { return listing[directory + "|" + extension]; });
    listing["art|.png"] = {"art/a.png"};
    listing["art|.obj"] = {"art/b.obj"};
    rig.files["art"] = {500, 0};
    rig.files["art/a.png"] = {600, 10};
    rig.files["art/b.obj"] = {601, 10};

    CHECK_EQ(rig.watcher.WatchDirectory("art", ".png"), size_t{1});
    CHECK_MSG(rig.watcher.WatchDirectory("art", ".obj") == size_t{1}, "the same folder asked for with another extension is watched for that extension too");
    CHECK_MSG(rig.watcher.WatchedDirectoryCount() == size_t{2} && rig.watcher.WatchedCount() == size_t{2}, "as a second watch of the folder");
    CHECK_MSG(rig.watcher.WatchDirectory("art", ".png") == size_t{0} && rig.watcher.WatchDirectory("art", ".obj") == size_t{0}, "and the same pair again is still a no-op");
    CHECK_MSG(rig.watcher.WatchedDirectoryCount() == size_t{2}, "which adds no watch");

    // Each is looked at and lists on its own terms: a file of either kind made later is found when the folder's time moves.
    listing["art|.png"].push_back("art/c.png");
    listing["art|.obj"].push_back("art/d.obj");
    rig.files["art/c.png"] = {700, 10};
    rig.files["art/d.obj"] = {701, 10};
    rig.files["art"] = {501, 0};
    rig.runFor(1.0);
    CHECK_MSG(rig.watcher.WatchedCount() == size_t{4}, "a new file of each extension is watched: " + std::to_string(rig.watcher.WatchedCount()));
    CHECK_MSG(rig.fired.empty(), "and nothing fires for them");

    rig.watcher.Clear();
    CHECK_MSG(rig.watcher.WatchedDirectoryCount() == size_t{0} && rig.watcher.WatchDirectory("art", ".obj") == size_t{2}, "Clear forgets both, and a watch afterwards starts again");
}

static void testAPathWatchedFromWhatItsDataWasReadFromIsComparedWithThatAndNotWithTheFileAsItIs() {
    // WatchFrom (the decode cache's uploads, X4): the data is held from a state the watcher never looked at, so the watcher's baseline is that state and not the file's now.
    {
        Rig rig;
        rig.files["a.png"] = {2000, 20};                     // the file was written after the data was read
        rig.watcher.WatchFrom("a.png", {1000, 10}, true);
        CHECK_MSG(rig.looksOf("a.png") == 0 && rig.watcher.WatchedCount() == 1, "watched without a look: the caller said what the file was");
        CHECK_MSG(rig.runFor(2.0) == size_t{1}, "and the next looks see that it is not that any more, and fire once it holds still");
        CHECK(rig.fired.size() == 1 && rig.fired[0] == "a.png");
        CHECK_MSG(rig.runFor(2.0) == size_t{0}, "once: the new state is the one it holds now");
    }
    {
        Rig rig;
        rig.files["a.png"] = {1000, 10};
        rig.watcher.WatchFrom("a.png", {1000, 10}, true);
        CHECK_MSG(rig.runFor(3.0) == size_t{0}, "a file that is still what it was read as does not fire");
        rig.files["a.png"] = {1001, 10};
        CHECK_MSG(rig.runFor(2.0) == size_t{1}, "and a later edit does, like any watched file's");
    }
    {
        Rig rig;
        rig.watcher.WatchFrom("gone.png", {}, false);        // it could not be looked at before it was read
        CHECK_MSG(rig.runFor(2.0) == size_t{0}, "nothing there, nothing fires");
        rig.files["gone.png"] = {3000, 30};
        CHECK_MSG(rig.runFor(8.0) == size_t{1}, "and it fires when it can be looked at, inside the ceiling of the back-off");
    }
    {
        Rig rig;
        rig.files["a.png"] = {1000, 10};
        rig.watcher.Watch("a.png");
        rig.watcher.WatchFrom("a.png", {500, 5}, true);      // already watched: the watcher's own baseline stands
        CHECK_MSG(rig.runFor(3.0) == size_t{0}, "a path already watched is left as it is: it does not fire for the older state");
        CHECK_EQ(rig.watcher.WatchedCount(), size_t{1});
        rig.watcher.WatchFrom("", {1, 1}, true);
        CHECK_MSG(rig.watcher.WatchedCount() == 1, "an empty path is ignored");
    }
}

static void testAcknowledgeClearsAPendingChange() {
    Rig rig;
    rig.files["m.material"] = {1000, 10};
    rig.watcher.Watch("m.material");
    rig.runFor(1.0);

    rig.files["m.material"] = {1002, 14};
    CHECK_MSG(rig.frameUntilLooked("m.material"), "the change is looked at");   // seen, pending
    rig.watcher.Acknowledge("m.material");
    CHECK_EQ(rig.runFor(2.0), size_t{0});
    rig.files["m.material"] = {1005, 15};
    CHECK_EQ(rig.runFor(1.0), size_t{1});
}

static void testAcknowledgeForgetsWhatTheChangeWasPendingOn() {
    // A change was seen and is waiting to settle; the engine then writes the file itself and says so. A later look that finds the file at the stat the OLD change was
    // pending on is a change of its own (somebody saved over the engine's write), and it settles like any other: it does not fire on the strength of a look that was
    // made before the engine's write.
    Rig rig;
    rig.files["m.material"] = {1000, 10};
    rig.watcher.Watch("m.material");
    rig.runFor(1.0);

    const AssetStat edited{1002, 14};
    rig.files["m.material"] = edited;
    CHECK_MSG(rig.frameUntilLooked("m.material"), "the change is looked at");   // pending on `edited`
    rig.files["m.material"] = {1003, 15};
    rig.watcher.Acknowledge("m.material");                                       // the engine's own write
    rig.files["m.material"] = edited;
    CHECK_MSG(rig.frameUntilLooked("m.material"), "and the file is looked at again");
    CHECK_MSG(rig.fired.empty(), "the first look at a new change fires nothing");
    CHECK_EQ(rig.runFor(1.0), size_t{1});
}

static void testAcknowledgeAdoptsWhatItFound() {
    // (a) A file that was not there when it was watched, written by the engine and acknowledged: it is the engine's own, and the next look does not read it as one
    // that has just appeared.
    {
        Rig rig;
        rig.watcher.Watch("new.material");
        rig.files["new.material"] = {2000, 30};
        rig.watcher.Acknowledge("new.material");
        CHECK_MSG(rig.runFor(2.0) == size_t{0}, "an acknowledged file that was missing does not fire for having appeared");
        rig.files["new.material"] = {2005, 31};
        CHECK_EQ(rig.runFor(1.0), size_t{1});
    }
    // (b) Acknowledging is a look that succeeded: a path that had failed its way to the ceiling starts its back-off over.
    {
        Rig rig;
        const std::string path = "assets/models/flaky.gltf";
        rig.watcher.Watch(path);
        rig.runFor(30.0);
        rig.files[path] = {5000, 2048};
        rig.watcher.Acknowledge(path);
        const size_t after = rig.looks[path].size();
        rig.files.erase(path);
        rig.runFor(12.0);
        const std::vector<double>& at = rig.looks[path];
        CHECK_MSG(at.size() >= after + 3, "looked at again: " + std::to_string(at.size() - after));
        if (at.size() >= after + 3) {
            const double first = at[after + 1] - at[after];
            const double second = at[after + 2] - at[after + 1];
            CHECK_MSG(std::abs(first - 0.5) < 1e-9 && std::abs(second - 1.0) < 1e-9, "the next failure waits 0.5 s, then 1: " + std::to_string(first) + " " + std::to_string(second));
        }
    }
    // (c) Acknowledging a file that is gone (the write failed, or something moved it): the watcher does not pretend to know it. It comes back as new, however it comes back, and
    // a change that was waiting to settle is forgotten with it.
    {
        Rig rig;
        rig.files["gone.png"] = {1000, 10};
        rig.watcher.Watch("gone.png");
        rig.runFor(1.0);
        rig.files.erase("gone.png");
        rig.watcher.Acknowledge("gone.png");
        rig.files["gone.png"] = {1000, 10};   // back, exactly as it was
        CHECK_MSG(rig.runFor(2.0) == size_t{1}, "a file that came back after a failed acknowledge is a file that has appeared");
    }
    {
        Rig rig;
        rig.files["gone.png"] = {1000, 10};
        rig.watcher.Watch("gone.png");
        rig.runFor(1.0);
        const AssetStat edited{1002, 14};
        rig.files["gone.png"] = edited;
        CHECK_MSG(rig.frameUntilLooked("gone.png"), "the change is looked at");
        rig.files.erase("gone.png");
        rig.watcher.Acknowledge("gone.png");
        rig.files["gone.png"] = edited;
        CHECK_MSG(rig.frameUntilLooked("gone.png"), "and it is looked at again");
        CHECK_MSG(rig.fired.empty(), "a change that was pending before the file went is settled again, not carried over");
        CHECK_EQ(rig.runFor(1.0), size_t{1});
    }
}

static void testAWatchedFolderIsLookedAtOnTheSameTermsAsAFile() {
    int lists = 0;
    std::vector<std::string> listing = {"assets/prefabs/a.prefab"};
    const auto make = [&](Rig& rig) {
        rig.watcher.SetListFunction([&](const std::string&, const std::string&) {
            ++lists;
            return listing;
        });
        rig.files["assets/prefabs"] = {500, 0};
        rig.files["assets/prefabs/a.prefab"] = {600, 100};
    };

    // Not looked at again until an interval and its place in it have gone, and then about four times a second: the numbers a file's are.
    {
        Rig rig;
        make(rig);
        CHECK_EQ(rig.watcher.WatchDirectory("assets/prefabs", ".prefab"), size_t{1});
        CHECK_EQ(rig.looksOf("assets/prefabs"), size_t{1});
        rig.runFor(0.2);
        CHECK_MSG(rig.looksOf("assets/prefabs") == size_t{1}, "no look within the first interval");
        rig.runFor(0.4);
        CHECK_MSG(rig.looksOf("assets/prefabs") == size_t{2}, "and one in the next quarter second after that: " + std::to_string(rig.looksOf("assets/prefabs")));
        const size_t before = rig.looksOf("assets/prefabs");
        const uint64_t statsBefore = rig.watcher.TotalStats();
        rig.runFor(4.0);
        CHECK_MSG(rig.looksOf("assets/prefabs") - before >= 15 && rig.looksOf("assets/prefabs") - before <= 17, "four looks a second: " + std::to_string(rig.looksOf("assets/prefabs") - before));
        CHECK_MSG(rig.watcher.TotalStats() - statsBefore >= 30, "and the file's own, counted with it: " + std::to_string(rig.watcher.TotalStats() - statsBefore));
        // The folder's look is in what a Poll reports it did: one frame in four of these has two (the folder and the file) when their places fall on one frame, and over the
        // whole of a second the sum of what each poll did is the total.
        uint64_t summed = 0;
        const uint64_t totalBefore = rig.watcher.TotalStats();
        for (int i = 0; i < 64; ++i) {
            rig.frame();
            summed += rig.watcher.LastPollStats();
        }
        CHECK_MSG(summed == rig.watcher.TotalStats() - totalBefore && summed >= 7, "what each poll reports adds up to what was done, the folder's looks included: " + std::to_string(summed));
    }
    // A folder that is not there backs off as a path does, and starts over when it is back: its files are listed then, and only then.
    {
        Rig rig;
        make(rig);
        rig.files.erase("assets/prefabs");
        rig.watcher.WatchDirectory("assets/prefabs", ".prefab");   // listed at once: files that exist are watched
        const int listsAtWatch = lists;
        rig.runFor(30.0);
        const std::vector<double>& at = rig.looks["assets/prefabs"];
        bool doubling = at.size() > 8;
        std::string gaps;
        for (size_t i = 2; i < at.size() && i < 8; ++i) {
            const double gap = at[i] - at[i - 1];
            const double want = i == 2 ? 0.5 : (i == 3 ? 1.0 : (i == 4 ? 2.0 : 4.0));
            gaps += std::to_string(gap) + " ";
            doubling = doubling && std::abs(gap - want) < 1e-9;
        }
        CHECK_MSG(doubling, "a folder that is not there is looked at 0.5, 1, 2, 4, 4 s apart: " + gaps);
        CHECK_MSG(lists == listsAtWatch, "and not listed while it is not there");
        rig.files["assets/prefabs"] = {900, 0};
        listing.push_back("assets/prefabs/b.prefab");
        rig.files["assets/prefabs/b.prefab"] = {901, 50};
        rig.runFor(6.0);
        CHECK_MSG(lists == listsAtWatch + 1, "listed when it came back: " + std::to_string(lists - listsAtWatch));
        CHECK_MSG(rig.watcher.WatchedCount() == size_t{2}, "and what it held is watched");
        // Gone again: the wait is the first one, not the ceiling it had reached.
        const size_t after = rig.looks["assets/prefabs"].size();
        rig.files.erase("assets/prefabs");
        rig.runFor(10.0);
        const std::vector<double>& again = rig.looks["assets/prefabs"];
        CHECK_MSG(again.size() >= after + 4, "looked at again after it went");
        if (again.size() >= after + 4) {
            const double first = again[after + 1] - again[after];
            const double second = again[after + 2] - again[after + 1];
            CHECK_MSG(std::abs(first - 0.5) < 1e-9 && std::abs(second - 1.0) < 1e-9, "the back-off starts over: " + std::to_string(first) + " " + std::to_string(second));
        }
        // And back with the very time it had: a restored folder, a copy that kept its times. Its files may have changed under it, so it is listed again.
        const int listsBeforeReturn = lists;
        rig.files["assets/prefabs"] = {900, 0};
        rig.runFor(6.0);
        CHECK_MSG(lists == listsBeforeReturn + 1, "a folder that went away and came back is listed again, whatever its time says: " + std::to_string(lists - listsBeforeReturn));
    }
    // A file that was already watched is not new: WatchDirectory says how many it ADDED.
    {
        Rig rig;
        make(rig);
        listing = {"assets/prefabs/a.prefab", "assets/prefabs/b.prefab"};
        rig.files["assets/prefabs/b.prefab"] = {601, 100};
        rig.watcher.Watch("assets/prefabs/a.prefab");
        CHECK_MSG(rig.watcher.WatchDirectory("assets/prefabs", ".prefab") == size_t{1}, "one of the two was already named");
    }
}

// The defaults of the two functions the rig replaces everywhere else: what the real file system says of a path that is not there, and the order it lists a folder in.
static void testTheDefaultStatAndListAreTheFileSystemsAndAreDeterministic() {
    const fs::path folder = scratchFolder("defaults");
    {
        // A path that is not there fails its stat (it backs off), and is not a file of no bytes that exists: that would be looked at four times a second for ever.
        double now = 100.0;
        AssetWatcher watcher;
        watcher.SetClock([&] { return now; });
        watcher.Watch((folder / "nothing.png").generic_string());
        for (int frame = 0; frame < 640; ++frame) {
            now += kFrame;
            watcher.Poll();
        }
        CHECK_MSG(watcher.TotalStats() <= 8, "ten seconds of a path that is not there cost a handful of stats, not forty: " + std::to_string(watcher.TotalStats()));
    }
    {
        // The default listing is sorted, so the paths a folder adds are watched (and given their places in the interval) in the same order on every machine and not in the
        // order this file system happens to hand them out. Files made in the reverse of the alphabet, so that a creation order is not the sorted one either.
        const fs::path prefabs = folder / "prefabs";
        fs::create_directories(prefabs);
        for (const char* name : {"h", "g", "f", "e", "d", "c", "b", "a"}) write((prefabs / (std::string(name) + ".prefab")).generic_string().c_str(), "x");
        // What is not a prefab is not listed: another extension, no extension, and a FOLDER whose name ends in the extension.
        write((prefabs / "notes.txt").generic_string().c_str(), "x");
        write((prefabs / "prefab").generic_string().c_str(), "x");
        fs::create_directories(prefabs / "folder.prefab");
        double now = 100.0;
        AssetWatcher watcher;
        watcher.SetClock([&] { return now; });
        std::vector<std::string> looked;
        watcher.SetStatFunction([&](const std::string& path, AssetStat& out) {
            looked.push_back(path);
            out = {1, 1};
            return true;
        });
        CHECK_EQ(watcher.WatchDirectory(prefabs.generic_string(), ".prefab"), size_t{8});
        looked.clear();
        for (int frame = 0; frame < 64; ++frame) {
            now += kFrame;
            watcher.Poll();
        }
        std::vector<std::string> firstLooks;
        for (const std::string& path : looked) {
            if (path.size() > 7 && path.compare(path.size() - 7, 7, ".prefab") == 0 && std::find(firstLooks.begin(), firstLooks.end(), path) == firstLooks.end()) firstLooks.push_back(path);
        }
        // The folder was the first path watched (serial 1), so the files, sorted, are serials 2 to 9; the first looks come in the order of their places in the interval.
        std::vector<std::pair<double, std::string>> byPlace;
        const char letters[] = {'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'};
        for (size_t i = 0; i < 8; ++i) byPlace.push_back({AssetWatcher::PhaseOfNthWatch(2 + i), (prefabs / (std::string(1, letters[i]) + ".prefab")).generic_string()});
        std::sort(byPlace.begin(), byPlace.end());
        std::string got, want;
        for (const std::string& path : firstLooks) got += path.substr(path.size() - 8, 1);
        for (const auto& [place, path] : byPlace) want += path.substr(path.size() - 8, 1);
        CHECK_MSG(got == want, "the files of a folder are watched in sorted order: first looks " + got + ", wanted " + want);
        CHECK_MSG(watcher.WatchedCount() == size_t{8} && std::none_of(looked.begin(), looked.end(), [](const std::string& path) { return path.find("notes") != std::string::npos || path.find("folder.prefab") != std::string::npos; }),
                  "and only the folder's regular files with its extension: " + std::to_string(watcher.WatchedCount()));
    }
    {
        // The default stat reads the write time as well as the size: a file rewritten to the same length, its time later, is an edit.
        const std::string path = (folder / "same_length.txt").generic_string();
        write(path, "aaaa");
        Rig rig(true);
        rig.watcher.Watch(path);
        rig.runFor(1.0);
        CHECK_MSG(rig.fired.empty(), "nothing has happened to it yet");
        writeAsALaterEdit(path, "bbbb");
        rig.runFor(2.0);
        CHECK_MSG(rig.fired.size() == size_t{1} && rig.fired[0] == path, "a file of the same length with a later time was seen to change: " + std::to_string(rig.fired.size()));
    }
}

static void testClearForgetsEveryPathAndFolder() {
    Rig rig;
    rig.files["a.png"] = {1, 1};
    rig.files["b.png"] = {1, 1};
    rig.files["dir"] = {1, 0};
    rig.watcher.SetListFunction([](const std::string&, const std::string&) { return std::vector<std::string>{"b.png"}; });
    rig.watcher.Watch("a.png");
    rig.watcher.WatchDirectory("dir", ".png");
    CHECK_EQ(rig.watcher.WatchedCount(), size_t{2});
    CHECK_EQ(rig.watcher.WatchedDirectoryCount(), size_t{1});
    rig.watcher.Clear();
    CHECK_EQ(rig.watcher.WatchedCount(), size_t{0});
    CHECK_EQ(rig.watcher.WatchedDirectoryCount(), size_t{0});
    const uint64_t before = rig.watcher.TotalStats();
    rig.files["a.png"] = {2, 2};
    CHECK_EQ(rig.runFor(2.0), size_t{0});
    CHECK_MSG(rig.watcher.TotalStats() == before, "and nothing is looked at");
    // A folder watched again after a Clear is a new one, not a no-op.
    CHECK_EQ(rig.watcher.WatchDirectory("dir", ".png"), size_t{1});
}

static void testCallbacksFireInPathOrder() {
    Rig rig;
    for (const char* name : {"z.png", "m.png", "a.png", "q.png"}) {
        rig.files[name] = {1000, 10};
        rig.watcher.Watch(name);
    }
    rig.runFor(1.0);
    for (auto& [name, stat] : rig.files) stat = {1002, 14};
    rig.runFor(1.0);
    CHECK_EQ(rig.fired.size(), size_t{4});
    // Four files that settled on different frames fire in the order they settled, and a frame that settled two of them fires those two sorted: check the sorted-within-a-frame half.
    Rig same(false, [] { AssetWatcher::Options o; o.interval = 0.0; o.settleInterval = 0.0; return o; }());
    for (const char* name : {"z.png", "m.png", "a.png", "q.png"}) {
        same.files[name] = {1000, 10};
        same.watcher.Watch(name);
    }
    same.frame();
    for (auto& [name, stat] : same.files) stat = {1002, 14};
    same.frame();   // all four pending
    same.frame();   // all four settle on one poll
    CHECK_MSG(same.fired == (std::vector<std::string>{"a.png", "m.png", "q.png", "z.png"}), "one poll's callbacks are in path order");
}

// ---- The prefab folder (S31 step 4) ---------------------------------------------------------------------------------------------------------------------

static void testANewPrefabInTheWatchedFolderIsWatched() {
    Rig rig;
    std::vector<std::string> listing = {"assets/prefabs/a.prefab", "assets/prefabs/b.prefab"};
    int lists = 0;
    rig.watcher.SetListFunction([&](const std::string& directory, const std::string& extension) {
        ++lists;
        CHECK(directory == "assets/prefabs");
        CHECK(extension == ".prefab");
        return listing;
    });
    rig.files["assets/prefabs"] = {500, 0};
    for (const auto& file : listing) rig.files[file] = {600, 100};

    CHECK_EQ(rig.watcher.WatchDirectory("assets/prefabs", ".prefab"), size_t{2});
    CHECK_EQ(rig.watcher.WatchedCount(), size_t{2});
    CHECK_EQ(rig.watcher.WatchedDirectoryCount(), size_t{1});
    CHECK_EQ(rig.watcher.WatchDirectory("assets/prefabs", ".prefab"), size_t{0});   // a folder already watched is a no-op
    CHECK_EQ(lists, 1);

    // A quiet folder is looked at every interval and listed never.
    rig.runFor(3.0);
    CHECK_EQ(lists, 1);
    CHECK_MSG(rig.looksOf("assets/prefabs") >= 10, "the folder is looked at on the interval: " + std::to_string(rig.looksOf("assets/prefabs")));

    // Somebody saves a prefab: the folder's time moves, the next look lists it, and the new file is watched. Nothing fires for it: nothing cached it.
    listing.push_back("assets/prefabs/c.prefab");
    rig.files["assets/prefabs/c.prefab"] = {700, 90};
    rig.files["assets/prefabs"] = {701, 0};
    rig.runFor(1.0);
    CHECK_EQ(lists, 2);
    CHECK_EQ(rig.watcher.WatchedCount(), size_t{3});
    CHECK_EQ(rig.fired.size(), size_t{0});

    // And it is a watched file like the others from then on.
    rig.files["assets/prefabs/c.prefab"] = {702, 95};
    CHECK_EQ(rig.runFor(1.0), size_t{1});
    CHECK_MSG(!rig.fired.empty() && rig.fired[0] == "assets/prefabs/c.prefab", "the callback names the new prefab");
}

// ---- AssetRefs and its lint (S31 step 3) ----------------------------------------------------------------------------------------------------------------

namespace {

// The path every field of a filled scene holds: "p/<component>.<field>", so a visit that reached the wrong field, or two fields through one row, is told apart by the path.
std::string expectedPath(const AssetRefRow& row) { return std::string("p/") + row.component + "." + row.field; }

// ONE entity with every component that holds an asset path, each field holding its own name's path, a registry context with a scene HDRI, and a cue with two clips. This is written
// out by hand and not from the table, on purpose: it is the test's own list, and the table has to agree with it.
entt::entity fillEveryField(entt::registry& registry) {
    const entt::entity e = registry.create();
    registry.emplace<MeshComponent>(e).filePath = "p/MeshComponent.filePath";
    registry.emplace<LodComponent>(e).levels.push_back({"p/LodComponent.levels[].filePath", 10.0f, false});
    auto& material = registry.emplace<MaterialComponent>(e);
    material.albedoTexturePath = "p/MaterialComponent.albedoTexturePath";
    material.normalTexturePath = "p/MaterialComponent.normalTexturePath";
    material.ormTexturePath = "p/MaterialComponent.ormTexturePath";
    material.overlayTexturePath = "p/MaterialComponent.overlayTexturePath";
    material.glossTexturePath = "p/MaterialComponent.glossTexturePath";
    material.emissiveTexturePath = "p/MaterialComponent.emissiveTexturePath";
    material.soilBlend.weightMapPath = "p/MaterialComponent.soilBlend.weightMapPath";
    material.soilBlend.soilAPath = "p/MaterialComponent.soilBlend.soilAPath";
    material.soilBlend.soilBPath = "p/MaterialComponent.soilBlend.soilBPath";
    material.soilBlend.soilCPath = "p/MaterialComponent.soilBlend.soilCPath";
    material.soilBlend.soilDPath = "p/MaterialComponent.soilBlend.soilDPath";
    material.materialPath = "p/MaterialComponent.materialPath";
    material.surfaceShaderPath = "p/MaterialComponent.surfaceShaderPath";
    registry.emplace<ConvexHullColliderComponent>(e).sourcePath = "p/ConvexHullColliderComponent.sourcePath";
    registry.emplace<HeightfieldColliderComponent>(e).sourcePath = "p/HeightfieldColliderComponent.sourcePath";
    registry.emplace<MeshColliderComponent>(e).sourcePath = "p/MeshColliderComponent.sourcePath";
    registry.emplace<ParticleEmitterComponent>(e).texturePath = "p/ParticleEmitterComponent.texturePath";
    registry.emplace<BeamComponent>(e).texturePath = "p/BeamComponent.texturePath";
    registry.emplace<DecalComponent>(e).materialPath = "p/DecalComponent.materialPath";
    auto& audio = registry.emplace<AudioSourceComponent>(e);
    audio.soundFile = "p/AudioSourceComponent.soundFile";
    audio.cue = "p/AudioSourceComponent.cue";
    registry.emplace<ReflectionProbeComponent>(e).hdriPath = "p/ReflectionProbeComponent.hdriPath";
    registry.emplace<UIImageComponent>(e).path = "p/UIImageComponent.path";
    auto& button = registry.emplace<UIButtonComponent>(e);
    button.skin.normal = "p/UIButtonComponent.skin.normal";
    button.skin.hover = "p/UIButtonComponent.skin.hover";
    button.skin.pressed = "p/UIButtonComponent.skin.pressed";
    button.skin.disabled = "p/UIButtonComponent.skin.disabled";
    button.skin.focused = "p/UIButtonComponent.skin.focused";
    auto& toggle = registry.emplace<UIToggleComponent>(e);
    toggle.onImage = "p/UIToggleComponent.onImage";
    toggle.offImage = "p/UIToggleComponent.offImage";
    auto& slider = registry.emplace<UISliderComponent>(e);
    slider.trackImage = "p/UISliderComponent.trackImage";
    slider.fillImage = "p/UISliderComponent.fillImage";
    slider.handleImage = "p/UISliderComponent.handleImage";
    registry.ctx().emplace<EnvironmentSettings>().hdriPath = "p/EnvironmentSettings.hdriPath";
    registry.emplace<AnimationGraphComponent>(e).graphPath = "p/AnimationGraphComponent.graphPath";
    registry.emplace<RagdollComponent>(e).definitionPath = "p/RagdollComponent.definitionPath";
    registry.emplace<WeaponFeedbackComponent>(e).surfaceTable = "p/WeaponFeedbackComponent.surfaceTable";
    SoundCueLibrary::For(registry).Insert("p/AudioSourceComponent.cue", R"({"Version": 1, "Clips": ["p/clip_a.wav", "p/clip_b.wav"]})");
    return e;
}

std::string joined(const std::vector<std::string>& lines) {
    std::string out;
    for (const std::string& line : lines) out += "\n      " + line;
    return out;
}

std::string readHeader(const char* path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

bool anyContains(const std::vector<std::string>& lines, const std::string& needle) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& line) { return line.find(needle) != std::string::npos; });
}

} // namespace

static void testTheTableAndTheHeadersAgree() {
    // Every header that declares a scene's data: Components.hpp and the settings that live in the registry's context, and the headers a feature put its own components in
    // (the review pass of S31 widened this from the first two: none holds a path today, and the next one that does is named). A header that defines a `...Component` and is
    // not on this list fails the case below, so a new component's header cannot be left out of the scan by never being added to it.
    static const char* const kScanned[] = {
        "src/core/Components.hpp",    "src/core/EnvironmentSettings.hpp", "src/core/CameraFollow.hpp", "src/core/Light2D.hpp",     "src/core/SpriteEvents.hpp", "src/core/TweenComponent.hpp",
        "src/core/SocketSystem.hpp",  "src/core/NineSliceSystem.hpp",     "src/core/TransformMemo.hpp", "src/core/PhysicsSettings.hpp", "src/core/RenderSettings.hpp",
        "src/core/PersistOnLoad.hpp",  // S19 (merged after this table was written): an empty tag, no path; on the list so that the lint below can say every component header is scanned
        "src/core/ProjectileSystem.hpp",  // HP1: no path either
        "src/core/PlayerAim.hpp",         // HP10: no path either
        "src/core/CameraFeel.hpp",        // HP10: no path either
        "src/core/ViewSway.hpp",          // HP10: no path either
        "src/core/SimAnimator.hpp",       // HP5: the tick clock of an animator, no path
        "src/core/HitboxSystem.hpp",      // HP7: hit zones bound to joint names, no path
        "src/core/SplineComponents.hpp",  // HU8: no path either
        "src/core/CameraRig3D.hpp",       // HU18: no path either
        "src/core/NavAgentSystem.hpp",    // HS5: a movement agent's numbers and orders, no path
        "src/core/AnimationGraphSystem.hpp",  // HP13: a graph's path
        "src/core/RootMotion.hpp",            // HP6: a joint name and an entity, no path
        "src/core/InverseKinematics.hpp",     // HP6: joint names and entities, no path
        "src/core/Beam.hpp",              // HP9: a beam's picture is a row
        "src/core/Decals.hpp",            // HP4: a decal entity's material is a row
        "src/core/EffectsWorld.hpp",      // HP9: a light's pulse, no path
        "src/core/WeaponEffects.hpp",     // HP9: a muzzle prefab is exempt (no asset kind for prefabs)
        "src/core/OrderSystem.hpp",    // HS10: the owner and the order queue
        "src/core/VisionSystem.hpp",      // HS12: a watcher and a blocker, no path
        "src/core/RagdollSystem.hpp",         // HP8: a definition's path
        "src/core/TouchControls.hpp",     // HU14: a stick and a touch button, no path (the font is a face's name)
        "src/core/UINavigationNeighbours.hpp",  // S14: the neighbours of a focusable element, entity names and no path
    };
    std::vector<AssetRefs::HeaderText> headers;
    for (const char* path : kScanned) headers.push_back({path, readHeader(path)});
    bool allRead = true;
    for (const AssetRefs::HeaderText& header : headers) allRead = allRead && !header.text.empty();
    CHECK_MSG(allRead, "the headers are read (the suite runs from the repository root)");
    {
        static const std::regex definesAComponent(R"((?:^|\n)\s*(?:struct|class)\s+\w+Component\b\s*(?:final\s*)?[:{])");
        std::string unlisted;
        size_t defining = 0;
        std::error_code ec;
        for (const auto& entry : std::filesystem::recursive_directory_iterator("src", ec)) {
            if (!entry.is_regular_file() || entry.path().extension() != ".hpp") continue;
            const std::string name = entry.path().generic_string();
            if (!std::regex_search(readHeader(name.c_str()), definesAComponent)) continue;
            ++defining;
            if (std::find_if(headers.begin(), headers.end(), [&](const AssetRefs::HeaderText& header) { return header.name == name; }) == headers.end()) unlisted += "\n      " + name;
        }
        CHECK_MSG(defining >= 8 && unlisted.empty(), "every header that defines a ...Component is scanned (found " + std::to_string(defining) + "); not on the list:" + unlisted);
    }

    // The real headers and the real table agree: every path-looking member is a row or an exemption, every row and exemption is a member.
    const std::vector<std::string> drift = AssetRefs::FindDrift(headers);
    CHECK_MSG(drift.empty(), "the table and the headers disagree:" + joined(drift));

    // A path field somebody adds to a component and does not list: named, with its struct.
    std::vector<AssetRefs::HeaderText> planted = headers;
    planted.push_back({"planted.hpp", "struct PlantedComponent {\n    std::string skyboxPath;\n    std::string title;\n    std::string note{\"x\"};\n    float soundVolume{1.0f};\n};\n"});
    std::vector<std::string> found = AssetRefs::FindDrift(planted);
    CHECK_MSG(found.size() == 1 && anyContains(found, "PlantedComponent::skyboxPath") && anyContains(found, "planted.hpp"), "a planted path field is named:" + joined(found));

    // What it reads: initialised members, the other two string types, a struct's own members and not a function's locals, a static, or a comment.
    planted.back().text =
        "struct A {\n    std::string skyHdri{\"a/b.hdr\"};\n    std::vector<std::string> extraTextures;\n    std::filesystem::path sceneFile = \"x\";\n"
        "    static std::string staticPath;\n    // std::string commentedPath;\n    /* std::string blockPath; */\n"
        "    std::string Describe() const { std::string localPath = \"x\"; return localPath; }\n"
        "    enum class Mode { On, Off };\n    std::string label;\n};\n"
        "struct UIStateSkin {\n    std::string tooltip;\n};\n";
    found = AssetRefs::FindDrift(planted);
    CHECK_MSG(anyContains(found, "A::skyHdri") && anyContains(found, "A::extraTextures") && anyContains(found, "A::sceneFile"), "the three string types are read:" + joined(found));
    CHECK_MSG(!anyContains(found, "staticPath") && !anyContains(found, "commentedPath") && !anyContains(found, "blockPath") && !anyContains(found, "localPath") && !anyContains(found, "A::label"),
              "a static, a comment, a local and a name that is not a path are not:" + joined(found));
    CHECK_MSG(anyContains(found, "UIStateSkin::tooltip"), "every member of UIStateSkin is a picture, whatever it is called:" + joined(found));

    // An exemption takes a planted member out; a row does too.
    const std::span<const AssetRefRow> rows = AssetRefs::Table();
    std::vector<AssetRefs::AssetRefExemption> exemptions(AssetRefs::Exemptions().begin(), AssetRefs::Exemptions().end());
    planted.back().text = "struct PlantedComponent {\n    std::string skyboxPath;\n};\n";
    exemptions.push_back({"PlantedComponent", "skyboxPath", "a test's reason"});
    found = AssetRefs::FindDrift(planted, rows, exemptions);
    CHECK_MSG(found.empty(), "an exemption answers the lint:" + joined(found));
    std::vector<AssetRefRow> withRow(rows.begin(), rows.end());
    withRow.push_back({"PlantedComponent", "skyboxPath", "PlantedComponent", "skyboxPath", AssetKind::Environment, AssetTier::Standard, TextureSpace::None, false, false});
    found = AssetRefs::FindDrift(planted, withRow, AssetRefs::Exemptions());
    CHECK_MSG(found.empty(), "a row answers the lint:" + joined(found));

    // A row, and an exemption, that name a member no header has: named, so a rename does not leave the table pointing at nothing.
    std::vector<AssetRefRow> staleRows(rows.begin(), rows.end());
    staleRows.push_back({"MaterialComponent", "bumpTexturePath", "MaterialComponent", "bumpTexturePath", AssetKind::Texture, AssetTier::Standard, TextureSpace::Data, false, false});
    found = AssetRefs::FindDrift(headers, staleRows, AssetRefs::Exemptions());
    CHECK_MSG(found.size() == 1 && anyContains(found, "MaterialComponent::bumpTexturePath") && anyContains(found, "no header declares it"), "a stale row is named:" + joined(found));
    std::vector<AssetRefs::AssetRefExemption> staleExemptions(AssetRefs::Exemptions().begin(), AssetRefs::Exemptions().end());
    staleExemptions.push_back({"AudioSourceComponent", "formerFile", "gone"});
    found = AssetRefs::FindDrift(headers, rows, staleExemptions);
    CHECK_MSG(found.size() == 1 && anyContains(found, "AudioSourceComponent::formerFile") && anyContains(found, "exemption"), "a stale exemption is named:" + joined(found));

    // What the exemptions say is exempt, so the list does not grow without a reason.
    for (const AssetRefs::AssetRefExemption& exemption : AssetRefs::Exemptions()) CHECK_MSG(std::string(exemption.reason).size() > 10, std::string(exemption.declaredField) + " has a reason");
    CHECK_EQ(AssetRefs::Table().size(), size_t{40});
    CHECK_EQ(AssetRefs::Exemptions().size(), size_t{12});
}

static void testTheLintReadsEverySuffixItClaimsAndNoOther() {
    // One member for each suffix the lint documents, so that a suffix dropped from its list is a failure here and not a quiet hole in the table; then the plurals (-s and
    // -es), and the names that are not paths.
    const char* suffixes[] = {"Path", "File", "Texture", "Image", "Hdri", "Cue", "Clip", "Sound", "Mesh", "Material", "Prefab", "Scene", "Atlas", "Sheet", "Table"};
    std::string text = "struct Planted {\n";
    for (const char* suffix : suffixes) text += std::string("    std::string hero") + suffix + ";\n";
    text += "    std::vector<std::string> heroPaths;\n    std::vector<std::string> heroMeshes;\n    std::vector<std::string> heroSounds;\n";
    text += "    std::string heroName;\n    std::string description;\n    std::string pass;\n    std::string bus;\n    std::string format;\n};\n";

    const std::vector<std::string> found = AssetRefs::FindDrift({{"suffixes.hpp", text}}, {}, {});
    for (const char* suffix : suffixes) CHECK_MSG(anyContains(found, std::string("Planted::hero") + suffix + " ("), std::string("a member ending in ") + suffix + " is read:" + joined(found));
    CHECK_MSG(anyContains(found, "Planted::heroPaths (") && anyContains(found, "Planted::heroMeshes (") && anyContains(found, "Planted::heroSounds ("),
              "and the plural of one, with -s or -es:" + joined(found));
    CHECK_MSG(!anyContains(found, "heroName") && !anyContains(found, "description") && !anyContains(found, "Planted::pass") && !anyContains(found, "Planted::bus") &&
                  !anyContains(found, "Planted::format"),
              "a name that is no path, though one ends in s, is not:" + joined(found));
    CHECK_MSG(found.size() == size_t{15 + 3}, "nothing else is said: " + std::to_string(found.size()) + joined(found));
}

// What the lint's reader takes out of a header before it reads a member (comments, preprocessor lines, access specifiers), each held by a case of its own: a statement
// sweep deleted every one of these lines in turn and the suite did not notice.
static void testTheLintReaderTakesOutCommentsPreprocessorLinesAndAccessSpecifiers() {
    const std::string text =
        "#include <string>\n"
        "#define HERO_HASH \"#\"\n"
        "class Planted {\n"
        "public:\n"
        "    /* a block comment\n"
        "       std::string ghostBlockPath;\n"
        "       spanning lines */\n"
        "    // std::string ghostLinePath;\n"
        "    /*/ std::string ghostOddPath; */\n"
        "    std::string heroPath;\n"
        "private:\n"
        "    std::string heroFile{\"a\"};\n"
        "#if EDITOR\n"
        "    std::string heroTexture;\n"
        "#endif\n"
        "    const char* hash = \"#\"; std::string heroMesh;\n"
        "    std::string tag; /* the next one follows its comment on the same statement */ std::string heroSheet;\n"
        "    std::string note; // #pragma std::string ghostTrailPath;\n"
        "    std::string heroMaterial = \"a;b\";\n"
        "};\n";
    const std::vector<std::string> found = AssetRefs::FindDrift({{"reader.hpp", text}}, {}, {});
    for (const char* member : {"heroPath", "heroFile", "heroTexture", "heroMesh", "heroSheet", "heroMaterial"})
        CHECK_MSG(anyContains(found, std::string("Planted::") + member + " ("), std::string(member) + " is read:" + joined(found));
    CHECK_MSG(!anyContains(found, "ghost"), "and nothing a comment holds is:" + joined(found));
    CHECK_MSG(!anyContains(found, "Planted::tag") && !anyContains(found, "Planted::note"), "nor a name that is no path:" + joined(found));
    CHECK_MSG(found.size() == size_t{6}, "nothing else is said:" + joined(found));
}

// The shapes a path member can be declared in that the first reader did not see (the review pass of S31: each is a member a person would write, and a path added in one of
// them was a quiet hole in the table). Each hero is reported, each ghost is not; the lint is a text scan and says so in its header, and this is the list of what it reads.
static void testTheLintReadsEveryShapeAStringMemberIsDeclaredIn() {
    const std::string text =
        "#include <string>\n"
        "using AliasString = std::string;\n"
        "typedef std::filesystem::path AliasPath;\n"
        "using AliasList = std::vector<std::string>;\n"
        "namespace fs = std::filesystem;\n"
        "struct Shapes {\n"
        "    std::string firstTitle, heroSecondPath;\n"
        "    std::string heroOneFile{\"x\"}, heroTwoTexture = \"y\", plainName;\n"
        "    std::optional<std::string> heroOptionalPath;\n"
        "    std::vector<std::filesystem::path> heroListedPaths;\n"
        "    std::array<std::string, 3> heroFaceTextures;\n"
        "    std::string_view heroViewFile;\n"
        "    const char* heroRawFile = \"x\";\n"
        "    char heroBufferFile[64];\n"
        "    [[maybe_unused]] std::string heroAttributedPath;\n"
        "    std::map<std::string, std::string> heroMeshes;\n"
        "    mutable std::string heroMutableSheet;\n"
        "    const std::string heroConstAtlas = \"a\";\n"
        "    std::vector<std::string> heroInitialisedClips = {\"a\", \"b\"};\n"
        "    std::string heroBracedPath{}, heroLastFile{};\n"
        // Shapes the statement sweep of the review pass showed nothing held: a comment between two tokens, a call with a comma in a default value, a template inside a
        // template, `const` after the type, a leading `::`, a space before `<` or `*`.
        "    std::string/* glue */heroGluedFile;\n"
        "    std::string heroCallPath = std::string(1, 'x'), heroTwinPath;\n"
        "    std::map<int, std::pair<int, std::string>> heroNestedMeshes;\n"
        "    std::string const heroEastConstFile = \"x\";\n"
        "    const char* const heroConstPointerFile = \"x\";\n"
        "    ::std::string heroGlobalQualifiedFile;\n"
        "    std::vector <std::string> heroSpacedTemplateFiles;\n"
        "    const char * heroSpacedPointerFile = \"x\";\n"
        // The ghosts: not members, not strings, not paths.
        "    static std::optional<std::string> ghostStaticPath;\n"
        "    std::string_view GhostDescribe() const;\n"
        "    std::string GhostName(int index) const { return \"\"; }\n"
        "    int ghostPathCount;\n"
        "    std::vector<int> ghostPathIndices;\n"
        "    std::function<std::string(int)> ghostPathOf;\n"
        "    std::string& ghostReferencePath;\n"
        "    float ghostSoundVolume{1.0f};\n"
        "    char ghostLetterFile;\n"
        "};\n"
        "struct Aliased {\n"
        "    AliasString heroAliasedPath;\n"
        "    AliasPath heroTypedefFile;\n"
        "    fs::path heroNamespaceFile;\n"
        "    AliasList heroAliasedClips;\n"
        "    std::vector<AliasString> heroListOfAliasedMeshes;\n"
        "    int ghostAliasCount;\n"
        "};\n"
        "struct alignas(16) Aligned { std::string heroAlignedPath; };\n"
        "struct [[nodiscard]] Attributed final : Shapes { std::string heroAttributedStructPath; };\n"
        "struct Nested {\n"
        "    union { std::string heroUnionFile; int ghostUnionCount; };\n"
        "    struct { std::string heroAnonymousSheet; } inner;\n"
        "};\n"
        "struct WithLiterals {\n"
        "    std::string heroUrlPath = \"http://example.com/a\";\n"
        "    char quote = '\"';\n"
        "    char slash = '/';\n"
        "    int big = 1'000'000'000;\n"
        "    std::string heroAfterLiteralsFile;\n"
        "    std::string raw = R\"x(// no ; comment \" here)x\";\n"
        "    std::string heroAfterRawPath;\n"
        "};\n"
        "struct WithAMacro {\n"
        "#define MEMBERS \\\n"
        "    std::string ghostMacroPath; \\\n"
        "    std::string ghostMacroFile;\n"
        "    std::string heroAfterMacroPath;\n"
        "};\n"
        // Raw strings with an encoding prefix hide what is inside them (each holds a quote, so that read as an ordinary string it would end early and let a member show),
        // and a name that ends in R then a string is not one (a macro that is a string, then a string: legal).
        "struct RawForms {\n"
        "    std::string a = u8R\"(\" ; std::string ghostInU8Path; )\";\n"
        "    std::string b = LR\"x(\" ; std::string ghostInLPath; )x\";\n"
        "    std::string c = uR\"(\" ; std::string ghostInLowerUPath; )\", d = UR\"(\" ; std::string ghostInUpperUPath; )\";\n"
        "    std::string heroAfterPrefixedRawsPath;\n"
        "    const char* e = kFOR\"x\";\n"
        "    const char* f = FOUR\"x\";\n"
        "    const char* g = xLR\"x\";\n"
        "    const char* h = k_R\"x\";\n"
        "    const char* j = k2R\"x\";\n"
        "    std::string heroAfterNamesEndingInRFile;\n"
        "};\n"
        "void Later();\n";
    // A `R"` with no `(` after it anywhere is no raw string either (the header is ill-formed, and the reader must not take the rest of it for the literal).
    const std::string ill = "struct Ill {\n    const char* a = R\"x\";\n    std::string heroAfterAnIllFormedRawPath;\n};\n";
    const std::vector<std::string> found = AssetRefs::FindDrift({{"shapes.hpp", text}, {"ill.hpp", ill}}, {}, {});

    const char* heroes[][2] = {
        {"Shapes", "heroSecondPath"}, {"Shapes", "heroOneFile"}, {"Shapes", "heroTwoTexture"}, {"Shapes", "heroOptionalPath"}, {"Shapes", "heroListedPaths"},
        {"Shapes", "heroFaceTextures"}, {"Shapes", "heroViewFile"}, {"Shapes", "heroRawFile"}, {"Shapes", "heroBufferFile"}, {"Shapes", "heroAttributedPath"},
        {"Shapes", "heroMeshes"}, {"Shapes", "heroMutableSheet"}, {"Shapes", "heroConstAtlas"}, {"Shapes", "heroInitialisedClips"}, {"Shapes", "heroBracedPath"},
        {"Shapes", "heroLastFile"}, {"Shapes", "heroGluedFile"}, {"Shapes", "heroCallPath"}, {"Shapes", "heroTwinPath"}, {"Shapes", "heroNestedMeshes"},
        {"Shapes", "heroEastConstFile"}, {"Shapes", "heroConstPointerFile"}, {"Shapes", "heroGlobalQualifiedFile"}, {"Shapes", "heroSpacedTemplateFiles"},
        {"Shapes", "heroSpacedPointerFile"}, {"Aliased", "heroAliasedPath"}, {"Aliased", "heroTypedefFile"}, {"Aliased", "heroNamespaceFile"}, {"Aliased", "heroAliasedClips"},
        {"Aliased", "heroListOfAliasedMeshes"}, {"Aligned", "heroAlignedPath"}, {"Attributed", "heroAttributedStructPath"}, {"Nested", "heroUnionFile"},
        {"Nested", "heroAnonymousSheet"}, {"WithLiterals", "heroUrlPath"}, {"WithLiterals", "heroAfterLiteralsFile"}, {"WithLiterals", "heroAfterRawPath"},
        {"WithAMacro", "heroAfterMacroPath"}, {"RawForms", "heroAfterPrefixedRawsPath"}, {"RawForms", "heroAfterNamesEndingInRFile"}, {"Ill", "heroAfterAnIllFormedRawPath"},
    };
    for (const auto& hero : heroes) {
        CHECK_MSG(anyContains(found, std::string(hero[0]) + "::" + hero[1] + " ("), std::string(hero[0]) + "::" + hero[1] + " is read:" + joined(found));
    }
    CHECK_MSG(!anyContains(found, "ghost") && !anyContains(found, "GhostDescribe") && !anyContains(found, "GhostName") && !anyContains(found, "firstTitle") &&
                  !anyContains(found, "plainName") && !anyContains(found, "::quote") && !anyContains(found, "::slash") && !anyContains(found, "::big") && !anyContains(found, "::raw"),
              "and no ghost, no function, no name that is no path:" + joined(found));
    CHECK_MSG(found.size() == sizeof(heroes) / sizeof(heroes[0]), "nothing else is said: " + std::to_string(found.size()) + joined(found));
    // The message says what the member's type was read as: a character array is `char[]`, a string is the text of its type.
    CHECK_MSG(anyContains(found, "Shapes::heroBufferFile (char[])") && anyContains(found, "Shapes::heroSecondPath (std::string)"), "and says the type it read:" + joined(found));

    // The same headers with the line endings a Windows checkout has: every answer is the same (a `#define` that continues over lines ends at a backslash before the `\r`).
    std::string crlf;
    for (const char c : text) {
        if (c == '\n') crlf += '\r';
        crlf += c;
    }
    const std::vector<std::string> foundCrlf = AssetRefs::FindDrift({{"shapes.hpp", crlf}, {"ill.hpp", ill}}, {}, {});
    CHECK_MSG(foundCrlf == found, "and a header with CRLF line endings says the same:" + joined(foundCrlf));

    // An alias made in one header is known to the headers after it (in the order the caller gives them), and not to the ones before.
    const std::vector<std::string> across = AssetRefs::FindDrift(
        {{"alias.hpp", "using SharedString = std::string;\n"}, {"user.hpp", "struct Uses { SharedString heroSharedPath; };\n"}}, {}, {});
    CHECK_MSG(across.size() == 1 && anyContains(across, "Uses::heroSharedPath ("), "an alias made in an earlier header is read:" + joined(across));
    const std::vector<std::string> before = AssetRefs::FindDrift(
        {{"user.hpp", "struct Uses { SharedString heroSharedPath; };\n"}, {"alias.hpp", "using SharedString = std::string;\n"}}, {}, {});
    CHECK_MSG(before.empty(), "and one made later is not (the lint says it reads the headers in the order given):" + joined(before));
}

static void testEveryRowIsReachedOnceAndTheMutableVisitSkipsTheDerivedOne() {
    entt::registry registry;
    const entt::entity entity = fillEveryField(registry);

    std::map<std::string, int> counts;
    std::map<std::string, std::string> reached;
    AssetRefs::ForEach(registry, [&](const AssetRef& ref) {
        const std::string key = std::string(ref.row.component) + "." + ref.row.field;
        ++counts[key];
        reached[key] = ref.path;
        if (std::string(ref.row.component) == "EnvironmentSettings") CHECK(ref.entity == entt::null);
        else if (!ref.row.derived) CHECK(ref.entity == entity);
    }, {.bulk = true, .derived = true});
    size_t visits = 0;
    for (const AssetRefRow& row : AssetRefs::Table()) {
        const std::string key = std::string(row.component) + "." + row.field;
        if (row.derived) {
            CHECK_MSG(counts[key] == 2 && reached[key] == "p/clip_b.wav", key + " reaches both clips of the cue");
            visits += 2;
        } else {
            CHECK_MSG(counts[key] == 1 && reached[key] == expectedPath(row), key + " is reached once, through its own field: " + reached[key]);
            visits += 1;
        }
    }
    size_t total = 0;
    for (const auto& [key, n] : counts) total += n;
    CHECK_MSG(total == visits && visits == 41, "no visit beyond the table's rows: " + std::to_string(total));

    // The default asks for neither the overlay (a Bulk tier) nor the cue's clips (another asset's contents).
    counts.clear();
    AssetRefs::ForEach(registry, [&](const AssetRef& ref) { ++counts[std::string(ref.row.component) + "." + ref.row.field]; });
    CHECK_MSG(counts.size() == 38 && !counts.count("MaterialComponent.overlayTexturePath") && !counts.count("AudioSourceComponent.cue->clips"), "the default leaves out the Bulk tier and the derived rows");
    counts.clear();
    AssetRefs::ForEach(registry, [&](const AssetRef& ref) { ++counts[std::string(ref.row.component) + "." + ref.row.field]; }, {.bulk = true});
    CHECK_MSG(counts.size() == 39 && counts.count("MaterialComponent.overlayTexturePath") && !counts.count("AudioSourceComponent.cue->clips"), "bulk adds the overlay and only it");
    counts.clear();
    AssetRefs::ForEach(registry, [&](const AssetRef& ref) { ++counts[std::string(ref.row.component) + "." + ref.row.field]; }, {.derived = true});
    CHECK_MSG(counts.size() == 39 && !counts.count("MaterialComponent.overlayTexturePath") && counts.count("AudioSourceComponent.cue->clips"), "derived adds the clips and only them");

    // The rewriting visit: every row but the derived one, the overlay included, and it writes the FIELD (a reference, not a copy).
    counts.clear();
    AssetRefs::ForEachMutable(registry, [&](AssetRefEdit& edit) {
        ++counts[std::string(edit.row.component) + "." + edit.row.field];
        CHECK(!edit.row.derived);
        edit.path += "!";
    });
    CHECK_MSG(counts.size() == 39 && counts.count("MaterialComponent.overlayTexturePath") && !counts.count("AudioSourceComponent.cue->clips"), "the mutable visit reaches every row but the derived one");
    bool everyFieldWritten = true;
    AssetRefs::ForEach(registry, [&](const AssetRef& ref) { everyFieldWritten = everyFieldWritten && ref.path == expectedPath(ref.row) + "!"; }, {.bulk = true});
    CHECK_MSG(everyFieldWritten, "the mutable visit wrote each field it was handed");
    CHECK_MSG(registry.get<ReflectionProbeComponent>(entity).hdriPath == "p/ReflectionProbeComponent.hdriPath!" && registry.get<MaterialComponent>(entity).glossTexturePath == "p/MaterialComponent.glossTexturePath!",
              "the probe's HDRI and the gloss map are fields of the table");

    // A field that is empty is not a path, and a registry with nothing in it visits nothing.
    entt::registry empty;
    size_t none = 0;
    AssetRefs::ForEach(empty, [&](const AssetRef&) { ++none; }, {.bulk = true, .derived = true});
    registry.get<MeshComponent>(entity).filePath.clear();
    AssetRefs::ForEach(registry, [&](const AssetRef& ref) { if (std::string(ref.row.component) == "MeshComponent") ++none; });
    CHECK_EQ(none, size_t{0});
}

// A source with no cue asks the cue library for nothing, and one whose cue file is not there is a cue row with no clips: neither is a crash, and the first is not even a
// warning ("No cue file at ''") with a negative slot kept for the empty name.
static void testASourceWithNoCueOrAMissingOneNamesNoClips() {
    entt::registry registry;
    registry.emplace<AudioSourceComponent>(registry.create());
    registry.emplace<AudioSourceComponent>(registry.create()).cue = "p/a_cue_nobody_wrote.cue";
    std::vector<std::string> clips, cues;
    AssetRefs::ForEach(registry, [&](const AssetRef& ref) {
        if (std::string(ref.row.field) == "cue") cues.push_back(ref.path);
        if (ref.row.derived) clips.push_back(ref.path);
    }, {.bulk = true, .derived = true});
    CHECK_MSG(clips.empty(), "no clip is named by a cue that is not there");
    CHECK_MSG(cues.size() == size_t{1} && cues[0] == "p/a_cue_nobody_wrote.cue", "the cue itself is named, and the source with none names none");
    CHECK_MSG(SoundCueLibrary::For(registry).Count() == size_t{1}, "and the library was asked about the one file only, not about the empty name: " + std::to_string(SoundCueLibrary::For(registry).Count()));
}

static void testCollectNamesEveryFileWithItsKindAndColourSpace() {
    // What a prefetch calls (X4): the files of a scene, once per field, with what loads them and under which cache key.
    entt::registry registry;
    const entt::entity entity = fillEveryField(registry);
    const std::vector<CollectedAssetRef> all = AssetRefs::Collect(registry, {.bulk = true, .derived = true});
    CHECK_EQ(all.size(), size_t{41});
    const auto find = [&](const std::string& path) -> const CollectedAssetRef* {
        for (const CollectedAssetRef& ref : all) if (ref.path == path) return &ref;
        return nullptr;
    };
    const auto check = [&](const std::string& path, AssetKind kind, TextureSpace space, AssetTier tier, bool derived) {
        const CollectedAssetRef* ref = find(path);
        CHECK_MSG(ref && ref->row && ref->row->kind == kind && ref->row->space == space && ref->row->tier == tier && ref->row->derived == derived, path + " has the kind, colour space and tier of its field");
    };
    check("p/MeshComponent.filePath", AssetKind::Mesh, TextureSpace::None, AssetTier::Standard, false);
    check("p/LodComponent.levels[].filePath", AssetKind::Mesh, TextureSpace::None, AssetTier::Standard, false);
    check("p/ConvexHullColliderComponent.sourcePath", AssetKind::Hull, TextureSpace::None, AssetTier::Standard, false);
    check("p/HeightfieldColliderComponent.sourcePath", AssetKind::Heightmap, TextureSpace::None, AssetTier::Standard, false);
    check("p/MeshColliderComponent.sourcePath", AssetKind::CollisionMesh, TextureSpace::None, AssetTier::Standard, false);
    check("p/MaterialComponent.albedoTexturePath", AssetKind::Texture, TextureSpace::Color, AssetTier::Standard, false);
    check("p/MaterialComponent.normalTexturePath", AssetKind::Texture, TextureSpace::Data, AssetTier::Standard, false);
    check("p/MaterialComponent.ormTexturePath", AssetKind::Texture, TextureSpace::Data, AssetTier::Standard, false);
    check("p/MaterialComponent.glossTexturePath", AssetKind::Texture, TextureSpace::Data, AssetTier::Standard, false);
    check("p/MaterialComponent.emissiveTexturePath", AssetKind::Texture, TextureSpace::Color, AssetTier::Standard, false);
    check("p/MaterialComponent.soilBlend.weightMapPath", AssetKind::Texture, TextureSpace::Data, AssetTier::Standard, false);
    for (const char* soil : {"p/MaterialComponent.soilBlend.soilAPath", "p/MaterialComponent.soilBlend.soilBPath", "p/MaterialComponent.soilBlend.soilCPath",
                             "p/MaterialComponent.soilBlend.soilDPath"})
        check(soil, AssetKind::Texture, TextureSpace::Color, AssetTier::Standard, false);
    check("p/MaterialComponent.overlayTexturePath", AssetKind::Texture, TextureSpace::Color, AssetTier::Bulk, false);
    check("p/BeamComponent.texturePath", AssetKind::Texture, TextureSpace::Color, AssetTier::Standard, false);
    check("p/DecalComponent.materialPath", AssetKind::Material, TextureSpace::None, AssetTier::Standard, false);
    check("p/MaterialComponent.materialPath", AssetKind::Material, TextureSpace::None, AssetTier::Standard, false);
    check("p/MaterialComponent.surfaceShaderPath", AssetKind::SurfaceShader, TextureSpace::None, AssetTier::Standard, false);
    check("p/AudioSourceComponent.soundFile", AssetKind::Audio, TextureSpace::None, AssetTier::Standard, false);
    check("p/AudioSourceComponent.cue", AssetKind::SoundCue, TextureSpace::None, AssetTier::Standard, false);
    check("p/clip_a.wav", AssetKind::Audio, TextureSpace::None, AssetTier::Standard, true);
    check("p/ReflectionProbeComponent.hdriPath", AssetKind::Environment, TextureSpace::None, AssetTier::Standard, false);
    check("p/EnvironmentSettings.hdriPath", AssetKind::Environment, TextureSpace::None, AssetTier::Standard, false);
    check("p/UIImageComponent.path", AssetKind::UIImage, TextureSpace::None, AssetTier::Standard, false);
    check("p/WeaponFeedbackComponent.surfaceTable", AssetKind::SurfaceTable, TextureSpace::None, AssetTier::Standard, false);
    check("p/UIButtonComponent.skin.focused", AssetKind::UIImage, TextureSpace::None, AssetTier::Standard, false);
    check("p/UISliderComponent.handleImage", AssetKind::UIImage, TextureSpace::None, AssetTier::Standard, false);
    const CollectedAssetRef* mesh = find("p/MeshComponent.filePath");
    const CollectedAssetRef* env = find("p/EnvironmentSettings.hdriPath");
    CHECK_MSG(mesh && mesh->entity == entity && env && env->entity == entt::null, "a component's path names its entity, the context's none");
    CHECK_EQ(AssetRefs::Collect(registry).size(), size_t{38});
    CHECK(std::string(AssetKindName(AssetKind::Environment)) == "Environment" && std::string(AssetKindName(AssetKind::UIImage)) == "UIImage" && std::string(AssetKindName(AssetKind::SurfaceTable)) == "SurfaceTable");
}

static void testRepointReachesTheProbeTheGlossAndTheSkin() {
    entt::registry registry;
    const entt::entity entity = fillEveryField(registry);

    // Every path of the scene moves, one move each. The repointer used to have its own list, with no probe HDRI in it.
    std::vector<AssetDatabase::Move> moves;
    AssetRefs::ForEach(registry, [&](const AssetRef& ref) { moves.push_back({"guid", ref.path, "q/" + ref.path.substr(2)}); }, {.bulk = true});
    CHECK_EQ(moves.size(), size_t{39});
    const RepointResult result = RepointAssets(registry, nullptr, moves);
    CHECK_EQ(result.componentFields, size_t{38});
    CHECK_EQ(result.environmentFields, size_t{1});
    CHECK_EQ(result.materialFields, size_t{0});

    CHECK_MSG(registry.get<ReflectionProbeComponent>(entity).hdriPath == "q/ReflectionProbeComponent.hdriPath", "a reflection probe's HDRI follows a rename");
    CHECK_MSG(registry.get<MaterialComponent>(entity).glossTexturePath == "q/MaterialComponent.glossTexturePath", "the gloss map does");
    CHECK_MSG(registry.get<MaterialComponent>(entity).overlayTexturePath == "q/MaterialComponent.overlayTexturePath", "and the overlay");
    CHECK_MSG(registry.get<MaterialComponent>(entity).emissiveTexturePath == "q/MaterialComponent.emissiveTexturePath", "and the emissive map");
    CHECK_MSG(registry.get<MaterialComponent>(entity).soilBlend.weightMapPath == "q/MaterialComponent.soilBlend.weightMapPath" &&
                  registry.get<MaterialComponent>(entity).soilBlend.soilDPath == "q/MaterialComponent.soilBlend.soilDPath",
              "and the soil blend's pictures, the weight map included");
    CHECK_MSG(registry.get<UIButtonComponent>(entity).skin.hover == "q/UIButtonComponent.skin.hover", "and a button's skin");
    CHECK_MSG(registry.get<UISliderComponent>(entity).handleImage == "q/UISliderComponent.handleImage", "and a slider's handle");
    CHECK_MSG(registry.ctx().get<EnvironmentSettings>().hdriPath == "q/EnvironmentSettings.hdriPath", "and the scene's HDRI");
    CHECK_MSG(registry.get<WeaponFeedbackComponent>(entity).surfaceTable == "q/WeaponFeedbackComponent.surfaceTable", "and a weapon's surface table");
    CHECK_MSG(registry.get<LodComponent>(entity).levels[0].filePath == "q/LodComponent.levels[].filePath", "and a level of detail's mesh (a list row)");
    bool all = true;
    AssetRefs::ForEach(registry, [&](const AssetRef& ref) { all = all && ref.path.compare(0, 2, "q/") == 0; }, {.bulk = true});
    CHECK_MSG(all, "every field of every row moved");

    // The clips a cue names are the cue's author's to move: the repointer does not rewrite what it does not own.
    entt::registry second;
    fillEveryField(second);
    const RepointResult clips = RepointAssets(second, nullptr, {{"guid", "p/clip_a.wav", "q/clip_a.wav"}});
    CHECK_EQ(clips.Total(), size_t{0});
}

static void testTheOverlayIsWatchedOnlyWhenAsked() {
    entt::registry registry;
    fillEveryField(registry);
    {
        Rig rig;
        const size_t named = AssetRefs::WatchAll(registry, rig.watcher, {});
        const std::vector<std::string> watched = rig.watcher.WatchedPaths();
        const std::set<std::string> paths(watched.begin(), watched.end());
        CHECK_MSG(paths.count("p/MaterialComponent.glossTexturePath") && paths.count("p/ReflectionProbeComponent.hdriPath") && paths.count("p/EnvironmentSettings.hdriPath"), "the gloss map and both HDRIs are watched");
        CHECK_MSG(paths.count("p/clip_a.wav") && paths.count("p/clip_b.wav") && paths.count("p/AudioSourceComponent.cue"), "a cue and its clips are watched");
        CHECK_MSG(!paths.count("p/MaterialComponent.overlayTexturePath"), "the overlay is not, by default");
        CHECK_EQ(named, size_t{40});
        CHECK_EQ(watched.size(), size_t{40});
        CHECK_MSG(paths.count("p/WeaponFeedbackComponent.surfaceTable"), "a weapon's surface table is watched");
    }
    {
        Rig rig;
        CHECK_EQ(AssetRefs::WatchAll(registry, rig.watcher, {.bulk = true}), size_t{41});
        const std::vector<std::string> watched = rig.watcher.WatchedPaths();
        CHECK_MSG(std::find(watched.begin(), watched.end(), "p/MaterialComponent.overlayTexturePath") != watched.end(), "with the opt-in it is");
    }
}

static void testTheMetaIsWatchedInTheEditorOnly() {
    entt::registry registry;
    fillEveryField(registry);
    {
        Rig rig;
        AssetRefs::WatchAll(registry, rig.watcher, {.meta = true});
        const std::vector<std::string> watched = rig.watcher.WatchedPaths();
        const std::set<std::string> paths(watched.begin(), watched.end());
        // Every picture, in the registry or the HUD's store, has a sidecar that sets how it is read; nothing else does.
        CHECK_MSG(paths.count("p/MaterialComponent.albedoTexturePath.meta") && paths.count("p/MaterialComponent.emissiveTexturePath.meta") && paths.count("p/MaterialComponent.soilBlend.weightMapPath.meta") && paths.count("p/MaterialComponent.soilBlend.soilDPath.meta") && paths.count("p/MaterialComponent.glossTexturePath.meta") && paths.count("p/UIImageComponent.path.meta") &&
                      paths.count("p/UIButtonComponent.skin.pressed.meta") && paths.count("p/UISliderComponent.fillImage.meta") &&
                      paths.count("p/ParticleEmitterComponent.texturePath.meta"),
                  "a picture's .meta is watched");
        CHECK_MSG(!paths.count("p/MeshComponent.filePath.meta") && !paths.count("p/AudioSourceComponent.soundFile.meta") && !paths.count("p/MaterialComponent.materialPath.meta") &&
                      !paths.count("p/EnvironmentSettings.hdriPath.meta") && !paths.count("p/clip_a.wav.meta"),
                  "a mesh, a sound, a material and an HDRI have none that is read");
        CHECK_MSG(!paths.count("p/MaterialComponent.overlayTexturePath.meta"), "and the overlay's is not, without the overlay");
        CHECK_EQ(watched.size(), size_t{40 + 23});
    }
    {
        Rig rig;
        AssetRefs::WatchAll(registry, rig.watcher, {.bulk = true, .meta = true});
        CHECK_EQ(rig.watcher.WatchedCount(), size_t{41 + 24});
    }
    {
        Rig rig;
        AssetRefs::WatchAll(registry, rig.watcher, {});
        bool anyMeta = false;
        for (const std::string& path : rig.watcher.WatchedPaths()) anyMeta = anyMeta || (path.size() > 5 && path.compare(path.size() - 5, 5, ".meta") == 0);
        CHECK_MSG(!anyMeta, "a game's players watch no .meta");
    }
}

// ---- The reload callback, as a seam --------------------------------------------------------------------------------------------------------------------

namespace {

// Fourteen owners in the engine (S25 added the heightmap cache, HP11 the mesh collider cache, HP13 the graph library, HP8 the ragdoll library, HU16 the data registry, HU12's follow-up the weapon surface tables), and one fake that records which of them a path reached and in what order. Each owner answers true only for a path that is in
// its own set, as a registry answers for what it holds, so what a call's answer does to the outcome is held too.
class RecordingTargets : public AssetReload::Targets {
public:
    std::vector<std::string> calls;
    std::map<std::string, std::set<std::string>> held;   // owner name -> the keys it holds

    void NotifyEditor(const std::string& path) override { calls.push_back("editor:" + path); }
    bool InvalidateTexture(const std::string& path) override { return ask("texture", path); }
    bool InvalidateMesh(const std::string& key) override { return ask("mesh", key); }
    bool InvalidateUIImage(const std::string& path) override { return ask("uiimage", path); }
    bool InvalidateEnvironment(const std::string& path) override { return ask("environment", path); }
    bool ReloadMaterial(const std::string& path) override { return ask("material", path); }
    bool ReloadAnimation(const std::string& path) override { return ask("animation", path); }
    bool ReloadAudio(const std::string& path) override { return ask("audio", path); }
    bool InvalidateHull(const std::string& path) override { return ask("hull", path); }
    bool InvalidateHeightmap(const std::string& path) override { return ask("heightmap", path); }
    bool InvalidateMeshCollider(const std::string& path) override { return ask("meshcollider", path); }
    bool ReloadAnimationGraph(const std::string& path) override { return ask("animgraph", path); }
    bool ReloadRagdoll(const std::string& path) override { return ask("ragdoll", path); }
    bool ReloadData(const std::string& path) override { return ask("data", path); }
    bool ReloadSurfaceTable(const std::string& path) override { return ask("surfaces", path); }
    void ClearPrefabCache() override { calls.push_back("prefabs"); }

    bool called(const std::string& call) const { return std::find(calls.begin(), calls.end(), call) != calls.end(); }

private:
    bool ask(const char* owner, const std::string& key) {
        calls.push_back(std::string(owner) + ":" + key);
        const auto it = held.find(owner);
        return it != held.end() && it->second.count(key) > 0;
    }
};

} // namespace

static void testAFileKindReachesTheRegistryThatOwnsIt() {
    // Every owner is asked, in one fixed order, with the key it keys the file by (the mesh registry's is "file:" and the path), and the prefab cache is
    // cleared once and unasked: it is the one owner that cannot say whether it held anything.
    {
        RecordingTargets targets;
        const AssetReload::Outcome outcome = AssetReload::Dispatch("assets/models/crate.gltf", targets);
        const std::vector<std::string> expected = {
            "editor:assets/models/crate.gltf",       "texture:assets/models/crate.gltf", "mesh:file:assets/models/crate.gltf",
            "uiimage:assets/models/crate.gltf",      "environment:assets/models/crate.gltf", "material:assets/models/crate.gltf",
            "animation:assets/models/crate.gltf",    "audio:assets/models/crate.gltf",   "hull:assets/models/crate.gltf",
            "heightmap:assets/models/crate.gltf", "meshcollider:assets/models/crate.gltf", "animgraph:assets/models/crate.gltf",
            "ragdoll:assets/models/crate.gltf",
            "data:assets/models/crate.gltf",         "surfaces:assets/models/crate.gltf", "prefabs"};
        CHECK_MSG(targets.calls == expected, "every owner is told, in the order the engine always told them, and the prefab cache last");
        CHECK_MSG(!outcome.reloaded, "nobody held it: nothing reloaded, so no 'changed on disk' line");
    }

    // One kind per owner: the owner that holds the file is the only one that makes the outcome true, whichever it is.
    struct Kind { const char* owner; const char* path; const char* key; };
    const Kind kinds[] = {
        {"texture", "assets/textures/a.png", "assets/textures/a.png"},
        {"mesh", "assets/models/a.gltf", "file:assets/models/a.gltf"},
        {"uiimage", "assets/ui/a.png", "assets/ui/a.png"},
        {"environment", "assets/sky/a.hdr", "assets/sky/a.hdr"},
        {"material", "assets/materials/a.material", "assets/materials/a.material"},
        {"animation", "assets/models/a.glb", "assets/models/a.glb"},
        {"audio", "assets/audio/a.wav", "assets/audio/a.wav"},
        {"hull", "assets/models/b.obj", "assets/models/b.obj"},
        {"heightmap", "assets/terrain/a.png", "assets/terrain/a.png"},
        {"meshcollider", "assets/models/c.obj", "assets/models/c.obj"},
        {"animgraph", "assets/animation/a.animgraph", "assets/animation/a.animgraph"},
        {"ragdoll", "assets/animation/a.ragdoll", "assets/animation/a.ragdoll"},
        {"data", "assets/data/a.dataasset", "assets/data/a.dataasset"},
        {"surfaces", "assets/materials/a.surfaces", "assets/materials/a.surfaces"},
    };
    for (const Kind& kind : kinds) {
        RecordingTargets targets;
        targets.held[kind.owner].insert(kind.key);
        const AssetReload::Outcome outcome = AssetReload::Dispatch(kind.path, targets);
        CHECK_MSG(outcome.reloaded, std::string("a path only the ") + kind.owner + " holds still reloads");
        CHECK_MSG(targets.calls.size() == size_t{16}, std::string("and the owners after the ") + kind.owner + " are still told: an || would have stopped");
        CHECK_MSG(targets.called(std::string(kind.owner) + ":" + kind.key), std::string("the ") + kind.owner + " is asked with its own key");
    }

    // Two owners holding one file (a .gltf is both a mesh and a rig, and its hull): all of them are asked, and the answer is the OR of them.
    {
        RecordingTargets targets;
        targets.held["mesh"].insert("file:assets/models/a.gltf");
        targets.held["animation"].insert("assets/models/a.gltf");
        targets.held["hull"].insert("assets/models/a.gltf");
        const AssetReload::Outcome outcome = AssetReload::Dispatch("assets/models/a.gltf", targets);
        CHECK(outcome.reloaded);
        CHECK_MSG(targets.calls.size() == size_t{16} && targets.called("hull:assets/models/a.gltf") && targets.called("prefabs"),
                  "a .gltf held by three owners is still sent to all of them and to the prefab cache");
    }

    // The defaults of Targets say "nothing here": a fake that overrides one owner changes nothing for the others, and the real list can grow.
    {
        struct OnlyTheHull : AssetReload::Targets {
            bool InvalidateHull(const std::string&) override { return true; }
        } hullOnly;
        CHECK_MSG(AssetReload::Dispatch("assets/models/a.obj", hullOnly).reloaded, "a target that overrides one owner is enough");
        AssetReload::Targets nobody;
        CHECK_MSG(!AssetReload::Dispatch("assets/models/a.obj", nobody).reloaded, "and a target that overrides none reloads nothing");
    }
}

static void testAMetaFileReloadsOnlyItsTexture() {
    CHECK_MSG(AssetReload::IsMetaPath("assets/textures/a.png.meta"), "a sidecar is one");
    CHECK_MSG(!AssetReload::IsMetaPath("assets/textures/a.png"), "a picture is not");
    CHECK_MSG(!AssetReload::IsMetaPath(".meta") && !AssetReload::IsMetaPath("meta") && !AssetReload::IsMetaPath("assets/a.metadata") && !AssetReload::IsMetaPath("assets/a.meta.png"),
              "nor is a name that only looks like one, or a bare .meta with nothing in front of it");
    CHECK_MSG(!AssetReload::IsMetaPath(""), "an empty path is not");

    // The picture's bytes did not change, so the only owners that can be stale are the two that read the sidecar when they load one (the texture registry
    // and the HUD's image store), and they are asked about THE PICTURE, which is what they key by. The editor is not told (its panels hold files, not
    // sidecars) and the prefab cache is not cleared (a sidecar is in no prefab).
    RecordingTargets targets;
    targets.held["texture"].insert("assets/textures/a.png");
    const AssetReload::Outcome outcome = AssetReload::Dispatch("assets/textures/a.png.meta", targets);
    const std::vector<std::string> expected = {"texture:assets/textures/a.png", "uiimage:assets/textures/a.png"};
    CHECK_MSG(targets.calls == expected, "a sidecar reaches the texture and the UI image of the picture beside it, and nobody else");
    CHECK_MSG(outcome.reloaded, "and the outcome is the texture's answer");

    RecordingTargets onlyTheHud;
    onlyTheHud.held["uiimage"].insert("ui/a.png");
    CHECK_MSG(AssetReload::Dispatch("ui/a.png.meta", onlyTheHud).reloaded, "a HUD image's sidecar reloads through the store alone: the texture's answer is not the only one");

    RecordingTargets nobody;
    CHECK_MSG(!AssetReload::Dispatch("assets/textures/never_loaded.png.meta", nobody).reloaded, "a sidecar of a picture nobody loaded reloads nothing");

    // The path that is only SHAPED like a sidecar goes through the whole list.
    RecordingTargets lookalike;
    AssetReload::Dispatch("assets/a.meta.png", lookalike);
    CHECK_MSG(lookalike.calls.size() == size_t{16}, "a.meta.png is a picture");
}

static void testTheOpenSceneRule() {
    using Change = OpenSceneChange;
    const std::string scene = "assets/scenes/Level1.scene";

    CHECK_MSG(DecideOpenSceneChange(scene, scene, false, false) == Change::Reload, "the open scene, clean, in the editor: read it again");
    CHECK_MSG(DecideOpenSceneChange(scene, scene, true, false) == Change::KeptBecauseEdited, "with unsaved edits: keep them, and say the file changed");
    CHECK_MSG(DecideOpenSceneChange(scene, scene, false, true) == Change::KeptBecausePlaying, "while it is playing: never under the player");
    CHECK_MSG(DecideOpenSceneChange(scene, scene, true, true) == Change::KeptBecausePlaying, "playing beats edited: the edits are the play snapshot's business, not a prompt");
    CHECK_MSG(DecideOpenSceneChange("assets/scenes/Other.scene", scene, false, false) == Change::Ignore, "another scene's file is not the open one");
    CHECK_MSG(DecideOpenSceneChange("assets/scenes/Other.scene", scene, true, true) == Change::Ignore, "and is ignored whatever the editor is doing");
    CHECK_MSG(DecideOpenSceneChange(scene, "", false, false) == Change::Ignore, "an untitled scene is nobody's file");
    CHECK_MSG(DecideOpenSceneChange("", "", false, false) == Change::Ignore, "an empty path is not a change");
    CHECK_MSG(DecideOpenSceneChange("", scene, false, false) == Change::Ignore, "nor is it the open scene");

    // One file under two spellings: the watcher is given the path as a component wrote it, the editor holds the path as the file dialog gave it.
    CHECK_MSG(DecideOpenSceneChange("./assets/scenes/Level1.scene", scene, false, false) == Change::Reload, "a leading ./ is the same file");
    CHECK_MSG(DecideOpenSceneChange("assets\\scenes\\Level1.scene", scene, false, false) == Change::Reload, "a backslash is the same file");
    CHECK_MSG(DecideOpenSceneChange(scene, ".\\assets\\scenes\\Level1.scene", true, false) == Change::KeptBecauseEdited, "on either side, and the rule after it is the same");
}

namespace {
// A context with nothing drawn and nothing to build (the renderer is said to own the textures), so that what ImGui answers about the mouse can be driven by events.
struct HeadlessImGui {
    HeadlessImGui() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 720.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.ConfigInputTrickleEventQueue = false;
        io.AddFocusEvent(true);
    }
    ~HeadlessImGui() { ImGui::DestroyContext(); }
    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};
} // namespace

static void testAnEditTheDirtyFlagHasNotHeardOfIsStillAnUnsavedEdit() {
    // Review of S31: the watcher decides to read the open scene's file again when the scene is "clean", and the flag it read lags the edits (the undo check runs every eighth
    // frame, and not while a gizmo is dragged or a field is edited), so a scene file that settled in that window was read over the edit in flight.
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    SceneManager scenes;
    EditorLayer layer;
    layer.SetSceneManager(&scenes);
    SerializationResult loaded;
    loaded.ok = true;
    layer.OnSceneLoaded(registry, loaded);   // what a load does: the history's present is this scene

    CHECK_MSG(!layer.HasUnsavedEdits(registry) && !scenes.IsDirty(), "a scene nobody touched has no unsaved edits, and asking changes nothing");

    registry.get<TransformComponent>(entity).position.x = 5.0f;   // an edit through a reference, as every inspector widget and the gizmo make it
    CHECK_MSG(!scenes.IsDirty(), "the flag has not heard of it (the precondition of the case: it lags)");
    CHECK_MSG(layer.HasUnsavedEdits(registry), "asked now, the editor looks, and the scene has an unsaved edit");
    CHECK_MSG(scenes.IsDirty(), "and flags it, as the undo check would have a few frames later");
    CHECK_MSG(layer.HasUnsavedEdits(registry), "asked again, it is the flag's answer");

    // What a load makes of it: the flag is cleared and the history's present is the loaded scene, so nothing is an edit.
    scenes.AdoptLoaded("assets/scenes/Level.scene");
    layer.OnSceneLoaded(registry, loaded);
    CHECK_MSG(!layer.HasUnsavedEdits(registry) && !scenes.IsDirty(), "a scene that was just opened has none, whatever it held before");

    // An edit in flight is an unsaved edit and is NOT committed from here: the left button is down, as it is for a gizmo drag or a slider, and a step recorded now would be one
    // of a hundred per drag.
    {
        HeadlessImGui imgui;
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        ImGui::NewFrame();
        registry.get<TransformComponent>(entity).position.x = 9.0f;
        CHECK_MSG(layer.HasUnsavedEdits(registry), "with the left button down the scene is being edited");
        CHECK_MSG(!scenes.IsDirty(), "and the answer touched neither the history nor the flag");
        ImGui::EndFrame();

        ImGui::GetIO().AddMouseButtonEvent(0, false);
        ImGui::NewFrame();
        ImGui::EndFrame();
        CHECK_MSG(layer.HasUnsavedEdits(registry) && scenes.IsDirty(), "released, the same edit is looked at, recorded and flagged");
    }

    // The other half of "in flight": a widget that is active with no button held (a text field being typed in, a slider moved with the keys) is an edit being made as well.
    {
        scenes.AdoptLoaded("assets/scenes/Level.scene");
        layer.OnSceneLoaded(registry, loaded);
        HeadlessImGui imgui;
        ImGui::NewFrame();
        ImGui::Begin("Probe");
        ImGui::SetActiveID(ImGui::GetID("##probe"), ImGui::GetCurrentWindow());   // what a click or a Tab into a field does; the item is "active" with no button held
        CHECK_MSG(ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left), "the case's precondition: a field is active and no button is down");
        registry.get<TransformComponent>(entity).position.x = 11.0f;
        CHECK_MSG(layer.HasUnsavedEdits(registry), "with a field active the scene is being edited");
        CHECK_MSG(!scenes.IsDirty(), "and the answer touched neither the history nor the flag");
        ImGui::End();
        ImGui::EndFrame();
    }

    // Control: with a context and nothing in flight a clean scene is still clean.
    {
        scenes.AdoptLoaded("assets/scenes/Level.scene");
        layer.OnSceneLoaded(registry, loaded);
        HeadlessImGui imgui;
        ImGui::NewFrame();
        CHECK_MSG(!layer.HasUnsavedEdits(registry) && !scenes.IsDirty(), "nothing in flight and nothing changed: clean");
        ImGui::EndFrame();
    }
}

static void testTheOpenScenesAnswerNeverWritesTheStatusLineWhileAGameIsPlaying() {
    // Review of S31: the open scene's file changing is a wall-clock event (the poll runs on the steady clock), and the editor's status line is a row of text drawn
    // ABOVE the viewport panel, so one line of it is a smaller viewport, which is the per-tick ViewportInfo a scene that reads the view (CameraFollowDemo's rig)
    // hashes. Two live editor runs of one scene then diverged by when somebody saved its file. While a game is playing the answer is the log's alone.
    using Change = OpenSceneChange;
    const std::string scene = "assets/scenes/Level1.scene";

    const OpenSceneAnnouncement playing = AnnounceOpenSceneChange(Change::KeptBecausePlaying, scene);
    CHECK_MSG(playing.log.find(scene) != std::string::npos && playing.warn, "the log says which file changed and that the playing scene was left alone, as a warning");
    CHECK_MSG(playing.statusLine.empty(), "and the status line is not touched: it would move the viewport under a running simulation, at a wall-clock moment");
    CHECK_MSG(playing.log.find("playing") != std::string::npos, "the log names the reason");

    // The other answers happen with the editor editing, where no tick runs and the line is what a person is told.
    const OpenSceneAnnouncement reloaded = AnnounceOpenSceneChange(Change::Reload, scene);
    CHECK_MSG(reloaded.log.find(scene) != std::string::npos && !reloaded.warn && reloaded.statusLine.find(scene) != std::string::npos && !reloaded.statusIsError,
              "a clean scene read again is said in the log and on the status line, as information");
    const OpenSceneAnnouncement kept = AnnounceOpenSceneChange(Change::KeptBecauseEdited, scene);
    CHECK_MSG(kept.log.find(scene) != std::string::npos && kept.warn && kept.statusLine.find(scene) != std::string::npos && kept.statusIsError &&
                  kept.statusLine.find("unsaved edits") != std::string::npos,
              "edits kept are said in the log as a warning and on the status line as an error, naming the unsaved edits");

    const OpenSceneAnnouncement ignored = AnnounceOpenSceneChange(Change::Ignore, scene);
    CHECK_MSG(ignored.log.empty() && ignored.statusLine.empty() && !ignored.warn && !ignored.statusIsError, "another file's change says nothing at all");

    // Whichever the scene is, the text is about THAT scene.
    const OpenSceneAnnouncement other = AnnounceOpenSceneChange(Change::KeptBecausePlaying, "assets/scenes/Other.scene");
    CHECK_MSG(other.log.find("Other.scene") != std::string::npos && other.log.find("Level1") == std::string::npos, "the path is the one it was given");
}

// ---- The gaps the sweep left (S31 step 4) ---------------------------------------------------------------------------------------------------------------

static void testAnEnginesOwnMetaWriteIsNotReadBackAsAnEdit() {
    // The Texture Import panel rewrites a picture's .meta and calls the reload hook; the editor now watches that .meta (a person edits it in another
    // program as well), so without the acknowledgement the watcher would read the panel's own write back a moment later as a second change and reload
    // the picture again.
    const fs::path folder = scratchFolder("ownmeta");
    const std::string picture = (folder / "pic.png").generic_string();
    const std::string meta = picture + ".meta";
    write(picture, "pixels");
    write(meta, "{ \"Filter\": \"linear\" }");

    Rig rig(true);
    rig.watcher.Watch(meta);
    std::vector<std::string> reloaded;
    const AssetReload::ReloadFunction hook =
        AssetReload::AfterTheEnginesOwnMetaWrite(rig.watcher, [&](const std::string& path) { reloaded.push_back(path); });

    writeAsALaterEdit(meta, "{ \"Filter\": \"nearest\" }");   // what the panel did
    hook(picture);
    CHECK_MSG(reloaded.size() == size_t{1} && reloaded[0] == picture, "the hook reloads the picture the panel changed, once");
    CHECK_MSG(rig.runFor(1.0) == size_t{0}, "and the sidecar it wrote is not read back as somebody else's edit");

    writeAsALaterEdit(meta, "{ \"Filter\": \"linear\" }");   // somebody else, in another program
    CHECK_MSG(rig.runFor(1.0) == size_t{1} && rig.fired[0] == meta, "while an edit made by somebody else still fires");

    // A sidecar nobody watched yet is the same call: the panel can be opened on a picture the scene does not name.
    Rig other(true);
    const AssetReload::ReloadFunction otherHook = AssetReload::AfterTheEnginesOwnMetaWrite(other.watcher, [](const std::string&) {});
    otherHook(picture);
    CHECK_MSG(other.watcher.WatchedCount() == size_t{1}, "and a sidecar that was not watched is now, from the state the engine left it in");
    CHECK_MSG(other.runFor(1.0) == size_t{0}, "without firing for the write that was acknowledged");
}

static void testASceneSaveIsNotReadBackAsAnEdit() {
    const fs::path folder = scratchFolder("scenesave");
    const std::string path = (folder / "Level.scene").generic_string();
    entt::registry registry;
    SceneManager scenes;
    scenes.AdoptLoaded(path);
    CHECK(scenes.Save(registry).ok);

    // The file looks a minute old, so that the save below is a change the watcher can see whatever the file system's clock is like.
    std::error_code ec;
    fs::last_write_time(path, fs::last_write_time(path, ec) - std::chrono::seconds(60), ec);

    Rig rig(true);
    rig.watcher.Watch(path);
    std::vector<std::string> saved;
    scenes.SetSavedHook([&](const std::string& writtenPath) {
        saved.push_back(writtenPath);
        rig.watcher.Acknowledge(writtenPath);
    });

    scenes.MarkDirty();
    CHECK(scenes.Save(registry).ok);
    CHECK_MSG(saved.size() == size_t{1} && saved[0] == path, "a save tells the hook the path it wrote");
    CHECK_MSG(rig.runFor(1.0) == size_t{0}, "and the editor's own save is not read back as a change to reload over its undo history");

    // Save As names the new file, and a refused save names nothing: the file is not written, so there is nothing to say was the engine's.
    const std::string other = (folder / "Other.scene").generic_string();
    CHECK(scenes.SaveAs(registry, other).ok);
    CHECK_MSG(saved.size() == size_t{2} && saved[1] == other, "Save As tells it the path it was given");
    const std::string impossible = (folder / "Level.scene" / "inside.scene").generic_string();   // under a FILE
    CHECK(!scenes.SaveAs(registry, impossible).ok);
    CHECK_MSG(saved.size() == size_t{2}, "a save that failed tells nobody");
    // The same through Save, which writes the scene's own path: made unwritable by adopting a path under a file.
    scenes.AdoptLoaded(impossible);
    CHECK(!scenes.Save(registry).ok);
    CHECK_MSG(saved.size() == size_t{2}, "nor does a Save that failed");

    // Control: a write by somebody else to the file the watcher holds is still a change.
    writeAsALaterEdit(path, "{\"Entities\": []}");
    CHECK_MSG(rig.runFor(1.0) == size_t{1}, "an edit made in another program still fires");
}

static void testTheEnvironmentSlotsRememberWhatTheyWereBuiltFromAndForgetOnRequest() {
    EnvironmentSlots<3> slots;
    CHECK_MSG(slots.Wants(0, "", 1.0f), "a fresh set builds slot 0 on the first frame (the constant cube a scene with no HDRI is lit by), as it always did");
    CHECK_MSG(slots.Wants(1, "a.hdr", 1.0f), "and any slot that is asked for a file");
    CHECK_MSG(slots.Mask() == 0u && !slots.NeedsClearing(1), "holding nothing");

    slots.Record(0, "", 1.0f, false);
    CHECK_MSG(!slots.Wants(0, "", 1.0f), "a slot built from what is asked is not built again");
    CHECK_MSG(slots.Wants(0, "", 2.0f) && slots.Wants(0, "b.hdr", 1.0f), "a different intensity or a different file is");

    slots.Record(0, "a.hdr", 1.0f, true);
    slots.Record(1, "b.hdr", 0.5f, true);
    slots.Record(2, "a.hdr", 1.0f, false);   // asked for, and the read failed: it holds the name and no map
    CHECK_MSG(slots.Mask() == 0b011u, "the mask is one bit a slot holding a map");
    CHECK_MSG(slots.HasMap(1) && !slots.HasMap(2) && slots.Path(1) == "b.hdr" && slots.Intensity(1) == 0.5f, "and each slot answers what it holds");
    CHECK_MSG(slots.NeedsClearing(2), "a slot that holds a name needs clearing though it holds no map");

    // The file changed: the slots built from it want building again, and no others.
    CHECK_MSG(slots.Invalidate("a.hdr") == size_t{2}, "two slots were built from a.hdr");
    CHECK_MSG(slots.Wants(0, "a.hdr", 1.0f) && !slots.Wants(1, "b.hdr", 0.5f) && slots.Wants(2, "a.hdr", 1.0f), "exactly those want it, for the same path and intensity as before");
    CHECK_MSG(slots.Stale(0) && !slots.Stale(1), "that is what stale says");
    CHECK_MSG(slots.Mask() == 0b011u, "the old cubes go on lighting until the new ones are ready: the mask does not move");
    CHECK_MSG(slots.Wants(0, "", 1.0f), "and a stale slot is built again whatever is asked of it next, so a scene that dropped the file meanwhile still lets go of it");

    slots.Record(0, "a.hdr", 1.0f, true);
    CHECK_MSG(!slots.Stale(0) && !slots.Wants(0, "a.hdr", 1.0f), "building it again ends the question");
    CHECK_MSG(slots.Wants(2, "a.hdr", 1.0f), "the other slot's own build is its own");
    slots.Clear(2);
    CHECK_MSG(!slots.Stale(2) && !slots.NeedsClearing(2) && slots.Path(2).empty() && slots.Intensity(2) == 1.0f, "a slot given back holds nothing, stale or not");

    CHECK_MSG(slots.Invalidate("") == size_t{0}, "an empty path names no file: a slot holding no HDRI is not stale");
    CHECK_MSG(slots.Invalidate("never_loaded.hdr") == size_t{0} && !slots.Wants(1, "b.hdr", 0.5f), "nor does a file no slot was built from");
    CHECK_MSG(slots.Invalidate("b.hdr") == size_t{1} && slots.Invalidate("b.hdr") == size_t{1}, "asking twice before it is built is still one slot, twice");
    slots.Record(1, "b.hdr", 0.5f, false);
    CHECK_MSG(!slots.Stale(1) && slots.HasMap(1) && slots.Mask() == 0b011u,
              "a RE-read of a file the slot held a map of that fails is no longer stale and keeps the map: the cubes are still the file's last good ones (review of S31)");

    // Giving back a slot that HOLDS a map (the case above gave back one that held only a name): the mask loses its bit and the slot is the constant cube again.
    EnvironmentSlots<2> held;
    held.Record(0, "x.hdr", 3.0f, true);
    held.Record(1, "y.hdr", 2.0f, true);
    CHECK_MSG(held.Mask() == 0b11u && held.NeedsClearing(0) && held.NeedsClearing(1), "two slots hold a map each");
    held.Clear(0);
    CHECK_MSG(!held.HasMap(0) && held.Mask() == 0b10u && !held.NeedsClearing(0) && held.Intensity(0) == 1.0f && held.Path(0).empty(), "a slot given back no longer holds its map, so the shader is not told it does");
    CHECK_MSG(held.HasMap(1) && held.Path(1) == "y.hdr" && held.Intensity(1) == 2.0f, "and its neighbour is untouched");
}

static void testAReReadThatFailsKeepsTheCubesTheSlotHadAndNothingElseDoes() {
    // Review of S31: a file edited into one that will not read (a tool that truncates first and writes after, a format the loader refuses) used to give the slot
    // back its path and intensity with NO MAP, so the shader was told the scene had no environment and fell to the analytic hemisphere, while every comment, the log line
    // and UPGRADING said the old cubes kept lighting it. EnvironmentProbe::Load fails before it touches the cubes, so they were there and unused.
    EnvironmentSlots<3> slots;
    slots.Record(0, "sky.hdr", 1.0f, true);
    slots.Record(1, "room.hdr", 0.5f, true);
    slots.Record(2, "empty.hdr", 1.0f, false);   // a slot whose first read failed: it never held a map

    // The file of slot 0 was edited into garbage: stale, and the build fails.
    CHECK_EQ(slots.Invalidate("sky.hdr"), size_t{1});
    CHECK_MSG(slots.Wants(0, "sky.hdr", 1.0f), "it wants building again");
    slots.Record(0, "sky.hdr", 1.0f, false);
    CHECK_MSG(slots.HasMap(0) && (slots.Mask() & 1u) != 0u, "the failed re-read keeps the map: the shader is still told there is an environment");
    CHECK_MSG(!slots.Stale(0) && !slots.Wants(0, "sky.hdr", 1.0f), "and the file is tried once, not every frame: the slot is no longer stale and asks for nothing new");
    CHECK_MSG(slots.Path(0) == "sky.hdr" && slots.Intensity(0) == 1.0f, "it holds what it was asked for");

    // The next good save is read as the first was.
    CHECK_EQ(slots.Invalidate("sky.hdr"), size_t{1});
    slots.Record(0, "sky.hdr", 1.0f, true);
    CHECK_MSG(slots.HasMap(0) && !slots.Stale(0), "a good re-read ends it as it always did");

    // Only a RE-read of the SAME file keeps anything. A slot that is not stale and fails (nothing was invalidated: the file was gone or the scene changed it) has no map,
    CHECK_MSG(!slots.Stale(1), "slot 1 is not stale");
    slots.Record(1, "room.hdr", 0.5f, false);
    CHECK_MSG(!slots.HasMap(1) && (slots.Mask() & 2u) == 0u, "a build that was not a re-read and failed holds no map");
    // and neither does one asked for ANOTHER file while its old one was stale: the old cubes are another file's.
    slots.Record(1, "room.hdr", 0.5f, true);
    CHECK_EQ(slots.Invalidate("room.hdr"), size_t{1});
    slots.Record(1, "other.hdr", 0.5f, false);
    CHECK_MSG(!slots.HasMap(1) && !slots.Stale(1), "a failed read of a different file than the stale one holds no map: those cubes are not what the scene now asks for");

    // A slot that held no map has none to keep.
    CHECK_EQ(slots.Invalidate("empty.hdr"), size_t{1});
    slots.Record(2, "empty.hdr", 1.0f, false);
    CHECK_MSG(!slots.HasMap(2) && !slots.Stale(2), "a stale slot that never held a map still holds none after a failed read");

    // The slot's own record of the intensity is what was asked, kept or not.
    EnvironmentSlots<2> louder;
    louder.Record(0, "a.hdr", 1.0f, true);
    louder.Invalidate("a.hdr");
    louder.Record(0, "a.hdr", 2.0f, false);
    CHECK_MSG(louder.HasMap(0) && louder.Intensity(0) == 2.0f && !louder.Wants(0, "a.hdr", 2.0f), "an intensity asked for in the same frame is recorded as tried, so the failure is not retried every frame");

    // A slot given back after a kept map is still given back.
    louder.Clear(0);
    CHECK_MSG(!louder.HasMap(0) && louder.Mask() == 0u, "and Clear still lets go of a kept map");
}

static void testAPendingLoadIsOneTicketUntilItIsAppliedOrVoided() {
    // S21 A2: an HDRI is convolved in a job, so a slot is asked for its file on every frame while the load runs, and a result can arrive after the scene asks
    // for something else. A ticket names one request; a result is applied only while its ticket is Live.
    using Slots = EnvironmentSlots<3>;
    Slots slots;

    const Slots::Asked first = slots.Ask(0, "a.hdr", 1.0f);
    CHECK_MSG(first.answer == Slots::Answer::Start && first.ticket != 0u, "a fresh slot asked for a file starts a load");
    CHECK_MSG(slots.Pending(0) && slots.Live(0, first.ticket), "and it is pending");
    CHECK_MSG(!slots.Live(0, 0u) && !slots.Live(1, first.ticket), "no ticket is live, and a ticket is its slot's own");
    const Slots::Asked again = slots.Ask(0, "a.hdr", 1.0f);
    CHECK_MSG(again.answer == Slots::Answer::InFlight && again.ticket == first.ticket, "asked again while it loads, nothing new starts");
    CHECK_MSG(slots.Stale(0) == false && slots.Mask() == 0u, "and nothing is recorded until the result is");

    // Another file, or another intensity, voids the first.
    const Slots::Asked other = slots.Ask(0, "b.hdr", 1.0f);
    CHECK_MSG(other.answer == Slots::Answer::Start && other.ticket != first.ticket && !slots.Live(0, first.ticket) && slots.Live(0, other.ticket), "a change of path starts again and voids the first");
    const Slots::Asked louder = slots.Ask(0, "b.hdr", 2.0f);
    CHECK_MSG(louder.answer == Slots::Answer::Start && louder.ticket != other.ticket && !slots.Live(0, other.ticket), "and so does a change of intensity");

    // The result is recorded: the request is over.
    slots.Record(0, "b.hdr", 2.0f, true);
    CHECK_MSG(!slots.Pending(0) && !slots.Live(0, louder.ticket), "a recorded result ends its ticket");
    CHECK_MSG(slots.Ask(0, "b.hdr", 2.0f).answer == Slots::Answer::UpToDate, "and the slot then holds what is asked");

    // The scene asks for what the slot already holds while something else is pending: that is no longer wanted.
    const Slots::Asked away = slots.Ask(0, "c.hdr", 1.0f);
    CHECK(away.answer == Slots::Answer::Start);
    const Slots::Asked back = slots.Ask(0, "b.hdr", 2.0f);
    CHECK_MSG(back.answer == Slots::Answer::UpToDate && back.ticket == 0u && !slots.Live(0, away.ticket) && !slots.Pending(0),
              "asking for what is held voids the request for something else");
    CHECK_MSG(slots.HasMap(0) && slots.Path(0) == "b.hdr", "and leaves what is held alone");

    // Invalidating a path that is only pending (a first load, with nothing recorded): InvalidateEnvironment must say yes and the watcher log it,
    // and the old bytes' result must not be applied.
    const Slots::Asked loading = slots.Ask(1, "p.hdr", 1.0f);
    CHECK_EQ(slots.Invalidate("p.hdr"), size_t{1});
    CHECK_MSG(!slots.Live(1, loading.ticket) && !slots.Pending(1), "the file changed while it was being read: that result is void");
    const Slots::Asked reread = slots.Ask(1, "p.hdr", 1.0f);
    CHECK_MSG(reread.answer == Slots::Answer::Start && reread.ticket != loading.ticket, "and the next frame starts it over");
    CHECK_EQ(slots.Invalidate("unrelated.hdr"), size_t{0});
    CHECK_MSG(slots.Live(1, reread.ticket), "another file's edit leaves it alone");

    // A recorded file being re-read, and edited again before the re-read is done: one slot, counted once, and still stale until Record.
    slots.Record(1, "p.hdr", 1.0f, true);
    CHECK_EQ(slots.Invalidate("p.hdr"), size_t{1});
    const Slots::Asked rebuild = slots.Ask(1, "p.hdr", 1.0f);
    CHECK_MSG(rebuild.answer == Slots::Answer::Start && slots.Stale(1), "a stale slot starts a load and stays stale while it runs");
    CHECK_MSG(slots.Ask(1, "p.hdr", 1.0f).answer == Slots::Answer::InFlight, "one load for it");
    CHECK_EQ(slots.Invalidate("p.hdr"), size_t{1});
    CHECK_MSG(!slots.Live(1, rebuild.ticket) && slots.Stale(1) && slots.HasMap(1), "the recorded and the pending path are one slot; the old cubes still light it");
    const Slots::Asked once = slots.Ask(1, "p.hdr", 1.0f);
    CHECK(once.answer == Slots::Answer::Start);
    slots.Record(1, "p.hdr", 1.0f, true);
    CHECK_MSG(!slots.Stale(1) && !slots.Live(1, once.ticket), "Record ends it");

    // A slot no probe claims any more, whose first load is still pending: it has no path and no map, so NeedsClearing says no, and only Cancel stops its result.
    const Slots::Asked gone = slots.Ask(2, "room.hdr", 1.0f);
    CHECK_MSG(!slots.NeedsClearing(2), "there is nothing to clear while the first load runs");
    slots.Cancel(2);
    CHECK_MSG(!slots.Live(2, gone.ticket) && !slots.Pending(2), "so the unclaimed slot's request is cancelled before that question");
    CHECK_MSG(slots.Ask(2, "room.hdr", 1.0f).answer == Slots::Answer::Start, "and a probe that comes back starts again");

    // Giving a slot back voids what it was loading; a change to the constant colour is a request like any other.
    const Slots::Asked leaving = slots.Ask(0, "d.hdr", 1.0f);
    slots.Clear(0);
    CHECK_MSG(!slots.Live(0, leaving.ticket) && !slots.Pending(0) && !slots.HasMap(0), "Clear voids it");
    slots.Record(0, "d.hdr", 1.0f, true);
    CHECK(slots.Ask(0, "", 1.0f).answer == Slots::Answer::Start);
    slots.Record(0, "", 1.0f, false);
    CHECK_MSG(slots.Ask(0, "", 1.0f).answer == Slots::Answer::UpToDate && !slots.HasMap(0), "an empty path is loaded as a constant and recorded like any other");

    // Tickets are never reused, so a late result of one slot can never pass for another's.
    Slots unique;
    const uint64_t one = unique.Ask(0, "x.hdr", 1.0f).ticket;
    const uint64_t two = unique.Ask(1, "x.hdr", 1.0f).ticket;
    unique.Cancel(0);
    const uint64_t three = unique.Ask(0, "x.hdr", 1.0f).ticket;
    CHECK_MSG(one != two && two != three && one != three, "every request has its own ticket");
}

// ---- What this suite has always held: on real files, with the clock faked ------------------------------------------------------------------------------

static void testAnUnchangedFileNeverFires() {
    const fs::path folder = scratchFolder("quiet");
    const std::string path = (folder / "quiet.txt").generic_string();
    write(path, "original");

    Rig rig(true);
    rig.watcher.Watch(path);

    CHECK_EQ(rig.watcher.WatchedCount(), size_t{1});

    // The first poll is the one that matters: Watch records the CURRENT write
    // time, so an asset already on disk must not be treated as new.
    CHECK_EQ(rig.frame(), size_t{0});
    CHECK_EQ(rig.runFor(2.0), size_t{0});
    CHECK_MSG(rig.fired.empty(), "an untouched file must never fire");
}

static void testAChangedFileFiresOnceWithItsPath() {
    const fs::path folder = scratchFolder("edit");
    const std::string path = (folder / "edit.txt").generic_string();
    write(path, "original");

    Rig rig(true);
    rig.watcher.Watch(path);
    CHECK_EQ(rig.runFor(1.0), size_t{0});

    writeAsALaterEdit(path, "edited");

    CHECK_EQ(rig.runFor(1.0), size_t{1});
    CHECK_EQ(rig.fired.size(), size_t{1});
    CHECK_MSG(!rig.fired.empty() && rig.fired[0] == path, "the callback must name the file that changed");

    // And exactly once: the new write time is adopted, so a second poll with no
    // further edit is silent. Firing every poll would re-read the asset every
    // frame for the rest of the run.
    CHECK_EQ(rig.runFor(2.0), size_t{0});
    CHECK_EQ(rig.fired.size(), size_t{1});
}

static void testADeletedFileDoesNotFire() {
    // A missing asset is already handled by the registries' visible fallbacks.
    // Reloading on delete would swap a working texture for a checkerboard the
    // moment someone dragged a file in Explorer.
    const fs::path folder = scratchFolder("delete");
    const std::string path = (folder / "delete.txt").generic_string();
    write(path, "here");

    Rig rig(true);
    rig.watcher.Watch(path);
    CHECK_EQ(rig.runFor(1.0), size_t{0});

    std::remove(path.c_str());
    CHECK_MSG(rig.runFor(2.0) == size_t{0}, "a deleted file must not fire a reload");
    CHECK_EQ(rig.fired.size(), size_t{0});
}

static void testARestoredFileFiresAgain() {
    // Several art tools write by deleting and recreating rather than in place,
    // so a file that comes back has to count as changed even if the timestamp
    // were somehow identical.
    const fs::path folder = scratchFolder("restore");
    const std::string path = (folder / "restore.txt").generic_string();
    write(path, "here");

    Rig rig(true);
    rig.watcher.Watch(path);
    CHECK_EQ(rig.runFor(1.0), size_t{0});

    std::remove(path.c_str());
    CHECK_EQ(rig.runFor(1.0), size_t{0});

    write(path, "back");
    // Within the back-off a path that was gone has grown, and the settle delay: a handful of seconds at the most.
    CHECK_MSG(rig.runFor(6.0) == size_t{1}, "a file that reappears must fire");
    CHECK_EQ(rig.fired.size(), size_t{1});
}

static void testWatchingTheSamePathTwiceIsOneEntry() {
    const fs::path folder = scratchFolder("dupe");
    const std::string path = (folder / "dupe.txt").generic_string();
    write(path, "x");

    AssetWatcher watcher;
    watcher.Watch(path);
    watcher.Watch(path);
    watcher.Watch(path);
    CHECK_MSG(watcher.WatchedCount() == size_t{1},
              "re-watching must be a no-op, since the frame loop calls it every frame");

    watcher.Forget(path);
    CHECK_EQ(watcher.WatchedCount(), size_t{0});

    // And a no-op that costs nothing: the sweep names every path again every eighth frame, and a look for each would be the cost it exists to remove.
    Rig rig;
    rig.files["a.png"] = {10, 10};
    rig.watcher.Watch("a.png");
    rig.watcher.Watch("a.png");
    rig.watcher.Watch("a.png");
    CHECK_MSG(rig.looksOf("a.png") == size_t{1} && rig.watcher.TotalStats() == uint64_t{1}, "three Watch calls are one look: " + std::to_string(rig.looksOf("a.png")));
    rig.watcher.Watch("");
    CHECK_MSG(rig.watcher.WatchedCount() == size_t{1} && rig.watcher.TotalStats() == uint64_t{1}, "and an empty path is nothing");
    // The place it was given is the first one's: a path watched twice does not use up the next path's.
    Rig once, twice;
    once.files["a.png"] = twice.files["a.png"] = {10, 10};
    once.files["b.png"] = twice.files["b.png"] = {10, 10};
    once.watcher.Watch("a.png");
    once.watcher.Watch("b.png");
    twice.watcher.Watch("a.png");
    twice.watcher.Watch("a.png");
    twice.watcher.Watch("b.png");
    once.runFor(1.0);
    twice.runFor(1.0);
    CHECK_MSG(once.looks["b.png"] == twice.looks["b.png"], "so b.png is looked at at the same times whether or not a.png was named twice");
}

static void testAMissingPathIsHarmless() {
    Rig rig(true);

    rig.watcher.Watch("test_watch_never_existed_8812.png");
    CHECK_EQ(rig.runFor(2.0), size_t{0});
    CHECK_EQ(rig.fired.size(), size_t{0});

    rig.watcher.Watch("");
    CHECK_MSG(rig.watcher.WatchedCount() == size_t{1}, "an empty path is not watched at all");
}

static void testAnAcknowledgedWriteDoesNotFire() {
    // The engine writes assets too. The inspector edits a .material in place
    // and saves it, so without this the next poll reads the file back over the
    // values still being dragged - which looks harmless, because it reads back
    // what was just written, right up to the frame where the slider has moved
    // on and the reload discards that frame's edit.
    const fs::path folder = scratchFolder("ack");
    const std::string path = (folder / "ack.txt").generic_string();
    write(path, "original");

    Rig rig(true);
    rig.watcher.Watch(path);
    CHECK_EQ(rig.runFor(1.0), size_t{0});

    writeAsALaterEdit(path, "written by the engine");
    rig.watcher.Acknowledge(path);

    CHECK_MSG(rig.runFor(2.0) == size_t{0}, "an acknowledged write must not fire");
    CHECK_EQ(rig.fired.size(), size_t{0});

    // And the watcher is not deafened: the NEXT change, made by somebody else,
    // still fires. Acknowledging must adopt one write, not stop watching.
    writeAsALaterEdit(path, "edited in another program");

    CHECK_MSG(rig.runFor(1.0) == size_t{1}, "acknowledging must not stop later changes firing");
    CHECK_EQ(rig.fired.size(), size_t{1});
}

static void testAcknowledgingAnUnwatchedPathStartsWatchingIt() {
    // Create() writes a file that nothing was watching yet, and the natural
    // thing to write at the call site is Acknowledge. Making that mean "watch
    // from here" removes the ordering trap where a Watch/Acknowledge pair in
    // the wrong order fires once on the file it just made.
    const fs::path folder = scratchFolder("acknew");
    const std::string path = (folder / "acknew.txt").generic_string();
    write(path, "fresh");

    Rig rig(true);
    rig.watcher.Acknowledge(path);
    CHECK_EQ(rig.watcher.WatchedCount(), size_t{1});
    CHECK_EQ(rig.runFor(1.0), size_t{0});
    CHECK_EQ(rig.fired.size(), size_t{0});
}

static void testACallbackMayWatchMorePaths() {
    // Reloading an asset reads the assets it names - a .material names three
    // textures - so a callback watching something new is ordinary, not exotic.
    //
    // Firing from inside the scan made that undefined: watching and forgetting
    // both mutate the map the loop is walking, and an insert that tips the load
    // factor rehashes it while an erase frees the node the iterator is on.
    //
    // What this test pins is the CONTRACT, not the crash. The old code passes
    // it: MSVC's unordered_map happens to survive both, so no assertion this
    // file could make would go red on the version that fires mid-scan. The
    // reason to collect first is that the standard says those iterators are
    // invalidated, and the implementations that act on it are the ones nobody
    // here runs. What is checked below is what re-pointing will depend on -
    // that after a callback swaps a path, the watch set is exactly what it
    // asked for.
    const fs::path folder = scratchFolder("reentrant");
    const std::string path = (folder / "reentrant.txt").generic_string();
    write(path, "original");

    Rig rig(true);
    int fired = 0;
    rig.watcher.SetCallback([&](const std::string& changed) {
        ++fired;
        // Exactly the shape re-pointing needs: an asset moved, so stop watching
        // where it was and start watching where it is. Both halves mutate the
        // map the scan is walking.
        rig.watcher.Forget(changed);
        for (int i = 0; i < 64; ++i) {
            rig.watcher.Watch("test_watch_reentrant_extra_" + std::to_string(i) + ".txt");
        }
    });
    rig.watcher.Watch(path);
    CHECK_EQ(rig.runFor(1.0), size_t{0});

    writeAsALaterEdit(path, "edited");

    CHECK_MSG(rig.runFor(1.0) == size_t{1}, "the edit must still be reported");
    CHECK_EQ(fired, 1);
    CHECK_MSG(rig.watcher.WatchedCount() == size_t{64},
              "the callback's watches must stick and its forget must take effect");
}

static void runTests() {
    const ::test::OwnTempFolder ownTemp("assetwatcher");
    testTheOptionsAreTheDocumentedDefaults();
    testThePureArithmeticOfTheCostModelHoldsItsBits();
    testAThousandPathsCostAboutASixteenthOfThemAFrame();
    testAHitchDoesNotPutEveryPathOnOneFrameAgain();
    testAPathThatNeverStatsBacksOffExponentially();
    testAReappearingFileStillFiresWithinTheBackedOffInterval();
    testABackOffNeverPassesTheCeilingOrUndercutsTheInterval();
    testASuccessEndsABackOff();
    testAnEditedFileFiresAfterOneIntervalAndASettleDelayAtMost();
    testTheSweepPacerIsDueFirstEveryEighthAndOnRequest();
    testAFileStillBeingWrittenDoesNotFire();
    testAChangeCostsOneExtraLookAndNoMoreAndTheTwoLooksAreASettleIntervalApart();
    testAFileThatChangesUnderAnUnchangedTimeIsStillChanged();
    testAFailedStatKeepsAChangePending();
    testAChangedBackFileDoesNotFire();
    testAChangeSeenAgainAfterItWasCancelledNeedsItsOwnSettling();
    testAFileThatWentAndCameBackAsItWasIsAFileThatCameBack();
    testAZeroSizedFileNeverSettles();
    testTheWaitAfterAnUnsettledLookIsHeldToItsBits();
    testAPathThatStaysPendingIsLookedAtLessOftenAndStillFiresWhenItSettles();
    testTheCountOfUnsettledLooksStartsOverWithEachChange();
    testAChangeRightAfterASlowOneIsDecidedAtTheSettleInterval();
    testAFolderIsWatchedPerExtension();
    testAPathWatchedFromWhatItsDataWasReadFromIsComparedWithThatAndNotWithTheFileAsItIs();
    testAcknowledgeClearsAPendingChange();
    testAcknowledgeForgetsWhatTheChangeWasPendingOn();
    testAcknowledgeAdoptsWhatItFound();
    testAWatchedFolderIsLookedAtOnTheSameTermsAsAFile();
    testTheDefaultStatAndListAreTheFileSystemsAndAreDeterministic();
    testClearForgetsEveryPathAndFolder();
    testCallbacksFireInPathOrder();
    testANewPrefabInTheWatchedFolderIsWatched();
    testTheTableAndTheHeadersAgree();
    testTheLintReadsEverySuffixItClaimsAndNoOther();
    testTheLintReaderTakesOutCommentsPreprocessorLinesAndAccessSpecifiers();
    testTheLintReadsEveryShapeAStringMemberIsDeclaredIn();
    testASourceWithNoCueOrAMissingOneNamesNoClips();
    testEveryRowIsReachedOnceAndTheMutableVisitSkipsTheDerivedOne();
    testCollectNamesEveryFileWithItsKindAndColourSpace();
    testRepointReachesTheProbeTheGlossAndTheSkin();
    testTheOverlayIsWatchedOnlyWhenAsked();
    testTheMetaIsWatchedInTheEditorOnly();
    testAFileKindReachesTheRegistryThatOwnsIt();
    testAMetaFileReloadsOnlyItsTexture();
    testTheOpenSceneRule();
    testTheOpenScenesAnswerNeverWritesTheStatusLineWhileAGameIsPlaying();
    testAnEditTheDirtyFlagHasNotHeardOfIsStillAnUnsavedEdit();
    testAnEnginesOwnMetaWriteIsNotReadBackAsAnEdit();
    testASceneSaveIsNotReadBackAsAnEdit();
    testTheEnvironmentSlotsRememberWhatTheyWereBuiltFromAndForgetOnRequest();
    testAReReadThatFailsKeepsTheCubesTheSlotHadAndNothingElseDoes();
    testAPendingLoadIsOneTicketUntilItIsAppliedOrVoided();
    testAnUnchangedFileNeverFires();
    testAChangedFileFiresOnceWithItsPath();
    testADeletedFileDoesNotFire();
    testARestoredFileFiresAgain();
    testWatchingTheSamePathTwiceIsOneEntry();
    testAMissingPathIsHarmless();
    testAnAcknowledgedWriteDoesNotFire();
    testAcknowledgingAnUnwatchedPathStartsWatchingIt();
    testACallbackMayWatchMorePaths();
}

// The floor is the count on Linux (686 with S21's environment slots and the backlog's table rows), so that a case that skips its work fails the suite.
TEST_MAIN("test_assetwatcher", 686)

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
#include "core/AssetWatcher.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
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
    CHECK_NEAR(options.interval, 0.25);
    CHECK_NEAR(options.settleInterval, 0.1);
    CHECK_NEAR(options.maxBackoff, 4.0);
    AssetWatcher watcher;
    CHECK_NEAR(watcher.GetOptions().interval, 0.25);
    AssetWatcher::Options other;
    other.interval = 1.0;
    watcher.SetOptions(other);
    CHECK_NEAR(watcher.GetOptions().interval, 1.0);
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
    CHECK_MSG(growsLeft == 0, "the writer had finished when it fired");
    CHECK_EQ(rig.files["big.png"].size, uint64_t{600});
    CHECK_EQ(rig.runFor(3.0), size_t{0});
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
    CHECK_EQ(rig.runFor(1.0), size_t{1});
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
    testTheOptionsAreTheDocumentedDefaults();
    testAThousandPathsCostAboutASixteenthOfThemAFrame();
    testAHitchDoesNotPutEveryPathOnOneFrameAgain();
    testAPathThatNeverStatsBacksOffExponentially();
    testAReappearingFileStillFiresWithinTheBackedOffInterval();
    testAnEditedFileFiresAfterOneIntervalAndASettleDelayAtMost();
    testTheSweepPacerIsDueFirstEveryEighthAndOnRequest();
    testAFileStillBeingWrittenDoesNotFire();
    testAFileThatChangesUnderAnUnchangedTimeIsStillChanged();
    testAFailedStatKeepsAChangePending();
    testAChangedBackFileDoesNotFire();
    testAZeroSizedFileNeverSettles();
    testAcknowledgeClearsAPendingChange();
    testCallbacksFireInPathOrder();
    testANewPrefabInTheWatchedFolderIsWatched();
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

TEST_MAIN("test_assetwatcher", 32)

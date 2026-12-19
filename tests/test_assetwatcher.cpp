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
#include "core/AssetDatabase.hpp"
#include "core/AssetRefs.hpp"
#include "core/AssetReload.hpp"
#include "core/AssetRepointer.hpp"
#include "core/AssetWatcher.hpp"
#include "core/Components.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/SceneManager.hpp"
#include "core/SoundCue.hpp"
#include "renderer/EnvironmentSlots.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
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

// ---- AssetRefs and its lint (S31 step 3) ----------------------------------------------------------------------------------------------------------------

namespace {

// The path every field of a filled scene holds: "p/<component>.<field>", so a visit that reached the wrong field, or two fields through one row, is told apart by the path.
std::string expectedPath(const AssetRefRow& row) { return std::string("p/") + row.component + "." + row.field; }

// ONE entity with every component that holds an asset path, each field holding its own name's path, a registry context with a scene HDRI, and a cue with two clips. This is written
// out by hand and not from the table, on purpose: it is the test's own list, and the table has to agree with it.
entt::entity fillEveryField(entt::registry& registry) {
    const entt::entity e = registry.create();
    registry.emplace<MeshComponent>(e).filePath = "p/MeshComponent.filePath";
    auto& material = registry.emplace<MaterialComponent>(e);
    material.albedoTexturePath = "p/MaterialComponent.albedoTexturePath";
    material.normalTexturePath = "p/MaterialComponent.normalTexturePath";
    material.ormTexturePath = "p/MaterialComponent.ormTexturePath";
    material.overlayTexturePath = "p/MaterialComponent.overlayTexturePath";
    material.glossTexturePath = "p/MaterialComponent.glossTexturePath";
    material.materialPath = "p/MaterialComponent.materialPath";
    registry.emplace<ConvexHullColliderComponent>(e).sourcePath = "p/ConvexHullColliderComponent.sourcePath";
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
    const std::vector<AssetRefs::HeaderText> headers = {{"src/core/Components.hpp", readHeader("src/core/Components.hpp")},
                                                        {"src/core/EnvironmentSettings.hpp", readHeader("src/core/EnvironmentSettings.hpp")}};
    CHECK_MSG(!headers[0].text.empty() && !headers[1].text.empty(), "the headers are read (the suite runs from the repository root)");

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
    CHECK_EQ(AssetRefs::Table().size(), size_t{24});
    CHECK_EQ(AssetRefs::Exemptions().size(), size_t{5});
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
    CHECK_MSG(total == visits && visits == 25, "no visit beyond the table's rows: " + std::to_string(total));

    // The default asks for neither the overlay (a Bulk tier) nor the cue's clips (another asset's contents).
    counts.clear();
    AssetRefs::ForEach(registry, [&](const AssetRef& ref) { ++counts[std::string(ref.row.component) + "." + ref.row.field]; });
    CHECK_MSG(counts.size() == 22 && !counts.count("MaterialComponent.overlayTexturePath") && !counts.count("AudioSourceComponent.cue->clips"), "the default leaves out the Bulk tier and the derived rows");
    counts.clear();
    AssetRefs::ForEach(registry, [&](const AssetRef& ref) { ++counts[std::string(ref.row.component) + "." + ref.row.field]; }, {.bulk = true});
    CHECK_MSG(counts.size() == 23 && counts.count("MaterialComponent.overlayTexturePath") && !counts.count("AudioSourceComponent.cue->clips"), "bulk adds the overlay and only it");
    counts.clear();
    AssetRefs::ForEach(registry, [&](const AssetRef& ref) { ++counts[std::string(ref.row.component) + "." + ref.row.field]; }, {.derived = true});
    CHECK_MSG(counts.size() == 23 && !counts.count("MaterialComponent.overlayTexturePath") && counts.count("AudioSourceComponent.cue->clips"), "derived adds the clips and only them");

    // The rewriting visit: every row but the derived one, the overlay included, and it writes the FIELD (a reference, not a copy).
    counts.clear();
    AssetRefs::ForEachMutable(registry, [&](AssetRefEdit& edit) {
        ++counts[std::string(edit.row.component) + "." + edit.row.field];
        CHECK(!edit.row.derived);
        edit.path += "!";
    });
    CHECK_MSG(counts.size() == 23 && counts.count("MaterialComponent.overlayTexturePath") && !counts.count("AudioSourceComponent.cue->clips"), "the mutable visit reaches every row but the derived one");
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

static void testCollectNamesEveryFileWithItsKindAndColourSpace() {
    // What a prefetch calls (X4): the files of a scene, once per field, with what loads them and under which cache key.
    entt::registry registry;
    const entt::entity entity = fillEveryField(registry);
    const std::vector<CollectedAssetRef> all = AssetRefs::Collect(registry, {.bulk = true, .derived = true});
    CHECK_EQ(all.size(), size_t{25});
    const auto find = [&](const std::string& path) -> const CollectedAssetRef* {
        for (const CollectedAssetRef& ref : all) if (ref.path == path) return &ref;
        return nullptr;
    };
    const auto check = [&](const std::string& path, AssetKind kind, TextureSpace space, AssetTier tier, bool derived) {
        const CollectedAssetRef* ref = find(path);
        CHECK_MSG(ref && ref->row && ref->row->kind == kind && ref->row->space == space && ref->row->tier == tier && ref->row->derived == derived, path + " has the kind, colour space and tier of its field");
    };
    check("p/MeshComponent.filePath", AssetKind::Mesh, TextureSpace::None, AssetTier::Standard, false);
    check("p/ConvexHullColliderComponent.sourcePath", AssetKind::Hull, TextureSpace::None, AssetTier::Standard, false);
    check("p/MaterialComponent.albedoTexturePath", AssetKind::Texture, TextureSpace::Color, AssetTier::Standard, false);
    check("p/MaterialComponent.normalTexturePath", AssetKind::Texture, TextureSpace::Data, AssetTier::Standard, false);
    check("p/MaterialComponent.ormTexturePath", AssetKind::Texture, TextureSpace::Data, AssetTier::Standard, false);
    check("p/MaterialComponent.glossTexturePath", AssetKind::Texture, TextureSpace::Data, AssetTier::Standard, false);
    check("p/MaterialComponent.overlayTexturePath", AssetKind::Texture, TextureSpace::Color, AssetTier::Bulk, false);
    check("p/MaterialComponent.materialPath", AssetKind::Material, TextureSpace::None, AssetTier::Standard, false);
    check("p/AudioSourceComponent.soundFile", AssetKind::Audio, TextureSpace::None, AssetTier::Standard, false);
    check("p/AudioSourceComponent.cue", AssetKind::SoundCue, TextureSpace::None, AssetTier::Standard, false);
    check("p/clip_a.wav", AssetKind::Audio, TextureSpace::None, AssetTier::Standard, true);
    check("p/ReflectionProbeComponent.hdriPath", AssetKind::Environment, TextureSpace::None, AssetTier::Standard, false);
    check("p/EnvironmentSettings.hdriPath", AssetKind::Environment, TextureSpace::None, AssetTier::Standard, false);
    check("p/UIImageComponent.path", AssetKind::UIImage, TextureSpace::None, AssetTier::Standard, false);
    check("p/UIButtonComponent.skin.focused", AssetKind::UIImage, TextureSpace::None, AssetTier::Standard, false);
    check("p/UISliderComponent.handleImage", AssetKind::UIImage, TextureSpace::None, AssetTier::Standard, false);
    const CollectedAssetRef* mesh = find("p/MeshComponent.filePath");
    const CollectedAssetRef* env = find("p/EnvironmentSettings.hdriPath");
    CHECK_MSG(mesh && mesh->entity == entity && env && env->entity == entt::null, "a component's path names its entity, the context's none");
    CHECK_EQ(AssetRefs::Collect(registry).size(), size_t{22});
    CHECK(std::string(AssetKindName(AssetKind::Environment)) == "Environment" && std::string(AssetKindName(AssetKind::UIImage)) == "UIImage");
}

static void testRepointReachesTheProbeTheGlossAndTheSkin() {
    entt::registry registry;
    const entt::entity entity = fillEveryField(registry);

    // Every path of the scene moves, one move each. The repointer used to have its own list, with no probe HDRI in it.
    std::vector<AssetDatabase::Move> moves;
    AssetRefs::ForEach(registry, [&](const AssetRef& ref) { moves.push_back({"guid", ref.path, "q/" + ref.path.substr(2)}); }, {.bulk = true});
    CHECK_EQ(moves.size(), size_t{23});
    const RepointResult result = RepointAssets(registry, nullptr, moves);
    CHECK_EQ(result.componentFields, size_t{22});
    CHECK_EQ(result.environmentFields, size_t{1});
    CHECK_EQ(result.materialFields, size_t{0});

    CHECK_MSG(registry.get<ReflectionProbeComponent>(entity).hdriPath == "q/ReflectionProbeComponent.hdriPath", "a reflection probe's HDRI follows a rename");
    CHECK_MSG(registry.get<MaterialComponent>(entity).glossTexturePath == "q/MaterialComponent.glossTexturePath", "the gloss map does");
    CHECK_MSG(registry.get<MaterialComponent>(entity).overlayTexturePath == "q/MaterialComponent.overlayTexturePath", "and the overlay");
    CHECK_MSG(registry.get<UIButtonComponent>(entity).skin.hover == "q/UIButtonComponent.skin.hover", "and a button's skin");
    CHECK_MSG(registry.get<UISliderComponent>(entity).handleImage == "q/UISliderComponent.handleImage", "and a slider's handle");
    CHECK_MSG(registry.ctx().get<EnvironmentSettings>().hdriPath == "q/EnvironmentSettings.hdriPath", "and the scene's HDRI");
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
        CHECK_EQ(named, size_t{24});
        CHECK_EQ(watched.size(), size_t{24});
    }
    {
        Rig rig;
        CHECK_EQ(AssetRefs::WatchAll(registry, rig.watcher, {.bulk = true}), size_t{25});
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
        CHECK_MSG(paths.count("p/MaterialComponent.albedoTexturePath.meta") && paths.count("p/MaterialComponent.glossTexturePath.meta") && paths.count("p/UIImageComponent.path.meta") &&
                      paths.count("p/UIButtonComponent.skin.pressed.meta") && paths.count("p/UISliderComponent.fillImage.meta"),
                  "a picture's .meta is watched");
        CHECK_MSG(!paths.count("p/MeshComponent.filePath.meta") && !paths.count("p/AudioSourceComponent.soundFile.meta") && !paths.count("p/MaterialComponent.materialPath.meta") &&
                      !paths.count("p/EnvironmentSettings.hdriPath.meta") && !paths.count("p/clip_a.wav.meta"),
                  "a mesh, a sound, a material and an HDRI have none that is read");
        CHECK_MSG(!paths.count("p/MaterialComponent.overlayTexturePath.meta"), "and the overlay's is not, without the overlay");
        CHECK_EQ(watched.size(), size_t{24 + 15});
    }
    {
        Rig rig;
        AssetRefs::WatchAll(registry, rig.watcher, {.bulk = true, .meta = true});
        CHECK_EQ(rig.watcher.WatchedCount(), size_t{25 + 16});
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

// Eight owners in the engine, and one fake that records which of them a path reached and in what order. Each owner answers true only for a path that is in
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
            "prefabs"};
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
    };
    for (const Kind& kind : kinds) {
        RecordingTargets targets;
        targets.held[kind.owner].insert(kind.key);
        const AssetReload::Outcome outcome = AssetReload::Dispatch(kind.path, targets);
        CHECK_MSG(outcome.reloaded, std::string("a path only the ") + kind.owner + " holds still reloads");
        CHECK_MSG(targets.calls.size() == size_t{10}, std::string("and the owners after the ") + kind.owner + " are still told: an || would have stopped");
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
        CHECK_MSG(targets.calls.size() == size_t{10} && targets.called("hull:assets/models/a.gltf") && targets.called("prefabs"),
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
    CHECK_MSG(lookalike.calls.size() == size_t{10}, "a.meta.png is a picture");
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
    CHECK_MSG(!slots.Stale(1) && !slots.HasMap(1) && slots.Mask() == 0b001u, "a build that failed holds no map, and is no longer stale");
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
    testTheTableAndTheHeadersAgree();
    testEveryRowIsReachedOnceAndTheMutableVisitSkipsTheDerivedOne();
    testCollectNamesEveryFileWithItsKindAndColourSpace();
    testRepointReachesTheProbeTheGlossAndTheSkin();
    testTheOverlayIsWatchedOnlyWhenAsked();
    testTheMetaIsWatchedInTheEditorOnly();
    testAFileKindReachesTheRegistryThatOwnsIt();
    testAMetaFileReloadsOnlyItsTexture();
    testTheOpenSceneRule();
    testAnEnginesOwnMetaWriteIsNotReadBackAsAnEdit();
    testASceneSaveIsNotReadBackAsAnEdit();
    testTheEnvironmentSlotsRememberWhatTheyWereBuiltFromAndForgetOnRequest();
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

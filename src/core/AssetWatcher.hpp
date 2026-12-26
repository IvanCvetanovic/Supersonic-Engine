#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Supersonic {

// What one stat of a path says: when the file was last written and how big it is. A file is "the same" when both agree: a size
// that moves under an unchanged time, or a time that moves under an unchanged size, is a file somebody is still writing.
struct AssetStat {
    int64_t writeTime{0};   // the file system's own ticks since its epoch: only ever compared, never converted
    uint64_t size{0};

    bool operator==(const AssetStat& other) const { return writeTime == other.writeTime && size == other.size; }
    bool operator!=(const AssetStat& other) const { return !(*this == other); }
};

// The stat the watcher makes by default: false when the path cannot be looked at (not there, refused). The decode cache (core/AssetPrefetch.hpp) uses it to see whether the file it decoded is still
// the file.
bool StatAssetFile(const std::string& path, AssetStat& out);
// The same of a path already made. For a caller whose names are not the narrow strings of this machine (on Windows the ANSI code page), such as a mounted folder's UTF-8 names.
bool StatAssetPath(const std::filesystem::path& path, AssetStat& out);

// Notices when an asset file on disk changes, so the engine can drop what it
// cached and read it again.
//
// The engine already did exactly this for one file: HotReloadEngine stats the
// script plugin every frame and reloads when the write time moves. That machine
// worked and was pointed at a single path. Textures and meshes, the assets
// someone actually iterates on, had no equivalent - and could not have had one,
// because the registries had no way to un-cache anything until deferred
// destruction landed.
//
// Deliberately a poll rather than a platform watch API: no per-platform backend, and a poll can be made cheap. THE COST MODEL (S31):
//   - Every path has its own next time to be looked at. A poll SCANS the whole table (one comparison of the clock with each path's next time: an O(N)
//     walk, measured at the review pass of S31, nothing due, g++ -O2 on the cloud box: 5 microseconds at 1,000 paths, 95 at 10,000 and 3.5 milliseconds at 100,000) and stats only the paths whose time has
//     come, so a path is stat'ed once an `interval` (a quarter of a second by default), not once a frame. A schedule that touched only the due paths would
//     need an ordered index kept up to date by every `Watch` and `Forget`; it is not done, and at the counts a game reaches (hundreds to a few thousand) the
//     walk is the smaller part of the cost; a game that watches a hundred thousand paths (the overlay of a very large 2D level) is the case it would pay for.
//   - The n-th path ever watched has its own place in the interval, by the golden-ratio sequence, so a thousand paths are looked at about
//     one in fifteen of them a frame at 60 Hz and not all on one frame (and a hitch does not put them back in step: a path that was
//     late goes back to its own place, never to the frame that was late).
//   - A path that cannot be stat'ed (a key that is not a file, a file that is gone) is looked at after twice as long each time, up to
//     `maxBackoff`: a game whose texture keys are virtual pays for each of them a handful of stats and then one in four seconds.
//   - A changed file is not reported when it is seen to have changed but when it is seen TWICE, a `settleInterval` apart, in the same
//     state (time and size): a texture being written is half a PNG, and decoding it caches the failure against its key. A stat that
//     fails, or a file of no bytes, is a file still being written and stays pending.
// `Options::interval` of 0 is the poll this class was before: every path, every call.
class AssetWatcher {
public:
    struct Options {
        double interval{0.25};        // seconds between two looks at one path
        double settleInterval{0.1};   // seconds between the two looks that decide a changed file has stopped changing
        double maxBackoff{4.0};       // the longest a path that cannot be stat'ed waits between looks
    };

    // Called with the path that changed. The callback runs from Poll, on the
    // main thread, so it is safe for it to touch the registries.
    using Callback = std::function<void(const std::string&)>;
    // Seconds on a clock that only grows. The default is the steady clock; a test hands in its own.
    using Clock = std::function<double()>;
    // Fills `out` and answers true, or answers false for a path that cannot be stat'ed. The default is the file system's.
    using StatFunction = std::function<bool(const std::string& path, AssetStat& out)>;
    // The files of `directory` whose name ends in `extension`, as watch paths. The default lists the real folder.
    using ListFunction = std::function<std::vector<std::string>(const std::string& directory, const std::string& extension)>;

    AssetWatcher();
    explicit AssetWatcher(const Options& options);

    void SetOptions(const Options& options) { m_options = options; }
    const Options& GetOptions() const { return m_options; }
    void SetClock(Clock clock);
    void SetStatFunction(StatFunction stat);
    void SetListFunction(ListFunction list);

    void SetCallback(Callback callback) { m_callback = std::move(callback); }

    // Starts watching a path, recording its current state so an asset that
    // was already on disk does not fire a spurious reload on the first poll.
    void Watch(const std::string& path);

    // Starts watching a path from the state its data was READ from, not from the file as it is now, for data that is held before anything has told the watcher about the file (the decode cache's
    // uploads: core/AssetPrefetch.hpp, WatchTakenDecodes). A file that is no longer what it was read as is then a change the next looks see and fire, where Watch would adopt the new state and say
    // nothing until the next edit. `present` false: it could not be looked at before it was read, so it fires when it can. A path already watched is left as it is.
    void WatchFrom(const std::string& path, const AssetStat& read, bool present);

    void Forget(const std::string& path);
    void Clear();

    // Watches a folder for FILES THAT APPEAR (a prefab made while the editor runs): the folder is looked at like a path is, and when its
    // time or size has moved it is listed and every file of `extension` it names that is not watched yet is watched. Nothing fires for a
    // file found this way, which nothing has cached. Lists the folder now too, and answers how many files that watched. Each (folder, extension)
    // pair is a watch of its own, so one folder asked for with two extensions is looked at, and listed, for both; the same pair again is a no-op (0).
    size_t WatchDirectory(const std::string& directory, const std::string& extension);

    // Records a path's CURRENT state without firing, so a write the ENGINE
    // made itself is not read back as a change.
    //
    // Every reload so far has been someone editing a file in another program,
    // where firing is the whole point. Materials break that: the inspector
    // edits the asset in place and saves it, so the mtime moves and the next
    // poll reloads the file over the values still being dragged. The reload
    // reads back what was just written, so it looks harmless - until the frame
    // between the save and the poll, where it discards that frame's edit and
    // the slider jumps backwards under the cursor.
    //
    // So: every engine-side write calls this immediately afterwards. Watching a
    // path this way is safe even if it was not watched before, which is what
    // makes it usable straight after Create().
    void Acknowledge(const std::string& path);

    // Looks at every path and folder whose time has come and fires the callback for each file that changed and held still. Returns
    // how many fired. Call it once a frame: it costs a clock read and a scan of the table when nothing is due.
    //
    // A file that has vanished is NOT reported as changed: a missing asset is
    // already handled by the registries' fallbacks, and reloading on delete
    // would replace a working texture with a checkerboard the moment someone
    // moved a file in Explorer. When it comes back it is.
    size_t Poll();

    size_t WatchedCount() const { return m_watched.size(); }
    size_t WatchedDirectoryCount() const { return m_directories.size(); }

    // What the last Poll did and what all of them did, in stats (a stat that failed counts): the numbers the cost model is held to. A "stat" is one LOOK, one call of
    // the StatFunction: the default makes two file system calls for it (`last_write_time` and `file_size`: libstdc++ and the MSVC library offer no single call that
    // answers both), so the system calls are twice the count on a real disk. `Watch`, `Acknowledge` and a folder's listing look at a path at the moment they are called,
    // outside any poll: those looks are in `TotalStats` and not in `LastPollStats`, so a scene load that registers a thousand new paths shows as a burst of a thousand
    // in `TotalStats` (and in the frame that asked) and not in the per-poll number the cost model is held to.
    size_t LastPollStats() const { return m_lastPollStats; }
    uint64_t TotalStats() const { return m_totalStats; }

    // The three pieces of arithmetic the cost model rests on, public and pure so that each is held with the very bits that make it matter (tests/test_assetwatcher.cpp)
    // and not only through the watcher that calls them.
    //
    // Where the n-th path ever watched starts in the interval, as a fraction of it: frac(n * 0.6180339887498949), the golden ratio's fractional part, so that any run of
    // consecutive paths is spread over the interval as evenly as numbers can be.
    static double PhaseOfNthWatch(uint64_t n);
    // The wait after `failures` failed looks in a row: the interval doubled once for each, never past the ceiling and never below the interval (a ceiling under the
    // interval is the interval), and no loop that runs for a path that has failed for a year.
    static double Backoff(const Options& options, uint32_t failures);
    // The first of a path's own times (origin + n * interval) that is AFTER `now`: late by a whole interval or more (a hitch, a breakpoint) it is still one of them. For an
    // interval of 0 or less every poll is a look, and the answer is `now`.
    static double NextRegular(double origin, double interval, double now);
    // How many looks at a changed path that did not settle are made at the settle interval before the cadence falls back (below).
    static constexpr uint32_t kQuickLooks = 8;
    // The wait after the `looks`-th look (1 for the first) at a changed path that did NOT settle: a path whose change is pending and could not be decided. Up to kQuickLooks
    // of them it is the settle interval, so a writer that finishes within a second is noticed within a tenth of one. After that the writer is evidently a long one or the
    // path is stuck, and looking every tenth of a second for ever costs more than a quiet path's four a second: a file that is still MOVING (`held` false) is looked at once
    // an interval; one that has held the same state at every look and still cannot settle (`held` true: a file of no bytes touched once, a folder named as a file) backs off
    // as a path that cannot be stat'ed does, up to `maxBackoff`. Never below the settle interval.
    static double UnsettledWait(const Options& options, uint32_t looks, bool held);

    std::vector<std::string> WatchedPaths() const {
        std::vector<std::string> paths;
        paths.reserve(m_watched.size());
        for (const auto& [path, entry] : m_watched) paths.push_back(path);
        return paths;
    }

private:
    struct Entry {
        AssetStat confirmed{};     // the state last acted on (fired for, adopted at Watch, or acknowledged)
        bool present{false};       // `confirmed` is a file that exists; false until the file is seen and has settled
        bool pending{false};       // a different state has been seen and has not held still yet
        AssetStat pendingStat{};
        double origin{0.0};        // where this path's own places in the interval are: origin + n * interval
        double nextDue{0.0};
        uint32_t failures{0};      // looks in a row that failed: the back-off's exponent
        uint32_t unsettled{0};     // looks in a row at this pending change that did not settle it: UnsettledWait's exponent
    };

    struct Directory {
        std::string directory;
        std::string extension;
        AssetStat last{};
        bool present{false};
        double origin{0.0};
        double nextDue{0.0};
        uint32_t failures{0};
    };

    bool stat(const std::string& path, AssetStat& out);
    double phaseOfNextWatch();
    double backoff(uint32_t failures) const;
    double nextRegular(double origin, double now) const;
    size_t watchFilesOf(const std::string& directory, const std::string& extension);
    static std::string directoryKey(const std::string& directory, const std::string& extension);

    Options m_options;
    Clock m_clock;
    StatFunction m_stat;
    ListFunction m_list;
    Callback m_callback;
    std::unordered_map<std::string, Entry> m_watched;
    std::unordered_map<std::string, Directory> m_directories;   // keyed by the folder and the extension (directoryKey)
    uint64_t m_watchSerial{0};     // every Watch of a new path or folder takes the next place in the interval
    size_t m_lastPollStats{0};
    uint64_t m_totalStats{0};
};

// How often the frame sweeps the registry for paths to watch (S31): on the first frame, then every `every`-th frame, and at once when something asks (a scene
// was loaded, an ImGui drag-drop ended). The sweep used to be every frame, which is a hash lookup per asset per frame for a scene that has not changed.
class AssetSweepPacer {
public:
    explicit AssetSweepPacer(unsigned every = 8) : m_every(every == 0 ? 1 : every) {}

    // Asks for a sweep on the next Due.
    void Request() { m_requested = true; }

    // Call once a frame; true when this frame sweeps.
    bool Due() {
        if (m_first || m_requested || ++m_since >= m_every) {
            m_first = false;
            m_requested = false;
            m_since = 0;
            return true;
        }
        return false;
    }

private:
    unsigned m_every;
    unsigned m_since{0};
    bool m_first{true};
    bool m_requested{false};
};

} // namespace Supersonic

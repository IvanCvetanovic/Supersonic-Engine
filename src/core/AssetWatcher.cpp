#include "core/AssetWatcher.hpp"

#include "core/Log.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

namespace Supersonic {

namespace {

// The golden ratio's fractional part: the n-th multiple, taken mod 1, falls in the gap between its neighbours that is widest, so any run
// of consecutive n is spread over the unit interval as evenly as numbers can be, whatever the length of the run and without knowing it.
constexpr double kGoldenFraction = 0.6180339887498949;

double steadySeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::vector<std::string> fileSystemList(const std::string& directory, const std::string& extension) {
    std::vector<std::string> found;
    std::error_code ec;
    if (!fs::is_directory(directory, ec)) return found;
    // Stepped with the error_code overload. The range-for increments through the throwing one, and this runs at start-up and from the
    // frame: a folder with one entry the process may not stat took the engine down before its first frame.
    for (auto it = fs::directory_iterator(directory, ec); it != fs::directory_iterator() && !ec; it.increment(ec)) {
        std::error_code entryError;
        if (it->is_regular_file(entryError) && it->path().extension() == extension) found.push_back(it->path().generic_string());
    }
    std::sort(found.begin(), found.end());
    return found;
}

} // namespace

bool StatAssetFile(const std::string& path, AssetStat& out) { return StatAssetPath(fs::path(path), out); }

bool StatAssetPath(const fs::path& path, AssetStat& out) {
    std::error_code ec;
    const auto written = fs::last_write_time(path, ec);
    if (ec) return false;
    out.writeTime = static_cast<int64_t>(written.time_since_epoch().count());
    // A folder has no size to report; its time is what moves when a file is added or removed.
    std::error_code sizeError;
    const auto size = fs::file_size(path, sizeError);
    out.size = sizeError ? 0 : static_cast<uint64_t>(size);
    return true;
}

AssetWatcher::AssetWatcher() : AssetWatcher(Options{}) {}

AssetWatcher::AssetWatcher(const Options& options)
    : m_options(options), m_clock(steadySeconds), m_stat(StatAssetFile), m_list(fileSystemList) {}

void AssetWatcher::SetClock(Clock clock) { m_clock = clock ? std::move(clock) : Clock(steadySeconds); }
void AssetWatcher::SetStatFunction(StatFunction stat) { m_stat = stat ? std::move(stat) : StatFunction(StatAssetFile); }
void AssetWatcher::SetListFunction(ListFunction list) { m_list = list ? std::move(list) : ListFunction(fileSystemList); }

bool AssetWatcher::stat(const std::string& path, AssetStat& out) {
    ++m_totalStats;
    return m_stat(path, out);
}

double AssetWatcher::PhaseOfNthWatch(uint64_t n) {
    double whole = 0.0;
    return std::modf(static_cast<double>(n) * kGoldenFraction, &whole);
}

double AssetWatcher::phaseOfNextWatch() { return PhaseOfNthWatch(++m_watchSerial); }

double AssetWatcher::Backoff(const Options& options, uint32_t failures) {
    // interval * 2^failures, but never past the ceiling and never an overflow for a path that has failed for a year.
    double wait = options.interval;
    const double ceiling = std::max(options.maxBackoff, options.interval);
    // `wait > 0` because an interval of 0 doubles to 0 for ever: four billion failures would be four billion turns of this loop, on the frame.
    for (uint32_t i = 0; i < failures && wait > 0.0 && wait < ceiling; ++i) wait *= 2.0;
    return std::min(wait, ceiling);
}

double AssetWatcher::UnsettledWait(const Options& options, uint32_t looks, bool held) {
    if (looks <= kQuickLooks) return options.settleInterval;
    // Past the quick looks: a file still moving is looked at once an interval, and one that has held its state backs off with the failures' own arithmetic (look 9 is
    // the first failure of the count). Neither is ever looked at more often than a settle interval: the floor of both is the caller's.
    const double wait = held ? Backoff(options, looks - kQuickLooks) : options.interval;
    return std::max(wait, options.settleInterval);
}

double AssetWatcher::backoff(uint32_t failures) const { return Backoff(m_options, failures); }

double AssetWatcher::NextRegular(double origin, double interval, double now) {
    if (interval <= 0.0) return now;
    // The first of the path's OWN times (origin + n * interval) after now. Late by a whole interval or more (a hitch, a breakpoint) it is
    // still one of them, so a hitch does not put every path on the frame that was late again. A path edited, or one that failed, comes back
    // to its own place too, and not to the place its last look happened to fall on.
    const double steps = std::floor((now - origin) / interval) + 1.0;
    double next = origin + steps * interval;
    // Rounding can land the product on `now` or just under it (a quotient of 2.9999999999999996 where the exact one is 3), and a look due at `now` would be made again by
    // the next poll of the same frame: one stat too many in an interval, which is the number the cost model counts.
    if (next <= now) next += interval;
    return next;
}

double AssetWatcher::nextRegular(double origin, double now) const { return NextRegular(origin, m_options.interval, now); }

void AssetWatcher::Watch(const std::string& path) {
    if (path.empty()) return;
    if (m_watched.find(path) != m_watched.end()) return;

    const double now = m_clock();
    Entry entry{};
    // Recording the CURRENT state is what stops an asset already on disk from
    // firing a reload on the very first poll. A watcher that reloads everything
    // once at startup is indistinguishable from one that is broken.
    entry.present = stat(path, entry.confirmed);
    // The first look is a whole interval and a place in it away: the file was just looked at.
    entry.origin = now + m_options.interval * (1.0 + phaseOfNextWatch());
    entry.nextDue = m_options.interval > 0.0 ? entry.origin : now;
    m_watched.emplace(path, entry);
}

void AssetWatcher::WatchFrom(const std::string& path, const AssetStat& read, bool present) {
    if (path.empty()) return;
    if (m_watched.find(path) != m_watched.end()) return;

    const double now = m_clock();
    Entry entry{};
    // The baseline is what the caller's data was read from: a look that finds anything else is a change, and the two looks that settle it are the same as for any other.
    entry.present = present;
    if (present) entry.confirmed = read;
    entry.origin = now + m_options.interval * (1.0 + phaseOfNextWatch());
    entry.nextDue = m_options.interval > 0.0 ? entry.origin : now;
    m_watched.emplace(path, entry);
}

size_t AssetWatcher::watchFilesOf(const std::string& directory, const std::string& extension) {
    size_t added = 0;
    for (const std::string& file : m_list(directory, extension)) {
        if (m_watched.find(file) != m_watched.end()) continue;
        Watch(file);
        ++added;
    }
    return added;
}

std::string AssetWatcher::directoryKey(const std::string& directory, const std::string& extension) {
    // A newline cannot be in a folder's name or an extension, so the pair cannot be spelled two ways.
    return directory + '\n' + extension;
}

size_t AssetWatcher::WatchDirectory(const std::string& directory, const std::string& extension) {
    const std::string key = directoryKey(directory, extension);
    if (directory.empty() || m_directories.find(key) != m_directories.end()) return 0;

    Directory entry{};
    entry.directory = directory;
    entry.extension = extension;
    entry.present = stat(directory, entry.last);
    const double now = m_clock();
    entry.origin = now + m_options.interval * (1.0 + phaseOfNextWatch());
    entry.nextDue = m_options.interval > 0.0 ? entry.origin : now;
    m_directories.emplace(key, entry);
    return watchFilesOf(directory, extension);
}

void AssetWatcher::Acknowledge(const std::string& path) {
    if (path.empty()) return;

    auto it = m_watched.find(path);
    if (it == m_watched.end()) {
        // Watch() already records the current state without firing, which is
        // exactly what acknowledging an unwatched path means.
        Watch(path);
        return;
    }

    AssetStat now{};
    if (!stat(path, now)) {
        // The write failed, or something removed the file between writing and
        // acknowledging. Clearing present means the file fires when it comes
        // back, which is the behaviour a caller who could not write would want
        // anyway.
        it->second.present = false;
        it->second.pending = false;
        return;
    }

    it->second.confirmed = now;
    it->second.present = true;
    it->second.pending = false;
    it->second.failures = 0;
}

void AssetWatcher::Forget(const std::string& path) {
    m_watched.erase(path);
}

void AssetWatcher::Clear() {
    m_watched.clear();
    m_directories.clear();
}

size_t AssetWatcher::Poll() {
    m_lastPollStats = 0;
    const double now = m_clock();

    // Folders first, because looking at one may watch files, which inserts into m_watched, which the scan below walks.
    for (auto& [key, entry] : m_directories) {
        if (now < entry.nextDue) continue;

        ++m_lastPollStats;
        AssetStat seen{};
        if (!stat(entry.directory, seen)) {
            entry.present = false;
            ++entry.failures;
            entry.nextDue = now + backoff(entry.failures);
            continue;
        }
        entry.failures = 0;
        const bool moved = !entry.present || seen != entry.last;
        entry.last = seen;
        entry.present = true;
        entry.nextDue = nextRegular(entry.origin, now);
        // The listing happens after the look, so a file made between the two is found the next time the folder moves, or never: the
        // folder's time is the cheap question and the listing the dear one, and a prefab is made by a person, a second at a time.
        if (moved) watchFilesOf(entry.directory, entry.extension);
    }

    // Collected during the scan and fired afterwards, NOT from inside the loop.
    //
    // A callback is allowed to watch things - reloading a material reads the
    // textures it names, and acknowledging a path the engine wrote adds it if
    // it was not watched yet. Either inserts into m_watched, which can rehash
    // it, which invalidates the iterator the loop is holding. That is undefined
    // behaviour that costs nothing until the load factor happens to tip, so it
    // would have shipped and then crashed on somebody's machine and not ours.
    std::vector<std::string> changed;

    for (auto& [path, entry] : m_watched) {
        if (now < entry.nextDue) continue;

        ++m_lastPollStats;
        AssetStat seen{};
        if (!stat(path, seen)) {
            // Gone, or briefly unreadable because something is mid-write, or not a file at all. All are handled by waiting, and by
            // waiting longer each time: the registries already fall back visibly for a missing file, and reloading on a partial
            // write would read half a PNG. A change that was pending stays pending.
            entry.present = false;
            ++entry.failures;
            entry.nextDue = now + backoff(entry.failures);
            continue;
        }
        entry.failures = 0;

        if (!entry.pending) {
            // A file that has just reappeared counts as changed, so deleting and restoring one - which is what several art tools do
            // instead of writing in place - still reloads.
            if (entry.present && seen == entry.confirmed) {
                entry.nextDue = nextRegular(entry.origin, now);
                continue;
            }
            entry.pending = true;
            entry.pendingStat = seen;
            entry.unsettled = 0;   // the count of a change starts here, and nothing reads it between two (a settle, a revert and an Acknowledge need not clear it)
            entry.nextDue = now + m_options.settleInterval;
            continue;
        }

        // Pending: a change has been seen, and this look decides whether the writer has finished.
        if (entry.present && seen == entry.confirmed) {
            entry.pending = false;   // it went back to what it was: nothing to reload
            entry.nextDue = nextRegular(entry.origin, now);
            continue;
        }
        if (seen != entry.pendingStat || seen.size == 0) {
            // Still moving, or a file of no bytes (a writer that truncated it first): not finished. For the first few looks that is a writer at work and the next look is a
            // settle interval away; after them it is a long write or a path that is stuck, which UnsettledWait looks at less often (a file of no bytes that nobody is
            // writing used to cost ten stats a second for ever).
            const bool held = seen == entry.pendingStat;
            entry.pendingStat = seen;
            if (entry.unsettled < UINT32_MAX) ++entry.unsettled;
            if (entry.unsettled == kQuickLooks + 1) {
                SUPERSONIC_LOG_WARN("AssetWatcher") << path << " has not held still for " << kQuickLooks << " looks (" << (held ? "it is empty, or not a file" : "something is still writing it")
                                                    << "): looking at it less often until it does; it is reloaded when it settles.";
            }
            entry.nextDue = now + UnsettledWait(m_options, entry.unsettled, held);
            continue;
        }

        entry.confirmed = seen;
        entry.present = true;
        entry.pending = false;
        entry.nextDue = nextRegular(entry.origin, now);
        changed.push_back(path);
    }

    // In an order that does not depend on how the table happens to be laid out.
    std::sort(changed.begin(), changed.end());

    if (m_callback) {
        for (const auto& path : changed) m_callback(path);
    }

    return changed.size();
}

} // namespace Supersonic

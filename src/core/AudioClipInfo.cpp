#include "core/AudioClipInfo.hpp"

#include "core/AudioClip.hpp"
#include "core/Log.hpp"

#include <atomic>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace Supersonic::AudioClipInfo {

namespace {

struct Entry {
    Info info;
    bool known{false};   // false: the file could not be decoded (info is zeros)
    bool told{false};    // from Remember (a game's own word, or AddClip's), not from a file: ForgetDecoded leaves it, RememberDecoded does not replace it
};

std::mutex& mutex() {
    static std::mutex instance;
    return instance;
}

std::unordered_map<std::string, Entry>& cache() {
    static std::unordered_map<std::string, Entry> instance;
    return instance;
}

// The cache keeps a name for every path asked, a failure included, and never lets one go (a name is dropped only by Forget): a script that plays
// "step_<n>.wav" for a counter that never stops grows it without bound. Past this many names it says so, once; no answer changes.
constexpr size_t kWarnAtNames = 4096;
bool g_warnedGrowth = false;
std::atomic<uint64_t> g_wholeDecodes{0};

// The names declared streamed. Guarded by mutex(), as the cache is.
std::unordered_set<std::string>& streamed() {
    static std::unordered_set<std::string> instance;
    return instance;
}

// Called with the lock held, after a name was added.
void noteGrowth() {
    if (g_warnedGrowth || cache().size() <= kWarnAtNames) return;
    g_warnedGrowth = true;
    SUPERSONIC_LOG_WARN("AudioClipInfo") << "The clip length service now holds more than " << kWarnAtNames
                                         << " names (a path asked of the ledger or a name told to it, each kept until Forget): a game that makes up a new name for every sound grows it without bound."
                                         << std::endl;
}

} // namespace

bool Get(const std::string& path, Info& info) {
    // The lock is held across the decode: two threads asking for the same long file decode it once, and the second waits. A tick that
    // is first to ask pays for the decode (AudioLedger::Warm moves the cost to a scene load), and nothing else takes this lock.
    std::lock_guard<std::mutex> lock(mutex());
    const auto found = cache().find(path);
    if (found != cache().end()) {
        info = found->second.info;
        return found->second.known;
    }

    Entry entry;
    std::string error;
    bool measured = false;
    if (streamed().count(path) != 0) {
        AudioLength length;
        if (AudioClip::ProbeLength(path, length, error) && length.frames > 0) {
            entry.info = Info{length.frames, length.sampleRate, length.channels, length.loopStart, length.loopEnd};
            entry.known = true;
            measured = true;
        } else {
            SUPERSONIC_LOG_INFO("AudioClipInfo") << "'" << path << "' is declared streamed and its length cannot be read from its headers ("
                                                 << error << "): it is decoded whole, for its length only." << std::endl;
        }
    }
    AudioClip clip;
    if (!measured) {
        g_wholeDecodes.fetch_add(1);
    }
    if (!measured && AudioClip::LoadForLength(path, clip, error) && clip.valid()) {
        entry.info.frames = clip.frames();
        entry.info.sampleRate = clip.sampleRate;
        entry.info.channels = clip.channels;
        if (clip.hasLoopPoints()) {
            entry.info.loopStart = clip.loopStartFrame;
            entry.info.loopEnd = clip.loopEndFrame;
        }
        entry.known = entry.info.frames > 0;
        if (!entry.known) entry.info = Info{};
    }
    if (!entry.known) {
        // Cached as zero frames, so that the answer is one thing for the run (a sound whose length changed from 0 to its own half way through a run
        // would be a replay that stops reproducing): which is a sound that plays nothing, and the reason a person looking for it needs.
        SUPERSONIC_LOG_WARN("AudioClipInfo") << "'" << path << "' could not be read for its length"
                                             << (error.empty() ? std::string() : " (" + error + ")")
                                             << ": the ledger reads it as zero frames and finishes it as soon as it starts, for as long as the name is cached (Forget makes the next ask look again)."
                                             << std::endl;
    }
    cache()[path] = entry;
    noteGrowth();
    info = entry.info;
    return entry.known;
}

namespace {

// What an entry is made of from numbers it was given: a clip of no frames is told as a clip that could not be read (zeros).
Entry entryFrom(const Info& info) {
    Entry entry;
    entry.known = info.frames > 0;
    entry.info = entry.known ? info : Info{};
    // A loop is kept only if it fits the length it comes with and is not the whole clip: the same rule the loaders apply to a file's.
    if (!AudioLoopPoints::IsUsable(entry.info.loopStart, entry.info.loopEnd, entry.info.frames)) {
        entry.info.loopStart = 0;
        entry.info.loopEnd = 0;
    }
    return entry;
}

} // namespace

void Remember(const std::string& name, const Info& info) {
    std::lock_guard<std::mutex> lock(mutex());
    Entry entry = entryFrom(info);
    entry.told = true;
    cache()[name] = entry;
    noteGrowth();
}

void RememberDecoded(const std::string& path, const Info& info) {
    std::lock_guard<std::mutex> lock(mutex());
    const auto found = cache().find(path);
    if (found != cache().end() && found->second.told) return;   // a name the game told is the game's word
    cache()[path] = entryFrom(info);
    noteGrowth();
}

void Forget(const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex());
    cache().erase(name);
}

void ForgetDecoded(const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex());
    const auto found = cache().find(name);
    if (found != cache().end() && !found->second.told) cache().erase(found);
}

void Declare(const std::string& path, bool stream) {
    std::lock_guard<std::mutex> lock(mutex());
    if (stream) streamed().insert(path);
    else streamed().erase(path);
}

bool IsStreamed(const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex());
    return streamed().count(path) != 0;
}

uint64_t WholeDecodes() {
    return g_wholeDecodes.load();
}

void Clear() {
    std::lock_guard<std::mutex> lock(mutex());
    cache().clear();
    streamed().clear();
    g_warnedGrowth = false;
}

} // namespace Supersonic::AudioClipInfo

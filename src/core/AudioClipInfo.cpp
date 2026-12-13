#include "core/AudioClipInfo.hpp"

#include "core/AudioClip.hpp"

#include <mutex>
#include <unordered_map>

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
    AudioClip clip;
    std::string error;
    if (AudioClip::LoadForLength(path, clip, error) && clip.valid()) {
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
    cache()[path] = entry;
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
}

void RememberDecoded(const std::string& path, const Info& info) {
    std::lock_guard<std::mutex> lock(mutex());
    const auto found = cache().find(path);
    if (found != cache().end() && found->second.told) return;   // a name the game told is the game's word
    cache()[path] = entryFrom(info);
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

void Clear() {
    std::lock_guard<std::mutex> lock(mutex());
    cache().clear();
}

} // namespace Supersonic::AudioClipInfo

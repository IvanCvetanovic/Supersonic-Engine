#pragma once

#include <cstdint>
#include <string>

namespace Supersonic {

// HOW LONG A CLIP IS, WITHOUT AN ENGINE (S11).
//
// The simulation may not ask the audio device anything (core/AudioLedger.hpp), but it has to know when a sound is over, and that
// is a function of the clip's length, which is a fact about a FILE and not about a machine. So the length comes from here: a
// small process-wide, mutex-guarded cache of three numbers per name that answers from what it has been told or, on a miss,
// decodes the file through AudioClip::Load - the code playback uses, so a length is the same as the voice's by construction - and
// keeps only the three numbers, never the samples.
//
// A file that cannot be decoded is defined as ZERO FRAMES, and the failure is cached with it: the ledger finishes such a sound in
// the tick it starts, and says the same on every run, instead of being a different answer on the machine where the file is
// missing and the one where it is not. (Forget a name and the next Get tries the file again; that is what fixing a file is.)
//
// What fills it: AudioEngine::AddClip and LoadClip Remember what they hold, AudioEngine::UnloadClip and AudioSystem::ReloadClip
// Forget the path, and a game that generates its clips without an engine can Remember its own names. So a headless engine, no
// engine and a device all give the ledger the same lengths.
namespace AudioClipInfo {

struct Info {
    uint64_t frames{0};
    uint32_t sampleRate{0};
    uint16_t channels{0};
    // The loop the clip carries, frames [loopStart, loopEnd) of it, or (0, 0) for none (AudioClip::loopStartFrame). The ledger
    // wraps a looping sound inside it, as the mixer's voice does, so the two agree on where a loop is. Remember keeps a loop
    // only if it fits the length it is given with.
    uint64_t loopStart{0};
    uint64_t loopEnd{0};
};

// The numbers for `path` (a file or a name registered with Remember). True when a length is known; false when the file could not
// be decoded, in which case `info` is all zeros (and that is what the ledger reads). Thread-safe.
bool Get(const std::string& path, Info& info);

// Teaches the service a name (a clip made in memory, or one the engine just decoded). Replaces what it knew of the name.
void Remember(const std::string& name, const Info& info);

// Drops a name, failures included, so that the next Get looks at the file again.
void Forget(const std::string& name);

// Drops everything. For tests: the cache is process-wide, and a suite that wants a miss starts from here.
void Clear();

} // namespace AudioClipInfo

} // namespace Supersonic

#pragma once

#include <cstdint>
#include <string>

namespace Supersonic {

// HOW LONG A CLIP IS, WITHOUT AN ENGINE (S11).
//
// The simulation may not ask the audio device anything (core/AudioLedger.hpp), but it has to know when a sound is over, and that
// is a function of the clip's length, which is a fact about a FILE and not about a machine. So the length comes from here: a
// small process-wide, mutex-guarded cache of three numbers per name that answers from what it has been told or, on a miss,
// decodes the file through AudioClip::LoadForLength - the code playback uses, so a length is the same as the voice's by
// construction, with ONE exception: an MP3 is measured with dr_mp3 on every platform, and Windows plays it through Media Foundation,
// whose clip is another length (it cuts 528 samples of a stream with no header and plays a LAME header's Info frame as silence: the
// card's figure for its fixture is 15600 frames against 13230). The ledger's answers must be the same on every machine, so the
// number it is given is the portable one, and on Windows the voice of an MP3 can end a decoder delay before or after the ledger
// says it did (the two clocks, core/AudioLedger.hpp). It keeps only the three numbers, never the samples.
//
// A file that cannot be decoded is defined as ZERO FRAMES, and the failure is cached with it: the ledger finishes such a sound in
// the tick it starts, and says the same on every run, instead of being a different answer on the machine where the file is
// missing and the one where it is not. (Forget a name and the next Get tries the file again; that is what fixing a file is.)
//
// What fills it: AudioEngine::AddClip Remembers (TOLD) and LoadClip RemembersDecoded what they hold, AudioEngine::UnloadClip and AudioSystem::ReloadClip
// ForgetDecoded the path (a file's length goes with the file; a told one stays), and a game that generates its clips without an engine Remembers its own names. So a headless engine, no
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

// Teaches the service a name (a clip made in memory, which no file stands behind): TOLD. Replaces what it knew of the name, and stays until it is
// told again or Forget is called: an unload or a reload of the engine's (ForgetDecoded) does not drop it, because the simulation's answer for a name
// a game made is not for a presentation-side call to change. AudioEngine::AddClip tells it, and so can a game, which it must when its run has to
// replay with NO engine (AddClip fills the service only where an engine exists): the same names, in the same place, before any tick plays them.
void Remember(const std::string& name, const Info& info);

// What the engine decoded from the file `path` (AudioEngine::LoadClip): a DECODED entry. It replaces a decoded entry or a cached failure, and never a
// name the game was told of.
void RememberDecoded(const std::string& path, const Info& info);

// Drops a name, told or not, failures included, so that the next Get looks at the file again.
void Forget(const std::string& name);

// Drops a name the service learnt from a FILE (a decode, or RememberDecoded), failures included, and never one it was told: what the engine does when
// it unloads or reloads a file, which is a fact about the file and not about a name a game made.
void ForgetDecoded(const std::string& name);

// A STREAMED TRACK (card HK19): a name a game plays with AudioPlayParams::stream, whose length is read from the file's headers
// (AudioClip::ProbeLength) and not by decoding it, so that the ledger's first ask costs no decode of a long song. A file the headers cannot prove
// is decoded for its length, as any other. Declare says it (and, with false, takes it back); it is configuration and not an answer, so Forget and
// ForgetDecoded keep it, and Clear drops it. Say it where a game says its names, before any tick plays them: declaring a name whose length is
// already known keeps the answer (the probe's answer is the decode's). AudioEngine also reads it: a Play of a declared name streams.
void Declare(const std::string& path, bool stream);
bool IsStreamed(const std::string& path);

// How many files Get has decoded WHOLE, since the process started (Clear does not reset it): what a first ask costs, as a number a test can read.
uint64_t WholeDecodes();

// Drops everything. For tests: the cache is process-wide, and a suite that wants a miss starts from here.
void Clear();

} // namespace AudioClipInfo

} // namespace Supersonic

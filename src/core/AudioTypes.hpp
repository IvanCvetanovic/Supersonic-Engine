#pragma once

#include <cstdint>

namespace Supersonic {

// The names of the audio engine's volume groups (S10).
//
// A group is a slot in a table of sixteen linear gains kept by the mixer, and a voice belongs to exactly one.
// What a voice is heard at is its own volume times its group's gain times Master's: one control over all the
// music, one over every interface click, one over everything. The first six slots are named here; DefineGroup
// takes the other ten by name. Every gain starts at 1.0, so a game that never touches one hears exactly what it
// heard before groups existed.
namespace AudioGroups {
constexpr uint8_t Master  = 0;   // scales every voice, whatever its own group
constexpr uint8_t Music   = 1;
constexpr uint8_t Sfx     = 2;   // the default of a voice that names no group
constexpr uint8_t Ui      = 3;
constexpr uint8_t Voice   = 4;
constexpr uint8_t Ambient = 5;

constexpr uint8_t kSlots = 16;
constexpr uint8_t Invalid = 0xFF;   // what GroupByName and DefineGroup answer when there is no such slot
} // namespace AudioGroups

// What a voice is started with. The legacy Play(path, loop, volume, pitch) is this with the other fields at
// their defaults, except that a looping legacy Play takes priority 192 (music and ambience are what a listener misses).
struct AudioPlayParams {
    bool loop{false};
    float volume{1.0f};   // [0, 1]; a NaN is silence
    float pitch{1.0f};    // a frequency ratio in [0.5, 2]; a NaN is the authored rate
    float pan{0.0f};      // [-1, 1], constant-power; a NaN is the centre
    uint8_t group{AudioGroups::Sfx};
    // What the voice is worth when the audible cap is full: higher keeps its place against lower (128 is a sound
    // effect, 192 a loop, 255 the one that must never be taken). Ties go to the louder voice, then to the newcomer.
    uint8_t priority{128};
};

// Why a Play answered what it did. kInvalidVoice alone cannot say: a file that does not exist and a full voice cap
// both return it, and the first is a fact about the file that is true for ever and the second is true for a moment.
// A caller that decides "this sound is broken" reads this, never the id.
enum class AudioPlayStatus : uint8_t {
    Started,         // a voice, heard
    Virtualised,     // a valid voice that is silent for now: a LOOPING voice the cap did not have room to sound; it
                     // keeps its place in the clip and comes back when a slot frees
    NoDevice,        // the engine has no output (and is not headless): nothing can play
    ClipUnavailable, // the file is missing, will not decode or is empty: asking again will not help
    Refused,         // the voice cap said no: a one-shot that no slot could be made for, or the 256-voice ceiling
};

// What the voice cap has done (AudioEngine::GetStats). Counts since the engine was made.
struct AudioStats {
    uint32_t voices{0};         // voices that have not finished, audible or not (what the 256 ceiling counts)
    uint32_t virtualVoices{0};  // of those, the ones that are silent: held by the cap, or at a gain of exactly zero
    uint32_t peakVoices{0};     // the most `voices` has been, the number to read before trusting the default cap
    uint32_t fading{0};         // one-shots the cap took the slot of that are still in the mixer: out of reach of every call, fading out over 128 frames and gone at the next block; a number that does not fall back to 0 is a leak
    uint64_t stolen{0};         // one-shots a louder or higher-priority newcomer took the slot of (removed)
    uint64_t refused{0};        // Plays that came back kInvalidVoice with AudioPlayStatus::Refused
    uint64_t virtualised{0};    // loops the cap silenced (a newcomer that lost, or a voice that was taken from)
};

namespace AudioVoiceLimits {
constexpr uint32_t kDefaultAudible = 64;   // AudioEngine::SetMaxVoices' default
constexpr uint32_t kMaxAudible = 256;      // and its largest
constexpr uint32_t kCeiling = 256;         // voices of every kind, silent ones included; a newcomer past it is refused
} // namespace AudioVoiceLimits

} // namespace Supersonic

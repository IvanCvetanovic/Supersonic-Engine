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

    // TRANSPORT (S11). All three default to nothing, so a caller that never sets them gets exactly what it always got.
    //  - startDelaySeconds: the voice is silent for this long and starts on exactly that OUTPUT frame (the delay is
    //    round(seconds * the mixer's rate) frames, however the backend splits its blocks). A NaN or negative delay is none.
    //  - startOffsetSeconds: the clip is entered this far in (clamped to [0, the clip's length]); an offset at or past
    //    the end of a one-shot is a voice that finishes at its first rendered frame.
    //  - fadeInSeconds: a linear fade from silence to `volume`, counted from the first frame that is heard (after the
    //    delay), reported by an AudioEventKind::FadeDone when it is over. A NaN or non-positive time is no fade.
    float startDelaySeconds{0.0f};
    float startOffsetSeconds{0.0f};
    float fadeInSeconds{0.0f};
};

// The shape of a fade (AudioMixer::FadeTo, StopWithFade). Linear is a straight line in amplitude. EqualPower keeps the
// POWER of the fade a straight line: a fade up follows the square root of the fade's progress and a fade down the
// square root of what is left of it, so two sounds crossfading with one up and one down keep a steady loudness.
enum class FadeShape : uint8_t { Linear, EqualPower };

// What the mixer tells the game thread about a voice, from the audio thread (S11). Presentation, never simulation: a
// device pulls blocks when it likes, so WHEN an event is available depends on the machine. The simulation's own
// answers come from the AudioLedger.
//  - Finished: a one-shot rendered its last frame, a seek took it past the end, or a StopWithFade ran out. Never sent for
//    a voice that was Removed (the caller's own stop) or that the voice cap took the place of.
//  - Looped: a loop wrapped, once per wrap (a loop that is one frame long makes a great many: the queue is bounded).
//  - FadeDone: a fade (a fade-in, FadeTo, StopWithFade) reached its target. A StopWithFade sends it, then Finished.
enum class AudioEventKind : uint8_t { Finished, Looped, FadeDone };
struct AudioEvent {
    uint32_t voice{0xFFFFFFFFu};
    AudioEventKind kind{AudioEventKind::Finished};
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
    uint64_t eventsDropped{0};  // events the bounded queue (AudioVoiceLimits::kEventQueue) lost because nobody drained it
};

namespace AudioVoiceLimits {
constexpr uint32_t kDefaultAudible = 64;   // AudioEngine::SetMaxVoices' default
constexpr uint32_t kMaxAudible = 256;      // and its largest
constexpr uint32_t kCeiling = 256;         // voices of every kind, silent ones included; a newcomer past it is refused
constexpr uint32_t kEventQueue = 256;      // AudioEvents waiting for PollEvents; past it the OLDEST is dropped and counted
} // namespace AudioVoiceLimits

} // namespace Supersonic

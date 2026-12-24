#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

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

    // STREAMING (HK19). AudioEngine::Play reads a compressed file (.ogg, .mp3, .flac) a piece at a time instead of decoding it whole, for a long
    // track: the voice sounds and behaves as the whole clip would (AudioMixer::AddStream says where it can differ). A name the engine already
    // holds whole, a .wav, or a file whose length the headers cannot settle is played whole. A name declared with AudioClipInfo::Declare streams
    // without this. The mixer's own Add ignores it.
    bool stream{false};

    // MUFFLING (HK18). A one-pole low-pass on this voice, at a cutoff in OUTPUT hertz (the pitch of the voice does not move it); 0, the default,
    // is no filter, and the voice is the one it always was, sample for sample. See AudioLowPass and AudioMixer::SetVoiceLowPass.
    float lowPassHz{0.0f};
};

// THE LOW-PASS (card HK18). The mixer clamps a cutoff to kMinHz; at or above kMaxFraction of the output rate, and at or below 0, the filter is
// off. kOpenHz is where a distance rule (AudioSourceComponent::lowPassAtMaxHz) starts to close from: the top of hearing.
namespace AudioLowPass {
constexpr float kMinHz = 20.0f;
constexpr double kMaxFraction = 0.45;
constexpr float kOpenHz = 20000.0f;
} // namespace AudioLowPass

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

    // WHAT THE LAST STAGE OF Mix CUTS (card HK17), over the mixer's whole life. The mix is clamped to [-1, 1]; these count what that
    // clamp changed, sample by sample (a stereo frame with both sides over is two). Only blocks that held a voice are looked at.
    uint64_t clippedSamples{0};     // samples whose |value| was above 1.0 (exactly 1.0 is not one)
    uint64_t nanSamples{0};         // samples that were not a number and were made silence, counted apart
    float peakBeforeClamp{0.0f};    // the largest |value| the clamp was given (a NaN is never it)
    // What the limiter did, when it is on (card HK17).
    uint64_t limitedFrames{0};      // frames it turned down
    float maxReductionDb{0.0f};     // the deepest it went, in dB: 0 when it never did

    // WHAT THE ENGINE HOLDS IN MEMORY for whole clips (card HK19), filled by AudioEngine and not by the mixer: the clips it has loaded or been
    // given with samples in them, and the bytes of those samples. A load that failed (cached as an empty clip) is not a clip held.
    uint32_t clipCount{0};
    uint64_t clipBytes{0};
    // Blocks in which a stream voice had nothing decoded to play, not counting the refill after it was started or moved (HK19).
    uint64_t streamUnderruns{0};
};

namespace AudioVoiceLimits {
constexpr uint32_t kDefaultAudible = 64;   // AudioEngine::SetMaxVoices' default
constexpr uint32_t kMaxAudible = 256;      // and its largest
constexpr uint32_t kCeiling = 256;         // voices of every kind, silent ones included; a newcomer past it is refused
constexpr uint32_t kEventQueue = 256;      // AudioEvents waiting for PollEvents; past it the OLDEST is dropped and counted
} // namespace AudioVoiceLimits

// ---- DUCKING (card HK17) ----
//
// One rule of the mixer's: while any voice of the `sidechain` group is SOUNDING, the `target` group is turned down to `gain`, getting
// there in `attackSeconds`; when nothing of the sidechain has sounded for `holdSeconds` it comes back over `releaseSeconds`. The target's
// duck is a factor of its own beside its group gain, so GetGroupGain still answers the game's number and nothing a game stores (S20) ever
// holds a duck. Master as a target ducks everything, the sidechain included. It is keyed on the voice being there, never on how loud it
// is, and it is engine configuration: not on the audio ledger, not in the state hash, and a scene load does not clear it.
//
// A voice is sounding when it has not finished, was not taken by the voice cap and is not held silent by it, is not paused (its own, its
// group's or Master's), has started or starts within the block being mixed, has a volume above kPresentVolume (a fade's target counts,
// so a line fading in from silence is there), and its group (and Master) is not set to 0.
struct AudioDuckRule {
    uint8_t sidechain{AudioGroups::Voice};
    uint8_t target{AudioGroups::Music};
    float gain{0.35f};             // the depth, clamped to [0, 1]; a NaN refuses the whole rule
    float attackSeconds{0.1f};     // 0, negative or NaN is the usual 128-frame ramp: a gain does not step
    float holdSeconds{0.3f};       // negative or NaN is 0
    float releaseSeconds{0.8f};    // as attackSeconds
};
namespace AudioDuckLimits {
constexpr uint32_t kRules = 4;                // the slots AudioEngine::SetDuck writes
constexpr float kPresentVolume = 0.001f;      // a voice at or below this is not sounding, for a duck
} // namespace AudioDuckLimits

// ---- THE MASTER LIMITER (card HK17) ----
//
// Off by default, and then the last stage is the hard clamp it always was. On, a frame whose loudest channel is past `ceiling` turns every
// channel of that frame down by one gain, at once (no look-ahead, so no latency and nothing to flush), and the gain comes back by a fixed
// step a frame, reaching exactly 1.0 again; the clamp stays behind it. A run that never goes past the ceiling is bit for bit the same with
// it on or off. The first rise of an over is as flat as a cut would make it (the gain falls as fast as the signal grows): what the
// limiter keeps is the shape of what follows. It is engine configuration, not on the ledger or in the hash, and a scene load keeps it.
struct AudioLimiterSettings {
    static constexpr float kMinCeiling = 0.01f;
    bool enabled{false};
    float ceiling{1.0f};           // no output sample is past it while the limiter is on; clamped to [kMinCeiling, 1]
    float releaseSeconds{0.05f};   // from a gain of 0 back to 1: a dip to g takes (1 - g) of it. 0 or less is at once
};

// ---- WHAT THE MIXER SAYS ABOUT ITSELF (S34) ----
//
// Diagnostics only: nothing here is read back into a sample, and nothing of it is state a replay or a hash sees. It is filled from what the
// mixer has already written (the meters) and copied from its bookkeeping (the voice table).

// The LAST block's level on the master, measured after the clamp: what the device was given. [0] is left (or mono), [1] right.
struct AudioMeter {
    float peak[2]{};      // the largest |sample| of the block
    float rms[2]{};       // sqrt(mean of the squares) over the block
    float highest[2]{};   // the largest peak since the mixer was made
};

// What a mix block costs, timed on the audio thread with std::chrono::steady_clock and measured from before the lock is waited for, so
// a block the game thread made wait counts its wait.
struct AudioMixCost {
    uint64_t blocks{0};
    uint64_t frames{0};
    uint64_t lastNanos{0};
    uint64_t maxNanos{0};
    uint64_t totalNanos{0};
};

// One voice, with no strings in it: the mixer fills these while it holds its lock. The engine joins the clip's name outside it.
struct AudioVoiceRow {
    uint32_t id{0};
    uint8_t group{0};
    uint8_t priority{0};
    bool loop{false};
    bool paused{false};        // by its own pause or its group's (or Master's)
    bool isVirtual{false};     // silent: held by the voice cap, or at a gain of exactly zero
    float volume{0.0f};        // what the voice is at now, a fade or a ramp included (not times its group's gain)
    float left{0.0f};          // the two pan gains
    float right{0.0f};
    float pitch{1.0f};
    double positionSeconds{0.0};   // of the clip
    double durationSeconds{0.0};
};

// A copy of the mixer's state at one moment (AudioMixer::TrySnapshot). `voices` is in id order and leaves out the voices that have
// finished and the ones the cap took the place of that are still fading out: no call that takes an id reaches them.
struct AudioMixerSnapshot {
    AudioStats stats;
    AudioMeter master;
    AudioMixCost cost;
    std::array<float, AudioGroups::kSlots> groupGain{};     // the gain each group was set to
    std::array<bool, AudioGroups::kSlots> groupPaused{};
    std::array<float, AudioGroups::kSlots> groupDuck{};     // the factor a duck rule holds each group at now (HK17); 1.0 for one no rule turns down
    std::vector<AudioVoiceRow> voices;
};

// What the output device says of itself (AudioEngine::Diagnostics). Which of these a backend knows differs, and an unknown is -1, never
// a 0 that would read as healthy.
struct AudioStreamHealth {
    const char* backend{"none"};     // none, headless, alsa, xaudio2, aaudio, coreaudio
    uint64_t callbacks{0};           // blocks asked of the mixer: callbacks, or buffers written or submitted
    uint64_t framesPulled{0};        // frames of those the device was given
    int64_t underruns{-1};           // times the device ran out of audio
    int64_t deviceGlitches{-1};      // the device's own count of glitches
    uint32_t periodFrames{0};        // the size of a block, 0 if unknown
    uint32_t periodCount{0};         // how many are queued, 0 if unknown
    double latencySeconds{-1.0};     // from a sample written to a sample heard
};

// A volume group as Diagnostics lists it. Master's `voices` is every voice; another group's is the voices in it.
struct AudioGroupRow {
    uint8_t group{0};
    std::string name;
    float gain{1.0f};
    bool paused{false};
    uint32_t voices{0};
    float duck{1.0f};   // the factor a duck rule holds the group at now (HK17); 1.0 when no rule turns it down
};

struct AudioVoiceInfo {
    AudioVoiceRow row;
    std::string path;   // the clip's file or name, empty if the engine does not know it
};

// Everything the audio engine can say about itself (AudioEngine::Diagnostics), a plain copy: nothing in it points into the engine.
struct AudioDiagnostics {
    bool available{false};
    bool headless{false};
    bool stale{false};       // the mixer was busy: these are the last numbers it gave
    std::string status;      // AudioEngine::GetStatus()
    uint32_t sampleRate{0};
    uint32_t channels{0};
    AudioStats stats;
    AudioMeter master;
    AudioMixCost cost;
    AudioStreamHealth stream;
    std::vector<AudioGroupRow> groups;      // Master, the built-ins, then every DefineGroup name, in slot order
    std::vector<AudioVoiceInfo> voices;     // id order
};

} // namespace Supersonic

#pragma once

#include <cstdint>
#include <mutex>
#include <vector>

#include "core/AudioClip.hpp"
#include "core/AudioTypes.hpp"

namespace Supersonic {

// A parameter that is NaN, replaced by a number.
//
// A game computes a volume from a distance and a pitch from a speed, and either is NaN on the frame something
// upstream divided by zero. std::clamp(NaN, lo, hi) is NaN - both comparisons are false - so a NaN volume made the
// whole bus NaN, and a NaN pitch made a voice's cursor NaN so that it never ended. Every float that reaches the mixer
// goes through this first. ONLY a NaN: an infinity is a number the clamp already handles.
float numberOr(float value, float fallback);

// Software mixer: many voices in, one interleaved stereo stream out.
//
// ALSA, AAudio, CoreAudio and, since S10, XAudio2 give you one output stream and
// expect you to have already summed everything into it, so they need a mixer, and
// there is no reason for each of them to have its own. This is that mixer, with no
// platform header in sight, which is also what makes it testable without an audio
// device: an AudioEngine OWNS one on every platform, the backend is only the thing
// that pulls from it, and a headless engine is nothing but one, pumped by hand.
// (Windows used to hand XAudio2 one source voice per sound and let it do the
// summing; that second implementation is gone.)
//
// Semantics deliberately match what the XAudio2 per-voice path did, so a sound
// behaves the same on every platform: volume clamped to [0, 1], pitch as a
// frequency ratio clamped to [0.5, 2], and constant-power panning.
//
// THE VOICE CORE (S10)
//  - Voices are summed in id order. Ids only increase, so appending keeps the list sorted, and the float sum of
//    the voices that are there is the same whichever voices came and went in between. It is NOT the same for the
//    same voices added in another order: the sum follows the ids, and the ids follow the order of the Add calls.
//    (Float addition is not associative, so that order is the one thing a replay of the same calls must keep.)
//  - A parameter change does not step. Volume and the two side gains of the pan move linearly to their new value
//    over kRampFrames OUTPUT frames, counted from the first frame rendered after the change and indexed by the
//    frame, never by the block: the same frames are rendered whether a backend asks for them in one call or in
//    seven odd ones, bit for bit. A retarget in mid-ramp restarts from the value the ramp has reached. Pitch is
//    not ramped (it bends, it does not click).
//    THE ONE EXCEPTION is a voice that has not been mixed yet: there is nothing to be continuous with, so its
//    first parameters apply at once, and so does the first SetGroupGain of a mixer that has rendered nothing.
//    A caller that sets parameters after a block was mixed and reads frame 0 of the next gets the OLD value.
//  - A group of sixteen linear gains, ramped the same way. A voice is heard at its volume times its group's gain
//    times Master's (slot 0). With every gain 1.0 and nothing ramping, a single voice is the old mixer's arithmetic
//    operation for operation, so what it renders is bit-identical to what it always was.
//  - A one-shot is finished in the block that renders its LAST frame (not at the top of the next frame that is
//    asked for), so a clip of N frames at a step of exactly 1.0 reads finished after exactly N frames.
//  - A voice whose gain is exactly zero with nothing ramping is VIRTUAL for that block: it is not sampled, but its
//    cursor advances every frame with the same step and the same wrap-or-finish test as an audible one, so it is
//    exactly where an audible twin would be.
class AudioMixer {
public:
    using VoiceId = uint32_t;
    static constexpr VoiceId kInvalidVoice = 0xFFFFFFFFu;

    // Frames a parameter takes to reach its new value: about 2.7 ms at 48 kHz, a count of output frames.
    static constexpr uint32_t kRampFrames = 128;

    static constexpr float kMinPitch = 0.5f;
    static constexpr float kMaxPitch = 2.0f;

    AudioMixer(uint32_t outputSampleRate, uint16_t outputChannels);

    // The clip must outlive the voice. AudioEngine owns its clips in a map
    // whose nodes are address-stable, which is what makes that safe to promise
    // while the audio thread is reading.
    // The legacy form. Its priority is AudioPlayParams' default, 128, loop or not: AudioEngine::Play(path, loop, volume, pitch)
    // gives a loop 192 (music and ambience are missed more than a footstep), so a caller that wants the engine's ranking from
    // the mixer passes params.
    VoiceId Add(const AudioClip& clip, bool loop, float volume, float pitch);
    VoiceId Add(const AudioClip& clip, const AudioPlayParams& params);
    // The same, saying how it went: Started, Virtualised (a loop the voice cap silenced) or Refused (kInvalidVoice).
    // An invalid clip is Refused here and ClipUnavailable one level up.
    VoiceId Add(const AudioClip& clip, const AudioPlayParams& params, AudioPlayStatus* status);

    // Takes a voice out at once (the caller's own stop: no fade, as a hard cut is what Stop is for). An id that is not
    // there, or that the cap has already taken, is nothing.
    void Remove(VoiceId voice);

    // THE VOICE CAP (S10). At most `maxAudible` voices (default 64, clamped to 1..256) are heard at once, and no more
    // than AudioVoiceLimits::kCeiling (256) voices exist, silent ones counted. See the notes above the class.
    void SetMaxVoices(uint32_t maxAudible);
    uint32_t MaxVoices() const;
    AudioStats Stats() const;
    // The ids of the one-shots the cap took the slot of since the last call, oldest first: the voices that were
    // removed behind their owner's back, whose owner (AudioEngine) forgets what they were reading.
    std::vector<VoiceId> TakeStolen();

    // THE CLIP'S LIFETIME (S10 review). A voice reads its clip's sample buffer from the audio thread, and the clip must
    // outlive it; a voice the cap took the place of keeps reading it for up to kRampFrames frames while it fades out, with
    // nobody holding its id (the engine forgot it when it was taken). These two are how the engine's clip-lifetime calls
    // see such a voice, which no other call here can.
    //
    // True when a voice that is still rendered - one a caller holds, a loop the cap holds silent, or one fading out - reads
    // this clip. A voice that has finished reads nothing.
    bool IsReadingClip(const AudioClip& clip) const;
    // Takes out, at once, every voice the cap took the place of that is still fading out under this clip, and returns how
    // many. A voice a caller holds is not touched: ending that is the caller's own Remove.
    size_t DropFadingVoicesReading(const AudioClip& clip);

    // Pitch applies at once; volume and pan ramp (see above), except on a voice that has not been mixed yet.
    void SetParameters(VoiceId voice, float volume, float pitch, float pan);

    // What Add fixed and a component can edit while its voice plays (S10 review): the loop flag, the group and the priority.
    // Loop and priority apply at once and are not heard: a loop turned off ends at the end of the clip (even if its cursor is
    // already past it), one turned on never ends, and the priority is what the cap ranks the voice by from now on. A group change
    // is heard, so for a voice that has been mixed it is a crossfade from the old group's gain to the new one's over
    // kRampFrames frames, indexed by the frame like every ramp; a voice nobody has heard takes it at once. A group outside the
    // sixteen slots, a group the voice is already in, and an id that is not in the mixer, change nothing. A second change of
    // group inside the fade starts a new fade from the group the first was going to (the part of the first fade that had not
    // happened is not heard).
    void SetVoiceMode(VoiceId voice, bool loop, uint8_t group, uint8_t priority);

    // False once a non-looping voice has rendered its last frame, and for an id that is not in the mixer.
    // What AudioSystem uses to notice a one-shot has finished (it was XAudio2's BuffersQueued check on the old Windows path).
    bool IsPlaying(VoiceId voice) const;

    // Where a voice's cursor is, in SOURCE frames (fractional: pitch and rate conversion are one operation),
    // or -1 for an id that is not in the mixer. A finished voice stays where it stopped, at or past the clip's end. A LOOP
    // that has just rendered its last frame is also at the clip's end: it wraps at the top of the next frame that is rendered, so
    // between blocks a loop's position can read exactly the clip's length and not 0.
    double PositionOf(VoiceId voice) const;

    size_t VoiceCount() const;

    uint32_t SampleRate() const { return m_outputSampleRate; }

    // A group's gain is linear, clamped to [0, 1], and ramps over kRampFrames frames like a voice's volume; the
    // first call on a mixer that has rendered nothing applies at once. A NaN, and a group outside the sixteen
    // slots, change nothing. Slot 0 is Master.
    void SetGroupGain(uint8_t group, float gain);
    // The gain a group has been set to (its target, not the point a ramp has reached); 1.0 for a slot not set, 0 for one outside the table.
    float GroupGain(uint8_t group) const;

    // Writes `frames` interleaved output frames, overwriting whatever was in
    // the buffer. Called from the audio thread; every other method may be
    // called from the game thread at the same time.
    //
    // Output is clamped to [-1, 1]. Summing several voices can exceed that, and
    // wrapping instead of clamping turns a loud moment into a burst of noise.
    void Mix(float* out, size_t frames);

    // Same, as 16-bit signed - what most ALSA and CoreAudio configurations
    // want, and doing the conversion here keeps it out of both backends.
    void MixInt16(int16_t* out, size_t frames);

private:
    // A value that moves in a straight line to a target over kRampFrames frames. `pos` counts the frames of
    // the ramp that have been rendered; kRampFrames is settled, and then the value is `to` exactly.
    struct Ramp {
        float from{0.0f};
        float to{0.0f};
        uint32_t pos{kRampFrames};

        bool settled() const { return pos >= kRampFrames; }
        // The value at frame `p` of the ramp. p / 128 is exact in a float, so no block size enters it.
        float at(uint32_t p) const {
            return p >= kRampFrames ? to : from + (to - from) * (static_cast<float>(p) * (1.0f / static_cast<float>(kRampFrames)));
        }
        float now() const { return at(pos); }
        void setNow(float value) { from = value; to = value; pos = kRampFrames; }
        void retarget(float value) {
            if (settled() && to == value) return;   // already there: nothing to move, and nothing pending
            from = now();
            to = value;
            pos = 0;
        }
        void advance(size_t frames) {
            const size_t left = kRampFrames - (pos < kRampFrames ? pos : kRampFrames);
            pos += static_cast<uint32_t>(frames < left ? frames : left);
        }
    };

    struct Voice {
        VoiceId id{kInvalidVoice};
        const AudioClip* clip{nullptr};

        // In source frames. Fractional because pitch and sample-rate conversion
        // are the same operation: step through the source faster or slower and
        // interpolate. An integer cursor would quantise every pitch to a ratio
        // the source rate happens to allow.
        double cursor{0.0};
        double step{1.0};

        Ramp volume;
        Ramp left;
        Ramp right;
        uint8_t group{AudioGroups::Sfx};
        uint8_t priority{128};
        bool loop{false};
        bool finished{false};
        // A change of group while the voice plays (SetVoiceMode): the group it was in and how far along the crossfade from it to
        // `group` has got. 1.0 and settled is the voice that never changed group, and then `fromGroup` is not read.
        uint8_t fromGroup{AudioGroups::Sfx};
        Ramp swap{1.0f, 1.0f, kRampFrames};
        // Whether a frame of this voice has been rendered: until then its parameters apply at once.
        bool mixed{false};

        // THE CAP'S WORK ON THIS VOICE. `cap` is 1 for a voice that is heard and ramps to 0 for one the cap holds
        // silent (and back), so neither the silencing nor the return is a step. `capHeld` is the decision (cap's target).
        Ramp cap;
        bool capHeld{false};
        // A one-shot that was taken from: fading out under its replacement, gone when the fade is over, and not there
        // for any call in the meantime.
        bool dying{false};
    };

    // Reads one channel of one source frame as a normalised float, whatever the
    // clip's storage format is.
    static float sampleAt(const AudioClip& clip, size_t frame, uint16_t channel);

    // Linear interpolation between the two frames the cursor sits between.
    static float sampleInterpolated(const AudioClip& clip, double cursor, uint16_t channel);

    double stepFor(const AudioClip& clip, float pitch) const;

    // The voice with this id (the list is sorted by id), or null.
    Voice* find(VoiceId id);
    const Voice* find(VoiceId id) const;

    // The gain a group slot contributes `p` frames into the block being rendered, times Master's.
    float chainAt(uint8_t group, uint32_t p) const;

    void mixVoice(Voice& voice, float* out, size_t frames);

    // --- the voice cap; every one of these is called with the mutex held ---
    // Volume times group times Master, as targets (not where a ramp has got to): what the ranking is made of.
    float targetGain(const Voice& voice) const;
    // Not finished, not dying, not held, and at a gain above zero.
    bool countsAsAudible(const Voice& voice) const;
    size_t audibleCount() const;
    // Voices that have not finished and are not dying: what the ceiling counts.
    size_t liveCount() const;
    // The audible voice with the lowest priority, then the lowest gain, then the smallest id (on a tie the OLDEST is the one
    // taken from or silenced); null if none. rebalance() is the mirror: the held loop with the highest priority, then the
    // loudest, then the oldest, comes back first.
    Voice* lowestRankedAudible();
    void demote(Voice& voice);
    void promote(Voice& voice);
    // Takes a one-shot's place: it fades out (or, never having been heard, is simply removed) and is recorded as stolen.
    void takeFrom(VoiceId id);
    // Fills free audible slots with the best-ranked held voices, and removes dying voices whose fade is over.
    void rebalance();
    void sweepDying();

    uint32_t m_outputSampleRate;
    uint16_t m_outputChannels;

    mutable std::mutex m_mutex;
    std::vector<Voice> m_voices;   // in id order, always
    VoiceId m_nextId{1};

    Ramp m_groups[AudioGroups::kSlots];   // all 1.0, settled
    uint64_t m_framesRendered{0};

    uint32_t m_maxAudible{AudioVoiceLimits::kDefaultAudible};
    uint32_t m_peakVoices{0};
    uint64_t m_stolenCount{0};
    uint64_t m_refusedCount{0};
    uint64_t m_virtualisedCount{0};
    std::vector<VoiceId> m_stolenIds;

    std::vector<float> m_scratch;
};

} // namespace Supersonic

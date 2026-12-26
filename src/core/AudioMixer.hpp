#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <vector>

#include "core/AudioClip.hpp"
#include "core/AudioStream.hpp"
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
//    (What IS decided by the block is named where it is: a held loop's return under the voice cap, and a duck rule.)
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
    // The most voices that have sounded at once: Stats().peakVoices without the lock, for a caller that asks every frame and must not wait for a block being mixed.
    uint32_t PeakVoices() const;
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
    // Forgets every voice that has finished and still points into `clip` (nobody has reaped it): what lets the clip's samples be freed (HU13). A finished
    // voice is not rendered and holds no slot of the cap, so nothing heard changes. Its id answers as a reaped one's does. Returns how many.
    size_t DropFinishedVoicesReading(const AudioClip& clip);

    // Pitch applies at once; volume and pan ramp (see above), except on a voice that has not been mixed yet.
    void SetParameters(VoiceId voice, float volume, float pitch, float pan);

    // MUFFLING (HK18). A one-pole low-pass for each voice: y = y + a (x - y), run on the sample after interpolation and before the pan, one
    // state for each output channel, with a = 1 - exp(-2 pi fc / rate) at the mixer's OUTPUT rate (so the cutoff is in output hertz whatever
    // the voice's pitch). AudioPlayParams::lowPassHz sets it from the first frame; SetVoiceLowPass moves it, the coefficient sliding to its new
    // value over kRampFrames frames like a volume (a voice nobody has heard takes it at once). AudioLowPass says when a cutoff is "off"; a
    // voice that is off runs no filter and is not changed by a single bit. A filter starts, or starts again (a voice the cap silenced, or one
    // that was at a gain of exactly zero), with its state at the sample it finds, so there is nothing to slide away from. Two honest limits:
    // the exponential is libm's, so the coefficient may differ in the last bit between platforms (no audio is in any hash, and on one platform
    // the output is the same bits however the blocks are cut), and a ramp that ends at "off" lands on a = 1, where y + 1 (x - y) is not exactly
    // x for that one frame (about 1e-8, and the only place a muffled voice and an untouched one can differ).
    // A NaN changes nothing, and so does an id that is not there.
    void SetVoiceLowPass(VoiceId voice, float hz);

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
    // A voice that has not been heard yet: it is waiting out its start delay (AudioPlayParams::startDelaySeconds). False for an id that is not in the mixer.
    bool IsWaiting(VoiceId voice) const;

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

    // ---- TRANSPORT (S11) -----------------------------------------------------------------------------------------
    //
    // What a caller can do to a voice after it has started, with the S10 rule intact: nothing steps. All of it is under the one
    // mutex, indexed by the OUTPUT frame and never by the block, so the same frames come out whether a backend asks for them in
    // one call or in seven odd ones. A virtual voice (gain exactly zero) honours every call here exactly as an audible one does.
    //  - Pause and Resume go through the same 128-frame ramp as a parameter: the voice keeps rendering, fading to silence, and
    //    when the ramp has reached zero the voice is FROZEN: its cursor, its delay, its fades and its events stop, and a loop does
    //    not wrap. Resume ramps back in from the frame where it stopped. A voice nobody has heard (never mixed) pauses at once.
    //    A paused voice is still a voice: it is playing, holds its slot of the voice cap and is not reaped. A call that repeats
    //    the state a voice is in or is going to (a Pause of a voice that is pausing) changes nothing, so a caller may make it every
    //    frame: a restarted ramp would never land.
    //  - SeekSeconds jumps the cursor to the given time in the CLIP (not the output): a hard cut, so a caller that wants it
    //    inaudible pauses, seeks and resumes. Negative is 0, a time at or past the end is the end (a one-shot is then finished
    //    at once, with its Finished event; a loop wraps at its next frame), a NaN is ignored (false). False too for a voice that
    //    is not there or has finished.
    //  - SetLoop changes the loop flag of a live voice without moving its cursor; turning it off ends the voice at the end of the
    //    clip (and not at the loop's end, so the tail after a loop point is played out).
    //  - SetLoopPointsSeconds sets the part of the clip a loop repeats: [start, end) in seconds of the clip. (0, 0) or an end at or
    //    past the clip's, or an end not after the start, is the whole clip. A NaN changes nothing. The cursor is left where it is: a
    //    voice before `start` plays up to `end` once (the intro) and then wraps from `end` to `start`, keeping the fraction of a frame
    //    it overshot by, so a long loop does not drift. (Interpolation reads the clip's next frame, as everywhere: a loop that ends
    //    inside the clip blends one frame of what comes after `end` at a fractional step.)
    //  - FadeTo moves the voice's volume to `volume` (clamped to [0, 1]) in exactly round(seconds * rate) output frames, from where
    //    it is now: it is at the target on the frame that is that many frames in, and FadeDone is sent as the last of them is
    //    rendered. A fade replaces the 128-frame ramp of SetParameters while it runs, and SetParameters that asks for a DIFFERENT
    //    volume cancels it (from the volume the fade had reached); one that asks for the volume the fade is going to changes
    //    nothing of it. A NaN or non-positive time snaps (the volume is the target on the next frame, and FadeDone is sent at once).
    //    A fade that is already heading to the same volume by the same shape is left running (a repeated call is not a restart); a
    //    FadeTo of a voice that was stopping cancels the stop.
    //  - StopWithFade is a FadeTo(0) after which the voice is finished: FadeDone and then Finished in the block that renders its
    //    last frame. With no time it finishes at once. A voice that is already stopping keeps its first time, and a PAUSED voice does not
    //    fade (nothing of it moves): its stop waits for the resume.
    //  - Position and duration are in seconds of the CLIP (the position is the mixed position: the device's latency is not in
    //    it); -1 for a voice that is not there.
    //  - SetGroupPaused pauses every voice of a group through its own ramp of `fadeSeconds` (a NaN is 0.02), and SetGroupGain's
    //    second form fades a group's gain over a time instead of 128 frames. Master's pause pauses everything.
    //  - Events (see AudioEventKind) wait in a queue of 256; TakeEvents moves them out, oldest first. A full queue drops its oldest and counts.
    void Pause(VoiceId voice);
    void Resume(VoiceId voice);
    bool IsPaused(VoiceId voice) const;
    bool SeekSeconds(VoiceId voice, double seconds);

    // ---- STREAM VOICES (card HK19) --------------------------------------------------------------------------------
    //
    // A voice that reads a track a piece at a time (core/AudioStream.hpp) instead of a clip. It is a voice like any other: every call above means
    // for it what it means for a clip. Its loop points are whole frames (one between two is rounded, which a clip's is not). With whole ones its
    // samples are the whole clip's, except that at a pitch that is not 1 the last frame of a loop interpolates toward the loop's first. Moving it,
    // or changing what it loops, throws away what was decoded and waits for the refill.
    //
    // A BLOCK THAT FINDS NOTHING DECODED is silent for that voice, which holds its place (and its fades) until there is, and is counted
    // (AudioStats::streamUnderruns), the refill after a play or a move excepted. The audio thread never waits.
    VoiceId AddStream(std::shared_ptr<AudioStreamSource> stream, const AudioPlayParams& params, AudioPlayStatus* status = nullptr);
    // For a mixer that is pumped by hand (no audio thread): a frame that is not there is decoded on the spot.
    void SetInlineStreamFill(bool on);
    void SetLoop(VoiceId voice, bool loop);
    void SetLoopPointsSeconds(VoiceId voice, double startSeconds, double endSeconds);
    void FadeTo(VoiceId voice, float volume, float seconds, FadeShape shape = FadeShape::Linear);
    void StopWithFade(VoiceId voice, float seconds);
    double PositionSecondsOf(VoiceId voice) const;
    double DurationSecondsOf(VoiceId voice) const;
    void SetGroupPaused(uint8_t group, bool paused, float fadeSeconds = 0.02f);
    bool IsGroupPaused(uint8_t group) const;
    void SetGroupGain(uint8_t group, float gain, float seconds);
    size_t TakeEvents(std::vector<AudioEvent>& out);

    // ---- DUCKING (card HK17) -------------------------------------------------------------------------------------
    //
    // Up to AudioDuckLimits::kRules rules (see AudioDuckRule), each in a slot. SetDuck is false, and changes nothing, for a slot or a group
    // that does not exist and for a NaN depth. ClearDuck lets the target back up over the rule's own release.
    //
    // THE DECISION IS MADE ONCE A BLOCK, at the top of Mix, before any voice is mixed; the ramps it starts are frame-exact. A voice can only
    // enter the mixer between blocks, so a sidechain that starts at once ducks from its own first frame; a DELAYED one ducks from the start
    // of the block its first frame falls in (up to one block early, never late). One that stops is seen at the next block start, and the
    // hold and the release are counted from there, so they begin up to a block late. Two rules on one target take the deeper (smaller)
    // factor; a rise is made over the release of the rule that had taken it that far down.
    bool SetDuck(uint32_t slot, const AudioDuckRule& rule);
    void ClearDuck(uint32_t slot);
    // The rule in the slot (depth clamped, a bad time 0), or nothing.
    std::optional<AudioDuckRule> GetDuck(uint32_t slot) const;

    // ---- THE MASTER LIMITER (card HK17; AudioLimiterSettings says what it does) ----------------------------------
    //
    // SetLimiter is false, and changes nothing, for a NaN. Switched off while it is turning down, it releases to exactly 1.0 and then
    // stops; the release also runs on through silence after the voices have ended, so no later voice meets a gain left over.
    bool SetLimiter(const AudioLimiterSettings& settings);
    AudioLimiterSettings Limiter() const;

    // ---- WHAT A DEBUG PANEL READS (S34) ----------------------------------------------------------------------------
    //
    // A copy of the meters, the mix time, the groups and the voices, WITHOUT waiting for the audio thread: false, with `out` left as it
    // was, when the lock is held (a block is being mixed, or another call is in). The room for every voice is reserved before the lock is
    // tried, so nothing is allocated while it is held. The meters are of the last block and the mix time is read on the audio thread; neither
    // is ever an input to a sample.
    bool TrySnapshot(AudioMixerSnapshot& out) const;
    uint16_t Channels() const { return m_outputChannels; }

    // TEST SEAMS, not for a game. SetClockForTest replaces the clock the mix time is read from (two reads a block, in nanoseconds);
    // nullptr restores std::chrono::steady_clock. SetBlockProbeForTest is called inside Mix with the lock held, which is how a test asks
    // for a snapshot during a mix without a sleep.
    using ClockFn = uint64_t (*)();
    void SetClockForTest(ClockFn clock);
    void SetBlockProbeForTest(std::function<void()> probe);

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
    // A value that moves in a straight line to a target over `length` frames (kRampFrames unless a caller asked for a time).
    // `pos` counts the frames of the ramp that have been rendered; `length` is settled, and then the value is `to` exactly.
    // A length of 0 is a step (a pause that was asked to happen at once).
    struct Ramp {
        float from{0.0f};
        float to{0.0f};
        uint32_t pos{kRampFrames};
        uint32_t length{kRampFrames};
        float inverse{1.0f / static_cast<float>(kRampFrames)};

        bool settled() const { return pos >= length; }
        // The value at frame `p` of the ramp. For the default length p / 128 is exact in a float, so no block size enters it.
        float at(uint32_t p) const {
            return p >= length ? to : from + (to - from) * (static_cast<float>(p) * inverse);
        }
        float now() const { return at(pos); }
        void setNow(float value) { from = value; to = value; pos = length; }
        void retarget(float value, uint32_t frames = kRampFrames) {
            if (settled() && to == value) return;   // already there: nothing to move, and nothing pending
            from = now();
            to = value;
            pos = 0;
            length = frames;
            inverse = frames ? 1.0f / static_cast<float>(frames) : 0.0f;
        }
        void advance(size_t frames) {
            const size_t left = length - (pos < length ? pos : length);
            pos += static_cast<uint32_t>(frames < left ? frames : left);
        }
    };

    // A fade of a voice's volume that is counted in OUTPUT frames and computed in double, so that it lands on its target on the
    // frame it was asked for (FadeTo, StopWithFade and the fade-in of AudioPlayParams). While it is active it replaces the volume
    // ramp: the volume is read from here.
    struct Fade {
        bool active{false};
        bool stopAtEnd{false};
        FadeShape shape{FadeShape::Linear};
        float from{0.0f};
        float to{0.0f};
        uint64_t length{0};
        uint64_t pos{0};

        float valueAt(uint64_t p) const;
    };

    // The channels a filter keeps a state for; a mixer built wider than this (no backend is) passes the rest through dry.
    static constexpr size_t kFilterChannels = 8;

    struct Voice {
        VoiceId id{kInvalidVoice};
        const AudioClip* clip{nullptr};
        // A stream voice's track (null for a clip), of which `clip` is only the header. `streamOffset` is what is added to the cursor's whole
        // frame to have its place in the stream's play order.
        std::shared_ptr<AudioStreamSource> stream;
        int64_t streamOffset{0};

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

        // THE TRANSPORT (S11). `pause` is 1 for a voice that plays and ramps to 0 for one that is paused; once settled at 0 the
        // voice is frozen (nothing of it advances). `delayLeft` is the output frames still to wait before it is heard, and
        // nothing advances during them. The loop is [loopStart, loopEnd) in source frames: the whole clip unless set.
        Ramp pause;
        uint64_t delayLeft{0};
        double loopStart{0.0};
        double loopEnd{0.0};
        Fade fade;

        // THE LOW-PASS (HK18). `lowPass` is the coefficient a in (0, 1], 1 being off; `lowState` the filter's y for each output channel,
        // meaningful only while `lowPrimed` (false until the first frame that is filtered, and again after any frame that is not).
        Ramp lowPass;
        std::array<float, kFilterChannels> lowState{};
        bool lowPrimed{false};
    };

    // Reads one channel of one source frame as a normalised float, whatever the
    // clip's storage format is.
    static float sampleAt(const AudioClip& clip, size_t frame, uint16_t channel);

    // Linear interpolation between the two frames the cursor sits between.
    static float sampleInterpolated(const AudioClip& clip, double cursor, uint16_t channel);

    double stepFor(const AudioClip& clip, float pitch) const;
    // The one-pole coefficient a for a cutoff at this mixer's rate; 1 for "off" (AudioLowPass). Not for a NaN, which is off here.
    float lowPassCoefficient(float hz) const;

    // The voice with this id (the list is sorted by id), or null.
    Voice* find(VoiceId id);
    const Voice* find(VoiceId id) const;

    // The gain a group slot contributes `p` frames into the block being rendered, times Master's, each with its duck.
    float chainAt(uint8_t group, uint32_t p) const;
    // The same for the group's pause ramp (Master's too), and whether it is frozen by then: settled at zero.
    float pauseChainAt(uint8_t group, uint32_t p) const;
    bool groupFrozenAt(uint8_t group, uint32_t p) const;

    // Both Adds. `frames` is the track's length, `loopStart`/`loopEnd` the loop its file names (equal for none).
    VoiceId addVoice(const AudioClip& clip, size_t frames, uint64_t loopStart, uint64_t loopEnd, std::shared_ptr<AudioStreamSource> stream,
                     const AudioPlayParams& params, AudioPlayStatus* status);
    static size_t lengthOf(const Voice& voice);
    static uint64_t streamPosition(const Voice& voice);
    static void restartStream(Voice& voice);
    static float sampleOfFrame(const uint8_t* frame, uint16_t bitsPerSample, uint16_t channels, uint16_t channel);
    // The bytes of the frame under a stream voice's cursor and of the one after it. False when they are not there to be heard: the voice has
    // ended, or has to wait.
    bool streamFrames(Voice& voice, const uint8_t*& here, const uint8_t*& next);
    AudioStreamSource::At awaitFrame(AudioStreamSource& stream, uint64_t keep, uint64_t position, const uint8_t*& frame);

    void mixVoice(Voice& voice, float* out, size_t frames);
    // The limiter's stage (HK17), between the sum of the voices and the clamp; with the mutex held. Makes a NaN silence before it works
    // out a gain, so that one cannot poison it.
    void limitLocked(float* out, size_t frames);

    // --- ducking (HK17); both called with the mutex held, before the voices of a block are mixed ---
    // Whether any voice of `group` is sounding in the block of `frames` frames about to be rendered (AudioDuckRule says what that is).
    bool sidechainSounds(uint8_t group, size_t frames) const;
    // Decides every rule for the block, and retargets the duck ramps of the groups they turn down or let back up.
    void applyDucking(size_t frames);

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

    // --- the transport; called with the mutex held ---
    void pushEvent(const Voice& voice, AudioEventKind kind);
    // Ends a voice: marks it finished and sends Finished, once. Not for a voice the cap took from (it says nothing).
    void finishVoice(Voice& voice);
    // The volume a voice has now, whether a fade or a ramp is moving it.
    float currentVolume(const Voice& voice) const;

    uint32_t m_outputSampleRate;
    uint16_t m_outputChannels;

    mutable std::mutex m_mutex;
    bool m_inlineStreamFill{false};
    uint64_t m_streamUnderruns{0};
    std::vector<Voice> m_voices;   // in id order, always
    VoiceId m_nextId{1};

    Ramp m_groups[AudioGroups::kSlots];   // all 1.0, settled
    Ramp m_groupPause[AudioGroups::kSlots];   // all 1.0 (playing), settled; 0 is paused

    // The duck rules (HK17), and one factor a group beside its gain: 1.0, settled, for a group no rule has turned down.
    struct DuckSlot {
        bool set{false};
        AudioDuckRule rule;               // as GetDuck answers it
        uint32_t attackFrames{kRampFrames};
        uint32_t releaseFrames{kRampFrames};
        uint64_t holdFrames{0};
        bool engaged{false};              // its sidechain is sounding, or has been silent for less than the hold
        bool silent{false};               // engaged and no longer sounding: the hold is running
        uint64_t silentSince{0};          // m_framesRendered at the first block start it was not sounding
    };
    DuckSlot m_ducks[AudioDuckLimits::kRules];
    Ramp m_groupDuck[AudioGroups::kSlots];
    uint32_t m_duckRelease[AudioGroups::kSlots]{};   // the release of the rule that took the group as far down as it is

    // The limiter (HK17): its settings, the gain a frame may recover by, the gain now (exactly 1.0 when it has nothing to do) and what
    // it has done.
    AudioLimiterSettings m_limiter;
    float m_limiterStep{1.0f};
    float m_limiterGain{1.0f};
    float m_limiterMinGain{1.0f};
    uint64_t m_limitedFrames{0};
    uint64_t m_framesRendered{0};

    uint32_t m_maxAudible{AudioVoiceLimits::kDefaultAudible};
    std::atomic<uint32_t> m_peakVoices{0};   // written under m_mutex, read without it (PeakVoices)
    uint64_t m_stolenCount{0};
    uint64_t m_refusedCount{0};
    uint64_t m_virtualisedCount{0};
    // What the last stage of Mix has cut (AudioStats says what each is).
    uint64_t m_clippedSamples{0};
    uint64_t m_nanSamples{0};
    float m_peakBeforeClamp{0.0f};
    std::vector<VoiceId> m_stolenIds;
    std::deque<AudioEvent> m_events;
    uint64_t m_eventsDropped{0};

    std::vector<float> m_scratch;

    // --- diagnostics (S34); everything but the clock pointer is under the mutex ---
    // The counts of Stats(), taken with the lock held.
    AudioStats statsLocked() const;
    // Peak, RMS and highest of the block just written, and the block's time. `out` is read and never written.
    void meterLocked(const float* out, size_t frames);
    void costLocked(uint64_t began, ClockFn clock, size_t frames);

    AudioMeter m_meter;
    AudioMixCost m_cost;
    std::atomic<ClockFn> m_clock;
    std::function<void()> m_blockProbe;
};

} // namespace Supersonic

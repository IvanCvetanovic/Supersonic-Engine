// Regression tests for the software mixer.
//
// The mixer is what makes audio possible off Windows: XAudio2 sums voices
// itself, ALSA and CoreAudio hand you one stream and expect the summing to have
// already happened. It has no platform header in it, so all of it is testable
// without an output device - which is the whole reason it is a separate class
// rather than code inside each backend.

#include "TestHarness.hpp"
#include "core/AudioMixer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <limits>
#include <thread>
#include <vector>

using namespace Supersonic;

namespace {

// A clip of `frames` frames where every sample of every channel is `value`,
// stored as 16-bit signed - by far the most common WAV format.
AudioClip constantClip(size_t frames, float value, uint16_t channels = 1,
                       uint32_t sampleRate = 48000) {
    AudioClip clip;
    clip.channels = channels;
    clip.sampleRate = sampleRate;
    clip.bitsPerSample = 16;
    clip.pcm.resize(frames * channels * sizeof(int16_t));

    const auto sample = static_cast<int16_t>(value * 32767.0f);
    for (size_t i = 0; i < frames * channels; ++i) {
        std::memcpy(clip.pcm.data() + i * sizeof(int16_t), &sample, sizeof(sample));
    }
    return clip;
}

// A ramp from 0 to 1 across the clip, for checking cursor movement.
AudioClip rampClip(size_t frames, uint32_t sampleRate = 48000) {
    AudioClip clip;
    clip.channels = 1;
    clip.sampleRate = sampleRate;
    clip.bitsPerSample = 16;
    clip.pcm.resize(frames * sizeof(int16_t));

    for (size_t i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(frames);
        const auto sample = static_cast<int16_t>(t * 32767.0f);
        std::memcpy(clip.pcm.data() + i * sizeof(int16_t), &sample, sizeof(sample));
    }
    return clip;
}

float peak(const std::vector<float>& buffer) {
    float highest = 0.0f;
    for (const float v : buffer) highest = std::max(highest, std::abs(v));
    return highest;
}

// ---- The voice core (S10) ---------------------------------------------------------------------------------
//
// Every expectation below is computed by code in THIS file from the numbers the test chose, never by asking the
// mixer what it would do.

// A 16-bit clip whose frames all differ from their neighbours (a saw of large integers), so that a cursor that is a
// single frame out, or a channel that is swapped, is a different number.
AudioClip sawClip16(size_t frames, uint16_t channels = 1, uint32_t rate = 48000) {
    AudioClip clip;
    clip.channels = channels;
    clip.sampleRate = rate;
    clip.bitsPerSample = 16;
    clip.pcm.resize(frames * channels * sizeof(int16_t));
    for (size_t i = 0; i < frames * channels; ++i) {
        const auto v = static_cast<int16_t>((static_cast<int>(i * 37u % 2001u) - 1000) * 30);
        std::memcpy(clip.pcm.data() + i * sizeof(int16_t), &v, sizeof(v));
    }
    return clip;
}

// A clip of one integer level, so that a gain is read straight off the output.
AudioClip levelClip(int16_t level, size_t frames, uint32_t rate = 48000) {
    AudioClip clip;
    clip.channels = 1;
    clip.sampleRate = rate;
    clip.bitsPerSample = 16;
    clip.pcm.resize(frames * sizeof(int16_t));
    for (size_t i = 0; i < frames; ++i) std::memcpy(clip.pcm.data() + i * sizeof(int16_t), &level, sizeof(level));
    return clip;
}

float levelOf(int16_t level) { return static_cast<float>(level) / 32768.0f; }

// What a frame of a ramp reads: a straight line from `from` to `to` over 128 frames, then `to`.
float rampValue(float from, float to, uint32_t frame) {
    if (frame >= AudioMixer::kRampFrames) return to;
    return from + (to - from) * (static_cast<float>(frame) / 128.0f);
}

float leftSide(float pan) { return std::sqrt(0.5f * (1.0f - pan)); }
float rightSide(float pan) { return std::sqrt(0.5f * (1.0f + pan)); }

// A mixer's output for `total` frames, asked for in the blocks given (cycled), as one buffer.
std::vector<float> render(AudioMixer& mixer, size_t total, const std::vector<size_t>& blocks, uint16_t channels = 2) {
    std::vector<float> all(total * channels, 0.0f);
    size_t done = 0;
    for (size_t b = 0; done < total; ++b) {
        const size_t n = std::min(blocks[b % blocks.size()], total - done);
        mixer.Mix(all.data() + done * channels, n);
        done += n;
    }
    return all;
}

bool sameBits(const std::vector<float>& a, const std::vector<float>& b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

// A FROZEN transcription of what the mixer did for ONE voice before S10: parameters applied at once, the finish
// noticed at the top of the next frame asked for, the cursor wrapped by fmod, constant-power sides, the sum clamped.
// It reads a 16-bit clip itself. It is a second opinion on the arithmetic, and it never changes: a voice that
// differs from it differs from what every game has always heard.
struct LegacyVoice {
    const AudioClip* clip{nullptr};
    uint32_t outputRate{48000};
    uint16_t outputChannels{2};
    double cursor{0.0};
    double step{1.0};
    float volume{1.0f};
    float pan{0.0f};
    bool loop{false};
    bool finished{false};
};

float legacySample(const AudioClip& clip, size_t frame, uint16_t channel) {
    const uint16_t source = channel < clip.channels ? channel : uint16_t{0};
    int16_t v = 0;
    std::memcpy(&v, clip.pcm.data() + (frame * clip.channels + source) * sizeof(int16_t), sizeof(v));
    return static_cast<float>(v) / 32768.0f;
}

LegacyVoice legacyVoice(const AudioClip& clip, uint32_t outputRate, uint16_t outputChannels, bool loop, float volume,
                        float pitch, float pan) {
    LegacyVoice v;
    v.clip = &clip;
    v.outputRate = outputRate;
    v.outputChannels = outputChannels;
    v.step = static_cast<double>(clip.sampleRate) / static_cast<double>(outputRate) *
             static_cast<double>(std::clamp(pitch, 0.5f, 2.0f));
    v.volume = std::clamp(volume, 0.0f, 1.0f);
    v.pan = std::clamp(pan, -1.0f, 1.0f);
    v.loop = loop;
    return v;
}

void legacyMix(LegacyVoice& voice, float* out, size_t frames) {
    const AudioClip& clip = *voice.clip;
    const size_t sourceFrames = clip.pcm.size() / (clip.channels * sizeof(int16_t));
    const size_t channels = voice.outputChannels;
    std::fill(out, out + frames * channels, 0.0f);
    if (!voice.finished) {
        const float left = std::sqrt(0.5f * (1.0f - voice.pan));
        const float right = std::sqrt(0.5f * (1.0f + voice.pan));
        for (size_t frame = 0; frame < frames; ++frame) {
            if (voice.cursor >= static_cast<double>(sourceFrames)) {
                if (!voice.loop) { voice.finished = true; break; }
                voice.cursor = std::fmod(voice.cursor, static_cast<double>(sourceFrames));
            }
            const double floored = std::floor(voice.cursor);
            const auto index = static_cast<size_t>(floored);
            for (uint16_t channel = 0; channel < channels; ++channel) {
                const float a = legacySample(clip, index, channel);
                const float b = (index + 1 < sourceFrames) ? legacySample(clip, index + 1, channel) : a;
                const float sample = a + (b - a) * static_cast<float>(voice.cursor - floored);
                const float sided = (channels >= 2) ? sample * (channel == 0 ? left : right) : sample;
                out[frame * channels + channel] += sided * voice.volume;
            }
            voice.cursor += voice.step;
        }
    }
    for (size_t i = 0; i < frames * channels; ++i) out[i] = (out[i] != out[i]) ? 0.0f : std::clamp(out[i], -1.0f, 1.0f);
}

} // namespace

static void testSilenceWithNoVoices() {
    AudioMixer mixer(48000, 2);
    std::vector<float> out(256 * 2, 12345.0f);
    mixer.Mix(out.data(), 256);

    // Overwritten, not added to: the backend hands the mixer whatever was in
    // the ring buffer last time round, and adding into it would replay the
    // previous period underneath the new one.
    CHECK_NEAR(peak(out), 0.0f);
}

static void testASingleVoiceReachesTheOutput() {
    AudioMixer mixer(48000, 2);
    const AudioClip clip = constantClip(1024, 0.5f);

    const auto voice = mixer.Add(clip, false, 1.0f, 1.0f);
    CHECK(voice != AudioMixer::kInvalidVoice);
    CHECK(mixer.IsPlaying(voice));

    std::vector<float> out(256 * 2, 0.0f);
    mixer.Mix(out.data(), 256);

    // Centre pan is constant-power, so a mono source at full volume arrives at
    // 1/sqrt(2) per side rather than at unity.
    CHECK_MSG(test::nearly(out[0], 0.5f * 0.70710678f, 0.01f),
              "left channel: got " + std::to_string(out[0]));
    CHECK_MSG(test::nearly(out[1], 0.5f * 0.70710678f, 0.01f),
              "right channel: got " + std::to_string(out[1]));
}

static void testVolumeScales() {
    AudioMixer mixer(48000, 2);
    const AudioClip clip = constantClip(1024, 1.0f);

    const auto voice = mixer.Add(clip, false, 0.25f, 1.0f);
    std::vector<float> out(64 * 2, 0.0f);
    mixer.Mix(out.data(), 64);
    const float quiet = peak(out);

    mixer.Remove(voice);
    mixer.Add(clip, false, 1.0f, 1.0f);
    mixer.Mix(out.data(), 64);
    const float loud = peak(out);

    CHECK_MSG(quiet < loud, "a quarter-volume voice must be quieter than a full one");
    CHECK_MSG(test::nearly(quiet / loud, 0.25f, 0.02f),
              "quarter volume must be a quarter as loud: got " +
                  std::to_string(quiet / loud));
}

static void testVoicesSumRatherThanReplace() {
    AudioMixer mixer(48000, 2);
    const AudioClip clip = constantClip(1024, 0.4f);

    mixer.Add(clip, false, 1.0f, 1.0f);
    std::vector<float> one(64 * 2, 0.0f);
    mixer.Mix(one.data(), 64);

    mixer.Add(clip, false, 1.0f, 1.0f);
    std::vector<float> two(64 * 2, 0.0f);
    mixer.Mix(two.data(), 64);

    CHECK_EQ(mixer.VoiceCount(), size_t{2});
    CHECK_MSG(peak(two) > peak(one) * 1.5f,
              "two voices must be louder than one - a mixer that overwrites "
              "instead of summing plays only the last sound added");
}

static void testOutputIsClampedNotWrapped() {
    AudioMixer mixer(48000, 2);
    const AudioClip clip = constantClip(1024, 1.0f);

    // Six voices at full scale is far past what the output can represent.
    for (int i = 0; i < 6; ++i) mixer.Add(clip, false, 1.0f, 1.0f);

    std::vector<float> out(64 * 2, 0.0f);
    mixer.Mix(out.data(), 64);

    for (const float v : out) {
        CHECK_MSG(v <= 1.0001f && v >= -1.0001f,
                  "overload must clamp; wrapping turns a loud moment into noise");
    }
    // And it must actually be loud, not silenced by an over-eager guard.
    CHECK(peak(out) > 0.9f);
}

static void testIntegerOutputDoesNotWrapAtFullScale() {
    AudioMixer mixer(48000, 2);
    const AudioClip clip = constantClip(256, 1.0f);
    for (int i = 0; i < 4; ++i) mixer.Add(clip, false, 1.0f, 1.0f);

    std::vector<int16_t> out(64 * 2, 0);
    mixer.MixInt16(out.data(), 64);

    for (const int16_t v : out) {
        // Scaling by 32768 rather than 32767 makes +1.0 land on -32768, which
        // is the loudest possible click on every frame of a sustained sound.
        CHECK_MSG(v > 0, "positive full scale must stay positive");
    }
}

static void testNonLoopingVoiceFinishes() {
    AudioMixer mixer(48000, 2);
    const AudioClip clip = constantClip(100, 0.5f);

    const auto voice = mixer.Add(clip, false, 1.0f, 1.0f);
    CHECK(mixer.IsPlaying(voice));

    std::vector<float> out(256 * 2, 0.0f);
    mixer.Mix(out.data(), 256);   // longer than the clip

    CHECK_MSG(!mixer.IsPlaying(voice),
              "a one-shot must report finished, or AudioSystem never reclaims it");
}

static void testLoopingVoiceDoesNotFinish() {
    AudioMixer mixer(48000, 2);
    const AudioClip clip = constantClip(100, 0.5f);

    const auto voice = mixer.Add(clip, true, 1.0f, 1.0f);
    std::vector<float> out(1024 * 2, 0.0f);
    mixer.Mix(out.data(), 1024);   // ten times round

    CHECK_MSG(mixer.IsPlaying(voice), "a looping voice must keep playing");
    // Still audible all the way to the end of the buffer, not just the first
    // pass: a loop that wraps to a stale cursor goes silent after one lap.
    CHECK(std::abs(out[2000]) > 0.1f);
}

static void testPitchChangesPlaybackRate() {
    // A ramp read at double speed reaches its end in half the frames.
    AudioMixer mixer(48000, 1);
    const AudioClip clip = rampClip(400);

    const auto fast = mixer.Add(clip, false, 1.0f, 2.0f);
    std::vector<float> out(100, 0.0f);
    mixer.Mix(out.data(), 100);
    const float fastValue = out[99];
    mixer.Remove(fast);

    mixer.Add(clip, false, 1.0f, 1.0f);
    mixer.Mix(out.data(), 100);
    const float normalValue = out[99];

    CHECK_MSG(fastValue > normalValue * 1.8f,
              "at double pitch the cursor must be twice as far through the clip");
}

static void testSampleRateConversion() {
    // A 24 kHz clip played into a 48 kHz device must last twice as long, not
    // play at double speed. Getting this backwards is the classic chipmunk bug.
    AudioMixer mixer(48000, 1);
    const AudioClip clip = constantClip(100, 0.5f, 1, 24000);

    const auto voice = mixer.Add(clip, false, 1.0f, 1.0f);
    std::vector<float> out(150, 0.0f);
    mixer.Mix(out.data(), 150);

    CHECK_MSG(std::abs(out[150 - 1]) > 0.1f,
              "100 frames at 24 kHz must fill 200 frames at 48 kHz");
    CHECK(mixer.IsPlaying(voice));
}

static void testPanMovesEnergyBetweenChannels() {
    AudioMixer mixer(48000, 2);
    const AudioClip clip = constantClip(1024, 0.8f);

    const auto voice = mixer.Add(clip, false, 1.0f, 1.0f);
    mixer.SetParameters(voice, 1.0f, 1.0f, -1.0f);   // hard left

    std::vector<float> out(64 * 2, 0.0f);
    mixer.Mix(out.data(), 64);

    CHECK_MSG(std::abs(out[0]) > 0.5f, "hard left must be loud on the left");
    CHECK_MSG(std::abs(out[1]) < 0.01f, "hard left must be silent on the right");

    mixer.SetParameters(voice, 1.0f, 1.0f, 1.0f);    // hard right

    // A change after a mixed block ramps (S10), so frame 0 is still the hard-left value and the right-hand assertions
    // wait for a settling block of kRampFrames frames.
    std::vector<float> settle(AudioMixer::kRampFrames * 2, 0.0f);
    mixer.Mix(settle.data(), AudioMixer::kRampFrames);
    CHECK_MSG(std::abs(settle[0]) > 0.5f && std::abs(settle[1]) < 0.01f,
              "frame 0 after a pan change is still the old value: the change is a ramp, not a step");

    mixer.Mix(out.data(), 64);
    CHECK_MSG(std::abs(out[0]) < 0.01f, "hard right must be silent on the left");
    CHECK_MSG(std::abs(out[1]) > 0.5f, "hard right must be loud on the right");
}

static void testMonoClipFeedsBothChannels() {
    AudioMixer mixer(48000, 2);
    const AudioClip clip = constantClip(512, 0.6f, 1);
    mixer.Add(clip, false, 1.0f, 1.0f);

    std::vector<float> out(32 * 2, 0.0f);
    mixer.Mix(out.data(), 32);

    CHECK_MSG(std::abs(out[0]) > 0.1f && std::abs(out[1]) > 0.1f,
              "a mono source must be heard on both speakers, not only the left");
}

static void testEightBitClipsAreUnsigned() {
    // 8-bit WAV stores silence as 128, not 0. Treating it as signed makes every
    // quiet passage a square wave at half scale.
    AudioClip clip;
    clip.channels = 1;
    clip.sampleRate = 48000;
    clip.bitsPerSample = 8;
    clip.pcm.assign(256, uint8_t{128});   // 256 frames of silence

    AudioMixer mixer(48000, 1);
    mixer.Add(clip, false, 1.0f, 1.0f);

    std::vector<float> out(64, 0.0f);
    mixer.Mix(out.data(), 64);
    CHECK_MSG(peak(out) < 0.01f, "8-bit 128 is silence, not half scale");
}

static void testEmptyClipIsRejected() {
    AudioMixer mixer(48000, 2);
    AudioClip empty;
    CHECK(mixer.Add(empty, false, 1.0f, 1.0f) == AudioMixer::kInvalidVoice);
    CHECK_EQ(mixer.VoiceCount(), size_t{0});
}

static void testANonNumberSampleDoesNotReachTheOutput() {
    // A float WAV can hold anything. std::clamp passes NaN straight through
    // (both comparisons are false), so a single NaN sample came out of Mix as NaN
    // and into lround() in MixInt16, which is a domain error, and into every
    // later sum. It is silence, not a click and not a poisoned mix.
    AudioClip clip;
    clip.channels = 1;
    clip.sampleRate = 48000;
    clip.bitsPerSample = 32;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float samples[] = {nan, 0.5f, inf, -0.25f, nan, -inf};
    clip.pcm.resize(sizeof(samples));
    std::memcpy(clip.pcm.data(), samples, sizeof(samples));

    AudioMixer mixer(48000, 1);
    CHECK(mixer.Add(clip, false, 1.0f, 1.0f) != AudioMixer::kInvalidVoice);

    std::vector<float> out(6, 123.0f);
    mixer.Mix(out.data(), 6);
    for (const float v : out) CHECK_MSG(std::isfinite(v) && v >= -1.0f && v <= 1.0f,
                                       "every output sample is a real number inside [-1, 1]");

    // And through the integer path the device reads.
    AudioMixer mixer16(48000, 1);
    mixer16.Add(clip, false, 1.0f, 1.0f);
    std::vector<int16_t> pcm(6, 12345);
    mixer16.MixInt16(pcm.data(), 6);
    CHECK_MSG(pcm[0] == 0, "a NaN sample is silent in the integer output too");
}

static void testANonNumberParameterDoesNotPoisonTheVoice() {
    // A game computes a voice's volume from a distance and its pitch from a
    // speed, and either is NaN on the frame something upstream divided by zero.
    // std::clamp(NaN, lo, hi) is NaN, so a NaN volume made the bus NaN - which
    // the output clamp turns into silence for EVERY voice - and a NaN pitch
    // made the cursor NaN, which never reaches the end of the clip (the voice
    // leaks) and is cast to size_t on every sample, which is undefined. A
    // number that is not one is replaced: silence for a volume, the authored
    // rate for a pitch, the centre for a pan.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const AudioClip clip = constantClip(50, 0.5f);

    // A NaN volume is that voice silent, and nobody else.
    {
        AudioMixer mixer(48000, 1);
        CHECK(mixer.Add(clip, false, nan, 1.0f) != AudioMixer::kInvalidVoice);
        mixer.Add(clip, false, 1.0f, 1.0f);
        std::vector<float> out(50, 0.0f);
        mixer.Mix(out.data(), 50);
        CHECK_MSG(std::isfinite(out[0]) && test::nearly(out[0], 0.5f, 1e-3f),
                  "the healthy voice is heard at its own volume");
    }

    // A NaN pitch plays at the authored rate, and finishes.
    {
        AudioMixer mixer(48000, 1);
        const auto voice = mixer.Add(clip, false, 1.0f, nan);
        CHECK(voice != AudioMixer::kInvalidVoice);
        std::vector<float> out(100, 0.0f);
        mixer.Mix(out.data(), 100);
        bool allFinite = true;
        for (const float v : out) allFinite = allFinite && std::isfinite(v);
        CHECK(allFinite);
        CHECK_MSG(!mixer.IsPlaying(voice), "fifty frames at the authored rate are over after a hundred");
    }

    // SetParameters, the volume: a second healthy voice is still heard at its own
    // level. Before the fix a NaN volume made the bus NaN, which the output clamp
    // turns into silence for BOTH voices - the finite-and-still-playing checks this
    // block used to make held either way, since that clamp pre-dates the fix.
    {
        AudioMixer mixer(48000, 1);
        const auto broken = mixer.Add(clip, true, 1.0f, 1.0f);
        mixer.Add(clip, true, 1.0f, 1.0f);
        mixer.SetParameters(broken, nan, 1.0f, 0.0f);
        std::vector<float> out(30, 0.0f);
        mixer.Mix(out.data(), 30);
        CHECK_MSG(test::nearly(out[0], 0.5f, 1e-3f),
                  "the other voice is heard at its own volume, and the broken one adds nothing");
    }

    // SetParameters, the pan: NaN is the CENTRE, which constant-power panning
    // gives both sides 1/sqrt(2) of - not hard left, not hard right.
    {
        AudioMixer mixer(48000, 2);
        const auto voice = mixer.Add(clip, true, 1.0f, 1.0f);
        mixer.SetParameters(voice, 1.0f, 1.0f, nan);
        std::vector<float> out(40, 0.0f);
        mixer.Mix(out.data(), 20);
        const float centre = 0.5f * 0.70710678f;
        CHECK_MSG(test::nearly(out[0], centre, 1e-3f) && test::nearly(out[1], centre, 1e-3f),
                  "a NaN pan plays from the centre: both channels at 1/sqrt(2)");
    }

    // And an INFINITY is not a NaN: the clamp handles it, and a volume of
    // 1 / distance with the listener on the source is +inf and is meant to be
    // heard. Only the NaN is replaced.
    {
        const float inf = std::numeric_limits<float>::infinity();
        AudioMixer mixer(48000, 1);
        CHECK(mixer.Add(clip, false, inf, 1.0f) != AudioMixer::kInvalidVoice);
        std::vector<float> out(10, 0.0f);
        mixer.Mix(out.data(), 10);
        CHECK_MSG(test::nearly(out[0], 0.5f, 1e-3f), "an infinite volume is full volume, as it always was");

        // +inf pitch is the fastest the mixer allows (twice the authored rate), so
        // fifty frames of clip are over inside thirty; the NaN fallback of the
        // authored rate would still be playing.
        AudioMixer fast(48000, 1);
        const auto voice = fast.Add(clip, false, 1.0f, inf);
        std::vector<float> more(30, 0.0f);
        fast.Mix(more.data(), 30);
        CHECK_MSG(!fast.IsPlaying(voice), "an infinite pitch is the clamp's maximum, not the authored rate");
    }
}

// ---- S10: the voice core ----------------------------------------------------------------------------------

static void testNumberOrReplacesOnlyANaN() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    CHECK(numberOr(nan, 0.25f) == 0.25f);
    CHECK(numberOr(-nan, 0.25f) == 0.25f);
    CHECK_MSG(numberOr(inf, 0.25f) == inf && numberOr(-inf, 0.25f) == -inf, "an infinity is a number: the clamp handles it");
    CHECK(numberOr(3.5f, 0.25f) == 3.5f);
    CHECK(numberOr(0.0f, 0.25f) == 0.0f);
}

static void testANonLoopingVoiceIsFinishedInTheBlockThatRendersItsLastFrame() {
    constexpr size_t N = 100;
    const AudioClip clip = sawClip16(N);

    // One frame short is still playing; the very next frame ends it.
    {
        AudioMixer mixer(48000, 2);
        const auto voice = mixer.Add(clip, false, 1.0f, 1.0f);
        std::vector<float> out(N * 2, 0.0f);
        mixer.Mix(out.data(), N - 1);
        CHECK_MSG(mixer.IsPlaying(voice), "N-1 frames of an N-frame clip: its last frame is not rendered yet");
        mixer.Mix(out.data(), 1);
        CHECK_MSG(!mixer.IsPlaying(voice), "the block that renders the last frame finishes the voice");
    }

    // Exactly N from a fresh mixer in ONE block: finished, and the samples are what the old mixer rendered.
    {
        AudioMixer mixer(48000, 2);
        const auto voice = mixer.Add(clip, false, 0.5f, 1.0f);
        std::vector<float> out(N * 2, 99.0f);
        mixer.Mix(out.data(), N);
        CHECK_MSG(!mixer.IsPlaying(voice), "N frames pumped: an N-frame one-shot at step 1.0 is over, not one block later");

        LegacyVoice old = legacyVoice(clip, 48000, 2, false, 0.5f, 1.0f, 0.0f);
        std::vector<float> expected(N * 2, 0.0f);
        legacyMix(old, expected.data(), N);
        CHECK_MSG(sameBits(out, expected), "the samples are the old mixer's, bit for bit; only the flag moved");
        // A few of them as literals, printed by the old mixer's own code before it was changed (hex floats are exact).
        CHECK(out[0] == -0x1.4b74dp-2f);
        CHECK(out[1] == -0x1.4b74dp-2f);
        CHECK(out[2 * 50] == 0x1.19bce4p-2f);
        CHECK(out[2 * 99 + 1] == 0x1.b6d92p-3f);
    }

    // At pitch 2 the cursor moves two frames at a time: N/2 frames.
    {
        AudioMixer mixer(48000, 2);
        const auto voice = mixer.Add(clip, false, 1.0f, 2.0f);
        std::vector<float> out(N * 2, 0.0f);
        mixer.Mix(out.data(), N / 2 - 1);
        CHECK(mixer.IsPlaying(voice));
        mixer.Mix(out.data(), 1);
        CHECK_MSG(!mixer.IsPlaying(voice), "at pitch 2 it is over after N/2 frames");
    }

    // A clip at half the output's rate lasts twice as long.
    {
        AudioMixer mixer(48000, 2);
        const AudioClip half = sawClip16(N, 1, 24000);
        const auto voice = mixer.Add(half, false, 1.0f, 1.0f);
        std::vector<float> out(2 * N * 2, 0.0f);
        mixer.Mix(out.data(), 2 * N - 1);
        CHECK(mixer.IsPlaying(voice));
        mixer.Mix(out.data(), 1);
        CHECK(!mixer.IsPlaying(voice));
    }

    // A loop is never finished, and a voice that is not in the mixer is not playing.
    {
        AudioMixer mixer(48000, 2);
        const auto voice = mixer.Add(clip, true, 1.0f, 1.0f);
        std::vector<float> out(3 * N * 2, 0.0f);
        mixer.Mix(out.data(), 3 * N);
        CHECK(mixer.IsPlaying(voice));
        CHECK(!mixer.IsPlaying(AudioMixer::kInvalidVoice));
        CHECK(!mixer.IsPlaying(voice + 1000));
    }
}

static void testParameterChangesRampWithoutAStep() {
    const int16_t level = 24000;
    const float s = levelOf(level);
    const AudioClip clip = levelClip(level, 8192);

    // (a) A voice that has not been mixed takes its parameters at once: nothing to be continuous with.
    {
        AudioMixer mixer(48000, 2);
        const auto voice = mixer.Add(clip, false, 1.0f, 1.0f);
        mixer.SetParameters(voice, 0.5f, 1.0f, -1.0f);
        std::vector<float> out(64 * 2, 0.0f);
        mixer.Mix(out.data(), 64);
        CHECK_MSG(out[0] == (s * leftSide(-1.0f)) * 0.5f && out[1] == 0.0f, "a first block is the new parameters from frame 0");
        CHECK(out[2 * 63] == out[0]);

        // Mix(0) renders nothing, so it does not count as mixed either.
        AudioMixer idle(48000, 2);
        const auto v2 = idle.Add(clip, false, 1.0f, 1.0f);
        idle.Mix(out.data(), 0);
        idle.SetParameters(v2, 0.25f, 1.0f, 0.0f);
        idle.Mix(out.data(), 8);
        CHECK(out[0] == (s * leftSide(0.0f)) * 0.25f);
    }

    // (b) After one mixed block a change keeps the old value at frame 0, moves in a straight line, reaches the new
    // value at frame 128, and nowhere steps by more than the slope allows.
    {
        AudioMixer mixer(48000, 2);
        const auto voice = mixer.Add(clip, false, 1.0f, 1.0f);
        std::vector<float> warm(32 * 2, 0.0f);
        mixer.Mix(warm.data(), 32);
        mixer.SetParameters(voice, 0.25f, 1.0f, 1.0f);   // quieter and hard right

        constexpr size_t total = 300;
        std::vector<float> out(total * 2, 0.0f);
        mixer.Mix(out.data(), total);

        const float l0 = leftSide(0.0f), l1 = leftSide(1.0f), r0 = rightSide(0.0f), r1 = rightSide(1.0f);
        CHECK_MSG(out[0] == (s * l0) * 1.0f && out[1] == (s * r0) * 1.0f, "frame 0 is still the old value");

        bool onTheLine = true;
        float steepest = 0.0f;
        for (uint32_t f = 0; f < total; ++f) {
            const float expectLeft = ((s * rampValue(l0, l1, f)) * rampValue(1.0f, 0.25f, f));
            const float expectRight = ((s * rampValue(r0, r1, f)) * rampValue(1.0f, 0.25f, f));
            onTheLine = onTheLine && std::abs(out[2 * f] - expectLeft) < 2e-6f && std::abs(out[2 * f + 1] - expectRight) < 2e-6f;
            if (f > 0) {
                steepest = std::max(steepest, std::abs(out[2 * f] - out[2 * (f - 1)]));
                steepest = std::max(steepest, std::abs(out[2 * f + 1] - out[2 * (f - 1) + 1]));
            }
        }
        CHECK_MSG(onTheLine, "volume and both sides are on their straight lines, frame by frame");
        // The old mixer stepped by about 0.5 here. A product of two straight lines changes per frame by at most
        // (|change of side| * the largest volume + the largest side * |change of volume|) / 128, times the level.
        const float slope = s * (std::max(std::abs(l1 - l0), std::abs(r1 - r0)) * 1.0f + 1.0f * 0.75f) / 128.0f;
        CHECK_MSG(steepest <= slope * 1.001f, "no step larger than the ramp's slope: " + std::to_string(steepest) + " against " + std::to_string(slope));
        CHECK_MSG(steepest > slope * 0.5f, "and the ramp really moves");

        // At frame 128 it is the new value EXACTLY: the same bits as a voice that had it from the start.
        AudioMixer fresh(48000, 2);
        const auto direct = fresh.Add(clip, false, 1.0f, 1.0f);
        fresh.SetParameters(direct, 0.25f, 1.0f, 1.0f);
        std::vector<float> want(2, 0.0f);
        fresh.Mix(want.data(), 1);
        CHECK_MSG(out[2 * 128] == want[0] && out[2 * 128 + 1] == want[1], "frame 128 is the new value, bit for bit");
        CHECK(out[2 * 127] != want[0] || out[2 * 127 + 1] != want[1]);
        CHECK(out[2 * 299] == want[0] && out[2 * 299 + 1] == want[1]);
    }

    // (c) The ramp is counted in OUTPUT FRAMES: 512 frames as one block and as seven odd ones are the same bits,
    // with a voice ramp, a group ramp and the Master's all running.
    {
        const auto scenario = [&](const std::vector<size_t>& blocks) {
            AudioMixer mixer(48000, 2);
            const AudioClip a = sawClip16(700, 2, 44100);
            const AudioClip b = sawClip16(333, 1, 48000);
            const auto va = mixer.Add(a, true, 0.8f, 1.37f);
            const auto vb = mixer.Add(b, false, 0.6f, 1.0f);
            AudioPlayParams music;
            music.group = AudioGroups::Music;
            music.volume = 0.9f;
            mixer.Add(b, music);
            std::vector<float> warm(37 * 2, 0.0f);
            mixer.Mix(warm.data(), 37);
            mixer.SetParameters(va, 0.2f, 0.8f, 0.9f);
            mixer.SetParameters(vb, 1.0f, 1.0f, -0.7f);
            mixer.SetGroupGain(AudioGroups::Music, 0.3f);
            mixer.SetGroupGain(AudioGroups::Master, 0.8f);
            return render(mixer, 512, blocks);
        };
        const std::vector<float> one = scenario({512});
        const std::vector<float> odd = scenario({1, 127, 3, 100, 129, 2, 150});
        CHECK_MSG(sameBits(one, odd), "512 frames as one block and as seven odd blocks are bit-identical");
        const std::vector<float> ones = scenario({1});
        CHECK_MSG(sameBits(one, ones), "and one frame at a time");
    }

    // (d) A retarget in the middle of a ramp restarts from the value the ramp has reached, and pitch is not ramped.
    {
        AudioMixer mixer(48000, 1);
        const auto voice = mixer.Add(clip, false, 1.0f, 1.0f);
        std::vector<float> out(256, 0.0f);
        mixer.Mix(out.data(), 8);
        mixer.SetParameters(voice, 0.0f, 1.0f, 0.0f);
        mixer.Mix(out.data(), 64);                       // half way down: the value is 0.5
        CHECK(out[0] == s * rampValue(1.0f, 0.0f, 0));
        mixer.SetParameters(voice, 1.0f, 1.0f, 0.0f);    // and back up, from there
        mixer.Mix(out.data(), 130);
        CHECK_MSG(out[0] == s * 0.5f, "the retarget starts at the value reached (0.5), not at the old target or the old start");
        CHECK(out[128] == s * 1.0f);

        const double before = mixer.PositionOf(voice);
        mixer.SetParameters(voice, 1.0f, 2.0f, 0.0f);
        mixer.Mix(out.data(), 10);
        CHECK_MSG(mixer.PositionOf(voice) == before + 20.0, "pitch applies at once: ten frames at twice the rate move twenty");
    }
}

static void testAVirtualVoiceKeepsTheCursorOfAnAudibleTwin() {
    // A voice at gain 0 is not sampled, but it must be where an audible one is, to the bit, whatever the loop wraps and
    // the rate conversion do to the cursor: a step of 0.5 * 1.37 is not a number that survives being multiplied.
    const std::vector<size_t> blocks = {1, 17, 128, 3, 250, 41, 999, 64, 5};
    for (const bool loop : {true, false}) {
        for (const float pitch : {1.0f, 1.37f, 0.61f, 2.0f}) {
            AudioMixer mixer(44100, 2);
            const AudioClip clip = sawClip16(300, 1, 22050);
            const auto audible = mixer.Add(clip, loop, 0.5f, pitch);
            const auto silent = mixer.Add(clip, loop, 0.0f, pitch);

            bool same = true;
            bool wrapped = false;
            double last = 0.0;
            for (size_t b = 0; b < 30; ++b) {
                std::vector<float> out(blocks[b % blocks.size()] * 2, 0.0f);
                mixer.Mix(out.data(), blocks[b % blocks.size()]);
                const double pa = mixer.PositionOf(audible);
                const double ps = mixer.PositionOf(silent);
                same = same && pa > 0.0 && pa == ps && mixer.IsPlaying(audible) == mixer.IsPlaying(silent);
                wrapped = wrapped || pa < last;
                last = pa;
            }
            CHECK_MSG(same, std::string("a virtual twin is at the audible one's position, bit for bit (") + (loop ? "loop" : "one-shot") +
                                ", pitch " + std::to_string(pitch) + ")");
            if (loop) CHECK_MSG(wrapped, "the run crossed a loop wrap");
            else CHECK_MSG(!mixer.IsPlaying(audible) && !mixer.IsPlaying(silent), "and a virtual one-shot finishes in the same block");
        }
    }

    // It contributes nothing: alone it renders exact zeros, and a NaN in its clip does not reach the output.
    {
        AudioMixer mixer(48000, 2);
        const AudioClip loud = levelClip(30000, 400);   // a clip outlives its voice: never a temporary
        const auto silent = mixer.Add(loud, true, 0.0f, 1.0f);
        std::vector<float> out(100 * 2, 7.0f);
        mixer.Mix(out.data(), 100);
        bool zeros = true;
        for (const float v : out) zeros = zeros && v == 0.0f;
        CHECK(zeros);
        CHECK(mixer.IsPlaying(silent));
        CHECK(mixer.PositionOf(silent) == 100.0);
    }

    // A group at gain 0 makes its voices virtual too, and an unknown id has no position.
    {
        AudioMixer mixer(48000, 2);
        const AudioClip clip = sawClip16(300);
        AudioPlayParams music;
        music.loop = true;
        music.group = AudioGroups::Music;
        const auto muted = mixer.Add(clip, music);
        AudioPlayParams sfx = music;
        sfx.group = AudioGroups::Sfx;
        const auto heard = mixer.Add(clip, sfx);
        mixer.SetGroupGain(AudioGroups::Music, 0.0f);
        std::vector<float> out(700 * 2, 0.0f);
        mixer.Mix(out.data(), 700);
        CHECK(mixer.PositionOf(muted) == mixer.PositionOf(heard));
        CHECK(mixer.PositionOf(AudioMixer::kInvalidVoice) == -1.0);
        CHECK(mixer.PositionOf(muted + 1000) == -1.0);
    }
}

static void testGroupGainScalesItsVoicesOnlyAndDefaultsToUnity() {
    const int16_t level = 16000;
    const AudioClip clip = levelClip(level, 4096);
    const auto addIn = [&](AudioMixer& mixer, uint8_t group, float volume = 1.0f) {
        AudioPlayParams params;
        params.group = group;
        params.volume = volume;
        params.loop = true;
        return mixer.Add(clip, params);
    };
    // One voice alone at unity, per group, for the reference values.
    const auto alone = [&](uint8_t group) {
        AudioMixer mixer(48000, 2);
        addIn(mixer, group);
        std::vector<float> out(4, 0.0f);
        mixer.Mix(out.data(), 2);
        return out[0];
    };
    const float unity = alone(AudioGroups::Sfx);
    CHECK(unity > 0.1f);

    {
        AudioMixer mixer(48000, 2);
        for (uint8_t g = 0; g < AudioGroups::kSlots; ++g) CHECK_MSG(mixer.GroupGain(g) == 1.0f, "every gain starts at 1.0");
        CHECK(mixer.GroupGain(AudioGroups::kSlots) == 0.0f);
    }

    // Music at a half scales the music voice and nobody else (set before anything is rendered, so it applies at once).
    {
        AudioMixer mixer(48000, 2);
        addIn(mixer, AudioGroups::Music);
        addIn(mixer, AudioGroups::Sfx);
        mixer.SetGroupGain(AudioGroups::Music, 0.5f);
        CHECK(mixer.GroupGain(AudioGroups::Music) == 0.5f && mixer.GroupGain(AudioGroups::Sfx) == 1.0f);
        std::vector<float> out(8, 0.0f);
        mixer.Mix(out.data(), 4);
        CHECK_MSG(out[0] == unity * 0.5f + unity, "a half of music plus a whole of sfx");
    }

    // Master scales every voice, and a voice IN the Master group is scaled once, not squared.
    {
        AudioMixer mixer(48000, 2);
        addIn(mixer, AudioGroups::Music);
        addIn(mixer, AudioGroups::Sfx);
        mixer.SetGroupGain(AudioGroups::Master, 0.5f);
        std::vector<float> out(8, 0.0f);
        mixer.Mix(out.data(), 4);
        CHECK(out[0] == (unity * 0.5f) + (unity * 0.5f));

        AudioMixer inMaster(48000, 2);
        addIn(inMaster, AudioGroups::Master);
        inMaster.SetGroupGain(AudioGroups::Master, 0.5f);
        inMaster.Mix(out.data(), 4);
        CHECK_MSG(out[0] == unity * 0.5f, "a voice in the Master group is heard at Master once, not Master squared");
    }

    // Master and the group multiply.
    {
        AudioMixer mixer(48000, 2);
        addIn(mixer, AudioGroups::Ui);
        mixer.SetGroupGain(AudioGroups::Ui, 0.5f);
        mixer.SetGroupGain(AudioGroups::Master, 0.25f);
        std::vector<float> out(4, 0.0f);
        mixer.Mix(out.data(), 2);
        CHECK(out[0] == (unity * 1.0f) * (0.5f * 0.25f));
    }

    // A gain is a linear number in [0, 1]; a NaN and a group that is not a slot change nothing.
    {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        AudioMixer mixer(48000, 2);
        mixer.SetGroupGain(AudioGroups::Voice, 0.4f);
        mixer.SetGroupGain(AudioGroups::Voice, nan);
        CHECK_MSG(mixer.GroupGain(AudioGroups::Voice) == 0.4f, "a NaN gain is ignored");
        mixer.SetGroupGain(AudioGroups::Voice, 7.0f);
        CHECK(mixer.GroupGain(AudioGroups::Voice) == 1.0f);
        mixer.SetGroupGain(AudioGroups::Voice, -3.0f);
        CHECK(mixer.GroupGain(AudioGroups::Voice) == 0.0f);
        mixer.SetGroupGain(AudioGroups::Voice, inf);
        CHECK(mixer.GroupGain(AudioGroups::Voice) == 1.0f);
        mixer.SetGroupGain(AudioGroups::kSlots, 0.1f);
        mixer.SetGroupGain(200, 0.1f);
        CHECK(mixer.GroupGain(AudioGroups::kSlots) == 0.0f && mixer.GroupGain(200) == 0.0f);
    }

    // A voice that names a group that is not one is an Sfx voice.
    {
        AudioMixer mixer(48000, 2);
        addIn(mixer, 200);
        mixer.SetGroupGain(AudioGroups::Sfx, 0.5f);
        std::vector<float> out(4, 0.0f);
        mixer.Mix(out.data(), 2);
        CHECK(out[0] == unity * 0.5f);
    }

    // After a block has been rendered a group's change ramps over 128 frames, like a voice's.
    {
        AudioMixer mixer(48000, 2);
        addIn(mixer, AudioGroups::Music);
        std::vector<float> warm(16, 0.0f);
        mixer.Mix(warm.data(), 8);
        mixer.SetGroupGain(AudioGroups::Music, 0.0f);
        std::vector<float> out(200 * 2, 0.0f);
        mixer.Mix(out.data(), 200);
        CHECK_MSG(out[0] == unity, "frame 0 of a group change is the old gain");
        CHECK(out[2 * 64] == unity * 0.5f);
        CHECK_MSG(out[2 * 128] == 0.0f && out[2 * 199] == 0.0f, "and 128 frames on it is silent");
    }

    // With every gain at 1 a voice is exactly what it is without groups: (sample * side) * volume.
    {
        AudioMixer mixer(48000, 2);
        const auto voice = addIn(mixer, AudioGroups::Ambient, 0.7f);
        mixer.SetParameters(voice, 0.7f, 1.0f, 0.3f);
        std::vector<float> out(4, 0.0f);
        mixer.Mix(out.data(), 2);
        CHECK(out[0] == (levelOf(level) * leftSide(0.3f)) * 0.7f);
        CHECK(out[1] == (levelOf(level) * rightSide(0.3f)) * 0.7f);
    }
}

static void testTheSumIsInVoiceIdOrder() {
    // Float addition is not associative, and these three levels are chosen so that the order they are summed in
    // changes the last bit. Ids only increase, so the mixer's list is in id order whatever was added and removed.
    const int16_t levels[3] = {16384, 7, 16384};
    const float volumes[3] = {0.123f, 0.3f, 0.05f};
    const float side = std::sqrt(0.5f * (1.0f - 0.0f));
    const auto sumIn = [&](int a, int b, int c) {
        float sum = 0.0f;
        for (const int i : {a, b, c}) sum += ((levelOf(levels[i]) * side) * volumes[i]) * 1.0f;
        return sum;
    };
    const float inOrder = sumIn(0, 1, 2);
    const float rotated = sumIn(2, 0, 1);
    CHECK_MSG(inOrder != rotated, "the levels are chosen so that the order is visible in the result");

    const auto frameOne = [&](AudioMixer& mixer) {
        std::vector<float> out(4, 0.0f);
        mixer.Mix(out.data(), 2);
        return out[0];
    };
    const auto clips = std::vector<AudioClip>{levelClip(levels[0], 64), levelClip(levels[1], 64), levelClip(levels[2], 64)};

    {   // 0, 1, 2 added in turn
        AudioMixer mixer(48000, 2);
        for (int i = 0; i < 3; ++i) mixer.Add(clips[i], true, volumes[i], 1.0f);
        CHECK(frameOne(mixer) == inOrder);
    }
    {   // the same three with other voices coming and going among them
        AudioMixer mixer(48000, 2);
        const AudioClip other = levelClip(900, 64);
        const auto stray = mixer.Add(other, true, 1.0f, 1.0f);
        mixer.Add(clips[0], true, volumes[0], 1.0f);
        const auto stray2 = mixer.Add(other, true, 0.5f, 1.0f);
        mixer.Remove(stray);
        mixer.Add(clips[1], true, volumes[1], 1.0f);
        mixer.Remove(stray2);
        const auto stray3 = mixer.Add(other, true, 0.5f, 1.0f);
        mixer.Add(clips[2], true, volumes[2], 1.0f);
        mixer.Remove(stray3);
        CHECK_MSG(mixer.VoiceCount() == 3, "three voices left");
        CHECK_MSG(frameOne(mixer) == inOrder, "the same set in the same id order sums to the same bits");
    }
    {   // added in another order: the id order is the order they were added in
        AudioMixer mixer(48000, 2);
        for (const int i : {2, 0, 1}) mixer.Add(clips[i], true, volumes[i], 1.0f);
        CHECK(frameOne(mixer) == rotated);
    }
}

static void testAFreshSingleVoiceIsBitIdenticalToTheOldMixer() {
    // The claim the whole card rests on: with nothing ramping and every gain 1.0 a single voice is the old mixer, in
    // every channel layout, rate, pitch, pan and loop, over blocks of every awkward size.
    struct Case { uint16_t clipChannels; uint32_t clipRate; uint32_t outRate; uint16_t outChannels; bool loop; float volume; float pitch; float pan; };
    const Case cases[] = {
        {1, 48000, 48000, 2, false, 1.0f, 1.0f, 0.0f},
        {1, 48000, 48000, 2, true, 0.8f, 1.0f, -0.4f},
        {2, 48000, 48000, 2, false, 0.55f, 1.0f, 0.9f},
        {2, 44100, 48000, 2, true, 1.0f, 1.37f, 0.0f},
        {1, 22050, 48000, 2, false, 0.3f, 0.61f, 1.0f},
        {1, 8000, 48000, 2, true, 0.9f, 2.0f, -1.0f},
        {2, 48000, 44100, 1, true, 0.7f, 0.5f, 0.3f},
        {1, 48000, 48000, 1, false, 1.0f, 1.0f, 0.0f},
    };
    const std::vector<size_t> blocks = {1, 63, 128, 7, 300, 501, 2, 94};
    int index = 0;
    for (const Case& c : cases) {
        const AudioClip clip = sawClip16(400, c.clipChannels, c.clipRate);
        AudioMixer mixer(c.outRate, c.outChannels);
        const auto voice = mixer.Add(clip, c.loop, c.volume, c.pitch);
        mixer.SetParameters(voice, c.volume, c.pitch, c.pan);   // before the first block: applies at once

        LegacyVoice old = legacyVoice(clip, c.outRate, c.outChannels, c.loop, c.volume, c.pitch, c.pan);
        constexpr size_t total = 1700;
        const std::vector<float> got = render(mixer, total, blocks, c.outChannels);
        std::vector<float> want(total * c.outChannels, 0.0f);
        {
            size_t done = 0;
            for (size_t b = 0; done < total; ++b) {
                const size_t n = std::min(blocks[b % blocks.size()], total - done);
                legacyMix(old, want.data() + done * c.outChannels, n);
                done += n;
            }
        }
        CHECK_MSG(sameBits(got, want), "case " + std::to_string(index) + ": a single voice renders what the old mixer rendered, bit for bit");
        ++index;
    }
}

static void testMixerSurvivesConcurrentParameterChanges() {
    // The audio thread mixes in a loop while the game thread adds, removes, ramps and re-groups for 200 ms. Run under
    // `tools/check.sh tsan` this is the check that the mutex covers every path; everywhere else it checks that nothing
    // comes out that is not a number inside [-1, 1] and that nothing deadlocks.
    AudioMixer mixer(48000, 2);
    const AudioClip clips[2] = {sawClip16(900, 2, 44100), sawClip16(512, 1, 48000)};
    std::atomic<bool> stop{false};
    std::atomic<bool> bad{false};
    std::atomic<uint64_t> blocksMixed{0};

    std::thread audio([&] {
        std::vector<float> out(257 * 2, 0.0f);
        while (!stop.load()) {
            mixer.Mix(out.data(), 257);
            for (const float v : out) {
                if (!std::isfinite(v) || v < -1.0f || v > 1.0f) bad.store(true);
            }
            blocksMixed.fetch_add(1);
        }
    });

    const float nan = std::numeric_limits<float>::quiet_NaN();
    std::vector<AudioMixer::VoiceId> live;
    uint32_t seed = 12345u;
    const auto next = [&seed] { seed = seed * 1664525u + 1013904223u; return (seed >> 8) & 0xFFFFu; };
    const auto unit = [&] { return static_cast<float>(next()) / 65535.0f; };
    uint64_t operations = 0;
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
    while (std::chrono::steady_clock::now() < end) {
        for (int i = 0; i < 20; ++i) {
            switch (next() % 7) {
            case 0: case 1: {
                AudioPlayParams params;
                params.loop = (next() & 1u) != 0;
                params.volume = unit();
                params.pitch = 0.5f + 1.5f * unit();
                params.pan = unit() * 2.0f - 1.0f;
                params.group = static_cast<uint8_t>(next() % 8u);
                const auto id = mixer.Add(clips[next() & 1u], params);
                if (id != AudioMixer::kInvalidVoice) live.push_back(id);
                break;
            }
            case 2:
                if (!live.empty()) mixer.SetParameters(live[next() % live.size()], (next() % 9 == 0) ? nan : unit(), 0.5f + 1.5f * unit(), unit() * 2.0f - 1.0f);
                break;
            case 3:
                mixer.SetGroupGain(static_cast<uint8_t>(next() % 8u), unit());
                break;
            case 4:
                if (!live.empty()) {
                    const size_t at = next() % live.size();
                    mixer.Remove(live[at]);
                    live.erase(live.begin() + static_cast<std::ptrdiff_t>(at));
                }
                break;
            case 5:
                if (!live.empty()) { (void)mixer.IsPlaying(live[next() % live.size()]); (void)mixer.PositionOf(live[next() % live.size()]); }
                break;
            default:
                (void)mixer.VoiceCount();
                (void)mixer.GroupGain(static_cast<uint8_t>(next() % 8u));
                break;
            }
            ++operations;
        }
        std::this_thread::yield();
    }
    stop.store(true);
    audio.join();

    CHECK_MSG(!bad.load(), "every sample that came out was a number inside [-1, 1]");
    CHECK_MSG(blocksMixed.load() > 0 && operations > 0, "both threads ran");
}

static void runTests() {
    testSilenceWithNoVoices();
    testASingleVoiceReachesTheOutput();
    testVolumeScales();
    testVoicesSumRatherThanReplace();
    testOutputIsClampedNotWrapped();
    testIntegerOutputDoesNotWrapAtFullScale();
    testNonLoopingVoiceFinishes();
    testLoopingVoiceDoesNotFinish();
    testPitchChangesPlaybackRate();
    testSampleRateConversion();
    testPanMovesEnergyBetweenChannels();
    testMonoClipFeedsBothChannels();
    testEightBitClipsAreUnsigned();
    testEmptyClipIsRejected();
    testANonNumberSampleDoesNotReachTheOutput();
    testANonNumberParameterDoesNotPoisonTheVoice();
    testNumberOrReplacesOnlyANaN();
    testANonLoopingVoiceIsFinishedInTheBlockThatRendersItsLastFrame();
    testParameterChangesRampWithoutAStep();
    testAVirtualVoiceKeepsTheCursorOfAnAudibleTwin();
    testGroupGainScalesItsVoicesOnlyAndDefaultsToUnity();
    testTheSumIsInVoiceIdOrder();
    testAFreshSingleVoiceIsBitIdenticalToTheOldMixer();
    testMixerSurvivesConcurrentParameterChanges();
}

// 190 as it was, plus the 108 checks S10's voice core added (the executable prints 407).
TEST_MAIN("test_mixer", 298)

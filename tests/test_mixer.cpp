// Regression tests for the software mixer.
//
// The mixer is where every voice lives, on every platform (S10): XAudio2, ALSA,
// AAudio and CoreAudio hand you one stream and expect the summing to have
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
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <limits>
#include <memory>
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

static void testANonNumberSampleDoesNotStayInAMuffledVoice() {
    // A low-pass carries its last output into the next frame, so one NaN or infinity would stay in it for as long as the voice is
    // muffled, and the final stage, which makes a NaN silence, would then silence every OTHER voice at those frames too.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    constexpr size_t kLoop = 256, kFrames = 4 * kLoop;
    const auto floats = [](const std::vector<float>& samples) {
        AudioClip clip;
        clip.channels = 1;
        clip.sampleRate = 48000;
        clip.bitsPerSample = 32;
        clip.pcm.resize(samples.size() * sizeof(float));
        std::memcpy(clip.pcm.data(), samples.data(), clip.pcm.size());
        return clip;
    };
    const AudioClip clean = floats(std::vector<float>(kLoop, 0.25f));
    for (const float bad : {nan, inf, -inf}) {
        std::vector<float> samples(kLoop, 0.25f);
        samples[10] = bad;
        const AudioClip broken = floats(samples);
        AudioMixer mixer(48000, 2);
        AudioPlayParams muffledLoop;
        muffledLoop.loop = true;
        muffledLoop.lowPassHz = 800.0f;
        CHECK(mixer.Add(broken, muffledLoop) != AudioMixer::kInvalidVoice);
        CHECK(mixer.Add(clean, true, 1.0f, 1.0f) != AudioMixer::kInvalidVoice);
        const std::vector<float> out = render(mixer, kFrames, {128, 7}, 2);
        const std::string what = "a sample of " + std::to_string(bad);
        const float centred = 0.25f * std::sqrt(0.5f);   // the clean voice alone, on either side
        size_t silent = 0;
        bool realNumbers = true;
        for (const float v : out) {
            realNumbers = realNumbers && std::isfinite(v);
            if (v < centred - 1e-3f) ++silent;   // the muffled voice is never below 0
        }
        CHECK_MSG(realNumbers, what + ": every output sample is a number");
        CHECK_MSG(silent == 0, what + ": the clean voice is heard at every frame; it was missing at " + std::to_string(silent) +
                                   " of " + std::to_string(out.size()));
        // Frame 250 of the second loop, long after the bad sample at frame 10 of it: both voices at their clip's level.
        const size_t late = 2 * (kLoop + 250);
        CHECK_MSG(test::nearly(out[late], 2.0f * centred, 1e-3f) && test::nearly(out[late + 1], 2.0f * centred, 1e-3f),
                  what + ": and the muffled one is back to the level of its clip, in both channels: " + std::to_string(out[late]));
    }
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
    // The audio thread mixes in a loop while TWO game threads add, remove, ramp, pause, seek, fade, re-group and ask for 200 ms. Run under
    // `tools/check.sh tsan` this is the check that the mutex covers every path; everywhere else it checks that nothing
    // comes out that is not a number inside [-1, 1] and that nothing deadlocks. EVERY public call of the mixer that takes the lock is made here, by each of
    // the two game threads (the list below is that list: S11's transport calls were not in the first version of this case, and a lock_guard deleted from
    // SeekSeconds passed it), and the case fails when one of them was never reached, so a call added to the list that is not made is not silent.
    // Two game threads and not one because a question or a change made by the one thread that makes every change cannot race with them: the review pass of
    // S11 deleted the lock_guard of each of the thirty locked calls in turn and ran this under ThreadSanitizer, and with one game thread eight of the thirty
    // (the questions IsPlaying, PositionOf, IsPaused, IsGroupPaused, GroupGain and MaxVoices, and SetGroupPaused and TakeStolen) were not noticed. One call to an
    // operation, too: a lock-free read that comes straight after a locked call of the same thread is ordered after every write that call saw, and races only in the
    // nanoseconds between the two, so a pair of calls hid the second of them from ThreadSanitizer as well.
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

    // What one game thread made of the list below, by position (the two threads have the same list).
    struct Made {
        std::vector<uint64_t> counts;
        uint64_t performed = 0;
    };
    std::vector<const char*> names;

    const auto gameThread = [&](uint32_t firstSeed, bool recordNames) -> Made {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        std::vector<AudioMixer::VoiceId> live;
        uint32_t seed = firstSeed;
        const auto next = [&seed] { seed = seed * 1664525u + 1013904223u; return (seed >> 8) & 0xFFFFu; };
        const auto unit = [&] { return static_cast<float>(next()) / 65535.0f; };
        const auto anyLive = [&]() -> AudioMixer::VoiceId { return live.empty() ? AudioMixer::kInvalidVoice : live[next() % live.size()]; };
        std::vector<AudioEvent> events;

        struct Operation {
            const char* name;
            int weight;
            std::function<void()> run;
            uint64_t made = 0;
        };
        std::vector<Operation> operations = {
            {"Add", 3, [&] {
                AudioPlayParams params;
                params.loop = (next() & 1u) != 0;
                params.volume = unit();
                params.pitch = 0.5f + 1.5f * unit();
                params.pan = unit() * 2.0f - 1.0f;
                params.group = static_cast<uint8_t>(next() % 8u);
                params.startDelaySeconds = (next() % 4 == 0) ? 0.002f : 0.0f;
                params.startOffsetSeconds = (next() % 4 == 0) ? 0.001f : 0.0f;
                params.fadeInSeconds = (next() % 4 == 0) ? 0.003f : 0.0f;
                const auto id = mixer.Add(clips[next() & 1u], params);
                if (id != AudioMixer::kInvalidVoice) live.push_back(id);
            }},
            // Draws are statements of their own, the last argument's first: GCC's order (tools/draw_order.py).
            {"SetParameters", 1, [&] {
                const float pan = unit() * 2.0f - 1.0f;
                const float pitch = 0.5f + 1.5f * unit();
                const float volume = (next() % 9 == 0) ? nan : unit();
                mixer.SetParameters(anyLive(), volume, pitch, pan);
            }},
            {"SetGroupGain(group, gain)", 1, [&] {
                const float gain = unit();
                mixer.SetGroupGain(static_cast<uint8_t>(next() % 8u), gain);
            }},
            {"Remove", 2, [&] {
                if (live.empty()) return;
                const size_t at = next() % live.size();
                mixer.Remove(live[at]);
                live.erase(live.begin() + static_cast<std::ptrdiff_t>(at));
            }},
            {"IsPlaying", 1, [&] { (void)mixer.IsPlaying(anyLive()); }},
            {"PositionOf", 1, [&] { (void)mixer.PositionOf(anyLive()); }},
            {"VoiceCount", 1, [&] { (void)mixer.VoiceCount(); }},
            {"GroupGain", 1, [&] { (void)mixer.GroupGain(static_cast<uint8_t>(next() % 8u)); }},
            {"Pause", 1, [&] { mixer.Pause(anyLive()); }},
            {"Resume", 1, [&] { mixer.Resume(anyLive()); }},
            {"IsPaused", 1, [&] { (void)mixer.IsPaused(anyLive()); }},
            {"SeekSeconds", 1, [&] {
                const double to = (next() % 11 == 0) ? nan : static_cast<double>(unit()) * 0.02;
                (void)mixer.SeekSeconds(anyLive(), to);
            }},
            {"SetLoop", 1, [&] {
                const bool loop = (next() & 1u) != 0;
                mixer.SetLoop(anyLive(), loop);
            }},
            {"SetLoopPointsSeconds", 1, [&] {
                const double end = static_cast<double>(unit()) * 0.02;
                const double start = static_cast<double>(unit()) * 0.005;
                mixer.SetLoopPointsSeconds(anyLive(), start, end);
            }},
            {"FadeTo", 1, [&] {
                const FadeShape shape = (next() & 1u) ? FadeShape::Linear : FadeShape::EqualPower;
                const float seconds = unit() * 0.01f;
                const float to = unit();
                mixer.FadeTo(anyLive(), to, seconds, shape);
            }},
            {"StopWithFade", 1, [&] {
                const float seconds = unit() * 0.005f;
                mixer.StopWithFade(anyLive(), seconds);
            }},
            {"PositionSecondsOf", 1, [&] { (void)mixer.PositionSecondsOf(anyLive()); }},
            {"DurationSecondsOf", 1, [&] { (void)mixer.DurationSecondsOf(anyLive()); }},
            {"SetGroupPaused", 1, [&] {
                const float fade = unit() * 0.005f;
                const bool paused = (next() & 1u) != 0;
                mixer.SetGroupPaused(static_cast<uint8_t>(next() % 8u), paused, fade);
            }},
            {"IsGroupPaused", 1, [&] { (void)mixer.IsGroupPaused(static_cast<uint8_t>(next() % 8u)); }},
            {"SetGroupGain(group, gain, seconds)", 1, [&] {
                const float seconds = unit() * 0.01f;
                const float gain = unit();
                mixer.SetGroupGain(static_cast<uint8_t>(next() % 8u), gain, seconds);
            }},
            {"SetVoiceMode", 1, [&] {
                const uint8_t priority = static_cast<uint8_t>(next() & 0xFFu);
                const uint8_t group = static_cast<uint8_t>(next() % 8u);
                const bool virtualises = (next() & 1u) != 0;
                mixer.SetVoiceMode(anyLive(), virtualises, group, priority);
            }},
            {"SetMaxVoices", 1, [&] { mixer.SetMaxVoices(2u + next() % 40u); }},
            {"MaxVoices", 1, [&] { (void)mixer.MaxVoices(); }},
            {"Stats", 1, [&] { (void)mixer.Stats(); }},
            {"TakeStolen", 1, [&] { (void)mixer.TakeStolen(); }},
            {"TakeEvents", 1, [&] { events.clear(); (void)mixer.TakeEvents(events); }},
            {"IsReadingClip", 1, [&] { (void)mixer.IsReadingClip(clips[next() & 1u]); }},
            {"DropFadingVoicesReading", 1, [&] { (void)mixer.DropFadingVoicesReading(clips[next() & 1u]); }},
        };
        int totalWeight = 0;
        for (const Operation& op : operations) totalWeight += op.weight;
        uint64_t performed = 0;
        // 200 ms, and on past that (a loaded machine, a thread that started late) until every call has been made once, and never past ten seconds.
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
        const auto hardEnd = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        const auto everyCallMade = [&] {
            for (const Operation& op : operations) {
                if (op.made == 0) return false;
            }
            return true;
        };
        while (std::chrono::steady_clock::now() < end || (!everyCallMade() && std::chrono::steady_clock::now() < hardEnd)) {
            for (int i = 0; i < 40; ++i) {
                int pick = static_cast<int>(next() % static_cast<uint32_t>(totalWeight));
                for (Operation& op : operations) {
                    if (pick < op.weight) {
                        op.run();
                        ++op.made;
                        break;
                    }
                    pick -= op.weight;
                }
                ++performed;
            }
            std::this_thread::yield();
        }
        Made made;
        made.performed = performed;
        for (const Operation& op : operations) made.counts.push_back(op.made);
        if (recordNames) {
            for (const Operation& op : operations) names.push_back(op.name);
        }
        return made;
    };

    Made other;
    std::thread second([&] { other = gameThread(987654321u, false); });
    const Made first = gameThread(12345u, true);
    second.join();
    stop.store(true);
    audio.join();

    CHECK_MSG(!bad.load(), "every sample that came out was a number inside [-1, 1]");
    CHECK_MSG(blocksMixed.load() > 0 && first.performed > 0 && other.performed > 0, "all three threads ran");
    CHECK_EQ(first.counts.size(), names.size());
    CHECK_EQ(other.counts.size(), names.size());
    for (size_t i = 0; i < names.size() && i < first.counts.size() && i < other.counts.size(); ++i) {
        CHECK_MSG(first.counts[i] > 0, std::string("the first game thread made the call ") + names[i] + " while the audio thread mixed");
        CHECK_MSG(other.counts[i] > 0, std::string("the second game thread made the call ") + names[i] + " while the audio thread mixed");
    }
}

// ---- S10: the voice cap -----------------------------------------------------------------------------------
//
// Voices here play a clip of one constant level, so what a voice contributes is read straight off the output, and an
// audible voice is told from a silent one by what the mixer renders, never by asking it whom it kept.

static AudioPlayParams capVoice(float volume, uint8_t priority, bool loop = false, uint8_t group = AudioGroups::Sfx) {
    AudioPlayParams params;
    params.volume = volume;
    params.priority = priority;
    params.loop = loop;
    params.group = group;
    return params;
}

static std::vector<float> oneBlock(AudioMixer& mixer, size_t frames = 4) {
    std::vector<float> out(frames * 2, 0.0f);
    mixer.Mix(out.data(), frames);
    return out;
}

static void testVoiceCapStealsLowestPriorityThenQuietestThenOldest() {
    const AudioClip clip = levelClip(8000, 100000);

    CHECK_MSG(AudioVoiceLimits::kDefaultAudible == 64 && AudioVoiceLimits::kCeiling == 256, "the cap's defaults are 64 audible and 256 in all");

    {   // The cap is 64 until it is set, and is clamped to 1..256.
        AudioMixer mixer(48000, 2);
        CHECK_EQ(mixer.MaxVoices(), 64u);
        mixer.SetMaxVoices(0);
        CHECK_EQ(mixer.MaxVoices(), 1u);
        mixer.SetMaxVoices(1000);
        CHECK_EQ(mixer.MaxVoices(), 256u);
        mixer.SetMaxVoices(5);
        CHECK_EQ(mixer.MaxVoices(), 5u);
    }

    // (a) The lowest PRIORITY goes first, whatever the others' loudness.
    {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(4);
        const auto a = mixer.Add(clip, capVoice(0.2f, 130));
        const auto b = mixer.Add(clip, capVoice(0.9f, 128));   // the loudest, and the lowest priority
        const auto c = mixer.Add(clip, capVoice(0.2f, 129));
        const auto d = mixer.Add(clip, capVoice(0.2f, 131));
        oneBlock(mixer);   // all four have been heard: this is the steady state of a busy level
        AudioPlayStatus status = AudioPlayStatus::Refused;
        const auto n = mixer.Add(clip, capVoice(0.1f, 140), &status);
        CHECK_MSG(n != AudioMixer::kInvalidVoice && status == AudioPlayStatus::Started, "a higher-priority newcomer gets a voice, however quiet");
        CHECK_MSG(!mixer.IsPlaying(b), "and takes the place of the lowest priority, the loudest or not");
        CHECK_MSG(mixer.IsPlaying(a) && mixer.IsPlaying(c) && mixer.IsPlaying(d) && mixer.IsPlaying(n), "the others play on");
        const std::vector<AudioMixer::VoiceId> stolen = mixer.TakeStolen();
        CHECK_MSG(stolen.size() == 1 && stolen[0] == b, "the owner is told which voice went");
        CHECK_MSG(mixer.TakeStolen().empty(), "and told once");
        const AudioStats stats = mixer.Stats();
        CHECK_MSG(stats.stolen == 1 && stats.refused == 0 && stats.virtualised == 0, "the counts say one steal");
        CHECK_MSG(stats.voices == 4 && stats.virtualVoices == 0, "four voices, all heard");
    }

    // (b) Among equal priorities the QUIETEST goes, and what a voice is heard at is its volume times its group times Master's.
    {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(4);
        mixer.SetGroupGain(AudioGroups::Music, 0.1f);
        mixer.SetGroupGain(AudioGroups::Master, 0.5f);
        const auto loud = mixer.Add(clip, capVoice(0.8f, 128));                              // 0.8 * 0.5
        const auto muted = mixer.Add(clip, capVoice(1.0f, 128, false, AudioGroups::Music));  // 1.0 * 0.1 * 0.5: quietest by its group
        const auto mid = mixer.Add(clip, capVoice(0.4f, 128));                               // 0.4 * 0.5
        const auto mid2 = mixer.Add(clip, capVoice(0.45f, 128));                             // 0.45 * 0.5
        oneBlock(mixer);
        const auto n = mixer.Add(clip, capVoice(0.3f, 128));                                 // 0.3 * 0.5: louder than the muted one
        CHECK(n != AudioMixer::kInvalidVoice);
        CHECK_MSG(!mixer.IsPlaying(muted), "the voice made quiet by its GROUP is the quietest, though its own volume is the highest");
        CHECK(mixer.IsPlaying(loud) && mixer.IsPlaying(mid) && mixer.IsPlaying(mid2) && mixer.IsPlaying(n));
    }

    // (c) Among equal priority and equal loudness the OLDEST goes.
    {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(3);
        const auto first = mixer.Add(clip, capVoice(0.5f, 128));
        const auto second = mixer.Add(clip, capVoice(0.5f, 128));
        const auto third = mixer.Add(clip, capVoice(0.5f, 128));
        oneBlock(mixer);
        const auto n = mixer.Add(clip, capVoice(0.5f, 128));
        CHECK_MSG(n != AudioMixer::kInvalidVoice, "an equal newcomer takes the place: the victim is not louder than it");
        CHECK_MSG(!mixer.IsPlaying(first) && mixer.IsPlaying(second) && mixer.IsPlaying(third), "the oldest of equals goes");
        const auto n2 = mixer.Add(clip, capVoice(0.5f, 128));
        CHECK(n2 != AudioMixer::kInvalidVoice);
        CHECK_MSG(!mixer.IsPlaying(second) && mixer.IsPlaying(third) && mixer.IsPlaying(n), "and then the next oldest");
        CHECK_EQ(mixer.Stats().stolen, uint64_t{2});
    }

    // (d) A newcomer of lower priority than every voice is the one left out, a quieter one than every equal-priority
    // voice too, and a one-shot that is left out is refused with kInvalidVoice and a status that says why.
    {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(2);
        const auto a = mixer.Add(clip, capVoice(0.5f, 128));
        const auto b = mixer.Add(clip, capVoice(0.6f, 128));
        oneBlock(mixer);

        AudioPlayStatus status = AudioPlayStatus::Started;
        CHECK_MSG(mixer.Add(clip, capVoice(1.0f, 127), &status) == AudioMixer::kInvalidVoice && status == AudioPlayStatus::Refused,
                  "a lower-priority newcomer is refused, though it is the loudest");
        CHECK_MSG(mixer.Add(clip, capVoice(0.4f, 128), &status) == AudioMixer::kInvalidVoice && status == AudioPlayStatus::Refused,
                  "a newcomer quieter than every voice of its priority is refused, not allowed to cut a louder one");
        CHECK_MSG(mixer.IsPlaying(a) && mixer.IsPlaying(b), "nothing was taken from");
        CHECK_MSG(mixer.Stats().refused == 2 && mixer.Stats().stolen == 0, "two refusals counted");
        CHECK_MSG(mixer.VoiceCount() == 2, "and no voice was made for a refused newcomer");

        // The boundary: equal to the quietest voice takes its place.
        CHECK_MSG(mixer.Add(clip, capVoice(0.5f, 128), &status) != AudioMixer::kInvalidVoice && status == AudioPlayStatus::Started,
                  "equal to the quietest voice's loudness is enough");
        CHECK_MSG(!mixer.IsPlaying(a) && mixer.IsPlaying(b), "and it took the quietest");
    }

    // (e) A voice that is SILENT when it is added needs no slot, and one made audible later is not taken from, so the
    // audible count can be over the cap: stated, and held here.
    {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(2);
        const auto a = mixer.Add(clip, capVoice(0.5f, 128));
        const auto b = mixer.Add(clip, capVoice(0.5f, 128));
        const auto silent = mixer.Add(clip, capVoice(0.0f, 128));
        CHECK_MSG(silent != AudioMixer::kInvalidVoice, "a silent voice needs no slot");
        oneBlock(mixer);
        AudioStats stats = mixer.Stats();
        CHECK_MSG(stats.voices == 3 && stats.virtualVoices == 1 && stats.stolen == 0, "three voices, one of them silent, nothing taken");

        mixer.SetParameters(silent, 0.7f, 1.0f, 0.0f);
        std::vector<float> out = oneBlock(mixer, 200);
        stats = mixer.Stats();
        CHECK_MSG(stats.voices == 3 && stats.virtualVoices == 0, "made audible, it is heard: three audible voices on a cap of two");
        CHECK_MSG(mixer.IsPlaying(a) && mixer.IsPlaying(b) && mixer.IsPlaying(silent) && stats.stolen == 0, "and nobody was taken from for it");
        CHECK_MSG(out[2 * 199] > levelOf(8000) * 0.5f * std::sqrt(0.5f) * 1.5f, "the output holds all three");

        // A newcomer now finds the audible cap full (three on two) and takes the lowest-ranked of them.
        const auto n = mixer.Add(clip, capVoice(0.6f, 128));
        CHECK(n != AudioMixer::kInvalidVoice);
        CHECK_MSG(!mixer.IsPlaying(a) && mixer.Stats().stolen == 1, "the next newcomer takes one, and the count is three again, not two");
        CHECK_EQ(mixer.Stats().voices, 3u);
    }

    // (f) Priority 255 is taken from by nobody and a full cap of them refuses even the loudest equal one that is quieter.
    {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(1);
        const auto keep = mixer.Add(clip, capVoice(0.5f, 255));
        oneBlock(mixer);
        CHECK(mixer.Add(clip, capVoice(1.0f, 254)) == AudioMixer::kInvalidVoice);
        CHECK(mixer.IsPlaying(keep));
    }
}

static void testALoopingVoiceIsDemotedNotKilledAndComesBack() {
    const AudioClip clip = sawClip16(700, 1, 44100);
    const AudioClip longClip = sawClip16(200000, 1, 44100);   // the boss outlasts the run: it ends only when removed
    const std::vector<size_t> blocks = {1, 17, 128, 3, 250, 41, 99, 64, 5};

    // `mixer` has a cap of two. `twin` is the same two loops with no cap to meet and no boss, so its loop is where the
    // demoted one would be if it were being heard. `reference` never had the loop: it is what `mixer` must sound like
    // while the loop is held.
    AudioMixer mixer(48000, 2);
    mixer.SetMaxVoices(2);
    AudioMixer twin(48000, 2);
    AudioMixer reference(48000, 2);
    const auto loop = mixer.Add(clip, capVoice(0.6f, 128, true));
    const auto twinLoop = twin.Add(clip, capVoice(0.6f, 128, true));
    mixer.Add(clip, capVoice(0.6f, 128, true));
    twin.Add(clip, capVoice(0.6f, 128, true));
    reference.Add(clip, capVoice(0.6f, 128, true));
    CHECK(loop == twinLoop);

    struct Three { std::vector<float> mine, twin, reference; };
    size_t b = 0;
    const auto all = [&](size_t n) {
        Three out{std::vector<float>(n * 2, 0.0f), std::vector<float>(n * 2, 0.0f), std::vector<float>(n * 2, 0.0f)};
        mixer.Mix(out.mine.data(), n);
        twin.Mix(out.twin.data(), n);
        reference.Mix(out.reference.data(), n);
        return out;
    };
    for (; b < 4; ++b) all(blocks[b]);
    CHECK_MSG(mixer.PositionOf(loop) == twin.PositionOf(twinLoop), "before the cap acts they are the same");

    // A higher-priority newcomer takes the slot of the oldest equal voice: the loop. A loop is demoted, not killed.
    AudioPlayStatus status = AudioPlayStatus::Refused;
    const auto boss = mixer.Add(longClip, capVoice(0.6f, 200, false), &status);
    const auto referenceBoss = reference.Add(longClip, capVoice(0.6f, 200, false));
    CHECK_MSG(boss != AudioMixer::kInvalidVoice && status == AudioPlayStatus::Started, "the newcomer is heard");
    CHECK_MSG(mixer.IsPlaying(loop) && mixer.PositionOf(loop) >= 0.0, "the loop keeps its id and is still playing");
    CHECK_MSG(mixer.TakeStolen().empty(), "a demoted loop is not a removed voice");
    AudioStats stats = mixer.Stats();
    CHECK_MSG(stats.virtualised == 1 && stats.stolen == 0, "it was virtualised, not stolen");
    CHECK_MSG(stats.voices == 3 && stats.virtualVoices == 1, "three voices, one of them silent");

    // It fades out over 128 frames (frame 0 still has it: no click) and is then silent.
    {
        const Three first = all(1);
        CHECK_MSG(!sameBits(first.mine, first.reference), "frame 0 of the fade-out still has the loop in it");
        all(127);
    }
    // And from then on the mixer renders exactly what a mixer that never had the loop renders, while the loop's cursor
    // is where its audible twin's is, bit for bit, across wraps and odd blocks.
    bool silentAsReference = true, cursorAsTwin = true, twinHearsIt = true;
    for (int i = 0; i < 40; ++i, ++b) {
        const Three out = all(blocks[b % blocks.size()]);
        cursorAsTwin = cursorAsTwin && mixer.PositionOf(loop) == twin.PositionOf(twinLoop);
        silentAsReference = silentAsReference && sameBits(out.mine, out.reference);
        twinHearsIt = twinHearsIt && !sameBits(out.twin, out.mine);
    }
    CHECK_MSG(cursorAsTwin, "a demoted loop's cursor is its audible twin's, to the bit");
    CHECK_MSG(silentAsReference, "and it adds nothing to the sound");
    CHECK_MSG(twinHearsIt, "(control: the twin, which still has it, sounds different)");

    // The boss goes: a slot frees, and the loop comes back.
    mixer.Remove(boss);
    reference.Remove(referenceBoss);
    for (int i = 0; i < 6; ++i, ++b) all(blocks[b % blocks.size()]);
    CHECK_MSG(mixer.PositionOf(loop) == twin.PositionOf(twinLoop), "the same cursor after it came back");
    stats = mixer.Stats();
    CHECK_MSG(stats.virtualVoices == 0 && stats.voices == 2, "both loops are heard again");
    all(AudioMixer::kRampFrames + 1);
    const Three settled = all(256);
    CHECK_MSG(sameBits(settled.mine, settled.twin), "and once the ramp is over the mixer renders exactly what the uncapped twin does");
    CHECK_MSG(!sameBits(settled.mine, settled.reference), "(control: not what the mixer that never had the loop does)");
}

static void testPromotionIsBestRankFirstAndOnlyIntoAFreeSlot() {
    const AudioClip clip = levelClip(9000, 100000);
    AudioMixer mixer(48000, 2);
    mixer.SetMaxVoices(1);
    const auto holder = mixer.Add(clip, capVoice(0.5f, 250, true));    // holds the one slot
    // Three loops that lose the slot, of different ranks, added oldest first.
    AudioPlayStatus status = AudioPlayStatus::Started;
    const auto lowPriority = mixer.Add(clip, capVoice(0.9f, 100, true), &status);
    CHECK_MSG(status == AudioPlayStatus::Virtualised && lowPriority != AudioMixer::kInvalidVoice, "a loop that loses is a valid voice, said to be Virtualised");
    const auto quiet = mixer.Add(clip, capVoice(0.2f, 200, true));
    const auto loud = mixer.Add(clip, capVoice(0.4f, 200, true));
    const auto loudAndLater = mixer.Add(clip, capVoice(0.4f, 200, true));
    oneBlock(mixer, 8);
    AudioStats stats = mixer.Stats();
    CHECK_MSG(stats.voices == 5 && stats.virtualVoices == 4 && stats.virtualised == 4, "one heard, four held");

    mixer.Remove(holder);
    oneBlock(mixer, 8);
    stats = mixer.Stats();
    CHECK_MSG(stats.voices == 4 && stats.virtualVoices == 3, "one slot freed: one voice comes back");
    // The one that came back is the loudest of the highest priority, and of two equals the older.
    std::vector<float> out = oneBlock(mixer, 300);
    const float expected = (levelOf(9000) * std::sqrt(0.5f)) * 0.4f;
    CHECK_MSG(std::abs(out[2 * 299] - expected) < 1e-6f, "exactly one voice of loudness 0.4 is heard: the best rank, the older of the two equals");
    mixer.Remove(loud);
    out = oneBlock(mixer, 300);
    CHECK_MSG(std::abs(out[2 * 299] - expected) < 1e-6f, "removing it brings back the other equal, not a quieter or a lower-priority one");
    mixer.Remove(loudAndLater);
    out = oneBlock(mixer, 300);
    CHECK_MSG(std::abs(out[2 * 299] - (levelOf(9000) * std::sqrt(0.5f)) * 0.2f) < 1e-6f, "then the quieter of priority 200, before the louder of priority 100");
    CHECK(mixer.IsPlaying(quiet) && mixer.IsPlaying(lowPriority));
    CHECK_MSG(mixer.Stats().virtualVoices == 1, "and the lowest priority is still held");
}

static void testTheCeilingRefusesEveryNewcomerAndFinishedVoicesDoNotCountTowardIt() {
    const AudioClip clip = levelClip(1000, 50000);
    const AudioClip tiny = levelClip(1000, 4);
    AudioMixer mixer(48000, 2);
    std::vector<AudioMixer::VoiceId> ids;
    bool allMade = true, firstSixtyFourStarted = true;
    for (int i = 0; i < 256; ++i) {
        AudioPlayStatus status = AudioPlayStatus::Refused;
        const auto id = mixer.Add(clip, capVoice(0.01f, 128, true), &status);
        allMade = allMade && id != AudioMixer::kInvalidVoice;
        if (i < 64) firstSixtyFourStarted = firstSixtyFourStarted && status == AudioPlayStatus::Started;
        ids.push_back(id);
    }
    CHECK_MSG(allMade, "every loop up to the ceiling is a valid voice, the ones that did not fit silent");
    CHECK_MSG(firstSixtyFourStarted, "and the first sixty-four are Started");
    AudioStats stats = mixer.Stats();
    CHECK_MSG(stats.voices == 256 && stats.virtualVoices == 192 && stats.peakVoices == 256, "256 voices, 64 heard");
    CHECK_MSG(stats.virtualised == 192 && stats.stolen == 0, "the loops that did not fit were silenced, none killed");

    AudioPlayStatus status = AudioPlayStatus::Started;
    CHECK_MSG(mixer.Add(clip, capVoice(1.0f, 255, true), &status) == AudioMixer::kInvalidVoice && status == AudioPlayStatus::Refused,
              "at the ceiling a newcomer is refused, a loop at the highest priority too");
    CHECK(mixer.Add(clip, capVoice(1.0f, 255, false), &status) == AudioMixer::kInvalidVoice && status == AudioPlayStatus::Refused);
    CHECK_EQ(mixer.Stats().refused, uint64_t{2});
    CHECK_EQ(mixer.VoiceCount(), size_t{256});

    mixer.Remove(ids[100]);
    CHECK_MSG(mixer.Add(clip, capVoice(0.01f, 128, true)) != AudioMixer::kInvalidVoice, "a freed voice makes room");

    // Voices that have finished are in the list until somebody reaps them, and are not voices for the ceiling.
    AudioMixer other(48000, 2);
    bool noneRefused = true;
    for (int i = 0; i < 300; ++i) {
        const auto id = other.Add(tiny, capVoice(0.5f, 128));
        noneRefused = noneRefused && id != AudioMixer::kInvalidVoice;
        oneBlock(other, 8);
    }
    CHECK_MSG(noneRefused, "a finished one-shot that was never reaped does not fill the ceiling");
    CHECK_EQ(other.Stats().voices, 0u);
    CHECK_EQ(other.Stats().refused, uint64_t{0});
}

// The stolen voice is out of reach of every call (VoiceCount, IsPlaying, Stats().voices all skip it), so the one place its removal can be seen is Stats().fading:
// without the sweep at the end of a block, every steal would leave a dead voice in the mixer for good.
static void testAStolenOneShotLeavesTheMixerAfterItsFade() {
    const AudioClip clip = levelClip(12000, 100000);
    AudioMixer mixer(48000, 1);
    mixer.SetMaxVoices(1);
    CHECK_EQ(mixer.Stats().fading, 0u);

    // A voice that has not been heard is simply gone: there is nothing to fade.
    const auto unheard = mixer.Add(clip, capVoice(1.0f, 128));
    (void)unheard;
    CHECK(mixer.Add(clip, capVoice(1.0f, 128)) != AudioMixer::kInvalidVoice);
    CHECK_MSG(mixer.Stats().fading == 0u && mixer.Stats().voices == 1u, "taking the slot of a voice no block has rendered leaves nothing fading");

    // A voice that has been heard fades: one fading while the fade runs, none a block after it ended.
    oneBlock(mixer, 32);
    CHECK(mixer.Add(clip, capVoice(1.0f, 128)) != AudioMixer::kInvalidVoice);
    CHECK_MSG(mixer.Stats().fading == 1u && mixer.Stats().voices == 1u, "the stolen voice is fading, and is not a voice");
    oneBlock(mixer, 64);
    CHECK_MSG(mixer.Stats().fading == 1u, "halfway through its fade (64 of 128 frames) it is still there");
    oneBlock(mixer, 200);
    CHECK_MSG(mixer.Stats().fading == 0u && mixer.Stats().voices == 1u, "after the fade the block's sweep has removed it");

    // A hundred steals in a row leave nothing behind.
    bool allTaken = true;
    for (int i = 0; i < 100; ++i) {
        oneBlock(mixer, 16);
        allTaken = allTaken && mixer.Add(clip, capVoice(1.0f, 128)) != AudioMixer::kInvalidVoice;
        oneBlock(mixer, 200);
    }
    CHECK_MSG(allTaken, "every one of them took the slot");
    CHECK_MSG(mixer.Stats().fading == 0u && mixer.Stats().voices == 1u && mixer.Stats().stolen == 102u,
              "a hundred more steals, and no voice is left fading");

    // A stolen voice whose clip ends before its fade does is swept too (the clip's last frame comes first).
    AudioMixer shortLived(48000, 1);
    shortLived.SetMaxVoices(1);
    const AudioClip tiny = levelClip(12000, 40);
    (void)shortLived.Add(tiny, capVoice(1.0f, 128));
    oneBlock(shortLived, 8);
    CHECK(shortLived.Add(clip, capVoice(1.0f, 128)) != AudioMixer::kInvalidVoice);
    CHECK_EQ(shortLived.Stats().fading, 1u);
    oneBlock(shortLived, 60);   // the clip's 40 frames are over (8 + 60 rendered), the fade's 128 are not
    CHECK_MSG(shortLived.Stats().fading == 0u, "a stolen voice that ran out of clip before it ran out of fade is swept as well");
}

// WHEN A HELD LOOP COMES BACK (S10 review). The engine's header said the output "does not depend on how a run is split into calls". That
// holds for everything but the cap's return of a held loop: the slot a one-shot frees is given away at the END of the block that
// rendered the one-shot's last frame, so the loop's 128-frame return starts at the next block, and a run split differently starts it
// at a different frame. Deliberate (promotion is a block-end bookkeeping step, as the card's deviation 4 says), and pinned here so the
// sentence in the headers stays the true one: split-invariant with no cap in play, block-granular with one.
static void testAHeldLoopComesBackAtTheEndOfTheBlockThatFreedItsSlotAndNothingElseDependsOnTheSplit() {
    const AudioClip shot = levelClip(16384, 50);        // 0.5 for 50 frames
    const AudioClip loopClip = levelClip(8192, 100000); // 0.25
    const auto make = [&](uint32_t cap) {
        auto mixer = std::make_unique<AudioMixer>(48000u, uint16_t{1});
        mixer->SetMaxVoices(cap);
        mixer->Add(shot, capVoice(1.0f, 200, false));
        mixer->Add(loopClip, capVoice(1.0f, 100, true));   // with a cap of 1 this one is held silent
        return mixer;
    };

    // A cap of one: the one-shot holds the slot for 50 frames and the loop is held.
    const auto whole = make(1);
    const auto split = make(1);
    CHECK_EQ(whole->Stats().virtualVoices, 1u);
    const std::vector<float> one = render(*whole, 400, {200, 200}, 1);
    const std::vector<float> two = render(*split, 400, {60, 140, 200}, 1);
    CHECK_MSG(one[0] == 0.5f && one[49] == 0.5f && one[50] == 0.0f && one[199] == 0.0f,
              "one block of 200: the one-shot is heard for 50 frames and the held loop is still silent at frame 199 (the slot is given away when the block ends)");
    CHECK_MSG(std::fabs(one[200 + 64] - 0.25f * 0.5f) < 1e-6f && one[200] == 0.0f,
              "and it comes back from the next block's first frame, a straight 128 frames up: half way at frame 264");
    CHECK_MSG(two[59] == 0.0f && two[60] == 0.0f && std::fabs(two[60 + 64] - 0.25f * 0.5f) < 1e-6f && std::fabs(two[60 + 128] - 0.25f) < 1e-6f,
              "the same run asked for as 60 and 140: the one-shot ended in the first block, so the loop starts coming back at frame 60");
    CHECK_MSG(!sameBits(one, two), "so with a cap acting the output does depend on how the run is split into blocks (block-granular, by design)");

    // No cap in play: the same two voices, every split, one set of bits.
    const auto a = make(64);
    const auto b = make(64);
    const auto c = make(64);
    const std::vector<float> ra = render(*a, 400, {400}, 1);
    CHECK_MSG(sameBits(ra, render(*b, 400, {60, 140, 200}, 1)) && sameBits(ra, render(*c, 400, {7, 13, 128, 61}, 1)),
              "with the cap out of the way the output is bit for bit the same whichever way it is asked for");
    CHECK_MSG(ra[0] == 0.5f + 0.25f && ra[60] == 0.25f, "and both voices are heard");
}

// A voice's loop flag, group and priority edited while it plays (S10 review). Add fixes them, and an Inspector or a game that
// changes them on a component source that is already sounding reached the voice only when it was next started.
static void testALiveVoiceTakesANewGroupByACrossfadeAndANewLoopAndPriorityAtOnce() {
    // ---- the group: a straight 128-frame fade from the old group's gain to the new one's, never a step ----
    {
        const AudioClip clip = levelClip(16384, 100000);   // 0.5 in every frame
        AudioMixer mixer(48000, 1);
        mixer.SetGroupGain(AudioGroups::Music, 0.25f);   // the first call of a mixer that has rendered nothing applies at once
        const auto voice = mixer.Add(clip, capVoice(1.0f, 128, true, AudioGroups::Sfx));
        const std::vector<float> before = oneBlock(mixer, 16);
        CHECK_MSG(before[0] == 0.5f && before[15] == 0.5f, "in Sfx at gain 1 the voice is heard at 0.5");

        mixer.SetVoiceMode(voice, true, AudioGroups::Music, 128);
        const std::vector<float> out = oneBlock(mixer, 300);
        bool straight = true;
        for (uint32_t f = 0; f < 300; ++f) {
            const float expected = 0.5f * (f >= 128 ? 0.25f : 1.0f + (0.25f - 1.0f) * (static_cast<float>(f) / 128.0f));
            straight = straight && std::fabs(out[f] - expected) < 1e-6f;
        }
        CHECK_MSG(straight, "frame 0 is the old group's gain, frame 64 the midpoint, frame 128 the new group's: a straight line, no step");
        CHECK_MSG(out[0] == 0.5f && out[299] == 0.125f, "it starts where it was and ends at the new group's gain");
        CHECK_MSG(mixer.IsPlaying(voice), "and the voice plays on");

        // The fade is indexed by the frame, not by the block: one block and seven odd ones are the same bits.
        const auto make = [&]() {
            auto m = std::make_unique<AudioMixer>(48000u, uint16_t{1});
            m->SetGroupGain(AudioGroups::Music, 0.25f);
            const auto v = m->Add(clip, capVoice(1.0f, 128, true, AudioGroups::Sfx));
            (void)oneBlock(*m, 16);
            m->SetVoiceMode(v, true, AudioGroups::Music, 128);
            return m;
        };
        const auto whole = make();
        const auto split = make();
        CHECK_MSG(sameBits(render(*whole, 400, {400}, 1), render(*split, 400, {7, 13, 128, 61}, 1)), "the crossfade does not depend on how the blocks fall");

        // A group the voice is already in is no fade at all: bit for bit a voice that was never touched.
        AudioMixer untouched(48000, 1);
        untouched.SetGroupGain(AudioGroups::Music, 0.25f);
        const auto twin = untouched.Add(clip, capVoice(1.0f, 128, true, AudioGroups::Sfx));
        AudioMixer same(48000, 1);
        same.SetGroupGain(AudioGroups::Music, 0.25f);
        const auto self = same.Add(clip, capVoice(1.0f, 128, true, AudioGroups::Sfx));
        (void)twin;
        (void)oneBlock(untouched, 16);
        (void)oneBlock(same, 16);
        same.SetVoiceMode(self, true, AudioGroups::Sfx, 128);
        CHECK_MSG(sameBits(render(untouched, 300, {300}, 1), render(same, 300, {300}, 1)), "naming the group it is already in changes nothing");

        // A group that is not one of the sixteen, and an id that is not there, change nothing.
        AudioMixer odd(48000, 1);
        const auto stays = odd.Add(clip, capVoice(1.0f, 128, true, AudioGroups::Sfx));
        (void)oneBlock(odd, 8);
        odd.SetVoiceMode(stays, true, 16, 128);
        odd.SetVoiceMode(stays, true, 200, 128);
        odd.SetVoiceMode(AudioMixer::kInvalidVoice, true, AudioGroups::Music, 1);
        odd.SetVoiceMode(9999, false, AudioGroups::Music, 1);
        const std::vector<float> unchanged = oneBlock(odd, 4);
        CHECK_MSG(unchanged[0] == 0.5f && odd.IsPlaying(stays), "an unknown slot or voice is ignored");
    }
    {   // a voice nobody has heard yet takes its group at once: there is nothing to be continuous with
        const AudioClip clip = levelClip(16384, 100000);
        AudioMixer mixer(48000, 1);
        mixer.SetGroupGain(AudioGroups::Music, 0.25f);
        const auto voice = mixer.Add(clip, capVoice(1.0f, 128, true, AudioGroups::Sfx));
        mixer.SetVoiceMode(voice, true, AudioGroups::Music, 128);
        const std::vector<float> out = oneBlock(mixer, 4);
        CHECK_MSG(out[0] == 0.125f, "the first frame of a voice that was moved before it was mixed is already in the new group");
    }
    {   // a second change after the first fade is over fades from the group the first one went to (a change INSIDE a fade starts from the group the first was going to, and is documented as such)
        const AudioClip clip = levelClip(16384, 100000);
        AudioMixer mixer(48000, 1);
        mixer.SetGroupGain(AudioGroups::Music, 0.25f);
        mixer.SetGroupGain(AudioGroups::Ui, 0.0f);
        const auto voice = mixer.Add(clip, capVoice(1.0f, 128, true, AudioGroups::Sfx));
        (void)oneBlock(mixer, 8);
        mixer.SetVoiceMode(voice, true, AudioGroups::Music, 128);
        (void)oneBlock(mixer, 200);          // the fade to Music is over
        mixer.SetVoiceMode(voice, true, AudioGroups::Ui, 128);
        const std::vector<float> out = oneBlock(mixer, 200);
        CHECK_MSG(out[0] == 0.125f && std::fabs(out[64] - 0.0625f) < 1e-6f && out[199] == 0.0f, "from Music (0.25) to Ui (0): the old value, the midpoint, silence");
    }

    // ---- the priority: applied at once, what the cap ranks by from then on ----
    {
        const AudioClip clip = levelClip(12000, 100000);
        const auto outcome = [&](bool raise) {
            AudioMixer mixer(48000, 1);
            mixer.SetMaxVoices(1);
            const auto old = mixer.Add(clip, capVoice(1.0f, 100));
            (void)oneBlock(mixer, 8);
            if (raise) mixer.SetVoiceMode(old, false, AudioGroups::Sfx, 220);
            AudioPlayStatus status = AudioPlayStatus::Started;
            const auto newcomer = mixer.Add(clip, capVoice(1.0f, 150), &status);
            return std::make_pair(newcomer != AudioMixer::kInvalidVoice, mixer.IsPlaying(old));
        };
        CHECK_MSG(outcome(false).first && !outcome(false).second, "control: a priority-150 newcomer takes the place of a priority-100 voice");
        CHECK_MSG(!outcome(true).first && outcome(true).second, "after the voice is raised to 220 the same newcomer is the one refused");
    }

    // ---- the loop flag: a loop turned off ends at the end of the clip, a one-shot turned into a loop never does ----
    {
        const AudioClip clip = levelClip(8000, 100);
        AudioMixer mixer(48000, 1);
        const auto voice = mixer.Add(clip, capVoice(1.0f, 128, true));
        (void)oneBlock(mixer, 250);   // two and a half times round: the cursor is at 50
        CHECK_MSG(mixer.IsPlaying(voice) && mixer.PositionOf(voice) == 50.0, "a loop has gone round and is at 50");
        mixer.SetVoiceMode(voice, false, AudioGroups::Sfx, 128);
        (void)oneBlock(mixer, 49);
        CHECK_MSG(mixer.IsPlaying(voice), "turned off, it plays to the end of the clip: 49 frames in, one to go");
        (void)oneBlock(mixer, 1);
        CHECK_MSG(!mixer.IsPlaying(voice), "and the frame that renders the last one ends it");

        AudioMixer atEnd(48000, 1);
        const auto edge = atEnd.Add(clip, capVoice(1.0f, 128, true));
        (void)oneBlock(atEnd, 100);   // a loop's cursor sits AT the end until the top of the next frame wraps it
        CHECK_MSG(atEnd.PositionOf(edge) == 100.0, "a loop that has just rendered its last frame has its cursor on the end");
        atEnd.SetVoiceMode(edge, false, AudioGroups::Sfx, 128);
        const std::vector<float> after = oneBlock(atEnd, 4);
        CHECK_MSG(!atEnd.IsPlaying(edge) && after[0] == 0.0f, "turned off there it is over, and plays no second pass");

        AudioMixer once(48000, 1);
        const auto shot = once.Add(clip, capVoice(1.0f, 128, false));
        (void)oneBlock(once, 60);
        once.SetVoiceMode(shot, true, AudioGroups::Sfx, 128);
        (void)oneBlock(once, 500);
        CHECK_MSG(once.IsPlaying(shot), "a one-shot turned into a loop goes round and never ends");
    }

    // ---- what the cap sees: a voice moved into a muted group no longer holds a slot ----
    {
        const AudioClip clip = levelClip(12000, 100000);
        AudioMixer mixer(48000, 1);
        mixer.SetGroupGain(AudioGroups::Music, 0.0f);
        mixer.SetMaxVoices(1);
        const auto first = mixer.Add(clip, capVoice(1.0f, 200, true));
        const auto second = mixer.Add(clip, capVoice(1.0f, 100, true));   // held silent by the cap
        CHECK_EQ(mixer.Stats().virtualVoices, 1u);
        (void)oneBlock(mixer, 8);
        mixer.SetVoiceMode(first, true, AudioGroups::Music, 200);
        (void)oneBlock(mixer, 300);
        CHECK_MSG(mixer.IsPlaying(first) && mixer.IsPlaying(second), "both go on");
        const std::vector<float> out = oneBlock(mixer, 4);
        CHECK_MSG(std::fabs(out[0] - levelOf(12000)) < 1e-6f, "the first is muted by its new group and the held loop has the slot: one voice is heard, at its own level");
    }
}

// THE CLIP'S LIFETIME (S10 review). A voice the cap took the place of keeps reading its clip for 128 frames while it fades,
// with nobody holding its id: the engine's clip-lifetime calls (StopVoicesUsing, UnloadClip, AddClip over a name) ask the
// mixer about it through these two, because the clip's buffer is what they are about to free or replace.
static void testTheMixerSaysWhichVoicesStillReadAClipAndDropsTheFadingOnes() {
    const AudioClip a = levelClip(12000, 100000);
    const AudioClip b = levelClip(9000, 100000);
    const AudioClip tiny = levelClip(12000, 40);

    {   // a live voice, a loop the cap holds silent, a finished voice and a removed one
        AudioMixer mixer(48000, 1);
        CHECK_MSG(!mixer.IsReadingClip(a), "no voice, no reader");
        const auto live = mixer.Add(a, capVoice(1.0f, 128));
        CHECK_MSG(mixer.IsReadingClip(a) && !mixer.IsReadingClip(b), "a voice reads ITS clip and no other");
        mixer.Remove(live);
        CHECK_MSG(!mixer.IsReadingClip(a), "a removed voice reads nothing");

        mixer.SetMaxVoices(1);
        (void)mixer.Add(b, capVoice(1.0f, 200, true));
        (void)mixer.Add(a, capVoice(1.0f, 100, true));   // refused a slot: a loop is held silent, not dropped
        CHECK_EQ(mixer.Stats().virtualVoices, 1u);
        CHECK_MSG(mixer.IsReadingClip(a), "a loop the cap holds silent still reads its clip (its cursor moves over it)");

        AudioMixer ender(48000, 1);
        (void)ender.Add(tiny, capVoice(1.0f, 128));
        CHECK(ender.IsReadingClip(tiny));
        oneBlock(ender, 60);
        CHECK_MSG(!ender.IsReadingClip(tiny), "a one-shot that has rendered its last frame reads nothing, reaped or not");
    }
    {   // a voice the cap took the place of: it reads its clip until the fade is over, and nobody holds its id
        AudioMixer mixer(48000, 1);
        mixer.SetMaxVoices(1);
        const auto victim = mixer.Add(a, capVoice(1.0f, 100));
        oneBlock(mixer, 10);
        const auto taker = mixer.Add(b, capVoice(1.0f, 200));
        CHECK(taker != AudioMixer::kInvalidVoice);
        CHECK_EQ(mixer.Stats().fading, 1u);
        CHECK_MSG(!mixer.IsPlaying(victim) && mixer.PositionOf(victim) < 0.0, "the stolen voice is out of reach of every call that takes its id");
        CHECK_MSG(mixer.IsReadingClip(a), "and it is reading its clip nonetheless: that is what makes the clip undroppable");
        CHECK_MSG(mixer.IsReadingClip(b), "(the voice that took its place reads the other clip)");

        CHECK_EQ(mixer.DropFadingVoicesReading(b), size_t{0});
        CHECK_MSG(mixer.Stats().fading == 1u && mixer.IsReadingClip(a), "dropping the fading voices of ANOTHER clip leaves it");
        CHECK_EQ(mixer.DropFadingVoicesReading(a), size_t{1});
        CHECK_MSG(mixer.Stats().fading == 0u, "dropping the fading voices of its clip takes it out at once");
        CHECK_MSG(!mixer.IsReadingClip(a), "and nothing reads the clip any more: it can be freed");
        CHECK_MSG(mixer.IsReadingClip(b) && mixer.IsPlaying(taker) && mixer.Stats().voices == 1u, "the voice that took its place is untouched");
        CHECK_EQ(mixer.DropFadingVoicesReading(a), size_t{0});
        // What it renders afterwards is the taker alone, which is what the fade's end would have left.
        const std::vector<float> out = oneBlock(mixer, 256);
        const float expected = levelOf(9000);   // a one-channel mixer: no side gains
        CHECK_MSG(std::fabs(out[0] - expected) < 1e-6f && std::fabs(out[100] - expected) < 1e-6f,
                  "from the first frame after the drop the output is the taker's level and nothing of the victim (a fade would still be adding it)");
    }
    {   // a voice a caller holds is not a fading one: Drop does not take it, and the clip stays read
        AudioMixer mixer(48000, 1);
        const auto held = mixer.Add(a, capVoice(1.0f, 128));
        CHECK_EQ(mixer.DropFadingVoicesReading(a), size_t{0});
        CHECK_MSG(mixer.IsPlaying(held) && mixer.IsReadingClip(a), "a live voice outlives a Drop: ending it is its owner's Remove");
    }
    {   // two voices fading under one clip, and one under another
        AudioMixer mixer(48000, 1);
        mixer.SetMaxVoices(2);
        (void)mixer.Add(a, capVoice(1.0f, 100));
        (void)mixer.Add(a, capVoice(1.0f, 101));
        oneBlock(mixer, 10);
        (void)mixer.Add(b, capVoice(1.0f, 200));
        (void)mixer.Add(b, capVoice(1.0f, 201));
        CHECK_EQ(mixer.Stats().fading, 2u);
        CHECK_EQ(mixer.DropFadingVoicesReading(a), size_t{2});
        CHECK_EQ(mixer.Stats().fading, 0u);
    }
}

// An empty or invalid clip is refused by the mixer itself, and says so; a caller that passes no status pointer gets the same refusal.
static void testAnInvalidOrEmptyClipIsRefusedAndSaysSo() {
    AudioMixer mixer(48000, 2);
    const AudioClip invalid;
    AudioPlayStatus status = AudioPlayStatus::Started;
    CHECK(mixer.Add(invalid, AudioPlayParams{}, &status) == AudioMixer::kInvalidVoice);
    CHECK_MSG(status == AudioPlayStatus::Refused, "an invalid clip is Refused, not Started");
    CHECK(mixer.Add(invalid, AudioPlayParams{}) == AudioMixer::kInvalidVoice);
    CHECK_EQ(mixer.VoiceCount(), size_t{0});

    const AudioClip good = levelClip(12000, 100);
    status = AudioPlayStatus::Refused;
    CHECK(mixer.Add(good, AudioPlayParams{}, &status) != AudioMixer::kInvalidVoice);
    CHECK_MSG(status == AudioPlayStatus::Started, "and a good clip resets it to Started");
}

static void testAStolenOneShotFadesOutInsteadOfClicking() {
    const AudioClip clip = levelClip(12000, 100000);   // low enough that two of them do not reach the clamp
    const float s = levelOf(12000);
    AudioMixer mixer(48000, 1);
    mixer.SetMaxVoices(1);
    const auto victim = mixer.Add(clip, capVoice(1.0f, 128));
    oneBlock(mixer, 32);
    AudioPlayStatus status = AudioPlayStatus::Refused;
    const auto n = mixer.Add(clip, capVoice(1.0f, 128, false, AudioGroups::Ui), &status);
    CHECK(status == AudioPlayStatus::Started);
    // The newcomer at once, at its own volume; the victim is not in the mixer's API any more, and fades out under it.
    CHECK(n != AudioMixer::kInvalidVoice);
    CHECK_MSG(!mixer.IsPlaying(victim) && mixer.PositionOf(victim) == -1.0, "the victim is gone as far as every call is concerned, at once");
    CHECK_EQ(mixer.VoiceCount(), size_t{1});
    std::vector<float> out(300, 0.0f);
    mixer.Mix(out.data(), 300);
    // Mono output: one frame is one float. The newcomer is a constant s; the victim adds a straight line from s to 0.
    CHECK_MSG(out[0] == s + s, "frame 0 still has the victim at its old level: no click");
    CHECK(std::abs(out[64] - (s + s * 0.5f)) < 1e-6f);
    CHECK_MSG(out[128] == s && out[299] == s, "and 128 frames on it is gone");
    float steepest = 0.0f;
    for (size_t i = 1; i < out.size(); ++i) steepest = std::max(steepest, std::abs(out[i] - out[i - 1]));
    CHECK_MSG(steepest <= s / 128.0f * 1.001f, "no step bigger than the ramp's slope");
    CHECK_EQ(mixer.Stats().voices, 1u);

    // A victim that was never heard has nothing to fade: it is simply gone.
    AudioMixer fresh(48000, 1);
    fresh.SetMaxVoices(1);
    fresh.Add(clip, capVoice(1.0f, 128));
    fresh.Add(clip, capVoice(1.0f, 128));
    std::vector<float> first(4, 0.0f);
    fresh.Mix(first.data(), 4);
    CHECK_MSG(first[0] == s, "a stolen voice that had not been mixed leaves no trace");
}

// ---- S10: the cases the mutation sweep asked for ---------------------------------------------------------------
//
// Each is a defect that no earlier case failed (docs/planning/2026-12-12-s10-mutants/README.md names it by id).

static void testAPanOutOfRangeIsTheNearestEndAtAddAndAtSet() {
    const AudioClip clip = levelClip(12000, 4000);
    for (const float wild : {2.0f, 7.5f, -3.0f, -100.0f}) {
        const float edge = wild > 0.0f ? 1.0f : -1.0f;
        AudioMixer wildMixer(48000, 2);
        AudioMixer edgeMixer(48000, 2);
        AudioPlayParams a;
        a.volume = 0.8f;
        a.pan = wild;
        AudioPlayParams b = a;
        b.pan = edge;
        wildMixer.Add(clip, a);
        edgeMixer.Add(clip, b);
        CHECK_MSG(sameBits(render(wildMixer, 200, {64, 136}), render(edgeMixer, 200, {64, 136})),
                  "a pan of " + std::to_string(wild) + " at Add is a pan of " + std::to_string(edge) + ", to the bit (a square root of a negative number is not a side)");
    }
    // The same through SetParameters, after a block was heard, so that the sides ramp.
    AudioMixer wildMixer(48000, 2);
    AudioMixer edgeMixer(48000, 2);
    AudioPlayParams params;
    params.volume = 0.8f;
    const auto w = wildMixer.Add(clip, params);
    const auto e = edgeMixer.Add(clip, params);
    render(wildMixer, 32, {32});
    render(edgeMixer, 32, {32});
    wildMixer.SetParameters(w, 0.8f, 1.0f, 5.0f);
    edgeMixer.SetParameters(e, 0.8f, 1.0f, 1.0f);
    CHECK_MSG(sameBits(render(wildMixer, 300, {100, 200}), render(edgeMixer, 300, {100, 200})), "and a pan of 5 given to SetParameters is a pan of 1");
}

static void testTheCapsFadesAreStraightRampsInBothDirections() {
    const AudioClip clip = levelClip(12000, 200000);
    const float s = levelOf(12000);
    AudioMixer mixer(48000, 1);
    mixer.SetMaxVoices(1);
    const auto first = mixer.Add(clip, capVoice(1.0f, 128, true));
    oneBlock(mixer, 32);
    const auto second = mixer.Add(clip, capVoice(1.0f, 200, true));   // more important: it takes the slot, and the first loop is held
    CHECK(second != AudioMixer::kInvalidVoice && mixer.Stats().virtualised == 1);
    std::vector<float> out(300, 0.0f);
    mixer.Mix(out.data(), 300);
    bool down = true;
    for (size_t i = 0; i < out.size(); ++i) down = down && std::abs(out[i] - (s + s * rampValue(1.0f, 0.0f, static_cast<uint32_t>(i)))) < 1e-6f;
    CHECK_MSG(down, "a loop the cap silences fades out on a straight line over 128 frames under the voice that took its slot");

    mixer.Remove(second);
    std::vector<float> back(300, 0.0f);
    mixer.Mix(back.data(), 300);
    bool up = true;
    for (size_t i = 0; i < back.size(); ++i) up = up && std::abs(back[i] - s * rampValue(0.0f, 1.0f, static_cast<uint32_t>(i))) < 1e-6f;
    CHECK_MSG(up && mixer.IsPlaying(first), "and when a slot frees it comes back on a straight line over 128 frames, from silence: no step either way");
}

static void testOnlyVoicesThatCanBeHeardHoldASlotOfTheCap() {
    const AudioClip clip = levelClip(1000, 50000);
    const AudioClip tiny = levelClip(1000, 4);
    AudioPlayStatus status = AudioPlayStatus::Refused;

    // Voices at volume zero hold none: with a cap of two, two silent loops and a third that is heard take nothing from anyone.
    {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(2);
        mixer.Add(clip, capVoice(0.0f, 128, true));
        mixer.Add(clip, capVoice(0.0f, 128, true));
        const auto heard = mixer.Add(clip, capVoice(0.5f, 128, true), &status);
        const AudioStats stats = mixer.Stats();
        CHECK_MSG(heard != AudioMixer::kInvalidVoice && status == AudioPlayStatus::Started && stats.virtualised == 0 && stats.stolen == 0,
                  "two voices at volume zero hold no slot: the third is heard and nothing was silenced");
    }
    // Voices that have finished hold none, reaped or not.
    {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(2);
        mixer.Add(tiny, capVoice(0.5f, 128));
        mixer.Add(tiny, capVoice(0.5f, 128));
        oneBlock(mixer, 8);   // both have rendered their last frame; nobody has removed them
        const auto next = mixer.Add(clip, capVoice(0.5f, 128), &status);
        const AudioStats stats = mixer.Stats();
        CHECK_MSG(next != AudioMixer::kInvalidVoice && status == AudioPlayStatus::Started && stats.stolen == 0 && stats.refused == 0,
                  "two finished one-shots that are still in the list hold no slot: nothing was taken from");
    }
    // A voice fading out under its replacement holds none.
    {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(3);
        mixer.Add(clip, capVoice(0.5f, 128));
        const auto b = mixer.Add(clip, capVoice(0.5f, 128));
        mixer.Add(clip, capVoice(0.5f, 128));
        oneBlock(mixer, 8);
        mixer.Add(clip, capVoice(0.5f, 200));   // takes the first one's place; the first fades out
        CHECK_EQ(mixer.Stats().stolen, uint64_t{1});
        mixer.Remove(b);                        // so of the four, two are heard and one fades: there is a free slot
        const auto next = mixer.Add(clip, capVoice(0.5f, 128), &status);
        const AudioStats stats = mixer.Stats();
        CHECK_MSG(next != AudioMixer::kInvalidVoice && status == AudioPlayStatus::Started && stats.stolen == 1 && stats.refused == 0,
                  "the voice that is fading out holds no slot: the newcomer takes the free one and nothing more is taken");
    }
}

static void testAVoiceTheCapTookIsOutOfReachAndItsFadeDoesNotDependOnTheBlocks() {
    const AudioClip clip = levelClip(12000, 100000);
    auto build = [&](AudioMixer& mixer, bool poke) {
        mixer.SetMaxVoices(1);
        const auto victim = mixer.Add(clip, capVoice(1.0f, 128));
        oneBlock(mixer, 32);
        mixer.Add(clip, capVoice(1.0f, 128, false, AudioGroups::Ui));
        if (poke) {
            // Every call a caller can make with the id it was given: none of them reaches the voice that is fading out.
            mixer.SetParameters(victim, 1.0f, 2.0f, 1.0f);
            mixer.Remove(victim);
        }
        return victim;
    };
    AudioMixer plain(48000, 2);
    AudioMixer poked(48000, 2);
    const auto victim = build(plain, false);
    build(poked, true);
    CHECK_MSG(!poked.IsPlaying(victim) && poked.PositionOf(victim) == -1.0 && poked.VoiceCount() == 1u, "the voice the cap took is gone as far as every call is concerned");
    CHECK_MSG(sameBits(render(plain, 400, {400}), render(poked, 400, {400})),
              "a SetParameters or a Remove with its id changes nothing: it fades out exactly as it would have");

    // And the fade is the same frames whatever the blocks: a voice swept at the first block would be cut at frame 1.
    AudioMixer whole(48000, 2);
    AudioMixer pieces(48000, 2);
    build(whole, false);
    build(pieces, false);
    CHECK_MSG(sameBits(render(whole, 400, {400}), render(pieces, 400, {1, 17, 3, 50, 64, 37, 128})), "a fade that straddles blocks is the same bits as one rendered in a single block");
}

static void testAFreedSlotGoesToTheBestRankedHeldLoopThatCanBeHeard() {
    const AudioClip a = levelClip(9000, 100000);
    const AudioClip b = levelClip(5000, 100000);
    const AudioClip c = levelClip(7000, 100000);
    AudioMixer mixer(48000, 2);
    mixer.SetMaxVoices(1);
    const auto holder = mixer.Add(a, capVoice(0.5f, 250, true));
    mixer.Add(a, capVoice(0.4f, 200, true));   // the older of two equals: clip a
    mixer.Add(b, capVoice(0.4f, 200, true));   // the newer: clip b, so that which of them is heard is in the number
    const auto silent = mixer.Add(c, capVoice(0.5f, 220, true));   // the most important of the held, and then turned to nothing
    oneBlock(mixer, 8);
    mixer.SetParameters(silent, 0.0f, 1.0f, 0.0f);
    oneBlock(mixer, 8);
    mixer.Remove(holder);
    const std::vector<float> out = oneBlock(mixer, 300);
    CHECK_MSG(std::abs(out[2 * 299] - (levelOf(9000) * leftSide(0.0f)) * 0.4f) < 1e-6f,
              "the freed slot goes to the older of two equal loops, and not to a more important one that has gone silent (it could not use it)");
    // The silent one was not handed the slot either, so turning it up again does not make a second voice under a cap of one.
    mixer.SetParameters(silent, 0.5f, 1.0f, 0.0f);
    oneBlock(mixer, 8);
    const std::vector<float> later = oneBlock(mixer, 300);
    CHECK_MSG(std::abs(later[2 * 299] - (levelOf(9000) * leftSide(0.0f)) * 0.4f) < 1e-6f && mixer.Stats().virtualVoices == 2,
              "and turning that loop up again does not take a second slot: it is still held, with the other equal");
}

static void testASlotAFreeingCallMakesIsGivenAtOnce() {
    const AudioClip a = levelClip(9000, 100000);
    const AudioClip b = levelClip(5000, 100000);
    const float sa = levelOf(9000) * leftSide(0.0f);
    const float sb = levelOf(5000) * leftSide(0.0f);
    const auto within = [](float x, float y) { return std::abs(x - y) < 1e-6f; };

    // (1) the loop that held the slot is turned to nothing: the held loop's ramp starts at the next frame, not one block later.
    {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(1);
        const auto holder = mixer.Add(a, capVoice(0.5f, 128, true));
        mixer.Add(b, capVoice(0.4f, 10, true));
        oneBlock(mixer, 8);
        mixer.SetParameters(holder, 0.0f, 1.0f, 0.0f);
        const std::vector<float> out = oneBlock(mixer, 128);
        bool ok = true;
        for (uint32_t i = 0; i < 128; ++i) ok = ok && within(out[2 * i], sa * 0.5f * rampValue(1.0f, 0.0f, i) + sb * 0.4f * rampValue(0.0f, 1.0f, i));
        CHECK_MSG(ok, "SetParameters to volume zero gives the slot to a held loop at once");
    }
    // (2) the slot's group is taken to zero.
    {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(1);
        mixer.Add(a, capVoice(0.5f, 128, true, AudioGroups::Music));
        mixer.Add(b, capVoice(0.4f, 10, true, AudioGroups::Sfx));
        oneBlock(mixer, 8);
        mixer.SetGroupGain(AudioGroups::Music, 0.0f);
        const std::vector<float> out = oneBlock(mixer, 128);
        bool ok = true;
        for (uint32_t i = 0; i < 128; ++i) ok = ok && within(out[2 * i], sa * 0.5f * rampValue(1.0f, 0.0f, i) + sb * 0.4f * rampValue(0.0f, 1.0f, i));
        CHECK_MSG(ok, "SetGroupGain to zero gives the slot to a held loop at once");
    }
    // (3) the cap is raised.
    {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(1);
        mixer.Add(a, capVoice(0.5f, 128, true));
        mixer.Add(b, capVoice(0.4f, 10, true));
        oneBlock(mixer, 8);
        mixer.SetMaxVoices(2);
        const std::vector<float> out = oneBlock(mixer, 128);
        bool ok = true;
        for (uint32_t i = 0; i < 128; ++i) ok = ok && within(out[2 * i], sa * 0.5f + sb * 0.4f * rampValue(0.0f, 1.0f, i));
        CHECK_MSG(ok, "SetMaxVoices gives the new slot to a held loop at once");
    }
    // (4) the one-shot that held the slot ends: the held loop comes back from the block after the one that ended it.
    {
        const AudioClip shortClip = levelClip(9000, 200);
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(1);
        mixer.Add(shortClip, capVoice(0.5f, 128));
        mixer.Add(b, capVoice(0.4f, 10, true));
        oneBlock(mixer, 200);   // the last frame of the one-shot
        const std::vector<float> out = oneBlock(mixer, 128);
        bool ok = true;
        for (uint32_t i = 0; i < 128; ++i) ok = ok && within(out[2 * i], sb * 0.4f * rampValue(0.0f, 1.0f, i));
        CHECK_MSG(ok, "a one-shot that ends in a block gives its slot to a held loop at the end of that block");
    }
}

// ---- What a mixer says about itself (S34) ------------------------------------------------------------------
//
// The meters, the mix time and the voice table a debug panel reads. They are all computed from the output the mixer
// wrote, or copied from its state, so the numbers below come from the returned buffer and the calls this file made.

static void testTheMasterMeterReadsWhatTheReturnedBufferHolds() {
    const AudioClip saw = sawClip16(4000);
    const AudioClip level = levelClip(12000, 4000);
    AudioMixer mixer(48000, 2);
    mixer.Add(saw, capVoice(0.9f, 128));
    AudioPlayParams sided = capVoice(0.5f, 128);
    sided.pan = 0.7f;   // the two channels must not read the same number
    mixer.Add(level, sided);

    float highest[2] = {0.0f, 0.0f};
    for (const size_t frames : {size_t{480}, size_t{64}, size_t{300}}) {
        std::vector<float> out(frames * 2, 0.0f);
        mixer.Mix(out.data(), frames);
        float blockPeak[2] = {0.0f, 0.0f};
        double squares[2] = {0.0, 0.0};
        for (size_t f = 0; f < frames; ++f) {
            for (size_t ch = 0; ch < 2; ++ch) {
                const float v = out[2 * f + ch];
                blockPeak[ch] = std::max(blockPeak[ch], std::abs(v));
                squares[ch] += static_cast<double>(v) * static_cast<double>(v);
            }
        }
        AudioMixerSnapshot snapshot;
        CHECK(mixer.TrySnapshot(snapshot));
        for (size_t ch = 0; ch < 2; ++ch) {
            highest[ch] = std::max(highest[ch], blockPeak[ch]);
            CHECK_MSG(snapshot.master.peak[ch] == blockPeak[ch], "the peak is the largest sample of this block, after the clamp");
            CHECK_NEAR(snapshot.master.rms[ch], static_cast<float>(std::sqrt(squares[ch] / static_cast<double>(frames))));
            CHECK_MSG(snapshot.master.highest[ch] == highest[ch], "highest is the largest peak since the mixer was made");
        }
        CHECK_MSG(blockPeak[0] != blockPeak[1], "the case would not notice a channel copied to the other");
    }
}

static void testTheMeterReadsExactlyOneAtFullScaleAndZeroForNotANumber() {
    {   // Two voices at full scale sum to 2.0 and the output is clamped to 1.0: the meter is of the output.
        const AudioClip full = constantClip(1000, 1.0f, 1);
        AudioMixer mixer(48000, 1);
        mixer.Add(full, false, 1.0f, 1.0f);
        mixer.Add(full, false, 1.0f, 1.0f);
        std::vector<float> out(128, 0.0f);
        mixer.Mix(out.data(), 128);
        AudioMixerSnapshot snapshot;
        CHECK(mixer.TrySnapshot(snapshot));
        CHECK_MSG(snapshot.master.peak[0] == 1.0f, "a clipped mix peaks at exactly 1.0, never above it");
        CHECK_MSG(snapshot.master.highest[0] == 1.0f, "and so does the highest seen");
        CHECK_NEAR(snapshot.master.rms[0], 1.0f);
        CHECK_MSG(snapshot.master.peak[1] == 0.0f && snapshot.master.rms[1] == 0.0f, "a mono mixer has no second channel to meter");
    }
    {   // A NaN sample is silence in the output (the clamp's rule), and the meter reads that.
        AudioClip clip;
        clip.channels = 1;
        clip.sampleRate = 48000;
        clip.bitsPerSample = 32;
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float samples[] = {nan, nan, nan, nan};
        clip.pcm.resize(sizeof(samples));
        std::memcpy(clip.pcm.data(), samples, sizeof(samples));
        AudioMixer mixer(48000, 1);
        mixer.Add(clip, false, 1.0f, 1.0f);
        std::vector<float> out(4, 0.5f);
        mixer.Mix(out.data(), 4);
        AudioMixerSnapshot snapshot;
        CHECK(mixer.TrySnapshot(snapshot));
        CHECK_MSG(snapshot.master.peak[0] == 0.0f && snapshot.master.rms[0] == 0.0f, "a NaN never reaches the meter");
    }
}

static void testTheMeterReadsZeroOnceNothingPlaysAndHighestStays() {
    const AudioClip clip = levelClip(16000, 100);
    AudioMixer mixer(48000, 2);
    const auto voice = mixer.Add(clip, capVoice(1.0f, 128));
    oneBlock(mixer, 100);   // renders the whole one-shot
    AudioMixerSnapshot played;
    CHECK(mixer.TrySnapshot(played));
    CHECK(played.master.peak[0] > 0.0f && played.master.rms[0] > 0.0f);

    oneBlock(mixer, 64);   // the finished voice is still in the list (nobody reaped it) and renders nothing
    AudioMixerSnapshot ended;
    CHECK(mixer.TrySnapshot(ended));
    CHECK_MSG(ended.master.peak[0] == 0.0f && ended.master.rms[0] == 0.0f, "a block of silence reads zero");
    CHECK_MSG(ended.master.highest[0] == played.master.highest[0], "the highest peak stays");

    // With no voice at all the mix returns early, and the meter must still read this block and not the last one.
    const auto other = mixer.Add(clip, capVoice(1.0f, 128));
    oneBlock(mixer, 8);
    mixer.Remove(voice);
    mixer.Remove(other);
    AudioMixerSnapshot before;
    CHECK(mixer.TrySnapshot(before));
    CHECK_MSG(before.master.peak[0] > 0.0f, "precondition: the meter reads the block that was just mixed");
    oneBlock(mixer, 8);
    AudioMixerSnapshot empty;
    CHECK(mixer.TrySnapshot(empty));
    CHECK_MSG(empty.master.peak[0] == 0.0f && empty.master.peak[1] == 0.0f && empty.master.rms[0] == 0.0f && empty.master.rms[1] == 0.0f,
              "an empty mixer's block reads zero");
    CHECK_MSG(empty.master.highest[0] == before.master.highest[0], "the highest peak stays");
}

// The clock the mix time is read from in this case: each call hands out the next of the times the test chose.
static std::vector<uint64_t> g_mixClockTimes;
static size_t g_mixClockNext = 0;
static uint64_t scriptedMixClock() {
    return g_mixClockNext < g_mixClockTimes.size() ? g_mixClockTimes[g_mixClockNext++] : uint64_t{0};
}

static void testTheMixCostIsWhatTheClockSays() {
    g_mixClockTimes = {1000, 1500, 2000, 2100, 3000, 3900, 4000, 4050};
    g_mixClockNext = 0;
    const AudioClip clip = levelClip(9000, 48000);
    AudioMixer mixer(48000, 2);
    AudioMixerSnapshot snapshot;
    CHECK(mixer.TrySnapshot(snapshot));
    CHECK(snapshot.cost.blocks == 0 && snapshot.cost.frames == 0 && snapshot.cost.totalNanos == 0 && snapshot.cost.maxNanos == 0);
    mixer.SetClockForTest(&scriptedMixClock);
    mixer.Add(clip, true, 0.5f, 1.0f);
    oneBlock(mixer, 64);
    oneBlock(mixer, 32);
    oneBlock(mixer, 128);
    CHECK(mixer.TrySnapshot(snapshot));
    CHECK_EQ(snapshot.cost.blocks, uint64_t{3});
    CHECK_EQ(snapshot.cost.frames, uint64_t{224});
    CHECK_EQ(snapshot.cost.lastNanos, uint64_t{900});
    CHECK_EQ(snapshot.cost.maxNanos, uint64_t{900});
    CHECK_EQ(snapshot.cost.totalNanos, uint64_t{1500});

    // Nothing to write into, or nothing to write: nothing is counted.
    std::vector<float> out(8, 0.0f);
    mixer.Mix(out.data(), 0);
    mixer.Mix(nullptr, 64);
    CHECK(mixer.TrySnapshot(snapshot));
    CHECK_EQ(snapshot.cost.blocks, uint64_t{3});
    CHECK_EQ(snapshot.cost.frames, uint64_t{224});
    CHECK_EQ(snapshot.cost.totalNanos, uint64_t{1500});

    oneBlock(mixer, 16);   // a faster block: the last one changes and the maximum stays
    CHECK(mixer.TrySnapshot(snapshot));
    CHECK_EQ(snapshot.cost.lastNanos, uint64_t{50});
    CHECK_EQ(snapshot.cost.maxNanos, uint64_t{900});
    CHECK_EQ(snapshot.cost.blocks, uint64_t{4});

    // nullptr restores the machine's own clock, which only ever goes forward.
    mixer.SetClockForTest(nullptr);
    oneBlock(mixer, 16);
    CHECK(mixer.TrySnapshot(snapshot));
    CHECK_EQ(snapshot.cost.blocks, uint64_t{5});
    CHECK_MSG(snapshot.cost.totalNanos >= 1550 && snapshot.cost.lastNanos < 1'000'000'000ull, "the real clock is read after the test clock is taken away");
}

static void testASnapshotListsTheVoicesAsTheyAre() {
    const AudioClip longClip = levelClip(8000, 48000);             // 1 s at 48000 Hz
    const AudioClip halfRate = levelClip(8000, 12000, 24000);      // 0.5 s at 24000 Hz
    AudioMixer mixer(48000, 2);
    CHECK_EQ(mixer.Channels(), uint16_t{2});

    AudioPlayParams music = capVoice(0.5f, 200, true, AudioGroups::Music);
    music.pan = -1.0f;
    const auto a = mixer.Add(longClip, music);
    AudioPlayParams fast = capVoice(0.8f, 128, false, AudioGroups::Sfx);
    fast.pitch = 2.0f;
    const auto b = mixer.Add(halfRate, fast);
    oneBlock(mixer, 480);
    mixer.SetGroupGain(AudioGroups::Sfx, 0.25f);

    AudioMixerSnapshot snapshot;
    CHECK(mixer.TrySnapshot(snapshot));
    CHECK_EQ(snapshot.voices.size(), size_t{2});
    if (snapshot.voices.size() != 2) return;
    const AudioVoiceRow& first = snapshot.voices[0];
    const AudioVoiceRow& second = snapshot.voices[1];
    CHECK_MSG(first.id == a && second.id == b, "rows are in id order");
    CHECK(first.group == AudioGroups::Music && first.priority == 200 && first.loop && !first.paused && !first.isVirtual);
    CHECK(second.group == AudioGroups::Sfx && second.priority == 128 && !second.loop && !second.paused && !second.isVirtual);
    CHECK_NEAR(first.volume, 0.5f);
    CHECK_NEAR(first.left, leftSide(-1.0f));
    CHECK_NEAR(first.right, rightSide(-1.0f));
    CHECK_NEAR(second.volume, 0.8f);
    CHECK_NEAR(second.left, leftSide(0.0f));
    CHECK_NEAR(second.right, rightSide(0.0f));
    CHECK_NEAR(first.pitch, 1.0f);
    CHECK_NEAR(second.pitch, 2.0f);   // step 1.0 source frame a frame of a 24000 Hz clip in a 48000 Hz mixer
    CHECK(std::abs(first.positionSeconds - 0.01) < 1e-9);
    CHECK(std::abs(second.positionSeconds - 0.02) < 1e-9);
    CHECK(std::abs(first.durationSeconds - 1.0) < 1e-9);
    CHECK(std::abs(second.durationSeconds - 0.5) < 1e-9);
    CHECK_NEAR(snapshot.groupGain[AudioGroups::Sfx], 0.25f);
    CHECK_NEAR(snapshot.groupGain[AudioGroups::Music], 1.0f);
    CHECK(!snapshot.groupPaused[AudioGroups::Music]);
    CHECK_EQ(snapshot.stats.voices, 2u);
    CHECK_EQ(snapshot.stats.peakVoices, 2u);

    // A paused group and a paused voice read paused; a voice of another group does not.
    mixer.SetGroupPaused(AudioGroups::Music, true, 0.0f);
    oneBlock(mixer, 8);
    CHECK(mixer.TrySnapshot(snapshot));
    CHECK_MSG(snapshot.groupPaused[AudioGroups::Music] && snapshot.voices[0].paused && !snapshot.voices[1].paused, "a voice of a paused group reads paused");
    mixer.SetGroupPaused(AudioGroups::Music, false, 0.0f);
    mixer.Pause(b);
    oneBlock(mixer, 256);
    CHECK(mixer.TrySnapshot(snapshot));
    CHECK_MSG(!snapshot.voices[0].paused && snapshot.voices[1].paused, "a voice paused on its own reads paused");
    mixer.Resume(b);
    mixer.SetGroupPaused(AudioGroups::Master, true, 0.0f);
    oneBlock(mixer, 8);
    CHECK(mixer.TrySnapshot(snapshot));
    CHECK_MSG(snapshot.voices[0].paused && snapshot.voices[1].paused && snapshot.groupPaused[AudioGroups::Master], "Master's pause pauses everything");

    // A voice at volume zero is virtual, and so is one the cap holds silent.
    AudioMixer capped(48000, 2);
    capped.SetMaxVoices(1);
    const auto loud = capped.Add(longClip, capVoice(0.5f, 200, true));
    const auto held = capped.Add(longClip, capVoice(0.4f, 10, true));
    const auto silent = capped.Add(longClip, capVoice(0.0f, 128, true));
    AudioMixerSnapshot capSnapshot;
    CHECK(capped.TrySnapshot(capSnapshot));
    CHECK_EQ(capSnapshot.voices.size(), size_t{3});
    if (capSnapshot.voices.size() == 3) {
        CHECK(capSnapshot.voices[0].id == loud && !capSnapshot.voices[0].isVirtual);
        CHECK_MSG(capSnapshot.voices[1].id == held && capSnapshot.voices[1].isVirtual, "a voice the cap holds silent is virtual");
        CHECK_MSG(capSnapshot.voices[2].id == silent && capSnapshot.voices[2].isVirtual, "a voice at volume zero is virtual");
    }

    // A one-shot the cap took the place of is fading out: it is not a voice any caller has, and it is not listed. A finished one is not listed either.
    AudioMixer stealing(48000, 2);
    stealing.SetMaxVoices(1);
    const auto old = stealing.Add(longClip, capVoice(0.5f, 128));
    oneBlock(stealing, 8);
    const auto newer = stealing.Add(longClip, capVoice(0.5f, 200));
    AudioMixerSnapshot stolen;
    CHECK(stealing.TrySnapshot(stolen));
    CHECK_EQ(stolen.voices.size(), size_t{1});
    if (stolen.voices.size() == 1) CHECK_MSG(stolen.voices[0].id == newer && stolen.voices[0].id != old, "the stolen voice is left out");
    const AudioClip tiny = levelClip(100, 16);
    AudioMixer finishing(48000, 2);
    finishing.Add(tiny, capVoice(0.5f, 128));
    oneBlock(finishing, 64);
    AudioMixerSnapshot done;
    CHECK(finishing.TrySnapshot(done));
    CHECK_MSG(done.voices.empty(), "a finished voice is left out");
}

static void testASnapshotNeverWaitsForTheMix() {
    const AudioClip clip = levelClip(8000, 48000);
    AudioMixer mixer(48000, 2);
    mixer.Add(clip, true, 0.5f, 1.0f);

    std::atomic<int> answer{-1};   // -1 no answer yet, 0 refused, 1 given
    AudioMixerSnapshot seen;
    seen.stats.voices = 777;
    seen.voices.push_back(AudioVoiceRow{});
    seen.voices[0].id = 42;
    AudioMixerSnapshot fresh;
    std::thread asker;
    bool answeredWhileMixing = false;
    mixer.SetBlockProbeForTest([&] {
        if (asker.joinable()) return;
        asker = std::thread([&] {
            AudioMixerSnapshot other;
            const bool untouched = !mixer.TrySnapshot(fresh);
            answer.store(mixer.TrySnapshot(seen) || !untouched ? 1 : 0);
        });
        for (int i = 0; i < 2000 && answer.load() < 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        answeredWhileMixing = answer.load() >= 0;
    });
    oneBlock(mixer, 64);
    if (asker.joinable()) asker.join();
    CHECK_MSG(answeredWhileMixing, "a snapshot asked for during a mix is answered during it: it never waits for the audio thread");
    CHECK_EQ(answer.load(), 0);
    CHECK_MSG(seen.stats.voices == 777 && seen.voices.size() == 1 && seen.voices[0].id == 42, "a refused snapshot leaves the caller's untouched");
    CHECK_MSG(fresh.voices.capacity() >= AudioVoiceLimits::kCeiling, "the room for every voice is made before the lock is tried, never while it is held");

    mixer.SetBlockProbeForTest(nullptr);
    AudioMixerSnapshot after;
    CHECK_MSG(mixer.TrySnapshot(after), "and once the mix is over it is given");
    CHECK_EQ(after.voices.size(), size_t{1});
}

// ---- WHAT THE FINAL STAGE CUTS (card HK17, step 1) ------------------------------------------------------------

// A 32-bit float clip of exactly these samples: a float WAV can hold any number, NaN and infinity included.
AudioClip floatClip(const std::vector<float>& samples, uint32_t rate = 48000) {
    AudioClip clip;
    clip.channels = 1;
    clip.sampleRate = rate;
    clip.bitsPerSample = 32;
    clip.pcm.resize(samples.size() * sizeof(float));
    std::memcpy(clip.pcm.data(), samples.data(), clip.pcm.size());
    return clip;
}

static void testTheOversTheFinalStageCutsAreCounted() {
    constexpr size_t N = 1000;
    const AudioClip clip = constantClip(N, 0.6f);
    // The sum of three, computed here: the 16-bit sample the clip holds, added in id order into a buffer of zeros.
    const float v = static_cast<float>(static_cast<int16_t>(0.6f * 32767.0f)) / 32768.0f;
    const float sum = ((0.0f + v) + v) + v;

    AudioMixer mixer(48000, 1);
    for (int i = 0; i < 3; ++i) mixer.Add(clip, true, 1.0f, 1.0f);
    CHECK_MSG(mixer.Stats().clippedSamples == 0 && mixer.Stats().peakBeforeClamp == 0.0f, "nothing is counted before anything is mixed");
    const std::vector<float> out = render(mixer, N, {256, 1, 37}, 1);
    const AudioStats stats = mixer.Stats();
    CHECK_EQ(stats.clippedSamples, uint64_t{N});
    CHECK_MSG(stats.peakBeforeClamp == sum, "the largest |sum| seen, got " + std::to_string(stats.peakBeforeClamp) + " want " + std::to_string(sum));
    CHECK_EQ(stats.nanSamples, uint64_t{0});
    CHECK_MSG(out[0] == 1.0f && out[N - 1] == 1.0f, "and what is heard is the cut, as before");

    // It is a count since the mixer was made: a second stretch adds to it, and voices ending takes nothing back.
    render(mixer, 100, {64}, 1);
    CHECK_EQ(mixer.Stats().clippedSamples, uint64_t{N + 100});

    // Both channels of a stereo frame count: each side is past full scale.
    AudioMixer stereo(48000, 2);
    for (int i = 0; i < 3; ++i) {
        AudioPlayParams params;
        params.loop = true;
        params.pan = -1.0f;   // the left side only, at full gain: the right is silent
        stereo.Add(clip, params);
    }
    render(stereo, 100, {100}, 2);
    CHECK_EQ(stereo.Stats().clippedSamples, uint64_t{100});
}

static void testExactlyFullScaleIsNotAnOverAndNotANumberIsCountedApart() {
    const AudioClip half = floatClip({0.5f, 0.5f, 0.5f, 0.5f});
    AudioMixer mixer(48000, 1);
    mixer.Add(half, false, 1.0f, 1.0f);
    mixer.Add(half, false, 1.0f, 1.0f);
    render(mixer, 4, {4}, 1);
    CHECK_MSG(mixer.Stats().clippedSamples == 0, "a sum of exactly 1.0 is not cut, so it is not an over");
    CHECK_MSG(mixer.Stats().peakBeforeClamp == 1.0f, "and is the peak");

    // The interpolator reads the frame after even at a step of exactly 1.0, so a NaN (and an infinity, whose difference times
    // zero is a NaN) spreads to the frame before it: each kind of sample gets a clip of its own.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const AudioClip broken = floatClip({nan, nan, nan});
    const AudioClip over = floatClip({-1.5f, -1.5f});
    AudioMixer counted(48000, 1);
    counted.Add(broken, false, 1.0f, 1.0f);
    render(counted, 3, {3}, 1);
    CHECK_EQ(counted.Stats().nanSamples, uint64_t{3});
    CHECK_MSG(counted.Stats().clippedSamples == 0 && counted.Stats().peakBeforeClamp == 0.0f, "a NaN is neither an over nor a peak");
    counted.Add(over, false, 1.0f, 1.0f);
    render(counted, 2, {2}, 1);
    CHECK_EQ(counted.Stats().clippedSamples, uint64_t{2});
    CHECK_MSG(counted.Stats().peakBeforeClamp == 1.5f && counted.Stats().nanSamples == 3, "the size of a negative over is its magnitude");

    // The sum can overflow to infinity even though no sample is one: that is an over, and the largest number there is.
    const AudioClip huge = floatClip({3e38f, 3e38f});
    AudioMixer overflowing(48000, 1);
    overflowing.Add(huge, false, 1.0f, 1.0f);
    overflowing.Add(huge, false, 1.0f, 1.0f);
    render(overflowing, 2, {2}, 1);
    CHECK_EQ(overflowing.Stats().clippedSamples, uint64_t{2});
    CHECK(overflowing.Stats().peakBeforeClamp == inf);
    CHECK_EQ(overflowing.Stats().nanSamples, uint64_t{0});
}

// ---- DUCKING (card HK17, step 2) ------------------------------------------------------------------------------
//
// Music at 0.5 in the Music group and speech at 0.2 in the Voice group, both constant float clips on a MONO mixer (so no pan), with every
// group gain 1: a frame is 0.5 * duck(frame) + 0.2 while the speech sounds, where duck is computed HERE as a straight line. The rule:
// depth 0.35, attack 480 frames, hold 960, release 1920.

constexpr float kMusic = 0.5f;
constexpr float kSpeech = 0.2f;
constexpr float kDepth = 0.35f;
constexpr uint32_t kAttack = 480, kHold = 960, kRelease = 1920;

AudioDuckRule musicUnderVoice() {
    AudioDuckRule rule;
    rule.sidechain = AudioGroups::Voice;
    rule.target = AudioGroups::Music;
    rule.gain = kDepth;
    rule.attackSeconds = 0.01f;    // 480 frames at 48 kHz
    rule.holdSeconds = 0.02f;      // 960
    rule.releaseSeconds = 0.04f;   // 1920
    return rule;
}

AudioPlayParams inGroup(uint8_t group, bool loop = false, float volume = 1.0f) {
    AudioPlayParams params;
    params.group = group;
    params.loop = loop;
    params.volume = volume;
    return params;
}

// A straight line from `from` to `to` over `length` frames, `frame` frames in.
float line(float from, float to, uint32_t frame, uint32_t length) {
    return frame >= length ? to : from + (to - from) * (static_cast<float>(frame) / static_cast<float>(length));
}

const AudioClip& musicClip() {
    static const AudioClip clip = floatClip(std::vector<float>(100000, kMusic));
    return clip;
}
const AudioClip& speechClip(size_t frames) {
    static std::map<size_t, AudioClip> clips;
    auto it = clips.find(frames);
    if (it == clips.end()) it = clips.emplace(frames, floatClip(std::vector<float>(frames, kSpeech))).first;
    return it->second;
}

// Renders `frames` more into `out` (mono), in the blocks given, cycled; the last block is cut to fit, so every call ends on a block boundary.
void renderOnto(AudioMixer& mixer, std::vector<float>& out, size_t frames, const std::vector<size_t>& blocks) {
    const std::vector<float> more = render(mixer, frames, blocks, 1);
    out.insert(out.end(), more.begin(), more.end());
}

// The speech line of 2000 frames starting at frame 4096, then silence: the whole timeline, segment by segment, so that the moments the
// decisions are made at (the line's start, its end, the hold's end) are block boundaries in every split.
std::vector<float> speechOverMusic(const std::vector<size_t>& blocks) {
    AudioMixer mixer(48000, 1);
    CHECK(mixer.SetDuck(0, musicUnderVoice()));
    mixer.Add(musicClip(), inGroup(AudioGroups::Music, true));
    std::vector<float> out;
    renderOnto(mixer, out, 4096, blocks);
    mixer.Add(speechClip(2000), inGroup(AudioGroups::Voice));
    renderOnto(mixer, out, 2000, blocks);
    renderOnto(mixer, out, kHold, blocks);
    renderOnto(mixer, out, kRelease + 1000, blocks);
    return out;
}

static void testTheMusicStepsBackForSpeechAndReturns() {
    const std::vector<float> out = speechOverMusic({1024});
    float worst = 0.0f;
    size_t wrongAt = 0;
    for (size_t f = 0; f < out.size(); ++f) {
        float want = kMusic;
        if (f >= 4096 && f < 6096) want = kMusic * line(1.0f, kDepth, static_cast<uint32_t>(f - 4096), kAttack) + kSpeech;
        else if (f >= 6096 && f < 6096 + kHold) want = kMusic * kDepth;
        else if (f >= 6096 + kHold) want = kMusic * line(kDepth, 1.0f, static_cast<uint32_t>(f - 6096 - kHold), kRelease);
        const float error = std::abs(out[f] - want);
        if (error > worst) { worst = error; wrongAt = f; }
    }
    CHECK_MSG(worst <= 1e-6f, "the duck, hold and release follow the formula: worst " + std::to_string(worst) + " at frame " + std::to_string(wrongAt));
    for (const std::vector<size_t>& blocks : {std::vector<size_t>{1}, std::vector<size_t>{4096}, std::vector<size_t>{333, 7, 64}}) {
        CHECK_MSG(sameBits(speechOverMusic(blocks), out), "the same bits whatever the blocks, first block " + std::to_string(blocks[0]));
    }
}

// A voice can only enter the mixer between blocks (Add waits for the block being mixed), so a sidechain that starts at once ducks from its own
// first frame. A DELAYED one is seen by the block its first frame falls in: ducked from that block's start, up to a block early and never late.
static void testADelayedSpeechLineDucksNoLaterThanItsFirstFrame() {
    const auto run = [](size_t block) {
        AudioMixer mixer(48000, 1);
        mixer.SetDuck(0, musicUnderVoice());
        mixer.Add(musicClip(), inGroup(AudioGroups::Music, true));
        AudioPlayParams speech = inGroup(AudioGroups::Voice);
        speech.startDelaySeconds = 1000.0f / 48000.0f;
        mixer.Add(speechClip(4000), speech);
        return render(mixer, 3000, {block}, 1);
    };
    const std::vector<float> exact = run(1);
    CHECK_MSG(exact[999] == kMusic, "frame by frame, nothing is ducked before the speech");
    CHECK_MSG(std::abs(exact[1000] - (kMusic + kSpeech)) <= 1e-6f, "the duck starts on the speech's first frame (at its ramp's start)");
    CHECK_MSG(std::abs(exact[1480] - (kMusic * kDepth + kSpeech)) <= 1e-6f, "and is at its depth 480 frames later");
    const std::vector<float> wide = run(4096);
    CHECK_MSG(std::abs(wide[500] - kMusic * line(1.0f, kDepth, 500, kAttack)) <= 1e-6f, "in one block the duck starts at the block's start, before the speech");
    CHECK_MSG(std::abs(wide[1000] - (kMusic * kDepth + kSpeech)) <= 1e-6f, "and is never late");
    const std::vector<float> odd = run(300);
    // The block [900, 1200) holds frame 1000: the duck starts at 900.
    CHECK_MSG(odd[899] == kMusic && std::abs(odd[1000] - (kMusic * line(1.0f, kDepth, 100, kAttack) + kSpeech)) <= 1e-6f,
              "in blocks of 300 it starts at the block's start, 900");
}

// The release is decided at a block start too: a line that ends inside a block is held from the next block start on.
static void testTheHoldIsCountedFromTheNextBlockStart() {
    AudioMixer mixer(48000, 1);
    mixer.SetDuck(0, musicUnderVoice());
    mixer.Add(musicClip(), inGroup(AudioGroups::Music, true));
    mixer.Add(speechClip(1500), inGroup(AudioGroups::Voice));
    const std::vector<float> out = render(mixer, 8000, {1000}, 1);
    // The line ends at frame 1500; the next block start is 2000, so the release begins at the first block start >= 2000 + 960, 3000.
    CHECK_MSG(out[2999] == kMusic * kDepth, "held until the block at 3000");
    CHECK_MSG(out[3001] > kMusic * kDepth, "and releasing from there");
}

static void testTwoLinesInsideTheHoldNeverLetTheMusicRise() {
    AudioMixer mixer(48000, 1);
    AudioDuckRule rule = musicUnderVoice();
    rule.holdSeconds = 0.3f;   // 14400 frames
    mixer.SetDuck(0, rule);
    mixer.Add(musicClip(), inGroup(AudioGroups::Music, true));
    mixer.Add(speechClip(4000), inGroup(AudioGroups::Voice));
    AudioPlayParams second = inGroup(AudioGroups::Voice);
    second.startDelaySeconds = (4000.0f + 4800.0f) / 48000.0f;   // 100 ms of silence between the two
    mixer.Add(speechClip(4000), second);
    const std::vector<float> out = render(mixer, 12800, {512}, 1);
    bool rose = false;
    for (size_t f = kAttack; f < 12800; ++f) {
        const bool speaking = f < 4000 || f >= 8800;
        if (std::abs(out[f] - (kMusic * kDepth + (speaking ? kSpeech : 0.0f))) > 1e-6f) rose = true;
    }
    CHECK_MSG(!rose, "the music stays down from the first line's attack to the end of the second, silence between included");
}

static void testAPausedOrAbsentSidechainDoesNotDuck() {
    // Pausing the sidechain's group releases the duck, and resuming ducks again.
    AudioMixer mixer(48000, 1);
    mixer.SetDuck(0, musicUnderVoice());
    mixer.Add(musicClip(), inGroup(AudioGroups::Music, true));
    const AudioMixer::VoiceId speech = mixer.Add(speechClip(50000), inGroup(AudioGroups::Voice, true));
    std::vector<float> out;
    renderOnto(mixer, out, 1000, {100});
    CHECK(std::abs(out.back() - (kMusic * kDepth + kSpeech)) <= 1e-6f);
    mixer.SetGroupPaused(AudioGroups::Voice, true, 0.0f);
    renderOnto(mixer, out, 4000, {100});
    CHECK_MSG(out.back() == kMusic, "after the hold and the release the music is back, got " + std::to_string(out.back()));
    mixer.SetGroupPaused(AudioGroups::Voice, false, 0.0f);
    renderOnto(mixer, out, 1000, {100});
    CHECK(std::abs(out.back() - (kMusic * kDepth + kSpeech)) <= 1e-6f);
    // The voice's own pause does the same, and so does Master's group pause (which freezes everything).
    mixer.Pause(speech);
    renderOnto(mixer, out, 4000, {100});
    CHECK_MSG(out.back() == kMusic, "a paused voice is not sounding");
    mixer.Resume(speech);
    renderOnto(mixer, out, 1000, {100});
    CHECK(std::abs(out.back() - (kMusic * kDepth + kSpeech)) <= 1e-6f);

    // A voice at volume 0, or a hair above, is not speech; one that is faded up from silence is from its first block; a voice in a muted
    // group is not heard, so it does not duck either.
    const auto musicWith = [](const std::function<void(AudioMixer&)>& add, size_t frames = 1000) {
        AudioMixer m(48000, 1);
        m.SetDuck(0, musicUnderVoice());
        m.Add(musicClip(), inGroup(AudioGroups::Music, true));
        add(m);
        return render(m, frames, {100}, 1).back();
    };
    CHECK_MSG(musicWith([](AudioMixer& m) { m.Add(speechClip(5000), inGroup(AudioGroups::Voice, false, 0.0f)); }) == kMusic, "a silent voice does not duck");
    CHECK_MSG(musicWith([](AudioMixer& m) { m.Add(speechClip(5000), inGroup(AudioGroups::Voice, false, 0.0005f)); }) < kMusic + 0.001f &&
                  musicWith([](AudioMixer& m) { m.Add(speechClip(5000), inGroup(AudioGroups::Voice, false, 0.0005f)); }) > kMusic,
              "nor does one at 0.0005: only its own 0.0001 is added");
    CHECK_MSG(musicWith([](AudioMixer& m) { m.Add(speechClip(5000), inGroup(AudioGroups::Voice, false, 0.002f)); }) < kMusic * 0.5f, "one at 0.002 does");
    CHECK_MSG(musicWith([](AudioMixer& m) {
                  const AudioMixer::VoiceId v = m.Add(speechClip(5000), inGroup(AudioGroups::Voice, false, 0.0f));
                  m.FadeTo(v, 1.0f, 1.0f);
              }) < kMusic * 0.5f, "a line fading in from silence ducks while it fades");
    CHECK_MSG(musicWith([](AudioMixer& m) {
                  const AudioMixer::VoiceId v = m.Add(speechClip(5000), inGroup(AudioGroups::Voice));
                  m.StopWithFade(v, 1.0f);
              }) < kMusic * 0.5f + kSpeech, "a line fading out still ducks");
    CHECK_MSG(musicWith([](AudioMixer& m) {
                  m.SetGroupGain(AudioGroups::Voice, 0.0f);
                  m.Add(speechClip(5000), inGroup(AudioGroups::Voice));
              }) == kMusic, "a muted group's voices do not duck");

    // Silenced by the voice cap: a held loop is not sounding.
    CHECK_MSG(musicWith([](AudioMixer& m) {
                  m.SetMaxVoices(1);
                  AudioPlayParams quiet = inGroup(AudioGroups::Voice, true);
                  quiet.priority = 10;
                  m.Add(speechClip(5000), quiet);
              }) == kMusic, "a voice the cap holds silent does not duck");
    // Taken by the cap: a one-shot fading out under its replacement is not there.
    AudioMixer capped(48000, 1);
    capped.SetMaxVoices(2);
    capped.SetDuck(0, musicUnderVoice());
    capped.Add(musicClip(), inGroup(AudioGroups::Music, true));
    AudioPlayParams low = inGroup(AudioGroups::Voice);
    low.priority = 10;
    capped.Add(speechClip(50000), low);
    render(capped, 1000, {100}, 1);
    AudioPlayParams loud = inGroup(AudioGroups::Sfx, false, 0.001f);
    loud.priority = 250;
    capped.Add(speechClip(5000), loud);
    std::vector<float> after;
    renderOnto(capped, after, 4000, {100});
    CHECK_MSG(std::abs(after.back() - (kMusic + kSpeech * 0.001f)) <= 1e-6f, "a taken line releases the duck, got " + std::to_string(after.back()));
}

static void testADuckIsItsOwnFactorAndTheGroupGainStaysTheGames() {
    AudioMixer mixer(48000, 1);
    mixer.SetDuck(0, musicUnderVoice());
    mixer.Add(musicClip(), inGroup(AudioGroups::Music, true));
    mixer.Add(speechClip(50000), inGroup(AudioGroups::Voice, true));
    std::vector<float> out;
    renderOnto(mixer, out, 1000, {100});
    mixer.SetGroupGain(AudioGroups::Music, 0.5f);
    renderOnto(mixer, out, 1000, {100});
    CHECK_MSG(std::abs(out.back() - (kMusic * 0.5f * kDepth + kSpeech)) <= 1e-6f, "the game's gain and the duck multiply");
    CHECK_MSG(mixer.GroupGain(AudioGroups::Music) == 0.5f, "and GetGroupGain answers the game's own number, never the ducked one");

    // A rule over Master turns everything down, the sidechain itself included.
    AudioMixer master(48000, 1);
    AudioDuckRule all = musicUnderVoice();
    all.target = AudioGroups::Master;
    master.SetDuck(3, all);
    master.Add(musicClip(), inGroup(AudioGroups::Music, true));
    master.Add(speechClip(50000), inGroup(AudioGroups::Voice, true));
    CHECK(std::abs(render(master, 1000, {100}, 1).back() - (kMusic + kSpeech) * kDepth) <= 1e-6f);
}

static void testTwoRulesOnOneTargetTakeTheDeeper() {
    AudioDuckRule shallow = musicUnderVoice();
    shallow.gain = 0.5f;
    shallow.releaseSeconds = 0.04f;   // 1920
    AudioDuckRule deep = musicUnderVoice();
    deep.sidechain = AudioGroups::Ui;
    deep.gain = 0.2f;
    deep.attackSeconds = 0.005f;      // 240
    deep.releaseSeconds = 0.01f;      // 480
    AudioMixer mixer(48000, 1);
    mixer.SetDuck(0, shallow);
    mixer.SetDuck(1, deep);
    mixer.Add(musicClip(), inGroup(AudioGroups::Music, true));
    const AudioMixer::VoiceId talk = mixer.Add(speechClip(50000), inGroup(AudioGroups::Voice, true));
    // Blocks of 40, so that every moment a decision is made at (and the hold's end) is a block start.
    std::vector<float> out;
    renderOnto(mixer, out, 1000, {40});
    CHECK(std::abs(out.back() - (kMusic * 0.5f + kSpeech)) <= 1e-6f);
    const AudioMixer::VoiceId click = mixer.Add(speechClip(50000), inGroup(AudioGroups::Ui, true, 0.0005f * 10.0f));
    renderOnto(mixer, out, 1000, {40});
    const float ui = kSpeech * 0.005f;
    CHECK_MSG(std::abs(out[1000 + 120] - (kMusic * line(0.5f, 0.2f, 120, 240) + kSpeech + ui)) <= 1e-6f, "the deeper rule's own attack");
    CHECK(std::abs(out.back() - (kMusic * 0.2f + kSpeech + ui)) <= 1e-6f);
    mixer.Remove(click);
    renderOnto(mixer, out, 2000, {40});
    // The click's rule holds 960, then releases over ITS 480 up to the other rule's depth, and stops there.
    CHECK_MSG(std::abs(out[2000 + 960 + 240] - (kMusic * line(0.2f, 0.5f, 240, 480) + kSpeech)) <= 1e-6f, "released by the rule that had ducked it that far");
    CHECK(std::abs(out.back() - (kMusic * 0.5f + kSpeech)) <= 1e-6f);
    mixer.Remove(talk);
    renderOnto(mixer, out, 3000, {40});
    CHECK_MSG(std::abs(out[4000 + 960 + 960] - kMusic * line(0.5f, 1.0f, 960, 1920)) <= 1e-6f, "and the other releases over its own time");
    CHECK(out.back() == kMusic);

    // Which slot holds the deeper rule does not matter.
    AudioMixer swapped(48000, 1);
    swapped.SetDuck(0, deep);
    swapped.SetDuck(1, shallow);
    swapped.Add(musicClip(), inGroup(AudioGroups::Music, true));
    swapped.Add(speechClip(50000), inGroup(AudioGroups::Voice, true));
    swapped.Add(speechClip(50000), inGroup(AudioGroups::Ui, true, 0.0005f * 10.0f));
    CHECK(std::abs(render(swapped, 1000, {40}, 1).back() - (kMusic * 0.2f + kSpeech + ui)) <= 1e-6f);
}

static void testClearingARuleReleasesItAndGettersAnswerWhatWasSet() {
    AudioMixer mixer(48000, 1);
    CHECK_MSG(!mixer.GetDuck(0).has_value(), "no rule is set on a new mixer");
    CHECK(mixer.SetDuck(1, musicUnderVoice()));
    const std::optional<AudioDuckRule> read = mixer.GetDuck(1);
    CHECK(read.has_value() && read->sidechain == AudioGroups::Voice && read->target == AudioGroups::Music && read->gain == kDepth &&
          read->attackSeconds == 0.01f && read->holdSeconds == 0.02f && read->releaseSeconds == 0.04f);
    AudioDuckRule odd = musicUnderVoice();
    odd.gain = 3.0f;
    odd.attackSeconds = -1.0f;
    odd.holdSeconds = std::nanf("");
    CHECK(mixer.SetDuck(2, odd));
    CHECK_MSG(mixer.GetDuck(2)->gain == 1.0f && mixer.GetDuck(2)->attackSeconds == 0.0f && mixer.GetDuck(2)->holdSeconds == 0.0f,
              "the gain is clamped to [0, 1], a negative or NaN time is 0");
    AudioDuckRule bad = musicUnderVoice();
    bad.gain = std::nanf("");
    CHECK_MSG(!mixer.SetDuck(1, bad) && mixer.GetDuck(1)->gain == kDepth, "a NaN gain changes nothing");
    bad = musicUnderVoice();
    bad.sidechain = 16;
    CHECK(!mixer.SetDuck(1, bad));
    bad = musicUnderVoice();
    bad.target = 16;
    CHECK(!mixer.SetDuck(1, bad));
    CHECK(!mixer.SetDuck(AudioDuckLimits::kRules, musicUnderVoice()));
    CHECK(!mixer.GetDuck(AudioDuckLimits::kRules).has_value());
    mixer.ClearDuck(AudioDuckLimits::kRules);   // nothing
    mixer.ClearDuck(2);
    CHECK(!mixer.GetDuck(2).has_value() && mixer.GetDuck(1).has_value());

    mixer.Add(musicClip(), inGroup(AudioGroups::Music, true));
    mixer.Add(speechClip(50000), inGroup(AudioGroups::Voice, true));
    std::vector<float> out;
    renderOnto(mixer, out, 1000, {100});
    mixer.ClearDuck(1);
    renderOnto(mixer, out, 2500, {100});
    CHECK_MSG(std::abs(out[1000 + 960] - (kMusic * line(kDepth, 1.0f, 960, kRelease) + kSpeech)) <= 1e-6f, "a cleared rule releases over its release");
    CHECK(std::abs(out.back() - (kMusic + kSpeech)) <= 1e-6f);

    // A rule that is moved to another sidechain while it holds the music down does not hold it for the old one's sake.
    CHECK(mixer.SetDuck(1, musicUnderVoice()));
    renderOnto(mixer, out, 1000, {100});
    AudioDuckRule elsewhere = musicUnderVoice();
    elsewhere.sidechain = AudioGroups::Ambient;   // nothing sounds in it
    CHECK(mixer.SetDuck(1, elsewhere));
    const size_t moved = out.size();
    renderOnto(mixer, out, 2500, {100});
    CHECK_MSG(out[moved + 100] > kMusic * kDepth + kSpeech + 1e-4f, "it releases at once, no hold: " + std::to_string(out[moved + 100]));
}

// The ducked voice keeps its place: a duck to nothing is silence, not a stop.
static void testAVoiceDuckedToNothingKeepsItsPlace() {
    const AudioClip saw = sawClip16(100000);
    const auto run = [&](bool ducking) {
        AudioMixer mixer(48000, 1);
        AudioDuckRule rule = musicUnderVoice();
        rule.gain = 0.0f;
        if (ducking) mixer.SetDuck(0, rule);
        mixer.Add(saw, inGroup(AudioGroups::Music, true));
        mixer.Add(speechClip(2000), inGroup(AudioGroups::Voice, false, 0.002f));
        return render(mixer, 8000, {256}, 1);
    };
    const std::vector<float> ducked = run(true);
    const std::vector<float> plain = run(false);
    CHECK_MSG(ducked[1500] != plain[1500] && std::abs(ducked[1500]) < 0.001f, "silent while ducked");
    bool sameAfter = true;
    for (size_t f = 2000 + 256 + kHold + kRelease; f < 8000; ++f) sameAfter = sameAfter && ducked[f] == plain[f];
    CHECK_MSG(sameAfter, "and after the release it is exactly where it would have been");
}

// With no rule, and with a rule that no voice ever meets, every sample is what it was.
static void testARuleNobodyMeetsChangesNoBit() {
    const AudioClip saw = sawClip16(3000, 2);
    const auto run = [&](int which) {
        AudioMixer mixer(48000, 2);
        if (which == 1) mixer.SetDuck(0, musicUnderVoice());
        if (which == 2) { mixer.SetDuck(0, musicUnderVoice()); mixer.ClearDuck(0); }
        mixer.Add(saw, true, 0.7f, 1.3f);
        AudioPlayParams music = inGroup(AudioGroups::Music, true, 0.4f);
        music.pan = 0.3f;
        mixer.Add(saw, music);
        std::vector<float> out = render(mixer, 4096, {100, 333});
        mixer.SetGroupGain(AudioGroups::Music, 0.25f);
        const std::vector<float> more = render(mixer, 1000, {64});
        out.insert(out.end(), more.begin(), more.end());
        return out;
    };
    const std::vector<float> none = run(0);
    CHECK(sameBits(run(1), none));
    CHECK(sameBits(run(2), none));
}

// ---- THE LIMITER (card HK17, step 3) --------------------------------------------------------------------------
//
// Off by default. On, one gain for every channel of a frame drops at once to what keeps the frame at the ceiling and comes back by 1/release
// frames a frame: a float advanced frame by frame, so no block size enters it. The clamp stays behind it.

AudioLimiterSettings limiterOn(float ceiling = 1.0f, float releaseSeconds = 0.05f) {
    AudioLimiterSettings settings;
    settings.enabled = true;
    settings.ceiling = ceiling;
    settings.releaseSeconds = releaseSeconds;
    return settings;
}

// Frames of samples `a` then frames of samples `b`, as one mono float clip.
AudioClip twoLevels(size_t first, float a, size_t second, float b) {
    std::vector<float> samples(first, a);
    samples.insert(samples.end(), second, b);
    return floatClip(samples);
}

static void testADisabledOrIdleLimiterChangesNoBit() {
    const AudioClip saw = sawClip16(3000, 2);
    const AudioClip loud = constantClip(500, 0.9f);
    const auto run = [&](int which) {
        AudioMixer mixer(48000, 2);
        if (which == 1) CHECK(mixer.SetLimiter(AudioLimiterSettings{}));   // the default: off
        if (which == 2) CHECK(mixer.SetLimiter(limiterOn()));
        mixer.Add(saw, true, 0.6f, 1.1f);
        if (which != 2) { mixer.Add(loud, false, 1.0f, 1.0f); mixer.Add(loud, false, 1.0f, 1.0f); mixer.Add(loud, false, 1.0f, 1.0f); }
        return render(mixer, 4096, {100, 333});
    };
    CHECK_MSG(sameBits(run(1), run(0)), "a disabled limiter is the hard clip, sample for sample");
    // Under the ceiling an enabled limiter never leaves a gain of exactly 1.0.
    AudioMixer plain(48000, 2);
    AudioMixer limited(48000, 2);
    limited.SetLimiter(limiterOn());
    plain.Add(saw, true, 0.6f, 1.1f);
    limited.Add(saw, true, 0.6f, 1.1f);
    CHECK(sameBits(render(plain, 4096, {100, 333}), render(limited, 4096, {1024})));
    CHECK(limited.Stats().limitedFrames == 0 && limited.Stats().maxReductionDb == 0.0f);
    CHECK_MSG(plain.Stats().limitedFrames == 0 && plain.Stats().maxReductionDb == 0.0f, "nothing is counted without it");
}

static void testTheLimiterHoldsOversAtTheCeilingAndCountsThem() {
    constexpr size_t N = 1000;
    const AudioClip clip = constantClip(N, 0.6f);
    const float v = static_cast<float>(static_cast<int16_t>(0.6f * 32767.0f)) / 32768.0f;
    const float sum = ((0.0f + v) + v) + v;

    AudioMixer mixer(48000, 1);
    mixer.SetLimiter(limiterOn());
    for (int i = 0; i < 3; ++i) mixer.Add(clip, true, 1.0f, 1.0f);
    const std::vector<float> out = render(mixer, N, {256, 1, 37}, 1);
    bool within = true;
    for (const float x : out) within = within && x <= 1.0f && x >= 1.0f - 1e-6f;
    CHECK_MSG(within, "every over comes out at the ceiling and none above it");
    const AudioStats stats = mixer.Stats();
    CHECK_MSG(stats.clippedSamples == 0, "nothing is left for the clamp to cut");
    CHECK_EQ(stats.limitedFrames, uint64_t{N});
    CHECK_MSG(std::abs(stats.maxReductionDb - 20.0f * std::log10(sum)) < 1e-3f, "the deepest reduction, in dB: " + std::to_string(stats.maxReductionDb));

    // A lower ceiling, against NaNs and sums that overflow: finite, never past the ceiling, and counted apart.
    const AudioClip huge = floatClip({3e38f, 3e38f, 3e38f, 0.25f, 0.25f});
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const AudioClip broken = floatClip({nan, 0.25f, 0.25f, 0.25f, 0.25f});
    AudioMixer low(48000, 1);
    low.SetLimiter(limiterOn(0.5f));
    low.Add(huge, false, 1.0f, 1.0f);
    low.Add(huge, false, 1.0f, 1.0f);
    low.Add(broken, false, 1.0f, 1.0f);
    const std::vector<float> wild = render(low, 5, {5}, 1);
    bool bounded = true;
    for (const float x : wild) bounded = bounded && std::isfinite(x) && std::abs(x) <= 0.5f;
    CHECK_MSG(bounded, "no sample exceeds the ceiling, whatever went in");
    // Frame 0 sums to inf + NaN, a NaN; frames 1 and 2 to inf.
    CHECK_MSG(low.Stats().nanSamples == 1 && low.Stats().clippedSamples == 2, "each is counted once: " + std::to_string(low.Stats().nanSamples) + " NaN, " +
                                                                               std::to_string(low.Stats().clippedSamples) + " cut");
    CHECK_MSG(wild[3] != 0.0f, "and the mix is heard again after an infinity: it is not left at a gain of zero");

    // The clip that is half a level over in one channel turns the other down by the same gain.
    AudioMixer stereo(48000, 2);
    stereo.SetLimiter(limiterOn());
    AudioPlayParams left;
    left.pan = -1.0f;
    AudioPlayParams right;
    right.pan = 1.0f;
    const AudioClip two = floatClip(std::vector<float>(100, 2.0f));
    const AudioClip quarter = floatClip(std::vector<float>(100, 0.25f));
    stereo.Add(two, left);
    stereo.Add(quarter, right);
    const std::vector<float> both = render(stereo, 100, {100}, 2);
    CHECK_MSG(std::abs(both[100] - 1.0f) <= 1e-6f && std::abs(both[101] - 0.125f) <= 1e-6f, "one gain for both channels");

    // And the same the other way round: it is the loudest channel of the frame, not the first.
    AudioMixer mirrored(48000, 2);
    mirrored.SetLimiter(limiterOn());
    mirrored.Add(quarter, left);
    mirrored.Add(two, right);
    const std::vector<float> swappedSides = render(mirrored, 100, {100}, 2);
    CHECK(std::abs(swappedSides[100] - 0.125f) <= 1e-6f && std::abs(swappedSides[101] - 1.0f) <= 1e-6f);
}

// The gain comes back by exactly 1/release frames a frame: 1024 frames of release, a dip to 0.5, so exactly 512 frames to 1.0.
static void testTheReleaseEndsAtExactlyOne() {
    const AudioClip clip = twoLevels(100, 2.0f, 2000, 0.25f);
    const auto run = [&](const std::vector<size_t>& blocks) {
        AudioMixer mixer(48000, 1);
        mixer.SetLimiter(limiterOn(1.0f, 1024.0f / 48000.0f));
        mixer.Add(clip, false, 1.0f, 1.0f);
        std::vector<float> out = render(mixer, 2100, blocks, 1);
        CHECK_EQ(mixer.Stats().limitedFrames, uint64_t{100 + 511});
        CHECK(std::abs(mixer.Stats().maxReductionDb - 20.0f * std::log10(2.0f)) < 1e-4f);
        return out;
    };
    const std::vector<float> out = run({1000});
    CHECK(out[0] == 1.0f && out[99] == 1.0f);
    CHECK_MSG(out[100] == 0.25f * (0.5f + 1.0f / 1024.0f), "the first frame after the over has recovered one step");
    CHECK_MSG(out[610] == 0.25f * (1.0f - 1.0f / 1024.0f), "one step short after 511");
    CHECK_MSG(out[611] == 0.25f && out[2099] == 0.25f, "and exactly 1.0 from the 512th on");
    CHECK(sameBits(run({1}), out));
    CHECK(sameBits(run({4096}), out));
    CHECK(sameBits(run({7, 333}), out));
}

// The release runs on through silence, to the same frame whatever the blocks, so no later voice meets a gain left over.
static void testTheReleaseRunsOnWhenTheVoicesHaveEnded() {
    const AudioClip over = floatClip(std::vector<float>(100, 2.0f));
    const AudioClip quiet = floatClip(std::vector<float>(100, 0.25f));
    const auto run = [&](const std::vector<size_t>& blocks) {
        AudioMixer mixer(48000, 1);
        mixer.SetLimiter(limiterOn(1.0f, 1024.0f / 48000.0f));
        const AudioMixer::VoiceId loud = mixer.Add(over, false, 1.0f, 1.0f);
        std::vector<float> out;
        renderOnto(mixer, out, 100, blocks);
        mixer.Remove(loud);   // the engine reaps a finished voice; the mixer holds none now
        renderOnto(mixer, out, 400, blocks);
        mixer.Add(quiet, false, 1.0f, 1.0f);
        renderOnto(mixer, out, 100, blocks);
        return out;
    };
    const std::vector<float> out = run({64});
    // 0.5 + (400 + 1) steps at the first frame of the quiet voice.
    CHECK_MSG(out[500] == 0.25f * (0.5f + 401.0f / 1024.0f), "400 silent frames recovered 400 steps, got " + std::to_string(out[500]));
    CHECK(sameBits(run({1}), out));
    CHECK(sameBits(run({1000}), out));
    CHECK(sameBits(run({33}), out));
}

// The shape of the over: the hard clip flattens a sine at 1.8 for a third of every half-cycle. The limiter flattens the FIRST rising flank
// (the gain drops as fast as the signal grows, and there is no look-ahead to drop it sooner) and then only the last frames to each peak.
static void testTheLimiterKeepsTheShapeAHardClipFlattens() {
    std::vector<float> sine(4800);
    for (size_t i = 0; i < sine.size(); ++i) sine[i] = 1.8f * static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * 1000.0 * static_cast<double>(i) / 48000.0));
    const AudioClip clip = floatClip(sine);
    const auto longestRun = [](const std::vector<float>& out, size_t from, size_t to) {
        size_t longest = 0, run = 0;
        for (size_t i = from; i < to; ++i) {
            run = std::abs(out[i]) >= 1.0f - 1e-6f ? run + 1 : 0;
            longest = std::max(longest, run);
        }
        return longest;
    };
    AudioMixer hard(48000, 1);
    hard.Add(clip, false, 1.0f, 1.0f);
    const std::vector<float> clipped = render(hard, 4800, {512}, 1);
    AudioMixer soft(48000, 1);
    soft.SetLimiter(limiterOn());
    soft.Add(clip, false, 1.0f, 1.0f);
    const std::vector<float> limited = render(soft, 4800, {512}, 1);
    CHECK_MSG(longestRun(clipped, 0, 4800) >= 14, "the hard clip's flat tops, " + std::to_string(longestRun(clipped, 0, 4800)) + " frames");
    CHECK_MSG(longestRun(limited, 24, 4800) <= 3, "after the first peak the limiter's are a few frames, " + std::to_string(longestRun(limited, 24, 4800)));
    CHECK_MSG(longestRun(limited, 0, 24) >= 5, "the first rising flank is flat, as an instant attack makes it: " + std::to_string(longestRun(limited, 0, 24)));
}

static void testTheLimiterCanBeSwitchedOffWhileItIsTurningDown() {
    const AudioClip clip = twoLevels(100, 2.0f, 2000, 0.25f);
    AudioMixer mixer(48000, 1);
    mixer.SetLimiter(limiterOn(1.0f, 1024.0f / 48000.0f));
    mixer.Add(clip, false, 1.0f, 1.0f);
    std::vector<float> out;
    renderOnto(mixer, out, 300, {100});   // 200 steps into the release
    AudioLimiterSettings off = limiterOn(1.0f, 1024.0f / 48000.0f);
    off.enabled = false;
    CHECK(mixer.SetLimiter(off));
    renderOnto(mixer, out, 600, {100});
    CHECK_MSG(out[300] == 0.25f * (0.5f + 201.0f / 1024.0f), "switched off, it keeps releasing from where it was");
    CHECK_MSG(out[611] == 0.25f && out[899] == 0.25f, "to exactly 1.0, on the same frame");
    CHECK_EQ(mixer.Stats().limitedFrames, uint64_t{611});

    // And once it is back at 1.0 it no longer runs: an over is cut by the clamp.
    const AudioClip over = floatClip(std::vector<float>(100, 2.0f));
    mixer.Add(over, false, 1.0f, 1.0f);
    std::vector<float> after = render(mixer, 100, {100}, 1);
    CHECK_MSG(after[50] == 1.0f && mixer.Stats().clippedSamples > 0 && mixer.Stats().limitedFrames == 611, "off is off");
}

static void testTheLimiterSettingsAreClampedAndANaNRefused() {
    AudioMixer mixer(48000, 1);
    CHECK(!mixer.Limiter().enabled && mixer.Limiter().ceiling == 1.0f && mixer.Limiter().releaseSeconds == 0.05f);
    CHECK(mixer.SetLimiter(limiterOn(2.0f, -1.0f)));
    CHECK(mixer.Limiter().enabled && mixer.Limiter().ceiling == 1.0f && mixer.Limiter().releaseSeconds == 0.0f);
    CHECK(mixer.SetLimiter(limiterOn(0.0f, 0.1f)));
    CHECK(mixer.Limiter().ceiling == AudioLimiterSettings::kMinCeiling && mixer.Limiter().releaseSeconds == 0.1f);
    CHECK(!mixer.SetLimiter(limiterOn(std::nanf(""), 0.2f)));
    CHECK(!mixer.SetLimiter(limiterOn(0.5f, std::nanf(""))));
    CHECK(mixer.Limiter().ceiling == AudioLimiterSettings::kMinCeiling && mixer.Limiter().releaseSeconds == 0.1f);

    // No release at all: the gain is back on the very next frame.
    mixer.SetLimiter(limiterOn(1.0f, 0.0f));
    const AudioClip clip = twoLevels(10, 2.0f, 10, 0.25f);
    mixer.Add(clip, false, 1.0f, 1.0f);
    const std::vector<float> out = render(mixer, 20, {20}, 1);
    CHECK(out[9] == 1.0f && out[10] == 0.25f);
}

// ---- THE PER-VOICE LOW-PASS (HK18) ----------------------------------------------------------------------------------------------------

namespace {

constexpr double kTwoPi = 6.283185307179586476925286766559;

// The one-pole's coefficient at `hz` on a 48 kHz output, worked out here from the header's formula and not asked of the mixer.
float lowPassA(double hz) { return static_cast<float>(1.0 - std::exp(-kTwoPi * hz / 48000.0)); }

// A mono mixer's only voice, at the defaults, is heard as its filtered sample: volume 1, no pan and every gain 1.0.
AudioPlayParams muffled(float hz, bool loop = false) {
    AudioPlayParams params;
    params.loop = loop;
    params.lowPassHz = hz;
    return params;
}

// A repeatable noise in [-1, 1) from a linear congruential generator (no libm, no <random>): content that changes every frame, so that a
// filter state carried where it should not be shows.
std::vector<float> noise(size_t frames) {
    std::vector<float> samples(frames);
    uint32_t state = 12345u;
    for (float& sample : samples) {
        state = state * 1664525u + 1013904223u;
        sample = static_cast<float>(static_cast<int32_t>(state >> 16) - 32768) / 32768.0f;
    }
    return samples;
}

AudioClip stereoClip(const std::vector<float>& left, const std::vector<float>& right) {
    std::vector<float> both;
    for (size_t i = 0; i < left.size(); ++i) {
        both.push_back(left[i]);
        both.push_back(right[i]);
    }
    AudioClip clip = floatClip(both);
    clip.channels = 2;
    return clip;
}

} // namespace

static void testTheLowPassAnswersAStepAsAOnePoleDoes() {
    // Silence for one frame (the filter is entered with its state at that sample) and then 1 for ever.
    std::vector<float> samples(3000, 1.0f);
    samples[0] = 0.0f;
    const AudioClip step = floatClip(samples);
    for (const float hz : {500.0f, 1000.0f, 5000.0f}) {
        AudioMixer mixer(48000, 1);
        mixer.Add(step, muffled(hz));
        const std::vector<float> out = render(mixer, 2001, {512, 1, 77}, 1);
        const double a = lowPassA(hz);
        CHECK_EQ(out[0], 0.0f);
        double worst = 0.0;
        for (size_t n = 0; n < 2000; ++n) {
            const double want = 1.0 - std::pow(1.0 - a, static_cast<double>(n + 1));
            worst = std::max(worst, std::abs(static_cast<double>(out[n + 1]) - want));
        }
        CHECK_MSG(worst < 1e-6, std::to_string(hz) + " Hz: the step response is 1 - (1 - a)^(n + 1), off by " + std::to_string(worst));
    }
    // What does not move passes untouched: DC, from the first frame.
    const AudioClip level = floatClip(std::vector<float>(1000, 0.5f));
    AudioMixer flat(48000, 1);
    flat.Add(level, muffled(300.0f));
    CHECK_MSG(sameBits(render(flat, 1000, {64, 300}, 1), std::vector<float>(1000, 0.5f)), "a level passes exactly, from the first frame");
}

static void testTheLowPassAttenuatesAToneByItsOwnResponse() {
    const float hz = 1000.0f;
    const double a = lowPassA(hz);
    // Whole periods of 100, 40 and 10 frames (480, 1200 and 4800 Hz), measured over the last 1000 frames.
    for (const int period : {100, 40, 10}) {
        const double w = kTwoPi / period;
        std::vector<float> samples(3000);
        for (size_t i = 0; i < samples.size(); ++i) samples[i] = static_cast<float>(0.8 * std::sin(w * static_cast<double>(i)));
        const AudioClip tone = floatClip(samples);
        AudioMixer mixer(48000, 1);
        mixer.Add(tone, muffled(hz));
        const std::vector<float> out = render(mixer, 3000, {256, 61}, 1);
        double re = 0.0, im = 0.0;
        for (size_t n = 2000; n < 3000; ++n) {
            re += out[n] * std::cos(w * static_cast<double>(n));
            im += out[n] * std::sin(w * static_cast<double>(n));
        }
        const double got = 2.0 * std::hypot(re, im) / 1000.0 / 0.8;
        const double want = a / std::sqrt(1.0 - 2.0 * (1.0 - a) * std::cos(w) + (1.0 - a) * (1.0 - a));
        CHECK_MSG(std::abs(got - want) < 1e-3, "period " + std::to_string(period) + ": a gain of " + std::to_string(got) + ", not " +
                                                   std::to_string(want));
    }
}

static void testTheCutoffIsInOutputHertzWhateverThePitch() {
    std::vector<float> samples(3000, 1.0f);
    samples[0] = 0.0f;
    const AudioClip step = floatClip(samples);
    const AudioClip fast = floatClip(samples, 96000);   // stepped through at 2 frames a frame, like a pitch of 2
    AudioMixer unmoved(48000, 1);
    unmoved.Add(step, muffled(700.0f));
    const std::vector<float> reference = render(unmoved, 1000, {100}, 1);
    AudioPlayParams quick = muffled(700.0f);
    quick.pitch = 2.0f;
    AudioMixer bent(48000, 1);
    bent.Add(step, quick);
    CHECK_MSG(sameBits(render(bent, 1000, {100}, 1), reference), "a pitch of 2 does not move the cutoff");
    AudioMixer resampled(48000, 1);
    resampled.Add(fast, muffled(700.0f));
    CHECK_MSG(sameBits(render(resampled, 1000, {100}, 1), reference), "nor does the clip's own rate");
}

static void testEachOutputChannelHasItsOwnState() {
    const std::vector<float> busy = noise(2000);
    const AudioClip left = stereoClip(busy, std::vector<float>(busy.size(), 0.0f));
    AudioMixer mixer(48000, 2);
    mixer.Add(left, muffled(1500.0f));
    const std::vector<float> out = render(mixer, 1000, {128, 33}, 2);
    bool rightSilent = true, leftHeard = false;
    for (size_t i = 0; i < 1000; ++i) {
        if (out[2 * i] != 0.0f) leftHeard = true;
        if (out[2 * i + 1] != 0.0f) rightSilent = false;
    }
    CHECK_MSG(leftHeard && rightSilent, "a sound on one side only stays on one side: the two channels share no state");
}

// A retarget moves the coefficient in a straight line over kRampFrames frames, from where it is, and nothing steps: a new cutoff, and opening
// the voice again (which the distance rule does when a source comes back inside its reference distance). The reference below is a second,
// plainer filter, which is not run at all once the coefficient has reached 1.
static void testANewCutoffIsRampedAndNothingSteps() {
    std::vector<float> samples(3000);
    for (size_t i = 0; i < samples.size(); ++i) samples[i] = static_cast<float>(0.8 * std::sin(kTwoPi * 500.0 * static_cast<double>(i) / 48000.0));
    const AudioClip tone = floatClip(samples);
    AudioMixer mixer(48000, 1);
    const AudioMixer::VoiceId voice = mixer.Add(tone, muffled(4000.0f));
    std::vector<float> out = render(mixer, 1000, {300, 7}, 1);
    mixer.SetVoiceLowPass(voice, 300.0f);
    const std::vector<float> after = render(mixer, 1000, {77, 500}, 1);
    out.insert(out.end(), after.begin(), after.end());
    mixer.SetVoiceLowPass(voice, 0.0f);
    const std::vector<float> opened = render(mixer, 500, {33, 200}, 1);
    out.insert(out.end(), opened.begin(), opened.end());

    const float a0 = lowPassA(4000.0), a1 = lowPassA(300.0);
    float z = samples[0];
    double worst = 0.0;
    bool stepped = false;
    // The coefficient of a ramp that began at frame `from`, at frame n.
    const auto ramp = [](float before, float to, size_t n, size_t from) {
        const size_t p = n - from;
        return p >= AudioMixer::kRampFrames ? to : before + (to - before) * (static_cast<float>(p) * (1.0f / 128.0f));
    };
    for (size_t n = 0; n < out.size(); ++n) {
        float a = a0;
        if (n >= 2000) {
            a = ramp(a1, 1.0f, n, 2000);
        } else if (n >= 1000) {
            a = ramp(a0, a1, n, 1000);
        }
        if (a < 1.0f) {
            z += a * (samples[n] - z);
        } else {
            z = samples[n];
        }
        worst = std::max(worst, std::abs(static_cast<double>(out[n]) - z));
        // The bound a one-pole keeps: no output step is longer than a times the whole swing of the input.
        if (n > 0 && std::abs(out[n] - out[n - 1]) > a * 1.6f + 1e-6f) stepped = true;
    }
    CHECK_MSG(worst < 1e-6, "the coefficient moves linearly over 128 frames, to 300 Hz and open again: off by " + std::to_string(worst));
    CHECK_MSG(!stepped, "no output step exceeds what the coefficient allows");
}

static void testAVoiceNobodyMuffledChangesNoBit() {
    // 1.0 and 1e-8 by turns: a filter run at its "off" coefficient of 1 would work out 1e-8 - 1.0 = -1.0 and lose the small one.
    std::vector<float> samples(1500);
    for (size_t i = 0; i < samples.size(); ++i) samples[i] = i % 2 == 0 ? 1.0f : 1e-8f;
    const AudioClip awkward = floatClip(samples);
    const auto exact = [&](const AudioPlayParams& params, const std::string& what) {
        AudioMixer mixer(48000, 1);
        mixer.Add(awkward, params);
        const std::vector<float> out = render(mixer, 1000, {129, 4}, 1);
        bool same = true;
        for (size_t i = 0; i < 1000; ++i) same = same && out[i] == samples[i];
        CHECK_MSG(same, what + ": every sample is the clip's");
    };
    exact(AudioPlayParams{}, "no cutoff");
    exact(muffled(0.0f), "a cutoff of 0");
    exact(muffled(-5.0f), "a negative cutoff");
    exact(muffled(std::numeric_limits<float>::quiet_NaN()), "a NaN cutoff");
    exact(muffled(0.45f * 48000.0f), "a cutoff at 0.45 of the rate");
    exact(muffled(30000.0f), "a cutoff past the rate");

    // A voice that was muffled and is opened again: once the coefficient has landed, the filter is not run at all.
    AudioMixer mixer(48000, 1);
    const AudioMixer::VoiceId voice = mixer.Add(awkward, muffled(1000.0f));
    render(mixer, 300, {100}, 1);
    mixer.SetVoiceLowPass(voice, 0.0f);
    render(mixer, AudioMixer::kRampFrames, {128}, 1);
    const std::vector<float> opened = render(mixer, 500, {64}, 1);
    bool same = true;
    for (size_t i = 0; i < opened.size(); ++i) same = same && opened[i] == samples[300 + AudioMixer::kRampFrames + i];
    CHECK_MSG(same, "after the ramp that opened it, the voice is the clip again");
}

static void testTheCutoffIsClampedAndANaNChangesNothing() {
    const AudioClip busy = floatClip(noise(600));
    const auto run = [&](float atStart, const std::optional<float>& later) {
        AudioMixer mixer(48000, 1);
        const AudioMixer::VoiceId voice = mixer.Add(busy, muffled(atStart));
        if (later) mixer.SetVoiceLowPass(voice, *later);   // before the first block: applies at once
        return render(mixer, 500, {64}, 1);
    };
    CHECK_MSG(sameBits(run(1.0f, {}), run(20.0f, {})), "below 20 Hz is 20 Hz");
    CHECK_MSG(sameBits(run(0.0f, 1000.0f), run(1000.0f, {})), "a voice nobody has heard takes a cutoff at once");
    CHECK_MSG(sameBits(run(1000.0f, std::numeric_limits<float>::quiet_NaN()), run(1000.0f, {})), "a NaN changes nothing");
    CHECK_MSG(!sameBits(run(1000.0f, {}), run(0.0f, {})), "and 1000 Hz is heard");
    AudioMixer mixer(48000, 1);
    mixer.SetVoiceLowPass(AudioMixer::kInvalidVoice, 100.0f);   // a voice that is not there is nothing
    mixer.SetVoiceLowPass(7u, 100.0f);
    CHECK_EQ(mixer.VoiceCount(), size_t{0});
}

// A cutoff set while the voice is silent has landed by the time it is heard, as for an audible one, and the voice starts from what it is
// playing and not from what it was playing when it went silent.
static void testACutoffSetWhileMutedHasLandedWhenItIsHeardAgain() {
    const std::vector<float> samples = noise(5000);
    const AudioClip busy = floatClip(samples);
    AudioMixer mixer(48000, 1);
    const AudioMixer::VoiceId voice = mixer.Add(busy, muffled(4000.0f, true));
    render(mixer, 100, {100}, 1);
    mixer.SetParameters(voice, 0.0f, 1.0f, 0.0f);
    render(mixer, 300, {100}, 1);
    mixer.SetVoiceLowPass(voice, 600.0f);
    render(mixer, 200, {50}, 1);
    mixer.SetParameters(voice, 1.0f, 1.0f, 0.0f);
    const std::vector<float> out = render(mixer, AudioMixer::kRampFrames, {16}, 1);
    const float a = lowPassA(600.0);
    float z = samples[601];   // the first frame with any level: the second of the volume's ramp
    double worst = 0.0;
    for (size_t p = 0; p < out.size(); ++p) {
        if (p > 0) z += a * (samples[600 + p] - z);
        const float level = static_cast<float>(p) * (1.0f / 128.0f);
        worst = std::max(worst, std::abs(static_cast<double>(out[p]) - z * level));
    }
    CHECK_MSG(worst < 1e-6, "600 Hz from the first audible frame: off by " + std::to_string(worst));
}

static void testAVoiceBackFromTheCapStartsAfresh() {
    // Plus one and then minus one, round and round: a state kept from the first half would be heard in the second.
    std::vector<float> samples(2000, 1.0f);
    for (size_t i = 1000; i < samples.size(); ++i) samples[i] = -1.0f;
    const AudioClip square = floatClip(samples);
    const AudioClip quiet = floatClip(std::vector<float>(100000, 0.0f));
    AudioMixer mixer(48000, 1);
    mixer.SetMaxVoices(1);
    mixer.Add(square, muffled(50.0f, true));
    render(mixer, 500, {128}, 1);
    AudioPlayParams important;
    important.priority = 255;
    const AudioMixer::VoiceId loud = mixer.Add(quiet, important);
    render(mixer, 700, {128}, 1);   // the loop is silent now, and its cursor is at 1200, in the -1 half
    mixer.Remove(loud);
    const std::vector<float> out = render(mixer, 100, {100}, 1);
    double worst = 0.0;
    for (size_t p = 0; p < out.size(); ++p) {
        const float level = static_cast<float>(p) * (1.0f / 128.0f);   // the cap's ramp back in
        worst = std::max(worst, std::abs(static_cast<double>(out[p]) - (-1.0 * level)));
    }
    CHECK_MSG(worst < 1e-6, "back from the cap, the filter starts from the sample it finds: off by " + std::to_string(worst));
}

// The same calls at the same frames give the same bits however the blocks are cut, with filters engaging, opening, going silent and back.
static void testABlockSplitChangesNoBitOfAMuffledMix() {
    static const AudioClip busy = floatClip(noise(5000));
    const auto timeline = [&](const std::vector<size_t>& blocks) {
        AudioMixer mixer(48000, 2);
        std::vector<float> out;
        const auto run = [&](size_t frames) {
            const std::vector<float> more = render(mixer, frames, blocks, 2);
            out.insert(out.end(), more.begin(), more.end());
        };
        AudioPlayParams one = muffled(900.0f, true);
        one.pan = -0.5f;
        const AudioMixer::VoiceId a = mixer.Add(busy, one);
        AudioPlayParams two = muffled(0.0f, true);
        two.volume = 0.4f;
        two.priority = 200;
        const AudioMixer::VoiceId b = mixer.Add(busy, two);
        run(300);
        mixer.SetVoiceLowPass(b, 500.0f);
        run(200);
        mixer.SetParameters(a, 0.0f, 1.0f, -0.5f);
        run(140);   // the volume reaches 0 at 128: one block size hears twelve silent blocks of it, another none
        mixer.SetParameters(a, 1.0f, 1.0f, -0.5f);
        run(200);
        mixer.SetVoiceLowPass(a, 0.0f);
        run(200);
        mixer.SetParameters(a, 0.0f, 1.0f, -0.5f);
        run(200);
        mixer.SetVoiceLowPass(a, 300.0f);
        run(30);
        mixer.SetParameters(a, 1.0f, 1.0f, -0.5f);
        run(200);
        mixer.Pause(b);
        run(300);
        mixer.Resume(b);
        run(300);
        mixer.SetMaxVoices(1);   // a, the lower priority, goes silent
        run(300);
        mixer.SetMaxVoices(2);
        run(300);
        return out;
    };
    const std::vector<float> frameByFrame = timeline({1});
    CHECK_MSG(sameBits(timeline({4096}), frameByFrame), "one big block and one frame at a time");
    CHECK_MSG(sameBits(timeline({7, 64, 129}), frameByFrame), "and odd sizes");
}

static void testAMuffledSilenceEndsInExactZeros() {
    // One hundred ones and then sixty thousand zeros at 20 Hz: left alone, the state would creep down into the subnormal numbers, which a
    // processor works on many times slower, and stay there.
    std::vector<float> samples(60100, 0.0f);
    for (size_t i = 0; i < 100; ++i) samples[i] = 1.0f;
    const AudioClip clip = floatClip(samples);
    AudioMixer mixer(48000, 1);
    mixer.Add(clip, muffled(20.0f));
    const std::vector<float> out = render(mixer, 60000, {1024}, 1);
    bool subnormal = false;
    for (const float sample : out) subnormal = subnormal || std::fpclassify(sample) == FP_SUBNORMAL;
    CHECK_MSG(!subnormal, "no sample is subnormal");
    CHECK_EQ(out.back(), 0.0f);
    CHECK_MSG(out[200] > 0.0f, "and the tail before that was heard");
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
    testANonNumberSampleDoesNotStayInAMuffledVoice();
    testANonNumberParameterDoesNotPoisonTheVoice();
    testNumberOrReplacesOnlyANaN();
    testANonLoopingVoiceIsFinishedInTheBlockThatRendersItsLastFrame();
    testParameterChangesRampWithoutAStep();
    testAVirtualVoiceKeepsTheCursorOfAnAudibleTwin();
    testGroupGainScalesItsVoicesOnlyAndDefaultsToUnity();
    testTheSumIsInVoiceIdOrder();
    testAFreshSingleVoiceIsBitIdenticalToTheOldMixer();
    testMixerSurvivesConcurrentParameterChanges();
    testVoiceCapStealsLowestPriorityThenQuietestThenOldest();
    testALoopingVoiceIsDemotedNotKilledAndComesBack();
    testPromotionIsBestRankFirstAndOnlyIntoAFreeSlot();
    testTheCeilingRefusesEveryNewcomerAndFinishedVoicesDoNotCountTowardIt();
    testAStolenOneShotFadesOutInsteadOfClicking();
    testAPanOutOfRangeIsTheNearestEndAtAddAndAtSet();
    testTheCapsFadesAreStraightRampsInBothDirections();
    testOnlyVoicesThatCanBeHeardHoldASlotOfTheCap();
    testAVoiceTheCapTookIsOutOfReachAndItsFadeDoesNotDependOnTheBlocks();
    testAFreedSlotGoesToTheBestRankedHeldLoopThatCanBeHeard();
    testASlotAFreeingCallMakesIsGivenAtOnce();
    testAStolenOneShotLeavesTheMixerAfterItsFade();
    testTheMixerSaysWhichVoicesStillReadAClipAndDropsTheFadingOnes();
    testAHeldLoopComesBackAtTheEndOfTheBlockThatFreedItsSlotAndNothingElseDependsOnTheSplit();
    testALiveVoiceTakesANewGroupByACrossfadeAndANewLoopAndPriorityAtOnce();
    testAnInvalidOrEmptyClipIsRefusedAndSaysSo();
    testTheMasterMeterReadsWhatTheReturnedBufferHolds();
    testTheMeterReadsExactlyOneAtFullScaleAndZeroForNotANumber();
    testTheMeterReadsZeroOnceNothingPlaysAndHighestStays();
    testTheMixCostIsWhatTheClockSays();
    testASnapshotListsTheVoicesAsTheyAre();
    testASnapshotNeverWaitsForTheMix();
    testTheOversTheFinalStageCutsAreCounted();
    testExactlyFullScaleIsNotAnOverAndNotANumberIsCountedApart();
    testTheMusicStepsBackForSpeechAndReturns();
    testADelayedSpeechLineDucksNoLaterThanItsFirstFrame();
    testTheHoldIsCountedFromTheNextBlockStart();
    testTwoLinesInsideTheHoldNeverLetTheMusicRise();
    testAPausedOrAbsentSidechainDoesNotDuck();
    testADuckIsItsOwnFactorAndTheGroupGainStaysTheGames();
    testTwoRulesOnOneTargetTakeTheDeeper();
    testClearingARuleReleasesItAndGettersAnswerWhatWasSet();
    testAVoiceDuckedToNothingKeepsItsPlace();
    testARuleNobodyMeetsChangesNoBit();
    testADisabledOrIdleLimiterChangesNoBit();
    testTheLimiterHoldsOversAtTheCeilingAndCountsThem();
    testTheReleaseEndsAtExactlyOne();
    testTheReleaseRunsOnWhenTheVoicesHaveEnded();
    testTheLimiterKeepsTheShapeAHardClipFlattens();
    testTheLimiterCanBeSwitchedOffWhileItIsTurningDown();
    testTheLimiterSettingsAreClampedAndANaNRefused();
    testTheLowPassAnswersAStepAsAOnePoleDoes();
    testTheLowPassAttenuatesAToneByItsOwnResponse();
    testTheCutoffIsInOutputHertzWhateverThePitch();
    testEachOutputChannelHasItsOwnState();
    testANewCutoffIsRampedAndNothingSteps();
    testAVoiceNobodyMuffledChangesNoBit();
    testTheCutoffIsClampedAndANaNChangesNothing();
    testACutoffSetWhileMutedHasLandedWhenItIsHeardAgain();
    testAVoiceBackFromTheCapStartsAfresh();
    testABlockSplitChangesNoBitOfAMuffledMix();
    testAMuffledSilenceEndsInExactZeros();
}

// 190 before S10 (the suite printed 299 then); the floor is what the executable prints now (580 with S10's mutation pass and the review's
// clip-lifetime, live-mode and block-granular promotion cases, 640 after S11, 745 with S34's meters, mix time and snapshot, 872 with
// HK17's counters, duck rule and limiter, 906 with HK18's low-pass), so a case that stops running is seen.
TEST_MAIN("test_mixer", 906)

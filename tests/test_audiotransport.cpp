// S11: the transport of a voice (pause, seek, a live loop flag, loop points, fades, a scheduled start, position and events),
// the engine's calls for them and for group pause, the deterministic AudioLedger, the guarded hash fold, the script audio
// block and the formats a clip can come from.
//
// Every expectation is computed by code in THIS file from the numbers the test chose, never by asking the code under test what
// it would do. The mixer is driven through its own Mix() and an engine through PumpHeadless: no device, no thread, so a block
// is exactly as long as the test says and a run is the same on every machine.

#include "TestHarness.hpp"
#include "core/AudioEngine.hpp"
#include "core/AudioMixer.hpp"
#include "core/AudioSystem.hpp"
#include "core/Components.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kCentre = 0.70710678118654752f;   // the constant-power side of an unpanned voice: sqrt(0.5)

// A 16-bit mono clip whose frames all differ from their neighbours, so a cursor one frame out is a different number.
AudioClip sawClip(size_t frames, uint32_t rate = 48000) {
    AudioClip clip;
    clip.channels = 1;
    clip.sampleRate = rate;
    clip.bitsPerSample = 16;
    clip.pcm.resize(frames * sizeof(int16_t));
    for (size_t i = 0; i < frames; ++i) {
        const auto v = static_cast<int16_t>((static_cast<int>(i * 37u % 2001u) - 1000) * 30);
        std::memcpy(clip.pcm.data() + i * sizeof(int16_t), &v, sizeof(v));
    }
    return clip;
}

// The value of frame `i` of sawClip, as the mixer reads it (the integer over 32768).
float sawAt(size_t i) {
    return static_cast<float>((static_cast<int>(i * 37u % 2001u) - 1000) * 30) / 32768.0f;
}

// One level for every frame: a gain is read straight off the output.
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

// `total` frames of stereo, asked for in the blocks given (cycled), as one buffer.
std::vector<float> render(AudioMixer& mixer, size_t total, const std::vector<size_t>& blocks) {
    std::vector<float> all(total * 2, 0.0f);
    size_t done = 0;
    for (size_t b = 0; done < total; ++b) {
        const size_t n = std::min(blocks[b % blocks.size()], total - done);
        mixer.Mix(all.data() + done * 2, n);
        done += n;
    }
    return all;
}

float leftAt(const std::vector<float>& buffer, size_t frame) { return buffer[frame * 2]; }

bool sameBits(const std::vector<float>& a, const std::vector<float>& b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

bool closeTo(float a, float b, float eps = 1e-6f) { return std::fabs(a - b) <= eps; }

// Whether every frame of [from, to) of a stereo buffer is exactly zero.
bool silentBetween(const std::vector<float>& buffer, size_t from, size_t to) {
    for (size_t i = from * 2; i < to * 2; ++i) {
        if (buffer[i] != 0.0f) return false;
    }
    return true;
}

// The largest difference between two neighbouring frames of the left channel in [from, to).
float largestStep(const std::vector<float>& buffer, size_t from, size_t to) {
    float largest = 0.0f;
    for (size_t f = from + 1; f < to; ++f) largest = std::max(largest, std::fabs(leftAt(buffer, f) - leftAt(buffer, f - 1)));
    return largest;
}

std::vector<AudioEvent> takeEvents(AudioMixer& mixer) {
    std::vector<AudioEvent> events;
    mixer.TakeEvents(events);
    return events;
}

size_t countKind(const std::vector<AudioEvent>& events, AudioEventKind kind) {
    return static_cast<size_t>(std::count_if(events.begin(), events.end(), [kind](const AudioEvent& e) { return e.kind == kind; }));
}

const std::vector<std::vector<size_t>> kBlockSplits = {{4096}, {64, 61, 7}, {1}};

// ---- Pause and resume ---------------------------------------------------------------------------------------------

void testPauseFreezesTheCursorAndResumeContinues() {
    for (const auto& blocks : kBlockSplits) {
        const AudioClip clip = sawClip(8000);
        AudioMixer subject(48000, 2);
        const AudioMixer::VoiceId voice = subject.Add(clip, false, 1.0f, 1.0f);
        // An unpaused twin, rendered far enough to be the oracle for every frame the subject plays.
        AudioMixer twin(48000, 2);
        twin.Add(clip, false, 1.0f, 1.0f);
        const std::vector<float> twinAll = render(twin, 3000, {4096});

        const std::vector<float> first = render(subject, 300, blocks);
        CHECK(sameBits(first, std::vector<float>(twinAll.begin(), twinAll.begin() + 600)));

        subject.Pause(voice);
        CHECK(subject.IsPaused(voice));
        CHECK(subject.IsPlaying(voice));   // a paused voice is still playing: it holds its slot and is never reaped
        const std::vector<float> paused = render(subject, 1000, blocks);
        // The ramp: the voice keeps rendering for 128 frames, fading to zero along a straight line.
        bool rampMatches = true;
        for (size_t k = 0; k < 128; ++k) {
            const float expected = sawAt(300 + k) * kCentre * (1.0f - static_cast<float>(k) / 128.0f);
            rampMatches = rampMatches && closeTo(leftAt(paused, k), expected);
        }
        CHECK(rampMatches);
        // After it, nothing: silent, and the cursor is where the ramp left it.
        CHECK(silentBetween(paused, 128, 1000));
        CHECK_EQ(subject.PositionOf(voice), 428.0);
        render(subject, 5000, blocks);
        CHECK_EQ(subject.PositionOf(voice), 428.0);

        subject.Resume(voice);
        CHECK(!subject.IsPaused(voice));
        const std::vector<float> resumed = render(subject, 1500, blocks);
        // It continues from frame 428: the first 128 frames ramp up, then it is bit-identical to the twin 428 frames on.
        bool upMatches = true;
        for (size_t k = 0; k < 128; ++k) {
            const float expected = leftAt(twinAll, 428 + k) * (static_cast<float>(k) / 128.0f);
            upMatches = upMatches && closeTo(leftAt(resumed, k), expected);
        }
        CHECK(upMatches);
        CHECK(sameBits(std::vector<float>(resumed.begin() + 256, resumed.end()),
                       std::vector<float>(twinAll.begin() + (428 + 128) * 2, twinAll.begin() + (428 + 1500) * 2)));
    }
}

void testNoStepIsLargerThanTheRampAllowsAtEitherEdgeOfAPause() {
    const AudioClip clip = levelClip(20000, 20000);
    AudioMixer mixer(48000, 2);
    const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
    render(mixer, 200, {4096});
    mixer.Pause(voice);
    const std::vector<float> down = render(mixer, 400, {37});
    // A fall from the level to zero over 128 frames: no neighbouring frames more than level/128 apart.
    const float level = levelOf(20000) * kCentre;
    CHECK(largestStep(down, 0, 400) <= level / 128.0f + 1e-6f);
    CHECK(closeTo(leftAt(down, 127), level / 128.0f, 1e-5f));
    mixer.Resume(voice);
    const std::vector<float> up = render(mixer, 400, {37});
    CHECK(largestStep(up, 0, 400) <= level / 128.0f + 1e-6f);
    CHECK(closeTo(leftAt(up, 399), level, 1e-6f));
}

void testAVoiceNobodyHasHeardPausesAtOnceAndAUnknownVoiceIsNothing() {
    AudioMixer mixer(48000, 2);
    const AudioClip clip = sawClip(1000);
    const AudioMixer::VoiceId voice = mixer.Add(clip, false, 1.0f, 1.0f);
    mixer.Pause(voice);
    const std::vector<float> out = render(mixer, 200, {64});
    CHECK(silentBetween(out, 0, 200));   // no ramp for a voice that has not been heard: nothing to be continuous with
    CHECK_EQ(mixer.PositionOf(voice), 0.0);
    mixer.Resume(voice);
    const std::vector<float> back = render(mixer, 10, {64});
    // Resumed before it was ever heard, it is simply a voice that plays: there is nothing to ramp from.
    CHECK(closeTo(leftAt(back, 0), sawAt(0) * kCentre));
    CHECK(closeTo(leftAt(back, 5), sawAt(5) * kCentre));
    mixer.Pause(9999);
    mixer.Resume(9999);
    CHECK(!mixer.IsPaused(9999));
    CHECK(!mixer.SeekSeconds(9999, 1.0));
}

void testAPausedVoiceHoldsItsDelayItsFadeAndItsLoop() {
    // A loop that would wrap, a fade that would finish and a start that would arrive: none of them moves while paused.
    const AudioClip clip = sawClip(100);
    AudioMixer mixer(48000, 2);
    const AudioMixer::VoiceId looping = mixer.Add(clip, true, 1.0f, 1.0f);
    render(mixer, 90, {4096});
    mixer.Pause(looping);
    render(mixer, 4000, {4096});
    // The ramp's 128 frames carried the cursor from 90 to 218: two wraps of a 100-frame loop, and it stopped at 18.
    CHECK_EQ(countKind(takeEvents(mixer), AudioEventKind::Looped), 2u);
    CHECK(mixer.IsPlaying(looping));
    CHECK_EQ(mixer.PositionOf(looping), 18.0);
    render(mixer, 4000, {4096});
    CHECK_EQ(mixer.PositionOf(looping), 18.0);
    CHECK(takeEvents(mixer).empty());   // frozen: nothing wraps, nothing is sent

    {
        // A start that is still to come waits for the resume: 200 of its 1000 frames went by before the pause, and 800 remain.
        const AudioClip level = levelClip(16384, 20000);
        AudioMixer delayed(48000, 2);
        AudioPlayParams params;
        params.loop = true;
        params.startDelaySeconds = 1000.0f / 48000.0f;
        const AudioMixer::VoiceId voice = delayed.Add(level, params);
        CHECK(silentBetween(render(delayed, 200, {64}), 0, 200));
        delayed.Pause(voice);
        CHECK(delayed.IsPaused(voice));
        CHECK(silentBetween(render(delayed, 5000, {4096}), 0, 5000));
        CHECK_EQ(delayed.PositionOf(voice), 0.0);
        delayed.Resume(voice);
        const std::vector<float> out = render(delayed, 1000, {64});
        CHECK(silentBetween(out, 0, 800));
        CHECK(closeTo(leftAt(out, 800), levelOf(16384) * kCentre));   // nobody had heard it: no ramp
        CHECK_EQ(delayed.PositionOf(voice), 200.0);
    }
    {
        // A fade that is half done waits too: its 480 frames had gone 200 when the pause began, and 128 more ran under its ramp.
        const AudioClip level = levelClip(16384, 20000);
        AudioMixer fading(48000, 2);
        const AudioMixer::VoiceId voice = fading.Add(level, true, 1.0f, 1.0f);
        render(fading, 100, {64});
        fading.FadeTo(voice, 0.0f, 0.01f);
        render(fading, 200, {64});
        fading.Pause(voice);
        render(fading, 5000, {64});
        CHECK(takeEvents(fading).empty());
        fading.Resume(voice);
        render(fading, 151, {64});   // 480 - (200 + 128) = 152 frames of the fade are left
        CHECK(takeEvents(fading).empty());
        render(fading, 1, {64});
        const std::vector<AudioEvent> events = takeEvents(fading);
        CHECK_EQ(events.size(), 1u);
        CHECK(events.size() == 1 && events[0].kind == AudioEventKind::FadeDone);
    }
}

void testAPauseThatIsRepeatedEveryFrameLandsAndAResumeInTheMiddleIsContinuous() {
    const AudioClip clip = levelClip(20000, 20000);
    const float level = levelOf(20000) * kCentre;
    {
        // The same Pause on every frame of the ramp: it must reach zero in 128 frames and not be restarted forever.
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        render(mixer, 100, {64});
        for (size_t f = 0; f < 200; ++f) {
            mixer.Pause(voice);
            const std::vector<float> one = render(mixer, 1, {1});
            if (f >= 128) CHECK(leftAt(one, 0) == 0.0f);
        }
        CHECK_EQ(mixer.PositionOf(voice), 228.0);
        for (size_t f = 0; f < 200; ++f) {
            mixer.Resume(voice);
            const std::vector<float> one = render(mixer, 1, {1});
            if (f >= 128) CHECK(closeTo(leftAt(one, 0), level));
        }
    }
    {
        // A resume half way down the ramp turns round from where the ramp had got to: no step, and the cursor never stopped.
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        render(mixer, 100, {64});
        mixer.Pause(voice);
        std::vector<float> all = render(mixer, 64, {64});
        mixer.Resume(voice);
        const std::vector<float> up = render(mixer, 300, {64});
        all.insert(all.end(), up.begin(), up.end());
        CHECK(largestStep(all, 0, 364) <= level / 128.0f + 1e-6f);
        CHECK(closeTo(leftAt(all, 63), level * (1.0f - 63.0f / 128.0f)));
        CHECK(closeTo(leftAt(all, 64), level * 0.5f));   // the ramp's value at its frame 64, which is where the turn began
        CHECK(closeTo(leftAt(all, 363), level));
        CHECK_EQ(mixer.PositionOf(voice), 100.0 + 364.0);
    }
}

void testAPauseOrAFadeOfAFinishedVoiceIsNothing() {
    const AudioClip clip = sawClip(10);
    AudioMixer mixer(48000, 2);
    const AudioMixer::VoiceId voice = mixer.Add(clip, false, 1.0f, 1.0f);
    render(mixer, 100, {64});
    CHECK(!mixer.IsPlaying(voice));
    takeEvents(mixer);
    mixer.Pause(voice);
    CHECK(!mixer.IsPaused(voice));
    mixer.Resume(voice);
    mixer.FadeTo(voice, 0.5f, 1.0f);
    mixer.StopWithFade(voice, 0.0f);
    mixer.SetLoopPointsSeconds(voice, 0.0, 0.0001);
    CHECK(takeEvents(mixer).empty());
    CHECK(!mixer.IsPlaying(voice));
}

void testAFadeThatIsRepeatedEveryFrameArrivesAndAFadeToAnotherVolumeReplacesIt() {
    const AudioClip clip = levelClip(16384, 20000);
    const float full = levelOf(16384) * kCentre;
    {
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        render(mixer, 10, {64});
        std::vector<float> all;
        for (size_t f = 0; f < 600; ++f) {
            mixer.FadeTo(voice, 0.0f, 0.01f);   // a script that asks for the same fade on every tick
            const std::vector<float> one = render(mixer, 1, {1});
            all.push_back(one[0]);
        }
        CHECK(closeTo(all[240], full * 0.5f));
        CHECK(closeTo(all[479], full * static_cast<float>(1.0 - 479.0 / 480.0)));
        CHECK(all[480] == 0.0f);
        CHECK_EQ(countKind(takeEvents(mixer), AudioEventKind::FadeDone), 1u);
    }
    {
        // Another volume replaces the fade from where it had got to; a StopWithFade is replaced by a fade, and the voice goes on.
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        render(mixer, 10, {64});
        mixer.StopWithFade(voice, 0.01f);
        render(mixer, 240, {64});
        mixer.FadeTo(voice, 0.5f, 0.01f);   // from 0.5 (half of the stop is gone) to 0.5: the stop is no more
        render(mixer, 2000, {64});
        CHECK(mixer.IsPlaying(voice));
        const std::vector<AudioEvent> events = takeEvents(mixer);
        CHECK_EQ(countKind(events, AudioEventKind::Finished), 0u);
        CHECK_EQ(countKind(events, AudioEventKind::FadeDone), 1u);
        CHECK(closeTo(leftAt(render(mixer, 1, {1}), 0), full * 0.5f));
    }
    {
        // A second StopWithFade does not move the end of the first.
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        render(mixer, 10, {64});
        mixer.StopWithFade(voice, 0.01f);
        render(mixer, 100, {64});
        mixer.StopWithFade(voice, 1.0f);
        render(mixer, 379, {64});
        CHECK(mixer.IsPlaying(voice));
        render(mixer, 1, {64});
        CHECK(!mixer.IsPlaying(voice));
    }
    {
        // A stop that was asked of a paused voice waits for the resume and then takes its time.
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        render(mixer, 10, {64});
        mixer.Pause(voice);
        render(mixer, 500, {64});
        mixer.StopWithFade(voice, 0.01f);
        render(mixer, 3000, {64});
        CHECK(mixer.IsPlaying(voice));
        CHECK(takeEvents(mixer).empty());
        mixer.Resume(voice);
        render(mixer, 479, {64});
        CHECK(mixer.IsPlaying(voice));
        render(mixer, 1, {64});
        CHECK(!mixer.IsPlaying(voice));
    }
}

void testAFadeAndTheCapAgreeOnWhatIsAudible() {
    const AudioClip clip = sawClip(5000);
    {
        // A voice fading to nothing no longer needs its slot: a second voice takes none from it.
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(1);
        const AudioMixer::VoiceId first = mixer.Add(clip, false, 1.0f, 1.0f);
        render(mixer, 10, {64});
        mixer.FadeTo(first, 0.0f, 0.01f);
        mixer.Add(clip, false, 1.0f, 1.0f);
        CHECK_EQ(mixer.Stats().stolen, 0u);
        CHECK(mixer.IsPlaying(first));
    }
    {
        // The control: with no fade the same two voices make the second take the first's place.
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(1);
        mixer.Add(clip, false, 1.0f, 1.0f);
        render(mixer, 10, {64});
        mixer.Add(clip, false, 1.0f, 1.0f);
        CHECK_EQ(mixer.Stats().stolen, 1u);
    }
}

void testAVoiceTakenFromInAPausedGroupFadesOutAndIsNotHeld() {
    const AudioClip clip = sawClip(20000);
    AudioMixer mixer(48000, 2);
    mixer.SetMaxVoices(1);
    AudioPlayParams low;
    low.priority = 10;
    low.group = AudioGroups::Sfx;
    low.volume = 0.5f;
    const AudioMixer::VoiceId first = mixer.Add(clip, low);
    render(mixer, 100, {64});
    mixer.FadeTo(first, 0.4f, 1.0f);   // a fade is moving it
    render(mixer, 100, {64});
    mixer.SetGroupPaused(AudioGroups::Sfx, true, 0.001f);
    render(mixer, 500, {64});
    AudioPlayParams high;
    high.priority = 200;
    high.group = AudioGroups::Music;
    high.volume = 0.5f;
    mixer.Add(clip, high);
    CHECK_EQ(mixer.Stats().stolen, 1u);
    CHECK_EQ(mixer.Stats().fading, 1u);
    CHECK(!mixer.IsPlaying(first));   // not there for a caller
    const std::vector<float> out = render(mixer, 400, {64});
    CHECK_EQ(mixer.Stats().fading, 0u);   // it went through its fade, which the group's pause did not hold
    CHECK(takeEvents(mixer).empty());
    CHECK(out.size() == 800);
}

void testAnOffsetAtTheEndOfALoopWrapsAndAFadeInOfASilentVoiceIsNone() {
    const AudioClip clip = sawClip(1000);
    {
        AudioMixer mixer(48000, 2);
        AudioPlayParams params;
        params.loop = true;
        params.startOffsetSeconds = 100.0f;
        const AudioMixer::VoiceId voice = mixer.Add(clip, params);
        CHECK(mixer.IsPlaying(voice));
        const std::vector<float> out = render(mixer, 4, {4});
        CHECK(closeTo(leftAt(out, 0), sawAt(0) * kCentre));
        CHECK_EQ(countKind(takeEvents(mixer), AudioEventKind::Looped), 1u);
    }
    {
        AudioMixer mixer(48000, 2);
        AudioPlayParams params;
        params.loop = true;
        params.volume = 0.0f;
        params.fadeInSeconds = 0.01f;
        mixer.Add(clip, params);
        render(mixer, 2000, {64});
        CHECK_EQ(countKind(takeEvents(mixer), AudioEventKind::FadeDone), 0u);
    }
    {
        // A fade-in is a fade like any other: SetParameters for the volume it is going to leaves it alone (the engine sets a voice's
        // parameters every frame), and another volume ends it.
        const AudioClip level = levelClip(16384, 20000);
        const float full = levelOf(16384) * kCentre;
        AudioMixer mixer(48000, 2);
        AudioPlayParams params;
        params.loop = true;
        params.volume = 0.8f;
        params.fadeInSeconds = 0.01f;
        const AudioMixer::VoiceId voice = mixer.Add(level, params);
        mixer.SetParameters(voice, 0.8f, 1.0f, 0.0f);
        const std::vector<float> out = render(mixer, 240, {64});
        CHECK(closeTo(leftAt(out, 239), full * 0.8f * static_cast<float>(239.0 / 480.0)));
        mixer.SetParameters(voice, 0.4f, 1.0f, 0.0f);
        const std::vector<float> after = render(mixer, 400, {64});
        const float from = 0.8f * static_cast<float>(240.0 / 480.0);
        CHECK(closeTo(leftAt(after, 0), full * from));
        CHECK(closeTo(leftAt(after, 399), full * 0.4f));
        CHECK(takeEvents(mixer).empty());   // the fade did not arrive, so it does not say so
    }
    {
        // A fade-in on a voice that has not been heard is cancelled by another volume at once.
        const AudioClip level = levelClip(16384, 20000);
        AudioMixer mixer(48000, 2);
        AudioPlayParams params;
        params.volume = 0.8f;
        params.fadeInSeconds = 0.01f;
        const AudioMixer::VoiceId voice = mixer.Add(level, params);
        mixer.SetParameters(voice, 0.3f, 1.0f, 0.0f);
        CHECK(closeTo(leftAt(render(mixer, 4, {4}), 0), levelOf(16384) * kCentre * 0.3f));
    }
}

void testASeekOfAVoiceThatIsStillWaitingMovesTheCursorAndKeepsTheDelay() {
    const AudioClip clip = sawClip(5000);
    AudioMixer mixer(48000, 2);
    AudioPlayParams params;
    params.startDelaySeconds = 500.0f / 48000.0f;
    const AudioMixer::VoiceId voice = mixer.Add(clip, params);
    CHECK(mixer.SeekSeconds(voice, 3000.0 / 48000.0));
    const std::vector<float> out = render(mixer, 800, {64});
    CHECK(silentBetween(out, 0, 500));
    CHECK(closeTo(leftAt(out, 500), sawAt(3000) * kCentre));
}

void testAGroupThatIsPausedBeforeAnyFrameIsPausedAtOnceAndAGainWithNoTimeIsTheUsualRamp() {
    const AudioClip clip = levelClip(16384, 30000);
    const float full = levelOf(16384) * kCentre;
    {
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        mixer.SetGroupPaused(AudioGroups::Sfx, true);
        CHECK(mixer.IsGroupPaused(AudioGroups::Sfx));
        CHECK(silentBetween(render(mixer, 300, {64}), 0, 300));
        CHECK_EQ(mixer.PositionOf(voice), 0.0);
        mixer.SetGroupPaused(AudioGroups::Sfx, false);
        CHECK(!mixer.IsGroupPaused(AudioGroups::Sfx));
        // The pause was at once because nothing had been rendered; the resume is a ramp of the default 20 ms, since 300 frames have been.
        const std::vector<float> back = render(mixer, 1200, {64});
        CHECK(leftAt(back, 0) == 0.0f);
        CHECK(closeTo(leftAt(back, 480), full * 0.5f));
        CHECK(closeTo(leftAt(back, 960), full));
    }
    for (const float seconds : {0.0f, -1.0f, kNaN}) {
        AudioMixer mixer(48000, 2);
        mixer.Add(clip, true, 1.0f, 1.0f);
        render(mixer, 10, {64});
        mixer.SetGroupGain(AudioGroups::Sfx, 0.5f, seconds);
        const std::vector<float> out = render(mixer, 300, {64});
        CHECK(closeTo(leftAt(out, 64), full * 0.75f));
        CHECK(closeTo(leftAt(out, 128), full * 0.5f));
    }
    {
        // A pause with no time is a step, which the caller asked for.
        AudioMixer mixer(48000, 2);
        mixer.Add(clip, true, 1.0f, 1.0f);
        render(mixer, 10, {64});
        mixer.SetGroupPaused(AudioGroups::Sfx, true, 0.0f);
        const std::vector<float> out = render(mixer, 100, {64});
        CHECK(silentBetween(out, 0, 100));
    }
    {
        // A NaN fade time is the default of 20 ms (960 frames at 48 kHz).
        AudioMixer mixer(48000, 2);
        mixer.Add(clip, true, 1.0f, 1.0f);
        render(mixer, 10, {64});
        mixer.SetGroupPaused(AudioGroups::Sfx, true, kNaN);
        const std::vector<float> out = render(mixer, 1200, {64});
        CHECK(closeTo(leftAt(out, 480), full * 0.5f));
        CHECK(silentBetween(out, 960, 1200));
    }
}

// ---- Seek ---------------------------------------------------------------------------------------------------------

void testSeekMovesTheCursorAndClampsAndIgnoresNaN() {
    for (const auto& blocks : kBlockSplits) {
        const AudioClip clip = sawClip(5000);
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, false, 1.0f, 1.0f);
        render(mixer, 100, blocks);

        CHECK(mixer.SeekSeconds(voice, 1500.0 / 48000.0));
        const std::vector<float> out = render(mixer, 50, blocks);
        bool fromThere = true;
        for (size_t k = 0; k < 50; ++k) fromThere = fromThere && closeTo(leftAt(out, k), sawAt(1500 + k) * kCentre);
        CHECK(fromThere);
        CHECK_EQ(mixer.PositionOf(voice), 1550.0);

        // A negative time is the start of the clip.
        CHECK(mixer.SeekSeconds(voice, -3.0));
        CHECK_EQ(mixer.PositionOf(voice), 0.0);
        // A NaN is ignored: false, and the cursor stays.
        render(mixer, 20, blocks);
        CHECK(!mixer.SeekSeconds(voice, std::numeric_limits<double>::quiet_NaN()));
        CHECK_EQ(mixer.PositionOf(voice), 20.0);
        // Past the end finishes the voice at once, with its event, and the voice is silent after it.
        takeEvents(mixer);
        CHECK(mixer.SeekSeconds(voice, 1.0e9));
        CHECK(!mixer.IsPlaying(voice));
        const std::vector<AudioEvent> events = takeEvents(mixer);
        CHECK_EQ(events.size(), 1u);
        CHECK(events.size() == 1 && events[0].kind == AudioEventKind::Finished && events[0].voice == voice);
        CHECK(silentBetween(render(mixer, 100, blocks), 0, 100));
        // A finished voice is not brought back by a seek.
        CHECK(!mixer.SeekSeconds(voice, 0.0));
        CHECK(!mixer.IsPlaying(voice));
    }
}

void testSeekWhilePausedMovesTheCursorAndStaysFrozen() {
    const AudioClip clip = sawClip(5000);
    AudioMixer mixer(48000, 2);
    const AudioMixer::VoiceId voice = mixer.Add(clip, false, 1.0f, 1.0f);
    render(mixer, 100, {64});
    mixer.Pause(voice);
    render(mixer, 300, {64});
    CHECK(mixer.SeekSeconds(voice, 3000.0 / 48000.0));
    CHECK(silentBetween(render(mixer, 300, {64}), 0, 300));
    CHECK_EQ(mixer.PositionOf(voice), 3000.0);
    mixer.Resume(voice);
    const std::vector<float> out = render(mixer, 300, {64});
    CHECK(closeTo(leftAt(out, 64), sawAt(3064) * kCentre * (64.0f / 128.0f)));
    CHECK(closeTo(leftAt(out, 200), sawAt(3200) * kCentre));
}

void testSeekOnALoopPastTheEndWrapsAtTheLoopStart() {
    const AudioClip clip = sawClip(4500);
    AudioMixer mixer(48000, 2);
    const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
    mixer.SetLoopPointsSeconds(voice, 750.0 / 48000.0, 3000.0 / 48000.0);
    render(mixer, 10, {64});
    CHECK(mixer.SeekSeconds(voice, 5.0));   // far past the end of the clip
    CHECK(mixer.IsPlaying(voice));
    const std::vector<float> out = render(mixer, 5, {64});
    CHECK(closeTo(leftAt(out, 0), sawAt(750) * kCentre));   // wrapped to the loop start on the first frame
    CHECK_EQ(countKind(takeEvents(mixer), AudioEventKind::Looped), 1u);
}

// ---- The loop flag and the loop points ----------------------------------------------------------------------------

void testSetLoopChangesALiveVoiceWithoutRestarting() {
    for (const auto& blocks : kBlockSplits) {
        const AudioClip clip = sawClip(1000);
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, false, 1.0f, 1.0f);
        render(mixer, 400, blocks);
        mixer.SetLoop(voice, true);
        CHECK_EQ(mixer.PositionOf(voice), 400.0);   // the cursor did not move
        const std::vector<float> out = render(mixer, 1500, blocks);
        CHECK(closeTo(leftAt(out, 0), sawAt(400) * kCentre));          // it carried on from where it was
        CHECK(closeTo(leftAt(out, 600), sawAt(0) * kCentre));          // wrapped at the end of the clip (frame 400 + 600 = 1000)
        CHECK(closeTo(leftAt(out, 700), sawAt(100) * kCentre));
        CHECK(mixer.IsPlaying(voice));
        CHECK_EQ(countKind(takeEvents(mixer), AudioEventKind::Looped), 1u);
        // Turned off again, it plays out the clip and ends.
        mixer.SetLoop(voice, false);
        render(mixer, 2000, blocks);
        CHECK(!mixer.IsPlaying(voice));
        CHECK_EQ(countKind(takeEvents(mixer), AudioEventKind::Finished), 1u);
    }
    // An id nobody has, and a finished voice, are nothing.
    AudioMixer mixer(48000, 2);
    mixer.SetLoop(77, true);
    const AudioClip clip = sawClip(10);
    const AudioMixer::VoiceId voice = mixer.Add(clip, false, 1.0f, 1.0f);
    render(mixer, 100, {64});
    mixer.SetLoop(voice, true);
    CHECK(!mixer.IsPlaying(voice));   // a finished voice is not brought back by a flag
}

void testLoopPointsWrapInsideTheClip() {
    for (const auto& blocks : kBlockSplits) {
        const AudioClip clip = sawClip(6000);
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        mixer.SetLoopPointsSeconds(voice, 1500.0 / 48000.0, 3000.0 / 48000.0);
        const std::vector<float> out = render(mixer, 8000, blocks);
        // The intro plays once (0 to 2999), then 1500 to 2999 over and over.
        bool matches = true;
        for (size_t i = 0; i < 8000; ++i) {
            const size_t source = i < 3000 ? i : 1500 + (i - 1500) % 1500;
            matches = matches && closeTo(leftAt(out, i), sawAt(source) * kCentre);
        }
        CHECK(matches);
        // 3000 + 1500 k frames in, k wraps have happened (the last one at the top of its frame).
        const size_t wraps = countKind(takeEvents(mixer), AudioEventKind::Looped);
        CHECK_EQ(wraps, 4u);   // frames 3000, 4500, 6000, 7500
    }
}

void testALoopKeepsTheFractionItOvershotByAndDoesNotDriftOverAThousandWraps() {
    const AudioClip clip = sawClip(600);
    AudioMixer mixer(48000, 2);
    // A step that is not a whole number of frames: 1.3 (pitch), over a loop [100, 400) that is 300 frames long.
    const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.3f);
    mixer.SetLoopPointsSeconds(voice, 100.0 / 48000.0, 400.0 / 48000.0);
    const double step = static_cast<double>(1.3f);
    // The points as the mixer reads them: seconds times the clip's rate, in double.
    const double a = (100.0 / 48000.0) * 48000.0;
    const double b = (400.0 / 48000.0) * 48000.0;
    // The oracle: the same arithmetic written out, a wrap carried out at the top of the frame.
    double cursor = 0.0;
    size_t wraps = 0;
    const size_t total = 300000;   // far more than a thousand wraps at 300 frames each
    std::vector<float> scratch(2 * 4096);
    size_t done = 0;
    while (done < total) {
        const size_t n = std::min<size_t>(4096, total - done);
        mixer.Mix(scratch.data(), n);
        for (size_t f = 0; f < n; ++f) {
            if (cursor >= b) {
                cursor = a + std::fmod(cursor - a, b - a);
                ++wraps;
            }
            cursor += step;
        }
        done += n;
    }
    CHECK(wraps > 1000);
    CHECK_EQ(mixer.PositionOf(voice), cursor);
    std::vector<AudioEvent> events;
    size_t seen = 0;
    while (mixer.TakeEvents(events) > 0) { seen += events.size(); events.clear(); }
    // The queue is bounded, so what was seen is the last 256 and the rest were counted as dropped.
    CHECK_EQ(seen + static_cast<size_t>(mixer.Stats().eventsDropped), wraps);
}

void testLoopPointsThatAreNotAPartOfTheClipAreTheWholeClip() {
    const AudioClip clip = sawClip(3000);
    // {start, end given in frames, the loop that results: [start, end)}
    const double table[][4] = {
        {0.0, 0.0, 0.0, 3000.0},          // nothing asked: the whole clip
        {1500.0, 1500.0, 0.0, 3000.0},    // an end that is not after the start: both are ignored
        {2250.0, 750.0, 0.0, 3000.0},     // an end before the start: the same
        {750.0, 90000.0, 750.0, 3000.0},  // an end past the clip's is the clip's end
        {-750.0, 1500.0, 0.0, 1500.0},    // a start below zero is zero
        {750.0, 0.0, 750.0, 3000.0},      // a start and no end
    };
    for (const auto& row : table) {
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        mixer.SetLoopPointsSeconds(voice, row[0] / 48000.0, row[1] / 48000.0);
        const std::vector<float> out = render(mixer, 8000, {4096});
        const auto start = static_cast<size_t>(row[2]);
        const auto end = static_cast<size_t>(row[3]);
        bool matches = true;
        for (size_t i = 0; i < 8000; ++i) {
            const size_t source = i < end ? i : start + (i - start) % (end - start);
            matches = matches && closeTo(leftAt(out, i), sawAt(source) * kCentre);
        }
        CHECK(matches);
    }
    // A NaN changes nothing.
    AudioMixer mixer(48000, 2);
    const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
    mixer.SetLoopPointsSeconds(voice, 750.0 / 48000.0, 1500.0 / 48000.0);
    mixer.SetLoopPointsSeconds(voice, std::numeric_limits<double>::quiet_NaN(), 0.001);
    mixer.SetLoopPointsSeconds(voice, 0.0, std::numeric_limits<double>::quiet_NaN());
    const std::vector<float> out = render(mixer, 3000, {4096});
    CHECK(closeTo(leftAt(out, 1500), sawAt(750) * kCentre));
}

void testTurningALoopOffPlaysOutTheTailAfterItsLoopEnd() {
    const AudioClip clip = sawClip(6000);
    AudioMixer mixer(48000, 2);
    const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
    mixer.SetLoopPointsSeconds(voice, 1500.0 / 48000.0, 3000.0 / 48000.0);
    render(mixer, 4000, {64});   // inside the loop, in its second pass
    mixer.SetLoop(voice, false);
    // From here it plays on to 3000 and then through the tail (3000 to 5999) to the end of the clip, and ends there.
    const double at = mixer.PositionOf(voice);
    CHECK(at >= 1500.0 && at <= 3000.0);
    const std::vector<float> out = render(mixer, 6000, {4096});
    const size_t left = static_cast<size_t>(6000.0 - at);
    CHECK(closeTo(leftAt(out, left - 1), sawAt(5999) * kCentre));
    CHECK(silentBetween(out, left, 6000));
    CHECK(!mixer.IsPlaying(voice));
}

// ---- Fades --------------------------------------------------------------------------------------------------------

void testALinearFadeIsSampleAccurate() {
    for (const auto& blocks : kBlockSplits) {
        const AudioClip clip = levelClip(16384, 20000);
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        render(mixer, 100, blocks);
        takeEvents(mixer);
        mixer.FadeTo(voice, 0.25f, 0.01f);   // 480 frames
        const std::vector<float> out = render(mixer, 1000, blocks);
        const float full = levelOf(16384) * kCentre;
        bool matches = true;
        for (size_t k = 0; k < 480; ++k) {
            const float volume = static_cast<float>(1.0 + (0.25 - 1.0) * (static_cast<double>(k) / 480.0));
            matches = matches && closeTo(leftAt(out, k), full * volume);
        }
        CHECK(matches);
        // At its target on exactly frame 480, and from then on.
        CHECK(closeTo(leftAt(out, 480), full * 0.25f, 1e-7f));
        CHECK(closeTo(leftAt(out, 999), full * 0.25f, 1e-7f));
        CHECK(!closeTo(leftAt(out, 479), full * 0.25f, 1e-7f));
        const std::vector<AudioEvent> events = takeEvents(mixer);
        CHECK_EQ(events.size(), 1u);
        CHECK(events.size() == 1 && events[0].kind == AudioEventKind::FadeDone && events[0].voice == voice);
    }
}

void testAnEqualPowerFadeFollowsTheSquareRootAtBothEnds() {
    const AudioClip clip = levelClip(16384, 20000);
    const float full = levelOf(16384) * kCentre;
    {
        // Up: 0.2 to 1.0, from + (to - from) * sqrt(t).
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 0.2f, 1.0f);
        render(mixer, 10, {64});
        mixer.FadeTo(voice, 1.0f, 0.01f, FadeShape::EqualPower);
        const std::vector<float> out = render(mixer, 600, {64});
        bool matches = true;
        for (size_t k = 0; k < 480; ++k) {
            const double t = static_cast<double>(k) / 480.0;
            matches = matches && closeTo(leftAt(out, k), full * static_cast<float>(0.2 + 0.8 * std::sqrt(t)));
        }
        CHECK(matches);
        CHECK(closeTo(leftAt(out, 480), full, 1e-7f));
    }
    {
        // Down: 1.0 to 0.2, to + (from - to) * sqrt(1 - t): the mirror that keeps power linear.
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        render(mixer, 10, {64});
        mixer.FadeTo(voice, 0.2f, 0.01f, FadeShape::EqualPower);
        const std::vector<float> out = render(mixer, 600, {64});
        bool matches = true;
        for (size_t k = 0; k < 480; ++k) {
            const double t = static_cast<double>(k) / 480.0;
            matches = matches && closeTo(leftAt(out, k), full * static_cast<float>(0.2 + 0.8 * std::sqrt(1.0 - t)));
        }
        CHECK(matches);
        CHECK(closeTo(leftAt(out, 480), full * 0.2f, 1e-7f));
    }
}

void testStopWithFadeFinishesTheVoiceAndSendsFadeDoneThenFinished() {
    for (const auto& blocks : kBlockSplits) {
        const AudioClip clip = levelClip(16384, 20000);
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        render(mixer, 50, blocks);
        takeEvents(mixer);
        mixer.StopWithFade(voice, 0.005f);   // 240 frames
        // 239 frames in, it is still playing; the 240th renders the last of the fade and ends it.
        const std::vector<float> first = render(mixer, 239, blocks);
        CHECK(mixer.IsPlaying(voice));
        CHECK(takeEvents(mixer).empty());
        CHECK(closeTo(leftAt(first, 238), levelOf(16384) * kCentre * static_cast<float>(1.0 - 238.0 / 240.0)));
        const std::vector<float> last = render(mixer, 1, blocks);
        CHECK(closeTo(leftAt(last, 0), levelOf(16384) * kCentre * static_cast<float>(1.0 - 239.0 / 240.0)));
        CHECK(!mixer.IsPlaying(voice));
        const std::vector<AudioEvent> events = takeEvents(mixer);
        CHECK_EQ(events.size(), 2u);
        CHECK(events.size() == 2 && events[0].kind == AudioEventKind::FadeDone && events[1].kind == AudioEventKind::Finished);
        CHECK(silentBetween(render(mixer, 200, blocks), 0, 200));
    }
}

void testANaNOrNegativeFadeTimeSnapsAndAFadeCanBeCancelledByAnotherVolume() {
    const AudioClip clip = levelClip(16384, 20000);
    const float full = levelOf(16384) * kCentre;
    for (const float seconds : {kNaN, -1.0f, 0.0f}) {
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        render(mixer, 10, {64});
        mixer.FadeTo(voice, 0.5f, seconds);
        const std::vector<AudioEvent> events = takeEvents(mixer);   // sent at once: nothing waits for a fade that is not coming
        CHECK_EQ(events.size(), 1u);
        CHECK(events.size() == 1 && events[0].kind == AudioEventKind::FadeDone);
        const std::vector<float> out = render(mixer, 4, {64});
        CHECK(closeTo(leftAt(out, 0), full * 0.5f, 1e-7f));   // on the very next frame
    }
    {
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        mixer.StopWithFade(voice, kNaN);
        CHECK(!mixer.IsPlaying(voice));
        const std::vector<AudioEvent> events = takeEvents(mixer);
        CHECK_EQ(events.size(), 2u);
        CHECK(events.size() == 2 && events[0].kind == AudioEventKind::FadeDone && events[1].kind == AudioEventKind::Finished);
    }
    {
        // SetParameters that asks for the volume the fade is heading to leaves it alone; another volume ends it, continuing from
        // where the fade had got to, and a fade that did not reach its target sends no FadeDone.
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        render(mixer, 10, {64});
        mixer.FadeTo(voice, 0.0f, 0.01f);
        render(mixer, 240, {64});
        mixer.SetParameters(voice, 0.0f, 1.0f, 0.0f);   // the fade's own target: no change requested
        const std::vector<float> still = render(mixer, 100, {64});
        CHECK(closeTo(leftAt(still, 0), full * 0.5f));   // frame 240 of the fade: 1 - 240/480
        CHECK(closeTo(leftAt(still, 99), full * static_cast<float>(1.0 - 339.0 / 480.0)));
        mixer.SetParameters(voice, 0.75f, 1.0f, 0.0f);   // a different volume, at frame 340 of the fade
        const float from = static_cast<float>(1.0 - 340.0 / 480.0);
        const std::vector<float> cut = render(mixer, 200, {64});
        bool matches = true;
        for (size_t k = 0; k < 128; ++k) {
            matches = matches && closeTo(leftAt(cut, k), full * (from + (0.75f - from) * (static_cast<float>(k) / 128.0f)));
        }
        CHECK(matches);
        CHECK(closeTo(leftAt(cut, 128), full * 0.75f));
        CHECK(closeTo(leftAt(cut, 199), full * 0.75f));
        CHECK(takeEvents(mixer).empty());
    }
}

void testAFadeInStartsWhenTheVoiceIsHeard() {
    const AudioClip clip = levelClip(16384, 20000);
    const float full = levelOf(16384) * kCentre;
    AudioMixer mixer(48000, 2);
    AudioPlayParams params;
    params.loop = true;
    params.volume = 0.8f;
    params.startDelaySeconds = 100.0f / 48000.0f;
    params.fadeInSeconds = 0.01f;   // 480 frames
    const AudioMixer::VoiceId voice = mixer.Add(clip, params);
    CHECK(voice != AudioMixer::kInvalidVoice);
    const std::vector<float> out = render(mixer, 800, {37});
    CHECK(silentBetween(out, 0, 100));
    bool matches = true;
    for (size_t k = 0; k < 480; ++k) {
        matches = matches && closeTo(leftAt(out, 100 + k), full * 0.8f * static_cast<float>(static_cast<double>(k) / 480.0));
    }
    CHECK(matches);
    CHECK(closeTo(leftAt(out, 100 + 480), full * 0.8f, 1e-7f));
    const std::vector<AudioEvent> events = takeEvents(mixer);
    CHECK_EQ(events.size(), 1u);
    CHECK(events.size() == 1 && events[0].kind == AudioEventKind::FadeDone);
}

// ---- A scheduled start --------------------------------------------------------------------------------------------

void testAScheduledStartIsSampleAccurateAcrossBlocks() {
    for (const auto& blocks : {std::vector<size_t>{500, 600}, std::vector<size_t>{776, 2}, std::vector<size_t>{1}, std::vector<size_t>{4096}}) {
        const AudioClip clip = sawClip(3000);
        AudioMixer mixer(48000, 2);
        AudioPlayParams params;
        params.startDelaySeconds = 777.0f / 48000.0f;
        const AudioMixer::VoiceId voice = mixer.Add(clip, params);
        const std::vector<float> out = render(mixer, 1500, blocks);
        CHECK(silentBetween(out, 0, 777));
        bool matches = true;
        for (size_t k = 0; k < 600; ++k) matches = matches && closeTo(leftAt(out, 777 + k), sawAt(k) * kCentre);
        CHECK(matches);
        CHECK_EQ(mixer.PositionOf(voice), 723.0);   // 1500 - 777 frames of the clip were played
    }
}

void testTheStartDelayCountsOutputFramesAtTheMixersRate() {
    // A clip at 24 kHz into a 48 kHz mixer, delayed by 10 ms: 480 OUTPUT frames, whatever the clip's rate.
    const AudioClip clip = sawClip(2000, 24000);
    AudioMixer mixer(48000, 2);
    AudioPlayParams params;
    params.startDelaySeconds = 0.01f;
    mixer.Add(clip, params);
    const std::vector<float> out = render(mixer, 700, {128});
    CHECK(silentBetween(out, 0, 480));
    CHECK(closeTo(leftAt(out, 480), sawAt(0) * kCentre));
    CHECK(closeTo(leftAt(out, 482), sawAt(1) * kCentre));   // two output frames are one source frame
    // A NaN or negative delay is none.
    for (const float delay : {kNaN, -2.0f}) {
        AudioMixer other(48000, 2);
        AudioPlayParams p;
        p.startDelaySeconds = delay;
        other.Add(clip, p);
        CHECK(closeTo(leftAt(render(other, 4, {4}), 0), sawAt(0) * kCentre));
    }
}

void testAStartOffsetEntersTheClipAndOneAtTheEndFinishesAtOnce() {
    const AudioClip clip = sawClip(9000);
    {
        AudioMixer mixer(48000, 2);
        AudioPlayParams params;
        params.startOffsetSeconds = 0.125f;   // 6000 frames, exactly
        const AudioMixer::VoiceId voice = mixer.Add(clip, params);
        CHECK_EQ(mixer.PositionOf(voice), 6000.0);
        const std::vector<float> out = render(mixer, 4, {4});
        CHECK(closeTo(leftAt(out, 0), sawAt(6000) * kCentre));
    }
    {
        AudioMixer mixer(48000, 2);
        AudioPlayParams params;
        params.startOffsetSeconds = 100.0f;
        const AudioMixer::VoiceId voice = mixer.Add(clip, params);
        render(mixer, 4, {4});
        CHECK(!mixer.IsPlaying(voice));
        CHECK_EQ(countKind(takeEvents(mixer), AudioEventKind::Finished), 1u);
    }
}

// ---- Position, duration and events --------------------------------------------------------------------------------

void testPositionAndDurationAreInSecondsOfTheClip() {
    const AudioClip clip = sawClip(24000, 24000);   // one second of a 24 kHz clip
    AudioMixer mixer(48000, 2);
    const AudioMixer::VoiceId voice = mixer.Add(clip, false, 1.0f, 1.0f);
    CHECK_EQ(mixer.DurationSecondsOf(voice), 1.0);
    CHECK_EQ(mixer.PositionSecondsOf(voice), 0.0);
    render(mixer, 24000, {4096});   // half a second of output is a quarter... of the clip at 0.5 source frames per output frame
    CHECK_EQ(mixer.PositionSecondsOf(voice), 0.5);
    CHECK_EQ(mixer.PositionSecondsOf(4242), -1.0);
    CHECK_EQ(mixer.DurationSecondsOf(4242), -1.0);
}

void testAVirtualVoiceKeepsItsPositionAndSendsItsEventsAsAnAudibleOneWould() {
    for (const float volume : {1.0f, 0.0f}) {
        const AudioClip clip = sawClip(1000);
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, volume, 1.0f);
        render(mixer, 2500, {64, 100});
        CHECK_EQ(mixer.PositionOf(voice), 500.0);
        CHECK_EQ(countKind(takeEvents(mixer), AudioEventKind::Looped), 2u);
        mixer.Pause(voice);
        render(mixer, 1000, {64});
        const double frozen = mixer.PositionOf(voice);
        render(mixer, 1000, {64});
        CHECK_EQ(mixer.PositionOf(voice), frozen);
        CHECK(mixer.SeekSeconds(voice, 750.0 / 48000.0));
        CHECK_EQ(mixer.PositionOf(voice), 750.0);
    }
}

void testFinishedIsSentOnceInTheBlockThatRendersTheLastFrame() {
    const AudioClip clip = sawClip(300);
    AudioMixer mixer(48000, 2);
    const AudioMixer::VoiceId voice = mixer.Add(clip, false, 1.0f, 1.0f);
    render(mixer, 299, {299});
    CHECK(takeEvents(mixer).empty());
    render(mixer, 1, {1});   // the 300th frame, the last of the clip
    const std::vector<AudioEvent> events = takeEvents(mixer);
    CHECK_EQ(events.size(), 1u);
    CHECK(events.size() == 1 && events[0].kind == AudioEventKind::Finished && events[0].voice == voice);
    render(mixer, 1000, {64});
    CHECK(takeEvents(mixer).empty());   // once
}

void testTheEventQueueIsBoundedAndKeepsTheNewestAndCountsWhatItDropped() {
    // A two-frame loop wraps every two frames: 1000 wraps in 2000 frames, then it is turned off and finishes.
    const AudioClip clip = sawClip(2);
    AudioMixer mixer(48000, 2);
    const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
    render(mixer, 2000, {64});
    mixer.SetLoop(voice, false);
    render(mixer, 10, {64});
    std::vector<AudioEvent> events;
    CHECK_EQ(mixer.TakeEvents(events), static_cast<size_t>(AudioVoiceLimits::kEventQueue));
    CHECK_EQ(events.size(), static_cast<size_t>(AudioVoiceLimits::kEventQueue));
    // The newest is kept: the Finished is the last one, and the 255 before it are wraps.
    CHECK(!events.empty() && events.back().kind == AudioEventKind::Finished);
    CHECK_EQ(countKind(events, AudioEventKind::Looped), 255u);
    // 999 wraps (at frames 2, 4 ... 1998) and the Finished: 1000 events, 256 kept.
    CHECK_EQ(mixer.Stats().eventsDropped, 744u);
    // Taken once, gone: a second take is empty.
    CHECK_EQ(mixer.TakeEvents(events), 0u);
}

void testAVoiceThatWasRemovedOrTakenByTheCapSendsNoFinished() {
    const AudioClip clip = sawClip(5000);
    {
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, false, 1.0f, 1.0f);
        render(mixer, 100, {64});
        mixer.Remove(voice);
        render(mixer, 100, {64});
        CHECK(takeEvents(mixer).empty());
    }
    {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(1);
        AudioPlayParams low;
        low.priority = 10;
        const AudioMixer::VoiceId first = mixer.Add(clip, low);
        render(mixer, 100, {64});
        AudioPlayParams high;
        high.priority = 200;
        mixer.Add(clip, high);
        CHECK_EQ(mixer.Stats().stolen, 1u);
        CHECK(first != AudioMixer::kInvalidVoice);
        render(mixer, 400, {64});
        CHECK(takeEvents(mixer).empty());   // the stolen voice faded out under its replacement and said nothing
    }
}

// ---- Group pause and a group's gain over a time -------------------------------------------------------------------

void testAPausedGroupFreezesOnlyItsVoicesAndRampsIntoSilence() {
    for (const auto& blocks : kBlockSplits) {
        const AudioClip clip = sawClip(8000);
        AudioMixer subject(48000, 2);
        // Quiet enough that the two never sum past full scale, where the mixer's clamp would hide the difference.
        AudioPlayParams sfx;
        sfx.group = AudioGroups::Sfx;
        sfx.volume = 0.4f;
        AudioPlayParams music;
        music.group = AudioGroups::Music;
        music.volume = 0.4f;
        const AudioMixer::VoiceId sfxVoice = subject.Add(clip, sfx);
        const AudioMixer::VoiceId musicVoice = subject.Add(clip, music);
        // The twin has only the music voice, and nothing is ever paused in it.
        AudioMixer twin(48000, 2);
        twin.Add(clip, music);
        render(subject, 200, blocks);
        render(twin, 200, blocks);

        subject.SetGroupPaused(AudioGroups::Sfx, true, 0.01f);   // 480 frames
        CHECK(subject.IsGroupPaused(AudioGroups::Sfx));
        CHECK(!subject.IsGroupPaused(AudioGroups::Music));
        const std::vector<float> paused = render(subject, 1200, blocks);
        const std::vector<float> musicOnly = render(twin, 1200, blocks);
        // What is left of the Sfx voice is the difference between the two: a straight ramp to zero over 480 frames.
        bool ramp = true;
        for (size_t k = 0; k < 480; ++k) {
            const float expected = sawAt(200 + k) * kCentre * 0.4f * (1.0f - static_cast<float>(k) / 480.0f);
            ramp = ramp && closeTo(leftAt(paused, k) - leftAt(musicOnly, k), expected, 1e-6f);
        }
        CHECK(ramp);
        CHECK(sameBits(std::vector<float>(paused.begin() + 480 * 2, paused.end()), std::vector<float>(musicOnly.begin() + 480 * 2, musicOnly.end())));
        CHECK_EQ(subject.PositionOf(sfxVoice), 200.0 + 480.0);
        CHECK_EQ(subject.PositionOf(musicVoice), 200.0 + 1200.0);

        subject.SetGroupPaused(AudioGroups::Sfx, false, 0.01f);
        const std::vector<float> back = render(subject, 1000, blocks);
        const std::vector<float> musicBack = render(twin, 1000, blocks);
        bool up = true;
        for (size_t k = 0; k < 480; ++k) {
            const float expected = sawAt(680 + k) * kCentre * 0.4f * (static_cast<float>(k) / 480.0f);
            up = up && closeTo(leftAt(back, k) - leftAt(musicBack, k), expected, 1e-6f);
        }
        CHECK(up);
        CHECK_EQ(subject.PositionOf(sfxVoice), 680.0 + 1000.0);
    }
}

void testMastersPauseFreezesEveryVoiceAndAGroupsGainCanFadeOverATime() {
    const AudioClip clip = levelClip(16384, 30000);
    const float full = levelOf(16384) * kCentre;
    AudioMixer mixer(48000, 2);
    mixer.Add(clip, true, 1.0f, 1.0f);
    render(mixer, 10, {64});
    mixer.SetGroupPaused(AudioGroups::Master, true, 0.001f);   // 48 frames
    const std::vector<float> out = render(mixer, 300, {64});
    CHECK(closeTo(leftAt(out, 24), full * 0.5f));
    CHECK(silentBetween(out, 48, 300));
    mixer.SetGroupPaused(AudioGroups::Master, false, 0.001f);
    CHECK(closeTo(leftAt(render(mixer, 200, {64}), 199), full));

    AudioMixer other(48000, 2);
    other.Add(clip, true, 1.0f, 1.0f);
    render(other, 10, {64});
    other.SetGroupGain(AudioGroups::Sfx, 0.5f, 0.01f);   // over 480 frames, not 128
    CHECK_EQ(other.GroupGain(AudioGroups::Sfx), 0.5f);
    const std::vector<float> fade = render(other, 600, {64});
    CHECK(closeTo(leftAt(fade, 240), full * 0.75f));
    CHECK(closeTo(leftAt(fade, 480), full * 0.5f));
    CHECK(closeTo(leftAt(fade, 599), full * 0.5f));
}

void testTheTransportCallsOfAnAbsentVoiceAndOfNaNAreNothing() {
    AudioMixer mixer(48000, 2);
    mixer.FadeTo(12, 0.5f, 1.0f);
    mixer.StopWithFade(12, 1.0f);
    mixer.SetLoopPointsSeconds(12, 0.0, 1.0);
    mixer.SetGroupPaused(200, true);
    CHECK(!mixer.IsGroupPaused(200));
    CHECK(takeEvents(mixer).empty());
    const AudioClip clip = levelClip(16384, 20000);
    const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
    mixer.FadeTo(voice, kNaN, 0.01f);   // a NaN volume is silence, as everywhere in the mixer
    render(mixer, 480, {64});
    CHECK(closeTo(leftAt(render(mixer, 4, {4}), 0), 0.0f, 1e-9f));
}

// ---- The engine's calls, on a headless engine ---------------------------------------------------------------------

AudioEngineOptions headlessOptions(uint32_t rate = 48000) {
    AudioEngineOptions options;
    options.headless = true;
    options.sampleRate = rate;
    options.autoPump = false;
    return options;
}

void testTheEngineForwardsTheTransportOfAVoice() {
    AudioEngine engine(headlessOptions());
    engine.AddClip("generated:saw", sawClip(48000));
    const AudioEngine::VoiceId voice = engine.Play("generated:saw", false, 1.0f, 1.0f);
    CHECK(voice != AudioEngine::kInvalidVoice);
    CHECK_EQ(engine.VoiceDurationSeconds(voice), 1.0);
    engine.PumpHeadless(100);
    CHECK_EQ(engine.VoicePositionSeconds(voice), 100.0 / 48000.0);

    engine.PauseVoice(voice);
    CHECK(engine.IsVoicePaused(voice));
    engine.PumpHeadless(1000);
    CHECK_EQ(engine.VoicePositionSeconds(voice), 228.0 / 48000.0);   // 128 frames of ramp, then frozen
    engine.ResumeVoice(voice);
    CHECK(!engine.IsVoicePaused(voice));

    CHECK(engine.SeekVoice(voice, 0.5));
    CHECK_EQ(engine.VoicePositionSeconds(voice), 0.5);
    CHECK(!engine.SeekVoice(voice, std::numeric_limits<double>::quiet_NaN()));

    // A fade and a stop with a fade, reported through PollEvents in order.
    std::vector<AudioEvent> events;
    engine.FadeVoice(voice, 0.5f, 0.001f);   // 48 frames
    engine.PumpHeadless(100);
    CHECK_EQ(engine.PollEvents(events), 1u);
    CHECK(events.size() == 1 && events[0].kind == AudioEventKind::FadeDone && events[0].voice == voice);
    events.clear();
    engine.StopVoiceWithFade(voice, 0.001f);
    engine.PumpHeadless(100);
    CHECK_EQ(engine.PollEvents(events), 2u);
    CHECK(events.size() == 2 && events[0].kind == AudioEventKind::FadeDone && events[1].kind == AudioEventKind::Finished);
    CHECK(!engine.IsVoicePlaying(voice));

    // A voice the engine does not hold is nothing, and says so.
    engine.PauseVoice(777);
    engine.ResumeVoice(777);
    engine.FadeVoice(777, 0.5f, 1.0f);
    engine.StopVoiceWithFade(777, 1.0f);
    engine.SetVoiceLoop(777, true);
    engine.SetVoiceLoopPoints(777, 0.0, 1.0);
    CHECK(!engine.IsVoicePaused(777));
    CHECK(!engine.SeekVoice(777, 0.1));
    CHECK_EQ(engine.VoicePositionSeconds(777), -1.0);
    CHECK_EQ(engine.VoiceDurationSeconds(777), -1.0);
    CHECK_EQ(engine.PollEvents(events), 0u);
}

void testAPlayWithAScheduledStartAndAFadeInReachesTheMixer() {
    AudioEngine engine(headlessOptions());
    engine.AddClip("generated:level", levelClip(16384, 48000));
    AudioPlayParams params;
    params.loop = true;
    params.volume = 0.5f;
    params.startDelaySeconds = 0.01f;   // 480 frames
    params.fadeInSeconds = 0.01f;
    const AudioEngine::VoiceId voice = engine.Play("generated:level", params);
    CHECK(voice != AudioEngine::kInvalidVoice);
    std::vector<float> out(2 * 1200);
    engine.PumpHeadless(1200, out.data());
    CHECK(silentBetween(out, 0, 480));
    CHECK(closeTo(leftAt(out, 480 + 240), levelOf(16384) * kCentre * 0.25f));   // half way up a fade to 0.5
    CHECK(closeTo(leftAt(out, 480 + 480), levelOf(16384) * kCentre * 0.5f, 1e-7f));
}

void testAVoiceLoopSetThroughTheEngineIsWhatTheEngineBelievesAndAComponentStillWins() {
    AudioEngine engine(headlessOptions());
    engine.AddClip("generated:saw", sawClip(2000));
    const AudioEngine::VoiceId voice = engine.Play("generated:saw", false, 1.0f, 1.0f);
    engine.SetVoiceLoop(voice, true);
    engine.PumpHeadless(5000);
    CHECK(engine.IsVoicePlaying(voice));   // a loop: five thousand frames of a two thousand frame clip
    // The engine's record was brought along, so a component that still says "not a loop" is a CHANGE for SetVoiceMode, and ends it.
    // (Had the record stayed at false, the component's false would have looked like nothing to say and the loop would have lived.)
    engine.SetVoiceMode(voice, false, AudioGroups::Sfx, 128);
    engine.PumpHeadless(5000);
    CHECK(!engine.IsVoicePlaying(voice));
}

void testLoopPointsThroughTheEngineWrapInsideTheClip() {
    AudioEngine engine(headlessOptions());
    engine.AddClip("generated:saw", sawClip(6000));
    const AudioEngine::VoiceId voice = engine.Play("generated:saw", true, 1.0f, 1.0f);
    engine.SetVoiceLoopPoints(voice, 1500.0 / 48000.0, 3000.0 / 48000.0);
    std::vector<float> out(2 * 4000);
    engine.PumpHeadless(4000, out.data());
    CHECK(closeTo(leftAt(out, 3000), sawAt(1500) * kCentre));
    CHECK(closeTo(leftAt(out, 3999), sawAt(2499) * kCentre));
}

void testGroupPauseAndTheSimulationsPause() {
    AudioEngine engine(headlessOptions());
    engine.AddClip("generated:saw", sawClip(48000));
    AudioPlayParams sfx;
    sfx.loop = true;
    sfx.group = AudioGroups::Sfx;
    AudioPlayParams music = sfx;
    music.group = AudioGroups::Music;
    AudioPlayParams ui = sfx;
    ui.group = AudioGroups::Ui;
    const AudioEngine::VoiceId sfxVoice = engine.Play("generated:saw", sfx);
    const AudioEngine::VoiceId musicVoice = engine.Play("generated:saw", music);
    const AudioEngine::VoiceId uiVoice = engine.Play("generated:saw", ui);
    engine.PumpHeadless(100);

    // Who follows the simulation by default.
    CHECK(!engine.GroupPausesWithSimulation(AudioGroups::Master));
    CHECK(!engine.GroupPausesWithSimulation(AudioGroups::Music));
    CHECK(engine.GroupPausesWithSimulation(AudioGroups::Sfx));
    CHECK(!engine.GroupPausesWithSimulation(AudioGroups::Ui));
    CHECK(engine.GroupPausesWithSimulation(AudioGroups::Voice));
    CHECK(engine.GroupPausesWithSimulation(AudioGroups::Ambient));
    const uint8_t custom = engine.DefineGroup("Footsteps");
    CHECK(engine.GroupPausesWithSimulation(custom));
    CHECK(!engine.GroupPausesWithSimulation(200));

    CHECK(!engine.IsSimulationPaused());
    engine.SetSimulationPaused(true);
    CHECK(engine.IsSimulationPaused());
    CHECK(engine.IsGroupPaused(AudioGroups::Sfx));
    CHECK(!engine.IsGroupPaused(AudioGroups::Music));
    CHECK(!engine.IsGroupPaused(AudioGroups::Ui));
    engine.PumpHeadless(3000);
    // The default 20 ms ramp is 960 frames; then Sfx stands still and Music and Ui go on.
    CHECK_EQ(engine.VoicePositionSeconds(sfxVoice), (100.0 + 960.0) / 48000.0);
    CHECK_EQ(engine.VoicePositionSeconds(musicVoice), 3100.0 / 48000.0);
    CHECK_EQ(engine.VoicePositionSeconds(uiVoice), 3100.0 / 48000.0);

    // A call that repeats itself is nothing, and an explicit pause outlasts the simulation's.
    engine.SetSimulationPaused(true);
    engine.SetGroupPaused(AudioGroups::Music, true, 0.001f);
    CHECK(engine.IsGroupPaused(AudioGroups::Music));
    engine.SetSimulationPaused(false);
    CHECK(!engine.IsGroupPaused(AudioGroups::Sfx));
    CHECK(engine.IsGroupPaused(AudioGroups::Music));
    engine.PumpHeadless(3000);
    CHECK(engine.VoicePositionSeconds(sfxVoice) > 4000.0 / 48000.0);   // it plays again
    CHECK_EQ(engine.VoicePositionSeconds(musicVoice), (3100.0 + 48.0) / 48000.0);   // and the explicit pause held Music
    engine.SetGroupPaused(AudioGroups::Music, false);
    engine.SetSimulationPaused(true);
    CHECK(!engine.IsGroupPaused(AudioGroups::Music));   // Music does not follow

    // A group made to stop following, and one made to.
    engine.SetGroupPausesWithSimulation(AudioGroups::Sfx, false);
    CHECK(!engine.IsGroupPaused(AudioGroups::Sfx));
    engine.SetGroupPausesWithSimulation(AudioGroups::Music, true);
    CHECK(engine.IsGroupPaused(AudioGroups::Music));
    engine.SetGroupPausesWithSimulation(200, true);   // no such slot
    engine.SetGroupPaused(200, true);
    CHECK(!engine.IsGroupPaused(200));
    CHECK(!engine.GroupPausesWithSimulation(200));
}

void testAGroupsGainOverATimeThroughTheEngine() {
    AudioEngine engine(headlessOptions());
    engine.AddClip("generated:level", levelClip(16384, 48000));
    engine.Play("generated:level", true, 1.0f, 1.0f);
    engine.PumpHeadless(10);
    engine.SetGroupGain(AudioGroups::Sfx, 0.5f, 0.01f);
    CHECK_EQ(engine.GetGroupGain(AudioGroups::Sfx), 0.5f);
    std::vector<float> out(2 * 600);
    engine.PumpHeadless(600, out.data());
    CHECK(closeTo(leftAt(out, 240), levelOf(16384) * kCentre * 0.75f));
    CHECK(closeTo(leftAt(out, 480), levelOf(16384) * kCentre * 0.5f));
}

void testTheSimulationsPauseReachesTheVoicesOfSourcesAndALoopsPositionStandsStill() {
    AudioEngine engine(headlessOptions());
    engine.AddClip("generated:saw", sawClip(48000));
    entt::registry registry;
    const auto addSource = [&](const char* group) {
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        auto& source = registry.emplace<AudioSourceComponent>(entity);
        source.soundFile = "generated:saw";
        source.loop = true;
        source.group = group;
        source.spatialBlend = 0.0f;
        return entity;
    };
    const entt::entity effect = addSource("Sfx");
    const entt::entity music = addSource("Music");
    AudioSystem::Update(registry, engine, 0.0f);
    const uint32_t effectVoice = registry.get<AudioSourceComponent>(effect).voice;
    const uint32_t musicVoice = registry.get<AudioSourceComponent>(music).voice;
    CHECK(effectVoice != AudioEngine::kInvalidVoice && musicVoice != AudioEngine::kInvalidVoice);
    engine.PumpHeadless(480);
    engine.SetSimulationPaused(true);
    engine.PumpHeadless(4000);
    AudioSystem::Update(registry, engine, 0.0f);   // the system's own per-frame calls do not undo it
    engine.PumpHeadless(4000);
    CHECK_EQ(engine.VoicePositionSeconds(effectVoice), (480.0 + 960.0) / 48000.0);
    CHECK_EQ(engine.VoicePositionSeconds(musicVoice), 8480.0 / 48000.0);
    engine.SetSimulationPaused(false);
    engine.PumpHeadless(2000);
    CHECK(engine.VoicePositionSeconds(effectVoice) > 2000.0 / 48000.0 + 1440.0 / 48000.0 - 1e-9);
}

} // namespace

static void runTests() {
    // Pause and resume
    testPauseFreezesTheCursorAndResumeContinues();
    testNoStepIsLargerThanTheRampAllowsAtEitherEdgeOfAPause();
    testAVoiceNobodyHasHeardPausesAtOnceAndAUnknownVoiceIsNothing();
    testAPausedVoiceHoldsItsDelayItsFadeAndItsLoop();
    testAPauseThatIsRepeatedEveryFrameLandsAndAResumeInTheMiddleIsContinuous();
    testAPauseOrAFadeOfAFinishedVoiceIsNothing();
    // Seek
    testSeekMovesTheCursorAndClampsAndIgnoresNaN();
    testSeekWhilePausedMovesTheCursorAndStaysFrozen();
    testSeekOnALoopPastTheEndWrapsAtTheLoopStart();
    // The loop flag and points
    testSetLoopChangesALiveVoiceWithoutRestarting();
    testLoopPointsWrapInsideTheClip();
    testALoopKeepsTheFractionItOvershotByAndDoesNotDriftOverAThousandWraps();
    testLoopPointsThatAreNotAPartOfTheClipAreTheWholeClip();
    testTurningALoopOffPlaysOutTheTailAfterItsLoopEnd();
    // Fades
    testALinearFadeIsSampleAccurate();
    testAnEqualPowerFadeFollowsTheSquareRootAtBothEnds();
    testStopWithFadeFinishesTheVoiceAndSendsFadeDoneThenFinished();
    testANaNOrNegativeFadeTimeSnapsAndAFadeCanBeCancelledByAnotherVolume();
    testAFadeInStartsWhenTheVoiceIsHeard();
    testAFadeThatIsRepeatedEveryFrameArrivesAndAFadeToAnotherVolumeReplacesIt();
    testAFadeAndTheCapAgreeOnWhatIsAudible();
    testAVoiceTakenFromInAPausedGroupFadesOutAndIsNotHeld();
    testAnOffsetAtTheEndOfALoopWrapsAndAFadeInOfASilentVoiceIsNone();
    // A scheduled start
    testAScheduledStartIsSampleAccurateAcrossBlocks();
    testASeekOfAVoiceThatIsStillWaitingMovesTheCursorAndKeepsTheDelay();
    testTheStartDelayCountsOutputFramesAtTheMixersRate();
    testAStartOffsetEntersTheClipAndOneAtTheEndFinishesAtOnce();
    // Position, duration, events
    testPositionAndDurationAreInSecondsOfTheClip();
    testAVirtualVoiceKeepsItsPositionAndSendsItsEventsAsAnAudibleOneWould();
    testFinishedIsSentOnceInTheBlockThatRendersTheLastFrame();
    testTheEventQueueIsBoundedAndKeepsTheNewestAndCountsWhatItDropped();
    testAVoiceThatWasRemovedOrTakenByTheCapSendsNoFinished();
    // Groups
    testAPausedGroupFreezesOnlyItsVoicesAndRampsIntoSilence();
    testAGroupThatIsPausedBeforeAnyFrameIsPausedAtOnceAndAGainWithNoTimeIsTheUsualRamp();
    testMastersPauseFreezesEveryVoiceAndAGroupsGainCanFadeOverATime();
    testTheTransportCallsOfAnAbsentVoiceAndOfNaNAreNothing();
    // The engine's calls
    testTheEngineForwardsTheTransportOfAVoice();
    testAPlayWithAScheduledStartAndAFadeInReachesTheMixer();
    testAVoiceLoopSetThroughTheEngineIsWhatTheEngineBelievesAndAComponentStillWins();
    testLoopPointsThroughTheEngineWrapInsideTheClip();
    testGroupPauseAndTheSimulationsPause();
    testAGroupsGainOverATimeThroughTheEngine();
    testTheSimulationsPauseReachesTheVoicesOfSourcesAndALoopsPositionStandsStill();
}

TEST_MAIN("test_audiotransport", 571)

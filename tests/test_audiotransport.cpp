// S11: the transport of a voice (pause, seek, a live loop flag, loop points, fades, a scheduled start, position and events),
// the engine's calls for them and for group pause, the deterministic AudioLedger, the guarded hash fold, the script audio
// block and the formats a clip can come from.
//
// Every expectation is computed by code in THIS file from the numbers the test chose, never by asking the code under test what
// it would do. The mixer is driven through its own Mix() and an engine through PumpHeadless: no device, no thread, so a block
// is exactly as long as the test says and a run is the same on every machine.

#include "AudioFixtures.hpp"
#include "AudioStreamFixtures.hpp"
#include "Mp3Fixtures.hpp"
#include "TestHarness.hpp"
#include "core/AudioClipInfo.hpp"
#include "core/AudioEngine.hpp"
#include "core/AudioLedger.hpp"
#include "core/AudioMixer.hpp"
#include "core/AudioSystem.hpp"
#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/LaunchOptions.hpp"
#include "core/Log.hpp"
#include "core/PlayMode.hpp"
#include "core/RecordingSession.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptPluginApi.h"
#include "core/ScriptRegistry.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"
#include "core/TimeControl.hpp"
#include "core/TimeTravelDebugger.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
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

// ---- THE AUDIO LEDGER (S11, stage 3) ---------------------------------------------------------------------------------
//
// A tick of 1/64 s is exact in a float and in a double, and at 48 kHz it is 750 frames, so every number below is an integer and a
// finish tick is the quotient. The expectations that are not integers are computed here by the same double recurrence the ledger
// is specified to use, written out again in this file.

constexpr float kTick = 0.015625f;

// What a tick of the ledger consumes of a clip at `rate`, at `pitch`: the recurrence, in this file's own arithmetic.
int recurrenceFinishTick(double frames, double rate, double pitch) {
    double elapsed = 0.0;
    for (int tick = 1; tick < 1000000; ++tick) {
        elapsed += rate * pitch * static_cast<double>(kTick);
        if (elapsed >= frames) return tick;
    }
    return -1;
}

void rememberClip(const std::string& name, uint64_t frames, uint32_t rate = 48000) {
    AudioClipInfo::Remember(name, AudioClipInfo::Info{frames, rate, 1});
}

// A registry with a ledger in it, and the ticks to run it.
struct LedgerWorld {
    entt::registry registry;
    AudioLedger& ledger() { return AudioLedger::For(registry); }
    void tick(int count = 1) {
        for (int i = 0; i < count; ++i) AudioLedger::Tick(registry, kTick);
    }
    // Ticks until the handle reads finished, and says which tick that was (0 if it never did within `limit`).
    int ticksToFinish(AudioHandle handle, int limit = 100000) {
        for (int t = 1; t <= limit; ++t) {
            tick();
            if (ledger().WasFinished(handle)) return t;
        }
        return 0;
    }
};

namespace fs = std::filesystem;

fs::path scratchDir() {
    const fs::path dir = fs::temp_directory_path() / "supersonic-s11-ledger-tests";
    std::error_code ignored;
    fs::create_directories(dir, ignored);
    return dir;
}

bool writeBytesTo(const fs::path& path, const uint8_t* first, size_t count) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(first), static_cast<std::streamsize>(count));
    return static_cast<bool>(out);
}

// Card HK19: the trap a streamed track has to get round. A file nothing declared is DECODED WHOLE by the length service the first time the ledger
// asks for it (a tick), whatever the engine then does with it.
void testAPlayThroughTheLedgerDecodesAnUndeclaredLongClipWholeForItsLength() {
    AudioClipInfo::Clear();
    const fs::path file = scratchDir() / "long-undeclared.ogg";
    CHECK(writeBytesTo(file, AudioStreamFixtures::kPagesOgg, sizeof(AudioStreamFixtures::kPagesOgg)));
    const uint64_t before = AudioClipInfo::WholeDecodes();
    LedgerWorld w;
    const AudioHandle handle = w.ledger().Play(file.string(), AudioPlayParams{});
    CHECK(handle != 0);
    CHECK_EQ(AudioClipInfo::WholeDecodes(), before + 1);
    AudioClipInfo::Info info;
    CHECK(AudioClipInfo::Get(file.string(), info));
    CHECK_EQ(info.frames, uint64_t{33075});
    CHECK_EQ(info.channels, uint16_t{2});
    CHECK_EQ(info.loopStart, uint64_t{4000});
    CHECK_EQ(info.loopEnd, uint64_t{24000});
    CHECK_EQ(AudioClipInfo::WholeDecodes(), before + 1);   // and keeps the answer
    std::error_code ignored;
    fs::remove(file, ignored);
}

// Declared streamed, the same file is measured from its headers: no whole decode, the same three numbers and the same loop.
void testADeclaredStreamIsMeasuredWithoutDecodingItWhole() {
    AudioClipInfo::Clear();
    const fs::path file = scratchDir() / "long-declared.ogg";
    CHECK(writeBytesTo(file, AudioStreamFixtures::kPagesOgg, sizeof(AudioStreamFixtures::kPagesOgg)));
    CHECK(!AudioClipInfo::IsStreamed(file.string()));
    AudioClipInfo::Declare(file.string(), true);
    CHECK(AudioClipInfo::IsStreamed(file.string()));

    const uint64_t before = AudioClipInfo::WholeDecodes();
    LedgerWorld w;
    const AudioHandle handle = w.ledger().Play(file.string(), AudioPlayParams{});
    CHECK(handle != 0);
    AudioClipInfo::Info info;
    CHECK(AudioClipInfo::Get(file.string(), info));
    CHECK_EQ(info.frames, uint64_t{33075});
    CHECK_EQ(info.sampleRate, 22050u);
    CHECK_EQ(info.channels, uint16_t{2});
    CHECK_EQ(info.loopStart, uint64_t{4000});
    CHECK_EQ(info.loopEnd, uint64_t{24000});
    CHECK_EQ(AudioClipInfo::WholeDecodes(), before);

    // An unload or a reload of the file forgets the answer, not the declaration: the next ask probes again.
    AudioClipInfo::ForgetDecoded(file.string());
    CHECK(AudioClipInfo::IsStreamed(file.string()));
    CHECK(AudioClipInfo::Get(file.string(), info));
    CHECK_EQ(AudioClipInfo::WholeDecodes(), before);
    AudioClipInfo::Forget(file.string());
    CHECK(AudioClipInfo::IsStreamed(file.string()));

    // A file the headers cannot prove (a page gone from the middle) is decoded for its length, and says what the decode says.
    const fs::path damaged = scratchDir() / "damaged-declared.ogg";
    std::vector<uint8_t> bytes(AudioStreamFixtures::kPagesOgg, AudioStreamFixtures::kPagesOgg + sizeof(AudioStreamFixtures::kPagesOgg));
    bytes.erase(bytes.begin() + 5000, bytes.begin() + 5700);
    CHECK(writeBytesTo(damaged, bytes.data(), bytes.size()));
    AudioClipInfo::Declare(damaged.string(), true);
    AudioClip whole;
    std::string error;
    CHECK(AudioClip::LoadForLength(damaged.string(), whole, error));
    CHECK(AudioClipInfo::Get(damaged.string(), info));
    CHECK_EQ(AudioClipInfo::WholeDecodes(), before + 1);
    CHECK_EQ(info.frames, whole.frames());

    // A declaration taken back, and a Clear, are no declaration.
    AudioClipInfo::Declare(file.string(), false);
    CHECK(!AudioClipInfo::IsStreamed(file.string()));
    AudioClipInfo::Declare(file.string(), true);
    AudioClipInfo::Clear();
    CHECK(!AudioClipInfo::IsStreamed(file.string()));
    std::error_code ignored;
    fs::remove(file, ignored);
    fs::remove(damaged, ignored);
}

// A 16-bit PCM WAV file of `clip` (mono or stereo), for the paths a clip can come from.
bool writeWavFile(const fs::path& path, const AudioClip& clip) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    const auto put32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    const auto put16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    out.write("RIFF", 4);
    put32(static_cast<uint32_t>(36 + clip.pcm.size()));
    out.write("WAVEfmt ", 8);
    put32(16);
    put16(1);
    put16(static_cast<uint16_t>(clip.channels));
    put32(clip.sampleRate);
    put32(clip.sampleRate * clip.channels * 2);
    put16(static_cast<uint16_t>(clip.channels * 2));
    put16(16);
    out.write("data", 4);
    put32(static_cast<uint32_t>(clip.pcm.size()));
    out.write(reinterpret_cast<const char*>(clip.pcm.data()), static_cast<std::streamsize>(clip.pcm.size()));
    return static_cast<bool>(out);
}

void testTheClipInfoServiceKnowsWhatItIsToldForgetsAndCachesAFailure() {
    AudioClipInfo::Clear();
    AudioClipInfo::Info info{7, 7, 7};
    CHECK(!AudioClipInfo::Get("generated:nobody-told-me", info));
    CHECK_EQ(info.frames, uint64_t{0});
    CHECK_EQ(info.sampleRate, 0u);
    CHECK_EQ(info.channels, uint16_t{0});

    AudioClipInfo::Remember("generated:told", AudioClipInfo::Info{1234, 44100, 2});
    CHECK(AudioClipInfo::Get("generated:told", info));
    CHECK_EQ(info.frames, uint64_t{1234});
    CHECK_EQ(info.sampleRate, 44100u);
    CHECK_EQ(info.channels, uint16_t{2});

    // What it is told again replaces what it knew; a clip of no frames is a clip that could not be read, and says zeros.
    AudioClipInfo::Remember("generated:told", AudioClipInfo::Info{99, 22050, 1});
    CHECK(AudioClipInfo::Get("generated:told", info));
    CHECK_EQ(info.frames, uint64_t{99});
    CHECK_EQ(info.sampleRate, 22050u);
    AudioClipInfo::Remember("generated:told", AudioClipInfo::Info{0, 22050, 1});
    CHECK(!AudioClipInfo::Get("generated:told", info));
    CHECK_EQ(info.frames, uint64_t{0});
    CHECK_EQ(info.sampleRate, 0u);   // zeros, not what it was told: the ledger reads it as one thing
    AudioClipInfo::Remember("generated:told", AudioClipInfo::Info{50, 48000, 1});
    AudioClipInfo::Forget("generated:told");
    CHECK(!AudioClipInfo::Get("generated:told", info));   // forgotten: it is a name and not a file, so there is nothing to find

    // A failure is cached: a file that appears later is not looked at until the name is forgotten.
    const fs::path late = scratchDir() / "late.wav";
    std::error_code ignored;
    fs::remove(late, ignored);
    CHECK(!AudioClipInfo::Get(late.string(), info));
    CHECK(writeWavFile(late, sawClip(2400)));
    CHECK(!AudioClipInfo::Get(late.string(), info));
    AudioClipInfo::Forget(late.string());
    CHECK(AudioClipInfo::Get(late.string(), info));
    CHECK_EQ(info.frames, uint64_t{2400});
    CHECK_EQ(info.sampleRate, 48000u);
    CHECK_EQ(info.channels, uint16_t{1});
    // And a success is kept: the file can go, and the answer stays.
    fs::remove(late, ignored);
    CHECK(AudioClipInfo::Get(late.string(), info));
    CHECK_EQ(info.frames, uint64_t{2400});

    // Clear drops everything, successes and failures.
    AudioClipInfo::Clear();
    CHECK(!AudioClipInfo::Get(late.string(), info));
}

void testTheEngineTeachesAndForgetsTheLengthOfWhatItHolds() {
    AudioClipInfo::Clear();
    AudioEngine engine(headlessOptions());
    AudioClipInfo::Info info;
    engine.AddClip("generated:added", sawClip(1234, 44100));
    CHECK(AudioClipInfo::Get("generated:added", info));
    CHECK_EQ(info.frames, uint64_t{1234});
    CHECK_EQ(info.sampleRate, 44100u);
    CHECK_EQ(info.channels, uint16_t{1});
    engine.AddClip("generated:added", sawClip(2000));   // replaced
    CHECK(AudioClipInfo::Get("generated:added", info));
    CHECK_EQ(info.frames, uint64_t{2000});
    CHECK_EQ(info.sampleRate, 48000u);

    // A clip the engine decoded from a file is remembered too, so the file may go and the answer stays.
    const fs::path file = scratchDir() / "loaded.wav";
    CHECK(writeWavFile(file, sawClip(3100)));
    CHECK(engine.LoadClip(file.string()) != nullptr);
    std::error_code ignored;
    fs::remove(file, ignored);
    CHECK(AudioClipInfo::Get(file.string(), info));
    CHECK_EQ(info.frames, uint64_t{3100});

    // Unloading forgets: the name is now only a path, and the path is gone.
    CHECK(engine.UnloadClip(file.string()));
    CHECK(!AudioClipInfo::Get(file.string(), info));

    // ReloadClip forgets even a FILE the engine never held (a ledger voice can have asked for it first): the file changed, and the next ask looks at it.
    entt::registry registry;
    const fs::path asked = scratchDir() / "asked-first.wav";
    CHECK(writeWavFile(asked, sawClip(700)));
    CHECK(AudioClipInfo::Get(asked.string(), info));
    CHECK_EQ(info.frames, uint64_t{700});
    CHECK(writeWavFile(asked, sawClip(900)));
    AudioSystem::ReloadClip(registry, engine, asked.string());
    CHECK(AudioClipInfo::Get(asked.string(), info));
    CHECK_EQ(info.frames, uint64_t{900});
    fs::remove(asked, ignored);

    // What the game TOLD it does not go with an unload or a reload: the review of S11 (finding 2). A name a game made has no file to look at again, and
    // the ledger reading it as zero frames after a presentation-side UnloadClip is a simulation that depends on what the frame did.
    AudioClipInfo::Remember("generated:only-told", AudioClipInfo::Info{10, 48000, 1});
    AudioSystem::ReloadClip(registry, engine, "generated:only-told");
    CHECK(AudioClipInfo::Get("generated:only-told", info));
    CHECK_EQ(info.frames, uint64_t{10});
    AudioSystem::ReloadClip(registry, engine, "generated:added");
    CHECK(AudioClipInfo::Get("generated:added", info));
    CHECK_EQ(info.frames, uint64_t{2000});
}

void testWhatAGameTellsTheLengthServiceIsNotForgottenByAnUnloadOrAReload() {
    // Review finding 2. A clip a game made (AudioEngine::AddClip: no file) is told to the length service, and a presentation-side UnloadClip or
    // ReloadClip used to Forget it, so the NEXT ledger Play of that name read zero frames: a windowed run that unloaded and a run that never did (a
    // headless one, one with no engine) answered differently for one recording. A length learnt from a FILE is still forgotten with the file.
    AudioClipInfo::Clear();
    AudioEngine engine(headlessOptions());
    engine.AddClip("generated:boom", levelClip(8000, 48000));
    {
        LedgerWorld w;
        const AudioHandle first = w.ledger().Play("generated:boom", AudioPlayParams{});
        CHECK_EQ(w.ledger().Entries()[0].frames, uint64_t{48000});
        CHECK(first != 0u);
        CHECK(engine.UnloadClip("generated:boom"));
        const AudioHandle second = w.ledger().Play("generated:boom", AudioPlayParams{});
        CHECK(second != 0u);
        CHECK_MSG(w.ledger().Entries()[1].frames == 48000u, "a clip the game made is the same length after the engine unloaded it");
    }
    {
        entt::registry registry;
        engine.AddClip("generated:boom", levelClip(8000, 48000));
        AudioSystem::ReloadClip(registry, engine, "generated:boom");
        AudioClipInfo::Info info;
        CHECK_MSG(AudioClipInfo::Get("generated:boom", info) && info.frames == 48000u, "and after a reload");
    }
    {
        // The game's own word is the law over what an engine decodes: a file the engine loads under a name the game told does not change its length.
        const fs::path file = scratchDir() / "told-over-file.wav";
        CHECK(writeWavFile(file, levelClip(1000, 3000)));
        AudioClipInfo::Remember(file.string(), AudioClipInfo::Info{111, 48000, 1});
        AudioEngine other(headlessOptions());
        CHECK(other.LoadClip(file.string()) != nullptr);
        AudioClipInfo::Info info;
        CHECK(AudioClipInfo::Get(file.string(), info));
        CHECK_MSG(info.frames == 111u, "a decode does not replace what the game told");
        AudioClipInfo::Forget(file.string());
        CHECK_MSG(AudioClipInfo::Get(file.string(), info) && info.frames == 3000u, "and an explicit Forget does, and the file is read");
        // A decoded entry is replaced by the next decode, and forgotten by ForgetDecoded, and a failure is too.
        AudioClipInfo::RememberDecoded(file.string(), AudioClipInfo::Info{222, 48000, 1});
        CHECK(AudioClipInfo::Get(file.string(), info) && info.frames == 222u);
        AudioClipInfo::ForgetDecoded(file.string());
        CHECK_MSG(AudioClipInfo::Get(file.string(), info) && info.frames == 3000u, "ForgetDecoded drops what was decoded, so the file is read again");
        std::error_code ignored;
        fs::remove(file, ignored);
        AudioClipInfo::ForgetDecoded(file.string());
        CHECK(!AudioClipInfo::Get(file.string(), info));   // the file is gone: a failure, cached
        CHECK(writeWavFile(file, levelClip(1000, 4000)));
        CHECK_MSG(!AudioClipInfo::Get(file.string(), info), "a failure is cached until it is forgotten");
        AudioClipInfo::ForgetDecoded(file.string());
        CHECK_MSG(AudioClipInfo::Get(file.string(), info) && info.frames == 4000u, "and ForgetDecoded forgets a failure");
        fs::remove(file, ignored);
    }
}



void testHandlesAreACounterFromOneAndHandleZeroOrAnUnknownOneIsInert() {
    rememberClip("generated:len", 3000);
    LedgerWorld w;
    AudioLedger& ledger = w.ledger();
    CHECK_EQ(ledger.NextHandle(), 1u);
    CHECK_EQ(ledger.EntryCount(), size_t{0});
    const AudioHandle a = ledger.Play("generated:len", AudioPlayParams{});
    const AudioHandle b = ledger.Play("generated:len", AudioPlayParams{});
    CHECK_EQ(a, 1u);
    CHECK_EQ(b, 2u);
    CHECK_EQ(ledger.NextHandle(), 3u);

    // Handle 0 and a handle nobody was given are nothing: they answer no and change not one bit of state.
    const uint64_t before = StateHash::Compute(w.registry);
    for (const AudioHandle h : {AudioHandle{0}, AudioHandle{999}}) {
        ledger.Stop(h, 1.0f);
        ledger.Stop(h, 0.0f);
        ledger.SetVolume(h, 0.1f, 0.0f);
        ledger.SetVolume(h, 0.1f, 1.0f);
        ledger.SetPitch(h, 2.0f);
        ledger.Pause(h, true);
        ledger.Seek(h, 1.0f);
        CHECK(!ledger.IsPlaying(h));
        CHECK(!ledger.WasFinished(h));
        CHECK_EQ(ledger.ElapsedFrames(h), -1.0);
        CHECK_EQ(ledger.VolumeOf(h), -1.0f);
    }
    CHECK_EQ(StateHash::Compute(w.registry), before);

    AudioLedger::Reset(w.registry);
    CHECK_EQ(ledger.NextHandle(), 1u);
    CHECK_EQ(ledger.EntryCount(), size_t{0});
    CHECK(!ledger.IsPlaying(a));   // a handle from before the reset is nobody's
    CHECK_EQ(ledger.Play("generated:len", AudioPlayParams{}), 1u);
}

void testTheFinishTickIsTheRecurrenceAndWasFinishedIsOneTick() {
    struct Case { uint64_t frames; uint32_t rate; float pitch; };
    const std::vector<Case> cases = {
        {3000, 48000, 1.0f},      // an exact multiple of a tick's 750 frames: tick 4, from the closed form as well
        {3001, 48000, 1.0f},      // one frame past it: tick 5
        {2999, 48000, 1.0f},      // one frame short: tick 4
        {3000, 44100, 1.0f},      // another rate: 689.0625 frames a tick
        {3000, 48000, 2.0f},
        {3000, 48000, 0.25f},     // clamped to 0.5
        {3000, 48000, 4.0f},      // clamped to 2
        {3000, 48000, kNaN},      // a NaN is 1
        {100000, 22050, 1.5f},
        {1, 48000, 1.0f},         // a clip shorter than a tick
    };
    for (const Case& c : cases) {
        rememberClip("generated:case", c.frames, c.rate);
        LedgerWorld w;
        AudioPlayParams params;
        params.pitch = c.pitch;
        const AudioHandle h = w.ledger().Play("generated:case", params);
        const double pitch = std::isnan(c.pitch) ? 1.0 : std::clamp(static_cast<double>(c.pitch), 0.5, 2.0);
        const int expected = recurrenceFinishTick(static_cast<double>(c.frames), c.rate, pitch);
        CHECK(expected > 0);
        // Playing at every tick before it, and finished at it: the edge.
        bool playingBefore = true;
        for (int t = 1; t < expected; ++t) {
            w.tick();
            playingBefore = playingBefore && w.ledger().IsPlaying(h) && !w.ledger().WasFinished(h);
        }
        CHECK(playingBefore);
        w.tick();
        CHECK(!w.ledger().IsPlaying(h));
        CHECK(w.ledger().WasFinished(h));
        w.tick();
        CHECK(!w.ledger().IsPlaying(h));
        CHECK(!w.ledger().WasFinished(h));   // one tick, and then it is gone
        CHECK_EQ(w.ledger().EntryCount(), size_t{0});   // retired
    }
    // The closed form where a boundary falls: 3000 frames at 750 a tick is tick 4, and the double recurrence says so too.
    CHECK_EQ(recurrenceFinishTick(3000.0, 48000.0, 1.0), 4);
    CHECK_EQ(recurrenceFinishTick(3001.0, 48000.0, 1.0), 5);
}

void testPauseSeekPitchAndDelayMoveTheFinishTickByTheirOwnTerms() {
    rememberClip("generated:long", 3000);

    // A pause of k ticks delays the end by k, and holds every number it has.
    {
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:long", AudioPlayParams{});
        w.tick();
        CHECK_EQ(w.ledger().ElapsedFrames(h), 750.0);
        w.ledger().Pause(h, true);
        w.tick();
        const uint64_t paused = StateHash::Compute(w.registry);
        w.tick(2);
        CHECK_EQ(StateHash::Compute(w.registry), paused);   // nothing moved in three paused ticks
        CHECK_EQ(w.ledger().ElapsedFrames(h), 750.0);
        CHECK(w.ledger().IsPlaying(h));
        w.ledger().Pause(h, true);   // again: a call made every tick changes nothing
        CHECK_EQ(StateHash::Compute(w.registry), paused);
        w.ledger().Pause(h, false);
        CHECK_EQ(w.ticksToFinish(h), 3);   // 1500, 2250, 3000
    }
    // A pitch changed in the middle: 750 at 1, then 1500 a tick.
    {
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:long", AudioPlayParams{});
        w.tick();
        w.ledger().SetPitch(h, 2.0f);
        w.tick();
        CHECK_EQ(w.ledger().ElapsedFrames(h), 2250.0);
        CHECK(w.ledger().IsPlaying(h));
        w.tick();   // 3750 >= 3000
        CHECK(w.ledger().WasFinished(h));
        w.ledger().SetPitch(h, 0.5f);   // a finished sound is not changed
        CHECK_EQ(w.ledger().ElapsedFrames(h), 3750.0);
    }
    // Seek: in the clip's own seconds, clamped, a NaN ignored, the end of a one-shot is its end.
    {
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:long", AudioPlayParams{});
        w.ledger().Seek(h, 0.03125f);
        CHECK_EQ(w.ledger().ElapsedFrames(h), 1500.0);
        w.ledger().Seek(h, kNaN);
        CHECK_EQ(w.ledger().ElapsedFrames(h), 1500.0);
        w.ledger().Seek(h, -3.0f);
        CHECK_EQ(w.ledger().ElapsedFrames(h), 0.0);
        w.ledger().Seek(h, 100.0f);
        CHECK_EQ(w.ledger().ElapsedFrames(h), 3000.0);   // clamped into the clip
        CHECK(w.ledger().IsPlaying(h));
        w.tick();
        CHECK(w.ledger().WasFinished(h));   // a one-shot at its end is over at the next tick, even while paused
    }
    {
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:long", AudioPlayParams{});
        w.ledger().Pause(h, true);
        w.ledger().Seek(h, 100.0f);
        w.tick();
        CHECK(w.ledger().WasFinished(h));
    }
    // A loop that is sought to its end wraps at the next tick, and never finishes.
    {
        LedgerWorld w;
        AudioPlayParams loop;
        loop.loop = true;
        const AudioHandle h = w.ledger().Play("generated:long", loop);
        w.ledger().Seek(h, 100.0f);
        w.tick();
        CHECK_EQ(w.ledger().ElapsedFrames(h), 750.0);   // 3000 + 750 - 3000
        w.tick(5000);
        CHECK(w.ledger().IsPlaying(h));
        CHECK(w.ledger().ElapsedFrames(h) >= 0.0 && w.ledger().ElapsedFrames(h) < 3000.0);
        // 5001 ticks of 750 frames, wrapped by subtraction: the same number the recurrence gives.
        double expected = 750.0;
        for (int t = 0; t < 5000; ++t) {
            expected += 750.0;
            while (expected >= 3000.0) expected -= 3000.0;
        }
        CHECK_EQ(w.ledger().ElapsedFrames(h), expected);
    }
    // A start delay is waited out first, and what is left of its tick is what is heard: 1.5 ticks of delay.
    {
        LedgerWorld w;
        AudioPlayParams delayed;
        delayed.startDelaySeconds = 0.0234375f;
        const AudioHandle h = w.ledger().Play("generated:long", delayed);
        w.tick();
        CHECK_EQ(w.ledger().ElapsedFrames(h), 0.0);
        w.tick();
        CHECK_EQ(w.ledger().ElapsedFrames(h), 375.0);
        w.ledger().Pause(h, true);   // a paused sound waits for nothing
        AudioPlayParams waiting;
        waiting.startDelaySeconds = 0.03125f;
        const AudioHandle g = w.ledger().Play("generated:long", waiting);
        w.ledger().Pause(g, true);
        w.tick(10);
        CHECK_EQ(w.ledger().ElapsedFrames(g), 0.0);
        w.ledger().Pause(g, false);
        w.tick(2);
        CHECK_EQ(w.ledger().ElapsedFrames(g), 0.0);   // its two ticks of delay, only now
        w.tick();
        CHECK_EQ(w.ledger().ElapsedFrames(g), 750.0);
    }
    // A NaN or negative delay is none; an offset enters the clip, clamped; one at the end is over at the first tick.
    {
        LedgerWorld w;
        AudioPlayParams bad;
        bad.startDelaySeconds = kNaN;
        bad.startOffsetSeconds = -1.0f;
        const AudioHandle h = w.ledger().Play("generated:long", bad);
        w.tick();
        CHECK_EQ(w.ledger().ElapsedFrames(h), 750.0);
        AudioPlayParams offset;
        offset.startOffsetSeconds = 0.03125f;
        const AudioHandle g = w.ledger().Play("generated:long", offset);
        CHECK_EQ(w.ledger().ElapsedFrames(g), 1500.0);   // at once, before any tick
        CHECK_EQ(w.ticksToFinish(g), 2);
        AudioPlayParams past;
        past.startOffsetSeconds = 10.0f;
        const AudioHandle k = w.ledger().Play("generated:long", past);
        CHECK_EQ(w.ledger().ElapsedFrames(k), 3000.0);
        CHECK_EQ(w.ticksToFinish(k), 1);
        AudioPlayParams nan;
        nan.startOffsetSeconds = kNaN;
        CHECK_EQ(w.ledger().ElapsedFrames(w.ledger().Play("generated:long", nan)), 0.0);
    }
}

void testStopFadesAndVolumeFadesAreCountedInTicks() {
    rememberClip("generated:very-long", 1000000);
    // A stop with a time ends at the tick its fade has run out: 0.0625 s is four ticks.
    {
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:very-long", AudioPlayParams{});
        w.ledger().Stop(h, 0.0625f);
        CHECK(w.ledger().IsPlaying(h));
        w.tick(3);
        CHECK(w.ledger().IsPlaying(h));
        w.tick();
        CHECK(w.ledger().WasFinished(h));
    }
    // A stop with no time (zero, negative, NaN) ends at the next tick, and overrides a fade that was running; a second stop with a
    // time does not start the first one again.
    for (const float none : {0.0f, -2.0f, kNaN}) {
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:very-long", AudioPlayParams{});
        w.ledger().Stop(h, none);
        w.tick();
        CHECK(w.ledger().WasFinished(h));
    }
    {
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:very-long", AudioPlayParams{});
        w.ledger().Stop(h, 0.0625f);
        w.tick(2);
        w.ledger().Stop(h, 0.0625f);   // a second stop of a sound that is stopping changes nothing: it still ends at tick 4
        w.tick();
        CHECK(w.ledger().IsPlaying(h));
        w.tick();
        CHECK(w.ledger().WasFinished(h));
    }
    {
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:very-long", AudioPlayParams{});
        w.ledger().Stop(h, 0.0625f);
        w.tick(2);
        w.ledger().Stop(h, 0.0f);   // no time is now
        w.tick();
        CHECK(w.ledger().WasFinished(h));
    }
    // A stop with a time on a paused sound waits for the resume; one with no time does not.
    {
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:very-long", AudioPlayParams{});
        w.ledger().Pause(h, true);
        w.ledger().Stop(h, 0.03125f);
        w.tick(5);
        CHECK(w.ledger().IsPlaying(h));
        w.ledger().Pause(h, false);
        w.tick();
        CHECK(w.ledger().IsPlaying(h));
        w.tick();
        CHECK(w.ledger().WasFinished(h));
        const AudioHandle g = w.ledger().Play("generated:very-long", AudioPlayParams{});
        w.ledger().Pause(g, true);
        w.ledger().Stop(g, 0.0f);
        w.tick();
        CHECK(w.ledger().WasFinished(g));
    }
    // A stop that begins while the start delay is running is counted after it.
    {
        LedgerWorld w;
        AudioPlayParams delayed;
        delayed.startDelaySeconds = 0.0625f;
        const AudioHandle h = w.ledger().Play("generated:very-long", delayed);
        w.ledger().Stop(h, 0.03125f);
        w.tick(5);   // 4 ticks of delay, then one of the stop's two
        CHECK(w.ledger().IsPlaying(h));
        w.tick();
        CHECK(w.ledger().WasFinished(h));
    }
    // The clip can end before the stop's fade does: a short clip with a long stop is over when the clip is.
    {
        LedgerWorld w;
        rememberClip("generated:short", 1500);
        const AudioHandle h = w.ledger().Play("generated:short", AudioPlayParams{});
        w.ledger().Stop(h, 10.0f);
        CHECK_EQ(w.ticksToFinish(h), 2);
    }

    // A volume fade moves the volume a tick at a time, along the straight line, and lands exactly on its target.
    {
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:very-long", AudioPlayParams{});
        CHECK_EQ(w.ledger().VolumeOf(h), 1.0f);
        w.ledger().SetVolume(h, 0.0f, 0.0625f);
        CHECK_EQ(w.ledger().VolumeOf(h), 1.0f);   // a fade starts at the next tick
        const float expected[] = {0.75f, 0.5f, 0.25f, 0.0f};
        for (const float e : expected) {
            w.ledger().SetVolume(h, 0.0f, 0.0625f);   // the same call every tick does not restart the fade
            w.tick();
            CHECK(closeTo(w.ledger().VolumeOf(h), e, 1e-7f));
        }
        w.tick(2);
        CHECK_EQ(w.ledger().VolumeOf(h), 0.0f);
    }
    // A fade to another volume starts from where the first has got to; no time is a step; a NaN volume is silence and is clamped.
    {
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:very-long", AudioPlayParams{});
        w.ledger().SetVolume(h, 0.0f, 0.0625f);
        w.tick(2);
        CHECK(closeTo(w.ledger().VolumeOf(h), 0.5f, 1e-7f));
        w.ledger().SetVolume(h, 1.0f, 0.0625f);   // from 0.5 to 1 over four ticks: 0.625 after the first
        w.tick();
        CHECK(closeTo(w.ledger().VolumeOf(h), 0.625f, 1e-7f));
        w.ledger().SetVolume(h, 0.3f, 0.0f);
        CHECK(closeTo(w.ledger().VolumeOf(h), 0.3f, 1e-7f));   // a step, and it ended the fade
        w.tick(8);
        CHECK(closeTo(w.ledger().VolumeOf(h), 0.3f, 1e-7f));
        w.ledger().SetVolume(h, 7.0f, 0.0f);
        CHECK_EQ(w.ledger().VolumeOf(h), 1.0f);
        w.ledger().SetVolume(h, kNaN, 0.0f);
        CHECK_EQ(w.ledger().VolumeOf(h), 0.0f);
        w.ledger().SetVolume(h, 0.5f, kNaN);
        CHECK_EQ(w.ledger().VolumeOf(h), 0.5f);
    }
    // A fade in: silent, then up to the volume over the time, counted from when the sound is heard (after its delay).
    {
        LedgerWorld w;
        AudioPlayParams params;
        params.volume = 0.8f;
        params.fadeInSeconds = 0.0625f;
        params.startDelaySeconds = 0.03125f;
        const AudioHandle h = w.ledger().Play("generated:very-long", params);
        CHECK_EQ(w.ledger().VolumeOf(h), 0.0f);
        w.tick(2);   // the delay
        CHECK_EQ(w.ledger().VolumeOf(h), 0.0f);
        w.tick();
        CHECK(closeTo(w.ledger().VolumeOf(h), 0.2f, 1e-6f));
        w.tick(3);
        CHECK(closeTo(w.ledger().VolumeOf(h), 0.8f, 1e-7f));
        AudioPlayParams silent;
        silent.volume = 0.0f;
        silent.fadeInSeconds = 1.0f;
        CHECK_EQ(w.ledger().VolumeOf(w.ledger().Play("generated:very-long", silent)), 0.0f);
    }
    // A fade of a paused sound is held, and the volume of a sound that is stopping is not anybody's to change.
    {
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:very-long", AudioPlayParams{});
        w.ledger().SetVolume(h, 0.0f, 0.0625f);
        w.ledger().Pause(h, true);
        w.tick(6);
        CHECK_EQ(w.ledger().VolumeOf(h), 1.0f);
        const AudioHandle g = w.ledger().Play("generated:very-long", AudioPlayParams{});
        w.ledger().Stop(g, 0.0625f);
        w.ledger().SetVolume(g, 0.1f, 0.0f);
        CHECK_EQ(w.ledger().VolumeOf(g), 1.0f);
        const AudioHandle k = w.ledger().Play("generated:very-long", AudioPlayParams{});
        w.ledger().Stop(k, 0.0f);
        w.ledger().SetVolume(k, 0.1f, 0.0f);
        CHECK_EQ(w.ledger().VolumeOf(k), 1.0f);
    }
}

void testAFileThatCannotBeReadIsZeroFramesAndFinishesTheNextTick() {
    AudioClipInfo::Clear();
    LedgerWorld w;
    AudioLedger& ledger = w.ledger();
    AudioPlayParams loop;
    loop.loop = true;
    const AudioHandle missing = ledger.Play("tests/there/is/no/such/file.wav", AudioPlayParams{});
    const AudioHandle missingLoop = ledger.Play("tests/there/is/no/such/file.wav", loop);
    CHECK_EQ(missing, 1u);   // a handle is minted all the same
    CHECK_EQ(missingLoop, 2u);
    CHECK(ledger.IsPlaying(missing));   // until the tick says otherwise
    w.tick();
    CHECK(!ledger.IsPlaying(missing));
    CHECK(ledger.WasFinished(missing));
    CHECK(ledger.WasFinished(missingLoop));   // even a loop: there is nothing to loop
    w.tick();
    CHECK(!ledger.WasFinished(missing));
    CHECK_EQ(ledger.EntryCount(), size_t{0});

    // A clip with no rate has no duration either; so has one that was told it has no frames.
    AudioClipInfo::Remember("generated:norate", AudioClipInfo::Info{1000, 0, 1});
    const AudioHandle noRate = ledger.Play("generated:norate", AudioPlayParams{});
    w.tick();
    CHECK(ledger.WasFinished(noRate));
    AudioClipInfo::Remember("generated:noframes", AudioClipInfo::Info{0, 48000, 1});
    const AudioHandle noFrames = ledger.Play("generated:noframes", AudioPlayParams{});
    w.tick();
    CHECK(ledger.WasFinished(noFrames));
}

void testTheCapIs256LiveEntriesWithOneWarning() {
    rememberClip("generated:forever", 1000000000);
    Log::Clear();
    LedgerWorld w;
    AudioLedger& ledger = w.ledger();
    AudioPlayParams loop;
    loop.loop = true;
    bool counted = true;
    for (uint32_t i = 1; i <= AudioLedger::kMaxEntries; ++i) counted = counted && ledger.Play("generated:forever", loop) == i;
    CHECK(counted);
    CHECK_EQ(ledger.EntryCount(), AudioLedger::kMaxEntries);
    const auto warnings = [] {
        size_t n = 0;
        for (const auto& entry : Log::Snapshot()) {
            if (entry.level == Log::Level::Warning && entry.category == "AudioLedger") ++n;
        }
        return n;
    };
    CHECK_EQ(warnings(), size_t{0});
    CHECK_EQ(ledger.Play("generated:forever", loop), 0u);   // the 257th: nothing minted
    CHECK_EQ(ledger.Play("generated:forever", loop), 0u);
    CHECK_EQ(ledger.PlayAt("generated:forever", glm::vec3(0.0f), AudioPlayParams{}), 0u);
    CHECK_EQ(ledger.NextHandle(), AudioLedger::kMaxEntries + 1u);
    CHECK_EQ(warnings(), size_t{1});   // once, however many are refused
    // A place is free when a sound ends (and its edge has been seen), and the handle that comes is the next number.
    ledger.Stop(5, 0.0f);
    w.tick(2);
    CHECK_EQ(ledger.EntryCount(), AudioLedger::kMaxEntries - 1);
    CHECK_EQ(ledger.Play("generated:forever", loop), AudioLedger::kMaxEntries + 1u);
    // A reset starts the count of warnings again as it starts everything else.
    AudioLedger::Reset(w.registry);
    for (uint32_t i = 0; i <= AudioLedger::kMaxEntries; ++i) ledger.Play("generated:forever", loop);
    CHECK_EQ(warnings(), size_t{2});
}

void testAnUnusedLedgerDoesNotMoveTheHash() {
    rememberClip("generated:len", 3000);
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = glm::vec3(1.0f, 2.0f, 3.0f);
    const uint64_t none = StateHash::Compute(registry);

    // Tick and Reset make nothing: a registry that never played through the ledger has none to fold.
    AudioLedger::Tick(registry, kTick);
    AudioLedger::Reset(registry);
    CHECK(registry.ctx().find<AudioLedger>() == nullptr);
    CHECK_EQ(StateHash::Compute(registry), none);

    // An empty ledger, from For(), is the same number: nothing has been asked of it.
    AudioLedger& ledger = AudioLedger::For(registry);
    CHECK(registry.ctx().find<AudioLedger>() != nullptr);
    CHECK_EQ(StateHash::Compute(registry), none);
    // Commands that ask for nothing leave no trace: a group set to what it already is, a call about a sound nobody has.
    ledger.SetGroupVolume(AudioGroups::Music, 1.0f, 0.0f);
    ledger.Stop(3, 1.0f);
    CHECK_EQ(StateHash::Compute(registry), none);

    // A play differs; the reset puts it back exactly.
    ledger.Play("generated:len", AudioPlayParams{});
    const uint64_t played = StateHash::Compute(registry);
    CHECK(played != none);
    AudioLedger::Reset(registry);
    CHECK_EQ(StateHash::Compute(registry), none);

    // So does a group's volume, which is a thing the simulation set.
    ledger.SetGroupVolume(AudioGroups::Music, 0.5f, 0.0f);
    CHECK(StateHash::Compute(registry) != none);
    AudioLedger::Reset(registry);
    CHECK_EQ(StateHash::Compute(registry), none);

    // And a ledger whose sounds have all ended still has a counter that is past 1: it is state (the next handle).
    const AudioHandle h = ledger.Play("generated:len", AudioPlayParams{});
    ledger.Stop(h, 0.0f);
    for (int i = 0; i < 3; ++i) AudioLedger::Tick(registry, kTick);
    CHECK_EQ(ledger.EntryCount(), size_t{0});
    CHECK(StateHash::Compute(registry) != none);

    // No contributor was registered to get here: that would have moved every hash of every game.
    CHECK_EQ(StateHash::ContributorCount(), size_t{0});
}

// Two ledgers that were asked the same things hash the same; two that were asked one thing differently do not, BEFORE either sound
// has ended. `setup` does everything, ticks included.
uint64_t hashAfter(const std::function<void(LedgerWorld&)>& setup) {
    LedgerWorld w;
    rememberClip("generated:hashed", 1000000);
    setup(w);
    return StateHash::Compute(w.registry);
}

void testTheHashSeesEveryTickWrittenFieldAndNothingOfTheEngine() {
    AudioPlayParams base;
    base.volume = 0.5f;
    const auto play = [&](LedgerWorld& w, AudioPlayParams p = AudioPlayParams{}) { return w.ledger().Play("generated:hashed", p); };
    const auto baseline = [&](LedgerWorld& w) {
        const AudioHandle h = play(w, base);
        w.tick(2);
        return h;
    };
    const uint64_t reference = hashAfter([&](LedgerWorld& w) { baseline(w); });
    CHECK_EQ(hashAfter([&](LedgerWorld& w) { baseline(w); }), reference);   // the same asks, the same number

    struct Variant {
        const char* what;
        std::function<void(LedgerWorld&)> setup;
    };
    const std::vector<Variant> variants = {
        {"one more tick of play", [&](LedgerWorld& w) { play(w, base); w.tick(3); }},
        {"the clip", [&](LedgerWorld& w) { rememberClip("generated:other", 999999); w.ledger().Play("generated:other", base); w.tick(2); }},
        {"the clip's rate", [&](LedgerWorld& w) { rememberClip("generated:rate", 1000000, 44100); w.ledger().Play("generated:rate", base); w.tick(2); }},
        {"the loop flag", [&](LedgerWorld& w) { AudioPlayParams p = base; p.loop = true; play(w, p); w.tick(2); }},
        {"the pitch it started at", [&](LedgerWorld& w) { AudioPlayParams p = base; p.pitch = 1.25f; play(w, p); w.tick(2); }},
        {"a pitch that was set and set back", [&](LedgerWorld& w) { const AudioHandle h = play(w, base); w.tick(); w.ledger().SetPitch(h, 1.5f); w.tick(); w.ledger().SetPitch(h, 1.0f); }},
        {"the volume it started at", [&](LedgerWorld& w) { AudioPlayParams p = base; p.volume = 0.75f; play(w, p); w.tick(2); }},
        {"a volume that was set", [&](LedgerWorld& w) { const AudioHandle h = baseline(w); w.ledger().SetVolume(h, 0.25f, 0.0f); }},
        {"a seek", [&](LedgerWorld& w) { const AudioHandle h = baseline(w); w.ledger().Seek(h, 0.01f); }},
        {"a start offset", [&](LedgerWorld& w) { AudioPlayParams p = base; p.startOffsetSeconds = 0.01f; play(w, p); w.tick(2); }},
        {"a start delay", [&](LedgerWorld& w) { AudioPlayParams p = base; p.startDelaySeconds = 0.5f; play(w, p); w.tick(2); }},
        {"a fade in", [&](LedgerWorld& w) { AudioPlayParams p = base; p.fadeInSeconds = 1.0f; play(w, p); w.tick(2); }},
        {"a fade's target", [&](LedgerWorld& w) { const AudioHandle h = baseline(w); w.ledger().SetVolume(h, 0.1f, 1.0f); }},
        {"another fade target", [&](LedgerWorld& w) { const AudioHandle h = baseline(w); w.ledger().SetVolume(h, 0.2f, 1.0f); }},
        {"a fade's length", [&](LedgerWorld& w) { const AudioHandle h = baseline(w); w.ledger().SetVolume(h, 0.1f, 2.0f); }},
        {"a stop with a fade", [&](LedgerWorld& w) { const AudioHandle h = baseline(w); w.ledger().Stop(h, 5.0f); }},
        {"a stop with a longer fade", [&](LedgerWorld& w) { const AudioHandle h = baseline(w); w.ledger().Stop(h, 6.0f); }},
        {"a stop with no fade", [&](LedgerWorld& w) { const AudioHandle h = baseline(w); w.ledger().Stop(h, 0.0f); }},
        {"a pause", [&](LedgerWorld& w) { const AudioHandle h = baseline(w); w.ledger().Pause(h, true); }},
        {"a group", [&](LedgerWorld& w) { AudioPlayParams p = base; p.group = AudioGroups::Music; play(w, p); w.tick(2); }},
        {"a position", [&](LedgerWorld& w) { w.ledger().PlayAt("generated:hashed", glm::vec3(1.0f, 2.0f, 3.0f), base); w.tick(2); }},
        {"another position", [&](LedgerWorld& w) { w.ledger().PlayAt("generated:hashed", glm::vec3(1.0f, 2.0f, 4.0f), base); w.tick(2); }},
        {"a second sound", [&](LedgerWorld& w) { baseline(w); play(w, base); }},
        {"a group's volume", [&](LedgerWorld& w) { baseline(w); w.ledger().SetGroupVolume(AudioGroups::Music, 0.5f, 0.0f); }},
        {"a group's volume over a time", [&](LedgerWorld& w) { baseline(w); w.ledger().SetGroupVolume(AudioGroups::Music, 0.5f, 2.0f); }},
        {"another group's volume", [&](LedgerWorld& w) { baseline(w); w.ledger().SetGroupVolume(AudioGroups::Ui, 0.5f, 0.0f); }},
    };
    std::vector<uint64_t> seen{reference};
    for (const Variant& v : variants) {
        const uint64_t h = hashAfter(v.setup);
        CHECK_MSG(h != reference, v.what);
        // And no two of them are the same state either: a field that two different asks both left untouched would agree here.
        const bool fresh = std::find(seen.begin(), seen.end(), h) == seen.end();
        CHECK_MSG(fresh, v.what);
        seen.push_back(h);
    }

    // Group volumes are a table: the order two commute is not state.
    const uint64_t musicThenUi = hashAfter([&](LedgerWorld& w) {
        w.ledger().SetGroupVolume(AudioGroups::Music, 0.5f, 0.0f);
        w.ledger().SetGroupVolume(AudioGroups::Ui, 0.25f, 0.0f);
    });
    const uint64_t uiThenMusic = hashAfter([&](LedgerWorld& w) {
        w.ledger().SetGroupVolume(AudioGroups::Ui, 0.25f, 0.0f);
        w.ledger().SetGroupVolume(AudioGroups::Music, 0.5f, 0.0f);
    });
    CHECK_EQ(musicThenUi, uiThenMusic);

    // NOTHING OF THE ENGINE is in it: the same asks with an engine attached and pumped in pieces of every size hash the same.
    AudioClipInfo::Clear();
    AudioEngine engine(headlessOptions());
    engine.AddClip("generated:hashed", sawClip(1000000));
    const uint64_t withEngine = [&] {
        LedgerWorld w;
        AudioSystem::Attach(w.registry, engine);
        baseline(w);
        AudioSystem::Update(w.registry, engine, kTick);
        CHECK(!w.ledger().EngineVoices().empty());   // the engine half did make a voice
        engine.PumpHeadless(777);
        engine.PumpHeadless(13);
        const uint64_t value = StateHash::Compute(w.registry);
        AudioSystem::Detach(w.registry);
        return value;
    }();
    CHECK_EQ(withEngine, reference);
}

// The engine voice a handle made, or kInvalidVoice (so that a ledger with no engine half is a failed check and not a crash).
AudioEngine::VoiceId voiceOf(AudioLedger& ledger, AudioHandle handle) {
    const auto& voices = ledger.EngineVoices();
    const auto found = voices.find(handle);
    return found == voices.end() ? AudioEngine::kInvalidVoice : found->second.voice;
}

// What a scripted run saw: the handles it was given, what each handle answered after every tick, and the hash after every tick.
struct ScriptedRun {
    std::vector<AudioHandle> handles;
    std::vector<std::string> answers;
    std::vector<uint64_t> hashes;
    size_t mostVoices{0};
};

ScriptedRun runTheScript(int leg, const std::string& filePath) {
    AudioClipInfo::Clear();
    ScriptedRun run;
    entt::registry registry;
    std::unique_ptr<AudioEngine> engine;
    if (leg == 0) {
        rememberClip("generated:b", 1500);
    } else {
        engine = std::make_unique<AudioEngine>(headlessOptions());
        engine->AddClip("generated:b", sawClip(1500));
        AudioSystem::Attach(registry, *engine);
    }
    const std::string missing = "tests/there/is/no/such/file.wav";
    AudioHandle a = 0, b = 0, c = 0, d = 0, e = 0;
    for (int t = 0; t < 40; ++t) {
        AudioLedger& ledger = AudioLedger::For(registry);
        if (t == 0) {
            AudioPlayParams half;
            half.volume = 0.5f;
            AudioPlayParams loop;
            loop.loop = true;
            a = ledger.Play(filePath, half);
            b = ledger.Play("generated:b", loop);
            c = ledger.Play(missing, AudioPlayParams{});
            d = ledger.PlayAt("generated:b", glm::vec3(3.0f, 0.0f, 0.0f), AudioPlayParams{});
        }
        if (t == 2) ledger.SetPitch(a, 2.0f);
        if (t == 3) ledger.Pause(b, true);
        if (t == 5) {
            ledger.Pause(b, false);
            ledger.SetVolume(b, 0.2f, 0.0625f);
        }
        if (t == 7) ledger.Seek(b, 0.01f);
        if (t == 9) ledger.Stop(b, 0.03125f);
        if (t == 10) e = ledger.Play(filePath, AudioPlayParams{});
        if (t == 12) ledger.SetGroupVolume(AudioGroups::Music, 0.5f, 0.1f);
        if (t == 14) ledger.Stop(e, 0.0f);
        if (t == 0) run.handles = {a, b, c, d};
        if (t == 10) run.handles.push_back(e);

        AudioLedger::Tick(registry, kTick);
        if (engine) {
            AudioSystem::Update(registry, *engine, kTick);
            if (leg == 1) {
                engine->PumpHeadless(750);
            } else {
                const size_t pieces[] = {61, 7, 1, 333};
                size_t left = 750;
                for (size_t k = 0; left > 0; ++k) {
                    const size_t n = std::min(left, pieces[k % 4]);
                    engine->PumpHeadless(n);
                    left -= n;
                }
            }
            run.mostVoices = std::max(run.mostVoices, AudioLedger::For(registry).EngineVoices().size());
        }
        std::string answer;
        for (const AudioHandle h : {a, b, c, d, e}) {
            answer.push_back(ledger.WasFinished(h) ? 'F' : ledger.IsPlaying(h) ? 'P' : '-');
        }
        run.answers.push_back(answer);
        run.hashes.push_back(StateHash::Compute(registry));
    }
    if (engine) AudioSystem::Detach(registry);
    return run;
}

void testTheLedgerAnswersTheSameWithNoEngineAHeadlessEngineAndOddBlocks() {
    const fs::path file = scratchDir() / "script-a.wav";
    CHECK(writeWavFile(file, sawClip(3000)));
    const ScriptedRun none = runTheScript(0, file.string());
    const ScriptedRun one = runTheScript(1, file.string());
    const ScriptedRun odd = runTheScript(2, file.string());

    // What the script did, worked out by hand from the clips (3000 frames from a file, 1500 named, one that is not there) at 750 a tick.
    CHECK_EQ(none.handles.size(), size_t{5});
    CHECK_EQ(none.handles[0], 1u);
    CHECK_EQ(none.handles[1], 2u);
    CHECK_EQ(none.handles[2], 3u);   // a file that is not there still has a handle
    CHECK_EQ(none.handles[3], 4u);
    CHECK_EQ(none.handles[4], 5u);
    CHECK(none.answers[0] == "PPFP-");   // the missing file is over at its first tick
    CHECK(none.answers[1] == "PP-F-");   // and gone at the next; the positional 1500 frames is over at its second
    CHECK(none.answers[2] == "FP---");   // a at pitch 2 from the third tick: 1500 + 1500 = 3000
    CHECK(none.answers[3] == "-P---");

    CHECK(one.answers == none.answers);
    CHECK(odd.answers == none.answers);
    CHECK(one.handles == none.handles);
    CHECK(odd.handles == none.handles);
    CHECK(one.hashes == none.hashes);
    CHECK(odd.hashes == none.hashes);
    // The comparison was not between three runs of nothing: the engines made voices, and the hashes moved.
    CHECK(one.mostVoices >= 3);
    CHECK(odd.mostVoices >= 3);
    CHECK(none.hashes.front() != none.hashes.back());
    std::error_code ignored;
    fs::remove(file, ignored);
}

// ---- Resets ---------------------------------------------------------------------------------------------------------

// A ledger with two sounds playing on a headless engine, and a group volume the ledger changed: what a reset has to put right.
struct SoundingWorld {
    AudioEngine engine{headlessOptions()};
    entt::registry registry;
    AudioHandle first{0};
    AudioHandle second{0};
    AudioEngine::VoiceId voice1{AudioEngine::kInvalidVoice};
    AudioEngine::VoiceId voice2{AudioEngine::kInvalidVoice};

    SoundingWorld() {
        engine.AddClip("generated:tone", levelClip(16384, 48000));
        AudioSystem::Attach(registry, engine);
        AudioPlayParams loop;
        loop.loop = true;
        AudioLedger& ledger = AudioLedger::For(registry);
        first = ledger.Play("generated:tone", loop);
        second = ledger.Play("generated:tone", loop);
        ledger.SetGroupVolume(AudioGroups::Music, 0.5f, 0.0f);
        AudioSystem::Update(registry, engine, kTick);
        voice1 = voiceOf(ledger, first);
        voice2 = voiceOf(ledger, second);
    }
    ~SoundingWorld() { AudioSystem::Detach(registry); }
};

// What a reset must have done, once the engine has had its Update.
void checkReset(SoundingWorld& s, const char* site) {
    AudioLedger& ledger = AudioLedger::For(s.registry);
    CHECK_MSG(ledger.NextHandle() == 1u, site);
    CHECK_MSG(ledger.EntryCount() == 0, site);
    CHECK_MSG(!ledger.IsPlaying(s.first), site);
    AudioSystem::Update(s.registry, s.engine, kTick);
    s.engine.PumpHeadless(300);
    CHECK_MSG(!s.engine.IsVoicePlaying(s.voice1), site);   // the voices the ledger made are stopped
    CHECK_MSG(!s.engine.IsVoicePlaying(s.voice2), site);
    CHECK_MSG(s.engine.GetGroupGain(AudioGroups::Music) == 1.0f, site);   // and the gain it set is given back
    CHECK_MSG(ledger.EngineVoices().empty(), site);
    CHECK_MSG(ledger.Play("generated:tone", AudioPlayParams{}) == 1u, site);   // the first handle of the new session
}

void testTheLedgerStartsAgainAtPlayStopSceneLoadReplayStartAndRewind() {
    AudioClipInfo::Clear();
    // PlayMode::Play (which restores nothing, so resets for itself) and Stop (which restores through the scene loader).
    {
        SoundingWorld s;
        const entt::entity e = s.registry.create();
        s.registry.emplace<TransformComponent>(e);
        PlayMode play;
        CHECK(play.Play(s.registry).ok);
        checkReset(s, "PlayMode::Play");
    }
    {
        SoundingWorld s;
        s.registry.emplace<TransformComponent>(s.registry.create());
        PlayMode play;
        CHECK(play.Play(s.registry).ok);
        AudioLedger& ledger = AudioLedger::For(s.registry);
        ledger.Play("generated:tone", AudioPlayParams{});
        ledger.SetGroupVolume(AudioGroups::Music, 0.5f, 0.0f);
        AudioSystem::Update(s.registry, s.engine, kTick);
        s.first = ledger.NextHandle() - 1;
        s.voice1 = voiceOf(ledger, s.first);
        s.voice2 = s.voice1;
        CHECK(play.Stop(s.registry).ok);
        checkReset(s, "PlayMode::Stop");
    }
    // A scene load.
    {
        SoundingWorld s;
        s.registry.emplace<TransformComponent>(s.registry.create());
        const std::string text = SceneSerializer::SerializeSnapshot(s.registry);
        CHECK(SceneSerializer::DeserializeFromString(s.registry, text).ok);
        checkReset(s, "a scene load");
    }
    // A recording or a replay's start.
    {
        SoundingWorld s;
        RecordingSession session;
        CHECK(session.SetUp(s.registry, RecordingSession::Paths{}, "scene"));
        checkReset(s, "RecordingSession::SetUp");
    }
    // A rewind.
    {
        SoundingWorld s;
        const entt::entity e = s.registry.create();
        s.registry.emplace<TransformComponent>(e);
        TimeTravelDebugger::Clear();
        TimeTravelDebugger::RecordFrame(s.registry, 0.0f);
        CHECK(TimeTravelDebugger::RestoreFrame(s.registry, 0) >= 1);
        checkReset(s, "TimeTravelDebugger::RestoreFrame");
        TimeTravelDebugger::Clear();
    }
    // A rewind to a frame that is not there is no rewind: nothing was undone, so nothing is reset.
    {
        SoundingWorld s;
        TimeTravelDebugger::Clear();
        CHECK_EQ(TimeTravelDebugger::RestoreFrame(s.registry, 5), size_t{0});
        CHECK_EQ(AudioLedger::For(s.registry).NextHandle(), 3u);
    }
}

// ---- The engine's half ----------------------------------------------------------------------------------------------

void testTheEnginesHalfDoesWhatTheLedgerAsked() {
    AudioClipInfo::Clear();
    AudioEngine engine(headlessOptions());
    engine.AddClip("generated:tone", levelClip(16384, 48000));
    engine.AddClip("generated:blip", levelClip(16384, 240));
    entt::registry registry;
    AudioSystem::Attach(registry, engine);
    AudioLedger& ledger = AudioLedger::For(registry);
    const auto settle = [&] { AudioSystem::Update(registry, engine, kTick); };

    AudioPlayParams loop;
    loop.loop = true;
    loop.volume = 0.5f;
    const AudioHandle h = ledger.Play("generated:tone", loop);
    CHECK_EQ(ledger.QueuedCommandCount(), size_t{1});
    settle();
    CHECK_EQ(ledger.QueuedCommandCount(), size_t{0});
    const AudioEngine::VoiceId voice = voiceOf(ledger, h);
    CHECK(engine.IsVoicePlaying(voice));
    std::vector<float> out(2 * 2000);
    engine.PumpHeadless(600, out.data());
    CHECK(closeTo(leftAt(out, 300), levelOf(16384) * kCentre * 0.5f));

    // A volume step, then a fade over 0.01 s (480 frames), then a pitch.
    ledger.SetVolume(h, 0.25f, 0.0f);
    settle();
    engine.PumpHeadless(600, out.data());
    CHECK(closeTo(leftAt(out, 300), levelOf(16384) * kCentre * 0.25f));
    ledger.SetVolume(h, 1.0f, 0.01f);
    settle();
    engine.PumpHeadless(600, out.data());
    CHECK(closeTo(leftAt(out, 240), levelOf(16384) * kCentre * 0.625f, 1e-5f));
    CHECK(closeTo(leftAt(out, 500), levelOf(16384) * kCentre * 1.0f, 1e-5f));
    const double before = engine.VoicePositionSeconds(voice);
    ledger.SetPitch(h, 2.0f);
    settle();
    engine.PumpHeadless(480);
    CHECK(closeTo(static_cast<float>(engine.VoicePositionSeconds(voice) - before), 0.02f, 1e-6f));   // 960 frames of clip in 480 output frames

    // Pause, then seek while paused, then resume: the engine voice is where it was told.
    ledger.Pause(h, true);
    settle();
    engine.PumpHeadless(400);
    const double paused = engine.VoicePositionSeconds(voice);
    engine.PumpHeadless(400);
    CHECK_EQ(engine.VoicePositionSeconds(voice), paused);
    CHECK(engine.IsVoicePaused(voice));
    ledger.Seek(h, 0.25f);
    ledger.Pause(h, false);
    settle();
    CHECK(!engine.IsVoicePaused(voice));
    CHECK(closeTo(static_cast<float>(engine.VoicePositionSeconds(voice)), 0.25f, 1e-6f));

    // A group's volume over a time, and a stop with a fade, then a stop with none.
    ledger.SetGroupVolume(AudioGroups::Sfx, 0.5f, 0.1f);
    settle();
    CHECK_EQ(engine.GetGroupGain(AudioGroups::Sfx), 0.5f);
    ledger.Stop(h, 0.01f);
    settle();
    engine.PumpHeadless(1000);
    settle();
    CHECK(!engine.IsVoicePlaying(voice));   // the fade ran out and the engine voice ended
    CHECK(ledger.EngineVoices().empty());   // and the mapping went with it
    const AudioHandle g = ledger.Play("generated:tone", loop);
    settle();
    const AudioEngine::VoiceId gVoice = voiceOf(ledger, g);
    ledger.Stop(g, 0.0f);
    settle();
    engine.PumpHeadless(300);
    CHECK(!engine.IsVoicePlaying(gVoice));

    // A one-shot that plays out: the mapping is forgotten at the Update after.
    const AudioHandle blip = ledger.Play("generated:blip", AudioPlayParams{});
    settle();
    CHECK_EQ(ledger.EngineVoices().size(), size_t{1});
    engine.PumpHeadless(1000);
    settle();
    CHECK(ledger.EngineVoices().empty());
    CHECK(ledger.IsPlaying(blip));   // the device's clock is not the ledger's: it ends at the tick, not at the Update

    // A file that is not there makes no voice, and the sound is still playing as far as the simulation can tell.
    const AudioHandle none = ledger.Play("tests/there/is/no/such/file.wav", AudioPlayParams{});
    settle();
    CHECK(ledger.EngineVoices().empty());
    CHECK(ledger.IsPlaying(none));
    AudioLedger::Tick(registry, kTick);
    CHECK(ledger.WasFinished(none));

    // Commands about a voice the engine never made are nothing to it (and the ledger's own answers go on).
    const AudioHandle unheard = ledger.Play("tests/there/is/no/such/file.wav", AudioPlayParams{});
    ledger.SetVolume(unheard, 0.5f, 0.0f);
    ledger.SetVolume(unheard, 0.25f, 1.0f);
    ledger.SetPitch(unheard, 1.5f);
    ledger.Seek(unheard, 1.0f);
    ledger.Pause(unheard, true);
    ledger.Pause(unheard, false);
    ledger.Stop(unheard, 0.5f);
    settle();
    CHECK(ledger.EngineVoices().empty());
    CHECK(ledger.IsPlaying(unheard));

    // The queue is bounded: past it the ledger still answers, and the engine's half loses the rest.
    AudioLedger::Reset(registry);
    settle();
    const AudioHandle many = ledger.Play("generated:tone", loop);
    for (size_t i = 0; i < AudioLedger::kMaxQueuedCommands + 100; ++i) ledger.SetPitch(many, i % 2 == 0 ? 1.5f : 1.0f);
    CHECK_EQ(ledger.QueuedCommandCount(), AudioLedger::kMaxQueuedCommands);
    CHECK_EQ(ledger.DroppedCommands(), uint64_t{101});   // one Play and the pitches that did not fit
    settle();
    CHECK_EQ(ledger.QueuedCommandCount(), size_t{0});

    // No engine attached, no queue: the ledger asks nobody for anything.
    AudioSystem::Detach(registry);
    CHECK(!ledger.QueuesForEngine());
    ledger.SetPitch(many, 1.25f);
    CHECK_EQ(ledger.QueuedCommandCount(), size_t{0});
    entt::registry bare;
    CHECK(!AudioLedger::For(bare).QueuesForEngine());
    AudioLedger::For(bare).Play("generated:tone", loop);
    CHECK_EQ(AudioLedger::For(bare).QueuedCommandCount(), size_t{0});
}

void testAPositionalOneShotIsHeardFromWhereItIsAndMakesNoEntity() {
    AudioClipInfo::Clear();
    AudioEngine engine(headlessOptions());
    AudioEngine oracle(headlessOptions());
    for (AudioEngine* e : {&engine, &oracle}) e->AddClip("generated:tone", levelClip(16384, 48000));
    entt::registry registry;
    AudioSystem::Attach(registry, engine);
    const entt::entity listener = registry.create();
    registry.emplace<TransformComponent>(listener);
    registry.emplace<AudioListenerComponent>(listener);
    const auto entitiesBefore = registry.storage<entt::entity>().size();

    AudioPlayParams params;
    params.volume = 0.8f;
    const glm::vec3 place(10.0f, 0.0f, 0.0f);
    const AudioHandle h = AudioLedger::For(registry).PlayAt("generated:tone", place, params);
    AudioSystem::Update(registry, engine, kTick);
    CHECK_EQ(registry.storage<entt::entity>().size(), entitiesBefore);   // no entity: the hash's entity walk does not see it
    CHECK_EQ(AudioLedger::For(registry).EngineVoices().count(h), size_t{1});

    // What an AudioSourceComponent at that place would be heard as, from the same pure function, on a second engine.
    const AudioListenerPose pose = AudioSystem::FindListener(registry);
    const AudioSourceComponent defaults;
    const AudioSpatialResult spatial = AudioSystem::ComputeSpatial(pose, place, defaults.spatialBlend, defaults.rolloff, defaults.rolloffFactor,
                                                                   defaults.referenceDistance, defaults.maxDistance);
    CHECK(spatial.pan > 0.5f);   // to the right of a listener facing -Z: not a comparison of two silences
    CHECK(spatial.gain > 0.0f && spatial.gain < 1.0f);
    AudioPlayParams heard;
    heard.volume = std::clamp(0.8f * spatial.gain, 0.0f, 1.0f);
    heard.pan = spatial.pan;
    oracle.Play("generated:tone", heard);
    std::vector<float> a(2 * 600), b(2 * 600);
    engine.PumpHeadless(600, a.data());
    oracle.PumpHeadless(600, b.data());
    CHECK(sameBits(a, b));
    CHECK(a[2 * 300 + 1] > a[2 * 300]);   // louder in the right ear

    // The listener moves past it: the next frame's Update hears it from the left, and far enough away not at all.
    registry.get<TransformComponent>(listener).position = glm::vec3(20.0f, 0.0f, 0.0f);
    AudioSystem::Update(registry, engine, kTick);
    engine.PumpHeadless(600, a.data());
    CHECK(a[2 * 500] > a[2 * 500 + 1]);
    registry.get<TransformComponent>(listener).position = glm::vec3(500.0f, 0.0f, 0.0f);
    AudioSystem::Update(registry, engine, kTick);
    engine.PumpHeadless(600, a.data());
    CHECK(silentBetween(a, 300, 600));
    CHECK(engine.IsVoicePlaying(voiceOf(AudioLedger::For(registry), h)));   // out of earshot is not over

    // A positional sound is played once, whatever it was asked: a loop flag is ignored by the ledger and by the engine.
    engine.AddClip("generated:short", levelClip(16384, 1500));
    AudioPlayParams loop;
    loop.loop = true;
    AudioLedger& ledger = AudioLedger::For(registry);
    const AudioHandle once = ledger.PlayAt("generated:short", glm::vec3(0.0f), loop);
    AudioSystem::Update(registry, engine, kTick);
    const AudioEngine::VoiceId onceVoice = voiceOf(ledger, once);
    for (int t = 0; t < 2; ++t) AudioLedger::Tick(registry, kTick);
    CHECK(ledger.WasFinished(once));
    engine.PumpHeadless(2000);
    CHECK(!engine.IsVoicePlaying(onceVoice));
    AudioSystem::Detach(registry);
}

// ---- The tick ---------------------------------------------------------------------------------------------------------

// A layer that plays a sound in its first tick and writes down, in every tick, what the ledger says of it.
class LedgerProbe final : public EngineLayer {
public:
    explicit LedgerProbe(int holdAtCall) : m_holdAtCall(holdAtCall) {}
    const char* Name() const override { return "LedgerProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        ++m_calls;
        AudioLedger& ledger = AudioLedger::For(registry);
        if (m_calls == 1) m_handle = ledger.Play("generated:probe", AudioPlayParams{});
        if (ledger.WasFinished(m_handle) && m_finishedAtCall == 0) m_finishedAtCall = m_calls;
        if (ledger.IsPlaying(m_handle)) m_playingCalls.push_back(m_calls);
        if (m_calls == m_holdAtCall) TimeControl::Get(registry).RequestWorldHold(2);
    }
    int finishedAtCall() const { return m_finishedAtCall; }
    const std::vector<int>& playingCalls() const { return m_playingCalls; }

private:
    int m_holdAtCall;
    int m_calls{0};
    AudioHandle m_handle{0};
    int m_finishedAtCall{0};
    std::vector<int> m_playingCalls;
};

struct HostRun {
    int finishedAtCall{0};
    std::vector<int> playingCalls;
    uint64_t hash{0};
    bool ledgerExists{false};
};

HostRun runHost(int holdAtCall, bool play = true) {
    rememberClip("generated:probe", 1500);   // 800 frames a tick at 1/60: over at the end of the second
    const char* args[] = {"test_audiotransport", "--headless", "--scene", "assets/scenes/MainScene.scene", "--frames", "12"};
    const LaunchOptions options = LaunchOptions::Parse(6, args);
    HostRun run;
    if (!options.ok) return run;
    SimulationHost host(options);
    if (play) {
        auto layer = std::make_unique<LedgerProbe>(holdAtCall);
        const LedgerProbe* probe = layer.get();
        host.PushLayer(std::move(layer));
        host.RunFrames(12);
        run.finishedAtCall = probe->finishedAtCall();
        run.playingCalls = probe->playingCalls();
    } else {
        host.RunFrames(12);
    }
    run.hash = host.Hash();
    run.ledgerExists = host.Registry().ctx().find<AudioLedger>() != nullptr;
    return run;
}

void testTheDriverTicksTheLedgerAfterTheLayersAndNotWhileTheWorldIsHeld() {
    // A sound played in the layer's first tick has had one tick of the clock when the second asks, and is over at the end of the
    // second, so the third tick's layer sees the edge: one tick after the sound ended, and in no tick before.
    const HostRun plain = runHost(0);
    CHECK_EQ(plain.finishedAtCall, 3);
    CHECK((plain.playingCalls == std::vector<int>{1, 2}));
    CHECK(plain.ledgerExists);

    // Two held ticks after the first pass no world time, so the ledger does not advance in them: the end is two ticks later.
    const HostRun held = runHost(1);
    CHECK_EQ(held.finishedAtCall, 5);
    CHECK((held.playingCalls == std::vector<int>{1, 2, 3, 4}));

    // A scene that never plays through the ledger has none, and hashes as it always did.
    const HostRun silent = runHost(0, false);
    CHECK(!silent.ledgerExists);
    CHECK(silent.hash != plain.hash);
}


// ---- The script audio block (S11 step 4; ABI 14.9) --------------------------------------------------

// What a probe script does with the block it is handed, once per call, and what it saw. A native script is a plain function, so its plan is a global.
struct AudioScriptPlan {
    std::function<void(const SupersonicScriptAudio&, int call)> act;
    int calls{0};
    const SupersonicScriptAudio* seenBlock{nullptr};
};
AudioScriptPlan g_audioPlan;

void audioProbeScript(SupersonicScriptContext* ctx) {
    ++g_audioPlan.calls;
    g_audioPlan.seenBlock = ctx->audio;
    if (g_audioPlan.act && ctx->audio) g_audioPlan.act(*ctx->audio, g_audioPlan.calls);
}

// A registry with one scripted entity, and the tick the driver runs: the script pass, what the scripts queued, then the ledger's clock.
struct ScriptedWorld {
    entt::registry registry;
    entt::entity entity{entt::null};
    ScriptedWorld() {
        g_audioPlan = AudioScriptPlan{};
        ScriptRegistry::Get().Register("AudioProbe", &audioProbeScript, ScriptRegistry::Origin::Plugin);
        entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        registry.emplace<ScriptComponent>(entity).scriptName = "AudioProbe";
    }
    ~ScriptedWorld() {
        ScriptRegistry::Get().UnregisterPluginScripts();
        g_audioPlan = AudioScriptPlan{};
    }
    void tick() {
        ScriptEngine::Update(registry, kTick);
        ScriptEngine::ApplyPendingCommands(registry);
        AudioLedger::Tick(registry, kTick);
    }
    AudioLedger* ledger() { return registry.ctx().find<AudioLedger>(); }
};

// The ledger's own state as the hash folds it, of any registry that holds one: what two worlds that differ in everything else are compared by.
uint64_t ledgerFold(entt::registry& registry) {
    StateHash::Mixer mixer(0x5ca1ab1eull);
    if (const AudioLedger* ledger = registry.ctx().find<AudioLedger>()) ledger->FoldInto(mixer);
    return mixer.Value();
}

// The same asks made two ways: through the ABI block a script is handed, and straight on the ledger. Every case that compares them uses this one set of
// operations, so a slot wired to the wrong ledger call, with two arguments swapped or one dropped, is a different hash in the first tick it matters.
struct AbiApi {
    const SupersonicScriptAudio& a;
    unsigned int play(const char* path, float volume, float pitch, bool loop, int group) { return a.play(a.opaque, path, volume, pitch, loop ? 1 : 0, group); }
    unsigned int playAt(const char* path, const float (&at)[3], float volume, float pitch, int group) { return a.playAt(a.opaque, path, at, volume, pitch, group); }
    void stop(unsigned int h, float fade) { a.stop(a.opaque, h, fade); }
    void setVolume(unsigned int h, float volume, float fade) { a.setVolume(a.opaque, h, volume, fade); }
    void setPitch(unsigned int h, float pitch) { a.setPitch(a.opaque, h, pitch); }
    void pause(unsigned int h, bool paused) { a.pause(a.opaque, h, paused ? 1 : 0); }
    void seek(unsigned int h, float seconds) { a.seek(a.opaque, h, seconds); }
    bool isPlaying(unsigned int h) { return a.isPlaying(a.opaque, h) != 0; }
    bool wasFinished(unsigned int h) { return a.wasFinished(a.opaque, h) != 0; }
    void setGroupVolume(int group, float volume, float fade) { a.setGroupVolume(a.opaque, group, volume, fade); }
};

struct LedgerApi {
    AudioLedger& l;
    static uint8_t groupOf(int group) { return group >= 0 && group < static_cast<int>(AudioGroups::kSlots) ? static_cast<uint8_t>(group) : AudioGroups::Sfx; }
    unsigned int play(const char* path, float volume, float pitch, bool loop, int group) {
        AudioPlayParams params;
        params.loop = loop;
        params.volume = volume;
        params.pitch = pitch;
        params.group = groupOf(group);
        return l.Play(path, params);
    }
    unsigned int playAt(const char* path, const float (&at)[3], float volume, float pitch, int group) {
        AudioPlayParams params;
        params.volume = volume;
        params.pitch = pitch;
        params.group = groupOf(group);
        return l.PlayAt(path, glm::vec3(at[0], at[1], at[2]), params);
    }
    void stop(unsigned int h, float fade) { l.Stop(h, fade); }
    void setVolume(unsigned int h, float volume, float fade) { l.SetVolume(h, volume, fade); }
    void setPitch(unsigned int h, float pitch) { l.SetPitch(h, pitch); }
    void pause(unsigned int h, bool paused) { l.Pause(h, paused); }
    void seek(unsigned int h, float seconds) { l.Seek(h, seconds); }
    bool isPlaying(unsigned int h) { return l.IsPlaying(h); }
    bool wasFinished(unsigned int h) { return l.WasFinished(h); }
    void setGroupVolume(int group, float volume, float fade) { l.SetGroupVolume(static_cast<uint8_t>(group), volume, fade); }
};

// One scene of asks, by call number (the Nth time the script runs; a tick of the ledger follows each), and the answers it reads back: the string is
// one letter per handle, P playing, F the finished edge, '-' neither.
template <typename Api>
std::string theOps(Api& api, int call, unsigned int (&h)[4]) {
    const float at[3] = {1.0f, -2.0f, 3.5f};
    switch (call) {
        case 1:
            h[0] = api.play("generated:long", 0.75f, 1.5f, true, AudioGroups::Music);
            h[1] = api.play("generated:short", 0.5f, 1.0f, false, AudioGroups::Ui);
            break;
        case 2: h[2] = api.playAt("generated:short", at, 0.25f, 0.75f, AudioGroups::Voice); break;
        case 3: api.setVolume(h[0], 0.2f, 0.09375f); break;
        case 4:
            api.setPitch(h[0], 0.6f);
            api.setPitch(h[1], 2.0f);
            break;
        case 5: api.pause(h[0], true); break;
        case 6: api.seek(h[0], 0.01f); break;
        case 7:
            api.pause(h[0], false);
            api.setGroupVolume(AudioGroups::Voice, 0.3f, 0.125f);
            break;
        case 9: api.stop(h[0], 0.046875f); break;
        case 10: api.setVolume(h[0], 1.0f, 0.0f); break;   // on a sound that is stopping: nothing
        case 11: api.setVolume(h[1], 0.9f, 0.0f); break;
        case 12: api.stop(h[1], 0.0f); break;
        case 14: h[3] = api.play("generated:long", 1.0f, 1.0f, false, 99); break;   // a group that is none: Sfx
        case 15: api.setGroupVolume(AudioGroups::Sfx, 0.5f, 0.0f); break;
        case 17: api.seek(h[3], 0.5f); break;
        default: break;
    }
    std::string answer;
    for (const unsigned int handle : h) answer.push_back(api.wasFinished(handle) ? 'F' : api.isPlaying(handle) ? 'P' : '-');
    return answer;
}

void testTheAudioBlockIsHandedToEveryScriptAndPlaysThroughTheLedger() {
    AudioClipInfo::Clear();
    rememberClip("generated:s", 1500);   // 750 frames a tick: over at the end of the second
    ScriptedWorld w;
    unsigned int handle = 0;
    std::string seen;
    g_audioPlan.act = [&](const SupersonicScriptAudio& audio, int call) {
        if (call == 1) handle = audio.play(audio.opaque, "generated:s", 0.5f, 1.0f, 0, SUPERSONIC_AUDIO_GROUP_SFX);
        seen.push_back(audio.wasFinished(audio.opaque, handle) ? 'F' : audio.isPlaying(audio.opaque, handle) ? 'P' : '-');
    };
    CHECK(w.ledger() == nullptr);   // nothing has asked for audio, so there is nothing
    for (int t = 0; t < 5; ++t) w.tick();
    CHECK(g_audioPlan.seenBlock != nullptr);   // the context carries the block
    CHECK_EQ(handle, 1u);   // a counter from one, not anything a device could say
    CHECK(seen == "PPF--");   // playing in its first call, and in the second; the third sees the edge once; then it is gone
    CHECK(w.ledger() != nullptr);
    if (!w.ledger()) return;
    CHECK_EQ(w.ledger()->EntryCount(), size_t{0});
    CHECK_EQ(w.ledger()->NextHandle(), 2u);
}

void testEveryCallOfTheBlockDoesWhatTheSameCallOnTheLedgerDoes() {
    AudioClipInfo::Clear();
    rememberClip("generated:long", 30000);
    rememberClip("generated:short", 4000);
    constexpr int kTicks = 24;

    // Straight on a ledger.
    std::vector<std::string> directAnswers;
    std::vector<uint64_t> directHashes;
    unsigned int directHandles[4] = {0, 0, 0, 0};
    {
        LedgerWorld direct;
        LedgerApi api{direct.ledger()};
        for (int call = 1; call <= kTicks; ++call) {
            directAnswers.push_back(theOps(api, call, directHandles));
            direct.tick();
            directHashes.push_back(ledgerFold(direct.registry));
        }
    }

    // Through a script, which is handed the block.
    std::vector<std::string> scriptAnswers;
    std::vector<uint64_t> scriptHashes;
    unsigned int scriptHandles[4] = {0, 0, 0, 0};
    {
        ScriptedWorld w;
        g_audioPlan.act = [&](const SupersonicScriptAudio& audio, int call) {
            AbiApi api{audio};
            scriptAnswers.push_back(theOps(api, call, scriptHandles));
        };
        for (int t = 0; t < kTicks; ++t) {
            w.tick();
            scriptHashes.push_back(ledgerFold(w.registry));
        }
    }

    CHECK((directHandles[0] == 1u && directHandles[1] == 2u && directHandles[2] == 3u && directHandles[3] == 4u));
    CHECK((scriptHandles[0] == 1u && scriptHandles[1] == 2u && scriptHandles[2] == 3u && scriptHandles[3] == 4u));
    CHECK(scriptAnswers == directAnswers);
    // And the ledger is in the same state after every tick, in every field a tick writes (the fold is of all of them).
    CHECK_EQ(scriptAnswers.size(), static_cast<size_t>(kTicks));
    CHECK(scriptHashes == directHashes);
    CHECK(directHashes.front() != directHashes.back());
    // The answers were not all one letter: the scene made sounds, ended some and was heard to.
    bool sawPlaying = false, sawFinished = false, sawNone = false;
    for (const std::string& a : directAnswers) {
        for (const char c : a) {
            sawPlaying |= c == 'P';
            sawFinished |= c == 'F';
            sawNone |= c == '-';
        }
    }
    CHECK(sawPlaying && sawFinished && sawNone);
}


void testTheBlockRefusesWhatItCannotNameAndIsInertOnAHandleThatIsNone() {
    AudioClipInfo::Clear();
    rememberClip("generated:x", 100000);
    ScriptedWorld w;
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(w.registry);
    const SupersonicScriptAudio& a = blocks.audio;
    CHECK(a.opaque == &w.registry);

    // Nothing is minted for a sound that cannot be started, so the first good one is handle 1.
    const float good[3] = {1.0f, 2.0f, 3.0f};
    const float nan3[3] = {0.0f, kNaN, 0.0f};
    const float inf3[3] = {std::numeric_limits<float>::infinity(), 0.0f, 0.0f};
    CHECK_EQ(a.play(a.opaque, nullptr, 1.0f, 1.0f, 0, 2), 0u);
    CHECK_EQ(a.play(a.opaque, "", 1.0f, 1.0f, 0, 2), 0u);
    CHECK_EQ(a.play(a.opaque, std::string(4097, 'a').c_str(), 1.0f, 1.0f, 0, 2), 0u);
    CHECK_EQ(a.playAt(a.opaque, nullptr, good, 1.0f, 1.0f, 2), 0u);
    CHECK_EQ(a.playAt(a.opaque, "", good, 1.0f, 1.0f, 2), 0u);
    CHECK_EQ(a.playAt(a.opaque, "generated:x", nullptr, 1.0f, 1.0f, 2), 0u);
    CHECK_EQ(a.playAt(a.opaque, "generated:x", nan3, 1.0f, 1.0f, 2), 0u);
    CHECK_EQ(a.playAt(a.opaque, "generated:x", inf3, 1.0f, 1.0f, 2), 0u);
    CHECK(w.ledger() == nullptr);   // a refusal made no ledger either: a game that only ever refuses carries nothing
    CHECK_EQ(a.play(nullptr, "generated:x", 1.0f, 1.0f, 0, 2), 0u);   // a block with no world behind it
    CHECK_EQ(a.playAt(nullptr, "generated:x", good, 1.0f, 1.0f, 2), 0u);
    CHECK_EQ(a.isPlaying(nullptr, 1), 0);
    CHECK_EQ(a.wasFinished(nullptr, 1), 0);
    a.stop(nullptr, 1, 0.0f);   // none of these may do anything, or crash
    a.setVolume(nullptr, 1, 0.5f, 0.0f);
    a.setPitch(nullptr, 1, 2.0f);
    a.pause(nullptr, 1, 1);
    a.seek(nullptr, 1, 1.0f);
    a.setGroupVolume(nullptr, 1, 0.5f, 0.0f);

    // A path of exactly 4096 bytes is a name like any other: the file is not there, the handle is minted, and the sound is over in a tick.
    const unsigned int longName = a.play(a.opaque, std::string(4096, 'a').c_str(), 1.0f, 1.0f, 0, 2);
    CHECK_EQ(longName, 1u);
    if (!w.ledger()) return;   // (a block that makes no ledger has nothing more to be asked)
    CHECK_EQ(w.ledger()->NextHandle(), 2u);
    const unsigned int first = a.play(a.opaque, "generated:x", 1.0f, 1.0f, 1, 2);
    CHECK_EQ(first, 2u);
    if (first == 0) return;

    // A handle that is none (0, one never minted, one that has ended and been retired) is inert in every call, and answers 0.
    w.tick();
    w.tick();   // the long-named sound finished in the first and was retired in the second
    const uint64_t before = ledgerFold(w.registry);
    for (const unsigned int none : {0u, 3u, 999u, 0xFFFFFFFFu, longName}) {
        a.stop(a.opaque, none, 0.0f);
        a.stop(a.opaque, none, 1.0f);
        a.setVolume(a.opaque, none, 0.1f, 0.0f);
        a.setVolume(a.opaque, none, 0.1f, 1.0f);
        a.setPitch(a.opaque, none, 2.0f);
        a.pause(a.opaque, none, 1);
        a.seek(a.opaque, none, 0.5f);
        CHECK_EQ(a.isPlaying(a.opaque, none), 0);
        CHECK_EQ(a.wasFinished(a.opaque, none), 0);
    }
    CHECK_EQ(ledgerFold(w.registry), before);
    CHECK_EQ(a.isPlaying(a.opaque, first), 1);   // and the real one was left alone
    CHECK_EQ(a.wasFinished(a.opaque, first), 0);

    // A group that is not one of the sixteen plays in Sfx, whatever number it was given, and a volume that is not a number is silence.
    const auto foldOfOne = [&](int group) {
        LedgerWorld one;
        ScriptEngine::Blocks b = ScriptEngine::MakeBlocks(one.registry);
        b.audio.play(b.audio.opaque, "generated:x", 1.0f, 1.0f, 0, group);
        return ledgerFold(one.registry);
    };
    CHECK_EQ(foldOfOne(-1), foldOfOne(SUPERSONIC_AUDIO_GROUP_SFX));
    CHECK_EQ(foldOfOne(16), foldOfOne(SUPERSONIC_AUDIO_GROUP_SFX));
    CHECK_EQ(foldOfOne(1 << 20), foldOfOne(SUPERSONIC_AUDIO_GROUP_SFX));
    CHECK(foldOfOne(SUPERSONIC_AUDIO_GROUP_MUSIC) != foldOfOne(SUPERSONIC_AUDIO_GROUP_SFX));
    CHECK(foldOfOne(15) != foldOfOne(SUPERSONIC_AUDIO_GROUP_SFX));   // the last of the sixteen is a group of its own
    const uint64_t groups = ledgerFold(w.registry);
    for (const int group : {-1, 16, 99, 1 << 20}) a.setGroupVolume(a.opaque, group, 0.5f, 0.0f);   // none of them is a group
    a.setGroupVolume(a.opaque, SUPERSONIC_AUDIO_GROUP_MUSIC, kNaN, 0.0f);   // and a volume that is not a number changes nothing
    CHECK_EQ(ledgerFold(w.registry), groups);
    a.setGroupVolume(a.opaque, 15, 0.5f, 0.0f);
    CHECK(ledgerFold(w.registry) != groups);   // the last group is one
    a.setGroupVolume(a.opaque, SUPERSONIC_AUDIO_GROUP_MASTER, 0.5f, 0.0f);

    // The cap: 256 live sounds, then 0, and one ended makes room.
    LedgerWorld full;
    ScriptEngine::Blocks fb = ScriptEngine::MakeBlocks(full.registry);
    unsigned int last = 0;
    for (int i = 0; i < 256; ++i) {
        last = fb.audio.play(fb.audio.opaque, "generated:x", 1.0f, 1.0f, 1, 2);
        if (last == 0) break;
    }
    CHECK_EQ(last, 256u);
    CHECK_EQ(fb.audio.play(fb.audio.opaque, "generated:x", 1.0f, 1.0f, 1, 2), 0u);
    CHECK_EQ(fb.audio.playAt(fb.audio.opaque, "generated:x", good, 1.0f, 1.0f, 2), 0u);
    fb.audio.stop(fb.audio.opaque, 7, 0.0f);
    full.tick();   // 7 finishes in this tick, and is retired in the next
    full.tick();
    CHECK_EQ(fb.audio.play(fb.audio.opaque, "generated:x", 1.0f, 1.0f, 1, 2), 257u);
}

void testTheCallsThatNameAHandleAndTheReadsMakeNoLedgerWhereThereIsNone() {
    AudioClipInfo::Clear();
    entt::registry registry;
    ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    SupersonicScriptAudio& a = blocks.audio;
    a.stop(a.opaque, 1, 0.0f);
    a.setVolume(a.opaque, 1, 0.5f, 0.0f);
    a.setPitch(a.opaque, 1, 1.5f);
    a.pause(a.opaque, 1, 1);
    a.seek(a.opaque, 1, 0.5f);
    CHECK_EQ(a.isPlaying(a.opaque, 1), 0);
    CHECK_EQ(a.wasFinished(a.opaque, 1), 0);
    CHECK(registry.ctx().find<AudioLedger>() == nullptr);   // no sound was ever asked for, so there is no ledger to be made by asking about one
    CHECK_EQ(StateHash::Compute(registry), StateHash::Compute(entt::registry{}));
    // A group's volume is a command, and is the first thing a ledger is made for.
    a.setGroupVolume(a.opaque, SUPERSONIC_AUDIO_GROUP_MUSIC, 0.5f, 0.0f);
    CHECK(registry.ctx().find<AudioLedger>() != nullptr);
    if (registry.ctx().find<AudioLedger>()) CHECK(registry.ctx().find<AudioLedger>()->Active());
}

void testAStringTheScriptOwnsIsCopiedBeforeTheCallReturns() {
    AudioClipInfo::Clear();
    rememberClip("generated:first", 1000);
    rememberClip("generated:second", 1000);
    LedgerWorld w;
    w.ledger().SetEngineAttached(true);   // so that the engine's half keeps what it was asked
    ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(w.registry);
    SupersonicScriptAudio& a = blocks.audio;
    const float at[3] = {1.0f, 2.0f, 3.0f};
    char buffer[32];
    // (not std::strcpy: C4996 under MSVC /WX)
    const auto put = [&buffer](const char* text) { std::snprintf(buffer, sizeof(buffer), "%s", text); };
    put("generated:first");
    CHECK_EQ(a.play(a.opaque, buffer, 1.0f, 1.0f, 0, 2), 1u);
    put("generated:second");   // the script reuses its buffer
    CHECK_EQ(a.playAt(a.opaque, buffer, at, 1.0f, 1.0f, 2), 2u);
    put("XXXXXXXXXXXXXXXXX");
    const std::vector<AudioLedger::Command> commands = w.ledger().TakeCommands();
    CHECK_EQ(commands.size(), size_t{2});
    if (commands.size() == 2) {
        CHECK(commands[0].path == "generated:first");
        CHECK(!commands[0].positional);
        CHECK(commands[1].path == "generated:second");
        CHECK(commands[1].positional);
        CHECK(commands[1].position == glm::vec3(1.0f, 2.0f, 3.0f));
    }
}

// A script that plays a sound again when the one it started has ended: the thing the block is for, a branch on what the sound is doing. What it
// saw, and the hash after every tick, must not depend on whether an engine is there or how it is fed.
struct BranchingRun {
    std::vector<std::string> seen;
    std::vector<uint64_t> hashes;
    std::vector<unsigned int> handles;
    int restarts{0};
    int edges{0};
    size_t mostVoices{0};
};

BranchingRun runTheBranchingScript(int leg) {
    AudioClipInfo::Clear();
    BranchingRun run;
    ScriptedWorld w;
    std::unique_ptr<AudioEngine> engine;
    if (leg == 0) {
        rememberClip("generated:c", 1500);
    } else {
        engine = std::make_unique<AudioEngine>(headlessOptions());
        engine->AddClip("generated:c", sawClip(1500));
        AudioSystem::Attach(w.registry, *engine);
    }
    unsigned int handle = 0;
    g_audioPlan.act = [&](const SupersonicScriptAudio& audio, int) {
        const bool edge = audio.wasFinished(audio.opaque, handle) != 0;
        if (edge) ++run.edges;
        if (!audio.isPlaying(audio.opaque, handle)) {
            handle = audio.play(audio.opaque, "generated:c", 1.0f, 1.0f, 0, SUPERSONIC_AUDIO_GROUP_SFX);
            run.handles.push_back(handle);
            ++run.restarts;
        }
        run.seen.push_back(std::string(edge ? "F" : "-") + (audio.isPlaying(audio.opaque, handle) ? "P" : "-"));
    };
    for (int t = 0; t < 40; ++t) {
        w.tick();
        if (engine) {
            AudioSystem::Update(w.registry, *engine, kTick);
            if (leg == 1) {
                engine->PumpHeadless(750);
            } else {
                const size_t pieces[] = {61, 7, 1, 333};
                size_t left = 750;
                for (size_t k = 0; left > 0; ++k) {
                    const size_t n = std::min(left, pieces[k % 4]);
                    engine->PumpHeadless(n);
                    left -= n;
                }
            }
            run.mostVoices = std::max(run.mostVoices, AudioLedger::For(w.registry).EngineVoices().size());
        }
        run.hashes.push_back(StateHash::Compute(w.registry));
    }
    if (engine) AudioSystem::Detach(w.registry);
    return run;
}

void testAScriptThatBranchesOnTheBlockPlaysTheSameWithNoEngineAndWithOne() {
    const BranchingRun none = runTheBranchingScript(0);
    const BranchingRun one = runTheBranchingScript(1);
    const BranchingRun odd = runTheBranchingScript(2);
    // Worked out by hand: it plays in its first call, the sound is over at the end of the second tick, the third call sees the edge and plays again.
    CHECK_EQ(none.restarts, 20);
    CHECK_EQ(none.edges, 19);
    CHECK((none.handles.size() == 20 && none.handles.front() == 1u && none.handles.back() == 20u));
    CHECK(none.seen.size() == 40 && none.seen[0] == "-P" && none.seen[1] == "-P" && none.seen[2] == "FP" && none.seen[3] == "-P");
    CHECK(one.seen == none.seen);
    CHECK(odd.seen == none.seen);
    CHECK(one.handles == none.handles);
    CHECK(odd.handles == none.handles);
    CHECK(one.hashes == none.hashes);
    CHECK(odd.hashes == none.hashes);
    CHECK(one.mostVoices >= 1);   // the engine was playing them, so the equality is not between runs of silence
    CHECK(odd.mostVoices >= 1);
    CHECK(none.hashes.front() != none.hashes.back());
}

void testAScriptsPlayIsAdvancedByTheDriversLedgerTickInTheSameTick() {
    AudioClipInfo::Clear();
    rememberClip("generated:probe", 1500);   // 800 frames a tick at 1/60
    const char* args[] = {"test_audiotransport", "--headless", "--scene", "assets/scenes/MainScene.scene", "--frames", "8"};
    const LaunchOptions options = LaunchOptions::Parse(6, args);
    CHECK(options.ok);
    if (!options.ok) return;
    ScriptedWorld unused;   // registers the probe script and clears the plan
    SimulationHost host(options);
    entt::registry& registry = host.Registry();
    const entt::entity scripted = registry.create();
    registry.emplace<TransformComponent>(scripted);
    registry.emplace<ScriptComponent>(scripted).scriptName = "AudioProbe";
    unsigned int handle = 0;
    int finishedAt = 0;
    std::vector<int> playingAt;
    g_audioPlan.act = [&](const SupersonicScriptAudio& audio, int call) {
        if (call == 1) handle = audio.play(audio.opaque, "generated:probe", 1.0f, 1.0f, 0, SUPERSONIC_AUDIO_GROUP_SFX);
        if (audio.wasFinished(audio.opaque, handle) && finishedAt == 0) finishedAt = call;
        if (audio.isPlaying(audio.opaque, handle)) playingAt.push_back(call);
    };
    host.RunFrames(8);
    CHECK_EQ(handle, 1u);
    CHECK_EQ(finishedAt, 3);   // the second tick's ledger clock ended it, and the third tick's script is the first to see the edge
    CHECK((playingAt == std::vector<int>{1, 2}));
    CHECK(registry.ctx().find<AudioLedger>() != nullptr);
}

} // namespace

// ---- The loop a clip carries (S11 step 5) ---------------------------------------------------------------------------
//
// A WAV's smpl chunk or an Ogg's LOOPSTART becomes AudioClip::loopStartFrame and loopEndFrame (test_audio holds the parsing). What is held
// here is what the rest of the engine does with them: the mixer's voice that LOOPS wraps inside them, a one-shot ignores them, the clip-length
// service passes them on, and the ledger wraps where the voice does.

// Where the voice's cursor is, as a source frame, `j` frames after it was at `from`, for a loop [a, b) with an intro before it.
size_t sourceFrameInLoop(size_t from, size_t j, size_t a, size_t b) {
    const size_t p = from + j;
    return p < a ? p : a + (p - a) % (b - a);
}

void testAClipsOwnLoopIsTheLoopOfAVoiceThatLoopsAndAOneShotPlaysPastIt() {
    for (const auto& blocks : kBlockSplits) {
        AudioClip clip = sawClip(6000);
        clip.loopStartFrame = 1500;
        clip.loopEndFrame = 3000;
        AudioMixer mixer(48000, 2);
        mixer.Add(clip, true, 1.0f, 1.0f);
        const std::vector<float> out = render(mixer, 8000, blocks);
        bool matches = true;
        for (size_t i = 0; i < 8000; ++i) matches = matches && closeTo(leftAt(out, i), sawAt(sourceFrameInLoop(0, i, 1500, 3000)) * kCentre);
        CHECK_MSG(matches, "the intro once, then [1500, 3000) over and over");
        CHECK_EQ(countKind(takeEvents(mixer), AudioEventKind::Looped), size_t{4});   // frames 3000, 4500, 6000, 7500
    }
    // The same clip as a one-shot ignores the loop: the whole of it, then over.
    AudioClip clip = sawClip(6000);
    clip.loopStartFrame = 1500;
    clip.loopEndFrame = 3000;
    AudioMixer mixer(48000, 2);
    const AudioMixer::VoiceId voice = mixer.Add(clip, false, 1.0f, 1.0f);
    const std::vector<float> out = render(mixer, 7000, {4096});
    bool whole = true;
    for (size_t i = 0; i < 6000; ++i) whole = whole && closeTo(leftAt(out, i), sawAt(i) * kCentre);
    CHECK(whole);
    CHECK(silentBetween(out, 6000, 7000));
    CHECK(!mixer.IsPlaying(voice));
}

void testAVoiceThatIsTurnedIntoALoopLiveLoopsInsideTheClipsLoop() {
    AudioClip clip = sawClip(6000);
    clip.loopStartFrame = 1500;
    clip.loopEndFrame = 3000;
    AudioMixer mixer(48000, 2);
    const AudioMixer::VoiceId voice = mixer.Add(clip, false, 1.0f, 1.0f);
    render(mixer, 1000, {4096});
    mixer.SetLoop(voice, true);
    const std::vector<float> out = render(mixer, 4000, {4096});
    bool matches = true;
    for (size_t j = 0; j < 4000; ++j) matches = matches && closeTo(leftAt(out, j), sawAt(sourceFrameInLoop(1000, j, 1500, 3000)) * kCentre);
    CHECK_MSG(matches, "from frame 1000 to 3000, then [1500, 3000)");
}

void testAVoicesLoopPointsOverrideTheClipsAndZeroIsTheWholeClip() {
    AudioClip clip = sawClip(6000);
    clip.loopStartFrame = 1500;
    clip.loopEndFrame = 3000;
    {
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        mixer.SetLoopPointsSeconds(voice, 500.0 / 48000.0, 1000.0 / 48000.0);
        const std::vector<float> out = render(mixer, 4000, {4096});
        bool matches = true;
        for (size_t i = 0; i < 4000; ++i) matches = matches && closeTo(leftAt(out, i), sawAt(sourceFrameInLoop(0, i, 500, 1000)) * kCentre);
        CHECK_MSG(matches, "the points a game sets are the voice's, not the clip's");
    }
    {
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        mixer.SetLoopPointsSeconds(voice, 0.0, 0.0);   // nothing asked is the whole clip: how a game opts out of the file's loop
        const std::vector<float> out = render(mixer, 13000, {4096});
        bool matches = true;
        for (size_t i = 0; i < 13000; ++i) matches = matches && closeTo(leftAt(out, i), sawAt(i % 6000) * kCentre);
        CHECK_MSG(matches, "the whole clip over and over");
    }
}

void testALoopThatDoesNotFitTheClipIsIgnoredByTheMixer() {
    // A clip built by hand can say anything; the mixer reads the loop only if hasLoopPoints() does.
    const std::pair<uint64_t, uint64_t> bad[] = {{3000, 2000}, {2000, 2000}, {1000, 7000}, {0, 0}, {6000, 6001}, {0, UINT64_MAX}};
    for (const auto& points : bad) {
        AudioClip clip = sawClip(6000);
        clip.loopStartFrame = points.first;
        clip.loopEndFrame = points.second;
        CHECK(!clip.hasLoopPoints());
        AudioMixer mixer(48000, 2);
        mixer.Add(clip, true, 1.0f, 1.0f);
        const std::vector<float> out = render(mixer, 13000, {4096});
        bool matches = true;
        for (size_t i = 0; i < 13000; ++i) matches = matches && closeTo(leftAt(out, i), sawAt(i % 6000) * kCentre);
        CHECK_MSG(matches, "the whole clip over and over for (" + std::to_string(points.first) + ", " + std::to_string(points.second) + ")");
    }
    AudioClip clip = sawClip(6000);
    clip.loopStartFrame = 0;
    clip.loopEndFrame = 6000;
    CHECK_MSG(clip.hasLoopPoints(), "a loop that is the whole clip is a loop to the mixer, and the same one as none");
}

void testTheClipsLoopIsInSourceFramesAtAnyRateAndPitch() {
    // A clip at 22050 Hz played at pitch 1.3 on a 48000 Hz mixer steps 0.597... source frames an output frame; the loop is in SOURCE frames.
    AudioClip clip = sawClip(6000, 22050);
    clip.loopStartFrame = 1500;
    clip.loopEndFrame = 3000;
    AudioMixer mixer(48000, 2);
    const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.3f);
    const double step = (22050.0 / 48000.0) * static_cast<double>(1.3f);
    double cursor = 0.0;
    size_t wraps = 0;
    std::vector<float> scratch(2 * 4096);
    size_t done = 0;
    const size_t total = 600000;
    while (done < total) {
        const size_t n = std::min<size_t>(4096, total - done);
        mixer.Mix(scratch.data(), n);
        for (size_t f = 0; f < n; ++f) {
            if (cursor >= 3000.0) {
                cursor = 1500.0 + std::fmod(cursor - 1500.0, 1500.0);
                ++wraps;
            }
            cursor += step;
        }
        done += n;
    }
    CHECK(wraps > 100);
    CHECK_EQ(mixer.PositionOf(voice), cursor);
}

void testTheClipLengthServiceCarriesTheLoopAndOnlyOneThatFits() {
    AudioClipInfo::Clear();
    AudioClipInfo::Info info;
    // From a file: the embedded WAV whose smpl chunk is the loop [200, 800) of 1000 frames at 22050 Hz.
    const fs::path file = scratchDir() / "loopy.wav";
    {
        std::ofstream f(file, std::ios::binary);
        f.write(reinterpret_cast<const char*>(AudioFixtures::kSmplWav), static_cast<std::streamsize>(sizeof(AudioFixtures::kSmplWav)));
    }
    CHECK(AudioClipInfo::Get(file.string(), info));
    CHECK_EQ(info.frames, uint64_t{1000});
    CHECK_EQ(info.sampleRate, 22050u);
    CHECK_EQ(info.loopStart, uint64_t{200});
    CHECK_EQ(info.loopEnd, uint64_t{800});
    std::error_code ignored;
    fs::remove(file, ignored);

    // From a name a game teaches it: kept when it fits the length it comes with, and zero when it does not.
    struct Case {
        const char* what;
        uint64_t start;
        uint64_t end;
        bool kept;
    };
    const Case cases[] = {
        {"a loop inside the clip", 1000, 2000, true},
        {"a loop to the last frame", 1, 3000, true},
        {"an end past the clip", 1000, 3001, false},
        {"a start after the end", 2000, 1000, false},
        {"a loop of no frames", 1500, 1500, false},
        {"no loop", 0, 0, false},
        {"the whole clip, which is no loop", 0, 3000, false},
    };
    for (const Case& c : cases) {
        AudioClipInfo::Remember("generated:told-loop", AudioClipInfo::Info{3000, 48000, 1, c.start, c.end});
        CHECK_MSG(AudioClipInfo::Get("generated:told-loop", info), c.what);
        CHECK_MSG(info.frames == 3000 && info.sampleRate == 48000, std::string(c.what) + ": the length is kept whatever the loop");
        CHECK_MSG(c.kept ? (info.loopStart == c.start && info.loopEnd == c.end) : (info.loopStart == 0 && info.loopEnd == 0), c.what);
    }
    // A clip that is no frames at all is the failure it was, loop or no loop.
    AudioClipInfo::Remember("generated:told-loop", AudioClipInfo::Info{0, 48000, 1, 1000, 2000});
    CHECK(!AudioClipInfo::Get("generated:told-loop", info));
    CHECK(info.frames == 0 && info.loopStart == 0 && info.loopEnd == 0);
}

void testTheEngineTeachesTheLoopOfWhatItHolds() {
    AudioClipInfo::Clear();
    AudioEngine engine(headlessOptions());
    AudioClipInfo::Info info;
    AudioClip clip = sawClip(6000);
    clip.loopStartFrame = 1500;
    clip.loopEndFrame = 3000;
    engine.AddClip("generated:loop-added", clip);
    CHECK(AudioClipInfo::Get("generated:loop-added", info));
    CHECK_EQ(info.loopStart, uint64_t{1500});
    CHECK_EQ(info.loopEnd, uint64_t{3000});
    clip.loopStartFrame = 4000;   // a loop that does not fit is not told
    clip.loopEndFrame = 3000;
    engine.AddClip("generated:loop-added", clip);
    CHECK(AudioClipInfo::Get("generated:loop-added", info));
    CHECK(info.frames == 6000 && info.loopStart == 0 && info.loopEnd == 0);

    // And from a file the engine decoded.
    const fs::path file = scratchDir() / "engine-loopy.wav";
    {
        std::ofstream f(file, std::ios::binary);
        f.write(reinterpret_cast<const char*>(AudioFixtures::kSmplWav), static_cast<std::streamsize>(sizeof(AudioFixtures::kSmplWav)));
    }
    CHECK(engine.LoadClip(file.string()) != nullptr);
    std::error_code ignored;
    fs::remove(file, ignored);
    CHECK(AudioClipInfo::Get(file.string(), info));
    CHECK_EQ(info.loopStart, uint64_t{200});
    CHECK_EQ(info.loopEnd, uint64_t{800});
    CHECK(engine.UnloadClip(file.string()));
}

void testTheLedgerLoopsInsideTheLoopTheClipCarriesAsTheVoiceDoes() {
    AudioClipInfo::Clear();
    // 3000 frames at 48000 Hz, a tick of 750 frames, the loop [1000, 2000).
    AudioClipInfo::Remember("generated:loopy", AudioClipInfo::Info{3000, 48000, 1, 1000, 2000});
    AudioPlayParams loop;
    loop.loop = true;
    {
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:loopy", loop);
        double expected = 0.0;
        bool matches = true;
        for (int t = 1; t <= 60; ++t) {
            w.tick();
            expected += 750.0;
            while (expected >= 2000.0) expected -= 1000.0;
            matches = matches && w.ledger().ElapsedFrames(h) == expected && w.ledger().IsPlaying(h);
        }
        CHECK_MSG(matches, "the intro once, then [1000, 2000) for ever, and never finished");
        CHECK_EQ(w.ledger().ElapsedFrames(h) < 2000.0 && w.ledger().ElapsedFrames(h) >= 1000.0, true);
    }
    {
        // A one-shot of the same clip is the whole clip: it finishes at its end (3000 frames is four ticks), not at the loop's.
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:loopy", AudioPlayParams{});
        CHECK_EQ(w.ticksToFinish(h), 4);
    }
    {
        // A loop sought past the clip's end is at the end of its LOOP, as the mixer's voice is, and wraps from there.
        AudioClipInfo::Remember("generated:loopy2", AudioClipInfo::Info{3000, 48000, 1, 1000, 1800});
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:loopy2", loop);
        w.ledger().Seek(h, 100.0f);
        CHECK_EQ(w.ledger().ElapsedFrames(h), 1800.0);
        w.tick();
        CHECK_EQ(w.ledger().ElapsedFrames(h), 1750.0);   // 1800 + 750 - 800
    }
    // And the mixer's voice of the same clip and the same loop is at the same place after the same frames: one tick of 750 frames a time.
    {
        AudioClip clip = sawClip(3000);
        clip.loopStartFrame = 1000;
        clip.loopEndFrame = 2000;
        AudioMixer mixer(48000, 2);
        const AudioMixer::VoiceId voice = mixer.Add(clip, true, 1.0f, 1.0f);
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play("generated:loopy", loop);
        std::vector<float> scratch(2 * 750);
        bool agree = true;
        int atTheEdge = 0;
        for (int t = 1; t <= 40; ++t) {
            mixer.Mix(scratch.data(), 750);
            w.tick();
            const double voicePlace = mixer.PositionOf(voice);
            const double ledgerPlace = w.ledger().ElapsedFrames(h);
            // The ledger wraps at the tick; the voice wraps at the top of its next frame, so a tick that ends exactly on the loop's end
            // finds the voice AT the end and the ledger already at the start: the same instant, written twice.
            const bool sameInstant = voicePlace == 2000.0 && ledgerPlace == 1000.0;
            atTheEdge += sameInstant ? 1 : 0;
            agree = agree && (voicePlace == ledgerPlace || sameInstant);
        }
        CHECK_MSG(agree, "ledger and voice are at the same frame after every tick");
        CHECK_MSG(atTheEdge >= 5, "and the edge case was met: " + std::to_string(atTheEdge));
    }
}

void testTwoLedgersThatDifferOnlyInTheLoopOfTheirClipHashDifferently() {
    uint64_t folds[2] = {0, 0};
    for (int i = 0; i < 2; ++i) {
        AudioClipInfo::Clear();
        AudioClipInfo::Remember("generated:fold", AudioClipInfo::Info{3000, 48000, 1, i == 0 ? uint64_t{1000} : uint64_t{1500}, 2000});
        LedgerWorld w;
        AudioPlayParams loop;
        loop.loop = true;
        w.ledger().Play("generated:fold", loop);
        w.tick(3);
        folds[i] = ledgerFold(w.registry);
    }
    CHECK_MSG(folds[0] != folds[1], "the loop is part of what the ledger says happened");
}

// ---- What the closing mutation pass found (S11) --------------------------------------------------------------------------
//
// Each case below was written for a defect the pass made on purpose and no test noticed (docs/planning/2026-12-12-s11-mutants/README.md names
// the mutant of each in the comment that opens it); the first of them is a defect of the code itself, which the pass found by making it.

void testAPausedVoiceTheCapTakesFromStaysSilentWhileItFadesOut() {
    // The mutant T21: the cap's take put the stolen voice's pause gain back to 1. A voice that was PAUSED, and heard before, is then audible
    // at its own level for the 128 frames it takes to fade out under the voice that took its place: a blip of a sound the player had paused.
    // The oracle is the same two calls with the paused voice removed, which is silence; a stolen voice that is silent adds nothing to it.
    const AudioClip clip = levelClip(16384, 40000);
    AudioPlayParams low;
    low.priority = 10;
    AudioPlayParams high;
    high.priority = 200;
    std::vector<float> outs[2];
    for (int variant = 0; variant < 2; ++variant) {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(1);
        const AudioMixer::VoiceId first = mixer.Add(clip, low);
        render(mixer, 300, {64});
        mixer.Pause(first);
        render(mixer, 500, {64});   // settled: it has been silent for a while
        if (variant == 0) {
            mixer.Add(clip, high);
            CHECK_EQ(mixer.Stats().stolen, 1u);
            CHECK_MSG(!mixer.IsPlaying(first), "the voice the cap took is gone for a caller");
        } else {
            mixer.Remove(first);
            mixer.Add(clip, high);
        }
        outs[variant] = render(mixer, 600, {64});
    }
    CHECK_MSG(sameBits(outs[0], outs[1]), "a paused voice that the cap takes from fades out in silence");
    // The control: the oracle is not silent, the voice that took the place is heard.
    CHECK_MSG(std::fabs(leftAt(outs[1], 300)) > 0.1f, "and the voice that took its place is heard");
}

void testAHugeTimeIsALongRampAndNotAStep() {
    // The mutant T04: a ramp's frame count was cut to 2^40 and not 2^30 before it went into a 32-bit length, which a time of a billion seconds
    // wraps to zero: a group's gain or pause that was asked to take for ever happened at once.
    const AudioClip clip = levelClip(16384, 30000);
    const float full = levelOf(16384) * kCentre;
    for (int which = 0; which < 2; ++which) {
        AudioMixer mixer(48000, 2);
        AudioPlayParams loop;
        loop.loop = true;
        mixer.Add(clip, loop);
        render(mixer, 300, {64});
        if (which == 0) mixer.SetGroupGain(AudioGroups::Sfx, 0.0f, 1.0e9f);
        else mixer.SetGroupPaused(AudioGroups::Sfx, true, 1.0e9f);
        const std::vector<float> out = render(mixer, 2000, {64, 61});
        CHECK_MSG(closeTo(leftAt(out, 1999), full, 1e-4f), which == 0 ? "a gain over a billion seconds has hardly moved" : "a pause over a billion seconds has hardly begun");
    }
}

void testAnOffsetPastTheClipIsTheEndOfItAndAOneShotThereIsOverBeforeItIsHeard() {
    // The mutants T13 (the offset not clamped: a loop that starts past its clip's end is put somewhere in the middle by the wrap) and T19 (a
    // one-shot that starts at its end is a voice that plays: it is over only when the first block is asked for).
    const AudioClip clip = sawClip(1000);
    {
        std::vector<float> outs[2];
        double positions[2] = {0.0, 0.0};
        for (int i = 0; i < 2; ++i) {
            AudioMixer mixer(48000, 2);
            AudioPlayParams params;
            params.loop = true;
            params.startOffsetSeconds = i == 0 ? 100.0123f : 0.0208334f;   // a hundred seconds in; and just past 1000 frames
            const AudioMixer::VoiceId voice = mixer.Add(clip, params);
            positions[i] = mixer.PositionOf(voice);
            outs[i] = render(mixer, 3000, {64, 61});
        }
        CHECK_EQ(positions[0], 1000.0);
        CHECK_EQ(positions[1], 1000.0);
        CHECK_MSG(sameBits(outs[0], outs[1]), "an offset past a loop's end is the loop's end: it wraps at its first frame");
    }
    {
        AudioMixer mixer(48000, 2);
        AudioPlayParams params;
        params.startOffsetSeconds = 100.0f;
        const AudioMixer::VoiceId voice = mixer.Add(clip, params);
        CHECK_MSG(!mixer.IsPlaying(voice), "a one-shot that starts at its end is over before a block is asked for");
        const std::vector<AudioEvent> events = takeEvents(mixer);
        CHECK_EQ(events.size(), size_t{1});
        CHECK(!events.empty() && events[0].kind == AudioEventKind::Finished && events[0].voice == voice);
    }
}

void testTheEventQueueKeepsTheNewestOfAnyVoiceNotTheNewestOfTheLastOne() {
    // The mutant T27: a full queue dropped its newest and kept the oldest, which a test of ONE voice's events cannot tell from the other
    // (the oldest 256 of a loop's wraps are as good as the newest 256): the queue is the engine's, and the voice that spoke last is the one
    // that is left in it.
    const AudioClip clip = sawClip(2);
    AudioMixer mixer(48000, 2);
    AudioPlayParams loop;
    loop.loop = true;
    const AudioMixer::VoiceId first = mixer.Add(clip, loop);
    render(mixer, 1000, {1000});   // 500 wraps: the queue is full of this voice's
    mixer.Remove(first);
    const AudioMixer::VoiceId second = mixer.Add(clip, loop);
    render(mixer, 1000, {1000});
    const std::vector<AudioEvent> events = takeEvents(mixer);
    CHECK_EQ(events.size(), size_t{256});
    CHECK_MSG(std::all_of(events.begin(), events.end(), [&](const AudioEvent& e) { return e.voice == second; }),
              "what is left in a full queue is the newest, and the first voice's are gone");
    CHECK(mixer.Stats().eventsDropped > 500);
}

void testAVoiceTheCapTookWhoseClipEndsInsideItsFadeSaysNothing() {
    // The mutant T25: a voice the cap took the place of said it was Finished when its clip ran out under the fade, to an owner that had
    // already forgotten the id (a voice that is not the owner's does not speak).
    const AudioClip shortClip = levelClip(16384, 150);
    const AudioClip longClip = levelClip(16384, 40000);
    AudioMixer mixer(48000, 2);
    mixer.SetMaxVoices(1);
    AudioPlayParams low;
    low.priority = 10;
    const AudioMixer::VoiceId first = mixer.Add(shortClip, low);
    render(mixer, 100, {64});
    AudioPlayParams high;
    high.priority = 200;
    mixer.Add(longClip, high);
    CHECK_EQ(mixer.Stats().stolen, 1u);
    render(mixer, 400, {64});   // the clip ends 50 frames into the 128 of the fade
    const std::vector<AudioEvent> events = takeEvents(mixer);
    CHECK_MSG(std::none_of(events.begin(), events.end(), [&](const AudioEvent& e) { return e.voice == first; }),
              "a voice that was taken sends no event, whatever happens to it under its fade");
    CHECK_EQ(mixer.VoiceCount(), size_t{1});   // and it is gone
}

void testAFadeToALevelOutsideZeroAndOneIsClamped() {
    // The mutant T54: the level of a fade went to the voice unclamped (a fade to 3 is louder than full; one to -1 is out of phase).
    const AudioClip clip = levelClip(16384, 40000);
    const float full = levelOf(16384) * kCentre;
    AudioMixer mixer(48000, 2);
    AudioPlayParams params;
    params.volume = 0.5f;
    const AudioMixer::VoiceId voice = mixer.Add(clip, params);
    render(mixer, 100, {64});
    mixer.FadeTo(voice, 3.0f, 0.005f);
    const std::vector<float> up = render(mixer, 600, {64});
    CHECK(closeTo(leftAt(up, 599), full));
    mixer.FadeTo(voice, -1.0f, 0.005f);
    const std::vector<float> down = render(mixer, 600, {64});
    CHECK_EQ(leftAt(down, 599), 0.0f);
    CHECK(silentBetween(down, 300, 600));
}

void testAFadeToTheSameLevelInAnotherShapeIsANewFade() {
    // The mutant T56: a repeated call is left running whatever its shape, so asking for an equal-power fade to the level a linear one was
    // heading to changed nothing. (The same level and the same shape IS left running: testAFadeThatIsRepeatedEveryFrameArrives...)
    const AudioClip clip = levelClip(16384, 90000);
    const float level = levelOf(16384) * kCentre;
    AudioMixer mixer(48000, 2);
    AudioPlayParams params;
    params.volume = 0.2f;
    const AudioMixer::VoiceId voice = mixer.Add(clip, params);
    render(mixer, 100, {64});
    mixer.FadeTo(voice, 0.6f, 1.0f, FadeShape::Linear);
    render(mixer, 24000, {64});   // half way: 0.4
    mixer.FadeTo(voice, 0.6f, 1.0f, FadeShape::EqualPower);
    const std::vector<float> out = render(mixer, 24001, {64});
    const double from = static_cast<double>(0.2f + (0.6f - 0.2f) * 0.5f);
    const double expected = from + (static_cast<double>(0.6f) - from) * std::sqrt(0.5);
    CHECK_MSG(closeTo(leftAt(out, 24000), static_cast<float>(expected) * level, 2e-5f), "half a second into the new fade it is on the square root's curve");
    // The control: the linear fade, left running, would have arrived at 0.6 by then.
    CHECK(std::fabs(leftAt(out, 24000) - 0.6f * level) > 1e-3f);
}

void testAOneShotThatPlaysOutAtAHighPitchEndsAtTheClipsEndAndNoFurther() {
    // The mutant T66: the position of a finished voice was its cursor, which a step of 1.5 leaves half a frame past the end.
    const AudioClip clip = sawClip(1000);
    AudioMixer mixer(48000, 2);
    AudioPlayParams params;
    params.pitch = 1.5f;
    const AudioMixer::VoiceId voice = mixer.Add(clip, params);
    render(mixer, 1000, {1000});
    CHECK(!mixer.IsPlaying(voice));
    CHECK(mixer.PositionOf(voice) > 1000.0);   // the cursor is past it...
    CHECK_EQ(mixer.PositionSecondsOf(voice), mixer.DurationSecondsOf(voice));   // ...the position is not
}

void testAGroupsPauseThatIsRepeatedEveryFrameLands() {
    // The mutant T69: SetGroupPaused of a group that is pausing restarted its ramp (a voice's Pause is held to this by an older case; a
    // group's was not), so a game that sets it every frame never got it to silence.
    const AudioClip clip = levelClip(16384, 30000);
    AudioMixer mixer(48000, 2);
    AudioPlayParams loop;
    loop.loop = true;
    const AudioMixer::VoiceId voice = mixer.Add(clip, loop);
    render(mixer, 300, {64});
    std::vector<float> all;
    for (int i = 0; i < 600; ++i) {
        mixer.SetGroupPaused(AudioGroups::Sfx, true, 0.005f);   // a ramp of 240 frames
        const std::vector<float> one = render(mixer, 1, {1});
        all.insert(all.end(), one.begin(), one.end());
    }
    CHECK_MSG(silentBetween(all, 400, 600), "a pause asked for every frame has landed after its 240 frames");
    const double stopped = mixer.PositionOf(voice);
    render(mixer, 500, {64});
    CHECK_EQ(mixer.PositionOf(voice), stopped);
}

void testMastersPauseIsOneRampForAVoiceInMasterAndForAVoiceInAnotherGroup() {
    // The mutants T77 (a voice in Master met its pause gain twice, as Master's own ramp and as its group's) and T78 (Master's pause never
    // froze a voice, which went on moving behind the silence: when the pause was lifted the sound was somewhere else).
    const AudioClip clip = levelClip(16384, 30000);
    std::vector<float> outs[2];
    for (int variant = 0; variant < 2; ++variant) {
        AudioMixer mixer(48000, 2);
        AudioPlayParams loop;
        loop.loop = true;
        loop.group = variant == 0 ? AudioGroups::Master : AudioGroups::Sfx;
        mixer.Add(clip, loop);
        render(mixer, 300, {64});
        mixer.SetGroupPaused(AudioGroups::Master, true, 0.01f);
        outs[variant] = render(mixer, 1000, {64, 61});
    }
    CHECK_MSG(sameBits(outs[0], outs[1]), "a voice is paused by Master's ramp once, in Master or out of it");
    CHECK(leftAt(outs[0], 100) > 0.0f && leftAt(outs[0], 100) < leftAt(outs[0], 0));   // and it is a ramp, not a step
    CHECK(silentBetween(outs[0], 500, 1000));

    const AudioClip saw = sawClip(5000);
    for (const uint8_t group : {AudioGroups::Master, AudioGroups::Sfx}) {
        AudioMixer mixer(48000, 2);
        AudioPlayParams loop;
        loop.loop = true;
        loop.group = group;
        const AudioMixer::VoiceId voice = mixer.Add(saw, loop);
        render(mixer, 300, {64});
        mixer.SetGroupPaused(AudioGroups::Master, true, 0.01f);
        render(mixer, 1000, {64});
        const double stopped = mixer.PositionOf(voice);
        CHECK(stopped > 300.0);
        render(mixer, 2000, {64, 61});
        CHECK_MSG(mixer.PositionOf(voice) == stopped, "Master's pause freezes a voice of any group");
    }
}

void testAVoiceAtNothingThatIsFadedUpIsHeard() {
    // The mutant T81: a voice whose volume is zero and settled took the silent path even with a fade running to a level, so a fade-up
    // from nothing (the way a sound is brought in) was never heard.
    const AudioClip clip = levelClip(16384, 40000);
    const float full = levelOf(16384) * kCentre;
    AudioMixer mixer(48000, 2);
    AudioPlayParams params;
    params.volume = 0.0f;
    const AudioMixer::VoiceId voice = mixer.Add(clip, params);
    render(mixer, 300, {64});
    mixer.FadeTo(voice, 1.0f, 0.01f);   // 480 frames
    const std::vector<float> out = render(mixer, 1000, {64});
    CHECK(closeTo(leftAt(out, 240), full * 0.5f, 1e-5f));
    CHECK(closeTo(leftAt(out, 900), full));
}

void testLoopPointsThatAreNoLongerALoopPutTheWholeClipBack() {
    // The mutant T52: setting points that do not make a loop (an end not after the start) left the PREVIOUS points in place.
    const AudioClip clip = sawClip(3000);
    std::vector<float> outs[2];
    for (int variant = 0; variant < 2; ++variant) {
        AudioMixer mixer(48000, 2);
        AudioPlayParams loop;
        loop.loop = true;
        const AudioMixer::VoiceId voice = mixer.Add(clip, loop);
        if (variant == 0) {
            mixer.SetLoopPointsSeconds(voice, 0.01, 0.04);   // frames 480..1920: a real loop
            mixer.SetLoopPointsSeconds(voice, 0.03, 0.01);   // an end before the start: the whole clip again
        }
        outs[variant] = render(mixer, 9000, {64, 61, 7});
    }
    CHECK_MSG(sameBits(outs[0], outs[1]), "points that make no loop are the whole clip, as if none had ever been set");
}

void testAPausedOneShotThatIsSoughtToItsEndIsOverAndNotPaused() {
    // The mutant T39: IsPaused of a voice that finished read its pause, which a paused one-shot sought to its end still has. (T38, a Pause
    // of a finished voice, changes nothing anyone can read: it stays out of the table of findings as an equivalent.)
    const AudioClip clip = sawClip(1000);
    AudioMixer mixer(48000, 2);
    const AudioMixer::VoiceId voice = mixer.Add(clip, false, 1.0f, 1.0f);
    render(mixer, 100, {64});
    mixer.Pause(voice);
    CHECK(mixer.IsPaused(voice));
    CHECK(mixer.SeekSeconds(voice, 10.0));
    CHECK(!mixer.IsPlaying(voice));
    CHECK_MSG(!mixer.IsPaused(voice), "a voice that is over is not paused, whatever it was when it ended");
}

void testTheEnginesFadeKeepsItsShapeAndAnEngineWithNoDeviceHasNoPosition() {
    // The mutants E06 (FadeVoice was always linear whatever shape it was given) and E07, E08 (an engine with no output said a voice was at 0
    // seconds of a clip of 0 seconds, where every other answer for a voice that is not there is -1).
    {
        AudioEngine engine(headlessOptions());
        engine.AddClip("generated:level", levelClip(16384, 96000));
        AudioPlayParams params;
        params.volume = 0.2f;
        const AudioEngine::VoiceId voice = engine.Play("generated:level", params);
        engine.PumpHeadless(100);
        engine.FadeVoice(voice, 1.0f, 1.0f, FadeShape::EqualPower);
        std::vector<float> out(2 * 12001);
        engine.PumpHeadless(12001, out.data());
        // A quarter of the way in, the square root is a half and a straight line a quarter: 0.2 + 0.8 * 0.5 against 0.2 + 0.8 * 0.25.
        CHECK(closeTo(leftAt(out, 12000), 0.6f * levelOf(16384) * kCentre, 2e-5f));
    }
    {
        AudioEngine none;
        if (none.IsAvailable()) {
            ::test::notChecked("this machine opened a real audio device, so the answers of an engine with none could not be seen");
        } else {
            CHECK_EQ(none.VoicePositionSeconds(1), -1.0);
            CHECK_EQ(none.VoiceDurationSeconds(1), -1.0);
        }
    }
}

// ---- The ledger: what a reset gives back, what it is handed, and what it does not repeat ------------------------------

void testAResetDropsWhatWasAskedAndGivesBackOnlyTheGroupsTheLedgerSetAndAnOrphanGoesWithItsEngine() {
    // The mutants L06 (a reset kept the commands queued before it, to reach an engine that has already been told the world began again),
    // L09 (it gave back all sixteen groups, not the ones the ledger set) and L12 (a detached engine was still told to stop the voices it had
    // lost with it).
    AudioClipInfo::Clear();
    rememberClip("generated:reset", 4000);
    {
        LedgerWorld w;
        w.ledger().SetEngineAttached(true);
        w.ledger().Play("generated:reset", AudioPlayParams{});
        CHECK_EQ(w.ledger().QueuedCommandCount(), size_t{1});
        AudioLedger::Reset(w.registry);
        CHECK_MSG(w.ledger().QueuedCommandCount() == 0, "the Play that was asked and not yet done is dropped, and no group was set: nothing to give back");

        w.ledger().SetGroupVolume(AudioGroups::Music, 0.5f, 0.25f);
        w.ledger().Play("generated:reset", AudioPlayParams{});
        AudioLedger::Reset(w.registry);
        CHECK_MSG(w.ledger().QueuedCommandCount() == 0,
                  "a group the ledger set and the engine was never told of is not the engine's to be given back (the review of S11: it is the game's gain that comes back, and the engine never lost it)");
    }
    {
        // An engine that is handed to Update and never attached: what it was told is given back by a command it is handed with the next Update.
        AudioEngine engine(headlessOptions());
        LedgerWorld w;
        w.ledger();                                       // the ledger exists (an Update of a registry with none does nothing)
        AudioSystem::Update(w.registry, engine, kTick);   // turns the queue on
        w.ledger().SetGroupVolume(AudioGroups::Music, 0.5f, 0.25f);
        AudioSystem::Update(w.registry, engine, kTick);   // and the engine is told
        w.ledger().Play("generated:reset", AudioPlayParams{});
        AudioLedger::Reset(w.registry);
        const std::vector<AudioLedger::Command> commands = w.ledger().TakeCommands();
        CHECK_EQ(commands.size(), size_t{1});   // the one group the engine was told of, and no other of the sixteen
        if (commands.size() == 1) {
            CHECK(commands[0].kind == AudioLedger::Command::Kind::SetGroupVolume);
            CHECK_EQ(static_cast<unsigned>(commands[0].group), static_cast<unsigned>(AudioGroups::Music));
            CHECK(commands[0].flag);   // to give back, not to set
            w.ledger().GiveBackGroup(engine, commands[0].group);   // what the engine's half does with it
        }
        AudioLedger::Reset(w.registry);
        CHECK_MSG(w.ledger().QueuedCommandCount() == 0, "and it was given back once: the ledger no longer holds it");
    }
    for (int detach = 0; detach < 2; ++detach) {
        LedgerWorld w;
        w.ledger().SetEngineAttached(true);
        AudioLedger::EngineVoice fake;
        fake.voice = 77;
        w.ledger().EngineVoices()[5] = fake;
        AudioLedger::Reset(w.registry);
        CHECK(w.ledger().EngineVoices().empty());
        if (detach == 1) w.ledger().SetEngineAttached(false);
        const std::vector<uint32_t> orphans = w.ledger().TakeOrphans();
        if (detach == 0) {
            CHECK_MSG(orphans.size() == 1 && orphans[0] == 77u, "the control: an engine that is there is handed the voice to stop");
        } else {
            CHECK_MSG(orphans.empty(), "an engine that went takes its voices with it: nobody is told to stop them");
        }
    }
}

void testWhatTheLedgerIsHandedIsClampedAsTheMixerWouldAndAGroupThatIsNoneIsSfx() {
    // The mutants L25 (a group that is none landed in Master, which scales everything), L26 (a volume of 3 was kept), L45 (a pitch of 100
    // was kept, and the entry moved 100 times as fast as any engine voice can) and L51 (a group volume of 3 was kept, and handed on).
    AudioClipInfo::Clear();
    rememberClip("generated:clamp", 100000);
    {
        LedgerWorld w;
        AudioPlayParams params;
        params.loop = true;
        params.volume = 3.0f;
        const AudioHandle h = w.ledger().Play("generated:clamp", params);
        CHECK_EQ(w.ledger().VolumeOf(h), 1.0f);
        w.ledger().SetPitch(h, 100.0f);
        w.tick();
        CHECK_EQ(w.ledger().ElapsedFrames(h), 48000.0 * static_cast<double>(AudioMixer::kMaxPitch) * static_cast<double>(kTick));
    }
    uint64_t folds[3] = {0, 0, 0};
    const uint8_t groups[3] = {AudioGroups::Sfx, 99, AudioGroups::Music};
    for (int i = 0; i < 3; ++i) {
        LedgerWorld w;
        AudioPlayParams params;
        params.loop = true;
        params.group = groups[i];
        w.ledger().Play("generated:clamp", params);
        w.tick(3);
        folds[i] = ledgerFold(w.registry);
    }
    CHECK_MSG(folds[0] == folds[1], "a group that is none is Sfx");
    CHECK_MSG(folds[0] != folds[2], "(and the fold does see a group)");
    {
        LedgerWorld w;
        w.ledger().SetEngineAttached(true);
        w.ledger().SetGroupVolume(AudioGroups::Music, 3.0f, 0.0f);
        const std::vector<AudioLedger::Command> commands = w.ledger().TakeCommands();
        CHECK_EQ(commands.size(), size_t{1});
        CHECK(commands.size() == 1 && commands[0].value == 1.0f);
    }
}

void testACallThatRepeatsWhatIsSoAlreadyQueuesNothingForTheEngine() {
    // The mutants L34 (a stop after a stop with no time queued another), L42 (a fade to the level a sound is at queued a fade that moves
    // nothing) and L46 (a pause of a paused sound queued another): a script that says it every tick would otherwise fill the queue.
    AudioClipInfo::Clear();
    rememberClip("generated:repeat", 100000);
    LedgerWorld w;
    w.ledger().SetEngineAttached(true);
    AudioPlayParams loop;
    loop.loop = true;
    const AudioHandle h = w.ledger().Play("generated:repeat", loop);
    w.ledger().TakeCommands();
    w.ledger().SetVolume(h, 1.0f, 0.5f);   // it is at 1
    CHECK_EQ(w.ledger().QueuedCommandCount(), size_t{0});
    w.ledger().Pause(h, true);
    w.ledger().Pause(h, true);
    CHECK_EQ(w.ledger().QueuedCommandCount(), size_t{1});
    w.ledger().TakeCommands();
    w.ledger().Stop(h, 0.0f);
    w.ledger().Stop(h, 0.0f);
    CHECK_EQ(w.ledger().QueuedCommandCount(), size_t{1});
}

void testAStepOfMoreWrapsThanTheCapLeavesALoopAtItsStart() {
    // The mutants L65 (no cap: a tick of a million seconds spins for as long as the frames take) and L66 (the cap without the answer at its
    // end: the entry is left past its loop). A loop of 700 frames in a step of 4.8e10 frames is 69 million wraps and the cap is 65536.
    AudioClipInfo::Clear();
    AudioClipInfo::Remember("generated:wraps", AudioClipInfo::Info{3000, 48000, 1, 1000, 1700});
    LedgerWorld w;
    AudioPlayParams loop;
    loop.loop = true;
    const AudioHandle h = w.ledger().Play("generated:wraps", loop);
    AudioLedger::Tick(w.registry, 1.0e6f);
    CHECK_EQ(w.ledger().ElapsedFrames(h), 1000.0);
}

void testAGroupFadeAtFullVolumeIsStateTheHashSees() {
    // The mutant L69: a group volume that was asked at 1 over a time (a fade that begins and ends at full) was invisible to the hash, as if
    // no command had been given.
    LedgerWorld w;
    w.ledger();   // made, and not yet used
    const uint64_t before = StateHash::Compute(w.registry);
    w.ledger().SetGroupVolume(AudioGroups::Music, 1.0f, 5.0f);
    CHECK(StateHash::Compute(w.registry) != before);
}

// ---- The engine's half: a stop with a time is a fade, for a sound that is flat and one that is placed ------------------

// An Update and a pump, `steps` times over: what a game's frames are. The last sample of the left channel of the last pump.
float stepTheEngine(entt::registry& registry, AudioEngine& engine, int steps, size_t frames) {
    std::vector<float> out(frames * 2, 0.0f);
    for (int i = 0; i < steps; ++i) {
        AudioSystem::Update(registry, engine, kTick);
        engine.PumpHeadless(frames, out.data());
    }
    return leftAt(out, frames - 1);
}

void testAStopWithATimeFadesTheEngineVoiceFlatOrPlacedAndABentPitchDoesNotCancelIt() {
    // The mutants D09 (the engine was asked for a cut), L38 (the ledger asked for a cut), D10 (a stopping voice was not marked, so a pitch
    // change or the next frame's distance wrote its volume from under the fade) and D19 (the placed sound's distance was applied to a sound
    // that is stopping).
    AudioClipInfo::Clear();
    for (int variant = 0; variant < 3; ++variant) {   // flat, flat with its pitch bent after the stop, placed
        AudioEngine engine(headlessOptions());
        engine.AddClip("generated:tone", levelClip(16384, 5 * 48000));
        entt::registry registry;
        AudioSystem::Attach(registry, engine);
        AudioLedger& ledger = AudioLedger::For(registry);
        const AudioHandle h = variant == 2 ? ledger.PlayAt("generated:tone", glm::vec3(0.0f, 0.0f, 1.0f), AudioPlayParams{})
                                           : ledger.Play("generated:tone", AudioPlayParams{});
        const float heard = stepTheEngine(registry, engine, 1, 480);
        CHECK_MSG(heard > 0.05f, "it is heard");
        const AudioEngine::VoiceId voice = voiceOf(ledger, h);
        ledger.Stop(h, 1.0f);
        if (variant == 1) ledger.SetPitch(h, 1.25f);
        AudioSystem::Update(registry, engine, kTick);
        CHECK_MSG(engine.IsVoicePlaying(voice), "a stop with a time does not cut the voice");
        const float half = stepTheEngine(registry, engine, 10, 2400);   // 24000 frames in
        CHECK_MSG(half > 0.3f * heard && half < 0.7f * heard, "half a second into a stop of a second it is about half as loud");
        CHECK(engine.IsVoicePlaying(voice));
        stepTheEngine(registry, engine, 10, 2800);   // another 28000 frames: past the second
        CHECK_MSG(!engine.IsVoicePlaying(voice), "and it is over when the second is");
        AudioSystem::Detach(registry);
    }
}

void testAGroupVolumeOverATimeReachesTheEngineOverThatTime() {
    // The mutant D03: the engine's half handed the group's gain over with no time, so a fade of the music was the usual short ramp.
    AudioEngine engine(headlessOptions());
    engine.AddClip("generated:tone", levelClip(16384, 5 * 48000));
    entt::registry registry;
    AudioSystem::Attach(registry, engine);
    AudioLedger& ledger = AudioLedger::For(registry);
    AudioPlayParams music;
    music.group = AudioGroups::Music;
    music.loop = true;
    ledger.Play("generated:tone", music);
    const float heard = stepTheEngine(registry, engine, 1, 480);
    ledger.SetGroupVolume(AudioGroups::Music, 0.0f, 1.0f);
    const float half = stepTheEngine(registry, engine, 10, 2400);
    CHECK_MSG(half > 0.3f * heard && half < 0.7f * heard, "half a second into a fade of the music's gain to nothing it is about half as loud");
    AudioSystem::Detach(registry);
}

// ---- The script ABI ----------------------------------------------------------------------------------------------------

void testTheAudioBlockReadsAGroupThatIsNegativeAsSfxAndRefusesAPositionThatIsNotANumber() {
    // The mutants Z04 (a group of -255 wrapped to 1, Music) and Z09 (a position whose z is not finite was played from).
    AudioClipInfo::Clear();
    rememberClip("generated:abi", 1000);
    LedgerWorld w;
    w.ledger().SetEngineAttached(true);
    ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(w.registry);
    SupersonicScriptAudio& a = blocks.audio;
    CHECK(a.play(a.opaque, "generated:abi", 1.0f, 1.0f, 0, -255) != 0u);
    const std::vector<AudioLedger::Command> commands = w.ledger().TakeCommands();
    CHECK_EQ(commands.size(), size_t{1});
    CHECK(commands.size() == 1 && commands[0].params.group == AudioGroups::Sfx);
    const float inf = std::numeric_limits<float>::infinity();
    const float badY[3] = {0.0f, inf, 0.0f};
    const float badZ[3] = {0.0f, 0.0f, kNaN};
    const float badX[3] = {kNaN, 0.0f, 0.0f};
    CHECK_EQ(a.playAt(a.opaque, "generated:abi", badX, 1.0f, 1.0f, 2), 0u);
    CHECK_EQ(a.playAt(a.opaque, "generated:abi", badY, 1.0f, 1.0f, 2), 0u);
    CHECK_EQ(a.playAt(a.opaque, "generated:abi", badZ, 1.0f, 1.0f, 2), 0u);
    CHECK_EQ(w.ledger().QueuedCommandCount(), size_t{0});
}

// ===== What the statement sweep found (S11) =====
// Each case below stands for a statement that could be deleted and every test still passed (docs/planning/2026-12-12-s11-mutants/sweep-results.tsv).

void testAVoiceWhoseFadeWasMovingFadesOutFromWhereItWasHeardWhenTheCapTakesIt() {
    // The sweep: takeFrom's three lines for a voice whose fade was running. Without `setNow(currentVolume)` the way out starts from the
    // volume the fade had been LEAVING (0.2, not the 0.6 it had reached); without `fade.active = false` the fade went on moving a dying
    // voice, which then stayed where the fade was for its 128 frames and was cut at the end of them.
    const AudioClip clip = levelClip(16384, 100000);
    const AudioClip silent = levelClip(0, 100000);   // what takes its place makes no sound: only the stolen voice's way out is heard
    const float full = levelOf(16384) * kCentre;
    AudioMixer mixer(48000, 2);
    mixer.SetMaxVoices(1);
    AudioPlayParams low;   // a one-shot: it is the cap's take, where a loop is only held
    low.priority = 10;
    low.volume = 0.2f;
    AudioPlayParams high;
    high.priority = 200;
    const AudioMixer::VoiceId first = mixer.Add(clip, low);
    render(mixer, 300, {64});
    mixer.FadeTo(first, 1.0f, 0.1f, FadeShape::Linear);   // 4800 frames from 0.2 to 1
    render(mixer, 2400, {64});                            // half way: 0.6
    mixer.Add(silent, high);
    CHECK_EQ(mixer.Stats().stolen, 1u);
    const std::vector<float> out = render(mixer, 400, {64});
    CHECK_MSG(leftAt(out, 0) > 0.45f * full && leftAt(out, 0) < 0.75f * full, "it is heard to leave from where the fade had got it to, 0.6 of its level");
    CHECK_MSG(leftAt(out, 100) < 0.3f * full && leftAt(out, 100) > 0.0f, "and is on its way down, not held where the fade was");
    CHECK_MSG(silentBetween(out, 140, 400), "and gone after its 128 frames");
}

void testAFadeWithNoTimeEndsTheFadeThatWasMovingTheVoiceAndSaysSoOnce() {
    // The sweep: FadeTo's step ended with `fade.active = false` and a `return`. Without the first, a fade that was running went on moving the
    // voice after a call that set it; without the second, the step went on to make a fade of no length, which finished at the next block
    // and said FadeDone a second time.
    const AudioClip clip = levelClip(16384, 100000);
    const float full = levelOf(16384) * kCentre;
    AudioMixer mixer(48000, 2);
    AudioPlayParams loop;
    loop.loop = true;
    const AudioMixer::VoiceId voice = mixer.Add(clip, loop);
    render(mixer, 300, {64});
    mixer.FadeTo(voice, 0.2f, 1.0f, FadeShape::Linear);
    render(mixer, 2400, {64});
    mixer.FadeTo(voice, 0.8f, 0.0f, FadeShape::Linear);
    const std::vector<float> out = render(mixer, 1000, {64});
    CHECK_MSG(closeTo(leftAt(out, 10), 0.8f * full, 2e-3f), "a step is where it says, whatever fade was moving the voice");
    CHECK_MSG(closeTo(leftAt(out, 900), 0.8f * full, 2e-3f), "and stays there");
    CHECK_EQ(countKind(takeEvents(mixer), AudioEventKind::FadeDone), 1u);
}

void testAFreeSlotGoesToAHeldLoopAtTheCallThatFreedItNotAtTheNextBlock() {
    // The sweep: the `rebalance()` that ends each call which can free the cap's one slot (a step fade, a fade with a time, a stop with no time, a
    // stop with a time, a group's gain, a seek that finishes a one-shot). A held loop promoted only when the next block ends is a block of
    // silence the sound had a right to; Stats() sees the difference at once. The held one is the LOWER priority, which is not the case when
    // the two are equal (a newcomer takes the slot on a tie, and it is the older that is held).
    const AudioClip clip = levelClip(16384, 100000);
    enum Action { StepFade, TimedFade, StopNow, StopTimed, GroupGain, Count };
    const char* const names[Count] = {"a fade with no time", "a fade with a time", "a stop with no time", "a stop with a time", "a group's gain"};
    for (int action = 0; action < Count; ++action) {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(1);
        AudioPlayParams first;
        first.loop = true;
        first.priority = 10;
        first.group = action == GroupGain ? AudioGroups::Music : AudioGroups::Sfx;
        AudioPlayParams second;
        second.loop = true;
        second.priority = 5;
        const AudioMixer::VoiceId a = mixer.Add(clip, first);
        mixer.Add(clip, second);
        CHECK_EQ(mixer.Stats().virtualised, 1u);
        CHECK_MSG(mixer.Stats().virtualVoices == 1u, std::string(names[action]) + ": the lower priority is the held one");
        size_t expected = 1;   // the one that is silent now is virtual, and the held one has its slot
        switch (action) {
        case StepFade: mixer.FadeTo(a, 0.0f, 0.0f, FadeShape::Linear); break;
        case TimedFade: mixer.FadeTo(a, 0.0f, 1.0f, FadeShape::Linear); break;
        case StopNow: mixer.StopWithFade(a, 0.0f); expected = 0; break;   // a finished voice is none
        case StopTimed: mixer.StopWithFade(a, 1.0f); break;
        case GroupGain: mixer.SetGroupGain(AudioGroups::Music, 0.0f, 0.5f); break;
        default: break;
        }
        CHECK_MSG(mixer.Stats().virtualVoices == expected, std::string(names[action]) + ": the held loop has the slot as the call returns, not at the next block");
        if (action == StepFade) {
            const std::vector<float> out = render(mixer, 64, {64});
            CHECK_MSG(std::fabs(leftAt(out, 63)) > 0.0f, "and is heard in the first block");
        }
    }
    {
        AudioMixer mixer(48000, 2);
        mixer.SetMaxVoices(1);
        AudioPlayParams oneShot;
        oneShot.priority = 10;
        AudioPlayParams loop;
        loop.loop = true;
        loop.priority = 5;
        const AudioMixer::VoiceId first = mixer.Add(clip, oneShot);
        mixer.Add(clip, loop);
        CHECK_EQ(mixer.Stats().virtualVoices, 1u);
        CHECK(mixer.SeekSeconds(first, 100.0));
        CHECK_EQ(mixer.PositionOf(first), 100000.0);   // the end of its clip, and no further
        CHECK_MSG(mixer.Stats().virtualVoices == 0u, "a one-shot that was sought to its end gave its slot at the call");
    }
}

void testAFadeThatStopsAVoiceEndsItsBlockAtTheFrameItEndsAndAGroupGainThatIsNotANumberIsNone() {
    // The sweep: the `break` after finishVoice where a fade that stops the voice has run (without it the cursor of a voice that is over went on to the end of
    // the block, and a loop went on wrapping and saying Looped after Finished) and the NaN guard of SetGroupGain (a gain of NaN was a ramp to NaN).
    const AudioClip clip = sawClip(20000);
    {
        AudioMixer mixer(48000, 2);
        AudioPlayParams loop;
        loop.loop = true;
        const AudioMixer::VoiceId voice = mixer.Add(clip, loop);
        render(mixer, 100, {64});
        mixer.StopWithFade(voice, 0.001f);   // 48 frames
        render(mixer, 20000, {20000});       // one block, a good deal longer than the clip
        CHECK_MSG(!mixer.IsPlaying(voice), "it is over");
        const std::vector<AudioEvent> events = takeEvents(mixer);
        CHECK_EQ(countKind(events, AudioEventKind::Finished), 1u);
        CHECK_MSG(countKind(events, AudioEventKind::Looped) == 0u, "and it did not go on to wrap after it was over");
        CHECK_MSG(mixer.PositionOf(voice) < 400.0, "nor did its cursor go on to the end of the block");
    }
    {
        const AudioClip level = levelClip(16384, 100000);
        AudioMixer mixer(48000, 2);
        AudioPlayParams loop;
        loop.loop = true;
        mixer.Add(level, loop);
        render(mixer, 300, {64});
        mixer.SetGroupGain(AudioGroups::Sfx, std::numeric_limits<float>::quiet_NaN(), 0.1f);
        const std::vector<float> out = render(mixer, 1000, {64});
        CHECK_MSG(closeTo(leftAt(out, 999), levelOf(16384) * kCentre, 1e-6f), "a gain that is not a number changes nothing");
    }
}

void testAOneShotThatIsOverBeforeItBeginsHasAnIdOfItsOwn() {
    // The sweep: `voice.id = m_nextId++` in the branch of a one-shot that starts at its clip's end. Without it the voice was added with the
    // invalid id, the caller was handed it, and every such voice was the same one.
    const AudioClip clip = sawClip(1000);
    AudioMixer mixer(48000, 2);
    AudioPlayParams over;
    over.startOffsetSeconds = 100.0f;
    const AudioMixer::VoiceId a = mixer.Add(clip, over);
    const AudioMixer::VoiceId b = mixer.Add(clip, over);
    CHECK_MSG(a != AudioMixer::kInvalidVoice && b != AudioMixer::kInvalidVoice, "a voice that is over is still a voice the caller was given");
    CHECK_MSG(a != b, "and each is its own");
    AudioPlayParams loop;
    loop.loop = true;
    const AudioMixer::VoiceId c = mixer.Add(clip, loop);
    CHECK_MSG(c != a && c != b && c != AudioMixer::kInvalidVoice, "and the next voice does not repeat one of them");
    CHECK(mixer.IsPlaying(c));
}

void testAnEntryPlayedAtAPlaceIsNotTheSameStateAsOneThatWasNot() {
    // The sweep: `entry.positional = positional` in the ledger's add. The entry's own copy of the flag is read only by the fold, and a
    // one-shot played at the origin is the same as a plain one in every other field.
    rememberClip("generated:placed", 3000);
    uint64_t folds[2] = {0, 0};
    for (int placed = 0; placed < 2; ++placed) {
        LedgerWorld w;
        if (placed) w.ledger().PlayAt("generated:placed", glm::vec3(0.0f), AudioPlayParams{});
        else w.ledger().Play("generated:placed", AudioPlayParams{});
        folds[placed] = ledgerFold(w.registry);
    }
    CHECK_MSG(folds[0] != folds[1], "a sound that has a place is not the same state as one that has none");
}

void testADetachedEngineLeavesNothingQueuedAndNoVoicesOnTheLedgersBooks() {
    // The sweep: `m_commands.clear()` and `m_engineVoices.clear()` in SetEngineAttached(false). The voices went with the engine and so did
    // what had been asked of it: a new engine that came would otherwise be handed a Play for a sound the world has long since forgotten.
    rememberClip("generated:detach", 4000);
    LedgerWorld w;
    w.ledger().SetEngineAttached(true);
    w.ledger().Play("generated:detach", AudioPlayParams{});
    AudioLedger::EngineVoice fake;
    fake.voice = 9;
    w.ledger().EngineVoices()[3] = fake;
    CHECK_EQ(w.ledger().QueuedCommandCount(), size_t{1});
    w.ledger().SetEngineAttached(false);
    CHECK_MSG(w.ledger().QueuedCommandCount() == 0, "what was asked of an engine that is gone is dropped");
    CHECK_MSG(w.ledger().EngineVoices().empty(), "and so are the voices it was sounding");
    w.ledger().SetEngineAttached(true);
    CHECK_MSG(w.ledger().TakeCommands().empty(), "a new engine is handed nothing of the old one's");
}

void testAPlayTheFullLedgerRefusedQueuesNothing() {
    // The sweep: the `if (handle == 0) return 0` of Play and of PlayAt. A refused Play returns 0 and has asked the engine for nothing: without
    // the line it queued a Play for the handle 0, which the engine would sound and nobody could stop.
    AudioClipInfo::Clear();
    rememberClip("generated:fullqueue", 1000000000);
    LedgerWorld w;
    AudioLedger& ledger = w.ledger();
    ledger.SetEngineAttached(true);
    AudioPlayParams loop;
    loop.loop = true;
    for (uint32_t i = 1; i <= AudioLedger::kMaxEntries; ++i) ledger.Play("generated:fullqueue", loop);
    CHECK_EQ(ledger.QueuedCommandCount(), AudioLedger::kMaxEntries);
    CHECK_EQ(ledger.Play("generated:fullqueue", loop), 0u);
    CHECK_EQ(ledger.PlayAt("generated:fullqueue", glm::vec3(0.0f), AudioPlayParams{}), 0u);
    CHECK_MSG(ledger.QueuedCommandCount() == AudioLedger::kMaxEntries, "neither asked the engine for anything");
}

void testTheLedgersFoldSeesEveryFieldOfAnEntryAndTheCounterBesideThem() {
    // The sweep: every `one.X(e.field)` of FoldInto that no other test moved on its own (the handle, the clip's length and rate, the loop points,
    // the start delay, a fade's flag, its start and its place, a stop's flag and its place, whether the sound has a place and where, and
    // whether it finished) and the `out.U64(m_next)` that begins it. An entry is changed one field at a time, which the public calls cannot
    // do for most of them, and the hash must move each time and come back when the field does.
    rememberClip("generated:fold", 100000);
    {
        LedgerWorld w;
        AudioPlayParams params;
        params.loop = true;
        params.volume = 0.5f;
        w.ledger().Play("generated:fold", params);
        CHECK_EQ(w.ledger().Entries().size(), size_t{1});
        AudioLedger::Entry& e = w.ledger().Entries()[0];
        const uint64_t base = ledgerFold(w.registry);
        int moved = 0;
        const auto sees = [&](const char* field, const std::function<void(AudioLedger::Entry&)>& change) {
            const AudioLedger::Entry saved = e;
            change(e);
            const bool differs = ledgerFold(w.registry) != base;
            e = saved;
            CHECK_MSG(differs, std::string("the hash does not see the entry's ") + field);
            CHECK_MSG(ledgerFold(w.registry) == base, std::string("and puts it back when the entry's ") + field + " is put back");
            moved += differs ? 1 : 0;
        };
        sees("handle", [](AudioLedger::Entry& x) { x.handle += 1; });
        sees("frames", [](AudioLedger::Entry& x) { x.frames += 1; });
        sees("sampleRate", [](AudioLedger::Entry& x) { x.sampleRate += 1; });
        sees("loop", [](AudioLedger::Entry& x) { x.loop = !x.loop; });
        sees("loopStart", [](AudioLedger::Entry& x) { x.loopStart += 1.0; });
        sees("loopEnd", [](AudioLedger::Entry& x) { x.loopEnd += 1.0; });
        sees("pitch", [](AudioLedger::Entry& x) { x.pitch += 0.25f; });
        sees("paused", [](AudioLedger::Entry& x) { x.paused = !x.paused; });
        sees("elapsed", [](AudioLedger::Entry& x) { x.elapsed += 1.0; });
        sees("delayLeft", [](AudioLedger::Entry& x) { x.delayLeft += 1.0; });
        sees("volume", [](AudioLedger::Entry& x) { x.volume += 0.25f; });
        sees("fadeActive", [](AudioLedger::Entry& x) { x.fadeActive = !x.fadeActive; });
        sees("fadeFrom", [](AudioLedger::Entry& x) { x.fadeFrom += 0.25f; });
        sees("fadeTo", [](AudioLedger::Entry& x) { x.fadeTo += 0.25f; });
        sees("fadeLength", [](AudioLedger::Entry& x) { x.fadeLength += 1.0; });
        sees("fadePos", [](AudioLedger::Entry& x) { x.fadePos += 1.0; });
        sees("stopping", [](AudioLedger::Entry& x) { x.stopping = !x.stopping; });
        sees("stopLength", [](AudioLedger::Entry& x) { x.stopLength += 1.0; });
        sees("stopPos", [](AudioLedger::Entry& x) { x.stopPos += 1.0; });
        sees("stopNow", [](AudioLedger::Entry& x) { x.stopNow = !x.stopNow; });
        sees("group", [](AudioLedger::Entry& x) { x.group = AudioGroups::Music; });
        sees("positional", [](AudioLedger::Entry& x) { x.positional = !x.positional; });
        sees("position.x", [](AudioLedger::Entry& x) { x.position.x += 1.0f; });
        sees("position.y", [](AudioLedger::Entry& x) { x.position.y += 1.0f; });
        sees("position.z", [](AudioLedger::Entry& x) { x.position.z += 1.0f; });
        sees("finished", [](AudioLedger::Entry& x) { x.finished = !x.finished; });
        CHECK_EQ(moved, 26);   // every field of the entry that FoldInto is written for
    }
    {
        // The counter, on its own: a ledger that has minted a handle and has none left is not a ledger that has never been used.
        LedgerWorld used;
        const AudioHandle h = used.ledger().Play("generated:fold", AudioPlayParams{});
        used.ledger().Stop(h, 0.0f);
        used.tick(2);
        CHECK_EQ(used.ledger().EntryCount(), size_t{0});
        LedgerWorld fresh;
        fresh.ledger();
        CHECK_MSG(ledgerFold(used.registry) != ledgerFold(fresh.registry), "a counter that has moved is state, with no entry left to say so");
    }
}

// The ledger's fold of one fixed script of asks, at ten places along it, held to the numbers written below. THIS IS A PIN (S11 review, finding 10):
// until it, nothing held the VALUE of a ledger hash anywhere (the replay checkpoints, kCanonical and the corpus all run with no ledger, which is the
// point of the guard), so a change that moved what the fold hashes, or the order it hashes in, or the arithmetic of a tick, went unseen by every
// gate. The script touches every command, a delay, an offset, a fade in, a pitch, a loop with points, a positional sound, a pause, a seek, a
// stop with a fade, a group's fade, a sound that ends and is retired; every length is told, so no file and no decoder is read. The tick is 1/64
// of a second, which is exact. A number that moves is a change to what a replay of a ledger-playing game hashes: re-pin it in the commit that
// MEANS to, with the old and the new in UPGRADING.md, and read it on a second CPU and on MSVC (the owner's machines) before it is believed there.
void testTheLedgersFoldOfAFixedScriptIsPinnedAtTenPlaces() {
    rememberClip("generated:gold-long", 100000);
    rememberClip("generated:gold-short", 3000, 44100);
    AudioClipInfo::Remember("generated:gold-loop", AudioClipInfo::Info{10000, 48000, 1, 2000, 8000});
    LedgerWorld w;
    AudioLedger& l = w.ledger();
    std::vector<uint64_t> at;
    std::vector<uint64_t> whole;   // StateHash::Compute of the same world, at the places that matter most: the term the ledger adds to the whole hash
    const auto mark = [&] {
        at.push_back(ledgerFold(w.registry));
        whole.push_back(StateHash::Compute(w.registry));
    };

    mark();   // 0: a ledger nobody has asked anything of
    AudioPlayParams a;
    a.volume = 0.8f;
    a.pitch = 1.25f;
    a.startDelaySeconds = 0.1f;
    a.startOffsetSeconds = 0.5f;
    a.fadeInSeconds = 0.25f;
    a.group = AudioGroups::Music;
    const AudioHandle h1 = l.Play("generated:gold-long", a);
    AudioPlayParams b;
    b.loop = true;
    b.volume = 0.6f;
    const AudioHandle h2 = l.Play("generated:gold-loop", b);
    const AudioHandle h3 = l.PlayAt("generated:gold-short", glm::vec3(1.5f, -2.0f, 3.25f), AudioPlayParams{});
    mark();   // 1: three sounds asked for, no tick yet
    w.tick(10);
    mark();   // 2: the delay running out, the loop wrapping towards its end point
    l.SetVolume(h1, 0.3f, 0.5f);
    l.SetPitch(h2, 1.5f);
    l.SetGroupVolume(AudioGroups::Music, 0.4f, 1.0f);
    w.tick(20);
    mark();   // 3: a fade, a pitch and a group's fade under way
    l.Pause(h2, true);
    l.Seek(h1, 0.75f);
    w.tick(15);
    mark();   // 4: one paused, one moved
    l.Pause(h2, false);
    l.Stop(h1, 0.5f);
    w.tick(40);
    mark();   // 5: a stop's fade ran out
    w.tick(60);
    mark();   // 6: the positional sound has ended and been retired
    l.Stop(h2, 0.0f);
    w.tick(1);
    mark();   // 7: a stop with no fade, finished in this tick
    w.tick(1);
    mark();   // 8: and retired in the next: only the counter and the groups are left
    l.SetGroupVolume(AudioGroups::Music, 1.0f, 0.0f);
    w.tick(80);
    mark();   // 9: the group is back at its default and the ledger is as a used one that holds nothing
    (void)h3;

    static const uint64_t kPinned[10] = {
        0xae9ac3772f8ab9bfull, 0x20d11acb4ed1746aull, 0xd91a7b3f67472e22ull, 0xd9e685b67bf60981ull, 0xa27980bdf42afc53ull,
        0x9993cab774e6f327ull, 0x48e7577d2f5400ceull, 0xd936121dc39e3d47ull, 0xc4cc71749088ac01ull, 0x241ee87ec16f85daull};
    CHECK_EQ(at.size(), size_t{10});
    for (size_t k = 0; k < at.size(); ++k) {
        char note[80];
        std::snprintf(note, sizeof(note), "place %zu of the script folds to 0x%016llx", k, static_cast<unsigned long long>(at[k]));
        CHECK_MSG(at[k] == kPinned[k], note);
    }
    // The pin is over something: no two neighbouring places fold alike (a script that did nothing would pin ten equal numbers).
    for (size_t k = 1; k < at.size(); ++k) CHECK_MSG(at[k] != at[k - 1], "neighbouring places of the script fold to different numbers");

    // And the whole hash, which is what a replay checkpoint holds: the ledger's term is guarded (place 0 is a ledger nobody used, which hashes as a registry
    // with none), seeded with its own domain and mixed in after the random service's. Review finding 10 and the closing sweep's row for the domain: no
    // pinned scene plays through the ledger, so nothing else held this number. A registry with nothing in it but the ledger, so that the pin moves only
    // when the hash's own terms do (UPGRADING says so when one does).
    CHECK_EQ(whole.size(), size_t{10});
    entt::registry bare;
    CHECK_MSG(whole[0] == StateHash::Compute(bare), "a ledger nobody has asked anything of is not in the hash");
    struct WholePin {
        size_t place;
        uint64_t value;
    };
    static const WholePin kWholePinned[4] = {{1, 0xf63ee1275b36dd25ull}, {3, 0x4f2c4ec9a876e10full}, {8, 0x96b953a9b03a23f7ull}, {9, 0x36c9e9780bdb12a1ull}};
    for (const WholePin& pin : kWholePinned) {
        char note[96];
        std::snprintf(note, sizeof(note), "place %zu of the script hashes to 0x%016llx as a whole", pin.place, static_cast<unsigned long long>(whole[pin.place]));
        CHECK_MSG(whole[pin.place] == pin.value, note);
    }
}

void testAnEntryAStopFinishesIsNotMovedInTheTickItIsFinishedIn() {
    // The sweep: the two `continue`s of Advance that end an entry's tick as it is finished (a stop with no fade; a stop whose fade has run out).
    // Without them the cursor of a sound that is over went on moving for one more tick, and the hash had it.
    rememberClip("generated:stopped", 1000000);
    for (int fade = 0; fade < 2; ++fade) {
        LedgerWorld w;
        AudioPlayParams loop;
        loop.loop = true;
        const AudioHandle h = w.ledger().Play("generated:stopped", loop);
        w.tick(3);
        const double before = w.ledger().ElapsedFrames(h);
        CHECK(before > 0.0);
        w.ledger().Stop(h, fade ? 0.001f : 0.0f);
        w.tick();
        CHECK_MSG(w.ledger().WasFinished(h), fade ? "a stop whose fade is shorter than a tick ends in that tick" : "a stop with no fade ends in the next tick");
        CHECK_MSG(w.ledger().ElapsedFrames(h) == before, "and the cursor stands where it was the tick before");
    }
}

void testAFadeThatHasRunIsNotActiveAndIsNotFedTimeAfterIt() {
    // The sweep: `e.fadeActive = false` where a fade arrives. Without it the fade went on being fed every tick's time, its place growing for as
    // long as the sound lived, and the hash saw each tick of it.
    rememberClip("generated:faded", 1000000);
    LedgerWorld w;
    AudioPlayParams loop;
    loop.loop = true;
    const AudioHandle h = w.ledger().Play("generated:faded", loop);
    w.ledger().SetVolume(h, 0.5f, 0.05f);
    w.tick(10);
    CHECK_EQ(w.ledger().VolumeOf(h), 0.5f);
    const AudioLedger::Entry arrived = w.ledger().Entries()[0];
    CHECK_MSG(!arrived.fadeActive, "a fade that has arrived is over");
    w.tick(5);
    CHECK_MSG(w.ledger().Entries()[0].fadePos == arrived.fadePos, "and is given no more time");
}

void testTheEngineHalfKeepsEachSettingOfAVoiceWhenAnotherIsChanged() {
    // The sweep: the `break`s of driveLedger's switch (a SetVolume fell into SetPitch and set the pitch to the volume; a SetPitch fell into Pause
    // with its flag at false and resumed the voice; a Stop with a fade fell into SetVolume and wrote its volume as nothing) and the lines that
    // record what a voice was started with (`made.pitch`, `made.pan`), which every later change to ONE of a voice's settings hands back whole.
    AudioClipInfo::Clear();
    const AudioClip clip = levelClip(16384, 20 * 48000);
    {
        AudioEngine engine(headlessOptions());
        engine.AddClip("generated:tone", clip);
        entt::registry registry;
        AudioSystem::Attach(registry, engine);
        AudioLedger& ledger = AudioLedger::For(registry);
        AudioPlayParams params;
        params.pitch = 1.5f;
        params.pan = 0.5f;
        const AudioHandle h = ledger.Play("generated:tone", params);
        ledger.SetVolume(h, 0.8f, 0.0f);   // a volume, and nothing else of the voice
        AudioSystem::Update(registry, engine, kTick);
        const AudioEngine::VoiceId voice = voiceOf(ledger, h);
        CHECK(voice != AudioEngine::kInvalidVoice);
        std::vector<float> out(4800 * 2, 0.0f);
        engine.PumpHeadless(4800, out.data());
        CHECK_MSG(closeTo(static_cast<float>(engine.VoicePositionSeconds(voice)), 0.15f, 0.005f), "a volume does not change the pitch it plays at: 0.1 s at 1.5 is 0.15 s into the clip");
        CHECK_MSG(out[4000 * 2 + 1] > leftAt(out, 4000) * 1.05f, "nor the side it is heard on");
        CHECK_EQ(ledger.EngineVoices()[h].pitch, 1.5f);
        CHECK_EQ(ledger.EngineVoices()[h].volume, 0.8f);
    }
    {
        AudioEngine engine(headlessOptions());
        engine.AddClip("generated:tone", clip);
        entt::registry registry;
        AudioSystem::Attach(registry, engine);
        AudioLedger& ledger = AudioLedger::For(registry);
        const AudioHandle h = ledger.Play("generated:tone", AudioPlayParams{});
        ledger.Pause(h, true);
        ledger.SetPitch(h, 1.2f);
        AudioSystem::Update(registry, engine, kTick);
        CHECK_MSG(engine.IsVoicePaused(voiceOf(ledger, h)), "a pitch given to a paused sound does not resume it");
        CHECK_EQ(ledger.EngineVoices()[h].pitch, 1.2f);
    }
    {
        AudioEngine engine(headlessOptions());
        engine.AddClip("generated:tone", clip);
        entt::registry registry;
        AudioSystem::Attach(registry, engine);
        AudioLedger& ledger = AudioLedger::For(registry);
        AudioPlayParams params;
        params.volume = 0.8f;
        const AudioHandle h = ledger.Play("generated:tone", params);
        ledger.Stop(h, 1.0f);
        AudioSystem::Update(registry, engine, kTick);
        CHECK_MSG(ledger.EngineVoices()[h].stopping, "it is on its way out");
        CHECK_EQ(ledger.EngineVoices()[h].volume, 0.8f);   // and a stop did not say it was at nothing
    }
    {
        // A sound placed in the world is told its pitch every frame by the frame's own call, from what it was started with.
        AudioEngine engine(headlessOptions());
        engine.AddClip("generated:tone", clip);
        entt::registry registry;
        AudioSystem::Attach(registry, engine);
        AudioLedger& ledger = AudioLedger::For(registry);
        AudioPlayParams params;
        params.pitch = 1.5f;
        const AudioHandle h = ledger.PlayAt("generated:tone", glm::vec3(0.0f, 0.0f, 1.0f), params);
        AudioSystem::Update(registry, engine, kTick);
        const AudioEngine::VoiceId voice = voiceOf(ledger, h);
        CHECK(voice != AudioEngine::kInvalidVoice);
        engine.PumpHeadless(4800);
        CHECK_MSG(closeTo(static_cast<float>(engine.VoicePositionSeconds(voice)), 0.15f, 0.005f), "a placed sound keeps the pitch it was played at");
    }
}

void testTheLedgerQueuesForAnEngineOnceOneIsAttachedOrHandedToUpdate() {
    // The sweep: `ledger->SetEngineAttached(true)` of driveLedger (an Update was handed an engine nobody attached) and the same line of Attach (an
    // engine attached to a registry whose ledger was made first). Until it is on, what a tick asks of audio is kept for nobody.
    AudioClipInfo::Clear();
    rememberClip("generated:queued", 4000);
    {
        AudioEngine engine(headlessOptions());
        entt::registry registry;
        AudioLedger& ledger = AudioLedger::For(registry);
        CHECK_MSG(!ledger.QueuesForEngine(), "no engine, nobody to queue for");
        AudioSystem::Attach(registry, engine);
        CHECK_MSG(ledger.QueuesForEngine(), "an engine attached to a registry that already had a ledger");
        ledger.Play("generated:queued", AudioPlayParams{});
        CHECK_EQ(ledger.QueuedCommandCount(), size_t{1});
    }
    {
        AudioEngine engine(headlessOptions());
        entt::registry registry;
        AudioLedger& ledger = AudioLedger::For(registry);
        CHECK(!ledger.QueuesForEngine());
        AudioSystem::Update(registry, engine, kTick);
        CHECK_MSG(ledger.QueuesForEngine(), "an Update that was handed an engine nobody attached");
    }
}

void testAnEngineWithNoDeviceTakesTheGroupAndLoopCallsAndAnImpossibleGroupIsNone() {
    // The sweep: the `if (!m_available) return;` of SetVoiceLoop and the one that heads applyGroupPause (an engine with no device has no mixer, and
    // the calls went to a null one), and the group guards of SetGroupPaused and SetGroupPausesWithSimulation (a group that is none was a write
    // past the end of a table: only a sanitizer sees it, and this case is what hands it one).
    AudioEngine none;
    if (none.IsAvailable()) {
        ::test::notChecked("this machine opened a real audio device, so the calls of an engine with none could not be made");
    } else {
        none.SetVoiceLoop(1, true);
        none.SetGroupPaused(AudioGroups::Sfx, true, 0.0f);
        none.SetSimulationPaused(true);
        none.SetGroupPausesWithSimulation(AudioGroups::Sfx, true);
        CHECK_MSG(!none.IsGroupPaused(AudioGroups::Sfx), "with no mixer nothing is paused");
    }
    AudioEngine headless(headlessOptions());
    headless.SetGroupPaused(200, true, 0.0f);
    headless.SetGroupPausesWithSimulation(200, true);
    CHECK_MSG(!headless.GroupPausesWithSimulation(200), "a group that is none follows nothing");
    CHECK_MSG(!headless.IsGroupPaused(200), "and is not paused");
}

void testAPlacedSoundIsHeardAtTheLevelTheFrameGivesItAndAStopWithNoFadeForgetsTheVoice() {
    // The sweep: the `fadeInSeconds = 0` of a placed sound's Play (its fade-in was asked of the engine, which went on fading it in because the
    // frame's own volume agreed with the fade's target) and the `if (voice.positional || voice.stopping) break;` of SetVolume (a placed sound
    // given a volume over a time was faded by the engine where the frame sets it). The third block is the control for `voices.erase(found)` of a
    // stop with no fade, which is EQUIVALENT: the frame's own loop that ends the call forgets a voice the engine no longer plays.
    AudioClipInfo::Clear();
    const AudioClip clip = levelClip(16384, 20 * 48000);
    std::vector<float> outs[2];
    for (int fadeIn = 0; fadeIn < 2; ++fadeIn) {
        AudioEngine engine(headlessOptions());
        engine.AddClip("generated:tone", clip);
        entt::registry registry;
        AudioSystem::Attach(registry, engine);
        AudioLedger& ledger = AudioLedger::For(registry);
        AudioPlayParams params;
        params.fadeInSeconds = fadeIn ? 0.5f : 0.0f;
        ledger.PlayAt("generated:tone", glm::vec3(0.0f, 0.0f, 1.0f), params);
        AudioSystem::Update(registry, engine, kTick);
        outs[fadeIn].assign(960 * 2, 0.0f);
        engine.PumpHeadless(960, outs[fadeIn].data());
    }
    CHECK_MSG(std::fabs(leftAt(outs[0], 900)) > 0.05f, "the control: a placed sound is heard");
    CHECK_MSG(sameBits(outs[0], outs[1]), "a placed sound is heard at the level of the frame's distance from its first frame, whatever fade-in it was asked for");
    {
        AudioEngine engine(headlessOptions());
        engine.AddClip("generated:tone", clip);
        entt::registry registry;
        AudioSystem::Attach(registry, engine);
        AudioLedger& ledger = AudioLedger::For(registry);
        const AudioHandle h = ledger.PlayAt("generated:tone", glm::vec3(0.0f), AudioPlayParams{});   // at the listener: a distance of nothing
        AudioSystem::Update(registry, engine, kTick);
        engine.PumpHeadless(960);
        ledger.SetVolume(h, 0.0f, 1.0f);
        AudioSystem::Update(registry, engine, kTick);
        std::vector<float> out(960 * 2, 0.0f);
        engine.PumpHeadless(960, out.data());
        CHECK_MSG(leftAt(out, 959) == 0.0f, "a placed sound's volume is what the listener hears from the next frame, not a fade the engine runs");
    }
    {
        AudioEngine engine(headlessOptions());
        engine.AddClip("generated:tone", clip);
        entt::registry registry;
        AudioSystem::Attach(registry, engine);
        AudioLedger& ledger = AudioLedger::For(registry);
        const AudioHandle h = ledger.Play("generated:tone", AudioPlayParams{});
        AudioSystem::Update(registry, engine, kTick);
        CHECK_EQ(ledger.EngineVoices().count(h), size_t{1});
        ledger.Stop(h, 0.0f);
        AudioSystem::Update(registry, engine, kTick);
        CHECK_MSG(ledger.EngineVoices().count(h) == 0, "a voice that was stopped with no fade is no longer one the ledger holds");
    }
}

void testWarmingAClipLearnsItsLengthNowAndKeepsIt() {
    // The sweep: `AudioClipInfo::Get(path, info)` of Warm. It cannot change an answer, only when the cost of the decode is paid, and the one
    // thing that shows it was paid is that the answer is still there when the file is not.
    AudioClipInfo::Clear();
    namespace fs = std::filesystem;
    const std::string path = (scratchDir() / "warmed.wav").string();
    CHECK(writeWavFile(path, levelClip(1000, 3000)));
    AudioClipInfo::Info before;
    AudioLedger::Warm(path);
    std::error_code ignored;
    fs::remove(path, ignored);
    CHECK_MSG(AudioClipInfo::Get(path, before), "the length of a clip that was warmed is known without the file");
    CHECK_EQ(before.frames, uint64_t{3000});
    AudioClipInfo::Clear();
}

// ---- The review of S11 (6cd87a8): what the fix pass found ------------------------------------------------------------

bool isNegativeZero(double v) { return v == 0.0 && std::signbit(v); }

void testTheLedgerNeverMakesANaNOrANegativeZeroOfItsOwn() {
    // Review findings 21 and 22. An infinity times the rate of a clip that could not be read (its rate is 0) is a NaN, and the NaN the CPU makes
    // is the CPU's own (x86 makes the negative quiet one, ARM the positive), so a hash that folds its bits is a hash that differs between machines
    // for one run. A seek to -0.0, or a negative seek of a clip with no rate (-1 * 0), left a negative zero in state where a seek to +0.0 left a
    // positive one: the same command, two states.
    AudioClipInfo::Clear();
    const float inf = std::numeric_limits<float>::infinity();
    {
        LedgerWorld w;   // a file that is not there: zero frames and a rate of 0
        const AudioHandle h = w.ledger().Play("generated:not-a-sound.txt", AudioPlayParams{});
        CHECK(h != 0u);
        for (const float seconds : {inf, -inf, -1.0f, -0.0f, 0.0f, 2.0f}) {
            w.ledger().Seek(h, seconds);
            const double at = w.ledger().ElapsedFrames(h);
            CHECK_MSG(!std::isnan(at), "a seek of a clip with no length is not a number");
            CHECK_MSG(at == 0.0 && !isNegativeZero(at), "a clip with no length is at its start, as +0");
        }
    }
    {
        LedgerWorld w;
        AudioPlayParams params;
        params.startOffsetSeconds = inf;
        const AudioHandle h = w.ledger().Play("generated:not-a-sound.txt", params);
        CHECK_MSG(!std::isnan(w.ledger().ElapsedFrames(h)), "an offset of an infinity into a clip with no length is not a number");
        CHECK_EQ(w.ledger().ElapsedFrames(h), 0.0);
    }
    rememberClip("generated:zero", 48000);
    {
        // The same command is the same state: a seek to -0.0 is a seek to 0, in the hash too.
        uint64_t fold[2] = {0, 0};
        for (int i = 0; i < 2; ++i) {
            LedgerWorld w;
            AudioPlayParams params;
            params.loop = true;
            const AudioHandle h = w.ledger().Play("generated:zero", params);
            w.tick(3);
            w.ledger().Seek(h, i == 0 ? 0.0f : -0.0f);
            const double at = w.ledger().ElapsedFrames(h);
            CHECK_MSG(at == 0.0 && !isNegativeZero(at), "a seek to -0.0 lands on a positive zero");
            fold[i] = ledgerFold(w.registry);
        }
        CHECK_MSG(fold[0] == fold[1], "a seek to -0.0 and a seek to 0.0 are the same state");
    }
    {
        // And a volume that is a negative zero is a volume of zero.
        uint64_t fold[2] = {0, 0};
        for (int i = 0; i < 2; ++i) {
            LedgerWorld w;
            AudioPlayParams params;
            params.loop = true;
            params.volume = i == 0 ? 0.0f : -0.0f;
            const AudioHandle h = w.ledger().Play("generated:zero", params);
            CHECK_MSG(!isNegativeZero(w.ledger().VolumeOf(h)), "a Play at a volume of -0.0 starts at +0, before anything sets it");
            w.ledger().SetVolume(h, i == 0 ? 0.0f : -0.0f, 0.0f);
            w.ledger().SetGroupVolume(AudioGroups::Music, i == 0 ? 0.0f : -0.0f, 0.0f);
            CHECK_MSG(!isNegativeZero(w.ledger().VolumeOf(h)), "a volume of -0.0 is stored as +0");
            fold[i] = ledgerFold(w.registry);
        }
        CHECK_MSG(fold[0] == fold[1], "a volume or a group volume of -0.0 is the same state as one of 0.0");
    }
    {
        // A tick that is an infinity, and a start delay that is one: the difference of the two is not a number, and the ledger is not handed one.
        LedgerWorld w;
        AudioPlayParams params;
        params.loop = true;
        params.startDelaySeconds = inf;
        const AudioHandle h = w.ledger().Play("generated:zero", params);
        AudioLedger::Tick(w.registry, inf);
        for (const AudioLedger::Entry& e : w.ledger().Entries()) {
            CHECK_MSG(!std::isnan(e.delayLeft) && !std::isnan(e.elapsed) && !std::isnan(e.fadePos) && !std::isnan(e.stopPos),
                      "an infinite tick over an infinite delay leaves no NaN in an entry");
        }
        CHECK(w.ledger().IsPlaying(h));
    }
}

void testAResetStopsTheLedgersVoicesAndGivesBackItsGroupsAtOnceNotAtTheNextFrame() {
    // Review finding 4. The editor's Stop (and a scene load or a rewind with the world not simulating) is followed by no AudioSystem::Update, because
    // the app runs one only in a frame that simulates; what a reset left for "the next Update" was left sounding. Looping music started through the
    // ledger (a group that does not follow the simulation's pause) went on playing in Edit mode, and a looping effect stayed as a frozen voice that held
    // a slot of the voice cap.
    AudioClipInfo::Clear();
    const auto checkAtOnce = [](const char* site, bool simulationPaused, const std::function<void(SoundingWorld&)>& reset) {
        SoundingWorld s;
        CHECK_MSG(s.engine.IsVoicePlaying(s.voice1) && s.engine.IsVoicePlaying(s.voice2), site);   // the control: they were sounding
        s.engine.SetSimulationPaused(simulationPaused);                                             // Edit mode: the groups that follow the simulation are paused
        reset(s);
        s.engine.PumpHeadless(300);   // and the engine is pumped with no AudioSystem::Update in between, as Edit mode does
        CHECK_MSG(!s.engine.IsVoicePlaying(s.voice1), site);
        CHECK_MSG(!s.engine.IsVoicePlaying(s.voice2), site);
        CHECK_MSG(s.engine.GetStats().voices == 0u, site);
        CHECK_MSG(s.engine.GetGroupGain(AudioGroups::Music) == 1.0f, site);   // the gain a script set is given back at once too
        CHECK_MSG(AudioLedger::For(s.registry).EngineVoices().empty(), site);
    };
    for (const bool paused : {false, true}) {
        checkAtOnce(paused ? "PlayMode::Stop, paused" : "PlayMode::Stop", paused, [](SoundingWorld& s) {
            s.registry.emplace<TransformComponent>(s.registry.create());
            PlayMode play;
            CHECK(play.Play(s.registry).ok);
            // Play reset the world once already; the sounds of the session that is being stopped are the ones a script asked for after it.
            AudioLedger& ledger = AudioLedger::For(s.registry);
            AudioPlayParams loop;
            loop.loop = true;
            const AudioHandle h = ledger.Play("generated:tone", loop);
            ledger.SetGroupVolume(AudioGroups::Music, 0.5f, 0.0f);
            AudioSystem::Update(s.registry, s.engine, kTick);
            s.voice1 = voiceOf(ledger, h);
            s.voice2 = s.voice1;
            CHECK(s.engine.IsVoicePlaying(s.voice1));
            CHECK(play.Stop(s.registry).ok);
        });
        checkAtOnce(paused ? "a scene load, paused" : "a scene load", paused, [](SoundingWorld& s) {
            s.registry.emplace<TransformComponent>(s.registry.create());
            CHECK(SceneSerializer::DeserializeFromString(s.registry, SceneSerializer::SerializeSnapshot(s.registry)).ok);
        });
        checkAtOnce(paused ? "RecordingSession::SetUp, paused" : "RecordingSession::SetUp", paused, [](SoundingWorld& s) {
            RecordingSession session;
            CHECK(session.SetUp(s.registry, RecordingSession::Paths{}, "scene"));
        });
        checkAtOnce(paused ? "a rewind, paused" : "a rewind", paused, [](SoundingWorld& s) {
            s.registry.emplace<TransformComponent>(s.registry.create());
            TimeTravelDebugger::Clear();
            TimeTravelDebugger::RecordFrame(s.registry, 0.0f);
            CHECK(TimeTravelDebugger::RestoreFrame(s.registry, 0) >= 1);
            TimeTravelDebugger::Clear();
        });
    }
}

void testAResetGivesAGroupBackToTheGainTheGameHadAndNotToOne() {
    // Review finding 6. A game's own volume setting for a group (a slider: AudioEngine::SetGroupGain) and a script's setGroupVolume are one knob,
    // and a reset gave the group back as 1, so the first scene load after a script used the knob lost the player's setting. It is the gain the
    // game had when the ledger first set the group that is given back, and only while the ledger's own value is still the one there: a slider the
    // player moved since is not undone.
    AudioClipInfo::Clear();
    {
        SoundingWorld s;   // its ledger set Music to 0.5, and the engine's Music was 1.0 before that
        s.engine.SetGroupGain(AudioGroups::Sfx, 0.4f);   // the game's setting, which the ledger then takes over
        AudioLedger& ledger = AudioLedger::For(s.registry);
        ledger.SetGroupVolume(AudioGroups::Sfx, 0.1f, 0.0f);
        AudioSystem::Update(s.registry, s.engine, kTick);
        CHECK_EQ(s.engine.GetGroupGain(AudioGroups::Sfx), 0.1f);
        AudioLedger::Reset(s.registry);
        CHECK_MSG(s.engine.GetGroupGain(AudioGroups::Sfx) == 0.4f, "the game's own 0.4 is given back, not 1");
        CHECK_MSG(s.engine.GetGroupGain(AudioGroups::Music) == 1.0f, "a group the game never set goes back to the 1 it had");
    }
    {
        SoundingWorld s;
        s.engine.SetGroupGain(AudioGroups::Sfx, 0.4f);
        AudioLedger& ledger = AudioLedger::For(s.registry);
        ledger.SetGroupVolume(AudioGroups::Sfx, 0.1f, 0.0f);
        AudioSystem::Update(s.registry, s.engine, kTick);
        s.engine.SetGroupGain(AudioGroups::Sfx, 0.7f);   // the player moves the slider while the ledger holds the group
        AudioLedger::Reset(s.registry);
        CHECK_MSG(s.engine.GetGroupGain(AudioGroups::Sfx) == 0.7f, "a setting the game made after the ledger's is not undone by a reset");
    }
    {
        SoundingWorld s;
        s.engine.SetGroupGain(AudioGroups::Sfx, 0.4f);
        AudioLedger& ledger = AudioLedger::For(s.registry);
        ledger.SetGroupVolume(AudioGroups::Sfx, 0.1f, 0.0f);   // asked, and no Update has told the engine yet
        AudioLedger::Reset(s.registry);
        AudioSystem::Update(s.registry, s.engine, kTick);
        CHECK_MSG(s.engine.GetGroupGain(AudioGroups::Sfx) == 0.4f, "a gain the engine was never told is not the engine's to be given back");
    }
    {
        // Set twice before it is given back: the first setting is the one the game had.
        SoundingWorld s;
        s.engine.SetGroupGain(AudioGroups::Sfx, 0.4f);
        AudioLedger& ledger = AudioLedger::For(s.registry);
        ledger.SetGroupVolume(AudioGroups::Sfx, 0.1f, 0.0f);
        AudioSystem::Update(s.registry, s.engine, kTick);
        ledger.SetGroupVolume(AudioGroups::Sfx, 0.9f, 0.0f);
        AudioSystem::Update(s.registry, s.engine, kTick);
        AudioLedger::Reset(s.registry);
        CHECK_MSG(s.engine.GetGroupGain(AudioGroups::Sfx) == 0.4f, "the game's 0.4, not the ledger's first 0.1");
    }
    {
        // An engine that is handed to Update and never attached to the registry is given the same back, by the queue.
        AudioEngine engine(headlessOptions());
        entt::registry registry;
        AudioLedger& ledger = AudioLedger::For(registry);
        AudioSystem::Update(registry, engine, kTick);   // an Update that is handed an engine is what turns the queue on
        engine.SetGroupGain(AudioGroups::Sfx, 0.4f);
        ledger.SetGroupVolume(AudioGroups::Sfx, 0.1f, 0.0f);
        AudioSystem::Update(registry, engine, kTick);
        CHECK_EQ(engine.GetGroupGain(AudioGroups::Sfx), 0.1f);
        AudioLedger::Reset(registry);
        AudioSystem::Update(registry, engine, kTick);
        CHECK_MSG(engine.GetGroupGain(AudioGroups::Sfx) == 0.4f, "an engine that was handed to Update gets the game's gain back with the next one");
        // And again, in the session after: a group given back can be held and given back once more (a stale "on its way back" would skip it).
        ledger.SetGroupVolume(AudioGroups::Sfx, 0.2f, 0.0f);
        AudioSystem::Update(registry, engine, kTick);
        CHECK_EQ(engine.GetGroupGain(AudioGroups::Sfx), 0.2f);
        AudioLedger::Reset(registry);
        AudioLedger::Reset(registry);   // twice before the engine hears: one command is queued, not two
        CHECK_EQ(ledger.QueuedCommandCount(), size_t{1});
        AudioSystem::Update(registry, engine, kTick);
        CHECK_MSG(engine.GetGroupGain(AudioGroups::Sfx) == 0.4f, "and the second session's setting is given back too");
    }
    {
        // An engine that is detached takes with it the gains the ledger had set on it: a hold that outlived it would be given back to the NEXT
        // engine, whose gain for the group is that engine's own (here one that happens to be the value the old ledger once applied).
        entt::registry registry;
        AudioLedger& ledger = AudioLedger::For(registry);
        {
            AudioEngine first(headlessOptions());
            AudioSystem::Attach(registry, first);
            first.SetGroupGain(AudioGroups::Sfx, 0.4f);
            ledger.SetGroupVolume(AudioGroups::Sfx, 0.1f, 0.0f);
            AudioSystem::Update(registry, first, kTick);
            CHECK_EQ(first.GetGroupGain(AudioGroups::Sfx), 0.1f);
            AudioSystem::Detach(registry);
        }
        AudioEngine second(headlessOptions());
        AudioSystem::Attach(registry, second);
        second.SetGroupGain(AudioGroups::Sfx, 0.1f);
        AudioLedger::Reset(registry);
        AudioSystem::Update(registry, second, kTick);
        CHECK_MSG(second.GetGroupGain(AudioGroups::Sfx) == 0.1f, "a hold of a detached engine is not given back to the one attached after it");
        AudioSystem::Detach(registry);
    }
    {
        // A group is given back once: a second give-back of it, when the game has since set the very number the ledger applied, is not a second undo.
        AudioEngine engine(headlessOptions());
        entt::registry registry;
        AudioLedger& ledger = AudioLedger::For(registry);
        engine.SetGroupGain(AudioGroups::Sfx, 0.4f);
        ledger.HoldGroup(engine, AudioGroups::Sfx, 0.1f);
        engine.SetGroupGain(AudioGroups::Sfx, 0.1f);
        ledger.GiveBackGroup(engine, AudioGroups::Sfx);
        CHECK_EQ(engine.GetGroupGain(AudioGroups::Sfx), 0.4f);
        engine.SetGroupGain(AudioGroups::Sfx, 0.1f);   // the game's own setting, which happens to be the number the ledger applied before
        ledger.GiveBackGroup(engine, AudioGroups::Sfx);
        CHECK_MSG(engine.GetGroupGain(AudioGroups::Sfx) == 0.1f, "a group that is not held is not given back: the game's 0.1 stays");
    }
    {
        // The two calls take a group that is in the table; one that is not is nothing (no caller makes one: SetGroupVolume refuses it first, so what
        // this holds is the guard on the public methods, and that an address sanitizer has a call to look at).
        AudioEngine engine(headlessOptions());
        entt::registry registry;
        AudioLedger& ledger = AudioLedger::For(registry);
        engine.SetGroupGain(AudioGroups::Music, 0.3f);
        ledger.HoldGroup(engine, 200, 0.5f);
        ledger.HoldGroup(engine, static_cast<uint8_t>(AudioGroups::kSlots), 0.5f);
        ledger.GiveBackGroup(engine, 200);
        ledger.GiveBackGroup(engine, static_cast<uint8_t>(AudioGroups::kSlots));
        CHECK_EQ(engine.GetGroupGain(AudioGroups::Music), 0.3f);
        AudioLedger::Reset(registry);
        AudioSystem::Update(registry, engine, kTick);
        CHECK_EQ(engine.GetGroupGain(AudioGroups::Music), 0.3f);
    }
}

bool writeBytesFile(const fs::path& path, const uint8_t* bytes, size_t size) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(bytes), static_cast<std::streamsize>(size));
    return static_cast<bool>(out);
}

void testAnMp3IsMeasuredByDrMp3OnEveryPlatformWhateverPlaysIt() {
    // Review findings 1, 5 and 20. A clip's length is what the ledger's finish tick, its wasFinished edge and the state hash are made of, and the
    // two MP3 decoders do not agree on it: Media Foundation (Windows) cuts 528 samples of a stream with no header and plays a LAME header's
    // Info frame as silence (15600 frames against 13230 for kStereo44k, the card's own figure), dr_mp3 trims what the header says. A ledger
    // that measured a file with what plays would answer differently on Windows from everywhere else, and a recording made on one would diverge
    // on the other at the first checkpoint after the play. So a file is MEASURED with dr_mp3 on every platform.
    AudioClipInfo::Clear();
    const std::string file = (scratchDir() / "measured.mp3").string();
    CHECK(writeBytesFile(file, Mp3Fixtures::kStereo44k, sizeof(Mp3Fixtures::kStereo44k)));

    AudioClip portable;
    std::string error;
    CHECK_MSG(AudioClip::LoadMp3Portable(file, portable, error), error);
    CHECK_EQ(portable.frames(), uint64_t{13230});   // the length that was encoded, which the LAME header's delay and padding make dr_mp3 trim to
    CHECK_EQ(portable.sampleRate, 44100u);
    CHECK_EQ(portable.channels, uint16_t{2});

    AudioClip measured;
    CHECK_MSG(AudioClip::LoadForLength(file, measured, error), error);
    CHECK_MSG(measured.pcm == portable.pcm && measured.sampleRate == portable.sampleRate, "an MP3 is measured with the portable decode");

    AudioClipInfo::Info info;
    CHECK(AudioClipInfo::Get(file, info));
    CHECK_MSG(info.frames == 13230u && info.sampleRate == 44100u && info.channels == 2,
              "the length service reads an MP3 as dr_mp3 does, on every platform");
    {
        LedgerWorld w;
        const AudioHandle h = w.ledger().Play(file, AudioPlayParams{});
        CHECK_EQ(w.ledger().Entries().size(), size_t{1});
        if (!w.ledger().Entries().empty()) CHECK_EQ(w.ledger().Entries()[0].frames, uint64_t{13230});
        // The tick the sound ends in is a function of those frames: 13230 frames at 44100 Hz is 0.3 s, 19.2 ticks of 1/64 s, so the 20th. (A clip of
        // the 15600 frames Media Foundation makes of it would end in the 23rd.)
        CHECK_EQ(w.ticksToFinish(h), 20);
    }
    {
        // What the ENGINE decodes and holds does not move it: LoadClip tells the service only what agrees with the measure.
        AudioClipInfo::Clear();
        AudioEngine engine(headlessOptions());
        CHECK(engine.LoadClip(file) != nullptr);
        CHECK(AudioClipInfo::Get(file, info));
        CHECK_MSG(info.frames == 13230u, "an engine that loaded the MP3 leaves the length the portable decode's");
    }
    // A file that is not an MP3 is read by Load, as it was, and the three agree for it.
    {
        const std::string wav = (scratchDir() / "measured.wav").string();
        CHECK(writeWavFile(wav, levelClip(1000, 3000)));
        AudioClip a, b;
        CHECK(AudioClip::Load(wav, a, error) && AudioClip::LoadForLength(wav, b, error));
        CHECK(a.pcm == b.pcm);
        CHECK(AudioClip::LoadMatchesLoadForLength(wav));
        std::error_code ignored;
        fs::remove(wav, ignored);
    }
    // Off Windows what plays IS the portable decode, and says so; on Windows it is Media Foundation's and the two are told apart.
#if defined(_WIN32)
    CHECK_MSG(!AudioClip::LoadMatchesLoadForLength(file), "on Windows an MP3 is played by Media Foundation, which is not what is measured");
    // What plays is Media Foundation's clip. Its length is read here and printed, not asserted: the card recorded 15600 frames for this fixture, which
    // nothing here could check (written on Linux), and the number is what the owner decides card step 8 with. The ledger's own answer above does not depend on it.
    AudioClip played;
    CHECK_MSG(AudioClip::Load(file, played, error), error);
    std::printf("  Media Foundation decodes the stereo MP3 fixture to %llu frames; the ledger measures it as 13230 (the card recorded 15600 for Media Foundation)\n",
                static_cast<unsigned long long>(played.frames()));
#else
    CHECK(AudioClip::LoadMatchesLoadForLength(file));
    AudioClip loaded;
    CHECK(AudioClip::Load(file, loaded, error));
    CHECK_MSG(loaded.pcm == portable.pcm, "off Windows what plays is the portable decode, byte for byte");
#endif
    // A file that is not there is refused, as every loader refuses it, and measured as zero frames.
    AudioClip none;
    CHECK(!AudioClip::LoadMp3Portable((scratchDir() / "not-here.mp3").string(), none, error));
    CHECK(none.pcm.empty());
    CHECK_MSG(error.find("cannot open") != std::string::npos, error);
    std::error_code ignored;
    fs::remove(file, ignored);
}

size_t warningsWith(const char* category, const std::string& needle) {
    size_t count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level == Log::Level::Warning && entry.category == category && entry.message.find(needle) != std::string::npos) ++count;
    }
    return count;
}

void testWhatTheLedgerAndTheLengthServiceBoundAndDropIsSaidOnce() {
    // Review findings 3 and 7. A decode that failed is cached as zero frames (so that the answer is one thing for the run), a full command queue drops
    // commands from the engine's half, and the length service keeps a name for every path a script ever plays: each was bounded and none said so, so a
    // sound that "played nothing" was a mystery. Each now says so ONCE, and changes no answer.
    AudioClipInfo::Clear();
    Log::Clear();
    AudioClipInfo::Info info;
    CHECK(!AudioClipInfo::Get("generated:not-a-file.wav", info));
    CHECK(!AudioClipInfo::Get("generated:not-a-file.wav", info));
    CHECK_EQ(warningsWith("AudioClipInfo", "generated:not-a-file.wav"), size_t{1});   // once, though it was asked twice
    CHECK(!AudioClipInfo::Get("generated:another.wav", info));
    CHECK_EQ(warningsWith("AudioClipInfo", "generated:another.wav"), size_t{1});
    AudioClipInfo::Forget("generated:not-a-file.wav");
    CHECK(!AudioClipInfo::Get("generated:not-a-file.wav", info));
    CHECK_MSG(warningsWith("AudioClipInfo", "generated:not-a-file.wav") == 2u, "a name that is forgotten and fails again is said again: it is a new failure");

    // A name that is told is not a failure, and says nothing.
    Log::Clear();
    AudioClipInfo::Remember("generated:fine", AudioClipInfo::Info{10, 48000, 1});
    CHECK(AudioClipInfo::Get("generated:fine", info));
    CHECK_EQ(warningsWith("AudioClipInfo", "generated:fine"), size_t{0});

    // The cache holds a name for every path asked: past 4096 it says so, once, and goes on answering.
    AudioClipInfo::Clear();
    Log::Clear();
    for (int i = 0; i < 4096; ++i) AudioClipInfo::Remember("generated:n" + std::to_string(i), AudioClipInfo::Info{10, 48000, 1});
    CHECK_MSG(warningsWith("AudioClipInfo", "names") == 0u, "4096 names is the limit and not past it");
    AudioClipInfo::Remember("generated:n4096", AudioClipInfo::Info{10, 48000, 1});
    CHECK_MSG(warningsWith("AudioClipInfo", "names") == 1u, "the 4097th name is the one it says so at");
    for (int i = 4097; i < 4200; ++i) AudioClipInfo::Remember("generated:n" + std::to_string(i), AudioClipInfo::Info{10, 48000, 1});
    CHECK_EQ(warningsWith("AudioClipInfo", "names"), size_t{1});
    CHECK(AudioClipInfo::Get("generated:n4199", info) && info.frames == 10u);
    // The names a decode adds count as the names a game tells do: the warning is about the cache's size, whoever grew it.
    AudioClipInfo::Clear();
    Log::Clear();
    for (int i = 0; i < 4097; ++i) AudioClipInfo::RememberDecoded("generated:d" + std::to_string(i), AudioClipInfo::Info{10, 48000, 1});
    CHECK_MSG(warningsWith("AudioClipInfo", "names") == 1u, "4097 names a decode learnt are past the limit too");
    {
        AudioClipInfo::Clear();
        Log::Clear();
        // 4097 small files, so that Get adds a name each time and logs nothing else (a name it could not read would log a warning each).
        const fs::path dir = scratchDir() / "growth";
        std::error_code ignored;
        fs::create_directories(dir, ignored);
        const AudioClip tiny = levelClip(100, 8000);
        bool written = true;
        bool measured = true;
        size_t warnedAt4096 = 0;
        for (int i = 0; i < 4097; ++i) {
            const fs::path file = dir / ("g" + std::to_string(i) + ".wav");
            written = writeWavFile(file, tiny) && written;
            measured = AudioClipInfo::Get(file.string(), info) && measured;
            if (i == 4095) warnedAt4096 = warningsWith("AudioClipInfo", "names");
        }
        CHECK_MSG(written && measured, "4097 small files were written and measured");
        CHECK_MSG(warnedAt4096 == 0u, "4096 names asked of the service are not past the limit");
        CHECK_MSG(warningsWith("AudioClipInfo", "names") == 1u, "4097 names the service measured itself are past it");
        fs::remove_all(dir, ignored);
    }
    // Once, until the cache is cleared: it is a new cache then, and says so again as it grows.
    AudioClipInfo::Clear();
    Log::Clear();
    for (int i = 0; i < 4200; ++i) AudioClipInfo::Remember("generated:m" + std::to_string(i), AudioClipInfo::Info{10, 48000, 1});
    CHECK_MSG(warningsWith("AudioClipInfo", "names") == 1u, "a cleared cache says so again when it grows past the limit again");
    AudioClipInfo::Clear();

    // A full queue says so once per session (a reset starts it again), and drops what it said.
    {
        rememberClip("generated:queue", 4000);
        LedgerWorld w;
        w.ledger().SetEngineAttached(true);
        Log::Clear();
        for (size_t i = 0; i < AudioLedger::kMaxQueuedCommands; ++i) w.ledger().SetGroupVolume(AudioGroups::Music, (i & 1) ? 0.25f : 0.5f, 0.0f);
        CHECK_EQ(w.ledger().QueuedCommandCount(), AudioLedger::kMaxQueuedCommands);
        CHECK_EQ(w.ledger().DroppedCommands(), uint64_t{0});
        CHECK_EQ(warningsWith("AudioLedger", "queue"), size_t{0});
        for (int i = 0; i < 5; ++i) w.ledger().SetGroupVolume(AudioGroups::Music, (i & 1) ? 0.75f : 0.125f, 0.0f);
        CHECK_EQ(w.ledger().DroppedCommands(), uint64_t{5});
        CHECK_MSG(warningsWith("AudioLedger", "queue") == 1u, "five commands were dropped and it said so once");
        AudioLedger::Reset(w.registry);
        for (size_t i = 0; i < AudioLedger::kMaxQueuedCommands + 1; ++i) w.ledger().SetGroupVolume(AudioGroups::Music, (i & 1) ? 0.25f : 0.5f, 0.0f);
        CHECK_MSG(warningsWith("AudioLedger", "queue") == 2u, "and a new session that fills it says so again");
    }
}

static void runTests() {
    const ::test::OwnTempFolder ownTemp("audiotransport");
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
    // The clip-length service, the ledger, its hash fold, its resets, its engine half and its tick
    testTheClipInfoServiceKnowsWhatItIsToldForgetsAndCachesAFailure();
    testTheEngineTeachesAndForgetsTheLengthOfWhatItHolds();
    testHandlesAreACounterFromOneAndHandleZeroOrAnUnknownOneIsInert();
    testTheFinishTickIsTheRecurrenceAndWasFinishedIsOneTick();
    testPauseSeekPitchAndDelayMoveTheFinishTickByTheirOwnTerms();
    testStopFadesAndVolumeFadesAreCountedInTicks();
    testAFileThatCannotBeReadIsZeroFramesAndFinishesTheNextTick();
    testTheCapIs256LiveEntriesWithOneWarning();
    testAnUnusedLedgerDoesNotMoveTheHash();
    testTheHashSeesEveryTickWrittenFieldAndNothingOfTheEngine();
    testTheLedgerAnswersTheSameWithNoEngineAHeadlessEngineAndOddBlocks();
    testTheLedgerStartsAgainAtPlayStopSceneLoadReplayStartAndRewind();
    testTheEnginesHalfDoesWhatTheLedgerAsked();
    testAPositionalOneShotIsHeardFromWhereItIsAndMakesNoEntity();
    testTheDriverTicksTheLedgerAfterTheLayersAndNotWhileTheWorldIsHeld();
    // The script ABI's audio block (14.9)
    testTheAudioBlockIsHandedToEveryScriptAndPlaysThroughTheLedger();
    testEveryCallOfTheBlockDoesWhatTheSameCallOnTheLedgerDoes();
    testTheBlockRefusesWhatItCannotNameAndIsInertOnAHandleThatIsNone();
    testTheCallsThatNameAHandleAndTheReadsMakeNoLedgerWhereThereIsNone();
    testAStringTheScriptOwnsIsCopiedBeforeTheCallReturns();
    testAScriptThatBranchesOnTheBlockPlaysTheSameWithNoEngineAndWithOne();
    testAScriptsPlayIsAdvancedByTheDriversLedgerTickInTheSameTick();
    // The loop a clip carries (step 5): the mixer, the length service, the engine's teaching and the ledger
    testAClipsOwnLoopIsTheLoopOfAVoiceThatLoopsAndAOneShotPlaysPastIt();
    testAVoiceThatIsTurnedIntoALoopLiveLoopsInsideTheClipsLoop();
    testAVoicesLoopPointsOverrideTheClipsAndZeroIsTheWholeClip();
    testALoopThatDoesNotFitTheClipIsIgnoredByTheMixer();
    testTheClipsLoopIsInSourceFramesAtAnyRateAndPitch();
    testTheClipLengthServiceCarriesTheLoopAndOnlyOneThatFits();
    testTheEngineTeachesTheLoopOfWhatItHolds();
    testTheLedgerLoopsInsideTheLoopTheClipCarriesAsTheVoiceDoes();
    testTwoLedgersThatDifferOnlyInTheLoopOfTheirClipHashDifferently();
    // The closing mutation pass: what a defect made on purpose showed no test held
    testAPausedVoiceTheCapTakesFromStaysSilentWhileItFadesOut();
    testAHugeTimeIsALongRampAndNotAStep();
    testAnOffsetPastTheClipIsTheEndOfItAndAOneShotThereIsOverBeforeItIsHeard();
    testTheEventQueueKeepsTheNewestOfAnyVoiceNotTheNewestOfTheLastOne();
    testAVoiceTheCapTookWhoseClipEndsInsideItsFadeSaysNothing();
    testAFadeToALevelOutsideZeroAndOneIsClamped();
    testAFadeToTheSameLevelInAnotherShapeIsANewFade();
    testAOneShotThatPlaysOutAtAHighPitchEndsAtTheClipsEndAndNoFurther();
    testAGroupsPauseThatIsRepeatedEveryFrameLands();
    testMastersPauseIsOneRampForAVoiceInMasterAndForAVoiceInAnotherGroup();
    testAVoiceAtNothingThatIsFadedUpIsHeard();
    testLoopPointsThatAreNoLongerALoopPutTheWholeClipBack();
    testAPausedOneShotThatIsSoughtToItsEndIsOverAndNotPaused();
    testTheEnginesFadeKeepsItsShapeAndAnEngineWithNoDeviceHasNoPosition();
    testAResetDropsWhatWasAskedAndGivesBackOnlyTheGroupsTheLedgerSetAndAnOrphanGoesWithItsEngine();
    testWhatTheLedgerIsHandedIsClampedAsTheMixerWouldAndAGroupThatIsNoneIsSfx();
    testACallThatRepeatsWhatIsSoAlreadyQueuesNothingForTheEngine();
    testAStepOfMoreWrapsThanTheCapLeavesALoopAtItsStart();
    testAGroupFadeAtFullVolumeIsStateTheHashSees();
    testAStopWithATimeFadesTheEngineVoiceFlatOrPlacedAndABentPitchDoesNotCancelIt();
    testAGroupVolumeOverATimeReachesTheEngineOverThatTime();
    testTheAudioBlockReadsAGroupThatIsNegativeAsSfxAndRefusesAPositionThatIsNotANumber();
    testAVoiceWhoseFadeWasMovingFadesOutFromWhereItWasHeardWhenTheCapTakesIt();
    testAFadeWithNoTimeEndsTheFadeThatWasMovingTheVoiceAndSaysSoOnce();
    testAFreeSlotGoesToAHeldLoopAtTheCallThatFreedItNotAtTheNextBlock();
    testAFadeThatStopsAVoiceEndsItsBlockAtTheFrameItEndsAndAGroupGainThatIsNotANumberIsNone();
    testAOneShotThatIsOverBeforeItBeginsHasAnIdOfItsOwn();
    testAnEntryPlayedAtAPlaceIsNotTheSameStateAsOneThatWasNot();
    testADetachedEngineLeavesNothingQueuedAndNoVoicesOnTheLedgersBooks();
    testAPlayTheFullLedgerRefusedQueuesNothing();
    testTheLedgersFoldSeesEveryFieldOfAnEntryAndTheCounterBesideThem();
    testTheLedgersFoldOfAFixedScriptIsPinnedAtTenPlaces();
    testAnEntryAStopFinishesIsNotMovedInTheTickItIsFinishedIn();
    testAFadeThatHasRunIsNotActiveAndIsNotFedTimeAfterIt();
    testTheEngineHalfKeepsEachSettingOfAVoiceWhenAnotherIsChanged();
    testTheLedgerQueuesForAnEngineOnceOneIsAttachedOrHandedToUpdate();
    testAnEngineWithNoDeviceTakesTheGroupAndLoopCallsAndAnImpossibleGroupIsNone();
    testAPlacedSoundIsHeardAtTheLevelTheFrameGivesItAndAStopWithNoFadeForgetsTheVoice();
    testWarmingAClipLearnsItsLengthNowAndKeepsIt();
    // The review of S11
    testTheLedgerNeverMakesANaNOrANegativeZeroOfItsOwn();
    testAResetStopsTheLedgersVoicesAndGivesBackItsGroupsAtOnceNotAtTheNextFrame();
    testAResetGivesAGroupBackToTheGainTheGameHadAndNotToOne();
    testAnMp3IsMeasuredByDrMp3OnEveryPlatformWhateverPlaysIt();
    testWhatAGameTellsTheLengthServiceIsNotForgottenByAnUnloadOrAReload();
    testWhatTheLedgerAndTheLengthServiceBoundAndDropIsSaidOnce();
    // Card HK19: what the ledger's length service costs
    testAPlayThroughTheLedgerDecodesAnUndeclaredLongClipWholeForItsLength();
    testADeclaredStreamIsMeasuredWithoutDecodingItWhole();
}

TEST_MAIN("test_audiotransport", 1590)

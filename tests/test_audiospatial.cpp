// The audio engine's voice core, listener and spatial model (S10).
//
// Everything here runs on a HEADLESS engine: a mixer with no device and no thread, pumped by hand
// (AudioEngineOptions::headless, AudioEngine::PumpHeadless). Before it existed every check that needed a voice
// was guarded by "if Play returned one" and did nothing on a machine with no sound card, which is every CI
// runner. A headless engine is single-threaded and reads no clock, so what it renders is bit-reproducible and the
// expectations below are exact numbers computed by this file's own reference code, never by the code under test.

#include "TestHarness.hpp"
#include "core/AudioEngine.hpp"
#include "core/AudioSystem.hpp"
#include "core/Components.hpp"

#include <entt/entt.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace Supersonic;

namespace {

// The sample the generated clips hold at frame `i`: a saw wave of small integers, so that every frame differs from its
// neighbours and a cursor that is one frame out is a different number.
int16_t sawSample(size_t i) { return static_cast<int16_t>(static_cast<int>(i * 37u % 2001u) - 1000); }

// A mono 16-bit clip of `frames` frames at `rate`.
AudioClip sawClip(size_t frames, uint32_t rate = 48000) {
    AudioClip clip;
    clip.channels = 1;
    clip.sampleRate = rate;
    clip.bitsPerSample = 16;
    clip.pcm.resize(frames * sizeof(int16_t));
    for (size_t i = 0; i < frames; ++i) {
        const int16_t v = sawSample(i);
        std::memcpy(clip.pcm.data() + i * sizeof(int16_t), &v, sizeof(v));
    }
    return clip;
}

AudioEngineOptions headless(uint32_t rate = 48000, bool autoPump = false) {
    AudioEngineOptions options;
    options.headless = true;
    options.sampleRate = rate;
    options.autoPump = autoPump;
    return options;
}

} // namespace

static void testHeadlessEngineMixesAndFinishesWithoutADevice() {
    // The engine's rate equals the clip's, so the step is exactly 1.0 and the cursor lands on the end.
    constexpr size_t N = 480;
    AudioEngine engine(headless(48000));
    CHECK_MSG(engine.IsAvailable() && engine.IsHeadless(), "a headless engine is available and says it is headless");
    CHECK_MSG(engine.GetStatus() == "headless (no device)", "and its status says why: " + engine.GetStatus());
    CHECK_EQ(engine.SampleRate(), 48000u);

    CHECK(engine.AddClip("generated:saw", sawClip(N)) != nullptr);
    const AudioEngine::VoiceId voice = engine.Play("generated:saw", false, 1.0f, 1.0f);
    CHECK_MSG(voice != AudioEngine::kInvalidVoice, "a headless engine returns a real voice for a generated clip");
    CHECK(engine.IsVoicePlaying(voice));
    CHECK_MSG(engine.PathOf(voice) == "generated:saw", "and is tracking what it plays");

    // The reference: the sample as a float, times the constant-power centre, in double precision.
    std::vector<float> out(N * 2, 777.0f);
    CHECK_EQ(engine.PumpHeadless(N, out.data()), N);
    double worst = 0.0;
    for (size_t i = 0; i < N; ++i) {
        const double expected = (static_cast<double>(sawSample(i)) / 32768.0) * std::sqrt(0.5);
        worst = std::max({worst, std::abs(out[2 * i] - expected), std::abs(out[2 * i + 1] - expected)});
    }
    CHECK_MSG(worst < 1e-6, "every one of the 480 frames is the clip's sample at the centre: worst error " + std::to_string(worst));

    // The block that rendered the last frame is the one that ended the voice: no further frame was needed to notice.
    CHECK_MSG(!engine.IsVoicePlaying(voice), "a one-shot is not playing once its N frames are rendered, after exactly N");
    CHECK_EQ(engine.ReapFinishedVoices(), size_t{1});
    CHECK_MSG(engine.PathOf(voice).empty(), "and a reaped voice names no file");
    CHECK_EQ(engine.ReapFinishedVoices(), size_t{0});
}

static void testPlayParamsStartAVoiceWithItsPanAndGroup() {
    constexpr size_t N = 256;
    const auto firstFrame = [&](const AudioPlayParams& params, float* groupGain = nullptr, uint8_t group = 0) {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(N));
        if (groupGain) engine.SetGroupGain(group, *groupGain);
        const AudioEngine::VoiceId voice = engine.Play("generated:saw", params);
        CHECK(voice != AudioEngine::kInvalidVoice);
        std::vector<float> out(8, 0.0f);
        engine.PumpHeadless(4, out.data());
        return out;
    };
    // frame 1 of the saw is the first that is not zero in the middle of the cycle: sawSample(0) = -1000.
    const float s0 = static_cast<float>(sawSample(0)) / 32768.0f;

    // The pan is the voice's from its FIRST frame: hard right is silent on the left, with no ramp from the centre.
    AudioPlayParams hardRight;
    hardRight.pan = 1.0f;
    hardRight.volume = 0.5f;
    const std::vector<float> right = firstFrame(hardRight);
    CHECK_MSG(right[0] == 0.0f && right[1] == (s0 * std::sqrt(0.5f * (1.0f + 1.0f))) * 0.5f, "Play(params) pans from frame 0");

    // The legacy four-argument Play is these params with the rest at their defaults.
    {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(N));
        const AudioEngine::VoiceId voice = engine.Play("generated:saw", false, 0.5f, 1.0f);
        CHECK(voice != AudioEngine::kInvalidVoice);
        std::vector<float> out(8, 0.0f);
        engine.PumpHeadless(4, out.data());
        AudioPlayParams legacy;
        legacy.volume = 0.5f;
        const std::vector<float> same = firstFrame(legacy);
        CHECK(out == same);
    }

    // Groups: named slots, user groups, the gain a voice is heard at.
    {
        AudioEngine engine(headless(48000));
        CHECK_EQ(engine.GroupByName("Master"), AudioGroups::Master);
        CHECK_EQ(engine.GroupByName("Music"), AudioGroups::Music);
        CHECK_EQ(engine.GroupByName("Sfx"), AudioGroups::Sfx);
        CHECK_EQ(engine.GroupByName("Ui"), AudioGroups::Ui);
        CHECK_EQ(engine.GroupByName("Voice"), AudioGroups::Voice);
        CHECK_EQ(engine.GroupByName("Ambient"), AudioGroups::Ambient);
        CHECK_EQ(engine.GroupByName("Boss"), AudioGroups::Invalid);
        CHECK_EQ(engine.GroupByName("music"), AudioGroups::Invalid);   // exact, case sensitive

        const uint8_t boss = engine.DefineGroup("Boss");
        CHECK_EQ(boss, uint8_t{6});
        CHECK_MSG(engine.DefineGroup("Boss") == boss, "defining a name twice is the same slot");
        CHECK(engine.DefineGroup("Music") == AudioGroups::Music);
        CHECK(engine.DefineGroup("") == AudioGroups::Invalid);
        CHECK_EQ(engine.GroupByName("Boss"), boss);
        for (int i = 0; i < 9; ++i) CHECK(engine.DefineGroup("extra" + std::to_string(i)) != AudioGroups::Invalid);
        CHECK_MSG(engine.DefineGroup("one too many") == AudioGroups::Invalid, "sixteen slots, and no seventeenth");
        CHECK(engine.GroupByName("extra8") == uint8_t{15});

        CHECK(engine.GetGroupGain(boss) == 1.0f);
        engine.SetGroupGain(boss, 0.25f);
        CHECK(engine.GetGroupGain(boss) == 0.25f);
        engine.SetGroupGain(boss, std::nanf(""));
        CHECK(engine.GetGroupGain(boss) == 0.25f);
        CHECK(engine.GetGroupGain(16) == 0.0f);
    }
    {
        AudioPlayParams music;
        music.group = AudioGroups::Music;
        const std::vector<float> whole = firstFrame(music);
        float half = 0.5f;
        const std::vector<float> halved = firstFrame(music, &half, AudioGroups::Music);
        CHECK_MSG(halved[0] == whole[0] * 0.5f && halved[1] == whole[1] * 0.5f, "a group at a half is heard at a half, from the first frame");
        AudioPlayParams sfx;
        const std::vector<float> other = firstFrame(sfx, &half, AudioGroups::Music);
        CHECK_MSG(other[0] == firstFrame(sfx)[0], "and a voice in another group is not touched");
        const std::vector<float> master = firstFrame(sfx, &half, AudioGroups::Master);
        CHECK_MSG(master[0] == firstFrame(sfx)[0] * 0.5f, "Master scales every voice");
    }
}

static void testHeadlessAutoPumpCarriesTheFraction() {
    entt::registry registry;

    // Sixty updates of 1/60 s are one second: exactly 48000 frames, whatever the float delta rounds to.
    {
        AudioEngine engine(headless(48000, true));
        CHECK(engine.AutoPumps());
        for (int i = 0; i < 60; ++i) AudioSystem::Update(registry, engine, 1.0f / 60.0f);
        CHECK_EQ(engine.HeadlessFramesPumped(), uint64_t{48000});
    }
    // Without the auto-pump nothing is rendered: a test that wants exact control calls PumpHeadless itself.
    {
        AudioEngine engine(headless(48000, false));
        CHECK(!engine.AutoPumps());
        for (int i = 0; i < 60; ++i) AudioSystem::Update(registry, engine, 1.0f / 60.0f);
        CHECK_EQ(engine.HeadlessFramesPumped(), uint64_t{0});
        CHECK_EQ(engine.PumpHeadless(100), size_t{100});
        CHECK_EQ(engine.HeadlessFramesPumped(), uint64_t{100});
    }
    // The fraction is kept, not dropped: 100 updates of 0.0003 s at 48 kHz are 14.4 frames each, 1440 in all.
    {
        AudioEngine engine(headless(48000, true));
        for (int i = 0; i < 100; ++i) AudioSystem::Update(registry, engine, 0.0003f);
        const uint64_t pumped = engine.HeadlessFramesPumped();
        CHECK_MSG(pumped >= 1439 && pumped <= 1441, "a fraction of a frame carries over: " + std::to_string(pumped) + " of 1440");
    }
    // A delta that is not a number, or is negative, renders nothing and does not poison the carry.
    {
        AudioEngine engine(headless(48000, true));
        AudioSystem::Update(registry, engine, std::nanf(""));
        AudioSystem::Update(registry, engine, -1.0f);
        CHECK_EQ(engine.HeadlessFramesPumped(), uint64_t{0});
        AudioSystem::Update(registry, engine, 0.01f);
        CHECK_EQ(engine.HeadlessFramesPumped(), uint64_t{480});
    }
}

static void runTests() {
    testHeadlessEngineMixesAndFinishesWithoutADevice();
    testPlayParamsStartAVoiceWithItsPanAndGroup();
    testHeadlessAutoPumpCarriesTheFraction();
}

TEST_MAIN("test_audiospatial", 64)

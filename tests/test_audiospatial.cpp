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

    // The mixer marks a one-shot over when a later frame is asked for (S10 step 3 moves it into the block that renders the last).
    CHECK_EQ(engine.PumpHeadless(1), size_t{1});
    CHECK_MSG(!engine.IsVoicePlaying(voice), "a one-shot is not playing once its frames are rendered");
    CHECK_EQ(engine.ReapFinishedVoices(), size_t{1});
    CHECK_MSG(engine.PathOf(voice).empty(), "and a reaped voice names no file");
    CHECK_EQ(engine.ReapFinishedVoices(), size_t{0});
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
    testHeadlessAutoPumpCarriesTheFraction();
}

TEST_MAIN("test_audiospatial", 23)

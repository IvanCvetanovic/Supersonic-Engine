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
#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/Log.hpp"
#include "core/TransformSystem.hpp"

#include <entt/entt.hpp>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <limits>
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

// A source on an entity at `position`, for AudioSystem::Update. It has a Transform (the system's view) and nothing else.
entt::entity addSource(entt::registry& registry, const std::string& file, bool loop, glm::vec3 position = glm::vec3(0.0f)) {
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = position;
    auto& source = registry.emplace<AudioSourceComponent>(entity);
    source.soundFile = file;
    source.loop = loop;
    source.isPlaying = true;
    return entity;
}

AudioPlayParams loopParams(float volume = 0.5f, uint8_t priority = 128) {
    AudioPlayParams params;
    params.loop = true;
    params.volume = volume;
    params.priority = priority;
    return params;
}


// What a component source was handed, read back the way a listener would hear it: a voice's first frame takes its first
// volume and pan at once (no ramp), so frame 0 of a mono saw clip is `sample * side * volume` on each side with the
// mixer's constant-power sides, from which both numbers follow. The source plays a looping clip, so it is still playing.
struct Heard {
    bool playing{false};
    float volume{0.0f};
    float pan{0.0f};
};

// `pumped`, when given, is how many frames of this engine's voice have been rendered so far (a second look at the same engine
// passes the count the first left), and `settle` is how many to let go by after the Update so that a parameter change (which
// ramps over 128 frames) has arrived.
Heard hear(entt::registry& registry, AudioEngine& engine, size_t* pumped = nullptr, size_t settle = 0) {
    AudioSystem::Update(registry, engine, 0.016f);
    size_t index = pumped ? *pumped : 0;
    if (settle > 0) {
        engine.PumpHeadless(settle);
        index += settle;
    }
    // Read where the saw is far from zero, so that the division below is well conditioned.
    while (std::abs(sawSample(index % 4800)) < 200) {
        engine.PumpHeadless(1);
        ++index;
    }
    float out[2] = {0.0f, 0.0f};
    engine.PumpHeadless(1, out);
    if (pumped) *pumped = index + 1;
    Heard heard;
    const float sample = std::abs(static_cast<float>(sawSample(index % 4800))) / 32768.0f;
    const float energy = out[0] * out[0] + out[1] * out[1];
    heard.playing = energy > 0.0f;
    heard.volume = std::sqrt(energy) / sample;
    // out0^2 = s^2 * v^2 * (1 - pan) / 2 and out1^2 = s^2 * v^2 * (1 + pan) / 2, so pan is their normalised difference.
    heard.pan = energy > 0.0f ? (out[1] * out[1] - out[0] * out[0]) / energy : 0.0f;
    return heard;
}

// A camera as the old code read it: a position, a right axis and a primary flag, on an entity with no transform at all.
entt::entity addCamera(entt::registry& registry, glm::vec3 position, glm::vec3 right, bool primary) {
    const entt::entity entity = registry.create();
    auto& camera = registry.emplace<CameraComponent>(entity);
    camera.position = position;
    camera.right = right;
    camera.isPrimary = primary;
    return entity;
}

// An audio listener entity at `position` turned `yaw` radians about +Y (right = (cos, 0, -sin)), flagged `primary`.
entt::entity addListener(entt::registry& registry, glm::vec3 position, float yaw = 0.0f, bool primary = true) {
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = position;
    transform.rotation = glm::vec3(0.0f, yaw, 0.0f);
    registry.emplace<AudioListenerComponent>(entity).isPrimary = primary;
    return entity;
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


// ---- The voice cap, at the engine ---------------------------------------------------------------------------

static void testPlayStatusSaysWhyItRefused() {
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:saw", sawClip(4800));
    AudioPlayStatus status = AudioPlayStatus::Refused;

    CHECK(engine.Play("generated:saw", AudioPlayParams{}, &status) != AudioEngine::kInvalidVoice);
    CHECK_MSG(status == AudioPlayStatus::Started, "a voice is Started");

    status = AudioPlayStatus::Started;
    CHECK(engine.Play("no/such/file.wav", AudioPlayParams{}, &status) == AudioEngine::kInvalidVoice);
    CHECK_MSG(status == AudioPlayStatus::ClipUnavailable, "a file that is not there says so, which is not a refusal");
    CHECK_MSG(engine.GetStats().refused == 0, "and is not counted as one");

    // A machine with no device and no mixer says NoDevice, which a caller must not read as a broken file or a full cap.
    {
        AudioEngine device;
        if (device.IsAvailable()) {
            // One for each of the two checks below: the suite's floor is its count on a machine with no device, and a line that counted one
            // for the pair left a machine with a sound card one short of it, which failed the suite.
            test::notChecked("this machine opened a real audio device, so the refusal with no output could not be seen");
            test::notChecked("this machine opened a real audio device, so the NoDevice answer could not be seen");
        } else {
            status = AudioPlayStatus::Started;
            CHECK(device.Play("generated:saw", AudioPlayParams{}, &status) == AudioEngine::kInvalidVoice);
            CHECK_MSG(status == AudioPlayStatus::NoDevice, "an engine with no output says NoDevice");
        }
    }

    // The cap: one slot.
    AudioEngine capped(headless(48000));
    capped.AddClip("generated:saw", sawClip(4800));
    capped.SetMaxVoices(1);
    AudioPlayParams one;
    one.priority = 128;
    one.volume = 0.5f;
    const AudioEngine::VoiceId held = capped.Play("generated:saw", one, &status);
    CHECK(held != AudioEngine::kInvalidVoice && status == AudioPlayStatus::Started);
    AudioPlayParams weaker = one;
    weaker.volume = 0.25f;
    CHECK(capped.Play("generated:saw", weaker, &status) == AudioEngine::kInvalidVoice);
    CHECK_MSG(status == AudioPlayStatus::Refused, "a one-shot with no room says Refused");
    CHECK_EQ(capped.GetStats().refused, uint64_t{1});
    AudioPlayParams weakerLoop = weaker;
    weakerLoop.loop = true;
    const AudioEngine::VoiceId silenced = capped.Play("generated:saw", weakerLoop, &status);
    CHECK_MSG(silenced != AudioEngine::kInvalidVoice && status == AudioPlayStatus::Virtualised,
              "a loop with no room is a valid voice, and says Virtualised");
    CHECK_MSG(capped.IsVoicePlaying(silenced) && capped.PathOf(silenced) == "generated:saw", "which the engine tracks like any other");
    // The status is optional, and a stolen voice is forgotten by the engine at once.
    AudioPlayParams stronger = one;
    stronger.priority = 200;
    const AudioEngine::VoiceId boss = capped.Play("generated:saw", stronger);
    CHECK(boss != AudioEngine::kInvalidVoice);
    CHECK_MSG(!capped.IsVoicePlaying(held) && capped.PathOf(held).empty(), "a stolen voice is not playing and names no file");
    CHECK_EQ(capped.GetStats().stolen, uint64_t{1});
}

static void testTheLegacyPlayOfALoopTakesPriority192() {
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:saw", sawClip(4800));
    engine.SetMaxVoices(1);
    AudioPlayStatus status = AudioPlayStatus::Started;

    const AudioEngine::VoiceId music = engine.Play("generated:saw", true, 0.5f, 1.0f);   // the legacy form
    CHECK(music != AudioEngine::kInvalidVoice);
    AudioPlayParams sfx;
    sfx.volume = 1.0f;
    sfx.priority = 150;
    CHECK_MSG(engine.Play("generated:saw", sfx, &status) == AudioEngine::kInvalidVoice && status == AudioPlayStatus::Refused,
              "a priority-150 effect cannot take the slot of a legacy loop: it is at 192, not 128");
    CHECK(engine.IsVoicePlaying(music));
    sfx.priority = 192;
    CHECK_MSG(engine.Play("generated:saw", sfx, &status) != AudioEngine::kInvalidVoice,
              "an equal priority and a louder voice does take it");
    CHECK_MSG(engine.IsVoicePlaying(music), "and the loop, which is never killed by the cap, is still a playing voice");
    CHECK_EQ(engine.GetStats().virtualised, uint64_t{1});

    // The legacy one-shot is 128: a priority-129 newcomer takes its slot.
    AudioEngine other(headless(48000));
    other.AddClip("generated:saw", sawClip(4800));
    other.SetMaxVoices(1);
    const AudioEngine::VoiceId blip = other.Play("generated:saw", false, 0.5f, 1.0f);
    AudioPlayParams slightlyMore;
    slightlyMore.priority = 129;
    slightlyMore.volume = 0.1f;
    CHECK(other.Play("generated:saw", slightlyMore) != AudioEngine::kInvalidVoice);
    CHECK(!other.IsVoicePlaying(blip));
}

static void testLoopingMusicIsDemotedNotKilledByTheCap() {
    // Magic Portals' shape: one music loop through the legacy Play (priority 192) and a stream of effects, at the default
    // cap of 64.
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:music", sawClip(48000));
    engine.AddClip("generated:blip", sawClip(48000));
    CHECK(engine.Play("generated:music", true, 0.7f, 1.0f) != AudioEngine::kInvalidVoice);
    const AudioEngine::VoiceId music = 1;   // ids count from 1
    std::vector<AudioEngine::VoiceId> blips;
    bool everyEffectHeard = true;
    for (int i = 0; i < 70; ++i) {
        const AudioEngine::VoiceId blip = engine.Play("generated:blip", false, 0.7f, 1.0f);
        everyEffectHeard = everyEffectHeard && blip != AudioEngine::kInvalidVoice;
        blips.push_back(blip);
    }
    CHECK_MSG(everyEffectHeard, "an equal newcomer takes the place of the oldest effect, so every effect is heard");
    CHECK_MSG(engine.PathOf(music) == "generated:music" && engine.IsVoicePlaying(music), "the music's id is valid and it is playing");
    const AudioStats stats = engine.GetStats();
    CHECK_MSG(stats.stolen == 7, "70 effects and music on 64 slots: seven effects were taken from, got " + std::to_string(stats.stolen));
    CHECK_MSG(stats.voices == 64 && stats.virtualVoices == 0 && stats.virtualised == 0 && stats.refused == 0 && stats.peakVoices == 64,
              "64 voices, all heard; the music was never silenced");
    CHECK_MSG(!engine.IsVoicePlaying(blips[0]) && engine.PathOf(blips[0]).empty() && engine.IsVoicePlaying(blips[69]),
              "the oldest effects went and the newest play");
    std::vector<float> out(64, 0.0f);
    engine.PumpHeadless(32, out.data());
    CHECK_MSG(out[0] != 0.0f, "and the output is not silent");
}

static void testTheCapActivityHasOneSentence() {
    AudioStats none;
    CHECK_MSG(DescribeVoiceCapActivity(none).empty(), "a run that never met the cap says nothing");
    AudioStats busy;
    busy.peakVoices = 40;
    CHECK_MSG(DescribeVoiceCapActivity(busy).empty(), "and a busy one that stayed under it says nothing either");
    AudioStats met;
    met.stolen = 3;
    met.refused = 5;
    met.virtualised = 2;
    met.peakVoices = 64;
    const std::string line = DescribeVoiceCapActivity(met);
    CHECK_MSG(line.find("3 one-shot") != std::string::npos && line.find("5 refused") != std::string::npos &&
                  line.find("2 loop") != std::string::npos && line.find("64") != std::string::npos,
              "it names each count and the peak: " + line);
    AudioStats onlyRefused;
    onlyRefused.refused = 1;
    CHECK_MSG(!DescribeVoiceCapActivity(onlyRefused).empty(), "any one of the three is enough to say it");
}

// ---- The voice cap, at the component ------------------------------------------------------------------------

static void testANonLoopingSourcePlaysOnce() {
    constexpr size_t N = 480;
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:blip", sawClip(N));
    engine.AddClip("generated:blip2", sawClip(N));
    entt::registry registry;
    const entt::entity entity = addSource(registry, "generated:blip", false);
    const auto source = [&]() -> AudioSourceComponent& { return registry.get<AudioSourceComponent>(entity); };

    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source().voice != AudioEngine::kInvalidVoice && engine.IsVoicePlaying(source().voice), "it starts");
    engine.PumpHeadless(N - 1);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source().voice != AudioEngine::kInvalidVoice && source().finishedFile.empty(), "one frame short of its end it is still playing");
    engine.PumpHeadless(1);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source().voice == AudioEngine::kInvalidVoice && source().finishedFile == "generated:blip", "its last frame rendered, it is over, and says which file");
    CHECK_MSG(source().isPlaying, "the AUTHORED flag is not written by audio");
    CHECK_MSG(!source().failedToLoad, "and it did not fail");

    for (int i = 0; i < 20; ++i) AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source().voice == AudioEngine::kInvalidVoice && engine.GetStats().peakVoices == 1,
              "twenty more frames start nothing: it plays ONCE, where it used to restart every frame for ever");

    // Toggling Playing off and on plays it again.
    source().isPlaying = false;
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK(source().finishedFile.empty());
    source().isPlaying = true;
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source().voice != AudioEngine::kInvalidVoice, "Playing off and on starts it again");
    engine.PumpHeadless(N);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK(source().voice == AudioEngine::kInvalidVoice && source().finishedFile == "generated:blip");

    // Another file on a finished source plays the other file.
    source().soundFile = "generated:blip2";
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source().voice != AudioEngine::kInvalidVoice && engine.PathOf(source().voice) == "generated:blip2",
              "pointing a finished source at another file plays that file");
    engine.PumpHeadless(N);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK(source().voice == AudioEngine::kInvalidVoice && source().finishedFile == "generated:blip2");

    // Setting loop plays it, and it stays.
    source().loop = true;
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source().voice != AudioEngine::kInvalidVoice && source().finishedFile.empty(), "a source set to loop plays");
    engine.PumpHeadless(N * 3);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source().voice != AudioEngine::kInvalidVoice && engine.IsVoicePlaying(source().voice), "and goes on");
}

static void testARefusedLoopingSourceRetriesAndIsNotMarkedFailedToLoad() {
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:loop", sawClip(4800));
    std::vector<AudioEngine::VoiceId> ids;
    bool allMade = true;
    for (int i = 0; i < 256; ++i) {
        const AudioEngine::VoiceId id = engine.Play("generated:loop", loopParams(0.5f, 250));
        allMade = allMade && id != AudioEngine::kInvalidVoice;
        ids.push_back(id);
    }
    CHECK_MSG(allMade, "256 loops are 256 valid voices");
    CHECK_EQ(engine.GetStats().voices, 256u);

    entt::registry registry;
    const entt::entity entity = addSource(registry, "generated:loop", true);
    auto& source = registry.get<AudioSourceComponent>(entity);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice == AudioEngine::kInvalidVoice, "at the 256-voice ceiling the source's Play is refused");
    CHECK_MSG(!source.failedToLoad, "and that is NOT 'Clip failed to load': the file is fine, the inspector would say it is not");
    CHECK_MSG(source.retryAfter > 0.0f, "it tries again in a moment");
    CHECK_EQ(engine.GetStats().refused, uint64_t{1});

    AudioSystem::Update(registry, engine, 0.1f);
    AudioSystem::Update(registry, engine, 0.1f);
    CHECK_MSG(source.voice == AudioEngine::kInvalidVoice && !source.failedToLoad, "it waits out its quarter second");
    CHECK_MSG(engine.GetStats().refused == 1, "and does not ask every frame");

    engine.Stop(ids[10]);   // a slot is freed
    AudioSystem::Update(registry, engine, 0.1f);
    CHECK_MSG(source.voice != AudioEngine::kInvalidVoice && engine.IsVoicePlaying(source.voice), "0.3 s on, with room, it plays");
    CHECK(source.retryAfter == 0.0f);

    // A one-shot that is refused is over: no retry for ever, and no failure either.
    AudioEngine full(headless(48000));
    full.AddClip("generated:loop", sawClip(4800));
    for (int i = 0; i < 256; ++i) full.Play("generated:loop", loopParams(0.5f, 250));
    entt::registry registry2;
    const entt::entity oneShot = addSource(registry2, "generated:loop", false);
    auto& s2 = registry2.get<AudioSourceComponent>(oneShot);
    AudioSystem::Update(registry2, full, 0.016f);
    CHECK_MSG(s2.voice == AudioEngine::kInvalidVoice && !s2.failedToLoad && s2.finishedFile == "generated:loop" && s2.retryAfter == 0.0f,
              "a refused one-shot source is over, not failed, and does not retry");
    CHECK_EQ(full.GetStats().refused, uint64_t{1});
    for (int i = 0; i < 10; ++i) AudioSystem::Update(registry2, full, 0.5f);
    CHECK_EQ(full.GetStats().refused, uint64_t{1});
}

static void testAStolenOneShotComponentIsOverNotRestarted() {
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:blip", sawClip(48000));
    engine.SetMaxVoices(1);
    entt::registry registry;
    const entt::entity a = addSource(registry, "generated:blip", false);
    const entt::entity b = addSource(registry, "generated:blip", false);

    // Whichever of the two the view reaches second takes the slot of the first (equal priority, equal loudness).
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(engine.GetStats().stolen == 1, "one source took the other's slot");
    for (int i = 0; i < 10; ++i) AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(engine.GetStats().stolen == 1 && engine.GetStats().refused == 0,
              "ten frames on, nothing more was taken: the stolen source is OVER, and does not steal back");

    auto& first = registry.get<AudioSourceComponent>(a);
    auto& second = registry.get<AudioSourceComponent>(b);
    const bool aHolds = first.voice != AudioEngine::kInvalidVoice;
    AudioSourceComponent& holder = aHolds ? first : second;
    AudioSourceComponent& loser = aHolds ? second : first;
    CHECK_MSG(holder.voice != AudioEngine::kInvalidVoice && engine.IsVoicePlaying(holder.voice) && holder.finishedFile.empty(), "one plays on");
    CHECK_MSG(loser.voice == AudioEngine::kInvalidVoice && loser.finishedFile == "generated:blip" && !loser.failedToLoad,
              "the other is finished, not failed");
}

static void testAComponentSourcePlaysInItsGroupAtItsPriority() {
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:saw", sawClip(4800));
    engine.SetGroupGain(AudioGroups::Music, 0.5f);
    entt::registry registry;
    const entt::entity entity = addSource(registry, "generated:saw", true);
    auto& source = registry.get<AudioSourceComponent>(entity);
    source.volume = 1.0f;
    source.group = "Music";
    AudioSystem::Update(registry, engine, 0.016f);
    std::vector<float> out(8, 0.0f);
    engine.PumpHeadless(4, out.data());
    const float expected = (static_cast<float>(sawSample(0)) / 32768.0f * std::sqrt(0.5f)) * 1.0f * 0.5f;
    CHECK_MSG(std::abs(out[0] - expected) < 1e-7f, "a source in the Music group is heard at the Music gain: " + std::to_string(out[0]) + " vs " + std::to_string(expected));

    // A name that is not a group is the default's.
    AudioEngine other(headless(48000));
    other.AddClip("generated:saw", sawClip(4800));
    other.SetGroupGain(AudioGroups::Sfx, 0.25f);
    entt::registry registry2;
    const entt::entity e2 = addSource(registry2, "generated:saw", true);
    registry2.get<AudioSourceComponent>(e2).volume = 1.0f;
    registry2.get<AudioSourceComponent>(e2).group = "NoSuchGroup";
    AudioSystem::Update(registry2, other, 0.016f);
    other.PumpHeadless(4, out.data());
    CHECK_MSG(std::abs(out[0] - (static_cast<float>(sawSample(0)) / 32768.0f * std::sqrt(0.5f)) * 0.25f) < 1e-7f, "an unknown group name is Sfx");

    // The priority reaches the cap: at one slot a priority-200 source is not taken from by a priority-128 one, in either
    // order of arrival (the view reaches the entities in the order EnTT chooses, so both are made).
    for (const bool highFirst : {true, false}) {
        AudioEngine capped(headless(48000));
        capped.AddClip("generated:saw", sawClip(4800));
        capped.SetMaxVoices(1);
        entt::registry registry3;
        entt::entity high = entt::null, low = entt::null;
        if (highFirst) {
            high = addSource(registry3, "generated:saw", true);
            low = addSource(registry3, "generated:saw", false);
        } else {
            low = addSource(registry3, "generated:saw", false);
            high = addSource(registry3, "generated:saw", true);
        }
        registry3.get<AudioSourceComponent>(high).priority = 200;
        AudioSystem::Update(registry3, capped, 0.016f);
        AudioSystem::Update(registry3, capped, 0.016f);
        const auto& h = registry3.get<AudioSourceComponent>(high);
        const auto& l = registry3.get<AudioSourceComponent>(low);
        CHECK_MSG(h.voice != AudioEngine::kInvalidVoice && capped.IsVoicePlaying(h.voice), "the higher-priority source keeps the one voice");
        CHECK_MSG(l.voice == AudioEngine::kInvalidVoice && l.finishedFile == "generated:saw" && !l.failedToLoad,
                  "and the lower one is over, however it came to lose (taken from, or refused)");
    }
}


// The pin of what a scene with no AudioListener hears: the volume and pan the OLD AudioSystem::Update computed from the
// first camera (inverse distance, no tail), as literals taken from that code before it was changed. Every position is
// below 0.9 * maxDistance, where the new tail band is not yet in play.
static void testNoListenerFallsBackToTheCameraAsToday() {
    struct Row {
        glm::vec3 position;
        float volume;
        float pan;
    };
    // Camera 1 sits at (0, 1, 4) looking down -Z with +X to its right.
    const Row rowsA[] = {
        {{0.0f, 1.0f, 4.0f}, 0.9f, 0.0f},                 // on the camera: full volume, centred
        {{0.5f, 1.0f, 4.0f}, 0.9f, 1.0f},                 // inside the reference distance: full volume, hard right
        {{3.0f, 1.0f, 4.0f}, 0.45f, 1.0f},                // 3 away: 1.5 / 3 of 0.9
        {{-10.0f, 1.0f, 4.0f}, 0.135f, -1.0f},            // 10 away to the left: 1.5 / 10 of 0.9
        {{0.0f, 0.0f, 0.0f}, 0.327423096f, 0.0f},         // in front and below
        {{5.0f, 5.0f, -20.0f}, 0.054348953f, 0.201292396f},
        {{0.0f, 1.0f, -30.0f}, 0.039705884f, 0.0f},       // 34 away: still below 0.9 * 40
    };
    // Camera 2 sits at (-2, 0.5, 3) with its right axis turned to (0.6, 0, 0.8).
    const Row rowsB[] = {
        {{0.0f, 0.5f, 3.0f}, 0.675f, 0.6f},
        {{-2.0f, 0.5f, 5.0f}, 0.674999952f, 0.799999952f},
        {{8.0f, 2.0f, 9.0f}, 0.114815682f, 0.918525517f},
        {{-20.0f, 0.5f, -12.0f}, 0.057616588f, -0.973080218f},
    };
    for (int camera = 0; camera < 2; ++camera) {
        const Row* rows = camera == 0 ? rowsA : rowsB;
        const size_t count = camera == 0 ? std::size(rowsA) : std::size(rowsB);
        std::string report;
        bool all = true;
        for (size_t i = 0; i < count; ++i) {
            AudioEngine engine(headless(48000));
            engine.AddClip("generated:saw", sawClip(4800));
            entt::registry registry;
            if (camera == 0) addCamera(registry, glm::vec3(0.0f, 1.0f, 4.0f), glm::vec3(1.0f, 0.0f, 0.0f), true);
            else addCamera(registry, glm::vec3(-2.0f, 0.5f, 3.0f), glm::vec3(0.6f, 0.0f, 0.8f), true);
            const entt::entity entity = addSource(registry, "generated:saw", true, rows[i].position);
            registry.get<AudioSourceComponent>(entity).volume = 0.9f;
            const Heard heard = hear(registry, engine);
            char line[160];
            std::snprintf(line, sizeof(line), "{camera %d row %zu: volume %.9ff pan %.9ff}\n", camera, i, static_cast<double>(heard.volume), static_cast<double>(heard.pan));
            report += line;
            all = all && heard.playing && std::abs(heard.volume - rows[i].volume) < 2e-6f && std::abs(heard.pan - rows[i].pan) < 2e-6f;
        }
        CHECK_MSG(all, "the camera fallback hears what the old code heard\n" + report);
    }
}


// A source heard from the listener at the origin (facing -Z, +X to its right) is what most of the cases below ask.
static Heard hearSourceAt(glm::vec3 position, float blend = 1.0f, float volume = 0.9f) {
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:saw", sawClip(4800));
    entt::registry registry;
    addListener(registry, glm::vec3(0.0f));
    const entt::entity entity = addSource(registry, "generated:saw", true, position);
    auto& source = registry.get<AudioSourceComponent>(entity);
    source.volume = volume;
    source.spatialBlend = blend;
    return hear(registry, engine);
}

static void testListenerIsThePrimaryAudioListenerNotTheFirstCamera() {
    // Two cameras far from the source, and a listener entity beside it: the source is heard from the LISTENER, to its
    // right, 3 away. (Heard from either camera it is out of range and silent, which is what the old code did.)
    {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(4800));
        entt::registry registry;
        addCamera(registry, glm::vec3(50.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), false);
        addCamera(registry, glm::vec3(0.0f, 0.0f, 50.0f), glm::vec3(1.0f, 0.0f, 0.0f), true);
        const entt::entity listener = addListener(registry, glm::vec3(0.0f));
        const entt::entity entity = addSource(registry, "generated:saw", true, glm::vec3(3.0f, 0.0f, 0.0f));
        registry.get<AudioSourceComponent>(entity).volume = 0.9f;
        size_t pumped = 0;
        const Heard heard = hear(registry, engine, &pumped);
        CHECK_MSG(heard.playing && std::abs(heard.volume - 0.45f) < 1e-5f && std::abs(heard.pan - 1.0f) < 1e-5f,
                  "a source to the listener's right, 3 away, is heard at 1.5 / 3 of its volume, hard right: volume " + std::to_string(heard.volume) +
                      " pan " + std::to_string(heard.pan));

        // The listener moves and turns: the voice follows (this is the SetVoiceParameters path, ramped, so it is read
        // after the ramp). Turned a quarter turn about +Y its right axis is -Z, and the same source is dead centre-left.
        auto& transform = registry.get<TransformComponent>(listener);
        transform.rotation.y = 1.57079632679f;
        const Heard turned = hear(registry, engine, &pumped, 300);
        CHECK_MSG(std::abs(turned.volume - 0.45f) < 1e-5f && std::abs(turned.pan) < 1e-5f,
                  "turned a quarter turn the source is straight ahead of the listener's right: pan " + std::to_string(turned.pan));
        transform.position = glm::vec3(0.0f, 0.0f, 3.0f);   // now the source is 3 to the listener's front-left... right axis -Z
        const Heard moved = hear(registry, engine, &pumped, 300);
        // The listener is at (0, 0, 3) with right = -Z; the source at (3, 0, 0): to = (3, 0, -3), distance 4.2426, pan = (3 * 0 + (-3) * -1) / d = 0.7071.
        CHECK_MSG(std::abs(moved.volume - 0.9f * 1.5f / 4.24264069f) < 1e-5f && std::abs(moved.pan - 0.70710678f) < 1e-5f,
                  "and moved: volume " + std::to_string(moved.volume) + " pan " + std::to_string(moved.pan));
    }

    // A listener that is not primary is ignored: the primary camera is heard from instead.
    {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(4800));
        entt::registry registry;
        addCamera(registry, glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(1.0f, 0.0f, 0.0f), true);
        addListener(registry, glm::vec3(0.0f), 0.0f, false);
        const entt::entity entity = addSource(registry, "generated:saw", true, glm::vec3(3.0f, 0.0f, 0.0f));
        registry.get<AudioSourceComponent>(entity).volume = 0.9f;
        const Heard heard = hear(registry, engine);
        const float d = std::sqrt(3.0f * 3.0f + 10.0f * 10.0f);
        CHECK_MSG(std::abs(heard.volume - 0.9f * 1.5f / d) < 1e-5f && std::abs(heard.pan - 3.0f / d) < 1e-5f,
                  "a listener with isPrimary off is not the listener: volume " + std::to_string(heard.volume) + " pan " + std::to_string(heard.pan));
    }
}

static void testAListenerThatCannotHearIsSkipped() {
    // Each listener below is the only one, and is no listener; the camera at (0, 0, 10) is heard from instead.
    const float d = std::sqrt(3.0f * 3.0f + 10.0f * 10.0f);
    const float expectedVolume = 0.9f * 1.5f / d;
    const float expectedPan = 3.0f / d;
    for (int kind = 0; kind < 3; ++kind) {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(4800));
        entt::registry registry;
        addCamera(registry, glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(1.0f, 0.0f, 0.0f), true);
        if (kind == 0) {
            // Switched off in the hierarchy.
            Activation::SetActive(registry, addListener(registry, glm::vec3(0.0f)), false);
        } else if (kind == 1) {
            // An entity with the component and no transform at all: it has nowhere to be.
            registry.emplace<AudioListenerComponent>(registry.create());
        } else {
            // A primary one that is not the first: the first primary listener wins, and a second one is not consulted.
            addListener(registry, glm::vec3(0.0f), 0.0f, false);
        }
        const entt::entity entity = addSource(registry, "generated:saw", true, glm::vec3(3.0f, 0.0f, 0.0f));
        registry.get<AudioSourceComponent>(entity).volume = 0.9f;
        const Heard heard = hear(registry, engine);
        CHECK_MSG(std::abs(heard.volume - expectedVolume) < 1e-5f && std::abs(heard.pan - expectedPan) < 1e-5f,
                  "listener kind " + std::to_string(kind) + " is skipped: volume " + std::to_string(heard.volume) + " pan " + std::to_string(heard.pan));
    }
}

static void testNoListenerFallbackUsesThePrimaryCamera() {
    // Two cameras, one primary, in both orders of creation (a pool is walked in an order a test should not depend on):
    // the primary one is where the source is heard from. The other is 30 away, so heard from it the source is far quieter.
    for (const bool primaryFirst : {true, false}) {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(4800));
        entt::registry registry;
        if (primaryFirst) {
            addCamera(registry, glm::vec3(10.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), true);
            addCamera(registry, glm::vec3(-20.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), false);
        } else {
            addCamera(registry, glm::vec3(-20.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), false);
            addCamera(registry, glm::vec3(10.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), true);
        }
        const entt::entity entity = addSource(registry, "generated:saw", true, glm::vec3(13.0f, 0.0f, 0.0f));
        registry.get<AudioSourceComponent>(entity).volume = 0.9f;
        const Heard heard = hear(registry, engine);
        CHECK_MSG(std::abs(heard.volume - 0.45f) < 1e-5f && std::abs(heard.pan - 1.0f) < 1e-5f,
                  std::string("heard from the primary camera (created ") + (primaryFirst ? "first" : "last") + "): volume " + std::to_string(heard.volume) +
                      " pan " + std::to_string(heard.pan));
    }

    // No camera and no listener at all: the origin, looking down -Z, as before.
    const Heard heard = [] {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(4800));
        entt::registry registry;
        const entt::entity entity = addSource(registry, "generated:saw", true, glm::vec3(3.0f, 0.0f, 0.0f));
        registry.get<AudioSourceComponent>(entity).volume = 0.9f;
        return hear(registry, engine);
    }();
    CHECK_MSG(std::abs(heard.volume - 0.45f) < 1e-5f && std::abs(heard.pan - 1.0f) < 1e-5f, "with nothing to listen from, the origin is");
}

static void testParentedSourceUsesItsWorldPosition() {
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:saw", sawClip(4800));
    entt::registry registry;
    addListener(registry, glm::vec3(0.0f));
    const entt::entity parent = registry.create();
    registry.emplace<TransformComponent>(parent).position = glm::vec3(20.0f, 0.0f, 0.0f);
    const entt::entity child = addSource(registry, "generated:saw", true, glm::vec3(3.0f, 0.0f, 0.0f));
    registry.emplace<HierarchyComponent>(child, parent);
    registry.get<AudioSourceComponent>(child).volume = 0.9f;
    TransformSystem::UpdateWorldTransforms(registry);

    // The child is at (23, 0, 0) in the world: 23 from the listener, on its right. Its LOCAL position is (3, 0, 0), which is
    // where the old code heard it from.
    const Heard heard = hear(registry, engine);
    CHECK_MSG(std::abs(heard.volume - 0.9f * 1.5f / 23.0f) < 1e-5f && std::abs(heard.pan - 1.0f) < 1e-5f,
              "a parented source is heard from where it is, 23 away and not 3: volume " + std::to_string(heard.volume) + " pan " + std::to_string(heard.pan));
}

// A source (and a listener) is heard from where it is NOW, not from where the last transform pass left it. AudioSystem::Update
// runs in the frame before the pass that resolves this frame's moves, so the resolved matrix is the previous frame's: a pooled
// one-shot placed and then switched on started with the volume and pan of its old place, and a source teleported in a frame
// was a frame behind a camera that is read live. The old code read the entity's own local position, which the tick had updated.
static void testASourceMovedAfterTheTransformPassIsHeardWhereItIsNow() {
    // (a) A pooled one-shot, resolved where it was parked (far away), then placed beside the listener and switched on: it
    // starts at the volume of where it IS (1 away: inside the reference distance, so as authored), not silent.
    {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(4800));
        entt::registry registry;
        addListener(registry, glm::vec3(0.0f));
        const entt::entity source = addSource(registry, "generated:saw", true, glm::vec3(100.0f, 0.0f, 0.0f));
        registry.get<AudioSourceComponent>(source).volume = 0.9f;
        registry.get<AudioSourceComponent>(source).isPlaying = false;
        TransformSystem::UpdateWorldTransforms(registry);   // the pass of the end of the last frame: it sees the source parked
        registry.get<TransformComponent>(source).position = glm::vec3(1.0f, 0.0f, 0.0f);
        registry.get<AudioSourceComponent>(source).isPlaying = true;
        const Heard heard = hear(registry, engine);
        CHECK_MSG(heard.playing && std::abs(heard.volume - 0.9f) < 1e-5f && std::abs(heard.pan - 1.0f) < 1e-5f,
                  "placed beside the listener after the pass, it starts at ITS volume and pan, not silent as where it was parked: volume " +
                      std::to_string(heard.volume) + " pan " + std::to_string(heard.pan));
    }
    // (b) The same the other way: resolved beside the listener, then sent far away before it starts. It must not start at
    // full volume for a frame (an attack the listener would hear as a blip).
    {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(4800));
        entt::registry registry;
        addListener(registry, glm::vec3(0.0f));
        const entt::entity source = addSource(registry, "generated:saw", true, glm::vec3(1.0f, 0.0f, 0.0f));
        registry.get<AudioSourceComponent>(source).volume = 0.9f;
        registry.get<AudioSourceComponent>(source).isPlaying = false;
        TransformSystem::UpdateWorldTransforms(registry);
        registry.get<TransformComponent>(source).position = glm::vec3(100.0f, 0.0f, 0.0f);
        registry.get<AudioSourceComponent>(source).isPlaying = true;
        const Heard heard = hear(registry, engine);
        CHECK_MSG(!heard.playing, "sent out of range after the pass it starts silent, not at the volume of where it was: " + std::to_string(heard.volume));
    }
    // (c) A voice that is already playing follows a move made after the pass too (the SetVoiceParameters path).
    {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(4800));
        entt::registry registry;
        addListener(registry, glm::vec3(0.0f));
        const entt::entity source = addSource(registry, "generated:saw", true, glm::vec3(10.0f, 0.0f, 0.0f));
        registry.get<AudioSourceComponent>(source).volume = 0.9f;
        TransformSystem::UpdateWorldTransforms(registry);
        size_t pumped = 0;
        const Heard first = hear(registry, engine, &pumped);
        CHECK_MSG(std::abs(first.volume - 0.9f * 1.5f / 10.0f) < 1e-5f, "a voice that is playing starts from where the source is: " + std::to_string(first.volume));
        registry.get<TransformComponent>(source).position = glm::vec3(3.0f, 0.0f, 0.0f);   // moved after the pass, and heard this frame
        const Heard moved = hear(registry, engine, &pumped, 200);
        CHECK_MSG(std::abs(moved.volume - 0.9f * 1.5f / 3.0f) < 1e-5f,
                  "and a move made after the pass is the target of the very Update that follows it, not the next one: " + std::to_string(moved.volume));
    }
    // (d) A child under a parent that moved after the pass is where the parent now carries it (23 away), not where the last pass
    // put it (the parent was 100 away).
    {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(4800));
        entt::registry registry;
        addListener(registry, glm::vec3(0.0f));
        const entt::entity parent = registry.create();
        registry.emplace<TransformComponent>(parent).position = glm::vec3(100.0f, 0.0f, 0.0f);
        const entt::entity child = addSource(registry, "generated:saw", true, glm::vec3(3.0f, 0.0f, 0.0f));
        registry.emplace<HierarchyComponent>(child, parent);
        registry.get<AudioSourceComponent>(child).volume = 0.9f;
        registry.get<AudioSourceComponent>(child).isPlaying = false;
        TransformSystem::UpdateWorldTransforms(registry);
        registry.get<TransformComponent>(parent).position = glm::vec3(20.0f, 0.0f, 0.0f);
        registry.get<AudioSourceComponent>(child).isPlaying = true;
        const Heard heard = hear(registry, engine);
        CHECK_MSG(std::abs(heard.volume - 0.9f * 1.5f / 23.0f) < 1e-5f && std::abs(heard.pan - 1.0f) < 1e-5f,
                  "a child of a parent moved after the pass is heard from (23, 0, 0): volume " + std::to_string(heard.volume));
    }
    // (e) The listener is the same: an AudioListener entity carried to the source after the pass hears it from there.
    {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(4800));
        entt::registry registry;
        const entt::entity listener = addListener(registry, glm::vec3(0.0f));
        const entt::entity source = addSource(registry, "generated:saw", true, glm::vec3(31.0f, 0.0f, 0.0f));
        registry.get<AudioSourceComponent>(source).volume = 0.9f;
        TransformSystem::UpdateWorldTransforms(registry);
        registry.get<TransformComponent>(listener).position = glm::vec3(30.0f, 0.0f, 0.0f);
        const Heard heard = hear(registry, engine);
        CHECK_MSG(std::abs(heard.volume - 0.9f) < 1e-5f && std::abs(heard.pan - 1.0f) < 1e-5f,
                  "a listener moved after the pass hears from where it is now, 1 from the source: volume " + std::to_string(heard.volume));
    }
    // (f) Both are the SAME pose however the entity got there: an unparented source's position is exactly its local position
    // (the old code's read, bit for bit), whether or not any pass has run.
    {
        const glm::vec3 where(7.25f, -0.5f, 3.125f);
        float volumes[2];
        float pans[2];
        for (int resolved = 0; resolved < 2; ++resolved) {
            AudioEngine engine(headless(48000));
            engine.AddClip("generated:saw", sawClip(4800));
            entt::registry registry;
            addListener(registry, glm::vec3(0.0f));
            const entt::entity source = addSource(registry, "generated:saw", true, where);
            registry.get<AudioSourceComponent>(source).volume = 0.9f;
            if (resolved) TransformSystem::UpdateWorldTransforms(registry);
            const Heard heard = hear(registry, engine);
            volumes[resolved] = heard.volume;
            pans[resolved] = heard.pan;
        }
        CHECK_MSG(volumes[0] == volumes[1] && pans[0] == pans[1], "resolved or not, an unparented source is heard from the same place, to the bit");
    }
}

static void testAnEditToALiveSourcesGroupLoopAndPriorityReachesItsVoice() {
    // The Inspector edits these on a component whose voice is already playing, and Update used to read them only when it started
    // the voice, so the edit did nothing until the source was switched off and on.
    // (a) Group: into a muted group the voice goes silent (by a crossfade, so it is still there after a moment), back out of
    // it, it is heard again, and a name that is no group is Sfx as it is for a new voice.
    {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(4800));
        engine.SetGroupGain(AudioGroups::Music, 0.0f);
        entt::registry registry;
        addListener(registry, glm::vec3(0.0f));
        const entt::entity source = addSource(registry, "generated:saw", true, glm::vec3(1.0f, 0.0f, 0.0f));
        size_t pumped = 0;
        CHECK_MSG(hear(registry, engine, &pumped).playing, "heard in Sfx");
        registry.get<AudioSourceComponent>(source).group = "Music";
        CHECK_MSG(!hear(registry, engine, &pumped, 300).playing, "edited to the muted Music group, the voice that is already playing goes quiet");
        CHECK_MSG(engine.IsVoicePlaying(registry.get<AudioSourceComponent>(source).voice), "and is still the same voice, playing on silently");
        registry.get<AudioSourceComponent>(source).group = "Sfx";
        CHECK_MSG(hear(registry, engine, &pumped, 300).playing, "edited back, it is heard again");
        registry.get<AudioSourceComponent>(source).group = "Music";
        hear(registry, engine, &pumped, 300);
        registry.get<AudioSourceComponent>(source).group = "NoSuchGroup";
        CHECK_MSG(hear(registry, engine, &pumped, 300).playing, "a name that is no group is Sfx, as for a voice that is started");
    }
    // (a2) The name that is no group is the SAME Sfx for a live voice as for a new one, to the gain: with Sfx at half, the voice
    // stays at half after every Update has re-read the name, where a fall to Master would bring it back to full.
    {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(4800));
        engine.SetGroupGain(AudioGroups::Sfx, 0.5f);
        entt::registry registry;
        addListener(registry, glm::vec3(0.0f));
        const entt::entity source = addSource(registry, "generated:saw", true, glm::vec3(1.0f, 0.0f, 0.0f));
        registry.get<AudioSourceComponent>(source).volume = 0.9f;
        registry.get<AudioSourceComponent>(source).group = "NoSuchGroup";
        size_t pumped = 0;
        const Heard started = hear(registry, engine, &pumped);
        const Heard later = hear(registry, engine, &pumped, 300);
        CHECK_MSG(std::abs(started.volume - 0.45f) < 1e-4f && std::abs(later.volume - 0.45f) < 1e-4f,
                  "a name that is no group is Sfx at its half gain, as started and 300 frames and an Update later: " + std::to_string(started.volume) + " then " +
                      std::to_string(later.volume));
    }
    // (b) Priority: what the cap ranks the voice by. A one-shot raised to 220 is not taken by a newcomer of 150; the control,
    // not raised, is.
    {
        const auto outcome = [](bool raise) {
            AudioEngine engine(headless(48000));
            engine.AddClip("generated:saw", sawClip(48000));
            engine.SetMaxVoices(1);
            entt::registry registry;
            addListener(registry, glm::vec3(0.0f));
            const entt::entity first = addSource(registry, "generated:saw", false, glm::vec3(1.0f, 0.0f, 0.0f));
            registry.get<AudioSourceComponent>(first).priority = 100;
            AudioSystem::Update(registry, engine, 0.016f);
            engine.PumpHeadless(10);
            if (raise) registry.get<AudioSourceComponent>(first).priority = 220;
            AudioSystem::Update(registry, engine, 0.016f);
            const entt::entity second = addSource(registry, "generated:saw", false, glm::vec3(1.0f, 0.0f, 0.0f));
            registry.get<AudioSourceComponent>(second).priority = 150;
            AudioSystem::Update(registry, engine, 0.016f);
            return std::make_pair(engine.GetStats().stolen, engine.GetStats().refused);
        };
        const auto control = outcome(false);
        const auto raised = outcome(true);
        CHECK_MSG(control.first == 1u && control.second == 0u, "control: the newcomer takes the place of the one at 100");
        CHECK_MSG(raised.first == 0u && raised.second == 1u, "after the edit to 220 the newcomer is the one refused");
    }
    // (c) Loop: a one-shot edited to loop goes on past the end of its clip, and a loop edited off ends at the end of it.
    {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(4800));
        entt::registry registry;
        addListener(registry, glm::vec3(0.0f));
        const entt::entity source = addSource(registry, "generated:saw", false, glm::vec3(1.0f, 0.0f, 0.0f));
        AudioSystem::Update(registry, engine, 0.016f);
        const AudioEngine::VoiceId voice = registry.get<AudioSourceComponent>(source).voice;
        CHECK_MSG(voice != AudioEngine::kInvalidVoice, "a one-shot starts");
        engine.PumpHeadless(1000);
        registry.get<AudioSourceComponent>(source).loop = true;
        AudioSystem::Update(registry, engine, 0.016f);
        engine.PumpHeadless(20000);
        AudioSystem::Update(registry, engine, 0.016f);
        CHECK_MSG(engine.IsVoicePlaying(voice) && registry.get<AudioSourceComponent>(source).voice == voice,
                  "edited to Loop, the same voice is still playing after four clip lengths");
        registry.get<AudioSourceComponent>(source).loop = false;
        AudioSystem::Update(registry, engine, 0.016f);
        engine.PumpHeadless(5000);
        CHECK_MSG(!engine.IsVoicePlaying(voice), "edited back off, it ends at the end of the clip it is in");
        AudioSystem::Update(registry, engine, 0.016f);
        CHECK_MSG(registry.get<AudioSourceComponent>(source).voice == AudioEngine::kInvalidVoice &&
                      !registry.get<AudioSourceComponent>(source).finishedFile.empty(),
                  "and the source has played through: it does not start again by itself");
    }
}

// The climb up a source's ancestors is bounded (the cost of a hierarchy no scene is built with, and what a cycle falls back on), and is
// the same chain the transform pass composes: a deep chain is composed from the nearest 256 entities, a cycle stops where it closes.
static void testTheClimbToASourcesAncestorsIsBounded() {
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:saw", sawClip(4800));
    entt::registry registry;
    addListener(registry, glm::vec3(0.0f));
    // 300 entities in a line, each one unit along x from its parent: the source is the last.
    entt::entity parent = entt::null;
    entt::entity last = entt::null;
    for (int i = 0; i < 300; ++i) {
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity).position = glm::vec3(1.0f, 0.0f, 0.0f);
        registry.emplace<HierarchyComponent>(entity).parent = parent;
        parent = entity;
        last = entity;
    }
    auto& source = registry.emplace<AudioSourceComponent>(last);
    source.soundFile = "generated:saw";
    source.loop = true;
    source.isPlaying = true;
    source.spatialBlend = 0.0f;   // not heard by distance: the pose is read from the listener test below
    // The pose AudioSystem reads for the source is not exposed; the listener's is, and goes through the same function.
    auto& listener = registry.emplace<AudioListenerComponent>(last);
    listener.isPrimary = true;
    const AudioListenerPose pose = AudioSystem::FindListener(registry);
    CHECK_MSG(pose.position.x == 256.0f, "composed from the nearest 256 entities of a 300-deep chain, not all 300 and not just one: x " + std::to_string(pose.position.x));

    // A cycle (a is b's parent and b is a's) stops where it closes: two transforms, not 256 of them.
    entt::registry loop;
    const entt::entity a = loop.create();
    const entt::entity b = loop.create();
    loop.emplace<TransformComponent>(a).position = glm::vec3(1.0f, 0.0f, 0.0f);
    loop.emplace<TransformComponent>(b).position = glm::vec3(10.0f, 0.0f, 0.0f);
    loop.emplace<HierarchyComponent>(a).parent = b;
    loop.emplace<HierarchyComponent>(b).parent = a;
    loop.emplace<AudioListenerComponent>(a).isPrimary = true;
    CHECK_MSG(AudioSystem::FindListener(loop).position.x == 11.0f, "a cycle is composed once round: x " + std::to_string(AudioSystem::FindListener(loop).position.x));
}

// A pose is composed the way the transform pass composes it, parent first, and an entity that holds only a resolved matrix keeps it.
static void testAPoseIsComposedParentFirstAndAMatrixOnlyEntityKeepsItsMatrix() {
    // A parent at (10, 0, 0) turned a quarter about +Y has its +x axis along -z: a child 3 along x of it is at (10, 0, -3). Composed
    // the other way round it would be at (13, 0, 0), which is the turn applied to nothing.
    entt::registry registry;
    const entt::entity parent = registry.create();
    registry.emplace<TransformComponent>(parent).position = glm::vec3(10.0f, 0.0f, 0.0f);
    registry.get<TransformComponent>(parent).rotation = glm::vec3(0.0f, 1.57079632679f, 0.0f);
    const entt::entity child = registry.create();
    registry.emplace<TransformComponent>(child).position = glm::vec3(3.0f, 0.0f, 0.0f);
    registry.emplace<HierarchyComponent>(child).parent = parent;
    registry.emplace<AudioListenerComponent>(child).isPrimary = true;
    const glm::vec3 position = AudioSystem::FindListener(registry).position;
    CHECK_MSG(std::abs(position.x - 10.0f) < 1e-4f && std::abs(position.y) < 1e-4f && std::abs(position.z + 3.0f) < 1e-4f,
              "the child of a turned parent is at (10, 0, -3): " + std::to_string(position.x) + ", " + std::to_string(position.y) + ", " + std::to_string(position.z));
    // And it is where the transform pass puts it a moment later.
    TransformSystem::UpdateWorldTransforms(registry);
    const glm::vec3 resolved = glm::vec3(TransformSystem::GetWorldMatrix(registry, child)[3]);
    CHECK_MSG(glm::length(resolved - position) < 1e-4f, "the pose is what the pass resolves: " + std::to_string(resolved.x) + ", " + std::to_string(resolved.z));

    // An entity with a resolved matrix and no transform of its own (made by something that places entities by matrix) is where
    // that matrix says, not at the origin.
    entt::registry matrixOnly;
    const entt::entity placed = matrixOnly.create();
    matrixOnly.emplace<WorldTransformComponent>(placed).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(5.0f, 0.0f, 0.0f));
    matrixOnly.emplace<AudioListenerComponent>(placed).isPrimary = true;
    CHECK_MSG(AudioSystem::FindListener(matrixOnly).position.x == 5.0f, "an entity with only a resolved matrix is heard from it: x " + std::to_string(AudioSystem::FindListener(matrixOnly).position.x));
}

// The climb stops where the transform pass stops it: at a parent that is null, is not an entity any more or has no transform of its own.
// What is above that parent is not composed (the pass does the same), and the pose is what the pass resolves a moment later.
static void testAPoseStopsWhereTheTransformPassStops() {
    const auto listenerAt = [](entt::registry& registry, entt::entity parent, glm::vec3 position) {
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity).position = position;
        registry.emplace<HierarchyComponent>(entity).parent = parent;
        registry.emplace<AudioListenerComponent>(entity).isPrimary = true;
        return entity;
    };
    const auto check = [](entt::registry& registry, entt::entity entity, float x, const char* what) {
        const float now = AudioSystem::FindListener(registry).position.x;
        TransformSystem::UpdateWorldTransforms(registry);
        const float resolved = TransformSystem::GetWorldMatrix(registry, entity)[3][0];
        CHECK_MSG(now == x && resolved == x, std::string(what) + ": heard at x " + std::to_string(now) + ", resolved at " + std::to_string(resolved) + ", wanted " + std::to_string(x));
    };
    {   // a hierarchy component whose parent is null: a root that carries the component
        entt::registry registry;
        const entt::entity entity = listenerAt(registry, entt::null, glm::vec3(4.0f, 0.0f, 0.0f));
        check(registry, entity, 4.0f, "a null parent");
    }
    {   // a parent that has been destroyed: its handle is not valid
        entt::registry registry;
        const entt::entity gone = registry.create();
        registry.emplace<TransformComponent>(gone).position = glm::vec3(100.0f, 0.0f, 0.0f);
        const entt::entity entity = listenerAt(registry, gone, glm::vec3(4.0f, 0.0f, 0.0f));
        registry.destroy(gone);
        check(registry, entity, 4.0f, "a parent that is gone");
    }
    {   // a parent that only groups (no transform): the climb stops at it, and what is above it is not part of the pose
        entt::registry registry;
        const entt::entity top = registry.create();
        registry.emplace<TransformComponent>(top).position = glm::vec3(100.0f, 0.0f, 0.0f);
        const entt::entity group = registry.create();
        registry.emplace<HierarchyComponent>(group).parent = top;
        const entt::entity entity = listenerAt(registry, group, glm::vec3(4.0f, 0.0f, 0.0f));
        check(registry, entity, 4.0f, "a parent with no transform");
    }
}

static void testPosesFallBackToTheLocalTransformAndAreNormalised() {
    // (a) No transform pass has run, so no WorldTransformComponent exists: the local transform is the pose. With the pass
    // it is the same numbers.
    auto build = [](bool resolve, float listenerScale, float yaw, entt::registry& registry, AudioEngine& engine) {
        engine.AddClip("generated:saw", sawClip(4800));
        const entt::entity listener = addListener(registry, glm::vec3(1.0f, 0.0f, -2.0f), yaw);
        registry.get<TransformComponent>(listener).scale = glm::vec3(listenerScale);
        const entt::entity entity = addSource(registry, "generated:saw", true, glm::vec3(4.0f, 1.0f, -3.0f));
        registry.get<AudioSourceComponent>(entity).volume = 0.9f;
        if (resolve) TransformSystem::UpdateWorldTransforms(registry);
    };
    Heard results[4];
    int i = 0;
    for (const bool resolve : {false, true}) {
        for (const float scale : {1.0f, 3.0f}) {
            AudioEngine engine(headless(48000));
            entt::registry registry;
            build(resolve, scale, 0.5f, registry, engine);
            results[i++] = hear(registry, engine);
        }
    }
    bool same = true;
    for (int k = 1; k < 4; ++k) same = same && std::abs(results[k].volume - results[0].volume) < 1e-5f && std::abs(results[k].pan - results[0].pan) < 1e-5f;
    // The listener is at (1, 0, -2) turned 0.5 rad about +Y (right = (cos, 0, -sin)); the source at (4, 1, -3).
    const glm::vec3 to(3.0f, 1.0f, -1.0f);
    const float d = glm::length(to);
    const float expectedPan = (to.x * std::cos(0.5f) + to.z * -std::sin(0.5f)) / d;
    CHECK_MSG(same && std::abs(results[0].pan - expectedPan) < 1e-5f && std::abs(results[0].volume - 0.9f * 1.5f / d) < 1e-5f,
              "scale 3 pans like scale 1, and the unresolved local transform like the resolved world one: pan " + std::to_string(results[0].pan) +
                  " vs " + std::to_string(expectedPan) + ", volume " + std::to_string(results[0].volume));

    // (b) A listener of no size at all has no axes: the default ones are used, and the answer is a number.
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:saw", sawClip(4800));
    entt::registry registry;
    const entt::entity listener = addListener(registry, glm::vec3(0.0f), 1.0f);
    registry.get<TransformComponent>(listener).scale = glm::vec3(0.0f);
    const entt::entity entity = addSource(registry, "generated:saw", true, glm::vec3(3.0f, 0.0f, 0.0f));
    registry.get<AudioSourceComponent>(entity).volume = 0.9f;
    TransformSystem::UpdateWorldTransforms(registry);
    const Heard flat = hear(registry, engine);
    CHECK_MSG(std::isfinite(flat.volume) && std::isfinite(flat.pan) && std::abs(flat.pan - 1.0f) < 1e-5f && std::abs(flat.volume - 0.45f) < 1e-5f,
              "a zero-scale listener is heard from with the default axes: volume " + std::to_string(flat.volume) + " pan " + std::to_string(flat.pan));
}

static void testSpatialBlendZeroIsUnattenuatedAndCentred() {
    // 30 away to the right: positional it is 1.5 / 30 = 0.05 of the volume, hard right.
    const Heard none = hearSourceAt(glm::vec3(30.0f, 0.0f, 0.0f), 0.0f);
    CHECK_MSG(std::abs(none.volume - 0.9f) < 1e-5f && std::abs(none.pan) < 1e-6f,
              "blend 0 is the source's own volume, centred, at any distance: volume " + std::to_string(none.volume) + " pan " + std::to_string(none.pan));
    const Heard half = hearSourceAt(glm::vec3(30.0f, 0.0f, 0.0f), 0.5f);
    CHECK_MSG(std::abs(half.volume - 0.9f * 0.525f) < 1e-5f && std::abs(half.pan - 0.5f) < 1e-5f,
              "blend 0.5 is the midpoint of the two: volume " + std::to_string(half.volume) + " pan " + std::to_string(half.pan));
    const Heard full = hearSourceAt(glm::vec3(30.0f, 0.0f, 0.0f), 1.0f);
    CHECK_MSG(std::abs(full.volume - 0.045f) < 1e-5f && std::abs(full.pan - 1.0f) < 1e-5f, "blend 1 is fully positional");
    // Far past the range, a blend of 0 still sounds: it is not positional at all.
    const Heard beyond = hearSourceAt(glm::vec3(500.0f, 0.0f, 0.0f), 0.0f);
    CHECK_MSG(std::abs(beyond.volume - 0.9f) < 1e-5f, "and a source out of range is as loud as it is authored when it is not positional");
}

static void testAttenuationIsContinuousAtMaxDistance() {
    const AudioListenerPose listener;   // the origin, facing -Z, +X to its right
    constexpr float ref = 2.0f;
    constexpr float max = 100.0f;
    const AudioRolloff models[] = {AudioRolloff::Inverse, AudioRolloff::Linear, AudioRolloff::Logarithmic, AudioRolloff::None};
    const char* const names[] = {"inverse", "linear", "logarithmic", "none"};
    // The untailed value of each model at reference, midpoint (51) and fadeStart (90), written out by hand here.
    const double atMid[] = {2.0 / 51.0, 0.5, 0.17212182861129988, 1.0};
    const double atFade[] = {2.0 / 90.0, 1.0 - 88.0 / 98.0, 0.026932488769016105, 1.0};

    for (int m = 0; m < 4; ++m) {
        const AudioRolloff model = models[m];
        auto gainAt = [&](float d, float factor = 1.0f) {
            return AudioSystem::ComputeSpatial(listener, glm::vec3(d, 0.0f, 0.0f), 1.0f, model, factor, ref, max).gain;
        };
        const std::string name = names[m];
        CHECK_MSG(gainAt(max) == 0.0f && gainAt(max + 5.0f) == 0.0f, name + ": exactly silent at maxDistance and past it");
        CHECK_MSG(gainAt(max - 1e-3f) >= 0.0f && gainAt(max - 1e-3f) < 1e-3f, name + ": a hair inside maxDistance is within 1e-3 of silent, not a jump: " + std::to_string(gainAt(max - 1e-3f)));
        CHECK_MSG(gainAt(0.0f) == 1.0f && gainAt(ref) == 1.0f, name + ": full inside the reference distance");
        CHECK_MSG(std::abs(gainAt(51.0f) - atMid[m]) < 1e-5 && std::abs(gainAt(90.0f) - atFade[m]) < 1e-5,
                  name + ": its closed form at the midpoint and at fadeStart: " + std::to_string(gainAt(51.0f)) + " and " + std::to_string(gainAt(90.0f)));
        // Halfway into the tail band the gain is half of what the model alone says.
        const double untailed95 = m == 0 ? 2.0 / 95.0 : m == 1 ? 1.0 - 93.0 / 98.0 : m == 2 ? 1.0 - std::log(1.0 + 93.0 / 2.0) / std::log(50.0) : 1.0;
        CHECK_MSG(std::abs(gainAt(95.0f) - 0.5 * untailed95) < 1e-5, name + ": halfway through the last tenth the gain is half of the model's: " + std::to_string(gainAt(95.0f)));
        // No jump anywhere: the step between samples 0.01 apart never exceeds what the steepest slope allows.
        float worst = 0.0f;
        float previous = gainAt(0.0f);
        bool nonIncreasing = true;
        for (int step = 1; step <= 11000; ++step) {
            const float g = gainAt(static_cast<float>(step) * 0.01f);
            worst = std::max(worst, std::abs(g - previous));
            nonIncreasing = nonIncreasing && g <= previous + 1e-6f;
            previous = g;
        }
        CHECK_MSG(worst < 0.01f && nonIncreasing, name + ": continuous and never louder farther away (largest step " + std::to_string(worst) + ")");
    }

    // The factor multiplies the distance past the reference: inverse at 10 with factor 2 is 2 / (2 + 2 * 8); linear with factor 2
    // reaches silence at the midpoint.
    const float inverseTwo = AudioSystem::ComputeSpatial(listener, glm::vec3(10.0f, 0.0f, 0.0f), 1.0f, AudioRolloff::Inverse, 2.0f, ref, max).gain;
    const float linearTwo = AudioSystem::ComputeSpatial(listener, glm::vec3(51.0f, 0.0f, 0.0f), 1.0f, AudioRolloff::Linear, 2.0f, ref, max).gain;
    const float inverseOne = AudioSystem::ComputeSpatial(listener, glm::vec3(10.0f, 0.0f, 0.0f), 1.0f, AudioRolloff::Inverse, 1.0f, ref, max).gain;
    CHECK_MSG(std::abs(inverseTwo - 2.0f / 18.0f) < 1e-6f && linearTwo == 0.0f && std::abs(inverseOne - 0.2f) < 1e-6f, "rolloffFactor scales the distance past the reference");

    // A reference distance past 0.9 * max: the tail band starts at the reference, and is still continuous there.
    const float edge = AudioSystem::ComputeSpatial(listener, glm::vec3(97.5f, 0.0f, 0.0f), 1.0f, AudioRolloff::Inverse, 1.0f, 95.0f, 100.0f).gain;
    CHECK_MSG(std::abs(edge - (95.0f / 97.5f) * 0.5f) < 1e-5f, "with the reference past 0.9 of the maximum the band runs from the reference");

    // The blend is a mix of the source's own volume (gain 1) and the attenuated one, and the pan follows it; blends out of
    // range are the nearest end and a NaN one is fully positional.
    auto spatial = [&](float blend) { return AudioSystem::ComputeSpatial(listener, glm::vec3(30.0f, 0.0f, 0.0f), blend, AudioRolloff::Inverse, 1.0f, 1.5f, 40.0f); };
    CHECK_MSG(spatial(0.0f).gain == 1.0f && spatial(0.0f).pan == 0.0f && spatial(5.0f).gain == spatial(1.0f).gain && spatial(-3.0f).gain == 1.0f &&
                  spatial(std::nanf("")).gain == spatial(1.0f).gain && std::abs(spatial(1.0f).gain - 0.05f) < 1e-6f && std::abs(spatial(0.25f).pan - 0.25f) < 1e-6f,
              "blend 0 is unity and centred, 1 is positional, out of range is clamped, NaN is positional");

    // Hostile numbers make silence, never a NaN: a position that is not a number, an infinity, a maximum that is not above the
    // reference.
    const float nan = std::nanf("");
    const float inf = std::numeric_limits<float>::infinity();
    bool finite = true;
    for (const glm::vec3 where : {glm::vec3(nan, 0.0f, 0.0f), glm::vec3(inf, 0.0f, 0.0f), glm::vec3(0.0f, -inf, 0.0f)}) {
        const AudioSpatialResult r = AudioSystem::ComputeSpatial(listener, where, 1.0f, AudioRolloff::Logarithmic, 1.0f, ref, max);
        finite = finite && std::isfinite(r.gain) && std::isfinite(r.pan) && r.gain == 0.0f && r.pan == 0.0f;
    }
    for (const AudioRolloff model : models) {
        const AudioSpatialResult r = AudioSystem::ComputeSpatial(listener, glm::vec3(3.0f, 0.0f, 0.0f), 1.0f, model, 1.0f, 5.0f, 1.0f);
        const AudioSpatialResult z = AudioSystem::ComputeSpatial(listener, glm::vec3(3.0f, 0.0f, 0.0f), 1.0f, model, 1.0f, 0.0f, 0.0f);
        finite = finite && std::isfinite(r.gain) && std::isfinite(z.gain) && r.gain >= 0.0f && r.gain <= 1.0f && z.gain >= 0.0f && z.gain <= 1.0f;
    }
    CHECK_MSG(finite, "no position or range makes a NaN or an infinite gain");
}

// A maximum distance at or below the reference distance, and numbers that are not numbers (S10 review). The Inspector lets
// Reference Distance go to 100 and Max Distance down to 1 on their own, and a scene file can hold 1e999, which parses to an
// infinity. The model promised a gain that is exactly 0 at maxDistance and continuous everywhere, and held neither: with the
// reference past the maximum it was full volume out to the reference and then 0 (the click the tail band exists to remove),
// and a linear or logarithmic model with an infinite factor and an infinite maximum divided infinity by infinity.
static void testARangeThatEndsBeforeItsReferenceFallsInsideItsMaximumAndNothingIsNotANumber() {
    const AudioListenerPose listener;
    const AudioRolloff models[] = {AudioRolloff::Inverse, AudioRolloff::Linear, AudioRolloff::Logarithmic, AudioRolloff::None};
    const char* const names[] = {"inverse", "linear", "logarithmic", "none"};
    const auto gainAt = [&](AudioRolloff model, float d, float reference, float maximum, float factor = 1.0f, float blend = 1.0f) {
        return AudioSystem::ComputeSpatial(listener, glm::vec3(d, 0.0f, 0.0f), blend, model, factor, reference, maximum).gain;
    };

    // (a) maxDistance is where the sound is silent: a reference at or past it is read as 0.9 of it, so the fall is inside the
    // range the author gave, continuous, and exactly 0 at the maximum. (Reference 50 and 10 are what the sliders allow.)
    for (int m = 0; m < 4; ++m) {
        for (const float reference : {50.0f, 10.0f}) {
            const std::string name = std::string(names[m]) + " with reference " + std::to_string(static_cast<int>(reference)) + " and maximum 10";
            CHECK_MSG(gainAt(models[m], 0.0f, reference, 10.0f) == 1.0f && gainAt(models[m], 8.9f, reference, 10.0f) == 1.0f,
                      name + ": full volume inside 0.9 of the maximum");
            CHECK_MSG(gainAt(models[m], 10.0f, reference, 10.0f) == 0.0f && gainAt(models[m], 30.0f, reference, 10.0f) == 0.0f,
                      name + ": exactly silent at the maximum and past it, not loud out to the reference");
            float worst = 0.0f;
            float previous = gainAt(models[m], 0.0f, reference, 10.0f);
            bool nonIncreasing = true;
            for (int step = 1; step <= 1500; ++step) {
                const float g = gainAt(models[m], static_cast<float>(step) * 0.01f, reference, 10.0f);
                worst = std::max(worst, std::abs(g - previous));
                nonIncreasing = nonIncreasing && g <= previous + 1e-6f;
                previous = g;
            }
            CHECK_MSG(worst < 0.05f && nonIncreasing, name + ": no step anywhere (largest " + std::to_string(worst) + ") and never louder farther away");
        }
    }
    // The band halfway: the None model is 1 before it, so its half way is exactly one half of the way from 0.9 to 1 of the maximum.
    CHECK_MSG(std::abs(gainAt(AudioRolloff::None, 9.5f, 50.0f, 10.0f) - 0.5f) < 1e-5f, "the last tenth is the straight line to 0 at the maximum");
    // A maximum that is NOT above anything (0, as an unset one reads) is still silence beyond the reference distance: that case has
    // no range to fall in.
    CHECK_MSG(gainAt(AudioRolloff::Inverse, 1.0f, 1.5f, 0.0f) == 1.0f && gainAt(AudioRolloff::Inverse, 2.0f, 1.5f, 0.0f) == 0.0f,
              "a maximum of 0 is silence beyond the reference distance, as before");
    // And a source whose range is as it always was (the reference well inside the maximum) is exactly what it was.
    CHECK_MSG(std::abs(gainAt(AudioRolloff::Inverse, 30.0f, 1.5f, 40.0f) - 0.05f) < 1e-6f, "an ordinary range is untouched: 1.5 / 30");

    // (b) No combination of zero, one, infinity and NaN in the range, the factor, the distance or the blend gives a gain or a pan
    // that is not a number between its bounds.
    const float nan = std::nanf("");
    const float inf = std::numeric_limits<float>::infinity();
    const float odd[] = {0.0f, 1.0f, 7.0f, 1e30f, inf, -inf, nan, -3.0f};
    bool allNumbers = true;
    std::string firstBad;
    for (int m = 0; m < 4; ++m) {
        for (const float reference : odd) for (const float maximum : odd) for (const float factor : odd) for (const float d : odd) {
            const AudioSpatialResult r = AudioSystem::ComputeSpatial(listener, glm::vec3(d, 0.0f, 0.0f), 0.5f, models[m], factor, reference, maximum);
            const bool ok = std::isfinite(r.gain) && r.gain >= 0.0f && r.gain <= 1.0f && std::isfinite(r.pan) && std::abs(r.pan) <= 1.0f;
            if (!ok && allNumbers) {
                allNumbers = false;
                firstBad = std::string(names[m]) + " ref " + std::to_string(reference) + " max " + std::to_string(maximum) + " factor " +
                           std::to_string(factor) + " d " + std::to_string(d) + " -> gain " + std::to_string(r.gain);
            }
        }
    }
    CHECK_MSG(allNumbers, "every model, with every mix of zero, one, seven, 1e30, both infinities, NaN and a negative number for the range, the factor and the distance, "
                          "gives a gain in [0, 1] and a pan in [-1, 1]; first bad: " + firstBad);
    // An infinite factor is no distance at all: silent past the reference, and the blend still lets the source's own volume through.
    CHECK_MSG(gainAt(AudioRolloff::Linear, 5.0f, 1.5f, inf, inf) == 0.0f && std::abs(gainAt(AudioRolloff::Logarithmic, 5.0f, 1.5f, inf, inf, 0.5f) - 0.5f) < 1e-6f,
              "an infinite factor with an infinite maximum is silence past the reference (not a NaN), and at blend 0.5 the unattenuated half is left");
}

static void testPlanarListenerIgnoresDepth() {
    // A 2D game: the sprites are at z = 0 and the camera, with its listener, is 10 in front of them.
    auto planar = [](ListenerSpace space, glm::vec3 listenerAt, float yaw, glm::vec3 sourceAt) {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(4800));
        entt::registry registry;
        const entt::entity listener = addListener(registry, listenerAt, yaw);
        registry.get<AudioListenerComponent>(listener).space = space;
        const entt::entity entity = addSource(registry, "generated:saw", true, sourceAt);
        registry.get<AudioSourceComponent>(entity).volume = 0.9f;
        return hear(registry, engine);
    };
    // At its own x and y, a source is at full volume however far in front of it the listener is; heard in 3D it is 10 away.
    const Heard onTop = planar(ListenerSpace::PlaneXY, glm::vec3(0.0f, 0.0f, 10.0f), 0.0f, glm::vec3(0.0f));
    const Heard onTop3d = planar(ListenerSpace::Spatial3D, glm::vec3(0.0f, 0.0f, 10.0f), 0.0f, glm::vec3(0.0f));
    CHECK_MSG(std::abs(onTop.volume - 0.9f) < 1e-5f && std::abs(onTop.pan) < 1e-6f, "a planar listener 10 in front hears a source at its own x and y at full volume: " + std::to_string(onTop.volume));
    CHECK_MSG(std::abs(onTop3d.volume - 0.9f * 1.5f / 10.0f) < 1e-5f, "a 3D listener there hears it from 10 away, as before: " + std::to_string(onTop3d.volume));

    // Off to the side the distance is the one in the plane, and the pan is the direction in it.
    const Heard side = planar(ListenerSpace::PlaneXY, glm::vec3(0.0f, 0.0f, 10.0f), 0.0f, glm::vec3(3.0f, 4.0f, 0.0f));
    CHECK_MSG(std::abs(side.volume - 0.9f * 1.5f / 5.0f) < 1e-5f && std::abs(side.pan - 0.6f) < 1e-5f, "in the plane: distance 5, pan 3/5: " + std::to_string(side.volume) + " " + std::to_string(side.pan));

    // The ground plane of a top-down game: y is the depth.
    const Heard ground = planar(ListenerSpace::PlaneXZ, glm::vec3(0.0f, 10.0f, 0.0f), 0.0f, glm::vec3(3.0f, 0.0f, 4.0f));
    CHECK_MSG(std::abs(ground.volume - 0.9f * 1.5f / 5.0f) < 1e-5f && std::abs(ground.pan - 0.6f) < 1e-5f, "XZ drops y: " + std::to_string(ground.volume) + " " + std::to_string(ground.pan));

    // A listener turned so that its right axis lies across the plane has no right in it: the default axis is used and the
    // answer is a number (turned a quarter turn about +Y, its right is -Z, which is straight into an XY plane).
    const Heard across = planar(ListenerSpace::PlaneXY, glm::vec3(0.0f, 0.0f, 10.0f), 1.57079632679f, glm::vec3(3.0f, 0.0f, 0.0f));
    CHECK_MSG(std::isfinite(across.pan) && std::abs(across.pan - 1.0f) < 1e-5f && std::abs(across.volume - 0.45f) < 1e-5f, "an axis across the plane is the default axis: " + std::to_string(across.pan));
}

// ---- S10: the cases the mutation sweep asked for ---------------------------------------------------------------
//
// Each is a defect that no earlier case failed (docs/planning/2026-12-12-s10-mutants/README.md names it by id).

// With no listener the pose is the primary camera's, all three of position, right and forward (the model reads the first two; the pose says all three).
static void testTheCameraFallbackPoseIsThePrimaryCamerasWholePose() {
    entt::registry registry;
    const AudioListenerPose nothing = AudioSystem::FindListener(registry);
    CHECK_MSG(glm::length(nothing.position) < 1e-6f && nothing.space == ListenerSpace::Spatial3D, "no listener and no camera: the origin, in 3D");

    const entt::entity other = addCamera(registry, glm::vec3(9.0f, 9.0f, 9.0f), glm::vec3(0.0f, 1.0f, 0.0f), false);
    const entt::entity primary = addCamera(registry, glm::vec3(1.0f, 2.0f, 3.0f), glm::vec3(0.0f, 0.0f, 1.0f), true);
    (void)other;
    registry.get<CameraComponent>(primary).front = glm::vec3(1.0f, 0.0f, 0.0f);
    const AudioListenerPose pose = AudioSystem::FindListener(registry);
    CHECK_MSG(glm::length(pose.position - glm::vec3(1.0f, 2.0f, 3.0f)) < 1e-6f && glm::length(pose.right - glm::vec3(0.0f, 0.0f, 1.0f)) < 1e-6f &&
                  glm::length(pose.forward - glm::vec3(1.0f, 0.0f, 0.0f)) < 1e-6f && pose.space == ListenerSpace::Spatial3D,
              "the primary camera's position, right and front, and not the other camera's");
}

// The default listener's pose is where it is, normalised, and faces -Z of ITS OWN frame: this reads the whole pose.
static void testAListenersPoseIsItsWorldPositionAndNormalisedAxes() {
    const float yaw = 0.5f;
    entt::registry registry;
    const entt::entity listener = addListener(registry, glm::vec3(1.0f, 2.0f, -3.0f), yaw);
    registry.get<TransformComponent>(listener).scale = glm::vec3(3.0f);
    registry.get<AudioListenerComponent>(listener).space = ListenerSpace::PlaneXZ;
    TransformSystem::UpdateWorldTransforms(registry);
    const AudioListenerPose pose = AudioSystem::FindListener(registry);
    // A turn of `yaw` about +Y takes +X to (cos, 0, -sin) and -Z to (-sin, 0, -cos).
    const glm::vec3 right(std::cos(yaw), 0.0f, -std::sin(yaw));
    const glm::vec3 forward(-std::sin(yaw), 0.0f, -std::cos(yaw));
    CHECK_MSG(glm::length(pose.position - glm::vec3(1.0f, 2.0f, -3.0f)) < 1e-6f && glm::length(pose.right - right) < 1e-5f &&
                  glm::length(pose.forward - forward) < 1e-5f && pose.space == ListenerSpace::PlaneXZ,
              "the pose is the listener's position, its right and its forward as unit axes (scale 3 does not stretch them), and its space");

    // A listener that is a child of a moved parent is where its WORLD matrix puts it.
    entt::registry nested;
    const entt::entity parent = nested.create();
    nested.emplace<TransformComponent>(parent).position = glm::vec3(20.0f, 0.0f, 0.0f);
    const entt::entity child = addListener(nested, glm::vec3(3.0f, 0.0f, 0.0f));
    nested.emplace<HierarchyComponent>(child, parent);
    TransformSystem::UpdateWorldTransforms(nested);
    CHECK_MSG(glm::length(AudioSystem::FindListener(nested).position - glm::vec3(23.0f, 0.0f, 0.0f)) < 1e-6f,
              "a listener under a moved parent is heard from where it is in the world (23), not from its local position (3)");
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:saw", sawClip(4800));
    const entt::entity entity = addSource(nested, "generated:saw", true, glm::vec3(26.0f, 0.0f, 0.0f));
    nested.get<AudioSourceComponent>(entity).volume = 0.9f;
    const Heard heard = hear(nested, engine);
    CHECK_MSG(std::abs(heard.volume - 0.45f) < 1e-5f && std::abs(heard.pan - 1.0f) < 1e-5f, "so a source 3 to its right is at 1.5 / 3 of its volume: " + std::to_string(heard.volume));
}

static void testTheModelsEdgesAreDefinedNumbers() {
    const AudioListenerPose listener;
    const float nan = std::nanf("");

    // A factor above one drives the linear model below zero: the attenuation is clamped to silence BEFORE it is mixed with the
    // source's own volume, so a half-positional source falls to its unattenuated half and not to a smaller number.
    const AudioSpatialResult over = AudioSystem::ComputeSpatial(listener, glm::vec3(80.4f, 0.0f, 0.0f), 0.5f, AudioRolloff::Linear, 3.0f, 2.0f, 100.0f);
    CHECK_MSG(std::abs(over.gain - 0.5f) < 1e-6f, "blend 0.5, linear at factor 3: 1 - 0.5 + 0.5 * 0, not below it: " + std::to_string(over.gain));

    // Inside the reference distance a large factor does not attenuate (the inverse formula goes negative there).
    bool inside = true;
    for (const float d : {0.0f, 0.1f, 1.0f, 1.5f}) {
        for (const AudioRolloff model : {AudioRolloff::Inverse, AudioRolloff::Linear, AudioRolloff::Logarithmic, AudioRolloff::None}) {
            inside = inside && AudioSystem::ComputeSpatial(listener, glm::vec3(d, 0.0f, 0.0f), 1.0f, model, 10.0f, 1.5f, 40.0f).gain == 1.0f;
        }
    }
    CHECK_MSG(inside, "inside the reference distance every model is at full volume, whatever the factor");

    // A planar XZ listener whose right axis lies in the XY plane has none in the ground plane: the default axis is used; a
    // tilted one is projected.
    AudioListenerPose ground;
    ground.space = ListenerSpace::PlaneXZ;
    ground.right = glm::vec3(0.0f, 1.0f, 0.0f);
    CHECK_MSG(std::abs(AudioSystem::ComputeSpatial(ground, glm::vec3(3.0f, 7.0f, 4.0f), 1.0f, AudioRolloff::None, 1.0f, 1.5f, 40.0f).pan - 0.6f) < 1e-6f,
              "an XZ listener with no right axis in the ground plane pans by the default one");
    ground.right = glm::vec3(0.6f, 0.8f, 0.0f);
    CHECK_MSG(std::abs(AudioSystem::ComputeSpatial(ground, glm::vec3(3.0f, 7.0f, 4.0f), 1.0f, AudioRolloff::None, 1.0f, 1.5f, 40.0f).pan - 0.6f) < 1e-6f,
              "and a tilted one is projected into the plane and normalised (0.6, 0.8, 0) -> (1, 0, 0)");

    // A reference distance of zero (or less, or not a number) is a tiny one, not a division by zero.
    bool finite = true;
    for (const AudioRolloff model : {AudioRolloff::Inverse, AudioRolloff::Linear, AudioRolloff::Logarithmic, AudioRolloff::None}) {
        for (const float reference : {0.0f, -5.0f, nan}) {
            const AudioSpatialResult r = AudioSystem::ComputeSpatial(listener, glm::vec3(3.0f, 0.0f, 0.0f), 1.0f, model, 1.0f, reference, 100.0f);
            finite = finite && std::isfinite(r.gain) && r.gain >= 0.0f && r.gain <= 1.0f;
        }
    }
    CHECK_MSG(finite, "a reference distance of zero, below zero or NaN makes a gain that is a number between 0 and 1 for every model");

    // A negative factor is no attenuation (a factor of zero), a NaN one is the default factor of one, a NaN maximum is silence
    // beyond the reference distance.
    const auto gain = [&](float d, float factor, float reference, float maximum) {
        return AudioSystem::ComputeSpatial(listener, glm::vec3(d, 0.0f, 0.0f), 1.0f, AudioRolloff::Inverse, factor, reference, maximum).gain;
    };
    CHECK_MSG(gain(10.0f, -1.0f, 2.0f, 100.0f) == 1.0f, "a negative rolloff factor is zero: the source does not get quieter with distance");
    CHECK_MSG(std::abs(gain(10.0f, nan, 2.0f, 100.0f) - 0.2f) < 1e-6f, "a NaN rolloff factor is the default factor, 2 / (2 + 8)");
    CHECK_MSG(gain(10.0f, 1.0f, 2.0f, nan) == 0.0f && gain(1.0f, 1.0f, 2.0f, nan) == 1.0f, "a NaN maximum distance is silence beyond the reference distance and full volume inside it");
}

// The source component's own rolloff model and factor reach the model.
static void testAComponentSourcesRolloffAndFactorAreUsed() {
    const auto heardAt = [](float d, AudioRolloff rolloff, float factor) {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:saw", sawClip(4800));
        entt::registry registry;
        addListener(registry, glm::vec3(0.0f));
        const entt::entity entity = addSource(registry, "generated:saw", true, glm::vec3(d, 0.0f, 0.0f));
        auto& source = registry.get<AudioSourceComponent>(entity);
        source.volume = 0.9f;
        source.rolloff = rolloff;
        source.rolloffFactor = factor;
        return hear(registry, engine);
    };
    // The default reference distance is 1.5 and the maximum 40, so 20 is below the tail band (36).
    CHECK_MSG(std::abs(heardAt(20.0f, AudioRolloff::Inverse, 1.0f).volume - 0.9f * 1.5f / 20.0f) < 1e-5f, "the default is the inverse model at factor 1");
    CHECK_MSG(std::abs(heardAt(20.0f, AudioRolloff::None, 1.0f).volume - 0.9f) < 1e-5f, "a source with no rolloff is as loud 20 away as it is authored");
    CHECK_MSG(std::abs(heardAt(20.0f, AudioRolloff::Linear, 1.0f).volume - 0.9f * (1.0f - 18.5f / 38.5f)) < 1e-5f, "a linear one falls on a straight line to the maximum");
    CHECK_MSG(std::abs(heardAt(10.0f, AudioRolloff::Inverse, 3.0f).volume - 0.9f * 1.5f / (1.5f + 3.0f * 8.5f)) < 1e-5f, "and a factor of 3 triples the distance past the reference");
}

// The engine's edges: a headless engine asked for no rate, a stall, and a refusal that must leave nothing behind.
static void testTheHeadlessEngineDefaultsAClampsAStallAndRemembersNoRefusal() {
    {
        AudioEngineOptions options;
        options.headless = true;
        options.sampleRate = 0;
        AudioEngine engine(options);
        CHECK_MSG(engine.SampleRate() == 48000u, "a headless engine asked for no rate runs at 48 kHz");
    }
    {
        AudioEngine engine(headless(48000));
        CHECK_MSG(engine.PumpHeadlessFor(100.0) == 480000u && engine.HeadlessFramesPumped() == 480000u,
                  "a stall of 100 seconds renders ten (480000 frames at 48 kHz), not all of it");
        CHECK_MSG(engine.PumpHeadlessFor(std::nan("")) == 0u && engine.PumpHeadlessFor(-1.0) == 0u && engine.PumpHeadlessFor(0.0) == 0u, "and a NaN, a negative and a zero delta render nothing");
    }
    {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:long", sawClip(48000));
        engine.SetMaxVoices(1);
        AudioPlayParams important;
        important.priority = 200;
        AudioPlayParams minor;
        minor.priority = 10;
        AudioPlayStatus status = AudioPlayStatus::Started;
        const AudioEngine::VoiceId held = engine.Play("generated:long", important, &status);
        const AudioEngine::VoiceId refused = engine.Play("generated:long", minor, &status);
        CHECK_MSG(held != AudioEngine::kInvalidVoice && refused == AudioEngine::kInvalidVoice && status == AudioPlayStatus::Refused, "a one-shot that loses the cap is refused");
        CHECK_MSG(engine.PathOf(AudioEngine::kInvalidVoice).empty() && engine.ReapFinishedVoices() == 0u,
                  "and the refusal registered no voice: nothing is reaped, and the invalid id has no path");
    }
}

// A one-shot source whose file was changed on the very frame its voice ended plays the new file.
static void testASourcePointedAtAnotherFileAsItsVoiceEndsPlaysTheNewOne() {
    constexpr size_t N = 480;
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:one", sawClip(N));
    engine.AddClip("generated:two", sawClip(N));
    entt::registry registry;
    const entt::entity entity = addSource(registry, "generated:one", false);
    auto& source = registry.get<AudioSourceComponent>(entity);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK(source.voice != AudioEngine::kInvalidVoice);
    engine.PumpHeadless(N);                      // the voice has rendered its last frame; nothing has reaped it
    source.soundFile = "generated:two";          // and the file is changed before the frame in which it is noticed
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice != AudioEngine::kInvalidVoice && engine.PathOf(source.voice) == "generated:two",
              "the file that played was the first one, so the second is not 'already played': it plays");
}

// The wait of a refused loop counts down by the frame's time and by nothing else.
static void testTheRetryWaitOfARefusedLoopDoesNotGrowOnABackwardsFrame() {
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:loop", sawClip(4800));
    entt::registry registry;
    const entt::entity entity = addSource(registry, "generated:loop", true);
    auto& source = registry.get<AudioSourceComponent>(entity);
    source.retryAfter = 0.25f;
    AudioSystem::Update(registry, engine, -1.0f);
    CHECK_MSG(source.retryAfter == 0.25f && source.voice == AudioEngine::kInvalidVoice, "a negative frame time does not lengthen the wait");
    AudioSystem::Update(registry, engine, std::nanf(""));
    CHECK_MSG(source.retryAfter == 0.25f, "and a NaN one does not shorten it");
    AudioSystem::Update(registry, engine, 0.1f);
    CHECK_MSG(std::abs(source.retryAfter - 0.15f) < 1e-6f, "a frame of 0.1 s takes 0.1 s off it");
}

// A source that is switched off forgets that it was told to wait: switched on again it asks at once.
static void testASourceSwitchedOffForgetsItsRetryWait() {
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:loop", sawClip(4800));
    entt::registry registry;
    const entt::entity entity = addSource(registry, "generated:loop", true);
    auto& source = registry.get<AudioSourceComponent>(entity);
    source.retryAfter = 5.0f;
    source.isPlaying = false;
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.retryAfter == 0.0f && source.voice == AudioEngine::kInvalidVoice, "a source told not to play has no wait left");
    source.isPlaying = true;
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice != AudioEngine::kInvalidVoice && engine.IsVoicePlaying(source.voice), "and switched on again it starts on that frame, not five seconds later");
}

// The pitch a source authored is the pitch its voice STARTS with: read after one Update (no SetVoiceParameters has run yet), by how fast the clip is used up.
static void testAComponentSourcesPitchIsStartedWith() {
    const size_t frames = 4800;   // 0.1 s at 48 kHz
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:short", sawClip(frames));
    entt::registry registry;
    const entt::entity fast = addSource(registry, "generated:short", false);
    const entt::entity normal = addSource(registry, "generated:short", false);
    registry.get<AudioSourceComponent>(fast).pitch = 2.0f;
    AudioSystem::Update(registry, engine, 0.016f);
    const AudioEngine::VoiceId fastVoice = registry.get<AudioSourceComponent>(fast).voice;
    const AudioEngine::VoiceId normalVoice = registry.get<AudioSourceComponent>(normal).voice;
    CHECK(fastVoice != AudioEngine::kInvalidVoice && normalVoice != AudioEngine::kInvalidVoice);
    engine.PumpHeadless(2600);   // 2600 output frames use 5200 clip frames at pitch 2 (over the 4800), 2600 at pitch 1 (under)
    CHECK_MSG(!engine.IsVoicePlaying(fastVoice), "at pitch 2 the clip is used up in half the time");
    CHECK_MSG(engine.IsVoicePlaying(normalVoice), "and at pitch 1 it is not");
}

// The four-argument Play every game calls (path, loop, volume, pitch) hands its pitch to the voice it starts: read by how fast a 4800-frame clip is used up.
static void testTheLegacyPlayStartsAVoiceAtItsPitch() {
    AudioEngine engine(headless(48000));
    engine.AddClip("generated:short", sawClip(4800));
    const AudioEngine::VoiceId fast = engine.Play("generated:short", false, 1.0f, 2.0f);
    const AudioEngine::VoiceId normal = engine.Play("generated:short", false, 1.0f, 1.0f);
    CHECK(fast != AudioEngine::kInvalidVoice && normal != AudioEngine::kInvalidVoice);
    engine.PumpHeadless(2600);
    CHECK_MSG(!engine.IsVoicePlaying(fast), "pitch 2 uses 5200 clip frames in 2600 output frames: over");
    CHECK_MSG(engine.IsVoicePlaying(normal), "pitch 1 uses 2600 of 4800: still playing");
}

// What the engine says in the log, read from the log's own ring: that it has no device, and (once, at the end) that the cap acted.
static size_t countLogLines(const std::string& category, const std::string& startsWith) {
    size_t count = 0;
    for (const auto& entry : Log::Snapshot()) {
        if (entry.category == category && entry.message.rfind(startsWith, 0) == 0) ++count;
    }
    return count;
}

// Card HK17, step 2: the duck rule through the engine, on a headless one.
static void testTheEnginesDuckRuleTurnsTheMusicDownForSpeech() {
    AudioEngine engine(headless(48000));
    AudioClip level = sawClip(48000);
    for (size_t i = 0; i < 48000; ++i) {
        const int16_t value = 8192;   // 0.25 of full scale
        std::memcpy(level.pcm.data() + i * sizeof(int16_t), &value, sizeof(value));
    }
    engine.AddClip("generated:level", level);
    AudioDuckRule rule;
    rule.sidechain = AudioGroups::Voice;
    rule.target = AudioGroups::Music;
    rule.gain = 0.5f;
    rule.attackSeconds = 0.01f;
    rule.holdSeconds = 0.0f;
    rule.releaseSeconds = 0.01f;
    CHECK(!engine.GetDuck(0).has_value());
    CHECK(engine.SetDuck(0, rule));
    CHECK(engine.GetDuck(0).has_value() && engine.GetDuck(0)->gain == 0.5f);
    CHECK(!engine.SetDuck(AudioDuckLimits::kRules, rule));

    AudioPlayParams music;
    music.group = AudioGroups::Music;
    music.loop = true;
    AudioPlayParams speech;
    speech.group = AudioGroups::Voice;
    speech.loop = true;
    engine.Play("generated:level", music);
    const AudioEngine::VoiceId line = engine.Play("generated:level", speech);
    std::vector<float> out(2048 * 2, 0.0f);
    engine.PumpHeadless(2048, out.data());
    const float side = 0.25f * std::sqrt(0.5f);
    CHECK_MSG(std::abs(out[2047 * 2] - (side * 0.5f + side)) < 1e-5f, "ducked under the line, got " + std::to_string(out[2047 * 2]));
    engine.Stop(line);
    engine.PumpHeadless(2048, out.data());
    CHECK_MSG(std::abs(out[2047 * 2] - side) < 1e-6f, "and back after it");
    CHECK(engine.GetGroupGain(AudioGroups::Music) == 1.0f);
    engine.ClearDuck(0);
    CHECK(!engine.GetDuck(0).has_value());
}

// Whether any line of the engine's own category holds `text`.
static bool logHas(const std::string& text) {
    for (const auto& entry : Log::Snapshot()) {
        if (entry.category == "AudioEngine" && entry.message.find(text) != std::string::npos) return true;
    }
    return false;
}

// Card HK17, step 1: what the final stage cuts, read through the engine and said at the end of a run.
static void testTheEngineCountsWhatItCutsAndSaysSoOnce() {
    AudioStats none;
    CHECK_MSG(DescribeClipping(none).empty(), "a run that never cut a sample says nothing");
    AudioStats busy;
    busy.peakVoices = 40;
    busy.peakBeforeClamp = 0.99f;
    CHECK_MSG(DescribeClipping(busy).empty(), "and a loud one that stayed under full scale says nothing either");
    AudioStats cut;
    cut.clippedSamples = 33;
    cut.peakBeforeClamp = 1.5f;
    const std::string line = DescribeClipping(cut);
    CHECK_MSG(line.find("33") != std::string::npos && line.find("1.5") != std::string::npos, "it names the count and the peak: " + line);
    AudioStats limited;
    limited.limitedFrames = 12;
    limited.maxReductionDb = 3.5f;
    const std::string turned = DescribeClipping(limited);
    CHECK_MSG(turned.find("12") != std::string::npos && turned.find("3.5") != std::string::npos, "the limiter's work is said too: " + turned);
    CHECK_MSG(turned.find("cut") == std::string::npos, "and a limiter that left nothing to cut does not speak of cuts: " + turned);
    AudioStats broken;
    broken.nanSamples = 7;
    CHECK_MSG(DescribeClipping(broken).find("7") != std::string::npos, "a mix that held only NaN is worth saying too");

    AudioClip loud = sawClip(480);
    for (size_t i = 0; i < 480; ++i) {
        const int16_t value = 24000;
        std::memcpy(loud.pcm.data() + i * sizeof(int16_t), &value, sizeof(value));
    }
    Log::Clear();
    {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:loud", loud);
        for (int i = 0; i < 3; ++i) CHECK(engine.Play("generated:loud", false, 1.0f, 1.0f) != AudioEngine::kInvalidVoice);
        std::vector<float> out(480 * 2, 0.0f);
        engine.PumpHeadless(480, out.data());
        const AudioStats stats = engine.GetStats();
        // Three of 24000/32768 at the centre's 1/sqrt(2): about 1.55 a side, on every frame of both channels.
        CHECK_EQ(stats.clippedSamples, uint64_t{960});
        CHECK_MSG(stats.peakBeforeClamp > 1.5f && stats.peakBeforeClamp < 1.6f, "peak " + std::to_string(stats.peakBeforeClamp));
        CHECK_MSG(!logHas("960"), "nothing is said while the engine runs");
    }
    CHECK_MSG(logHas("960"), "and when it is torn down the count is logged");

    Log::Clear();
    {
        AudioEngine engine(headless(48000));
        engine.AddClip("generated:quiet", sawClip(480));
        engine.Play("generated:quiet", false, 0.5f, 1.0f);
        engine.PumpHeadless(480);
    }
    CHECK_MSG(!logHas("full scale"), "an engine that never cut a sample says nothing about it");
}

// Card HK17, step 3: the limiter through the engine, on a headless one.
static void testTheEnginesLimiterTurnsDownWhatWouldBeCut() {
    AudioClip loud = sawClip(480);
    for (size_t i = 0; i < 480; ++i) {
        const int16_t value = 24000;
        std::memcpy(loud.pcm.data() + i * sizeof(int16_t), &value, sizeof(value));
    }
    Log::Clear();
    {
        AudioEngine engine(headless(48000));
        CHECK(!engine.GetLimiter().enabled && engine.GetLimiter().ceiling == 1.0f);
        AudioLimiterSettings settings;
        settings.enabled = true;
        CHECK(engine.SetLimiter(settings));
        CHECK(engine.GetLimiter().enabled);
        engine.AddClip("generated:loud", loud);
        for (int i = 0; i < 3; ++i) engine.Play("generated:loud", false, 1.0f, 1.0f);
        std::vector<float> out(480 * 2, 0.0f);
        engine.PumpHeadless(480, out.data());
        bool within = true;
        for (const float x : out) within = within && x <= 1.0f && x >= -1.0f;
        CHECK(within && out[0] > 0.999f);
        const AudioStats stats = engine.GetStats();
        CHECK_MSG(stats.clippedSamples == 0 && stats.limitedFrames == 480, "turned down on every frame, cut on none");
    }
    CHECK_MSG(logHas("limiter"), "and the end of the run says the limiter worked");
}

static void testTheEngineSaysInTheLogThatItHasNoDeviceAndWhenTheCapActed() {
    Log::Clear();
    {
        AudioEngine quiet(headless(48000));
        CHECK_EQ(countLogLines("AudioEngine", "headless (no device)."), size_t{1});
        quiet.AddClip("generated:one", sawClip(4800));
        (void)quiet.Play("generated:one", loopParams(0.5f, 128));
    }
    CHECK_MSG(countLogLines("AudioEngine", "The voice cap acted") == 0, "an engine the cap never acted in says nothing about it");

    Log::Clear();
    {
        AudioEngine busy(headless(48000));
        busy.AddClip("generated:one", sawClip(4800));
        busy.SetMaxVoices(1);
        AudioPlayParams oneShot;
        oneShot.priority = 128;
        (void)busy.Play("generated:one", oneShot);
        busy.PumpHeadless(64);
        (void)busy.Play("generated:one", oneShot);   // takes the first one's place
        CHECK_MSG(countLogLines("AudioEngine", "The voice cap acted") == 0, "it is said once, when the engine ends, not each time");
    }
    CHECK_MSG(countLogLines("AudioEngine", "The voice cap acted: 1 one-shot(s) taken from") == 1, "an engine the cap acted in says so once, with the numbers, as it ends");
    Log::Clear();
}

// PumpHeadless and PumpHeadlessFor are the headless engine's alone: a device engine's mixer is pulled by its own thread, and a caller that pumps it
// as well would be a second puller. Whatever this machine's default engine is (a device, or none), it must answer 0 and render nothing.
static void testPumpingIsForTheHeadlessEngineOnly() {
    AudioEngine device;   // the platform's own backend: ALSA here, XAudio2, AAudio or CoreAudio elsewhere
    CHECK_MSG(!device.IsHeadless(), "a default engine is not headless");
    float out[16];
    for (float& f : out) f = 0.5f;
    CHECK_EQ(device.PumpHeadless(8, out), size_t{0});
    CHECK_MSG(out[0] == 0.5f && out[15] == 0.5f, "and writes nothing into the caller's buffer");
    CHECK_EQ(device.PumpHeadlessFor(0.01), size_t{0});
    CHECK_EQ(device.HeadlessFramesPumped(), uint64_t{0});

    AudioEngine headlessEngine(headless(48000));
    CHECK_EQ(headlessEngine.PumpHeadless(0), size_t{0});
    CHECK_EQ(headlessEngine.PumpHeadless(8), size_t{8});
    CHECK_EQ(headlessEngine.PumpHeadlessFor(0.001), size_t{48});
    CHECK_EQ(headlessEngine.HeadlessFramesPumped(), uint64_t{56});
}

// ---- MUFFLING (HK18) -------------------------------------------------------------------------------------------------------------------

namespace {

// A square at half the sample rate, the sound a low-pass takes out most: 16-bit mono.
AudioClip buzzClip(size_t frames) {
    AudioClip clip;
    clip.channels = 1;
    clip.sampleRate = 48000;
    clip.bitsPerSample = 16;
    clip.pcm.resize(frames * sizeof(int16_t));
    for (size_t i = 0; i < frames; ++i) {
        const int16_t v = i % 2 == 0 ? int16_t{16000} : int16_t{-16000};
        std::memcpy(clip.pcm.data() + i * sizeof(int16_t), &v, sizeof(v));
    }
    return clip;
}

std::vector<float> pumpStereo(AudioEngine& engine, size_t frames) {
    std::vector<float> out(frames * 2);
    engine.PumpHeadless(frames, out.data());
    return out;
}

double rmsOf(const std::vector<float>& samples) {
    double sum = 0.0;
    for (const float v : samples) sum += static_cast<double>(v) * v;
    return samples.empty() ? 0.0 : std::sqrt(sum / static_cast<double>(samples.size()));
}

} // namespace

static void testTheDistanceRuleClosesTheCutoffFromTheReferenceToTheMaximum() {
    const AudioListenerPose listener;   // the origin, looking down -Z, in 3D
    const auto cutoff = [&](float distance, float atMax, float blend = 1.0f, AudioRolloff rolloff = AudioRolloff::Inverse, float reference = 2.0f,
                            float maximum = 40.0f) {
        return AudioSystem::ComputeSpatial(listener, glm::vec3(distance, 0.0f, 0.0f), blend, rolloff, 1.0f, reference, maximum, atMax).lowPassHz;
    };
    const auto near = [](float got, double want) { return std::abs(static_cast<double>(got) - want) <= want * 1e-4; };
    CHECK_EQ(cutoff(0.0f, 400.0f), 0.0f);
    CHECK_EQ(cutoff(2.0f, 400.0f), 0.0f);
    // Halfway between the reference and the maximum is halfway in OCTAVES: the geometric mean of the open cutoff and the authored one.
    CHECK_MSG(near(cutoff(21.0f, 400.0f), 20000.0 * std::sqrt(400.0 / 20000.0)), "halfway: " + std::to_string(cutoff(21.0f, 400.0f)));
    CHECK_MSG(near(cutoff(40.0f, 400.0f), 400.0), "at the maximum, the authored cutoff");
    CHECK_MSG(near(cutoff(500.0f, 400.0f), 400.0), "and no lower beyond it");
    float last = 20001.0f;
    bool falling = true;
    for (int i = 1; i <= 80; ++i) {
        const float value = cutoff(2.0f + static_cast<float>(i) * 38.0f / 80.0f, 400.0f);
        falling = falling && value > 0.0f && value < last;
        last = value;
    }
    CHECK_MSG(falling, "the cutoff only closes as the source walks away");
    // The curve is distance and nothing else: the gain's model does not move it.
    CHECK_EQ(cutoff(10.0f, 400.0f, 1.0f, AudioRolloff::None), cutoff(10.0f, 400.0f));
    CHECK_EQ(cutoff(10.0f, 400.0f, 1.0f, AudioRolloff::Linear), cutoff(10.0f, 400.0f));
    // A source that is partly positional is partly muffled, and one that is not is not.
    CHECK_EQ(cutoff(40.0f, 400.0f, 0.0f), 0.0f);
    CHECK_MSG(near(cutoff(40.0f, 400.0f, 0.5f), 20000.0 * std::sqrt(400.0 / 20000.0)), "half blend is half the octaves");
    // Off: no authored cutoff, or one that is not below the open one.
    for (const float off : {0.0f, -10.0f, std::nanf(""), 20000.0f, 50000.0f}) CHECK_EQ(cutoff(40.0f, off), 0.0f);
    CHECK_MSG(near(cutoff(40.0f, 1.0f), 20.0), "an authored cutoff below 20 Hz is 20 Hz");
    // The same range the gain uses: a reference past the maximum is read as 0.9 of it.
    CHECK_EQ(cutoff(36.0f, 400.0f, 1.0f, AudioRolloff::Inverse, 60.0f), 0.0f);
    CHECK_MSG(near(cutoff(38.0f, 400.0f, 1.0f, AudioRolloff::Inverse, 60.0f), 20000.0 * std::sqrt(400.0 / 20000.0)), "and halfway from there");
    // No range at all (a maximum of 0) is silence beyond the reference, and no filter; so is a source nowhere.
    CHECK_EQ(cutoff(10.0f, 400.0f, 1.0f, AudioRolloff::Inverse, 2.0f, 0.0f), 0.0f);
    CHECK_EQ(AudioSystem::ComputeSpatial(listener, glm::vec3(std::nanf("")), 1.0f, AudioRolloff::Inverse, 1.0f, 2.0f, 40.0f, 400.0f).lowPassHz, 0.0f);
    AudioListenerPose flat;
    flat.space = ListenerSpace::PlaneXY;
    CHECK_EQ(AudioSystem::ComputeSpatial(flat, glm::vec3(1.0f, 0.0f, 500.0f), 1.0f, AudioRolloff::Inverse, 1.0f, 2.0f, 40.0f, 400.0f).lowPassHz, 0.0f);
    // A call that names no cutoff (a positional one-shot) has none.
    CHECK_EQ(AudioSystem::ComputeSpatial(listener, glm::vec3(30.0f, 0.0f, 0.0f), 1.0f, AudioRolloff::Inverse, 1.0f, 2.0f, 40.0f).lowPassHz, 0.0f);
}

static void testAVoiceIsMuffledThroughTheEngine() {
    AudioEngine engine(headless());
    AudioEngine reference(headless());
    CHECK(engine.AddClip("generated:buzz", buzzClip(48000)) != nullptr);
    CHECK(reference.AddClip("generated:buzz", buzzClip(48000)) != nullptr);
    AudioPlayParams params = loopParams();
    reference.Play("generated:buzz", params);
    params.lowPassHz = 400.0f;
    const auto voice = engine.Play("generated:buzz", params);
    const auto both = [&](size_t frames) { return std::make_pair(pumpStereo(engine, frames), pumpStereo(reference, frames)); };
    both(200);   // past the decay from the sample the filter started at
    auto [muffled, dry] = both(1000);
    CHECK_MSG(rmsOf(muffled) < 0.1 * rmsOf(dry), "from the first block: " + std::to_string(rmsOf(muffled)) + " against " + std::to_string(rmsOf(dry)));
    // Opened again, it is the dry voice once the ramp has landed.
    engine.SetVoiceLowPass(voice, 0.0f);
    both(128);
    auto [opened, again] = both(200);
    CHECK_MSG(opened == again, "a cutoff of 0 opens the voice");
    // And closed again (the engine remembers what the voice was last told, and must not take this for no change).
    engine.SetVoiceLowPass(voice, 400.0f);
    both(128);
    CHECK_MSG(rmsOf(pumpStereo(engine, 500)) < 0.1 * rmsOf(pumpStereo(reference, 500)), "and closes it again");
    engine.SetVoiceLowPass(voice, std::nanf(""));
    engine.SetVoiceLowPass(AudioEngine::kInvalidVoice, 100.0f);
    both(128);
    CHECK_MSG(rmsOf(pumpStereo(engine, 500)) < 0.1 * rmsOf(pumpStereo(reference, 500)), "a NaN and no voice change nothing");
}

static void testASourceWalkingAwayIsMuffled() {
    // Two engines and two scenes that differ only in the source's lowPassAtMaxHz.
    struct World {
        AudioEngine engine{headless()};
        entt::registry registry;
        entt::entity source{entt::null};
        AudioSourceComponent& component() { return registry.get<AudioSourceComponent>(source); }
        void moveTo(float x) { registry.get<TransformComponent>(source).position = glm::vec3(x, 0.0f, 0.0f); }
        // An Update, the ramps (volume, pan and cutoff, 128 frames), then what is heard.
        std::vector<float> heard() {
            AudioSystem::Update(registry, engine, 0.016f);
            engine.PumpHeadless(256);
            return pumpStereo(engine, 400);
        }
    };
    const auto build = [](World& world, float atMax, float x) {
        world.engine.AddClip("generated:buzz", buzzClip(48000));
        addListener(world.registry, glm::vec3(0.0f));
        world.source = addSource(world.registry, "generated:buzz", true, glm::vec3(x, 0.0f, 0.0f));
        world.component().lowPassAtMaxHz = atMax;
    };
    World muffled, plain;
    build(muffled, 400.0f, 1.0f);
    build(plain, 0.0f, 1.0f);
    CHECK_MSG(muffled.heard() == plain.heard(), "at the reference distance the rule is open");
    muffled.moveTo(30.0f);
    plain.moveTo(30.0f);
    const std::vector<float> far = muffled.heard();
    const std::vector<float> farDry = plain.heard();
    CHECK_MSG(rmsOf(far) < 0.2 * rmsOf(farDry) && rmsOf(farDry) > 0.0,
              "far away it is muffled: " + std::to_string(rmsOf(far)) + " against " + std::to_string(rmsOf(farDry)));
    muffled.moveTo(1.0f);
    plain.moveTo(1.0f);
    CHECK_MSG(muffled.heard() == plain.heard(), "walking back opens it again");
    // The rule taken off a sounding source opens it.
    muffled.moveTo(30.0f);
    plain.moveTo(30.0f);
    muffled.heard();
    plain.heard();
    muffled.component().lowPassAtMaxHz = 0.0f;
    CHECK_MSG(muffled.heard() == plain.heard(), "a source whose rule is removed is open");
    // With the field at 0 the system leaves the voice's filter alone, so a game's own cutoff on a source's voice stays.
    muffled.engine.SetVoiceLowPass(muffled.component().voice, 200.0f);
    const std::vector<float> mine = muffled.heard();
    const std::vector<float> still = muffled.heard();
    const std::vector<float> dryNow = plain.heard();
    plain.heard();
    CHECK_MSG(rmsOf(mine) < 0.2 * rmsOf(dryNow) && rmsOf(still) < 0.2 * rmsOf(dryNow), "a game's cutoff is not undone by the source");

    // A source that starts far away is muffled from its first frame, not from the next Update.
    World born, bornDry;
    build(born, 400.0f, 30.0f);
    build(bornDry, 0.0f, 30.0f);
    AudioSystem::Update(born.registry, born.engine, 0.016f);
    AudioSystem::Update(bornDry.registry, bornDry.engine, 0.016f);
    born.engine.PumpHeadless(150);   // past the decay from the sample the filter started at
    bornDry.engine.PumpHeadless(150);
    CHECK_MSG(rmsOf(pumpStereo(born.engine, 100)) < 0.2 * rmsOf(pumpStereo(bornDry.engine, 100)), "without a second Update");
}

static void runTests() {
    testHeadlessEngineMixesAndFinishesWithoutADevice();
    testPlayParamsStartAVoiceWithItsPanAndGroup();
    testHeadlessAutoPumpCarriesTheFraction();
    testPlayStatusSaysWhyItRefused();
    testTheLegacyPlayOfALoopTakesPriority192();
    testLoopingMusicIsDemotedNotKilledByTheCap();
    testTheCapActivityHasOneSentence();
    testANonLoopingSourcePlaysOnce();
    testARefusedLoopingSourceRetriesAndIsNotMarkedFailedToLoad();
    testAStolenOneShotComponentIsOverNotRestarted();
    testAComponentSourcePlaysInItsGroupAtItsPriority();
    testNoListenerFallsBackToTheCameraAsToday();
    testListenerIsThePrimaryAudioListenerNotTheFirstCamera();
    testAListenerThatCannotHearIsSkipped();
    testNoListenerFallbackUsesThePrimaryCamera();
    testParentedSourceUsesItsWorldPosition();
    testASourceMovedAfterTheTransformPassIsHeardWhereItIsNow();
    testAnEditToALiveSourcesGroupLoopAndPriorityReachesItsVoice();
    testTheClimbToASourcesAncestorsIsBounded();
    testAPoseIsComposedParentFirstAndAMatrixOnlyEntityKeepsItsMatrix();
    testAPoseStopsWhereTheTransformPassStops();
    testPosesFallBackToTheLocalTransformAndAreNormalised();
    testSpatialBlendZeroIsUnattenuatedAndCentred();
    testAttenuationIsContinuousAtMaxDistance();
    testARangeThatEndsBeforeItsReferenceFallsInsideItsMaximumAndNothingIsNotANumber();
    testPlanarListenerIgnoresDepth();
    testAListenersPoseIsItsWorldPositionAndNormalisedAxes();
    testTheModelsEdgesAreDefinedNumbers();
    testAComponentSourcesRolloffAndFactorAreUsed();
    testTheHeadlessEngineDefaultsAClampsAStallAndRemembersNoRefusal();
    testASourcePointedAtAnotherFileAsItsVoiceEndsPlaysTheNewOne();
    testTheRetryWaitOfARefusedLoopDoesNotGrowOnABackwardsFrame();
    testTheCameraFallbackPoseIsThePrimaryCamerasWholePose();
    testASourceSwitchedOffForgetsItsRetryWait();
    testAComponentSourcesPitchIsStartedWith();
    testTheEngineSaysInTheLogThatItHasNoDeviceAndWhenTheCapActed();
    testTheEngineCountsWhatItCutsAndSaysSoOnce();
    testTheEnginesDuckRuleTurnsTheMusicDownForSpeech();
    testTheEnginesLimiterTurnsDownWhatWouldBeCut();
    testPumpingIsForTheHeadlessEngineOnly();
    testTheLegacyPlayStartsAVoiceAtItsPitch();
    testTheDistanceRuleClosesTheCutoffFromTheReferenceToTheMaximum();
    testAVoiceIsMuffledThroughTheEngine();
    testASourceWalkingAwayIsMuffled();
}

// The floor is the count: 319 before HK18, 353 with its muffling cases.
TEST_MAIN("test_audiospatial", 353)

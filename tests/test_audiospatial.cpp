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
}

TEST_MAIN("test_audiospatial", 135)

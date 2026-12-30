// Tests for the sound decoders behind the audio system.
//
// The engine previously linked no audio library and AudioSystem discarded every
// volume it computed, so there was nothing to test. These cover the decode path
// and, importantly, that malformed input is rejected rather than fed to the
// audio device as garbage.

#include "TestHarness.hpp"
#include "core/AudioEngine.hpp"
#include "core/AudioSystem.hpp"
#include "core/Components.hpp"

#include <entt/entt.hpp>
#include "core/AudioClip.hpp"
#include "core/AudioMixer.hpp"
#include "core/AudioReadout.hpp"
#include "core/AudioStream.hpp"
#include "core/AssetPrefetch.hpp"
#include "core/AudioClipInfo.hpp"
#include "core/FlacDecode.hpp"
#include "core/Mp3Decode.hpp"
#include "AudioFixtures.hpp"
#include "AudioStreamFixtures.hpp"
#include "Mp3Fixtures.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <exception>
#include <functional>
#include <filesystem>
#include <initializer_list>
#include <iterator>
#include <string>
#include <vector>

#if defined(__GLIBC__)
#include <malloc.h>   // mallopt(M_PERTURB): see testADamagedOggCommentHeaderIsRefusedAndNeverCrashes
#endif

using namespace Supersonic;

namespace {

void writeU16(std::ofstream& f, uint16_t v) {
    const char b[2] = { static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF) };
    f.write(b, 2);
}

void writeU32(std::ofstream& f, uint32_t v) {
    const char b[4] = {
        static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF),
        static_cast<char>((v >> 16) & 0xFF), static_cast<char>((v >> 24) & 0xFF)
    };
    f.write(b, 4);
}

// Writes a valid mono 16-bit PCM WAV, optionally with a junk chunk before
// "data" to prove the reader walks the chunk list instead of assuming the
// canonical 44-byte header.
void writeWav(const std::string& path, uint32_t frames, bool withExtraChunk) {
    std::ofstream f(path, std::ios::binary);
    const uint16_t channels = 1;
    const uint32_t rate = 22050;
    const uint16_t bits = 16;
    const uint32_t dataBytes = frames * channels * (bits / 8);
    const uint32_t extraBytes = withExtraChunk ? 10u : 0u;
    const uint32_t extraTotal = withExtraChunk ? (8u + extraBytes) : 0u;

    f.write("RIFF", 4);
    writeU32(f, 36 + extraTotal + dataBytes);
    f.write("WAVE", 4);

    f.write("fmt ", 4);
    writeU32(f, 16);
    writeU16(f, 1);            // PCM
    writeU16(f, channels);
    writeU32(f, rate);
    writeU32(f, rate * channels * (bits / 8));
    writeU16(f, static_cast<uint16_t>(channels * (bits / 8)));
    writeU16(f, bits);

    if (withExtraChunk) {
        f.write("LIST", 4);
        writeU32(f, extraBytes);
        for (uint32_t i = 0; i < extraBytes; ++i) f.put('x');
    }

    f.write("data", 4);
    writeU32(f, dataBytes);
    for (uint32_t i = 0; i < frames; ++i) writeU16(f, static_cast<uint16_t>(i * 7));
}

// A headless engine (a mixer with no device, pumped by hand) at `rate`, which a test sets to its clip's so the step is exactly 1.0.
AudioEngineOptions headlessEngine(uint32_t rate = 48000) {
    AudioEngineOptions options;
    options.headless = true;
    options.sampleRate = rate;
    return options;
}

} // namespace

static void testLoadsValidWav() {
    const std::string path = "test_audio_tmp.wav";
    writeWav(path, 22050, false);

    AudioClip clip;
    std::string error;
    const bool ok = AudioClip::LoadWav(path, clip, error);
    std::remove(path.c_str());

    CHECK_MSG(ok, error);
    CHECK_EQ(clip.channels, uint16_t{1});
    CHECK_EQ(clip.sampleRate, uint32_t{22050});
    CHECK_EQ(clip.bitsPerSample, uint16_t{16});
    CHECK(clip.valid());
    CHECK_NEAR(clip.durationSeconds(), 1.0f);
}

static void testSkipsUnknownChunks() {
    const std::string path = "test_audio_chunks_tmp.wav";
    writeWav(path, 1000, true);

    AudioClip clip;
    std::string error;
    const bool ok = AudioClip::LoadWav(path, clip, error);
    std::remove(path.c_str());

    CHECK_MSG(ok, "a LIST chunk before data must not defeat the reader: " + error);
    CHECK_EQ(clip.pcm.size(), size_t{2000});
}

static void testRejectsNonRiff() {
    const std::string path = "test_audio_bad_tmp.wav";
    {
        std::ofstream f(path, std::ios::binary);
        f << "this is definitely not a wave file, not even close at all";
    }

    AudioClip clip;
    std::string error;
    const bool ok = AudioClip::LoadWav(path, clip, error);
    std::remove(path.c_str());

    CHECK_MSG(!ok, "a non-RIFF file must be rejected");
    CHECK_MSG(!error.empty(), "failures must explain themselves");
    CHECK(!clip.valid());
}

static void testRejectsTruncatedFile() {
    const std::string path = "test_audio_trunc_tmp.wav";
    {
        std::ofstream f(path, std::ios::binary);
        f.write("RIFF", 4);
    }

    AudioClip clip;
    std::string error;
    const bool ok = AudioClip::LoadWav(path, clip, error);
    std::remove(path.c_str());

    CHECK_MSG(!ok, "a truncated file must be rejected, not read out of bounds");
}

static void testRejectsCompressedFormat() {
    // Format tag 0x0011 is IMA ADPCM. Handing compressed bytes to the device as
    // if they were PCM produces noise at best.
    const std::string path = "test_audio_adpcm_tmp.wav";
    {
        std::ofstream f(path, std::ios::binary);
        f.write("RIFF", 4); writeU32(f, 44); f.write("WAVE", 4);
        f.write("fmt ", 4); writeU32(f, 16);
        writeU16(f, 0x0011); writeU16(f, 1); writeU32(f, 22050);
        writeU32(f, 22050); writeU16(f, 2); writeU16(f, 16);
        f.write("data", 4); writeU32(f, 4);
        writeU32(f, 0);
    }

    AudioClip clip;
    std::string error;
    const bool ok = AudioClip::LoadWav(path, clip, error);
    std::remove(path.c_str());

    CHECK_MSG(!ok, "an unsupported compressed format must be rejected");
}

static void testRejectsMissingDataChunk() {
    const std::string path = "test_audio_nodata_tmp.wav";
    {
        std::ofstream f(path, std::ios::binary);
        f.write("RIFF", 4); writeU32(f, 36); f.write("WAVE", 4);
        f.write("fmt ", 4); writeU32(f, 16);
        writeU16(f, 1); writeU16(f, 1); writeU32(f, 22050);
        writeU32(f, 44100); writeU16(f, 2); writeU16(f, 16);
        // no data chunk, padded so the file is long enough to be considered
        for (int i = 0; i < 8; ++i) f.put('\0');
    }

    AudioClip clip;
    std::string error;
    const bool ok = AudioClip::LoadWav(path, clip, error);
    std::remove(path.c_str());

    CHECK_MSG(!ok, "a file with no samples must be rejected");
}

static void testMissingFileFails() {
    AudioClip clip;
    std::string error;
    CHECK(!AudioClip::LoadWav("no_such_audio_31337.wav", clip, error));
}

static void testShippedAmbientClipIsUsable() {
    // The repository ships assets/audio/ambient.wav; if it is present it must
    // decode, because the default scene references it.
    AudioClip clip;
    std::string error;
    if (AudioClip::LoadWav("assets/audio/ambient.wav", clip, error)) {
        CHECK(clip.valid());
        CHECK_MSG(clip.sampleRate >= 8000, "sample rate should be sane");
        CHECK_MSG(clip.durationSeconds() > 0.1f, "clip should have real length");
    } else {
        std::printf("  note: assets/audio/ambient.wav not reachable from the test cwd (%s)\n",
                    error.c_str());
    }
}

// --- Hot reloading a clip ---------------------------------------------------
//
// The dangerous one. A voice reads the clip's sample buffer directly, from an
// audio thread, so "drop the cache entry and let it reload" - which is what
// textures, meshes, materials and rigs all do - is a use-after-free here.

static void testUnloadClipMakesTheNextLoadReadDiskAgain() {
    const std::string path = "test_audio_reload_tmp.wav";
    writeWav(path, 22050, false);

    AudioEngine engine;
    const AudioClip* first = engine.LoadClip(path);
    CHECK_MSG(first != nullptr && first->valid(), "the clip must load");
    const size_t firstBytes = first ? first->pcm.size() : 0;

    // Edited on disk. Without unloading, the cache answers and the new file is
    // never opened - which is the bug, and it has to be visible here or the
    // test below proves nothing.
    writeWav(path, 1000, false);
    const AudioClip* cached = engine.LoadClip(path);
    CHECK_EQ(cached ? cached->pcm.size() : 0, firstBytes);

    CHECK_MSG(engine.UnloadClip(path), "unloading a cached clip must report that it was there");

    const AudioClip* reloaded = engine.LoadClip(path);
    CHECK_MSG(reloaded && reloaded->pcm.size() == 1000 * 2,
              "after unloading, the next load must read the file that is there now");

    std::remove(path.c_str());
}

static void testReloadClipLetsASourceThatGaveUpTryAgain() {
    // A source that could not load its file stops trying, or a typo costs a
    // disk hit every frame for the rest of the session. Somebody fixing the
    // file is exactly the event that has to undo that.
    const std::string path = "test_audio_retry_tmp.wav";

    AudioEngine engine;
    entt::registry registry;
    const auto entity = registry.create();
    auto& source = registry.emplace<AudioSourceComponent>(entity);
    source.soundFile = path;
    source.failedToLoad = true;

    writeWav(path, 4410, false);
    const size_t interrupted = AudioSystem::ReloadClip(registry, engine, path);

    CHECK_EQ(interrupted, size_t{0});
    CHECK_MSG(!registry.get<AudioSourceComponent>(entity).failedToLoad,
              "a fixed file must let the source try again");

    std::remove(path.c_str());
}

static void testReloadClipStopsTheVoiceReadingTheOldSamples() {
    // On a HEADLESS engine (a mixer with no device, pumped by hand), so the voice exists on every machine and the
    // checks are counted. They used to be guarded by "if Play returned a voice", which on a machine with no sound
    // card - every CI runner - was never: a clip dropped under a live voice was then not tested at all.
    const std::string path = "test_audio_voice_tmp.wav";
    writeWav(path, 22050, false);

    AudioEngine engine(headlessEngine());
    entt::registry registry;
    const auto entity = registry.create();
    auto& source = registry.emplace<AudioSourceComponent>(entity);
    source.soundFile = path;
    source.voice = engine.Play(path, true, 1.0f, 1.0f);

    CHECK_MSG(source.voice != AudioEngine::kInvalidVoice, "a headless engine starts the voice");
    const AudioEngine::VoiceId started = source.voice;
    CHECK_MSG(engine.IsVoicePlaying(started), "and it is playing before the clip is reloaded");

    const size_t interrupted = AudioSystem::ReloadClip(registry, engine, path);

    CHECK_EQ(interrupted, size_t{1});
    CHECK_MSG(registry.get<AudioSourceComponent>(entity).voice == AudioEngine::kInvalidVoice,
              "the handle must be cleared, or a looping source never restarts and goes silent");
    CHECK_MSG(!engine.IsVoicePlaying(started), "and the stopped voice must really be gone");

    std::remove(path.c_str());
}

static void testAVoiceIsFoundByWhatItPlaysNotByWhatItsSourceNamesNow() {
    // The trap. Update starts a voice and never looks at soundFile again, so
    // pointing a LOOPING source at another file leaves the old voice running.
    // Asking the components which of them use this path would miss it - and
    // that voice is the one reading the memory about to be freed.
    const std::string path = "test_audio_moved_tmp.wav";
    writeWav(path, 22050, false);

    AudioEngine engine(headlessEngine());
    const AudioEngine::VoiceId voice = engine.Play(path, true, 1.0f, 1.0f);

    CHECK_MSG(voice != AudioEngine::kInvalidVoice, "a headless engine starts the voice");
    const auto stopped = engine.StopVoicesUsing(path);
    CHECK_MSG(stopped.size() == 1 && stopped[0] == voice,
              "the engine must find a voice by the clip it is reading");
    CHECK_MSG(engine.StopVoicesUsing(path).empty(), "and stopping it must be idempotent");

    std::remove(path.c_str());
}

static void testALoopingSourceFollowsAChangedSoundFile() {
    // Update STARTS a voice and then never looks at soundFile again, so
    // changing the file on a looping source did nothing at all - not an error,
    // not silence, just the old sound continuing - until somebody toggled
    // Playing off and on. A non-looping source hid it, because its voice ends
    // and the next one reads the new name.
    const std::string first = "test_audio_swap_a_tmp.wav";
    const std::string second = "test_audio_swap_b_tmp.wav";
    writeWav(first, 22050, false);
    writeWav(second, 4410, false);

    AudioEngine engine(headlessEngine());
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& source = registry.emplace<AudioSourceComponent>(entity);
    source.soundFile = first;
    source.loop = true;
    source.isPlaying = true;

    AudioSystem::Update(registry, engine, 0.016f);

    CHECK_MSG(registry.get<AudioSourceComponent>(entity).voice != AudioEngine::kInvalidVoice,
              "the source starts a voice on a headless engine");
    CHECK_MSG(engine.PathOf(registry.get<AudioSourceComponent>(entity).voice) == first,
              "the voice must start on the file the source names");

    registry.get<AudioSourceComponent>(entity).soundFile = second;
    AudioSystem::Update(registry, engine, 0.016f);

    CHECK_MSG(engine.PathOf(registry.get<AudioSourceComponent>(entity).voice) == second,
              "and must follow when that name changes, with no toggle of Playing");

    // Device-free, and load-bearing: if a handle nothing started named some
    // file, the comparison above would differ every frame and restart the
    // voice every frame for the whole run.
    CHECK_MSG(engine.PathOf(AudioEngine::kInvalidVoice).empty(),
              "a handle nothing started must name no file");

    std::remove(first.c_str());
    std::remove(second.c_str());
}

// --- Clips that were never on disk ---------------------------------------
//
// A game may GENERATE its sound rather than ship it. Until AddClip there was no
// door into the mixer that did not take a path, so a game whose whole audio is
// synthesised could produce correct samples and play none of them.

void testAClipBuiltInMemoryPlaysLikeAFile() {
    AudioEngine engine;

    AudioClip clip;
    clip.channels = 1;
    clip.sampleRate = 44100;
    clip.bitsPerSample = 16;
    clip.pcm.assign(400, 0);
    clip.pcm[0] = 0xCC;
    clip.pcm[1] = 0x2C;   // 11468, the first sample of Wolf Brigade's train tone

    const AudioClip* added = engine.AddClip("generated:train", std::move(clip));
    CHECK_MSG(added != nullptr, "a valid in-memory clip is accepted");
    if (added == nullptr) return;

    CHECK_MSG(engine.HasClip("generated:train"), "and the name now resolves");

    // THE POINT: LoadClip consults the cache before the filesystem, so a name
    // that was never a path resolves without one - which is what makes Play()
    // work unchanged.
    const AudioClip* found = engine.LoadClip("generated:train");
    CHECK_MSG(found == added, "LoadClip returns it without touching the disk");
    if (found == nullptr) return;

    CHECK_EQ(static_cast<int>(found->pcm.size()), 400);
    CHECK_EQ(static_cast<int>(found->sampleRate), 44100);
    CHECK_EQ(static_cast<int>(found->pcm[0]), 0xCC);
    CHECK_EQ(static_cast<int>(found->pcm[1]), 0x2C);
}

void testAnEmptyClipIsRefusedRatherThanCached() {
    // The opposite of what LoadClip does for a missing file, deliberately. A
    // file that will not decode is worth remembering so the loader stops
    // re-opening it; a caller handing over an empty buffer has a bug NOW.
    AudioEngine engine;

    CHECK_MSG(engine.AddClip("generated:silence", AudioClip{}) == nullptr,
              "an empty clip is refused");
    CHECK_MSG(!engine.HasClip("generated:silence"),
              "and refusing it did not cache a failure under the name");

    // Which means a later, valid registration under the same name still works.
    AudioClip real;
    real.channels = 1;
    real.sampleRate = 44100;
    real.bitsPerSample = 16;
    real.pcm.assign(64, 7);
    CHECK_MSG(engine.AddClip("generated:silence", std::move(real)) != nullptr,
              "the name was not poisoned");
}

void testARegisteredClipCanBeReplacedWhileNothingIsPlayingIt() {
    AudioEngine engine;

    AudioClip first;
    first.channels = 1;
    first.sampleRate = 44100;
    first.bitsPerSample = 16;
    first.pcm.assign(100, 1);
    CHECK_MSG(engine.AddClip("generated:tone", std::move(first)) != nullptr, "registered");

    // Re-synthesised after a data edit: the same name, a different buffer.
    AudioClip second;
    second.channels = 1;
    second.sampleRate = 44100;
    second.bitsPerSample = 16;
    second.pcm.assign(250, 2);
    const AudioClip* replaced = engine.AddClip("generated:tone", std::move(second));

    CHECK_MSG(replaced != nullptr, "replacing a clip nothing is reading is allowed");
    if (replaced == nullptr) return;
    CHECK_EQ(static_cast<int>(replaced->pcm.size()), 250);
    CHECK_EQ(static_cast<int>(engine.LoadClip("generated:tone")->pcm.size()), 250);
}

void testAnUnregisteredNameStillFailsRatherThanInventingSilence() {
    AudioEngine engine;
    CHECK_MSG(!engine.HasClip("generated:never_registered"), "an unknown name resolves to nothing");
    CHECK_MSG(engine.LoadClip("generated:never_registered") == nullptr,
              "and loading it fails rather than returning an empty clip");
}


// --- Reaping finished voices ---------------------------------------------

static void testReapingAnEngineWithNoVoicesIsANoOp() {
    // The base case, and it is not free: an implementation that walked the
    // backend's voice table instead of the path map would trip over an empty
    // one, and an implementation that reaped optimistically would report work
    // it did not do.
    AudioEngine engine;
    CHECK_EQ(engine.ReapFinishedVoices(), size_t{0});
    CHECK_EQ(engine.ReapFinishedVoices(), size_t{0});
}

static void testALoopingVoiceIsNeverFinishedAndIsNeverReaped() {
    // The property that makes reaping safe to run every frame. A looping voice
    // always has a buffer queued, so it is never finished - and music, which is
    // the thing that loops, is exactly the voice a game would be worst served
    // by losing.
    const std::string path = "test_audio_reap_loop_tmp.wav";
    writeWav(path, 22050, false);

    AudioEngine engine(headlessEngine());
    const AudioEngine::VoiceId voice = engine.Play(path, true, 1.0f, 1.0f);

    CHECK_MSG(voice != AudioEngine::kInvalidVoice, "a headless engine starts the voice");
    // Three times round the clip first (a second of audio at the clip's own 22050 Hz, three seconds of the engine's 48000 Hz output):
    // a loop that was marked finished at its end would be reaped here.
    engine.PumpHeadless(48000 * 3);
    CHECK_EQ(engine.ReapFinishedVoices(), size_t{0});
    CHECK_MSG(engine.PathOf(voice) == path,
              "a looping voice keeps its place in the table");
    CHECK_MSG(engine.IsVoicePlaying(voice), "and keeps playing");
    engine.Stop(voice);

    std::remove(path.c_str());
}

static void testAFinishedOneShotIsFreedRatherThanKept() {
    // THE LEAK. Play mints a voice per call and only Stop ever freed one, and
    // the only caller that stops anything is AudioSystem, for voices owned by a
    // component. A game playing fire-and-forget one-shots - an event-driven
    // sound design - therefore accumulated a live backend voice per sound for
    // the whole session.
    //
    // A tiny clip, and a headless engine at ITS rate so the step is exactly 1.0: the sound finishes when its 160
    // frames have been pumped, and not after a wait that was polled and slept on a real device's clock.
    AudioClip clip;
    clip.sampleRate = 8000;
    clip.channels = 1;
    clip.bitsPerSample = 16;
    clip.pcm.assign(160 * sizeof(int16_t), 0);   // 20 ms of silence

    AudioEngine engine(headlessEngine(8000));
    CHECK_MSG(engine.AddClip("generated:reap", std::move(clip)) != nullptr,
              "a generated clip registers");

    const AudioEngine::VoiceId voice = engine.Play("generated:reap", false, 1.0f, 1.0f);

    CHECK_MSG(voice != AudioEngine::kInvalidVoice, "a headless engine starts the voice");
    CHECK_MSG(engine.PathOf(voice) == "generated:reap",
              "the engine is tracking it while it plays");
    CHECK_MSG(engine.IsVoicePlaying(voice), "and it plays until its frames have been rendered");

    // The mixer marks a one-shot finished in the block that renders its last frame (S10), so exactly 160 frames end it.
    engine.PumpHeadless(159);
    CHECK_MSG(engine.IsVoicePlaying(voice), "one frame short of the end it still plays");
    engine.PumpHeadless(1);
    CHECK_MSG(!engine.IsVoicePlaying(voice), "twenty milliseconds of audio are over once they have been rendered");
    CHECK_EQ(engine.ReapFinishedVoices(), size_t{1});
    CHECK_MSG(engine.PathOf(voice).empty(),
              "and the engine has forgotten it, got \"" + engine.PathOf(voice) + "\"");
    CHECK_EQ(engine.ReapFinishedVoices(), size_t{0});
}


// --- A voice the cap took the place of still reads its clip (S10 review) ------------------------------------------
//
// A one-shot the cap takes the slot of is not cut: it fades out under its replacement for 128 frames, still reading its
// clip, and the engine forgets it at once (nothing can name it). StopVoicesUsing, UnloadClip and AddClip over a name are
// the three calls that make a clip's buffer go away, and each used to look only at the voices the engine remembered, so
// a stolen voice was read after it was freed (found by an AddressSanitizer probe; the same sequence is what
// AudioSystem::ReloadClip runs). The cases read what the engine can SAY (AudioStats::fading, what AddClip answers);
// under AddressSanitizer the same sequences are the use-after-free itself.

// A tone of `frames` frames at 8000 Hz, so a headless engine at 8000 Hz steps exactly 1.0.
static AudioClip toneClip(size_t frames) {
    AudioClip clip;
    clip.sampleRate = 8000;
    clip.channels = 1;
    clip.bitsPerSample = 16;
    clip.pcm.resize(frames * sizeof(int16_t));
    for (size_t i = 0; i < frames; ++i) {
        const auto v = static_cast<int16_t>(static_cast<int>(i % 50u) * 400);
        std::memcpy(clip.pcm.data() + i * sizeof(int16_t), &v, sizeof(v));
    }
    return clip;
}

// A headless engine at 8000 Hz with a cap of one voice, a clip "victim" playing at a low priority, and "taker" playing at a
// high one: the victim has been heard, so it fades out instead of being cut.
struct StolenVoiceFixture {
    AudioEngine engine{headlessEngine(8000)};
    AudioEngine::VoiceId victim{AudioEngine::kInvalidVoice};
    AudioEngine::VoiceId taker{AudioEngine::kInvalidVoice};

    StolenVoiceFixture() {
        engine.AddClip("generated:victim", toneClip(8000));
        engine.AddClip("generated:taker", toneClip(8000));
        engine.SetMaxVoices(1);
        AudioPlayParams low;
        low.priority = 100;
        AudioPlayParams high;
        high.priority = 200;
        victim = engine.Play("generated:victim", low);
        engine.PumpHeadless(10);
        taker = engine.Play("generated:taker", high);
    }
};

static void testStoppingTheVoicesOfAClipEndsTheFadeOfAVoiceTheCapTook() {
    StolenVoiceFixture f;
    CHECK_MSG(f.victim != AudioEngine::kInvalidVoice && f.taker != AudioEngine::kInvalidVoice, "both start");
    CHECK_MSG(f.engine.GetStats().stolen == 1u && f.engine.GetStats().fading == 1u, "the cap took the first, which is fading");
    CHECK_MSG(f.engine.PathOf(f.victim).empty(), "and the engine has forgotten it: nothing can name it any more");

    const auto stopped = f.engine.StopVoicesUsing("generated:victim");
    CHECK_MSG(stopped.empty(), "no id is handed back for a voice its owner already lost");
    CHECK_MSG(f.engine.GetStats().fading == 0u, "but it is taken out of the mixer, or the clip about to be dropped is read for 128 more frames");
    CHECK_MSG(f.engine.IsVoicePlaying(f.taker) && f.engine.GetStats().voices == 1u, "the voice that took its place plays on");
    CHECK_MSG(f.engine.UnloadClip("generated:victim"), "the clip can be dropped");
    CHECK_EQ(f.engine.PumpHeadless(300), size_t{300});   // under AddressSanitizer this read the freed clip
    CHECK_MSG(f.engine.IsVoicePlaying(f.taker), "and the engine goes on");
}

static void testUnloadingAClipEndsTheFadeOfAVoiceTheCapTook() {
    // UnloadClip's own contract is "after StopVoicesUsing", and the voice the cap took is not one a caller can stop:
    // so it is the engine's to end, whichever of the two calls comes first.
    StolenVoiceFixture f;
    CHECK_MSG(f.engine.GetStats().fading == 1u, "a voice is fading");
    CHECK_MSG(f.engine.UnloadClip("generated:victim"), "the clip is dropped");
    CHECK_MSG(f.engine.GetStats().fading == 0u, "and with it the fade that was reading it");
    f.engine.PumpHeadless(300);
    CHECK_MSG(f.engine.IsVoicePlaying(f.taker), "the taker is not touched");

    // A clip that is not loaded is nothing to drop, and a clip nothing fades under is not disturbed.
    CHECK(!f.engine.UnloadClip("generated:never-loaded"));
    StolenVoiceFixture g;
    g.engine.AddClip("generated:idle", toneClip(100));
    CHECK(g.engine.UnloadClip("generated:idle"));
    CHECK_MSG(g.engine.GetStats().fading == 1u, "dropping ANOTHER clip leaves the fade of the victim alone");
}

static void testAClipUnderAFadingVoiceIsNotReplaced() {
    StolenVoiceFixture f;
    CHECK_MSG(f.engine.AddClip("generated:victim", toneClip(4000)) == nullptr,
              "AddClip refuses to replace a clip a stolen voice is still fading under, as it does for one that plays");
    f.engine.PumpHeadless(10);
    CHECK_MSG(f.engine.AddClip("generated:victim", toneClip(4000)) == nullptr, "and still does part-way through the fade");

    // The documented way out: StopVoicesUsing first, as for a clip that plays.
    f.engine.StopVoicesUsing("generated:victim");
    const AudioClip* replaced = f.engine.AddClip("generated:victim", toneClip(4000));
    CHECK_MSG(replaced != nullptr && replaced->pcm.size() == 4000 * sizeof(int16_t), "after StopVoicesUsing the clip is replaced");

    // And the fade ends by itself too: 128 frames after the steal the sweep has taken the voice, and the name is free.
    StolenVoiceFixture g;
    g.engine.PumpHeadless(200);
    CHECK_MSG(g.engine.GetStats().fading == 0u, "the fade is over");
    CHECK_MSG(g.engine.AddClip("generated:victim", toneClip(4000)) != nullptr, "and the clip can be replaced without anyone stopping anything");

    // A one-shot that is only finished, not reaped, reads nothing: its clip can be replaced.
    AudioEngine plain(headlessEngine(8000));
    plain.AddClip("generated:short", toneClip(50));
    const auto id = plain.Play("generated:short", false, 1.0f, 1.0f);
    plain.PumpHeadless(60);
    CHECK_MSG(!plain.IsVoicePlaying(id), "the one-shot has ended and nobody has reaped it");
    CHECK_MSG(plain.AddClip("generated:short", toneClip(60)) != nullptr, "a finished voice does not hold its clip");
    // A playing one holds it.
    const auto live = plain.Play("generated:short", true, 1.0f, 1.0f);
    CHECK_MSG(plain.AddClip("generated:short", toneClip(70)) == nullptr, "a playing voice does hold it");
    plain.Stop(live);
    CHECK_MSG(plain.AddClip("generated:short", toneClip(70)) != nullptr, "and does not once it is stopped");
}

// The sum of the absolute values of the next `frames` frames of a headless engine: what a group that is muted makes zero.
static double heard(AudioEngine& engine, size_t frames) {
    std::vector<float> out(frames * 2, 0.0f);
    engine.PumpHeadless(frames, out.data());
    double total = 0.0;
    for (const float sample : out) total += std::fabs(sample);
    return total;
}

static void testALiveVoiceTakesANewGroupLoopAndPriorityFromTheEngine() {
    // The loop flag, group and priority were fixed by Play, and a component edited while its voice played changed none of them
    // until the voice was restarted.
    {   // the group: a voice moved into a muted group is silent once the crossfade is over, and one that was not moved is not
        AudioEngine moved(headlessEngine(8000));
        AudioEngine kept(headlessEngine(8000));
        for (AudioEngine* engine : {&moved, &kept}) {
            engine->AddClip("generated:tone", toneClip(100));
            engine->SetGroupGain(AudioGroups::Music, 0.0f);
        }
        const auto a = moved.Play("generated:tone", true, 1.0f, 1.0f);
        const auto b = kept.Play("generated:tone", true, 1.0f, 1.0f);
        CHECK_MSG(heard(moved, 64) > 0.0 && heard(kept, 64) > 0.0, "both are heard in Sfx");
        moved.SetVoiceMode(a, true, AudioGroups::Music, 192);
        kept.SetVoiceMode(b, true, AudioGroups::Sfx, 192);   // naming what it already has
        const double during = heard(moved, 64);
        CHECK_MSG(during > 0.0, "the first half of the crossfade is still heard: it fades, it is not cut");
        heard(moved, 200);
        CHECK_MSG(heard(moved, 100) == 0.0, "and once it is over the voice is in the muted group");
        heard(kept, 264);
        CHECK_MSG(heard(kept, 100) > 0.0, "a voice that was told the group it is in is untouched");
        CHECK_MSG(moved.IsVoicePlaying(a), "the moved voice plays on, silent");

        // A group that is not one of the sixteen slots is not a request to move.
        moved.SetVoiceMode(a, true, AudioGroups::Sfx, 192);
        heard(moved, 200);
        CHECK_MSG(heard(moved, 100) > 0.0, "brought back to Sfx it is heard again");
        moved.SetVoiceMode(a, true, 99, 192);
        heard(moved, 200);
        CHECK_MSG(heard(moved, 100) > 0.0, "slot 99 does not exist: the voice stays in Sfx");
    }
    {   // the loop flag, both ways and back: what the engine remembers must follow what it was told
        AudioEngine engine(headlessEngine(8000));
        engine.AddClip("generated:tone", toneClip(100));
        const auto voice = engine.Play("generated:tone", true, 1.0f, 1.0f);
        engine.PumpHeadless(250);
        CHECK_MSG(engine.IsVoicePlaying(voice), "a loop has been round the clip twice");
        engine.SetVoiceMode(voice, false, AudioGroups::Sfx, 192);
        engine.SetVoiceMode(voice, true, AudioGroups::Sfx, 192);   // changed again in the same frame: the last word counts
        engine.PumpHeadless(400);
        CHECK_MSG(engine.IsVoicePlaying(voice), "a loop turned off and on again is still a loop");
        engine.SetVoiceMode(voice, false, AudioGroups::Sfx, 192);
        engine.PumpHeadless(100);
        CHECK_MSG(!engine.IsVoicePlaying(voice), "turned off it ends at the end of the clip");
    }
    {   // the priority: what the cap ranks the voice by from now on
        const auto newcomerStarts = [](bool raise) {
            AudioEngine engine(headlessEngine(8000));
            engine.AddClip("generated:tone", toneClip(4000));
            engine.SetMaxVoices(1);
            AudioPlayParams low;
            low.priority = 100;
            const auto old = engine.Play("generated:tone", low);
            engine.PumpHeadless(10);
            if (raise) engine.SetVoiceMode(old, false, AudioGroups::Sfx, 220);
            AudioPlayParams mid;
            mid.priority = 150;
            return engine.Play("generated:tone", mid) != AudioEngine::kInvalidVoice;
        };
        CHECK_MSG(newcomerStarts(false), "control: a priority-150 newcomer takes the place of a priority-100 one-shot");
        CHECK_MSG(!newcomerStarts(true), "after the voice is raised to 220 the newcomer is refused");
    }
    {   // a voice the engine does not hold is nothing: stopped, reaped, taken by the cap, never started, or not an id at all
        StolenVoiceFixture f;
        const AudioStats before = f.engine.GetStats();
        f.engine.SetVoiceMode(f.victim, false, AudioGroups::Ui, 255);   // the cap took it: it is fading and has no owner
        f.engine.SetVoiceMode(AudioEngine::kInvalidVoice, true, AudioGroups::Ui, 1);
        f.engine.SetVoiceMode(123456, true, AudioGroups::Ui, 1);
        const AudioStats after = f.engine.GetStats();
        CHECK_MSG(after.voices == before.voices && after.fading == before.fading && after.stolen == before.stolen,
                  "nothing changed in the mixer");
        CHECK_MSG(f.engine.IsVoicePlaying(f.taker), "and the voice that took its place is not disturbed");

        AudioEngine engine(headlessEngine(8000));
        engine.AddClip("generated:tone", toneClip(20));
        const auto once = engine.Play("generated:tone", false, 1.0f, 1.0f);
        engine.PumpHeadless(40);
        engine.Stop(once);
        engine.SetVoiceMode(once, true, AudioGroups::Sfx, 128);
        CHECK_MSG(!engine.IsVoicePlaying(once), "a voice that was stopped is not brought back by a flag");
    }
}

// What the engine remembers a voice was started with is what it compares an edit against, so a first edit that names the value the
// voice already has must not be taken for "unchanged" when the voice was started with another (found by the review pass's mutants:
// a record that said a loop was a one-shot, a priority of 100 was 128, a group was Sfx, passed every case above).
static void testAnEditIsComparedWithWhatTheVoiceWasStartedWith() {
    {   // a loop, turned off by one call: it was started as a loop, and the engine must know
        AudioEngine engine(headlessEngine(8000));
        engine.AddClip("generated:tone", toneClip(100));
        AudioPlayParams params;
        params.loop = true;
        const auto voice = engine.Play("generated:tone", params);
        engine.PumpHeadless(250);
        CHECK_MSG(engine.IsVoicePlaying(voice), "a loop has been round the clip");
        engine.SetVoiceMode(voice, false, AudioGroups::Sfx, 128);
        engine.PumpHeadless(100);
        CHECK_MSG(!engine.IsVoicePlaying(voice), "one call turning Looping off ends it at the end of the clip");
    }
    {   // a priority of 100 edited to 128 is a change, and the cap ranks by it: a newcomer of 120 must now be refused
        const auto newcomerStarts = [](bool edit) {
            AudioEngine engine(headlessEngine(8000));
            engine.AddClip("generated:tone", toneClip(4000));
            engine.SetMaxVoices(1);
            AudioPlayParams low;
            low.priority = 100;
            const auto old = engine.Play("generated:tone", low);
            engine.PumpHeadless(10);
            if (edit) engine.SetVoiceMode(old, false, AudioGroups::Sfx, 128);
            AudioPlayParams newcomer;
            newcomer.priority = 120;
            return engine.Play("generated:tone", newcomer) != AudioEngine::kInvalidVoice;
        };
        CHECK_MSG(newcomerStarts(false), "control: a priority-120 newcomer takes the place of a priority-100 voice");
        CHECK_MSG(!newcomerStarts(true), "after the voice is edited to 128 (the engine's default, which it must not assume the voice has) it is refused");
    }
    {   // and a priority edited up and back down: the second edit is a change from the first
        AudioEngine engine(headlessEngine(8000));
        engine.AddClip("generated:tone", toneClip(4000));
        engine.SetMaxVoices(1);
        AudioPlayParams low;
        low.priority = 100;
        const auto old = engine.Play("generated:tone", low);
        engine.PumpHeadless(10);
        engine.SetVoiceMode(old, false, AudioGroups::Sfx, 220);
        engine.SetVoiceMode(old, false, AudioGroups::Sfx, 100);
        AudioPlayParams newcomer;
        newcomer.priority = 150;
        CHECK_MSG(engine.Play("generated:tone", newcomer) != AudioEngine::kInvalidVoice, "raised to 220 and put back to 100, the voice is taken from by a newcomer of 150");
    }
    {   // a voice started in a muted group, moved to Sfx by one call: audible once the crossfade is over
        AudioEngine engine(headlessEngine(8000));
        engine.AddClip("generated:tone", toneClip(100));
        engine.SetGroupGain(AudioGroups::Music, 0.0f);
        AudioPlayParams params;
        params.loop = true;
        params.group = AudioGroups::Music;
        const auto voice = engine.Play("generated:tone", params);
        CHECK_MSG(heard(engine, 300) == 0.0, "a loop started in a muted group is silent");
        engine.SetVoiceMode(voice, true, AudioGroups::Sfx, 128);
        heard(engine, 200);
        CHECK_MSG(heard(engine, 100) > 0.0, "and is heard once one call moves it to Sfx: the engine knew it was in Music, not in the default");
    }
    {   // a group that is not one of the sixteen, at Play, is Sfx, and a call naming Sfx is then no change at all
        AudioEngine engine(headlessEngine(8000));
        engine.AddClip("generated:tone", toneClip(100));
        engine.SetGroupGain(AudioGroups::Music, 0.0f);
        AudioPlayParams params;
        params.loop = true;
        params.group = 99;
        const auto voice = engine.Play("generated:tone", params);
        CHECK_MSG(heard(engine, 300) > 0.0, "a group that does not exist at Play is heard (Sfx)");
        engine.SetVoiceMode(voice, true, AudioGroups::Sfx, 128);
        CHECK_MSG(heard(engine, 300) > 0.0, "and naming Sfx changes nothing");
    }
}

static void testAClipWithNoBitDepthIsRefusedRatherThanSilent() {
    // It used to be accepted, cached, and then silent: the backend computes its
    // block alignment as channels * (bitsPerSample / 8), gets zero, and
    // CreateSourceVoice refuses it - so Play returned kInvalidVoice for a clip
    // the engine had said was fine.
    //
    // Only a game that SYNTHESISES its audio can reach it. A decoder that got
    // as far as samples had already read the format chunk.
    AudioEngine engine;

    AudioClip clip;
    clip.channels = 1;
    clip.sampleRate = 44100;
    clip.pcm.assign(400, 0);
    // bitsPerSample deliberately left at its default.

    CHECK_MSG(!clip.valid(), "a clip with no bit depth is not a valid clip");
    CHECK_MSG(engine.AddClip("generated:depthless", std::move(clip)) == nullptr,
              "so the engine refuses it at the door");
    CHECK_MSG(!engine.HasClip("generated:depthless"),
              "rather than caching something that can never sound");
}

// --- Deciding a decoder by the file's name --------------------------------
//
// The engine reads WAV, Ogg Vorbis and MP3. What it must never do is guess:
// a name it does not know is refused by name rather than fed to the WAV
// parser, which would report "not a RIFF/WAVE file" and send whoever reads
// that message looking in the wrong place.
//
// The MP3 decode itself is proved further down, against the synthetic streams
// embedded in Mp3Fixtures.hpp. A game's own recordings are proved in that
// game's suites, which know where the originals are and skip when they are
// absent; this one links the engine alone.
void testAnUnknownSoundExtensionIsRefusedByName() {
    AudioClip clip;
    std::string error;

    // .opus, not the .flac this case used before S11 step 5 made FLAC a format: the engine reads no Opus.
    CHECK_MSG(!AudioClip::Load("music/theme.opus", clip, error), "a .opus is not read");
    CHECK_MSG(error.find("theme.opus") != std::string::npos,
              "and the message names the file: " + error);
    CHECK(!clip.valid());

    // No extension at all is the same answer.
    CHECK(!AudioClip::Load("music/theme", clip, error));
    CHECK(!error.empty());
}

void testAMissingMp3FailsWithAReasonRatherThanCrashing() {
    // The path is decided by the extension, so this reaches LoadMp3 on every
    // platform. A file that is not there must say so and leave the clip empty.
    AudioClip clip;
    std::string error;
    CHECK(!AudioClip::LoadMp3("no_such_sound_file_here.mp3", clip, error));
    CHECK_MSG(!error.empty(), "a failed MP3 load explains itself");
    CHECK(!clip.valid());

    CHECK(!AudioClip::Load("no_such_sound_file_here.mp3", clip, error));
    CHECK(!clip.valid());
}

// --- Ogg Vorbis -----------------------------------------------------------
//
// stb_vorbis decodes and cannot encode, and no Vorbis file is shipped here, so
// this suite cannot make a valid one. What it can prove is the edge, which is
// where a decoder handed somebody else's file goes wrong: a name that is
// missing, empty, not Ogg at all, or Ogg that promises more than it holds is
// refused with a reason and an empty clip - never read past its end, never
// handed to the device.
//
// The real decode is proved against Penumbra's own sound effects, in that
// port's suites, which know where the original's files are - the same split as
// the mp3s above.

namespace {

// The header of the first page of an Ogg stream whose one packet is
// packetBytes long. The CRC is left zero: stb_vorbis checks page CRCs only
// when it searches for a page (seeking, or resynchronising pushed data), and
// these files are meant to be refused for what the page holds.
std::string oggFirstPageHeader(uint8_t packetBytes) {
    std::string page("OggS", 4);
    page.push_back('\0');                             // stream structure version
    page.push_back('\x02');                           // beginning of stream
    page.append(8, '\0');                             // granule position
    page.append("\x01\x02\x03\x04", 4);               // serial number
    page.append(4, '\0');                             // page sequence number
    page.append(4, '\0');                             // CRC
    page.push_back('\x01');                           // one segment,
    page.push_back(static_cast<char>(packetBytes));   // holding the whole packet
    return page;
}

void writeBytes(const std::string& path, const std::string& bytes) {
    std::ofstream f(path, std::ios::binary);
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// Valid before the load, so a failing load is seen to EMPTY the clip rather
// than leave the previous sound's samples in it.
AudioClip aClipWithSamples() {
    AudioClip clip;
    clip.channels = 1;
    clip.sampleRate = 44100;
    clip.bitsPerSample = 16;
    clip.pcm.assign(64, 1);
    return clip;
}

} // namespace

// --- what a WAV's format tag and width are allowed to mean ------------------
//
// The clip does not remember the format TAG, only the bit depth, and the mixer (and
// the Windows output, which asks for IEEE float exactly when bitsPerSample == 32)
// read a 32-bit clip as float. LoadWav accepted integer PCM at 32 bits too, so a
// 32-bit integer WAV was reinterpreted as floats: noise, and NaNs, from a legal file.

namespace {

std::string wavFile(uint16_t tag, uint16_t channels, uint32_t rate, uint16_t bits,
                    const std::string& data) {
    const auto u16 = [](uint16_t v) {
        return std::string{static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF)};
    };
    const auto u32 = [](uint32_t v) {
        return std::string{static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF),
                           static_cast<char>((v >> 16) & 0xFF), static_cast<char>((v >> 24) & 0xFF)};
    };
    std::string fmt = u16(tag) + u16(channels) + u32(rate) +
                      u32(rate * channels * (bits / 8)) + u16(static_cast<uint16_t>(channels * (bits / 8))) +
                      u16(bits);
    std::string body = "WAVE" + std::string("fmt ") + u32(static_cast<uint32_t>(fmt.size())) + fmt +
                       "data" + u32(static_cast<uint32_t>(data.size())) + data;
    return "RIFF" + u32(static_cast<uint32_t>(body.size())) + body;
}

template <typename T>
std::string bytesOf(std::initializer_list<T> values) {
    std::string out;
    for (const T v : values) out.append(reinterpret_cast<const char*>(&v), sizeof(T));
    return out;
}

float floatAt(const AudioClip& clip, size_t index) {
    float v = 0.0f;
    std::memcpy(&v, clip.pcm.data() + index * sizeof(float), sizeof(float));
    return v;
}

} // namespace

void testA32BitIntegerWavIsConvertedToTheFloatsTheMixerReads() {
    const std::string path = "test_audio_int32_tmp.wav";
    writeBytes(path, wavFile(1, 1, 44100, 32,
                             bytesOf<int32_t>({0x40000000, -0x40000000, 0x7FFFFFFF, 0})));

    AudioClip clip;
    std::string error;
    CHECK_MSG(AudioClip::LoadWav(path, clip, error), error);
    std::remove(path.c_str());
    if (!clip.valid() || clip.pcm.size() != 4 * sizeof(float)) {
        CHECK_MSG(false, "four samples in, four floats out");
        return;
    }
    CHECK_EQ(static_cast<int>(clip.bitsPerSample), 32);
    CHECK_NEAR(floatAt(clip, 0), 0.5f);
    CHECK_NEAR(floatAt(clip, 1), -0.5f);
    CHECK_NEAR(floatAt(clip, 2), 1.0f);
    CHECK_NEAR(floatAt(clip, 3), 0.0f);
}

void testAnIeeeFloatWavIsLeftExactlyAsItWas() {
    // The control: a real float WAV must not be touched by the conversion above.
    const std::string path = "test_audio_float32_tmp.wav";
    writeBytes(path, wavFile(3, 1, 44100, 32, bytesOf<float>({0.25f, -0.75f, 1.0f})));

    AudioClip clip;
    std::string error;
    CHECK_MSG(AudioClip::LoadWav(path, clip, error), error);
    std::remove(path.c_str());
    if (clip.pcm.size() != 3 * sizeof(float)) { CHECK_MSG(false, "three floats"); return; }
    CHECK(floatAt(clip, 0) == 0.25f && floatAt(clip, 1) == -0.75f && floatAt(clip, 2) == 1.0f);
}

void testAFloatTaggedWavOfTheWrongWidthIsRefused() {
    // IEEE float is 32 or 64 bits. Tag 3 with 16 was accepted and read as int16.
    const std::string path = "test_audio_float16_tmp.wav";
    writeBytes(path, wavFile(3, 1, 44100, 16, bytesOf<int16_t>({100, 200, 300, 400})));

    AudioClip clip;
    std::string error;
    CHECK_MSG(!AudioClip::LoadWav(path, clip, error), "a float tag with a 16-bit width is refused");
    CHECK_MSG(!error.empty(), "and says why");
    CHECK(!clip.valid());
    std::remove(path.c_str());
}

void testADirectoryIsNotAWavFile() {
    // ifstream opens a directory without complaint on some platforms, and tellg()
    // then returns -1 - which was cast straight to size_t, an eighteen-exabyte
    // vector. A path somebody mistyped, or a folder named like a file.
    const std::string directory = "test_audio_dir_tmp.wav";
    std::filesystem::create_directories(directory);

    AudioClip clip;
    std::string error;
    bool threw = false;
    bool loaded = true;
    try {
        loaded = AudioClip::LoadWav(directory, clip, error);
    } catch (const std::exception&) {
        threw = true;
    }
    std::filesystem::remove_all(directory);
    CHECK_MSG(!threw, "a directory is refused, not thrown");
    CHECK_MSG(!loaded, "and not loaded");
}

void testAMissingOggFailsWithAReasonRatherThanCrashing() {
    AudioClip clip = aClipWithSamples();
    std::string error;
    CHECK(!AudioClip::LoadOgg("no_such_sound_file_here.ogg", clip, error));
    CHECK_MSG(error.find("no_such_sound_file_here.ogg") != std::string::npos,
              "a failed Ogg load names the file: " + error);
    CHECK_MSG(!clip.valid(), "and leaves the clip empty rather than holding the last sound");

    // Through Load, in capitals. The extension decides, case-insensitively, so
    // this must reach LoadOgg and not the refusal for names the engine does
    // not read - which would send whoever reads it off to convert a file the
    // engine can decode.
    clip = aClipWithSamples();
    error.clear();
    CHECK(!AudioClip::Load("NO_SUCH_SOUND_FILE_HERE.OGG", clip, error));
    CHECK_MSG(!error.empty() && error.find("not a sound this engine reads") == std::string::npos,
              "an .ogg is a sound the engine reads: " + error);
    CHECK(!clip.valid());
}

void testAFileThatIsNotOggVorbisIsRefusedCleanly() {
    // Four shapes of wrong, each deeper than the last: nothing at all; bytes
    // that are not Ogg; an Ogg stream that is Opus; and a real Vorbis
    // identification header with the file ending straight after it. The last
    // is the one that takes stb_vorbis past its first page and into reading
    // the next, so it is the one where a read past the end would show.
    std::string opus = oggFirstPageHeader(19);
    opus.append("OpusHead", 8);
    opus.push_back('\x01');                           // version
    opus.push_back('\x02');                           // channels
    opus.append("\x38\x01", 2);                       // pre-skip, 312
    opus.append("\x80\xBB\x00\x00", 4);               // 48000 Hz
    opus.append(2, '\0');                             // output gain
    opus.push_back('\0');                             // channel mapping family

    std::string vorbis = oggFirstPageHeader(30);
    vorbis.append("\x01vorbis", 7);
    vorbis.append(4, '\0');                           // vorbis_version
    vorbis.push_back('\x01');                         // channels
    vorbis.append("\x44\xAC\x00\x00", 4);             // 44100 Hz
    vorbis.append(12, '\0');                          // bitrates: maximum, nominal, minimum
    vorbis.push_back('\xB8');                         // block sizes 256 and 2048
    vorbis.push_back('\x01');                         // framing
    // ...and no comment or setup header: the file ends here.

    struct Case {
        const char* path;
        std::string bytes;
    };
    const Case cases[] = {
        { "test_audio_empty_tmp.ogg", std::string() },
        { "test_audio_text_tmp.ogg", "this is definitely not an ogg vorbis file, not even close" },
        { "test_audio_opus_tmp.ogg", opus },
        { "test_audio_headers_only_tmp.ogg", vorbis },
    };

    for (const Case& c : cases) {
        writeBytes(c.path, c.bytes);
        AudioClip clip = aClipWithSamples();
        std::string error;
        const bool ok = AudioClip::Load(c.path, clip, error);
        std::remove(c.path);

        CHECK_MSG(!ok, std::string(c.path) + " must be refused");
        CHECK_MSG(error.find(c.path) != std::string::npos,
                  "and the reason must name the file: " + error);
        CHECK_MSG(!clip.valid(), std::string(c.path) + " must leave the clip empty");
    }
}

// --- MP3 ------------------------------------------------------------------
//
// The engine decodes MP3 itself (dr_mp3, through detail::DecodeMp3) on every
// platform, and LoadMp3 is held to the decoder byte for byte. Windows also has
// LoadMp3System (Media Foundation), which nothing in the engine calls; it is
// compared with the decoder on the same bytes, so the figures in ARCHITECTURE.md
// stay true and a game that asks for it gets what it says.
//
// The streams are synthetic (Mp3Fixtures.hpp). No game's sound is in this
// repository. A game's own are decoded by this executable's manual mode:
//
//     test_audio --mp3-dir <folder of .mp3 files>
//
// Each test names, under "Fails under", the change to the engine that turns it
// red. Those changes were made and run (the commit message lists them).

namespace {

using Bytes = std::vector<uint8_t>;

#if defined(_WIN32)
constexpr bool kHasSystemMp3Decoder = true;
#else
constexpr bool kHasSystemMp3Decoder = false;
#endif

// 1152 samples in an MPEG-1 frame (32, 44.1 and 48 kHz), 576 in MPEG-2 and 2.5.
size_t mpegFrameSamples(uint32_t sampleRate) {
    return sampleRate >= 32000 ? 1152 : 576;
}

// What dr_mp3 takes off the FRONT of a stream whose LAME header names an encoder
// delay of 576: the delay and the 529 samples its own filterbank adds.
constexpr size_t kLameFrontTrim = 576 + 529;

// HOW MUCH TWO CORRECT DECODERS MAY DIFFER IN LENGTH. Decided before the first
// Windows run, from the worst case below, and not widened since.
//   * One MPEG frame. Two decoders can disagree about the last frame, which one
//     finishes and the other drops, and about whether a frame the stream's first
//     bytes only half-describe is there at all.
//   * Where the stream carries a LAME header, dr_mp3 drops its Info frame, trims
//     the encoder delay and decoder delay from the front and the padding from the
//     back, so a gapless loop is gapless. A decoder that knows none of that plays
//     the Info frame as one more (silent) frame, keeps all of the delay and keeps
//     the padding: one frame, kLameFrontTrim samples and under one frame more, which
//     is two frames and kLameFrontTrim. That absorbs the one-frame disagreement above
//     as well; they are not added.
// (What the first Windows run then measured, for the next reader: Media Foundation
// cuts the first 528 samples of any stream, plays a LAME header's Info frame as a
// frame of silence, and keeps the encoder delay and the padding. Stereo with a
// header: 15600 frames against dr_mp3's 13230, a difference of 2370 in the 3409
// allowed. Without a header: 528 fewer than dr_mp3, in the 1152 allowed.)
[[maybe_unused]] size_t allowedLengthDifference(uint32_t sampleRate, bool lameHeader) {
    const size_t frame = mpegFrameSamples(sampleRate);
    return lameHeader ? 2 * frame + kLameFrontTrim : frame;
}

// HOW CLOSE THE WAVEFORMS MUST BE once the two are lined up. Two decoders that
// round their last bit differently agree to a fraction of a percent; 2% of the
// signal's own RMS is a wrong filterbank, a wrong gain or the wrong channel, not
// rounding.
[[maybe_unused]] constexpr double kMaxNormalizedRmsError = 0.02;   // used where there is a second decoder to compare with (Windows)
[[maybe_unused]] constexpr double kMinCorrelation = 0.999;

Bytes bytesOf(const uint8_t* first, size_t count) {
    return Bytes(first, first + count);
}

Bytes stereoTagged() {
    return bytesOf(Mp3Fixtures::kStereo44k, sizeof(Mp3Fixtures::kStereo44k));
}

Bytes monoTagged() {
    return bytesOf(Mp3Fixtures::kMono22k, sizeof(Mp3Fixtures::kMono22k));
}

// The first frame of kStereo44k is the Info frame: 144 * 64000 / 44100 = 208
// bytes. Without it the stream is what `lame -t` writes for the same audio
// (checked when the fixture was made), and its first frame is audio.
constexpr size_t kStereoInfoFrameBytes = 208;

// And kMono22k's: 72 * 64000 / 22050 = 208 bytes with the padding bit clear.
constexpr size_t kMonoInfoFrameBytes = 208;

Bytes stereoUntagged() {
    Bytes b = stereoTagged();
    b.erase(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(kStereoInfoFrameBytes));
    return b;
}

Bytes monoUntagged() {
    Bytes b = monoTagged();
    b.erase(b.begin(), b.begin() + static_cast<std::ptrdiff_t>(kMonoInfoFrameBytes));
    return b;
}

// kMono24k has no tag: every frame of it is audio.
Bytes mono24Untagged() {
    return bytesOf(Mp3Fixtures::kMono24k, sizeof(Mp3Fixtures::kMono24k));
}

Bytes concat(const Bytes& first, const Bytes& second) {
    Bytes b = first;
    b.insert(b.end(), second.begin(), second.end());
    return b;
}

// An ID3v2.3 tag of `payload` zero bytes: "ID3", version 3.0, no flags, and the
// size as four 7-bit bytes.
Bytes withId3v2(const Bytes& mp3, size_t payload) {
    Bytes b;
    for (const char c : {'I', 'D', '3'}) b.push_back(static_cast<uint8_t>(c));
    b.push_back(3);
    b.push_back(0);
    b.push_back(0);
    b.push_back(static_cast<uint8_t>((payload >> 21) & 0x7F));
    b.push_back(static_cast<uint8_t>((payload >> 14) & 0x7F));
    b.push_back(static_cast<uint8_t>((payload >> 7) & 0x7F));
    b.push_back(static_cast<uint8_t>(payload & 0x7F));
    b.insert(b.end(), payload, uint8_t{0});
    return concat(b, mp3);
}

// An ID3v1 tag: "TAG" and 125 more bytes, behind the stream.
Bytes withId3v1(const Bytes& mp3) {
    Bytes b = mp3;
    for (const char c : {'T', 'A', 'G'}) b.push_back(static_cast<uint8_t>(c));
    b.insert(b.end(), 125, uint8_t{0});
    return b;
}

// Where the Info frame keeps its count of frames: the four bytes after "Info"
// and its four flag bytes. Searched for in the first 64 bytes, which is where
// MPEG-1 stereo (offset 36) and MPEG-2 mono (offset 13) put the tag.
size_t infoFrameCountOffset(const Bytes& mp3) {
    const char tag[] = {'I', 'n', 'f', 'o'};
    const auto end = mp3.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(64, mp3.size()));
    const auto at = std::search(mp3.begin(), end, std::begin(tag), std::end(tag));
    CHECK_MSG(at != end, "the fixture has an Info frame");
    return static_cast<size_t>(at - mp3.begin()) + 8;
}

Bytes withClaimedFrameCount(Bytes mp3, uint32_t claimed) {
    const size_t at = infoFrameCountOffset(mp3);
    if (at + 4 > mp3.size()) return mp3;
    for (int i = 0; i < 4; ++i) {
        mp3[at + static_cast<size_t>(i)] = static_cast<uint8_t>(claimed >> (24 - 8 * i));
    }
    return mp3;
}

// 4 KB with no 0xFF in it: an MP3 frame header begins with eleven set bits, so no
// decoder can find a frame in this however forgiving it is.
Bytes garbageWithoutSync() {
    Bytes b(4096);
    for (size_t i = 0; i < b.size(); ++i) b[i] = static_cast<uint8_t>(0x20 + (i * 7) % 0x60);
    return b;
}

// An absolute path in the working directory. Media Foundation is given what the
// engine is given as a URL to resolve, and a bare relative name is not something
// to rely on it opening the way a file open does; an absolute one is.
std::string tempPath(const char* name) {
    return (std::filesystem::current_path() / name).string();
}

// A path no earlier case used. Media Foundation can still hold a file for a moment
// after the load that read it has returned, and a later case reusing the name would
// then write over a file that is open, or read the previous case's bytes.
std::string freshTempPath(const char* stem, const char* extension) {
    static int counter = 0;
    return tempPath((std::string(stem) + std::to_string(counter++) + "_tmp" + extension).c_str());
}

void writeBinary(const std::string& path, const Bytes& bytes) {
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

Bytes readBinary(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// DecodeMp3 over a whole vector, with the engine's default cap unless one is given.
bool decode(const Bytes& mp3, detail::Mp3Pcm& out, std::string& reason,
            size_t cap = detail::kMp3MaxPcmBytes) {
    return detail::DecodeMp3(mp3.data(), mp3.size(), out, reason, cap);
}

int16_t sampleAt(const Bytes& pcm, size_t frame, unsigned channels, unsigned channel) {
    const size_t i = 2 * (frame * channels + channel);
    return static_cast<int16_t>(static_cast<uint16_t>(pcm[i] | (pcm[i + 1] << 8)));
}

std::vector<int16_t> samplesOf(const Bytes& pcm) {
    std::vector<int16_t> s(pcm.size() / 2);
    for (size_t i = 0; i < s.size(); ++i) {
        s[i] = static_cast<int16_t>(static_cast<uint16_t>(pcm[2 * i] | (pcm[2 * i + 1] << 8)));
    }
    return s;
}

struct ToneStats {
    int peak{0};
    double hz{0.0};
};

// Peak amplitude, and the frequency from the spacing of the upward zero
// crossings: crossings - 1 periods between the first and the last.
//
// Counted only where the tone is at least half its peak. A fixed margin at each
// end was not enough: Media Foundation plays a LAME header's Info frame as a frame
// of silence and keeps the encoder's delay, so its clip of the same stream opens
// with about 1700 frames in which the codec has not yet reached the tone, and the
// stray crossings in them read as 450 Hz where the tone is 440. The first Windows
// run said so; the test below reproduces it.
ToneStats measureTone(const Bytes& pcm, unsigned channels, unsigned channel, uint32_t sampleRate) {
    ToneStats t;
    const size_t frames = pcm.size() / (2u * channels);
    for (size_t f = 0; f < frames; ++f) t.peak = std::max(t.peak, std::abs(sampleAt(pcm, f, channels, channel)));

    size_t strongFirst = frames;
    size_t strongLast = 0;
    for (size_t f = 0; f < frames; ++f) {
        if (std::abs(sampleAt(pcm, f, channels, channel)) * 2 >= t.peak) {
            if (strongFirst == frames) strongFirst = f;
            strongLast = f;
        }
    }

    size_t crossings = 0;
    size_t first = 0;
    size_t last = 0;
    int previous = 0;
    for (size_t f = 0; f < frames; ++f) {
        const int s = sampleAt(pcm, f, channels, channel);
        if (f > strongFirst && f <= strongLast && previous < 0 && s >= 0) {
            if (crossings == 0) first = f;
            last = f;
            ++crossings;
        }
        previous = s;
    }
    if (crossings > 1) {
        t.hz = static_cast<double>(crossings - 1) * sampleRate / static_cast<double>(last - first);
    }
    return t;
}

bool within(double value, double expected, double relativeTolerance) {
    return std::fabs(value - expected) <= expected * relativeTolerance;
}

// --- Lining two decodes up and measuring how far apart they are -------------

struct Alignment {
    int lag{0};               // a[i] is b[i + lag]: how many frames b is LATE
    double correlation{0.0};  // over the whole overlap, all channels
    double rmsError{0.0};
    double referenceRms{0.0};
    size_t overlapFrames{0};
    double normalizedError() const { return referenceRms > 0.0 ? rmsError / referenceRms : rmsError; }
};

// The lag is found on the loudest 8192 frames of `a` (channel 0), by normalised
// cross-correlation over every lag within maxLag, rather than over the whole
// track: brute force over a minute of audio is 4801 lags times 2.7 million frames.
// The error and the correlation are then taken over the whole overlap at that lag.
Alignment alignAndCompare(const std::vector<int16_t>& a, const std::vector<int16_t>& b, unsigned channels,
                          int maxLag) {
    Alignment r;
    const auto ch = static_cast<std::ptrdiff_t>(channels);
    const auto aFrames = static_cast<std::ptrdiff_t>(a.size()) / ch;
    const auto bFrames = static_cast<std::ptrdiff_t>(b.size()) / ch;
    if (aFrames < 16 || bFrames < 16) return r;

    const std::ptrdiff_t window = std::min<std::ptrdiff_t>(8192, aFrames / 2);
    std::ptrdiff_t start = 0;
    double loudest = -1.0;
    for (std::ptrdiff_t s = 0; s + window <= aFrames; s += 1024) {
        double e = 0.0;
        for (std::ptrdiff_t i = 0; i < window; ++i) {
            const double v = a[static_cast<size_t>((s + i) * ch)];
            e += v * v;
        }
        if (e > loudest) {
            loudest = e;
            start = s;
        }
    }
    double ea = 0.0;
    for (std::ptrdiff_t i = 0; i < window; ++i) {
        const double v = a[static_cast<size_t>((start + i) * ch)];
        ea += v * v;
    }

    double bestCorrelation = -2.0;
    std::ptrdiff_t bestLag = 0;
    for (std::ptrdiff_t lag = -maxLag; lag <= maxLag; ++lag) {
        const std::ptrdiff_t from = start + lag;
        if (from < 0 || from + window > bFrames) continue;
        double dot = 0.0;
        double eb = 0.0;
        for (std::ptrdiff_t i = 0; i < window; ++i) {
            const double x = a[static_cast<size_t>((start + i) * ch)];
            const double y = b[static_cast<size_t>((from + i) * ch)];
            dot += x * y;
            eb += y * y;
        }
        const double c = (ea > 0.0 && eb > 0.0) ? dot / std::sqrt(ea * eb) : 0.0;
        if (c > bestCorrelation) {
            bestCorrelation = c;
            bestLag = lag;
        }
    }
    r.lag = static_cast<int>(bestLag);

    const std::ptrdiff_t lo = std::max<std::ptrdiff_t>(0, -bestLag);
    const std::ptrdiff_t hi = std::min<std::ptrdiff_t>(aFrames, bFrames - bestLag);
    if (hi <= lo) return r;
    double diff = 0.0;
    double aa = 0.0;
    double bb = 0.0;
    double ab = 0.0;
    for (std::ptrdiff_t i = lo; i < hi; ++i) {
        for (std::ptrdiff_t c = 0; c < ch; ++c) {
            const double x = a[static_cast<size_t>(i * ch + c)];
            const double y = b[static_cast<size_t>((i + bestLag) * ch + c)];
            diff += (x - y) * (x - y);
            aa += x * x;
            bb += y * y;
            ab += x * y;
        }
    }
    const double n = static_cast<double>((hi - lo) * ch);
    r.overlapFrames = static_cast<size_t>(hi - lo);
    r.rmsError = std::sqrt(diff / n);
    r.referenceRms = std::sqrt(aa / n);
    r.correlation = (aa > 0.0 && bb > 0.0) ? ab / std::sqrt(aa * bb) : 0.0;
    return r;
}

// --- A load of an MP3 against the engine's decoder --------------------------

struct Mp3Comparison {
    bool loadOk{false};
    bool decodeOk{false};
    std::string loadError;
    std::string decodeReason;
    AudioClip clip;           // what the loader returned
    detail::Mp3Pcm decoded;   // what detail::DecodeMp3 returned for the same bytes
    double loadMs{0.0};
    double decodeMs{0.0};
    Alignment alignment;
};

using Mp3Loader = bool (*)(const std::string&, AudioClip&, std::string&);

// A loader (AudioClip::LoadMp3, or on Windows LoadMp3System) against
// detail::DecodeMp3, on one file.
Mp3Comparison compareWithDecoder(const std::string& path, Mp3Loader load) {
    using Clock = std::chrono::steady_clock;
    Mp3Comparison c;

    auto t0 = Clock::now();
    c.loadOk = load(path, c.clip, c.loadError);
    c.loadMs = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();

    const Bytes bytes = readBinary(path);
    t0 = Clock::now();
    c.decodeOk = detail::DecodeMp3(bytes.data(), bytes.size(), c.decoded, c.decodeReason);
    c.decodeMs = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();

    if (c.loadOk && c.decodeOk && c.clip.channels == c.decoded.channels &&
        c.clip.sampleRate == c.decoded.sampleRate && c.clip.bitsPerSample == 16) {
        // Media Foundation's start can be a whole frame plus the encoder's delay
        // from dr_mp3's trimmed one, and a lag outside that is no alignment at all.
        const int maxLag = static_cast<int>(2 * 1152 + kLameFrontTrim + 64);
        c.alignment = alignAndCompare(samplesOf(c.decoded.pcm), samplesOf(c.clip.pcm), c.clip.channels, maxLag);
    }
    return c;
}

// A clip of a different sound than any test below loads, valid before a load, so
// a failing load is seen to EMPTY it.
AudioClip someOtherClip() {
    AudioClip clip;
    clip.channels = 1;
    clip.sampleRate = 8000;
    clip.bitsPerSample = 16;
    clip.pcm.assign(32, 9);
    return clip;
}

struct Rng {
    uint32_t state;
    uint32_t next() {
        state = state * 1664525u + 1013904223u;
        return state >> 8;
    }
};

// One damaged copy of `base`: cut short, bits flipped, a span overwritten,
// zeroed, filled with 0xFF (every byte a frame header's first), or doubled.
Bytes damaged(const Bytes& base, Rng& rng) {
    Bytes b = base;
    if (b.empty()) return b;
    // Half the damage lands in the first 64 bytes, where the headers are.
    auto where = [&]() -> size_t {
        const size_t limit = (rng.next() & 1u) ? std::min<size_t>(64, b.size()) : b.size();
        return rng.next() % limit;
    };
    switch (rng.next() % 6) {
    case 0:
        b.resize(rng.next() % (b.size() + 1));
        break;
    case 1:
        for (uint32_t n = 1 + rng.next() % 8; n > 0; --n) {
            b[where()] ^= static_cast<uint8_t>(1u << (rng.next() % 8));
        }
        break;
    case 2:
    case 3:
    case 4: {
        const size_t at = where();
        const size_t len = std::min<size_t>(1 + rng.next() % 64, b.size() - at);
        const uint32_t kind = rng.next() % 3;
        for (size_t i = 0; i < len; ++i) {
            b[at + i] = kind == 0 ? static_cast<uint8_t>(rng.next()) : (kind == 1 ? uint8_t{0} : uint8_t{0xFF});
        }
        break;
    }
    default: {
        const size_t at = where();
        const size_t len = std::min<size_t>(1 + rng.next() % 256, b.size() - at);
        const Bytes span(b.begin() + static_cast<std::ptrdiff_t>(at),
                         b.begin() + static_cast<std::ptrdiff_t>(at + len));
        b.insert(b.begin() + static_cast<std::ptrdiff_t>(at), span.begin(), span.end());
        break;
    }
    }
    return b;
}

// What must hold of ANY answer the decoder gives, however the input was damaged.
// Returns false (and says why) when it does not.
bool decoderAnswerIsSane(bool ok, const detail::Mp3Pcm& out, const std::string& reason, size_t cap,
                         std::string& why) {
    if (!ok) {
        if (reason.empty()) why = "refused without a reason";
        else if (out.channels != 0 || !out.pcm.empty()) why = "refused but left audio in the output";
        return why.empty();
    }
    if (out.channels < 1 || out.channels > 2) why = "channel count " + std::to_string(out.channels);
    else if (out.sampleRate < 8000 || out.sampleRate > 48000) why = "sample rate " + std::to_string(out.sampleRate);
    else if (out.pcm.empty()) why = "accepted with no audio";
    else if (out.pcm.size() % (2u * out.channels) != 0) why = "a partial frame of PCM";
    else if (out.pcm.size() > cap) why = "more PCM than the cap";
    else if (out.pcm.capacity() > cap) why = "more capacity than the cap";
    return why.empty();
}

} // namespace

static void testTheDecoderReadsAStereoToneFaithfully() {
    // Fails under: the sample bytes written high byte first (peak and both
    // frequencies are nonsense); the channel count recorded as 1 (the channel
    // check and the length); the encoder delay not trimmed (the length); the last
    // chunk of the output dropped (the length).
    const Bytes mp3 = stereoTagged();
    detail::Mp3Pcm out;
    std::string reason;
    const bool ok = detail::DecodeMp3(mp3.data(), mp3.size(), out, reason);
    CHECK_MSG(ok, reason);
    if (!ok) return;

    CHECK_EQ(out.channels, uint16_t{2});
    CHECK_EQ(out.sampleRate, uint32_t{44100});
    // EXACT, not within a frame: dr_mp3 trims what the LAME header names, which
    // leaves the 13230 frames that were encoded. This is the engine's claim about
    // gapless loops, and the one place the decoder's trimming is pinned.
    CHECK_EQ(out.pcm.size(), size_t{13230} * 4);

    const ToneStats left = measureTone(out.pcm, 2, 0, 44100);
    const ToneStats right = measureTone(out.pcm, 2, 1, 44100);
    CHECK_MSG(within(left.hz, 440.0, 0.01), "left is 440 Hz, got " + std::to_string(left.hz));
    CHECK_MSG(within(right.hz, 880.0, 0.01), "right is 880 Hz, got " + std::to_string(right.hz));
    // Encoded at 16384. A lossy codec lands within a few percent (15835 and
    // 15980 here); 10% is the allowance, and a byte-swapped or mis-scaled sample
    // is nowhere near it.
    CHECK_MSG(left.peak >= 14745 && left.peak <= 18022, "left peak " + std::to_string(left.peak));
    CHECK_MSG(right.peak >= 14745 && right.peak <= 18022, "right peak " + std::to_string(right.peak));
}

static void testTheDecoderReadsAMonoMpeg2Stream() {
    // The other MPEG version: 576-sample frames, half the sample rate, one channel.
    // Fails under: the channel count recorded as 2 (the channel check, and the
    // damaged-stream and load tests that read this stream); a sample rate fixed at
    // 44100; the encoder delay not trimmed (the length).
    const Bytes mp3 = monoTagged();
    detail::Mp3Pcm out;
    std::string reason;
    const bool ok = detail::DecodeMp3(mp3.data(), mp3.size(), out, reason);
    CHECK_MSG(ok, reason);
    if (!ok) return;

    CHECK_EQ(out.channels, uint16_t{1});
    CHECK_EQ(out.sampleRate, uint32_t{22050});
    CHECK_EQ(out.pcm.size(), size_t{6615} * 2);
    const ToneStats tone = measureTone(out.pcm, 1, 0, 22050);
    CHECK_MSG(within(tone.hz, 1000.0, 0.01), "1000 Hz, got " + std::to_string(tone.hz));
    CHECK_MSG(tone.peak >= 14745 && tone.peak <= 18022, "peak " + std::to_string(tone.peak));
}

static void testAStreamWithoutALameHeaderIsNotTrimmed() {
    // No header, so nothing to trim by: all 13 frames, 13 * 1152 samples, and the
    // same audio the tagged stream has.
    // Fails under: a trim applied where the stream names none (a fixed skip of
    // LAME's usual 1105 samples).
    const Bytes mp3 = stereoUntagged();
    detail::Mp3Pcm out;
    std::string reason;
    const bool ok = detail::DecodeMp3(mp3.data(), mp3.size(), out, reason);
    CHECK_MSG(ok, reason);
    if (!ok) return;
    CHECK_EQ(out.channels, uint16_t{2});
    CHECK_EQ(out.sampleRate, uint32_t{44100});
    CHECK_EQ(out.pcm.size(), size_t{13} * 1152 * 4);
    const ToneStats right = measureTone(out.pcm, 2, 1, 44100);
    CHECK_MSG(within(right.hz, 880.0, 0.01), "right is 880 Hz, got " + std::to_string(right.hz));
}

static void testTagsAroundAStreamAreSkipped() {
    // An ID3v2 tag in front and an ID3v1 tag behind change nothing about the
    // audio: byte-identical PCM. Both are common on files from a tagger.
    // Fails under: dr_mp3 not skipping the ID3v2 tag (mutated in a scratch copy of
    // the header: the audio then differs, whatever the loader does). There is no
    // engine code of ours to mutate here, so this is the guard for an upgrade of
    // the vendored decoder.
    const Bytes plain = stereoTagged();
    detail::Mp3Pcm reference;
    std::string reason;
    const bool plainOk = decode(plain, reference, reason);
    CHECK_MSG(plainOk, reason);

    detail::Mp3Pcm withFront;
    const bool frontOk = decode(withId3v2(plain, 300), withFront, reason);
    CHECK_MSG(frontOk, reason);
    CHECK_MSG(withFront.pcm == reference.pcm, "an ID3v2 tag in front changes the audio");

    detail::Mp3Pcm withBack;
    const bool backOk = decode(withId3v1(plain), withBack, reason);
    CHECK_MSG(backOk, reason);
    CHECK_MSG(withBack.pcm == reference.pcm, "an ID3v1 tag behind changes the audio");

    detail::Mp3Pcm withBoth;
    const bool bothOk = decode(withId3v1(withId3v2(plain, 40)), withBoth, reason);
    CHECK_MSG(bothOk, reason);
    CHECK_MSG(withBoth.pcm == reference.pcm, "both tags together change the audio");
}

static void testAnAbsurdLengthInTheHeaderIsNotBelieved() {
    // The Info frame says how many frames the stream has. A hostile file says
    // billions; what the decoder produces and allocates comes from the frames that
    // are actually there, never from the claim.
    // Fails under: sizing the output from the header's count (a reserve of the
    // claimed length throws, and the suite stops).
    const size_t cap = detail::kMp3MaxPcmBytes;
    const uint32_t claims[] = {0u, 1u, 13u, 0x7FFFFFFEu, 0xFFFFFFFFu};
    for (const uint32_t claim : claims) {
        const Bytes mp3 = withClaimedFrameCount(stereoTagged(), claim);
        detail::Mp3Pcm out;
        std::string reason;
        const bool ok = detail::DecodeMp3(mp3.data(), mp3.size(), out, reason);
        std::string why;
        CHECK_MSG(decoderAnswerIsSane(ok, out, reason, cap, why),
                  "a frame count of " + std::to_string(claim) + ": " + why);
        if (ok) {
            // There are 13 audio frames in the stream. Whatever is claimed, no
            // more than that can come out.
            CHECK_MSG(out.pcm.size() <= size_t{13} * 1152 * 4,
                      "a frame count of " + std::to_string(claim) + " produced " +
                          std::to_string(out.pcm.size()) + " bytes");
            CHECK_MSG(out.pcm.capacity() <= size_t{4} * 1024 * 1024,
                      "a frame count of " + std::to_string(claim) + " allocated " +
                          std::to_string(out.pcm.capacity()) + " bytes");
        }
    }
}

static void testTheDecoderRefusesWhatIsNotAnMp3WithAReason() {
    // Fails under: no check for an empty input (dr_mp3 refuses it too, but with
    // the "not an MP3" wording, and the first assertion pins the plainer one); an
    // `out` that is not emptied on failure; the INT_MAX check removed (the last
    // case, which would hand dr_mp3 a length it cannot count, and the suite
    // crashes); an empty result accepted (the Info-only stream).
    detail::Mp3Pcm out;
    std::string reason;

    out.channels = 2;
    out.pcm.assign(8, 1);
    CHECK(!detail::DecodeMp3(nullptr, 0, out, reason));
    CHECK_MSG(reason == "is empty", "nothing at all: " + reason);
    CHECK_MSG(out.channels == 0 && out.pcm.empty(), "a refusal leaves the output empty");

    const Bytes junk = garbageWithoutSync();
    out.pcm.assign(8, 1);
    CHECK(!detail::DecodeMp3(junk.data(), junk.size(), out, reason));
    CHECK_MSG(reason.find("not an MP3") != std::string::npos, "4 KB of text: " + reason);
    CHECK_MSG(out.pcm.empty(), "and the output is empty");

    // Fewer bytes than a frame header and an ID3 header together.
    const Bytes tiny = bytesOf(Mp3Fixtures::kStereo44k, 6);
    CHECK(!detail::DecodeMp3(tiny.data(), tiny.size(), out, reason));
    CHECK_MSG(!reason.empty(), "six bytes of a stream");

    // Only the Info frame: a valid frame, and no audio behind it.
    const Bytes infoOnly = bytesOf(Mp3Fixtures::kStereo44k, kStereoInfoFrameBytes);
    CHECK(!detail::DecodeMp3(infoOnly.data(), infoOnly.size(), out, reason));
    CHECK_MSG(!reason.empty() && out.pcm.empty(), "a stream that is only its header: " + reason);

    if constexpr (sizeof(std::size_t) > 4) {
        // A length past INT_MAX over a few bytes: the check has to come before
        // anything reads, since the bytes are not there to read.
        const size_t claimed = static_cast<size_t>(INT_MAX) + 1;
        const Bytes small = stereoTagged();
        CHECK(!detail::DecodeMp3(small.data(), claimed, out, reason));
        CHECK_MSG(reason.find("too large") != std::string::npos, "past INT_MAX: " + reason);
    }
}

static void testATruncatedStreamDecodesAsFarAsItGoes() {
    // Cut anywhere, the decoder must not crash and must give one of two answers:
    // a refusal with a reason, or audio no longer than the whole stream's. Cut in
    // the middle it gives the frames that are there (LoadOgg does the same with
    // Vorbis).
    // Fails under: any read past the end of the input (run under ASan/UBSan, where
    // this loop is the test); a decoder that treats a short pull as an error and so
    // refuses a stream that was merely cut; an empty result accepted.
    for (const Bytes& whole : {stereoTagged(), monoTagged()}) {
        detail::Mp3Pcm full;
        std::string reason;
        const bool wholeOk = decode(whole, full, reason);
        CHECK_MSG(wholeOk, reason);

        size_t refused = 0;
        size_t shorter = 0;
        std::string firstProblem;
        for (size_t len = 0; len <= whole.size(); ++len) {
            detail::Mp3Pcm out;
            const bool ok = detail::DecodeMp3(whole.data(), len, out, reason);
            std::string why;
            if (!decoderAnswerIsSane(ok, out, reason, detail::kMp3MaxPcmBytes, why)) {
                if (firstProblem.empty()) firstProblem = "length " + std::to_string(len) + ": " + why;
            } else if (ok && out.pcm.size() > full.pcm.size()) {
                if (firstProblem.empty()) firstProblem = "length " + std::to_string(len) + " decodes to MORE than the whole";
            }
            if (!ok) ++refused;
            else if (out.pcm.size() < full.pcm.size()) ++shorter;
        }
        CHECK_MSG(firstProblem.empty(), firstProblem);
        // Both kinds of answer happen: the stream cut inside its first frames is
        // refused, and cut later it is shorter. A loop that never saw either would
        // be testing nothing.
        CHECK_MSG(refused > 0 && shorter > 0, "refused " + std::to_string(refused) + ", shorter " +
                                                std::to_string(shorter));
    }

    // And the midpoint, concretely: audio, shorter than the whole.
    const Bytes whole = stereoTagged();
    detail::Mp3Pcm full;
    detail::Mp3Pcm half;
    std::string reason;
    const bool fullOk = decode(whole, full, reason);
    CHECK_MSG(fullOk, reason);
    const bool ok = detail::DecodeMp3(whole.data(), whole.size() / 2, half, reason);
    CHECK_MSG(ok, "half of a stream: " + reason);
    CHECK_MSG(ok && !half.pcm.empty() && half.pcm.size() < full.pcm.size(), "and it is shorter");
}

static void testTheDecodedSizeIsCapped() {
    // The cap is exact: a stream that decodes to S bytes is refused at S - 1 and
    // accepted at S. 14976 frames of 16-bit stereo here.
    // Fails under: the cap check removed (the S - 1 case decodes); the cap made
    // exclusive (the S case is refused); the growth not held to the cap (the
    // capacity check).
    const Bytes mp3 = stereoUntagged();
    detail::Mp3Pcm all;
    std::string reason;
    const bool allOk = decode(mp3, all, reason);
    CHECK_MSG(allOk, reason);
    const size_t s = all.pcm.size();
    CHECK_EQ(s, size_t{14976} * 4);

    detail::Mp3Pcm out;
    CHECK(!detail::DecodeMp3(mp3.data(), mp3.size(), out, reason, s - 1));
    CHECK_MSG(reason.find("more than " + std::to_string(s - 1)) != std::string::npos,
              "the reason says what the cap was: " + reason);
    CHECK_MSG(out.pcm.empty(), "and nothing is kept");

    const bool exactOk = decode(mp3, out, reason, s);
    CHECK_MSG(exactOk, reason);
    CHECK_EQ(out.pcm.size(), s);
    // The allocation is held to the cap too, not just the size: a clamped
    // reserve, since a vector would grow 64 KiB past it by doubling.
    CHECK_MSG(out.pcm.capacity() <= s, "capacity " + std::to_string(out.pcm.capacity()) + " exceeds the cap " +
                                          std::to_string(s));

    // The default cap is a bound a game can live with and a hostile file cannot
    // abuse: under a gigabyte, over any clip anyone ships.
    CHECK(detail::kMp3MaxPcmBytes >= size_t{64} * 1024 * 1024);
    CHECK(detail::kMp3MaxPcmBytes <= size_t{1024} * 1024 * 1024);
}

static void testAllocationNeverExceedsTheCap() {
    // A longer decode, so the buffer grows several times: eleven copies of the
    // untagged stream. The cap is set 1000 bytes above what it decodes to, where
    // plain doubling from the 64 KiB first buffer would end at 1 MiB.
    // Fails under: the clamp in the growth removed (capacity is then 1 MiB).
    Bytes mp3;
    for (int i = 0; i < 11; ++i) mp3 = concat(mp3, stereoUntagged());

    detail::Mp3Pcm all;
    std::string reason;
    const bool allOk = decode(mp3, all, reason);
    CHECK_MSG(allOk, reason);
    const size_t cap = all.pcm.size() + 1000;
    CHECK_MSG(all.pcm.size() > 500 * 1024, "long enough to grow the buffer past 512 KiB");

    detail::Mp3Pcm out;
    const bool cappedOk = decode(mp3, out, reason, cap);
    CHECK_MSG(cappedOk, reason);
    CHECK_EQ(out.pcm.size(), all.pcm.size());
    CHECK_MSG(out.pcm.capacity() <= cap,
              "capacity " + std::to_string(out.pcm.capacity()) + " exceeds the cap " + std::to_string(cap));
}

static void testAFormatChangeIsRefused() {
    // A stereo 44.1 kHz stream with a mono 22.05 kHz one behind it. The rate and
    // channel count were read from the first frame, so playing the rest would be
    // wrong; the Media Foundation path refuses this by name and so does this one.
    // The other format is at the END, where the last pull sees it however long the
    // pulls are: how often the check runs is pinned by the test after this one.
    // Fails under: the format check after each pull removed (the stream decodes,
    // its second half at the wrong speed).
    const Bytes mp3 = concat(stereoUntagged(), monoTagged());
    detail::Mp3Pcm out;
    std::string reason;
    const bool ok = detail::DecodeMp3(mp3.data(), mp3.size(), out, reason);
    CHECK_MSG(!ok, "a stream that changes format is not played as one format");
    CHECK_MSG(reason.find("format") != std::string::npos, "and the reason says why: " + reason);
    CHECK_MSG(out.pcm.empty(), "with nothing kept");
}

static void testAFormatChangeInTheMiddleIsRefused() {
    // The format is checked once per pull of the decoder's output, so a stretch of
    // another format with the first format on both sides of it is caught only if
    // some pull ENDS inside the stretch. These are such streams: 13 or 14 frames of
    // one format, 14 or 15 of another, 13 or 14 of the first again.
    //
    // dr_mp3 decodes a stretch of another format only when it is long. It
    // resynchronises past a frame whose neighbours do not match and wants ten that
    // do, so ten frames of 22.05 kHz mono inside a stereo stream are dropped (the
    // clip lacks them, and nothing is wrong with what is left) and eleven are
    // decoded (measured, pulls of 384 to 65536 frames). Eleven frames of the
    // shortest kind this test has (576 samples; Layer I's 384 are in no fixture) are
    // about 5760 samples. A pull no longer than that cannot step over one; a longer
    // pull can, if the stretch happens to lie between two of its ends, and where it
    // does depends on where they fall. These three streams are placed so that it
    // does from 12288 frames up: mono inside stereo is accepted at 12288, the 24 kHz
    // one at 16384 and all three at 24576 and above (measured). Pulls of 384 to 8192
    // frames pass all three. Those under about 5760 could not fail any stream; for
    // the ones above it, up to about 11500, a stream with the stretch placed between
    // two of the pull's ends (the length of the lead-in swept) would, and this test
    // does not have one.
    // Fails under: the pull made 12288 frames or more (the stream decodes, its
    // middle at the wrong speed).
    const Bytes stereo = stereoUntagged();
    const Bytes mono22 = monoUntagged();
    const Bytes mono24 = mono24Untagged();

    struct Case {
        const char* what;
        Bytes stream;
    };
    const Case cases[] = {
        {"24 kHz mono inside 22.05 kHz mono (the rate alone)", concat(concat(mono22, mono24), mono22)},
        {"mono inside stereo", concat(concat(stereo, mono22), stereo)},
        {"stereo inside mono", concat(concat(mono22, stereo), mono22)},
    };
    for (const Case& c : cases) {
        const std::string label = std::string(c.what) + ": ";
        detail::Mp3Pcm out;
        std::string reason;
        const bool ok = decode(c.stream, out, reason);
        CHECK_MSG(!ok, label + "a stretch of another format is not played as the first");
        CHECK_MSG(reason.find("format") != std::string::npos, label + "and the reason says why: " + reason);
        CHECK_MSG(out.pcm.empty(), label + "with nothing kept");
    }

    // The same joins with nothing different in the middle decode: it is the format,
    // not the seams between the copies, that the refusals above are about.
    detail::Mp3Pcm out;
    std::string reason;
    const bool monoOk = decode(concat(concat(mono22, mono22), mono22), out, reason);
    CHECK_MSG(monoOk && out.channels == 1 && out.sampleRate == 22050, "three copies of the mono stream: " + reason);
    const bool stereoOk = decode(concat(concat(stereo, stereo), stereo), out, reason);
    CHECK_MSG(stereoOk && out.channels == 2 && out.sampleRate == 44100, "three copies of the stereo stream: " + reason);
}

static void testDamagedStreamsNeverBreakTheDecoder() {
    // Fixed seed, so a failure repeats. Four streams, damaged six ways. The
    // invariants are those of decoderAnswerIsSane; the streams are small, so a
    // thousand and more decodes take well under a second, and under ASan and UBSan
    // (CI's sanitizer job) this is the test that would show a read past the end.
    // Fails under: any change that lets damage through to an unchecked read, a
    // partial frame of PCM or an allocation past the cap (under ASan and UBSan); an
    // empty result accepted; the channel count recorded wrongly for the mono stream.
    const Bytes streams[] = {stereoTagged(), stereoUntagged(), monoTagged(), withId3v2(stereoTagged(), 64)};
    Rng rng{0x5EEDu};
    size_t accepted = 0;
    size_t refused = 0;
    std::string firstProblem;
    for (int i = 0; i < 1600; ++i) {
        const Bytes mp3 = damaged(streams[static_cast<size_t>(i) % 4], rng);
        detail::Mp3Pcm out;
        std::string reason;
        const bool ok = detail::DecodeMp3(mp3.data(), mp3.size(), out, reason);
        std::string why;
        if (!decoderAnswerIsSane(ok, out, reason, detail::kMp3MaxPcmBytes, why) && firstProblem.empty()) {
            firstProblem = "case " + std::to_string(i) + ": " + why;
        }
        (ok ? accepted : refused) += 1;
    }
    CHECK_MSG(firstProblem.empty(), firstProblem);
    // Both answers have to happen, or the damage is testing nothing. Most of it is
    // survived - dr_mp3 resynchronises past a bad frame - and what is refused is
    // the streams cut or struck down to nothing a decoder could start from (1550
    // and 50 at this seed).
    CHECK_MSG(accepted > 100 && refused > 10,
              "accepted " + std::to_string(accepted) + ", refused " + std::to_string(refused));
}

static void testTheAlignmentHelperFindsAKnownShift() {
    // The Windows comparison is only as good as this: a delayed copy of a noisy
    // signal must be found at the delay, in either direction, and its error must
    // be the noise that was added and nothing else.
    // Fails under: the lag taken with the opposite sign, or the error measured
    // over the unaligned samples.
    Rng rng{12345u};
    std::vector<int16_t> a(30000);
    for (auto& v : a) v = static_cast<int16_t>(static_cast<int>(rng.next() % 16000) - 8000);

    std::vector<int16_t> late(a.size(), 0);   // late[i + 300] = a[i], plus +-3 of noise
    std::vector<int16_t> early(a.size(), 0);  // early[i] = a[i + 250]
    for (size_t i = 0; i < a.size(); ++i) {
        if (i >= 300) late[i] = static_cast<int16_t>(a[i - 300] + static_cast<int>(rng.next() % 7) - 3);
        if (i + 250 < a.size()) early[i] = a[i + 250];
    }

    const Alignment l = alignAndCompare(a, late, 1, 2400);
    CHECK_EQ(l.lag, 300);
    CHECK_MSG(l.normalizedError() > 0.0 && l.normalizedError() < 0.002,
              "the noise is 0.03% of the signal, got " + std::to_string(l.normalizedError()));
    CHECK_MSG(l.correlation > 0.9999, "correlation " + std::to_string(l.correlation));

    const Alignment e = alignAndCompare(a, early, 1, 2400);
    CHECK_EQ(e.lag, -250);
    CHECK_NEAR(static_cast<float>(e.rmsError), 0.0f);

    const Alignment same = alignAndCompare(a, a, 1, 2400);
    CHECK_EQ(same.lag, 0);
    CHECK_NEAR(static_cast<float>(same.rmsError), 0.0f);
    CHECK_EQ(same.overlapFrames, a.size());

    // Two channels: the channel with the signal in it decides the lag, and both
    // are measured.
    std::vector<int16_t> stereo(a.size() * 2);
    for (size_t i = 0; i < a.size(); ++i) {
        stereo[2 * i] = a[i];
        stereo[2 * i + 1] = static_cast<int16_t>(-a[i]);
    }
    const Alignment s = alignAndCompare(stereo, stereo, 2, 2400);
    CHECK_EQ(s.lag, 0);
    CHECK_NEAR(static_cast<float>(s.correlation), 1.0f);

    // Nothing like each other: a poor correlation, reported as such rather than
    // forced to look good.
    std::vector<int16_t> other(a.size());
    for (auto& v : other) v = static_cast<int16_t>(static_cast<int>(rng.next() % 16000) - 8000);
    const Alignment unrelated = alignAndCompare(a, other, 1, 2400);
    CHECK_MSG(unrelated.correlation < 0.5, "unrelated noise correlates " + std::to_string(unrelated.correlation));
}

static void testTheToneMeasurementSurvivesALeadInOfSilence() {
    // What Media Foundation returned for the stream with a LAME header: a frame of
    // silence where dr_mp3 drops the Info frame, the codec's whole encoder delay,
    // and the first 528 samples of it cut. Built here from dr_mp3's own decode of the
    // stream without the header, so the tone has the lead-in the Windows clip had
    // (about 1700 frames before it) and the measurement can be checked on any
    // platform. With the estimator that counted crossings from a fixed margin this
    // read 450.6 Hz for the 440 Hz tone.
    // Fails under: the crossings counted outside the part of the clip where the
    // tone is at its strength (a fixed margin from each end).
    Bytes untagged = stereoTagged();
    untagged.erase(untagged.begin(), untagged.begin() + static_cast<std::ptrdiff_t>(kStereoInfoFrameBytes));
    detail::Mp3Pcm whole;
    std::string reason;
    const bool ok = decode(untagged, whole, reason);
    CHECK_MSG(ok, reason);
    if (!ok) return;

    Bytes leadIn(size_t{1152 - 528} * 4, 0);   // the Info frame, less the 528 samples cut
    leadIn.insert(leadIn.end(), whole.pcm.begin(), whole.pcm.end());
    CHECK_EQ(leadIn.size() / 4, size_t{15600});   // the length the Windows clip had

    const ToneStats left = measureTone(leadIn, 2, 0, 44100);
    const ToneStats right = measureTone(leadIn, 2, 1, 44100);
    CHECK_MSG(within(left.hz, 440.0, 0.01), "left is 440 Hz, got " + std::to_string(left.hz));
    CHECK_MSG(within(right.hz, 880.0, 0.01), "right is 880 Hz, got " + std::to_string(right.hz));

    // And without any tone at all there is nothing to report, rather than a
    // frequency made of noise.
    const Bytes silence(4000, 0);
    CHECK_MSG(measureTone(silence, 2, 0, 44100).hz == 0.0, "silence has no frequency");
}

static void testTheComparisonFindsATrimmedStartOnRealCodecOutput() {
    // The Windows half of the comparison, rehearsed where both sides are dr_mp3.
    // The same audio is decoded with its LAME header (trimmed by 1105 samples at
    // the front) and without (the whole of it), which is the shape of the answer
    // when a decoder keeps the delay that another trims: the second is the first
    // delayed by kLameFrontTrim, sample for sample. This runs the window choice,
    // the lag search and the overlap arithmetic on real codec output of two pure
    // tones, where a periodic signal could make a wrong lag win.
    // Fails under: the lag taken with the opposite sign, or the error measured over
    // the unaligned samples.
    struct Stream {
        const char* name;
        Bytes tagged;
        unsigned channels;
        size_t infoFrameBytes;
    };
    const Stream streams[] = {
        {"stereo 44.1 kHz", stereoTagged(), 2, kStereoInfoFrameBytes},
        {"mono 22.05 kHz", monoTagged(), 1, kMonoInfoFrameBytes},
    };
    const int trim = static_cast<int>(kLameFrontTrim);
    for (const Stream& s : streams) {
        const std::string label = std::string(s.name) + ": ";
        Bytes untagged = s.tagged;
        untagged.erase(untagged.begin(), untagged.begin() + static_cast<std::ptrdiff_t>(s.infoFrameBytes));
        detail::Mp3Pcm trimmed;
        detail::Mp3Pcm whole;
        std::string reason;
        const bool trimmedOk = decode(s.tagged, trimmed, reason);
        CHECK_MSG(trimmedOk, label + reason);
        const bool wholeOk = decode(untagged, whole, reason);
        CHECK_MSG(wholeOk, label + reason);
        if (!trimmedOk || !wholeOk) continue;

        const std::vector<int16_t> a = samplesOf(trimmed.pcm);
        const std::vector<int16_t> b = samplesOf(whole.pcm);
        const Alignment forward = alignAndCompare(a, b, s.channels, 3473);
        CHECK_MSG(forward.lag == trim, label + "the untrimmed decode is late by " + std::to_string(forward.lag));
        CHECK_MSG(forward.rmsError == 0.0, label + "and is the same samples: error " + std::to_string(forward.rmsError));
        CHECK_MSG(forward.correlation > 0.999999, label + "correlation " + std::to_string(forward.correlation));
        CHECK_MSG(forward.overlapFrames == a.size() / s.channels,
                  label + "the whole trimmed decode lies inside the other: " + std::to_string(forward.overlapFrames));

        const Alignment backward = alignAndCompare(b, a, s.channels, 3473);
        CHECK_MSG(backward.lag == -trim, label + "and the other way round it is early by " + std::to_string(backward.lag));
        CHECK_MSG(backward.rmsError == 0.0, label + "reversed: error " + std::to_string(backward.rmsError));
    }
}

static void testLoadMp3AgreesWithTheDecoder() {
    // The engine's own load against its own decoder, on each fixture: the same
    // bytes on every platform. On Windows LoadMp3System too: the same rate and
    // channels, a length within the allowance above, a waveform within
    // kMaxNormalizedRmsError once lined up, and the same tone.
    // Fails under: LoadMp3 changing what the decoder returned, or asking another
    // decoder (on Windows this failed while it asked Media Foundation); the
    // decoder's channel count or rate recorded wrongly; on Windows, a Media
    // Foundation load that disagrees with dr_mp3 about what the stream says.
    struct Case {
        const char* name;
        Bytes bytes;
        bool lameHeader;
        unsigned channels;
        uint32_t rate;
        double leftHz;
        double rightHz;
    };
    const Case cases[] = {
        {"stereo with a LAME header", stereoTagged(), true, 2, 44100, 440.0, 880.0},
        {"stereo without one", stereoUntagged(), false, 2, 44100, 440.0, 880.0},
        {"mono, MPEG-2", monoTagged(), true, 1, 22050, 1000.0, 0.0},
        {"stereo with ID3 tags", withId3v1(withId3v2(stereoTagged(), 200)), true, 2, 44100, 440.0, 880.0},
    };

    for (const Case& c : cases) {
        const std::string label = std::string(c.name) + ": ";
        const std::string path = freshTempPath("test_audio_mp3_", ".mp3");
        writeBinary(path, c.bytes);
        const Mp3Comparison r = compareWithDecoder(path, &AudioClip::LoadMp3);
#if defined(_WIN32)
        const Mp3Comparison system = compareWithDecoder(path, &AudioClip::LoadMp3System);
#endif
        std::remove(path.c_str());

        // What holds of a clip from either loader: the stream's format, and the tone that was encoded.
        const auto checkClip = [&](const Mp3Comparison& got, const std::string& who) {
            CHECK_EQ(got.clip.bitsPerSample, uint16_t{16});
            CHECK_MSG(got.clip.valid(), who + "the clip is valid");
            CHECK_EQ(got.clip.channels, static_cast<uint16_t>(c.channels));
            CHECK_EQ(got.clip.sampleRate, c.rate);
            CHECK_EQ(got.decoded.channels, got.clip.channels);
            CHECK_EQ(got.decoded.sampleRate, got.clip.sampleRate);
            const ToneStats left = measureTone(got.clip.pcm, c.channels, 0, c.rate);
            CHECK_MSG(within(left.hz, c.leftHz, 0.01), who + "left " + std::to_string(left.hz) + " Hz");
            CHECK_MSG(left.peak >= 14745 && left.peak <= 18022, who + "left peak " + std::to_string(left.peak));
            if (c.channels == 2) {
                const ToneStats right = measureTone(got.clip.pcm, 2, 1, c.rate);
                CHECK_MSG(within(right.hz, c.rightHz, 0.01), who + "right " + std::to_string(right.hz) + " Hz");
            }
        };

        CHECK_MSG(r.loadOk, label + "AudioClip::LoadMp3 failed: " + r.loadError);
        CHECK_MSG(r.decodeOk, label + "the decoder failed: " + r.decodeReason);
        if (!r.loadOk || !r.decodeOk) continue;
        CHECK_MSG(r.clip.pcm == r.decoded.pcm, label + "LoadMp3 returns the decoder's bytes unchanged");
        checkClip(r, label);

#if defined(_WIN32)
        const std::string who = label + "Media Foundation: ";
        CHECK_MSG(system.loadOk, who + "AudioClip::LoadMp3System failed: " + system.loadError);
        if (!system.loadOk) continue;
        checkClip(system, who);
        const size_t systemFrames = system.clip.pcm.size() / (2u * c.channels);
        const size_t decodeFrames = system.decoded.pcm.size() / (2u * c.channels);
        const size_t difference = systemFrames > decodeFrames ? systemFrames - decodeFrames : decodeFrames - systemFrames;
        const size_t allowed = allowedLengthDifference(c.rate, c.lameHeader);
        CHECK_MSG(difference <= allowed, who + std::to_string(systemFrames) + " frames, dr_mp3 " + std::to_string(decodeFrames) +
                                             " (allowed difference " + std::to_string(allowed) + ")");
        CHECK_MSG(system.alignment.correlation >= kMinCorrelation, who + "correlation " + std::to_string(system.alignment.correlation));
        CHECK_MSG(system.alignment.normalizedError() <= kMaxNormalizedRmsError,
                  who + "normalised RMS error " + std::to_string(system.alignment.normalizedError()));
        std::printf("  note: %s: Media Foundation %zu frames, dr_mp3 %zu, lag %d, error %.4f, correlation %.5f\n", c.name,
                    systemFrames, decodeFrames, system.alignment.lag, system.alignment.normalizedError(), system.alignment.correlation);
#endif
    }
}

static void testBrokenMp3FilesAreRefusedThroughLoad() {
    // The end-to-end path: AudioClip::Load on a file, by its name. Each refusal
    // names the file, and the clip handed in comes back empty. A cut stream must
    // play as far as it goes; the other damaged ones may be refused, and either
    // answer is held to the same rules.
    // Fails under: an error that does not name the path (the prefix in LoadMp3
    // removed), a clip left holding the previous sound.
    struct Case {
        const char* what;
        Bytes bytes;
    };
    const Case mustRefuse[] = {
        {"an empty file", Bytes()},
        {"4 KB of text", garbageWithoutSync()},
        {"six bytes", bytesOf(Mp3Fixtures::kStereo44k, 6)},
    };
    for (const Case& c : mustRefuse) {
        const std::string path = freshTempPath("test_audio_mp3_refused_", ".mp3");
        writeBinary(path, c.bytes);
        AudioClip clip = someOtherClip();
        std::string error;
        const bool ok = AudioClip::Load(path, clip, error);
        std::remove(path.c_str());
        CHECK_MSG(!ok, std::string(c.what) + " is not a sound");
        CHECK_MSG(error.find(path) != std::string::npos, std::string(c.what) + ": the reason names the file: " + error);
        CHECK_MSG(!clip.valid(), std::string(c.what) + " leaves the clip empty");
#if defined(_WIN32)
        // Windows' own decoder, for the game that asks for it, keeps the same promise.
        writeBinary(path, c.bytes);
        clip = someOtherClip();
        error.clear();
        const bool systemOk = AudioClip::LoadMp3System(path, clip, error);
        std::remove(path.c_str());
        CHECK_MSG(!systemOk, std::string(c.what) + " is not a sound to Media Foundation either");
        CHECK_MSG(error.find(path) != std::string::npos, std::string(c.what) + ": and names the file: " + error);
        CHECK_MSG(!clip.valid(), std::string(c.what) + " leaves the clip empty through LoadMp3System");
#endif
    }

    // Damaged but partly there: a refusal or a clip, never a crash, and a clip is
    // never longer than the whole.
    const Bytes whole = stereoTagged();
    const size_t wholeFrames = 13 * 1152 + 1152;   // the most any decoder could find
    const Case mayDecode[] = {
        {"cut in half", bytesOf(Mp3Fixtures::kStereo44k, whole.size() / 2)},
        {"cut mid-frame", bytesOf(Mp3Fixtures::kStereo44k, whole.size() - 100)},
        {"claiming 2 billion frames", withClaimedFrameCount(whole, 0x7FFFFFFEu)},
        {"claiming 0xFFFFFFFF frames", withClaimedFrameCount(whole, 0xFFFFFFFFu)},
        {"claiming none", withClaimedFrameCount(whole, 0u)},
    };
    // What follows holds for Load, and on Windows for Windows' own decoder too.
    const std::pair<const char*, Mp3Loader> loaders[] = {
        {"Load", &AudioClip::Load},
#if defined(_WIN32)
        {"LoadMp3System", &AudioClip::LoadMp3System},
#endif
    };
    for (const auto& [loaderName, load] : loaders) {
        for (const Case& c : mayDecode) {
            const std::string what = std::string(c.what) + " through " + loaderName;
            const std::string path = freshTempPath("test_audio_mp3_damaged_", ".mp3");
            writeBinary(path, c.bytes);
            AudioClip clip = someOtherClip();
            std::string error;
            const bool ok = load(path, clip, error);
            std::remove(path.c_str());
            if (ok) {
                CHECK_MSG(clip.valid() && clip.channels == 2 && clip.sampleRate == 44100, what + ": a clip, in the stream's format");
                CHECK_MSG(clip.pcm.size() / 4 <= wholeFrames, what + ": no longer than the stream");
            } else {
                CHECK_MSG(error.find(path) != std::string::npos, what + ": the reason names the file: " + error);
                CHECK_MSG(!clip.valid(), what + ": and the clip is empty");
            }
            if (load == &AudioClip::Load && std::strstr(c.what, "cut") != nullptr) {
                CHECK_MSG(ok, what + ": dr_mp3 plays a cut stream as far as it goes");
            }
        }

        // Missing, and a directory that is called something.mp3.
        AudioClip clip = someOtherClip();
        std::string error;
        CHECK(!load("no_such_sound_file_here.mp3", clip, error));
        CHECK_MSG(error.find("no_such_sound_file_here.mp3") != std::string::npos,
                  std::string(loaderName) + ": a missing file is named: " + error);
        CHECK(!clip.valid());

        const std::string directory = tempPath("test_audio_mp3_dir_tmp.mp3");
        std::error_code ec;
        std::filesystem::create_directory(directory, ec);
        clip = someOtherClip();
        error.clear();
        CHECK_MSG(!load(directory, clip, error), std::string(loaderName) + ": a directory is not a sound");
        CHECK_MSG(error.find(directory) != std::string::npos, std::string(loaderName) + ": and is named: " + error);
        CHECK(!clip.valid());
        std::filesystem::remove(directory, ec);
    }
}

static void testAnMp3IsRecognisedWhateverTheCaseOfItsName() {
    // The extension decides the decoder, case-insensitively, as it does for .ogg.
    // Fails under: the extension compared case-sensitively for .mp3.
    const std::string path = tempPath("test_audio_mp3_case_tmp.MP3");
    writeBinary(path, stereoTagged());
    AudioClip clip;
    std::string error;
    const bool ok = AudioClip::Load(path, clip, error);
    std::remove(path.c_str());
    CHECK_MSG(ok, error);
    CHECK(clip.valid());
}

// --- FLAC, 24-bit WAV and the loops a file carries (S11, step 5) -----------------------------------------------------
//
// The files are in AudioFixtures.hpp, whose header says how each was made. Every sample of them is integer arithmetic the
// tests below regenerate (fixtureSaw), so what a decoder returns is compared with what the encoder was GIVEN and not with
// another run of the decoder: a FLAC is lossless, so the comparison is exact, byte for byte.

namespace {

using AudioFixtures::kLoopOgg;
using AudioFixtures::kLoopStartOgg;
using AudioFixtures::kMono16Flac;
using AudioFixtures::kMono16Wav;
using AudioFixtures::kMono24Flac;
using AudioFixtures::kMono24Wav;
using AudioFixtures::kSmplWav;
using AudioFixtures::kStereo16Flac;
using AudioFixtures::kThreeChannelFlac;

template <size_t N>
Bytes fixtureBytes(const uint8_t (&array)[N]) {
    return Bytes(array, array + N);
}

// The signal of AudioFixtures.hpp: a saw of 2001 steps with noise from a 31-bit linear congruential generator seeded `seed`,
// one draw (made BEFORE the sample is used) per sample.
std::vector<int32_t> fixtureSaw(size_t frames, uint32_t seed) {
    std::vector<int32_t> out(frames);
    uint32_t x = seed;
    for (size_t n = 0; n < frames; ++n) {
        x = (x * 1103515245u + 12345u) & 0x7FFFFFFFu;
        const int32_t noise = static_cast<int32_t>((x >> 16) & 0x3FFu) - 512;
        out[n] = (static_cast<int32_t>((n * 37u) % 2001u) - 1000) * 12 + noise;
    }
    return out;
}

// The 24-bit source: the 16-bit signal of seed 1 shifted up a byte, with a low byte from a generator seeded 5.
std::vector<int32_t> fixtureSaw24(size_t frames) {
    const std::vector<int32_t> s16 = fixtureSaw(frames, 1);
    std::vector<int32_t> out(frames);
    uint32_t x = 5;
    for (size_t n = 0; n < frames; ++n) {
        x = (x * 1103515245u + 12345u) & 0x7FFFFFFFu;
        out[n] = s16[n] * 256 + static_cast<int32_t>((x >> 8) & 0xFFu);
    }
    return out;
}

// The stereo source: seed 2 on the left, seed 3 negated and halved (rounding down) on the right, interleaved.
std::vector<int32_t> fixtureStereo(size_t frames) {
    const std::vector<int32_t> left = fixtureSaw(frames, 2);
    const std::vector<int32_t> right = fixtureSaw(frames, 3);
    std::vector<int32_t> out;
    for (size_t n = 0; n < frames; ++n) {
        out.push_back(left[n]);
        out.push_back((-right[n]) >> 1);
    }
    return out;
}

Bytes littleEndian(const std::vector<int32_t>& samples, unsigned bytesPerSample) {
    Bytes out;
    for (const int32_t v : samples) {
        for (unsigned b = 0; b < bytesPerSample; ++b) out.push_back(static_cast<uint8_t>((static_cast<uint32_t>(v) >> (8 * b)) & 0xFFu));
    }
    return out;
}

// What a file on disk goes through: written, loaded by its extension and removed.
bool loadFromAFile(const Bytes& bytes, const char* extension, AudioClip& clip, std::string& error) {
    const std::string path = freshTempPath("test_audio_fmt", extension);
    writeBinary(path, bytes);
    const bool ok = AudioClip::Load(path, clip, error);
    std::filesystem::remove(path);
    return ok;
}

bool loadWavBytes(const std::string& bytes, AudioClip& clip, std::string& error) {
    return loadFromAFile(Bytes(bytes.begin(), bytes.end()), ".wav", clip, error);
}

// A clip that is valid, with a loop, so that a refused load is seen to EMPTY all of it.
AudioClip aClipWithALoop() {
    AudioClip clip = aClipWithSamples();
    clip.loopStartFrame = 3;
    clip.loopEndFrame = 9;
    return clip;
}

bool isEmptyClip(const AudioClip& clip) {
    return !clip.valid() && clip.channels == 0 && clip.sampleRate == 0 && clip.bitsPerSample == 0 && clip.pcm.empty() &&
           clip.loopStartFrame == 0 && clip.loopEndFrame == 0;
}

// What must hold of ANY answer the FLAC decoder gives, however the input was damaged.
bool flacAnswerIsSane(bool ok, const detail::FlacPcm& out, const std::string& reason, size_t cap, std::string& why) {
    if (!ok) {
        if (reason.empty()) why = "refused without a reason";
        else if (out.channels != 0 || !out.pcm.empty()) why = "refused but left audio in the output";
        return why.empty();
    }
    if (out.channels < 1 || out.channels > 2) why = "channel count " + std::to_string(out.channels);
    else if (out.sampleRate == 0) why = "sample rate zero";
    else if (out.bitsPerSample != 16 && out.bitsPerSample != 24) why = "bit depth " + std::to_string(out.bitsPerSample);
    else if (out.pcm.empty()) why = "accepted with no audio";
    else if (out.pcm.size() % (static_cast<size_t>(out.channels) * (out.bitsPerSample / 8u)) != 0) why = "a partial frame of PCM";
    else if (out.pcm.size() > cap) why = "more PCM than the cap";
    else if (out.pcm.capacity() > cap) why = "more capacity than the cap";
    return why.empty();
}

// ---- WAV chunks the tests assemble ------------------------------------------------------------------------------------

std::string u32le(uint32_t v) {
    return std::string{static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF), static_cast<char>((v >> 16) & 0xFF),
                       static_cast<char>((v >> 24) & 0xFF)};
}

std::string chunkOf(const char* id, const std::string& body) {
    std::string out(id, 4);
    out += u32le(static_cast<uint32_t>(body.size()));
    out += body;
    if (body.size() & 1u) out.push_back('\0');   // chunks are word-aligned
    return out;
}

struct SmplLoop {
    uint32_t cue{0};
    uint32_t type{0};
    uint32_t start{0};
    uint32_t end{0};
    uint32_t fraction{0};
    uint32_t playCount{0};
};

// The body of a `smpl` chunk: its 36 bytes of header (the last word is the number of loops it SAYS it has) and the records.
std::string smplBody(const std::vector<SmplLoop>& loops, uint32_t declared) {
    std::string body;
    for (const uint32_t word : {0u, 0u, 45351u, 60u, 0u, 0u, 0u, declared, 0u}) body += u32le(word);
    for (const SmplLoop& loop : loops) {
        for (const uint32_t word : {loop.cue, loop.type, loop.start, loop.end, loop.fraction, loop.playCount}) body += u32le(word);
    }
    return body;
}

std::string smplChunk(const std::vector<SmplLoop>& loops) {
    return chunkOf("smpl", smplBody(loops, static_cast<uint32_t>(loops.size())));
}

// A WAV of `frames` frames of mono 16-bit PCM at 22050 Hz with `before` between the fmt and the data chunks and `after` behind.
std::string wavWithChunks(size_t frames, const std::string& before, const std::string& after, uint16_t bits = 16,
                          uint16_t channels = 1) {
    const std::string fmt = [&] {
        std::string f;
        f += std::string{1, 0};   // PCM
        f += std::string{static_cast<char>(channels), 0};
        f += u32le(22050);
        f += u32le(22050u * channels * (bits / 8u));
        f += std::string{static_cast<char>(channels * (bits / 8)), 0};
        f += std::string{static_cast<char>(bits), 0};
        return f;
    }();
    std::string body = "WAVE" + chunkOf("fmt ", fmt) + before + chunkOf("data", std::string(frames * channels * (bits / 8u), '\x05')) + after;
    return "RIFF" + u32le(static_cast<uint32_t>(body.size())) + body;
}

// What a WAV of 1000 frames with this smpl chunk (before the audio) loads as: the loop's two frames, and whether it has one.
struct LoopRead {
    bool loaded{false};
    uint64_t start{0};
    uint64_t end{0};
    bool has{false};
};

LoopRead loopOfSmpl(const std::string& smpl, size_t frames = 1000) {
    AudioClip clip;
    std::string error;
    LoopRead r;
    r.loaded = loadWavBytes(wavWithChunks(frames, smpl, ""), clip, error);
    r.start = clip.loopStartFrame;
    r.end = clip.loopEndFrame;
    r.has = clip.hasLoopPoints();
    return r;
}

} // namespace

static void testAMonoFlacDecodesToExactlyTheSamplesItWasMadeFrom() {
    // Fails under: the decoder missing; a sample read at the wrong depth or order; the clip's fields not filled in.
    const Bytes flac = fixtureBytes(kMono16Flac);
    AudioClip clip = aClipWithSamples();
    std::string error;
    const bool ok = loadFromAFile(flac, ".flac", clip, error);
    CHECK_MSG(ok, error);
    if (!ok) return;
    CHECK_EQ(static_cast<unsigned>(clip.channels), 1u);
    CHECK_EQ(clip.sampleRate, 22050u);
    CHECK_EQ(static_cast<unsigned>(clip.bitsPerSample), 16u);
    CHECK_EQ(clip.frames(), uint64_t{1000});
    // Against what the encoder was given...
    CHECK_MSG(clip.pcm == littleEndian(fixtureSaw(1000, 1), 2), "the decoded samples are the source's, bit for bit");
    // ...and against the WAV it was made from, through the other loader.
    AudioClip twin;
    CHECK_MSG(loadFromAFile(fixtureBytes(kMono16Wav), ".wav", twin, error), error);
    CHECK(twin.pcm == clip.pcm);
    CHECK(twin.sampleRate == clip.sampleRate && twin.channels == clip.channels && twin.bitsPerSample == clip.bitsPerSample);
    // No loop: a FLAC carries none this engine reads.
    CHECK(clip.loopStartFrame == 0 && clip.loopEndFrame == 0 && !clip.hasLoopPoints());
}

static void testLoadFlacIsWhatLoadDoesForAFlacName() {
    // Fails under: the route missing in Load; LoadFlac not leaving the clip as Load does.
    const std::string path = freshTempPath("test_audio_direct", ".flac");
    writeBinary(path, fixtureBytes(kMono16Flac));
    AudioClip viaLoad;
    AudioClip direct;
    std::string error;
    const bool a = AudioClip::Load(path, viaLoad, error);
    CHECK_MSG(a, error);
    const bool b = AudioClip::LoadFlac(path, direct, error);
    CHECK_MSG(b, error);
    std::filesystem::remove(path);
    CHECK(viaLoad.pcm == direct.pcm && viaLoad.valid());
}

static void testAStereoFlacKeepsItsChannelsApart() {
    // Fails under: the channels interleaved the wrong way round; a stereo file read as mono.
    AudioClip clip;
    std::string error;
    const bool ok = loadFromAFile(fixtureBytes(kStereo16Flac), ".flac", clip, error);
    CHECK_MSG(ok, error);
    if (!ok) return;
    CHECK_EQ(static_cast<unsigned>(clip.channels), 2u);
    CHECK_EQ(clip.sampleRate, 8000u);
    CHECK_EQ(clip.frames(), uint64_t{500});
    CHECK_MSG(clip.pcm == littleEndian(fixtureStereo(500), 2), "left and right as they were written");
}

static void testMoreThanTwoChannelsAreRefusedByName() {
    // Fails under: the channel check missing (the backends compute their block alignment from it).
    AudioClip clip = aClipWithALoop();
    std::string error;
    const std::string path = freshTempPath("test_audio_three", ".flac");
    writeBinary(path, fixtureBytes(kThreeChannelFlac));
    const bool ok = AudioClip::Load(path, clip, error);
    std::filesystem::remove(path);
    CHECK_MSG(!ok, "a three-channel FLAC is refused");
    CHECK_MSG(error.find(path) != std::string::npos, "the reason names the file: " + error);
    CHECK_MSG(error.find("unsupported channel count 3") != std::string::npos, "and the count: " + error);
    CHECK_MSG(isEmptyClip(clip), "and the clip is left empty");
}

static void testA24BitWavIsReadAtTheRightLevel() {
    // Fails under: 24-bit refused (as it was); the three bytes read in the wrong order or without the sign; the clip's depth
    // not kept as 24.
    AudioClip clip = aClipWithALoop();
    std::string error;
    const bool ok = loadFromAFile(fixtureBytes(kMono24Wav), ".wav", clip, error);
    CHECK_MSG(ok, error);
    if (!ok) return;
    CHECK_EQ(static_cast<unsigned>(clip.bitsPerSample), 24u);
    CHECK_EQ(static_cast<unsigned>(clip.channels), 1u);
    CHECK_EQ(clip.frames(), uint64_t{1000});
    CHECK_EQ(clip.pcm.size(), size_t{3000});
    CHECK_MSG(clip.pcm == littleEndian(fixtureSaw24(1000), 3), "three bytes a sample, as written");

    // The level the MIXER reads: rate 48000 so that the step is one frame, centre pan, so every output frame is the clip's
    // frame times the constant-power side.
    clip.sampleRate = 48000;
    AudioMixer mixer(48000, 2);
    const AudioMixer::VoiceId voice = mixer.Add(clip, false, 1.0f, 1.0f);
    CHECK(voice != AudioMixer::kInvalidVoice);
    std::vector<float> out(2 * 1000);
    mixer.Mix(out.data(), 1000);
    const std::vector<int32_t> source = fixtureSaw24(1000);
    const float centre = 0.70710678118654752f;
    bool level = true;
    float peak = 0.0f;
    for (size_t i = 0; i < 1000; ++i) {
        const float expected = static_cast<float>(source[i]) / 8388608.0f * centre;
        level = level && std::fabs(out[2 * i] - expected) <= 1e-6f;
        peak = std::max(peak, std::fabs(out[2 * i]));
    }
    CHECK_MSG(level, "every frame is the 24-bit sample over 2^23, as a 16-bit one is over 2^15");
    CHECK_MSG(peak > 0.1f && peak < 0.4f, "and the signal is audible and not full scale: " + std::to_string(peak));
}

static void testA24BitFlacIsTheSamplesOfItsWav() {
    // Fails under: a 24-bit FLAC returned as 16 (the low byte lost), or its samples left-justified in 32 bits.
    AudioClip flac;
    AudioClip wav;
    std::string error;
    CHECK_MSG(loadFromAFile(fixtureBytes(kMono24Flac), ".flac", flac, error), error);
    CHECK_MSG(loadFromAFile(fixtureBytes(kMono24Wav), ".wav", wav, error), error);
    CHECK_EQ(static_cast<unsigned>(flac.bitsPerSample), 24u);
    CHECK_EQ(flac.pcm.size(), size_t{3000});
    CHECK_MSG(flac.pcm == wav.pcm, "bit for bit the 24-bit WAV it was made from");
    CHECK(flac.pcm == littleEndian(fixtureSaw24(1000), 3));
}

static void testA24BitWavThatIsFloatIsStillRefused() {
    // IEEE float is 32 or 64 bits; the refusal for the wrong width is the one that was there, and 24 does not slip through
    // the depth that is now allowed.
    AudioClip clip;
    std::string error;
    std::string fmtWav = wavWithChunks(10, "", "", 24);
    fmtWav[20] = 3;   // the format tag, in the fmt chunk's first word
    CHECK(!loadWavBytes(fmtWav, clip, error));
    CHECK_MSG(error.find("IEEE float at 24 bits") != std::string::npos, error);
    CHECK(isEmptyClip(clip));
}

static void testADepthThatIsNotEightSixteenTwentyFourOrThirtyTwoIsRefused() {
    AudioClip clip;
    std::string error;
    for (const uint16_t bits : {uint16_t{4}, uint16_t{12}, uint16_t{20}, uint16_t{40}}) {
        CHECK_MSG(!loadWavBytes(wavWithChunks(10, "", "", bits), clip, error), "depth " + std::to_string(bits));
        CHECK_MSG(error.find("unsupported bit depth " + std::to_string(bits)) != std::string::npos, error);
    }
}

static void testATruncatedFlacDecodesAsFarAsItGoes() {
    // The pattern of the MP3 case: cut short, the decoder reports the end of the data and not why it ended, so a clip of the frames
    // that are whole plays, and a stream with no whole frame is refused. The fixture is four FLAC frames of 256 samples (the last 232)
    // after 60 bytes of headers.
    // Fails under: the truncation turned into a refusal or a crash; a partial frame of PCM kept.
    const Bytes whole = fixtureBytes(kMono16Flac);
    const Bytes twin = littleEndian(fixtureSaw(1000, 1), 2);
    struct Cut {
        size_t at;
        bool audio;
    };
    for (const Cut& cut : {Cut{whole.size() * 3 / 4, true}, Cut{whole.size() / 2, true}, Cut{whole.size() - 1, true},
                           Cut{whole.size() / 4, false}, Cut{300, false}, Cut{60, false}}) {
        const Bytes part(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(cut.at));
        detail::FlacPcm out;
        std::string reason;
        const bool ok = detail::DecodeFlac(part.data(), part.size(), out, reason);
        const std::string where = "cut at " + std::to_string(cut.at) + ": ";
        std::string why;
        CHECK_MSG(flacAnswerIsSane(ok, out, reason, detail::kFlacMaxPcmBytes, why), where + why);
        if (cut.audio) {
            CHECK_MSG(ok, where + reason);
            CHECK_MSG(out.pcm.size() >= 2 * 256 && out.pcm.size() < twin.size() && out.pcm.size() % (2 * 256) == 0,
                      where + "whole frames of the stream and not all of them: " + std::to_string(out.pcm.size()));
            CHECK_MSG(out.pcm.size() <= twin.size() && std::equal(out.pcm.begin(), out.pcm.end(), twin.begin()),
                      where + "and the frames it has are the first ones, intact");
        } else {
            CHECK_MSG(!ok, where + "no whole frame, no clip");
            CHECK_MSG(reason.find("no audio") != std::string::npos, where + "says there was no audio: " + reason);
        }
    }

    // Short of the metadata that ends before the audio begins (STREAMINFO is 42 bytes, and a block header follows it): not a FLAC.
    detail::FlacPcm out;
    std::string reason;
    CHECK_MSG(!detail::DecodeFlac(whole.data(), 42, out, reason), "a stream cut inside its metadata is refused");
    CHECK_MSG(reason.find("FLAC") != std::string::npos, reason);
}

static void testWhatIsNotAFlacIsRefusedWithAReason() {
    // Fails under: any refusal that leaves the clip holding the previous sound or names no file.
    const std::string path = "test_audio_notflac_tmp.flac";
    struct Case {
        const char* what;
        Bytes bytes;
        const char* reasonHas;
    };
    Bytes ogg;   // the first page of an Ogg stream that holds FLAC: not read (the engine's Ogg loader says so of FLAC in Ogg too)
    {
        const std::string page = oggFirstPageHeader(5) + "\x7f" "FLAC";
        ogg.assign(page.begin(), page.end());
    }
    const Case cases[] = {
        {"nothing at all", {}, "empty"},
        {"text", Bytes{'n', 'o', 't', ' ', 'a', ' ', 'f', 'l', 'a', 'c', ' ', 'f', 'i', 'l', 'e'}, "FLAC"},
        {"a WAV named .flac", fixtureBytes(kMono16Wav), "FLAC"},
        {"the marker and no header", Bytes{'f', 'L', 'a', 'C'}, "FLAC"},
        {"FLAC inside Ogg", ogg, "FLAC"},
    };
    for (const Case& c : cases) {
        AudioClip clip = aClipWithALoop();
        std::string error;
        writeBinary(path, c.bytes);
        const bool ok = AudioClip::Load(path, clip, error);
        std::filesystem::remove(path);
        CHECK_MSG(!ok, std::string(c.what) + " is refused");
        CHECK_MSG(error.find(path) != std::string::npos, std::string(c.what) + ": the reason names the file: " + error);
        CHECK_MSG(error.find(c.reasonHas) != std::string::npos, std::string(c.what) + ": " + error);
        CHECK_MSG(isEmptyClip(clip), std::string(c.what) + ": the clip is left empty");
    }

    AudioClip clip = aClipWithALoop();
    std::string error;
    CHECK(!AudioClip::LoadFlac("no_such_sound_file_here.flac", clip, error));
    CHECK_MSG(error.find("no_such_sound_file_here.flac") != std::string::npos, "a missing file is named: " + error);
    CHECK(isEmptyClip(clip));
}

static void testAFlacIsRecognisedWhateverTheCaseOfItsNameAndTheRefusalNamesIt() {
    // Fails under: a case-sensitive route; the refusal for an unread extension still listing three formats.
    for (const char* extension : {".FLAC", ".Flac", ".fLaC"}) {
        AudioClip clip;
        std::string error;
        CHECK_MSG(loadFromAFile(fixtureBytes(kMono16Flac), extension, clip, error), std::string(extension) + ": " + error);
        CHECK(clip.valid());
    }
    AudioClip clip = aClipWithALoop();
    std::string error;
    CHECK(!AudioClip::Load("music/theme.opus", clip, error));
    CHECK_MSG(error.find("theme.opus") != std::string::npos, error);
    CHECK_MSG(error.find(".flac") != std::string::npos && error.find(".wav") != std::string::npos &&
                  error.find(".mp3") != std::string::npos && error.find(".ogg") != std::string::npos,
              "it says what the engine does read: " + error);
}

static void testAFlacBehindAnId3TagIsRead() {
    // dr_flac skips an ID3v2 tag in front of the marker, as the MP3 decoder does. Fails under: the tag making the file "not a FLAC".
    Bytes tagged{'I', 'D', '3', 3, 0, 0, 0, 0, 0, 20};   // version 2.3, no flags, a 20-byte body (a synchsafe size)
    tagged.insert(tagged.end(), 20, 'x');
    const Bytes flac = fixtureBytes(kMono16Flac);
    tagged.insert(tagged.end(), flac.begin(), flac.end());
    AudioClip clip;
    std::string error;
    const bool ok = loadFromAFile(tagged, ".flac", clip, error);
    CHECK_MSG(ok, error);
    CHECK(ok && clip.pcm == littleEndian(fixtureSaw(1000, 1), 2));
}

// An ID3v2.3 tag in front of `rest`: `flags`, a body of `body` bytes of 'x', and the ten-byte footer when the flags say so.
static Bytes id3Tagged(uint8_t flags, uint8_t sizeLowByte, size_t body, const Bytes& rest) {
    Bytes out{'I', 'D', '3', 3, 0, flags, 0, 0, 0, sizeLowByte};
    out.insert(out.end(), body, 'x');
    if ((flags & 0x10u) != 0) out.insert(out.end(), {'3', 'D', 'I', 3, 0, flags, 0, 0, 0, sizeLowByte});
    out.insert(out.end(), rest.begin(), rest.end());
    return out;
}

static void testTheFlacDecodersReadingOfAnId3TagIsExactAboutWhereItEnds() {
    // Written for the defects of the closing pass of S11 (docs/planning/2026-12-12-s11-mutants/README.md): F26 (a tag's footer was left
    // in front of the stream), F27 (a size with bit 7 set was believed), F28 (a tag longer than the file was skipped into nothing), F29
    // (a file that is only a tag was handed on empty), F39 (a size past INT_MAX was read) and F40 (a null buffer was read).
    // Fails under: any of them.
    const Bytes flac = fixtureBytes(kMono16Flac);
    detail::FlacPcm out;
    std::string reason;
    // A tag of 20 bytes with the flag for a footer: the footer is 10 more bytes, in front of the stream as far as the size is concerned.
    {
        const Bytes tagged = id3Tagged(0x10, 20, 20, flac);
        const bool ok = detail::DecodeFlac(tagged.data(), tagged.size(), out, reason);
        CHECK_MSG(ok, reason);
        CHECK(ok && out.pcm == littleEndian(fixtureSaw(1000, 1), 2));
    }
    // A size byte with bit 7 set is not a synchsafe size and the bytes are not a tag. Were it believed, the stream below would be where its
    // 138 bytes end, and it would be read from there.
    {
        const Bytes bogus = id3Tagged(0, 0x80, 128, flac);
        CHECK_MSG(!detail::DecodeFlac(bogus.data(), bogus.size(), out, reason), "a tag whose size is not a size is not skipped by that size");
        CHECK_MSG(reason.find("no valid native FLAC stream") != std::string::npos, reason);
    }
    // A tag that says it is longer than the file.
    {
        const Bytes cut = id3Tagged(0, 0x7F, 5, Bytes{});
        CHECK(!detail::DecodeFlac(cut.data(), cut.size(), out, reason));
        CHECK_MSG(reason.find("runs past") != std::string::npos, reason);
    }
    // A file that is only a tag: nothing follows it.
    {
        const Bytes only = id3Tagged(0, 0, 0, Bytes{});
        CHECK(!detail::DecodeFlac(only.data(), only.size(), out, reason));
        CHECK_MSG(reason.find("nothing follows its ID3 tag") != std::string::npos, reason);
    }
    // A size past INT_MAX is refused before anything is read (the buffer is far smaller than the size it is said to have).
    {
        const Bytes small(64, 0);
        CHECK(!detail::DecodeFlac(small.data(), static_cast<std::size_t>(INT_MAX) + 1u, out, reason));
        CHECK_MSG(reason.find("too large") != std::string::npos, reason);
    }
    // No buffer at all.
    CHECK(!detail::DecodeFlac(nullptr, 10, out, reason));
    CHECK_MSG(reason.find("is empty") != std::string::npos, reason);
}

static void testTheFirstSmplChunkOfAWavIsTheOneRead() {
    // The mutant F23: the last one won. A file with two (a sampler's own and an editor's) loops where the first says.
    // Fails under: the last smpl chunk read in place of the first.
    const LoopRead r = loopOfSmpl(smplChunk({{0, 0, 100, 299, 0, 0}}) + smplChunk({{0, 0, 500, 799, 0, 0}}));
    CHECK(r.loaded && r.has);
    CHECK_MSG(r.start == 100 && r.end == 300, "the first chunk's loop: " + std::to_string(r.start) + ", " + std::to_string(r.end));
}

// The frames of a FLAC file said again `copies` times after its metadata, with the total of samples in STREAMINFO set to "unknown" (zero): a stream
// of as many pulls of the decoder as it is repeated, from the one small fixture there is. (The same frame numbers repeat; the decoder does not care.)
Bytes flacRepeated(const Bytes& flac, int copies) {
    size_t at = 4;   // "fLaC"
    for (;;) {
        const uint8_t header = flac[at];
        const size_t length = (static_cast<size_t>(flac[at + 1]) << 16) | (static_cast<size_t>(flac[at + 2]) << 8) | flac[at + 3];
        at += 4 + length;
        if ((header & 0x80u) != 0) break;
    }
    Bytes out(flac.begin(), flac.begin() + static_cast<std::ptrdiff_t>(at));
    out[21] = static_cast<uint8_t>(out[21] & 0xF0u);
    for (size_t i = 22; i <= 25; ++i) out[i] = 0;
    for (int i = 0; i < copies; ++i) out.insert(out.end(), flac.begin() + static_cast<std::ptrdiff_t>(at), flac.end());
    return out;
}

static void testAStreamOfManyPullsIsHeldInRoomOfItsOwnSizeAndARefusalEmptiesWhatWasThere() {
    // The sweep: `if (needed <= pcm.capacity()) return;` of reserveWithin (without it every pull asked for double the room, and a long file ended
    // holding as much as the cap) and `out = FlacPcm{}` at the head of DecodeFlac (a refusal left the last answer in place).
    const Bytes flac = flacRepeated(fixtureBytes(kMono16Flac), 50);
    detail::FlacPcm out;
    std::string reason;
    const bool ok = detail::DecodeFlac(flac.data(), flac.size(), out, reason, size_t{64} * 1024 * 1024);
    CHECK_MSG(ok, reason);
    CHECK_EQ(out.pcm.size(), size_t{50 * 2000});   // fifty times the fixture's thousand frames, two bytes each
    CHECK_MSG(out.pcm.capacity() <= 2 * out.pcm.size() + size_t{64} * 1024,
              "capacity " + std::to_string(out.pcm.capacity()) + " for " + std::to_string(out.pcm.size()) + " bytes");

    // Held to a cap that is exactly its size, the room it takes is the cap and no more, however many pulls it grew by (a vector's own doubling
    // would end at 131072 here).
    detail::FlacPcm capped;
    const bool fits = detail::DecodeFlac(flac.data(), flac.size(), capped, reason, out.pcm.size());
    CHECK_MSG(fits, reason);
    CHECK_MSG(capped.pcm.capacity() <= out.pcm.size(), "capacity " + std::to_string(capped.pcm.capacity()) + " exceeds the cap " + std::to_string(out.pcm.size()));
    CHECK(!detail::DecodeFlac(flac.data(), flac.size(), capped, reason, out.pcm.size() - 1));

    CHECK(!detail::DecodeFlac(nullptr, 0, out, reason));
    CHECK_MSG(out.pcm.empty() && out.channels == 0 && out.sampleRate == 0 && out.bitsPerSample == 0, "a refusal leaves nothing of the answer before it");
}

static void testALoopThatIsRefusedLeavesNoStartOrEndBehind() {
    // The sweep: `start = 0; end = 0;` at the head of FromSmpl. A caller that hands in the numbers it has and reads them back whether or not it
    // was told there is a loop is given zeros for the loop there is not.
    uint64_t start = 7;
    uint64_t end = 9;
    CHECK(!AudioLoopPoints::FromSmpl(nullptr, 0, 1000, start, end));
    CHECK_MSG(start == 0 && end == 0, "a chunk that is not there");
    start = 7;
    end = 9;
    const std::string chunk = smplBody({{0, 0, 100, 5000, 0, 0}}, 1);   // ends past the clip
    CHECK(!AudioLoopPoints::FromSmpl(reinterpret_cast<const uint8_t*>(chunk.data()), chunk.size(), 1000, start, end));
    CHECK_MSG(start == 0 && end == 0, "a loop that does not fit the clip");
}

static void testAFileTooLargeToDecodeInOnePieceIsRefusedByName() {
    // The sweep: the sentence of readWholeFile for a file past INT_MAX. A sparse file one byte past it says no without reading it.
    if constexpr (sizeof(std::size_t) > 4) {
        namespace fs = std::filesystem;
        const std::string path = freshTempPath("test_audio_huge", ".flac");
        { std::ofstream make(path, std::ios::binary); }
        std::error_code failed;
        fs::resize_file(path, static_cast<std::uintmax_t>(INT_MAX) + 1u, failed);
        if (failed) {
            ::test::notChecked("a file one byte past INT_MAX could not be made here (" + failed.message() + ")");
        } else {
            AudioClip clip;
            std::string error;
            CHECK(!AudioClip::LoadFlac(path, clip, error));
            CHECK_MSG(error.find("too large") != std::string::npos && error.find(path) != std::string::npos, "the file is named and so is what is wrong with it: " + error);
        }
        std::remove(path.c_str());
    }
}

static void testTheDecodedSizeIsCappedAndTheAllocationWithIt() {
    // The cap is exact: a stream that decodes to S bytes is refused at S - 1 and accepted at S, and the buffer it grows is held to
    // the cap as well (a vector's own growth would end 64 KiB past a 2000-byte cap).
    // Fails under: the cap check removed; made exclusive; the reserve not clamped.
    const Bytes flac = fixtureBytes(kMono16Flac);
    detail::FlacPcm out;
    std::string reason;
    CHECK(!detail::DecodeFlac(flac.data(), flac.size(), out, reason, 1999));
    CHECK_MSG(reason.find("more than 1999") != std::string::npos, "the reason says what the cap was: " + reason);
    CHECK_MSG(out.pcm.empty() && out.channels == 0, "and nothing is kept");
    const bool ok = detail::DecodeFlac(flac.data(), flac.size(), out, reason, 2000);
    CHECK_MSG(ok, reason);
    CHECK_EQ(out.pcm.size(), size_t{2000});
    CHECK_MSG(out.pcm.capacity() <= 2000, "capacity " + std::to_string(out.pcm.capacity()) + " exceeds the cap 2000");
    CHECK(detail::kFlacMaxPcmBytes >= size_t{64} * 1024 * 1024 && detail::kFlacMaxPcmBytes <= size_t{1024} * 1024 * 1024);
}

static void testALengthTheHeaderClaimsIsNotBelieved() {
    // STREAMINFO says how many samples the stream holds. A file that claims 2^36 - 1 of them (the most the field can say) holds
    // the 1000 it holds, and what is allocated follows what was decoded, not the claim.
    // Fails under: an allocation, or a refusal, made from totalPCMFrameCount.
    Bytes flac = fixtureBytes(kMono16Flac);
    CHECK(flac.size() > 26);
    flac[21] = static_cast<uint8_t>(flac[21] | 0x0F);   // the low nibble of byte 21 and bytes 22 to 25 are the 36-bit total
    for (size_t i = 22; i <= 25; ++i) flac[i] = 0xFF;
    detail::FlacPcm out;
    std::string reason;
    const bool ok = detail::DecodeFlac(flac.data(), flac.size(), out, reason);
    CHECK_MSG(ok, reason);
    CHECK_EQ(out.pcm.size(), size_t{2000});
    CHECK_MSG(out.pcm.capacity() < size_t{1} << 20, "capacity " + std::to_string(out.pcm.capacity()));
    // And under a cap that is far below what the claim would need, it still decodes what is there.
    detail::FlacPcm small;
    CHECK_MSG(detail::DecodeFlac(flac.data(), flac.size(), small, reason, 2000), reason);
}

static void testDamagedFlacsNeverBreakTheDecoder() {
    // Fixed seed, so a failure repeats. Three streams damaged six ways; the invariants are flacAnswerIsSane's. Under ASan and UBSan
    // (the sanitizer job) this is the test that would show a read past the end.
    // Fails under: damage let through to an unchecked read, a partial frame of PCM, an allocation past the cap, an empty result accepted.
    const Bytes streams[] = {fixtureBytes(kMono16Flac), fixtureBytes(kStereo16Flac), fixtureBytes(kMono24Flac)};
    Rng rng{0x5EEDu};
    size_t accepted = 0;
    size_t refused = 0;
    std::string firstProblem;
    for (int i = 0; i < 1500; ++i) {
        const Bytes flac = damaged(streams[static_cast<size_t>(i) % 3], rng);
        detail::FlacPcm out;
        std::string reason;
        const bool ok = detail::DecodeFlac(flac.data(), flac.size(), out, reason);
        std::string why;
        if (!flacAnswerIsSane(ok, out, reason, detail::kFlacMaxPcmBytes, why) && firstProblem.empty()) {
            firstProblem = "case " + std::to_string(i) + ": " + why;
        }
        (ok ? accepted : refused) += 1;
    }
    CHECK_MSG(firstProblem.empty(), firstProblem);
    // Both answers have to happen, or the damage is testing nothing.
    CHECK_MSG(accepted > 100 && refused > 10, "accepted " + std::to_string(accepted) + ", refused " + std::to_string(refused));
}

// ---- Loop points from a WAV smpl chunk ---------------------------------------------------------------------------------

static void testAWavWithNoSmplChunkHasNoLoop() {
    const LoopRead r = loopOfSmpl("");
    CHECK(r.loaded);
    CHECK(!r.has && r.start == 0 && r.end == 0);
}

static void testTheFirstLoopOfAnSmplChunkIsTheClipsLoopAndItsEndIsInclusive() {
    // Fails under: the smpl chunk not read; the end taken as exclusive (800 would read 799); a later loop used; the play count believed.
    const LoopRead r = loopOfSmpl(smplChunk({{0, 0, 200, 799, 0, 0}}));
    CHECK(r.loaded);
    CHECK(r.has && r.start == 200 && r.end == 800);

    const LoopRead two = loopOfSmpl(smplChunk({{0, 0, 100, 399, 0, 0}, {1, 0, 500, 899, 0, 0}}));
    CHECK_MSG(two.has && two.start == 100 && two.end == 400, "the first of two loops");

    const LoopRead counted = loopOfSmpl(smplChunk({{0, 0, 200, 799, 0, 5}}));
    CHECK_MSG(counted.has && counted.start == 200 && counted.end == 800, "a play count of five does not make it a loop of five");

    const LoopRead lastFrame = loopOfSmpl(smplChunk({{0, 0, 1, 999, 0, 0}}));
    CHECK_MSG(lastFrame.has && lastFrame.start == 1 && lastFrame.end == 1000, "an end on the last frame is the end of the clip");

    const LoopRead oneFrame = loopOfSmpl(smplChunk({{0, 0, 10, 10, 0, 0}}));
    CHECK_MSG(oneFrame.has && oneFrame.start == 10 && oneFrame.end == 11, "start equal to end is one frame, since the end is inclusive");
}

static void testTheEmbeddedSmplWavHasItsLoopAndItsAudio() {
    AudioClip clip;
    std::string error;
    CHECK_MSG(loadFromAFile(fixtureBytes(kSmplWav), ".wav", clip, error), error);
    CHECK_EQ(clip.frames(), uint64_t{1000});
    CHECK(clip.loopStartFrame == 200 && clip.loopEndFrame == 800 && clip.hasLoopPoints());
    CHECK_MSG(clip.pcm == littleEndian(fixtureSaw(1000, 1), 2), "the smpl chunk is not mistaken for audio");
}

static void testALoopThatDoesNotFitTheClipIsNoLoop() {
    // Fails under: a loop clamped into place; the whole clip stored as a loop; the end read as a 32-bit wrap.
    struct Case {
        const char* what;
        SmplLoop loop;
    };
    const Case cases[] = {
        {"an end past the data", {0, 0, 200, 1000, 0, 0}},
        {"an end far past the data", {0, 0, 200, 5000, 0, 0}},
        {"an end of 2^32 - 1, which plus one wraps in 32 bits", {0, 0, 200, 0xFFFFFFFFu, 0, 0}},
        {"a start past the data", {0, 0, 1000, 1500, 0, 0}},
        {"a start after the end", {0, 0, 500, 400, 0, 0}},
        {"a start one past the inclusive end, which is no frames", {0, 0, 400, 399, 0, 0}},
        {"the whole clip", {0, 0, 0, 999, 0, 0}},
        {"a ping-pong loop", {0, 1, 200, 799, 0, 0}},
        {"a backward loop", {0, 2, 200, 799, 0, 0}},
        {"a loop of a type nobody defined", {0, 0xFFFFFFFFu, 200, 799, 0, 0}},
    };
    for (const Case& c : cases) {
        const LoopRead r = loopOfSmpl(smplChunk({c.loop}));
        CHECK_MSG(r.loaded, std::string(c.what) + ": the audio still loads");
        CHECK_MSG(!r.has && r.start == 0 && r.end == 0, std::string(c.what) + ": no loop");
    }
    // The first loop decides: a good second one does not rescue a bad first.
    const LoopRead second = loopOfSmpl(smplChunk({{0, 0, 500, 400, 0, 0}, {1, 0, 200, 799, 0, 0}}));
    CHECK_MSG(second.loaded && !second.has, "only the first loop is read");
}

static void testAnSmplChunkThatIsShortOrLiesAboutItsLoopsIsSafe() {
    // Fails under: a read past the chunk's body (ASan); a loop count believed.
    CHECK_MSG(!loopOfSmpl(chunkOf("smpl", "")).has, "an empty chunk");
    CHECK_MSG(!loopOfSmpl(chunkOf("smpl", smplBody({}, 1).substr(0, 35))).has, "a header cut one byte short");
    CHECK_MSG(!loopOfSmpl(chunkOf("smpl", smplBody({}, 1))).has, "a header that says one loop and has none");
    CHECK_MSG(!loopOfSmpl(chunkOf("smpl", smplBody({{0, 0, 200, 799, 0, 0}}, 1).substr(0, 59))).has, "a loop record cut one byte short");
    CHECK_MSG(!loopOfSmpl(chunkOf("smpl", smplBody({{0, 0, 200, 799, 0, 0}}, 0))).has, "a chunk that says it has no loops");
    const LoopRead many = loopOfSmpl(chunkOf("smpl", smplBody({{0, 0, 200, 799, 0, 0}}, 0xFFFFFFFFu)));
    CHECK_MSG(many.has && many.start == 200 && many.end == 800, "a count of four billion, one record: the one there is is read");
    // A chunk of an odd length is padded to a word, and what follows it is still found.
    const std::string odd = chunkOf("smpl", smplBody({{0, 0, 200, 799, 0, 0}}, 1) + "x");
    const LoopRead padded = loopOfSmpl(odd);
    CHECK_MSG(padded.loaded && padded.has && padded.end == 800, "an odd-sized smpl chunk, then the audio");
}

static void testAnSmplChunkBehindTheAudioIsRead() {
    AudioClip clip;
    std::string error;
    CHECK_MSG(loadWavBytes(wavWithChunks(1000, "", smplChunk({{0, 0, 200, 799, 0, 0}})), clip, error), error);
    CHECK_MSG(clip.hasLoopPoints() && clip.loopStartFrame == 200 && clip.loopEndFrame == 800, "a chunk after the data is as good as one before it");
}

static void testTheLoopIsInFramesWhateverTheDepthAndChannels() {
    // The frames are counted from the audio as the clip holds it: a 32-bit integer WAV is converted to float (the same size), a
    // stereo clip's frame is two samples, a 24-bit one's three bytes a sample. Fails under: the loop checked against bytes or samples.
    AudioClip clip;
    std::string error;
    const std::string smpl = smplChunk({{0, 0, 200, 799, 0, 0}});
    CHECK_MSG(loadWavBytes(wavWithChunks(1000, smpl, "", 24, 2), clip, error), error);
    CHECK_MSG(clip.frames() == 1000 && clip.loopStartFrame == 200 && clip.loopEndFrame == 800, "24-bit stereo");
    CHECK_MSG(loadWavBytes(wavWithChunks(1000, smpl, "", 8, 1), clip, error), error);
    CHECK_MSG(clip.loopStartFrame == 200 && clip.loopEndFrame == 800, "8-bit mono");
    CHECK_MSG(loadWavBytes(wavWithChunks(1000, smpl, "", 32, 2), clip, error), error);
    CHECK_MSG(clip.frames() == 1000 && clip.loopStartFrame == 200 && clip.loopEndFrame == 800, "32-bit integer stereo, converted to float");
    // The same loop in a clip that is only 500 frames long is past its end.
    CHECK_MSG(loadWavBytes(wavWithChunks(500, smpl, "", 16, 2), clip, error), error);
    CHECK_MSG(clip.frames() == 500 && !clip.hasLoopPoints(), "a stereo clip of 500 frames is not 1000 samples long to a loop");
}

static void testARefusedWavLeavesNoLoopBehind() {
    AudioClip clip = aClipWithALoop();
    std::string error;
    // A WAV that has its smpl chunk and no data chunk.
    std::string bytes = wavWithChunks(0, smplChunk({{0, 0, 200, 799, 0, 0}}), "");
    CHECK(!loadWavBytes(bytes, clip, error));
    CHECK(isEmptyClip(clip));
}

// ---- Loop points from Vorbis comments ----------------------------------------------------------------------------------

static void testAnOggWithLoopTagsHasItsLoop() {
    // Fails under: the comments not read; LOOPLENGTH taken as an end; the loop ending at the clip's end when a length is given.
    AudioClip clip = aClipWithALoop();
    std::string error;
    const bool ok = loadFromAFile(fixtureBytes(kLoopOgg), ".ogg", clip, error);
    CHECK_MSG(ok, error);
    if (!ok) return;
    CHECK_EQ(static_cast<unsigned>(clip.channels), 1u);
    CHECK_EQ(clip.sampleRate, 22050u);
    CHECK_EQ(clip.frames(), uint64_t{6000});
    CHECK_MSG(clip.loopStartFrame == 1000 && clip.loopEndFrame == 4000, "LOOPSTART=1000 LOOPLENGTH=3000 is the frames [1000, 4000)");
    CHECK(clip.hasLoopPoints());

    AudioClip toTheEnd;
    CHECK_MSG(loadFromAFile(fixtureBytes(kLoopStartOgg), ".ogg", toTheEnd, error), error);
    CHECK_MSG(toTheEnd.loopStartFrame == 2000 && toTheEnd.loopEndFrame == toTheEnd.frames(), "LOOPSTART alone loops to the end of the clip");
    CHECK_EQ(toTheEnd.frames(), uint64_t{6000});
}

// ---- A damaged Ogg comment header (S11 review, finding 23) ----------------------------------------------------------------

// `fixture` with its comment header's count of user comments, and optionally the length of the first of them, rewritten. The comment header is the packet that
// begins 0x03 "vorbis"; after that come the vendor string (a 32-bit length and its bytes), the count (32 bits) and each comment as a 32-bit length and its bytes.
static Bytes oggWithCommentCount(Bytes bytes, uint32_t count, bool setFirstLength, uint32_t firstLength) {
    static const uint8_t kMarker[7] = {0x03, 'v', 'o', 'r', 'b', 'i', 's'};
    const auto at = std::search(bytes.begin(), bytes.end(), std::begin(kMarker), std::end(kMarker));
    CHECK_MSG(at != bytes.end(), "the fixture holds a comment header");
    if (at == bytes.end()) return bytes;
    size_t pos = static_cast<size_t>(at - bytes.begin()) + 7;
    const auto get32 = [&](size_t where) {
        return static_cast<uint32_t>(bytes[where]) | (static_cast<uint32_t>(bytes[where + 1]) << 8) | (static_cast<uint32_t>(bytes[where + 2]) << 16) |
               (static_cast<uint32_t>(bytes[where + 3]) << 24);
    };
    const auto put32 = [&](size_t where, uint32_t v) {
        for (size_t k = 0; k < 4; ++k) bytes[where + k] = static_cast<uint8_t>((v >> (8 * k)) & 0xFFu);
    };
    pos += 4 + get32(pos);   // the vendor string
    put32(pos, count);
    if (setFirstLength) put32(pos + 4, firstLength);
    return bytes;
}

static void testADamagedOggCommentHeaderIsRefusedAndNeverCrashes() {
    // The file says how many comments it holds and how long each is. A count the allocator cannot give (its size overflows the 32-bit size stb_vorbis
    // hands setup_malloc) left the count in place and the list null, and vorbis_deinit then walked the count's worth of null entries: a segmentation
    // fault on a damaged file (found by the decoders' fuzzing, in vendored stb_vorbis, and not fixed until this review pass; a SUPERSONIC PATCH now).
    // The cases below are the file's own bytes with that field rewritten, so they need nothing but the fixture the loop-tag cases use. On the unpatched
    // library the counts END THE PROCESS (the 2^29 + 1 one measured alone: a list of eight bytes and 2^29 entries written into it, exit 139), and so do
    // the last two on glibc (the allocator is told to fill what it hands out, so the entries behind a comment that could not be allocated are wild
    // pointers on every run), where elsewhere they are unpredictable; here all are a clean refusal.
    const Bytes good = fixtureBytes(kLoopOgg);
    {
        AudioClip clip;
        std::string error;
        CHECK_MSG(loadFromAFile(good, ".ogg", clip, error), "the undamaged fixture loads: " + error);
    }
    struct Case {
        const char* what;
        uint32_t count;
        bool setLength;
        uint32_t length;
    };
    const Case cases[] = {
        {"a count whose list cannot be allocated (2^31 - 1 comments)", 0x7FFFFFFFu, false, 0},
        {"a count whose list size wraps a 32-bit size to zero (2^29 comments)", 0x20000000u, false, 0},
        {"a count of 2^30 comments", 0x40000000u, false, 0},
        {"a count whose list size wraps a 32-bit size to eight bytes (2^29 + 1 comments)", 0x20000001u, false, 0},
        {"a count of 2^28 + 1 comments, a list of two gigabytes", 0x10000001u, false, 0},
        {"a count that is negative as a signed 32-bit number", 0xFFFFFFFFu, false, 0},
        {"three comments, the first longer than anything can be allocated", 3u, true, 0x7FFFFFFFu},
        {"three comments, the first of a negative length", 3u, true, 0xFFFFFFF0u},
    };
#if defined(__GLIBC__)
    // Memory the allocator hands out is filled with a pattern, so that an entry of the comment list that nothing gave a value is a wild pointer on every run
    // (a fresh process's heap is mostly zeros, which hides it: the pointer an unpatched decoder frees is then null and harmless). A no-op under a sanitizer.
    mallopt(M_PERTURB, 0xA5);
#endif
    for (const Case& c : cases) {
        AudioClip clip = aClipWithALoop();
        std::string error;
        const bool ok = loadFromAFile(oggWithCommentCount(good, c.count, c.setLength, c.length), ".ogg", clip, error);
        CHECK_MSG(!ok, std::string(c.what) + " is refused");
        CHECK_MSG(!error.empty(), std::string(c.what) + " is refused with a reason");
        CHECK_MSG(isEmptyClip(clip), std::string(c.what) + " leaves the clip empty");
    }
#if defined(__GLIBC__)
    mallopt(M_PERTURB, 0);
#endif
}

static void testVorbisLoopTagsAreParsedStrictly() {
    // Fails under: any of the shapes below read as a loop (or, where one is wanted, not read).
    using AudioLoopPoints::FromVorbisTags;
    struct Case {
        const char* what;
        std::vector<std::string> tags;
        uint64_t frames;
        bool loop;
        uint64_t start;
        uint64_t end;
    };
    const Case cases[] = {
        {"start and length", {"LOOPSTART=1000", "LOOPLENGTH=3000"}, 6000, true, 1000, 4000},
        {"names in any case", {"loopstart=1000", "LoopLength=3000"}, 6000, true, 1000, 4000},
        {"the length first", {"LOOPLENGTH=3000", "LOOPSTART=1000"}, 6000, true, 1000, 4000},
        {"no length: to the end", {"LOOPSTART=1000"}, 6000, true, 1000, 6000},
        {"a start in the last frame", {"LOOPSTART=5999"}, 6000, true, 5999, 6000},
        {"spaces around the digits", {"LOOPSTART= 1000 ", "LOOPLENGTH=  3000"}, 6000, true, 1000, 4000},
        {"a loop from the first frame", {"LOOPSTART=0", "LOOPLENGTH=3000"}, 6000, true, 0, 3000},
        {"the first of a name wins", {"LOOPSTART=1000", "LOOPSTART=2000", "LOOPLENGTH=500", "LOOPLENGTH=900"}, 6000, true, 1000, 1500},
        {"other comments around them", {"TITLE=x", "ARTIST=y=z", "LOOPSTART=1000", "COMMENT=LOOPSTART=7"}, 6000, true, 1000, 6000},
        {"a length alone", {"LOOPLENGTH=3000"}, 6000, false, 0, 0},
        {"no tags", {}, 6000, false, 0, 0},
        {"a start that is not a number", {"LOOPSTART=abc"}, 6000, false, 0, 0},
        {"a start with a sign", {"LOOPSTART=+1000"}, 6000, false, 0, 0},
        {"a negative start", {"LOOPSTART=-1"}, 6000, false, 0, 0},
        {"a hexadecimal start", {"LOOPSTART=0x10"}, 6000, false, 0, 0},
        {"an exponent", {"LOOPSTART=1e3"}, 6000, false, 0, 0},
        {"a fraction", {"LOOPSTART=10.5"}, 6000, false, 0, 0},
        {"digits with something after them", {"LOOPSTART=1000abc"}, 6000, false, 0, 0},
        {"digits with a space inside", {"LOOPSTART=1 000"}, 6000, false, 0, 0},
        {"an empty start", {"LOOPSTART="}, 6000, false, 0, 0},
        {"an empty start beside a length", {"LOOPSTART=", "LOOPLENGTH=3000"}, 6000, false, 0, 0},
        {"a start of spaces beside a length", {"LOOPSTART=   ", "LOOPLENGTH=3000"}, 6000, false, 0, 0},
        {"a start's name with one letter wrong", {"LOOPSTARX=1000"}, 6000, false, 0, 0},
        {"a length's name with one letter wrong is no length", {"LOOPSTART=1000", "LOOPLENGTX=500"}, 6000, true, 1000, 6000},
        {"a start of spaces", {"LOOPSTART=   "}, 6000, false, 0, 0},
        {"a start of non-ASCII digits", {"LOOPSTART=\xEF\xBC\x91\xEF\xBC\x90"}, 6000, false, 0, 0},
        {"a comment with no equals sign", {"LOOPSTART"}, 6000, false, 0, 0},
        {"a name that only contains the name", {"XLOOPSTART=1000", "LOOPSTARTS=1000"}, 6000, false, 0, 0},
        {"a space before the equals sign", {"LOOPSTART =1000"}, 6000, false, 0, 0},
        {"a start that overflows 64 bits", {"LOOPSTART=18446744073709551616"}, 6000, false, 0, 0},
        {"a start that wraps round to 100", {"LOOPSTART=18446744073709551716"}, 6000, false, 0, 0},
        {"a length that wraps round to 100", {"LOOPSTART=100", "LOOPLENGTH=18446744073709551716"}, 6000, false, 0, 0},
        {"a colon, which follows the nine in ASCII", {"LOOPSTART=100:"}, 6000, false, 0, 0},
        {"a slash, which comes before the zero in ASCII", {"LOOPSTART=1/"}, 6000, false, 0, 0},
        {"a start that is not a number beside a length", {"LOOPSTART=abc", "LOOPLENGTH=500"}, 6000, false, 0, 0},
        {"a start of twenty digits", {"LOOPSTART=00000000000000001000"}, 6000, true, 1000, 6000},
        {"the largest start", {"LOOPSTART=18446744073709551615"}, 6000, false, 0, 0},
        {"a start at the end of the clip", {"LOOPSTART=6000"}, 6000, false, 0, 0},
        {"a length of zero", {"LOOPSTART=1000", "LOOPLENGTH=0"}, 6000, false, 0, 0},
        {"a length that is not a number, which is not 'to the end'", {"LOOPSTART=1000", "LOOPLENGTH=x"}, 6000, false, 0, 0},
        {"an empty length", {"LOOPSTART=1000", "LOOPLENGTH="}, 6000, false, 0, 0},
        {"an end past the clip", {"LOOPSTART=4000", "LOOPLENGTH=3000"}, 6000, false, 0, 0},
        {"an end one past the clip", {"LOOPSTART=1000", "LOOPLENGTH=5001"}, 6000, false, 0, 0},
        {"an end exactly at the clip's", {"LOOPSTART=1000", "LOOPLENGTH=5000"}, 6000, true, 1000, 6000},
        {"a start and length whose sum wraps", {"LOOPSTART=9223372036854775808", "LOOPLENGTH=9223372036854775808"}, 6000, false, 0, 0},
        {"the whole clip as a loop", {"LOOPSTART=0", "LOOPLENGTH=6000"}, 6000, false, 0, 0},
        {"a start of zero alone is the whole clip", {"LOOPSTART=0"}, 6000, false, 0, 0},
        {"an empty clip", {"LOOPSTART=0", "LOOPLENGTH=1"}, 0, false, 0, 0},
    };
    for (const Case& c : cases) {
        uint64_t start = 77;
        uint64_t end = 77;
        const bool loop = FromVorbisTags(c.tags, c.frames, start, end);
        CHECK_MSG(loop == c.loop, std::string(c.what) + ": loop " + (loop ? "yes" : "no"));
        CHECK_MSG(start == c.start && end == c.end,
                  std::string(c.what) + ": " + std::to_string(start) + ", " + std::to_string(end));
    }
}

static void testTheLoopHelpersAgreeOnWhatIsUsable() {
    using AudioLoopPoints::IsUsable;
    CHECK(IsUsable(1, 2, 10));
    CHECK(IsUsable(0, 9, 10));
    CHECK(IsUsable(9, 10, 10));
    CHECK_MSG(!IsUsable(0, 10, 10), "the whole clip is no loop");
    CHECK_MSG(!IsUsable(5, 5, 10) && !IsUsable(6, 5, 10), "a loop of no frames, or backwards");
    CHECK_MSG(!IsUsable(0, 11, 10), "an end past the clip");
    CHECK_MSG(!IsUsable(0, 1, 0), "no clip");
    CHECK_MSG(!IsUsable(0, UINT64_MAX, 10), "an end that is all ones");
}

// ---- The manual mode's tool ---------------------------------------------------------------------------------------------

// `out` is where the tool says what it found: stdout when it is run by hand, and a temporary file in the self-test below, which is made to fail on purpose
// and must not print FAIL lines into a run that passes (a reader of the log took them for failures).
static int runMp3Directory(const std::string& directory, std::FILE* out = stdout);

static void testTheMp3FolderToolFailsWhereItShouldAndPassesWhereItShould() {
    // `test_audio --mp3-dir <folder>` is the tool a person runs over a game's own files (on Windows it also says how Media Foundation's
    // clip differed, S11 step 8), and a tool that is only ever run by hand is one nobody has seen fail. It must pass on a folder of
    // files that decode, and fail on a folder that is missing, one with no .mp3 in it and one holding a file that is not an MP3.
    namespace fs = std::filesystem;
    const fs::path root = fs::current_path() / "test_audio_mp3dir_tmp";
    fs::remove_all(root);
    fs::create_directories(root / "good");
    fs::create_directories(root / "empty");
    fs::create_directories(root / "notmp3");
    fs::create_directories(root / "bad");
    writeBinary((root / "good" / "a.mp3").string(), stereoTagged());
    writeBinary((root / "good" / "b.MP3").string(), monoTagged());
    writeBinary((root / "good" / "ignored.txt").string(), Bytes{'x'});
    writeBinary((root / "notmp3" / "readme.txt").string(), Bytes{'x'});
    writeBinary((root / "bad" / "a.mp3").string(), stereoTagged());
    writeBinary((root / "bad" / "broken.mp3").string(), Bytes{'n', 'o', 't', ' ', 'a', 'n', ' ', 'm', 'p', '3'});

    // What the tool said, read back from a temporary file: the refusals below are the point of the case and are not printed into the run.
    const auto run = [](const fs::path& folder, std::string& said) {
#if defined(_WIN32)
        std::FILE* sink = nullptr;   // std::tmpfile is C4996 under MSVC /WX
        if (tmpfile_s(&sink) != 0) sink = nullptr;
#else
        std::FILE* sink = std::tmpfile();
#endif
        CHECK_MSG(sink != nullptr, "a temporary file to read the tool's words back from");
        if (!sink) return -1;
        const int result = runMp3Directory(folder.string(), sink);
        std::rewind(sink);
        said.clear();
        char chunk[512];
        for (size_t n = std::fread(chunk, 1, sizeof(chunk), sink); n > 0; n = std::fread(chunk, 1, sizeof(chunk), sink)) said.append(chunk, n);
        std::fclose(sink);
        return result;
    };
    std::string said;
    CHECK_MSG(run(root / "good", said) == 0, "a folder of MP3s that decode passes");
    CHECK_MSG(said.find("2 files: 2 decoded, 0 failed") != std::string::npos, "and says how many it decoded: " + said);
    CHECK_MSG(run(root / "bad", said) == 1, "a folder with a file that does not decode fails");
    CHECK_MSG(said.find("FAIL broken.mp3") != std::string::npos && said.find("2 files: 1 decoded, 1 failed") != std::string::npos,
              "and names the file: " + said);
    CHECK_MSG(run(root / "empty", said) == 1, "an empty folder fails");
    CHECK_MSG(said.find("no .mp3 files in") != std::string::npos, "saying so: " + said);
    CHECK_MSG(run(root / "notmp3", said) == 1, "a folder with no .mp3 in it fails");
    CHECK_MSG(said.find("no .mp3 files in") != std::string::npos, "saying so: " + said);
    CHECK_MSG(run(root / "no_such_folder", said) == 1, "a folder that is not there fails");
    CHECK_MSG(said.find("is not a folder that can be read") != std::string::npos, "saying so: " + said);
    CHECK_MSG(run(root / "good" / "a.mp3", said) == 1, "a file is not a folder");
    CHECK_MSG(said.find("is not a folder that can be read") != std::string::npos, "saying so: " + said);
    fs::remove_all(root);
}

// --- The manual mode: decode a folder of the owner's own MP3s ---------------
//
//     test_audio --mp3-dir <folder>
//
// Decodes every .mp3 in the folder through the engine's own path, prints a line
// for each and a summary, and fails on any file that does not decode, on a folder
// that cannot be read and on one with no .mp3 in it. On Windows it also decodes
// each file with Media Foundation (LoadMp3System) and says how that clip differs:
// what Windows played before the engine decoded its own MP3s there. No file is
// copied or kept: the folder is the person's own.

namespace {

std::string utf8Of(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

// A std::string of UTF-8 as a path, the way the engine reads its paths. u8path
// is deprecated in C++20, and the narrow constructor would read the bytes in the
// Windows code page.
std::filesystem::path pathOf(const std::string& utf8) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string lowered(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

} // namespace

static int runMp3Directory(const std::string& directory, std::FILE* out) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(pathOf(directory), ec)) {
        std::fprintf(out, "FAIL: %s is not a folder that can be read\n", directory.c_str());
        return 1;
    }
    std::vector<fs::path> files;
    for (const fs::directory_entry& entry : fs::directory_iterator(pathOf(directory), ec)) {
        if (entry.is_regular_file() && lowered(utf8Of(entry.path().extension())) == ".mp3") {
            files.push_back(entry.path());
        }
    }
    if (ec) {
        std::fprintf(out, "FAIL: cannot list %s: %s\n", directory.c_str(), ec.message().c_str());
        return 1;
    }
    std::sort(files.begin(), files.end());
    if (files.empty()) {
        std::fprintf(out, "FAIL: no .mp3 files in %s\n", directory.c_str());
        return 1;
    }

    std::fprintf(out, "decoding %zu .mp3 files from %s with dr_mp3 (AudioClip::Load)%s\n", files.size(), directory.c_str(),
                kHasSystemMp3Decoder ? ", compared with Media Foundation" : "");
    size_t failures = 0;
    size_t decoded = 0;
    [[maybe_unused]] size_t findings = 0;
    [[maybe_unused]] size_t refusedByMediaFoundation = 0;
    size_t largestBytes = 0;
    std::string largestName;
    double totalMs = 0.0;
    double totalSeconds = 0.0;
    [[maybe_unused]] size_t worstFrames = 0;
    [[maybe_unused]] double worstError = 0.0;
    [[maybe_unused]] double worstCorrelation = 1.0;

    for (const fs::path& file : files) {
        const std::string path = utf8Of(file);
        const std::string name = utf8Of(file.filename());
        // The engine's path is AudioClip::Load; this times LoadMp3, which is what Load calls for this extension.
        const Mp3Comparison r = compareWithDecoder(path, &AudioClip::LoadMp3);
        if (!r.loadOk) {
            std::fprintf(out, "FAIL %-44s %s\n", name.c_str(), r.loadError.c_str());
            ++failures;
#if defined(_WIN32)
            AudioClip old;
            std::string oldError;
            std::fprintf(out, "     %-44s Media Foundation, the decoder before, %s\n", name.c_str(),
                         AudioClip::LoadMp3System(path, old, oldError) ? "DECODES it" : "refuses it too");
#endif
            continue;
        }
        ++decoded;
        // The header probe a streamed track's length comes from (card HK19), against the decode it must equal.
        {
            AudioLength length;
            std::string probeError;
            if (!AudioClip::ProbeLength(path, length, probeError)) {
                std::fprintf(out, "note %-44s the length cannot be probed, so a streamed track of it is decoded whole for its length: %s\n",
                             name.c_str(), probeError.c_str());
            } else if (length.frames != r.clip.frames() || length.sampleRate != r.clip.sampleRate || length.channels != r.clip.channels) {
                std::fprintf(out, "FAIL %-44s the probe says %llu frames, the decode %llu\n", name.c_str(),
                             static_cast<unsigned long long>(length.frames), static_cast<unsigned long long>(r.clip.frames()));
                ++failures;
            }
        }
        const size_t frames = r.clip.pcm.size() / (2u * r.clip.channels);
        totalMs += r.loadMs;
        totalSeconds += static_cast<double>(frames) / r.clip.sampleRate;
        if (r.clip.pcm.size() > largestBytes) {
            largestBytes = r.clip.pcm.size();
            largestName = name;
        }
        std::fprintf(out, "ok   %-44s %5u Hz %u ch %9zu frames %8.2f s %8.1f ms", name.c_str(), r.clip.sampleRate,
                    static_cast<unsigned>(r.clip.channels), frames, static_cast<double>(frames) / r.clip.sampleRate, r.loadMs);
#if defined(_WIN32)
        const Mp3Comparison system = compareWithDecoder(path, &AudioClip::LoadMp3System);
        if (!system.loadOk) {
            // Not a failure: the engine plays it. Windows did not, before.
            ++refusedByMediaFoundation;
            std::fprintf(out, "  | Media Foundation refuses it: %s\n", system.loadError.c_str());
            continue;
        }
        const size_t other = system.clip.pcm.size() / (2u * std::max<unsigned>(system.clip.channels, 1));
        const size_t diff = other > frames ? other - frames : frames - other;
        const bool formatSame = system.clip.channels == r.clip.channels && system.clip.sampleRate == r.clip.sampleRate;
        const bool lengthFinding = diff > mpegFrameSamples(r.clip.sampleRate);
        const bool waveFinding = !formatSame || system.alignment.normalizedError() > kMaxNormalizedRmsError ||
                                 system.alignment.correlation < kMinCorrelation;
        std::fprintf(out, "  | Media Foundation %u Hz %u ch %9zu frames %7.1f ms  d=%zu (%.2f ms) lag=%d err=%.4f corr=%.5f%s%s",
                    system.clip.sampleRate, static_cast<unsigned>(system.clip.channels), other, system.loadMs, diff,
                    1000.0 * static_cast<double>(diff) / std::max<unsigned>(r.clip.sampleRate, 1u), system.alignment.lag,
                    system.alignment.normalizedError(), system.alignment.correlation, lengthFinding ? "  FINDING:length" : "",
                    waveFinding ? "  FINDING:waveform" : "");
        findings += (lengthFinding || waveFinding) ? 1 : 0;
        worstFrames = std::max(worstFrames, diff);
        worstError = std::max(worstError, system.alignment.normalizedError());
        worstCorrelation = std::min(worstCorrelation, system.alignment.correlation);
#endif
        std::fprintf(out, "\n");
    }

    std::fprintf(out, "\n%zu files: %zu decoded, %zu failed; %.1f s of audio in %.0f ms; largest %s decodes to %.2f MB\n",
                files.size(), decoded, failures, totalSeconds, totalMs, largestName.c_str(),
                static_cast<double>(largestBytes) / (1024.0 * 1024.0));
    if constexpr (kHasSystemMp3Decoder) {
        std::fprintf(out, "against Media Foundation: %zu with a finding; worst length difference %zu frames, worst normalised RMS error %.4f, "
                    "lowest correlation %.5f; %zu it refuses that the engine decodes\n",
                    findings, worstFrames, worstError, worstCorrelation, refusedByMediaFoundation);
    }
    return failures == 0 ? 0 : 1;
}

static void runTests() {
    testAnUnknownSoundExtensionIsRefusedByName();
    testAMissingMp3FailsWithAReasonRatherThanCrashing();
    testAMissingOggFailsWithAReasonRatherThanCrashing();
    testAFileThatIsNotOggVorbisIsRefusedCleanly();
    testLoadsValidWav();
    testA32BitIntegerWavIsConvertedToTheFloatsTheMixerReads();
    testAnIeeeFloatWavIsLeftExactlyAsItWas();
    testAFloatTaggedWavOfTheWrongWidthIsRefused();
    testADirectoryIsNotAWavFile();
    testSkipsUnknownChunks();
    testRejectsNonRiff();
    testRejectsTruncatedFile();
    testRejectsCompressedFormat();
    testRejectsMissingDataChunk();
    testMissingFileFails();
    testShippedAmbientClipIsUsable();
    testUnloadClipMakesTheNextLoadReadDiskAgain();
    testReloadClipLetsASourceThatGaveUpTryAgain();
    testReloadClipStopsTheVoiceReadingTheOldSamples();

    testAClipWithNoBitDepthIsRefusedRatherThanSilent();
    testReapingAnEngineWithNoVoicesIsANoOp();
    testALoopingVoiceIsNeverFinishedAndIsNeverReaped();
    testAFinishedOneShotIsFreedRatherThanKept();
    testStoppingTheVoicesOfAClipEndsTheFadeOfAVoiceTheCapTook();
    testUnloadingAClipEndsTheFadeOfAVoiceTheCapTook();
    testAClipUnderAFadingVoiceIsNotReplaced();
    testALiveVoiceTakesANewGroupLoopAndPriorityFromTheEngine();
    testAnEditIsComparedWithWhatTheVoiceWasStartedWith();
    testAVoiceIsFoundByWhatItPlaysNotByWhatItsSourceNamesNow();
    testALoopingSourceFollowsAChangedSoundFile();

    testAClipBuiltInMemoryPlaysLikeAFile();
    testAnEmptyClipIsRefusedRatherThanCached();
    testARegisteredClipCanBeReplacedWhileNothingIsPlayingIt();
    testAnUnregisteredNameStillFailsRatherThanInventingSilence();
}

// The formats group (S11, step 5): FLAC, 24-bit WAV and the loops a file carries, and the MP3 folder tool. Counted apart from
// the two groups before it, which must not change.
static void runFormatTests() {
    testAMonoFlacDecodesToExactlyTheSamplesItWasMadeFrom();
    testLoadFlacIsWhatLoadDoesForAFlacName();
    testAStereoFlacKeepsItsChannelsApart();
    testMoreThanTwoChannelsAreRefusedByName();
    testA24BitWavIsReadAtTheRightLevel();
    testA24BitFlacIsTheSamplesOfItsWav();
    testA24BitWavThatIsFloatIsStillRefused();
    testADepthThatIsNotEightSixteenTwentyFourOrThirtyTwoIsRefused();
    testATruncatedFlacDecodesAsFarAsItGoes();
    testWhatIsNotAFlacIsRefusedWithAReason();
    testAFlacIsRecognisedWhateverTheCaseOfItsNameAndTheRefusalNamesIt();
    testAFlacBehindAnId3TagIsRead();
    testTheFlacDecodersReadingOfAnId3TagIsExactAboutWhereItEnds();
    testTheFirstSmplChunkOfAWavIsTheOneRead();
    testAStreamOfManyPullsIsHeldInRoomOfItsOwnSizeAndARefusalEmptiesWhatWasThere();
    testALoopThatIsRefusedLeavesNoStartOrEndBehind();
    testAFileTooLargeToDecodeInOnePieceIsRefusedByName();
    testTheDecodedSizeIsCappedAndTheAllocationWithIt();
    testALengthTheHeaderClaimsIsNotBelieved();
    testDamagedFlacsNeverBreakTheDecoder();
    testAWavWithNoSmplChunkHasNoLoop();
    testTheFirstLoopOfAnSmplChunkIsTheClipsLoopAndItsEndIsInclusive();
    testTheEmbeddedSmplWavHasItsLoopAndItsAudio();
    testALoopThatDoesNotFitTheClipIsNoLoop();
    testAnSmplChunkThatIsShortOrLiesAboutItsLoopsIsSafe();
    testAnSmplChunkBehindTheAudioIsRead();
    testTheLoopIsInFramesWhateverTheDepthAndChannels();
    testARefusedWavLeavesNoLoopBehind();
    testAnOggWithLoopTagsHasItsLoop();
    testADamagedOggCommentHeaderIsRefusedAndNeverCrashes();
    testVorbisLoopTagsAreParsedStrictly();
    testTheLoopHelpersAgreeOnWhatIsUsable();
    testTheMp3FolderToolFailsWhereItShouldAndPassesWhereItShould();
}

// The MP3 group, apart from the rest so main can say how many checks it added: the
// checks before it are the ones this suite had when MP3 gained a decoder off
// Windows, and they must not change.
static void runMp3Tests() {
    testTheDecoderReadsAStereoToneFaithfully();
    testTheDecoderReadsAMonoMpeg2Stream();
    testAStreamWithoutALameHeaderIsNotTrimmed();
    testTagsAroundAStreamAreSkipped();
    testAnAbsurdLengthInTheHeaderIsNotBelieved();
    testTheDecoderRefusesWhatIsNotAnMp3WithAReason();
    testATruncatedStreamDecodesAsFarAsItGoes();
    testTheDecodedSizeIsCapped();
    testAllocationNeverExceedsTheCap();
    testAFormatChangeIsRefused();
    testAFormatChangeInTheMiddleIsRefused();
    testDamagedStreamsNeverBreakTheDecoder();
    testTheAlignmentHelperFindsAKnownShift();
    testTheComparisonFindsATrimmedStartOnRealCodecOutput();
    testTheToneMeasurementSurvivesALeadInOfSilence();
    testLoadMp3AgreesWithTheDecoder();
    testBrokenMp3FilesAreRefusedThroughLoad();
    testAnMp3IsRecognisedWhateverTheCaseOfItsName();
}

// The Windows A/B (S10 step 5), and any listening check of a backend: `--play <file> <seconds> [pan] [loop]` opens the REAL
// output device, plays one file for that long, and says what happened. It is not a check and counts nothing. A
// loopback capture of one run is what is compared with another: the old per-voice XAudio2 backend (build this file
// against the commit before step 5's, whose engine API it uses unchanged) against the output device that pulls from the
// mixer, for the RMS of an unpanned mono and stereo clip, the start latency and, with `loop` and 600 seconds, a ten
// minute run in which the log must hold no "output ran dry N time(s)" line. Exit 0: a voice started and played; 1: the engine refused it;
// 2: the command line; 77: there is no output device here (NOT CHECKED, never a pass).
static int runPlay(const char* file, const char* secondsText, const char* panText, bool loop) {
    char* end = nullptr;
    const double seconds = std::strtod(secondsText, &end);
    float pan = 0.0f;
    bool panOk = true;
    if (panText) {
        char* panEnd = nullptr;
        pan = std::strtof(panText, &panEnd);
        panOk = panEnd != panText && *panEnd == '\0' && std::isfinite(pan) && pan >= -1.0f && pan <= 1.0f;
    }
    if (end == secondsText || *end != '\0' || !(seconds > 0.0) || seconds > 3600.0 || !panOk) {
        std::printf("usage: test_audio --play <file> <seconds 0..3600> [pan -1..1] [loop]\n");
        return 2;
    }

    AudioEngine engine;
    std::printf("AudioEngine: %s\n", engine.GetStatus().c_str());
    if (!engine.IsAvailable() || engine.IsHeadless()) {
        std::printf("NOT CHECKED: there is no audio output device on this machine.\n");
        return 77;
    }

    AudioPlayParams params;
    params.loop = loop;
    params.pan = pan;
    AudioPlayStatus status = AudioPlayStatus::Started;
    const AudioEngine::VoiceId voice = engine.Play(file, params, &status);
    if (voice == AudioEngine::kInvalidVoice) {
        std::printf("FAIL: Play(%s) was refused, status %d (0 Started, 1 Virtualised, 2 NoDevice, 3 ClipUnavailable, 4 Refused)\n", file,
                    static_cast<int>(status));
        return 1;
    }
    std::printf("playing %s for up to %.1f s, pan %.2f%s\n", file, seconds, static_cast<double>(pan), loop ? ", looping" : "");

    const auto begin = std::chrono::steady_clock::now();
    bool endedByItself = false;
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count() < seconds) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (!engine.IsVoicePlaying(voice)) {
            endedByItself = true;
            break;
        }
    }
    const double played = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
    // The mixer says a one-shot is over a device block before the device has played it out; the tail is let finish.
    if (endedByItself) std::this_thread::sleep_for(std::chrono::milliseconds(250));

    const AudioStats stats = engine.GetStats();
    std::printf("%s after %.2f s: %u voice(s), peak %u, %llu stolen, %llu refused. A line 'The XAudio2 output ran dry N time(s)' anywhere in this log is an underrun.\n",
                endedByItself ? "ended by itself" : "stopped", played, stats.voices, stats.peakVoices,
                static_cast<unsigned long long>(stats.stolen), static_cast<unsigned long long>(stats.refused));
    return 0;
}

// The floor is what runs WITHOUT an output device, where a machine with one runs a few more; the
// executable prints the figure each run (see the last paragraph for today's). It began at 54 checks, when the voice cases
// were not counted without a device (since S10's headless engine they are), and until the number agreed with what the suite
// did a machine with no sound card - a Linux CI runner, WSL - failed the suite for skipping exactly what it was told it may.
//
// Raised from 47 with the two decoder-choice cases, which need no device: they
// only ask AudioClip which loader a name resolves to. A floor left behind by
// the tests it guards stops guarding, which is the one thing it is for.
//
// Raised from 54 to 72 with the two Ogg Vorbis cases, eighteen checks and none
// of them near a device: six for a missing file, three for each of four files
// that are not Ogg Vorbis.
//
// Raised from 72 to 250 with the MP3 decoder: the MP3 group adds 207 checks off
// Windows (279 in all from a working directory without the shipped ambient clip),
// none of them near a device. The floor sits a little under that, so a handful of
// checks more or less does not trip it; Media Foundation's comparison adds a few
// more on Windows, which the floor does not count on. (The executable prints both
// figures each run, "N checks before the MP3 group, M in it": read them there, not
// from this comment, which is only right until the next test is added.)
//
// Raised from 250 to 269 with S10's headless engine: the five voice-level cases above (reload stops the voice, a voice is
// found by what it plays, a looping source follows a changed file, a looping voice is never reaped, a finished one-shot is
// freed) were guarded by "if Play returned a voice" and counted nothing on a machine with no sound card; on a headless
// engine they are counted, 19 more checks than the 295 this suite printed without a device.
//
// Raised from 269 to 291 with the review's three clip-lifetime cases (a voice the cap took the place of is ended by
// StopVoicesUsing and UnloadClip and holds its clip against AddClip): 22 checks, none near a device.
//
// Raised from 291 to 355 with the review's live-mode case (an edit to a playing voice's group, loop flag and priority reaches
// it through the engine) and so that the floor is the count this executable prints on a machine with no sound card: 355, 148
// before the MP3 group and 207 in it. The 291 was the 269 plus the 22 of the clip-lifetime cases, and the suite printed
// 318 then, so a case that stopped running would have been seen only past 27 checks.
//
// Raised from 355 to 367 with the case that holds an edit to what the voice was STARTED with (the engine's record of a voice:
// a loop started by its parameters turned off by one edit, a priority raised and put back, a voice started in a muted group
// moved out of it, a group that does not exist taken for Sfx): 12 checks, 160 before the MP3 group and 207 in it.
//
// ---- What the engine says about itself (S34) ------------------------------------------------------------------
//
// Diagnostics on a headless engine (a mixer with no device) and the text made from it. The text is checked against
// strings written out here, so a change of the format is a change somebody made on purpose.

static void testTheDiagnosticsSayWhatAHeadlessEngineIsDoing() {
    AudioEngine engine(headlessEngine(48000));
    engine.AddClip("generated:diag-tone", toneClip(48000));
    engine.AddClip("generated:diag-other", toneClip(48000));
    const uint8_t dialog = engine.DefineGroup("Dialog");
    AudioPlayParams music;
    music.group = AudioGroups::Music;
    music.loop = true;
    AudioPlayParams voiced;
    voiced.group = dialog;
    voiced.volume = 0.5f;
    const AudioEngine::VoiceId a = engine.Play("generated:diag-tone", music);
    const AudioEngine::VoiceId b = engine.Play("generated:diag-other", voiced);
    engine.PumpHeadless(480);

    AudioDiagnostics d = engine.Diagnostics();
    CHECK(d.available && d.headless && !d.stale);
    CHECK_MSG(d.status == engine.GetStatus() && !d.status.empty(), "the status is the engine's own sentence");
    CHECK_EQ(d.sampleRate, 48000u);
    CHECK_EQ(d.channels, 2u);
    CHECK_MSG(std::string(d.stream.backend) == "headless", "a headless engine says so");
    CHECK_EQ(d.cost.blocks, uint64_t{1});
    CHECK_EQ(d.cost.frames, uint64_t{480});
    CHECK_EQ(d.stream.callbacks, uint64_t{1});
    CHECK_EQ(d.stream.framesPulled, uint64_t{480});
    CHECK_EQ(d.stream.underruns, int64_t{0});
    CHECK_EQ(d.stream.deviceGlitches, int64_t{-1});
    CHECK(d.stream.latencySeconds < 0.0 && d.stream.periodFrames == 0 && d.stream.periodCount == 0);
    CHECK(d.master.peak[0] > 0.0f && d.master.rms[0] > 0.0f && d.master.highest[0] > 0.0f);
    CHECK_EQ(d.stats.voices, 2u);
    CHECK_EQ(d.stats.peakVoices, 2u);

    CHECK_EQ(d.voices.size(), size_t{2});
    if (d.voices.size() == 2) {
        CHECK_MSG(d.voices[0].row.id == a && d.voices[0].path == "generated:diag-tone", "the path is the clip's name");
        CHECK(d.voices[1].row.id == b && d.voices[1].path == "generated:diag-other");
        CHECK(d.voices[0].row.group == AudioGroups::Music && d.voices[0].row.loop);
        CHECK(d.voices[1].row.group == dialog && !d.voices[1].row.loop);
    }

    const std::vector<std::string> expectedNames = {"Master", "Music", "Sfx", "Ui", "Voice", "Ambient", "Dialog"};
    CHECK_EQ(d.groups.size(), expectedNames.size());
    if (d.groups.size() == expectedNames.size()) {
        bool named = true;
        for (size_t i = 0; i < expectedNames.size(); ++i) named = named && d.groups[i].name == expectedNames[i] && d.groups[i].group == i && d.groups[i].gain == 1.0f && !d.groups[i].paused;
        CHECK_MSG(named, "Master, the five built-ins and every group a game defined, in slot order, at gain 1 and not paused");
        CHECK_EQ(d.groups[0].voices, 2u);   // Master's is the total
        CHECK_EQ(d.groups[1].voices, 1u);
        CHECK_EQ(d.groups[2].voices, 0u);
        CHECK_EQ(d.groups[6].voices, 1u);
    }

    engine.SetGroupGain(AudioGroups::Music, 0.5f);
    engine.SetGroupPaused(dialog, true, 0.0f);
    engine.PumpHeadless(480);
    d = engine.Diagnostics();
    CHECK(d.groups.size() == 7 && d.groups[1].gain == 0.5f);
    CHECK_MSG(d.groups.size() == 7 && d.groups[6].paused && !d.groups[1].paused, "a paused group reads paused");
    CHECK(d.voices.size() == 2 && d.voices[1].row.paused && !d.voices[0].row.paused);

    engine.Stop(a);
    engine.PumpHeadless(480);
    d = engine.Diagnostics();
    CHECK_EQ(d.voices.size(), size_t{1});
    CHECK_MSG(d.voices.size() == 1 && d.voices[0].row.id == b, "a stopped voice is gone");
    CHECK(d.groups.size() == 7 && d.groups[0].voices == 1 && d.groups[1].voices == 0);
}

// The limiter and a duck rule at work (HK17) are in what the engine says of itself: the frames turned down and the factor each ducked group is at.
static void testTheDiagnosticsSayWhatTheLimiterAndADuckDo() {
    AudioEngine engine(headlessEngine(48000));
    engine.AddClip("generated:diag-tone", toneClip(48000));
    engine.AddClip("generated:diag-other", toneClip(48000));
    AudioPlayParams music;
    music.group = AudioGroups::Music;
    music.loop = true;
    AudioPlayParams voice;
    voice.group = AudioGroups::Voice;
    engine.Play("generated:diag-tone", music);
    engine.PumpHeadless(480);
    AudioDiagnostics d = engine.Diagnostics();
    CHECK(d.groups.size() == 6 && d.groups[1].duck == 1.0f);
    CHECK_MSG(FormatAudioBlock(d).find("limiter") == std::string::npos && FormatAudioBlock(d).find("duck") == std::string::npos, "nothing idle is said");

    AudioDuckRule rule;
    rule.gain = 0.25f;
    rule.attackSeconds = 0.01f;
    CHECK(engine.SetDuck(0, rule));
    AudioLimiterSettings limiter;
    limiter.enabled = true;
    limiter.ceiling = 0.2f;
    CHECK(engine.SetLimiter(limiter));
    engine.Play("generated:diag-other", voice);
    engine.PumpHeadless(4800);
    d = engine.Diagnostics();
    CHECK_MSG(d.groups.size() == 6 && d.groups[1].duck == 0.25f, "music is at the rule's depth");
    CHECK_MSG(d.groups.size() == 6 && d.groups[4].duck == 1.0f && d.groups[0].duck == 1.0f, "and the other groups are not turned down");
    CHECK(d.stats.limitedFrames > 0 && d.stats.maxReductionDb > 0.0f);
    const std::string said = FormatAudioBlock(d);
    CHECK_MSG(said.find("  limiter " + std::to_string(d.stats.limitedFrames) + " frames turned down, deepest ") != std::string::npos && said.find("  duck Music 0.25\n") != std::string::npos,
              "got\n" + said);
}

static void testDiagnosticsAskedForDuringAMixAreTheLastOnesAndSaySo() {
    AudioEngine engine(headlessEngine(48000));
    engine.AddClip("generated:diag-tone", toneClip(48000));
    engine.Play("generated:diag-tone", true, 1.0f, 1.0f);
    engine.PumpHeadless(480);
    const AudioDiagnostics before = engine.Diagnostics();
    CHECK(!before.stale && before.cost.blocks == 1);

    AudioMixer* mixer = engine.MixerForTest();
    CHECK(mixer != nullptr);
    if (mixer == nullptr) return;
    std::atomic<bool> answered{false};
    bool answeredWhileMixing = false;
    AudioDiagnostics during;
    std::thread asker;
    mixer->SetBlockProbeForTest([&] {
        if (asker.joinable()) return;
        asker = std::thread([&] {
            during = engine.Diagnostics();
            answered.store(true);
        });
        for (int i = 0; i < 2000 && !answered.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        answeredWhileMixing = answered.load();
    });
    engine.PumpHeadless(480);
    if (asker.joinable()) asker.join();
    mixer->SetBlockProbeForTest(nullptr);

    CHECK_MSG(answeredWhileMixing, "Diagnostics never waits for the audio thread");
    CHECK_MSG(during.stale, "and says its numbers are old");
    CHECK_EQ(during.cost.blocks, before.cost.blocks);
    CHECK_EQ(during.voices.size(), before.voices.size());
    CHECK(during.master.peak[0] == before.master.peak[0]);
    CHECK_MSG(during.stream.callbacks == before.cost.blocks, "the stream's numbers go with the snapshot they are read with");

    const AudioDiagnostics after = engine.Diagnostics();
    CHECK(!after.stale);
    CHECK_EQ(after.cost.blocks, before.cost.blocks + 1);

    // Asked during a mix before there was ever a good answer: it says what it can without the mixer, and nothing it would have to invent.
    AudioEngine young(headlessEngine(48000));
    young.AddClip("generated:diag-tone", toneClip(48000));
    young.Play("generated:diag-tone", true, 1.0f, 1.0f);
    AudioDiagnostics first;
    std::atomic<bool> asked{false};
    std::thread other;
    young.MixerForTest()->SetBlockProbeForTest([&] {
        if (other.joinable()) return;
        other = std::thread([&] {
            first = young.Diagnostics();
            asked.store(true);
        });
        for (int i = 0; i < 2000 && !asked.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    young.PumpHeadless(480);
    if (other.joinable()) other.join();
    young.MixerForTest()->SetBlockProbeForTest(nullptr);
    CHECK(first.stale && first.available && first.headless && first.sampleRate == 48000 && first.channels == 2);
    CHECK_MSG(std::string(first.stream.backend) == "headless", "the backend is known without the mixer");
    CHECK_MSG(first.groups.empty() && first.voices.empty() && first.stats.peakVoices == 0,
              "and nothing about the mixer is made up: no group reads at a gain of zero");
}

// The editor asks this every frame, header open or not: it must not wait for a block being mixed.
static void testThePeakVoiceCountIsReadWithoutWaitingForTheMix() {
    AudioEngine engine(headlessEngine(48000));
    CHECK_EQ(engine.PeakVoices(), 0u);
    engine.AddClip("generated:diag-tone", toneClip(48000));
    engine.Play("generated:diag-tone", true, 1.0f, 1.0f);
    engine.Play("generated:diag-tone", true, 1.0f, 1.0f);
    engine.PumpHeadless(480);
    CHECK_EQ(engine.PeakVoices(), 2u);
    CHECK_EQ(engine.PeakVoices(), engine.GetStats().peakVoices);

    std::atomic<bool> answered{false};
    bool answeredWhileMixing = false;
    uint32_t during = 0;
    std::thread asker;
    engine.MixerForTest()->SetBlockProbeForTest([&] {
        if (asker.joinable()) return;
        asker = std::thread([&] {
            during = engine.PeakVoices();
            answered.store(true);
        });
        for (int i = 0; i < 2000 && !answered.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        answeredWhileMixing = answered.load();
    });
    engine.PumpHeadless(480);
    if (asker.joinable()) asker.join();
    engine.MixerForTest()->SetBlockProbeForTest(nullptr);
    CHECK_MSG(answeredWhileMixing, "PeakVoices never waits for the audio thread");
    CHECK_EQ(during, 2u);
}

static void testDiagnosticsOfAnEngineWithNoDeviceSayOnlyWhy() {
    AudioEngine device;   // the machine's own output, which this box may not have
    const AudioDiagnostics d = device.Diagnostics();
    if (!device.IsAvailable()) {
        CHECK(!d.available && !d.headless);
        CHECK_MSG(!d.status.empty() && d.status == device.GetStatus(), "why there is no sound");
        CHECK(d.voices.empty() && d.groups.empty() && d.stats.peakVoices == 0);
        CHECK(std::string(d.stream.backend) == "none");
    } else {
        CHECK(d.available && !d.headless);
        CHECK_MSG(!d.status.empty() && d.status == device.GetStatus(), "the status of the device");
        CHECK(d.voices.empty() && d.groups.size() == 6 && d.stats.peakVoices == 0);
        CHECK(std::string(d.stream.backend) != "none" && std::string(d.stream.backend) != "headless");
    }
}

// A hand-made diagnostics, every number different from every other, for the text.
static AudioDiagnostics sampleDiagnostics() {
    AudioDiagnostics d;
    d.available = true;
    d.headless = true;
    d.status = "headless (no device).";
    d.sampleRate = 48000;
    d.channels = 2;
    d.stats.voices = 2;
    d.stats.peakVoices = 3;
    d.stats.virtualVoices = 1;
    d.stats.stolen = 4;
    d.stats.refused = 5;
    d.stats.virtualised = 6;
    d.stats.eventsDropped = 7;
    d.master.peak[0] = 0.5f;
    d.master.peak[1] = 0.25f;
    d.master.rms[0] = 0.125f;
    d.master.rms[1] = 0.06f;
    d.master.highest[0] = 0.75f;
    d.master.highest[1] = 0.25f;
    d.cost.blocks = 10;
    d.cost.frames = 4800;
    d.cost.totalNanos = 120000;
    d.cost.maxNanos = 100000;
    d.cost.lastNanos = 5000;
    d.stream.backend = "headless";
    d.stream.callbacks = 10;
    d.stream.framesPulled = 4800;
    d.stream.underruns = 0;
    d.groups = {{0, "Master", 1.0f, false, 3}, {1, "Music", 1.0f, false, 1}, {6, "Dialog", 0.5f, true, 1}};
    AudioVoiceInfo first;
    first.row.id = 1;
    first.row.group = 1;
    first.row.loop = true;
    first.row.volume = 0.5f;
    first.row.positionSeconds = 1.27;
    first.row.durationSeconds = 3.0;
    first.path = "assets/audio/ambient.wav";
    AudioVoiceInfo second;
    second.row.id = 2;
    second.row.group = 6;
    second.row.volume = 0.25f;
    second.row.isVirtual = true;
    second.row.paused = true;
    second.row.positionSeconds = 0.5;
    second.row.durationSeconds = 2.0;
    second.path = "C:\\game\\talk.ogg";
    AudioVoiceInfo third;
    third.row.id = 3;
    third.row.group = 9;
    third.row.volume = 1.0f;
    third.row.positionSeconds = -1.0;
    third.row.durationSeconds = -1.0;
    d.voices = {first, second, third};
    return d;
}

static void testTheReadoutIsTheseStrings() {
    AudioDiagnostics d = sampleDiagnostics();
    const std::string block =
        "[Audio]\n"
        "  backend headless, 48000 Hz, 2 channel(s)\n"
        "  voices 2, peak 3 (virtual 1), stolen 4, refused 5, virtualised 6, events dropped 7\n"
        "  master peak 0.500 0.250, rms 0.125 0.060, highest 0.750 0.250\n"
        "  mix 10 blocks, 4800 frames, mean 0.012 ms, max 0.100 ms\n"
        "  stream 10 callbacks, underruns 0, glitches unknown, latency unknown\n";
    CHECK_MSG(FormatAudioBlock(d) == block, "the block, got\n" + FormatAudioBlock(d));

    const std::vector<std::string> summary = {
        "backend headless, 48000 Hz, 2 channel(s)",
        "voices 2, peak 3 (virtual 1), stolen 4, refused 5, virtualised 6, events dropped 7",
        "master peak 0.500 0.250, rms 0.125 0.060, highest 0.750 0.250",
        "mix 10 blocks, 4800 frames, mean 0.012 ms, max 0.100 ms",
        "stream 10 callbacks, underruns 0, glitches unknown, latency unknown",
    };
    const std::vector<std::string> voices = {
        "ambient.wav (Music) vol 0.50, 1.3 of 3.0 s",
        "talk.ogg (Dialog) vol 0.25, 0.5 of 2.0 s, virtual, paused",
        "(unnamed) (group 9) vol 1.00, ? of ? s",
    };
    std::vector<std::string> all = summary;
    all.insert(all.end(), voices.begin(), voices.end());
    CHECK_MSG(FormatAudioReadout(d) == all, "the readout is the summary and one line a voice");
    CHECK_MSG(FormatAudioReadout(d, 3) == all, "exactly the limit needs no 'more' line");
    std::vector<std::string> cut = summary;
    cut.push_back(voices[0]);
    cut.push_back(voices[1]);
    cut.push_back("and 1 more");
    CHECK_MSG(FormatAudioReadout(d, 2) == cut, "one over the limit says how many are not shown");
    std::vector<std::string> none = summary;
    none.push_back("and 3 more");
    CHECK(FormatAudioReadout(d, 0) == none);

    CHECK_MSG(FormatAudioLine(d) == "audio headless: 2 voices (peak 3), master 0.500, mix max 0.100 ms, underruns 0", "the log line's segment, got " + FormatAudioLine(d));

    // The unknown values and the measured ones.
    d.stale = true;
    d.stream.underruns = -1;
    CHECK(FormatAudioReadout(d, 0)[0] == "backend headless, 48000 Hz, 2 channel(s), stale");
    CHECK(FormatAudioLine(d) == "audio headless: 2 voices (peak 3), master 0.500, mix max 0.100 ms, underruns unknown");
    d.stale = false;
    d.stream.underruns = 3;
    d.stream.deviceGlitches = 2;
    d.stream.latencySeconds = 0.1;
    CHECK(FormatAudioReadout(d, 0)[4] == "stream 10 callbacks, underruns 3, glitches 2, latency 100.0 ms");
    d.channels = 1;
    CHECK(FormatAudioReadout(d, 0)[2] == "master peak 0.500, rms 0.125, highest 0.750");
    d.cost = AudioMixCost{};
    CHECK(FormatAudioReadout(d, 0)[3] == "mix 0 blocks, 0 frames, mean 0.000 ms, max 0.000 ms");

    // The limiter and the ducking (HK17) are said only while they have something to say: the strings above, which are of neither, are unchanged.
    AudioDiagnostics quiet = sampleDiagnostics();
    quiet.stats.limitedFrames = 67500;
    quiet.stats.maxReductionDb = 8.9f;
    std::vector<std::string> worked = summary;
    worked.push_back("limiter 67500 frames turned down, deepest 8.9 dB");
    CHECK_MSG(FormatAudioReadout(quiet, 0) == std::vector<std::string>({worked[0], worked[1], worked[2], worked[3], worked[4], worked[5], "and 3 more"}), "the limiter's line");
    CHECK_MSG(FormatAudioBlock(quiet) == block + "  limiter 67500 frames turned down, deepest 8.9 dB\n", "got\n" + FormatAudioBlock(quiet));
    quiet.stats.limitedFrames = 0;
    quiet.stats.maxReductionDb = 0.0f;
    quiet.groups[1].duck = 0.35f;
    CHECK_MSG(FormatAudioBlock(quiet) == block + "  duck Music 0.35\n", "got\n" + FormatAudioBlock(quiet));
    quiet.groups[2].duck = 0.5f;
    quiet.stats.limitedFrames = 1;
    quiet.stats.maxReductionDb = 0.04f;
    CHECK_MSG(FormatAudioBlock(quiet) == block + "  limiter 1 frames turned down, deepest 0.0 dB\n  duck Music 0.35, Dialog 0.50\n", "got\n" + FormatAudioBlock(quiet));
    CHECK(FormatAudioReadout(quiet).size() == all.size() + 2);

    AudioDiagnostics off;
    off.status = "no sound card";
    CHECK_MSG(FormatAudioBlock(off) == "[Audio]\n  unavailable: no sound card\n", "got\n" + FormatAudioBlock(off));
    CHECK(FormatAudioReadout(off) == std::vector<std::string>{"unavailable: no sound card"});
    CHECK(FormatAudioLine(off) == "audio unavailable");
}

static void testAudioIsWorthReportingOnceAVoiceHasPlayed() {
    AudioDiagnostics d;
    CHECK_MSG(!AudioWorthReporting(d), "no device: nothing to report");
    d.stats.peakVoices = 4;
    CHECK_MSG(!AudioWorthReporting(d), "no device, whatever the counts say");
    d.available = true;
    CHECK(AudioWorthReporting(d));
    d.stats.peakVoices = 0;
    CHECK_MSG(!AudioWorthReporting(d), "a run that never played a sound says nothing");
    d.stats.peakVoices = 1;
    d.stats.voices = 0;
    CHECK_MSG(AudioWorthReporting(d), "and one that played and stopped still does");

    AudioEngine engine(headlessEngine(48000));
    CHECK(!AudioWorthReporting(engine.Diagnostics()));
    engine.AddClip("generated:diag-tone", toneClip(64));
    engine.Play("generated:diag-tone", false, 1.0f, 1.0f);
    CHECK(AudioWorthReporting(engine.Diagnostics()));
}

// ---- STREAMING OF LONG MUSIC (card HK19) ----

static AudioClip silenceClip(size_t frames, uint16_t channels) {
    AudioClip clip;
    clip.channels = channels;
    clip.sampleRate = 8000;
    clip.bitsPerSample = 16;
    clip.pcm.assign(frames * channels * 2, 0);
    return clip;
}

static void testStatsCountTheClipsHeld() {
    AudioEngine engine(headlessEngine(8000));
    CHECK_EQ(engine.GetStats().clipCount, 0u);
    CHECK_EQ(engine.GetStats().clipBytes, uint64_t{0});

    engine.AddClip("generated:a", silenceClip(1000, 1));
    engine.AddClip("generated:b", silenceClip(500, 2));
    CHECK_EQ(engine.GetStats().clipCount, 2u);
    CHECK_EQ(engine.GetStats().clipBytes, uint64_t{4000});
    CHECK_EQ(engine.Diagnostics().stats.clipCount, 2u);
    CHECK_EQ(engine.Diagnostics().stats.clipBytes, uint64_t{4000});

    // A load that failed is cached (as an empty clip) and is not a clip held.
    CHECK(engine.LoadClip("test_audio/there/is/no/such/file.wav") == nullptr);
    CHECK_EQ(engine.GetStats().clipCount, 2u);
    CHECK_EQ(engine.GetStats().clipBytes, uint64_t{4000});

    engine.UnloadClip("generated:a");
    CHECK_EQ(engine.GetStats().clipCount, 1u);
    CHECK_EQ(engine.GetStats().clipBytes, uint64_t{2000});
}

static void testTheEndOfRunLineSaysTheClipBytesAboveAMegabyte() {
    AudioStats stats;
    CHECK(DescribeResidentClips(stats).empty());
    stats.clipCount = 3;
    stats.clipBytes = 1024 * 1024;
    CHECK_MSG(DescribeResidentClips(stats).empty(), "a megabyte is not above a megabyte");
    stats.clipBytes = 1024 * 1024 + 1;
    const std::string line = DescribeResidentClips(stats);
    CHECK_MSG(!line.empty(), "above a megabyte the line is printed");
    CHECK_MSG(line.find("3 clip(s)") != std::string::npos, line);
    CHECK_MSG(line.find("1.0 MiB") != std::string::npos, line);
    stats.clipBytes = 37 * 1024 * 1024 + 512 * 1024;
    CHECK_MSG(DescribeResidentClips(stats).find("37.5 MiB") != std::string::npos, DescribeResidentClips(stats));
}

// ---- the header length probes (card HK19 step 2) ----

struct ProbeCase {
    const char* extension;
    Bytes bytes;
    std::string what;
};

static std::vector<ProbeCase> probeCases() {
    const auto of = [](const char* extension, const uint8_t* first, size_t count, const char* what) {
        return ProbeCase{extension, bytesOf(first, count), what};
    };
#define CASE(ext, name) of(ext, AudioFixtures::name, sizeof(AudioFixtures::name), #name)
    std::vector<ProbeCase> cases = {
        CASE(".wav", kMono16Wav), CASE(".wav", kSmplWav), CASE(".wav", kMono24Wav), CASE(".flac", kMono16Flac), CASE(".flac", kStereo16Flac),
        CASE(".flac", kMono24Flac), CASE(".ogg", kLoopOgg), CASE(".ogg", kLoopStartOgg),
    };
#undef CASE
    cases.push_back(of(".ogg", AudioStreamFixtures::kPagesOgg, sizeof(AudioStreamFixtures::kPagesOgg), "kPagesOgg"));
    cases.push_back(of(".flac", AudioStreamFixtures::kMultiFrameFlac, sizeof(AudioStreamFixtures::kMultiFrameFlac), "kMultiFrameFlac"));
    cases.push_back({".mp3", stereoTagged(), "kStereo44k"});
    cases.push_back({".mp3", monoTagged(), "kMono22k"});
    cases.push_back({".mp3", stereoUntagged(), "kStereo44k without its Info frame"});
    cases.push_back({".mp3", monoUntagged(), "kMono22k without its Info frame"});
    cases.push_back({".mp3", bytesOf(Mp3Fixtures::kMono24k, sizeof(Mp3Fixtures::kMono24k)), "kMono24k"});
    return cases;
}

// Writes the bytes to a file, asks both ways, and removes it. `decoded` is what AudioClip::Load made of it.
struct Asked {
    bool decoded{false};
    bool probed{false};
    AudioClip clip;
    AudioLength length;
    std::string decodeError;
    std::string probeError;
};

static Asked askBothWays(const char* extension, const Bytes& bytes) {
    const std::string path = std::string("test_audio_probe_tmp") + extension;
    writeBinary(path, bytes);
    Asked a;
    a.decoded = AudioClip::Load(path, a.clip, a.decodeError);
    a.probed = AudioClip::ProbeLength(path, a.length, a.probeError);
    std::remove(path.c_str());
    return a;
}

// The probe is what the whole decode says, or it says it cannot tell. It never says a number the decode would not.
static void checkTheProbeAgreesOrDeclines(const std::string& what, const Asked& a, bool mustAnswer) {
    if (mustAnswer) CHECK_MSG(a.probed, what + ": " + a.probeError);
    if (!a.probed) return;
    CHECK_MSG(a.decoded, what + ": the probe answered for a file that does not decode (" + a.decodeError + ")");
    if (!a.decoded) return;
    CHECK_MSG(a.length.frames == a.clip.frames(),
              what + ": frames " + std::to_string(a.length.frames) + " probed, " + std::to_string(a.clip.frames()) + " decoded");
    CHECK_MSG(a.length.sampleRate == a.clip.sampleRate, what);
    CHECK_MSG(a.length.channels == a.clip.channels, what);
    CHECK_MSG(a.length.loopStart == a.clip.loopStartFrame && a.length.loopEnd == a.clip.loopEndFrame,
              what + ": loop [" + std::to_string(a.length.loopStart) + ", " + std::to_string(a.length.loopEnd) + ") probed, [" +
                  std::to_string(a.clip.loopStartFrame) + ", " + std::to_string(a.clip.loopEndFrame) + ") decoded");
}

static void testTheProbeSaysWhatTheWholeDecodeSays() {
    for (const ProbeCase& c : probeCases()) {
        const Asked a = askBothWays(c.extension, c.bytes);
        CHECK_MSG(a.decoded, c.what + ": " + a.decodeError);
        checkTheProbeAgreesOrDeclines(c.what, a, true);
    }
    // A refused clip is not a length: three channels are refused by both.
    const Asked three = askBothWays(".flac", bytesOf(AudioFixtures::kThreeChannelFlac, sizeof(AudioFixtures::kThreeChannelFlac)));
    CHECK(!three.decoded);
    CHECK(!three.probed);
    // A format the engine does not read, and a file that is not there.
    AudioLength length;
    std::string error;
    CHECK(!AudioClip::ProbeLength("test_audio/there/is/no/such/file.ogg", length, error));
    CHECK(!error.empty());
    CHECK(!AudioClip::ProbeLength("test_audio.cpp", length, error));
}

// A file cut short, or with bytes after it: whatever the probe answers, it is what the decode says.
static void testTheProbeOfADamagedFileAgreesWithTheDecodeOrDeclines() {
    for (const ProbeCase& c : probeCases()) {
        for (const size_t part : {size_t{3}, size_t{30}, size_t{50}, size_t{70}, size_t{90}, size_t{99}}) {
            Bytes cut(c.bytes.begin(), c.bytes.begin() + static_cast<std::ptrdiff_t>(c.bytes.size() * part / 100));
            checkTheProbeAgreesOrDeclines(c.what + " cut to " + std::to_string(part) + "%", askBothWays(c.extension, cut), false);
        }
        Bytes shortByOne(c.bytes.begin(), c.bytes.end() - 1);
        checkTheProbeAgreesOrDeclines(c.what + " less its last byte", askBothWays(c.extension, shortByOne), false);
        Bytes junk = c.bytes;
        for (int i = 0; i < 200; ++i) junk.push_back(static_cast<uint8_t>(i * 29 + 7));
        checkTheProbeAgreesOrDeclines(c.what + " with 200 bytes after it", askBothWays(c.extension, junk), false);
        Bytes twice = c.bytes;
        twice.insert(twice.end(), c.bytes.begin(), c.bytes.end());
        checkTheProbeAgreesOrDeclines(c.what + " twice over", askBothWays(c.extension, twice), false);
    }
}

// The Ogg pages of a file, as (offset, length) pairs, and the CRC of one, for the cases that rebuild a stream.
static std::vector<std::pair<size_t, size_t>> oggPages(const Bytes& b) {
    std::vector<std::pair<size_t, size_t>> pages;
    size_t at = 0;
    while (at + 27 <= b.size() && std::memcmp(b.data() + at, "OggS", 4) == 0) {
        const size_t segments = b[at + 26];
        size_t length = 27 + segments;
        for (size_t i = 0; i < segments; ++i) length += b[at + 27 + i];
        if (at + length > b.size()) break;
        pages.emplace_back(at, length);
        at += length;
    }
    return pages;
}

static uint32_t oggCrcOf(const uint8_t* first, size_t count) {
    uint32_t crc = 0;
    for (size_t i = 0; i < count; ++i) {
        crc ^= static_cast<uint32_t>(first[i]) << 24;
        for (int k = 0; k < 8; ++k) crc = (crc & 0x80000000u) != 0 ? (crc << 1) ^ 0x04c11db7u : crc << 1;
    }
    return crc;
}

static void setOggPageCrc(Bytes& b, size_t at, size_t length) {
    for (int i = 0; i < 4; ++i) b[at + 22 + static_cast<size_t>(i)] = 0;
    const uint32_t crc = oggCrcOf(b.data() + at, length);
    for (int i = 0; i < 4; ++i) b[at + 22 + static_cast<size_t>(i)] = static_cast<uint8_t>(crc >> (8 * i));
}

static uint64_t oggGranuleAt(const Bytes& b, size_t at) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | b[at + 6 + static_cast<size_t>(i)];
    return v;
}

static void testAnOggTheProbeCannotProveIsNotAnswered() {
    const Bytes whole = bytesOf(AudioStreamFixtures::kPagesOgg, sizeof(AudioStreamFixtures::kPagesOgg));
    const auto pages = oggPages(whole);
    CHECK_MSG(pages.size() >= 8, "the fixture has many pages");
    if (pages.size() < 8) return;
    // A page dropped from the middle: the last page's granule still says the whole length, and the decode gives less.
    Bytes dropped = whole;
    dropped.erase(dropped.begin() + static_cast<std::ptrdiff_t>(pages[5].first),
                  dropped.begin() + static_cast<std::ptrdiff_t>(pages[5].first + pages[5].second));
    const Asked d = askBothWays(".ogg", dropped);
    CHECK_MSG(d.decoded && d.clip.frames() < 33075, "a dropped page makes a shorter clip, or this case tests nothing");
    CHECK_MSG(!d.probed, "a page dropped from the middle cannot be probed");

    // A stream that does not start at sample zero (cut out of a longer one): every granule carries an offset.
    Bytes shifted = whole;
    for (const auto& [at, length] : pages) {
        const uint64_t granule = oggGranuleAt(shifted, at);
        if (granule == 0 || granule == UINT64_MAX) continue;
        const uint64_t moved = granule + 100000;
        for (int i = 0; i < 8; ++i) shifted[at + 6 + static_cast<size_t>(i)] = static_cast<uint8_t>(moved >> (8 * i));
        setOggPageCrc(shifted, at, length);
    }
    CHECK_MSG(!askBothWays(".ogg", shifted).probed, "a stream that starts past zero cannot be probed");

    // Granules that fall short of what the packets decode to: a file trimmed with stream copy (`ffmpeg -ss -c copy`) keeps the packets before the
    // cut and says their positions are less, stb_vorbis hands out every sample, and the last granule is shorter than the clip. The same for a
    // stream joined from two or re-numbered part way, whose positions move at a later page, and for pages that move and move back.
    const auto moveFrom = [&](size_t from, size_t to, int64_t by) {
        Bytes moved = whole;
        for (size_t i = from; i < to && i < pages.size(); ++i) {
            const auto [at, length] = pages[i];
            const uint64_t granule = oggGranuleAt(moved, at);
            if (granule == 0 || granule == UINT64_MAX) continue;
            const uint64_t changed = static_cast<uint64_t>(static_cast<int64_t>(granule) + by);
            for (int k = 0; k < 8; ++k) moved[at + 6 + static_cast<size_t>(k)] = static_cast<uint8_t>(changed >> (8 * k));
            setOggPageCrc(moved, at, length);
        }
        return moved;
    };
    struct Moved {
        const char* what;
        size_t from;
        size_t to;
        int64_t by;
        bool longer;   // the whole decode is longer than the last granule says
    };
    for (const Moved& m : {Moved{"every position 200 early", 0, pages.size(), -200, true},
                           Moved{"every position 2000 early", 0, pages.size(), -2000, true},
                           Moved{"positions 128 early from the eighth page", 7, pages.size(), -128, true},
                           Moved{"positions 128 late from the eighth page", 7, pages.size(), 128, false},
                           Moved{"positions of pages 8 to 10 early", 7, 10, -128, false},
                           Moved{"the last page's position 100 early", pages.size() - 1, pages.size(), -100, false}}) {
        const Asked a = askBothWays(".ogg", moveFrom(m.from, m.to, m.by));
        checkTheProbeAgreesOrDeclines(m.what, a, false);
        if (m.longer) {
            const uint64_t said = static_cast<uint64_t>(33075 + m.by);
            CHECK_MSG(a.decoded && a.clip.frames() > said, std::string(m.what) + ": the decode is longer than the file says, or this tests nothing");
            CHECK_MSG(!a.probed, std::string(m.what) + ": cannot be probed");
        }
    }

    // One bit of an audio page flipped, and its CRC left wrong.
    Bytes flipped = whole;
    flipped[pages[6].first + pages[6].second - 3] ^= 0x10;
    CHECK_MSG(!askBothWays(".ogg", flipped).probed, "a page whose CRC is wrong cannot be probed");

    // The same intact stream with its CRCs rewritten by this file's own code is still the file (the helper is right).
    Bytes rewritten = whole;
    for (const auto& [at, length] : pages) setOggPageCrc(rewritten, at, length);
    CHECK_MSG(rewritten == whole, "the CRC this file computes is the encoder's");
    checkTheProbeAgreesOrDeclines("rewritten CRCs", askBothWays(".ogg", rewritten), true);

    // Without its end-of-stream flag, or with bytes between two pages.
    Bytes noEnd = whole;
    noEnd[pages.back().first + 5] &= static_cast<uint8_t>(0xFB); // every bit but 0x04, written so that no constant is cut short (MSVC C4310)
    setOggPageCrc(noEnd, pages.back().first, pages.back().second);
    CHECK_MSG(!askBothWays(".ogg", noEnd).probed, "a stream that does not say it ended cannot be probed");
    Bytes gap = whole;
    gap.insert(gap.begin() + static_cast<std::ptrdiff_t>(pages[7].first), size_t{5}, uint8_t{0});
    CHECK_MSG(!askBothWays(".ogg", gap).probed, "bytes between pages cannot be probed");
}

static void testAFlacTheProbeCannotProveIsNotAnswered() {
    const Bytes whole = bytesOf(AudioStreamFixtures::kMultiFrameFlac, sizeof(AudioStreamFixtures::kMultiFrameFlac));
    const Asked a = askBothWays(".flac", whole);
    CHECK_EQ(a.length.frames, uint64_t{6000});

    // A frame in the middle damaged: the end is still there, and the decode is short.
    Bytes damaged = whole;
    for (size_t i = 0; i < 16; ++i) damaged[whole.size() / 2 + i] ^= 0x5A;
    const Asked d = askBothWays(".flac", damaged);
    CHECK_MSG(d.decoded && d.clip.frames() < 6000, "the damage cost the decode frames, or this case tests nothing");
    CHECK_MSG(!d.probed, "a damaged frame cannot be probed");

    // STREAMINFO's total (36 bits, the low nibble of byte 21 and bytes 22 to 25 of the file) says less, more, or nothing.
    for (const uint32_t claimed : {uint32_t{0}, uint32_t{5000}, uint32_t{7000}}) {
        Bytes lied = whole;
        lied[21] = static_cast<uint8_t>(lied[21] & 0xF0u);
        for (int i = 0; i < 4; ++i) lied[22 + static_cast<size_t>(i)] = static_cast<uint8_t>(claimed >> (8 * (3 - i)));
        const Asked l = askBothWays(".flac", lied);
        CHECK_MSG(l.decoded, "the decode does not believe the total");
        checkTheProbeAgreesOrDeclines("a STREAMINFO that says " + std::to_string(claimed), l, false);
        CHECK_MSG(!l.probed, "a total that is not the stream's cannot be probed: " + std::to_string(claimed));
    }
}

// ---- the stream reader and its ring (card HK19 step 3) ----

// The fixtures that stream, with the whole decode each must give.
static std::vector<ProbeCase> streamCases() {
    std::vector<ProbeCase> cases;
    for (ProbeCase& c : probeCases()) {
        if (std::string(c.extension) != ".wav") cases.push_back(std::move(c));
    }
    return cases;
}

static AudioClip wholeOf(const ProbeCase& c) {
    const std::string path = std::string("test_audio_stream_tmp") + c.extension;
    writeBinary(path, c.bytes);
    AudioClip clip;
    std::string error;
    CHECK_MSG(AudioClip::Load(path, clip, error), c.what + ": " + error);
    std::remove(path.c_str());
    return clip;
}

static void testAStreamReaderGivesTheWholeDecodesSamples() {
    for (const ProbeCase& c : streamCases()) {
        const AudioClip whole = wholeOf(c);
        std::string error;
        auto reader = AudioStreamReader::Open(c.bytes, c.extension, error);
        CHECK_MSG(reader != nullptr, c.what + ": " + error);
        if (!reader) continue;
        CHECK_EQ(reader->Channels(), whole.channels);
        CHECK_EQ(reader->SampleRate(), whole.sampleRate);
        CHECK_EQ(reader->BitsPerSample(), whole.bitsPerSample);
        const size_t bytesPerFrame = reader->BytesPerFrame();
        // Asks of every size, small and large, make the same bytes.
        Bytes got;
        std::vector<uint8_t> piece;
        const size_t asks[] = {1, 7, 4096, 100, 3, 1153, 575, 577};
        for (size_t i = 0;; ++i) {
            const size_t ask = asks[i % std::size(asks)];
            piece.assign(ask * bytesPerFrame, 0xAB);
            const size_t read = reader->Read(piece.data(), ask);
            got.insert(got.end(), piece.begin(), piece.begin() + static_cast<std::ptrdiff_t>(read * bytesPerFrame));
            if (read < ask) break;
        }
        CHECK_MSG(got == whole.pcm, c.what + ": " + std::to_string(got.size()) + " bytes streamed, " + std::to_string(whole.pcm.size()) + " whole");
        uint8_t more[16] = {};
        CHECK_MSG(reader->Read(more, 1) == 0, c.what + ": nothing after the end");
    }
}

static void testAStreamReaderSeeksToTheFrameAskedFor() {
    for (const ProbeCase& c : streamCases()) {
        const AudioClip whole = wholeOf(c);
        std::string error;
        auto reader = AudioStreamReader::Open(c.bytes, c.extension, error);
        if (!reader) continue;
        const uint64_t frames = whole.frames();
        const size_t bytesPerFrame = reader->BytesPerFrame();
        // Forward, back, to the start, to where it is, and close to the end.
        const uint64_t targets[] = {frames / 3, frames / 2, 1, 0, frames - 5, 17, frames / 5, frames / 5 + 100};
        for (const uint64_t at : targets) {
            CHECK_MSG(reader->Seek(at), c.what + ": seek to " + std::to_string(at));
            const size_t want = static_cast<size_t>(std::min<uint64_t>(300, frames - at));
            Bytes piece(want * bytesPerFrame);
            const size_t read = reader->Read(piece.data(), want);
            CHECK_MSG(read == want, c.what + " at " + std::to_string(at) + ": read " + std::to_string(read));
            CHECK_MSG(std::memcmp(piece.data(), whole.pcm.data() + at * bytesPerFrame, read * bytesPerFrame) == 0,
                      c.what + " at " + std::to_string(at) + ": the frames after a seek are the clip's");
        }
    }
}

// Takes `count` frames from the source in play order, filling as it goes, and checks each against `clipFrame(position)`; false when it cannot.
static bool consume(AudioStreamSource& source, const AudioClip& whole, uint64_t first, uint64_t count,
                    const std::function<uint64_t(uint64_t)>& clipFrame, const std::string& what) {
    const size_t bytesPerFrame = whole.channels * (whole.bitsPerSample / 8u);
    for (uint64_t position = first; position < first + count; ++position) {
        const uint8_t* frame = nullptr;
        AudioStreamSource::At at = source.Frame(position, frame);
        if (at == AudioStreamSource::At::NotYet) {
            source.Release(position);
            source.Fill(1);
            at = source.Frame(position, frame);
        }
        if (at != AudioStreamSource::At::Have) {
            CHECK_MSG(false, what + ": position " + std::to_string(position) + " is not there");
            return false;
        }
        const uint64_t expected = clipFrame(position);
        if (std::memcmp(frame, whole.pcm.data() + expected * bytesPerFrame, bytesPerFrame) != 0) {
            CHECK_MSG(false, what + ": position " + std::to_string(position) + " is not clip frame " + std::to_string(expected));
            return false;
        }
    }
    return true;
}

static std::unique_ptr<AudioStreamSource> sourceOf(const ProbeCase& c, const AudioClip& whole, const AudioStreamConfig& config) {
    std::string error;
    auto reader = AudioStreamReader::Open(c.bytes, c.extension, error);
    CHECK_MSG(reader != nullptr, c.what + ": " + error);
    if (!reader) return nullptr;
    return std::make_unique<AudioStreamSource>(std::move(reader), whole.frames(), whole.loopStartFrame, whole.loopEndFrame, c.what, config);
}

// A tiny ring: 37 frames a chunk and as few places as there can be, so that a few hundred frames wrap it many times.
static AudioStreamConfig tinyRing() {
    AudioStreamConfig config;
    config.chunkFrames = 37;
    config.ringSeconds = 0.0;   // the floor: three places
    return config;
}

static void testARingGivesThePlayOrderOfAOneShotAndOfALoop() {
    for (const ProbeCase& c : streamCases()) {
        const AudioClip whole = wholeOf(c);
        const uint64_t n = whole.frames();
        auto source = sourceOf(c, whole, tinyRing());
        if (!source) continue;
        CHECK_EQ(source->ChunkPlaces(), 3u);

        // From the start to the end, once: the whole clip, then past the end.
        source->Restart(0, false, 0, 0);
        const uint64_t some = std::min<uint64_t>(n, 1500);
        consume(*source, whole, 0, some, [](uint64_t p) { return p; }, c.what + " once");
        if (some == n) {
            const uint8_t* frame = nullptr;
            source->Release(n);
            source->Fill(3);
            CHECK_MSG(source->Frame(n, frame) == AudioStreamSource::At::PastEnd, c.what + ": nothing after the end");
            CHECK_MSG(source->Frame(n + 40, frame) == AudioStreamSource::At::PastEnd, c.what);
        }

        // A loop inside the clip, started before it: the intro once, then [start, end) again and again.
        const uint64_t start = n / 4;
        const uint64_t end = std::max<uint64_t>(n / 4 + 101, n / 2);
        const uint64_t length = end - start;
        const auto looped = [&](uint64_t first) {
            return [first, start, end, length](uint64_t p) {
                const uint64_t raw = first + p;
                return raw < end ? raw : start + (raw - start) % length;
            };
        };
        source->Restart(0, true, start, end);
        consume(*source, whole, 0, end + 3 * length + 11, looped(0), c.what + " looped");
        // Started inside the loop, on its end, and past it: each wraps as a voice's cursor does.
        for (const uint64_t first : {start + 3, end - 1, end, end + 2 * length + 5}) {
            source->Restart(first, true, start, end);
            consume(*source, whole, 0, length + 40, [&](uint64_t p) {
                uint64_t raw = first < end ? first : start + (first - start) % length;
                raw += p;
                return raw < end ? raw : start + (raw - start) % length;
            }, c.what + " looped from " + std::to_string(first));
        }
        // A loop that does not fit the track is the whole of it.
        source->Restart(n - 2, true, n / 2, n * 3);
        consume(*source, whole, 0, 60, [&](uint64_t p) { return (n - 2 + p) < n ? n - 2 + p : n / 2 + (n - 2 + p - n) % (n - n / 2); }, c.what + " clamped");
    }
}

static void testARingHoldsNoMoreThanItsPlacesAndStartsAgainWhenToldTo() {
    const ProbeCase c{".ogg", bytesOf(AudioStreamFixtures::kPagesOgg, sizeof(AudioStreamFixtures::kPagesOgg)), "kPagesOgg"};
    const AudioClip whole = wholeOf(c);
    AudioStreamConfig config;
    config.chunkFrames = 1000;
    config.ringSeconds = 0.2;   // 22050 Hz: 4.41 thousand frames, five places
    auto source = sourceOf(c, whole, config);
    if (!source) return;
    CHECK_EQ(source->ChunkPlaces(), 5u);
    CHECK(source->Priming());
    CHECK_EQ(source->Fill(100), 5u);
    CHECK_EQ(source->ChunksHeld(), 5u);
    CHECK_EQ(source->Fill(100), 0u);   // full
    const uint8_t* frame = nullptr;
    CHECK(source->Frame(4999, frame) == AudioStreamSource::At::Have);
    CHECK(!source->Priming());
    CHECK(source->Frame(5000, frame) == AudioStreamSource::At::NotYet);
    source->Release(1999);   // the first chunk ends at 1000: one place is free
    CHECK_EQ(source->ChunksHeld(), 4u);
    CHECK_EQ(source->Fill(100), 1u);
    CHECK(source->Frame(5000, frame) == AudioStreamSource::At::Have);

    // Told to start again, everything held is gone and the next chunks are the new order's.
    source->Restart(30000, false, 0, 0);
    CHECK(source->Priming());
    CHECK_EQ(source->ChunksHeld(), 0u);
    CHECK(source->Frame(0, frame) == AudioStreamSource::At::NotYet);
    consume(*source, whole, 0, 3000, [](uint64_t p) { return 30000 + p; }, "from 30000");
    // What the source holds: the file and five chunks of stereo 16-bit frames.
    CHECK_EQ(source->BytesHeld(), c.bytes.size() + 5u * 1000u * 4u);
}

// Passes everything to a real reader and counts what it was asked for.
class CountingReader final : public AudioStreamReader {
public:
    explicit CountingReader(std::unique_ptr<AudioStreamReader> inner) : m_inner(std::move(inner)) {
        m_channels = m_inner->Channels();
        m_sampleRate = m_inner->SampleRate();
        m_bits = m_inner->BitsPerSample();
        m_headerLength = m_inner->HeaderLength();
    }
    size_t Read(uint8_t* pcm, size_t frames) override {
        const size_t got = m_inner->Read(pcm, frames);
        framesRead += got;
        return got;
    }
    bool Seek(uint64_t frame) override {
        ++seeks;
        return m_inner->Seek(frame);
    }
    uint64_t framesRead{0};
    uint32_t seeks{0};

private:
    std::unique_ptr<AudioStreamReader> m_inner;
};

// A short loop is decoded once and kept, so that going round costs no seek: an MP3's is a decode from the start of the file, and a short loop late in a
// long track never caught up.
static void testAShortLoopOfAStreamIsDecodedOnce() {
    size_t tried = 0;
    for (const ProbeCase& c : streamCases()) {
        const AudioClip whole = wholeOf(c);
        const uint64_t n = whole.frames();
        if (n < 400) continue;
        ++tried;
        const uint64_t start = n / 2;
        const uint64_t length = 101;
        const uint64_t end = start + length;
        const auto looped = [](uint64_t first, uint64_t from, uint64_t to) {
            return [first, from, to](uint64_t p) {
                const uint64_t raw = first + p;
                return raw < to ? raw : from + (raw - from) % (to - from);
            };
        };
        const auto counting = [&](const AudioStreamConfig& config, CountingReader*& reader) -> std::unique_ptr<AudioStreamSource> {
            std::string error;
            auto inner = AudioStreamReader::Open(c.bytes, c.extension, error);
            CHECK_MSG(inner != nullptr, c.what + ": " + error);
            if (!inner) return nullptr;
            auto counted = std::make_unique<CountingReader>(std::move(inner));
            reader = counted.get();
            return std::make_unique<AudioStreamSource>(std::move(counted), n, 0, 0, c.what, config);
        };
        CountingReader* reader = nullptr;
        auto source = counting(tinyRing(), reader);
        if (!source) continue;

        // Through the intro and twenty times round: the file is read up to the loop's end once, and never moved in.
        source->Restart(0, true, start, end);
        consume(*source, whole, 0, end + 20 * length, looped(0, start, end), c.what + " kept");
        CHECK_MSG(reader->framesRead == end && reader->seeks == 0u,
                  c.what + ": " + std::to_string(reader->framesRead) + " frames read, " + std::to_string(reader->seeks) + " seeks");
        // Told to start again inside the same loop, it has it all.
        source->Restart(start + 40, true, start, end);
        consume(*source, whole, 0, 5 * length, looped(start + 40, start, end), c.what + " kept, started inside");
        CHECK_MSG(reader->framesRead == end && reader->seeks == 0u, c.what + ": read again after a restart");
        // Other loop points are another loop: what was kept is not it. Both moved, then only the end (nearer), then only the start.
        for (const auto& [from, to] : {std::pair{start - 30, end + 7}, std::pair{start - 30, end}, std::pair{start - 10, end}}) {
            const uint64_t before = reader->framesRead;
            source->Restart(0, true, from, to);
            consume(*source, whole, 0, to + 5 * (to - from), looped(0, from, to), c.what + " loop from " + std::to_string(from));
            // Read once from the file's start to the loop's end, and not again.
            CHECK_MSG(reader->framesRead - before == to, c.what + " loop from " + std::to_string(from) + ": " + std::to_string(reader->framesRead - before) + " read");
        }

        // Started inside a loop that is not kept yet: what it starts with is not the whole of it, so the loop is read from its own start the next time.
        CountingReader* second = nullptr;
        auto middle = counting(tinyRing(), second);
        if (!middle) continue;
        middle->Restart(start + 40, true, start, end);
        consume(*middle, whole, 0, 20 * length, looped(start + 40, start, end), c.what + " from inside");
        CHECK_MSG(second->framesRead == (length - 40) + length, c.what + ": " + std::to_string(second->framesRead) + " frames read from inside");

        // A loop longer than what may be kept is read each time round, and gives the same frames.
        AudioStreamConfig small = tinyRing();
        small.loopKeepSeconds = (static_cast<double>(length) - 0.5) / static_cast<double>(whole.sampleRate);
        CountingReader* third = nullptr;
        auto unkept = counting(small, third);
        if (!unkept) continue;
        unkept->Restart(0, true, start, end);
        consume(*unkept, whole, 0, end + 4 * length, looped(0, start, end), c.what + " too long to keep");
        CHECK_MSG(third->framesRead >= end + 4 * length, c.what + ": a loop over the limit was kept");
    }
    CHECK(tried >= 6u);
}

// The end of the data is the end of the stream: a length that promised more, a file cut short.
static void testAStreamThatRunsOutBeforeItsLengthEndsThere() {
    const ProbeCase c{".flac", bytesOf(AudioStreamFixtures::kMultiFrameFlac, sizeof(AudioStreamFixtures::kMultiFrameFlac)), "kMultiFrameFlac"};
    const AudioClip whole = wholeOf(c);
    Bytes cut = c.bytes;
    cut.resize(cut.size() * 6 / 10);
    std::string error;
    auto reader = AudioStreamReader::Open(cut, ".flac", error);
    CHECK_MSG(reader != nullptr, error);
    if (!reader) return;
    AudioStreamSource source(std::move(reader), 6000, 0, 0, "cut", tinyRing());
    source.Restart(0, false, 0, 0);
    const uint8_t* frame = nullptr;
    uint64_t heard = 0;
    AudioStreamSource::At at = AudioStreamSource::At::Have;
    for (uint64_t position = 0; position < 7000 && at == AudioStreamSource::At::Have; ++position) {
        at = source.Frame(position, frame);
        if (at == AudioStreamSource::At::NotYet) {
            source.Release(position);
            source.Fill(1);
            at = source.Frame(position, frame);
        }
        if (at == AudioStreamSource::At::Have) ++heard;
    }
    CHECK(at == AudioStreamSource::At::PastEnd);
    CHECK_MSG(heard > 0 && heard < 6000, std::to_string(heard) + " frames heard");

    // A loop whose start the file no longer reaches ends too, and does not spin.
    auto again = AudioStreamReader::Open(cut, ".flac", error);
    if (!again) return;
    AudioStreamSource looping(std::move(again), 6000, 0, 0, "cut loop", tinyRing());
    looping.Restart(5500, true, 5500, 6000);
    CHECK_EQ(looping.Fill(3), 1u);
    CHECK(looping.Frame(0, frame) == AudioStreamSource::At::PastEnd);
    CHECK_EQ(looping.Fill(3), 0u);
    (void)whole;
}

// ---- a stream voice (card HK19 step 4) ----

static std::string streamFile(const ProbeCase& c) {
    const std::string path = std::string("test_audio_voice_tmp") + c.extension;
    writeBinary(path, c.bytes);
    return path;
}

// A headless engine at the clip's own rate, with a ring of `chunk` frames and as few places as there can be when `chunk` is not zero.
static AudioEngineOptions streamEngine(uint32_t rate, uint32_t chunk = 0) {
    AudioEngineOptions options = headlessEngine(rate);
    options.autoPump = false;
    if (chunk > 0) {
        options.stream.chunkFrames = chunk;
        options.stream.ringSeconds = 0.0;
    }
    return options;
}

// What `script` heard: it plays the file (streamed or whole) on a headless engine and pumps as it likes into `out`.
using VoiceScript = std::function<void(AudioEngine&, AudioEngine::VoiceId, std::vector<float>&)>;

static void pump(AudioEngine& engine, std::vector<float>& out, size_t frames) {
    const size_t at = out.size();
    out.resize(at + frames * 2);
    engine.PumpHeadless(frames, out.data() + at);
}

static std::vector<float> heard(const std::string& path, bool stream, const AudioPlayParams& asked, uint32_t rate, uint32_t chunk,
                                const VoiceScript& script, std::vector<AudioEvent>* events = nullptr, AudioStats* stats = nullptr) {
    AudioEngine engine(streamEngine(rate, chunk));
    AudioPlayParams params = asked;
    params.stream = stream;
    const AudioEngine::VoiceId voice = engine.Play(path, params, nullptr);
    CHECK(voice != AudioEngine::kInvalidVoice);
    CHECK_MSG(engine.HasClip(path) == !stream, path + (stream ? " streamed: not a clip the engine holds" : " whole"));
    std::vector<float> out;
    script(engine, voice, out);
    if (events) engine.PollEvents(*events);
    if (stats) *stats = engine.GetStats();
    return out;
}

static bool sameBits(const std::vector<float>& a, const std::vector<float>& b, const std::string& what) {
    if (a.size() != b.size()) {
        CHECK_MSG(false, what + ": " + std::to_string(a.size()) + " samples against " + std::to_string(b.size()));
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) {
            CHECK_MSG(false, what + ": frame " + std::to_string(i / 2) + " is " + std::to_string(a[i]) + " streamed and " + std::to_string(b[i]) + " whole");
            return false;
        }
    }
    CHECK(!a.empty());
    return true;
}

static float loudest(const std::vector<float>& samples) {
    float peak = 0.0f;
    for (const float v : samples) peak = std::max(peak, std::fabs(v));
    return peak;
}

static void testAStreamedVoiceIsTheWholeClipSampleForSample() {
    for (const ProbeCase& c : streamCases()) {
        const std::string path = streamFile(c);
        const AudioClip whole = wholeOf(c);
        const uint32_t rate = whole.sampleRate;
        const size_t n = static_cast<size_t>(whole.frames());
        for (const bool loop : {false, true}) {
            for (const uint32_t chunk : {0u, 61u}) {
                AudioPlayParams params;
                params.loop = loop;
                const VoiceScript script = [&](AudioEngine& engine, AudioEngine::VoiceId, std::vector<float>& out) {
                    pump(engine, out, loop ? n * 2 + 1234 : n + 500);
                };
                std::vector<AudioEvent> streamedEvents, wholeEvents;
                AudioStats stats;
                const auto a = heard(path, true, params, rate, chunk, script, &streamedEvents, &stats);
                const auto b = heard(path, false, params, rate, chunk, script, &wholeEvents);
                const std::string what = c.what + (loop ? " looped" : " once") + " chunk " + std::to_string(chunk);
                sameBits(a, b, what);
                CHECK_MSG(loudest(b) > 0.01f, what + ": there is something to hear");
                CHECK_MSG(streamedEvents.size() == wholeEvents.size(), what + ": " + std::to_string(streamedEvents.size()) + " events streamed, " +
                                                                           std::to_string(wholeEvents.size()) + " whole");
                for (size_t i = 0; i < std::min(streamedEvents.size(), wholeEvents.size()); ++i) CHECK(streamedEvents[i].kind == wholeEvents[i].kind);
                CHECK_EQ(stats.streamUnderruns, uint64_t{0});
                CHECK_EQ(stats.clipCount, uint32_t{0});
            }
        }
        std::remove(path.c_str());
    }
}

static void testAStreamedVoiceDoesNotCareHowTheBlocksAreCut() {
    const ProbeCase c{".ogg", bytesOf(AudioStreamFixtures::kPagesOgg, sizeof(AudioStreamFixtures::kPagesOgg)), "kPagesOgg"};
    const std::string path = streamFile(c);
    AudioPlayParams params;
    params.loop = true;   // the file names its loop: [4000, 24000)
    const auto cut = [&](size_t block) {
        return heard(path, true, params, 22050, 200, [block](AudioEngine& engine, AudioEngine::VoiceId, std::vector<float>& out) {
            for (size_t done = 0; done < 60000;) {
                const size_t take = std::min<size_t>(block, 60000 - done);
                pump(engine, out, take);
                done += take;
            }
        });
    };
    const auto whole = cut(60000);
    sameBits(cut(4096), whole, "blocks of 4096");
    sameBits(cut(1153), whole, "blocks of 1153");
    sameBits(cut(1), whole, "blocks of 1");
    std::remove(path.c_str());
}

// The moves a game makes on a playing voice, at pitch 1 and on whole frames, land a stream where they land the whole clip.
static void testAStreamedVoiceIsMovedToTheFrameAskedFor() {
    for (const ProbeCase& c : streamCases()) {
        const std::string path = streamFile(c);
        const AudioClip whole = wholeOf(c);
        const uint32_t rate = whole.sampleRate;
        const double n = static_cast<double>(whole.frames());
        // Seconds that are exactly a whole number of frames, about `sixteenths` of the way in.
        const auto at = [&](int sixteenths) {
            double frame = std::floor(n * sixteenths / 16.0);
            while (frame / rate * rate != frame) frame -= 1.0;
            return frame / rate;
        };
        for (const uint32_t chunk : {0u, 61u}) {
            AudioPlayParams params;
            params.loop = true;
            const VoiceScript script = [&](AudioEngine& engine, AudioEngine::VoiceId voice, std::vector<float>& out) {
                CHECK(engine.SeekVoice(voice, at(8)));
                pump(engine, out, 700);
                CHECK(engine.SeekVoice(voice, at(2)));
                pump(engine, out, 500);
                CHECK(engine.SeekVoice(voice, at(12)));
                pump(engine, out, 300);
                engine.SetVoiceLoopPoints(voice, at(1), at(5));   // behind the cursor: it wraps into them
                pump(engine, out, 900);
                engine.SetVoiceLoop(voice, false);
                pump(engine, out, 400);
                engine.SetVoiceLoop(voice, true);
                pump(engine, out, static_cast<size_t>(n));
                engine.SetVoiceLoopPoints(voice, 0.0, 0.0);       // the whole clip again
                pump(engine, out, static_cast<size_t>(n / 2));
                CHECK(engine.SeekVoice(voice, at(17)));            // past the end of a loop
                pump(engine, out, 800);
                engine.PauseVoice(voice);
                pump(engine, out, 600);
                engine.ResumeVoice(voice);
                pump(engine, out, 600);
                engine.FadeVoice(voice, 0.25f, 0.05f);
                pump(engine, out, 2000);
                engine.SetVoiceParameters(voice, 0.0f, 1.0f, 0.0f);   // silent: the stream goes on under it
                pump(engine, out, static_cast<size_t>(n) + 333);
                engine.SetVoiceParameters(voice, 0.8f, 1.0f, -0.5f);
                pump(engine, out, 900);
                engine.SetVoiceMode(voice, false, AudioGroups::Music, 10);
                pump(engine, out, static_cast<size_t>(n) + 100);
                CHECK_MSG(!engine.IsVoicePlaying(voice),
                          c.what + ": the " + (engine.HasClip(path) ? "whole" : "streamed") + " voice is still playing");
            };
            AudioStats stats;
            const auto a = heard(path, true, params, rate, chunk, script, nullptr, &stats);
            const auto b = heard(path, false, params, rate, chunk, script);
            sameBits(a, b, c.what + " moved, chunk " + std::to_string(chunk));
            CHECK_EQ(stats.streamUnderruns, uint64_t{0});
        }
        std::remove(path.c_str());
    }
}

// AudioSystem turns a source's loop flag with SetVoiceMode, every frame. A stream's ring is decoded in play order, loop unrolled, so it has to be
// thrown away when the flag changes: into the loop, and out of it, the streamed voice sounds as the whole clip does.
static void testAStreamedVoiceFollowsTheLoopFlagItsSourceSets() {
    for (const ProbeCase& c : streamCases()) {
        const std::string path = streamFile(c);
        const AudioClip whole = wholeOf(c);
        const uint32_t rate = whole.sampleRate;
        const size_t n = static_cast<size_t>(whole.frames());
        const auto at = [&](int sixteenths) {
            double frame = std::floor(static_cast<double>(n) * sixteenths / 16.0);
            while (frame / rate * rate != frame) frame -= 1.0;
            return frame / rate;
        };
        for (const uint32_t chunk : {0u, 61u}) {
            const VoiceScript script = [&](AudioEngine& engine, AudioEngine::VoiceId voice, std::vector<float>& out) {
                engine.SetVoiceLoopPoints(voice, at(2), at(6));
                pump(engine, out, n / 16);
                engine.SetVoiceMode(voice, true, AudioGroups::Sfx, 192);    // into the loop, ahead of its end
                pump(engine, out, n);
                engine.SetVoiceMode(voice, false, AudioGroups::Sfx, 192);   // and out of it: past the end of the loop to the end of the clip
                pump(engine, out, n + 100);
                CHECK(!engine.IsVoicePlaying(voice));
            };
            const auto a = heard(path, true, AudioPlayParams{}, rate, chunk, script);
            const auto b = heard(path, false, AudioPlayParams{}, rate, chunk, script);
            sameBits(a, b, c.what + " loop flag set by its source, chunk " + std::to_string(chunk));
        }
        std::remove(path.c_str());
    }
}

static void testAStreamedVoiceReportsItsPlaceAndLength() {
    const ProbeCase c{".ogg", bytesOf(AudioStreamFixtures::kPagesOgg, sizeof(AudioStreamFixtures::kPagesOgg)), "kPagesOgg"};
    const std::string path = streamFile(c);
    const auto places = [&](bool stream) {
        std::vector<double> out;
        AudioEngine engine(streamEngine(22050, 500));
        AudioPlayParams params;
        params.stream = stream;
        params.loop = true;
        const auto voice = engine.Play(path, params, nullptr);
        out.push_back(engine.VoiceDurationSeconds(voice));
        for (int i = 0; i < 20; ++i) {
            engine.PumpHeadless(3001);
            out.push_back(engine.VoicePositionSeconds(voice));
        }
        return out;
    };
    const auto streamed = places(true);
    CHECK(streamed == places(false));
    CHECK_EQ(streamed.front(), 33075.0 / 22050.0);
    std::remove(path.c_str());
}

// At a pitch that is not 1 the frame after a loop's last is its first, which is what a loop should interpolate toward. The whole clip
// interpolates toward the frame past the loop end (its last, when the loop is the whole of it). Pinned.
static void testTheLoopSeamOfAStreamInterpolatesTowardTheLoopStart() {
    const ProbeCase c{".flac", bytesOf(AudioStreamFixtures::kMultiFrameFlac, sizeof(AudioStreamFixtures::kMultiFrameFlac)), "kMultiFrameFlac"};
    const std::string path = streamFile(c);
    AudioPlayParams params;
    params.loop = true;
    const VoiceScript script = [](AudioEngine& engine, AudioEngine::VoiceId voice, std::vector<float>& out) {
        engine.SetVoiceLoopPoints(voice, 100.0 / 8000.0, 200.0 / 8000.0);
        pump(engine, out, 700);
    };
    // Twice the clip's rate: every second output frame lies halfway between two of the clip's.
    const auto streamed = heard(path, true, params, 16000, 61, script);
    const auto whole = heard(path, false, params, 16000, 61, script);
    // Output frame 2 * f is the clip's frame f, on the first pass.
    for (const size_t channel : {0u, 1u}) {
        const auto at = [channel](const std::vector<float>& out, size_t frame) { return out[frame * 2 + channel]; };
        CHECK(std::fabs(at(streamed, 399) - (at(whole, 398) + at(whole, 200)) * 0.5f) <= 1e-6f);   // 199.5: between 199 and 100
        CHECK_EQ(at(streamed, 398), at(whole, 398));
        CHECK_EQ(at(streamed, 400), at(whole, 400));
    }
    bool differ = false;
    size_t differing = 0;
    for (size_t i = 0; i < streamed.size(); ++i) {
        if (streamed[i] != whole[i]) {
            differ = true;
            ++differing;
            const size_t frame = i / 2;
            CHECK_MSG(frame >= 399 && (frame - 399) % 200 == 0, "only the seam differs, not frame " + std::to_string(frame));
        }
    }
    CHECK_MSG(differ && differing <= 6, std::to_string(differing));
    std::remove(path.c_str());
}

// A stream voice is muffled as its clip would be (HK18): the filter runs on the sample, wherever the sample came from.
static void testAMuffledStreamSoundsAsItsMuffledClip() {
    const ProbeCase c{".flac", bytesOf(AudioStreamFixtures::kMultiFrameFlac, sizeof(AudioStreamFixtures::kMultiFrameFlac)), "kMultiFrameFlac"};
    const AudioClip clip = wholeOf(c);
    std::string error;
    auto reader = AudioStreamReader::Open(c.bytes, ".flac", error);
    CHECK_MSG(reader != nullptr, error);
    if (!reader) return;
    auto stream = std::make_shared<AudioStreamSource>(std::move(reader), clip.frames(), 0, 0, "muffled", AudioStreamConfig{});

    AudioMixer mixer(8000, 2);
    AudioMixer reference(8000, 2);
    mixer.SetInlineStreamFill(true);
    AudioPlayParams params;
    params.loop = true;
    params.lowPassHz = 800.0f;
    const auto voice = mixer.AddStream(stream, params);
    const auto whole = reference.Add(clip, params);
    CHECK(voice != AudioMixer::kInvalidVoice);
    std::vector<float> block(2 * 64), expected(2 * 64);
    for (int i = 0; i < 12; ++i) {
        if (i == 5) {
            mixer.SetVoiceLowPass(voice, 250.0f);
            reference.SetVoiceLowPass(whole, 250.0f);
        }
        mixer.Mix(block.data(), 64);
        reference.Mix(expected.data(), 64);
        sameBits(block, expected, "block " + std::to_string(i));
    }
    // And it is muffled: the same stream without the cutoff is another sound.
    auto again = AudioStreamReader::Open(c.bytes, ".flac", error);
    CHECK_MSG(again != nullptr, error);
    if (!again) return;
    AudioMixer dry(8000, 2);
    dry.SetInlineStreamFill(true);
    params.lowPassHz = 0.0f;
    dry.AddStream(std::make_shared<AudioStreamSource>(std::move(again), clip.frames(), 0, 0, "dry", AudioStreamConfig{}), params);
    AudioMixer muffledAgain(8000, 2);
    params.lowPassHz = 800.0f;
    muffledAgain.Add(clip, params);
    dry.Mix(block.data(), 64);
    muffledAgain.Mix(expected.data(), 64);
    CHECK_MSG(!(block == expected), "muffled and dry differ");
}

// The mixer alone, with nobody filling but the test: what a device engine whose decoder is late does.
static void testALateStreamIsSilentHoldsItsPlaceAndIsCounted() {
    const ProbeCase c{".flac", bytesOf(AudioStreamFixtures::kMultiFrameFlac, sizeof(AudioStreamFixtures::kMultiFrameFlac)), "kMultiFrameFlac"};
    const AudioClip clip = wholeOf(c);
    std::string error;
    AudioStreamConfig config;
    config.chunkFrames = 100;
    config.ringSeconds = 0.0;
    config.primeChunks = 2;
    auto reader = AudioStreamReader::Open(c.bytes, ".flac", error);
    CHECK_MSG(reader != nullptr, error);
    if (!reader) return;
    auto stream = std::make_shared<AudioStreamSource>(std::move(reader), clip.frames(), 0, 0, "late", config);

    AudioMixer mixer(8000, 2);
    AudioMixer reference(8000, 2);
    AudioPlayParams params;
    params.fadeInSeconds = 0.1f;   // the fade waits too
    const auto voice = mixer.AddStream(stream, params);
    reference.Add(clip, params);
    CHECK(voice != AudioMixer::kInvalidVoice);
    CHECK_EQ(stream->ChunksHeld(), 2u);   // prepared before it is heard

    std::vector<float> block(2 * 50), expected(2 * 50);
    const auto mixBoth = [&](const std::string& what) {
        mixer.Mix(block.data(), 50);
        reference.Mix(expected.data(), 50);
        sameBits(block, expected, what);
    };
    const auto mixSilence = [&](const std::string& what) {
        mixer.Mix(block.data(), 50);
        CHECK_MSG(loudest(block) == 0.0f, what + ": silence");
    };
    for (int i = 0; i < 4; ++i) mixBoth("primed " + std::to_string(i));
    CHECK_EQ(mixer.Stats().streamUnderruns, uint64_t{0});
    mixSilence("nothing decoded");
    mixSilence("still nothing");
    CHECK_EQ(mixer.Stats().streamUnderruns, uint64_t{2});
    CHECK_EQ(mixer.PositionSecondsOf(voice), 200.0 / 8000.0);
    CHECK(stream->Fill(1) == 1u);
    mixBoth("after the refill, where it stopped");
    mixBoth("and on");
    CHECK_EQ(mixer.Stats().streamUnderruns, uint64_t{2});

    // A move waits for its refill, and that wait is not an underrun.
    CHECK(mixer.SeekSeconds(voice, 3000.0 / 8000.0));
    reference.SeekSeconds(voice, 3000.0 / 8000.0);
    mixSilence("after a seek, before the refill");
    CHECK_EQ(mixer.Stats().streamUnderruns, uint64_t{2});
    CHECK(stream->Fill(3) >= 1u);
    mixBoth("after a seek");
    CHECK_EQ(mixer.Stats().streamUnderruns, uint64_t{2});

    // The frame after a half frame is needed: without it the voice waits rather than make something up.
    mixer.SetParameters(voice, 1.0f, 0.5f, 0.0f);
    for (int i = 0; i < 40; ++i) mixer.Mix(block.data(), 50);
    CHECK(mixer.Stats().streamUnderruns > 2u);
}

static void testTheEngineSaysWhatStreamsAndWhatDoesNot() {
    const ProbeCase ogg{".ogg", bytesOf(AudioStreamFixtures::kPagesOgg, sizeof(AudioStreamFixtures::kPagesOgg)), "kPagesOgg"};
    const std::string path = streamFile(ogg);
    const std::string wav = "test_audio_voice_tmp.wav";
    writeWav(wav, 8000, false);
    {
        AudioEngine engine(streamEngine(48000));
        AudioPlayParams params;
        params.stream = true;
        // A WAV is its samples already: it is held, as ever.
        CHECK(engine.Play(wav, params, nullptr) != AudioEngine::kInvalidVoice);
        CHECK(engine.HasClip(wav));
        AudioPlayStatus status = AudioPlayStatus::Started;
        CHECK_EQ(engine.Play("test_audio_voice_missing.ogg", params, &status), AudioEngine::kInvalidVoice);
        CHECK(status == AudioPlayStatus::ClipUnavailable);

        // A stream voice is stopped by its path like any other, and the engine holds no clip of it.
        const auto voice = engine.Play(path, params, nullptr);
        CHECK(voice != AudioEngine::kInvalidVoice);
        CHECK(engine.PathOf(voice) == path);
        CHECK(!engine.HasClip(path));
        CHECK_EQ(engine.GetStats().clipCount, uint32_t{1});
        engine.PumpHeadless(1000);
        CHECK_EQ(engine.StopVoicesUsing(path).size(), size_t{1});
        CHECK(!engine.IsVoicePlaying(voice));
        CHECK(!engine.UnloadClip(path));   // there was none
    }
    {
        // A name declared streamed streams without being asked each time, and nothing decodes it ahead whole.
        AudioClipInfo::Declare(path, true);
        AudioEngine engine(streamEngine(48000));
        CHECK(engine.Play(path, false, 1.0f, 1.0f) != AudioEngine::kInvalidVoice);
        CHECK(!engine.HasClip(path));
        CHECK(!AssetPrefetch::Get().RequestClip(path));
        AudioClipInfo::Declare(path, false);
        CHECK(engine.Play(path, false, 1.0f, 1.0f) != AudioEngine::kInvalidVoice);
        CHECK(engine.HasClip(path));
        // And a clip already held is played from memory: there is nothing to save.
        AudioPlayParams params;
        params.stream = true;
        CHECK(engine.Play(path, params, nullptr) != AudioEngine::kInvalidVoice);
        CHECK_EQ(engine.GetStats().clipCount, uint32_t{1});
    }
    std::remove(path.c_str());
    std::remove(wav.c_str());
}

// ---- the worker thread (card HK19 step 5) ----

static AudioEngineOptions workerEngine(uint32_t rate, uint32_t chunk) {
    AudioEngineOptions options = streamEngine(rate, chunk);
    options.streamWorker = true;
    return options;
}

static ProbeCase streamCase(const std::string& what) {
    for (ProbeCase& c : streamCases()) {
        if (c.what == what) return std::move(c);
    }
    CHECK_MSG(false, "no fixture called " + what);
    return {".ogg", {}, what};
}

// The worker decodes, the test waits for it between blocks, and what is heard is the whole clip: through a loop, a seek and a loop change.
static void testAStreamTheWorkerFillsIsTheWholeClipToo() {
    for (const ProbeCase& c : streamCases()) {
        const std::string path = streamFile(c);
        const AudioClip whole = wholeOf(c);
        const uint32_t rate = whole.sampleRate;
        const auto run = [&](bool stream) {
            AudioEngine engine(stream ? workerEngine(rate, 200) : streamEngine(rate));
            AudioPlayParams params;
            params.stream = stream;
            params.loop = true;
            const auto voice = engine.Play(path, params, nullptr);
            std::vector<float> out;
            for (int i = 0; i < 60; ++i) {
                if (i == 20) {
                    double frame = std::floor(static_cast<double>(whole.frames()) / 3.0);
                    while (frame / rate * rate != frame) frame -= 1.0;
                    CHECK(engine.SeekVoice(voice, frame / rate));
                }
                if (i == 40) engine.SetVoiceLoop(voice, false);
                engine.DrainStreamWorkerForTest();
                pump(engine, out, 300);   // less than two chunks and a half: always there after a drain
            }
            CHECK_EQ(engine.GetStats().streamUnderruns, uint64_t{0});
            return out;
        };
        sameBits(run(true), run(false), c.what + " with the worker");
        std::remove(path.c_str());
    }
}

static void testAPausedWorkerLeavesSilenceAndTheVoiceWaits() {
    const ProbeCase c = streamCase("kMultiFrameFlac");
    const std::string path = streamFile(c);
    AudioEngine reference(streamEngine(8000));
    AudioPlayParams params;
    reference.Play(path, params, nullptr);
    std::vector<float> wanted;
    pump(reference, wanted, 2000);

    AudioEngine engine(workerEngine(8000, 200));
    engine.PauseStreamWorkerForTest();
    params.stream = true;
    const auto voice = engine.Play(path, params, nullptr);
    std::vector<float> out;
    pump(engine, out, 400);   // the two chunks made ready at the play
    CHECK_EQ(engine.GetStats().streamUnderruns, uint64_t{0});
    std::vector<float> silent;
    pump(engine, silent, 100);
    pump(engine, silent, 100);
    CHECK(loudest(silent) == 0.0f);
    CHECK_EQ(engine.GetStats().streamUnderruns, uint64_t{2});
    CHECK_EQ(engine.VoicePositionSeconds(voice), 400.0 / 8000.0);
    engine.ResumeStreamWorkerForTest();
    while (out.size() < wanted.size()) {
        engine.DrainStreamWorkerForTest();
        pump(engine, out, 200);
    }
    sameBits(out, wanted, "after the worker came back");
    CHECK_EQ(engine.GetStats().streamUnderruns, uint64_t{2});
    std::remove(path.c_str());
}

// Voices come and go while the worker decodes them, and the engine ends with some still playing. What this is for is the thread sanitizer and
// the address sanitizer (tools/check.sh tsan, asan); here it has to finish.
static void testStreamsComeAndGoUnderTheWorker() {
    std::vector<std::string> paths;
    for (const ProbeCase& c : streamCases()) {
        const std::string path = "test_audio_churn_" + std::to_string(paths.size()) + c.extension;
        writeBinary(path, c.bytes);
        paths.push_back(path);
    }
    uint32_t played = 0;
    {
        AudioEngine engine(workerEngine(48000, 64));
        std::vector<AudioEngine::VoiceId> voices;
        AudioPlayParams params;
        params.stream = true;
        std::vector<float> out(2 * 512);
        for (int round = 0; round < 120; ++round) {
            params.loop = (round % 3) != 0;
            const auto voice = engine.Play(paths[static_cast<size_t>(round) % paths.size()], params, nullptr);
            if (voice != AudioEngine::kInvalidVoice) {
                voices.push_back(voice);
                ++played;
            }
            engine.PumpHeadless(1 + (static_cast<size_t>(round) * 97) % 511, out.data());
            if (!voices.empty()) {
                const auto pick = voices[static_cast<size_t>(round * 7) % voices.size()];
                if (round % 5 == 0) engine.SeekVoice(pick, 0.001 * (round % 50));
                if (round % 7 == 0) engine.SetVoiceLoop(pick, (round % 14) == 0);
                if (round % 11 == 0) engine.Stop(pick);
            }
            if (round % 13 == 0) engine.ReapFinishedVoices();
            if (round % 29 == 0) engine.DrainStreamWorkerForTest();
        }
        CHECK(engine.GetStats().voices > 0);   // the engine is destroyed with these playing
    }
    CHECK_EQ(played, uint32_t{120});
    for (const std::string& path : paths) std::remove(path.c_str());
}

// The mixer reads the ring while the producer is in the middle of a chunk, and moves the voice there. Either call would deadlock here if the
// consumer's side took the producer's lock, so that it returns is the check: there is no clock in it.
static void testTheAudioSideNeverWaitsForTheProducer() {
    const ProbeCase c = streamCase("kMultiFrameFlac");
    std::string error;
    auto reader = AudioStreamReader::Open(c.bytes, ".flac", error);
    CHECK_MSG(reader != nullptr, error);
    if (!reader) return;
    AudioStreamConfig config;
    config.chunkFrames = 100;
    config.ringSeconds = 0.0;
    auto stream = std::make_shared<AudioStreamSource>(std::move(reader), 6000, 0, 0, "probe", config);
    AudioMixer mixer(8000, 2);
    AudioPlayParams params;
    const auto voice = mixer.AddStream(stream, params);
    std::vector<float> block(2 * 250);
    int inside = 0;
    stream->SetProduceProbeForTest([&] {
        ++inside;
        mixer.Mix(block.data(), 250);
        mixer.SeekSeconds(voice, 0.25);
        mixer.SetLoop(voice, inside % 2 == 0);
        mixer.Mix(block.data(), 50);
    });
    mixer.Mix(block.data(), 100);
    CHECK_EQ(stream->Fill(1), 1u);
    CHECK_EQ(inside, 1);
    stream->SetProduceProbeForTest({});
    // What was being made when the voice moved is not heard; what is made after is.
    stream->Fill(3);
    mixer.Mix(block.data(), 50);
    CHECK(loudest(block) > 0.0f);
}

static void testAFileChangedUnderAStreamIsReadAgain() {
    const ProbeCase first = streamCase("kPagesOgg");
    const ProbeCase second = streamCase("kLoopOgg");
    const std::string path = "test_audio_edit_tmp.ogg";
    const AudioClip newer = wholeOf(second);
    const auto heardOnce = [&](AudioEngine& engine) {
        AudioPlayParams params;
        params.stream = true;
        engine.Play(path, params, nullptr);
        std::vector<float> out;
        CHECK_MSG(!engine.HasClip(path), "still a stream");
        pump(engine, out, static_cast<size_t>(newer.frames()) + 100);
        engine.ReapFinishedVoices();
        return out;
    };
    writeBinary(path, second.bytes);
    AudioEngine fresh(streamEngine(newer.sampleRate));
    const std::vector<float> wanted = heardOnce(fresh);
    CHECK(loudest(wanted) > 0.0f);

    for (const bool reload : {true, false}) {
        writeBinary(path, first.bytes);
        AudioEngine engine(streamEngine(newer.sampleRate));
        entt::registry registry;
        const auto entity = registry.create();
        auto& source = registry.emplace<AudioSourceComponent>(entity);
        source.soundFile = path;
        AudioPlayParams params;
        params.stream = true;
        params.loop = true;
        source.voice = engine.Play(path, params, nullptr);
        const AudioEngine::VoiceId old = source.voice;
        engine.PumpHeadless(500);

        writeBinary(path, second.bytes);
        if (reload) {
            CHECK_EQ(AudioSystem::ReloadClip(registry, engine, path), size_t{1});
            CHECK(!engine.IsVoicePlaying(old));
        } else {
            engine.Stop(old);   // the length it measured before is of another file: it is measured again
        }
        sameBits(heardOnce(engine), wanted, reload ? "after a reload" : "after an edit nobody announced");
    }
    std::remove(path.c_str());
}

// A FLAC states its length in its header, and a stream takes its word: walking the file to check would cost what decoding it whole does. A file
// that is shorter than it says plays what it has and ends.
static void testACutFlacStreamsAndEndsWhereItStops() {
    const ProbeCase c = streamCase("kMultiFrameFlac");
    ProbeCase cut = c;
    cut.bytes.resize(cut.bytes.size() * 6 / 10);
    const std::string path = "test_audio_cut_tmp.flac";
    writeBinary(path, cut.bytes);
    AudioEngine engine(streamEngine(8000));
    AudioPlayParams params;
    params.stream = true;
    params.loop = true;
    const auto voice = engine.Play(path, params, nullptr);
    CHECK(voice != AudioEngine::kInvalidVoice);
    CHECK(!engine.HasClip(path));
    CHECK_EQ(engine.VoiceDurationSeconds(voice), 6000.0 / 8000.0);
    std::vector<float> out;
    pump(engine, out, 7000);
    CHECK(loudest(out) > 0.0f);
    CHECK(!engine.IsVoicePlaying(voice));
    std::vector<AudioEvent> events;
    engine.PollEvents(events);
    CHECK(events.size() == 1u && events.front().kind == AudioEventKind::Finished);
    CHECK_EQ(engine.GetStats().streamUnderruns, uint64_t{0});
    std::remove(path.c_str());
}

static void runStreamTests() {
    testStatsCountTheClipsHeld();
    testTheEndOfRunLineSaysTheClipBytesAboveAMegabyte();
    testTheProbeSaysWhatTheWholeDecodeSays();
    testTheProbeOfADamagedFileAgreesWithTheDecodeOrDeclines();
    testAnOggTheProbeCannotProveIsNotAnswered();
    testAFlacTheProbeCannotProveIsNotAnswered();
    testAStreamReaderGivesTheWholeDecodesSamples();
    testAStreamReaderSeeksToTheFrameAskedFor();
    testARingGivesThePlayOrderOfAOneShotAndOfALoop();
    testARingHoldsNoMoreThanItsPlacesAndStartsAgainWhenToldTo();
    testAShortLoopOfAStreamIsDecodedOnce();
    testAStreamThatRunsOutBeforeItsLengthEndsThere();
    testAStreamedVoiceIsTheWholeClipSampleForSample();
    testAStreamedVoiceDoesNotCareHowTheBlocksAreCut();
    testAStreamedVoiceIsMovedToTheFrameAskedFor();
    testAStreamedVoiceFollowsTheLoopFlagItsSourceSets();
    testAStreamedVoiceReportsItsPlaceAndLength();
    testTheLoopSeamOfAStreamInterpolatesTowardTheLoopStart();
    testAMuffledStreamSoundsAsItsMuffledClip();
    testALateStreamIsSilentHoldsItsPlaceAndIsCounted();
    testTheEngineSaysWhatStreamsAndWhatDoesNot();
    testAStreamTheWorkerFillsIsTheWholeClipToo();
    testAPausedWorkerLeavesSilenceAndTheVoiceWaits();
    testStreamsComeAndGoUnderTheWorker();
    testTheAudioSideNeverWaitsForTheProducer();
    testAFileChangedUnderAStreamIsReadAgain();
    testACutFlacStreamsAndEndsWhereItStops();
}

static void runDiagnosticsTests() {
    testTheDiagnosticsSayWhatAHeadlessEngineIsDoing();
    testTheDiagnosticsSayWhatTheLimiterAndADuckDo();
    testDiagnosticsAskedForDuringAMixAreTheLastOnesAndSaySo();
    testThePeakVoiceCountIsReadWithoutWaitingForTheMix();
    testDiagnosticsOfAnEngineWithNoDeviceSayOnlyWhy();
    testTheReadoutIsTheseStrings();
    testAudioIsWorthReportingOnceAVoiceHasPlayed();
}

// Raised from 682 to 727 with S11's review pass, so that the floor is again the count this executable prints from the build folder on a machine with
// no sound card (730 from the repository root, which is where three checks that read the working directory find their files): the folder tool's
// self-test, which reads what the tool printed back from a file, and the damaged Ogg comment headers (eight cases, three checks each).
// 797 with S34's diagnostics group (70), counted the same way.
//
// The third manual mode (S34): the real device for a moment, and what the engine says about it. Not a ctest case - a box with no sound has nothing to
// open (it says so and exits 77). A scratch ALSA configuration (`pcm.!default { type null }`, ALSA_CONFIG_PATH) opens a device that goes nowhere.
static int runDeviceProbe() {
    AudioEngine engine;
    if (!engine.IsAvailable()) {
        std::printf("no device here: %s\n", engine.GetStatus().c_str());
        return 77;
    }
    AudioClip tone = toneClip(48000);
    engine.AddClip("generated:probe", std::move(tone));
    engine.Play("generated:probe", true, 0.25f, 1.0f);
    // Asked every few milliseconds, and the last answer that was not stale is printed: a device that does not pace (the null one) holds the
    // mixer's lock nearly all the time.
    AudioDiagnostics said = engine.Diagnostics();
    for (int i = 0; i < 100; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        const AudioDiagnostics now = engine.Diagnostics();
        if (!now.stale) said = now;
    }
    std::printf("%s", FormatAudioBlock(said).c_str());
    return 0;
}

// Written by hand rather than with TEST_MAIN so the executable takes an argument:
// `--mp3-dir <folder>` is the manual mode above, and with no argument (how ctest
// runs it) nothing extra happens. `--play <file> <seconds> [pan] [loop]` is the second manual mode (S10 step 5): one
// file on the real device, for a loopback capture.
int main(int argc, char** argv) {
    if (argc >= 2) {
        if (argc == 3 && std::strcmp(argv[1], "--mp3-dir") == 0) return runMp3Directory(argv[2]);
        if (argc >= 4 && argc <= 6 && std::strcmp(argv[1], "--play") == 0) {
            // The optional words may come in either order after the seconds: a number is the pan, "loop" is the loop.
            const char* pan = nullptr;
            bool loop = false;
            for (int i = 4; i < argc; ++i) {
                if (std::strcmp(argv[i], "loop") == 0) loop = true;
                else pan = argv[i];
            }
            return runPlay(argv[2], argv[3], pan, loop);
        }
        if (argc == 2 && std::strcmp(argv[1], "--alsa-probe") == 0) return runDeviceProbe();
        std::printf("usage: test_audio                  run the suite\n"
                    "       test_audio --mp3-dir <dir>  decode every .mp3 in <dir> and report\n"
                    "       test_audio --play <file> <seconds> [pan] [loop]  play one file on the real device (the Windows A/B)\n"
                    "       test_audio --alsa-probe     open the real device, play a tone for 200 ms and print the [Audio] block\n");
        return 2;
    }
    runTests();
    const int before = ::test::g_checks;
    runMp3Tests();
    const int afterMp3 = ::test::g_checks;
    std::printf("  %d checks before the MP3 group, %d in it\n", before, afterMp3 - before);
    runFormatTests();
    std::printf("  %d checks in the formats group\n", ::test::g_checks - afterMp3);
    const int afterFormats = ::test::g_checks;
    runDiagnosticsTests();
    runStreamTests();
    std::printf("  %d checks in the diagnostics group\n", ::test::g_checks - afterFormats);
    return ::test::summary("test_audio", 2713);
}

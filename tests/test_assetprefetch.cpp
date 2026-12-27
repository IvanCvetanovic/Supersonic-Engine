// Tests for the decode cache that lets a level's pictures, models and clips be read on workers before the level is asked for (card X4, step 3).
//
// What is pinned: a decode is made once per key and taken once; a take waits for a worker that has the asset (never decodes it again, so a glTF's embedded images are never
// extracted by two threads); a failed decode is never installed; a cache that is off does nothing at all; a stale decode (the file changed) is never taken; entries are released
// when they have been wanted for two loads; and the consumers the cache serves (AudioEngine::LoadClip here, the texture and mesh registries in test_device) log what they logged
// before. Everything runs on the CPU with fake decoders (a sleeper, a counter, a failure) and, once each, with the real ones on small files.

#include "TestHarness.hpp"
#include "core/AssetIO.hpp"
#include "core/AssetPrefetch.hpp"
#include "core/AssetWatcher.hpp"
#include "core/AudioEngine.hpp"
#include "core/EnvironmentBake.hpp"
#include "core/JobSystem.hpp"
#include "core/Log.hpp"
#include "core/SceneManager.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;

namespace {

// A door a fake decoder waits at until a test opens it, with a bound so that a test that forgets to open it fails and does not hang.
class Gate {
public:
    void open() {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_open = true;
        }
        m_changed.notify_all();
    }
    bool waitOpen() {
        std::unique_lock<std::mutex> lock(m_mutex);
        return m_changed.wait_for(lock, std::chrono::seconds(20), [this] { return m_open; });
    }
    void markEntered() {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_entered = true;
        }
        m_changed.notify_all();
    }
    bool waitFor(std::chrono::milliseconds time) {
        std::unique_lock<std::mutex> lock(m_mutex);
        return m_changed.wait_for(lock, time, [this] { return m_open; });
    }
    bool waitEntered() {
        std::unique_lock<std::mutex> lock(m_mutex);
        return m_changed.wait_for(lock, std::chrono::seconds(20), [this] { return m_entered; });
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_changed;
    bool m_open{false};
    bool m_entered{false};
};

// What the fake decoders were asked, by path.
struct Calls {
    std::mutex mutex;
    std::map<std::string, int> byPath;
    std::atomic<int> total{0};

    void note(const std::string& path) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            ++byPath[path];
        }
        total.fetch_add(1);
    }
    int of(const std::string& path) {
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = byPath.find(path);
        return it == byPath.end() ? 0 : it->second;
    }
};

// Pixels that are a function of the path alone, so a test can tell whose decode it was handed.
uint8_t seedOf(const std::string& path) {
    uint32_t hash = 2166136261u;
    for (const char c : path) hash = (hash ^ static_cast<uint8_t>(c)) * 16777619u;
    return static_cast<uint8_t>(hash & 0xFFu);
}

bool fakeImage(const std::string& path, DecodedImage& out) {
    out.width = 3;
    out.height = 2;
    out.channels = 4;
    out.rgba.assign(3u * 2u * 4u, seedOf(path));
    return true;
}

void freshPrefetch() {
    AssetPrefetch::Get().ResetForTest();
    AssetPrefetch::Get().SetEnabled(true);
}

// A PrefetchDecoders whose image decoder counts, and may wait at a gate or fail.
PrefetchDecoders countingImages(Calls& calls, Gate* gate = nullptr, bool succeed = true) {
    PrefetchDecoders decoders;
    decoders.image = [&calls, gate, succeed](const std::string& path, DecodedImage& out) {
        calls.note(path);
        if (gate) {
            gate->markEntered();
            gate->waitOpen();
        }
        if (!succeed) {
            out.error = "refused on purpose";
            return false;
        }
        return fakeImage(path, out);
    };
    return decoders;
}

void put16(std::ofstream& f, uint16_t v) { f.put(static_cast<char>(v & 0xFF)); f.put(static_cast<char>(v >> 8)); }
void put32(std::ofstream& f, uint32_t v) { put16(f, static_cast<uint16_t>(v & 0xFFFF)); put16(f, static_cast<uint16_t>(v >> 16)); }

fs::path scratch() {
    const fs::path root = fs::temp_directory_path() / "supersonic_prefetch_test";
    std::error_code ignored;
    fs::remove_all(root, ignored);
    fs::create_directories(root);
    return root;
}

// A mono 16-bit WAV of `frames` frames at 22050 Hz.
void writeWav(const fs::path& path, uint32_t frames) {
    std::ofstream f(path, std::ios::binary);
    f.write("RIFF", 4);
    put32(f, 36 + frames * 2);
    f.write("WAVE", 4);
    f.write("fmt ", 4);
    put32(f, 16);
    put16(f, 1);
    put16(f, 1);
    put32(f, 22050);
    put32(f, 22050 * 2);
    put16(f, 2);
    put16(f, 16);
    f.write("data", 4);
    put32(f, frames * 2);
    for (uint32_t i = 0; i < frames; ++i) put16(f, static_cast<uint16_t>(i * 7));
}

// A 2 x 2, 24-bit BMP whose four pixels are known: stb_image reads BMP, and the file is 70 bytes.
void writeBmp(const fs::path& path) {
    std::ofstream f(path, std::ios::binary);
    f.write("BM", 2);
    put32(f, 70);
    put32(f, 0);
    put32(f, 54);
    put32(f, 40);
    put32(f, 2);
    put32(f, 2);
    put16(f, 1);
    put16(f, 24);
    put32(f, 0);
    put32(f, 16);
    put32(f, 2835);
    put32(f, 2835);
    put32(f, 0);
    put32(f, 0);
    // Bottom row first, BGR, each row padded to four bytes: (red, green), then (blue, white).
    const uint8_t rows[2][8] = {{0, 0, 255, 0, 255, 0, 0, 0}, {255, 0, 0, 255, 255, 255, 0, 0}};
    for (const auto& row : rows) f.write(reinterpret_cast<const char*>(row), 8);
}

// A 4 x 2, 24-bit BMP, wider than it is tall: the bottom row (stored first) is red, the top row is green. 78 bytes.
void writeWideBmp(const fs::path& path) {
    std::ofstream f(path, std::ios::binary);
    f.write("BM", 2);
    put32(f, 78);
    put32(f, 0);
    put32(f, 54);
    put32(f, 40);
    put32(f, 4);
    put32(f, 2);
    put16(f, 1);
    put16(f, 24);
    put32(f, 0);
    put32(f, 24);
    put32(f, 2835);
    put32(f, 2835);
    put32(f, 0);
    put32(f, 0);
    const uint8_t red[3] = {0, 0, 255};
    const uint8_t green[3] = {0, 255, 0};
    for (int i = 0; i < 4; ++i) f.write(reinterpret_cast<const char*>(red), 3);
    for (int i = 0; i < 4; ++i) f.write(reinterpret_cast<const char*>(green), 3);
}

void writeBytes(const fs::path& path, const std::string& bytes) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// An image decoder that reads the file: a 3 x 2 picture of the file's first byte, so that a test can tell which BYTES a decode was made from.
PrefetchDecoders fileImages(Calls& calls, Gate* gate = nullptr) {
    PrefetchDecoders decoders;
    decoders.image = [&calls, gate](const std::string& path, DecodedImage& out) {
        calls.note(path);
        std::ifstream f(path, std::ios::binary);
        const int first = f.get();
        if (gate) {
            gate->markEntered();
            gate->waitOpen();
        }
        if (first < 0) return false;
        out.width = 3;
        out.height = 2;
        out.channels = 4;
        out.rgba.assign(3u * 2u * 4u, static_cast<uint8_t>(first));
        return true;
    };
    return decoders;
}

int linesContaining(const std::string& needle) {
    int count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.message.find(needle) != std::string::npos) ++count;
    }
    return count;
}

} // namespace

static void testTheKeysAreTheKeysTheRegistriesUse() {
    CHECK(AssetPrefetch::TextureKey("a/b.png", true) == std::string("srgb:a/b.png"));
    CHECK(AssetPrefetch::TextureKey("a/b.png", false) == std::string("data:a/b.png"));
    CHECK(AssetPrefetch::MeshKey("m/x.glb") == std::string("file:m/x.glb"));
    CHECK(AssetPrefetch::ClipKey("s/a.wav") == std::string("s/a.wav"));
    CHECK(AssetPrefetch::IsGltfPath("m/x.glb") && AssetPrefetch::IsGltfPath("m/x.GLTF") && AssetPrefetch::IsGltfPath("x.Glb"));
    CHECK_MSG(!AssetPrefetch::IsGltfPath("m/x.obj") && !AssetPrefetch::IsGltfPath("m/glb") && !AssetPrefetch::IsGltfPath(""), "an OBJ, a name with no extension and nothing are not glTF");
    CHECK(std::string(PrefetchKindName(PrefetchKind::Mesh)) == std::string("mesh"));
    CHECK(std::string(PrefetchStateName(PrefetchState::Installed)) == std::string("installed"));
}

static void testTheCacheIsOffUntilSomethingTurnsItOn() {
    JobSystem::Shutdown();
    AssetPrefetch& cache = AssetPrefetch::Get();
    cache.ResetForTest();
    Calls calls;
    cache.SetDecoders(countingImages(calls));
    CHECK_MSG(!cache.Enabled(), "a fresh cache is off");
    CHECK_MSG(!cache.RequestTexture("a.png", true), "so a request starts nothing");
    CHECK_EQ(calls.total.load(), 0);
    CHECK(cache.StateOf(PrefetchKind::Texture, "srgb:a.png") == PrefetchState::None);
    DecodedImage image;
    CHECK_MSG(!cache.TakeImage("srgb:a.png", image), "and a take is a miss");
    CHECK_MSG(cache.GetCounts().misses == 0 && cache.GetCounts().requested == 0, "which is not counted: a cache that is off was never asked");
    cache.SetEnabled(true);
    CHECK_MSG(cache.RequestTexture("a.png", true) && calls.of("a.png") == 1, "switched on, the same request decodes");
    cache.ResetForTest();
}

static void testARequestedTextureIsDecodedOnceAndTakenOnce() {
    JobSystem::Shutdown();   // no pool: the decode runs inside the request
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    cache.SetDecoders(countingImages(calls));
    CHECK(cache.RequestTexture("tex/floor.png", true));
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:tex/floor.png") == PrefetchState::Ready, "with no pool the decode is over when the request returns");
    DecodedImage image;
    CHECK(cache.TakeImage("srgb:tex/floor.png", image));
    CHECK_MSG(image.width == 3 && image.height == 2 && image.channels == 4 && image.rgba.size() == 24, "the take hands over what the decoder made");
    CHECK_MSG(image.rgba[0] == seedOf("tex/floor.png") && image.rgba[23] == seedOf("tex/floor.png"), "and that is the decode of THIS path");
    CHECK(cache.StateOf(PrefetchKind::Texture, "srgb:tex/floor.png") == PrefetchState::Installed);
    DecodedImage again;
    CHECK_MSG(!cache.TakeImage("srgb:tex/floor.png", again) && again.rgba.empty(), "a second take finds it taken and leaves the argument alone");
    const AssetPrefetch::Counts counts = cache.GetCounts();
    CHECK_MSG(counts.requested == 1 && counts.hits == 1 && counts.misses == 1 && counts.installed == 1 && counts.ready == 0 && counts.waited == 0, "one decode, one hit (that did not wait: it was Ready), the second take a miss");
    CHECK_EQ(calls.total.load(), 1);
    cache.ResetForTest();
}

static void testTheSameKeyIsDecodedOnceAndTheTwoColourSpacesAreTwoKeys() {
    JobSystem::Shutdown();
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    cache.SetDecoders(countingImages(calls));
    CHECK(cache.RequestTexture("tex/a.png", true));
    CHECK_MSG(cache.RequestTexture("tex/a.png", true), "asking again is accepted");
    CHECK_MSG(calls.of("tex/a.png") == 1 && cache.GetCounts().deduplicated == 1, "and decodes nothing: the key is Ready");
    CHECK(cache.RequestTexture("tex/a.png", false));
    CHECK_MSG(calls.of("tex/a.png") == 2, "the same file as data is another image, so another decode (the registry keeps two as well)");
    DecodedImage first;
    DecodedImage second;
    CHECK(cache.TakeImage("srgb:tex/a.png", first) && cache.TakeImage("data:tex/a.png", second));
    CHECK_MSG(cache.RequestTexture("tex/a.png", true) && calls.of("tex/a.png") == 3,
              "a key that was taken is decoded again when it is asked for again (the registry may have dropped the picture)");
    CHECK_MSG(!cache.RequestTexture("", true), "no path, no request");
    cache.ResetForTest();
}

static void testATakeWaitsForADecodeAWorkerHasAndNeverDecodesItAgain() {
    JobSystem::Initialize(2);
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    Gate gate;
    cache.SetDecoders(countingImages(calls, &gate));
    CHECK(cache.RequestTexture("tex/slow.png", true));
    CHECK_MSG(gate.waitEntered(), "a worker has the decode");
    CHECK(cache.StateOf(PrefetchKind::Texture, "srgb:tex/slow.png") == PrefetchState::Pending);

    // A consumer arrives while the worker is inside the decoder, and the door opens a little later.
    std::thread opener([&gate] {
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        gate.open();
    });
    DecodedImage image;
    const bool taken = cache.TakeImage("srgb:tex/slow.png", image);
    opener.join();
    CHECK_MSG(taken, "the take waited for the worker and got its decode");
    CHECK_MSG(image.rgba.size() == 24 && image.rgba[0] == seedOf("tex/slow.png"), "the one it was making");
    CHECK_MSG(calls.of("tex/slow.png") == 1, "nobody decoded it a second time");
    CHECK_MSG(cache.GetCounts().waited == 1 && cache.GetCounts().hits == 1, "and the cache says it waited");
    JobSystem::Shutdown();
    cache.ResetForTest();
}

static void testAFailedDecodeIsNeverInstalledAndIsTriedAgainOnTheNextRequest() {
    JobSystem::Shutdown();
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    cache.SetDecoders(countingImages(calls, nullptr, false));
    CHECK(cache.RequestTexture("tex/missing.png", false));
    CHECK(cache.StateOf(PrefetchKind::Texture, "data:tex/missing.png") == PrefetchState::Failed);
    DecodedImage image;
    CHECK_MSG(!cache.TakeImage("data:tex/missing.png", image) && image.rgba.empty(), "a failed decode is not handed over: the consumer decodes for itself and logs as it always did");
    CHECK(cache.StateOf(PrefetchKind::Texture, "data:tex/missing.png") == PrefetchState::Failed);
    CHECK_MSG(cache.GetCounts().failed == 1 && cache.GetCounts().misses == 1, "it stays a failure, counted as a miss");
    cache.SetDecoders(countingImages(calls, nullptr, true));
    CHECK_MSG(cache.RequestTexture("tex/missing.png", false) && calls.of("tex/missing.png") == 2, "a request after a failure decodes again (the file may be there now)");
    CHECK(cache.TakeImage("data:tex/missing.png", image) && image.rgba.size() == 24);
    cache.ResetForTest();
}

static void testADecoderThatThrowsIsAFailedDecodeWithAndWithoutAPool() {
    for (const bool pool : {false, true}) {
        if (pool) JobSystem::Initialize(2); else JobSystem::Shutdown();
        freshPrefetch();
        AssetPrefetch& cache = AssetPrefetch::Get();
        PrefetchDecoders decoders;
        decoders.image = [](const std::string&, DecodedImage&) -> bool { throw std::runtime_error("the decoder threw"); };
        decoders.clip = [](const std::string&, AudioClip&, std::string&) -> bool { throw 42; };
        cache.SetDecoders(decoders);
        CHECK(cache.RequestTexture("tex/throws.png", true));
        CHECK(cache.RequestClip("snd/throws.wav"));
        DecodedImage image;
        AudioClip clip;
        CHECK_MSG(!cache.TakeImage("srgb:tex/throws.png", image), pool ? "a worker's exception is a failed decode" : "an inline exception is a failed decode");
        CHECK_MSG(!cache.TakeClip("snd/throws.wav", clip), "and so is one that is not even a std::exception");
        CHECK(cache.StateOf(PrefetchKind::Texture, "srgb:tex/throws.png") == PrefetchState::Failed);
        CHECK(cache.StateOf(PrefetchKind::Clip, "snd/throws.wav") == PrefetchState::Failed);
        JobSystem::Shutdown();
        cache.ResetForTest();
    }
}

static void testOnlyGltfModelsAreRequestedAndAModelIsTakenWhole() {
    JobSystem::Shutdown();
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    PrefetchDecoders decoders;
    decoders.mesh = [&calls](const std::string& path, GltfLoader::Scene& out) {
        calls.note(path);
        out.ok = true;
        out.submeshes.resize(3);
        return true;
    };
    cache.SetDecoders(decoders);
    CHECK_MSG(!cache.RequestMesh("models/rock.obj") && calls.total.load() == 0, "an OBJ is read by the registry as it always was");
    CHECK_MSG(!cache.RequestMesh(""), "and an empty path is nothing");
    CHECK(cache.RequestMesh("models/rock.glb"));
    GltfLoader::Scene scene;
    CHECK(cache.TakeMesh("file:models/rock.glb", scene));
    CHECK_MSG(scene.ok && scene.submeshes.size() == 3, "the parsed model comes whole");
    CHECK_MSG(!cache.TakeMesh("file:models/rock.glb", scene), "once");
    cache.ResetForTest();
}

static void testAClipIsTakenWithItsPcm() {
    JobSystem::Shutdown();
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    PrefetchDecoders decoders;
    decoders.clip = [](const std::string&, AudioClip& out, std::string&) {
        out.channels = 2;
        out.sampleRate = 44100;
        out.bitsPerSample = 16;
        out.pcm.assign(400, 7);
        return true;
    };
    cache.SetDecoders(decoders);
    CHECK(cache.RequestClip("snd/a.wav"));
    AudioClip clip;
    CHECK(cache.TakeClip("snd/a.wav", clip));
    CHECK_MSG(clip.valid() && clip.channels == 2 && clip.sampleRate == 44100 && clip.pcm.size() == 400, "the decoded clip");
    cache.ResetForTest();
}

static void testForgettingAPathDropsEveryKindOfEntryThatNamesItAndAStaleDecodeIsNeverTaken() {
    JobSystem::Shutdown();
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    PrefetchDecoders decoders = countingImages(calls);
    decoders.clip = [](const std::string&, AudioClip& out, std::string&) {
        out.channels = 1; out.sampleRate = 8000; out.bitsPerSample = 16; out.pcm.assign(8, 1);
        return true;
    };
    cache.SetDecoders(decoders);
    CHECK(cache.RequestTexture("shared/one.png", true));
    CHECK(cache.RequestTexture("shared/one.png", false));
    CHECK(cache.RequestClip("shared/one.png"));   // not a real clip path, but the cache keys by string: one path, three entries
    CHECK(cache.RequestTexture("other/two.png", true));
    CHECK_EQ(cache.GetCounts().ready, size_t{4});
    cache.ForgetPath("shared/one.png");
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:shared/one.png") == PrefetchState::None && cache.StateOf(PrefetchKind::Texture, "data:shared/one.png") == PrefetchState::None
                  && cache.StateOf(PrefetchKind::Clip, "shared/one.png") == PrefetchState::None,
              "every entry that named the file is gone");
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:other/two.png") == PrefetchState::Ready, "and nobody else's");
    DecodedImage image;
    CHECK_MSG(!cache.TakeImage("srgb:shared/one.png", image), "the stale decode is never handed over");
    CHECK_MSG(cache.GetCounts().released == 3, "three entries released unused");
    cache.Forget(PrefetchKind::Texture, "srgb:other/two.png");
    CHECK(cache.StateOf(PrefetchKind::Texture, "srgb:other/two.png") == PrefetchState::None);
    cache.Forget(PrefetchKind::Mesh, "file:nothing.glb");   // nothing there: no effect
    cache.ResetForTest();
}

static void testEntriesAreReleasedTwoLoadsAfterTheyWereRequested() {
    JobSystem::Shutdown();
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    cache.SetDecoders(countingImages(calls));
    CHECK(cache.RequestTexture("level2/wall.png", true));       // requested while level 1 runs, for level 2
    CHECK(cache.RequestTexture("level2/floor.png", true));
    DecodedImage image;
    CHECK(cache.TakeImage("srgb:level2/wall.png", image));      // one is used
    cache.EndOfLoad();                                          // level 2 has just been entered
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:level2/floor.png") == PrefetchState::Ready,
              "an entry the level just entered has not taken yet survives: its installer runs after the swap");
    CHECK(cache.RequestTexture("level3/sky.png", true));        // requested while level 2 runs
    cache.EndOfLoad();                                          // level 3 is entered
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:level2/floor.png") == PrefetchState::None, "what level 2 never took is released at the next load");
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:level2/wall.png") == PrefetchState::None, "and an installed entry is housekeeping");
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:level3/sky.png") == PrefetchState::Ready, "level 3's own are still there");
    CHECK_MSG(cache.GetCounts().released == 1, "one entry was released unused (the installed one was not waste)");
    cache.ResetForTest();
}

static void testKeepStampsAnEntryAsWantedByTheLoadBeingEntered() {
    JobSystem::Shutdown();
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    cache.SetDecoders(countingImages(calls));
    CHECK(cache.RequestTexture("level3/wall.png", true));   // prepared while level 1 runs, for level 3
    CHECK(cache.RequestTexture("level3/floor.png", true));  // the same, and never kept
    cache.EndOfLoad();                                      // a loading screen is entered: level 3's decodes are one load old
    cache.Keep(PrefetchKind::Texture, "srgb:level3/wall.png");   // level 3 is entered next, and its batch asks to keep this one
    cache.Keep(PrefetchKind::Mesh, "file:nothing.glb");     // no such entry: no effect, no error
    cache.EndOfLoad();                                      // level 3 is in
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:level3/wall.png") == PrefetchState::Ready, "the entry that was kept is still there after the load that wanted it");
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:level3/floor.png") == PrefetchState::None, "and the one that was not is two loads old and gone");
    cache.EndOfLoad();                                      // the load after level 3
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:level3/wall.png") == PrefetchState::None, "a kept entry goes at the next load, as one requested for the level just entered does");
    cache.ResetForTest();
}

static void testClearOrphansAPendingDecodeWithoutHarm() {
    JobSystem::Initialize(2);
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    Gate gate;
    cache.SetDecoders(countingImages(calls, &gate));
    CHECK(cache.RequestTexture("tex/orphan.png", true));
    CHECK(gate.waitEntered());
    cache.Clear();
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:tex/orphan.png") == PrefetchState::None, "a Pending entry is released with the rest");
    gate.open();
    JobSystem::Wait();   // the worker finishes into an entry nobody holds
    DecodedImage image;
    CHECK_MSG(!cache.TakeImage("srgb:tex/orphan.png", image), "and nothing it made is ever handed over");
    CHECK(cache.RequestTexture("tex/orphan.png", true));
    JobSystem::Wait();
    CHECK_MSG(calls.of("tex/orphan.png") == 2, "a new request is a new decode");
    JobSystem::Shutdown();
    cache.ResetForTest();
}

static void testClearDropsEveryEntryAndCountsEachOfThemReleased() {
    JobSystem::Shutdown();
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    cache.SetDecoders(countingImages(calls));
    CHECK(cache.RequestTexture("tex/clear_a.png", true) && cache.RequestTexture("tex/clear_b.png", true) && cache.RequestTexture("tex/clear_c.png", false));
    DecodedImage image;
    CHECK(cache.TakeImage("srgb:tex/clear_a.png", image));   // one of the three is Installed, which is dropped as housekeeping and not counted as waste
    CHECK_EQ(cache.GetCounts().ready + cache.GetCounts().installed, size_t{3});
    cache.Clear();
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:tex/clear_a.png") == PrefetchState::None && cache.StateOf(PrefetchKind::Texture, "srgb:tex/clear_b.png") == PrefetchState::None
                  && cache.StateOf(PrefetchKind::Texture, "data:tex/clear_c.png") == PrefetchState::None,
              "every entry is gone, not the first one");
    CHECK_EQ(cache.GetCounts().ready + cache.GetCounts().installed + cache.GetCounts().pending, size_t{0});
    CHECK_MSG(cache.GetCounts().released == 2, "two were dropped unused (one had been taken)");
    cache.ResetForTest();
}

static void testEntriesListInRequestOrderWithTheirState() {
    JobSystem::Shutdown();
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    cache.SetDecoders(countingImages(calls));
    CHECK(cache.RequestTexture("z/last-alphabetically.png", true));
    CHECK(cache.RequestTexture("a/first-alphabetically.png", false));
    CHECK(cache.RequestTexture("m/middle.png", true));
    DecodedImage image;
    CHECK(cache.TakeImage("data:a/first-alphabetically.png", image));
    const std::vector<PrefetchEntryInfo> entries = cache.Entries(PrefetchKind::Texture);
    CHECK_EQ(entries.size(), size_t{3});
    if (entries.size() == 3) {
        CHECK_MSG(entries[0].path == "z/last-alphabetically.png" && entries[1].path == "a/first-alphabetically.png" && entries[2].path == "m/middle.png", "request order, not name order");
        CHECK_MSG(entries[0].srgb && !entries[1].srgb && entries[2].srgb, "each with its colour space");
        CHECK_MSG(entries[0].state == PrefetchState::Ready && entries[1].state == PrefetchState::Installed, "and its state");
        CHECK_MSG(entries[0].key == "srgb:z/last-alphabetically.png", "and its key");
    }
    CHECK_MSG(cache.Entries(PrefetchKind::Mesh).empty() && cache.Entries(PrefetchKind::Clip).empty(), "the other kinds have none");
    cache.ResetForTest();
}

static void testDecodersAreReplacedPerKindAndReset() {
    JobSystem::Shutdown();
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls first;
    Calls second;
    cache.SetDecoders(countingImages(first));
    PrefetchDecoders clipOnly;
    clipOnly.clip = [](const std::string&, AudioClip&, std::string&) { return false; };
    cache.SetDecoders(clipOnly);
    CHECK(cache.RequestTexture("a.png", true));
    CHECK_MSG(first.of("a.png") == 1, "a decoder that the second call did not name is kept");
    cache.SetDecoders(countingImages(second));
    CHECK(cache.RequestTexture("b.png", true));
    CHECK_MSG(second.of("b.png") == 1 && first.of("b.png") == 0, "and one it did is replaced");
    cache.ResetDecoders();
    CHECK(cache.RequestTexture("tests/does_not_exist_anywhere.png", true));
    CHECK_MSG(first.total.load() == 1 && second.total.load() == 1, "reset puts the real decoder back, which cannot read a file that is not there");
    CHECK(cache.StateOf(PrefetchKind::Texture, "srgb:tests/does_not_exist_anywhere.png") == PrefetchState::Failed);
    cache.ResetForTest();
}

static void testTheDefaultDecodersReadRealFilesAndRefuseMissingOnes() {
    JobSystem::Initialize(2);
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    const fs::path root = scratch();
    writeBmp(root / "four.bmp");
    writeWav(root / "tone.wav", 500);
    const std::string picture = (root / "four.bmp").generic_string();
    const std::string sound = (root / "tone.wav").generic_string();

    CHECK(cache.RequestTexture(picture, true));
    CHECK(cache.RequestClip(sound));
    CHECK(cache.RequestMesh("assets/models/embedded_textures.glb"));
    CHECK(cache.RequestTexture((root / "nothing.png").generic_string(), true));
    CHECK(cache.RequestClip((root / "nothing.wav").generic_string()));

    DecodedImage image;
    CHECK(cache.TakeImage(AssetPrefetch::TextureKey(picture, true), image));
    CHECK_MSG(image.width == 2 && image.height == 2 && image.channels == 3 && image.rgba.size() == 16, "stb_image's four-channel decode, with the file's own channel count");
    // The BMP stores the bottom row first (red, green) and the top row last (blue, white); stb_image returns the top row first.
    const std::vector<uint8_t> expected = {0, 0, 255, 255, 255, 255, 255, 255, 255, 0, 0, 255, 0, 255, 0, 255};
    CHECK_MSG(image.rgba == expected, "the pixels are the file's, top row first, alpha filled");
    // A picture that is not square keeps its shape (four wide, two tall: the top row green, the bottom red).
    writeWideBmp(root / "wide.bmp");
    const std::string wide = (root / "wide.bmp").generic_string();
    CHECK(cache.RequestTexture(wide, true));
    DecodedImage wideImage;
    CHECK(cache.TakeImage(AssetPrefetch::TextureKey(wide, true), wideImage));
    CHECK_MSG(wideImage.width == 4 && wideImage.height == 2 && wideImage.rgba.size() == 32, "a picture wider than it is tall keeps its width and its height");
    CHECK_MSG(wideImage.rgba[0] == 0 && wideImage.rgba[1] == 255 && wideImage.rgba[2] == 0 && wideImage.rgba[16] == 255 && wideImage.rgba[17] == 0, "top row green, bottom row red");

    AudioClip clip;
    CHECK(cache.TakeClip(sound, clip));
    AudioClip direct;
    std::string error;
    CHECK(AudioClip::Load(sound, direct, error));
    CHECK_MSG(clip.valid() && clip.pcm == direct.pcm && clip.sampleRate == direct.sampleRate && clip.channels == direct.channels, "the clip is what AudioClip::Load makes of the file");

    GltfLoader::Scene scene;
    CHECK(cache.TakeMesh(AssetPrefetch::MeshKey("assets/models/embedded_textures.glb"), scene));
    const GltfLoader::Scene viaLoader = GltfLoader::Load("assets/models/embedded_textures.glb");
    CHECK_MSG(scene.ok && viaLoader.ok && scene.submeshes.size() == viaLoader.submeshes.size() && !scene.submeshes.empty(), "the model is what GltfLoader::Load makes of the file");

    DecodedImage none;
    CHECK_MSG(!cache.TakeImage(AssetPrefetch::TextureKey((root / "nothing.png").generic_string(), true), none), "a picture that is not there is a failed decode");
    AudioClip noClip;
    CHECK_MSG(!cache.TakeClip((root / "nothing.wav").generic_string(), noClip), "and so is a clip");
    CHECK_EQ(cache.GetCounts().failed, size_t{2});
    JobSystem::Shutdown();
    cache.ResetForTest();
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

static void testManyThreadsRequestAndTakeAtOnceAndEveryKeyIsDecodedOnce() {
    JobSystem::Initialize(4);
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    cache.SetDecoders(countingImages(calls));
    constexpr int kKeys = 60;
    constexpr int kThreads = 4;
    std::atomic<int> wrong{0};
    std::atomic<int> taken{0};
    std::atomic<int> askedAll{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t] {
            // Every thread asks for every key (the dedupe is what is tested), and takes the quarter that is its own. Nobody takes before everybody has asked: a request for a key that has
            // been TAKEN is a new decode by design (it is Installed, not Pending or Ready), and this case is about the keys that have not.
            for (int k = 0; k < kKeys; ++k) cache.RequestTexture("tex/many" + std::to_string(k) + ".png", true);
            askedAll.fetch_add(1);
            while (askedAll.load() < kThreads) std::this_thread::yield();
            for (int k = t; k < kKeys; k += kThreads) {
                const std::string path = "tex/many" + std::to_string(k) + ".png";
                DecodedImage image;
                if (!cache.TakeImage(AssetPrefetch::TextureKey(path, true), image)) { wrong.fetch_add(1); continue; }
                if (image.rgba.size() != 24 || image.rgba[0] != seedOf(path)) wrong.fetch_add(1);
                taken.fetch_add(1);
            }
        });
    }
    for (std::thread& thread : threads) thread.join();
    CHECK_MSG(wrong.load() == 0 && taken.load() == kKeys, "every key was taken once, by the thread that owns it, with its own pixels");
    bool onlyOnce = true;
    for (int k = 0; k < kKeys; ++k) onlyOnce = onlyOnce && calls.of("tex/many" + std::to_string(k) + ".png") == 1;
    CHECK_MSG(onlyOnce && calls.total.load() == kKeys, "and every key was decoded exactly once however many threads asked");
    CHECK_MSG(cache.GetCounts().requested == static_cast<uint64_t>(kKeys) && cache.GetCounts().deduplicated == static_cast<uint64_t>(kKeys * (kThreads - 1)), "the other requests were dedupes");
    JobSystem::Shutdown();
    cache.ResetForTest();
}

static void testADecodeOfBytesTheFileNoLongerHoldsIsNotTaken() {
    // The window the integration review found (X4): a file edited after Prepare decoded it and before the swap took the decode, while nothing watched its path. The old decode was installed and the new
    // bytes waited for the next edit. Each entry now keeps the file's size and modification time from before the decode read it, and a take that finds either moved is a miss.
    JobSystem::Shutdown();
    const fs::path root = scratch();
    const std::string path = (root / "wall.png").generic_string();
    struct Case {
        const char* what;
        std::function<void()> edit;
        bool taken;
    };
    const auto later = [&](int seconds) {
        std::error_code ec;
        fs::last_write_time(path, fs::last_write_time(path, ec) + std::chrono::seconds(seconds), ec);
    };
    const std::vector<Case> cases = {
        {"untouched", [] {}, true},
        {"rewritten longer", [&] { writeBytes(path, "BBBBBBBB"); }, false},
        {"rewritten the same length, a later time", [&] { writeBytes(path, "BBBB"); later(2); }, false},
        {"the same length and time, read again", [&] { later(0); }, true},
        {"longer with the old time put back", [&] {
             std::error_code ec;
             const auto before = fs::last_write_time(path, ec);
             writeBytes(path, "AAAAAAAA");
             fs::last_write_time(path, before, ec);
         }, false},
        {"deleted", [&] { std::error_code ec; fs::remove(path, ec); }, false},
    };
    for (const Case& c : cases) {
        freshPrefetch();
        AssetPrefetch& cache = AssetPrefetch::Get();
        Calls calls;
        cache.SetDecoders(fileImages(calls));
        writeBytes(path, "AAAA");
        CHECK(cache.RequestTexture(path, true));
        CHECK(cache.StateOf(PrefetchKind::Texture, AssetPrefetch::TextureKey(path, true)) == PrefetchState::Ready);
        c.edit();
        DecodedImage image;
        const bool taken = cache.TakeImage(AssetPrefetch::TextureKey(path, true), image);
        CHECK_MSG(taken == c.taken, std::string(c.what) + (taken ? ": the old decode was handed over" : ": a good decode was refused"));
        if (c.taken) {
            CHECK_MSG(image.rgba.size() == 24 && image.rgba[0] == 'A', c.what);
        } else {
            CHECK_MSG(image.rgba.empty(), std::string(c.what) + ": nothing was handed over, so the consumer decodes for itself");
            CHECK_MSG(cache.StateOf(PrefetchKind::Texture, AssetPrefetch::TextureKey(path, true)) == PrefetchState::None, std::string(c.what) + ": and the entry is gone");
            CHECK_MSG(cache.GetCounts().hits == 0 && cache.GetCounts().misses == 1 && cache.GetCounts().released == 1, std::string(c.what) + ": counted as a miss and an entry released unused");
            CHECK_MSG(calls.total.load() == 1, std::string(c.what) + ": the take decodes nothing itself");
        }
        cache.ResetForTest();
    }
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

static void testAFileEditedWhileAWorkerDecodesItIsSeenAtTheTake() {
    // The stamp is taken before the decode reads the file, so an edit that lands during the decode is a mismatch even though the decode may hold either version.
    JobSystem::Initialize(2);
    const fs::path root = scratch();
    const std::string path = (root / "slow.png").generic_string();
    writeBytes(path, "AAAA");
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    Gate gate;
    cache.SetDecoders(fileImages(calls, &gate));
    CHECK(cache.RequestTexture(path, true));
    CHECK(gate.waitEntered());
    writeBytes(path, "BBBBBBBB");
    gate.open();
    DecodedImage image;
    CHECK_MSG(!cache.TakeImage(AssetPrefetch::TextureKey(path, true), image), "a decode that was running when the file was written is not handed over");
    JobSystem::Shutdown();
    cache.ResetForTest();
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

static void testTheInstallerNeverUploadsAStaleDecodeAndItIsDecodedAgain() {
    // The installers run once a frame, ahead of any consumer: a stale decode must not be uploaded, and it must not cost the frame's budget either. It is decoded again, on a worker, from the new bytes.
    JobSystem::Shutdown();
    const fs::path root = scratch();
    const std::string edited = (root / "edited.png").generic_string();
    const std::string other = (root / "other.png").generic_string();
    writeBytes(edited, "AAAA");
    writeBytes(other, "CCCC");
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    cache.SetDecoders(fileImages(calls));
    std::vector<std::pair<std::string, char>> installed;
    cache.SetInstaller(PrefetchKind::Texture, [&](const PrefetchEntryInfo& info) {
        DecodedImage image;
        if (AssetPrefetch::Get().TakeImage(info.key, image) && !image.rgba.empty()) installed.emplace_back(info.path, static_cast<char>(image.rgba[0]));
    });
    CHECK(cache.RequestTexture(edited, true) && cache.RequestTexture(other, true));
    writeBytes(edited, "BBBBBBBB");

    const size_t first = cache.InstallReady(1);
    CHECK_MSG(first == 1 && installed.size() == 1 && installed[0].first == other && installed[0].second == 'C',
              "the one upload of the budget goes to the good entry, not to the stale one: " + std::to_string(first));
    CHECK_MSG(calls.of(edited) == 2, "the stale entry was decoded again");
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, AssetPrefetch::TextureKey(edited, true)) == PrefetchState::Ready, "and is waiting for its turn");
    const size_t second = cache.InstallReady(1);
    CHECK_MSG(second == 1 && installed.size() == 2 && installed[1].first == edited && installed[1].second == 'B', "from the new bytes: " + std::to_string(second));
    CHECK_MSG(cache.InstallReady(4) == 0, "and nothing is left");
    CHECK_EQ(calls.of(edited), 2);
    cache.ResetForTest();
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

static void testLoadClipReadsAClipThatWasEditedSinceItsDecode() {
    JobSystem::Shutdown();
    AssetPrefetch& cache = AssetPrefetch::Get();
    cache.ResetForTest();
    cache.SetEnabled(true);
    const fs::path root = scratch();
    writeWav(root / "edited.wav", 1000);
    const std::string path = (root / "edited.wav").generic_string();
    CHECK(cache.RequestClip(path));
    writeWav(root / "edited.wav", 600);
    AudioEngineOptions options;
    options.headless = true;
    options.sampleRate = 22050;
    AudioEngine engine(options);
    const AudioClip* clip = engine.LoadClip(path);
    CHECK_MSG(clip != nullptr && clip->pcm.size() == 1200, "the clip that is installed is the file's now (600 frames), not the decode of 1000");
    cache.ResetForTest();
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

static void testEveryDecodeHandedOverIsReportedWithTheFileItWasReadFrom() {
    JobSystem::Shutdown();
    const fs::path root = scratch();
    const std::string path = (root / "floor.png").generic_string();
    writeBytes(path, "AAAA");
    AssetStat before{};
    CHECK(StatAssetFile(path, before));
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    cache.SetDecoders(fileImages(calls));
    std::vector<TakenDecode> told;
    cache.SetTakenHook([&](const TakenDecode& taken) { told.push_back(taken); });
    const std::string key = AssetPrefetch::TextureKey(path, true);

    DecodedImage image;
    CHECK(!cache.TakeImage(key, image));
    CHECK(cache.RequestTexture(path, true));
    CHECK(cache.TakeImage(key, image));
    CHECK_MSG(told.size() == 1, "a miss reports nothing and a hit one: " + std::to_string(told.size()));
    CHECK_MSG(told.size() == 1 && told[0].kind == PrefetchKind::Texture && told[0].path == path && told[0].stamped && told[0].read == before,
              "the kind, the path and the state of the file the decode read");
    CHECK(!cache.TakeImage(key, image));
    CHECK_MSG(told.size() == 1, "taken already: nothing");

    // A decode of a file that changed under it is not handed over, so it is not reported.
    CHECK(cache.RequestTexture(path, true));
    writeBytes(path, "BBBBBBBB");
    CHECK(!cache.TakeImage(key, image));
    CHECK_MSG(told.size() == 1, "a stale decode is not reported");

    // A failed one neither.
    PrefetchDecoders failing = countingImages(calls, nullptr, false);
    cache.SetDecoders(failing);
    CHECK(cache.RequestTexture("tex/broken.png", true));
    CHECK(!cache.TakeImage(AssetPrefetch::TextureKey("tex/broken.png", true), image));
    CHECK_MSG(told.size() == 1, "a failed decode is not reported");

    // The hook can be removed, and ResetForTest removes it.
    cache.SetDecoders(fileImages(calls));
    cache.SetTakenHook(nullptr);
    CHECK(cache.RequestTexture(path, true) && cache.TakeImage(key, image));
    CHECK_EQ(told.size(), size_t{1});
    cache.SetTakenHook([&](const TakenDecode& taken) { told.push_back(taken); });
    cache.ResetForTest();
    cache.SetEnabled(true);
    cache.SetDecoders(fileImages(calls));
    CHECK(cache.RequestTexture(path, true) && cache.TakeImage(key, image));
    CHECK_MSG(told.size() == 1, "and ResetForTest removes it");
    cache.ResetForTest();
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

// The app's own wiring, on a fake clock: WatchTakenDecodes, then whatever is uploaded. The upload is frames before the swap, and until the swap nothing names the file, so the watcher's first
// look used to adopt an edit made meanwhile and the old asset stayed until the next one.
static void testAClipEditedAfterItsUploadAndBeforeTheSwapIsReadAgain() {
    JobSystem::Shutdown();
    AssetPrefetch& cache = AssetPrefetch::Get();
    cache.ResetForTest();
    cache.SetEnabled(true);
    const fs::path root = scratch();
    writeWav(root / "edited.wav", 1000);
    writeWav(root / "kept.wav", 1000);
    const std::string edited = (root / "edited.wav").generic_string();
    const std::string kept = (root / "kept.wav").generic_string();
    AudioEngineOptions options;
    options.headless = true;
    options.sampleRate = 22050;
    AudioEngine engine(options);

    double now = 100.0;
    AssetWatcher watcher;
    watcher.SetClock([&now] { return now; });
    std::vector<std::string> fired;
    watcher.SetCallback([&](const std::string& path) {
        fired.push_back(path);
        engine.UnloadClip(path);   // what the app's reload does for a clip (AudioSystem::ReloadClip)
    });
    WatchTakenDecodes(cache, watcher, true, false);
    cache.SetInstaller(PrefetchKind::Clip, [&engine](const PrefetchEntryInfo& info) { engine.LoadClip(info.path); });

    CHECK(cache.RequestClip(edited) && cache.RequestClip(kept));
    CHECK_EQ(cache.InstallReady(4), size_t{2});
    const AudioClip* old = engine.LoadClip(edited);
    CHECK_MSG(old != nullptr && old->pcm.size() == 2000, "the upload holds the 1000 frames the decode read");

    writeWav(root / "edited.wav", 600);   // a designer saves the file while the loading screen is up
    watcher.Watch(edited);                // the swap: the sweep names every path of the new scene
    watcher.Watch(kept);
    for (int i = 0; i < 400; ++i) { now += 0.05; watcher.Poll(); }
    CHECK_MSG(fired.size() == 1 && fired[0] == edited, "the edited file is reported once and the other never: " + std::to_string(fired.size()));
    const AudioClip* clip = engine.LoadClip(edited);
    CHECK_MSG(clip != nullptr && clip->pcm.size() == 1200, "and what the engine holds now is the file (600 frames)");
    cache.ResetForTest();
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

static void testAPictureAndItsSidecarAreWatchedFromTheTake() {
    JobSystem::Shutdown();
    const fs::path root = scratch();
    const std::string picture = (root / "wall.png").generic_string();
    const std::string model = (root / "crate.glb").generic_string();
    writeBytes(picture, "AAAA");
    writeBytes(model, "glb");
    for (const bool meta : {true, false}) {
        writeBytes(picture, "AAAA");
        std::error_code ignored;
        fs::remove(picture + ".meta", ignored);
        freshPrefetch();
        AssetPrefetch& cache = AssetPrefetch::Get();
        Calls calls;
        cache.SetDecoders(fileImages(calls));
        PrefetchDecoders meshes;
        meshes.mesh = [](const std::string&, GltfLoader::Scene& out) { out.ok = true; return true; };
        cache.SetDecoders(meshes);
        double now = 100.0;
        AssetWatcher watcher;
        watcher.SetClock([&now] { return now; });
        std::vector<std::string> fired;
        watcher.SetCallback([&](const std::string& path) { fired.push_back(path); });
        WatchTakenDecodes(cache, watcher, meta, false);

        DecodedImage image;
        GltfLoader::Scene scene;
        CHECK(cache.RequestTexture(picture, true) && cache.RequestMesh(model));
        CHECK(cache.TakeImage(AssetPrefetch::TextureKey(picture, true), image));
        CHECK(cache.TakeMesh(AssetPrefetch::MeshKey(model), scene));
        CHECK_MSG(watcher.WatchedCount() == (meta ? size_t{3} : size_t{2}), std::string("the picture, the model") + (meta ? " and the picture's .meta" : "") + ": " + std::to_string(watcher.WatchedCount()));

        writeBytes(picture, "BBBBBBBB");              // after the take, before anything names the path
        writeBytes(picture + ".meta", "wrap=clamp");  // and the sidecar, which the registry had already read
        for (int i = 0; i < 400; ++i) { now += 0.05; watcher.Poll(); }
        const std::vector<std::string> expected = meta ? std::vector<std::string>{picture, picture + ".meta"} : std::vector<std::string>{picture};
        std::vector<std::string> seen = fired;
        std::sort(seen.begin(), seen.end());
        CHECK_MSG(seen == expected, std::string(meta ? "with" : "without") + " the sidecar: " + std::to_string(fired.size()) + " fired");
        cache.ResetForTest();
    }
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

// With a source mounted (HU12) a decode's stamp is the mount's, and the watcher looks at the disk: a loose file of the same name, which the mount hides, is not what was read,
// and it must not read as a change nobody made.
static void testAMountedDecodeIsNotReloadedForALooseFileOfTheSameName() {
    JobSystem::Shutdown();
    const fs::path root = scratch();
    fs::create_directories(root / "game");
    fs::create_directories(root / "mod");
    writeBytes((root / "game" / "both.png").generic_string(), "loose");
    writeBytes((root / "mod" / "both.png").generic_string(), "mounted");
    writeBytes((root / "mod" / "only.png").generic_string(), "mounted");
    const fs::path before = fs::current_path();
    fs::current_path(root / "game");
    {
        const AssetIO::ScopedMount mount(std::make_shared<AssetIO::FolderSource>(root / "mod"));
        freshPrefetch();
        AssetPrefetch& cache = AssetPrefetch::Get();
        Calls calls;
        cache.SetDecoders(countingImages(calls));   // the decoder reads nothing: the stamp is the cache's, taken through AssetIO
        double now = 100.0;
        AssetWatcher watcher;
        watcher.SetClock([&now] { return now; });
        std::vector<std::string> fired;
        watcher.SetCallback([&](const std::string& path) { fired.push_back(path); });
        WatchTakenDecodes(cache, watcher, false, false);
        DecodedImage image;
        for (const char* name : {"both.png", "only.png"}) {
            CHECK(cache.RequestTexture(name, true));
            CHECK(cache.TakeImage(AssetPrefetch::TextureKey(name, true), image));
        }
        CHECK_EQ(watcher.WatchedCount(), size_t{2});
        for (int i = 0; i < 400; ++i) { now += 0.05; watcher.Poll(); }
        CHECK_MSG(fired.empty(), "nothing changed, so nothing is reloaded: " + std::to_string(fired.size()));
        cache.ResetForTest();
    }
    fs::current_path(before);
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

// A lightmap is a path a level names in the hundreds, so the sweep does not watch it unless the game asks (GameManifest::assetWatchOverlays). The hook at the take must say the same, or
// preparing a level with hundreds of overlays would put every one of them on the list of files looked at four times a second.
static void testAnOverlayOnlyDecodeIsWatchedOnlyWhenOverlaysAre() {
    JobSystem::Shutdown();
    const fs::path root = scratch();
    const std::string overlay = (root / "lightmap.png").generic_string();
    const std::string both = (root / "shared.png").generic_string();
    const std::string plain = (root / "wall.png").generic_string();
    for (const std::string& path : {overlay, both, plain}) writeBytes(path, "AAAA");
    for (const bool overlays : {false, true}) {
        freshPrefetch();
        AssetPrefetch& cache = AssetPrefetch::Get();
        Calls calls;
        cache.SetDecoders(fileImages(calls));
        AssetWatcher watcher;
        WatchTakenDecodes(cache, watcher, false, overlays);
        CHECK(cache.RequestTexture(overlay, true, true));
        CHECK(cache.RequestTexture(both, true, true) && cache.RequestTexture(both, true, false));   // named as a lightmap first and then as a picture
        CHECK(cache.RequestTexture(plain, true));
        DecodedImage image;
        CHECK(cache.TakeImage(AssetPrefetch::TextureKey(overlay, true), image));
        CHECK(cache.TakeImage(AssetPrefetch::TextureKey(both, true), image));
        CHECK(cache.TakeImage(AssetPrefetch::TextureKey(plain, true), image));
        CHECK_MSG(watcher.WatchedCount() == (overlays ? size_t{3} : size_t{2}), std::string(overlays ? "with" : "without") + " overlays watched: " + std::to_string(watcher.WatchedCount()));
        cache.ResetForTest();
    }
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

// AudioEngine::LoadClip is the one consumer that needs no device.
static void testLoadClipTakesAPrefetchedClipAndLogsWhatItAlwaysLogged() {
    JobSystem::Shutdown();
    AssetPrefetch& cache = AssetPrefetch::Get();
    cache.ResetForTest();
    const fs::path root = scratch();
    writeWav(root / "beep.wav", 1000);
    const std::string path = (root / "beep.wav").generic_string();
    AudioEngineOptions options;
    options.headless = true;
    options.sampleRate = 22050;

    // Without the cache: today's path.
    Log::Clear();
    AudioEngine plain(options);
    const AudioClip* plainClip = plain.LoadClip(path);
    CHECK(plainClip != nullptr && plainClip->valid());
    const int plainLines = linesContaining("Loaded " + path + " (1ch, 22050 Hz, 16-bit,");
    CHECK_MSG(plainLines == 1, "the load line, once");
    const std::vector<uint8_t> plainPcm = plainClip ? plainClip->pcm : std::vector<uint8_t>{};

    // With a prefetched real decode: the same clip, the same line.
    cache.SetEnabled(true);
    CHECK(cache.RequestClip(path));
    CHECK(cache.StateOf(PrefetchKind::Clip, path) == PrefetchState::Ready);
    Log::Clear();
    AudioEngine prefetched(options);
    const AudioClip* clip = prefetched.LoadClip(path);
    CHECK(clip != nullptr && clip->valid() && clip->pcm == plainPcm);
    CHECK_MSG(linesContaining("Loaded " + path + " (1ch, 22050 Hz, 16-bit,") == plainLines, "the same line, once");
    CHECK_MSG(cache.StateOf(PrefetchKind::Clip, path) == PrefetchState::Installed && cache.GetCounts().hits == 1, "and the entry was the one taken");
    CHECK_MSG(prefetched.LoadClip(path) == clip, "a second LoadClip is the engine's own cache");

    // A decoded clip that is NOT what the file holds proves LoadClip consumed the entry and did not read the file.
    cache.ResetForTest();
    cache.SetEnabled(true);
    PrefetchDecoders decoders;
    decoders.clip = [](const std::string&, AudioClip& out, std::string&) {
        out.channels = 1; out.sampleRate = 22050; out.bitsPerSample = 16; out.pcm.assign(20, 9);
        return true;
    };
    cache.SetDecoders(decoders);
    CHECK(cache.RequestClip(path));
    AudioEngine fake(options);
    const AudioClip* fakeClip = fake.LoadClip(path);
    CHECK_MSG(fakeClip && fakeClip->pcm.size() == 20, "the engine installed what the worker decoded");

    // UnloadClip forgets a decode that has not been taken, so a reloaded file is read again.
    cache.ResetForTest();
    cache.SetEnabled(true);
    cache.SetDecoders(decoders);
    CHECK(cache.RequestClip(path));
    AudioEngine unloading(options);
    CHECK(!unloading.UnloadClip(path));
    CHECK_MSG(cache.StateOf(PrefetchKind::Clip, path) == PrefetchState::None, "UnloadClip drops the entry for the path even when the engine holds no clip of it");
    const AudioClip* reloaded = unloading.LoadClip(path);
    CHECK_MSG(reloaded && reloaded->pcm.size() == 2000, "and the next LoadClip reads the file");

    // A failed decode is not installed: the engine reads the file itself and logs no error.
    cache.ResetForTest();
    cache.SetEnabled(true);
    PrefetchDecoders failing;
    failing.clip = [](const std::string&, AudioClip&, std::string&) { return false; };
    cache.SetDecoders(failing);
    CHECK(cache.RequestClip(path));
    Log::Clear();
    AudioEngine afterFailure(options);
    const AudioClip* viaFile = afterFailure.LoadClip(path);
    CHECK_MSG(viaFile && viaFile->pcm == plainPcm, "after a failed decode the engine's own read gives the clip");
    bool anyError = false;
    for (const Log::Entry& entry : Log::Snapshot()) anyError = anyError || entry.level == Log::Level::Error;
    CHECK_MSG(!anyError, "and the failed prefetch said nothing");

    // A file that is not there: the failure is the engine's, logged once, and cached as before.
    cache.ResetForTest();
    cache.SetEnabled(true);
    const std::string missing = (root / "gone.wav").generic_string();
    CHECK(cache.RequestClip(missing));
    Log::Clear();
    AudioEngine absent(options);
    CHECK(absent.LoadClip(missing) == nullptr);
    CHECK(absent.LoadClip(missing) == nullptr);
    int errors = 0;
    for (const Log::Entry& entry : Log::Snapshot()) errors += entry.level == Log::Level::Error ? 1 : 0;
    CHECK_MSG(errors == 1, "one error line, then the cached failure");

    cache.ResetForTest();
    std::error_code ignored;
    fs::remove_all(root, ignored);
}


// ---- Step 4: the upload budget ----

namespace {

// An installer that does what a registry's Acquire does with a decode: asks the cache for the entry by its key. Records the order it was called in.
struct Installers {
    std::vector<std::string> order;
    PrefetchDecoders decoders;

    void install(AssetPrefetch& cache) {
        cache.SetInstaller(PrefetchKind::Mesh, [this, &cache](const PrefetchEntryInfo& entry) {
            order.push_back("mesh " + entry.path);
            GltfLoader::Scene scene;
            cache.TakeMesh(entry.key, scene);
        });
        cache.SetInstaller(PrefetchKind::Texture, [this, &cache](const PrefetchEntryInfo& entry) {
            order.push_back(std::string("texture ") + entry.path + (entry.srgb ? " srgb" : " data"));
            DecodedImage image;
            cache.TakeImage(entry.key, image);
        });
        cache.SetInstaller(PrefetchKind::Clip, [this, &cache](const PrefetchEntryInfo& entry) {
            order.push_back("clip " + entry.path);
            AudioClip clip;
            cache.TakeClip(entry.key, clip);
        });
    }
};

PrefetchDecoders allKinds(Calls& calls) {
    PrefetchDecoders decoders = countingImages(calls);
    decoders.mesh = [&calls](const std::string& path, GltfLoader::Scene& out) { calls.note(path); out.ok = true; return true; };
    decoders.clip = [&calls](const std::string& path, AudioClip& out, std::string&) {
        calls.note(path);
        out.channels = 1; out.sampleRate = 8000; out.bitsPerSample = 16; out.pcm.assign(8, 1);
        return true;
    };
    return decoders;
}

} // namespace

static void testInstallReadyWorksInAFixedOrderAndStopsAtTheBudget() {
    JobSystem::Shutdown();
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    cache.SetDecoders(allKinds(calls));
    Installers installers;
    installers.install(cache);
    // Requested in an order that is neither the install order nor alphabetical.
    CHECK(cache.RequestClip("snd/b.wav"));
    CHECK(cache.RequestTexture("tex/z.png", true));
    CHECK(cache.RequestMesh("mdl/m.glb"));
    CHECK(cache.RequestTexture("tex/a.png", false));
    CHECK(cache.RequestClip("snd/a.wav"));
    CHECK(cache.RequestMesh("mdl/a.gltf"));

    CHECK_EQ(cache.InstallReady(0), size_t{0});
    CHECK_MSG(installers.order.empty(), "a budget of none uploads none");
    CHECK_EQ(cache.InstallReady(2), size_t{2});
    CHECK_MSG(installers.order.size() == 2 && installers.order[0] == "mesh mdl/m.glb" && installers.order[1] == "mesh mdl/a.gltf", "models first, in the order they were requested");
    CHECK_EQ(cache.InstallReady(3), size_t{3});
    CHECK_MSG(installers.order.size() == 5 && installers.order[2] == "texture tex/z.png srgb" && installers.order[3] == "texture tex/a.png data" && installers.order[4] == "clip snd/b.wav",
              "then textures, then clips, each kind in request order, resuming where the last call stopped");
    CHECK_EQ(cache.InstallReady(10), size_t{1});
    CHECK_MSG(installers.order.back() == "clip snd/a.wav", "and the rest");
    CHECK_MSG(cache.InstallReady(10) == 0 && installers.order.size() == 6, "a call with nothing Ready does nothing");
    CHECK_EQ(cache.GetCounts().installed, size_t{6});
    cache.ResetForTest();
}

static void testInstallReadyOnlyOffersReadyEntriesAndNeverOffersOneTwice() {
    JobSystem::Initialize(2);
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    Gate gate;
    PrefetchDecoders decoders = countingImages(calls, &gate);
    cache.SetDecoders(decoders);
    int offered = 0;
    cache.SetInstaller(PrefetchKind::Texture, [&offered](const PrefetchEntryInfo&) { ++offered; });   // an installer that takes nothing: the registry already had it
    CHECK(cache.RequestTexture("tex/pending.png", true));
    CHECK(gate.waitEntered());
    CHECK_MSG(cache.InstallReady(5) == 0 && offered == 0, "a Pending entry is not offered");
    gate.open();
    JobSystem::Wait();
    CHECK_MSG(cache.InstallReady(5) == 0 && offered == 1, "once Ready it is offered; the installer took nothing, so nothing was uploaded");
    CHECK_MSG(cache.InstallReady(5) == 0 && offered == 1, "and it is not offered again");
    DecodedImage image;
    CHECK_MSG(cache.TakeImage("srgb:tex/pending.png", image), "the consumer's own take still finds it");
    // A failed entry is never offered either.
    Calls failing;
    cache.SetDecoders(countingImages(failing, nullptr, false));
    CHECK(cache.RequestTexture("tex/bad.png", true));
    CHECK_MSG(cache.InstallReady(5) == 0 && offered == 1, "a failed decode is never installed");
    JobSystem::Shutdown();
    cache.ResetForTest();
}

static void testAKindWithNoInstallerIsLeftAlone() {
    JobSystem::Shutdown();
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    cache.SetDecoders(allKinds(calls));
    Installers installers;
    installers.install(cache);
    cache.SetInstaller(PrefetchKind::Texture, nullptr);
    CHECK(cache.RequestTexture("tex/x.png", true));
    CHECK(cache.RequestClip("snd/x.wav"));
    CHECK_EQ(cache.InstallReady(5), size_t{1});
    CHECK_MSG(installers.order.size() == 1 && installers.order[0] == "clip snd/x.wav", "the clip was installed and the texture, with no installer, was left Ready");
    CHECK(cache.StateOf(PrefetchKind::Texture, "srgb:tex/x.png") == PrefetchState::Ready);
    cache.ResetForTest();
}

static void testTheSceneManagerPrewarmsAndAgesTheCacheAtEachSuccessfulLoad() {
    JobSystem::Shutdown();
    freshPrefetch();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    cache.SetDecoders(allKinds(calls));
    Installers installers;
    installers.install(cache);
    SceneManager manager;
    CHECK(cache.RequestTexture("tex/one.png", true));
    CHECK(cache.RequestTexture("tex/two.png", true));
    CHECK_EQ(manager.PrewarmStep(1), size_t{1});
    CHECK_MSG(installers.order.size() == 1 && installers.order[0] == "texture tex/one.png srgb", "PrewarmStep is the cache's InstallReady");

    const fs::path root = scratch();
    const std::string empty = (root / "empty.scene").generic_string();
    {
        std::ofstream f(empty);
        f << "{\"Entities\": []}";
    }
    entt::registry registry;
    SerializationResult result;
    // A load that fails ages nothing; one that succeeds is a load.
    manager.RequestLoad((root / "not_there.scene").generic_string());
    CHECK(manager.ApplyPending(registry, result) && !result.ok);
    manager.RequestLoad(empty);
    CHECK(manager.ApplyPending(registry, result) && result.ok);
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:tex/two.png") == PrefetchState::Ready, "after one successful load an entry requested before it is still there");
    manager.RequestLoad(empty);
    CHECK(manager.ApplyPending(registry, result) && result.ok);
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:tex/two.png") == PrefetchState::None, "after the second it is released");
    manager.RequestNew();
    CHECK(manager.ApplyPending(registry, result));
    cache.ResetForTest();
    std::error_code ignored;
    fs::remove_all(root, ignored);
}

// An environment's decoder that counts, waits at a gate or for its cancel flag, and hands back a bake that says which request made it.
PrefetchDecoders countingEnvironments(Calls& calls, Gate* gate = nullptr, std::atomic<int>* cancelled = nullptr) {
    PrefetchDecoders decoders;
    decoders.environment = [&calls, gate, cancelled](const std::string& path, float intensity, const EnvironmentBake::Sizes& sizes, const std::atomic<bool>& cancel,
                                                      const std::filesystem::path& folder, EnvironmentBake::Baked& out) {
        calls.note(path + " " + folder.generic_string());
        if (gate) {
            gate->markEntered();
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            while (!gate->waitFor(std::chrono::milliseconds(1)) && !cancel && std::chrono::steady_clock::now() < deadline) {
            }
            if (cancel) {
                if (cancelled) ++*cancelled;
                return false;
            }
        }
        out.ok = true;
        out.path = path;
        out.width = sizes.prefiltered;
        out.height = static_cast<uint32_t>(intensity * 1000.0f);
        return true;
    };
    return decoders;
}

static void testAnEnvironmentIsBakedOnceForItsFileIntensityAndSizes() {
    freshPrefetch();
    JobSystem::Shutdown();
    AssetPrefetch& cache = AssetPrefetch::Get();
    Calls calls;
    cache.SetDecoders(countingEnvironments(calls));
    cache.SetEnvironmentCacheFolder("x/cache");
    const EnvironmentBake::Sizes sizes{64, 4, 32, 5};
    CHECK(cache.RequestEnvironment("x/sky.hdr", 1.0f, sizes) && cache.RequestEnvironment("x/sky.hdr", 1.0f, sizes));
    CHECK_MSG(calls.total.load() == 1 && calls.of("x/sky.hdr x/cache") == 1, "one bake for one key, with the cache folder it was given");
    CHECK(cache.RequestEnvironment("x/sky.hdr", 2.0f, sizes));
    CHECK(cache.RequestEnvironment("x/sky.hdr", 1.0f, EnvironmentBake::kProbeSizes));
    CHECK_EQ(calls.total.load(), 3);
    CHECK(!cache.RequestEnvironment("", 1.0f, sizes));
    CHECK(AssetPrefetch::EnvironmentKey("x/sky.hdr", 1.0f, sizes) != AssetPrefetch::EnvironmentKey("x/sky.hdr", 2.0f, sizes));
    CHECK(AssetPrefetch::EnvironmentKey("x/sky.hdr", 1.0f, sizes) != AssetPrefetch::EnvironmentKey("x/sky.hdr", 1.0f, EnvironmentBake::kProbeSizes));

    EnvironmentBake::Baked baked;
    CHECK(cache.TakeEnvironment(AssetPrefetch::EnvironmentKey("x/sky.hdr", 2.0f, sizes), baked));
    CHECK_MSG(baked.ok && baked.path == "x/sky.hdr" && baked.width == 32 && baked.height == 2000, "the bake of that intensity and those sizes");
    CHECK(!cache.TakeEnvironment(AssetPrefetch::EnvironmentKey("x/sky.hdr", 2.0f, sizes), baked));   // taken once
    CHECK(cache.StateOf(PrefetchKind::Environment, AssetPrefetch::EnvironmentKey("x/sky.hdr", 1.0f, sizes)) == PrefetchState::Ready);
    // An installer of another kind is never offered it, and a PrewarmStep uploads nothing of it: the renderer takes it when it asks.
    cache.SetInstaller(PrefetchKind::Texture, [](const PrefetchEntryInfo&) {});
    CHECK_EQ(cache.InstallReady(10), size_t{0});
    cache.ResetForTest();
}

static void testReleasingAnEnvironmentStopsItsBake() {
    freshPrefetch();
    JobSystem::Initialize(2);
    AssetPrefetch& cache = AssetPrefetch::Get();
    const EnvironmentBake::Sizes sizes{64, 4, 32, 5};
    for (const bool clear : {false, true}) {
        Calls calls;
        Gate gate;
        std::atomic<int> cancelled{0};
        cache.SetDecoders(countingEnvironments(calls, &gate, &cancelled));
        CHECK(cache.RequestEnvironment("x/sky.hdr", 1.0f, sizes));
        CHECK(gate.waitEntered());
        if (clear) cache.Clear();
        else cache.ForgetPath("x/sky.hdr");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (cancelled.load() == 0 && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK_MSG(cancelled.load() == 1, std::string("a bake nobody will take is told to stop: ") + (clear ? "Clear" : "ForgetPath"));
    }
    cache.ResetForTest();
    JobSystem::Shutdown();
}

static void testTheDefaultEnvironmentDecoderBakesWhatTheRendererWould() {
    freshPrefetch();
    JobSystem::Shutdown();
    const fs::path path = fs::temp_directory_path() / "supersonic_test_assetprefetch_sky.hdr";
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 4 +X 8\n";
        const unsigned char texel[4] = {200, 20, 20, 130};
        for (int i = 0; i < 8 * 4; ++i) file.write(reinterpret_cast<const char*>(texel), 4);
    }
    AssetPrefetch& cache = AssetPrefetch::Get();
    const EnvironmentBake::Sizes sizes{16, 4, 16, 2};
    CHECK(cache.RequestEnvironment(path.generic_string(), 0.5f, sizes));
    EnvironmentBake::Baked baked;
    CHECK(cache.TakeEnvironment(AssetPrefetch::EnvironmentKey(path.generic_string(), 0.5f, sizes), baked));
    const EnvironmentBake::Baked direct = EnvironmentBake::Bake(path.generic_string(), 0.5f, sizes, false);
    CHECK(baked.ok && direct.ok && baked.irradiance.size() == 4u && baked.prefiltered.size() == 2u);
    bool same = baked.prefiltered.size() == direct.prefiltered.size() && baked.irradiance.pixels() == direct.irradiance.pixels();
    for (size_t level = 0; same && level < baked.prefiltered.size(); ++level) same = baked.prefiltered[level].pixels() == direct.prefiltered[level].pixels();
    CHECK_MSG(same, "the cubes of a bake on a worker are the cubes of a bake on this thread");
    std::error_code ignored;
    fs::remove(path, ignored);
    // A file that is not there is a failed decode, not a baked one.
    CHECK(cache.RequestEnvironment("x/no_such_sky.hdr", 1.0f, sizes));
    CHECK(cache.StateOf(PrefetchKind::Environment, AssetPrefetch::EnvironmentKey("x/no_such_sky.hdr", 1.0f, sizes)) == PrefetchState::Failed);
    cache.ResetForTest();
}

static void runTests() {
    testTheKeysAreTheKeysTheRegistriesUse();
    testTheCacheIsOffUntilSomethingTurnsItOn();
    testARequestedTextureIsDecodedOnceAndTakenOnce();
    testTheSameKeyIsDecodedOnceAndTheTwoColourSpacesAreTwoKeys();
    testATakeWaitsForADecodeAWorkerHasAndNeverDecodesItAgain();
    testAFailedDecodeIsNeverInstalledAndIsTriedAgainOnTheNextRequest();
    testADecoderThatThrowsIsAFailedDecodeWithAndWithoutAPool();
    testOnlyGltfModelsAreRequestedAndAModelIsTakenWhole();
    testAClipIsTakenWithItsPcm();
    testForgettingAPathDropsEveryKindOfEntryThatNamesItAndAStaleDecodeIsNeverTaken();
    testEntriesAreReleasedTwoLoadsAfterTheyWereRequested();
    testKeepStampsAnEntryAsWantedByTheLoadBeingEntered();
    testClearOrphansAPendingDecodeWithoutHarm();
    testClearDropsEveryEntryAndCountsEachOfThemReleased();
    testEntriesListInRequestOrderWithTheirState();
    testDecodersAreReplacedPerKindAndReset();
    testTheDefaultDecodersReadRealFilesAndRefuseMissingOnes();
    testManyThreadsRequestAndTakeAtOnceAndEveryKeyIsDecodedOnce();
    testLoadClipTakesAPrefetchedClipAndLogsWhatItAlwaysLogged();
    testADecodeOfBytesTheFileNoLongerHoldsIsNotTaken();
    testAFileEditedWhileAWorkerDecodesItIsSeenAtTheTake();
    testTheInstallerNeverUploadsAStaleDecodeAndItIsDecodedAgain();
    testLoadClipReadsAClipThatWasEditedSinceItsDecode();
    testEveryDecodeHandedOverIsReportedWithTheFileItWasReadFrom();
    testAClipEditedAfterItsUploadAndBeforeTheSwapIsReadAgain();
    testAPictureAndItsSidecarAreWatchedFromTheTake();
    testAnOverlayOnlyDecodeIsWatchedOnlyWhenOverlaysAre();
    testAMountedDecodeIsNotReloadedForALooseFileOfTheSameName();
    testInstallReadyWorksInAFixedOrderAndStopsAtTheBudget();
    testInstallReadyOnlyOffersReadyEntriesAndNeverOffersOneTwice();
    testAKindWithNoInstallerIsLeftAlone();
    testTheSceneManagerPrewarmsAndAgesTheCacheAtEachSuccessfulLoad();
    testAnEnvironmentIsBakedOnceForItsFileIntensityAndSizes();
    testReleasingAnEnvironmentStopsItsBake();
    testTheDefaultEnvironmentDecoderBakesWhatTheRendererWould();
}

TEST_MAIN("test_assetprefetch", 290)

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/AssetWatcher.hpp"
#include "core/AudioClip.hpp"
#include "core/EnvironmentBake.hpp"
#include "core/GltfLoader.hpp"
#include "core/JobSystem.hpp"

namespace Supersonic {

// Decodes a level's pictures, models and clips on workers BEFORE the level is asked for (X4, step 3), so the swap finds them in memory.
//
// What it is: a process-wide cache of DECODED assets (pixels, a parsed glTF, PCM), keyed by the key the registry that will consume it already uses, so
// no new notion of identity exists: a texture is "srgb:" or "data:" + path (TextureRegistry), a model "file:" + path (MeshRegistry), a clip its path
// (AudioEngine). An environment's two cubes (an HDRI or a probe's file, baked: core/EnvironmentBake.hpp) are keyed by path, intensity and sizes, and the
// renderer takes them where it would have baked. `TextureRegistry::Acquire`, `MeshRegistry::Acquire` and `AudioEngine::LoadClip` take a finished entry (Take*) where they used to decode,
// and on a miss, a failed decode or a cache that is switched off do exactly what they did before and log exactly what they logged. What a prefetch makes
// is never a GPU object: uploads stay on the main thread, in the registries, which is where PrewarmStep (SceneManager) bounds how many a frame does.
//
// What it is NOT: part of the simulation. Nothing here is hashed, recorded or read by a tick; the world after a load is the same whether an entry was a
// hit, a miss, slow, fast or failed (test_assetprefetch holds that, with decoders that wait, return at once and fail). It is off by default in the library
// (a game that builds the engine as a subproject changes nothing by linking it) and the app switches it on except under --hidden, --replay and
// SupersonicHeadless (`LaunchOptions::wantsPrefetch`).
//
// A FILE EDITED UNDER IT: every entry keeps the size and modification time its file had before the worker read it, and a take (and InstallReady, before it offers one) compares them with the file as it is
// now. A difference is a MISS: the entry is released and the consumer reads the file itself (InstallReady asks a worker to read it again). Only the named file is looked at, not what a model refers to
// (a .gltf's external buffers and pictures), and a change that leaves both the size and the time as they were is not seen, as with the asset watcher.
//
// Entries: Pending (a worker is on it), Ready (decoded, waiting to be taken), Failed (the decode said no; the consumer repeats it on the main thread and
// logs as it always did, so a failure is never installed and never cached against the caller's fallback) and Installed (taken; kept so the cache can say
// so). A request for a key that is Pending or Ready does nothing (deduplicated: one decode per key, and a main-thread miss for a path waits for the worker that has it in flight, so
// that the two do not decode the file twice); one for a Failed or an Installed key starts a new decode. A decode that ran twice anyway (an entry released while its worker was still on it,
// a loader that does not ask the cache, like the animation and hull caches) wastes work and nothing else: the glTF importer writes the images it extracts under cache/gltf/ to a sibling
// and renames it (core/GltfLoader.cpp, review pass finding 3), so a second loader finds a whole file or none.
//
// Not prefetched, on purpose: OBJ models, the textures a glTF refers to (the model's own sections ask the texture registry for them as they always did),
// UI images, convex hulls, materials. A prefetch is a latency tool for the loads that are measurably the cost of a level change.
//
// Threads: the map is guarded by one mutex and a worker touches only the entry it was given (a shared_ptr it keeps alive), so an entry released while its
// worker runs is finished by the worker into an orphan nobody reads. Requests and Takes are the main thread's in the engine, but they are safe from any thread.

enum class PrefetchKind : uint8_t { Texture, Mesh, Clip, Environment };

enum class PrefetchState : uint8_t { None, Pending, Ready, Failed, Installed };

const char* PrefetchKindName(PrefetchKind kind);
const char* PrefetchStateName(PrefetchState state);

// What the texture decoder hands over: 8-bit RGBA, rows top to bottom, forced to four channels exactly as TextureRegistry::Acquire asks stb_image for them.
struct DecodedImage {
    std::vector<uint8_t> rgba;
    int width{0};
    int height{0};
    int channels{0};   // the source file's, which the registry logs
    std::string error; // why a decode failed (stb_image's reason, read on the thread that failed)
};

// The decoders, replaceable by a test (a fake that sleeps on a latch, returns at once, fails or counts). Each returns whether it produced something
// to install; an exception out of one is caught and is a failed decode.
struct PrefetchDecoders {
    std::function<bool(const std::string& path, DecodedImage& out)> image;
    std::function<bool(const std::string& path, GltfLoader::Scene& out)> mesh;
    std::function<bool(const std::string& path, AudioClip& out, std::string& error)> clip;
    // An environment bake (the default is EnvironmentBake::Bake with the rows on the job system). `cancel` is set when the entry is released before it is done.
    std::function<bool(const std::string& path, float intensity, const EnvironmentBake::Sizes& sizes, const std::atomic<bool>& cancel,
                       const std::filesystem::path& cacheFolder, EnvironmentBake::Baked& out)>
        environment;
};

// What the cache says about one entry, for an installer choosing what to upload next.
struct PrefetchEntryInfo {
    PrefetchKind kind{PrefetchKind::Texture};
    std::string key;
    std::string path;
    bool srgb{false};      // textures only
    PrefetchState state{PrefetchState::None};
    uint64_t sequence{0};  // the order the requests were made in: an installer works in this order
};

// A decode that was handed over (a Take that answered true): which file it was read from, and the size and time that file had before the worker read it.
struct TakenDecode {
    PrefetchKind kind{PrefetchKind::Texture};
    std::string path;
    AssetStat read;
    bool stamped{false};   // false: the file could not be looked at before it was read
    bool overlayOnly{false};   // every request for it named it as an overlay (a lightmap): the watcher looks at it only when overlays are watched
};

class AssetPrefetch {
public:
    // The process-wide cache.
    static AssetPrefetch& Get();

    // Off until something turns it on. While off a Request returns false and starts nothing; a Take answers false; entries already made stay where they are.
    void SetEnabled(bool enabled);
    bool Enabled() const;

    // The keys, written once. TextureKey is what TextureRegistry::Acquire computes.
    static std::string TextureKey(const std::string& path, bool srgb);
    static std::string MeshKey(const std::string& path);
    static std::string ClipKey(const std::string& path);
    static std::string EnvironmentKey(const std::string& path, float intensity, const EnvironmentBake::Sizes& sizes);
    // Whether MeshRegistry reads this path with the glTF loader (".gltf" or ".glb", any case): the only models a prefetch decodes.
    static bool IsGltfPath(const std::string& path);

    // Start (or find) a decode. True when an entry for the key is now Pending or Ready (a new one, or one already there); false when the cache is off, the
    // path is empty, or a mesh path is not a glTF.
    // `overlayOnly`: the path is named as an overlay (a lightmap). It stays so only while every request for the key says it: one request that does not makes it an ordinary picture.
    bool RequestTexture(const std::string& path, bool srgb, bool overlayOnly = false);
    bool RequestMesh(const std::string& path);
    bool RequestClip(const std::string& path);
    // An environment's bake, in a job. Its release (Forget, ForgetPath, Clear, EndOfLoad) tells a running bake to stop.
    bool RequestEnvironment(const std::string& path, float intensity, const EnvironmentBake::Sizes& sizes);
    // Where the renderer keeps its bakes (VulkanRenderer::SetEnvironmentLoading's cacheFolder), so that a bake made here reads it too. Empty by default.
    void SetEnvironmentCacheFolder(const std::filesystem::path& folder);

    PrefetchState StateOf(PrefetchKind kind, const std::string& key) const;

    // Blocks until the entry is no longer Pending (a worker has finished it, well or badly); returns at once for an entry that is not there or is not Pending. The calling thread helps run
    // queued jobs while it waits. SceneManager::ApplyPending uses it so that the swap to a scene that was prepared but not finished waits for it and never defers.
    void WaitFor(PrefetchKind kind, const std::string& key);

    // Take a finished decode. A Pending entry is WAITED for (the calling thread helps run queued jobs meanwhile), so a consumer that arrives while a worker has
    // the asset never decodes it a second time. True when `out` now holds the decoded asset and the entry is Installed; false for no entry, a Failed one, one
    // already taken, a decode of a file that is no longer what it was (it is released), or a cache that is off: the caller decodes for itself, as it did before there was a cache.
    bool TakeImage(const std::string& key, DecodedImage& out);
    bool TakeMesh(const std::string& key, GltfLoader::Scene& out);
    bool TakeClip(const std::string& key, AudioClip& out);
    bool TakeEnvironment(const std::string& key, EnvironmentBake::Baked& out);

    // Told of every decode that is handed over, after the Take that hands it over, on the thread that took and outside the cache's lock. Nothing by default; ResetForTest removes it.
    using TakenHook = std::function<void(const TakenDecode&)>;
    void SetTakenHook(TakenHook hook);

    // The entries of one kind, in request order.
    std::vector<PrefetchEntryInfo> Entries(PrefetchKind kind) const;

    // Drop what is stale or unwanted. ForgetPath removes every entry, of every kind, that names the file (a hot reload invalidated it: the decode in the
    // cache is of the old bytes); Clear removes everything, a Pending entry included (its worker finishes into an orphan).
    void ForgetPath(const std::string& path);
    void Forget(PrefetchKind kind, const std::string& key);
    void Clear();

    // Called by the scene manager after a successful primary load. Entries are released two loads after they were requested, unclaimed or not: the ones
    // requested for the level just entered are still wanted (PrewarmStep installs them after the swap), and what the level before it left unclaimed (a
    // picture both levels use, decoded again for nothing) goes now. A Pending entry is dropped the same way and its worker completes into an orphan.
    void EndOfLoad();

    // Called by the scene manager when a prepared scene's own load has succeeded, for each key of its batch: the entry is stamped as requested for the load that is being entered, so it is kept
    // through that load and released at the one after. Without it a scene prepared, then another loaded, then the prepared one entered (a loading screen between two levels) would have its decodes
    // released by the very load that wanted them. No entry for the key is not an error.
    void Keep(PrefetchKind kind, const std::string& key);

    // The upload step (X4, step 4). A registry that turns a decode into something the GPU or the mixer holds is not in core, so the app hands the cache an installer per
    // kind: a function that asks that registry for the asset by its own Acquire/LoadClip, which takes the entry. InstallReady calls the installers for Ready entries in a fixed
    // order (models, then textures, then clips; each kind in request order; an environment has no installer, the renderer takes it when it asks for it) and stops after `maxInstalls` entries have actually been taken, so a frame's uploads are bounded and
    // their order among the entries that are Ready is the order of the requests. WHICH entries are Ready at a call follows the workers' speed, so what one call uploads is not the same on two
    // runs; nothing of it is in a hash or a recording. An entry whose installer did not take it (the registry already held the asset, or has no installer) stays Ready and is not
    // offered again; the consumer's own Take still finds it. A Ready entry whose file is no longer what it was is not offered: it is released and read again by a worker, to be offered by a later call.
    // Returns how many entries were installed. Counts are asserted by tests; milliseconds are not, anywhere.
    using Installer = std::function<void(const PrefetchEntryInfo&)>;
    void SetInstaller(PrefetchKind kind, Installer installer);
    size_t InstallReady(size_t maxInstalls);

    struct Counts {
        uint64_t requested{0};   // decodes started
        uint64_t deduplicated{0};// requests that found the key Pending or Ready
        uint64_t hits{0};        // takes that installed a decode
        uint64_t waited{0};      // hits that had to wait for a worker
        uint64_t misses{0};      // takes that found no entry or a failed one
        uint64_t released{0};    // entries dropped unused (EndOfLoad, ForgetPath, Clear)
        size_t pending{0};
        size_t ready{0};
        size_t failed{0};
        size_t installed{0};
    };
    Counts GetCounts() const;
    void ResetCounts();

    // Test seams. SetDecoders replaces each decoder the argument sets and keeps the others; the default decoders are stb_image, GltfLoader::Load and AudioClip::Load.
    void SetDecoders(const PrefetchDecoders& decoders);
    void ResetDecoders();

    // For tests that need the cache to look new: off, empty, default decoders, zero counts, epoch zero.
    void ResetForTest();

private:
    // One decode. The worker writes the payload and then stores `state` with release; a reader that has seen Ready (or waited on `handle`) reads the payload.
    struct Entry {
        PrefetchKind kind{PrefetchKind::Texture};
        std::string key;
        std::string path;
        bool srgb{false};
        uint64_t sequence{0};
        uint64_t epoch{0};
        bool offered{false};   // an installer has been called for it (InstallReady)
        AssetStat stamp{};     // the file before the worker read it; written by the job, read once `state` is Ready
        bool stamped{false};   // false: it could not be looked at
        bool overlayOnly{false};   // guarded by m_mutex
        std::atomic<PrefetchState> state{PrefetchState::Pending};
        JobHandle handle;
        DecodedImage image;
        GltfLoader::Scene scene;
        AudioClip clip;
        float intensity{1.0f};           // environments only
        EnvironmentBake::Sizes sizes{};  // environments only
        std::atomic<bool> cancel{false};   // set when the entry is released: an environment's bake stops
        EnvironmentBake::Baked environment;
    };

    struct MapKey {
        PrefetchKind kind;
        std::string key;
        bool operator<(const MapKey& other) const {
            return kind != other.kind ? kind < other.kind : key < other.key;
        }
    };

    // What a new entry is made from beyond its kind, key and path.
    struct Ask {
        bool srgb{false};
        bool overlayOnly{false};
        float intensity{1.0f};
        EnvironmentBake::Sizes sizes{};
    };
    bool request(PrefetchKind kind, const std::string& key, const std::string& path, const Ask& ask);
    bool requestLocked(PrefetchKind kind, const std::string& key, const std::string& path, uint64_t epoch, const Ask& ask);
    // Whether the file a Ready entry was decoded from is no longer what it was when the worker read it.
    static bool stale(const Entry& entry);
    // Finds the entry, waits for it if a worker has it, and runs `moveOut(entry)` under the lock if it is Ready.
    bool take(PrefetchKind kind, const std::string& key, const std::function<void(Entry&)>& moveOut);
    void releaseLocked(const std::map<MapKey, std::shared_ptr<Entry>>::iterator& it);

    mutable std::mutex m_mutex;
    bool m_enabled{false};
    PrefetchDecoders m_decoders;
    std::filesystem::path m_environmentCache;
    uint64_t m_sequence{0};
    uint64_t m_epoch{0};
    Counts m_counts;
    Installer m_installers[4];
    TakenHook m_takenHook;
    std::map<MapKey, std::shared_ptr<Entry>> m_entries;
};

// Watches every file a decode is taken from, from the state the decode read (AssetWatcher::WatchFrom). The asset then sits in a registry or in the audio engine while no component may name its
// path for a long time (a prepared level's assets are uploaded frames before the swap), so an edit made meanwhile would be adopted by the watcher's first look and never read again. `overlays`: also a decode asked for only as an overlay (GameManifest::assetWatchOverlays; the sweep does not watch those otherwise). `meta`: also a
// picture's `.meta` sidecar, which the registry reads just after the take. The hook holds `watcher`: remove it (SetTakenHook(nullptr)) before the watcher goes.
void WatchTakenDecodes(AssetPrefetch& cache, AssetWatcher& watcher, bool meta, bool overlays);

} // namespace Supersonic

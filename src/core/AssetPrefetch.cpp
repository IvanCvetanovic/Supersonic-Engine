#include "core/AssetPrefetch.hpp"
#include "core/AssetIO.hpp"
#include "core/ImageFile.hpp"
#include "core/AudioClipInfo.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <exception>
#include <filesystem>
#include <iterator>
#include <utility>

#include <stb_image.h>

#include "core/AssetDatabase.hpp"

namespace Supersonic {

namespace {

// ---- The default decoders: what the three consumers did inline until now, moved here so a worker can do them. ----

bool decodeImageFile(const std::string& path, DecodedImage& out) {
    int width = 0;
    int height = 0;
    int channels = 0;
    // Forced to four channels, as TextureRegistry::Acquire asks for them. stb_image's failure reason is thread-local, so it is read on the thread that failed.
    std::string why;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> decoded(ImageFile::Load(path, &width, &height, &channels, STBI_rgb_alpha, why), &stbi_image_free);
    if (!decoded || width <= 0 || height <= 0) {
        out.error = why.empty() ? "unknown" : why;
        return false;
    }
    out.width = width;
    out.height = height;
    out.channels = channels;
    out.rgba.assign(decoded.get(), decoded.get() + static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
    return true;
}

bool decodeGltfFile(const std::string& path, GltfLoader::Scene& out) {
    out = GltfLoader::Load(path);
    return out.ok;
}

bool decodeClipFile(const std::string& path, AudioClip& out, std::string& error) {
    return AudioClip::Load(path, out, error);
}

bool decodeEnvironmentFile(const std::string& path, float intensity, const EnvironmentBake::Sizes& sizes, const std::atomic<bool>& cancel,
                           const std::filesystem::path& cacheFolder, EnvironmentBake::Baked& out) {
    out = EnvironmentBake::Bake(path, intensity, sizes, /*parallel*/ true, &cancel, cacheFolder);
    return out.ok;
}

} // namespace

const char* PrefetchKindName(PrefetchKind kind) {
    switch (kind) {
        case PrefetchKind::Texture: return "texture";
        case PrefetchKind::Mesh: return "mesh";
        case PrefetchKind::Clip: return "clip";
        case PrefetchKind::Environment: return "environment";
    }
    return "?";
}

const char* PrefetchStateName(PrefetchState state) {
    switch (state) {
        case PrefetchState::None: return "none";
        case PrefetchState::Pending: return "pending";
        case PrefetchState::Ready: return "ready";
        case PrefetchState::Failed: return "failed";
        case PrefetchState::Installed: return "installed";
    }
    return "?";
}

AssetPrefetch& AssetPrefetch::Get() {
    // Never destroyed: a worker finishing during static destruction holds its own entry and touches nothing else here, and the app's JobSystem::Shutdown has
    // joined every worker before main returns, but a leaked cache costs nothing and cannot be read after it is gone.
    static AssetPrefetch* const instance = new AssetPrefetch();
    return *instance;
}

void AssetPrefetch::SetEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_enabled = enabled;
}

bool AssetPrefetch::Enabled() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_enabled;
}

std::string AssetPrefetch::TextureKey(const std::string& path, bool srgb) {
    return (srgb ? "srgb:" : "data:") + path;
}

std::string AssetPrefetch::MeshKey(const std::string& path) {
    return "file:" + path;
}

std::string AssetPrefetch::ClipKey(const std::string& path) {
    return path;
}

std::string AssetPrefetch::EnvironmentKey(const std::string& path, float intensity, const EnvironmentBake::Sizes& sizes) {
    // The intensity's bits, so that two intensities a decimal print would round together are two bakes.
    return std::to_string(std::bit_cast<uint32_t>(intensity)) + ":" + std::to_string(sizes.source) + "," + std::to_string(sizes.irradiance) + "," +
           std::to_string(sizes.prefiltered) + "," + std::to_string(sizes.levels) + ":" + path;
}

bool AssetPrefetch::IsGltfPath(const std::string& path) {
    std::string extension = std::filesystem::path(path).extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension == ".gltf" || extension == ".glb";
}

bool AssetPrefetch::RequestTexture(const std::string& path, bool srgb, bool overlayOnly) {
    if (path.empty()) return false;
    Ask ask;
    ask.srgb = srgb;
    ask.overlayOnly = overlayOnly;
    return request(PrefetchKind::Texture, TextureKey(path, srgb), path, ask);
}

bool AssetPrefetch::RequestMesh(const std::string& path) {
    if (path.empty() || !IsGltfPath(path)) return false;
    return request(PrefetchKind::Mesh, MeshKey(path), path, Ask{});
}

bool AssetPrefetch::RequestClip(const std::string& path) {
    // A name declared streamed is never decoded whole ahead of its play (HK19).
    if (path.empty() || AudioClipInfo::IsStreamed(path)) return false;
    return request(PrefetchKind::Clip, ClipKey(path), path, Ask{});
}

bool AssetPrefetch::RequestEnvironment(const std::string& path, float intensity, const EnvironmentBake::Sizes& sizes) {
    if (path.empty()) return false;
    Ask ask;
    ask.intensity = intensity;
    ask.sizes = sizes;
    return request(PrefetchKind::Environment, EnvironmentKey(path, intensity, sizes), path, ask);
}

void AssetPrefetch::SetEnvironmentCacheFolder(const std::filesystem::path& folder) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_environmentCache = folder;
}

bool AssetPrefetch::stale(const Entry& entry) {
    AssetStat now{};
    const bool there = AssetIO::Stamp(entry.path, now);
    return there != entry.stamped || (there && now != entry.stamp);
}

bool AssetPrefetch::request(PrefetchKind kind, const std::string& key, const std::string& path, const Ask& ask) {
    // The lock is held through Submit: with no worker pool the decode runs inside it (there is one thread then, and a decoder never calls back here), and
    // with one Submit returns at once. What it buys is that an entry in the map always has its handle, so a Take that finds it can wait on it.
    std::lock_guard<std::mutex> lock(m_mutex);
    return requestLocked(kind, key, path, m_epoch, ask);
}

bool AssetPrefetch::requestLocked(PrefetchKind kind, const std::string& key, const std::string& path, uint64_t epoch, const Ask& ask) {
    if (!m_enabled) return false;

    const MapKey mapKey{kind, key};
    if (const auto found = m_entries.find(mapKey); found != m_entries.end()) {
        const PrefetchState state = found->second->state.load(std::memory_order_acquire);
        if (state == PrefetchState::Pending || state == PrefetchState::Ready) {
            if (!ask.overlayOnly) found->second->overlayOnly = false;
            ++m_counts.deduplicated;
            return true;
        }
        // Failed or Installed: a new decode (a file that was not there may be now; a registry that dropped its texture wants it again).
        releaseLocked(found);
    }

    auto entry = std::make_shared<Entry>();
    entry->kind = kind;
    entry->key = key;
    entry->path = path;
    entry->srgb = ask.srgb;
    entry->intensity = ask.intensity;
    entry->sizes = ask.sizes;
    entry->sequence = ++m_sequence;
    entry->epoch = epoch;
    entry->overlayOnly = ask.overlayOnly;
    m_entries[mapKey] = entry;
    ++m_counts.requested;

    // The decoders are copied into the job: a test that swaps them while a decode is in flight changes the next request, never this one.
    const PrefetchDecoders decoders = m_decoders;
    const std::filesystem::path environmentCache = kind == PrefetchKind::Environment ? m_environmentCache : std::filesystem::path{};
    entry->handle = JobSystem::Submit([entry, decoders, environmentCache] {
        bool ok = false;
        try {
            // Before the read, so that a write during it leaves a stamp the take sees is old.
            entry->stamped = AssetIO::Stamp(entry->path, entry->stamp);
            switch (entry->kind) {
                case PrefetchKind::Texture: {
                    const auto& decode = decoders.image ? decoders.image : std::function<bool(const std::string&, DecodedImage&)>(decodeImageFile);
                    ok = decode(entry->path, entry->image);
                    break;
                }
                case PrefetchKind::Mesh: {
                    const auto& decode = decoders.mesh ? decoders.mesh : std::function<bool(const std::string&, GltfLoader::Scene&)>(decodeGltfFile);
                    ok = decode(entry->path, entry->scene);
                    break;
                }
                case PrefetchKind::Clip: {
                    std::string error;
                    const auto& decode = decoders.clip ? decoders.clip : std::function<bool(const std::string&, AudioClip&, std::string&)>(decodeClipFile);
                    ok = decode(entry->path, entry->clip, error);
                    break;
                }
                case PrefetchKind::Environment: {
                    if (decoders.environment) ok = decoders.environment(entry->path, entry->intensity, entry->sizes, entry->cancel, environmentCache, entry->environment);
                    else ok = decodeEnvironmentFile(entry->path, entry->intensity, entry->sizes, entry->cancel, environmentCache, entry->environment);
                    break;
                }
            }
        } catch (const std::exception&) {
            ok = false;
        } catch (...) {
            ok = false;
        }
        entry->state.store(ok ? PrefetchState::Ready : PrefetchState::Failed, std::memory_order_release);
    });
    return true;
}

bool AssetPrefetch::take(PrefetchKind kind, const std::string& key, const std::function<void(Entry&)>& moveOut) {
    std::shared_ptr<Entry> entry;
    JobHandle handle;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_enabled) return false;   // not a miss: a cache that is off was never asked
        const auto found = m_entries.find(MapKey{kind, key});
        if (found == m_entries.end()) {
            ++m_counts.misses;
            return false;
        }
        entry = found->second;
        handle = entry->handle;
    }

    bool waited = false;
    if (entry->state.load(std::memory_order_acquire) == PrefetchState::Pending) {
        // The decoder has this one. Waiting on its own job (and running others while it does) is what keeps a main-thread consumer from decoding the same
        // file again (the extraction of a glTF's embedded images is atomic either way, so what this saves is the decode and the write).
        waited = true;
        handle.Wait();
    }

    TakenHook hook;
    TakenDecode taken;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        PrefetchState state = entry->state.load(std::memory_order_acquire);
        if (state == PrefetchState::Pending && handle.IsDone()) {
            // The job ended without reaching its store (it cannot, today: the decoder's exceptions are caught inside it). Never leave an entry Pending for ever.
            entry->state.store(PrefetchState::Failed, std::memory_order_release);
            state = PrefetchState::Failed;
        }
        if (state != PrefetchState::Ready) {
            ++m_counts.misses;
            return false;
        }
        if (stale(*entry)) {
            // The file was written since the worker read it: the decode is of bytes that are gone. Released, and the caller reads the file.
            if (const auto found = m_entries.find(MapKey{kind, key}); found != m_entries.end() && found->second == entry) releaseLocked(found);
            ++m_counts.misses;
            return false;
        }
        moveOut(*entry);
        entry->state.store(PrefetchState::Installed, std::memory_order_release);
        ++m_counts.hits;
        if (waited) ++m_counts.waited;
        hook = m_takenHook;
        if (hook) taken = TakenDecode{kind, entry->path, entry->stamp, entry->stamped, entry->overlayOnly};
    }
    // Outside the lock: the hook is the caller's and may take or request in turn.
    if (hook) hook(taken);
    return true;
}

bool AssetPrefetch::TakeImage(const std::string& key, DecodedImage& out) {
    return take(PrefetchKind::Texture, key, [&out](Entry& entry) { out = std::move(entry.image); entry.image = DecodedImage{}; });
}

bool AssetPrefetch::TakeMesh(const std::string& key, GltfLoader::Scene& out) {
    return take(PrefetchKind::Mesh, key, [&out](Entry& entry) { out = std::move(entry.scene); entry.scene = GltfLoader::Scene{}; });
}

bool AssetPrefetch::TakeClip(const std::string& key, AudioClip& out) {
    return take(PrefetchKind::Clip, key, [&out](Entry& entry) { out = std::move(entry.clip); entry.clip = AudioClip{}; });
}

bool AssetPrefetch::TakeEnvironment(const std::string& key, EnvironmentBake::Baked& out) {
    return take(PrefetchKind::Environment, key, [&out](Entry& entry) { out = std::move(entry.environment); entry.environment = EnvironmentBake::Baked{}; });
}

PrefetchState AssetPrefetch::StateOf(PrefetchKind kind, const std::string& key) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto found = m_entries.find(MapKey{kind, key});
    return found == m_entries.end() ? PrefetchState::None : found->second->state.load(std::memory_order_acquire);
}

void AssetPrefetch::WaitFor(PrefetchKind kind, const std::string& key) {
    JobHandle handle;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto found = m_entries.find(MapKey{kind, key});
        if (found == m_entries.end() || found->second->state.load(std::memory_order_acquire) != PrefetchState::Pending) return;
        handle = found->second->handle;
    }
    handle.Wait();
}

std::vector<PrefetchEntryInfo> AssetPrefetch::Entries(PrefetchKind kind) const {
    std::vector<PrefetchEntryInfo> result;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const auto& [mapKey, entry] : m_entries) {
            if (mapKey.kind != kind) continue;
            PrefetchEntryInfo info;
            info.kind = entry->kind;
            info.key = entry->key;
            info.path = entry->path;
            info.srgb = entry->srgb;
            info.state = entry->state.load(std::memory_order_acquire);
            info.sequence = entry->sequence;
            result.push_back(std::move(info));
        }
    }
    std::sort(result.begin(), result.end(), [](const PrefetchEntryInfo& a, const PrefetchEntryInfo& b) { return a.sequence < b.sequence; });
    return result;
}

void AssetPrefetch::releaseLocked(const std::map<MapKey, std::shared_ptr<Entry>>::iterator& it) {
    const PrefetchState state = it->second->state.load(std::memory_order_acquire);
    if (state != PrefetchState::Installed) ++m_counts.released;   // an installed entry was used: dropping it is housekeeping, not waste
    it->second->cancel.store(true);   // a bake nobody will take stops; the other decoders do not read it
    m_entries.erase(it);
}

void AssetPrefetch::ForgetPath(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto it = m_entries.begin(); it != m_entries.end();) {
        if (it->second->path == path) {
            auto next = std::next(it);
            releaseLocked(it);
            it = next;
        } else {
            ++it;
        }
    }
}

void AssetPrefetch::Forget(PrefetchKind kind, const std::string& key) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (const auto found = m_entries.find(MapKey{kind, key}); found != m_entries.end()) releaseLocked(found);
}

void AssetPrefetch::Clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    while (!m_entries.empty()) releaseLocked(m_entries.begin());
}

void AssetPrefetch::EndOfLoad() {
    std::lock_guard<std::mutex> lock(m_mutex);
    ++m_epoch;
    for (auto it = m_entries.begin(); it != m_entries.end();) {
        // Requested before the load that has just finished began, and not in the one before it: two loads old.
        if (it->second->epoch + 1 < m_epoch) {
            auto next = std::next(it);
            releaseLocked(it);
            it = next;
        } else {
            ++it;
        }
    }
}

void AssetPrefetch::Keep(PrefetchKind kind, const std::string& key) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto found = m_entries.find(MapKey{kind, key});
    if (found != m_entries.end()) found->second->epoch = m_epoch;
}

void AssetPrefetch::SetTakenHook(TakenHook hook) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_takenHook = std::move(hook);
}

void WatchTakenDecodes(AssetPrefetch& cache, AssetWatcher& watcher, bool meta, bool overlays) {
    cache.SetTakenHook([&watcher, meta, overlays](const TakenDecode& taken) {
        if (taken.overlayOnly && !overlays) return;   // the sweep does not watch it either
        // A mounted decode's stamp is the mount's (HU12) and the watcher looks at the disk, where a loose file of the same name is not what was read: start from the
        // disk as it is, as the sweep does.
        if (AssetIO::Mounted(taken.path)) watcher.Watch(taken.path);
        else watcher.WatchFrom(taken.path, taken.read, taken.stamped);
        // The sidecar is read by the registry just after this, so its state now is what the upload is made from.
        if (meta && taken.kind == PrefetchKind::Texture) watcher.Watch(AssetDatabase::MetaPathFor(taken.path));
    });
}

void AssetPrefetch::SetInstaller(PrefetchKind kind, Installer installer) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_installers[static_cast<size_t>(kind)] = std::move(installer);
}

size_t AssetPrefetch::InstallReady(size_t maxInstalls) {
    // The fixed order of a kind's uploads is the order of the requests; models before textures before clips because a model's sections ask for their pictures
    // when they are first drawn and a picture is the larger upload.
    static constexpr PrefetchKind kOrder[3] = {PrefetchKind::Mesh, PrefetchKind::Texture, PrefetchKind::Clip};
    size_t installed = 0;
    for (const PrefetchKind kind : kOrder) {
        if (installed >= maxInstalls) break;
        Installer installer;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            installer = m_installers[static_cast<size_t>(kind)];
        }
        if (!installer) continue;
        for (const PrefetchEntryInfo& info : Entries(kind)) {
            if (installed >= maxInstalls) break;
            if (info.state != PrefetchState::Ready) continue;
            std::shared_ptr<Entry> entry;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                const auto found = m_entries.find(MapKey{kind, info.key});
                if (found == m_entries.end() || found->second->offered) continue;
                // The state first: a decode that is still running (the entry was replaced since the list was made) is writing its stamp, and the installer's Take waits for it.
                if (found->second->state.load(std::memory_order_acquire) == PrefetchState::Ready && stale(*found->second)) {
                    // Not uploaded: read again, to be offered by a later call, and kept as long as the request it replaces would have been.
                    const uint64_t epoch = found->second->epoch;
                    Ask ask;
                    ask.srgb = info.srgb;
                    ask.overlayOnly = found->second->overlayOnly;
                    releaseLocked(found);
                    requestLocked(kind, info.key, info.path, epoch, ask);
                    continue;
                }
                found->second->offered = true;
                entry = found->second;
            }
            // Called without the lock: the installer asks a registry, which Takes (and locks) in its own time.
            installer(info);
            if (entry->state.load(std::memory_order_acquire) == PrefetchState::Installed) ++installed;
        }
    }
    return installed;
}

AssetPrefetch::Counts AssetPrefetch::GetCounts() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    Counts counts = m_counts;
    counts.pending = counts.ready = counts.failed = counts.installed = 0;
    for (const auto& [mapKey, entry] : m_entries) {
        switch (entry->state.load(std::memory_order_acquire)) {
            case PrefetchState::Pending: ++counts.pending; break;
            case PrefetchState::Ready: ++counts.ready; break;
            case PrefetchState::Failed: ++counts.failed; break;
            case PrefetchState::Installed: ++counts.installed; break;
            case PrefetchState::None: break;
        }
    }
    return counts;
}

void AssetPrefetch::ResetCounts() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_counts = Counts{};
}

void AssetPrefetch::SetDecoders(const PrefetchDecoders& decoders) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (decoders.image) m_decoders.image = decoders.image;
    if (decoders.mesh) m_decoders.mesh = decoders.mesh;
    if (decoders.clip) m_decoders.clip = decoders.clip;
    if (decoders.environment) m_decoders.environment = decoders.environment;
}

void AssetPrefetch::ResetDecoders() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_decoders = PrefetchDecoders{};
}

void AssetPrefetch::ResetForTest() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_enabled = false;
    m_decoders = PrefetchDecoders{};
    for (Installer& installer : m_installers) installer = nullptr;
    m_takenHook = nullptr;
    m_environmentCache.clear();
    for (const auto& [mapKey, entry] : m_entries) entry->cancel.store(true);
    m_entries.clear();
    m_sequence = 0;
    m_epoch = 0;
    m_counts = Counts{};
}

} // namespace Supersonic

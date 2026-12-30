#include "core/SceneManager.hpp"

#include "core/Activation.hpp"
#include "core/AssetDatabase.hpp"
#include "core/AssetPrefetch.hpp"
#include "core/AssetRefs.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EnvironmentBake.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/Log.hpp"
#include "core/RenderSettings.hpp"
#include "core/RuntimeState.hpp"
#include "core/ShaderNumbers.hpp"
#include "core/TickScope.hpp"

#include <algorithm>
#include <filesystem>
#include <set>
#include <utility>

namespace Supersonic {

namespace {

// The key a batch is kept under: the path with its separators and "." and ".." folded, lexically (the file is not looked at, and a path with no such thing in it is unchanged). "./a.scene" and
// "a.scene" are one scene, and so are "levels\\a.scene" and "levels/a.scene" on Windows, which is where a game that builds its paths with std::filesystem meets the other spelling.
std::string batchKey(const std::string& path) {
    return std::filesystem::path(path).lexically_normal().generic_string();
}

// The SceneGeneration the registry is at now (0 where no scene was ever loaded into it).
uint64_t generationNow(const entt::registry& registry) {
    const SceneGeneration* generation = registry.ctx().find<const SceneGeneration>();
    return generation != nullptr ? generation->value : 0;
}

} // namespace

// Step 1 of S19: what the load that just applied was, left where a layer told of the replacement can read it. The caller has already
// bumped SceneGeneration (the loader does), so the generation here is the one this load produced.
void SceneManager::publishLoad(entt::registry& registry, const std::string& from, const std::string& to, LoadMode mode, bool isNew,
                               const SerializationResult& result, const std::string* slot) {
    SceneLoadInfo info;
    info.from = from;
    info.to = to;
    info.mode = mode;
    info.isNew = isNew;
    info.isRestore = slot != nullptr;
    if (slot != nullptr) info.slot = *slot;
    info.generation = generationNow(registry);
    info.message = result.message;
    registry.ctx().insert_or_assign<SceneLoadInfo>(std::move(info));
}

SerializationResult SceneManager::Save(entt::registry& registry) {
    const auto result = SceneSerializer::Serialize(registry, m_currentPath);
    // Only a successful write clears the flag. A failed save that reported the
    // scene clean would lose the work at the next Open without a warning.
    if (result.ok) {
        m_dirty = false;
        if (m_savedHook) m_savedHook(m_currentPath);
    }
    return result;
}

SerializationResult SceneManager::SaveAs(entt::registry& registry, const std::string& path) {
    const auto result = SceneSerializer::Serialize(registry, path);
    if (result.ok) {
        m_currentPath = path;
        m_dirty = false;
        if (m_savedHook) m_savedHook(path);
    }
    return result;
}

void SceneManager::RequestLoad(const std::string& path, LoadMode mode) {
    m_pendingRestore.reset();
    m_pendingLoad = true;
    m_pendingNew = false;
    m_pendingPath = path;
    m_pendingMode = mode;
}

void SceneManager::RequestRestore(Json::Value snapshot, const std::string& label, const std::string& scene, std::shared_ptr<const RuntimeState::Block> runtime) {
    m_pendingLoad = false;
    m_pendingNew = false;
    m_pendingPath.clear();
    m_pendingMode = LoadMode::Replace;
    m_pendingRestore = std::make_shared<PendingRestore>(PendingRestore{std::move(snapshot), label, scene, std::move(runtime)});
}

void SceneManager::RequestNew() {
    m_pendingRestore.reset();
    m_pendingNew = true;
    m_pendingLoad = false;
    m_pendingPath.clear();
    m_pendingMode = LoadMode::Replace;
}

void SceneManager::RequestAdditive(const std::string& path, SceneId id) {
    m_pendingOperations.push_back(PendingOperation{false, id, path});
}

void SceneManager::RequestUnload(SceneId id) {
    m_pendingOperations.push_back(PendingOperation{true, id, std::string{}});
}

size_t SceneManager::PrewarmStep(size_t maxUploads) {
    return AssetPrefetch::Get().InstallReady(maxUploads);
}

SceneManager::~SceneManager() {
    // A scene still being prepared when the manager goes (the app's shutdown, a test's end): its decodes are forgotten, and a worker still inside a decoder finishes into an entry nobody
    // holds. Collected first, because forgetBatch edits the map.
    std::vector<std::string> paths;
    for (const auto& [path, batch] : m_prepared) paths.push_back(path);
    for (const std::string& path : paths) forgetBatch(path);
}

SerializationResult SceneManager::Prepare(const std::string& path) {
    const std::string key = batchKey(path);
    // A batch that still holds all its decodes is prepared and this does nothing. One that lost some (two other loads went by, or a changed file dropped one) is asked for again: what is left of
    // it is found in the cache and not decoded twice, and what is gone is decoded again.
    if (const auto found = m_prepared.find(key); found != m_prepared.end() && measure(found->second).lost == 0) return { true, "'" + path + "' is already prepared." };

    // The real loader, into a registry of its own and under a quiet load context (core/AssetDatabase.hpp): the asset database's counts and its warnings about identities that do not
    // resolve belong to the load that is real, and this one is a rehearsal of it. Anything else the loader says (a clamped solver setting) it says again when the scene is loaded.
    entt::registry staging;
    SerializationResult parsed;
    {
        AssetDatabase::ScopedLoadContext rehearsal(true);
        parsed = SceneSerializer::Deserialize(staging, path);
    }
    if (!parsed.ok) return parsed;   // prepares nothing, and LastLoadFailed is the primary scene's loads' answer, not this one's

    // Whether a colour picture is read as sRGB is a setting of the scene (RenderSettings::SceneEncoding), which is the other half of the registry's key.
    const RenderSettings* settings = staging.ctx().find<RenderSettings>();
    const bool decodeColour = settings == nullptr || settings->decodesColourTextures();

    AssetPrefetch& cache = AssetPrefetch::Get();
    PreparedBatch batch;
    std::set<std::pair<int, std::string>> seen;
    const auto note = [&](PrefetchKind kind, const std::string& assetKey, bool asked) {
        if (asked && seen.insert({static_cast<int>(kind), assetKey}).second) batch.entries.push_back({static_cast<int>(kind), assetKey});
    };
    for (const CollectedAssetRef& ref : AssetRefs::Collect(staging, {.bulk = true, .derived = true})) {
        if (ref.row == nullptr || ref.path.empty()) continue;
        switch (ref.row->kind) {
            case AssetKind::Mesh:
                note(PrefetchKind::Mesh, AssetPrefetch::MeshKey(ref.path), cache.RequestMesh(ref.path));
                break;
            case AssetKind::Texture: {
                const bool srgb = ref.row->space != TextureSpace::Data && decodeColour;
                note(PrefetchKind::Texture, AssetPrefetch::TextureKey(ref.path, srgb), cache.RequestTexture(ref.path, srgb, ref.row->tier == AssetTier::Bulk));
                break;
            }
            case AssetKind::Audio:
                note(PrefetchKind::Clip, AssetPrefetch::ClipKey(ref.path), cache.RequestClip(ref.path));
                break;
            default:
                break;   // hulls, heightmaps, UI pictures, materials and cues are not decoded ahead (core/AssetPrefetch.hpp); environments are asked for below
        }
    }
    // The environments, after everything else: a bake is seconds of work and the pictures and models are what a swap stalls on. The scene's sky, and the probes
    // the renderer will give a slot, chosen as VulkanRenderer::claimProbeSlots chooses them (the first that are on and name a file).
    const auto bake = [&](const std::string& file, float intensity) {
        const float held = ShaderNumbers::Colour(intensity);   // as VulkanRenderer::askEnvironmentSlot holds it, or the bake is never taken
        note(PrefetchKind::Environment, AssetPrefetch::EnvironmentKey(file, held, EnvironmentBake::kProbeSizes),
             cache.RequestEnvironment(file, held, EnvironmentBake::kProbeSizes));
    };
    if (const EnvironmentSettings* environment = staging.ctx().find<EnvironmentSettings>(); environment != nullptr && !environment->hdriPath.empty()) {
        bake(environment->hdriPath, environment->intensity);
    }
    uint32_t probes = 0;
    for (const entt::entity entity : staging.view<ReflectionProbeComponent, TransformComponent>()) {
        const ReflectionProbeComponent& probe = staging.get<ReflectionProbeComponent>(entity);
        if (probes >= EnvironmentBake::kProbeSlots || probe.hdriPath.empty() || !Activation::IsActive(staging, entity)) continue;
        ++probes;
        bake(probe.hdriPath, probe.intensity);
    }
    const size_t asked = batch.entries.size();
    m_prepared[key] = std::move(batch);
    return { true, "Preparing " + path + ": " + std::to_string(asked) + " decode(s) asked for." };
}

void SceneManager::waitForBatch(const std::string& path) const {
    const auto found = m_prepared.find(batchKey(path));
    if (found == m_prepared.end()) return;
    AssetPrefetch& cache = AssetPrefetch::Get();
    for (const PreparedEntry& entry : found->second.entries) {
        // A bake is the picture's alone and takes seconds: the swap goes ahead, and the renderer keeps the cubes it has until the bake is ready.
        if (static_cast<PrefetchKind>(entry.kind) == PrefetchKind::Environment) continue;
        cache.WaitFor(PrefetchKind(entry.kind), entry.key);
    }
}

void SceneManager::forgetBatch(const std::string& path) {
    const auto found = m_prepared.find(batchKey(path));
    if (found == m_prepared.end()) return;
    PreparedBatch batch = std::move(found->second);
    m_prepared.erase(found);
    // What no other batch asked for as well. (The cache keeps one entry per key however many scenes name it.)
    AssetPrefetch& cache = AssetPrefetch::Get();
    for (const PreparedEntry& entry : batch.entries) {
        bool shared = false;
        for (const auto& [otherPath, other] : m_prepared) {
            for (const PreparedEntry& candidate : other.entries) shared = shared || (candidate.kind == entry.kind && candidate.key == entry.key);
        }
        if (!shared) cache.Forget(static_cast<PrefetchKind>(entry.kind), entry.key);
    }
}

void SceneManager::forgetBatchKeepingDecodes(const std::string& path) {
    const auto found = m_prepared.find(batchKey(path));
    if (found == m_prepared.end()) return;
    // The decodes outlive the batch: they are the registries' to take after the swap, so they are stamped as wanted by THIS load (AssetPrefetch::Keep) before the manager lets go of the list.
    AssetPrefetch& cache = AssetPrefetch::Get();
    for (const PreparedEntry& entry : found->second.entries) cache.Keep(static_cast<PrefetchKind>(entry.kind), entry.key);
    m_prepared.erase(found);
}

void SceneManager::Unprepare(const std::string& path) {
    forgetBatch(path);
}

bool SceneManager::IsPrepared(const std::string& path) const {
    const PrepareProgress progress = Progress(path);
    // A decode that was released is `lost`, and not `done` (measure): done == total holds only when every one of them is held, ready, installed or failed, so no separate test of `lost`.
    return progress.available && progress.known && progress.done == progress.total;
}

SceneManager::PrepareProgress SceneManager::measure(const PreparedBatch& batch) const {
    PrepareProgress progress;
    AssetPrefetch& cache = AssetPrefetch::Get();
    progress.total = batch.entries.size();
    for (const PreparedEntry& entry : batch.entries) {
        switch (cache.StateOf(static_cast<PrefetchKind>(entry.kind), entry.key)) {
            case PrefetchState::Pending: break;   // a worker is on it: neither done nor lost
            case PrefetchState::None: ++progress.lost; break;   // released (two loads old, or its file changed): nothing there to take, which is not the same as finished
            case PrefetchState::Failed: ++progress.done; ++progress.failed; break;
            case PrefetchState::Ready:
            case PrefetchState::Installed: ++progress.done; break;
        }
    }
    return progress;
}

SceneManager::PrepareProgress SceneManager::Progress(const std::string& path) const {
    PrepareProgress progress;
    if (TickScope::Active()) {
        if (!m_saidProgressIsUnavailable) {
            m_saidProgressIsUnavailable = true;
            SUPERSONIC_LOG_WARN("SceneManager") << "Progress and IsPrepared were asked inside a tick and answer 'unavailable': what they say moves with the speed of a worker, and the simulation "
                                                   "must not. Ask from the code that draws the loading screen, outside the tick. (Said once.)" << std::endl;
        }
        return progress;
    }
    const auto found = m_prepared.find(batchKey(path));
    if (found == m_prepared.end()) {
        progress.available = true;
        return progress;
    }
    progress = measure(found->second);
    progress.available = true;
    progress.known = true;
    return progress;
}

bool SceneManager::ApplyPendingOperation(entt::registry& registry, SceneOperationResult& outResult) {
    if (m_pendingOperations.empty()) return false;

    // Every unload before any additive load, each group in the order it was asked: "unload scene 1, load this as scene 1" is one reload whichever was asked first.
    auto next = std::find_if(m_pendingOperations.begin(), m_pendingOperations.end(), [](const PendingOperation& operation) { return operation.unload; });
    if (next == m_pendingOperations.end()) next = m_pendingOperations.begin();
    const PendingOperation operation = *next;
    m_pendingOperations.erase(next);

    outResult = SceneOperationResult{};
    outResult.id = operation.id;
    if (operation.unload) {
        outResult.kind = SceneOperation::Kind::Unload;
        outResult.result = SceneMembership::Unload(registry, operation.id);
    } else {
        outResult.kind = SceneOperation::Kind::Additive;
        waitForBatch(operation.path);   // a scene prepared and not finished is waited for here, never deferred (Prepare)
        outResult.result = SceneSerializer::DeserializeAdditive(registry, operation.path, operation.id);
        if (outResult.result.ok) forgetBatchKeepingDecodes(operation.path);
    }
    m_lastOperationFailed = !outResult.result.ok;
    m_lastOperationMessage = outResult.result.message;
    return true;
}

bool SceneManager::ApplyPending(entt::registry& registry, SerializationResult& outResult) {
    m_restoredRuntime.reset();
    if (m_pendingRestore != nullptr) {
        const std::shared_ptr<PendingRestore> restore = std::move(m_pendingRestore);
        m_pendingRestore.reset();
        // The same loader a snapshot restore uses, from a tree already parsed and migrated: it validates before it touches the registry, so a refusal destroys nothing, and it puts the
        // physics, environment and rendering settings and the globals back (the slot's Globals, or none, which empties the store).
        outResult = SceneSerializer::DeserializeSnapshot(registry, restore->snapshot, true, restore->label, restore->runtime.get());
        m_lastLoadFailed = !outResult.ok;
        m_lastLoadMessage = outResult.message;
        if (outResult.ok) {
            const std::string left = m_currentPath;
            if (!restore->scene.empty()) m_currentPath = restore->scene;
            // The world is a slot's and not what the open scene's file holds: unsaved against it.
            m_dirty = true;
            publishLoad(registry, left, m_currentPath, LoadMode::Replace, false, outResult, &restore->label);
            // A checkpoint's running state, after the load is published (the driver's half follows, TakeRestoredRuntime).
            if (restore->runtime != nullptr) {
                RuntimeState::ApplyRegistry(registry, *restore->runtime);
                m_restoredRuntime = restore->runtime;
            }
            AssetPrefetch::Get().EndOfLoad();   // a restored slot is a primary load as far as the decode cache goes (merge of S20 and X4): what the level before it left unclaimed goes now
        }
        return true;
    }

    if (m_pendingNew) {
        m_pendingNew = false;
        // An EMPTY SCENE, loaded, rather than a cleared registry. registry.clear()
        // leaves the context alone, so a new scene kept the previous scene's
        // gravity, ground plane, fog and environment - and saved them, as its
        // own. The serializer's own comment says a load must assign every
        // world setting; this goes through it, with nothing to assign from.
        const SerializationResult cleared =
            SceneSerializer::DeserializeFromString(registry, "{\"Entities\": []}", false);
        if (!cleared.ok) {
            // Not reached while the loader parses an empty list (the string is a constant), but a registry cleared by hand has no scenes either: the record of them goes with the entities,
            // as a Replace load's does (SceneSerializer), or the next additive load would be refused for an id its dead members hold.
            registry.clear();
            SceneMembership::ForgetAll(registry);
        }
        const std::string left = m_currentPath;
        m_currentPath = kDefaultScene;
        m_dirty = false;
        outResult = { true, "New scene." };
        m_lastLoadFailed = false;
        m_lastLoadMessage = outResult.message;
        publishLoad(registry, left, m_currentPath, LoadMode::Replace, true, outResult, nullptr);
        AssetPrefetch::Get().EndOfLoad();   // what the level before this one left unclaimed in the decode cache goes now (core/AssetPrefetch.hpp)
        return true;
    }

    if (!m_pendingLoad) return false;

    m_pendingLoad = false;
    const std::string path = m_pendingPath;
    const LoadMode mode = m_pendingMode;
    m_pendingPath.clear();
    m_pendingMode = LoadMode::Replace;

    waitForBatch(path);   // a scene prepared and not finished is waited for here, never deferred: the swap's tick is the request's (Prepare)
    outResult = SceneSerializer::Deserialize(registry, path, mode);

    // Only adopt the path on success. Deserialize is deliberately
    // non-destructive - it parses before it touches the registry - so a failed
    // load leaves the previous scene open, and the name has to agree with that
    // rather than pointing at a file that was never loaded.
    m_lastLoadFailed = !outResult.ok;
    m_lastLoadMessage = outResult.message;
    if (outResult.ok) {
        const std::string left = m_currentPath;
        m_currentPath = path;
        m_dirty = false;
        publishLoad(registry, left, m_currentPath, mode, false, outResult, nullptr);
        forgetBatchKeepingDecodes(path);   // the batch is spent; its decodes are the registries' to take after the swap, and age out two loads on
        AssetPrefetch::Get().EndOfLoad();
    }
    return true;
}

} // namespace Supersonic

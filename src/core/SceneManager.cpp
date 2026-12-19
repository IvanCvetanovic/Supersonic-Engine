#include "core/SceneManager.hpp"

#include "core/EntityIds.hpp"

namespace Supersonic {

namespace {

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

void SceneManager::RequestRestore(Json::Value snapshot, const std::string& label, const std::string& scene) {
    m_pendingLoad = false;
    m_pendingNew = false;
    m_pendingPath.clear();
    m_pendingMode = LoadMode::Replace;
    m_pendingRestore = std::make_shared<PendingRestore>(PendingRestore{std::move(snapshot), label, scene});
}

void SceneManager::RequestNew() {
    m_pendingRestore.reset();
    m_pendingNew = true;
    m_pendingLoad = false;
    m_pendingPath.clear();
    m_pendingMode = LoadMode::Replace;
}

bool SceneManager::ApplyPending(entt::registry& registry, SerializationResult& outResult) {
    if (m_pendingRestore != nullptr) {
        const std::shared_ptr<PendingRestore> restore = std::move(m_pendingRestore);
        m_pendingRestore.reset();
        // The same loader a snapshot restore uses, from a tree already parsed and migrated: it validates before it touches the registry, so a refusal destroys nothing, and it puts the
        // physics, environment and rendering settings and the globals back (the slot's Globals, or none, which empties the store).
        outResult = SceneSerializer::DeserializeSnapshot(registry, restore->snapshot, true, restore->label);
        m_lastLoadFailed = !outResult.ok;
        m_lastLoadMessage = outResult.message;
        if (outResult.ok) {
            const std::string left = m_currentPath;
            if (!restore->scene.empty()) m_currentPath = restore->scene;
            // The world is a slot's and not what the open scene's file holds: unsaved against it.
            m_dirty = true;
            publishLoad(registry, left, m_currentPath, LoadMode::Replace, false, outResult, &restore->label);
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
        if (!cleared.ok) registry.clear();
        const std::string left = m_currentPath;
        m_currentPath = kDefaultScene;
        m_dirty = false;
        outResult = { true, "New scene." };
        m_lastLoadFailed = false;
        m_lastLoadMessage = outResult.message;
        publishLoad(registry, left, m_currentPath, LoadMode::Replace, true, outResult, nullptr);
        return true;
    }

    if (!m_pendingLoad) return false;

    m_pendingLoad = false;
    const std::string path = m_pendingPath;
    const LoadMode mode = m_pendingMode;
    m_pendingPath.clear();
    m_pendingMode = LoadMode::Replace;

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
    }
    return true;
}

} // namespace Supersonic

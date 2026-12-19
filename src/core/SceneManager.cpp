#include "core/SceneManager.hpp"

#include "core/EntityIds.hpp"

#include <algorithm>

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
                               const SerializationResult& result) {
    SceneLoadInfo info;
    info.from = from;
    info.to = to;
    info.mode = mode;
    info.isNew = isNew;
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
    m_pendingLoad = true;
    m_pendingNew = false;
    m_pendingPath = path;
    m_pendingMode = mode;
}

void SceneManager::RequestNew() {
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
        outResult.result = SceneSerializer::DeserializeAdditive(registry, operation.path, operation.id);
    }
    m_lastOperationFailed = !outResult.result.ok;
    m_lastOperationMessage = outResult.result.message;
    return true;
}

bool SceneManager::ApplyPending(entt::registry& registry, SerializationResult& outResult) {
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
        publishLoad(registry, left, m_currentPath, LoadMode::Replace, true, outResult);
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
        publishLoad(registry, left, m_currentPath, mode, false, outResult);
    }
    return true;
}

} // namespace Supersonic

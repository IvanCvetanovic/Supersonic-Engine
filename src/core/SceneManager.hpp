#pragma once

#include <functional>
#include <string>
#include <vector>

#include <entt/entt.hpp>

#include "core/SceneLoadInfo.hpp"
#include "core/SceneMembership.hpp"
#include "core/SceneSerializer.hpp"

namespace Supersonic {

// Which scene is open, and whether it has unsaved changes.
//
// Nothing owned this. `kScenePath` was a constexpr in EditorLayer.cpp and it
// was the only argument Save, Open and both keyboard shortcuts ever passed, so
// the engine had exactly one scene by construction: a .scene file in the
// content browser got an icon and no behaviour, "Save As" did not exist, and
// GamePackager wrote that same literal into every manifest it produced -
// meaning "package the current scene" shipped whatever was last written to
// MainScene.scene regardless of what was actually open.
//
// Loading is DEFERRED rather than immediate. A load clears and refills the
// registry, and the editor asks for one from inside its own UI build, while
// panels are iterating views over that registry. Doing it there invalidates
// what the caller is walking. RequestLoad records the wish; ApplyPending
// performs it at a point in the frame where nothing is mid-iteration.
class SceneManager {
public:
    static constexpr const char* kDefaultScene = "assets/scenes/MainScene.scene";

    const std::string& CurrentPath() const { return m_currentPath; }
    bool IsDirty() const { return m_dirty; }

    // Set by whatever mutates the scene. Kept as a plain flag rather than
    // inferred from the registry: EnTT's on_update sinks never fire for this
    // codebase, which mutates through registry.get<T>() references.
    void MarkDirty() { m_dirty = true; }

    // Records a scene that something else opened, without going through the
    // deferred path. Startup is the one place this is right: the app
    // deserializes the manifest's scene (or --scene) directly, before there is
    // a frame to defer into, and without this the manager would still be
    // naming the default scene - so "Save" would write the open scene over
    // MainScene.scene, and packaging would ship the wrong level.
    //
    // Deliberately does NOT clear a queued load. Nothing can have queued one
    // this early, but the first draft cleared them anyway "because nothing can
    // be pending", which would have turned a request made before the first
    // frame into a silent no-op the moment that stopped being true. Recording
    // which scene is open and discarding a request to open a different one are
    // unrelated jobs, and only the first is this one.
    void AdoptLoaded(const std::string& path) {
        m_currentPath = path;
        m_dirty = false;
    }

    // Told the path of every scene file this manager WROTE (Save and SaveAs, once the write succeeded), so that whatever watches files for changes can
    // say the write was the engine's own (S31: the editor watches the open scene, and a save is not somebody else's edit to be reloaded over the
    // editor's own undo history). Unset, nothing is told.
    using SavedHook = std::function<void(const std::string& path)>;
    void SetSavedHook(SavedHook hook) { m_savedHook = std::move(hook); }

    SerializationResult Save(entt::registry& registry);
    SerializationResult SaveAs(entt::registry& registry, const std::string& path);

    // Queues a load. Nothing happens to the registry until ApplyPending runs.
    //
    // `mode` is what the load does to the entities already there (core/SceneLoadInfo.hpp): Replace, the default and every load there ever
    // was, clears them; Switch keeps the entities that carry PersistOnLoadComponent (and what hangs from them) and destroys the rest.
    void RequestLoad(const std::string& path, LoadMode mode = LoadMode::Replace);
    void RequestNew();

    // ADDITIVE SCENES (card X4, core/SceneMembership.hpp). RequestAdditive queues the load of `path` BESIDE the open scene, as scene `id` (1 and up; 0 is the primary scene's); RequestUnload
    // queues the removal of the entities of scene `id`. Both wait for ApplyPendingOperation, as a load waits for ApplyPending. A request is not checked here: a scene id that is already
    // loaded, one that is not, an id of 0 and a file that does not load are each refused when the request is applied, with a sentence, and change nothing.
    void RequestAdditive(const std::string& path, SceneId id);
    void RequestUnload(SceneId id);

    // True while a load, a New scene, an additive load or an unload is queued: it is what ends a tick (the `load-break` step) so that none of them is applied in the middle of one.
    bool HasPending() const { return m_pendingLoad || m_pendingNew || !m_pendingOperations.empty(); }

    // Applies ONE queued additive load or unload and reports it; false when none is queued. The order is fixed whatever order they were asked in: every unload, then every additive load,
    // each group in request order, so that "unload 2, then load b as 2" is one reload in either order. The caller (SimulationDriver::ApplyPendingSceneLoad) runs ApplyPending first,
    // so a Replace or a Switch that was queued in the same frame has emptied the additive scenes before these run, and then calls this until it says false.
    bool ApplyPendingOperation(entt::registry& registry, SceneOperationResult& outResult);

    // Whether the last additive load or unload that was APPLIED was refused or failed, and its message. False before any was applied and after a success. Not the answer of
    // LastLoadFailed, which belongs to the primary scene's loads and is what a script's loadScene reads.
    bool LastOperationFailed() const { return m_lastOperationFailed; }
    const std::string& LastOperationMessage() const { return m_lastOperationMessage; }

    // Performs a queued load or new-scene, and reports what happened. Returns
    // false when there was nothing to do, so a caller can skip the rest.
    //
    // On SUCCESS it publishes a SceneLoadInfo in the registry's context (card S19: which scene was left, which is open, the mode, the
    // SceneGeneration the load produced); on a failure it publishes nothing, bumps nothing and keeps the scene that was open.
    bool ApplyPending(entt::registry& registry, SerializationResult& outResult);

    // Whether the last load or New scene that was APPLIED failed, and its message. False before any was applied and after a success,
    // so a script that asks after loadScene reads the answer to ITS request (a frame later: the load is deferred to the frame's
    // end). A failed load keeps the open scene; this is how a caller learns that it did.
    bool LastLoadFailed() const { return m_lastLoadFailed; }
    const std::string& LastLoadMessage() const { return m_lastLoadMessage; }

    // Forgets that answer: no load has failed, no message. The manager lives outside the registry, so the answer is in no hash, snapshot or replay, and a RUN must not start from
    // the last one's (card S19, review pass): PlayMode::Play and Stop call it (the editor's Play 2 would otherwise read Play 1's failed load on its first tick, where a fresh
    // start reads none), through the manager the registry publishes. The scene that is open, the dirty flag and a queued load are not touched.
    void ForgetLastLoad() {
        m_lastLoadFailed = false;
        m_lastLoadMessage.clear();
    }

private:
    void publishLoad(entt::registry& registry, const std::string& from, const std::string& to, LoadMode mode, bool isNew,
                     const SerializationResult& result);

    std::string m_currentPath{kDefaultScene};
    bool m_dirty{false};

    bool m_pendingLoad{false};
    bool m_pendingNew{false};
    std::string m_pendingPath;
    LoadMode m_pendingMode{LoadMode::Replace};

    struct PendingOperation {
        bool unload{false};
        SceneId id{kPrimaryScene};
        std::string path;
    };
    std::vector<PendingOperation> m_pendingOperations;

    bool m_lastLoadFailed{false};
    std::string m_lastLoadMessage;
    bool m_lastOperationFailed{false};
    std::string m_lastOperationMessage;

    SavedHook m_savedHook;
};

} // namespace Supersonic

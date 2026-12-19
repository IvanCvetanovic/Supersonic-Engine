#pragma once

#include <functional>
#include <memory>
#include <string>

#include <entt/entt.hpp>

#include "core/Json.hpp"
#include "core/SceneLoadInfo.hpp"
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

    // Queues the restore of a save slot's snapshot (card S20, round 2; SaveGame::Restore is the caller that matters). Nothing happens to the registry until ApplyPending runs, which
    // is at the same frame boundary a scene load is applied at and never inside a tick.
    //
    // It is a REPLACE through the load path S19 built: the snapshot is validated before the registry is touched (a refusal destroys nothing and is LastLoadFailed), the world is
    // cleared and refilled, the physics, environment and rendering settings and the globals are put back, and a SceneLoadInfo is published with isRestore set and `label` as its
    // slot, which is what a recording writes on its `load` line. It is NOT a Switch: a slot already holds the entities that carry PersistOnLoadComponent (they were in the world
    // when it was written), and a Switch keeps the live ones and loads the slot's beside them, which restores each of them twice.
    //
    // `snapshot` is the tree SceneSerializer::SerializeSnapshot wrote, migrated to this build's version, with its "Globals" member the slot's (absent or null: the store is emptied,
    // as for any snapshot with none). `scene` is the scene path the slot recorded; when it is not empty it becomes the open scene on success. A later request of any kind
    // replaces this one, as a later RequestLoad replaces an earlier one.
    void RequestRestore(Json::Value snapshot, const std::string& label, const std::string& scene);

    bool HasPending() const { return m_pendingLoad || m_pendingNew || m_pendingRestore != nullptr; }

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
                     const SerializationResult& result, const std::string* slot);

    std::string m_currentPath{kDefaultScene};
    bool m_dirty{false};

    bool m_pendingLoad{false};
    bool m_pendingNew{false};
    // A queued restore: shared so that a copy of the manager (the editor's tests copy nothing, but a value type should copy) does not copy a snapshot, and empty when none is queued.
    struct PendingRestore {
        Json::Value snapshot;
        std::string label;
        std::string scene;
    };
    std::shared_ptr<PendingRestore> m_pendingRestore;
    std::string m_pendingPath;
    LoadMode m_pendingMode{LoadMode::Replace};

    bool m_lastLoadFailed{false};
    std::string m_lastLoadMessage;

    SavedHook m_savedHook;
};

} // namespace Supersonic

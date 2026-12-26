#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <entt/entt.hpp>

#include "core/Json.hpp"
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
    SceneManager() = default;
    // Drops the batches of every scene still being prepared (their cache entries are forgotten, a worker still decoding completes into an entry nobody holds): X4, step 5.
    ~SceneManager();
    SceneManager(const SceneManager&) = delete;
    SceneManager& operator=(const SceneManager&) = delete;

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
    // `runtime` is a checkpoint's block (core/RuntimeState.hpp), applied with the snapshot; the driver takes what is left of it afterwards (TakeRestoredRuntime).
    void RequestRestore(Json::Value snapshot, const std::string& label, const std::string& scene, std::shared_ptr<const RuntimeState::Block> runtime = nullptr);
    // The block the last ApplyPending restored, once; null otherwise.
    std::shared_ptr<const RuntimeState::Block> TakeRestoredRuntime() { return std::move(m_restoredRuntime); }

    // True while a load, a New scene, a restored slot, an additive load or an unload is queued: it is what ends a tick (the `load-break` step) so that none of them is applied in the middle of one.
    bool HasPending() const { return m_pendingLoad || m_pendingNew || m_pendingRestore != nullptr || !m_pendingOperations.empty(); }

    // ADDITIVE SCENES (card X4, core/SceneMembership.hpp). RequestAdditive queues the load of `path` BESIDE the open scene, as scene `id` (1 and up; 0 is the primary scene's); RequestUnload
    // queues the removal of the entities of scene `id`. Both wait for ApplyPendingOperation, as a load waits for ApplyPending. A request is not checked here: a scene id that is already
    // loaded, one that is not, an id of 0 and a file that does not load are each refused when the request is applied, with a sentence, and change nothing.
    void RequestAdditive(const std::string& path, SceneId id);
    void RequestUnload(SceneId id);

    // Applies ONE queued additive load or unload and reports it; false when none is queued. The order is fixed whatever order they were asked in: every unload, then every additive load,
    // each group in request order, so that "unload 2, then load b as 2" is one reload in either order. The caller (SimulationDriver::ApplyPendingSceneLoad) runs ApplyPending first,
    // so a Replace or a Switch that was queued in the same frame has emptied the additive scenes before these run, and then calls this until it says false.
    bool ApplyPendingOperation(entt::registry& registry, SceneOperationResult& outResult);

    // Whether the last additive load or unload that was APPLIED was refused or failed, and its message. False before any was applied and after a success. Not the answer of
    // LastLoadFailed, which belongs to the primary scene's loads and is what a script's loadScene reads.
    bool LastOperationFailed() const { return m_lastOperationFailed; }
    const std::string& LastOperationMessage() const { return m_lastOperationMessage; }

    // Uploads a few of the assets the prefetch cache has decoded (core/AssetPrefetch.hpp, card X4 step 4): calls the installers the app registered for each kind
    // (AssetPrefetch::SetInstaller: the registries' own Acquire, TextureRegistry::Prewarm for a picture, and LoadClip, which take the entry) for Ready entries only, models then textures then clips, each in the order they
    // were requested, and stops after `maxUploads` have been taken. Returns how many. A game calls it a few at a time from a loading screen or the app calls it once a frame; with the
    // cache off, with no installer, or with nothing Ready it does nothing and returns 0. It is the main thread's, outside a tick, and is in no hash and no recording: what it
    // changes is which frame a GPU upload happens in, never the world. The per-upload wait for the device stays; this bounds how many a frame does.
    size_t PrewarmStep(size_t maxUploads);

    // READING A LEVEL BEFORE IT IS ASKED FOR (card X4, step 5; the decode cache is core/AssetPrefetch.hpp). C++ only: there is no script call for any of this.
    //
    // Prepare(path) parses the scene file into a STAGING registry with the real loader (so it is refused for the reasons a load is, with the loader's own sentence), lists every
    // picture, glTF model and clip the scene names (AssetRefs::Collect, the Bulk tier and the derived cue clips included) and the environments it will light from (the scene's
    // HDRI and the first reflection probe that is on and names one: EnvironmentBake::kProbeSlots), asks the decode cache to read or bake them on workers, and keeps the batch under
    // `path`. It costs one parse on the calling thread and touches nothing else: not the open scene, not LastLoadFailed (a Prepare that fails returns its reason and prepares nothing), not a
    // hash, a recording or a tick. A scene prepared twice is prepared once (the second call says so and does nothing) while every decode it asked for is still in the cache; a batch that lost some (two other loads went by,
    // or a file changed) is asked for again, and what is left of it is found and not decoded twice. A path is one batch however it is spelled ("a/../b.scene" and "b.scene").
    //
    // WHAT IT DOES NOT BOUND. It decodes everything the scene names, with no memory cap and no check against what the registries already hold (a picture the world has resident is decoded
    // again and never taken, and ages out two loads on): a level of many large pictures holds width x height x 4 bytes of each in the cache until it is taken or released. The colour
    // encoding of a picture (srgb or data) is read from the staged FILE's RenderSettings, which a primary load applies; an ADDITIVE load applies none of the file's rendering settings, so
    // an additive file whose encoding differs from the world's is decoded under keys its consumers do not ask for and decoded again by them (efficiency only, never the picture). With the cache off (the library's default, and every --hidden, --replay and
    // --headless run) the scene is still parsed, so a Prepare is a dry run of the load, and its batch holds nothing to wait for.
    //
    // THE SWAP DOES NOT DEPEND ON THE WORKERS. RequestLoad (or RequestAdditive) of a scene whose batch has finished swaps at the next apply point, as ever; one whose batch has NOT finished
    // (but for an environment's bake, which is the picture's alone and is not waited for: the renderer keeps the cubes it has until the bake is ready) makes ApplyPending wait for it, on the thread that applies loads, and never defers the swap to a later frame: the tick a load is applied at is a function of the request alone, so
    // a recording made with decoders that took a second and one made with none hold the same line (`load <tick> ...`) and the same hashes. A load of a scene that was never prepared
    // is the load it always was. What a prepared batch makes faster is the asset reads after the swap, never the swap's tick.
    SerializationResult Prepare(const std::string& path);

    // Whether Prepare(path) has been made and every decode it asked for is over, well or badly (a failed decode is over: the registry that wants the asset reads it for itself and says why).
    // The answer moves with a worker's speed, so it is refused INSIDE A TICK (core/TickScope.hpp): there it logs once, says false, and Progress says `available = false`. Read it from
    // the code that draws a loading screen, which runs outside the tick. A scene that was never prepared, or was swapped to, is not prepared.
    //
    // FOR DISPLAY ONLY. Neither this nor Progress is a thing a recorded game may gate a request on: with the cache off (a replay, --hidden, a headless host) a prepared scene has nothing to
    // wait for and these say so at once, where a live run's say so when its workers are done, so a game that requested its load "when IsPrepared" would load on another tick in the replay
    // than in the run, and the replay would diverge at that tick. Request the load from simulation state (a tick, a trigger), as without a Prepare; the load itself waits for what is unfinished.
    bool IsPrepared(const std::string& path) const;

    struct PrepareProgress {
        bool available{false};   // false inside a tick (and then nothing else is meant)
        bool known{false};       // a batch exists for the path
        size_t total{0};         // decodes asked for
        size_t done{0};          // of them, no longer pending
        size_t failed{0};        // of those, failed (read again by the registry that wants them)
        size_t lost{0};          // of the total, no longer in the cache at all: released two loads after the request, or dropped because the file changed. Not done, and not pending: the scene is not
                                 // prepared until a Prepare asks for them again (which it does when it finds any lost)
    };
    PrepareProgress Progress(const std::string& path) const;

    // Forgets the batch of `path` and releases the decodes only it asked for (a decode still running completes into an entry nobody holds). Not an error for a scene that is not prepared.
    // A batch is also forgotten when its scene is swapped to, and at destruction; the decodes of a batch that was never used age out two loads later (AssetPrefetch::EndOfLoad).
    void Unprepare(const std::string& path);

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
        std::shared_ptr<const RuntimeState::Block> runtime;
    };
    std::shared_ptr<PendingRestore> m_pendingRestore;
    std::shared_ptr<const RuntimeState::Block> m_restoredRuntime;
    std::string m_pendingPath;
    LoadMode m_pendingMode{LoadMode::Replace};

    struct PendingOperation {
        bool unload{false};
        SceneId id{kPrimaryScene};
        std::string path;
    };
    std::vector<PendingOperation> m_pendingOperations;

    // One batch of decodes per prepared scene (X4, step 5): which cache entries the scene's assets are, in the order they were asked for.
    struct PreparedEntry {
        int kind{0};   // PrefetchKind, kept as an int so that this header does not name the cache's
        std::string key;
    };
    struct PreparedBatch {
        std::vector<PreparedEntry> entries;
    };
    std::map<std::string, PreparedBatch> m_prepared;
    mutable bool m_saidProgressIsUnavailable{false};
    PrepareProgress measure(const PreparedBatch& batch) const;   // what the cache says of a batch's entries now; `available` and `known` are left to the caller
    void waitForBatch(const std::string& path) const;
    void forgetBatch(const std::string& path);
    void forgetBatchKeepingDecodes(const std::string& path);

    bool m_lastLoadFailed{false};
    std::string m_lastLoadMessage;
    bool m_lastOperationFailed{false};
    std::string m_lastOperationMessage;

    SavedHook m_savedHook;
};

} // namespace Supersonic

// Tests for which scene is open.
//
// Nothing owned that. `kScenePath` was a constexpr in EditorLayer.cpp and the
// only argument Save, Open and both shortcuts ever passed, so the engine had
// exactly one scene by construction - and GamePackager wrote the same literal
// into every manifest, meaning "package the current scene" shipped whatever was
// last written to MainScene.scene regardless of what was actually open.
//
// The property pinned hardest here is that loading is DEFERRED. A load clears
// and refills the registry, and the editor asks for one from inside its own UI
// build, while panels are iterating views over that registry.

#include "TestHarness.hpp"
#include "core/EntityIds.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/StateHash.hpp"
#include "core/SceneLoadInfo.hpp"
#include "core/SceneManager.hpp"
#include "core/Components.hpp"

#include <cstdio>
#include <fstream>
#include <string>

using namespace Supersonic;

namespace {

size_t countEntities(entt::registry& registry) {
    return static_cast<size_t>(registry.storage<entt::entity>().free_list());
}

entt::entity makeTagged(entt::registry& registry, const char* name) {
    const auto e = registry.create();
    registry.emplace<TagComponent>(e, name);
    registry.emplace<TransformComponent>(e);
    return e;
}

} // namespace

static void testStartsOnTheDefaultAndCleanly() {
    SceneManager scenes;
    CHECK(scenes.CurrentPath() == SceneManager::kDefaultScene);
    CHECK_MSG(!scenes.IsDirty(), "a freshly opened scene has no unsaved changes");
    CHECK_MSG(!scenes.HasPending(), "nothing is queued until something asks");
}

static void testRequestLoadDoesNotTouchTheRegistryUntilApplied() {
    // The whole reason the request is deferred. If RequestLoad loaded, calling
    // it from inside BuildUI would clear the registry the panels are walking.
    const std::string path = "test_sm_deferred_tmp.scene";
    {
        entt::registry source;
        makeTagged(source, "OnDisk");
        CHECK(SceneSerializer::Serialize(source, path).ok);
    }

    entt::registry registry;
    makeTagged(registry, "AlreadyOpen");
    makeTagged(registry, "AlsoOpen");

    SceneManager scenes;
    scenes.RequestLoad(path);

    CHECK_MSG(scenes.HasPending(), "the request should be recorded");
    CHECK_MSG(countEntities(registry) == 2,
              "RequestLoad must not touch the registry");
    CHECK_MSG(scenes.CurrentPath() == SceneManager::kDefaultScene,
              "and must not adopt the path before the load has happened");

    SerializationResult result{};
    CHECK(scenes.ApplyPending(registry, result));
    std::remove(path.c_str());

    CHECK_MSG(result.ok, result.message);
    CHECK_EQ(countEntities(registry), size_t{1});
    CHECK(scenes.CurrentPath() == path);
    CHECK_MSG(!scenes.HasPending(), "applying consumes the request");
}

static void testAFailedLoadKeepsTheOpenSceneAndItsName() {
    // Deserialize is deliberately non-destructive - it parses before it touches
    // the registry - so the name has to agree with that rather than pointing at
    // a file that was never loaded.
    entt::registry registry;
    makeTagged(registry, "StillHere");

    SceneManager scenes;
    scenes.RequestLoad("test_sm_definitely_missing_4417.scene");

    SerializationResult result{};
    CHECK(scenes.ApplyPending(registry, result));

    CHECK_MSG(!result.ok, "a missing scene must fail");
    CHECK_EQ(countEntities(registry), size_t{1});
    CHECK_MSG(scenes.CurrentPath() == SceneManager::kDefaultScene,
              "a failed load must not become the current scene");
}

static void testSaveAsMovesTheCurrentPath() {
    const std::string path = "test_sm_saveas_tmp.scene";
    entt::registry registry;
    makeTagged(registry, "Cube");

    SceneManager scenes;
    scenes.MarkDirty();
    CHECK(scenes.IsDirty());

    const auto result = scenes.SaveAs(registry, path);
    CHECK_MSG(result.ok, result.message);
    CHECK(scenes.CurrentPath() == path);
    CHECK_MSG(!scenes.IsDirty(), "a successful save clears the dirty flag");

    // And a plain Save now writes THERE, which is the point of Save As.
    scenes.MarkDirty();
    CHECK(scenes.Save(registry).ok);
    CHECK(scenes.CurrentPath() == path);

    std::ifstream check(path);
    CHECK_MSG(check.good(), "Save must have written to the new path");
    check.close();
    std::remove(path.c_str());
}

static void testAFailedSaveLeavesTheSceneDirty() {
    // Reporting a scene clean after a failed write is how the work is lost at
    // the next Open, with nothing having said so.
    entt::registry registry;
    makeTagged(registry, "Cube");

    SceneManager scenes;
    scenes.MarkDirty();

    // NOT a missing directory: SceneSerializer creates the parent on purpose,
    // so saving into a new folder is meant to work. This uses a path whose
    // "directory" component is an existing FILE, which no filesystem will
    // accept as one.
    const std::string blocker = "test_sm_blocker_tmp";
    { std::ofstream f(blocker); f << "not a directory"; }

    const auto result = scenes.SaveAs(registry, blocker + "/x.scene");
    std::remove(blocker.c_str());
    CHECK_MSG(!result.ok, "writing under a path that is a file must fail");
    CHECK_MSG(scenes.IsDirty(), "a failed save must leave the scene dirty");
    CHECK_MSG(scenes.CurrentPath() == SceneManager::kDefaultScene,
              "and must not adopt the path it could not write");
}

static void testNewSceneEmptiesAndResets() {
    entt::registry registry;
    makeTagged(registry, "A");
    makeTagged(registry, "B");

    // World settings the previous scene left in the context. A new scene used
    // to keep them - a cleared registry keeps its context - and save them as
    // its own, so every scene made from the menu inherited the last one's
    // gravity and ground plane.
    PhysicsSettings previous;
    previous.hasGroundPlane = true;
    previous.gravity = glm::vec3(0.0f, -1.0f, 0.0f);
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(previous));

    SceneManager scenes;
    scenes.MarkDirty();
    scenes.RequestNew();
    CHECK(scenes.HasPending());
    CHECK_MSG(countEntities(registry) == 2, "RequestNew is deferred too");

    SerializationResult result{};
    CHECK(scenes.ApplyPending(registry, result));
    CHECK(result.ok);
    CHECK_EQ(countEntities(registry), size_t{0});
    CHECK(!scenes.IsDirty());

    const PhysicsSettings defaults;
    const auto* settings = registry.ctx().find<PhysicsSettings>();
    CHECK_MSG(settings != nullptr && settings->hasGroundPlane == defaults.hasGroundPlane &&
                  settings->gravity == defaults.gravity,
              "a new scene starts from the default world settings, not the last scene's");
}

static void testNamesAndExceptionsAreResetByANewSceneALoadAndASnapshotRestore() {
    // S1. The layers' names are scene data and the per-pair exceptions are run-time state in the registry's CONTEXT, which survives registry.clear(): a scene that was left
    // must not leak either into the one that is opening, whichever way that opens - New Scene, a file, a snapshot restore (Play and Stop, undo and redo) - and a hash taken
    // right after the load, before any Update has pruned anything, must not count the old pairs.
    const auto populate = [](entt::registry& registry) {
        PhysicsSettings previous;
        previous.layerNames = {"Old", "Layers"};
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(previous));
        const auto a = makeTagged(registry, "A");
        const auto b = makeTagged(registry, "B");
        CHECK(PhysicsSystem::IgnoreCollision(registry, a, b));
        const auto* held = registry.ctx().find<CollisionExceptions>();
        CHECK_MSG(held != nullptr && held->pairs.size() == 1, "the premise: one exception");
    };
    const auto clean = [](entt::registry& registry, const char* how) {
        const auto* settings = registry.ctx().find<PhysicsSettings>();
        CHECK_MSG(settings != nullptr && settings->layerNames.empty(), std::string(how) + ": the last scene's layer names are gone");
        const auto* exceptions = registry.ctx().find<CollisionExceptions>();
        CHECK_MSG(exceptions != nullptr && exceptions->pairs.empty(), std::string(how) + ": and so are its exceptions");
    };

    {   // New Scene
        entt::registry registry;
        populate(registry);
        SceneManager scenes;
        scenes.RequestNew();
        SerializationResult result{};
        CHECK(scenes.ApplyPending(registry, result));
        clean(registry, "New Scene");
    }
    {   // A file load
        const std::string path = "test_s1_names_tmp.scene";
        {
            entt::registry empty;
            empty.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
            CHECK(SceneSerializer::Serialize(empty, path).ok);
        }
        entt::registry registry;
        populate(registry);
        const uint64_t hashBefore = StateHash::Compute(registry);
        SceneManager scenes;
        scenes.RequestLoad(path);
        SerializationResult result{};
        CHECK(scenes.ApplyPending(registry, result));
        std::remove(path.c_str());
        CHECK(result.ok);
        clean(registry, "a file load");
        entt::registry fresh;
        fresh.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
        CHECK_MSG(StateHash::Compute(registry) == StateHash::Compute(fresh) && StateHash::Compute(registry) != hashBefore,
                  "and a hash taken right after the load, before any Update, is the empty scene's: it does not count the old pairs");
    }
    {   // A snapshot restore: the snapshot is a scene as text and a restore is a load of it.
        entt::registry source;
        source.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
        makeTagged(source, "Snapshot");
        const std::string snapshot = SceneSerializer::SerializeSnapshot(source);
        entt::registry registry;
        populate(registry);
        CHECK(SceneSerializer::DeserializeFromString(registry, snapshot).ok);
        clean(registry, "a snapshot restore");
    }
}

static void testApplyPendingIsANoOpWhenNothingIsQueued() {
    entt::registry registry;
    makeTagged(registry, "Untouched");

    SceneManager scenes;
    SerializationResult result{};
    CHECK_MSG(!scenes.ApplyPending(registry, result),
              "with nothing queued, ApplyPending must report that and do nothing");
    CHECK_EQ(countEntities(registry), size_t{1});
}

// Startup deserializes the manifest's scene (or --scene) directly, before there
// is a frame to defer into. Without AdoptLoaded the manager still named the
// default scene, so Ctrl+S wrote the open level over MainScene.scene and
// packaging shipped the wrong one.
static void testAdoptLoadedNamesTheSceneStartupOpened() {
    SceneManager scenes;
    CHECK(scenes.CurrentPath() == SceneManager::kDefaultScene);

    scenes.MarkDirty();
    scenes.AdoptLoaded("assets/scenes/Level2.scene");

    CHECK(scenes.CurrentPath() == "assets/scenes/Level2.scene");
    CHECK_MSG(!scenes.IsDirty(), "a scene just loaded from disk has no unsaved changes");
    CHECK_MSG(!scenes.HasPending(), "adopting does not invent a queued load");

    // And it must not SWALLOW one either. Nothing queues a load this early
    // today, but a method that silently discarded one would fail the moment
    // something did - a layer asking for a level from OnAttach, say.
    scenes.RequestLoad("assets/scenes/Level3.scene");
    scenes.AdoptLoaded("assets/scenes/Level2.scene");
    CHECK_MSG(scenes.HasPending(),
              "recording which scene is open must not cancel a request to open another");
}

// The manager is published into the registry context as a POINTER, and this is
// the reason. A scene load clears the registry it is published in, so anything
// stored there by value would be destroying itself halfway through its own
// ApplyPending. entt::registry::clear() empties the component pools and the
// entity list and deliberately does not touch the context - which is what lets
// a script call loadScene twice.
static void testThePublishedManagerSurvivesTheLoadItPerforms() {
    entt::registry registry;
    SceneManager scenes;
    registry.ctx().insert_or_assign<SceneManager*>(&scenes);

    makeTagged(registry, "Doomed");
    CHECK_EQ(countEntities(registry), size_t{1});

    registry.clear();

    CHECK_EQ(countEntities(registry), size_t{0});
    auto* slot = registry.ctx().find<SceneManager*>();
    CHECK_MSG(slot != nullptr, "clearing a registry must not drop its context");
    CHECK_MSG(slot && *slot == &scenes, "and must not swap what the context points at");

    // And it still works, which is the property a second level change needs.
    (*slot)->RequestLoad("assets/scenes/Level3.scene");
    CHECK(scenes.HasPending());
}

// The settings a load left in the registry's context: FAILS by name when there are none and hands back the defaults, because `get` of a context variable that is not there is
// undefined behaviour (in Release a segmentation fault with no FAIL line at all).
static const PhysicsSettings& settingsAfterLoad(entt::registry& registry) {
    static const PhysicsSettings none;
    const auto* settings = registry.ctx().find<PhysicsSettings>();
    CHECK_MSG(settings != nullptr, "the load left PhysicsSettings in the context");
    return settings != nullptr ? *settings : none;
}

static void testNewSceneAndALoadReplaceTheSolverSettings() {
    // S32: the solver's settings live in the context beside gravity, and a cleared registry keeps its context. A previous scene's slop and
    // iteration counts must be gone after New Scene (back to the defaults) and after a file load (the file's, or the defaults when it has none).
    entt::registry registry;
    makeTagged(registry, "A");
    PhysicsSettings previous;
    previous.solver.slop = 0.05f;
    previous.solver.velocityIterations = 3;
    previous.solver.stepHz = 120.0f;
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(previous));

    SceneManager scenes;
    scenes.RequestNew();
    SerializationResult result{};
    CHECK(scenes.ApplyPending(registry, result) && result.ok);
    const auto* settings = registry.ctx().find<PhysicsSettings>();
    CHECK_MSG(settings != nullptr && settings->solver.IsDefault() && settings->solver == SolverSettings{},
              "a new scene starts from the default solver settings, not the last scene's");

    // A file that sets some, loaded over a scene that has others: the file's, and nothing of the other scene's.
    const std::string path = "test_sm_solver_tmp.scene";
    {
        entt::registry source;
        makeTagged(source, "OnDisk");
        PhysicsSettings authored;
        authored.solver.slop = 0.02f;
        authored.solver.stepHz = 90.0f;
        source.ctx().insert_or_assign<PhysicsSettings>(std::move(authored));
        CHECK(SceneSerializer::Serialize(source, path).ok);
    }
    PhysicsSettings earlier;
    earlier.solver.velocityIterations = 3;
    earlier.solver.sleepTime = 2.0f;
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(earlier));
    scenes.RequestLoad(path);
    CHECK(scenes.ApplyPending(registry, result));
    std::remove(path.c_str());
    CHECK_MSG(result.ok, "the file loads: " + result.message);
    const SolverSettings& loaded = settingsAfterLoad(registry).solver;
    CHECK_MSG(loaded.slop == 0.02f && loaded.stepHz == 90.0f, "the file's settings are read");
    CHECK_MSG(loaded.velocityIterations == 8 && loaded.sleepTime == 0.5f, "and the earlier scene's iterations and sleep time are gone, not inherited");

    // And one with no solver keys at all resets what the last one set.
    const std::string plain = "test_sm_solver_plain_tmp.scene";
    {
        entt::registry source;
        makeTagged(source, "OnDisk");
        CHECK(SceneSerializer::Serialize(source, plain).ok);
    }
    scenes.RequestLoad(plain);
    CHECK(scenes.ApplyPending(registry, result));
    std::remove(plain.c_str());
    CHECK_MSG(result.ok && settingsAfterLoad(registry).solver.IsDefault(), "a scene saved with default settings is back to the defaults");
}

// ---- S19, step 1: what a load was, published for the layers and the scripts --------------------------------------------------------

namespace {

// The info the last successful load left in the registry's context, or null when none did.
const SceneLoadInfo* infoOf(const entt::registry& registry) { return registry.ctx().find<const SceneLoadInfo>(); }

uint64_t generationOf(const entt::registry& registry) {
    const auto* generation = registry.ctx().find<const SceneGeneration>();
    return generation ? generation->value : 0;
}

void writeOneEntityScene(const std::string& path, const char* name) {
    entt::registry source;
    makeTagged(source, name);
    CHECK(SceneSerializer::Serialize(source, path).ok);
}

} // namespace

static void testASuccessfulLoadPublishesWhichSceneItLeftAndWhichItOpened() {
    const std::string path = "test_sm_info_tmp.scene";
    writeOneEntityScene(path, "OnDisk");

    entt::registry registry;
    makeTagged(registry, "Open");
    SceneManager scenes;
    CHECK_MSG(infoOf(registry) == nullptr, "no load has been applied: nothing is published");
    CHECK_MSG(!scenes.LastLoadFailed() && scenes.LastLoadMessage().empty(), "and no load has failed");

    scenes.RequestLoad(path);
    CHECK_MSG(infoOf(registry) == nullptr, "a request publishes nothing: the load is the frame's, applied later");

    SerializationResult result{};
    CHECK(scenes.ApplyPending(registry, result));
    std::remove(path.c_str());
    CHECK_MSG(result.ok, result.message);

    const SceneLoadInfo* info = infoOf(registry);
    CHECK_MSG(info != nullptr, "a load that worked publishes what it was");
    if (info == nullptr) return;
    CHECK_MSG(info->from == SceneManager::kDefaultScene, "it names the scene that was open: '" + info->from + "'");
    CHECK_MSG(info->to == path, "and the one that is: '" + info->to + "'");
    CHECK_MSG(info->mode == LoadMode::Replace && !info->isNew, "a plain request is a Replace and is not a New scene");
    CHECK_MSG(info->message == result.message && !info->message.empty(), "its message is the load's own");
    CHECK_MSG(info->generation > 0 && info->generation == generationOf(registry),
              "its generation is the SceneGeneration the load produced (" + std::to_string(info->generation) + " against " + std::to_string(generationOf(registry)) + ")");
    CHECK_MSG(!scenes.LastLoadFailed() && scenes.LastLoadMessage() == result.message, "and the last load did not fail");
}

static void testAFailedLoadPublishesNothingAndSaysSoUntilTheNextOneWorks() {
    const std::string good = "test_sm_info_good_tmp.scene";
    writeOneEntityScene(good, "OnDisk");

    entt::registry registry;
    makeTagged(registry, "Open");
    SceneManager scenes;

    scenes.RequestLoad("test_sm_definitely_missing_9921.scene");
    SerializationResult result{};
    CHECK(scenes.ApplyPending(registry, result));
    CHECK_MSG(!result.ok, "a missing scene fails");
    CHECK_MSG(infoOf(registry) == nullptr, "a failed load publishes no info: a struct that exists describes a load that happened");
    CHECK_MSG(generationOf(registry) == 0, "and bumps no generation");
    CHECK_MSG(scenes.LastLoadFailed() && scenes.LastLoadMessage() == result.message && !result.message.empty(),
              "the failure is the manager's to report: the flag and the message");

    // A load that works clears the flag and publishes.
    scenes.RequestLoad(good);
    CHECK(scenes.ApplyPending(registry, result));
    CHECK_MSG(result.ok && !scenes.LastLoadFailed() && scenes.LastLoadMessage() == result.message, "the next load that works clears the failure");
    const SceneLoadInfo* info = infoOf(registry);
    CHECK_MSG(info != nullptr && info->to == good, "and publishes");
    if (info == nullptr) { std::remove(good.c_str()); return; }
    const SceneLoadInfo before = *info;

    // A failure after a success leaves the info of the load that worked, exactly: the open scene is that load's.
    scenes.RequestLoad("test_sm_definitely_missing_9922.scene");
    CHECK(scenes.ApplyPending(registry, result));
    std::remove(good.c_str());
    CHECK_MSG(!result.ok && scenes.LastLoadFailed(), "a second failure is a failure");
    const SceneLoadInfo* after = infoOf(registry);
    CHECK_MSG(after != nullptr && after->to == before.to && after->from == before.from && after->generation == before.generation && after->message == before.message,
              "and leaves the info of the load that worked as it was");
    CHECK_MSG(after != nullptr && after->generation == generationOf(registry), "which still describes the open scene");

    // Nothing pending is not a load at all: neither the flag nor the info moves.
    CHECK_MSG(!scenes.ApplyPending(registry, result), "nothing queued: nothing applied");
    CHECK_MSG(scenes.LastLoadFailed(), "and a call that applied nothing leaves the last answer alone");
}

static void testANewSceneIsALoadOfItsOwn() {
    entt::registry registry;
    makeTagged(registry, "Open");
    SceneManager scenes;
    scenes.RequestNew();
    SerializationResult result{};
    CHECK(scenes.ApplyPending(registry, result));
    CHECK_MSG(result.ok && result.message == "New scene.", result.message);
    const SceneLoadInfo* info = infoOf(registry);
    CHECK_MSG(info != nullptr, "a new scene publishes what it was");
    if (info == nullptr) return;
    CHECK_MSG(info->isNew && info->mode == LoadMode::Replace, "it is marked as a New scene, and a Replace");
    CHECK_MSG(info->from == SceneManager::kDefaultScene && info->to == SceneManager::kDefaultScene, "and names the default scene on both sides");
    CHECK_MSG(info->message == "New scene." && info->generation > 0 && info->generation == generationOf(registry), "with the load's message and generation");
    CHECK_MSG(!scenes.LastLoadFailed(), "and did not fail");
}

static void testEachLoadReplacesTheInfoAndASnapshotRestoreLeavesItStale() {
    const std::string first = "test_sm_info_first_tmp.scene";
    const std::string second = "test_sm_info_second_tmp.scene";
    writeOneEntityScene(first, "First");
    writeOneEntityScene(second, "Second");

    entt::registry registry;
    SceneManager scenes;
    SerializationResult result{};
    scenes.RequestLoad(first);
    CHECK(scenes.ApplyPending(registry, result) && result.ok);
    const uint64_t firstGeneration = generationOf(registry);
    scenes.RequestLoad(second);
    CHECK(scenes.ApplyPending(registry, result) && result.ok);
    std::remove(first.c_str());
    std::remove(second.c_str());

    const SceneLoadInfo* info = infoOf(registry);
    CHECK_MSG(info != nullptr && info->from == first && info->to == second, "a second load names the first as the scene it left");
    CHECK_MSG(info != nullptr && info->generation == firstGeneration + 1 && info->generation == generationOf(registry), "and its generation is the next one");

    // Undo, redo and Stop restore a snapshot through the same loader: the scene is replaced and no load is described. A layer that is
    // told of the replacement sees an info whose generation is not the registry's, which is how it knows the world was restored.
    const uint64_t loadGeneration = info != nullptr ? info->generation : 0;
    CHECK(SceneSerializer::DeserializeFromString(registry, SceneSerializer::SerializeSnapshot(registry)).ok);
    const SceneLoadInfo* stale = infoOf(registry);
    CHECK_MSG(generationOf(registry) == loadGeneration + 1, "a snapshot restore bumps the generation");
    CHECK_MSG(stale != nullptr && stale->generation == loadGeneration && stale->generation != generationOf(registry),
              "and leaves the info of the load before it, whose generation is no longer the registry's");
}

static void runTests() {
    testStartsOnTheDefaultAndCleanly();
    testRequestLoadDoesNotTouchTheRegistryUntilApplied();
    testAFailedLoadKeepsTheOpenSceneAndItsName();
    testSaveAsMovesTheCurrentPath();
    testAFailedSaveLeavesTheSceneDirty();
    testNewSceneEmptiesAndResets();
    testNamesAndExceptionsAreResetByANewSceneALoadAndASnapshotRestore();
    testApplyPendingIsANoOpWhenNothingIsQueued();
    testAdoptLoadedNamesTheSceneStartupOpened();
    testThePublishedManagerSurvivesTheLoadItPerforms();
    testNewSceneAndALoadReplaceTheSolverSettings();
    testASuccessfulLoadPublishesWhichSceneItLeftAndWhichItOpened();
    testAFailedLoadPublishesNothingAndSaysSoUntilTheNextOneWorks();
    testANewSceneIsALoadOfItsOwn();
    testEachLoadReplacesTheInfoAndASnapshotRestoreLeavesItStale();
}

// 72 before S19 step 1; its four cases (a load publishes what it was, a failed load publishes nothing, a New scene is a load of its own, each load replaces the
// info) make 119. Nothing in this suite is conditional on the machine, so the floor is the count.
TEST_MAIN("test_scenemanager", 119)

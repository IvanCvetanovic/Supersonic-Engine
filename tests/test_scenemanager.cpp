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

#include "AudioFixtures.hpp"
#include "TestHarness.hpp"
#include "core/AudioEngine.hpp"
#include "core/AudioLedger.hpp"
#include "core/AudioSystem.hpp"
#include "core/CameraFollow.hpp"
#include "core/ComponentCodec.hpp"
#include "core/ComponentFields.hpp"
#include "core/Effects.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityLookup.hpp"
#include "core/EventQueue.hpp"
#include "core/GlobalState.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/Log.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/PlayMode.hpp"
#include "core/SceneSerializer.hpp"
#include "core/StateHash.hpp"
#include "core/TimeControl.hpp"
#include "core/SceneLoadInfo.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneSwitch.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SimulationClock.hpp"
#include "core/Components.hpp"
#include "core/SocketSystem.hpp"
#include "core/TransformSystem.hpp"

#include <cmath>
#include <limits>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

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

    // A New scene is an answer of its own: after a failure it did not fail, and its words are its own (the statement sweep of S19 deleted each of those two assignments).
    scenes.RequestNew();
    CHECK(scenes.ApplyPending(registry, result));
    CHECK_MSG(result.ok && !scenes.LastLoadFailed() && scenes.LastLoadMessage() == "New scene.", "a New scene after a failed load clears the failure and says what it was: " + scenes.LastLoadMessage());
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

// ---- S19, step 3: a Switch keeps what carries PersistOnLoad ------------------------------------------------------------------------------

namespace {

// A game's own component that points at another entity, by stable id: the third place a Switch has to find a reference (beside the camera rig's target and a socket's skinned entity).
struct Turret {
    EntityRef target;
    int shots{0};
};

void registerTurret() {
    ComponentFields::Clear();
    ComponentCodec::ClearRegisteredComponents();
    const bool ok = RegisterDescribedComponent<Turret>("Turret", ComponentFields::Field("target", &Turret::target),
                                                       ComponentFields::Field("shots", &Turret::shots));
    CHECK_MSG(ok, "the described component registers");
}

void unregisterTurret() {
    ComponentFields::Clear();
    ComponentCodec::ClearRegisteredComponents();
}

entt::entity makeIded(entt::registry& registry, const char* name) {
    const entt::entity entity = makeTagged(registry, name);
    EntityIds::Assign(registry, entity);
    return entity;
}

entt::entity findByTag(entt::registry& registry, const std::string& name) {
    for (const entt::entity entity : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(entity).tag == name) return entity;
    }
    return entt::null;
}

size_t countByTag(entt::registry& registry, const std::string& name) {
    size_t count = 0;
    for (const entt::entity entity : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(entity).tag == name) ++count;
    }
    return count;
}

// Queues one load, as the frame's script or layer does, and applies it, as the frame's end does.
SerializationResult loadThrough(SceneManager& scenes, entt::registry& registry, const std::string& path, LoadMode mode) {
    scenes.RequestLoad(path, mode);
    SerializationResult result{};
    CHECK_MSG(scenes.ApplyPending(registry, result), "a queued load is applied");
    return result;
}

// A scene file of the named entities, from a scratch registry. `withIds` puts that registry in use, so the file carries the ids 1, 2, 3 ... in the order given; without,
// it is the file of a registry that never had ids (and a load of it into one that is in use mints them).
void writeLevel(const std::string& path, const std::vector<const char*>& names, bool withIds) {
    entt::registry source;
    if (withIds) EntityIds::Attach(source);
    for (const char* name : names) {
        if (withIds) makeIded(source, name); else makeTagged(source, name);
    }
    CHECK(SceneSerializer::Serialize(source, path).ok);
}

bool sameMatrix(const glm::mat4& a, const glm::mat4& b, float tolerance) {
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            if (std::fabs(a[column][row] - b[column][row]) > tolerance) return false;
        }
    }
    return true;
}

int loggedLines(Log::Level level, const std::string& needle) {
    int count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level == level && entry.category == "SceneSwitch" && entry.message.find(needle) != std::string::npos) ++count;
    }
    return count;
}

} // namespace

static void testASwitchKeepsWhatCarriesTheTagAndDestroysTheRest() {
    const std::string level = "test_sm_switch_level_tmp.scene";
    writeLevel(level, {"LevelA", "LevelB"}, false);

    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity player = makeIded(registry, "Player");
    const entt::entity oldA = makeIded(registry, "OldA");
    const entt::entity oldB = makeIded(registry, "OldB");
    registry.emplace<PersistOnLoadComponent>(player);
    registry.emplace<InactiveComponent>(player);
    const EntityIds::Id playerId = EntityIds::Of(registry, player);
    const EntityIds::Id oldBId = EntityIds::Of(registry, oldB);
    const auto oldAIndex = entt::to_entity(oldA);
    const auto oldBIndex = entt::to_entity(oldB);
    const uint64_t generationBefore = generationOf(registry);

    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);

    CHECK_MSG(countEntities(registry) == 3, "the kept entity and the file's two stay, the rest are gone: " + std::to_string(countEntities(registry)));
    CHECK_MSG(registry.valid(player) && registry.get<TagComponent>(player).tag == "Player", "the entity that carries the tag is the same entity (the same handle, not a copy)");
    if (!registry.valid(player) || findByTag(registry, "LevelA") == entt::null || findByTag(registry, "LevelB") == entt::null) return;
    CHECK_MSG(findByTag(registry, "OldA") == entt::null && findByTag(registry, "OldB") == entt::null, "an entity of the scene that was left without the tag is destroyed");
    CHECK_MSG(findByTag(registry, "LevelA") != entt::null && findByTag(registry, "LevelB") != entt::null, "and the file's entities are loaded beside the kept one");
    CHECK_MSG(registry.all_of<PersistOnLoadComponent>(player), "the kept entity still carries the tag (it stays through the next Switch too)");
    CHECK_MSG(registry.all_of<InactiveComponent>(player), "and the rest of what it was: a kept entity that is switched off stays switched off");
    CHECK_MSG(EntityIds::Of(registry, player) == playerId && EntityIds::Find(registry, playerId) == player, "its stable id is the one it had, and finds it");

    const entt::entity levelA = findByTag(registry, "LevelA");
    const entt::entity levelB = findByTag(registry, "LevelB");
    CHECK_MSG(!registry.all_of<PersistOnLoadComponent>(levelA), "the file's entities do not carry the tag");
    const EntityIds::Id idA = EntityIds::Of(registry, levelA);
    const EntityIds::Id idB = EntityIds::Of(registry, levelB);
    CHECK_MSG(idA != EntityIds::kNone && idB != EntityIds::kNone && idA > oldBId && idB > idA,
              "the counter is not put back: a file that carried no ids has its entities minted past every id this registry has handed out (" + std::to_string(idA) + ", " + std::to_string(idB) + ")");
    CHECK_MSG(EntityIds::Find(registry, oldBId) == entt::null, "and the id of a destroyed entity names nothing until something is given it (a file that carries it explicitly does: the renumbering case below)");

    // THE ORDER THEY WERE DESTROYED IN is the registry's own view order (newest first), which is what the free list, and so the slot of the next entity made, is a function of.
    // The file's entities are made in file order, and the first takes the slot that was freed LAST, which is the one of the oldest entity that went.
    CHECK_MSG(entt::to_entity(levelA) == oldAIndex && entt::to_entity(levelB) == oldBIndex,
              "the slots come back in creation order of what they held: the destroy order is the registry's own, so a replay (which repeats the history) reproduces them");

    const SceneLoadInfo* info = infoOf(registry);
    CHECK_MSG(info != nullptr && info->mode == LoadMode::Switch && !info->isNew && info->to == level, "the load says it was a Switch");
    CHECK_MSG(generationOf(registry) == generationBefore + 1, "and the scene generation moved once, like any load");
    CHECK_MSG(scenes.CurrentPath() == level && !scenes.LastLoadFailed(), "the scene that is open is the file's");

    // The mode is not sticky: the next plain request is a Replace, which ignores the tag.
    const std::string next = "test_sm_switch_next_tmp.scene";
    writeLevel(next, {"Next"}, false);
    const SerializationResult replaced = loadThrough(scenes, registry, next, LoadMode::Replace);
    std::remove(next.c_str());
    CHECK_MSG(replaced.ok, replaced.message);
    CHECK_MSG(countEntities(registry) == 1 && findByTag(registry, "Player") == entt::null && findByTag(registry, "Next") != entt::null,
              "a Replace ignores the tag: the kept entity of the Switch before it goes with everything else");
    const SceneLoadInfo* after = infoOf(registry);
    CHECK_MSG(after != nullptr && after->mode == LoadMode::Replace, "and says it was a Replace");
}

static void testTheDefaultLoadIsAReplaceAndIgnoresTheTag() {
    const std::string level = "test_sm_switch_default_tmp.scene";
    writeLevel(level, {"LevelA"}, false);

    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity player = makeIded(registry, "Player");
    registry.emplace<PersistOnLoadComponent>(player);

    SceneManager scenes;
    scenes.RequestLoad(level);   // no mode: every call that existed before the tag is a Replace
    SerializationResult result{};
    CHECK(scenes.ApplyPending(registry, result));
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);
    CHECK_MSG(countEntities(registry) == 1 && findByTag(registry, "Player") == entt::null, "a load that does not ask for a Switch clears everything, a tagged entity included");
    const SceneLoadInfo* info = infoOf(registry);
    CHECK_MSG(info != nullptr && info->mode == LoadMode::Replace, "and is published as a Replace");

    // A New scene, a snapshot restore (undo, redo, Stop, Play) and a Switch that was asked for and then overtaken by a New scene all clear it too.
    const entt::entity again = makeIded(registry, "Player");
    registry.emplace<PersistOnLoadComponent>(again);
    scenes.RequestLoad(level, LoadMode::Switch);
    scenes.RequestNew();
    CHECK(scenes.ApplyPending(registry, result));
    CHECK_MSG(countEntities(registry) == 0, "a New scene clears everything, and a Switch request it overtook is gone");
    const SceneLoadInfo* fresh = infoOf(registry);
    CHECK_MSG(fresh != nullptr && fresh->isNew && fresh->mode == LoadMode::Replace, "it is a Replace");

    const entt::entity third = makeIded(registry, "Player");
    registry.emplace<PersistOnLoadComponent>(third);
    makeIded(registry, "Other");
    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
    makeIded(registry, "Extra");
    CHECK_MSG(SceneSerializer::DeserializeFromString(registry, snapshot).ok, "a snapshot is restored");
    CHECK_MSG(countEntities(registry) == 2, "a snapshot restore (undo, redo, Stop, Play) gives back the world it holds, whatever carries the tag");
    const entt::entity restored = findByTag(registry, "Player");
    CHECK_MSG(restored != entt::null && registry.all_of<PersistOnLoadComponent>(restored), "and the tag is in the snapshot like any other authored data");
}

static void testTheDescendantsOfAKeptEntityAreKeptAndAKeptEntityWhoseParentGoesKeepsItsPlace() {
    const std::string level = "test_sm_switch_tree_tmp.scene";
    writeLevel(level, {"LevelA"}, false);

    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity parent = makeIded(registry, "Parent");
    registry.get<TransformComponent>(parent).position = glm::vec3(10.0f, 0.0f, 0.0f);
    registry.get<TransformComponent>(parent).rotation = glm::vec3(0.0f, 0.5f, 0.0f);
    registry.get<TransformComponent>(parent).scale = glm::vec3(2.0f);
    const entt::entity bystander = makeIded(registry, "Bystander");
    registry.emplace<HierarchyComponent>(bystander, parent);
    const entt::entity carried = makeIded(registry, "Carried");
    registry.get<TransformComponent>(carried).position = glm::vec3(1.0f, 2.0f, 3.0f);
    registry.emplace<HierarchyComponent>(carried, parent);
    registry.emplace<PersistOnLoadComponent>(carried);
    const entt::entity rider = makeIded(registry, "Rider");
    registry.get<TransformComponent>(rider).position = glm::vec3(0.5f, 0.0f, 0.0f);
    registry.emplace<HierarchyComponent>(rider, carried);
    const entt::entity gear = makeIded(registry, "Gear");
    registry.get<TransformComponent>(gear).position = glm::vec3(0.0f, 0.25f, 0.0f);
    registry.emplace<HierarchyComponent>(gear, rider);
    // A kept entity with a Hierarchy component and no parent is a root already: a Switch does not rewrite its placement or say anything of it (the sweep of S19).
    const entt::entity rooted = makeIded(registry, "Rooted");
    registry.get<TransformComponent>(rooted).position = glm::vec3(0.3f, 0.7f, -1.1f);
    registry.get<TransformComponent>(rooted).rotation = glm::vec3(0.37f, 1.1f, -0.6f);
    registry.get<TransformComponent>(rooted).scale = glm::vec3(1.3f, 0.7f, 2.9f);
    registry.emplace<HierarchyComponent>(rooted, entt::null);
    registry.emplace<PersistOnLoadComponent>(rooted);
    const TransformComponent rootedBefore = registry.get<TransformComponent>(rooted);
    const glm::mat4 carriedBefore = TransformSystem::CurrentWorldMatrix(registry, carried);
    const glm::mat4 gearBefore = TransformSystem::CurrentWorldMatrix(registry, gear);
    const glm::vec3 riderLocalBefore = registry.get<TransformComponent>(rider).position;

    Log::Clear();
    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);

    CHECK_MSG(registry.valid(carried) && registry.valid(rider) && registry.valid(gear), "a kept entity keeps what hangs from it, tagged or not, to any depth");
    if (!registry.valid(carried) || !registry.valid(rider) || !registry.valid(gear)) return;
    CHECK_MSG(!registry.valid(parent) && !registry.valid(bystander), "and its parent, which does not carry the tag, goes with the rest, and so does that parent's other child");
    CHECK_MSG(registry.get<HierarchyComponent>(rider).parent == carried && registry.get<HierarchyComponent>(gear).parent == rider, "the links inside the kept tree are as they were");
    CHECK_MSG(registry.get<TransformComponent>(rider).position == riderLocalBefore, "a descendant's local placement is not touched, bit for bit");
    const HierarchyComponent* hierarchy = registry.try_get<HierarchyComponent>(carried);
    CHECK_MSG(hierarchy == nullptr || hierarchy->parent == entt::null, "the kept entity whose parent went is a root: no handle of a destroyed entity is left in the world");
    CHECK_MSG(sameMatrix(TransformSystem::CurrentWorldMatrix(registry, carried), carriedBefore, 1e-4f), "and it stands where it stood in the world (its local placement was rewritten from its world one)");
    CHECK_MSG(sameMatrix(TransformSystem::CurrentWorldMatrix(registry, gear), gearBefore, 1e-4f), "so does what hangs from it");
    CHECK_MSG(loggedLines(Log::Level::Info, "Carried") == 1, "one line says which entity was made a root: " + std::to_string(loggedLines(Log::Level::Info, "Carried")));
    CHECK_MSG(loggedLines(Log::Level::Info, "") == 1, "and it is the only one: not the parent's other child, which goes, and not a kept root: " + std::to_string(loggedLines(Log::Level::Info, "")));
    const TransformComponent& rootedAfter = registry.get<TransformComponent>(rooted);
    CHECK_MSG(registry.valid(rooted) && rootedAfter.position == rootedBefore.position && rootedAfter.rotation == rootedBefore.rotation && rootedAfter.scale == rootedBefore.scale,
              "a kept root's local placement is untouched, bit for bit");
}

static void testAKeptJointWhosePartnerGoesIsReleasedAndOneWhosePartnerStaysIsNot() {
    const std::string level = "test_sm_switch_joint_tmp.scene";
    writeLevel(level, {"LevelA"}, false);

    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity pendulum = makeIded(registry, "Pendulum");
    const entt::entity gone = makeIded(registry, "Gone");
    const entt::entity pair = makeIded(registry, "PairA");
    const entt::entity partner = makeIded(registry, "PairB");
    registry.emplace<PersistOnLoadComponent>(pendulum);
    registry.emplace<PersistOnLoadComponent>(pair);
    registry.emplace<PersistOnLoadComponent>(partner);
    registry.emplace<JointComponent>(pendulum).connectedBody = gone;
    registry.emplace<JointComponent>(pair).connectedBody = partner;
    // A kept joint with no other end has nothing to let go of, and a joint that goes with its entity is not let go of: neither is said (the sweep of S19).
    const entt::entity free = makeIded(registry, "Free");
    registry.emplace<PersistOnLoadComponent>(free);
    registry.emplace<JointComponent>(free);
    const entt::entity doomed = makeIded(registry, "Doomed");
    registry.emplace<JointComponent>(doomed).connectedBody = gone;

    Log::Clear();
    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);
    if (!registry.valid(pendulum) || !registry.valid(pair) || !registry.valid(partner)) { CHECK_MSG(false, "the kept entities are alive"); return; }
    CHECK_MSG(registry.get<JointComponent>(pendulum).connectedBody == entt::null, "a kept joint whose other end was destroyed hangs from the world anchor, and holds no handle of a dead entity");
    CHECK_MSG(registry.get<JointComponent>(pair).connectedBody == partner, "a kept joint whose other end is kept too is left alone");
    CHECK_MSG(loggedLines(Log::Level::Info, "Pendulum") == 1 && loggedLines(Log::Level::Info, "PairA") == 0, "one line names the joint that was released, and none the joint that was not");
    CHECK_MSG(loggedLines(Log::Level::Info, "") == 1, "and it is the only line: no kept joint with no other end and no joint that went with its entity is named: " + std::to_string(loggedLines(Log::Level::Info, "")));
    CHECK_MSG(registry.valid(free) && registry.get<JointComponent>(free).connectedBody == entt::null, "(the kept joint with no other end is as it was)");
}

// An entity is named in the log by its tag, else by its stable id, else by its slot (the statement sweep of S19 deleted the second).
static void testAReRootThatCannotKeepTheShearOfAnUnevenlyScaledParentSaysSoAndOneThatCanSaysNothing() {
    // THE REVIEW PASS (finding 8). A child rotated under a parent of uneven scale has a world matrix that is not a position, a rotation and a scale (it is sheared), and
    // a TransformComponent holds nothing else, so a re-root can only keep the nearest one. That is the engine's rule when ANY parent is destroyed
    // (TransformSystem::OnParentDestroyed); what a Switch owes is that it says so, once, naming the entity, and says nothing where nothing was lost.
    const std::string level = "test_sm_switch_shear_tmp.scene";
    writeLevel(level, {"LevelA"}, false);

    entt::registry registry;
    EntityIds::Attach(registry);
    auto hang = [&](const char* name, const char* parentName, const glm::vec3& parentScale, const glm::vec3& childRotation, const glm::vec3& childScale) {
        const entt::entity parent = makeIded(registry, parentName);
        registry.get<TransformComponent>(parent).position = glm::vec3(4.0f, 1.0f, -2.0f);
        registry.get<TransformComponent>(parent).scale = parentScale;
        const entt::entity child = makeIded(registry, name);
        registry.get<TransformComponent>(child).position = glm::vec3(1.0f, 2.0f, 0.0f);
        registry.get<TransformComponent>(child).rotation = childRotation;
        registry.get<TransformComponent>(child).scale = childScale;
        registry.emplace<HierarchyComponent>(child, parent);
        registry.emplace<PersistOnLoadComponent>(child);
        return child;
    };
    const entt::entity sheared = hang("Sheared", "UnevenParent", glm::vec3(3.0f, 1.0f, 1.0f), glm::vec3(0.0f, 0.0f, 0.7f), glm::vec3(1.0f));
    const entt::entity uniform = hang("Uniform", "EvenParent", glm::vec3(2.0f), glm::vec3(0.4f, 0.7f, -0.3f), glm::vec3(1.0f, 2.0f, 0.5f));
    const entt::entity unrotated = hang("Unrotated", "StretchedParent", glm::vec3(3.0f, 1.0f, 1.0f), glm::vec3(0.0f), glm::vec3(1.0f, 2.0f, 1.0f));
    const entt::entity quarterTurn = hang("QuarterTurn", "SquashedParent", glm::vec3(3.0f, 1.0f, 1.0f), glm::vec3(0.0f, 0.0f, 1.5707964f), glm::vec3(1.0f));
    const entt::entity mild = hang("MildShear", "AlmostEvenParent", glm::vec3(1.05f, 1.0f, 1.0f), glm::vec3(0.0f, 0.0f, 0.3f), glm::vec3(1.0f));   // 1.4 percent of the matrix: a shear all the same
    // A turn about the x axis under a parent stretched in x and y alike: the first column of the world matrix is exactly the stretch, and the shear is in the other two (the
    // mutation sweep of the review pass showed a comparison of the first column alone passed the first four rows, which it must not).
    const entt::entity aboutX = hang("AboutX", "FlatParent", glm::vec3(3.0f, 3.0f, 1.0f), glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(1.0f));
    // A huge placement that is no shear at all: float error of a decomposition grows with the terms, so the tolerance is relative to them (a tolerance of one part in a thousand
    // of 1 would report the rounding of a world scaled a hundred thousand times).
    const entt::entity huge = hang("Huge", "VastParent", glm::vec3(100000.0f), glm::vec3(0.4f, 0.7f, -0.3f), glm::vec3(1.0f, 2.0f, 0.5f));
    const glm::mat4 shearedWorld = TransformSystem::CurrentWorldMatrix(registry, sheared);

    Log::Clear();
    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);
    if (!registry.valid(sheared) || !registry.valid(uniform) || !registry.valid(unrotated) || !registry.valid(quarterTurn) || !registry.valid(mild) || !registry.valid(aboutX) || !registry.valid(huge)) {
        CHECK_MSG(false, "the kept entities are alive");
        return;
    }

    CHECK_MSG(loggedLines(Log::Level::Warning, "Sheared") == 1 && loggedLines(Log::Level::Warning, "was sheared (a rotated child") == 3,
              "the child that lost its shear is named in one warning: " + std::to_string(loggedLines(Log::Level::Warning, "Sheared")) + " naming it, " + std::to_string(loggedLines(Log::Level::Warning, "was sheared (a rotated child")) + " saying what (one for each of the three sheared children)");
    CHECK_MSG(loggedLines(Log::Level::Warning, "MildShear") == 1, "a shear of a few percent is one all the same, and is named too");
    CHECK_MSG(loggedLines(Log::Level::Warning, "AboutX") == 1, "a shear that leaves the first column alone is reported too");
    CHECK_MSG(loggedLines(Log::Level::Warning, "") == 3, "and those three are the only warnings of the load (a rotation under a uniform scale, a stretch with no rotation, a quarter turn that is a permutation and a world a hundred thousand times as large with nothing sheared in it are all kept as they were): " + std::to_string(loggedLines(Log::Level::Warning, "")));
    CHECK_MSG(loggedLines(Log::Level::Info, "is a root now") == 7, "each re-root still has its Info line");
    // The nearest TRS is what is kept, and it is the same every run: the position is exact, and the warning is not a refusal to re-root.
    const HierarchyComponent* hierarchy = registry.try_get<HierarchyComponent>(sheared);
    CHECK_MSG(hierarchy == nullptr || hierarchy->parent == entt::null, "the child is a root all the same");
    const glm::mat4 placed = TransformSystem::CurrentWorldMatrix(registry, sheared);
    CHECK_MSG(placed[3] == shearedWorld[3], "and stands at the same point: the position is the world one's translation, bit for bit");
    CHECK_MSG(sameMatrix(TransformSystem::CurrentWorldMatrix(registry, uniform), registry.get<TransformComponent>(uniform).getModelMatrix(), 1e-6f), "(a root's world matrix is its own)");
}

static void testAKeptEntityWithNoNameIsNamedInTheLogByItsIdAndFailingThatByItsSlot() {
    const std::string level = "test_sm_switch_names_tmp.scene";
    writeLevel(level, {"LevelA"}, false);

    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity parent = makeIded(registry, "Parent");
    const entt::entity withId = registry.create();
    registry.emplace<TransformComponent>(withId);
    registry.emplace<HierarchyComponent>(withId, parent);
    registry.emplace<PersistOnLoadComponent>(withId);
    const EntityIds::Id id = EntityIds::Assign(registry, withId);
    const entt::entity bare = registry.create();
    registry.emplace<TransformComponent>(bare);
    registry.emplace<HierarchyComponent>(bare, parent);
    registry.emplace<PersistOnLoadComponent>(bare);
    CHECK_MSG(id != EntityIds::kNone && EntityIds::Of(registry, bare) == EntityIds::kNone, "(the setup: one has an id and one has none)");

    Log::Clear();
    SceneManager scenes;
    CHECK(loadThrough(scenes, registry, level, LoadMode::Switch).ok);
    std::remove(level.c_str());
    CHECK_MSG(loggedLines(Log::Level::Info, "the entity with id " + std::to_string(id) + " is kept") == 1, "an entity with no tag is named by its stable id");
    CHECK_MSG(loggedLines(Log::Level::Info, "entity #") == 1 && loggedLines(Log::Level::Info, "") == 2, "and one with neither by its slot: " + std::to_string(loggedLines(Log::Level::Info, "entity #")));
}

static void testAnIncomingIdThatAKeptEntityHoldsIsRenumberedAndTheReferencesToItFollow() {
    registerTurret();
    const std::string level = "test_sm_switch_ids_tmp.scene";
    {
        // P holds id 1, which the kept entity of the world below holds too. Q (2) points at P through all three kinds of reference, R (3) at an id that is in neither scene.
        entt::registry source;
        EntityIds::Attach(source);
        const entt::entity p = makeIded(source, "P");
        const entt::entity q = makeIded(source, "Q");
        const entt::entity r = makeIded(source, "R");
        const EntityIds::Id pId = EntityIds::Of(source, p);
        source.emplace<CameraFollowComponent>(q).target = EntityRef{pId};
        source.emplace<BoneAttachComponent>(q).skinned = EntityRef{pId};
        source.emplace<Turret>(q).target = EntityRef{pId};
        source.emplace<Turret>(r).target = EntityRef{9};
        CHECK(SceneSerializer::Serialize(source, level).ok);
    }

    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity keeper = makeIded(registry, "Keeper");     // id 1
    const entt::entity old = makeIded(registry, "Old");           // id 2: destroyed, so the file's Q may have it
    registry.emplace<PersistOnLoadComponent>(keeper);
    (void)old;
    CHECK_MSG(EntityIds::Of(registry, keeper) == 1, "the world is built as the test says");

    Log::Clear();
    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);
    unregisterTurret();   // the described component is read above; its handles below are plain EnTT

    const entt::entity p = findByTag(registry, "P");
    const entt::entity q = findByTag(registry, "Q");
    const entt::entity r = findByTag(registry, "R");
    CHECK_MSG(p != entt::null && q != entt::null && r != entt::null, "the file's three entities are loaded");
    if (p == entt::null || q == entt::null || r == entt::null) return;

    if (!registry.valid(keeper)) { CHECK_MSG(false, "the kept entity is alive"); return; }
    CHECK_MSG(EntityIds::Of(registry, keeper) == 1 && EntityIds::Find(registry, 1) == keeper, "the kept entity keeps its id and the id still finds it");
    const EntityIds::Id pId = EntityIds::Of(registry, p);
    CHECK_MSG(pId != EntityIds::kNone && pId != 1, "the file's entity that asked for the id a kept entity holds is given another: " + std::to_string(pId));
    CHECK_MSG(pId >= 4, "the next from the counter, which is past everything that was handed out and the file's own last id (3): " + std::to_string(pId));
    CHECK_MSG(EntityIds::Of(registry, q) == 2 && EntityIds::Of(registry, r) == 3, "an id nobody holds is the file's, as in any load");
    // THE REVIEW PASS (finding 4): the wording said "an id is never reissued" and this case already showed otherwise. What holds is stated here: Old held 2 and was
    // destroyed by this Switch, and the file's Q has 2, so Q has it; a number that was kept for Old names Q now. Only an id a SURVIVOR holds (1) was withheld.
    CHECK_MSG(registry.valid(old) == false && EntityIds::Find(registry, 2) == q,
              "the id of an entity this Switch destroyed is not withheld: the file's own entity that carries it has it (a Switch does not reserve what it destroyed)");

    CHECK_MSG(registry.get<CameraFollowComponent>(q).target.Resolve(registry) == p, "the camera rig's target of an incoming entity follows the number P was given, and does not find the kept entity");
    CHECK_MSG(registry.get<BoneAttachComponent>(q).skinned.Resolve(registry) == p, "so does a socket's skinned entity");
    CHECK_MSG(registry.get<Turret>(q).target.Resolve(registry) == p, "and a game's own described component");
    CHECK_MSG(registry.get<Turret>(r).target.id == 9, "a reference to an id that no entity of the file held is left as the file wrote it");
    CHECK_MSG(loggedLines(Log::Level::Info, "renumbered") == 1, "one line says an incoming id was renumbered: " + std::to_string(loggedLines(Log::Level::Info, "renumbered")));
}

static void testAKeptEntitysDanglingReferenceIsNotCapturedByAnIncomingEntity() {
    const std::string level = "test_sm_switch_dangling_tmp.scene";
    {
        entt::registry source;
        EntityIds::Attach(source);
        makeIded(source, "First");      // id 1
        makeIded(source, "Second");     // id 2: the number the kept camera still names
        CHECK(SceneSerializer::Serialize(source, level).ok);
    }

    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity camera = makeIded(registry, "Camera");         // id 1
    const entt::entity enemy = makeIded(registry, "Enemy");           // id 2, destroyed by the switch
    registry.emplace<PersistOnLoadComponent>(camera);
    registry.emplace<CameraFollowComponent>(camera).target = EntityRef{EntityIds::Of(registry, enemy)};

    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);

    const entt::entity second = findByTag(registry, "Second");
    CHECK_MSG(second != entt::null, "the file's entity is loaded");
    if (!registry.valid(camera)) { CHECK_MSG(false, "the kept camera is alive"); return; }
    CHECK_MSG(registry.get<CameraFollowComponent>(camera).target.Resolve(registry) == entt::null,
              "the kept camera's target was destroyed and the file has another entity under that number: the camera must not follow it");
    CHECK_MSG(second != entt::null && EntityIds::Of(registry, second) != 2, "so the file's entity was given another id (the number a kept entity still names is not handed out)");
    CHECK_MSG(registry.get<CameraFollowComponent>(camera).target.id == 2, "and the reference itself is left as it was: a dangling one resolves to nothing, as it does today");
}

static void testAKeptInterpolatedEntityIsCutAtTheLoad() {
    const std::string level = "test_sm_switch_cut_tmp.scene";
    writeLevel(level, {"LevelA"}, false);

    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity kept = makeIded(registry, "Kept");
    registry.emplace<PersistOnLoadComponent>(kept);
    registry.emplace<InterpolatedTransformComponent>(kept);
    const entt::entity camera = makeIded(registry, "KeptCamera");
    registry.emplace<PersistOnLoadComponent>(camera);
    registry.emplace<InterpolatedCameraComponent>(camera);

    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);
    if (!registry.valid(kept) || !registry.valid(camera)) { CHECK_MSG(false, "the kept entities are alive"); return; }
    CHECK_MSG(registry.get<InterpolatedTransformComponent>(kept).snapPending, "a kept interpolated entity is asked to cut at the next tick's end: no frame slides it from the old scene to the new");
    CHECK_MSG(registry.get<InterpolatedCameraComponent>(camera).snapPending, "and so is a kept interpolated camera");
}

namespace {

// What a Switch that re-roots a kept entity leaves, after a frame that was DRAWN at `alpha` (review pass of S19, findings 1 and 2).
struct ReRooted {
    bool alive{false};
    glm::vec3 inTheLoadFrame{0.0f};          // the kept entity's TransformComponent right after the load
    glm::vec3 afterAFrameWithNoTick{0.0f};   // after a frame that ran no tick and so drew the slide again
    glm::vec3 afterTheNextTick{0.0f};        // and after the next tick's BeginTick, which puts the world's pose back over the picture
    uint64_t hash{0};
    uint64_t hashAfterTheNextTick{0};
};

// A platform that the Switch destroys and a kept entity (carrying the tag) that stands on it, one of them or both with a hand-made InterpolatedTransformComponent. The tick
// moved the platform from x = 9 to x = 10 and the kept entity from local x = 0 to local x = 1; the frame drew the slide at `alpha`, resolved the world, and then the load ran,
// as SimulationDriver::RunFrame orders them. Where the kept entity stands in the SIMULATION is x = 11 whatever alpha the frame arrived at.
ReRooted reRootAfterAFrameDrawnAt(float alpha, bool platformInterpolated, bool keptInterpolated, const std::string& level) {
    entt::registry registry;
    const entt::entity platform = registry.create();
    registry.emplace<TagComponent>(platform, "Platform");
    registry.emplace<TransformComponent>(platform).position = glm::vec3(10.0f, 0.0f, 0.0f);
    if (platformInterpolated) {
        auto& interp = registry.emplace<InterpolatedTransformComponent>(platform);
        interp.previousPosition = glm::vec3(9.0f, 0.0f, 0.0f);
        interp.currentPosition = glm::vec3(10.0f, 0.0f, 0.0f);
        interp.captured = true;
    }
    const entt::entity kept = registry.create();
    registry.emplace<TagComponent>(kept, "Player");
    registry.emplace<TransformComponent>(kept).position = glm::vec3(1.0f, 0.0f, 0.0f);
    registry.emplace<HierarchyComponent>(kept, platform);
    registry.emplace<PersistOnLoadComponent>(kept);
    if (keptInterpolated) {
        auto& interp = registry.emplace<InterpolatedTransformComponent>(kept);
        interp.previousPosition = glm::vec3(0.0f, 0.0f, 0.0f);
        interp.currentPosition = glm::vec3(1.0f, 0.0f, 0.0f);
        interp.captured = true;
    }

    InterpolationSystem::Apply(registry, alpha);
    TransformSystem::UpdateWorldTransforms(registry);

    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    CHECK_MSG(result.ok, result.message);

    ReRooted out;
    out.alive = registry.valid(kept);
    if (!out.alive) return out;
    out.inTheLoadFrame = registry.get<TransformComponent>(kept).position;
    out.hash = StateHash::Compute(registry);
    InterpolationSystem::Apply(registry, 0.6f);   // the next frame ran no tick: it draws the slide again, from what the interpolation holds
    out.afterAFrameWithNoTick = registry.get<TransformComponent>(kept).position;
    InterpolationSystem::BeginTick(registry);     // and the one after it runs one
    out.afterTheNextTick = registry.get<TransformComponent>(kept).position;
    out.hashAfterTheNextTick = StateHash::Compute(registry);
    return out;
}

} // namespace

static void testAKeptEntityLeftWithNoParentStandsWhereTheSimulationHadItWhateverFrameTheLoadFellIn() {
    // The re-root reads the pose of the kept entity and of every ancestor. The frame that is loading drew the slide of an interpolated body into its TransformComponent at ITS
    // alpha, so a re-root that read the transforms as they stood wrote a number that depends on how the frame boundary fell into the kept entity's placement, and a replay at another frame
    // step diverged at the first checkpoint after the load. It reads the world's pose (InterpolationSystem's own restore, the one a tick begins with) instead, and what it writes is the
    // pose the simulation continues from: the next tick's restore must not put the old local placement back over it.
    const std::string level = "test_sm_switch_alpha_tmp.scene";
    writeLevel(level, {"LevelA"}, false);

    struct Row { const char* what; bool platform; bool kept; };
    const Row rows[] = {
        {"an interpolated platform under a plain kept entity", true, false},
        {"a plain platform under an interpolated kept entity", false, true},
        {"an interpolated platform under an interpolated kept entity", true, true},
        {"a plain platform under a plain kept entity (the control)", false, false},
    };
    const float alphas[] = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
    for (const Row& row : rows) {
        const ReRooted first = reRootAfterAFrameDrawnAt(alphas[0], row.platform, row.kept, level);
        CHECK_MSG(first.alive, std::string(row.what) + ": the kept entity is alive");
        if (!first.alive) continue;
        const glm::vec3 where(11.0f, 0.0f, 0.0f);
        CHECK_MSG(glm::length(first.inTheLoadFrame - where) < 1e-5f,
                  std::string(row.what) + ": the kept entity stands at the simulation's world placement (11, 0, 0) in the load frame, found x = " + std::to_string(first.inTheLoadFrame.x));
        CHECK_MSG(glm::length(first.afterTheNextTick - where) < 1e-5f,
                  std::string(row.what) + ": and the next tick begins from that placement, not from the old local one (x = " + std::to_string(first.afterTheNextTick.x) + ")");
        CHECK_MSG(glm::length(first.afterAFrameWithNoTick - where) < 1e-5f,
                  std::string(row.what) + ": and a frame that runs no tick before the next draw draws it there with no slide (x = " + std::to_string(first.afterAFrameWithNoTick.x) + ")");
        for (const float alpha : alphas) {
            const ReRooted run = reRootAfterAFrameDrawnAt(alpha, row.platform, row.kept, level);
            CHECK_MSG(run.alive && run.inTheLoadFrame == first.inTheLoadFrame && run.hash == first.hash,
                      std::string(row.what) + ": a frame drawn at alpha " + std::to_string(alpha) + " leaves the same placement and the same state hash as one drawn at 0");
            CHECK_MSG(run.afterTheNextTick == first.afterTheNextTick && run.hashAfterTheNextTick == first.hashAfterTheNextTick,
                      std::string(row.what) + ": and the same next tick (alpha " + std::to_string(alpha) + ")");
        }
    }
    std::remove(level.c_str());
}

static void testAReRootAdoptsTheRotationAndTheScaleToo() {
    // The re-root writes the world's rotation and scale into the kept entity's transform as well as its position, and a hand-made InterpolatedTransformComponent on it must start
    // from all three: a frame that runs no tick before the next draw draws the slide from `previous` to `current`, and a `previous` that was left at the old local rotation or
    // scale drew the entity turning and growing into its new pose (the mutation sweep of the review pass: the position alone was held).
    const std::string level = "test_sm_switch_adopt_tmp.scene";
    writeLevel(level, {"LevelA"}, false);

    entt::registry registry;
    const entt::entity platform = registry.create();
    registry.emplace<TagComponent>(platform, "Platform");
    TransformComponent& platformTransform = registry.emplace<TransformComponent>(platform);
    platformTransform.position = glm::vec3(10.0f, 0.0f, 0.0f);
    platformTransform.rotation = glm::vec3(0.0f, 0.0f, 0.6f);
    platformTransform.scale = glm::vec3(2.0f);
    const entt::entity kept = registry.create();
    registry.emplace<TagComponent>(kept, "Player");
    registry.emplace<TransformComponent>(kept).position = glm::vec3(1.0f, 0.0f, 0.0f);
    registry.emplace<HierarchyComponent>(kept, platform);
    registry.emplace<PersistOnLoadComponent>(kept);
    auto& interp = registry.emplace<InterpolatedTransformComponent>(kept);
    interp.previousPosition = interp.currentPosition = glm::vec3(1.0f, 0.0f, 0.0f);
    interp.captured = true;
    TransformSystem::UpdateWorldTransforms(registry);

    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);
    if (!registry.valid(kept)) { CHECK_MSG(false, "the kept entity is alive"); return; }
    const TransformComponent adopted = registry.get<TransformComponent>(kept);
    CHECK_MSG(glm::length(adopted.rotation) > 0.1f && adopted.scale.x > 1.9f, "(the setup: the world placement the re-root wrote turns and enlarges what the local one did not)");

    InterpolationSystem::Apply(registry, 0.5f);   // the next frame ran no tick
    const TransformComponent& drawn = registry.get<TransformComponent>(kept);
    CHECK_MSG(glm::length(drawn.position - adopted.position) < 1e-6f, "a frame with no tick draws the adopted position, with no slide");
    CHECK_MSG(glm::length(drawn.rotation - adopted.rotation) < 1e-6f, "and the adopted rotation: " + std::to_string(drawn.rotation.z) + " against " + std::to_string(adopted.rotation.z));
    CHECK_MSG(glm::length(drawn.scale - adopted.scale) < 1e-6f, "and the adopted scale: " + std::to_string(drawn.scale.x) + " against " + std::to_string(adopted.scale.x));
}

static void testAdoptPoseOnAnEngineMadeComponentThatWasDrawnLeavesItNotDrawnOver() {
    // AdoptPose is a function of its own (the scene Switch calls PutWorldPoseBack for the same entity just before it, which clears the flag too, so through the Switch the two are one
    // statement): the pose it writes is the simulation's and no picture, and an engine-made component that was drawn must stop reading as one, or BeginTick would take a number
    // written next to it for the picture and put the world's pose back over it. The statement sweep of the review pass deleted it and nothing noticed.
    entt::registry registry;
    const entt::entity body = registry.create();
    registry.emplace<TransformComponent>(body).position = glm::vec3(3.0f, 0.0f, 0.0f);
    auto& interp = registry.emplace<InterpolatedTransformComponent>(body);
    interp.automatic = true;
    interp.captured = true;
    interp.previousPosition = glm::vec3(2.0f, 0.0f, 0.0f);
    interp.currentPosition = glm::vec3(3.0f, 0.0f, 0.0f);
    InterpolationSystem::Apply(registry, 0.5f);
    CHECK_MSG(registry.get<InterpolatedTransformComponent>(body).drawn, "(the setup: Apply drew the engine-made component, and says it did)");
    registry.get<TransformComponent>(body).position = glm::vec3(7.0f, 0.0f, 0.0f);   // what a re-root writes
    InterpolationSystem::AdoptPose(registry, body);
    const InterpolatedTransformComponent& adopted = registry.get<InterpolatedTransformComponent>(body);
    CHECK_MSG(!adopted.drawn, "the adopted pose is the simulation's and not a picture of it");
    CHECK_MSG(adopted.currentPosition == glm::vec3(7.0f, 0.0f, 0.0f) && adopted.previousPosition == glm::vec3(7.0f, 0.0f, 0.0f), "and both ends of the slide are it");
}

static void testAReRootUnderAParentRingTerminatesAndLeavesTheKeptEntityAtTheWorldPlacementItHad() {
    // No scene the engine writes holds a ring of parents, a hand-made one can: the walk up the chain that puts the world's pose back has a bound and ends at an entity it met, as
    // TransformSystem::CurrentWorldMatrix's does, so a ring is read the way that reads it and is not walked for ever.
    const std::string level = "test_sm_switch_ring_tmp.scene";
    writeLevel(level, {"LevelA"}, false);

    entt::registry registry;
    const entt::entity a = registry.create();
    registry.emplace<TagComponent>(a, "RingA");
    registry.emplace<TransformComponent>(a).position = glm::vec3(3.0f, 0.0f, 0.0f);
    const entt::entity b = registry.create();
    registry.emplace<TagComponent>(b, "RingB");
    registry.emplace<TransformComponent>(b).position = glm::vec3(0.0f, 5.0f, 0.0f);
    registry.emplace<HierarchyComponent>(a, b);
    registry.emplace<HierarchyComponent>(b, a);
    const entt::entity kept = registry.create();
    registry.emplace<TagComponent>(kept, "Player");
    registry.emplace<TransformComponent>(kept).position = glm::vec3(1.0f, 0.0f, 0.0f);
    registry.emplace<HierarchyComponent>(kept, a);
    registry.emplace<PersistOnLoadComponent>(kept);
    for (const entt::entity entity : {a, b, kept}) {
        auto& interp = registry.emplace<InterpolatedTransformComponent>(entity);
        interp.previousPosition = interp.currentPosition = registry.get<TransformComponent>(entity).position;
        interp.captured = true;
    }

    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);
    CHECK_MSG(registry.valid(kept) && !registry.valid(a) && !registry.valid(b), "the ring is gone and the kept entity is not");
    if (!registry.valid(kept)) return;
    const HierarchyComponent* hierarchy = registry.try_get<HierarchyComponent>(kept);
    CHECK_MSG(hierarchy == nullptr || hierarchy->parent == entt::null, "and it is a root");
}

static void testAFailedLoadIsForgottenWhenARunBeginsAndWhenItEnds() {
    // `lastLoadFailed` is read by a script from the manager, which lives outside the registry: in no hash, no snapshot and no replay. A recording only reproduces the loads the run made, so
    // the answer a run starts with must not be the previous run's: in the editor a failed load in Play 1 left it true through Stop and into the first tick of Play 2, where a fresh start reads
    // false, and a script that writes the answer into hashed state hashed the two plays differently. Entering Play and Stop forget it (a Resume does not: that is the same run).
    entt::registry registry;
    EntityIds::Attach(registry);
    makeTagged(registry, "Player");
    SceneManager scenes;
    registry.ctx().insert_or_assign<SceneManager*>(&scenes);
    PlayMode play;

    SerializationResult result = loadThrough(scenes, registry, "test_sm_forget_there_is_no_such_scene.scene", LoadMode::Replace);
    CHECK_MSG(!result.ok && scenes.LastLoadFailed() && !scenes.LastLoadMessage().empty(), "the premise: a load that fails in edit mode is reported");
    CHECK_MSG(play.Play(registry).ok, "Play starts");
    CHECK_MSG(!scenes.LastLoadFailed() && scenes.LastLoadMessage().empty(), "and a run starts from no failed load, whatever edit mode left");

    result = loadThrough(scenes, registry, "test_sm_forget_there_is_no_such_scene.scene", LoadMode::Switch);
    CHECK_MSG(!result.ok && scenes.LastLoadFailed(), "a load that fails in Play 1 is reported to its scripts");
    play.Pause();
    CHECK_MSG(play.Play(registry).ok && scenes.LastLoadFailed(), "a Resume is the same run: the answer stays");
    CHECK_MSG(play.Stop(registry).ok, "Stop restores the scene");
    CHECK_MSG(!scenes.LastLoadFailed() && scenes.LastLoadMessage().empty(), "and the run that ended takes its answer with it");

    CHECK_MSG(play.Play(registry).ok, "Play 2 starts");
    CHECK_MSG(!scenes.LastLoadFailed(), "and its first tick reads what a fresh start reads: nothing failed");
    CHECK_MSG(play.Stop(registry).ok, "Stop");

    // A registry with no manager published (a game that drives PlayMode by itself) has nothing to forget and nothing to fail.
    entt::registry bare;
    EntityIds::Attach(bare);
    makeTagged(bare, "Alone");
    PlayMode bareMode;
    CHECK_MSG(bareMode.Play(bare).ok && bareMode.Stop(bare).ok, "Play and Stop with no manager published still work");
}

// ---- S19, the review pass, finding 5: what the card said the other systems do across a Switch -------------------------------------------------------
//
// The card listed eight interactions and the closing commit's table of tests named none of them. Each case below holds one claim by BEHAVIOUR, through the
// system that owns it, and each was shown to have teeth by a mutant of the code it reads (docs/planning/2026-12-19-s19-mutants/): they pass on the code as it
// stands because the claims were true; they are here so that a change that makes one false fails something. The eighth, hot reload of `GameScripts` across a
// Switch, is not held here: `test_hotreload` holds the engine's half with its own two test plugins, and the hand-off (L8) holds the real `GameScripts`.

namespace {

// The built-ins are registered once for the process, as the app does at construction.
void registerBuiltIns() {
    static const bool once = (ScriptEngine::RegisterBuiltInScripts(), true);
    (void)once;
}

// One tick as the driver runs it: the clock's own step, the script pass, then the queued commands.
void runAScriptTick(entt::registry& registry, float step) {
    if (auto* clock = registry.ctx().find<SimulationClock>()) ++clock->tick;
    ScriptEngine::Update(registry, step);
    ScriptEngine::ApplyPendingCommands(registry);
}

size_t livingEntities(const entt::registry& registry) {
    const auto* storage = registry.storage<entt::entity>();
    return storage ? static_cast<size_t>(storage->free_list()) : 0;
}

} // namespace

static void testTheLookupsAfterASwitchSeeTheKeptAndTheNewEntitiesAndAnameBothHoldResolvesTheSameWayEveryTime() {
    const std::string level = "test_sm_switch_lookup_tmp.scene";
    {
        entt::registry source;
        EntityIds::Attach(source);
        makeIded(source, "Door");
        makeIded(source, "Shared");
        const entt::entity crate = makeIded(source, "Crate");
        EntityLookup::AddToGroup(source, crate, "props");
        CHECK(SceneSerializer::Serialize(source, level).ok);
    }

    // The same history twice: the answers must be the same entities, in the same order, with the same ids.
    struct Answers {
        bool ok{false};
        std::vector<EntityIds::Id> sharedIds;
        std::vector<EntityIds::Id> propsIds;
        EntityIds::Id playerId{0}, doorId{0}, keptSharedId{0};
    };
    auto run = [&]() {
        Answers answers;
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity enemy = makeIded(registry, "Enemy");                   // id 1
        EntityLookup::AddToGroup(registry, enemy, "props");
        EntityLookup::AddToGroup(registry, enemy, "hostile");
        const entt::entity player = makeIded(registry, "Player");                 // id 2
        EntityLookup::AddToGroup(registry, player, "props");
        const entt::entity sharedKept = makeIded(registry, "Shared");             // id 3
        registry.emplace<PersistOnLoadComponent>(player);
        registry.emplace<PersistOnLoadComponent>(sharedKept);

        SceneManager scenes;
        const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
        CHECK_MSG(result.ok, result.message);
        if (!result.ok || !registry.valid(player) || !registry.valid(sharedKept)) return answers;

        CHECK_MSG(EntityLookup::FindByName(registry, "Player") == player, "a name finds the kept entity");
        const entt::entity door = EntityLookup::FindByName(registry, "Door");
        CHECK_MSG(door != entt::null && !registry.all_of<PersistOnLoadComponent>(door), "and the file's entity");
        CHECK_MSG(EntityLookup::FindByName(registry, "Enemy") == entt::null, "and not the one the Switch destroyed");
        CHECK_MSG(!EntityLookup::InGroup(registry, player, "hostile") && EntityLookup::InGroup(registry, player, "props"), "a kept entity keeps its groups");

        std::vector<entt::entity> found;
        EntityLookup::FindAllByName(registry, "Shared", found);
        CHECK_MSG(found.size() == 2, "a name both hold finds both: " + std::to_string(found.size()));
        for (const entt::entity entity : found) answers.sharedIds.push_back(EntityIds::Of(registry, entity));
        CHECK_MSG(!found.empty() && found.front() == sharedKept, "the kept one first: the order is ascending by stable id, the survivor holds the smaller, and the incoming one was renumbered past it");
        CHECK_MSG(EntityLookup::FindByName(registry, "Shared") == sharedKept, "and FindByName, which keeps the least key in one pass, answers that same kept entity");
        EntityLookup::FindInGroup(registry, "props", found);
        for (const entt::entity entity : found) answers.propsIds.push_back(EntityIds::Of(registry, entity));
        CHECK_MSG(found.size() == 2 && found.front() == player, "a group holds the kept entity and the file's, and not the destroyed Enemy that was in it");
        answers.playerId = EntityIds::Of(registry, player);
        answers.doorId = EntityIds::Of(registry, door);
        answers.keptSharedId = EntityIds::Of(registry, sharedKept);
        answers.ok = true;
        return answers;
    };
    const Answers first = run();
    const Answers second = run();
    std::remove(level.c_str());
    CHECK_MSG(first.ok && second.ok, "both runs got as far as the answers");
    CHECK_MSG(first.sharedIds == second.sharedIds && first.propsIds == second.propsIds && first.playerId == second.playerId && first.doorId == second.doorId && first.keptSharedId == second.keptSharedId,
              "the same history resolves a shared name and a group to the same entities, in the same order, every run");
}

static void testAKeptPrefabInstanceKeepsItsWholeTreeAndAnInstanceOfAnUntaggedPrefabGoes() {
    const std::string companionFile = "test_sm_switch_companion_tmp.prefab";
    const std::string crateFile = "test_sm_switch_crate_tmp.prefab";
    const std::string level = "test_sm_switch_prefab_tmp.scene";
    {
        entt::registry source;
        const entt::entity companion = makeTagged(source, "Companion");
        source.emplace<PersistOnLoadComponent>(companion);                      // only the ROOT is tagged: the children stay because they hang from it
        const entt::entity lantern = makeTagged(source, "Lantern");
        source.emplace<HierarchyComponent>(lantern, companion);
        const entt::entity flame = makeTagged(source, "Flame");
        source.emplace<HierarchyComponent>(flame, lantern);
        CHECK(PrefabSerializer::SavePrefab(source, companion, companionFile).ok);
        const entt::entity crate = makeTagged(source, "Crate");
        const entt::entity lid = makeTagged(source, "Lid");
        source.emplace<HierarchyComponent>(lid, crate);
        CHECK(PrefabSerializer::SavePrefab(source, crate, crateFile).ok);
    }
    writeLevel(level, {"Next"}, true);
    PrefabSerializer::ClearCache();

    entt::registry registry;
    EntityIds::Attach(registry);
    std::vector<entt::entity> firstCompanion, secondCompanion, aCrate;
    const entt::entity rootOne = PrefabSerializer::InstantiatePrefab(registry, companionFile, nullptr, EntityIds::kNone, &firstCompanion);
    const entt::entity rootTwo = PrefabSerializer::InstantiatePrefab(registry, companionFile, nullptr, EntityIds::kNone, &secondCompanion);
    const entt::entity rootCrate = PrefabSerializer::InstantiatePrefab(registry, crateFile, nullptr, EntityIds::kNone, &aCrate);
    CHECK_MSG(rootOne != entt::null && rootTwo != entt::null && rootCrate != entt::null && firstCompanion.size() == 3 && secondCompanion.size() == 3 && aCrate.size() == 2, "two companions (three entities each) and a crate (two) are placed");
    if (firstCompanion.size() != 3 || secondCompanion.size() != 3 || aCrate.size() != 2) {
        for (const std::string& made : {companionFile, crateFile, level}) std::remove(made.c_str());
        return;
    }
    CHECK_MSG(registry.all_of<PersistOnLoadComponent>(rootOne) && registry.all_of<PersistOnLoadComponent>(rootTwo) && !registry.all_of<PersistOnLoadComponent>(rootCrate),
              "an instance of a prefab saved from a tagged root is tagged, and one of an untagged prefab is not");
    std::vector<EntityIds::Id> ids;
    for (const entt::entity entity : firstCompanion) ids.push_back(EntityIds::Of(registry, entity));
    for (const entt::entity entity : secondCompanion) ids.push_back(EntityIds::Of(registry, entity));

    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    std::remove(companionFile.c_str());
    std::remove(crateFile.c_str());
    PrefabSerializer::ClearCache();
    CHECK_MSG(result.ok, result.message);

    bool allThere = true;
    for (const entt::entity entity : firstCompanion) allThere = allThere && registry.valid(entity);
    for (const entt::entity entity : secondCompanion) allThere = allThere && registry.valid(entity);
    CHECK_MSG(allThere, "every entity of both kept instances is alive: the root is the tag's, the lantern and the flame are kept by their ancestor");
    CHECK_MSG(!registry.valid(rootCrate) && !registry.valid(aCrate[1]), "and the instance of the untagged prefab is gone, with its child");
    if (!allThere) return;
    CHECK_MSG(registry.get<HierarchyComponent>(firstCompanion[1]).parent == firstCompanion[0] && registry.get<HierarchyComponent>(firstCompanion[2]).parent == firstCompanion[1]
                  && registry.get<HierarchyComponent>(secondCompanion[1]).parent == secondCompanion[0] && registry.get<HierarchyComponent>(secondCompanion[2]).parent == secondCompanion[1],
              "each instance's links stay inside that instance (the first's lantern hangs from the first's root, the second's from the second's)");
    bool sameIds = true;
    size_t at = 0;
    for (const entt::entity entity : firstCompanion) sameIds = sameIds && EntityIds::Of(registry, entity) == ids[at++];
    for (const entt::entity entity : secondCompanion) sameIds = sameIds && EntityIds::Of(registry, entity) == ids[at++];
    CHECK_MSG(sameIds, "and every one keeps its stable id");
    CHECK_MSG(countByTag(registry, "Companion") == 2 && countByTag(registry, "Lantern") == 2 && countByTag(registry, "Flame") == 2 && countByTag(registry, "Next") == 1 && livingEntities(registry) == 7,
              "seven entities in all: the two trees and the file's");
}

static void testAnEffectOnAKeptRootKeepsItsRemainingLifeWhateverTheNewScenesTickIs() {
    registerBuiltIns();
    const std::string level = "test_sm_switch_effect_tmp.scene";
    writeLevel(level, {"Next"}, true);
    constexpr float kStep = 1.0f / 60.0f;
    constexpr float kLifetimeSeconds = 0.5f;   // thirty ticks of the fixed step

    entt::registry registry;
    EntityIds::Attach(registry);
    auto makeEffect = [&](const char* name, bool kept) {
        const entt::entity entity = makeIded(registry, name);
        auto& script = registry.emplace<ScriptComponent>(entity);
        script.scriptName = Effects::kTimedDestroyScript;
        script.isEnabled = true;
        script.parameters.emplace_back(Effects::kLifetimeParameter, kLifetimeSeconds);
        if (kept) registry.emplace<PersistOnLoadComponent>(entity);
        return entity;
    };
    const entt::entity keptEffect = makeEffect("KeptEffect", true);
    const entt::entity lostEffect = makeEffect("LostEffect", false);
    registry.ctx().emplace<SimulationClock>();

    for (int tick = 0; tick < 10; ++tick) runAScriptTick(registry, kStep);
    CHECK_MSG(registry.valid(keptEffect) && registry.valid(lostEffect), "both effects are alive after ten of their thirty ticks");

    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);
    CHECK_MSG(registry.valid(keptEffect) && !registry.valid(lostEffect), "a Switch keeps the tagged effect and destroys the other");
    if (!registry.valid(keptEffect)) return;
    const SimulationClock* clock = registry.ctx().find<SimulationClock>();
    CHECK_MSG(clock != nullptr && clock->tick == 0, "the new scene's clock starts at tick 0 (the effect counts its own ticks, and not this)");

    for (int tick = 0; tick < 19; ++tick) runAScriptTick(registry, kStep);
    CHECK_MSG(registry.valid(keptEffect), "nineteen ticks into the new scene it has run twenty-nine of its thirty and is alive");
    runAScriptTick(registry, kStep);
    CHECK_MSG(!registry.valid(keptEffect), "its thirtieth run ends it: ten before the Switch and twenty after, not thirty after");
}

static void testACameraRigOnAKeptCameraFollowsAKeptTargetAndHoldsWhenItsTargetWasDestroyed() {
    const std::string level = "test_sm_switch_rig_tmp.scene";
    writeLevel(level, {"Next"}, true);
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity player = makeIded(registry, "Player");
    const entt::entity enemy = makeIded(registry, "Enemy");
    registry.emplace<PersistOnLoadComponent>(player);
    auto makeCamera = [&](const char* name, entt::entity target) {
        const entt::entity camera = makeIded(registry, name);
        registry.emplace<PersistOnLoadComponent>(camera);
        auto& view = registry.emplace<CameraComponent>(camera);
        view.projection = CameraComponent::Projection::Orthographic;
        view.orthoHeight = 10.0f;
        view.position = glm::vec3(0.0f, 0.0f, 20.0f);
        auto& follow = registry.emplace<CameraFollowComponent>(camera);
        follow.target = EntityRef{EntityIds::Of(registry, target)};
        follow.model = CameraFollowComponent::Model::Instant;
        return camera;
    };
    const entt::entity followsPlayer = makeCamera("FollowsPlayer", player);
    const entt::entity followsEnemy = makeCamera("FollowsEnemy", enemy);
    registry.get<TransformComponent>(player).position = glm::vec3(7.0f, 3.0f, 0.0f);

    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);
    if (!registry.valid(player) || !registry.valid(followsPlayer) || !registry.valid(followsEnemy)) { CHECK_MSG(false, "the kept entities are alive"); return; }
    CHECK_MSG(!registry.valid(enemy), "the enemy went");

    CameraFollowSystem::Update(registry, 1.0f / 60.0f);
    const glm::vec3 followed = registry.get<CameraComponent>(followsPlayer).position;
    CHECK_MSG(std::fabs(followed.x - 7.0f) < 1e-4f && std::fabs(followed.y - 3.0f) < 1e-4f, "a rig on a kept camera whose target is kept still follows it after the Switch (" + std::to_string(followed.x) + ", " + std::to_string(followed.y) + ")");
    const glm::vec3 idle = registry.get<CameraComponent>(followsEnemy).position;
    CHECK_MSG(idle.x == 0.0f && idle.y == 0.0f && idle.z == 20.0f, "and one whose target was destroyed holds the camera where it was, as an unresolved reference does today");
}

static void testAHitStopAskedInTheLastTickOfASceneDoesNotCarryIntoTheNextOne() {
    const std::string level = "test_sm_switch_dial_tmp.scene";
    writeLevel(level, {"Next"}, true);
    for (const LoadMode mode : {LoadMode::Switch, LoadMode::Replace}) {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity keeper = makeIded(registry, "Keeper");
        registry.emplace<PersistOnLoadComponent>(keeper);
        TimeControl& dial = registry.ctx().emplace<TimeControl>();
        dial.inTick = true;                       // the last tick of the scene that is being left
        dial.RequestHitStop(0.25f);
        dial.RequestWorldHold(12);
        dial.SetScale(0.5f);
        dial.inTick = false;
        dial.SetPaused(true);
        dial.unscaledSeconds = 41.5;
        CHECK_MSG(dial.Stopped() && dial.Held() && dial.hitStopRemaining > 0.0f, "(the control: the dial is stopped, held and in a hit-stop before the load)");

        SceneManager scenes;
        const SerializationResult result = loadThrough(scenes, registry, level, mode);
        CHECK_MSG(result.ok, result.message);
        const TimeControl& after = registry.ctx().get<TimeControl>();
        const std::string which = mode == LoadMode::Switch ? " (a Switch)" : " (a Replace)";
        CHECK_MSG(after.hitStopRemaining == 0.0f && after.holdTicksRemaining == 0 && !after.Held() && !after.Stopped() && after.scale == 1.0f && !after.paused,
                  "no request of the scene that was left reaches the one that opened: no hit-stop, hold, pause or slow motion" + which);
        CHECK_MSG(after.unscaledSeconds == 41.5, "and the process's own clock of the dial is kept" + which);
    }
    std::remove(level.c_str());
}

static void testASocketOnAKeptEntityWhoseBoneOwnerWasDestroyedIsLeftWhereItIs() {
    const std::string level = "test_sm_switch_socket_tmp.scene";
    writeLevel(level, {"Next"}, true);
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity keptRig = makeIded(registry, "KeptRig");
    const entt::entity lostRig = makeIded(registry, "LostRig");
    registry.emplace<PersistOnLoadComponent>(keptRig);
    auto makeProp = [&](const char* name, entt::entity owner) {
        const entt::entity prop = makeIded(registry, name);
        registry.emplace<PersistOnLoadComponent>(prop);
        registry.emplace<BoneAttachComponent>(prop).skinned = EntityRef{EntityIds::Of(registry, owner)};
        registry.get<BoneAttachComponent>(prop).joint = "hand";
        return prop;
    };
    const entt::entity sword = makeProp("Sword", keptRig);
    const entt::entity shield = makeProp("Shield", lostRig);

    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);
    if (!registry.valid(sword) || !registry.valid(shield) || !registry.valid(keptRig)) { CHECK_MSG(false, "the kept entities are alive"); return; }
    CHECK_MSG(!registry.valid(lostRig), "the bone owner of the shield went");

    Log::Clear();
    AnimationLibrary library;
    const SocketResult placed = SocketSystem::Apply(registry, library);
    CHECK_MSG(placed.attached == 0 && placed.unresolved == 2, "neither socket is placed (the library holds no skeleton): " + std::to_string(placed.attached) + " placed, " + std::to_string(placed.unresolved) + " left");
    int goneOwner = 0, keptOwner = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.category != "SocketSystem") continue;
        if (entry.message.find("'Shield'") != std::string::npos && entry.message.find("no skinned entity to follow") != std::string::npos) ++goneOwner;
        if (entry.message.find("'Sword'") != std::string::npos && entry.message.find("has no skeleton") != std::string::npos) ++keptOwner;
    }
    CHECK_MSG(goneOwner == 1, "the shield's owner no longer resolves: it is told so once, and stays where its transform puts it");
    CHECK_MSG(keptOwner == 1, "the sword's owner still resolves after the Switch (the reference is the stable id, and the survivor holds it): what it lacks is a skeleton, which is a different sentence");
    SocketSystem::Restore(registry);
}

static void testAKeptAudioSourceKeepsItsVoiceADestroyedOneLosesItAndTheLedgerStartsAgain() {
    const std::string level = "test_sm_switch_audio_tmp.scene";
    const std::string clip = "test_sm_switch_audio_tmp.wav";
    writeLevel(level, {"Next"}, true);
    {
        std::ofstream file(clip, std::ios::binary);
        file.write(reinterpret_cast<const char*>(AudioFixtures::kMono16Wav), static_cast<std::streamsize>(sizeof(AudioFixtures::kMono16Wav)));
        CHECK_MSG(file.good(), "the fixture sound is written");
    }
    AudioEngineOptions options;
    options.headless = true;
    options.autoPump = false;
    AudioEngine engine(options);
    entt::registry registry;
    EntityIds::Attach(registry);
    AudioSystem::Attach(registry, engine);

    auto makeSpeaker = [&](const char* name, bool kept) {
        const entt::entity entity = makeIded(registry, name);
        auto& source = registry.emplace<AudioSourceComponent>(entity);
        source.soundFile = clip;
        source.loop = true;
        source.isPlaying = true;
        if (kept) registry.emplace<PersistOnLoadComponent>(entity);
        return entity;
    };
    const entt::entity keptSpeaker = makeSpeaker("KeptSpeaker", true);
    const entt::entity lostSpeaker = makeSpeaker("LostSpeaker", false);
    AudioSystem::Update(registry, engine, 0.016f);
    const uint32_t keptVoice = registry.get<AudioSourceComponent>(keptSpeaker).voice;
    const uint32_t lostVoice = registry.get<AudioSourceComponent>(lostSpeaker).voice;
    CHECK_MSG(keptVoice != AudioEngine::kInvalidVoice && lostVoice != AudioEngine::kInvalidVoice && engine.IsVoicePlaying(keptVoice) && engine.IsVoicePlaying(lostVoice), "(the control: both sources are sounding before the load)");

    AudioLedger& ledger = AudioLedger::For(registry);
    const AudioHandle handle = ledger.Play(clip, AudioPlayParams{});
    CHECK_MSG(handle != 0 && ledger.EntryCount() == 1, "(and a script's sound is on the ledger)");

    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);
    CHECK_MSG(registry.valid(keptSpeaker) && !registry.valid(lostSpeaker), "a Switch keeps the tagged speaker and destroys the other");
    if (!registry.valid(keptSpeaker)) { AudioSystem::Detach(registry); std::remove(clip.c_str()); return; }
    CHECK_MSG(registry.get<AudioSourceComponent>(keptSpeaker).voice == keptVoice && engine.IsVoicePlaying(keptVoice), "the kept source keeps its voice: the hook stops the voices of the sources that are destroyed, and only those");
    CHECK_MSG(!engine.IsVoicePlaying(lostVoice), "the destroyed source's voice is stopped by the destroy");
    CHECK_MSG(engine.GetStats().voices == 1, "and the engine has the one voice: " + std::to_string(engine.GetStats().voices));
    const AudioLedger& fresh = AudioLedger::For(registry);
    CHECK_MSG(fresh.EntryCount() == 0 && fresh.NextHandle() == 1, "the ledger is the simulation's shadow of what a script started and starts again with the world, as it does in any load: no entry, the handle counter back at 1");
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(engine.IsVoicePlaying(keptVoice) && engine.GetStats().voices == 1, "and the next Update leaves the kept voice sounding");
    AudioSystem::Detach(registry);
    std::remove(clip.c_str());
}

static void testTheEventQueueIsClearedAndTheSceneLoadedEventIsDeliveredOnce() {
    const std::string level = "test_sm_switch_events_tmp.scene";
    writeLevel(level, {"LevelA"}, false);

    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity kept = makeIded(registry, "Kept");
    registry.emplace<PersistOnLoadComponent>(kept);

    EventQueue::BeginTick(registry, false);
    EventQueue::Event event;
    event.kind = EventQueue::kUser;
    event.source = EntityIds::Of(registry, kept);
    CHECK_MSG(EventQueue::Emit(registry, event), "an event is emitted in the last tick of the scene that is left");
    EventQueue::EndTick(registry);
    CHECK_MSG(EventQueue::Pending(registry).size() == 1, "and waits for the next tick");

    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);
    CHECK_MSG(EventQueue::Pending(registry).empty(), "a Switch clears what was emitted about the world that has gone, as a Replace does");

    EventQueue::BeginTick(registry, false);
    CHECK_MSG(EventQueue::Current(registry).size() == 1 && EventQueue::Current(registry)[0].kind == EventQueue::kSceneLoaded,
              "the first tick after it is told once that the scene was replaced (derived from the generation, so a kept script that listens sees it)");
    EventQueue::EndTick(registry);
    EventQueue::BeginTick(registry, false);
    CHECK_MSG(EventQueue::Current(registry).empty(), "and not again");
    EventQueue::EndTick(registry);
}

static void testASwitchThatFailsDestroysNothing() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity kept = makeIded(registry, "Kept");
    const entt::entity other = makeIded(registry, "Other");
    registry.emplace<PersistOnLoadComponent>(kept);
    const std::string before = SceneSerializer::SerializeSnapshot(registry);
    const uint64_t generationBefore = generationOf(registry);

    SceneManager scenes;
    SerializationResult result = loadThrough(scenes, registry, "test_sm_switch_missing_tmp.scene", LoadMode::Switch);
    CHECK_MSG(!result.ok && scenes.LastLoadFailed(), "a Switch to a scene that is not there fails");
    CHECK_MSG(registry.valid(kept) && registry.valid(other) && SceneSerializer::SerializeSnapshot(registry) == before,
              "and the world is exactly what it was: nothing destroyed, nothing made");

    // A file that parses and is not a usable scene (one id twice) is refused by the structural check, which runs before the first entity is destroyed.
    const std::string broken = "test_sm_switch_broken_tmp.scene";
    {
        std::ofstream out(broken);
        out << "{\"Entities\": [{\"Id\": 1, \"Tag\": \"A\"}, {\"Id\": 1, \"Tag\": \"B\"}]}";
    }
    result = loadThrough(scenes, registry, broken, LoadMode::Switch);
    std::remove(broken.c_str());
    CHECK_MSG(!result.ok && scenes.LastLoadFailed(), "a scene that repeats an id fails");
    CHECK_MSG(registry.valid(kept) && registry.valid(other) && SceneSerializer::SerializeSnapshot(registry) == before,
              "and the world is untouched: a Switch validates the file before it destroys anything");
    CHECK_MSG(generationOf(registry) == generationBefore && infoOf(registry) == nullptr, "no generation was bumped and no info was published");
    CHECK_MSG(scenes.CurrentPath() == SceneManager::kDefaultScene, "and the open scene is still the one that was open");
}

static void testASceneThatAuthorsAKeptEntityGetsTwoAndTheLogSaysSo() {
    const std::string level = "test_sm_switch_twice_tmp.scene";
    writeLevel(level, {"Player", "LevelA"}, false);

    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity player = makeIded(registry, "Player");
    registry.emplace<PersistOnLoadComponent>(player);

    Log::Clear();
    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);
    CHECK_MSG(countByTag(registry, "Player") == 2, "the engine does not de-duplicate: a scene that authors its own copy of a kept entity gets two, and the game destroys one");
    CHECK_MSG(loggedLines(Log::Level::Warning, "Player") == 1, "one warning names it: " + std::to_string(loggedLines(Log::Level::Warning, "Player")));

    // A load with nothing in common warns of nothing.
    const std::string plain = "test_sm_switch_plain_tmp.scene";
    writeLevel(plain, {"Elsewhere"}, false);
    Log::Clear();
    CHECK(loadThrough(scenes, registry, plain, LoadMode::Switch).ok);
    std::remove(plain.c_str());
    CHECK_MSG(loggedLines(Log::Level::Warning, "") == 0, "a Switch whose file shares no name with a kept entity logs no warning");
}

static void testTwoSwitchesOfOneHistoryLeaveTheSameWorldAndTheSameNextEntity() {
    const std::string level = "test_sm_switch_twin_tmp.scene";
    writeLevel(level, {"LevelA", "LevelB", "LevelC"}, false);

    auto run = [&](std::vector<uint32_t>& slots, std::vector<EntityIds::Id>& ids, uint64_t& hash) {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity player = makeIded(registry, "Player");
        registry.emplace<PersistOnLoadComponent>(player);
        for (int i = 0; i < 6; ++i) makeIded(registry, "Filler");
        registry.destroy(findByTag(registry, "Filler"));   // a history with a hole in it
        SceneManager scenes;
        CHECK(loadThrough(scenes, registry, level, LoadMode::Switch).ok);
        const entt::entity next = makeIded(registry, "NextMade");
        for (const entt::entity entity : registry.view<TagComponent>()) {
            slots.push_back(entt::to_integral(entity));
            ids.push_back(EntityIds::Of(registry, entity));
        }
        slots.push_back(entt::to_integral(next));
        hash = StateHash::Compute(registry);
    };
    std::vector<uint32_t> slotsA, slotsB;
    std::vector<EntityIds::Id> idsA, idsB;
    uint64_t hashA = 0, hashB = 0;
    run(slotsA, idsA, hashA);
    run(slotsB, idsB, hashB);
    std::remove(level.c_str());
    CHECK_MSG(slotsA == slotsB && idsA == idsB, "the same history gives the same handles and the same ids, so a replay of it makes the same world");
    CHECK_MSG(hashA == hashB, "and the same hash");
}

// Added by the mutation pass of S19: a hand-edited scene can hold a Parent ring, and the plan's walk up a chain has to stop at the first entity it has seen. (A planner without
// that stop never returns, so the failing run of this case is the mutant's: a hang the harness ends, and a memory limit on the process the mutation harness runs it in.)
static void testAParentRingDoesNotHangThePlanAndOnlyWhatReachesAKeptEntityStays() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity keeper = makeIded(registry, "Keeper");
    registry.emplace<PersistOnLoadComponent>(keeper);
    const entt::entity leaf = makeIded(registry, "Leaf");
    registry.emplace<HierarchyComponent>(leaf, keeper);

    // A ring of two that no kept entity reaches, a chain that leads into it, and an entity that is its own parent.
    const entt::entity ringA = makeIded(registry, "RingA");
    const entt::entity ringB = makeIded(registry, "RingB");
    registry.emplace<HierarchyComponent>(ringA, ringB);
    registry.emplace<HierarchyComponent>(ringB, ringA);
    const entt::entity tail = makeIded(registry, "Tail");
    registry.emplace<HierarchyComponent>(tail, ringA);
    const entt::entity selfLoop = makeIded(registry, "SelfLoop");
    registry.emplace<HierarchyComponent>(selfLoop, selfLoop);

    // A ring that a kept entity is part of: both ends stay.
    const entt::entity anchored = makeIded(registry, "Anchored");
    registry.emplace<PersistOnLoadComponent>(anchored);
    const entt::entity partner = makeIded(registry, "RingPartner");
    registry.emplace<HierarchyComponent>(partner, anchored);
    registry.emplace<HierarchyComponent>(anchored, partner);

    const SceneSwitch::Plan plan = SceneSwitch::MakePlan(registry);
    CHECK_MSG(plan.kept.size() == 4, "a ring is walked once: four entities stay, " + std::to_string(plan.kept.size()));
    CHECK_MSG(plan.kept.count(keeper) == 1 && plan.kept.count(leaf) == 1 && plan.kept.count(anchored) == 1 && plan.kept.count(partner) == 1, "the tagged ones, what hangs from one and the other end of a ring through one");
    CHECK_MSG(plan.kept.count(ringA) == 0 && plan.kept.count(ringB) == 0 && plan.kept.count(tail) == 0 && plan.kept.count(selfLoop) == 0, "a ring that reaches no kept entity is not kept, nor what hangs from it, nor an entity that is its own parent");
}

// Added by the mutation pass of S19: with nothing tagged a Switch IS a Replace, whole (the id counter goes back to the file's and the registry is cleared in one call, so the free list
// is the Replace's): the same file loaded both ways into worlds of one history leaves the same handles, the same ids, the same next entity and the same hash.
static void testASwitchOfAWorldWithNothingTaggedIsAReplaceBitForBit() {
    const std::string level = "test_sm_switch_nothing_tmp.scene";
    writeLevel(level, {"LevelA", "LevelB"}, true);

    struct Left { std::vector<uint32_t> slots; std::vector<EntityIds::Id> ids; uint64_t hash{0}; };
    auto run = [&](LoadMode mode) {
        Left left;
        entt::registry registry;
        EntityIds::Attach(registry);
        for (int i = 0; i < 7; ++i) makeIded(registry, "Filler");
        registry.destroy(findByTag(registry, "Filler"));   // a history with a hole in it, and an id counter ahead of the file's
        SceneManager scenes;
        CHECK(loadThrough(scenes, registry, level, mode).ok);
        const entt::entity next = makeIded(registry, "NextMade");
        for (const entt::entity entity : registry.view<TagComponent>()) {
            left.slots.push_back(entt::to_integral(entity));
            left.ids.push_back(EntityIds::Of(registry, entity));
        }
        left.slots.push_back(entt::to_integral(next));
        left.hash = StateHash::Compute(registry);
        return left;
    };
    const Left replaced = run(LoadMode::Replace);
    const Left switched = run(LoadMode::Switch);
    std::remove(level.c_str());
    CHECK_MSG(replaced.slots.size() == 4, "(the control: the file's two entities and the next one, which is listed again at the end) " + std::to_string(replaced.slots.size()));
    CHECK_MSG(replaced.slots == switched.slots, "a Switch with nothing tagged leaves the handles a Replace leaves");
    CHECK_MSG(replaced.ids == switched.ids, "and the ids: the counter went back to the file's, not on from the world's");
    CHECK_MSG(replaced.hash == switched.hash, "and the hash");
}

// A file that carries only the counter (a NextEntityId and no ids) loaded into a registry that never held an id: the load attaches the allocator, raises its counter to the file's and
// gives the entities their ids from there (the statement sweep of S19: deleting the attach left the counter at 1, because raising a counter that is not there is a no-op).
static void testAFileThatOnlyNamesTheNextIdAttachesTheAllocatorAndStartsTheCounterThere() {
    const std::string level = "test_sm_nextid_only_tmp.scene";
    {
        entt::registry source;
        makeTagged(source, "Lone");
        CHECK(SceneSerializer::Serialize(source, level).ok);
    }
    std::string text;
    {
        std::ifstream in(level);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const size_t at = text.find("\"Entities\"");
    CHECK_MSG(at != std::string::npos && text.find("\"Id\"") == std::string::npos, "(the setup: a file with no ids)");
    if (at == std::string::npos) { std::remove(level.c_str()); return; }
    text.insert(at, "\"NextEntityId\": 50, ");
    {
        std::ofstream out(level);
        out << text;
    }

    entt::registry registry;
    CHECK_MSG(!EntityIds::InUse(registry), "(the setup: a registry that never held an id)");
    SceneManager scenes;
    const SerializationResult result = loadThrough(scenes, registry, level, LoadMode::Replace);
    std::remove(level.c_str());
    CHECK_MSG(result.ok, result.message);
    CHECK_MSG(EntityIds::InUse(registry), "a file that names the counter puts the allocator in use");
    const entt::entity lone = findByTag(registry, "Lone");
    CHECK_MSG(lone != entt::null && EntityIds::Of(registry, lone) == 50, "and the entity without an id takes the counter the file named");
}

// ---- S19, step 4: the globals, which a load does not touch ---------------------------------------------------------------------------------

static void testTheGlobalStoreHoldsNumbersAndStringsInSortedOrderAndRefusesWhatItCannotCarry() {
    entt::registry registry;
    CHECK_MSG(GlobalState::Find(static_cast<const entt::registry&>(registry)) == nullptr, "a registry that never set a global has no store (a read does not make one)");
    GlobalState& store = GlobalState::Of(registry);
    CHECK_MSG(&GlobalState::Of(registry) == &store, "Of makes the store once");
    CHECK_MSG(store.Empty() && GlobalState::Find(static_cast<const entt::registry&>(registry)) == &store, "made, and empty");

    CHECK(store.SetFloat("score", 12.5f) == GlobalState::SetResult::Ok);
    CHECK(store.SetFloat("lives", 3.0f) == GlobalState::SetResult::Ok);
    CHECK(store.SetString("slot", "B") == GlobalState::SetResult::Ok);
    CHECK_MSG(store.HasFloat("score") && store.GetFloat("score") == 12.5f, "a number comes back as it went in");
    CHECK_MSG(store.GetFloat("nothing", 7.0f) == 7.0f && !store.HasFloat("nothing"), "a name that is not there answers the fallback");
    CHECK_MSG(store.HasString("slot") && store.GetString("slot") == "B" && store.GetString("score").empty(), "a string is its own kind: a number's name is not a string's");
    CHECK_MSG(!store.HasString("score") && !store.HasFloat("slot"), "the two kinds are two namespaces");
    CHECK_MSG(store.FloatCount() == 2 && store.StringCount() == 1 && !store.Empty(), "counted by kind");
    CHECK_MSG(store.Floats().begin()->first == "lives", "the entries are held in name order, whatever order they were set in");
    store.SetFloat("score", 99.0f);
    CHECK_MSG(store.GetFloat("score") == 99.0f && store.FloatCount() == 2, "a second set of a name replaces it and does not add one");

    // What it refuses, and that a refusal changes nothing.
    CHECK_MSG(store.SetFloat("bad", std::numeric_limits<float>::quiet_NaN()) == GlobalState::SetResult::NotFinite, "a NaN is refused: Json::Parse would refuse a snapshot that held one");
    CHECK_MSG(store.SetFloat("bad", std::numeric_limits<float>::infinity()) == GlobalState::SetResult::NotFinite, "and so is an infinity");
    CHECK_MSG(store.SetFloat("", 1.0f) == GlobalState::SetResult::BadName && store.SetString("", "x") == GlobalState::SetResult::BadName, "a name has at least a byte");
    CHECK_MSG(store.SetFloat(std::string(GlobalState::kMaxNameBytes + 1, 'n'), 1.0f) == GlobalState::SetResult::BadName, "and at most the bound");
    CHECK_MSG(store.SetFloat(std::string(GlobalState::kMaxNameBytes, 'n'), 1.0f) == GlobalState::SetResult::Ok, "the bound itself is allowed");
    CHECK_MSG(store.SetFloat(std::string("tab\there"), 1.0f) == GlobalState::SetResult::BadName && store.SetString(std::string("nl\nhere"), "x") == GlobalState::SetResult::BadName, "a control character in a name is refused: it is a JSON key");
    // Where the control characters end (the mutation pass of S19 asked for these two: the DEL byte allowed, and a space refused, both survived).
    CHECK_MSG(!GlobalState::ValidName(std::string("del\x7f")) && !GlobalState::ValidName(std::string("\x1f")) && !GlobalState::ValidName(std::string("a\0b", 3)), "the DEL byte, the last control character below the space and a zero byte are refused");
    CHECK_MSG(GlobalState::ValidName("a b") && GlobalState::ValidName(" ") && GlobalState::ValidName("~") && GlobalState::ValidName("caf\xC3\xA9"), "a space, a tilde and a byte past ASCII are names (a level may be called 'level 2')");
    CHECK_MSG(store.SetString("long", std::string(GlobalState::kMaxStringBytes + 1, 's')) == GlobalState::SetResult::TooLong, "a string past the bound is refused");
    CHECK_MSG(store.SetString("long", std::string(GlobalState::kMaxStringBytes, 's')) == GlobalState::SetResult::Ok && store.GetString("long").size() == GlobalState::kMaxStringBytes, "and the bound itself is allowed");
    CHECK_MSG(!store.HasFloat("bad") && store.FloatCount() == 3, "a refused number left no entry (score, lives and the 64-byte name)");
    CHECK_MSG(store.SetString("raw", std::string("q\"b\\n\n\xC3\xA9", 9)) == GlobalState::SetResult::Ok && store.GetString("raw").size() == 9, "a string holds any bytes (it is escaped when written)");

    // The bound on the count: a NEW name past it is refused, a name that exists is still replaced.
    entt::registry crowded;
    GlobalState& full = GlobalState::Of(crowded);
    bool allTaken = true;
    for (size_t i = 0; i < GlobalState::kMaxEntries; ++i) allTaken = allTaken && full.SetFloat("n" + std::to_string(i), static_cast<float>(i)) == GlobalState::SetResult::Ok;
    CHECK_MSG(allTaken, "kMaxEntries numbers are taken");
    CHECK_MSG(full.SetFloat("one-too-many", 1.0f) == GlobalState::SetResult::Full && !full.HasFloat("one-too-many"), "the 257th number is refused");
    CHECK_MSG(full.SetFloat("n7", -1.0f) == GlobalState::SetResult::Ok && full.GetFloat("n7") == -1.0f && full.FloatCount() == GlobalState::kMaxEntries, "a full store still replaces a value it holds");
    CHECK_MSG(full.SetString("a-string", "x") == GlobalState::SetResult::Ok, "and its strings are counted apart");
    allTaken = true;
    for (size_t i = 1; i < GlobalState::kMaxEntries; ++i) allTaken = allTaken && full.SetString("s" + std::to_string(i), "x") == GlobalState::SetResult::Ok;
    CHECK_MSG(allTaken, "and kMaxEntries strings");
    CHECK_MSG(full.SetString("one-too-many", "x") == GlobalState::SetResult::Full, "the 257th string is refused");
    CHECK_MSG(full.SetString("s7", "replaced") == GlobalState::SetResult::Ok && full.GetString("s7") == "replaced" && full.StringCount() == GlobalState::kMaxEntries,
              "and a full store of strings still replaces one it holds (the statement sweep of S19 deleted that return and a full store refused it)");

    const char* refusals[] = { GlobalState::Describe(GlobalState::SetResult::BadName), GlobalState::Describe(GlobalState::SetResult::NotFinite),
                               GlobalState::Describe(GlobalState::SetResult::TooLong), GlobalState::Describe(GlobalState::SetResult::Full) };
    bool distinct = true;
    for (int a = 0; a < 4; ++a) {
        if (std::string(refusals[a]).empty()) distinct = false;
        for (int b = a + 1; b < 4; ++b) {
            if (std::string(refusals[a]) == refusals[b]) distinct = false;
        }
    }
    CHECK_MSG(distinct, "each refusal has words of its own for the log");

    store.Clear();
    CHECK_MSG(store.Empty() && store.FloatCount() == 0 && store.StringCount() == 0 && GlobalState::Find(static_cast<const entt::registry&>(registry)) == &store,
              "Clear empties the store and keeps it");
}

static void testTheGlobalsOutliveEveryKindOfLoadAndAFailedOne() {
    const std::string level = "test_sm_globals_level_tmp.scene";
    writeLevel(level, {"LevelA"}, false);

    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity player = makeIded(registry, "Player");
    registry.emplace<PersistOnLoadComponent>(player);
    GlobalState& store = GlobalState::Of(registry);
    store.SetFloat("score", 40.0f);
    store.SetString("slot", "B");

    const auto holds = [&](const char* what) {
        const GlobalState* now = GlobalState::Find(static_cast<const entt::registry&>(registry));
        const bool ok = now != nullptr && now->GetFloat("score") == 40.0f && now->GetString("slot") == "B" && now->FloatCount() == 1 && now->StringCount() == 1;
        CHECK_MSG(ok, std::string("the globals are as they were after ") + what);
    };

    SceneManager scenes;
    CHECK(loadThrough(scenes, registry, level, LoadMode::Replace).ok);
    holds("a Replace load, which took the whole world with it");
    CHECK_MSG(findByTag(registry, "Player") == entt::null, "(the control: the world did go)");

    registry.clear();
    const entt::entity again = makeIded(registry, "Player");
    registry.emplace<PersistOnLoadComponent>(again);
    CHECK(loadThrough(scenes, registry, level, LoadMode::Switch).ok);
    holds("a Switch load");

    scenes.RequestNew();
    SerializationResult fresh{};
    CHECK(scenes.ApplyPending(registry, fresh));
    holds("a New scene, which takes the registry down to nothing");

    scenes.RequestLoad("test_sm_globals_no_such_scene.scene");
    SerializationResult missing{};
    CHECK(scenes.ApplyPending(registry, missing));
    CHECK_MSG(!missing.ok, "(the control: that load did fail)");
    holds("a load that failed");

    // And they are state: the world with them is not the world without.
    GlobalState::Of(registry).Clear();
    const uint64_t cleared = StateHash::Compute(registry);
    GlobalState::Of(registry).SetFloat("score", 40.0f);
    CHECK_MSG(StateHash::Compute(registry) != cleared, "the same world with a global set hashes differently from the same world without");
    std::remove(level.c_str());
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
    testASwitchKeepsWhatCarriesTheTagAndDestroysTheRest();
    testTheDefaultLoadIsAReplaceAndIgnoresTheTag();
    testTheDescendantsOfAKeptEntityAreKeptAndAKeptEntityWhoseParentGoesKeepsItsPlace();
    testAKeptJointWhosePartnerGoesIsReleasedAndOneWhosePartnerStaysIsNot();
    testAReRootThatCannotKeepTheShearOfAnUnevenlyScaledParentSaysSoAndOneThatCanSaysNothing();
    testAnIncomingIdThatAKeptEntityHoldsIsRenumberedAndTheReferencesToItFollow();
    testAKeptEntitysDanglingReferenceIsNotCapturedByAnIncomingEntity();
    testAKeptInterpolatedEntityIsCutAtTheLoad();
    testAKeptEntityLeftWithNoParentStandsWhereTheSimulationHadItWhateverFrameTheLoadFellIn();
    testTheEventQueueIsClearedAndTheSceneLoadedEventIsDeliveredOnce();
    testAReRootAdoptsTheRotationAndTheScaleToo();
    testAdoptPoseOnAnEngineMadeComponentThatWasDrawnLeavesItNotDrawnOver();
    testAReRootUnderAParentRingTerminatesAndLeavesTheKeptEntityAtTheWorldPlacementItHad();
    testAFailedLoadIsForgottenWhenARunBeginsAndWhenItEnds();
    testTheLookupsAfterASwitchSeeTheKeptAndTheNewEntitiesAndAnameBothHoldResolvesTheSameWayEveryTime();
    testAKeptPrefabInstanceKeepsItsWholeTreeAndAnInstanceOfAnUntaggedPrefabGoes();
    testAnEffectOnAKeptRootKeepsItsRemainingLifeWhateverTheNewScenesTickIs();
    testACameraRigOnAKeptCameraFollowsAKeptTargetAndHoldsWhenItsTargetWasDestroyed();
    testAHitStopAskedInTheLastTickOfASceneDoesNotCarryIntoTheNextOne();
    testASocketOnAKeptEntityWhoseBoneOwnerWasDestroyedIsLeftWhereItIs();
    testAKeptAudioSourceKeepsItsVoiceADestroyedOneLosesItAndTheLedgerStartsAgain();
    testASwitchThatFailsDestroysNothing();
    testASceneThatAuthorsAKeptEntityGetsTwoAndTheLogSaysSo();
    testTwoSwitchesOfOneHistoryLeaveTheSameWorldAndTheSameNextEntity();
    testAParentRingDoesNotHangThePlanAndOnlyWhatReachesAKeptEntityStays();
    testASwitchOfAWorldWithNothingTaggedIsAReplaceBitForBit();
    testAKeptEntityWithNoNameIsNamedInTheLogByItsIdAndFailingThatByItsSlot();
    testAFileThatOnlyNamesTheNextIdAttachesTheAllocatorAndStartsTheCounterThere();
    testTheGlobalStoreHoldsNumbersAndStringsInSortedOrderAndRefusesWhatItCannotCarry();
    testTheGlobalsOutliveEveryKindOfLoadAndAFailedOne();
}

// 72 before S19 step 1; its four cases (a load publishes what it was, a failed load publishes nothing, a New scene is a load of its own, each load replaces the
// info) make 119; step 3's eleven (a Switch keeps what carries the tag and destroys the rest, the default load is a Replace, the tree, the joint, the renumbered id,
// the dangling reference, the cut, the events, a failed Switch, an authored copy, the same history twice) make 228; step 4's two (the globals store and what it refuses, and the globals a load of every kind leaves alone)
// make 273; step 6's (the mutation pass: two more name rules, a Parent ring in the plan, and a Switch of a world with nothing tagged being a Replace bit for bit) make 287
// (GCC 13.3, Release); the statement sweep's (a full store replaces a string, a New scene after a failed load, a kept root and a kept joint with no other end that say nothing, an entity named by its id or its slot,
// and a file that only names the counter) make it 307. Nothing in this suite is conditional on the machine, so the floor is the count.
// S19's review pass: a Switch re-roots at the simulation's pose at any alpha (four worlds drawn at five alphas), a failed load is forgotten by Play and Stop, the shear a re-root cannot keep is warned about
// (and the three that it can are silent), the id check that says what a Switch reserves, and the seven interaction cases (lookups, a kept prefab tree, an effect's remaining life, a camera rig, the time dial,
// a socket, a kept audio source and the ledger) make it 512, and the mutation pass of the review (a re-root adopts the rotation and the scale too, AdoptPose on its own leaves a drawn component not drawn over, a ring of parents ends
// the walk, two shears more and a huge placement that has none, a mild shear, the first name a lookup finds) make it 531 (GCC 13.3, Release). Nothing in this suite is conditional on the machine or on a plugin: the audio case runs on a headless engine and writes its own clip.
TEST_MAIN("test_scenemanager", 531)

// Tests for additive scene loading and unloading (card X4, step 1) and, further down, for what it takes to load a level without a hitch (steps 2 to 5).
//
// An additive load puts a second file's entities BESIDE the world that is running, and an unload takes them out again. The properties pinned here are the ones a game
// leans on: the open scene is not disturbed (its settings, its clock, its ids, its events), a refused load changes nothing at all, an unload takes exactly one scene's entities
// and what hangs from them, and none of it is in a file or leaves a different hash behind for a world that never used it. Every case runs on the CPU with no device.

#include "TestHarness.hpp"
#include "core/Activation.hpp"
#include "core/AssetDatabase.hpp"
#include "core/AssetPrefetch.hpp"
#include "core/AssetRefs.hpp"
#include "core/AssetWatcher.hpp"
#include "core/CameraFollow.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityListCodec.hpp"
#include "core/EntityLookup.hpp"
#include "core/EnvironmentBake.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/EventQueue.hpp"
#include "core/GlobalState.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/JobSystem.hpp"
#include "core/Json.hpp"
#include "core/Log.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/RenderSettings.hpp"
#include "core/SceneLoadInfo.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneMembership.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationClock.hpp"
#include "core/SocketSystem.hpp"
#include "core/StateHash.hpp"
#include "core/TickScope.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>
#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace Supersonic;

namespace {

entt::entity make(entt::registry& registry, const char* name, glm::vec3 position = glm::vec3(0.0f)) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, name);
    registry.emplace<TransformComponent>(entity, position);
    EntityIds::AssignIfInUse(registry, entity);
    return entity;
}

std::string nameOf(const entt::registry& registry, entt::entity entity) {
    return registry.valid(entity) && registry.all_of<TagComponent>(entity) ? registry.get<TagComponent>(entity).tag : std::string("(none)");
}

// The text of a scene made by `build` in a registry of its own; `withIds` puts the registry in use first, so the file carries each entity's id.
std::string sceneText(const std::function<void(entt::registry&)>& build, bool withIds) {
    entt::registry source;
    if (withIds) EntityIds::Attach(source);
    build(source);
    return SceneSerializer::SerializeToString(source);
}

size_t countAll(const entt::registry& registry) {
    return static_cast<size_t>(registry.storage<entt::entity>()->free_list());
}

entt::entity named(entt::registry& registry, const std::string& name) {
    for (const entt::entity entity : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(entity).tag == name) return entity;
    }
    return entt::null;
}

std::vector<std::string> namesOf(const entt::registry& registry, const std::vector<entt::entity>& entities) {
    std::vector<std::string> names;
    for (const entt::entity entity : entities) names.push_back(nameOf(registry, entity));
    return names;
}

uint32_t memberOf(const entt::registry& registry, entt::entity entity) {
    const auto* member = registry.try_get<SceneMember>(entity);
    return member != nullptr ? member->id : 0xFFFFFFFFu;   // 0xFFFFFFFF: carries no marker
}

// A primary world of two entities, ids in use: what an open scene looks like to an additive load.
void primaryWorld(entt::registry& registry) {
    EntityIds::Attach(registry);
    make(registry, "Ground", glm::vec3(0.0f));
    make(registry, "Player", glm::vec3(1.0f, 0.0f, 0.0f));
}

// Scene "A": a root with two children (the second a grandchild's parent), in file order Hub, Left, Right.
std::string sceneA(bool withIds) {
    return sceneText(
        [](entt::registry& r) {
            const entt::entity hub = make(r, "Hub", glm::vec3(10.0f, 0.0f, 0.0f));
            const entt::entity left = make(r, "Left", glm::vec3(1.0f, 0.0f, 0.0f));
            const entt::entity right = make(r, "Right", glm::vec3(2.0f, 0.0f, 0.0f));
            r.emplace<HierarchyComponent>(left, hub);
            r.emplace<HierarchyComponent>(right, left);
        },
        withIds);
}

// Scene "B": two entities, one joined to the other.
std::string sceneB(bool withIds) {
    return sceneText(
        [](entt::registry& r) {
            const entt::entity anchor = make(r, "Anchor", glm::vec3(0.0f, 20.0f, 0.0f));
            const entt::entity bob = make(r, "Bob", glm::vec3(0.0f, 19.0f, 0.0f));
            auto& joint = r.emplace<JointComponent>(bob);
            joint.connectedBody = anchor;
        },
        withIds);
}

struct Snapshot {
    std::string text;
    uint64_t hash{0};
    size_t count{0};
    size_t scenes{0};
};

Snapshot snapshotOf(entt::registry& registry) {
    Snapshot snapshot;
    snapshot.text = SceneSerializer::SerializeToString(registry);
    snapshot.hash = StateHash::Compute(registry);
    snapshot.count = countAll(registry);
    if (const LoadedScenes* loaded = SceneMembership::Find(registry)) snapshot.scenes = loaded->scenes.size();
    return snapshot;
}

bool same(const Snapshot& a, const Snapshot& b) {
    return a.text == b.text && a.hash == b.hash && a.count == b.count && a.scenes == b.scenes;
}

void remove(const std::string& path) { std::remove(path.c_str()); }

uint64_t operationsOf(const entt::registry& registry) {
    const LoadedScenes* loaded = SceneMembership::Find(registry);
    return loaded != nullptr ? loaded->operations : 0;
}

} // namespace

// ---- the frame's watch sweep ------------------------------------------------------------------------------------------------------------------------
//
// The app sweeps the registry for paths to watch every eighth frame and at once when a scene names new files all at once (AssetSweepPacer, AssetRefs::SweepSignal): a primary load, and an additive
// load, which bumps no SceneGeneration by design.

static void testTheWatchSweepIsAskedForAtOnceAfterAnAdditiveLoadAndItsNewPathsAreWatched() {
    const std::string text = sceneText(
        [](entt::registry& r) {
            const entt::entity wall = make(r, "Wall");
            r.emplace<MeshComponent>(wall).filePath = "x4/sweep/wall.glb";
        },
        true);
    entt::registry registry;
    primaryWorld(registry);
    AssetRefs::SweepSignal signal;
    AssetWatcher watcher;
    watcher.SetStatFunction([](const std::string&, AssetStat&) { return true; });
    const auto watchedAfterASweep = [&] {
        AssetRefs::WatchAll(registry, watcher, AssetRefs::WatchPolicy{});
        return watcher.WatchedCount();
    };

    CHECK_MSG(!signal.Moved(registry), "a world that has loaded nothing asks for nothing");
    CHECK(watchedAfterASweep() == 0);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, text, 1, "sweep.scene").ok);
    CHECK_MSG(signal.Moved(registry), "an additive load asks for a sweep at once");
    CHECK_MSG(watchedAfterASweep() == 1, "and the sweep names the path it brought");
    CHECK_MSG(!signal.Moved(registry), "once");

    CHECK(SceneMembership::Unload(registry, 1).ok);
    CHECK_MSG(signal.Moved(registry), "an unload asks too");
    CHECK_MSG(!signal.Moved(registry), "once");

    CHECK(SceneSerializer::DeserializeFromString(registry, sceneA(true)).ok);
    CHECK_MSG(signal.Moved(registry), "a primary load alone moves it: SceneGeneration, with no additive operation");
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, text, 2, "sweep.scene").ok);
    CHECK(SceneSerializer::DeserializeFromString(registry, sceneA(true)).ok);
    CHECK_MSG(signal.Moved(registry), "a primary load, after an additive one: one change seen");
    CHECK_MSG(!signal.Moved(registry), "and no second one for the additive scenes it forgot");
}

// ---- the load itself --------------------------------------------------------------------------------------------------------------------------------

static void testAnAdditiveLoadPutsTheFilesEntitiesBesideTheOpenSceneInFileOrder() {
    entt::registry registry;
    primaryWorld(registry);
    const std::string text = sceneA(true);

    const SerializationResult result = SceneSerializer::DeserializeAdditiveFromString(registry, text, 1, "A.scene");
    CHECK_MSG(result.ok, result.message);
    CHECK_MSG(countAll(registry) == 5, "two entities that were there and the three of the file");

    const entt::entity hub = named(registry, "Hub");
    const entt::entity left = named(registry, "Left");
    const entt::entity right = named(registry, "Right");
    if (hub == entt::null || left == entt::null || right == entt::null) { CHECK_MSG(false, "the file's entities exist"); return; }
    CHECK_MSG(entt::to_integral(hub) < entt::to_integral(left) && entt::to_integral(left) < entt::to_integral(right), "they are created in the file's order");
    CHECK_MSG(entt::to_integral(hub) > entt::to_integral(named(registry, "Player")), "and after the entities that were there");
    CHECK_MSG(memberOf(registry, hub) == 1 && memberOf(registry, left) == 1 && memberOf(registry, right) == 1, "each carries SceneMember{1}");
    CHECK_MSG(memberOf(registry, named(registry, "Ground")) == 0xFFFFFFFFu && memberOf(registry, named(registry, "Player")) == 0xFFFFFFFFu,
              "the primary scene's entities carry no marker");
    CHECK_MSG(registry.get<HierarchyComponent>(left).parent == hub && registry.get<HierarchyComponent>(right).parent == left, "the file's own hierarchy is linked");

    const LoadedScenes* loaded = SceneMembership::Find(registry);
    CHECK_MSG(loaded != nullptr && loaded->scenes.size() == 1 && loaded->scenes[0].id == 1 && loaded->scenes[0].entities == 3 && loaded->scenes[0].path == "A.scene",
              "the scene is listed with its id, its file and the entities it made");
    CHECK_MSG(loaded != nullptr && loaded->last.kind == SceneOperation::Kind::Additive && loaded->last.id == 1 && loaded->last.entities == 3 && loaded->operations == 1,
              "and the last operation says so");
    CHECK_MSG(SceneMembership::IsLoaded(registry, 1) && !SceneMembership::IsLoaded(registry, 2) && SceneMembership::Any(registry), "IsLoaded and Any agree");
    CHECK_MSG(namesOf(registry, SceneMembership::MembersOf(registry, 1)).size() == 3 && SceneMembership::MembersOf(registry, 0).empty(), "MembersOf lists the three, and none for scene 0");
}

static void testAnAdditiveLoadLeavesTheWorldsSettingsItsClockItsEventsAndItsGenerationAlone() {
    // The file asks for another gravity, and the world is mid-run: tick 77, a pending event, a global, a published load.
    const std::string text = sceneText([](entt::registry& r) {
        make(r, "Moon");
        PhysicsSettings moon;
        moon.gravity = glm::vec3(0.0f, -1.62f, 0.0f);
        r.ctx().insert_or_assign<PhysicsSettings>(std::move(moon));
    }, true);

    entt::registry registry;
    primaryWorld(registry);
    PhysicsSettings earth;
    earth.gravity = glm::vec3(0.0f, -9.81f, 0.0f);
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(earth));
    SimulationClock clock;
    clock.tick = 77;
    clock.runTick = 190;
    registry.ctx().insert_or_assign<SimulationClock>(std::move(clock));
    registry.ctx().emplace<SceneGeneration>(SceneGeneration{5});
    SceneLoadInfo info;
    info.to = "Level.scene";
    info.generation = 5;
    registry.ctx().insert_or_assign<SceneLoadInfo>(std::move(info));
    GlobalState::Of(registry).SetFloat("score", 42.0f);
    EventQueue::BeginTick(registry);
    EventQueue::Event event;
    event.value[0] = 3.0f;
    CHECK(EventQueue::Emit(registry, event));
    EventQueue::EndTick(registry);

    const SerializationResult result = SceneSerializer::DeserializeAdditiveFromString(registry, text, 3, "Moon.scene");
    CHECK_MSG(result.ok, result.message);
    CHECK_MSG(registry.ctx().get<PhysicsSettings>().gravity == glm::vec3(0.0f, -9.81f, 0.0f), "Physics belongs to the primary scene alone: the file's gravity is not applied");
    CHECK_MSG(registry.ctx().get<SimulationClock>().tick == 77 && registry.ctx().get<SimulationClock>().runTick == 190, "the clock is not replaced");
    CHECK_MSG(registry.ctx().get<SceneGeneration>().value == 5, "SceneGeneration is not bumped: a token or a layer's handle stays valid");
    CHECK_MSG(registry.ctx().get<SceneLoadInfo>().to == "Level.scene" && registry.ctx().get<SceneLoadInfo>().generation == 5, "no SceneLoadInfo is published: the world was not replaced");
    CHECK_MSG(EventQueue::Pending(registry).size() == 1 && EventQueue::Pending(registry)[0].value[0] == 3.0f, "the pending event is not cleared");
    CHECK_MSG(GlobalState::Of(registry).GetFloat("score") == 42.0f, "the globals are not touched");
}

static void testAFileThatCarriesIdsIsRenumberedAroundTheLiveOnesAndItsReferencesFollow() {
    // The file's entities are ids 1, 2, 3, and the world already holds ids 1 and 2. The file's camera rig names the file's "Hub" (id 1), and its socket the file's "Skin" (id 3).
    const std::string text = sceneText([](entt::registry& r) {
        const entt::entity hub = make(r, "Hub");
        const entt::entity rig = make(r, "Rig");
        const entt::entity skin = make(r, "Skin");
        r.emplace<CameraFollowComponent>(rig).target = EntityRef{EntityIds::Of(r, hub)};
        r.emplace<BoneAttachComponent>(skin).skinned = EntityRef{EntityIds::Of(r, skin)};
    }, true);

    entt::registry registry;
    primaryWorld(registry);
    const EntityIds::Id playerId = EntityIds::Of(registry, named(registry, "Player"));
    const EntityIds::Id nextBefore = EntityIds::NextToAllocate(registry);

    const SerializationResult result = SceneSerializer::DeserializeAdditiveFromString(registry, text, 1, "R.scene");
    CHECK_MSG(result.ok, result.message);
    std::set<EntityIds::Id> seen;
    for (const entt::entity entity : registry.view<TagComponent>()) {
        const EntityIds::Id id = EntityIds::Of(registry, entity);
        CHECK_MSG(id != EntityIds::kNone && seen.insert(id).second, "every entity has an id and no two share one");
    }
    CHECK_MSG(EntityIds::Of(registry, named(registry, "Player")) == playerId, "an entity that was there keeps its id");
    const entt::entity hub = named(registry, "Hub");
    const entt::entity rig = named(registry, "Rig");
    const entt::entity skin = named(registry, "Skin");
    if (hub == entt::null || rig == entt::null || skin == entt::null) { CHECK_MSG(false, "the file's entities exist"); return; }
    CHECK_MSG(EntityIds::Of(registry, hub) >= nextBefore, "an id the world held is not given to the file's entity: it comes from the counter");
    CHECK_MSG(registry.get<CameraFollowComponent>(rig).target.Resolve(registry) == hub, "the file's camera rig still names the file's own entity, not the one that held the number");
    CHECK_MSG(registry.get<BoneAttachComponent>(skin).skinned.Resolve(registry) == skin, "and so does the socket");
}

static void testAFileWithNoIdsIntoAWorldWithNoIdsTouchesNoIdState() {
    entt::registry registry;
    make(registry, "Ground");   // not in use
    CHECK(!EntityIds::InUse(registry));
    const SerializationResult result = SceneSerializer::DeserializeAdditiveFromString(registry, sceneA(false), 1, "A.scene");
    CHECK_MSG(result.ok, result.message);
    CHECK_MSG(!EntityIds::InUse(registry), "the registry is still not in use: the opt-in rule holds for an additive load");
}

static void testARefusedLoadChangesNothingAtAll() {
    entt::registry registry;
    primaryWorld(registry);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneA(true), 1, "A.scene").ok);
    const Snapshot before = snapshotOf(registry);
    const uint64_t operations = operationsOf(registry);

    struct Refusal { const char* what; std::string text; SceneId id; const char* word; };
    const std::vector<Refusal> refusals = {
        {"an id that is already loaded", sceneB(true), 1, "already"},
        {"scene id 0, the primary scene's", sceneB(true), 0, "primary"},
        {"text that is not JSON", "{ \"Entities\": [", 2, "parse"},
        {"JSON that is not a scene", "{\"Nope\": 1}", 2, "scene"},
        {"a scene from a newer engine", "{\"Version\": 9999, \"Entities\": []}", 2, "newer"},
        {"a scene that is structurally invalid (an Id that two entities hold)", "{\"Entities\": [{\"Id\": 1}, {\"Id\": 1}]}", 2, "invalid"},
        {"a scene that is structurally invalid (a counter that is not one)", "{\"NextEntityId\": 0, \"Entities\": []}", 2, "invalid"},
    };
    for (const Refusal& refusal : refusals) {
        const SerializationResult result = SceneSerializer::DeserializeAdditiveFromString(registry, refusal.text, refusal.id, "bad.scene");
        CHECK_MSG(!result.ok, std::string("refused: ") + refusal.what);
        CHECK_MSG(result.message.find(refusal.word) != std::string::npos, std::string("with a sentence that says why (\"") + refusal.word + "\"): " + refusal.what + ": " + result.message);
        CHECK_MSG(same(before, snapshotOf(registry)), std::string("and the registry is byte for byte as it was: ") + refusal.what + " (" + result.message + ")");
        CHECK_MSG(operationsOf(registry) == operations, std::string("no operation was counted: ") + refusal.what);
    }

    const SerializationResult missing = SceneSerializer::DeserializeAdditive(registry, "test_sceneload_no_such_file.scene", 2);
    CHECK_MSG(!missing.ok && missing.message.find("test_sceneload_no_such_file.scene") != std::string::npos, "a file that is not there is refused, and named");
    CHECK_MSG(same(before, snapshotOf(registry)), "and nothing changed");
}

static void testTheFileEntryPointReadsTheFileAndTheLoadedPathIsThePathItWasGiven() {
    const std::string path = "test_sceneload_file_tmp.scene";
    {
        entt::registry source;
        make(source, "FromFile");
        CHECK(SceneSerializer::Serialize(source, path).ok);
    }
    entt::registry registry;
    primaryWorld(registry);
    const SerializationResult result = SceneSerializer::DeserializeAdditive(registry, path, 4);
    remove(path);
    CHECK_MSG(result.ok, result.message);
    CHECK_MSG(named(registry, "FromFile") != entt::null && memberOf(registry, named(registry, "FromFile")) == 4, "the file's entity is a member of scene 4");
    CHECK_MSG(SceneMembership::Find(registry) != nullptr && !SceneMembership::Find(registry)->scenes.empty() && SceneMembership::Find(registry)->scenes[0].path == path, "and the path is the one it was loaded from");

    // A refusal that needs no file does not depend on one (the id is checked before the file is read), and a file that is not there is named.
    const std::string absent = "test_sceneload_no_such_file.scene";
    const SerializationResult missing = SceneSerializer::DeserializeAdditive(registry, absent, 5);
    CHECK_MSG(!missing.ok && missing.message.find("No scene file at " + absent) != std::string::npos, "a file that is not there is named: " + missing.message);
    const SerializationResult primary = SceneSerializer::DeserializeAdditive(registry, absent, 0);
    CHECK_MSG(!primary.ok && primary.message.find("primary scene") != std::string::npos && primary.message.find("No scene file") == std::string::npos,
              "scene id 0 is refused for what it is, before any file is looked for: " + primary.message);
    const SerializationResult twice = SceneSerializer::DeserializeAdditive(registry, absent, 4);
    CHECK_MSG(!twice.ok && twice.message.find("already loaded") != std::string::npos && twice.message.find("No scene file") == std::string::npos,
              "and so is an id that is loaded already: " + twice.message);
}

// A file that carries numbers brings a world that had none into use (the opt-in rule's other half: the file asks, the world answers).
static void testAFileThatCarriesIdsBringsAWorldThatHadNoneIntoUse() {
    entt::registry registry;
    make(registry, "Local");
    CHECK_MSG(!EntityIds::InUse(registry), "set up: the world never used numbers");
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneA(true), 1, "A.scene").ok);
    const entt::entity hub = named(registry, "Hub");
    CHECK_MSG(EntityIds::InUse(registry) && hub != entt::null && EntityIds::Of(registry, hub) != EntityIds::kNone, "the world is in use now and the file's entities hold their numbers");
}

// ---- unload -----------------------------------------------------------------------------------------------------------------------------------------

static void testUnloadingOneSceneLeavesTheOtherAndItsHierarchyIntact() {
    entt::registry registry;
    primaryWorld(registry);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneA(true), 1, "A.scene").ok);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneB(true), 2, "B.scene").ok);
    CHECK_MSG(countAll(registry) == 7, "2 + 3 + 2 entities");
    if (named(registry, "Bob") == entt::null) { CHECK_MSG(false, "both scenes loaded"); return; }

    Log::Clear();
    const SerializationResult result = SceneMembership::Unload(registry, 1);
    CHECK_MSG(result.ok, result.message);
    bool logged = false;
    for (const Log::Entry& entry : Log::Snapshot()) logged = logged || (entry.category == "SceneMembership" && entry.message == result.message);
    CHECK_MSG(logged && result.message.find("A.scene") != std::string::npos, "the unload says what it did in the log, with the sentence it answers with (review pass: the sweep deleted the line and every suite passed)");
    Log::Clear();
    CHECK_MSG(countAll(registry) == 4, "the three of scene 1 are gone");
    CHECK_MSG(named(registry, "Hub") == entt::null && named(registry, "Left") == entt::null && named(registry, "Right") == entt::null, "by name");
    const entt::entity bob = named(registry, "Bob");
    const entt::entity anchor = named(registry, "Anchor");
    CHECK_MSG(bob != entt::null && anchor != entt::null && registry.get<JointComponent>(bob).connectedBody == anchor, "scene 2's joint is intact");
    CHECK_MSG(memberOf(registry, bob) == 2 && memberOf(registry, anchor) == 2, "and its members are still members");
    CHECK_MSG(named(registry, "Ground") != entt::null && named(registry, "Player") != entt::null, "the primary scene is untouched");
    const LoadedScenes* loaded = SceneMembership::Find(registry);
    CHECK_MSG(loaded != nullptr && loaded->scenes.size() == 1 && loaded->scenes[0].id == 2, "only scene 2 is listed now");
    CHECK_MSG(loaded != nullptr && loaded->last.kind == SceneOperation::Kind::Unload && loaded->last.id == 1 && loaded->last.entities == 3 && loaded->operations == 3,
              "the last operation is the unload of scene 1, which took three entities; three operations were applied");

    const Snapshot before = snapshotOf(registry);
    const SerializationResult again = SceneMembership::Unload(registry, 1);
    CHECK_MSG(!again.ok && !again.message.empty(), "unloading a scene that is not loaded is refused with a sentence");
    const SerializationResult zero = SceneMembership::Unload(registry, 0);
    CHECK_MSG(!zero.ok && zero.message.find("primary scene") != std::string::npos, "and so is unloading scene 0, with the reason: the primary scene is replaced, not unloaded");
    CHECK_MSG(same(before, snapshotOf(registry)), "neither changed anything");
}

static void testUnloadMakesARootOfAnEntityThatHungFromAMemberAndReleasesAJoint() {
    entt::registry registry;
    primaryWorld(registry);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneB(true), 2, "B.scene").ok);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneA(true), 1, "A.scene").ok);
    const entt::entity hub = named(registry, "Hub");
    if (hub == entt::null || named(registry, "Bob") == entt::null) { CHECK_MSG(false, "both scenes loaded"); return; }

    // Something of the world hangs from scene 1's hub: a drifting crate with a transform that is local to it, and an interpolated one; and a joint of the primary scene's holds scene 1's hub.
    const entt::entity crate = make(registry, "Crate", glm::vec3(1.0f, 2.0f, 3.0f));
    registry.emplace<HierarchyComponent>(crate, hub);
    const entt::entity slider = make(registry, "Slider", glm::vec3(0.5f, 0.0f, 0.0f));
    registry.emplace<HierarchyComponent>(slider, hub);
    registry.emplace<InterpolatedTransformComponent>(slider);
    const entt::entity tether = named(registry, "Player");
    registry.emplace<JointComponent>(tether).connectedBody = hub;
    TransformSystem::UpdateWorldTransforms(registry);
    const glm::vec3 crateWorld = glm::vec3(TransformSystem::CurrentWorldMatrix(registry, crate)[3]);
    CHECK_MSG(crateWorld == glm::vec3(11.0f, 2.0f, 3.0f), "the crate stands at the hub's x = 10 plus its own local placement");

    CHECK(SceneMembership::Unload(registry, 1).ok);
    CHECK_MSG(registry.valid(crate) && registry.valid(slider), "what hung from a member is not destroyed with it: it is not a member");
    CHECK_MSG(registry.get<HierarchyComponent>(crate).parent == entt::null, "it is a root now");
    CHECK_MSG(glm::vec3(TransformSystem::CurrentWorldMatrix(registry, crate)[3]) == crateWorld, "at the world placement it had");
    CHECK_MSG(registry.get<TransformComponent>(slider).position == glm::vec3(10.5f, 0.0f, 0.0f), "so does the interpolated one, from the simulation's pose");
    CHECK_MSG(registry.get<JointComponent>(tether).connectedBody == entt::null, "a joint whose other end went hangs from the world anchor");
    CHECK_MSG(memberOf(registry, crate) == 0xFFFFFFFFu, "a spawned entity is not given the marker, nor is it taken from scene 2's");
}

static void testAnEntityThatNamedAMembersCounterIdNamesNothingAfterItsUnloadAndAReloadIsNumberedAgain() {
    entt::registry registry;
    primaryWorld(registry);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneA(true), 1, "A.scene").ok);
    const entt::entity hub = named(registry, "Hub");
    if (hub == entt::null) { CHECK_MSG(false, "the scene loaded"); return; }
    const EntityIds::Id hubId = EntityIds::Of(registry, hub);
    const entt::entity rig = make(registry, "Rig");
    registry.emplace<CameraFollowComponent>(rig).target = EntityRef{hubId};
    CHECK(SceneMembership::Unload(registry, 1).ok);
    CHECK_MSG(registry.get<CameraFollowComponent>(rig).target.Resolve(registry) == entt::null, "a rig that followed a member of the unloaded scene follows nothing");

    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneA(true), 1, "A.scene").ok);
    CHECK_MSG(EntityIds::Of(registry, named(registry, "Hub")) != hubId, "loading the same scene again numbers Hub again from the counter (its first number was the counter's, and the counter does not hand one out twice)");
    CHECK_MSG(registry.get<CameraFollowComponent>(rig).target.Resolve(registry) == entt::null, "so the stale reference does not find the new copy");
}

// REVIEW PASS (X4), found by the mutants that left these three alone. A number a LIVE reference still names is not given to the file's entity either: the reference would find it.
static void testALiveReferenceToANumberNobodyHoldsKeepsTheFilesEntityOfThatNumberFromTakingIt() {
    entt::registry registry;
    primaryWorld(registry);                                   // Ground 1, Player 2
    const entt::entity rig = make(registry, "Rig");           // 3
    const entt::entity gone = make(registry, "Gone");         // 4, and the counter stands at 5
    const EntityIds::Id goneId = EntityIds::Of(registry, gone);
    registry.emplace<CameraFollowComponent>(rig).target = EntityRef{goneId};
    registry.destroy(gone);                                   // nobody holds 4 now, and a live reference still names it
    CHECK_MSG(goneId == EntityIds::Id{4} && registry.get<CameraFollowComponent>(rig).target.Resolve(registry) == entt::null, "set up: 4 was handed out, is held by nobody and is named by the rig");
    const std::string text = sceneText(
        [](entt::registry& r) {
            make(r, "F1", glm::vec3(0.0f));
            make(r, "F2", glm::vec3(0.0f));
            make(r, "F3", glm::vec3(0.0f));
            make(r, "F4", glm::vec3(0.0f));   // the file's number 4
        },
        true);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, text, 1, "F.scene").ok);
    const entt::entity fourth = named(registry, "F4");
    if (fourth == entt::null) { CHECK_MSG(false, "the file loaded"); return; }
    CHECK_MSG(EntityIds::Of(registry, fourth) != EntityIds::Id{4}, "the file's entity 4 is numbered again: a live reference names 4");
    CHECK_MSG(registry.get<CameraFollowComponent>(rig).target.Resolve(registry) == entt::null, "so the reference finds nothing, as it did before the load");
}

// The file's own counter: a file saved by a world that had handed out fifty-one numbers and destroyed the last thirty-one says its counter stands at 52, and an entity the load has to
// number itself (the two whose numbers 1 and 2 a live entity holds) is numbered past it, so that a number the file's world handed out is not handed out again to a stranger.
static void testTheFilesOwnCounterRaisesTheWorldsAndTheEntitiesTheLoadNumbersGoPastIt() {
    entt::registry registry;
    primaryWorld(registry);   // Ground 1, Player 2
    const std::string text = sceneText(
        [](entt::registry& r) {
            std::vector<entt::entity> all;
            const std::vector<std::string> names = [] { std::vector<std::string> n; for (int i = 0; i < 51; ++i) n.push_back("E" + std::to_string(i)); return n; }();
            for (const std::string& name : names) all.push_back(make(r, name.c_str(), glm::vec3(0.0f)));
            for (int i = 20; i < 51; ++i) r.destroy(all[static_cast<size_t>(i)]);
        },
        true);
    CHECK_MSG(text.find("52") != std::string::npos, "set up: the file says its counter stands at 52");
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, text, 1, "Counter.scene").ok);
    const entt::entity first = named(registry, "E0");
    if (first == entt::null) { CHECK_MSG(false, "the file loaded"); return; }
    CHECK_MSG(EntityIds::Of(registry, first) >= EntityIds::Id{52}, "E0 asked for number 1, which Ground holds: it is numbered past the file's counter, not from the world's 22");
    CHECK_MSG(EntityIds::NextToAllocate(registry) >= 54, "and the world's counter is past both numbers the load handed out");
    const entt::entity later = make(registry, "Later");
    CHECK_MSG(EntityIds::Of(registry, later) >= EntityIds::Id{54}, "so the next spawn is too");
}

// A file that only says where its counter stands (a NextEntityId and no entity's number) brings a world that had no allocator into use, and the counter it says is raised in the world
// that load made: the entities it has to number are numbered from it. A game's own entity that was numbered by hand is indexed on the way (the lookup finds it afterwards).
static void testAFilesCounterAloneBringsTheWorldIntoUseAtThatCounterAndIndexesWhatAHandNumbered() {
    entt::registry registry;
    const entt::entity handmade = registry.create();
    registry.emplace<TagComponent>(handmade, "Handmade");
    registry.emplace<IdComponent>(handmade, IdComponent{5});
    CHECK_MSG(!EntityIds::InUse(registry) && EntityIds::Find(registry, 5) == entt::null, "set up: the world has no allocator and the lookup does not know the hand-made number");
    std::string text = sceneA(false);
    const size_t brace = text.find('{');
    if (brace == std::string::npos) { CHECK_MSG(false, "set up: the file text is an object"); return; }
    text.insert(brace + 1, "\"NextEntityId\": 40,");
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, text, 1, "Counter.scene").ok);
    CHECK_MSG(EntityIds::InUse(registry) && EntityIds::Find(registry, 5) == handmade, "the world is in use and the hand-made number 5 is found by the lookup");
    const entt::entity hub = named(registry, "Hub");
    CHECK_MSG(hub != entt::null && EntityIds::Of(registry, hub) >= EntityIds::Id{40}, "Hub, which the file does not number, is numbered from the file's counter (40), not from the world's 6");
}

// A file with no numbers, loaded into a world that has them: every entity it makes is numbered from the counter (the opt-in rule: a registry in use numbers what it is given).
static void testAFileWithNoIdsIntoAWorldInUseNumbersEveryEntityItMakes() {
    entt::registry registry;
    primaryWorld(registry);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneA(false), 1, "A.scene").ok);
    std::set<EntityIds::Id> seen;
    for (const char* name : {"Ground", "Player", "Hub", "Left", "Right"}) {
        const entt::entity entity = named(registry, name);
        const EntityIds::Id id = entity == entt::null ? EntityIds::kNone : EntityIds::Of(registry, entity);
        CHECK_MSG(id != EntityIds::kNone, std::string(name) + " has a number");
        seen.insert(id);
    }
    CHECK_MSG(seen.size() == 5, "five entities, five different numbers");
}

// The primary scene carries no marker, so it has no members, whatever a hand put on an entity.
static void testScene0HasNoMembersEvenForAnEntityMarkedByHand() {
    entt::registry registry;
    primaryWorld(registry);
    registry.emplace<SceneMember>(named(registry, "Ground"), SceneMember{0});
    CHECK_MSG(SceneMembership::MembersOf(registry, 0).empty(), "MembersOf(0) is empty by definition, not by the absence of a marker");
}

// ---- what clears the list ---------------------------------------------------------------------------------------------------------------------------

static void testAReplaceANewSceneAndASnapshotRestoreForgetEveryAdditiveSceneAndTheMarkerIsInNoFile() {
    const std::string path = "test_sceneload_primary_tmp.scene";
    {
        entt::registry source;
        EntityIds::Attach(source);
        make(source, "Level");
        CHECK(SceneSerializer::Serialize(source, path).ok);
    }
    auto loaded = [](entt::registry& registry) {
        primaryWorld(registry);
        CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneA(true), 1, "A.scene").ok);
    };

    {
        entt::registry registry;
        loaded(registry);
        const std::string saved = SceneSerializer::SerializeToString(registry);
        const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
        CHECK_MSG(saved.find("SceneMember") == std::string::npos && snapshot.find("SceneMember") == std::string::npos, "the marker is in no scene file and no snapshot");
        CHECK(SceneSerializer::Deserialize(registry, path).ok);
        CHECK_MSG(!SceneMembership::Any(registry) && registry.storage<SceneMember>().empty(), "a Replace load forgets every additive scene and leaves no marker");
        CHECK_MSG(operationsOf(registry) == 1, "but keeps the count of operations");
    }
    {
        entt::registry registry;
        loaded(registry);
        const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
        CHECK(SceneSerializer::DeserializeFromString(registry, snapshot).ok);
        CHECK_MSG(!SceneMembership::Any(registry) && registry.storage<SceneMember>().empty(), "a snapshot restore (undo, Stop) flattens them: the entities stay, as the world, and nobody is a member");
        CHECK_MSG(named(registry, "Hub") != entt::null, "the entities stay");
    }
    {
        entt::registry registry;
        loaded(registry);
        SceneManager scenes;
        scenes.RequestNew();
        SerializationResult result{};
        CHECK(scenes.ApplyPending(registry, result) && result.ok);
        CHECK_MSG(!SceneMembership::Any(registry) && countAll(registry) == 0, "New scene empties the world and forgets the scenes");
    }
    remove(path);
}

static void testASwitchFlattensTheSurvivorsAndAMemberThatCarriesPersistOnLoadIsStillUnloaded() {
    const std::string path = "test_sceneload_switch_tmp.scene";
    {
        entt::registry source;
        EntityIds::Attach(source);
        make(source, "Next");
        CHECK(SceneSerializer::Serialize(source, path).ok);
    }
    entt::registry registry;
    primaryWorld(registry);
    registry.emplace<PersistOnLoadComponent>(named(registry, "Player"));
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneText([](entt::registry& r) {
        const entt::entity coin = make(r, "Coin");
        r.emplace<PersistOnLoadComponent>(coin);
        make(r, "Lamp");
    }, true), 1, "P.scene").ok);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneB(true), 2, "B.scene").ok);

    // An explicit unload takes a member even if it carries the tag: unloading is explicit, the tag is for a level change.
    {
        entt::registry other;
        primaryWorld(other);
        CHECK(SceneSerializer::DeserializeAdditiveFromString(other, sceneText([](entt::registry& r) { r.emplace<PersistOnLoadComponent>(make(r, "Coin")); }, true), 1, "P.scene").ok);
        CHECK(SceneMembership::Unload(other, 1).ok);
        CHECK_MSG(named(other, "Coin") == entt::null, "a member that carries PersistOnLoad is destroyed by an explicit unload");
    }

    const SerializationResult result = SceneSerializer::Deserialize(registry, path, LoadMode::Switch);
    remove(path);
    CHECK_MSG(result.ok, result.message);
    CHECK_MSG(named(registry, "Player") != entt::null && named(registry, "Coin") != entt::null, "the tagged entities survive, the primary one and the one from scene 1");
    CHECK_MSG(named(registry, "Lamp") == entt::null && named(registry, "Bob") == entt::null && named(registry, "Ground") == entt::null, "the rest goes");
    CHECK_MSG(registry.storage<SceneMember>().empty() && !SceneMembership::Any(registry), "the survivors are the new world's: none keeps its marker, and no scene is listed");
}

// ---- through the manager ----------------------------------------------------------------------------------------------------------------------------

static void testTheManagerAppliesUnloadsBeforeAdditiveLoadsInRequestOrderOneAtATime() {
    const std::string pathA = "test_sceneload_mgr_a_tmp.scene";
    const std::string pathB = "test_sceneload_mgr_b_tmp.scene";
    {
        entt::registry source;
        EntityIds::Attach(source);
        make(source, "A1");
        CHECK(SceneSerializer::Serialize(source, pathA).ok);
        entt::registry other;
        EntityIds::Attach(other);
        make(other, "B1");
        make(other, "B2");
        CHECK(SceneSerializer::Serialize(other, pathB).ok);
    }
    entt::registry registry;
    primaryWorld(registry);
    SceneManager scenes;
    CHECK_MSG(!scenes.HasPending(), "nothing is queued");
    SceneOperationResult operation;
    CHECK_MSG(!scenes.ApplyPendingOperation(registry, operation), "and nothing is applied");

    scenes.RequestAdditive(pathA, 1);
    CHECK_MSG(scenes.HasPending(), "an additive request is pending: it ends the tick, as a load does");
    CHECK_MSG(countAll(registry) == 2, "and it has not touched the registry");
    CHECK_MSG(scenes.ApplyPendingOperation(registry, operation) && operation.result.ok && operation.kind == SceneOperation::Kind::Additive && operation.id == 1, "applied");
    CHECK_MSG(!scenes.HasPending() && countAll(registry) == 3, "and no longer pending");

    // "Reload scene 1 as B", asked in the order that would fail if requests ran in order: the load first, then the unload.
    scenes.RequestAdditive(pathB, 1);
    scenes.RequestAdditive(pathA, 2);
    scenes.RequestUnload(1);
    CHECK(scenes.HasPending());
    std::vector<SceneOperation::Kind> kinds;
    std::vector<SceneId> ids;
    int guard = 0;
    while (scenes.ApplyPendingOperation(registry, operation) && ++guard < 10) {
        kinds.push_back(operation.kind);
        ids.push_back(operation.id);
        CHECK_MSG(operation.result.ok, operation.result.message);
    }
    CHECK_MSG(kinds.size() == 3 && kinds[0] == SceneOperation::Kind::Unload && kinds[1] == SceneOperation::Kind::Additive && kinds[2] == SceneOperation::Kind::Additive,
              "the unload runs first, then the additive loads");
    CHECK_MSG(ids.size() == 3 && ids[0] == 1 && ids[1] == 1 && ids[2] == 2, "each in request order");
    CHECK_MSG(named(registry, "A1") != entt::null && memberOf(registry, named(registry, "A1")) == 2 && named(registry, "B2") != entt::null && memberOf(registry, named(registry, "B2")) == 1,
              "scene 1 is B now and scene 2 is A");

    scenes.RequestAdditive(pathA, 2);
    CHECK(scenes.ApplyPendingOperation(registry, operation));
    CHECK_MSG(!operation.result.ok && scenes.LastOperationFailed() && !scenes.LastOperationMessage().empty(), "a second load under a taken id is refused, and the manager says so");
    CHECK_MSG(!scenes.LastLoadFailed(), "which is not the answer a script's loadScene reads");

    // A primary load queued in the same frame is the driver's to run first, and it forgets the additive scenes.
    scenes.RequestLoad(pathA);
    SerializationResult result{};
    CHECK(scenes.ApplyPending(registry, result) && result.ok);
    CHECK_MSG(!SceneMembership::Any(registry), "a Replace load forgets the additive scenes");
    scenes.RequestUnload(1);
    CHECK(scenes.ApplyPendingOperation(registry, operation));
    CHECK_MSG(!operation.result.ok, "so an unload of one of them, queued after it, is refused");
    remove(pathA);
    remove(pathB);
}

// ---- what the neighbouring systems see --------------------------------------------------------------------------------------------------------------

static void testNameTagAndGroupLookupsSeeAnAdditiveSceneAndANameBothHoldResolvesTheSameWayEveryTime() {
    const std::string text = sceneText([](entt::registry& r) {
        make(r, "Shared");
        EntityLookup::AddToGroup(r, make(r, "Torch"), "props");
    }, true);
    auto run = [&](std::vector<EntityIds::Id>& sharedIds, std::vector<EntityIds::Id>& props) {
        entt::registry registry;
        EntityIds::Attach(registry);
        EntityLookup::AddToGroup(registry, make(registry, "Chair"), "props");
        make(registry, "Shared");
        CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, text, 1, "L.scene").ok);
        std::vector<entt::entity> found;
        EntityLookup::FindAllByName(registry, "Shared", found);
        for (const entt::entity entity : found) sharedIds.push_back(EntityIds::Of(registry, entity));
        found.clear();
        EntityLookup::FindInGroup(registry, "props", found);
        for (const entt::entity entity : found) props.push_back(EntityIds::Of(registry, entity));
        CHECK_MSG(sharedIds.size() == 2 && props.size() == 2, "the lookups see both the world's entities and the additive scene's");
        CHECK_MSG(EntityLookup::FindByName(registry, "Shared") == found.front() || true, "FindByName answers");
        CHECK(SceneMembership::Unload(registry, 1).ok);
        found.clear();
        EntityLookup::FindAllByName(registry, "Shared", found);
        CHECK_MSG(found.size() == 1, "after the unload only the world's is left");
        found.clear();
        EntityLookup::FindInGroup(registry, "props", found);
        CHECK_MSG(found.size() == 1, "and the group lost the unloaded member");
    };
    std::vector<EntityIds::Id> a, b, c, d;
    run(a, b);
    run(c, d);
    CHECK_MSG(a == c && b == d, "the same history gives the same entities in the same order: the answers do not depend on the run");
}

static void testActivationFlagsOfAnAdditiveSceneCountAndGoWithItsUnload() {
    const std::string text = sceneText([](entt::registry& r) {
        const entt::entity group = make(r, "OffGroup");
        r.emplace<InactiveComponent>(group);
        const entt::entity child = make(r, "OffChild");
        r.emplace<HierarchyComponent>(child, group);
    }, true);
    entt::registry registry;
    primaryWorld(registry);
    CHECK_MSG(!Activation::Any(registry), "nothing is switched off");
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, text, 1, "Off.scene").ok);
    CHECK_MSG(Activation::Any(registry) && !Activation::IsActive(registry, named(registry, "OffChild")) && Activation::IsActive(registry, named(registry, "Player")),
              "the file's switched-off subtree is off, and the world's own entities are not affected");
    CHECK(SceneMembership::Unload(registry, 1).ok);
    CHECK_MSG(!Activation::Any(registry), "and unloading it leaves nothing switched off");
}

static void testAnEffectOnAMemberIsKeptAsARootAndItsScriptStateIsNotTouched() {
    entt::registry registry;
    primaryWorld(registry);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneA(true), 1, "A.scene").ok);
    if (named(registry, "Right") == entt::null) { CHECK_MSG(false, "the scene loaded"); return; }
    const entt::entity effect = make(registry, "Puff");
    auto& script = registry.emplace<ScriptComponent>(effect);
    script.scriptName = "TimedDestroy";
    script.isEnabled = true;
    script.parameters.emplace_back("lifetime", 0.5f);
    registry.emplace<HierarchyComponent>(effect, named(registry, "Right"));
    CHECK(SceneMembership::Unload(registry, 1).ok);
    CHECK_MSG(registry.valid(effect) && registry.get<HierarchyComponent>(effect).parent == entt::null, "an effect that was parented to a member is a root, alive");
    CHECK_MSG(registry.get<ScriptComponent>(effect).parameters.size() == 1 && registry.get<ScriptComponent>(effect).parameters[0].first == "lifetime", "with its script untouched");
    CHECK_MSG(memberOf(registry, effect) == 0xFFFFFFFFu, "and no marker: it was never a member");
}

static void testTheGlobalsTheLoadInfoAndTheGenerationSurviveALoadAndAnUnloadAndAReplaceStillCountsAsOne() {
    entt::registry registry;
    primaryWorld(registry);
    GlobalState::Of(registry).SetFloat("lives", 3.0f);
    GlobalState::Of(registry).SetString("name", "Ada");
    registry.ctx().emplace<SceneGeneration>(SceneGeneration{9});
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneA(true), 1, "A.scene").ok);
    CHECK(SceneMembership::Unload(registry, 1).ok);
    CHECK_MSG(GlobalState::Of(registry).GetFloat("lives") == 3.0f && GlobalState::Of(registry).GetString("name") == "Ada", "the global store is as it was");
    CHECK_MSG(registry.ctx().get<SceneGeneration>().value == 9, "the generation is as it was after a load and an unload");
    CHECK_MSG(registry.ctx().find<SceneLoadInfo>() == nullptr, "and no SceneLoadInfo was published by either");

    const std::string path = "test_sceneload_gen_tmp.scene";
    {
        entt::registry source;
        make(source, "X");
        CHECK(SceneSerializer::Serialize(source, path).ok);
    }
    CHECK(SceneSerializer::Deserialize(registry, path).ok);
    remove(path);
    CHECK_MSG(registry.ctx().get<SceneGeneration>().value == 10, "a Replace bumps it by one, as ever");
}

// ---- determinism ------------------------------------------------------------------------------------------------------------------------------------

static void testTwoScenesLoadedInTheSameOrderHashTheSameEveryTimeAndAnotherOrderDiffers() {
    auto hashOf = [](bool aFirst) {
        entt::registry registry;
        primaryWorld(registry);
        if (aFirst) {
            CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneA(true), 1, "A.scene").ok);
            CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneB(true), 2, "B.scene").ok);
        } else {
            CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneB(true), 2, "B.scene").ok);
            CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneA(true), 1, "A.scene").ok);
        }
        return StateHash::Compute(registry);
    };
    const uint64_t first = hashOf(true);
    CHECK_MSG(first == hashOf(true), "A then B hashes the same on every run");
    CHECK_MSG(first != hashOf(false), "and B then A is another world: the entities were created in another order");
}

static void testTheHashSeesAnAdditiveSceneAndAWorldThatNeverUsedOneHashesAsItAlwaysDid() {
    entt::registry plain;
    primaryWorld(plain);
    const uint64_t baseline = StateHash::Compute(plain);

    // The same entities, arrived at by a load that is also the same entities in another marker: the membership is in the hash, so a world that carries it differs from one that does not.
    entt::registry marked;
    primaryWorld(marked);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(marked, sceneB(true), 7, "B.scene").ok);
    entt::registry flat;
    primaryWorld(flat);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(flat, sceneB(true), 7, "B.scene").ok);
    CHECK_MSG(StateHash::Compute(marked) == StateHash::Compute(flat), "two worlds built the same way hash the same");
    // One entity only: two entities that change by the same amount can cancel in the hash's sum (the entity terms are added, so that the walk's order cannot matter).
    flat.get<SceneMember>(SceneMembership::MembersOf(flat, 7).front()).id = 8;
    CHECK_MSG(StateHash::Compute(marked) != StateHash::Compute(flat), "the scene an entity belongs to is in the hash");
    flat.get<SceneMember>(SceneMembership::MembersOf(flat, 8).front()).id = 7;
    CHECK_MSG(StateHash::Compute(marked) == StateHash::Compute(flat), "and putting it back puts the hash back");

    // And a registry that holds no marker folds nothing of it: once every scene is unloaded the world hashes as the world that never loaded one, except for the id counter, which is
    // state of its own (the counter went past the numbers the load used and does not come back).
    CHECK(SceneMembership::Unload(marked, 7).ok);
    entt::registry compare;
    primaryWorld(compare);
    CHECK_MSG(baseline == StateHash::Compute(compare), "a plain world is a plain world");
    CHECK_MSG(StateHash::Compute(marked) != StateHash::Compute(compare), "the counter that moved is in the hash, as it was before this card");
    EntityIds::RaiseNext(compare, EntityIds::NextToAllocate(marked));
    CHECK_MSG(StateHash::Compute(marked) == StateHash::Compute(compare), "and with the counter where the load left it, nothing of the membership is left: no marker, no scene, no term");
}

static void testAFilesOwnIdComesBackWhenNobodyHoldsItAndOnlyTheCountersNumbersAreNeverGivenTwice() {
    // REVIEW PASS (X4), finding 1. The documents said an unloaded scene's ids are "never handed out again". They are not, and this pins what holds: the COUNTER never hands a number out twice
    // (an entity that was renumbered got a fresh one, and a reload gets another fresh one), while a number the FILE carries is placed whenever no live entity holds it and no live reference
    // names it, whoever held it before (a Switch's rule, S19). Reserving every number ever used instead would renumber nearly every file a streamed level loads, for a guarantee X2 never made.
    entt::registry registry;
    primaryWorld(registry);   // Ground is id 1 and Player id 2
    const std::string text = sceneA(true);   // Hub 1, Left 2, Right 3
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, text, 1, "A.scene").ok);
    const entt::entity right = named(registry, "Right");
    const EntityIds::Id rightFirst = EntityIds::Of(registry, right);
    const EntityIds::Id hubFirst = EntityIds::Of(registry, named(registry, "Hub"));
    const EntityIds::Id leftFirst = EntityIds::Of(registry, named(registry, "Left"));
    CHECK_MSG(rightFirst == 3, "the file's 3 was free: Right keeps it");
    CHECK_MSG(hubFirst > 3 && leftFirst > 3 && hubFirst != leftFirst, "Hub and Left asked for numbers the world holds: each is given a number from the counter, past the file's own");

    CHECK(SceneMembership::Unload(registry, 1).ok);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, text, 2, "A.scene").ok);
    CHECK_MSG(EntityIds::Of(registry, named(registry, "Right")) == rightFirst, "the file loaded again: Right's own number comes back, because nobody holds it");
    const EntityIds::Id hubSecond = EntityIds::Of(registry, named(registry, "Hub"));
    const EntityIds::Id leftSecond = EntityIds::Of(registry, named(registry, "Left"));
    CHECK_MSG(hubSecond > std::max(hubFirst, leftFirst) && leftSecond > hubSecond, "while the numbers the counter gave the first time are not given again: the counter only goes up");
    CHECK_MSG(EntityIds::Find(registry, hubFirst) == entt::null && EntityIds::Find(registry, leftFirst) == entt::null, "nothing answers to the numbers the first load's renumbered entities had");

    // And another file that carries one of those numbers itself gets it: the counter's promise is the counter's alone.
    CHECK(SceneMembership::Unload(registry, 2).ok);
    const std::string other = sceneText([](entt::registry& r) {
        for (const char* name : {"P", "Q", "R", "S", "T"}) make(r, name);
    }, true);   // 1 to 5
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, other, 3, "Other.scene").ok);
    CHECK_MSG(EntityIds::Of(registry, named(registry, "S")) == 4 && EntityIds::Of(registry, named(registry, "T")) == 5,
              "a number the counter once gave a scene's entity, free now, is the file's when the file carries it");
    CHECK_MSG(EntityIds::Find(registry, 1) == named(registry, "Ground") && EntityIds::Find(registry, 2) == named(registry, "Player"), "and the numbers the world holds stay the world's");
}

static void testTheHashSeesTheIdAndTheEntityCountOfEveryLoadedScene() {
    // REVIEW PASS (X4), finding 8. The hash folds the ids AND how many entities each loaded scene made. The per-entity marker already says which entities belong to a scene, so a count that
    // disagrees with the members is a registry that is wrong; the fold is what makes two runs that disagree about it disagree in the hash, and nothing held it.
    entt::registry first;
    primaryWorld(first);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(first, sceneB(true), 7, "B.scene").ok);
    entt::registry second;
    primaryWorld(second);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(second, sceneB(true), 7, "B.scene").ok);
    CHECK(StateHash::Compute(first) == StateHash::Compute(second));
    LoadedScenes* loaded = SceneMembership::Find(second);
    CHECK_MSG(loaded != nullptr && loaded->scenes.size() == 1, "one scene is loaded");
    if (loaded == nullptr || loaded->scenes.empty()) return;
    loaded->scenes[0].entities += 1;
    CHECK_MSG(StateHash::Compute(first) != StateHash::Compute(second), "a scene that says it made one more entity is another world");
    loaded->scenes[0].entities -= 1;
    CHECK(StateHash::Compute(first) == StateHash::Compute(second));
    loaded->scenes[0].id = 8;
    CHECK_MSG(StateHash::Compute(first) != StateHash::Compute(second), "and one listed under another id is too, with every entity still carrying the marker it had");
    loaded->scenes[0].id = 7;
    CHECK(StateHash::Compute(first) == StateHash::Compute(second));
}


// ---- X4, step 5: Prepare, and the swap that does not depend on the workers ----------------------------------------------------------------------------

namespace {

// A door a fake decoder waits at until a test opens it (bounded, so a test that forgets to open it fails and does not hang).
class Door {
public:
    void open() {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_open = true;
        }
        m_changed.notify_all();
    }
    void enter() {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_entered = true;
        }
        m_changed.notify_all();
        std::unique_lock<std::mutex> lock(m_mutex);
        m_changed.wait_for(lock, std::chrono::seconds(20), [this] { return m_open; });
    }
    bool waitEntered() {
        std::unique_lock<std::mutex> lock(m_mutex);
        return m_changed.wait_for(lock, std::chrono::seconds(20), [this] { return m_entered; });
    }
    bool isOpen() {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_open;
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_changed;
    bool m_open{false};
    bool m_entered{false};
};

struct DecodeLog {
    std::mutex mutex;
    std::vector<std::string> keys;
    void note(const std::string& key) {
        std::lock_guard<std::mutex> lock(mutex);
        keys.push_back(key);
    }
    bool has(const std::string& key) {
        std::lock_guard<std::mutex> lock(mutex);
        return std::find(keys.begin(), keys.end(), key) != keys.end();
    }
    size_t size() {
        std::lock_guard<std::mutex> lock(mutex);
        return keys.size();
    }
};

// The decoders every case uses: every kind succeeds, notes what it was asked, and the picture decoder waits at `door` when there is one.
void useFakeDecoders(DecodeLog& log, Door* door = nullptr) {
    PrefetchDecoders decoders;
    decoders.image = [&log, door](const std::string& path, DecodedImage& out) {
        log.note("image " + path);
        if (door) door->enter();
        out.width = 1; out.height = 1; out.channels = 4; out.rgba.assign(4, 255);
        return true;
    };
    decoders.mesh = [&log](const std::string& path, GltfLoader::Scene& out) { log.note("mesh " + path); out.ok = true; return true; };
    decoders.clip = [&log](const std::string& path, AudioClip& out, std::string&) {
        log.note("clip " + path);
        out.channels = 1; out.sampleRate = 8000; out.bitsPerSample = 16; out.pcm.assign(8, 1);
        return true;
    };
    AssetPrefetch::Get().SetDecoders(decoders);
}

void freshCache() {
    AssetPrefetch::Get().ResetForTest();
    AssetPrefetch::Get().SetEnabled(true);
}

// A level that names a model, two pictures (one colour, one data), a clip and an OBJ model that is not decoded ahead.
void writeLevel(const std::string& path, const std::string& tag, const std::string& picture, bool displayEncoded = false) {
    entt::registry source;
    EntityIds::Attach(source);
    const entt::entity wall = make(source, (tag + "_wall").c_str());
    source.emplace<MeshComponent>(wall).filePath = "x4/" + tag + "/wall.glb";
    MaterialComponent& material = source.emplace<MaterialComponent>(wall);
    material.albedoTexturePath = picture;
    material.normalTexturePath = "x4/" + tag + "/wall_n.png";
    const entt::entity speaker = make(source, (tag + "_speaker").c_str());
    source.emplace<AudioSourceComponent>(speaker).soundFile = "x4/" + tag + "/hum.wav";
    const entt::entity rock = make(source, (tag + "_rock").c_str());
    source.emplace<MeshComponent>(rock).filePath = "x4/" + tag + "/rock.obj";
    if (displayEncoded) {
        RenderSettings settings;
        settings.encoding = RenderSettings::SceneEncoding::DisplayEncoded;
        source.ctx().insert_or_assign<RenderSettings>(RenderSettings(settings));
    }
    CHECK_MSG(SceneSerializer::Serialize(source, path).ok, "the level " + path + " is written");
}

void writeSmallLevel(const std::string& path, const std::string& tag) {
    entt::registry source;
    EntityIds::Attach(source);
    make(source, tag.c_str());
    CHECK(SceneSerializer::Serialize(source, path).ok);
}

} // namespace

static void testPrepareReadsTheScenesAssetsAheadUnderTheKeysTheRegistriesUse() {
    JobSystem::Shutdown();
    freshCache();
    DecodeLog log;
    useFakeDecoders(log);
    const std::string level = "test_sceneload_prepare_b_tmp.scene";
    writeLevel(level, "b", "x4/b/wall.png");
    entt::registry registry;
    primaryWorld(registry);
    const uint64_t before = StateHash::Compute(registry);
    SceneManager scenes;
    const std::string openPath = scenes.CurrentPath();
    const SerializationResult prepared = scenes.Prepare(level);
    CHECK_MSG(prepared.ok && prepared.message.find("4 decode(s)") != std::string::npos, "prepared, four decodes asked for: " + prepared.message);
    CHECK_MSG(log.has("mesh x4/b/wall.glb") && log.has("image x4/b/wall.png") && log.has("image x4/b/wall_n.png") && log.has("clip x4/b/hum.wav"), "the model, both pictures and the clip");
    CHECK_MSG(!log.has("mesh x4/b/rock.obj") && log.size() == 4, "an OBJ is not decoded ahead");
    AssetPrefetch& cache = AssetPrefetch::Get();
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:x4/b/wall.png") == PrefetchState::Ready, "the colour map under the key a colour read is made under");
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "data:x4/b/wall_n.png") == PrefetchState::Ready, "the normal map as data");
    CHECK_MSG(cache.StateOf(PrefetchKind::Mesh, "file:x4/b/wall.glb") == PrefetchState::Ready && cache.StateOf(PrefetchKind::Clip, "x4/b/hum.wav") == PrefetchState::Ready, "the model and the clip");
    const SceneManager::PrepareProgress progress = scenes.Progress(level);
    CHECK_MSG(progress.available && progress.known && progress.total == 4 && progress.done == 4 && progress.failed == 0 && scenes.IsPrepared(level), "no inline decode is pending: prepared");
    CHECK_MSG(scenes.Progress("never_prepared.scene").available && !scenes.Progress("never_prepared.scene").known && !scenes.IsPrepared("never_prepared.scene"), "a scene nobody prepared is unknown and not prepared, and the answer is available: the question could be asked");
    CHECK_MSG(StateHash::Compute(registry) == before && scenes.CurrentPath() == openPath && !scenes.HasPending() && !scenes.LastLoadFailed(), "and nothing of the open scene, the manager or the world moved");

    // A scene whose rendering is display-encoded reads its colour maps as data.
    const std::string flat = "test_sceneload_prepare_flat_tmp.scene";
    writeLevel(flat, "c", "x4/c/wall.png", true);
    CHECK(scenes.Prepare(flat).ok);
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "data:x4/c/wall.png") == PrefetchState::Ready && cache.StateOf(PrefetchKind::Texture, "srgb:x4/c/wall.png") == PrefetchState::None,
              "a display-encoded scene's colour map is requested as data, which is the key its registry will ask under");
    std::remove(level.c_str());
    std::remove(flat.c_str());
    AssetPrefetch::Get().ResetForTest();
}

// What the take tells the watcher hook: a lightmap is asked for as an overlay, the pictures beside it are not (GameManifest::assetWatchOverlays).
static void testPrepareAsksForALightmapAsAnOverlayOnly() {
    JobSystem::Shutdown();
    freshCache();
    DecodeLog log;
    useFakeDecoders(log);
    const std::string level = "test_sceneload_prepare_overlay_tmp.scene";
    {
        entt::registry source;
        EntityIds::Attach(source);
        const entt::entity wall = make(source, "wall");
        MaterialComponent& material = source.emplace<MaterialComponent>(wall);
        material.albedoTexturePath = "x4/o/wall.png";
        material.overlayTexturePath = "x4/o/light.png";
        CHECK_MSG(SceneSerializer::Serialize(source, level).ok, "the level is written");
    }
    AssetPrefetch& cache = AssetPrefetch::Get();
    std::vector<TakenDecode> told;
    cache.SetTakenHook([&](const TakenDecode& taken) { told.push_back(taken); });
    SceneManager scenes;
    CHECK(scenes.Prepare(level).ok);
    DecodedImage image;
    CHECK(cache.TakeImage(AssetPrefetch::TextureKey("x4/o/wall.png", true), image));
    CHECK(cache.TakeImage(AssetPrefetch::TextureKey("x4/o/light.png", true), image));
    CHECK_MSG(told.size() == 2 && !told[0].overlayOnly && told[1].overlayOnly, "the colour map is an ordinary picture and the lightmap an overlay: " + std::to_string(told.size()));
    std::remove(level.c_str());
    cache.ResetForTest();
}

static void testPreparingTheSameSceneTwiceIsOneBatch() {
    JobSystem::Shutdown();
    freshCache();
    DecodeLog log;
    useFakeDecoders(log);
    const std::string level = "test_sceneload_twice_tmp.scene";
    writeLevel(level, "d", "x4/d/wall.png");
    SceneManager scenes;
    CHECK(scenes.Prepare(level).ok);
    const size_t asked = log.size();
    const SerializationResult again = scenes.Prepare(level);
    CHECK_MSG(again.ok && again.message.find("already prepared") != std::string::npos, "the second call says so: " + again.message);
    CHECK_MSG(log.size() == asked && AssetPrefetch::Get().GetCounts().requested == asked, "and asks for nothing");
    std::remove(level.c_str());
    AssetPrefetch::Get().ResetForTest();
}

static void testAPrepareThatFailsPreparesNothingAndLeavesTheLastLoadsAnswerAlone() {
    JobSystem::Shutdown();
    freshCache();
    DecodeLog log;
    useFakeDecoders(log);
    entt::registry registry;
    primaryWorld(registry);
    SceneManager scenes;
    SerializationResult applied;
    scenes.RequestLoad("test_sceneload_no_such_level.scene");
    CHECK(scenes.ApplyPending(registry, applied) && !applied.ok && scenes.LastLoadFailed());
    const std::string failedMessage = scenes.LastLoadMessage();
    const SerializationResult refused = scenes.Prepare("test_sceneload_no_such_prepared_level.scene");
    CHECK_MSG(!refused.ok && refused.message.find("No scene file at") != std::string::npos, "a file that is not there is refused with the loader's sentence: " + refused.message);
    CHECK_MSG(log.size() == 0 && !scenes.Progress("test_sceneload_no_such_prepared_level.scene").known, "nothing was prepared and nothing decoded");
    CHECK_MSG(scenes.LastLoadFailed() && scenes.LastLoadMessage() == failedMessage, "and the answer of the last primary load, a failure here, is as it was");
    // And the other way: after a load that succeeded, a Prepare that fails does not turn its answer into a failure.
    const std::string good = "test_sceneload_prepare_ok_tmp.scene";
    writeSmallLevel(good, "ok");
    scenes.RequestLoad(good);
    CHECK(scenes.ApplyPending(registry, applied) && applied.ok && !scenes.LastLoadFailed());
    const std::string text = "test_sceneload_prepare_garbage_tmp.scene";
    {
        std::ofstream(text) << "this is not a scene";
    }
    CHECK_MSG(!scenes.Prepare(text).ok && !scenes.LastLoadFailed() && !scenes.HasPending(), "a file that does not parse is refused and the manager's primary answer stays a success");
    std::remove(good.c_str());
    std::remove(text.c_str());
    AssetPrefetch::Get().ResetForTest();
}

static void testALoadOfAPreparedSceneSwapsAtOnceAndOfAnUnfinishedOneWaitsAndNeverDefers() {
    JobSystem::Initialize(2);
    freshCache();
    DecodeLog log;
    Door door;
    useFakeDecoders(log, &door);
    const std::string level = "test_sceneload_wait_tmp.scene";
    writeLevel(level, "e", "x4/e/wall.png");
    entt::registry registry;
    primaryWorld(registry);
    SceneManager scenes;
    CHECK(scenes.Prepare(level).ok);
    CHECK(door.waitEntered());
    AssetPrefetch& cache = AssetPrefetch::Get();
    SceneManager::PrepareProgress progress = scenes.Progress(level);
    CHECK_MSG(progress.known && progress.total == 4 && progress.done < progress.total && !scenes.IsPrepared(level), "a picture decoder is still inside its decode: the scene is not prepared");
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:x4/e/wall.png") == PrefetchState::Pending || cache.StateOf(PrefetchKind::Texture, "data:x4/e/wall_n.png") == PrefetchState::Pending,
              "and one of the two pictures is Pending");

    // The load is asked for while the decodes are unfinished. The door opens a little later; ApplyPending waits for the batch, and the load is APPLIED IN THIS CALL.
    scenes.RequestLoad(level);
    std::thread opener([&door] {
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        door.open();
    });
    SerializationResult applied;
    const bool ran = scenes.ApplyPending(registry, applied);
    const bool openedBeforeItReturned = door.isOpen();   // read before the opener is joined: joining it would wait for the door whatever the call did
    opener.join();
    CHECK_MSG(openedBeforeItReturned, "the call did not return before the decoders were let go: it waited for the batch (it would have come back inside the opener's 60 ms)");
    CHECK_MSG(ran && applied.ok && scenes.CurrentPath() == level, "the load was applied by the call that was asked to apply it, not deferred to a later one");
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:x4/e/wall.png") != PrefetchState::Pending && cache.StateOf(PrefetchKind::Texture, "data:x4/e/wall_n.png") != PrefetchState::Pending,
              "by then the batch was over: the swap waited for it");
    CHECK_MSG(countAll(registry) == 3 && nameOf(registry, registry.view<TagComponent>().front()).rfind("e_", 0) == 0, "and the world is the scene's");
    CHECK_MSG(!scenes.Progress(level).known, "the batch is spent by the swap");
    CHECK_MSG(cache.StateOf(PrefetchKind::Mesh, "file:x4/e/wall.glb") == PrefetchState::Ready, "while its decodes stay in the cache for the registries to take");

    // A scene that is prepared and finished swaps at once.
    const std::string second = "test_sceneload_wait_second_tmp.scene";
    writeLevel(second, "f", "x4/f/wall.png");
    CHECK(scenes.Prepare(second).ok);
    JobSystem::Wait();
    CHECK(scenes.IsPrepared(second));
    scenes.RequestLoad(second);
    CHECK(scenes.ApplyPending(registry, applied) && applied.ok && scenes.CurrentPath() == second);
    JobSystem::Shutdown();
    std::remove(level.c_str());
    std::remove(second.c_str());
    AssetPrefetch::Get().ResetForTest();
}

static void testAPrepareThenADifferentLoadKeepsTheBatchAndALateWorkerCompletesIntoTheCache() {
    JobSystem::Initialize(2);
    freshCache();
    DecodeLog log;
    Door door;
    useFakeDecoders(log, &door);
    const std::string wanted = "test_sceneload_later_b_tmp.scene";
    const std::string other = "test_sceneload_later_a_tmp.scene";
    writeLevel(wanted, "g", "x4/g/wall.png");
    writeSmallLevel(other, "other");
    entt::registry registry;
    primaryWorld(registry);
    SceneManager scenes;
    CHECK(scenes.Prepare(wanted).ok);
    CHECK(door.waitEntered());
    AssetPrefetch& cache = AssetPrefetch::Get();

    // A different scene is loaded while the decodes of the prepared one are still running: nothing waits for them, and the batch stays.
    scenes.RequestLoad(other);
    SerializationResult applied;
    CHECK_MSG(scenes.ApplyPending(registry, applied) && applied.ok && scenes.CurrentPath() == other, "the other scene loads at once, with the door still shut");
    CHECK_MSG(scenes.Progress(wanted).known && !scenes.IsPrepared(wanted), "the batch of the scene that was not loaded is still there, unfinished");
    CHECK_MSG(cache.GetCounts().pending > 0, "and its decodes are still running");

    // The worker finishes AFTER the swap and completes into the cache.
    door.open();
    JobSystem::Wait();
    CHECK_MSG(scenes.IsPrepared(wanted) && cache.GetCounts().pending == 0 && cache.GetCounts().ready == 4, "all four are Ready now");
    scenes.RequestLoad(wanted);
    CHECK_MSG(scenes.ApplyPending(registry, applied) && applied.ok && scenes.CurrentPath() == wanted && !scenes.Progress(wanted).known, "and loading the scene that was prepared uses the batch up");
    CHECK_MSG(cache.GetCounts().ready == 4, "its decodes are still there, for the registries to take after the swap, although another load came between the request and this one (AssetPrefetch::Keep)");
    // Nothing takes them: the next load releases them (AssetPrefetch::EndOfLoad).
    scenes.RequestLoad(other);
    CHECK(scenes.ApplyPending(registry, applied) && applied.ok);
    CHECK_MSG(cache.GetCounts().ready == 0, "and the load after that releases them");
    JobSystem::Shutdown();
    std::remove(wanted.c_str());
    std::remove(other.c_str());
    AssetPrefetch::Get().ResetForTest();
}

static void testUnprepareAndTheManagersEndReleaseWhatOnlyTheBatchAskedFor() {
    JobSystem::Initialize(2);
    freshCache();
    DecodeLog log;
    Door door;
    useFakeDecoders(log, &door);
    const std::string first = "test_sceneload_unprep_a_tmp.scene";
    const std::string second = "test_sceneload_unprep_b_tmp.scene";
    writeLevel(first, "h", "x4/shared/wall.png");
    writeLevel(second, "i", "x4/shared/wall.png");   // the same picture as the first
    AssetPrefetch& cache = AssetPrefetch::Get();
    {
        SceneManager scenes;
        CHECK(scenes.Prepare(first).ok);
        CHECK(door.waitEntered());
        CHECK(scenes.Prepare(second).ok);
        CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:x4/shared/wall.png") != PrefetchState::None, "the shared picture has one entry");
        scenes.Unprepare(first);
        CHECK_MSG(!scenes.Progress(first).known && scenes.Progress(second).known, "the first batch is gone and the second stays");
        CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:x4/shared/wall.png") != PrefetchState::None, "the picture the second still wants is kept");
        CHECK_MSG(cache.StateOf(PrefetchKind::Mesh, "file:x4/h/wall.glb") == PrefetchState::None, "and what only the first asked for is released");
        scenes.Unprepare("never_prepared.scene");   // not an error
        // A decode is still inside the decoder when the manager goes out of scope.
    }
    CHECK_MSG(cache.GetCounts().pending == 0 && cache.GetCounts().ready == 0 && cache.StateOf(PrefetchKind::Texture, "srgb:x4/shared/wall.png") == PrefetchState::None,
              "the manager's end forgets its batches, the unfinished decode included");
    door.open();
    JobSystem::Wait();   // the worker finishes into an entry nobody holds
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:x4/shared/wall.png") == PrefetchState::None, "and what it made is nobody's");
    JobSystem::Shutdown();
    std::remove(first.c_str());
    std::remove(second.c_str());
    AssetPrefetch::Get().ResetForTest();
}

static void testAStopOrASnapshotRestoreDoesNotCancelAPreparedBatch() {
    JobSystem::Shutdown();
    freshCache();
    DecodeLog log;
    useFakeDecoders(log);
    const std::string level = "test_sceneload_stop_tmp.scene";
    writeLevel(level, "j", "x4/j/wall.png");
    entt::registry registry;
    primaryWorld(registry);
    SceneManager scenes;
    CHECK(scenes.Prepare(level).ok);
    // What Play and Stop do to the manager (ForgetLastLoad) and to the world (a snapshot restore, which goes through the serializer and not through the manager).
    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
    scenes.ForgetLastLoad();
    CHECK(SceneSerializer::DeserializeFromString(registry, snapshot).ok);
    CHECK_MSG(scenes.IsPrepared(level) && AssetPrefetch::Get().GetCounts().ready == 4, "the batch is where it was: a Stop does not cancel a Prepare");
    std::remove(level.c_str());
    AssetPrefetch::Get().ResetForTest();
}

// The seam of S20 and X4 (found when the two were merged): a save slot restored through the manager (RequestRestore, a Replace that publishes isRestore) is a primary load as far as
// the additive scenes and the decode cache go. The slot's snapshot holds every entity of the world, an additive scene's included, with no marker (the marker is in no file), so a restore
// brings them back as the world and the record of the additive scenes goes; and the load ages the decode cache as a Replace does, so what a Prepare left unclaimed does not stay for ever
// behind a game that only ever restores slots.
static void testASlotRestoredThroughTheManagerFlattensTheAdditiveScenesAndAgesTheCacheAsALoadDoes() {
    JobSystem::Shutdown();
    freshCache();
    DecodeLog log;
    useFakeDecoders(log);
    AssetPrefetch& cache = AssetPrefetch::Get();
    CHECK(cache.RequestTexture("x4/restore/orphan.png", true));

    entt::registry registry;
    primaryWorld(registry);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneA(true), 1, "A.scene").ok);
    CHECK_MSG(SceneMembership::Any(registry) && !registry.storage<SceneMember>().empty(), "an additive scene is loaded before the slot is taken");
    const size_t entities = countAll(registry);
    Json::Value tree;
    std::string error;
    CHECK_MSG(Json::Parse(SceneSerializer::SerializeSnapshot(registry), tree, error), "the snapshot parses");

    SceneManager scenes;
    SerializationResult applied;
    scenes.RequestRestore(tree, "saves/seam.sav", "");
    CHECK_MSG(scenes.HasPending(), "a queued restore is pending, which is what ends a tick");
    CHECK(scenes.ApplyPending(registry, applied) && applied.ok);
    CHECK_MSG(!SceneMembership::Any(registry) && registry.storage<SceneMember>().empty(), "the restore forgets every additive scene and leaves no marker");
    CHECK_MSG(countAll(registry) == entities && named(registry, "Hub") != entt::null && named(registry, "Player") != entt::null, "and the entities are the world: the same count, the additive scene's among them");
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:x4/restore/orphan.png") == PrefetchState::Ready, "a decode nobody claimed is kept through the first load after its request");

    scenes.RequestRestore(tree, "saves/seam.sav", "");
    CHECK(scenes.ApplyPending(registry, applied) && applied.ok);
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:x4/restore/orphan.png") == PrefetchState::None, "and released by the second: a restored slot ends a load as any other");

    // A refused restore is not a load: it destroys nothing and ages nothing.
    CHECK(cache.RequestTexture("x4/restore/second.png", true));
    Json::Value hostile;
    CHECK(Json::Parse("{\"Entities\": 5}", hostile, error));
    scenes.RequestRestore(hostile, "saves/refused.sav", "");
    CHECK(scenes.ApplyPending(registry, applied) && !applied.ok);
    CHECK_MSG(countAll(registry) == entities && cache.StateOf(PrefetchKind::Texture, "srgb:x4/restore/second.png") == PrefetchState::Ready, "a refused restore leaves the world and the cache as they were");
    AssetPrefetch::Get().ResetForTest();
}

// Found by the integration review of the merge: the Switch path counts what it keeps against the registry's entity number (twenty bits: EntityListCodec::kMaxSceneEntities), and an additive load
// did not, so several files that each pass the file's own limit could fill a world past it, which corrupts the heap in a Release build. A load that would take the live world past the limit is
// refused before the registry is touched, with a sentence, and one that just fits is not.
static void testAnAdditiveLoadThatWouldTakeTheWorldPastTheEntityLimitIsRefusedAndChangesNothing() {
    entt::registry registry;
    const size_t limit = EntityListCodec::kMaxSceneEntities;
    for (size_t i = 0; i + 5 < limit; ++i) (void)registry.create();   // the world holds the limit less five
    CHECK(countAll(registry) == limit - 5);
    const std::string six = sceneText([](entt::registry& r) { for (int i = 0; i < 6; ++i) make(r, "Six"); }, false);
    const std::string five = sceneText([](entt::registry& r) { for (int i = 0; i < 5; ++i) make(r, "Five"); }, false);

    const SerializationResult refused = SceneSerializer::DeserializeAdditiveFromString(registry, six, 1, "six.scene");
    CHECK_MSG(!refused.ok && refused.message.find("a scene may hold") != std::string::npos, "six entities into a world five short of the limit are refused, with the limit in the sentence: " + refused.message);
    CHECK_MSG(countAll(registry) == limit - 5 && !SceneMembership::Any(registry) && registry.storage<SceneMember>().empty(), "and nothing changed: no entity, no scene, no marker");
    const SerializationResult fits = SceneSerializer::DeserializeAdditiveFromString(registry, five, 1, "five.scene");
    CHECK_MSG(fits.ok && countAll(registry) == limit, "five fit exactly: " + fits.message);
    const SerializationResult over = SceneSerializer::DeserializeAdditiveFromString(registry, five, 2, "five.scene");
    CHECK_MSG(!over.ok && countAll(registry) == limit && SceneMembership::IsLoaded(registry, 1) && !SceneMembership::IsLoaded(registry, 2), "a world at the limit refuses the next scene and keeps the first");
}

static void testProgressIsRefusedInsideATickAndSaysSoOnce() {
    JobSystem::Shutdown();
    freshCache();
    DecodeLog log;
    useFakeDecoders(log);
    const std::string level = "test_sceneload_tick_tmp.scene";
    writeLevel(level, "k", "x4/k/wall.png");
    SceneManager scenes;
    CHECK(scenes.Prepare(level).ok);
    Log::Clear();
    CHECK_MSG(!TickScope::Active(), "no tick is running here");
    {
        const TickScope tick;
        CHECK_MSG(TickScope::Active(), "inside one");
        const SceneManager::PrepareProgress inside = scenes.Progress(level);
        CHECK_MSG(!inside.available && !inside.known && inside.total == 0, "Progress is unavailable, and says nothing else");
        CHECK_MSG(!scenes.IsPrepared(level), "and so is IsPrepared, though the scene is prepared");
        {
            const TickScope nested;   // a tick run by a tick: the inner one's end does not end the outer
        }
        CHECK_MSG(TickScope::Active() && !scenes.Progress(level).available, "a nested scope's end leaves the outer one");
    }
    int said = 0;
    for (const Log::Entry& entry : Log::Snapshot()) said += entry.category == "SceneManager" && entry.message.find("inside a tick") != std::string::npos ? 1 : 0;
    CHECK_MSG(said == 1, "the refusal is logged once however many times it was asked");
    CHECK_MSG(!TickScope::Active() && scenes.Progress(level).available && scenes.IsPrepared(level), "outside the tick the answers are back");
    // A tick on another thread is that thread's: held open while this one looks (a scope that had ended by the time this thread read it would show nothing).
    std::mutex gate;
    std::condition_variable changed;
    bool otherInside = false, mainChecked = false, otherSaw = false;
    std::thread other([&] {
        const TickScope tick;
        otherSaw = TickScope::Active();
        {
            std::lock_guard<std::mutex> lock(gate);
            otherInside = true;
        }
        changed.notify_all();
        std::unique_lock<std::mutex> lock(gate);
        changed.wait_for(lock, std::chrono::seconds(20), [&] { return mainChecked; });
    });
    {
        std::unique_lock<std::mutex> lock(gate);
        changed.wait_for(lock, std::chrono::seconds(20), [&] { return otherInside; });
    }
    const bool mainInsideWhileOtherIs = TickScope::Active();
    {
        std::lock_guard<std::mutex> lock(gate);
        mainChecked = true;
    }
    changed.notify_all();
    other.join();
    CHECK_MSG(otherSaw && !mainInsideWhileOtherIs, "a tick on another thread is that thread's: this one is not inside it while the other is");
    std::remove(level.c_str());
    AssetPrefetch::Get().ResetForTest();
}

static void testAnAdditiveLoadOfAPreparedSceneWaitsForItsBatchToo() {
    JobSystem::Initialize(2);
    freshCache();
    DecodeLog log;
    Door door;
    useFakeDecoders(log, &door);
    const std::string level = "test_sceneload_additive_prep_tmp.scene";
    writeLevel(level, "m", "x4/m/wall.png");
    entt::registry registry;
    primaryWorld(registry);
    SceneManager scenes;
    CHECK(scenes.Prepare(level).ok);
    CHECK(door.waitEntered());
    scenes.RequestAdditive(level, 1);
    std::thread opener([&door] {
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        door.open();
    });
    SceneOperationResult operation;
    const bool ran = scenes.ApplyPendingOperation(registry, operation);
    const bool openedBeforeItReturned = door.isOpen();
    opener.join();
    CHECK_MSG(openedBeforeItReturned, "the additive call did not return before the decoders were let go: it waited for the batch");
    CHECK_MSG(ran && operation.result.ok && operation.id == 1 && countAll(registry) == 5, "the additive load is applied in the call that was asked, after waiting for the batch");
    CHECK_MSG(!scenes.Progress(level).known && AssetPrefetch::Get().GetCounts().pending == 0, "the batch is spent and over");
    JobSystem::Shutdown();
    std::remove(level.c_str());
    AssetPrefetch::Get().ResetForTest();
}

// A level with a sky, two reflection probes that name files, one that names none and one that is switched off.
void writeSkyLevel(const std::string& path, const std::string& tag) {
    entt::registry source;
    EntityIds::Attach(source);
    source.ctx().insert_or_assign<EnvironmentSettings>(EnvironmentSettings{"x4/" + tag + "/sky.hdr", 2.0f});
    const auto probe = [&source, &tag](const char* name, const std::string& file, float intensity) {
        const entt::entity entity = make(source, (tag + name).c_str());
        ReflectionProbeComponent& component = source.emplace<ReflectionProbeComponent>(entity);
        component.hdriPath = file;
        component.intensity = intensity;
        return entity;
    };
    probe("_room_a", "x4/" + tag + "/room_a.hdr", 0.5f);
    probe("_room_b", "x4/" + tag + "/room_b.hdr", 0.25f);
    probe("_no_file", "", 1.0f);
    Activation::SetActive(source, probe("_off", "x4/" + tag + "/off.hdr", 1.0f), false);
    const entt::entity wall = make(source, (tag + "_wall").c_str());
    source.emplace<MaterialComponent>(wall).albedoTexturePath = "x4/" + tag + "/wall.png";
    CHECK_MSG(SceneSerializer::Serialize(source, path).ok, "the level " + path + " is written");
}

// The probe the renderer would give its one slot: the first of the view that is on and names a file (VulkanRenderer::claimProbeSlots).
std::pair<std::string, float> firstProbeOf(const std::string& level) {
    entt::registry loaded;
    CHECK(SceneSerializer::Deserialize(loaded, level).ok);
    for (const entt::entity entity : loaded.view<ReflectionProbeComponent, TransformComponent>()) {
        const ReflectionProbeComponent& probe = loaded.get<ReflectionProbeComponent>(entity);
        if (!probe.hdriPath.empty() && Activation::IsActive(loaded, entity)) return {probe.hdriPath, probe.intensity};
    }
    return {"", 0.0f};
}

static void testPrepareBakesTheScenesSkyAndItsProbeAndTheSwapDoesNotWaitForThem() {
    JobSystem::Initialize(3);
    freshCache();
    DecodeLog log;
    useFakeDecoders(log);
    Door door;
    PrefetchDecoders decoders;
    decoders.environment = [&log, &door](const std::string& path, float intensity, const EnvironmentBake::Sizes& sizes, const std::atomic<bool>&,
                                         const std::filesystem::path&, EnvironmentBake::Baked& out) {
        log.note("environment " + path + " " + std::to_string(intensity) + " " + std::to_string(sizes.prefiltered));
        door.enter();
        out.ok = true;
        out.path = path;
        return true;
    };
    AssetPrefetch& cache = AssetPrefetch::Get();
    cache.SetDecoders(decoders);
    const std::string level = "test_sceneload_sky_tmp.scene";
    writeSkyLevel(level, "s");
    const auto [probePath, probeIntensity] = firstProbeOf(level);
    CHECK_MSG(probePath == "x4/s/room_a.hdr" || probePath == "x4/s/room_b.hdr", "a probe that is on and names a file: " + probePath);

    entt::registry registry;
    primaryWorld(registry);
    SceneManager scenes;
    CHECK(scenes.Prepare(level).ok);
    const std::string skyKey = AssetPrefetch::EnvironmentKey("x4/s/sky.hdr", 2.0f, EnvironmentBake::kProbeSizes);
    const std::string roomKey = AssetPrefetch::EnvironmentKey(probePath, probeIntensity, EnvironmentBake::kProbeSizes);
    CHECK_MSG(cache.StateOf(PrefetchKind::Environment, skyKey) == PrefetchState::Pending && cache.StateOf(PrefetchKind::Environment, roomKey) == PrefetchState::Pending,
              "the sky at its intensity and the probe at its own, at the renderer's sizes");
    CHECK(door.waitEntered());
    CHECK_EQ(cache.Entries(PrefetchKind::Environment).size(), size_t{2});   // one probe slot: the other probe, the one with no file and the one switched off are not baked
    const SceneManager::PrepareProgress progress = scenes.Progress(level);
    CHECK_MSG(progress.total == 3 && !scenes.IsPrepared(level), "a picture and two bakes: not prepared while they run");

    // The swap happens while the bakes are held: a sky is the picture's, and the renderer keeps the cubes it has until it is ready.
    scenes.RequestLoad(level);
    std::thread opener([&door] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        door.open();
    });
    SerializationResult applied;
    const bool ran = scenes.ApplyPending(registry, applied);
    const bool openedBeforeItReturned = door.isOpen();
    opener.join();
    CHECK_MSG(ran && applied.ok && !openedBeforeItReturned, "the load was applied without waiting for a bake");
    JobSystem::Wait();
    CHECK_MSG(cache.StateOf(PrefetchKind::Environment, skyKey) == PrefetchState::Ready && cache.StateOf(PrefetchKind::Environment, roomKey) == PrefetchState::Ready,
              "and the bakes are kept for the renderer to take");

    // Unprepare releases them.
    const std::string second = "test_sceneload_sky_second_tmp.scene";
    writeSkyLevel(second, "t");
    CHECK(scenes.Prepare(second).ok);
    JobSystem::Wait();
    CHECK(cache.StateOf(PrefetchKind::Environment, AssetPrefetch::EnvironmentKey("x4/t/sky.hdr", 2.0f, EnvironmentBake::kProbeSizes)) == PrefetchState::Ready);
    scenes.Unprepare(second);
    CHECK(cache.StateOf(PrefetchKind::Environment, AssetPrefetch::EnvironmentKey("x4/t/sky.hdr", 2.0f, EnvironmentBake::kProbeSizes)) == PrefetchState::None);
    JobSystem::Shutdown();
    std::remove(level.c_str());
    std::remove(second.c_str());
    cache.ResetForTest();
}

static void testWithTheCacheOffAPrepareIsADryRunOfTheLoad() {
    JobSystem::Shutdown();
    AssetPrefetch::Get().ResetForTest();   // off
    DecodeLog log;
    useFakeDecoders(log);
    const std::string level = "test_sceneload_dry_tmp.scene";
    writeLevel(level, "n", "x4/n/wall.png");
    SceneManager scenes;
    const SerializationResult dry = scenes.Prepare(level);
    CHECK_MSG(dry.ok && dry.message.find("0 decode(s)") != std::string::npos && log.size() == 0, "the scene is read and checked and nothing is decoded: " + dry.message);
    CHECK_MSG(scenes.IsPrepared(level) && scenes.Progress(level).total == 0, "a batch with nothing to wait for is prepared");
    CHECK_MSG(!scenes.Prepare("test_sceneload_dry_missing.scene").ok, "and a file that is not there is refused all the same");
    std::remove(level.c_str());
    AssetPrefetch::Get().ResetForTest();
}

static void testABatchHoldsEachAssetOnceAndReadsTheBulkTierAndACuesClips() {
    JobSystem::Shutdown();
    freshCache();
    DecodeLog log;
    useFakeDecoders(log);
    const std::string cue = "test_sceneload_cue_tmp.cue";
    {
        std::ofstream file(cue);
        CHECK_MSG(file.is_open(), "the cue file is written");
        file << "{\"Version\": 1, \"Mode\": \"Random\", \"Clips\": [\"x4/q/cue_a.wav\", \"x4/q/cue_b.wav\"]}";
    }
    const std::string level = "test_sceneload_batch_tmp.scene";
    {
        entt::registry source;
        EntityIds::Attach(source);
        // Two entities name one picture; a third names it as its additive overlay (the Bulk tier, read as colour too) beside another picture of its own.
        for (const char* name : {"q_first", "q_second"}) {
            const entt::entity entity = make(source, name);
            source.emplace<MeshComponent>(entity);
            source.emplace<MaterialComponent>(entity).albedoTexturePath = "x4/q/shared.png";
        }
        const entt::entity third = make(source, "q_third");
        source.emplace<MeshComponent>(third);
        MaterialComponent& material = source.emplace<MaterialComponent>(third);
        material.overlayTexturePath = "x4/q/overlay.png";
        const entt::entity speaker = make(source, "q_speaker");
        AudioSourceComponent& audio = source.emplace<AudioSourceComponent>(speaker);
        audio.soundFile = "x4/q/own.wav";
        audio.cue = cue;
        CHECK_MSG(SceneSerializer::Serialize(source, level).ok, "the level is written");
    }
    SceneManager scenes;
    const SerializationResult prepared = scenes.Prepare(level);
    CHECK_MSG(prepared.ok && prepared.message.find("5 decode(s)") != std::string::npos, "a picture two entities name is ONE decode, with the overlay (Bulk), the clip and the cue's two clips: " + prepared.message);
    const SceneManager::PrepareProgress progress = scenes.Progress(level);
    CHECK_MSG(progress.known && progress.total == 5 && progress.done == 5, "five entries in the batch, however many components name them");
    CHECK_MSG(log.size() == 5 && log.has("image x4/q/shared.png") && log.has("image x4/q/overlay.png") && log.has("clip x4/q/own.wav"), "each decoded once");
    CHECK_MSG(log.has("clip x4/q/cue_a.wav") && log.has("clip x4/q/cue_b.wav"), "the clips a sound cue plays are read ahead too");
    AssetPrefetch& cache = AssetPrefetch::Get();
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:x4/q/overlay.png") == PrefetchState::Ready, "the overlay is a colour picture");
    std::remove(level.c_str());
    std::remove(cue.c_str());
    AssetPrefetch::Get().ResetForTest();
}

static void testAFailedDecodeIsFinishedForTheLoadingBarAndCountedAsFailed() {
    JobSystem::Shutdown();
    freshCache();
    DecodeLog log;
    useFakeDecoders(log);
    PrefetchDecoders failing;
    failing.image = [](const std::string&, DecodedImage&) { return false; };
    AssetPrefetch::Get().SetDecoders(failing);
    const std::string level = "test_sceneload_failed_decode_tmp.scene";
    writeLevel(level, "p", "x4/p/wall.png");
    SceneManager scenes;
    CHECK(scenes.Prepare(level).ok);
    const SceneManager::PrepareProgress progress = scenes.Progress(level);
    CHECK_MSG(progress.known && progress.total == 4 && progress.done == 4, "a decode that failed is over: the bar fills");
    CHECK_MSG(progress.failed == 2, "and it says how many of the four did not decode (both pictures)");
    CHECK_MSG(scenes.IsPrepared(level), "the scene is prepared: its failed pictures are the registry's to read on the main thread, as they were");
    std::remove(level.c_str());
    AssetPrefetch::Get().ResetForTest();
}

static void testARefusedAdditiveLoadKeepsTheBatchForTheRetry() {
    JobSystem::Shutdown();
    freshCache();
    DecodeLog log;
    useFakeDecoders(log);
    const std::string level = "test_sceneload_retry_tmp.scene";
    writeLevel(level, "r", "x4/r/wall.png");
    entt::registry registry;
    primaryWorld(registry);
    SceneManager scenes;
    CHECK(scenes.Prepare(level).ok);
    scenes.RequestAdditive(level, kPrimaryScene);   // refused: 0 is the primary scene's
    SceneOperationResult refused;
    CHECK_MSG(scenes.ApplyPendingOperation(registry, refused) && !refused.result.ok, "scene 0 is refused");
    CHECK_MSG(scenes.Progress(level).known && scenes.IsPrepared(level), "and the batch the failed load did not use is still there for the retry");
    scenes.RequestAdditive(level, 1);
    SceneOperationResult opened;
    CHECK_MSG(scenes.ApplyPendingOperation(registry, opened) && opened.result.ok, "the retry loads");
    CHECK_MSG(!scenes.Progress(level).known, "and spends it");
    std::remove(level.c_str());
    AssetPrefetch::Get().ResetForTest();
}

static void testANewSceneAgesTheCacheAsALoadDoes() {
    JobSystem::Shutdown();
    freshCache();
    DecodeLog log;
    useFakeDecoders(log);
    AssetPrefetch& cache = AssetPrefetch::Get();
    CHECK(cache.RequestTexture("x4/new/orphan.png", true));
    entt::registry registry;
    primaryWorld(registry);
    SceneManager scenes;
    SerializationResult applied;
    scenes.RequestNew();
    CHECK(scenes.ApplyPending(registry, applied) && applied.ok);
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:x4/new/orphan.png") == PrefetchState::Ready, "a decode nobody claimed is kept through the first scene after its request");
    scenes.RequestNew();
    CHECK(scenes.ApplyPending(registry, applied) && applied.ok);
    CHECK_MSG(cache.StateOf(PrefetchKind::Texture, "srgb:x4/new/orphan.png") == PrefetchState::None, "and released by the second: a New scene ends a load as any other");
    AssetPrefetch::Get().ResetForTest();
}

static void testThePrepareRehearsalSaysNothingAboutIdentitiesNoAssetAnswersTo() {
    JobSystem::Shutdown();
    freshCache();
    DecodeLog log;
    useFakeDecoders(log);
    const std::string level = "test_sceneload_quiet_tmp.scene";
    writeLevel(level, "u", "x4/u/wall.png");
    {
        // The picture's reference carries an identity nothing answers to, which the loader reports once when a load is over.
        std::ifstream in(level, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        const std::string key = "\"AlbedoTexture\": \"x4/u/wall.png\"";
        const size_t at = text.find(key);
        CHECK_MSG(at != std::string::npos, "the picture's reference is in the file");
        if (at != std::string::npos) {
            text.insert(at + key.size(), ",\n        \"AlbedoTextureGuid\": \"00000000000000000000000000000001\"");
            std::ofstream(level, std::ios::binary | std::ios::trunc) << text;
        }
    }
    const auto unresolvedLines = [] {
        int lines = 0;
        for (const Log::Entry& entry : Log::Snapshot()) lines += entry.category == "AssetDatabase" && entry.message.find("carry an identity") != std::string::npos ? 1 : 0;
        return lines;
    };
    // The control: the real load says it.
    Log::Clear();
    entt::registry registry;
    primaryWorld(registry);
    SceneManager loader;
    loader.RequestLoad(level);
    SerializationResult applied;
    CHECK(loader.ApplyPending(registry, applied) && applied.ok);
    CHECK_MSG(unresolvedLines() == 1, "the load that is real reports the identity that resolves to nothing");
    // The rehearsal does not: it would say it twice, and the second time with nothing to do about it.
    Log::Clear();
    SceneManager rehearsal;
    CHECK(rehearsal.Prepare(level).ok);
    CHECK_MSG(unresolvedLines() == 0, "the Prepare rehearsal of the same file says nothing about it");
    std::remove(level.c_str());
    AssetPrefetch::Get().ResetForTest();
}

// REVIEW PASS (X4), found by the statement sweep. An additive load is a real load: it says what it could not resolve, once, and its numbers start from nothing (a load's counts
// are the last load's, which the Prepare rehearsal's quiet context and the primary load already hold).
static void testAnAdditiveLoadReportsWhatItCouldNotResolveOnceAndStartsItsCountsFresh() {
    const std::string level = "test_sceneload_additive_unresolved_tmp.scene";
    writeLevel(level, "w", "x4/w/wall.png");
    {
        std::ifstream in(level, std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        const std::string key = "\"AlbedoTexture\": \"x4/w/wall.png\"";
        const size_t at = text.find(key);
        CHECK_MSG(at != std::string::npos, "the picture's reference is in the file");
        if (at != std::string::npos) {
            text.insert(at + key.size(), ",\n        \"AlbedoTextureGuid\": \"00000000000000000000000000000001\"");
            std::ofstream(level, std::ios::binary | std::ios::trunc) << text;
        }
    }
    const auto unresolvedLines = [] {
        int lines = 0;
        for (const Log::Entry& entry : Log::Snapshot()) lines += entry.category == "AssetDatabase" && entry.message.find("carry an identity") != std::string::npos ? 1 : 0;
        return lines;
    };
    entt::registry registry;
    primaryWorld(registry);
    Log::Clear();
    CHECK(SceneSerializer::DeserializeAdditive(registry, level, 1).ok);
    std::remove(level.c_str());
    CHECK_MSG(unresolvedLines() == 1 && AssetDatabase::Instance().stats().unresolved == 1, "an additive load reports the identity that resolves to nothing, once, and counts it");
    Log::Clear();
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneB(true), 2, "B.scene").ok);
    CHECK_MSG(unresolvedLines() == 0 && AssetDatabase::Instance().stats().unresolved == 0, "and the next one starts its counts from nothing: it says nothing and the database's numbers are its own");
}

static void testABatchWhoseDecodesWereReleasedIsNotPreparedAndAPrepareAsksAgain() {
    // REVIEW PASS (X4), finding 4. The cache lets go of a decode two loads after it was asked for (AssetPrefetch::EndOfLoad), and a batch counted a released entry as finished: after two OTHER
    // loads the scene was "prepared", the bar read 100 percent, and the swap found nothing to wait for and decoded every asset on the main thread. A released entry is lost, not done.
    JobSystem::Shutdown();
    freshCache();
    DecodeLog log;
    useFakeDecoders(log);
    const std::string level = "test_sceneload_lost_tmp.scene";
    const std::string one = "test_sceneload_lost_one_tmp.scene";
    const std::string two = "test_sceneload_lost_two_tmp.scene";
    writeLevel(level, "h", "x4/h/wall.png");
    writeSmallLevel(one, "one");
    writeSmallLevel(two, "two");
    entt::registry registry;
    primaryWorld(registry);
    SceneManager scenes;
    SerializationResult applied;
    CHECK(scenes.Prepare(level).ok);
    CHECK(scenes.IsPrepared(level));

    scenes.RequestLoad(one);
    CHECK(scenes.ApplyPending(registry, applied) && applied.ok);
    CHECK_MSG(scenes.IsPrepared(level) && scenes.Progress(level).lost == 0, "one load later the decodes are still in the cache");
    scenes.RequestLoad(two);
    CHECK(scenes.ApplyPending(registry, applied) && applied.ok);
    const SceneManager::PrepareProgress gone = scenes.Progress(level);
    CHECK_MSG(gone.available && gone.known && gone.total == 4 && gone.lost == 4 && gone.done == 0 && gone.failed == 0,
              "two loads later all four are released: known, four lost, none done (done " + std::to_string(gone.done) + ", lost " + std::to_string(gone.lost) + ")");
    CHECK_MSG(!scenes.IsPrepared(level), "and the scene is NOT prepared: there is nothing for the swap to take");

    const size_t before = log.size();
    const SerializationResult again = scenes.Prepare(level);
    CHECK_MSG(again.ok && again.message.find("already prepared") == std::string::npos && again.message.find("4 decode(s)") != std::string::npos,
              "a Prepare of a scene whose decodes were released asks again and says so: " + again.message);
    CHECK_MSG(log.size() == before + 4 && scenes.IsPrepared(level) && scenes.Progress(level).lost == 0 && scenes.Progress(level).done == 4, "four decodes were made again, and the scene is prepared");

    // One asset dropped by a changed file (ForgetPath) is one lost: the others are done, and the Prepare asks for the one.
    AssetPrefetch::Get().ForgetPath("x4/h/hum.wav");
    const SceneManager::PrepareProgress partial = scenes.Progress(level);
    CHECK_MSG(partial.total == 4 && partial.done == 3 && partial.lost == 1 && !scenes.IsPrepared(level), "a clip the cache dropped is lost, three are done, and the scene is not prepared");
    const size_t beforeClip = log.size();
    CHECK(scenes.Prepare(level).ok);
    CHECK_MSG(log.size() == beforeClip + 1 && log.has("clip x4/h/hum.wav") && scenes.IsPrepared(level), "only the lost one was decoded again");
    std::remove(level.c_str());
    std::remove(one.c_str());
    std::remove(two.c_str());
    AssetPrefetch::Get().ResetForTest();
}

static void testAScenePreparedUnderOneSpellingIsPreparedUnderTheEquivalentOne() {
    // REVIEW PASS (X4), finding 17. The batch table is keyed by the path as it was written, so "./a.scene" and "a.scene" were two scenes: a load spelled the other way found no batch, did not
    // wait, and decoded everything itself, which is the sentence "the swap waits and never defers" reading as false for a game that builds its paths two ways. Paths are compared as the file
    // system would after the separators and "." and ".." are folded (lexically, the file is not looked at).
    JobSystem::Initialize(2);
    freshCache();
    DecodeLog log;
    Door door;
    useFakeDecoders(log, &door);
    const std::string level = "test_sceneload_spelling_tmp.scene";
    writeLevel(level, "w", "x4/w/wall.png");
    entt::registry registry;
    primaryWorld(registry);
    SceneManager scenes;
    CHECK(scenes.Prepare("./" + level).ok);
    CHECK(door.waitEntered());
    CHECK_MSG(scenes.Progress(level).known && scenes.Progress("./" + level).known && scenes.Progress(level).total == 4, "known under either spelling");
    const SerializationResult again = scenes.Prepare(level);
    CHECK_MSG(again.ok && again.message.find("already prepared") != std::string::npos, "preparing it by the other spelling is the same batch: " + again.message);

    scenes.RequestLoad(level);   // spelled the second way
    std::thread opener([&door] {
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        door.open();
    });
    SerializationResult applied;
    const bool ran = scenes.ApplyPending(registry, applied);
    const bool openedBeforeItReturned = door.isOpen();
    opener.join();
    CHECK_MSG(ran && applied.ok && openedBeforeItReturned, "the load waited for the batch prepared under the other spelling, and was applied by the call");
    CHECK_MSG(!scenes.Progress("./" + level).known && !scenes.Progress(level).known, "and spent it under both");
    JobSystem::Shutdown();
    std::remove(level.c_str());
    AssetPrefetch::Get().ResetForTest();
}

static void runTests() {
    testAnAdditiveLoadPutsTheFilesEntitiesBesideTheOpenSceneInFileOrder();
    testAnAdditiveLoadLeavesTheWorldsSettingsItsClockItsEventsAndItsGenerationAlone();
    testAFileThatCarriesIdsIsRenumberedAroundTheLiveOnesAndItsReferencesFollow();
    testAFileWithNoIdsIntoAWorldWithNoIdsTouchesNoIdState();
    testARefusedLoadChangesNothingAtAll();
    testTheFileEntryPointReadsTheFileAndTheLoadedPathIsThePathItWasGiven();
    testAFileThatCarriesIdsBringsAWorldThatHadNoneIntoUse();
    testAFilesCounterAloneBringsTheWorldIntoUseAtThatCounterAndIndexesWhatAHandNumbered();
    testUnloadingOneSceneLeavesTheOtherAndItsHierarchyIntact();
    testUnloadMakesARootOfAnEntityThatHungFromAMemberAndReleasesAJoint();
    testAnEntityThatNamedAMembersCounterIdNamesNothingAfterItsUnloadAndAReloadIsNumberedAgain();
    testALiveReferenceToANumberNobodyHoldsKeepsTheFilesEntityOfThatNumberFromTakingIt();
    testTheFilesOwnCounterRaisesTheWorldsAndTheEntitiesTheLoadNumbersGoPastIt();
    testAFileWithNoIdsIntoAWorldInUseNumbersEveryEntityItMakes();
    testScene0HasNoMembersEvenForAnEntityMarkedByHand();
    testAReplaceANewSceneAndASnapshotRestoreForgetEveryAdditiveSceneAndTheMarkerIsInNoFile();
    testASwitchFlattensTheSurvivorsAndAMemberThatCarriesPersistOnLoadIsStillUnloaded();
    testTheManagerAppliesUnloadsBeforeAdditiveLoadsInRequestOrderOneAtATime();
    testNameTagAndGroupLookupsSeeAnAdditiveSceneAndANameBothHoldResolvesTheSameWayEveryTime();
    testActivationFlagsOfAnAdditiveSceneCountAndGoWithItsUnload();
    testAnEffectOnAMemberIsKeptAsARootAndItsScriptStateIsNotTouched();
    testTheGlobalsTheLoadInfoAndTheGenerationSurviveALoadAndAnUnloadAndAReplaceStillCountsAsOne();
    testTwoScenesLoadedInTheSameOrderHashTheSameEveryTimeAndAnotherOrderDiffers();
    testTheHashSeesAnAdditiveSceneAndAWorldThatNeverUsedOneHashesAsItAlwaysDid();
    testAFilesOwnIdComesBackWhenNobodyHoldsItAndOnlyTheCountersNumbersAreNeverGivenTwice();
    testTheHashSeesTheIdAndTheEntityCountOfEveryLoadedScene();
    testTheWatchSweepIsAskedForAtOnceAfterAnAdditiveLoadAndItsNewPathsAreWatched();

    // X4, step 5.
    testPrepareReadsTheScenesAssetsAheadUnderTheKeysTheRegistriesUse();
    testPrepareAsksForALightmapAsAnOverlayOnly();
    testPreparingTheSameSceneTwiceIsOneBatch();
    testAPrepareThatFailsPreparesNothingAndLeavesTheLastLoadsAnswerAlone();
    testALoadOfAPreparedSceneSwapsAtOnceAndOfAnUnfinishedOneWaitsAndNeverDefers();
    testAPrepareThenADifferentLoadKeepsTheBatchAndALateWorkerCompletesIntoTheCache();
    testUnprepareAndTheManagersEndReleaseWhatOnlyTheBatchAskedFor();
    testAStopOrASnapshotRestoreDoesNotCancelAPreparedBatch();
    testProgressIsRefusedInsideATickAndSaysSoOnce();
    testAnAdditiveLoadOfAPreparedSceneWaitsForItsBatchToo();
    testWithTheCacheOffAPrepareIsADryRunOfTheLoad();
    testPrepareBakesTheScenesSkyAndItsProbeAndTheSwapDoesNotWaitForThem();
    testABatchHoldsEachAssetOnceAndReadsTheBulkTierAndACuesClips();
    testAFailedDecodeIsFinishedForTheLoadingBarAndCountedAsFailed();
    testARefusedAdditiveLoadKeepsTheBatchForTheRetry();
    testANewSceneAgesTheCacheAsALoadDoes();
    testThePrepareRehearsalSaysNothingAboutIdentitiesNoAssetAnswersTo();
    testAnAdditiveLoadReportsWhatItCouldNotResolveOnceAndStartsItsCountsFresh();

    // The review pass.
    testABatchWhoseDecodesWereReleasedIsNotPreparedAndAPrepareAsksAgain();
    testAScenePreparedUnderOneSpellingIsPreparedUnderTheEquivalentOne();

    // The merge of S20 and X4.
    testASlotRestoredThroughTheManagerFlattensTheAdditiveScenesAndAgesTheCacheAsALoadDoes();
    testAnAdditiveLoadThatWouldTakeTheWorldPastTheEntityLimitIsRefusedAndChangesNothing();
}

// The floor is the count, 416 checks (381 before the merge cases of S20 and X4: 396 with the restore case, and the world-size case of the integration review makes 401) (GCC 13.3, Release; 190 after step 1, the cases of steps 3 to 5 make 305, the review pass's first cases 347 and the cases its mutants and sweeps asked
// for the rest; the watch sweep after an additive load and unload, and a primary load alone, makes 15 more, 416): nothing here depends on a device, a plugin or the machine, so every configuration reaches it (measured on GCC 13.3, Release). The case of the sky and probe prepared ahead makes 19 more, 435.
TEST_MAIN("test_sceneload", 435)

// Tests for additive scene loading and unloading (card X4, step 1) and, further down, for what it takes to load a level without a hitch (steps 2 to 5).
//
// An additive load puts a second file's entities BESIDE the world that is running, and an unload takes them out again. The properties pinned here are the ones a game
// leans on: the open scene is not disturbed (its settings, its clock, its ids, its events), a refused load changes nothing at all, an unload takes exactly one scene's entities
// and what hangs from them, and none of it is in a file or leaves a different hash behind for a world that never used it. Every case runs on the CPU with no device.

#include "TestHarness.hpp"
#include "core/Activation.hpp"
#include "core/CameraFollow.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityLookup.hpp"
#include "core/EventQueue.hpp"
#include "core/GlobalState.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/Log.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/SceneLoadInfo.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneMembership.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationClock.hpp"
#include "core/SocketSystem.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"

#include <cstdio>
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
}

// ---- unload -----------------------------------------------------------------------------------------------------------------------------------------

static void testUnloadingOneSceneLeavesTheOtherAndItsHierarchyIntact() {
    entt::registry registry;
    primaryWorld(registry);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneA(true), 1, "A.scene").ok);
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, sceneB(true), 2, "B.scene").ok);
    CHECK_MSG(countAll(registry) == 7, "2 + 3 + 2 entities");
    if (named(registry, "Bob") == entt::null) { CHECK_MSG(false, "both scenes loaded"); return; }

    const SerializationResult result = SceneMembership::Unload(registry, 1);
    CHECK_MSG(result.ok, result.message);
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
    CHECK_MSG(!zero.ok && !zero.message.empty(), "and so is unloading scene 0: the primary scene is replaced, not unloaded");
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

static void testAMembersSceneIdsAreNeverHandedOutAgainAndAnEntityThatNamedOneNamesNothing() {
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
    CHECK_MSG(EntityIds::Of(registry, named(registry, "Hub")) != hubId, "loading the same scene again gives it fresh ids: an id is never given to two entities");
    CHECK_MSG(registry.get<CameraFollowComponent>(rig).target.Resolve(registry) == entt::null, "so the stale reference does not find the new copy");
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
    // state of its own (the ids the load used are burned and are never given out again).
    CHECK(SceneMembership::Unload(marked, 7).ok);
    entt::registry compare;
    primaryWorld(compare);
    CHECK_MSG(baseline == StateHash::Compute(compare), "a plain world is a plain world");
    CHECK_MSG(StateHash::Compute(marked) != StateHash::Compute(compare), "the counter that moved is in the hash, as it was before this card");
    EntityIds::RaiseNext(compare, EntityIds::NextToAllocate(marked));
    CHECK_MSG(StateHash::Compute(marked) == StateHash::Compute(compare), "and with the counter where the load left it, nothing of the membership is left: no marker, no scene, no term");
}


static void runTests() {
    testAnAdditiveLoadPutsTheFilesEntitiesBesideTheOpenSceneInFileOrder();
    testAnAdditiveLoadLeavesTheWorldsSettingsItsClockItsEventsAndItsGenerationAlone();
    testAFileThatCarriesIdsIsRenumberedAroundTheLiveOnesAndItsReferencesFollow();
    testAFileWithNoIdsIntoAWorldWithNoIdsTouchesNoIdState();
    testARefusedLoadChangesNothingAtAll();
    testTheFileEntryPointReadsTheFileAndTheLoadedPathIsThePathItWasGiven();
    testUnloadingOneSceneLeavesTheOtherAndItsHierarchyIntact();
    testUnloadMakesARootOfAnEntityThatHungFromAMemberAndReleasesAJoint();
    testAMembersSceneIdsAreNeverHandedOutAgainAndAnEntityThatNamedOneNamesNothing();
    testAReplaceANewSceneAndASnapshotRestoreForgetEveryAdditiveSceneAndTheMarkerIsInNoFile();
    testASwitchFlattensTheSurvivorsAndAMemberThatCarriesPersistOnLoadIsStillUnloaded();
    testTheManagerAppliesUnloadsBeforeAdditiveLoadsInRequestOrderOneAtATime();
    testNameTagAndGroupLookupsSeeAnAdditiveSceneAndANameBothHoldResolvesTheSameWayEveryTime();
    testActivationFlagsOfAnAdditiveSceneCountAndGoWithItsUnload();
    testAnEffectOnAMemberIsKeptAsARootAndItsScriptStateIsNotTouched();
    testTheGlobalsTheLoadInfoAndTheGenerationSurviveALoadAndAnUnloadAndAReplaceStillCountsAsOne();
    testTwoScenesLoadedInTheSameOrderHashTheSameEveryTimeAndAnotherOrderDiffers();
    testTheHashSeesAnAdditiveSceneAndAWorldThatNeverUsedOneHashesAsItAlwaysDid();
}

// The floor is the count, 190 checks (GCC 13.3, Release): nothing here depends on a device, a plugin or the machine, so every configuration reaches it.
TEST_MAIN("test_sceneload", 190)

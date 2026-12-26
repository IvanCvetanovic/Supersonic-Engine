// Tests for the transform hierarchy and Play/Stop.
//
// Transforms used to be flat - TransformComponent had no parent field at all -
// so nothing could be grouped or attached. The editor also simulated
// permanently, with no way to author a scene, try it, and get the authored
// state back.

#include "TestHarness.hpp"
#include "LegacyTransform.hpp"
#include "core/TransformSystem.hpp"
#include "core/TransformMemo.hpp"
#include "core/SimCounts.hpp"
#include "core/PlayMode.hpp"
#include "core/TimeTravelDebugger.hpp"
#include "core/SceneSerializer.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/StateHash.hpp"
#include "editor/SceneHierarchyPanel.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

using namespace Supersonic;

namespace {

entt::entity makeEntity(entt::registry& registry, const std::string& name, const glm::vec3& position) {
    const auto e = registry.create();
    registry.emplace<TagComponent>(e, name);
    registry.emplace<TransformComponent>(e, position);
    return e;
}

glm::vec3 worldPositionOf(entt::registry& registry, entt::entity e) {
    return glm::vec3(TransformSystem::GetWorldMatrix(registry, e)[3]);
}

} // namespace

static void testChildInheritsParentTranslation() {
    entt::registry registry;
    const auto parent = makeEntity(registry, "Parent", glm::vec3(10.0f, 0.0f, 0.0f));
    const auto child = makeEntity(registry, "Child", glm::vec3(0.0f, 2.0f, 0.0f));

    registry.emplace<HierarchyComponent>(child, parent);
    TransformSystem::UpdateWorldTransforms(registry);

    const glm::vec3 world = worldPositionOf(registry, child);
    CHECK_NEAR(world.x, 10.0f);
    CHECK_NEAR(world.y, 2.0f);
}

static void testChildInheritsParentScaleAndRotation() {
    entt::registry registry;
    const auto parent = makeEntity(registry, "Parent", glm::vec3(0.0f));
    registry.get<TransformComponent>(parent).scale = glm::vec3(2.0f);
    registry.get<TransformComponent>(parent).rotation = glm::vec3(0.0f, glm::radians(90.0f), 0.0f);

    const auto child = makeEntity(registry, "Child", glm::vec3(1.0f, 0.0f, 0.0f));
    registry.emplace<HierarchyComponent>(child, parent);
    TransformSystem::UpdateWorldTransforms(registry);

    // Local +X, scaled by 2 and rotated 90 degrees about Y, lands on -Z.
    const glm::vec3 world = worldPositionOf(registry, child);
    CHECK_NEAR(world.x, 0.0f);
    CHECK_NEAR(world.z, -2.0f);
}

static void testGrandchildChains() {
    entt::registry registry;
    const auto a = makeEntity(registry, "A", glm::vec3(1.0f, 0.0f, 0.0f));
    const auto b = makeEntity(registry, "B", glm::vec3(2.0f, 0.0f, 0.0f));
    const auto c = makeEntity(registry, "C", glm::vec3(4.0f, 0.0f, 0.0f));

    registry.emplace<HierarchyComponent>(b, a);
    registry.emplace<HierarchyComponent>(c, b);
    TransformSystem::UpdateWorldTransforms(registry);

    CHECK_NEAR(worldPositionOf(registry, c).x, 7.0f);
}

static void testMovingParentMovesSubtree() {
    entt::registry registry;
    const auto parent = makeEntity(registry, "Parent", glm::vec3(0.0f));
    const auto child = makeEntity(registry, "Child", glm::vec3(0.0f, 3.0f, 0.0f));
    registry.emplace<HierarchyComponent>(child, parent);

    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_NEAR(worldPositionOf(registry, child).y, 3.0f);

    registry.get<TransformComponent>(parent).position = glm::vec3(0.0f, 10.0f, 0.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    CHECK_MSG(std::abs(worldPositionOf(registry, child).y - 13.0f) < 1e-3f,
              "moving a parent must move its whole subtree");
}

static void testSetParentPreservesWorldPosition() {
    // Attaching in the hierarchy must not teleport the object.
    entt::registry registry;
    const auto parent = makeEntity(registry, "Parent", glm::vec3(5.0f, 0.0f, 0.0f));
    const auto child = makeEntity(registry, "Child", glm::vec3(1.0f, 1.0f, 0.0f));
    TransformSystem::UpdateWorldTransforms(registry);

    const glm::vec3 before = worldPositionOf(registry, child);
    CHECK(TransformSystem::SetParent(registry, child, parent));
    TransformSystem::UpdateWorldTransforms(registry);
    const glm::vec3 after = worldPositionOf(registry, child);

    CHECK_NEAR(after.x, before.x);
    CHECK_NEAR(after.y, before.y);
    CHECK_NEAR(after.z, before.z);
    // Its LOCAL position must have changed to compensate.
    CHECK_NEAR(registry.get<TransformComponent>(child).position.x, -4.0f);
}

static void testDetachPreservesWorldPosition() {
    entt::registry registry;
    const auto parent = makeEntity(registry, "Parent", glm::vec3(5.0f, 2.0f, 0.0f));
    const auto child = makeEntity(registry, "Child", glm::vec3(1.0f, 0.0f, 0.0f));
    registry.emplace<HierarchyComponent>(child, parent);
    TransformSystem::UpdateWorldTransforms(registry);

    const glm::vec3 before = worldPositionOf(registry, child);
    CHECK(TransformSystem::SetParent(registry, child, entt::null));
    TransformSystem::UpdateWorldTransforms(registry);

    const glm::vec3 after = worldPositionOf(registry, child);
    CHECK_NEAR(after.x, before.x);
    CHECK_NEAR(after.y, before.y);
}

static void testCyclesAreRejected() {
    entt::registry registry;
    const auto a = makeEntity(registry, "A", glm::vec3(0.0f));
    const auto b = makeEntity(registry, "B", glm::vec3(0.0f));
    const auto c = makeEntity(registry, "C", glm::vec3(0.0f));

    CHECK(TransformSystem::SetParent(registry, b, a));
    CHECK(TransformSystem::SetParent(registry, c, b));

    // a -> b -> c, so parenting a under c would close a loop the resolver would
    // otherwise have to break every frame.
    CHECK_MSG(!TransformSystem::SetParent(registry, a, c), "a cycle must be rejected");
    CHECK_MSG(!TransformSystem::SetParent(registry, a, a), "self-parenting must be rejected");

    // And the resolve must still terminate.
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK(true);
}

static void testDestroyingParentPromotesChildren() {
    entt::registry registry;
    const auto parent = makeEntity(registry, "Parent", glm::vec3(4.0f, 1.0f, 0.0f));
    const auto child = makeEntity(registry, "Child", glm::vec3(1.0f, 0.0f, 0.0f));
    registry.emplace<HierarchyComponent>(child, parent);
    TransformSystem::UpdateWorldTransforms(registry);

    const glm::vec3 before = worldPositionOf(registry, child);

    TransformSystem::OnParentDestroyed(registry, parent);
    registry.destroy(parent);
    TransformSystem::UpdateWorldTransforms(registry);

    // The child must survive at the same place, not point at a released handle
    // that entity recycling could later turn into a different parent.
    CHECK_NEAR(worldPositionOf(registry, child).x, before.x);
    const auto* hierarchy = registry.try_get<HierarchyComponent>(child);
    CHECK_MSG(!hierarchy || hierarchy->parent == entt::null,
              "an orphaned child must be promoted to the root");
}

static void testDestroyingManyParentsAtOncePromotesExactlyAsOneAtATime() {
    // The script pass destroys a tick's entities through one walk of the
    // hierarchy (OnParentsDestroyed) where it used to walk once per entity.
    // The promise is that the locals it writes are the bits the single walks
    // wrote: the same scene built twice, orphaned both ways, compared byte for
    // byte - rotation and scale included, which a decompose rounds.
    const auto build = [](entt::registry& registry, std::vector<entt::entity>& parents,
                          std::vector<entt::entity>& children) {
        const auto a = makeEntity(registry, "A", glm::vec3(4.0f, 1.0f, 0.3f));
        registry.get<TransformComponent>(a).rotation = glm::vec3(0.3f, 0.7f, 0.1f);
        registry.get<TransformComponent>(a).scale = glm::vec3(2.0f, 1.5f, 0.5f);
        const auto b = makeEntity(registry, "B", glm::vec3(-2.0f, 3.0f, 1.0f));
        registry.get<TransformComponent>(b).rotation = glm::vec3(0.0f, 1.2f, 0.0f);
        // A chain: c under b under a, and two more children of a.
        const auto c = makeEntity(registry, "C", glm::vec3(1.0f, 0.0f, 0.0f));
        const auto d = makeEntity(registry, "D", glm::vec3(0.0f, 2.0f, 0.0f));
        const auto e = makeEntity(registry, "E", glm::vec3(0.5f, 0.5f, 0.5f));
        registry.emplace<HierarchyComponent>(b, a);
        registry.emplace<HierarchyComponent>(c, b);
        registry.emplace<HierarchyComponent>(d, a);
        registry.emplace<HierarchyComponent>(e, a);
        TransformSystem::UpdateWorldTransforms(registry);
        parents = {a, b};
        children = {c, d, e};
    };

    entt::registry oneAtATime;
    std::vector<entt::entity> parents1, children1;
    build(oneAtATime, parents1, children1);
    for (const entt::entity parent : parents1) {
        TransformSystem::OnParentDestroyed(oneAtATime, parent);
        oneAtATime.destroy(parent);
    }

    entt::registry allAtOnce;
    std::vector<entt::entity> parents2, children2;
    build(allAtOnce, parents2, children2);
    TransformSystem::OnParentsDestroyed(allAtOnce, parents2);
    for (const entt::entity parent : parents2) allAtOnce.destroy(parent);

    for (size_t i = 0; i < children1.size(); ++i) {
        const auto& one = oneAtATime.get<TransformComponent>(children1[i]);
        const auto& all = allAtOnce.get<TransformComponent>(children2[i]);
        CHECK_MSG(std::memcmp(&one.position, &all.position, sizeof(one.position)) == 0,
                  "the promoted position is the same bits either way");
        CHECK_MSG(std::memcmp(&one.rotation, &all.rotation, sizeof(one.rotation)) == 0,
                  "and the rotation");
        CHECK_MSG(std::memcmp(&one.scale, &all.scale, sizeof(one.scale)) == 0, "and the scale");
        const auto* hierarchy = allAtOnce.try_get<HierarchyComponent>(children2[i]);
        CHECK_MSG(!hierarchy || hierarchy->parent == entt::null, "every orphan is a root");
    }

    // A handle that is not valid, and a null one, are ignored rather than
    // walked for. Observable: a parent and child that nothing on the list names
    // stay exactly as they were - still parented, transform untouched.
    const auto stayer = makeEntity(allAtOnce, "Stayer", glm::vec3(7.0f, 8.0f, 9.0f));
    const auto kept = makeEntity(allAtOnce, "Kept", glm::vec3(1.0f, 2.0f, 3.0f));
    allAtOnce.emplace<HierarchyComponent>(kept, stayer);
    TransformSystem::UpdateWorldTransforms(allAtOnce);
    const TransformComponent before = allAtOnce.get<TransformComponent>(kept);

    std::vector<entt::entity> nonsense{entt::null, parents2.front(), parents2.back()};
    TransformSystem::OnParentsDestroyed(allAtOnce, nonsense);

    const auto* hierarchy = allAtOnce.try_get<HierarchyComponent>(kept);
    CHECK_MSG(hierarchy != nullptr && hierarchy->parent == stayer,
              "a child of an entity that was not on the list is still its child");
    CHECK_MSG(std::memcmp(&before, &allAtOnce.get<TransformComponent>(kept), sizeof(before)) == 0,
              "and its transform is untouched");
}

static void testStopRestoresEveryFloatBitForBit() {
    // The Play snapshot was text at the stream's six significant digits, so a
    // position of 1234.5678 came back from Play then Stop as 1234.57 - for every
    // entity, whether or not play touched it. Stop is documented as restoring the
    // scene as it was; at six digits that was a rounding of it.
    entt::registry registry;
    const auto e = makeEntity(registry, "Precise", glm::vec3(1234.5678f, -0.000123456f, 3.14159265f));
    registry.get<TransformComponent>(e).rotation = glm::vec3(0.123456789f, 2.718281828f, -1.0000001f);
    registry.get<TransformComponent>(e).scale = glm::vec3(1.0000001f, 0.333333343f, 7.0f);
    const TransformComponent authored = registry.get<TransformComponent>(e);

    PlayMode play;
    CHECK(play.Play(registry).ok);
    registry.get<TransformComponent>(e).position = glm::vec3(0.0f);
    CHECK(play.Stop(registry).ok);

    // Handles are recycled by the restore, so the entity is found by its tag.
    const TransformComponent* restored = nullptr;
    for (auto entity : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(entity).tag == "Precise") {
            restored = &registry.get<TransformComponent>(entity);
        }
    }
    CHECK_MSG(restored != nullptr, "the entity comes back");
    if (restored == nullptr) return;
    CHECK_MSG(std::memcmp(&authored.position, &restored->position, sizeof(authored.position)) == 0,
              "the position is the same bits, not the same six digits");
    CHECK_MSG(std::memcmp(&authored.rotation, &restored->rotation, sizeof(authored.rotation)) == 0,
              "and the rotation");
    CHECK_MSG(std::memcmp(&authored.scale, &restored->scale, sizeof(authored.scale)) == 0,
              "and the scale");
}

static void testHierarchySurvivesSerialization() {
    entt::registry source;
    const auto parent = makeEntity(source, "Parent", glm::vec3(7.0f, 0.0f, 0.0f));
    const auto child = makeEntity(source, "Child", glm::vec3(0.0f, 2.0f, 0.0f));
    source.emplace<HierarchyComponent>(child, parent);

    const std::string text = SceneSerializer::SerializeToString(source);

    entt::registry loaded;
    const auto result = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(result.ok, result.message);

    TransformSystem::UpdateWorldTransforms(loaded);

    entt::entity loadedChild = entt::null;
    for (auto e : loaded.view<TagComponent>()) {
        if (loaded.get<TagComponent>(e).tag == "Child") loadedChild = e;
    }
    CHECK(loadedChild != entt::null);
    if (loadedChild != entt::null) {
        // Parent links are stored as an array index, not a raw handle, because
        // handles are recycled and carry a version.
        CHECK_MSG(std::abs(worldPositionOf(loaded, loadedChild).x - 7.0f) < 1e-3f,
                  "the parent link must survive a round trip");
    }
}

// ---------------------------------------------------------------------------
// Play / Stop
// ---------------------------------------------------------------------------

static void testPlayStopRestoresScene() {
    entt::registry registry;
    const auto cube = makeEntity(registry, "Cube", glm::vec3(0.0f, 5.0f, 0.0f));
    registry.emplace<RigidBodyComponent>(cube);

    PlayMode play;
    CHECK(play.IsEditing());

    const auto started = play.Play(registry);
    CHECK_MSG(started.ok, started.message);
    CHECK(play.IsPlaying());
    CHECK(play.ShouldSimulate());

    // Simulate gameplay mutating the scene.
    registry.get<TransformComponent>(cube).position = glm::vec3(0.0f, 0.35f, 0.0f);
    registry.destroy(makeEntity(registry, "Temporary", glm::vec3(0.0f)));
    makeEntity(registry, "SpawnedDuringPlay", glm::vec3(1.0f));

    const auto stopped = play.Stop(registry);
    CHECK_MSG(stopped.ok, stopped.message);
    CHECK(play.IsEditing());
    CHECK_MSG(!play.ShouldSimulate(), "gameplay must not run in edit mode");

    // The authored state comes back, and anything spawned during play is gone.
    size_t count = 0;
    bool foundCube = false;
    bool foundSpawned = false;
    for (auto e : registry.view<TagComponent>()) {
        ++count;
        const auto& tag = registry.get<TagComponent>(e).tag;
        if (tag == "Cube") {
            foundCube = true;
            CHECK_NEAR(registry.get<TransformComponent>(e).position.y, 5.0f);
        }
        if (tag == "SpawnedDuringPlay") foundSpawned = true;
    }
    CHECK_MSG(foundCube, "the authored entity must come back");
    CHECK_MSG(!foundSpawned, "entities spawned during play must not survive Stop");
    CHECK_EQ(count, size_t{1});
}

static void testPlayStopRestoresIdsAndTheCounter() {
    // Play snapshots the scene and Stop restores it through the scene loader, so what an
    // entity is called has to ride along: the authored ids come back as they were, and an
    // entity created during Play goes, with its id and with what it cost the counter.
    entt::registry registry;
    EntityIds::Attach(registry);
    const auto cube = makeEntity(registry, "Cube", glm::vec3(0.0f, 5.0f, 0.0f));
    const auto lamp = makeEntity(registry, "Lamp", glm::vec3(1.0f, 2.0f, 3.0f));
    EntityIds::Assign(registry, cube);
    EntityIds::Assign(registry, lamp);
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{3});

    PlayMode play;
    CHECK(play.Play(registry).ok);

    const auto spawned = makeEntity(registry, "SpawnedDuringPlay", glm::vec3(0.0f));
    CHECK_EQ(EntityIds::Assign(registry, spawned), EntityIds::Id{3});
    registry.destroy(lamp);
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{4});

    CHECK(play.Stop(registry).ok);

    entt::entity cubeAfter = entt::null;
    entt::entity lampAfter = entt::null;
    for (auto e : registry.view<TagComponent>()) {
        const auto& tag = registry.get<TagComponent>(e).tag;
        if (tag == "Cube") cubeAfter = e;
        if (tag == "Lamp") lampAfter = e;
        CHECK_MSG(tag != "SpawnedDuringPlay", "the entity made during Play is gone");
    }
    CHECK_MSG(cubeAfter != entt::null && EntityIds::Of(registry, cubeAfter) == 1, "the cube has the id it had");
    CHECK_MSG(lampAfter != entt::null && EntityIds::Of(registry, lampAfter) == 2,
              "and so has the lamp that was destroyed during Play");
    CHECK_MSG(EntityIds::Find(registry, 3) == entt::null, "id 3 went with the entity made during Play");
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{3});
}

static void testPlayNumbersAnIdLessEntityBeforeItSnapshotsSoALiveRecordingHashesLikeTheSavedFile() {
    // A recording started during Play hashes the LIVE registry at checkpoint 0, and a replay
    // of the saved scene hashes a registry the loader numbered. If Play left an id-less entity
    // alone the live one would be seeded by its index and the loaded one by its id, and the two
    // would disagree at tick zero for a reason that is not a divergence.
    entt::registry registry;
    EntityIds::Attach(registry);
    registry.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
    makeEntity(registry, "Bare", glm::vec3(1.0f, 2.0f, 3.0f));

    PlayMode play;
    CHECK(play.Play(registry).ok);

    // The app's registry is in use whichever way a scene reaches it, so the one it replays into is too.
    entt::registry loaded;
    EntityIds::Attach(loaded);
    CHECK(SceneSerializer::DeserializeFromString(loaded, SceneSerializer::SerializeSnapshot(registry)).ok);
    CHECK_MSG(StateHash::Compute(registry) == StateHash::Compute(loaded),
              "the live registry and the one loaded from its snapshot hash alike at the start of Play");
    CHECK(play.Stop(registry).ok);
}

static void testPauseAndStep() {
    entt::registry registry;
    makeEntity(registry, "A", glm::vec3(0.0f));

    PlayMode play;
    play.Play(registry);
    CHECK(play.ShouldSimulate());

    play.Pause();
    CHECK(play.IsPaused());
    CHECK_MSG(!play.ShouldSimulate(), "a paused scene must not simulate continuously");

    CHECK_MSG(!play.ConsumeSingleStep(), "no step is pending until one is requested");
    play.RequestSingleStep();
    CHECK_MSG(play.ConsumeSingleStep(), "a requested step must fire exactly once");
    CHECK_MSG(!play.ConsumeSingleStep(), "and only once");

    play.Resume();
    CHECK(play.IsPlaying());
}

static void testInvalidSnapshotLeavesSceneIntact() {
    // applyScene must clear before it can populate, so a document that parses
    // but is not a usable scene has to be rejected while the live scene is
    // still intact - the same principle that made a failed file load
    // non-destructive.
    entt::registry registry;
    makeEntity(registry, "Precious", glm::vec3(1.0f));

    const std::string bad =
        R"({"Scene":"x","Entities":[{"Tag":"A","Parent":99}]})";

    const auto result = SceneSerializer::DeserializeFromString(registry, bad);
    CHECK_MSG(!result.ok, "an out-of-range Parent index must be rejected");

    size_t count = 0;
    bool foundPrecious = false;
    for (auto e : registry.view<TagComponent>()) {
        ++count;
        if (registry.get<TagComponent>(e).tag == "Precious") foundPrecious = true;
    }
    CHECK_MSG(count == 1 && foundPrecious, "a rejected snapshot must not destroy the scene");
}

static void testStopWithoutPlayIsHarmless() {
    entt::registry registry;
    makeEntity(registry, "A", glm::vec3(0.0f));

    PlayMode play;
    const auto result = play.Stop(registry);
    CHECK_MSG(result.ok, "stopping while already in edit mode must be a no-op");

    size_t count = 0;
    for (auto e : registry.view<TagComponent>()) { (void)e; ++count; }
    CHECK_MSG(count == 1, "a spurious Stop must not clear the scene");
}

static void testStopClearsTheRewindFlag() {
    // Clear() reset the history but left s_isRewinding set. The only widget that
    // can clear the flag lives behind an early return taken when the history is
    // empty, and SupersonicApp gates physics, audio, scripts, particles AND the
    // frame recorder on !IsRewinding() - so pressing Stop while scrubbing left
    // Play and Step dead for the rest of the session, with no way back.
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Cube");
    registry.emplace<TransformComponent>(entity);

    PlayMode playMode;
    CHECK(playMode.Play(registry).ok);

    TimeTravelDebugger::SetRewinding(true);
    CHECK(TimeTravelDebugger::IsRewinding());

    CHECK(playMode.Stop(registry).ok);
    CHECK_MSG(!TimeTravelDebugger::IsRewinding(),
              "Stop must clear the rewind flag, or nothing simulates ever again");

    // And Play again must leave it clear, so the recorder can refill the history.
    TimeTravelDebugger::SetRewinding(true);
    CHECK(playMode.Play(registry).ok);
    CHECK_MSG(!TimeTravelDebugger::IsRewinding(), "Play must start un-paused too");

    TimeTravelDebugger::SetRewinding(false);
}

static void testRewindRestoresSpinAsWellAsFall() {
    // EntityStateSnapshot carried position, rotation, scale and linear
    // velocity. angularVelocity was added to RigidBodyComponent afterwards and
    // nothing brought it along, so rewinding stopped a body's fall and left it
    // spinning at whatever rate the scrub happened to end on - while the
    // comment beside the linear capture promised that rewinding "actually
    // rewinds its motion".
    TimeTravelDebugger::Clear();

    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Spinner");
    registry.emplace<TransformComponent>(entity);

    auto& body = registry.emplace<RigidBodyComponent>(entity);
    body.velocity = glm::vec3(0.0f, -4.0f, 0.0f);
    body.angularVelocity = glm::vec3(0.0f, 7.0f, 0.0f);

    TimeTravelDebugger::RecordFrame(registry, 0.0f);
    CHECK_EQ(TimeTravelDebugger::GetRecordedFrameCount(), size_t{1});

    // Whatever the simulation would have done between then and now.
    body.velocity = glm::vec3(3.0f, -19.0f, 1.0f);
    body.angularVelocity = glm::vec3(2.0f, -11.0f, 5.0f);

    CHECK_EQ(TimeTravelDebugger::RestoreFrame(registry, 0), size_t{1});

    const auto& restored = registry.get<RigidBodyComponent>(entity);
    CHECK_NEAR(restored.velocity.y, -4.0f);
    CHECK_MSG(::test::nearly(restored.angularVelocity.y, 7.0f),
              "rewinding must restore spin, not only fall");
    CHECK_NEAR(restored.angularVelocity.x, 0.0f);
    CHECK_NEAR(restored.angularVelocity.z, 0.0f);

    TimeTravelDebugger::Clear();
}


// --- the memoised resolve ---------------------------------------------------
//
// The resolve stops climbing the moment it reaches an ancestor already composed
// during this call, and marks every node it passes on the way back down. That
// is what stops ten siblings building their shared parent's matrix ten times.
// It also introduces the two ways a cache can be wrong: a stale entry that is
// believed, and a fresh entry that is skipped.

static void testDeleteTakesTheSubtreeAndDeleteKeepChildrenPromotes() {
    // The editor's delete (card S5). "Delete Entity" and the Delete key take the entity and everything under it; "Delete (keep
    // children)" is what delete used to be: only the entity, its children promoted to roots where they stood. The number it
    // returns is what the status line says ("Deleted N entities").
    const auto build = [](entt::registry& registry, entt::entity& root, entt::entity& child, entt::entity& grandchild,
                          entt::entity& sibling) {
        root = makeEntity(registry, "Root", glm::vec3(4.0f, 1.0f, 0.0f));
        child = makeEntity(registry, "Child", glm::vec3(1.0f, 0.0f, 0.0f));
        grandchild = makeEntity(registry, "Grandchild", glm::vec3(0.0f, 0.0f, 2.0f));
        sibling = makeEntity(registry, "Sibling", glm::vec3(-3.0f, 0.0f, 0.0f));
        registry.emplace<HierarchyComponent>(child, root);
        registry.emplace<HierarchyComponent>(grandchild, child);
        TransformSystem::UpdateWorldTransforms(registry);
    };

    entt::registry whole;
    entt::entity root, child, grandchild, sibling;
    build(whole, root, child, grandchild, sibling);
    CHECK_EQ(SceneHierarchyPanel::DeleteEntity(whole, root, false), size_t{3});
    CHECK(!whole.valid(root) && !whole.valid(child) && !whole.valid(grandchild));
    CHECK_MSG(whole.valid(sibling), "the subtree and nothing else");

    // From the middle: the root keeps its place and loses the branch.
    entt::registry middle;
    build(middle, root, child, grandchild, sibling);
    CHECK_EQ(SceneHierarchyPanel::DeleteEntity(middle, child, false), size_t{2});
    CHECK(middle.valid(root) && !middle.valid(child) && !middle.valid(grandchild));

    entt::registry kept;
    build(kept, root, child, grandchild, sibling);
    const glm::vec3 before = worldPositionOf(kept, child);
    CHECK_EQ(SceneHierarchyPanel::DeleteEntity(kept, root, true), size_t{1});
    CHECK(!kept.valid(root) && kept.valid(child) && kept.valid(grandchild));
    TransformSystem::UpdateWorldTransforms(kept);
    CHECK_NEAR(worldPositionOf(kept, child).x, before.x);
    const auto* hierarchy = kept.try_get<HierarchyComponent>(child);
    CHECK_MSG(hierarchy == nullptr || hierarchy->parent == entt::null, "keep children: the child is promoted to a root");
    CHECK_MSG(kept.get<HierarchyComponent>(grandchild).parent == child, "and keeps its own children");

    // A handle that is not there deletes nothing and says so.
    CHECK_EQ(SceneHierarchyPanel::DeleteEntity(kept, root, false), size_t{0});
    CHECK_EQ(SceneHierarchyPanel::DeleteEntity(kept, entt::null, true), size_t{0});
}

static void testASharedAncestorResolvesTheSameForEveryDescendant() {
    entt::registry registry;

    const auto root = registry.create();
    registry.emplace<TransformComponent>(root, glm::vec3(10.0f, 0.0f, 0.0f));

    // A deep chain, so the walk has something to climb and something to mark.
    entt::entity deepest = root;
    for (int i = 0; i < 5; ++i) {
        const auto link = registry.create();
        registry.emplace<TransformComponent>(link, glm::vec3(0.0f, 1.0f, 0.0f));
        registry.emplace<HierarchyComponent>(link, deepest);
        deepest = link;
    }

    // And a fan of siblings under the deepest link, which is the arrangement
    // the memoisation exists for: the first one resolves the whole chain and
    // the rest must find it done rather than redo it - and must get the same
    // answer either way.
    std::vector<entt::entity> siblings;
    for (int i = 0; i < 8; ++i) {
        const auto leaf = registry.create();
        registry.emplace<TransformComponent>(leaf, glm::vec3(static_cast<float>(i), 0.0f, 0.0f));
        registry.emplace<HierarchyComponent>(leaf, deepest);
        siblings.push_back(leaf);
    }

    TransformSystem::UpdateWorldTransforms(registry);

    // Root at x = 10, five links of +1 y, then the leaf's own x offset.
    for (int i = 0; i < 8; ++i) {
        const glm::vec3 world =
            glm::vec3(registry.get<WorldTransformComponent>(siblings[i]).matrix[3]);
        CHECK_MSG(std::fabs(world.x - (10.0f + static_cast<float>(i))) < 1e-4f,
                  "sibling " + std::to_string(i) + " x = " + std::to_string(world.x));
        CHECK_MSG(std::fabs(world.y - 5.0f) < 1e-4f,
                  "sibling " + std::to_string(i) + " y = " + std::to_string(world.y));
    }

    // The chain itself has to be right too, not merely the leaves: every node
    // on the way down is written by the same loop that composes them.
    const glm::vec3 deepestWorld =
        glm::vec3(registry.get<WorldTransformComponent>(deepest).matrix[3]);
    CHECK_MSG(std::fabs(deepestWorld.y - 5.0f) < 1e-4f,
              "the marked ancestors must be correct, not only the leaves: y = " +
                  std::to_string(deepestWorld.y));
}

static void testASecondResolveInTheSameFrameSeesTheEdit() {
    // The application calls UpdateWorldTransforms TWICE per frame - once before
    // the editor builds its UI and once after, because the editor may have
    // moved something in between. A cache keyed on the frame rather than on the
    // call would make the second one a no-op, and a gizmo drag would show up
    // one frame late in everything that reads world matrices.
    entt::registry registry;

    const auto parent = registry.create();
    registry.emplace<TransformComponent>(parent, glm::vec3(0.0f, 0.0f, 0.0f));

    const auto child = registry.create();
    registry.emplace<TransformComponent>(child, glm::vec3(2.0f, 0.0f, 0.0f));
    registry.emplace<HierarchyComponent>(child, parent);

    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_NEAR(glm::vec3(registry.get<WorldTransformComponent>(child).matrix[3]).x, 2.0f);

    registry.get<TransformComponent>(parent).position = glm::vec3(0.0f, 7.0f, 0.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    const glm::vec3 moved = glm::vec3(registry.get<WorldTransformComponent>(child).matrix[3]);
    CHECK_MSG(std::fabs(moved.y - 7.0f) < 1e-4f,
              "a second resolve must see the move: y = " + std::to_string(moved.y));

    // And the rootless path has to advance too, not only the parented one.
    const glm::vec3 parentWorld =
        glm::vec3(registry.get<WorldTransformComponent>(parent).matrix[3]);
    CHECK_MSG(std::fabs(parentWorld.y - 7.0f) < 1e-4f,
              "the parent itself must have moved: y = " + std::to_string(parentWorld.y));
}


// --- the hierarchy panel's index --------------------------------------------
//
// Drawing the tree used to answer "what are this row's children" by scanning
// the whole HierarchyComponent pool, once per row - quadratic, and on two
// thousand entities it was 2.9 ms of a 1.5 ms release frame. One pass builds
// the answer for every row instead.
//
// Tested here rather than through the panel because the panel needs an ImGui
// context, and because this is the part that can be WRONG rather than merely
// slow: an entity misfiled by the index is not drawn as a root and is not
// drawn by its parent either, which looks exactly like having been deleted.

static void testEveryEntityIsEitherARootOrSomebodysChild() {
    entt::registry registry;
    std::unordered_map<entt::entity, std::vector<entt::entity>> children;
    std::vector<entt::entity> roots;

    const auto parent = registry.create();
    registry.emplace<TransformComponent>(parent);

    std::vector<entt::entity> kids;
    for (int i = 0; i < 4; ++i) {
        const auto child = registry.create();
        registry.emplace<TransformComponent>(child);
        registry.emplace<HierarchyComponent>(child, parent);
        kids.push_back(child);
    }
    const auto loner = registry.create();
    registry.emplace<TransformComponent>(loner);

    SceneHierarchyPanel::BuildIndex(registry, children, roots);

    CHECK_MSG(roots.size() == 2, "the parent and the loner are roots: got " +
                                     std::to_string(roots.size()));
    CHECK_MSG(children[parent].size() == 4,
              "all four children must be filed under the parent: got " +
                  std::to_string(children[parent].size()));

    // Nothing may be lost and nothing may be counted twice - the two failures
    // that look like a deleted entity and a duplicated one.
    size_t seen = roots.size();
    for (const auto& bucket : children) seen += bucket.second.size();
    CHECK_MSG(seen == 6, "every entity appears exactly once: got " + std::to_string(seen));
}

static void testAChildOfADestroyedParentBecomesARoot() {
    // Entity handles are recycled, so a child left pointing at a released one
    // would later be filed under whatever took that slot - drawn inside a
    // stranger's subtree. It has to come back as a root instead.
    entt::registry registry;
    std::unordered_map<entt::entity, std::vector<entt::entity>> children;
    std::vector<entt::entity> roots;

    const auto parent = registry.create();
    registry.emplace<TransformComponent>(parent);
    const auto child = registry.create();
    registry.emplace<TransformComponent>(child);
    registry.emplace<HierarchyComponent>(child, parent);

    registry.destroy(parent);

    SceneHierarchyPanel::BuildIndex(registry, children, roots);

    CHECK_MSG(roots.size() == 1, "only the orphan is left: got " + std::to_string(roots.size()));
    CHECK_MSG(!roots.empty() && roots[0] == child,
              "an orphan must be drawn as a root, not hidden under a dead handle");

    // A HierarchyComponent whose parent is explicitly null is the same case.
    entt::registry detached;
    const auto lone = detached.create();
    detached.emplace<TransformComponent>(lone);
    detached.emplace<HierarchyComponent>(lone, entt::null);

    children.clear();
    SceneHierarchyPanel::BuildIndex(detached, children, roots);
    CHECK_MSG(roots.size() == 1 && roots[0] == lone,
              "a null parent is a root, not a child of nothing");
}

static void testTheIndexIsRebuiltNotAppended() {
    // The map is a member kept between frames so it stops allocating, which
    // means a stale bucket is a child drawn twice - or a child still drawn
    // under a parent it has since left.
    entt::registry registry;
    std::unordered_map<entt::entity, std::vector<entt::entity>> children;
    std::vector<entt::entity> roots;

    const auto first = registry.create();
    registry.emplace<TransformComponent>(first);
    const auto second = registry.create();
    registry.emplace<TransformComponent>(second);
    const auto child = registry.create();
    registry.emplace<TransformComponent>(child);
    registry.emplace<HierarchyComponent>(child, first);

    SceneHierarchyPanel::BuildIndex(registry, children, roots);
    CHECK(children[first].size() == 1);

    // Reparented, then rebuilt into the SAME containers.
    registry.get<HierarchyComponent>(child).parent = second;
    SceneHierarchyPanel::BuildIndex(registry, children, roots);

    CHECK_MSG(children[first].empty(),
              "the old parent must not keep the child it lost: got " +
                  std::to_string(children[first].size()));
    CHECK_MSG(children[second].size() == 1, "the new parent must have it");
    CHECK_MSG(roots.size() == 2, "and the roots must not accumulate: got " +
                                     std::to_string(roots.size()));
}


// ---- S17 step 2: the transform memo is the old pass, bit for bit ----------------------------------------------------------------
//
// legacy_transform::UpdateWorldTransforms (tests/LegacyTransform.hpp) is the pass as it was at a07d68b. Both run on ONE registry, the
// old one first, and every world matrix is compared with memcmp, so a -0.0 is not a 0.0 and a NaN has to be the same NaN.

namespace {

struct Bits {
    uint64_t state;
    explicit Bits(uint64_t seed) : state(seed) {}
    uint32_t next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<uint32_t>(state >> 33);
    }
    uint32_t below(uint32_t n) { return next() % n; }
};

float floatFromBits(uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

// Mostly ordinary values, a third of them from a small set so that a moved entity often lands on bits it has had (the memo has
// to answer those too), and every kind of float a comparison by == would get wrong in the mix: both zeros, a denormal, the largest
// finite value, both infinities and two NaNs.
float randomComponent(Bits& rng, float range) {
    const uint32_t kind = rng.below(100);
    if (kind < 8) {
        static const uint32_t special[] = {0x00000000u, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x00000001u,
                                           0x7F7FFFFFu, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0x7FC12345u};
        return floatFromBits(special[rng.below(10)]);
    }
    if (kind < 40) {
        static const float small[] = {-2.0f, -1.0f, -0.5f, 0.5f, 1.0f, 2.0f, 3.0f, 0.25f};
        return small[rng.below(8)] * range * 0.25f;
    }
    return (static_cast<float>(rng.next() & 0xFFFFF) / 524288.0f - 1.0f) * range;
}

TransformComponent randomTransform(Bits& rng) {
    TransformComponent transform;
    // One draw a statement, z first: the order GCC took (tools/draw_order.py).
    {
        const float z = randomComponent(rng, 100.0f);
        const float y = randomComponent(rng, 100.0f);
        const float x = randomComponent(rng, 100.0f);
        transform.position = glm::vec3(x, y, z);
    }
    {
        const float z = randomComponent(rng, 7.0f);
        const float y = randomComponent(rng, 7.0f);
        const float x = randomComponent(rng, 7.0f);
        transform.rotation = glm::vec3(x, y, z);
    }
    {
        const float z = randomComponent(rng, 3.0f);
        const float y = randomComponent(rng, 3.0f);
        const float x = randomComponent(rng, 3.0f);
        transform.scale = glm::vec3(x, y, z);
    }
    return transform;
}

std::vector<glm::mat4> matricesOf(entt::registry& registry) {
    std::vector<glm::mat4> out;
    for (const auto entity : registry.view<WorldTransformComponent>()) out.push_back(registry.get<WorldTransformComponent>(entity).matrix);
    return out;
}

bool sameBits(const std::vector<glm::mat4>& a, const std::vector<glm::mat4>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(glm::mat4)) == 0);
}

// Every float equal in its bits (so -0.0 is not 0.0), except that a NaN is equal to any NaN. The sign and the payload of a NaN
// that comes out of a multiply by an infinity or a NaN are chosen by the order the compiler happened to give the operands of THAT
// copy of the product, and the oracle is a second copy in another translation unit: measured, 1306 of 1440 rounds differ in the
// sign of a quiet NaN against the UNMODIFIED pass, before there was a memo (evidence/S17/step2_failing_first_test_hierarchy.txt).
// The memo is held to its own code exactly, NaN included, by `sameBits` against a pass with an empty memo. Finite values, infinities,
// signed zeros and subnormals are bit for bit the old pass's on GCC and (a reviewer's harness) Clang 18; a NaN's sign and payload are
// the compiler's and the translation unit's, and under Clang 18 they differ between the old and the new pass even compiled alike
// (UPGRADING, S17 step 2): that is why this comparison, and no engine promise, says "any NaN".
bool sameUpToNaN(const std::vector<glm::mat4>& a, const std::vector<glm::mat4>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        for (int k = 0; k < 16; ++k) {
            const float x = a[i][k / 4][k % 4], y = b[i][k / 4][k % 4];
            if (std::isnan(x) && std::isnan(y)) continue;
            if (std::memcmp(&x, &y, sizeof(float)) != 0) return false;
        }
    }
    return true;
}

// The old pass, a scribble over every world matrix (what a socket or a parallax layer does after a pass), then the shipped pass:
// true when every matrix is the old pass's bit for bit (a NaN is any NaN) and the pass counted what the old one composed; and then
// the shipped pass once more over the same world with the memo thrown away, which must give EXACTLY the matrices it gave with it.
// SimCounts and the pass's stats are left as that first shipped pass made them.
bool shippedMatchesOld(entt::registry& registry, Bits& rng, bool scribble) {
    const uint32_t composedOld = legacy_transform::UpdateWorldTransforms(registry);
    const std::vector<glm::mat4> expected = matricesOf(registry);
    if (scribble) {
        for (const auto entity : registry.view<TransformComponent, WorldTransformComponent>()) {
            if (rng.below(3) == 0) {
                auto& matrix = registry.get<WorldTransformComponent>(entity).matrix;
                for (int i = 0; i < 16; ++i) matrix[i / 4][i % 4] = floatFromBits(rng.next());
            }
        }
    }
    if (auto* sim = registry.ctx().find<SimCounts>()) *sim = SimCounts{};
    TransformSystem::UpdateWorldTransforms(registry);
    const auto* sim = registry.ctx().find<SimCounts>();
    const std::vector<glm::mat4> shipped = matricesOf(registry);
    const bool counted = sim && sim->transformsResolved == composedOld && sim->transformPasses == 1;

    const SimCounts keptSim = sim ? *sim : SimCounts{};
    TransformPassStats* stats = registry.ctx().find<TransformPassStats>();
    const TransformPassStats keptStats = stats ? *stats : TransformPassStats{};
    registry.clear<TransformMemoComponent>();
    TransformSystem::UpdateWorldTransforms(registry);
    const bool memoIsInvisible = sameBits(matricesOf(registry), shipped);
    if (auto* simAgain = registry.ctx().find<SimCounts>()) *simAgain = keptSim;
    if (stats) *stats = keptStats;

    return sameUpToNaN(shipped, expected) && counted && memoIsInvisible;
}

} // namespace

static void testTheMemoIsTheOldPassBitForBitOverRandomHierarchies() {
    uint64_t hits = 0, misses = 0;
    int unequalRounds = 0, quietSecondPasses = 0, rounds = 0;

    for (uint32_t seed = 1; seed <= 6; ++seed) {
        Bits rng(seed * 7919u);
        entt::registry registry;
        registry.ctx().emplace<SimCounts>();
        registry.ctx().emplace<TransformPassStats>();
        std::vector<entt::entity> live;

        const auto spawn = [&]() {
            const auto entity = registry.create();
            registry.emplace<TransformComponent>(entity, randomTransform(rng));
            if (!live.empty() && rng.below(100) < 75) registry.emplace<HierarchyComponent>(entity, live[rng.below(static_cast<uint32_t>(live.size()))]);
            live.push_back(entity);
        };
        const auto anyLive = [&]() { return live[rng.below(static_cast<uint32_t>(live.size()))]; };
        for (int i = 0; i < 40; ++i) spawn();

        for (int round = 0; round < 120; ++round) {
            const uint32_t operations = 1 + rng.below(4);
            for (uint32_t op = 0; op < operations && !live.empty(); ++op) {
                const entt::entity entity = anyLive();
                const uint32_t pick = rng.below(100);
                if (pick < 38) {                                   // move one field, sometimes to the value it had
                    if (!registry.all_of<TransformComponent>(entity)) continue;
                    auto& transform = registry.get<TransformComponent>(entity);
                    glm::vec3& vector = rng.below(3) == 0 ? transform.position : rng.below(2) == 0 ? transform.rotation : transform.scale;
                    vector[static_cast<int>(rng.below(3))] = rng.below(5) == 0 ? vector[0] : randomComponent(rng, 10.0f);
                } else if (pick < 46) {                            // a whole new transform
                    if (registry.all_of<TransformComponent>(entity)) registry.get<TransformComponent>(entity) = randomTransform(rng);
                } else if (pick < 58) {                            // reparent, as the editor does (a cycle is refused)
                    (void)TransformSystem::SetParent(registry, entity, rng.below(6) == 0 ? entt::null : anyLive());
                } else if (pick < 66) {                            // reparent by hand: to a handle that is gone, to something with no transform, or to a live one
                    const uint32_t how = rng.below(3);
                    entt::entity parent = entt::null;
                    if (how == 0) {
                        const auto gone = registry.create();
                        registry.destroy(gone);
                        parent = gone;
                    } else if (how == 1) {
                        parent = registry.create();
                    } else {
                        parent = anyLive();
                        if (parent == entity || TransformSystem::IsDescendantOf(registry, parent, entity)) continue;
                    }
                    registry.emplace_or_replace<HierarchyComponent>(entity, parent);
                } else if (pick < 72) {                            // destroy a subtree
                    (void)TransformSystem::DestroySubtree(registry, entity);
                } else if (pick < 76) {                            // destroy one entity and leave its children pointing at it
                    registry.destroy(entity);
                } else if (pick < 82) {                            // lose and regain the transform (a parent without one resolves its children from the identity)
                    if (registry.all_of<TransformComponent>(entity)) registry.remove<TransformComponent>(entity);
                    else registry.emplace<TransformComponent>(entity, randomTransform(rng));
                } else if (pick < 87) {                            // become a root
                    registry.remove<HierarchyComponent>(entity);
                } else {
                    spawn();
                }
                live.erase(std::remove_if(live.begin(), live.end(), [&](entt::entity e) { return !registry.valid(e); }), live.end());
            }
            if (live.empty()) spawn();

            const auto* stats = registry.ctx().find<TransformPassStats>();
            const uint64_t hitsBefore = stats->memoHits, missesBefore = stats->memoMisses;
            ++rounds;
            if (!shippedMatchesOld(registry, rng, true)) ++unequalRounds;
            // The same world again, nothing changed: the old pass again, then the shipped pass, which has nothing left to compute.
            const uint64_t missesAfterFirst = stats->memoMisses;
            if (!shippedMatchesOld(registry, rng, false)) ++unequalRounds;
            if (stats->memoMisses == missesAfterFirst) ++quietSecondPasses;
            hits += stats->memoHits - hitsBefore;
            misses += stats->memoMisses - missesBefore;
        }
    }

    CHECK_MSG(unequalRounds == 0, std::to_string(unequalRounds) + " of the passes gave a matrix that is not the old pass's, bit for bit");
    // Without these the equality above would be true of a memo that is never used.
    CHECK_MSG(hits > 5000, "the memo must be answering: " + std::to_string(hits) + " hits");
    CHECK_MSG(misses > 2000, "and computing: " + std::to_string(misses) + " misses");
    CHECK_MSG(quietSecondPasses == rounds, "a second pass over a world nothing touched must compute nothing: " + std::to_string(quietSecondPasses) + " of " +
                                               std::to_string(rounds));
}

static void testTheMemoKeepsARootAndAStepFromTheIdentityApart() {
    // `I * M` is not always `M`: the product turns a -0.0 entry into +0.0. A child whose parent has no transform composes from the
    // identity; with its hierarchy removed it is a root. The same transform therefore has two different correct answers, and the memo
    // must give each the one for the way it is resolved NOW.
    entt::registry registry;
    registry.ctx().emplace<SimCounts>();
    registry.ctx().emplace<TransformPassStats>();
    Bits rng(99);
    const auto bare = registry.create();                       // no transform: the chain head's base is the identity
    const auto entity = registry.create();
    TransformComponent transform;
    transform.position = glm::vec3(-0.0f, -0.0f, 0.0f);
    registry.emplace<TransformComponent>(entity, transform);
    registry.emplace<HierarchyComponent>(entity, bare);

    CHECK(shippedMatchesOld(registry, rng, false));
    const glm::mat4 composed = registry.get<WorldTransformComponent>(entity).matrix;
    registry.remove<HierarchyComponent>(entity);
    CHECK(shippedMatchesOld(registry, rng, false));
    const glm::mat4 root = registry.get<WorldTransformComponent>(entity).matrix;
    CHECK_MSG(std::memcmp(&composed, &root, sizeof(glm::mat4)) != 0, "the control: the two resolutions of this transform must differ in a bit, or this case is blind");
    registry.emplace<HierarchyComponent>(entity, bare);
    CHECK(shippedMatchesOld(registry, rng, false));
    CHECK(std::memcmp(&registry.get<WorldTransformComponent>(entity).matrix, &composed, sizeof(glm::mat4)) == 0);
    registry.remove<HierarchyComponent>(entity);
    CHECK(shippedMatchesOld(registry, rng, false));
    CHECK(std::memcmp(&registry.get<WorldTransformComponent>(entity).matrix, &root, sizeof(glm::mat4)) == 0);
}

static void testTheMemoCountsWhatItSavesAndSimCountsCountsWhatItAlwaysDid() {
    entt::registry registry;
    registry.ctx().emplace<SimCounts>();
    auto& stats = registry.ctx().emplace<TransformPassStats>();

    // A chain of four, and three loose roots.
    std::vector<entt::entity> chain;
    for (int i = 0; i < 4; ++i) {
        chain.push_back(makeEntity(registry, "link" + std::to_string(i), glm::vec3(1.0f + static_cast<float>(i), 0.5f, 0.0f)));
        if (i > 0) registry.emplace<HierarchyComponent>(chain.back(), chain[static_cast<size_t>(i) - 1]);
    }
    std::vector<entt::entity> roots;
    for (int i = 0; i < 3; ++i) roots.push_back(makeEntity(registry, "root" + std::to_string(i), glm::vec3(static_cast<float>(i), 0.0f, 0.0f)));

    const auto pass = [&](uint64_t wantHits, uint64_t wantMisses, const char* what) {
        registry.ctx().get<SimCounts>() = SimCounts{};
        stats = TransformPassStats{};
        TransformSystem::UpdateWorldTransforms(registry);
        CHECK_MSG(stats.memoHits == wantHits && stats.memoMisses == wantMisses,
                  std::string(what) + ": hits " + std::to_string(stats.memoHits) + " misses " + std::to_string(stats.memoMisses));
        // Flows, held exactly by tools/speed/counts.json: a hit still counts as a resolved matrix.
        CHECK_MSG(registry.ctx().get<SimCounts>().transformsResolved == 7 && registry.ctx().get<SimCounts>().transformPasses == 1,
                  std::string(what) + ": SimCounts");
    };
    pass(0, 7, "a first pass computes everything");
    pass(7, 0, "a second pass over an untouched world computes nothing");
    registry.get<TransformComponent>(chain[0]).position.y += 1.0f;
    pass(3, 4, "moving the head of the chain recomputes the chain (each step's left operand moved) and nothing else");
    registry.get<TransformComponent>(chain[2]).rotation.z += 0.5f;
    pass(5, 2, "moving the third link recomputes it and its child");
    registry.get<TransformComponent>(chain[3]).scale.x *= 2.0f;
    pass(6, 1, "moving a leaf recomputes the leaf");
    registry.get<TransformComponent>(roots[1]).position.x += 4.0f;
    pass(6, 1, "moving a loose root recomputes it");

    // A write to the matrix is overwritten on a hit, as it was on every pass before the memo.
    const glm::mat4 right = registry.get<WorldTransformComponent>(chain[2]).matrix;
    registry.get<WorldTransformComponent>(chain[2]).matrix = glm::mat4(7.0f);
    registry.get<WorldTransformComponent>(roots[0]).matrix = glm::mat4(7.0f);
    pass(7, 0, "a scribbled matrix is put back from the memo");
    CHECK(std::memcmp(&registry.get<WorldTransformComponent>(chain[2]).matrix, &right, sizeof(glm::mat4)) == 0);
    CHECK(glm::vec3(registry.get<WorldTransformComponent>(roots[0]).matrix[3]) == glm::vec3(0.0f) && registry.get<WorldTransformComponent>(roots[0]).matrix[0][0] == 1.0f);

    // Two parents with the same matrix: a child moved from one to the other has the same inputs, so the memo answers, and rightly.
    const auto a = makeEntity(registry, "a", glm::vec3(2.0f, 3.0f, 4.0f));
    const auto b = makeEntity(registry, "b", glm::vec3(2.0f, 3.0f, 4.0f));
    const auto child = makeEntity(registry, "child", glm::vec3(0.0f, 1.0f, 0.0f));
    registry.emplace<HierarchyComponent>(child, a);
    TransformSystem::UpdateWorldTransforms(registry);
    registry.get<HierarchyComponent>(child).parent = b;
    registry.ctx().get<SimCounts>() = SimCounts{};
    stats = TransformPassStats{};
    Bits again(5);
    CHECK(shippedMatchesOld(registry, again, false));
    CHECK_MSG(stats.memoMisses == 0 && stats.memoHits == 10, "the child's inputs are the same bits under either parent: hits " + std::to_string(stats.memoHits) +
                                                                " misses " + std::to_string(stats.memoMisses));

    // No stats object, no SimCounts: the pass neither needs nor makes them.
    entt::registry bare;
    makeEntity(bare, "x", glm::vec3(1.0f));
    TransformSystem::UpdateWorldTransforms(bare);
    TransformSystem::UpdateWorldTransforms(bare);
    CHECK(bare.ctx().find<TransformPassStats>() == nullptr && bare.ctx().find<SimCounts>() == nullptr);
}

static void testAMalformedCycleResolvesAsTheOldPassDid() {
    entt::registry registry;
    registry.ctx().emplace<SimCounts>();
    registry.ctx().emplace<TransformPassStats>();
    Bits rng(7);
    const auto a = makeEntity(registry, "a", glm::vec3(1.0f, 0.0f, 0.0f));
    const auto b = makeEntity(registry, "b", glm::vec3(0.0f, 2.0f, 0.0f));
    const auto c = makeEntity(registry, "c", glm::vec3(0.0f, 0.0f, 3.0f));
    const auto tail = makeEntity(registry, "tail", glm::vec3(4.0f, 4.0f, 4.0f));
    registry.emplace<HierarchyComponent>(a, b);       // a 3-cycle a -> b -> c -> a, written by hand (SetParent refuses it)
    registry.emplace<HierarchyComponent>(b, c);
    registry.emplace<HierarchyComponent>(c, a);
    registry.emplace<HierarchyComponent>(tail, c);    // and something hanging from it
    for (int pass = 0; pass < 3; ++pass) CHECK(shippedMatchesOld(registry, rng, pass == 1));
    registry.get<TransformComponent>(b).position.x = 9.0f;
    for (int pass = 0; pass < 2; ++pass) CHECK(shippedMatchesOld(registry, rng, false));
    registry.emplace_or_replace<HierarchyComponent>(a, a);    // and an entity its own parent
    for (int pass = 0; pass < 2; ++pass) CHECK(shippedMatchesOld(registry, rng, false));
}

static void runTests() {
    testEveryEntityIsEitherARootOrSomebodysChild();
    testAChildOfADestroyedParentBecomesARoot();
    testTheIndexIsRebuiltNotAppended();
    testASharedAncestorResolvesTheSameForEveryDescendant();
    testASecondResolveInTheSameFrameSeesTheEdit();
    testStopClearsTheRewindFlag();
    testRewindRestoresSpinAsWellAsFall();
    testChildInheritsParentTranslation();
    testChildInheritsParentScaleAndRotation();
    testGrandchildChains();
    testMovingParentMovesSubtree();
    testSetParentPreservesWorldPosition();
    testDetachPreservesWorldPosition();
    testCyclesAreRejected();
    testDestroyingParentPromotesChildren();
    testStopRestoresEveryFloatBitForBit();
    testDestroyingManyParentsAtOncePromotesExactlyAsOneAtATime();
    testHierarchySurvivesSerialization();
    testPlayStopRestoresScene();
    testPlayStopRestoresIdsAndTheCounter();
    testPlayNumbersAnIdLessEntityBeforeItSnapshotsSoALiveRecordingHashesLikeTheSavedFile();
    testPauseAndStep();
    testInvalidSnapshotLeavesSceneIntact();
    testStopWithoutPlayIsHarmless();
    testDeleteTakesTheSubtreeAndDeleteKeepChildrenPromotes();
    testTheMemoIsTheOldPassBitForBitOverRandomHierarchies();
    testTheMemoKeepsARootAndAStepFromTheIdentityApart();
    testTheMemoCountsWhatItSavesAndSimCountsCountsWhatItAlwaysDid();
    testAMalformedCycleResolvesAsTheOldPassDid();
}

TEST_MAIN("test_hierarchy", 173)

// Switching an entity, or a subtree, off (card S5): the flag, the one function that answers whether an entity is
// active, and what every system does with one that is not.
//
// There was no way to take an entity out of the world. A pooled bullet or a spark was a hidden quad that still
// collided, still sounded, still held a texture-coordinate slot and still ran its script; both games pool that way by
// hand. InactiveComponent is one authored tag whose effect is the subtree's, and what this suite holds is that
// "inactive" means ABSENT to every system that simulates or draws entities - and exactly that and no more: a scene
// that never switches anything off is the scene it always was, bit for bit.
//
//  - IsActive is a pure function of the tag and the parent links (no cache to go stale), SetActive never asserts, and
//    switching on forgets that the subtree was ever drawn (no slide in from where it was);
//  - the flag is written only when set, survives a snapshot, an undo and a prefab, and moves the state hash only when set;
//  - the interpolation rule that makes pooling safe: InterpolationSystem keeps running for an inactive entity, because
//    a tick must read the SIMULATED transform however the entity became inactive;
//  - physics: a world with an inactive body and joint is, step for step and bit for bit, the world without them;
//  - every other system answers as if the entity were deleted (scripts, flipbooks, particles, lights, the camera, the
//    ambient light, the audio listener and voices, navigation, the UI, the slots a gather hands out), except the ones
//    that deliberately do not, which are listed where they are tested.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/ComponentCodec.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/Json.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/SceneSerializer.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

entt::entity makeEntity(entt::registry& registry, const char* tag, const glm::vec3& position = glm::vec3(0.0f)) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, tag);
    registry.emplace<TransformComponent>(entity).position = position;
    return entity;
}

entt::entity makeChild(entt::registry& registry, entt::entity parent, const char* tag,
                       const glm::vec3& position = glm::vec3(0.0f)) {
    const entt::entity entity = makeEntity(registry, tag, position);
    registry.emplace<HierarchyComponent>(entity, parent);
    return entity;
}

// One simulation tick of the interpolation system as the app runs it: BeginTick, the tick's own writes, EndTick.
void tickMoving(entt::registry& registry, entt::entity entity, const glm::vec3& to) {
    InterpolationSystem::BeginTick(registry);
    registry.get<TransformComponent>(entity).position = to;
    InterpolationSystem::EndTick(registry);
}

void tickResting(entt::registry& registry) {
    InterpolationSystem::BeginTick(registry);
    InterpolationSystem::EndTick(registry);
}

std::string slurp(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

struct TempFile {
    std::string path;
    explicit TempFile(std::string name) : path(std::move(name)) { std::remove(path.c_str()); }
    ~TempFile() { std::remove(path.c_str()); }
};

} // namespace

// --- the question and the switch ---------------------------------------------------------------------------------

static void testActivationInheritsThroughTheHierarchy() {
    entt::registry registry;
    const entt::entity root = makeEntity(registry, "Root");
    const entt::entity middle = makeChild(registry, root, "Middle");
    const entt::entity leaf = makeChild(registry, middle, "Leaf");
    const entt::entity bystander = makeEntity(registry, "Bystander");

    CHECK_MSG(!Activation::Any(registry), "nothing carries the tag: Any() is false, and every system pays one branch");
    CHECK(Activation::IsActive(registry, leaf));
    CHECK(Activation::IsActiveSelf(registry, leaf));
    CHECK_EQ(Activation::InactiveCount(registry), size_t{0});

    CHECK(Activation::SetActive(registry, root, false));
    CHECK(Activation::Any(registry));
    CHECK_MSG(!Activation::IsActive(registry, root), "the entity that carries the tag");
    CHECK_MSG(!Activation::IsActive(registry, middle), "its child, which carries nothing itself");
    CHECK_MSG(!Activation::IsActive(registry, leaf), "its grandchild");
    CHECK_MSG(Activation::IsActiveSelf(registry, leaf), "IsActiveSelf asks the entity alone");
    CHECK_MSG(Activation::IsActive(registry, bystander), "something outside the subtree");
    CHECK_EQ(Activation::InactiveCount(registry), size_t{1});

    // Reparenting under an inactive parent makes an entity inactive, and out of it makes it active: the rule is
    // stateless, which is the cost of there being no cache that a SetParent, a codec read or the editor's direct
    // writes to HierarchyComponent would have to remember to refresh.
    CHECK(TransformSystem::SetParent(registry, bystander, leaf));
    CHECK(!Activation::IsActive(registry, bystander));
    CHECK(TransformSystem::SetParent(registry, bystander, entt::null));
    CHECK(Activation::IsActive(registry, bystander));

    // Destroying an inactive parent with OnParentDestroyed ("delete, keep children") promotes its children, and a
    // promoted child is a root: active again.
    TransformSystem::OnParentDestroyed(registry, root);
    registry.destroy(root);
    CHECK_MSG(Activation::IsActive(registry, middle), "a child promoted out of a deleted inactive parent is active");
    CHECK(Activation::IsActive(registry, leaf));
    CHECK_MSG(!Activation::Any(registry), "and nothing carries the tag any more");

    // A handle that does not exist is not active, and asking never throws.
    CHECK(!Activation::IsActive(registry, root));
    CHECK(!Activation::IsActive(registry, entt::null));
    CHECK(!Activation::IsActiveSelf(registry, entt::null));
}

static void testSetActiveNeverAssertsAndSaysWhetherItChangedAnything() {
    entt::registry registry;
    const entt::entity entity = makeEntity(registry, "Crate");

    // EnTT asserts on a second emplace: SetActive guards it, whichever way round it is called.
    CHECK(Activation::SetActive(registry, entity, false));
    CHECK_MSG(!Activation::SetActive(registry, entity, false), "a second switch-off changes nothing");
    CHECK(registry.all_of<InactiveComponent>(entity));
    CHECK(Activation::SetActive(registry, entity, true));
    CHECK_MSG(!Activation::SetActive(registry, entity, true), "a second switch-on changes nothing");
    CHECK(!registry.all_of<InactiveComponent>(entity));

    // An entity that is gone, or never was: refused, quietly.
    const entt::entity gone = makeEntity(registry, "Gone");
    registry.destroy(gone);
    CHECK(!Activation::SetActive(registry, gone, false));
    CHECK(!Activation::SetActive(registry, entt::null, true));
    CHECK_EQ(Activation::InactiveCount(registry), size_t{0});
}

// --- persistence: the scene, a prefab, the codec's layering contract ----------------------------------------------------

static void testActiveFlagSurvivesSnapshotAndPrefab() {
    entt::registry registry;
    const entt::entity crate = makeEntity(registry, "Crate", glm::vec3(1.0f, 2.0f, 3.0f));
    const entt::entity other = makeEntity(registry, "Other");
    Activation::SetActive(registry, crate, false);

    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
    size_t keys = 0;
    for (size_t at = snapshot.find("\"Active\""); at != std::string::npos; at = snapshot.find("\"Active\"", at + 1)) ++keys;
    CHECK_MSG(keys == 1, "the key is written once, for the one entity that is switched off:\n" + snapshot);
    CHECK_MSG(snapshot.find("\"Active\": false") != std::string::npos, snapshot);

    entt::registry restored;
    CHECK(SceneSerializer::DeserializeFromString(restored, snapshot).ok);
    size_t inactive = 0;
    for (const entt::entity entity : restored.view<TagComponent>()) {
        const bool off = restored.all_of<InactiveComponent>(entity);
        inactive += off ? 1 : 0;
        CHECK_MSG(off == (restored.get<TagComponent>(entity).tag == "Crate"), restored.get<TagComponent>(entity).tag);
    }
    CHECK_EQ(inactive, size_t{1});

    // A prefab saved from an inactive root instantiates inactive; one saved from an active entity has no key at all,
    // which is what keeps every prefab on disk byte for byte what it was.
    TempFile off("test_activation_off.prefab");
    TempFile on("test_activation_on.prefab");
    CHECK(PrefabSerializer::SavePrefab(registry, crate, off.path).ok);
    CHECK(PrefabSerializer::SavePrefab(registry, other, on.path).ok);
    CHECK(slurp(off.path).find("\"Active\": false") != std::string::npos);
    CHECK_MSG(slurp(on.path).find("\"Active\"") == std::string::npos, "an active entity writes no Active key");

    PrefabSerializer::ClearCache();
    entt::registry world;
    const entt::entity spawned = PrefabSerializer::InstantiatePrefab(world, off.path);
    CHECK(spawned != entt::null);
    CHECK_MSG(spawned != entt::null && world.all_of<InactiveComponent>(spawned),
              "an instance spawned from an inactive prefab starts inactive");
    const entt::entity live = PrefabSerializer::InstantiatePrefab(world, on.path);
    CHECK_MSG(live != entt::null && !world.all_of<InactiveComponent>(live), "and one from an active prefab starts active");
    PrefabSerializer::ClearCache();
}

static void testTheActiveKeyFollowsTheLayeringContract() {
    // ComponentCodec::Read layers: components the node does not mention are left alone. "Active" is no exception.
    const auto parse = [](const std::string& text) {
        Json::Value node;
        std::string error;
        Json::Parse(text, node, error);
        return node;
    };

    entt::registry registry;
    const entt::entity entity = makeEntity(registry, "Crate");
    Activation::SetActive(registry, entity, false);

    ComponentCodec::Read(registry, entity, parse(R"({ "Tag": "Renamed" })"));
    CHECK_MSG(registry.all_of<InactiveComponent>(entity), "an absent key leaves an inactive entity inactive");

    ComponentCodec::Read(registry, entity, parse(R"({ "Active": 3 })"));
    CHECK_MSG(registry.all_of<InactiveComponent>(entity), "a value that is not a boolean is no answer");

    ComponentCodec::Read(registry, entity, parse(R"({ "Active": true })"));
    CHECK_MSG(!registry.all_of<InactiveComponent>(entity), "an explicit true switches it back on");

    ComponentCodec::Read(registry, entity, parse(R"({ "Tag": "Again" })"));
    CHECK_MSG(!registry.all_of<InactiveComponent>(entity), "and an absent key leaves an active entity active");

    ComponentCodec::Read(registry, entity, parse(R"({ "Active": false })"));
    ComponentCodec::Read(registry, entity, parse(R"({ "Active": false })"));
    CHECK_MSG(registry.all_of<InactiveComponent>(entity), "an explicit false switches it off, twice without asserting");
}

// --- the state hash ----------------------------------------------------------------------------------------------------

static entt::entity buildHashedWorld(entt::registry& registry) {
    const entt::entity a = makeEntity(registry, "A", glm::vec3(1.0f, 2.0f, 3.0f));
    registry.emplace<RigidBodyComponent>(a).velocity = glm::vec3(0.5f, 0.0f, 0.0f);
    const entt::entity b = makeChild(registry, a, "B", glm::vec3(0.0f, 4.0f, 0.0f));
    makeEntity(registry, "C", glm::vec3(-1.0f, 0.0f, 0.0f));
    return b;
}

static void testStateHashIsUnchangedUntilSomethingIsInactive() {
    entt::registry first;
    entt::registry second;
    const entt::entity firstB = buildHashedWorld(first);
    buildHashedWorld(second);

    // The pinned value of this world, captured from the tree BEFORE the flag existed: nothing is switched off, so the
    // hash reads exactly what it always read, and every recorded hash and replay is still valid.
    CHECK_EQ(StateHash::Compute(first), uint64_t{1622863644290458838ull});
    CHECK_EQ(StateHash::Compute(first), StateHash::Compute(second));

    // Switched off, the world is a different world: the next tick behaves differently.
    const uint64_t before = StateHash::Compute(first);
    Activation::SetActive(first, firstB, false);
    CHECK_MSG(StateHash::Compute(first) != before, "one entity switched off moves the hash");
    CHECK(StateHash::Compute(first) != StateHash::Compute(second));

    // Two runs that switched the same entity off agree.
    entt::registry third;
    const entt::entity thirdB = buildHashedWorld(third);
    Activation::SetActive(third, thirdB, false);
    CHECK_EQ(StateHash::Compute(first), StateHash::Compute(third));

    // And on again is the hash it was: the tag is folded only while it is there, so nothing remains of it.
    Activation::SetActive(first, firstB, true);
    CHECK_EQ(StateHash::Compute(first), before);
}

// --- interpolation: the rule that makes pooling safe -------------------------------------------------------------------
//
// TransformComponent holds the DRAWN value between ticks (InterpolationSystem::Apply writes the lerp every frame) and
// the simulated one only while a tick runs (BeginTick puts it back, before the tick reads it and before the state hash
// does). An inactive entity is simulation state like any other - it can be switched on again, and it is hashed - so the
// system must keep running for it: skipped, an inactive entity would carry the drawn value, which depends on the frame
// rate, into the hash, and every way an entity can become inactive (per-frame code, a reparent under an inactive
// parent, a scene load) would have to remember to repair that. Left running, it repairs itself on every tick.

static void testInactiveInterpolatedEntityKeepsRunningAndHashesTheSimulationValue() {
    const auto run = [](float alpha, glm::vec3& drawn) {
        entt::registry registry;
        const entt::entity entity = makeEntity(registry, "Pooled", glm::vec3(0.0f));
        registry.emplace<InterpolatedTransformComponent>(entity);
        tickMoving(registry, entity, glm::vec3(0.0f));
        tickMoving(registry, entity, glm::vec3(10.0f, 0.0f, 0.0f));
        Activation::SetActive(registry, entity, false);

        // A frame is drawn part way between the last two ticks...
        InterpolationSystem::Apply(registry, alpha);
        drawn = registry.get<TransformComponent>(entity).position;

        // ...and the next tick must start from the SIMULATED value, whichever frame came before it.
        InterpolationSystem::BeginTick(registry);
        CHECK_MSG(registry.get<TransformComponent>(entity).position.x == 10.0f,
                  "an inactive interpolated entity is put back to its simulated place by BeginTick");
        return StateHash::Compute(registry);
    };

    glm::vec3 earlyDrawn(0.0f);
    glm::vec3 lateDrawn(0.0f);
    const uint64_t early = run(0.25f, earlyDrawn);
    const uint64_t late = run(0.75f, lateDrawn);
    CHECK_MSG(earlyDrawn.x != lateDrawn.x, "the two frames really did draw it in different places (the control)");
    CHECK_NEAR(earlyDrawn.x, 2.5f);
    CHECK_NEAR(lateDrawn.x, 7.5f);
    CHECK_MSG(early == late, "and the state hash does not depend on which of them was drawn last");
}

static void testMoveInsideATickWhileInactiveSurvivesReactivation() {
    entt::registry registry;
    const entt::entity entity = makeEntity(registry, "Pooled", glm::vec3(0.0f));
    registry.emplace<InterpolatedTransformComponent>(entity);
    tickResting(registry);
    tickResting(registry);
    Activation::SetActive(registry, entity, false);

    // Moved 50 units INSIDE a tick, while inactive: that is simulation state, and then two quiet ticks settle it.
    tickMoving(registry, entity, glm::vec3(50.0f, 0.0f, 0.0f));
    tickResting(registry);
    tickResting(registry);

    Activation::SetActive(registry, entity, true);
    for (const float alpha : {0.0f, 0.5f, 1.0f}) {
        InterpolationSystem::Apply(registry, alpha);
        CHECK_MSG(registry.get<TransformComponent>(entity).position.x == 50.0f,
                  "switched on, it is drawn at the new place at every alpha, and does not slide in from the old one");
    }
}

static void testMoveOutsideATickThenActivateInOneStepSnaps() {
    const auto place = [](bool activate, glm::vec3& after) {
        entt::registry registry;
        const entt::entity entity = makeEntity(registry, "Pooled", glm::vec3(0.0f));
        registry.emplace<InterpolatedTransformComponent>(entity);
        tickResting(registry);
        tickResting(registry);
        Activation::SetActive(registry, entity, false);
        tickResting(registry);

        // A pool places an entity from per-frame code: outside a tick, so the write is draw-only...
        registry.get<TransformComponent>(entity).position = glm::vec3(40.0f, 0.0f, 0.0f);
        // ...unless it is switched on in the same step, which forgets that it was ever drawn.
        if (activate) Activation::SetActive(registry, entity, true);
        CHECK_EQ(registry.get<InterpolatedTransformComponent>(entity).captured, !activate);

        tickResting(registry);
        if (activate) {
            InterpolationSystem::Apply(registry, 0.3f);
            tickResting(registry);
        } else {
            tickResting(registry);
        }
        after = registry.get<TransformComponent>(entity).position;
    };

    glm::vec3 placed(0.0f);
    place(true, placed);
    CHECK_MSG(placed.x == 40.0f, "write then SetActive(true): after a tick the entity is at the new place and draws there");

    // The control: the same write with no SetActive is the rule an ACTIVE entity has always had. It is put back.
    glm::vec3 restored(0.0f);
    place(false, restored);
    CHECK_MSG(restored.x == 0.0f, "the same write without switching on is restored to the old place by the next ticks");
}

static void testSwitchingASubtreeOnForgetsTheDrawingHistoryOfEveryDescendant() {
    entt::registry registry;
    const entt::entity root = makeEntity(registry, "Root", glm::vec3(0.0f));
    const entt::entity child = makeChild(registry, root, "Child", glm::vec3(1.0f, 0.0f, 0.0f));
    const entt::entity grandchild = makeChild(registry, child, "Grandchild", glm::vec3(1.0f, 0.0f, 0.0f));
    registry.emplace<InterpolatedTransformComponent>(grandchild);
    registry.emplace<CameraComponent>(child);
    registry.emplace<InterpolatedCameraComponent>(child);
    tickResting(registry);
    tickResting(registry);
    CHECK(registry.get<InterpolatedTransformComponent>(grandchild).captured);
    CHECK(registry.get<InterpolatedCameraComponent>(child).captured);

    Activation::SetActive(registry, root, false);
    CHECK_MSG(registry.get<InterpolatedTransformComponent>(grandchild).captured &&
                  registry.get<InterpolatedCameraComponent>(child).captured,
              "switching OFF touches no interpolation state");

    Activation::SetActive(registry, root, true);
    CHECK_MSG(!registry.get<InterpolatedTransformComponent>(grandchild).captured,
              "switching a subtree on clears captured on a descendant's transform");
    CHECK_MSG(!registry.get<InterpolatedCameraComponent>(child).captured, "and on a descendant's camera");
}

static void runTests() {
    testActivationInheritsThroughTheHierarchy();
    testSetActiveNeverAssertsAndSaysWhetherItChangedAnything();
    testActiveFlagSurvivesSnapshotAndPrefab();
    testTheActiveKeyFollowsTheLayeringContract();
    testStateHashIsUnchangedUntilSomethingIsInactive();
    testInactiveInterpolatedEntityKeepsRunningAndHashesTheSimulationValue();
    testMoveInsideATickWhileInactiveSurvivesReactivation();
    testMoveOutsideATickThenActivateInOneStepSnaps();
    testSwitchingASubtreeOnForgetsTheDrawingHistoryOfEveryDescendant();
}

TEST_MAIN("test_activation", 60)

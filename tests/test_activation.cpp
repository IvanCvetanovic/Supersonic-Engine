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
#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/AudioEngine.hpp"
#include "core/AudioSystem.hpp"
#include "core/ContactTracker.hpp"
#include "core/EcsUtils.hpp"
#include "core/Light2D.hpp"
#include "core/LightSelection.hpp"
#include "core/MaterialSystem.hpp"
#include "core/NavSystem.hpp"
#include "core/ParticleSystem.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptPluginApi.h"
#include "core/ScriptRegistry.hpp"
#include "core/SimulationClock.hpp"
#include "core/SpriteAnimationSystem.hpp"
#include "core/UIInput.hpp"
#include "core/UISystem.hpp"
#include "core/ComponentCodec.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/Json.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/RenderSystem.hpp"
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
    // The exact contribution, pinned: one domain word and one byte, folded only while the tag is there (recorded from this build, the
    // first that has a flag; the world is the one pinned just above). A hash that folded either alone, or a different word, reads another number.
    CHECK_EQ(StateHash::Compute(first), uint64_t{10547441812884072814ull});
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

static void testASwitchOnThatSwitchesNothingOnLeavesTheDrawingHistoryAlone() {
    // THE DETERMINISM HOLE the fix pass closed (review finding): SetActive(true) on an entity that was already on used to clear
    // `captured` on its whole subtree anyway and report "nothing changed". Called from per-frame code, as a "make sure it is on" or
    // a visibility pass would, between a drawn frame and the next tick, it made BeginTick stop restoring the simulated value, so the
    // tick (and the state hash after it) read the DRAWN value, which depends on the frame's alpha. A call that changes nothing
    // changes nothing, here as everywhere.
    struct Outcome {
        float xAtTickStart{0.0f};
        bool capturedAfterTheCall{false};
        uint64_t hash{0};
    };
    const auto run = [](bool redundantCall, bool onTheParent, float alpha) {
        entt::registry registry;
        const entt::entity parent = makeEntity(registry, "Parent", glm::vec3(0.0f));
        const entt::entity entity = makeChild(registry, parent, "Mover", glm::vec3(0.0f));
        registry.emplace<InterpolatedTransformComponent>(entity);
        tickMoving(registry, entity, glm::vec3(0.0f));
        tickMoving(registry, entity, glm::vec3(10.0f, 0.0f, 0.0f));

        InterpolationSystem::Apply(registry, alpha);   // a frame is drawn part way between the last two ticks
        if (redundantCall) {
            CHECK_MSG(!Activation::SetActive(registry, onTheParent ? parent : entity, true), "it reports that nothing changed");
        }
        Outcome outcome;
        outcome.capturedAfterTheCall = registry.get<InterpolatedTransformComponent>(entity).captured;
        InterpolationSystem::BeginTick(registry);
        outcome.xAtTickStart = registry.get<TransformComponent>(entity).position.x;
        outcome.hash = StateHash::Compute(registry);
        return outcome;
    };

    const Outcome control = run(false, false, 0.25f);
    CHECK_MSG(control.capturedAfterTheCall && control.xAtTickStart == 10.0f, "the control: with no call the tick starts from the simulated place");
    for (const bool onTheParent : {false, true}) {
        for (const float alpha : {0.25f, 0.75f}) {
            const Outcome outcome = run(true, onTheParent, alpha);
            const std::string what = std::string(onTheParent ? "a redundant SetActive(true) on the parent, " : "a redundant SetActive(true) on the entity, ") +
                                     "drawn at alpha " + std::to_string(alpha);
            CHECK_MSG(outcome.capturedAfterTheCall, what + ": the drawing history is still there");
            CHECK_MSG(outcome.xAtTickStart == 10.0f, what + ": the tick starts from the SIMULATED place, not the drawn one (" + std::to_string(outcome.xAtTickStart) + ")");
            CHECK_MSG(outcome.hash == control.hash, what + ": and the state hash is the control's, whatever the frame timing");
        }
    }
}

static void testASwitchOnForgetsTheDrawingHistoryOfOnlyWhatItSwitchesOn() {
    // A subtree switched on as one: what comes ON forgets that it was drawn, what stays OFF (it carries the tag itself, or hangs
    // from something that still does) keeps its history, because it is not being placed yet and the tick that follows must still
    // put its simulated value back.
    entt::registry registry;
    const entt::entity root = makeEntity(registry, "Root");
    const entt::entity onChild = makeChild(registry, root, "OnChild");
    const entt::entity offChild = makeChild(registry, root, "OffChild");
    const entt::entity underOff = makeChild(registry, offChild, "UnderOff");
    for (const entt::entity member : {onChild, offChild, underOff}) registry.emplace<InterpolatedTransformComponent>(member);
    tickResting(registry);
    tickResting(registry);
    const auto captured = [&](entt::entity member) { return registry.get<InterpolatedTransformComponent>(member).captured; };
    CHECK(captured(onChild) && captured(offChild) && captured(underOff));

    Activation::SetActive(registry, offChild, false);
    Activation::SetActive(registry, root, false);
    CHECK(captured(onChild) && captured(offChild) && captured(underOff));

    CHECK(Activation::SetActive(registry, root, true));
    CHECK_MSG(!captured(onChild), "a child with no flag of its own comes on with the root, so it forgets");
    CHECK_MSG(captured(offChild), "a child that carries the tag itself stays off, so it keeps its history");
    CHECK_MSG(captured(underOff), "and so does what hangs from it");
    CHECK_MSG(!Activation::IsActive(registry, underOff), "(the control: they are still switched off)");

    CHECK(Activation::SetActive(registry, offChild, true));
    CHECK_MSG(!captured(offChild) && !captured(underOff), "when the child is switched on, it and what hangs from it forget");

    // The entity's own flag goes while an ancestor's stays: it is not switched on, so it forgets nothing until the ancestor goes.
    entt::registry nested;
    const entt::entity grand = makeEntity(nested, "Grand");
    const entt::entity held = makeChild(nested, grand, "Held");
    nested.emplace<InterpolatedTransformComponent>(held);
    tickResting(nested);
    tickResting(nested);
    Activation::SetActive(nested, held, false);
    Activation::SetActive(nested, grand, false);
    CHECK(Activation::SetActive(nested, held, true));
    CHECK_MSG(nested.get<InterpolatedTransformComponent>(held).captured, "its own flag gone, the ancestor's still on: still off, so it keeps its history");
    CHECK(Activation::SetActive(nested, grand, true));
    CHECK_MSG(!nested.get<InterpolatedTransformComponent>(held).captured, "and the ancestor coming on makes it forget");
}

// --- physics: inactive is absent ---------------------------------------------------------------------------------------
//
// The strongest statement that can be made about "inactive means absent" for the solver: two worlds, one with an extra
// box and a hinge switched off and one without them, step the same 120 times, and every body they share is bit for bit
// the same - transform, velocity, sleep - whatever the extras would have done to them had they been there. Then the
// queries, which gather colliders on their own path, answer the same; a trigger the inactive body was inside gets its
// Exit; and a body that hung from an inactive partner falls, as it does when its partner is destroyed.

namespace {

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

bool sameBits(const glm::vec3& a, const glm::vec3& b) {
    return bitsOf(a.x) == bitsOf(b.x) && bitsOf(a.y) == bitsOf(b.y) && bitsOf(a.z) == bitsOf(b.z);
}

entt::entity makeBody(entt::registry& registry, const char* tag, const glm::vec3& position, float mass = 1.0f) {
    const entt::entity entity = makeEntity(registry, tag, position);
    registry.emplace<RigidBodyComponent>(entity).mass = mass;
    registry.emplace<BoxColliderComponent>(entity);
    return entity;
}

entt::entity makeStatic(entt::registry& registry, const char* tag, const glm::vec3& position, const glm::vec3& scale) {
    const entt::entity entity = makeEntity(registry, tag, position);
    registry.get<TransformComponent>(entity).scale = scale;
    registry.emplace<BoxColliderComponent>(entity);
    return entity;
}

struct PhysicsWorld {
    entt::registry registry;
    std::vector<entt::entity> shared;          // the bodies both worlds have, in the same order
    entt::entity trigger{entt::null};
    entt::entity hanger{entt::null};
    entt::entity extraBody{entt::null};
    entt::entity extraJointBody{entt::null};
};

// `extras`: build the box that lies across the falling crate's path and the hinge it hangs from, and switch them off.
// The world WITHOUT them builds the crate's partner and destroys it, which is the "destroyed partner is ignored" branch
// the inactive partner must take as well.
void buildPhysicsWorld(PhysicsWorld& world, bool extras) {
    entt::registry& registry = world.registry;
    world.shared.push_back(makeStatic(registry, "Floor", glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(30.0f, 1.0f, 30.0f)));
    world.shared.push_back(makeBody(registry, "Crate", glm::vec3(0.0f, 4.0f, 0.0f)));
    world.shared.push_back(makeBody(registry, "Sitter", glm::vec3(3.0f, 0.5f, 0.0f)));
    world.shared.push_back(makeBody(registry, "Faller", glm::vec3(-3.0f, 2.0f, 0.2f)));

    // A trigger volume that contains the place the extra body will be.
    world.trigger = makeStatic(registry, "Zone", glm::vec3(6.0f, 1.0f, 0.0f), glm::vec3(3.0f));
    registry.get<BoxColliderComponent>(world.trigger).isTrigger = true;
    world.shared.push_back(world.trigger);

    // A body hung from a partner that is inactive (or, in the other world, gone).
    world.hanger = makeBody(registry, "Hanger", glm::vec3(-6.0f, 3.0f, 0.0f));
    world.shared.push_back(world.hanger);
    const entt::entity partner = makeBody(registry, "Partner", glm::vec3(-6.0f, 5.0f, 0.0f));
    auto& hang = registry.emplace<JointComponent>(world.hanger);
    hang.type = JointComponent::Type::Distance;
    hang.connectedBody = partner;
    hang.distance = 2.0f;
    if (extras) {
        Activation::SetActive(registry, partner, false);
        world.extraJointBody = partner;
    } else {
        registry.destroy(partner);
    }

    if (extras) {
        // A box across the crate's path and another inside the trigger, and a hinge from one to the other: all of it
        // switched off by the ONE flag on a parent, which is the way a game would do it.
        const entt::entity holder = makeEntity(registry, "Holder", glm::vec3(0.0f));
        const entt::entity block = makeBody(registry, "Block", glm::vec3(0.2f, 2.0f, 0.0f), 4.0f);
        const entt::entity inside = makeBody(registry, "InsideZone", glm::vec3(6.0f, 1.0f, 0.0f));
        registry.emplace<HierarchyComponent>(block, holder);
        registry.emplace<HierarchyComponent>(inside, holder);
        auto& hinge = registry.emplace<JointComponent>(block);
        hinge.type = JointComponent::Type::Hinge;
        hinge.connectedBody = inside;
        Activation::SetActive(registry, holder, false);
        world.extraBody = block;
    }
}

} // namespace

static void testInactiveBodyIsAbsentToThePhysicsStep() {
    PhysicsWorld with;
    PhysicsWorld without;
    buildPhysicsWorld(with, true);
    buildPhysicsWorld(without, false);

    // The queries first, while nothing has moved: a ray down through the inactive block, a sphere around it, and a
    // grounding check just above it, against the world that never had it.
    const glm::vec3 above(0.2f, 3.0f, 0.0f);   // under the falling crate (its bottom is at 3.5), over the block (its top is at 2.5)
    const auto withRay = PhysicsSystem::Raycast(with.registry, above, glm::vec3(0.0f, -1.0f, 0.0f), 20.0f);
    const auto withoutRay = PhysicsSystem::Raycast(without.registry, above, glm::vec3(0.0f, -1.0f, 0.0f), 20.0f);
    CHECK_MSG(withRay.hit == withoutRay.hit, "a ray answers the same with the inactive block in the world as without it");
    CHECK_MSG(withRay.hit && withoutRay.hit && withRay.distance == withoutRay.distance,
              "and finds the same thing at the same distance: the floor, not the block");
    std::vector<entt::entity> withOverlap;
    std::vector<entt::entity> withoutOverlap;
    PhysicsSystem::OverlapSphere(with.registry, glm::vec3(0.2f, 2.0f, 0.0f), 1.0f, withOverlap);
    PhysicsSystem::OverlapSphere(without.registry, glm::vec3(0.2f, 2.0f, 0.0f), 1.0f, withoutOverlap);
    CHECK_EQ(withOverlap.size(), withoutOverlap.size());
    CHECK_MSG(std::find(withOverlap.begin(), withOverlap.end(), with.extraBody) == withOverlap.end(),
              "an overlap does not list the inactive block");
    const glm::vec3 onTheBlock(0.2f, 2.55f, 0.0f);   // just over the block's top
    CHECK_MSG(!PhysicsSystem::IsGrounded(with.registry, onTheBlock, 0.2f),
              "a point just over an inactive block is not grounded: the block is not there to stand on");
    CHECK(PhysicsSystem::IsGrounded(with.registry, onTheBlock, 0.2f) == PhysicsSystem::IsGrounded(without.registry, onTheBlock, 0.2f));
    {
        // The control: with the block switched ON the same ray stops at it, so the equality above is not two empty answers.
        PhysicsWorld control;
        buildPhysicsWorld(control, true);
        Activation::SetActive(control.registry, control.registry.get<HierarchyComponent>(control.extraBody).parent, true);
        const auto activeRay = PhysicsSystem::Raycast(control.registry, above, glm::vec3(0.0f, -1.0f, 0.0f), 20.0f);
        CHECK_MSG(activeRay.hit && activeRay.entity == control.extraBody,
                  "the control: with the block switched ON the same ray stops at it");
        CHECK_MSG(PhysicsSystem::IsGrounded(control.registry, onTheBlock, 0.2f),
                  "and a point just over it is grounded");
        std::vector<entt::entity> activeOverlap;
        PhysicsSystem::OverlapSphere(control.registry, glm::vec3(0.2f, 2.0f, 0.0f), 1.0f, activeOverlap);
        CHECK_MSG(std::find(activeOverlap.begin(), activeOverlap.end(), control.extraBody) != activeOverlap.end(),
                  "and the overlap lists it");
    }

    // 120 steps, a contact tracker fed as the app feeds it.
    ContactTracker withTracker;
    ContactTracker withoutTracker;
    for (int step = 0; step < 120; ++step) {
        std::vector<PhysicsSystem::Contact> a;
        std::vector<PhysicsSystem::Contact> b;
        PhysicsSystem::Update(with.registry, 1.0f / 60.0f, &a);
        PhysicsSystem::Update(without.registry, 1.0f / 60.0f, &b);
        withTracker.Update(a);
        withoutTracker.Update(b);
    }

    for (size_t i = 0; i < with.shared.size(); ++i) {
        const entt::entity a = with.shared[i];
        const entt::entity b = without.shared[i];
        const std::string name = with.registry.get<TagComponent>(a).tag;
        CHECK_MSG(sameBits(with.registry.get<TransformComponent>(a).position, without.registry.get<TransformComponent>(b).position),
                  name + ": the position is bit for bit the same as in the world without the inactive bodies");
        CHECK_MSG(sameBits(with.registry.get<TransformComponent>(a).rotation, without.registry.get<TransformComponent>(b).rotation),
                  name + ": and the rotation");
        const auto* bodyA = with.registry.try_get<RigidBodyComponent>(a);
        const auto* bodyB = without.registry.try_get<RigidBodyComponent>(b);
        if (bodyA != nullptr && bodyB != nullptr) {
            CHECK_MSG(sameBits(bodyA->velocity, bodyB->velocity), name + ": and the velocity");
            CHECK_MSG(bodyA->isSleeping == bodyB->isSleeping && bitsOf(bodyA->sleepTimer) == bitsOf(bodyB->sleepTimer),
                      name + ": and the sleep state");
        }
    }

    // The hanging body fell: its partner is not in the world, so the joint is ignored, as for a destroyed partner.
    CHECK_MSG(with.registry.get<TransformComponent>(with.hanger).position.y < 1.0f,
              "a body hung from an inactive partner falls to the floor");

    // The inactive block is where it was left: it was not integrated, and nothing moved it.
    CHECK_MSG(sameBits(with.registry.get<TransformComponent>(with.extraBody).position, glm::vec3(0.2f, 2.0f, 0.0f)),
              "the inactive block was not integrated: it did not fall");
    CHECK_MSG(!with.registry.get<RigidBodyComponent>(with.extraBody).isSleeping, "and did not go to sleep either");

    // Contacts: the zone saw nothing of the inactive body, so it has no events and never will.
    CHECK_EQ(withTracker.CountFor(with.trigger), withoutTracker.CountFor(without.trigger));
}

static void testInactiveHullsAndTerrainAreAbsentToTheSolverAndTheQueries() {
    // A hull and a heightfield are gathered by loops of their own (the box, capsule and sphere share one), in the solver and again
    // in the queries, so each has its own skip and its own case: a ball dropped on the floor falls through it once the floor is off,
    // and a ray from above finds nothing there.
    for (const bool terrain : {false, true}) {
        const auto build = [terrain](entt::registry& registry, entt::entity& floor, entt::entity& ball) {
            floor = makeEntity(registry, terrain ? "Terrain" : "HullFloor", glm::vec3(0.0f));
            if (terrain) {
                registry.emplace<HeightfieldColliderComponent>(floor);
            } else {
                registry.get<TransformComponent>(floor).scale = glm::vec3(8.0f, 1.0f, 8.0f);
                registry.emplace<MeshComponent>(floor, std::string("Cube"), std::string(), 0u, 0u);
                registry.emplace<ConvexHullColliderComponent>(floor);
            }
            ball = makeEntity(registry, "Ball", glm::vec3(0.0f, 3.0f, 0.0f));
            registry.emplace<RigidBodyComponent>(ball).allowSleep = false;
            registry.emplace<SphereColliderComponent>(ball).radius = 0.5f;
        };

        entt::registry on;
        entt::entity floorOn = entt::null;
        entt::entity ballOn = entt::null;
        build(on, floorOn, ballOn);
        const auto ray = [&](entt::registry& registry, entt::entity ignore) {
            return PhysicsSystem::Raycast(registry, glm::vec3(0.0f, 30.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 60.0f, ignore);
        };
        CHECK_MSG(ray(on, ballOn).hit, std::string(terrain ? "the terrain" : "the hull floor") + " is found by a ray while it is in the world");

        entt::registry off;
        entt::entity floorOff = entt::null;
        entt::entity ballOff = entt::null;
        build(off, floorOff, ballOff);
        Activation::SetActive(off, floorOff, false);
        CHECK_MSG(!ray(off, ballOff).hit, "and is not found once it is switched off");

        for (int step = 0; step < 150; ++step) {
            PhysicsSystem::Update(on, 1.0f / 60.0f);
            PhysicsSystem::Update(off, 1.0f / 60.0f);
        }
        CHECK_MSG(on.get<TransformComponent>(ballOn).position.y > -1.0f, "the ball rests on the floor that is in the world");
        CHECK_MSG(off.get<TransformComponent>(ballOff).position.y < -3.0f, "and falls through the one that is switched off");
    }
}

// The query layer S3 added and the shape cast X1 added gather colliders through ONE walk (`forEachShape` in core/PhysicsQueries.cpp), which is where
// the switched-off rule of card S5 lives for every query. Each of them is asked here, for each collider kind (the walk's five gathers each have their
// own skip), with a control that must SEE the collider first, so a query that answered nothing for another reason cannot pass for one that skipped it:
// on, off, and on again.
static void testEveryQueryAndTheShapeCastSeeNothingThatIsSwitchedOff() {
    enum class Kind { Box, Capsule, Sphere, Hull, Terrain };
    for (const Kind kind : {Kind::Box, Kind::Capsule, Kind::Sphere, Kind::Hull, Kind::Terrain}) {
        const char* const name = kind == Kind::Box ? "box" : kind == Kind::Capsule ? "capsule" : kind == Kind::Sphere ? "sphere"
                                 : kind == Kind::Hull ? "hull" : "terrain";
        entt::registry registry;
        const entt::entity target = makeEntity(registry, "Target", glm::vec3(0.0f));
        switch (kind) {
            case Kind::Box:
                registry.get<TransformComponent>(target).scale = glm::vec3(8.0f, 1.0f, 8.0f);
                registry.emplace<BoxColliderComponent>(target);
                break;
            case Kind::Capsule: registry.emplace<CapsuleColliderComponent>(target); break;
            case Kind::Sphere: registry.emplace<SphereColliderComponent>(target).radius = 1.0f; break;
            case Kind::Hull:
                registry.get<TransformComponent>(target).scale = glm::vec3(8.0f, 1.0f, 8.0f);
                registry.emplace<MeshComponent>(target, std::string("Cube"), std::string(), 0u, 0u);
                registry.emplace<ConvexHullColliderComponent>(target);
                break;
            case Kind::Terrain: registry.emplace<HeightfieldColliderComponent>(target); break;
        }

        const QueryFilter filter;
        const glm::vec3 above(0.0f, 5.0f, 0.0f);
        const glm::vec3 down(0.0f, -1.0f, 0.0f);
        // What each query finds of the one collider, as a count: 1 when it sees it.
        const auto seen = [&]() {
            struct Seen { int ray, rayAll, sphere, shape, shapeHits, point, cast, castAll; } out{};
            out.ray = PhysicsSystem::Raycast(registry, above, down, 20.0f, filter).hit ? 1 : 0;
            std::vector<PhysicsSystem::RayHit> rays;
            PhysicsSystem::RaycastAll(registry, above, down, 20.0f, filter, rays);
            out.rayAll = static_cast<int>(rays.size());
            std::vector<entt::entity> entities;
            PhysicsSystem::OverlapSphere(registry, glm::vec3(0.0f), 1.5f, entities, filter);
            out.sphere = static_cast<int>(entities.size());
            entities.clear();
            PhysicsSystem::OverlapShape(registry, PhysicsShape::MakeSphere(glm::vec3(0.0f), 1.5f), entities, filter);
            out.shape = static_cast<int>(entities.size());
            std::vector<PhysicsSystem::OverlapHit> hits;
            PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeSphere(glm::vec3(0.0f), 1.5f), hits, filter);
            out.shapeHits = static_cast<int>(hits.size());
            entities.clear();
            // A point inside a solid. A terrain is a surface with a slab under it, which this point is not asked to be in.
            if (kind != Kind::Terrain) {
                PhysicsSystem::OverlapPoint(registry, glm::vec3(0.0f), entities, filter);
                out.point = static_cast<int>(entities.size());
            } else {
                out.point = 1;
            }
            out.cast = PhysicsSystem::ShapeCast(registry, PhysicsShape::MakeSphere(above, 0.3f), glm::vec3(0.0f, -10.0f, 0.0f), filter).hit ? 1 : 0;
            std::vector<ShapeCastHit> casts;
            PhysicsSystem::ShapeCastAll(registry, PhysicsShape::MakeSphere(above, 0.3f), glm::vec3(0.0f, -10.0f, 0.0f), filter,
                                        ShapeCastOptions{}, casts);
            out.castAll = static_cast<int>(casts.size());
            return out;
        };
        const auto allSeen = [&](const auto& result, int want) {
            return result.ray == want && result.rayAll == want && result.sphere == want && result.shape == want &&
                   result.shapeHits == want && result.point == want && result.cast == want && result.castAll == want;
        };
        const auto describe = [&](const auto& r) {
            return std::string(name) + ": ray " + std::to_string(r.ray) + ", rayAll " + std::to_string(r.rayAll) + ", sphere " + std::to_string(r.sphere) +
                   ", shape " + std::to_string(r.shape) + ", shapeHits " + std::to_string(r.shapeHits) + ", point " + std::to_string(r.point) +
                   ", cast " + std::to_string(r.cast) + ", castAll " + std::to_string(r.castAll);
        };

        const auto control = seen();
        CHECK_MSG(allSeen(control, 1), "the control: every query sees the switched-on " + describe(control));

        Activation::SetActive(registry, target, false);
        const auto off = seen();
        // The terrain's point answer is 1 by construction, so it is left out of the off-check for it.
        CHECK_MSG(off.ray == 0 && off.rayAll == 0 && off.sphere == 0 && off.shape == 0 && off.shapeHits == 0 &&
                      (kind == Kind::Terrain || off.point == 0) && off.cast == 0 && off.castAll == 0,
                  "no query sees it once it is switched off: " + describe(off));

        Activation::SetActive(registry, target, true);
        const auto again = seen();
        CHECK_MSG(allSeen(again, 1), "and every query sees it again when it is switched back on: " + describe(again));
    }
}

// `PhysicsShape::OfEntity` and `QueryFilter::ForMover` read ONE named entity's own collider and layers, which is not a gather: a switched-off entity
// still yields its shape, so a pooled bullet's spawn point can be cast before it is switched on (ARCHITECTURE.md, the audit table's "Read and left alone").
static void testANamedEntitysOwnShapeIsReadWhetherOrNotItIsSwitchedOn() {
    entt::registry registry;
    const entt::entity mover = makeEntity(registry, "Mover", glm::vec3(1.0f, 2.0f, 3.0f));
    registry.emplace<SphereColliderComponent>(mover).radius = 0.75f;
    Activation::SetActive(registry, mover, false);

    PhysicsShape shape;
    CHECK_MSG(PhysicsShape::OfEntity(registry, mover, shape), "a switched-off entity still yields its shape");
    CHECK(shape.kind == PhysicsShape::Kind::Sphere);
    CHECK(shape.centre == glm::vec3(1.0f, 2.0f, 3.0f));
    CHECK(shape.radius == 0.75f);
    const QueryFilter filter = QueryFilter::ForMover(registry, mover);
    CHECK_MSG(filter.ignore == mover, "and a filter for it still ignores it");

    Activation::SetActive(registry, mover, true);
    PhysicsShape again;
    CHECK(PhysicsShape::OfEntity(registry, mover, again));
    CHECK_MSG(again.centre == shape.centre && again.radius == shape.radius, "switching it on changes nothing about the read");
}

static void testDeactivatingABodyInsideATriggerEndsItsContact() {
    // "An inactive body is not in the world, so its contacts end and ContactTracker reports Exit on the next tick."
    entt::registry registry;
    const entt::entity zone = makeStatic(registry, "Zone", glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(4.0f));
    registry.get<BoxColliderComponent>(zone).isTrigger = true;
    const entt::entity body = makeBody(registry, "Visitor", glm::vec3(0.0f, 1.0f, 0.0f));
    registry.get<RigidBodyComponent>(body).useGravity = false;

    ContactTracker tracker;
    const auto tick = [&] {
        std::vector<PhysicsSystem::Contact> contacts;
        PhysicsSystem::Update(registry, 1.0f / 60.0f, &contacts);
        tracker.Update(contacts);
    };
    tick();
    tick();
    const auto* events = tracker.For(zone);
    CHECK_MSG(events != nullptr && !events->empty() && events->front().phase == ContactTracker::Phase::Stay,
              "the visitor is inside the zone and stays there");

    Activation::SetActive(registry, body, false);
    tick();
    events = tracker.For(zone);
    CHECK_MSG(events != nullptr && !events->empty() && events->front().phase == ContactTracker::Phase::Exit,
              "switched off, the body is not in the world: the zone is told it left");
    tick();
    CHECK_MSG(tracker.CountFor(zone) == 0, "and a tick later there is nothing to say");

    Activation::SetActive(registry, body, true);
    tick();
    events = tracker.For(zone);
    CHECK_MSG(events != nullptr && !events->empty() && events->front().phase == ContactTracker::Phase::Enter,
              "switched back on, it enters again");
}

// --- the gathers that hand out slots -------------------------------------------------------------------------------------

static void testGatherUvTransformsSkipsHiddenAndInactiveRenderables() {
    // The engine walked every MaterialComponent for a texture-coordinate slot whether or not anything drew it, so a
    // hidden pooled quad still held one (Penumbra's workaround, and its 1024-particle budget). A material whose entity is
    // hidden (isVisible false: the main draw, the shadow pass and the bounds all skip it) or switched off spends none, and
    // has its slot RESET so a material that scrolled last frame keeps no stale slot. A material with no renderable at all
    // is still served, which is what the materials suite pins.
    const auto scrolling = [](entt::registry& registry, entt::entity entity, bool renderable, bool visible) {
        auto& material = registry.emplace<MaterialComponent>(entity);
        material.uvOffset = glm::vec2(0.25f, 0.0f);
        material.uvSlot = 7;   // stale: left over from a frame it was drawn in
        if (renderable) registry.emplace<RenderableComponent>(entity).isVisible = visible;
    };
    entt::registry registry;
    const entt::entity hidden = registry.create();
    const entt::entity inactive = registry.create();
    const entt::entity drawn = registry.create();
    const entt::entity bare = registry.create();
    scrolling(registry, hidden, true, false);
    scrolling(registry, inactive, true, true);
    scrolling(registry, drawn, true, true);
    scrolling(registry, bare, false, true);
    Activation::SetActive(registry, inactive, false);

    std::vector<UvTransform> out;
    uint32_t dropped = 0;
    // Room for slot 0, one drawn material and one without a renderable: three, and not five.
    const uint32_t count = MaterialSystem::GatherUvTransforms(registry, out, 3, &dropped);
    CHECK_EQ(count, uint32_t{3});
    CHECK_EQ(dropped, uint32_t{0});
    CHECK_MSG(registry.get<MaterialComponent>(hidden).uvSlot == 0, "a hidden quad takes no slot and its stale one is reset");
    CHECK_MSG(registry.get<MaterialComponent>(inactive).uvSlot == 0, "an inactive quad likewise");
    CHECK_MSG(registry.get<MaterialComponent>(drawn).uvSlot != 0, "a drawn scrolling material takes one");
    CHECK_MSG(registry.get<MaterialComponent>(bare).uvSlot != 0, "and so does one with no renderable at all");
    CHECK(registry.get<MaterialComponent>(drawn).uvSlot != registry.get<MaterialComponent>(bare).uvSlot);

    // Switched back on, it is served again.
    Activation::SetActive(registry, inactive, true);
    MaterialSystem::GatherUvTransforms(registry, out, 8, &dropped);
    CHECK_MSG(registry.get<MaterialComponent>(inactive).uvSlot != 0, "an entity switched back on takes a slot again");
}

static void testGatherPalettesSkipsInactiveSkins() {
    // Palette capacity is spent in pool order, so an inactive skin that came first used to starve the active one.
    for (const bool inactiveFirst : {false, true}) {
        entt::registry registry;
        const auto skin = [&registry]() {
            const entt::entity entity = registry.create();
            registry.emplace<SkinnedMeshComponent>(entity).jointMatrices.assign(4, glm::mat4(1.0f));
            return entity;
        };
        // EnTT walks a pool back to front, so the entity made LAST is visited first.
        entt::entity active = entt::null;
        entt::entity inactive = entt::null;
        if (inactiveFirst) {
            active = skin();
            inactive = skin();
        } else {
            inactive = skin();
            active = skin();
        }
        Activation::SetActive(registry, inactive, false);

        std::vector<glm::mat4> palette;
        const uint32_t written = AnimationSystem::GatherPalettes(registry, palette, 4);   // room for ONE skin
        CHECK_EQ(written, uint32_t{4});
        CHECK_MSG(registry.get<SkinnedMeshComponent>(active).paletteBase == 0,
                  "the active skin gets the palette, whichever order the pool visits them in");
        CHECK_MSG(registry.get<SkinnedMeshComponent>(inactive).paletteBase == -1, "the inactive one is drawn unskinned and spends nothing");
    }
}

static void testASwitchedOffModelLoadsNoSkeletonAndItsClockAndPoseStand() {
    // A model that is not drawn is not animated: no skeleton is acquired for it (its first active frame pays), its clock stands where it
    // was and resumes from there, and no pose is built. The fixture is the two-joint rig test_skeletal reads, from the repository root.
    const std::string rig = "assets/models/bender.gltf";
    entt::registry registry;
    AnimationLibrary library;

    // A mesh with a rig and no animator is given one (the starting clip); a switched-off one is not looked at.
    const entt::entity bare = registry.create();
    registry.emplace<TransformComponent>(bare);
    registry.emplace<MeshComponent>(bare).filePath = rig;
    Activation::SetActive(registry, bare, false);
    AnimationSystem::SyncSkeletons(registry, library);
    CHECK_MSG(!registry.all_of<AnimatorComponent>(bare), "a switched-off mesh is not given an animator");
    CHECK_EQ(library.Size(), size_t{0});
    Activation::SetActive(registry, bare, true);
    AnimationSystem::SyncSkeletons(registry, library);
    CHECK_MSG(registry.all_of<AnimatorComponent>(bare), "and a switched-on one is");
    registry.destroy(bare);

    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<MeshComponent>(entity).filePath = rig;
    registry.emplace<AnimatorComponent>(entity).clipName = "Bend";
    Activation::SetActive(registry, entity, false);
    AnimationLibrary fresh;
    AnimationSystem::SyncSkeletons(registry, fresh);
    CHECK_MSG(!registry.all_of<SkinnedMeshComponent>(entity), "a switched-off model loads no skeleton");
    CHECK_EQ(fresh.Size(), size_t{0});

    Activation::SetActive(registry, entity, true);
    AnimationSystem::SyncSkeletons(registry, fresh);
    CHECK_MSG(registry.all_of<SkinnedMeshComponent>(entity), "switched on, it gains its rig");
    if (!registry.all_of<SkinnedMeshComponent>(entity)) return;
    auto& animator = registry.get<AnimatorComponent>(entity);
    animator.time = 0.0f;
    AnimationSystem::Advance(registry, fresh, 0.25f);
    const float ran = animator.time;
    CHECK_MSG(ran > 0.0f, "the clock runs while it is in the world");

    Activation::SetActive(registry, entity, false);
    AnimationSystem::Advance(registry, fresh, 0.25f);
    CHECK_MSG(animator.time == ran, "and stands while it is switched off");
    Activation::SetActive(registry, entity, true);
    AnimationSystem::Advance(registry, fresh, 0.25f);
    CHECK_MSG(animator.time > ran, "and resumes from where it stood");

    // No pose is built for a model that is not drawn: the matrices are left as they were.
    auto& skin = registry.get<SkinnedMeshComponent>(entity);
    for (glm::mat4& matrix : skin.jointMatrices) matrix = glm::mat4(7.0f);
    Activation::SetActive(registry, entity, false);
    AnimationSystem::EvaluatePoses(registry, fresh);
    bool untouched = !skin.jointMatrices.empty();
    for (const glm::mat4& matrix : skin.jointMatrices) untouched = untouched && matrix == glm::mat4(7.0f);
    CHECK_MSG(untouched, "no pose is built for it");
    Activation::SetActive(registry, entity, true);
    AnimationSystem::EvaluatePoses(registry, fresh);
    CHECK_MSG(skin.jointMatrices[0] != glm::mat4(7.0f), "and one is built once it is switched on");
}

static void testGatherPalettesCountsTheSkinsItLeftOutForLackOfRoom() {
    // A skin with no room draws unskinned, which looks like a frozen unit, and nothing said so (HK1). The count is of the skins left out for
    // lack of ROOM only: a skin with no joints or a switched-off one is not a lost animation.
    entt::registry registry;
    const auto skin = [&registry](size_t joints) {
        const entt::entity entity = registry.create();
        registry.emplace<SkinnedMeshComponent>(entity).jointMatrices.assign(joints, glm::mat4(1.0f));
        return entity;
    };
    const entt::entity first = skin(4);   // visited last: EnTT walks a pool back to front
    skin(4);
    skin(4);

    std::vector<glm::mat4> palette;
    uint32_t dropped = 99;
    CHECK_EQ(AnimationSystem::GatherPalettes(registry, palette, 10, &dropped), uint32_t{8});
    CHECK_EQ(dropped, uint32_t{1});
    CHECK_MSG(registry.get<SkinnedMeshComponent>(first).paletteBase == -1, "the one that did not fit is drawn unskinned");

    // The control: room for all three counts none, so the counter can be zero and can be non-zero.
    CHECK_EQ(AnimationSystem::GatherPalettes(registry, palette, 12, &dropped), uint32_t{12});
    CHECK_EQ(dropped, uint32_t{0});
    for (auto [entity, mesh] : registry.view<SkinnedMeshComponent>().each()) {
        (void)entity;
        CHECK_MSG(mesh.paletteBase >= 0, "three bases");
    }

    // Not a lack of room: a skin with no joints (no rig resolved) and a switched-off one.
    const entt::entity empty = skin(0);
    const entt::entity off = skin(4);
    Activation::SetActive(registry, off, false);
    CHECK_EQ(AnimationSystem::GatherPalettes(registry, palette, 12, &dropped), uint32_t{12});
    CHECK_EQ(dropped, uint32_t{0});
    CHECK_MSG(registry.get<SkinnedMeshComponent>(empty).paletteBase == -1, "a skin with no joints is drawn unskinned");

    // A skin with more joints than the whole palette is left out too, and said so.
    skin(20);
    CHECK_EQ(AnimationSystem::GatherPalettes(registry, palette, 12, &dropped), uint32_t{12});
    CHECK_EQ(dropped, uint32_t{1});
}

static void testASkinSwitchedOffAfterBeingServedLosesItsPalette() {
    // The base a skin was given is read by the draw: a skin that was served and is then switched off must read -1 again, or the
    // draw would skin it from a palette another model now holds.
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<SkinnedMeshComponent>(entity).jointMatrices.assign(4, glm::mat4(1.0f));
    std::vector<glm::mat4> palette;
    CHECK_EQ(AnimationSystem::GatherPalettes(registry, palette, 8), uint32_t{4});
    CHECK_MSG(registry.get<SkinnedMeshComponent>(entity).paletteBase == 0, "served while it is in the world");
    Activation::SetActive(registry, entity, false);
    palette.clear();
    CHECK_EQ(AnimationSystem::GatherPalettes(registry, palette, 8), uint32_t{0});
    CHECK_MSG(registry.get<SkinnedMeshComponent>(entity).paletteBase == -1, "and unserved the moment it is switched off");
}

// --- the one camera, the ambient light, the listener ----------------------------------------------------------------------

static void testInactiveCameraLightAndListenerAreIgnored() {
    entt::registry registry;
    const auto camera = [&registry](const char* tag, bool primary) {
        const entt::entity entity = makeEntity(registry, tag);
        registry.emplace<CameraComponent>(entity).isPrimary = primary;
        return entity;
    };
    const entt::entity ordinary = camera("Ordinary", false);
    const entt::entity primary = camera("Primary", true);
    const entt::entity secondPrimary = camera("SecondPrimary", true);

    // EnTT walks back to front: the last made is found first, so the winner of two primaries is the second.
    CHECK(FindPrimaryCamera(registry) == secondPrimary);
    Activation::SetActive(registry, secondPrimary, false);
    CHECK_MSG(FindPrimaryCamera(registry) == primary, "an inactive primary camera gives way to the next active primary");
    Activation::SetActive(registry, primary, false);
    CHECK_MSG(FindPrimaryCamera(registry) == ordinary, "then to the first active camera at all");
    Activation::SetActive(registry, ordinary, false);
    CHECK_MSG(FindPrimaryCamera(registry) == entt::null, "and with every camera off the scene has none, as a scene with no camera");
    CHECK_MSG(FirstActiveEntityOf(registry, registry.view<CameraComponent>()) == entt::null, "which is also no listener");
    Activation::SetActive(registry, ordinary, true);
    CHECK(FirstActiveEntityOf(registry, registry.view<CameraComponent>()) == ordinary);

    // A camera is inactive through its parent too.
    const entt::entity rig = makeEntity(registry, "Rig");
    const entt::entity onRig = makeChild(registry, rig, "OnRig");
    registry.emplace<CameraComponent>(onRig).isPrimary = true;
    CHECK(FindPrimaryCamera(registry) == onRig);
    Activation::SetActive(registry, rig, false);
    CHECK(FindPrimaryCamera(registry) == ordinary);

    // The ambient light: the first shadow-casting directional light, then any directional, then any light at all, and
    // an inactive light is none of them.
    entt::registry lights;
    const auto light = [&lights](const char* tag, LightType type, bool shadows) {
        const entt::entity entity = makeEntity(lights, tag);
        auto& component = lights.emplace<LightComponent>(entity);
        component.type = static_cast<int>(type);
        component.castsShadow = shadows;
        return entity;
    };
    const entt::entity lamp = light("Lamp", LightType::Point, false);
    const entt::entity fill = light("Fill", LightType::Directional, false);
    const entt::entity sun = light("Sun", LightType::Directional, true);
    CHECK(FindAmbientLight(lights) == sun);
    Activation::SetActive(lights, sun, false);
    CHECK_MSG(FindAmbientLight(lights) == fill, "an inactive shadow-casting sun is not the sky light");
    Activation::SetActive(lights, fill, false);
    CHECK(FindAmbientLight(lights) == lamp);
    Activation::SetActive(lights, lamp, false);
    CHECK_MSG(FindAmbientLight(lights) == entt::null, "and with every light off there is no ambient source at all");
}

// --- a census of the systems that simulate or draw entities ----------------------------------------------------------------

namespace {

void census_mover(SupersonicScriptContext* ctx) { ctx->position[0] += 1.0f; }

} // namespace

static void testScriptsSpriteAnimationParticlesAndLightsSkipInactive() {
    ScriptRegistry::Get().Register("ActivationMover", &census_mover, ScriptRegistry::Origin::Plugin);

    entt::registry registry;
    const auto add = [&registry](const char* tag) {
        const entt::entity entity = makeEntity(registry, tag);
        auto& script = registry.emplace<ScriptComponent>(entity);
        script.scriptName = "ActivationMover";
        auto& sprite = registry.emplace<SpriteAnimationComponent>(entity);
        sprite.columns = 4;
        sprite.framesPerSecond = 10.0f;
        registry.emplace<MaterialComponent>(entity);
        auto& emitter = registry.emplace<ParticleEmitterComponent>(entity);
        emitter.emitRate = 200.0f;
        emitter.maxParticles = 50;
        auto& light = registry.emplace<LightComponent>(entity);
        light.type = static_cast<int>(LightType::Point);
        auto& light2d = registry.emplace<Light2DComponent>(entity);
        light2d.intensity = 1.0f;
        return entity;
    };
    const entt::entity on = add("On");
    const entt::entity off = add("Off");
    Activation::SetActive(registry, off, false);

    // Scripts: the inactive entity's script is not called, and its clock does not run.
    SimulationClock clock;
    clock.fixedDelta = 1.0f / 60.0f;
    clock.tick = 30;
    registry.ctx().insert_or_assign<SimulationClock>(std::move(clock));
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(registry.get<TransformComponent>(on).position.x == 1.0f, "the active entity's script ran");
    CHECK_MSG(registry.get<TransformComponent>(off).position.x == 0.0f, "the inactive entity's script did not");
    CHECK_MSG(registry.get<ScriptComponent>(off).elapsed == 0.0f, "and its clock was not started");

    // The flipbook clock is hashed state: it stops, and resumes where it was.
    for (int i = 0; i < 30; ++i) SpriteAnimationSystem::Update(registry, 1.0f / 60.0f);
    SpriteAnimationSystem::Apply(registry);
    CHECK_MSG(registry.get<SpriteAnimationComponent>(on).frame != 0 || registry.get<SpriteAnimationComponent>(on).elapsed != 0.0f,
              "the active flipbook advanced");
    CHECK_MSG(registry.get<SpriteAnimationComponent>(off).frame == 0 && registry.get<SpriteAnimationComponent>(off).elapsed == 0.0f,
              "the inactive flipbook did not advance");
    CHECK_MSG(registry.get<MaterialComponent>(off).uvScale == glm::vec2(1.0f), "and its material was not rewritten");

    // Particles: the emitter does not emit and its particles are not moved (they freeze).
    for (int i = 0; i < 10; ++i) ParticleSystem::Update(registry, 0.05f);
    const auto alive = [](const ParticleEmitterComponent& emitter) {
        size_t count = 0;
        for (const Particle& particle : emitter.particles) count += particle.active ? 1 : 0;
        return count;
    };
    CHECK_MSG(alive(registry.get<ParticleEmitterComponent>(on)) > 0, "the active emitter emitted");
    CHECK_MSG(alive(registry.get<ParticleEmitterComponent>(off)) == 0, "the inactive emitter emitted nothing");

    // Lights: neither the scene gather nor the 2D gather lists the inactive entity.
    const std::vector<entt::entity> chosen = SelectLights(registry, glm::vec3(0.0f), 8);
    CHECK_EQ(chosen.size(), size_t{1});
    CHECK_MSG(!chosen.empty() && chosen.front() == on, "the light selection holds only the active light");
    std::vector<GpuLight2D> packed;
    std::vector<entt::entity> from;
    const uint32_t count = Light2D::GatherLights2D(registry, packed, 8, nullptr, &from);
    CHECK_EQ(count, uint32_t{1});
    CHECK_MSG(from.size() == 1 && from.front() == on, "and so does the 2D one");

    ScriptRegistry::Get().UnregisterPluginScripts();
}

static void testNavigationStopsBeingBlockedByAnInactiveCollider() {
    // An inactive collider is not in the world, so it stops walling the grid: NavSystem stamps what the level blocks.
    entt::registry registry;
    const entt::entity wall = makeEntity(registry, "Wall", glm::vec3(5.0f, 0.0f, 5.0f));
    registry.emplace<BoxColliderComponent>(wall).size = glm::vec3(2.0f, 2.0f, 2.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    NavBounds bounds;
    bounds.cellSize = 1.0f;
    NavGrid blocked;
    blocked.Resize(10, 10);
    CHECK_MSG(NavSystem::StampColliders(registry, bounds, blocked) > 0, "the wall blocks cells while it is in the world");

    Activation::SetActive(registry, wall, false);
    NavGrid freed;
    freed.Resize(10, 10);
    CHECK_EQ(NavSystem::StampColliders(registry, bounds, freed), 0u);
    CHECK_MSG(!freed.Blocked(4, 4) && !freed.Blocked(5, 5), "and the cells under it are open");

    Activation::SetActive(registry, wall, true);
    NavGrid again;
    again.Resize(10, 10);
    CHECK_MSG(NavSystem::StampColliders(registry, bounds, again) > 0, "switched back on, it blocks them again");
}

static void testNavigationStopsBeingBlockedByAnInactiveSphere() {
    // The sphere has a loop of its own beside the box's.
    entt::registry registry;
    const entt::entity marker = makeEntity(registry, "Marker", glm::vec3(5.0f, 0.0f, 5.0f));
    registry.emplace<SphereColliderComponent>(marker).radius = 1.5f;
    TransformSystem::UpdateWorldTransforms(registry);

    NavBounds bounds;
    bounds.cellSize = 1.0f;
    NavGrid blocked;
    blocked.Resize(10, 10);
    CHECK_MSG(NavSystem::StampColliders(registry, bounds, blocked) > 0, "a sphere blocks cells while it is in the world");

    Activation::SetActive(registry, marker, false);
    NavGrid freed;
    freed.Resize(10, 10);
    CHECK_EQ(NavSystem::StampColliders(registry, bounds, freed), 0u);
    CHECK_MSG(!freed.Blocked(5, 5), "and the cell under it is open");
}

static void testAnInactiveEmittersParticlesAreFrozenAndNotGathered() {
    // What the particle pass draws is gathered by one function: a switched-off emitter keeps its pool (frozen, so it resumes where
    // it was) and shows none of it, and a particle that is not live is never drawn.
    entt::registry registry;
    const auto emitter = [&registry](const char* tag, float x) {
        const entt::entity entity = makeEntity(registry, tag);
        auto& component = registry.emplace<ParticleEmitterComponent>(entity);
        Particle live;
        live.active = true;
        live.position = glm::vec3(x, 0.0f, 0.0f);
        live.lifetime = 0.5f;
        live.maxLifetime = 1.0f;
        Particle dead;
        dead.position = glm::vec3(x + 100.0f, 0.0f, 0.0f);
        component.particles = {live, dead};
        return entity;
    };
    const entt::entity frozen = emitter("Frozen", 1.0f);
    emitter("Running", 2.0f);

    std::vector<RenderSystem::ParticleDraw> drawn;
    RenderSystem::GatherParticleDraws(registry, glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f), drawn);
    CHECK_EQ(drawn.size(), size_t{2});

    Activation::SetActive(registry, frozen, false);
    RenderSystem::GatherParticleDraws(registry, glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f), drawn);
    CHECK_MSG(drawn.size() == 1 && drawn[0].position.x == 2.0f, "a switched-off emitter's particles are not drawn, and the other emitter's are");
    CHECK_EQ(registry.get<ParticleEmitterComponent>(frozen).particles.size(), size_t{2});

    Activation::SetActive(registry, frozen, true);
    RenderSystem::GatherParticleDraws(registry, glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f), drawn);
    CHECK_MSG(drawn.size() == 2, "switched back on, its live particle is drawn again");
}

// --- audio: the one system that REACTS ----------------------------------------------------------------------------------

static void testAnInactiveEntitysAudioSourceShouldNotSound() {
    // The decision, with no device needed: audible means authored to play AND switched on in the hierarchy.
    entt::registry registry;
    const entt::entity rig = makeEntity(registry, "Rig");
    const entt::entity speaker = makeChild(registry, rig, "Speaker");
    auto& source = registry.emplace<AudioSourceComponent>(speaker);
    source.isPlaying = true;
    CHECK(AudioSystem::ShouldSound(registry, speaker, source, Activation::Any(registry)));
    Activation::SetActive(registry, rig, false);
    CHECK_MSG(!AudioSystem::ShouldSound(registry, speaker, source, Activation::Any(registry)),
              "a source under a switched-off parent should not sound");
    Activation::SetActive(registry, rig, true);
    source.isPlaying = false;
    CHECK_MSG(!AudioSystem::ShouldSound(registry, speaker, source, Activation::Any(registry)), "and a source authored not to play still does not");
    source.isPlaying = true;
    Activation::SetActive(registry, speaker, false);
    CHECK_MSG(!AudioSystem::ShouldSound(registry, speaker, source, Activation::Any(registry)), "nor one switched off itself");
}

static void testAnAudioSourceOnAnInactiveEntityFallsSilent() {
    // A plain skip would leave the voice sounding. An inactive source is treated as not playing, so the existing branch
    // stops its voice and forgets it.
    const std::string path = "test_activation_tone_tmp.wav";
    {
        std::ofstream f(path, std::ios::binary);
        const auto u16 = [&f](uint16_t v) { const char b[2] = {static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF)}; f.write(b, 2); };
        const auto u32 = [&f](uint32_t v) {
            const char b[4] = {static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF),
                               static_cast<char>((v >> 16) & 0xFF), static_cast<char>((v >> 24) & 0xFF)};
            f.write(b, 4);
        };
        const uint32_t frames = 22050;
        f.write("RIFF", 4); u32(36 + frames * 2); f.write("WAVE", 4);
        f.write("fmt ", 4); u32(16); u16(1); u16(1); u32(22050); u32(44100); u16(2); u16(16);
        f.write("data", 4); u32(frames * 2);
        for (uint32_t i = 0; i < frames; ++i) u16(static_cast<uint16_t>(i % 100 * 100));
    }

    // A HEADLESS engine (S10): a mixer with no device, so a voice can be started and watched stop on any machine. This leg used
    // to say NOT CHECKED wherever there was no sound card, which is every CI runner.
    AudioEngineOptions options;
    options.headless = true;
    options.autoPump = false;
    AudioEngine engine(options);
    entt::registry registry;
    const entt::entity entity = makeEntity(registry, "Speaker");
    auto& source = registry.emplace<AudioSourceComponent>(entity);
    source.soundFile = path;
    source.loop = true;
    source.isPlaying = true;

    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(registry.get<AudioSourceComponent>(entity).voice != AudioEngine::kInvalidVoice && engine.IsVoicePlaying(registry.get<AudioSourceComponent>(entity).voice),
              "a source on an entity that is on starts a voice");
    Activation::SetActive(registry, entity, false);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(registry.get<AudioSourceComponent>(entity).voice == AudioEngine::kInvalidVoice,
              "switched off, the source's voice is stopped and forgotten");
    CHECK_MSG(registry.get<AudioSourceComponent>(entity).isPlaying, "the AUTHORED flag is untouched: it plays again when switched on");
    CHECK_MSG(engine.GetStats().voices == 0, "and the engine has no voice left");

    Activation::SetActive(registry, entity, true);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(registry.get<AudioSourceComponent>(entity).voice != AudioEngine::kInvalidVoice, "and switched back on it starts again");
    std::remove(path.c_str());
}

static void testUpdateStopsTheVoiceOfASourceThatShouldNotSoundOnAnyMachine() {
    // The wiring, with no device: AudioSystem::Update must send an inactive source down the branch that stops its voice and forgets it,
    // and must NOT try to start another. The leg above watches a real voice stop, on a headless engine (it needs no device); this
    // one needs no voice at all, and an engine with no device is all it uses. A voice handle is made up (nothing on the engine reads it but Stop, which no backend minds an unknown one),
    // and what tells the two branches apart is `failedToLoad`: the branch that stops and returns never reaches Play, and the branch
    // that does reach it fails on a file that is not there and remembers having failed. A mutation of the line that asks ShouldSound
    // (to the authored flag alone, say) leaves the made-up voice to be restarted, and this case fails.
    constexpr AudioEngine::VoiceId kMadeUp = 4242;
    AudioEngine engine;
    entt::registry registry;
    const entt::entity rig = makeEntity(registry, "Rig");
    const entt::entity entity = makeChild(registry, rig, "Speaker");
    auto& source = registry.emplace<AudioSourceComponent>(entity);
    source.soundFile = "test_activation_no_such_sound.wav";
    source.loop = true;
    source.isPlaying = true;

    for (const bool byParent : {false, true}) {
        const entt::entity off = byParent ? rig : entity;
        source.voice = kMadeUp;
        source.failedToLoad = false;
        Activation::SetActive(registry, off, false);
        AudioSystem::Update(registry, engine, 0.016f);
        const std::string what = byParent ? "switched off through its parent" : "switched off itself";
        CHECK_MSG(registry.get<AudioSourceComponent>(entity).voice == AudioEngine::kInvalidVoice, what + ": the voice is stopped and forgotten");
        CHECK_MSG(!registry.get<AudioSourceComponent>(entity).failedToLoad, what + ": and no new voice was tried for");
        CHECK_MSG(registry.get<AudioSourceComponent>(entity).isPlaying, what + ": the AUTHORED flag is untouched");

        // The control: the same source on an entity that is on does go on to start a voice (and fails on the file it has not got).
        Activation::SetActive(registry, off, true);
        source.voice = kMadeUp;
        AudioSystem::Update(registry, engine, 0.016f);
        CHECK_MSG(registry.get<AudioSourceComponent>(entity).failedToLoad, "(the control) switched on, it reaches the branch that starts a voice");
        source.failedToLoad = false;
    }

    // A source authored not to play takes the same branch whether or not anything is switched off (the old behaviour, unchanged).
    source.isPlaying = false;
    source.voice = kMadeUp;
    source.failedToLoad = false;
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(registry.get<AudioSourceComponent>(entity).voice == AudioEngine::kInvalidVoice && !registry.get<AudioSourceComponent>(entity).failedToLoad,
              "and one authored not to play is stopped and tries nothing");
}

static void testATextFieldThatIsSwitchedOffGivesUpTheKeyboardOnTheNextUiUpdate() {
    // UIInput::AnyTextFieldFocused reads the field's own `focused` flag and does not ask about activation (the audit lists it as a site
    // that does not need to): UIInput::Update, which every UI frame runs, clears `focused` on a field that is hidden, and a switched-off
    // field is in the hidden set. So game input held back for a focused field is released one UI update after the field goes, as for a field
    // whose visible = false, and not never.
    const UIRect screen{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)};
    entt::registry registry;
    const entt::entity panel = registry.create();
    registry.emplace<UIPanelComponent>(panel);
    const entt::entity field = registry.create();
    auto& text = registry.emplace<UITextFieldComponent>(field);
    text.anchor = UIAnchor::TopLeft;
    text.size = glm::vec2(200.0f, 40.0f);
    text.focused = true;
    registry.emplace<HierarchyComponent>(field, panel);

    const auto frame = [&]() {
        const UICanvas::StackedLayout layout = UISystem::LayoutStacks(registry, screen, nullptr, 1.0f);
        UICanvas::UIPointer pointer;   // no press: focus is kept unless something takes it
        UIInput::Update(registry, screen, pointer, UICanvas::UIKeyboard{}, layout);
    };
    frame();
    CHECK_MSG(UIInput::AnyTextFieldFocused(registry), "the control: a focused field on an entity that is on keeps the keyboard with no press");

    Activation::SetActive(registry, panel, false);
    CHECK_MSG(UIInput::AnyTextFieldFocused(registry), "switched off, the flag itself is read until the UI has updated (one frame, as for visible = false)");
    frame();
    CHECK_MSG(!UIInput::AnyTextFieldFocused(registry), "and the next UI update has taken it away: the keyboard is not held for a field nobody can see");
    CHECK_MSG(!registry.get<UITextFieldComponent>(field).focused, "on the component itself");

    Activation::SetActive(registry, panel, true);
    frame();
    CHECK_MSG(!registry.get<UITextFieldComponent>(field).focused, "and switching it back on does not give it back: focus is a press");
}

// --- the UI: ONE seeding step instead of ten edits ---------------------------------------------------------------------------

static void testInactiveUiSubtreeIsNeitherDrawnNorClicked() {
    const UIRect screen{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)};
    const auto button = [](entt::registry& registry, const char* tag, const glm::vec2& offset) {
        const entt::entity entity = registry.create();
        registry.emplace<TagComponent>(entity, tag);
        auto& component = registry.emplace<UIButtonComponent>(entity);
        component.anchor = UIAnchor::TopLeft;
        component.offset = offset;
        component.size = glm::vec2(200.0f, 60.0f);
        return entity;
    };

    {
        // No stack and no clipping panel: the case an early return used to leave without a hidden set.
        entt::registry registry;
        const entt::entity panel = registry.create();
        registry.emplace<UIPanelComponent>(panel);
        const entt::entity inner = button(registry, "Inner", glm::vec2(40.0f, 40.0f));
        registry.emplace<HierarchyComponent>(inner, panel);
        const entt::entity deeper = registry.create();
        registry.emplace<UIPanelComponent>(deeper);
        registry.emplace<HierarchyComponent>(deeper, inner);
        const entt::entity outside = button(registry, "Outside", glm::vec2(40.0f, 200.0f));
        Activation::SetActive(registry, panel, false);

        const UICanvas::StackedLayout layout = UISystem::LayoutStacks(registry, screen, nullptr, 1.0f);
        CHECK_MSG(layout.Hidden(panel), "the inactive panel itself is in the hidden set");
        CHECK_MSG(layout.Hidden(inner) && layout.Hidden(deeper), "and everything under it, at any depth");
        CHECK_MSG(!layout.Hidden(outside), "and nothing else");

        // A click on the hidden button reaches nothing; one on the other button does.
        const auto click = [&](const glm::vec2& at) {
            UICanvas::UIPointer pointer;
            pointer.position = at;
            pointer.active = true;
            pointer.down = false;
            pointer.wasDown = false;
            UIInput::Update(registry, screen, pointer, UICanvas::UIKeyboard{}, layout);
            pointer.down = true;
            UIInput::Update(registry, screen, pointer, UICanvas::UIKeyboard{}, layout);
            pointer.down = false;
            pointer.wasDown = true;
            UIInput::Update(registry, screen, pointer, UICanvas::UIKeyboard{}, layout);
        };
        click(glm::vec2(140.0f, 70.0f));
        CHECK_MSG(!registry.get<UIButtonComponent>(inner).clicked, "a button under an inactive panel takes no click");
        click(glm::vec2(140.0f, 230.0f));
        CHECK_MSG(registry.get<UIButtonComponent>(outside).clicked, "and its neighbour still does");
    }

    {
        // A stack whose middle child is switched off lays the other two out as if it were not there.
        const auto build = [&button](entt::registry& registry, bool middle, bool inactiveMiddle) {
            const entt::entity stack = registry.create();
            registry.emplace<UIStackComponent>(stack).spacing = 10.0f;
            std::vector<entt::entity> rows;
            for (int i = 0; i < 3; ++i) {
                if (i == 1 && !middle) continue;
                const entt::entity row = registry.create();
                auto& panel = registry.emplace<UIPanelComponent>(row);
                panel.size = glm::vec2(100.0f, 40.0f);
                registry.emplace<HierarchyComponent>(row, stack);
                rows.push_back(row);
                if (i == 1 && inactiveMiddle) Activation::SetActive(registry, row, false);
            }
            (void)button;
            return rows;
        };
        entt::registry withMiddle;
        entt::registry withoutMiddle;
        const std::vector<entt::entity> a = build(withMiddle, true, true);
        const std::vector<entt::entity> b = build(withoutMiddle, false, false);
        const UICanvas::StackedLayout la = UISystem::LayoutStacks(withMiddle, screen, nullptr, 1.0f);
        const UICanvas::StackedLayout lb = UISystem::LayoutStacks(withoutMiddle, screen, nullptr, 1.0f);
        CHECK_EQ(a.size(), size_t{3});
        CHECK_EQ(b.size(), size_t{2});
        CHECK_MSG(la.rects.count(a[1]) == 0, "the inactive child takes no row");
        CHECK_MSG(la.rects.count(a[0]) == 1 && lb.rects.count(b[0]) == 1 && la.rects.count(a[2]) == 1 && lb.rects.count(b[1]) == 1,
                  "the other two are placed");
        if (la.rects.count(a[0]) && lb.rects.count(b[0]) && la.rects.count(a[2]) && lb.rects.count(b[1])) {
            const auto same = [](const UIRect& x, const UIRect& y) {
                return x.min == y.min && x.max == y.max;
            };
            CHECK_MSG(same(la.rects.at(a[0]), lb.rects.at(b[0])) && same(la.rects.at(a[2]), lb.rects.at(b[1])),
                      "and exactly where they are placed when the middle child is not in the scene at all");
        }
    }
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
    testASwitchOnThatSwitchesNothingOnLeavesTheDrawingHistoryAlone();
    testASwitchOnForgetsTheDrawingHistoryOfOnlyWhatItSwitchesOn();
    testInactiveBodyIsAbsentToThePhysicsStep();
    testInactiveHullsAndTerrainAreAbsentToTheSolverAndTheQueries();
    testEveryQueryAndTheShapeCastSeeNothingThatIsSwitchedOff();
    testANamedEntitysOwnShapeIsReadWhetherOrNotItIsSwitchedOn();
    testDeactivatingABodyInsideATriggerEndsItsContact();
    testGatherUvTransformsSkipsHiddenAndInactiveRenderables();
    testGatherPalettesSkipsInactiveSkins();
    testGatherPalettesCountsTheSkinsItLeftOutForLackOfRoom();
    testASkinSwitchedOffAfterBeingServedLosesItsPalette();
    testASwitchedOffModelLoadsNoSkeletonAndItsClockAndPoseStand();
    testInactiveCameraLightAndListenerAreIgnored();
    testScriptsSpriteAnimationParticlesAndLightsSkipInactive();
    testNavigationStopsBeingBlockedByAnInactiveCollider();
    testNavigationStopsBeingBlockedByAnInactiveSphere();
    testAnInactiveEmittersParticlesAreFrozenAndNotGathered();
    testAnInactiveEntitysAudioSourceShouldNotSound();
    testAnAudioSourceOnAnInactiveEntityFallsSilent();
    testUpdateStopsTheVoiceOfASourceThatShouldNotSoundOnAnyMachine();
    testInactiveUiSubtreeIsNeitherDrawnNorClicked();
    testATextFieldThatIsSwitchedOffGivesUpTheKeyboardOnTheNextUiUpdate();
}

TEST_MAIN("test_activation", 230)

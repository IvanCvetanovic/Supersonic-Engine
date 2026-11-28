// Stable entity ids: an opt-in 64-bit identity that survives what an EnTT handle does not.
//
// A handle is an index and a recycle count, and the index is reused: build A, B, C,
// destroy B, create D, and D sits in B's slot. Written to a file and read into a
// FRESH registry, the three come back in slots 0, 1, 2, so "the entity at index 1" was
// B, then D, then C depending on whose history you ask. Anything that names an entity
// across a save, a rollback or a replay made in another process needs a name that does
// not depend on the slot.
//
// What is held here is the allocator and everything that persists it: the Attach switch
// (a registry is "in use" or it is untouched, byte for byte), the lookup, the counter
// that does not reissue an id while the scene stays loaded (a load puts it back), the scene
// file's Id and NextEntityId keys and how they are refused, the loader's minting rule, the
// rule for an IdComponent a game put on an entity by hand and the writer that agrees with the
// loader, the snapshot, undo and Play/Stop round trips that must carry the counter, and a
// spawn that reserves its id before the entity exists. The hash seeding is test_determinism's,
// the EntityRef field is test_componentfields', the click keys are test_replay's, and the
// editor's safety net is test_undo's.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/Log.hpp"
#include "core/PlayMode.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptPluginApi.h"
#include "core/ScriptRegistry.hpp"
#include "editor/EditHistory.hpp"

#include <algorithm>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

entt::entity byTag(entt::registry& registry, const std::string& tag) {
    for (auto entity : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(entity).tag == tag) return entity;
    }
    return entt::null;
}

EntityIds::Id idOf(entt::registry& registry, const std::string& tag) {
    const entt::entity entity = byTag(registry, tag);
    return entity == entt::null ? EntityIds::kNone : EntityIds::Of(registry, entity);
}

// Made the way the engine's own creation paths make one in an in-use registry.
entt::entity make(entt::registry& registry, const std::string& tag) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, tag);
    registry.emplace<TransformComponent>(entity);
    EntityIds::AssignIfInUse(registry, entity);
    return entity;
}

bool contains(const std::string& text, const std::string& needle) {
    return text.find(needle) != std::string::npos;
}

// How many log lines in category "EntityIds" mention `needle`.
size_t logged(const std::string& needle) {
    size_t n = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.category == "EntityIds" && entry.message.find(needle) != std::string::npos) ++n;
    }
    return n;
}

const char* kVersion2Scene =
    R"({"Version": 2, "Scene": "Old", "Entities": [{"Tag": "A"}, {"Tag": "B", "Parent": 0}, {"Tag": "C"}]})";

} // namespace

static void testALoadGivesEveryEntityAnIdInFileOrderOnceTheRegistryIsInUse() {
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK_MSG(EntityIds::InUse(registry), "Attach is what puts a registry in use");

    CHECK(SceneSerializer::DeserializeFromString(registry, kVersion2Scene).ok);

    CHECK_EQ(idOf(registry, "A"), EntityIds::Id{1});
    CHECK_EQ(idOf(registry, "B"), EntityIds::Id{2});
    CHECK_EQ(idOf(registry, "C"), EntityIds::Id{3});
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{4});

    const entt::entity a = byTag(registry, "A");
    const entt::entity b = byTag(registry, "B");
    CHECK_MSG(registry.all_of<HierarchyComponent>(b) && registry.get<HierarchyComponent>(b).parent == a,
              "Parent is still an array index and still resolves");

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(contains(text, "\"Id\": 1,") && contains(text, "\"Id\": 2,") && contains(text, "\"Id\": 3,"),
              "the next save writes every entity's Id");
    CHECK_MSG(contains(text, "\"NextEntityId\": 4"), "and the counter");
    CHECK_MSG(contains(text, "\"Parent\": 0"), "Parent stays an array index");

    // The opt-in rule: a registry nobody Attached is not turned on by loading a file with no ids.
    entt::registry plain;
    CHECK(SceneSerializer::DeserializeFromString(plain, kVersion2Scene).ok);
    CHECK_MSG(!EntityIds::InUse(plain), "loading an id-less file does not put a registry in use");
    CHECK_EQ(plain.view<IdComponent>().size(), size_t{0});
    CHECK_EQ(EntityIds::NextToAllocate(plain), EntityIds::Id{1});
    const std::string plainText = SceneSerializer::SerializeToString(plain);
    CHECK_MSG(!contains(plainText, "\"Id\"") && !contains(plainText, "NextEntityId"),
              "and it saves with no Id and no NextEntityId, as it always did");
}

static void testIdsAndTheCounterSurviveSaveSnapshotUndoAndPlayStop() {
    entt::registry registry;
    EntityIds::Attach(registry);
    make(registry, "A");
    const entt::entity b = make(registry, "B");
    make(registry, "C");
    registry.destroy(b);                       // ids {1, 3}, counter 4
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{4});

    // A scene file and a snapshot, each into a registry that was never Attached: the
    // file carries ids, so the load turns the registry on and keeps them exactly.
    const std::string file = SceneSerializer::SerializeToString(registry);
    entt::registry fromFile;
    CHECK(SceneSerializer::DeserializeFromString(fromFile, file).ok);
    CHECK_EQ(idOf(fromFile, "A"), EntityIds::Id{1});
    CHECK_EQ(idOf(fromFile, "C"), EntityIds::Id{3});
    CHECK_EQ(EntityIds::NextToAllocate(fromFile), EntityIds::Id{4});
    CHECK_MSG(SceneSerializer::SerializeToString(fromFile) == file,
              "a scene with ids is text-stable across a load");

    const std::string path = "test_entityids_tmp.scene";
    CHECK(SceneSerializer::Serialize(registry, path).ok);
    entt::registry fromDisk;
    const SerializationResult loaded = SceneSerializer::Deserialize(fromDisk, path);
    std::remove(path.c_str());
    CHECK_MSG(loaded.ok, loaded.message);
    CHECK_EQ(idOf(fromDisk, "C"), EntityIds::Id{3});
    CHECK_EQ(EntityIds::NextToAllocate(fromDisk), EntityIds::Id{4});

    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
    CHECK(SceneSerializer::DeserializeFromString(registry, snapshot).ok);
    CHECK_EQ(idOf(registry, "A"), EntityIds::Id{1});
    CHECK_EQ(idOf(registry, "C"), EntityIds::Id{3});
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{4});
    CHECK_MSG(SceneSerializer::SerializeSnapshot(registry) == snapshot, "and a snapshot is stable too");

    // Undo and redo of a creation: the id goes with the entity and the counter with the step.
    EditHistory history;
    history.Reset(registry);
    make(registry, "D");
    CHECK_EQ(idOf(registry, "D"), EntityIds::Id{4});
    CHECK(history.CommitIfChanged(registry));
    CHECK(history.Undo(registry));
    CHECK_MSG(byTag(registry, "D") == entt::null, "undo removes the entity");
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{4});
    CHECK(history.Redo(registry));
    CHECK_EQ(idOf(registry, "D"), EntityIds::Id{4});
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{5});
    CHECK_MSG(!history.CommitIfChanged(registry), "and redo leaves nothing to record");

    // Play then Stop: what was spawned during Play is gone, and so is what it cost the counter.
    PlayMode play;
    CHECK(play.Play(registry).ok);
    const entt::entity spawned = make(registry, "Spawned");
    CHECK_EQ(EntityIds::Of(registry, spawned), EntityIds::Id{5});
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{6});
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(byTag(registry, "Spawned") == entt::null, "the Play-time entity is gone");
    CHECK_MSG(EntityIds::Find(registry, 5) == entt::null, "and so is its id");
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{5});
    CHECK_EQ(idOf(registry, "D"), EntityIds::Id{4});
}

static void testAnIdIsNeverReusedAndARecycledHandleDoesNotAnswerToIt() {
    entt::registry registry;
    EntityIds::Attach(registry);
    std::vector<entt::entity> made;
    for (int i = 1; i <= 5; ++i) made.push_back(make(registry, "E" + std::to_string(i)));
    CHECK_EQ(EntityIds::Of(registry, made[4]), EntityIds::Id{5});

    const entt::entity old = made[4];
    registry.destroy(old);
    CHECK_MSG(EntityIds::Find(registry, 5) == entt::null, "a destroyed entity's id finds nothing");

    const entt::entity fresh = make(registry, "Fresh");
    CHECK_MSG(entt::to_entity(fresh) == entt::to_entity(old),
              "EnTT hands the freed slot to the next entity, which is the case this guards");
    CHECK_MSG(fresh != old, "under a new version");
    CHECK_EQ(EntityIds::Of(registry, fresh), EntityIds::Id{6});
    CHECK_MSG(EntityIds::Find(registry, 5) == entt::null, "id 5 is not handed to the recycled slot");
    CHECK_MSG(EntityIds::Find(registry, 6) == fresh, "the new id finds the new entity");
    CHECK_MSG(EntityIds::Of(registry, old) == EntityIds::kNone,
              "and the stale handle answers to nothing, not to the new entity's id");

    // The lookup's own entry for a destroyed entity's id is gone, which Find cannot show: it
    // re-validates the handle, so a stale entry answers null all the same. AssignExact trusts
    // the map, so it is what shows whether the eraser ran. A destroyed id is free to be
    // handed back (the way an undo of a deletion restores an entity under its own id); an id
    // a live entity holds is not.
    const entt::entity restored = registry.create();
    CHECK_MSG(EntityIds::AssignExact(registry, restored, 5),
              "destroying an entity frees its id in the lookup, so the same id can be given again");
    CHECK_MSG(EntityIds::Find(registry, 5) == restored, "and finds the entity that now holds it");
    const entt::entity rival = registry.create();
    CHECK_MSG(!EntityIds::AssignExact(registry, rival, 5), "while an id a live entity holds stays taken");
    CHECK_MSG(!EntityIds::AssignExact(registry, rival, 6), "(the recycled slot's id too)");
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{7});
}

static void testClearEmptiesTheLookupAndTheLoaderResetsTheCounter() {
    entt::registry registry;
    EntityIds::Attach(registry);
    for (int i = 0; i < 3; ++i) make(registry, "E" + std::to_string(i));
    CHECK(EntityIds::Find(registry, 2) != entt::null);

    registry.clear();
    for (EntityIds::Id id = 1; id <= 3; ++id) {
        CHECK_MSG(EntityIds::Find(registry, id) == entt::null, "clear() leaves no entity to find");
    }
    // Find re-validates the handle, so it answers null whether or not the lookup was told. What
    // shows that EnTT fired on_destroy for every element of the clear is the map itself: each of
    // the three ids is free to be given again, to a fresh entity, which a stale entry would
    // refuse. That is what pins the EnTT behaviour against an upgrade.
    for (EntityIds::Id id = 1; id <= 3; ++id) {
        const entt::entity again = registry.create();
        CHECK_MSG(EntityIds::AssignExact(registry, again, id),
                  "clear() destroys every entity, and the lookup is told (EnTT fires on_destroy for each)");
        CHECK_MSG(EntityIds::Find(registry, id) == again, "and the id finds the entity that now holds it");
    }
    registry.clear();
    CHECK_MSG(EntityIds::InUse(registry), "a clear leaves the registry in use");
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{4});   // ids are never reused, clear or not

    // The counter comes from the FILE on a load, not from whatever the previous scene reached.
    for (int i = 0; i < 20; ++i) make(registry, "Churn");
    CHECK(EntityIds::NextToAllocate(registry) > EntityIds::Id{20});
    const char* text = R"({"Version": 3, "NextEntityId": 7, "Entities": [{"Tag": "X", "Id": 2}]})";
    CHECK(SceneSerializer::DeserializeFromString(registry, text).ok);
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{7});
    CHECK_EQ(idOf(registry, "X"), EntityIds::Id{2});
    CHECK_MSG(EntityIds::Find(registry, 5) == entt::null, "nothing of the previous scene is left in the lookup");
    const entt::entity next = make(registry, "Next");
    CHECK_EQ(EntityIds::Of(registry, next), EntityIds::Id{7});

    // A file whose counter is behind its own highest id is read as one past that id, not trusted.
    const char* behind = R"({"Version": 3, "NextEntityId": 3, "Entities": [{"Tag": "X", "Id": 9}]})";
    CHECK(SceneSerializer::DeserializeFromString(registry, behind).ok);
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{10});
}

static void testADuplicateZeroOrHugeIdOrABadNextEntityIdRefusesTheLoadAndTouchesNothing() {
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(SceneSerializer::DeserializeFromString(registry, kVersion2Scene).ok);
    const std::string before = SceneSerializer::SerializeToString(registry);
    const EntityIds::Id nextBefore = EntityIds::NextToAllocate(registry);

    // 9007199254740992 is 2^53, one past the last id a JSON number holds exactly.
    for (const char* bad : {"0", "-1", "1.5", "9007199254740992", "1e20", "\"7\"", "true", "null"}) {
        const std::string text = std::string(R"({"Version": 3, "Entities": [{"Tag": "Z", "Id": )") + bad + "}]}";
        const SerializationResult result = SceneSerializer::DeserializeFromString(registry, text);
        CHECK_MSG(!result.ok, std::string("an Id of ") + bad + " refuses the load");
        CHECK_MSG(contains(result.message, "untouched"), "and says the scene is left untouched");
        CHECK_MSG(SceneSerializer::SerializeToString(registry) == before,
                  std::string("an Id of ") + bad + " leaves the previous scene exactly as it was");
        CHECK_EQ(EntityIds::NextToAllocate(registry), nextBefore);
    }

    const std::string twice =
        R"({"Version": 3, "Entities": [{"Tag": "P", "Id": 4}, {"Tag": "Q", "Id": 9}, {"Tag": "R", "Id": 4}]})";
    CHECK_MSG(!SceneSerializer::DeserializeFromString(registry, twice).ok, "two entities with one Id refuse the load");
    CHECK_MSG(SceneSerializer::SerializeToString(registry) == before, "and nothing was touched");

    // 9007199254740994 is 2^53 + 2, the next double after 2^53.
    for (const char* bad : {"0", "-1", "1.5", "9007199254740994", "1e20", "\"5\"", "true", "[1]"}) {
        const std::string text = std::string(R"({"Version": 3, "NextEntityId": )") + bad +
                                 R"(, "Entities": [{"Tag": "Z"}]})";
        const SerializationResult result = SceneSerializer::DeserializeFromString(registry, text);
        CHECK_MSG(!result.ok, std::string("a NextEntityId of ") + bad + " refuses the load");
        CHECK_MSG(SceneSerializer::SerializeToString(registry) == before,
                  std::string("a NextEntityId of ") + bad + " touches nothing");
    }

    // Absent is fine, and 2^53 itself is what a file holding the last id writes.
    CHECK_MSG(SceneSerializer::DeserializeFromString(registry, R"({"Version": 3, "Entities": [{"Tag": "Z"}]})").ok,
              "an absent NextEntityId loads");
    const std::string last = R"({"Version": 3, "NextEntityId": 9007199254740992, "Entities": [{"Tag": "Z"}]})";
    const SerializationResult accepted = SceneSerializer::DeserializeFromString(registry, last);
    CHECK_MSG(accepted.ok, "a NextEntityId of exactly 2^53 loads: " + accepted.message);
}

static void testTheLastIdIsUsableAndTheNextAssignReturnsNone() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity last = registry.create();
    registry.emplace<TagComponent>(last, "Last");
    CHECK_MSG(EntityIds::AssignExact(registry, last, EntityIds::kMax), "kMax is a usable id");
    CHECK_EQ(EntityIds::Of(registry, last), EntityIds::kMax);

    Log::Clear();
    const entt::entity after = registry.create();
    registry.emplace<TagComponent>(after, "After");
    CHECK_EQ(EntityIds::Assign(registry, after), EntityIds::kNone);
    CHECK_EQ(logged("exhausted"), size_t{1});
    CHECK_EQ(EntityIds::Assign(registry, after), EntityIds::kNone);
    CHECK_EQ(EntityIds::AssignIfInUse(registry, after), EntityIds::kNone);
    CHECK_EQ(EntityIds::Reserve(registry), EntityIds::kNone);
    CHECK_MSG(logged("exhausted") == 1, "the exhaustion is logged once, not once per call");
    CHECK_MSG(EntityIds::Of(registry, after) == EntityIds::kNone, "an entity made after the last id stays id-less");

    // The save says so, and the reload accepts what the save wrote.
    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(contains(text, "\"NextEntityId\": 9007199254740992"), "the file holds 2^53 as an exact integer");
    CHECK_MSG(contains(text, "\"Id\": 9007199254740991,"), "and the last id");
    entt::registry reloaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(reloaded, text);
    CHECK_MSG(result.ok, "the reload accepts it: " + result.message);
    CHECK_EQ(idOf(reloaded, "Last"), EntityIds::kMax);
    CHECK_EQ(idOf(reloaded, "After"), EntityIds::kNone);   // minted from 2^53, which is past kMax

    // Creating further entities leaves them id-less rather than aliasing an id.
    const entt::entity more = make(reloaded, "More");
    CHECK_MSG(EntityIds::Of(reloaded, more) == EntityIds::kNone, "no aliasing once the ids have run out");
}

static void testAssignExactRefusesWhatItShould() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity a = registry.create();
    const entt::entity b = registry.create();
    CHECK_MSG(!EntityIds::AssignExact(registry, a, 0), "zero is not an id");
    CHECK_MSG(!EntityIds::AssignExact(registry, a, EntityIds::kMax + 1), "past kMax is not an id");
    CHECK(EntityIds::AssignExact(registry, a, 40));
    CHECK_MSG(!EntityIds::AssignExact(registry, b, 40), "a taken id is refused");
    CHECK_MSG(EntityIds::AssignExact(registry, a, 40), "the same id on the same entity is a no-op");
    CHECK_MSG(!EntityIds::AssignExact(registry, a, 41), "an entity does not change identity");
    CHECK_EQ(EntityIds::Of(registry, a), EntityIds::Id{40});
    CHECK_MSG(EntityIds::NextToAllocate(registry) == 41, "the counter moves past the id it was given");
    CHECK_EQ(EntityIds::Assign(registry, b), EntityIds::Id{41});
    CHECK_MSG(EntityIds::Assign(registry, b) == 41, "Assign on an entity that has one returns it");
    CHECK_MSG(!EntityIds::AssignExact(registry, entt::null, 9), "a null handle is refused");
}

static void testAssignIfInUseIsInertInAnUnusedRegistryAndAssignAllWalksStorageOrder() {
    entt::registry plain;
    const entt::entity p = plain.create();
    CHECK_EQ(EntityIds::AssignIfInUse(plain, p), EntityIds::kNone);
    CHECK_EQ(EntityIds::Reserve(plain), EntityIds::kNone);
    CHECK_EQ(EntityIds::AssignAll(plain), size_t{0});
    CHECK_MSG(!EntityIds::InUse(plain), "none of the engine-side calls turn a registry on");
    CHECK_EQ(EntityIds::Of(plain, p), EntityIds::kNone);
    CHECK_MSG(EntityIds::Find(plain, 1) == entt::null, "Find on a registry that is not in use is null");

    // Assign, by contrast, is the explicit call: it attaches.
    CHECK_EQ(EntityIds::Assign(plain, p), EntityIds::Id{1});
    CHECK(EntityIds::InUse(plain));

    entt::registry registry;
    std::vector<entt::entity> made;
    for (int i = 0; i < 4; ++i) {
        made.push_back(registry.create());
        registry.emplace<TagComponent>(made.back(), "E" + std::to_string(i));
    }
    EntityIds::Attach(registry);
    CHECK_EQ(EntityIds::AssignAll(registry), size_t{4});
    for (int i = 0; i < 4; ++i) {
        CHECK_MSG(EntityIds::Of(registry, made[static_cast<size_t>(i)]) == static_cast<EntityIds::Id>(i + 1),
                  "ids go out in storage order, which is creation order until the first destroy");
    }
    CHECK_EQ(EntityIds::AssignAll(registry), size_t{0});

    // The half that makes the name true: after a destroy, storage order is NOT creation order.
    // Create A, B and C, destroy A: EnTT moves the last live entity (C) into A's slot, so the
    // writer, and AssignAll with it, walks C and then B. The ids it hands out depend on the
    // registry's history, which is why the header says to call it early.
    entt::registry churned;
    const entt::entity a = churned.create();
    const entt::entity b = churned.create();
    const entt::entity c = churned.create();
    EntityIds::Attach(churned);
    churned.destroy(a);
    CHECK_EQ(EntityIds::AssignAll(churned), size_t{2});
    CHECK_MSG(EntityIds::Of(churned, c) == 1 && EntityIds::Of(churned, b) == 2,
              "after a destroy the ids follow storage order (C, then B), not creation order (B, then C)");
}

static void testAReservedIdIsHonouredByAQueuedSpawn() {
    const std::string prefab = "test_entityids_tmp.prefab";
    {
        entt::registry authoring;
        const entt::entity source = authoring.create();
        authoring.emplace<TagComponent>(source, "Crate");
        authoring.emplace<TransformComponent>(source);
        CHECK(PrefabSerializer::SavePrefab(authoring, source, prefab).ok);
    }
    PrefabSerializer::ClearCache();

    // A spawn queued through the ABI, which is where the id is reserved. Called as a script calls
    // it, through the world block ScriptEngine hands out, and NOT from a scripted driver entity as
    // this case first did: since S4 an entity handed to a script (its own, in ctx->entityId) is
    // given a stable id at that moment and puts a registry that was not in use in use, so a driver
    // would take id 1 from the counter and turn the "not in use" registry on - which is S4's
    // behaviour, pinned in test_scriptabi, and not what this case is about. Every assertion below
    // is the one X2 wrote.
    static std::string s_path;
    s_path = prefab;

    auto spawnOnce = [&](entt::registry& registry) {
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
        const float at[3] = {1.0f, 2.0f, 3.0f};
        blocks.world.spawnPrefab(blocks.world.opaque, s_path.c_str(), at);
    };

    entt::registry registry;
    EntityIds::Attach(registry);
    spawnOnce(registry);
    const auto* queue = registry.ctx().find<ScriptEngine::PendingCommands>();
    CHECK_MSG(queue != nullptr && queue->spawns.size() == 1, "the script queued one spawn");
    const EntityIds::Id reserved = queue != nullptr && !queue->spawns.empty() ? queue->spawns[0].reservedId : 0;
    CHECK_MSG(reserved == 1, "the id was reserved when the spawn was queued, before the entity exists");
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{2});

    size_t spawned = 0;
    ScriptEngine::ApplyPendingCommands(registry, &spawned);
    CHECK_EQ(spawned, size_t{1});
    CHECK_MSG(idOf(registry, "Crate") == reserved, "the spawned entity is the one that was promised");
    CHECK_MSG(EntityIds::NextToAllocate(registry) == 2, "and it cost the counter nothing more");

    // A spawn that fails leaves its id burned: handed out, never reissued.
    registry.ctx().get<ScriptEngine::PendingCommands>().spawns.push_back(
        ScriptEngine::PendingCommands::Spawn{"no/such/prefab.prefab", glm::vec3(0.0f), EntityIds::Reserve(registry)});
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{3});
    ScriptEngine::ApplyPendingCommands(registry, &spawned);
    CHECK_EQ(spawned, size_t{0});
    const entt::entity later = make(registry, "Later");
    CHECK_MSG(EntityIds::Of(registry, later) == 3, "the burned id 2 is never given to anyone else");

    // Not in use: nothing is reserved and the spawned entity has no id.
    entt::registry plain;
    spawnOnce(plain);
    const auto* plainQueue = plain.ctx().find<ScriptEngine::PendingCommands>();
    CHECK_MSG(plainQueue != nullptr && plainQueue->spawns.size() == 1, "queued in a registry that is not in use");
    CHECK_MSG(plainQueue != nullptr && !plainQueue->spawns.empty() && plainQueue->spawns[0].reservedId == EntityIds::kNone,
              "Reserve returns kNone there");
    ScriptEngine::ApplyPendingCommands(plain, &spawned);
    CHECK_EQ(spawned, size_t{1});
    CHECK_EQ(idOf(plain, "Crate"), EntityIds::kNone);
    CHECK_MSG(!EntityIds::InUse(plain), "and spawning did not turn it on");

    // A reserved id that something else has taken by the time the spawn is applied: a scene was
    // loaded in between and it carries that id. The spawn is not refused and does not alias the
    // loaded entity; it gets a fresh id, the next one the (now the file's) counter holds.
    entt::registry reloaded;
    EntityIds::Attach(reloaded);
    spawnOnce(reloaded);
    const auto* waiting = reloaded.ctx().find<ScriptEngine::PendingCommands>();
    const EntityIds::Id promised = waiting != nullptr && !waiting->spawns.empty() ? waiting->spawns[0].reservedId : 0;
    CHECK_EQ(promised, EntityIds::Id{1});
    CHECK(SceneSerializer::DeserializeFromString(
              reloaded, R"({"Version": 3, "NextEntityId": 6, "Entities": [{"Tag": "Loaded", "Id": 1}, {"Tag": "Other", "Id": 5}]})").ok);
    CHECK_MSG(EntityIds::Find(reloaded, promised) == byTag(reloaded, "Loaded"), "the promised id now belongs to the loaded entity");
    size_t late = 0;
    ScriptEngine::ApplyPendingCommands(reloaded, &late);
    CHECK_EQ(late, size_t{1});
    const EntityIds::Id given = idOf(reloaded, "Crate");
    CHECK_MSG(given == 6, "the spawn takes the next id the loaded scene's counter holds");
    CHECK_MSG(given != promised && EntityIds::Of(reloaded, byTag(reloaded, "Loaded")) == 1,
              "and the loaded entity keeps the id it was promised to");
    CHECK_MSG(EntityIds::Find(reloaded, given) == byTag(reloaded, "Crate"), "the spawn is findable under it");

    PrefabSerializer::ClearCache();
    std::remove(prefab.c_str());
}

static void testAPrefabInAnInUseRegistryGetsAFreshIdAndThePrefabFileCarriesNone() {
    const std::string prefab = "test_entityids_tmp2.prefab";
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity source = make(registry, "Source");
    CHECK_EQ(EntityIds::Of(registry, source), EntityIds::Id{1});
    CHECK(PrefabSerializer::SavePrefab(registry, source, prefab).ok);

    std::string text;
    {
        std::FILE* file = std::fopen(prefab.c_str(), "rb");
        char buffer[4096];
        size_t got = 0;
        while (file != nullptr && (got = std::fread(buffer, 1, sizeof(buffer), file)) > 0) text.append(buffer, got);
        if (file != nullptr) std::fclose(file);
    }
    CHECK_MSG(!contains(text, "\"Id\""), "a prefab file carries no id");
    CHECK_MSG(contains(text, "\"Version\": 2"), "and stays at format version 2");

    PrefabSerializer::ClearCache();
    const entt::entity copy = PrefabSerializer::InstantiatePrefab(registry, prefab);
    CHECK_MSG(copy != entt::null, "the prefab instantiates");
    CHECK_EQ(EntityIds::Of(registry, copy), EntityIds::Id{2});
    CHECK_MSG(EntityIds::Of(registry, source) == 1, "the source keeps its own");

    entt::registry plain;
    const entt::entity bare = PrefabSerializer::InstantiatePrefab(plain, prefab);
    CHECK_MSG(bare != entt::null && EntityIds::Of(plain, bare) == EntityIds::kNone && !EntityIds::InUse(plain),
              "in a registry that is not in use a prefab gets no id");
    PrefabSerializer::ClearCache();
    std::remove(prefab.c_str());
}

static void testAFileWithIdsTurnsAnUnusedRegistryOnAndAnIdlessFileDoesNot() {
    const char* withIds = R"({"Version": 3, "NextEntityId": 30,
        "Entities": [{"Tag": "P", "Id": 10}, {"Tag": "Q", "Id": 20}, {"Tag": "R"}]})";
    entt::registry registry;
    CHECK_MSG(!EntityIds::InUse(registry), "never Attached");
    CHECK(SceneSerializer::DeserializeFromString(registry, withIds).ok);
    CHECK_MSG(EntityIds::InUse(registry), "a file that carries ids turns the registry on");
    CHECK_EQ(idOf(registry, "P"), EntityIds::Id{10});
    CHECK_EQ(idOf(registry, "Q"), EntityIds::Id{20});
    CHECK_MSG(idOf(registry, "R") == 30, "an entity with no Id takes the file's counter");
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{31});
    const entt::entity next = make(registry, "Next");
    CHECK_EQ(EntityIds::Of(registry, next), EntityIds::Id{31});
    CHECK_MSG(EntityIds::Find(registry, 20) == byTag(registry, "Q"), "Find answers for a loaded id");

    // A file with a counter and no ids at all also turns it on.
    entt::registry counterOnly;
    CHECK(SceneSerializer::DeserializeFromString(counterOnly,
              R"({"Version": 3, "NextEntityId": 5, "Entities": [{"Tag": "S"}]})").ok);
    CHECK(EntityIds::InUse(counterOnly));
    CHECK_EQ(idOf(counterOnly, "S"), EntityIds::Id{5});

    // The same entities with no Id keys, into a registry nobody Attached: still off.
    entt::registry idless;
    CHECK(SceneSerializer::DeserializeFromString(idless,
              R"({"Version": 3, "Entities": [{"Tag": "P"}, {"Tag": "Q"}, {"Tag": "R"}]})").ok);
    CHECK_MSG(!EntityIds::InUse(idless), "an id-less file leaves a registry that was never in use alone");
    CHECK_EQ(idOf(idless, "P"), EntityIds::kNone);

    // An in-use registry that loads a file with some ids mints the rest from past the highest.
    entt::registry mixed;
    EntityIds::Attach(mixed);
    CHECK(SceneSerializer::DeserializeFromString(mixed,
              R"({"Version": 3, "Entities": [{"Tag": "P", "Id": 50}, {"Tag": "Q"}, {"Tag": "R", "Id": 7}, {"Tag": "S"}]})").ok);
    CHECK_EQ(idOf(mixed, "P"), EntityIds::Id{50});
    CHECK_EQ(idOf(mixed, "R"), EntityIds::Id{7});
    CHECK_MSG(idOf(mixed, "Q") == 51 && idOf(mixed, "S") == 52,
              "the rest are minted in file order after every explicit id is placed");
}

static void testSceneGenerationCountsEverySuccessfulLoadAndOnlyThose() {
    entt::registry registry;
    auto generation = [&]() {
        const auto* g = registry.ctx().find<SceneGeneration>();
        return g != nullptr ? g->value : uint64_t{0};
    };
    CHECK_EQ(generation(), uint64_t{0});
    CHECK(SceneSerializer::DeserializeFromString(registry, kVersion2Scene).ok);
    CHECK_EQ(generation(), uint64_t{1});
    CHECK(!SceneSerializer::DeserializeFromString(registry, R"({"Version": 3, "Entities": [{"Id": 0}]})").ok);
    CHECK_MSG(generation() == 1, "a refused load is not a new scene");
    registry.clear();
    CHECK_MSG(generation() == 1, "and a clear is not a load");
    CHECK(SceneSerializer::DeserializeFromString(registry, kVersion2Scene).ok);
    CHECK_EQ(generation(), uint64_t{2});
    CHECK_MSG(!EntityIds::InUse(registry), "and counting loads does not put a registry in use");
}

static void testAnIdAlreadyOnAnEntityIsAdoptedAndAnUnusableOneIsReplaced() {
    // IdComponent is a public struct, so a game can put one on an entity by hand - before the
    // registry is in use or after. The allocator has to treat what is there as the entity's id
    // (index it, move the counter past it) or the next counter-issued id can be the same
    // number, and then the writer emits two entities with one Id, which the engine's own
    // loader refuses: undo, Stop and a snapshot restore would all fail on that registry.
    //
    // What is there when the registry is put in use: indexed, the counter moved past it, and
    // anything that is not an id (zero, past kMax, a repeat) left exactly as it is.
    {
        entt::registry registry;
        const entt::entity first = registry.create();   // earlier in storage order than the twin
        const entt::entity twin = registry.create();
        const entt::entity zero = registry.create();
        const entt::entity huge = registry.create();
        registry.emplace<IdComponent>(first, IdComponent{7});
        registry.emplace<IdComponent>(twin, IdComponent{7});
        registry.emplace<IdComponent>(zero, IdComponent{0});
        registry.emplace<IdComponent>(huge, IdComponent{EntityIds::kMax + 1});
        EntityIds::Attach(registry);
        CHECK_MSG(EntityIds::Find(registry, 7) == first,
                  "Attach indexes an id a game emplaced by hand; of a repeat the earlier entity in storage order keeps it");
        CHECK_MSG(EntityIds::NextToAllocate(registry) == 8, "and moves the counter past it");
        CHECK_MSG(registry.get<IdComponent>(twin).value == 7 && registry.get<IdComponent>(zero).value == 0 &&
                      registry.get<IdComponent>(huge).value == EntityIds::kMax + 1,
                  "a repeat, a zero and a value past kMax are left as they are by Attach");
        CHECK_MSG(EntityIds::Find(registry, 0) == entt::null, "zero is not indexed as an id");

        // AssignAll is where they are dealt with: the repeat, the zero and the huge value are no
        // id, so they get fresh ones in storage order, and the first holder of 7 keeps it.
        Log::Clear();
        CHECK_EQ(EntityIds::AssignAll(registry), size_t{3});
        CHECK_EQ(EntityIds::Of(registry, first), EntityIds::Id{7});
        CHECK_EQ(EntityIds::Of(registry, twin), EntityIds::Id{8});
        CHECK_EQ(EntityIds::Of(registry, zero), EntityIds::Id{9});
        CHECK_EQ(EntityIds::Of(registry, huge), EntityIds::Id{10});
        CHECK_MSG(EntityIds::Find(registry, 8) == twin && EntityIds::Find(registry, 10) == huge, "and are findable");
        CHECK_MSG(logged("IdComponent") == 1,
                  "two of the three were values somebody wrote, and they are reported once, not once each");
        CHECK_EQ(EntityIds::AssignAll(registry), size_t{0});
    }

    // Emplaced AFTER Attach, which Attach cannot have seen: Assign (and AssignIfInUse) take
    // what is there, so the counter is past it before it can hand the same number out.
    {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity x = registry.create();
        registry.emplace<IdComponent>(x, IdComponent{9});
        CHECK_EQ(EntityIds::Assign(registry, x), EntityIds::Id{9});
        CHECK_MSG(EntityIds::Find(registry, 9) == x, "the hand-made id is now in the lookup");
        CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{10});
        const entt::entity y = registry.create();
        registry.emplace<IdComponent>(y, IdComponent{20});
        CHECK_MSG(EntityIds::AssignIfInUse(registry, y) == 20, "AssignIfInUse takes it the same way");
        CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{21});
        const entt::entity fresh = make(registry, "Fresh");
        CHECK_MSG(EntityIds::Of(registry, fresh) == 21, "so the next id the counter issues is past both");

        // A value another entity holds is no id: the entity gets a fresh one, and says so once.
        Log::Clear();
        const entt::entity repeat = registry.create();
        registry.emplace<IdComponent>(repeat, IdComponent{9});
        CHECK_EQ(EntityIds::Assign(registry, repeat), EntityIds::Id{22});
        CHECK_EQ(EntityIds::Of(registry, repeat), EntityIds::Id{22});
        CHECK_MSG(EntityIds::Find(registry, 9) == x, "the first holder keeps it");
        CHECK_MSG(EntityIds::Find(registry, 22) == repeat, "and the repeat is indexed under its new one");
        const entt::entity huge = registry.create();
        registry.emplace<IdComponent>(huge, IdComponent{std::numeric_limits<uint64_t>::max()});
        CHECK_EQ(EntityIds::AssignIfInUse(registry, huge), EntityIds::Id{23});
        CHECK_MSG(logged("IdComponent") == 1, "a second repair in the same scene is not reported again");
        CHECK_MSG(SceneSerializer::DeserializeFromString(registry, SceneSerializer::SerializeSnapshot(registry)).ok,
                  "and the registry saves a file its own loader accepts");
    }

    // AssignAll places every id that is already there BEFORE it mints, wherever the holder sits
    // in storage order, so a minted id is never one a later entity in the walk already has.
    {
        entt::registry registry;
        const entt::entity idless = registry.create();      // first in storage order
        const entt::entity holder = registry.create();
        EntityIds::Attach(registry);
        registry.emplace<IdComponent>(holder, IdComponent{1});   // after Attach: not indexed yet
        CHECK_EQ(EntityIds::AssignAll(registry), size_t{1});
        CHECK_MSG(EntityIds::Of(registry, holder) == 1 && EntityIds::Find(registry, 1) == holder,
                  "the hand-made id is kept, though the id-less entity comes first");
        CHECK_MSG(EntityIds::Of(registry, idless) == 2, "and the id-less one takes the next after it");
    }

    // An unusable value that cannot be replaced (the ids have run out) is removed, so Of does not
    // answer with a number Find denies.
    {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity last = registry.create();
        CHECK(EntityIds::AssignExact(registry, last, EntityIds::kMax));
        const entt::entity bad = registry.create();
        registry.emplace<IdComponent>(bad, IdComponent{EntityIds::kMax});
        CHECK_EQ(EntityIds::Assign(registry, bad), EntityIds::kNone);
        CHECK_MSG(!registry.all_of<IdComponent>(bad) && EntityIds::Of(registry, bad) == EntityIds::kNone,
                  "an id somebody else holds, with none to give instead, leaves the entity with no id");
        CHECK_MSG(EntityIds::Find(registry, EntityIds::kMax) == last, "the holder is untouched");
    }
}

static void testTheWriterNeverWritesAnIdItsOwnLoaderRefuses() {
    // The loader refuses a scene with an Id above 2^53 - 1 or one that appears twice, and says
    // so for the whole file. A writer that emitted whatever IdComponent held would therefore
    // make one bad entity turn a saved scene (an undo snapshot, a Stop) into one nobody can
    // load. The writer leaves such an id out and says so; the entity is numbered afresh by the
    // load, which is the rule for an entity with no Id.
    entt::registry registry;
    EntityIds::Attach(registry);
    make(registry, "A");   // id 1, the ordinary way
    const entt::entity huge = registry.create();
    registry.emplace<TagComponent>(huge, "Huge");
    registry.emplace<IdComponent>(huge, IdComponent{std::numeric_limits<uint64_t>::max()});
    const entt::entity repeat = registry.create();
    registry.emplace<TagComponent>(repeat, "Repeat");
    registry.emplace<IdComponent>(repeat, IdComponent{1});
    const entt::entity good = registry.create();
    registry.emplace<TagComponent>(good, "Good");
    registry.emplace<IdComponent>(good, IdComponent{40});
    const entt::entity twin = registry.create();
    registry.emplace<TagComponent>(twin, "Twin");
    registry.emplace<IdComponent>(twin, IdComponent{40});

    Log::Clear();
    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(!contains(text, "18446744073709551615"), "an id past kMax is not written");
    size_t idKeys = 0;
    for (size_t at = text.find("\"Id\":"); at != std::string::npos; at = text.find("\"Id\":", at + 1)) ++idKeys;
    CHECK_MSG(idKeys == 2, "of the five entities two Ids are written: the first holder of 1, and of 40");
    CHECK_MSG(logged("without an Id") == 1, "and the writer says so once, however many it left out");

    entt::registry loaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(result.ok, "the engine's own loader accepts what its writer wrote: " + result.message);
    CHECK_EQ(idOf(loaded, "A"), EntityIds::Id{1});
    CHECK_EQ(idOf(loaded, "Good"), EntityIds::Id{40});
    // In file order, from past the highest: the entities the writer left without one.
    CHECK_EQ(idOf(loaded, "Huge"), EntityIds::Id{41});
    CHECK_EQ(idOf(loaded, "Repeat"), EntityIds::Id{42});
    CHECK_EQ(idOf(loaded, "Twin"), EntityIds::Id{43});

    // A registry that was never in use, holding only a value the loader would refuse: the file
    // is written with no Id at all and loads, where it used to be refused outright.
    entt::registry plain;
    const entt::entity lone = plain.create();
    plain.emplace<TagComponent>(lone, "Lone");
    plain.emplace<IdComponent>(lone, IdComponent{EntityIds::kMax + 1});
    const std::string plainText = SceneSerializer::SerializeSnapshot(plain);
    CHECK_MSG(!contains(plainText, "\"Id\""), "no Id is written for it");
    entt::registry plainLoaded;
    CHECK_MSG(SceneSerializer::DeserializeFromString(plainLoaded, plainText).ok, "and the file loads");
    CHECK_MSG(!EntityIds::InUse(plainLoaded), "without turning the registry on");
}

static void runTests() {
    testALoadGivesEveryEntityAnIdInFileOrderOnceTheRegistryIsInUse();
    testIdsAndTheCounterSurviveSaveSnapshotUndoAndPlayStop();
    testAnIdIsNeverReusedAndARecycledHandleDoesNotAnswerToIt();
    testClearEmptiesTheLookupAndTheLoaderResetsTheCounter();
    testADuplicateZeroOrHugeIdOrABadNextEntityIdRefusesTheLoadAndTouchesNothing();
    testTheLastIdIsUsableAndTheNextAssignReturnsNone();
    testAssignExactRefusesWhatItShould();
    testAssignIfInUseIsInertInAnUnusedRegistryAndAssignAllWalksStorageOrder();
    testAReservedIdIsHonouredByAQueuedSpawn();
    testAPrefabInAnInUseRegistryGetsAFreshIdAndThePrefabFileCarriesNone();
    testAFileWithIdsTurnsAnUnusedRegistryOnAndAnIdlessFileDoesNot();
    testSceneGenerationCountsEverySuccessfulLoadAndOnlyThose();
    testAnIdAlreadyOnAnEntityIsAdoptedAndAnUnusableOneIsReplaced();
    testTheWriterNeverWritesAnIdItsOwnLoaderRefuses();
}

TEST_MAIN("test_entityids", 150)

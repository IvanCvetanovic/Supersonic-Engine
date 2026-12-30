// Names, groups and the order lookups answer in (card S6).
//
// Scripts and native layers could not find an entity by name or by group: the only identity was
// TagComponent, a display string, and a game that wanted "every enemy" scanned the registry itself
// (Magic Portals does, in four places) in an order that depends on how the registry was built. What
// this suite holds:
//
//  - GroupsComponent: sorted and unique in every mutator, written only when non-empty, NORMALISED
//    again by the reader (a hand-edited or merged scene with 'b', 'a', 'b' must not break the
//    invariant the hash fold and the lookup rely on), carried by a prefab and a duplicate (they share
//    the codec's Write), and kept by save, snapshot, undo and Play/Stop.
//  - EntityLookup: FindByName, FindAllByName, FindInGroup and InGroup, in a CANONICAL order - the
//    entity's stable id when it has one - so a live world and the same world restored from a
//    snapshot answer with the same list; and the one case where they cannot, an entity with no id,
//    which is documented by a test rather than by a promise.
//  - There is no index: a name assigned straight to TagComponent::tag is found at once.
//  - The ABI's lookup block: tokens in, tokens out, a stale token names nothing, a name is cut on a
//    character boundary, and a script's group change is QUEUED to the tick boundary and applied in
//    an order that does not depend on which script ran first - including a tick whose only change
//    is a group change, which PendingCommands::Empty() once could not have seen.
//  - The hash: a group is state (a script reads it next tick), an entity with none hashes as before.
//
// The event queue is test_events'.

#include "TestHarness.hpp"

#include "core/ComponentCodec.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityLookup.hpp"
#include "core/Json.hpp"
#include "core/Log.hpp"
#include "core/PlayMode.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptPluginApi.h"
#include "core/ScriptRegistry.hpp"
#include "core/StateHash.hpp"
#include "editor/EditHistory.hpp"

#include <algorithm>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

entt::entity makeNamed(entt::registry& registry, const std::string& name, float marker = 0.0f) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, name);
    registry.emplace<TransformComponent>(entity).position = glm::vec3(marker, 0.0f, 0.0f);
    return entity;
}

// The ids of a list of entities, in the list's order: what two registries can be compared by,
// since their handles are not comparable.
std::vector<EntityIds::Id> idsOf(const entt::registry& registry, const std::vector<entt::entity>& entities) {
    std::vector<EntityIds::Id> ids;
    for (const entt::entity entity : entities) ids.push_back(EntityIds::Of(registry, entity));
    return ids;
}

// The marker each entity carries in its x position, in the list's order: how an id-less entity is
// told apart across two registries.
std::vector<float> markersOf(const entt::registry& registry, const std::vector<entt::entity>& entities) {
    std::vector<float> markers;
    for (const entt::entity entity : entities) markers.push_back(registry.get<TransformComponent>(entity).position.x);
    return markers;
}

std::vector<std::string> groupsOf(const entt::registry& registry, entt::entity entity) {
    const auto* groups = registry.try_get<GroupsComponent>(entity);
    return groups != nullptr ? groups->names : std::vector<std::string>{};
}

bool contains(const std::string& text, const std::string& needle) {
    return text.find(needle) != std::string::npos;
}

entt::entity byName(entt::registry& registry, const std::string& name) {
    return EntityLookup::FindByName(registry, name);
}

} // namespace

// --- EntityLookup ----------------------------------------------------------------------

static void testFindByNameReturnsTheLowestIdAmongDuplicates() {
    entt::registry registry;
    EntityIds::Attach(registry);

    // An entity with no id, created FIRST so that its EnTT index is the lowest of all: if the order
    // were by index it would come first, and it must come last.
    const entt::entity bare = makeNamed(registry, "door", 100.0f);
    const entt::entity bareTwo = makeNamed(registry, "door", 101.0f);

    // Three named 'door', created in a shuffled order with ids 9, 3 and 5.
    const entt::entity nine = makeNamed(registry, "door", 9.0f);
    const entt::entity three = makeNamed(registry, "door", 3.0f);
    const entt::entity five = makeNamed(registry, "door", 5.0f);
    CHECK(EntityIds::AssignExact(registry, nine, 9));
    CHECK(EntityIds::AssignExact(registry, three, 3));
    CHECK(EntityIds::AssignExact(registry, five, 5));
    CHECK_MSG(EntityIds::Of(registry, bare) == EntityIds::kNone && EntityIds::Of(registry, bareTwo) == EntityIds::kNone,
              "the premise: two of the five hold no id");

    CHECK_MSG(EntityLookup::FindByName(registry, "door") == three, "FindByName answers the lowest id, 3");

    std::vector<entt::entity> all;
    CHECK_EQ(EntityLookup::FindAllByName(registry, "door", all), size_t{5});
    CHECK_MSG(all.size() == 5 && all[0] == three && all[1] == five && all[2] == nine,
              "FindAllByName lists 3, 5, 9");
    CHECK_MSG(all.size() == 5 && all[3] == bare && all[4] == bareTwo,
              "and the entities with no id after every one that has one, by EnTT index");

    // Nothing by that name: null and zero, and the out vector is emptied.
    CHECK(EntityLookup::FindByName(registry, "window") == entt::null);
    all.push_back(three);
    CHECK_EQ(EntityLookup::FindAllByName(registry, "window", all), size_t{0});
    CHECK_MSG(all.empty(), "FindAllByName empties the vector it is handed, so a stale answer cannot survive a miss");

    // The name is compared exactly: case, and a prefix, are different names.
    CHECK(EntityLookup::FindByName(registry, "Door") == entt::null);
    CHECK(EntityLookup::FindByName(registry, "doo") == entt::null);
    CHECK(EntityLookup::FindByName(registry, "") == entt::null);
}

static void testALiveWorldAndItsRestoredCopyAnswerTheSameWhenEveryEntityHasAnId() {
    entt::registry live;
    EntityIds::Attach(live);

    // Churn, so the EnTT indices are recycled and the live world's slots differ from a fresh load's.
    std::vector<entt::entity> made;
    for (int i = 0; i < 6; ++i) {
        const entt::entity entity = makeNamed(live, i % 2 == 0 ? "crate" : "barrel", static_cast<float>(i));
        EntityIds::Assign(live, entity);
        made.push_back(entity);
    }
    live.destroy(made[1]);
    live.destroy(made[2]);
    for (int i = 6; i < 9; ++i) {
        const entt::entity entity = makeNamed(live, i % 2 == 0 ? "crate" : "barrel", static_cast<float>(i));
        EntityIds::Assign(live, entity);
        made.push_back(entity);
    }
    EntityLookup::AddToGroup(live, made[0], "red");
    EntityLookup::AddToGroup(live, made[8], "red");
    EntityLookup::AddToGroup(live, made[3], "red");
    EntityLookup::AddToGroup(live, made[7], "blue");

    entt::registry restored;
    const SerializationResult result = SceneSerializer::DeserializeFromString(restored, SceneSerializer::SerializeSnapshot(live));
    CHECK(result.ok);

    // The premise this case rests on: the two registries do not hold the entities at the same
    // indices, so an order by index would differ.
    bool someIndexDiffers = false;
    for (const entt::entity entity : live.view<TagComponent>()) {
        const entt::entity other = EntityIds::Find(restored, EntityIds::Of(live, entity));
        if (other != entt::null && entt::to_entity(other) != entt::to_entity(entity)) someIndexDiffers = true;
    }
    CHECK_MSG(someIndexDiffers, "the premise: the restored world holds some entity at another index");

    for (const char* name : {"crate", "barrel", "none"}) {
        std::vector<entt::entity> a, b;
        EntityLookup::FindAllByName(live, name, a);
        EntityLookup::FindAllByName(restored, name, b);
        CHECK_MSG(idsOf(live, a) == idsOf(restored, b), std::string("FindAllByName('") + name + "') is the same list of ids in both worlds");
        CHECK_MSG(EntityIds::Of(live, EntityLookup::FindByName(live, name)) ==
                      EntityIds::Of(restored, EntityLookup::FindByName(restored, name)),
                  std::string("and so is FindByName('") + name + "')");
    }
    for (const char* group : {"red", "blue", "green"}) {
        std::vector<entt::entity> a, b;
        EntityLookup::FindInGroup(live, group, a);
        EntityLookup::FindInGroup(restored, group, b);
        CHECK_MSG(idsOf(live, a) == idsOf(restored, b), std::string("FindInGroup('") + group + "') is the same list of ids in both worlds");
    }
    std::vector<entt::entity> reds;
    EntityLookup::FindInGroup(live, "red", reds);
    CHECK_MSG(reds.size() == 3, "the premise: three are red");
    const std::vector<EntityIds::Id> redIds = idsOf(live, reds);
    CHECK_MSG(std::is_sorted(redIds.begin(), redIds.end()), "and they come in ascending id order");
}

static void testTheOrderOfAnIdLessTailDependsOnTheRegistrysHistory() {
    // The limit, written down as a test. An entity with no id has only its EnTT index to be ordered
    // by, and an index is a slot: A, B, C, destroy B, create D and the live indices are A0 D1 C2,
    // while the same world written out and read into a fresh registry comes back as A0 C1 D2. So
    // two worlds that hold the same entities list the id-less ones in different orders. The header
    // says so; this holds it to what it says. (Every entity having an id is the cure, above.)
    entt::registry live;
    const entt::entity a = makeNamed(live, "x", 1.0f);
    const entt::entity b = makeNamed(live, "x", 2.0f);
    const entt::entity c = makeNamed(live, "x", 3.0f);
    (void)a; (void)c;
    live.destroy(b);
    (void)makeNamed(live, "x", 4.0f);

    entt::registry restored;
    CHECK(SceneSerializer::DeserializeFromString(restored, SceneSerializer::SerializeSnapshot(live)).ok);
    CHECK_MSG(!EntityIds::InUse(live) && !EntityIds::InUse(restored), "neither registry is in use: no entity has an id");

    std::vector<entt::entity> inLive, inRestored;
    EntityLookup::FindAllByName(live, "x", inLive);
    EntityLookup::FindAllByName(restored, "x", inRestored);
    const std::vector<float> liveOrder = markersOf(live, inLive);
    const std::vector<float> restoredOrder = markersOf(restored, inRestored);
    CHECK_MSG(liveOrder == std::vector<float>({1.0f, 4.0f, 3.0f}),
              "live, by index: A (0), the newcomer in B's old slot (1), C (2)");
    CHECK_MSG(restoredOrder == std::vector<float>({1.0f, 3.0f, 4.0f}),
              "restored, by index: A, C, the newcomer - the same entities, another order");
    CHECK_MSG(liveOrder != restoredOrder, "so an id-less tail is NOT canonical, which is what the header says");
}

static void testARenameThatBypassesEverySignalIsStillFound() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity entity = makeNamed(registry, "old");
    EntityIds::Assign(registry, entity);

    CHECK(EntityLookup::FindByName(registry, "old") == entity);

    // The engine mutates components through references, so no on_update signal fires, and a game
    // assigns the string directly: an index kept beside the registry would go stale without a sound.
    registry.get<TagComponent>(entity).tag = "x";
    CHECK_MSG(EntityLookup::FindByName(registry, "x") == entity, "the new name is found at once");
    CHECK_MSG(EntityLookup::FindByName(registry, "old") == entt::null, "and the old one is gone");

    registry.get<TagComponent>(entity).tag.clear();
    CHECK_MSG(EntityLookup::FindByName(registry, "x") == entt::null && EntityLookup::FindByName(registry, "") == entt::null,
              "an empty tag is no name: it matches nothing, not even an empty query");
}

// --- GroupsComponent -------------------------------------------------------------------

static void testTheMutatorsKeepGroupsSortedUniqueAndNonEmpty() {
    entt::registry registry;
    const entt::entity entity = makeNamed(registry, "e");

    EntityLookup::AddToGroup(registry, entity, "pear");
    EntityLookup::AddToGroup(registry, entity, "apple");
    EntityLookup::AddToGroup(registry, entity, "pear");
    EntityLookup::AddToGroup(registry, entity, "fig");
    EntityLookup::AddToGroup(registry, entity, "");
    CHECK_MSG(groupsOf(registry, entity) == std::vector<std::string>({"apple", "fig", "pear"}),
              "any order and any repeats come out sorted and unique, and the empty name is no group");
    CHECK(EntityLookup::InGroup(registry, entity, "fig"));
    CHECK(!EntityLookup::InGroup(registry, entity, "Fig"));
    CHECK(!EntityLookup::InGroup(registry, entity, ""));

    EntityLookup::RemoveFromGroup(registry, entity, "nothing");
    EntityLookup::RemoveFromGroup(registry, entity, "fig");
    CHECK(groupsOf(registry, entity) == std::vector<std::string>({"apple", "pear"}));

    // The last one out takes the component with it, so "no groups" has one spelling.
    EntityLookup::RemoveFromGroup(registry, entity, "apple");
    EntityLookup::RemoveFromGroup(registry, entity, "pear");
    CHECK_MSG(!registry.all_of<GroupsComponent>(entity), "an entity with no groups has no GroupsComponent");

    // An entity that is not there is not a crash.
    const entt::entity gone = registry.create();
    registry.destroy(gone);
    EntityLookup::AddToGroup(registry, gone, "g");
    EntityLookup::AddToGroup(registry, entt::null, "g");
    EntityLookup::RemoveFromGroup(registry, gone, "g");
    EntityLookup::RemoveFromGroup(registry, entt::null, "g");
    CHECK(!EntityLookup::InGroup(registry, gone, "g"));
    CHECK(!EntityLookup::InGroup(registry, entt::null, "g"));
    // InGroup has a guard of its own, so the two checks above would pass even if AddToGroup had made a
    // GroupsComponent for a handle that is not there: in a build without EnTT's assertions that is an
    // entry for a dead entity in the pool, which the next view over groups walks. Count what is held.
    size_t held = 0;
    for (const entt::entity holder : registry.view<GroupsComponent>()) {
        (void)holder;
        ++held;
    }
    CHECK_MSG(held == 0, "a dead or null handle was given no GroupsComponent: the pool holds nothing");
}

static void testGroupsRoundTripSortedAndUniqueThroughSaveAndUndo() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity grouped = makeNamed(registry, "grouped");
    const entt::entity plain = makeNamed(registry, "plain");
    EntityIds::Assign(registry, grouped);
    EntityIds::Assign(registry, plain);

    // No groups anywhere: no key in the file, so a world that never uses them writes what it always did.
    CHECK_MSG(!contains(SceneSerializer::SerializeToString(registry), "Groups"), "no group, no 'Groups' key");

    EntityLookup::AddToGroup(registry, grouped, "zeta");
    EntityLookup::AddToGroup(registry, grouped, "alpha");
    EntityLookup::AddToGroup(registry, grouped, "zeta");
    const std::vector<std::string> expected = {"alpha", "zeta"};
    CHECK(groupsOf(registry, grouped) == expected);

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(contains(text, "\"Groups\": [\"alpha\", \"zeta\"]"), "written sorted: " + text);
    {
        // Only the entity that has some carries the key.
        size_t keys = 0;
        for (size_t at = text.find("\"Groups\""); at != std::string::npos; at = text.find("\"Groups\"", at + 1)) ++keys;
        CHECK_EQ(keys, size_t{1});
    }

    // A file, a string, and a snapshot all bring them back.
    const std::string path = "test_lookup_tmp.scene";
    CHECK(SceneSerializer::Serialize(registry, path).ok);
    entt::registry fromFile;
    CHECK(SceneSerializer::Deserialize(fromFile, path).ok);
    std::remove(path.c_str());
    entt::registry fromString;
    CHECK(SceneSerializer::DeserializeFromString(fromString, text).ok);
    entt::registry fromSnapshot;
    CHECK(SceneSerializer::DeserializeFromString(fromSnapshot, SceneSerializer::SerializeSnapshot(registry)).ok);
    for (entt::registry* world : {&fromFile, &fromString, &fromSnapshot}) {
        const entt::entity found = byName(*world, "grouped");
        CHECK_MSG(found != entt::null && groupsOf(*world, found) == expected, "the groups survive a save and a load");
        const entt::entity other = byName(*world, "plain");
        CHECK_MSG(other != entt::null && !world->all_of<GroupsComponent>(other), "and an entity with none still has none");
    }

    // The editor's undo: a group change is a step, and undo and redo carry it.
    EditHistory history;
    history.Reset(registry);
    EntityLookup::AddToGroup(registry, plain, "late");
    CHECK_MSG(history.CommitIfChanged(registry), "adding a group is an edit the history sees");
    CHECK(history.Undo(registry));
    CHECK_MSG(groupsOf(registry, byName(registry, "plain")).empty(), "undo takes it off again");
    CHECK_MSG(groupsOf(registry, byName(registry, "grouped")) == expected, "and leaves the other entity's groups alone");
    CHECK(history.Redo(registry));
    CHECK_MSG(groupsOf(registry, byName(registry, "plain")) == std::vector<std::string>({"late"}), "redo puts it back");

    // Play and Stop: the groups the world had at Play are the ones it has after Stop, whatever Play did.
    PlayMode play;
    CHECK(play.Play(registry).ok);
    EntityLookup::AddToGroup(registry, byName(registry, "plain"), "during-play");
    EntityLookup::RemoveFromGroup(registry, byName(registry, "grouped"), "alpha");
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(groupsOf(registry, byName(registry, "plain")) == std::vector<std::string>({"late"}) &&
                  groupsOf(registry, byName(registry, "grouped")) == expected,
              "Play and Stop restore the groups the scene had");

    // A prefab: the same Write the scene uses, so the groups travel with it, and the file stays at the
    // prefab version the older readers accept (an additive optional key).
    const std::string prefab = "test_lookup_tmp.prefab";
    const entt::entity source = byName(registry, "grouped");
    CHECK(PrefabSerializer::SavePrefab(registry, source, prefab).ok);
    PrefabSerializer::ClearCache();
    const entt::entity spawned = PrefabSerializer::InstantiatePrefab(registry, prefab);
    CHECK_MSG(spawned != entt::null && spawned != source && groupsOf(registry, spawned) == expected,
              "a prefab instance carries the groups");
    PrefabSerializer::ClearCache();
    std::remove(prefab.c_str());

    // The editor's duplicate is exactly this: Write into text, parse, create, Read (EditorLayer::
    // duplicateEntity; no suite can construct the layer, so the sequence is repeated here).
    std::ostringstream out;
    out << "{\n";
    ComponentCodec::Write(registry, source, out, "  ");
    out << "}\n";
    Json::Value node;
    std::string error;
    CHECK(Json::Parse(out.str(), node, error));
    const entt::entity copy = registry.create();
    ComponentCodec::Read(registry, copy, node);
    CHECK_MSG(groupsOf(registry, copy) == expected, "a duplicate carries the groups");
}

static void testAHandEditedSceneWithUnsortedOrRepeatedGroupsLoadsNormalised() {
    const auto scene = [](const std::string& groups) {
        return std::string(R"({"Version": 2, "Scene": "Hand", "Entities": [{"Tag": "E", )") + groups +
               R"(, "Transform": {"Position": [1, 2, 3], "Rotation": [0, 0, 0], "Scale": [1, 1, 1]}}]})";
    };

    entt::registry messy;
    CHECK(SceneSerializer::DeserializeFromString(messy, scene(R"("Groups": ["b", "a", "b"])")).ok);
    CHECK_MSG(groupsOf(messy, byName(messy, "E")) == std::vector<std::string>({"a", "b"}),
              "'b', 'a', 'b' loads as 'a', 'b'");

    entt::registry tidy;
    CHECK(SceneSerializer::DeserializeFromString(tidy, scene(R"("Groups": ["a", "b"])")).ok);
    CHECK_MSG(StateHash::Compute(messy) == StateHash::Compute(tidy),
              "and the state hash of that load equals the hash of the same scene written sorted");

    // What a reader must not trust: non-strings, empty names, a value that is not a list.
    entt::registry odd;
    CHECK(SceneSerializer::DeserializeFromString(odd, scene(R"("Groups": ["", 5, null, "a", true, "a"])")).ok);
    CHECK_MSG(groupsOf(odd, byName(odd, "E")) == std::vector<std::string>({"a"}), "an empty name and a non-string are dropped");
    entt::registry notAList;
    CHECK(SceneSerializer::DeserializeFromString(notAList, scene(R"("Groups": "a")")).ok);
    CHECK_MSG(!notAList.all_of<GroupsComponent>(byName(notAList, "E")), "a value that is not a list is no groups");
    entt::registry empty;
    CHECK(SceneSerializer::DeserializeFromString(empty, scene(R"("Groups": [])")).ok);
    CHECK_MSG(!empty.all_of<GroupsComponent>(byName(empty, "E")), "an empty list is no component");

    // And what the engine then writes is the canonical form.
    CHECK_MSG(contains(SceneSerializer::SerializeToString(messy), "\"Groups\": [\"a\", \"b\"]"), "re-saved sorted and unique");

    // A name that needs escaping survives.
    entt::registry quoted;
    // Named outside the CHECK: MSVC's traditional preprocessor mis-reads a raw string that holds a backslash-quote inside a macro argument.
    const std::string escapedNames = R"("Groups": ["say \"hi\"", "tab\there", "café"])";
    CHECK(SceneSerializer::DeserializeFromString(quoted, scene(escapedNames)).ok);
    const std::vector<std::string> before = groupsOf(quoted, byName(quoted, "E"));
    CHECK_EQ(before.size(), size_t{3});
    entt::registry again;
    CHECK(SceneSerializer::DeserializeFromString(again, SceneSerializer::SerializeToString(quoted)).ok);
    CHECK_MSG(groupsOf(again, byName(again, "E")) == before, "a quote, a tab and a non-ASCII letter in a group name round-trip");
}

static void testGroupsMoveTheHashAndAWorldWithoutThemHashesAsBefore() {
    entt::registry plain;
    EntityIds::Attach(plain);
    const entt::entity a = makeNamed(plain, "a");
    EntityIds::Assign(plain, a);
    const uint64_t without = StateHash::Compute(plain);

    entt::registry grouped;
    EntityIds::Attach(grouped);
    const entt::entity b = makeNamed(grouped, "a");
    EntityIds::Assign(grouped, b);
    CHECK_MSG(StateHash::Compute(grouped) == without, "the premise: the same world hashes the same");
    CHECK_MSG(!grouped.all_of<GroupsComponent>(b), "and a registry with no GroupsComponent hashes exactly as before");

    EntityLookup::AddToGroup(grouped, b, "enemies");
    const uint64_t withOne = StateHash::Compute(grouped);
    CHECK_MSG(withOne != without, "adding an entity to a group changes the hash: a script reads it next tick");

    EntityLookup::AddToGroup(grouped, b, "bosses");
    CHECK_MSG(StateHash::Compute(grouped) != withOne, "a second group moves it again");

    // Insertion order is not state: the names are sorted, so the same set built the other way round is the same hash.
    entt::registry reversed;
    EntityIds::Attach(reversed);
    const entt::entity c = makeNamed(reversed, "a");
    EntityIds::Assign(reversed, c);
    EntityLookup::AddToGroup(reversed, c, "bosses");
    EntityLookup::AddToGroup(reversed, c, "enemies");
    CHECK_MSG(StateHash::Compute(reversed) == StateHash::Compute(grouped), "the order the groups were added in is not state");

    // Which group is state, and which entity has it: two entities swapping groups is another world.
    entt::registry two;
    EntityIds::Attach(two);
    const entt::entity first = makeNamed(two, "first");
    const entt::entity second = makeNamed(two, "second");
    EntityIds::Assign(two, first);
    EntityIds::Assign(two, second);
    EntityLookup::AddToGroup(two, first, "x");
    const uint64_t firstHasX = StateHash::Compute(two);
    EntityLookup::RemoveFromGroup(two, first, "x");
    EntityLookup::AddToGroup(two, second, "x");
    CHECK_MSG(StateHash::Compute(two) != firstHasX, "the same group on the other entity is a different state");

    // And the name is not state. TagComponent stays out of the hash (the header says why).
    entt::registry renamed;
    EntityIds::Attach(renamed);
    const entt::entity d = makeNamed(renamed, "another name");
    EntityIds::Assign(renamed, d);
    CHECK_MSG(StateHash::Compute(renamed) == without, "TagComponent is not in the hash, and still is not");
}

// --- the ABI's lookup block --------------------------------------------------------------

namespace {

SupersonicEntity g_subject = 0;                  // the entity the probes act on
std::vector<int> g_ranOrder;                      // which probe ran, in the order they ran
std::vector<int> g_sawInGroup;                    // what isInGroup answered, per reading
const char* g_group = "team";

void adderScript(SupersonicScriptContext* ctx) {
    g_ranOrder.push_back(1);
    ctx->lookup->addToGroup(ctx->lookup->opaque, g_subject, g_group);
}
void removerScript(SupersonicScriptContext* ctx) {
    g_ranOrder.push_back(2);
    ctx->lookup->removeFromGroup(ctx->lookup->opaque, g_subject, g_group);
}
void readerScript(SupersonicScriptContext* ctx) {
    g_ranOrder.push_back(3);
    g_sawInGroup.push_back(ctx->lookup->isInGroup(ctx->lookup->opaque, g_subject, g_group));
}

void registerProbes() {
    auto& scripts = ScriptRegistry::Get();
    scripts.Register("LookupAdder", &adderScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("LookupRemover", &removerScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("LookupReader", &readerScript, ScriptRegistry::Origin::Plugin);
}
void forgetProbes() { ScriptRegistry::Get().UnregisterPluginScripts(); }

entt::entity addScript(entt::registry& registry, const char* script) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<ScriptComponent>(entity).scriptName = script;
    return entity;
}

// One tick as the app runs it: the script pass, then what the scripts queued.
void tick(entt::registry& registry) {
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    ScriptEngine::ApplyPendingCommands(registry);
}

} // namespace

static void testAScriptsGroupChangeLandsAtTheTickBoundaryForEveryScript() {
    registerProbes();

    // The same two scripts, created in each order, so the ScriptComponent pool - which is the order
    // the scripts run in, and depends on how components were added - is the other way round.
    std::vector<std::vector<int>> runOrders;
    std::vector<std::vector<int>> readings;
    for (const bool adderFirst : {true, false}) {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity subject = makeNamed(registry, "subject");
        g_subject = ScriptEngine::TokenOf(registry, subject);
        if (adderFirst) { addScript(registry, "LookupAdder"); addScript(registry, "LookupReader"); }
        else            { addScript(registry, "LookupReader"); addScript(registry, "LookupAdder"); }

        g_ranOrder.clear();
        g_sawInGroup.clear();
        tick(registry);
        const std::vector<int> firstTick = g_sawInGroup;
        const std::vector<int> firstOrder = g_ranOrder;
        CHECK_MSG(EntityLookup::InGroup(registry, subject, "team"), "the add is applied at the tick boundary");

        g_ranOrder.clear();
        g_sawInGroup.clear();
        tick(registry);
        runOrders.push_back(firstOrder);
        readings.push_back(firstTick);
        readings.push_back(g_sawInGroup);
        CHECK_MSG(firstTick == std::vector<int>({0}), "in the tick it was queued, the reader sees false, whichever ran first");
        CHECK_MSG(g_sawInGroup == std::vector<int>({1}), "in the next tick it sees true");
    }
    CHECK_MSG(runOrders[0] != runOrders[1], "the premise: the two registries ran the scripts in different orders");
    CHECK_MSG(readings[0] == readings[2] && readings[1] == readings[3], "and the readings are the same in both");

    // An add and a remove of the same name on one entity, from two scripts, in either order: the same
    // final state (the remove wins, which is a rule and not an accident of order).
    std::vector<std::vector<std::string>> finals;
    std::vector<std::vector<int>> orders;
    for (const bool adderFirst : {true, false}) {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity subject = makeNamed(registry, "subject");
        g_subject = ScriptEngine::TokenOf(registry, subject);
        if (adderFirst) { addScript(registry, "LookupAdder"); addScript(registry, "LookupRemover"); }
        else            { addScript(registry, "LookupRemover"); addScript(registry, "LookupAdder"); }
        g_ranOrder.clear();
        tick(registry);
        orders.push_back(g_ranOrder);
        finals.push_back(groupsOf(registry, subject));
        // And again with the name already present: an add that did nothing and a remove that did.
        EntityLookup::AddToGroup(registry, subject, "team");
        tick(registry);
        finals.push_back(groupsOf(registry, subject));
    }
    CHECK_MSG(orders[0] != orders[1], "the premise: the scripts ran in different orders");
    CHECK_MSG(finals[0] == finals[2] && finals[1] == finals[3], "an add and a remove of one name end the same in either order");
    CHECK_MSG(finals[0].empty() && finals[1].empty(), "with the remove winning");

    // Different names commute: two adds of different names land together.
    {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity subject = makeNamed(registry, "subject");
        g_subject = ScriptEngine::TokenOf(registry, subject);
        addScript(registry, "LookupAdder");
        g_group = "one";
        tick(registry);
        g_group = "two";
        tick(registry);
        g_group = "team";
        CHECK(groupsOf(registry, subject) == std::vector<std::string>({"one", "two"}));
    }
    forgetProbes();
}

static void testATickWhoseOnlyChangeIsAGroupOpIsApplied() {
    registerProbes();
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity subject = makeNamed(registry, "subject");
    g_subject = ScriptEngine::TokenOf(registry, subject);
    addScript(registry, "LookupAdder");

    // Run the script pass only, so the queue can be looked at before it is applied.
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    auto* queue = registry.ctx().find<ScriptEngine::PendingCommands>();
    CHECK_MSG(queue != nullptr && queue->spawns.empty() && queue->destroys.empty() && queue->positionOps.empty(),
              "the premise: no spawn, no destroy, no position - nothing but a group op");
    CHECK_MSG(queue != nullptr && queue->groupOps.size() == 1, "one group op is queued");
    CHECK_MSG(queue != nullptr && !queue->Empty(), "and the queue is not Empty(): ApplyPendingCommands must not take its early exit");
    CHECK_MSG(!EntityLookup::InGroup(registry, subject, "team"), "not yet applied");

    ScriptEngine::ApplyPendingCommands(registry);
    CHECK_MSG(EntityLookup::InGroup(registry, subject, "team"), "applied: the only change of the tick was the group");
    queue = registry.ctx().find<ScriptEngine::PendingCommands>();
    CHECK_MSG(queue != nullptr && queue->Empty(), "and the queue is clear afterwards");

    // Clear() lists it too.
    ScriptEngine::PendingCommands commands;
    ScriptEngine::PendingCommands::GroupOp op;
    op.entity = subject;
    op.name = "x";
    commands.groupOps.push_back(op);
    CHECK(!commands.Empty());
    commands.Clear();
    CHECK_MSG(commands.groupOps.empty() && commands.Empty(), "Clear() empties the group ops");

    // A queued op whose entity is gone is skipped, and so is one whose HANDLE has come round to another
    // entity. EnTT keeps a version in 12 bits, so a slot recycled about 4096 times hands out the very handle it
    // handed out the first time: a stale handle is then valid again and names a stranger. The op carries
    // its target's id for exactly that, and applies only where the handle still holds the entity asked about.
    ScriptEngine::Update(registry, 1.0f / 60.0f);   // queues another add of g_group
    const entt::entity queuedFor = subject;
    registry.destroy(subject);
    entt::entity stranger = entt::null;
    // The same slot every time (the free list hands out the last one freed), until it hands out the old
    // handle again: 4095 or 4096 times, depending on whether the version that marks a tombstone is skipped.
    for (int i = 0; i < 20000 && stranger != queuedFor; ++i) {
        stranger = registry.create();
        if (stranger != queuedFor) registry.destroy(stranger);
    }
    CHECK_MSG(stranger == queuedFor && registry.valid(queuedFor),
              "the premise: after about 4096 recycles the slot hands out the stale handle again, and it is valid");
    registry.emplace<TagComponent>(stranger, "stranger");
    ScriptEngine::ApplyPendingCommands(registry);
    CHECK_MSG(!EntityLookup::InGroup(registry, stranger, "team"),
              "an op queued for an entity that is gone is not applied to whatever the slot came round to");
    CHECK_MSG(!registry.all_of<GroupsComponent>(stranger), "and nothing was put on it");
    forgetProbes();
}

static void testTheLookupBlockAnswersThroughTokensAndCutsNamesOnACharacterBoundary() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity door = makeNamed(registry, "door");
    const entt::entity door2 = makeNamed(registry, "door");
    const entt::entity cafe = makeNamed(registry, "caf\xC3\xA9 au lait");   // 'e' acute is two bytes
    EntityIds::Assign(registry, door);
    EntityIds::Assign(registry, door2);
    EntityIds::Assign(registry, cafe);
    EntityLookup::AddToGroup(registry, door, "exits");
    EntityLookup::AddToGroup(registry, door2, "exits");

    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptLookup& lookup = blocks.lookup;
    const SupersonicEntity doorToken = ScriptEngine::TokenOf(registry, door);
    const SupersonicEntity door2Token = ScriptEngine::TokenOf(registry, door2);

    CHECK_MSG(lookup.findByName(lookup.opaque, "door") == doorToken, "findByName answers the token of the lowest id");
    CHECK_EQ(lookup.findByName(lookup.opaque, "nothing"), SupersonicEntity{0});
    CHECK_EQ(lookup.findByName(lookup.opaque, nullptr), SupersonicEntity{0});

    SupersonicEntity found[4] = {9, 9, 9, 9};
    CHECK_EQ(lookup.findAllByName(lookup.opaque, "door", found, 4), 2);
    CHECK_MSG(found[0] == doorToken && found[1] == door2Token && found[2] == 9, "findAllByName fills what is there and no more");
    // Like snprintf: the TOTAL is returned, whatever fit.
    SupersonicEntity one[1] = {0};
    CHECK_EQ(lookup.findAllByName(lookup.opaque, "door", one, 1), 2);
    CHECK_MSG(one[0] == doorToken, "a short buffer takes the first in canonical order and the count is still 2");
    CHECK_EQ(lookup.findAllByName(lookup.opaque, "door", nullptr, 0), 2);
    CHECK_EQ(lookup.findAllByName(lookup.opaque, "door", found, -3), 2);

    CHECK_EQ(lookup.isInGroup(lookup.opaque, doorToken, "exits"), 1);
    CHECK_EQ(lookup.isInGroup(lookup.opaque, doorToken, "walls"), 0);
    CHECK_EQ(lookup.isInGroup(lookup.opaque, 0, "exits"), 0);
    CHECK_EQ(lookup.isInGroup(lookup.opaque, doorToken, nullptr), 0);
    SupersonicEntity members[3] = {0, 0, 0};
    CHECK_EQ(lookup.findInGroup(lookup.opaque, "exits", members, 3), 2);
    CHECK_MSG(members[0] == doorToken && members[1] == door2Token, "findInGroup in canonical order");
    CHECK_EQ(lookup.findInGroup(lookup.opaque, "nobody", members, 3), 0);

    char name[32] = "junk";
    CHECK_EQ(lookup.getName(lookup.opaque, doorToken, name, sizeof(name)), 4);
    CHECK_MSG(std::string(name) == "door", "getName copies the tag");
    CHECK_EQ(lookup.getName(lookup.opaque, 0, name, sizeof(name)), 0);
    CHECK_MSG(name[0] == '\0', "and writes an empty string for no entity");
    CHECK_EQ(lookup.getName(lookup.opaque, doorToken, nullptr, 8), 0);
    CHECK_EQ(lookup.getName(lookup.opaque, doorToken, name, 0), 0);

    // 'caf' is three bytes, the accented letter the next two: a buffer of 5 (four characters and the
    // terminator) would end in the MIDDLE of the letter, so it is backed off to the boundary.
    const SupersonicEntity cafeToken = ScriptEngine::TokenOf(registry, cafe);
    char cut[5];
    const int written = lookup.getName(lookup.opaque, cafeToken, cut, sizeof(cut));
    CHECK_MSG(written == 3 && std::string(cut) == "caf", "a name cut short is cut on a character boundary, never through a letter");
    char fits[6];
    CHECK_EQ(lookup.getName(lookup.opaque, cafeToken, fits, sizeof(fits)), 5);
    CHECK_MSG(std::string(fits) == "caf\xC3\xA9", "and the whole letter is kept when it fits");

    // A stale token names nothing, in every slot.
    const entt::entity doomed = makeNamed(registry, "doomed");
    EntityIds::Assign(registry, doomed);
    EntityLookup::AddToGroup(registry, doomed, "exits");
    const SupersonicEntity stale = ScriptEngine::TokenOf(registry, doomed);
    registry.destroy(doomed);
    CHECK_EQ(lookup.isInGroup(lookup.opaque, stale, "exits"), 0);
    CHECK_EQ(lookup.getName(lookup.opaque, stale, name, sizeof(name)), 0);
    lookup.addToGroup(lookup.opaque, stale, "ghost");
    lookup.removeFromGroup(lookup.opaque, 0, "ghost");
    CHECK_MSG(registry.ctx().find<ScriptEngine::PendingCommands>() == nullptr ||
                  registry.ctx().find<ScriptEngine::PendingCommands>()->groupOps.empty(),
              "a group op on a token that names nothing is not even queued");
    lookup.addToGroup(lookup.opaque, doorToken, nullptr);
    lookup.addToGroup(lookup.opaque, doorToken, "");
    CHECK_MSG(registry.ctx().find<ScriptEngine::PendingCommands>() == nullptr ||
                  registry.ctx().find<ScriptEngine::PendingCommands>()->groupOps.empty(),
              "nor is a group with no name");
    lookup.addToGroup(lookup.opaque, doorToken, "queued");
    CHECK_MSG(!EntityLookup::InGroup(registry, door, "queued"), "addToGroup is queued, not immediate");
    ScriptEngine::ApplyPendingCommands(registry);
    CHECK_MSG(EntityLookup::InGroup(registry, door, "queued"), "until the boundary");

    // A token from before a scene replacement names nothing either.
    const SupersonicEntity before = ScriptEngine::TokenOf(registry, door);
    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
    CHECK(SceneSerializer::DeserializeFromString(registry, snapshot).ok);
    CHECK_EQ(lookup.isInGroup(lookup.opaque, before, "exits"), 0);
    CHECK_MSG(lookup.isInGroup(lookup.opaque, lookup.findByName(lookup.opaque, "door"), "exits") == 1,
              "and a fresh lookup finds the entity again");
}

static void runTests() {
    testFindByNameReturnsTheLowestIdAmongDuplicates();
    testALiveWorldAndItsRestoredCopyAnswerTheSameWhenEveryEntityHasAnId();
    testTheOrderOfAnIdLessTailDependsOnTheRegistrysHistory();
    testARenameThatBypassesEverySignalIsStillFound();
    testTheMutatorsKeepGroupsSortedUniqueAndNonEmpty();
    testGroupsRoundTripSortedAndUniqueThroughSaveAndUndo();
    testAHandEditedSceneWithUnsortedOrRepeatedGroupsLoadsNormalised();
    testGroupsMoveTheHashAndAWorldWithoutThemHashesAsBefore();
    testAScriptsGroupChangeLandsAtTheTickBoundaryForEveryScript();
    testATickWhoseOnlyChangeIsAGroupOpIsApplied();
    testTheLookupBlockAnswersThroughTokensAndCutsNamesOnACharacterBoundary();
}

TEST_MAIN("test_lookup", 120)

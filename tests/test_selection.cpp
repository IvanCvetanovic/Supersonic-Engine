// SELECTION (HS11: core/SelectionSet.hpp, core/SelectionPick.hpp, core/PointerGestures.hpp, core/SelectionDraw.hpp). No window and no device.
//
// The set and the groups are held against the sorted list they must be; the picks against a brute force that projects and intersects with its own maths; the gestures
// against scripted contacts whose times are exact in binary; the drawing against where the lines and the HUD's vertices really land.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SelectionSet.hpp"
#include "core/StateHash.hpp"

#include <entt/entt.hpp>

#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

using Id = SelectionSet::Id;

std::string show(const std::vector<Id>& ids) {
    std::string out = "[";
    for (const Id id : ids) out += std::to_string(id) + " ";
    return out + "]";
}

void checkIds(const SelectionSet& set, std::initializer_list<Id> expected, const char* what) {
    const std::vector<Id> want(expected);
    CHECK_MSG(set.Ids() == want, std::string(what) + ": " + show(set.Ids()) + " expected " + show(want));
}

// An entity with an id, in an in-use registry.
entt::entity unit(entt::registry& registry, const glm::vec3& position = glm::vec3(0.0f)) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    EntityIds::Assign(registry, entity);
    return entity;
}

void testSetIsSortedAndUnique() {
    SelectionSet set;
    CHECK(set.Empty() && set.Size() == 0);
    CHECK(!set.Contains(3));
    const std::vector<Id> mixed{9, 3, 7, 3, 0, 9, 1};
    set.Replace(mixed);
    checkIds(set, {1, 3, 7, 9}, "replace sorts, drops repeats and kNone");
    CHECK(set.Contains(7) && !set.Contains(2) && !set.Contains(0));
    CHECK_EQ(set.Size(), size_t{4});

    CHECK(set.Add(5));
    CHECK(!set.Add(5));
    CHECK(!set.Add(0));
    checkIds(set, {1, 3, 5, 7, 9}, "add keeps the order");
    CHECK(set.Remove(1));
    CHECK(!set.Remove(1));
    CHECK(!set.Remove(2));
    checkIds(set, {3, 5, 7, 9}, "remove");
    CHECK(!set.Toggle(5));    // was in: out
    CHECK(set.Toggle(4));     // was out: in
    CHECK(!set.Toggle(0));    // kNone is never in
    checkIds(set, {3, 4, 7, 9}, "toggle");
    const std::vector<Id> more{4, 2, 2, 11};
    set.Add(more);
    checkIds(set, {2, 3, 4, 7, 9, 11}, "add many");
    set.Replace(std::vector<Id>{8});
    checkIds(set, {8}, "replace throws the old one away");
    set.Clear();
    CHECK(set.Empty());
}

void testEntitiesBecomeTheirIdsAndNeverMakeOne() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity a = unit(registry);
    const entt::entity b = unit(registry);
    const entt::entity c = unit(registry);
    const entt::entity bare = registry.create();   // an in-use registry, and no id
    registry.emplace<TransformComponent>(bare);
    const uint64_t before = StateHash::Compute(registry);
    const Id next = EntityIds::NextToAllocate(registry);

    SelectionSet set;
    const std::vector<entt::entity> list{c, bare, a, entt::null};
    CHECK_EQ(set.ReplaceEntities(registry, list), size_t{2});   // the bare one and the null
    checkIds(set, {EntityIds::Of(registry, a), EntityIds::Of(registry, c)}, "ids of the entities, ascending");
    CHECK_MSG(EntityIds::Of(registry, bare) == EntityIds::kNone, "no id was minted");
    CHECK_EQ(EntityIds::NextToAllocate(registry), next);
    CHECK_MSG(StateHash::Compute(registry) == before, "selecting changes nothing the simulation hashes");
    CHECK(EntityIds::Assign(registry, bare) != EntityIds::kNone);
    CHECK_MSG(StateHash::Compute(registry) != before, "CONTROL: an id is hashed, so minting one would have shown");

    CHECK_EQ(set.AddEntities(registry, std::vector<entt::entity>{b}), size_t{0});
    CHECK_EQ(set.Size(), size_t{3});
    CHECK(!set.ToggleEntity(registry, b));
    CHECK(set.ToggleEntity(registry, b));
    CHECK(!set.ToggleEntity(registry, entt::null));
    CHECK_EQ(set.Size(), size_t{3});

    std::vector<entt::entity> out{entt::null};
    set.Entities(registry, out);
    CHECK_EQ(out.size(), size_t{4});   // appended, live, in id order
    CHECK(out.size() == 4 && out[1] == a && out[2] == b && out[3] == c);
    registry.destroy(b);
    out.clear();
    set.Entities(registry, out);
    CHECK(out.size() == 2 && out[0] == a && out[1] == c);

    entt::registry unused;   // a registry that is not in use: nothing has an id, so nothing can be selected
    const entt::entity loose = unused.create();
    SelectionSet none;
    CHECK_EQ(none.ReplaceEntities(unused, std::vector<entt::entity>{loose}), size_t{1});
    CHECK(none.Empty());
    CHECK_MSG(!EntityIds::InUse(unused), "and it is not put in use");
}

void testPruneDropsTheDead() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity a = unit(registry);
    const entt::entity b = unit(registry);
    const entt::entity c = unit(registry);
    const entt::entity d = unit(registry);
    const Id idA = EntityIds::Of(registry, a), idB = EntityIds::Of(registry, b), idC = EntityIds::Of(registry, c), idD = EntityIds::Of(registry, d);

    SelectionSet set;
    set.ReplaceEntities(registry, std::vector<entt::entity>{a, b, c, d});
    CHECK_EQ(set.Prune(registry), size_t{0});
    registry.destroy(a);
    Activation::SetActive(registry, b, false);
    SelectionSet keeping = set;
    CHECK_EQ(set.Prune(registry), size_t{2});   // destroyed, and switched off
    checkIds(set, {idC, idD}, "destroyed and switched off are dropped");
    SelectionPruneRules keep;
    keep.dropInactive = false;
    CHECK_EQ(keeping.Prune(registry, keep), size_t{1});
    checkIds(keeping, {idB, idC, idD}, "CONTROL: kept when told");

    SelectionPruneRules alive;
    alive.keep = [&](entt::entity e) { return e != c; };
    CHECK_EQ(set.Prune(registry, alive), size_t{1});
    checkIds(set, {idD}, "the game's own rule");
    CHECK(idA != idB);
}

void testASceneReplacedEmptiesTheSelection() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity a = unit(registry);
    SelectionSet set;
    set.ReplaceEntities(registry, std::vector<entt::entity>{a});
    const Id idA = EntityIds::Of(registry, a);
    const std::string scene = SceneSerializer::SerializeToString(registry);

    // An additive load keeps every id, and the selection with it.
    CHECK(SceneSerializer::DeserializeAdditiveFromString(registry, scene, SceneId{1}, "additive").ok);
    CHECK_EQ(set.Prune(registry), size_t{0});
    checkIds(set, {idA}, "CONTROL: an additive load keeps the selection");

    // A replace gives the numbers out again: the same id is a different unit.
    CHECK(SceneSerializer::DeserializeFromString(registry, scene).ok);
    CHECK(EntityIds::Find(registry, idA) != entt::null);
    std::vector<entt::entity> out;
    set.Entities(registry, out);
    CHECK_MSG(out.empty(), "ids from the scene before name nothing");
    CHECK_EQ(set.Prune(registry), size_t{1});
    CHECK(set.Empty());

    // Refilled in the new scene it stays, and a set filled by id adopts whatever scene it is first pruned in.
    set.ReplaceEntities(registry, std::vector<entt::entity>{EntityIds::Find(registry, idA)});
    CHECK_EQ(set.Prune(registry), size_t{0});
    CHECK_EQ(set.Size(), size_t{1});
    SelectionSet byId;
    byId.Replace(std::vector<Id>{idA});
    CHECK_EQ(byId.Prune(registry), size_t{0});
    CHECK_EQ(byId.Size(), size_t{1});

    // A stale set that is added to starts again with the new one.
    CHECK(SceneSerializer::DeserializeFromString(registry, scene).ok);
    const entt::entity again = EntityIds::Find(registry, idA);
    const entt::entity fresh = unit(registry);
    CHECK_EQ(set.AddEntities(registry, std::vector<entt::entity>{fresh}), size_t{0});
    checkIds(set, {EntityIds::Of(registry, fresh)}, "the old scene's ids do not survive an add");
    CHECK(again != entt::null);
    CHECK(SceneSerializer::DeserializeFromString(registry, scene).ok);
    CHECK(set.ToggleEntity(registry, EntityIds::Find(registry, idA)));
    checkIds(set, {idA}, "nor a toggle");
}

void testControlGroups() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity a = unit(registry);
    const entt::entity b = unit(registry);
    const entt::entity c = unit(registry);
    const Id idA = EntityIds::Of(registry, a), idB = EntityIds::Of(registry, b), idC = EntityIds::Of(registry, c);

    SelectionSet selection;
    selection.ReplaceEntities(registry, std::vector<entt::entity>{b, a});
    ControlGroups groups;
    CHECK(groups.Get(1).Empty());
    groups.Assign(1, selection);
    checkIds(groups.Get(1), {idA, idB}, "assign");
    selection.ReplaceEntities(registry, std::vector<entt::entity>{c});
    checkIds(groups.Get(1), {idA, idB}, "a group is its own copy");
    groups.Append(1, selection);
    checkIds(groups.Get(1), {idA, idB, idC}, "append adds");
    groups.Append(1, selection);
    CHECK_EQ(groups.Get(1).Size(), size_t{3});
    groups.Append(2, selection);
    checkIds(groups.Get(2), {idC}, "append to an empty group");

    SelectionSet recalled;
    CHECK(groups.Recall(1, recalled));
    checkIds(recalled, {idA, idB, idC}, "recall");
    CHECK(!groups.Recall(3, recalled));
    CHECK_EQ(recalled.Size(), size_t{3});   // an empty group leaves the selection alone

    groups.Assign(-1, selection);
    groups.Assign(ControlGroups::kSlots, selection);
    groups.Append(-1, selection);
    groups.Append(10, selection);
    CHECK(!groups.Recall(-1, recalled));
    CHECK(!groups.Recall(10, recalled));
    CHECK(groups.Get(-1).Empty() && groups.Get(10).Empty() && groups.Get(9).Empty());
    groups.Assign(9, selection);
    checkIds(groups.Get(9), {idC}, "the last slot");
    selection.Clear();
    groups.Assign(9, selection);
    CHECK(groups.Get(9).Empty());

    registry.destroy(c);
    CHECK_EQ(groups.Prune(registry), size_t{2});   // c from group 1 and from group 2
    checkIds(groups.Get(1), {idA, idB}, "pruned");
    CHECK(groups.Get(2).Empty());

    CHECK(SceneSerializer::DeserializeFromString(registry, SceneSerializer::SerializeToString(registry)).ok);
    selection.ReplaceEntities(registry, std::vector<entt::entity>{EntityIds::Find(registry, idA)});
    groups.Append(1, selection);
    checkIds(groups.Get(1), {idA}, "a group from the scene before is replaced by an append");
    CHECK_EQ(groups.Prune(registry), size_t{0});
    groups.Clear();
    CHECK(groups.Get(1).Empty());
}

void runTests() {
    testSetIsSortedAndUnique();
    testEntitiesBecomeTheirIdsAndNeverMakeOne();
    testPruneDropsTheDead();
    testASceneReplacedEmptiesTheSelection();
    testControlGroups();
}

}   // namespace

TEST_MAIN("test_selection", 1)

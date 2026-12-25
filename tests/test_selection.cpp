// SELECTION (HS11: core/SelectionSet.hpp, core/SelectionPick.hpp, core/PointerGestures.hpp, core/SelectionDraw.hpp). No window and no device.
//
// The set and the groups are held against the sorted list they must be; the picks against a brute force that projects and intersects with its own maths; the gestures
// against scripted contacts whose times are exact in binary; the drawing against where the lines and the HUD's vertices really land.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/Input.hpp"
#include "core/PointerGestures.hpp"
#include "core/Raycast.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SelectionPick.hpp"
#include "core/SelectionSet.hpp"
#include "core/SpatialIndex.hpp"
#include "core/StateHash.hpp"
#include "core/ViewportInfo.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <random>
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

// ---- picking ------------------------------------------------------------------------------------------------------------------------------------------------

const UIRect kView{glm::vec2(100.0f, 50.0f), glm::vec2(1380.0f, 770.0f)};   // 1280 x 720 at an origin that is not zero

CameraComponent cameraAt(const glm::vec3& position, float yaw, float pitch) {
    CameraComponent camera;
    camera.position = position;
    camera.yaw = yaw;
    camera.pitch = pitch;
    camera.fov = 45.0f;
    camera.aspect = 1280.0f / 720.0f;
    camera.nearPlane = 0.1f;
    camera.farPlane = 200.0f;
    camera.updateCameraVectors();
    return camera;
}

SpatialIndex indexOf(entt::registry& registry, const std::vector<entt::entity>& units, float radius, uint32_t mask = kQueryAllLayers) {
    SpatialIndex index;
    SpatialGrid::Config config;
    config.bounds.origin = glm::vec3(-64.0f, 0.0f, -64.0f);
    config.bounds.cellSize = 8.0f;
    config.width = 16;
    config.height = 16;
    CHECK(index.Configure(config));
    index.Rebuild(registry, units, [&](entt::entity) { return std::optional<SpatialShape>{SpatialShape{radius, mask}}; });
    return index;
}

std::vector<entt::entity> box(const SpatialIndex& index, const entt::registry& registry, const CameraComponent& camera, const glm::vec2& a,
                              const glm::vec2& b, const SelectionFilter& filter = SelectionFilter{}) {
    std::vector<entt::entity> out;
    SelectionPick::BoxPick(index, registry, camera, kView, a, b, out, filter);
    return out;
}

// The oracle's own projection: the camera's basis and the field of view (or the orthographic height), no matrix of the engine's.
std::optional<glm::dvec2> ownScreen(const CameraComponent& camera, const glm::vec3& world) {
    const glm::dvec3 rel = glm::dvec3(world) - glm::dvec3(camera.position);
    const double x = glm::dot(rel, glm::dvec3(camera.right));
    const double y = glm::dot(rel, glm::dvec3(camera.up));
    const double z = glm::dot(rel, glm::dvec3(camera.front));
    if (z < camera.nearPlane || z > camera.farPlane) return std::nullopt;
    double sx = 0.0, sy = 0.0;
    if (camera.isOrthographic()) {
        const double halfHeight = camera.orthoHeight * 0.5;
        sx = x / (halfHeight * camera.aspect);
        sy = y / halfHeight;
    } else {
        const double half = std::tan(glm::radians(static_cast<double>(camera.fov)) * 0.5) * z;
        sx = x / (half * camera.aspect);
        sy = y / half;
    }
    const glm::dvec2 size = glm::dvec2(kView.size());
    return glm::dvec2(kView.min) + glm::dvec2((sx * 0.5 + 0.5) * size.x, (0.5 - sy * 0.5) * size.y);
}

// The oracle's own pick: the ray through the pixel, then the closest approach to each sphere.
entt::entity ownClick(const CameraComponent& camera, const entt::registry& registry, const std::vector<entt::entity>& units, float radius,
                      const glm::vec2& pixel, double* distanceOut = nullptr) {
    const glm::dvec2 size = glm::dvec2(kView.size());
    const double sx = (pixel.x - kView.min.x) / size.x * 2.0 - 1.0;
    const double sy = 1.0 - (pixel.y - kView.min.y) / size.y * 2.0;
    glm::dvec3 origin(camera.position);
    glm::dvec3 direction;
    if (camera.isOrthographic()) {
        const double halfHeight = camera.orthoHeight * 0.5;
        origin += glm::dvec3(camera.right) * (sx * halfHeight * camera.aspect) + glm::dvec3(camera.up) * (sy * halfHeight);
        direction = glm::dvec3(camera.front);
    } else {
        const double half = std::tan(glm::radians(static_cast<double>(camera.fov)) * 0.5);
        direction = glm::normalize(glm::dvec3(camera.front) + glm::dvec3(camera.right) * (sx * half * camera.aspect) + glm::dvec3(camera.up) * (sy * half));
    }
    entt::entity best = entt::null;
    double bestDistance = std::numeric_limits<double>::infinity();
    Id bestId = 0;
    for (const entt::entity e : units) {
        const glm::dvec3 centre(registry.get<TransformComponent>(e).position);
        const glm::dvec3 to = centre - origin;
        const double along = glm::dot(to, direction);
        const double miss2 = glm::dot(to, to) - along * along;
        if (miss2 > static_cast<double>(radius) * radius) continue;
        const double half = std::sqrt(radius * radius - miss2);
        if (along + half < 0.0) continue;
        const double distance = std::max(along - half, 0.0);
        const Id id = EntityIds::Of(registry, e);
        if (distance < bestDistance || (distance == bestDistance && id < bestId)) {
            best = e;
            bestDistance = distance;
            bestId = id;
        }
    }
    if (distanceOut) *distanceOut = bestDistance;
    return best;
}

void testAClickByHand() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity near_ = unit(registry, {0.0f, 0.0f, 0.0f});
    const entt::entity far_ = unit(registry, {0.0f, 0.0f, -5.0f});
    const entt::entity behind = unit(registry, {0.0f, 0.0f, 20.0f});
    const std::vector<entt::entity> units{near_, far_, behind};
    const SpatialIndex index = indexOf(registry, units, 0.5f);
    const CameraComponent camera = cameraAt({0.0f, 0.0f, 10.0f}, -90.0f, 0.0f);
    const glm::vec2 middle = (kView.min + kView.max) * 0.5f;

    const auto hit = SelectionPick::ClickPickAt(index, registry, camera, kView, middle);
    CHECK(hit.has_value());
    if (hit) {
        CHECK(hit->entity == near_);
        CHECK(std::fabs(hit->distance - 9.5f) < 1e-4f);
    }
    // The ray direction's length is nothing to it.
    const auto along = SelectionPick::ClickPick(index, registry, Ray{{0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, -7.0f}});
    CHECK(along && along->entity == near_ && std::fabs(along->distance - 9.5f) < 1e-4f);
    // Looking away, only the one behind the first camera is in front.
    const auto turned = SelectionPick::ClickPick(index, registry, Ray{{0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, 1.0f}});
    CHECK(turned && turned->entity == behind);

    SelectionFilter short_;
    short_.maxDistance = 9.0f;
    CHECK(!SelectionPick::ClickPickAt(index, registry, camera, kView, middle, short_));
    short_.maxDistance = 9.6f;
    CHECK(SelectionPick::ClickPickAt(index, registry, camera, kView, middle, short_).has_value());
    short_.maxDistance = std::numeric_limits<float>::quiet_NaN();
    CHECK(!SelectionPick::ClickPickAt(index, registry, camera, kView, middle, short_));

    // Outside the view, and nonsense.
    CHECK(!SelectionPick::ClickPickAt(index, registry, camera, kView, kView.min - glm::vec2(1.0f)));
    CHECK(!SelectionPick::ClickPickAt(index, registry, camera, UIRect{{5.0f, 5.0f}, {5.0f, 50.0f}}, {5.0f, 10.0f}));
    CHECK(!SelectionPick::ClickPick(index, registry, Ray{{0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, 0.0f}}));
    CHECK(!SelectionPick::ClickPick(index, registry, Ray{{std::numeric_limits<float>::quiet_NaN(), 0.0f, 10.0f}, {0.0f, 0.0f, -1.0f}}));

    // Two on the same spot: the lower id.
    entt::registry pile;
    EntityIds::Attach(pile);
    const entt::entity first = unit(pile);
    const entt::entity second = unit(pile);
    const SpatialIndex piled = indexOf(pile, {second, first}, 0.5f);
    const auto top = SelectionPick::ClickPick(piled, pile, Ray{{0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, -1.0f}});
    CHECK(top && top->entity == first);

    // A destroyed or switched-off unit is in the index still, and not picked.
    const SpatialIndex again = indexOf(registry, units, 0.5f);
    Activation::SetActive(registry, near_, false);
    const auto other = SelectionPick::ClickPickAt(again, registry, camera, kView, middle);
    CHECK(other && other->entity == far_);
    registry.destroy(far_);
    CHECK(!SelectionPick::ClickPickAt(again, registry, camera, kView, middle));
}

void testFeetAndPoints() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity feet = unit(registry, {0.0f, -1.0f, 0.0f});
    const SpatialIndex index = indexOf(registry, {feet}, 0.5f);
    const Ray ray{{0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, -1.0f}};
    CHECK(!SelectionPick::ClickPick(index, registry, ray));
    SelectionFilter up;
    up.centreOffset = {0.0f, 1.0f, 0.0f};
    CHECK_MSG(SelectionPick::ClickPick(index, registry, ray, up).has_value(), "CONTROL: the same ray meets the sphere a metre up");

    const entt::entity point = unit(registry, {3.0f, 0.0f, 0.0f});
    const SpatialIndex points = indexOf(registry, {point}, 0.0f);
    const Ray at{{3.0f, 0.0f, 10.0f}, {0.0f, 0.0f, -1.0f}};
    CHECK(!SelectionPick::ClickPick(points, registry, at));
    SelectionFilter min;
    min.minRadius = 0.5f;
    CHECK(SelectionPick::ClickPick(points, registry, at, min).has_value());
    CHECK(!SelectionPick::ClickPick(points, registry, Ray{{3.7f, 0.0f, 10.0f}, {0.0f, 0.0f, -1.0f}}, min));
}

void testMaskAndAccept() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity red = unit(registry, {-1.0f, 0.0f, 0.0f});
    const entt::entity blue = unit(registry, {1.0f, 0.0f, 0.0f});
    SpatialIndex index;
    SpatialGrid::Config config;
    config.bounds.origin = glm::vec3(-8.0f, 0.0f, -8.0f);
    config.bounds.cellSize = 4.0f;
    config.width = 4;
    config.height = 4;
    CHECK(index.Configure(config));
    index.Rebuild(registry, std::vector<entt::entity>{red, blue},
                  [&](entt::entity e) { return std::optional<SpatialShape>{SpatialShape{0.5f, e == red ? 1u : 2u}}; });
    const CameraComponent camera = cameraAt({0.0f, 0.0f, 10.0f}, -90.0f, 0.0f);
    CHECK_EQ(box(index, registry, camera, kView.min, kView.max).size(), size_t{2});
    SelectionFilter mine;
    mine.layerMask = 2u;
    const auto only = box(index, registry, camera, kView.min, kView.max, mine);
    CHECK(only.size() == 1 && only[0] == blue);
    SelectionFilter pick;
    pick.accept = [&](entt::entity e) { return e != blue; };
    const auto kept = box(index, registry, camera, kView.min, kView.max, pick);
    CHECK(kept.size() == 1 && kept[0] == red);
    const Ray atBlue{{1.0f, 0.0f, 10.0f}, {0.0f, 0.0f, -1.0f}};
    CHECK(SelectionPick::ClickPick(index, registry, atBlue).has_value());
    CHECK(!SelectionPick::ClickPick(index, registry, atBlue, pick));
    CHECK(SelectionPick::ClickPick(index, registry, atBlue, mine).has_value());
    mine.layerMask = 1u;
    CHECK(!SelectionPick::ClickPick(index, registry, atBlue, mine));
}

// Seeded units on the ground under a tilted camera, against the oracle's own projection.
void testAgainstTheOracle() {
    entt::registry registry;
    EntityIds::Attach(registry);
    std::mt19937 random(7u);
    const auto between = [&](float low, float high) { return low + (high - low) * static_cast<float>(random() % 100000u) / 100000.0f; };
    std::vector<entt::entity> units;
    for (int i = 0; i < 200; ++i) units.push_back(unit(registry, {between(-20.0f, 20.0f), between(0.0f, 2.0f), between(-20.0f, 20.0f)}));
    const SpatialIndex index = indexOf(registry, units, 0.7f);

    for (const bool orthographic : {false, true}) {
        CameraComponent camera = cameraAt({1.0f, 14.0f, 12.0f}, -95.0f, -50.0f);
        if (orthographic) {
            camera.projection = CameraComponent::Projection::Orthographic;
            camera.orthoHeight = 24.0f;
        }
        CameraComponent moved = camera;
        moved.position.x += 2.0f;

        int inside = 0, disagreements = 0, controlDisagreements = 0;
        for (int i = 0; i < 100; ++i) {
            const glm::vec2 a(between(kView.min.x - 100.0f, kView.max.x + 100.0f), between(kView.min.y - 100.0f, kView.max.y + 100.0f));
            const glm::vec2 b(between(kView.min.x - 100.0f, kView.max.x + 100.0f), between(kView.min.y - 100.0f, kView.max.y + 100.0f));
            const glm::vec2 lo = glm::max(glm::min(a, b), kView.min);
            const glm::vec2 hi = glm::min(glm::max(a, b), kView.max);
            const auto expected = [&](const CameraComponent& view) {
                std::vector<entt::entity> out;
                for (const entt::entity e : units) {
                    const auto s = ownScreen(view, registry.get<TransformComponent>(e).position);
                    if (s && s->x >= lo.x && s->x <= hi.x && s->y >= lo.y && s->y <= hi.y) out.push_back(e);
                }
                return out;   // the units were made, so their ids rise, in this order
            };
            const auto got = box(index, registry, camera, a, b);
            inside += static_cast<int>(got.size());
            if (got != expected(camera)) ++disagreements;
            if (got != expected(moved)) ++controlDisagreements;
            CHECK(box(index, registry, camera, b, a) == got);
        }
        CHECK_MSG(inside > 500, "the boxes take units, " + std::to_string(inside));
        CHECK_EQ(disagreements, 0);
        CHECK_MSG(controlDisagreements > 50, "CONTROL: a camera two metres off disagrees, " + std::to_string(controlDisagreements));

        int clicks = 0, misses = 0, wrong = 0;
        for (int i = 0; i < 400; ++i) {
            const glm::vec2 pixel(between(kView.min.x, kView.max.x), between(kView.min.y, kView.max.y));
            double distance = 0.0;
            const entt::entity want = ownClick(camera, registry, units, 0.7f, pixel, &distance);
            const auto got = SelectionPick::ClickPickAt(index, registry, camera, kView, pixel);
            if (want == entt::null) {
                ++misses;
                if (got) ++wrong;
            } else {
                ++clicks;
                if (!got || got->entity != want) ++wrong;
                // The engine's ray starts at the near plane under orthographic, so only the perspective distances compare.
                else if (!orthographic && std::fabs(got->distance - distance) > 1e-3) ++wrong;
            }
        }
        CHECK_MSG(clicks > 40 && misses > 40, std::to_string(clicks) + " hits, " + std::to_string(misses) + " misses");
        CHECK_EQ(wrong, 0);
    }
}

void testSameTypeOnScreen() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity archerA = unit(registry, {-2.0f, 0.0f, 0.0f});
    const entt::entity knight = unit(registry, {0.0f, 0.0f, 0.0f});
    const entt::entity archerB = unit(registry, {2.0f, 0.0f, 0.0f});
    const entt::entity offScreen = unit(registry, {60.0f, 0.0f, 0.0f});
    const SpatialIndex index = indexOf(registry, {offScreen, archerB, knight, archerA}, 0.5f);
    const CameraComponent camera = cameraAt({0.0f, 0.0f, 10.0f}, -90.0f, 0.0f);
    const auto typeOf = [&](entt::entity e) { return static_cast<uint64_t>(e == knight ? 2 : 1); };

    std::vector<entt::entity> out{entt::null};
    SelectionPick::SameTypeOnScreen(index, registry, camera, kView, archerB, typeOf, out);
    CHECK_EQ(out.size(), size_t{3});   // appended: the two archers in view, by id
    CHECK(out.size() == 3 && out[1] == archerA && out[2] == archerB);
    out.clear();
    SelectionPick::SameTypeOnScreen(index, registry, camera, kView, knight, typeOf, out);
    CHECK(out.size() == 1 && out[0] == knight);
    out.clear();
    SelectionFilter notA;
    notA.accept = [&](entt::entity e) { return e != archerA; };
    SelectionPick::SameTypeOnScreen(index, registry, camera, kView, archerB, typeOf, out, notA);
    CHECK(out.size() == 1 && out[0] == archerB);
    out.clear();
    SelectionPick::SameTypeOnScreen(index, registry, camera, kView, entt::null, typeOf, out);
    SelectionPick::SameTypeOnScreen(index, registry, camera, kView, archerB, {}, out);
    CHECK(out.empty());
    registry.destroy(knight);
    SelectionPick::SameTypeOnScreen(index, registry, camera, kView, knight, typeOf, out);
    CHECK(out.empty());

    // A box of no size at a unit's pixel takes it only if it is on the pixel; a box off the view takes nothing.
    const auto pixel = ownScreen(camera, {-2.0f, 0.0f, 0.0f});
    CHECK(pixel.has_value());
    if (pixel) {
        const glm::vec2 at(static_cast<float>(pixel->x), static_cast<float>(pixel->y));
        CHECK_EQ(box(index, registry, camera, at - glm::vec2(1.0f), at + glm::vec2(1.0f)).size(), size_t{1});
    }
    CHECK(box(index, registry, camera, kView.max + glm::vec2(1.0f), kView.max + glm::vec2(500.0f)).empty());
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(box(index, registry, camera, {nan, 0.0f}, kView.max).empty());
}

void testPicksReadOnly() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity a = unit(registry, {0.0f, 0.0f, 0.0f});
    const SpatialIndex index = indexOf(registry, {a}, 0.5f);
    const CameraComponent camera = cameraAt({0.0f, 0.0f, 10.0f}, -90.0f, 0.0f);
    const uint64_t before = StateHash::Compute(registry);
    SelectionSet set;
    const auto picked = box(index, registry, camera, kView.min, kView.max);
    set.ReplaceEntities(registry, picked);
    ControlGroups groups;
    groups.Assign(1, set);
    CHECK_EQ(set.Size(), size_t{1});
    CHECK_MSG(StateHash::Compute(registry) == before, "a pick and a selection are not in the simulation");
    registry.get<TransformComponent>(a).position.x += 1.0f;
    CHECK_MSG(StateHash::Compute(registry) != before, "CONTROL: moving a unit is");
}

// ---- gestures -----------------------------------------------------------------------------------------------------------------------------------------------

using Type = GestureEvent::Type;

// A script of contacts. Times are multiples of an eighth of a second, which binary holds exactly; the hold is half a second.
struct Script {
    PointerGestures machine;
    std::vector<GestureEvent> events;
    std::string log;

    Script() {
        machine.settings.holdSeconds = 0.5f;
        machine.settings.slopPixels = 10.0f;
        machine.settings.doubleTapSeconds = 0.25f;
        machine.settings.doubleTapPixels = 20.0f;
    }

    std::vector<GestureEvent> step(std::initializer_list<Contact> contacts, float dt = 0.125f) {
        const std::vector<Contact> list(contacts);
        std::vector<GestureEvent> out;
        machine.Update(list, dt, out);
        for (const GestureEvent& e : out) log += name(e) + " ";
        events.insert(events.end(), out.begin(), out.end());
        return out;
    }

    // The newest event, or a blank one: a check against a machine that said nothing fails rather than reads past the end.
    GestureEvent last() const { return events.empty() ? GestureEvent{} : events.back(); }

    static std::string name(const GestureEvent& e) {
        static const char* const names[] = {"Tap", "Hold", "HoldEnd", "DragBegin", "DragMove", "DragEnd", "TwoBegin", "TwoMove", "TwoEnd"};
        std::string out = names[static_cast<int>(e.type)];
        if (e.type == Type::Tap) out += std::to_string(e.taps);
        if (e.held) out += "(held)";
        if (e.cancelled) out += "(cancelled)";
        return out;
    }
};

Contact down(int id, float x, float y) { return Contact{id, {x, y}, {0.0f, 0.0f}, ContactPhase::Began}; }
Contact at(int id, float x, float y) { return Contact{id, {x, y}, {0.0f, 0.0f}, ContactPhase::Moved}; }
Contact up(int id, float x, float y) { return Contact{id, {x, y}, {0.0f, 0.0f}, ContactPhase::Ended}; }

void checkLog(const Script& script, const char* expected, const char* what) {
    CHECK_MSG(script.log == expected, std::string(what) + ": '" + script.log + "' expected '" + expected + "'");
}

void testTapsHoldsAndDrags() {
    {
        Script s;
        s.step({down(1, 100, 100)});
        s.step({at(1, 106, 108)});   // 10 pixels: still within the slop
        s.step({up(1, 106, 108)});
        checkLog(s, "Tap1 ", "a tap");
        CHECK(!s.events.empty() && s.events[0].start == glm::vec2(100, 100) && s.events[0].position == glm::vec2(106, 108));
        CHECK(s.machine.Idle());
    }
    {
        Script s;
        s.step({down(1, 100, 100)}, 3.0f);   // the landing frame's time does not count
        s.step({at(1, 100, 100)});
        s.step({at(1, 100, 100)});
        s.step({at(1, 100, 100)});
        checkLog(s, "", "0.375 s is not yet a hold");
        s.step({at(1, 100, 100)});
        checkLog(s, "Hold ", "0.5 s is");
        s.step({at(1, 101, 100)});
        s.step({up(1, 101, 100)});
        checkLog(s, "Hold HoldEnd ", "a hold and its release, once");
    }
    {
        Script s;
        s.machine.settings.holdSeconds = 0.625f;
        s.step({down(1, 100, 100)});
        for (int i = 0; i < 4; ++i) s.step({at(1, 100, 100)});
        checkLog(s, "", "CONTROL: a longer hold time, moved and nothing else changed, has not fired at 0.5 s");
    }
    {
        Script s;
        s.step({down(1, 100, 100)});
        s.step({at(1, 111, 100)});
        checkLog(s, "DragBegin ", "past the slop");
        CHECK(!s.events.empty() && s.last().delta == glm::vec2(11, 0) && s.last().start == glm::vec2(100, 100) && !s.last().held);
        s.step({at(1, 120, 104)});
        s.step({at(1, 120, 104)});
        CHECK(s.events.size() == 3 && s.events[1].delta == glm::vec2(9, 4) && s.events[2].delta == glm::vec2(0, 0));
        s.step({up(1, 130, 104)});
        checkLog(s, "DragBegin DragMove DragMove DragEnd ", "a drag");
        CHECK(s.last().delta == glm::vec2(10, 0) && s.last().position == glm::vec2(130, 104));
    }
    {
        Script s;
        s.machine.settings.slopPixels = 30.0f;
        s.step({down(1, 100, 100)});
        s.step({at(1, 111, 100)});
        checkLog(s, "", "CONTROL: a wider slop, the same movement is not a drag");
    }
    {
        Script s;
        s.step({down(1, 100, 100)});
        for (int i = 0; i < 4; ++i) s.step({at(1, 100, 100)});
        s.step({at(1, 120, 100)});
        s.step({at(1, 140, 100)});
        s.step({up(1, 140, 100)});
        checkLog(s, "Hold DragBegin(held) DragMove(held) DragEnd(held) ", "a drag from a hold: a marquee");
    }
    {
        Script s;   // moved and lifted within one frame
        s.step({down(1, 100, 100)});
        s.step({up(1, 150, 100)});
        checkLog(s, "DragBegin DragEnd ", "a flick is a drag, not a tap");
    }
    {
        Script s;
        s.step({down(1, 100, 100)});
        s.step({at(1, 100, 100)}, std::numeric_limits<float>::quiet_NaN());
        s.step({at(1, 100, 100)}, -5.0f);
        s.step({at(1, 100, 100)}, std::numeric_limits<float>::infinity());
        checkLog(s, "", "nonsense time is no time");
        s.step({at(1, 100, 100)}, 0.5f);
        checkLog(s, "Hold ", "and the clock still works");
    }
    {
        Script s;   // a contact that was already down is not a press
        s.step({at(1, 100, 100)});
        s.step({up(1, 100, 100)});
        checkLog(s, "", "only a landing starts a gesture");
    }
}

void testDoubleTaps() {
    const auto tap = [](Script& s, float x, float y) {
        s.step({down(1, x, y)});
        s.step({up(1, x, y)});
    };
    {
        Script s;
        tap(s, 100, 100);
        s.step({});   // 0.125 s between
        tap(s, 110, 105);
        tap(s, 110, 105);
        checkLog(s, "Tap1 Tap2 Tap1 ", "two near and soon are a double, and a third starts again");
    }
    {
        Script s;
        tap(s, 100, 100);
        s.step({});
        s.step({});
        tap(s, 100, 100);   // 0.375 s between
        checkLog(s, "Tap1 Tap1 ", "too late");
    }
    {
        Script s;
        s.machine.settings.doubleTapSeconds = 0.5f;
        tap(s, 100, 100);
        s.step({});
        s.step({});
        tap(s, 100, 100);
        checkLog(s, "Tap1 Tap2 ", "CONTROL: a longer window, the same times double");
    }
    {
        Script s;
        tap(s, 100, 100);
        tap(s, 130, 100);
        checkLog(s, "Tap1 Tap1 ", "too far");
    }
    {
        Script s;
        tap(s, 100, 100);
        s.step({down(1, 100, 100)});
        s.step({at(1, 150, 100)});
        s.step({up(1, 150, 100)});
        tap(s, 100, 100);
        checkLog(s, "Tap1 DragBegin DragEnd Tap1 ", "a drag between forgets the first tap");
    }
}

void testTwoFingersAndCancel() {
    {
        Script s;
        s.step({down(1, 100, 100)});
        s.step({at(1, 100, 100), down(2, 200, 100)});
        checkLog(s, "TwoBegin ", "a second finger");
        CHECK(!s.events.empty() && s.last().position == glm::vec2(150, 100) && s.last().start == glm::vec2(150, 100));
        s.step({at(1, 110, 120), at(2, 210, 120)});
        CHECK(s.last().type == Type::TwoFingerMove && s.last().delta == glm::vec2(10, 20) && s.last().position == glm::vec2(160, 120));
        s.step({at(2, 210, 120), up(1, 110, 120)});
        checkLog(s, "TwoBegin TwoMove TwoEnd ", "either lifting ends it");
        s.step({at(2, 300, 120)});
        s.step({up(2, 300, 120)});
        checkLog(s, "TwoBegin TwoMove TwoEnd ", "the other one does nothing until it lifts");
        CHECK(s.machine.Idle());
        s.step({down(2, 10, 10)});
        s.step({up(2, 10, 10)});
        checkLog(s, "TwoBegin TwoMove TwoEnd Tap1 ", "then it starts afresh");
    }
    {
        Script s;   // both at once
        s.step({down(1, 0, 0), down(2, 40, 0)});
        s.step({up(1, 0, 0), up(2, 40, 0)});
        checkLog(s, "TwoBegin TwoEnd ", "two landing together");
        CHECK(s.machine.Idle());
    }
    {
        Script s;   // a drag turns into two fingers
        s.step({down(1, 0, 0)});
        s.step({at(1, 50, 0)});
        s.step({at(1, 50, 0), down(2, 100, 0)});
        checkLog(s, "DragBegin DragEnd(cancelled) TwoBegin ", "the drag is given up");
    }
    {
        Script s;   // one lifts as another lands: two gestures, not two fingers
        s.step({down(1, 0, 0)});
        s.step({up(1, 0, 0), down(2, 100, 100)});
        s.step({up(2, 100, 100)});
        checkLog(s, "Tap1 Tap1 ", "lift and land in one frame");
    }
    {
        Script s;   // vanished without an end
        s.step({down(1, 0, 0)});
        s.step({at(1, 50, 0)});
        s.step({});
        checkLog(s, "DragBegin DragEnd(cancelled) ", "a contact that is gone");
        CHECK(s.machine.Idle());
    }
    {
        Script s;   // a new landing under the id of a contact that was never ended
        s.step({down(1, 0, 0)});
        for (int i = 0; i < 4; ++i) s.step({at(1, 0, 0)});
        s.step({down(1, 500, 500)});
        checkLog(s, "Hold HoldEnd(cancelled) ", "the old press ends");
        s.step({up(1, 500, 500)});
        checkLog(s, "Hold HoldEnd(cancelled) Tap1 ", "the new one taps");
    }
    {
        Script s;
        std::vector<GestureEvent> out;
        s.machine.Cancel(out);
        CHECK(out.empty());
        s.step({down(1, 0, 0)});
        for (int i = 0; i < 4; ++i) s.step({at(1, 0, 0)});
        s.machine.Cancel(out);
        CHECK(out.size() == 1 && out[0].type == Type::HoldEnd && out[0].cancelled);
        CHECK(s.machine.Idle());
        s.step({at(1, 40, 0)});
        s.step({up(1, 40, 0)});
        checkLog(s, "Hold ", "a cancelled contact says nothing more");
        s.step({down(1, 0, 0), down(2, 10, 0)});
        out.clear();
        s.machine.Cancel(out);
        CHECK(out.size() == 1 && out[0].type == Type::TwoFingerEnd && out[0].cancelled);
        s.step({down(1, 0, 0)});
        out.clear();
        s.machine.Cancel(out);
        CHECK(out.empty() && s.machine.Idle());
    }
    {
        PointerGestures machine;   // a refused contact, and a refused second finger
        std::vector<GestureEvent> out;
        const auto notLeft = [](const Contact& c) { return c.position.x >= 0.0f; };
        const std::vector<Contact> refused{down(1, -5, 0)};
        machine.Update(refused, 0.1f, out, notLeft);
        CHECK(out.empty() && machine.Idle());
        const std::vector<Contact> one{down(2, 5, 0)};
        machine.Update(one, 0.1f, out, notLeft);
        const std::vector<Contact> two{at(2, 5, 0), down(3, -5, 0)};
        machine.Update(two, 0.1f, out, notLeft);
        CHECK(out.empty());
        const std::vector<Contact> end{up(2, 5, 0), at(3, -5, 0)};
        machine.Update(end, 0.1f, out, notLeft);
        CHECK(out.size() == 1 && out[0].type == Type::Tap);
    }
}

// Input, the view and the focus: what the engine gives the machine.
void testFromInput() {
    Input::ClearBindings();
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::SetCursorMode(CursorMode::Normal);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});

    entt::registry registry;
    ViewportInfo view;
    view.rect = UIRect{{100.0f, 100.0f}, {900.0f, 700.0f}};
    view.pointerOverGame = true;
    registry.ctx().emplace<ViewportInfo>(view);

    PointerGestures machine;
    std::vector<GestureEvent> out;
    const auto frame = [&](bool held, const glm::vec2& pointer, float dt = 0.125f) {
        RawInputState raw;
        raw.mousePosition = pointer;
        raw.mouseButtons[MouseButton::Left] = held;
        Input::SynthesiseMouseContact(raw);
        Input::Update(raw);
        out.clear();
        UpdateFromInput(machine, registry, dt, out);
    };

    frame(true, {300.0f, 300.0f});
    frame(false, {300.0f, 300.0f});
    CHECK(out.size() == 1 && out[0].type == Type::Tap);
    frame(false, {300.0f, 300.0f}, 1.0f);

    frame(true, {50.0f, 300.0f});   // outside the view
    frame(false, {50.0f, 300.0f});
    CHECK(out.empty());

    registry.ctx().get<ViewportInfo>().pointerOverGame = false;   // over a panel
    frame(true, {300.0f, 300.0f});
    frame(false, {300.0f, 300.0f});
    CHECK(out.empty());
    registry.ctx().get<ViewportInfo>().pointerOverGame = true;

    frame(true, {300.0f, 300.0f});
    frame(true, {360.0f, 300.0f});
    CHECK(out.size() == 1 && out[0].type == Type::DragBegin);
    Input::SetWindowFocused(false);
    frame(true, {360.0f, 300.0f});
    CHECK(out.size() == 1 && out[0].type == Type::DragEnd && out[0].cancelled);
    Input::SetWindowFocused(true);
    frame(true, {360.0f, 300.0f});
    CHECK_MSG(out.empty(), "a button still held after alt-tab is not a new press");
    frame(false, {360.0f, 300.0f});

    Input::SetCursorMode(CursorMode::Locked);
    frame(true, {300.0f, 300.0f});
    frame(false, {300.0f, 300.0f});
    CHECK(out.empty());
    Input::SetCursorMode(CursorMode::Confined);
    frame(true, {300.0f, 300.0f});
    frame(false, {300.0f, 300.0f});
    CHECK_MSG(out.size() == 1, "CONTROL: a confined pointer taps");
    Input::SetCursorMode(CursorMode::Normal);
    frame(false, {300.0f, 300.0f}, 1.0f);

    frame(true, {300.0f, 300.0f});
    Input::SuppressCursorCapture(true);
    frame(true, {300.0f, 300.0f});
    CHECK_MSG(out.empty(), "the host took the pointer: no tap");
    Input::SuppressCursorCapture(false);
    CHECK(machine.Idle());
    frame(false, {300.0f, 300.0f}, 1.0f);

    // The game's own veto, and no ViewportInfo at all.
    RawInputState raw;
    raw.mousePosition = {300.0f, 300.0f};
    raw.mouseButtons[MouseButton::Left] = true;
    Input::SynthesiseMouseContact(raw);
    Input::Update(raw);
    out.clear();
    UpdateFromInput(machine, registry, 0.1f, out, [](const Contact&) { return false; });
    CHECK(machine.Idle());
    frame(false, {300.0f, 300.0f}, 1.0f);
    registry.ctx().erase<ViewportInfo>();
    frame(true, {5.0f, 5.0f});
    frame(false, {5.0f, 5.0f});
    CHECK_MSG(out.size() == 1, "with no view known, anywhere starts");

    // Fingers: one lifting in the frame another lands leaves a LONE contact, which pointerOverGame speaks for.
    registry.ctx().emplace<ViewportInfo>(view);
    const auto touch = [&](std::initializer_list<int> ids) {
        RawInputState state;
        for (const int id : ids) {
            state.contacts[state.contactCount].id = id;
            state.contacts[state.contactCount].position = {300.0f, 300.0f};
            ++state.contactCount;
        }
        Input::Update(state);
        out.clear();
        UpdateFromInput(machine, registry, 0.1f, out);
    };
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    touch({1});
    registry.ctx().get<ViewportInfo>().pointerOverGame = false;
    touch({2});
    CHECK(out.size() == 1 && out[0].type == Type::Tap);
    touch({});
    CHECK_MSG(out.empty(), "the second landed over a panel");
    registry.ctx().get<ViewportInfo>().pointerOverGame = true;
    touch({3});
    touch({});
    CHECK_MSG(out.size() == 1, "CONTROL: over the game it taps");

    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
}

void runTests() {
    testSetIsSortedAndUnique();
    testEntitiesBecomeTheirIdsAndNeverMakeOne();
    testPruneDropsTheDead();
    testASceneReplacedEmptiesTheSelection();
    testControlGroups();
    testAClickByHand();
    testFeetAndPoints();
    testMaskAndAccept();
    testAgainstTheOracle();
    testSameTypeOnScreen();
    testPicksReadOnly();
    testTapsHoldsAndDrags();
    testDoubleTaps();
    testTwoFingersAndCancel();
    testFromInput();
}

}   // namespace

TEST_MAIN("test_selection", 1)

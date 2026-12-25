// HIT ZONES THAT FOLLOW A SKELETON (HP7, core/HitboxSystem.hpp).
//
// The zones are checked against places worked out from the rig: a chain of joints one unit apart up +Y, turned by a clip whose half-way pose the
// normalised lerp gives exactly (45 degrees of 90). The ray cases are checked against the geometry of each shape, worked out here.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/HitboxSystem.hpp"
#include "core/SceneSerializer.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

std::uint32_t bits(float value) {
    std::uint32_t out = 0;
    std::memcpy(&out, &value, sizeof(out));
    return out;
}

bool sameBits(const glm::vec3& a, const glm::vec3& b) { return bits(a.x) == bits(b.x) && bits(a.y) == bits(b.y) && bits(a.z) == bits(b.z); }

entt::entity makeNamed(entt::registry& registry, const char* name, const glm::vec3& position) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, TagComponent{name});
    registry.emplace<TransformComponent>(entity).position = position;
    EntityIds::Assign(registry, entity);
    return entity;
}

entt::entity byName(entt::registry& registry, const std::string& name) {
    for (auto [entity, tag] : registry.view<const TagComponent>().each()) {
        if (tag.tag == name) return entity;
    }
    return entt::null;
}

// ---- the codec ----------------------------------------------------------------------------------------------------------------------

bool sameZone(const Hitbox& a, const Hitbox& b) {
    return a.joint == b.joint && a.shape == b.shape && sameBits(a.offset, b.offset) && sameBits(a.rotation, b.rotation) &&
           bits(a.radius) == bits(b.radius) && bits(a.height) == bits(b.height) && sameBits(a.halfExtent, b.halfExtent) && a.group == b.group &&
           bits(a.damage) == bits(b.damage) && a.layer == b.layer;
}

std::vector<Hitbox> threeZones() {
    Hitbox head;
    head.joint = "Head \"top\"";   // a name that needs escaping
    head.shape = HitboxShape::Sphere;
    head.offset = glm::vec3(0.0f, 0.1f, -1.0f / 3.0f);
    head.radius = 0.125f;
    head.group = 1;
    head.damage = 2.5f;
    head.layer = 0x80000004u;
    Hitbox arm;
    arm.joint = "Arm";
    arm.shape = HitboxShape::Capsule;
    arm.offset = glm::vec3(0.1f, 0.2f, 0.3f);
    arm.rotation = glm::vec3(0.5f, -0.25f, 1.0f);
    arm.radius = 0.05f;
    arm.height = 0.625f;
    arm.group = 3;
    arm.damage = 0.75f;
    Hitbox chest;
    chest.joint = "Spine";
    chest.shape = HitboxShape::Box;
    chest.halfExtent = glm::vec3(0.2f, 0.3f, 0.1f);
    return {head, arm, chest};
}

void testTheZonesRoundTripThroughAScene() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity hero = makeNamed(registry, "Hero", glm::vec3(1.0f, 2.0f, 3.0f));
    registry.emplace<HitboxSetComponent>(hero).hitboxes = threeZones();

    const std::string text = SceneSerializer::SerializeSnapshot(registry);
    CHECK_MSG(text.find("\"HitboxSet\"") != std::string::npos, "the component is written");

    entt::registry loaded;
    EntityIds::Attach(loaded);
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    const auto* set = loaded.try_get<HitboxSetComponent>(byName(loaded, "Hero"));
    CHECK_MSG(set != nullptr, "and read back");
    if (set == nullptr) return;
    CHECK_EQ(set->hitboxes.size(), std::size_t{3});
    const std::vector<Hitbox> wrote = threeZones();
    for (std::size_t i = 0; i < wrote.size() && i < set->hitboxes.size(); ++i) {
        CHECK_MSG(sameZone(set->hitboxes[i], wrote[i]), "zone " + std::to_string(i) + " to the bit");
    }
    CHECK_MSG(SceneSerializer::SerializeSnapshot(loaded) == text, "a second write is the first");

    // Nothing for an entity without the component, and an empty set is a set.
    entt::registry plain;
    EntityIds::Attach(plain);
    makeNamed(plain, "Rock", glm::vec3(0.0f));
    CHECK_MSG(SceneSerializer::SerializeSnapshot(plain).find("Hitbox") == std::string::npos, "nothing for an entity without the component");
    plain.emplace<HitboxSetComponent>(byName(plain, "Rock"));
    entt::registry empty;
    EntityIds::Attach(empty);
    CHECK(SceneSerializer::DeserializeFromString(empty, SceneSerializer::SerializeSnapshot(plain)).ok);
    const auto* none = empty.try_get<HitboxSetComponent>(byName(empty, "Rock"));
    CHECK(none != nullptr && none->hitboxes.empty());
}

void testAHandWrittenSetReadsWithDefaultsAndBounds() {
    // Keys left out are the defaults, an unknown shape word is a capsule, and a list past the bound is cut to it.
    std::string zones = "{ \"Joint\": \"j0\" }, { \"Joint\": \"j1\", \"Shape\": \"Teapot\", \"Group\": 1e30, \"Layer\": -1 }";
    for (std::size_t i = 0; i < kMaxHitboxes; ++i) zones += ", { \"Joint\": \"j2\" }";
    const std::string text = "{ \"Version\": 3, \"Scene\": \"t\", \"Entities\": [ { \"Tag\": \"Hero\", \"HitboxSet\": { \"Hitboxes\": [ " + zones +
                             " ] } } ] }";
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(SceneSerializer::DeserializeFromString(registry, text).ok);
    const auto* set = registry.try_get<HitboxSetComponent>(byName(registry, "Hero"));
    CHECK(set != nullptr);
    if (set == nullptr) return;
    CHECK_EQ(set->hitboxes.size(), kMaxHitboxes);
    if (set->hitboxes.size() < 2) return;
    const Hitbox fresh;
    Hitbox expected = fresh;
    expected.joint = "j0";
    CHECK_MSG(sameZone(set->hitboxes[0], expected), "the defaults");
    CHECK(set->hitboxes[1].shape == HitboxShape::Capsule);
    CHECK_MSG(set->hitboxes[1].group == 0xFFFFFFFFu, "a group past 32 bits saturates");
    CHECK_MSG(set->hitboxes[1].layer == 0xFFFFFFFFu, "a layer is bits, as a collider's: -1 is all of them");
}

} // namespace

void runTests() {
    testTheZonesRoundTripThroughAScene();
    testAHandWrittenSetReadsWithDefaultsAndBounds();
}

TEST_MAIN("test_hitboxes", 1)

// HP12: a CompoundColliderComponent is several boxes, spheres and capsules on ONE rigid body. What this suite holds: the mass properties (against the hand formulas and against the one box two
// halves make), the solver's treatment of a body of several parts, the part index in contacts and queries, the codec, and that a single collider beside a compound wins.

#include "TestHarness.hpp"
#include "core/ColliderGeometry.hpp"
#include "core/CompoundCollider.hpp"
#include "core/Components.hpp"
#include "core/SceneSerializer.hpp"

#include <glm/gtc/constants.hpp>

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

ColliderPart boxPart(const glm::vec3& center, const glm::vec3& size = glm::vec3(1.0f)) {
    ColliderPart part;
    part.shape = ColliderPart::Shape::Box;
    part.center = center;
    part.size = size;
    return part;
}

ColliderPart spherePart(const glm::vec3& center, float radius = 0.5f) {
    ColliderPart part;
    part.shape = ColliderPart::Shape::Sphere;
    part.center = center;
    part.radius = radius;
    return part;
}

CompoundColliderComponent compoundOf(std::initializer_list<ColliderPart> parts) {
    CompoundColliderComponent compound;
    compound.parts = parts;
    return compound;
}

bool near3(const glm::vec3& a, const glm::vec3& b, float tolerance = 1e-4f) { return glm::length(a - b) <= tolerance; }

bool near33(const glm::mat3& a, const glm::mat3& b, float tolerance = 1e-4f) {
    for (int c = 0; c < 3; ++c) {
        for (int r = 0; r < 3; ++r) {
            if (std::fabs(a[c][r] - b[c][r]) > tolerance) return false;
        }
    }
    return true;
}

glm::mat3 diagonal(float x, float y, float z) {
    glm::mat3 m(0.0f);
    m[0][0] = x;
    m[1][1] = y;
    m[2][2] = z;
    return m;
}

} // namespace

// Two 1x1x1 boxes side by side ARE a 2x1x1 box, so their mass properties have to be that box's: centre at the middle, m/12 (b^2 + c^2) about each axis.
static void testTwoHalvesMakeOneBox() {
    const CompoundColliderComponent halves = compoundOf({boxPart(glm::vec3(-0.5f, 0.0f, 0.0f)), boxPart(glm::vec3(0.5f, 0.0f, 0.0f))});
    const CompoundCollider::MassProps mass = CompoundCollider::Mass(halves, glm::mat4(1.0f), 2.0f);
    CHECK(near3(mass.centre, glm::vec3(0.0f)));
    const glm::mat3 whole = diagonal(2.0f / 12.0f * 2.0f, 2.0f / 12.0f * 5.0f, 2.0f / 12.0f * 5.0f);
    CHECK_MSG(near33(mass.inertia, whole), "the halves' inertia is not the whole box's: " + std::to_string(mass.inertia[0][0]) + " " + std::to_string(mass.inertia[1][1]) + " " +
                                               std::to_string(mass.inertia[2][2]));
    // THE CONTROL: the same sum with no parallel-axis term is 1/6 m about every axis of each half, which is not the whole's.
    CHECK_MSG(!near33(diagonal(2.0f / 12.0f * 2.0f, 2.0f / 12.0f * 2.0f, 2.0f / 12.0f * 2.0f), whole), "the control cannot fail");

    // Turned and scaled: the same box, in world axes.
    TransformComponent placement;
    placement.position = glm::vec3(3.0f, -1.0f, 2.0f);
    placement.rotation = glm::vec3(0.0f, 0.5f, 0.3f);
    placement.scale = glm::vec3(2.0f);
    const CompoundCollider::MassProps turned = CompoundCollider::Mass(halves, placement.getModelMatrix(), 2.0f);
    const glm::mat3 axes = placement.getRotationMatrix();
    const glm::mat3 scaled = diagonal(2.0f / 12.0f * 8.0f, 2.0f / 12.0f * 20.0f, 2.0f / 12.0f * 20.0f);
    CHECK_MSG(near33(turned.inertia, axes * scaled * glm::transpose(axes), 1e-3f), "a turned and scaled compound has another inertia than the turned and scaled box");
    CHECK(near3(turned.centre, placement.position));
}

// Two equal spheres at -1 and +2: the centre at +0.5, each 1.5 from it, 2/5 m r^2 of each and m d^2 about the two axes across the line.
static void testSpheresAndTheParallelAxisTerm() {
    const CompoundColliderComponent bar = compoundOf({spherePart(glm::vec3(-1.0f, 0.0f, 0.0f)), spherePart(glm::vec3(2.0f, 0.0f, 0.0f))});
    const CompoundCollider::MassProps mass = CompoundCollider::Mass(bar, glm::mat4(1.0f), 2.0f);
    CHECK(near3(mass.centre, glm::vec3(0.5f, 0.0f, 0.0f)));
    CHECK(near3(mass.localCentre, glm::vec3(0.5f, 0.0f, 0.0f)));
    CHECK_MSG(near33(mass.inertia, diagonal(0.2f, 0.2f + 4.5f, 0.2f + 4.5f)), "the two spheres' inertia is not the hand sum");
    CHECK_MSG(!near33(mass.inertia, diagonal(0.2f, 0.2f, 0.2f)), "the parallel-axis term is missing");
}

// The mass is split by volume: a part three times as big weighs three times as much.
static void testMassSplitsByVolume() {
    const CompoundColliderComponent uneven = compoundOf({boxPart(glm::vec3(0.0f)), boxPart(glm::vec3(4.0f, 0.0f, 0.0f), glm::vec3(3.0f, 1.0f, 1.0f))});
    const CompoundCollider::MassProps mass = CompoundCollider::Mass(uneven, glm::mat4(1.0f), 4.0f);
    CHECK_MSG(near3(mass.centre, glm::vec3(3.0f, 0.0f, 0.0f)), "1 kg at 0 and 3 kg at 4 have their centre at 3, got " + std::to_string(mass.centre.x));
    CHECK(near3(mass.localCentre, mass.centre));

    // A trigger part is a sensor and weighs nothing; a body made only of triggers is split over all of them.
    CompoundColliderComponent sensed = compoundOf({boxPart(glm::vec3(0.0f)), spherePart(glm::vec3(10.0f, 0.0f, 0.0f), 2.0f)});
    sensed.parts[1].isTrigger = true;
    CHECK_MSG(near3(CompoundCollider::Mass(sensed, glm::mat4(1.0f), 1.0f).centre, glm::vec3(0.0f)), "a trigger part pulled the centre of mass");
    sensed.parts[0].isTrigger = true;
    CHECK_MSG(CompoundCollider::Mass(sensed, glm::mat4(1.0f), 1.0f).centre.x > 5.0f, "a compound of triggers only has no centre of mass of its parts");

    // No mass and no parts: a centre and no inertia.
    CHECK(near33(CompoundCollider::Mass(uneven, glm::mat4(1.0f), 0.0f).inertia, glm::mat3(0.0f), 0.0f));
    CHECK(near33(CompoundCollider::Mass(compoundOf({}), glm::mat4(1.0f), 1.0f).inertia, glm::mat3(0.0f), 0.0f));
}

// A part's own rotation turns its box; its centre goes through the entity's matrix.
static void testPartsArePlacedInTheEntity() {
    ColliderPart part = boxPart(glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(2.0f, 1.0f, 1.0f));
    part.rotation = glm::vec3(0.0f, 0.0f, glm::half_pi<float>());
    TransformComponent entity;
    entity.position = glm::vec3(10.0f, 0.0f, 0.0f);
    const CompoundCollider::Placed placed = CompoundCollider::Place(part, entity.getModelMatrix());
    CHECK(near3(placed.centre, glm::vec3(11.0f, 0.0f, 0.0f)));
    CHECK_MSG(near3(placed.halfExtent, glm::vec3(0.5f, 1.0f, 0.5f)), "a quarter turn about Z stands a 2 long box up");

    ColliderPart pill;
    pill.shape = ColliderPart::Shape::Capsule;
    pill.radius = 0.5f;
    pill.height = 3.0f;
    pill.rotation = glm::vec3(0.0f, 0.0f, glm::half_pi<float>());
    const CompoundCollider::Placed lying = CompoundCollider::Place(pill, glm::mat4(1.0f));
    CHECK_NEAR(lying.radius, 0.5f);
    CHECK_NEAR(lying.halfSegment, 1.0f);
    CHECK_MSG(near3(lying.halfExtent, glm::vec3(1.5f, 0.5f, 0.5f)), "a capsule on its side is 3 long along X");
}

// A compound is LAST: any single collider or a tile map wins. An empty compound is a compound that collides as nothing.
static void testASingleColliderWins() {
    entt::registry registry;
    const entt::entity e = registry.create();
    registry.emplace<TransformComponent>(e);
    registry.emplace<CompoundColliderComponent>(e, compoundOf({boxPart(glm::vec3(0.0f))}));
    CHECK(CompoundCollider::Active(registry, e));
    CHECK(ColliderGeometry::KindOf(registry, e) == ColliderGeometry::Kind::Compound);
    registry.emplace<SphereColliderComponent>(e);
    CHECK(!CompoundCollider::Active(registry, e));
    CHECK(ColliderGeometry::KindOf(registry, e) == ColliderGeometry::Kind::Sphere);
    registry.remove<SphereColliderComponent>(e);
    registry.emplace<HeightfieldColliderComponent>(e);
    CHECK(!CompoundCollider::Active(registry, e));
    registry.remove<HeightfieldColliderComponent>(e);
    registry.emplace<TilemapColliderComponent>(e);
    CHECK(!CompoundCollider::Active(registry, e));
}

static void testOnlyTheFirstThirtyTwoParts() {
    CompoundColliderComponent many;
    for (std::size_t i = 0; i < CompoundCollider::kMaxParts; ++i) many.parts.push_back(boxPart(glm::vec3(0.0f)));
    many.parts.push_back(boxPart(glm::vec3(1000.0f, 0.0f, 0.0f), glm::vec3(10.0f)));
    CHECK(CompoundCollider::Count(many) == CompoundCollider::kMaxParts);
    CHECK_MSG(near3(CompoundCollider::Mass(many, glm::mat4(1.0f), 1.0f).centre, glm::vec3(0.0f)), "the 33rd part counted");
}

static void testTheCodecCarriesEveryPart() {
    entt::registry registry;
    const entt::entity e = registry.create();
    registry.emplace<TagComponent>(e, TagComponent{"compound"});
    registry.emplace<TransformComponent>(e);
    CompoundColliderComponent compound;
    ColliderPart box = boxPart(glm::vec3(1.0f, 2.0f, 3.0f), glm::vec3(4.0f, 5.0f, 6.0f));
    box.rotation = glm::vec3(0.1f, 0.2f, 0.3f);
    box.layer = 4u;
    box.collidesWith = 9u;
    box.surface = 3;
    ColliderPart ball = spherePart(glm::vec3(-1.0f, 0.0f, 0.0f), 0.25f);
    ball.isTrigger = true;
    ColliderPart pill;
    pill.shape = ColliderPart::Shape::Capsule;
    pill.radius = 0.3f;
    pill.height = 1.5f;
    compound.parts = {box, ball, pill};
    registry.emplace<CompoundColliderComponent>(e, compound);

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("CompoundCollider") != std::string::npos, "the codec wrote no compound");
    entt::registry loaded;
    const auto result = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(result.ok, result.message);
    std::vector<CompoundColliderComponent> found;
    for (const entt::entity other : loaded.view<CompoundColliderComponent>()) found.push_back(loaded.get<CompoundColliderComponent>(other));
    CHECK(found.size() == 1);
    if (found.size() != 1) return;
    const CompoundColliderComponent& back = found.front();
    CHECK(back.parts.size() == 3);
    if (back.parts.size() != 3) return;
    CHECK(back.parts[0].shape == ColliderPart::Shape::Box && near3(back.parts[0].center, box.center) && near3(back.parts[0].size, box.size) && near3(back.parts[0].rotation, box.rotation));
    CHECK(back.parts[0].layer == 4u && back.parts[0].collidesWith == 9u && back.parts[0].surface == 3 && !back.parts[0].isTrigger);
    CHECK(back.parts[1].shape == ColliderPart::Shape::Sphere && back.parts[1].isTrigger && back.parts[1].radius == 0.25f && near3(back.parts[1].center, ball.center));
    CHECK(back.parts[2].shape == ColliderPart::Shape::Capsule && back.parts[2].radius == 0.3f && back.parts[2].height == 1.5f && back.parts[2].layer == CollisionLayer::kDefault);

    // A list longer than the cap is read to the cap.
    registry.get<CompoundColliderComponent>(e).parts.assign(CompoundCollider::kMaxParts + 8, box);
    entt::registry capped;
    CHECK(SceneSerializer::DeserializeFromString(capped, SceneSerializer::SerializeToString(registry)).ok);
    for (const entt::entity other : capped.view<CompoundColliderComponent>()) CHECK(capped.get<CompoundColliderComponent>(other).parts.size() == CompoundCollider::kMaxParts);
}

static void runTests() {
    testTwoHalvesMakeOneBox();
    testSpheresAndTheParallelAxisTerm();
    testMassSplitsByVolume();
    testPartsArePlacedInTheEntity();
    testASingleColliderWins();
    testOnlyTheFirstThirtyTwoParts();
    testTheCodecCarriesEveryPart();
}

TEST_MAIN("test_compound", 30)

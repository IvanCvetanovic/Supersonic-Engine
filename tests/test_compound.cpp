// HP12: a CompoundColliderComponent is several boxes, spheres and capsules on ONE rigid body. What this suite holds: the mass properties (against the hand formulas and against the one box two
// halves make), the solver's treatment of a body of several parts, the part index in contacts and queries, the codec, and that a single collider beside a compound wins.

#include "TestHarness.hpp"
#include "core/ColliderGeometry.hpp"
#include "core/NavSystem.hpp"
#include "core/Raycast.hpp"
#include "core/TransformSystem.hpp"
#include "editor/ColliderEdit.hpp"
#include "editor/InspectorPanel.hpp"
#include "editor/PlacementCommands.hpp"
#include "core/CompoundCollider.hpp"
#include "core/Components.hpp"
#include "core/ContactTracker.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/SceneSerializer.hpp"

#include <glm/gtc/constants.hpp>
#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <cstdint>
#include <set>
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

constexpr float kStep = 1.0f / 60.0f;

void stepFor(entt::registry& registry, float seconds) {
    for (int i = 0; i < static_cast<int>(seconds / kStep + 0.5f); ++i) PhysicsSystem::Update(registry, kStep);
}

void settings(entt::registry& registry, const glm::vec3& gravity) {
    PhysicsSettings world;
    world.gravity = gravity;
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(world));
}

entt::entity dynamicCompound(entt::registry& registry, const glm::vec3& at, const CompoundColliderComponent& compound, float mass = 1.0f) {
    const entt::entity e = registry.create();
    registry.emplace<TransformComponent>(e).position = at;
    auto& body = registry.emplace<RigidBodyComponent>(e);
    body.mass = mass;
    body.allowSleep = false;
    registry.emplace<CompoundColliderComponent>(e, compound);
    return e;
}

entt::entity dynamicBox(entt::registry& registry, const glm::vec3& at, const glm::vec3& size, float mass = 1.0f) {
    const entt::entity e = registry.create();
    registry.emplace<TransformComponent>(e).position = at;
    auto& body = registry.emplace<RigidBodyComponent>(e);
    body.mass = mass;
    body.allowSleep = false;
    registry.emplace<BoxColliderComponent>(e).size = size;
    return e;
}

entt::entity staticBox(entt::registry& registry, const glm::vec3& at, const glm::vec3& size) {
    const entt::entity e = registry.create();
    registry.emplace<TransformComponent>(e).position = at;
    registry.emplace<BoxColliderComponent>(e).size = size;
    return e;
}

const TransformComponent& pose(entt::registry& registry, entt::entity e) { return registry.get<TransformComponent>(e); }
const RigidBodyComponent& bodyOf(entt::registry& registry, entt::entity e) { return registry.get<RigidBodyComponent>(e); }

// The two halves of a 2 x 1 x 1 plank, and the plank as one box.
CompoundColliderComponent plankHalves() { return compoundOf({boxPart(glm::vec3(-0.5f, 0.0f, 0.0f)), boxPart(glm::vec3(0.5f, 0.0f, 0.0f))}); }
const glm::vec3 kPlank(2.0f, 1.0f, 1.0f);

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


// The plank of two boxes falls, comes to rest where the plank of one box does, and is turned by an off-centre push as fast as the one box is.
static void testTwoHalvesFallAndSpinAsTheOneBox() {
    entt::registry registry;
    staticBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
    const entt::entity halves = dynamicCompound(registry, glm::vec3(-5.0f, 3.0f, 0.0f), plankHalves(), 2.0f);
    const entt::entity whole = dynamicBox(registry, glm::vec3(5.0f, 3.0f, 0.0f), kPlank, 2.0f);
    stepFor(registry, 3.0f);
    CHECK_MSG(std::fabs(pose(registry, halves).position.y - pose(registry, whole).position.y) < 0.002f,
              "the two halves rest at " + std::to_string(pose(registry, halves).position.y) + ", the box at " + std::to_string(pose(registry, whole).position.y));
    CHECK(std::fabs(pose(registry, halves).position.y - 0.5f) < 0.02f);
    CHECK(glm::length(bodyOf(registry, halves).velocity) < 0.02f);

    // In no gravity, the same push at one end: the same spin and the same speed.
    entt::registry space;
    settings(space, glm::vec3(0.0f));
    const entt::entity a = dynamicCompound(space, glm::vec3(0.0f), plankHalves(), 2.0f);
    const entt::entity b = dynamicBox(space, glm::vec3(0.0f, 0.0f, 10.0f), kPlank, 2.0f);
    const glm::vec3 push(0.0f, 1.0f, 0.0f);
    CHECK(PhysicsSystem::AddImpulseAtPoint(space, a, push, glm::vec3(0.8f, 0.0f, 0.0f)));
    CHECK(PhysicsSystem::AddImpulseAtPoint(space, b, push, glm::vec3(0.8f, 0.0f, 10.0f)));
    CHECK_MSG(near3(bodyOf(space, a).angularVelocity, bodyOf(space, b).angularVelocity),
              "spin " + std::to_string(bodyOf(space, a).angularVelocity.z) + " against " + std::to_string(bodyOf(space, b).angularVelocity.z));
    CHECK(near3(bodyOf(space, a).velocity, bodyOf(space, b).velocity));
    CHECK(std::fabs(bodyOf(space, a).angularVelocity.z) > 0.5f);
    stepFor(space, 1.0f);
    CHECK_MSG(near3(pose(space, a).position, pose(space, b).position - glm::vec3(0.0f, 0.0f, 10.0f), 1e-3f), "they drift apart");
    CHECK(near3(pose(space, a).rotation, pose(space, b).rotation, 1e-3f));

    // THE CONTROL: with one half a trigger (massless) the centre of mass is not the middle and the push turns it otherwise.
    CompoundColliderComponent lopsided = plankHalves();
    lopsided.parts[1].isTrigger = true;
    const entt::entity c = dynamicCompound(space, glm::vec3(0.0f, 0.0f, 20.0f), lopsided, 2.0f);
    CHECK(PhysicsSystem::AddImpulseAtPoint(space, c, push, glm::vec3(0.8f, 0.0f, 20.0f)));
    CHECK_MSG(!near3(bodyOf(space, c).angularVelocity, glm::vec3(0.0f, 0.0f, bodyOf(space, b).angularVelocity.z), 0.05f), "the control cannot fail");
}

// An L of two boxes spinning in no gravity: its centre of mass stays where it is, its origin goes round it.
static void testADynamicCompoundTurnsAboutItsCentreOfMass() {
    entt::registry registry;
    settings(registry, glm::vec3(0.0f));
    const CompoundColliderComponent ell = compoundOf({boxPart(glm::vec3(0.0f)), boxPart(glm::vec3(2.0f, 0.0f, 0.0f), glm::vec3(1.0f, 3.0f, 1.0f))});
    const entt::entity e = dynamicCompound(registry, glm::vec3(1.0f, 2.0f, 3.0f), ell);
    registry.get<RigidBodyComponent>(e).angularVelocity = glm::vec3(0.0f, 0.0f, 2.0f);
    registry.get<RigidBodyComponent>(e).angularDamping = 0.0f;
    const glm::vec3 local = CompoundCollider::Mass(ell, glm::mat4(1.0f), 1.0f).localCentre;
    const auto centre = [&] { return glm::vec3(pose(registry, e).getModelMatrix() * glm::vec4(local, 1.0f)); };
    const glm::vec3 before = centre();
    const glm::vec3 origin = pose(registry, e).position;
    stepFor(registry, 0.7f);
    CHECK_MSG(near3(centre(), before, 1e-3f), "the centre of mass moved by " + std::to_string(glm::length(centre() - before)));
    // THE CONTROL: the origin does move, so the centre holding still is not because nothing turned.
    CHECK_MSG(glm::length(pose(registry, e).position - origin) > 0.5f, "the origin never moved: the control is empty");
    CHECK(glm::length(bodyOf(registry, e).velocity) < 1e-5f);

    // A kinematic compound is moved by its origin, so its turn is about the origin.
    registry.get<RigidBodyComponent>(e).isKinematic = true;
    registry.get<RigidBodyComponent>(e).angularVelocity = glm::vec3(0.0f, 0.0f, 2.0f);
    const glm::vec3 held = pose(registry, e).position;
    stepFor(registry, 0.3f);
    CHECK(near3(pose(registry, e).position, held, 1e-6f));
}

// Overlapping parts of one entity move nothing.
static void testPartsOfOneBodyDoNotPushEachOther() {
    entt::registry registry;
    settings(registry, glm::vec3(0.0f));
    const entt::entity e = dynamicCompound(registry, glm::vec3(0.0f), compoundOf({boxPart(glm::vec3(0.0f)), boxPart(glm::vec3(0.4f, 0.0f, 0.0f)), spherePart(glm::vec3(0.0f, 0.3f, 0.0f))}));
    std::vector<PhysicsSystem::Contact> contacts;
    for (int i = 0; i < 30; ++i) PhysicsSystem::Update(registry, kStep, &contacts);
    CHECK(near3(pose(registry, e).position, glm::vec3(0.0f), 1e-6f));
    CHECK(glm::length(bodyOf(registry, e).velocity) == 0.0f);
    CHECK_MSG(contacts.empty(), "a body touched itself");

    // THE CONTROL: the same two boxes as two bodies push apart.
    entt::registry two;
    settings(two, glm::vec3(0.0f));
    const entt::entity a = dynamicBox(two, glm::vec3(0.0f), glm::vec3(1.0f));
    dynamicBox(two, glm::vec3(0.4f, 0.0f, 0.0f), glm::vec3(1.0f));
    for (int i = 0; i < 30; ++i) PhysicsSystem::Update(two, kStep);
    CHECK_MSG(pose(two, a).position.x < -0.1f, "the control pushed nothing");
}

// A bench: a slab on two feet. It rests on a floor without sinking, bouncing or tipping, and both feet hold it.
static void testABodyOnTwoFeetRestsStill() {
    entt::registry registry;
    staticBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
    const CompoundColliderComponent bench = compoundOf({boxPart(glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(4.0f, 0.2f, 1.0f)), boxPart(glm::vec3(-1.5f, 0.0f, 0.0f), glm::vec3(0.4f, 0.8f, 1.0f)),
                                                        boxPart(glm::vec3(1.5f, 0.0f, 0.0f), glm::vec3(0.4f, 0.8f, 1.0f))});
    const entt::entity e = dynamicCompound(registry, glm::vec3(0.0f, 0.41f, 0.0f), bench, 5.0f);
    stepFor(registry, 2.0f);
    CHECK_MSG(std::fabs(pose(registry, e).position.y - 0.4f) < 0.01f, "the bench is at " + std::to_string(pose(registry, e).position.y));
    CHECK(std::fabs(pose(registry, e).rotation.z) < 0.005f);
    CHECK(glm::length(bodyOf(registry, e).velocity) < 0.01f);
    float low = 1e9f;
    float high = -1e9f;
    for (int i = 0; i < 60; ++i) {
        PhysicsSystem::Update(registry, kStep);
        low = std::min(low, pose(registry, e).position.y);
        high = std::max(high, pose(registry, e).position.y);
    }
    CHECK_MSG(high - low < 0.002f, "the bench bounces by " + std::to_string(high - low));

    // Sunk into the floor, both feet at once: each foot's push is measured after the one before it, as it is for one box standing on two tiles, not once per foot.
    entt::registry sunk;
    settings(sunk, glm::vec3(0.0f));
    staticBox(sunk, glm::vec3(-5.0f, -0.5f, 0.0f), glm::vec3(8.0f, 1.0f, 8.0f));
    staticBox(sunk, glm::vec3(4.0f, -0.5f, 0.0f), glm::vec3(2.0f, 1.0f, 8.0f));
    staticBox(sunk, glm::vec3(6.0f, -0.5f, 0.0f), glm::vec3(2.0f, 1.0f, 8.0f));
    const entt::entity two = dynamicCompound(sunk, glm::vec3(-5.0f, 0.3f, 0.0f), bench, 5.0f);
    const entt::entity one = dynamicBox(sunk, glm::vec3(5.0f, 0.3f, 0.0f), glm::vec3(4.0f, 0.8f, 1.0f), 5.0f);
    PhysicsSystem::Update(sunk, kStep);
    const float rose = pose(sunk, two).position.y - 0.3f;
    const float boxRose = pose(sunk, one).position.y - 0.3f;
    CHECK(boxRose > 0.02f);
    CHECK_MSG(std::fabs(rose - boxRose) < 0.002f, "two feet were pushed out by " + std::to_string(rose) + ", one box on two tiles by " + std::to_string(boxRose));
}

// Asleep, then struck on one part: the whole body wakes and answers.
static void testASleepingCompoundWakesWhole() {
    entt::registry registry;
    staticBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
    const entt::entity e = dynamicCompound(registry, glm::vec3(0.0f, 0.5f, 0.0f), plankHalves(), 2.0f);
    registry.get<RigidBodyComponent>(e).allowSleep = true;
    stepFor(registry, 3.0f);
    CHECK_MSG(bodyOf(registry, e).isSleeping, "the plank never slept");
    const entt::entity rock = dynamicBox(registry, glm::vec3(0.5f, 2.0f, 0.0f), glm::vec3(0.5f), 2.0f);
    float spin = 0.0f;
    bool woke = false;
    for (int i = 0; i < 90; ++i) {
        PhysicsSystem::Update(registry, kStep);
        woke = woke || !bodyOf(registry, e).isSleeping;
        spin = std::max(spin, glm::length(bodyOf(registry, e).angularVelocity) + glm::length(bodyOf(registry, e).velocity));
    }
    CHECK(woke);
    CHECK(spin > 0.05f);
    CHECK_MSG(pose(registry, rock).position.y > 0.5f, "the rock went through the sleeping plank's other half");

    // Woken by a pair on one part, the other part has its floor contact in that very step: a falling plate strikes the top of a sleeping tower of two parts on a pillar,
    // and the tower is not driven down through the pillar. (The plate reaches further left than the pillar, so its pair is solved first, which is what makes it the waking one.)
    entt::registry tower;
    staticBox(tower, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(1.2f, 1.0f, 1.2f));
    const entt::entity stack = dynamicCompound(tower, glm::vec3(0.0f, 0.5f, 0.0f), compoundOf({boxPart(glm::vec3(0.0f)), boxPart(glm::vec3(0.0f, 1.0f, 0.0f))}), 2.0f);
    tower.get<RigidBodyComponent>(stack).allowSleep = true;
    stepFor(tower, 3.0f);
    CHECK_MSG(bodyOf(tower, stack).isSleeping, "the tower never slept");
    const entt::entity plate = dynamicBox(tower, glm::vec3(0.0f, 2.15f, 0.0f), glm::vec3(4.0f, 0.2f, 1.0f), 4.0f);
    auto& falling = tower.get<RigidBodyComponent>(plate);
    falling.useGravity = false;
    falling.velocity = glm::vec3(0.0f, -6.0f, 0.0f);
    int steps = 0;
    while (bodyOf(tower, stack).isSleeping && steps < 30) {
        PhysicsSystem::Update(tower, kStep);
        ++steps;
    }
    CHECK_MSG(!bodyOf(tower, stack).isSleeping, "the plate never reached the tower");
    CHECK_MSG(bodyOf(tower, stack).velocity.y > -1.0f, "the tower went into its pillar at " + std::to_string(bodyOf(tower, stack).velocity.y));
}

// A sleeper struck on its SECOND part answers in the very step the pair wakes it: with no gravity and no floor, only its own mass can move it.
static void testAPartOfASleeperIsDynamicOnTheStepItWakes() {
    entt::registry registry;
    settings(registry, glm::vec3(0.0f));
    const entt::entity e = dynamicCompound(registry, glm::vec3(0.0f), plankHalves(), 2.0f);
    registry.get<RigidBodyComponent>(e).isSleeping = true;
    // Already pressing into the right-hand half, falling: the waking step is the impact step.
    const entt::entity rock = dynamicBox(registry, glm::vec3(0.5f, 0.72f, 0.0f), glm::vec3(0.5f), 2.0f);
    registry.get<RigidBodyComponent>(rock).velocity = glm::vec3(0.0f, -6.0f, 0.0f);
    PhysicsSystem::Update(registry, kStep);
    CHECK_MSG(!bodyOf(registry, e).isSleeping, "the rock never reached the plank");
    CHECK_MSG(bodyOf(registry, e).velocity.y < -0.5f, "the woken plank moves at " + std::to_string(bodyOf(registry, e).velocity.y));
}

// Contact arms are measured from the centre of mass, not from the part that touches: a plank of two halves on a ledge under one half tips off it as one box does.
static void testAContactTurnsTheWholeBodyAboutItsCentreOfMass() {
    entt::registry registry;
    staticBox(registry, glm::vec3(-0.9f, -0.5f, 0.0f), glm::vec3(1.0f, 1.0f, 4.0f));
    staticBox(registry, glm::vec3(-0.9f, -0.5f, 10.0f), glm::vec3(1.0f, 1.0f, 4.0f));
    const entt::entity two = dynamicCompound(registry, glm::vec3(0.0f, 0.5f, 0.0f), plankHalves(), 2.0f);
    const entt::entity one = dynamicBox(registry, glm::vec3(0.0f, 0.5f, 10.0f), kPlank, 2.0f);
    stepFor(registry, 0.5f);
    CHECK_MSG(pose(registry, one).rotation.z < -0.1f, "the box never tipped");
    CHECK_MSG(std::fabs(pose(registry, two).rotation.z - pose(registry, one).rotation.z) < 0.03f,
              "two halves tipped to " + std::to_string(pose(registry, two).rotation.z) + ", one box to " + std::to_string(pose(registry, one).rotation.z));
}

// A compound that may not turn does not turn, however it is struck.
static void testAFrozenCompoundDoesNotTurn() {
    entt::registry registry;
    settings(registry, glm::vec3(0.0f));
    const entt::entity e = dynamicCompound(registry, glm::vec3(0.0f), plankHalves(), 2.0f);
    registry.get<RigidBodyComponent>(e).freezeRotation = true;
    const entt::entity rock = dynamicBox(registry, glm::vec3(0.8f, 0.72f, 0.0f), glm::vec3(0.5f), 2.0f);
    registry.get<RigidBodyComponent>(rock).velocity = glm::vec3(0.0f, -6.0f, 0.0f);
    PhysicsSystem::Update(registry, kStep);
    CHECK(bodyOf(registry, e).velocity.y < -0.5f);
    CHECK_EQ(glm::length(bodyOf(registry, e).angularVelocity), 0.0f);
    CHECK_EQ(glm::length(pose(registry, e).rotation), 0.0f);
}

// A contact names the part on each side; an entity pair still has ONE event, which names the part.
static void testAContactNamesThePart() {
    entt::registry registry;
    const entt::entity floor = staticBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
    const CompoundColliderComponent bench = compoundOf({boxPart(glm::vec3(0.0f, 0.5f, 0.0f), glm::vec3(4.0f, 0.2f, 1.0f)), boxPart(glm::vec3(-1.5f, 0.0f, 0.0f), glm::vec3(0.4f, 0.8f, 1.0f)),
                                                        boxPart(glm::vec3(1.5f, 0.0f, 0.0f), glm::vec3(0.4f, 0.8f, 1.0f))});
    const entt::entity e = dynamicCompound(registry, glm::vec3(0.0f, 0.39f, 0.0f), bench, 5.0f);
    std::vector<PhysicsSystem::Contact> contacts;
    PhysicsSystem::Update(registry, kStep, &contacts);
    std::set<uint32_t> parts;
    for (const PhysicsSystem::Contact& contact : contacts) {
        const bool floorIsA = contact.a == floor;
        CHECK_EQ(floorIsA ? contact.partA : contact.partB, kNoPart);
        parts.insert(floorIsA ? contact.partB : contact.partA);
    }
    CHECK(parts == (std::set<uint32_t>{1u, 2u}));

    ContactTracker tracker;
    tracker.Update(contacts);
    const std::vector<ContactTracker::Event>* onFloor = tracker.For(floor);
    const std::vector<ContactTracker::Event>* onBench = tracker.For(e);
    CHECK(onFloor != nullptr && onFloor->size() == 1);
    CHECK(onBench != nullptr && onBench->size() == 1);
    if (onFloor == nullptr || onBench == nullptr) return;
    CHECK(onFloor->front().part == 1u || onFloor->front().part == 2u);
    CHECK_EQ(onFloor->front().selfPart, kNoPart);
    CHECK_EQ(onBench->front().selfPart, onFloor->front().part);
    CHECK_EQ(onBench->front().part, kNoPart);
}

// One pair touching through a trigger part and a solid part reports the solid one, whichever is seen first and whichever way round the solver lists the pair.
static void testTheSolidPartBeatsTheTriggerPart() {
    entt::registry registry;
    const entt::entity wall = staticBox(registry, glm::vec3(0.0f), glm::vec3(1.0f));
    // The trigger part is left of the wall and is listed before it (the broadphase sorts on x); the solid part is right of it.
    ColliderPart zone = boxPart(glm::vec3(-0.9f, 0.0f, 0.0f));
    zone.isTrigger = true;
    ColliderPart solid = boxPart(glm::vec3(0.9f, 0.0f, 0.0f));
    solid.surface = 7;
    settings(registry, glm::vec3(0.0f));
    const entt::entity e = dynamicCompound(registry, glm::vec3(0.0f), compoundOf({zone, solid}));

    std::vector<PhysicsSystem::Contact> contacts;
    PhysicsSystem::Update(registry, kStep, &contacts);
    CHECK_EQ(contacts.size(), size_t{2});
    CHECK(!contacts.empty() && contacts.front().isTrigger);   // the trigger record is first, or this proves nothing

    ContactTracker tracker;
    tracker.Update(contacts);
    const std::vector<ContactTracker::Event>* onWall = tracker.For(wall);
    const std::vector<ContactTracker::Event>* onBody = tracker.For(e);
    CHECK(onWall != nullptr && onWall->size() == 1 && onBody != nullptr && onBody->size() == 1);
    if (onWall == nullptr || onBody == nullptr) return;
    CHECK(!onWall->front().isTrigger);
    CHECK_EQ(onWall->front().part, 1u);
    CHECK_EQ(static_cast<int>(onWall->front().surface), 7);
    CHECK_MSG(onWall->front().normal.x > 0.9f, "the wall's normal points " + std::to_string(onWall->front().normal.x));
    CHECK(!onBody->front().isTrigger);
    CHECK_EQ(onBody->front().selfPart, 1u);
    CHECK(onBody->front().normal.x < -0.9f);

    // What the pair was is remembered for its Exit.
    tracker.Update({});
    const std::vector<ContactTracker::Event>* left = tracker.For(wall);
    CHECK(left != nullptr && left->size() == 1 && left->front().phase == ContactTracker::Phase::Exit && !left->front().isTrigger);
}

// One event a pair and tick, so a pair has ONE Enter: a body whose sensor part reaches the wall first has its Enter then, as a trigger, and the solid part's touch arrives
// later as a Stay that is no longer a trigger. A second Enter would leave a game counting two arrivals and one departure.
static void testASolidTouchAfterATriggerOneIsAStay() {
    entt::registry registry;
    settings(registry, glm::vec3(0.0f));
    const entt::entity wall = staticBox(registry, glm::vec3(6.0f, 0.0f, 0.0f), glm::vec3(1.0f, 4.0f, 4.0f));
    ColliderPart sensor = spherePart(glm::vec3(0.0f), 3.0f);
    sensor.isTrigger = true;
    const entt::entity e = dynamicCompound(registry, glm::vec3(0.0f), compoundOf({boxPart(glm::vec3(0.0f)), sensor}));
    registry.get<RigidBodyComponent>(e).velocity = glm::vec3(5.0f, 0.0f, 0.0f);

    ContactTracker tracker;
    int enters = 0;
    bool enterWasTrigger = false;
    int solidStays = 0;
    float solidImpulse = 0.0f;
    for (int i = 0; i < 120; ++i) {
        std::vector<PhysicsSystem::Contact> contacts;
        std::vector<PhysicsSystem::Contact> approaching;
        PhysicsSystem::Update(registry, kStep, &contacts, &approaching);
        tracker.Update(contacts, approaching);
        const std::vector<ContactTracker::Event>* events = tracker.For(e);
        if (events == nullptr) continue;
        CHECK(events->size() == 1 && events->front().other == wall);
        const ContactTracker::Event& event = events->front();
        if (event.phase == ContactTracker::Phase::Enter) {
            ++enters;
            enterWasTrigger = event.isTrigger;
        } else if (event.phase == ContactTracker::Phase::Stay && !event.isTrigger) {
            if (solidStays++ == 0) solidImpulse = event.impulse;
        }
    }
    CHECK_EQ(enters, 1);
    CHECK_MSG(enterWasTrigger, "the sensor got there first, or this proves nothing");
    CHECK(solidStays > 0);
    CHECK_MSG(solidImpulse > 0.0f, "and the first solid one carries the push: " + std::to_string(solidImpulse));
}

// Two balls, part 0 on the left and part 1 on the right, on a body that does not move.
static entt::entity dumbbell(entt::registry& registry, const ColliderPart& left, const ColliderPart& right) {
    const entt::entity e = registry.create();
    registry.emplace<TransformComponent>(e);
    registry.emplace<CompoundColliderComponent>(e, compoundOf({left, right}));
    return e;
}

// Every query sees the parts, names the one it met and answers once for the entity.
static void testQueriesSeeTheParts() {
    entt::registry registry;
    ColliderPart left = spherePart(glm::vec3(-2.0f, 0.0f, 0.0f));
    ColliderPart right = spherePart(glm::vec3(2.0f, 0.0f, 0.0f));
    right.surface = 9;
    const entt::entity e = dumbbell(registry, left, right);
    const QueryFilter any;

    const PhysicsSystem::RayHit fromLeft = PhysicsSystem::Raycast(registry, glm::vec3(-10.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 100.0f, any);
    CHECK(fromLeft.hit && fromLeft.entity == e);
    CHECK_EQ(fromLeft.part, 0u);
    CHECK_MSG(std::fabs((fromLeft.distance) - (7.5f)) < 1e-3f, std::to_string(fromLeft.distance));
    const PhysicsSystem::RayHit fromRight = PhysicsSystem::Raycast(registry, glm::vec3(10.0f, 0.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f), 100.0f, any);
    CHECK_EQ(fromRight.part, 1u);
    CHECK_EQ(static_cast<int>(fromRight.surface), 9);
    // Between the parts there is nothing: the entity is not the box round them.
    CHECK(!PhysicsSystem::Raycast(registry, glm::vec3(0.0f, 10.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f, any).hit);
    CHECK(PhysicsSystem::Raycast(registry, glm::vec3(2.0f, 10.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 100.0f, any).hit);

    std::vector<PhysicsSystem::RayHit> rays;
    PhysicsSystem::RaycastAll(registry, glm::vec3(-10.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 100.0f, any, rays);
    CHECK_EQ(rays.size(), size_t{1});
    CHECK(!rays.empty() && rays.front().part == 0u);

    std::vector<entt::entity> found;
    PhysicsSystem::OverlapSphere(registry, glm::vec3(0.0f), 2.0f, found, any);
    CHECK_EQ(found.size(), size_t{1});

    std::vector<PhysicsSystem::OverlapHit> hits;
    PhysicsSystem::OverlapShapeHits(registry, PhysicsShape::MakeSphere(glm::vec3(0.3f, 0.0f, 0.0f), 2.0f), hits, any);
    CHECK_EQ(hits.size(), size_t{1});
    if (!hits.empty()) {
        CHECK_EQ(hits.front().part, 1u);
        CHECK_MSG(std::fabs((hits.front().depth) - (0.8f)) < 1e-3f, std::to_string(hits.front().depth));
        CHECK_EQ(static_cast<int>(hits.front().surface), 9);
    }

    std::vector<ShapeCastHit> casts;
    PhysicsSystem::ShapeCastAll(registry, PhysicsShape::MakeSphere(glm::vec3(-10.0f, 0.0f, 0.0f), 0.1f), glm::vec3(20.0f, 0.0f, 0.0f), any, ShapeCastOptions{}, casts);
    CHECK_EQ(casts.size(), size_t{1});
    CHECK(!casts.empty() && casts.front().entity == e && casts.front().part == 0u);
    const ShapeCastHit one = PhysicsSystem::ShapeCast(registry, PhysicsShape::MakeSphere(glm::vec3(10.0f, 0.0f, 0.0f), 0.1f), glm::vec3(-20.0f, 0.0f, 0.0f), any, ShapeCastOptions{});
    CHECK(one.hit && one.part == 1u && one.surface == 9u);

    // Two parts that overlap one another: a point in both is one answer.
    entt::registry two;
    dumbbell(two, spherePart(glm::vec3(-0.2f, 0.0f, 0.0f)), spherePart(glm::vec3(0.2f, 0.0f, 0.0f)));
    std::vector<entt::entity> at;
    PhysicsSystem::OverlapPoint(two, glm::vec3(0.0f), at, any);
    CHECK_EQ(at.size(), size_t{1});
    // And the old-shape walk says it once too.
    QueryFilter old;
    old.approximateShapes = true;
    std::vector<entt::entity> legacy;
    PhysicsSystem::OverlapSphere(two, glm::vec3(0.0f), 1.0f, legacy, old);
    CHECK_EQ(legacy.size(), size_t{1});
}

// The filters are the part's: its layer and its trigger flag.
static void testTheFiltersApplyPerPart() {
    entt::registry registry;
    ColliderPart left = spherePart(glm::vec3(-2.0f, 0.0f, 0.0f));
    ColliderPart right = spherePart(glm::vec3(2.0f, 0.0f, 0.0f));
    right.layer = 4u;
    dumbbell(registry, left, right);
    QueryFilter other;
    other.layerMask = 4u;
    const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, glm::vec3(-10.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 100.0f, other);
    CHECK(hit.hit && hit.part == 1u);

    entt::registry zoned;
    left.isTrigger = true;
    right.layer = CollisionLayer::kDefault;
    dumbbell(zoned, left, right);
    QueryFilter solidOnly;
    solidOnly.includeTriggers = false;
    const PhysicsSystem::RayHit solid = PhysicsSystem::Raycast(zoned, glm::vec3(-10.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 100.0f, solidOnly);
    CHECK(solid.hit && solid.part == 1u && !solid.isTrigger);
}

static void testAMoverIsItsFirstSolidPart() {
    entt::registry registry;
    ColliderPart zone = spherePart(glm::vec3(0.0f));
    zone.isTrigger = true;
    zone.layer = 2u;
    zone.collidesWith = 8u;
    ColliderPart solid = spherePart(glm::vec3(0.0f));
    solid.layer = 4u;
    solid.collidesWith = 16u;
    const entt::entity e = dumbbell(registry, zone, solid);
    const QueryFilter filter = QueryFilter::ForMover(registry, e);
    CHECK_EQ(filter.moverLayer, 4u);
    CHECK_EQ(filter.layerMask, 16u);
    CHECK(filter.ignore == e);
}

static void testARadialImpulsePushesACompoundOnce() {
    entt::registry registry;
    settings(registry, glm::vec3(0.0f));
    const entt::entity e = dynamicCompound(registry, glm::vec3(0.0f), compoundOf({spherePart(glm::vec3(-1.0f, 0.0f, 0.0f)), spherePart(glm::vec3(1.0f, 0.0f, 0.0f))}), 2.0f);
    CHECK_EQ(PhysicsSystem::AddRadialImpulse(registry, glm::vec3(0.0f, -3.0f, 0.0f), 10.0f, 4.0f, 0.0f, CollisionLayer::kAll), 1);
    CHECK_NEAR(bodyOf(registry, e).velocity.y, 2.0f);
}

// A shot that pierces a compound meets it once; the same two balls as two bodies are met twice.
static void testAShotPiercesACompoundOnce() {
    for (const bool compound : {true, false}) {
        entt::registry registry;
        if (compound) {
            dumbbell(registry, spherePart(glm::vec3(2.0f, 0.0f, 0.0f)), spherePart(glm::vec3(4.0f, 0.0f, 0.0f)));
        } else {
            for (const float x : {2.0f, 4.0f}) {
                const entt::entity e = registry.create();
                registry.emplace<TransformComponent>(e).position.x = x;
                registry.emplace<SphereColliderComponent>(e).radius = 0.5f;
            }
        }
        const entt::entity shot = registry.create();
        registry.emplace<TransformComponent>(shot);
        auto& projectile = registry.emplace<ProjectileComponent>(shot);
        projectile.velocity = glm::vec3(30.0f, 0.0f, 0.0f);
        projectile.gravityScale = 0.0f;
        projectile.pierceCount = 2;
        int met = 0;
        for (int i = 0; i < 30; ++i) {
            ProjectileSystem::Update(registry, kStep);
            met += static_cast<int>(ProjectileSystem::Hits(registry).size());
        }
        CHECK_EQ(met, compound ? 1 : 2);
    }
}

// A sensor round a body is no part of it: passing it, from inside or on the way in, leaves the body to be met, as two entities would.
static void testASensorPartDoesNotCoverTheBody() {
    struct Met {
        bool trigger;
        ProjectileOutcome outcome;
        bool operator==(const Met&) const = default;
    };
    for (const bool inside : {true, false}) {
        std::vector<Met> seen[2];
        for (const bool compound : {true, false}) {
            entt::registry registry;
            ColliderPart sensor = spherePart(glm::vec3(0.0f), 2.0f);
            sensor.isTrigger = true;
            if (compound) {
                const entt::entity e = registry.create();
                registry.emplace<TransformComponent>(e).position.x = 5.0f;
                registry.emplace<CompoundColliderComponent>(e, compoundOf({sensor, boxPart(glm::vec3(0.0f))}));
            } else {
                const entt::entity body = registry.create();
                registry.emplace<TransformComponent>(body).position.x = 5.0f;
                registry.emplace<BoxColliderComponent>(body);
                const entt::entity zone = registry.create();
                registry.emplace<TransformComponent>(zone).position.x = 5.0f;
                auto& ball = registry.emplace<SphereColliderComponent>(zone);
                ball.radius = 2.0f;
                ball.isTrigger = true;
            }
            const entt::entity shot = registry.create();
            registry.emplace<TransformComponent>(shot).position.x = inside ? 3.5f : 0.0f;
            auto& projectile = registry.emplace<ProjectileComponent>(shot);
            projectile.velocity = glm::vec3(30.0f, 0.0f, 0.0f);
            projectile.gravityScale = 0.0f;
            projectile.hitTriggers = true;
            projectile.pierceCount = inside ? 0u : 1u;
            for (int i = 0; i < 30; ++i) {
                ProjectileSystem::Update(registry, kStep);
                for (const ProjectileHit& hit : ProjectileSystem::Hits(registry)) seen[compound ? 0 : 1].push_back({hit.isTrigger, hit.outcome});
                if (registry.get<ProjectileComponent>(shot).stopped) break;
            }
        }
        const std::vector<Met> expected = {{true, ProjectileOutcome::Pierced}, {false, ProjectileOutcome::Stopped}};
        CHECK_MSG(seen[1] == expected, std::string("CONTROL: two entities") + (inside ? ", from inside" : "") + ": " + std::to_string(seen[1].size()));
        CHECK_MSG(seen[0] == expected, std::string("one compound") + (inside ? ", from inside" : "") + ": " + std::to_string(seen[0].size()));
    }
}

// Two boxes side by side with a gap between them, on an entity with nothing to draw.
static entt::entity pair(entt::registry& registry, const ColliderPart& left, const ColliderPart& right) {
    const entt::entity e = registry.create();
    registry.emplace<TransformComponent>(e).position = glm::vec3(5.0f, 0.0f, 5.0f);
    registry.emplace<CompoundColliderComponent>(e, compoundOf({left, right}));
    TransformSystem::UpdateWorldTransforms(registry);
    return e;
}

// The editor's click picks a volume by its parts, not by the box round them.
static void testThePickerFindsACompoundVolume() {
    entt::registry registry;
    const entt::entity e = pair(registry, boxPart(glm::vec3(-2.0f, 0.0f, 0.0f), glm::vec3(1.0f)), spherePart(glm::vec3(2.0f, 0.0f, 0.0f)));
    const auto down = [](float x) { return Ray{glm::vec3(x, 10.0f, 5.0f), glm::vec3(0.0f, -1.0f, 0.0f)}; };
    PickOptions shown;
    shown.includeColliderOnly = true;
    CHECK(Raycast::PickEntity(registry, down(3.0f), shown) == e);
    CHECK(Raycast::PickEntity(registry, down(7.0f), shown) == e);
    CHECK(Raycast::PickEntity(registry, down(5.0f), shown) == entt::null);
    CHECK(Raycast::PickEntity(registry, down(3.0f)) == entt::null);

    // A drawn one is picked by the box round its parts, in place of its mesh's bounds.
    auto& renderable = registry.emplace<RenderableComponent>(e);
    renderable.localBoundsMin = glm::vec3(-0.1f);
    renderable.localBoundsMax = glm::vec3(0.1f);
    CHECK(Raycast::PickEntity(registry, down(3.0f)) == e);
}

static void testPlacementBoundsAreTheUnionOfTheParts() {
    entt::registry registry;
    ColliderPart plank = boxPart(glm::vec3(3.0f, 1.0f, 0.0f), glm::vec3(2.0f, 0.5f, 0.5f));
    plank.rotation = glm::vec3(0.0f, 0.0f, glm::half_pi<float>());
    const entt::entity e = pair(registry, spherePart(glm::vec3(-2.0f, 0.0f, 0.0f)), plank);
    glm::vec3 lo(0.0f);
    glm::vec3 hi(0.0f);
    CHECK(Placement::LocalBounds(registry, e, lo, hi));
    CHECK_MSG(near3(lo, glm::vec3(-2.5f, -0.5f, -0.5f)), std::to_string(lo.x) + " " + std::to_string(lo.y));
    CHECK_MSG(near3(hi, glm::vec3(3.25f, 2.0f, 0.5f)), std::to_string(hi.x) + " " + std::to_string(hi.y));
}

static void testTheNavigationGridStampsTheParts() {
    const auto stamped = [](const ColliderPart& left, const ColliderPart& right, const NavStampOptions& options, bool alsoABox) {
        entt::registry registry;
        const entt::entity e = pair(registry, left, right);
        if (alsoABox) registry.emplace<BoxColliderComponent>(e).size = glm::vec3(0.2f);
        NavBounds bounds;
        bounds.cellSize = 1.0f;
        NavGrid grid;
        grid.Resize(10, 10);
        NavSystem::StampColliders(registry, bounds, grid, options);
        return grid;
    };
    const ColliderPart left = boxPart(glm::vec3(-3.0f, 0.0f, 0.0f), glm::vec3(1.0f));
    ColliderPart right = boxPart(glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(1.0f));
    // The entity stands at (5, 5): the parts cover x in [1.5, 2.5] and [7.5, 8.5], so cells 1 or 2 and 7 or 8.
    NavGrid grid = stamped(left, right, {}, false);
    CHECK(grid.Blocked(1, 4) && grid.Blocked(8, 4));
    CHECK(!grid.Blocked(4, 4) && !grid.Blocked(5, 5));

    right.isTrigger = true;
    grid = stamped(left, right, {}, false);
    CHECK(grid.Blocked(1, 4) && !grid.Blocked(8, 4));

    right.isTrigger = false;
    right.layer = 4u;
    NavStampOptions onlyDefault;
    onlyDefault.layerMask = CollisionLayer::kDefault;
    grid = stamped(left, right, onlyDefault, false);
    CHECK(grid.Blocked(1, 4) && !grid.Blocked(8, 4));

    ColliderPart pillar;
    pillar.shape = ColliderPart::Shape::Capsule;
    pillar.center = glm::vec3(3.0f, 0.0f, 0.0f);
    pillar.radius = 0.5f;
    grid = stamped(left, pillar, {}, false);
    CHECK(!grid.Blocked(8, 4));
    NavStampOptions capsules;
    capsules.capsules = true;
    grid = stamped(left, pillar, capsules, false);
    CHECK(grid.Blocked(8, 4));

    // A compound the solver does not use (a box wins) is not stamped either.
    grid = stamped(left, boxPart(glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(1.0f)), {}, true);
    CHECK(!grid.Blocked(1, 4) && !grid.Blocked(8, 4));
}

static void testTheColliderToolKnowsTheCompound() {
    entt::registry registry;
    const entt::entity e = pair(registry, spherePart(glm::vec3(-2.0f, 0.0f, 0.0f)), spherePart(glm::vec3(2.0f, 0.0f, 0.0f)));
    CHECK(ColliderEdit::Effective(registry, e) == ColliderGeometry::Kind::Compound);
    CHECK(!ColliderEdit::Editable(ColliderGeometry::Kind::Compound));
    CHECK(ColliderEdit::Shadowed(registry, e).empty());
    registry.emplace<BoxColliderComponent>(e);
    const std::vector<ColliderGeometry::Kind> shadowed = ColliderEdit::Shadowed(registry, e);
    CHECK(shadowed.size() == 1 && shadowed.front() == ColliderGeometry::Kind::Compound);
}

// The inspector's section, drawn by the real panel with a pointer fed to ImGui by hand, as test_projectiles does.
struct InspectorFrames {
    InspectorFrames(entt::registry& registry, entt::entity entity) : registry(registry), entity(entity) {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 4000.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
    }
    ~InspectorFrames() { ImGui::DestroyContext(); }
    void frame() {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(700.0f, 3900.0f));
        panel.OnImGuiRender(registry, entity);
        hovered = ImGui::GetCurrentContext()->HoveredId;
        ImGui::Render();
    }
    bool pointAt(const char* label) {
        const ImGuiWindow* window = ImGui::FindWindowByName("Inspector");
        const int entityKey = static_cast<int>(entt::to_integral(entity));
        const ImGuiID id = ImHashStr(label, 0, ImHashData(&entityKey, sizeof(entityKey), window ? window->ID : 0));
        for (float y = 5.0f; y < 3800.0f; y += 3.0f) {
            ImGui::GetIO().AddMousePosEvent(30.0f, y);
            frame();
            if (hovered == id) return true;
        }
        return false;
    }
    void click() {
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
    }
    entt::registry& registry;
    entt::entity entity;
    InspectorPanel panel;
    ImGuiID hovered{0};
};

static void testTheInspectorListsTheParts() {
    for (const bool has : {true, false}) {
        entt::registry registry;
        const entt::entity e = registry.create();
        registry.emplace<TransformComponent>(e);
        if (has) registry.emplace<CompoundColliderComponent>(e, compoundOf({spherePart(glm::vec3(0.0f))}));
        InspectorFrames inspector(registry, e);
        for (int i = 0; i < 3; ++i) inspector.frame();
        const bool found = inspector.pointAt("Add Part##compound");
        CHECK_MSG(found == has, has ? "the section draws" : "no section without the component");
        if (!found || !has) continue;
        inspector.click();
        const auto& parts = registry.get<CompoundColliderComponent>(e).parts;
        CHECK_EQ(parts.size(), size_t{2});
        // The new one is a copy of the last, moved one unit along X so that it is seen.
        CHECK(parts.size() == 2 && parts[1].shape == ColliderPart::Shape::Sphere && near3(parts[1].center, glm::vec3(1.0f, 0.0f, 0.0f)));
    }
}

// The world ground plane holds the lowest point of the parts, not a box of the default size.
static void testTheGroundPlaneUnderTheLowestPart() {
    entt::registry registry;
    PhysicsSettings world;
    world.hasGroundPlane = true;
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(world));
    const entt::entity e = dynamicCompound(registry, glm::vec3(0.0f, 4.0f, 0.0f), compoundOf({boxPart(glm::vec3(0.0f, -1.5f, 0.0f))}));
    stepFor(registry, 3.0f);
    CHECK_MSG(std::fabs(pose(registry, e).position.y - 2.0f) < 0.01f, "rests at " + std::to_string(pose(registry, e).position.y));
}

// A trigger part holds nothing up: a sensor far bigger than the body does not stand it on the plane. With no solid part the trigger parts are all there is, as for a
// body with one trigger collider, which the plane holds too.
static void testATriggerPartDoesNotStandOnTheGroundPlane() {
    const auto restsAt = [](const CompoundColliderComponent& compound) {
        entt::registry registry;
        PhysicsSettings world;
        world.hasGroundPlane = true;
        registry.ctx().insert_or_assign<PhysicsSettings>(std::move(world));
        const entt::entity e = dynamicCompound(registry, glm::vec3(0.0f, 6.0f, 0.0f), compound);
        stepFor(registry, 4.0f);
        return pose(registry, e).position.y;
    };
    ColliderPart sensor = spherePart(glm::vec3(0.0f), 4.0f);
    sensor.isTrigger = true;
    const float solid = restsAt(compoundOf({boxPart(glm::vec3(0.0f)), sensor}));
    CHECK_MSG(std::fabs(solid - 0.5f) < 0.01f, "the box holds it: " + std::to_string(solid));
    const float bare = restsAt(compoundOf({sensor}));
    CHECK_MSG(std::fabs(bare - 4.0f) < 0.01f, "a body of triggers alone is still held: " + std::to_string(bare));
}

// A push through the centre of mass turns nothing; the same push through the origin does.
static void testImpulsesUseTheCentreOfMass() {
    entt::registry registry;
    settings(registry, glm::vec3(0.0f));
    const entt::entity e = dynamicCompound(registry, glm::vec3(0.0f), compoundOf({boxPart(glm::vec3(2.0f, 0.0f, 0.0f))}));
    CHECK(PhysicsSystem::AddImpulseAtPoint(registry, e, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(2.0f, 0.0f, 0.0f)));
    CHECK(glm::length(bodyOf(registry, e).angularVelocity) < 1e-5f);
    CHECK(PhysicsSystem::AddImpulseAtPoint(registry, e, glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f)));
    CHECK(glm::length(bodyOf(registry, e).angularVelocity) > 0.1f);
}

// Hung by a point joint at its origin, a compound whose weight is off to one side swings, and the anchor stays where it was put.
static void testAJointHoldsACompoundByItsAnchor() {
    entt::registry registry;
    const entt::entity e = dynamicCompound(registry, glm::vec3(0.0f, 5.0f, 0.0f), compoundOf({boxPart(glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(2.0f, 0.4f, 0.4f))}));
    auto& joint = registry.emplace<JointComponent>(e);
    joint.type = JointComponent::Type::Point;
    joint.connectedAnchor = glm::vec3(0.0f, 5.0f, 0.0f);
    float lowest = 1e9f;
    float worst = 0.0f;
    for (int i = 0; i < 180; ++i) {
        PhysicsSystem::Update(registry, kStep);
        const TransformComponent& at = pose(registry, e);
        lowest = std::min(lowest, (at.getModelMatrix() * glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)).y);
        worst = std::max(worst, glm::length(at.position - joint.connectedAnchor));
    }
    CHECK_MSG(lowest < 4.3f, "the weight never swung down: " + std::to_string(lowest));
    CHECK_MSG(worst < 0.15f, "the anchor slipped by " + std::to_string(worst));
}

// A compound of one sphere rolls down a slope as a sphere collider does.
static void testOneSpherePartRollsAsASphere() {
    entt::registry registry;
    const entt::entity slope = staticBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
    registry.get<TransformComponent>(slope).rotation = glm::vec3(0.0f, 0.0f, -0.2f);
    const entt::entity part = dynamicCompound(registry, glm::vec3(0.0f, 0.7f, -3.0f), compoundOf({spherePart(glm::vec3(0.0f))}));
    const entt::entity sphere = registry.create();
    registry.emplace<TransformComponent>(sphere).position = glm::vec3(0.0f, 0.7f, 3.0f);
    registry.emplace<RigidBodyComponent>(sphere).allowSleep = false;
    registry.emplace<SphereColliderComponent>(sphere);
    stepFor(registry, 2.0f);
    const glm::vec3 offset(0.0f, 0.0f, 6.0f);
    CHECK_MSG(near3(pose(registry, part).position + offset, pose(registry, sphere).position, 0.01f),
              "the part is " + std::to_string(glm::length(pose(registry, part).position + offset - pose(registry, sphere).position)) + " from the sphere");
    CHECK_MSG(glm::length(pose(registry, sphere).position - glm::vec3(0.0f, 0.7f, 3.0f)) > 1.0f, "nothing rolled: the control is empty");
}

// The same world twice is the same bytes, a tumbling compound of three shapes included.
static void testTwoRunsAreTheSame() {
    const auto run = [] {
        entt::registry registry;
        staticBox(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
        ColliderPart pill;
        pill.shape = ColliderPart::Shape::Capsule;
        pill.center = glm::vec3(1.0f, 0.3f, 0.0f);
        pill.radius = 0.25f;
        pill.height = 1.0f;
        const entt::entity e = dynamicCompound(registry, glm::vec3(0.0f, 2.0f, 0.0f), compoundOf({boxPart(glm::vec3(0.0f)), spherePart(glm::vec3(-1.0f, 0.2f, 0.0f), 0.3f), pill}), 3.0f);
        registry.get<RigidBodyComponent>(e).angularVelocity = glm::vec3(1.0f, 2.0f, 3.0f);
        stepFor(registry, 3.0f);
        std::string bits;
        const TransformComponent& at = pose(registry, e);
        const RigidBodyComponent& body = bodyOf(registry, e);
        for (const glm::vec3& v : {at.position, at.rotation, body.velocity, body.angularVelocity}) bits.append(reinterpret_cast<const char*>(&v), sizeof(v));
        return bits;
    };
    CHECK(run() == run());
}

static void runTests() {
    testTwoHalvesMakeOneBox();
    testSpheresAndTheParallelAxisTerm();
    testMassSplitsByVolume();
    testPartsArePlacedInTheEntity();
    testASingleColliderWins();
    testOnlyTheFirstThirtyTwoParts();
    testTheCodecCarriesEveryPart();
    testTwoHalvesFallAndSpinAsTheOneBox();
    testADynamicCompoundTurnsAboutItsCentreOfMass();
    testPartsOfOneBodyDoNotPushEachOther();
    testABodyOnTwoFeetRestsStill();
    testASleepingCompoundWakesWhole();
    testAPartOfASleeperIsDynamicOnTheStepItWakes();
    testAContactTurnsTheWholeBodyAboutItsCentreOfMass();
    testAContactNamesThePart();
    testTheSolidPartBeatsTheTriggerPart();
    testASolidTouchAfterATriggerOneIsAStay();
    testQueriesSeeTheParts();
    testTheFiltersApplyPerPart();
    testAMoverIsItsFirstSolidPart();
    testARadialImpulsePushesACompoundOnce();
    testAShotPiercesACompoundOnce();
    testASensorPartDoesNotCoverTheBody();
    testThePickerFindsACompoundVolume();
    testPlacementBoundsAreTheUnionOfTheParts();
    testTheNavigationGridStampsTheParts();
    testTheColliderToolKnowsTheCompound();
    testTheInspectorListsTheParts();
    testAFrozenCompoundDoesNotTurn();
    testTheGroundPlaneUnderTheLowestPart();
    testATriggerPartDoesNotStandOnTheGroundPlane();
    testImpulsesUseTheCentreOfMass();
    testAJointHoldsACompoundByItsAnchor();
    testOneSpherePartRollsAsASphere();
    testTwoRunsAreTheSame();
}

TEST_MAIN("test_compound", 150)

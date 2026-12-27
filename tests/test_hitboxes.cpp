// HIT ZONES THAT FOLLOW A SKELETON (HP7, core/HitboxSystem.hpp).
//
// The zones are checked against places worked out from the rig: a chain of joints one unit apart up +Y, turned by a clip whose half-way pose the
// normalised lerp gives exactly (45 degrees of 90). The ray cases are checked against the geometry of each shape, worked out here.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/Application.hpp"
#include "core/Components.hpp"
#include "core/DebugDraw.hpp"
#include "core/WorldShapes.hpp"
#include "editor/InspectorPanel.hpp"
#include "core/EntityIds.hpp"
#include "core/HeadlessRun.hpp"
#include "core/HitboxSystem.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SaveGame.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimAnimator.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/Skeleton.hpp"
#include "core/TransformSystem.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;
namespace sg = Supersonic::SaveGame;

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

// ---- a rig with known joint positions --------------------------------------------------------------------------------------------------

// A chain up +Y, one unit between joints: j0 at the origin of the mesh, j1 at (0,1,0), j2 at (0,2,0). The clip "Turn" rotates j0, and so the
// whole chain, about +Z: from none at time 0 to 90 degrees at time 1, by a normalised lerp of the two keys.
const std::string kRig = "rig:chain";

Skeleton chain() {
    Skeleton skeleton;
    skeleton.joints.resize(3);
    for (std::size_t i = 0; i < 3; ++i) {
        Joint& joint = skeleton.joints[i];
        joint.name = "j" + std::to_string(i);
        joint.parent = static_cast<int>(i) - 1;
        joint.restTranslation = glm::vec3(0.0f, i == 0 ? 0.0f : 1.0f, 0.0f);
        joint.inverseBind = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -static_cast<float>(i), 0.0f));
    }
    return skeleton;
}

AnimationClip turnClip() {
    const glm::quat none(1.0f, 0.0f, 0.0f, 0.0f);
    const glm::quat quarter = glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    AnimChannel channel;
    channel.joint = 0;
    channel.path = AnimPath::Rotation;
    channel.interpolation = AnimInterpolation::Linear;
    channel.times = {0.0f, 1.0f};
    channel.values = {glm::vec4(none.x, none.y, none.z, none.w), glm::vec4(quarter.x, quarter.y, quarter.z, quarter.w)};
    AnimationClip clip;
    clip.name = "Turn";
    clip.duration = 1.0f;
    clip.channels = {channel};
    return clip;
}

// The angle of the chain at clip time `t`, degrees: the normalised lerp between none and 90 degrees (not slerp's t * 90).
double angleAt(double t) {
    const double half = 45.0 * 3.14159265358979323846 / 180.0;
    return 2.0 * std::atan2(t * std::sin(half), (1.0 - t) + t * std::cos(half)) * 180.0 / 3.14159265358979323846;
}

// A point of the rest pose (mesh space) turned about +Z by the chain's angle at `t`.
glm::vec3 turned(const glm::vec3& rest, double t) {
    const double a = angleAt(t) * 3.14159265358979323846 / 180.0;
    const float c = static_cast<float>(std::cos(a));
    const float s = static_cast<float>(std::sin(a));
    return glm::vec3(c * rest.x - s * rest.y, s * rest.x + c * rest.y, rest.z);
}

bool near3(const glm::vec3& a, const glm::vec3& b, float tolerance = 1e-4f) { return glm::length(a - b) <= tolerance; }

std::string text3(const glm::vec3& v) { return "(" + std::to_string(v.x) + ", " + std::to_string(v.y) + ", " + std::to_string(v.z) + ")"; }

Hitbox sphereOn(const std::string& joint, const glm::vec3& offset, float radius, std::uint32_t group = 0) {
    Hitbox box;
    box.joint = joint;
    box.shape = HitboxShape::Sphere;
    box.offset = offset;
    box.radius = radius;
    box.group = group;
    return box;
}

// The three zones of the chain: a head sphere over j2, a capsule along j1's bone and a box round j0.
std::vector<Hitbox> chainZones() {
    Hitbox head = sphereOn("j2", glm::vec3(0.0f, 0.5f, 0.0f), 0.2f, 1);
    head.damage = 4.0f;
    Hitbox arm;
    arm.joint = "j1";
    arm.shape = HitboxShape::Capsule;
    arm.offset = glm::vec3(0.0f, 0.5f, 0.0f);
    arm.height = 1.0f;
    arm.radius = 0.1f;
    arm.group = 2;
    Hitbox hip;
    hip.joint = "j0";
    hip.shape = HitboxShape::Box;
    hip.halfExtent = glm::vec3(0.3f, 0.2f, 0.1f);
    hip.group = 3;
    return {head, arm, hip};
}

struct Rig {
    std::shared_ptr<AnimationLibrary> library = std::make_shared<AnimationLibrary>();
    entt::registry registry;
    Rig() {
        EntityIds::Attach(registry);
        library->Insert(kRig, chain(), {turnClip()});
        registry.ctx().insert_or_assign<AnimationLibrary*>(library.get());
    }

    entt::entity walker(const std::string& name, const glm::vec3& position, std::vector<Hitbox> zones, bool simulated = true) {
        const entt::entity entity = makeNamed(registry, name.c_str(), position);
        registry.emplace<MeshComponent>(entity).filePath = kRig;
        auto& animator = registry.emplace<AnimatorComponent>(entity);
        animator.clipName = "Turn";
        animator.simulated = simulated;
        registry.emplace<HitboxSetComponent>(entity).hitboxes = std::move(zones);
        return entity;
    }

    std::vector<HitShape> shapes() {
        std::vector<HitShape> out;
        HitboxSystem::Gather(registry, out);
        return out;
    }
};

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


// ---- where the zones are ---------------------------------------------------------------------------------------------------------------

void testTheZonesSitOnTheJoints() {
    Rig rig;
    const glm::vec3 at(10.0f, 0.0f, 0.0f);
    const entt::entity hero = rig.walker("Hero", at, chainZones());

    for (const float time : {0.0f, 0.5f, 1.0f}) {
        rig.registry.get<AnimatorComponent>(hero).time = time;
        const std::vector<HitShape> shapes = rig.shapes();
        CHECK_EQ(shapes.size(), std::size_t{3});
        if (shapes.size() != 3) return;
        const std::string when = " at t=" + std::to_string(time);
        const HitShape& head = shapes[0];
        CHECK_MSG(head.entity == hero && head.index == 0 && head.group == 1 && bits(head.damage) == bits(4.0f) && head.shape == HitboxShape::Sphere, "the head's numbers" + when);
        const glm::vec3 headAt = turned(glm::vec3(0.0f, 2.5f, 0.0f), time) + at;
        CHECK_MSG(near3(head.centre, headAt), "head " + text3(head.centre) + " expected " + text3(headAt) + when);
        CHECK(std::abs(head.radius - 0.2f) < 1e-5f);
        const HitShape& arm = shapes[1];
        CHECK_MSG(near3(arm.endA, turned(glm::vec3(0.0f, 1.1f, 0.0f), time) + at), "arm's lower end " + text3(arm.endA) + when);
        CHECK_MSG(near3(arm.endB, turned(glm::vec3(0.0f, 1.9f, 0.0f), time) + at), "arm's upper end " + text3(arm.endB) + when);
        CHECK(std::abs(arm.radius - 0.1f) < 1e-5f);
        const HitShape& hip = shapes[2];
        CHECK_MSG(near3(hip.centre, at), "hip " + text3(hip.centre) + when);
        CHECK_MSG(near3(hip.axes[0], turned(glm::vec3(1.0f, 0.0f, 0.0f), time)) && near3(hip.axes[1], turned(glm::vec3(0.0f, 1.0f, 0.0f), time)),
                  "the box turns with the joint: x " + text3(hip.axes[0]) + when);
        CHECK(near3(hip.halfExtent, glm::vec3(0.3f, 0.2f, 0.1f)));
    }

    // The ray that hits the head at rest misses it once the chain has turned: the zones move, and only the zones.
    const glm::vec3 origin = at + glm::vec3(0.0f, 2.5f, -5.0f);
    rig.registry.get<AnimatorComponent>(hero).time = 0.0f;
    const HitboxHit rest = HitboxSystem::RaycastHitboxes(rig.registry, origin, glm::vec3(0.0f, 0.0f, 1.0f));
    CHECK_MSG(rest.hit && rest.hitbox == 0 && std::abs(rest.distance - 4.8f) < 1e-4f, "the head at rest");
    rig.registry.get<AnimatorComponent>(hero).time = 0.5f;
    CHECK_MSG(!HitboxSystem::RaycastHitboxes(rig.registry, origin, glm::vec3(0.0f, 0.0f, 1.0f)).hit, "and nothing there once it has turned");

    // Ticked, the zones follow the animator's clock.
    rig.registry.get<AnimatorComponent>(hero).time = 0.0f;
    for (int tick = 1; tick <= 4; ++tick) {
        SimAnimationSystem::Tick(rig.registry, 0.125f);
        const float now = rig.registry.get<AnimatorComponent>(hero).time;
        const std::vector<HitShape> shapes = rig.shapes();
        CHECK_MSG(shapes.size() == 3 && near3(shapes[0].centre, turned(glm::vec3(0.0f, 2.5f, 0.0f), now) + at), "tick " + std::to_string(tick) + " at " + std::to_string(now));
    }
    CHECK_MSG(std::abs(rig.registry.get<AnimatorComponent>(hero).time - 0.5f) < 1e-4f, "four ticks of an eighth of a second");
}

void testTheEntityTransformCarriesTheZones() {
    Rig rig;
    const entt::entity hero = rig.walker("Hero", glm::vec3(1.0f, 2.0f, 3.0f),
                                         {sphereOn("j2", glm::vec3(0.0f, 0.5f, 0.0f), 0.2f), sphereOn("j0", glm::vec3(0.5f, 0.0f, 0.0f), 0.2f), chainZones()[1]});
    auto& transform = rig.registry.get<TransformComponent>(hero);
    transform.rotation = glm::vec3(0.0f, glm::radians(90.0f), 0.0f);
    transform.scale = glm::vec3(2.0f);
    std::vector<HitShape> shapes = rig.shapes();
    CHECK_EQ(shapes.size(), std::size_t{3});
    if (shapes.size() != 3) return;
    CHECK_MSG(near3(shapes[0].centre, glm::vec3(1.0f, 7.0f, 3.0f)) && std::abs(shapes[0].radius - 0.4f) < 1e-5f, "scaled and moved: " + text3(shapes[0].centre));
    CHECK_MSG(near3(shapes[1].centre, glm::vec3(1.0f, 2.0f, 2.0f)), "a quarter turn about Y carries +X to -Z: " + text3(shapes[1].centre));

    // A capsule takes the radius from the wider of X and Z and the height from Y, as a capsule collider does.
    transform.rotation = glm::vec3(0.0f);
    transform.scale = glm::vec3(2.0f, 3.0f, 1.5f);
    shapes = rig.shapes();
    if (shapes.size() != 3) return;
    // The arm's middle is (0, 1.5, 0) in the mesh, (0, 4.5, 0) scaled; half height 0.5*1*3 = 1.5, radius 0.2, so the segment is 1.3 either side.
    CHECK_MSG(near3(shapes[2].endA, glm::vec3(1.0f, 2.0f + 3.2f, 3.0f)) && near3(shapes[2].endB, glm::vec3(1.0f, 2.0f + 5.8f, 3.0f)) && std::abs(shapes[2].radius - 0.2f) < 1e-5f,
              text3(shapes[2].endA) + " " + text3(shapes[2].endB) + " r " + std::to_string(shapes[2].radius));
}

void testNoZonesWhereThereIsNoPose() {
    Rig rig;
    std::vector<Hitbox> zones = chainZones();
    zones.push_back(sphereOn("Nobody", glm::vec3(0.0f), 0.2f));          // a joint the rig lacks
    zones.push_back(sphereOn("j1", glm::vec3(0.0f), 0.0f));               // no size
    zones.push_back(sphereOn("j1", glm::vec3(0.0f), std::numeric_limits<float>::quiet_NaN()));
    zones.push_back(sphereOn("", glm::vec3(0.0f), 0.2f));                 // no joint
    const entt::entity hero = rig.walker("Hero", glm::vec3(0.0f), zones);
    CHECK_EQ(rig.shapes().size(), std::size_t{3});                        // the control: the good three are there
    for (const HitShape& shape : rig.shapes()) CHECK(shape.index < 3);

    rig.registry.get<AnimatorComponent>(hero).simulated = false;
    CHECK_MSG(rig.shapes().empty(), "a frame-clocked animator decides nothing");
    rig.registry.get<AnimatorComponent>(hero).simulated = true;
    CHECK_EQ(rig.shapes().size(), std::size_t{3});
    Activation::SetActive(rig.registry, hero, false);
    CHECK_MSG(rig.shapes().empty(), "a switched-off entity has none");
    Activation::SetActive(rig.registry, hero, true);
    CHECK_EQ(rig.shapes().size(), std::size_t{3});
    rig.registry.ctx().erase<AnimationLibrary*>();
    CHECK_MSG(rig.shapes().empty(), "no library, no pose");
    entt::registry empty;
    std::vector<HitShape> none;
    HitboxSystem::Gather(empty, none);
    CHECK(none.empty());
}

// ---- the ray ---------------------------------------------------------------------------------------------------------------------------

HitShape roundShape(const glm::vec3& a, const glm::vec3& b, float radius, HitboxShape kind) {
    HitShape shape;
    shape.shape = kind;
    shape.centre = (a + b) * 0.5f;
    shape.endA = a;
    shape.endB = b;
    shape.radius = radius;
    return shape;
}

void testARayAgainstEachShape() {
    const glm::vec3 x(1.0f, 0.0f, 0.0f);
    const auto cast = [](const std::vector<HitShape>& shapes, const glm::vec3& origin, const glm::vec3& direction, float maxDistance = 1000.0f,
                         const QueryFilter& filter = {}) { return HitboxSystem::Cast(shapes, origin, direction, maxDistance, filter); };

    const std::vector<HitShape> sphere{roundShape(glm::vec3(0.0f), glm::vec3(0.0f), 1.0f, HitboxShape::Sphere)};
    HitboxHit hit = cast(sphere, glm::vec3(-5.0f, 0.0f, 0.0f), x);
    CHECK_MSG(hit.hit && std::abs(hit.distance - 4.0f) < 1e-5f && near3(hit.normal, -x) && near3(hit.point, -x) && !hit.startsInside, "sphere " + std::to_string(hit.distance));
    hit = cast(sphere, glm::vec3(-5.0f, 0.6f, 0.0f), x);
    CHECK_MSG(hit.hit && std::abs(hit.distance - 4.2f) < 1e-5f && near3(hit.normal, glm::vec3(-0.8f, 0.6f, 0.0f)), "off the axis " + std::to_string(hit.distance) + " " + text3(hit.normal));
    CHECK_MSG(!cast(sphere, glm::vec3(-5.0f, 1.01f, 0.0f), x).hit, "a ray that passes it");
    CHECK_MSG(std::abs(cast(sphere, glm::vec3(-5.0f, 0.0f, 0.0f), x * 10.0f).distance - 4.0f) < 1e-5f, "the direction is made unit length");
    CHECK_MSG(cast(sphere, glm::vec3(-5.0f, 0.0f, 0.0f), x, 4.0f).hit && !cast(sphere, glm::vec3(-5.0f, 0.0f, 0.0f), x, 3.999f).hit, "maxDistance");
    CHECK(!cast(sphere, glm::vec3(-5.0f, 0.0f, 0.0f), glm::vec3(0.0f)).hit);
    CHECK(!cast(sphere, glm::vec3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f), x).hit);

    hit = cast(sphere, glm::vec3(0.25f, 0.0f, 0.0f), x);
    CHECK_MSG(hit.hit && hit.startsInside && hit.distance == 0.0f && near3(hit.normal, -x), "a start inside");
    QueryFilter outside;
    outside.hitFromInside = false;
    CHECK_MSG(!cast(sphere, glm::vec3(0.25f, 0.0f, 0.0f), x, 1000.0f, outside).hit, "and the filter can skip it");

    const std::vector<HitShape> capsule{roundShape(glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 0.5f, HitboxShape::Capsule)};
    hit = cast(capsule, glm::vec3(-3.0f, 0.5f, 0.0f), x);
    CHECK_MSG(hit.hit && std::abs(hit.distance - 2.5f) < 1e-5f && near3(hit.normal, -x), "a capsule's side " + std::to_string(hit.distance));
    hit = cast(capsule, glm::vec3(0.0f, 4.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f));
    CHECK_MSG(hit.hit && std::abs(hit.distance - 2.5f) < 1e-5f && near3(hit.normal, glm::vec3(0.0f, 1.0f, 0.0f)), "its cap " + std::to_string(hit.distance));
    CHECK_MSG(!cast(capsule, glm::vec3(-3.0f, 1.6f, 0.0f), x).hit, "over the cap");

    HitShape box;
    box.shape = HitboxShape::Box;
    const float r = std::sqrt(0.5f);
    box.axes = glm::mat3(glm::vec3(r, r, 0.0f), glm::vec3(-r, r, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f));   // turned 45 degrees about Z
    box.halfExtent = glm::vec3(1.0f);
    hit = cast({box}, glm::vec3(-5.0f, 0.5f, 0.0f), x);
    // The face with the normal (-1, 1, 0)/sqrt2 holds x = y - sqrt2.
    CHECK_MSG(hit.hit && std::abs(hit.distance - (5.0f + 0.5f - std::sqrt(2.0f))) < 1e-4f && near3(hit.normal, glm::vec3(-r, r, 0.0f)),
              "a turned box " + std::to_string(hit.distance) + " " + text3(hit.normal));
    CHECK_MSG(!cast({box}, glm::vec3(-5.0f, 1.5f, 0.0f), x).hit, "over its corner");
}

void testTheOrderOfATie() {
    // Two zones of one set at the same place: the lower index. All of them, in that order, from RaycastHitboxesAll.
    Rig rig;
    const std::vector<Hitbox> twins{sphereOn("j0", glm::vec3(0.0f), 0.2f, 7), sphereOn("j0", glm::vec3(0.0f), 0.2f, 8)};
    rig.walker("Hero", glm::vec3(0.0f), twins);
    const glm::vec3 origin(-3.0f, 0.0f, 0.0f), x(1.0f, 0.0f, 0.0f);
    const HitboxHit first = HitboxSystem::RaycastHitboxes(rig.registry, origin, x);
    CHECK_MSG(first.hit && first.hitbox == 0 && first.group == 7, "the lower index");
    std::vector<HitboxHit> all;
    HitboxSystem::RaycastHitboxesAll(rig.registry, origin, x, 100.0f, {}, all);
    CHECK_MSG(all.size() == 2 && all[0].hitbox == 0 && all[1].hitbox == 1, "both, in order: " + std::to_string(all.size()));

    // Two entities at one place: the one with the smaller stable id, whichever was made first. The control: the ids the other way round.
    for (const bool reversed : {false, true}) {
        Rig two;
        const entt::entity a = two.walker("A", glm::vec3(0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f)});
        const entt::entity b = two.walker("B", glm::vec3(0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f)});
        if (reversed) {
            two.registry.remove<IdComponent>(a);
            two.registry.remove<IdComponent>(b);
            EntityIds::Assign(two.registry, b);
            EntityIds::Assign(two.registry, a);
        }
        const HitboxHit hit = HitboxSystem::RaycastHitboxes(two.registry, origin, x);
        CHECK_MSG(hit.hit && hit.entity == (reversed ? b : a), reversed ? "the smaller id is B's" : "the smaller id is A's");
    }

    // Nearer first, whatever the ids say.
    Rig near;
    near.walker("Far", glm::vec3(1.0f, 0.0f, 0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f)});
    const entt::entity close = near.walker("Close", glm::vec3(0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f)});
    CHECK_MSG(HitboxSystem::RaycastHitboxes(near.registry, origin, x).entity == close, "nearer wins over a smaller id");
}

void testWhatAQuerySees() {
    Rig rig;
    Hitbox body = sphereOn("j0", glm::vec3(0.0f), 0.2f);
    body.layer = 1u << 4;
    const entt::entity hero = rig.walker("Hero", glm::vec3(0.0f), {body});
    rig.registry.emplace<PhysicsMaterialComponent>(hero).surface = 7;
    const entt::entity owner = makeNamed(rig.registry, "Owner", glm::vec3(0.0f));
    const glm::vec3 origin(-3.0f, 0.0f, 0.0f), x(1.0f, 0.0f, 0.0f);
    const auto hits = [&](const QueryFilter& filter) { return HitboxSystem::RaycastHitboxes(rig.registry, origin, x, 100.0f, filter).hit; };

    QueryFilter filter;
    CHECK_MSG(hits(filter), "everything, by default");
    CHECK_EQ(HitboxSystem::RaycastHitboxes(rig.registry, origin, x).surface, SurfaceId{7});
    filter.layerMask = 1u << 3;
    CHECK_MSG(!hits(filter), "another layer");
    filter.layerMask = 1u << 4;
    CHECK(hits(filter));
    filter = QueryFilter{};
    filter.ignore = hero;
    CHECK_MSG(!hits(filter), "the ignored entity");
    filter.ignore = owner;
    CHECK_MSG(hits(filter), "another entity ignored is not this one");
    TransformSystem::SetParent(rig.registry, hero, owner);
    CHECK_MSG(!hits(filter), "nor what hangs under the ignored one");
}

// ---- the history -----------------------------------------------------------------------------------------------------------------------

void testTheHistoryKeepsTheLastTicks() {
    // A world with no set is left alone: no context entry.
    entt::registry plain;
    EntityIds::Attach(plain);
    makeNamed(plain, "Rock", glm::vec3(0.0f));
    HitboxSystem::Record(plain, 1);
    CHECK_MSG(HitboxSystem::History(plain) == nullptr && plain.ctx().find<HitboxHistory>() == nullptr, "no set, no history");

    Rig rig;
    const entt::entity hero = rig.walker("Hero", glm::vec3(0.0f), chainZones());
    std::vector<glm::vec3> heads{glm::vec3(0.0f)};   // by tick
    for (std::uint64_t tick = 1; tick <= 70; ++tick) {
        SimAnimationSystem::Tick(rig.registry, 0.01f);
        HitboxSystem::Record(rig.registry, tick);
        heads.push_back(rig.shapes()[0].centre);
    }
    const HitboxHistory* history = HitboxSystem::History(rig.registry);
    CHECK(history != nullptr);
    if (history == nullptr) return;
    CHECK_EQ(history->Size(), kHitboxHistoryTicks);
    CHECK_MSG(history->At(6) == nullptr && history->At(71) == nullptr, "older than the ring, and not yet");
    CHECK(history->Newest() != nullptr && history->Newest()->tick == 70 && history->Oldest() != nullptr && history->Oldest()->tick == 7);
    bool every = true;
    for (std::uint64_t tick = 7; tick <= 70; ++tick) {
        const HitboxSnapshot* at = history->At(tick);
        every = every && at != nullptr && at->tick == tick && at->shapes.size() == 3 && sameBits(at->shapes[0].centre, heads[tick]);
    }
    CHECK_MSG(every, "each tick held where the zones were at it");
    CHECK_MSG(!sameBits(heads[7], heads[70]), "they moved, or the check above says nothing");

    // A ray against a past tick: the pure cast over a snapshot.
    const HitboxSnapshot* then = history->At(7);
    const glm::vec3 origin = heads[7] + glm::vec3(0.0f, 0.0f, -5.0f);
    CHECK_MSG(then != nullptr && HitboxSystem::Cast(then->shapes, origin, glm::vec3(0.0f, 0.0f, 1.0f)).hit, "where the head was");
    CHECK_MSG(!HitboxSystem::RaycastHitboxes(rig.registry, origin, glm::vec3(0.0f, 0.0f, 1.0f)).hit, "not where it is");

    // The character gone, the history keeps what was and records that nothing is.
    rig.registry.destroy(hero);
    HitboxSystem::Record(rig.registry, 71);
    history = HitboxSystem::History(rig.registry);
    CHECK(history != nullptr && history->At(70) != nullptr && history->At(70)->shapes.size() == 3 && history->At(71) != nullptr && history->At(71)->shapes.empty());

    // A tick that does not move forward (a rewind, a load) starts it again.
    HitboxSystem::Record(rig.registry, 71);
    CHECK_EQ(HitboxSystem::History(rig.registry)->Size(), std::size_t{1});
    HitboxSystem::Record(rig.registry, 72);
    HitboxSystem::Record(rig.registry, 3);
    CHECK_EQ(HitboxSystem::History(rig.registry)->Size(), std::size_t{1});

    // Another world in the same registry: what is held is not this world's.
    HitboxSystem::Record(rig.registry, 4);
    auto* generation = rig.registry.ctx().find<SceneGeneration>();
    if (generation == nullptr) generation = &rig.registry.ctx().emplace<SceneGeneration>();
    ++generation->value;
    CHECK_MSG(HitboxSystem::History(rig.registry) == nullptr, "stale after a load");
    HitboxSystem::Record(rig.registry, 5);
    CHECK_EQ(HitboxSystem::History(rig.registry)->Size(), std::size_t{1});
}

// ---- projectiles -----------------------------------------------------------------------------------------------------------------------

constexpr float kTick = 1.0f / 60.0f;

// The chain at rest with a body round it: a capsule collider from y -0.1 to 3.1, radius 0.5.
entt::entity character(Rig& rig, const std::string& name, const glm::vec3& position, std::vector<Hitbox> zones = chainZones()) {
    const entt::entity entity = rig.walker(name, position, std::move(zones));
    CapsuleColliderComponent body;
    body.radius = 0.5f;
    body.height = 3.2f;
    body.center = glm::vec3(0.0f, 1.5f, 0.0f);
    rig.registry.emplace<CapsuleColliderComponent>(entity, body);
    return entity;
}

// 600 m/s along +X is 10 m a tick.
entt::entity shot(Rig& rig, const glm::vec3& position, bool zones = true) {
    const entt::entity entity = makeNamed(rig.registry, "Shot", position);
    ProjectileComponent projectile;
    projectile.velocity = glm::vec3(600.0f, 0.0f, 0.0f);
    projectile.gravityScale = 0.0f;
    projectile.radius = 0.05f;
    projectile.hitHitboxes = zones;
    rig.registry.emplace<ProjectileComponent>(entity, projectile);
    return entity;
}

std::vector<ProjectileHit> fire(Rig& rig) {
    ProjectileSystem::Update(rig.registry, kTick);
    return ProjectileSystem::Hits(rig.registry);
}

bool isZone(const ProjectileHit& hit, std::uint32_t zone, std::uint32_t group, float damage) {
    return hit.hitbox == zone && hit.group == group && bits(hit.damage) == bits(damage);
}

bool isCollider(const ProjectileHit& hit) { return isZone(hit, kNoHitbox, 0, 1.0f); }

void testAProjectileMeetsTheZones() {
    const glm::vec3 headHigh(-10.0f, 2.5f, 0.0f);
    {
        Rig rig;
        const entt::entity hero = character(rig, "Hero", glm::vec3(0.0f));
        rig.registry.emplace<PhysicsMaterialComponent>(hero).surface = 5;
        const entt::entity bullet = shot(rig, headHigh);
        const std::vector<ProjectileHit> hits = fire(rig);
        CHECK_EQ(hits.size(), std::size_t{1});
        if (hits.size() == 1) {
            const ProjectileHit& hit = hits[0];
            CHECK_MSG(hit.other == hero && isZone(hit, 0, 1, 4.0f) && hit.outcome == ProjectileOutcome::Stopped, "the head, its group and multiplier");
            CHECK_MSG(std::abs(hit.fraction - 0.975f) < 1e-4f, "got " + std::to_string(hit.fraction));
            CHECK_MSG(near3(hit.normal, glm::vec3(-1.0f, 0.0f, 0.0f), 1e-3f) && near3(hit.point, glm::vec3(-0.2f, 2.5f, 0.0f), 1e-3f), text3(hit.normal) + " " + text3(hit.point));
            CHECK_EQ(hit.surface, SurfaceId{5});
        }
        CHECK_MSG(std::abs(rig.registry.get<TransformComponent>(bullet).position.x - (-0.25f - kProjectileSkin)) < 1e-3f, "it stops short of the head");
    }
    {   // The control: the same shot by a projectile that does not ask meets the body, and says so.
        Rig rig;
        character(rig, "Hero", glm::vec3(0.0f));
        shot(rig, headHigh, false);
        const std::vector<ProjectileHit> hits = fire(rig);
        CHECK(hits.size() == 1 && isCollider(hits[0]) && std::abs(hits[0].fraction - 0.945f) < 1e-4f);
    }
    {   // A box zone.
        Rig rig;
        character(rig, "Hero", glm::vec3(0.0f));
        shot(rig, glm::vec3(-10.0f, 0.0f, 0.0f));
        const std::vector<ProjectileHit> hits = fire(rig);
        CHECK(hits.size() == 1 && isZone(hits[0], 2, 3, 1.0f) && std::abs(hits[0].fraction - 0.965f) < 1e-4f);
    }
    {   // Between the arm and the head the body is, and no zone: a zoned character's own collider is not hit.
        Rig rig;
        character(rig, "Hero", glm::vec3(0.0f));
        shot(rig, glm::vec3(-10.0f, 2.15f, 0.0f));
        CHECK(fire(rig).empty());
        Rig without;
        character(without, "Hero", glm::vec3(0.0f));
        shot(without, glm::vec3(-10.0f, 2.15f, 0.0f), false);
        CHECK_MSG(fire(without).size() == 1, "the control: the body is there");
    }
    {   // A wall in front is met first.
        Rig rig;
        character(rig, "Hero", glm::vec3(0.0f));
        const entt::entity wall = makeNamed(rig.registry, "Wall", glm::vec3(-2.0f, 0.0f, 0.0f));
        rig.registry.emplace<BoxColliderComponent>(wall).size = glm::vec3(0.1f, 8.0f, 4.0f);
        shot(rig, headHigh);
        const std::vector<ProjectileHit> hits = fire(rig);
        CHECK(hits.size() == 1 && hits[0].other == wall && isCollider(hits[0]));
    }
}

void testZonesAreTargetsAsColliderAre() {
    {   // A pierce passes a character whole: its other zones do not spend another.
        Rig rig;
        const entt::entity a = rig.walker("A", glm::vec3(0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f, 1), sphereOn("j0", glm::vec3(0.0f), 0.2f, 2)});
        const entt::entity b = rig.walker("B", glm::vec3(3.0f, 0.0f, 0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f, 3)});
        const entt::entity bullet = shot(rig, glm::vec3(-5.0f, 0.0f, 0.0f));
        rig.registry.get<ProjectileComponent>(bullet).pierceCount = 1;
        const std::vector<ProjectileHit> hits = fire(rig);
        CHECK_MSG(hits.size() == 2, std::to_string(hits.size()));
        if (hits.size() == 2) {
            CHECK(hits[0].other == a && hits[0].hitbox == 0 && hits[0].outcome == ProjectileOutcome::Pierced);
            CHECK(hits[1].other == b && hits[1].group == 3 && hits[1].outcome == ProjectileOutcome::Stopped);
        }
    }
    {   // A shot that begins inside a zone hits it at once, whichever way it goes.
        Rig rig;
        character(rig, "Hero", glm::vec3(0.0f));
        shot(rig, glm::vec3(0.0f, 2.5f, 0.0f));
        const std::vector<ProjectileHit> hits = fire(rig);
        CHECK(hits.size() == 1 && hits[0].startsOverlapping && hits[0].fraction == 0.0f && hits[0].hitbox == 0);
        Rig box;
        character(box, "Hero", glm::vec3(0.0f));
        shot(box, glm::vec3(0.25f, 0.0f, 0.0f));
        const std::vector<ProjectileHit> inBox = fire(box);
        CHECK_MSG(inBox.size() == 1 && inBox[0].startsOverlapping && inBox[0].hitbox == 2 && near3(inBox[0].normal, glm::vec3(1.0f, 0.0f, 0.0f), 1e-3f),
                  inBox.empty() ? std::string("nothing") : text3(inBox[0].normal));
    }
    for (const bool under : {false, true}) {   // The owner, and what hangs under it.
        Rig rig;
        const entt::entity hero = character(rig, "Hero", glm::vec3(0.0f));
        entt::entity owner = hero;
        if (under) {
            owner = makeNamed(rig.registry, "Gun", glm::vec3(0.0f));
            TransformSystem::SetParent(rig.registry, hero, owner);
        }
        const entt::entity bullet = shot(rig, glm::vec3(-10.0f, 2.5f, 0.0f));
        rig.registry.get<ProjectileComponent>(bullet).owner.id = EntityIds::Of(rig.registry, owner);
        CHECK_MSG(fire(rig).empty(), under ? "under the owner" : "the owner");
    }
    {   // A ricochet off a zone.
        Rig rig;
        character(rig, "Hero", glm::vec3(0.0f));
        const entt::entity bullet = shot(rig, glm::vec3(-10.0f, 2.5f, 0.0f));
        rig.registry.get<ProjectileComponent>(bullet).bounceCount = 1;
        const std::vector<ProjectileHit> hits = fire(rig);
        CHECK(hits.size() == 1 && hits[0].outcome == ProjectileOutcome::Bounced && hits[0].hitbox == 0);
        CHECK(rig.registry.get<ProjectileComponent>(bullet).velocity.x < -599.0f);
    }
    {   // The thickness of the shot is swept: over the head by 8 cm, a 5 cm shot passes and a 10 cm one does not.
        for (const float radius : {0.05f, 0.1f}) {
            Rig rig;
            character(rig, "Hero", glm::vec3(0.0f));
            const entt::entity bullet = shot(rig, glm::vec3(-10.0f, 2.78f, 0.0f));
            rig.registry.get<ProjectileComponent>(bullet).radius = radius;
            CHECK_EQ(fire(rig).size(), radius > 0.08f ? std::size_t{1} : std::size_t{0});
        }
    }
}

void testWhoseColliderAZonedCharacterKeeps() {
    {   // No zones at all (the animator is the frame's): the collider stands.
        Rig rig;
        const entt::entity hero = character(rig, "Hero", glm::vec3(0.0f));
        rig.registry.get<AnimatorComponent>(hero).simulated = false;
        shot(rig, glm::vec3(-10.0f, 2.5f, 0.0f));
        const std::vector<ProjectileHit> hits = fire(rig);
        CHECK(hits.size() == 1 && isCollider(hits[0]));
    }
    {   // Zones the projectile's mask does not see do not take the collider away.
        std::vector<Hitbox> zones = chainZones();
        for (Hitbox& zone : zones) zone.layer = 1u << 4;
        for (const bool seesThem : {false, true}) {
            Rig rig;
            character(rig, "Hero", glm::vec3(0.0f), zones);
            const entt::entity bullet = shot(rig, glm::vec3(-10.0f, 2.5f, 0.0f));
            rig.registry.get<ProjectileComponent>(bullet).layerMask = CollisionLayer::kDefault | (seesThem ? 1u << 4 : 0u);
            const std::vector<ProjectileHit> hits = fire(rig);
            CHECK(hits.size() == 1 && (seesThem ? hits[0].hitbox == 0 : isCollider(hits[0])));
        }
    }
    {   // A zone and another entity's collider of the same shape at the same place: at one fraction, the smaller stable id, either way round.
        for (const bool colliderFirst : {false, true}) {
            Rig rig;
            entt::entity ball = entt::null;
            entt::entity hero = entt::null;
            const auto makeBall = [&] {
                ball = makeNamed(rig.registry, "Ball", glm::vec3(0.0f));
                rig.registry.emplace<SphereColliderComponent>(ball).radius = 0.2f;
            };
            const auto makeHero = [&] { hero = rig.walker("Hero", glm::vec3(0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f)}); };
            if (colliderFirst) { makeBall(); makeHero(); } else { makeHero(); makeBall(); }
            shot(rig, glm::vec3(-5.0f, 0.0f, 0.0f));
            const std::vector<ProjectileHit> hits = fire(rig);
            CHECK_MSG(hits.size() == 1 && hits[0].other == (colliderFirst ? ball : hero),
                      std::string(colliderFirst ? "the collider's id is the smaller" : "the zone's id is the smaller") +
                          (hits.empty() ? std::string(", nothing met") : ", met " + std::string(hits[0].other == ball ? "the collider" : "the zone")));
        }
    }
    {   // Two zones at one place on two characters: the smaller stable id, whichever was made first.
        for (const bool reversed : {false, true}) {
            Rig rig;
            const entt::entity a = rig.walker("A", glm::vec3(0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f)});
            const entt::entity b = rig.walker("B", glm::vec3(0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f)});
            if (reversed) {
                rig.registry.remove<IdComponent>(a);
                rig.registry.remove<IdComponent>(b);
                EntityIds::Assign(rig.registry, b);
                EntityIds::Assign(rig.registry, a);
            }
            shot(rig, glm::vec3(-5.0f, 0.0f, 0.0f));
            const std::vector<ProjectileHit> hits = fire(rig);
            CHECK(hits.size() == 1 && hits[0].other == (reversed ? b : a));
        }
    }
}

// HP7 with HP11: zones and triangle meshes in one sweep.
void testZonesAndMeshColliderCompose() {
    constexpr std::uint32_t kNoPart = 0xFFFFFFFFu;
    const auto meshWall = [](Rig& rig, float x) {
        const entt::entity wall = makeNamed(rig.registry, "Mesh wall", glm::vec3(x, 0.0f, 0.0f));
        rig.registry.get<TransformComponent>(wall).scale = glm::vec3(0.1f, 8.0f, 4.0f);
        rig.registry.emplace<MeshColliderComponent>(wall).sourcePrimitive = "Cube";
        return wall;
    };
    // The chain at rest inside a unit cube mesh of its own.
    const auto meshed = [](Rig& rig) {
        const entt::entity hero = rig.walker("Hero", glm::vec3(0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f, 1)});
        rig.registry.emplace<MeshColliderComponent>(hero).sourcePrimitive = "Cube";
        rig.registry.get<MeshColliderComponent>(hero).doubleSided = true;
        return hero;
    };
    for (const bool wallFirst : {true, false}) {   // The nearest of a mesh and a zone, and each says what it is.
        Rig rig;
        const entt::entity hero = rig.walker("Hero", glm::vec3(0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f, 1)});
        const entt::entity wall = meshWall(rig, wallFirst ? -2.0f : 2.0f);
        shot(rig, glm::vec3(-5.0f, 0.0f, 0.0f));
        const std::vector<ProjectileHit> hits = fire(rig);
        CHECK_MSG(hits.size() == 1, std::to_string(hits.size()));
        if (hits.size() == 1) {
            if (wallFirst) CHECK(hits[0].other == wall && isCollider(hits[0]) && hits[0].part != kNoPart);
            else CHECK(hits[0].other == hero && isZone(hits[0], 0, 1, 1.0f) && hits[0].part == kNoPart);
        }
    }
    {   // One pierce through both in one tick, in the order they are met.
        Rig rig;
        const entt::entity hero = rig.walker("Hero", glm::vec3(0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f, 1)});
        const entt::entity wall = meshWall(rig, 2.0f);
        const entt::entity bullet = shot(rig, glm::vec3(-5.0f, 0.0f, 0.0f));
        rig.registry.get<ProjectileComponent>(bullet).pierceCount = 1;
        const std::vector<ProjectileHit> hits = fire(rig);
        CHECK_MSG(hits.size() == 2, std::to_string(hits.size()));
        if (hits.size() == 2) {
            CHECK(hits[0].other == hero && hits[0].hitbox == 0 && hits[0].outcome == ProjectileOutcome::Pierced);
            CHECK(hits[1].other == wall && isCollider(hits[1]) && hits[1].part != kNoPart && hits[1].outcome == ProjectileOutcome::Stopped);
        }
    }
    {   // A zoned character's own mesh is refused as any of its colliders is: between the zones the shot passes.
        Rig rig;
        meshed(rig);
        shot(rig, glm::vec3(-5.0f, 0.4f, 0.0f));
        CHECK(fire(rig).empty());
        Rig without;   // the control: the mesh is there
        const entt::entity hero = meshed(without);
        shot(without, glm::vec3(-5.0f, 0.4f, 0.0f), false);
        const std::vector<ProjectileHit> hits = fire(without);
        CHECK(hits.size() == 1 && hits[0].other == hero && hits[0].part != kNoPart);
    }
    for (const bool zonesKept : {true, false}) {   // A character pierced through its zones is passed whole, whatever it loses afterwards.
        Rig rig;
        const entt::entity hero = meshed(rig);
        const entt::entity bullet = shot(rig, glm::vec3(-1.0f, 0.0f, 0.0f));
        ProjectileComponent& projectile = rig.registry.get<ProjectileComponent>(bullet);
        projectile.velocity.x = 72.0f;   // 1.2 m a tick: the first ends inside the mesh, past the zone
        projectile.pierceCount = 3;
        const std::vector<ProjectileHit> first = fire(rig);
        CHECK(first.size() == 1 && first[0].hitbox == 0 && first[0].outcome == ProjectileOutcome::Pierced);
        CHECK(std::abs(rig.registry.get<TransformComponent>(bullet).position.x - 0.2f) < 1e-3f);
        if (!zonesKept) rig.registry.remove<HitboxSetComponent>(hero);   // as a game does when its character dies
        const std::vector<ProjectileHit> second = fire(rig);   // across the mesh's far face
        CHECK_MSG(second.empty(), std::string(zonesKept ? "zones kept" : "zones gone") + ": hit again");
    }
}

void testTheSwitchIsWrittenOnlyWhenSet() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity bullet = makeNamed(registry, "Shot", glm::vec3(0.0f));
    registry.emplace<ProjectileComponent>(bullet);
    CHECK(SceneSerializer::SerializeSnapshot(registry).find("HitHitboxes") == std::string::npos);
    registry.get<ProjectileComponent>(bullet).hitHitboxes = true;
    const std::string text = SceneSerializer::SerializeSnapshot(registry);
    CHECK(text.find("\"HitHitboxes\": true") != std::string::npos);
    entt::registry loaded;
    EntityIds::Attach(loaded);
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    const auto* read = loaded.try_get<ProjectileComponent>(byName(loaded, "Shot"));
    CHECK(read != nullptr && read->hitHitboxes);
}

// ---- generated from a skeleton ---------------------------------------------------------------------------------------------------------

// A joint whose bind pose is at `position`, turned `turn` degrees about Z, in the mesh's space.
Joint bound(const std::string& name, int parent, const glm::vec3& position, float turn) {
    Joint joint;
    joint.name = name;
    joint.parent = parent;
    joint.inverseBind = glm::inverse(glm::translate(glm::mat4(1.0f), position) * glm::rotate(glm::mat4(1.0f), glm::radians(turn), glm::vec3(0.0f, 0.0f, 1.0f)));
    return joint;
}

void testCapsulesGeneratedFromASkeleton() {
    const std::vector<Hitbox> chainMade = HitboxSystem::GenerateFromSkeleton(chain());
    CHECK_EQ(chainMade.size(), std::size_t{2});
    if (chainMade.size() == 2) {
        CHECK(chainMade[0].joint == "j0" && chainMade[1].joint == "j1");
        for (const Hitbox& box : chainMade) {
            CHECK(box.shape == HitboxShape::Capsule && box.group == 0 && bits(box.damage) == bits(1.0f));
            CHECK(std::abs(box.radius - 0.2f) < 1e-5f && std::abs(box.height - 1.4f) < 1e-5f && near3(box.offset, glm::vec3(0.0f, 0.5f, 0.0f)) &&
                  near3(box.rotation, glm::vec3(0.0f)));
        }
    }

    // Bones every way, from a parent whose bind pose is turned: each capsule's ends are the two joints' bind positions.
    const std::vector<glm::vec3> at{glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(1.0f, -1.0f, 0.0f), glm::vec3(2.0f, 1.0f, -1.5f), glm::vec3(1.0f, 0.5f, 2.0f)};
    Skeleton bent;
    bent.joints = {bound("root", -1, at[0], 0.0f), bound("hip", 0, at[1], 90.0f), bound("down", 1, at[2], -30.0f), bound("away", 1, at[3], 0.0f),
                   bound("back", 1, at[4], 45.0f)};
    const std::vector<Hitbox> made = HitboxSystem::GenerateFromSkeleton(bent);
    CHECK_EQ(made.size(), std::size_t{4});
    Rig rig;
    rig.library->Insert("rig:bent", bent, {});
    const entt::entity hero = rig.walker("Hero", glm::vec3(0.0f), made);
    rig.registry.get<MeshComponent>(hero).filePath = "rig:bent";
    const std::vector<HitShape> shapes = rig.shapes();
    CHECK_EQ(shapes.size(), made.size());
    const std::pair<std::size_t, std::size_t> bones[] = {{0, 1}, {1, 2}, {1, 3}, {1, 4}};
    for (std::size_t i = 0; i < shapes.size() && i < 4; ++i) {
        const glm::vec3 a = at[bones[i].first];
        const glm::vec3 b = at[bones[i].second];
        const bool ends = (near3(shapes[i].endA, a) && near3(shapes[i].endB, b)) || (near3(shapes[i].endA, b) && near3(shapes[i].endB, a));
        CHECK_MSG(ends, "bone " + std::to_string(i) + ": " + text3(shapes[i].endA) + " " + text3(shapes[i].endB));
        CHECK_MSG(std::abs(shapes[i].radius - 0.2f * glm::length(b - a)) < 1e-5f, "radius of bone " + std::to_string(i));
    }

    // No capsule for a bone of no length, or from a joint a zone cannot name.
    Skeleton odd;
    odd.joints = {bound("", -1, glm::vec3(0.0f), 0.0f), bound("child", 0, glm::vec3(0.0f, 1.0f, 0.0f), 0.0f), bound("same", 1, glm::vec3(0.0f, 1.0f, 0.0f), 0.0f),
                  bound("child", -1, glm::vec3(5.0f, 0.0f, 0.0f), 0.0f), bound("twin", 3, glm::vec3(5.0f, 1.0f, 0.0f), 0.0f)};
    CHECK_MSG(HitboxSystem::GenerateFromSkeleton(odd).empty(), "nameless, zero length, and a name that means an earlier joint");
    CHECK(HitboxSystem::GenerateFromSkeleton(Skeleton{}).empty());
}

// ---- the debug view --------------------------------------------------------------------------------------------------------------------

void testTheDebugViewDrawsTheZones() {
    Rig rig;
    const entt::entity hero = rig.walker("Hero", glm::vec3(0.0f), {sphereOn("j2", glm::vec3(0.0f, 0.5f, 0.0f), 0.2f)});
    DebugDrawSettings settings;
    settings.hitboxes = true;
    const auto draw = [&](const DebugDrawSettings& with, WorldShapes& shapes) { return DebugDraw::Emit(rig.registry, shapes, with, nullptr); };

    WorldShapes shapes;
    const DebugDrawStats drawn = draw(settings, shapes);
    CHECK(drawn.hitboxLines > 0 && drawn.colliderLines == 0 && drawn.TotalLines() == drawn.hitboxLines);
    // Round the zone the query sees: every vertex on the sphere of radius 0.2 at (0, 2.5, 0).
    std::size_t vertices = 0;
    bool onIt = true;
    for (const auto* list : {&shapes.Vertices(), &shapes.OverlayVertices()}) {
        for (const auto& vertex : *list) {
            ++vertices;
            onIt = onIt && std::abs(glm::length(glm::vec3(vertex.position) - glm::vec3(0.0f, 2.5f, 0.0f)) - 0.2f) < 1e-4f;
        }
    }
    CHECK_MSG(vertices == 2u * drawn.hitboxLines && onIt, "drawn where it is: " + std::to_string(vertices));

    // A capsule and a box are drawn too.
    rig.registry.get<HitboxSetComponent>(hero).hitboxes = chainZones();
    WorldShapes all;
    const DebugDrawStats three = draw(settings, all);
    CHECK(three.hitboxLines > drawn.hitboxLines + 12u);

    // The other switches do not draw them, and nothing draws them for a world without a set or for a frame-clocked animator.
    DebugDrawSettings colliders;
    colliders.colliders = true;
    WorldShapes other;
    CHECK(draw(colliders, other).hitboxLines == 0 && other.Vertices().empty() && other.OverlayVertices().empty());
    rig.registry.get<AnimatorComponent>(hero).simulated = false;
    WorldShapes none;
    CHECK(draw(settings, none).hitboxLines == 0);

    DebugDrawStats sample;
    sample.hitboxLines = 36;
    const std::string block = DebugDraw::FormatDebugDrawBlock({sample}, settings);
    CHECK_MSG(block.find("\n  Hitbox lines: 36 (worst 36)\n") != std::string::npos, block);
    CHECK(DebugDraw::FormatDebugDrawBlock({sample}, colliders).find("Hitbox") == std::string::npos);
}

// "Selected only" (DebugDrawSettings): the zones of the selected skeleton, or of one under the selection, and no other's.
void testTheDebugViewDrawsOnlyTheSelectedZones() {
    Rig rig;
    const entt::entity hero = rig.walker("Hero", glm::vec3(0.0f), {sphereOn("j2", glm::vec3(0.0f, 0.5f, 0.0f), 0.2f)});
    const entt::entity rival = rig.walker("Rival", glm::vec3(10.0f, 0.0f, 0.0f), {sphereOn("j2", glm::vec3(0.0f, 0.5f, 0.0f), 0.2f)});
    DebugDrawSettings settings;
    settings.hitboxes = true;
    const auto lines = [&](WorldShapes& shapes) { return DebugDraw::Emit(rig.registry, shapes, settings, nullptr).hitboxLines; };
    WorldShapes both;
    const uint32_t all = lines(both);
    CHECK(all > 0);
    settings.selectedOnly = true;
    settings.selected = rival;
    WorldShapes one;
    CHECK_EQ(lines(one) * 2u, all);
    bool near10 = true;
    for (const auto* list : {&one.Vertices(), &one.OverlayVertices()}) {
        for (const auto& vertex : *list) near10 = near10 && std::abs(vertex.position.x - 10.0f) < 0.3f;
    }
    CHECK_MSG(near10, "the rival's zone, not the hero's");
    settings.selected = entt::null;
    WorldShapes none;
    CHECK_EQ(lines(none), 0u);
    settings.selected = hero;
    WorldShapes heroOnly;
    CHECK_EQ(lines(heroOnly) * 2u, all);
}

// ---- the inspector ---------------------------------------------------------------------------------------------------------------------

// The inspector's sections, drawn by the real panel with a pointer fed to ImGui by hand (no window, no device; the way test_projectiles does it). A widget is
// found by its ImGui id: the window's, then the entity, then the label.
struct InspectorFrames {
    InspectorFrames(entt::registry& registry, entt::entity entity, AnimationLibrary* library) : registry(registry), entity(entity) {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 4000.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
        panel.SetAnimationLibrary(library);
        for (int i = 0; i < 3; ++i) frame();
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

void testTheInspectorEditsTheZones() {
    // No section without the component.
    {
        Rig rig;
        const entt::entity plain = makeNamed(rig.registry, "Plain", glm::vec3(0.0f));
        InspectorFrames inspector(rig.registry, plain, rig.library.get());
        CHECK(!inspector.pointAt("Add Zone##hitbox") && !inspector.pointAt("Generate from Skeleton##hitbox"));
    }
    // The button adds a zone with the component's defaults, and the generator fills the list from the skeleton the entity wears.
    {
        Rig rig;
        const entt::entity hero = rig.walker("Hero", glm::vec3(0.0f), {});
        rig.registry.emplace<SkinnedMeshComponent>(hero).skeletonID = rig.library->Acquire(kRig);
        InspectorFrames inspector(rig.registry, hero, rig.library.get());
        const bool add = inspector.pointAt("Add Zone##hitbox");
        CHECK_MSG(add, "the section draws");
        if (!add) return;
        inspector.click();
        const auto& zones = rig.registry.get<HitboxSetComponent>(hero).hitboxes;
        CHECK(zones.size() == 1 && zones[0].shape == HitboxShape::Capsule && zones[0].damage == 1.0f);

        const bool generate = inspector.pointAt("Generate from Skeleton##hitbox");
        CHECK(generate);
        if (!generate) return;
        inspector.click();
        const std::vector<Hitbox> expected = HitboxSystem::GenerateFromSkeleton(*rig.library->GetSkeleton(rig.library->Acquire(kRig)));
        CHECK_MSG(expected.size() == 2 && zones.size() == expected.size() && zones[0].joint == "j0" && zones[1].joint == "j1",
                  std::to_string(zones.size()));
        // The list's own widgets exist: one Remove button per zone, inside that zone's id.
        CHECK(inspector.pointAt("Zone 0##hitbox"));
    }
    // Without a skeleton there is nothing to generate from, and the button does nothing.
    {
        Rig rig;
        const entt::entity hero = rig.walker("Hero", glm::vec3(0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f)});
        InspectorFrames inspector(rig.registry, hero, rig.library.get());
        if (inspector.pointAt("Generate from Skeleton##hitbox")) inspector.click();
        CHECK(rig.registry.get<HitboxSetComponent>(hero).hitboxes.size() == 1);
    }
    // And the projectile's box for it.
    {
        Rig rig;
        const entt::entity bullet = shot(rig, glm::vec3(0.0f), false);
        InspectorFrames inspector(rig.registry, bullet, rig.library.get());
        const bool found = inspector.pointAt("Hit Hitboxes##projectile");
        CHECK(found);
        if (found) inspector.click();
        CHECK(rig.registry.get<ProjectileComponent>(bullet).hitHitboxes);
    }
}

// ---- the run ----------------------------------------------------------------------------------------------------------------------------

// ---- the overlap of a sphere (an explosion's question) --------------------------------------------------------------------------------

std::vector<HitboxOverlap> overlapOf(const std::vector<HitShape>& shapes, const glm::vec3& centre, float radius, const QueryFilter& filter = {}) {
    std::vector<HitboxOverlap> out;
    HitboxSystem::Overlap(shapes, centre, radius, filter, out);
    return out;
}

void testASphereAgainstEachShape() {
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const std::vector<HitShape> sphere{roundShape(glm::vec3(0.0f), glm::vec3(0.0f), 1.0f, HitboxShape::Sphere)};
    std::vector<HitboxOverlap> found = overlapOf(sphere, glm::vec3(-5.0f, 0.0f, 0.0f), 4.0f);
    CHECK_MSG(found.size() == 1 && std::abs(found[0].distance - 4.0f) < 1e-5f && near3(found[0].point, glm::vec3(-1.0f, 0.0f, 0.0f)) &&
                  near3(found[0].normal, glm::vec3(-1.0f, 0.0f, 0.0f)) && !found[0].inside,
              "a touch counts " + std::to_string(found.size()));
    CHECK_MSG(overlapOf(sphere, glm::vec3(-5.0f, 0.0f, 0.0f), 3.999f).empty(), "a sphere that stops short");
    found = overlapOf(sphere, glm::vec3(0.0f, 3.0f, 4.0f), 4.5f);
    CHECK_MSG(found.size() == 1 && std::abs(found[0].distance - 4.0f) < 1e-5f && near3(found[0].normal, glm::vec3(0.0f, 0.6f, 0.8f)) &&
                  near3(found[0].point, glm::vec3(0.0f, 0.6f, 0.8f)),
              "off the axes " + std::to_string(found.empty() ? -1.0f : found[0].distance));
    found = overlapOf(sphere, glm::vec3(0.25f, 0.0f, 0.0f), 0.01f);
    CHECK_MSG(found.size() == 1 && found[0].distance == 0.0f && found[0].inside && near3(found[0].point, glm::vec3(0.25f, 0.0f, 0.0f)) &&
                  near3(found[0].normal, glm::vec3(0.0f, 1.0f, 0.0f)),
              "a centre inside is at distance 0, pushed up");
    CHECK_MSG(overlapOf(sphere, glm::vec3(100.0f, 0.0f, 0.0f), inf).size() == 1, "an unbounded sphere reaches everything");
    CHECK_MSG(overlapOf(sphere, glm::vec3(0.0f), 0.0f).empty() && overlapOf(sphere, glm::vec3(0.0f), -1.0f).empty() &&
                  overlapOf(sphere, glm::vec3(0.0f), nan).empty() && overlapOf(sphere, glm::vec3(0.0f), -inf).empty(),
              "no radius, nothing");
    CHECK_MSG(overlapOf(sphere, glm::vec3(nan, 0.0f, 0.0f), 4.0f).empty() && overlapOf(sphere, glm::vec3(inf, 0.0f, 0.0f), inf).empty(),
              "no centre, nothing");

    const std::vector<HitShape> capsule{roundShape(glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 0.5f, HitboxShape::Capsule)};
    found = overlapOf(capsule, glm::vec3(-3.0f, 0.5f, 0.0f), 2.6f);
    CHECK_MSG(found.size() == 1 && std::abs(found[0].distance - 2.5f) < 1e-5f && near3(found[0].point, glm::vec3(-0.5f, 0.5f, 0.0f)),
              "a capsule's side");
    found = overlapOf(capsule, glm::vec3(0.0f, 4.0f, 0.0f), 2.6f);
    CHECK_MSG(found.size() == 1 && std::abs(found[0].distance - 2.5f) < 1e-5f && near3(found[0].point, glm::vec3(0.0f, 1.5f, 0.0f)), "its cap");
    CHECK_MSG(overlapOf(capsule, glm::vec3(0.0f, 4.0f, 0.0f), 2.4f).empty(), "short of the cap");

    HitShape box;
    box.shape = HitboxShape::Box;
    const float r = std::sqrt(0.5f);
    box.axes = glm::mat3(glm::vec3(r, r, 0.0f), glm::vec3(-r, r, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f));   // turned 45 degrees about Z
    box.halfExtent = glm::vec3(1.0f);
    found = overlapOf({box}, glm::vec3(-3.0f, 0.0f, 0.0f), 1.6f);
    CHECK_MSG(found.size() == 1 && std::abs(found[0].distance - (3.0f - std::sqrt(2.0f))) < 1e-4f &&
                  near3(found[0].point, glm::vec3(-std::sqrt(2.0f), 0.0f, 0.0f)),
              "a turned box's edge " + std::to_string(found.empty() ? -1.0f : found[0].distance));
    // Off the face whose normal is (-1, 1, 0)/sqrt2: 3.5/sqrt2 - 1. A box round the turned box would be nearer than 0.6.
    const float face = 3.5f * r - 1.0f;
    CHECK_MSG(overlapOf({box}, glm::vec3(-2.0f, 1.5f, 0.0f), 1.4f).empty(), "the box is turned: not its bounds");
    found = overlapOf({box}, glm::vec3(-2.0f, 1.5f, 0.0f), 1.5f);
    CHECK_MSG(found.size() == 1 && std::abs(found[0].distance - face) < 1e-4f && near3(found[0].normal, glm::vec3(-r, r, 0.0f)),
              "its face " + std::to_string(found.empty() ? -1.0f : found[0].distance));
    found = overlapOf({box}, glm::vec3(0.5f, 0.0f, 0.0f), 0.01f);
    CHECK_MSG(found.size() == 1 && found[0].inside && found[0].distance == 0.0f, "inside a box");
}

void testWhatAnOverlapFindsAndInWhatOrder() {
    Rig rig;
    const std::vector<Hitbox> twins{sphereOn("j0", glm::vec3(0.0f), 0.2f, 7), sphereOn("j0", glm::vec3(0.0f), 0.2f, 8)};
    const entt::entity b = rig.walker("B", glm::vec3(0.0f), twins);
    const entt::entity a = rig.walker("A", glm::vec3(0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f, 9)});
    const entt::entity far = rig.walker("Far", glm::vec3(2.0f, 0.0f, 0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f, 4)});
    const glm::vec3 centre(-1.0f, 0.0f, 0.0f);
    std::vector<HitboxOverlap> found;
    HitboxSystem::OverlapSphereHitboxes(rig.registry, centre, 5.0f, {}, found);
    // By distance, then the stable id (B was made first), then the zone's index; appended to what is there.
    CHECK_MSG(found.size() == 4 && found[0].entity == b && found[0].hitbox == 0 && found[1].entity == b && found[1].hitbox == 1 &&
                  found[2].entity == a && found[3].entity == far && found[3].group == 4,
              "the order " + std::to_string(found.size()));
    CHECK_MSG(found.size() == 4 && std::abs(found[0].distance - 0.8f) < 1e-5f && std::abs(found[3].distance - 2.8f) < 1e-5f, "distances");
    HitboxSystem::OverlapSphereHitboxes(rig.registry, centre, 1.0f, {}, found);
    CHECK_MSG(found.size() == 7, "appended, and a smaller sphere leaves the far one out: " + std::to_string(found.size()));

    // The same scene made the other way round orders A before B.
    Rig other;
    const entt::entity a2 = other.walker("A", glm::vec3(0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f)});
    const entt::entity b2 = other.walker("B", glm::vec3(0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f)});
    found.clear();
    HitboxSystem::OverlapSphereHitboxes(other.registry, centre, 5.0f, {}, found);
    CHECK_MSG(found.size() == 2 && found[0].entity == a2 && found[1].entity == b2, "the smaller id first");

    // What a filter leaves: the layer mask, the ignored entity and what hangs under it, a switched-off one. The surface is the entity's.
    Rig seen;
    Hitbox body = sphereOn("j0", glm::vec3(0.0f), 0.2f);
    body.layer = 1u << 4;
    body.damage = 2.0f;
    const entt::entity hero = seen.walker("Hero", glm::vec3(0.0f), {body});
    seen.registry.emplace<PhysicsMaterialComponent>(hero).surface = 7;
    const entt::entity owner = makeNamed(seen.registry, "Owner", glm::vec3(0.0f));
    const auto count = [&](const QueryFilter& filter) {
        std::vector<HitboxOverlap> out;
        HitboxSystem::OverlapSphereHitboxes(seen.registry, glm::vec3(-1.0f, 0.0f, 0.0f), 5.0f, filter, out);
        return out.size();
    };
    std::vector<HitboxOverlap> one;
    HitboxSystem::OverlapSphereHitboxes(seen.registry, centre, 5.0f, {}, one);
    CHECK_MSG(one.size() == 1 && one[0].surface == SurfaceId{7} && one[0].damage == 2.0f, "surface and damage");
    QueryFilter filter;
    filter.layerMask = 1u << 3;
    CHECK_MSG(count(filter) == 0, "another layer");
    filter.layerMask = 1u << 4;
    CHECK(count(filter) == 1);
    filter = QueryFilter{};
    filter.hitFromInside = false;   // a ray's switch: an overlap has no start
    std::vector<HitboxOverlap> within;
    HitboxSystem::OverlapSphereHitboxes(seen.registry, glm::vec3(0.0f), 1.0f, filter, within);
    CHECK_MSG(within.size() == 1 && within[0].inside, "hitFromInside is not read");
    filter.ignore = hero;
    CHECK_MSG(count(filter) == 0, "the ignored entity");
    filter.ignore = owner;
    CHECK(count(filter) == 1);
    TransformSystem::SetParent(seen.registry, hero, owner);
    CHECK_MSG(count(filter) == 0, "nor what hangs under the ignored one");
    filter.ignore = entt::null;
    Activation::SetActive(seen.registry, hero, false);
    CHECK_MSG(count(filter) == 0, "a switched-off character has no zones");
}

void restProcess() {
    Input::IgnoreLiveDevices(false);
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    Input::BeginTickInput();
    Input::DiscardPendingTickInput();
    Application::ClearQuitRequest();
}

LaunchOptions headlessOptions(const std::string& scene) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene;
    options.maxFrames = 100000;
    options.fixedDelta = 1.0f / 60.0f;
    return options;
}

const std::string kSmoke = "tests/smoke/hitboxes.scene";

// The whole run as a game can see it: the state hash after every frame, and every hit the sweep reported with the frame it came in.
struct Trail {
    std::vector<std::uint64_t> hashes;
    std::vector<std::string> hits;
};

void runOn(SimulationHost& host, int frames, Trail& trail) {
    for (int i = 0; i < frames; ++i) {
        host.RunFrames(1);
        trail.hashes.push_back(host.Hash());
        for (const ProjectileHit& hit : ProjectileSystem::Hits(host.Registry())) {
            std::ostringstream line;
            std::uint32_t bits[3];
            std::memcpy(bits, &hit.point, sizeof bits);
            line << trail.hashes.size() << ' ' << static_cast<int>(hit.outcome) << ' ' << hit.hitbox << ' ' << hit.group << ' ' << bits[0] << ' ' << bits[1] << ' ' << bits[2];
            trail.hits.push_back(line.str());
        }
    }
}

Trail runOf(const std::string& scene, int frames) {
    restProcess();
    Trail trail;
    {
        SimulationHost host(headlessOptions(scene));
        runOn(host, frames, trail);
    }
    restProcess();
    return trail;
}

fs::path scratch(const std::string& name) {
    const fs::path folder = fs::temp_directory_path() / ("ss_hp7_" + name);
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    return folder;
}

// The smoke scene with the head zone a centimetre higher. Empty when the line to move is not there.
std::string movedHead(const fs::path& folder) {
    std::ifstream in(kSmoke, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::size_t at = text.find("1.05,");
    if (at == std::string::npos) return {};
    text.replace(at, 5, "1.06,");
    const fs::path path = folder / "moved.scene";
    std::ofstream(path, std::ios::binary) << text;
    return path.generic_string();
}

int headlessRun(const LaunchOptions& options, std::string& out) {
    restProcess();
    std::ostringstream printed;
    std::ostringstream errors;
    const int code = RunHeadless(options, nullptr, {}, {&printed, &errors});
    out = printed.str() + errors.str();
    restProcess();
    return code;
}

void testAHeadlessRunIsTheSameTwice() {
    const Trail first = runOf(kSmoke, 60);
    const Trail second = runOf(kSmoke, 60);
    CHECK_MSG(!first.hits.empty(), "the shot met something");
    CHECK(first.hashes == second.hashes && first.hits == second.hits);
    bool head = false;
    for (const std::string& hit : first.hits) head = head || hit.find(" 1 1 ") != std::string::npos;   // zone 1, group 1
    CHECK_MSG(head, first.hits.empty() ? std::string("none") : first.hits.front());

    // The control: the head a centimetre higher is another run.
    const fs::path folder = scratch("moved");
    const std::string scene = movedHead(folder);
    CHECK(!scene.empty());
    if (scene.empty()) return;
    const Trail moved = runOf(scene, 60);
    CHECK_MSG(moved.hits != first.hits, "a moved zone is hit at another place");
    CHECK_MSG(moved.hashes != first.hashes, "and the shot that bounced off it flies another way");

    // A recording of the run replays, and does not replay against the moved zone.
    LaunchOptions record = headlessOptions(kSmoke);
    record.maxFrames = 90;
    record.recordPath = (folder / "run.replay").string();
    std::string out;
    const int recorded = headlessRun(record, out);
    CHECK_MSG(recorded == 0, out);
    LaunchOptions replay = record;
    replay.recordPath.clear();
    replay.replayPath = (folder / "run.replay").string();
    const int again = headlessRun(replay, out);
    CHECK_MSG(again == 0 && out.find("result=ok") != std::string::npos, out);
    replay.scenePath = scene;
    const int wrong = headlessRun(replay, out);
    CHECK_MSG(wrong != 0, "a moved zone replayed the recording: " + out);
}

// A checkpoint in the middle of the shot's flight resumes to the same run: the zones are authored data and the history is not state.
void testACheckpointResumesTheShot() {
    const fs::path folder = scratch("checkpoint");
    const auto saveAndRun = [&](sg::SnapshotMode mode, const std::string& slot, Trail& trail) {
        restProcess();
        {
            SimulationHost host(headlessOptions(kSmoke));
            host.RunFrames(10);
            sg::WriteOptions options;
            options.mode = mode;
            options.slot.name = slot;
            options.slot.savedAt = 1798000000.0;
            const sg::WriteResult written = sg::Write(folder, slot, host.Registry(), options);
            CHECK_MSG(written.ok, written.error);
            trail.hashes.push_back(host.Hash());
            runOn(host, 40, trail);
        }
        restProcess();
    };
    const auto restoreAndRun = [&](sg::SnapshotMode mode, const std::string& slot, Trail& trail) {
        restProcess();
        {
            SimulationHost host(headlessOptions(kSmoke));
            sg::RestoreOptions options;
            options.mode = mode;
            options.recover = false;
            const sg::RestoreResult restored = sg::Restore(host.Registry(), folder, slot, options);
            CHECK_MSG(restored.queued, restored.error);
            host.RunFrames(1);
            trail.hashes.push_back(host.Hash());
            runOn(host, 40, trail);
        }
        restProcess();
    };
    Trail original, restored, gameplayOriginal, gameplay;
    saveAndRun(sg::SnapshotMode::Runtime, "runtime", original);
    restoreAndRun(sg::SnapshotMode::Runtime, "runtime", restored);
    CHECK_MSG(!original.hits.empty(), "the shot meets the zone after the save");
    CHECK(original.hashes == restored.hashes && original.hits == restored.hits);
    // The control: a gameplay save keeps no flight, so the comparison can fail.
    saveAndRun(sg::SnapshotMode::Gameplay, "gameplay", gameplayOriginal);
    restoreAndRun(sg::SnapshotMode::Gameplay, "gameplay", gameplay);
    CHECK_MSG(gameplayOriginal.hashes != gameplay.hashes, "a gameplay restore is not the same run");
}

void testTheTickRecordsTheHistory() {
    restProcess();
    {
        SimulationHost host(headlessOptions(kSmoke));
        host.RunFrames(20);
        entt::registry& registry = host.Registry();
        const entt::entity walker = byName(registry, "Walker");
        CHECK(walker != entt::null);
        const HitboxHistory* history = HitboxSystem::History(registry);
        const SimulationClock* clock = registry.ctx().find<SimulationClock>();
        CHECK_MSG(history != nullptr && clock != nullptr, "the tick records");
        if (history == nullptr || clock == nullptr) return;
        CHECK_EQ(history->Size(), static_cast<std::size_t>(20));
        CHECK_MSG(history->Newest()->tick == clock->tick, "the newest is the last tick");
        std::vector<HitShape> now;
        HitboxSystem::Gather(registry, now);
        CHECK_EQ(now.size(), std::size_t{3});
        const std::vector<HitShape>& held = history->Newest()->shapes;
        CHECK(held.size() == now.size());
        for (std::size_t i = 0; i < held.size() && i < now.size(); ++i) {
            CHECK_MSG(sameBits(held[i].centre, now[i].centre) && held[i].entity == now[i].entity, "zone " + std::to_string(i) + " as the tick left it");
        }
        CHECK_MSG(!sameBits(history->Oldest()->shapes[1].centre, now[1].centre), "the clip moved the head");
    }
    restProcess();
}

} // namespace

// ---- a script asks (14.19) ----------------------------------------------------------------------------------------------------------------------

void testAScriptAsksForTheZones() {
    Rig rig;
    const entt::entity hero = character(rig, "Hero", glm::vec3(0.0f));
    rig.registry.emplace<PhysicsMaterialComponent>(hero).surface = 5;
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(rig.registry);
    const SupersonicScriptPhysics& physics = blocks.physics;
    const SupersonicEntity token = ScriptEngine::TokenOf(rig.registry, hero);

    // A shot at head height: the head sphere, which is inside the body's capsule collider; a zone is not a collider, so the collider is not what answers.
    const float origin[3] = {-10.0f, 2.5f, 0.0f};
    const float along[3] = {1.0f, 0.0f, 0.0f};
    SupersonicScriptHitboxHit hit{};
    CHECK_EQ(physics.raycastHitboxes(physics.opaque, origin, along, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0u, &hit), 1);
    const HitboxHit expected = HitboxSystem::RaycastHitboxes(rig.registry, glm::vec3(-10.0f, 2.5f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 100.0f, {});
    CHECK(expected.hit);
    CHECK(hit.entity == token && hit.hitbox == 0 && hit.group == 1 && hit.damage == 4.0f && hit.surface == 5u && hit.flags == 0u);
    CHECK(bits(hit.distance) == bits(expected.distance) && sameBits(glm::vec3(hit.point[0], hit.point[1], hit.point[2]), expected.point) &&
          sameBits(glm::vec3(hit.normal[0], hit.normal[1], hit.normal[2]), expected.normal));
    CHECK_MSG(std::abs(hit.distance - 9.8f) < 1e-4f, "got " + std::to_string(hit.distance));
    SupersonicEntity solid = 0;
    CHECK_EQ(physics.raycastEx(physics.opaque, origin, along, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0, nullptr, nullptr, nullptr, &solid), 1);
    CHECK_MSG(solid == token, "the control: a plain ray meets the body");

    // Inside a zone at the start: distance 0, flagged.
    const float within[3] = {0.0f, 2.5f, 0.0f};
    CHECK_EQ(physics.raycastHitboxes(physics.opaque, within, along, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0u, &hit), 1);
    CHECK(hit.distance == 0.0f && hit.flags == SUPERSONIC_HIT_STARTS_INSIDE);

    // Nothing written for a miss or a refusal.
    const float infinity = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float badOrigin[3] = {nan, 2.5f, 0.0f};
    const float badDirection[3] = {infinity, 0.0f, 0.0f};
    const float none[3] = {0.0f, 0.0f, 0.0f};
    const float high[3] = {-10.0f, 30.0f, 0.0f};
    SupersonicScriptHitboxHit kept{};
    kept.distance = 77.0f;
    const auto refused = [&](const float* from, const float* direction, float range, unsigned int layers) {
        const int answer = physics.raycastHitboxes(physics.opaque, from, direction, range, 0, layers, 0u, &kept);
        return answer == 0 && kept.distance == 77.0f;
    };
    CHECK(refused(high, along, 100.0f, SUPERSONIC_LAYERS_ALL));
    CHECK(refused(badOrigin, along, 100.0f, SUPERSONIC_LAYERS_ALL));
    CHECK(refused(origin, badDirection, 100.0f, SUPERSONIC_LAYERS_ALL));
    CHECK(refused(origin, none, 100.0f, SUPERSONIC_LAYERS_ALL));
    CHECK(refused(origin, along, 0.0f, SUPERSONIC_LAYERS_ALL));
    CHECK(refused(origin, along, -1.0f, SUPERSONIC_LAYERS_ALL));
    CHECK(refused(origin, along, nan, SUPERSONIC_LAYERS_ALL));
    CHECK(refused(origin, along, 5.0f, SUPERSONIC_LAYERS_ALL));
    CHECK(refused(origin, along, 100.0f, 0u));
    CHECK(refused(nullptr, along, 100.0f, SUPERSONIC_LAYERS_ALL));
    CHECK(refused(origin, along, infinity, SUPERSONIC_LAYERS_ALL));   // a zone test needs a finite end: C++'s own answer
    CHECK(!HitboxSystem::RaycastHitboxes(rig.registry, glm::vec3(-10.0f, 2.5f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), infinity, {}).hit);
    CHECK_EQ(physics.raycastHitboxes(physics.opaque, origin, along, std::numeric_limits<float>::max(), 0, SUPERSONIC_LAYERS_ALL, 0u, &hit), 1);
    CHECK_EQ(physics.raycastHitboxes(physics.opaque, origin, along, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0u, nullptr), 0);
    CHECK_EQ(physics.raycastHitboxes(physics.opaque, origin, along, 100.0f, token, SUPERSONIC_LAYERS_ALL, 0u, &hit), 0);

    // An explosion: every zone in reach, the nearest first and only as many as there is room for.
    Rig blast;
    const std::vector<Hitbox> twins{sphereOn("j0", glm::vec3(0.0f), 0.2f, 7), sphereOn("j0", glm::vec3(0.0f), 0.2f, 8)};
    const entt::entity b = blast.walker("B", glm::vec3(0.0f), twins);
    const entt::entity a = blast.walker("A", glm::vec3(0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f, 9)});
    const entt::entity far = blast.walker("Far", glm::vec3(2.0f, 0.0f, 0.0f), {sphereOn("j0", glm::vec3(0.0f), 0.2f, 4)});
    const ScriptEngine::Blocks boom = ScriptEngine::MakeBlocks(blast.registry);
    const float centre[3] = {-1.0f, 0.0f, 0.0f};
    std::vector<SupersonicScriptHitboxHit> found(6);
    CHECK_EQ(boom.physics.overlapHitboxes(boom.physics.opaque, centre, 5.0f, 0, SUPERSONIC_LAYERS_ALL, 0u, found.data(), 6), 4);
    CHECK_MSG(found[0].group == 7 && found[1].group == 8 && found[2].group == 9 && found[3].group == 4, "nearest first, then the engine's order");
    CHECK(found[0].entity == ScriptEngine::TokenOf(blast.registry, b) && found[2].entity == ScriptEngine::TokenOf(blast.registry, a) &&
          found[3].entity == ScriptEngine::TokenOf(blast.registry, far));
    CHECK(std::abs(found[0].distance - 0.8f) < 1e-5f && std::abs(found[3].distance - 2.8f) < 1e-5f && found[0].flags == 0u);
    CHECK(found[4].entity == 0 && found[5].entity == 0);   // only the count was written
    // Each record is the zone C++'s overlap finds, field for field, the normal too.
    std::vector<HitboxOverlap> direct;
    HitboxSystem::OverlapSphereHitboxes(blast.registry, glm::vec3(-1.0f, 0.0f, 0.0f), 5.0f, {}, direct);
    CHECK_EQ(direct.size(), std::size_t{4});
    for (std::size_t i = 0; i < direct.size() && i < 4; ++i) {
        const HitboxOverlap& zone = direct[i];
        const SupersonicScriptHitboxHit& got = found[i];
        CHECK(got.entity == ScriptEngine::TokenOf(blast.registry, zone.entity) && got.hitbox == zone.hitbox && got.group == zone.group && got.damage == zone.damage &&
              got.surface == zone.surface && bits(got.distance) == bits(zone.distance) && sameBits(glm::vec3(got.point[0], got.point[1], got.point[2]), zone.point) &&
              sameBits(glm::vec3(got.normal[0], got.normal[1], got.normal[2]), zone.normal));
    }
    CHECK_MSG(glm::length(direct.front().normal) > 0.9f, "the premise: there is a normal to lose");

    std::vector<SupersonicScriptHitboxHit> two(3);
    two[2].group = 99u;
    CHECK_EQ(boom.physics.overlapHitboxes(boom.physics.opaque, centre, 5.0f, 0, SUPERSONIC_LAYERS_ALL, 0u, two.data(), 2), 2);
    CHECK(two[0].group == 7 && two[1].group == 8 && two[2].group == 99u);

    const float inside[3] = {0.0f, 0.0f, 0.0f};
    CHECK(boom.physics.overlapHitboxes(boom.physics.opaque, inside, 1.0f, 0, SUPERSONIC_LAYERS_ALL, 0u, found.data(), 1) == 1);
    CHECK(found[0].flags == SUPERSONIC_HIT_STARTS_INSIDE);

    const float badCentre[3] = {infinity, 0.0f, 0.0f};
    const auto silent = [&](const float* at, float radius, SupersonicScriptHitboxHit* out, int capacity) {
        return boom.physics.overlapHitboxes(boom.physics.opaque, at, radius, 0, SUPERSONIC_LAYERS_ALL, 0u, out, capacity);
    };
    SupersonicScriptHitboxHit one{};
    one.group = 55u;
    CHECK_EQ(silent(centre, 0.0f, &one, 1), 0);
    CHECK_EQ(silent(centre, -1.0f, &one, 1), 0);
    CHECK_EQ(silent(centre, nan, &one, 1), 0);
    CHECK_EQ(silent(centre, infinity, &one, 1), 0);
    CHECK_EQ(silent(badCentre, 5.0f, &one, 1), 0);
    CHECK_EQ(silent(nullptr, 5.0f, &one, 1), 0);
    CHECK_EQ(silent(centre, 5.0f, &one, 0), 0);
    CHECK_EQ(silent(centre, 5.0f, &one, -1), 0);
    CHECK_EQ(silent(centre, 5.0f, nullptr, 1), 0);
    CHECK(one.group == 55u);
}

// What hitAt says of a shot that met a zone: the zone's place in its set, its group and its multiplier, none of them a collider's defaults.
void testAScriptReadsTheZoneAProjectileMet() {
    Rig rig;
    std::vector<Hitbox> zones{sphereOn("j0", glm::vec3(0.0f), 0.2f, 3), sphereOn("j2", glm::vec3(0.0f, 0.5f, 0.0f), 0.2f, 7)};
    zones[1].damage = 2.5f;
    const entt::entity hero = character(rig, "Hero", glm::vec3(0.0f), std::move(zones));
    shot(rig, glm::vec3(-10.0f, 2.5f, 0.0f));
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(rig.registry);
    CHECK_EQ(fire(rig).size(), std::size_t{1});
    SupersonicScriptProjectileHit hit{};
    CHECK_EQ(blocks.projectiles.hitAt(blocks.projectiles.opaque, 0, &hit), 1);
    CHECK(hit.other == ScriptEngine::TokenOf(rig.registry, hero));
    CHECK_MSG(hit.hitbox == 1u && hit.group == 7u && hit.damage == 2.5f,
              "zone " + std::to_string(hit.hitbox) + ", group " + std::to_string(hit.group) + ", damage " + std::to_string(hit.damage));
}

void runTests() {
    testAScriptAsksForTheZones();
    testAScriptReadsTheZoneAProjectileMet();
    testTheZonesRoundTripThroughAScene();
    testAHandWrittenSetReadsWithDefaultsAndBounds();
    testTheZonesSitOnTheJoints();
    testTheEntityTransformCarriesTheZones();
    testNoZonesWhereThereIsNoPose();
    testARayAgainstEachShape();
    testTheOrderOfATie();
    testWhatAQuerySees();
    testASphereAgainstEachShape();
    testWhatAnOverlapFindsAndInWhatOrder();
    testTheHistoryKeepsTheLastTicks();
    testTheTickRecordsTheHistory();
    testAHeadlessRunIsTheSameTwice();
    testACheckpointResumesTheShot();
    testAProjectileMeetsTheZones();
    testZonesAndMeshColliderCompose();
    testZonesAreTargetsAsColliderAre();
    testWhoseColliderAZonedCharacterKeeps();
    testTheSwitchIsWrittenOnlyWhenSet();
    testCapsulesGeneratedFromASkeleton();
    testTheDebugViewDrawsTheZones();
    testTheDebugViewDrawsOnlyTheSelectedZones();
    testTheInspectorEditsTheZones();
}

TEST_MAIN("test_hitboxes", 235)

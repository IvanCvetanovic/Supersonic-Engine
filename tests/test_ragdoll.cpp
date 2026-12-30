// HP8: ragdolls (core/Ragdoll.hpp) and the cone-twist joint they are made of (core/Joints.hpp).

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/HitboxSystem.hpp"
#include "core/Joints.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/Activation.hpp"
#include "core/AnimationBudget.hpp"
#include "core/AnimationSystem.hpp"
#include "core/CameraRig3D.hpp"
#include "core/CameraRig3DSystem.hpp"
#include "core/CharacterController.hpp"
#include "core/Decals.hpp"
#include "core/Ragdoll.hpp"
#include "core/RagdollSystem.hpp"
#include "core/RootMotion.hpp"
#include "core/SimAnimator.hpp"
#include "core/StateHash.hpp"
#include "core/Skeleton.hpp"
#include "core/PhysicsQueryIndex.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/AssetRefs.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneSwitch.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SimulationHost.hpp"
#include "core/TransformSystem.hpp"
#include "editor/InspectorPanel.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

constexpr float kPi = 3.14159265358979f;
float radians(float degrees) { return degrees * kPi / 180.0f; }
float degrees(float angle) { return angle * 180.0f / kPi; }

// ---- the cone-twist joint, as arithmetic -----------------------------------------------------------------------------------------

// A joint whose cone is centred on -Y (the parent's frame) with the child's bone turned by `swing` about `about` and then twisted by `twist` about
// itself. The references start perpendicular to the bone, as the solver derives them.
Joints::Constraint turned(const glm::vec3& about, float swing, float twist) {
    Joints::Constraint joint;
    joint.type = Joints::Type::ConeTwist;
    const glm::vec3 bone(0.0f, -1.0f, 0.0f);
    const glm::vec3 reference = Joints::PerpendicularTo(bone);
    const glm::quat twisting = glm::angleAxis(twist, bone);
    const glm::quat swinging = glm::angleAxis(swing, glm::normalize(about));
    joint.axisA = swinging * bone;
    joint.axisB = bone;
    joint.referenceA = swinging * (twisting * reference);
    joint.referenceB = reference;
    return joint;
}

void testSwingAndTwistOfKnownRotations() {
    const Joints::Constraint straight = turned({0.0f, 0.0f, 1.0f}, 0.0f, 0.0f);
    CHECK_NEAR(Joints::SwingAngle(straight), 0.0f);
    CHECK_NEAR(Joints::TwistAngle(straight), 0.0f);

    // Twist alone, then a swing on top: the swing does not read as twist, whichever way it went.
    for (const glm::vec3 about : {glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.6f, 0.0f, -0.8f)}) {
        const Joints::Constraint joint = turned(about, radians(30.0f), radians(40.0f));
        CHECK_MSG(std::fabs(degrees(Joints::SwingAngle(joint)) - 30.0f) < 0.01f, "swing " + std::to_string(degrees(Joints::SwingAngle(joint))));
        CHECK_MSG(std::fabs(degrees(Joints::TwistAngle(joint)) - 40.0f) < 0.01f, "twist " + std::to_string(degrees(Joints::TwistAngle(joint))));
        const Joints::Constraint other = turned(about, radians(30.0f), radians(-70.0f));
        CHECK_MSG(std::fabs(degrees(Joints::TwistAngle(other)) + 70.0f) < 0.01f, "twist " + std::to_string(degrees(Joints::TwistAngle(other))));
    }

    // The swing axis turns the cone's centre onto the bone: rotating axisB about it by the swing angle gives axisA.
    const Joints::Constraint joint = turned({0.0f, 0.0f, 1.0f}, radians(50.0f), 0.0f);
    const glm::vec3 axis = Joints::SwingAxis(joint);
    CHECK(glm::length(glm::angleAxis(Joints::SwingAngle(joint), axis) * joint.axisB - joint.axisA) < 1.0e-5f);

    // Folded right back: there is no one plane to swing in, and the answer is still a half turn and a unit axis.
    Joints::Constraint back = turned({0.0f, 0.0f, 1.0f}, kPi, 0.0f);
    back.axisA = -back.axisB;
    CHECK(std::fabs(Joints::SwingAngle(back) - kPi) < 1.0e-3f);
    CHECK(std::fabs(glm::length(Joints::SwingAxis(back)) - 1.0f) < 1.0e-5f);
}

void testTheOvershoots() {
    Joints::Constraint joint = turned({0.0f, 0.0f, 1.0f}, radians(50.0f), radians(20.0f));
    joint.useLimit = true;
    joint.swingLimit = radians(35.0f);
    joint.minAngle = radians(-10.0f);
    joint.maxAngle = radians(10.0f);
    CHECK_MSG(std::fabs(degrees(Joints::SwingOvershoot(joint)) - 15.0f) < 0.01f, "swing over by 15");
    CHECK_MSG(std::fabs(degrees(Joints::TwistOvershoot(joint)) + 10.0f) < 0.01f, "twist has to turn back by 10");

    // Inside both: nothing.
    joint.swingLimit = radians(60.0f);
    joint.maxAngle = radians(30.0f);
    CHECK_EQ(Joints::SwingOvershoot(joint), 0.0f);
    CHECK_EQ(Joints::TwistOvershoot(joint), 0.0f);
    // And no limit is no overshoot, however far.
    joint.swingLimit = radians(5.0f);
    joint.useLimit = false;
    CHECK_EQ(Joints::SwingOvershoot(joint), 0.0f);
    CHECK_EQ(Joints::TwistOvershoot(joint), 0.0f);

    // A twist range that runs past a half turn: -170 degrees is 190, which is inside [170, 200]. A reading that did not move by a turn would report
    // that it is 340 degrees out.
    Joints::Constraint past = turned({0.0f, 0.0f, 1.0f}, 0.0f, radians(-170.0f));
    past.useLimit = true;
    past.swingLimit = radians(90.0f);
    past.minAngle = radians(170.0f);
    past.maxAngle = radians(200.0f);
    CHECK_MSG(Joints::TwistOvershoot(past) == 0.0f, "inside a window past pi");
    CHECK_MSG(std::fabs(degrees(Joints::TwistAngle(past)) + 170.0f) < 0.01f, "CONTROL: the plain reading is outside that window");
}

// ---- the joint in the solver -----------------------------------------------------------------------------------------------------

constexpr float kStep = 1.0f / 60.0f;

// A capsule bone of one metre along its local +X from the anchor, hung from a fixed point by a cone-twist joint whose cone is centred on +X.
struct Arm {
    entt::registry registry;
    entt::entity bone{entt::null};
    glm::vec3 anchor{0.0f, 5.0f, 0.0f};
};

// The bone's own frame: its axis is local +X, so a capsule (along local Y) is a child of no rotation but sits in the body as a box does. A box
// is used, which has an inertia about every axis.
void hang(Arm& arm, bool limited, float swingDegrees) {
    arm.bone = arm.registry.create();
    arm.registry.emplace<TransformComponent>(arm.bone, arm.anchor + glm::vec3(0.5f, 0.0f, 0.0f));
    auto& body = arm.registry.emplace<RigidBodyComponent>(arm.bone);
    body.mass = 2.0f;
    body.angularDamping = 0.5f;
    body.linearDamping = 0.2f;
    body.allowSleep = false;
    arm.registry.emplace<BoxColliderComponent>(arm.bone).size = glm::vec3(1.0f, 0.2f, 0.2f);
    auto& joint = arm.registry.emplace<JointComponent>(arm.bone);
    joint.type = JointComponent::Type::ConeTwist;
    joint.anchor = glm::vec3(-0.5f, 0.0f, 0.0f);
    joint.connectedAnchor = arm.anchor;
    joint.axis = glm::vec3(1.0f, 0.0f, 0.0f);
    joint.connectedAxis = glm::vec3(1.0f, 0.0f, 0.0f);
    joint.swingLimit = radians(swingDegrees);
    joint.minAngle = radians(-20.0f);
    joint.maxAngle = radians(20.0f);
    joint.useLimit = limited;
}

float swingOf(const Arm& arm) {
    const glm::vec3 axis = glm::mat3(arm.registry.get<TransformComponent>(arm.bone).getRotationMatrix()) * glm::vec3(1.0f, 0.0f, 0.0f);
    return degrees(std::acos(std::clamp(glm::dot(glm::normalize(axis), glm::vec3(1.0f, 0.0f, 0.0f)), -1.0f, 1.0f)));
}

float anchorError(const Arm& arm) {
    const TransformComponent& transform = arm.registry.get<TransformComponent>(arm.bone);
    const glm::vec3 at = transform.position + glm::mat3(transform.getRotationMatrix()) * glm::vec3(-0.5f, 0.0f, 0.0f);
    return glm::length(at - arm.anchor);
}

void testAHungArmStopsAtTheConeEdge() {
    Arm limited;
    hang(limited, true, 30.0f);
    Arm free;
    hang(free, false, 30.0f);
    float worstLimited = 0.0f;
    float worstFree = 0.0f;
    float worstAnchor = 0.0f;
    for (int i = 0; i < 240; ++i) {
        PhysicsSystem::Update(limited.registry, kStep);
        PhysicsSystem::Update(free.registry, kStep);
        worstLimited = std::max(worstLimited, swingOf(limited));
        worstFree = std::max(worstFree, swingOf(free));
        worstAnchor = std::max(worstAnchor, anchorError(limited));
    }
    // Measured on GCC 13.3: the worst is 30.005 and it rests at 30.000. A tenth over is the velocity half alone (33.4 with the turn back taken out).
    CHECK_MSG(worstLimited < 30.5f, "never past the edge: " + std::to_string(worstLimited));
    CHECK_MSG(swingOf(limited) > 29.5f && swingOf(limited) < 30.5f, "resting on the edge: " + std::to_string(swingOf(limited)));
    CHECK_MSG(worstFree > 70.0f, "CONTROL: the same arm without limits falls past them: " + std::to_string(worstFree));
    CHECK_MSG(worstAnchor < 0.005f, "and the shoulder stays where it was: " + std::to_string(worstAnchor));
}

// A bone hanging straight down and spun about itself: nothing swings, and the twist is what is left.
struct Spun {
    entt::registry registry;
    entt::entity bone{entt::null};
};

void spin(Spun& spun, bool limited) {
    spun.bone = spun.registry.create();
    spun.registry.emplace<TransformComponent>(spun.bone, glm::vec3(0.0f, 4.5f, 0.0f));
    auto& body = spun.registry.emplace<RigidBodyComponent>(spun.bone);
    body.mass = 1.0f;
    body.angularDamping = 0.0f;
    body.allowSleep = false;
    body.angularVelocity = glm::vec3(0.0f, 6.0f, 0.0f);
    spun.registry.emplace<BoxColliderComponent>(spun.bone).size = glm::vec3(0.2f, 1.0f, 0.2f);
    auto& joint = spun.registry.emplace<JointComponent>(spun.bone);
    joint.type = JointComponent::Type::ConeTwist;
    joint.anchor = glm::vec3(0.0f, 0.5f, 0.0f);
    joint.connectedAnchor = glm::vec3(0.0f, 5.0f, 0.0f);
    joint.axis = glm::vec3(0.0f, -1.0f, 0.0f);
    joint.connectedAxis = glm::vec3(0.0f, -1.0f, 0.0f);
    joint.swingLimit = radians(45.0f);
    joint.minAngle = radians(-25.0f);
    joint.maxAngle = radians(25.0f);
    joint.useLimit = limited;
}

// The turn the bone's own +X has made about the bone, in degrees, from where it started (-180..180).
float twistOf(const Spun& spun) {
    const glm::vec3 x = glm::mat3(spun.registry.get<TransformComponent>(spun.bone).getRotationMatrix()) * glm::vec3(1.0f, 0.0f, 0.0f);
    return degrees(std::atan2(-x.z, x.x));
}

void testASpunBoneStopsAtTheTwistLimit() {
    Spun limited;
    spin(limited, true);
    Spun free;
    spin(free, false);
    float worstLimited = 0.0f;
    float worstFree = 0.0f;
    for (int i = 0; i < 90; ++i) {
        PhysicsSystem::Update(limited.registry, kStep);
        PhysicsSystem::Update(free.registry, kStep);
        worstLimited = std::max(worstLimited, std::fabs(twistOf(limited)));
        worstFree = std::max(worstFree, std::fabs(twistOf(free)));
    }
    CHECK_MSG(worstLimited < 25.5f, "it stops at the twist range: " + std::to_string(worstLimited));
    CHECK_MSG(worstLimited > 24.0f, "it did turn up to the stop: " + std::to_string(worstLimited));
    CHECK_MSG(worstFree > 90.0f, "CONTROL: unlimited it keeps turning: " + std::to_string(worstFree));
}

void testASoftLimitYieldsAndAHardOneDoesNot() {
    Arm hard;
    hang(hard, true, 30.0f);
    Arm soft;
    hang(soft, true, 30.0f);
    auto& joint = soft.registry.get<JointComponent>(soft.bone);
    joint.useSpring = true;
    joint.springFrequency = 2.0f;
    joint.springDamping = 1.0f;
    for (int i = 0; i < 360; ++i) {
        PhysicsSystem::Update(hard.registry, kStep);
        PhysicsSystem::Update(soft.registry, kStep);
    }
    CHECK_MSG(swingOf(soft) > swingOf(hard) + 2.0f, "the soft stop sags further: " + std::to_string(swingOf(soft)) + " against " + std::to_string(swingOf(hard)));
    CHECK_MSG(swingOf(soft) < 75.0f, "but it is a stop: " + std::to_string(swingOf(soft)));
}

void testTheCodecCarriesAConeTwist() {
    entt::registry registry;
    const entt::entity e = registry.create();
    registry.emplace<TransformComponent>(e);
    auto& joint = registry.emplace<JointComponent>(e);
    joint.type = JointComponent::Type::ConeTwist;
    joint.swingLimit = radians(33.0f);
    joint.useLimit = true;
    const std::string text = SceneSerializer::SerializeToString(registry);
    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    const auto view = loaded.view<JointComponent>();
    CHECK_EQ(view.size(), 1u);
    for (const entt::entity found : view) {
        const JointComponent& back = view.get<JointComponent>(found);
        CHECK(back.type == JointComponent::Type::ConeTwist);
        CHECK(std::fabs(back.swingLimit - radians(33.0f)) < 1.0e-5f);
        CHECK(back.useLimit);
    }

    // A joint of another kind writes no new key: an old scene's bytes are as they were.
    joint.type = JointComponent::Type::Hinge;
    CHECK(SceneSerializer::SerializeToString(registry).find("SwingLimit") == std::string::npos);
    CHECK(text.find("SwingLimit") != std::string::npos);
}


// A joint written by hand: the bone's own direction and the cone's middle are two different vectors, and the bodies are not turned from one another. Zero twist is
// that alignment, so a limb inside its cone and inside a twist range round zero is not pushed, whatever the two vectors are. Returns how far (degrees) the limb turned.
float turnAfterARest(const glm::vec3& axis, const glm::vec3& connectedAxis, float low, float high, bool soft, bool toABody, float yaw) {
    entt::registry registry;
    PhysicsSettings settings;
    settings.gravity = glm::vec3(0.0f);
    registry.ctx().insert_or_assign<PhysicsSettings>(std::move(settings));
    const glm::mat3 frame = glm::mat3_cast(glm::angleAxis(yaw, glm::vec3(0.0f, 1.0f, 0.0f)));
    const glm::vec3 at(0.0f, 5.0f, 0.0f);

    entt::entity base = entt::null;
    if (toABody) {
        base = registry.create();
        registry.emplace<TransformComponent>(base, at).rotation = glm::vec3(0.0f, yaw, 0.0f);
        registry.emplace<BoxColliderComponent>(base).size = glm::vec3(0.1f);
    }
    const entt::entity limb = registry.create();
    auto& transform = registry.emplace<TransformComponent>(limb, at + frame * (0.5f * glm::normalize(axis)));
    transform.rotation = glm::vec3(0.0f, yaw, 0.0f);
    registry.emplace<RigidBodyComponent>(limb).allowSleep = false;
    registry.emplace<BoxColliderComponent>(limb).size = glm::vec3(0.3f);
    if (base != entt::null) PhysicsSystem::IgnoreCollision(registry, base, limb);
    auto& joint = registry.emplace<JointComponent>(limb);
    joint.type = JointComponent::Type::ConeTwist;
    joint.connectedBody = base;
    joint.anchor = -0.5f * glm::normalize(axis);
    joint.connectedAnchor = toABody ? glm::vec3(0.0f) : at;
    joint.axis = axis;
    // A world anchor's axis is in the world, a body's in the body's frame.
    joint.connectedAxis = connectedAxis;
    joint.useLimit = true;
    joint.swingLimit = radians(50.0f);
    joint.minAngle = radians(low);
    joint.maxAngle = radians(high);
    joint.useSpring = soft;
    joint.springFrequency = 12.0f;
    joint.springDamping = 1.0f;

    const glm::mat3 before = glm::mat3(registry.get<TransformComponent>(limb).getRotationMatrix());
    for (int i = 0; i < 120; ++i) PhysicsSystem::Update(registry, kStep);
    const glm::mat3 turn = glm::transpose(before) * glm::mat3(registry.get<TransformComponent>(limb).getRotationMatrix());
    return degrees(std::acos(std::clamp((turn[0][0] + turn[1][1] + turn[2][2] - 1.0f) * 0.5f, -1.0f, 1.0f)));
}

void testAHandMadeJointRestsAtTwistZero() {
    struct Case {
        glm::vec3 axis;
        glm::vec3 connected;
        const char* name;
    };
    const Case cases[] = {
        {{0.0f, -1.0f, 0.0f}, {0.5f, -0.866f, 0.0f}, "a bone down, the cone to the side"},
        {{0.0f, -1.0f, 0.0f}, {0.0f, -0.866f, 0.5f}, "a bone down, the cone forward"},
        {{0.0f, -1.0f, 0.0f}, {0.0f, -0.866f, -0.5f}, "a bone down, the cone back"},
        {{1.0f, 0.0f, 0.0f}, {0.866f, 0.5f, 0.0f}, "an arm out, the cone up"},
        {{1.0f, 0.0f, 0.0f}, {0.866f, 0.0f, 0.5f}, "an arm out, the cone forward"},
        {{0.0f, 1.0f, 0.0f}, {0.0f, 0.866f, 0.5f}, "a spine up, the cone forward"},
    };
    for (const Case& c : cases) {
        for (const bool toABody : {false, true}) {
            for (const float yaw : {0.0f, 0.7f}) {
                // A world anchor's frame is the world's, so a limb yawed against it is twisted: only a joint to a body, which is yawed with it, is tried yawed.
                if (!toABody && yaw != 0.0f) continue;
                const std::string where = std::string(c.name) + (toABody ? ", to a body" : ", to the world") + (yaw != 0.0f ? ", yawed" : "");
                const float hard = turnAfterARest(c.axis, c.connected, -20.0f, 20.0f, false, toABody, yaw);
                CHECK_MSG(hard < 1.0f, where + ": turned " + std::to_string(hard));
            }
        }
        const float soft = turnAfterARest(c.axis, c.connected, -20.0f, 20.0f, true, false, 0.0f);
        CHECK_MSG(soft < 1.0f, std::string(c.name) + ", soft: turned " + std::to_string(soft));
    }
    // CONTROL: a range that leaves zero out turns the limb into it, so the limit is read and zero is where it is said to be.
    const float out = turnAfterARest(cases[0].axis, cases[0].connected, 40.0f, 60.0f, false, false, 0.0f);
    CHECK_MSG(out > 30.0f && out < 50.0f, "turned into the range: " + std::to_string(out));
}

// ---- a humanoid ------------------------------------------------------------------------------------------------------------------

struct JointAt {
    const char* name;
    int parent;
    glm::vec3 at;  // where it is in the rest pose, model space
};

// A figure 1.96 high, arms out along x, facing +z. The rest rotations are all identity, so a joint's local translation is its offset from its parent.
const std::vector<JointAt>& humanoidJoints() {
    static const std::vector<JointAt> joints = {
        {"hips", -1, {0.0f, 1.0f, 0.0f}},       {"spine", 0, {0.0f, 1.2f, 0.0f}},      {"chest", 1, {0.0f, 1.4f, 0.0f}},
        {"neck", 2, {0.0f, 1.6f, 0.0f}},        {"head", 3, {0.0f, 1.76f, 0.0f}},      {"headTop", 4, {0.0f, 1.98f, 0.0f}},
        {"shoulder.L", 2, {0.06f, 1.55f, 0.0f}}, {"arm.L", 6, {0.2f, 1.55f, 0.0f}},    {"forearm.L", 7, {0.5f, 1.55f, 0.0f}},
        {"hand.L", 8, {0.76f, 1.55f, 0.0f}},    {"finger.L", 9, {0.84f, 1.55f, 0.0f}}, {"shoulder.R", 2, {-0.06f, 1.55f, 0.0f}},
        {"arm.R", 11, {-0.2f, 1.55f, 0.0f}},    {"forearm.R", 12, {-0.5f, 1.55f, 0.0f}}, {"hand.R", 13, {-0.76f, 1.55f, 0.0f}},
        {"finger.R", 14, {-0.84f, 1.55f, 0.0f}}, {"thigh.L", 0, {0.1f, 0.95f, 0.0f}},  {"shin.L", 16, {0.1f, 0.52f, 0.0f}},
        {"foot.L", 17, {0.1f, 0.08f, 0.0f}},    {"toe.L", 18, {0.1f, 0.02f, 0.17f}},   {"thigh.R", 0, {-0.1f, 0.95f, 0.0f}},
        {"shin.R", 20, {-0.1f, 0.52f, 0.0f}},   {"foot.R", 21, {-0.1f, 0.08f, 0.0f}},  {"toe.R", 22, {-0.1f, 0.02f, 0.17f}},
    };
    return joints;
}

// The same figure, or the same one authored in centimetres under an armature node scaled by a hundredth.
Skeleton humanoid(float unit = 1.0f) {
    Skeleton skeleton;
    const std::vector<JointAt>& joints = humanoidJoints();
    for (const JointAt& at : joints) {
        Joint joint;
        joint.name = at.name;
        joint.parent = at.parent;
        const glm::vec3 from = at.parent >= 0 ? joints[static_cast<std::size_t>(at.parent)].at : glm::vec3(0.0f);
        joint.restTranslation = (at.at - from) / unit;
        if (at.parent < 0 && unit != 1.0f) joint.preTransform = glm::scale(glm::mat4(1.0f), glm::vec3(unit));
        skeleton.joints.push_back(joint);
    }
    // The inverse of each rest matrix, as a loader would give it.
    const std::vector<glm::mat4> rest = Ragdoll::RestMatrices(skeleton);
    for (std::size_t i = 0; i < skeleton.joints.size(); ++i) skeleton.joints[i].inverseBind = glm::inverse(rest[i]);
    return skeleton;
}

const RagdollBone* boneOf(const RagdollDefinition& definition, const std::string& joint) {
    for (const RagdollBone& bone : definition.bones) {
        if (bone.joint == joint) return &bone;
    }
    return nullptr;
}

// ---- the definition --------------------------------------------------------------------------------------------------------------

void testTheRestMatricesAreThePoseThePictureComposes() {
    const Skeleton skeleton = humanoid();
    const std::vector<glm::mat4> rest = Ragdoll::RestMatrices(skeleton);
    CHECK_EQ(rest.size(), skeleton.joints.size());
    for (std::size_t i = 0; i < rest.size(); ++i) CHECK(glm::length(glm::vec3(rest[i][3]) - humanoidJoints()[i].at) < 1.0e-4f);
}

void testTheBonesOfAHumanoid() {
    const RagdollDefinition definition = Ragdoll::Generate(humanoid());
    std::vector<std::string> names;
    for (const RagdollBone& bone : definition.bones) names.push_back(bone.joint + "<" + bone.parent);
    const std::vector<std::string> expected = {"hips<",           "spine<hips",      "chest<spine",   "neck<chest",        "head<neck",
                                               "arm.L<chest",     "forearm.L<arm.L", "arm.R<chest",   "forearm.R<arm.R",   "thigh.L<hips",
                                               "shin.L<thigh.L",  "foot.L<shin.L",   "thigh.R<hips",  "shin.R<thigh.R",    "foot.R<shin.R"};
    std::string got;
    for (const std::string& name : names) got += name + " ";
    CHECK_MSG(names == expected, "the bones and their parents: " + got);
    CHECK_EQ(definition.bones.size(), 15u);

    // One child: a capsule along the segment. Several: a box round them.
    const RagdollBone* thigh = boneOf(definition, "thigh.L");
    CHECK(thigh != nullptr && thigh->shape == RagdollShape::Capsule);
    if (thigh != nullptr) {
        CHECK_MSG(std::fabs(thigh->height - 0.43f) < 1.0e-4f, "height " + std::to_string(thigh->height));
        CHECK_MSG(std::fabs(thigh->radius - 0.18f * 0.43f) < 1.0e-4f, "radius " + std::to_string(thigh->radius));
        CHECK(glm::length(thigh->offset - glm::vec3(0.0f, -0.215f, 0.0f)) < 1.0e-4f);
        CHECK_MSG(glm::length(thigh->rotation * glm::vec3(0.0f, 1.0f, 0.0f) - glm::vec3(0.0f, -1.0f, 0.0f)) < 1.0e-4f, "its +Y runs down the thigh");
    }
    const RagdollBone* hips = boneOf(definition, "hips");
    CHECK(hips != nullptr && hips->shape == RagdollShape::Box);
    if (hips != nullptr) {
        CHECK_MSG(std::fabs(hips->size.x - 0.2f) < 1.0e-4f && std::fabs(hips->size.y - 0.25f) < 1.0e-4f, "hips size " + std::to_string(hips->size.x));
        CHECK_MSG(std::fabs(hips->size.z - 0.196f) < 1.0e-4f, "padded out in z: " + std::to_string(hips->size.z));
        CHECK(glm::length(hips->offset - glm::vec3(0.0f, 0.075f, 0.0f)) < 1.0e-4f);
    }
    float mass = 0.0f;
    for (const RagdollBone& bone : definition.bones) {
        CHECK(bone.mass > 0.0f);
        mass += bone.mass;
    }
    CHECK_MSG(std::fabs(mass - 70.0f) < 0.01f, "the masses sum to the total: " + std::to_string(mass));
    const RagdollBone* foot = boneOf(definition, "foot.L");
    CHECK(thigh != nullptr && foot != nullptr && thigh->mass > foot->mass);

    // CONTROL: a lower threshold gives the hands and the shoulders bodies of their own, and a cap keeps the root and the longest.
    RagdollGenerateOptions fine;
    fine.minBoneFraction = 0.03f;
    const RagdollDefinition more = Ragdoll::Generate(humanoid(), fine);
    CHECK(boneOf(more, "hand.L") != nullptr && boneOf(more, "shoulder.R") != nullptr);
    CHECK(boneOf(definition, "hand.L") == nullptr);
    RagdollGenerateOptions few;
    few.maxBones = 5;
    const RagdollDefinition capped = Ragdoll::Generate(humanoid(), few);
    CHECK_EQ(capped.bones.size(), 5u);
    CHECK(!capped.bones.empty() && capped.bones[0].joint == "hips");
    CHECK_MSG(boneOf(capped, "shin.L") != nullptr && boneOf(capped, "thigh.R") != nullptr, "the longest are kept");
    for (std::size_t i = 1; i < capped.bones.size(); ++i) CHECK(!capped.bones[i].parent.empty());

    // A rig with nothing long enough in it has no bones.
    Skeleton dot;
    dot.joints.resize(1);
    dot.joints[0].name = "root";
    CHECK(Ragdoll::Generate(dot).bones.empty());
    CHECK(Ragdoll::Generate(Skeleton{}).bones.empty());
}

// A rig with a motion root on the floor under the pelvis, as some exporters make: that joint moves the character, it is no bone of the body.
void testAMotionRootGetsNoBody() {
    const auto rig = [](bool branching) {
        Skeleton skeleton;
        const auto add = [&skeleton](const char* name, int parent, const glm::vec3& offset) {
            Joint joint;
            joint.name = name;
            joint.parent = parent;
            joint.restTranslation = offset;
            skeleton.joints.push_back(joint);
        };
        add("root", -1, {0.0f, 0.0f, 0.0f});
        add("pelvis", 0, {0.0f, 1.0f, 0.0f});
        add("spine", 1, {0.0f, 0.2f, 0.0f});
        add("chest", 2, {0.0f, 0.3f, 0.0f});
        if (branching) {
            add("thigh.L", 1, {0.1f, -0.05f, 0.0f});
            add("shin.L", 4, {0.0f, -0.45f, 0.0f});
            add("thigh.R", 1, {-0.1f, -0.05f, 0.0f});
            add("shin.R", 6, {0.0f, -0.45f, 0.0f});
        }
        return skeleton;
    };
    const auto names = [](const RagdollDefinition& definition) {
        std::vector<std::string> all;
        for (const RagdollBone& bone : definition.bones) all.push_back(bone.joint);
        return all;
    };
    const std::vector<std::string> body = names(Ragdoll::Generate(rig(true)));
    CHECK(!body.empty() && body.front() == "pelvis");
    CHECK(std::find(body.begin(), body.end(), "root") == body.end());
    // CONTROL: a chain that does not branch at the second joint keeps its first: it is a limb, not a motion root.
    const std::vector<std::string> chain = names(Ragdoll::Generate(rig(false)));
    CHECK(!chain.empty() && chain.front() == "root");
}

void testARigInCentimetresMakesTheSameDefinition() {
    const RagdollDefinition metres = Ragdoll::Generate(humanoid());
    const RagdollDefinition centimetres = Ragdoll::Generate(humanoid(0.01f));
    CHECK_EQ(centimetres.bones.size(), metres.bones.size());
    for (std::size_t i = 0; i < metres.bones.size() && i < centimetres.bones.size(); ++i) {
        CHECK(centimetres.bones[i].joint == metres.bones[i].joint);
        CHECK(glm::length(centimetres.bones[i].offset - metres.bones[i].offset) < 1.0e-4f);
        CHECK(std::fabs(centimetres.bones[i].radius - metres.bones[i].radius) < 1.0e-4f);
    }
}

void testTheDefinitionRoundTripsThroughItsFile() {
    const RagdollDefinition definition = Ragdoll::Generate(humanoid());
    const std::string text = Ragdoll::ToJson(definition);
    RagdollDefinition back;
    std::string error;
    CHECK_MSG(Ragdoll::Parse(text, back, error), error);
    CHECK_EQ(back.bones.size(), definition.bones.size());
    for (std::size_t i = 0; i < back.bones.size() && i < definition.bones.size(); ++i) {
        const RagdollBone& a = back.bones[i];
        const RagdollBone& b = definition.bones[i];
        CHECK(a.joint == b.joint && a.parent == b.parent && a.shape == b.shape);
        CHECK(a.radius == b.radius && a.height == b.height && a.size == b.size && a.offset == b.offset && a.mass == b.mass);
        CHECK(std::fabs(glm::dot(a.rotation, b.rotation)) > 0.999999f);
        CHECK(a.swingDegrees == b.swingDegrees && a.twistMinDegrees == b.twistMinDegrees && a.twistMaxDegrees == b.twistMaxDegrees);
    }
    CHECK(Ragdoll::ToJson(back) == text);
}

void testABrokenDefinitionIsRefusedWithAReason() {
    const auto refused = [](const std::string& text, const std::string& part) {
        RagdollDefinition out;
        out.bones.resize(3);
        std::string error;
        const bool parsed = Ragdoll::Parse(text, out, error);
        CHECK_MSG(!parsed && error.find(part) != std::string::npos, "expected a refusal naming '" + part + "', got: " + (parsed ? "parsed" : error));
        CHECK_MSG(out.bones.size() == 3u, "and what was there is kept");
    };
    const std::string head = R"({"Version": 1, "Bones": [)";
    const std::string root = R"({"Joint": "a", "Shape": "Capsule", "Radius": 0.1, "Height": 0.4, "Mass": 1})";
    refused("{", "");
    refused(R"({"Version": 2, "Bones": []})", "Version");
    refused(R"({"Version": 1})", "Bones");
    refused(head + "]}", "Bones");
    refused(head + root + R"(, {"Joint": "b", "Parent": "nobody", "Shape": "Capsule", "Radius": 0.1, "Height": 0.4, "Mass": 1}]})", "Parent");
    refused(head + root + R"(, {"Joint": "a", "Parent": "a", "Shape": "Capsule", "Radius": 0.1, "Height": 0.4, "Mass": 1}]})", "twice");
    refused(head + root + R"(, {"Joint": "b", "Shape": "Capsule", "Radius": 0.1, "Height": 0.4, "Mass": 1}]})", "Parent");
    refused(head + R"({"Joint": "a", "Shape": "Ball", "Radius": 0.1, "Height": 0.4, "Mass": 1}]})", "Shape");
    refused(head + R"({"Joint": "a", "Shape": "Capsule", "Radius": -0.1, "Height": 0.4, "Mass": 1}]})", "Radius");
    refused(head + R"({"Joint": "a", "Shape": "Box", "Size": [1, 0, 1], "Mass": 1}]})", "Size");
    refused(head + R"({"Joint": "a", "Shape": "Box", "Size": [1, 1, 1], "Mass": 0}]})", "Mass");
    refused(head + R"({"Joint": "a", "Shape": "Box", "Size": [1, 1, 1], "Mass": 1, "SwingDegrees": 200}]})", "SwingDegrees");
    refused(head + R"({"Joint": "a", "Shape": "Box", "Size": [1, 1, 1], "Mass": 1, "TwistMinDegrees": 20, "TwistMaxDegrees": -20}]})", "Twist");
}

// ---- the spawner -----------------------------------------------------------------------------------------------------------------

struct Town {
    entt::registry registry;
    AnimationLibrary library;
    Skeleton skeleton;
    std::uint32_t rig{0};
};

// The library holds the humanoid, with one clip that bends the left arm down, and the registry has a floor whose top is at y = 0.
void found(Town& town, bool floor = true) {
    town.skeleton = humanoid();
    AnimationClip droop;
    droop.name = "Droop";
    droop.duration = 1.0f;
    AnimChannel channel;
    channel.joint = 7;  // arm.L
    channel.path = AnimPath::Rotation;
    channel.times = {0.0f, 1.0f};
    const glm::quat down = glm::angleAxis(radians(-90.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    channel.values = {glm::vec4(down.x, down.y, down.z, down.w), glm::vec4(down.x, down.y, down.z, down.w)};
    droop.channels = {channel};
    AnimationClip raise = droop;
    raise.name = "Raise";  // the left arm up and out, where gravity takes it from (straight up it would balance)
    const glm::quat up = glm::angleAxis(radians(60.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    raise.channels[0].values = {glm::vec4(up.x, up.y, up.z, up.w), glm::vec4(up.x, up.y, up.z, up.w)};
    AnimationClip walk;
    walk.name = "Walk";
    walk.duration = 1.0f;
    AnimChannel stride;
    stride.joint = 0;  // hips
    stride.path = AnimPath::Translation;
    stride.times = {0.0f, 1.0f};
    stride.values = {glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(0.0f, 1.0f, 3.0f, 0.0f)};
    walk.channels = {stride};
    town.rig = town.library.Insert("test://humanoid", town.skeleton, {droop, raise, walk});
    town.registry.ctx().emplace<AnimationLibrary*>(&town.library);
    town.registry.ctx().emplace<PhysicsSettings>();
    EntityIds::Attach(town.registry);
    if (floor) {
        const entt::entity ground = town.registry.create();
        town.registry.emplace<TransformComponent>(ground, glm::vec3(0.0f, -0.5f, 0.0f));
        town.registry.emplace<BoxColliderComponent>(ground).size = glm::vec3(60.0f, 1.0f, 60.0f);
    }
}

entt::entity person(Town& town, const glm::vec3& at, float yaw = 0.0f) {
    const entt::entity character = town.registry.create();
    auto& transform = town.registry.emplace<TransformComponent>(character, at);
    transform.rotation = glm::vec3(0.0f, yaw, 0.0f);
    town.registry.emplace<MeshComponent>(character).filePath = "test://humanoid";
    town.registry.emplace<AnimatorComponent>(character).clipName = "Droop";
    town.registry.emplace<TagComponent>(character).tag = "person";
    return character;
}

void run(Town& town, int steps) {
    for (int i = 0; i < steps; ++i) {
        PhysicsSystem::Update(town.registry, kStep);
        RagdollSystem::Tick(town.registry, kStep);
    }
}

std::size_t bodiesOf(const Town& town, entt::entity owner) {
    std::size_t count = 0;
    for (const auto [body, bone] : town.registry.view<const RagdollBoneComponent>().each()) {
        if (bone.owner == owner) ++count;
    }
    return count;
}

std::size_t allBones(const Town& town) {
    const auto view = town.registry.view<const RagdollBoneComponent>();
    return static_cast<std::size_t>(std::distance(view.begin(), view.end()));
}

entt::entity bodyOf(const Town& town, entt::entity owner, std::uint32_t joint) {
    for (const auto [body, bone] : town.registry.view<const RagdollBoneComponent>().each()) {
        if (bone.owner == owner && bone.joint == joint) return body;
    }
    return entt::null;
}

glm::vec3 worldAnchor(const entt::registry& registry, entt::entity entity, const glm::vec3& local) {
    return glm::vec3(registry.get<TransformComponent>(entity).getModelMatrix() * glm::vec4(local, 1.0f));
}

// How far apart the two ends of each ragdoll joint are, the worst.
float worstJoint(const Town& town) {
    float worst = 0.0f;
    for (const auto [body, bone, joint] : town.registry.view<const RagdollBoneComponent, const JointComponent>().each()) {
        if (joint.connectedBody == entt::null || !town.registry.valid(joint.connectedBody)) continue;
        worst = std::max(worst, glm::length(worldAnchor(town.registry, body, joint.anchor) -
                                            worldAnchor(town.registry, joint.connectedBody, joint.connectedAnchor)));
    }
    return worst;
}

void testASpawnGivesOneBodyPerBoneWhereTheRestPoseIs() {
    Town town;
    found(town);
    const entt::entity character = person(town, glm::vec3(2.0f, 0.0f, 3.0f), 0.7f);
    town.registry.get<AnimatorComponent>(character).playing = true;

    CHECK(RagdollSystem::Activate(town.registry, character));
    CHECK(RagdollSystem::IsRagdoll(town.registry, character));
    CHECK_EQ(RagdollSystem::BodyCount(town.registry), 15u);
    CHECK_EQ(bodiesOf(town, character), 15u);
    CHECK_MSG(!town.registry.get<AnimatorComponent>(character).playing, "the animator is stopped");
    CHECK(!RagdollSystem::Activate(town.registry, character));
    CHECK_EQ(allBones(town), 15u);

    const RagdollDefinition definition = Ragdoll::Generate(town.skeleton);
    const glm::mat4 world = town.registry.get<TransformComponent>(character).getModelMatrix();
    const std::vector<glm::mat4> rest = Ragdoll::RestMatrices(town.skeleton);
    int joints = 0;
    for (std::uint32_t i = 0; i < town.skeleton.joints.size(); ++i) {
        const RagdollBone* authored = boneOf(definition, town.skeleton.joints[i].name);
        const entt::entity body = bodyOf(town, character, i);
        CHECK_MSG((authored != nullptr) == (body != entt::null), town.skeleton.joints[i].name);
        if (authored == nullptr || body == entt::null) continue;
        const glm::vec3 expected = glm::vec3(world * glm::vec4(glm::vec3(rest[i][3]) + authored->offset, 1.0f));
        const glm::vec3 at = town.registry.get<TransformComponent>(body).position;
        CHECK_MSG(glm::length(at - expected) < 1.0e-4f, town.skeleton.joints[i].name);
        CHECK((town.registry.all_of<RigidBodyComponent, IdComponent>(body)));
        CHECK(town.registry.get<RigidBodyComponent>(body).mass == authored->mass);
        CHECK(authored->shape == RagdollShape::Capsule ? town.registry.all_of<CapsuleColliderComponent>(body)
                                                        : town.registry.all_of<BoxColliderComponent>(body));
        if (town.registry.all_of<JointComponent>(body)) {
            ++joints;
            const JointComponent& joint = town.registry.get<JointComponent>(body);
            CHECK(joint.type == JointComponent::Type::ConeTwist && joint.useLimit);
            CHECK(town.registry.all_of<RagdollBoneComponent>(joint.connectedBody));
        }
    }
    CHECK_EQ(joints, 14);
    CHECK_MSG(worstJoint(town) < 1.0e-4f, "every joint's two ends meet: " + std::to_string(worstJoint(town)));

    // The animator was stopped; taking the ragdoll off gives it back, and the bodies go.
    CHECK(RagdollSystem::Deactivate(town.registry, character));
    CHECK(!RagdollSystem::IsRagdoll(town.registry, character));
    CHECK_EQ(allBones(town), 0u);
    CHECK(town.registry.get<AnimatorComponent>(character).playing);
    CHECK(!RagdollSystem::Deactivate(town.registry, character));

    // An entity that cannot be one.
    const entt::entity bare = town.registry.create();
    town.registry.emplace<TransformComponent>(bare);
    CHECK(!RagdollSystem::Activate(town.registry, bare));
}

void testTheSpawnPoseIsTheRecordedOneElseTheSimulatedAnimators() {
    Town town;
    found(town);
    const std::uint32_t upper = 7;  // arm.L, which the clip turns a quarter turn down from the T of the rest pose
    const std::uint32_t lower = 8;
    const float armCentre = 0.15f;  // half the upper arm
    const glm::vec3 shoulder(0.2f, 1.55f, 0.0f);

    // A simulated animator: the clip's pose, on the tick.
    const entt::entity simulated = person(town, glm::vec3(0.0f));
    town.registry.get<AnimatorComponent>(simulated).simulated = true;
    CHECK(RagdollSystem::Activate(town.registry, simulated));
    const entt::entity arm = bodyOf(town, simulated, upper);
    CHECK(arm != entt::null);
    if (arm != entt::null) {
        const glm::vec3 at = town.registry.get<TransformComponent>(arm).position;
        CHECK_MSG(glm::length(at - (shoulder + glm::vec3(0.0f, -armCentre, 0.0f))) < 1.0e-3f, "the arm hangs as the clip has it: " + std::to_string(at.y));
        CHECK_MSG(worstJoint(town) < 1.0e-4f, "and nothing is pulled apart: " + std::to_string(worstJoint(town)));
        const JointComponent& joint = town.registry.get<JointComponent>(arm);
        CHECK_MSG(joint.swingLimit >= radians(89.0f), "a limit the spawn pose passes is widened to it: " + std::to_string(degrees(joint.swingLimit)));
        // The first step does not throw it back.
        run(town, 1);
        CHECK(town.registry.get<TransformComponent>(arm).position.y < shoulder.y - 0.10f);
        CHECK_MSG(worstJoint(town) < 0.02f, std::to_string(worstJoint(town)));
    }

    // CONTROL: an animator that is not simulated is not read; the rest pose is used, whatever its clock says.
    const entt::entity framed = person(town, glm::vec3(5.0f, 0.0f, 0.0f));
    CHECK(RagdollSystem::Activate(town.registry, framed));
    const entt::entity flat = bodyOf(town, framed, upper);
    if (flat != entt::null) {
        const glm::vec3 at = town.registry.get<TransformComponent>(flat).position - glm::vec3(5.0f, 0.0f, 0.0f);
        CHECK_MSG(glm::length(at - (shoulder + glm::vec3(armCentre, 0.0f, 0.0f))) < 1.0e-3f, "the rest pose's arm is out: " + std::to_string(at.x));
    }

    // A recorded pose wins: the forearm bent up.
    std::vector<glm::mat4> pose = Ragdoll::RestMatrices(town.skeleton);
    for (std::uint32_t i = lower; i < lower + 3; ++i) {
        const glm::vec3 elbow(pose[lower][3]);
        pose[i] = glm::translate(glm::mat4(1.0f), elbow) * glm::mat4_cast(glm::angleAxis(radians(40.0f), glm::vec3(0.0f, 0.0f, 1.0f))) *
                  glm::translate(glm::mat4(1.0f), -elbow) * pose[i];
    }
    const entt::entity told = person(town, glm::vec3(-5.0f, 0.0f, 0.0f));
    town.registry.get<AnimatorComponent>(told).simulated = true;
    RagdollActivation activation;
    activation.pose = pose;
    CHECK(RagdollSystem::Activate(town.registry, told, activation));
    const entt::entity bent = bodyOf(town, told, lower);
    if (bent != entt::null) {
        const glm::vec3 at = town.registry.get<TransformComponent>(bent).position - glm::vec3(-5.0f, 0.0f, 0.0f);
        const glm::vec3 expected = glm::vec3(0.5f, 1.55f, 0.0f) + glm::vec3(std::cos(radians(40.0f)), std::sin(radians(40.0f)), 0.0f) * 0.13f;
        CHECK_MSG(glm::length(at - expected) < 1.0e-3f, "the forearm as it was recorded: " + std::to_string(at.y));
    }
}

void testVelocityAndImpulse() {
    Town town;
    found(town);
    const entt::entity character = person(town, glm::vec3(0.0f));
    auto& body = town.registry.emplace<RigidBodyComponent>(character);
    body.isKinematic = true;
    body.velocity = glm::vec3(3.0f, 0.0f, 0.0f);
    CHECK(RagdollSystem::Activate(town.registry, character));
    for (const auto [e, bone, rigid] : town.registry.view<RagdollBoneComponent, RigidBodyComponent>().each()) {
        CHECK(rigid.velocity == glm::vec3(3.0f, 0.0f, 0.0f));
    }
    CHECK(RagdollSystem::Deactivate(town.registry, character));

    RagdollActivation shot;
    shot.velocity = glm::vec3(0.0f);
    shot.impulse = glm::vec3(0.0f, 0.0f, -20.0f);
    shot.impulsePoint = glm::vec3(0.05f, 1.8f, 0.1f);  // at the head
    CHECK(RagdollSystem::Activate(town.registry, character, shot));
    const entt::entity head = bodyOf(town, character, 4);
    const entt::entity foot = bodyOf(town, character, 18);
    CHECK(head != entt::null && foot != entt::null);
    if (head != entt::null && foot != entt::null) {
        const RigidBodyComponent& pushed = town.registry.get<RigidBodyComponent>(head);
        CHECK_MSG(pushed.velocity.z < -1.0f, "the head was pushed: " + std::to_string(pushed.velocity.z));
        CHECK(glm::length(pushed.angularVelocity) > 0.1f);
        CHECK(town.registry.get<RigidBodyComponent>(foot).velocity == glm::vec3(0.0f));
    }
    CHECK(RagdollSystem::Deactivate(town.registry, character));

    // With no point the first bone is pushed at its middle: no spin.
    RagdollActivation shove;
    shove.impulse = glm::vec3(0.0f, 0.0f, 9.0f);
    CHECK(RagdollSystem::Activate(town.registry, character, shove));
    const entt::entity hips = bodyOf(town, character, 0);
    if (hips != entt::null) {
        CHECK(town.registry.get<RigidBodyComponent>(hips).velocity.z > 0.0f);
        CHECK(town.registry.get<RigidBodyComponent>(hips).angularVelocity == glm::vec3(0.0f));
    }
}

// Feet on the floor, standing up and pushed over.
entt::entity push(Town& town, const glm::vec3& impulse, float freezeAfter, float x = 0.0f) {
    const entt::entity character = person(town, glm::vec3(x, 0.01f, 0.0f));
    town.registry.emplace<RagdollComponent>(character).freezeAfter = freezeAfter;
    RagdollActivation activation;
    activation.impulse = impulse;
    activation.impulsePoint = glm::vec3(x, 1.45f, 0.0f);
    CHECK(RagdollSystem::Activate(town.registry, character, activation));
    return character;
}

// How far past its cone the worst joint is, degrees.
float worstSwingPast(Town& town) {
    float over = 0.0f;
    for (const auto [body, bone, joint] : town.registry.view<RagdollBoneComponent, JointComponent>().each()) {
        Joints::Constraint constraint;
        const glm::mat3 a = glm::mat3(town.registry.get<TransformComponent>(body).getRotationMatrix());
        const glm::mat3 b = glm::mat3(town.registry.get<TransformComponent>(joint.connectedBody).getRotationMatrix());
        constraint.axisA = glm::normalize(a * joint.axis);
        constraint.axisB = glm::normalize(b * joint.connectedAxis);
        over = std::max(over, degrees(Joints::SwingAngle(constraint) - joint.swingLimit));
    }
    return over;
}

// The lowest point of any capsule of any ragdoll body, metres. The floor's top is y = 0.
float lowestPoint(const Town& town) {
    float low = 1.0e9f;
    for (const auto [body, bone, transform, capsule] : town.registry.view<const RagdollBoneComponent, const TransformComponent, const CapsuleColliderComponent>().each()) {
        const float half = std::max(0.0f, capsule.height * 0.5f - capsule.radius);
        const float up = std::abs(glm::mat3(transform.getRotationMatrix())[1].y);
        low = std::min(low, transform.position.y - up * half - capsule.radius);
    }
    return low;
}

// Runs until every ragdoll body sleeps: the tick it did, or -1. `worst` is the widest a joint came apart on the way.
int runUntilAsleep(Town& town, int ticks, float& worst) {
    for (int i = 0; i < ticks; ++i) {
        run(town, 1);
        worst = std::max(worst, worstJoint(town));
        bool all = true;
        for (const auto [e, bone, rigid] : town.registry.view<RagdollBoneComponent, RigidBodyComponent>().each()) {
            all = all && rigid.isSleeping;
        }
        if (all) return i;
    }
    return -1;
}

void testAHumanoidFallsAndSleepsWithItsLimits() {
    Town town;
    found(town);
    const entt::entity character = push(town, glm::vec3(25.0f, 0.0f, 10.0f), 0.0f);
    float worst = 0.0f;
    CHECK_MSG(runUntilAsleep(town, 1800, worst) >= 0, "it lies still and sleeps");
    CHECK_MSG(lowestPoint(town) > -0.02f, "nothing rests inside the floor: " + std::to_string(lowestPoint(town)));
    CHECK_MSG(worst < 0.2f, "the joints held in the fall: " + std::to_string(worst));
    CHECK_MSG(worstJoint(town) < 0.05f, "and are together at rest: " + std::to_string(worstJoint(town)));
    CHECK_MSG(town.registry.get<TransformComponent>(bodyOf(town, character, 4)).position.y < 0.6f, "it fell over");
    CHECK_EQ(bodiesOf(town, character), 15u);  // freezeAfter 0: never

    // The limits are soft (12 Hz) and yield under the weight of a heap: measured 9 degrees at the worst on GCC 13.3, at rest.
    const float over = worstSwingPast(town);
    CHECK_MSG(over < 15.0f, "no joint is far past its cone: " + std::to_string(over));

    // CONTROL: without limits the same fall bends some joint far past its cone.
    Town loose;
    found(loose);
    push(loose, glm::vec3(25.0f, 0.0f, 10.0f), 0.0f);
    for (auto [entity, joint] : loose.registry.view<JointComponent>().each()) joint.useLimit = false;
    run(loose, 900);
    const float past = worstSwingPast(loose);
    CHECK_MSG(past > 30.0f, "CONTROL: unlimited, a joint goes past: " + std::to_string(past));

    // CONTROL: a ragdoll that collides with nothing falls through the floor, and lowestPoint sees it.
    Town ghost;
    found(ghost);
    const entt::entity gone = person(ghost, glm::vec3(0.0f, 0.01f, 0.0f));
    ghost.registry.emplace<RagdollComponent>(gone).collidesWith = 0;
    CHECK(RagdollSystem::Activate(ghost.registry, gone));
    run(ghost, 120);
    CHECK(lowestPoint(ghost) < -1.0f);
}

void testPushedAnyWayItComesToRest() {
    const glm::vec3 pushes[] = {{-25.0f, 0.0f, 10.0f}, {0.0f, 0.0f, 30.0f}, {40.0f, 0.0f, 0.0f},
                                {60.0f, 20.0f, 30.0f}, {15.0f, 0.0f, -15.0f}, {0.0f, 0.0f, 0.0f}};
    for (const glm::vec3& impulse : pushes) {
        Town town;
        found(town);
        push(town, impulse, 0.0f);
        float worst = 0.0f;
        const std::string what = std::to_string(impulse.x) + " " + std::to_string(impulse.z);
        CHECK_MSG(runUntilAsleep(town, 1800, worst) >= 0, "it comes to rest: " + what);
        CHECK_MSG(lowestPoint(town) > -0.02f, "nothing rests inside the floor: " + what);
        CHECK_MSG(worst < 0.2f, "the joints held: " + std::to_string(worst));
    }

    // CONTROL: left to the physics' own sleeping, some of these heaps are still creeping after the same 30 seconds.
    int awake = 0;
    for (const glm::vec3& impulse : pushes) {
        Town town;
        found(town);
        const entt::entity character = push(town, impulse, 0.0f);
        town.registry.get<RagdollComponent>(character).restDistance = 0.0f;
        float worst = 0.0f;
        if (runUntilAsleep(town, 1800, worst) < 0) ++awake;
    }
    CHECK_MSG(awake > 0, "CONTROL: without resting, one stays awake");
}

// The lowest point of any ragdoll body, capsule or box, metres. The floor's top is y = 0.
float deepestPart(const Town& town) {
    float low = lowestPoint(town);
    for (const auto [body, bone, transform, box] : town.registry.view<const RagdollBoneComponent, const TransformComponent, const BoxColliderComponent>().each()) {
        const glm::mat3 r = glm::mat3(transform.getRotationMatrix());
        const glm::vec3 h = box.size * 0.5f;
        low = std::min(low, transform.position.y - (std::abs(r[0].y) * h.x + std::abs(r[1].y) * h.y + std::abs(r[2].y) * h.z));
    }
    return low;
}

// What 72 pushes of the figure at the chest leave behind: twelve ways round, three strengths, with and without lift.
struct Sweep {
    int pushes{0};
    int deep{0};    // pushes that leave a body more than 2 cm in the floor
    int awake{0};   // pushes whose figure had not come to rest in 30 seconds
    float lowest{0.0f};
    float past{0.0f};  // the furthest a joint rests past its cone, degrees
};

Sweep sweepOfPushes(bool keepLimbsOut) {
    Sweep sweep;
    for (int way = 0; way < 12; ++way) {
        for (const float strength : {15.0f, 30.0f, 50.0f}) {
            for (const float lift : {0.0f, 20.0f}) {
                Town town;
                found(town);
                if (keepLimbsOut) town.registry.ctx().emplace<RagdollSettings>().keepLimbsOutOfLevel = true;
                const float angle = static_cast<float>(way) * kPi / 6.0f;
                push(town, glm::vec3(strength * std::cos(angle), lift, strength * std::sin(angle)), 0.0f);
                float worst = 0.0f;
                if (runUntilAsleep(town, 1800, worst) < 0) ++sweep.awake;
                const float low = deepestPart(town);
                sweep.lowest = std::min(sweep.lowest, low);
                if (low < -0.02f) ++sweep.deep;
                sweep.past = std::max(sweep.past, worstSwingPast(town));
                ++sweep.pushes;
            }
        }
    }
    return sweep;
}

// HP8's known weakness: the soft swing-limit spring turns a limb into the floor, the contact lifts it by translation and its joint pulls it straight back,
// so it can rest inside the floor for good. RagdollSettings::keepLimbsOutOfLevel fixes it. The counts are chaotic from compiler to compiler, so the bounds
// have room: measured on GCC 13.3, without the switch 14 pushes leave a body more than 2 cm in (9.3 cm at most) and a joint rests up to 26 degrees past its
// cone; with it 3 (2.4 cm) and 13 degrees. See the card (docs/planning/2026-11-27-plan/cards/HP8.md).
void testAHardPushDoesNotLeaveALimbInTheFloor() {
    const Sweep kept = sweepOfPushes(true);
    CHECK_EQ(kept.pushes, 72);
    CHECK_MSG(kept.deep <= 8, "pushes that leave a body more than 2 cm in the floor: " + std::to_string(kept.deep));
    CHECK_MSG(kept.lowest > -0.04f, "and the deepest: " + std::to_string(kept.lowest));
    CHECK_MSG(kept.past < 20.0f, "no joint rests far past its cone: " + std::to_string(kept.past));
    CHECK_MSG(kept.awake <= 2, "and they come to rest: " + std::to_string(kept.awake) + " did not");

    // CONTROL: the same pushes without the switch show the weakness.
    const Sweep asItWas = sweepOfPushes(false);
    CHECK_MSG(asItWas.deep > kept.deep, "CONTROL: without it more stay in the floor: " + std::to_string(asItWas.deep));
    CHECK_MSG(asItWas.lowest < -0.04f, "CONTROL: and deeper: " + std::to_string(asItWas.lowest));
}

// What is below a bone in the test of the rule.
enum class Under { Level, Mover, Crate };

// One step for a bone lying 3 cm in what is below it (or `depth`), hung by a cone-twist joint that wants it 7 cm lower, on a body above. The bone's height
// after the step.
float boneHeightAfterAStep(bool isBone, Under under, float swingDegrees, float depth = 0.03f, bool keepLimbsOut = true) {
    entt::registry registry;
    registry.ctx().emplace<PhysicsSettings>();
    registry.ctx().emplace<RagdollSettings>().keepLimbsOutOfLevel = keepLimbsOut;
    const entt::entity ground = registry.create();
    registry.emplace<TransformComponent>(ground, glm::vec3(0.0f, -0.5f, 0.0f));
    registry.emplace<BoxColliderComponent>(ground).size = glm::vec3(10.0f, 1.0f, 10.0f);
    if (under != Under::Level) {
        auto& rigid = registry.emplace<RigidBodyComponent>(ground);
        rigid.isKinematic = under == Under::Mover;
        rigid.useGravity = false;
        rigid.mass = 1000.0f;
    }

    const auto body = [&](const glm::vec3& at) {
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity, at);
        auto& rigid = registry.emplace<RigidBodyComponent>(entity);
        rigid.useGravity = false;
        rigid.integrateAfterSolve = true;
        return entity;
    };
    const entt::entity bone = body(glm::vec3(0.0f, 0.1f - depth, 0.0f));
    registry.get<TransformComponent>(bone).rotation = glm::vec3(0.0f, 0.0f, kPi * 0.5f);  // lying: its axis (local +Y) points along -X
    auto& capsule = registry.emplace<CapsuleColliderComponent>(bone);
    capsule.radius = 0.1f;
    capsule.height = 0.4f;
    if (isBone) registry.emplace<RagdollBoneComponent>(bone);
    const entt::entity parent = body(glm::vec3(0.0f, 0.5f, 0.0f));
    registry.emplace<SphereColliderComponent>(parent).radius = 0.05f;

    auto& joint = registry.emplace<JointComponent>(bone);
    joint.type = JointComponent::Type::ConeTwist;
    joint.connectedBody = parent;
    joint.connectedAnchor = glm::vec3(0.0f, 0.02f - 0.5f, 0.0f);
    joint.axis = glm::vec3(0.0f, 1.0f, 0.0f);
    const float swing = radians(swingDegrees);
    joint.connectedAxis = glm::vec3(-std::cos(swing), 0.0f, std::sin(swing));  // swung in the level plane, so the spring turns it about the vertical
    joint.useLimit = true;
    joint.swingLimit = radians(30.0f);
    joint.useSpring = true;
    joint.springFrequency = 12.0f;
    joint.springDamping = 1.0f;

    PhysicsSystem::Update(registry, kStep);
    return registry.get<TransformComponent>(bone).position.y;
}

// The rule itself, one step at a time: a ragdoll bone resting in level geometry, with its joint past its swing cone, is not pulled back into it by that
// joint; the other end takes that share. Each control changes one thing and the joint pulls it down as it always has.
void testABoneInTheLevelIsNotPulledBackIntoIt() {
    // The contact pushes it up 2 cm, from 7 cm to 9: the joint, on its own, would take it down to about 5.5.
    CHECK_MSG(boneHeightAfterAStep(true, Under::Level, 60.0f) > 0.085f, "a bone past its cone stays where the contact put it");
    CHECK_MSG(boneHeightAfterAStep(true, Under::Mover, 60.0f) > 0.085f, "and on a kinematic mover");
    CHECK_MSG(boneHeightAfterAStep(false, Under::Level, 60.0f) < 0.07f, "CONTROL: a jointed body that is no ragdoll bone is pulled in");
    CHECK_MSG(boneHeightAfterAStep(true, Under::Level, 0.0f) < 0.07f, "CONTROL: a bone inside its cone is pulled in");
    CHECK_MSG(boneHeightAfterAStep(true, Under::Crate, 60.0f) < 0.07f, "CONTROL: a body that moves under it is no floor");
    CHECK_MSG(boneHeightAfterAStep(true, Under::Level, 60.0f, 0.003f) < 0.075f, "CONTROL: within the solver's slop it is pulled as ever");
    CHECK_MSG(boneHeightAfterAStep(true, Under::Level, 60.0f, 0.03f, false) < 0.07f, "CONTROL: switched off, it is pulled in as before");
    CHECK_MSG(!RagdollSettings{}.keepLimbsOutOfLevel, "and it is off unless a game asks");
}

// The same step against a wall instead: its face at x = 0 and the level at x < 0, the bone upright 3 cm in it, the body above it (here: beside it) out at x = 0.5.
// The bone's x after the step. Which way a surface faces is judged against the registry's gravity, so turning gravity turns this wall into a floor.
float boneOutOfAWallAfterAStep(const glm::vec3& gravity) {
    entt::registry registry;
    registry.ctx().emplace<PhysicsSettings>().gravity = gravity;
    registry.ctx().emplace<RagdollSettings>().keepLimbsOutOfLevel = true;
    const entt::entity wall = registry.create();
    registry.emplace<TransformComponent>(wall, glm::vec3(-0.5f, 0.0f, 0.0f));
    registry.emplace<BoxColliderComponent>(wall).size = glm::vec3(1.0f, 10.0f, 10.0f);

    const auto body = [&](const glm::vec3& at) {
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity, at);
        auto& rigid = registry.emplace<RigidBodyComponent>(entity);
        rigid.useGravity = false;
        rigid.integrateAfterSolve = true;
        return entity;
    };
    const entt::entity bone = body(glm::vec3(0.07f, 0.0f, 0.0f));  // upright: its axis (local +Y) points along +Y
    auto& capsule = registry.emplace<CapsuleColliderComponent>(bone);
    capsule.radius = 0.1f;
    capsule.height = 0.4f;
    registry.emplace<RagdollBoneComponent>(bone);
    const entt::entity parent = body(glm::vec3(0.5f, 0.0f, 0.0f));
    registry.emplace<SphereColliderComponent>(parent).radius = 0.05f;

    auto& joint = registry.emplace<JointComponent>(bone);
    joint.type = JointComponent::Type::ConeTwist;
    joint.connectedBody = parent;
    joint.connectedAnchor = glm::vec3(0.02f - 0.5f, 0.0f, 0.0f);
    joint.axis = glm::vec3(0.0f, 1.0f, 0.0f);
    const float swing = radians(60.0f);
    joint.connectedAxis = glm::vec3(0.0f, std::cos(swing), std::sin(swing));  // swung in the wall's plane
    joint.useLimit = true;
    joint.swingLimit = radians(30.0f);
    joint.useSpring = true;
    joint.springFrequency = 12.0f;
    joint.springDamping = 1.0f;

    PhysicsSystem::Update(registry, kStep);
    return registry.get<TransformComponent>(bone).position.x;
}

// A limb lies in the floor, which gravity holds it on. In a narrow place the rule must not hand the pull of a wall to the other end of the joint: that
// pushes the figure across into the other wall and the joint comes apart, so a surface that does not face up is not one the rule acts on.
void testAWallIsNoFloorForTheRule() {
    CHECK_MSG(boneOutOfAWallAfterAStep(glm::vec3(0.0f, -9.81f, 0.0f)) < 0.07f, "a wall: the joint pulls the bone in as it always has");
    CHECK_MSG(boneOutOfAWallAfterAStep(glm::vec3(0.0f)) < 0.07f, "and with no gravity, up is +Y");
    CHECK_MSG(boneOutOfAWallAfterAStep(glm::vec3(-9.81f, 0.0f, 0.0f)) > 0.085f, "CONTROL: gravity into the wall makes it the floor");
}

// Activation leaves the character's own collider on: the standing capsule of a dead character stays in the way until the game switches it off. This holds what
// the card tells a game to do about it (docs/planning/2026-11-27-plan/cards/HP8.md, "A dead character's own collider").
void testADeadCharactersColliderStaysUntilTheGameSwitchesItOff() {
    enum class Then { Leave, Remove, NoPartners, NoLayer };
    for (const Then then : {Then::Leave, Then::Remove, Then::NoPartners, Then::NoLayer}) {
        Town town;
        found(town);
        const entt::entity character = person(town, glm::vec3(0.0f));
        {
            auto& capsule = town.registry.emplace<CapsuleColliderComponent>(character);
            capsule.radius = 0.3f;
            capsule.height = 1.9f;
            capsule.center = glm::vec3(0.0f, 0.95f, 0.0f);
            town.registry.emplace<RigidBodyComponent>(character).isKinematic = true;
        }
        RagdollActivation shot;
        shot.impulse = glm::vec3(0.0f, 0.0f, -30.0f);
        shot.impulsePoint = glm::vec3(0.0f, 1.45f, 0.0f);
        CHECK(RagdollSystem::Activate(town.registry, character, shot));
        if (then == Then::Remove) town.registry.remove<CapsuleColliderComponent>(character);
        if (then == Then::NoPartners || then == Then::NoLayer) town.registry.get<CapsuleColliderComponent>(character).collidesWith = 0;
        if (then == Then::NoLayer) town.registry.get<CapsuleColliderComponent>(character).layer = 0;
        run(town, 120);
        const PhysicsSystem::RayHit ray = PhysicsSystem::Raycast(town.registry, glm::vec3(0.0f, 1.7f, 3.0f), glm::vec3(0.0f, 0.0f, -1.0f), 10.0f, QueryFilter{});
        const bool met = ray.hit && ray.entity == character;
        // A collider that collides with nothing is still seen by a ray; one on no layer is not.
        CHECK_EQ(met, then == Then::Leave || then == Then::NoPartners);
        CHECK(RagdollSystem::Deactivate(town.registry, character));
        CHECK(town.registry.get<AnimatorComponent>(character).playing);
        CHECK_EQ(bodiesOf(town, character), std::size_t{0});
    }
}

void testARestingRagdollWakesWhenItIsHit() {
    Town town;
    found(town);
    const entt::entity character = push(town, glm::vec3(25.0f, 0.0f, 10.0f), 0.0f);
    float worst = 0.0f;
    CHECK(runUntilAsleep(town, 1800, worst) >= 0);
    run(town, 90);  // well past the rest window
    const entt::entity head = bodyOf(town, character, 4);
    const float mass = town.registry.get<RigidBodyComponent>(head).mass;
    const float before = town.registry.get<TransformComponent>(head).position.y;
    CHECK(PhysicsSystem::AddImpulse(town.registry, head, glm::vec3(0.0f, 1.5f * mass, 0.0f)));
    run(town, 3);
    CHECK_MSG(!town.registry.get<RigidBodyComponent>(head).isSleeping, "the hit wakes it and it is not put back");
    CHECK_MSG(town.registry.get<TransformComponent>(head).position.y > before + 0.02f, "and it moves");
    CHECK_MSG(runUntilAsleep(town, 1800, worst) >= 0, "then comes to rest again");
}

std::uint64_t hashOfARun(const glm::vec3& impulse) {
    Town town;
    found(town);
    push(town, impulse, 0.0f);
    run(town, 120);
    return StateHash::Compute(town.registry);
}

// ---- the pose follows the bodies -----------------------------------------------------------------------------------------------

entt::entity skinned(Town& town, const glm::vec3& at) {
    const entt::entity character = person(town, at);
    town.registry.emplace<SkinnedMeshComponent>(character).skeletonID = town.rig;
    auto& renderable = town.registry.emplace<RenderableComponent>(character);
    renderable.localBoundsMin = glm::vec3(-0.9f, 0.0f, -0.2f);
    renderable.localBoundsMax = glm::vec3(0.9f, 2.0f, 0.2f);
    return character;
}

// The largest difference between the palette the character draws with and its ragdoll's pose; huge without one.
float paletteApart(Town& town, entt::entity character) {
    std::vector<glm::mat4> model;
    if (!RagdollSystem::ModelPose(town.registry, character, model)) return 1.0e9f;
    const SkinnedMeshComponent& skin = town.registry.get<SkinnedMeshComponent>(character);
    if (skin.jointMatrices.size() != model.size()) return 1.0e9f;
    float apart = 0.0f;
    for (std::size_t j = 0; j < model.size(); ++j) {
        const glm::mat4 want = model[j] * town.skeleton.joints[j].inverseBind;
        for (int c = 0; c < 4; ++c) apart = std::max(apart, glm::length(skin.jointMatrices[j][c] - want[c]));
    }
    return apart;
}

// Where joint `j` is in the model, as the palette draws it.
glm::vec3 drawnAt(const Town& town, entt::entity character, std::size_t j) {
    const SkinnedMeshComponent& skin = town.registry.get<SkinnedMeshComponent>(character);
    return glm::vec3(AnimationSystem::JointModelMatrix(town.skeleton, skin.jointMatrices, j)[3]);
}

void testThePictureFollowsTheBodies() {
    Town town;
    found(town);
    const entt::entity character = skinned(town, glm::vec3(0.0f, 0.01f, 0.0f));
    const entt::entity bare = skinned(town, glm::vec3(8.0f, 0.01f, 0.0f));
    town.registry.remove<AnimatorComponent>(bare);
    const entt::entity standing = skinned(town, glm::vec3(-8.0f, 0.01f, 0.0f));  // never a ragdoll: the control
    RagdollActivation activation;
    activation.velocity = glm::vec3(2.0f, 0.0f, 1.0f);
    town.registry.emplace<RagdollComponent>(character).freezeAfter = 0.0f;
    town.registry.emplace<RagdollComponent>(bare).freezeAfter = 0.0f;
    CHECK(RagdollSystem::Activate(town.registry, character, activation));
    CHECK(RagdollSystem::Activate(town.registry, bare, activation));
    run(town, 120);
    AnimationSystem::EvaluatePoses(town.registry, town.library);
    CHECK_MSG(paletteApart(town, character) < 1.0e-4f, "drawn as its bodies have it");
    CHECK_MSG(paletteApart(town, bare) < 1.0e-4f, "and one with no animator too");
    CHECK_MSG(drawnAt(town, character, 4).y < 1.0f, "the head is down: " + std::to_string(drawnAt(town, character, 4).y));
    CHECK_MSG(glm::distance(drawnAt(town, standing, 4), glm::vec3(0.0f, 1.76f, 0.0f)) < 1.0e-3f, "CONTROL: no ragdoll, the clip's");

    // The bounds hold the pose, which the bind box does not.
    const RenderableComponent& renderable = town.registry.get<RenderableComponent>(character);
    int outsideBind = 0;
    for (std::size_t j = 0; j < town.skeleton.joints.size(); ++j) {
        const glm::vec3 p = drawnAt(town, character, j);
        const glm::vec3 slack(1.0e-3f);
        CHECK(glm::all(glm::greaterThanEqual(p, renderable.localBoundsMin - slack)) &&
              glm::all(glm::lessThanEqual(p, renderable.localBoundsMax + slack)));
        if (p.x < -0.9f || p.x > 0.9f || p.y < 0.0f || p.y > 2.0f || p.z < -0.2f || p.z > 0.2f) ++outsideBind;
    }
    CHECK_MSG(outsideBind > 0, "CONTROL: some joint has left the bind box");

    // Frozen: the same pose with no bodies.
    CHECK(RagdollSystem::Freeze(town.registry, bare));
    AnimationSystem::EvaluatePoses(town.registry, town.library);
    CHECK_EQ(bodiesOf(town, bare), 0u);
    CHECK_MSG(paletteApart(town, bare) < 1.0e-4f, "drawn as it was kept");

    // Let go: the clip again.
    CHECK(RagdollSystem::Deactivate(town.registry, character));
    AnimationSystem::EvaluatePoses(town.registry, town.library);
    CHECK_MSG(glm::distance(drawnAt(town, character, 4), drawnAt(town, standing, 4)) < 1.0e-3f, "back on its feet with its animator");
}

// HP8 with HS14: a unit whose turn it is not keeps the pose it has, and what a ragdoll left in its palette is not a pose a level of detail may keep. Without that,
// a ragdoll taken off a unit out of view was drawn as the heap until the unit came into view.
void testAPoseARagdollWroteIsNotKeptByALevelOfDetail() {
    Town town;
    found(town);
    const entt::entity character = skinned(town, glm::vec3(0.0f, 0.01f, 0.0f));
    const entt::entity standing = skinned(town, glm::vec3(8.0f, 0.01f, 0.0f));  // never a ragdoll: the control
    AnimationBudget& budget = AnimationBudget::Get(town.registry);
    budget.offscreenInterval = 0;
    const auto pose = [&] {
        TransformSystem::UpdateWorldTransforms(town.registry);
        AnimationSystem::EvaluatePoses(town.registry, town.library);
    };
    pose();  // no view yet: both are posed, once
    // A view of somewhere else, which neither is in.
    town.registry.ctx().insert_or_assign<AnimationView>(
        AnimationView{glm::ortho(100.0f, 140.0f, -20.0f, 20.0f, -20.0f, 20.0f), glm::vec3(120.0f, 0.0f, 0.0f)});
    pose();
    CHECK_EQ(budget.stats.held, 2u);

    town.registry.emplace<RagdollComponent>(character).freezeAfter = 0.0f;
    CHECK(RagdollSystem::Activate(town.registry, character));
    run(town, 120);
    pose();
    CHECK_MSG(paletteApart(town, character) < 1.0e-4f, "a ragdoll is posed by its bodies, in view or out of it");
    CHECK_MSG(drawnAt(town, character, 4).y < 1.0f, "the head is down: " + std::to_string(drawnAt(town, character, 4).y));

    CHECK(RagdollSystem::Deactivate(town.registry, character));
    pose();
    CHECK_MSG(glm::distance(drawnAt(town, character, 4), drawnAt(town, standing, 4)) < 1.0e-3f,
              "let go out of view it is posed by its clip again: " + std::to_string(drawnAt(town, character, 4).y));
    CHECK_EQ(budget.stats.held, 1u);  // the control is still held
}

void testTheSimulationReadsTheBodiesPose() {
    Town town;
    found(town);
    const entt::entity character = person(town, glm::vec3(0.0f, 0.01f, 0.0f));
    town.registry.emplace<RagdollComponent>(character).freezeAfter = 0.0f;
    const std::uint32_t head = 4;
    glm::mat4 read(1.0f);
    CHECK_MSG(SimAnimationSystem::JointModelMatrices(town.registry, character, &head, 1, &read) == 0, "CONTROL: a frame-clock pose is not read");
    CHECK(RagdollSystem::Activate(town.registry, character));
    run(town, 60);
    const auto matches = [&]() {
        std::vector<glm::mat4> model;
        if (!RagdollSystem::ModelPose(town.registry, character, model)) return false;
        if (SimAnimationSystem::JointModelMatrices(town.registry, character, &head, 1, &read) != 1) return false;
        float apart = 0.0f;
        for (int c = 0; c < 4; ++c) apart = std::max(apart, glm::length(read[c] - model[head][c]));
        return apart < 1.0e-5f;
    };
    CHECK_MSG(matches(), "the bodies' pose, on the tick");
    CHECK(read[3][1] < 1.6f);
    town.registry.remove<AnimatorComponent>(character);
    CHECK_MSG(matches(), "with no animator");
    CHECK(RagdollSystem::Freeze(town.registry, character));
    CHECK_MSG(matches(), "and frozen");
}

void testTwoRunsAreOne() {
    const std::uint64_t first = hashOfARun(glm::vec3(25.0f, 0.0f, 10.0f));
    CHECK(first == hashOfARun(glm::vec3(25.0f, 0.0f, 10.0f)));
    CHECK_MSG(first != hashOfARun(glm::vec3(-25.0f, 0.0f, 10.0f)), "CONTROL: another push is another run");
}

void testASleepingRagdollIsFrozen() {
    Town town;
    found(town);
    const entt::entity character = push(town, glm::vec3(25.0f, 0.0f, 10.0f), 0.5f);
    const entt::entity kept = push(town, glm::vec3(-25.0f, 0.0f, 10.0f), 0.0f, 8.0f);
    run(town, 900);
    const RagdollStateComponent& state = town.registry.get<RagdollStateComponent>(character);
    CHECK(state.frozen);
    CHECK_EQ(bodiesOf(town, character), 0u);
    CHECK_EQ(state.links.size(), 0u);
    CHECK_EQ(state.frozenPose.size(), town.skeleton.joints.size());
    CHECK(!RagdollSystem::Freeze(town.registry, character));
    CHECK_MSG(bodiesOf(town, kept) == 15u, "CONTROL: freezeAfter 0 keeps its bodies");
}

void testTheCapFreezesTheOldest() {
    Town town;
    found(town);
    town.registry.ctx().emplace<RagdollSettings>().maxBodies = 30;
    const entt::entity first = person(town, glm::vec3(0.0f));
    const entt::entity second = person(town, glm::vec3(3.0f, 0.0f, 0.0f));
    const entt::entity third = person(town, glm::vec3(6.0f, 0.0f, 0.0f));
    CHECK(RagdollSystem::Activate(town.registry, first));
    CHECK(RagdollSystem::Activate(town.registry, second));
    CHECK_EQ(RagdollSystem::BodyCount(town.registry), 30u);
    CHECK(!town.registry.get<RagdollStateComponent>(first).frozen);
    CHECK(RagdollSystem::Activate(town.registry, third));
    CHECK_EQ(RagdollSystem::BodyCount(town.registry), 30u);
    CHECK(town.registry.get<RagdollStateComponent>(first).frozen);
    CHECK(!town.registry.get<RagdollStateComponent>(second).frozen && !town.registry.get<RagdollStateComponent>(third).frozen);
    CHECK_EQ(allBones(town), 30u);

    // One that cannot fit at all is refused, and freezes nobody.
    town.registry.ctx().get<RagdollSettings>().maxBodies = 10;
    const entt::entity fourth = person(town, glm::vec3(9.0f, 0.0f, 0.0f));
    CHECK(!RagdollSystem::Activate(town.registry, fourth));
    CHECK(!RagdollSystem::IsRagdoll(town.registry, fourth));
    CHECK(town.registry.get<AnimatorComponent>(fourth).playing);
    CHECK_EQ(RagdollSystem::BodyCount(town.registry), 30u);

    // CONTROL: with room nobody is frozen.
    Town roomy;
    found(roomy);
    const entt::entity a = person(roomy, glm::vec3(0.0f));
    const entt::entity b = person(roomy, glm::vec3(3.0f, 0.0f, 0.0f));
    const entt::entity c = person(roomy, glm::vec3(6.0f, 0.0f, 0.0f));
    CHECK(RagdollSystem::Activate(roomy.registry, a) && RagdollSystem::Activate(roomy.registry, b) && RagdollSystem::Activate(roomy.registry, c));
    CHECK_EQ(RagdollSystem::BodyCount(roomy.registry), 45u);
    CHECK(!roomy.registry.get<RagdollStateComponent>(a).frozen);
}

void testLimbsDoNotCollideAndACharacterThatGoesTakesItsBodies() {
    Town town;
    found(town);
    const entt::entity character = person(town, glm::vec3(0.0f));
    town.registry.emplace<CapsuleColliderComponent>(character).height = 1.9f;
    CHECK(RagdollSystem::Activate(town.registry, character));
    std::vector<entt::entity> bodies;
    for (const auto [e, bone] : town.registry.view<RagdollBoneComponent>().each()) bodies.push_back(e);
    bool every = true;
    for (const entt::entity a : bodies) {
        for (const entt::entity b : bodies) {
            if (a != b) every = every && PhysicsSystem::IsCollisionIgnored(town.registry, a, b);
        }
        every = every && PhysicsSystem::IsCollisionIgnored(town.registry, a, character);
    }
    CHECK_MSG(every, "no limb collides with another, and none with the character");

    // CONTROL: selfCollide leaves them colliding.
    const entt::entity loose = person(town, glm::vec3(6.0f, 0.0f, 0.0f));
    town.registry.emplace<RagdollComponent>(loose).selfCollide = true;
    CHECK(RagdollSystem::Activate(town.registry, loose));
    CHECK(!PhysicsSystem::IsCollisionIgnored(town.registry, bodyOf(town, loose, 0), bodyOf(town, loose, 17)));

    town.registry.destroy(character);
    CHECK_EQ(allBones(town), 30u);  // CONTROL: not until the tick
    RagdollSystem::Tick(town.registry, kStep);
    CHECK_EQ(allBones(town), 15u);
}

void testASwitchedOffCharactersRagdollIsFrozen() {
    Town town;
    found(town);
    const entt::entity off = person(town, glm::vec3(0.0f, 0.5f, 0.0f));
    const entt::entity on = person(town, glm::vec3(4.0f, 0.5f, 0.0f));
    CHECK(RagdollSystem::Activate(town.registry, off));
    CHECK(RagdollSystem::Activate(town.registry, on));
    run(town, 5);
    Activation::SetActive(town.registry, off, false);
    run(town, 1);
    const auto& state = town.registry.get<RagdollStateComponent>(off);
    CHECK_MSG(state.frozen && bodiesOf(town, off) == 0u, "no bodies keep falling and colliding for a character that is switched off");
    CHECK(!state.frozenPose.empty());
    CHECK_MSG(!town.registry.get<RagdollStateComponent>(on).frozen && bodiesOf(town, on) == 15u, "CONTROL: the one still on keeps its bodies");
}

// ---- saving, hashing and scenes --------------------------------------------------------------------------------------------------

namespace fs = std::filesystem;
namespace sg = Supersonic::SaveGame;

fs::path scratch(const std::string& name) {
    const fs::path folder = fs::temp_directory_path() / "supersonic_ragdoll" / name;
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    return folder;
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
}

LaunchOptions headlessOptions(const fs::path& scene) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene.string();
    options.maxFrames = 100000;
    options.fixedDelta = kStep;
    return options;
}

// A floor and the person, standing a little above it.
fs::path writeStage(const fs::path& folder) {
    entt::registry registry;
    const entt::entity ground = registry.create();
    registry.emplace<TransformComponent>(ground, glm::vec3(0.0f, -0.5f, 0.0f));
    registry.emplace<BoxColliderComponent>(ground).size = glm::vec3(60.0f, 1.0f, 60.0f);
    const entt::entity character = registry.create();
    registry.emplace<TagComponent>(character).tag = "person";
    registry.emplace<TransformComponent>(character, glm::vec3(0.0f, 0.2f, 0.0f));
    registry.emplace<MeshComponent>(character).filePath = "test://humanoid";
    registry.emplace<RagdollComponent>(character).freezeAfter = 0.5f;
    const fs::path path = folder / "stage.scene";
    std::ofstream(path, std::ios::binary) << SceneSerializer::SerializeSnapshot(registry);
    return path;
}

void insertRig(entt::registry& registry) {
    AnimationLibrary* const* library = registry.ctx().find<AnimationLibrary*>();
    CHECK(library != nullptr && *library != nullptr);
    if (library != nullptr && *library != nullptr) (*library)->Insert("test://humanoid", humanoid(), {});
}

entt::entity tagged(entt::registry& registry, const std::string& tag) {
    for (const auto [entity, name] : registry.view<const TagComponent>().each()) {
        if (name.tag == tag) return entity;
    }
    return entt::null;
}

void testARuntimeSlotCarriesARagdoll() {
    const fs::path folder = scratch("slot");
    const fs::path scene = writeStage(folder);
    const auto where = [&](const std::string& name) { return folder / name; };
    const auto write = [&](const std::string& name, sg::SnapshotMode mode, entt::registry& registry) {
        sg::WriteOptions options;
        options.mode = mode;
        options.slot.name = "checkpoint";
        options.slot.savedAt = 1798000000.0;
        const sg::WriteResult written = sg::Write(where(name), "checkpoint", registry, options);
        CHECK_MSG(written.ok, written.error);
    };
    // Mid-fall, and frozen: 40 ticks in, and 320 ticks in.
    std::uint64_t atEnd = 0;
    std::vector<glm::mat4> endPose;
    bool endFrozen = false;
    {
        restProcess();
        SimulationHost host(headlessOptions(scene));
        insertRig(host.Registry());
        host.RunFrames(2);
        const entt::entity character = tagged(host.Registry(), "person");
        RagdollActivation activation;
        activation.impulse = glm::vec3(60.0f, 0.0f, 25.0f);
        CHECK(RagdollSystem::Activate(host.Registry(), character, activation));
        host.RunFrames(40);
        write("falling", sg::SnapshotMode::Runtime, host.Registry());
        write("plain", sg::SnapshotMode::Gameplay, host.Registry());
        host.RunFrames(280);
        atEnd = host.Hash();
        endFrozen = host.Registry().get<RagdollStateComponent>(character).frozen;
        CHECK(RagdollSystem::ModelPose(host.Registry(), character, endPose));
        write("frozen", sg::SnapshotMode::Runtime, host.Registry());
    }
    CHECK_MSG(endFrozen, "the oracle run froze its ragdoll, so the second slot holds a frozen one");

    const auto restore = [&](SimulationHost& host, const std::string& name, sg::SnapshotMode mode) {
        sg::RestoreOptions options;
        options.mode = mode;
        options.recover = false;
        const sg::RestoreResult result = sg::Restore(host.Registry(), where(name), "checkpoint", options);
        CHECK_MSG(result.queued, result.error);
    };
    {
        restProcess();
        SimulationHost host(headlessOptions(scene));
        insertRig(host.Registry());
        restore(host, "falling", sg::SnapshotMode::Runtime);
        host.RunFrames(1);
        const entt::entity character = tagged(host.Registry(), "person");
        CHECK_MSG(RagdollSystem::IsRagdoll(host.Registry(), character) && RagdollSystem::BodyCount(host.Registry()) == 15u,
                  "it comes back a ragdoll of 15 bodies");
        host.RunFrames(280);
        CHECK_EQ(host.Hash(), atEnd);
        CHECK(RagdollSystem::IsRagdoll(host.Registry(), character) && host.Registry().get<RagdollStateComponent>(character).frozen);
    }
    {
        restProcess();
        SimulationHost host(headlessOptions(scene));
        insertRig(host.Registry());
        restore(host, "frozen", sg::SnapshotMode::Runtime);
        host.RunFrames(1);
        const entt::entity character = tagged(host.Registry(), "person");
        std::vector<glm::mat4> pose;
        CHECK(RagdollSystem::ModelPose(host.Registry(), character, pose));
        bool same = pose.size() == endPose.size();
        for (std::size_t i = 0; same && i < pose.size(); ++i) same = pose[i] == endPose[i];
        CHECK_MSG(same, "the frozen pose comes back bit for bit");
    }
    {
        // CONTROL: a Gameplay slot does not carry it. The bodies go and the character is no ragdoll.
        restProcess();
        SimulationHost host(headlessOptions(scene));
        insertRig(host.Registry());
        restore(host, "plain", sg::SnapshotMode::Gameplay);
        host.RunFrames(3);
        const entt::entity character = tagged(host.Registry(), "person");
        CHECK(character != entt::null && !RagdollSystem::IsRagdoll(host.Registry(), character));
        CHECK_EQ(RagdollSystem::BodyCount(host.Registry()), 0u);
        std::size_t loose = 0;
        for (const auto [entity, name] : host.Registry().view<const TagComponent>().each()) loose += name.tag.find(" ragdoll ") != std::string::npos;
        CHECK_MSG(loose == 0, std::to_string(loose) + " loose bodies are left");
    }
    restProcess();
}

// A Gameplay slot takes no ragdoll along (HP8 with S20): the character comes back where it was saved, moving again, and no bone is ever in the world with it.
void testAGameplaySlotLeavesNothingOfARagdoll() {
    const fs::path folder = scratch("plainslot");
    entt::registry stage;
    CHECK(SceneSerializer::Deserialize(stage, writeStage(folder).string()).ok);
    const entt::entity built = tagged(stage, "person");
    auto& collider = stage.emplace<CapsuleColliderComponent>(built);
    collider.radius = 0.35f;
    collider.height = 1.8f;
    collider.center = glm::vec3(0.0f, 0.9f, 0.0f);
    stage.emplace<RigidBodyComponent>(built).useGravity = false;
    auto& animator = stage.emplace<AnimatorComponent>(built);
    const fs::path scene = folder / "body.scene";

    // A tick animator and a frame-clock one (which the windowed app gives a rigged model): a ragdoll stops both, and neither may come back stopped.
    for (const auto& [limp, simulated] : {std::pair{false, true}, std::pair{true, true}, std::pair{true, false}}) {
        animator.simulated = simulated;
        std::ofstream(scene, std::ios::binary) << SceneSerializer::SerializeSnapshot(stage);
        glm::vec3 savedAt(0.0f);
        {
            restProcess();
            SimulationHost host(headlessOptions(scene));
            insertRig(host.Registry());
            host.RunFrames(2);
            const entt::entity character = tagged(host.Registry(), "person");
            if (limp) CHECK(RagdollSystem::Activate(host.Registry(), character));
            CHECK_EQ(host.Registry().get<AnimatorComponent>(character).playing, !limp);
            host.RunFrames(2);
            savedAt = host.Registry().get<TransformComponent>(character).position;
            sg::WriteOptions options;
            options.slot.name = "plain";
            options.slot.savedAt = 1798000000.0;
            CHECK(sg::Write(folder, "plain", host.Registry(), options).ok);
            // Writing changes nothing in the world that wrote.
            CHECK_EQ(host.Registry().get<AnimatorComponent>(character).playing, !limp);
            CHECK_EQ(RagdollSystem::IsRagdoll(host.Registry(), character), limp);
        }
        restProcess();
        SimulationHost host(headlessOptions(scene));
        insertRig(host.Registry());
        sg::RestoreOptions options;
        options.recover = false;
        CHECK(sg::Restore(host.Registry(), folder, "plain", options).queued);
        host.RunFrames(60);
        const entt::entity character = tagged(host.Registry(), "person");
        CHECK(character != entt::null && !RagdollSystem::IsRagdoll(host.Registry(), character));
        CHECK_EQ(RagdollSystem::BodyCount(host.Registry()), 0u);
        const glm::vec3 at = host.Registry().get<TransformComponent>(character).position;
        const float moved = glm::length(at - savedAt);
        const float speed = glm::length(host.Registry().get<RigidBodyComponent>(character).velocity);
        CHECK_MSG(moved < 1.0e-4f && speed < 1.0e-4f, std::string(limp ? (simulated ? "limp: " : "limp, frame clock: ") : "standing: ") + "moved " + std::to_string(moved) + ", at speed " + std::to_string(speed));
        CHECK_MSG(host.Registry().get<AnimatorComponent>(character).playing, limp ? (simulated ? "limp: the animator is left stopped" : "limp, frame clock: the animator is left stopped") : "standing: the animator is left stopped");
    }
    restProcess();
}

void testTheHashSeesTheRagdoll() {
    Town town;
    found(town);
    const entt::entity character = person(town, glm::vec3(0.0f, 0.3f, 0.0f));
    CHECK(RagdollSystem::Activate(town.registry, character));
    run(town, 5);
    const std::uint64_t base = StateHash::Compute(town.registry);
    CHECK_EQ(StateHash::Compute(town.registry), base);
    auto& state = town.registry.get<RagdollStateComponent>(character);
    state.stillAt.assign(state.links.size(), glm::vec3(0.0f));
    state.frozenPose.assign(state.rest.size(), glm::mat4(1.0f));
    const std::uint64_t prepared = StateHash::Compute(town.registry);
    CHECK(prepared != base);
    const auto differs = [&](const char* what, auto mutate) {
        const RagdollStateComponent before = state;
        mutate(state);
        CHECK_MSG(StateHash::Compute(town.registry) != prepared, what);
        state = before;
        CHECK_EQ(StateHash::Compute(town.registry), prepared);
    };
    differs("serial", [](RagdollStateComponent& s) { s.serial += 1; });
    differs("frozen", [](RagdollStateComponent& s) { s.frozen = true; });
    differs("asleepFor", [](RagdollStateComponent& s) { s.asleepFor += 0.5f; });
    differs("stillFor", [](RagdollStateComponent& s) { s.stillFor += 0.5f; });
    differs("resting", [](RagdollStateComponent& s) { s.resting = !s.resting; });
    differs("wasPlaying", [](RagdollStateComponent& s) { s.wasPlaying = !s.wasPlaying; });
    differs("stillAt", [](RagdollStateComponent& s) { s.stillAt[3].y += 0.1f; });
    differs("link joint", [](RagdollStateComponent& s) { s.links[2].joint += 1; });
    differs("link body", [](RagdollStateComponent& s) { std::swap(s.links[1].body, s.links[2].body); });
    differs("link bind", [](RagdollStateComponent& s) { s.links[2].bind[3].x += 0.1f; });
    differs("rest", [](RagdollStateComponent& s) { s.rest[1][3].x += 0.1f; });
    differs("frozen pose", [](RagdollStateComponent& s) { s.frozenPose[4][3].z += 0.1f; });

    const entt::entity body = bodyOf(town, character, 0);
    auto& bone = town.registry.get<RagdollBoneComponent>(body);
    bone.joint += 1;
    CHECK_MSG(StateHash::Compute(town.registry) != prepared, "a bone's joint");
    bone.joint -= 1;
    CHECK_EQ(StateHash::Compute(town.registry), prepared);

    // The switch that keeps a limb out of the floor changes what the solver computes: on it is another run, off (settings present) it is the same one.
    auto& settings = town.registry.ctx().emplace<RagdollSettings>();
    CHECK_EQ(StateHash::Compute(town.registry), prepared);
    settings.keepLimbsOutOfLevel = true;
    CHECK_MSG(StateHash::Compute(town.registry) != prepared, "the limb switch");
    settings.keepLimbsOutOfLevel = false;
    CHECK_EQ(StateHash::Compute(town.registry), prepared);

    // A definition file is part of what the run is: other content, another hash.
    const fs::path folder = scratch("digest");
    const fs::path path = folder / "a.ragdoll";
    const auto make = [&path](entt::registry& registry) {
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        registry.emplace<RagdollComponent>(entity).definitionPath = path.generic_string();
    };
    std::ofstream(path, std::ios::binary) << Ragdoll::ToJson(Ragdoll::Generate(humanoid()));
    entt::registry first;
    make(first);
    const std::uint64_t cold = StateHash::Compute(first);
    CHECK_EQ(StateHash::Compute(first), cold);
    entt::registry second;
    make(second);
    CHECK_EQ(StateHash::Compute(second), cold);
    RagdollGenerateOptions heavier;
    heavier.totalMass = 90.0f;
    std::ofstream(path, std::ios::binary) << Ragdoll::ToJson(Ragdoll::Generate(humanoid(), heavier));
    entt::registry changed;
    make(changed);
    CHECK(StateHash::Compute(changed) != cold);
}

void testTheCodecCarriesARagdollComponent() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& ragdoll = registry.emplace<RagdollComponent>(entity);
    ragdoll.definitionPath = "a.ragdoll";
    ragdoll.layer = 4;
    ragdoll.collidesWith = 5;
    ragdoll.selfCollide = true;
    ragdoll.freezeAfter = 3.5f;
    ragdoll.restDistance = 0.1f;
    ragdoll.limitFrequency = 8.0f;
    const entt::entity bare = registry.create();
    registry.emplace<TransformComponent>(bare);
    registry.emplace<RagdollComponent>(bare);

    const std::string text = SceneSerializer::SerializeSnapshot(registry);
    entt::registry back;
    CHECK(SceneSerializer::DeserializeFromString(back, text).ok);
    int found = 0;
    for (const auto [e, r] : back.view<const RagdollComponent>().each()) {
        ++found;
        if (!r.definitionPath.empty()) {
            CHECK(r.definitionPath == "a.ragdoll" && r.selfCollide);
            CHECK_EQ(r.layer, 4u);
            CHECK_EQ(r.collidesWith, 5u);
            CHECK_EQ(r.freezeAfter, 3.5f);
            CHECK_EQ(r.restDistance, 0.1f);
            CHECK_EQ(r.limitFrequency, 8.0f);
        } else {
            const RagdollComponent defaults;
            CHECK(!r.selfCollide && r.layer == defaults.layer && r.collidesWith == defaults.collidesWith && r.freezeAfter == defaults.freezeAfter &&
                  r.restDistance == defaults.restDistance && r.limitFrequency == defaults.limitFrequency);
        }
    }
    CHECK_EQ(found, 2);

    int named = 0;
    AssetRefs::ForEach(back, [&](const AssetRef& ref) { named += ref.row.kind == AssetKind::Ragdoll && ref.path == "a.ragdoll"; });
    CHECK_EQ(named, 1);
}

void testASwitchKeepsAPersistedRagdollsBodies() {
    Town town;
    found(town);
    const entt::entity kept = person(town, glm::vec3(0.0f, 0.3f, 0.0f));
    const entt::entity gone = person(town, glm::vec3(5.0f, 0.3f, 0.0f));
    town.registry.emplace<PersistOnLoadComponent>(kept);
    CHECK(RagdollSystem::Activate(town.registry, kept));
    CHECK(RagdollSystem::Activate(town.registry, gone));
    const SceneSwitch::Plan plan = SceneSwitch::MakePlan(town.registry);
    std::size_t keptBodies = 0;
    std::size_t goneBodies = 0;
    for (const auto [body, bone] : town.registry.view<const RagdollBoneComponent>().each()) {
        if (plan.kept.count(body) == 0) continue;
        (bone.owner == kept ? keptBodies : goneBodies) += 1;
    }
    CHECK_EQ(keptBodies, 15u);
    CHECK_EQ(goneBodies, 0u);
    CHECK(plan.kept.count(kept) == 1 && plan.kept.count(gone) == 0);
}

// How many of a ragdoll's pairs (body with body, and body with its character) the solver is told to let pass, out of how many there are.
std::pair<std::size_t, std::size_t> ignoredPairs(const Town& town, entt::entity owner) {
    std::vector<entt::entity> bodies;
    for (const auto [body, bone] : town.registry.view<const RagdollBoneComponent>().each()) {
        if (bone.owner == owner) bodies.push_back(body);
    }
    std::size_t ignored = 0;
    std::size_t all = 0;
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        for (std::size_t j = i + 1; j < bodies.size(); ++j) {
            ++all;
            ignored += PhysicsSystem::IsCollisionIgnored(town.registry, bodies[i], bodies[j]) ? 1 : 0;
        }
        ++all;
        ignored += PhysicsSystem::IsCollisionIgnored(town.registry, bodies[i], owner) ? 1 : 0;
    }
    return {ignored, all};
}

// A load empties the collision exceptions (PhysicsSettings.hpp) and a Switch is a load: a kept ragdoll gets its own back, or its limbs would collide with each other
// and with the collider of the character they hang in. A pair a GAME set is not put back, as for any load.
void testASwitchKeepsAKeptRagdollsExclusions() {
    const fs::path folder = scratch("switch");
    const std::string next = (folder / "next.scene").string();
    {
        entt::registry other;
        const entt::entity ground = other.create();
        other.emplace<TransformComponent>(ground, glm::vec3(0.0f, -0.5f, 0.0f));
        other.emplace<BoxColliderComponent>(ground).size = glm::vec3(60.0f, 1.0f, 60.0f);
        CHECK(SceneSerializer::Serialize(other, next).ok);
    }

    const auto build = [](Town& town, bool selfCollide) {
        found(town);
        const entt::entity kept = person(town, glm::vec3(0.0f, 0.3f, 0.0f));
        town.registry.emplace<PersistOnLoadComponent>(kept);
        town.registry.emplace<CapsuleColliderComponent>(kept).height = 1.9f;
        if (selfCollide) town.registry.emplace<RagdollComponent>(kept).selfCollide = true;
        CHECK(RagdollSystem::Activate(town.registry, kept));
        run(town, 5);
        return kept;
    };

    for (const bool selfCollide : {false, true}) {
        Town town;
        const entt::entity kept = build(town, selfCollide);
        const entt::entity box = town.registry.create();
        const entt::entity crate = town.registry.create();
        for (const entt::entity entity : {box, crate}) {
            town.registry.emplace<TransformComponent>(entity, glm::vec3(20.0f, 5.0f, 0.0f));
            town.registry.emplace<PersistOnLoadComponent>(entity);
        }
        PhysicsSystem::IgnoreCollision(town.registry, box, crate);
        const auto before = ignoredPairs(town, kept);
        const std::size_t expected = selfCollide ? 15u : before.second;
        CHECK_EQ(before.first, expected);
        CHECK_EQ(before.second, 120u);

        const SerializationResult result = SceneSerializer::Deserialize(town.registry, next, LoadMode::Switch);
        CHECK_MSG(result.ok, result.message);
        CHECK(town.registry.valid(kept));
        const auto after = ignoredPairs(town, kept);
        CHECK_MSG(after == before, "the ragdoll's exclusions: " + std::to_string(after.first) + " of " + std::to_string(after.second));
        // CONTROL: a game's own pair is dropped by the Switch, as by any load.
        CHECK(!PhysicsSystem::IsCollisionIgnored(town.registry, box, crate));

        // And the ragdoll goes on as if nothing had happened: the same place as in a run with no switch (self-colliding limbs are pushed about, so only the plain one).
        if (selfCollide) continue;
        Town control;
        const entt::entity same = build(control, selfCollide);
        run(town, 60);
        run(control, 60);
        const glm::vec3 a = town.registry.get<TransformComponent>(bodyOf(town, kept, 0)).position;
        const glm::vec3 b = control.registry.get<TransformComponent>(bodyOf(control, same, 0)).position;
        CHECK_MSG(glm::length(a - b) < 0.1f, "not shoved by its own capsule: " + std::to_string(glm::length(a - b)));
    }
}

// Two joints of one name, and joints with none, have keys of their own: every bone of the generated definition is a joint of its own, the file it writes reads back,
// and the rig can be ragdolled.
void testARigOfSharedAndMissingNamesCanBeRagdolled() {
    Skeleton twins = humanoid();
    for (Joint& joint : twins.joints) {
        if (joint.name == "foot.R") joint.name = "foot.L";  // two of one name, both with a body
        if (joint.name == "forearm.L" || joint.name == "shin.R") joint.name.clear();
    }
    const RagdollDefinition definition = Ragdoll::Generate(twins);
    CHECK_EQ(definition.bones.size(), Ragdoll::Generate(humanoid()).bones.size());
    std::set<std::string> names;
    for (const RagdollBone& bone : definition.bones) names.insert(bone.joint);
    CHECK_EQ(names.size(), definition.bones.size());
    CHECK(names.count("") == 0 && names.count("foot.L") == 0);
    RagdollDefinition back;
    std::string error;
    CHECK_MSG(Ragdoll::Parse(Ragdoll::ToJson(definition), back, error), error);

    Town town;
    found(town);
    town.library.Insert("test://twins", twins, {});
    const entt::entity character = town.registry.create();
    town.registry.emplace<TransformComponent>(character, glm::vec3(0.0f, 0.01f, 0.0f));
    town.registry.emplace<MeshComponent>(character).filePath = "test://twins";
    CHECK(RagdollSystem::Activate(town.registry, character));
    std::set<std::uint32_t> joints;
    for (const auto [body, bone] : town.registry.view<const RagdollBoneComponent>().each()) joints.insert(bone.joint);
    CHECK_EQ(bodiesOf(town, character), definition.bones.size());
    CHECK_EQ(joints.size(), definition.bones.size());

    // A file written by hand may still say a shared name, and means the first of them.
    CHECK(Ragdoll::JointKeys(humanoid())[18] == "foot.L");
    CHECK(Ragdoll::JointKeys(twins)[18] == "foot.L#18");
    CHECK(Ragdoll::JointKeys(twins)[8] == "#8");
}

// A character mirrored by its scale (a left-handed copy of a figure) is ragdolled as the figure's mirror image: each body where its mirror is, with its shape
// turned the mirrored way, and each limb's twist range the other way about.
void testAMirroredFigureIsRagdolledAsItsMirrorImage() {
    struct Spawned {
        glm::vec3 at;
        glm::mat3 turn;
        glm::vec3 axisWorld;
        float low{0.0f};
        float high{0.0f};
        bool jointed{false};
    };
    const auto spawn = [](float side, std::map<std::uint32_t, Spawned>& out, std::vector<glm::vec3>& posed) {
        Town town;
        found(town);
        RagdollDefinition definition = Ragdoll::Generate(town.skeleton);
        for (RagdollBone& bone : definition.bones) {
            bone.twistMinDegrees = -10.0f;
            bone.twistMaxDegrees = 40.0f;
            if (bone.joint == "chest") bone.offset.z = 0.05f;  // a box whose own axis leans
        }
        RagdollLibrary::For(town.registry).Insert("test://leaning", definition);
        const entt::entity character = person(town, glm::vec3(0.0f, 0.01f, 0.0f));
        town.registry.get<TransformComponent>(character).scale.x = side;
        town.registry.emplace<RagdollComponent>(character).definitionPath = "test://leaning";
        CHECK(RagdollSystem::Activate(town.registry, character));
        for (const auto [body, bone, transform] : town.registry.view<const RagdollBoneComponent, const TransformComponent>().each()) {
            Spawned& spawned = out[bone.joint];
            spawned.at = transform.position;
            spawned.turn = glm::mat3(transform.getRotationMatrix());
            if (const auto* joint = town.registry.try_get<JointComponent>(body)) {
                const glm::mat3 parent(town.registry.get<TransformComponent>(joint->connectedBody).getRotationMatrix());
                Joints::Constraint now;
                now.axisA = glm::normalize(spawned.turn * joint->axis);
                now.axisB = glm::normalize(parent * joint->connectedAxis);
                now.referenceA = glm::normalize(spawned.turn * Joints::PerpendicularTo(joint->axis));
                now.referenceB = glm::normalize(parent * Joints::PerpendicularTo(joint->connectedAxis));
                spawned.jointed = true;
                spawned.axisWorld = now.axisA;
                spawned.low = degrees(joint->minAngle - Joints::TwistAngle(now));
                spawned.high = degrees(joint->maxAngle - Joints::TwistAngle(now));
            }
        }
        std::vector<glm::mat4> pose;
        CHECK(RagdollSystem::ModelPose(town.registry, character, pose));
        const glm::mat4 world = town.registry.get<TransformComponent>(character).getModelMatrix();
        for (const glm::mat4& joint : pose) posed.emplace_back(glm::vec3((world * joint)[3]));
    };
    std::map<std::uint32_t, Spawned> plain;
    std::map<std::uint32_t, Spawned> mirrored;
    std::vector<glm::vec3> posedPlain;
    std::vector<glm::vec3> posedMirrored;
    spawn(1.0f, plain, posedPlain);
    spawn(-1.0f, mirrored, posedMirrored);

    const glm::vec3 flip(-1.0f, 1.0f, 1.0f);
    CHECK_EQ(mirrored.size(), plain.size());
    CHECK(plain.size() > 8);
    for (const auto& [joint, one] : plain) {
        const Spawned& other = mirrored[joint];
        const std::string where = "joint " + std::to_string(joint);
        CHECK_MSG(glm::length(other.at - one.at * flip) < 1.0e-4f, where + " centre " + std::to_string(other.at.z) + " for " + std::to_string(one.at.z));
        // The shape's axes, each mirrored, whichever way a box's side or a capsule's other axes point.
        CHECK_MSG(glm::dot(other.turn[1], one.turn[1] * flip) > 0.9999f, where + " long axis");
        CHECK_MSG(std::fabs(glm::dot(other.turn[2], one.turn[2] * flip)) > 0.9999f, where + " side axis");
        CHECK_MSG(other.jointed == one.jointed, where);
        if (!one.jointed) continue;
        CHECK_MSG(glm::dot(other.axisWorld, one.axisWorld * flip) > 0.9999f, where + " joint axis");
        CHECK_MSG(std::fabs(one.low + 10.0f) < 0.1f && std::fabs(one.high - 40.0f) < 0.1f, where + " range " + std::to_string(one.low) + " " + std::to_string(one.high));
        CHECK_MSG(std::fabs(other.low + 40.0f) < 0.1f && std::fabs(other.high - 10.0f) < 0.1f, where + " mirrored range " + std::to_string(other.low) + " " + std::to_string(other.high));
    }
    CHECK_EQ(posedMirrored.size(), posedPlain.size());
    for (std::size_t i = 0; i < posedPlain.size() && i < posedMirrored.size(); ++i) {
        CHECK_MSG(glm::length(posedMirrored[i] - posedPlain[i] * flip) < 1.0e-4f, "posed joint " + std::to_string(i));
    }
}

// ---- the editor ------------------------------------------------------------------------------------------------------------------

void testAGeneratedDefinitionCanBeWrittenOnce() {
    const fs::path folder = scratch("write");
    const std::string path = (folder / "humanoid.ragdoll").string();
    std::string error;
    CHECK_MSG(Ragdoll::SaveGenerated(humanoid(), path, error), error);
    const auto read = [&path] {
        std::ifstream in(path, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    };
    const std::string written = read();
    RagdollDefinition back;
    CHECK_MSG(Ragdoll::Parse(written, back, error), error);
    CHECK(Ragdoll::ToJson(back) == Ragdoll::ToJson(Ragdoll::Generate(humanoid())));
    // It does not overwrite what a person may have tuned.
    error.clear();
    CHECK(!Ragdoll::SaveGenerated(humanoid(), path, error));
    CHECK_MSG(error.find("exists") != std::string::npos, error);
    CHECK(read() == written);
    // A rig with nothing to make a body of writes no file.
    Skeleton stub;
    stub.joints.resize(1);
    const std::string none = (folder / "stub.ragdoll").string();
    CHECK(!Ragdoll::SaveGenerated(stub, none, error));
    CHECK(!fs::exists(none));
}

struct HeadlessUi {
    HeadlessUi() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 4000.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
    }
    ~HeadlessUi() { ImGui::DestroyContext(); }
    HeadlessUi(const HeadlessUi&) = delete;
    HeadlessUi& operator=(const HeadlessUi&) = delete;
};

// The vertices of the third frame of the inspector over `selected`.
std::size_t pictureOf(InspectorPanel& panel, entt::registry& registry, entt::entity selected) {
    std::size_t vertices = 0;
    for (int frame = 0; frame < 3; ++frame) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(700.0f, 3900.0f));
        panel.OnImGuiRender(registry, selected);
        ImGui::Render();
        const ImDrawData* data = ImGui::GetDrawData();
        vertices = 0;
        for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) vertices += static_cast<std::size_t>(data->CmdLists[list]->VtxBuffer.Size);
    }
    return vertices;
}

// ---- a corpse and what shoots at it (HP1, HP7 with HP8) ---------------------------------------------------------------------------------------------

// Hit zones for the humanoid's bones and a head that is worth four.
void zoneTheHumanoid(Town& town, entt::entity character) {
    auto& animator = town.registry.get<AnimatorComponent>(character);
    animator.simulated = true;
    auto& set = town.registry.emplace<HitboxSetComponent>(character);
    set.hitboxes = HitboxSystem::GenerateFromSkeleton(town.skeleton);
    Hitbox head;
    head.joint = "head";
    head.shape = HitboxShape::Sphere;
    head.offset = glm::vec3(0.0f, 0.06f, 0.0f);
    head.radius = 0.13f;
    head.group = 1;
    head.damage = 4.0f;
    set.hitboxes.push_back(head);
    SimAnimationSystem::Tick(town.registry, kStep);
}

// One shot fired and moved by one tick; what it met.
std::vector<ProjectileHit> shoot(Town& town, const glm::vec3& from, const glm::vec3& velocity, std::uint32_t pierce, entt::entity owner = entt::null,
                                 float pushMass = 0.0f) {
    const entt::entity bullet = town.registry.create();
    town.registry.emplace<TransformComponent>(bullet, from);
    auto& projectile = town.registry.emplace<ProjectileComponent>(bullet);
    projectile.velocity = velocity;
    projectile.gravityScale = 0.0f;
    projectile.radius = 0.01f;
    projectile.hitHitboxes = true;
    projectile.pierceCount = pierce;
    projectile.pushMass = pushMass;
    if (owner != entt::null) projectile.owner.id = EntityIds::Assign(town.registry, owner);
    ProjectileSystem::Update(town.registry, kStep);
    const std::vector<ProjectileHit> hits = ProjectileSystem::Hits(town.registry);
    town.registry.destroy(bullet);
    return hits;
}

void testAZonedCorpseIsHitThroughItsZones() {
    for (const bool limp : {false, true}) {
        Town town;
        found(town);
        const entt::entity character = person(town, glm::vec3(0.0f));
        zoneTheHumanoid(town, character);
        if (limp) CHECK(RagdollSystem::Activate(town.registry, character));
        const std::string how = limp ? "limp" : "CONTROL, standing";
        const std::vector<ProjectileHit> hits = shoot(town, glm::vec3(0.0f, 1.82f, 3.0f), glm::vec3(0.0f, 0.0f, -300.0f), 0);
        CHECK_MSG(hits.size() == 1, how + ": one hit on the head, " + std::to_string(hits.size()));
        if (hits.empty()) continue;
        CHECK_MSG(hits[0].other == character, how + ": the character, not one of its bones");
        CHECK_MSG(hits[0].hitbox != kNoHitbox && hits[0].group == 1 && hits[0].damage == 4.0f, how + ": the head zone's group and damage");

        // Over the whole figure: whatever a shot meets on it is a zone of the character, never one of the bones its zones stand in for.
        int zones = 0;
        int bones = 0;
        for (float x = -0.3f; x <= 0.301f; x += 0.05f) {
            for (float y = 0.2f; y <= 1.9f; y += 0.05f) {
                for (const ProjectileHit& hit : shoot(town, glm::vec3(x, y, 3.0f), glm::vec3(0.0f, 0.0f, -300.0f), 0)) {
                    if (hit.other == character) ++zones;
                    else if (town.registry.all_of<RagdollBoneComponent>(hit.other)) ++bones;
                }
            }
        }
        CHECK_MSG(zones > 20, how + ": CONTROL: the zones are hit: " + std::to_string(zones));
        CHECK_MSG(bones == 0, how + ": and no bone: " + std::to_string(bones));
    }
}

// A round with a weight pushes what it hits: a zone of a ragdoll pushes the bone there.
void testAShotPushesAZonedCorpse() {
    Town town;
    found(town);
    const entt::entity character = person(town, glm::vec3(0.0f));
    zoneTheHumanoid(town, character);
    CHECK(RagdollSystem::Activate(town.registry, character));
    const entt::entity head = bodyOf(town, character, 4);  // the head's joint
    const entt::entity chest = bodyOf(town, character, 2);
    CHECK(head != entt::null && chest != entt::null);
    if (head == entt::null || chest == entt::null) return;
    const std::vector<ProjectileHit> hits = shoot(town, glm::vec3(0.0f, 1.82f, 3.0f), glm::vec3(0.0f, 0.0f, -300.0f), 0, entt::null, 0.05f);
    CHECK_EQ(hits.size(), 1u);
    CHECK_MSG(town.registry.get<RigidBodyComponent>(head).velocity.z < -0.5f,
              "the head is knocked back: " + std::to_string(town.registry.get<RigidBodyComponent>(head).velocity.z));
    CHECK_MSG(town.registry.get<RigidBodyComponent>(chest).velocity.z == 0.0f, "and the chest, which was not there, is not");
}

void testACorpseIsOneTargetAndItsOwnersNeverOne() {
    const auto along = [](bool own, std::uint32_t pierce) {
        Town town;
        found(town);
        const entt::entity character = person(town, glm::vec3(0.0f));
        CHECK(RagdollSystem::Activate(town.registry, character));
        const entt::entity wall = town.registry.create();
        town.registry.emplace<TransformComponent>(wall, glm::vec3(-3.0f, 1.0f, 0.0f));
        town.registry.emplace<BoxColliderComponent>(wall).size = glm::vec3(0.2f, 3.0f, 3.0f);
        town.registry.emplace<TagComponent>(wall).tag = "wall";
        // Along the arms, which stick out along x: through five bones.
        const std::vector<ProjectileHit> hits = shoot(town, glm::vec3(3.0f, 1.55f, 0.0f), glm::vec3(-400.0f, 0.0f, 0.0f), pierce, own ? character : entt::null);
        std::vector<std::string> met;
        for (const ProjectileHit& hit : hits) met.push_back(town.registry.all_of<RagdollBoneComponent>(hit.other) ? "bone" : "wall");
        return met;
    };
    const std::vector<std::string> pierced = along(false, 1);
    CHECK_MSG((pierced == std::vector<std::string>{"bone", "wall"}), "one pierce for the corpse, then the wall: " + std::to_string(pierced.size()) +
                                                                        (pierced.size() > 1 ? " " + pierced[0] + " " + pierced[1] : ""));
    const std::vector<std::string> own = along(true, 0);
    CHECK_MSG((own == std::vector<std::string>{"wall"}), "the shooter's own corpse is not in the way: " + (own.empty() ? std::string("nothing") : own[0]));
    const std::vector<std::string> stopped = along(false, 0);
    CHECK_MSG((stopped == std::vector<std::string>{"bone"}), "CONTROL: another's stops the shot");
}

// What a shot, a footstep and a bullet hole meet on a corpse: its bones are of the character's surface (HP14), and no decal lies on one (HP4), it cannot be seen.
void testABoneIsOfItsCharactersSurfaceAndTakesNoDecal() {
    Town town;
    found(town);
    const entt::entity fleshy = person(town, glm::vec3(0.0f));
    town.registry.emplace<PhysicsMaterialComponent>(fleshy).surface = 7;
    const entt::entity plain = person(town, glm::vec3(3.0f, 0.0f, 0.0f));
    CHECK(RagdollSystem::Activate(town.registry, fleshy));
    CHECK(RagdollSystem::Activate(town.registry, plain));
    const entt::entity bone = bodyOf(town, fleshy, 2);
    const entt::entity bare = bodyOf(town, plain, 2);
    CHECK(bone != entt::null && bare != entt::null);
    if (bone == entt::null || bare == entt::null) return;
    CHECK_EQ(PhysicsSystem::SurfaceOf(town.registry, bone), 7u);
    CHECK_EQ(PhysicsSystem::SurfaceOf(town.registry, bare), kDefaultSurface);
    CHECK_MSG(!town.registry.all_of<PhysicsMaterialComponent>(bare), "a character of no surface adds nothing to its bones");
    const PhysicsSystem::RayHit ray = PhysicsSystem::Raycast(town.registry, glm::vec3(0.0f, 1.3f, 3.0f), glm::vec3(0.0f, 0.0f, -1.0f), 10.0f, QueryFilter{});
    CHECK(ray.hit && town.registry.all_of<RagdollBoneComponent>(ray.entity));
    CHECK_EQ(ray.surface, 7u);

    DecalSpawn hole;
    hole.point = ray.point;
    hole.normal = ray.normal;
    hole.on = ray.entity;
    CHECK_MSG(!DecalPool::For(town.registry).Spawn(town.registry, hole), "no decal on a bone nobody sees");
    hole.on = entt::null;
    CHECK_MSG(DecalPool::For(town.registry).Spawn(town.registry, hole), "CONTROL: on nothing, one is made");
}

// A follow rig with collision (HU18) on a character that falls limp: the bones are the character's own body, not a wall that pushes the camera in. A target that only
// hangs from the character (a head) is the same, and anything else still is a wall.
void testAFollowCameraIsNotPushedInByTheCorpse() {
    const auto leastBoom = [](bool ragdoll, bool throughAChild, bool wall) {
        Town town;
        found(town);
        const entt::entity character = person(town, glm::vec3(0.0f));
        entt::entity target = character;
        if (throughAChild) {
            target = town.registry.create();
            town.registry.emplace<TransformComponent>(target, glm::vec3(0.0f, 1.6f, 0.0f));
            town.registry.emplace<HierarchyComponent>(target).parent = character;
        }
        if (wall) {
            const entt::entity block = town.registry.create();
            town.registry.emplace<TransformComponent>(block, glm::vec3(0.0f, 2.0f, 2.0f));
            town.registry.emplace<BoxColliderComponent>(block).size = glm::vec3(6.0f, 4.0f, 0.2f);
        }
        const entt::entity camera = town.registry.create();
        town.registry.emplace<TransformComponent>(camera, glm::vec3(0.0f, 3.0f, 6.0f));
        town.registry.emplace<CameraComponent>(camera).isPrimary = true;
        auto& rig = town.registry.emplace<CameraRig3DComponent>(camera);
        rig.mode = CameraRigMode::Follow;
        rig.target.id = EntityIds::Assign(town.registry, target);
        rig.offset = glm::vec3(0.0f, 1.0f, 4.0f);
        rig.lookOffset = glm::vec3(0.0f, throughAChild ? -0.3f : 1.3f, 0.0f);
        rig.damping = 0.0f;
        rig.collision = true;
        rig.collisionRadius = 0.25f;
        TransformSystem::UpdateWorldTransforms(town.registry);
        CameraRig3DSystem::Update(town.registry, kStep);
        if (ragdoll) {
            RagdollActivation knock;
            knock.impulse = glm::vec3(0.0f, 0.0f, 100.0f);  // toward the camera
            knock.impulsePoint = glm::vec3(0.0f, 1.4f, 0.0f);
            CHECK(RagdollSystem::Activate(town.registry, character, knock));
        }
        float least = 1.0f;
        for (int i = 0; i < 180; ++i) {
            run(town, 1);
            TransformSystem::UpdateWorldTransforms(town.registry);
            CameraRig3DSystem::Update(town.registry, kStep);
            least = std::min(least, town.registry.get<CameraRig3DComponent>(camera).state.boom);
        }
        return least;
    };
    for (const bool throughAChild : {false, true}) {
        const std::string who = throughAChild ? "through a child of it" : "on it";
        const float standing = leastBoom(false, throughAChild, false);
        CHECK_MSG(standing > 0.99f, "CONTROL: a standing character " + who + " does not push the camera in: " + std::to_string(standing));
        const float limp = leastBoom(true, throughAChild, false);
        CHECK_MSG(limp > 0.99f, "nor does its corpse, " + who + ": " + std::to_string(limp));
    }
    const float blocked = leastBoom(true, false, true);
    CHECK_MSG(blocked < 0.6f, "CONTROL: a wall behind the corpse still does: " + std::to_string(blocked));
}

void testTheInspectorShowsARagdollAndAFrameChangesNothing() {
    HeadlessUi context;
    Town town;
    found(town);
    const entt::entity character = person(town, glm::vec3(0.0f, 0.3f, 0.0f));
    town.registry.emplace<SkinnedMeshComponent>(character).skeletonID = town.rig;
    InspectorPanel panel;
    panel.SetAnimationLibrary(&town.library);

    const std::size_t none = pictureOf(panel, town.registry, character);
    town.registry.emplace<RagdollComponent>(character);
    const std::size_t shown = pictureOf(panel, town.registry, character);
    CHECK_MSG(shown > none, "a ragdoll section (" + std::to_string(shown) + " against " + std::to_string(none) + ")");

    const std::uint64_t before = StateHash::Compute(town.registry);
    pictureOf(panel, town.registry, character);
    CHECK_EQ(StateHash::Compute(town.registry), before);
    const RagdollComponent& after = town.registry.get<RagdollComponent>(character);
    CHECK(after.definitionPath.empty() && after.freezeAfter == 2.0f && after.layer == CollisionLayer::kDefault);

    CHECK(RagdollSystem::Activate(town.registry, character));
    const std::size_t ragdolled = pictureOf(panel, town.registry, character);
    CHECK_MSG(ragdolled > shown, "and says it is one (" + std::to_string(ragdolled) + " against " + std::to_string(shown) + ")");
}

// ---- a partial ragdoll, and the blend into one -----------------------------------------------------------------------------------

// The tick's order for a character: the anchors of a partial ragdoll moved, the solver, the ragdolls, then the simulated animator.
void tickAll(Town& town, int steps) {
    for (int i = 0; i < steps; ++i) {
        RagdollSystem::Drive(town.registry, kStep);
        PhysicsSystem::Update(town.registry, kStep);
        RagdollSystem::Tick(town.registry, kStep);
        SimAnimationSystem::Tick(town.registry, kStep);
    }
}

// A person with a simulated animator holding `clip`, ticked once.
entt::entity soldier(Town& town, const glm::vec3& at, const char* clip = "Raise") {
    const entt::entity character = person(town, at);
    auto& animator = town.registry.get<AnimatorComponent>(character);
    animator.clipName = clip;
    animator.simulated = true;
    animator.playing = true;
    SimAnimationSystem::Tick(town.registry, kStep);
    return character;
}

// Every joint as the tick reads it: the ragdoll's when there is one, else the animator's.
std::vector<glm::mat4> jointsOf(Town& town, entt::entity character) {
    std::vector<std::uint32_t> all(town.skeleton.joints.size());
    for (std::uint32_t i = 0; i < all.size(); ++i) all[i] = i;
    std::vector<glm::mat4> out(all.size(), glm::mat4(1.0f));
    CHECK_EQ(SimAnimationSystem::JointModelMatrices(town.registry, character, all.data(), all.size(), out.data()), all.size());
    return out;
}

float matrixApart(const glm::mat4& a, const glm::mat4& b) {
    float apart = 0.0f;
    for (int c = 0; c < 4; ++c) apart = std::max(apart, glm::length(a[c] - b[c]));
    return apart;
}

float angleBetween(const glm::mat4& a, const glm::mat4& b) {
    const glm::mat3 turn = glm::transpose(Ragdoll::RotationOf(a)) * Ragdoll::RotationOf(b);
    return std::acos(std::clamp((turn[0][0] + turn[1][1] + turn[2][2] - 1.0f) * 0.5f, -1.0f, 1.0f));
}

glm::mat4 localOf(const Skeleton& skeleton, const std::vector<glm::mat4>& pose, std::size_t j) {
    const int parent = skeleton.joints[j].parent;
    return parent >= 0 ? glm::inverse(pose[static_cast<std::size_t>(parent)]) * pose[j] : pose[j];
}

const glm::vec3 jointAt(const std::vector<glm::mat4>& pose, std::size_t j) { return glm::vec3(pose[j][3]); }

void testAPartialRagdollSimulatesOnlyWhatHangsBelowItsJoint() {
    Town town;
    found(town);
    const entt::entity character = soldier(town, glm::vec3(0.0f, 0.01f, 0.0f));
    const entt::entity control = soldier(town, glm::vec3(8.0f, 0.01f, 0.0f));  // the same animation and no ragdoll
    town.registry.emplace<SkinnedMeshComponent>(character).skeletonID = town.rig;
    town.registry.emplace<RagdollComponent>(character).freezeAfter = 0.05f;    // and it is never frozen for all that

    RagdollActivation activation;
    activation.from = "arm.L";
    CHECK(RagdollSystem::Activate(town.registry, character, activation));
    CHECK(RagdollSystem::IsRagdoll(town.registry, character));
    CHECK(RagdollSystem::IsPartial(town.registry, character));
    CHECK_MSG(town.registry.get<AnimatorComponent>(character).playing, "the animator plays on");
    CHECK_EQ(bodiesOf(town, character), 3u);  // the arm, the forearm, and the chest they hang from

    const entt::entity chest = bodyOf(town, character, 2);
    const entt::entity upper = bodyOf(town, character, 7);
    const entt::entity lower = bodyOf(town, character, 8);
    CHECK(chest != entt::null && upper != entt::null && lower != entt::null);
    if (chest == entt::null || upper == entt::null || lower == entt::null) return;
    CHECK_MSG(town.registry.get<RigidBodyComponent>(chest).isKinematic, "the chest is moved by the animation");
    CHECK((!town.registry.any_of<CapsuleColliderComponent, BoxColliderComponent, JointComponent>(chest)));
    CHECK(!town.registry.get<RigidBodyComponent>(upper).isKinematic);
    CHECK((town.registry.any_of<CapsuleColliderComponent, BoxColliderComponent>(upper)));
    CHECK(town.registry.all_of<JointComponent>(upper) && town.registry.get<JointComponent>(upper).connectedBody == chest);
    CHECK(town.registry.all_of<JointComponent>(lower) && town.registry.get<JointComponent>(lower).connectedBody == upper);

    // Before a step it is the pose it was in.
    CHECK(matrixApart(jointsOf(town, character)[8], jointsOf(town, control)[8]) < 1.0e-5f);

    tickAll(town, 90);
    const std::vector<glm::mat4> shown = jointsOf(town, character);
    const std::vector<glm::mat4> animated = jointsOf(town, control);
    bool rest = true;
    for (std::size_t j = 0; j < town.skeleton.joints.size(); ++j) {
        if (j >= 7 && j <= 10) continue;  // the left arm and what hangs from it
        rest = rest && matrixApart(shown[j], animated[j]) == 0.0f;
    }
    CHECK_MSG(rest, "every joint outside the arm is the animation's, to the bit");
    CHECK_MSG(jointAt(animated, 8).y > jointAt(animated, 7).y + 0.2f, "CONTROL: the animation holds the arm up");
    CHECK_MSG(jointAt(shown, 8).y < jointAt(animated, 8).y - 0.2f, "the arm fell: " + std::to_string(jointAt(shown, 8).y));
    // Attached where the animation has its root, at the length the rig gives, turned as its body is.
    CHECK(glm::distance(jointAt(shown, 7), jointAt(animated, 7)) < 1.0e-5f);
    CHECK_NEAR(glm::distance(jointAt(shown, 7), jointAt(shown, 8)), 0.3f);
    CHECK_NEAR(glm::distance(jointAt(shown, 8), jointAt(shown, 9)), 0.26f);
    const RagdollStateComponent& state = town.registry.get<RagdollStateComponent>(character);
    CHECK_EQ(state.links.size(), 2u);
    CHECK_EQ(state.anchors.size(), 1u);
    const glm::mat4 toModel = glm::inverse(TransformSystem::CurrentWorldMatrix(town.registry, character));
    for (const RagdollLink& link : state.links) {
        const glm::mat4 bone = toModel * town.registry.get<TransformComponent>(link.body).getModelMatrix() * link.bind;
        CHECK_MSG(angleBetween(shown[link.joint], bone) < 2.0e-3f, town.skeleton.joints[link.joint].name);
    }
    // The hand, which has no body, hangs from the forearm as it does in the animation.
    CHECK(matrixApart(localOf(town.skeleton, shown, 9), localOf(town.skeleton, animated, 9)) < 1.0e-4f);

    AnimationSystem::EvaluatePoses(town.registry, town.library);
    CHECK_MSG(paletteApart(town, character) < 1.0e-4f, "and the picture is that pose");

    // The character walks away and the arm goes with it.
    for (int i = 0; i < 60; ++i) {
        town.registry.get<TransformComponent>(character).position.x += 0.05f;
        tickAll(town, 1);
    }
    const float x = town.registry.get<TransformComponent>(character).position.x;
    CHECK_MSG(std::fabs(town.registry.get<TransformComponent>(chest).position.x - x) < 0.1f, "the anchor follows the character");
    CHECK_MSG(std::fabs(town.registry.get<TransformComponent>(lower).position.x - x) < 0.8f,
              "and the forearm with it: " + std::to_string(town.registry.get<TransformComponent>(lower).position.x - x));
    // The anchor is put where it goes and the bodies arrive a step later, so a walk of 0.05 a tick shows as about that much.
    CHECK_MSG(worstJoint(town) < 0.08f, "the joints hold: " + std::to_string(worstJoint(town)));
    tickAll(town, 30);
    CHECK_MSG(worstJoint(town) < 0.02f, "and close once it stands: " + std::to_string(worstJoint(town)));

    tickAll(town, 200);
    CHECK_MSG(!town.registry.get<RagdollStateComponent>(character).frozen, "a partial ragdoll is not frozen");
    CHECK(!RagdollSystem::Freeze(town.registry, character));

    // The game pauses the animator while the arm hangs; letting go does not undo that.
    town.registry.get<AnimatorComponent>(character).playing = false;
    CHECK(RagdollSystem::Deactivate(town.registry, character));
    CHECK_EQ(allBones(town), 0u);
    CHECK(!town.registry.get<AnimatorComponent>(character).playing);
    CHECK(matrixApart(jointsOf(town, character)[8], jointsOf(town, control)[8]) < 1.0e-5f);
}

void testWhatAPartialRagdollRefuses() {
    Town town;
    found(town);
    const entt::entity character = soldier(town, glm::vec3(0.0f, 0.01f, 0.0f));
    RagdollActivation activation;
    activation.from = "tail";
    CHECK_MSG(!RagdollSystem::Activate(town.registry, character, activation), "no such joint");
    activation.from = "toe.L";
    CHECK_MSG(!RagdollSystem::Activate(town.registry, character, activation), "nothing with a body at or below it");
    CHECK(!RagdollSystem::IsRagdoll(town.registry, character) && allBones(town) == 0u);

    // A frame-clock animator's pose is not read on the tick, so the rest of the figure would have nothing to follow.
    const entt::entity drawn = person(town, glm::vec3(8.0f, 0.01f, 0.0f));
    activation.from = "arm.L";
    CHECK(!RagdollSystem::Activate(town.registry, drawn, activation));

    // No animator, but a rig with clips: the windowed app gives it a frame-clock animator a frame later, so the answer is the same here.
    const entt::entity statue = person(town, glm::vec3(-8.0f, 0.01f, 0.0f));
    town.registry.remove<AnimatorComponent>(statue);
    CHECK(!RagdollSystem::Activate(town.registry, statue, activation));

    // Without an animator and with a rig that has no clips, it is the spawn pose the rest keeps.
    town.library.Insert("test://statue", town.skeleton, {});
    town.registry.get<MeshComponent>(statue).filePath = "test://statue";
    CHECK(RagdollSystem::Activate(town.registry, statue, activation));
    tickAll(town, 30);
    std::vector<glm::mat4> pose;
    CHECK(RagdollSystem::ModelPose(town.registry, statue, pose));
    CHECK(glm::distance(jointAt(pose, 4), glm::vec3(0.0f, 1.76f, 0.0f)) < 1.0e-4f);
    CHECK(jointAt(pose, 8).y < 1.55f - 0.1f);

    // From the root it is a whole ragdoll.
    activation.from = "hips";
    CHECK(RagdollSystem::Activate(town.registry, character, activation));
    CHECK(!RagdollSystem::IsPartial(town.registry, character));
    CHECK_EQ(bodiesOf(town, character), 15u);
    CHECK(!town.registry.get<AnimatorComponent>(character).playing);
}

void testAPartialRagdollGivesWayToAWholeOne() {
    Town town;
    found(town);
    const entt::entity character = soldier(town, glm::vec3(0.0f, 0.01f, 0.0f));
    RagdollActivation arm;
    arm.from = "arm.L";
    CHECK(RagdollSystem::Activate(town.registry, character, arm));
    tickAll(town, 60);
    std::vector<glm::mat4> before;
    CHECK(RagdollSystem::ModelPose(town.registry, character, before));
    CHECK_MSG(!RagdollSystem::Activate(town.registry, character, arm), "another partial one is refused while it is one");

    CHECK(RagdollSystem::Activate(town.registry, character));
    CHECK(!RagdollSystem::IsPartial(town.registry, character));
    CHECK_EQ(bodiesOf(town, character), 15u);
    CHECK_EQ(allBones(town), 15u);
    CHECK(!town.registry.get<AnimatorComponent>(character).playing);
    std::vector<glm::mat4> after;
    CHECK(RagdollSystem::ModelPose(town.registry, character, after));
    CHECK_MSG(glm::distance(jointAt(after, 8), jointAt(before, 8)) < 1.0e-3f, "it spawns in the pose shown, the arm down");
    CHECK(RagdollSystem::Deactivate(town.registry, character));
    CHECK(town.registry.get<AnimatorComponent>(character).playing);
}

void testTheCapLetsAPartialRagdollGo() {
    Town town;
    found(town);
    town.registry.ctx().emplace<RagdollSettings>().maxBodies = 16;
    const entt::entity first = soldier(town, glm::vec3(0.0f, 0.01f, 0.0f));
    const entt::entity second = soldier(town, glm::vec3(8.0f, 0.01f, 0.0f));
    RagdollActivation arm;
    arm.from = "arm.L";
    CHECK(RagdollSystem::Activate(town.registry, first, arm));
    CHECK(RagdollSystem::Activate(town.registry, second));
    CHECK_MSG(!RagdollSystem::IsRagdoll(town.registry, first), "it is let go, not frozen");
    CHECK(town.registry.get<AnimatorComponent>(first).playing);
    CHECK_EQ(allBones(town), 15u);

    // The character switched off takes its partial ragdoll with it.
    const entt::entity third = soldier(town, glm::vec3(16.0f, 0.01f, 0.0f));
    CHECK(RagdollSystem::Deactivate(town.registry, second));
    CHECK(RagdollSystem::Activate(town.registry, third, arm));
    Activation::SetActive(town.registry, third, false);
    tickAll(town, 1);
    CHECK(!RagdollSystem::IsRagdoll(town.registry, third));
    CHECK_EQ(allBones(town), 0u);
}

void testAZonedPartialRagdollIsPushedWhereItWasHit() {
    Town town;
    found(town);
    const entt::entity character = soldier(town, glm::vec3(0.0f));
    zoneTheHumanoid(town, character);
    RagdollActivation arm;
    arm.from = "arm.L";
    CHECK(RagdollSystem::Activate(town.registry, character, arm));
    const entt::entity upper = bodyOf(town, character, 7);
    const entt::entity lower = bodyOf(town, character, 8);
    CHECK(upper != entt::null && lower != entt::null);
    if (upper == entt::null || lower == entt::null) return;

    // At the right thigh: a zone of the character's and no body of the ragdoll's. The arm does not move for it.
    std::vector<ProjectileHit> hits = shoot(town, glm::vec3(-0.1f, 0.72f, 3.0f), glm::vec3(0.0f, 0.0f, -300.0f), 0, entt::null, 0.05f);
    CHECK_EQ(hits.size(), 1u);
    CHECK(town.registry.get<RigidBodyComponent>(upper).velocity.z == 0.0f && town.registry.get<RigidBodyComponent>(lower).velocity.z == 0.0f);

    // At the raised forearm: its body is pushed.
    hits = shoot(town, glm::vec3(0.415f, 1.92f, 3.0f), glm::vec3(0.0f, 0.0f, -300.0f), 0, entt::null, 0.05f);
    CHECK_EQ(hits.size(), 1u);
    if (!hits.empty()) CHECK_MSG(hits[0].other == character, "the character, not one of its bones");
    CHECK_MSG(town.registry.get<RigidBodyComponent>(lower).velocity.z < -0.5f,
              "the forearm is knocked back: " + std::to_string(town.registry.get<RigidBodyComponent>(lower).velocity.z));
}

void testABlendGoesFromTheAnimationIntoTheBodies() {
    Town town;
    found(town);
    Town twin;  // the same, switched at once
    found(twin);
    const entt::entity character = soldier(town, glm::vec3(0.0f, 0.01f, 0.0f));
    const entt::entity other = soldier(twin, glm::vec3(0.0f, 0.01f, 0.0f));
    town.registry.emplace<SkinnedMeshComponent>(character).skeletonID = town.rig;
    const std::vector<glm::mat4> animated = jointsOf(town, character);

    RagdollActivation activation;
    activation.impulse = glm::vec3(0.0f, 0.0f, 80.0f);
    CHECK(RagdollSystem::Activate(twin.registry, other, activation));
    activation.blendSeconds = 30.0f * kStep;
    CHECK(RagdollSystem::Activate(town.registry, character, activation));
    CHECK_EQ(bodiesOf(town, character), 15u);
    CHECK_MSG(town.registry.get<AnimatorComponent>(character).playing, "the animator plays on for the blend");
    CHECK_MSG(matrixApart(jointsOf(town, character)[8], animated[8]) < 1.0e-5f, "at first it is the animation");

    tickAll(town, 15);
    tickAll(twin, 15);
    bool sameBodies = true;
    for (std::uint32_t j = 0; j < town.skeleton.joints.size(); ++j) {
        const entt::entity a = bodyOf(town, character, j);
        const entt::entity b = bodyOf(twin, other, j);
        if (a == entt::null) continue;
        sameBodies = sameBodies && b != entt::null &&
                     town.registry.get<TransformComponent>(a).position == twin.registry.get<TransformComponent>(b).position;
    }
    CHECK_MSG(sameBodies, "the blend is a matter of the pose: the bodies go as they would");
    std::vector<glm::mat4> shown = jointsOf(town, character);
    const std::vector<glm::mat4> limp = jointsOf(twin, other);
    CHECK_MSG(glm::distance(jointAt(limp, 0), jointAt(animated, 0)) > 0.02f, "CONTROL: the bodies have moved off the animation");
    CHECK_MSG(glm::distance(jointAt(shown, 0), (jointAt(animated, 0) + jointAt(limp, 0)) * 0.5f) < 1.0e-4f, "half way: the root");
    const float whole = angleBetween(localOf(town.skeleton, animated, 7), localOf(town.skeleton, limp, 7));
    CHECK_MSG(whole > 0.1f, "CONTROL: the arm has turned " + std::to_string(whole));
    CHECK_MSG(std::fabs(angleBetween(localOf(town.skeleton, animated, 7), localOf(town.skeleton, shown, 7)) - 0.5f * whole) < 2.0e-2f &&
                  std::fabs(angleBetween(localOf(town.skeleton, shown, 7), localOf(town.skeleton, limp, 7)) - 0.5f * whole) < 2.0e-2f,
              "half way: the arm, turned in its own joint's frame");
    AnimationSystem::EvaluatePoses(town.registry, town.library);
    CHECK_MSG(paletteApart(town, character) < 1.0e-4f, "the picture is the blend");

    tickAll(town, 15);
    tickAll(twin, 15);
    CHECK_MSG(!town.registry.get<AnimatorComponent>(character).playing, "and then the animator is stopped, as for any ragdoll");
    CHECK_EQ(town.registry.get<RagdollStateComponent>(character).blendSeconds, 0.0f);
    shown = jointsOf(town, character);
    CHECK_MSG(matrixApart(shown[8], jointsOf(twin, other)[8]) < 1.0e-4f, "the bodies' pose");
    CHECK(RagdollSystem::Deactivate(town.registry, character));
    CHECK(town.registry.get<AnimatorComponent>(character).playing);

    // A blend cut short: what is shown is what is kept, and the animator stops.
    const entt::entity cut = soldier(town, glm::vec3(8.0f, 0.01f, 0.0f));
    CHECK(RagdollSystem::Activate(town.registry, cut, activation));
    tickAll(town, 10);
    const std::vector<glm::mat4> at = jointsOf(town, cut);
    CHECK(RagdollSystem::Freeze(town.registry, cut));
    CHECK(!town.registry.get<AnimatorComponent>(cut).playing);
    CHECK(matrixApart(jointsOf(town, cut)[8], at[8]) < 1.0e-5f);

    // Without a simulated animator there is no pose to leave: the switch is at once.
    const entt::entity drawn = person(town, glm::vec3(-8.0f, 0.01f, 0.0f));
    town.registry.get<AnimatorComponent>(drawn).playing = true;
    CHECK(RagdollSystem::Activate(town.registry, drawn, activation));
    CHECK_EQ(town.registry.get<RagdollStateComponent>(drawn).blendSeconds, 0.0f);
    CHECK(!town.registry.get<AnimatorComponent>(drawn).playing);
}

void testAWalkingCorpseIsNotWalkedOnByItsRootMotion() {
    Town town;
    found(town);
    const entt::entity character = soldier(town, glm::vec3(0.0f, 0.01f, 0.0f), "Walk");
    const entt::entity walking = soldier(town, glm::vec3(8.0f, 0.01f, 0.0f), "Walk");  // the control
    town.registry.emplace<RootMotionComponent>(character);
    town.registry.emplace<RootMotionComponent>(walking);
    const auto walk = [&](int steps) {
        for (int i = 0; i < steps; ++i) {
            tickAll(town, 1);
            RootMotionSystem::Tick(town.registry, kStep);
        }
    };
    walk(10);
    const float at = town.registry.get<TransformComponent>(character).position.z;
    CHECK_MSG(at > 0.2f, "CONTROL: root motion walks it: " + std::to_string(at));
    RagdollActivation activation;
    activation.blendSeconds = 30.0f * kStep;
    CHECK(RagdollSystem::Activate(town.registry, character, activation));
    walk(20);
    CHECK_EQ(town.registry.get<TransformComponent>(character).position.z, at);
    CHECK(town.registry.get<TransformComponent>(walking).position.z > at + 0.5f);

    // A partial one walks on.
    CHECK(RagdollSystem::Deactivate(town.registry, character));
    activation = {};
    activation.from = "arm.L";
    CHECK(RagdollSystem::Activate(town.registry, character, activation));
    walk(20);
    CHECK(town.registry.get<TransformComponent>(character).position.z > at + 0.5f);
}

// The body a character hangs in: a kinematic capsule and controller on a parent of the mesh entity (HP6's usual layout), or with `capsule` off the same parent
// with nothing on it.
struct Walker {
    entt::entity body{entt::null};
    entt::entity model{entt::null};
};

Walker walker(Town& town, const glm::vec3& at, bool capsule = true) {
    Walker out;
    out.body = town.registry.create();
    town.registry.emplace<TransformComponent>(out.body, at + glm::vec3(0.0f, 0.9f, 0.0f));
    town.registry.emplace<TagComponent>(out.body).tag = "body";
    if (capsule) {
        town.registry.emplace<RigidBodyComponent>(out.body).isKinematic = true;
        auto& shape = town.registry.emplace<CapsuleColliderComponent>(out.body);
        shape.radius = 0.35f;
        shape.height = 1.8f;
        town.registry.emplace<CharacterControllerComponent>(out.body);
    }
    out.model = soldier(town, at, "Droop");
    CHECK(TransformSystem::SetParent(town.registry, out.model, out.body));
    return out;
}

// The simulated bodies of a partial ragdoll of `owner` (the anchors have no collider) the solver is told to let pass `other`, of how many.
std::pair<std::size_t, std::size_t> limbsPassing(const Town& town, entt::entity owner, entt::entity other) {
    std::size_t passing = 0;
    std::size_t limbs = 0;
    for (const auto [body, bone] : town.registry.view<const RagdollBoneComponent>().each()) {
        if (bone.owner != owner || town.registry.get<RigidBodyComponent>(body).isKinematic) continue;
        ++limbs;
        passing += PhysicsSystem::IsCollisionIgnored(town.registry, body, other) ? 1 : 0;
    }
    return {passing, limbs};
}

void testAPartialRagdollPassesThroughTheBodyItsCharacterHangsIn() {
    Town town;
    found(town);
    Town bare;  // the same figure, its parent with nothing on it
    found(bare);
    const Walker walking = walker(town, glm::vec3(0.0f, 0.02f, 0.0f));
    const Walker plain = walker(bare, glm::vec3(0.0f, 0.02f, 0.0f), false);
    RagdollActivation upper;
    upper.from = "chest";
    CHECK(RagdollSystem::Activate(town.registry, walking.model, upper));
    CHECK(RagdollSystem::Activate(bare.registry, plain.model, upper));
    const auto passing = limbsPassing(town, walking.model, walking.body);
    CHECK_MSG(passing.second > 3 && passing.first == passing.second,
              "every limb passes the capsule: " + std::to_string(passing.first) + " of " + std::to_string(passing.second));

    tickAll(town, 180);
    tickAll(bare, 180);
    const float held = jointAt(jointsOf(town, walking.model), 4).y;
    const float hung = jointAt(jointsOf(bare, plain.model), 4).y;
    CHECK_MSG(std::fabs(held - hung) < 0.02f, "the head hangs as with no capsule about it: " + std::to_string(held) + " against " + std::to_string(hung));

    const float from = town.registry.get<TransformComponent>(walking.body).position.x;
    for (int i = 0; i < 60; ++i) {
        CharacterController::Move(town.registry, walking.body, glm::vec3(-1.0f, -0.1f, 0.0f), kStep);
        tickAll(town, 1);
    }
    const float walked = town.registry.get<TransformComponent>(walking.body).position.x - from;
    CHECK_MSG(walked < -0.95f, "and its controller walks past its own limbs: " + std::to_string(walked));

    // Root motion's body, named and not a parent, is the character's too. What the body itself is carried on is not.
    Town ship;
    found(ship);
    const entt::entity deck = ship.registry.create();
    ship.registry.emplace<TransformComponent>(deck, glm::vec3(20.0f, -0.5f, 0.0f));
    ship.registry.emplace<BoxColliderComponent>(deck).size = glm::vec3(4.0f, 1.0f, 4.0f);
    const Walker aboard = walker(ship, glm::vec3(20.0f, 0.02f, 0.0f));
    CHECK(TransformSystem::SetParent(ship.registry, aboard.body, deck));
    const entt::entity named = ship.registry.create();
    ship.registry.emplace<TransformComponent>(named, glm::vec3(30.0f, 1.0f, 0.0f));
    ship.registry.emplace<SphereColliderComponent>(named);
    ship.registry.emplace<RootMotionComponent>(aboard.model).body = EntityRef{EntityIds::Assign(ship.registry, named)};
    CHECK(RagdollSystem::Activate(ship.registry, aboard.model, upper));
    const auto body = limbsPassing(ship, aboard.model, aboard.body);
    const auto other = limbsPassing(ship, aboard.model, named);
    const auto under = limbsPassing(ship, aboard.model, deck);
    CHECK_EQ(body.first, body.second);
    CHECK_MSG(other.first == other.second, "the body root motion moves: " + std::to_string(other.first));
    CHECK_MSG(under.first == 0, "CONTROL: the deck its body stands on is still the world: " + std::to_string(under.first));

    // A whole ragdoll is as it was: it passes its own entity's collider alone.
    const Walker dead = walker(ship, glm::vec3(40.0f, 0.02f, 0.0f));
    CHECK(RagdollSystem::Activate(ship.registry, dead.model));
    CHECK_EQ(limbsPassing(ship, dead.model, dead.body).first, 0u);

    // A Switch empties the exceptions; a kept partial ragdoll has these back too.
    const fs::path folder = scratch("parent_switch");
    const std::string next = (folder / "next.scene").string();
    {
        entt::registry empty;
        const entt::entity ground = empty.create();
        empty.emplace<TransformComponent>(ground, glm::vec3(0.0f, -0.5f, 0.0f));
        empty.emplace<BoxColliderComponent>(ground).size = glm::vec3(60.0f, 1.0f, 60.0f);
        CHECK(SceneSerializer::Serialize(empty, next).ok);
    }
    town.registry.emplace<PersistOnLoadComponent>(walking.body);
    const auto before = limbsPassing(town, walking.model, walking.body);
    const SerializationResult result = SceneSerializer::Deserialize(town.registry, next, LoadMode::Switch);
    CHECK_MSG(result.ok, result.message);
    CHECK(town.registry.valid(walking.body) && town.registry.valid(walking.model));
    CHECK_MSG(limbsPassing(town, walking.model, walking.body) == before, "kept: " + std::to_string(limbsPassing(town, walking.model, walking.body).first));
}

// A character's own queries (QueryFilter::ignore naming it, or the body it hangs in) do not meet the limbs of its partial ragdoll. Another's do, and a whole
// ragdoll is met as before.
void testACharactersQueriesPassThroughItsPartialRagdoll() {
    for (const bool onParent : {false, true}) {
        const std::string where = onParent ? "capsule on a parent: " : "capsule on the mesh: ";
        Town town;
        found(town);
        entt::entity self{entt::null};
        entt::entity model{entt::null};
        if (onParent) {
            const Walker w = walker(town, glm::vec3(0.0f, 0.02f, 0.0f));
            self = w.body;
            model = w.model;
        } else {
            model = soldier(town, glm::vec3(0.0f, 0.02f, 0.0f), "Droop");
            town.registry.emplace<RigidBodyComponent>(model).isKinematic = true;
            auto& capsule = town.registry.emplace<CapsuleColliderComponent>(model);
            capsule.radius = 0.35f;
            capsule.height = 1.8f;
            capsule.center = glm::vec3(0.0f, 0.9f, 0.0f);
            self = model;
        }
        // The character's capsule on a layer the queries below do not ask for, so that a ray can reach its limbs inside it.
        town.registry.get<CapsuleColliderComponent>(self).layer = 2u;
        const entt::entity enemy = town.registry.create();
        town.registry.emplace<TransformComponent>(enemy, glm::vec3(5.0f, 1.3f, 0.0f));
        town.registry.emplace<BoxColliderComponent>(enemy).size = glm::vec3(1.0f);

        RagdollActivation arm;
        arm.from = "arm.L";
        CHECK(RagdollSystem::Activate(town.registry, model, arm));
        tickAll(town, 30);
        const entt::entity forearm = bodyOf(town, model, 8);
        CHECK(forearm != entt::null);
        if (forearm == entt::null) continue;
        const glm::vec3 at = town.registry.get<TransformComponent>(forearm).position;
        const glm::vec3 from = at + glm::vec3(0.0f, 0.0f, 3.0f);
        const glm::vec3 towards(0.0f, 0.0f, -1.0f);

        const auto limb = [&](entt::entity e) {
            const auto* bone = town.registry.valid(e) ? town.registry.try_get<RagdollBoneComponent>(e) : nullptr;
            return bone != nullptr && bone->owner == model;
        };
        const auto anyLimb = [&](const std::vector<entt::entity>& found) { return std::any_of(found.begin(), found.end(), limb); };

        QueryFilter theirs;
        theirs.layerMask = CollisionLayer::kDefault;
        QueryFilter own = theirs;
        own.ignore = self;

        CHECK_MSG(limb(PhysicsSystem::Raycast(town.registry, from, towards, 6.0f, theirs).entity), where + "CONTROL: a ray meets the arm");
        CHECK_MSG(!limb(PhysicsSystem::Raycast(town.registry, from, towards, 6.0f, own).entity), where + "its own ray does not");
        CHECK_MSG(PhysicsSystem::Raycast(town.registry, glm::vec3(0.0f, 1.3f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 10.0f, own).entity == enemy,
                  where + "its shot reaches the enemy");

        std::vector<PhysicsSystem::RayHit> all;
        PhysicsSystem::RaycastAll(town.registry, from, towards, 6.0f, own, all);
        CHECK_MSG(std::none_of(all.begin(), all.end(), [&](const PhysicsSystem::RayHit& hit) { return limb(hit.entity); }), where + "every hit of a ray");

        std::vector<entt::entity> found;
        PhysicsSystem::OverlapSphere(town.registry, at, 0.1f, found, theirs);
        CHECK_MSG(anyLimb(found), where + "CONTROL: a sphere finds the arm");
        found.clear();
        PhysicsSystem::OverlapSphere(town.registry, at, 0.1f, found, own);
        CHECK_MSG(!anyLimb(found), where + "its own sphere does not");
        found.clear();
        PhysicsSystem::OverlapPoint(town.registry, at, found, own);
        CHECK_MSG(!anyLimb(found), where + "nor a point");
        CHECK_MSG(limb(PhysicsSystem::ShapeCast(town.registry, PhysicsShape::MakeSphere(from, 0.05f), towards * 6.0f, theirs).entity),
                  where + "CONTROL: a cast meets the arm");
        CHECK_MSG(!limb(PhysicsSystem::ShapeCast(town.registry, PhysicsShape::MakeSphere(from, 0.05f), towards * 6.0f, own).entity),
                  where + "its own cast does not");
        QueryFilter old = own;
        old.approximateShapes = true;
        CHECK_MSG(!limb(PhysicsSystem::Raycast(town.registry, from, towards, 6.0f, old).entity), where + "with the old shapes too");

        PhysicsQueryIndex index;
        index.Build(town.registry);
        CHECK_MSG(limb(index.Raycast(from, towards, 6.0f, theirs).entity), where + "CONTROL: the index's ray meets the arm");
        CHECK_MSG(!limb(index.Raycast(from, towards, 6.0f, own).entity), where + "the index's own ray does not");

        // A whole ragdoll's bodies are met by the character's queries as they were.
        CHECK(RagdollSystem::Activate(town.registry, model));
        const entt::entity whole = bodyOf(town, model, 8);
        const glm::vec3 there = town.registry.get<TransformComponent>(whole).position;
        CHECK_MSG(limb(PhysicsSystem::Raycast(town.registry, there + glm::vec3(0.0f, 0.0f, 3.0f), towards, 6.0f, own).entity),
                  where + "a whole one is met");
    }
}

// The killing shot over a flinch with a blend: the blend turns from what was shown, so no joint jumps at the switch.
void testAKillingShotOverABlendDoesNotJump() {
    for (const bool midBlend : {false, true}) {
        Town town;
        found(town);
        const entt::entity character = soldier(town, glm::vec3(0.0f, 0.01f, 0.0f));
        RagdollActivation arm;
        arm.from = "arm.L";
        if (midBlend) arm.blendSeconds = 1.0f;  // killed half way into the flinch's own blend
        CHECK(RagdollSystem::Activate(town.registry, character, arm));
        tickAll(town, midBlend ? 30 : 60);
        const std::vector<glm::mat4> before = jointsOf(town, character);
        CHECK_MSG(jointAt(before, 8).y < 1.75f, "CONTROL: the arm has fallen from the animation's: " + std::to_string(jointAt(before, 8).y));

        RagdollActivation kill;
        kill.blendSeconds = 0.3f;
        CHECK(RagdollSystem::Activate(town.registry, character, kill));
        CHECK(!RagdollSystem::IsPartial(town.registry, character));
        CHECK_EQ(town.registry.get<RagdollStateComponent>(character).blendSeconds, 0.3f);  // it is blended into
        std::vector<glm::mat4> last = jointsOf(town, character);
        float jumped = 0.0f;
        for (std::size_t j = 0; j < before.size(); ++j) jumped = std::max(jumped, matrixApart(last[j], before[j]));
        CHECK_MSG(jumped < 1.0e-4f, std::string(midBlend ? "mid blend" : "settled") + ": no joint jumps at the switch: " + std::to_string(jumped));

        float step = 0.0f;
        for (int i = 0; i < 18; ++i) {
            tickAll(town, 1);
            const std::vector<glm::mat4> now = jointsOf(town, character);
            for (std::size_t j = 0; j < now.size(); ++j) step = std::max(step, glm::distance(jointAt(now, j), jointAt(last, j)));
            last = now;
        }
        CHECK_MSG(step < 0.1f, "nor in a tick of the blend: " + std::to_string(step));
        CHECK_EQ(town.registry.get<RagdollStateComponent>(character).blendSeconds, 0.0f);
        CHECK(town.registry.get<RagdollStateComponent>(character).blendFrom.empty());
    }
}

// A character turning on the spot with a limp arm: the anchor the arm hangs from carries the turn as its angular velocity, which the joints' solve reads, and
// loses it when the character stops.
void testAnAnchorTurnsWithItsCharacter() {
    Town town;
    found(town);
    const entt::entity character = soldier(town, glm::vec3(0.0f, 0.01f, 0.0f));
    RagdollActivation arm;
    arm.from = "arm.L";
    CHECK(RagdollSystem::Activate(town.registry, character, arm));
    tickAll(town, 60);
    const entt::entity chest = bodyOf(town, character, 2);
    CHECK(chest != entt::null);
    if (chest == entt::null) return;
    const auto spin = [&] { return town.registry.get<RigidBodyComponent>(chest).angularVelocity; };
    const auto told = [](const glm::vec3& v) { return std::to_string(v.x) + " " + std::to_string(v.y) + " " + std::to_string(v.z); };

    constexpr float kRate = 6.0f;  // radians a second
    float yaw = 0.0f;
    for (int i = 0; i < 30; ++i) {
        yaw += kRate * kStep;
        town.registry.get<TransformComponent>(character).rotation = glm::vec3(0.0f, yaw, 0.0f);
        tickAll(town, 1);
    }
    CHECK_MSG(glm::distance(spin(), glm::vec3(0.0f, kRate, 0.0f)) < 0.05f, "the anchor turns as its character does: " + told(spin()));
    tickAll(town, 2);
    CHECK_MSG(glm::length(spin()) < 0.05f, "and stops when it does: " + told(spin()));
}

void testARuntimeSlotAndTheHashCarryAPartialBlendedRagdoll() {
    const fs::path folder = scratch("partial_slot");
    fs::path scene = folder / "partial.scene";
    {
        entt::registry registry;
        const entt::entity ground = registry.create();
        registry.emplace<TransformComponent>(ground, glm::vec3(0.0f, -0.5f, 0.0f));
        registry.emplace<BoxColliderComponent>(ground).size = glm::vec3(60.0f, 1.0f, 60.0f);
        const entt::entity character = registry.create();
        registry.emplace<TagComponent>(character).tag = "person";
        registry.emplace<TransformComponent>(character, glm::vec3(0.0f, 0.2f, 0.0f));
        registry.emplace<MeshComponent>(character).filePath = "test://humanoid";
        auto& animator = registry.emplace<AnimatorComponent>(character);
        animator.clipName = "Raise";
        animator.simulated = true;
        std::ofstream(scene, std::ios::binary) << SceneSerializer::SerializeSnapshot(registry);
    }
    const auto clips = [](SimulationHost& host) {
        Town town;
        found(town, false);
        AnimationLibrary* const* library = host.Registry().ctx().find<AnimationLibrary*>();
        CHECK(library != nullptr && *library != nullptr);
        if (library != nullptr) (*library)->Insert("test://humanoid", town.skeleton, *town.library.GetClips(town.rig));
    };
    const auto position = [](entt::registry& registry, std::uint32_t joint, entt::entity character) {
        for (const auto [body, bone] : registry.view<const RagdollBoneComponent>().each()) {
            if (bone.owner == character && bone.joint == joint) return registry.get<TransformComponent>(body).position;
        }
        return glm::vec3(-1000.0f);
    };

    std::uint64_t atEnd = 0;
    std::uint64_t midBlend = 0;
    float savedBlendFor = 0.0f;
    {
        restProcess();
        SimulationHost host(headlessOptions(scene));
        clips(host);
        host.RunFrames(2);
        const entt::entity character = tagged(host.Registry(), "person");
        RagdollActivation activation;
        activation.from = "arm.L";
        activation.blendSeconds = 0.5f;
        CHECK(RagdollSystem::Activate(host.Registry(), character, activation));
        host.RunFrames(10);
        // The hash sees what a partial or blending ragdoll holds beyond a whole one's.
        const std::uint64_t plain = host.Hash();
        RagdollStateComponent& state = host.Registry().get<RagdollStateComponent>(character);
        state.blendFor += 0.01f;
        CHECK(host.Hash() != plain);
        state.blendFor -= 0.01f;
        state.anchors[0].bind[3].x += 0.01f;
        CHECK(host.Hash() != plain);
        state.anchors[0].bind[3].x -= 0.01f;

        // The driver moves the anchors: the character goes, and the chest the arm hangs from goes with it.
        host.Registry().get<TransformComponent>(character).position.x += 1.0f;
        host.RunFrames(2);
        CHECK_MSG(std::fabs(position(host.Registry(), 2, character).x - 1.0f) < 0.05f,
                  "the anchor is at " + std::to_string(position(host.Registry(), 2, character).x));

        sg::WriteOptions options;
        options.mode = sg::SnapshotMode::Runtime;
        options.slot.name = "checkpoint";
        options.slot.savedAt = 1798000000.0;
        const sg::WriteResult written = sg::Write(folder, "checkpoint", host.Registry(), options);
        CHECK_MSG(written.ok, written.error);
        savedBlendFor = host.Registry().get<RagdollStateComponent>(character).blendFor;
        CHECK(savedBlendFor > 0.1f && savedBlendFor < 0.4f);  // in the middle of the blend
        host.RunFrames(5);
        midBlend = host.Hash();
        host.RunFrames(55);
        atEnd = host.Hash();
        // A Gameplay slot takes no ragdoll along, and keeps the animator of a partial one as the game has it: it was never stopped.
        host.Registry().get<AnimatorComponent>(character).playing = false;
        options.mode = sg::SnapshotMode::Gameplay;
        const sg::WriteResult gameplay = sg::Write(folder / "plain", "checkpoint", host.Registry(), options);
        CHECK_MSG(gameplay.ok, gameplay.error);
    }
    {
        restProcess();
        SimulationHost host(headlessOptions(scene));
        clips(host);
        sg::RestoreOptions options;
        options.mode = sg::SnapshotMode::Gameplay;
        options.recover = false;
        const sg::RestoreResult result = sg::Restore(host.Registry(), folder / "plain", "checkpoint", options);
        CHECK_MSG(result.queued, result.error);
        host.RunFrames(2);
        const entt::entity character = tagged(host.Registry(), "person");
        CHECK(character != entt::null && !RagdollSystem::IsRagdoll(host.Registry(), character));
        CHECK(character != entt::null && !host.Registry().get<AnimatorComponent>(character).playing);
    }
    {
        restProcess();
        SimulationHost host(headlessOptions(scene));
        clips(host);
        sg::RestoreOptions options;
        options.mode = sg::SnapshotMode::Runtime;
        options.recover = false;
        const sg::RestoreResult result = sg::Restore(host.Registry(), folder, "checkpoint", options);
        CHECK_MSG(result.queued, result.error);
        host.RunFrames(1);
        const entt::entity character = tagged(host.Registry(), "person");
        CHECK(RagdollSystem::IsPartial(host.Registry(), character));
        CHECK(RagdollSystem::IsRagdoll(host.Registry(), character) && host.Registry().get<RagdollStateComponent>(character).blendSeconds == 0.5f);
        // The blend goes on from where it was, and not from its start: what a run at the end would not show.
        CHECK(RagdollSystem::IsRagdoll(host.Registry(), character) && host.Registry().get<RagdollStateComponent>(character).blendFor == savedBlendFor);
        host.RunFrames(5);
        CHECK_EQ(host.Hash(), midBlend);
        host.RunFrames(55);
        CHECK_EQ(host.Hash(), atEnd);
    }

    // Killed over that blend: how the limb showed is state too, hashed and carried.
    std::uint64_t killedMid = 0;
    std::uint64_t killedEnd = 0;
    std::size_t held = 0;
    {
        restProcess();
        SimulationHost host(headlessOptions(scene));
        clips(host);
        host.RunFrames(2);
        const entt::entity character = tagged(host.Registry(), "person");
        RagdollActivation activation;
        activation.from = "arm.L";
        activation.blendSeconds = 0.5f;
        CHECK(RagdollSystem::Activate(host.Registry(), character, activation));
        host.RunFrames(10);
        activation.from.clear();
        CHECK(RagdollSystem::Activate(host.Registry(), character, activation));
        host.RunFrames(5);
        RagdollStateComponent& state = host.Registry().get<RagdollStateComponent>(character);
        held = state.blendFrom.size();
        CHECK_EQ(held, std::size_t{2});  // arm.L and forearm.L
        const std::uint64_t plain = host.Hash();
        if (!state.blendFrom.empty()) {
            state.blendFrom[0].local[3].x += 0.01f;
            CHECK(host.Hash() != plain);
            state.blendFrom[0].local[3].x -= 0.01f;
        }
        CHECK_EQ(host.Hash(), plain);

        sg::WriteOptions options;
        options.mode = sg::SnapshotMode::Runtime;
        options.slot.name = "checkpoint";
        options.slot.savedAt = 1798000000.0;
        const sg::WriteResult written = sg::Write(folder / "killed", "checkpoint", host.Registry(), options);
        CHECK_MSG(written.ok, written.error);
        host.RunFrames(5);
        killedMid = host.Hash();
        host.RunFrames(60);
        killedEnd = host.Hash();
    }
    {
        restProcess();
        SimulationHost host(headlessOptions(scene));
        clips(host);
        sg::RestoreOptions options;
        options.mode = sg::SnapshotMode::Runtime;
        options.recover = false;
        const sg::RestoreResult result = sg::Restore(host.Registry(), folder / "killed", "checkpoint", options);
        CHECK_MSG(result.queued, result.error);
        host.RunFrames(1);
        const entt::entity character = tagged(host.Registry(), "person");
        CHECK(RagdollSystem::IsRagdoll(host.Registry(), character) && host.Registry().get<RagdollStateComponent>(character).blendFrom.size() == held);
        host.RunFrames(5);
        CHECK_EQ(host.Hash(), killedMid);
        host.RunFrames(60);
        CHECK_EQ(host.Hash(), killedEnd);
    }
    restProcess();
}

// AnimationSystem::SyncSkeletons gives every rigged model whose file has clips a frame-clock animator, and only the windowed app calls it (a frame after the spawn). What the tick answers about such
// a model, and what it hashes, must not depend on whether that animator is there.
void testTheTickAnswersAlikeWithAndWithoutTheFrameAnimator() {
    const auto make = [](Town& town, bool synced) {
        found(town);
        const entt::entity character = town.registry.create();
        town.registry.emplace<TransformComponent>(character, glm::vec3(0.0f, 0.01f, 0.0f));
        town.registry.emplace<MeshComponent>(character).filePath = "test://humanoid";
        if (synced) AnimationSystem::SyncSkeletons(town.registry, town.library);
        return character;
    };
    Town bare;
    Town drawn;
    const entt::entity unsynced = make(bare, false);
    const entt::entity synced = make(drawn, true);
    CHECK(!bare.registry.all_of<AnimatorComponent>(unsynced));
    CHECK(drawn.registry.all_of<AnimatorComponent>(synced) && drawn.registry.get<AnimatorComponent>(synced).playing);
    CHECK_EQ(StateHash::Compute(bare.registry), StateHash::Compute(drawn.registry));

    // A partial ragdoll needs the animation the rest of the figure follows: a rig with clips has none the tick may read unless its animator is simulated.
    RagdollActivation limb;
    limb.from = "arm.L";
    CHECK_EQ(RagdollSystem::Activate(bare.registry, unsynced, limb), RagdollSystem::Activate(drawn.registry, synced, limb));
    CHECK(!RagdollSystem::IsRagdoll(bare.registry, unsynced) && !RagdollSystem::IsRagdoll(drawn.registry, synced));
    CHECK_EQ(StateHash::Compute(bare.registry), StateHash::Compute(drawn.registry));

    // A whole one: made in both, and the same world to the bit.
    CHECK(RagdollSystem::Activate(bare.registry, unsynced));
    CHECK(RagdollSystem::Activate(drawn.registry, synced));
    CHECK_EQ(StateHash::Compute(bare.registry), StateHash::Compute(drawn.registry));
    run(bare, 30);
    run(drawn, 30);
    CHECK_EQ(StateHash::Compute(bare.registry), StateHash::Compute(drawn.registry));
    CHECK(RagdollSystem::Deactivate(bare.registry, unsynced));
    CHECK(RagdollSystem::Deactivate(drawn.registry, synced));
    CHECK_EQ(StateHash::Compute(bare.registry), StateHash::Compute(drawn.registry));
    // The frame animator the ragdoll stopped is given back playing.
    CHECK(drawn.registry.get<AnimatorComponent>(synced).playing);

    // The windowed app may add it only after the ragdoll was made: it must not come back stopped.
    Town late;
    const entt::entity character = make(late, false);
    CHECK(RagdollSystem::Activate(late.registry, character));
    AnimationSystem::SyncSkeletons(late.registry, late.library);
    CHECK(RagdollSystem::Deactivate(late.registry, character));
    CHECK(late.registry.get<AnimatorComponent>(character).playing);
}

// ---- a script's ragdolls (ABI 14.19) ---------------------------------------------------------------------------------------------

SupersonicRagdollActivation shoveAtTheChest() {
    SupersonicRagdollActivation how{};
    how.flags = SUPERSONIC_RAGDOLL_HAS_IMPULSE_POINT;
    how.impulse[0] = 30.0f;
    how.impulsePoint[1] = 1.3f;
    return how;
}

void testAScriptMakesARagdollAtTheEndOfTheTick() {
    // The script's activate, applied in the commands step, and the same C++ call made at the same point: one world. A third with no impulse is the control, so that
    // "the same" cannot be both doing nothing with it.
    const auto hashAfter = [](int mode) {
        Town town;
        found(town);
        const entt::entity character = person(town, glm::vec3(0.0f, 0.01f, 0.0f));
        run(town, 3);
        const SupersonicEntity token = ScriptEngine::TokenOf(town.registry, character);
        if (mode != 2) {
            const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(town.registry);
            const SupersonicRagdollActivation how = shoveAtTheChest();
            CHECK_EQ(blocks.ragdoll.activate(blocks.ragdoll.opaque, token, mode == 0 ? &how : nullptr, nullptr), 1);
            CHECK_EQ(blocks.ragdoll.isRagdoll(blocks.ragdoll.opaque, token), 0);   // queued: nothing yet
            CHECK_EQ(allBones(town), 0u);
            ScriptEngine::ApplyPendingCommands(town.registry);
            CHECK_EQ(blocks.ragdoll.isRagdoll(blocks.ragdoll.opaque, token), 1);
            CHECK_EQ(blocks.ragdoll.isPartial(blocks.ragdoll.opaque, token), 0);
        } else {
            RagdollActivation activation;
            activation.impulse = glm::vec3(30.0f, 0.0f, 0.0f);
            activation.impulsePoint = glm::vec3(0.0f, 1.3f, 0.0f);
            CHECK(RagdollSystem::Activate(town.registry, character, activation));
        }
        CHECK_EQ(allBones(town), 15u);
        run(town, 60);
        return StateHash::Compute(town.registry);
    };
    CHECK_EQ(hashAfter(0), hashAfter(2));
    CHECK_MSG(hashAfter(1) != hashAfter(2), "CONTROL: without the impulse the world goes another way");
}

void testAScriptTakesARagdollAwayAgainAndTheOrderStands() {
    Town town;
    found(town);
    const entt::entity character = person(town, glm::vec3(0.0f, 0.01f, 0.0f));
    const SupersonicEntity token = ScriptEngine::TokenOf(town.registry, character);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(town.registry);
    const auto& rag = blocks.ragdoll;
    CHECK_EQ(rag.activate(rag.opaque, token, nullptr, nullptr), 1);
    CHECK_EQ(rag.deactivate(rag.opaque, token), 1);
    ScriptEngine::ApplyPendingCommands(town.registry);
    CHECK_MSG(rag.isRagdoll(rag.opaque, token) == 0, "activate then deactivate, in that order: not one");
    CHECK_EQ(allBones(town), 0u);

    CHECK(RagdollSystem::Activate(town.registry, character));
    CHECK_EQ(rag.deactivate(rag.opaque, token), 1);
    CHECK_EQ(rag.activate(rag.opaque, token, nullptr, nullptr), 1);
    ScriptEngine::ApplyPendingCommands(town.registry);
    CHECK_MSG(rag.isRagdoll(rag.opaque, token) == 1, "and the other way round: one");
    CHECK_EQ(allBones(town), 15u);

    // Deactivate on an entity that is no ragdoll is queued and does nothing.
    CHECK_EQ(rag.deactivate(rag.opaque, token), 1);
    ScriptEngine::ApplyPendingCommands(town.registry);
    CHECK_EQ(rag.deactivate(rag.opaque, token), 1);
    ScriptEngine::ApplyPendingCommands(town.registry);
    CHECK_EQ(allBones(town), 0u);
}

void testAScriptRagdollOfASpawnMadeThisTick() {
    const fs::path folder = scratch("script_spawn");
    const fs::path prefab = folder / "body.prefab";
    {
        entt::registry authored;
        const entt::entity body = authored.create();
        authored.emplace<TransformComponent>(body);
        authored.emplace<MeshComponent>(body).filePath = "test://humanoid";
        authored.emplace<AnimatorComponent>(body).clipName = "Droop";
        CHECK(PrefabSerializer::SavePrefab(authored, body, prefab.string()).ok);
    }
    Town town;
    found(town);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(town.registry);
    const float at[3] = {0.0f, 0.01f, 0.0f};
    const SupersonicEntity token = blocks.world.spawnPrefabEx(blocks.world.opaque, prefab.string().c_str(), at);
    CHECK(token != 0);
    CHECK_EQ(blocks.ragdoll.activate(blocks.ragdoll.opaque, token, nullptr, nullptr), 1);
    CHECK_EQ(allBones(town), 0u);
    ScriptEngine::ApplyPendingCommands(town.registry);
    CHECK_EQ(blocks.ragdoll.isRagdoll(blocks.ragdoll.opaque, token), 1);
    CHECK_EQ(allBones(town), 15u);
}

void testAScriptRagdollOfACharacterThatGoesAtTheSameBoundaryLeavesNoBodies() {
    for (const bool destroyFirst : {false, true}) {
        Town town;
        found(town);
        const entt::entity character = person(town, glm::vec3(0.0f, 0.01f, 0.0f));
        const SupersonicEntity token = ScriptEngine::TokenOf(town.registry, character);
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(town.registry);
        if (destroyFirst) blocks.world.destroyEntity(blocks.world.opaque, token);
        CHECK_EQ(blocks.ragdoll.activate(blocks.ragdoll.opaque, token, nullptr, nullptr), 1);
        if (!destroyFirst) blocks.world.destroyEntity(blocks.world.opaque, token);
        ScriptEngine::ApplyPendingCommands(town.registry);
        CHECK(!town.registry.valid(character));
        CHECK_MSG(allBones(town) == 0u, destroyFirst ? "destroy asked first" : "activate asked first");
    }
    // The character goes because its parent does.
    Town town;
    found(town);
    const entt::entity parent = town.registry.create();
    town.registry.emplace<TransformComponent>(parent);
    const entt::entity character = person(town, glm::vec3(0.0f, 0.01f, 0.0f));
    town.registry.emplace<HierarchyComponent>(character, parent);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(town.registry);
    CHECK_EQ(blocks.ragdoll.activate(blocks.ragdoll.opaque, ScriptEngine::TokenOf(town.registry, character), nullptr, nullptr), 1);
    blocks.world.destroyEntity(blocks.world.opaque, ScriptEngine::TokenOf(town.registry, parent));
    ScriptEngine::ApplyPendingCommands(town.registry);
    CHECK_EQ(allBones(town), 0u);
}

// What the record says of the launch: every body starts with its velocity, and the blend lasts as long as it asks.
void testAScriptRagdollStartsWithItsVelocityAndBlend() {
    Town town;
    found(town);
    const entt::entity character = person(town, glm::vec3(0.0f, 0.01f, 0.0f));
    town.registry.get<AnimatorComponent>(character).simulated = true;   // a blend leaves a simulated animator
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(town.registry);
    SupersonicRagdollActivation how{};
    how.flags = SUPERSONIC_RAGDOLL_HAS_VELOCITY;
    how.velocity[0] = 2.0f;
    how.velocity[1] = 0.5f;
    how.velocity[2] = -1.0f;
    how.blendSeconds = 0.5f;
    CHECK_EQ(blocks.ragdoll.activate(blocks.ragdoll.opaque, ScriptEngine::TokenOf(town.registry, character), &how, nullptr), 1);
    ScriptEngine::ApplyPendingCommands(town.registry);
    CHECK_EQ(town.registry.get<RagdollStateComponent>(character).blendSeconds, 0.5f);
    std::size_t moving = 0;
    for (const auto [e, bone, rigid] : town.registry.view<RagdollBoneComponent, RigidBodyComponent>().each()) {
        CHECK_MSG(rigid.velocity == glm::vec3(2.0f, 0.5f, -1.0f), "joint " + std::to_string(bone.joint));
        ++moving;
    }
    CHECK_EQ(moving, 15u);
}

void testAScriptRagdollCanBePartialAndRefusesBadInput() {
    Town town;
    found(town);
    const entt::entity character = person(town, glm::vec3(0.0f, 0.01f, 0.0f));
    town.registry.get<AnimatorComponent>(character).simulated = true;
    const SupersonicEntity token = ScriptEngine::TokenOf(town.registry, character);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(town.registry);
    const auto& rag = blocks.ragdoll;

    // Nothing queued for any of these, so nothing made.
    const entt::entity gone = town.registry.create();
    const SupersonicEntity dead = ScriptEngine::TokenOf(town.registry, gone);
    town.registry.destroy(gone);
    CHECK_EQ(rag.activate(rag.opaque, dead, nullptr, nullptr), 0);
    CHECK_EQ(rag.activate(rag.opaque, 0, nullptr, nullptr), 0);
    CHECK_EQ(rag.activate(nullptr, token, nullptr, nullptr), 0);
    CHECK_EQ(rag.deactivate(rag.opaque, dead), 0);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float infinity = std::numeric_limits<float>::infinity();
    for (int field = 0; field < 6; ++field) {
        SupersonicRagdollActivation how{};
        if (field == 0) how.velocity[1] = nan;   // ignored without its flag, and refused all the same
        if (field == 1) how.impulse[2] = infinity;
        if (field == 2) how.impulsePoint[0] = nan;
        if (field == 3) how.blendSeconds = nan;
        if (field == 4) how.blendSeconds = -0.5f;
        if (field == 5) how.flags = 4u;
        CHECK_MSG(rag.activate(rag.opaque, token, &how, nullptr) == 0, "bad field " + std::to_string(field));
    }
    const std::string longName(257, 'a');
    CHECK_EQ(rag.activate(rag.opaque, token, nullptr, longName.c_str()), 0);
    ScriptEngine::ApplyPendingCommands(town.registry);
    CHECK_EQ(allBones(town), 0u);

    // A limb: partial, and only the bones at and below it.
    CHECK_EQ(rag.activate(rag.opaque, token, nullptr, "arm.L"), 1);
    ScriptEngine::ApplyPendingCommands(town.registry);
    CHECK_EQ(rag.isRagdoll(rag.opaque, token), 1);
    CHECK_EQ(rag.isPartial(rag.opaque, token), 1);
    CHECK_MSG(allBones(town) > 0u && allBones(town) < 15u, "a limb, not the body: " + std::to_string(allBones(town)));
    CHECK_EQ(rag.deactivate(rag.opaque, token), 1);
    ScriptEngine::ApplyPendingCommands(town.registry);
    CHECK_EQ(allBones(town), 0u);

    // The queue is 256 of the two calls together: the rest are refused.
    int accepted = 0;
    for (int i = 0; i < 300; ++i) accepted += rag.deactivate(rag.opaque, token);
    CHECK_EQ(accepted, 256);
    ScriptEngine::ApplyPendingCommands(town.registry);
}

} // namespace

static void runTests() {
    const ::test::OwnTempFolder ownTemp("ragdoll");
    testSwingAndTwistOfKnownRotations();
    testTheOvershoots();
    testAHungArmStopsAtTheConeEdge();
    testASpunBoneStopsAtTheTwistLimit();
    testAHandMadeJointRestsAtTwistZero();
    testASoftLimitYieldsAndAHardOneDoesNot();
    testTheCodecCarriesAConeTwist();
    testTheRestMatricesAreThePoseThePictureComposes();
    testTheBonesOfAHumanoid();
    testAMotionRootGetsNoBody();
    testARigInCentimetresMakesTheSameDefinition();
    testTheDefinitionRoundTripsThroughItsFile();
    testABrokenDefinitionIsRefusedWithAReason();
    testASpawnGivesOneBodyPerBoneWhereTheRestPoseIs();
    testTheSpawnPoseIsTheRecordedOneElseTheSimulatedAnimators();
    testVelocityAndImpulse();
    testAHumanoidFallsAndSleepsWithItsLimits();
    testPushedAnyWayItComesToRest();
    testAHardPushDoesNotLeaveALimbInTheFloor();
    testABoneInTheLevelIsNotPulledBackIntoIt();
    testAWallIsNoFloorForTheRule();
    testARestingRagdollWakesWhenItIsHit();
    testThePictureFollowsTheBodies();
    testTheSimulationReadsTheBodiesPose();
    testAPoseARagdollWroteIsNotKeptByALevelOfDetail();
    testTwoRunsAreOne();
    testASleepingRagdollIsFrozen();
    testTheCapFreezesTheOldest();
    testLimbsDoNotCollideAndACharacterThatGoesTakesItsBodies();
    testASwitchedOffCharactersRagdollIsFrozen();
    testARuntimeSlotCarriesARagdoll();
    testAGameplaySlotLeavesNothingOfARagdoll();
    testTheHashSeesTheRagdoll();
    testTheCodecCarriesARagdollComponent();
    testASwitchKeepsAPersistedRagdollsBodies();
    testASwitchKeepsAKeptRagdollsExclusions();
    testARigOfSharedAndMissingNamesCanBeRagdolled();
    testAMirroredFigureIsRagdolledAsItsMirrorImage();
    testAGeneratedDefinitionCanBeWrittenOnce();
    testTheInspectorShowsARagdollAndAFrameChangesNothing();
    testAFollowCameraIsNotPushedInByTheCorpse();
    testAZonedCorpseIsHitThroughItsZones();
    testAShotPushesAZonedCorpse();
    testACorpseIsOneTargetAndItsOwnersNeverOne();
    testABoneIsOfItsCharactersSurfaceAndTakesNoDecal();
    testAPartialRagdollSimulatesOnlyWhatHangsBelowItsJoint();
    testWhatAPartialRagdollRefuses();
    testAPartialRagdollGivesWayToAWholeOne();
    testTheCapLetsAPartialRagdollGo();
    testAZonedPartialRagdollIsPushedWhereItWasHit();
    testABlendGoesFromTheAnimationIntoTheBodies();
    testAWalkingCorpseIsNotWalkedOnByItsRootMotion();
    testAPartialRagdollPassesThroughTheBodyItsCharacterHangsIn();
    testACharactersQueriesPassThroughItsPartialRagdoll();
    testAKillingShotOverABlendDoesNotJump();
    testAnAnchorTurnsWithItsCharacter();
    testARuntimeSlotAndTheHashCarryAPartialBlendedRagdoll();
    testADeadCharactersColliderStaysUntilTheGameSwitchesItOff();
    testTheTickAnswersAlikeWithAndWithoutTheFrameAnimator();
    testAScriptMakesARagdollAtTheEndOfTheTick();
    testAScriptTakesARagdollAwayAgainAndTheOrderStands();
    testAScriptRagdollOfASpawnMadeThisTick();
    testAScriptRagdollOfACharacterThatGoesAtTheSameBoundaryLeavesNoBodies();
    testAScriptRagdollStartsWithItsVelocityAndBlend();
    testAScriptRagdollCanBePartialAndRefusesBadInput();
}

TEST_MAIN("test_ragdoll", 720)

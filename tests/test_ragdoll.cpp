// HP8: ragdolls (core/Ragdoll.hpp) and the cone-twist joint they are made of (core/Joints.hpp).

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/Joints.hpp"
#include "core/Ragdoll.hpp"
#include "core/Skeleton.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/SceneSerializer.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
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

} // namespace

static void runTests() {
    testSwingAndTwistOfKnownRotations();
    testTheOvershoots();
    testAHungArmStopsAtTheConeEdge();
    testASpunBoneStopsAtTheTwistLimit();
    testASoftLimitYieldsAndAHardOneDoesNot();
    testTheCodecCarriesAConeTwist();
    testTheRestMatricesAreThePoseThePictureComposes();
    testTheBonesOfAHumanoid();
    testARigInCentimetresMakesTheSameDefinition();
    testTheDefinitionRoundTripsThroughItsFile();
    testABrokenDefinitionIsRefusedWithAReason();
}

TEST_MAIN("test_ragdoll", 20)

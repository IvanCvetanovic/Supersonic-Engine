// HP8: ragdolls (core/Ragdoll.hpp) and the cone-twist joint they are made of (core/Joints.hpp).

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/Joints.hpp"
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

} // namespace

static void runTests() {
    testSwingAndTwistOfKnownRotations();
    testTheOvershoots();
    testAHungArmStopsAtTheConeEdge();
    testASpunBoneStopsAtTheTwistLimit();
    testASoftLimitYieldsAndAHardOneDoesNot();
    testTheCodecCarriesAConeTwist();
}

TEST_MAIN("test_ragdoll", 20)

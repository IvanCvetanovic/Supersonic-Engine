// HP6: inverse kinematics (core/InverseKinematics.hpp) - the two-bone limb against analytic targets, targets out of reach, the pole, look-at
// and aim, under a scaled, turned and mirrored armature; then the components on a drawn pose: chains at points and entities, feet on
// steps and in pits, and a run whose state hash is the same with and without all of it.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/Application.hpp"
#include "core/CharacterController.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/Input.hpp"
#include "core/InverseKinematics.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/RootMotion.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SceneSwitch.hpp"
#include "core/SimAnimator.hpp"
#include "core/SimulationHost.hpp"
#include "core/SocketSystem.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"
#include "editor/InspectorPanel.hpp"

#include <imgui.h>
#include "core/Skeleton.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/constants.hpp>

#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace Supersonic;
namespace ik = Supersonic::InverseKinematics;

namespace {

// root (0) at the origin, a shoulder (1) 2 up, an elbow (2) 1 below it and a little forward, a hand (3) 0.8 below that, and a finger (4) on
// the hand. `above` sits on the root's preTransform (an armature scaled, turned or mirrored).
Skeleton arm(const glm::mat4& above = glm::mat4(1.0f)) {
    Skeleton skeleton;
    const auto joint = [](const std::string& name, int parent, const glm::vec3& at, const glm::quat& turned) {
        Joint j;
        j.name = name;
        j.parent = parent;
        j.restTranslation = at;
        j.restRotation = turned;
        return j;
    };
    skeleton.joints.push_back(joint("root", -1, glm::vec3(0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f)));
    skeleton.joints.push_back(joint("shoulder", 0, glm::vec3(0.2f, 2.0f, 0.0f), glm::angleAxis(0.3f, glm::normalize(glm::vec3(1, 2, 3)))));
    skeleton.joints.push_back(joint("elbow", 1, glm::vec3(0.1f, -1.0f, 0.15f), glm::angleAxis(-0.4f, glm::normalize(glm::vec3(2, 1, 0)))));
    skeleton.joints.push_back(joint("hand", 2, glm::vec3(0.0f, -0.8f, -0.1f), glm::angleAxis(0.5f, glm::normalize(glm::vec3(0, 1, 1)))));
    skeleton.joints.push_back(joint("finger", 3, glm::vec3(0.05f, -0.2f, 0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f)));
    skeleton.joints[0].preTransform = above;
    return skeleton;
}

std::vector<JointPose> rest(const Skeleton& skeleton) {
    std::vector<JointPose> pose(skeleton.joints.size());
    for (std::size_t i = 0; i < pose.size(); ++i) {
        pose[i].translation = skeleton.joints[i].restTranslation;
        pose[i].rotation = skeleton.joints[i].restRotation;
        pose[i].scale = skeleton.joints[i].restScale;
    }
    return pose;
}

// The joint's model matrix, computed here the plain way.
glm::mat4 modelOf(const Skeleton& skeleton, const std::vector<JointPose>& pose, int joint) {
    const Joint& j = skeleton.joints[static_cast<std::size_t>(joint)];
    const JointPose& p = pose[static_cast<std::size_t>(joint)];
    const glm::mat4 local = glm::translate(glm::mat4(1.0f), p.translation) * glm::mat4_cast(p.rotation) *
                            glm::scale(glm::mat4(1.0f), p.scale);
    if (j.parent < 0) return j.preTransform * local;
    return modelOf(skeleton, pose, j.parent) * j.preTransform * local;
}

glm::vec3 at(const Skeleton& skeleton, const std::vector<JointPose>& pose, int joint) {
    return glm::vec3(modelOf(skeleton, pose, joint)[3]);
}

glm::mat3 facing(const Skeleton& skeleton, const std::vector<JointPose>& pose, int joint) {
    glm::mat3 m(modelOf(skeleton, pose, joint));
    for (int c = 0; c < 3; ++c) m[c] = glm::normalize(m[c]);
    return m;
}

float differ(const glm::mat3& a, const glm::mat3& b) {
    float worst = 0.0f;
    for (int c = 0; c < 3; ++c) worst = std::max(worst, glm::length(a[c] - b[c]));
    return worst;
}

bool finite(const std::vector<JointPose>& pose) {
    for (const JointPose& p : pose) {
        const float values[] = {p.translation.x, p.translation.y, p.translation.z, p.rotation.x, p.rotation.y, p.rotation.z, p.rotation.w};
        for (const float v : values) {
            if (!std::isfinite(v)) return false;
        }
        if (std::fabs(glm::length(p.rotation) - 1.0f) > 1.0e-4f) return false;
    }
    return true;
}

bool samePose(const std::vector<JointPose>& a, const std::vector<JointPose>& b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(JointPose)) == 0;
}

constexpr int kShoulder = 1;
constexpr int kElbow = 2;
constexpr int kHand = 3;
constexpr int kFinger = 4;

struct Bones {
    float upper{0.0f};
    float lower{0.0f};
};

Bones bonesOf(const Skeleton& skeleton, const std::vector<JointPose>& pose) {
    return {glm::length(at(skeleton, pose, kElbow) - at(skeleton, pose, kShoulder)),
            glm::length(at(skeleton, pose, kHand) - at(skeleton, pose, kElbow))};
}

// Targets on shells around the shoulder, from just inside the reach to near the fold.
std::vector<glm::vec3> targetsAround(const glm::vec3& centre, float inner, float outer) {
    std::vector<glm::vec3> out;
    for (int i = 0; i < 5; ++i) {
        const float r = inner + (outer - inner) * (0.05f + 0.9f * static_cast<float>(i) / 4.0f);
        for (int a = 0; a < 6; ++a) {
            for (int b = -2; b <= 2; ++b) {
                const float yaw = static_cast<float>(a) * glm::two_pi<float>() / 6.0f + 0.1f;
                const float pitch = static_cast<float>(b) * 0.55f;
                out.push_back(centre + r * glm::vec3(std::cos(pitch) * std::sin(yaw), std::sin(pitch), std::cos(pitch) * std::cos(yaw)));
            }
        }
    }
    return out;
}

void theHandReachesEveryTarget(const glm::mat4& above, const std::string& name) {
    const Skeleton skeleton = arm(above);
    const std::vector<JointPose> start = rest(skeleton);
    const Bones bones = bonesOf(skeleton, start);
    const glm::vec3 shoulder = at(skeleton, start, kShoulder);
    const glm::mat3 handWas = facing(skeleton, start, kHand);
    const float reach = bones.upper + bones.lower;
    double worst = 0.0;
    double lengths = 0.0;
    float kept = 0.0f;
    int missedBefore = 0;
    for (const glm::vec3& target : targetsAround(shoulder, std::fabs(bones.upper - bones.lower), reach)) {
        std::vector<JointPose> pose = start;
        if (glm::length(at(skeleton, start, kHand) - target) > 0.1f * reach) ++missedBefore;
        CHECK(ik::SolveTwoBone(skeleton, pose, kHand, target, glm::vec3(0.0f), 1.0f));
        CHECK(finite(pose));
        worst = std::max(worst, static_cast<double>(glm::length(at(skeleton, pose, kHand) - target) / reach));
        const Bones now = bonesOf(skeleton, pose);
        lengths = std::max(lengths, static_cast<double>(std::fabs(now.upper - bones.upper) + std::fabs(now.lower - bones.lower)) / reach);
        kept = std::max(kept, differ(facing(skeleton, pose, kHand), handWas));
    }
    CHECK_MSG(worst < 2.0e-5, name + " effector " + std::to_string(worst));
    CHECK_MSG(lengths < 2.0e-5, name + " bone lengths " + std::to_string(lengths));
    CHECK_MSG(kept < 2.0e-4f, name + " the hand keeps its orientation " + std::to_string(kept));
    // CONTROL: the animated pose was not already on the targets.
    CHECK(missedBefore > 100);
}

void testTheHandReachesItsTargets() {
    theHandReachesEveryTarget(glm::mat4(1.0f), "plain");
    theHandReachesEveryTarget(glm::scale(glm::rotate(glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0.5f, -2.0f)), 1.2f, glm::vec3(1, 0, 0)),
                                         glm::vec3(0.01f)),
                              "a Z-up armature at a hundredth");
    theHandReachesEveryTarget(glm::scale(glm::mat4(1.0f), glm::vec3(-1.0f, 1.0f, 1.0f)), "mirrored");
}

void testATargetOutOfReachIsReachedFor() {
    const Skeleton skeleton = arm();
    const std::vector<JointPose> start = rest(skeleton);
    const Bones bones = bonesOf(skeleton, start);
    const glm::vec3 shoulder = at(skeleton, start, kShoulder);
    const glm::vec3 way = glm::normalize(glm::vec3(1.0f, -0.5f, 2.0f));

    // Far away: the arm is straight, pointing at it.
    std::vector<JointPose> pose = start;
    CHECK(ik::SolveTwoBone(skeleton, pose, kHand, shoulder + way * 100.0f, glm::vec3(0.0f), 1.0f));
    CHECK(finite(pose));
    CHECK(glm::length(at(skeleton, pose, kHand) - (shoulder + way * (bones.upper + bones.lower))) < 1.0e-3f);
    CHECK(glm::length(glm::normalize(at(skeleton, pose, kElbow) - shoulder) - way) < 2.0e-3f);

    // Nearer than the fold lets it: folded, pointing at it.
    pose = start;
    CHECK(ik::SolveTwoBone(skeleton, pose, kHand, shoulder + way * 0.01f, glm::vec3(0.0f), 1.0f));
    CHECK(finite(pose));
    const float fold = std::fabs(bones.upper - bones.lower);
    CHECK_MSG(glm::length(at(skeleton, pose, kHand) - (shoulder + way * fold)) < 1.0e-3f,
              std::to_string(glm::length(at(skeleton, pose, kHand) - shoulder)));

    // The target at the shoulder itself: finite, and at the fold.
    pose = start;
    CHECK(ik::SolveTwoBone(skeleton, pose, kHand, shoulder, glm::vec3(0.0f), 1.0f));
    CHECK(finite(pose));
    CHECK(std::fabs(glm::length(at(skeleton, pose, kHand) - shoulder) - fold) < 1.0e-3f);
}

// Two bones of one length fold onto the shoulder: the target there, where the fold is a point, is not a division by nothing.
void testEqualBonesFoldOntoTheShoulder() {
    const Skeleton skeleton = arm();
    std::vector<JointPose> even = rest(skeleton);
    // Axis-aligned and unturned, so that the two lengths are exactly one.
    for (const int j : {kShoulder, kElbow, kHand}) even[static_cast<std::size_t>(j)].rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    even[kElbow].translation = glm::vec3(0.0f, -1.0f, 0.0f);
    even[kHand].translation = glm::vec3(0.0f, 0.0f, -1.0f);
    const glm::vec3 shoulder = glm::vec3(ik::ModelOf(skeleton, even, kShoulder)[3]);
    std::vector<JointPose> pose = even;
    CHECK(ik::SolveTwoBone(skeleton, pose, kHand, shoulder, glm::vec3(0.0f), 1.0f));
    CHECK(finite(pose));
    CHECK_MSG(glm::length(at(skeleton, pose, kHand) - shoulder) < 1.0e-3f,
              std::to_string(glm::length(at(skeleton, pose, kHand) - shoulder)));
}

// An arm held straight, whose bend plane is undefined, with a target on its line.
void testAStraightArmBendsSomewhere() {
    Skeleton skeleton = arm();
    std::vector<JointPose> straight = rest(skeleton);
    straight[kShoulder].rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    straight[kElbow].rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    straight[kElbow].translation = glm::vec3(0.0f, -1.0f, 0.0f);
    straight[kHand].translation = glm::vec3(0.0f, -0.8f, 0.0f);
    const glm::vec3 shoulder = at(skeleton, straight, kShoulder);
    const glm::vec3 target = shoulder + glm::vec3(0.0f, -1.2f, 0.0f);
    std::vector<JointPose> pose = straight;
    CHECK(ik::SolveTwoBone(skeleton, pose, kHand, target, glm::vec3(0.0f), 1.0f));
    CHECK(finite(pose));
    CHECK_MSG(glm::length(at(skeleton, pose, kHand) - target) < 1.0e-4f, std::to_string(glm::length(at(skeleton, pose, kHand) - target)));
    // It bends forward (model +Z), the default.
    CHECK(at(skeleton, pose, kElbow).z > shoulder.z + 0.1f);
}

void testThePoleSaysWhereTheElbowGoes() {
    const Skeleton skeleton = arm();
    const std::vector<JointPose> start = rest(skeleton);
    const glm::vec3 shoulder = at(skeleton, start, kShoulder);
    const glm::vec3 target = shoulder + glm::vec3(0.0f, -1.2f, 0.0f);
    for (const glm::vec3 pole : {glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f),
                                 glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(1.0f, 1.0f, 0.0f)}) {
        std::vector<JointPose> pose = start;
        CHECK(ik::SolveTwoBone(skeleton, pose, kHand, target, pole, 1.0f));
        CHECK(glm::length(at(skeleton, pose, kHand) - target) < 1.0e-4f);
        const glm::vec3 elbow = at(skeleton, pose, kElbow) - shoulder;
        const glm::vec3 axis = glm::normalize(target - shoulder);
        const glm::vec3 out = elbow - axis * glm::dot(elbow, axis);
        const glm::vec3 wanted = glm::normalize(pole - axis * glm::dot(pole, axis));
        CHECK_MSG(glm::length(glm::normalize(out) - wanted) < 1.0e-3f, std::to_string(glm::length(glm::normalize(out) - wanted)));
    }
    // With no pole the elbow keeps the side the pose had it on: the pose's bend, carried to the new line.
    const glm::vec3 was = at(skeleton, start, kElbow) - shoulder;
    const glm::vec3 line = glm::normalize(at(skeleton, start, kHand) - shoulder);
    const glm::vec3 wasOut = glm::normalize(was - line * glm::dot(was, line));
    std::vector<JointPose> pose = start;
    CHECK(ik::SolveTwoBone(skeleton, pose, kHand, shoulder + line * 1.3f, glm::vec3(0.0f), 1.0f));
    const glm::vec3 now = at(skeleton, pose, kElbow) - shoulder;
    CHECK(glm::length(glm::normalize(now - line * glm::dot(now, line)) - wasOut) < 1.0e-3f);
}

void testWeightBlendsAndZeroLeavesThePose() {
    const Skeleton skeleton = arm();
    const std::vector<JointPose> start = rest(skeleton);
    const glm::vec3 shoulder = at(skeleton, start, kShoulder);
    const glm::vec3 target = shoulder + glm::vec3(0.8f, -0.6f, 0.9f);
    std::vector<JointPose> pose = start;
    CHECK(!ik::SolveTwoBone(skeleton, pose, kHand, target, glm::vec3(0.0f), 0.0f));
    CHECK(samePose(pose, start));
    pose = start;
    CHECK(ik::SolveTwoBone(skeleton, pose, kHand, target, glm::vec3(0.0f), 0.5f));
    const float full = glm::length(at(skeleton, start, kHand) - target);
    const float half = glm::length(at(skeleton, pose, kHand) - target);
    CHECK_MSG(half > 0.05f && half < full - 0.05f, std::to_string(half) + " of " + std::to_string(full));
}

void testWhatIsNotALimbOrNotANumberIsLeftAlone() {
    const Skeleton skeleton = arm();
    const std::vector<JointPose> start = rest(skeleton);
    std::vector<JointPose> pose = start;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    CHECK(!ik::SolveTwoBone(skeleton, pose, 1, glm::vec3(1.0f), glm::vec3(0.0f), 1.0f));   // no grandparent
    CHECK(!ik::SolveTwoBone(skeleton, pose, 0, glm::vec3(1.0f), glm::vec3(0.0f), 1.0f));
    CHECK(!ik::SolveTwoBone(skeleton, pose, 9, glm::vec3(1.0f), glm::vec3(0.0f), 1.0f));
    CHECK(!ik::SolveTwoBone(skeleton, pose, -1, glm::vec3(1.0f), glm::vec3(0.0f), 1.0f));
    CHECK(!ik::SolveTwoBone(skeleton, pose, kHand, glm::vec3(nan), glm::vec3(0.0f), 1.0f));
    CHECK(!ik::SolveTwoBone(skeleton, pose, kHand, glm::vec3(1.0f), glm::vec3(inf), 1.0f));
    CHECK(!ik::SolveLookAt(skeleton, pose, 9, glm::vec3(0, 0, 1), glm::vec3(1.0f), 1.0f, 180.0f));
    CHECK(!ik::SolveLookAt(skeleton, pose, kHand, glm::vec3(0.0f), glm::vec3(1.0f), 1.0f, 180.0f));
    CHECK(!ik::SolveLookAt(skeleton, pose, kHand, glm::vec3(0, 0, 1), glm::vec3(nan), 1.0f, 180.0f));
    CHECK(!ik::SolveLookAt(skeleton, pose, kHand, glm::vec3(0, 0, 1), at(skeleton, pose, kHand), 1.0f, 180.0f));
    CHECK(!ik::SolveLookAt(skeleton, pose, kHand, glm::vec3(0, 0, 1), glm::vec3(1.0f), 0.0f, 180.0f));
    CHECK(!ik::SolveAim(skeleton, pose, kHand, kShoulder, glm::vec3(1.0f), 1.0f, 180.0f));   // the tip is not below
    CHECK(!ik::SolveAim(skeleton, pose, kHand, kHand, glm::vec3(1.0f), 1.0f, 180.0f));
    CHECK(!ik::SolveAim(skeleton, pose, kHand, -1, glm::vec3(1.0f), 1.0f, 180.0f));
    CHECK(samePose(pose, start));
}

// An armature, or a joint above a limb, with an axis scaled to nothing has no frame to turn in: every solver says so and writes
// nothing, where inverting it would write NaN rotations over the whole limb.
void testAFrameScaledToNothingIsLeftAlone() {
    for (const glm::vec3& scale : {glm::vec3(1.0f, 1.0f, 0.0f), glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 1.0f), glm::vec3(1.0e-30f)}) {
        for (const bool onAJoint : {false, true}) {
            const Skeleton skeleton = arm(onAJoint ? glm::mat4(1.0f) : glm::scale(glm::mat4(1.0f), scale));
            std::vector<JointPose> start = rest(skeleton);
            if (onAJoint) start[0].scale = scale;
            std::vector<JointPose> pose = start;
            const glm::vec3 target(0.6f, 1.1f, 0.5f);
            CHECK(!ik::SolveTwoBone(skeleton, pose, kHand, target, glm::vec3(0.0f), 1.0f));
            CHECK(!ik::SolveTwoBone(skeleton, pose, kHand, target, glm::vec3(0.0f, 0.0f, 1.0f), 0.5f));
            CHECK(!ik::SolveLookAt(skeleton, pose, kElbow, glm::vec3(0.0f, 0.0f, 1.0f), target, 1.0f, 180.0f));
            CHECK(!ik::SolveAim(skeleton, pose, kElbow, kHand, target, 1.0f, 180.0f));
            ik::MoveJoint(skeleton, pose, kElbow, glm::vec3(0.0f, -0.1f, 0.0f));
            CHECK_MSG(samePose(pose, start), std::to_string(scale.x) + " " + std::to_string(scale.z) + (onAJoint ? " joint" : " armature"));
        }
    }
    // CONTROL: a small armature that is not flat is solved.
    const Skeleton skeleton = arm(glm::scale(glm::mat4(1.0f), glm::vec3(0.001f)));
    std::vector<JointPose> pose = rest(skeleton);
    CHECK(ik::SolveTwoBone(skeleton, pose, kHand, at(skeleton, pose, kShoulder) + glm::vec3(0.0005f, -0.0012f, 0.0006f), glm::vec3(0.0f),
                           1.0f));
    CHECK(finite(pose));
}

float angleBetween(const glm::vec3& a, const glm::vec3& b) {
    return std::acos(glm::clamp(glm::dot(glm::normalize(a), glm::normalize(b)), -1.0f, 1.0f));
}

void testLookAtTurnsAJointToTheTarget() {
    for (const glm::mat4 above : {glm::mat4(1.0f), glm::scale(glm::mat4(1.0f), glm::vec3(-0.5f, 0.5f, 0.5f))}) {
        const Skeleton skeleton = arm(above);
        const std::vector<JointPose> start = rest(skeleton);
        const glm::vec3 axis = glm::normalize(glm::vec3(0.2f, 0.1f, 1.0f));
        for (const glm::vec3 target : {glm::vec3(3.0f, 1.0f, 2.0f), glm::vec3(-3.0f, 4.0f, -1.0f), glm::vec3(0.0f, -2.0f, 0.5f)}) {
            const glm::vec3 pivot = at(skeleton, start, kElbow);
            std::vector<JointPose> pose = start;
            CHECK(ik::SolveLookAt(skeleton, pose, kElbow, axis, target, 1.0f, 180.0f));
            CHECK(finite(pose));
            const glm::vec3 looks = glm::mat3(modelOf(skeleton, pose, kElbow)) * axis;
            CHECK_MSG(angleBetween(looks, target - pivot) < 2.0e-3f, std::to_string(angleBetween(looks, target - pivot)));
            CHECK(glm::length(at(skeleton, pose, kElbow) - pivot) < 1.0e-5f);   // the joint does not move
        }
        // Straight behind: finite and on it.
        const glm::vec3 pivot = at(skeleton, start, kElbow);
        const glm::vec3 behind = pivot - glm::normalize(glm::mat3(modelOf(skeleton, start, kElbow)) * axis) * 2.0f;
        std::vector<JointPose> pose = start;
        CHECK(ik::SolveLookAt(skeleton, pose, kElbow, axis, behind, 1.0f, 180.0f));
        CHECK(finite(pose));
        CHECK(angleBetween(glm::mat3(modelOf(skeleton, pose, kElbow)) * axis, behind - pivot) < 5.0e-3f);
    }
}

void testTheClampAndTheWeightHoldTheTurnBack() {
    const Skeleton skeleton = arm();
    const std::vector<JointPose> start = rest(skeleton);
    const glm::vec3 axis(0.0f, 0.0f, 1.0f);
    const glm::vec3 pivot = at(skeleton, start, kElbow);
    const glm::vec3 was = glm::mat3(modelOf(skeleton, start, kElbow)) * axis;
    const glm::vec3 target = pivot + glm::normalize(glm::cross(was, glm::vec3(0.0f, 1.0f, 0.0f))) * 3.0f;   // a quarter turn away

    std::vector<JointPose> pose = start;
    CHECK(ik::SolveLookAt(skeleton, pose, kElbow, axis, target, 1.0f, 20.0f));
    CHECK_MSG(std::fabs(angleBetween(glm::mat3(modelOf(skeleton, pose, kElbow)) * axis, was) - glm::radians(20.0f)) < 2.0e-3f,
              std::to_string(angleBetween(glm::mat3(modelOf(skeleton, pose, kElbow)) * axis, was)));
    pose = start;
    CHECK(ik::SolveLookAt(skeleton, pose, kElbow, axis, target, 0.5f, 180.0f));
    CHECK(std::fabs(angleBetween(glm::mat3(modelOf(skeleton, pose, kElbow)) * axis, was) - glm::radians(45.0f)) < 2.0e-3f);
    pose = start;
    CHECK(!ik::SolveLookAt(skeleton, pose, kElbow, axis, target, 1.0f, 0.0f));
    CHECK(samePose(pose, start));
}

void testAimPointsTheLineToTheTip() {
    const Skeleton skeleton = arm();
    const std::vector<JointPose> start = rest(skeleton);
    for (const glm::vec3 target : {glm::vec3(2.0f, 3.0f, 2.0f), glm::vec3(-1.0f, 0.0f, -2.0f)}) {
        std::vector<JointPose> pose = start;
        CHECK(ik::SolveAim(skeleton, pose, kElbow, kFinger, target, 1.0f, 180.0f));
        const glm::vec3 pivot = at(skeleton, pose, kElbow);
        CHECK_MSG(angleBetween(at(skeleton, pose, kFinger) - pivot, target - pivot) < 2.0e-3f,
                  std::to_string(angleBetween(at(skeleton, pose, kFinger) - pivot, target - pivot)));
        CHECK(finite(pose));
    }
    // CONTROL: the line did not point there before.
    const glm::vec3 pivot = at(skeleton, start, kElbow);
    CHECK(angleBetween(at(skeleton, start, kFinger) - pivot, glm::vec3(2.0f, 3.0f, 2.0f) - pivot) > 0.5f);
}

void testModelOfIsThePoseWalkedUp() {
    const Skeleton skeleton = arm(glm::scale(glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 3.0f)), glm::vec3(2.0f)));
    const std::vector<JointPose> pose = rest(skeleton);
    for (int j = 0; j < 5; ++j) {
        const glm::mat4 a = ik::ModelOf(skeleton, pose, j);
        const glm::mat4 b = modelOf(skeleton, pose, j);
        float worst = 0.0f;
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) worst = std::max(worst, std::fabs(a[c][r] - b[c][r]));
        }
        CHECK_MSG(worst < 1.0e-5f, std::to_string(j) + " " + std::to_string(worst));
    }
}

// ---- the components on a drawn pose ----------------------------------------------------------------------------------------------------

// The arm with a still clip (one channel holding the root where it is).
Skeleton biped() {
    Skeleton skeleton;
    const auto joint = [&skeleton](const std::string& name, int parent, const glm::vec3& at) {
        Joint j;
        j.name = name;
        j.parent = parent;
        j.restTranslation = at;
        skeleton.joints.push_back(j);
    };
    joint("hips", -1, glm::vec3(0.0f, 1.0f, 0.0f));
    // Legs a little bent at the knee: 0.5 and 0.5, the foot 0.05 above the floor and 0.2 to the side.
    joint("leftThigh", 0, glm::vec3(-0.2f, 0.0f, 0.0f));
    joint("leftShin", 1, glm::vec3(0.0f, -0.475f, 0.156f));
    joint("leftFoot", 2, glm::vec3(0.0f, -0.475f, -0.156f));
    joint("rightThigh", 0, glm::vec3(0.2f, 0.0f, 0.0f));
    joint("rightShin", 4, glm::vec3(0.0f, -0.475f, 0.156f));
    joint("rightFoot", 5, glm::vec3(0.0f, -0.475f, -0.156f));
    return skeleton;
}

AnimationClip still(const std::string& name, int joint, const glm::vec3& at) {
    AnimationClip clip;
    clip.name = name;
    clip.duration = 1.0f;
    AnimChannel channel;
    channel.joint = joint;
    channel.path = AnimPath::Translation;
    channel.times = {0.0f, 1.0f};
    channel.values = {glm::vec4(at, 0.0f), glm::vec4(at, 0.0f)};
    clip.channels.push_back(channel);
    return clip;
}

struct Scene {
    entt::registry registry;
    std::shared_ptr<AnimationLibrary> library{std::make_shared<AnimationLibrary>()};
    Scene() {
        library->Insert("arm", arm(), {still("Still", 0, glm::vec3(0.0f))});
        library->Insert("biped", biped(), {still("Stand", 0, glm::vec3(0.0f, 1.0f, 0.0f))});
        registry.ctx().insert_or_assign<AnimationLibrary*>(library.get());
        EntityIds::Attach(registry);
    }
    entt::entity place(const glm::vec3& position, const glm::vec3& rotation = glm::vec3(0.0f), const glm::vec3& scale = glm::vec3(1.0f)) {
        const entt::entity entity = registry.create();
        auto& transform = registry.emplace<TransformComponent>(entity);
        transform.position = position;
        transform.rotation = rotation;
        transform.scale = scale;
        return entity;
    }
    entt::entity actor(const std::string& rig, const std::string& clip, const glm::vec3& position,
                       const glm::vec3& rotation = glm::vec3(0.0f), const glm::vec3& scale = glm::vec3(1.0f)) {
        const entt::entity entity = place(position, rotation, scale);
        registry.emplace<MeshComponent>(entity).filePath = rig;
        registry.emplace<AnimatorComponent>(entity).clipName = clip;
        registry.emplace<SkinnedMeshComponent>(entity).skeletonID = library->Acquire(rig);
        return entity;
    }
    entt::entity box(const glm::vec3& centre, const glm::vec3& size, const glm::vec3& rotation = glm::vec3(0.0f)) {
        const entt::entity entity = place(centre, rotation);
        registry.emplace<BoxColliderComponent>(entity).size = size;
        return entity;
    }
    void draw() { AnimationSystem::EvaluatePoses(registry, *library); }
    // Where a joint of the drawn pose is in the world.
    glm::vec3 joint(entt::entity entity, int index) {
        const auto& skin = registry.get<SkinnedMeshComponent>(entity);
        const Skeleton* skeleton = library->GetSkeleton(skin.skeletonID);
        const glm::mat4 model = AnimationSystem::JointModelMatrix(*skeleton, skin.jointMatrices, static_cast<std::size_t>(index));
        return glm::vec3(TransformSystem::CurrentWorldMatrix(registry, entity) * model[3]);
    }
};

IKChain reach(const std::string& joint, const glm::vec3& point) {
    IKChain chain;
    chain.joint = joint;
    chain.point = point;
    return chain;
}

void testChainsReachPointsAndEntitiesOnTheDrawnPose() {
    Scene scene;
    const entt::entity a = scene.actor("arm", "Still", glm::vec3(3.0f, 0.0f, 1.0f), glm::vec3(0.0f, 1.1f, 0.0f), glm::vec3(0.5f));
    scene.draw();
    const glm::vec3 animated = scene.joint(a, kHand);
    const glm::vec3 shoulder = scene.joint(a, kShoulder);
    const glm::vec3 point = shoulder + glm::vec3(0.3f, -0.4f, 0.3f);
    CHECK(glm::length(animated - point) > 0.2f);
    scene.registry.emplace<IKComponent>(a).chains.push_back(reach("hand", point));
    scene.draw();
    CHECK_MSG(glm::length(scene.joint(a, kHand) - point) < 1.0e-4f, std::to_string(glm::length(scene.joint(a, kHand) - point)));

    // An entity is followed where it is now; a gone one, a switched-off one and a joint the rig has none of leave the pose.
    const entt::entity target = scene.place(point + glm::vec3(0.0f, 0.2f, 0.1f));
    auto& chain = scene.registry.get<IKComponent>(a).chains.front();
    chain.target.id = EntityIds::Assign(scene.registry, target);
    scene.draw();
    CHECK(glm::length(scene.joint(a, kHand) - (point + glm::vec3(0.0f, 0.2f, 0.1f))) < 1.0e-4f);
    Activation::SetActive(scene.registry, target, false);
    scene.draw();
    CHECK(glm::length(scene.joint(a, kHand) - animated) < 1.0e-5f);
    Activation::SetActive(scene.registry, target, true);
    scene.registry.destroy(target);
    scene.draw();
    CHECK(glm::length(scene.joint(a, kHand) - animated) < 1.0e-5f);
    chain.target.id = EntityIds::kNone;
    chain.joint = "no such joint";
    scene.draw();
    CHECK(glm::length(scene.joint(a, kHand) - animated) < 1.0e-5f);
    CHECK(scene.registry.get<IKComponent>(a).warned);

    // A look-at and an aim, and only the first eight chains of the list.
    chain = reach("elbow", shoulder + glm::vec3(2.0f, 0.0f, 0.0f));
    chain.type = IKType::LookAt;
    scene.draw();
    const Skeleton& skeleton = *scene.library->GetSkeleton(scene.registry.get<SkinnedMeshComponent>(a).skeletonID);
    const glm::mat4 world = TransformSystem::CurrentWorldMatrix(scene.registry, a);
    const glm::mat4 elbow = world * AnimationSystem::JointModelMatrix(skeleton, scene.registry.get<SkinnedMeshComponent>(a).jointMatrices, kElbow);
    CHECK(angleBetween(glm::mat3(elbow) * chain.axis, chain.point - glm::vec3(elbow[3])) < 5.0e-3f);
    chain.type = IKType::Aim;
    chain.tip = "finger";
    scene.draw();
    CHECK(angleBetween(scene.joint(a, kFinger) - scene.joint(a, kElbow), chain.point - scene.joint(a, kElbow)) < 5.0e-3f);

    auto& list = scene.registry.get<IKComponent>(a).chains;
    list.assign(kMaxIKChains, reach("no such joint", point));
    list.push_back(reach("hand", point));
    scene.draw();
    CHECK(glm::length(scene.joint(a, kHand) - animated) < 1.0e-5f);
    list.erase(list.begin());
    scene.draw();
    CHECK(glm::length(scene.joint(a, kHand) - point) < 1.0e-4f);
}

// Where an entity is drawn, its socket placed if it rides one.
glm::vec3 drawnAt(Scene& scene, entt::entity entity) {
    return glm::vec3(scene.registry.get<WorldTransformComponent>(entity).matrix[3]);
}

glm::vec3 drawnJoint(Scene& scene, entt::entity entity, int index) {
    const auto& skin = scene.registry.get<SkinnedMeshComponent>(entity);
    const Skeleton& skeleton = *scene.library->GetSkeleton(skin.skeletonID);
    const glm::mat4 model = AnimationSystem::JointModelMatrix(skeleton, skin.jointMatrices, static_cast<std::size_t>(index));
    return glm::vec3(scene.registry.get<WorldTransformComponent>(entity).matrix * model[3]);
}

// A weapon riding `joint` of `holder`, far from where it would be without the socket, and a grip on it.
entt::entity gripOnAWeapon(Scene& scene, entt::entity holder, const std::string& joint, const glm::vec3& offset) {
    const entt::entity weapon = scene.place(glm::vec3(50.0f));
    auto& attach = scene.registry.emplace<BoneAttachComponent>(weapon);
    attach.skinned.id = EntityIds::Assign(scene.registry, holder);
    attach.joint = joint;
    attach.offsetPosition = offset;
    const entt::entity grip = scene.place(glm::vec3(0.1f, 0.0f, 0.0f));
    scene.registry.emplace<HierarchyComponent>(grip).parent = weapon;
    return grip;
}

// A prop in a hand is where the picture has the hand, not where the transform pass left it: a chain that reaches for something on it
// reaches the drawn place - on the very character being solved (from the pose as it is being solved, chains before it included), on
// another, and from a character that rides one itself.
void testChainsReachForWhatRidesASocket() {
    const auto frame = [](Scene& scene) {
        SocketSystem::Restore(scene.registry);
        TransformSystem::UpdateWorldTransforms(scene.registry);
        scene.draw();
        SocketSystem::Apply(scene.registry, *scene.library);
    };
    {
        Scene scene;
        const entt::entity a = scene.actor("arm", "Still", glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.7f, 0.0f));
        const entt::entity grip = gripOnAWeapon(scene, a, "root", glm::vec3(0.5f, 1.2f, 0.4f));
        // The first chain turns the whole arm and what it holds; the second reaches for the grip.
        auto& chains = scene.registry.emplace<IKComponent>(a).chains;
        IKChain turn = reach("root", glm::vec3(10.0f, 0.0f, 0.0f));
        turn.type = IKType::LookAt;
        chains.push_back(turn);
        chains.push_back(reach("hand", glm::vec3(0.0f)));
        chains.back().target.id = EntityIds::Assign(scene.registry, grip);
        for (int i = 0; i < 2; ++i) {   // the first frame has no palette yet
            frame(scene);
            const float miss = glm::length(drawnJoint(scene, a, kHand) - drawnAt(scene, grip));
            CHECK_MSG(miss < 1.0e-3f, std::to_string(i) + ": " + std::to_string(miss));
        }
        // CONTROL: without the socket the grip is far out of reach.
        CHECK(glm::length(drawnJoint(scene, a, kHand) - glm::vec3(TransformSystem::CurrentWorldMatrix(scene.registry, grip)[3])) > 10.0f);
    }
    {
        Scene scene;
        const entt::entity holder = scene.actor("arm", "Still", glm::vec3(0.0f));
        const entt::entity grip = gripOnAWeapon(scene, holder, "root", glm::vec3(2.0f, 1.2f, 0.4f));
        const entt::entity a = scene.actor("arm", "Still", glm::vec3(1.5f, 0.0f, 0.0f));
        scene.registry.emplace<IKComponent>(a).chains.push_back(reach("hand", glm::vec3(0.0f)));
        scene.registry.get<IKComponent>(a).chains.back().target.id = EntityIds::Assign(scene.registry, grip);
        frame(scene);
        frame(scene);
        const float miss = glm::length(drawnJoint(scene, a, kHand) - drawnAt(scene, grip));
        CHECK_MSG(miss < 1.0e-3f, std::to_string(miss));
    }
    {
        Scene scene;
        const entt::entity mount = scene.actor("arm", "Still", glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        const entt::entity rider = scene.actor("arm", "Still", glm::vec3(50.0f));
        auto& attach = scene.registry.emplace<BoneAttachComponent>(rider);
        attach.skinned.id = EntityIds::Assign(scene.registry, mount);
        attach.joint = "root";
        attach.offsetPosition = glm::vec3(2.0f, 0.0f, 0.0f);
        frame(scene);
        frame(scene);
        const glm::vec3 point = drawnJoint(scene, rider, kShoulder) + glm::vec3(0.3f, -0.4f, 0.3f);
        scene.registry.emplace<IKComponent>(rider).chains.push_back(reach("hand", point));
        frame(scene);
        const float miss = glm::length(drawnJoint(scene, rider, kHand) - point);
        CHECK_MSG(miss < 1.0e-3f, std::to_string(miss));
    }
}

FootIKComponent bipedFeet() {
    FootIKComponent feet;
    feet.hips = "hips";
    feet.feet = {"leftFoot", "rightFoot"};
    feet.maxStep = 0.3f;
    feet.maxDrop = 0.3f;
    return feet;
}

// A character standing at the origin: a capsule body with the biped as a child at its feet. The ground under each foot is a box of its own.
struct Stand {
    Scene scene;
    entt::entity body{entt::null};
    entt::entity model{entt::null};
    float leftTop{0.0f};
    Stand(float left, float right, bool withFeet = true) : leftTop(left) {
        body = scene.place(glm::vec3(0.0f, 0.9f, 0.0f));
        scene.registry.emplace<RigidBodyComponent>(body).isKinematic = true;
        auto& capsule = scene.registry.emplace<CapsuleColliderComponent>(body);
        capsule.radius = 0.4f;
        capsule.height = 1.8f;
        scene.registry.emplace<CharacterControllerComponent>(body);
        model = scene.actor("biped", "Stand", glm::vec3(0.0f, -0.9f, 0.0f));
        scene.registry.emplace<HierarchyComponent>(model).parent = body;
        scene.box(glm::vec3(-0.2f, left - 0.5f, 0.0f), glm::vec3(0.35f, 1.0f, 2.0f));
        scene.box(glm::vec3(0.2f, right - 0.5f, 0.0f), glm::vec3(0.35f, 1.0f, 2.0f));
        if (withFeet) scene.registry.emplace<FootIKComponent>(model) = bipedFeet();
        scene.draw();
    }
    float footY(int joint) { return scene.joint(model, joint).y; }
    float hipsY() { return scene.joint(model, 0).y; }
};

void testFeetStandOnStepsAndInPits() {
    // The clip's feet are 0.05 above the model's floor, the hips at 1.
    Stand flat(0.0f, 0.0f);
    CHECK(std::fabs(flat.footY(3) - 0.05f) < 1.0e-4f && std::fabs(flat.footY(6) - 0.05f) < 1.0e-4f);
    CHECK(std::fabs(flat.hipsY() - 1.0f) < 1.0e-5f);

    Stand step(0.2f, 0.0f);
    CHECK_MSG(std::fabs(step.footY(3) - 0.25f) < 1.0e-3f, std::to_string(step.footY(3)));
    CHECK(std::fabs(step.footY(6) - 0.05f) < 1.0e-3f);
    CHECK(std::fabs(step.hipsY() - 1.0f) < 1.0e-5f);
    // The foot keeps the clip's orientation.
    const auto& skin = step.scene.registry.get<SkinnedMeshComponent>(step.model);
    const glm::mat4 foot = AnimationSystem::JointModelMatrix(biped(), skin.jointMatrices, 3);
    CHECK(differ(glm::mat3(foot), glm::mat3(1.0f)) < 1.0e-4f);

    Stand pit(0.0f, -0.2f);
    CHECK_MSG(std::fabs(pit.hipsY() - 0.8f) < 1.0e-3f, std::to_string(pit.hipsY()));
    CHECK_MSG(std::fabs(pit.footY(6) + 0.15f) < 1.0e-3f, std::to_string(pit.footY(6)));
    CHECK_MSG(std::fabs(pit.footY(3) - 0.05f) < 1.0e-3f, std::to_string(pit.footY(3)));

    // CONTROL: without it the feet stay where the clip put them.
    Stand none(0.2f, -0.2f, false);
    CHECK(std::fabs(none.footY(3) - 0.05f) < 1.0e-5f && std::fabs(none.footY(6) - 0.05f) < 1.0e-5f);

    // Higher than a step is no step, and further than a drop is no ground.
    Stand wall(0.5f, -0.6f);
    CHECK_MSG(std::fabs(wall.footY(3) - 0.05f) < 1.0e-3f, std::to_string(wall.footY(3)));
    CHECK_MSG(std::fabs(wall.footY(6) - 0.05f) < 1.0e-3f, std::to_string(wall.footY(6)));

    // A joint name the rig does not have is said once, for the hips as for a foot, and the rest still works.
    Stand named(0.2f, 0.0f, false);
    auto& wrong = named.scene.registry.emplace<FootIKComponent>(named.model) = bipedFeet();
    wrong.hips = "no such joint";
    named.scene.draw();
    CHECK(named.scene.registry.get<FootIKComponent>(named.model).warned);
    CHECK(std::fabs(named.footY(3) - 0.25f) < 1.0e-3f);
    CHECK(!step.scene.registry.get<FootIKComponent>(step.model).warned);

    // Half the weight goes half way.
    Stand half(0.2f, 0.0f, false);
    half.scene.registry.emplace<FootIKComponent>(half.model) = bipedFeet();
    half.scene.registry.get<FootIKComponent>(half.model).weight = 0.5f;
    half.scene.draw();
    CHECK_MSG(std::fabs(half.footY(3) - 0.15f) < 1.0e-3f, std::to_string(half.footY(3)));
}

// A leg the clip holds a hair past straight has no side of its own to bend to: the knee goes forward, not backwards, when the hips come
// down. A leg that bends back clearly (a bird's) keeps its side, and the pole says either way.
void testAKneeAHairPastStraightBendsForward() {
    // The knee's height on the left leg (on the floor, under hips the right foot's pit pulls down), with the knee's rest `ahead` of the line.
    const auto kneeAfter = [](float ahead, const glm::vec3& pole) {
        Skeleton legs = biped();
        legs.joints[2].restTranslation = glm::vec3(0.0f, -0.475f, ahead);
        legs.joints[3].restTranslation = glm::vec3(0.0f, -0.475f, -ahead);
        Scene scene;
        scene.library->Insert("legs", legs, {still("Stand", 0, glm::vec3(0.0f, 1.0f, 0.0f))});
        const entt::entity model = scene.actor("legs", "Stand", glm::vec3(0.0f));
        scene.box(glm::vec3(-0.2f, -0.5f, 0.0f), glm::vec3(0.35f, 1.0f, 2.0f));
        scene.box(glm::vec3(0.2f, -0.7f, 0.0f), glm::vec3(0.35f, 1.0f, 2.0f));
        scene.registry.emplace<FootIKComponent>(model) = bipedFeet();
        scene.registry.get<FootIKComponent>(model).pole = pole;
        scene.draw();
        // CONTROL: the hips came down and the leg bent.
        CHECK(scene.joint(model, 0).y < 0.85f);
        return scene.joint(model, 2).z;
    };
    for (const float ahead : {-0.0001f, -0.005f, -0.04f, 0.0f, 0.005f}) {
        CHECK_MSG(kneeAfter(ahead, glm::vec3(0.0f)) > 0.2f, std::to_string(ahead) + ": " + std::to_string(kneeAfter(ahead, glm::vec3(0.0f))));
    }
    CHECK(kneeAfter(-0.2f, glm::vec3(0.0f)) < -0.2f);
    CHECK(kneeAfter(-0.2f, glm::vec3(0.0f, 0.0f, 1.0f)) > 0.2f);
    CHECK(kneeAfter(-0.005f, glm::vec3(0.0f, 0.0f, -1.0f)) < -0.2f);
}

void testTheCharactersOwnColliderAndAWallAreNotGround() {
    // A collider under a foot that belongs to the character (on a child of the model) is not ground.
    Stand own(0.0f, 0.0f, false);
    const entt::entity shield = own.scene.place(glm::vec3(-0.2f, 0.0f, 0.0f));
    own.scene.registry.emplace<SphereColliderComponent>(shield).radius = 0.15f;
    own.scene.registry.emplace<HierarchyComponent>(shield).parent = own.model;
    own.scene.registry.emplace<FootIKComponent>(own.model) = bipedFeet();
    own.scene.draw();
    CHECK_MSG(std::fabs(own.footY(3) - 0.05f) < 1.0e-3f, std::to_string(own.footY(3)));
    // CONTROL: the same sphere loose in the world is stepped onto.
    own.scene.registry.remove<HierarchyComponent>(shield);
    own.scene.registry.get<TransformComponent>(shield).position = glm::vec3(-0.2f, 0.0f, 0.0f);
    own.scene.draw();
    CHECK(own.footY(3) > 0.15f);

    // A surface steeper than 60 degrees is passed over for what is under it.
    Stand steep(0.0f, 0.0f, false);
    steep.scene.box(glm::vec3(-0.2f, 0.1f, 0.0f), glm::vec3(0.3f, 0.02f, 0.3f), glm::vec3(glm::radians(75.0f), 0.0f, 0.0f));
    steep.scene.registry.emplace<FootIKComponent>(steep.model) = bipedFeet();
    steep.scene.draw();
    CHECK_MSG(std::fabs(steep.footY(3) - 0.05f) < 1.0e-3f, std::to_string(steep.footY(3)));

    // A slope: each foot on the height of the surface under it.
    Scene slope;
    const entt::entity on = slope.actor("biped", "Stand", glm::vec3(0.0f));
    const float tilt = glm::radians(10.0f);   // about Z: higher towards +X
    slope.box(glm::vec3(std::sin(tilt) * 0.5f, -std::cos(tilt) * 0.5f, 0.0f), glm::vec3(3.0f, 1.0f, 2.0f), glm::vec3(0.0f, 0.0f, tilt));
    slope.registry.emplace<FootIKComponent>(on) = bipedFeet();
    slope.draw();
    const float rise = 0.2f * std::tan(tilt);
    CHECK_MSG(std::fabs(slope.joint(on, 3).y - (0.05f - rise)) < 2.0e-3f, std::to_string(slope.joint(on, 3).y));
    CHECK_MSG(std::fabs(slope.joint(on, 6).y - (0.05f + rise)) < 2.0e-3f, std::to_string(slope.joint(on, 6).y));
}

// The determinism oracle: the tick's state is the same whether the frame runs IK or not.
std::uint64_t runWalk(bool withIk, float speed, std::vector<glm::mat4>* drawn) {
    Scene scene;
    scene.box(glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
    scene.box(glm::vec3(0.0f, 0.05f, 1.0f), glm::vec3(2.0f, 0.1f, 0.5f));
    const entt::entity body = scene.place(glm::vec3(0.0f, 0.92f, 0.0f));
    scene.registry.emplace<RigidBodyComponent>(body).isKinematic = true;
    auto& capsule = scene.registry.emplace<CapsuleColliderComponent>(body);
    capsule.radius = 0.4f;
    capsule.height = 1.8f;
    scene.registry.emplace<CharacterControllerComponent>(body);
    AnimationClip walk = still("Walk", 0, glm::vec3(0.0f, 1.0f, 0.0f));
    walk.channels.front().values[1] = glm::vec4(0.0f, 1.0f, speed, 0.0f);
    scene.library->Insert("walker", biped(), {walk});
    const entt::entity model = scene.actor("walker", "Walk", glm::vec3(0.0f, -0.9f, 0.0f));
    scene.registry.get<AnimatorComponent>(model).simulated = true;
    scene.registry.emplace<HierarchyComponent>(model).parent = body;
    scene.registry.emplace<RootMotionComponent>(model);
    if (withIk) {
        scene.registry.emplace<FootIKComponent>(model) = bipedFeet();
        const entt::entity target = scene.place(glm::vec3(1.0f, 1.0f, 1.0f));
        IKChain chain = reach("leftFoot", glm::vec3(0.0f));
        chain.target.id = EntityIds::Assign(scene.registry, target);
        scene.registry.emplace<IKComponent>(model).chains.push_back(chain);
    } else {
        EntityIds::Assign(scene.registry, scene.place(glm::vec3(1.0f, 1.0f, 1.0f)));
    }
    std::uint64_t last = 0;
    for (int tick = 0; tick < 90; ++tick) {
        SimAnimationSystem::Tick(scene.registry, 1.0f / 60.0f);
        RootMotionSystem::Tick(scene.registry, 1.0f / 60.0f);
        scene.draw();
        const std::uint64_t hash = StateHash::Compute(scene.registry);
        last = last * 1099511628211ull + hash;
    }
    if (drawn != nullptr) *drawn = scene.registry.get<SkinnedMeshComponent>(model).jointMatrices;
    return last;
}

void testTheStateHashIsTheSameWithAndWithoutIK() {
    std::vector<glm::mat4> with;
    std::vector<glm::mat4> without;
    CHECK_EQ(runWalk(true, 1.5f, &with), runWalk(false, 1.5f, &without));
    // CONTROL: the picture is not the same, and a changed input does change the hash.
    CHECK(with.size() == without.size() && !with.empty() && std::memcmp(with.data(), without.data(), with.size() * sizeof(glm::mat4)) != 0);
    CHECK(runWalk(true, 1.5f, nullptr) != runWalk(true, 1.6f, nullptr));
}

void testTheTicksJointsAreTheAnimatedOnes() {
    Scene scene;
    const entt::entity a = scene.actor("arm", "Still", glm::vec3(0.0f));
    scene.registry.get<AnimatorComponent>(a).simulated = true;
    SimAnimationSystem::Tick(scene.registry, 1.0f / 60.0f);
    const std::uint32_t hand = kHand;
    glm::mat4 before(1.0f);
    CHECK_EQ(SimAnimationSystem::JointModelMatrices(scene.registry, a, &hand, 1, &before), static_cast<std::size_t>(1));
    scene.registry.emplace<IKComponent>(a).chains.push_back(reach("hand", glm::vec3(0.5f, 1.0f, 0.5f)));
    scene.draw();
    glm::mat4 after(1.0f);
    CHECK_EQ(SimAnimationSystem::JointModelMatrices(scene.registry, a, &hand, 1, &after), static_cast<std::size_t>(1));
    CHECK(std::memcmp(&before, &after, sizeof before) == 0);
    CHECK(glm::length(scene.joint(a, kHand) - glm::vec3(0.5f, 1.0f, 0.5f)) < 1.0e-4f);   // the picture reached
}

std::string objectText(const std::string& scene, const std::string& key) {
    const std::size_t at = scene.find("\"" + key + "\"");
    if (at == std::string::npos) return "";
    const std::size_t end = scene.find("\n", at);
    return scene.substr(at, end - at);
}

void testTheComponentsAreSavedWithTheirScene() {
    Scene scene;
    const entt::entity a = scene.actor("arm", "Still", glm::vec3(0.0f));
    const entt::entity target = scene.place(glm::vec3(1.0f));
    auto& ik = scene.registry.emplace<IKComponent>(a);
    ik.chains.push_back(reach("hand", glm::vec3(1.0f, 2.0f, 3.0f)));
    IKChain look;
    look.type = IKType::LookAt;
    look.joint = "elbow";
    look.target.id = EntityIds::Assign(scene.registry, target);
    look.axis = glm::vec3(1.0f, 0.0f, 0.0f);
    look.weight = 0.5f;
    look.maxAngleDegrees = 45.0f;
    ik.chains.push_back(look);
    IKChain aim;
    aim.type = IKType::Aim;
    aim.joint = "shoulder";
    aim.tip = "finger";
    aim.pole = glm::vec3(0.0f, 0.0f, -1.0f);
    ik.chains.push_back(aim);
    auto& feet = scene.registry.emplace<FootIKComponent>(a);
    feet.hips = "root";
    feet.feet = {"hand", "finger"};
    feet.ground = 0.25f;
    feet.maxStep = 0.5f;
    feet.maxDrop = 0.75f;
    feet.layerMask = 6u;
    feet.weight = 0.5f;
    feet.pole = glm::vec3(0.0f, 0.0f, -1.0f);

    const std::string text = SceneSerializer::SerializeToString(scene.registry);
    entt::registry back;
    CHECK(SceneSerializer::DeserializeFromString(back, text).ok);
    int found = 0;
    for (auto [entity, loaded, foot] : back.view<IKComponent, FootIKComponent>().each()) {
        ++found;
        CHECK_EQ(loaded.chains.size(), static_cast<std::size_t>(3));
        if (loaded.chains.size() != 3) continue;
        CHECK(loaded.chains[0].type == IKType::TwoBone && loaded.chains[0].joint == "hand" &&
              loaded.chains[0].point == glm::vec3(1.0f, 2.0f, 3.0f) && loaded.chains[0].weight == 1.0f);
        CHECK(loaded.chains[1].type == IKType::LookAt && loaded.chains[1].target.id == look.target.id &&
              loaded.chains[1].axis == glm::vec3(1.0f, 0.0f, 0.0f) && loaded.chains[1].weight == 0.5f &&
              loaded.chains[1].maxAngleDegrees == 45.0f);
        CHECK(loaded.chains[2].type == IKType::Aim && loaded.chains[2].tip == "finger" &&
              loaded.chains[2].pole == glm::vec3(0.0f, 0.0f, -1.0f));
        CHECK(foot.hips == "root" && foot.feet == feet.feet && foot.ground == 0.25f && foot.maxStep == 0.5f && foot.maxDrop == 0.75f &&
              foot.layerMask == 6u && foot.weight == 0.5f && foot.pole == glm::vec3(0.0f, 0.0f, -1.0f));
        std::vector<EntityIds::Id> refs;
        SceneSwitch::ForEachReference(back, entity, [&refs](EntityRef& reference) {
            if (reference.id != EntityIds::kNone) refs.push_back(reference.id);
        });
        CHECK(refs.size() == 1 && refs.front() == look.target.id);
    }
    CHECK_EQ(found, 1);
    // Defaults are not written, and more chains than are read are not loaded.
    ik.chains.assign(kMaxIKChains + 3, reach("hand", glm::vec3(0.0f)));
    feet = FootIKComponent{};
    const std::string bare = SceneSerializer::SerializeToString(scene.registry);
    CHECK_MSG(objectText(bare, "FootIK") == "\"FootIK\": {},", objectText(bare, "FootIK"));
    entt::registry more;
    CHECK(SceneSerializer::DeserializeFromString(more, bare).ok);
    for (auto [entity, loaded] : more.view<IKComponent>().each()) CHECK_EQ(loaded.chains.size(), kMaxIKChains);
}

// ---- the inspector ---------------------------------------------------------------------------------------------------------------

struct HeadlessUi {
    HeadlessUi() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 6000.0f);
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
        ImGui::SetNextWindowSize(ImVec2(700.0f, 5900.0f));
        panel.OnImGuiRender(registry, selected);
        ImGui::Render();
        const ImDrawData* data = ImGui::GetDrawData();
        vertices = 0;
        for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) vertices += static_cast<std::size_t>(data->CmdLists[list]->VtxBuffer.Size);
    }
    return vertices;
}

void testTheInspectorShowsTheThreeComponentsAndWritesNothing() {
    HeadlessUi ui;
    Scene scene;
    const entt::entity a = scene.actor("biped", "Stand", glm::vec3(0.0f));
    scene.registry.emplace<TagComponent>(a).tag = "walker";
    InspectorPanel panel;
    panel.SetAnimationLibrary(scene.library.get());
    const std::size_t none = pictureOf(panel, scene.registry, a);

    scene.registry.emplace<RootMotionComponent>(a);
    const std::size_t motion = pictureOf(panel, scene.registry, a);
    CHECK_MSG(motion > none, "a Root Motion section (" + std::to_string(motion) + " against " + std::to_string(none) + ")");

    auto& ik = scene.registry.emplace<IKComponent>(a);
    const std::size_t empty = pictureOf(panel, scene.registry, a);
    CHECK_MSG(empty > motion, "an IK section (" + std::to_string(empty) + " against " + std::to_string(motion) + ")");
    ik.chains.push_back(reach("leftFoot", glm::vec3(1.0f)));
    const std::size_t listed = pictureOf(panel, scene.registry, a);
    CHECK_MSG(listed > empty, "a chain's line (" + std::to_string(listed) + " against " + std::to_string(empty) + ")");

    scene.registry.emplace<FootIKComponent>(a) = bipedFeet();
    const std::size_t feet = pictureOf(panel, scene.registry, a);
    CHECK_MSG(feet > listed, "a Foot IK section (" + std::to_string(feet) + " against " + std::to_string(listed) + ")");

    // Frames in which nobody touched anything change nothing.
    const std::string before = SceneSerializer::SerializeToString(scene.registry);
    pictureOf(panel, scene.registry, a);
    CHECK(SceneSerializer::SerializeToString(scene.registry) == before);
}

// The scene a person looks at (tests/smoke/rootmotion_ik.scene): a bender moved by its clip's root, whose upper bone looks at a cube.
void testTheSmokeSceneMovesAndLooks() {
    Input::IgnoreLiveDevices(false);
    Input::ClearBindings();
    Application::ClearQuitRequest();
    LaunchOptions options;
    options.headless = true;
    options.scenePath = "tests/smoke/rootmotion_ik.scene";
    options.maxFrames = 100000;
    options.fixedDelta = 1.0f / 60.0f;
    SimulationHost host(options);
    entt::registry& registry = host.Registry();
    host.RunFrames(75);   // past the root's step at one second
    const entt::entity bender = registry.view<IKComponent, RootMotionComponent>().front();
    CHECK(bender != entt::null);
    if (bender == entt::null) return;
    CHECK_MSG(std::fabs(registry.get<TransformComponent>(bender).position.y - 0.25f) < 1.0e-3f,
              std::to_string(registry.get<TransformComponent>(bender).position.y));
    AnimationLibrary** published = registry.ctx().find<AnimationLibrary*>();
    CHECK(published != nullptr && *published != nullptr);
    if (published == nullptr || *published == nullptr) return;
    AnimationLibrary& library = **published;
    registry.emplace_or_replace<SkinnedMeshComponent>(bender).skeletonID =
        library.Acquire(registry.get<MeshComponent>(bender).filePath);
    const Skeleton* skeleton = library.GetSkeleton(registry.get<SkinnedMeshComponent>(bender).skeletonID);
    CHECK(skeleton != nullptr);
    if (skeleton == nullptr) return;
    const auto upperAxis = [&] {
        AnimationSystem::EvaluatePoses(registry, library);
        const auto& skin = registry.get<SkinnedMeshComponent>(bender);
        const int upper = SocketSystem::FindJoint(*skeleton, "Upper");
        const glm::mat4 world = TransformSystem::CurrentWorldMatrix(registry, bender) *
                                AnimationSystem::JointModelMatrix(*skeleton, skin.jointMatrices, static_cast<std::size_t>(upper));
        const entt::entity target = registry.get<IKComponent>(bender).chains.front().target.Resolve(registry);
        CHECK(target != entt::null);
        return angleBetween(glm::mat3(world) * glm::vec3(0.0f, 1.0f, 0.0f),
                            glm::vec3(TransformSystem::CurrentWorldMatrix(registry, target)[3]) - glm::vec3(world[3]));
    };
    CHECK_MSG(upperAxis() < 1.0e-2f, std::to_string(upperAxis()));
    // CONTROL: without the chain the upper bone does not look at the cube.
    registry.get<IKComponent>(bender).chains.front().weight = 0.0f;
    CHECK_MSG(upperAxis() > 0.1f, std::to_string(upperAxis()));
    Application::ClearQuitRequest();
}

void runTests() {
    testModelOfIsThePoseWalkedUp();
    testTheHandReachesItsTargets();
    testATargetOutOfReachIsReachedFor();
    testEqualBonesFoldOntoTheShoulder();
    testAStraightArmBendsSomewhere();
    testThePoleSaysWhereTheElbowGoes();
    testWeightBlendsAndZeroLeavesThePose();
    testWhatIsNotALimbOrNotANumberIsLeftAlone();
    testAFrameScaledToNothingIsLeftAlone();
    testLookAtTurnsAJointToTheTarget();
    testTheClampAndTheWeightHoldTheTurnBack();
    testAimPointsTheLineToTheTip();
    testChainsReachPointsAndEntitiesOnTheDrawnPose();
    testChainsReachForWhatRidesASocket();
    testFeetStandOnStepsAndInPits();
    testAKneeAHairPastStraightBendsForward();
    testTheCharactersOwnColliderAndAWallAreNotGround();
    testTheStateHashIsTheSameWithAndWithoutIK();
    testTheTicksJointsAreTheAnimatedOnes();
    testTheComponentsAreSavedWithTheirScene();
    testTheInspectorShowsTheThreeComponentsAndWritesNothing();
    testTheSmokeSceneMovesAndLooks();
}

} // namespace

TEST_MAIN("ik", 1130)

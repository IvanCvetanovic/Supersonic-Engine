#include "core/InverseKinematics.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace Supersonic {
namespace InverseKinematics {
namespace {

bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

bool known(const Skeleton& skeleton, const std::vector<JointPose>& pose, int joint) {
    return joint >= 0 && static_cast<std::size_t>(joint) < pose.size() && pose.size() <= skeleton.joints.size();
}

glm::vec3 placeOf(const Skeleton& skeleton, const std::vector<JointPose>& pose, int joint) {
    return glm::vec3(ModelOf(skeleton, pose, joint)[3]);
}

// The model-space matrix of the frame a joint's local pose is written in: its parent joint's, then the nodes between.
glm::mat4 frameOf(const Skeleton& skeleton, const std::vector<JointPose>& pose, int joint) {
    const Joint& own = skeleton.joints[static_cast<std::size_t>(joint)];
    if (own.parent < 0) return own.preTransform;
    return ModelOf(skeleton, pose, own.parent) * own.preTransform;
}

// Turns `joint` by the model-space rotation `turn` about its own place, which leaves the place where it was. F^-1 turn F is a rotation
// when F is a rotation with one scale, mirrored or not, so a mirrored armature is exact.
void turnJoint(const Skeleton& skeleton, std::vector<JointPose>& pose, int joint, const glm::quat& turn) {
    const glm::mat3 frame(frameOf(skeleton, pose, joint));
    glm::mat3 local = glm::inverse(frame) * glm::mat3_cast(turn) * frame;
    for (int c = 0; c < 3; ++c) {
        const float length = glm::length(local[c]);
        if (length > 0.0f) local[c] /= length;
    }
    JointPose& own = pose[static_cast<std::size_t>(joint)];
    own.rotation = glm::normalize(glm::quat_cast(local) * own.rotation);
}

// The unit vector at right angles to `v`.
glm::vec3 across(const glm::vec3& v) {
    glm::vec3 out = glm::cross(glm::vec3(1.0f, 0.0f, 0.0f), v);
    if (glm::dot(out, out) < 1.0e-4f) out = glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), v);
    return glm::normalize(out);
}

// The turn that takes the unit vector `from` to the unit vector `to` the short way, `part` of it and at most `limit` radians.
glm::quat turnBetween(const glm::vec3& from, const glm::vec3& to, float part = 1.0f, float limit = 4.0f) {
    const glm::vec3 cross = glm::cross(from, to);
    const float sine = glm::length(cross);
    const float angle = std::atan2(sine, glm::dot(from, to));
    const glm::vec3 about = sine > 1.0e-6f ? cross / sine : across(from);
    return glm::angleAxis(std::min(angle, limit) * part, about);
}

// Turns `joint` so that the model-space direction `looks`, which it carries, points along `wanted`.
bool turnTowards(const Skeleton& skeleton, std::vector<JointPose>& pose, int joint, glm::vec3 looks, glm::vec3 wanted, float weight,
                 float maxAngleDegrees) {
    const float have = glm::length(looks);
    const float want = glm::length(wanted);
    if (!(have > 1.0e-6f) || !(want > 1.0e-6f) || !std::isfinite(have) || !std::isfinite(want)) return false;
    turnJoint(skeleton, pose, joint,
              turnBetween(looks / have, wanted / want, std::min(weight, 1.0f), glm::radians(maxAngleDegrees)));
    return true;
}

} // namespace

glm::mat4 ModelOf(const Skeleton& skeleton, const std::vector<JointPose>& pose, int joint) {
    glm::mat4 model(1.0f);
    // Parents come before their children, so the walk ends.
    while (known(skeleton, pose, joint)) {
        const Joint& own = skeleton.joints[static_cast<std::size_t>(joint)];
        model = own.preTransform * AnimationSystem::LocalFromPose(pose[static_cast<std::size_t>(joint)]) * model;
        joint = own.parent < joint ? own.parent : -1;
    }
    return model;
}

bool SolveTwoBone(const Skeleton& skeleton, std::vector<JointPose>& pose, int end, const glm::vec3& target, const glm::vec3& pole,
                  float weight) {
    if (!known(skeleton, pose, end) || !(weight > 0.0f) || !finite(target) || !finite(pole)) return false;
    const int middle = skeleton.joints[static_cast<std::size_t>(end)].parent;
    if (!known(skeleton, pose, middle)) return false;
    const int upper = skeleton.joints[static_cast<std::size_t>(middle)].parent;
    if (!known(skeleton, pose, upper)) return false;

    const glm::vec3 a = placeOf(skeleton, pose, upper);
    const glm::vec3 b = placeOf(skeleton, pose, middle);
    const glm::vec3 c = placeOf(skeleton, pose, end);
    const float ab = glm::length(b - a);
    const float bc = glm::length(c - b);
    const float whole = ab + bc;
    if (!std::isfinite(whole) || !(ab > 1.0e-6f * whole) || !(bc > 1.0e-6f * whole) || !(whole > 0.0f)) return false;

    const glm::vec3 to = target - a;
    const float distance = glm::length(to);
    const float limb = glm::length(c - a);
    const glm::vec3 current = limb > 1.0e-6f * whole ? (c - a) / limb : (b - a) / ab;
    const glm::vec3 line = distance > 1.0e-6f * whole ? to / distance : current;
    // The bones reach no further than their sum and fold no nearer than their difference.
    const float reach = std::clamp(distance, std::max(std::fabs(ab - bc), 1.0e-4f * whole), whole);

    // The side the middle joint goes to: the pole, else where the pose had it, carried to the new line.
    glm::vec3 side = glm::dot(pole, pole) > 1.0e-12f ? glm::normalize(pole)
                                                     : turnBetween(current, line) * (((b - a) - current * glm::dot(b - a, current)) / ab);
    side -= line * glm::dot(side, line);
    if (!(glm::length(side) > 1.0e-3f)) {
        // A straight limb has no side: forwards (+Z), or +X when the line is forwards itself.
        side = glm::vec3(0.0f, 0.0f, 1.0f) - line * line.z;
        if (!(glm::length(side) > 1.0e-3f)) side = glm::vec3(1.0f, 0.0f, 0.0f) - line * line.x;
    }
    side = glm::normalize(side);

    const float along = (ab * ab + reach * reach - bc * bc) / (2.0f * reach);
    const float out = std::sqrt(std::max(0.0f, ab * ab - along * along));
    const glm::vec3 knee = a + line * along + side * out;
    const glm::vec3 goal = a + line * reach;

    const glm::quat before[3] = {pose[static_cast<std::size_t>(upper)].rotation, pose[static_cast<std::size_t>(middle)].rotation,
                                 pose[static_cast<std::size_t>(end)].rotation};
    const glm::quat first = turnBetween((b - a) / ab, glm::normalize(knee - a));
    turnJoint(skeleton, pose, upper, first);
    const glm::vec3 bent = placeOf(skeleton, pose, middle);
    const glm::quat second =
        turnBetween(glm::normalize(placeOf(skeleton, pose, end) - bent), glm::normalize(goal - bent));
    turnJoint(skeleton, pose, middle, second);
    // The end keeps the orientation the pose gave it.
    turnJoint(skeleton, pose, end, glm::conjugate(second * first));

    if (weight < 1.0f) {
        const int turned[3] = {upper, middle, end};
        for (int i = 0; i < 3; ++i) {
            JointPose& own = pose[static_cast<std::size_t>(turned[i])];
            own.rotation = glm::normalize(glm::slerp(before[i], own.rotation, weight));
        }
    }
    return true;
}

bool SolveLookAt(const Skeleton& skeleton, std::vector<JointPose>& pose, int joint, const glm::vec3& axis, const glm::vec3& target,
                 float weight, float maxAngleDegrees) {
    if (!known(skeleton, pose, joint) || !finite(axis) || !finite(target) || !(weight > 0.0f) || !(maxAngleDegrees > 0.0f)) return false;
    const glm::mat4 model = ModelOf(skeleton, pose, joint);
    return turnTowards(skeleton, pose, joint, glm::mat3(model) * axis, target - glm::vec3(model[3]), weight, maxAngleDegrees);
}

bool SolveAim(const Skeleton& skeleton, std::vector<JointPose>& pose, int joint, int tip, const glm::vec3& target, float weight,
              float maxAngleDegrees) {
    if (!known(skeleton, pose, joint) || !known(skeleton, pose, tip) || !finite(target) || !(weight > 0.0f) ||
        !(maxAngleDegrees > 0.0f)) {
        return false;
    }
    int above = skeleton.joints[static_cast<std::size_t>(tip)].parent;
    while (above > joint) above = skeleton.joints[static_cast<std::size_t>(above)].parent;
    if (above != joint) return false;
    const glm::vec3 pivot = placeOf(skeleton, pose, joint);
    return turnTowards(skeleton, pose, joint, placeOf(skeleton, pose, tip) - pivot, target - pivot, weight, maxAngleDegrees);
}

} // namespace InverseKinematics
} // namespace Supersonic

#include "core/InverseKinematics.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/Log.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/SocketSystem.hpp"
#include "core/TransformSystem.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>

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

// True when a joint's frame can be inverted: none of its axes is scaled to nothing. A rig, or a joint above a limb, scaled flat has
// none, and inverting it would write NaN into the pose.
bool turnable(const glm::mat3& frame) {
    const float size = glm::length(frame[0]) * glm::length(frame[1]) * glm::length(frame[2]);
    const float volume = std::fabs(glm::determinant(frame));
    return std::isfinite(size) && volume > 1.0e-30f && volume > 1.0e-6f * size;
}

bool turnable(const Skeleton& skeleton, const std::vector<JointPose>& pose, int joint) {
    return turnable(glm::mat3(frameOf(skeleton, pose, joint)));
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
    if (!turnable(skeleton, pose, joint)) return false;
    turnJoint(skeleton, pose, joint,
              turnBetween(looks / have, wanted / want, std::min(weight, 1.0f), glm::radians(maxAngleDegrees)));
    return true;
}

// The joint of that name, or -1.
int jointNamed(const Skeleton& skeleton, const std::string& name) {
    for (std::size_t i = 0; i < skeleton.joints.size(); ++i) {
        if (skeleton.joints[i].name == name) return static_cast<int>(i);
    }
    return -1;
}

void warnOnce(bool& warned, const std::string& text) {
    if (warned) return;
    warned = true;
    SUPERSONIC_LOG_WARN("InverseKinematics") << text << std::endl;
}

// The character an entity is part of: itself or the nearest ancestor that is a body, else itself.
entt::entity characterOf(const entt::registry& registry, entt::entity entity) {
    entt::entity walk = entity;
    for (int link = 0; link < 256 && walk != entt::null && registry.valid(walk); ++link) {
        if (registry.any_of<CharacterControllerComponent, RigidBodyComponent>(walk)) return walk;
        const auto* hierarchy = registry.try_get<HierarchyComponent>(walk);
        walk = hierarchy != nullptr ? hierarchy->parent : entt::entity{entt::null};
    }
    return entity;
}

bool partOf(const entt::registry& registry, entt::entity entity, entt::entity character) {
    for (int link = 0; link < 256 && entity != entt::null && registry.valid(entity); ++link) {
        if (entity == character) return true;
        const auto* hierarchy = registry.try_get<HierarchyComponent>(entity);
        entity = hierarchy != nullptr ? hierarchy->parent : entt::entity{entt::null};
    }
    return false;
}

// A leg the clip holds within about ten degrees of straight, and not bent forwards, has no side worth keeping: it could be bent the
// wrong way by a hair, and would fold back on itself once the hips came down. It bends forwards (+Z). Bent further, or forwards, it
// keeps its own side.
glm::vec3 kneePole(const Skeleton& skeleton, const std::vector<JointPose>& pose, int end) {
    const int middle = skeleton.joints[static_cast<std::size_t>(end)].parent;
    if (middle < 0) return glm::vec3(0.0f);
    const int upper = skeleton.joints[static_cast<std::size_t>(middle)].parent;
    if (upper < 0 || !known(skeleton, pose, end)) return glm::vec3(0.0f);
    const glm::vec3 a = placeOf(skeleton, pose, upper);
    const glm::vec3 thigh = placeOf(skeleton, pose, middle) - a;
    const glm::vec3 line = placeOf(skeleton, pose, end) - a;
    const float thighLength = glm::length(thigh);
    const float lineLength = glm::length(line);
    if (!(thighLength > 0.0f) || !(lineLength > 0.0f)) return glm::vec3(0.0f);
    const glm::vec3 along = line / lineLength;
    const glm::vec3 bend = thigh - along * glm::dot(thigh, along);
    // sin of five degrees, the thigh's share of ten.
    const float length = glm::length(bend);
    if (length >= 0.087f * thighLength) return glm::vec3(0.0f);
    return length > 0.0f && bend.z > 0.5f * length ? glm::vec3(0.0f) : glm::vec3(0.0f, 0.0f, 1.0f);
}

// The steepest ground a foot stands on: 60 degrees from level.
constexpr float kFlatEnough = 0.5f;

void placeFeet(entt::registry& registry, entt::entity entity, const glm::mat4& world, const glm::mat3& toModel, const Skeleton& skeleton,
               std::vector<JointPose>& pose, FootIKComponent& feet) {
    const float weight = std::min(feet.weight, 1.0f);
    if (!(weight > 0.0f)) return;
    const float maxStep = std::max(feet.maxStep, 0.0f);
    const float maxDrop = std::max(feet.maxDrop, 0.0f);

    QueryFilter filter;
    filter.layerMask = feet.layerMask;
    // A thing the ray begins inside is higher than a step, so it is no step: the foot goes by what is under it.
    filter.hitFromInside = false;

    struct Leg {
        int end{-1};
        glm::vec3 foot{0.0f};
        float offset{0.0f};   // world metres up
    };
    const entt::entity character = characterOf(registry, entity);
    std::vector<Leg> legs;
    std::vector<PhysicsSystem::RayHit> hits;
    for (std::size_t i = 0; i < feet.feet.size() && i < kMaxIKFeet; ++i) {
        Leg leg;
        leg.end = jointNamed(skeleton, feet.feet[i]);
        if (leg.end < 0) {
            warnOnce(feet.warned, "Foot IK names a joint the rig does not have: '" + feet.feet[i] + "'.");
            continue;
        }
        leg.foot = placeOf(skeleton, pose, leg.end);
        // Where the floor the clip was made for is under this foot, and what is there.
        const glm::vec3 floor = glm::vec3(world * glm::vec4(leg.foot.x, feet.ground, leg.foot.z, 1.0f));
        hits.clear();
        PhysicsSystem::RaycastAll(registry, floor + glm::vec3(0.0f, maxStep, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), maxStep + maxDrop + 1.0e-3f,
                                  filter, hits);
        for (const PhysicsSystem::RayHit& hit : hits) {
            if (hit.normal.y < kFlatEnough || partOf(registry, hit.entity, character)) continue;
            leg.offset = std::clamp(hit.point.y - floor.y, -maxDrop, maxStep) * weight;
            break;
        }
        legs.push_back(leg);
    }

    // The hips go down by as much as the lowest foot, so that it can reach.
    float drop = 0.0f;
    for (const Leg& leg : legs) drop = std::min(drop, leg.offset);
    const int hips = feet.hips.empty() ? -1 : jointNamed(skeleton, feet.hips);
    if (hips < 0 && !feet.hips.empty()) warnOnce(feet.warned, "Foot IK names a joint the rig does not have: '" + feet.hips + "'.");
    const bool lowered = hips >= 0 && drop < -1.0e-5f;
    if (lowered) MoveJoint(skeleton, pose, hips, toModel * glm::vec3(0.0f, drop, 0.0f));

    for (const Leg& leg : legs) {
        // A foot on the clip's floor, under hips that stayed, is left as the clip posed it.
        if (!lowered && std::fabs(leg.offset) <= 1.0e-5f) continue;
        const glm::vec3 pole = glm::dot(feet.pole, feet.pole) > 1.0e-12f ? feet.pole : kneePole(skeleton, pose, leg.end);
        SolveTwoBone(skeleton, pose, leg.end, leg.foot + toModel * glm::vec3(0.0f, leg.offset, 0.0f), pole, 1.0f);
    }
}

// Where an entity is drawn: in the hand it rides, on the socket it rides (with the pose being solved, when that is its holder's), or
// where its transform puts it. Between frames the world matrices are the transform pass's, so a socket has to be asked for.
glm::mat4 drawnWorld(const entt::registry& registry, const AnimationLibrary* library, entt::entity entity,
                     const SocketSystem::LivePose* live) {
    if (library != nullptr) {
        if (const std::optional<glm::mat4> ridden = SocketSystem::SocketedWorld(registry, *library, entity, live)) return *ridden;
    }
    return TransformSystem::CurrentWorldMatrix(registry, entity);
}

void solveChain(entt::registry& registry, const AnimationLibrary* library, const SocketSystem::LivePose& live, const glm::mat4& toModel,
                const Skeleton& skeleton, std::vector<JointPose>& pose, const IKChain& chain, bool& warned) {
    const int joint = jointNamed(skeleton, chain.joint);
    if (joint < 0) {
        warnOnce(warned, "An IK chain names a joint the rig does not have: '" + chain.joint + "'.");
        return;
    }
    glm::vec3 point = chain.point;
    if (chain.target.id != EntityIds::kNone) {
        const entt::entity target = chain.target.Resolve(registry);
        // A target that is gone or switched off is nothing to reach for.
        if (target == entt::null || (Activation::Any(registry) && !Activation::IsActive(registry, target))) return;
        point = glm::vec3(drawnWorld(registry, library, target, &live)[3]);
    }
    const glm::vec3 goal = glm::vec3(toModel * glm::vec4(point, 1.0f));
    switch (chain.type) {
    case IKType::TwoBone: SolveTwoBone(skeleton, pose, joint, goal, chain.pole, std::min(chain.weight, 1.0f)); break;
    case IKType::LookAt: SolveLookAt(skeleton, pose, joint, chain.axis, goal, chain.weight, chain.maxAngleDegrees); break;
    case IKType::Aim: {
        const int tip = jointNamed(skeleton, chain.tip);
        if (tip < 0) {
            warnOnce(warned, "An aim chain names a tip the rig does not have: '" + chain.tip + "'.");
            break;
        }
        SolveAim(skeleton, pose, joint, tip, goal, chain.weight, chain.maxAngleDegrees);
        break;
    }
    }
}

} // namespace

void Apply(entt::registry& registry, entt::entity entity, const Skeleton& skeleton, std::vector<JointPose>& pose,
           const AnimationLibrary* library) {
    const auto* chains = registry.try_get<IKComponent>(entity);
    auto* feet = registry.try_get<FootIKComponent>(entity);
    if (chains == nullptr && feet == nullptr) return;
    // Where the frame draws it: between two ticks the transform holds the picture's pose.
    const glm::mat4 world = drawnWorld(registry, library, entity, nullptr);
    if (!(std::fabs(glm::determinant(glm::mat3(world))) > 1.0e-12f)) return;
    const glm::mat4 toModel = glm::inverse(world);

    if (feet != nullptr) placeFeet(registry, entity, world, glm::mat3(toModel), skeleton, pose, *feet);
    if (chains == nullptr) return;
    bool warned = chains->warned;
    const SocketSystem::LivePose live{entity, &skeleton, &pose};
    for (std::size_t i = 0; i < chains->chains.size() && i < kMaxIKChains; ++i) {
        solveChain(registry, library, live, toModel, skeleton, pose, chains->chains[i], warned);
    }
    if (warned && !chains->warned) registry.get<IKComponent>(entity).warned = true;
}

void MoveJoint(const Skeleton& skeleton, std::vector<JointPose>& pose, int joint, const glm::vec3& offset) {
    if (!known(skeleton, pose, joint) || !finite(offset)) return;
    const glm::mat3 frame(frameOf(skeleton, pose, joint));
    if (!turnable(frame)) return;
    pose[static_cast<std::size_t>(joint)].translation += glm::inverse(frame) * offset;
}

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
    // A turn changes no scale, so what can be turned now can be at every step below.
    if (!turnable(skeleton, pose, upper) || !turnable(skeleton, pose, middle) || !turnable(skeleton, pose, end)) return false;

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

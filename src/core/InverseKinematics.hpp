#pragma once

// INVERSE KINEMATICS (HP6): a hand that holds a rail, a head that looks at a door, a foot that stands on a step. Render side only.
//
// The solvers turn joints of a pose the clip (or graph) made, in the model's space, so that a limb's end reaches a target or a joint points
// at it. They are a picture: the frame path runs them after the joint overrides and before the palette is made, the simulation never sees
// them (a tick's joint queries answer the animated pose), and they are in no state hash. A run with them and a run without are the same run.
//
// THREE KINDS. TwoBone solves a limb of two bones (the end joint, its parent and grandparent) analytically: the end goes to the target, or
// as far towards it as the bones allow, and keeps the orientation the pose gave it; the knee or elbow goes to the side `pole` says, or stays
// on the side the pose had it. LookAt turns one joint so that its own `axis` points at the target; Aim turns one joint so that the line to a
// joint below it (a gun's muzzle) does. Both are clamped to `maxAngleDegrees` from the animated pose.
//
// A scale that is not uniform above a turned joint makes the answer approximate; a mirrored one does not.

#include "core/AnimationSystem.hpp"
#include "core/ComponentFields.hpp"
#include "core/Skeleton.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Supersonic {

class AnimationLibrary;

enum class IKType : std::uint8_t { TwoBone = 0, LookAt = 1, Aim = 2 };

// One chain of an IKComponent.
struct IKChain {
    IKType type{IKType::TwoBone};
    std::string joint;                  // TwoBone: the end of the limb (a hand, a foot). LookAt and Aim: the joint turned.
    std::string tip;                    // Aim: the joint below `joint` that points at the target
    EntityRef target;                   // the entity reached for; none uses `point`
    glm::vec3 point{0.0f};              // a world position, when there is no target
    glm::vec3 pole{0.0f};               // TwoBone: a direction in the model's space the middle joint bends to; zero keeps the pose's bend
    glm::vec3 axis{0.0f, 0.0f, 1.0f};   // LookAt: the joint's local forward
    float weight{1.0f};                 // 0 leaves the pose, 1 reaches
    float maxAngleDegrees{180.0f};      // LookAt and Aim: the most it turns from the pose
};

inline constexpr std::size_t kMaxIKChains = 8;

struct IKComponent {
    std::vector<IKChain> chains;        // solved in order; at most kMaxIKChains are read
    bool warned{false};                 // one line a mistake
};

// Feet on the ground the clip did not know about (core/InverseKinematics.cpp): a ray down from each foot, the hips dropped by the lowest
// and each leg solved, the foot keeping the clip's orientation.
struct FootIKComponent {
    std::string hips;                   // the joint lowered; empty lowers none
    std::vector<std::string> feet;      // the end joints of two-bone legs, at most kMaxIKFeet
    float ground{0.0f};                 // the height, in the model's space, of the floor the clips were made to stand on
    float maxStep{0.3f};                // how far up a foot goes
    float maxDrop{0.3f};                // how far down
    std::uint32_t layerMask{0xFFFFFFFFu};
    float weight{1.0f};
    glm::vec3 pole{0.0f};               // the way the knees bend, model space; zero: the pose's own, and forward (+Z) for a leg a hair past straight
    bool warned{false};                 // one line a mistake
};

inline constexpr std::size_t kMaxIKFeet = 4;

namespace InverseKinematics {

// What the picture does with an entity's IKComponent and FootIKComponent: the feet first, then the chains in order, on its pose in the
// model's space, from where the entity, its targets and the ground are when the frame is drawn. Nothing for an entity with neither.
// The frame path calls it (AnimationSystem::EvaluatePoses); nothing on the tick does. With `library`, a target or an entity that rides a
// bone socket is read where the picture has it, and a socket on the entity being posed from `pose` itself.
void Apply(entt::registry& registry, entt::entity entity, const Skeleton& skeleton, std::vector<JointPose>& pose,
           const AnimationLibrary* library = nullptr);

// Moves `joint` by `offset` in the model's space.
void MoveJoint(const Skeleton& skeleton, std::vector<JointPose>& pose, int joint, const glm::vec3& offset);

// The model-space matrix of a joint of a pose.
glm::mat4 ModelOf(const Skeleton& skeleton, const std::vector<JointPose>& pose, int joint);

// The limb that ends at `end` reaches for `target` (model space). False, and the pose untouched, when the joint has no parent and
// grandparent, a bone has no length, a number is not finite, or the weight is zero.
bool SolveTwoBone(const Skeleton& skeleton, std::vector<JointPose>& pose, int end, const glm::vec3& target, const glm::vec3& pole,
                  float weight);

// `joint` turns so that its local `axis` points at `target`. False, and untouched, when there is nothing to do.
bool SolveLookAt(const Skeleton& skeleton, std::vector<JointPose>& pose, int joint, const glm::vec3& axis, const glm::vec3& target,
                 float weight, float maxAngleDegrees);

// `joint` turns so that the line to `tip`, a joint below it, points at `target`. False, and untouched, when there is nothing to do.
bool SolveAim(const Skeleton& skeleton, std::vector<JointPose>& pose, int joint, int tip, const glm::vec3& target, float weight,
              float maxAngleDegrees);

} // namespace InverseKinematics
} // namespace Supersonic

#pragma once

// Ragdolls (HP8).
//
// A RAGDOLL DEFINITION says which joints of a skeleton get a body, what shape each is, how heavy, and how far its joint may bend. It is
// made from the skeleton's rest pose (Ragdoll::Generate) or read from a JSON file, and it holds no entity state.
//
//     { "Version": 1,
//       "Bones": [ { "Joint": "hips", "Parent": "", "Shape": "Box", "Size": [0.2, 0.25, 0.2], "Offset": [0, 0.075, 0],
//                    "Rotation": [0, 0, 0, 1], "Mass": 9 },
//                  { "Joint": "thigh.L", "Parent": "hips", "Shape": "Capsule", "Radius": 0.08, "Height": 0.43, "Offset": [0, -0.21, 0],
//                    "Rotation": [1, 0, 0, 0], "Mass": 8, "SwingDegrees": 60, "TwistMinDegrees": -30, "TwistMaxDegrees": 30 } ] }
//
// Bones are listed parents first: a bone's "Parent" is the "Joint" of an earlier one, empty for the first alone. Sizes are in model
// units, offsets and rotations are in the JOINT's frame (its rotation in the rest pose, without its scale), and a capsule runs along its
// frame's +Y. "Rotation" is a quaternion, x y z w. "Joint" is the joint's name; where the rig has two joints of that name, or one with none, it is
// "<name>#<joint index>" (Ragdoll::JointKeys), and a plain shared name means the first of them.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Supersonic {

struct Skeleton;

enum class RagdollShape : std::uint8_t { Capsule, Box };

struct RagdollBone {
    std::string joint;
    std::string parent;  // the joint of the bone this one hangs from; empty for the first
    RagdollShape shape{RagdollShape::Capsule};
    float radius{0.05f};         // a capsule's
    float height{0.2f};          // a capsule's, caps included
    glm::vec3 size{0.1f};        // a box's, edge to edge
    glm::vec3 offset{0.0f};      // the shape's centre, from the joint, in the joint's frame
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};  // the shape's frame in the joint's frame
    float mass{1.0f};
    float swingDegrees{60.0f};   // the half angle of the cone, 0 to 180
    float twistMinDegrees{-30.0f};
    float twistMaxDegrees{30.0f};
};

struct RagdollDefinition {
    std::vector<RagdollBone> bones;
};

// The most bones a definition may hold.
inline constexpr std::size_t kMaxRagdollBones = 64;

struct RagdollGenerateOptions {
    // A joint gets a body when a child of it is at least this fraction of the rig's largest extent away.
    float minBoneFraction{0.08f};
    std::size_t maxBones{24};
    float totalMass{70.0f};
    float radiusFraction{0.18f};  // of a segment's length
    float swingDegrees{60.0f};
    float twistDegrees{30.0f};
};

namespace Ragdoll {

// The rotation of a matrix, with its scale and shear taken off (and a mirror made a proper rotation); identity for a matrix with no area.
glm::mat3 RotationOf(const glm::mat4& matrix);

// The model matrices of the rest pose, as the pose pass composes them from each joint's rest translation, rotation and scale.
std::vector<glm::mat4> RestMatrices(const Skeleton& skeleton);

// A definition from the skeleton's rest pose: one bone per joint whose children are far enough (one child: a capsule along the
// segment; several: a box round the joint and its children), masses by volume. A motion root (a parentless joint whose one child branches
// and is nearer its own children than the root) gets none. Empty for a rig with nothing long enough. +, -, *, /
// and sqrt alone, so one rig is one definition on every machine.
// What a definition calls each joint of a rig, in joint order: its name where no other joint has it and it has one, else "<name>#<index>" ("#8" for a joint with no
// name). Every joint has a key of its own, so a rig with two "foot" joints or unnamed ones can be generated, written and ragdolled. A definition written by hand that
// names a shared joint means the first of that name.
std::vector<std::string> JointKeys(const Skeleton& skeleton);

RagdollDefinition Generate(const Skeleton& skeleton, const RagdollGenerateOptions& options = {});

std::string ToJson(const RagdollDefinition& definition);

// The generated definition written to `path`, to be tuned by hand. False, with `error`, and no file made, when there is one already or the rig
// has no bone to make.
bool SaveGenerated(const Skeleton& skeleton, const std::string& path, std::string& error);

// False, with `error` saying what is wrong, and `out` untouched.
bool Parse(const std::string& text, RagdollDefinition& out, std::string& error);

} // namespace Ragdoll

} // namespace Supersonic

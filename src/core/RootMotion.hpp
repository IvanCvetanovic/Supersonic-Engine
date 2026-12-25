#pragma once

// ROOT MOTION (HP6): a clip's root joint moves the character instead of the picture.
//
// A clip that walks carries the walking in its root joint. Played on a character that is moved by the simulation, the clip would slide
// the mesh off its capsule and snap it back at every loop. Root motion takes that movement out of the pose (the clip plays "in place")
// and gives it to the body on the simulation tick, so the body goes exactly where the clip's root went.
//
// EVERYTHING HERE IS SIMULATION ARITHMETIC (HP5): the tick's sampler, DetMath for sine, cosine and arctangent, + - * / and sqrt. The
// same bits on every machine.
//
// THE BAKED CLIP (Track). For one rig, clip and root joint: where the root starts, the motion of one lap, and the yaw at even samples
// over the clip, unwrapped, so that a turn of 270 degrees is 270 and not -90. The value at a time is evaluated exactly (the root and
// its parents are sampled); the table only says which turn it is on.
//
// MOTIONS. M(t) is the rigid motion of the model's space (a turn about +Y, then an offset) that carries the root's place at the clip's
// start to its place at t. The motion of a stretch of the unwrapped clock is M(t0)^-1 * M(d)^laps * M(t1), so a loop's wrap and a clip
// played backwards are one formula.

#include "core/AnimationSystem.hpp"
#include "core/Skeleton.hpp"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Supersonic {
namespace RootMotion {

// A turn about +Y (radians, +Z towards +X), then an offset: x goes to Turned(yaw, x) + offset.
struct Motion {
    float yaw{0.0f};
    glm::vec3 offset{0.0f};
};

glm::vec3 Turned(float yaw, const glm::vec3& v);
glm::vec3 Apply(const Motion& motion, const glm::vec3& point);
// Function composition: Compose(a, b) does b first and then a, as the matrices a * b would.
Motion Compose(const Motion& outer, const Motion& inner);
Motion Inverse(const Motion& motion);

// The yaw samples one second of a clip has, and the most and fewest a table holds.
constexpr int kYawSamplesPerSecond = 120;
constexpr int kMinYawSamples = 2;
constexpr int kMaxYawSamples = 4096;

// The most laps one stretch of the clock composes: a clip far shorter than a tick goes round many times, and past this the rest are
// left out.
constexpr long long kMaxLapsPerStretch = 4096;

struct Track {
    float duration{0.0f};
    std::uint32_t joint{0};
    bool vertical{false};               // the root's height is part of the motion
    bool turn{true};                    // the root's yaw is part of the motion
    glm::vec3 start{0.0f};              // the root's model-space position at the clip's start
    glm::mat3 startBasis{1.0f};         // its orientation there, the columns of length one
    std::vector<float> yaw;             // unwrapped yaw at even samples over the clip; empty when the turn is not part of the motion
    std::vector<std::uint8_t> needed;   // the root and its parents, the joints a sample has to pose
    Motion lap{};                       // M at the clip's end
    bool valid{false};                  // false: no motion (no such joint, or a clip with no length)
};

// The root joint named `name`, or with an empty name the first joint that has no parent; -1 for a name no joint has.
int RootJoint(const Skeleton& skeleton, const std::string& name);

Track Bake(const Skeleton& skeleton, const AnimationClip& clip, std::uint32_t joint, bool vertical, bool turn);

// M(time), for a time on the clip (clamped to [0, duration]).
Motion At(const Skeleton& skeleton, const AnimationClip& clip, const Track& track, float time);

// The motion of the stretch of the unwrapped clock from `from` to `to` (seconds), counted in laps for a looping clip and clamped to
// the clip for one that plays once.
Motion Between(const Skeleton& skeleton, const AnimationClip& clip, const Track& track, double from, double to, bool loop);

// Takes `motion` out of a pose's root joint (the joint's local pose becomes motion^-1 of it in the model's space), so that a body that
// has moved by `motion` puts the character where the clip did. A non-uniform scale above the joint is not taken out exactly.
void Strip(const Skeleton& skeleton, const Track& track, const Motion& motion, std::vector<JointPose>& pose);

} // namespace RootMotion
} // namespace Supersonic

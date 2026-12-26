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
// WHO IS MOVED. RootMotionComponent sits on the entity whose animator plays the clip (simulated, HP5). It reads the clip, or with
// `fromGraph` the graph (HP13) that drives the animator: each clip the graph samples over the stretch of its own clock that the step moved
// it, mixed as the pose is (a blend space's samples, a cross-fade, an override layer that reaches the root joint; an additive layer gives
// none). The body moved is `body`, else the hierarchy parent, else the entity itself: a capsule character with the model as a child
// is the usual shape, and the body's motion is exact for a model offset, turned or scaled under it. A character body
// (CharacterControllerComponent) is moved by CharacterController::Move, with a built-in gravity, so walls stop it and it falls off a
// ledge; any other body has its transform written. A body another system places is left to it, the clip still posed in place: the
// precedence is PathFollowerComponent (with a path), then NavAgentComponent, then root motion.
//
// MOTIONS. M(t) is the rigid motion of the model's space (a turn about +Y, then an offset) that carries the root's place at the clip's
// start to its place at t. The motion of a stretch of the unwrapped clock is M(t0)^-1 * M(d)^laps * M(t1), so a loop's wrap and a clip
// played backwards are one formula.

#include "core/AnimationLibrary.hpp"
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
    std::vector<float> yaw;             // unwrapped yaw at even samples over the clip, held while the root is tipped more than 60
                                        // degrees from where it started; empty when the turn is not part of the motion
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

struct RootMotionComponent {
    // Authored (scene data).
    std::string joint;          // the root joint's name; empty is the rig's first joint with no parent
    EntityRef body;             // who is moved; none is the hierarchy parent, else this entity
    bool turn{true};            // the clip's yaw turns the body
    bool vertical{false};       // the clip's height moves the body; false leaves it in the pose
                                // (on a character body it ADDS to the gravity below: a climb or a scripted jump wants useGravity off)
    bool apply{true};           // false: the tick only answers `motion` and `turned`, and the game moves the body
    bool useGravity{true};      // a character body falls
    bool fromGraph{false};      // the animator's graph (HP13) gives the motion; false: a graph-driven animator gives none

    // Running: state (hashed and checkpointed).
    float verticalSpeed{0.0f};  // along the controller's up, m/s; the gravity's, and a game writes it to jump
    // The velocity root motion last gave the body and has not yet taken back (zero: none). When a tick moves the body no further - a
    // clip ends, the animator stops, `apply` goes off, the entity is switched off - the velocity goes to zero, unless somebody has
    // written another since: a kinematic body's velocity is what the solver drags whatever stands on it with.
    glm::vec3 givenVelocity{0.0f};

    // The last tick's answers, for a script or a layer to read: the world displacement asked of the body and the turn (radians).
    glm::vec3 motion{0.0f};
    float turned{0.0f};

    bool warned{false};         // one line a mistake
};

class RootMotionSystem {
public:
    // One tick the world advances, after SimAnimationSystem::Tick: the bodies move by their clips' root motion, in the order of their
    // stable ids. A registry with no RootMotionComponent is not touched.
    static void Tick(entt::registry& registry, float tickSeconds);

    // A tick the world does not advance: the last tick's answers are cleared.
    static void Hold(entt::registry& registry);

    // The pose in place, for an entity that has a RootMotionComponent and a simulated animator posed by `clip` (its own, or with `fromGraph`
    // one of its graph's); nothing for any other.
    // A sample that leaves out the root joint leaves out every joint under it, so a sparse one needs no more joints than it asked for.
    static void PoseInPlace(entt::registry& registry, const AnimationLibrary& library, entt::entity entity, std::uint32_t skeletonID,
                            const AnimationClip& clip, float time, std::vector<JointPose>& pose);
};

} // namespace Supersonic

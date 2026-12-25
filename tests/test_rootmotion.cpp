// HP6: root motion (core/RootMotion.hpp).
//
// The arithmetic is checked against answers worked out here: a walk's metres per lap, a turn's degrees, a square walked in four laps,
// and the identity that says the body and the pose in place put the root where the clip did.

#include "TestHarness.hpp"

#include "core/AnimationSystem.hpp"
#include "core/RootMotion.hpp"
#include "core/Skeleton.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace Supersonic;
namespace rm = Supersonic::RootMotion;

namespace {

constexpr double kPi = 3.14159265358979323846;

// ---- rigs and clips ---------------------------------------------------------------------------------------------------------------

// Two joints: the root at the origin and the hips above it. `preTransform` stands for the armature node an exporter puts above the root.
Skeleton walker(const glm::mat4& preTransform = glm::mat4(1.0f)) {
    Skeleton skeleton;
    skeleton.joints.resize(2);
    skeleton.joints[0].name = "root";
    skeleton.joints[0].preTransform = preTransform;
    skeleton.joints[1].name = "hips";
    skeleton.joints[1].parent = 0;
    skeleton.joints[1].restTranslation = glm::vec3(0.0f, 1.0f, 0.0f);
    return skeleton;
}

glm::vec4 stored(const glm::quat& q) { return glm::vec4(q.x, q.y, q.z, q.w); }

glm::quat aboutAxis(double degrees, const glm::vec3& axis) { return glm::angleAxis(static_cast<float>(degrees * kPi / 180.0), axis); }

AnimChannel channel(int joint, AnimPath path, std::vector<float> times, std::vector<glm::vec4> values,
                    AnimInterpolation interpolation = AnimInterpolation::Linear) {
    AnimChannel out;
    out.joint = joint;
    out.path = path;
    out.interpolation = interpolation;
    out.times = std::move(times);
    out.values = std::move(values);
    return out;
}

AnimationClip clipOf(const std::string& name, float duration, std::vector<AnimChannel> channels) {
    AnimationClip clip;
    clip.name = name;
    clip.duration = duration;
    clip.channels = std::move(channels);
    return clip;
}

// Two metres along +Z in one second.
AnimationClip walkClip() {
    return clipOf("Walk", 1.0f, {channel(0, AnimPath::Translation, {0.0f, 1.0f}, {glm::vec4(0.0f), glm::vec4(0.0f, 0.0f, 2.0f, 0.0f)})});
}

// A turn about `axis` to `degrees`, in three steps (each under a right angle, so the chord is the short way).
AnimationClip spinClip(const std::string& name, double degrees, const glm::vec3& axis) {
    const float third = 1.0f / 3.0f;
    return clipOf(name, 1.0f, {channel(0, AnimPath::Rotation, {0.0f, third, 2.0f * third, 1.0f},
                                       {stored(aboutAxis(0.0, axis)), stored(aboutAxis(degrees / 3.0, axis)),
                                        stored(aboutAxis(degrees * 2.0 / 3.0, axis)), stored(aboutAxis(degrees, axis))})});
}

// One metre forwards and a quarter turn: four laps are a square.
AnimationClip cornerClip() {
    AnimationClip clip = spinClip("Corner", 90.0, glm::vec3(0.0f, 1.0f, 0.0f));
    clip.channels.push_back(channel(0, AnimPath::Translation, {0.0f, 1.0f}, {glm::vec4(0.0f), glm::vec4(0.0f, 0.0f, 1.0f, 0.0f)}));
    return clip;
}

// Up half a metre and down again on the way.
AnimationClip hopClip() {
    return clipOf("Hop", 1.0f, {channel(0, AnimPath::Translation, {0.0f, 0.5f, 1.0f},
                                        {glm::vec4(0.0f), glm::vec4(0.0f, 0.5f, 1.0f, 0.0f), glm::vec4(0.0f, 0.0f, 2.0f, 0.0f)})});
}

// ---- helpers ----------------------------------------------------------------------------------------------------------------------

glm::mat4 rootGlobal(const Skeleton& skeleton, const std::vector<JointPose>& pose) {
    return skeleton.joints[0].preTransform * AnimationSystem::LocalFromPose(pose[0]);
}

glm::mat4 matrixOf(const rm::Motion& motion) {
    return glm::translate(glm::mat4(1.0f), motion.offset) *
           glm::mat4_cast(glm::angleAxis(motion.yaw, glm::vec3(0.0f, 1.0f, 0.0f)));
}

double largestDifference(const glm::mat4& a, const glm::mat4& b) {
    double worst = 0.0;
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) worst = std::max(worst, static_cast<double>(std::fabs(a[c][r] - b[c][r])));
    }
    return worst;
}

bool close(const glm::vec3& a, const glm::vec3& b, float eps = 1.0e-4f) { return glm::length(a - b) <= eps; }

// The motion of every tick composed: where a body that started at the identity has got to.
rm::Motion walked(const Skeleton& skeleton, const AnimationClip& clip, const rm::Track& track, double step, int steps, bool loop = true) {
    rm::Motion body;
    for (int i = 0; i < steps; ++i) {
        body = rm::Compose(body, rm::Between(skeleton, clip, track, step * i, step * (i + 1), loop));
    }
    return body;
}

// ---- the algebra ------------------------------------------------------------------------------------------------------------------

void testMotionsCompose() {
    CHECK(close(rm::Turned(static_cast<float>(kPi / 2.0), glm::vec3(0.0f, 0.0f, 1.0f)), glm::vec3(1.0f, 0.0f, 0.0f)));
    CHECK(close(rm::Turned(static_cast<float>(kPi / 2.0), glm::vec3(1.0f, 2.0f, 0.0f)), glm::vec3(0.0f, 2.0f, -1.0f)));

    const rm::Motion a{0.7f, glm::vec3(1.0f, -2.0f, 3.0f)};
    const rm::Motion b{-1.9f, glm::vec3(0.5f, 0.25f, -4.0f)};
    const glm::vec3 x(2.0f, 1.0f, -1.0f);
    CHECK(close(rm::Apply(rm::Compose(a, b), x), rm::Apply(a, rm::Apply(b, x))));
    const rm::Motion nothing = rm::Compose(a, rm::Inverse(a));
    CHECK(std::fabs(nothing.yaw) < 1.0e-5f && close(nothing.offset, glm::vec3(0.0f)));
    // As the matrices do, and in that order.
    CHECK(largestDifference(matrixOf(rm::Compose(a, b)), matrixOf(a) * matrixOf(b)) < 1.0e-5);
    CHECK(largestDifference(matrixOf(rm::Compose(a, b)), matrixOf(b) * matrixOf(a)) > 0.1);
}

void testTheRootJointIsNamedOrTheFirstWithNoParent() {
    const Skeleton skeleton = walker();
    CHECK_EQ(rm::RootJoint(skeleton, ""), 0);
    CHECK_EQ(rm::RootJoint(skeleton, "hips"), 1);
    CHECK_EQ(rm::RootJoint(skeleton, "nobody"), -1);
    CHECK_EQ(rm::RootJoint(Skeleton{}, ""), -1);
}

// ---- a walk -----------------------------------------------------------------------------------------------------------------------

void testAWalksMotionIsItsLapsAndTheRest() {
    const Skeleton skeleton = walker();
    const AnimationClip clip = walkClip();
    const rm::Track track = rm::Bake(skeleton, clip, 0, false, true);
    CHECK(track.valid);
    CHECK(close(track.lap.offset, glm::vec3(0.0f, 0.0f, 2.0f)));
    CHECK(close(rm::At(skeleton, clip, track, 0.5f).offset, glm::vec3(0.0f, 0.0f, 1.0f)));

    CHECK(close(rm::Between(skeleton, clip, track, 0.75, 1.25, true).offset, glm::vec3(0.0f, 0.0f, 1.0f)));   // across the wrap
    CHECK(close(rm::Between(skeleton, clip, track, 1.25, 0.75, true).offset, glm::vec3(0.0f, 0.0f, -1.0f)));  // backwards
    CHECK(close(rm::Between(skeleton, clip, track, 0.75, 1.25, false).offset, glm::vec3(0.0f, 0.0f, 0.5f)));  // once: it ends
    CHECK(close(rm::Between(skeleton, clip, track, 0.0, 3.5, true).offset, glm::vec3(0.0f, 0.0f, 7.0f)));
    CHECK(close(rm::Between(skeleton, clip, track, -1.5, 0.0, true).offset, glm::vec3(0.0f, 0.0f, 3.0f)));    // below zero

    const double step = 0.0137;
    const int steps = 400;
    const rm::Motion sum = walked(skeleton, clip, track, step, steps);
    const float expected = static_cast<float>(2.0 * step * steps);
    CHECK_MSG(std::fabs(sum.offset.z - expected) < 2.0e-3f, "sum " + std::to_string(sum.offset.z) + " of " + std::to_string(expected));

    // CONTROL: the clip's clock wraps, so what is there at the two ends alone is short by the laps.
    float naive = 0.0f;
    for (int i = 0; i < steps; ++i) {
        const float t0 = static_cast<float>(std::fmod(step * i, 1.0));
        const float t1 = static_cast<float>(std::fmod(step * (i + 1), 1.0));
        naive += rm::At(skeleton, clip, track, t1).offset.z - rm::At(skeleton, clip, track, t0).offset.z;
    }
    CHECK(std::fabs(naive - expected) > 5.0f);
}

void testAClipThatPlaysOnceStopsAtItsEnd() {
    const Skeleton skeleton = walker();
    const AnimationClip clip = walkClip();
    const rm::Track track = rm::Bake(skeleton, clip, 0, false, true);
    const rm::Motion body = walked(skeleton, clip, track, 0.1, 30, false);
    CHECK(close(body.offset, glm::vec3(0.0f, 0.0f, 2.0f), 1.0e-3f));
}

// ---- turns ------------------------------------------------------------------------------------------------------------------------

void testATurnOfMoreThanHalfARevolutionIsNotAShortOneTheOtherWay() {
    const Skeleton skeleton = walker();
    const AnimationClip clip = spinClip("Spin", 270.0, glm::vec3(0.0f, 1.0f, 0.0f));
    const rm::Track track = rm::Bake(skeleton, clip, 0, false, true);
    CHECK_MSG(std::fabs(track.lap.yaw - 3.0f * static_cast<float>(kPi) / 2.0f) < 1.0e-3f, std::to_string(track.lap.yaw));

    float before = 0.0f;
    bool rising = true;
    for (int i = 1; i <= 100; ++i) {
        const float yaw = rm::At(skeleton, clip, track, static_cast<float>(i) / 100.0f).yaw;
        rising = rising && yaw > before;
        before = yaw;
    }
    CHECK(rising);

    // CONTROL: the heading at the end alone is a quarter turn the other way.
    std::vector<JointPose> pose;
    AnimationSystem::SamplePoseDet(skeleton, clip, 1.0f, pose);
    const glm::vec3 forward = glm::mat3_cast(pose[0].rotation) * glm::vec3(0.0f, 0.0f, 1.0f);
    CHECK(std::atan2(forward.x, forward.z) < -1.5f);

    // Across the wrap and backwards, the whole laps count.
    CHECK(std::fabs(rm::Between(skeleton, clip, track, 0.5, 4.5, true).yaw - 4.0f * track.lap.yaw) < 1.0e-3f);
    CHECK(std::fabs(rm::Between(skeleton, clip, track, 2.0, 1.0, true).yaw + track.lap.yaw) < 1.0e-3f);
}

void testAWalkThatTurnsAQuarterALapGoesRoundASquare() {
    const Skeleton skeleton = walker();
    const AnimationClip clip = cornerClip();
    const rm::Track track = rm::Bake(skeleton, clip, 0, false, true);
    const rm::Motion body = walked(skeleton, clip, track, 1.0 / 30.0, 120);
    CHECK_MSG(glm::length(body.offset) < 1.0e-3f, std::to_string(glm::length(body.offset)));
    CHECK(std::fabs(body.yaw - 2.0f * static_cast<float>(kPi)) < 2.0e-3f);

    // Half way round it is at the far corner of the square, not at the start.
    const rm::Motion half = walked(skeleton, clip, track, 1.0 / 30.0, 60);
    CHECK(glm::length(half.offset) > 0.9f);

    // CONTROL: without the turn the four laps are four metres in a line.
    const rm::Track straight = rm::Bake(skeleton, clip, 0, false, false);
    const rm::Motion line = walked(skeleton, clip, straight, 1.0 / 30.0, 120);
    CHECK(close(line.offset, glm::vec3(0.0f, 0.0f, 4.0f), 1.0e-3f));
    CHECK_EQ(line.yaw, 0.0f);
}

// ---- the pose in place ------------------------------------------------------------------------------------------------------------

// The body's motion applied to the pose in place puts the root where the clip did, lap after lap.
void reconstructs(const std::string& name, const Skeleton& skeleton, const AnimationClip& clip, bool vertical) {
    const rm::Track track = rm::Bake(skeleton, clip, 0, vertical, true);
    CHECK_MSG(track.valid, name);
    double worst = 0.0;
    double worstUnstripped = 0.0;
    double wandered = 0.0;
    for (const double clock : {0.0, 0.2, 0.55, 0.9, 1.0, 1.7, 3.3}) {
        const double lap = std::floor(clock);
        const float time = static_cast<float>(clock - lap);
        const rm::Motion body = rm::Between(skeleton, clip, track, 0.0, clock, true);

        std::vector<JointPose> sampled;
        AnimationSystem::SamplePoseDet(skeleton, clip, time, sampled);
        rm::Motion laps;
        for (int i = 0; i < static_cast<int>(lap); ++i) laps = rm::Compose(laps, track.lap);
        const glm::mat4 original = matrixOf(laps) * rootGlobal(skeleton, sampled);

        std::vector<JointPose> stripped = sampled;
        rm::Strip(skeleton, track, rm::At(skeleton, clip, track, time), stripped);
        const glm::mat4 inPlace = rootGlobal(skeleton, stripped);
        worst = std::max(worst, largestDifference(matrixOf(body) * inPlace, original));
        worstUnstripped = std::max(worstUnstripped, largestDifference(matrixOf(body) * rootGlobal(skeleton, sampled), original));

        // The root stays over its starting point.
        const glm::vec3 where(inPlace[3]);
        wandered = std::max(wandered, static_cast<double>(std::hypot(where.x - track.start.x, where.z - track.start.z)));
    }
    CHECK_MSG(worst < 2.0e-4, name + ": " + std::to_string(worst));
    CHECK_MSG(wandered < 2.0e-4, name + ": " + std::to_string(wandered));
    // CONTROL: without taking the motion out, the root is counted twice.
    CHECK_MSG(worstUnstripped > 0.3, name + ": " + std::to_string(worstUnstripped));
}

void testTheBodyAndThePoseInPlaceAreTheClip() {
    reconstructs("corner", walker(), cornerClip(), false);
    reconstructs("hop, height in the pose", walker(), hopClip(), false);
    reconstructs("hop, height in the motion", walker(), hopClip(), true);

    // A Z-up armature scaled by a half and moved aside: the walk goes along the armature's -Y, which is the model's +Z, and the turn is
    // about the armature's Z, which is the model's up.
    const glm::mat4 armature = glm::translate(glm::mat4(1.0f), glm::vec3(0.3f, 0.0f, -0.2f)) *
                               glm::rotate(glm::mat4(1.0f), static_cast<float>(-kPi / 2.0), glm::vec3(1.0f, 0.0f, 0.0f)) *
                               glm::scale(glm::mat4(1.0f), glm::vec3(0.5f));
    AnimationClip clip = spinClip("Zup", 90.0, glm::vec3(0.0f, 0.0f, 1.0f));
    clip.channels.push_back(channel(0, AnimPath::Translation, {0.0f, 1.0f}, {glm::vec4(0.0f), glm::vec4(0.0f, -4.0f, 0.0f, 0.0f)}));
    const Skeleton skeleton = walker(armature);
    const rm::Track track = rm::Bake(skeleton, clip, 0, false, true);
    CHECK_MSG(close(track.lap.offset - (track.start - rm::Turned(track.lap.yaw, track.start)), glm::vec3(0.0f, 0.0f, 2.0f), 1.0e-3f),
              "the walk is two metres of the model's");
    CHECK(std::fabs(track.lap.yaw - static_cast<float>(kPi / 2.0)) < 1.0e-3f);
    reconstructs("z-up armature", skeleton, clip, false);
}

void testHeightIsLeftInThePoseUnlessAsked() {
    const Skeleton skeleton = walker();
    const AnimationClip clip = hopClip();
    const rm::Track flat = rm::Bake(skeleton, clip, 0, false, true);
    const rm::Track tall = rm::Bake(skeleton, clip, 0, true, true);
    CHECK_EQ(rm::At(skeleton, clip, flat, 0.5f).offset.y, 0.0f);
    CHECK(std::fabs(rm::At(skeleton, clip, tall, 0.5f).offset.y - 0.5f) < 1.0e-5f);

    std::vector<JointPose> pose;
    AnimationSystem::SamplePoseDet(skeleton, clip, 0.5f, pose);
    std::vector<JointPose> other = pose;
    rm::Strip(skeleton, flat, rm::At(skeleton, clip, flat, 0.5f), pose);
    rm::Strip(skeleton, tall, rm::At(skeleton, clip, tall, 0.5f), other);
    CHECK(std::fabs(pose[0].translation.y - 0.5f) < 1.0e-5f);
    CHECK(std::fabs(other[0].translation.y) < 1.0e-5f);
}

void testARootThatDoesNotMoveGivesNothing() {
    const Skeleton skeleton = walker();
    const AnimationClip clip = clipOf("Idle", 1.0f, {channel(1, AnimPath::Translation, {0.0f, 1.0f},
                                                             {glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(0.0f, 1.2f, 0.0f, 0.0f)})});
    const rm::Track track = rm::Bake(skeleton, clip, 0, false, true);
    const rm::Motion body = walked(skeleton, clip, track, 0.1, 25);
    CHECK(glm::length(body.offset) == 0.0f && body.yaw == 0.0f);

    std::vector<JointPose> pose;
    AnimationSystem::SamplePoseDet(skeleton, clip, 0.3f, pose);
    const std::vector<JointPose> before = pose;
    rm::Strip(skeleton, track, rm::At(skeleton, clip, track, 0.3f), pose);
    CHECK(glm::length(pose[0].translation - before[0].translation) < 1.0e-7f);

    // No such joint, or a clip with no length: no track, and no motion.
    CHECK(!rm::Bake(skeleton, clip, 7, false, true).valid);
    AnimationClip empty = clip;
    empty.duration = 0.0f;
    CHECK(!rm::Bake(skeleton, empty, 0, false, true).valid);
    CHECK(glm::length(rm::Between(skeleton, empty, rm::Bake(skeleton, empty, 0, false, true), 0.0, 1.0, true).offset) == 0.0f);
}

void runTests() {
    testMotionsCompose();
    testTheRootJointIsNamedOrTheFirstWithNoParent();
    testAWalksMotionIsItsLapsAndTheRest();
    testAClipThatPlaysOnceStopsAtItsEnd();
    testATurnOfMoreThanHalfARevolutionIsNotAShortOneTheOtherWay();
    testAWalkThatTurnsAQuarterALapGoesRoundASquare();
    testTheBodyAndThePoseInPlaceAreTheClip();
    testHeightIsLeftInThePoseUnlessAsked();
    testARootThatDoesNotMoveGivesNothing();
}

} // namespace

TEST_MAIN("rootmotion", 1)

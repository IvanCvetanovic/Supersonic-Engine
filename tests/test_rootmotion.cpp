// HP6: root motion (core/RootMotion.hpp).
//
// The arithmetic is checked against answers worked out here: a walk's metres per lap, a turn's degrees, a square walked in four laps,
// and the identity that says the body and the pose in place put the root where the clip did.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/AnimationGraphSystem.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/Application.hpp"
#include "core/CharacterController.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/HeadlessRun.hpp"
#include "core/Input.hpp"
#include "core/Json.hpp"
#include "core/LaunchOptions.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/PathFollowerSystem.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/RootMotion.hpp"
#include "core/RuntimeState.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SceneSwitch.hpp"
#include "core/SimAnimator.hpp"
#include "core/SimulationHost.hpp"
#include "core/Skeleton.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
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

// Two and a half metres along +Z in half a second: 5 m/s, and a lap half as long as the walk's.
AnimationClip runClip() {
    return clipOf("Run", 0.5f, {channel(0, AnimPath::Translation, {0.0f, 0.5f}, {glm::vec4(0.0f), glm::vec4(0.0f, 0.0f, 2.5f, 0.0f)})});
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

// A roll or a somersault about an axis a little off level is no turn: a swing-twist yaw of one runs all the way round, most of it in a
// tenth of a second, and the body with it. While the root is tipped more than 60 degrees from where it started the heading is held.
void testARollIsNotATurn() {
    const Skeleton skeleton = walker();
    for (const double offLevel : {0.0, 3.0, 8.0, -3.0}) {
        const glm::vec3 axis = glm::normalize(glm::vec3(std::cos(offLevel * kPi / 180.0), std::sin(offLevel * kPi / 180.0), 0.0));
        std::vector<float> times;
        std::vector<glm::vec4> turns;
        for (int i = 0; i <= 8; ++i) {
            times.push_back(static_cast<float>(i) / 8.0f);
            turns.push_back(stored(aboutAxis(45.0 * i, axis)));
        }
        const AnimationClip roll = clipOf("Roll", 1.0f, {channel(0, AnimPath::Rotation, times, turns)});
        const rm::Track track = rm::Bake(skeleton, roll, 0, false, true);
        double worst = 0.0;
        for (int i = 0; i <= 200; ++i) {
            const float t = static_cast<float>(i) / 200.0f;
            const rm::Motion motion = rm::At(skeleton, roll, track, t);
            worst = std::max(worst, static_cast<double>(std::fabs(motion.yaw)));
            // The pose in place with the motion put back is the clip.
            std::vector<JointPose> pose;
            AnimationSystem::SamplePoseDet(skeleton, roll, t, pose);
            const glm::mat4 clip = rootGlobal(skeleton, pose);
            rm::Strip(skeleton, track, motion, pose);
            CHECK(largestDifference(matrixOf(motion) * rootGlobal(skeleton, pose), clip) < 1.0e-3);
        }
        CHECK_MSG(worst < 30.0 * kPi / 180.0, std::to_string(offLevel) + ": " + std::to_string(worst));
        // A lap ends as it started: nothing turned.
        CHECK_MSG(std::fabs(track.lap.yaw) < 1.0e-3f, std::to_string(track.lap.yaw));
        const rm::Motion three = walked(skeleton, roll, track, 1.0 / 60.0, 180);
        CHECK(std::fabs(three.yaw) < 1.0e-2f);
    }
    // CONTROL: a flat turn of the same clip is a whole turn.
    std::vector<float> times;
    std::vector<glm::vec4> turns;
    for (int i = 0; i <= 8; ++i) {
        times.push_back(static_cast<float>(i) / 8.0f);
        turns.push_back(stored(aboutAxis(45.0 * i, glm::vec3(0.0f, 1.0f, 0.0f))));
    }
    const AnimationClip spin = clipOf("Spin", 1.0f, {channel(0, AnimPath::Rotation, times, turns)});
    CHECK(std::fabs(rm::Bake(skeleton, spin, 0, false, true).lap.yaw - static_cast<float>(2.0 * kPi)) < 1.0e-3f);
}

// ---- the system -------------------------------------------------------------------------------------------------------------------

constexpr float kTick = 1.0f / 60.0f;

// An idle that moves only the hips, and a walk that goes up as it goes.
AnimationClip idleClip() {
    return clipOf("Idle", 1.0f, {channel(1, AnimPath::Translation, {0.0f, 1.0f},
                                         {glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(0.0f, 1.1f, 0.0f, 0.0f)})});
}

struct World {
    entt::registry registry;
    std::shared_ptr<AnimationLibrary> library{std::make_shared<AnimationLibrary>()};
    World() {
        library->Insert("walker", walker(), {walkClip(), cornerClip(), idleClip(), runClip()});
        registry.ctx().insert_or_assign<AnimationLibrary*>(library.get());
        EntityIds::Attach(registry);
    }
    void tick() {
        SimAnimationSystem::Tick(registry, kTick);
        RootMotionSystem::Tick(registry, kTick);
    }
    void run(int ticks) {
        for (int i = 0; i < ticks; ++i) tick();
    }
    const glm::vec3& position(entt::entity e) { return registry.get<TransformComponent>(e).position; }
    RootMotionComponent& motion(entt::entity e) { return registry.get<RootMotionComponent>(e); }
};

entt::entity place(World& world, const glm::vec3& position, const glm::vec3& rotation = glm::vec3(0.0f),
                   const glm::vec3& scale = glm::vec3(1.0f)) {
    const entt::entity entity = world.registry.create();
    auto& transform = world.registry.emplace<TransformComponent>(entity);
    transform.position = position;
    transform.rotation = rotation;
    transform.scale = scale;
    return entity;
}

void give(World& world, entt::entity entity, const std::string& clip = "Walk", bool simulated = true) {
    world.registry.emplace<MeshComponent>(entity).filePath = "walker";
    auto& animator = world.registry.emplace<AnimatorComponent>(entity);
    animator.clipName = clip;
    animator.simulated = simulated;
    world.registry.emplace<RootMotionComponent>(entity);
}

entt::entity actor(World& world, const glm::vec3& position, const std::string& clip = "Walk",
                   const glm::vec3& rotation = glm::vec3(0.0f)) {
    const entt::entity entity = place(world, position, rotation);
    give(world, entity, clip);
    return entity;
}

// A character body (a capsule of radius 0.4, 1.8 tall) with a model as its child at its feet.
struct Hero {
    entt::entity body{entt::null};
    entt::entity model{entt::null};
};

Hero hero(World& world, const glm::vec3& position, const std::string& clip = "Walk", const glm::vec3& modelRotation = glm::vec3(0.0f),
          float modelScale = 1.0f) {
    Hero out;
    out.body = place(world, position);
    world.registry.emplace<RigidBodyComponent>(out.body).isKinematic = true;
    auto& capsule = world.registry.emplace<CapsuleColliderComponent>(out.body);
    capsule.radius = 0.4f;
    capsule.height = 1.8f;
    world.registry.emplace<CharacterControllerComponent>(out.body);
    out.model = place(world, glm::vec3(0.0f, -0.9f, 0.0f), modelRotation, glm::vec3(modelScale));
    world.registry.emplace<HierarchyComponent>(out.model).parent = out.body;
    give(world, out.model, clip);
    return out;
}

void slab(World& world, const glm::vec3& centre, const glm::vec3& size) {
    const entt::entity entity = place(world, centre);
    world.registry.emplace<BoxColliderComponent>(entity).size = size;
}

bool grounded(World& world, entt::entity body) { return world.registry.get<CharacterControllerComponent>(body).state.grounded; }

void testABodyWithNoControllerFollowsItsClip() {
    World world;
    const entt::entity a = actor(world, glm::vec3(1.0f, 2.0f, 3.0f), "Walk", glm::vec3(0.0f, static_cast<float>(kPi / 2.0), 0.0f));
    world.tick();
    CHECK(close(world.motion(a).motion, glm::vec3(2.0f * kTick, 0.0f, 0.0f), 1.0e-5f));
    world.run(89);
    // Model +Z is world +X at a yaw of 90 degrees: a second and a half at 2 m/s.
    CHECK_MSG(close(world.position(a), glm::vec3(4.0f, 2.0f, 3.0f), 2.0e-3f), std::to_string(world.position(a).x));
    CHECK_EQ(world.registry.get<TransformComponent>(a).rotation.y, static_cast<float>(kPi / 2.0));

    // Held: the answers are cleared and nothing moves.
    const glm::vec3 where = world.position(a);
    SimAnimationSystem::Hold(world.registry);
    RootMotionSystem::Hold(world.registry);
    CHECK(world.motion(a).motion == glm::vec3(0.0f));
    CHECK(world.position(a) == where);

    // Paused and switched off: no motion.
    world.registry.get<AnimatorComponent>(a).playing = false;
    world.run(5);
    CHECK(world.position(a) == where);
    world.registry.get<AnimatorComponent>(a).playing = true;
    Activation::SetActive(world.registry, a, false);
    world.run(5);
    CHECK(world.position(a) == where);
    Activation::SetActive(world.registry, a, true);
    world.run(5);
    CHECK(!(world.position(a) == where));
}

// The model under a body it does not sit at the middle of: offset, turned, scaled, and mirrored. After every tick the root of the pose
// in place stands where the clip put it in the model's first frame.
void theRootGoesWhereTheClipDid(const glm::vec3& scale, const std::string& name) {
    World world;
    const entt::entity body = place(world, glm::vec3(1.0f, 0.9f, 2.0f), glm::vec3(0.0f, 0.4f, 0.0f));
    const entt::entity model = place(world, glm::vec3(0.5f, -0.9f, 0.25f), glm::vec3(0.0f, 2.0f, 0.0f), scale);
    world.registry.emplace<HierarchyComponent>(model).parent = body;
    give(world, model, "Corner");

    const glm::mat4 first = TransformSystem::CurrentWorldMatrix(world.registry, model);
    const Skeleton skeleton = walker();
    const AnimationClip clip = cornerClip();
    const rm::Track track = rm::Bake(skeleton, clip, 0, false, true);
    double worst = 0.0;
    for (int tick = 1; tick <= 150; ++tick) {
        world.tick();
        const float time = world.registry.get<AnimatorComponent>(model).time;
        const int laps = static_cast<int>(std::lround(static_cast<double>(tick) * kTick - time));
        rm::Motion lapped;
        for (int i = 0; i < laps; ++i) lapped = rm::Compose(lapped, track.lap);
        std::vector<JointPose> sampled;
        AnimationSystem::SamplePoseDet(skeleton, clip, time, sampled);
        const glm::mat4 expected = first * matrixOf(lapped) * rootGlobal(skeleton, sampled);
        const std::optional<glm::mat4> drawn = SimAnimationSystem::JointWorld(world.registry, model, "root");
        CHECK(drawn.has_value());
        if (!drawn) return;
        worst = std::max(worst, largestDifference(*drawn, expected));
    }
    CHECK_MSG(worst < 3.0e-3, name + ": " + std::to_string(worst));
}

void testTheRootGoesWhereTheClipDidUnderAnyBody() {
    theRootGoesWhereTheClipDid(glm::vec3(0.5f), "offset, turned, scaled");
    theRootGoesWhereTheClipDid(glm::vec3(-0.5f, 0.5f, 0.5f), "mirrored");
}

void testACharacterWalksItsClipAndWallsStopIt() {
    World world;
    slab(world, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
    // The model faces -Z at half size, so the clip's 2 m/s along its +Z is 1 m/s of the world's -Z.
    const Hero h = hero(world, glm::vec3(0.0f, 0.93f, 0.0f), "Walk", glm::vec3(0.0f, static_cast<float>(kPi), 0.0f), 0.5f);
    world.run(60);
    CHECK_MSG(std::fabs(world.position(h.body).z + 1.0f) < 0.02f, std::to_string(world.position(h.body).z));
    CHECK(std::fabs(world.position(h.body).x) < 1.0e-3f);
    CHECK(std::fabs(world.position(h.body).y - 0.92f) < 0.04f);
    CHECK(grounded(world, h.body));
    CHECK_EQ(world.motion(h.model).verticalSpeed, 0.0f);

    World walled;
    slab(walled, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
    slab(walled, glm::vec3(0.0f, 1.0f, -1.0f), glm::vec3(4.0f, 2.0f, 0.4f));
    const Hero stopped = hero(walled, glm::vec3(0.0f, 0.93f, 0.0f), "Walk", glm::vec3(0.0f, static_cast<float>(kPi), 0.0f), 0.5f);
    walled.run(120);
    CHECK_MSG(walled.position(stopped.body).z > -0.45f, std::to_string(walled.position(stopped.body).z));
    CHECK(walled.position(stopped.body).z < -0.2f);
}

void testACharacterFallsOffALedgeAndJumps() {
    World world;
    slab(world, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(4.0f, 1.0f, 2.0f));   // ends at z = 1
    slab(world, glm::vec3(0.0f, -3.5f, 4.0f), glm::vec3(8.0f, 1.0f, 8.0f));    // a floor 3 m down
    const Hero h = hero(world, glm::vec3(0.0f, 0.93f, 0.0f));
    world.run(60);
    CHECK_MSG(world.position(h.body).y < 0.5f, std::to_string(world.position(h.body).y));
    CHECK(world.motion(h.model).verticalSpeed < -1.0f);
    world.run(90);
    CHECK(grounded(world, h.body));
    CHECK_EQ(world.motion(h.model).verticalSpeed, 0.0f);
    CHECK_MSG(std::fabs(world.position(h.body).y + 2.08f) < 0.05f, std::to_string(world.position(h.body).y));

    // CONTROL: without gravity it walks out over the edge at the same height.
    World level;
    slab(level, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(4.0f, 1.0f, 2.0f));
    const Hero flat = hero(level, glm::vec3(0.0f, 0.93f, 0.0f));
    level.motion(flat.model).useGravity = false;
    level.run(90);
    CHECK(std::fabs(level.position(flat.body).y - 0.93f) < 0.05f);
    CHECK(level.position(flat.body).z > 2.5f);

    // A jump is the game's to start: it writes the vertical speed.
    World ground;
    slab(ground, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
    const Hero j = hero(ground, glm::vec3(0.0f, 0.93f, 0.0f), "Idle");
    ground.run(10);
    ground.motion(j.model).verticalSpeed = 4.0f;
    float highest = 0.0f;
    for (int i = 0; i < 90; ++i) {
        ground.tick();
        highest = std::max(highest, ground.position(j.body).y);
    }
    CHECK_MSG(highest > 1.6f, std::to_string(highest));
    CHECK(grounded(ground, j.body));
    CHECK_EQ(ground.motion(j.model).verticalSpeed, 0.0f);
    CHECK(std::fabs(ground.position(j.body).y - 0.92f) < 0.04f);
}

void testTheCrossFadeBlendsTheTwoMotions() {
    World world;
    const entt::entity a = actor(world, glm::vec3(0.0f), "Walk");
    world.run(10);
    auto& animator = world.registry.get<AnimatorComponent>(a);
    animator.blendDuration = 0.1f;
    animator.clipName = "Idle";
    bool fading = false;
    double worst = 0.0;
    for (int i = 0; i < 10; ++i) {
        world.tick();
        const AnimatorComponent& now = world.registry.get<AnimatorComponent>(a);
        const float weight = now.blendRemaining > 0.0f ? 1.0f - now.blendRemaining / now.blendTotal : 1.0f;
        fading = fading || (now.blendRemaining > 0.0f && weight > 0.1f && weight < 0.9f);
        worst = std::max(worst, static_cast<double>(std::fabs(world.motion(a).motion.z - (1.0f - weight) * 2.0f * kTick)));
    }
    CHECK(fading);
    CHECK_MSG(worst < 1.0e-5, std::to_string(worst));
}

void testThePictureAndTheTickPoseTheSameRoot() {
    World world;
    const entt::entity a = actor(world, glm::vec3(0.0f), "Corner");
    const std::uint32_t id = world.library->Acquire("walker");
    world.registry.emplace<SkinnedMeshComponent>(a).skeletonID = id;
    world.run(40);
    AnimationSystem::EvaluatePoses(world.registry, *world.library);
    const std::uint32_t joints[2] = {0, 1};
    glm::mat4 asked[2];
    CHECK_EQ(SimAnimationSystem::JointModelMatrices(world.registry, a, joints, 2, asked), static_cast<std::size_t>(2));
    const auto& drawn = world.registry.get<SkinnedMeshComponent>(a).jointMatrices;
    CHECK_EQ(drawn.size(), static_cast<std::size_t>(2));
    CHECK(drawn.size() == 2 && std::memcmp(drawn.data(), asked, sizeof asked) == 0);
    // In place: the root stays where the clip started.
    CHECK(std::hypot(asked[0][3].x, asked[0][3].z) < 1.0e-4f);
    // CONTROL: with no root motion the same pose carries the walk.
    world.registry.remove<RootMotionComponent>(a);
    AnimationSystem::EvaluatePoses(world.registry, *world.library);
    CHECK(std::hypot(world.registry.get<SkinnedMeshComponent>(a).jointMatrices[0][3].x,
                     world.registry.get<SkinnedMeshComponent>(a).jointMatrices[0][3].z) > 0.3f);

    // Only the asked joint: the root above it is sampled with it and taken out.
    World other;
    const entt::entity b = actor(other, glm::vec3(0.0f), "Walk");
    other.run(30);
    const std::uint32_t hips = 1;
    glm::mat4 one(1.0f);
    CHECK_EQ(SimAnimationSystem::JointModelMatrices(other.registry, b, &hips, 1, &one), static_cast<std::size_t>(1));
    CHECK(std::fabs(one[3].z) < 1.0e-4f);
    CHECK(std::fabs(one[3].y - 1.0f) < 1.0e-4f);
}

void testWhatIsLeftAlone() {
    World world;
    const entt::entity framed = place(world, glm::vec3(0.0f));
    give(world, framed, "Walk", false);
    const entt::entity graphed = actor(world, glm::vec3(5.0f, 0.0f, 0.0f), "Walk");
    world.registry.emplace<AnimationGraphComponent>(graphed).graphPath = "no/such.animgraph";
    const entt::entity answered = actor(world, glm::vec3(10.0f, 0.0f, 0.0f), "Walk");
    world.motion(answered).apply = false;
    world.run(30);
    CHECK(world.position(framed) == glm::vec3(0.0f));
    CHECK(world.motion(framed).motion == glm::vec3(0.0f));
    CHECK(world.motion(framed).warned);
    CHECK(world.position(graphed) == glm::vec3(5.0f, 0.0f, 0.0f));
    CHECK(world.motion(graphed).warned);
    CHECK(world.position(answered) == glm::vec3(10.0f, 0.0f, 0.0f));
    CHECK(close(world.motion(answered).motion, glm::vec3(0.0f, 0.0f, 2.0f * kTick), 1.0e-5f));
    CHECK(!world.motion(answered).warned);

    // A registry with none is not given any storage by the system.
    entt::registry empty;
    RootMotionSystem::Tick(empty, kTick);
    CHECK(empty.storage<RootMotionComponent>().empty());
}

void testTheBodyMovedIsTheOneNamedOrTheParent() {
    World world;
    const entt::entity other = place(world, glm::vec3(0.0f, 0.0f, 0.0f));
    const entt::entity named = actor(world, glm::vec3(3.0f, 0.0f, 0.0f), "Walk");
    world.motion(named).body.id = EntityIds::Assign(world.registry, other);
    world.run(30);
    CHECK(world.position(named) == glm::vec3(3.0f, 0.0f, 0.0f));
    CHECK(close(world.position(other), glm::vec3(0.0f, 0.0f, 1.0f), 1.0e-3f));

    // Under a turned parent that is moved in the world by the motion, its own position in the parent's frame.
    World parented;
    const entt::entity root = place(parented, glm::vec3(0.0f), glm::vec3(0.0f, static_cast<float>(kPi / 2.0), 0.0f), glm::vec3(2.0f));
    const entt::entity moved = place(parented, glm::vec3(1.0f, 0.0f, 0.0f));
    parented.registry.emplace<HierarchyComponent>(moved).parent = root;
    const entt::entity model = actor(parented, glm::vec3(0.0f), "Walk");
    parented.registry.emplace<HierarchyComponent>(model).parent = moved;
    const glm::vec3 start = glm::vec3(TransformSystem::CurrentWorldMatrix(parented.registry, moved)[3]);
    parented.run(30);
    const glm::vec3 end = glm::vec3(TransformSystem::CurrentWorldMatrix(parented.registry, moved)[3]);
    // The model is under the body, under a root turned a quarter and doubled: a metre of the clip is two of the world's +X.
    CHECK_MSG(close(end - start, glm::vec3(2.0f, 0.0f, 0.0f), 2.0e-3f), std::to_string((end - start).x));
}

void testAKinematicBodyCarriesItsVelocityAndADynamicOneIsNotMoved() {
    World world;
    const entt::entity kinematic = actor(world, glm::vec3(0.0f), "Walk");
    world.registry.emplace<RigidBodyComponent>(kinematic).isKinematic = true;
    const entt::entity dynamic = actor(world, glm::vec3(5.0f, 0.0f, 0.0f), "Walk");
    world.registry.emplace<RigidBodyComponent>(dynamic);
    world.run(3);
    CHECK(std::fabs(world.position(kinematic).z - 3.0f * 2.0f * kTick) < 1.0e-5f);
    CHECK(close(world.registry.get<RigidBodyComponent>(kinematic).velocity, glm::vec3(0.0f, 0.0f, 2.0f), 1.0e-3f));
    CHECK(world.position(dynamic) == glm::vec3(5.0f, 0.0f, 0.0f));
    CHECK(world.motion(dynamic).warned);
}

// A body that root motion stops moving stops: the velocity it was given is taken back, so that nothing standing on it goes on being
// carried. A velocity somebody else wrote is not root motion's to take back.
void testAStoppedKinematicBodyStops() {
    const auto platformOf = [](World& world) {
        const entt::entity platform = actor(world, glm::vec3(0.0f), "Walk");
        world.registry.emplace<RigidBodyComponent>(platform).isKinematic = true;
        return platform;
    };
    const auto velocity = [](World& world, entt::entity e) { return world.registry.get<RigidBodyComponent>(e).velocity; };
    const auto walking = [&](World& world, entt::entity e) {
        world.run(30);
        CHECK(close(velocity(world, e), glm::vec3(0.0f, 0.0f, 2.0f), 1.0e-3f));
    };
    {   // A clip that plays once ends.
        World world;
        const entt::entity a = platformOf(world);
        world.registry.get<AnimatorComponent>(a).loop = false;
        walking(world, a);
        world.run(60);
        CHECK_MSG(velocity(world, a) == glm::vec3(0.0f), std::to_string(velocity(world, a).z));
        CHECK(std::fabs(world.position(a).z - 2.0f) < 1.0e-2f);
    }
    {   // Paused, speed 0, another clip with no root motion (no blend), answered only, switched off.
        const std::function<void(World&, entt::entity)> stops[] = {
            [](World& w, entt::entity e) { w.registry.get<AnimatorComponent>(e).playing = false; },
            [](World& w, entt::entity e) { w.registry.get<AnimatorComponent>(e).speed = 0.0f; },
            [](World& w, entt::entity e) {
                w.registry.get<AnimatorComponent>(e).blendDuration = 0.0f;
                w.registry.get<AnimatorComponent>(e).clipName = "Idle";
            },
            [](World& w, entt::entity e) { w.motion(e).apply = false; },
            [](World& w, entt::entity e) { Activation::SetActive(w.registry, e, false); },
        };
        int which = 0;
        for (const auto& stop : stops) {
            World world;
            const entt::entity a = platformOf(world);
            walking(world, a);
            stop(world, a);
            world.run(3);
            CHECK_MSG(velocity(world, a) == glm::vec3(0.0f), std::to_string(which) + ": " + std::to_string(velocity(world, a).z));
            ++which;
        }
    }
    {   // A cross-fade into the idle clip leaves nothing behind when it ends.
        World world;
        const entt::entity a = platformOf(world);
        walking(world, a);
        world.registry.get<AnimatorComponent>(a).blendDuration = 0.25f;
        world.registry.get<AnimatorComponent>(a).clipName = "Idle";
        world.run(30);
        CHECK_MSG(glm::length(velocity(world, a)) < 1.0e-5f, std::to_string(velocity(world, a).z));
    }
    {   // A game's own velocity, written after the body stopped or over the walking one as it stops, stays.
        World world;
        const entt::entity a = platformOf(world);
        walking(world, a);
        world.registry.get<AnimatorComponent>(a).playing = false;
        world.run(2);
        world.registry.get<RigidBodyComponent>(a).velocity = glm::vec3(1.0f, 0.0f, 0.0f);
        world.run(3);
        CHECK(velocity(world, a) == glm::vec3(1.0f, 0.0f, 0.0f));
        world.registry.get<AnimatorComponent>(a).playing = true;
        walking(world, a);
        world.registry.get<RigidBodyComponent>(a).velocity = glm::vec3(5.0f, 0.0f, 0.0f);
        world.registry.get<AnimatorComponent>(a).playing = false;
        world.run(3);
        CHECK(velocity(world, a) == glm::vec3(5.0f, 0.0f, 0.0f));
    }
    {   // What stands on it is not carried on: a box on a platform that walks a once-only clip.
        World world;
        const entt::entity platform = platformOf(world);
        world.registry.emplace<BoxColliderComponent>(platform).size = glm::vec3(6.0f, 0.2f, 6.0f);
        world.registry.get<AnimatorComponent>(platform).loop = false;
        const entt::entity box = place(world, glm::vec3(0.0f, 0.62f, 0.0f));
        world.registry.emplace<BoxColliderComponent>(box).size = glm::vec3(1.0f);
        world.registry.emplace<RigidBodyComponent>(box);
        for (int i = 0; i < 240; ++i) {
            PhysicsSystem::Update(world.registry, kTick);
            world.tick();
        }
        CHECK(std::fabs(world.position(platform).z - 2.0f) < 1.0e-2f);
        CHECK_MSG(std::fabs(world.position(box).z - world.position(platform).z) < 0.5f,
                  std::to_string(world.position(box).z) + " against " + std::to_string(world.position(platform).z));
        CHECK(world.position(box).y > 0.4f);
    }
}

// A character body whose animator root motion cannot read - the frame clock, a graph, no animator, a joint the rig has none of - is
// the game's own: not moved, not dropped by the built-in gravity, and its speed not written.
void testACharacterRootMotionDoesNotDriveIsTheGames() {
    const std::function<void(World&, const Hero&)> leaves[] = {
        [](World& w, const Hero& h) { w.registry.get<AnimatorComponent>(h.model).simulated = false; },
        [](World& w, const Hero& h) { w.registry.emplace<AnimationGraphComponent>(h.model).graphPath = "no/such.animgraph"; },
        [](World& w, const Hero& h) { w.registry.remove<AnimatorComponent>(h.model); },
        [](World& w, const Hero& h) { w.motion(h.model).joint = "no such joint"; },
    };
    int which = 0;
    for (const auto& leave : leaves) {
        World world;
        const Hero h = hero(world, glm::vec3(0.0f, 10.0f, 0.0f));
        leave(world, h);
        world.run(60);
        CHECK_MSG(world.position(h.body) == glm::vec3(0.0f, 10.0f, 0.0f),
                  std::to_string(which) + ": " + std::to_string(world.position(h.body).y));
        CHECK_EQ(world.motion(h.model).verticalSpeed, 0.0f);
        ++which;
    }
    // CONTROL: a driven one that only stands still (paused) falls.
    World world;
    const Hero h = hero(world, glm::vec3(0.0f, 10.0f, 0.0f));
    world.registry.get<AnimatorComponent>(h.model).playing = false;
    world.run(60);
    CHECK(world.position(h.body).y < 6.0f);
}

// A path follower with a path, or a NavAgent, holds the body: the precedence is PathFollower, then NavAgent, then root motion. Root
// motion does not move or turn it and drops nothing on it, still says what the clip did, and the clip is still posed in place.
void testAFollowerOrAnAgentHoldsTheBody() {
    const auto followed = [](World& world) {
        PathFollowerSystem::Update(world.registry, kTick);
        world.tick();
    };
    const auto velocity = [](World& world, entt::entity e) { return world.registry.get<RigidBodyComponent>(e).velocity; };
    const auto inPlace = [](World& world, entt::entity e) {
        AnimationSystem::EvaluatePoses(world.registry, *world.library);
        const std::uint32_t hips = 1;
        glm::mat4 one(1.0f);
        CHECK_EQ(SimAnimationSystem::JointModelMatrices(world.registry, e, &hips, 1, &one), static_cast<std::size_t>(1));
        CHECK_MSG(std::fabs(one[3].z) < 1.0e-4f, std::to_string(one[3].z));
    };

    {   // The follower goes along +X at a metre a second, the clip walks +Z at two: the body is the follower's alone.
        World world;
        const entt::entity a = actor(world, glm::vec3(0.0f), "Walk");
        CHECK(PathFollowerSystem::FollowRoute(world.registry, a, {glm::vec3(10.0f, 0.0f, 0.0f)}, 1.0f));
        for (int i = 0; i < 30; ++i) followed(world);
        CHECK_MSG(close(world.position(a), glm::vec3(0.5f, 0.0f, 0.0f), 1.0e-4f),
                  std::to_string(world.position(a).x) + " " + std::to_string(world.position(a).z));
        // What the clip did is still answered, for a game that drives the follower by it.
        CHECK(close(world.motion(a).motion, glm::vec3(0.0f, 0.0f, 2.0f * kTick), 1.0e-5f));
        inPlace(world, a);
    }
    {   // CONTROL: a follower with no path holds nothing.
        World world;
        const entt::entity a = actor(world, glm::vec3(0.0f), "Walk");
        world.registry.emplace<PathFollowerComponent>(a);
        world.run(30);
        CHECK_MSG(close(world.position(a), glm::vec3(0.0f, 0.0f, 1.0f), 1.0e-3f), std::to_string(world.position(a).z));
    }
    {   // A finished follower still holds it, at its end; a route taken away gives it back.
        World world;
        const entt::entity a = actor(world, glm::vec3(0.0f), "Walk");
        CHECK(PathFollowerSystem::FollowRoute(world.registry, a, {glm::vec3(0.1f, 0.0f, 0.0f)}, 1.0f));
        for (int i = 0; i < 30; ++i) followed(world);
        CHECK(world.registry.get<PathFollowerComponent>(a).finished);
        CHECK_MSG(close(world.position(a), glm::vec3(0.1f, 0.0f, 0.0f), 1.0e-5f), std::to_string(world.position(a).z));
        world.registry.get<PathFollowerComponent>(a).route.clear();
        world.tick();
        CHECK(close(world.position(a), glm::vec3(0.1f, 0.0f, 2.0f * kTick), 1.0e-5f));
    }
    {   // A kinematic body's velocity is the follower's, even where it is bit for bit the one root motion gave.
        World world;
        const entt::entity a = actor(world, glm::vec3(0.0f), "Walk");
        world.registry.emplace<RigidBodyComponent>(a).isKinematic = true;
        world.run(3);
        CHECK(PathFollowerSystem::FollowRoute(world.registry, a, {glm::vec3(10.0f, 0.0f, world.position(a).z)}, 1.0f));
        for (int i = 0; i < 3; ++i) followed(world);
        CHECK_MSG(close(velocity(world, a), glm::vec3(1.0f, 0.0f, 0.0f), 1.0e-3f), std::to_string(velocity(world, a).x));
        PathFollowerSystem::Update(world.registry, kTick);
        const glm::vec3 followersOwn = velocity(world, a);
        world.motion(a).givenVelocity = followersOwn;
        world.tick();
        CHECK_MSG(velocity(world, a) == followersOwn, std::to_string(velocity(world, a).x));
    }
    {   // An agent with no order holds a character: not walked, not turned, not dropped, and no fall gathers while it does.
        World world;
        const Hero h = hero(world, glm::vec3(0.0f, 10.0f, 0.0f), "Corner");
        world.registry.emplace<NavAgentComponent>(h.body);
        world.run(60);
        CHECK_MSG(world.position(h.body) == glm::vec3(0.0f, 10.0f, 0.0f), std::to_string(world.position(h.body).y));
        CHECK(world.registry.get<TransformComponent>(h.body).rotation == glm::vec3(0.0f));
        CHECK_EQ(world.motion(h.model).verticalSpeed, 0.0f);
        CHECK(world.motion(h.model).turned != 0.0f);
    }
    {   // With an order the agent moves it exactly as it moves the same character with no root motion on its model.
        World world;
        World plain;
        const Hero h = hero(world, glm::vec3(0.0f, 1.0f, 0.0f), "Corner");
        const Hero p = hero(plain, glm::vec3(0.0f, 1.0f, 0.0f), "Corner");
        plain.registry.remove<RootMotionComponent>(p.model);
        // Named: GCC 15 warns (dangling-reference) on structured bindings over a braced list of temporaries.
        const std::pair<World*, entt::entity> both[] = {{&world, h.body}, {&plain, p.body}};
        for (auto [which, body] : both) {
            which->registry.emplace<NavAgentComponent>(body);
            CHECK(NavAgentSystem::MoveTo(which->registry, body, glm::vec3(3.0f, 1.0f, 0.0f)));
            for (int i = 0; i < 90; ++i) {
                which->tick();
                NavAgentSystem::Update(which->registry, NavAgentWorld{}, kTick);
            }
        }
        CHECK(world.position(h.body).x > 1.0f);
        CHECK(world.position(h.body) == plain.position(p.body));
        CHECK(world.registry.get<TransformComponent>(h.body).rotation == plain.registry.get<TransformComponent>(p.body).rotation);
    }
    {   // A kinematic body an agent takes over stops carrying: the velocity root motion gave is taken back, the agent writes none.
        World world;
        const entt::entity a = actor(world, glm::vec3(0.0f), "Walk");
        world.registry.emplace<RigidBodyComponent>(a).isKinematic = true;
        world.run(3);
        CHECK(close(velocity(world, a), glm::vec3(0.0f, 0.0f, 2.0f), 1.0e-3f));
        world.registry.emplace<NavAgentComponent>(a);
        const glm::vec3 at = world.position(a);
        world.run(5);
        CHECK_MSG(velocity(world, a) == glm::vec3(0.0f), std::to_string(velocity(world, a).z));
        CHECK(world.position(a) == at);
    }
    {   // A character that was falling is taken over with no speed left to fall with when it is let go.
        World world;
        const Hero h = hero(world, glm::vec3(0.0f, 30.0f, 0.0f));
        world.run(30);
        CHECK(world.motion(h.model).verticalSpeed < -1.0f);
        world.registry.emplace<NavAgentComponent>(h.body);
        world.tick();
        CHECK_EQ(world.motion(h.model).verticalSpeed, 0.0f);
        world.registry.remove<NavAgentComponent>(h.body);
        world.tick();
        CHECK(world.motion(h.model).verticalSpeed > -0.2f);
    }
    {   // Both at once: the follower moves it, root motion stays out.
        World world;
        const Hero h = hero(world, glm::vec3(0.0f, 10.0f, 0.0f));
        world.registry.emplace<NavAgentComponent>(h.body);
        CHECK(PathFollowerSystem::FollowRoute(world.registry, h.body, {glm::vec3(10.0f, 10.0f, 0.0f)}, 1.0f));
        for (int i = 0; i < 60; ++i) followed(world);
        CHECK_MSG(close(world.position(h.body), glm::vec3(1.0f, 10.0f, 0.0f), 1.0e-3f),
                  std::to_string(world.position(h.body).x) + " " + std::to_string(world.position(h.body).y));
    }
}

// A kinematic body under a parent goes by the motion alone, before any transform pass has run and however many ticks there are between
// two of them: what moves the parent is not moved into the child a second time.
void testAParentedKinematicBodyIsMovedByItsMotionAlone() {
    // root -> platform (the kinematic body) -> model (the animator): the model's parent is the body by default.
    const auto build = [](World& world, const glm::vec3& rootRotation, const glm::vec3& rootScale) {
        const entt::entity root = place(world, glm::vec3(10.0f, 0.0f, 0.0f), rootRotation, rootScale);
        const entt::entity platform = place(world, glm::vec3(0.0f));
        world.registry.emplace<RigidBodyComponent>(platform).isKinematic = true;
        world.registry.emplace<HierarchyComponent>(platform).parent = root;
        const entt::entity model = actor(world, glm::vec3(0.0f), "Walk");
        world.registry.emplace<HierarchyComponent>(model).parent = platform;
        return std::make_pair(root, platform);
    };
    {
        World world;
        const auto [root, platform] = build(world, glm::vec3(0.0f), glm::vec3(1.0f));
        world.tick();
        const glm::vec3 at = glm::vec3(TransformSystem::CurrentWorldMatrix(world.registry, platform)[3]);
        CHECK_MSG(close(at, glm::vec3(10.0f, 0.0f, 2.0f * kTick), 1.0e-5f), std::to_string(at.x));
        CHECK(close(world.registry.get<RigidBodyComponent>(platform).velocity, glm::vec3(0.0f, 0.0f, 2.0f), 1.0e-3f));
    }
    // A turned and doubled parent that moves, with a transform pass every one, two and four ticks: the child's own position is the same.
    glm::vec3 first(0.0f);
    bool have = false;
    for (const int every : {1, 2, 4}) {
        World world;
        const auto [root, platform] = build(world, glm::vec3(0.0f, static_cast<float>(kPi / 2.0), 0.0f), glm::vec3(2.0f));
        TransformSystem::UpdateWorldTransforms(world.registry);
        for (int tick = 1; tick <= 120; ++tick) {
            world.registry.get<TransformComponent>(root).position.x += 1.0f / 60.0f;
            world.tick();
            if (tick % every == 0) TransformSystem::UpdateWorldTransforms(world.registry);
        }
        // Two seconds of 2 m/s along the model's +Z, under the doubled parent: 4 m of its own +Z either way.
        const glm::vec3 local = world.position(platform);
        CHECK_MSG(close(local, glm::vec3(0.0f, 0.0f, 4.0f), 2.0e-3f),
                  std::to_string(every) + ": " + std::to_string(local.x) + " " + std::to_string(local.z));
        if (!have) {
            first = local;
            have = true;
        }
        CHECK(local == first);
    }
}

// The body's heading turns the way the clip turns whichever way its Euler angles write it: physics and the gizmo write a yaw past a
// right angle as a pitch and a roll of pi, and adding to the middle angle of that form turns the body the other way.
void testTheTurnIsTheSameWhateverWayTheRotationIsWritten() {
    const AnimationClip turning = [] {
        AnimationClip clip = spinClip("Turning", 90.0, glm::vec3(0.0f, 1.0f, 0.0f));
        clip.channels.push_back(channel(0, AnimPath::Translation, {0.0f, 1.0f}, {glm::vec4(0.0f), glm::vec4(0.0f, 0.0f, 1.0f, 0.0f)}));
        return clip;
    }();
    const auto headingOf = [](const TransformComponent& t) {
        const glm::mat3 r = t.getRotationMatrix();
        return std::atan2(r[2][0], r[2][2]);
    };
    for (const double start : {0.0, 80.0, 150.0, -100.0, -170.0, 90.0}) {
        World world;
        world.library->Insert("turner", walker(), {turning});
        const float yaw = static_cast<float>(start * kPi / 180.0);
        const glm::mat3 pure = glm::mat3(glm::mat4_cast(glm::angleAxis(yaw, glm::vec3(0.0f, 1.0f, 0.0f))));
        const auto make = [&](const glm::vec3& rotation) {
            const entt::entity entity = place(world, glm::vec3(0.0f), rotation);
            give(world, entity, "Turning");
            world.registry.get<MeshComponent>(entity).filePath = "turner";
            return entity;
        };
        const entt::entity plain = make(glm::vec3(0.0f, yaw, 0.0f));
        const entt::entity composed = make(TransformComponent::EulerFromRotation(pure));
        world.run(30);
        const float expected = yaw + static_cast<float>(45.0 * kPi / 180.0);
        for (const entt::entity e : {plain, composed}) {
            const float got = headingOf(world.registry.get<TransformComponent>(e));
            CHECK_MSG(std::fabs(std::remainder(got - expected, static_cast<float>(2.0 * kPi))) < 1.0e-3f,
                      std::to_string(start) + ": " + std::to_string(got) + " against " + std::to_string(expected));
        }
        CHECK_MSG(close(world.position(composed), world.position(plain), 2.0e-3f),
                  std::to_string(start) + ": " + std::to_string(world.position(composed).x) + " " + std::to_string(world.position(plain).x));
    }
    // A body that is pitched and turns about the world's up keeps its pitch.
    World world;
    const entt::entity tipped = actor(world, glm::vec3(0.0f), "Corner", glm::vec3(0.3f, 0.5f, 0.0f));
    const glm::mat3 before = world.registry.get<TransformComponent>(tipped).getRotationMatrix();
    world.run(30);
    const float turned = static_cast<float>(45.0 * kPi / 180.0);
    const glm::mat3 about = glm::mat3(glm::mat4_cast(glm::angleAxis(turned, glm::vec3(0.0f, 1.0f, 0.0f))));
    const glm::mat3 after = world.registry.get<TransformComponent>(tipped).getRotationMatrix();
    float worst = 0.0f;
    for (int c = 0; c < 3; ++c) worst = std::max(worst, glm::length(after[c] - (about * before)[c]));
    CHECK_MSG(worst < 1.0e-3f, std::to_string(worst));
}

// An entity or an armature scaled to nothing on an axis has no frame to read the motion in: nothing is moved and no number is NaN.
void testAZeroScaleMovesNothingAndWritesNoNaN() {
    {
        World world;
        const entt::entity entity = actor(world, glm::vec3(1.0f, 0.0f, 2.0f), "Walk");
        world.registry.get<TransformComponent>(entity).scale = glm::vec3(1.0f, 1.0f, 0.0f);
        world.run(10);
        CHECK_MSG(world.position(entity) == glm::vec3(1.0f, 0.0f, 2.0f), std::to_string(world.position(entity).z));
        CHECK(world.motion(entity).motion == glm::vec3(0.0f));
        CHECK_EQ(world.motion(entity).turned, 0.0f);
    }
    Skeleton skeleton = walker();
    skeleton.joints[0].preTransform = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 1.0f, 0.0f));
    const AnimationClip clip = walkClip();
    const rm::Track track = rm::Bake(skeleton, clip, 0, false, true);
    std::vector<JointPose> pose;
    AnimationSystem::SamplePoseDet(skeleton, clip, 0.5f, pose);
    rm::Motion motion;
    motion.offset = glm::vec3(0.0f, 0.0f, 1.0f);
    rm::Strip(skeleton, track, motion, pose);
    for (const JointPose& joint : pose) {
        CHECK(std::isfinite(joint.translation.x) && std::isfinite(joint.translation.y) && std::isfinite(joint.translation.z));
        CHECK(std::isfinite(joint.rotation.x) && std::isfinite(joint.rotation.w));
    }
}

// ---- persistence, the hash and a headless run -------------------------------------------------------------------------------------

namespace fs = std::filesystem;

std::string componentText(const std::string& scene) {
    const std::size_t at = scene.find("\"RootMotion\"");
    if (at == std::string::npos) return "";
    return scene.substr(at, scene.find('}', at) - at + 1);
}

void testAComponentIsSavedWithItsScene() {
    World world;
    const entt::entity a = actor(world, glm::vec3(0.0f));
    world.registry.emplace<TagComponent>(a, "Walker");
    const entt::entity other = place(world, glm::vec3(1.0f));
    RootMotionComponent& component = world.motion(a);
    const std::string plain = componentText(SceneSerializer::SerializeToString(world.registry));
    CHECK_MSG(plain.find("Joint") == std::string::npos && plain.find("Turn") == std::string::npos, plain);
    CHECK_MSG(!plain.empty(), "the component is written even when it says nothing");

    component.joint = "hips";
    component.body.id = EntityIds::Assign(world.registry, other);
    component.turn = false;
    component.vertical = true;
    component.apply = false;
    component.useGravity = false;
    component.verticalSpeed = 3.0f;   // running state: not scene data
    component.motion = glm::vec3(1.0f);
    const std::string text = SceneSerializer::SerializeToString(world.registry);

    entt::registry back;
    CHECK(SceneSerializer::DeserializeFromString(back, text).ok);
    int found = 0;
    for (auto [entity, loaded] : back.view<RootMotionComponent>().each()) {
        ++found;
        CHECK(loaded.joint == "hips");
        CHECK_EQ(loaded.body.id, component.body.id);
        CHECK(!loaded.turn && loaded.vertical && !loaded.apply && !loaded.useGravity);
        CHECK_EQ(loaded.verticalSpeed, 0.0f);
        CHECK(loaded.motion == glm::vec3(0.0f));
        // A kept entity's reference is found by the scene switch, so that a load keeps the pair together.
        std::vector<EntityIds::Id> refs;
        SceneSwitch::ForEachReference(back, entity, [&refs](EntityRef& reference) { refs.push_back(reference.id); });
        CHECK(refs.size() == 1 && refs.front() == component.body.id);
    }
    CHECK_EQ(found, 1);
    // CONTROL: without the component there is no object.
    world.registry.remove<RootMotionComponent>(a);
    CHECK(componentText(SceneSerializer::SerializeToString(world.registry)).empty());
}

std::uint64_t hashAfter(int ticks, const std::function<void(RootMotionComponent&)>& change = {}) {
    World world;
    slab(world, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(4.0f, 1.0f, 2.0f));
    const Hero h = hero(world, glm::vec3(0.0f, 0.93f, 0.0f));
    if (change) change(world.motion(h.model));
    world.run(ticks);
    return StateHash::Compute(world.registry);
}

void testTheHashHoldsTheComponentOnlyWhereThereIsOne() {
    CHECK_EQ(hashAfter(50), hashAfter(50));
    CHECK(hashAfter(50) != hashAfter(51));
    CHECK(hashAfter(1) != hashAfter(1, [](RootMotionComponent& c) { c.verticalSpeed = 0.5f; }));
    const std::uint64_t still = hashAfter(0);
    CHECK(still != hashAfter(0, [](RootMotionComponent& c) { c.useGravity = false; }));
    CHECK(still != hashAfter(0, [](RootMotionComponent& c) { c.joint = "hips"; }));
    CHECK(still != hashAfter(0, [](RootMotionComponent& c) { c.turn = false; }));
    CHECK(still != hashAfter(0, [](RootMotionComponent& c) { c.vertical = true; }));
    CHECK(still != hashAfter(0, [](RootMotionComponent& c) { c.apply = false; }));
    CHECK(still != hashAfter(0, [](RootMotionComponent& c) { c.body.id = 7; }));
    CHECK(still != hashAfter(0, [](RootMotionComponent& c) { c.givenVelocity = glm::vec3(1.0f, 0.0f, 0.0f); }));

    // A registry that had the component and lost it hashes as one that never had it.
    World world;
    const entt::entity a = place(world, glm::vec3(1.0f));
    const std::uint64_t before = StateHash::Compute(world.registry);
    world.registry.emplace<RootMotionComponent>(a).verticalSpeed = 2.0f;
    CHECK(StateHash::Compute(world.registry) != before);
    world.registry.remove<RootMotionComponent>(a);
    CHECK_EQ(StateHash::Compute(world.registry), before);
}

// A checkpoint mid-fall, restored into a world built again, goes on as the first did.
void testARuntimeCheckpointCarriesTheFall() {
    World world;
    slab(world, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(4.0f, 1.0f, 2.0f));
    hero(world, glm::vec3(0.0f, 0.93f, 0.0f));
    world.registry.ctx().emplace<PhysicsSettings>();   // a loaded scene has them, and they are a term of the hash
    world.registry.ctx().emplace<RuntimeState::DriverHooks>(
        RuntimeState::DriverHooks{[]() { return RuntimeState::DriverState{}; }, []() { return false; }});
    world.run(45);

    std::string why;
    const std::string captured = RuntimeState::Capture(world.registry, why);
    CHECK_MSG(!captured.empty(), why);
    CHECK(captured.find("\"RootMotions\"") != std::string::npos);
    const std::string snapshot = SceneSerializer::SerializeSnapshot(world.registry);
    world.run(30);
    const std::uint64_t expected = StateHash::Compute(world.registry);

    const auto resume = [&](const std::string& text) -> std::uint64_t {
        Json::Value block;
        Json::Value scene;
        std::string error;
        CHECK(Json::Parse(text, block, error) && Json::Parse(snapshot, scene, error));
        const auto parsed = RuntimeState::Parse(block, scene, why);
        CHECK_MSG(parsed != nullptr, why);
        if (parsed == nullptr) return 0;
        World back;
        const SerializationResult loaded = SceneSerializer::DeserializeSnapshot(back.registry, scene, true, "slot", parsed.get());
        CHECK_MSG(loaded.ok, loaded.message);
        RuntimeState::ApplyRegistry(back.registry, *parsed);
        back.run(30);
        return StateHash::Compute(back.registry);
    };
    CHECK_EQ(resume(captured), expected);

    // CONTROL: a block without the list loses the fall's speed, and the run differs.
    std::string without = captured;
    const std::size_t at = without.find("\"RootMotions\"");
    CHECK(at != std::string::npos);
    if (at != std::string::npos) {
        without.replace(at, std::strlen("\"RootMotions\""), "\"RootMotionz\"");
        CHECK(resume(without) != expected);
    }
}

// A checkpoint in the middle of a walk on a kinematic body remembers that the velocity is root motion's, so the restored world takes
// it back at the clip's end as the first did.
void testARuntimeCheckpointCarriesTheGivenVelocity() {
    World world;
    const entt::entity platform = actor(world, glm::vec3(0.0f), "Walk");
    world.registry.emplace<RigidBodyComponent>(platform).isKinematic = true;
    world.registry.get<AnimatorComponent>(platform).loop = false;
    world.registry.ctx().emplace<PhysicsSettings>();
    world.registry.ctx().emplace<RuntimeState::DriverHooks>(
        RuntimeState::DriverHooks{[]() { return RuntimeState::DriverState{}; }, []() { return false; }});
    world.run(60);   // the last tick that moves: the next one has nothing to give
    CHECK(world.registry.get<RigidBodyComponent>(platform).velocity != glm::vec3(0.0f));
    std::string why;
    const std::string captured = RuntimeState::Capture(world.registry, why);
    CHECK_MSG(!captured.empty(), why);
    const std::string snapshot = SceneSerializer::SerializeSnapshot(world.registry);
    world.run(3);
    CHECK(world.registry.get<RigidBodyComponent>(platform).velocity == glm::vec3(0.0f));
    const std::uint64_t expected = StateHash::Compute(world.registry);

    Json::Value block;
    Json::Value scene;
    std::string error;
    CHECK(Json::Parse(captured, block, error) && Json::Parse(snapshot, scene, error));
    const auto parsed = RuntimeState::Parse(block, scene, why);
    CHECK_MSG(parsed != nullptr, why);
    if (parsed == nullptr) return;
    World back;
    CHECK(SceneSerializer::DeserializeSnapshot(back.registry, scene, true, "slot", parsed.get()).ok);
    RuntimeState::ApplyRegistry(back.registry, *parsed);
    back.run(3);
    CHECK_EQ(StateHash::Compute(back.registry), expected);
}

// ---- through an animation graph (HP13) --------------------------------------------------------------------------------------------

std::string graphOf(const std::string& states, const std::string& transitions = "", const std::string& parameters = "",
                    const std::string& layers = "") {
    return "{ \"Version\": 1, \"Parameters\": [ " + parameters + " ], \"Layers\": [ { \"Name\": \"Base\", \"States\": [ " + states +
           " ], \"Transitions\": [ " + transitions + " ] }" + (layers.empty() ? std::string() : ", " + layers) + " ] }";
}

std::string clipState(const std::string& name, const std::string& clip, bool loop = true) {
    return "{ \"Name\": \"" + name + "\", \"Clip\": \"" + clip + "\"" + (loop ? "" : ", \"Loop\": false") + " }";
}

// An actor (or a hero's model) posed by the graph `text`, asking for root motion from it.
AnimationGraphComponent& graphed(World& world, entt::entity entity, const std::string& text, bool fromGraph = true) {
    static int next = 0;
    const std::string key = "mem/rootmotion" + std::to_string(next++) + ".animgraph";
    CHECK_MSG(AnimationGraphLibrary::For(world.registry).Insert(key, text), AnimationGraphLibrary::For(world.registry).ErrorOf(key));
    auto& graph = world.registry.emplace<AnimationGraphComponent>(entity);
    graph.graphPath = key;
    world.motion(entity).fromGraph = fromGraph;
    return graph;
}

void testAGraphStateMovesTheBodyAsItsClipDoes() {
    World world;
    const entt::entity clip = actor(world, glm::vec3(0.0f), "Walk");
    const entt::entity graph = actor(world, glm::vec3(5.0f, 0.0f, 0.0f), "Walk");
    graphed(world, graph, graphOf(clipState("Go", "Walk")));
    world.run(90);
    CHECK_MSG(close(world.position(graph) - glm::vec3(5.0f, 0.0f, 0.0f), world.position(clip), 2.0e-4f),
              std::to_string(world.position(graph).z) + " against " + std::to_string(world.position(clip).z));
    CHECK(close(world.motion(graph).motion, glm::vec3(0.0f, 0.0f, 2.0f * kTick), 1.0e-5f));
    CHECK(!world.motion(graph).warned);

    // CONTROL: the same graph without the flag moves nothing, and says why once.
    World without;
    const entt::entity b = actor(without, glm::vec3(5.0f, 0.0f, 0.0f), "Walk");
    graphed(without, b, graphOf(clipState("Go", "Walk")), false);
    without.run(90);
    CHECK(without.position(b) == glm::vec3(5.0f, 0.0f, 0.0f));
    CHECK(without.motion(b).warned);
}

void testABlendSpaceMovesAtItsStridesSpeed() {
    const std::string blend = R"({ "Name": "Move", "Blend1D": { "Parameter": "speed", "Points": [
        { "Clip": "Walk", "At": 0 }, { "Clip": "Run", "At": 1 } ] } })";
    const std::string text = graphOf(blend, "", R"({ "Name": "speed", "Type": "Float" })");
    // Walk is 2 m a 1 s lap, Run 2.5 m a half-second lap. At the middle the lap is 0.75 s long and goes 2.25 m: 3 m/s.
    const std::pair<double, float> cases[] = {{0.0, 2.0f}, {1.0, 5.0f}, {0.5, 3.0f}, {0.25, static_cast<float>(2.125 / 0.875)}};
    for (const auto& [speed, metres] : cases) {
        World world;
        const entt::entity a = actor(world, glm::vec3(0.0f), "Walk");
        AnimationGraphSystem::SetParameter(graphed(world, a, text), "speed", speed);
        world.run(120);
        CHECK_MSG(std::fabs(world.position(a).z - metres * 2.0f) < 2.0e-3f,
                  std::to_string(speed) + ": " + std::to_string(world.position(a).z) + " of " + std::to_string(metres * 2.0f));
        CHECK(std::fabs(world.position(a).x) < 1.0e-4f);
        CHECK_MSG(std::fabs(world.motion(a).motion.z - metres * kTick) < 1.0e-5f, std::to_string(world.motion(a).motion.z / kTick));
    }
}

void testACrossFadeBetweenStatesMixesTheirMotions() {
    const std::string text = graphOf(clipState("Stand", "Idle") + ", " + clipState("Go", "Walk"),
                                     R"({ "From": "Stand", "To": "Go", "When": [ { "Param": "moving" } ], "Duration": 0.25 },
                                        { "From": "Go", "To": "Stand", "When": [ { "Param": "moving", "Value": false, "Op": "==" } ], "Duration": 0.25 })",
                                     R"({ "Name": "moving", "Type": "Bool" })");
    World world;
    const entt::entity a = actor(world, glm::vec3(0.0f), "Walk");
    AnimationGraphComponent& graph = graphed(world, a, text);
    world.run(10);
    CHECK(world.position(a) == glm::vec3(0.0f));
    for (const bool moving : {true, false}) {
        AnimationGraphSystem::SetParameter(graph, "moving", moving ? 1.0 : 0.0);
        double worst = 0.0;
        bool fading = false;
        for (int i = 0; i < 30; ++i) {
            world.tick();
            const AnimationGraphLayerState& at = world.registry.get<AnimationGraphComponent>(a).layers.at(0);
            const double weight = at.from.empty() ? 1.0 : at.elapsed / at.duration;
            fading = fading || (!at.from.empty() && weight > 0.2 && weight < 0.8);
            const double expected = (at.state == "Go" ? weight : 1.0 - weight) * 2.0 * kTick;
            worst = std::max(worst, std::fabs(static_cast<double>(world.motion(a).motion.z) - expected));
        }
        CHECK(fading);
        CHECK_MSG(worst < 1.0e-5, std::to_string(worst));
    }

    // An instant transition: the tick that takes it has moved by the state it left, the next by the one it entered.
    const std::string instant = graphOf(clipState("Go", "Walk") + ", " + clipState("Stand", "Idle"),
                                        R"({ "From": "Go", "To": "Stand", "When": [ { "Param": "stop" } ] })",
                                        R"({ "Name": "stop", "Type": "Trigger" })");
    World other;
    const entt::entity b = actor(other, glm::vec3(0.0f), "Walk");
    AnimationGraphComponent& stops = graphed(other, b, instant);
    other.run(10);
    AnimationGraphSystem::SetParameter(stops, "stop", 1.0);
    other.tick();
    CHECK(other.registry.get<AnimationGraphComponent>(b).layers.at(0).state == "Stand");
    CHECK(close(other.motion(b).motion, glm::vec3(0.0f, 0.0f, 2.0f * kTick), 1.0e-5f));
    other.tick();
    CHECK(other.motion(b).motion == glm::vec3(0.0f));
}

void testAnOverrideLayerOnTheRootTakesTheMotionAndAnAdditiveOneDoesNot() {
    const auto top = [](const std::string& mask, const std::string& extra, const std::string& clip = "Idle") {
        return "{ \"Name\": \"Top\", \"Mask\": [ { \"Joint\": \"" + mask + "\" } ], " + extra + "\"States\": [ { \"Name\": \"T\", \"Clip\": \"" + clip + "\" } ] }";
    };
    const std::string parameters = R"({ "Name": "w", "Type": "Float", "Default": 1 })";
    const std::string base = clipState("Go", "Walk");
    const struct {
        std::string layer;
        double weight;
        float metres;  // a second
    } cases[] = {
        {top("hips", ""), 1.0, 2.0f},                                          // an upper body leaves the legs walking
        {top("root", "\"WeightParameter\": \"w\", "), 1.0, 0.0f},               // the whole body stands
        {top("root", "\"WeightParameter\": \"w\", "), 0.5, 1.0f},               // half of it
        {top("root", "\"WeightParameter\": \"w\", ", "Run"), 0.5, 3.5f},        // half a run over a walk, of their own lap lengths
        {top("root", "\"Mode\": \"Additive\", ", "Run"), 1.0, 2.0f},            // an additive layer gives no root motion
    };
    int which = 0;
    for (const auto& one : cases) {
        World world;
        const entt::entity a = actor(world, glm::vec3(0.0f), "Walk");
        AnimationGraphSystem::SetParameter(graphed(world, a, graphOf(base, "", parameters, one.layer)), "w", one.weight);
        world.run(60);
        CHECK_MSG(std::fabs(world.position(a).z - one.metres) < 2.0e-3f,
                  std::to_string(which) + ": " + std::to_string(world.position(a).z) + " of " + std::to_string(one.metres));
        ++which;
    }
}

void testAGraphClipIsDrawnInPlaceAndTheTickPosesTheSame() {
    World world;
    const entt::entity a = actor(world, glm::vec3(0.0f), "Walk");
    graphed(world, a, graphOf(R"({ "Name": "Move", "Blend1D": { "Parameter": "speed", "Points": [
        { "Clip": "Walk", "At": 0 }, { "Clip": "Corner", "At": 1 } ] } })", "", R"({ "Name": "speed", "Type": "Float", "Default": 0.5 })"));
    const std::uint32_t id = world.library->Acquire("walker");
    world.registry.emplace<SkinnedMeshComponent>(a).skeletonID = id;
    world.run(40);
    AnimationSystem::EvaluatePoses(world.registry, *world.library);
    const std::uint32_t joints[2] = {0, 1};
    glm::mat4 asked[2];
    CHECK_EQ(SimAnimationSystem::JointModelMatrices(world.registry, a, joints, 2, asked), static_cast<std::size_t>(2));
    const auto& drawn = world.registry.get<SkinnedMeshComponent>(a).jointMatrices;
    CHECK(drawn.size() == 2 && std::memcmp(drawn.data(), asked, sizeof asked) == 0);
    CHECK_MSG(std::hypot(asked[0][3].x, asked[0][3].z) < 1.0e-4f, std::to_string(asked[0][3].z));
    CHECK(std::fabs(asked[0][2].x) < 1.0e-4f);   // the corner's turn is taken out too

    // CONTROL: without the flag the graph's pose carries the walk and the turn.
    world.motion(a).fromGraph = false;
    AnimationSystem::EvaluatePoses(world.registry, *world.library);
    const glm::mat4 carried = world.registry.get<SkinnedMeshComponent>(a).jointMatrices[0];
    CHECK(std::hypot(carried[3].x, carried[3].z) > 0.3f);
}

void testAGraphsTurnGoesRoundAndAOnceStateStops() {
    World world;
    const entt::entity a = actor(world, glm::vec3(0.0f), "Walk");
    graphed(world, a, graphOf(clipState("Go", "Corner")));
    world.run(240);   // four laps of a quarter turn
    CHECK_MSG(glm::length(world.position(a)) < 5.0e-3f, std::to_string(world.position(a).x) + " " + std::to_string(world.position(a).z));
    CHECK_MSG(std::fabs(world.registry.get<TransformComponent>(a).rotation.y - static_cast<float>(2.0 * kPi)) < 2.0e-3f,
              std::to_string(world.registry.get<TransformComponent>(a).rotation.y));

    World once;
    const entt::entity b = actor(once, glm::vec3(0.0f), "Walk");
    graphed(once, b, graphOf(clipState("Go", "Walk", false)));
    once.run(200);
    CHECK_MSG(std::fabs(once.position(b).z - 2.0f) < 2.0e-3f, std::to_string(once.position(b).z));
    CHECK(once.motion(b).motion == glm::vec3(0.0f));

    // A paused animator and a held tick move nothing.
    World paused;
    const entt::entity c = actor(paused, glm::vec3(0.0f), "Walk");
    graphed(paused, c, graphOf(clipState("Go", "Walk")));
    paused.run(5);
    const glm::vec3 where = paused.position(c);
    paused.registry.get<AnimatorComponent>(c).playing = false;
    paused.run(5);
    CHECK(paused.position(c) == where);
    CHECK(paused.motion(c).motion == glm::vec3(0.0f));
}

void testAGraphDrivenComponentIsSavedHashedAndCheckpointed() {
    World world;
    const entt::entity a = actor(world, glm::vec3(0.0f));
    const std::string plain = SceneSerializer::SerializeToString(world.registry);
    CHECK(plain.find("FromGraph") == std::string::npos);
    const std::uint64_t before = StateHash::Compute(world.registry);
    world.motion(a).fromGraph = true;
    CHECK(StateHash::Compute(world.registry) != before);
    const std::string text = SceneSerializer::SerializeToString(world.registry);
    CHECK(text.find("\"FromGraph\": true") != std::string::npos);
    entt::registry back;
    CHECK(SceneSerializer::DeserializeFromString(back, text).ok);
    for (auto [entity, loaded] : back.view<RootMotionComponent>().each()) CHECK(loaded.fromGraph);

    // Two runs alike, and a checkpoint taken mid-fade goes on as the unbroken run.
    const std::string graph = graphOf(clipState("Stand", "Idle") + ", " + clipState("Go", "Walk"),
                                      R"({ "From": "Stand", "To": "Go", "When": [ { "Param": "moving" } ], "Duration": 0.5 })",
                                      R"({ "Name": "moving", "Type": "Bool" })");
    const auto build = [&](World& w) {
        const entt::entity e = actor(w, glm::vec3(0.0f), "Walk");
        AnimationGraphSystem::SetParameter(graphed(w, e, graph), "moving", 1.0);
        w.registry.ctx().emplace<PhysicsSettings>();
        w.registry.ctx().emplace<RuntimeState::DriverHooks>(
            RuntimeState::DriverHooks{[]() { return RuntimeState::DriverState{}; }, []() { return false; }});
        return e;
    };
    World first;
    const entt::entity e = build(first);
    first.run(15);
    CHECK(!first.registry.get<AnimationGraphComponent>(e).layers.at(0).from.empty());
    std::string why;
    const std::string captured = RuntimeState::Capture(first.registry, why);
    CHECK_MSG(!captured.empty(), why);
    const std::string snapshot = SceneSerializer::SerializeSnapshot(first.registry);
    first.run(30);
    const std::uint64_t expected = StateHash::Compute(first.registry);

    World second;
    build(second);
    second.run(45);
    CHECK_EQ(StateHash::Compute(second.registry), expected);

    Json::Value block;
    Json::Value scene;
    std::string error;
    CHECK(Json::Parse(captured, block, error) && Json::Parse(snapshot, scene, error));
    const auto parsed = RuntimeState::Parse(block, scene, why);
    CHECK_MSG(parsed != nullptr, why);
    if (parsed == nullptr) return;
    World resumed;
    // The graph's text travels by path, so the restored world is given it under the same key first.
    const std::string key = first.registry.get<AnimationGraphComponent>(e).graphPath;
    CHECK(AnimationGraphLibrary::For(resumed.registry).Insert(key, graph));
    CHECK(SceneSerializer::DeserializeSnapshot(resumed.registry, scene, true, "slot", parsed.get()).ok);
    RuntimeState::ApplyRegistry(resumed.registry, *parsed);
    resumed.run(30);
    CHECK_EQ(StateHash::Compute(resumed.registry), expected);
}

void restProcess() {
    Input::IgnoreLiveDevices(false);
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    Input::BeginTickInput();
    Input::DiscardPendingTickInput();
    Application::ClearQuitRequest();
}

LaunchOptions headlessOptions(const fs::path& scene, int frames) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene.string();
    options.maxFrames = frames;
    options.fixedDelta = 1.0f / 60.0f;
    return options;
}

// The bender's Bend clip moves its root (joint "Lower") up a quarter of a metre at one second (STEP): with `vertical` set the model
// takes it, and the pose keeps none of it.
fs::path writeBender(const fs::path& folder, float speed) {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Bender");
    registry.emplace<TransformComponent>(entity);
    registry.emplace<MeshComponent>(entity).filePath = "assets/models/bender.gltf";
    auto& animator = registry.emplace<AnimatorComponent>(entity);
    animator.clipName = "Bend";
    animator.simulated = true;
    animator.speed = speed;
    auto& motion = registry.emplace<RootMotionComponent>(entity);
    motion.joint = "Lower";
    motion.vertical = true;
    const fs::path path = folder / ("bender_" + std::to_string(static_cast<int>(speed * 10.0f)) + ".scene");
    std::ofstream(path, std::ios::binary) << SceneSerializer::SerializeSnapshot(registry);
    return path;
}

struct Ran {
    int code{-1};
    std::string out;
};

Ran headlessRun(const LaunchOptions& options) {
    restProcess();
    std::ostringstream out;
    std::ostringstream err;
    Ran ran;
    ran.code = RunHeadless(options, nullptr, {}, {&out, &err});
    ran.out = out.str() + err.str();
    restProcess();
    return ran;
}

void testAHeadlessRunMovesTheBodyAndAReplayReproducesIt() {
    const fs::path folder = fs::temp_directory_path() / "ss_hp6_headless";
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    const fs::path scene = writeBender(folder, 1.0f);

    restProcess();
    {
        SimulationHost host(headlessOptions(scene, 100000));
        entt::registry& registry = host.Registry();
        host.RunFrames(75);
        const entt::entity bender = registry.view<RootMotionComponent>().front();
        CHECK(bender != entt::null);
        if (bender == entt::null) return;
        // Past the step at one second: the body is a quarter of a metre up, the clip's root moved it.
        CHECK_MSG(std::fabs(registry.get<TransformComponent>(bender).position.y - 0.25f) < 1.0e-3f,
                  std::to_string(registry.get<TransformComponent>(bender).position.y));
        host.RunFrames(60);
        CHECK(std::fabs(registry.get<TransformComponent>(bender).position.y) < 1.0e-3f);
    }
    restProcess();

    LaunchOptions record = headlessOptions(scene, 100);
    record.recordPath = (folder / "run.replay").string();
    const Ran recorded = headlessRun(record);
    CHECK_MSG(recorded.code == 0, recorded.out);
    LaunchOptions replay = headlessOptions(scene, 100);
    replay.replayPath = (folder / "run.replay").string();
    const Ran again = headlessRun(replay);
    CHECK_MSG(again.code == 0 && again.out.find("result=ok") != std::string::npos, again.out);
    // CONTROL: the same recording against a walker at another speed diverges.
    replay.scenePath = writeBender(folder, 1.5f).string();
    const Ran wrong = headlessRun(replay);
    CHECK_MSG(wrong.code != 0, wrong.out);
    fs::remove_all(folder, ec);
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
    testARollIsNotATurn();
    testABodyWithNoControllerFollowsItsClip();
    testTheRootGoesWhereTheClipDidUnderAnyBody();
    testACharacterWalksItsClipAndWallsStopIt();
    testACharacterFallsOffALedgeAndJumps();
    testTheCrossFadeBlendsTheTwoMotions();
    testThePictureAndTheTickPoseTheSameRoot();
    testWhatIsLeftAlone();
    testTheBodyMovedIsTheOneNamedOrTheParent();
    testAKinematicBodyCarriesItsVelocityAndADynamicOneIsNotMoved();
    testAStoppedKinematicBodyStops();
    testACharacterRootMotionDoesNotDriveIsTheGames();
    testAFollowerOrAnAgentHoldsTheBody();
    testAParentedKinematicBodyIsMovedByItsMotionAlone();
    testTheTurnIsTheSameWhateverWayTheRotationIsWritten();
    testAZeroScaleMovesNothingAndWritesNoNaN();
    testAComponentIsSavedWithItsScene();
    testTheHashHoldsTheComponentOnlyWhereThereIsOne();
    testARuntimeCheckpointCarriesTheFall();
    testARuntimeCheckpointCarriesTheGivenVelocity();
    testAGraphStateMovesTheBodyAsItsClipDoes();
    testABlendSpaceMovesAtItsStridesSpeed();
    testACrossFadeBetweenStatesMixesTheirMotions();
    testAnOverrideLayerOnTheRootTakesTheMotionAndAnAdditiveOneDoesNot();
    testAGraphClipIsDrawnInPlaceAndTheTickPosesTheSame();
    testAGraphsTurnGoesRoundAndAOnceStateStops();
    testAGraphDrivenComponentIsSavedHashedAndCheckpointed();
    testAHeadlessRunMovesTheBodyAndAReplayReproducesIt();
}

} // namespace

TEST_MAIN("rootmotion", 1420)

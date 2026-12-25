// HP5: skeletal animation on the simulation tick (core/SimAnimator.hpp, AnimationSystem::SamplePoseDet).
//
// The sampler cases are checked against answers worked out from the formulas (the normalised lerp's closed form, the cubic spline
// polynomial), and against the frame path where the two must agree to the bit.

#include "TestHarness.hpp"

#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/Components.hpp"
#include "core/SceneSerializer.hpp"
#include "core/Skeleton.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace Supersonic;

namespace {

// ---- synthetic rigs ---------------------------------------------------------------------------------------------------------------

// A chain up +Y, one unit between joints: joint 0 is the root at the origin, joint i sits at (0, i, 0). Named j0, j1, ...
Skeleton chain(size_t count) {
    Skeleton skeleton;
    skeleton.joints.resize(count);
    for (size_t i = 0; i < count; ++i) {
        Joint& joint = skeleton.joints[i];
        joint.name = "j" + std::to_string(i);
        joint.parent = static_cast<int>(i) - 1;
        joint.restTranslation = glm::vec3(0.0f, i == 0 ? 0.0f : 1.0f, 0.0f);
        joint.inverseBind = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -static_cast<float>(i), 0.0f));
    }
    return skeleton;
}

// glTF's storage of a quaternion: x y z w.
glm::vec4 stored(const glm::quat& q) { return glm::vec4(q.x, q.y, q.z, q.w); }

glm::quat aboutZ(float degrees) { return glm::angleAxis(glm::radians(degrees), glm::vec3(0.0f, 0.0f, 1.0f)); }

AnimChannel channel(int joint, AnimPath path, AnimInterpolation interpolation, std::vector<float> times, std::vector<glm::vec4> values) {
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

// The angle, in degrees, a rotation about Z turns by.
double turnAboutZ(const glm::quat& q) { return 2.0 * std::atan2(static_cast<double>(q.z), static_cast<double>(q.w)) * 180.0 / 3.14159265358979323846; }

// The same for a normalised lerp of the identity and a turn of `degrees` about Z, at fraction `t`, worked out in double.
double nlerpTurn(double degrees, double t) {
    const double half = degrees * 3.14159265358979323846 / 360.0;
    return 2.0 * std::atan2(t * std::sin(half), (1.0 - t) + t * std::cos(half)) * 180.0 / 3.14159265358979323846;
}

bool bitsEqual(const void* a, const void* b, size_t bytes) { return std::memcmp(a, b, bytes) == 0; }

bool samePose(const std::vector<JointPose>& a, const std::vector<JointPose>& b) {
    return a.size() == b.size() && (a.empty() || bitsEqual(a.data(), b.data(), a.size() * sizeof(JointPose)));
}

// ---- the sampler ------------------------------------------------------------------------------------------------------------------

void testLinearRotationIsANormalisedLerp() {
    const Skeleton skeleton = chain(3);
    const AnimationClip clip = clipOf("Turn", 1.0f, {channel(0, AnimPath::Rotation, AnimInterpolation::Linear, {0.0f, 1.0f},
                                                             {stored(glm::quat(1.0f, 0.0f, 0.0f, 0.0f)), stored(aboutZ(90.0f))})});
    std::vector<JointPose> det;
    AnimationSystem::SamplePoseDet(skeleton, clip, 0.25f, det);
    // The closed form, not slerp's 22.5 degrees.
    CHECK_MSG(std::abs(turnAboutZ(det[0].rotation) - nlerpTurn(90.0, 0.25)) < 1e-4, "got " + std::to_string(turnAboutZ(det[0].rotation)));
    CHECK_MSG(std::abs(nlerpTurn(90.0, 0.25) - 22.5) > 0.5, "the oracle must be able to tell a normalised lerp from a slerp");
    // Halfway is exact for both, and the ends are the keys.
    AnimationSystem::SamplePoseDet(skeleton, clip, 0.5f, det);
    CHECK_MSG(std::abs(turnAboutZ(det[0].rotation) - 45.0) < 1e-4, "got " + std::to_string(turnAboutZ(det[0].rotation)));
    AnimationSystem::SamplePoseDet(skeleton, clip, 0.0f, det);
    CHECK_MSG(std::abs(turnAboutZ(det[0].rotation)) < 1e-4, "got " + std::to_string(turnAboutZ(det[0].rotation)));
    AnimationSystem::SamplePoseDet(skeleton, clip, 1.0f, det);
    CHECK_MSG(std::abs(turnAboutZ(det[0].rotation) - 90.0) < 1e-4, "got " + std::to_string(turnAboutZ(det[0].rotation)));
    // The frame path is still slerp: the two differ here, by the angle above.
    std::vector<JointPose> frame;
    AnimationSystem::SamplePose(skeleton, clip, 0.25f, frame);
    CHECK_MSG(std::abs(turnAboutZ(frame[0].rotation) - 22.5) < 1e-3, "got " + std::to_string(turnAboutZ(frame[0].rotation)));
}

void testNlerpTakesTheShortWayRound() {
    const glm::quat a(1.0f, 0.0f, 0.0f, 0.0f);
    const glm::quat b = aboutZ(90.0f);
    const glm::quat negated(-b.w, -b.x, -b.y, -b.z);
    const glm::quat near = AnimationSystem::Nlerp(a, b, 0.25f);
    const glm::quat far = AnimationSystem::Nlerp(a, negated, 0.25f);
    CHECK_MSG(bitsEqual(&near, &far, sizeof(near)), "q and -q are one orientation, so both ends go the same way");
    // Without the negation the mix would turn the other way round: the control that the oracle above can fail.
    const glm::quat naive = glm::normalize(glm::quat(a.w * 0.75f + negated.w * 0.25f, 0.0f, 0.0f, a.z * 0.75f + negated.z * 0.25f));
    CHECK_MSG(std::abs(turnAboutZ(naive) - turnAboutZ(near)) > 1.0, "got " + std::to_string(turnAboutZ(naive)));
    // Opposite ends that cancel: the first is returned, not a division by zero.
    const glm::quat cancel = AnimationSystem::Nlerp(glm::quat(0.0f, 0.0f, 0.0f, 0.0f), glm::quat(0.0f, 0.0f, 0.0f, 0.0f), 0.5f);
    CHECK(std::isfinite(cancel.w) && std::isfinite(cancel.z));
}

void testTheOtherChannelsMatchTheFramePathToTheBit() {
    const Skeleton skeleton = chain(3);
    const AnimationClip clip = clipOf("All", 2.0f, {
        channel(1, AnimPath::Translation, AnimInterpolation::Linear, {0.0f, 1.0f}, {glm::vec4(0.0f), glm::vec4(2.0f, 4.0f, 6.0f, 0.0f)}),
        channel(1, AnimPath::Scale, AnimInterpolation::Step, {0.0f, 0.5f}, {glm::vec4(1.0f, 1.0f, 1.0f, 0.0f), glm::vec4(3.0f, 3.0f, 3.0f, 0.0f)}),
        // in-tangent, value, out-tangent per key; 2 seconds between the keys.
        channel(2, AnimPath::Translation, AnimInterpolation::CubicSpline, {0.0f, 2.0f},
                {glm::vec4(0.0f), glm::vec4(0.0f), glm::vec4(2.0f, 0.0f, 0.0f, 0.0f),
                 glm::vec4(0.0f), glm::vec4(4.0f, 0.0f, 0.0f, 0.0f), glm::vec4(0.0f)}),
        channel(2, AnimPath::Rotation, AnimInterpolation::CubicSpline, {0.0f, 2.0f},
                {glm::vec4(0.0f), stored(aboutZ(0.0f)), glm::vec4(0.0f, 0.0f, 0.1f, 0.0f),
                 glm::vec4(0.0f, 0.0f, 0.2f, 0.0f), stored(aboutZ(60.0f)), glm::vec4(0.0f)}),
        channel(0, AnimPath::Rotation, AnimInterpolation::Step, {0.0f, 1.0f}, {stored(aboutZ(10.0f)), stored(aboutZ(70.0f))}),
    });
    std::vector<JointPose> det;
    std::vector<JointPose> frame;
    AnimationSystem::SamplePoseDet(skeleton, clip, 0.25f, det);
    CHECK_MSG(det[1].translation == glm::vec3(0.5f, 1.0f, 1.5f), "linear translation at a quarter");
    CHECK_MSG(det[1].scale == glm::vec3(1.0f), "a step holds until its key");
    AnimationSystem::SamplePoseDet(skeleton, clip, 0.5f, det);
    CHECK_MSG(det[1].scale == glm::vec3(3.0f), "a step changes at its key");
    // The cubic's polynomial at t = 0.5: 2 * (0.125) * 2 (the out tangent over 2 seconds) + 0.5 * 4 = 2.5.
    AnimationSystem::SamplePoseDet(skeleton, clip, 1.0f, det);
    CHECK_MSG(std::abs(det[2].translation.x - 2.5f) < 1e-6f, "got " + std::to_string(det[2].translation.x));
    // Every time, before, between and after the keys, NaN included: no channel here is a linear rotation, so the two are one.
    for (const float time : {-1.0f, 0.0f, 0.1f, 0.5f, 0.99f, 1.0f, 1.3f, 2.0f, 5.0f, std::nanf("")}) {
        AnimationSystem::SamplePoseDet(skeleton, clip, time, det);
        AnimationSystem::SamplePose(skeleton, clip, time, frame);
        CHECK_MSG(samePose(det, frame), "time " + std::to_string(time));
    }
}

void testOnlyTheNeededJointsAreSampled() {
    const Skeleton skeleton = chain(4);
    const AnimationClip clip = clipOf("Move", 1.0f, {
        channel(1, AnimPath::Translation, AnimInterpolation::Linear, {0.0f, 1.0f}, {glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(5.0f, 1.0f, 0.0f, 0.0f)}),
        channel(3, AnimPath::Translation, AnimInterpolation::Linear, {0.0f, 1.0f}, {glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(7.0f, 1.0f, 0.0f, 0.0f)}),
    });
    const std::vector<uint8_t> needed{1, 1, 0, 0};
    std::vector<JointPose> det;
    AnimationSystem::SamplePoseDet(skeleton, clip, 1.0f, det, &needed);
    CHECK_EQ(det.size(), size_t{4});
    CHECK_MSG(det[1].translation.x == 5.0f, "a needed joint is sampled");
    CHECK_MSG(det[3].translation.x == 0.0f, "a joint nobody asked for keeps the rest pose");
}

void testTheDeterministicCrossFadeIsANormalisedLerpToo() {
    std::vector<JointPose> from(1);
    std::vector<JointPose> to(1);
    to[0].rotation = aboutZ(90.0f);
    to[0].translation = glm::vec3(4.0f, 0.0f, 0.0f);
    to[0].scale = glm::vec3(3.0f);
    std::vector<JointPose> out;
    AnimationSystem::BlendPosesDet(from, to, 0.25f, out);
    CHECK_MSG(std::abs(turnAboutZ(out[0].rotation) - nlerpTurn(90.0, 0.25)) < 1e-4, "got " + std::to_string(turnAboutZ(out[0].rotation)));
    CHECK(out[0].translation == glm::vec3(1.0f, 0.0f, 0.0f));
    CHECK(out[0].scale == glm::vec3(1.5f));
    std::vector<JointPose> frame;
    AnimationSystem::BlendPoses(from, to, 0.25f, frame);
    CHECK_MSG(std::abs(turnAboutZ(frame[0].rotation) - 22.5) < 1e-3, "the frame path's cross-fade is still a slerp");
}

// ---- the flag in a scene -----------------------------------------------------------------------------------------------------------

void testTheFlagIsWrittenOnlyWhenSetAndReadBack() {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, "Walker");
    registry.emplace<TransformComponent>(entity);
    auto& animator = registry.emplace<AnimatorComponent>(entity);
    animator.clipName = "Bend";
    const std::string unmarked = SceneSerializer::SerializeSnapshot(registry);
    CHECK_MSG(unmarked.find("Simulated") == std::string::npos, "a scene that does not ask is written as it always was");
    registry.get<AnimatorComponent>(entity).simulated = true;
    const std::string marked = SceneSerializer::SerializeSnapshot(registry);
    CHECK(marked.find("\"Simulated\": true") != std::string::npos);

    for (const auto& [text, expected] : {std::pair<const std::string&, bool>{unmarked, false}, {marked, true}}) {
        entt::registry back;
        const SerializationResult loaded = SceneSerializer::DeserializeFromString(back, text);
        CHECK_MSG(loaded.ok, loaded.message);
        int animators = 0;
        for (auto [e, read] : back.view<AnimatorComponent>().each()) {
            ++animators;
            CHECK_EQ(read.simulated, expected);
        }
        CHECK_EQ(animators, 1);
    }
}

void runTests() {
    testLinearRotationIsANormalisedLerp();
    testNlerpTakesTheShortWayRound();
    testTheOtherChannelsMatchTheFramePathToTheBit();
    testOnlyTheNeededJointsAreSampled();
    testTheDeterministicCrossFadeIsANormalisedLerpToo();
    testTheFlagIsWrittenOnlyWhenSetAndReadBack();
}

} // namespace

TEST_MAIN("simanimation", 30)

// HP5: skeletal animation on the simulation tick (core/SimAnimator.hpp, AnimationSystem::SamplePoseDet).
//
// The sampler cases are checked against answers worked out from the formulas (the normalised lerp's closed form, the cubic spline
// polynomial), and against the frame path where the two must agree to the bit.

#include "TestHarness.hpp"

#include "core/AnimationEvents.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/Activation.hpp"
#include "core/AnimationSystem.hpp"
#include "core/Application.hpp"
#include "core/Components.hpp"
#include "core/HeadlessRun.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/RuntimeState.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimAnimator.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/SocketSystem.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"
#include "core/Skeleton.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;
namespace sg = Supersonic::SaveGame;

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

// ---- the tick ---------------------------------------------------------------------------------------------------------------------

constexpr float kDt = 0.017f;   // no tick of it lands on a whole second, so no STEP key is straddled by rounding

const std::string kBender = "assets/models/bender.gltf";

// A registry that publishes a library, as a host does.
struct World {
    std::shared_ptr<AnimationLibrary> library = std::make_shared<AnimationLibrary>();
    entt::registry registry;
    World() { registry.ctx().insert_or_assign<AnimationLibrary*>(library.get()); }

    entt::entity walker(const std::string& mesh, const std::string& clip, bool simulated) {
        const auto entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        registry.emplace<MeshComponent>(entity).filePath = mesh;
        auto& animator = registry.emplace<AnimatorComponent>(entity);
        animator.clipName = clip;
        animator.simulated = simulated;
        return entity;
    }
};

// The distance between two times on a clip that loops.
double circular(float a, float b, float duration) {
    const double d = std::abs(static_cast<double>(a) - static_cast<double>(b));
    return std::min(d, static_cast<double>(duration) - d);
}

double largestDifference(const std::vector<glm::mat4>& a, const std::vector<glm::mat4>& b) {
    if (a.size() != b.size()) return 1.0e9;
    double worst = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) worst = std::max(worst, std::abs(static_cast<double>(a[i][c][r]) - static_cast<double>(b[i][c][r])));
        }
    }
    return worst;
}

// Ticked and frame-advanced by the same steps, posed and compared, for `ticks` of them. `change` writes both animators alike.
struct Agreement {
    double worstTime{0.0};
    double worstMatrix{0.0};
    float simTime{0.0f};
    float frameTime{0.0f};
};

Agreement runSideBySide(const std::string& mesh, const std::string& clip, int ticks,
                        const std::function<void(int, AnimatorComponent&)>& change = {}) {
    World sim;
    World frame;
    frame.library = sim.library;
    frame.registry.ctx().insert_or_assign<AnimationLibrary*>(sim.library.get());
    const auto s = sim.walker(mesh, clip, true);
    const auto f = frame.walker(mesh, clip, false);
    AnimationSystem::SyncSkeletons(sim.registry, *sim.library);
    AnimationSystem::SyncSkeletons(frame.registry, *sim.library);
    CHECK_MSG(sim.registry.all_of<SkinnedMeshComponent>(s), "the rig loads: " + mesh);
    Agreement result;
    for (int tick = 0; tick < ticks; ++tick) {
        if (change) {
            change(tick, sim.registry.get<AnimatorComponent>(s));
            change(tick, frame.registry.get<AnimatorComponent>(f));
        }
        SimAnimationSystem::Tick(sim.registry, kDt);
        AnimationSystem::Advance(frame.registry, *sim.library, kDt);
        AnimationSystem::EvaluatePoses(sim.registry, *sim.library);
        AnimationSystem::EvaluatePoses(frame.registry, *sim.library);
        const auto& a = sim.registry.get<AnimatorComponent>(s);
        const auto& b = frame.registry.get<AnimatorComponent>(f);
        const AnimationClip* playing = sim.library->FindClip(sim.registry.get<SkinnedMeshComponent>(s).skeletonID, a.clipName);
        const float duration = playing != nullptr ? playing->duration : 1.0f;
        result.worstTime = std::max(result.worstTime, circular(a.time, b.time, duration));
        result.worstMatrix = std::max(result.worstMatrix, largestDifference(sim.registry.get<SkinnedMeshComponent>(s).jointMatrices,
                                                                             frame.registry.get<SkinnedMeshComponent>(f).jointMatrices));
        result.simTime = a.time;
        result.frameTime = b.time;
    }
    return result;
}

void testTheTickKeepsTimeWithTheFramePath() {
    // 600 ticks of the rig's Bend (keys 50 degrees apart): the clock agrees to a millisecond and the palette to a hundredth.
    const Agreement bend = runSideBySide(kBender, "Bend", 600);
    CHECK_MSG(bend.worstTime < 1e-3, "clock " + std::to_string(bend.worstTime));
    CHECK_MSG(bend.worstMatrix < 0.01, "palette " + std::to_string(bend.worstMatrix));
    // The clock is a count of ticks, worked out whole each time, not a sum the frames add up.
    const float counted = static_cast<float>(std::fmod(600.0 * static_cast<double>(kDt), 2.0));
    CHECK_MSG(bitsEqual(&bend.simTime, &counted, sizeof(float)), "got " + std::to_string(bend.simTime) + ", expected " + std::to_string(counted));
    CHECK_MSG(!bitsEqual(&bend.simTime, &bend.frameTime, sizeof(float)), "the frame path's running sum is another number, so the check above can fail");
    // Its Twist clip, keys 75 degrees apart, and a cross-fade into it half way.
    const Agreement twist = runSideBySide(kBender, "Bend", 200, [](int tick, AnimatorComponent& animator) {
        if (tick == 50) animator.clipName = "Twist";
    });
    CHECK_MSG(twist.worstTime < 1e-3, "clock " + std::to_string(twist.worstTime));
    CHECK_MSG(twist.worstMatrix < 0.02, "palette " + std::to_string(twist.worstMatrix));
}

void testKeysFarApartAreOutsideTheTolerance() {
    // The control of the tolerance above: keys 170 degrees apart differ by several degrees between the two samplers.
    World world;
    const AnimationClip wide = clipOf("Wide", 2.0f, {channel(1, AnimPath::Rotation, AnimInterpolation::Linear, {0.0f, 1.0f, 2.0f},
                                                             {stored(glm::quat(1.0f, 0.0f, 0.0f, 0.0f)), stored(aboutZ(170.0f)), stored(glm::quat(1.0f, 0.0f, 0.0f, 0.0f))})});
    world.library->Insert("wide", chain(3), {wide});
    const auto entity = world.walker("wide", "Wide", true);
    World frame;
    frame.library = world.library;
    const auto other = frame.walker("wide", "Wide", false);
    AnimationSystem::SyncSkeletons(world.registry, *world.library);
    AnimationSystem::SyncSkeletons(frame.registry, *world.library);
    double worst = 0.0;
    for (int tick = 0; tick < 60; ++tick) {
        SimAnimationSystem::Tick(world.registry, kDt);
        AnimationSystem::Advance(frame.registry, *world.library, kDt);
        AnimationSystem::EvaluatePoses(world.registry, *world.library);
        AnimationSystem::EvaluatePoses(frame.registry, *world.library);
        worst = std::max(worst, largestDifference(world.registry.get<SkinnedMeshComponent>(entity).jointMatrices,
                                                  frame.registry.get<SkinnedMeshComponent>(other).jointMatrices));
    }
    CHECK_MSG(worst > 0.05, "got " + std::to_string(worst));
}

void testAWriteFromOutsideStartsTheCountAgain() {
    World world;
    const auto entity = world.walker(kBender, "Bend", true);
    for (int i = 0; i < 30; ++i) SimAnimationSystem::Tick(world.registry, kDt);
    auto& animator = world.registry.get<AnimatorComponent>(entity);
    // A scrub.
    animator.time = 1.5f;
    SimAnimationSystem::Tick(world.registry, kDt);
    CHECK_MSG(std::abs(animator.time - (1.5f + kDt)) < 1e-6f, "got " + std::to_string(animator.time));
    // Backwards from where it is.
    animator.speed = -1.0f;
    SimAnimationSystem::Tick(world.registry, kDt);
    CHECK_MSG(std::abs(animator.time - 1.5f) < 1e-6f, "got " + std::to_string(animator.time));
    // Paused: nothing moves; resumed: it goes on from there.
    animator.playing = false;
    SimAnimationSystem::Tick(world.registry, kDt);
    SimAnimationSystem::Tick(world.registry, kDt);
    CHECK_MSG(std::abs(animator.time - 1.5f) < 1e-6f, "got " + std::to_string(animator.time));
    animator.playing = true;
    SimAnimationSystem::Tick(world.registry, kDt);
    CHECK_MSG(std::abs(animator.time - (1.5f - kDt)) < 1e-6f, "got " + std::to_string(animator.time));
    // A clip change: the start of the new clip and a cross-fade counted in ticks.
    animator.speed = 1.0f;
    animator.clipName = "Twist";
    SimAnimationSystem::Tick(world.registry, kDt);
    CHECK_MSG(animator.activeClip == "Twist", animator.activeClip);
    CHECK_MSG(animator.blendFromClip == "Bend", animator.blendFromClip);
    CHECK_MSG(std::abs(animator.time - kDt) < 1e-6f, "got " + std::to_string(animator.time));
    CHECK_MSG(std::abs(animator.blendRemaining - (0.25f - kDt)) < 1e-6f, "got " + std::to_string(animator.blendRemaining));
    for (int i = 0; i < 9; ++i) SimAnimationSystem::Tick(world.registry, kDt);
    const float left = static_cast<float>(0.25 - 10.0 * static_cast<double>(kDt));
    CHECK_MSG(bitsEqual(&animator.blendRemaining, &left, sizeof(float)), "got " + std::to_string(animator.blendRemaining));
    for (int i = 0; i < 6; ++i) SimAnimationSystem::Tick(world.registry, kDt);
    CHECK_MSG(animator.blendRemaining == 0.0f, "got " + std::to_string(animator.blendRemaining));
}

void testOnlyAMarkedActiveAnimatorIsTicked() {
    World world;
    const auto marked = world.walker(kBender, "Bend", true);
    const auto plain = world.walker(kBender, "Bend", false);
    const auto off = world.walker(kBender, "Bend", true);
    Activation::SetActive(world.registry, off, false);
    SimAnimationSystem::Tick(world.registry, kDt);
    CHECK_MSG(world.registry.get<AnimatorComponent>(marked).time == kDt, "ticked");
    CHECK(world.registry.all_of<SimAnimatorComponent>(marked));
    CHECK_MSG(world.registry.get<AnimatorComponent>(plain).time == 0.0f, "not marked, so the frame's");
    CHECK(!world.registry.all_of<SimAnimatorComponent>(plain));
    CHECK_MSG(world.registry.get<AnimatorComponent>(off).time == 0.0f, "switched off");
    // Switched off after ticking, the picture holds where the clock stopped: it is not drawn between two ticks that no longer move it.
    SimAnimationSystem::Tick(world.registry, kDt);
    Activation::SetActive(world.registry, marked, false);
    SimAnimationSystem::Tick(world.registry, kDt);
    const auto& stopped = world.registry.get<AnimatorComponent>(marked);
    const float held = SimAnimationSystem::RenderAt(stopped, world.registry.try_get<SimAnimatorComponent>(marked), 1.0f, 0.0f, 0.0f).time;
    CHECK_MSG(held == stopped.time, "switched off, drawn where it stopped");
    Activation::SetActive(world.registry, marked, true);
    // Unmarked again: the tick state goes with the next tick.
    world.registry.get<AnimatorComponent>(marked).simulated = false;
    SimAnimationSystem::Tick(world.registry, kDt);
    CHECK(!world.registry.all_of<SimAnimatorComponent>(marked));
    // Without a library nothing is posed or moved.
    entt::registry bare;
    const auto entity = bare.create();
    bare.emplace<MeshComponent>(entity).filePath = kBender;
    bare.emplace<AnimatorComponent>(entity).simulated = true;
    SimAnimationSystem::Tick(bare, kDt);
    CHECK_MSG(bare.get<AnimatorComponent>(entity).time == 0.0f, "no library");
}

void testTheFramePathLeavesASimulatedAnimatorAloneAndListsItsEvents() {
    World world;
    AnimationClip clip = clipOf("Walk", 1.0f, {channel(1, AnimPath::Translation, AnimInterpolation::Linear, {0.0f, 1.0f},
                                                        {glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(1.0f, 1.0f, 0.0f, 0.0f)})});
    clip.events = {{0.05f, "step"}, {0.5f, "other"}};
    world.library->Insert("walk", chain(3), {clip});
    const auto entity = world.walker("walk", "Walk", true);
    AnimationSystem::SyncSkeletons(world.registry, *world.library);
    for (int i = 0; i < 3; ++i) SimAnimationSystem::Tick(world.registry, kDt);   // 0.051: past "step"
    const float time = world.registry.get<AnimatorComponent>(entity).time;
    AnimationSystem::Advance(world.registry, *world.library, kDt);
    CHECK_MSG(world.registry.get<AnimatorComponent>(entity).time == time, "the frame path does not move a simulated clock");
    const AnimationEvents* events = FindAnimationEvents(world.registry);
    CHECK(events != nullptr && events->skeletal.size() == 1);
    if (events != nullptr && events->skeletal.size() == 1) {
        CHECK_MSG(events->skeletal[0].name == "step", events->skeletal[0].name);
        CHECK(events->skeletal[0].entity == entity && events->skeletal[0].kind == AnimationEvent::SkeletalKey);
        CHECK_MSG(events->skeletal[0].clip == "Walk", events->skeletal[0].clip);
    }
    AnimationSystem::Advance(world.registry, *world.library, kDt);
    CHECK_MSG(FindAnimationEvents(world.registry)->skeletal.empty(), "once, not again");
    // A lap and a half in ticks, listed by one frame: every key once a lap, in order.
    for (int i = 0; i < 88; ++i) SimAnimationSystem::Tick(world.registry, kDt);   // 91 ticks, 1.547 s
    AnimationSystem::Advance(world.registry, *world.library, 0.0f);
    std::string names;
    for (const AnimationEvent& event : FindAnimationEvents(world.registry)->skeletal) names += event.name + ";";
    CHECK_MSG(names == "other;step;other;", names);
    // A walker that is gone before the frame lists its keys reports none.
    for (int i = 0; i < 40; ++i) SimAnimationSystem::Tick(world.registry, kDt);
    world.registry.destroy(entity);
    AnimationSystem::Advance(world.registry, *world.library, 0.0f);
    CHECK_MSG(FindAnimationEvents(world.registry)->skeletal.empty(), "events of a destroyed entity are dropped");
}

// What the ticks of a one-second clip told, by name ("finished" for the end of a clip that plays once) and how often, over `ticks` ticks of
// `dt`; `before` writes the animator ahead of each tick, counted from 1.
std::map<std::string, int> toldOver(std::vector<AnimationEventKey> keys, bool loop, float dt, int ticks,
                                    const std::function<void(int, AnimatorComponent&)>& before = {}) {
    World world;
    AnimationClip clip = clipOf("Walk", 1.0f, {channel(1, AnimPath::Translation, AnimInterpolation::Linear, {0.0f, 1.0f},
                                                        {glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(1.0f, 1.0f, 0.0f, 0.0f)})});
    clip.events = std::move(keys);
    world.library->Insert("walk", chain(3), {clip});
    const auto entity = world.walker("walk", "Walk", true);
    world.registry.get<AnimatorComponent>(entity).loop = loop;
    AnimationSystem::SyncSkeletons(world.registry, *world.library);
    std::map<std::string, int> told;
    for (int tick = 1; tick <= ticks; ++tick) {
        if (before) before(tick, world.registry.get<AnimatorComponent>(entity));
        SimAnimationSystem::Tick(world.registry, dt);
        AnimationSystem::Advance(world.registry, *world.library, 0.0f);
        if (const AnimationEvents* events = FindAnimationEvents(world.registry)) {
            for (const AnimationEvent& event : events->skeletal) ++told[event.kind == AnimationEvent::SkeletalFinished ? "finished" : event.name];
        }
    }
    return told;
}

std::string listed(const std::map<std::string, int>& told) {
    std::string out;
    for (const auto& [name, count] : told) out += name + "x" + std::to_string(count) + " ";
    return out;
}

// A count of ticks starts again from the float the animator holds (a speed written, a loop switched), and that float can lie the other side of a
// key from the double the last tick worked it out from. The key must still be told, and once.
void testACountStartedAgainTellsEveryKeyOnce() {
    // Three ticks of 0.1f are 0.3000000045 in double and 0.3f (0.3000000119) as the float the animator holds: the key is at that float.
    const std::vector<AnimationEventKey> forward{{0.3f, "step"}};
    const auto quicker = [](int tick, AnimatorComponent& a) {
        if (tick == 4) a.speed = std::nextafter(1.0f, 2.0f);
    };
    std::map<std::string, int> told = toldOver(forward, true, 0.1f, 6);
    CHECK_MSG(told["step"] == 1, "nothing written: " + listed(told));
    told = toldOver(forward, true, 0.1f, 6, quicker);
    CHECK_MSG(told["step"] == 1, "forwards: " + listed(told));

    // Backwards the same float is below the double (0.6999999955 against 0.6999999881).
    const auto backwards = [](int tick, AnimatorComponent& a) {
        if (tick == 1) a.speed = -1.0f;
        if (tick == 4) a.speed = std::nextafter(-1.0f, -2.0f);
    };
    told = toldOver({{0.7f, "step"}}, true, 0.1f, 6, backwards);
    CHECK_MSG(told["step"] == 1, "backwards: " + listed(told));

    // Paused, written while paused and resumed: the count was started again with nothing ticked since.
    told = toldOver(forward, true, 0.1f, 8, [](int tick, AnimatorComponent& a) {
        if (tick == 4) {
            a.playing = false;
            a.speed = std::nextafter(1.0f, 2.0f);
        }
        if (tick == 6) a.playing = true;
    });
    CHECK_MSG(told["step"] == 1, "paused: " + listed(told));

    // Fifty ticks of 0.02f are 0.9999999776, held as 1.0f, which on a loop is 0: the keys at the two ends of the clip are both passed.
    const auto atFiftyOne = [](int tick, AnimatorComponent& a) {
        if (tick == 51) a.speed = std::nextafter(1.0f, 2.0f);
    };
    told = toldOver({{0.0f, "start"}, {1.0f, "end"}}, true, 0.02f, 54, atFiftyOne);
    CHECK_MSG(told["start"] == 1 && told["end"] == 1, "the loop's seam: " + listed(told));

    // The same on a clip that plays once: the key at its end and the finish, each once.
    told = toldOver({{1.0f, "end"}}, false, 0.02f, 54, atFiftyOne);
    CHECK_MSG(told["end"] == 1 && told["finished"] == 1, "the end of a clip played once: " + listed(told));
    told = toldOver({{1.0f, "end"}}, false, 0.02f, 54);
    CHECK_MSG(told["end"] == 1 && told["finished"] == 1, "the end, nothing written: " + listed(told));

    // A game that writes the speed every tick (speed from movement): 59 keys over ten laps, every one ten times.
    std::vector<AnimationEventKey> many;
    for (int k = 1; k < 60; ++k) many.push_back({static_cast<float>(k) / 60.0f, "k" + std::to_string(k)});
    told = toldOver(many, true, 1.0f / 60.0f, 600, [](int tick, AnimatorComponent& a) {
        a.speed = (tick % 2) != 0 ? std::nextafter(1.0f, 2.0f) : 1.0f;
    });
    std::string wrong;
    for (const AnimationEventKey& key : many) {
        if (told[key.name] != 10) wrong += key.name + "x" + std::to_string(told[key.name]) + " ";
    }
    CHECK_MSG(wrong.empty(), "written every tick: " + wrong);
}

// ---- in a host ----------------------------------------------------------------------------------------------------------------

// A host leaves the process's input and quit latch as it found them; the next one starts from a quiet frame.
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

LaunchOptions headlessOptions(const fs::path& scene) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene.string();
    options.maxFrames = 100000;
    options.fixedDelta = kDt;
    return options;
}

fs::path scratch(const std::string& name) {
    const fs::path folder = fs::temp_directory_path() / ("ss_hp5_" + name);
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    return folder;
}

// Two walkers of the bender, one simulated and one not, written as a scene file.
fs::path writeWalkers(const fs::path& folder) {
    entt::registry registry;
    for (const bool simulated : {true, false}) {
        const auto entity = registry.create();
        registry.emplace<TagComponent>(entity, simulated ? "Sim" : "Frame");
        registry.emplace<TransformComponent>(entity);
        registry.emplace<MeshComponent>(entity).filePath = kBender;
        auto& animator = registry.emplace<AnimatorComponent>(entity);
        animator.clipName = "Bend";
        animator.simulated = simulated;
    }
    const fs::path path = folder / "walkers.scene";
    std::ofstream(path, std::ios::binary) << SceneSerializer::SerializeSnapshot(registry);
    return path;
}

entt::entity tagged(entt::registry& registry, const std::string& tag) {
    for (auto [entity, t] : registry.view<TagComponent>().each()) {
        if (t.tag == tag) return entity;
    }
    return entt::null;
}

void testAHeadlessHostLoadsTheRigAndTicksIt() {
    restProcess();
    const fs::path scene = writeWalkers(scratch("host"));
    {
        SimulationHost host(headlessOptions(scene));
        host.RunFrames(20);
        entt::registry& registry = host.Registry();
        const entt::entity sim = tagged(registry, "Sim");
        const entt::entity frame = tagged(registry, "Frame");
        CHECK(sim != entt::null && frame != entt::null);
        // The tick is the simulation's, not the frame's: the count of ticks it ran, at its length.
        const SimulationClock* clock = registry.ctx().find<SimulationClock>();
        CHECK(clock != nullptr && clock->tick >= 10);
        const double ran = clock != nullptr ? static_cast<double>(clock->tick) * static_cast<double>(clock->fixedDelta) : 0.0;
        const float expected = static_cast<float>(std::fmod(ran, 2.0));
        CHECK_MSG(bitsEqual(&registry.get<AnimatorComponent>(sim).time, &expected, sizeof(float)),
                  "got " + std::to_string(registry.get<AnimatorComponent>(sim).time));
        CHECK_MSG(registry.get<AnimatorComponent>(frame).time == 0.0f, "a headless run does not run the frame path's animation");
        CHECK(registry.ctx().find<AnimationLibrary*>() != nullptr);
    }
    restProcess();
}

// What a restore has to bring back that no scene file holds: the clip playing and the fade, and the tick's count.
struct TickState {
    float time{0.0f};
    float fromTime{0.0f};
    float remaining{0.0f};
    float total{0.0f};
    std::string active;
    std::string from;
    std::uint64_t ticks{0};
    float anchorTime{0.0f};
    bool present{false};
};

TickState tickState(entt::registry& registry) {
    TickState out;
    const entt::entity sim = tagged(registry, "Sim");
    if (sim == entt::null) return out;
    const auto& animator = registry.get<AnimatorComponent>(sim);
    out.time = animator.time;
    out.fromTime = animator.blendFromTime;
    out.remaining = animator.blendRemaining;
    out.total = animator.blendTotal;
    out.active = animator.activeClip;
    out.from = animator.blendFromClip;
    if (const auto* state = registry.try_get<SimAnimatorComponent>(sim)) {
        out.ticks = state->ticks;
        out.anchorTime = state->anchorTime;
        out.present = true;
    }
    return out;
}

bool sameTickState(const TickState& a, const TickState& b) {
    return bitsEqual(&a.time, &b.time, sizeof(float)) && bitsEqual(&a.fromTime, &b.fromTime, sizeof(float)) &&
           bitsEqual(&a.remaining, &b.remaining, sizeof(float)) && bitsEqual(&a.total, &b.total, sizeof(float)) && a.active == b.active &&
           a.from == b.from && a.ticks == b.ticks && bitsEqual(&a.anchorTime, &b.anchorTime, sizeof(float)) && a.present == b.present;
}

std::string described(const TickState& s) {
    return "time " + std::to_string(s.time) + " from " + std::to_string(s.fromTime) + " left " + std::to_string(s.remaining) + " of " +
           std::to_string(s.total) + " " + s.from + ">" + s.active + " ticks " + std::to_string(s.ticks) + " anchor " +
           std::to_string(s.anchorTime) + (s.present ? "" : " (no tick state)");
}

void testARuntimeSlotCarriesTheTickClockMidFade() {
    const fs::path folder = scratch("slot");
    const fs::path scene = writeWalkers(folder);
    const auto slotOptions = [](sg::SnapshotMode mode) {
        sg::WriteOptions options;
        options.mode = mode;
        options.slot.name = "checkpoint";
        options.slot.savedAt = 1798000000.0;
        return options;
    };
    TickState original;
    TickState saved;
    std::uint64_t originalHash = 0;
    for (const sg::SnapshotMode mode : {sg::SnapshotMode::Runtime, sg::SnapshotMode::Gameplay}) {
        restProcess();
        SimulationHost host(headlessOptions(scene));
        host.RunFrames(5);
        host.Registry().get<AnimatorComponent>(tagged(host.Registry(), "Sim")).clipName = "Twist";
        host.RunFrames(5);
        const sg::WriteResult written = sg::Write(folder / (mode == sg::SnapshotMode::Runtime ? "runtime" : "gameplay"), "checkpoint",
                                                  host.Registry(), slotOptions(mode));
        CHECK_MSG(written.ok, written.error);
        saved = tickState(host.Registry());
        host.RunFrames(4);
        original = tickState(host.Registry());
        originalHash = host.Hash();
    }
    restProcess();
    CHECK_MSG(saved.remaining > 0.0f && saved.from == "Bend" && saved.active == "Twist", "saved in the middle of a fade: " + described(saved));

    for (const sg::SnapshotMode mode : {sg::SnapshotMode::Runtime, sg::SnapshotMode::Gameplay}) {
        TickState restored;
        std::uint64_t restoredHash = 0;
        {
            SimulationHost host(headlessOptions(scene));
            sg::RestoreOptions options;
            options.mode = mode;
            options.recover = false;
            const sg::RestoreResult result = sg::Restore(host.Registry(), folder / (mode == sg::SnapshotMode::Runtime ? "runtime" : "gameplay"),
                                                         "checkpoint", options);
            CHECK_MSG(result.queued, result.error);
            host.RunFrames(1);
            host.RunFrames(4);
            restored = tickState(host.Registry());
            restoredHash = host.Hash();
        }
        restProcess();
        if (mode == sg::SnapshotMode::Runtime) {
            CHECK_MSG(sameTickState(restored, original), "restored " + described(restored) + "\n  original " + described(original));
            CHECK_EQ(restoredHash, originalHash);
        } else {
            // The control: a Gameplay slot holds the scene and not the running state, so the fade is lost.
            CHECK_MSG(!sameTickState(restored, original), "a Gameplay slot resumed the run: " + described(restored));
            CHECK(restoredHash != originalHash);
        }
    }
}

// ---- the query and the picture ------------------------------------------------------------------------------------------------

// Six joints up, each with its own turn over one second, and a second clip to fade into.
void insertTwisting(AnimationLibrary& library) {
    std::vector<AnimChannel> channels;
    for (int joint = 1; joint < 6; ++joint) {
        channels.push_back(channel(joint, AnimPath::Rotation, AnimInterpolation::Linear, {0.0f, 0.5f, 1.0f},
                                   {stored(aboutZ(0.0f)), stored(aboutZ(15.0f * static_cast<float>(joint))), stored(aboutZ(0.0f))}));
    }
    const AnimationClip other = clipOf("Turn z", 1.0f, {channel(2, AnimPath::Rotation, AnimInterpolation::Linear, {0.0f, 1.0f},
                                                               {stored(aboutZ(0.0f)), stored(aboutZ(45.0f))})});
    library.Insert("twisting", chain(6), {clipOf("Turn", 1.0f, channels), other});
}

std::vector<glm::mat4> drawn(World& world, entt::entity entity) {
    AnimationSystem::EvaluatePoses(world.registry, *world.library);
    return world.registry.get<SkinnedMeshComponent>(entity).jointMatrices;
}

bool sameMatrix(const glm::mat4& a, const glm::mat4& b) { return bitsEqual(&a, &b, sizeof(glm::mat4)); }

void testTheQueryPosesTheAskedJointsAsThePictureDoes() {
    World world;
    insertTwisting(*world.library);
    const auto entity = world.walker("twisting", "Turn", true);
    world.registry.get<TransformComponent>(entity).position = glm::vec3(1.0f, 2.0f, 3.0f);
    AnimationSystem::SyncSkeletons(world.registry, *world.library);
    for (int i = 0; i < 7; ++i) SimAnimationSystem::Tick(world.registry, kDt);

    const Skeleton& skeleton = *world.library->GetSkeleton(world.registry.get<SkinnedMeshComponent>(entity).skeletonID);
    const std::uint32_t joints[] = {4, 2};
    for (const bool fading : {false, true}) {
        if (fading) {
            world.registry.get<AnimatorComponent>(entity).clipName = "Turn z";
            for (int i = 0; i < 4; ++i) SimAnimationSystem::Tick(world.registry, kDt);
            CHECK(world.registry.get<AnimatorComponent>(entity).blendRemaining > 0.0f);
        }
        const std::vector<glm::mat4> palette = drawn(world, entity);   // no clock: alpha 1
        glm::mat4 model[2] = {glm::mat4(0.0f), glm::mat4(0.0f)};
        CHECK_EQ(SimAnimationSystem::JointModelMatrices(world.registry, entity, joints, 2, model), std::size_t{2});
        CHECK_MSG(sameMatrix(model[0] * skeleton.joints[4].inverseBind, palette[4]), fading ? "joint 4 mid fade" : "joint 4");
        CHECK_MSG(sameMatrix(model[1] * skeleton.joints[2].inverseBind, palette[2]), fading ? "joint 2 mid fade" : "joint 2");
        const std::optional<glm::mat4> world4 = SimAnimationSystem::JointWorld(world.registry, entity, "j4");
        CHECK(world4.has_value());
        if (world4) CHECK(sameMatrix(*world4, TransformSystem::CurrentWorldMatrix(world.registry, entity) * model[0]));
        // And a tick later the answer is another one, so the equalities above can fail.
        SimAnimationSystem::Tick(world.registry, kDt);
        glm::mat4 after(0.0f);
        SimAnimationSystem::JointModelMatrices(world.registry, entity, joints, 1, &after);
        CHECK(!sameMatrix(after, model[0]));
    }

    // Refusals write nothing.
    glm::mat4 untouched(7.0f);
    const std::uint32_t past[] = {1, 6};
    glm::mat4 two[2] = {untouched, untouched};
    CHECK_EQ(SimAnimationSystem::JointModelMatrices(world.registry, entity, past, 2, two), std::size_t{0});
    CHECK(sameMatrix(two[0], untouched) && sameMatrix(two[1], untouched));
    CHECK(!SimAnimationSystem::JointWorld(world.registry, entity, "nope").has_value());
    const auto frameClocked = world.walker("twisting", "Turn", false);
    CHECK_EQ(SimAnimationSystem::JointModelMatrices(world.registry, frameClocked, joints, 1, two), std::size_t{0});
    CHECK(!SimAnimationSystem::JointWorld(world.registry, frameClocked, "j4").has_value());

    // A clip the rig does not have: the bind pose.
    const auto lost = world.walker("twisting", "Nothing", true);
    glm::mat4 bind(0.0f);
    CHECK_EQ(SimAnimationSystem::JointModelMatrices(world.registry, lost, joints, 1, &bind), std::size_t{1});
    CHECK(sameMatrix(bind, glm::inverse(skeleton.joints[4].inverseBind)));
}

void testThePictureIsDrawnBetweenTheLastTwoTicks() {
    World world;
    insertTwisting(*world.library);
    const auto entity = world.walker("twisting", "Turn", true);
    AnimationSystem::SyncSkeletons(world.registry, *world.library);
    SimulationClock& clock = world.registry.ctx().emplace<SimulationClock>();
    for (int i = 0; i < 9; ++i) SimAnimationSystem::Tick(world.registry, kDt);
    clock.alpha = 1.0f;
    const std::vector<glm::mat4> ninth = drawn(world, entity);
    SimAnimationSystem::Tick(world.registry, kDt);
    const std::vector<glm::mat4> tenth = drawn(world, entity);
    CHECK_MSG(largestDifference(ninth, tenth) > 1e-3, "the two ticks differ, so what follows can fail");
    clock.alpha = 0.0f;
    CHECK_MSG(largestDifference(drawn(world, entity), ninth) < 1e-6, "alpha 0 is the previous tick");
    clock.alpha = 0.5f;
    const std::vector<glm::mat4> half = drawn(world, entity);
    CHECK(largestDifference(half, ninth) > 1e-4 && largestDifference(half, tenth) > 1e-4);
    const auto& animator = world.registry.get<AnimatorComponent>(entity);
    const auto* state = world.registry.try_get<SimAnimatorComponent>(entity);
    CHECK(state != nullptr);
    const SimAnimationSystem::RenderClock at = SimAnimationSystem::RenderAt(animator, state, 1.0f, 0.0f, 0.5f);
    CHECK_MSG(std::abs(at.time - 9.5f * kDt) < 1e-6f, "got " + std::to_string(at.time));

    // A held world is drawn where it is, whatever the alpha.
    SimAnimationSystem::Hold(world.registry);
    CHECK(largestDifference(drawn(world, entity), tenth) == 0.0);

    // A scrub since the last tick is drawn as written.
    SimAnimationSystem::Tick(world.registry, kDt);
    world.registry.get<AnimatorComponent>(entity).time = 0.75f;
    const SimAnimationSystem::RenderClock scrubbed = SimAnimationSystem::RenderAt(
        world.registry.get<AnimatorComponent>(entity), world.registry.try_get<SimAnimatorComponent>(entity), 1.0f, 0.0f, 0.0f);
    CHECK_EQ(scrubbed.time, 0.75f);
}

// ---- the state hash -----------------------------------------------------------------------------------------------------------

std::uint64_t hashOf(World& world) { return StateHash::Compute(world.registry); }

// One ticked walker of the rig under `key`, and its hash.
std::uint64_t tickedHash(const std::shared_ptr<AnimationLibrary>& library, const std::string& key, bool simulated,
                         const std::function<void(World&, entt::entity)>& change = {}) {
    World world;
    world.library = library;
    world.registry.ctx().insert_or_assign<AnimationLibrary*>(library.get());
    const auto entity = world.walker(key, "Turn", simulated);
    for (int i = 0; i < 5; ++i) SimAnimationSystem::Tick(world.registry, kDt);
    if (change) change(world, entity);
    return hashOf(world);
}

void testOnlyASimulatedAnimatorIsHashed() {
    const auto library = std::make_shared<AnimationLibrary>();
    World build;
    insertTwisting(*library);
    // The same rig under another key, and one whose last key differs.
    const std::vector<AnimationClip> clips = *library->GetClips(library->Acquire("twisting"));
    library->Insert("same", chain(6), clips);
    std::vector<AnimationClip> other = clips;
    other[0].channels[0].values[2] = stored(aboutZ(1.0f));
    library->Insert("changed", chain(6), other);

    using Change = std::function<void(World&, entt::entity)>;
    const auto time = Change([](World& w, entt::entity e) { w.registry.get<AnimatorComponent>(e).time += 0.125f; });

    // A frame-clocked animator is in no hash, as before.
    CHECK_EQ(tickedHash(library, "twisting", false), tickedHash(library, "twisting", false, time));
    // A simulated one is: what a tick wrote and the next reads.
    const std::uint64_t base = tickedHash(library, "twisting", true);
    CHECK_EQ(base, tickedHash(library, "twisting", true));
    CHECK_MSG(base != tickedHash(library, "twisting", false), "simulated at all");
    CHECK_MSG(base != tickedHash(library, "twisting", true, time), "its clock");
    CHECK_MSG(base != tickedHash(library, "twisting", true, Change([](World& w, entt::entity e) { w.registry.get<AnimatorComponent>(e).activeClip = "Turn z"; })),
              "the clip it plays");
    CHECK_MSG(base != tickedHash(library, "twisting", true, Change([](World& w, entt::entity e) { w.registry.get<AnimatorComponent>(e).blendRemaining = 0.1f; })),
              "its fade");
    CHECK_MSG(base != tickedHash(library, "twisting", true, Change([](World& w, entt::entity e) { ++w.registry.get<SimAnimatorComponent>(e).ticks; })),
              "its tick count");
    CHECK_MSG(base != tickedHash(library, "twisting", true, Change([](World& w, entt::entity e) { w.registry.get<SimAnimatorComponent>(e).anchorTime += 0.5f; })),
              "its anchor");
    // What only the picture reads is not.
    CHECK_EQ(base, tickedHash(library, "twisting", true, Change([](World& w, entt::entity e) { w.registry.get<SimAnimatorComponent>(e).stepSeconds = 0.0f; })));
    // The rig's content, not its path.
    CHECK_EQ(base, tickedHash(library, "same", true));
    CHECK_MSG(base != tickedHash(library, "changed", true), "a changed key");
    // Nothing the simulation computes reads an event (a footstep's sidecar): a changed one leaves a recording good.
    std::vector<AnimationClip> sounding = clips;
    sounding[0].events = {{0.5f, "step"}};
    library->Insert("sounding", chain(6), sounding);
    CHECK_EQ(base, tickedHash(library, "sounding", true));
}

// ---- a replay, and the two kinds of run -----------------------------------------------------------------------------------------

struct Ran {
    int code{-1};
    std::string out;
    std::string err;
};

Ran headlessRun(const LaunchOptions& options) {
    restProcess();
    std::ostringstream out;
    std::ostringstream err;
    Ran ran;
    ran.code = RunHeadless(options, nullptr, {}, {&out, &err});
    ran.out = out.str();
    ran.err = err.str();
    restProcess();
    return ran;
}

// Both walkers, of a rig file of the scratch folder's own.
fs::path writeWalkersOf(const fs::path& folder, const fs::path& rig, float speed) {
    entt::registry registry;
    for (const bool simulated : {true, false}) {
        const auto entity = registry.create();
        registry.emplace<TagComponent>(entity, simulated ? "Sim" : "Frame");
        registry.emplace<TransformComponent>(entity);
        registry.emplace<MeshComponent>(entity).filePath = rig.generic_string();
        auto& animator = registry.emplace<AnimatorComponent>(entity);
        animator.clipName = "Bend";
        animator.speed = speed;
        animator.simulated = simulated;
    }
    const fs::path path = folder / ("walkers_" + std::to_string(static_cast<int>(speed * 100.0f)) + ".scene");
    std::ofstream(path, std::ios::binary) << SceneSerializer::SerializeSnapshot(registry);
    return path;
}

// Turns Bend's middle rotation key, in place, in a copy of the rig's buffer. False when the key is not there.
bool turnTheMiddleKey(const fs::path& bin, float from, float to) {
    std::fstream file(bin, std::ios::binary | std::ios::in | std::ios::out);
    std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    for (size_t at = 0; at + sizeof(float) <= bytes.size(); at += sizeof(float)) {
        float value = 0.0f;
        std::memcpy(&value, bytes.data() + at, sizeof value);
        if (std::abs(value - from) < 1e-6f) {
            file.clear();
            file.seekp(static_cast<std::streamoff>(at));
            file.write(reinterpret_cast<const char*>(&to), sizeof to);
            return true;
        }
    }
    return false;
}

void testAReplayReproducesATickedAnimator() {
    const fs::path folder = scratch("replay");
    fs::copy_file("assets/models/bender.gltf", folder / "bender.gltf");
    fs::copy_file("assets/models/bender.bin", folder / "bender.bin");
    const fs::path scene = writeWalkersOf(folder, folder / "bender.gltf", 1.0f);

    LaunchOptions record = headlessOptions(scene);
    record.fixedDelta = 1.0f / 60.0f;
    record.maxFrames = 150;
    record.recordPath = (folder / "run.replay").string();
    const Ran recorded = headlessRun(record);
    CHECK_MSG(recorded.code == 0, recorded.out + recorded.err);

    LaunchOptions replay = record;
    replay.recordPath.clear();
    replay.replayPath = (folder / "run.replay").string();
    const Ran again = headlessRun(replay);
    CHECK_MSG(again.code == 0 && again.out.find("result=ok") != std::string::npos, again.out + again.err);

    // A control: the same recording against a walker at another speed diverges.
    LaunchOptions faster = replay;
    faster.scenePath = writeWalkersOf(folder, folder / "bender.gltf", 1.5f).string();
    const Ran wrong = headlessRun(faster);
    CHECK_MSG(wrong.code != 0, "a faster walker replayed the recording: " + wrong.out);

    // And against a rig whose file changed: the digest of its content is in the hash.
    CHECK(turnTheMiddleKey(folder / "bender.bin", 0.4226182699203491f, 0.43f));
    const Ran changed = headlessRun(replay);
    CHECK_MSG(changed.code != 0, "a changed rig replayed the recording: " + changed.out);
}

// The windowed app runs the same tick and, once a frame, the frame's animation system beside it: a headless run and a run that does that too
// hash alike at every frame, and the frame path there really ran.
void testTheFramePathBesideTheTickChangesNoHash() {
    const fs::path folder = scratch("modes");
    const fs::path scene = writeWalkersOf(folder, "assets/models/bender.gltf", 1.0f);
    std::vector<std::uint64_t> bare;
    restProcess();
    {
        SimulationHost host(headlessOptions(scene));
        for (int i = 0; i < 40; ++i) {
            host.RunFrames(1);
            bare.push_back(host.Hash());
        }
    }
    restProcess();
    std::vector<std::uint64_t> beside;
    {
        SimulationHost host(headlessOptions(scene));
        AnimationLibrary* const* library = host.Registry().ctx().find<AnimationLibrary*>();
        CHECK(library != nullptr);
        if (library == nullptr) return;
        for (int i = 0; i < 40; ++i) {
            host.RunFrames(1);
            AnimationSystem::SyncSkeletons(host.Registry(), **library);
            AnimationSystem::Advance(host.Registry(), **library, host.Step());
            AnimationSystem::EvaluatePoses(host.Registry(), **library);
            beside.push_back(host.Hash());
        }
        const auto& frameWalker = host.Registry().get<AnimatorComponent>(tagged(host.Registry(), "Frame"));
        CHECK_MSG(frameWalker.time > 0.5f, "the frame path ran: " + std::to_string(frameWalker.time));
        const auto* skin = host.Registry().try_get<SkinnedMeshComponent>(tagged(host.Registry(), "Sim"));
        CHECK(skin != nullptr && !skin->jointMatrices.empty());
    }
    restProcess();
    CHECK(bare == beside);
    // Not vacuous: the hashes move from frame to frame.
    CHECK(bare.size() == 40 && bare.front() != bare.back());
}

// The scene a person looks at: one bender on the tick and one on the frame.
void testTheSmokeSceneTicksOneOfItsTwoBenders() {
    restProcess();
    SimulationHost host(headlessOptions("tests/smoke/simanimation.scene"));
    host.RunFrames(30);
    const auto ticked = tagged(host.Registry(), "Simulated bender");
    const auto framed = tagged(host.Registry(), "Frame bender");
    CHECK(ticked != entt::null && framed != entt::null);
    if (ticked == entt::null || framed == entt::null) return;
    const auto* sim = host.Registry().try_get<SimAnimatorComponent>(ticked);
    CHECK(sim != nullptr && sim->ticks == 30);
    CHECK(host.Registry().get<AnimatorComponent>(ticked).time > 0.4f);
    CHECK(host.Registry().try_get<SimAnimatorComponent>(framed) == nullptr);
    CHECK(host.Registry().get<AnimatorComponent>(framed).time == 0.0f);
    restProcess();
}

void runTests() {
    const ::test::OwnTempFolder ownTemp("simanimation");
    testLinearRotationIsANormalisedLerp();
    testNlerpTakesTheShortWayRound();
    testTheOtherChannelsMatchTheFramePathToTheBit();
    testOnlyTheNeededJointsAreSampled();
    testTheDeterministicCrossFadeIsANormalisedLerpToo();
    testTheFlagIsWrittenOnlyWhenSetAndReadBack();
    testTheTickKeepsTimeWithTheFramePath();
    testKeysFarApartAreOutsideTheTolerance();
    testAWriteFromOutsideStartsTheCountAgain();
    testOnlyAMarkedActiveAnimatorIsTicked();
    testTheFramePathLeavesASimulatedAnimatorAloneAndListsItsEvents();
    testACountStartedAgainTellsEveryKeyOnce();
    testAHeadlessHostLoadsTheRigAndTicksIt();
    testARuntimeSlotCarriesTheTickClockMidFade();
    testTheQueryPosesTheAskedJointsAsThePictureDoes();
    testThePictureIsDrawnBetweenTheLastTwoTicks();
    testOnlyASimulatedAnimatorIsHashed();
    testAReplayReproducesATickedAnimator();
    testTheFramePathBesideTheTickChangesNoHash();
    testTheSmokeSceneTicksOneOfItsTwoBenders();
}

} // namespace

TEST_MAIN("simanimation", 135)

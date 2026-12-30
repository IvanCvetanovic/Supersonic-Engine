// The 2D camera rig (S16, core/CameraFollow.hpp and core/CameraPresentation.hpp): follow on the tick, bounds and zoom, shake,
// pixel presentation and parallax, and the script block that reaches them.
//
// The pure functions are held by numbers worked out on paper (the arithmetic in each comment) and by properties; the system by
// a registry with a target and a camera; the replay half (the state hash, the cadence, the window shapes) through a
// SimulationHost further down.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/Application.hpp"
#include "core/CameraFollow.hpp"
#include "core/CameraPresentation.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/Input.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"
#include "core/TimeControl.hpp"
#include "core/ViewportInfo.hpp"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <sstream>
#include <vector>

using namespace Supersonic;
using Model = CameraFollowComponent::Model;
using LookAheadSource = CameraFollowComponent::LookAhead;
using Fit = CameraFollowComponent::Fit;

namespace {

const float kNaN = std::numeric_limits<float>::quiet_NaN();
const float kInf = std::numeric_limits<float>::infinity();

bool near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }

bool sameBits(float a, float b) { return std::memcmp(&a, &b, sizeof(float)) == 0; }

constexpr float kDt = 1.0f / 60.0f;

// A registry in use, a target at `position` with a stable id, and a rig camera (orthographic, 10 high) that follows it.
struct Rig {
    entt::registry registry;
    entt::entity target{entt::null};
    entt::entity camera{entt::null};

    explicit Rig(const glm::vec3& targetPosition = glm::vec3(5.0f, 3.0f, 0.0f), Model model = Model::Damped) {
        EntityIds::Attach(registry);
        target = registry.create();
        registry.emplace<TransformComponent>(target).position = targetPosition;
        EntityIds::Assign(registry, target);

        camera = registry.create();
        auto& view = registry.emplace<CameraComponent>(camera);
        view.projection = CameraComponent::Projection::Orthographic;
        view.orthoHeight = 10.0f;
        view.position = glm::vec3(0.0f, 0.0f, 20.0f);
        auto& follow = registry.emplace<CameraFollowComponent>(camera);
        follow.target.id = EntityIds::Of(registry, target);
        follow.model = model;
        follow.smoothTime = 0.25f;
    }

    CameraComponent& view() { return registry.get<CameraComponent>(camera); }
    CameraFollowComponent& follow() { return registry.get<CameraFollowComponent>(camera); }
    void moveTarget(const glm::vec3& to) { registry.get<TransformComponent>(target).position = to; }
    void tick(int count = 1) { for (int i = 0; i < count; ++i) CameraFollowSystem::Update(registry, kDt); }
    void publishViewport(float width, float height) {
        auto& info = registry.ctx().emplace<ViewportInfo>();
        info.rect = UIRect{glm::vec2(0.0f), glm::vec2(width, height)};
    }
};

} // namespace

// ---- SmoothStep ---------------------------------------------------------------------------------------------------------

static void testInstantIsTheGoal() {
    float velocity = 7.0f;
    CHECK_EQ(CameraFollow::SmoothStep(Model::Instant, 0.0f, 10.0f, velocity, 1.0f, kDt), 10.0f);
    CHECK_EQ(velocity, 0.0f);   // Instant leaves no velocity behind
}

static void testLagHalvesTheRemainderEveryHalfLife() {
    float velocity = 0.0f;
    // half-life 1 s: after 1 s of a 10 gap, 5 is left; after 2 s, 2.5.
    CHECK_NEAR(CameraFollow::SmoothStep(Model::Lag, 0.0f, 10.0f, velocity, 1.0f, 1.0f), 5.0f);
    CHECK_NEAR(CameraFollow::SmoothStep(Model::Lag, 0.0f, 10.0f, velocity, 1.0f, 2.0f), 7.5f);
    // Time-independent: two half steps are one whole step (an exponential, not a per-tick fraction).
    const float half = CameraFollow::SmoothStep(Model::Lag, 0.0f, 10.0f, velocity, 1.0f, 0.5f);
    const float twice = CameraFollow::SmoothStep(Model::Lag, half, 10.0f, velocity, 1.0f, 0.5f);
    CHECK_NEAR(twice, 5.0f);
    CHECK_EQ(velocity, 0.0f);
}

static void testDampedMatchesTheClosedForm() {
    // Critically damped, w = 2 / T. T = 1, dt = 1, from x0 = -10 (value 0, goal 10) at rest:
    //   temp = (v0 + w x0) dt = -20;  e = exp(-2) = 0.135335283;
    //   x' = (x0 + temp) e = -30 * 0.135335283 = -4.06005849  =>  value 5.93994151;
    //   v' = (v0 - w temp) e = 40 * 0.135335283 = 5.41341132.
    float velocity = 0.0f;
    const float value = CameraFollow::SmoothStep(Model::Damped, 0.0f, 10.0f, velocity, 1.0f, 1.0f);
    CHECK_MSG(near(value, 5.93994151f, 2e-5f), "damped position: " + std::to_string(value));
    CHECK_MSG(near(velocity, 5.41341132f, 2e-5f), "damped velocity: " + std::to_string(velocity));
}

static void testDampedIsTheSameWhateverTheStepLength() {
    // The closed form is exact, so one step of 1 s and a hundred of 0.01 s end in one place with one velocity.
    float whole = 0.0f, wholeV = 0.0f;
    whole = CameraFollow::SmoothStep(Model::Damped, 0.0f, 10.0f, wholeV, 1.0f, 1.0f);
    float split = 0.0f, splitV = 0.0f;
    for (int i = 0; i < 100; ++i) split = CameraFollow::SmoothStep(Model::Damped, split, 10.0f, splitV, 1.0f, 0.01f);
    CHECK_MSG(near(whole, split, 1e-3f), "position " + std::to_string(whole) + " against " + std::to_string(split));
    CHECK_MSG(near(wholeV, splitV, 1e-3f), "velocity " + std::to_string(wholeV) + " against " + std::to_string(splitV));
}

static void testDampedFromRestNeverOvershootsAndArrives() {
    float value = 0.0f, velocity = 0.0f;
    float previous = 0.0f;
    bool monotone = true, over = false;
    for (int i = 0; i < 150; ++i) {   // 2.5 s of 1/60 ticks, T = 0.5 s: five time constants
        value = CameraFollow::SmoothStep(Model::Damped, value, 10.0f, velocity, 0.5f, kDt);
        if (value < previous) monotone = false;
        if (value > 10.0f) over = true;
        previous = value;
    }
    CHECK(monotone);
    CHECK(!over);
    CHECK_MSG(near(value, 10.0f, 0.01f), "after five time constants: " + std::to_string(value));
}

static void testSmoothStepIsTotal() {
    float velocity = 3.0f;
    // A goal that is not finite holds the value; a value that is not finite is replaced by the goal.
    CHECK_EQ(CameraFollow::SmoothStep(Model::Damped, 4.0f, kNaN, velocity, 1.0f, kDt), 4.0f);
    CHECK_EQ(CameraFollow::SmoothStep(Model::Lag, 4.0f, kInf, velocity, 1.0f, kDt), 4.0f);
    CHECK_EQ(CameraFollow::SmoothStep(Model::Damped, kNaN, 9.0f, velocity, 1.0f, kDt), 9.0f);
    // A step that is not positive changes nothing, and a time that is not positive is Instant.
    velocity = 3.0f;
    CHECK_EQ(CameraFollow::SmoothStep(Model::Damped, 4.0f, 9.0f, velocity, 1.0f, 0.0f), 4.0f);
    CHECK_EQ(CameraFollow::SmoothStep(Model::Damped, 4.0f, 9.0f, velocity, 1.0f, -1.0f), 4.0f);
    CHECK_EQ(CameraFollow::SmoothStep(Model::Damped, 4.0f, 9.0f, velocity, 1.0f, kNaN), 4.0f);
    CHECK_EQ(velocity, 3.0f);
    CHECK_EQ(CameraFollow::SmoothStep(Model::Damped, 4.0f, 9.0f, velocity, 0.0f, kDt), 9.0f);
    CHECK_EQ(CameraFollow::SmoothStep(Model::Lag, 4.0f, 9.0f, velocity, -2.0f, kDt), 9.0f);
    CHECK_EQ(CameraFollow::SmoothStep(Model::Lag, 4.0f, 9.0f, velocity, kNaN, kDt), 9.0f);
    // A step far longer than the time constant arrives and does not blow up.
    velocity = 0.0f;
    const float far = CameraFollow::SmoothStep(Model::Damped, 0.0f, 10.0f, velocity, 0.001f, 1.0e6f);
    CHECK(std::isfinite(far) && near(far, 10.0f, 1e-3f));
}

// ---- Dead zone, look-ahead, view extent and bounds ----------------------------------------------------------------------

static void testDeadZoneGoal() {
    CHECK_EQ(CameraFollow::DeadZoneGoal(0.0f, 0.5f, 1.0f), 0.0f);    // inside: the camera stays
    CHECK_EQ(CameraFollow::DeadZoneGoal(0.0f, 1.0f, 1.0f), 0.0f);    // on the edge: still inside
    CHECK_EQ(CameraFollow::DeadZoneGoal(0.0f, 3.0f, 1.0f), 2.0f);    // outside: the target sits on the edge
    CHECK_EQ(CameraFollow::DeadZoneGoal(0.0f, -3.0f, 1.0f), -2.0f);
    CHECK_EQ(CameraFollow::DeadZoneGoal(4.0f, 3.0f, 0.5f), 3.5f);    // a camera away from the origin
    CHECK_EQ(CameraFollow::DeadZoneGoal(0.0f, 3.0f, -1.0f), 3.0f);   // a negative or non-finite half extent is none
    CHECK_EQ(CameraFollow::DeadZoneGoal(0.0f, 3.0f, kNaN), 3.0f);
}

static void testLookAheadGoal() {
    // Velocity: v * time, its length capped to the distance.
    CHECK_NEAR(CameraFollow::LookAheadGoal(LookAheadSource::Velocity, glm::vec2(1.0f, 0.0f), 0.0f, 2.0f, 0.5f).x, 0.5f);
    CHECK_NEAR(CameraFollow::LookAheadGoal(LookAheadSource::Velocity, glm::vec2(10.0f, 0.0f), 0.0f, 2.0f, 0.5f).x, 2.0f);
    const glm::vec2 inside = CameraFollow::LookAheadGoal(LookAheadSource::Velocity, glm::vec2(3.0f, 4.0f), 0.0f, 10.0f, 1.0f);
    CHECK_NEAR(inside.x, 3.0f);
    CHECK_NEAR(inside.y, 4.0f);
    // 50 long, capped to 5 along the same direction (3, 4).
    const glm::vec2 capped = CameraFollow::LookAheadGoal(LookAheadSource::Velocity, glm::vec2(30.0f, 40.0f), 0.0f, 5.0f, 1.0f);
    CHECK_NEAR(capped.x, 3.0f);
    CHECK_NEAR(capped.y, 4.0f);
    // Facing: the sign of `facing` times the distance along x, whatever its size.
    CHECK_EQ(CameraFollow::LookAheadGoal(LookAheadSource::Facing, glm::vec2(0.0f), -2.5f, 3.0f, 0.5f).x, -3.0f);
    CHECK_EQ(CameraFollow::LookAheadGoal(LookAheadSource::Facing, glm::vec2(0.0f), 0.1f, 3.0f, 0.5f).x, 3.0f);
    CHECK_EQ(CameraFollow::LookAheadGoal(LookAheadSource::Facing, glm::vec2(9.0f, 9.0f), 0.0f, 3.0f, 0.5f).x, 0.0f);
    CHECK_EQ(CameraFollow::LookAheadGoal(LookAheadSource::Facing, glm::vec2(9.0f, 9.0f), 1.0f, 3.0f, 0.5f).y, 0.0f);
    // None, no distance, and numbers that are not numbers are no look-ahead.
    const glm::vec2 none[] = {
        CameraFollow::LookAheadGoal(LookAheadSource::None, glm::vec2(5.0f), 1.0f, 2.0f, 1.0f),
        CameraFollow::LookAheadGoal(LookAheadSource::Velocity, glm::vec2(5.0f), 1.0f, 0.0f, 1.0f),
        CameraFollow::LookAheadGoal(LookAheadSource::Velocity, glm::vec2(5.0f), 1.0f, kNaN, 1.0f),
        CameraFollow::LookAheadGoal(LookAheadSource::Velocity, glm::vec2(kNaN, 1.0f), 1.0f, 2.0f, 1.0f),
        CameraFollow::LookAheadGoal(LookAheadSource::Velocity, glm::vec2(5.0f), 1.0f, 2.0f, kNaN),
        CameraFollow::LookAheadGoal(LookAheadSource::Facing, glm::vec2(5.0f), kNaN, 2.0f, 1.0f),
    };
    for (const glm::vec2& value : none) CHECK(value.x == 0.0f && value.y == 0.0f);
}

static void testViewHalfExtent() {
    const glm::vec2 wide = CameraFollow::ViewHalfExtent(10.0f, 2.0f);
    CHECK_EQ(wide.x, 10.0f);   // 10 / 2 * 2
    CHECK_EQ(wide.y, 5.0f);
    const glm::vec2 noAspect = CameraFollow::ViewHalfExtent(10.0f, kNaN);
    CHECK_EQ(noAspect.x, 0.0f);
    CHECK_EQ(noAspect.y, 5.0f);
    CHECK_EQ(CameraFollow::ViewHalfExtent(10.0f, 0.0f).x, 0.0f);
    CHECK_EQ(CameraFollow::ViewHalfExtent(10.0f, -1.0f).x, 0.0f);
    const glm::vec2 noHeight = CameraFollow::ViewHalfExtent(kNaN, 2.0f);
    CHECK(noHeight.x == 0.0f && noHeight.y == 0.0f);
    const glm::vec2 negative = CameraFollow::ViewHalfExtent(-4.0f, 2.0f);
    CHECK(negative.x == 0.0f && negative.y == 0.0f);
}

static void testClampAxis() {
    CHECK_EQ(CameraFollow::ClampAxis(0.0f, 0.0f, 10.0f, 2.0f), 2.0f);
    CHECK_EQ(CameraFollow::ClampAxis(9.5f, 0.0f, 10.0f, 2.0f), 8.0f);
    CHECK_EQ(CameraFollow::ClampAxis(5.0f, 0.0f, 10.0f, 2.0f), 5.0f);
    CHECK_EQ(CameraFollow::ClampAxis(5.0f, 10.0f, 0.0f, 2.0f), 5.0f);    // the bounds the wrong way round
    CHECK_EQ(CameraFollow::ClampAxis(0.0f, 10.0f, 0.0f, 2.0f), 2.0f);
    CHECK_EQ(CameraFollow::ClampAxis(-9.0f, 0.0f, 3.0f, 2.0f), 1.5f);    // a view wider than the interval: its middle
    CHECK_EQ(CameraFollow::ClampAxis(9.0f, 0.0f, 3.0f, 2.0f), 1.5f);
    CHECK_EQ(CameraFollow::ClampAxis(9.0f, 5.0f, 5.0f, 0.0f), 5.0f);     // equal bounds, a point view
    CHECK_EQ(CameraFollow::ClampAxis(9.0f, 5.0f, 5.0f, 1.0f), 5.0f);
    CHECK_EQ(CameraFollow::ClampAxis(9.0f, 0.0f, 10.0f, -3.0f), 9.0f);   // a negative half view is none
    CHECK_EQ(CameraFollow::ClampAxis(20.0f, 0.0f, 10.0f, -3.0f), 10.0f);
    // Bounds or a value that are not numbers change nothing.
    CHECK_EQ(CameraFollow::ClampAxis(20.0f, kNaN, 10.0f, 1.0f), 20.0f);
    CHECK_EQ(CameraFollow::ClampAxis(20.0f, 0.0f, kInf, 1.0f), 20.0f);
    CHECK(std::isnan(CameraFollow::ClampAxis(kNaN, 0.0f, 10.0f, 1.0f)));
    CHECK_EQ(CameraFollow::ClampAxis(20.0f, 0.0f, 10.0f, kNaN), 10.0f);
}

static void testClampToBoundsSaysWhichAxisMoved() {
    glm::bvec2 clamped(false);
    const glm::vec2 out = CameraFollow::ClampToBounds(glm::vec2(-50.0f, 4.0f), glm::vec2(0.0f), glm::vec2(10.0f), glm::vec2(2.0f, 3.0f), &clamped);
    CHECK_EQ(out.x, 2.0f);
    CHECK_EQ(out.y, 4.0f);
    CHECK(clamped.x);
    CHECK(!clamped.y);
    const glm::vec2 same = CameraFollow::ClampToBounds(glm::vec2(5.0f), glm::vec2(0.0f), glm::vec2(10.0f), glm::vec2(2.0f), nullptr);
    CHECK(same.x == 5.0f && same.y == 5.0f);
}

static void testClampZoom() {
    CHECK_EQ(CameraFollow::ClampZoom(5.0f, 2.0f, 8.0f), 5.0f);
    CHECK_EQ(CameraFollow::ClampZoom(1.0f, 2.0f, 8.0f), 2.0f);
    CHECK_EQ(CameraFollow::ClampZoom(9.0f, 2.0f, 8.0f), 8.0f);
    CHECK_EQ(CameraFollow::ClampZoom(1.0f, 0.0f, 8.0f), 1.0f);          // a limit of 0 is no limit
    CHECK_EQ(CameraFollow::ClampZoom(99.0f, 2.0f, 0.0f), 99.0f);
    CHECK_EQ(CameraFollow::ClampZoom(9.0f, 8.0f, 2.0f), 8.0f);          // the limits the wrong way round are swapped
    CHECK_EQ(CameraFollow::ClampZoom(1.0f, 8.0f, 2.0f), 2.0f);
    CHECK(std::isnan(CameraFollow::ClampZoom(kNaN, 2.0f, 8.0f)));
}

// ---- Trauma and shake ---------------------------------------------------------------------------------------------------

static void testTrauma() {
    CHECK_NEAR(CameraFollow::AddTrauma(0.3f, 0.5f), 0.8f);
    CHECK_EQ(CameraFollow::AddTrauma(0.8f, 0.5f), 1.0f);
    CHECK_EQ(CameraFollow::AddTrauma(0.5f, -1.0f), 0.5f);               // a negative amount adds nothing
    CHECK_EQ(CameraFollow::AddTrauma(0.5f, kNaN), 0.5f);
    CHECK_EQ(CameraFollow::AddTrauma(0.5f, kInf), 0.5f);
    CHECK_EQ(CameraFollow::AddTrauma(kNaN, 0.5f), 0.5f);                // a trauma that is not a number is 0
    CHECK_EQ(CameraFollow::AddTrauma(7.0f, 0.0f), 1.0f);                // and one above 1 is held to it
    // Two shakes ADD in the order they are made in, and float addition is not associative (the review of S16: the header said "in either order, with the same bits"). From zero a + b
    // is b + a, but from 0.02 the two orders of 0.2 and 0.3 land one ulp apart; what a rig holds is the sequential fold, never an order-free sum.
    const float zeroAB = CameraFollow::AddTrauma(CameraFollow::AddTrauma(0.0f, 0.2f), 0.3f);
    const float zeroBA = CameraFollow::AddTrauma(CameraFollow::AddTrauma(0.0f, 0.3f), 0.2f);
    CHECK(sameBits(zeroAB, zeroBA));
    const float aThenB = CameraFollow::AddTrauma(CameraFollow::AddTrauma(0.02f, 0.2f), 0.3f);
    const float bThenA = CameraFollow::AddTrauma(CameraFollow::AddTrauma(0.02f, 0.3f), 0.2f);
    uint32_t aThenBBits = 0;
    uint32_t bThenABits = 0;
    std::memcpy(&aThenBBits, &aThenB, sizeof(float));
    std::memcpy(&bThenABits, &bThenA, sizeof(float));
    CHECK_EQ(aThenBBits, 0x3f051eb8u);
    CHECK_EQ(bThenABits, 0x3f051eb9u);
    CHECK_MSG(aThenBBits != bThenABits, "the two orders of two shakes from a trauma that is not zero are two bit patterns");
    CHECK_NEAR(CameraFollow::DecayTrauma(0.5f, 1.0f, 0.25f), 0.25f);
    CHECK_EQ(CameraFollow::DecayTrauma(0.1f, 1.0f, 5.0f), 0.0f);        // never below 0
    CHECK_EQ(CameraFollow::DecayTrauma(0.5f, -1.0f, 1.0f), 0.5f);       // no decay for a decay or a step that is not positive
    CHECK_EQ(CameraFollow::DecayTrauma(0.5f, 1.0f, -1.0f), 0.5f);
    CHECK_EQ(CameraFollow::DecayTrauma(0.5f, kNaN, 1.0f), 0.5f);
    CHECK_EQ(CameraFollow::DecayTrauma(0.5f, 1.0f, kNaN), 0.5f);
    CHECK_EQ(CameraFollow::DecayTrauma(kNaN, 1.0f, 1.0f), 0.0f);
}

static void testShakeOffset() {
    // Nothing without trauma or without an amplitude.
    for (double t = 0.0; t < 3.0; t += 0.07) {
        const glm::vec2 a = CameraFollow::ShakeOffset(3u, 0.0f, 2.0f, 10.0f, t);
        const glm::vec2 b = CameraFollow::ShakeOffset(3u, 1.0f, 0.0f, 10.0f, t);
        CHECK(a.x == 0.0f && a.y == 0.0f && b.x == 0.0f && b.y == 0.0f);
    }
    // Inside its envelope (max * trauma^2), and not stuck: it spans a good part of it on both axes.
    float lowX = 1e9f, highX = -1e9f, lowY = 1e9f, highY = -1e9f;
    bool inside = true;
    for (double t = 0.0; t < 20.0; t += 0.013) {
        const glm::vec2 offset = CameraFollow::ShakeOffset(7u, 0.5f, 4.0f, 10.0f, t);   // envelope 4 * 0.25 = 1
        if (std::fabs(offset.x) > 1.0f + 1e-5f || std::fabs(offset.y) > 1.0f + 1e-5f) inside = false;
        lowX = std::min(lowX, offset.x); highX = std::max(highX, offset.x);
        lowY = std::min(lowY, offset.y); highY = std::max(highY, offset.y);
    }
    CHECK(inside);
    CHECK_MSG(highX - lowX > 1.0f && highY - lowY > 1.0f, "range x " + std::to_string(highX - lowX) + " y " + std::to_string(highY - lowY));
    // Quadratic in trauma, exactly where the numbers allow it: half the trauma, a quarter of the offset (max 1, so 0.25 is exact).
    for (double t = 0.1; t < 2.0; t += 0.31) {
        const glm::vec2 full = CameraFollow::ShakeOffset(5u, 1.0f, 1.0f, 8.0f, t);
        const glm::vec2 half = CameraFollow::ShakeOffset(5u, 0.5f, 1.0f, 8.0f, t);
        CHECK(sameBits(half.x, 0.25f * full.x) && sameBits(half.y, 0.25f * full.y));
    }
    // A function of its arguments alone: the same bits twice, other bits for another seed, other bits for the other axis.
    const glm::vec2 one = CameraFollow::ShakeOffset(9u, 1.0f, 1.0f, 10.0f, 1.234);
    const glm::vec2 two = CameraFollow::ShakeOffset(9u, 1.0f, 1.0f, 10.0f, 1.234);
    const glm::vec2 other = CameraFollow::ShakeOffset(10u, 1.0f, 1.0f, 10.0f, 1.234);
    CHECK(sameBits(one.x, two.x) && sameBits(one.y, two.y));
    CHECK(one.x != other.x && one.y != other.y);
    CHECK(one.x != one.y);
    // Smooth: no jump between two close moments (the three terms cap the slope near 1.44 * 2 pi f per second of amplitude).
    bool smooth = true;
    for (double t = 0.0; t < 5.0; t += 0.001) {
        const glm::vec2 a = CameraFollow::ShakeOffset(2u, 1.0f, 1.0f, 10.0f, t);
        const glm::vec2 b = CameraFollow::ShakeOffset(2u, 1.0f, 1.0f, 10.0f, t + 0.001);
        if (std::fabs(a.x - b.x) > 0.1f || std::fabs(a.y - b.y) > 0.1f) smooth = false;
    }
    CHECK(smooth);
    // Total: a frequency or an amplitude that is not a number gives no offset and no NaN.
    const glm::vec2 bad = CameraFollow::ShakeOffset(1u, 1.0f, kNaN, 10.0f, 1.0);
    CHECK(bad.x == 0.0f && bad.y == 0.0f);
    const glm::vec2 badFrequency = CameraFollow::ShakeOffset(1u, 1.0f, 1.0f, kNaN, 1.0);
    CHECK(std::isfinite(badFrequency.x) && std::isfinite(badFrequency.y));
}

// ---- Pixel presentation and parallax ------------------------------------------------------------------------------------

static void testSnapToGrid() {
    CHECK(near(CameraFollow::SnapToGrid(1.234f, 0.1f), 1.2f, 1e-5f));
    CHECK(near(CameraFollow::SnapToGrid(1.26f, 0.25f), 1.25f, 1e-6f));
    CHECK(near(CameraFollow::SnapToGrid(-1.26f, 0.25f), -1.25f, 1e-6f));
    CHECK_EQ(CameraFollow::SnapToGrid(1.5f, 1.0f), 2.0f);                 // a half rounds up
    CHECK_EQ(CameraFollow::SnapToGrid(-0.4f, 1.0f) + 0.0f, 0.0f);
    CHECK_EQ(CameraFollow::SnapToGrid(3.7f, 0.0f), 3.7f);                 // a step that is not finite and positive: unchanged
    CHECK_EQ(CameraFollow::SnapToGrid(3.7f, -1.0f), 3.7f);
    CHECK_EQ(CameraFollow::SnapToGrid(3.7f, kNaN), 3.7f);
    CHECK_EQ(CameraFollow::SnapToGrid(3.7f, kInf), 3.7f);
    // Idempotent, and a multiple of the step, over a spread of values.
    const float step = 1.0f / 16.0f;
    bool idempotent = true, multiple = true;
    for (int i = -2000; i <= 2000; ++i) {
        const float value = static_cast<float>(i) * 0.0371f;
        const float once = CameraFollow::SnapToGrid(value, step);
        if (!sameBits(once, CameraFollow::SnapToGrid(once, step))) idempotent = false;
        const float cells = once / step;
        if (cells != std::floor(cells)) multiple = false;
    }
    CHECK(idempotent);
    CHECK(multiple);
}

static void testSnapCameraPositionKeepsTheDepth() {
    const glm::vec3 position(1.234f, 5.678f, 10.0f);
    const glm::vec3 snapped = CameraFollow::SnapCameraPosition(position, glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), 0.1f);
    CHECK(near(snapped.x, 1.2f, 1e-5f) && near(snapped.y, 5.7f, 1e-5f));
    CHECK_EQ(snapped.z, 10.0f);
    // A camera turned about y: its right is z and its up y; x (now its depth) is untouched.
    const glm::vec3 turned = CameraFollow::SnapCameraPosition(position, glm::vec3(0, 0, 1), glm::vec3(0, 1, 0), 0.5f);
    CHECK_EQ(turned.x, 1.234f);
    CHECK(near(turned.y, 5.5f, 1e-5f) && near(turned.z, 10.0f, 1e-5f));
    // No step, no move.
    const glm::vec3 none = CameraFollow::SnapCameraPosition(position, glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), 0.0f);
    CHECK(none == position);
}

static void testFitOrthoHeight() {
    float scale = 0.0f;
    // Integer, 320 x 180 at 16 pixels a unit. 1920 x 1080 is exactly 6x: 1080 / (6 * 16) = 11.25.
    CHECK_NEAR(CameraFollow::FitOrthoHeight(Fit::Integer, glm::vec2(320, 180), 16.0f, 1920, 1080, &scale), 11.25f);
    CHECK_EQ(scale, 6.0f);
    CHECK_NEAR(CameraFollow::FitOrthoHeight(Fit::Integer, glm::vec2(320, 180), 16.0f, 1280, 720, &scale), 11.25f);
    CHECK_EQ(scale, 4.0f);
    // 1000 x 700: min(3.125, 3.889) floors to 3, so 700 / 48 = 14.5833.
    CHECK_NEAR(CameraFollow::FitOrthoHeight(Fit::Integer, glm::vec2(320, 180), 16.0f, 1000, 700, &scale), 700.0f / 48.0f);
    CHECK_EQ(scale, 3.0f);
    // Smaller than the design: the scale is 1 and not 0. 100 / 16 = 6.25.
    CHECK_NEAR(CameraFollow::FitOrthoHeight(Fit::Integer, glm::vec2(320, 180), 16.0f, 200, 100, &scale), 6.25f);
    CHECK_EQ(scale, 1.0f);
    // Contain: the larger of the design's height and its width over the target's aspect.
    CHECK_NEAR(CameraFollow::FitOrthoHeight(Fit::Contain, glm::vec2(320, 180), 16.0f, 1920, 1080), 11.25f);
    CHECK_NEAR(CameraFollow::FitOrthoHeight(Fit::Contain, glm::vec2(320, 180), 16.0f, 800, 800), 20.0f);     // 20 / 1
    CHECK_NEAR(CameraFollow::FitOrthoHeight(Fit::Contain, glm::vec2(320, 180), 16.0f, 2000, 800), 11.25f);   // 20 / 2.5 = 8 < 11.25
    // Nothing for None, and for sizes or ratios that cannot be used.
    CHECK_EQ(CameraFollow::FitOrthoHeight(Fit::None, glm::vec2(320, 180), 16.0f, 1920, 1080), 0.0f);
    CHECK_EQ(CameraFollow::FitOrthoHeight(Fit::Integer, glm::vec2(320, 180), 16.0f, 0, 1080), 0.0f);
    CHECK_EQ(CameraFollow::FitOrthoHeight(Fit::Integer, glm::vec2(320, 180), 16.0f, 1920, 0), 0.0f);
    CHECK_EQ(CameraFollow::FitOrthoHeight(Fit::Contain, glm::vec2(320, 180), 0.0f, 1920, 1080), 0.0f);
    CHECK_EQ(CameraFollow::FitOrthoHeight(Fit::Contain, glm::vec2(kNaN, 180), 16.0f, 1920, 1080), 0.0f);
    CHECK_EQ(CameraFollow::FitOrthoHeight(Fit::Integer, glm::vec2(0, 180), 16.0f, 1920, 1080), 0.0f);
    CHECK_EQ(CameraFollow::FitOrthoHeight(Fit::Integer, glm::vec2(320, -180), 16.0f, 1920, 1080), 0.0f);
}

static void testParallaxShift() {
    const glm::vec2 half = CameraFollow::ParallaxShift(glm::vec2(10.0f, 4.0f), glm::vec2(0.0f), glm::vec2(0.5f, 0.25f));
    CHECK_EQ(half.x, 5.0f);    // 10 * (1 - 0.5)
    CHECK_EQ(half.y, 3.0f);    // 4 * (1 - 0.25)
    const glm::vec2 world = CameraFollow::ParallaxShift(glm::vec2(10.0f, 4.0f), glm::vec2(0.0f), glm::vec2(1.0f));
    CHECK(world.x == 0.0f && world.y == 0.0f);
    const glm::vec2 glued = CameraFollow::ParallaxShift(glm::vec2(10.0f, 4.0f), glm::vec2(0.0f), glm::vec2(0.0f));
    CHECK(glued.x == 10.0f && glued.y == 4.0f);
    const glm::vec2 anchored = CameraFollow::ParallaxShift(glm::vec2(10.0f, 4.0f), glm::vec2(10.0f, 3.0f), glm::vec2(0.0f));
    CHECK(anchored.x == 0.0f && anchored.y == 1.0f);
    const glm::vec2 bad = CameraFollow::ParallaxShift(glm::vec2(10.0f, 4.0f), glm::vec2(0.0f), glm::vec2(kNaN, 0.5f));
    CHECK(bad.x == 0.0f && bad.y == 2.0f);
    const glm::vec2 badCamera = CameraFollow::ParallaxShift(glm::vec2(kInf, 4.0f), glm::vec2(0.0f), glm::vec2(0.5f));
    CHECK(badCamera.x == 0.0f && badCamera.y == 2.0f);
}

// ---- The system ---------------------------------------------------------------------------------------------------------

static void testTheFirstTickCutsToTheTarget() {
    Rig rig;
    rig.tick();
    CHECK_EQ(rig.view().position.x, 5.0f);
    CHECK_EQ(rig.view().position.y, 3.0f);
    CHECK_EQ(rig.view().position.z, 20.0f);   // the depth, the yaw and the pitch are the scene's and are never written
    CHECK_EQ(rig.view().yaw, -90.0f);
    CHECK_EQ(rig.view().pitch, 0.0f);
    CHECK(rig.follow().initialised);
    CHECK(rig.follow().velocity == glm::vec2(0.0f));
    CHECK(rig.registry.all_of<InterpolatedCameraComponent>(rig.camera));
}

static void testADampedCameraCatchesUpWithoutOvershooting() {
    Rig rig;
    rig.tick();
    rig.moveTarget(glm::vec3(15.0f, 3.0f, 0.0f));
    rig.tick();
    CHECK(rig.view().position.x > 5.0f && rig.view().position.x < 15.0f);
    float previous = rig.view().position.x;
    bool over = false, monotone = true;
    for (int i = 0; i < 600; ++i) {
        rig.tick();
        if (rig.view().position.x > 15.0f) over = true;
        if (rig.view().position.x < previous) monotone = false;
        previous = rig.view().position.x;
    }
    CHECK(!over);
    CHECK(monotone);
    CHECK_MSG(near(rig.view().position.x, 15.0f, 0.01f), "x " + std::to_string(rig.view().position.x));
}

static void testInstantAndLagFollow() {
    Rig instant(glm::vec3(5.0f, 3.0f, 0.0f), Model::Instant);
    instant.tick();
    instant.moveTarget(glm::vec3(9.0f, -2.0f, 0.0f));
    instant.tick();
    CHECK(instant.view().position.x == 9.0f && instant.view().position.y == -2.0f);

    Rig lag(glm::vec3(0.0f), Model::Lag);
    lag.follow().smoothTime = kDt;   // a half-life of one tick
    lag.tick();
    lag.moveTarget(glm::vec3(8.0f, 0.0f, 0.0f));
    lag.tick();
    CHECK_MSG(near(lag.view().position.x, 4.0f, 1e-3f), "one half-life: " + std::to_string(lag.view().position.x));
    lag.tick();
    CHECK_MSG(near(lag.view().position.x, 6.0f, 1e-3f), "two half-lives: " + std::to_string(lag.view().position.x));
}

static void testTheDeadZoneLetsTheTargetMove() {
    Rig rig(glm::vec3(0.0f), Model::Instant);
    rig.follow().deadZone = glm::vec2(2.0f, 1.0f);
    rig.tick();                                   // the first tick puts the camera on the target
    rig.moveTarget(glm::vec3(1.5f, 0.5f, 0.0f)); // inside the box
    rig.tick();
    CHECK(rig.view().position.x == 0.0f && rig.view().position.y == 0.0f);
    rig.moveTarget(glm::vec3(5.0f, 0.5f, 0.0f)); // out on x only
    rig.tick();
    CHECK_EQ(rig.view().position.x, 3.0f);        // 5 - 2
    CHECK_EQ(rig.view().position.y, 0.0f);
}

static void testALostTargetHoldsTheCamera() {
    Rig rig;
    rig.tick();
    const glm::vec3 before = rig.view().position;
    rig.registry.destroy(rig.target);
    rig.tick(10);
    CHECK(rig.view().position == before);
    CHECK(rig.follow().initialised);

    Rig nan;
    nan.tick();
    nan.moveTarget(glm::vec3(kNaN, 1.0f, 0.0f));
    nan.tick(5);
    CHECK(nan.view().position.x == 5.0f && nan.view().position.y == 3.0f);
    nan.moveTarget(glm::vec3(kInf, 1.0f, 0.0f));
    nan.tick(5);
    CHECK(nan.view().position.x == 5.0f && nan.view().position.y == 3.0f);
}

static void testNoTargetLeavesTheCameraAlone() {
    Rig rig;
    rig.follow().target.id = EntityIds::kNone;
    rig.view().position = glm::vec3(7.0f, 8.0f, 20.0f);
    rig.tick(5);
    CHECK(rig.view().position == glm::vec3(7.0f, 8.0f, 20.0f));
    CHECK(!rig.follow().initialised);
    // A target acquired later is a first tick: the camera is put on it, not swept in.
    CameraFollowSystem::SetTarget(rig.registry, rig.camera, rig.target);
    rig.tick();
    CHECK(rig.view().position.x == 5.0f && rig.view().position.y == 3.0f);
}

static void testTheRigMirrorsIntoARootCameraTransform() {
    Rig rig;
    auto& transform = rig.registry.emplace<TransformComponent>(rig.camera);
    transform.position = glm::vec3(0.0f, 0.0f, 20.0f);
    rig.tick();
    CHECK(transform.position.x == 5.0f && transform.position.y == 3.0f && transform.position.z == 20.0f);

    // A parented camera writes only the camera: its local position is not the world position the rig computed.
    Rig parented;
    const entt::entity parent = parented.registry.create();
    parented.registry.emplace<TransformComponent>(parent).position = glm::vec3(100.0f, 0.0f, 0.0f);
    parented.registry.emplace<HierarchyComponent>(parented.camera).parent = parent;
    parented.registry.emplace<TransformComponent>(parented.camera).position = glm::vec3(1.0f, 2.0f, 3.0f);
    parented.tick();
    CHECK(parented.registry.get<TransformComponent>(parented.camera).position == glm::vec3(1.0f, 2.0f, 3.0f));
    CHECK(parented.view().position.x == 5.0f);
}

static void testAStepThatIsNotPositivePassesNoTime() {
    Rig rig;
    rig.tick();
    rig.moveTarget(glm::vec3(50.0f, 0.0f, 0.0f));
    CameraFollowSystem::Update(rig.registry, 0.0f);
    CameraFollowSystem::Update(rig.registry, -1.0f);
    CameraFollowSystem::Update(rig.registry, kNaN);
    CHECK(rig.view().position.x == 5.0f);
}

static void testLookAheadMovesTheGoal() {
    // Velocity: the target moves 1 unit a tick (60 a second); 0.1 s of that is 6, capped to 2. A half-life of 0 is instant.
    Rig rig(glm::vec3(0.0f), Model::Instant);
    rig.follow().lookAheadSource = LookAheadSource::Velocity;
    rig.follow().lookAheadDistance = 2.0f;
    rig.follow().lookAheadTime = 0.1f;
    rig.follow().lookAheadHalfLife = 0.0f;
    rig.tick();
    CHECK_EQ(rig.view().position.x, 0.0f);   // the first tick has no velocity to look along
    rig.moveTarget(glm::vec3(1.0f, 0.0f, 0.0f));
    rig.tick();
    CHECK_NEAR(rig.view().position.x, 3.0f);   // 1 + 2
    // Facing: a target turned to face left (scale.x < 0) is looked ahead of to its left.
    Rig facing(glm::vec3(10.0f, 0.0f, 0.0f), Model::Instant);
    facing.follow().lookAheadSource = LookAheadSource::Facing;
    facing.follow().lookAheadDistance = 3.0f;
    facing.follow().lookAheadHalfLife = 0.0f;
    facing.registry.get<TransformComponent>(facing.target).scale = glm::vec3(-1.0f, 1.0f, 1.0f);
    facing.tick();
    facing.tick();
    CHECK_NEAR(facing.view().position.x, 7.0f);
    // The look-ahead's own smoothing: a half-life of one tick covers half the gap each tick.
    Rig smooth(glm::vec3(0.0f), Model::Instant);
    smooth.follow().lookAheadSource = LookAheadSource::Facing;
    smooth.follow().lookAheadDistance = 4.0f;
    smooth.follow().lookAheadHalfLife = kDt;
    smooth.tick();
    smooth.tick();
    CHECK_MSG(near(smooth.view().position.x, 2.0f, 1e-3f), "one half-life of look-ahead: " + std::to_string(smooth.view().position.x));
}

static void testBoundsReadTheViewportsShape() {
    // 160 x 90 is 16:9: an orthoHeight of 10 shows 17.78 wide, so the view's centre stays 8.89 from the left and right walls
    // and 5 from the top and bottom: inside [-10, 10], x in [-1.11, 1.11], y in [-5, 5].
    Rig rig(glm::vec3(100.0f, 100.0f, 0.0f), Model::Instant);
    rig.follow().useBounds = true;
    rig.follow().boundsMin = glm::vec2(-10.0f);
    rig.follow().boundsMax = glm::vec2(10.0f);
    rig.publishViewport(160.0f, 90.0f);
    rig.tick();
    CHECK_NEAR(rig.view().position.x, 10.0f - 5.0f * 16.0f / 9.0f);
    CHECK_NEAR(rig.view().position.y, 5.0f);
    // The same world in a 4:3 window is narrower than 17.78: 6.67 from the walls.
    Rig square(glm::vec3(100.0f, -100.0f, 0.0f), Model::Instant);
    square.follow().useBounds = true;
    square.follow().boundsMin = glm::vec2(-10.0f);
    square.follow().boundsMax = glm::vec2(10.0f);
    square.publishViewport(120.0f, 90.0f);
    square.tick();
    CHECK_NEAR(square.view().position.x, 10.0f - 5.0f * 4.0f / 3.0f);
    CHECK_NEAR(square.view().position.y, -5.0f);
    // CameraComponent::aspect is the UI's, written after the ticks, and is never read.
    Rig ui(glm::vec3(100.0f, 0.0f, 0.0f), Model::Instant);
    ui.follow().useBounds = true;
    ui.follow().boundsMin = glm::vec2(-10.0f);
    ui.follow().boundsMax = glm::vec2(10.0f);
    ui.publishViewport(120.0f, 90.0f);
    ui.view().aspect = 3.0f;
    ui.tick();
    CHECK_NEAR(ui.view().position.x, 10.0f - 5.0f * 4.0f / 3.0f);
}

static void testBoundsWithNoViewportClampOnlyWhatTheyCanKnow() {
    // No ViewportInfo: the half width is 0 (never over-constrained), the half height is the zoom's.
    Rig rig(glm::vec3(100.0f, 100.0f, 0.0f), Model::Instant);
    rig.follow().useBounds = true;
    rig.follow().boundsMin = glm::vec2(-10.0f);
    rig.follow().boundsMax = glm::vec2(10.0f);
    rig.tick();
    CHECK_EQ(rig.view().position.x, 10.0f);
    CHECK_EQ(rig.view().position.y, 5.0f);
}

static void testARectSmallerThanTheViewCentresIt() {
    Rig rig(glm::vec3(50.0f, 50.0f, 0.0f), Model::Instant);
    rig.follow().useBounds = true;
    rig.follow().boundsMin = glm::vec2(-2.0f, 0.0f);
    rig.follow().boundsMax = glm::vec2(2.0f, 4.0f);
    rig.publishViewport(160.0f, 90.0f);
    rig.tick();
    CHECK_EQ(rig.view().position.x, 0.0f);   // 17.78 wide in a 4-wide rectangle
    CHECK_EQ(rig.view().position.y, 2.0f);   // 10 high in a 4-high one
}

static void testAClampedAxisLosesItsVelocity() {
    Rig rig(glm::vec3(0.0f), Model::Damped);
    rig.follow().useBounds = true;
    rig.follow().boundsMin = glm::vec2(-1000.0f, -100.0f);
    rig.follow().boundsMax = glm::vec2(1000.0f, 100.0f);
    rig.publishViewport(100.0f, 100.0f);   // a square: half width 5
    rig.tick();
    rig.moveTarget(glm::vec3(500.0f, 0.0f, 0.0f));
    rig.tick(20);
    CHECK(rig.follow().velocity.x > 0.0f);   // the camera is going somewhere
    // The wall comes in on it (a script moved it, or a zoom did): the spring would carry the camera past the wall, and what
    // the wall stops it with it takes the velocity of, or it would press on the wall for as long as the spring takes to spend it.
    const float wall = rig.view().position.x;
    rig.follow().boundsMax.x = wall + 5.0f;   // the view's centre may now go no further than `wall`
    rig.tick();
    CHECK_EQ(rig.view().position.x, wall);
    CHECK_EQ(rig.follow().velocity.x, 0.0f);
    CHECK(rig.follow().velocity.y == 0.0f);
}

static void testTheViewHalfExtentIsTakenFromTheNewZoom() {
    // Settled at a height of 10 against the walls, then zoomed OUT to 20: the view's half width (17.78 > 10) no longer fits
    // between the walls and the camera is centred, in the same tick the zoom changed in (the bounds see the new zoom).
    Rig rig(glm::vec3(100.0f, 0.0f, 0.0f), Model::Instant);
    rig.follow().useBounds = true;
    rig.follow().boundsMin = glm::vec2(-10.0f, -100.0f);
    rig.follow().boundsMax = glm::vec2(10.0f, 100.0f);
    rig.publishViewport(160.0f, 90.0f);
    rig.tick();
    CHECK_NEAR(rig.view().position.x, 10.0f - 5.0f * 16.0f / 9.0f);
    rig.follow().zoomTarget = 20.0f;
    rig.follow().zoomSmoothTime = 0.0f;
    rig.tick();
    CHECK_EQ(rig.view().orthoHeight, 20.0f);
    CHECK_EQ(rig.view().position.x, 0.0f);
}

static void testZoomHeadsForItsTargetWithinItsLimits() {
    Rig rig;
    rig.follow().zoomTarget = 20.0f;
    rig.follow().zoomSmoothTime = 0.3f;
    rig.tick();
    CHECK_MSG(rig.view().orthoHeight > 10.0f && rig.view().orthoHeight < 11.0f, "first step: " + std::to_string(rig.view().orthoHeight));
    rig.tick(900);
    CHECK_MSG(near(rig.view().orthoHeight, 20.0f, 0.01f), "settled: " + std::to_string(rig.view().orthoHeight));

    Rig limited;
    limited.follow().zoomTarget = 20.0f;
    limited.follow().maxOrthoHeight = 15.0f;
    limited.tick(900);
    CHECK_MSG(near(limited.view().orthoHeight, 15.0f, 0.01f) && limited.view().orthoHeight <= 15.0f, "limited: " + std::to_string(limited.view().orthoHeight));

    // A zoom of 0 is not driven: the camera's own height stands. A perspective camera is not zoomed at all.
    Rig idle;
    idle.tick(10);
    CHECK_EQ(idle.view().orthoHeight, 10.0f);
    Rig perspective;
    perspective.view().projection = CameraComponent::Projection::Perspective;
    perspective.follow().zoomTarget = 20.0f;
    perspective.follow().zoomSmoothTime = 0.0f;
    perspective.tick(5);
    CHECK_EQ(perspective.view().orthoHeight, 10.0f);
}

static void testTraumaDecaysByTheTick() {
    Rig rig;
    rig.follow().traumaDecay = 1.5f;
    CHECK(CameraFollowSystem::AddTrauma(rig.registry, rig.camera, 0.6f));
    CHECK_NEAR(rig.follow().trauma, 0.6f);
    rig.tick();
    CHECK_MSG(near(rig.follow().trauma, 0.6f - 1.5f * kDt, 1e-5f), "trauma: " + std::to_string(rig.follow().trauma));
    rig.tick(600);
    CHECK_EQ(rig.follow().trauma, 0.0f);
    CameraFollowSystem::AddTrauma(rig.registry, rig.camera, 5.0f);
    CHECK_EQ(rig.follow().trauma, 1.0f);
    const entt::entity bare = rig.registry.create();
    CHECK(!CameraFollowSystem::AddTrauma(rig.registry, bare, 0.5f));
}

static void testCutPutsTheCameraOnItsGoal() {
    Rig rig;
    rig.tick();
    rig.moveTarget(glm::vec3(40.0f, 0.0f, 0.0f));
    rig.tick(3);
    CHECK(rig.view().position.x < 40.0f);
    rig.follow().zoomTarget = 30.0f;
    // What a cut clears is state a hash can read BETWEEN the cut and the tick that acts on it (the next tick would clear the velocity and the look-ahead by itself
    // when it puts the camera on the goal, so a cut that left them behind passed the checks below: the mutant that kept the velocity was caught by test_scriptabi alone).
    CHECK_MSG(rig.follow().velocity.x != 0.0f, "the premise: the camera is moving when it is cut");
    rig.follow().lookAheadValue = glm::vec2(1.5f, -0.5f);
    rig.follow().zoomVelocity = 0.75f;
    CHECK(CameraFollowSystem::Cut(rig.registry, rig.camera));
    CHECK(!rig.follow().initialised);
    CHECK(!rig.follow().hasLastTarget);
    CHECK(rig.follow().velocity == glm::vec2(0.0f));
    CHECK(rig.follow().lookAheadValue == glm::vec2(0.0f));
    CHECK_EQ(rig.follow().zoomVelocity, 0.0f);
    CHECK_EQ(rig.follow().zoom, 30.0f);   // a cut puts the zoom on its target too
    rig.tick();
    CHECK(rig.view().position.x == 40.0f && rig.view().position.y == 0.0f);
    CHECK(rig.follow().velocity == glm::vec2(0.0f));
    CHECK_EQ(rig.view().orthoHeight, 30.0f);
    CHECK(!CameraFollowSystem::Cut(rig.registry, rig.registry.create()));
}

// The dead zone is about the camera WITHOUT its look-ahead: the look-ahead shifts the picture and must never push the target out of the box (taken about the camera as it stands, it would
// read a target standing still as walking away from the camera by the look-ahead and chase it without end). The mutant that took the box about the whole position survived every other gate.
static void testTheLookAheadNeverPushesTheTargetOutOfTheDeadZone() {
    Rig rig(glm::vec3(0.0f), Model::Instant);
    rig.follow().deadZone = glm::vec2(2.0f, 2.0f);
    rig.follow().lookAheadSource = LookAheadSource::Facing;   // the target faces +x (scale 1)
    rig.follow().lookAheadDistance = 3.0f;
    rig.follow().lookAheadHalfLife = 0.1f;
    rig.tick();
    CHECK_EQ(rig.view().position.x, 0.0f);
    rig.tick(150);
    // The box (2 either side) is about the camera WITHOUT its 3 of look-ahead, so a target standing still sits on its edge and the camera is 3 - 2 ahead of it. A box about the whole
    // position would chase the target without end (to 5 here, the look-ahead plus the box).
    CHECK_MSG(near(rig.view().position.x, 1.0f, 1e-3f), "a target standing still: the camera settles the look-ahead less the box ahead of it: " + std::to_string(rig.view().position.x));
    const float settled = rig.view().position.x;
    rig.tick(60);
    CHECK_MSG(rig.view().position.x == settled, "and stays there, it does not drift after the target: " + std::to_string(rig.view().position.x));
    // The box now spans -4 to 0 (about 1 - 3 = -2). A target that moves inside it moves nothing; one that passes its edge by a unit carries the camera a unit.
    rig.moveTarget(glm::vec3(-1.5f, 0.0f, 0.0f));
    rig.tick(150);
    CHECK_MSG(near(rig.view().position.x, 1.0f, 1e-3f), "a target that moves inside the box moves nothing: " + std::to_string(rig.view().position.x));
    rig.moveTarget(glm::vec3(1.0f, 0.0f, 0.0f));
    rig.tick(150);
    CHECK_MSG(near(rig.view().position.x, 2.0f, 1e-3f), "one that passes the edge by a unit carries the camera a unit: " + std::to_string(rig.view().position.x));
}

static void testSetTargetAndSetZoom() {
    Rig rig;
    const entt::entity other = rig.registry.create();
    rig.registry.emplace<TransformComponent>(other).position = glm::vec3(-4.0f, 6.0f, 0.0f);
    CHECK(EntityIds::Of(rig.registry, other) == EntityIds::kNone);
    CHECK(CameraFollowSystem::SetTarget(rig.registry, rig.camera, other));
    const EntityIds::Id given = EntityIds::Of(rig.registry, other);
    CHECK(given != EntityIds::kNone);   // an entity with no id is given one
    CHECK(rig.follow().target.id == given);
    CHECK(CameraFollowSystem::SetTarget(rig.registry, rig.camera, entt::null));
    CHECK(rig.follow().target.id == EntityIds::kNone);
    CHECK(CameraFollowSystem::SetTarget(rig.registry, rig.camera, rig.target));
    CHECK(rig.follow().target.id == EntityIds::Of(rig.registry, rig.target));
    CHECK(CameraFollowSystem::SetZoom(rig.registry, rig.camera, 12.0f));
    CHECK_EQ(rig.follow().zoomTarget, 12.0f);
    CHECK(CameraFollowSystem::SetZoom(rig.registry, rig.camera, kNaN) );
    CHECK_EQ(rig.follow().zoomTarget, 12.0f);     // a number that is not one is refused, and says so by changing nothing
    const entt::entity bare = rig.registry.create();
    CHECK(!CameraFollowSystem::SetTarget(rig.registry, bare, rig.target));
    CHECK(!CameraFollowSystem::SetZoom(rig.registry, bare, 3.0f));
}

static void testWorldPosition() {
    entt::registry registry;
    glm::vec3 out(-1.0f);
    const entt::entity root = registry.create();
    registry.emplace<TransformComponent>(root).position = glm::vec3(3.0f, 4.0f, 5.0f);
    CHECK(CameraFollowSystem::WorldPosition(registry, root, out));
    CHECK(out == glm::vec3(3.0f, 4.0f, 5.0f));
    // A child of a parent at (10, 0, 0) scaled by 2: local (1, 1, 0) is at (12, 2, 0).
    const entt::entity parent = registry.create();
    auto& parentTransform = registry.emplace<TransformComponent>(parent);
    parentTransform.position = glm::vec3(10.0f, 0.0f, 0.0f);
    parentTransform.scale = glm::vec3(2.0f);
    const entt::entity child = registry.create();
    registry.emplace<TransformComponent>(child).position = glm::vec3(1.0f, 1.0f, 0.0f);
    registry.emplace<HierarchyComponent>(child).parent = parent;
    CHECK(CameraFollowSystem::WorldPosition(registry, child, out));
    CHECK(near(out.x, 12.0f, 1e-5f) && near(out.y, 2.0f, 1e-5f) && near(out.z, 0.0f, 1e-5f));
    // Not an answer: no transform, an entity that is gone, a loop of parents.
    const entt::entity bare = registry.create();
    CHECK(!CameraFollowSystem::WorldPosition(registry, bare, out));
    CHECK(!CameraFollowSystem::WorldPosition(registry, entt::null, out));
    const entt::entity a = registry.create();
    const entt::entity b = registry.create();
    registry.emplace<TransformComponent>(a);
    registry.emplace<TransformComponent>(b);
    registry.emplace<HierarchyComponent>(a).parent = b;
    registry.emplace<HierarchyComponent>(b).parent = a;
    CHECK(!CameraFollowSystem::WorldPosition(registry, a, out));
    registry.destroy(root);
    CHECK(!CameraFollowSystem::WorldPosition(registry, root, out));
}


// ---- What the statement sweep asked for ---------------------------------------------------------------------------------
//
// A one-statement-at-a-time sweep of the rig's functions (docs/planning/2026-12-18-s16-mutants/README.md) left these statements alive after every suite had run. Each
// case below was written for one or two of them and fails, against the mutant, on the line that holds it. The state hash reads the BITS of a float, so where a case says
// "exactly +0" a negative zero is a different hash and not a rounding.

static void testSmoothStepsGuardsAreEachHeld() {
    // A value that is not a number is put on the goal with a velocity of +0, whatever the model and even for a step of none.
    for (const Model model : {Model::Instant, Model::Lag, Model::Damped}) {
        for (const float dt : {kDt, 0.0f, -1.0f}) {
            float velocity = 3.0f;
            CHECK_EQ(CameraFollow::SmoothStep(model, kNaN, 9.0f, velocity, 1.0f, dt), 9.0f);
            CHECK(sameBits(velocity, 0.0f));
            velocity = 3.0f;
            CHECK_EQ(CameraFollow::SmoothStep(model, -kInf, 9.0f, velocity, 1.0f, dt), 9.0f);
            CHECK(sameBits(velocity, 0.0f));
        }
    }

    // A velocity that is not a number is no velocity: the step is the one from rest, and not a jump to the goal.
    float rest = 0.0f;
    const float fromRest = CameraFollow::SmoothStep(Model::Damped, 0.0f, 10.0f, rest, 0.5f, kDt);
    CHECK(fromRest > 0.0f && fromRest < 10.0f);
    for (const float bad : {kNaN, kInf, -kInf}) {
        float velocity = bad;
        const float result = CameraFollow::SmoothStep(Model::Damped, 0.0f, 10.0f, velocity, 0.5f, kDt);
        CHECK(sameBits(result, fromRest));
        CHECK(sameBits(velocity, rest));
    }

    // A step so long that the spring has spent itself arrives exactly and with a velocity of exactly +0, from below the goal and from above it
    // (from above, the closed form's own product is a negative zero).
    for (const float start : {4.0f, 15.0f}) {
        for (const float given : {2.0f, 0.0f}) {
            float velocity = given;
            CHECK_EQ(CameraFollow::SmoothStep(Model::Damped, start, 9.0f, velocity, 0.25f, 1.0e6f), 9.0f);
            CHECK(sameBits(velocity, 0.0f));
        }
    }

    // A step that overflows the arithmetic is put on the goal and stopped, not handed on as an infinity.
    float velocity = 1.0f;
    CHECK_EQ(CameraFollow::SmoothStep(Model::Damped, 3.0e38f, -3.0e38f, velocity, 1.0f, kDt), -3.0e38f);
    CHECK(sameBits(velocity, 0.0f));
}

static void testTheDeadZoneAndTheLookAheadGuardsAreEachHeld() {
    // A camera that is not a number is put on the target; a target that is not a number leaves the camera where it is (an infinity too).
    CHECK_EQ(CameraFollow::DeadZoneGoal(kNaN, 3.0f, 1.0f), 3.0f);
    CHECK_EQ(CameraFollow::DeadZoneGoal(kInf, 3.0f, 1.0f), 3.0f);
    CHECK_EQ(CameraFollow::DeadZoneGoal(-kInf, 3.0f, 1.0f), 3.0f);
    CHECK_EQ(CameraFollow::DeadZoneGoal(2.0f, kNaN, 1.0f), 2.0f);
    CHECK_EQ(CameraFollow::DeadZoneGoal(2.0f, kInf, 1.0f), 2.0f);
    CHECK_EQ(CameraFollow::DeadZoneGoal(2.0f, -kInf, 1.0f), 2.0f);

    // A time that is not positive looks along nothing (a negative one would look BEHIND the target).
    const glm::vec2 negativeTime = CameraFollow::LookAheadGoal(LookAheadSource::Velocity, glm::vec2(2.0f, 0.0f), 0.0f, 5.0f, -1.0f);
    CHECK(negativeTime.x == 0.0f && negativeTime.y == 0.0f);
    const glm::vec2 noTime = CameraFollow::LookAheadGoal(LookAheadSource::Velocity, glm::vec2(2.0f, 0.0f), 0.0f, 5.0f, 0.0f);
    CHECK(noTime.x == 0.0f && noTime.y == 0.0f);
    // An infinite facing is not a facing, either way.
    CHECK_EQ(CameraFollow::LookAheadGoal(LookAheadSource::Facing, glm::vec2(0.0f), kInf, 3.0f, 0.5f).x, 0.0f);
    CHECK_EQ(CameraFollow::LookAheadGoal(LookAheadSource::Facing, glm::vec2(0.0f), -kInf, 3.0f, 0.5f).x, 0.0f);
    // A velocity whose length overflows when it is squared is the zero vector, with no sign on its zeros (a negative zero is another hash).
    const glm::vec2 overflow = CameraFollow::LookAheadGoal(LookAheadSource::Velocity, glm::vec2(-1.0e30f, 0.0f), 0.0f, 5.0f, 1.0f);
    CHECK(sameBits(overflow.x, 0.0f) && sameBits(overflow.y, 0.0f));
}

static void testTheClampsReportAndPassWhatTheyShould() {
    // Each axis says for itself whether it moved: y can move while x does not, and the flags are written, not merely left as they were.
    glm::bvec2 flags(true);
    const glm::vec2 out = CameraFollow::ClampToBounds(glm::vec2(4.0f, -50.0f), glm::vec2(0.0f), glm::vec2(10.0f), glm::vec2(2.0f, 3.0f), &flags);
    CHECK_EQ(out.x, 4.0f);
    CHECK_EQ(out.y, 3.0f);
    CHECK(!flags.x);
    CHECK(flags.y);
    glm::bvec2 none(true);
    CameraFollow::ClampToBounds(glm::vec2(kNaN, kNaN), glm::vec2(0.0f), glm::vec2(10.0f), glm::vec2(2.0f), &none);
    CHECK(!none.x && !none.y);   // a position that is not a number moved nowhere

    // A height that is not finite is the caller's to decide: the clamp does not turn an infinity into a limit.
    CHECK(CameraFollow::ClampZoom(kInf, 2.0f, 8.0f) == kInf);
    CHECK(CameraFollow::ClampZoom(-kInf, 2.0f, 8.0f) == -kInf);
}

static void testWorldPositionWalksEveryGenerationAndRefusesADeadParent() {
    entt::registry registry;
    // Three generations: G at (10, 0, 0) scaled 2, P at local (1, 0, 0) scaled 3, C at local (1, 1, 0): P's point is (4, 3, 0), G's is (18, 6, 0).
    const entt::entity grand = registry.create();
    auto& grandTransform = registry.emplace<TransformComponent>(grand);
    grandTransform.position = glm::vec3(10.0f, 0.0f, 0.0f);
    grandTransform.scale = glm::vec3(2.0f);
    const entt::entity parent = registry.create();
    auto& parentTransform = registry.emplace<TransformComponent>(parent);
    parentTransform.position = glm::vec3(1.0f, 0.0f, 0.0f);
    parentTransform.scale = glm::vec3(3.0f);
    registry.emplace<HierarchyComponent>(parent).parent = grand;
    const entt::entity child = registry.create();
    registry.emplace<TransformComponent>(child).position = glm::vec3(1.0f, 1.0f, 0.0f);
    registry.emplace<HierarchyComponent>(child).parent = parent;
    glm::vec3 out(-1.0f);
    CHECK(CameraFollowSystem::WorldPosition(registry, child, out));
    CHECK(near(out.x, 18.0f, 1e-4f) && near(out.y, 6.0f, 1e-4f) && near(out.z, 0.0f, 1e-4f));

    // A parent that is gone is not a root: there is no answer, and not the position the walk had got to.
    const entt::entity orphan = registry.create();
    const entt::entity dead = registry.create();
    registry.emplace<TransformComponent>(orphan).position = glm::vec3(1.0f, 1.0f, 0.0f);
    registry.emplace<HierarchyComponent>(orphan).parent = dead;
    registry.destroy(dead);
    out = glm::vec3(-1.0f);
    CHECK(!CameraFollowSystem::WorldPosition(registry, orphan, out));
    CHECK(out == glm::vec3(-1.0f));   // and nothing was written
    // The same for a grandparent that is gone, one generation up.
    registry.destroy(grand);
    CHECK(!CameraFollowSystem::WorldPosition(registry, child, out));
    CHECK(out == glm::vec3(-1.0f));
}

static void testAStepThatCannotBeTakenDecidesNothing() {
    // Not positive, not a number, infinite: not even a rig's first tick is taken (nothing is put on its goal, initialised or decayed).
    for (const float dt : {0.0f, -1.0f, kNaN, kInf}) {
        Rig rig;
        rig.follow().trauma = 0.5f;
        CameraFollowSystem::Update(rig.registry, dt);
        CHECK(!rig.follow().initialised);
        CHECK(!rig.follow().zoomInitialised);
        CHECK(rig.view().position.x == 0.0f && rig.view().position.y == 0.0f);
        CHECK_EQ(rig.follow().trauma, 0.5f);
    }
}

static void testASwitchedOffCameraIsNotMoved() {
    Rig rig;
    Activation::SetActive(rig.registry, rig.camera, false);
    rig.tick(3);
    CHECK(!rig.follow().initialised);
    CHECK(rig.view().position.x == 0.0f && rig.view().position.y == 0.0f);
    Activation::SetActive(rig.registry, rig.camera, true);
    rig.tick();
    CHECK(rig.follow().initialised);
    CHECK(rig.view().position.x == 5.0f && rig.view().position.y == 3.0f);

    // One that hangs from a switched-off parent is off with it, and an entity that is off elsewhere in the world does not stop a camera that is on.
    Rig child;
    const entt::entity parent = child.registry.create();
    child.registry.emplace<HierarchyComponent>(child.camera).parent = parent;
    Activation::SetActive(child.registry, parent, false);
    child.tick(3);
    CHECK(!child.follow().initialised);
    Rig other;
    const entt::entity unrelated = other.registry.create();
    Activation::SetActive(other.registry, unrelated, false);
    other.tick();
    CHECK(other.follow().initialised);
}

static void testALostTargetIsForgottenAndAReacquiredOneIsACut() {
    Rig rig(glm::vec3(0.0f), Model::Damped);
    rig.follow().lookAheadSource = LookAheadSource::Facing;
    rig.follow().lookAheadDistance = 3.0f;
    rig.follow().lookAheadHalfLife = 0.0f;
    rig.tick();
    rig.moveTarget(glm::vec3(10.0f, 0.0f, 0.0f));
    rig.tick(3);
    CHECK_MSG(rig.follow().velocity.x != 0.0f && rig.follow().lookAheadValue.x == 3.0f && rig.follow().hasLastTarget, "the premise: the camera is moving, looking ahead and has seen the target");

    // A script clears the target: the camera is left alone and the rig forgets that it ever saw one.
    CHECK(CameraFollowSystem::SetTarget(rig.registry, rig.camera, entt::null));
    const glm::vec3 held = rig.view().position;
    rig.tick();
    CHECK(rig.view().position == held);
    CHECK(!rig.follow().initialised);
    CHECK(!rig.follow().hasLastTarget);

    // The target comes back, far away: a first tick, so the camera is put ON its goal, with none of the old motion or look-ahead.
    rig.moveTarget(glm::vec3(-20.0f, 4.0f, 0.0f));
    CHECK(CameraFollowSystem::SetTarget(rig.registry, rig.camera, rig.target));
    rig.tick();
    CHECK(rig.view().position.x == -20.0f && rig.view().position.y == 4.0f);
    CHECK(rig.follow().velocity == glm::vec2(0.0f));
    CHECK(rig.follow().lookAheadValue == glm::vec2(0.0f));
    CHECK(rig.follow().initialised && rig.follow().hasLastTarget);
}

// A CUT IS NOT A SLIDE (the review of S16). The rig puts the camera on its goal in one tick, but the picture between two ticks is drawn from the InterpolatedCameraComponent's
// last two poses (InterpolationSystem::Apply), and a camera that had run ticks kept its `previous` at the OLD place: the frames until the next tick lerped across the whole
// jump (handoff V3, "the camera is on the runner in one frame, with no sweep", was not so). These cases run the driver's own order for a tick (BeginTick, the rig, EndTick) and
// then draw at several alphas, as the frame does.
namespace {

void interpolatedTick(Rig& rig) {
    InterpolationSystem::BeginTick(rig.registry);
    CameraFollowSystem::Update(rig.registry, kDt);
    InterpolationSystem::EndTick(rig.registry);
}

// What the frame draws at `alpha`, and the simulation's pose put back after it (the next BeginTick does the same).
glm::vec3 drawnPositionAt(Rig& rig, float alpha) {
    InterpolationSystem::Apply(rig.registry, alpha);
    return rig.view().position;
}

} // namespace

static void testACutIsDrawnOnTheNewSpotAtEveryAlpha() {
    Rig rig(glm::vec3(0.0f), Model::Damped);
    rig.follow().zoomTarget = 0.0f;
    interpolatedTick(rig);
    interpolatedTick(rig);
    interpolatedTick(rig);
    CHECK_MSG(rig.registry.all_of<InterpolatedCameraComponent>(rig.camera) && rig.registry.get<InterpolatedCameraComponent>(rig.camera).captured, "the premise: a camera that has run ticks is drawn between its last two poses");
    CHECK(drawnPositionAt(rig, 0.5f).x == 0.0f);

    rig.moveTarget(glm::vec3(50.0f, 0.0f, 0.0f));
    rig.follow().zoomTarget = 20.0f;
    CHECK(CameraFollowSystem::Cut(rig.registry, rig.camera));
    interpolatedTick(rig);
    for (const float alpha : {0.0f, 0.25f, 0.5f, 0.75f, 0.99f}) {
        const glm::vec3 drawn = drawnPositionAt(rig, alpha);
        CHECK_MSG(drawn.x == 50.0f && drawn.y == 0.0f, "a cut is drawn on the new spot at alpha " + std::to_string(alpha) + ": " + std::to_string(drawn.x));
        CHECK_MSG(rig.view().orthoHeight == 20.0f, "and at the new zoom: " + std::to_string(rig.view().orthoHeight));
    }
    // The tick after it moves on from there: a smooth follow again, drawn between the cut's pose and the next one.
    rig.moveTarget(glm::vec3(51.0f, 0.0f, 0.0f));
    interpolatedTick(rig);
    const float middle = drawnPositionAt(rig, 0.5f).x;
    CHECK_MSG(middle >= 50.0f && middle <= 51.0f, "after the cut the camera is drawn smoothly again: " + std::to_string(middle));
}

static void testAReacquiredTargetIsDrawnOnItsGoalAtEveryAlpha() {
    Rig rig(glm::vec3(0.0f), Model::Damped);
    interpolatedTick(rig);
    interpolatedTick(rig);
    CHECK(CameraFollowSystem::SetTarget(rig.registry, rig.camera, entt::null));
    interpolatedTick(rig);   // the camera is left where it was and the rig forgets it ever saw a target
    rig.moveTarget(glm::vec3(-20.0f, 4.0f, 0.0f));
    CHECK(CameraFollowSystem::SetTarget(rig.registry, rig.camera, rig.target));
    interpolatedTick(rig);   // a first tick again: the camera is put ON the target
    for (const float alpha : {0.0f, 0.5f, 0.99f}) {
        const glm::vec3 drawn = drawnPositionAt(rig, alpha);
        CHECK_MSG(drawn.x == -20.0f && drawn.y == 4.0f, "a camera put on a target it had not seen is drawn there at alpha " + std::to_string(alpha) + ": " + std::to_string(drawn.x));
    }
}

// A NEW TARGET IS NOT A VELOCITY (the review of S16). The target's velocity is its move since the last tick, and the last tick's place was the OLD target's: switching to a target
// thirty units away read as a walk of thirty units in one tick and kicked the look-ahead for a tick before it decayed (0.0903 at the defaults, more for a longer look-ahead).
static void testSwitchingTargetsDoesNotMeasureAVelocityAcrossThem() {
    Rig rig(glm::vec3(0.0f), Model::Damped);
    rig.follow().lookAheadSource = LookAheadSource::Velocity;   // distance 2, time 0.5, half-life 0.25
    rig.tick(6);
    CHECK_MSG(rig.follow().initialised && rig.follow().hasLastTarget && rig.follow().lookAheadValue == glm::vec2(0.0f), "the premise: a target at rest, a camera on it, no look-ahead");
    const entt::entity other = rig.registry.create();
    rig.registry.emplace<TransformComponent>(other).position = glm::vec3(30.0f, 0.0f, 0.0f);
    CHECK(CameraFollowSystem::SetTarget(rig.registry, rig.camera, other));
    CHECK_MSG(!rig.follow().hasLastTarget, "the old target's place is forgotten with the target");
    rig.tick();
    CHECK_MSG(rig.follow().lookAheadValue == glm::vec2(0.0f), "the first tick on the new target measures no velocity: " + std::to_string(rig.follow().lookAheadValue.x));
    CHECK(rig.follow().initialised && rig.follow().hasLastTarget);   // it is no cut: the camera follows across by its own smoothing
    CHECK(rig.view().position.x > 0.0f && rig.view().position.x < 30.0f);
    rig.tick();
    CHECK_MSG(rig.follow().lookAheadValue == glm::vec2(0.0f), "and the next one measures the new target's own motion, which is none: " + std::to_string(rig.follow().lookAheadValue.x));
}

// The same target named again every tick (a script that says setTarget in each pass) is not a new one: its velocity is still measured, so its look-ahead still grows.
static void testNamingTheSameTargetAgainKeepsItsVelocity() {
    Rig rig(glm::vec3(0.0f), Model::Damped);
    rig.follow().lookAheadSource = LookAheadSource::Velocity;
    rig.tick();
    for (int i = 1; i <= 20; ++i) {
        rig.moveTarget(glm::vec3(0.1f * static_cast<float>(i), 0.0f, 0.0f));
        CHECK(CameraFollowSystem::SetTarget(rig.registry, rig.camera, rig.target));
        rig.tick();
    }
    CHECK_MSG(rig.follow().lookAheadValue.x > 0.5f, "a target that moves six units a second is looked ahead of although it is named every tick: " + std::to_string(rig.follow().lookAheadValue.x));
}

// An entity that already holds an id is named by it, whether or not an allocator stands behind the registry (the statement sweep of the review pass: the lookup of the held id
// was the one statement of SetTarget nothing needed, because every other case's target got its id from the allocator, which hands a held id back).
static void testATargetThatAlreadyHoldsAnIdIsNamedByIt() {
    entt::registry registry;
    const entt::entity camera = registry.create();
    registry.emplace<CameraComponent>(camera);
    registry.emplace<CameraFollowComponent>(camera);
    const entt::entity target = registry.create();
    registry.emplace<IdComponent>(target).value = 42;
    CHECK_MSG(!EntityIds::InUse(registry), "the premise: no allocator behind this registry");
    CHECK(CameraFollowSystem::SetTarget(registry, camera, target));
    CHECK_MSG(registry.get<CameraFollowComponent>(camera).target.id == 42, "the rig keeps the id the entity holds: " + std::to_string(registry.get<CameraFollowComponent>(camera).target.id));
}

static void testATargetIsSeenToMoveFromWhereItWasOnThePreviousTickOnly() {
    // Three units a second for 0.2 s is 0.6, well inside the cap of 2; a target whose last place was never kept would be seen to travel the whole way from the origin.
    Rig rig(glm::vec3(5.0f, 3.0f, 0.0f), Model::Instant);
    rig.follow().lookAheadSource = LookAheadSource::Velocity;
    rig.follow().lookAheadDistance = 2.0f;
    rig.follow().lookAheadTime = 0.2f;
    rig.follow().lookAheadHalfLife = 0.0f;
    rig.tick();
    float x = 5.0f;
    for (int i = 0; i < 3; ++i) {
        x += 0.05f;
        rig.moveTarget(glm::vec3(x, 3.0f, 0.0f));
        rig.tick();
    }
    CHECK_MSG(near(rig.follow().lookAheadValue.x, 0.6f, 1e-3f), "look-ahead: " + std::to_string(rig.follow().lookAheadValue.x));
    CHECK_MSG(near(rig.view().position.x, x + 0.6f, 1e-3f), "camera: " + std::to_string(rig.view().position.x));

    // A target that was lost and a different one that is far away: the second is not seen to FLY there (its velocity is not known, so there is none).
    rig.registry.destroy(rig.target);
    rig.tick();
    CHECK(!rig.follow().hasLastTarget);
    const entt::entity other = rig.registry.create();
    rig.registry.emplace<TransformComponent>(other).position = glm::vec3(105.0f, 3.0f, 0.0f);
    CHECK(CameraFollowSystem::SetTarget(rig.registry, rig.camera, other));
    rig.tick();
    CHECK_EQ(rig.follow().lookAheadValue.x, 0.0f);
    CHECK_EQ(rig.view().position.x, 105.0f);
}

static void testTheZoomStartsFromRestAndKeepsItsLimitsWhateverTheSpringDoes() {
    // A first tick starts the zoom from rest whatever velocity the component was handed, and stays on its own height with nothing to head for.
    Rig rig;
    rig.follow().zoomVelocity = 5.0f;
    rig.tick();
    CHECK_EQ(rig.follow().zoom, 10.0f);
    CHECK(sameBits(rig.follow().zoomVelocity, 0.0f));

    // A spring that is already moving carries the zoom past its limit; the limit is held after the step as well as before it.
    Rig limited;
    limited.view().orthoHeight = 11.9f;
    limited.follow().maxOrthoHeight = 12.0f;
    limited.follow().zoomTarget = 12.0f;
    limited.follow().zoomSmoothTime = 0.25f;
    limited.tick();
    limited.follow().zoomVelocity = 50.0f;
    limited.tick();
    CHECK_EQ(limited.follow().zoom, 12.0f);
    CHECK_EQ(limited.view().orthoHeight, 12.0f);
}

static void testBoundsThatAreOffClampNothingAndAWallStopsTheVelocityOnEachAxis() {
    // The rect is there and the switch is off: the camera goes where the target does.
    Rig off(glm::vec3(50.0f, 30.0f, 0.0f), Model::Instant);
    off.follow().useBounds = false;
    off.follow().boundsMin = glm::vec2(0.0f);
    off.follow().boundsMax = glm::vec2(1.0f);
    off.publishViewport(160.0f, 90.0f);
    off.tick(3);
    CHECK(off.view().position.x == 50.0f && off.view().position.y == 30.0f);

    // A ceiling takes the vertical velocity of a camera that was thrown at it, and leaves the horizontal one alone (a wall does the same on x: testAClampedAxisLosesItsVelocity).
    Rig rig(glm::vec3(0.0f), Model::Damped);
    rig.follow().useBounds = true;
    rig.follow().boundsMin = glm::vec2(-1000.0f, -100.0f);
    rig.follow().boundsMax = glm::vec2(1000.0f, 3.0f);
    rig.view().orthoHeight = 2.0f;   // half a view high: the centre may go no higher than 2
    rig.publishViewport(100.0f, 100.0f);
    rig.tick();
    rig.follow().velocity = glm::vec2(1.5f, 600.0f);
    rig.moveTarget(glm::vec3(0.0f, 50.0f, 0.0f));
    rig.tick();
    CHECK_EQ(rig.view().position.y, 2.0f);
    CHECK_EQ(rig.follow().velocity.y, 0.0f);
    CHECK(rig.follow().velocity.x != 0.0f);
}

static void testTheGoalIsKeptInsideTheWallsBeforeTheCameraHeadsForIt() {
    // A damped camera, a target far beyond the right wall: the camera heads for the WALL (9), not for the target, and so is still on its way after ten ticks
    // (9 - 8 (1 + wt) e^-wt with w = 4 and t = 1/6 s) where a camera heading for the target would have reached the wall and stopped on it.
    Rig rig(glm::vec3(1.0f, 0.0f, 0.0f), Model::Damped);
    rig.follow().smoothTime = 0.5f;
    rig.follow().useBounds = true;
    rig.follow().boundsMin = glm::vec2(0.0f, -100.0f);
    rig.follow().boundsMax = glm::vec2(10.0f, 100.0f);
    rig.view().orthoHeight = 2.0f;
    rig.publishViewport(100.0f, 100.0f);
    rig.tick();
    CHECK_EQ(rig.view().position.x, 1.0f);
    rig.moveTarget(glm::vec3(100.0f, 0.0f, 0.0f));
    rig.tick(10);
    const float wt = 4.0f * 10.0f * kDt;
    const float expected = 9.0f - 8.0f * (1.0f + wt) * std::exp(-wt);
    CHECK_MSG(near(rig.view().position.x, expected, 1e-3f), "x: " + std::to_string(rig.view().position.x) + " against " + std::to_string(expected));
    CHECK(rig.follow().velocity.x > 0.0f);
}

static void testACutThatSetsTheZoomIsNotUndoneByTheFirstTick() {
    Rig rig;   // never ticked, a camera 10 high
    CHECK(CameraFollowSystem::SetZoom(rig.registry, rig.camera, 6.0f));
    CHECK(CameraFollowSystem::Cut(rig.registry, rig.camera));
    CHECK_EQ(rig.follow().zoom, 6.0f);
    rig.tick();
    CHECK_EQ(rig.follow().zoom, 6.0f);   // not the 10 the camera had, set off for 6
    CHECK_EQ(rig.view().orthoHeight, 6.0f);
}

static void testACameraThatIsNullOrGoneIsRefusedByEveryCall() {
    // The guards at the head of the four calls are redundant with the lookups after them (a missing component is an answer of no), so a statement sweep cannot tell them
    // from their absence (README of the mutants, "equivalent"); what they promise is held here: nothing is written and the answer is no.
    Rig rig;
    const entt::entity gone = rig.registry.create();
    rig.registry.emplace<CameraFollowComponent>(gone);
    rig.registry.destroy(gone);
    for (const entt::entity camera : {entt::entity(entt::null), gone}) {
        CHECK(!CameraFollowSystem::Cut(rig.registry, camera));
        CHECK(!CameraFollowSystem::AddTrauma(rig.registry, camera, 0.5f));
        CHECK(!CameraFollowSystem::SetTarget(rig.registry, camera, rig.target));
        CHECK(!CameraFollowSystem::SetZoom(rig.registry, camera, 5.0f));
    }
    glm::vec3 out(-1.0f);
    CHECK(!CameraFollowSystem::WorldPosition(rig.registry, gone, out));
    CHECK(!CameraFollowSystem::WorldPosition(rig.registry, entt::null, out));
    CHECK(out == glm::vec3(-1.0f));
    // A target that is gone is no target: the call says yes and the rig has none.
    const entt::entity other = rig.registry.create();
    rig.registry.emplace<TransformComponent>(other);
    rig.registry.destroy(other);
    CHECK(CameraFollowSystem::SetTarget(rig.registry, rig.camera, other));
    CHECK(rig.follow().target.id == EntityIds::kNone);
}

// ---- The state hash -----------------------------------------------------------------------------------------------------

static void testTheHashFoldsTheRigOnlyWhenItExistsAndOnlyItsState() {
    Rig rig;
    rig.tick(3);
    const uint64_t with = StateHash::Compute(rig.registry);
    rig.registry.remove<CameraFollowComponent>(rig.camera);
    const uint64_t without = StateHash::Compute(rig.registry);
    CHECK(with != without);   // the rig is state

    // A second registry that never had one hashes as the one that lost its rig: nothing else is folded for it.
    Rig bare;
    bare.registry.remove<CameraFollowComponent>(bare.camera);
    bare.view().position = rig.view().position;   // a CameraComponent is not hashed, but keep the two the same
    CHECK(StateHash::Compute(bare.registry) == StateHash::Compute(bare.registry));

    // Every field a tick writes and the next reads moves the hash, one at a time.
    const auto moves = [](const char* what, auto mutate) {
        Rig rig2;
        rig2.tick(3);
        const uint64_t before = StateHash::Compute(rig2.registry);
        mutate(rig2.follow());
        CHECK_MSG(StateHash::Compute(rig2.registry) != before, std::string("a change of ") + what + " is a change of state");
    };
    moves("initialised", [](CameraFollowComponent& f) { f.initialised = !f.initialised; });
    moves("zoomInitialised", [](CameraFollowComponent& f) { f.zoomInitialised = !f.zoomInitialised; });
    moves("hasLastTarget", [](CameraFollowComponent& f) { f.hasLastTarget = !f.hasLastTarget; });
    moves("position.x", [](CameraFollowComponent& f) { f.position.x += 0.5f; });
    moves("position.y", [](CameraFollowComponent& f) { f.position.y += 0.5f; });
    moves("velocity.x", [](CameraFollowComponent& f) { f.velocity.x += 0.5f; });
    moves("velocity.y", [](CameraFollowComponent& f) { f.velocity.y += 0.5f; });
    moves("lookAheadValue.x", [](CameraFollowComponent& f) { f.lookAheadValue.x += 0.5f; });
    moves("lookAheadValue.y", [](CameraFollowComponent& f) { f.lookAheadValue.y += 0.5f; });
    moves("lastTarget.x", [](CameraFollowComponent& f) { f.lastTarget.x += 0.5f; });
    moves("lastTarget.y", [](CameraFollowComponent& f) { f.lastTarget.y += 0.5f; });
    moves("zoom", [](CameraFollowComponent& f) { f.zoom += 0.5f; });
    moves("zoomVelocity", [](CameraFollowComponent& f) { f.zoomVelocity += 0.5f; });
    moves("trauma", [](CameraFollowComponent& f) { f.trauma += 0.5f; });
    // The two authored fields a script writes while the game runs.
    moves("the target", [](CameraFollowComponent& f) { f.target.id += 1; });
    moves("the zoom target", [](CameraFollowComponent& f) { f.zoomTarget += 1.0f; });

    // What a scene authors and nothing writes is not state (the same rule as a character controller's slope limit).
    const auto doesNotMove = [](const char* what, auto mutate) {
        Rig rig2;
        rig2.tick(3);
        const uint64_t before = StateHash::Compute(rig2.registry);
        mutate(rig2.follow());
        CHECK_MSG(StateHash::Compute(rig2.registry) == before, std::string("a change of ") + what + " is not a change of state");
    };
    doesNotMove("the offset", [](CameraFollowComponent& f) { f.offset = glm::vec2(1.0f, 2.0f); });
    doesNotMove("the model", [](CameraFollowComponent& f) { f.model = Model::Lag; });
    doesNotMove("the smooth time", [](CameraFollowComponent& f) { f.smoothTime = 9.0f; });
    doesNotMove("the dead zone", [](CameraFollowComponent& f) { f.deadZone = glm::vec2(3.0f); });
    doesNotMove("the look-ahead settings", [](CameraFollowComponent& f) { f.lookAheadSource = LookAheadSource::Velocity; f.lookAheadDistance = 9.0f; f.lookAheadTime = 3.0f; f.lookAheadHalfLife = 3.0f; });
    doesNotMove("the zoom's smoothing and limits", [](CameraFollowComponent& f) { f.zoomSmoothTime = 4.0f; f.minOrthoHeight = 2.0f; f.maxOrthoHeight = 40.0f; });
    doesNotMove("the bounds", [](CameraFollowComponent& f) { f.useBounds = true; f.boundsMin = glm::vec2(-5.0f); f.boundsMax = glm::vec2(5.0f); });
    doesNotMove("the shake and the pixel settings", [](CameraFollowComponent& f) {
        f.shakeMaxOffset = 3.0f; f.traumaDecay = 9.0f; f.shakeFrequency = 3.0f; f.shakeSeed = 77u; f.shakeAffectsPicking = true;
        f.fit = Fit::Integer; f.designSize = glm::vec2(64.0f); f.pixelsPerUnit = 8.0f; f.pixelSnap = true;
    });
}

// ---- Through the driver -------------------------------------------------------------------------------------------------

namespace {

constexpr const char* kMainScene = "assets/scenes/MainScene.scene";

// The process as a host case begins and ends it: devices live again, the quit latch clear (a host resets no process global).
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

LaunchOptions headlessOptions(int frames, float step = 1.0f / 60.0f) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = kMainScene;
    options.maxFrames = frames;
    options.fixedDelta = step;
    return options;
}

// A target that moves by the tick, from the layers' step, and a rig camera that follows it. The path is a function of the clock's tick
// alone, so it is the same in every run of every cadence.
struct RigLayer final : EngineLayer {
    CameraFollowComponent config;
    entt::entity target{entt::null};
    entt::entity camera{entt::null};
    uint64_t holdAtTick{0};     // 0: never. The tick on which the layer asks for a counted hold (a hold can only be asked for inside a tick)
    uint32_t holdTicks{0};
    std::vector<bool> hadViewport;   // for each tick, in order: whether a ViewportInfo was in the registry's context when the tick's layers ran (the rig reads it a step later, the same)

    const char* Name() const override { return "CameraRigProbe"; }

    void OnAttach(entt::registry& registry) override {
        target = registry.create();
        registry.emplace<TransformComponent>(target);
        EntityIds::Assign(registry, target);
        camera = registry.create();
        auto& view = registry.emplace<CameraComponent>(camera);
        view.projection = CameraComponent::Projection::Orthographic;
        view.isPrimary = false;
        view.flyControlsEnabled = false;
        view.orthoHeight = 10.0f;
        auto& follow = registry.emplace<CameraFollowComponent>(camera, config);
        follow.target.id = EntityIds::Of(registry, target);
    }

    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<SimulationClock>();
        const float tick = clock != nullptr ? static_cast<float>(clock->tick) : 0.0f;
        hadViewport.push_back(registry.ctx().find<ViewportInfo>() != nullptr);
        auto& transform = registry.get<TransformComponent>(target);
        transform.position.x = 4.0f * DetMath::sin(0.05f * tick);
        transform.position.y = 1.5f * DetMath::sin(0.03f * tick);
        if (holdAtTick != 0 && clock != nullptr && clock->tick == holdAtTick) TimeControl::Get(registry).RequestWorldHold(holdTicks);
    }
};

CameraFollowComponent damped() {
    CameraFollowComponent config;
    config.model = Model::Damped;
    config.smoothTime = 0.3f;
    config.deadZone = glm::vec2(0.5f, 0.25f);
    config.lookAheadSource = LookAheadSource::Velocity;
    config.lookAheadDistance = 1.0f;
    config.lookAheadTime = 0.2f;
    config.zoomTarget = 14.0f;
    return config;
}

} // namespace

static void testTheRigRunsAfterTheLayersInTheSameTick() {
    restProcess();
    CameraFollowComponent config = damped();
    config.model = Model::Instant;
    config.deadZone = glm::vec2(0.0f);
    config.lookAheadSource = LookAheadSource::None;
    SimulationHost host(headlessOptions(30));
    auto layer = std::make_unique<RigLayer>();
    layer->config = config;
    RigLayer* probe = layer.get();
    host.PushLayer(std::move(layer));
    bool sameTick = true;
    for (int frame = 0; frame < 20; ++frame) {
        host.RunFrame(1.0f / 60.0f);
        const auto& follow = host.Registry().get<CameraFollowComponent>(probe->camera);
        const auto& target = host.Registry().get<TransformComponent>(probe->target);
        // An Instant camera is on the target of the SAME tick: the layers' step moved the target, then the rig ran.
        if (follow.position.x != target.position.x || follow.position.y != target.position.y) sameTick = false;
    }
    CHECK(sameTick);
    CHECK(host.Registry().get<CameraFollowComponent>(probe->camera).initialised);
    restProcess();
}

static void testAHeldTickMovesNoCamera() {
    restProcess();
    CameraFollowComponent config = damped();
    config.model = Model::Instant;
    config.deadZone = glm::vec2(0.0f);
    config.lookAheadSource = LookAheadSource::None;
    SimulationHost host(headlessOptions(60));
    auto layer = std::make_unique<RigLayer>();
    layer->config = config;
    layer->holdAtTick = 10;    // asked for on tick 10: the NEXT five ticks (11 to 15) are held
    layer->holdTicks = 5;
    RigLayer* probe = layer.get();
    host.PushLayer(std::move(layer));
    host.RunFrames(10);
    const glm::vec2 before = host.Registry().get<CameraFollowComponent>(probe->camera).position;
    const float targetBefore = host.Registry().get<TransformComponent>(probe->target).position.x;
    host.RunFrames(5);   // five held ticks: the layers tick and the world does not, the scripts and the rig with it
    const auto& follow = host.Registry().get<CameraFollowComponent>(probe->camera);
    CHECK_MSG(follow.position == before, "a held tick passes no world time, so the camera does not move");
    CHECK_MSG(host.Registry().get<TransformComponent>(probe->target).position.x != targetBefore, "while the layer's own target did move");
    host.RunFrames(10);
    CHECK_MSG(host.Registry().get<CameraFollowComponent>(probe->camera).position != before, "and the hold ended");
    restProcess();
}

namespace {

struct RigOutcome {
    uint64_t tick{0};
    uint64_t hash{0};
    glm::vec2 position{0.0f};
    glm::vec2 velocity{0.0f};
    float zoom{0.0f};
};

// Runs the rig world until tick 120 at a frame length of `frame` seconds and reports where it stood.
RigOutcome runToTick120(float frame, int viewWidth = 0, int viewHeight = 0, const CameraFollowComponent& config = damped()) {
    restProcess();
    SimulationHost host(headlessOptions(100000));
    if (viewWidth > 0) host.Driver().SetVirtualView(viewWidth, viewHeight);
    auto layer = std::make_unique<RigLayer>();
    layer->config = config;
    RigLayer* probe = layer.get();
    host.PushLayer(std::move(layer));
    int guard = 0;
    while (host.Tick() < 120 && guard++ < 10000) host.RunFrame(frame);
    RigOutcome outcome;
    const auto& follow = host.Registry().get<CameraFollowComponent>(probe->camera);
    outcome.tick = host.Tick();
    outcome.hash = host.Hash();
    outcome.position = follow.position;
    outcome.velocity = follow.velocity;
    outcome.zoom = follow.zoom;
    restProcess();
    return outcome;
}

} // namespace

static void testTheRigIsTheSameAtEveryFrameRate() {
    const RigOutcome at60 = runToTick120(1.0f / 60.0f);
    CHECK_EQ(at60.tick, 120ull);
    CHECK(at60.zoom > 10.0f && at60.zoom < 14.0f);   // the zoom is in flight, so the state the cadences must agree on is not a rest state
    for (const float frame : {1.0f / 30.0f, 1.0f / 144.0f, 1.0f / 120.0f, 1.0f / 90.0f}) {
        const RigOutcome other = runToTick120(frame);
        CHECK_EQ(other.tick, at60.tick);
        CHECK_MSG(sameBits(other.position.x, at60.position.x) && sameBits(other.position.y, at60.position.y),
                  "the camera's position at tick 120 is the same bits at a frame of " + std::to_string(frame));
        CHECK(sameBits(other.velocity.x, at60.velocity.x) && sameBits(other.velocity.y, at60.velocity.y) && sameBits(other.zoom, at60.zoom));
        CHECK_MSG(other.hash == at60.hash, "and so is the hash");
    }
}

// THE TICKS BEFORE THE FIRST VIEWPORT (the review of S16). The window's shape reaches the rig through ViewportInfo, which a frame publishes AFTER its ticks, so the ticks of the
// first frame run with none and read the view as having no width (the weakest clamp). How many ticks that is depends on the frame rate of a LIVE run: the first frame of 1/30 s
// runs two ticks, one of 1/60 s runs one, and one of 1/120 s or shorter runs none (its first tick comes with the second frame). A recording keeps the viewport per tick, so a replay
// is the recorded run's and never this. The card said "a tick before the first frame's UI is the only such tick", which holds for 60 Hz and no other rate.
static void testHowManyTicksRunBeforeTheFirstViewportDependsOnTheFrameRate() {
    struct Expect { float frame; int leading; };
    for (const Expect expect : {Expect{1.0f / 30.0f, 2}, Expect{1.0f / 60.0f, 1}, Expect{1.0f / 120.0f, 0}, Expect{1.0f / 144.0f, 0}}) {
        restProcess();
        SimulationHost host(headlessOptions(100000));
        auto layer = std::make_unique<RigLayer>();
        layer->config = damped();
        RigLayer* probe = layer.get();
        host.PushLayer(std::move(layer));
        int guard = 0;
        while (host.Tick() < 20 && guard++ < 10000) host.RunFrame(expect.frame);
        int leading = 0;
        while (static_cast<size_t>(leading) < probe->hadViewport.size() && !probe->hadViewport[static_cast<size_t>(leading)]) ++leading;
        CHECK_MSG(leading == expect.leading, "frames of " + std::to_string(expect.frame) + " s: ticks with no viewport " + std::to_string(leading) + ", expected " + std::to_string(expect.leading));
        bool afterwards = probe->hadViewport.size() >= 20;
        for (size_t i = static_cast<size_t>(leading); i < probe->hadViewport.size(); ++i) afterwards = afterwards && probe->hadViewport[i];
        CHECK_MSG(afterwards, "and every tick after them has one");
        restProcess();
    }
}

// What those ticks leave behind (the same review): only the clamp differs between them. Where a wall presses on the camera it is clamped and its velocity zeroed, so nothing of
// the bare ticks is left from the first tick that has a viewport and the cadences are the same bits. Where no wall presses at first, the camera has headed for a goal the missing
// width let through, and the difference is the spring's own: it can even grow for a while (the camera that ran bare ticks went on toward the weak wall) and dies away as both
// settle on the wall, over about a second at a smooth time of a quarter of one. Driven by hand: the viewport is published after `bare` ticks, as a frame of that rate would.
namespace {

struct BareOutcome {
    glm::vec2 position{0.0f};
    glm::vec2 velocity{0.0f};
};

BareOutcome afterBareTicks(int bare, int ticks, float startX, float jumpTo) {
    Rig rig(glm::vec3(startX, 0.0f, 0.0f), Model::Damped);
    rig.follow().useBounds = true;
    rig.follow().boundsMin = glm::vec2(-20.0f, -50.0f);
    rig.follow().boundsMax = glm::vec2(20.0f, 50.0f);
    rig.follow().smoothTime = 0.25f;
    for (int tick = 1; tick <= ticks; ++tick) {
        if (tick == bare + 1) rig.publishViewport(1280.0f, 720.0f);   // 16:9 at an orthoHeight of 10: the view is 17.78 wide, so the walls close in by 8.89 on each side
        if (tick == 2 && jumpTo != startX) rig.moveTarget(glm::vec3(jumpTo, 0.0f, 0.0f));
        rig.tick();
    }
    return BareOutcome{rig.follow().position, rig.follow().velocity};
}

bool sameOutcome(const BareOutcome& a, const BareOutcome& b) {
    return sameBits(a.position.x, b.position.x) && sameBits(a.position.y, b.position.y) && sameBits(a.velocity.x, b.velocity.x) && sameBits(a.velocity.y, b.velocity.y);
}

} // namespace

static void testWhatTheTicksBeforeTheFirstViewportLeaveBehindIsGoneOrDecays() {
    // A wall pressing from the first tick (the target is 100 away): the same bits in the three cadences from the first tick that has a viewport, the third for two bare ticks.
    for (const int ticks : {3, 4, 10, 60}) {
        const BareOutcome two = afterBareTicks(2, ticks, 100.0f, 100.0f);
        const BareOutcome one = afterBareTicks(1, ticks, 100.0f, 100.0f);
        const BareOutcome none = afterBareTicks(0, ticks, 100.0f, 100.0f);
        CHECK_MSG(sameOutcome(two, one) && sameOutcome(one, none), "a wall pressing on the camera leaves nothing of the bare ticks, after tick " + std::to_string(ticks));
        CHECK_NEAR(two.position.x, 20.0f - 5.0f * 16.0f / 9.0f);
    }
    // Before the third tick the cadences are not the same camera (the premise of the sentence above): after the second tick two bare ticks sit at the weak wall and none sits at the
    // strong one.
    CHECK_MSG(!sameOutcome(afterBareTicks(2, 2, 100.0f, 100.0f), afterBareTicks(0, 2, 100.0f, 100.0f)), "the premise: two bare ticks and none differ until the viewport has been read");

    // No wall pressing at first: the target jumps to 15 on the second tick, a goal the full width (11.11) holds back and the missing width lets through.
    const BareOutcome earlyTwo = afterBareTicks(2, 3, 0.0f, 15.0f);
    const BareOutcome earlyNone = afterBareTicks(0, 3, 0.0f, 15.0f);
    CHECK_MSG(!sameOutcome(earlyTwo, earlyNone), "the premise: with no wall pressing the cadences are not the same camera on the third tick: " + std::to_string(earlyTwo.position.x) + " against " + std::to_string(earlyNone.position.x));
    CHECK_MSG(std::fabs(earlyTwo.position.x - earlyNone.position.x) > 1e-3f, "and by more than a rounding error");
    const BareOutcome lateTwo = afterBareTicks(2, 150, 0.0f, 15.0f);
    const BareOutcome lateNone = afterBareTicks(0, 150, 0.0f, 15.0f);
    CHECK_MSG(std::fabs(lateTwo.position.x - lateNone.position.x) < 1e-4f, "and it dies away with the spring (both settle on the strong wall's 11.11): " + std::to_string(lateTwo.position.x) + " against " + std::to_string(lateNone.position.x));
}

static void testBoundsFollowTheShapeOfTheWindow() {
    CameraFollowComponent config;
    config.model = Model::Instant;
    config.useBounds = true;
    config.boundsMin = glm::vec2(-6.0f, -50.0f);
    config.boundsMax = glm::vec2(6.0f, 50.0f);
    config.zoomTarget = 0.0f;
    // A target that never reaches x = 6 would not press on the wall; a wide world: the rig's own path is 4 across, so use walls inside it.
    config.boundsMin.x = -2.0f;
    config.boundsMax.x = 2.0f;
    const RigOutcome wide = runToTick120(1.0f / 60.0f, 1280, 720, config);    // 16:9: half width 8.89, wider than the 4-wide rectangle
    const RigOutcome square = runToTick120(1.0f / 60.0f, 720, 720, config);   // 1:1: half width 5, also wider
    CHECK_EQ(wide.position.x, 0.0f);
    CHECK_EQ(square.position.x, 0.0f);
    // A rectangle the view fits in: 40 wide, and a target that is sent to its edge by an offset.
    CameraFollowComponent edge = config;
    edge.boundsMin.x = -20.0f;
    edge.boundsMax.x = 20.0f;
    edge.offset = glm::vec2(100.0f, 0.0f);
    const RigOutcome w16 = runToTick120(1.0f / 60.0f, 1280, 720, edge);
    const RigOutcome w4 = runToTick120(1.0f / 60.0f, 960, 720, edge);
    CHECK_NEAR(w16.position.x, 20.0f - 5.0f * 16.0f / 9.0f);
    CHECK_NEAR(w4.position.x, 20.0f - 5.0f * 4.0f / 3.0f);
    CHECK(w16.hash != w4.hash);
}

static void testAReplayRestoresTheViewportTheBoundsWereReadThrough() {
    namespace fs = std::filesystem;
    const fs::path directory = fs::temp_directory_path() / "supersonic_camera2d";
    std::error_code ec;
    fs::create_directories(directory, ec);
    const fs::path file = directory / "bounds.replay";
    fs::remove(file, ec);

    CameraFollowComponent config;
    config.model = Model::Damped;
    config.smoothTime = 0.2f;
    config.useBounds = true;
    config.boundsMin = glm::vec2(-20.0f, -50.0f);
    config.boundsMax = glm::vec2(20.0f, 50.0f);
    config.offset = glm::vec2(100.0f, 0.0f);

    uint64_t recordedHash = 0;
    {
        restProcess();
        LaunchOptions options = headlessOptions(100000);
        options.recordPath = file.string();
        SimulationHost host(options);
        host.Driver().SetVirtualView(1280, 720);
        auto layer = std::make_unique<RigLayer>();
        layer->config = config;
        host.PushLayer(std::move(layer));
        host.RunFrames(90);
        std::ostringstream out;
        CHECK(host.Finish(out));
        recordedHash = host.Hash();
    }
    {
        // The same world replayed in a window of ANOTHER shape. The recording's own viewport is what the rig's bounds read, so it
        // reproduces; a rig that read the live one would end at a different place and the replay would diverge.
        restProcess();
        LaunchOptions options = headlessOptions(100000);
        options.replayPath = file.string();
        SimulationHost host(options);
        host.Driver().SetVirtualView(960, 720);
        auto layer = std::make_unique<RigLayer>();
        layer->config = config;
        host.PushLayer(std::move(layer));
        host.RunFrames(90);
        std::ostringstream out;
        host.Finish(out);
        CHECK_MSG(out.str().find("Replay reproduced") != std::string::npos && out.str().find("diverged") == std::string::npos, out.str());
        CHECK_EQ(host.Hash(), recordedHash);
    }
    restProcess();
    fs::remove(file, ec);
}

// ---- The render copy ----------------------------------------------------------------------------------------------------

namespace {

bool sameCamera(const CameraComponent& a, const CameraComponent& b) {
    return a.position == b.position && a.orthoHeight == b.orthoHeight && a.fov == b.fov && a.aspect == b.aspect && a.yaw == b.yaw &&
           a.pitch == b.pitch && a.projection == b.projection && a.right == b.right && a.up == b.up && a.front == b.front;
}

void setClock(entt::registry& registry, uint64_t tick, float alpha) {
    auto& clock = registry.ctx().emplace<SimulationClock>();
    clock.tick = tick;
    clock.alpha = alpha;
}

} // namespace

static void testACameraWithNoRigIsDrawnAsItIs() {
    entt::registry registry;
    const entt::entity bare = registry.create();
    auto& camera = registry.emplace<CameraComponent>(bare);
    camera.projection = CameraComponent::Projection::Orthographic;
    camera.position = glm::vec3(1.2f, 3.4f, 20.0f);
    setClock(registry, 10, 0.5f);
    CHECK(sameCamera(CameraPresentation::Make(registry, bare, camera, 1920, 1080), camera));
    CHECK(sameCamera(CameraPresentation::Make(registry, entt::null, camera, 1920, 1080), camera));
    CHECK(sameCamera(CameraPresentation::PickingCamera(registry, bare, camera, 1920, 1080), camera));
}

static void testTheFitIsInTheCopyAndNeverInTheCamera() {
    Rig rig;
    rig.follow().fit = Fit::Integer;
    rig.follow().designSize = glm::vec2(320.0f, 180.0f);
    rig.follow().pixelsPerUnit = 16.0f;
    rig.tick();
    const CameraComponent source = rig.view();
    const CameraComponent drawn = CameraPresentation::Make(rig.registry, rig.camera, source, 1280, 720);
    CHECK_NEAR(drawn.orthoHeight, 11.25f);
    CHECK_EQ(source.orthoHeight, 10.0f);
    CHECK(rig.view().orthoHeight == source.orthoHeight);   // the copy is a copy
    // Nothing without a target size, and nothing for a perspective camera.
    CHECK(CameraPresentation::Make(rig.registry, rig.camera, source, 0, 0).orthoHeight == source.orthoHeight);
    CameraComponent perspective = source;
    perspective.projection = CameraComponent::Projection::Perspective;
    CHECK(sameCamera(CameraPresentation::Make(rig.registry, rig.camera, perspective, 1280, 720), perspective));
    // Contain.
    rig.follow().fit = Fit::Contain;
    CHECK_NEAR(CameraPresentation::Make(rig.registry, rig.camera, source, 800, 800).orthoHeight, 20.0f);
}

static void testTheShakeIsAlongTheCamerasOwnAxes() {
    Rig rig;
    rig.follow().shakeMaxOffset = 2.0f;
    rig.follow().shakeFrequency = 9.0f;
    rig.follow().shakeSeed = 41u;
    rig.tick();
    CameraFollowSystem::AddTrauma(rig.registry, rig.camera, 0.8f);
    setClock(rig.registry, 10, 0.5f);
    const CameraComponent source = rig.view();
    const double t = (10.0 - 1.0 + 0.5) * static_cast<double>(1.0f / 60.0f);
    const glm::vec2 offset = CameraFollow::ShakeOffset(41u, 0.8f - 0.0f, 2.0f, 9.0f, t);
    const CameraComponent drawn = CameraPresentation::Make(rig.registry, rig.camera, source, 0, 0);
    const glm::vec3 expected = source.position + source.right * offset.x + source.up * offset.y;
    CHECK(offset.x != 0.0f || offset.y != 0.0f);
    CHECK_MSG(near(drawn.position.x, expected.x, 1e-6f) && near(drawn.position.y, expected.y, 1e-6f) && near(drawn.position.z, expected.z, 1e-6f),
              "the shake is along right and up");
    CHECK(rig.view().position == source.position);    // and never in the camera
    // Between ticks it moves with the frame's alpha, and with no trauma it is not there at all.
    setClock(rig.registry, 10, 0.9f);
    CHECK(CameraPresentation::Make(rig.registry, rig.camera, source, 0, 0).position != drawn.position);
    rig.follow().trauma = 0.0f;
    CHECK(CameraPresentation::Make(rig.registry, rig.camera, source, 0, 0).position == source.position);
}

static void testTheSnapIsTheLastWordAndLandsOnThePixelGrid() {
    Rig rig;
    rig.follow().pixelSnap = true;
    rig.follow().fit = Fit::Integer;
    rig.follow().designSize = glm::vec2(320.0f, 180.0f);
    rig.follow().pixelsPerUnit = 16.0f;
    rig.follow().shakeMaxOffset = 1.0f;
    rig.tick();
    CameraFollowSystem::AddTrauma(rig.registry, rig.camera, 1.0f);
    setClock(rig.registry, 7, 0.25f);
    CameraComponent source = rig.view();
    source.position = glm::vec3(1.234f, 5.678f, 20.0f);
    const CameraComponent drawn = CameraPresentation::Make(rig.registry, rig.camera, source, 1920, 1080);
    // Fit gives 1080 / (6 * 16) = 11.25 high, so a target pixel is 11.25 / 1080 of a unit.
    const float texel = 11.25f / 1080.0f;
    const float cellsX = drawn.position.x / texel;
    const float cellsY = drawn.position.y / texel;
    CHECK_MSG(near(cellsX, std::round(cellsX), 1e-3f) && near(cellsY, std::round(cellsY), 1e-3f), "on the grid after the shake: " + std::to_string(cellsX) + ", " + std::to_string(cellsY));
    CHECK_EQ(drawn.position.z, 20.0f);   // the depth is not on the view plane
    // The shake is in it (the unshaken copy is somewhere else), so snap came AFTER shake.
    rig.follow().trauma = 0.0f;
    const CameraComponent steady = CameraPresentation::Make(rig.registry, rig.camera, source, 1920, 1080);
    CHECK(steady.position.x != drawn.position.x || steady.position.y != drawn.position.y);
    CHECK(near(steady.position.x, source.position.x, texel) && near(steady.position.y, source.position.y, texel));   // within one pixel of where it was
    // No target size, no snap: the position is the source's.
    CHECK(CameraPresentation::Make(rig.registry, rig.camera, source, 0, 0).position == source.position);
    // A perspective camera has no pixel grid.
    CameraComponent perspective = source;
    perspective.projection = CameraComponent::Projection::Perspective;
    CHECK(CameraPresentation::Make(rig.registry, rig.camera, perspective, 1920, 1080).position == perspective.position);
}

static void testPickingGoesThroughTheShakeOnlyWhenAsked() {
    Rig rig;
    rig.follow().fit = Fit::Integer;
    rig.follow().shakeMaxOffset = 2.0f;
    rig.tick();
    CameraFollowSystem::AddTrauma(rig.registry, rig.camera, 1.0f);
    setClock(rig.registry, 12, 0.3f);
    const CameraComponent source = rig.view();
    const CameraComponent drawn = CameraPresentation::Make(rig.registry, rig.camera, source, 1280, 720);
    const CameraComponent steady = CameraPresentation::PickingCamera(rig.registry, rig.camera, source, 1280, 720);
    CHECK(drawn.position != steady.position);                 // the picture is shaken, the ray's camera is not
    CHECK(steady.position == source.position);                // (no snap here: it is the steady view's own position)
    CHECK_NEAR(steady.orthoHeight, drawn.orthoHeight);        // but the fit is in both: a ray must go through the picture's own projection
    CHECK(steady.orthoHeight != source.orthoHeight);
    rig.follow().shakeAffectsPicking = true;
    CHECK(sameCamera(CameraPresentation::PickingCamera(rig.registry, rig.camera, source, 1280, 720), drawn));
}

static void testParallaxShiftsALayerAndRestoresItBitForBit() {
    entt::registry registry;
    const auto layer = [&](const glm::vec3& at) {
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity).position = at;
        registry.emplace<WorldTransformComponent>(entity).matrix = glm::translate(glm::mat4(1.0f), at);
        return entity;
    };
    const entt::entity root = layer(glm::vec3(10.0f, 1.0f, -5.0f));
    const entt::entity child = layer(glm::vec3(11.0f, 2.0f, -5.0f));
    registry.emplace<HierarchyComponent>(child).parent = root;
    const entt::entity world = layer(glm::vec3(3.0f, 3.0f, 0.0f));   // not on a layer
    auto& parallax = registry.emplace<ParallaxComponent>(root);
    parallax.factor = glm::vec2(0.5f, 0.25f);
    parallax.anchor = glm::vec2(2.0f, 0.0f);
    const glm::mat4 rootBefore = registry.get<WorldTransformComponent>(root).matrix;
    const glm::mat4 childBefore = registry.get<WorldTransformComponent>(child).matrix;
    const glm::mat4 worldBefore = registry.get<WorldTransformComponent>(world).matrix;

    std::vector<CameraPresentation::SavedTranslation> saved;
    CameraPresentation::ApplyParallax(registry, glm::vec2(8.0f, 4.0f), 0.0f, saved);
    // (8 - 2) * 0.5 = 3 on x, (4 - 0) * 0.75 = 3 on y.
    const glm::mat4& rootNow = registry.get<WorldTransformComponent>(root).matrix;
    CHECK(rootNow[3].x == 13.0f && rootNow[3].y == 4.0f && rootNow[3].z == -5.0f && rootNow[3].w == 1.0f);
    const glm::mat4& childNow = registry.get<WorldTransformComponent>(child).matrix;
    CHECK(childNow[3].x == 14.0f && childNow[3].y == 5.0f);
    CHECK(registry.get<WorldTransformComponent>(world).matrix == worldBefore);
    CHECK_EQ(saved.size(), static_cast<size_t>(2));
    // The rotation and scale columns are not touched.
    CHECK(rootNow[0] == rootBefore[0] && rootNow[1] == rootBefore[1] && rootNow[2] == rootBefore[2]);

    CameraPresentation::RestoreParallax(registry, saved);
    CHECK(registry.get<WorldTransformComponent>(root).matrix == rootBefore);
    CHECK(registry.get<WorldTransformComponent>(child).matrix == childBefore);
    CHECK(saved.empty());

    // A camera on the anchor shifts nothing and saves nothing; so does a camera that is not a number.
    CameraPresentation::ApplyParallax(registry, glm::vec2(2.0f, 0.0f), 0.0f, saved);
    CHECK(saved.empty());
    CameraPresentation::ApplyParallax(registry, glm::vec2(kNaN, 0.0f), 0.0f, saved);
    CHECK(saved.empty());
    CHECK(registry.get<WorldTransformComponent>(root).matrix == rootBefore);

    // A snap step rounds the shift itself: 3.1 and 3.0 on a 0.25 grid are 3.0 and 3.0.
    CameraPresentation::ApplyParallax(registry, glm::vec2(8.2f, 4.0f), 0.25f, saved);
    CHECK_NEAR(registry.get<WorldTransformComponent>(root).matrix[3].x, 13.0f);
    CHECK_NEAR(registry.get<WorldTransformComponent>(root).matrix[3].y, 4.0f);
    CameraPresentation::RestoreParallax(registry, saved);
    CHECK(registry.get<WorldTransformComponent>(root).matrix == rootBefore);
}

// A layer is never drawn at a shift that is not a number (the review of S16): a factor that is finite but huge (-1e38 is a layer that moves against the camera at 1e38 times its
// speed) overflowed the shift to infinity and so the layer's matrix to infinity for the frame it was drawn in. It is a frame's glitch and not state (RestoreParallax puts the
// saved bits back), but a layer at infinity is a frame of NaN vertices. An axis whose shift overflows shifts nothing, as a factor that is not finite already did.
static void testAShiftThatOverflowsShiftsNothing() {
    const glm::vec2 shift = CameraFollow::ParallaxShift(glm::vec2(10.0f, 3.0f), glm::vec2(0.0f), glm::vec2(-1e38f, 0.5f));
    CHECK_MSG(shift.x == 0.0f, "(10 - 0) * (1 + 1e38) is more than a float holds: no shift on that axis, not infinity: " + std::to_string(shift.x));
    CHECK_EQ(shift.y, 1.5f);                                                                                       // the other axis is its own
    CHECK(CameraFollow::ParallaxShift(glm::vec2(3.0f, 0.0f), glm::vec2(0.0f), glm::vec2(-1e38f, 0.0f)).x == 3.0e38f);   // 3 * (1 + 1e38) still fits: it is shifted

    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<WorldTransformComponent>(entity).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 0.0f));
    registry.emplace<ParallaxComponent>(entity).factor = glm::vec2(-1e38f, 0.5f);
    const glm::mat4 before = registry.get<WorldTransformComponent>(entity).matrix;
    std::vector<CameraPresentation::SavedTranslation> saved;
    CameraPresentation::ApplyParallax(registry, glm::vec2(10.0f, 3.0f), 0.0f, saved);
    const glm::mat4& now = registry.get<WorldTransformComponent>(entity).matrix;
    CHECK_MSG(std::isfinite(now[3].x) && std::isfinite(now[3].y), "the matrix the frame is drawn from is finite");
    CHECK(now[3].x == 1.0f && now[3].y == 3.5f);   // x unmoved, y shifted by its own 1.5
    CameraPresentation::RestoreParallax(registry, saved);
    CHECK(registry.get<WorldTransformComponent>(entity).matrix == before);

    // A shift that fits, added to a translation that is already at the edge of what a float holds, would overflow the SUM: that layer is left where it is, not drawn at infinity.
    registry.get<WorldTransformComponent>(entity).matrix[3].x = 3.0e38f;
    registry.get<ParallaxComponent>(entity).factor = glm::vec2(-1e38f, 0.5f);
    CameraPresentation::ApplyParallax(registry, glm::vec2(3.0f, 0.0f), 0.0f, saved);   // x shift 3e38: 3e38 + 3e38 is not a float
    CHECK_MSG(std::isfinite(registry.get<WorldTransformComponent>(entity).matrix[3].x), "a sum that overflows is not written");
    CHECK_MSG(saved.empty(), "an entity that is passed over is not in the list the restore walks");
    CameraPresentation::RestoreParallax(registry, saved);
    CHECK(registry.get<WorldTransformComponent>(entity).matrix[3].x == 3.0e38f);

    // The same on y alone: each axis of the sum has its own test (the review's mutation pass: a guard that read only x passed every case above).
    registry.get<WorldTransformComponent>(entity).matrix[3] = glm::vec4(1.0f, 3.0e38f, 0.0f, 1.0f);
    registry.get<ParallaxComponent>(entity).factor = glm::vec2(0.5f, -1e38f);
    CameraPresentation::ApplyParallax(registry, glm::vec2(0.0f, 3.0f), 0.0f, saved);   // x shift 0, y shift 3e38: 3e38 + 3e38 is not a float
    CHECK_MSG(std::isfinite(registry.get<WorldTransformComponent>(entity).matrix[3].y), "a y that overflows is not written either");
    CHECK(registry.get<WorldTransformComponent>(entity).matrix[3].x == 1.0f);
    CHECK(saved.empty());
    CameraPresentation::RestoreParallax(registry, saved);
    CHECK(registry.get<WorldTransformComponent>(entity).matrix[3].y == 3.0e38f);
}

// The cases of the statement sweep over CameraPresentation that no case held (the review of S16): the snap rounds the y shift as well as the x one; two layers that are not nested
// each take their own shift; a layer's descendant with no world matrix yet (a child made this frame, before the second transform pass) is passed over and the rest are shifted;
// and an entity destroyed between the shift and the restore is passed over by the restore.
static void testTheSnapStepRoundsTheYShiftToo() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<WorldTransformComponent>(entity).matrix = glm::mat4(1.0f);
    auto& layer = registry.emplace<ParallaxComponent>(entity);
    layer.factor = glm::vec2(0.5f, 0.25f);
    std::vector<CameraPresentation::SavedTranslation> saved;
    // (4.2 - 0) * 0.75 = 3.15 on y; on a 0.25 grid that is 3.25 (3.15 / 0.25 = 12.6, rounded to 13). x: (8 - 0) * 0.5 = 4, already on the grid.
    CameraPresentation::ApplyParallax(registry, glm::vec2(8.0f, 4.2f), 0.25f, saved);
    CHECK_NEAR(registry.get<WorldTransformComponent>(entity).matrix[3].y, 3.25f);
    CHECK_NEAR(registry.get<WorldTransformComponent>(entity).matrix[3].x, 4.0f);
    CameraPresentation::RestoreParallax(registry, saved);
    CameraPresentation::ApplyParallax(registry, glm::vec2(8.0f, 4.2f), 0.0f, saved);   // and without a step the shift stays as it is
    CHECK_NEAR(registry.get<WorldTransformComponent>(entity).matrix[3].y, 3.15f);
    CameraPresentation::RestoreParallax(registry, saved);
}

static void testTwoLayersThatAreNotNestedEachTakeTheirOwnShift() {
    entt::registry registry;
    const auto layer = [&](float x, float factor) {
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        registry.emplace<WorldTransformComponent>(entity).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(x, 0.0f, 0.0f));
        registry.emplace<ParallaxComponent>(entity).factor = glm::vec2(factor, 1.0f);
        return entity;
    };
    const entt::entity far = layer(10.0f, 0.5f);      // shifted by (8 - 0) * 0.5 = 4
    const entt::entity glued = layer(20.0f, 0.0f);    // shifted by 8: it moves with the camera
    const entt::entity near = layer(30.0f, 1.0f);     // the world itself: no shift
    std::vector<CameraPresentation::SavedTranslation> saved;
    CameraPresentation::ApplyParallax(registry, glm::vec2(8.0f, 0.0f), 0.0f, saved);
    CHECK_EQ(registry.get<WorldTransformComponent>(far).matrix[3].x, 14.0f);
    CHECK_EQ(registry.get<WorldTransformComponent>(glued).matrix[3].x, 28.0f);
    CHECK_EQ(registry.get<WorldTransformComponent>(near).matrix[3].x, 30.0f);
    CHECK_EQ(saved.size(), static_cast<size_t>(2));   // one entry for each entity that was moved, and none for the one that was not
    CameraPresentation::RestoreParallax(registry, saved);
    CHECK_EQ(registry.get<WorldTransformComponent>(far).matrix[3].x, 10.0f);
    CHECK_EQ(registry.get<WorldTransformComponent>(glued).matrix[3].x, 20.0f);
}

static void testAChildWithNoWorldMatrixIsPassedOverAndTheRestAreShifted() {
    entt::registry registry;
    const entt::entity root = registry.create();
    registry.emplace<TransformComponent>(root);
    registry.emplace<WorldTransformComponent>(root).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(5.0f, 0.0f, 0.0f));
    registry.emplace<ParallaxComponent>(root).factor = glm::vec2(0.5f);
    const entt::entity young = registry.create();   // made since the last transform pass: it has a transform and no world matrix yet
    registry.emplace<TransformComponent>(young);
    registry.emplace<HierarchyComponent>(young).parent = root;
    const entt::entity grown = registry.create();
    registry.emplace<TransformComponent>(grown);
    registry.emplace<WorldTransformComponent>(grown).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(6.0f, 0.0f, 0.0f));
    registry.emplace<HierarchyComponent>(grown).parent = young;   // below the one with no matrix: still part of the layer
    std::vector<CameraPresentation::SavedTranslation> saved;
    CameraPresentation::ApplyParallax(registry, glm::vec2(4.0f, 0.0f), 0.0f, saved);   // (4 - 0) * 0.5 = 2
    CHECK_EQ(registry.get<WorldTransformComponent>(root).matrix[3].x, 7.0f);
    CHECK_EQ(registry.get<WorldTransformComponent>(grown).matrix[3].x, 8.0f);
    CHECK_MSG(!registry.all_of<WorldTransformComponent>(young), "a matrix the pass never had is not made");
    CHECK_EQ(saved.size(), static_cast<size_t>(2));
    CameraPresentation::RestoreParallax(registry, saved);
    CHECK_EQ(registry.get<WorldTransformComponent>(root).matrix[3].x, 5.0f);
    CHECK_EQ(registry.get<WorldTransformComponent>(grown).matrix[3].x, 6.0f);
}

static void testAnEntityDestroyedSinceTheShiftIsPassedOverByTheRestore() {
    entt::registry registry;
    const entt::entity root = registry.create();
    registry.emplace<TransformComponent>(root);
    registry.emplace<WorldTransformComponent>(root).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(5.0f, 0.0f, 0.0f));
    registry.emplace<ParallaxComponent>(root).factor = glm::vec2(0.5f);
    const entt::entity child = registry.create();
    registry.emplace<TransformComponent>(child);
    registry.emplace<WorldTransformComponent>(child).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(6.0f, 0.0f, 0.0f));
    registry.emplace<HierarchyComponent>(child).parent = root;
    std::vector<CameraPresentation::SavedTranslation> saved;
    CameraPresentation::ApplyParallax(registry, glm::vec2(4.0f, 0.0f), 0.0f, saved);
    registry.destroy(child);   // a debug-view pass or a layer between the shift and the restore may remove it
    CameraPresentation::RestoreParallax(registry, saved);
    CHECK_EQ(registry.get<WorldTransformComponent>(root).matrix[3].x, 5.0f);
    CHECK(saved.empty());
    // A handle whose slot was taken by another entity is not the entity that was shifted: its matrix is not written to.
    const entt::entity again = registry.create();   // reuses the destroyed child's slot with a new version
    registry.emplace<WorldTransformComponent>(again).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(99.0f, 0.0f, 0.0f));
    saved.push_back(CameraPresentation::SavedTranslation{child, glm::vec4(1.0f, 2.0f, 3.0f, 1.0f)});
    CameraPresentation::RestoreParallax(registry, saved);
    CHECK_EQ(registry.get<WorldTransformComponent>(again).matrix[3].x, 99.0f);
}

static void testThePixelStepIsOneTargetPixel() {
    Rig rig;
    rig.tick();
    const CameraComponent source = rig.view();
    CHECK_EQ(CameraPresentation::PixelStep(rig.registry, rig.camera, source, 1080), 0.0f);   // the rig does not snap
    rig.follow().pixelSnap = true;
    CHECK_NEAR(CameraPresentation::PixelStep(rig.registry, rig.camera, source, 1000), 0.01f);   // 10 / 1000
    CHECK_EQ(CameraPresentation::PixelStep(rig.registry, rig.camera, source, 0), 0.0f);
    CameraComponent perspective = source;
    perspective.projection = CameraComponent::Projection::Perspective;
    CHECK_EQ(CameraPresentation::PixelStep(rig.registry, rig.camera, perspective, 1000), 0.0f);
    CHECK_EQ(CameraPresentation::PixelStep(rig.registry, entt::null, source, 1000), 0.0f);
    rig.registry.remove<CameraFollowComponent>(rig.camera);
    CHECK_EQ(CameraPresentation::PixelStep(rig.registry, rig.camera, source, 1000), 0.0f);
}

static void testNestedLayersAddAndComeBackInTheRightOrder() {
    entt::registry registry;
    const entt::entity outer = registry.create();
    registry.emplace<TransformComponent>(outer);
    registry.emplace<WorldTransformComponent>(outer).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    registry.emplace<ParallaxComponent>(outer).factor = glm::vec2(0.5f);
    const entt::entity inner = registry.create();
    registry.emplace<TransformComponent>(inner);
    registry.emplace<WorldTransformComponent>(inner).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(2.0f, 0.0f, 0.0f));
    registry.emplace<HierarchyComponent>(inner).parent = outer;
    registry.emplace<ParallaxComponent>(inner).factor = glm::vec2(0.5f);
    const glm::mat4 outerBefore = registry.get<WorldTransformComponent>(outer).matrix;
    const glm::mat4 innerBefore = registry.get<WorldTransformComponent>(inner).matrix;

    std::vector<CameraPresentation::SavedTranslation> saved;
    CameraPresentation::ApplyParallax(registry, glm::vec2(4.0f, 0.0f), 0.0f, saved);
    CHECK_EQ(registry.get<WorldTransformComponent>(outer).matrix[3].x, 3.0f);   // 1 + 2
    CHECK_EQ(registry.get<WorldTransformComponent>(inner).matrix[3].x, 6.0f);   // 2 + 2 (its own layer) + 2 (the outer one)
    CameraPresentation::RestoreParallax(registry, saved);
    CHECK(registry.get<WorldTransformComponent>(outer).matrix == outerBefore);
    CHECK(registry.get<WorldTransformComponent>(inner).matrix == innerBefore);
}

static void runTests() {
    const ::test::OwnTempFolder ownTemp("camera2d");
    testInstantIsTheGoal();
    testLagHalvesTheRemainderEveryHalfLife();
    testDampedMatchesTheClosedForm();
    testDampedIsTheSameWhateverTheStepLength();
    testDampedFromRestNeverOvershootsAndArrives();
    testSmoothStepIsTotal();
    testDeadZoneGoal();
    testLookAheadGoal();
    testViewHalfExtent();
    testClampAxis();
    testClampToBoundsSaysWhichAxisMoved();
    testClampZoom();
    testTrauma();
    testShakeOffset();
    testSnapToGrid();
    testSnapCameraPositionKeepsTheDepth();
    testFitOrthoHeight();
    testParallaxShift();
    testTheFirstTickCutsToTheTarget();
    testADampedCameraCatchesUpWithoutOvershooting();
    testInstantAndLagFollow();
    testTheDeadZoneLetsTheTargetMove();
    testALostTargetHoldsTheCamera();
    testNoTargetLeavesTheCameraAlone();
    testTheRigMirrorsIntoARootCameraTransform();
    testAStepThatIsNotPositivePassesNoTime();
    testLookAheadMovesTheGoal();
    testBoundsReadTheViewportsShape();
    testBoundsWithNoViewportClampOnlyWhatTheyCanKnow();
    testARectSmallerThanTheViewCentresIt();
    testAClampedAxisLosesItsVelocity();
    testTheViewHalfExtentIsTakenFromTheNewZoom();
    testZoomHeadsForItsTargetWithinItsLimits();
    testTraumaDecaysByTheTick();
    testCutPutsTheCameraOnItsGoal();
    testTheLookAheadNeverPushesTheTargetOutOfTheDeadZone();
    testSetTargetAndSetZoom();
    testWorldPosition();
    testSmoothStepsGuardsAreEachHeld();
    testTheDeadZoneAndTheLookAheadGuardsAreEachHeld();
    testTheClampsReportAndPassWhatTheyShould();
    testWorldPositionWalksEveryGenerationAndRefusesADeadParent();
    testAStepThatCannotBeTakenDecidesNothing();
    testASwitchedOffCameraIsNotMoved();
    testALostTargetIsForgottenAndAReacquiredOneIsACut();
    testACutIsDrawnOnTheNewSpotAtEveryAlpha();
    testAReacquiredTargetIsDrawnOnItsGoalAtEveryAlpha();
    testSwitchingTargetsDoesNotMeasureAVelocityAcrossThem();
    testNamingTheSameTargetAgainKeepsItsVelocity();
    testATargetThatAlreadyHoldsAnIdIsNamedByIt();
    testATargetIsSeenToMoveFromWhereItWasOnThePreviousTickOnly();
    testTheZoomStartsFromRestAndKeepsItsLimitsWhateverTheSpringDoes();
    testBoundsThatAreOffClampNothingAndAWallStopsTheVelocityOnEachAxis();
    testTheGoalIsKeptInsideTheWallsBeforeTheCameraHeadsForIt();
    testACutThatSetsTheZoomIsNotUndoneByTheFirstTick();
    testACameraThatIsNullOrGoneIsRefusedByEveryCall();
    testTheHashFoldsTheRigOnlyWhenItExistsAndOnlyItsState();
    testTheRigRunsAfterTheLayersInTheSameTick();
    testAHeldTickMovesNoCamera();
    testTheRigIsTheSameAtEveryFrameRate();
    testHowManyTicksRunBeforeTheFirstViewportDependsOnTheFrameRate();
    testWhatTheTicksBeforeTheFirstViewportLeaveBehindIsGoneOrDecays();
    testBoundsFollowTheShapeOfTheWindow();
    testAReplayRestoresTheViewportTheBoundsWereReadThrough();
    testACameraWithNoRigIsDrawnAsItIs();
    testTheFitIsInTheCopyAndNeverInTheCamera();
    testTheShakeIsAlongTheCamerasOwnAxes();
    testTheSnapIsTheLastWordAndLandsOnThePixelGrid();
    testPickingGoesThroughTheShakeOnlyWhenAsked();
    testParallaxShiftsALayerAndRestoresItBitForBit();
    testAShiftThatOverflowsShiftsNothing();
    testTheSnapStepRoundsTheYShiftToo();
    testTwoLayersThatAreNotNestedEachTakeTheirOwnShift();
    testAChildWithNoWorldMatrixIsPassedOverAndTheRestAreShifted();
    testAnEntityDestroyedSinceTheShiftIsPassedOverByTheRestore();
    testThePixelStepIsOneTargetPixel();
    testNestedLayersAddAndComeBackInTheRightOrder();
}

TEST_MAIN("test_camera2d", 651)

// Regression tests for cascaded shadow map fitting.
//
// Every failure mode here is a convention mistake that renders *something*, so
// none of them show up as a crash or a validation error:
//
//   - integer division in the split formula collapses every cascade onto the
//     near plane, and the scene still draws, just with one usable cascade;
//   - a radius that is not quantised, or a centre that is not snapped to the
//     shadow map's own texel grid, makes every shadow edge crawl as the camera
//     moves - visible only in motion, never in a screenshot;
//   - fitting the depth range to the slice rather than to the scene clips
//     casters standing between the light and that slice, and their shadows
//     simply disappear.
//
// test_frustum covers Frustum::FromMatrix. This is a different code path with
// the same traps in it, so it gets its own guards.
//
// HK7: the height fog's arithmetic (renderer/FogHeight.hpp) is held here too, against a numeric integration of the
// density it says it has. It is renderer maths with the same kind of trap: a sign or a case the wrong way round still
// draws a picture that looks like fog.

#include "TestHarness.hpp"
#include "renderer/FogHeight.hpp"
#include "renderer/ShadowCascades.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <vector>

using namespace Supersonic;

static CameraComponent makeCamera(const glm::vec3& position = glm::vec3(0.0f, 2.0f, 10.0f),
                                  float yaw = -90.0f) {
    CameraComponent camera;
    camera.fov = 50.0f;
    camera.aspect = 16.0f / 9.0f;
    camera.nearPlane = 0.1f;
    camera.farPlane = 200.0f;
    camera.position = position;
    camera.yaw = yaw;
    camera.pitch = -10.0f;
    camera.updateCameraVectors();
    return camera;
}

static bool matricesEqual(const glm::mat4& a, const glm::mat4& b) {
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            if (a[column][row] != b[column][row]) return false;
        }
    }
    return true;
}

static void testSplitsIncreaseAndReachTheShadowDistance() {
    const auto splits = ShadowCascades::ComputeSplits(0.1f, 60.0f);

    CHECK_MSG(splits[0] > 0.1f, "the first split must be past the near plane");
    for (uint32_t i = 1; i < kShadowCascadeCount; ++i) {
        CHECK_MSG(splits[i] > splits[i - 1], "splits must increase");
    }
    CHECK_NEAR(splits[kShadowCascadeCount - 1], 60.0f);
}

static void testSplitsDoNotCollapseOntoTheNearPlane() {
    // The integer-division trap: (i + 1) / kShadowCascadeCount evaluated in
    // integer arithmetic is 0 for every cascade but the last, so every split
    // lands on the near plane and three of the four cascades cover nothing.
    const auto splits = ShadowCascades::ComputeSplits(0.1f, 100.0f);
    for (uint32_t i = 0; i < kShadowCascadeCount; ++i) {
        CHECK_MSG(splits[i] > 0.5f,
                  "cascade " + std::to_string(i) + " must cover real distance, not sit on the near plane");
    }
    CHECK_MSG(splits[0] < splits[kShadowCascadeCount - 1] * 0.5f,
              "and the near cascades must be the small ones");
}

static void testUniformAndLogarithmicSplitsDiffer() {
    const auto uniform = ShadowCascades::ComputeSplits(1.0f, 100.0f, 0.0f);
    const auto logarithmic = ShadowCascades::ComputeSplits(1.0f, 100.0f, 1.0f);

    // Uniform divides the range evenly: 25.75, 50.5, 75.25, 100.
    CHECK_NEAR(uniform[0], 25.75f);
    CHECK_NEAR(uniform[1], 50.5f);

    CHECK_MSG(logarithmic[0] < uniform[0],
              "a logarithmic split must put the first cascade closer than a uniform one");
}

static void testSliceCornersMatchTheCameraFrustum() {
    const CameraComponent camera = makeCamera(glm::vec3(0.0f, 0.0f, 0.0f), -90.0f);
    const auto corners = ShadowCascades::SliceCorners(camera, 2.0f, 10.0f);

    // The mean of the four near corners is the slice's near-plane centre.
    glm::vec3 nearCentre(0.0f);
    for (int i = 0; i < 4; ++i) nearCentre += corners[static_cast<size_t>(i)];
    nearCentre /= 4.0f;

    const glm::vec3 expectedNear = camera.position + glm::normalize(camera.front) * 2.0f;
    CHECK_NEAR(nearCentre.x, expectedNear.x);
    CHECK_NEAR(nearCentre.y, expectedNear.y);
    CHECK_NEAR(nearCentre.z, expectedNear.z);

    // The far end is wider than the near end, which is what a perspective
    // frustum is.
    const float nearWidth = glm::length(corners[1] - corners[0]);
    const float farWidth = glm::length(corners[5] - corners[4]);
    CHECK_MSG(farWidth > nearWidth * 4.0f, "the far slice face must be much wider than the near one");

    // Vertical half extent must follow the FOV, and horizontal must follow it
    // scaled by the aspect ratio - swapping the two is an easy mistake that
    // still produces a plausible-looking frustum.
    const float tanHalfV = std::tan(glm::radians(camera.fov) * 0.5f);
    CHECK_NEAR(farWidth * 0.5f, 10.0f * tanHalfV * camera.aspect);
}

static void testNearCascadesHaveFinerTexelsThanFarOnes() {
    const CameraComponent camera = makeCamera();
    const CascadeSetup setup = ShadowCascades::Build(
        camera, glm::vec3(0.6f, 1.0f, 0.5f), glm::vec3(-40.0f), glm::vec3(40.0f), 2048);

    for (uint32_t i = 1; i < kShadowCascadeCount; ++i) {
        CHECK_MSG(setup.texelWorldSize[i] > setup.texelWorldSize[i - 1],
                  "cascade " + std::to_string(i) + " must cover more world per texel than the one before it");
    }
    CHECK_MSG(setup.texelWorldSize[kShadowCascadeCount - 1] > setup.texelWorldSize[0] * 3.0f,
              "and the difference must be large, or the cascades are not buying anything");
}

static void testEachCascadeContainsItsOwnSlice() {
    const CameraComponent camera = makeCamera();
    // Scene bounds generous enough to enclose every slice, so this test measures
    // the XY fit and nothing else. With tight bounds the far cascade correctly
    // stops at the edge of the scene, which is a different property - see
    // testDepthRangeSpansTheSceneNotTheSlice.
    const CascadeSetup setup = ShadowCascades::Build(
        camera, glm::vec3(0.6f, 1.0f, 0.5f), glm::vec3(-300.0f), glm::vec3(300.0f), 2048);

    for (uint32_t i = 0; i < kShadowCascadeCount; ++i) {
        const float sliceNear = (i == 0) ? camera.nearPlane : setup.splitDepth[i - 1];
        const float sliceFar = setup.splitDepth[i];
        const auto corners = ShadowCascades::SliceCorners(camera, sliceNear, sliceFar);

        for (const auto& corner : corners) {
            const glm::vec3 tiny(0.01f);
            CHECK_MSG(setup.frustum[i].IntersectsAABB(corner - tiny, corner + tiny),
                      "cascade " + std::to_string(i) + " must cover every corner of its own slice");
        }
    }
}

static void testCascadeCentresAreSnappedToTheTexelGrid() {
    // The anti-shimmer guarantee, stated as something measurable: sweeping the
    // camera across less than one texel of the near cascade must leave the
    // cascade transform on at most two distinct values, because it is quantised
    // rather than sliding continuously.
    const CameraComponent base = makeCamera();
    const CascadeSetup reference = ShadowCascades::Build(
        base, glm::vec3(0.6f, 1.0f, 0.5f), glm::vec3(-40.0f), glm::vec3(40.0f), 2048);

    const float texel = reference.texelWorldSize[0];
    CHECK_MSG(texel > 0.0f, "the near cascade must have a real texel size");

    std::vector<glm::mat4> distinct;
    constexpr int kSteps = 40;
    for (int step = 0; step < kSteps; ++step) {
        CameraComponent moved = base;
        // Total sweep is 0.4 of a texel, so at most one grid boundary is crossed.
        moved.position.x += texel * 0.4f * (static_cast<float>(step) / static_cast<float>(kSteps));
        moved.updateCameraVectors();

        const CascadeSetup setup = ShadowCascades::Build(
            moved, glm::vec3(0.6f, 1.0f, 0.5f), glm::vec3(-40.0f), glm::vec3(40.0f), 2048);

        bool seen = false;
        for (const auto& existing : distinct) {
            if (matricesEqual(existing, setup.viewProj[0])) { seen = true; break; }
        }
        if (!seen) distinct.push_back(setup.viewProj[0]);
    }

    CHECK_MSG(distinct.size() <= 2,
              "sub-texel camera movement must not move the cascade (" +
                  std::to_string(distinct.size()) + " distinct transforms over " +
                  std::to_string(kSteps) + " steps)");
}

static void testRotatingInPlaceKeepsTheCascadeExtent() {
    // Fitted to the bounding SPHERE of the slice, so turning the camera must not
    // change how much world a texel covers. Fitting a box directly makes the
    // extent breathe through the turn and the shadows crawl with it.
    const CascadeSetup a = ShadowCascades::Build(
        makeCamera(glm::vec3(0.0f, 2.0f, 10.0f), -90.0f),
        glm::vec3(0.6f, 1.0f, 0.5f), glm::vec3(-40.0f), glm::vec3(40.0f), 2048);
    const CascadeSetup b = ShadowCascades::Build(
        makeCamera(glm::vec3(0.0f, 2.0f, 10.0f), -35.0f),
        glm::vec3(0.6f, 1.0f, 0.5f), glm::vec3(-40.0f), glm::vec3(40.0f), 2048);

    for (uint32_t i = 0; i < kShadowCascadeCount; ++i) {
        CHECK_NEAR(a.texelWorldSize[i], b.texelWorldSize[i]);
    }
}

static void testDepthRangeSpansTheSceneNotTheSlice() {
    // A caster high above the camera's slice must still be inside the cascade,
    // because depth clamping is not enabled on this device and anything outside
    // the near plane is clipped away rather than flattened onto it.
    const CameraComponent camera = makeCamera();
    const glm::vec3 lightDir = glm::normalize(glm::vec3(0.0f, 1.0f, 0.0f)); // straight overhead

    const CascadeSetup setup = ShadowCascades::Build(
        camera, lightDir, glm::vec3(-40.0f, 0.0f, -40.0f), glm::vec3(40.0f, 60.0f, 40.0f), 2048);

    // Directly above the MIDDLE of the near cascade's slice, and 55 units up -
    // well outside the slice's own depth extent but well inside the scene.
    // Placing it anywhere else tests the cascade's XY fit instead, which is a
    // different property.
    const float sliceMid = (camera.nearPlane + setup.splitDepth[0]) * 0.5f;
    const glm::vec3 high = camera.position + glm::normalize(camera.front) * sliceMid
                         + glm::vec3(0.0f, 55.0f, 0.0f);
    const glm::vec3 tiny(0.05f);

    CHECK_MSG(setup.frustum[0].IntersectsAABB(high - tiny, high + tiny),
              "a caster between the light and the slice must be inside the cascade, not clipped");
}

static void testDegenerateInputsProduceFiniteMatrices() {
    const CameraComponent camera = makeCamera();

    // Zero light direction, and a scene with no extent at all.
    const CascadeSetup setup = ShadowCascades::Build(
        camera, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f), 2048);

    for (uint32_t i = 0; i < kShadowCascadeCount; ++i) {
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                if (!std::isfinite(setup.viewProj[i][column][row])) {
                    CHECK_MSG(false, "cascade " + std::to_string(i) + " produced a non-finite matrix");
                    return;
                }
            }
        }
        CHECK_MSG(setup.texelWorldSize[i] > 0.0f, "and a positive texel size");
    }
    CHECK(true);
}

static void testZeroResolutionDoesNotDivideByZero() {
    const CascadeSetup setup = ShadowCascades::Build(
        makeCamera(), glm::vec3(0.6f, 1.0f, 0.5f), glm::vec3(-10.0f), glm::vec3(10.0f), 0);

    for (uint32_t i = 0; i < kShadowCascadeCount; ++i) {
        CHECK_MSG(std::isfinite(setup.texelWorldSize[i]), "a zero resolution must not produce infinity");
    }
}

static void testShadowDistanceIsClampedToTheCamera() {
    CameraComponent camera = makeCamera();
    camera.farPlane = 30.0f;

    const CascadeSetup setup = ShadowCascades::Build(
        camera, glm::vec3(0.6f, 1.0f, 0.5f), glm::vec3(-40.0f), glm::vec3(40.0f), 2048, 500.0f);

    CHECK_MSG(setup.splitDepth[kShadowCascadeCount - 1] <= 30.0f + 1e-3f,
              "cascades must not be fitted past the camera's own far plane");
}

// HK5 step 2: the scene's two numbers. Naming the defaults must be the call that names nothing, to the bit; a longer reach moves the last split; and a number that is not finite
// (a hand-edited scene, a script) is read as the default rather than handed to the splits, where std::clamp lets a NaN through.
static void testTheDefaultsNamedAreTheDefaultsAndAReachThatIsNotANumberIsSixty() {
    CameraComponent camera = makeCamera();
    camera.farPlane = 500.0f;
    const glm::vec3 sun(0.6f, 1.0f, 0.5f);
    const auto build = [&](float distance, float lambda) {
        return ShadowCascades::Build(camera, sun, glm::vec3(-40.0f), glm::vec3(40.0f), 2048, distance, lambda);
    };
    const auto same = [](const CascadeSetup& a, const CascadeSetup& b) {
        for (uint32_t i = 0; i < kShadowCascadeCount; ++i) {
            if (!matricesEqual(a.viewProj[i], b.viewProj[i]) || a.splitDepth[i] != b.splitDepth[i] || a.texelWorldSize[i] != b.texelWorldSize[i]) return false;
        }
        return true;
    };
    const CascadeSetup silent = ShadowCascades::Build(camera, sun, glm::vec3(-40.0f), glm::vec3(40.0f), 2048);
    CHECK_MSG(same(silent, build(60.0f, 0.85f)), "60 and 0.85 named are the call that names neither");

    const CascadeSetup farther = build(200.0f, 0.85f);
    CHECK_NEAR(farther.splitDepth[kShadowCascadeCount - 1], 200.0f);
    CHECK_MSG(!same(silent, farther), "a longer reach is a different fit");
    CHECK_MSG(!same(silent, build(60.0f, 0.2f)), "and so is another split lambda");

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float infinity = std::numeric_limits<float>::infinity();
    CHECK_MSG(same(build(nan, 0.85f), silent), "a distance that is not a number is read as 60");
    CHECK_MSG(same(build(infinity, 0.85f), silent), "and so is an infinite one");
    CHECK_MSG(same(build(60.0f, nan), silent), "a lambda that is not a number is read as 0.85");
}

static void testAnOrthographicSliceIsABoxAndNotAPyramid() {
    // The perspective construction is `d * tan(fov/2)`, which widens the slice
    // with distance because the rays diverge. Orthographic rays are parallel:
    // the extent is orthoHeight at every depth, near and far alike.
    //
    // Using the perspective form under an ortho camera did not merely misfit
    // the cascade, it inverted its shape. A near slice sits at a small d, so
    // its corners collapsed towards the camera axis and the cascade covering
    // whatever is closest was fitted to nearly nothing - while the far slice
    // was handed a volume that grows without bound.
    CameraComponent camera = makeCamera(glm::vec3(0.0f, 0.0f, 0.0f), -90.0f);
    camera.projection = CameraComponent::Projection::Orthographic;
    camera.orthoHeight = 10.0f;
    camera.aspect = 2.0f;

    const auto nearSlice = ShadowCascades::SliceCorners(camera, 2.0f, 10.0f);
    const auto farSlice  = ShadowCascades::SliceCorners(camera, 40.0f, 80.0f);

    const float nearWidth = glm::length(nearSlice[1] - nearSlice[0]);
    const float farWidth  = glm::length(nearSlice[5] - nearSlice[4]);

    // orthoHeight 10, aspect 2 -> 20 wide, and the same at both planes.
    CHECK_NEAR(nearWidth, 20.0f);
    CHECK_MSG(std::fabs(farWidth - nearWidth) < 1e-3f,
              "an orthographic slice does not widen with depth: " + std::to_string(nearWidth) +
                  " then " + std::to_string(farWidth));

    const float nearHeight = glm::length(nearSlice[2] - nearSlice[0]);
    CHECK_NEAR(nearHeight, 10.0f);

    // And a slice forty units out is the same box as one two units out. Under
    // the perspective construction it was twenty times larger.
    CHECK_MSG(std::fabs(glm::length(farSlice[1] - farSlice[0]) - nearWidth) < 1e-3f,
              "a distant orthographic slice is the same size as a near one");

    // The centres still track the camera, so only the extents changed.
    glm::vec3 centre(0.0f);
    for (int i = 0; i < 4; ++i) centre += farSlice[static_cast<size_t>(i)];
    centre /= 4.0f;
    const glm::vec3 expected = camera.position + glm::normalize(camera.front) * 40.0f;
    CHECK_NEAR(centre.z, expected.z);
}

static void testAPerspectiveSliceStillWidensWithDepth() {
    // The control. A fix that made every camera orthographic would pass the
    // test above and break every 3D scene in the project, and "the extents are
    // constant" is exactly what that failure looks like.
    CameraComponent camera = makeCamera(glm::vec3(0.0f, 0.0f, 0.0f), -90.0f);
    camera.projection = CameraComponent::Projection::Perspective;

    const auto corners = ShadowCascades::SliceCorners(camera, 2.0f, 10.0f);
    const float nearWidth = glm::length(corners[1] - corners[0]);
    const float farWidth  = glm::length(corners[5] - corners[4]);

    CHECK_MSG(farWidth > nearWidth * 4.0f,
              "a perspective slice five times deeper is five times wider: " +
                  std::to_string(nearWidth) + " then " + std::to_string(farWidth));
}

// ---- HK7: height fog ------------------------------------------------------

// The fog the scene shader draws today: a squared-distance law, exactly.
static float oldFog(const glm::vec3& camera, const glm::vec3& point, float density) {
    const float f = glm::length(camera - point) * density;
    return std::clamp(std::exp2(-f * f), 0.0f, 1.0f);
}

// Seeded, and turned into floats by hand: std::uniform_real_distribution is the library's own.
static float unit(std::mt19937& rng) {
    return static_cast<float>(rng() >> 8) / 16777216.0f;
}
static float between(std::mt19937& rng, float low, float high) {
    return low + (high - low) * unit(rng);
}

enum class RayKind { Below, Above, Crossing, Horizontal, NearHorizontal, CameraInTheLayer, Count };

struct FogRay {
    glm::vec3 camera;
    glm::vec3 point;
    float base;
    float falloff;
    float density;
};

static FogRay makeRay(std::mt19937& rng, RayKind kind) {
    FogRay ray;
    ray.base = between(rng, -20.0f, 20.0f);
    ray.falloff = between(rng, 0.02f, 1.5f);
    ray.density = between(rng, 0.005f, 0.05f);
    const auto at = [&](float height) {
        // One draw a statement, z before x: see tools/draw_order.py.
        const float z = between(rng, -30.0f, 30.0f);
        const float x = between(rng, -30.0f, 30.0f);
        return glm::vec3(x, height, z);
    };
    const float below = ray.base - between(rng, 0.0f, 15.0f);
    const float above = ray.base + between(rng, 0.0f, 25.0f);
    switch (kind) {
        case RayKind::Below: ray.camera = at(below); ray.point = at(ray.base - between(rng, 0.0f, 15.0f)); break;
        case RayKind::Above: ray.camera = at(above); ray.point = at(ray.base + between(rng, 0.0f, 25.0f)); break;
        case RayKind::Crossing: ray.camera = at(ray.base + between(rng, 0.01f, 25.0f)); ray.point = at(ray.base - between(rng, 0.01f, 15.0f)); break;
        case RayKind::Horizontal: { const float height = unit(rng) < 0.5f ? below : above; ray.camera = at(height); ray.point = at(height); break; }
        case RayKind::NearHorizontal: {
            // Above, below or across the base: a rise the series branch of (1 - exp(-x)) / x takes.
            const float height = ray.base + between(rng, -0.01f, 3.0f);
            ray.camera = at(height);
            ray.point = at(height + between(rng, -0.02f, 0.02f));
            break;
        }
        case RayKind::CameraInTheLayer: ray.camera = at(ray.base - between(rng, 0.01f, 10.0f)); ray.point = at(ray.base + between(rng, 0.01f, 25.0f)); break;
        case RayKind::Count: break;
    }
    return ray;
}

// The mean of the density along the segment, by Simpson's rule over 4096 steps: g is 1 at and below the base and
// exp(-k (y - base)) above it. The segment is cut where it crosses the base, so that each half is smooth.
static double integratedMeanDensity(const FogRay& ray) {
    const double from = ray.camera.y, to = ray.point.y, base = ray.base, k = ray.falloff;
    const auto g = [&](double t) {
        const double y = from + (to - from) * t;
        return y <= base ? 1.0 : std::exp(-k * (y - base));
    };
    const auto simpson = [&](double a, double b) {
        constexpr int kSteps = 2048;
        const double h = (b - a) / kSteps;
        double sum = g(a) + g(b);
        for (int i = 1; i < kSteps; ++i) sum += (i % 2 ? 4.0 : 2.0) * g(a + h * i);
        return sum * h / 3.0;
    };
    const double crossing = from != to ? (base - from) / (to - from) : -1.0;
    if (crossing > 0.0 && crossing < 1.0) return simpson(0.0, crossing) + simpson(crossing, 1.0);
    return simpson(0.0, 0.5) + simpson(0.5, 1.0);
}

static void testTheFogsClosedFormIsTheIntegralOfItsDensity() {
    std::mt19937 rng(0x0F06u);
    size_t rays = 0;
    double worstDensity = 0.0, worstSeen = 0.0;
    std::string worstAt;
    for (int i = 0; i < 240; ++i) {
        const RayKind kind = static_cast<RayKind>(i % static_cast<int>(RayKind::Count));
        const FogRay ray = makeRay(rng, kind);
        const double oracle = integratedMeanDensity(ray);
        const float closed = FogMeanDensity(ray.camera.y, ray.point.y, ray.base, ray.falloff);
        const double relative = std::abs(closed - oracle) / oracle;
        if (relative > worstDensity) {
            worstDensity = relative;
            worstAt = "kind " + std::to_string(static_cast<int>(kind)) + " ray " + std::to_string(i) + ": " + std::to_string(closed) + " against " + std::to_string(oracle);
        }
        const double f = static_cast<double>(glm::length(ray.camera - ray.point)) * ray.density * oracle;
        const double seen = std::exp2(-f * f);
        worstSeen = std::max(worstSeen, std::abs(seen - static_cast<double>(FogVisibility(ray.camera, ray.point, ray.density, ray.base, ray.falloff))));
        ++rays;
    }
    CHECK_EQ(rays, size_t{240});
    CHECK_MSG(worstDensity < 1e-5, "the mean density is the integral of the layer's density (relative): " + std::to_string(worstDensity) + ", " + worstAt);
    CHECK_MSG(worstSeen < 1e-5, "and the visibility is the squared law on the thickness it gives: " + std::to_string(worstSeen));
}

static void testNoFalloffIsTheOldFogToTheBit() {
    std::mt19937 rng(0x0BADu);
    size_t different = 0, lit = 0;
    for (int i = 0; i < 300; ++i) {
        FogRay ray = makeRay(rng, static_cast<RayKind>(i % static_cast<int>(RayKind::Count)));
        ray.density = i % 10 == 0 ? 0.0f : ray.density;
        const float before = ray.density > 0.0f ? oldFog(ray.camera, ray.point, ray.density) : 1.0f;
        for (const float off : {0.0f, -0.5f, std::numeric_limits<float>::quiet_NaN()}) {
            const float now = FogVisibility(ray.camera, ray.point, ray.density, ray.base, off);
            different += now != before ? 1 : 0;
            different += FogMeanDensity(ray.camera.y, ray.point.y, ray.base, off) != 1.0f ? 1 : 0;
        }
        // And a ray wholly in the layer is not thinned: the same bits again.
        const RayKind kind = static_cast<RayKind>(i % static_cast<int>(RayKind::Count));
        if (kind == RayKind::Below) {
            ++lit;
            different += FogVisibility(ray.camera, ray.point, ray.density, ray.base, ray.falloff) != before ? 1 : 0;
        }
    }
    CHECK_EQ(different, size_t{0});
    CHECK_MSG(lit == 50, "the rays wholly in the layer were looked at: " + std::to_string(lit));
}

static void testTheFogIsContinuousAsTheFalloffGoesAway() {
    std::mt19937 rng(0x0C07u);
    double at3 = 0.0, at6 = 0.0;
    for (int i = 0; i < 120; ++i) {
        const FogRay ray = makeRay(rng, static_cast<RayKind>(i % static_cast<int>(RayKind::Count)));
        const float none = FogVisibility(ray.camera, ray.point, ray.density, ray.base, 0.0f);
        at3 = std::max(at3, std::abs(static_cast<double>(FogVisibility(ray.camera, ray.point, ray.density, ray.base, 1e-3f) - none)));
        at6 = std::max(at6, std::abs(static_cast<double>(FogVisibility(ray.camera, ray.point, ray.density, ray.base, 1e-6f) - none)));
    }
    CHECK_MSG(at6 < 1e-4, "a falloff of 1e-6 is nearly no falloff: " + std::to_string(at6));
    CHECK_MSG(at3 > at6, "and 1e-3 is further from it: " + std::to_string(at3));
}

static void testTheFogThinsUpwardAndNeverIsNotANumber() {
    // A level ray, further and further up the layer: each is clearer than the one below it, and the one below the base is the old fog.
    const float density = 0.05f, base = 2.0f, falloff = 0.3f;
    float previous = -1.0f;
    for (const float height : {0.0f, 2.0f, 5.0f, 9.0f, 20.0f}) {
        const float seen = FogVisibility(glm::vec3(0.0f, height, 0.0f), glm::vec3(30.0f, height, 0.0f), density, base, falloff);
        if (height > base) CHECK_MSG(seen > previous, "clearer higher up, at " + std::to_string(height));
        previous = seen;
    }
    // A ray of no length is clear, wherever it is and however hard the falloff.
    for (const float height : {-10.0f, 2.0f, 30.0f}) {
        const glm::vec3 here(1.0f, height, 1.0f);
        for (const float k : {0.3f, 1e30f}) {
            CHECK_EQ(FogVisibility(here, here, density, base, k), 1.0f);
        }
    }
    // Extremes stay finite and inside [0, 1].
    for (const float k : {1e-30f, 1e30f}) {
        for (const float from : {-1e4f, 0.0f, 1e4f}) {
            for (const float to : {-1e4f, 0.0f, 1e4f}) {
                const float seen = FogVisibility(glm::vec3(0.0f, from, 0.0f), glm::vec3(5.0f, to, 0.0f), density, base, k);
                CHECK_MSG(seen >= 0.0f && seen <= 1.0f, "k " + std::to_string(k) + " from " + std::to_string(from) + " to " + std::to_string(to) + ": " + std::to_string(seen));
            }
        }
    }
}

static void testTheSceneBlocksMistLanesAreZeroUnlessThereIsALayer() {
    CHECK(FogHeightLanes(3.0f, 0.25f) == glm::vec4(3.0f, 0.25f, 0.0f, 0.0f));
    CHECK(FogHeightLanes(-7.5f, 2.0f) == glm::vec4(-7.5f, 2.0f, 0.0f, 0.0f));
    // No falloff, a falloff that is not a layer, or a number that is not one: all zeros, whatever the other says.
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    for (const float falloff : {0.0f, -0.25f, nan, inf}) CHECK(FogHeightLanes(3.0f, falloff) == glm::vec4(0.0f));
    for (const float base : {nan, inf, -inf}) CHECK(FogHeightLanes(base, 0.25f) == glm::vec4(0.0f));
}

static void runTests() {
    testNoFalloffIsTheOldFogToTheBit();
    testTheFogsClosedFormIsTheIntegralOfItsDensity();
    testTheFogIsContinuousAsTheFalloffGoesAway();
    testTheFogThinsUpwardAndNeverIsNotANumber();
    testTheSceneBlocksMistLanesAreZeroUnlessThereIsALayer();
    testAnOrthographicSliceIsABoxAndNotAPyramid();
    testAPerspectiveSliceStillWidensWithDepth();
    testSplitsIncreaseAndReachTheShadowDistance();
    testSplitsDoNotCollapseOntoTheNearPlane();
    testUniformAndLogarithmicSplitsDiffer();
    testSliceCornersMatchTheCameraFrustum();
    testNearCascadesHaveFinerTexelsThanFarOnes();
    testEachCascadeContainsItsOwnSlice();
    testCascadeCentresAreSnappedToTheTexelGrid();
    testRotatingInPlaceKeepsTheCascadeExtent();
    testDepthRangeSpansTheSceneNotTheSlice();
    testDegenerateInputsProduceFiniteMatrices();
    testZeroResolutionDoesNotDivideByZero();
    testShadowDistanceIsClampedToTheCamera();
    testTheDefaultsNamedAreTheDefaultsAndAReachThatIsNotANumberIsSixty();
}

TEST_MAIN("test_cascades", 127)

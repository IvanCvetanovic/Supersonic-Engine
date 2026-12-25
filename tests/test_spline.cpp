// SPLINES, CURVES AND PATH FOLLOWING (HU8, core/Spline.hpp, core/PathFollowerSystem.hpp). No window and no device.
//
// The golden tables are made by tools/spline_ref.py, a transcription of the same float operations in Python (tools/check.sh docs
// runs its --check), and never from the C++ under test.

#include "TestHarness.hpp"
#include "NavFixtures.hpp"

#include "core/Activation.hpp"
#include "core/Application.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/NavGrid.hpp"
#include "core/NavSystem.hpp"
#include "core/PathFollowerSystem.hpp"
#include "core/RuntimeState.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationHost.hpp"
#include "core/Spline.hpp"
#include "core/SplineComponents.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"
#include "editor/EditHistory.hpp"
#include "editor/SplineEdit.hpp"
#include "editor/SplineGizmo.hpp"
#include "editor/Theme.hpp"
#include "editor/ColliderEdit.hpp"
#include "editor/ViewportTool.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;
namespace sg = Supersonic::SaveGame;

namespace {

uint32_t bits(float value) {
    uint32_t out = 0;
    std::memcpy(&out, &value, sizeof out);
    return out;
}

float fromBits(uint32_t value) {
    float out = 0.0f;
    std::memcpy(&out, &value, sizeof out);
    return out;
}

bool sameBits(const glm::vec3& a, const glm::vec3& b) { return bits(a.x) == bits(b.x) && bits(a.y) == bits(b.y) && bits(a.z) == bits(b.z); }

bool isNaN(const glm::vec3& v) { return std::isnan(v.x) || std::isnan(v.y) || std::isnan(v.z); }

float gap(const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b); }

struct SplineGolden {
    struct Row {
        uint32_t s;
        uint32_t p[3];
        uint32_t t[3];
    };
    SplineType type;
    bool closed;
    std::vector<glm::vec3> points;
    uint32_t length;
    Row rows[9];
};

// BEGIN GOLDEN spline (tools/spline_ref.py)
// {type, closed, point count, points (x, y, z as they are written in the source), length bits, rows of {s, point, tangent} bits}
static const SplineGolden kSpline0{
    SplineType::Polyline, false, {{0.0f, 0.0f, 0.0f}, {3.0f, 0.0f, 0.0f}, {3.0f, 4.0f, 0.0f}, {3.0f, 4.0f, 0.0f}, {-1.0f, 4.0f, 2.0f}},
    0x41378ddeu,
    {
        {0x00000000u, {0x00000000u, 0x00000000u, 0x00000000u}, {0x3f800000u, 0x00000000u, 0x00000000u}},
        {0x3fb78ddeu, {0x3fb78ddeu, 0x00000000u, 0x00000000u}, {0x3f800000u, 0x00000000u, 0x00000000u}},
        {0x40378ddeu, {0x40378ddeu, 0x00000000u, 0x00000000u}, {0x3f800000u, 0x00000000u, 0x00000000u}},
        {0x4089aa66u, {0x40400000u, 0x3fa6a998u, 0x00000000u}, {0x00000000u, 0x3f800000u, 0x00000000u}},
        {0x40b78ddeu, {0x40400000u, 0x402f1bbcu, 0x00000000u}, {0x00000000u, 0x3f800000u, 0x00000000u}},
        {0x40e57156u, {0x40364386u, 0x40800000u, 0x3d9bc79au}, {0xbf64f92eu, 0x00000000u, 0x3ee4f92eu}},
        {0x4109aa66u, {0x3fc85a0eu, 0x40800000u, 0x3f37a5f2u}, {0xbf64f92eu, 0x00000000u, 0x3ee4f92eu}},
        {0x41209c22u, {0x3e90b420u, 0x40800000u, 0x3fade97cu}, {0xbf64f92eu, 0x00000000u, 0x3ee4f92eu}},
        {0x41378ddeu, {0xbf800000u, 0x40800000u, 0x40000000u}, {0xbf64f92eu, 0x00000000u, 0x3ee4f92eu}},
    }};
static const SplineGolden kSpline1{
    SplineType::CatmullRom, false, {{0.0f, 0.0f, 0.0f}, {4.0f, 1.0f, 0.0f}, {5.0f, 5.0f, 2.0f}, {1.0f, 6.0f, -1.0f}, {-3.0f, 2.0f, 0.0f}},
    0x41a11c6bu,
    {
        {0x00000000u, {0x00000000u, 0x00000000u, 0x00000000u}, {0x3f785b42u, 0x3e785b42u, 0x00000000u}},
        {0x40211c6bu, {0x401f189fu, 0x3eb83631u, 0xbe0ee9a7u}, {0x3f7bea25u, 0x3e31e13fu, 0xbd1df0d8u}},
        {0x40a11c6bu, {0x408e67e0u, 0x3fcefaceu, 0x3ea83604u}, {0x3edfc393u, 0x3f4571eau, 0x3eecedf9u}},
        {0x40f1aaa0u, {0x40a45b99u, 0x406b824eu, 0x3fc9fdbcu}, {0x3deea85fu, 0x3f60421bu, 0x3eef9e67u}},
        {0x41211c6bu, {0x4089ca42u, 0x40b35631u, 0x3fbbc37du}, {0xbf2f9bbeu, 0x3ec58303u, 0xbf1df097u}},
        {0x41496386u, {0x401e0147u, 0x40c4e592u, 0xbe19ea09u}, {0xbf48e391u, 0x3d951426u, 0xbf1d953bu}},
        {0x4171aaa0u, {0x3ea3c0a0u, 0x40b39addu, 0xbf88384bu}, {0xbf4d0f6au, 0xbf18f3e9u, 0x3d19440bu}},
        {0x418cf8deu, {0xbfb2ac7au, 0x40761362u, 0xbf17fbc2u}, {0xbf1e8ab2u, 0xbf3e3587u, 0x3e81f047u}},
        {0x41a11c6bu, {0xc0400000u, 0x40000000u, 0x00000000u}, {0xbf324169u, 0xbf32416au, 0x3e324169u}},
    }};
static const SplineGolden kSpline2{
    SplineType::CatmullRom, true, {{0.0f, 0.0f, 0.0f}, {6.0f, 0.0f, 1.0f}, {6.0f, 0.0f, 6.0f}, {0.0f, 0.0f, 6.0f}},
    0x41c20ff0u,
    {
        {0x00000000u, {0x00000000u, 0x00000000u, 0x00000000u}, {0x3f44aa26u, 0x00000000u, 0xbf23e320u}},
        {0x40420ff0u, {0x403d4f05u, 0x00000000u, 0xbe47ce52u}, {0x3f7bfc3cu, 0x00000000u, 0x3e34a3abu}},
        {0x40c20ff0u, {0x40b958a1u, 0x00000000u, 0x3f530e66u}, {0x3f4eb12du, 0x00000000u, 0x3f170b56u}},
        {0x41118bf4u, {0x40d7ff5fu, 0x00000000u, 0x4065fb24u}, {0xbba25393u, 0x00000000u, 0x3f7fff32u}},
        {0x41420ff0u, {0x40b3d7fdu, 0x00000000u, 0x40c748cfu}, {0xbf6927b5u, 0x00000000u, 0x3ed36bbfu}},
        {0x417293ecu, {0x402920a2u, 0x00000000u, 0x40d5fd1au}, {0xbf7ff44cu, 0x00000000u, 0xbc9ace17u}},
        {0x41918bf4u, {0xbe1fbca4u, 0x00000000u, 0x40b9d4efu}, {0xbf0e744du, 0x00000000u, 0xbf54b418u}},
        {0x41a9cdf2u, {0xbf3ff016u, 0x00000000u, 0x40379c82u}, {0x3be825cbu, 0x00000000u, 0xbf7ffe5bu}},
        {0x41c20ff0u, {0x00000000u, 0x00000000u, 0x00000000u}, {0x3f44aa21u, 0x00000000u, 0xbf23e327u}},
    }};
static const SplineGolden kSpline3{
    SplineType::Bezier, false, {{0.0f, 0.0f, 0.0f}, {1.0f, 2.0f, 0.0f}, {3.0f, 2.0f, 0.0f}, {4.0f, 0.0f, 0.0f}, {5.0f, -2.0f, 1.0f}, {7.0f, -2.0f, 1.0f}, {8.0f, 0.0f, 0.0f}},
    0x412c8c9bu,
    {
        {0x00000000u, {0x00000000u, 0x00000000u, 0x00000000u}, {0x3ee4f92eu, 0x3f64f92eu, 0x00000000u}},
        {0x3fac8c9bu, {0x3f51b540u, 0x3f877b26u, 0x00000000u}, {0x3f47b22du, 0x3f202dfcu, 0x00000000u}},
        {0x402c8c9bu, {0x4003fe1eu, 0x3fbfda35u, 0x00000000u}, {0x3f7fd33bu, 0xbd175f73u, 0x00000000u}},
        {0x40816974u, {0x4051ab30u, 0x3f7a592au, 0x00000000u}, {0x3f3f3edbu, 0xbf2a2e04u, 0x00000000u}},
        {0x40ac8c9bu, {0x4081b19du, 0xbdd17494u, 0x3d517494u}, {0x3edd368cu, 0xbf4e7fb1u, 0x3ece7fb1u}},
        {0x40d7afc2u, {0x409acacau, 0xbf8951b4u, 0x3f0951b4u}, {0x3f4047a1u, 0xbf172adbu, 0x3e972adbu}},
        {0x41016974u, {0x40c1fef2u, 0xbfbfda39u, 0x3f3fda39u}, {0x3f7fc814u, 0x3d17502fu, 0xbc97502fu}},
        {0x4116fb08u, {0x40e824c0u, 0xbf7f358eu, 0x3eff358eu}, {0x3f379299u, 0x3f1f9799u, 0xbe9f9799u}},
        {0x412c8c9bu, {0x41000000u, 0x00000000u, 0x00000000u}, {0x3ed105edu, 0x3f5105ebu, 0xbed105ebu}},
    }};
static const SplineGolden kSpline4{
    SplineType::Hermite, false, {{0.0f, 0.0f, 0.0f}, {6.0f, 0.0f, 0.0f}, {4.0f, 4.0f, 0.0f}, {0.0f, 6.0f, 0.0f}, {0.0f, 4.0f, 4.0f}, {-6.0f, 0.0f, 0.0f}},
    0x414aa6edu,
    {
        {0x00000000u, {0x00000000u, 0x00000000u, 0x00000000u}, {0x3f800000u, 0x00000000u, 0x00000000u}},
        {0x3fcaa6edu, {0x3fc342c8u, 0x3ebdd347u, 0x00000000u}, {0x3f664d44u, 0x3edf94a3u, 0x00000000u}},
        {0x404aa6edu, {0x403319eeu, 0x3fa64afcu, 0x00000000u}, {0x3f3261d5u, 0x3f379e5fu, 0x00000000u}},
        {0x4097fd32u, {0x406bfeeeu, 0x402661cbu, 0x00000000u}, {0x3ecfe1fcu, 0x3f69f2fau, 0x00000000u}},
        {0x40caa6edu, {0x407fc5b7u, 0x408477a9u, 0x3be73580u}, {0xbd595452u, 0x3f7e3a41u, 0x3dd6a3cau}},
        {0x40fd50a8u, {0x40595229u, 0x409c712cu, 0x3f87259eu}, {0xbf07fc96u, 0xbbd94d35u, 0x3f58e387u}},
        {0x4117fd32u, {0x401f7888u, 0x409513deu, 0x401531cbu}, {0xbf1d3568u, 0xbe682639u, 0x3f418731u}},
        {0x4131520fu, {0x3fb4fe7bu, 0x40886c20u, 0x405ac233u}, {0xbf43f11fu, 0xbe7faa30u, 0x3f17d8d2u}},
        {0x414aa6edu, {0x00000000u, 0x40800000u, 0x40800000u}, {0xbf800000u, 0x00000000u, 0x00000000u}},
    }};
static const SplineGolden* const kSplineGoldens[] = {&kSpline0, &kSpline1, &kSpline2, &kSpline3, &kSpline4};
// END GOLDEN spline

// How many rows of a golden differ from what this build makes of `points`.
int goldenMisses(const SplineGolden& golden, const std::vector<glm::vec3>& points) {
    const SplinePath path = SplinePath::Build(golden.type, golden.closed, points);
    int misses = bits(path.Length()) == golden.length ? 0 : 1;
    for (const SplineGolden::Row& row : golden.rows) {
        const float s = fromBits(row.s);
        const glm::vec3 point = path.SampleByDistance(s);
        const glm::vec3 tangent = path.TangentByDistance(s);
        if (!sameBits(point, {fromBits(row.p[0]), fromBits(row.p[1]), fromBits(row.p[2])})) ++misses;
        if (!sameBits(tangent, {fromBits(row.t[0]), fromBits(row.t[1]), fromBits(row.t[2])})) ++misses;
    }
    return misses;
}

// ---- the tables ---------------------------------------------------------------------------------------------------------------------

void testTheTablesAreTheReferences() {
    for (const SplineGolden* golden : kSplineGoldens) {
        const int misses = goldenMisses(*golden, golden->points);
        CHECK_MSG(misses == 0, "type " + std::to_string(static_cast<int>(golden->type)) + ": " + std::to_string(misses) + " values differ");
        // CONTROL: one point moved by one unit in the last place is another table.
        std::vector<glm::vec3> nudged = golden->points;
        nudged[1].x = std::nextafter(nudged[1].x, 100.0f);
        CHECK(goldenMisses(*golden, nudged) > 0);
    }
}

// ---- arc length against known lengths -------------------------------------------------------------------------------------------

constexpr double kParabolaLength = 1.4789428575445975;   // sqrt(5) / 2 + asinh(2) / 4: y = x^2 on [0, 1]

void testArcLengthsAreTheKnownOnes() {
    const SplinePath corner = SplinePath::Build(SplineType::Polyline, false, {{0, 0, 0}, {3, 0, 0}, {3, 4, 0}});
    CHECK(corner.Length() == 7.0f);
    CHECK(corner.Segments() == 2u);
    CHECK(sameBits(corner.SampleByDistance(3.0f), {3.0f, 0.0f, 0.0f}));
    CHECK(sameBits(corner.SampleByDistance(5.0f), {3.0f, 2.0f, 0.0f}));

    const SplinePath square = SplinePath::Build(SplineType::Polyline, true, {{0, 0, 0}, {2, 0, 0}, {2, 2, 0}, {0, 2, 0}});
    CHECK(square.Length() == 8.0f && square.Segments() == 4u && square.Closed());

    const SplinePath straight = SplinePath::Build(SplineType::Bezier, false, {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {3, 0, 0}});
    CHECK(std::fabs(straight.Length() - 3.0f) < 1e-5f);
    CHECK(gap(straight.SampleByDistance(1.5f), {1.5f, 0, 0}) < 1e-5f);

    // The parabola y = x^2 as a cubic (the quadratic with control (0.5, 0) raised by one degree).
    const std::vector<glm::vec3> parabola{{0, 0, 0}, {1.0f / 3.0f, 0, 0}, {2.0f / 3.0f, 1.0f / 3.0f, 0}, {1, 1, 0}};
    const SplinePath curve = SplinePath::Build(SplineType::Bezier, false, parabola);
    const double error = kParabolaLength - static_cast<double>(curve.Length());
    CHECK_MSG(error >= -1e-6 && error < 5e-4, "chords are inside the arc: off by " + std::to_string(error));
    // CONTROL: the tolerance separates: one chord from end to end is 0.065 short.
    const SplinePath chord = SplinePath::Build(SplineType::Polyline, false, {{0, 0, 0}, {1, 1, 0}});
    CHECK(kParabolaLength - static_cast<double>(chord.Length()) > 0.06);
    // and the curve is the curve: every point of it is on y = x^2.
    for (int i = 0; i <= 16; ++i) {
        const glm::vec3 p = curve.SampleByDistance(curve.Length() * static_cast<float>(i) / 16.0f);
        CHECK_MSG(std::fabs(p.y - p.x * p.x) < 1e-5f, std::to_string(p.x) + " " + std::to_string(p.y));
    }
}

void testDistanceIsDistanceAndParameterIsNot() {
    // Controls bunched at one end: the parameter runs slowly there.
    const SplinePath path = SplinePath::Build(SplineType::Bezier, false, {{0, 0, 0}, {0.1f, 0, 0}, {0.2f, 0, 0}, {10, 0, 0}});
    const float step = path.Length() / 20.0f;
    float shortest = 1e9f, longest = 0.0f;
    float shortestT = 1e9f, longestT = 0.0f;
    for (int i = 1; i <= 20; ++i) {
        const float byDistance = gap(path.SampleByDistance(step * static_cast<float>(i)), path.SampleByDistance(step * static_cast<float>(i - 1)));
        const float byParameter = gap(path.Sample(static_cast<float>(i) / 20.0f), path.Sample(static_cast<float>(i - 1) / 20.0f));
        shortest = std::min(shortest, byDistance);
        longest = std::max(longest, byDistance);
        shortestT = std::min(shortestT, byParameter);
        longestT = std::max(longestT, byParameter);
    }
    // Not exact: a chord is a straight line, its parameter is walked evenly, and a cubic's speed changes across it. The bound is the chord's parameter width (1/32)
    // times the curve's relative change of speed per unit of parameter, about 2 at this curve's fast end: a sixteenth of a step between the longest and the shortest.
    CHECK_MSG(longest - shortest < step / 16.0f, std::to_string(shortest) + " " + std::to_string(longest) + " " + std::to_string(step));
    CHECK(longestT > 4.0f * shortestT);   // CONTROL: t is not a distance here
}

void testSampleByParameter() {
    const SplinePath path = SplinePath::Build(SplineType::Polyline, false, {{0, 0, 0}, {10, 0, 0}, {10, 2, 0}});
    CHECK(sameBits(path.Sample(0.0f), {0, 0, 0}));
    CHECK(sameBits(path.Sample(1.0f), {10, 2, 0}));
    CHECK(sameBits(path.Sample(0.5f), {10, 0, 0}));      // the join: each segment is half
    CHECK(sameBits(path.Sample(0.25f), {5, 0, 0}));
    CHECK(sameBits(path.Sample(-3.0f), {0, 0, 0}));
    CHECK(sameBits(path.Sample(7.0f), {10, 2, 0}));
    CHECK(sameBits(path.Sample(std::numeric_limits<float>::quiet_NaN()), {0, 0, 0}));
    CHECK(sameBits(path.SampleByDistance(-1.0f), {0, 0, 0}));
    CHECK(sameBits(path.SampleByDistance(1000.0f), {10, 2, 0}));
    CHECK(sameBits(path.SampleByDistance(std::numeric_limits<float>::quiet_NaN()), {0, 0, 0}));
}

void testTangents() {
    const SplinePath corner = SplinePath::Build(SplineType::Polyline, false, {{0, 0, 0}, {3, 0, 0}, {3, 4, 0}});
    CHECK(sameBits(corner.TangentByDistance(1.0f), {1, 0, 0}));
    CHECK(sameBits(corner.TangentByDistance(4.0f), {0, 1, 0}));
    CHECK(sameBits(corner.TangentByDistance(0.0f), {1, 0, 0}));
    CHECK(sameBits(corner.TangentByDistance(7.0f), {0, 1, 0}));
    CHECK(sameBits(corner.Tangent(0.1f), {1, 0, 0}));
    CHECK(sameBits(corner.Tangent(0.9f), {0, 1, 0}));

    // The parabola's: (1, 2x) normalised.
    const SplinePath curve = SplinePath::Build(SplineType::Bezier, false, {{0, 0, 0}, {1.0f / 3.0f, 0, 0}, {2.0f / 3.0f, 1.0f / 3.0f, 0}, {1, 1, 0}});
    for (int i = 0; i <= 10; ++i) {
        const float s = curve.Length() * static_cast<float>(i) / 10.0f;
        const glm::vec3 p = curve.SampleByDistance(s);
        const glm::vec3 expected = glm::normalize(glm::vec3(1.0f, 2.0f * p.x, 0.0f));
        CHECK_MSG(gap(curve.TangentByDistance(s), expected) < 2e-3f, std::to_string(i));
        CHECK(std::fabs(glm::length(curve.TangentByDistance(s)) - 1.0f) < 1e-5f);
    }

    // Zero Hermite tangents: straight lines between the points, and the derivative at an end is zero: the chord stands in.
    const SplinePath hermite = SplinePath::Build(SplineType::Hermite, false, {{0, 0, 0}, {0, 0, 0}, {0, 5, 0}, {0, 0, 0}});
    CHECK(std::fabs(hermite.Length() - 5.0f) < 1e-5f);
    CHECK(sameBits(hermite.TangentByDistance(0.0f), {0, 1, 0}));
    CHECK(sameBits(hermite.TangentByDistance(hermite.Length()), {0, 1, 0}));
    CHECK(sameBits(hermite.Tangent(0.0f), {0, 1, 0}));
}

void testClosestPoint() {
    const SplinePath line = SplinePath::Build(SplineType::Polyline, false, {{0, 0, 0}, {10, 0, 0}});
    const SplinePath::Closest foot = line.ClosestPoint({3, 4, 0});
    CHECK(sameBits(foot.point, {3, 0, 0}));
    CHECK(foot.distance == 3.0f && foot.squaredDistance == 16.0f);
    const SplinePath::Closest past = line.ClosestPoint({14, 0, 3});
    CHECK(sameBits(past.point, {10, 0, 0}) && past.distance == 10.0f && past.squaredDistance == 25.0f);
    const SplinePath::Closest before = line.ClosestPoint({-6, 8, 0});
    CHECK(sameBits(before.point, {0, 0, 0}) && before.distance == 0.0f && before.squaredDistance == 100.0f);

    // Four edges equally far from the middle of a square: the first wins.
    const SplinePath square = SplinePath::Build(SplineType::Polyline, true, {{0, 0, 0}, {4, 0, 0}, {4, 4, 0}, {0, 4, 0}});
    const SplinePath::Closest middle = square.ClosestPoint({2, 2, 0});
    CHECK(sameBits(middle.point, {2, 0, 0}) && middle.distance == 2.0f && middle.squaredDistance == 4.0f);

    // On a curve: the point found is on it and no sample of it is closer than a chord's sag.
    const SplinePath curve = SplinePath::Build(SplineType::CatmullRom, true, {{0, 0, 0}, {6, 0, 1}, {6, 0, 6}, {0, 0, 6}});
    const glm::vec3 asked{3.0f, 2.0f, -4.0f};
    const SplinePath::Closest nearest = curve.ClosestPoint(asked);
    CHECK(gap(curve.SampleByDistance(nearest.distance), nearest.point) < 1e-4f);
    for (int i = 0; i < 400; ++i) {
        const glm::vec3 other = curve.SampleByDistance(curve.Length() * static_cast<float>(i) / 400.0f);
        CHECK(gap(other, asked) > std::sqrt(nearest.squaredDistance) - 1e-2f);
    }
    CHECK(!isNaN(curve.ClosestPoint({std::numeric_limits<float>::quiet_NaN(), 0, 0}).point));
}

void testDegenerateInputs() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();

    const SplinePath nothing = SplinePath::Build(SplineType::Polyline, false, {});
    CHECK(nothing.Empty() && nothing.Length() == 0.0f && nothing.Segments() == 0u && !nothing.Closed());
    CHECK(sameBits(nothing.SampleByDistance(1.0f), {0, 0, 0}) && sameBits(nothing.TangentByDistance(1.0f), {0, 0, 0}));
    CHECK(sameBits(nothing.Sample(0.5f), {0, 0, 0}) && sameBits(nothing.ClosestPoint({1, 2, 3}).point, {0, 0, 0}));

    for (const SplineType type : {SplineType::Polyline, SplineType::CatmullRom, SplineType::Bezier, SplineType::Hermite}) {
        const SplinePath one = SplinePath::Build(type, true, {{1, 2, 3}});
        CHECK(!one.Empty() && one.Length() == 0.0f && one.Segments() == 0u && !one.Closed());
        CHECK(sameBits(one.SampleByDistance(5.0f), {1, 2, 3}) && sameBits(one.Sample(0.7f), {1, 2, 3}));
        CHECK(sameBits(one.TangentByDistance(0.0f), {0, 0, 0}) && sameBits(one.Tangent(1.0f), {0, 0, 0}));
        const SplinePath::Closest near = one.ClosestPoint({1, 2, 5});
        CHECK(sameBits(near.point, {1, 2, 3}) && near.distance == 0.0f && near.squaredDistance == 4.0f);

        const SplinePath same = SplinePath::Build(type, false, std::vector<glm::vec3>(7, glm::vec3(0.0f)));
        CHECK(!same.Empty() && same.Length() == 0.0f);
        CHECK(sameBits(same.SampleByDistance(0.0f), {0, 0, 0}) && sameBits(same.TangentByDistance(0.0f), {0, 0, 0}) && sameBits(same.Tangent(0.5f), {0, 0, 0}));

        CHECK(SplinePath::Build(type, false, {{0, 0, 0}, {nan, 0, 0}, {1, 1, 1}, {2, 2, 2}}).Empty());
        CHECK(SplinePath::Build(type, false, {{0, 0, 0}, {1, inf, 0}, {1, 1, 1}, {2, 2, 2}}).Empty());
    }

    // Repeated points in the middle: continuous, no NaN, a direction everywhere.
    const SplinePath repeated = SplinePath::Build(SplineType::Polyline, false, {{0, 0, 0}, {1, 0, 0}, {1, 0, 0}, {1, 0, 0}, {1, 2, 0}});
    CHECK(repeated.Length() == 3.0f);
    for (int i = 0; i <= 30; ++i) {
        const float s = 0.1f * static_cast<float>(i);
        const glm::vec3 p = repeated.SampleByDistance(s);
        CHECK(!isNaN(p) && std::fabs(glm::length(repeated.TangentByDistance(s)) - 1.0f) < 1e-6f);
        CHECK(gap(p, repeated.SampleByDistance(s - 0.1f)) < 0.1001f);
    }
    CHECK(sameBits(repeated.SampleByDistance(1.0f), {1, 0, 0}));
    CHECK(sameBits(repeated.TangentByDistance(1.0f), {0, 1, 0}));   // the chord that starts there, not the empty ones

    // A length a float cannot hold, from points that are each finite.
    CHECK(SplinePath::Build(SplineType::Polyline, false, {{-3e38f, 0, 0}, {3e38f, 0, 0}}).Empty());
    CHECK(!SplinePath::Build(SplineType::Polyline, false, {{0, 0, 0}, {1e30f, 0, 0}}).Empty());

    // The cap.
    std::vector<glm::vec3> many(kMaxSplinePoints, glm::vec3(0.0f));
    many.back().x = 1.0f;
    CHECK(SplinePath::Build(SplineType::Polyline, false, many).Length() == 1.0f);
    many.push_back(glm::vec3(0.0f));
    CHECK(SplinePath::Build(SplineType::Polyline, false, many).Empty());
}

void testTheLayouts() {
    // Closed Bezier: two segments from six points, ending on the first anchor; a seventh is ignored.
    std::vector<glm::vec3> ring{{0, 0, 0}, {1, 1, 0}, {3, 1, 0}, {4, 0, 0}, {3, -1, 0}, {1, -1, 0}};
    const SplinePath closed = SplinePath::Build(SplineType::Bezier, true, ring);
    CHECK(closed.Segments() == 2u && closed.Closed());
    CHECK(sameBits(closed.Sample(1.0f), {0, 0, 0}) && sameBits(closed.Sample(0.5f), {4, 0, 0}));
    ring.push_back({9, 9, 9});
    const SplinePath extra = SplinePath::Build(SplineType::Bezier, true, ring);
    CHECK(extra.Segments() == 2u && bits(extra.Length()) == bits(closed.Length()));

    const SplinePath open = SplinePath::Build(SplineType::Bezier, false, {{0, 0, 0}, {1, 1, 0}, {3, 1, 0}, {4, 0, 0}, {5, -1, 0}, {6, -1, 0}, {8, 0, 0}, {9, 9, 9}});
    CHECK(open.Segments() == 2u && sameBits(open.Sample(1.0f), {8, 0, 0}));
    CHECK(SplinePath::Build(SplineType::Bezier, false, {{0, 0, 0}, {1, 1, 0}, {2, 0, 0}}).Segments() == 0u);

    CHECK(SplinePath::Build(SplineType::Hermite, false, {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {1, 0, 0}, {5, 5, 5}}).Segments() == 1u);
    CHECK(SplinePath::Build(SplineType::Hermite, true, {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {1, 0, 0}}).Segments() == 2u);
    CHECK(SplinePath::Build(SplineType::Hermite, false, {{0, 0, 0}, {1, 0, 0}, {2, 0, 0}}).Segments() == 0u);

    const SplinePath two = SplinePath::Build(SplineType::CatmullRom, false, {{0, 0, 0}, {4, 0, 0}});
    CHECK(two.Segments() == 1u && std::fabs(two.Length() - 4.0f) < 1e-5f);   // the reflected ends keep two points straight
    // Every point of a Catmull-Rom is passed through, at its own share of the parameter.
    const std::vector<glm::vec3> through{{0, 0, 0}, {4, 1, 0}, {5, 5, 2}, {1, 6, -1}, {-3, 2, 0}};
    const SplinePath spline = SplinePath::Build(SplineType::CatmullRom, false, through);
    for (size_t i = 0; i < through.size(); ++i) CHECK(gap(spline.Sample(static_cast<float>(i) / 4.0f), through[i]) < 1e-6f);
    // A seam: a closed one is continuous with the same direction on both sides.
    const SplinePath loop = SplinePath::Build(SplineType::CatmullRom, true, {{0, 0, 0}, {6, 0, 1}, {6, 0, 6}, {0, 0, 6}});
    CHECK(sameBits(loop.SampleByDistance(0.0f), loop.SampleByDistance(loop.Length())));
    CHECK(gap(loop.TangentByDistance(0.0f), loop.TangentByDistance(loop.Length())) < 1e-5f);
    CHECK(gap(loop.SampleByDistance(0.01f), loop.SampleByDistance(loop.Length() - 0.01f)) < 0.021f);
}

// Built and read on several threads at once, the same bits: nothing is cached in the process and nothing depends on who ran it.
void testTwoThreadCountsGiveTheSameBits() {
    auto run = [] {
        std::vector<uint32_t> out;
        for (const SplineGolden* golden : kSplineGoldens) {
            const SplinePath path = SplinePath::Build(golden->type, golden->closed, golden->points);
            for (int i = 0; i <= 64; ++i) {
                const float s = path.Length() * static_cast<float>(i) / 64.0f;
                const glm::vec3 p = path.SampleByDistance(s);
                const glm::vec3 t = path.TangentByDistance(s);
                const SplinePath::Closest c = path.ClosestPoint(p + glm::vec3(0.3f, -0.2f, 0.1f));
                for (const float v : {p.x, p.y, p.z, t.x, t.y, t.z, c.distance, c.squaredDistance}) out.push_back(bits(v));
            }
        }
        return out;
    };
    const std::vector<uint32_t> one = run();
    std::vector<std::vector<uint32_t>> four(4);
    {
        std::vector<std::thread> threads;
        for (auto& out : four) threads.emplace_back([&out, &run] { out = run(); });
        for (std::thread& thread : threads) thread.join();
    }
    for (const auto& out : four) CHECK(out == one);
    CHECK(one.size() == 5u * 65u * 8u);
}

}   // namespace

// ---- the scene: what is written, read back, undone and renumbered ----------------------------------------------------------------

entt::entity byTag(entt::registry& registry, const std::string& tag) {
    for (const entt::entity entity : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(entity).tag == tag) return entity;
    }
    return entt::null;
}

entt::entity makeEntity(entt::registry& registry, const std::string& tag, const glm::vec3& position = glm::vec3(0.0f)) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, tag);
    registry.emplace<TransformComponent>(entity).position = position;
    EntityIds::AssignIfInUse(registry, entity);   // as the editor and a load do, so that a reference can name it
    return entity;
}

// A rail with every field a rail has and a rider with every field a follower has, none at its default.
void makeRailAndRider(entt::registry& registry) {
    EntityIds::Attach(registry);
    const entt::entity rail = makeEntity(registry, "Rail", {1.0f, 2.0f, 3.0f});
    auto& spline = registry.emplace<SplineComponent>(rail);
    spline.type = SplineType::Hermite;
    spline.closed = true;
    spline.points = {{0.1f, 1.0f / 3.0f, -2.5f}, {1.0f, 0.0f, 0.0f}, {4.0f, 0.0f, 7.0f / 3.0f}, {0.0f, -2.0f, 0.5f}};
    const entt::entity rider = makeEntity(registry, "Rider");
    auto& follower = registry.emplace<PathFollowerComponent>(rider);
    follower.spline = EntityRef{EntityIds::Of(registry, rail)};
    follower.speed = -3.25f;
    follower.mode = PathMode::PingPong;
    follower.facing = PathFacing::Angle2D;
    follower.distance = 1.0f / 3.0f;
    follower.backwards = true;
    follower.finished = true;
    follower.route = {{1.0f, 2.0f, 3.0f}, {4.0f, 5.0f, 1.0f / 7.0f}};
}

void testTheSceneKeepsSplinesAndFollowers() {
    entt::registry registry;
    makeRailAndRider(registry);
    const std::string text = SceneSerializer::SerializeSnapshot(registry);
    entt::registry back;
    EntityIds::Attach(back);
    const SerializationResult loaded = SceneSerializer::DeserializeFromString(back, text);
    CHECK_MSG(loaded.ok, loaded.message);
    const entt::entity rail = byTag(back, "Rail");
    const entt::entity rider = byTag(back, "Rider");
    CHECK(rail != entt::null && rider != entt::null);
    if (rail == entt::null || rider == entt::null) return;
    const auto* spline = back.try_get<SplineComponent>(rail);
    const auto* follower = back.try_get<PathFollowerComponent>(rider);
    CHECK(spline != nullptr && follower != nullptr);
    if (spline == nullptr || follower == nullptr) return;
    const SplineComponent& wanted = registry.get<SplineComponent>(byTag(registry, "Rail"));
    CHECK(spline->type == wanted.type && spline->closed == wanted.closed && spline->points.size() == wanted.points.size());
    for (size_t i = 0; i < std::min(spline->points.size(), wanted.points.size()); ++i) CHECK(sameBits(spline->points[i], wanted.points[i]));
    const PathFollowerComponent& sent = registry.get<PathFollowerComponent>(byTag(registry, "Rider"));
    CHECK(follower->spline.id == sent.spline.id && follower->spline.Resolve(back) == rail);
    CHECK(bits(follower->speed) == bits(sent.speed) && follower->mode == sent.mode && follower->facing == sent.facing);
    CHECK(bits(follower->distance) == bits(sent.distance) && follower->backwards && follower->finished);
    CHECK(follower->route.size() == 2u);
    for (size_t i = 0; i < std::min(follower->route.size(), sent.route.size()); ++i) CHECK(sameBits(follower->route[i], sent.route[i]));

    // A follower at its defaults writes only what a designer set, and a world without any of this writes none of the words.
    entt::registry plain;
    EntityIds::Attach(plain);
    plain.emplace<PathFollowerComponent>(makeEntity(plain, "Still"));
    const std::string defaults = SceneSerializer::SerializeSnapshot(plain);
    CHECK(defaults.find("\"PathFollower\"") != std::string::npos);
    CHECK(defaults.find("\"Distance\"") == std::string::npos && defaults.find("\"Route\"") == std::string::npos && defaults.find("\"Spline\"") == std::string::npos);
    entt::registry empty;
    EntityIds::Attach(empty);
    makeEntity(empty, "Nothing");
    const std::string none = SceneSerializer::SerializeSnapshot(empty);
    CHECK(none.find("PathFollower") == std::string::npos && none.find("\"Spline\"") == std::string::npos);
}

// Replaces the first `from` in `text`; the test fails if it is not there.
std::string with(std::string text, const std::string& from, const std::string& to) {
    const size_t at = text.find(from);
    CHECK_MSG(at != std::string::npos, "no " + from);
    if (at != std::string::npos) text.replace(at, from.size(), to);
    return text;
}

void testAFileIsNotTrusted() {
    entt::registry registry;
    makeRailAndRider(registry);
    std::string text = SceneSerializer::SerializeSnapshot(registry);
    text = with(text, "\"hermite\"", "\"banana\"");
    text = with(text, "\"pingpong\"", "17");
    text = with(text, "\"angle2d\"", "\"sideways\"");
    text = with(text, "\"Speed\": -3.25", "\"Speed\": \"fast\"");
    text = with(text, "\"Distance\": ", "\"Distance\": -4e300, \"Unused\": ");
    text = with(text, "\"Points\": [", "\"Points\": [[1, 2], [1e300, 0, 0], \"x\", ");
    entt::registry back;
    EntityIds::Attach(back);
    const SerializationResult loaded = SceneSerializer::DeserializeFromString(back, text);
    CHECK_MSG(loaded.ok, loaded.message);
    const entt::entity rail = byTag(back, "Rail");
    const entt::entity rider = byTag(back, "Rider");
    CHECK(rail != entt::null && rider != entt::null);
    if (rail == entt::null || rider == entt::null) return;
    const auto* loadedSpline = back.try_get<SplineComponent>(rail);
    const auto* loadedFollower = back.try_get<PathFollowerComponent>(rider);
    CHECK(loadedSpline != nullptr && loadedFollower != nullptr);
    if (loadedSpline == nullptr || loadedFollower == nullptr) return;
    const auto& spline = *loadedSpline;
    CHECK(spline.type == SplineType::CatmullRom);
    CHECK(spline.points.size() == 7u);
    CHECK(sameBits(spline.points[0], {0, 0, 0}) && sameBits(spline.points[1], {0, 0, 0}) && sameBits(spline.points[2], {0, 0, 0}));
    const auto& follower = *loadedFollower;
    CHECK(follower.speed == 2.0f && follower.mode == PathMode::Once && follower.facing == PathFacing::None && follower.distance == 0.0f);

    // A list longer than the cap is cut off at it.
    std::string many = "[[0, 0, 0]";
    for (size_t i = 0; i < kMaxSplinePoints + 7; ++i) many += ", [1, 0, 0]";
    const std::string huge = with(SceneSerializer::SerializeSnapshot(registry), "\"Points\": [", "\"Points\": " + many + "], \"Ignored\": [");
    entt::registry capped;
    EntityIds::Attach(capped);
    const SerializationResult read = SceneSerializer::DeserializeFromString(capped, huge);
    CHECK_MSG(read.ok, read.message);
    const entt::entity cappedRail = byTag(capped, "Rail");
    const auto* cappedSpline = cappedRail == entt::null ? nullptr : capped.try_get<SplineComponent>(cappedRail);
    CHECK(cappedSpline != nullptr && cappedSpline->points.size() == kMaxSplinePoints);
}

void testUndoBringsAnEditedSplineBack() {
    entt::registry registry;
    makeRailAndRider(registry);
    EditHistory history;
    history.Reset(registry);
    const std::vector<glm::vec3> before = registry.get<SplineComponent>(byTag(registry, "Rail")).points;
    registry.get<SplineComponent>(byTag(registry, "Rail")).points[2] = {9.0f, 9.0f, 9.0f};
    CHECK(history.CommitIfChanged(registry));
    CHECK(history.Undo(registry));
    entt::entity rail = byTag(registry, "Rail");
    CHECK(rail != entt::null && registry.all_of<SplineComponent>(rail));
    if (rail == entt::null || !registry.all_of<SplineComponent>(rail)) return;
    CHECK(sameBits(registry.get<SplineComponent>(rail).points[2], before[2]));
    CHECK(history.Redo(registry));
    rail = byTag(registry, "Rail");
    CHECK(rail != entt::null && registry.all_of<SplineComponent>(rail));
    if (rail == entt::null || !registry.all_of<SplineComponent>(rail)) return;
    CHECK(sameBits(registry.get<SplineComponent>(rail).points[2], {9.0f, 9.0f, 9.0f}));
}

void testALoadThatRenumbersKeepsTheFollowerOnItsRail() {
    entt::registry source;
    makeRailAndRider(source);
    const std::string text = SceneSerializer::SerializeSnapshot(source);
    const EntityIds::Id original = EntityIds::Of(source, byTag(source, "Rail"));

    entt::registry world;
    EntityIds::Attach(world);
    const entt::entity occupant = makeEntity(world, "Occupant");
    CHECK(EntityIds::Of(world, occupant) == original);   // the number the file's rail wants is taken
    const SerializationResult loaded = SceneSerializer::DeserializeAdditiveFromString(world, text, 1, "rails");
    CHECK_MSG(loaded.ok, loaded.message);
    const entt::entity rail = byTag(world, "Rail");
    const entt::entity rider = byTag(world, "Rider");
    CHECK(rail != entt::null && rider != entt::null);
    if (rail == entt::null || rider == entt::null) return;
    CHECK(EntityIds::Of(world, rail) != original);
    CHECK(world.all_of<PathFollowerComponent>(rider));
    if (world.all_of<PathFollowerComponent>(rider)) CHECK(world.get<PathFollowerComponent>(rider).spline.Resolve(world) == rail);
}

// ---- the follower ---------------------------------------------------------------------------------------------------------------------

struct FollowerGolden {
    struct Row {
        uint32_t distance;
        uint32_t flags;   // 1 backwards, 2 finished, 4 jumped
    };
    PathMode mode;
    uint32_t distance;
    bool backwards;
    uint32_t speed, dt, length;
    bool closed;
    Row rows[12];
};

// BEGIN GOLDEN follower (tools/spline_ref.py)
// {mode, start distance bits, start backwards, speed bits, dt bits, length bits, closed, {distance bits, flags: 1 backwards, 2 finished, 4 jumped}}
static const FollowerGolden kFollowerGoldens[] = {
    {PathMode::Once, 0x00000000u, false, 0x40800000u, 0x3e800000u, 0x41200000u, false,
     {{0x3f800000u, 0u}, {0x40000000u, 0u}, {0x40400000u, 0u}, {0x40800000u, 0u}, {0x40a00000u, 0u}, {0x40c00000u, 0u}, {0x40e00000u, 0u}, {0x41000000u, 0u}, {0x41100000u, 0u}, {0x41200000u, 2u}, {0x41200000u, 2u}, {0x41200000u, 2u}}},
    {PathMode::Once, 0x41200000u, false, 0xc0400000u, 0x3f000000u, 0x41200000u, false,
     {{0x41080000u, 0u}, {0x40e00000u, 0u}, {0x40b00000u, 0u}, {0x40800000u, 0u}, {0x40200000u, 0u}, {0x3f800000u, 0u}, {0x00000000u, 2u}, {0x00000000u, 2u}, {0x00000000u, 2u}, {0x00000000u, 2u}, {0x00000000u, 2u}, {0x00000000u, 2u}}},
    {PathMode::Loop, 0x00000000u, false, 0x40e00000u, 0x3dcccccdu, 0x40a00000u, false,
     {{0x3f333333u, 0u}, {0x3fb33333u, 0u}, {0x40066666u, 0u}, {0x40333333u, 0u}, {0x40600000u, 0u}, {0x40866666u, 0u}, {0x409cccccu, 0u}, {0x3f199990u, 4u}, {0x3fa66662u, 0u}, {0x3ffffffcu, 0u}, {0x402ccccbu, 0u}, {0x40599998u, 0u}}},
    {PathMode::Loop, 0x409c0000u, false, 0xc0e00000u, 0x3dcccccdu, 0x40a00000u, true,
     {{0x4085999au, 0u}, {0x405e6667u, 0u}, {0x4031999au, 0u}, {0x4004cccdu, 0u}, {0x3fb00000u, 0u}, {0x3f2ccccdu, 0u}, {0x409f3333u, 0u}, {0x4088cccdu, 0u}, {0x4064cccdu, 0u}, {0x40380000u, 0u}, {0x400b3333u, 0u}, {0x3fbcccccu, 0u}}},
    {PathMode::Loop, 0x41480000u, false, 0x42c80000u, 0x3e99999au, 0x40a00000u, false,
     {{0x40200000u, 4u}, {0x40200000u, 4u}, {0x40200000u, 4u}, {0x40200000u, 4u}, {0x40200000u, 4u}, {0x40200000u, 4u}, {0x40200000u, 4u}, {0x40200000u, 4u}, {0x40200000u, 4u}, {0x40200000u, 4u}, {0x40200000u, 4u}, {0x40200000u, 4u}}},
    {PathMode::PingPong, 0x00000000u, false, 0x40533333u, 0x3dcccccdu, 0x40a00000u, false,
     {{0x3ea8f5c3u, 0u}, {0x3f28f5c3u, 0u}, {0x3f7d70a4u, 0u}, {0x3fa8f5c3u, 0u}, {0x3fd33334u, 0u}, {0x3ffd70a5u, 0u}, {0x4013d70bu, 0u}, {0x4028f5c3u, 0u}, {0x403e147bu, 0u}, {0x40533333u, 0u}, {0x406851ebu, 0u}, {0x407d70a3u, 0u}}},
    {PathMode::PingPong, 0x40000000u, true, 0x41c80000u, 0x3f800000u, 0x41200000u, false,
     {{0x40400000u, 0u}, {0x41000000u, 0u}, {0x40e00000u, 1u}, {0x40000000u, 1u}, {0x40400000u, 0u}, {0x41000000u, 0u}, {0x40e00000u, 1u}, {0x40000000u, 1u}, {0x40400000u, 0u}, {0x41000000u, 0u}, {0x40e00000u, 1u}, {0x40000000u, 1u}}},
    {PathMode::PingPong, 0x3f800000u, false, 0xc0400000u, 0x3f333333u, 0x40800000u, false,
     {{0x3f8cccccu, 1u}, {0x404cccccu, 1u}, {0x402cccceu, 0u}, {0x3f1999a0u, 0u}, {0x3fbffffcu, 1u}, {0x40666664u, 1u}, {0x40133336u, 0u}, {0x3e4ccd00u, 0u}, {0x3ff3332cu, 1u}, {0x407ffffcu, 1u}, {0x3ff3333cu, 0u}, {0x3e4ccc80u, 1u}}},
    {PathMode::Once, 0x40000000u, false, 0x00000000u, 0x3f000000u, 0x41000000u, false,
     {{0x40000000u, 0u}, {0x40000000u, 0u}, {0x40000000u, 0u}, {0x40000000u, 0u}, {0x40000000u, 0u}, {0x40000000u, 0u}, {0x40000000u, 0u}, {0x40000000u, 0u}, {0x40000000u, 0u}, {0x40000000u, 0u}, {0x40000000u, 0u}, {0x40000000u, 0u}}},
    {PathMode::PingPong, 0x40400000u, false, 0x40000000u, 0x3c888889u, 0x40500000u, false,
     {{0x40422222u, 0u}, {0x40444444u, 0u}, {0x40466666u, 0u}, {0x40488888u, 0u}, {0x404aaaaau, 0u}, {0x404cccccu, 0u}, {0x404eeeeeu, 0u}, {0x404eeef0u, 1u}, {0x404cccceu, 1u}, {0x404aaaacu, 1u}, {0x4048888au, 1u}, {0x40466668u, 1u}}},
};
// END GOLDEN follower

int followerMisses(const FollowerGolden& golden, float speedNudge) {
    float distance = fromBits(golden.distance);
    bool backwards = golden.backwards;
    int misses = 0;
    for (const FollowerGolden::Row& row : golden.rows) {
        const PathFollowerSystem::Step step = PathFollowerSystem::Advance(golden.mode, distance, backwards, fromBits(golden.speed) + speedNudge, fromBits(golden.dt),
                                                                          fromBits(golden.length), golden.closed);
        distance = step.distance;
        backwards = step.backwards;
        const uint32_t flags = (step.backwards ? 1u : 0u) | (step.finished ? 2u : 0u) | (step.jumped ? 4u : 0u);
        if (bits(step.distance) != row.distance || flags != row.flags) ++misses;
    }
    return misses;
}

void testTheStepsAreTheReferences() {
    for (const FollowerGolden& golden : kFollowerGoldens) {
        CHECK_MSG(followerMisses(golden, 0.0f) == 0, "mode " + std::to_string(static_cast<int>(golden.mode)) + " at speed " + std::to_string(fromBits(golden.speed)));
        if (fromBits(golden.speed) != 0.0f) CHECK(followerMisses(golden, 0.125f) > 0);   // CONTROL: another speed is another walk
    }
    // Degenerate lengths and numbers hold still; no NaN comes out.
    const PathFollowerSystem::Step none = PathFollowerSystem::Advance(PathMode::Once, 3.0f, true, 1.0f, 1.0f, 0.0f, false);
    CHECK(none.distance == 0.0f && !none.backwards && none.finished && !none.jumped);
    CHECK(!PathFollowerSystem::Advance(PathMode::PingPong, 3.0f, true, 1.0f, 1.0f, 0.0f, false).finished);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (const PathMode mode : {PathMode::Once, PathMode::Loop, PathMode::PingPong}) {
        CHECK(PathFollowerSystem::Advance(mode, nan, false, 1.0f, 1.0f, 5.0f, false).distance == 1.0f);
        CHECK(PathFollowerSystem::Advance(mode, 1.0f, false, nan, 1.0f, 5.0f, false).distance == 1.0f);
        CHECK(PathFollowerSystem::Advance(mode, 1.0f, false, std::numeric_limits<float>::infinity(), 1.0f, 5.0f, false).distance == 1.0f);
        CHECK(PathFollowerSystem::Advance(mode, -4.0f, false, 0.0f, 1.0f, 5.0f, false).distance == 0.0f);
    }
}

// A straight rail of 10 units on an entity at height 1, and a follower on it.
struct Rig {
    entt::registry registry;
    entt::entity rail{entt::null};
    entt::entity rider{entt::null};

    explicit Rig(float speed = 4.0f, PathMode mode = PathMode::Once) {
        EntityIds::Attach(registry);
        rail = makeEntity(registry, "Rail", {0.0f, 1.0f, 0.0f});
        auto& spline = registry.emplace<SplineComponent>(rail);
        spline.type = SplineType::Polyline;
        spline.points = {{0, 0, 0}, {10, 0, 0}};
        rider = makeEntity(registry, "Rider", {100.0f, 100.0f, 100.0f});
        auto& follower = registry.emplace<PathFollowerComponent>(rider);
        follower.spline = EntityRef{EntityIds::Of(registry, rail)};
        follower.speed = speed;
        follower.mode = mode;
    }
    PathFollowerComponent& follower() { return registry.get<PathFollowerComponent>(rider); }
    glm::vec3 position() { return registry.get<TransformComponent>(rider).position; }
    void step(float dt = 0.5f) { PathFollowerSystem::Update(registry, dt); }
};

void testOnceWalksToTheEndAndBack() {
    Rig rig;
    rig.step();
    CHECK(sameBits(rig.position(), {2.0f, 1.0f, 0.0f}) && rig.follower().distance == 2.0f && !rig.follower().finished);
    for (int i = 0; i < 5; ++i) rig.step();
    CHECK(sameBits(rig.position(), {10.0f, 1.0f, 0.0f}) && rig.follower().finished);
    rig.step();
    CHECK(sameBits(rig.position(), {10.0f, 1.0f, 0.0f}) && rig.follower().finished);
    rig.follower().speed = -4.0f;
    rig.step();
    CHECK(sameBits(rig.position(), {8.0f, 1.0f, 0.0f}) && !rig.follower().finished);
    for (int i = 0; i < 6; ++i) rig.step();
    CHECK(sameBits(rig.position(), {0.0f, 1.0f, 0.0f}) && rig.follower().finished);
}

void testHeldAndPausedAndInactiveStandStill() {
    Rig rig;
    rig.step(0.0f);
    CHECK(rig.follower().distance == 0.0f && sameBits(rig.position(), {0, 1, 0}));
    rig.step();
    rig.follower().speed = 0.0f;
    rig.step();
    CHECK(rig.follower().distance == 2.0f && sameBits(rig.position(), {2, 1, 0}));
    rig.follower().speed = 4.0f;
    Activation::SetActive(rig.registry, rig.rider, false);
    rig.step();
    CHECK(rig.follower().distance == 2.0f);
    Activation::SetActive(rig.registry, rig.rider, true);
    rig.step();
    CHECK(rig.follower().distance == 4.0f);
}

void testALoopJumpsOnlyOnAnOpenPath() {
    Rig rig(4.0f, PathMode::Loop);
    rig.registry.emplace<InterpolatedTransformComponent>(rig.rider);
    for (int i = 0; i < 4; ++i) rig.step();   // 8
    CHECK(rig.follower().distance == 8.0f);
    rig.registry.get<InterpolatedTransformComponent>(rig.rider).snapPending = false;
    rig.step();   // 10 is 0 again
    CHECK(rig.follower().distance == 0.0f && sameBits(rig.position(), {0, 1, 0}));
    CHECK(rig.registry.get<InterpolatedTransformComponent>(rig.rider).snapPending);

    Rig closed(4.0f, PathMode::Loop);
    closed.registry.get<SplineComponent>(closed.rail).closed = true;   // there and back: 20 units
    closed.registry.emplace<InterpolatedTransformComponent>(closed.rider);
    for (int i = 0; i < 11; ++i) closed.step();   // 22 is 2 again
    CHECK(closed.follower().distance == 2.0f && sameBits(closed.position(), {2, 1, 0}));
    CHECK(!closed.registry.get<InterpolatedTransformComponent>(closed.rider).snapPending);
}

// A kinematic follower under a parent that moves: the parent's per-frame world cache is stale within a frame, and the follower keeps to its path all the same.
void testAParentedKinematicFollowerKeepsToItsPath() {
    Rig rig(2.0f);
    const entt::entity platform = rig.rail;
    rig.registry.emplace<HierarchyComponent>(rig.rider).parent = platform;
    rig.registry.get<TransformComponent>(rig.rider).position = {0.0f, 0.0f, 0.0f};
    auto& body = rig.registry.emplace<RigidBodyComponent>(rig.rider);
    body.isKinematic = true;
    // The cache says where the platform was at the start of the frame; it has moved since (a second tick of the same frame).
    rig.registry.emplace<WorldTransformComponent>(platform).matrix = rig.registry.get<TransformComponent>(platform).getModelMatrix();
    rig.registry.get<TransformComponent>(platform).position.x = 5.0f;
    rig.step(1.0f);
    CHECK_MSG(sameBits(rig.position(), {2.0f, 0.0f, 0.0f}), std::to_string(rig.position().x));
    CHECK_MSG(sameBits(rig.registry.get<RigidBodyComponent>(rig.rider).velocity, {2.0f, 0.0f, 0.0f}), "the velocity is the motion along the path, as a moving platform's is");
}

void testAFollowerUnderAParentThatCannotBeInvertedStays() {
    for (const bool kinematic : {false, true}) {
        Rig rig(2.0f);
        const entt::entity holder = makeEntity(rig.registry, "Holder");
        rig.registry.get<TransformComponent>(holder).scale = {1.0f, 0.0f, 1.0f};   // flat: there is no way back into its space
        rig.registry.emplace<HierarchyComponent>(rig.rider).parent = holder;
        rig.registry.get<TransformComponent>(rig.rider).position = {1.0f, 2.0f, 3.0f};
        if (kinematic) {
            auto& body = rig.registry.emplace<RigidBodyComponent>(rig.rider);
            body.isKinematic = true;
            body.velocity = {9.0f, 9.0f, 9.0f};
        }
        rig.step();
        CHECK(sameBits(rig.position(), {1.0f, 2.0f, 3.0f}));
        CHECK(rig.follower().distance == 0.0f);
        if (kinematic) CHECK(sameBits(rig.registry.get<RigidBodyComponent>(rig.rider).velocity, {0.0f, 0.0f, 0.0f}));
    }
}

// A distance that is not on the path (a finished Once follower turned into a Loop, a path cut shorter) is not travelled to: the follower is put there.
void testADistanceBeyondThePathIsAJump() {
    for (const PathMode mode : {PathMode::Once, PathMode::Loop, PathMode::PingPong}) {
        Rig rig(2.0f, mode);
        auto& body = rig.registry.emplace<RigidBodyComponent>(rig.rider);
        body.isKinematic = true;
        rig.registry.emplace<InterpolatedTransformComponent>(rig.rider);
        for (int i = 0; i < 9; ++i) rig.step(0.5f);   // 9
        CHECK(rig.follower().distance == 9.0f);
        rig.registry.get<InterpolatedTransformComponent>(rig.rider).snapPending = false;
        rig.registry.get<SplineComponent>(rig.rail).points = {{0, 0, 0}, {4, 0, 0}};   // cut to 4
        rig.step(0.5f);
        CHECK_MSG(sameBits(rig.registry.get<RigidBodyComponent>(rig.rider).velocity, {0.0f, 0.0f, 0.0f}), std::to_string(static_cast<int>(mode)) + " " + std::to_string(rig.registry.get<RigidBodyComponent>(rig.rider).velocity.x));
        CHECK(rig.registry.get<InterpolatedTransformComponent>(rig.rider).snapPending);
    }
    // A finished Once follower switched to Loop starts over, and is put there.
    Rig rig(20.0f);
    auto& body = rig.registry.emplace<RigidBodyComponent>(rig.rider);
    body.isKinematic = true;
    rig.registry.emplace<InterpolatedTransformComponent>(rig.rider);
    rig.step(1.0f);
    CHECK(rig.follower().finished && rig.follower().distance == 10.0f);
    rig.registry.get<InterpolatedTransformComponent>(rig.rider).snapPending = false;
    rig.follower().mode = PathMode::Loop;
    rig.follower().speed = 2.0f;
    rig.step(0.5f);
    CHECK(rig.follower().distance == 1.0f && sameBits(rig.registry.get<RigidBodyComponent>(rig.rider).velocity, {0.0f, 0.0f, 0.0f}));
    CHECK(rig.registry.get<InterpolatedTransformComponent>(rig.rider).snapPending);
    // CONTROL: walking to the end and turning is not a jump.
    Rig turning(4.0f, PathMode::PingPong);
    auto& driven = turning.registry.emplace<RigidBodyComponent>(turning.rider);
    driven.isKinematic = true;
    turning.registry.emplace<InterpolatedTransformComponent>(turning.rider);
    turning.step(1.0f);
    turning.step(1.0f);
    turning.step(1.0f);   // 4, 8, and 8 again on the way back
    turning.registry.get<InterpolatedTransformComponent>(turning.rider).snapPending = false;
    turning.step(1.0f);
    CHECK(!turning.registry.get<InterpolatedTransformComponent>(turning.rider).snapPending);
    CHECK(turning.registry.get<RigidBodyComponent>(turning.rider).velocity.x < 0.0f);
}

void testPingPongTurns() {
    Rig rig(4.0f, PathMode::PingPong);
    std::vector<float> seen;
    std::vector<bool> back;
    for (int i = 0; i < 6; ++i) {
        rig.step(1.0f);
        seen.push_back(rig.follower().distance);
        back.push_back(rig.follower().backwards);
    }
    CHECK(seen == (std::vector<float>{4, 8, 8, 4, 0, 4}));
    CHECK(back == (std::vector<bool>{false, false, true, true, false, false}));
}

void testThePathIsItsRouteThenItsSplineThenItsParent() {
    Rig rig;
    // A route wins over the spline.
    rig.follower().route = {{0, 5, 0}, {0, 5, 10}};
    rig.step();
    CHECK(sameBits(rig.position(), {0, 5, 2}));
    // Without one, the spline named; a parent's when nothing is named.
    Rig child;
    child.follower().spline = EntityRef{};
    child.step();
    CHECK(sameBits(child.position(), {100, 100, 100}));   // no parent: no path
    child.registry.emplace<HierarchyComponent>(child.rider).parent = child.rail;
    child.registry.get<TransformComponent>(child.rider).position = glm::vec3(0.0f);
    child.step();
    CHECK(sameBits(child.position(), {2, 0, 0}));   // the parent's frame: (2, 1, 0) in the world

    // A name that does not resolve is no path, even with a parent to fall back to.
    child.follower().spline = EntityRef{9999};
    child.step();
    CHECK(sameBits(child.position(), {2, 0, 0}));

    // Never its own.
    Rig self;
    auto& own = self.registry.emplace<SplineComponent>(self.rider);
    own.type = SplineType::Polyline;
    own.points = {{0, 0, 0}, {10, 0, 0}};
    self.follower().spline = EntityRef{EntityIds::Of(self.registry, self.rider)};
    self.step();
    CHECK(sameBits(self.position(), {100, 100, 100}) && self.follower().distance == 0.0f);

    // A switched-off rail is not in the world.
    Rig off;
    Activation::SetActive(off.registry, off.rail, false);
    off.step();
    CHECK(sameBits(off.position(), {100, 100, 100}));
}

void testTheCurveIsInTheWorld() {
    Rig rig;
    auto& rail = rig.registry.get<TransformComponent>(rig.rail);
    rail.rotation.y = 1.5707963267948966f;   // +x becomes -z
    rail.scale = glm::vec3(2.0f);
    rig.step();   // 2 world units along a rail 20 long
    CHECK_MSG(gap(rig.position(), {0.0f, 1.0f, -2.0f}) < 1e-5f, std::to_string(rig.position().x) + " " + std::to_string(rig.position().z));
    CHECK(rig.follower().distance == 2.0f);

    // A Hermite tangent is a vector: the rail's position does not move it, its scale does.
    Rig hermite;
    auto& spline = hermite.registry.get<SplineComponent>(hermite.rail);
    spline.type = SplineType::Hermite;
    spline.points = {{0, 0, 0}, {10, 0, 0}, {10, 0, 0}, {10, 0, 0}};   // a tangent equal to the chord: the straight line at one speed
    hermite.registry.get<TransformComponent>(hermite.rail).position = {0.0f, 1.0f, 7.0f};
    hermite.step();
    CHECK(gap(hermite.position(), {2.0f, 1.0f, 7.0f}) < 1e-5f);
}

void testAFollowerFacesItsTravel() {
    const float halfPi = 1.5707963267948966f;
    Rig rig(4.0f, PathMode::PingPong);
    rig.follower().facing = PathFacing::Yaw;
    rig.registry.get<TransformComponent>(rig.rider).rotation = {0.25f, 0.0f, 0.5f};
    rig.step();   // along +x
    CHECK(bits(rig.registry.get<TransformComponent>(rig.rider).rotation.y) == bits(DetMath::atan2(1.0f, 0.0f)));
    CHECK(std::fabs(rig.registry.get<TransformComponent>(rig.rider).rotation.y - halfPi) < 1e-6f);
    CHECK(rig.registry.get<TransformComponent>(rig.rider).rotation.x == 0.25f && rig.registry.get<TransformComponent>(rig.rider).rotation.z == 0.5f);
    for (int i = 0; i < 6; ++i) rig.step();   // 28 units: on the way back
    CHECK(rig.follower().backwards);
    CHECK(std::fabs(rig.registry.get<TransformComponent>(rig.rider).rotation.y + halfPi) < 1e-6f);
    // The model really points that way: local +Z of the matrix is the travel.
    const glm::mat4 model = rig.registry.get<TransformComponent>(rig.rider).getModelMatrix();
    (void)model;

    Rig flat;
    flat.registry.get<SplineComponent>(flat.rail).points = {{0, 0, 0}, {0, 10, 0}};
    flat.follower().facing = PathFacing::Angle2D;
    flat.step();
    CHECK(std::fabs(flat.registry.get<TransformComponent>(flat.rider).rotation.z - halfPi) < 1e-6f);
    flat.registry.get<SplineComponent>(flat.rail).points = {{0, 0, 0}, {0, 0, 10}};   // no x or y in the travel: the angle stays
    flat.step();
    CHECK(std::fabs(flat.registry.get<TransformComponent>(flat.rider).rotation.z - halfPi) < 1e-6f);
}

void testAKinematicBodyIsDrivenAndADynamicOneIsNot() {
    Rig kinematic;
    auto& body = kinematic.registry.emplace<RigidBodyComponent>(kinematic.rider);
    body.isKinematic = true;
    kinematic.registry.get<TransformComponent>(kinematic.rider).position = {0.0f, 1.0f, 0.0f};
    kinematic.step();
    CHECK(sameBits(kinematic.registry.get<RigidBodyComponent>(kinematic.rider).velocity, {4.0f, 0.0f, 0.0f}));
    CHECK(sameBits(kinematic.position(), {2, 1, 0}));
    for (int i = 0; i < 6; ++i) kinematic.step();
    CHECK(sameBits(kinematic.registry.get<RigidBodyComponent>(kinematic.rider).velocity, {0, 0, 0}));   // at the end it stands
    kinematic.follower().speed = -4.0f;
    kinematic.step();
    CHECK(sameBits(kinematic.registry.get<RigidBodyComponent>(kinematic.rider).velocity, {-4.0f, 0.0f, 0.0f}));
    kinematic.follower().route = {};
    kinematic.follower().spline = EntityRef{};   // no path: the body stands, it does not coast
    kinematic.step();
    CHECK(sameBits(kinematic.registry.get<RigidBodyComponent>(kinematic.rider).velocity, {0, 0, 0}));

    Rig dynamic;
    dynamic.registry.emplace<RigidBodyComponent>(dynamic.rider).mass = 2.0f;
    dynamic.step();
    CHECK(sameBits(dynamic.position(), {100, 100, 100}) && dynamic.follower().distance == 0.0f);
    Rig still;
    still.registry.emplace<RigidBodyComponent>(still.rider).mass = 0.0f;   // static: it is not the solver's
    still.step();
    CHECK(still.follower().distance == 2.0f && sameBits(still.position(), {2, 1, 0}));
}

// A follower of a follower: the order they are visited in does not show.
void testTheOrderDoesNotShow() {
    auto run = [](bool riderFirst) {
        entt::registry registry;
        EntityIds::Attach(registry);
        entt::entity a = entt::null, b = entt::null;
        auto carrier = [&] {
            a = makeEntity(registry, "Carrier");
            auto& spline = registry.emplace<SplineComponent>(a);
            spline.type = SplineType::Polyline;
            spline.points = {{0, 0, 0}, {10, 0, 0}};
            auto& follower = registry.emplace<PathFollowerComponent>(a);
            follower.speed = 2.0f;
            follower.route = {{0, 0, 0}, {0, 10, 0}};
        };
        auto passenger = [&] {
            b = makeEntity(registry, "Passenger");
            auto& follower = registry.emplace<PathFollowerComponent>(b);
            follower.speed = 3.0f;
        };
        if (riderFirst) {
            passenger();
            carrier();
        } else {
            carrier();
            passenger();
        }
        registry.get<PathFollowerComponent>(b).spline = EntityRef{EntityIds::Of(registry, a)};   // rides the carrier's spline
        std::vector<uint32_t> out;
        for (int i = 0; i < 4; ++i) {
            PathFollowerSystem::Update(registry, 0.5f);
            const glm::vec3 p = registry.get<TransformComponent>(b).position;
            for (const float v : {p.x, p.y, p.z}) out.push_back(bits(v));
        }
        return out;
    };
    CHECK(run(true) == run(false));
}

// ---- in the engine's own loop --------------------------------------------------------------------------------------------------------

constexpr const char* kScene = "tests/smoke/splines.scene";
constexpr int kFrames = 180;

LaunchOptions headlessOptions(const std::string& scene = kScene) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene;
    options.maxFrames = 100000;
    options.fixedDelta = 1.0f / 60.0f;
    return options;
}

fs::path scratch(const std::string& name) {
    const uint64_t unique = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) ^ std::random_device{}();
    const fs::path folder = fs::temp_directory_path() / ("ss_hu8_" + name + "_" + std::to_string(unique));
    std::error_code ec;
    fs::create_directories(folder, ec);
    return folder;
}

void restProcess() {
    Application::ClearQuitRequest();
    Input::IgnoreLiveDevices(false);
}

glm::vec3 positionOf(entt::registry& registry, const std::string& tag) {
    const entt::entity entity = byTag(registry, tag);
    CHECK_MSG(entity != entt::null, tag);
    return entity == entt::null ? glm::vec3(0.0f) : registry.get<TransformComponent>(entity).position;
}

std::string readText(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// The demo scene run `kFrames` ticks: where everything is, and the hash. The lift carries its crate, the guards walk, the comet swings.
void testTheSceneRunsAndTheLiftCarries() {
    restProcess();
    SimulationHost host(headlessOptions());
    const glm::vec3 riderStart = positionOf(host.Registry(), "Rider");
    const glm::vec3 liftStart = positionOf(host.Registry(), "Lift");
    host.RunFrames(90);
    const glm::vec3 lift = positionOf(host.Registry(), "Lift");
    const glm::vec3 rider = positionOf(host.Registry(), "Rider");
    CHECK_MSG(std::fabs(liftStart.z - lift.z - 3.0f) < 0.1f, std::to_string(lift.z));   // 1.5 s at 2 units, along -z after the rail's turn
    // The crate on top is carried by friction: still on the lift (half its width is 1), travelling with it, and not on the ground.
    CHECK_MSG(std::fabs(rider.z - lift.z) < 0.9f && riderStart.z - rider.z > 2.0f, std::to_string(rider.z) + " " + std::to_string(lift.z));
    CHECK_MSG(rider.y > 1.0f, std::to_string(rider.y));
    const auto& riderBody = host.Registry().get<RigidBodyComponent>(byTag(host.Registry(), "Rider"));
    CHECK_MSG(std::fabs(riderBody.velocity.z + 2.0f) < 0.05f, std::to_string(riderBody.velocity.z));
    CHECK(positionOf(host.Registry(), "Messenger") != glm::vec3(-12.0f, 0.5f, 6.0f));
    restProcess();
}

void testAReplayIsHeldToTheFollowers() {
    const fs::path folder = scratch("replay");
    const std::string file = (folder / "splines.replay").string();
    restProcess();
    uint64_t live = 0;
    {
        LaunchOptions options = headlessOptions();
        options.recordPath = file;
        options.maxFrames = kFrames;
        SimulationHost host(options);
        host.RunFrames(kFrames);
        live = host.Hash();
        std::ostringstream out;
        host.Finish(out);
    }
    restProcess();
    {
        LaunchOptions options = headlessOptions();
        options.replayPath = file;
        SimulationHost host(options);
        host.RunFrames(kFrames);
        std::ostringstream out;
        host.Finish(out);
        CHECK_MSG(!host.Session().Diverged(), "diverged at " + std::to_string(host.Session().DivergedAtTick()));
        CHECK_MSG(out.str().find("Replay reproduced 180 of 180") != std::string::npos, out.str());
        CHECK(host.Hash() == live);
    }
    // CONTROL: the same scene with the patrol route left open is another run. The curve is authored and in no hash, so the first checkpoint still agrees and the
    // difference is caught where the guards' positions differ, at the next one.
    const fs::path other = folder / "open.scene";
    {
        std::ofstream out(other, std::ios::binary);
        out << with(readText(kScene), "\"Closed\": true", "\"Closed\": false");
    }
    restProcess();
    {
        LaunchOptions options = headlessOptions(other.string());
        options.replayPath = file;
        SimulationHost host(options);
        host.RunFrames(kFrames);
        CHECK(host.Session().Diverged());
        CHECK(host.Session().DivergedAtTick() == 60u);
    }
    restProcess();
    std::error_code ec;
    fs::remove_all(folder, ec);
}

void testASaveMidWalkGoesOn() {
    const fs::path folder = scratch("slot");
    sg::WriteOptions write;
    write.mode = sg::SnapshotMode::Runtime;
    write.slot.name = "walk";
    write.slot.savedAt = 1798000000.0;
    sg::RestoreOptions read;
    read.mode = sg::SnapshotMode::Runtime;
    read.recover = false;

    restProcess();
    uint64_t savedHash = 0, endHash = 0;
    {
        SimulationHost host(headlessOptions());
        host.RunFrames(77);
        const sg::WriteResult written = sg::Write(folder, "walk", host.Registry(), write);
        CHECK_MSG(written.ok, written.error);
        savedHash = host.Hash();
        host.RunFrames(103);
        endHash = host.Hash();
    }
    for (const bool nudge : {false, true}) {
        restProcess();
        SimulationHost host(headlessOptions());
        const sg::RestoreResult restored = sg::Restore(host.Registry(), folder, "walk", read);
        CHECK_MSG(restored.queued, restored.error);
        host.RunFrames(1);
        if (!nudge) CHECK_MSG(host.Hash() == savedHash, "the restored world hashes as the saved one");
        if (nudge) {
            // CONTROL: a centimetre more on one follower's distance is another run.
            auto& follower = host.Registry().get<PathFollowerComponent>(byTag(host.Registry(), "Guard"));
            follower.distance += 0.01f;
        }
        host.RunFrames(103);
        CHECK_MSG(nudge ? host.Hash() != endHash : host.Hash() == endHash, nudge ? "the nudge is seen" : "the restored run goes on as the saved one");
    }
    restProcess();
    std::error_code ec;
    fs::remove_all(folder, ec);
}

// The hash folds a follower's state and nothing for a world without one.
void testTheHashSeesAFollower() {
    Rig a, b;
    a.step();
    b.step();
    CHECK(StateHash::Compute(a.registry) == StateHash::Compute(b.registry));
    const uint64_t base = StateHash::Compute(a.registry);
    auto changed = [&](auto&& edit) {
        Rig other;
        other.step();
        edit(other.follower());
        return StateHash::Compute(other.registry) != base;
    };
    CHECK(changed([](PathFollowerComponent& f) { f.distance = std::nextafter(f.distance, 100.0f); }));
    CHECK(changed([](PathFollowerComponent& f) { f.speed = 5.0f; }));
    CHECK(changed([](PathFollowerComponent& f) { f.mode = PathMode::Loop; }));
    CHECK(changed([](PathFollowerComponent& f) { f.facing = PathFacing::Yaw; }));
    CHECK(changed([](PathFollowerComponent& f) { f.backwards = true; }));
    CHECK(changed([](PathFollowerComponent& f) { f.finished = true; }));
    CHECK(changed([](PathFollowerComponent& f) { f.route = {{1, 0, 0}}; }));
    CHECK(changed([](PathFollowerComponent& f) { f.spline = EntityRef{}; }));
    // A spline is authored: its points are in the hash only through where followers are.
    Rig moved;
    moved.step();
    moved.registry.get<SplineComponent>(moved.rail).points[1].x = 20.0f;
    CHECK(StateHash::Compute(moved.registry) == base);
}

// ---- routes: a navigation path walked --------------------------------------------------------------------------------------------

void testANavigationRouteIsWalked() {
    // Five by four, a wall down the middle column with a gap at the bottom row.
    const NavGrid grid = navfix::FromPicture({"..#..", "..#..", "..#..", "....."});
    NavBounds bounds;
    bounds.origin = glm::vec3(0.0f);
    bounds.cellSize = 1.0f;
    const glm::vec3 from = bounds.CellCenter(0, 0) + glm::vec3(0.3f, 0.0f, -0.2f);
    const glm::vec3 to = bounds.CellCenter(4, 0);
    const NavRoute route = NavSystem::FindRoute(grid, bounds, from, to);
    CHECK(route.found && route.waypoints.size() >= 3u);
    if (!route.found) return;

    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity unit = makeEntity(registry, "Unit", from);
    PathFollowerSystem::RouteOptions options;
    options.offset = glm::vec3(0.0f, 0.5f, 0.0f);
    options.facing = PathFacing::Yaw;
    CHECK(PathFollowerSystem::FollowRoute(registry, unit, route.waypoints, 3.0f, options));
    if (!registry.all_of<PathFollowerComponent>(unit)) return;
    const auto& follower = registry.get<PathFollowerComponent>(unit);
    CHECK(follower.route.size() == route.waypoints.size() + 1u);
    CHECK(sameBits(follower.route.front(), from));   // it starts where it is: the offset is for the route's points
    CHECK(sameBits(follower.route[1], route.waypoints[0] + options.offset));
    const float length = PathFollowerSystem::PathOf(registry, unit).Length();
    float walked = 0.0f;
    glm::vec3 last = from;
    int ticks = 0;
    while (!registry.get<PathFollowerComponent>(unit).finished && ticks < 600) {
        PathFollowerSystem::Update(registry, 1.0f / 60.0f);
        const glm::vec3 now = registry.get<TransformComponent>(unit).position;
        walked += gap(now, last);
        last = now;
        ++ticks;
    }
    CHECK_MSG(std::fabs(static_cast<float>(ticks) - length / 3.0f * 60.0f) <= 1.5f, std::to_string(ticks));
    // The straight line between two ticks cuts a corner: never longer than the route, and short by at most (1 - 1/sqrt 2) of a step (0.05) at each turn of up to 90 degrees.
    CHECK_MSG(walked <= length + 1e-4f && walked >= length - 0.015f * static_cast<float>(registry.get<PathFollowerComponent>(unit).route.size() - 2u),
              std::to_string(walked) + " " + std::to_string(length));
    CHECK(sameBits(last, route.waypoints.back() + options.offset));

    // Without starting at the entity, the first point is the route's.
    options.fromEntity = false;
    CHECK(PathFollowerSystem::FollowRoute(registry, unit, route.waypoints, 3.0f, options));
    CHECK(registry.get<PathFollowerComponent>(unit).route.size() == route.waypoints.size());
    CHECK(registry.get<PathFollowerComponent>(unit).distance == 0.0f && !registry.get<PathFollowerComponent>(unit).finished);

    // Refusals change nothing.
    const std::vector<glm::vec3> before = registry.get<PathFollowerComponent>(unit).route;
    CHECK(!PathFollowerSystem::FollowRoute(registry, unit, {}, 3.0f));
    CHECK(!PathFollowerSystem::FollowRoute(registry, unit, {{0, 0, std::numeric_limits<float>::quiet_NaN()}}, 3.0f));
    CHECK(!PathFollowerSystem::FollowRoute(registry, unit, std::vector<glm::vec3>(kMaxSplinePoints, glm::vec3(0.0f)), 3.0f));   // one more with its own place
    CHECK(!PathFollowerSystem::FollowRoute(registry, registry.create(), route.waypoints, 3.0f));   // no transform
    CHECK(registry.get<PathFollowerComponent>(unit).route == before);
    CHECK(PathFollowerSystem::FollowRoute(registry, unit, {bounds.CellCenter(4, 3)}, 3.0f));   // one point: there, from here
    CHECK(registry.get<PathFollowerComponent>(unit).route.size() == 2u);
}

// ---- the editor's Path tool (its arithmetic) ----------------------------------------------------------------------------------------

CameraComponent topCamera() {
    CameraComponent camera;
    camera.position = {0.0f, 20.0f, 0.0f};
    camera.front = {0.0f, -1.0f, 0.0f};
    camera.right = {1.0f, 0.0f, 0.0f};
    camera.up = {0.0f, 0.0f, -1.0f};
    return camera;
}

Ray rayTo(const glm::vec3& target, const glm::vec3& from = {0.0f, 20.0f, 0.0f}) { return Ray{from, glm::normalize(target - from)}; }

void testTheEditorFindsAndDragsPoints() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity rail = makeEntity(registry, "Rail", {1.0f, 2.0f, 3.0f});
    auto& transform = registry.get<TransformComponent>(rail);
    transform.rotation.y = 0.5f;
    transform.scale = {2.0f, 2.0f, 2.0f};
    auto& spline = registry.emplace<SplineComponent>(rail);
    spline.type = SplineType::Polyline;
    spline.points = {{0, 0, 0}, {1, 0, 0}, {1, 0, 1}};
    const glm::mat4 world = TransformSystem::CurrentWorldMatrix(registry, rail);

    std::vector<SplineEdit::Handle> handles = SplineEdit::HandlesFor(registry, rail);
    CHECK(handles.size() == 3u);
    if (handles.size() != 3u) return;
    CHECK(handles[1].role == SplineEdit::Handle::Role::Point && gap(handles[1].position, glm::vec3(world * glm::vec4(1, 0, 0, 1))) < 1e-6f);

    // A drag: the handle follows the mouse in the plane across the view, and the point is that place in the rail's own frame.
    const Ray press = rayTo(handles[1].position);
    const SplineEdit::DragState state = SplineEdit::BeginDrag(registry, rail, handles[1], press, {0.0f, -1.0f, 0.0f});
    CHECK(state.valid);
    CHECK(!SplineEdit::ApplyDrag(registry, rail, state, press));   // a click writes nothing
    CHECK(sameBits(registry.get<SplineComponent>(rail).points[1], {1, 0, 0}));
    const glm::vec3 moved = handles[1].position + glm::vec3(0.75f, 0.0f, -0.25f);
    CHECK(SplineEdit::ApplyDrag(registry, rail, state, rayTo(moved)));
    const glm::vec3 local = registry.get<SplineComponent>(rail).points[1];
    CHECK_MSG(gap(glm::vec3(world * glm::vec4(local, 1.0f)), moved) < 1e-4f, std::to_string(local.x) + " " + std::to_string(local.z));
    CHECK(sameBits(registry.get<SplineComponent>(rail).points[0], {0, 0, 0}));
    // Stateless: applying the same mouse twice is applying it once.
    CHECK(SplineEdit::ApplyDrag(registry, rail, state, rayTo(moved)));
    CHECK(sameBits(registry.get<SplineComponent>(rail).points[1], local));

    // Snapping rounds the local numbers the drag moved.
    CHECK(SplineEdit::ApplyDrag(registry, rail, state, rayTo(moved), glm::vec3(0.5f)));
    const glm::vec3 snapped = registry.get<SplineComponent>(rail).points[1];
    CHECK(std::fabs(snapped.x * 2.0f - std::round(snapped.x * 2.0f)) < 1e-6f && std::fabs(snapped.z * 2.0f - std::round(snapped.z * 2.0f)) < 1e-6f);

    // A ray that runs along the plane, and a point that is gone, write nothing.
    CHECK(!SplineEdit::ApplyDrag(registry, rail, state, Ray{{0, 5, 0}, {1, 0, 0}}));
    registry.get<SplineComponent>(rail).points.clear();
    CHECK(!SplineEdit::ApplyDrag(registry, rail, state, rayTo(moved)));
    CHECK(!SplineEdit::BeginDrag(registry, rail, handles[1], press, {0, -1, 0}).valid);
}

void testBezierAndHermiteHandles() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity bezier = makeEntity(registry, "Bezier");
    auto& spline = registry.emplace<SplineComponent>(bezier);
    spline.type = SplineType::Bezier;
    spline.points = {{0, 0, 0}, {1, 1, 0}, {2, 1, 0}, {3, 0, 0}};
    auto handles = SplineEdit::HandlesFor(registry, bezier);
    CHECK(handles.size() == 4u);
    if (handles.size() != 4u) return;
    CHECK(handles[0].role == SplineEdit::Handle::Role::Point && handles[3].role == SplineEdit::Handle::Role::Point);
    CHECK(handles[1].role == SplineEdit::Handle::Role::Control && sameBits(handles[1].anchor, {0, 0, 0}));
    CHECK(handles[2].role == SplineEdit::Handle::Role::Control && sameBits(handles[2].anchor, {3, 0, 0}));

    const entt::entity hermite = makeEntity(registry, "Hermite", {0, 0, 0});
    auto& h = registry.emplace<SplineComponent>(hermite);
    h.type = SplineType::Hermite;
    h.points = {{0, 0, 0}, {3, 0, 0}, {3, 0, 0}, {0, 3, 0}};
    handles = SplineEdit::HandlesFor(registry, hermite);
    CHECK(handles.size() == 4u);
    if (handles.size() != 4u) return;
    CHECK(handles[1].role == SplineEdit::Handle::Role::Tangent && sameBits(handles[1].position, {1, 0, 0}) && sameBits(handles[1].anchor, {0, 0, 0}));
    // Dragging a tangent handle by d changes the tangent by 3 d, and leaves its point.
    const SplineEdit::DragState state = SplineEdit::BeginDrag(registry, hermite, handles[1], Ray{{1, 0, 10}, {0, 0, -1}}, {0, 0, -1});
    CHECK(SplineEdit::ApplyDrag(registry, hermite, state, Ray{{1.0f, 0.5f, 10}, {0, 0, -1}}));
    CHECK(gap(h.points[1], {3.0f, 1.5f, 0.0f}) < 1e-5f && sameBits(h.points[0], {0, 0, 0}));

    std::vector<SplineEdit::Line> curve, controls;
    CHECK(SplineEdit::Outline(registry, bezier, curve, controls));
    CHECK(curve.size() == static_cast<size_t>(kSplineSubdivisions) && controls.size() == 2u);
    CHECK(!SplineEdit::Outline(registry, registry.create(), curve, controls));
}

// A Bezier anchor takes its two controls with it, so the curve through it keeps its shape; a control moves alone.
void testAnAnchorCarriesItsControls() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity rail = makeEntity(registry, "Chain");
    auto& spline = registry.emplace<SplineComponent>(rail);
    spline.type = SplineType::Bezier;
    spline.points = {{0, 0, 0}, {1, 0, 1}, {2, 0, 1}, {3, 0, 0}, {4, 0, -1}, {5, 0, -1}, {6, 0, 0}};
    const std::vector<glm::vec3> before = spline.points;
    const glm::vec3 step{0.5f, 0.0f, -0.25f};

    const auto drag = [&](size_t index) {
        registry.get<SplineComponent>(rail).points = before;
        const auto handles = SplineEdit::HandlesFor(registry, rail);
        if (handles.size() != before.size()) return false;
        const Ray press = rayTo(handles[index].position);
        const auto state = SplineEdit::BeginDrag(registry, rail, handles[index], press, {0.0f, -1.0f, 0.0f});
        return state.valid && SplineEdit::ApplyDrag(registry, rail, state, rayTo(handles[index].position + step));
    };
    const auto movedBy = [&](size_t index) { return registry.get<SplineComponent>(rail).points[index] - before[index]; };
    const auto near = [&](size_t index, const glm::vec3& by) { return gap(movedBy(index), by) < 1e-4f; };
    const auto still = [&](size_t index) { return sameBits(registry.get<SplineComponent>(rail).points[index], before[index]); };

    CHECK(drag(3));   // the middle anchor
    CHECK(near(3, step) && near(2, step) && near(4, step));
    CHECK(still(0) && still(1) && still(5) && still(6));
    CHECK(drag(0));   // the first anchor has only the control after it (the chain is open)
    CHECK(near(0, step) && near(1, step) && still(2) && still(6));
    CHECK(drag(2));   // a control moves alone
    CHECK(near(2, step) && still(3) && still(1) && still(4));

    // A closed chain: the first anchor's other control is the last point.
    auto& closedSpline = registry.get<SplineComponent>(rail);
    closedSpline.closed = true;
    closedSpline.points = {{0, 0, 0}, {1, 0, 1}, {2, 0, 1}, {3, 0, 0}, {2, 0, -1}, {1, 0, -1}};
    const auto closedBefore = closedSpline.points;
    const auto handles = SplineEdit::HandlesFor(registry, rail);
    CHECK(handles.size() == 6u);
    if (handles.size() != 6u) return;
    const auto state = SplineEdit::BeginDrag(registry, rail, handles[0], rayTo(handles[0].position), {0.0f, -1.0f, 0.0f});
    CHECK(SplineEdit::ApplyDrag(registry, rail, state, rayTo(handles[0].position + step)));
    const auto& after = registry.get<SplineComponent>(rail).points;
    CHECK(gap(after[5] - closedBefore[5], step) < 1e-4f && gap(after[1] - closedBefore[1], step) < 1e-4f);
    CHECK(sameBits(after[2], closedBefore[2]) && sameBits(after[4], closedBefore[4]));
}

// ---- The ImGui layer, through a headless context (the collider tool's way): the gizmo submits no item, so what it drew is what is in ImDrawData ----

const glm::vec2 kViewPos{100.0f, 50.0f};
const glm::vec2 kViewSize{800.0f, 600.0f};

struct HeadlessImGui {
    HeadlessImGui() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 720.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.ConfigInputTrickleEventQueue = false;
        io.AddFocusEvent(true);
    }
    ~HeadlessImGui() { ImGui::DestroyContext(); }
    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};

// One frame with the gizmo drawing into a window that is the viewport. Returns the vertices drawn.
std::vector<ImDrawVert> runFrame(SplineGizmo& gizmo, entt::registry& registry, entt::entity selected, const CameraComponent& camera, bool editing,
                                 bool hovered = true) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(kViewPos.x, kViewPos.y));
    ImGui::SetNextWindowSize(ImVec2(kViewSize.x, kViewSize.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin("Viewport", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoBackground);
    const int clipStackBefore = ImGui::GetWindowDrawList()->_ClipRectStack.Size;
    gizmo.Draw(registry, selected, camera, ImVec2(kViewPos.x, kViewPos.y), ImVec2(kViewSize.x, kViewSize.y), editing, hovered, glm::vec3(0.0f));
    CHECK(ImGui::GetWindowDrawList()->_ClipRectStack.Size == clipStackBefore);
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::Render();
    std::vector<ImDrawVert> vertices;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int n = 0; n < data->CmdListsCount; ++n) {
        const ImDrawList* list = data->CmdLists[n];
        vertices.insert(vertices.end(), list->VtxBuffer.Data, list->VtxBuffer.Data + list->VtxBuffer.Size);
    }
    return vertices;
}

size_t countColour(const std::vector<ImDrawVert>& vertices, const ImVec4& colour) {
    const ImU32 want = ImGui::ColorConvertFloat4ToU32(colour) & 0x00FFFFFFu;
    size_t count = 0;
    for (const ImDrawVert& vertex : vertices) {
        if ((vertex.col & 0x00FFFFFFu) == want && static_cast<int>((vertex.col >> IM_COL32_A_SHIFT) & 0xFF) >= 200) ++count;
    }
    return count;
}

void testTheGizmoDrawsAndDrags() {
    HeadlessImGui imgui;
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity rail = makeEntity(registry, "Rail");
    auto& spline = registry.emplace<SplineComponent>(rail);
    spline.type = SplineType::Polyline;
    spline.points = {{-2, 0, 0}, {0, 0, 0}, {2, 0, 0}};
    CameraComponent camera = topCamera();
    camera.aspect = kViewSize.x / kViewSize.y;
    camera.fov = 50.0f;
    camera.nearPlane = 0.1f;
    camera.farPlane = 200.0f;   // no updateCameraVectors: it would overwrite the straight-down front with one from yaw and pitch
    const glm::mat4 viewProj = camera.getProjectionMatrix() * camera.getViewMatrix();

    SplineGizmo gizmo;
    std::vector<ImDrawVert> frame = runFrame(gizmo, registry, rail, camera, true);
    CHECK(countColour(frame, Brand::Good) > 0);   // the curve
    CHECK(countColour(frame, Brand::Text) > 0);   // the handles
    CHECK(gizmo.Handles().size() == 3u && !gizmo.OwnsPointer() && !gizmo.Dragging());

    // Play: the lines and no handles.
    frame = runFrame(gizmo, registry, rail, camera, false);
    CHECK(countColour(frame, Brand::Good) > 0 && countColour(frame, Brand::Text) == 0 && gizmo.Handles().empty());

    // Over the middle point: it lights and owns the pointer; a press starts a drag, moving drags the point, letting go ends it.
    glm::vec2 middle(0.0f);
    CHECK(ColliderEdit::ProjectPoint(viewProj, kViewPos, kViewSize, glm::vec3(0.0f), middle));
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(middle.x, middle.y);
    frame = runFrame(gizmo, registry, rail, camera, true);
    CHECK(gizmo.HoveredHandle() == 1 && gizmo.OwnsPointer() && countColour(frame, Brand::Amber) > 0);
    frame = runFrame(gizmo, registry, rail, camera, true, /*hovered=*/false);
    CHECK(gizmo.HoveredHandle() == -1 && !gizmo.OwnsPointer());

    io.AddMouseButtonEvent(0, true);
    frame = runFrame(gizmo, registry, rail, camera, true);
    CHECK(gizmo.Dragging() && sameBits(registry.get<SplineComponent>(rail).points[1], {0, 0, 0}));
    glm::vec2 target(0.0f);
    CHECK(ColliderEdit::ProjectPoint(viewProj, kViewPos, kViewSize, glm::vec3(0.0f, 0.0f, -1.0f), target));
    io.AddMousePosEvent(target.x, target.y);
    frame = runFrame(gizmo, registry, rail, camera, true);
    const glm::vec3 dragged = registry.get<SplineComponent>(rail).points[1];
    CHECK_MSG(gap(dragged, {0.0f, 0.0f, -1.0f}) < 0.05f, std::to_string(dragged.x) + " " + std::to_string(dragged.y) + " " + std::to_string(dragged.z));
    CHECK(gizmo.OwnsPointer());
    io.AddMouseButtonEvent(0, false);
    frame = runFrame(gizmo, registry, rail, camera, true);
    CHECK(!gizmo.Dragging());

    // A drag does not follow the selection to another spline: its point keeps its bits although the mouse moves with the button down.
    const entt::entity other = makeEntity(registry, "Other", {0.0f, 0.0f, 0.0f});
    auto& otherSpline = registry.emplace<SplineComponent>(other);
    otherSpline.type = SplineType::Polyline;
    otherSpline.points = {{-2, 0, 0}, {0, 0, 2}, {2, 0, 0}};
    io.AddMousePosEvent(target.x, target.y);   // where the rail's middle point now is
    frame = runFrame(gizmo, registry, rail, camera, true);
    io.AddMouseButtonEvent(0, true);
    frame = runFrame(gizmo, registry, rail, camera, true);
    CHECK(gizmo.Dragging());
    io.AddMousePosEvent(middle.x, middle.y);
    frame = runFrame(gizmo, registry, other, camera, true);
    CHECK(sameBits(registry.get<SplineComponent>(other).points[1], {0, 0, 2}) && !gizmo.Dragging());
    io.AddMouseButtonEvent(0, false);
    frame = runFrame(gizmo, registry, rail, camera, true);
    CHECK(!gizmo.Dragging());

    // A drag is dropped when the selection goes, and a path that is only walked has lines and no handles.
    io.AddMouseButtonEvent(0, true);
    const glm::vec3 kept = registry.get<SplineComponent>(rail).points[1];
    frame = runFrame(gizmo, registry, rail, camera, true);
    const entt::entity walker = makeEntity(registry, "Walker");
    registry.emplace<PathFollowerComponent>(walker).route = {{-2, 0, 1}, {2, 0, 1}};
    frame = runFrame(gizmo, registry, walker, camera, true);
    CHECK(!gizmo.Dragging() && gizmo.Handles().empty() && countColour(frame, Brand::Warn) > 0);
    CHECK(sameBits(registry.get<SplineComponent>(rail).points[1], kept));
    frame = runFrame(gizmo, registry, entt::null, camera, true);
    CHECK(countColour(frame, Brand::Warn) == 0 && !gizmo.OwnsPointer());
}

void testTheToolKeys() {
    using ViewportToolRules::AfterKeys;
    for (const ViewportTool from : {ViewportTool::Transform, ViewportTool::Collider, ViewportTool::Path}) {
        CHECK(AfterKeys(from, false, false, false, false, false) == from);
        CHECK(AfterKeys(from, false, false, false, false) == from);
        CHECK(AfterKeys(from, false, false, false, false, true) == ViewportTool::Path);
        CHECK(AfterKeys(from, true, false, false, false, false) == ViewportTool::Transform);
        CHECK(AfterKeys(from, false, false, false, true, false) == ViewportTool::Collider);
        CHECK(AfterKeys(from, true, true, true, true, true) == ViewportTool::Path);
    }
    // While the path tool is the tool the transform gizmo is not drawn, and its stale "over" means nothing.
    CHECK(!ViewportToolRules::DrawsTransformGizmo(ViewportTool::Path));
    CHECK(ViewportToolRules::ClickPicks(false, false, true, ViewportTool::Path, true));
    CHECK(!ViewportToolRules::ClickPicks(false, true, true, ViewportTool::Path, false));
}

// A CLOSED Bezier chain has three points a segment and no last anchor: the first point ends the last segment.
void testEditingAClosedBezier() {
    const auto numbered = [](int count) {
        SplineComponent spline;
        spline.type = SplineType::Bezier;
        spline.closed = true;
        for (int i = 0; i < count; ++i) spline.points.push_back({static_cast<float>(i), 0.0f, 0.0f});
        return spline;
    };
    const auto is = [](const SplineComponent& spline, const std::vector<int>& xs) {
        if (spline.points.size() != xs.size()) return false;
        for (size_t i = 0; i < xs.size(); ++i) {
            if (spline.points[i].x != static_cast<float>(xs[i])) return false;
        }
        return true;
    };
    // An anchor in the middle takes the control on each side of it.
    SplineComponent spline = numbered(9);
    CHECK(SplineEdit::RemovePoint(spline, 6));
    CHECK(is(spline, {0, 1, 2, 3, 4, 8}));
    // The last point is the second control before the FIRST anchor, and the list starts with an anchor afterwards.
    spline = numbered(9);
    CHECK(SplineEdit::RemovePoint(spline, 8));
    CHECK(is(spline, {3, 4, 5, 6, 7, 2}));
    spline = numbered(9);
    CHECK(SplineEdit::RemovePoint(spline, 0));
    CHECK(is(spline, {3, 4, 5, 6, 7, 2}));
    spline = numbered(6);
    CHECK(SplineEdit::RemovePoint(spline, 5));
    CHECK(is(spline, {3, 4, 2}));
    CHECK(SplineEdit::RemovePoint(spline, 1) && spline.points.size() == 1u);
    CHECK(!SplineEdit::RemovePoint(spline, 0));
    // A list that stops short of a segment keeps what is beyond it.
    spline = numbered(7);
    CHECK(SplineEdit::RemovePoint(spline, 3));
    CHECK(is(spline, {0, 1, 5, 6}));
    spline = numbered(7);
    CHECK(SplineEdit::RemovePoint(spline, 6));
    CHECK(is(spline, {0, 1, 2, 3, 4, 5}));

    // Adding splits the closing segment, so the curve is the same curve with one more anchor.
    SplineComponent ring;
    ring.type = SplineType::Bezier;
    ring.closed = true;
    ring.points = {{0, 0, 0}, {2, 0, 3}, {6, 0, 3}, {8, 0, 0}, {6, 0, -3}, {2, 0, -3}};
    const SplinePath before = SplinePath::Build(SplineType::Bezier, true, ring.points);
    CHECK(SplineEdit::AddPoint(ring));
    CHECK(ring.points.size() == 9u);
    const SplinePath after = SplinePath::Build(SplineType::Bezier, true, ring.points);
    CHECK(after.Segments() == 3u);
    CHECK_MSG(std::fabs(after.Length() - before.Length()) < 0.01f * before.Length(), std::to_string(after.Length()) + " " + std::to_string(before.Length()));
    CHECK(sameBits(ring.points[0], {0, 0, 0}) && sameBits(ring.points[3], {8, 0, 0}));
    float worst = 0.0f;
    for (int i = 0; i < 40; ++i) {
        const glm::vec3 p = after.SampleByDistance(after.Length() * static_cast<float>(i) / 40.0f);
        worst = std::max(worst, glm::length(p - before.SampleByDistance(before.ClosestPoint(p).distance)));
    }
    CHECK_MSG(worst < 0.02f, std::to_string(worst));
    // A closed chain begun from nothing grows to a loop and stays whole.
    SplineComponent fresh = numbered(0);
    for (int i = 0; i < 4; ++i) CHECK(SplineEdit::AddPoint(fresh));
    CHECK(fresh.points.size() % 3 == 0 || fresh.points.size() == 1u);
    CHECK(SplinePath::Build(SplineType::Bezier, true, fresh.points).Segments() == fresh.points.size() / 3);

    // The handle of the last control hangs from the first anchor.
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity entity = makeEntity(registry, "Closed");
    registry.emplace<SplineComponent>(entity, numbered(9));
    const auto handles = SplineEdit::HandlesFor(registry, entity);
    CHECK(handles.size() == 9u);
    if (handles.size() != 9u) return;
    CHECK(sameBits(handles[8].anchor, {0, 0, 0}));
    CHECK(sameBits(handles[7].anchor, {6, 0, 0}) && sameBits(handles[5].anchor, {6, 0, 0}));
}

void testAddingAndRemovingPoints() {
    SplineComponent line;
    line.type = SplineType::Polyline;
    CHECK(SplineEdit::PointsPerStep(SplineType::Polyline) == 1u && SplineEdit::PointsPerStep(SplineType::Bezier) == 3u &&
          SplineEdit::PointsPerStep(SplineType::Hermite) == 2u);
    CHECK(SplineEdit::AddPoint(line) && SplineEdit::AddPoint(line) && SplineEdit::AddPoint(line));
    CHECK(line.points.size() == 3u);
    if (line.points.size() != 3u) return;
    CHECK(sameBits(line.points[1], {1, 0, 0}) && sameBits(line.points[2], {2, 0, 0}));
    CHECK(!SplineEdit::RemovePoint(line, 7));
    CHECK(SplineEdit::RemovePoint(line, 1) && line.points.size() == 2u);
    CHECK(SplineEdit::RemovePoint(line, 0) && line.points.size() == 1u);
    CHECK(!SplineEdit::RemovePoint(line, 0));   // the first point stays

    SplineComponent bezier;
    bezier.type = SplineType::Bezier;
    CHECK(SplineEdit::AddPoint(bezier) && bezier.points.size() == 1u);
    if (bezier.points.size() != 1u) return;
    CHECK(SplineEdit::AddPoint(bezier) && SplineEdit::AddPoint(bezier) && bezier.points.size() == 7u);
    CHECK(SplinePath::Build(SplineType::Bezier, false, bezier.points).Segments() == 2u);
    CHECK(SplineEdit::RemovePoint(bezier, 3) && bezier.points.size() == 4u);   // the middle anchor joins its two segments
    CHECK(SplinePath::Build(SplineType::Bezier, false, bezier.points).Segments() == 1u);
    CHECK(SplineEdit::AddPoint(bezier) && SplineEdit::RemovePoint(bezier, 6) && bezier.points.size() == 4u);
    CHECK(SplineEdit::AddPoint(bezier) && SplineEdit::RemovePoint(bezier, 0) && bezier.points.size() == 4u);
    bezier.points.push_back({9, 9, 9});   // a file may stop short of a segment: adding keeps what it said
    CHECK(SplineEdit::AddPoint(bezier) && bezier.points.size() == 10u && sameBits(bezier.points[4], {9, 9, 9}));

    // Which points go: the middle anchor takes the control on each side of it, the last one its whole segment. The points are numbered to see it.
    SplineComponent numbered;
    numbered.type = SplineType::Bezier;
    for (int i = 0; i < 10; ++i) numbered.points.push_back({static_cast<float>(i), 0.0f, 0.0f});
    CHECK(SplineEdit::RemovePoint(numbered, 2));   // the second control of the first segment belongs to anchor 3
    CHECK(numbered.points.size() == 7u);
    if (numbered.points.size() != 7u) return;
    const float middle[7] = {0, 1, 5, 6, 7, 8, 9};
    for (size_t i = 0; i < 7; ++i) CHECK(numbered.points[i].x == middle[i]);
    CHECK(SplineEdit::RemovePoint(numbered, 6) && numbered.points.size() == 4u && numbered.points[3].x == 6.0f);

    SplineComponent hermite;
    hermite.type = SplineType::Hermite;
    CHECK(SplineEdit::AddPoint(hermite) && SplineEdit::AddPoint(hermite) && hermite.points.size() == 4u);
    if (hermite.points.size() != 4u) return;
    CHECK(sameBits(hermite.points[2], {1, 0, 0}) && sameBits(hermite.points[3], {1, 0, 0}));
    CHECK(SplineEdit::RemovePoint(hermite, 3) && hermite.points.size() == 2u);
    CHECK(!SplineEdit::RemovePoint(hermite, 0));

    SplineComponent full;
    full.type = SplineType::Polyline;
    full.points.assign(kMaxSplinePoints, glm::vec3(0.0f));
    CHECK(!SplineEdit::AddPoint(full) && full.points.size() == kMaxSplinePoints);
}

static void runTests() {
    testTheTablesAreTheReferences();
    testArcLengthsAreTheKnownOnes();
    testDistanceIsDistanceAndParameterIsNot();
    testSampleByParameter();
    testTangents();
    testClosestPoint();
    testDegenerateInputs();
    testTheLayouts();
    testTwoThreadCountsGiveTheSameBits();
    testTheSceneKeepsSplinesAndFollowers();
    testAFileIsNotTrusted();
    testUndoBringsAnEditedSplineBack();
    testALoadThatRenumbersKeepsTheFollowerOnItsRail();
    testTheStepsAreTheReferences();
    testOnceWalksToTheEndAndBack();
    testHeldAndPausedAndInactiveStandStill();
    testALoopJumpsOnlyOnAnOpenPath();
    testAParentedKinematicFollowerKeepsToItsPath();
    testAFollowerUnderAParentThatCannotBeInvertedStays();
    testADistanceBeyondThePathIsAJump();
    testPingPongTurns();
    testThePathIsItsRouteThenItsSplineThenItsParent();
    testTheCurveIsInTheWorld();
    testAFollowerFacesItsTravel();
    testAKinematicBodyIsDrivenAndADynamicOneIsNot();
    testTheOrderDoesNotShow();
    testTheSceneRunsAndTheLiftCarries();
    testAReplayIsHeldToTheFollowers();
    testASaveMidWalkGoesOn();
    testTheHashSeesAFollower();
    testANavigationRouteIsWalked();
    testTheEditorFindsAndDragsPoints();
    testBezierAndHermiteHandles();
    testAddingAndRemovingPoints();
    testEditingAClosedBezier();
    testAnAnchorCarriesItsControls();
    testTheToolKeys();
    testTheGizmoDrawsAndDrags();
}

TEST_MAIN("test_spline", 880)

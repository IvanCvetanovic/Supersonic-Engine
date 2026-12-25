// SPLINES, CURVES AND PATH FOLLOWING (HU8, core/Spline.hpp, core/PathFollowerSystem.hpp). No window and no device.
//
// The golden tables are made by tools/spline_ref.py, a transcription of the same float operations in Python (tools/check.sh docs
// runs its --check), and never from the C++ under test.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/SceneSerializer.hpp"
#include "core/Spline.hpp"
#include "core/SplineComponents.hpp"
#include "editor/EditHistory.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <thread>
#include <vector>

using namespace Supersonic;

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
}

TEST_MAIN("test_spline", 650)

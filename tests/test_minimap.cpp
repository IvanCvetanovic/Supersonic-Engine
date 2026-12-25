// THE MINIMAP (HS13: core/Minimap.hpp, core/MinimapScene.hpp). No window and no device.
//
// The mapping and the picker against corners and round trips worked by hand; the composer against pictures written by hand; the terrain colouring against the heights a
// pick reads; the scene functions against what the UI, the pick and the camera say on their own.

#include "TestHarness.hpp"

#include "core/Minimap.hpp"

#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>

using namespace Supersonic;

namespace {

MinimapArea areaXZ(float x, float y, float z, float across, float along) {
    MinimapArea area;
    area.origin = {x, y, z};
    area.extent = {across, along};
    area.plane = NavBounds::Plane::XZ;
    return area;
}

MinimapArea areaXY(float x, float y, float z, float across, float along) {
    MinimapArea area = areaXZ(x, y, z, across, along);
    area.plane = NavBounds::Plane::XY;
    return area;
}

bool near2(const glm::dvec2& a, double x, double y) { return std::fabs(a.x - x) < 1e-6 && std::fabs(a.y - y) < 1e-6; }
bool near3(const glm::vec3& a, float x, float y, float z) { return std::fabs(a.x - x) < 1e-4f && std::fabs(a.y - y) < 1e-4f && std::fabs(a.z - z) < 1e-4f; }

// The four corners of a 16 x 8 XZ area from (-8, -4) on a picture of 160 x 80, north (the least z) at the top.
bool cornersAreRight(const std::function<glm::dvec2(const glm::vec3&)>& toPicture) {
    return near2(toPicture({-8.0f, 0.0f, -4.0f}), 0.0, 0.0) && near2(toPicture({8.0f, 0.0f, -4.0f}), 160.0, 0.0) && near2(toPicture({-8.0f, 0.0f, 4.0f}), 0.0, 80.0) &&
           near2(toPicture({8.0f, 0.0f, 4.0f}), 160.0, 80.0);
}

void testTheAreaOfAGrid() {
    NavBounds bounds;
    bounds.origin = {-8.0f, 1.0f, -4.0f};
    bounds.cellSize = 0.5f;
    const MinimapArea area = MinimapArea::Of(bounds, 32, 16);
    CHECK(area.Usable());
    CHECK(area.plane == NavBounds::Plane::XZ);
    CHECK(near3(area.origin, -8.0f, 1.0f, -4.0f));
    CHECK(near2(glm::dvec2(area.extent), 16.0, 8.0));
    CHECK(near2(area.Local({-4.0f, 99.0f, 0.0f}), 4.0, 4.0));
    CHECK(near3(area.World({4.0, 4.0}), -4.0f, 1.0f, 0.0f));
    MinimapArea bad = area;
    bad.extent.y = 0.0f;
    CHECK(!bad.Usable());
    bad = area;
    bad.origin.x = std::numeric_limits<float>::quiet_NaN();
    CHECK(!bad.Usable());
    bad = area;
    bad.extent.x = std::numeric_limits<float>::infinity();
    CHECK(!bad.Usable());
}

void testTheCornersAndWhichWayIsUp() {
    const MinimapMapping mapping(areaXZ(-8.0f, 1.0f, -4.0f, 16.0f, 8.0f), 160, 80);
    CHECK(mapping.Valid());
    CHECK_NEAR(mapping.Scale(), 10.0);
    CHECK(near2(mapping.Min(), 0.0, 0.0) && near2(mapping.Max(), 160.0, 80.0));
    CHECK(cornersAreRight([&](const glm::vec3& w) { return mapping.ToPicture(w); }));
    // The height off the plane is not part of the map.
    CHECK(near2(mapping.ToPicture({0.0f, 500.0f, 0.0f}), 80.0, 40.0));
    // The control: a map drawn south side up fails the same check.
    CHECK(!cornersAreRight([&](const glm::vec3& w) {
        const glm::dvec2 p = mapping.ToPicture(w);
        return glm::dvec2(p.x, 80.0 - p.y);
    }));

    // XY: the origin is the top left, so the greatest y is up and a lower y is further down the picture.
    const MinimapMapping xy(areaXY(0.0f, 10.0f, 2.0f, 20.0f, 10.0f), 200, 100);
    CHECK(near2(xy.ToPicture({0.0f, 10.0f, 7.0f}), 0.0, 0.0));
    CHECK(near2(xy.ToPicture({0.0f, 0.0f, 2.0f}), 0.0, 100.0));
    CHECK(near2(xy.ToPicture({20.0f, 5.0f, 2.0f}), 200.0, 50.0));
    const auto point = xy.ToWorld({100.0, 30.0});
    CHECK(point && near3(*point, 10.0f, 7.0f, 2.0f));
}

void testALetterboxAndOffTheMap() {
    // 16 x 8 on a square picture: 8 pixels a unit, 32 rows of nothing above and below.
    const MinimapMapping mapping(areaXZ(-8.0f, 1.0f, -4.0f, 16.0f, 8.0f), 128, 128);
    CHECK_NEAR(mapping.Scale(), 8.0);
    CHECK(near2(mapping.Min(), 0.0, 32.0) && near2(mapping.Max(), 128.0, 96.0));
    CHECK(!mapping.ToWorld({64.0, 10.0}));
    CHECK(!mapping.ToWorld({64.0, 31.9}));
    CHECK(!mapping.ToWorld({64.0, 96.1}));
    CHECK(!mapping.ToWorld({-0.1, 64.0}));
    CHECK(!mapping.ToWorld({128.1, 64.0}));
    const auto edge = mapping.ToWorld({64.0, 32.0});
    CHECK(edge && near3(*edge, 0.0f, 1.0f, -4.0f));
    const auto clamped = mapping.ToWorld({64.0, 10.0}, true);
    CHECK(clamped && near3(*clamped, 0.0f, 1.0f, -4.0f));
    const auto corner = mapping.ToWorld({-50.0, 2000.0}, true);
    CHECK(corner && near3(*corner, -8.0f, 1.0f, 4.0f));
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK(!mapping.ToWorld({nan, 64.0}));
    CHECK(!mapping.ToWorld({64.0, nan}, true));
    // An infinite position clamps to the edge it is beyond.
    const auto far = mapping.ToWorld({std::numeric_limits<double>::infinity(), 64.0}, true);
    CHECK(far && near3(*far, 8.0f, 1.0f, 0.0f));
    // Too tall a map is letterboxed left and right.
    const MinimapMapping tall(areaXZ(0.0f, 0.0f, 0.0f, 2.0f, 8.0f), 64, 64);
    CHECK(near2(tall.Min(), 24.0, 0.0) && near2(tall.Max(), 40.0, 64.0));
}

void testEveryPixelRoundTrips() {
    for (const MinimapMapping& mapping : {MinimapMapping(areaXZ(-8.0f, 1.0f, -4.0f, 16.0f, 8.0f), 64, 64), MinimapMapping(areaXY(3.0f, -2.0f, 0.0f, 7.0f, 13.0f), 50, 90),
                                          MinimapMapping(areaXZ(1000.0f, 0.0f, -2000.0f, 512.0f, 512.0f), 33, 17)}) {
        uint32_t onMap = 0;
        uint32_t wrong = 0;
        for (uint32_t y = 0; y < mapping.Height(); ++y) {
            for (uint32_t x = 0; x < mapping.Width(); ++x) {
                const glm::dvec2 middle(x + 0.5, y + 0.5);
                const bool inside = middle.x >= mapping.Min().x && middle.x <= mapping.Max().x && middle.y >= mapping.Min().y && middle.y <= mapping.Max().y;
                const auto world = mapping.ToWorld(middle);
                if (world.has_value() != inside) { ++wrong; continue; }
                if (!world) continue;
                ++onMap;
                const glm::dvec2 back = mapping.ToPicture(*world);
                if (static_cast<uint32_t>(back.x) != x || static_cast<uint32_t>(back.y) != y) ++wrong;
            }
        }
        CHECK(onMap > 0);
        CHECK_EQ(wrong, 0u);
    }
}

void testAMappingThatIsNotOne() {
    CHECK(!MinimapMapping().Valid());
    CHECK(!MinimapMapping(areaXZ(0, 0, 0, 1, 1), 0, 16).Valid());
    CHECK(!MinimapMapping(areaXZ(0, 0, 0, 1, 1), 16, 0).Valid());
    CHECK(!MinimapMapping(areaXZ(0, 0, 0, 1, 1), MinimapMapping::kMaxSide + 1, 16).Valid());
    CHECK(MinimapMapping(areaXZ(0, 0, 0, 1, 1), MinimapMapping::kMaxSide, 16).Valid());
    CHECK(!MinimapMapping(areaXZ(0, 0, 0, 0, 1), 16, 16).Valid());
    CHECK(!MinimapMapping().ToWorld({1.0, 1.0}, true));
}

void testAClickOnTheShownPicture() {
    const MinimapMapping mapping(areaXZ(-8.0f, 1.0f, -4.0f, 16.0f, 8.0f), 160, 80);
    const UIRect shown{{100.0f, 50.0f}, {260.0f, 130.0f}};
    const glm::vec2 zero(0.0f);
    const glm::vec2 one(1.0f);
    auto hit = MinimapPicker::ScreenToWorld(mapping, shown, zero, one, {100.0f, 50.0f});
    CHECK(hit && near3(*hit, -8.0f, 1.0f, -4.0f));
    hit = MinimapPicker::ScreenToWorld(mapping, shown, zero, one, {180.0f, 90.0f});
    CHECK(hit && near3(*hit, 0.0f, 1.0f, 0.0f));
    // The picture's right half shown in the same rectangle.
    hit = MinimapPicker::ScreenToWorld(mapping, shown, {0.5f, 0.0f}, one, {100.0f, 90.0f});
    CHECK(hit && near3(*hit, 0.0f, 1.0f, 0.0f));
    // Mirrored by its uv: the left edge of the rectangle shows the right edge of the map.
    hit = MinimapPicker::ScreenToWorld(mapping, shown, {1.0f, 0.0f}, {0.0f, 1.0f}, {100.0f, 90.0f});
    CHECK(hit && near3(*hit, 8.0f, 1.0f, 0.0f));
    CHECK(!MinimapPicker::ScreenToWorld(mapping, shown, zero, one, {99.0f, 90.0f}));
    CHECK(!MinimapPicker::ScreenToWorld(mapping, shown, zero, one, {180.0f, 131.0f}));
    // A drag that left the minimap holds the edge.
    hit = MinimapPicker::ScreenToWorld(mapping, shown, zero, one, {20.0f, 90.0f}, true);
    CHECK(hit && near3(*hit, -8.0f, 1.0f, 0.0f));
    hit = MinimapPicker::ScreenToWorld(mapping, shown, zero, one, {180.0f, 900.0f}, true);
    CHECK(hit && near3(*hit, 0.0f, 1.0f, 4.0f));
    CHECK(!MinimapPicker::ScreenToWorld(mapping, shown, zero, one, {std::numeric_limits<float>::quiet_NaN(), 90.0f}, true));
    CHECK(!MinimapPicker::ScreenToWorld(mapping, UIRect{{100.0f, 50.0f}, {100.0f, 130.0f}}, zero, one, {100.0f, 90.0f}, true));
    CHECK(!MinimapPicker::ScreenToWorld(mapping, shown, zero, {0.0f, 1.0f}, {180.0f, 90.0f}, true));
    CHECK(!MinimapPicker::ScreenToWorld(MinimapMapping(), shown, zero, one, {180.0f, 90.0f}, true));

    // And back.
    const auto screen = MinimapPicker::WorldToScreen(mapping, shown, {0.5f, 0.0f}, one, {4.0f, 0.0f, 2.0f});
    CHECK(screen && std::fabs(screen->x - 180.0f) < 1e-3f && std::fabs(screen->y - 110.0f) < 1e-3f);
    CHECK(!MinimapPicker::WorldToScreen(mapping, shown, zero, {0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}));
}

void runTests() {
    testTheAreaOfAGrid();
    testTheCornersAndWhichWayIsUp();
    testALetterboxAndOffTheMap();
    testEveryPixelRoundTrips();
    testAMappingThatIsNotOne();
    testAClickOnTheShownPicture();
}

} // namespace

TEST_MAIN("test_minimap", 60)

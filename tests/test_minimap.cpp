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
#include <initializer_list>
#include <limits>
#include <optional>
#include <string>
#include <vector>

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

// ---- The composed picture ----

const MinimapColour kOutside{1, 2, 3, 255};
const MinimapColour kGround{100, 200, 40, 255};
const MinimapColour kYellow{255, 255, 0, 255};
const MinimapColour kRed{255, 0, 0, 255};
const MinimapColour kBlue{0, 0, 255, 255};
const MinimapColour kWhite{255, 255, 255, 255};

MinimapImage picture(uint32_t width, uint32_t height, std::initializer_list<MinimapColour> pixels) {
    MinimapImage image;
    image.width = width;
    image.height = height;
    for (const MinimapColour& c : pixels) image.rgba.insert(image.rgba.end(), c.begin(), c.end());
    return image;
}

// How many pixels of `got` differ from a picture written as one letter a pixel.
uint32_t differences(const MinimapImage& got, const std::vector<std::string>& rows) {
    if (got.height != rows.size() || got.width != rows.front().size() || got.rgba.size() != static_cast<size_t>(got.width) * got.height * 4) return 1u << 30;
    uint32_t wrong = 0;
    for (uint32_t y = 0; y < got.height; ++y) {
        for (uint32_t x = 0; x < got.width; ++x) {
            MinimapColour want{};
            switch (rows[y][x]) {
                case '#': want = kOutside; break;
                case 'g': want = kGround; break;
                case 'h': want = {50, 100, 20, 255}; break;   // half-transparent black over the ground
                case 'y': want = kYellow; break;
                case 'r': want = kRed; break;
                case 'b': want = kBlue; break;
                case 'w': want = kWhite; break;
                default: return 1u << 30;
            }
            if (got.At(x, y) != want) ++wrong;
        }
    }
    return wrong;
}

void testAPictureWrittenByHand() {
    // 8 x 4 world units on 8 x 6 pixels: one pixel a unit, a row of letterbox above and below.
    const MinimapMapping mapping(areaXZ(0.0f, 0.0f, 0.0f, 8.0f, 4.0f), 8, 6);
    const MinimapStyle style{kOutside, kGround};
    const MinimapImage half = picture(2, 1, {{0, 0, 0, 0}, {0, 0, 0, 128}});
    const std::vector<MinimapLayer> layers{{&half, areaXZ(0.0f, 0.0f, 0.0f, 4.0f, 4.0f)}};
    const std::vector<MinimapDot> dots{{{0.5f, 0.0f, 1.5f}, kYellow, 2}, {{4.5f, 0.0f, 1.5f}, kRed, 0}, {{6.5f, 0.0f, 2.5f}, kBlue, 1}};
    const std::vector<MinimapOutline> outlines{{{{3.5f, 0.0f, 0.5f}, {7.5f, 0.0f, 0.5f}, {7.5f, 0.0f, 3.5f}, {3.5f, 0.0f, 3.5f}}, kWhite}};
    MinimapImage image;
    MinimapBuilder::Compose(mapping, style, layers, dots, outlines, image);
    const std::vector<std::string> expected{
        "########",
        "yyywwwww",
        "yyywrbbw",
        "yyywgbbw",
        "yyhwwwww",
        "########",
    };
    CHECK_EQ(differences(image, expected), 0u);
    // The control: one pixel changed is one difference.
    if (image.rgba.size() == 8u * 6u * 4u) image.rgba[(2 * 8 + 4) * 4 + 1] ^= 1u;
    CHECK_EQ(differences(image, expected), 1u);

    // Nothing but the map: no layer, dot or outline.
    MinimapBuilder::Compose(mapping, style, {}, {}, {}, image);
    CHECK_EQ(differences(image, {"########", "gggggggg", "gggggggg", "gggggggg", "gggggggg", "########"}), 0u);

    // The dots are drawn in the order given: the later one wins.
    MinimapBuilder::Compose(mapping, style, {}, {{{5.5f, 0.0f, 1.5f}, kRed, 0}, {{6.5f, 0.0f, 2.5f}, kBlue, 1}}, {}, image);
    CHECK(image.At(5, 2) == kBlue);
    MinimapBuilder::Compose(mapping, style, {}, {{{6.5f, 0.0f, 2.5f}, kBlue, 1}, {{5.5f, 0.0f, 1.5f}, kRed, 0}}, {}, image);
    CHECK(image.At(5, 2) == kRed);
}

void testSeeThroughColours() {
    const MinimapMapping mapping(areaXZ(0.0f, 0.0f, 0.0f, 8.0f, 4.0f), 8, 6);
    MinimapImage image;
    // Every pixel of a see-through outline once, corners included.
    MinimapBuilder::Compose(mapping, {kOutside, kGround}, {}, {}, {{{{0.5f, 0.0f, 0.5f}, {7.5f, 0.0f, 0.5f}, {7.5f, 0.0f, 3.5f}, {0.5f, 0.0f, 3.5f}}, {255, 255, 255, 128}}}, image);
    const MinimapColour once{178, 228, 148, 255};
    CHECK(image.At(0, 1) == once && image.At(7, 1) == once && image.At(7, 4) == once && image.At(0, 4) == once);
    CHECK(image.At(3, 1) == once && image.At(7, 2) == once);
    CHECK(image.At(3, 2) == kGround);
    // Two points are one line, not the same line twice.
    MinimapBuilder::Compose(mapping, {kOutside, kGround}, {}, {}, {{{{0.5f, 0.0f, 0.5f}, {7.5f, 0.0f, 0.5f}}, {255, 255, 255, 128}}}, image);
    CHECK(image.At(3, 1) == once);
    // One point draws nothing.
    MinimapBuilder::Compose(mapping, {kOutside, kGround}, {}, {}, {{{{3.5f, 0.0f, 0.5f}}, kWhite}}, image);
    CHECK(image.At(3, 1) == kGround);
    // A see-through ground over a clear letterbox keeps its colour and its alpha.
    MinimapBuilder::Compose(mapping, {{0, 0, 0, 0}, {10, 20, 30, 128}}, {}, {}, {}, image);
    CHECK(image.At(0, 0) == (MinimapColour{0, 0, 0, 0}));
    CHECK(image.At(0, 1) == (MinimapColour{10, 20, 30, 128}));
}

void testWhatStaysOffTheMap() {
    const MinimapMapping mapping(areaXZ(0.0f, 0.0f, 0.0f, 8.0f, 4.0f), 8, 6);
    const MinimapStyle style{kOutside, kGround};
    const std::vector<std::string> empty{"########", "gggggggg", "gggggggg", "gggggggg", "gggggggg", "########"};
    const float nan = std::numeric_limits<float>::quiet_NaN();
    MinimapImage image;
    // An outline a billion units across: only the edges that cross the map, only on it.
    MinimapBuilder::Compose(mapping, style, {}, {}, {{{{-1e9f, 0.0f, 2.0f}, {1e9f, 0.0f, 2.0f}}, kWhite}}, image);
    CHECK_EQ(differences(image, {"########", "gggggggg", "gggggggg", "wwwwwwww", "gggggggg", "########"}), 0u);
    MinimapBuilder::Compose(mapping, style, {}, {}, {{{{-1e9f, 0.0f, -1e9f}, {1e9f, 0.0f, -1e9f}, {1e9f, 0.0f, 1e9f}, {-1e9f, 0.0f, 1e9f}}, kWhite}}, image);
    CHECK_EQ(differences(image, empty), 0u);
    MinimapBuilder::Compose(mapping, style, {}, {}, {{{{2.0f, 0.0f, -9.0f}, {2.0f, 0.0f, 9.0f}}, kWhite}}, image);
    CHECK_EQ(differences(image, {"########", "ggwggggg", "ggwggggg", "ggwggggg", "ggwggggg", "########"}), 0u);
    // A point that is not a number takes its two edges with it, and nothing else.
    MinimapBuilder::Compose(mapping, style, {}, {}, {{{{0.5f, 0.0f, 0.5f}, {nan, 0.0f, 0.5f}, {7.5f, 0.0f, 3.5f}}, kWhite}}, image);
    CHECK(image.At(7, 4) == kWhite && image.At(0, 1) == kWhite);
    // Dots far off the map, or nowhere, paint nothing.
    MinimapBuilder::Compose(mapping, style, {}, {{{1e30f, 0.0f, 1.0f}, kRed, 2}, {{nan, 0.0f, 1.0f}, kRed, 2}, {{4.0f, 0.0f, -40.0f}, kRed, 2}, {{-3.5f, 0.0f, 1.5f}, kRed, 2}}, {},
                            image);
    CHECK_EQ(differences(image, empty), 0u);
    // A unit standing on the map's far edge is on the map: its dot is on the last pixel, not one past it.
    MinimapBuilder::Compose(mapping, style, {}, {{{8.0f, 0.0f, 4.0f}, kRed, 0}}, {}, image);
    CHECK(image.At(7, 4) == kRed);
    CHECK(image.At(7, 5) == kOutside);
    // A dot just off the map reaches onto it with its radius.
    MinimapBuilder::Compose(mapping, style, {}, {{{-1.5f, 0.0f, 1.5f}, kRed, 2}}, {}, image);
    CHECK(image.At(0, 2) == kRed);
    CHECK(image.At(1, 2) == kGround);
    // A mapping that is not one gives no picture.
    MinimapBuilder::Compose(MinimapMapping(), style, {}, {}, {}, image);
    CHECK(image.width == 0 && image.height == 0 && image.rgba.empty());
}

void testLayersAreSampledWhereTheyLie() {
    const MinimapMapping mapping(areaXZ(0.0f, 0.0f, 0.0f, 8.0f, 4.0f), 8, 6);
    const MinimapStyle style{kOutside, kGround};
    const MinimapImage red = picture(1, 1, {kRed});
    MinimapImage image;
    MinimapBuilder::Compose(mapping, style, {{&red, areaXZ(2.0f, 0.0f, 1.0f, 2.0f, 2.0f)}}, {}, {}, image);
    CHECK_EQ(differences(image, {"########", "gggggggg", "ggrrgggg", "ggrrgggg", "gggggggg", "########"}), 0u);
    // A layer larger than the map is cut to it.
    MinimapBuilder::Compose(mapping, style, {{&red, areaXZ(-100.0f, 0.0f, -100.0f, 200.0f, 200.0f)}}, {}, {}, image);
    CHECK_EQ(differences(image, {"########", "rrrrrrrr", "rrrrrrrr", "rrrrrrrr", "rrrrrrrr", "########"}), 0u);
    // Two layers: the second over the first.
    const MinimapImage blue = picture(1, 1, {kBlue});
    MinimapBuilder::Compose(mapping, style, {{&red, areaXZ(0.0f, 0.0f, 0.0f, 8.0f, 4.0f)}, {&blue, areaXZ(0.0f, 0.0f, 0.0f, 4.0f, 4.0f)}}, {}, {}, image);
    CHECK_EQ(differences(image, {"########", "bbbbrrrr", "bbbbrrrr", "bbbbrrrr", "bbbbrrrr", "########"}), 0u);
    // A layer that is not one is left out: none, a size that does not match its bytes, another plane, an area that is not usable.
    MinimapImage torn = red;
    torn.width = 2;
    MinimapBuilder::Compose(mapping, style,
                            {{nullptr, areaXZ(0, 0, 0, 8, 4)}, {&torn, areaXZ(0, 0, 0, 8, 4)}, {&red, areaXY(0, 0, 0, 8, 4)}, {&red, areaXZ(0, 0, 0, 0, 4)}}, {}, {}, image);
    CHECK_EQ(differences(image, {"########", "gggggggg", "gggggggg", "gggggggg", "gggggggg", "########"}), 0u);
    // XY: up is the greatest y.
    const MinimapMapping xy(areaXY(0.0f, 4.0f, 0.0f, 4.0f, 4.0f), 4, 4);
    MinimapBuilder::Compose(xy, style, {{&red, areaXY(2.0f, 2.0f, 0.0f, 2.0f, 2.0f)}}, {{{0.5f, 3.5f, 0.0f}, kBlue, 0}}, {}, image);
    CHECK_EQ(differences(image, {"bggg", "gggg", "ggrr", "ggrr"}), 0u);
}

void runTests() {
    testTheAreaOfAGrid();
    testTheCornersAndWhichWayIsUp();
    testALetterboxAndOffTheMap();
    testEveryPixelRoundTrips();
    testAMappingThatIsNotOne();
    testAClickOnTheShownPicture();
    testAPictureWrittenByHand();
    testSeeThroughColours();
    testWhatStaysOffTheMap();
    testLayersAreSampledWhereTheyLie();
}

} // namespace

TEST_MAIN("test_minimap", 87)

// THE MINIMAP (HS13: core/Minimap.hpp, core/MinimapScene.hpp). No window and no device.
//
// The mapping and the picker against corners and round trips worked by hand; the composer against pictures written by hand; the terrain colouring against the heights a
// pick reads; the scene functions against what the UI, the pick and the camera say on their own.

#include "TestHarness.hpp"

#include "HeightmapTestFiles.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/Minimap.hpp"
#include "core/MinimapScene.hpp"
#include "core/Raycast.hpp"
#include "core/SpatialIndex.hpp"
#include "core/StateHash.hpp"
#include "core/StrategyCamera.hpp"
#include "core/TerrainPick.hpp"
#include "core/UICanvas.hpp"
#include "core/UIInput.hpp"
#include "core/VisionSystem.hpp"

#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;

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
    CHECK_NEAR(static_cast<float>(mapping.Scale()), 10.0f);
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
    CHECK_NEAR(static_cast<float>(mapping.Scale()), 8.0f);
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

// ---- The terrain's colours and the bake ----

MinimapTerrainStyle grey(int32_t relief) {
    MinimapTerrainStyle style;
    style.bands = {{0, {100, 100, 100, 255}}};
    style.reliefPercent = relief;
    style.none = {7, 8, 9, 255};
    return style;
}

// Every pixel of a w x h ramp: height = (ax x + ay y) * 1000 mm, one unit apart.
MinimapImage ramp(int ax, int ay, const MinimapTerrainStyle& style, uint32_t w = 5, uint32_t h = 4) {
    std::vector<int32_t> mm;
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) mm.push_back((ax * static_cast<int>(x) + ay * static_cast<int>(y)) * 1000);
    }
    MinimapImage out;
    MinimapBuilder::ColourHeights(mm, std::vector<uint8_t>(mm.size(), 1), w, h, {1.0f, 1.0f}, style, out);
    return out;
}

bool allGrey(const MinimapImage& image, uint8_t level) {
    if (image.rgba.empty()) return false;
    for (size_t i = 0; i < image.rgba.size(); i += 4) {
        if (image.rgba[i] != level || image.rgba[i + 1] != level || image.rgba[i + 2] != level || image.rgba[i + 3] != 255) return false;
    }
    return true;
}

void testASlopeIsShaded() {
    CHECK(allGrey(ramp(0, 0, grey(10)), 100));
    // Rising toward the bottom right is brighter and falling darker, the same everywhere on a straight ramp.
    CHECK(allGrey(ramp(1, 1, grey(10)), 120));
    CHECK(allGrey(ramp(-1, -1, grey(10)), 80));
    CHECK(allGrey(ramp(1, 0, grey(10)), 110));
    CHECK(allGrey(ramp(0, 1, grey(10)), 110));
    // Rising toward the top right: one slope up, one down.
    CHECK(allGrey(ramp(1, -1, grey(10)), 100));
    // The shading stops at half either way.
    CHECK(allGrey(ramp(50, 50, grey(10)), 150));
    CHECK(allGrey(ramp(-50, -50, grey(10)), 50));
    // The control: no relief, no shading.
    CHECK(allGrey(ramp(1, 1, grey(0)), 100));
}

void testTheBandsAndWhereThereIsNoGround() {
    MinimapTerrainStyle style;
    style.bands = {{0, {0, 0, 0, 255}}, {10000, {200, 100, 50, 255}}};
    style.reliefPercent = 0;
    MinimapImage out;
    MinimapBuilder::ColourHeights({0, 2500, 5000, 10000, 20000, -5000}, std::vector<uint8_t>(6, 1), 6, 1, {1.0f, 1.0f}, style, out);
    CHECK(out.At(0, 0) == (MinimapColour{0, 0, 0, 255}));
    CHECK(out.At(1, 0) == (MinimapColour{50, 25, 13, 255}));
    CHECK(out.At(2, 0) == (MinimapColour{100, 50, 25, 255}));
    CHECK(out.At(3, 0) == (MinimapColour{200, 100, 50, 255}));
    CHECK(out.At(4, 0) == (MinimapColour{200, 100, 50, 255}));
    CHECK(out.At(5, 0) == (MinimapColour{0, 0, 0, 255}));

    // A pixel with no ground takes the none colour, and its neighbour's slope is read from the other side.
    const MinimapTerrainStyle shaded = grey(10);
    MinimapBuilder::ColourHeights({0, 1000, 999999}, {1, 1, 0}, 3, 1, {1.0f, 1.0f}, shaded, out);
    CHECK(out.At(0, 0) == (MinimapColour{110, 110, 110, 255}));
    CHECK(out.At(1, 0) == (MinimapColour{110, 110, 110, 255}));
    CHECK(out.At(2, 0) == shaded.none);
    // A wider spacing is a gentler slope.
    MinimapBuilder::ColourHeights({0, 1000}, {1, 1}, 2, 1, {2.0f, 1.0f}, shaded, out);
    CHECK(out.At(0, 0) == (MinimapColour{105, 105, 105, 255}));
    // No bands, no colour of its own.
    MinimapTerrainStyle none = grey(10);
    none.bands.clear();
    MinimapBuilder::ColourHeights({0, 1000}, {1, 1}, 2, 1, {1.0f, 1.0f}, none, out);
    CHECK(out.At(0, 0) == none.none && out.At(1, 0) == none.none);
    // Refused.
    MinimapBuilder::ColourHeights({0, 1000}, {1, 1}, 3, 1, {1.0f, 1.0f}, shaded, out);
    CHECK(out.rgba.empty() && out.width == 0);
    MinimapBuilder::ColourHeights({0, 1000}, {1}, 2, 1, {1.0f, 1.0f}, shaded, out);
    CHECK(out.rgba.empty());
    MinimapBuilder::ColourHeights({0, 1000}, {1, 1}, 2, 1, {0.0f, 1.0f}, shaded, out);
    CHECK(out.rgba.empty());
    MinimapBuilder::ColourHeights({}, {}, 0, 0, {1.0f, 1.0f}, shaded, out);
    CHECK(out.rgba.empty());
    CHECK(!MinimapTerrainStyle::Default().bands.empty());
}

fs::path scratchFolder() {
    const fs::path folder = fs::temp_directory_path() / "supersonic_minimap_test";
    std::error_code error;
    fs::create_directories(folder, error);
    return folder;
}

// 8 x 8 integer heights read at a height scale of 65535, so sample n is n units high; its vertices run from -4 to 3 on x and z.
std::string rawTerrain() {
    std::vector<uint16_t> samples;
    for (uint32_t z = 0; z < 8; ++z) {
        for (uint32_t x = 0; x < 8; ++x) samples.push_back(static_cast<uint16_t>((x * x + 3 * z) % 13 + z));
    }
    const fs::path file = scratchFolder() / "minimap.r16";
    CHECK(heightmapfiles::writeBytes(file, heightmapfiles::rawBytes16(samples)));
    return file.generic_string();
}

entt::entity addTerrain(entt::registry& registry, const std::string& path, const glm::vec3& position = glm::vec3(0.0f)) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    auto& terrain = registry.emplace<HeightfieldColliderComponent>(entity);
    terrain.sourcePath = path;
    terrain.width = 8;
    terrain.depth = 8;
    terrain.heightScale = 65535.0f;
    EntityIds::Assign(registry, entity);
    return entity;
}

// The picture the bake should make, from the heights TerrainPick reads under each pixel's middle.
MinimapImage expectedBake(entt::registry& registry, const MinimapArea& area, uint32_t w, uint32_t h, const MinimapTerrainStyle& style, uint32_t& covered) {
    std::vector<int32_t> mm(w * h, 0);
    std::vector<uint8_t> on(w * h, 0);
    covered = 0;
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const float wx = area.origin.x + (static_cast<float>(x) + 0.5f) * area.extent.x / static_cast<float>(w);
            const float wz = area.origin.z + (static_cast<float>(y) + 0.5f) * area.extent.y / static_cast<float>(h);
            const std::optional<float> height = TerrainPick::HeightUnder(registry, wx, wz);
            if (!height) continue;
            mm[y * w + x] = static_cast<int32_t>(std::floor(static_cast<double>(*height) * 1000.0 + 0.5));
            on[y * w + x] = 1;
            ++covered;
        }
    }
    MinimapImage out;
    MinimapBuilder::ColourHeights(mm, on, w, h, {area.extent.x / static_cast<float>(w), area.extent.y / static_cast<float>(h)}, style, out);
    return out;
}

void testTheTerrainIsBaked() {
    const std::string path = rawTerrain();
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity low = addTerrain(registry, path);
    // Past the terrain's east and south edges, with pixels twice as tall as wide.
    const MinimapArea area = areaXZ(-4.0f, 0.0f, -4.0f, 10.0f, 8.0f);
    const MinimapTerrainStyle style = MinimapTerrainStyle::Default();
    MinimapImage out;
    CHECK(MinimapScene::BakeTerrain(registry, area, 20, 8, style, out));
    uint32_t covered = 0;
    MinimapImage expected = expectedBake(registry, area, 20, 8, style, covered);
    CHECK(covered > 60 && covered < 160);
    CHECK(out.width == 20 && out.height == 8 && out.rgba == expected.rgba);
    CHECK(out.At(19, 7) == style.none);
    CHECK(out.At(0, 0) != out.At(5, 3));
    const std::vector<uint8_t> alone = out.rgba;

    // A second terrain above part of the first: the highest wins, as HeightUnder says.
    const entt::entity high = addTerrain(registry, path, {3.0f, 6.0f, 1.0f});
    CHECK(MinimapScene::BakeTerrain(registry, area, 20, 8, style, out));
    expected = expectedBake(registry, area, 20, 8, style, covered);
    CHECK(out.rgba == expected.rgba);
    CHECK(out.rgba != alone);
    registry.destroy(high);

    // What is not ground is not baked; the control is the same terrain as it was, baked again afterwards.
    const auto nothing = [&]() {
        MinimapImage image;
        if (!MinimapScene::BakeTerrain(registry, area, 20, 8, style, image) || image.rgba.size() != 20u * 8u * 4u) return false;
        for (size_t i = 0; i < image.rgba.size(); i += 4) {
            if (MinimapColour{image.rgba[i], image.rgba[i + 1], image.rgba[i + 2], image.rgba[i + 3]} != style.none) return false;
        }
        return true;
    };
    registry.get<HeightfieldColliderComponent>(low).isTrigger = true;
    CHECK(nothing());
    registry.get<HeightfieldColliderComponent>(low).isTrigger = false;
    Activation::SetActive(registry, low, false);
    CHECK(nothing());
    Activation::SetActive(registry, low, true);
    registry.emplace<BoxColliderComponent>(low);
    CHECK(nothing());
    registry.remove<BoxColliderComponent>(low);
    registry.get<TransformComponent>(low).rotation.x = 0.3f;
    CHECK(nothing());
    registry.get<TransformComponent>(low).rotation.x = 0.0f;
    CHECK(MinimapScene::BakeTerrain(registry, area, 20, 8, style, out));
    CHECK(out.rgba == alone);
    CHECK(MinimapScene::BakeTerrain(registry, area, 20, 8, style, out, ~registry.get<HeightfieldColliderComponent>(low).layer));
    CHECK(out.At(0, 0) == style.none);

    // Refused.
    CHECK(!MinimapScene::BakeTerrain(registry, areaXY(0, 0, 0, 8, 8), 8, 8, style, out));
    CHECK(out.rgba.empty());
    CHECK(!MinimapScene::BakeTerrain(registry, area, 0, 8, style, out));
    CHECK(!MinimapScene::BakeTerrain(registry, area, 8, MinimapMapping::kMaxSide + 1, style, out));
    CHECK(!MinimapScene::BakeTerrain(registry, areaXZ(0, 0, 0, 0, 8), 8, 8, style, out));
}

// ---- What is read from the world ----

entt::entity unitAt(entt::registry& registry, const glm::vec3& position, uint32_t team, float range = 0.0f) {
    const entt::entity e = registry.create();
    registry.emplace<TransformComponent>(e).position = position;
    registry.emplace<VisionComponent>(e, VisionComponent{team, range, 1.7f});
    EntityIds::Assign(registry, e);
    return e;
}

SpatialIndex indexOf(entt::registry& registry, const std::vector<entt::entity>& entities) {
    SpatialIndex index;
    SpatialGrid::Config config;
    config.bounds.origin = {-32.0f, 0.0f, -32.0f};
    config.bounds.cellSize = 1.0f;
    config.width = 64;
    config.height = 64;
    CHECK(index.Configure(config));
    index.Rebuild(registry, entities, [](entt::entity) { return std::optional<SpatialShape>{SpatialShape{}}; });
    return index;
}

// The dots as words: colour initial and radius at x.
#define CHECK_DOTS(got, want)                                  \
    do {                                                      \
        const std::string dotsGot = (got);                    \
        CHECK_MSG(dotsGot == (want), "the dots: " + dotsGot); \
    } while (false)
std::string dotsOf(const SpatialIndex& index, const entt::registry& registry, std::optional<uint32_t> viewTeam) {
    std::vector<MinimapDot> dots;
    MinimapScene::UnitDots(index, registry, [](const entt::registry& r, entt::entity e) -> std::optional<MinimapScene::MinimapMark> {
        if (!r.all_of<VisionComponent>(e)) return MinimapScene::MinimapMark{kWhite, 3};   // a building
        const uint32_t team = r.get<VisionComponent>(e).team;
        if (team == 9) return std::nullopt;                                                // not on the map
        return MinimapScene::MinimapMark{team == 0 ? kBlue : kRed, 1};
    }, viewTeam, dots);
    std::string words;
    for (const MinimapDot& dot : dots) {
        words += dot.colour == kBlue ? 'b' : dot.colour == kRed ? 'r' : 'w';
        words += std::to_string(dot.radius);
        words += '@';
        words += std::to_string(static_cast<int>(std::lround(dot.position.x)));
        words += ' ';
    }
    return words;
}

VisionConfig visionOver16(uint32_t teams = 2) {
    VisionConfig config;
    config.bounds.origin = {-8.0f, 0.0f, -8.0f};
    config.bounds.cellSize = 1.0f;
    config.width = 16;
    config.height = 16;
    config.teams = teams;
    config.period = 1;
    return config;
}

void testTheUnitDots() {
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(VisionSystem::Configure(registry, visionOver16()));
    const entt::entity mine = unitAt(registry, {-6.0f, 0.0f, -6.0f}, 0, 4.0f);
    const entt::entity near = unitAt(registry, {-4.0f, 0.0f, -6.0f}, 1);
    const entt::entity far = unitAt(registry, {6.0f, 0.0f, 6.0f}, 1);
    const entt::entity building = registry.create();
    registry.emplace<TransformComponent>(building).position = {5.0f, 0.0f, 5.0f};
    EntityIds::Assign(registry, building);
    const entt::entity off = unitAt(registry, {1.0f, 0.0f, 1.0f}, 9);
    VisionSystem::Update(registry);
    CHECK(VisionSystem::Sees(registry, 0, near));
    CHECK(!VisionSystem::Sees(registry, 0, far));

    const SpatialIndex index = indexOf(registry, {mine, near, far, building, off});
    CHECK_DOTS(dotsOf(index, registry, std::nullopt), "w3@5 b1@-6 r1@-4 r1@6 ");
    // Team 0 sees its own, the near one and every building; not the far one.
    CHECK_DOTS(dotsOf(index, registry, 0u), "w3@5 b1@-6 r1@-4 ");
    // Team 1 sees only its own units: team 0 has no eyes on it.
    CHECK_DOTS(dotsOf(index, registry, 1u), "w3@5 r1@-4 r1@6 ");
    // A spectator sees everything.
    CHECK_DOTS(dotsOf(index, registry, 7u), "w3@5 b1@-6 r1@-4 r1@6 ");
    // Whatever order the index was filled in.
    CHECK_DOTS(dotsOf(indexOf(registry, {off, building, far, near, mine}), registry, std::nullopt), "w3@5 b1@-6 r1@-4 r1@6 ");

    // Something mounted on an unseen unit goes with it.
    registry.emplace<HierarchyComponent>(building).parent = far;
    CHECK_DOTS(dotsOf(index, registry, 0u), "b1@-6 r1@-4 ");
    registry.remove<HierarchyComponent>(building);
    // Switched off or destroyed since the index was built.
    Activation::SetActive(registry, near, false);
    CHECK_DOTS(dotsOf(index, registry, std::nullopt), "w3@5 b1@-6 r1@6 ");
    Activation::SetActive(registry, near, true);
    registry.destroy(far);
    CHECK_DOTS(dotsOf(index, registry, std::nullopt), "w3@5 b1@-6 r1@-4 ");
    // Appends.
    std::vector<MinimapDot> dots(2);
    MinimapScene::UnitDots(index, registry, [](const entt::registry&, entt::entity) { return std::optional<MinimapScene::MinimapMark>{MinimapScene::MinimapMark{}}; },
                           std::nullopt, dots);
    CHECK_EQ(dots.size(), size_t{6});
}

void testTheFogLayer() {
    entt::registry registry;
    EntityIds::Attach(registry);
    MinimapImage fog;
    MinimapArea area;
    const FogColours colours;
    CHECK(!MinimapScene::FogLayer(registry, 0, colours, false, fog, area));
    CHECK(VisionSystem::Configure(registry, visionOver16()));
    const entt::entity eye = unitAt(registry, {-4.0f, 0.0f, -4.0f}, 0, 3.0f);
    VisionSystem::Update(registry);
    CHECK(MinimapScene::FogLayer(registry, 0, colours, false, fog, area));
    CHECK(fog.width == 16 && fog.height == 16);
    CHECK(area.plane == NavBounds::Plane::XZ && near3(area.origin, -8.0f, 0.0f, -8.0f) && near2(glm::dvec2(area.extent), 16.0, 16.0));
    // Over a map of the same area, at one pixel a cell: the unit's cell shows the ground, the far corner is black.
    const MinimapMapping mapping(area, 16, 16);
    MinimapImage out;
    MinimapBuilder::Compose(mapping, {kOutside, kGround}, {{&fog, area}}, {}, {}, out);
    CHECK(out.At(4, 4) == kGround);
    CHECK(out.At(15, 15) == (MinimapColour{0, 0, 0, 255}));
    // Where it has been and no longer is: darker, not black.
    registry.get<TransformComponent>(eye).position = {4.0f, 0.0f, 4.0f};
    VisionSystem::Update(registry);
    CHECK(MinimapScene::FogLayer(registry, 0, colours, false, fog, area));
    MinimapBuilder::Compose(mapping, {kOutside, kGround}, {{&fog, area}}, {}, {}, out);
    CHECK(out.At(12, 12) == kGround);
    CHECK(out.At(4, 4).at(1) < kGround[1] && out.At(4, 4).at(1) > 0);
    // Another team sees another map.
    MinimapImage other;
    CHECK(MinimapScene::FogLayer(registry, 1, colours, false, other, area));
    CHECK(other.rgba != fog.rgba);
    CHECK(MinimapScene::FogLayer(registry, 0, colours, true, other, area));
    CHECK(other.width == 32 && other.height == 32);
    CHECK(!MinimapScene::FogLayer(registry, 2, colours, false, other, area));
}

CameraComponent downward(float height) {
    CameraComponent camera;
    camera.position = {0.0f, height, 0.0f};
    camera.front = {0.0f, -1.0f, 0.0f};
    camera.up = {0.0f, 0.0f, -1.0f};
    camera.right = {1.0f, 0.0f, 0.0f};
    camera.fov = 90.0f;
    camera.farPlane = 1000.0f;
    return camera;
}

bool quad(const std::vector<glm::vec3>& points, std::initializer_list<glm::vec3> expected) {
    if (points.size() != expected.size()) return false;
    size_t i = 0;
    for (const glm::vec3& e : expected) {
        if (glm::length(points[i++] - e) > 0.02f) return false;
    }
    return true;
}

void testTheCameraOutline() {
    const MinimapArea area = areaXZ(-32.0f, 0.0f, -32.0f, 64.0f, 64.0f);
    std::vector<glm::vec3> points;
    // Straight down from ten up with a 90 degree lens in a view twice as wide as tall: 20 either way across, 10 up and down the screen.
    CHECK(MinimapScene::CameraOnGround(downward(10.0f), {200.0f, 100.0f}, area, 0.0f, 500.0f, points));
    CHECK(quad(points, {{-20.0f, 0.0f, -10.0f}, {20.0f, 0.0f, -10.0f}, {20.0f, 0.0f, 10.0f}, {-20.0f, 0.0f, 10.0f}}));
    CHECK(MinimapScene::CameraOnGround(downward(10.0f), {200.0f, 100.0f}, area, 4.0f, 500.0f, points));
    CHECK(quad(points, {{-12.0f, 4.0f, -6.0f}, {12.0f, 4.0f, -6.0f}, {12.0f, 4.0f, 6.0f}, {-12.0f, 4.0f, 6.0f}}));
    CameraComponent ortho = downward(10.0f);
    ortho.projection = CameraComponent::Projection::Orthographic;
    ortho.orthoHeight = 10.0f;
    CHECK(MinimapScene::CameraOnGround(ortho, {200.0f, 100.0f}, area, 0.0f, 500.0f, points));
    CHECK(quad(points, {{-10.0f, 0.0f, -5.0f}, {10.0f, 0.0f, -5.0f}, {10.0f, 0.0f, 5.0f}, {-10.0f, 0.0f, 5.0f}}));

    // Level with the horizon: the upper corners see sky and are put maxDistance along their rays (2, 1, -1)/sqrt(6), the lower ones meet the ground.
    CameraComponent level = downward(10.0f);
    level.front = {0.0f, 0.0f, -1.0f};
    level.up = {0.0f, 1.0f, 0.0f};
    CHECK(MinimapScene::CameraOnGround(level, {200.0f, 100.0f}, area, 0.0f, 100.0f, points));
    const float along = 100.0f / std::sqrt(6.0f);
    CHECK(quad(points, {{-2.0f * along, 0.0f, -along}, {2.0f * along, 0.0f, -along}, {20.0f, 0.0f, -10.0f}, {-20.0f, 0.0f, -10.0f}}));
    // Cut nearer than the ground is: every corner along its ray.
    CHECK(MinimapScene::CameraOnGround(level, {200.0f, 100.0f}, area, 0.0f, 10.0f, points));
    const float ten = 10.0f / std::sqrt(6.0f);
    CHECK(quad(points, {{-2.0f * ten, 0.0f, -ten}, {2.0f * ten, 0.0f, -ten}, {2.0f * ten, 0.0f, -ten}, {-2.0f * ten, 0.0f, -ten}}));
    // Below the plane, looking down: nothing of it is met from above.
    CHECK(MinimapScene::CameraOnGround(downward(-5.0f), {200.0f, 100.0f}, area, 0.0f, 100.0f, points));
    CHECK(points.size() == 4 && glm::length(glm::vec3(points[0].x, 0.0f, points[0].z)) > 50.0f);

    // XY: a 2D game's orthographic camera looking down -z.
    CameraComponent flat;
    flat.position = {3.0f, 2.0f, 10.0f};
    flat.projection = CameraComponent::Projection::Orthographic;
    flat.orthoHeight = 10.0f;
    CHECK(MinimapScene::CameraOnGround(flat, {200.0f, 100.0f}, areaXY(0.0f, 0.0f, 0.0f, 32.0f, 32.0f), 0.0f, 100.0f, points));
    CHECK(quad(points, {{-7.0f, 7.0f, 0.0f}, {13.0f, 7.0f, 0.0f}, {13.0f, -3.0f, 0.0f}, {-7.0f, -3.0f, 0.0f}}));

    CHECK(!MinimapScene::CameraOnGround(downward(10.0f), {0.0f, 100.0f}, area, 0.0f, 100.0f, points));
    CHECK(points.empty());
    CHECK(!MinimapScene::CameraOnGround(downward(10.0f), {200.0f, 100.0f}, area, 0.0f, 0.0f, points));
    CHECK(!MinimapScene::CameraOnGround(downward(10.0f), {200.0f, 100.0f}, area, 0.0f, std::numeric_limits<float>::infinity(), points));
}

void testTheCameraOutlineOnTerrain() {
    // A flat terrain two units up under the camera.
    std::vector<uint16_t> samples(64 * 64, 2);
    const fs::path file = scratchFolder() / "flat.r16";
    CHECK(heightmapfiles::writeBytes(file, heightmapfiles::rawBytes16(samples)));
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity ground = registry.create();
    registry.emplace<TransformComponent>(ground);
    auto& terrain = registry.emplace<HeightfieldColliderComponent>(ground);
    terrain.sourcePath = file.generic_string();
    terrain.width = 64;
    terrain.depth = 64;
    terrain.heightScale = 65535.0f;
    std::vector<glm::vec3> points;
    CHECK(MinimapScene::CameraOnTerrain(registry, downward(10.0f), {200.0f, 100.0f}, 0.0f, 500.0f, points));
    CHECK(quad(points, {{-16.0f, 2.0f, -8.0f}, {16.0f, 2.0f, -8.0f}, {16.0f, 2.0f, 8.0f}, {-16.0f, 2.0f, 8.0f}}));
    // Without the terrain, the plane.
    registry.destroy(ground);
    CHECK(MinimapScene::CameraOnTerrain(registry, downward(10.0f), {200.0f, 100.0f}, 0.0f, 500.0f, points));
    CHECK(quad(points, {{-20.0f, 0.0f, -10.0f}, {20.0f, 0.0f, -10.0f}, {20.0f, 0.0f, 10.0f}, {-20.0f, 0.0f, 10.0f}}));
}

void testAClickMovesTheCameraThere() {
    const MinimapArea area = areaXZ(-32.0f, 0.0f, -32.0f, 64.0f, 64.0f);
    const MinimapMapping mapping(area, 128, 128);
    const UIRect shown{{1000.0f, 600.0f}, {1256.0f, 856.0f}};
    entt::registry registry;
    StrategyCameraSettings settings;
    for (const glm::vec2 click : {glm::vec2(1037.0f, 615.0f), glm::vec2(1200.0f, 801.0f), glm::vec2(1128.0f, 728.0f)}) {
        const auto picked = MinimapScene::PickPoint(registry, mapping, shown, {0.0f, 0.0f}, {1.0f, 1.0f}, click);
        CHECK(picked.has_value());
        if (!picked) continue;
        StrategyCameraState state;
        StrategyCamera::Place(state, settings, {0.0f, 0.0f, 0.0f}, -90.0f, -55.0f, 20.0f);
        CHECK(StrategyCamera::Focus(state, settings, *picked, true));
        const CameraComponent camera = StrategyCamera::Apply(CameraComponent{}, state, settings, false);
        const auto seen = TerrainPick::GroundPoint(registry, Raycast::ScreenPointToRay({960.0f, 540.0f}, {1920.0f, 1080.0f}, camera), 0.0f);
        CHECK(seen.has_value());
        if (!seen) continue;
        const auto back = MinimapPicker::WorldToScreen(mapping, shown, {0.0f, 0.0f}, {1.0f, 1.0f}, seen->point);
        CHECK(back && std::fabs(back->x - click.x) < 0.01f && std::fabs(back->y - click.y) < 0.01f);
    }
    // With terrain under the click, its height; off the map, nothing unless clamped.
    std::vector<uint16_t> samples(64 * 64, 3);
    const fs::path file = scratchFolder() / "flat3.r16";
    CHECK(heightmapfiles::writeBytes(file, heightmapfiles::rawBytes16(samples)));
    const entt::entity ground = registry.create();
    registry.emplace<TransformComponent>(ground);
    auto& terrain = registry.emplace<HeightfieldColliderComponent>(ground);
    terrain.sourcePath = file.generic_string();
    terrain.width = 64;
    terrain.depth = 64;
    terrain.heightScale = 65535.0f;
    auto picked = MinimapScene::PickPoint(registry, mapping, shown, {0.0f, 0.0f}, {1.0f, 1.0f}, {1128.0f, 728.0f});
    CHECK(picked && near3(*picked, 0.0f, 3.0f, 0.0f));
    CHECK(!MinimapScene::PickPoint(registry, mapping, shown, {0.0f, 0.0f}, {1.0f, 1.0f}, {900.0f, 728.0f}));
    picked = MinimapScene::PickPoint(registry, mapping, shown, {0.0f, 0.0f}, {1.0f, 1.0f}, {900.0f, 728.0f}, true);
    CHECK(picked && near3(*picked, -32.0f, 3.0f, 0.0f));   // the terrain's west edge
}

void testWhereTheImageIsDrawn() {
    entt::registry registry;
    const entt::entity image = registry.create();
    auto& shown = registry.emplace<UIImageComponent>(image);
    shown.anchor = UIAnchor::BottomRight;
    shown.offset = {24.0f, 16.0f};
    shown.size = {256.0f, 200.0f};
    // A panel beside it, anchored the same, is what the pointer pass hit tests: the two must agree.
    entt::registry panels;
    const entt::entity panel = panels.create();
    auto& blocking = panels.emplace<UIPanelComponent>(panel);
    blocking.anchor = shown.anchor;
    blocking.offset = shown.offset;
    blocking.size = shown.size;
    blocking.blocksGame = true;
    const auto owned = [&](const UIRect& game, const glm::vec2& at) {
        UICanvas::StackedLayout stacked;
        stacked.mirrored = UICanvas::FlowOf(panels).rightToLeft;
        UIInput::ResolvePointerOwner(panels, game, UICanvas::UIPointer{at}, stacked);
        return panels.ctx().get<UIInput::UIPointerOwnership>().owned;
    };
    const auto agrees = [&](const UIRect& game) {
        const std::optional<UIRect> rect = MinimapScene::ImageRect(registry, image, game);
        if (!rect) return false;
        const glm::vec2 mid = (rect->min + rect->max) * 0.5f;
        bool same = owned(game, mid);
        for (const glm::vec2 inside : {glm::vec2(rect->min.x + 0.5f, mid.y), glm::vec2(rect->max.x - 0.5f, mid.y), glm::vec2(mid.x, rect->min.y + 0.5f),
                                       glm::vec2(mid.x, rect->max.y - 0.5f)}) {
            same = same && owned(game, inside);
        }
        for (const glm::vec2 outside : {glm::vec2(rect->min.x - 0.5f, mid.y), glm::vec2(rect->max.x + 0.5f, mid.y), glm::vec2(mid.x, rect->min.y - 0.5f),
                                        glm::vec2(mid.x, rect->max.y + 0.5f)}) {
            same = same && !owned(game, outside);
        }
        return same;
    };
    const UIRect tall{{0.0f, 0.0f}, {1920.0f, 1080.0f}};
    const UIRect small{{100.0f, 50.0f}, {1380.0f, 770.0f}};
    CHECK(agrees(tall));
    CHECK(agrees(small));
    const auto ltr = MinimapScene::ImageRect(registry, image, tall);
    CHECK(ltr && ltr->min.x > 1500.0f);
    UICanvas::UIDirectionSettings rtl;
    rtl.direction = UICanvas::UIDirectionSettings::Direction::RightToLeft;
    registry.ctx().emplace<UICanvas::UIDirectionSettings>(rtl);
    panels.ctx().emplace<UICanvas::UIDirectionSettings>(rtl);
    CHECK(agrees(tall));
    CHECK(agrees(small));
    const auto mirrored = MinimapScene::ImageRect(registry, image, tall);
    CHECK(mirrored && mirrored->max.x < 400.0f);
    registry.ctx().erase<UICanvas::UIDirectionSettings>();
    panels.ctx().erase<UICanvas::UIDirectionSettings>();
    // Filling the width.
    registry.get<UIImageComponent>(image).fillWidth = true;
    panels.get<UIPanelComponent>(panel).fillWidth = true;
    CHECK(agrees(small));
    registry.get<UIImageComponent>(image).fillWidth = false;

    // Not drawn: nothing.
    const auto gone = [&] { return !MinimapScene::ImageRect(registry, image, tall).has_value(); };
    registry.get<UIImageComponent>(image).visible = false;
    CHECK(gone());
    registry.get<UIImageComponent>(image).visible = true;
    Activation::SetActive(registry, image, false);
    CHECK(gone());
    Activation::SetActive(registry, image, true);
    registry.ctx().emplace<UICanvas::UIHudSettings>().visible = false;
    CHECK(gone());
    registry.ctx().erase<UICanvas::UIHudSettings>();
    const entt::entity holder = registry.create();
    registry.emplace<HierarchyComponent>(image).parent = holder;
    CHECK(!gone());
    registry.emplace<UIStackComponent>(holder);
    CHECK(gone());
    registry.remove<UIStackComponent>(holder);
    registry.emplace<UIPanelComponent>(holder);
    CHECK(!gone());
    registry.get<UIPanelComponent>(holder).clipsChildren = true;
    CHECK(gone());
    registry.get<UIPanelComponent>(holder).clipsChildren = false;
    CHECK(!gone());
    CHECK(!MinimapScene::ImageRect(registry, holder, tall));
    CHECK(!MinimapScene::ImageRect(registry, image, UIRect{}));
}

void testNothingMovesTheState() {
    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(VisionSystem::Configure(registry, visionOver16()));
    const entt::entity mine = unitAt(registry, {-4.0f, 0.0f, -4.0f}, 0, 3.0f);
    const entt::entity theirs = unitAt(registry, {4.0f, 0.0f, 4.0f}, 1);
    const std::string path = rawTerrain();
    addTerrain(registry, path);
    VisionSystem::Update(registry);
    const uint64_t before = StateHash::Compute(registry);

    const MinimapArea area = areaXZ(-8.0f, 0.0f, -8.0f, 16.0f, 16.0f);
    const MinimapMapping mapping(area, 64, 64);
    MinimapImage terrain;
    MinimapImage fog;
    MinimapArea fogArea;
    MinimapScene::BakeTerrain(registry, area, 32, 32, MinimapTerrainStyle::Default(), terrain);
    MinimapScene::FogLayer(registry, 0, {}, true, fog, fogArea);
    std::vector<MinimapDot> dots;
    const SpatialIndex index = indexOf(registry, {mine, theirs});
    MinimapScene::UnitDots(index, registry, [](const entt::registry&, entt::entity) { return std::optional<MinimapScene::MinimapMark>{MinimapScene::MinimapMark{}}; }, 0u,
                           dots);
    std::vector<glm::vec3> outline;
    MinimapScene::CameraOnTerrain(registry, downward(10.0f), {200.0f, 100.0f}, 0.0f, 100.0f, outline);
    MinimapImage out;
    MinimapBuilder::Compose(mapping, {}, {{&terrain, area}, {&fog, fogArea}}, dots, {{outline, kWhite}}, out);
    MinimapScene::PickPoint(registry, mapping, {{0.0f, 0.0f}, {64.0f, 64.0f}}, {0.0f, 0.0f}, {1.0f, 1.0f}, {32.0f, 32.0f});
    CHECK(out.width == 64 && !outline.empty() && !dots.empty());
    CHECK_EQ(StateHash::Compute(registry), before);
    // The control: moving a unit does move it.
    registry.get<TransformComponent>(theirs).position.x += 1.0f;
    CHECK(StateHash::Compute(registry) != before);
}

void runTests() {
    const ::test::OwnTempFolder ownTemp("minimap");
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
    testASlopeIsShaded();
    testTheBandsAndWhereThereIsNoGround();
    testTheTerrainIsBaked();
    testTheUnitDots();
    testTheFogLayer();
    testTheCameraOutline();
    testTheCameraOutlineOnTerrain();
    testAClickMovesTheCameraThere();
    testWhereTheImageIsDrawn();
    testNothingMovesTheState();
}

} // namespace

TEST_MAIN("test_minimap", 225)

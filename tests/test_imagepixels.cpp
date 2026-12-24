// Pixels in memory, with no device.
//
// --screenshot-ui reads the swapchain back, and on Windows the swapchain is
// usually B8G8R8A8: written to a PNG as it comes, every red would be blue.
// Nothing looks broken about a picture with its channels swapped until
// somebody compares it with the game - which is the whole use of the capture.
// The copy also leaves whatever alpha the last pass wrote, and a PNG with
// alpha below 255 looks empty in some viewers. So the packing is pinned here,
// channel by channel, where no GPU is needed to see it.

#include "TestHarness.hpp"
#include "core/ImagePixels.hpp"
#include "renderer/ScreenCapture.hpp"

#include <stb_image.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace Supersonic;
using ImagePixels::ChannelOrder;

namespace {

// One pixel of the output, as a string a failure can print.
std::string pixelAt(const std::vector<uint8_t>& rgba, uint32_t width, uint32_t x, uint32_t y) {
    const std::size_t i = (static_cast<std::size_t>(y) * width + x) * 4;
    if (i + 3 >= rgba.size()) return "(out of range)";
    return "(" + std::to_string(rgba[i]) + ", " + std::to_string(rgba[i + 1]) + ", " +
           std::to_string(rgba[i + 2]) + ", " + std::to_string(rgba[i + 3]) + ")";
}

bool pixelIs(const std::vector<uint8_t>& rgba, uint32_t width, uint32_t x, uint32_t y,
             uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    const std::size_t i = (static_cast<std::size_t>(y) * width + x) * 4;
    return i + 3 < rgba.size() && rgba[i] == r && rgba[i + 1] == g && rgba[i + 2] == b &&
           rgba[i + 3] == a;
}

} // namespace

static void testBgraComesOutAsRgba() {
    // Pure red, green and blue as a B8G8R8A8 swapchain stores them.
    const std::vector<uint8_t> bgra = {
        0, 0, 255, 255,   // red
        0, 255, 0, 255,   // green
        255, 0, 0, 255,   // blue
    };
    const auto rgba = ImagePixels::PackOpaqueRgba(bgra.data(), 3, 1, 12, ChannelOrder::Bgra);
    CHECK_EQ(rgba.size(), std::size_t{12});
    CHECK_MSG(pixelIs(rgba, 3, 0, 0, 255, 0, 0, 255), "red stays red: " + pixelAt(rgba, 3, 0, 0));
    CHECK_MSG(pixelIs(rgba, 3, 1, 0, 0, 255, 0, 255), "green stays green: " + pixelAt(rgba, 3, 1, 0));
    CHECK_MSG(pixelIs(rgba, 3, 2, 0, 0, 0, 255, 255), "blue stays blue: " + pixelAt(rgba, 3, 2, 0));
}

static void testRgbaIsCopiedAsItIs() {
    // Every channel distinct, so a swap of any two shows.
    const std::vector<uint8_t> source = {10, 20, 30, 255, 40, 50, 60, 255};
    const auto rgba = ImagePixels::PackOpaqueRgba(source.data(), 2, 1, 8, ChannelOrder::Rgba);
    CHECK_MSG(pixelIs(rgba, 2, 0, 0, 10, 20, 30, 255), "unchanged: " + pixelAt(rgba, 2, 0, 0));
    CHECK_MSG(pixelIs(rgba, 2, 1, 0, 40, 50, 60, 255), "unchanged: " + pixelAt(rgba, 2, 1, 0));

    // And the same bytes read as BGRA swap only the outer two.
    const auto swapped = ImagePixels::PackOpaqueRgba(source.data(), 2, 1, 8, ChannelOrder::Bgra);
    CHECK_MSG(pixelIs(swapped, 2, 0, 0, 30, 20, 10, 255), "red and blue trade places, green stays: " +
                                                           pixelAt(swapped, 2, 0, 0));
}

static void testEveryAlphaComesOutOpaque() {
    // The last pass decides the swapchain's alpha - ImGui blends into it - and
    // a PNG keeps it.
    const std::vector<uint8_t> source = {1, 2, 3, 0, 4, 5, 6, 17, 7, 8, 9, 254};
    for (const ChannelOrder order : {ChannelOrder::Rgba, ChannelOrder::Bgra}) {
        const auto rgba = ImagePixels::PackOpaqueRgba(source.data(), 3, 1, 12, order);
        bool opaque = rgba.size() == 12;
        for (std::size_t i = 3; i < rgba.size(); i += 4) opaque = opaque && rgba[i] == 255;
        CHECK_MSG(opaque, "every alpha is 255, whatever the source said");
    }
}

static void testPaddedRowsArePackedTight() {
    // Two rows of two pixels, each row padded to 12 bytes with junk that must
    // not reach the output - a readback's rows may be pitched wider than the
    // image, and a packer that ignored the pitch would shear the picture.
    const std::vector<uint8_t> source = {
        1, 2, 3, 255,   4, 5, 6, 255,     99, 99, 99, 99,
        7, 8, 9, 255,   10, 11, 12, 255,  99, 99, 99, 99,
    };
    const auto rgba = ImagePixels::PackOpaqueRgba(source.data(), 2, 2, 12, ChannelOrder::Rgba);
    CHECK_EQ(rgba.size(), std::size_t{16});
    CHECK_MSG(pixelIs(rgba, 2, 0, 1, 7, 8, 9, 255),
              "the second row starts at the pitch, not after the first row's pixels: " +
                  pixelAt(rgba, 2, 0, 1));
    CHECK_MSG(pixelIs(rgba, 2, 1, 1, 10, 11, 12, 255), "and ends where it should: " +
                                                         pixelAt(rgba, 2, 1, 1));
    bool noJunk = true;
    for (const uint8_t byte : rgba) noJunk = noJunk && byte != 99;
    CHECK_MSG(noJunk, "and none of the padding came along");
}

static void testNothingToReadGivesNothing() {
    const std::vector<uint8_t> source(16, 7);
    CHECK_MSG(ImagePixels::PackOpaqueRgba(nullptr, 2, 2, 8, ChannelOrder::Rgba).empty(),
              "a null source");
    CHECK_MSG(ImagePixels::PackOpaqueRgba(source.data(), 0, 2, 8, ChannelOrder::Rgba).empty(),
              "a zero width");
    CHECK_MSG(ImagePixels::PackOpaqueRgba(source.data(), 2, 0, 8, ChannelOrder::Rgba).empty(),
              "a zero height");
    CHECK_MSG(ImagePixels::PackOpaqueRgba(source.data(), 2, 2, 7, ChannelOrder::Rgba).empty(),
              "a pitch shorter than a row, which would read rows into each other");
}

// --- FixAlphaBorder: Godot's process/fix_alpha_border -----------------------
//
// Wolf Brigade's sprites were imported by Godot with the flag on, and PIL wrote
// black under every transparent texel. Drawn linearly filtered without it, each
// sprite gets a dark rim. The rules below are the ones that decide which colour
// a texel is given, each pinned where getting it wrong would pick another.

namespace {

// A w x h image of transparent black, with `opaque` texels set.
struct Canvas {
    uint32_t w, h;
    std::vector<uint8_t> px;
    Canvas(uint32_t width, uint32_t height) : w(width), h(height), px(width * height * 4, 0) {}
    void set(uint32_t x, uint32_t y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        uint8_t* p = &px[(static_cast<std::size_t>(y) * w + x) * 4];
        p[0] = r; p[1] = g; p[2] = b; p[3] = a;
    }
    bool is(uint32_t x, uint32_t y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) const {
        return pixelIs(px, w, x, y, r, g, b, a);
    }
    std::string at(uint32_t x, uint32_t y) const { return pixelAt(px, w, x, y); }
    void fix() { ImagePixels::FixAlphaBorder(px.data(), w, h); }
};

} // namespace

static void testATransparentTexelTakesItsOpaqueNeighboursColour() {
    Canvas c(3, 1);
    c.set(0, 0, 200, 100, 50, 255);
    c.fix();
    CHECK_MSG(c.is(1, 0, 200, 100, 50, 0), "the colour, and its own alpha kept: " + c.at(1, 0));
    CHECK_MSG(c.is(2, 0, 200, 100, 50, 0), "two texels away as well: " + c.at(2, 0));
    CHECK_MSG(c.is(0, 0, 200, 100, 50, 255), "and the opaque texel is left alone");
}

static void testTheThresholdIsTwentyNotOne() {
    // Godot fills anything below alpha 20, and only reads from 20 up.
    Canvas c(4, 1);
    c.set(0, 0, 10, 20, 30, 255);
    c.set(1, 0, 99, 99, 99, 19);   // faint: filled, and not a source
    c.set(2, 0, 50, 60, 70, 20);   // at the threshold: kept, and a source
    c.set(3, 0, 0, 0, 0, 0);
    c.fix();
    CHECK_MSG(c.is(1, 0, 10, 20, 30, 19),
              "alpha 19 is filled from its nearest opaque texel, keeping its alpha: " + c.at(1, 0));
    CHECK_MSG(c.is(2, 0, 50, 60, 70, 20), "alpha 20 keeps its colour: " + c.at(2, 0));
    CHECK_MSG(c.is(3, 0, 50, 60, 70, 0),
              "and is the nearest source for its neighbour, not the 19 beside it: " + c.at(3, 0));
}

static void testTheReachIsFourTexels() {
    // A row: one opaque texel, then transparent. Four away is filled, five is
    // not - and five is not filled from four either, since what is filled
    // stays transparent and is never a source.
    Canvas c(7, 1);
    c.set(0, 0, 1, 2, 3, 255);
    for (uint32_t x = 1; x < 7; ++x) c.set(x, 0, 9, 9, 9, 0);
    c.fix();
    CHECK_MSG(c.is(4, 0, 1, 2, 3, 0), "four texels away is in reach: " + c.at(4, 0));
    CHECK_MSG(c.is(5, 0, 9, 9, 9, 0), "five is out, and keeps its colour: " + c.at(5, 0));
    CHECK_MSG(c.is(6, 0, 9, 9, 9, 0), "as does six: " + c.at(6, 0));

    // The reach is a square, so a diagonal four each way is in it.
    Canvas d(5, 5);
    d.set(4, 4, 7, 8, 9, 255);
    d.fix();
    CHECK_MSG(d.is(0, 0, 7, 8, 9, 0), "the square's far corner is in reach: " + d.at(0, 0));
}

static void testTheNearestIsByDistanceNotBySquare() {
    // In the square both are four texels or fewer away. By distance, (4,8) is
    // 4 from (4,4) and (1,1) is 4.24 - so (4,8) wins, although (1,1) comes
    // first in row order and is nearer by the square's own measure.
    Canvas c(9, 9);
    c.set(1, 1, 255, 0, 0, 255);
    c.set(4, 8, 0, 0, 255, 255);
    c.fix();
    CHECK_MSG(c.is(4, 4, 0, 0, 255, 0), "the Euclidean nearest: " + c.at(4, 4));
}

static void testATieGoesToTheFirstInRowOrder() {
    // Four texels at distance two; the one above comes first when the rows are
    // read top to bottom, left to right.
    Canvas c(5, 5);
    c.set(2, 0, 10, 0, 0, 255);   // above
    c.set(0, 2, 0, 10, 0, 255);   // left
    c.set(4, 2, 0, 0, 10, 255);   // right
    c.set(2, 4, 10, 10, 0, 255);  // below
    c.fix();
    CHECK_MSG(c.is(2, 2, 10, 0, 0, 0), "the one above: " + c.at(2, 2));
}

static void testNothingInReachLeavesATexelAsItWas() {
    Canvas c(1, 1);
    c.set(0, 0, 40, 50, 60, 0);
    c.fix();
    CHECK_MSG(c.is(0, 0, 40, 50, 60, 0), "a lone transparent texel keeps its colour");

    Canvas all(3, 3);
    for (uint32_t y = 0; y < 3; ++y) {
        for (uint32_t x = 0; x < 3; ++x) all.set(x, y, 5, 6, 7, 255);
    }
    const std::vector<uint8_t> before = all.px;
    all.fix();
    CHECK_MSG(all.px == before, "and an image with nothing transparent is unchanged");

    ImagePixels::FixAlphaBorder(nullptr, 4, 4);
    std::vector<uint8_t> empty;
    ImagePixels::FixAlphaBorder(empty.data(), 0, 0);
    CHECK_MSG(true, "and nothing to fix is not a crash");
}


// The PNG a capture writes, read back by the same decoder the engine loads textures
// with. --screenshot's whole value is that somebody looks at the file, and until now
// nothing had checked that the file written is the image that was handed over: the
// packing above is pinned, the writer after it was not.

static void testAWrittenPngDecodesToTheSamePixels() {
    const std::string path = "test_capture_tmp.png";
    std::remove(path.c_str());

    // 3 x 2, every channel of every pixel different, alpha included, so a swapped
    // channel, a transposed image or a dropped alpha is each a different failure.
    const uint8_t rgba[3 * 2 * 4] = {
        255, 0,   0,   255,   0,   255, 0,   200,   0,   0,   255, 150,
        10,  20,  30,  40,    50,  60,  70,  80,    90,  100, 110, 120};

    std::string error;
    CHECK_MSG(ScreenCapture::WriteRgbaPng(rgba, 3, 2, path, error), error);

    int width = 0, height = 0, channels = 0;
    unsigned char* decoded = stbi_load(path.c_str(), &width, &height, &channels, 4);
    CHECK_MSG(decoded != nullptr, "the file decodes");
    if (decoded) {
        CHECK_EQ(width, 3);
        CHECK_EQ(height, 2);
        bool same = true;
        for (size_t i = 0; i < sizeof(rgba); ++i) same = same && decoded[i] == rgba[i];
        CHECK_MSG(same, "and every byte of every pixel is the one that went in");
        stbi_image_free(decoded);
    }
    std::remove(path.c_str());
}

static void testAPngThatCannotBeWrittenSaysSo() {
    std::string error;
    const uint8_t pixel[4] = {1, 2, 3, 4};

    CHECK_MSG(!ScreenCapture::WriteRgbaPng(nullptr, 1, 1, "test_capture_tmp.png", error), "no pixels");
    CHECK_MSG(!error.empty(), "and it says so");
    error.clear();
    CHECK(!ScreenCapture::WriteRgbaPng(pixel, 0, 1, "test_capture_tmp.png", error));
    CHECK(!ScreenCapture::WriteRgbaPng(pixel, 1, 0, "test_capture_tmp.png", error));

    error.clear();
    CHECK_MSG(!ScreenCapture::WriteRgbaPng(pixel, 1, 1, "test_capture_no_such_dir_tmp/inner/x.png", error),
              "a path that cannot be written is a failure, not a crash");
    CHECK_MSG(error.find("test_capture_no_such_dir_tmp") != std::string::npos,
              "that names the path: " + error);
}

// ---- Mip chains for HUD images (HK13) --------------------------------------------------------------------------------

// A width x height picture from one (r, g, b, a) per texel, row by row.
static std::vector<uint8_t> texels(const std::vector<std::array<int, 4>>& list) {
    std::vector<uint8_t> out;
    for (const auto& t : list) {
        for (const int channel : t) out.push_back(static_cast<uint8_t>(channel));
    }
    return out;
}

static void testAMipChainCountsDownToOneByOne() {
    CHECK_EQ(ImagePixels::MipLevelCount(1, 1), 1u);
    CHECK_EQ(ImagePixels::MipLevelCount(2, 2), 2u);
    CHECK_EQ(ImagePixels::MipLevelCount(256, 256), 9u);
    CHECK_EQ(ImagePixels::MipLevelCount(256, 1), 9u);
    CHECK_EQ(ImagePixels::MipLevelCount(5, 3), 3u);
    CHECK_EQ(ImagePixels::MipLevelCount(0, 8), 0u);
    CHECK_EQ(ImagePixels::MipExtent(5, 1), 2u);
    CHECK_EQ(ImagePixels::MipExtent(5, 4), 1u);
    CHECK_EQ(ImagePixels::MipChainBytes(8, 2, ImagePixels::MipLevelCount(8, 2)), size_t{(16 + 4 + 2 + 1) * 4});
    CHECK_EQ(ImagePixels::MipChainBytes(8, 2, 1), size_t{64});

    const std::vector<uint8_t> flat(8 * 2 * 4, 77);
    const auto chain = ImagePixels::BuildMipChain(flat.data(), 8, 2);
    CHECK_EQ(chain.size(), size_t{3});   // levels 1, 2 and 3
    CHECK_MSG(chain.size() == 3 && chain[0].size() == 4 * 1 * 4 && chain[1].size() == 2 * 1 * 4 && chain[2].size() == 4, "4 x 1, 2 x 1 and 1 x 1");
    CHECK_MSG(chain.size() == 3 && pixelIs(chain[2], 1, 0, 0, 77, 77, 77, 77), "a flat picture stays flat at every level");
    CHECK_MSG(ImagePixels::BuildMipChain(flat.data(), 1, 1).empty(), "one texel has no smaller level");
    CHECK_MSG(ImagePixels::BuildMipChain(nullptr, 4, 4).empty(), "no pixels, no chain");
}

static void testAMipTexelIsTheAverageOfWhatItCovers() {
    // 2 x 2, opaque: the average, rounded half up.
    const auto quarter = ImagePixels::BuildMipChain(texels({{0, 0, 0, 255}, {0, 1, 0, 255}, {0, 1, 1, 255}, {1, 1, 1, 255}}).data(), 2, 2);
    CHECK_MSG(quarter.size() == 1 && pixelIs(quarter[0], 1, 0, 0, 0, 1, 1, 255), "0.25 rounds down, 0.75 and 0.5 round up: " + pixelAt(quarter[0], 1, 0, 0));

    // An odd size loses no row or column: of five texels two make level 1, each covering two and a half, the middle one shared.
    const std::vector<std::array<int, 4>> ramp = {{10, 0, 0, 255}, {20, 0, 0, 255}, {30, 0, 0, 255}, {40, 0, 0, 255}, {50, 0, 0, 255}};
    const auto odd = ImagePixels::BuildMipChain(texels(ramp).data(), 5, 1);
    CHECK_MSG(odd.size() == 2 && pixelIs(odd[0], 2, 0, 0, 18, 0, 0, 255) && pixelIs(odd[0], 2, 1, 0, 42, 0, 0, 255),
              "(10, 20, half of 30) and (half of 30, 40, 50): " + pixelAt(odd[0], 2, 0, 0) + " " + pixelAt(odd[0], 2, 1, 0));
    CHECK_MSG(odd.size() == 2 && pixelIs(odd[1], 1, 0, 0, 30, 0, 0, 255), "and then the two of them: " + pixelAt(odd[1], 1, 0, 0));
    const auto column = ImagePixels::BuildMipChain(texels(ramp).data(), 1, 5);
    CHECK_MSG(column.size() == 2 && pixelIs(column[0], 1, 0, 1, 42, 0, 0, 255), "the same down a column: " + pixelAt(column[0], 1, 0, 1));
    std::vector<std::array<int, 4>> nine;
    for (int i = 0; i < 9; ++i) nine.push_back({i * 9, i == 8 ? 90 : 0, 0, 255});
    const auto square = ImagePixels::BuildMipChain(texels(nine).data(), 3, 3);
    CHECK_MSG(square.size() == 1 && pixelIs(square[0], 1, 0, 0, 36, 10, 0, 255), "3 x 3 into one is all nine: " + pixelAt(square[0], 1, 0, 0));
}

static void testAMipWeighsColourByAlphaSoAnEdgeDoesNotDarken() {
    // One opaque red texel among three transparent black ones: the colour is red, not a quarter of it, and alpha is the quarter.
    const auto edge = ImagePixels::BuildMipChain(texels({{255, 0, 0, 255}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}}).data(), 2, 2);
    CHECK_MSG(edge.size() == 1 && pixelIs(edge[0], 1, 0, 0, 255, 0, 0, 64), "red at a quarter of the alpha: " + pixelAt(edge[0], 1, 0, 0));

    // Two weights of alpha: (255, 0, 0, 255) and (0, 0, 255, 85) give (191, 0, 64, 170).
    const auto blend = ImagePixels::BuildMipChain(texels({{255, 0, 0, 255}, {0, 0, 255, 85}}).data(), 2, 1);
    CHECK_MSG(blend.size() == 1 && pixelIs(blend[0], 1, 0, 0, 191, 0, 64, 170), pixelAt(blend[0], 1, 0, 0));

    // Nothing opaque to weigh by: the plain average of the colour is kept, alpha zero (linear filtering blends toward it).
    const auto clear = ImagePixels::BuildMipChain(texels({{100, 0, 0, 0}, {200, 50, 0, 0}}).data(), 2, 1);
    CHECK_MSG(clear.size() == 1 && pixelIs(clear[0], 1, 0, 0, 150, 25, 0, 0), pixelAt(clear[0], 1, 0, 0));
}

static void runTests() {
    testAWrittenPngDecodesToTheSamePixels();
    testAPngThatCannotBeWrittenSaysSo();
    testBgraComesOutAsRgba();
    testRgbaIsCopiedAsItIs();
    testEveryAlphaComesOutOpaque();
    testPaddedRowsArePackedTight();
    testNothingToReadGivesNothing();

    testATransparentTexelTakesItsOpaqueNeighboursColour();
    testTheThresholdIsTwentyNotOne();
    testTheReachIsFourTexels();
    testTheNearestIsByDistanceNotBySquare();
    testATieGoesToTheFirstInRowOrder();
    testNothingInReachLeavesATexelAsItWas();

    testAMipChainCountsDownToOneByOne();
    testAMipTexelIsTheAverageOfWhatItCovers();
    testAMipWeighsColourByAlphaSoAnEdgeDoesNotDarken();
}

TEST_MAIN("test_imagepixels", 66)

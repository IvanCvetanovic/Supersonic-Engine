// Custom mouse cursors (HS21): the image and the named table, the size a cursor is shown at, the art of the command cursors, the plan and the driver that shows it
// against a fake platform, and WindowControl's members. CPU only: no window, no device.

#include "TestHarness.hpp"

#include "core/MouseCursors.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

using Pixel = std::array<uint8_t, 4>;

CursorImage solid(uint32_t width, uint32_t height, const Pixel& colour, uint32_t hotX = 0, uint32_t hotY = 0) {
    CursorImage image;
    image.width = width;
    image.height = height;
    image.hotX = hotX;
    image.hotY = hotY;
    image.rgba.reserve(size_t{width} * height * 4);
    for (size_t i = 0; i < size_t{width} * height; ++i) image.rgba.insert(image.rgba.end(), colour.begin(), colour.end());
    return image;
}

void put(CursorImage& image, uint32_t x, uint32_t y, const Pixel& colour) {
    const size_t at = (size_t{y} * image.width + x) * 4;
    for (size_t i = 0; i < 4; ++i) image.rgba[at + i] = colour[i];
}

Pixel at(const CursorImage& image, uint32_t x, uint32_t y) {
    const size_t i = (size_t{y} * image.width + x) * 4;
    return {image.rgba[i], image.rgba[i + 1], image.rgba[i + 2], image.rgba[i + 3]};
}

const Pixel kRed{255, 0, 0, 255};
const Pixel kGreen{0, 255, 0, 255};
const Pixel kBlue{0, 0, 255, 255};

// Whether the cursor shown is this picture.
bool shown(const MouseCursors& cursors, const CursorImage& image) { return cursors.CurrentImage() != nullptr && *cursors.CurrentImage() == image; }

// --- The image --------------------------------------------------------------

void testAnImageThatCannotBeACursorSaysWhy() {
    CHECK(solid(1, 1, kRed).Problem() == nullptr);
    CHECK(solid(CursorImage::kMaxSide, CursorImage::kMaxSide, kRed, CursorImage::kMaxSide - 1, CursorImage::kMaxSide - 1).Problem() == nullptr);
    CHECK_MSG(CursorImage{}.Problem() != nullptr, "an empty image");
    CHECK_MSG(solid(0, 8, kRed).Problem() != nullptr, "no width");
    CHECK_MSG(solid(8, 0, kRed).Problem() != nullptr, "no height");
    CHECK_MSG(solid(CursorImage::kMaxSide + 1, 1, kRed).Problem() != nullptr, "one wider than the limit");
    CHECK_MSG(solid(1, CursorImage::kMaxSide + 1, kRed).Problem() != nullptr, "one taller than the limit");
    CursorImage shortBytes = solid(4, 4, kRed);
    shortBytes.rgba.pop_back();
    CHECK_MSG(shortBytes.Problem() != nullptr, "one byte short");
    CursorImage longBytes = solid(4, 4, kRed);
    longBytes.rgba.push_back(0);
    CHECK_MSG(longBytes.Problem() != nullptr, "one byte long");
    CHECK_MSG(solid(4, 4, kRed, 4, 0).Problem() != nullptr, "a hotspot one past the right edge");
    CHECK_MSG(solid(4, 4, kRed, 0, 4).Problem() != nullptr, "one past the bottom");
    CHECK(solid(4, 4, kRed, 3, 3).Problem() == nullptr);
}

// --- The table --------------------------------------------------------------

void testANamedCursorIsDefinedAndUsed() {
    MouseCursors cursors;
    CHECK(cursors.Current().empty() && cursors.CurrentImage() == nullptr && cursors.CurrentSerial() == 0);
    CHECK_MSG(!cursors.Use("attack"), "a name that was never defined is refused");
    CHECK(cursors.Current().empty());

    const CursorImage attack = solid(8, 8, kRed, 4, 4);
    CHECK(cursors.Define("attack", attack));
    CHECK(cursors.Has("attack") && cursors.Count() == 1);
    CHECK_MSG(cursors.CurrentImage() == nullptr, "defining is not using");

    CHECK(cursors.Use("attack"));
    CHECK(cursors.Current() == "attack");
    CHECK(shown(cursors, attack));
    CHECK(cursors.CurrentSerial() != 0);

    CHECK_MSG(cursors.Use(""), "the system's arrow is always there");
    CHECK(cursors.Current().empty() && cursors.CurrentImage() == nullptr && cursors.CurrentSerial() == 0);
}

void testTheSameImageAgainIsNoChangeAndAnyOtherIs() {
    MouseCursors cursors;
    const CursorImage first = solid(8, 8, kRed, 1, 2);
    CHECK(cursors.Define("move", first) && cursors.Use("move"));
    const uint64_t serial = cursors.CurrentSerial();

    CHECK(cursors.Define("move", first));
    CHECK_MSG(cursors.CurrentSerial() == serial, "the same image keeps its number, so a game may define every frame");
    CHECK(cursors.Use("move"));
    CHECK(cursors.CurrentSerial() == serial);

    CursorImage onePixel = first;
    put(onePixel, 7, 7, kBlue);
    CHECK(cursors.Define("move", onePixel));
    CHECK_MSG(cursors.CurrentSerial() != serial, "one changed pixel is a new image");
    CHECK(shown(cursors, onePixel));

    const uint64_t second = cursors.CurrentSerial();
    CursorImage hot = onePixel;
    hot.hotX = 2;
    CHECK(cursors.Define("move", hot));
    CHECK_MSG(cursors.CurrentSerial() != second, "so is a moved hotspot");

    // Two names with one image are two cursors.
    CHECK(cursors.Define("a", first) && cursors.Define("b", first));
    CHECK(cursors.Use("a"));
    const uint64_t a = cursors.CurrentSerial();
    CHECK(cursors.Use("b"));
    CHECK(cursors.CurrentSerial() != a);
    CHECK(cursors.Use("a"));
    CHECK_MSG(cursors.CurrentSerial() == a, "using another and coming back changes nothing about either");
}

void testWhatIsRefusedChangesNothing() {
    MouseCursors cursors;
    CHECK(cursors.Define("ok", solid(2, 2, kRed)) && cursors.Use("ok"));
    const uint64_t serial = cursors.CurrentSerial();

    CHECK_MSG(!cursors.Define("", solid(2, 2, kBlue)), "an empty name");
    CHECK_MSG(!cursors.Define(MouseCursors::kImageName, solid(2, 2, kBlue)), "the reserved name");
    CHECK_MSG(!cursors.Define("*mine", solid(2, 2, kBlue)), "any name beginning with '*'");
    CHECK_MSG(!cursors.Define("ok", CursorImage{}), "an image that cannot be one, over a good one");
    CHECK_MSG(!cursors.Define("big", solid(CursorImage::kMaxSide + 1, 1, kBlue)), "a side over the limit");
    CHECK_MSG(!cursors.Use("big"), "which was not defined");
    CHECK(cursors.Current() == "ok" && cursors.CurrentSerial() == serial && cursors.Count() == 1);
    CHECK_MSG(!cursors.SetImage(solid(3, 3, kBlue, 3, 0)), "an anonymous image with its hotspot outside");
    CHECK(cursors.Current() == "ok" && cursors.CurrentSerial() == serial);
}

void testTheTableHoldsSoManyNamesAndNoMore() {
    MouseCursors cursors;
    for (size_t i = 0; i < MouseCursors::kMaxNamed; ++i) CHECK(cursors.Define("c" + std::to_string(i), solid(2, 2, kRed)));
    CHECK(cursors.Count() == MouseCursors::kMaxNamed);
    CHECK_MSG(!cursors.Define("one too many", solid(2, 2, kRed)), "the 65th name is refused");
    CHECK_MSG(cursors.Define("c3", solid(2, 2, kBlue)), "but a name that is there may still be replaced");
    CHECK(cursors.Forget("c3"));
    CHECK_MSG(cursors.Define("one too many", solid(2, 2, kRed)), "and forgetting one makes room");
}

void testForgettingTheShownCursorBringsTheArrowBack() {
    MouseCursors cursors;
    CHECK(cursors.Define("a", solid(2, 2, kRed)) && cursors.Define("b", solid(2, 2, kBlue)) && cursors.Use("a"));
    CHECK_MSG(cursors.Forget("b"), "one that is not shown");
    CHECK(cursors.Current() == "a");
    CHECK(cursors.Forget("a"));
    CHECK(cursors.Current().empty() && cursors.CurrentImage() == nullptr);
    CHECK_MSG(!cursors.Forget("a"), "there is none of that name any more");
    CHECK(!cursors.Forget(""));
}

void testAnImageWithoutANameIsShown() {
    MouseCursors cursors;
    const CursorImage image = solid(4, 4, kGreen, 2, 2);
    CHECK(cursors.SetImage(image));
    CHECK(cursors.Current() == MouseCursors::kImageName);
    CHECK(shown(cursors, image));
    const uint64_t serial = cursors.CurrentSerial();
    CHECK(cursors.SetImage(image));
    CHECK_MSG(cursors.CurrentSerial() == serial, "the same picture again is the same cursor");
    CHECK(cursors.SetImage(solid(4, 4, kRed)));
    CHECK(cursors.CurrentSerial() != serial);
    CHECK_MSG(cursors.Count() == 0, "it is not a named one");

    // Back to a name, and to the picture again: its number is its own.
    CHECK(cursors.Define("n", image) && cursors.Use("n"));
    CHECK(cursors.Use(MouseCursors::kImageName));
    CHECK(cursors.Current() == MouseCursors::kImageName && shown(cursors, solid(4, 4, kRed)));
    CHECK(cursors.Use(""));
    CHECK(cursors.CurrentImage() == nullptr);

    MouseCursors none;
    CHECK_MSG(!none.Use(MouseCursors::kImageName), "there is no picture to use before there is one");
}

void testSoftwareIsOffUntilAsked() {
    MouseCursors cursors;
    CHECK(!cursors.Software());
    cursors.SetSoftware(true);
    CHECK(cursors.Software());
    cursors.SetSoftware(false);
    CHECK(!cursors.Software());
}

// --- The size it is shown at ------------------------------------------------

void testTheScaleFollowsTheScreen() {
    // Windows at 150 percent: screen units are pixels, so the whole 1.5 is the cursor's to do.
    CHECK_NEAR(HardwareCursorScale(1.5f, 1.0f), 1.5f);
    CHECK_NEAR(SoftwareCursorScale(1.5f), 1.5f);
    // A Retina Mac: the system scales points by 2 itself; a drawn cursor is pixels, so 2 (drawn at half).
    CHECK_NEAR(HardwareCursorScale(2.0f, 2.0f), 1.0f);
    CHECK_NEAR(SoftwareCursorScale(2.0f), 2.0f);
    // Never shrunk, and nothing strange for a screen that reports nothing.
    CHECK_NEAR(HardwareCursorScale(0.75f, 1.0f), 1.0f);
    CHECK_NEAR(SoftwareCursorScale(0.5f), 1.0f);
    CHECK_NEAR(HardwareCursorScale(1.0f, 0.0f), 1.0f);
    CHECK_NEAR(HardwareCursorScale(std::numeric_limits<float>::quiet_NaN(), 1.0f), 1.0f);
    CHECK_NEAR(SoftwareCursorScale(std::numeric_limits<float>::infinity()), 1.0f);
}

void testTheFactorIsAQuarterAndKeepsTheCursorOnScreen() {
    const CursorImage small = solid(32, 32, kRed);
    CHECK_NEAR(CursorScaleFor(small, 1.0f), 1.0f);
    CHECK_NEAR(CursorScaleFor(small, 1.26f), 1.25f);
    CHECK_NEAR(CursorScaleFor(small, 1.4f), 1.5f);
    CHECK_NEAR(CursorScaleFor(small, 0.3f), 1.0f);
    CHECK_NEAR(CursorScaleFor(small, 8.0f), 8.0f);    // 256 exactly
    CHECK_NEAR(CursorScaleFor(small, 9.0f), 8.0f);    // no further
    const CursorImage widest = solid(CursorImage::kMaxSide, 4, kRed);
    CHECK_NEAR(CursorScaleFor(widest, 4.0f), 2.0f);
    const CursorImage odd = solid(100, 100, kRed);
    CHECK_NEAR(CursorScaleFor(odd, 4.0f), 2.5f);      // 256/100 = 2.56, down to the quarter below
    CHECK_NEAR(CursorScaleFor(small, std::numeric_limits<float>::quiet_NaN()), 1.0f);
}

void testAWholeFactorRepeatsEveryPixel() {
    CursorImage image = solid(3, 2, kRed, 2, 1);
    put(image, 1, 0, kGreen);
    put(image, 2, 1, kBlue);

    const CursorImage one = ScaleCursor(image, 1.0f);
    CHECK_MSG(one == image, "a factor of 1 is the image itself");

    const CursorImage twice = ScaleCursor(image, 2.0f);
    CHECK(twice.width == 6 && twice.height == 4);
    CHECK(twice.hotX == 4 && twice.hotY == 2);
    if (twice.rgba.size() != 6u * 4u * 4u) return;
    for (uint32_t y = 0; y < twice.height; ++y) {
        for (uint32_t x = 0; x < twice.width; ++x) CHECK(at(twice, x, y) == at(image, x / 2, y / 2));
    }
    CHECK(twice.Problem() == nullptr);
}

void testAFractionalFactorDoesNotBleedATransparentNeighbour() {
    // Opaque green beside transparent red: in straight alpha, a blend of the two keeps red. Premultiplied, the red has no weight at all.
    CursorImage image = solid(2, 1, {255, 0, 0, 0});
    put(image, 0, 0, {0, 255, 0, 255});
    image.hotX = 1;

    const CursorImage out = ScaleCursor(image, 1.5f);
    CHECK(out.width == 3 && out.height == 2);
    CHECK(out.hotX == 2 && out.hotY == 0);
    if (out.rgba.size() != 3u * 2u * 4u) return;
    CHECK_MSG(at(out, 0, 0) == (Pixel{0, 255, 0, 255}), "the left pixel is the green one");
    CHECK_MSG(at(out, 2, 0)[3] == 0, "the right one is transparent");
    const Pixel middle = at(out, 1, 0);
    CHECK_MSG(middle[0] == 0 && middle[1] == 255, "no red from a transparent pixel, and the green as green as it was");
    CHECK_MSG(middle[3] > 100 && middle[3] < 160, "half covered");
    // Control: a straight-alpha blend of the two halves would have said red 127.
    CHECK(static_cast<int>(middle[0]) < 100);
}

void testAFullyTransparentImageIsGivenOneFaintPixel() {
    CursorImage clear = solid(4, 4, {10, 20, 30, 0});
    const CursorImage prepared = PrepareCursorForSystem(clear);
    CHECK(prepared.rgba[3] == 1);
    for (size_t i = 7; i < prepared.rgba.size(); i += 4) CHECK(prepared.rgba[i] == 0);

    CursorImage visible = solid(4, 4, {10, 20, 30, 0});
    put(visible, 3, 3, {0, 0, 0, 1});
    CHECK_MSG(PrepareCursorForSystem(visible) == visible, "one faint pixel is enough: nothing is touched");
}

// --- The command cursors ----------------------------------------------------

const CommandCursor kCommands[] = {CommandCursor::Move, CommandCursor::Attack, CommandCursor::Build, CommandCursor::Blocked};

void testTheFourCommandCursorsAreVisibleAndDifferent() {
    CHECK(std::string(CommandCursorName(CommandCursor::Move)) == "move");
    CHECK(std::string(CommandCursorName(CommandCursor::Attack)) == "attack");
    CHECK(std::string(CommandCursorName(CommandCursor::Build)) == "build");
    CHECK(std::string(CommandCursorName(CommandCursor::Blocked)) == "blocked");
    std::vector<CursorImage> images;
    for (const CommandCursor kind : kCommands) {
        const CursorImage image = CommandCursorImage(kind);
        const std::string name = CommandCursorName(kind);
        CHECK_MSG(image.Problem() == nullptr, name + " is a cursor");
        CHECK_MSG(image.width == 32 && image.height == 32, name + " is 32 x 32");
        CHECK_MSG(image.hotX == 16 && image.hotY == 16, name + " points with its middle");
        if (image.Problem() != nullptr) continue;
        CHECK_MSG(at(image, image.hotX, image.hotY)[3] == 255, name + ": the hotspot is on the drawing");
        CHECK_MSG(at(image, 0, 0)[3] == 0 && at(image, 31, 31)[3] == 0, name + ": the corners are clear");
        int filled = 0;
        int coloured = 0;
        int bare = 0;   // a coloured pixel that touches the clear ground without a dark edge
        for (uint32_t y = 0; y < image.height; ++y) {
            for (uint32_t x = 0; x < image.width; ++x) {
                const Pixel p = at(image, x, y);
                if (p[3] == 0) continue;
                ++filled;
                const bool dark = p[0] == 0 && p[1] == 0 && p[2] == 0;
                if (dark) continue;
                ++coloured;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = static_cast<int>(x) + dx;
                        const int ny = static_cast<int>(y) + dy;
                        if (nx < 0 || ny < 0 || nx >= 32 || ny >= 32 || at(image, static_cast<uint32_t>(nx), static_cast<uint32_t>(ny))[3] == 0) ++bare;
                    }
                }
            }
        }
        CHECK_MSG(coloured > 40, name + " has a colour to see");
        CHECK_MSG(filled < 700, name + " leaves most of the ground showing");
        CHECK_MSG(bare == 0, name + " is outlined everywhere");
        images.push_back(image);
    }
    CHECK(images.size() == 4);
    for (size_t a = 0; a < images.size(); ++a) {
        for (size_t b = a + 1; b < images.size(); ++b) CHECK_MSG(images[a].rgba != images[b].rgba, "no two commands look the same");
    }
}

void testDefiningTheCommandCursorsLeavesAGamesArtAlone() {
    MouseCursors cursors;
    const CursorImage mine = solid(8, 8, kBlue);
    CHECK(cursors.Define("attack", mine));
    CHECK(cursors.Use("attack"));
    const uint64_t serial = cursors.CurrentSerial();

    DefineCommandCursors(cursors);
    CHECK(cursors.Count() == 4);
    CHECK(cursors.Has("move") && cursors.Has("build") && cursors.Has("blocked"));
    CHECK_MSG(cursors.CurrentSerial() == serial && shown(cursors, mine), "the game's attack is its own");
    CHECK(cursors.Use("move"));
    CHECK(shown(cursors, CommandCursorImage(CommandCursor::Move)));
    const uint64_t move = cursors.CurrentSerial();
    DefineCommandCursors(cursors);
    CHECK_MSG(cursors.CurrentSerial() == move && cursors.Count() == 4, "doing it twice changes nothing");
}

} // namespace

static void runTests() {
    testAnImageThatCannotBeACursorSaysWhy();
    testANamedCursorIsDefinedAndUsed();
    testTheSameImageAgainIsNoChangeAndAnyOtherIs();
    testWhatIsRefusedChangesNothing();
    testTheTableHoldsSoManyNamesAndNoMore();
    testForgettingTheShownCursorBringsTheArrowBack();
    testAnImageWithoutANameIsShown();
    testSoftwareIsOffUntilAsked();
    testTheScaleFollowsTheScreen();
    testTheFactorIsAQuarterAndKeepsTheCursorOnScreen();
    testAWholeFactorRepeatsEveryPixel();
    testAFractionalFactorDoesNotBleedATransparentNeighbour();
    testAFullyTransparentImageIsGivenOneFaintPixel();
    testTheFourCommandCursorsAreVisibleAndDifferent();
    testDefiningTheCommandCursorsLeavesAGamesArtAlone();
}

TEST_MAIN("test_mousecursors", 0)

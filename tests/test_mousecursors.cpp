// Custom mouse cursors (HS21): the image and the named table, the size a cursor is shown at, the art of the command cursors, the plan and the driver that shows it
// against a fake platform, and WindowControl's members. CPU only: no window, no device.

#include "TestHarness.hpp"

#include "core/CursorDriver.hpp"
#include "core/MouseCursors.hpp"
#include "core/WindowControl.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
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

// --- The plan ---------------------------------------------------------------

CursorSituation everything() {
    CursorSituation s;
    s.wanted = true;
    s.vetoed = false;
    s.overGame = true;
    s.effective = CursorMode::Normal;
    s.hardware = true;
    s.softwareAsked = false;
    return s;
}

bool is(const CursorPlan& plan, CursorPath path, bool hide, bool blank) {
    return plan.path == path && plan.hidePointer == hide && plan.blankPointer == blank && plan.OwnsShape() == (path != CursorPath::Off);
}

void testEveryInputOfThePlanMatters() {
    CHECK(is(PlanCursor(everything()), CursorPath::Hardware, false, false));
    CursorSituation s = everything();
    s.wanted = false;
    CHECK_MSG(is(PlanCursor(s), CursorPath::Off, false, false), "no custom cursor");
    s = everything();
    s.vetoed = true;
    CHECK_MSG(is(PlanCursor(s), CursorPath::Off, false, false), "the host holds the pointer, or the window has no focus");
    s = everything();
    s.overGame = false;
    CHECK_MSG(is(PlanCursor(s), CursorPath::Off, false, false), "the pointer is on a panel or outside");
    s = everything();
    s.effective = CursorMode::Hidden;
    CHECK_MSG(is(PlanCursor(s), CursorPath::Off, false, false), "a game that asks for no pointer gets none");
    s.effective = CursorMode::Locked;
    CHECK_MSG(is(PlanCursor(s), CursorPath::Off, false, false), "and a locked one has no place");
    s.effective = CursorMode::Confined;
    CHECK_MSG(is(PlanCursor(s), CursorPath::Hardware, false, false), "a fenced pointer is visible");
    s = everything();
    s.hardware = false;
    CHECK_MSG(is(PlanCursor(s), CursorPath::Software, true, false), "no hardware: drawn, the system's one hidden");
    s = everything();
    s.softwareAsked = true;
    CHECK_MSG(is(PlanCursor(s), CursorPath::Software, true, false), "asked for");
    s.effective = CursorMode::Confined;
    CHECK_MSG(is(PlanCursor(s), CursorPath::Software, false, true), "a fenced pointer cannot be hidden: a blank image");
    s.overGame = false;
    CHECK_MSG(is(PlanCursor(s), CursorPath::Off, false, false), "software or not, nothing off the view");
}

// --- The driver against a fake platform -------------------------------------

class FakeDevice : public CursorDevice {
public:
    bool hardware{true};
    bool refuseHardware{false};
    bool refuseTexture{false};
    bool reuseIds{false};   // a new handle takes the number of the last one destroyed, as an allocator may
    float content{1.0f};
    float framebuffer{1.0f};

    std::map<uint64_t, CursorImage> cursors;    // alive
    std::map<uint64_t, CursorImage> textures;   // alive
    std::vector<uint64_t> shows;
    int hardwareAsked{0};
    int textureAsked{0};
    uint64_t next{1};
    uint64_t freed{0};

    bool HasHardwareCursors() const override { return hardware; }
    mutable int scaleAsked{0};   // the platform's answers cost round trips on some desktops
    float ContentScale() const override { ++scaleAsked; return content; }
    float FramebufferScale() const override { ++scaleAsked; return framebuffer; }
    uint64_t CreateHardware(const CursorImage& image) override {
        ++hardwareAsked;
        if (refuseHardware) return 0;
        const uint64_t id = take();
        cursors[id] = image;
        return id;
    }
    void DestroyHardware(uint64_t cursor) override {
        CHECK_MSG(cursors.count(cursor) == 1, "only what is alive is destroyed");
        cursors.erase(cursor);
        freed = cursor;
    }
    void ShowHardware(uint64_t cursor) override {
        CHECK_MSG(cursor == 0 || cursors.count(cursor) == 1, "only what is alive is shown");
        shows.push_back(cursor);
    }
    uint64_t CreateTexture(const CursorImage& image) override {
        ++textureAsked;
        if (refuseTexture) return 0;
        const uint64_t id = take();
        textures[id] = image;
        return id;
    }
    void DestroyTexture(uint64_t texture) override {
        CHECK_MSG(textures.count(texture) == 1, "only what is alive is destroyed");
        textures.erase(texture);
        freed = texture;
    }
    uint64_t lastShown() const { return shows.empty() ? ~uint64_t{0} : shows.back(); }
    // The one picture alive, or an empty one: a wrong count is a failed check and not a crash.
    static CursorImage first(const std::map<uint64_t, CursorImage>& alive) { return alive.empty() ? CursorImage{} : alive.begin()->second; }
    static uint64_t firstId(const std::map<uint64_t, CursorImage>& alive) { return alive.empty() ? 0 : alive.begin()->first; }

private:
    uint64_t take() {
        if (reuseIds && freed != 0) {
            const uint64_t id = freed;
            freed = 0;
            return id;
        }
        return next++;
    }
};

MouseCursors twoCursors() {
    MouseCursors cursors;
    cursors.Define("a", solid(32, 32, kRed, 16, 16));
    cursors.Define("b", solid(16, 16, kGreen, 1, 2));
    cursors.Use("a");
    return cursors;
}

const CursorPlan& over(CursorDriver& driver, const MouseCursors& cursors, FakeDevice& device, bool overGame = true,
                       CursorMode mode = CursorMode::Normal, bool vetoed = false) {
    return driver.Update(cursors, vetoed, overGame, mode, device);
}

void testACursorIsMadeOnceAndShownOnce() {
    FakeDevice device;
    MouseCursors cursors = twoCursors();
    CursorDriver driver;
    for (int frame = 0; frame < 5; ++frame) CHECK(over(driver, cursors, device).path == CursorPath::Hardware);
    CHECK_MSG(device.hardwareAsked == 1 && device.shows.size() == 1, "once, not once a frame");
    CHECK(device.cursors.size() == 1 && device.lastShown() == FakeDevice::firstId(device.cursors));
    CHECK_MSG(device.textures.empty(), "a hardware cursor needs no texture");
    CHECK(!driver.Quad({10.0f, 10.0f}).has_value());

    // Toggling between two makes each once.
    for (int i = 0; i < 3; ++i) {
        cursors.Use("b");
        over(driver, cursors, device);
        cursors.Use("a");
        over(driver, cursors, device);
    }
    CHECK_MSG(device.hardwareAsked == 2 && device.cursors.size() == 2, "both made once");
    CHECK(device.shows.size() == 7);
    const uint64_t a = device.lastShown();
    CHECK(device.cursors.count(a) == 1 && device.cursors[a].width == 32);

    // A redefined one is made again, the old destroyed, the new one given to the window.
    cursors.Define("a", solid(32, 32, kBlue, 0, 0));
    over(driver, cursors, device);
    CHECK(device.hardwareAsked == 3 && device.cursors.size() == 2 && device.cursors.count(a) == 0);
    CHECK(device.cursors.count(device.lastShown()) == 1 && device.cursors[device.lastShown()].hotX == 0);
}

void testARemadeCursorIsShownEvenWithTheSameNumber() {
    // A destroyed cursor leaves the window with the arrow, and a new one may be given the same address: it must be shown again.
    FakeDevice device;
    device.reuseIds = true;
    MouseCursors cursors = twoCursors();
    CursorDriver driver;
    over(driver, cursors, device);
    cursors.Define("a", solid(32, 32, kBlue));
    over(driver, cursors, device);
    CHECK_MSG(device.shows.size() == 2, "shown again after the old one went");
    CHECK(device.cursors.size() == 1);
}

void testLeavingTheViewGivesTheArrowBackOnce() {
    FakeDevice device;
    MouseCursors cursors = twoCursors();
    CursorDriver driver;
    over(driver, cursors, device);
    for (int frame = 0; frame < 3; ++frame) CHECK(over(driver, cursors, device, false).path == CursorPath::Off);
    CHECK_MSG(device.shows.size() == 2 && device.lastShown() == 0, "the arrow, once");
    over(driver, cursors, device);
    CHECK_MSG(device.hardwareAsked == 1 && device.lastShown() != 0, "back on the view, the same cursor, not made again");
    CHECK(device.shows.size() == 3);
    over(driver, cursors, device, true, CursorMode::Normal, true);
    CHECK(device.lastShown() == 0);
    over(driver, cursors, device, true, CursorMode::Hidden);
    CHECK_MSG(device.shows.size() == 4, "already the arrow: nothing more to say");
    cursors.Use("");
    over(driver, cursors, device);
    CHECK_MSG(device.shows.size() == 4, "no custom cursor: the window is not touched");
}

void testNothingIsMadeForAGameThatAsksForNothing() {
    FakeDevice device;
    MouseCursors cursors;
    CursorDriver driver;
    for (int frame = 0; frame < 3; ++frame) CHECK(over(driver, cursors, device).path == CursorPath::Off);
    CHECK(device.shows.empty() && device.hardwareAsked == 0 && device.textureAsked == 0);
    CHECK_MSG(device.scaleAsked == 0, "the screen is not asked about either");
    driver.Release(device);
    CHECK_MSG(device.shows.empty(), "and releasing nothing does nothing");
}

void testARefusedHardwareCursorIsDrawnInstead() {
    FakeDevice device;
    device.refuseHardware = true;
    MouseCursors cursors = twoCursors();
    CursorDriver driver;
    for (int frame = 0; frame < 4; ++frame) {
        const CursorPlan& plan = over(driver, cursors, device);
        CHECK(plan.path == CursorPath::Software && plan.hidePointer && !plan.blankPointer);
    }
    CHECK_MSG(device.hardwareAsked == 1, "the refusal is remembered, not asked again every frame");
    CHECK(device.textureAsked == 1 && device.textures.size() == 1);
    CHECK(driver.Quad({100.0f, 100.0f}).has_value());
    // A new image is asked for again.
    cursors.Define("a", solid(8, 8, kBlue));
    over(driver, cursors, device);
    CHECK(device.hardwareAsked == 2 && device.textureAsked == 2 && device.textures.size() == 1);
    // A platform with no hardware cursor at all asks nothing of it.
    FakeDevice phone;
    phone.hardware = false;
    CursorDriver second;
    CHECK(over(second, cursors, phone).path == CursorPath::Software);
    CHECK(phone.hardwareAsked == 0 && phone.textureAsked == 1);
}

void testAFailureWithNothingToDrawLeavesTheSystemPointer() {
    FakeDevice device;
    device.refuseHardware = true;
    device.refuseTexture = true;
    MouseCursors cursors = twoCursors();
    CursorDriver driver;
    for (int frame = 0; frame < 3; ++frame) {
        const CursorPlan& plan = over(driver, cursors, device);
        CHECK_MSG(plan.path == CursorPath::Off && !plan.hidePointer && !plan.OwnsShape(), "never a hidden pointer with nothing drawn");
    }
    CHECK(device.textureAsked == 1 && device.hardwareAsked == 1);
    CHECK(!driver.Quad({0.0f, 0.0f}).has_value());
}

void testAFencedDrawnCursorBlanksTheSystemOne() {
    FakeDevice device;
    MouseCursors cursors = twoCursors();
    cursors.SetSoftware(true);
    CursorDriver driver;
    for (int frame = 0; frame < 3; ++frame) CHECK(over(driver, cursors, device, true, CursorMode::Confined).blankPointer);
    CHECK_MSG(device.hardwareAsked == 1 && device.cursors.size() == 1, "one blank image, made once");
    const CursorImage blank = FakeDevice::first(device.cursors);
    int alpha = 0;
    for (size_t i = 3; i < blank.rgba.size(); i += 4) alpha += blank.rgba[i];
    CHECK_MSG(alpha == 1, "clear but for one faint pixel (Windows takes a clear one as opaque)");
    CHECK(device.lastShown() == FakeDevice::firstId(device.cursors));
    over(driver, cursors, device);
    CHECK_MSG(device.lastShown() == 0, "not fenced: the pointer is hidden instead, and the image is the arrow");
}

void testTheScreensScaleSizesBothKinds() {
    FakeDevice windows;
    windows.content = 1.5f;
    MouseCursors cursors = twoCursors();
    CursorDriver driver;
    over(driver, cursors, windows);
    CHECK(windows.cursors.size() == 1 && FakeDevice::first(windows.cursors).width == 48 && FakeDevice::first(windows.cursors).hotX == 24);
    // A move to another screen remakes it.
    windows.content = 1.0f;
    over(driver, cursors, windows);
    CHECK(windows.cursors.size() == 1 && FakeDevice::first(windows.cursors).width == 32);
    CHECK(windows.hardwareAsked == 2);

    FakeDevice mac;
    mac.content = 2.0f;
    mac.framebuffer = 2.0f;
    CursorDriver second;
    over(second, cursors, mac);
    CHECK_MSG(FakeDevice::first(mac.cursors).width == 32, "the system scales its own cursor");
    cursors.SetSoftware(true);
    over(second, cursors, mac);
    CHECK_MSG(mac.textures.size() == 1 && FakeDevice::first(mac.textures).width == 64, "a drawn one is made in framebuffer pixels");
    const auto quad = second.Quad({200.0f, 100.0f});
    CHECK(quad.has_value());
    if (quad) {
        CHECK_NEAR(quad->max.x - quad->min.x, 32.0f);
        CHECK_NEAR(quad->min.x, 200.0f - 16.0f);
        CHECK_NEAR(quad->min.y, 100.0f - 16.0f);
    }
}

void testTheDrawnCursorSitsItsHotspotOnThePointer() {
    FakeDevice device;
    device.hardware = false;
    MouseCursors cursors;
    cursors.Define("a", solid(10, 8, kRed, 3, 2));
    cursors.Use("a");
    CursorDriver driver;
    over(driver, cursors, device);
    const auto quad = driver.Quad({100.3f, 50.6f});
    CHECK(quad.has_value());
    if (quad) {
        CHECK(quad->texture == FakeDevice::firstId(device.textures));
        CHECK_NEAR(quad->min.x, 97.0f);    // 97.3, to a whole unit
        CHECK_NEAR(quad->min.y, 49.0f);    // 48.6
        CHECK_NEAR(quad->max.x, 107.0f);
        CHECK_NEAR(quad->max.y, 57.0f);
    }
}

void testForgettingAndReleasingLeaveNothingAlive() {
    FakeDevice device;
    MouseCursors cursors = twoCursors();
    CursorDriver driver;
    over(driver, cursors, device);
    cursors.Use("b");
    over(driver, cursors, device);
    cursors.SetSoftware(true);
    over(driver, cursors, device);
    CHECK(device.cursors.size() == 2 && device.textures.size() == 1);
    cursors.SetSoftware(false);
    cursors.Forget("a");
    over(driver, cursors, device);
    CHECK_MSG(device.cursors.size() == 1, "a forgotten name's cursor is destroyed");
    driver.Release(device);
    CHECK(device.cursors.empty() && device.textures.empty());
    CHECK(device.lastShown() == 0);
    CHECK(driver.Plan().path == CursorPath::Off);
    // And it works again afterwards.
    CHECK(over(driver, cursors, device).path == CursorPath::Hardware);
    CHECK(device.cursors.size() == 1);
    driver.Release(device);
}

// --- What a game asks the window for ----------------------------------------

// Overrides exactly the four pure virtuals, as both games' stand-ins do: a new one would not compile here.
class StandInWindow final : public WindowControl {
public:
    bool IsFullscreen() const override { return false; }
    glm::uvec2 WindowSize() const override { return {640u, 360u}; }
    std::vector<DisplayMode> DisplayModes() const override { return {}; }
    DisplayMode DesktopMode() const override { return {}; }
};

void testAWindowCarriesTheCursorsAGameAsksFor() {
    StandInWindow window;
    CHECK(window.Cursors().Count() == 0 && window.Cursors().Current().empty());
    CHECK(window.CursorPathInForce() == CursorPath::Off);

    CHECK(window.DefineCursor("attack", solid(8, 8, kRed)));
    CHECK(window.UseCursor("attack"));
    CHECK(window.Cursors().Current() == "attack");
    CHECK(!window.UseCursor("nothing"));
    CHECK(window.UseCursor(""));
    CHECK(window.Cursors().CurrentImage() == nullptr);

    const std::vector<uint8_t> rgba(4 * 2 * 4, 200);
    CHECK(window.SetCursorImage(rgba.data(), 4, 2, 3, 1));
    CHECK(window.Cursors().Current() == MouseCursors::kImageName);
    CHECK(window.Cursors().CurrentImage() != nullptr && window.Cursors().CurrentImage()->width == 4 && window.Cursors().CurrentImage()->hotY == 1);
    CHECK_MSG(window.Cursors().CurrentImage() != nullptr && window.Cursors().CurrentImage()->rgba == rgba, "the bytes are copied");
    const uint64_t serial = window.Cursors().CurrentSerial();

    CHECK_MSG(!window.SetCursorImage(nullptr, 4, 2, 0, 0), "no bytes");
    CHECK_MSG(!window.SetCursorImage(rgba.data(), 0, 2, 0, 0), "no width");
    CHECK_MSG(!window.SetCursorImage(rgba.data(), 0xFFFFFFFFu, 0xFFFFFFFFu, 0, 0), "a size that would not fit in memory is refused before any copy");
    CHECK_MSG(!window.SetCursorImage(rgba.data(), 129, 1, 0, 0), "too wide");
    CHECK_MSG(!window.SetCursorImage(rgba.data(), 4, 2, 4, 0), "hotspot outside");
    CHECK_MSG(window.Cursors().CurrentSerial() == serial, "a refused image leaves the one shown");

    CHECK(!window.Cursors().Software());
    window.SetSoftwareCursor(true);
    CHECK(window.Cursors().Software());
    window.ReportCursorPath(CursorPath::Software);
    CHECK(window.CursorPathInForce() == CursorPath::Software);

    // None of it is a window request: nothing is applied or taken by the frame's two latches.
    CHECK(!window.Pending().Any() && !window.PendingPresent().Any());

    DefineCommandCursors(window.Cursors());
    CHECK(window.Cursors().Has("move") && window.Cursors().Has("blocked"));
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
    testEveryInputOfThePlanMatters();
    testACursorIsMadeOnceAndShownOnce();
    testARemadeCursorIsShownEvenWithTheSameNumber();
    testLeavingTheViewGivesTheArrowBackOnce();
    testNothingIsMadeForAGameThatAsksForNothing();
    testARefusedHardwareCursorIsDrawnInstead();
    testAFailureWithNothingToDrawLeavesTheSystemPointer();
    testAFencedDrawnCursorBlanksTheSystemOne();
    testTheScreensScaleSizesBothKinds();
    testTheDrawnCursorSitsItsHotspotOnThePointer();
    testForgettingAndReleasingLeaveNothingAlive();
    testAWindowCarriesTheCursorsAGameAsksFor();
}

TEST_MAIN("test_mousecursors", 400)

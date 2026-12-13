// Regression tests for HUD layout.
//
// A HUD is authored at one window size and has to survive every other one.
// Anchor arithmetic is the part that goes wrong at resolutions nobody tested
// on - the score that sits neatly in the corner at 1280x720 and drifts into
// the middle of a 4K screen - so it lives apart from the renderer and is
// checked here rather than by eye.

#include "TestHarness.hpp"
#include "core/Components.hpp"
#include "core/UICanvas.hpp"
#include "core/UISystem.hpp"

#include <entt/entt.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#include <string>

using namespace Supersonic;

namespace {

// A 1920x1080 screen starting at the origin, which is the packaged-game case.
UIRect fullHd() {
    return { glm::vec2(0.0f, 0.0f), glm::vec2(1920.0f, 1080.0f) };
}

// The editor case: the viewport panel is an inset rectangle, not the window.
UIRect panel() {
    return { glm::vec2(300.0f, 100.0f), glm::vec2(1300.0f, 700.0f) };
}

} // namespace

static void testScaleIsOneAtTheReferenceHeight() {
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(1920.0f, 1080.0f)), 1.0f);
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(3840.0f, 2160.0f)), 2.0f);
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(1280.0f, 720.0f)), 720.0f / 1080.0f);
}

static void testScaleSurvivesADegenerateScreen() {
    // A window minimised to zero height must not produce a scale of infinity
    // and place every element at NaN.
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(0.0f, 0.0f)), 1.0f);
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(100.0f, -5.0f)), 1.0f);
}

namespace {

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

} // namespace

// S13: the scale model. THE DEFAULT IS THE OLD SCALE, bit for bit, at every size - including the ones a clamp of 0.25 to 8 would have moved (a panel under 270
// pixels tall, one over 8640) and shapes far from 16:9 - because a game that sets nothing must draw what it drew.
static void testScaleModesAndTheDefaultIsTheOldScale() {
    const float heights[] = {1.0f, 2.0f, 100.0f, 269.0f, 270.0f, 540.0f, 719.0f, 720.0f, 1080.0f, 1081.0f, 1440.0f, 2160.0f, 8640.0f, 8641.0f, 10000.0f, 123456.0f};
    const float widths[] = {1.0f, 300.0f, 1280.0f, 1920.0f, 3440.0f, 5120.0f, 99999.0f};
    const UICanvas::UIScaleSettings defaults;
    for (const float h : heights) {
        for (const float w : widths) {
            const glm::vec2 size(w, h);
            CHECK_MSG(bitsOf(UICanvas::ScaleFor(size, defaults)) == bitsOf(UICanvas::ScaleFor(size)),
                      "default settings give the old scale to the bit at " + std::to_string(w) + "x" + std::to_string(h));
        }
    }

    // The stated values, worked out by hand (not by the formula): a landscape window that is wider than it is tall against 1920x1080 and a portrait one.
    using Mode = UICanvas::UIScaleSettings::Mode;
    const auto with = [](Mode mode, float match = 0.0f) {
        UICanvas::UIScaleSettings settings;
        settings.mode = mode;
        settings.match = match;
        return settings;
    };
    const glm::vec2 landscape(1280.0f, 800.0f);   // 0.6667 across, 0.7407 down
    CHECK_NEAR(UICanvas::ScaleFor(landscape, with(Mode::Height)), 800.0f / 1080.0f);
    CHECK_NEAR(UICanvas::ScaleFor(landscape, with(Mode::Width)), 2.0f / 3.0f);
    CHECK_NEAR(UICanvas::ScaleFor(landscape, with(Mode::Shrink)), 2.0f / 3.0f);
    CHECK_NEAR(UICanvas::ScaleFor(landscape, with(Mode::Match, 0.5f)), 0.70273f);
    const glm::vec2 portrait(720.0f, 1280.0f);    // 0.375 across, 1.1852 down
    CHECK_NEAR(UICanvas::ScaleFor(portrait, with(Mode::Height)), 1280.0f / 1080.0f);
    CHECK_NEAR(UICanvas::ScaleFor(portrait, with(Mode::Width)), 0.375f);
    CHECK_MSG(UICanvas::ScaleFor(portrait, with(Mode::Shrink)) < UICanvas::ScaleFor(portrait),
              "a portrait phone no longer gets the 1.19x HUD the height rule gives it");
    CHECK_NEAR(UICanvas::ScaleFor(portrait, with(Mode::Shrink)), 0.375f);
    CHECK_NEAR(UICanvas::ScaleFor(portrait, with(Mode::Match, 0.5f)), 2.0f / 3.0f);

    // Match runs from the width rule to the height rule, and a value outside 0..1 is held to the ends.
    CHECK_NEAR(UICanvas::ScaleFor(landscape, with(Mode::Match, 0.0f)), UICanvas::ScaleFor(landscape, with(Mode::Width)));
    CHECK_NEAR(UICanvas::ScaleFor(landscape, with(Mode::Match, 1.0f)), UICanvas::ScaleFor(landscape, with(Mode::Height)));
    CHECK_NEAR(UICanvas::ScaleFor(landscape, with(Mode::Match, -3.0f)), UICanvas::ScaleFor(landscape, with(Mode::Width)));
    CHECK_NEAR(UICanvas::ScaleFor(landscape, with(Mode::Match, 7.0f)), UICanvas::ScaleFor(landscape, with(Mode::Height)));
    // And one that is not a number is taken as the width end, not passed through into every rectangle of the HUD.
    CHECK_NEAR(UICanvas::ScaleFor(landscape, with(Mode::Match, std::numeric_limits<float>::quiet_NaN())), UICanvas::ScaleFor(landscape, with(Mode::Width)));

    // The references are the game's: a HUD authored at 1280x720.
    {
        UICanvas::UIScaleSettings authored;
        authored.referenceHeight = 720.0f;
        authored.referenceWidth = 1280.0f;
        CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(1920.0f, 1080.0f), authored), 1.5f);
        authored.mode = Mode::Width;
        CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(1920.0f, 1080.0f), authored), 1.5f);
        CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(640.0f, 360.0f), authored), 0.5f);
        // A reference that is not above zero is the default one and not a division by zero.
        authored.referenceWidth = 0.0f;
        CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(1920.0f, 1080.0f), authored), 1.0f);
    }

    // The player's own factor multiplies in last, in every mode; one that is not above zero is ignored.
    {
        UICanvas::UIScaleSettings user;
        user.userScale = 1.5f;
        CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(1920.0f, 1080.0f), user), 1.5f);
        user.mode = Mode::Shrink;
        CHECK_NEAR(UICanvas::ScaleFor(portrait, user), 0.375f * 1.5f);
        user.userScale = 0.0f;
        CHECK_NEAR(UICanvas::ScaleFor(portrait, user), 0.375f);
        user.userScale = -2.0f;
        CHECK_NEAR(UICanvas::ScaleFor(portrait, user), 0.375f);
        user.userScale = std::numeric_limits<float>::quiet_NaN();
        CHECK_NEAR(UICanvas::ScaleFor(portrait, user), 0.375f);
        user.userScale = std::numeric_limits<float>::infinity();
        CHECK_NEAR(UICanvas::ScaleFor(portrait, user), 0.375f);
    }

    // An explicit limit clamps, after the player's factor; zero is no limit at either end.
    {
        UICanvas::UIScaleSettings limits;
        limits.minScale = 0.5f;
        CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(200.0f, 100.0f), limits), 0.5f);
        CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(3840.0f, 2160.0f), limits), 2.0f);
        limits = UICanvas::UIScaleSettings{};
        limits.maxScale = 1.25f;
        CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(3840.0f, 2160.0f), limits), 1.25f);
        CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(1280.0f, 720.0f), limits), 720.0f / 1080.0f);
        limits.userScale = 3.0f;
        CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(1920.0f, 1080.0f), limits), 1.25f);
        CHECK_MSG(UICanvas::ScaleFor(glm::vec2(100.0f, 10000.0f), UICanvas::UIScaleSettings{}) > 9.0f, "no limit by default: 10000 high is 9.26x");
        // A pair given the wrong way round is not an error and not a flip-flop: the minimum is applied first and the maximum last, so the maximum wins.
        limits = UICanvas::UIScaleSettings{};
        limits.minScale = 2.0f;
        limits.maxScale = 1.0f;
        CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(1920.0f, 1080.0f), limits), 1.0f);
        CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(100.0f, 100.0f), limits), 1.0f);
    }

    // A dimension the mode reads that is not a size answers 1, like the one-argument form.
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(0.0f, 0.0f), defaults), 1.0f);
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(100.0f, -5.0f), defaults), 1.0f);
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(-5.0f, 100.0f), with(Mode::Width)), 1.0f);
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(-5.0f, 100.0f), with(Mode::Shrink)), 1.0f);
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(100.0f, 0.0f), with(Mode::Match, 0.5f)), 1.0f);
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(0.0f, 100.0f), with(Mode::Height)), 100.0f / 1080.0f);
}

// S13: ScaleOf is what the two passes call. With nothing published it is the old scale to the bit; with settings in the context it follows them.
static void testScaleOfReadsTheRegistryContext() {
    entt::registry registry;
    const UIRect rect{glm::vec2(300.0f, 100.0f), glm::vec2(1300.0f, 700.0f)};   // 1000 x 600: nothing 16:9 about it
    CHECK_MSG(bitsOf(UICanvas::ScaleOf(registry, rect)) == bitsOf(UICanvas::ScaleFor(rect.size())), "no settings published: the old scale, to the bit");

    UICanvas::UIScaleSettings settings;
    settings.mode = UICanvas::UIScaleSettings::Mode::Width;
    registry.ctx().emplace<UICanvas::UIScaleSettings>(settings);
    CHECK_NEAR(UICanvas::ScaleOf(registry, rect), 1000.0f / 1920.0f);

    registry.ctx().get<UICanvas::UIScaleSettings>().mode = UICanvas::UIScaleSettings::Mode::Shrink;
    registry.ctx().get<UICanvas::UIScaleSettings>().userScale = 2.0f;
    CHECK_NEAR(UICanvas::ScaleOf(registry, rect), 2.0f * 1000.0f / 1920.0f);

    // The rectangle's SIZE decides, not where it sits.
    const UIRect moved{glm::vec2(0.0f), glm::vec2(1000.0f, 600.0f)};
    CHECK_MSG(bitsOf(UICanvas::ScaleOf(registry, moved)) == bitsOf(UICanvas::ScaleOf(registry, rect)), "the same size gives the same scale wherever it sits");
}

// S13 (review pass): the ends of Match ARE the two rules, to the bit (the header says "0 is Width, 1 is Height"), and a size or a reference that is not a finite
// number above zero is never passed through into every rectangle of the HUD. The one deliberate exception is Height with a NaN height, which is the one-argument
// form's own answer and is kept to the bit, as the default settings must be.
static void testMatchEndsAreTheTwoRulesToTheBitAndNonFiniteInputsAreNotPassedThrough() {
    using Mode = UICanvas::UIScaleSettings::Mode;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const auto with = [](Mode mode, float match = 0.0f) {
        UICanvas::UIScaleSettings settings;
        settings.mode = mode;
        settings.match = match;
        return settings;
    };

    // Over a grid of awkward sizes: Match at 0 is Width and at 1 is Height, in every bit (a value outside 0..1 is held to the ends, so it is too).
    const float widths[] = {1.0f, 37.0f, 300.0f, 1280.0f, 1366.0f, 1920.0f, 2560.0f, 3440.0f, 5120.0f, 7.31e6f};
    const float heights[] = {1.0f, 19.0f, 100.0f, 539.0f, 720.0f, 1080.0f, 1440.0f, 2160.0f, 8640.0f, 1.37e6f};
    for (const float w : widths) {
        for (const float h : heights) {
            const glm::vec2 size(w, h);
            const std::string at = " at " + std::to_string(w) + "x" + std::to_string(h);
            CHECK_MSG(bitsOf(UICanvas::ScaleFor(size, with(Mode::Match, 0.0f))) == bitsOf(UICanvas::ScaleFor(size, with(Mode::Width))), "Match at 0 is Width to the bit" + at);
            CHECK_MSG(bitsOf(UICanvas::ScaleFor(size, with(Mode::Match, 1.0f))) == bitsOf(UICanvas::ScaleFor(size, with(Mode::Height))), "Match at 1 is Height to the bit" + at);
            CHECK_MSG(bitsOf(UICanvas::ScaleFor(size, with(Mode::Match, 5.0f))) == bitsOf(UICanvas::ScaleFor(size, with(Mode::Height))), "Match past 1 is Height to the bit" + at);
            CHECK_MSG(bitsOf(UICanvas::ScaleFor(size, with(Mode::Match, -1.0f))) == bitsOf(UICanvas::ScaleFor(size, with(Mode::Width))), "Match below 0 is Width to the bit" + at);
        }
    }
    // Between the ends it is the geometric blend, and not either end.
    {
        const glm::vec2 size(1280.0f, 800.0f);
        const float half = UICanvas::ScaleFor(size, with(Mode::Match, 0.5f));
        CHECK_MSG(half > UICanvas::ScaleFor(size, with(Mode::Width)) && half < UICanvas::ScaleFor(size, with(Mode::Height)), "Match at one half lies strictly between the two rules");
    }

    // A dimension the mode reads that is NaN answers 1 in the three new modes, like one that is zero: not NaN, and not whichever ratio std::min was handed first.
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(nan, 1080.0f), with(Mode::Width)), 1.0f);
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(nan, 1080.0f), with(Mode::Shrink)), 1.0f);
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(100.0f, nan), with(Mode::Shrink)), 1.0f);
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(nan, 100.0f), with(Mode::Match, 0.5f)), 1.0f);
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(100.0f, nan), with(Mode::Match, 0.5f)), 1.0f);
    CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(100.0f, nan), with(Mode::Match, 1.0f)), 1.0f);
    // Height is the old model, and its answer for a NaN is the old function's, bit for bit (nothing a window can supply, and nothing the new rule is allowed to move).
    CHECK_MSG(bitsOf(UICanvas::ScaleFor(glm::vec2(100.0f, nan), with(Mode::Height))) == bitsOf(UICanvas::ScaleFor(glm::vec2(100.0f, nan))),
              "Height with a NaN height is the one-argument form's answer, to the bit");

    // A reference that is infinite would make every scale zero: it is the default reference, like one that is zero, a negative or a NaN.
    {
        UICanvas::UIScaleSettings settings;
        settings.referenceHeight = inf;
        CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(1920.0f, 540.0f), settings), 0.5f);
        settings.mode = Mode::Width;
        settings.referenceWidth = inf;
        CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(960.0f, 540.0f), settings), 0.5f);
        settings.mode = Mode::Shrink;
        settings.referenceWidth = nan;
        settings.referenceHeight = -inf;
        CHECK_NEAR(UICanvas::ScaleFor(glm::vec2(960.0f, 540.0f), settings), 0.5f);
    }
    // Every kind of reference that is not a number above zero is the default one, to the bit, in every mode that reads it, whichever of the two it is: zero (which a division
    // would make infinite), minus zero, a negative, a NaN and an infinity of either sign.
    for (const float bad : {0.0f, -0.0f, -1.0f, -1080.0f, nan, inf, -inf}) {
        for (const Mode mode : {Mode::Height, Mode::Width, Mode::Shrink, Mode::Match}) {
            for (const glm::vec2 size : {glm::vec2(1280.0f, 800.0f), glm::vec2(720.0f, 1280.0f), glm::vec2(3440.0f, 1440.0f)}) {
                const UICanvas::UIScaleSettings plain = with(mode, 0.3f);
                UICanvas::UIScaleSettings badHeight = plain;
                badHeight.referenceHeight = bad;
                UICanvas::UIScaleSettings badWidth = plain;
                badWidth.referenceWidth = bad;
                UICanvas::UIScaleSettings neither = plain;
                neither.referenceHeight = bad;
                neither.referenceWidth = bad;
                const std::string at = " (a reference of " + std::to_string(bad) + ", mode " + std::to_string(static_cast<int>(mode)) + " at " + std::to_string(size.x) + "x" + std::to_string(size.y) + ")";
                CHECK_MSG(bitsOf(UICanvas::ScaleFor(size, badHeight)) == bitsOf(UICanvas::ScaleFor(size, plain)), "a bad reference height is the default one" + at);
                CHECK_MSG(bitsOf(UICanvas::ScaleFor(size, badWidth)) == bitsOf(UICanvas::ScaleFor(size, plain)), "a bad reference width is the default one" + at);
                CHECK_MSG(bitsOf(UICanvas::ScaleFor(size, neither)) == bitsOf(UICanvas::ScaleFor(size, plain)), "and so are two bad ones" + at);
            }
        }
    }
}

// S13: a HUD laid out at two window shapes under each scale model, against numbers worked out by hand (the oracle is arithmetic done outside the engine, not a
// second call of it): a row of two panels (200 and 100 wide, 60 tall, 10 apart) hung 24 in from the bottom-right corner.
static void testALayoutIsPinnedAtTwoWindowShapesUnderEachScaleModel() {
    using Mode = UICanvas::UIScaleSettings::Mode;
    struct Row {
        glm::vec2 window;
        Mode mode;
        float match;
        float a[4];
        float b[4];
    };
    const Row rows[] = {
        {{1280.0f, 800.0f}, Mode::Height, 0.0f, {1032.593f, 737.778f, 1180.741f, 782.222f}, {1188.148f, 737.778f, 1262.222f, 782.222f}},
        {{1280.0f, 800.0f}, Mode::Width, 0.0f, {1057.333f, 744.0f, 1190.667f, 784.0f}, {1197.333f, 744.0f, 1264.0f, 784.0f}},
        {{1280.0f, 800.0f}, Mode::Shrink, 0.0f, {1057.333f, 744.0f, 1190.667f, 784.0f}, {1197.333f, 744.0f, 1264.0f, 784.0f}},
        {{1280.0f, 800.0f}, Mode::Match, 0.5f, {1045.289f, 740.971f, 1185.834f, 783.135f}, {1192.862f, 740.971f, 1263.135f, 783.135f}},
        {{720.0f, 1280.0f}, Mode::Height, 0.0f, {324.148f, 1180.444f, 561.185f, 1251.556f}, {573.037f, 1180.444f, 691.556f, 1251.556f}},
        {{720.0f, 1280.0f}, Mode::Width, 0.0f, {594.75f, 1248.5f, 669.75f, 1271.0f}, {673.5f, 1248.5f, 711.0f, 1271.0f}},
        {{720.0f, 1280.0f}, Mode::Shrink, 0.0f, {594.75f, 1248.5f, 669.75f, 1271.0f}, {673.5f, 1248.5f, 711.0f, 1271.0f}},
        {{720.0f, 1280.0f}, Mode::Match, 0.5f, {497.333f, 1224.0f, 630.667f, 1264.0f}, {637.333f, 1224.0f, 704.0f, 1264.0f}},
    };
    for (const Row& row : rows) {
        entt::registry registry;
        UICanvas::UIScaleSettings settings;
        settings.mode = row.mode;
        settings.match = row.match;
        registry.ctx().emplace<UICanvas::UIScaleSettings>(settings);

        const auto stack = registry.create();
        auto& group = registry.emplace<UIStackComponent>(stack);
        group.horizontal = true;
        group.anchor = UIAnchor::BottomRight;
        group.offset = glm::vec2(24.0f, 24.0f);
        group.spacing = 10.0f;
        entt::entity panels[2];
        const float widths[2] = {200.0f, 100.0f};
        for (int i = 0; i < 2; ++i) {
            panels[i] = registry.create();
            registry.emplace<UIPanelComponent>(panels[i]).size = glm::vec2(widths[i], 60.0f);
            registry.emplace<HierarchyComponent>(panels[i]).parent = stack;
            registry.emplace<UIOrderComponent>(panels[i]).order = i;
        }

        const UIRect rect{glm::vec2(0.0f), row.window};
        const UICanvas::StackedLayout layout = UISystem::LayoutStacks(registry, rect, nullptr, UICanvas::ScaleOf(registry, rect));
        const std::string where = std::to_string(static_cast<int>(row.window.x)) + "x" + std::to_string(static_cast<int>(row.window.y)) + " mode " +
                                  std::to_string(static_cast<int>(row.mode));
        for (int i = 0; i < 2; ++i) {
            CHECK_MSG(layout.rects.count(panels[i]) == 1, "both panels were placed at " + where);
            if (layout.rects.count(panels[i]) == 0) continue;
            const UIRect got = layout.rects.at(panels[i]);
            const float* want = i == 0 ? row.a : row.b;
            const bool same = test::nearly(got.min.x, want[0], 0.01f) && test::nearly(got.min.y, want[1], 0.01f) &&
                              test::nearly(got.max.x, want[2], 0.01f) && test::nearly(got.max.y, want[3], 0.01f);
            CHECK_MSG(same, "panel " + std::to_string(i) + " at " + where + ": got " + std::to_string(got.min.x) + "," + std::to_string(got.min.y) + " to " +
                                std::to_string(got.max.x) + "," + std::to_string(got.max.y));
        }
    }
}

static void testTopLeftOffsetsInwardFromTheCorner() {
    const UIRect r = UICanvas::Place(UIAnchor::TopLeft, glm::vec2(24.0f, 16.0f),
                                     glm::vec2(200.0f, 40.0f), fullHd());
    CHECK_NEAR(r.min.x, 24.0f);
    CHECK_NEAR(r.min.y, 16.0f);
    CHECK_NEAR(r.max.x, 224.0f);
    CHECK_NEAR(r.max.y, 56.0f);
}

static void testBottomRightOffsetsInwardToo() {
    // The same offset must mean "in from the corner" at every anchor. Adding it
    // blindly pushes a bottom-right element off the bottom-right of the screen,
    // which is the classic anchor bug and is invisible until someone plays at
    // a different resolution.
    const UIRect r = UICanvas::Place(UIAnchor::BottomRight, glm::vec2(24.0f, 16.0f),
                                     glm::vec2(200.0f, 40.0f), fullHd());
    CHECK_NEAR(r.max.x, 1920.0f - 24.0f);
    CHECK_NEAR(r.max.y, 1080.0f - 16.0f);
    CHECK_NEAR(r.min.x, 1920.0f - 24.0f - 200.0f);
    CHECK_NEAR(r.min.y, 1080.0f - 16.0f - 40.0f);
}

static void testTopRightIsInwardHorizontallyAndDownwardVertically() {
    const UIRect r = UICanvas::Place(UIAnchor::TopRight, glm::vec2(30.0f, 20.0f),
                                     glm::vec2(100.0f, 50.0f), fullHd());
    CHECK_NEAR(r.max.x, 1920.0f - 30.0f);
    CHECK_NEAR(r.min.y, 20.0f);
}

static void testCentreIsCentredOnItsOwnMiddle() {
    // A centred element must be centred on the element, not have its top-left
    // corner at the middle of the screen.
    const UIRect r = UICanvas::Place(UIAnchor::Center, glm::vec2(0.0f, 0.0f),
                                     glm::vec2(200.0f, 100.0f), fullHd());
    CHECK_NEAR(r.min.x, 960.0f - 100.0f);
    CHECK_NEAR(r.min.y, 540.0f - 50.0f);
    CHECK_NEAR(r.max.x, 960.0f + 100.0f);
    CHECK_NEAR(r.max.y, 540.0f + 50.0f);
}

static void testCentreStaysCentredAtEveryScreenSize() {
    // A crosshair is the case that matters: it has to be on the middle pixel
    // whatever the window is.
    for (const glm::vec2 size : { glm::vec2(1280.0f, 720.0f),
                                  glm::vec2(1920.0f, 1080.0f),
                                  glm::vec2(3840.0f, 2160.0f),
                                  glm::vec2(800.0f, 1200.0f) }) {
        const UIRect screen{ glm::vec2(0.0f), size };
        const UIRect r = UICanvas::Place(UIAnchor::Center, glm::vec2(0.0f),
                                         glm::vec2(20.0f, 20.0f), screen);
        const glm::vec2 middle = (r.min + r.max) * 0.5f;
        CHECK_MSG(test::nearly(middle.x, size.x * 0.5f, 0.01f),
                  "centre drifted horizontally at " + std::to_string(size.x));
        CHECK_MSG(test::nearly(middle.y, size.y * 0.5f, 0.01f),
                  "centre drifted vertically at " + std::to_string(size.y));
    }
}

static void testTopCentreCentresHorizontallyAndHangsFromTheTop() {
    const UIRect r = UICanvas::Place(UIAnchor::TopCenter, glm::vec2(0.0f, 40.0f),
                                     glm::vec2(400.0f, 60.0f), fullHd());
    CHECK_NEAR((r.min.x + r.max.x) * 0.5f, 960.0f);
    CHECK_NEAR(r.min.y, 40.0f);
}

static void testBottomCentreHangsFromTheBottom() {
    const UIRect r = UICanvas::Place(UIAnchor::BottomCenter, glm::vec2(0.0f, 40.0f),
                                     glm::vec2(400.0f, 60.0f), fullHd());
    CHECK_NEAR((r.min.x + r.max.x) * 0.5f, 960.0f);
    CHECK_NEAR(r.max.y, 1080.0f - 40.0f);
}

static void testLayoutIsRelativeToTheGivenRectNotTheWindow() {
    // In the editor the game occupies a panel, not the window. A HUD that
    // anchored to the window would sit outside the viewport it belongs to, and
    // would move when a panel was resized.
    const UIRect screen = panel();
    const UIRect r = UICanvas::Place(UIAnchor::TopLeft, glm::vec2(10.0f, 10.0f),
                                     glm::vec2(50.0f, 50.0f), screen);
    CHECK_NEAR(r.min.x, 310.0f);
    CHECK_NEAR(r.min.y, 110.0f);

    const UIRect corner = UICanvas::Place(UIAnchor::BottomRight, glm::vec2(10.0f, 10.0f),
                                          glm::vec2(50.0f, 50.0f), screen);
    CHECK_NEAR(corner.max.x, 1290.0f);
    CHECK_NEAR(corner.max.y, 690.0f);
}

static void testEveryAnchorStaysInsideTheScreen() {
    // With a sane offset and a small element, nothing should land outside the
    // rectangle it is anchored to - at any anchor.
    const UIRect screen = fullHd();
    for (uint8_t i = 0; i <= static_cast<uint8_t>(UIAnchor::BottomRight); ++i) {
        const auto anchor = static_cast<UIAnchor>(i);
        const UIRect r = UICanvas::Place(anchor, glm::vec2(20.0f, 20.0f),
                                         glm::vec2(100.0f, 40.0f), screen);
        const std::string which = "anchor " + std::to_string(i);
        CHECK_MSG(r.min.x >= screen.min.x - 0.01f, which + " ran off the left");
        CHECK_MSG(r.min.y >= screen.min.y - 0.01f, which + " ran off the top");
        CHECK_MSG(r.max.x <= screen.max.x + 0.01f, which + " ran off the right");
        CHECK_MSG(r.max.y <= screen.max.y + 0.01f, which + " ran off the bottom");
    }
}

static void testFillTakesTheLeftPortion() {
    const UIRect bar{ glm::vec2(100.0f, 50.0f), glm::vec2(300.0f, 70.0f) };

    const UIRect half = UICanvas::FillHorizontal(bar, 0.5f);
    CHECK_NEAR(half.min.x, 100.0f);
    CHECK_NEAR(half.max.x, 200.0f);
    CHECK_MSG(test::nearly(half.max.y, 70.0f), "a bar must not change height as it empties");

    const UIRect full = UICanvas::FillHorizontal(bar, 1.0f);
    CHECK_NEAR(full.max.x, 300.0f);
}

static void testFillClampsOutOfRangeValues() {
    // Health goes negative in the same frame the death handler runs, and a
    // negative width draws a rectangle that extends to the left of the bar.
    const UIRect bar{ glm::vec2(100.0f, 50.0f), glm::vec2(300.0f, 70.0f) };

    const UIRect empty = UICanvas::FillHorizontal(bar, -3.0f);
    CHECK_NEAR(empty.max.x, 100.0f);
    CHECK_MSG(empty.max.x >= empty.min.x, "an empty bar must not have negative width");

    const UIRect over = UICanvas::FillHorizontal(bar, 4.0f);
    CHECK_MSG(test::nearly(over.max.x, 300.0f),
              "an overfull bar must stop at its own right edge, not run past it");
}

// --- interaction ------------------------------------------------------------
//
// Whether a press counts as a click is the whole of a button, and every way of
// getting it wrong still produces something that looks like it works: a menu
// that fires whatever you happen to release over, a button that arms itself
// when you drag a held pointer across it, one that cannot be cancelled once
// pressed. None of that shows up in a screenshot.

namespace {

// The rectangle used by every interaction test.
UIRect testButton() {
    return { glm::vec2(100.0f, 100.0f), glm::vec2(300.0f, 160.0f) };
}

const glm::vec2 kInside(200.0f, 130.0f);
const glm::vec2 kOutside(600.0f, 400.0f);

// One frame of pointer input. `wasDown` is threaded by the caller, exactly as
// UISystem threads it from the previous frame.
UICanvas::UIPointer pointerAt(const glm::vec2& position, bool down, bool wasDown,
                              bool active = true) {
    UICanvas::UIPointer pointer;
    pointer.position = position;
    pointer.down = down;
    pointer.wasDown = wasDown;
    pointer.active = active;
    return pointer;
}

} // namespace

static void testHoverWithoutPressing() {
    const UICanvas::UIButtonState state =
        UICanvas::UpdateButton({}, testButton(), pointerAt(kInside, false, false));

    CHECK(state.hovered);
    CHECK(!state.pressed);
    CHECK(!state.clicked);
}

static void testPointerOutsideIsNotHovered() {
    const UICanvas::UIButtonState state =
        UICanvas::UpdateButton({}, testButton(), pointerAt(kOutside, false, false));
    CHECK(!state.hovered);
}

static void testPressAndReleaseInsideClicksOnce() {
    const UIRect rect = testButton();

    const auto pressed = UICanvas::UpdateButton({}, rect, pointerAt(kInside, true, false));
    CHECK_MSG(pressed.pressed, "pressing on the button must arm it");
    CHECK_MSG(!pressed.clicked, "the click belongs to the release, not the press");

    const auto held = UICanvas::UpdateButton(pressed, rect, pointerAt(kInside, true, true));
    CHECK(held.pressed);
    CHECK(!held.clicked);

    const auto released = UICanvas::UpdateButton(held, rect, pointerAt(kInside, false, true));
    CHECK_MSG(released.clicked, "releasing over the button must click it");
    CHECK(!released.pressed);

    // Exactly one frame. A click that stays true is a menu button that fires
    // every frame the player leaves the pointer where it is.
    const auto after = UICanvas::UpdateButton(released, rect, pointerAt(kInside, false, false));
    CHECK_MSG(!after.clicked, "a click must last exactly one frame");
}

static void testReleasingAwayFromTheButtonDoesNotClick() {
    const UIRect rect = testButton();

    const auto pressed = UICanvas::UpdateButton({}, rect, pointerAt(kInside, true, false));
    const auto draggedOff = UICanvas::UpdateButton(pressed, rect, pointerAt(kOutside, true, true));

    CHECK_MSG(draggedOff.pressed,
              "dragging off a held button keeps the press, so sliding back on works");
    CHECK(!draggedOff.hovered);

    const auto released = UICanvas::UpdateButton(draggedOff, rect, pointerAt(kOutside, false, true));
    CHECK_MSG(!released.clicked,
              "letting go away from the button is how a player cancels; it must not click");
}

static void testDraggingBackOnStillClicks() {
    const UIRect rect = testButton();

    const auto pressed = UICanvas::UpdateButton({}, rect, pointerAt(kInside, true, false));
    const auto off = UICanvas::UpdateButton(pressed, rect, pointerAt(kOutside, true, true));
    const auto back = UICanvas::UpdateButton(off, rect, pointerAt(kInside, true, true));
    const auto released = UICanvas::UpdateButton(back, rect, pointerAt(kInside, false, true));

    CHECK_MSG(released.clicked,
              "sliding off a button and back on before releasing must still click it");
}

static void testDraggingOntoAButtonWhileHeldDoesNotPressIt() {
    // The pointer went down somewhere else entirely. Without a press edge this
    // button would arm itself as the pointer crossed it, so dragging across a
    // menu would trigger every button on the way.
    const UIRect rect = testButton();

    const auto crossing = UICanvas::UpdateButton({}, rect, pointerAt(kInside, true, true));
    CHECK(crossing.hovered);
    CHECK_MSG(!crossing.pressed, "a press that began elsewhere must not arm this button");

    const auto released = UICanvas::UpdateButton(crossing, rect, pointerAt(kInside, false, true));
    CHECK_MSG(!released.clicked, "and it must not click when the pointer is let go over it");
}

static void testAnInactivePointerDoesNothing() {
    // The editor has a panel over the viewport, or the game has released the
    // mouse. Everything stops, including a press already in flight.
    const UIRect rect = testButton();

    const auto pressed = UICanvas::UpdateButton({}, rect, pointerAt(kInside, true, false));
    CHECK(pressed.pressed);

    const auto blocked =
        UICanvas::UpdateButton(pressed, rect, pointerAt(kInside, true, true, /*active=*/false));
    CHECK_MSG(!blocked.hovered && !blocked.pressed && !blocked.clicked,
              "an inactive pointer must not hover, press or click");

    const auto released =
        UICanvas::UpdateButton(blocked, rect, pointerAt(kInside, false, true));
    CHECK_MSG(!released.clicked,
              "a press interrupted by something taking the pointer must not fire later");
}

static void testContainsIncludesTheEdges() {
    const UIRect rect = testButton();

    CHECK(UICanvas::Contains(rect, rect.min));
    CHECK(UICanvas::Contains(rect, rect.max));
    CHECK(UICanvas::Contains(rect, glm::vec2(rect.min.x, rect.max.y)));
    CHECK(!UICanvas::Contains(rect, glm::vec2(rect.min.x - 0.5f, rect.min.y)));
    CHECK(!UICanvas::Contains(rect, glm::vec2(rect.max.x + 0.5f, rect.max.y)));
}

// --- typing -----------------------------------------------------------------
//
// A name box looks like the simplest widget there is and is the one place in
// the UI where UTF-8 has to be got right: every edit is a splice into a
// std::string, and a splice made in the middle of a character produces a value
// the font will not draw and the script ABI must not hand to a plugin.

namespace {

UICanvas::UIKeyboard typed(const unsigned int* characters, int count) {
    UICanvas::UIKeyboard keyboard;
    keyboard.characters = characters;
    keyboard.characterCount = count;
    return keyboard;
}

// Applies one frame and returns the new state, so a case reads as a sequence of
// keystrokes rather than as bookkeeping.
UICanvas::UITextEditState apply(UICanvas::UITextEditState state, std::string& value,
                                int maxLength, const UICanvas::UIKeyboard& keyboard) {
    return UICanvas::EditText(state, value, maxLength, keyboard);
}

} // namespace

static void testTypingInsertsAtTheCaret() {
    std::string value = "Ivan";
    UICanvas::UITextEditState state{};
    state.caret = 2;

    const unsigned int characters[] = { 'X' };
    state = apply(state, value, 0, typed(characters, 1));

    CHECK_MSG(value == "IvXan", value);
    CHECK_EQ(state.caret, 3);
}

static void testBackspaceRemovesAWholeCharacterNotAByte() {
    // The failure this exists for: erasing one byte of a two-byte letter leaves
    // a lone continuation byte, which is not valid UTF-8. The box then draws a
    // replacement glyph nobody typed, and getText hands the plugin a broken
    // string with no way to know.
    std::string value = "caf\xC3\xA9";        // "café", six bytes, four characters
    CHECK_EQ(value.size(), size_t{5});

    UICanvas::UITextEditState state{};
    state.caret = static_cast<int>(value.size());

    UICanvas::UIKeyboard keyboard;
    keyboard.backspace = true;
    state = apply(state, value, 0, keyboard);

    CHECK_MSG(value == "caf", value);
    CHECK_MSG(state.caret == 3, "and the caret follows it, still on a boundary");
}

static void testMaxLengthCountsCharactersNotBytes() {
    // A field authored to hold three that took three plain letters but only one
    // accented one would be a bug report, not a design: the author counted what
    // they can see.
    std::string value;
    UICanvas::UITextEditState state{};

    const unsigned int accented[] = { 0x00E9u, 0x00E9u, 0x00E9u, 0x00E9u };  // é é é é
    state = apply(state, value, 3, typed(accented, 4));

    CHECK_MSG(value == "\xC3\xA9\xC3\xA9\xC3\xA9",
              "three characters, even though they are six bytes");
    CHECK_MSG(value.size() == size_t{6}, "and the fourth was refused, not truncated");
    CHECK_EQ(state.caret, 6);
}

static void testTheCaretMovesByCharacters() {
    std::string value = "\xC3\xA9""x";        // "éx": two characters, three bytes
    UICanvas::UITextEditState state{};
    state.caret = 0;

    UICanvas::UIKeyboard right;
    right.caretRight = true;
    state = apply(state, value, 0, right);
    CHECK_MSG(state.caret == 2, "one arrow press steps over the WHOLE two-byte letter");

    UICanvas::UIKeyboard left;
    left.caretLeft = true;
    state = apply(state, value, 0, left);
    CHECK_EQ(state.caret, 0);

    UICanvas::UIKeyboard end;
    end.caretEnd = true;
    state = apply(state, value, 0, end);
    CHECK_EQ(state.caret, 3);
}

static void testControlCodesAreNotCharacters() {
    // GLFW's character callback does not deliver these, but the ABI's setText
    // and a future paste path can, and a tab or a newline inside a one-line box
    // draws as a hole.
    std::string value;
    UICanvas::UITextEditState state{};

    const unsigned int characters[] = { '\n', '\t', 0x7Fu, 0xD800u, 0x110000u, 'A' };
    state = apply(state, value, 0, typed(characters, 6));

    CHECK_MSG(value == "A", "only the one that is a character survives");
}

static void testAnInactiveKeyboardChangesNothing() {
    // Something else has the keyboard - an ImGui box in the inspector. The
    // field keeps its focus and its caret and simply hears nothing, because
    // losing what was typed so far would be worse than not accepting more.
    std::string value = "Iva";
    UICanvas::UITextEditState state{};
    state.caret = 3;

    const unsigned int characters[] = { 'n' };
    UICanvas::UIKeyboard keyboard = typed(characters, 1);
    keyboard.backspace = true;
    keyboard.submit = true;
    keyboard.active = false;

    state = apply(state, value, 0, keyboard);
    CHECK_MSG(value == "Iva", "nothing typed and nothing erased");
    CHECK_EQ(state.caret, 3);
    CHECK_MSG(!state.submitted, "and no submit, or a menu would answer itself");
}

static void testEnterAndEscapeAreOneFrameFlags() {
    std::string value = "Ivan";
    UICanvas::UITextEditState state{};
    state.caret = 4;

    UICanvas::UIKeyboard enter;
    enter.submit = true;
    state = apply(state, value, 0, enter);
    CHECK_MSG(state.submitted, "Enter reports a submit");
    CHECK_MSG(value == "Ivan", "and does not touch the value");

    // Carried into a frame where nothing was pressed, a submit would be
    // answered again every frame until the next keystroke.
    state = apply(state, value, 0, UICanvas::UIKeyboard{});
    CHECK_MSG(!state.submitted, "exactly one frame, like a button's click");

    UICanvas::UIKeyboard escape;
    escape.cancel = true;
    state = apply(state, value, 0, escape);
    CHECK_MSG(state.cancelled, "Escape reports a cancel");
    CHECK_MSG(value == "Ivan",
              "and leaves the text alone - a mistyped key must not be unrecoverable");
}

// --- projecting a world point onto the screen -----------------------------
//
// World-space labels - a name plate over a unit, a floating damage number -
// had no expression at all, and three of a Wolf Brigade unit's five drawables
// are world-space UI. The arithmetic is small and every part of it has a sign
// that can be wrong in a way that still produces a plausible picture, so it is
// checked against a camera whose answers are known by construction.

static CameraComponent projectionCamera(bool orthographic) {
    CameraComponent cam;
    cam.aspect = 1.0f;
    cam.nearPlane = 0.1f;
    cam.farPlane = 100.0f;
    cam.position = glm::vec3(0.0f, 0.0f, 5.0f);
    cam.yaw = -90.0f;
    cam.pitch = 0.0f;
    if (orthographic) {
        cam.projection = CameraComponent::Projection::Orthographic;
        cam.orthoHeight = 10.0f;
    }
    cam.updateCameraVectors();
    return cam;
}

static glm::mat4 viewProjOf(const CameraComponent& cam) {
    return cam.getProjectionMatrix() * cam.getViewMatrix();
}

static void testTheCentreOfTheWorldLandsInTheCentreOfTheScreen() {
    const CameraComponent cam = projectionCamera(false);
    const UIRect screen{glm::vec2(0.0f, 0.0f), glm::vec2(800.0f, 600.0f)};

    glm::vec3 out(0.0f);
    CHECK_MSG(UICanvas::ProjectToScreen(viewProjOf(cam), glm::vec3(0.0f), screen, out),
              "a point straight ahead must project");
    CHECK_NEAR(out.x, 400.0f);
    CHECK_NEAR(out.y, 300.0f);
}

static void testUpInTheWorldIsUpOnTheScreen() {
    // The one that is easy to get backwards and impossible to unsee once it is.
    // Vulkan clip space has +Y DOWN and the projection already negates its Y
    // row for that, so ProjectToScreen must NOT flip again - which is the same
    // double-negation that mirrored picking about the horizontal centreline.
    const CameraComponent cam = projectionCamera(false);
    const UIRect screen{glm::vec2(0.0f, 0.0f), glm::vec2(800.0f, 600.0f)};

    glm::vec3 above(0.0f);
    glm::vec3 below(0.0f);
    CHECK(UICanvas::ProjectToScreen(viewProjOf(cam), glm::vec3(0.0f, 1.0f, 0.0f), screen, above));
    CHECK(UICanvas::ProjectToScreen(viewProjOf(cam), glm::vec3(0.0f, -1.0f, 0.0f), screen, below));

    CHECK_MSG(above.y < below.y,
              "a point higher in the world must land higher on the screen, meaning a SMALLER row");
    CHECK_NEAR(above.x, 400.0f);
}

static void testAPointBehindTheCameraIsRefused() {
    // It still HAS coordinates, and they are the mirrored ones in front. A
    // caller that ignores the result draws a name plate for a unit that is off
    // behind its shoulder.
    const CameraComponent cam = projectionCamera(false);
    const UIRect screen{glm::vec2(0.0f, 0.0f), glm::vec2(800.0f, 600.0f)};

    glm::vec3 out(0.0f);
    CHECK_MSG(!UICanvas::ProjectToScreen(viewProjOf(cam), glm::vec3(0.0f, 0.0f, 20.0f), screen, out),
              "a point behind the camera must be refused, not placed");

    // And the control: the same point in FRONT is accepted, so the refusal is
    // about direction rather than about the function never working.
    CHECK_MSG(UICanvas::ProjectToScreen(viewProjOf(cam), glm::vec3(0.0f, 0.0f, -20.0f), screen, out),
              "a point in front must still project");
}

static void testOrthographicProjectsTooAndSpansTheAuthoredHeight() {
    // Orthographic keeps w at 1, so the behind-the-camera test cannot be a
    // w check alone - it has to look at depth as well, or a label behind an
    // orthographic camera is placed happily.
    const CameraComponent cam = projectionCamera(true);
    const UIRect screen{glm::vec2(0.0f, 0.0f), glm::vec2(800.0f, 600.0f)};
    const glm::mat4 vp = viewProjOf(cam);

    glm::vec3 top(0.0f);
    glm::vec3 bottom(0.0f);
    CHECK(UICanvas::ProjectToScreen(vp, glm::vec3(0.0f, 5.0f, 0.0f), screen, top));
    CHECK(UICanvas::ProjectToScreen(vp, glm::vec3(0.0f, -5.0f, 0.0f), screen, bottom));

    // orthoHeight is 10, so plus and minus five are exactly the top and bottom
    // edges of an 800x600 screen.
    CHECK_NEAR(top.y, 0.0f);
    CHECK_NEAR(bottom.y, 600.0f);

    glm::vec3 behind(0.0f);
    CHECK_MSG(!UICanvas::ProjectToScreen(vp, glm::vec3(0.0f, 0.0f, 20.0f), screen, behind),
              "an orthographic camera must refuse what is behind it too, where w cannot say so");
}

static void testTheScreenRectIsAnOffsetNotAnAssumption() {
    // The HUD is drawn against the viewport panel in the editor, which does not
    // start at the window origin. A projection that assumed (0,0) would put
    // every label up and left by the dock width.
    const CameraComponent cam = projectionCamera(false);
    const UIRect offset{glm::vec2(100.0f, 50.0f), glm::vec2(900.0f, 650.0f)};

    glm::vec3 out(0.0f);
    CHECK(UICanvas::ProjectToScreen(viewProjOf(cam), glm::vec3(0.0f), offset, out));
    CHECK_NEAR(out.x, 500.0f);
    CHECK_NEAR(out.y, 350.0f);
}

// --- stacking ---------------------------------------------------------------
//
// Every element placed itself from an anchor and an offset, so an author
// computed every position by hand and re-computed them all whenever anything
// changed size. Wolf Brigade uses six VBoxContainers, five HBoxContainers and
// four CenterContainers - fifteen of its sixteen container uses are a stack
// with an anchor.

// A screen exactly the reference height, so scale is 1 and authored units are
// pixels. Every expected number below is then arithmetic anyone can redo.
static UIRect unitScaleScreen() {
    return UIRect{glm::vec2(0.0f, 0.0f), glm::vec2(1920.0f, 1080.0f)};
}

static void testAVerticalStackAdvancesByHeightPlusSpacing() {
    const std::vector<glm::vec2> sizes{{100.0f, 20.0f}, {100.0f, 30.0f}, {100.0f, 40.0f}};
    const std::vector<UIRect> rects =
        UICanvas::LayoutStack(sizes, false, 10.0f, UIAnchor::TopLeft, glm::vec2(0.0f),
                              unitScaleScreen());

    CHECK_EQ(rects.size(), size_t{3});
    CHECK_NEAR(rects[0].min.y, 0.0f);
    CHECK_NEAR(rects[1].min.y, 30.0f);          // 20 + 10
    CHECK_NEAR(rects[2].min.y, 70.0f);          // 20 + 10 + 30 + 10
    CHECK_NEAR(rects[2].max.y, 110.0f);

    // Spacing goes BETWEEN, not after: three items have two gaps. A stack that
    // trails a gap is half a gap off centre and looks like nothing is wrong.
    CHECK_MSG(rects[2].max.y - rects[0].min.y == 110.0f,
              "three items and two gaps, not three gaps");
}

static void testAHorizontalStackAdvancesAlongX() {
    const std::vector<glm::vec2> sizes{{50.0f, 20.0f}, {70.0f, 20.0f}};
    const std::vector<UIRect> rects =
        UICanvas::LayoutStack(sizes, true, 8.0f, UIAnchor::TopLeft, glm::vec2(0.0f),
                              unitScaleScreen());

    CHECK_NEAR(rects[0].min.x, 0.0f);
    CHECK_NEAR(rects[1].min.x, 58.0f);          // 50 + 8
    CHECK_NEAR(rects[0].min.y, rects[1].min.y);
}

static void testCentringCentresTheGroupNotEachChild() {
    // The mistake this is written against: anchoring each child independently
    // centres every child on the same point, so they land on top of one another
    // and it looks like the layout did nothing at all.
    // Spacing is NON-ZERO on purpose. With zero spacing this test cannot tell a
    // correct block size from one that trails a gap after the last child, and a
    // trailing gap is off-centre by half a gap - which is exactly the kind of
    // wrong that looks fine until someone measures it.
    const std::vector<glm::vec2> sizes{{200.0f, 40.0f}, {200.0f, 40.0f}, {200.0f, 40.0f}};
    const std::vector<UIRect> rects =
        UICanvas::LayoutStack(sizes, false, 10.0f, UIAnchor::Center, glm::vec2(0.0f),
                              unitScaleScreen());

    CHECK_MSG(rects[0].min.y != rects[1].min.y, "children must not share a row");

    // Three 40-tall children with two 10 gaps is 140. Centred in 1080 that
    // spans 470..610, and the middle of what is actually drawn must be 540.
    const float top = rects[0].min.y;
    const float bottom = rects[2].max.y;
    CHECK_NEAR(bottom - top, 140.0f);
    CHECK_NEAR((top + bottom) * 0.5f, 540.0f);
}

static void testTheCrossAxisIsCentredSoARowOfMixedHeightsLinesUp() {
    const std::vector<glm::vec2> sizes{{40.0f, 20.0f}, {40.0f, 60.0f}};
    const std::vector<UIRect> rects =
        UICanvas::LayoutStack(sizes, true, 0.0f, UIAnchor::TopLeft, glm::vec2(0.0f),
                              unitScaleScreen());

    const float shortMid = (rects[0].min.y + rects[0].max.y) * 0.5f;
    const float tallMid = (rects[1].min.y + rects[1].max.y) * 0.5f;
    CHECK_NEAR(shortMid, tallMid);
}

static void testTheStackScalesWithTheScreenLikeEverythingElse() {
    // Authored units, not pixels. A menu authored at 1080 has to be the same
    // fraction of a 4K screen, or the HUD and the containers disagree about
    // what a unit means - which is worse than either convention alone.
    const std::vector<glm::vec2> sizes{{100.0f, 50.0f}, {100.0f, 50.0f}};

    const UIRect small = unitScaleScreen();
    const UIRect large{glm::vec2(0.0f, 0.0f), glm::vec2(3840.0f, 2160.0f)};

    const auto a = UICanvas::LayoutStack(sizes, false, 10.0f, UIAnchor::TopLeft,
                                         glm::vec2(0.0f), small);
    const auto b = UICanvas::LayoutStack(sizes, false, 10.0f, UIAnchor::TopLeft,
                                         glm::vec2(0.0f), large);

    CHECK_NEAR(b[1].min.y, a[1].min.y * 2.0f);
    CHECK_NEAR(b[0].max.y - b[0].min.y, (a[0].max.y - a[0].min.y) * 2.0f);
}

static void testAnEmptyStackIsEmptyRatherThanAPoint() {
    const std::vector<UIRect> rects =
        UICanvas::LayoutStack({}, false, 8.0f, UIAnchor::Center, glm::vec2(0.0f),
                              unitScaleScreen());
    CHECK_EQ(rects.size(), size_t{0});
}

// --- A stack at a scale other than 1 -------------------------------------
//
// LayoutStack handed Place() the block in authored units and the offset
// unscaled, and Place works in pixels. At a 1080-pixel-tall window the two are
// the same number, and every test above runs there or anchors TopLeft with no
// offset, where the block's size never enters the arithmetic. So the stack was
// placed correctly at exactly the one height anybody checked. The scales below
// are 2 and 0.5 so every expected pixel is exact in a float.

static bool sameRect(const UIRect& a, const UIRect& b) {
    return test::nearly(a.min.x, b.min.x) && test::nearly(a.min.y, b.min.y) &&
           test::nearly(a.max.x, b.max.x) && test::nearly(a.max.y, b.max.y);
}

static std::string describe(const UIRect& r) {
    return std::to_string(r.min.x) + "," + std::to_string(r.min.y) + " .. " +
           std::to_string(r.max.x) + "," + std::to_string(r.max.y);
}

static void testAOneChildStackLandsWhereOneElementWouldAtEveryAnchorAndScale() {
    // The contract the stack's own comment claims: a block sits where a single
    // element of its size would. Checked for all nine anchors, against both the
    // screen overload (scale 2, derived from 2160 tall) and the area overload
    // (an inset rect at an explicit 0.5), since each has its own way of getting
    // the scale wrong.
    const glm::vec2 size(100.0f, 40.0f);
    const glm::vec2 offset(24.0f, 16.0f);
    const UIRect uhd{glm::vec2(0.0f), glm::vec2(3840.0f, 2160.0f)};

    for (uint8_t i = 0; i <= static_cast<uint8_t>(UIAnchor::BottomRight); ++i) {
        const auto anchor = static_cast<UIAnchor>(i);
        const std::string which = "anchor " + std::to_string(i);

        const std::vector<UIRect> onScreen =
            UICanvas::LayoutStack({size}, false, 10.0f, anchor, offset, uhd);
        const UIRect single = UICanvas::Place(anchor, offset * 2.0f, size * 2.0f, uhd);
        CHECK_EQ(onScreen.size(), size_t{1});
        if (onScreen.size() == 1) {
            CHECK_MSG(sameRect(onScreen[0], single),
                      which + " at 4K: stack " + describe(onScreen[0]) + ", element " +
                          describe(single));
        }

        const std::vector<UIRect> inArea =
            UICanvas::LayoutStack({size}, true, 10.0f, anchor, offset, panel(), 0.5f);
        const UIRect inset = UICanvas::Place(anchor, offset * 0.5f, size * 0.5f, panel());
        CHECK_EQ(inArea.size(), size_t{1});
        if (inArea.size() == 1) {
            CHECK_MSG(sameRect(inArea[0], inset),
                      which + " in an area at 0.5: stack " + describe(inArea[0]) +
                          ", element " + describe(inset));
        }
    }
}

static void testABottomBarSitsOnTheBottomEdgeAt4K() {
    // Wolf Brigade's bottom bar: three 230x96 buttons 16 apart, bottom-centred,
    // 18 up from the edge. At 3840x2160 the block is 1444x192 pixels, centred
    // on 1920 and ending 36 above 2160. Before the fix it started 361 pixels
    // right of that and hung 78 pixels off the bottom of the screen.
    const std::vector<glm::vec2> sizes{{230.0f, 96.0f}, {230.0f, 96.0f}, {230.0f, 96.0f}};
    const std::vector<UIRect> rects =
        UICanvas::LayoutStack(sizes, true, 16.0f, UIAnchor::BottomCenter,
                              glm::vec2(0.0f, 18.0f),
                              UIRect{glm::vec2(0.0f), glm::vec2(3840.0f, 2160.0f)});
    CHECK_EQ(rects.size(), size_t{3});
    if (rects.size() != 3) return;

    CHECK_NEAR(rects[0].min.x, 1198.0f);
    CHECK_NEAR(rects[0].max.x, 1658.0f);
    CHECK_NEAR(rects[1].min.x, 1690.0f);      // 1658 + 16 * 2
    CHECK_NEAR(rects[2].min.x, 2182.0f);
    CHECK_NEAR(rects[2].max.x, 2642.0f);
    for (const UIRect& r : rects) {
        CHECK_NEAR(r.min.y, 1932.0f);
        CHECK_NEAR(r.max.y, 2124.0f);         // 2160 - 18 * 2
    }
}

static void testACentredColumnTakesItsOffsetInPixelsAtHalfScale() {
    // Centred on both axes, so the offset is added as it stands on both - and
    // at 960x540 it is half of what was authored. A 200-wide and a 120-wide
    // row 20 apart make a 200x100 block, 100x50 on this screen, centred on
    // (480, 270) and then moved by (20, 15).
    const std::vector<glm::vec2> sizes{{200.0f, 40.0f}, {120.0f, 40.0f}};
    const std::vector<UIRect> rects =
        UICanvas::LayoutStack(sizes, false, 20.0f, UIAnchor::Center, glm::vec2(40.0f, 30.0f),
                              UIRect{glm::vec2(0.0f), glm::vec2(960.0f, 540.0f)});
    CHECK_EQ(rects.size(), size_t{2});
    if (rects.size() != 2) return;

    CHECK_NEAR(rects[0].min.x, 450.0f);
    CHECK_NEAR(rects[0].min.y, 260.0f);
    CHECK_NEAR(rects[0].max.x, 550.0f);
    CHECK_NEAR(rects[0].max.y, 280.0f);

    // The narrower row centred under the wider one, a scaled gap below it.
    CHECK_NEAR(rects[1].min.x, 470.0f);
    CHECK_NEAR(rects[1].min.y, 290.0f);
    CHECK_NEAR(rects[1].max.x, 530.0f);
    CHECK_NEAR(rects[1].max.y, 310.0f);
}

// The same bar through the layout pass, which is the only caller the engine
// has. The cases above pin LayoutStack by itself, and every layout-pass case
// in this suite and in test_uiinput runs at 1920x1080 and a scale of 1. So a
// pass that scaled the offset again on its way in (`stack.offset * scale` at
// the call), or placed a nested stack in its parent's slot with the old
// arithmetic, passed everything. Its middle slot is a stack of its own: two
// 230x40 panels 16 apart, the size of the buttons beside it, anchored Center
// and moved (10, 4), so the bar's block is unchanged and the nested offset has
// to arrive in pixels.
struct UIExpected {
    entt::entity entity;
    UIRect rect;
};

static void addBottomBar(entt::registry& registry, entt::entity& nested,
                         entt::entity (&buttons)[2], entt::entity (&panels)[2]) {
    const entt::entity bar = registry.create();
    auto& stack = registry.emplace<UIStackComponent>(bar);
    stack.horizontal = true;
    stack.spacing = 16.0f;
    stack.anchor = UIAnchor::BottomCenter;
    stack.offset = glm::vec2(0.0f, 18.0f);

    for (int i = 0; i < 2; ++i) {
        buttons[i] = registry.create();
        registry.emplace<UIButtonComponent>(buttons[i]).size = glm::vec2(230.0f, 96.0f);
        registry.emplace<HierarchyComponent>(buttons[i]).parent = bar;
        registry.emplace<UIOrderComponent>(buttons[i]).order = i * 2;   // 0 and 2
    }

    nested = registry.create();
    auto& column = registry.emplace<UIStackComponent>(nested);
    column.horizontal = false;
    column.spacing = 16.0f;
    column.anchor = UIAnchor::Center;
    column.offset = glm::vec2(10.0f, 4.0f);
    registry.emplace<HierarchyComponent>(nested).parent = bar;
    registry.emplace<UIOrderComponent>(nested).order = 1;

    for (int i = 0; i < 2; ++i) {
        panels[i] = registry.create();
        registry.emplace<UIPanelComponent>(panels[i]).size = glm::vec2(230.0f, 40.0f);
        registry.emplace<HierarchyComponent>(panels[i]).parent = nested;
        registry.emplace<UIOrderComponent>(panels[i]).order = i;
    }
}

static void testTheLayoutPassPlacesTheBarAndItsNestedStackInPixelsAt4K() {
    entt::registry registry;
    entt::entity nested = entt::null;
    entt::entity buttons[2]{};
    entt::entity panels[2]{};
    addBottomBar(registry, nested, buttons, panels);

    const UIRect uhd{glm::vec2(0.0f), glm::vec2(3840.0f, 2160.0f)};
    const UICanvas::StackedLayout layout =
        UISystem::LayoutStacks(registry, uhd, nullptr, UICanvas::ScaleFor(uhd.size()));

    const entt::entity placed[] = { buttons[0], nested, buttons[1], panels[0], panels[1] };
    for (const entt::entity entity : placed) {
        CHECK_MSG(layout.rects.count(entity) == 1, "every child of the bar, and of its "
                                                   "nested column, was placed");
        if (layout.rects.count(entity) == 0) return;
    }

    // The bar: 1444x192 pixels, centred on 1920, its bottom 36 above 2160 -
    // the numbers LayoutStack gives on its own, so the pass adds nothing.
    const UIExpected bar[] = {
        { buttons[0], { {1198.0f, 1932.0f}, {1658.0f, 2124.0f} } },
        { nested,     { {1690.0f, 1932.0f}, {2150.0f, 2124.0f} } },
        { buttons[1], { {2182.0f, 1932.0f}, {2642.0f, 2124.0f} } },
    };
    for (const UIExpected& expected : bar) {
        CHECK_MSG(sameRect(layout.rects.at(expected.entity), expected.rect),
                  "bar slot: got " + describe(layout.rects.at(expected.entity)) +
                      ", expected " + describe(expected.rect));
    }

    // The nested column fills its 460x192 slot exactly, so Center puts it on
    // the slot and the offset moves it (20, 8) pixels: two 460x80 rows with a
    // 32-pixel gap. Scaled twice it would move (40, 16); placed the old way,
    // with its block halved and its offset unscaled, it would start at
    // (1815, 1984).
    const UIExpected rows[] = {
        { panels[0], { {1710.0f, 1940.0f}, {2170.0f, 2020.0f} } },
        { panels[1], { {1710.0f, 2052.0f}, {2170.0f, 2132.0f} } },
    };
    for (const UIExpected& expected : rows) {
        CHECK_MSG(sameRect(layout.rects.at(expected.entity), expected.rect),
                  "nested row: got " + describe(layout.rects.at(expected.entity)) +
                      ", expected " + describe(expected.rect));
    }
}

static void testTheLayoutPassCentresTheBarAt720p() {
    // The height the port's windowed build most often runs at, at the scale
    // Render derives for it (2/3, so the numbers are thirds and are compared
    // to a hundredth of a pixel). Before the fix the bar was drawn and
    // clickable at x 279..760, y 606..670: 120 left of centre and 38 high.
    entt::registry registry;
    entt::entity nested = entt::null;
    entt::entity buttons[2]{};
    entt::entity panels[2]{};
    addBottomBar(registry, nested, buttons, panels);

    const UIRect hd{glm::vec2(0.0f), glm::vec2(1280.0f, 720.0f)};
    const UICanvas::StackedLayout layout =
        UISystem::LayoutStacks(registry, hd, nullptr, UICanvas::ScaleFor(hd.size()));

    CHECK_MSG(layout.rects.count(buttons[0]) == 1 && layout.rects.count(buttons[1]) == 1,
              "both end buttons were placed");
    if (layout.rects.count(buttons[0]) == 0 || layout.rects.count(buttons[1]) == 0) return;

    const UIRect first = layout.rects.at(buttons[0]);
    const UIRect last = layout.rects.at(buttons[1]);
    const float tolerance = 0.01f;
    CHECK_MSG(test::nearly(first.min.x, 399.3333f, tolerance), "left edge " + describe(first));
    CHECK_MSG(test::nearly(last.max.x, 880.6667f, tolerance), "right edge " + describe(last));
    CHECK_MSG(test::nearly(first.min.y, 644.0f, tolerance), "top " + describe(first));
    CHECK_MSG(test::nearly(first.max.y, 708.0f, tolerance),
              "bottom, 12 pixels (18 authored) above the edge: " + describe(first));
}

// --- Nested stacks -------------------------------------------------------
//
// A stack inside a stack used to be skipped entirely: the measurement chain
// tested text, panel, button and field and stopped, so a nested stack failed
// every branch, was left out of its parent's block, and then placed itself
// against the SCREEN - landing on top of whatever the parent had put there.
// Nothing reported it, because the input pass and the draw pass agreed with
// each other. Godot nests containers freely and any dock deeper than one level
// needs this.

void testMeasureStackCountsTheGapsBetweenAndNotAfter() {
    // n children have n-1 gaps. A stack that trails one is half a gap off
    // centre and looks like nothing is wrong.
    const std::vector<glm::vec2> three{{100.0f, 20.0f}, {60.0f, 30.0f}, {80.0f, 20.0f}};

    const glm::vec2 column = UICanvas::MeasureStack(three, false, 10.0f);
    CHECK_NEAR(column.y, 90.0f);    // 20 + 30 + 20 and TWO gaps
    CHECK_NEAR(column.x, 100.0f);   // the widest child

    const glm::vec2 row = UICanvas::MeasureStack(three, true, 10.0f);
    CHECK_NEAR(row.x, 260.0f);
    CHECK_NEAR(row.y, 30.0f);       // the tallest child

    CHECK_NEAR(UICanvas::MeasureStack({}, false, 10.0f).x, 0.0f);

    const std::vector<glm::vec2> one{{50.0f, 10.0f}};
    CHECK_NEAR(UICanvas::MeasureStack(one, false, 10.0f).y, 10.0f);   // no trailing gap
}

void testAnAreaPlacesAndAScaleSizesAndTheyAreDifferentQuestions() {
    // The bug this prevents: deriving the scale from the area would shrink a
    // nested row's contents in proportion to the row. A 200-tall slot inside a
    // 1080-tall screen would draw its buttons at a fifth size.
    const UIRect slot{{100.0f, 100.0f}, {400.0f, 300.0f}};
    const std::vector<glm::vec2> sizes{{100.0f, 20.0f}, {100.0f, 20.0f}};

    const std::vector<UIRect> inSlot =
        UICanvas::LayoutStack(sizes, false, 8.0f, UIAnchor::TopLeft, glm::vec2(0.0f), slot, 1.0f);
    CHECK_EQ(static_cast<int>(inSlot.size()), 2);
    if (inSlot.size() != 2) return;

    // At scale 1 a child is its authored size, wherever it was put.
    CHECK_NEAR(inSlot[0].size().x, 100.0f);
    CHECK_NEAR(inSlot[0].size().y, 20.0f);
    CHECK_MSG(inSlot[0].min.x >= slot.min.x && inSlot[0].min.y >= slot.min.y,
              "the block was placed into the area it was given");

    // The screen overload derives its scale from what it is handed, which is
    // right for a screen and is exactly what must not happen for a slot.
    const std::vector<UIRect> derived =
        UICanvas::LayoutStack(sizes, false, 8.0f, UIAnchor::TopLeft, glm::vec2(0.0f), slot);
    CHECK_MSG(derived[0].size().x < inSlot[0].size().x,
              "deriving the scale from a small area shrinks the contents - the bug");
}

void testAStackInsideAStackIsPlacedInsideItsParent() {
    // Panels only, so no glyph is measured and the font is never dereferenced -
    // which is what lets this run with no ImGui context.
    entt::registry registry;
    const UIRect screen{{0.0f, 0.0f}, {1920.0f, 1080.0f}};

    const entt::entity outer = registry.create();
    auto& outerStack = registry.emplace<UIStackComponent>(outer);
    outerStack.horizontal = false;
    outerStack.spacing = 0.0f;
    outerStack.anchor = UIAnchor::TopLeft;

    const entt::entity top = registry.create();
    registry.emplace<UIPanelComponent>(top).size = glm::vec2(100.0f, 40.0f);
    registry.emplace<HierarchyComponent>(top).parent = outer;
    registry.emplace<UIOrderComponent>(top).order = 0;

    const entt::entity row = registry.create();
    auto& rowStack = registry.emplace<UIStackComponent>(row);
    rowStack.horizontal = true;
    rowStack.spacing = 0.0f;
    registry.emplace<HierarchyComponent>(row).parent = outer;
    registry.emplace<UIOrderComponent>(row).order = 1;

    const entt::entity left = registry.create();
    registry.emplace<UIPanelComponent>(left).size = glm::vec2(30.0f, 20.0f);
    registry.emplace<HierarchyComponent>(left).parent = row;
    registry.emplace<UIOrderComponent>(left).order = 0;

    const entt::entity right = registry.create();
    registry.emplace<UIPanelComponent>(right).size = glm::vec2(30.0f, 20.0f);
    registry.emplace<HierarchyComponent>(right).parent = row;
    registry.emplace<UIOrderComponent>(right).order = 1;

    const UICanvas::StackedLayout layout =
        UISystem::LayoutStacks(registry, screen, nullptr, 1.0f);

    // Every leaf placed, INCLUDING the two inside the nested row. Before this
    // they were absent from the parent's block and laid out against the screen.
    CHECK_MSG(layout.rects.count(top) == 1, "the plain panel was placed");
    CHECK_MSG(layout.rects.count(left) == 1, "and the left child of the nested row");
    CHECK_MSG(layout.rects.count(right) == 1, "and the right one");
    if (layout.rects.count(top) == 0 || layout.rects.count(left) == 0 || layout.rects.count(right) == 0) return;

    const UIRect topRect = layout.rects.at(top);
    const UIRect leftRect = layout.rects.at(left);
    const UIRect rightRect = layout.rects.at(right);

    // The row sits BELOW the panel above it, because the parent reserved twenty
    // units of height for it. Skip the nested stack and the parent block is 40
    // tall rather than 60, and the row lands at the top of the screen.
    CHECK_MSG(leftRect.min.y >= topRect.max.y - 0.001f,
              "the nested row got its own slot under the panel above it");

    CHECK_NEAR(leftRect.size().x, 30.0f);
    CHECK_NEAR(leftRect.size().y, 20.0f);
    CHECK_MSG(leftRect.min.x < rightRect.min.x, "and ran along the row in order");
    CHECK_NEAR(rightRect.min.x - leftRect.min.x, 30.0f);
}

void testANestedStackIsNotAlsoPlacedAgainstTheScreen() {
    // A stack whose parent is a stack must be reached ONLY by recursion. Run it
    // from the top level as well and it is placed twice with the second answer
    // silently winning - which is how a nested row ends up at the screen anchor
    // whatever its parent decided.
    entt::registry registry;
    const UIRect screen{{0.0f, 0.0f}, {1920.0f, 1080.0f}};

    const entt::entity outer = registry.create();
    auto& outerStack = registry.emplace<UIStackComponent>(outer);
    outerStack.anchor = UIAnchor::BottomRight;   // far from the nested default
    outerStack.spacing = 0.0f;

    const entt::entity row = registry.create();
    registry.emplace<UIStackComponent>(row).horizontal = true;
    registry.emplace<HierarchyComponent>(row).parent = outer;

    const entt::entity leaf = registry.create();
    registry.emplace<UIPanelComponent>(leaf).size = glm::vec2(40.0f, 20.0f);
    registry.emplace<HierarchyComponent>(leaf).parent = row;

    const UICanvas::StackedLayout layout =
        UISystem::LayoutStacks(registry, screen, nullptr, 1.0f);

    CHECK_MSG(layout.rects.count(leaf) == 1, "the leaf was placed");
    if (layout.rects.count(leaf) == 0) return;

    // The nested stack's own anchor is the TopLeft default. Its parent anchors
    // bottom-right, so a leaf placed through the parent lands bottom-right and
    // one placed against the screen lands top-left.
    CHECK_MSG(layout.rects.at(leaf).min.x > screen.size().x * 0.5f,
              "the leaf followed its PARENT's anchor, not the screen's");
    CHECK_MSG(layout.rects.at(leaf).min.y > screen.size().y * 0.5f, "on both axes");

    // And the leaf is inside the row that owns it, which is the invariant the
    // anchor check above is really about.
    CHECK_MSG(layout.rects.count(row) == 1, "the nested row was itself placed");
    if (layout.rects.count(row) == 0) return;
    const UIRect rowRect = layout.rects.at(row);
    const UIRect leafRect = layout.rects.at(leaf);
    CHECK_MSG(leafRect.min.x >= rowRect.min.x - 0.001f &&
                  leafRect.max.x <= rowRect.max.x + 0.001f,
              "a child never leaves the slot its parent gave it");
}

void testACycleIsUnreachableRatherThanGuardedAgainst() {
    // A mutation removing the depth cap SURVIVED this suite, and chasing that
    // down is the useful part: a cycle is not caught by the cap, it is
    // unreachable before the cap is ever consulted.
    //
    // The reason is structural. An entity has ONE parent, so the only cycles
    // expressible are A->B->A and A->A - and in every one of them each member
    // has a stack for a parent, which is exactly the test the root loop uses to
    // skip it. Nothing in a cycle is ever a root, so nothing in a cycle is ever
    // laid out.
    //
    // The cap therefore guards legitimate DEPTH, not cycles. It is asserted
    // here as what it is rather than left reading as cycle protection.
    entt::registry registry;
    const UIRect screen{{0.0f, 0.0f}, {1920.0f, 1080.0f}};

    const entt::entity a = registry.create();
    const entt::entity b = registry.create();
    registry.emplace<UIStackComponent>(a);
    registry.emplace<UIStackComponent>(b);
    registry.emplace<HierarchyComponent>(a).parent = b;
    registry.emplace<HierarchyComponent>(b).parent = a;

    const entt::entity leaf = registry.create();
    registry.emplace<UIPanelComponent>(leaf).size = glm::vec2(10.0f, 10.0f);
    registry.emplace<HierarchyComponent>(leaf).parent = a;

    const UICanvas::StackedLayout layout = UISystem::LayoutStacks(registry, screen, nullptr, 1.0f);

    CHECK_MSG(layout.rects.empty(),
              "nothing in a cycle is a root, so nothing in a cycle is placed at all");
    CHECK_MSG(layout.rects.count(leaf) == 0, "including a leaf hanging off one");
}

void testASceneWithNothingSwitchedOffLaysOutAStackUnderAHiddenStackAsItAlwaysDid() {
    // The layout of a scene that switches nothing off is the layout it was before card S5, entry for entry: a VISIBLE stack that hangs
    // from a panel that hangs from a HIDDEN stack is not a root-by-parent (its direct parent is a panel, not a stack), so it is laid
    // out against the screen and its children are given rectangles - rectangles nothing reads, since the whole chain is in the hidden
    // set, but the map is a result and a scene that never switches anything off must not see it change (the review of S5 found the
    // two new Hidden() tests, which exist for the inactive case, were not gated on there being one).
    entt::registry registry;
    const UIRect screen{{0.0f, 0.0f}, {1920.0f, 1080.0f}};

    const entt::entity hiddenStack = registry.create();
    registry.emplace<UIStackComponent>(hiddenStack).visible = false;
    const entt::entity panel = registry.create();
    registry.emplace<UIPanelComponent>(panel).size = glm::vec2(200.0f, 50.0f);
    registry.emplace<HierarchyComponent>(panel).parent = hiddenStack;
    const entt::entity underPanel = registry.create();
    registry.emplace<UIStackComponent>(underPanel);
    registry.emplace<HierarchyComponent>(underPanel).parent = panel;
    entt::entity buttons[2];
    for (int i = 0; i < 2; ++i) {
        buttons[i] = registry.create();
        registry.emplace<UIButtonComponent>(buttons[i]).size = glm::vec2(100.0f, 30.0f);
        registry.emplace<HierarchyComponent>(buttons[i]).parent = underPanel;
    }
    const entt::entity plainStack = registry.create();
    registry.emplace<UIStackComponent>(plainStack);
    const entt::entity plainButton = registry.create();
    registry.emplace<UIButtonComponent>(plainButton).size = glm::vec2(100.0f, 30.0f);
    registry.emplace<HierarchyComponent>(plainButton).parent = plainStack;

    const UICanvas::StackedLayout layout = UISystem::LayoutStacks(registry, screen, nullptr, 1.0f);
    CHECK_MSG(layout.rects.count(plainButton) == 1, "the ordinary stack is laid out");
    CHECK_MSG(layout.rects.count(buttons[0]) == 1 && layout.rects.count(buttons[1]) == 1,
              "and so is the stack under the panel under the hidden stack: it is a root, as it was before the flag existed");
    CHECK_EQ(layout.rects.size(), size_t{3});
    CHECK_MSG(layout.Hidden(panel) && layout.Hidden(underPanel) && layout.Hidden(buttons[0]) && layout.Hidden(buttons[1]) && !layout.Hidden(plainButton),
              "the hidden set is what it was: everything under the hidden stack, nothing else");

    // With something switched off ELSEWHERE the same structure is skipped as a whole (it is all hidden, and nothing reads a hidden
    // element's rectangle), and the visible stack is laid out exactly as before.
    const entt::entity elsewhere = registry.create();
    registry.emplace<UIPanelComponent>(elsewhere).size = glm::vec2(10.0f, 10.0f);
    registry.emplace<InactiveComponent>(elsewhere);
    const UICanvas::StackedLayout withOne = UISystem::LayoutStacks(registry, screen, nullptr, 1.0f);
    CHECK_MSG(withOne.rects.count(plainButton) == 1 && withOne.rects.at(plainButton).min == layout.rects.at(plainButton).min,
              "a switched-off panel elsewhere moves nothing in the ordinary stack");
    CHECK_MSG(withOne.Hidden(elsewhere) && withOne.Hidden(buttons[0]) && !withOne.Hidden(plainButton), "and joins the hidden set");
}

// --- Images are first-class UI elements ----------------------------------
//
// The widget set was text, panel, button and field. None of them can show a
// picture, which is a minimap, a fog overlay, a portrait, an item icon and a
// crosshair all missing for one reason.
//
// The half worth testing here is that an image LAYS OUT like everything else -
// that it is measured, stacked and ordered rather than being a special case
// bolted to the draw pass. The pixels need a device and are proved elsewhere.

void testAnImageIsMeasuredAndStackedLikeAnyOtherElement() {
    entt::registry registry;
    const UIRect screen{{0.0f, 0.0f}, {1920.0f, 1080.0f}};

    const entt::entity column = registry.create();
    auto& stack = registry.emplace<UIStackComponent>(column);
    stack.horizontal = false;
    stack.spacing = 0.0f;
    stack.anchor = UIAnchor::TopLeft;

    const entt::entity portrait = registry.create();
    auto& image = registry.emplace<UIImageComponent>(portrait);
    image.size = glm::vec2(64.0f, 64.0f);
    image.texture = 1234;   // any non-zero handle
    registry.emplace<HierarchyComponent>(portrait).parent = column;
    registry.emplace<UIOrderComponent>(portrait).order = 0;

    const entt::entity caption = registry.create();
    registry.emplace<UIPanelComponent>(caption).size = glm::vec2(64.0f, 16.0f);
    registry.emplace<HierarchyComponent>(caption).parent = column;
    registry.emplace<UIOrderComponent>(caption).order = 1;

    const UICanvas::StackedLayout layout =
        UISystem::LayoutStacks(registry, screen, nullptr, 1.0f);

    CHECK_MSG(layout.rects.count(portrait) == 1, "the image was placed by the stack");
    CHECK_MSG(layout.rects.count(caption) == 1, "and so was the panel under it");
    if (layout.rects.count(portrait) == 0 || layout.rects.count(caption) == 0) return;

    CHECK_NEAR(layout.rects.at(portrait).size().x, 64.0f);
    CHECK_NEAR(layout.rects.at(portrait).size().y, 64.0f);

    // The panel sits BELOW the image, which is only true if the image's height
    // was reserved. An unmeasured image would let the panel start at the top.
    CHECK_MSG(layout.rects.at(caption).min.y >= layout.rects.at(portrait).max.y - 0.001f,
              "the image reserved its own height in the column");
}

void testAnInvisibleImageTakesNoSpace() {
    // The same rule text and panels follow: hidden means gone from the layout,
    // not present and transparent. A HUD that hides a portrait should close the
    // gap rather than leave a hole.
    entt::registry registry;
    const UIRect screen{{0.0f, 0.0f}, {1920.0f, 1080.0f}};

    const entt::entity column = registry.create();
    auto& stack = registry.emplace<UIStackComponent>(column);
    stack.spacing = 0.0f;
    stack.anchor = UIAnchor::TopLeft;

    const entt::entity hidden = registry.create();
    auto& image = registry.emplace<UIImageComponent>(hidden);
    image.size = glm::vec2(64.0f, 64.0f);
    image.texture = 7;
    image.visible = false;
    registry.emplace<HierarchyComponent>(hidden).parent = column;
    registry.emplace<UIOrderComponent>(hidden).order = 0;

    const entt::entity shown = registry.create();
    registry.emplace<UIPanelComponent>(shown).size = glm::vec2(64.0f, 16.0f);
    registry.emplace<HierarchyComponent>(shown).parent = column;
    registry.emplace<UIOrderComponent>(shown).order = 1;

    const UICanvas::StackedLayout layout =
        UISystem::LayoutStacks(registry, screen, nullptr, 1.0f);

    CHECK_MSG(layout.rects.count(hidden) == 0, "a hidden image is not placed at all");
    CHECK_MSG(layout.rects.count(shown) == 1, "the visible panel still is");
    if (layout.rects.count(shown) == 0) return;

    CHECK_MSG(layout.rects.at(shown).min.y <= screen.min.y + 0.001f,
              "and it closed up to the top rather than leaving the gap");
}

void testAnInvisibleButtonTakesNoSpace() {
    // THE SAME RULE, FOR THE TWO TYPES THAT DID NOT FOLLOW IT.
    //
    // The test above states the rule as universal - "hidden means gone from the
    // layout, not present and transparent" - and proves it for an image, with a
    // panel beside it. Text, panels, images and nested stacks all check
    // `visible` before they measure. Buttons and text fields did not, so a
    // hidden button was measured in, given a rectangle, and then skipped by the
    // draw pass: a hole exactly its own size, with everything below it pushed
    // down by the hole plus a separation.
    //
    // Wolf Brigade's main menu does this on every first launch -
    // `_continue.visible = Snapshot.is_valid(_run_snap)` hides one 440x104
    // button inside a twelve-child column - so the boot screen of the game this
    // engine is being built for sits off centre.
    entt::registry registry;
    const UIRect screen{{0.0f, 0.0f}, {1920.0f, 1080.0f}};

    const entt::entity column = registry.create();
    auto& stack = registry.emplace<UIStackComponent>(column);
    stack.spacing = 0.0f;
    stack.anchor = UIAnchor::TopLeft;

    const entt::entity hidden = registry.create();
    auto& button = registry.emplace<UIButtonComponent>(hidden);
    button.size = glm::vec2(440.0f, 104.0f);
    button.visible = false;
    registry.emplace<HierarchyComponent>(hidden).parent = column;
    registry.emplace<UIOrderComponent>(hidden).order = 0;

    const entt::entity shown = registry.create();
    registry.emplace<UIPanelComponent>(shown).size = glm::vec2(440.0f, 16.0f);
    registry.emplace<HierarchyComponent>(shown).parent = column;
    registry.emplace<UIOrderComponent>(shown).order = 1;

    const UICanvas::StackedLayout layout =
        UISystem::LayoutStacks(registry, screen, nullptr, 1.0f);

    CHECK_MSG(layout.rects.count(hidden) == 0, "a hidden button is not placed at all");
    CHECK_MSG(layout.rects.count(shown) == 1, "the visible panel still is");
    if (layout.rects.count(shown) == 0) return;

    CHECK_MSG(layout.rects.at(shown).min.y <= screen.min.y + 0.001f,
              "and it closed up to the top rather than leaving the button's hole");
}

void testAnInvisibleTextFieldTakesNoSpace() {
    // The other half of the same omission. No Wolf Brigade screen has a text
    // field, so this one is for the rule rather than for the port - but a rule
    // that holds for five of six element types is not a rule, and the next
    // game to hide a field would find this the same way.
    entt::registry registry;
    const UIRect screen{{0.0f, 0.0f}, {1920.0f, 1080.0f}};

    const entt::entity column = registry.create();
    auto& stack = registry.emplace<UIStackComponent>(column);
    stack.spacing = 0.0f;
    stack.anchor = UIAnchor::TopLeft;

    const entt::entity hidden = registry.create();
    auto& field = registry.emplace<UITextFieldComponent>(hidden);
    field.size = glm::vec2(320.0f, 48.0f);
    field.visible = false;
    registry.emplace<HierarchyComponent>(hidden).parent = column;
    registry.emplace<UIOrderComponent>(hidden).order = 0;

    const entt::entity shown = registry.create();
    registry.emplace<UIPanelComponent>(shown).size = glm::vec2(320.0f, 16.0f);
    registry.emplace<HierarchyComponent>(shown).parent = column;
    registry.emplace<UIOrderComponent>(shown).order = 1;

    const UICanvas::StackedLayout layout =
        UISystem::LayoutStacks(registry, screen, nullptr, 1.0f);

    CHECK_MSG(layout.rects.count(hidden) == 0, "a hidden text field is not placed at all");
    CHECK_MSG(layout.rects.count(shown) == 1, "the visible panel still is");
    if (layout.rects.count(shown) == 0) return;

    CHECK_MSG(layout.rects.at(shown).min.y <= screen.min.y + 0.001f,
              "and it closed up rather than leaving the field's hole");
}

void testAnImageNestsInsideAStackToo() {
    // The dock case: a row of portraits inside a column. Both features have to
    // work together, and neither test above would notice if only one did.
    entt::registry registry;
    const UIRect screen{{0.0f, 0.0f}, {1920.0f, 1080.0f}};

    const entt::entity column = registry.create();
    auto& outer = registry.emplace<UIStackComponent>(column);
    outer.spacing = 0.0f;
    outer.anchor = UIAnchor::TopLeft;

    const entt::entity row = registry.create();
    auto& inner = registry.emplace<UIStackComponent>(row);
    inner.horizontal = true;
    inner.spacing = 0.0f;
    registry.emplace<HierarchyComponent>(row).parent = column;

    const entt::entity left = registry.create();
    auto& a = registry.emplace<UIImageComponent>(left);
    a.size = glm::vec2(32.0f, 32.0f);
    a.texture = 1;
    registry.emplace<HierarchyComponent>(left).parent = row;
    registry.emplace<UIOrderComponent>(left).order = 0;

    const entt::entity right = registry.create();
    auto& b = registry.emplace<UIImageComponent>(right);
    b.size = glm::vec2(32.0f, 32.0f);
    b.texture = 2;
    registry.emplace<HierarchyComponent>(right).parent = row;
    registry.emplace<UIOrderComponent>(right).order = 1;

    const UICanvas::StackedLayout layout =
        UISystem::LayoutStacks(registry, screen, nullptr, 1.0f);

    CHECK_MSG(layout.rects.count(left) == 1 && layout.rects.count(right) == 1,
              "both portraits in the nested row were placed");
    if (layout.rects.count(left) == 0 || layout.rects.count(right) == 0) return;

    CHECK_MSG(layout.rects.at(left).min.x < layout.rects.at(right).min.x, "side by side, in order");
    CHECK_NEAR(layout.rects.at(right).min.x - layout.rects.at(left).min.x, 32.0f);
}

static void testStretchSpreadsOnlyTheAxesAskedFor() {
    // The shape a nine-point anchor and a fixed size cannot express, and the
    // one every game reaches for first.
    const UIRect screen{{0.0f, 0.0f}, {1920.0f, 1080.0f}};
    const UIRect authored{{100.0f, 900.0f}, {420.0f, 1032.0f}};

    const UIRect none = UICanvas::Stretch(authored, screen, false, false);
    CHECK_MSG(none.min.x == authored.min.x && none.max.y == authored.max.y,
              "asking for nothing changes nothing");

    // The bottom bar: as wide as the screen, still 132 tall, still pinned where
    // it was authored.
    const UIRect wide = UICanvas::Stretch(authored, screen, true, false);
    CHECK_NEAR(wide.min.x, 0.0f);
    CHECK_NEAR(wide.max.x, 1920.0f);
    CHECK_MSG(test::nearly(wide.min.y, authored.min.y) &&
                  test::nearly(wide.max.y, authored.max.y),
              "the axis not filled keeps its anchor and size");

    const UIRect tall = UICanvas::Stretch(authored, screen, false, true);
    CHECK_NEAR(tall.min.y, 0.0f);
    CHECK_NEAR(tall.max.y, 1080.0f);
    CHECK_MSG(test::nearly(tall.min.x, authored.min.x), "and the other way round");

    const UIRect both = UICanvas::Stretch(authored, screen, true, true);
    CHECK_MSG(both.min == screen.min && both.max == screen.max,
              "a full bleed is the whole screen - the menu background case");
}

static void testStretchFollowsTheGivenRectNotTheWindow() {
    // In the editor the game occupies a panel. A backdrop that filled the
    // WINDOW would spill across the inspector beside it.
    const UIRect viewport{{300.0f, 100.0f}, {1300.0f, 700.0f}};
    const UIRect filled =
        UICanvas::Stretch(UIRect{{0.0f, 0.0f}, {10.0f, 10.0f}}, viewport, true, true);
    CHECK_MSG(filled.min == viewport.min && filled.max == viewport.max,
              "it fills the rectangle the game was given, not the display");
}

// --- nine-slice ------------------------------------------------------------

namespace {

// The box every test below slices, and a texture to cut it from.
UIRect box(float x, float y, float w, float h) {
    return UIRect{ glm::vec2(x, y), glm::vec2(x + w, y + h) };
}

int sliceDefault(const UIRect& b, UICanvas::UIPatch out[9], float scale = 1.0f) {
    // A 64x64 texture with a 16-pixel frame on every edge: a quarter of the
    // image is corner on each side, which makes every fraction below exact.
    return UICanvas::SliceNine(b, glm::vec2(64.0f, 64.0f), 16.0f, 16.0f, 16.0f, 16.0f,
                               scale, out);
}

} // namespace

static void testAFrameCutsIntoNinePatchesThatTileTheBox() {
    UICanvas::UIPatch patches[9];
    const UIRect target = box(100.0f, 200.0f, 400.0f, 300.0f);
    CHECK_EQ(sliceDefault(target, patches), 9);

    // Together they cover the box exactly: no gap along a seam, no overlap.
    float area = 0.0f;
    float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
    for (int i = 0; i < 9; ++i) {
        const UIRect& r = patches[i].rect;
        area += (r.max.x - r.min.x) * (r.max.y - r.min.y);
        minX = std::min(minX, r.min.x); minY = std::min(minY, r.min.y);
        maxX = std::max(maxX, r.max.x); maxY = std::max(maxY, r.max.y);
    }
    CHECK_NEAR(area, 400.0f * 300.0f);
    CHECK_NEAR(minX, 100.0f);
    CHECK_NEAR(minY, 200.0f);
    CHECK_NEAR(maxX, 500.0f);
    CHECK_NEAR(maxY, 500.0f);
}

static void testTheCornersKeepTheirSizeAndTheMiddleTakesTheRest() {
    // THE WHOLE POINT. A bevel drawn into the art stays the size it was drawn
    // at whatever the box does; stretched whole, a 16-pixel corner on a
    // 400-pixel panel becomes a 100-pixel one.
    UICanvas::UIPatch patches[9];
    CHECK_EQ(sliceDefault(box(0.0f, 0.0f, 400.0f, 300.0f), patches), 9);

    const UIRect& topLeft = patches[0].rect;
    CHECK_NEAR(topLeft.max.x - topLeft.min.x, 16.0f);
    CHECK_NEAR(topLeft.max.y - topLeft.min.y, 16.0f);

    const UIRect& middle = patches[4].rect;
    CHECK_MSG(std::fabs((middle.max.x - middle.min.x) - (400.0f - 32.0f)) < 1e-3f,
              "the middle takes everything the corners left");
    CHECK_MSG(std::fabs((middle.max.y - middle.min.y) - (300.0f - 32.0f)) < 1e-3f,
              "on both axes");

    // And a box twice as wide leaves the corner alone, which is the property
    // stated as a comparison rather than as one number.
    UICanvas::UIPatch wider[9];
    CHECK_EQ(sliceDefault(box(0.0f, 0.0f, 800.0f, 300.0f), wider), 9);
    CHECK_NEAR(wider[0].rect.max.x - wider[0].rect.min.x, 16.0f);
    CHECK_MSG((wider[4].rect.max.x - wider[4].rect.min.x) >
                  (middle.max.x - middle.min.x) + 300.0f,
              "while the middle absorbs the whole difference");
}

static void testTheTextureIsCutWhereTheBorderSaysInFractions() {
    // Sixteen pixels of a sixty-four-pixel texture is a quarter, and the UVs
    // have to say so - a border given in texture pixels is exactly so that
    // re-exporting the art at another resolution changes this and not the
    // authored number.
    UICanvas::UIPatch patches[9];
    CHECK_EQ(sliceDefault(box(0.0f, 0.0f, 400.0f, 300.0f), patches), 9);

    CHECK_NEAR(patches[0].uvMin.x, 0.0f);
    CHECK_NEAR(patches[0].uvMax.x, 0.25f);
    CHECK_NEAR(patches[4].uvMin.x, 0.25f);
    CHECK_NEAR(patches[4].uvMax.x, 0.75f);
    CHECK_NEAR(patches[8].uvMin.x, 0.75f);
    CHECK_NEAR(patches[8].uvMax.x, 1.0f);
    CHECK_MSG(std::fabs(patches[8].uvMax.y - 1.0f) < 1e-5f,
              "and the last patch reaches the far edge of the texture, not short of it");
}

static void testAnAsymmetricFrameCutsWhereEachEdgeSays() {
    // Four numbers rather than one, because a frame is rarely square: a title
    // bar is taller than its sides. One number here would make every one of
    // these the same and the art would be wrong on three edges.
    UICanvas::UIPatch patches[9];
    CHECK_EQ(UICanvas::SliceNine(box(0.0f, 0.0f, 400.0f, 300.0f), glm::vec2(100.0f, 50.0f),
                                 10.0f, 5.0f, 20.0f, 25.0f, 1.0f, patches), 9);

    CHECK_NEAR(patches[0].rect.max.x - patches[0].rect.min.x, 10.0f);
    CHECK_NEAR(patches[0].rect.max.y - patches[0].rect.min.y, 5.0f);
    CHECK_NEAR(patches[8].rect.max.x - patches[8].rect.min.x, 20.0f);
    CHECK_NEAR(patches[8].rect.max.y - patches[8].rect.min.y, 25.0f);

    CHECK_NEAR(patches[0].uvMax.x, 0.10f);
    CHECK_NEAR(patches[0].uvMax.y, 0.10f);
    CHECK_NEAR(patches[8].uvMin.x, 0.80f);
    CHECK_NEAR(patches[8].uvMin.y, 0.50f);
}

static void testTheFrameScalesWithTheScreenAndTheTextureCutDoesNot() {
    // The border is authored at the reference height like every other size,
    // so a frame keeps its proportion of the display. The UV cut is a property
    // of the ART and must not move with the screen - scaling it would show a
    // different part of the texture on a larger monitor.
    UICanvas::UIPatch one[9];
    UICanvas::UIPatch two[9];
    CHECK_EQ(sliceDefault(box(0.0f, 0.0f, 400.0f, 300.0f), one, 1.0f), 9);
    CHECK_EQ(sliceDefault(box(0.0f, 0.0f, 800.0f, 600.0f), two, 2.0f), 9);

    CHECK_NEAR(one[0].rect.max.x - one[0].rect.min.x, 16.0f);
    CHECK_MSG(std::fabs((two[0].rect.max.x - two[0].rect.min.x) - 32.0f) < 1e-3f,
              "at twice the scale the frame is twice as many pixels");
    CHECK_MSG(std::fabs(one[0].uvMax.x - two[0].uvMax.x) < 1e-6f,
              "and it is cut from exactly the same part of the texture");
}

static void testABoxTooSmallForItsOwnFrameIsRefusedRatherThanFolded() {
    // The case the naive arithmetic gets wrong and which looks deliberate: a
    // middle of negative width makes patches that overlap, and the result
    // reads as a doubled, mirrored frame. Shrinking the borders to fit would
    // silently redesign the art, so the whole thing declines and the caller
    // stretches one quad - a legible symptom.
    UICanvas::UIPatch patches[9];
    CHECK_MSG(sliceDefault(box(0.0f, 0.0f, 20.0f, 300.0f), patches) == 0,
              "narrower than its two side borders");
    CHECK_MSG(sliceDefault(box(0.0f, 0.0f, 400.0f, 20.0f), patches) == 0,
              "and shorter than its top and bottom");
    CHECK_MSG(sliceDefault(box(0.0f, 0.0f, 32.0f, 300.0f), patches) == 0,
              "exactly the width of its borders leaves no middle, which is also refused");

    // And the same box at a scale that makes the frame too big for it.
    CHECK_MSG(sliceDefault(box(0.0f, 0.0f, 100.0f, 300.0f), patches, 4.0f) == 0,
              "a frame that fits at one scale and not another is refused at the one it does not");
}

static void testSlicingIsDeclinedWhenThereIsNothingToSliceBy() {
    UICanvas::UIPatch patches[9];
    const UIRect target = box(0.0f, 0.0f, 400.0f, 300.0f);

    CHECK_MSG(UICanvas::SliceNine(target, glm::vec2(0.0f, 0.0f), 16, 16, 16, 16, 1.0f,
                                  patches) == 0,
              "a border measured against an unknown texture size is a division");

    // ONE AXIS UNKNOWN, WITH NO BORDER ON IT. This is the case the size check
    // exists for and the one the sanity check below it cannot catch: sixteen
    // over zero is infinity, and infinity fails the "wider than the texture"
    // test straight away - but ZERO over zero is a NaN, and every comparison
    // against a NaN is false. So it sails through, and three patches come out
    // carrying NaN texture coordinates, which is a shader reading whatever it
    // likes. A mutation deleting the size check survived until this line.
    CHECK_MSG(UICanvas::SliceNine(target, glm::vec2(64.0f, 0.0f), 16, 0, 16, 0, 1.0f,
                                  patches) == 0,
              "an unknown height with no vertical border is a zero over zero, not a frame");
    CHECK_MSG(UICanvas::SliceNine(target, glm::vec2(0.0f, 64.0f), 0, 16, 0, 16, 1.0f,
                                  patches) == 0,
              "and the same the other way round");
    CHECK_MSG(UICanvas::SliceNine(target, glm::vec2(64.0f, 64.0f), 0, 0, 0, 0, 1.0f,
                                  patches) == 0,
              "and no border at all is one quad, which is what it always was");
    CHECK_MSG(UICanvas::SliceNine(target, glm::vec2(64.0f, 64.0f), 40, 0, 40, 0, 1.0f,
                                  patches) == 0,
              "a border wider than the texture it is cut from is a typo, not a frame");
}

static void testAnEdgeOnlyFrameSkipsThePatchesWithNoArea() {
    // Left and right only - a vertical bar with fixed ends and a stretching
    // middle. There is no top or bottom strip, so three of the nine rows are
    // empty and a patch with no area is a draw call that paints nothing.
    UICanvas::UIPatch patches[9];
    const int count = UICanvas::SliceNine(box(0.0f, 0.0f, 400.0f, 300.0f),
                                          glm::vec2(64.0f, 64.0f), 16, 0, 16, 0, 1.0f, patches);
    CHECK_MSG(count == 3, "three patches across, one row down");

    float area = 0.0f;
    for (int i = 0; i < count; ++i) {
        const UIRect& r = patches[i].rect;
        area += (r.max.x - r.min.x) * (r.max.y - r.min.y);
        CHECK_MSG(r.max.y - r.min.y > 0.0f, "and every one of them has height");
    }
    CHECK_NEAR(area, 400.0f * 300.0f);
}

static void runTests() {
    testAnImageIsMeasuredAndStackedLikeAnyOtherElement();
    testAnInvisibleImageTakesNoSpace();
    testAnInvisibleButtonTakesNoSpace();
    testAnInvisibleTextFieldTakesNoSpace();
    testStretchSpreadsOnlyTheAxesAskedFor();
    testStretchFollowsTheGivenRectNotTheWindow();
    testAnImageNestsInsideAStackToo();
    testMeasureStackCountsTheGapsBetweenAndNotAfter();
    testAnAreaPlacesAndAScaleSizesAndTheyAreDifferentQuestions();
    testAStackInsideAStackIsPlacedInsideItsParent();
    testANestedStackIsNotAlsoPlacedAgainstTheScreen();
    testACycleIsUnreachableRatherThanGuardedAgainst();
    testASceneWithNothingSwitchedOffLaysOutAStackUnderAHiddenStackAsItAlwaysDid();
    testScaleIsOneAtTheReferenceHeight();
    testScaleSurvivesADegenerateScreen();
    // S13.
    testScaleModesAndTheDefaultIsTheOldScale();
    testScaleOfReadsTheRegistryContext();
    testMatchEndsAreTheTwoRulesToTheBitAndNonFiniteInputsAreNotPassedThrough();
    testALayoutIsPinnedAtTwoWindowShapesUnderEachScaleModel();
    testTopLeftOffsetsInwardFromTheCorner();
    testBottomRightOffsetsInwardToo();
    testTopRightIsInwardHorizontallyAndDownwardVertically();
    testCentreIsCentredOnItsOwnMiddle();
    testCentreStaysCentredAtEveryScreenSize();
    testTopCentreCentresHorizontallyAndHangsFromTheTop();
    testBottomCentreHangsFromTheBottom();
    testLayoutIsRelativeToTheGivenRectNotTheWindow();
    testEveryAnchorStaysInsideTheScreen();
    testFillTakesTheLeftPortion();
    testFillClampsOutOfRangeValues();

    testContainsIncludesTheEdges();
    testHoverWithoutPressing();
    testPointerOutsideIsNotHovered();
    testPressAndReleaseInsideClicksOnce();
    testReleasingAwayFromTheButtonDoesNotClick();
    testDraggingBackOnStillClicks();
    testDraggingOntoAButtonWhileHeldDoesNotPressIt();
    testAnInactivePointerDoesNothing();

    testTypingInsertsAtTheCaret();
    testBackspaceRemovesAWholeCharacterNotAByte();
    testMaxLengthCountsCharactersNotBytes();
    testTheCaretMovesByCharacters();
    testControlCodesAreNotCharacters();
    testAnInactiveKeyboardChangesNothing();
    testEnterAndEscapeAreOneFrameFlags();
    testTheCentreOfTheWorldLandsInTheCentreOfTheScreen();
    testUpInTheWorldIsUpOnTheScreen();
    testAPointBehindTheCameraIsRefused();
    testOrthographicProjectsTooAndSpansTheAuthoredHeight();
    testTheScreenRectIsAnOffsetNotAnAssumption();
    testAVerticalStackAdvancesByHeightPlusSpacing();
    testAHorizontalStackAdvancesAlongX();
    testCentringCentresTheGroupNotEachChild();
    testTheCrossAxisIsCentredSoARowOfMixedHeightsLinesUp();
    testTheStackScalesWithTheScreenLikeEverythingElse();
    testAnEmptyStackIsEmptyRatherThanAPoint();
    testAOneChildStackLandsWhereOneElementWouldAtEveryAnchorAndScale();
    testABottomBarSitsOnTheBottomEdgeAt4K();
    testACentredColumnTakesItsOffsetInPixelsAtHalfScale();
    testTheLayoutPassPlacesTheBarAndItsNestedStackInPixelsAt4K();
    testTheLayoutPassCentresTheBarAt720p();

    testAFrameCutsIntoNinePatchesThatTileTheBox();
    testTheCornersKeepTheirSizeAndTheMiddleTakesTheRest();
    testTheTextureIsCutWhereTheBorderSaysInFractions();
    testAnAsymmetricFrameCutsWhereEachEdgeSays();
    testTheFrameScalesWithTheScreenAndTheTextureCutDoesNot();
    testABoxTooSmallForItsOwnFrameIsRefusedRatherThanFolded();
    testSlicingIsDeclinedWhenThereIsNothingToSliceBy();
    testAnEdgeOnlyFrameSkipsThePatchesWithNoArea();
}

// The floor is the count (GCC 13.3 and Clang 18.1.3 agree, Linux x64): a floor far under what a suite makes lets a block of cases fall out of runTests() and stay green. Raised in step with the cases, never lowered.
TEST_MAIN("test_uicanvas", 1186)

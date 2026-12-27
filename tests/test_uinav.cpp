// Focus navigation with pad and keyboard (S14, stage 4): opt-in, geometric, and never recorded.
//
// Three layers, each answerable without a window or a device:
//   - UICanvas::NavigateFocus, FirstFocusable and UpdateNavigation, pure functions over a list of rectangles;
//   - UIInput::Update over a registry (the candidates, the input, applying the result with a pointer's rules);
//   - UIInput::PublishNavigationInput, which reads the six named actions from the Input layer.
// What it draws (the ring, a button's focused picture) is test_uilayer's, and the veto of the game's own keys is test_input's.

#include "TestHarness.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/Input.hpp"
#include "core/PlayMode.hpp"
#include "core/SceneSerializer.hpp"
#include "core/UICanvas.hpp"
#include "core/UIInput.hpp"
#include "core/UINavigationNeighbours.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

using namespace Supersonic;
using UICanvas::NavigateFocus;
using UICanvas::UINavCandidate;
using UICanvas::UINavDirection;
using UICanvas::UINavigationSettings;
using UICanvas::UINavigationState;
using UICanvas::UINavInput;
using UICanvas::UINavKind;
using UICanvas::UINavResult;

namespace {

UIRect box(float x, float y, float width, float height) { return UIRect{glm::vec2(x, y), glm::vec2(x + width, y + height)}; }

entt::entity id(uint32_t number) { return static_cast<entt::entity>(number); }

UINavCandidate candidate(uint32_t number, const UIRect& rect, UINavKind kind = UINavKind::Button, int32_t layer = 0, bool horizontal = true) {
    UINavCandidate out;
    out.entity = id(number);
    out.kind = kind;
    out.rect = rect;
    out.layer = layer;
    out.horizontal = horizontal;
    return out;
}

// A column of three buttons 200 x 60 at x = 40, y = 40, 140, 240 (ids 1, 2, 3).
std::vector<UINavCandidate> column() {
    return {candidate(1, box(40, 40, 200, 60)), candidate(2, box(40, 140, 200, 60)), candidate(3, box(40, 240, 200, 60))};
}

// A row of three buttons 100 x 60 at y = 40, x = 40, 200, 360 (ids 1, 2, 3).
std::vector<UINavCandidate> row() {
    return {candidate(1, box(40, 40, 100, 60)), candidate(2, box(200, 40, 100, 60)), candidate(3, box(360, 40, 100, 60))};
}

// Three rows of three, 200 x 60 cells at x = 40, 260, 480 and y = 40, 140, 240: id = 1 + 3 * row + column.
std::vector<UINavCandidate> grid() {
    std::vector<UINavCandidate> cells;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) cells.push_back(candidate(static_cast<uint32_t>(1 + 3 * r + c), box(40.0f + 220.0f * c, 40.0f + 100.0f * r, 200, 60)));
    }
    return cells;
}

// A 10 x 10 element centred on a point, for the cases that are about distances.
UIRect around(float x, float y) { return box(x - 5.0f, y - 5.0f, 10.0f, 10.0f); }

uint32_t number(entt::entity entity) { return static_cast<uint32_t>(entity); }

} // namespace

// ---- NavigateFocus ---------------------------------------------------------------------------------------------------------------------------

static void testAColumnStepsToTheNextRowAndBack() {
    const auto cells = column();
    CHECK_EQ(number(NavigateFocus(cells, id(1), UINavDirection::Down, false)), 2u);
    CHECK_EQ(number(NavigateFocus(cells, id(2), UINavDirection::Down, false)), 3u);
    CHECK_EQ(number(NavigateFocus(cells, id(3), UINavDirection::Up, false)), 2u);
    CHECK_EQ(number(NavigateFocus(cells, id(2), UINavDirection::Up, false)), 1u);
    CHECK_MSG(number(NavigateFocus(cells, id(1), UINavDirection::Down, false)) != 3u, "the nearest one, not the farthest");
}

static void testAColumnHasNothingToTheSide() {
    const auto cells = column();
    // Centres on one vertical line are not strictly to the left or the right of each other: focus stays where it is.
    for (const UINavDirection direction : {UINavDirection::Left, UINavDirection::Right}) {
        CHECK_EQ(number(NavigateFocus(cells, id(2), direction, false)), 2u);
        CHECK_EQ(number(NavigateFocus(cells, id(2), direction, true)), 2u);
    }
}

static void testARowStepsSidewaysAndHasNothingAboveOrBelow() {
    const auto cells = row();
    CHECK_EQ(number(NavigateFocus(cells, id(1), UINavDirection::Right, false)), 2u);
    CHECK_EQ(number(NavigateFocus(cells, id(2), UINavDirection::Right, false)), 3u);
    CHECK_EQ(number(NavigateFocus(cells, id(3), UINavDirection::Left, false)), 2u);
    CHECK_EQ(number(NavigateFocus(cells, id(2), UINavDirection::Left, false)), 1u);
    for (const UINavDirection direction : {UINavDirection::Up, UINavDirection::Down}) {
        CHECK_EQ(number(NavigateFocus(cells, id(2), direction, false)), 2u);
        CHECK_EQ(number(NavigateFocus(cells, id(2), direction, true)), 2u);
    }
}

static void testAGridStepsToTheCellBesideAndNeverTheDiagonal() {
    const auto cells = grid();
    // From the middle cell (id 5) each direction is the neighbour on that side.
    CHECK_EQ(number(NavigateFocus(cells, id(5), UINavDirection::Up, false)), 2u);
    CHECK_EQ(number(NavigateFocus(cells, id(5), UINavDirection::Down, false)), 8u);
    CHECK_EQ(number(NavigateFocus(cells, id(5), UINavDirection::Left, false)), 4u);
    CHECK_EQ(number(NavigateFocus(cells, id(5), UINavDirection::Right, false)), 6u);
    // From a corner the diagonal is farther than the edge cell on the same side, so it is never picked.
    CHECK_EQ(number(NavigateFocus(cells, id(1), UINavDirection::Down, false)), 4u);
    CHECK_EQ(number(NavigateFocus(cells, id(1), UINavDirection::Right, false)), 2u);
    CHECK_EQ(number(NavigateFocus(cells, id(9), UINavDirection::Up, false)), 6u);
    CHECK_EQ(number(NavigateFocus(cells, id(9), UINavDirection::Left, false)), 8u);
    // And off the edge nothing is chosen without wrap.
    CHECK_EQ(number(NavigateFocus(cells, id(1), UINavDirection::Up, false)), 1u);
    CHECK_EQ(number(NavigateFocus(cells, id(1), UINavDirection::Left, false)), 1u);
    CHECK_EQ(number(NavigateFocus(cells, id(9), UINavDirection::Down, false)), 9u);
    CHECK_EQ(number(NavigateFocus(cells, id(9), UINavDirection::Right, false)), 9u);
}

static void testTheSidewaysOffsetCountsDouble() {
    // Focus on a point at the origin. Going right: B is 260 along and 10 off (cost 260 + 2 * 10 = 280); E is 100 along and 100 off
    // (100 + 200 = 300); D is 100 along and 60 off (100 + 120 = 220). A nearer element far off to the side loses to one straight ahead,
    // and one only a little off to the side beats it.
    const UINavCandidate from = candidate(10, around(0, 0));
    const UINavCandidate b = candidate(11, around(260, 10));
    const UINavCandidate e = candidate(12, around(100, 100));
    const UINavCandidate d = candidate(13, around(100, 60));
    CHECK_EQ(number(NavigateFocus({from, b, e}, id(10), UINavDirection::Right, false)), 11u);
    CHECK_EQ(number(NavigateFocus({from, b, e, d}, id(10), UINavDirection::Right, false)), 13u);
    // The mirror: Left with the same offsets reflected.
    const UINavCandidate bl = candidate(21, around(-260, 10));
    const UINavCandidate el = candidate(22, around(-100, 100));
    CHECK_EQ(number(NavigateFocus({from, bl, el}, id(10), UINavDirection::Left, false)), 21u);
    // And vertically: Down with B 260 below and 10 aside, E 100 below and 100 aside.
    const UINavCandidate bd = candidate(31, around(10, 260));
    const UINavCandidate ed = candidate(32, around(100, 100));
    CHECK_EQ(number(NavigateFocus({from, bd, ed}, id(10), UINavDirection::Down, false)), 31u);
    const UINavCandidate bu = candidate(41, around(10, -260));
    const UINavCandidate eu = candidate(42, around(100, -100));
    CHECK_EQ(number(NavigateFocus({from, bu, eu}, id(10), UINavDirection::Up, false)), 41u);
}

// The weight is 2 and not 1 and not 3: two pairs, each straddling one of the neighbours. Going right from the origin, P is 100 along and 40 off, Q 200 along and straight.
// Counted double P costs 180 against Q's 200 (P is nearer); counted triple it would cost 220 (Q is). R is 100 along and 60 off: counted double 220 against 200 (Q), counted once 160 (R).
static void testTheSidewaysOffsetCountsExactlyTwiceAndNotOnceOrThrice() {
    const UINavCandidate from = candidate(10, around(0, 0));
    const UINavCandidate p = candidate(11, around(100, 40));
    const UINavCandidate q = candidate(12, around(200, 0));
    const UINavCandidate r = candidate(13, around(100, 60));
    CHECK_EQ(number(NavigateFocus({from, p, q}, id(10), UINavDirection::Right, false)), 11u);
    CHECK_EQ(number(NavigateFocus({from, r, q}, id(10), UINavDirection::Right, false)), 12u);
}

// A wrap counts the sideways offset against a candidate too (the farthest AND straightest on the far side), and it is only for when nothing lies ahead.
static void testAWrapChoosesTheFarthestStraightestAndNeverBeatsANeighbourAhead() {
    const UINavCandidate from = candidate(10, around(0, 0));
    // Nothing to the right. C is 100 left and 30 off, D 80 left and straight: by the weighting of the near side turned round (100 - 2 * 30 = 40 against 80) D is the farther-and-straighter.
    const UINavCandidate c = candidate(11, around(-100, 30));
    const UINavCandidate d = candidate(12, around(-80, 0));
    CHECK_EQ(number(NavigateFocus({from, c, d}, id(10), UINavDirection::Right, true)), 12u);
    CHECK_EQ(number(NavigateFocus({from, c, d}, id(10), UINavDirection::Right, false)), 10u);
    // With a neighbour ahead the wrap is not asked: from the middle of a column, down goes to the bottom one and not round to the top.
    const UINavCandidate ahead = candidate(13, around(50, 0));
    CHECK_EQ(number(NavigateFocus({from, c, d, ahead}, id(10), UINavDirection::Right, true)), 13u);
    CHECK_EQ(number(NavigateFocus(column(), id(2), UINavDirection::Down, true)), 3u);
    CHECK_EQ(number(NavigateFocus(column(), id(2), UINavDirection::Up, true)), 1u);
}

static void testATieGoesToTheSmallerSidewaysOffsetThenToTheEarlierCandidate() {
    const UINavCandidate from = candidate(10, around(0, 0));
    // P: 100 along, 50 off (cost 200). Q: 200 along, 0 off (cost 200). The same cost; Q is straight ahead.
    const UINavCandidate p = candidate(11, around(100, 50));
    const UINavCandidate q = candidate(12, around(200, 0));
    CHECK_EQ(number(NavigateFocus({from, p, q}, id(10), UINavDirection::Right, false)), 12u);
    CHECK_EQ(number(NavigateFocus({from, q, p}, id(10), UINavDirection::Right, false)), 12u);
    // Equal cost and equal offset (one above, one below): the earlier in the list.
    const UINavCandidate above = candidate(13, around(100, -50));
    CHECK_EQ(number(NavigateFocus({from, p, above}, id(10), UINavDirection::Right, false)), 11u);
    CHECK_EQ(number(NavigateFocus({from, above, p}, id(10), UINavDirection::Right, false)), 13u);
}

static void testWrapGoesToTheFarSideAndOnlyWhenAskedFor() {
    const auto cells = column();
    CHECK_EQ(number(NavigateFocus(cells, id(3), UINavDirection::Down, false)), 3u);
    CHECK_EQ(number(NavigateFocus(cells, id(3), UINavDirection::Down, true)), 1u);
    CHECK_EQ(number(NavigateFocus(cells, id(1), UINavDirection::Up, false)), 1u);
    CHECK_EQ(number(NavigateFocus(cells, id(1), UINavDirection::Up, true)), 3u);
    const auto cols = row();
    CHECK_EQ(number(NavigateFocus(cols, id(1), UINavDirection::Left, true)), 3u);
    CHECK_EQ(number(NavigateFocus(cols, id(3), UINavDirection::Right, true)), 1u);
    // A move that has somewhere to go never wraps.
    CHECK_EQ(number(NavigateFocus(cells, id(1), UINavDirection::Down, true)), 2u);
    // In a grid the far side is the same ROW or column, not any cell behind.
    const auto cellsOfAGrid = grid();
    CHECK_EQ(number(NavigateFocus(cellsOfAGrid, id(6), UINavDirection::Right, true)), 4u);
    CHECK_EQ(number(NavigateFocus(cellsOfAGrid, id(8), UINavDirection::Down, true)), 2u);
    CHECK_EQ(number(NavigateFocus(cellsOfAGrid, id(4), UINavDirection::Left, true)), 6u);
    CHECK_EQ(number(NavigateFocus(cellsOfAGrid, id(2), UINavDirection::Up, true)), 8u);
}

static void testAnElementAloneStaysFocusedEvenWithWrap() {
    const std::vector<UINavCandidate> alone = {candidate(1, box(40, 40, 200, 60))};
    for (const UINavDirection direction : {UINavDirection::Up, UINavDirection::Down, UINavDirection::Left, UINavDirection::Right}) {
        CHECK_EQ(number(NavigateFocus(alone, id(1), direction, false)), 1u);
        CHECK_EQ(number(NavigateFocus(alone, id(1), direction, true)), 1u);
    }
}

static void testAFocusThatIsNotAmongTheCandidatesMovesNowhere() {
    const auto cells = column();
    CHECK_MSG(NavigateFocus(cells, id(99), UINavDirection::Down, false) == entt::null, "a stranger is not a place to move from");
    CHECK_MSG(NavigateFocus(cells, entt::null, UINavDirection::Down, false) == entt::null, "and neither is nothing");
    CHECK_MSG(NavigateFocus({}, id(1), UINavDirection::Down, true) == entt::null, "and an empty list has nowhere to go");
}

// ---- FirstFocusable --------------------------------------------------------------------------------------------------------------------------

static void testTheFirstFocusIsTheTopmostThenTheLeftmost() {
    CHECK_EQ(number(UICanvas::FirstFocusable(column())), 1u);
    CHECK_EQ(number(UICanvas::FirstFocusable(row())), 1u);
    CHECK_EQ(number(UICanvas::FirstFocusable(grid())), 1u);
    // In another order of the same list.
    auto cells = grid();
    std::reverse(cells.begin(), cells.end());
    CHECK_EQ(number(UICanvas::FirstFocusable(cells)), 1u);
    // The topmost wins over a more leftward one lower down.
    const std::vector<UINavCandidate> staggered = {candidate(1, box(10, 200, 50, 50)), candidate(2, box(400, 20, 50, 50)), candidate(3, box(100, 120, 50, 50))};
    CHECK_EQ(number(UICanvas::FirstFocusable(staggered)), 2u);
    // On one row the leftmost, and on one spot the earlier.
    const std::vector<UINavCandidate> level = {candidate(1, box(300, 40, 50, 50)), candidate(2, box(20, 40, 50, 50)), candidate(3, box(20, 40, 50, 50))};
    CHECK_EQ(number(UICanvas::FirstFocusable(level)), 2u);
    CHECK_MSG(UICanvas::FirstFocusable({}) == entt::null, "nothing to focus is nothing");
}

// ---- UpdateNavigation ------------------------------------------------------------------------------------------------------------------------

namespace {

UINavigationSettings enabledSettings(bool wrap = false) {
    UINavigationSettings settings;
    settings.enabled = true;
    settings.wrap = wrap;
    return settings;
}

UINavigationState focusOn(uint32_t number, bool ring) {
    UINavigationState state;
    state.focused = id(number);
    state.ringVisible = ring;
    return state;
}

UINavInput pressed(bool up = false, bool down = false, bool left = false, bool right = false, bool accept = false) {
    UINavInput input;
    input.up = up;
    input.down = down;
    input.left = left;
    input.right = right;
    input.accept = accept;
    return input;
}

} // namespace

static void testDisabledNavigationClearsWhatItHeldAndDoesNothing() {
    const UINavResult result = UICanvas::UpdateNavigation(focusOn(2, true), UINavigationSettings{}, pressed(false, true), column());
    CHECK_MSG(result.state.focused == entt::null && !result.state.ringVisible, "off clears the focus and the ring");
    CHECK_MSG(result.activated == entt::null && result.stepped == entt::null && result.stepDirection == 0, "and activates and steps nothing");
    const UINavResult accept = UICanvas::UpdateNavigation(focusOn(2, true), UINavigationSettings{}, pressed(false, false, false, false, true), column());
    CHECK_MSG(accept.activated == entt::null, "an accept while off is nobody's");
}

static void testNothingHappensWithoutInput() {
    const UINavResult kept = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), UINavInput{}, column());
    CHECK_MSG(kept.state.focused == id(2) && kept.state.ringVisible, "a focus and a ring stay as they are");
    CHECK_MSG(kept.activated == entt::null && kept.stepped == entt::null, "and nothing is activated");
    const UINavResult none = UICanvas::UpdateNavigation(UINavigationState{}, enabledSettings(), UINavInput{}, column());
    CHECK_MSG(none.state.focused == entt::null && !none.state.ringVisible, "no input and no focus stays unfocused: navigation never takes focus by itself");
    UINavInput cancel;
    cancel.cancel = true;
    const UINavResult cancelled = UICanvas::UpdateNavigation(UINavigationState{}, enabledSettings(), cancel, column());
    CHECK_MSG(cancelled.state.focused == entt::null && !cancelled.state.ringVisible, "cancel is the game's input and does not start navigation");
    const UINavResult cancelledWhileFocused = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), cancel, column());
    CHECK_MSG(cancelledWhileFocused.state.focused == id(2) && cancelledWhileFocused.state.ringVisible && cancelledWhileFocused.activated == entt::null,
              "and does not move, hide or activate what is focused");
}

static void testTheFirstInputFocusesTheFirstElementAndNothingElse() {
    const UINavInput inputs[] = {pressed(true), pressed(false, true), pressed(false, false, true), pressed(false, false, false, true),
                                 pressed(false, false, false, false, true)};
    for (const UINavInput& input : inputs) {
        const UINavResult result = UICanvas::UpdateNavigation(UINavigationState{}, enabledSettings(), input, column());
        CHECK_MSG(result.state.focused == id(1) && result.state.ringVisible, "any input with nothing focused focuses the first element and shows the ring");
        CHECK_MSG(result.activated == entt::null && result.stepped == entt::null, "and the press that did it is not also an activation or a step");
    }
}

static void testAnInputWithTheRingHiddenOnlyShowsTheRing() {
    const UINavInput inputs[] = {pressed(true), pressed(false, true), pressed(false, false, true), pressed(false, false, false, true),
                                 pressed(false, false, false, false, true)};
    for (const UINavInput& input : inputs) {
        const UINavResult result = UICanvas::UpdateNavigation(focusOn(2, false), enabledSettings(), input, column());
        CHECK_MSG(result.state.focused == id(2) && result.state.ringVisible, "the first press after the pointer had the screen shows the ring where focus was");
        CHECK_MSG(result.activated == entt::null && result.stepped == entt::null, "and moves, activates and steps nothing");
    }
}

static void testADirectionMovesFocusWhileTheRingShows() {
    const UINavResult down = UICanvas::UpdateNavigation(focusOn(1, true), enabledSettings(), pressed(false, true), column());
    CHECK_MSG(down.state.focused == id(2) && down.state.ringVisible, "down moves to the next");
    const UINavResult up = UICanvas::UpdateNavigation(focusOn(3, true), enabledSettings(), pressed(true), column());
    CHECK(up.state.focused == id(2));
    const UINavResult right = UICanvas::UpdateNavigation(focusOn(1, true), enabledSettings(), pressed(false, false, false, true), row());
    CHECK(right.state.focused == id(2));
    const UINavResult left = UICanvas::UpdateNavigation(focusOn(3, true), enabledSettings(), pressed(false, false, true), row());
    CHECK(left.state.focused == id(2));
    const UINavResult atTheEnd = UICanvas::UpdateNavigation(focusOn(3, true), enabledSettings(), pressed(false, true), column());
    CHECK_MSG(atTheEnd.state.focused == id(3), "the end of the column is the end without wrap");
    const UINavResult wrapped = UICanvas::UpdateNavigation(focusOn(3, true), enabledSettings(true), pressed(false, true), column());
    CHECK_MSG(wrapped.state.focused == id(1), "and the top with it");
}

static void testAcceptActivatesAButtonAndAToggleAndNotASlider() {
    std::vector<UINavCandidate> cells = {candidate(1, box(40, 40, 200, 60), UINavKind::Button), candidate(2, box(40, 140, 200, 48), UINavKind::Toggle),
                                         candidate(3, box(40, 240, 360, 36), UINavKind::Slider)};
    const UINavResult button = UICanvas::UpdateNavigation(focusOn(1, true), enabledSettings(), pressed(false, false, false, false, true), cells);
    CHECK_MSG(button.activated == id(1) && button.stepped == entt::null, "accept on a button activates it");
    CHECK_MSG(button.state.focused == id(1) && button.state.ringVisible, "and focus stays");
    const UINavResult toggle = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), pressed(false, false, false, false, true), cells);
    CHECK_MSG(toggle.activated == id(2) && toggle.stepped == entt::null, "accept on a toggle activates it");
    const UINavResult slider = UICanvas::UpdateNavigation(focusOn(3, true), enabledSettings(), pressed(false, false, false, false, true), cells);
    CHECK_MSG(slider.activated == entt::null && slider.stepped == entt::null && slider.stepDirection == 0, "accept on a slider does nothing: it has no action");
}

static void testADirectionAlongASlidersAxisStepsItAndTheOthersMoveFocus() {
    // A horizontal slider between two buttons: left and right step it, up and down move focus.
    std::vector<UINavCandidate> cells = {candidate(1, box(40, 40, 200, 60)), candidate(2, box(40, 140, 360, 36), UINavKind::Slider, 0, true),
                                         candidate(3, box(40, 240, 200, 60))};
    const UINavResult right = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), pressed(false, false, false, true), cells);
    CHECK_MSG(right.stepped == id(2) && right.stepDirection == 1 && right.state.focused == id(2), "right steps a horizontal slider up and keeps focus on it");
    const UINavResult left = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), pressed(false, false, true), cells);
    CHECK_MSG(left.stepped == id(2) && left.stepDirection == -1 && left.state.focused == id(2), "left steps it down");
    const UINavResult down = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), pressed(false, true), cells);
    CHECK_MSG(down.stepped == entt::null && down.state.focused == id(3), "down leaves a horizontal slider");
    const UINavResult up = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), pressed(true), cells);
    CHECK_MSG(up.stepped == entt::null && up.state.focused == id(1), "and so does up");

    // A vertical slider: up is MORE (its maximum is at the top), down is less, left and right move focus.
    std::vector<UINavCandidate> sideBySide = {candidate(1, box(40, 40, 100, 60)), candidate(2, box(200, 40, 36, 200), UINavKind::Slider, 0, false),
                                              candidate(3, box(300, 40, 100, 60))};
    const UINavResult upV = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), pressed(true), sideBySide);
    CHECK_MSG(upV.stepped == id(2) && upV.stepDirection == 1, "up steps a vertical slider up");
    const UINavResult downV = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), pressed(false, true), sideBySide);
    CHECK_MSG(downV.stepped == id(2) && downV.stepDirection == -1, "down steps it down");
    const UINavResult rightV = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), pressed(false, false, false, true), sideBySide);
    CHECK_MSG(rightV.stepped == entt::null && rightV.state.focused == id(3), "right leaves a vertical slider");
    const UINavResult leftV = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), pressed(false, false, true), sideBySide);
    CHECK_MSG(leftV.stepped == entt::null && leftV.state.focused == id(1), "and so does left");
}

// A step is a slider's alone: the flag that says which way a slider runs means nothing on a button or a toggle, whatever it holds.
static void testOnlyASliderStepsWhateverTheAxisFlagOfAnotherKindSays() {
    for (const UINavKind kind : {UINavKind::Button, UINavKind::Toggle}) {
        const std::vector<UINavCandidate> cells = {candidate(1, box(40, 40, 200, 60)), candidate(2, box(40, 140, 200, 60), kind, 0, false),
                                                   candidate(3, box(40, 240, 200, 60))};
        const UINavResult down = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), pressed(false, true), cells);
        CHECK_MSG(down.stepped == entt::null && down.stepDirection == 0 && down.state.focused == id(3), "down leaves a button or a toggle, even one flagged vertical");
        const UINavResult up = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), pressed(true), cells);
        CHECK_MSG(up.stepped == entt::null && up.state.focused == id(1), "and so does up");
    }
}

static void testOneDirectionWinsPerFrameInTheOrderUpDownLeftRight() {
    const auto cells = grid();
    const UINavResult all = UICanvas::UpdateNavigation(focusOn(5, true), enabledSettings(), pressed(true, true, true, true), cells);
    CHECK_MSG(all.state.focused == id(2), "up wins over the rest");
    const UINavResult noUp = UICanvas::UpdateNavigation(focusOn(5, true), enabledSettings(), pressed(false, true, true, true), cells);
    CHECK_MSG(noUp.state.focused == id(8), "then down");
    const UINavResult noDown = UICanvas::UpdateNavigation(focusOn(5, true), enabledSettings(), pressed(false, false, true, true), cells);
    CHECK_MSG(noDown.state.focused == id(4), "then left");
    const UINavResult withAccept = UICanvas::UpdateNavigation(focusOn(5, true), enabledSettings(), pressed(false, false, false, true, true), cells);
    CHECK_MSG(withAccept.state.focused == id(6) && withAccept.activated == entt::null, "and a direction wins over an accept in the same frame");
}

static void testOnlyTheHighestLayerIsNavigable() {
    // A HUD on layer 0 and a pause menu on layer 9.
    std::vector<UINavCandidate> cells = {candidate(1, box(40, 40, 200, 60), UINavKind::Button, 0), candidate(2, box(40, 140, 200, 60), UINavKind::Button, 0),
                                         candidate(3, box(700, 300, 200, 60), UINavKind::Button, 9), candidate(4, box(700, 400, 200, 60), UINavKind::Button, 9)};
    const UINavResult first = UICanvas::UpdateNavigation(UINavigationState{}, enabledSettings(), pressed(false, true), cells);
    CHECK_MSG(first.state.focused == id(3), "the first focus is on the menu, not the HUD above it on screen");
    const UINavResult stepped = UICanvas::UpdateNavigation(focusOn(3, true), enabledSettings(), pressed(false, true), cells);
    CHECK_MSG(stepped.state.focused == id(4), "and moving stays in the menu");
    const UINavResult up = UICanvas::UpdateNavigation(focusOn(3, true), enabledSettings(true), pressed(true), cells);
    CHECK_MSG(up.state.focused == id(4), "wrapping stays in the menu too (the HUD is above on screen and is not a candidate)");
    const UINavResult lost = UICanvas::UpdateNavigation(focusOn(1, true), enabledSettings(), UINavInput{}, cells);
    CHECK_MSG(lost.state.focused == entt::null && !lost.state.ringVisible, "a focus on the HUD is lost when the menu opens, with no input at all");
    const UINavResult lostThenFocused = UICanvas::UpdateNavigation(focusOn(1, true), enabledSettings(), pressed(false, true), cells);
    CHECK_MSG(lostThenFocused.state.focused == id(3), "and the press of that frame focuses the menu's first");
    // The menu closes: its candidates are gone.
    cells.erase(cells.begin() + 2, cells.end());
    const UINavResult afterClose = UICanvas::UpdateNavigation(focusOn(3, true), enabledSettings(), UINavInput{}, cells);
    CHECK_MSG(afterClose.state.focused == entt::null && !afterClose.state.ringVisible, "closing it loses its focus");
    const UINavResult back = UICanvas::UpdateNavigation(afterClose.state, enabledSettings(), pressed(false, true), cells);
    CHECK_MSG(back.state.focused == id(1), "and the next press goes to the HUD, from the top");
}

static void testAFocusThatIsNoLongerACandidateIsLost() {
    auto cells = column();
    cells.erase(cells.begin() + 1);   // element 2 hid, was disabled or was clipped away
    const UINavResult lost = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), UINavInput{}, cells);
    CHECK_MSG(lost.state.focused == entt::null && !lost.state.ringVisible, "focus on an element that is gone is dropped, ring and all");
    const UINavResult refocused = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), pressed(false, true), cells);
    CHECK_MSG(refocused.state.focused == id(1), "an input the same frame focuses from the top: it does not step from a place that is gone");
    const UINavResult none = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), pressed(false, true), {});
    CHECK_MSG(none.state.focused == entt::null && !none.state.ringVisible, "with no candidate at all there is nothing to focus");
}

static void testThePointerMovingHidesTheRingButKeepsTheFocus() {
    UINavInput moved;
    moved.pointerMoved = true;
    const UINavResult hidden = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), moved, column());
    CHECK_MSG(hidden.state.focused == id(2) && !hidden.state.ringVisible, "the ring goes and the focus stays");
    const UINavResult stays = UICanvas::UpdateNavigation(focusOn(2, false), enabledSettings(), moved, column());
    CHECK_MSG(stays.state.focused == id(2) && !stays.state.ringVisible, "(and stays hidden)");
    const UINavResult none = UICanvas::UpdateNavigation(UINavigationState{}, enabledSettings(), moved, column());
    CHECK_MSG(none.state.focused == entt::null, "the pointer never gives focus");

    // An input on the same frame wins: the ring stays, and the input is read as it would be without the pointer.
    UINavInput both = pressed(false, true);
    both.pointerMoved = true;
    const UINavResult moveWins = UICanvas::UpdateNavigation(focusOn(1, true), enabledSettings(), both, column());
    CHECK_MSG(moveWins.state.focused == id(2) && moveWins.state.ringVisible, "a press the same frame as a pointer move still moves, with the ring showing");
    const UINavResult revealWins = UICanvas::UpdateNavigation(focusOn(1, false), enabledSettings(), both, column());
    CHECK_MSG(revealWins.state.focused == id(1) && revealWins.state.ringVisible, "and with the ring hidden it reveals it");
}

static void testAnAcceptAndAStepAreOnlyFromTheFocusedElement() {
    // The activation names the FOCUSED element, whatever the others are.
    std::vector<UINavCandidate> cells = {candidate(1, box(40, 40, 200, 60)), candidate(2, box(40, 140, 200, 60))};
    const UINavResult second = UICanvas::UpdateNavigation(focusOn(2, true), enabledSettings(), pressed(false, false, false, false, true), cells);
    CHECK(second.activated == id(2));
    const UINavResult first = UICanvas::UpdateNavigation(focusOn(1, true), enabledSettings(), pressed(false, false, false, false, true), cells);
    CHECK(first.activated == id(1));
}

// ---- UIInput::Update over a registry ---------------------------------------------------------------------------------------------------------

namespace {

const UICanvas::StackedLayout kNoStacks;

UIRect screen() { return {glm::vec2(0.0f, 0.0f), glm::vec2(1920.0f, 1080.0f)}; }

UICanvas::UIPointer away() {
    UICanvas::UIPointer pointer;
    pointer.position = glm::vec2(-1.0f, -1.0f);
    pointer.active = false;
    return pointer;
}

entt::entity addButton(entt::registry& registry, const glm::vec2& offset, const glm::vec2& size = glm::vec2(200.0f, 60.0f), int32_t layer = 0) {
    const auto entity = registry.create();
    auto& button = registry.emplace<UIButtonComponent>(entity);
    button.anchor = UIAnchor::TopLeft;
    button.offset = offset;
    button.size = size;
    if (layer != 0) registry.emplace<UIOrderComponent>(entity).layer = layer;
    return entity;
}

entt::entity addToggle(entt::registry& registry, const glm::vec2& offset, int group = 0, bool checked = false) {
    const auto entity = registry.create();
    auto& toggle = registry.emplace<UIToggleComponent>(entity);
    toggle.anchor = UIAnchor::TopLeft;
    toggle.offset = offset;
    toggle.size = glm::vec2(200.0f, 48.0f);
    toggle.group = group;
    toggle.checked = checked;
    return entity;
}

entt::entity addSlider(entt::registry& registry, const glm::vec2& offset, float value = 0.5f, bool horizontal = true) {
    const auto entity = registry.create();
    auto& slider = registry.emplace<UISliderComponent>(entity);
    slider.anchor = UIAnchor::TopLeft;
    slider.offset = offset;
    slider.size = horizontal ? glm::vec2(360.0f, 36.0f) : glm::vec2(36.0f, 360.0f);
    slider.horizontal = horizontal;
    slider.value = value;
    return entity;
}

void turnNavigationOn(entt::registry& registry, bool wrap = false) {
    UINavigationSettings settings;
    settings.enabled = true;
    settings.wrap = wrap;
    registry.ctx().insert_or_assign(settings);
}

// One frame with the pointer nowhere, the keys not typing, and `input` as what the frame owner published.
void frame(entt::registry& registry, const UINavInput& input, const UICanvas::StackedLayout& stacked = kNoStacks) {
    registry.ctx().insert_or_assign(input);
    UIInput::Update(registry, screen(), away(), UICanvas::UIKeyboard{}, stacked);
}

entt::entity focusedOf(const entt::registry& registry) {
    const auto* state = registry.ctx().find<UINavigationState>();
    return state != nullptr ? state->focused : entt::null;
}

bool ringOf(const entt::registry& registry) {
    const auto* state = registry.ctx().find<UINavigationState>();
    return state != nullptr && state->ringVisible;
}

} // namespace

static void testNavigationThatWasNeverTurnedOnDoesNothingAndLeavesNoTrace() {
    entt::registry registry;
    const auto play = addButton(registry, glm::vec2(40.0f, 40.0f));
    frame(registry, pressed(false, true));
    frame(registry, pressed(false, false, false, false, true));
    CHECK_MSG(registry.ctx().find<UINavigationState>() == nullptr, "no state is made for a game that never asked for navigation");
    CHECK_MSG(!registry.get<UIButtonComponent>(play).clicked && !registry.get<UIButtonComponent>(play).clickPending, "and an accept clicks nothing");

    // Settings that are present and off are the same.
    registry.ctx().insert_or_assign(UINavigationSettings{});
    frame(registry, pressed(false, true));
    frame(registry, pressed(false, false, false, false, true));
    CHECK_MSG(registry.ctx().find<UINavigationState>() == nullptr, "off in the settings makes no state either");
    CHECK_MSG(!registry.get<UIButtonComponent>(play).clickPending, "and clicks nothing");
}

static void testTurningNavigationOffClearsTheFocus() {
    entt::registry registry;
    addButton(registry, glm::vec2(40.0f, 40.0f));
    turnNavigationOn(registry);
    frame(registry, pressed(false, true));
    CHECK_MSG(focusedOf(registry) != entt::null && ringOf(registry), "focused and showing");
    registry.ctx().insert_or_assign(UINavigationSettings{});
    frame(registry, UINavInput{});
    CHECK_MSG(focusedOf(registry) == entt::null && !ringOf(registry), "off puts them away on the next frame");
}

static void testTheFirstInputFocusesTheTopmostButtonAndTheRestMoveByPosition() {
    entt::registry registry;
    // Created out of order on purpose: the geometry decides, not the creation order.
    const auto third = addButton(registry, glm::vec2(40.0f, 240.0f));
    const auto first = addButton(registry, glm::vec2(40.0f, 40.0f));
    const auto second = addButton(registry, glm::vec2(40.0f, 140.0f));
    turnNavigationOn(registry);

    frame(registry, pressed(false, true));
    CHECK_MSG(focusedOf(registry) == first && ringOf(registry), "the first press focuses the topmost");
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == second);
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == third);
    frame(registry, pressed(false, true));
    CHECK_MSG(focusedOf(registry) == third, "and stays at the end");
    frame(registry, pressed(true));
    CHECK(focusedOf(registry) == second);
    frame(registry, UINavInput{});
    CHECK_MSG(focusedOf(registry) == second && ringOf(registry), "a frame with no input keeps both");
}

// An entity that holds two widget components (a button and a slider, say) is a candidate twice; the walk is from its FIRST listing, and so is the kind an accept reads
// (the first sweep of S14's statements found the `break` of each search held by nothing).
static void testAnEntityListedTwiceIsTakenAtItsFirstListing() {
    const std::vector<UINavCandidate> cells = {candidate(1, box(40, 40, 200, 60)), candidate(2, box(40, 140, 200, 60)), candidate(1, box(40, 540, 200, 60))};
    CHECK_EQ(number(NavigateFocus(cells, id(1), UINavDirection::Down, false)), 2u);

    const std::vector<UINavCandidate> kinds = {candidate(1, box(40, 40, 200, 60), UINavKind::Button), candidate(2, box(40, 140, 200, 60)),
                                               candidate(1, box(40, 40, 200, 60), UINavKind::Slider)};
    const UINavResult accept = UICanvas::UpdateNavigation(focusOn(1, true), enabledSettings(), pressed(false, false, false, false, true), kinds);
    CHECK_MSG(accept.activated == id(1), "an accept reads the first listing's kind: a button, so it is pressed");
}

static void testWrapIsTheSettingsChoice() {
    entt::registry registry;
    const auto first = addButton(registry, glm::vec2(40.0f, 40.0f));
    const auto second = addButton(registry, glm::vec2(40.0f, 140.0f));
    turnNavigationOn(registry, true);
    frame(registry, pressed(false, true));
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == second);
    frame(registry, pressed(false, true));
    CHECK_MSG(focusedOf(registry) == first, "wrap on: past the last is the first");
    frame(registry, pressed(true));
    CHECK_MSG(focusedOf(registry) == second, "and the other way");
    turnNavigationOn(registry, false);
    frame(registry, pressed(true));
    frame(registry, pressed(true));
    CHECK_MSG(focusedOf(registry) == first, "wrap off again: stays at the top");
}

static void testTheInputIsConsumedByTheFrameThatReadsIt() {
    entt::registry registry;
    const auto first = addButton(registry, glm::vec2(40.0f, 40.0f));
    addButton(registry, glm::vec2(40.0f, 140.0f));
    turnNavigationOn(registry);
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == first);
    const auto* left = registry.ctx().find<UINavInput>();
    CHECK_MSG(left != nullptr && !left->up && !left->down && !left->left && !left->right && !left->accept && !left->cancel && !left->pointerMoved,
              "what the frame owner published is spent");
    // A frame whose owner published nothing must not repeat the last press.
    UIInput::Update(registry, screen(), away(), UICanvas::UIKeyboard{}, kNoStacks);
    UIInput::Update(registry, screen(), away(), UICanvas::UIKeyboard{}, kNoStacks);
    CHECK_MSG(focusedOf(registry) == first, "and it does not repeat on a frame that was handed none");
}

static void testAcceptClicksAButtonExactlyAsAPointerReleaseDoes() {
    entt::registry registry;
    EntityIds::AssignAll(registry);
    const auto play = addButton(registry, glm::vec2(40.0f, 40.0f));
    const auto quit = addButton(registry, glm::vec2(40.0f, 140.0f));
    EntityIds::AssignAll(registry);
    turnNavigationOn(registry);

    frame(registry, pressed(false, true));
    CHECK_MSG(!registry.get<UIButtonComponent>(play).clicked && !registry.get<UIButtonComponent>(play).clickPending, "the press that only focuses clicks nothing");

    frame(registry, pressed(false, false, false, false, true));
    auto& button = registry.get<UIButtonComponent>(play);
    CHECK_MSG(button.clicked, "an accept on the focused button is a click this frame");
    CHECK_MSG(button.clickPending, "and is held for the tick that asks next, as a release's is");
    CHECK_MSG(!registry.get<UIButtonComponent>(quit).clicked && !registry.get<UIButtonComponent>(quit).clickPending, "and the other button is not clicked");

    UIInput::BeginTickClicks(registry);
    CHECK_MSG(button.clickedThisTick, "the next tick reads it");
    const std::vector<uint64_t> clicks = UIInput::ClicksThisTick(registry);
    CHECK_MSG(clicks.size() == 1 && clicks[0] == UIInput::ClickKeyOf(registry, play), "and a recording of the tick names this button");

    frame(registry, UINavInput{});
    CHECK_MSG(!button.clicked, "the frame flag is a frame's, as a pointer click's is");
}

static void testAnAcceptThatNoTickHasReadIsDiscardedLikeAPointerClick() {
    entt::registry registry;
    const auto play = addButton(registry, glm::vec2(40.0f, 40.0f));
    turnNavigationOn(registry);
    frame(registry, pressed(false, true));
    frame(registry, pressed(false, false, false, false, true));
    CHECK(registry.get<UIButtonComponent>(play).clickPending);
    UIInput::DiscardPendingClicks(registry);
    CHECK_MSG(!registry.get<UIButtonComponent>(play).clickPending, "a frame that runs no tick throws the activation away with the clicks");
    UIInput::BeginTickClicks(registry);
    CHECK_MSG(!registry.get<UIButtonComponent>(play).clickedThisTick, "so the first tick after Play does not fire what a menu did");
}

static void testAcceptFlipsACheckboxAndChoosesARadioAndLatchesTheChange() {
    entt::registry registry;
    EntityIds::AssignAll(registry);
    const auto box1 = addToggle(registry, glm::vec2(40.0f, 40.0f));
    const auto radioA = addToggle(registry, glm::vec2(40.0f, 140.0f), 1, true);
    const auto radioB = addToggle(registry, glm::vec2(40.0f, 240.0f), 1, false);
    EntityIds::AssignAll(registry);
    turnNavigationOn(registry);

    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == box1);
    frame(registry, pressed(false, false, false, false, true));
    CHECK_MSG(registry.get<UIToggleComponent>(box1).checked, "accept flips a checkbox");
    CHECK_MSG(registry.get<UIToggleComponent>(box1).changedPending, "and latches the change for the tick, as a click does");
    frame(registry, pressed(false, false, false, false, true));
    CHECK_MSG(!registry.get<UIToggleComponent>(box1).checked, "again flips it back");

    frame(registry, pressed(false, true));
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == radioB);
    frame(registry, pressed(false, false, false, false, true));
    CHECK_MSG(registry.get<UIToggleComponent>(radioB).checked && !registry.get<UIToggleComponent>(radioA).checked, "accept on a radio chooses it and unchecks its group");
    CHECK_MSG(registry.get<UIToggleComponent>(radioA).changedPending && registry.get<UIToggleComponent>(radioB).changedPending, "both members' changes are latched");

    UIInput::BeginTickClicks(registry);
    int changed = 0;
    for (const Input::UiValue& value : UIInput::ValuesThisTick(registry)) changed += value.changed ? 1 : 0;
    CHECK_MSG(changed >= 2, "the tick is handed the changes: a recording of a navigated session holds them");
}

static void testLeftAndRightStepAFocusedSliderAndAcceptDoesNot() {
    entt::registry registry;
    const auto volume = addSlider(registry, glm::vec2(40.0f, 40.0f), 0.5f);
    auto& slider = registry.get<UISliderComponent>(volume);
    slider.step = 0.1f;
    turnNavigationOn(registry);

    frame(registry, pressed(false, false, false, true));
    CHECK_MSG(focusedOf(registry) == volume && ringOf(registry), "the first press focuses it and does not step it");
    CHECK_NEAR(slider.value, 0.5f);

    frame(registry, pressed(false, false, false, true));
    CHECK_NEAR(slider.value, 0.6f);
    CHECK_MSG(slider.changedPending, "a step latches the change");
    frame(registry, pressed(false, false, true));
    frame(registry, pressed(false, false, true));
    CHECK_NEAR(slider.value, 0.4f);
    frame(registry, pressed(false, false, false, false, true));
    CHECK_NEAR(slider.value, 0.4f);

    for (int i = 0; i < 20; ++i) frame(registry, pressed(false, false, false, true));
    CHECK_NEAR(slider.value, 1.0f);
    slider.changedPending = false;
    frame(registry, pressed(false, false, false, true));
    CHECK_MSG(!slider.changedPending, "stepping past the end changes nothing, so latches nothing");
    for (int i = 0; i < 20; ++i) frame(registry, pressed(false, false, true));
    CHECK_NEAR(slider.value, 0.0f);
}

static void testAVerticalSliderStepsWithUpAndDown() {
    entt::registry registry;
    const auto fader = addSlider(registry, glm::vec2(300.0f, 40.0f), 0.5f, false);
    registry.get<UISliderComponent>(fader).step = 0.25f;
    turnNavigationOn(registry);
    frame(registry, pressed(false, true));
    frame(registry, pressed(true));
    CHECK_NEAR(registry.get<UISliderComponent>(fader).value, 0.75f);
    frame(registry, pressed(false, true));
    frame(registry, pressed(false, true));
    CHECK_NEAR(registry.get<UISliderComponent>(fader).value, 0.25f);
    CHECK_MSG(focusedOf(registry) == fader, "up and down step it and focus stays");
}

static void testAStepReachesTheTickAsAChangeAndAsAnEvent() {
    entt::registry registry;
    EntityIds::AssignAll(registry);
    const auto volume = addSlider(registry, glm::vec2(40.0f, 40.0f), 0.5f);
    registry.get<UISliderComponent>(volume).step = 0.25f;
    EntityIds::AssignAll(registry);
    turnNavigationOn(registry);
    frame(registry, pressed(false, false, false, true));
    frame(registry, pressed(false, false, false, true));
    UIInput::BeginTickClicks(registry);
    const std::vector<Input::UiValue> values = UIInput::ValuesThisTick(registry);
    CHECK_MSG(values.size() == 1 && values[0].slider && values[0].changed, "the tick is handed the slider with its change");
}

static void testMixedElementsAreReachedByPosition() {
    entt::registry registry;
    const auto button = addButton(registry, glm::vec2(40.0f, 40.0f));
    const auto toggle = addToggle(registry, glm::vec2(40.0f, 140.0f));
    const auto slider = addSlider(registry, glm::vec2(40.0f, 240.0f));
    turnNavigationOn(registry);
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == button);
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == toggle);
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == slider);
    frame(registry, pressed(true));
    CHECK(focusedOf(registry) == toggle);
}

static void testHiddenDisabledAndClippedElementsCannotBeFocused() {
    entt::registry registry;
    const auto first = addButton(registry, glm::vec2(40.0f, 40.0f));
    const auto invisible = addButton(registry, glm::vec2(40.0f, 140.0f));
    const auto disabled = addButton(registry, glm::vec2(40.0f, 240.0f));
    const auto disabledToggle = addToggle(registry, glm::vec2(40.0f, 340.0f));
    const auto contained = addButton(registry, glm::vec2(40.0f, 440.0f));
    const auto clipped = addButton(registry, glm::vec2(40.0f, 540.0f));
    const auto last = addButton(registry, glm::vec2(40.0f, 640.0f));
    registry.get<UIButtonComponent>(invisible).visible = false;
    registry.get<UIButtonComponent>(disabled).enabled = false;
    registry.get<UIToggleComponent>(disabledToggle).enabled = false;
    UICanvas::StackedLayout stacked;
    stacked.hidden.insert(contained);
    stacked.clips[clipped] = UIRect{glm::vec2(10.0f, 10.0f), glm::vec2(10.0f, 10.0f)};
    turnNavigationOn(registry);

    frame(registry, pressed(false, true), stacked);
    CHECK(focusedOf(registry) == first);
    frame(registry, pressed(false, true), stacked);
    CHECK_MSG(focusedOf(registry) == last, "down passes the invisible, the disabled, the hidden-by-a-container and the clipped ones");
    frame(registry, pressed(true), stacked);
    CHECK(focusedOf(registry) == first);
}

// The three kinds are candidates by one rule: a toggle and a slider that are invisible, disabled, hidden by their container or clipped away are passed over as a button is.
static void testAToggleAndASliderAreCandidatesByTheSameRulesAsAButton() {
    for (int kind = 0; kind < 2; ++kind) {
        for (int condition = 0; condition < 4; ++condition) {
            entt::registry registry;
            const auto first = addButton(registry, glm::vec2(40.0f, 40.0f));
            const auto subject = kind == 0 ? addToggle(registry, glm::vec2(40.0f, 140.0f)) : addSlider(registry, glm::vec2(40.0f, 140.0f));
            // As wide as the buttons round it: a slider's own 360 would put its centre 80 pixels off theirs, and the sideways offset (counted twice) would make the button below
            // the nearer one even where the slider is perfectly able to be focused, so the case would pass a slider no rule excluded.
            if (kind == 1) registry.get<UISliderComponent>(subject).size = glm::vec2(200.0f, 36.0f);
            const auto last = addButton(registry, glm::vec2(40.0f, 240.0f));
            UICanvas::StackedLayout stacked;
            switch (condition) {
            case 0: if (kind == 0) registry.get<UIToggleComponent>(subject).visible = false; else registry.get<UISliderComponent>(subject).visible = false; break;
            case 1: if (kind == 0) registry.get<UIToggleComponent>(subject).enabled = false; else registry.get<UISliderComponent>(subject).enabled = false; break;
            case 2: stacked.hidden.insert(subject); break;
            default: stacked.clips[subject] = UIRect{glm::vec2(10.0f, 10.0f), glm::vec2(10.0f, 10.0f)}; break;
            }
            turnNavigationOn(registry);
            const std::string what = std::string(kind == 0 ? "a toggle" : "a slider") + (condition == 0 ? " that is invisible" : condition == 1 ? " that is disabled" : condition == 2 ? " that is hidden by its container" : " that is clipped away");
            frame(registry, pressed(false, true), stacked);
            CHECK_MSG(focusedOf(registry) == first, what + ": the first focus is the button above it");
            frame(registry, pressed(false, true), stacked);
            CHECK_MSG(focusedOf(registry) == last, what + " is passed over by down");
        }
    }
    // The controls: with nothing wrong with it the subject IS reached, so the cases above pass over something that was there to be reached.
    for (int kind = 0; kind < 2; ++kind) {
        entt::registry registry;
        addButton(registry, glm::vec2(40.0f, 40.0f));
        const auto subject = kind == 0 ? addToggle(registry, glm::vec2(40.0f, 140.0f)) : addSlider(registry, glm::vec2(40.0f, 140.0f));
        if (kind == 1) registry.get<UISliderComponent>(subject).size = glm::vec2(200.0f, 36.0f);
        addButton(registry, glm::vec2(40.0f, 240.0f));
        turnNavigationOn(registry);
        frame(registry, pressed(false, true));
        frame(registry, pressed(false, true));
        CHECK_MSG(focusedOf(registry) == subject, kind == 0 ? "the control: a toggle with nothing wrong is reached" : "the control: a slider with nothing wrong is reached");
    }
}

// A menu on a raised layer owns navigation whatever kind its elements are: a toggle and a slider carry their layer to the navigation as a button does.
static void testAToggleAndASliderOnARaisedLayerOwnNavigationToo() {
    for (int kind = 0; kind < 2; ++kind) {
        entt::registry registry;
        addButton(registry, glm::vec2(40.0f, 40.0f));   // the HUD, layer 0
        const auto raised = kind == 0 ? addToggle(registry, glm::vec2(700.0f, 300.0f)) : addSlider(registry, glm::vec2(700.0f, 300.0f));
        registry.emplace<UIOrderComponent>(raised).layer = 9;
        const auto below = addButton(registry, glm::vec2(700.0f, 400.0f), glm::vec2(200.0f, 60.0f), 9);
        turnNavigationOn(registry);
        frame(registry, pressed(false, true));
        CHECK_MSG(focusedOf(registry) == raised, std::string(kind == 0 ? "a raised toggle" : "a raised slider") + " is the first thing a raised menu focuses: it is on the menu's layer");
        frame(registry, pressed(false, true));
        CHECK(focusedOf(registry) == below);
    }
}

// Every kind is measured at the UI's scale, as the layout and input passes measure it: with the player's factor at 2 the neighbours are where twice their offsets put them, and the subject is too.
// The answer is held against an oracle built from UICanvas::Place at that scale, and against the answer the same candidates give with the SUBJECT measured at scale 1, which must differ (a case that cannot
// tell the two apart would pass a pass that forgot the scale).
static void testEveryKindIsMeasuredAtTheScaleOfTheUI() {
    enum Kind { kButton, kToggle, kSlider };
    const glm::vec2 sizes[] = {glm::vec2(200.0f, 60.0f), glm::vec2(200.0f, 48.0f), glm::vec2(360.0f, 36.0f)};
    for (const Kind subjectKind : {kButton, kToggle, kSlider}) {
        const Kind otherKind = subjectKind == kButton ? kToggle : kButton;
        entt::registry registry;
        UICanvas::UIScaleSettings scale;
        scale.userScale = 2.0f;
        registry.ctx().insert_or_assign(scale);
        const auto add = [&](Kind kind, const glm::vec2& offset) {
            return kind == kButton ? addButton(registry, offset) : kind == kToggle ? addToggle(registry, offset) : addSlider(registry, offset);
        };
        const glm::vec2 at[] = {glm::vec2(100.0f, 100.0f), glm::vec2(0.0f, 300.0f), glm::vec2(100.0f, 300.0f)};
        const auto subject = add(subjectKind, at[0]);
        const auto a = add(otherKind, at[1]);
        const auto b = add(otherKind, at[2]);
        const Kind kinds[] = {subjectKind, otherKind, otherKind};

        const auto oracle = [&](float subjectScale) {
            std::vector<UINavCandidate> cells;
            for (uint32_t i = 0; i < 3; ++i) {
                const float s = i == 0 ? subjectScale : 2.0f;
                cells.push_back(candidate(i + 1, UICanvas::Place(UIAnchor::TopLeft, at[i] * s, sizes[kinds[i]] * s, screen())));
            }
            return number(NavigateFocus(cells, id(1), UINavDirection::Down, false));
        };
        const uint32_t expected = oracle(2.0f);
        CHECK_MSG(expected != oracle(1.0f), "the case can tell a subject measured at the scale from one measured at 1");

        turnNavigationOn(registry);
        frame(registry, pressed(false, true));
        CHECK(focusedOf(registry) == subject);
        frame(registry, pressed(false, true));
        const entt::entity want = expected == 2u ? a : b;
        CHECK_MSG(focusedOf(registry) == want, "down goes where the scaled rectangles say, whatever kind the subject is");
    }
}

// Navigation turned off puts the focus away even while a text field holds the keyboard: a field suspends a navigation that is on, and has no say in one that is off.
static void testTurningNavigationOffWhileAFieldHoldsTheKeyboardStillPutsTheFocusAway() {
    entt::registry registry;
    const auto play = addButton(registry, glm::vec2(40.0f, 40.0f));
    const auto name = registry.create();
    auto& field = registry.emplace<UITextFieldComponent>(name);
    field.anchor = UIAnchor::TopLeft;
    field.offset = glm::vec2(500.0f, 500.0f);
    field.size = glm::vec2(300.0f, 50.0f);
    turnNavigationOn(registry);
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == play && ringOf(registry));
    field.focused = true;
    registry.ctx().insert_or_assign(UINavigationSettings{});
    frame(registry, UINavInput{});
    CHECK_MSG(focusedOf(registry) == entt::null && !ringOf(registry), "off clears the focus, a field or no field");
}

// S14: the settings menu a person walks with a pad on the laptops (tests/fixtures/ui/ui_widgets.scene, docs/planning/2026-12-13-s14-local-handoff.md) is walked here first, on the
// reference 1920x1080 layout, so the handoff's expected order is a held fact and not a prediction, and the geometry of the fixture (the widths that keep a column of different widgets
// one column to the sideways rule) cannot be edited into a menu a pad cannot walk. The pad's focus is where SettingsMenuScript leaves it after its first tick: on the volume slider, the ring hidden.
static void testTheFixtureSettingsMenuIsWalkedInTheOrderTheHandoffExpects() {
    entt::registry registry;
    const auto loaded = SceneSerializer::Deserialize(registry, "tests/fixtures/ui/ui_widgets.scene");
    CHECK_MSG(loaded.ok, "the fixture menu loads: " + loaded.message);
    if (!loaded.ok) return;
    const auto byTag = [&](const std::string& tag) {
        for (auto [entity, tagged] : registry.view<TagComponent>().each()) {
            if (tagged.tag == tag) return entity;
        }
        return entt::entity{entt::null};
    };
    const auto tagOf = [&](entt::entity entity) -> std::string {
        const auto* tagged = entity == entt::null ? nullptr : registry.try_get<TagComponent>(entity);
        return tagged != nullptr ? tagged->tag : std::string("(nothing)");
    };

    turnNavigationOn(registry);
    UINavigationState start;
    start.focused = byTag("MusicVolume");
    registry.ctx().insert_or_assign(start);
    CHECK(start.focused != entt::null);

    frame(registry, UINavInput{});
    CHECK_MSG(tagOf(focusedOf(registry)) == "MusicVolume" && !ringOf(registry), "a focus the script gave shows no ring until somebody presses");
    frame(registry, pressed(false, true));
    CHECK_MSG(tagOf(focusedOf(registry)) == "MusicVolume" && ringOf(registry), "the first press shows the ring on it and moves nothing");

    // Down, in the order a person reads the menu: the slider, the mute box, the scale slider, the three radios, the skinned button; and the disabled one under it is never reached.
    const std::vector<std::string> down = {"Muted", "MenuScale", "Difficulty Easy", "Difficulty Normal", "Difficulty Hard", "Apply Button", "Apply Button"};
    for (size_t i = 0; i < down.size(); ++i) {
        frame(registry, pressed(false, true));
        CHECK_MSG(tagOf(focusedOf(registry)) == down[i], "down, press " + std::to_string(i + 1) + ": expected " + down[i] + ", got " + tagOf(focusedOf(registry)));
    }
    frame(registry, pressed(false, false, false, true));
    CHECK_MSG(tagOf(focusedOf(registry)) == "Back Button", "right from the skinned button is the colour-fill one beside it");
    frame(registry, pressed(true));
    CHECK_MSG(tagOf(focusedOf(registry)) == "Difficulty Hard", "and up from it is the last radio");
    // Back up the column.
    for (const char* expected : {"Difficulty Normal", "Difficulty Easy", "MenuScale", "Muted", "MusicVolume"}) {
        frame(registry, pressed(true));
        CHECK_MSG(tagOf(focusedOf(registry)) == expected, std::string("up: expected ") + expected + ", got " + tagOf(focusedOf(registry)));
    }
    // A horizontal slider steps with left and right and keeps the focus: 0.6 in steps of 0.05.
    const auto volume = byTag("MusicVolume");
    frame(registry, pressed(false, false, false, true));
    CHECK_NEAR(registry.get<UISliderComponent>(volume).value, 0.65f);
    frame(registry, pressed(false, false, true));
    frame(registry, pressed(false, false, true));
    CHECK_NEAR(registry.get<UISliderComponent>(volume).value, 0.55f);
    CHECK_MSG(tagOf(focusedOf(registry)) == "MusicVolume", "stepping leaves the focus where it is");
    // Accept flips the mute box, and chooses a radio (unchecking the one before).
    frame(registry, pressed(false, true));
    frame(registry, pressed(false, false, false, false, true));
    CHECK_MSG(registry.get<UIToggleComponent>(byTag("Muted")).checked, "accept on the mute box checks it");
    // Right from the mute box is the vertical fader, which steps with UP and DOWN (its axis), keeps the focus and is left again by a left press.
    frame(registry, pressed(false, false, false, true));
    CHECK_MSG(tagOf(focusedOf(registry)) == "Fader", "right from the mute box is the fader");
    const auto fader = byTag("Fader");
    frame(registry, pressed(false, true));
    CHECK_NEAR(registry.get<UISliderComponent>(fader).value, 4.0f);
    frame(registry, pressed(true));
    frame(registry, pressed(true));
    CHECK_NEAR(registry.get<UISliderComponent>(fader).value, 6.0f);
    CHECK_MSG(tagOf(focusedOf(registry)) == "Fader", "up and down step a vertical slider and leave the focus on it");
    frame(registry, pressed(false, false, true));
    CHECK_MSG(tagOf(focusedOf(registry)) == "Muted", "left from the fader is back in the column");
    // Choosing Hard leaves one member of the group checked.
    for (int i = 0; i < 4; ++i) frame(registry, pressed(false, true));
    CHECK_MSG(tagOf(focusedOf(registry)) == "Difficulty Hard", "four downs from the mute box reach Hard");
    frame(registry, pressed(false, false, false, false, true));
    CHECK_MSG(registry.get<UIToggleComponent>(byTag("Difficulty Hard")).checked && !registry.get<UIToggleComponent>(byTag("Difficulty Normal")).checked &&
                  !registry.get<UIToggleComponent>(byTag("Difficulty Easy")).checked,
              "accept on Hard chooses it and unchecks the one that was");
}

static void testAnElementsRectIsTheOneTheLayoutPassGaveIt() {
    entt::registry registry;
    // Both anchored at the same place: only the layout pass tells them apart, and puts the second ABOVE the first.
    const auto lower = addButton(registry, glm::vec2(40.0f, 40.0f));
    const auto upper = addButton(registry, glm::vec2(40.0f, 40.0f));
    UICanvas::StackedLayout stacked;
    stacked.rects[lower] = UIRect{glm::vec2(40.0f, 300.0f), glm::vec2(240.0f, 360.0f)};
    stacked.rects[upper] = UIRect{glm::vec2(40.0f, 100.0f), glm::vec2(240.0f, 160.0f)};
    turnNavigationOn(registry);
    frame(registry, pressed(false, true), stacked);
    CHECK_MSG(focusedOf(registry) == upper, "the first focus is the topmost by the laid-out rectangle");
    frame(registry, pressed(false, true), stacked);
    CHECK_MSG(focusedOf(registry) == lower, "and down goes to the one laid out below");
}

static void testAMenuOnARaisedLayerOwnsNavigationAndGivesItBack() {
    entt::registry registry;
    const auto hud = addButton(registry, glm::vec2(40.0f, 40.0f));
    const auto resume = addButton(registry, glm::vec2(700.0f, 300.0f), glm::vec2(200.0f, 60.0f), 9);
    const auto quit = addButton(registry, glm::vec2(700.0f, 400.0f), glm::vec2(200.0f, 60.0f), 9);
    turnNavigationOn(registry);

    frame(registry, pressed(false, true));
    CHECK_MSG(focusedOf(registry) == resume, "the menu owns navigation: the first focus is its first element");
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == quit);
    frame(registry, pressed(true));
    frame(registry, pressed(true));
    CHECK_MSG(focusedOf(registry) == resume, "and the HUD under it is unreachable, whichever way");
    frame(registry, pressed(false, false, true));
    frame(registry, pressed(false, false, false, true));
    CHECK(focusedOf(registry) == resume);

    registry.get<UIButtonComponent>(resume).visible = false;
    registry.get<UIButtonComponent>(quit).visible = false;
    frame(registry, UINavInput{});
    CHECK_MSG(focusedOf(registry) == entt::null && !ringOf(registry), "closing the menu loses its focus the same frame");
    frame(registry, pressed(false, true));
    CHECK_MSG(focusedOf(registry) == hud, "and the next press is the HUD's");
}

static void testAFocusedElementThatHidesLosesItAndDoesNotGetItBack() {
    entt::registry registry;
    const auto first = addButton(registry, glm::vec2(40.0f, 40.0f));
    const auto second = addButton(registry, glm::vec2(40.0f, 140.0f));
    turnNavigationOn(registry);
    frame(registry, pressed(false, true));
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == second);
    registry.get<UIButtonComponent>(second).visible = false;
    frame(registry, UINavInput{});
    CHECK_MSG(focusedOf(registry) == entt::null && !ringOf(registry), "it is dropped the frame it hides");
    registry.get<UIButtonComponent>(second).visible = true;
    frame(registry, UINavInput{});
    CHECK_MSG(focusedOf(registry) == entt::null, "and showing again does not give it back");
    frame(registry, pressed(false, true));
    CHECK_MSG(focusedOf(registry) == first, "the next press starts from the top");
}

static void testADestroyedElementIsNotFocusedAnyMore() {
    entt::registry registry;
    const auto first = addButton(registry, glm::vec2(40.0f, 40.0f));
    const auto second = addButton(registry, glm::vec2(40.0f, 140.0f));
    turnNavigationOn(registry);
    frame(registry, pressed(false, true));
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == second);
    registry.destroy(second);
    frame(registry, UINavInput{});
    CHECK_MSG(focusedOf(registry) == entt::null && !ringOf(registry), "a handle to a destroyed entity is dropped");
    // A new entity in the same slot is a different handle.
    const auto recycled = addButton(registry, glm::vec2(40.0f, 140.0f));
    CHECK(recycled != second);
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == first);
}

static void testThePointerMovingHidesTheRingAndTheNextPressOnlyShowsIt() {
    entt::registry registry;
    const auto first = addButton(registry, glm::vec2(40.0f, 40.0f));
    const auto second = addButton(registry, glm::vec2(40.0f, 140.0f));
    turnNavigationOn(registry);
    frame(registry, pressed(false, true));
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == second && ringOf(registry));

    UINavInput moved;
    moved.pointerMoved = true;
    frame(registry, moved);
    CHECK_MSG(!ringOf(registry) && focusedOf(registry) == second, "the pointer hides the ring and keeps where focus was");

    frame(registry, pressed(true));
    CHECK_MSG(ringOf(registry) && focusedOf(registry) == second, "the first press after that shows the ring where it was, and does not move");
    frame(registry, pressed(true));
    CHECK(focusedOf(registry) == first);

    frame(registry, moved);
    frame(registry, pressed(false, false, false, false, true));
    CHECK_MSG(!registry.get<UIButtonComponent>(first).clickPending, "an accept with the ring hidden shows the ring and clicks nothing");
    CHECK(ringOf(registry));
}

static void testATextFieldHoldingTheKeyboardSuspendsNavigation() {
    entt::registry registry;
    const auto play = addButton(registry, glm::vec2(40.0f, 40.0f));
    const auto name = registry.create();
    auto& field = registry.emplace<UITextFieldComponent>(name);
    field.anchor = UIAnchor::TopLeft;
    field.offset = glm::vec2(500.0f, 500.0f);
    field.size = glm::vec2(300.0f, 50.0f);
    turnNavigationOn(registry);
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == play && ringOf(registry));

    field.focused = true;
    frame(registry, pressed(false, true));
    CHECK_MSG(!ringOf(registry), "while a name is being typed the ring is not shown");
    frame(registry, pressed(false, false, false, false, true));
    CHECK_MSG(!registry.get<UIButtonComponent>(play).clickPending && !registry.get<UIButtonComponent>(play).clicked,
              "and an accept (a pad's A, with the keyboard held back) clicks nothing");
    CHECK_MSG(focusedOf(registry) == play, "the focus is kept for when typing ends");

    field.focused = false;
    frame(registry, pressed(false, false, false, false, true));
    CHECK_MSG(ringOf(registry) && !registry.get<UIButtonComponent>(play).clickPending, "afterwards the first press shows the ring again");
    frame(registry, pressed(false, false, false, false, true));
    CHECK(registry.get<UIButtonComponent>(play).clickPending);
}

static void testSomethingTheGameCannotSeeIsNotACandidateOfAFieldOrAPanelOrALabel() {
    entt::registry registry;
    const auto panel = registry.create();
    registry.emplace<UIPanelComponent>(panel);
    const auto label = registry.create();
    registry.emplace<UITextComponent>(label);
    const auto name = registry.create();
    registry.emplace<UITextFieldComponent>(name);
    turnNavigationOn(registry);
    frame(registry, pressed(false, true));
    CHECK_MSG(focusedOf(registry) == entt::null && !ringOf(registry), "panels, labels and fields are not places focus goes: nothing to focus");
}

static void testTheGameKeepsItsKeysUntilTheRingShows() {
    entt::registry registry;
    addButton(registry, glm::vec2(40.0f, 40.0f));
    CHECK_MSG(!UIInput::NavigationCapturesGameInput(registry), "no settings: nothing is held back");
    turnNavigationOn(registry);
    CHECK_MSG(!UIInput::NavigationCapturesGameInput(registry), "turned on and nothing focused: nothing is held back");
    frame(registry, pressed(false, true));
    CHECK_MSG(UIInput::NavigationCapturesGameInput(registry), "the ring showing on a focus holds the game's input back");

    UINavInput moved;
    moved.pointerMoved = true;
    frame(registry, moved);
    CHECK_MSG(!UIInput::NavigationCapturesGameInput(registry), "and the pointer taking over gives it back");
    frame(registry, pressed(false, true));
    CHECK(UIInput::NavigationCapturesGameInput(registry));

    UINavigationSettings keepsKeys;
    keepsKeys.enabled = true;
    keepsKeys.captureGameInput = false;
    registry.ctx().insert_or_assign(keepsKeys);
    CHECK_MSG(!UIInput::NavigationCapturesGameInput(registry), "captureGameInput off holds nothing back whatever the ring does");
    registry.ctx().insert_or_assign(UINavigationSettings{});
    CHECK_MSG(!UIInput::NavigationCapturesGameInput(registry), "and navigation off holds nothing back");

    // A ring on a focus that is no longer an element holds nothing back.
    turnNavigationOn(registry);
    registry.ctx().insert_or_assign(UINavigationState{id(12345), true});
    CHECK_MSG(!UIInput::NavigationCapturesGameInput(registry), "a focus on nothing holds nothing back");
}

// ---- Scene changes and Play/Stop -------------------------------------------------------------------------------------------------------------

static void testResetNavigationForgetsFocusRingAndWaitingInput() {
    entt::registry registry;
    addButton(registry, glm::vec2(40.0f, 40.0f));
    turnNavigationOn(registry);
    frame(registry, pressed(false, true));
    registry.ctx().insert_or_assign(pressed(false, true));
    UIInput::ResetNavigation(registry);
    CHECK_MSG(focusedOf(registry) == entt::null && !ringOf(registry), "focus and ring are gone");
    const auto* waiting = registry.ctx().find<UINavInput>();
    CHECK_MSG(waiting != nullptr && !waiting->down, "and so is a press that was waiting for the next frame");

    entt::registry untouched;
    UIInput::ResetNavigation(untouched);
    CHECK_MSG(untouched.ctx().find<UINavigationState>() == nullptr, "a registry that never navigated is left without a state");
}

static void testPlayAndStopForgetTheFocusOfTheScene() {
    entt::registry registry;
    const auto first = addButton(registry, glm::vec2(40.0f, 40.0f));
    addButton(registry, glm::vec2(40.0f, 140.0f));
    EntityIds::AssignAll(registry);
    turnNavigationOn(registry);
    frame(registry, pressed(false, true));
    CHECK(focusedOf(registry) == first);

    PlayMode play;
    CHECK(play.Play(registry).ok);
    CHECK_MSG(focusedOf(registry) == entt::null && !ringOf(registry), "entering Play starts without a focus");
    frame(registry, pressed(false, true));
    CHECK_MSG(focusedOf(registry) != entt::null, "and the play session navigates from scratch");
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(focusedOf(registry) == entt::null && !ringOf(registry),
              "Stop restores the scene by clearing the registry and loading the snapshot: whatever the handle named is not what it names now");
}

// ---- PublishNavigationInput ------------------------------------------------------------------------------------------------------------------

namespace {

void resetInput() {
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::SetTextCaptureActive(false);
    Input::SetNavigationCaptureActive(false);
    Input::SetNavigationStickCapture(false);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
}

bool hasAction(const std::string& name) {
    const auto& names = Input::ActionNames();
    return std::find(names.begin(), names.end(), name) != names.end();
}

UINavInput published(entt::registry& registry) {
    const auto* input = registry.ctx().find<UINavInput>();
    return input != nullptr ? *input : UINavInput{};
}

} // namespace

static void testTheFirstEnabledPublishRegistersTheSixActions() {
    resetInput();
    entt::registry registry;
    addButton(registry, glm::vec2(40.0f, 40.0f));
    UIInput::PublishNavigationInput(registry, true);
    CHECK_MSG(!hasAction("UIUp") && !hasAction("UIAccept"), "a game that never turned navigation on has none of the six actions");

    turnNavigationOn(registry);
    UIInput::PublishNavigationInput(registry, true);
    for (const char* name : {"UIUp", "UIDown", "UILeft", "UIRight", "UIAccept", "UICancel"}) {
        CHECK_MSG(hasAction(name), std::string("the first enabled frame registers ") + name);
    }
    resetInput();
}

static void testPublishedInputIsThisFramesEdgesOfTheSixActions() {
    resetInput();
    entt::registry registry;
    addButton(registry, glm::vec2(40.0f, 40.0f));
    turnNavigationOn(registry);
    UIInput::PublishNavigationInput(registry, true);   // registers the actions

    Input::Update(RawInputState{});
    UIInput::PublishNavigationInput(registry, true);
    const UINavInput idle = published(registry);
    CHECK_MSG(!idle.up && !idle.down && !idle.left && !idle.right && !idle.accept && !idle.cancel && !idle.pointerMoved, "nothing pressed is nothing published");

    struct Case { int key; bool UINavInput::*field; const char* what; };
    const Case cases[] = {{Key::Up, &UINavInput::up, "up"}, {Key::Down, &UINavInput::down, "down"}, {Key::Left, &UINavInput::left, "left"},
                          {Key::Right, &UINavInput::right, "right"}, {Key::Enter, &UINavInput::accept, "accept"}, {Key::Escape, &UINavInput::cancel, "cancel"}};
    for (const Case& c : cases) {
        RawInputState state{};
        Input::Update(RawInputState{});
        state.keys[c.key] = true;
        Input::Update(state);
        UIInput::PublishNavigationInput(registry, true);
        const UINavInput input = published(registry);
        int set = 0;
        for (const bool UINavInput::*field : {&UINavInput::up, &UINavInput::down, &UINavInput::left, &UINavInput::right, &UINavInput::accept, &UINavInput::cancel}) {
            set += input.*field ? 1 : 0;
        }
        CHECK_MSG(input.*(c.field) && set == 1, std::string("the ") + c.what + " key publishes only " + c.what);
        // Held, it is not an edge any more.
        Input::Update(state);
        UIInput::PublishNavigationInput(registry, true);
        CHECK_MSG(!(published(registry).*(c.field)), std::string("a held ") + c.what + " is not pressed again");
    }
    resetInput();
}

static void testThePadsDpadAndFaceButtonsPublishToo() {
    resetInput();
    entt::registry registry;
    turnNavigationOn(registry);
    UIInput::PublishNavigationInput(registry, true);
    struct Case { int button; bool UINavInput::*field; const char* what; };
    const Case cases[] = {{Pad::DpadUp, &UINavInput::up, "up"}, {Pad::DpadDown, &UINavInput::down, "down"}, {Pad::DpadLeft, &UINavInput::left, "left"},
                          {Pad::DpadRight, &UINavInput::right, "right"}, {Pad::A, &UINavInput::accept, "accept"}, {Pad::B, &UINavInput::cancel, "cancel"}};
    for (const Case& c : cases) {
        RawInputState rest{};
        rest.pads[0].connected = true;
        Input::Update(rest);
        RawInputState state = rest;
        state.pads[0].buttons[c.button] = true;
        Input::Update(state);
        UIInput::PublishNavigationInput(registry, true);
        CHECK_MSG(published(registry).*(c.field), std::string("the pad's button publishes ") + c.what);
    }
    resetInput();
}

static void testThePointerMovingOrPressedIsPublishedAndALockedOneIsNot() {
    resetInput();
    entt::registry registry;
    turnNavigationOn(registry);
    RawInputState at{};
    at.mousePosition = glm::vec2(100.0f, 100.0f);
    Input::Update(at);
    UIInput::PublishNavigationInput(registry, true);
    Input::Update(at);
    UIInput::PublishNavigationInput(registry, true);
    CHECK_MSG(!published(registry).pointerMoved, "a pointer that did not move is not moving");

    RawInputState moved = at;
    moved.mousePosition = glm::vec2(140.0f, 100.0f);
    Input::Update(moved);
    UIInput::PublishNavigationInput(registry, true);
    CHECK_MSG(published(registry).pointerMoved, "a pointer that moved is");

    Input::Update(moved);
    UIInput::PublishNavigationInput(registry, true);
    CHECK_MSG(!published(registry).pointerMoved, "and only on the frame it moved");

    // Up and down is movement too: a pointer that only moved vertically is in use.
    RawInputState movedDown = moved;
    movedDown.mousePosition = glm::vec2(140.0f, 160.0f);
    Input::Update(movedDown);
    UIInput::PublishNavigationInput(registry, true);
    CHECK_MSG(published(registry).pointerMoved, "a pointer that moved only vertically is moving");
    Input::Update(movedDown);
    UIInput::PublishNavigationInput(registry, true);
    Input::Update(moved);   // back to where the rest of the case expects it
    UIInput::PublishNavigationInput(registry, true);
    Input::Update(moved);
    UIInput::PublishNavigationInput(registry, true);

    RawInputState held = moved;
    held.mouseButtons[MouseButton::Left] = true;
    Input::Update(held);
    UIInput::PublishNavigationInput(registry, true);
    CHECK_MSG(published(registry).pointerMoved, "a held left button is the pointer in use");

    // A locked pointer reports a delta that is a mouse-look and not a menu.
    Input::SetCursorMode(CursorMode::Locked);
    RawInputState look = moved;
    look.mousePosition = glm::vec2(500.0f, 300.0f);
    Input::Update(look);
    Input::Update(moved);
    UIInput::PublishNavigationInput(registry, true);
    CHECK_MSG(!published(registry).pointerMoved, "a locked pointer does not hide the ring");
    resetInput();
}

static void testNothingIsPublishedWhenNavigationIsOffOrNotActive() {
    resetInput();
    entt::registry registry;
    turnNavigationOn(registry);
    UIInput::PublishNavigationInput(registry, true);
    RawInputState rest{};
    Input::Update(rest);
    RawInputState down{};
    down.keys[Key::Down] = true;
    Input::Update(down);

    UIInput::PublishNavigationInput(registry, false);
    CHECK_MSG(!published(registry).down, "not active (the editor's viewport does not have the keyboard): nothing, and what was waiting is cleared");

    registry.ctx().insert_or_assign(pressed(false, true));
    registry.ctx().insert_or_assign(UINavigationSettings{});
    UIInput::PublishNavigationInput(registry, true);
    CHECK_MSG(!published(registry).down, "navigation off: nothing, and what was waiting is cleared");

    entt::registry never;
    UIInput::PublishNavigationInput(never, true);
    CHECK_MSG(never.ctx().find<UINavInput>() == nullptr, "a registry that never asked for navigation is left alone");
    resetInput();
}

// ---- The pieces the card left out: the left stick, auto-repeat, named neighbours and text fields as targets. All off unless asked. ----------------------------------

static void testTheStickNamesOneDirectionAndKeepsItUntilTheStickLetsGo() {
    const auto at = [](float x, float y, std::optional<UINavDirection> held = std::nullopt) { return UICanvas::StickNavDirection(glm::vec2(x, y), held); };
    CHECK_MSG(!at(0.0f, 0.0f).has_value() && !at(0.49f, -0.49f).has_value(), "a resting or half pushed stick names nothing");
    CHECK_MSG(at(0.0f, -0.5f) == UINavDirection::Up, "the device reads up as negative");
    CHECK(at(0.0f, 1.0f) == UINavDirection::Down);
    CHECK(at(-1.0f, 0.0f) == UINavDirection::Left);
    CHECK(at(0.9f, -0.6f) == UINavDirection::Right);
    CHECK_MSG(at(0.4f, -0.9f) == UINavDirection::Up, "the larger component wins a diagonal");
    CHECK_MSG(at(0.0f, -0.4f, UINavDirection::Up) == UINavDirection::Up, "a held direction is kept down to the release threshold");
    CHECK_MSG(at(0.9f, -0.4f, UINavDirection::Up) == UINavDirection::Up, "and is not stolen by the other axis while it is held");
    CHECK_MSG(at(0.9f, -0.3f, UINavDirection::Up) == UINavDirection::Right, "below it, the stick is read again");
    CHECK_MSG(!at(0.0f, -0.3f, UINavDirection::Up).has_value(), "and may name nothing");
    CHECK_MSG(at(0.0f, 0.8f, UINavDirection::Up) == UINavDirection::Down, "a flick across is the other direction");
}

static void testAHeldDirectionRepeatsOnlyWhenAskedAfterTheDelayAtTheInterval() {
    UINavigationSettings settings;
    settings.enabled = true;
    UICanvas::UINavLevels keys;
    keys.down = true;

    // Off by default: a held key is one press, however long.
    UICanvas::UINavHeld off;
    for (int step = 0; step < 20; ++step) {
        UINavInput input;
        input.down = step == 0;
        UICanvas::ApplyHeldNavigation(off, settings, keys, glm::vec2(0.0f), 0.25f, input);
        CHECK_MSG(input.down == (step == 0), "with no repeat asked a held key is one press");
    }

    settings.repeatDelay = 0.5f;
    settings.repeatInterval = 0.5f;
    UICanvas::UINavHeld held;
    std::vector<int> fired;
    for (int step = 0; step < 9; ++step) {
        UINavInput input;
        input.down = step == 0;   // the edge the press makes
        UICanvas::ApplyHeldNavigation(held, settings, keys, glm::vec2(0.0f), 0.25f, input);
        if (input.down) fired.push_back(step);
        CHECK(!input.up && !input.left && !input.right && !input.accept);
    }
    CHECK_MSG(fired == (std::vector<int>{0, 2, 4, 6, 8}), "the press, then after the delay, then every interval");

    // A long frame makes one repeat, not a burst.
    UINavInput stalled;
    UICanvas::ApplyHeldNavigation(held, settings, keys, glm::vec2(0.0f), 100.0f, stalled);
    CHECK(stalled.down);
    UINavInput next;
    UICanvas::ApplyHeldNavigation(held, settings, keys, glm::vec2(0.0f), 0.25f, next);
    CHECK_MSG(!next.down, "and the interval starts again from it");

    // Let go: nothing, and the next press counts its own delay.
    UINavInput released;
    UICanvas::ApplyHeldNavigation(held, settings, UICanvas::UINavLevels{}, glm::vec2(0.0f), 1.0f, released);
    CHECK(!released.down);
    UINavInput again;
    again.down = true;
    UICanvas::ApplyHeldNavigation(held, settings, keys, glm::vec2(0.0f), 0.25f, again);
    UINavInput soon;
    UICanvas::ApplyHeldNavigation(held, settings, keys, glm::vec2(0.0f), 0.25f, soon);
    CHECK_MSG(!soon.down, "0.25 s after the press is inside the delay");

    // The direction pressed last is the one that repeats.
    UICanvas::UINavLevels both = keys;
    both.right = true;
    UINavInput right;
    right.right = true;
    UICanvas::ApplyHeldNavigation(held, settings, both, glm::vec2(0.0f), 0.25f, right);
    int rights = 0;
    int downs = 0;
    for (int step = 0; step < 6; ++step) {
        UINavInput input;
        UICanvas::ApplyHeldNavigation(held, settings, both, glm::vec2(0.0f), 0.25f, input);
        rights += input.right ? 1 : 0;
        downs += input.down ? 1 : 0;
    }
    CHECK_EQ(rights, 3);
    CHECK_EQ(downs, 0);
}

// The frame owner's assembly: the stick of any pad, off unless asked, a stick already pushed presses nothing, and held back from the game while the ring shows.
static void testTheLeftStickNavigatesOnlyWhenAskedAndIsHeldBackFromTheGame() {
    resetInput();
    Input::BindAxisPad("MoveX", Pad::LeftX);
    Input::BindActionPadAxis("StickRight", Pad::LeftX);   // the same stick as actions, and the right stick as the control
    Input::BindActionPadAxis("StickDown", Pad::LeftY);
    Input::BindActionPadAxis("LookRight", Pad::RightX);
    const auto stick = [](float x, float y, float rightX = 0.0f) {
        RawInputState state{};
        state.pads[2].connected = true;   // not the first slot: any pad
        state.pads[2].axes[Pad::LeftX] = x;
        state.pads[2].axes[Pad::LeftY] = y;
        state.pads[2].axes[Pad::RightX] = rightX;
        state.pads[2].axes[Pad::LeftTrigger] = -1.0f;
        state.pads[2].axes[Pad::RightTrigger] = -1.0f;
        Input::Update(state);
    };

    entt::registry registry;
    addButton(registry, glm::vec2(40.0f, 40.0f));
    const auto two = addButton(registry, glm::vec2(40.0f, 140.0f));
    turnNavigationOn(registry);
    const auto pass = [&registry]() {
        UIInput::SetNavigationFrameTime(registry, 0.25f);
        UIInput::PublishNavigationInput(registry, true);
        const UINavInput input = published(registry);
        UIInput::Update(registry, screen(), away(), UICanvas::UIKeyboard{}, kNoStacks);
        return input;
    };

    stick(0.0f, 0.0f);
    pass();
    stick(0.0f, 1.0f);
    CHECK_MSG(!pass().down, "the control: off by default, the stick moves no focus");
    CHECK(focusedOf(registry) == entt::null);
    CHECK(!UIInput::NavigationCapturesStick(registry));

    registry.ctx().get<UINavigationSettings>().leftStick = true;
    stick(0.0f, 1.0f);
    CHECK_MSG(!pass().down, "a stick already pushed when it is turned on presses nothing");
    stick(0.0f, 0.0f);
    pass();
    stick(0.0f, 1.0f);
    CHECK_MSG(pass().down, "a push is a press");
    CHECK_MSG(ringOf(registry), "and it shows the ring");
    stick(0.0f, 1.0f);
    CHECK_MSG(!pass().down, "held, it is not pressed again");
    stick(0.0f, 0.0f);
    pass();
    stick(0.0f, 1.0f);
    CHECK(pass().down);
    CHECK(focusedOf(registry) == two);

    // While the ring shows, the left stick is the menu's.
    CHECK(UIInput::NavigationCapturesStick(registry));
    stick(1.0f, 0.0f);
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);
    Input::SetNavigationStickCapture(true);
    stick(1.0f, 0.0f);
    CHECK_NEAR(Input::GetAxis("MoveX"), 0.0f);
    CHECK_NEAR(Input::PadAxisValue(2, Pad::LeftX), 1.0f);   // the device query is not held back
    Input::SetNavigationStickCapture(false);
    stick(1.0f, 0.0f);
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);
    // The actions too, on either axis of the left stick, and the right stick's is the game's still.
    stick(1.0f, 1.0f, 1.0f);
    CHECK(Input::IsDown("StickRight") && Input::IsDown("StickDown") && Input::IsDown("LookRight"));
    Input::SetNavigationStickCapture(true);
    stick(1.0f, 1.0f, 1.0f);
    CHECK_MSG(!Input::IsDown("StickRight") && !Input::IsDown("StickDown"), "a captured left stick drives no action of the game");
    CHECK_MSG(Input::IsDown("LookRight"), "the right stick is not captured");
    Input::SetNavigationStickCapture(false);
    stick(1.0f, 1.0f, 1.0f);
    CHECK(Input::IsDown("StickRight") && Input::IsDown("StickDown"));
    registry.ctx().get<UINavigationSettings>().captureGameInput = false;
    CHECK(!UIInput::NavigationCapturesStick(registry));

    // And the repeat through the same door, from the keys.
    registry.ctx().get<UINavigationSettings>().repeatDelay = 0.25f;
    registry.ctx().get<UINavigationSettings>().repeatInterval = 0.25f;
    RawInputState key{};
    key.keys[Key::Up] = true;
    Input::Update(RawInputState{});
    pass();
    Input::Update(key);
    CHECK(pass().up);
    Input::Update(key);
    CHECK_MSG(pass().up, "0.25 s held is the delay");
    Input::Update(RawInputState{});
    CHECK(!pass().up);

    // Not this game's keyboard (the editor between plays) forgets what was held: coming back with the stick pushed presses nothing.
    stick(0.0f, 0.0f);
    pass();
    UIInput::PublishNavigationInput(registry, false);
    stick(0.0f, 1.0f);
    CHECK(!pass().down);
    resetInput();
}

static void testANamedNeighbourIsWhereADirectionGoesAndTheGeometryIsWhatIsLeft() {
    entt::registry registry;
    const auto first = addButton(registry, glm::vec2(40.0f, 40.0f));
    const auto second = addButton(registry, glm::vec2(40.0f, 140.0f));
    const auto third = addButton(registry, glm::vec2(40.0f, 240.0f));
    registry.get<UIButtonComponent>(third).label = "Third";
    for (const auto entity : {first, second, third}) EntityIds::Assign(registry, entity);
    registry.emplace<UINavigationNeighboursComponent>(first);
    const auto named = [&registry, first]() -> UINavigationNeighboursComponent& { return registry.get<UINavigationNeighboursComponent>(first); };
    named().down = EntityRef{EntityIds::Of(registry, third)};
    named().right = EntityRef{EntityIds::Of(registry, second)};
    named().up = EntityRef{EntityIds::Of(registry, first)};   // itself: the direction goes nowhere
    turnNavigationOn(registry, true);
    const auto from = [&](const UINavInput& input) {
        frame(registry, input);
        return focusedOf(registry);
    };
    const auto backToFirst = [&]() { registry.ctx().get<UINavigationState>().focused = first; };
    CHECK(from(pressed(false, true)) == first);
    CHECK_MSG(from(pressed(false, true)) == third, "the named neighbour, over the nearer one below");
    backToFirst();
    CHECK_MSG(from(pressed(false, false, false, true)) == second, "a neighbour where the geometry has nothing");
    backToFirst();
    CHECK_MSG(from(pressed(true)) == first, "naming itself holds the focus, though wrap is on");
    CHECK_MSG(from(pressed(false, false, true)) == first, "a direction with no name keeps the geometric rule");

    registry.get<UIButtonComponent>(third).enabled = false;
    CHECK_MSG(from(pressed(false, true)) == second, "a neighbour that cannot be focused is passed over for the geometry");
    registry.get<UIButtonComponent>(third).enabled = true;
    backToFirst();
    named().down = EntityRef{999999};
    CHECK_MSG(from(pressed(false, true)) == second, "and so is one that is not there");

    // Saved with the scene.
    named().down = EntityRef{EntityIds::Of(registry, third)};
    registry.emplace<UINavigationNeighboursComponent>(second);
    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"UINavigationNeighbours\"") != std::string::npos, "written");
    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    int found = 0;
    int empty = 0;
    for (auto [entity, neighbours] : loaded.view<UINavigationNeighboursComponent>().each()) {
        ++found;
        if (neighbours.down.id == 0 && neighbours.right.id == 0 && neighbours.up.id == 0 && neighbours.left.id == 0) ++empty;
        if (neighbours.down.id != 0) {
            const entt::entity below = neighbours.down.Resolve(loaded);
            CHECK_MSG(below != entt::null && loaded.get<UIButtonComponent>(below).label == "Third", "the name still finds its element");
            CHECK(neighbours.left.id == 0);
        }
    }
    CHECK_EQ(found, 2);
    CHECK_EQ(empty, 1);
}

static void testATextFieldIsATargetOnlyWhenAskedAndAcceptTypesInItAndCancelLeaves() {
    entt::registry registry;
    const auto button = addButton(registry, glm::vec2(40.0f, 40.0f));
    const auto field = registry.create();
    {
        auto& component = registry.emplace<UITextFieldComponent>(field);
        component.anchor = UIAnchor::TopLeft;
        component.offset = glm::vec2(40.0f, 140.0f);
        component.size = glm::vec2(200.0f, 60.0f);
        component.text = "ab";
    }
    const auto typing = [&registry, field]() { return registry.get<UITextFieldComponent>(field).focused; };
    turnNavigationOn(registry);
    const auto from = [&](const UINavInput& input) {
        frame(registry, input);
        return focusedOf(registry);
    };
    CHECK(from(pressed(false, true)) == button);
    CHECK_MSG(from(pressed(false, true)) == button, "off by default a field is not a target");

    registry.ctx().get<UINavigationSettings>().textFields = true;
    CHECK(from(pressed(false, true)) == field);
    CHECK_MSG(!typing(), "resting on it does not type in it");
    from(pressed(false, false, false, false, true));
    CHECK_MSG(typing(), "accept starts typing");
    CHECK_EQ(registry.get<UITextFieldComponent>(field).caret, 2);

    from(pressed(true));
    CHECK_MSG(typing() && focusedOf(registry) == field, "while typing, the directions are the field's");
    CHECK(!ringOf(registry));
    UINavInput cancel;
    cancel.cancel = true;
    from(cancel);
    CHECK_MSG(!typing(), "cancel (a pad's B) leaves it");
    CHECK(registry.get<UITextFieldComponent>(field).text == "ab");
    CHECK_MSG(from(pressed(true)) == field, "the first press after shows the ring where it was");
    CHECK(from(pressed(true)) == button);
}

static void runTests()
{
    testAColumnStepsToTheNextRowAndBack();
    testAColumnHasNothingToTheSide();
    testARowStepsSidewaysAndHasNothingAboveOrBelow();
    testAGridStepsToTheCellBesideAndNeverTheDiagonal();
    testTheSidewaysOffsetCountsDouble();
    testTheSidewaysOffsetCountsExactlyTwiceAndNotOnceOrThrice();
    testAWrapChoosesTheFarthestStraightestAndNeverBeatsANeighbourAhead();
    testATieGoesToTheSmallerSidewaysOffsetThenToTheEarlierCandidate();
    testWrapGoesToTheFarSideAndOnlyWhenAskedFor();
    testAnElementAloneStaysFocusedEvenWithWrap();
    testAnEntityListedTwiceIsTakenAtItsFirstListing();
    testAFocusThatIsNotAmongTheCandidatesMovesNowhere();
    testTheFirstFocusIsTheTopmostThenTheLeftmost();
    testDisabledNavigationClearsWhatItHeldAndDoesNothing();
    testNothingHappensWithoutInput();
    testTheFirstInputFocusesTheFirstElementAndNothingElse();
    testAnInputWithTheRingHiddenOnlyShowsTheRing();
    testADirectionMovesFocusWhileTheRingShows();
    testAcceptActivatesAButtonAndAToggleAndNotASlider();
    testADirectionAlongASlidersAxisStepsItAndTheOthersMoveFocus();
    testOnlyASliderStepsWhateverTheAxisFlagOfAnotherKindSays();
    testOneDirectionWinsPerFrameInTheOrderUpDownLeftRight();
    testOnlyTheHighestLayerIsNavigable();
    testAFocusThatIsNoLongerACandidateIsLost();
    testThePointerMovingHidesTheRingButKeepsTheFocus();
    testAnAcceptAndAStepAreOnlyFromTheFocusedElement();
    testNavigationThatWasNeverTurnedOnDoesNothingAndLeavesNoTrace();
    testTurningNavigationOffClearsTheFocus();
    testTheFirstInputFocusesTheTopmostButtonAndTheRestMoveByPosition();
    testWrapIsTheSettingsChoice();
    testTheInputIsConsumedByTheFrameThatReadsIt();
    testAcceptClicksAButtonExactlyAsAPointerReleaseDoes();
    testAnAcceptThatNoTickHasReadIsDiscardedLikeAPointerClick();
    testAcceptFlipsACheckboxAndChoosesARadioAndLatchesTheChange();
    testLeftAndRightStepAFocusedSliderAndAcceptDoesNot();
    testAVerticalSliderStepsWithUpAndDown();
    testAStepReachesTheTickAsAChangeAndAsAnEvent();
    testMixedElementsAreReachedByPosition();
    testHiddenDisabledAndClippedElementsCannotBeFocused();
    testAToggleAndASliderAreCandidatesByTheSameRulesAsAButton();
    testAToggleAndASliderOnARaisedLayerOwnNavigationToo();
    testEveryKindIsMeasuredAtTheScaleOfTheUI();
    testTheFixtureSettingsMenuIsWalkedInTheOrderTheHandoffExpects();
    testAnElementsRectIsTheOneTheLayoutPassGaveIt();
    testAMenuOnARaisedLayerOwnsNavigationAndGivesItBack();
    testAFocusedElementThatHidesLosesItAndDoesNotGetItBack();
    testADestroyedElementIsNotFocusedAnyMore();
    testThePointerMovingHidesTheRingAndTheNextPressOnlyShowsIt();
    testATextFieldHoldingTheKeyboardSuspendsNavigation();
    testTurningNavigationOffWhileAFieldHoldsTheKeyboardStillPutsTheFocusAway();
    testSomethingTheGameCannotSeeIsNotACandidateOfAFieldOrAPanelOrALabel();
    testTheGameKeepsItsKeysUntilTheRingShows();
    testResetNavigationForgetsFocusRingAndWaitingInput();
    testPlayAndStopForgetTheFocusOfTheScene();
    testTheFirstEnabledPublishRegistersTheSixActions();
    testPublishedInputIsThisFramesEdgesOfTheSixActions();
    testThePadsDpadAndFaceButtonsPublishToo();
    testThePointerMovingOrPressedIsPublishedAndALockedOneIsNot();
    testNothingIsPublishedWhenNavigationIsOffOrNotActive();
    testTheStickNamesOneDirectionAndKeepsItUntilTheStickLetsGo();
    testAHeldDirectionRepeatsOnlyWhenAskedAfterTheDelayAtTheInterval();
    testTheLeftStickNavigatesOnlyWhenAskedAndIsHeldBackFromTheGame();
    testANamedNeighbourIsWhereADirectionGoesAndTheGeometryIsWhatIsLeft();
    testATextFieldIsATargetOnlyWhenAskedAndAcceptTypesInItAndCancelLeaves();
}

// The floor is the count (GCC 13.3, Linux x64): raised in step with the cases, never lowered.
TEST_MAIN("test_uinav", 438)

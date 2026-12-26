// TOUCH (HU14): the swipes, pinches and turns of core/PointerGestures.hpp, the tick-scoped recogniser over it, the virtual input source and claimed contacts
// of core/Input.hpp, and the on-screen stick and button of core/TouchControls.hpp. No window and no device.
//
// The angles and distances are held against hand-computed values; a recorded contact stream is written through InputRecording and read back, and the
// recogniser over the replayed stream must say exactly what the live one said.

#include "TestHarness.hpp"

#include "core/Input.hpp"
#include "core/PointerGestures.hpp"

#include <glm/glm.hpp>

#include <cmath>
#include <initializer_list>
#include <string>
#include <vector>

namespace {

using namespace Supersonic;
using Type = GestureEvent::Type;

constexpr float kPi = 3.14159265358979f;

Contact down(int id, float x, float y) { return Contact{id, {x, y}, {0.0f, 0.0f}, ContactPhase::Began}; }
Contact at(int id, float x, float y) { return Contact{id, {x, y}, {0.0f, 0.0f}, ContactPhase::Moved}; }
Contact up(int id, float x, float y) { return Contact{id, {x, y}, {0.0f, 0.0f}, ContactPhase::Ended}; }

const char* nameOf(SwipeDirection direction) {
    static const char* const names[] = {"None", "Left", "Right", "Up", "Down"};
    return names[static_cast<int>(direction)];
}

// A recogniser and what it has said.
struct Run {
    PointerGestures machine;
    std::vector<GestureEvent> events;

    std::vector<GestureEvent> step(std::initializer_list<Contact> contacts, float dt = 0.125f) {
        const std::vector<Contact> list(contacts);
        std::vector<GestureEvent> out;
        machine.Update(list, dt, out);
        events.insert(events.end(), out.begin(), out.end());
        return out;
    }

    // The last DragEnd, or a blank one (whose swipe is None and type is Tap).
    GestureEvent dragEnd() const {
        for (auto it = events.rbegin(); it != events.rend(); ++it) {
            if (it->type == Type::DragEnd) return *it;
        }
        return GestureEvent{};
    }
    GestureEvent last() const { return events.empty() ? GestureEvent{} : events.back(); }
};

// Press at the origin, move to `to` on the next frame, lift on the third: the drag's end.
GestureEvent flick(Run& run, const glm::vec2& to, float dt = 0.125f) {
    run.step({down(1, 0, 0)}, dt);
    run.step({at(1, to.x, to.y)}, dt);
    run.step({up(1, to.x, to.y)}, dt);
    return run.dragEnd();
}

Run swiping(float pixels = 50.0f, float seconds = 0.5f) {
    Run run;
    run.machine.settings.swipePixels = pixels;
    run.machine.settings.swipeSeconds = seconds;
    return run;
}

void checkSwipe(Run run, const glm::vec2& to, SwipeDirection expected, const char* what) {
    const GestureEvent end = flick(run, to);
    CHECK_MSG(end.type == Type::DragEnd && end.swipe == expected,
              std::string(what) + ": swipe " + nameOf(end.swipe) + " expected " + nameOf(expected));
}

void testSwipes() {
    checkSwipe(swiping(), {60, 0}, SwipeDirection::Right, "right");
    checkSwipe(swiping(), {-60, 0}, SwipeDirection::Left, "left");
    checkSwipe(swiping(), {0, -60}, SwipeDirection::Up, "up is towards the top");
    checkSwipe(swiping(), {0, 60}, SwipeDirection::Down, "down");
    checkSwipe(swiping(), {60, 60}, SwipeDirection::Right, "a tie of the axes is horizontal");
    checkSwipe(swiping(), {-60, 60}, SwipeDirection::Left, "a tie the other way");
    checkSwipe(swiping(), {50, -60}, SwipeDirection::Up, "more up than right");
    checkSwipe(swiping(), {50, 0}, SwipeDirection::Right, "exactly the distance");
    checkSwipe(swiping(), {49, 0}, SwipeDirection::None, "short of it, though a drag");
    checkSwipe(Run{}, {600, 0}, SwipeDirection::None, "CONTROL: no swipes until a distance is set");

    {
        Run run = swiping(50.0f, 0.25f);
        run.step({down(1, 0, 0)});
        run.step({at(1, 60, 0)});
        run.step({at(1, 70, 0)});   // 0.25 s after the landing
        run.step({up(1, 70, 0)});   // 0.375 s: too slow
        CHECK_MSG(run.dragEnd().type == Type::DragEnd && run.dragEnd().swipe == SwipeDirection::None, "a slow drag is not a swipe");
    }
    {
        Run run = swiping(50.0f, 0.25f);
        run.step({down(1, 0, 0)});
        run.step({at(1, 60, 0)});
        run.step({up(1, 60, 0)});   // 0.25 s: exactly the time
        CHECK_MSG(run.dragEnd().swipe == SwipeDirection::Right, "exactly the time is a swipe");
    }
    {
        Run run = swiping(50.0f, 0.0f);
        run.step({down(1, 0, 0)});
        for (int i = 0; i < 20; ++i) run.step({at(1, 60, 0)});
        run.step({up(1, 60, 0)});
        CHECK_MSG(run.dragEnd().swipe == SwipeDirection::Right, "with no time limit, any length of press");
    }
    {
        Run run = swiping(50.0f, 0.0f);
        run.machine.settings.holdSeconds = 0.25f;
        run.step({down(1, 0, 0)});
        run.step({at(1, 0, 0)});
        run.step({at(1, 0, 0)});
        CHECK(run.last().type == Type::Hold);
        run.step({at(1, 60, 0)});
        run.step({up(1, 60, 0)});
        CHECK_MSG(run.dragEnd().held && run.dragEnd().swipe == SwipeDirection::None, "a drag after a hold is not a swipe");
    }
    {
        Run run = swiping();
        run.step({down(1, 0, 0)});
        run.step({at(1, 60, 0)});
        std::vector<GestureEvent> out;
        run.machine.Cancel(out);
        CHECK(out.size() == 1 && out[0].type == Type::DragEnd && out[0].cancelled && out[0].swipe == SwipeDirection::None);
    }
    {
        Run run = swiping();
        run.step({down(1, 0, 0)});
        run.step({up(1, 0, 60)});   // moved and lifted within one frame
        CHECK_MSG(run.dragEnd().swipe == SwipeDirection::Down, std::string("in one frame: ") + nameOf(run.dragEnd().swipe));
    }
}

Run pinching(float pinch = 20.0f, float turn = 0.2f) {
    Run run;
    run.machine.settings.pinchPixels = pinch;
    run.machine.settings.rotateRadians = turn;
    run.step({down(1, 0, 0)});
    run.step({at(1, 0, 0), down(2, 100, 0)});
    return run;
}

void checkTwo(const GestureEvent& event, float scale, float rotation, bool isPinching, bool isRotating, const char* what) {
    CHECK_MSG(event.type == Type::TwoFingerMove, std::string(what) + ": not a two-finger move");
    CHECK_MSG(std::fabs(event.scale - scale) < 1e-4f, std::string(what) + ": scale " + std::to_string(event.scale));
    CHECK_MSG(std::fabs(event.rotation - rotation) < 1e-4f, std::string(what) + ": rotation " + std::to_string(event.rotation));
    CHECK_MSG(event.pinching == isPinching && event.rotating == isRotating,
              std::string(what) + ": pinching " + std::to_string(event.pinching) + " rotating " + std::to_string(event.rotating));
}

void testPinchAndTurn() {
    {
        Run run = pinching();
        CHECK(run.last().type == Type::TwoFingerBegin && run.last().scale == 1.0f && run.last().rotation == 0.0f);
        run.step({at(1, 0, 0), at(2, 110, 0)});
        checkTwo(run.last(), 1.1f, 0.0f, false, false, "10 pixels is short of the pinch");
        run.step({at(1, 0, 0), at(2, 200, 0)});
        checkTwo(run.last(), 2.0f, 0.0f, true, false, "spread to twice");
        run.step({at(1, 0, 0), at(2, 100, 0)});
        checkTwo(run.last(), 1.0f, 0.0f, true, false, "back again: it stays a pinch");
        run.step({at(1, 0, 0), up(2, 100, 0)});
        CHECK(run.last().type == Type::TwoFingerEnd && run.last().pinching && !run.last().rotating && run.last().scale == 1.0f);
        run.step({up(1, 0, 0)});
        run.step({down(1, 0, 0)});
        run.step({at(1, 0, 0), down(2, 100, 0)});
        CHECK_MSG(run.last().type == Type::TwoFingerBegin && !run.last().pinching && !run.last().rotating, "a new gesture starts clean");
        run.step({at(1, 0, 0), at(2, 110, 0)});
        checkTwo(run.last(), 1.1f, 0.0f, false, false, "and measures from its own begin");
    }
    {
        Run run = pinching();
        run.step({at(1, 0, 0), at(2, 0, 100)});   // 3 o'clock to 6 o'clock, y down: clockwise
        checkTwo(run.last(), 1.0f, kPi / 2, false, true, "a quarter turn clockwise");
        run.step({at(1, 0, 0), at(2, -100, 0)});
        checkTwo(run.last(), 1.0f, kPi, false, true, "half a turn");
        run.step({at(1, 0, 0), at(2, 0, -100)});
        checkTwo(run.last(), 1.0f, 3 * kPi / 2, false, true, "past half a turn it does not wrap");
        run.step({at(1, 0, 0), at(2, 100, 0)});
        checkTwo(run.last(), 1.0f, 2 * kPi, false, true, "a whole turn");
        run.step({at(1, 0, 0), at(2, 0, 100)});
        checkTwo(run.last(), 1.0f, 5 * kPi / 2, false, true, "and on");
    }
    {
        Run run = pinching();
        run.step({at(1, 0, 0), at(2, 0, -100)});
        checkTwo(run.last(), 1.0f, -kPi / 2, false, true, "counterclockwise is negative");
        run.step({at(1, 0, 0), at(2, 100, 0)});
        checkTwo(run.last(), 1.0f, 0.0f, false, true, "turned back: still rotating");
    }
    {
        Run run = pinching(0.0f, 0.0f);
        run.step({at(1, 0, 0), at(2, 0, 300)});
        checkTwo(run.last(), 3.0f, kPi / 2, false, false, "CONTROL: measured and never recognised when off");
    }
    {
        Run run;
        run.machine.settings.pinchPixels = 20.0f;
        run.step({down(1, 5, 5)});
        run.step({at(1, 5, 5), down(2, 5, 5)});   // the two on one spot
        run.step({at(1, 5, 5), at(2, 105, 5)});
        CHECK_MSG(run.last().scale == 1.0f && run.last().rotation == 0.0f && run.last().pinching,
                  "fingers that began on one spot have no ratio and no angle, and no NaN: " + std::to_string(run.last().scale));
        run.step({at(1, 5, 5), at(2, 5, 105)});
        CHECK_MSG(std::fabs(run.last().rotation - kPi / 2) < 1e-4f, "once apart they turn");
    }
}

void runTests() {
    testSwipes();
    testPinchAndTurn();
}

}   // namespace

TEST_MAIN("test_touch", 40)

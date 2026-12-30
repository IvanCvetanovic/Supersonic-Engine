// TOUCH (HU14): the swipes, pinches and turns of core/PointerGestures.hpp, the tick-scoped recogniser over it, the virtual input source and claimed contacts
// of core/Input.hpp, and the on-screen stick and button of core/TouchControls.hpp. No window and no device.
//
// The angles and distances are held against hand-computed values; a recorded contact stream is written through InputRecording and read back, and the
// recogniser over the replayed stream must say exactly what the live one said.

#include "TestHarness.hpp"

#include "core/Application.hpp"
#include "core/CameraRig3D.hpp"
#include "core/CameraRig3DSystem.hpp"
#include "core/StrategyCameraSystem.hpp"
#include "core/EngineLayer.hpp"
#include "core/Input.hpp"
#include "core/InputMap.hpp"
#include "core/InputRecording.hpp"
#include "core/PointerGestures.hpp"
#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/Json.hpp"
#include "core/PlayerSettings.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationHost.hpp"
#include "core/TouchControls.hpp"
#include "editor/InspectorPanel.hpp"
#include "core/UIInput.hpp"
#include "core/UISystem.hpp"
#include "core/ViewportInfo.hpp"

#include <entt/entt.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <glm/glm.hpp>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>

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

// ---- Once a tick --------------------------------------------------------------------------------------------------------------------------------

// A recogniser run a tick at a time, on contacts the test states.
struct Ticker {
    TickGestures gestures;
    std::vector<GestureEvent> events;

    std::vector<GestureEvent> tick(std::initializer_list<Contact> contacts, float unit = 1.0f) {
        const std::vector<Contact> list(contacts);
        std::vector<GestureEvent> out;
        gestures.Tick(list, unit, out);
        events.insert(events.end(), out.begin(), out.end());
        return out;
    }
    std::vector<GestureEvent> idle(int ticks) {
        std::vector<GestureEvent> out;
        for (int i = 0; i < ticks; ++i) {
            for (const GestureEvent& e : tick({})) out.push_back(e);
        }
        return out;
    }
};

void testHoldsCountTicks() {
    Ticker t;
    t.gestures.settings.holdTicks = 5;
    t.tick({down(1, 10, 10)});
    for (int i = 0; i < 4; ++i) CHECK_MSG(t.tick({at(1, 10, 10)}).empty(), "held " + std::to_string(i + 1) + " ticks after landing");
    const auto fifth = t.tick({at(1, 10, 10)});
    CHECK_MSG(fifth.size() == 1 && fifth[0].type == Type::Hold, "a hold on the fifth tick after the landing");
}

void testDoubleTapsCountTicks() {
    const auto secondTapAfter = [](int gap) {
        Ticker t;
        t.gestures.settings.doubleTapTicks = 4;
        t.tick({down(1, 10, 10)});
        t.tick({up(1, 10, 10)});   // the release: tick 1
        t.idle(gap - 1);
        t.tick({down(1, 12, 10)});  // lands `gap` ticks after the release
        t.tick({up(1, 12, 10)});
        return t.events.empty() ? 0 : t.events.back().taps;
    };
    CHECK_EQ(secondTapAfter(4), 2);
    CHECK_EQ(secondTapAfter(5), 1);
}

void testPhasesComeFromTheTicks() {
    {
        Ticker t;   // landed on a frame that ran no tick: the first tick sees it already moving
        t.tick({at(1, 10, 10)});
        const auto lifted = t.tick({up(1, 10, 10)});
        CHECK(lifted.size() == 1 && lifted[0].type == Type::Tap);
    }
    {
        Ticker t;   // lifted on a frame that ran no tick: simply gone
        t.tick({down(1, 10, 10)});
        t.tick({at(1, 11, 10)});
        const auto gone = t.tick({});
        CHECK(gone.size() == 1 && gone[0].type == Type::Tap && gone[0].position == glm::vec2(11, 10));
    }
    {
        Ticker t;   // two catch-up ticks of one frame see the same list
        t.tick({down(1, 10, 10)});
        CHECK(t.tick({down(1, 10, 10)}).empty());
        CHECK(!t.gestures.Idle());
        const auto end = t.tick({up(1, 10, 10)});
        CHECK(end.size() == 1 && end[0].type == Type::Tap && end[0].taps == 1);
        CHECK_MSG(t.tick({up(1, 10, 10)}).empty(), "the second tick of the lift frame says nothing");
        CHECK(t.gestures.Idle());
    }
    {
        Ticker t;   // a finger no tick ever saw down is not a tap
        CHECK(t.tick({up(1, 10, 10)}).empty() && t.gestures.Idle());
    }
}

void testUnitsFollowTheView() {
    entt::registry registry;
    ViewportInfo view;
    view.rect = UIRect{{0.0f, 0.0f}, {1920.0f, 540.0f}};
    registry.ctx().emplace<ViewportInfo>(view);
    CHECK_NEAR(TickGesturePixelsPerUnit(registry), 0.5f);
    registry.ctx().get<ViewportInfo>().rect = UIRect{{0.0f, 0.0f}, {1920.0f, 1080.0f}};
    CHECK_NEAR(TickGesturePixelsPerUnit(registry), 1.0f);
    registry.ctx().get<ViewportInfo>().rect = UIRect{};
    CHECK_NEAR(TickGesturePixelsPerUnit(registry), 1.0f);
    registry.ctx().erase<ViewportInfo>();
    CHECK_NEAR(TickGesturePixelsPerUnit(registry), 1.0f);

    const auto movedSevenPixels = [](float unit) {
        Ticker t;
        t.gestures.settings.slop = 12.0f;
        t.tick({down(1, 0, 0)}, unit);
        const auto out = t.tick({at(1, 7, 0)}, unit);
        return !out.empty() && out[0].type == Type::DragBegin;
    };
    CHECK_MSG(movedSevenPixels(0.5f), "at half the view's height the slop is six pixels");
    CHECK_MSG(!movedSevenPixels(1.0f), "CONTROL: at full height it is twelve");

    const auto swipedRight = [](float unit, float pixels) {
        Ticker t;
        t.gestures.settings.swipeDistance = 100.0f;
        t.tick({down(1, 0, 0)}, unit);
        t.tick({at(1, pixels, 0)}, unit);
        t.tick({up(1, pixels, 0)}, unit);
        return !t.events.empty() && t.events.back().swipe == SwipeDirection::Right;
    };
    CHECK(swipedRight(2.0f, 210.0f));
    CHECK(!swipedRight(2.0f, 190.0f));

    Ticker t;   // ticks, not seconds, limit a swipe
    t.gestures.settings.swipeTicks = 3;
    t.gestures.settings.swipeDistance = 20.0f;
    t.tick({down(1, 0, 0)});
    t.tick({at(1, 30, 0)});
    t.tick({at(1, 30, 0)});
    t.tick({at(1, 30, 0)});
    const auto late = t.tick({up(1, 30, 0)});
    CHECK_MSG(late.size() == 1 && late[0].type == Type::DragEnd && late[0].swipe == SwipeDirection::None, "four ticks are longer than three");
}

// A fresh Input with no bindings, the window focused, two quiet frames so nothing is a first observation.
void quietInput() {
    Input::ClearBindings();
    Input::SetWindowFocused(true);
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
}

// The fingers on the screen as a device snapshot.
RawInputState fingers(std::initializer_list<RawContact> contacts) {
    RawInputState state;
    int count = 0;
    for (const RawContact& contact : contacts) state.contacts[count++] = contact;
    state.contactCount = count;
    return state;
}

void testFromInputInATick() {
    quietInput();
    entt::registry registry;
    ViewportInfo view;
    view.rect = UIRect{{0.0f, 0.0f}, {1920.0f, 1080.0f}};
    view.pointerOverGame = true;
    registry.ctx().emplace<ViewportInfo>(view);

    const auto tapAt = [&](glm::vec2 point) {
        TickGestures gestures;
        std::vector<GestureEvent> out;
        Input::Update(fingers({RawContact{3, point}}));
        TickGesturesFromInput(gestures, registry, out);
        Input::Update(fingers({}));
        TickGesturesFromInput(gestures, registry, out);
        Input::Update(fingers({}));
        return out.size() == 1 && out[0].type == Type::Tap;
    };
    CHECK(tapAt({100, 100}));
    CHECK_MSG(!tapAt({2000, 100}), "outside the view");
    registry.ctx().get<ViewportInfo>().pointerOverGame = false;
    CHECK_MSG(!tapAt({100, 100}), "a lone finger over the UI");
    registry.ctx().get<ViewportInfo>().pointerOverGame = true;
    Input::SetWindowFocused(false);   // a tick's answer is the recording's: the window's live focus is not asked
    CHECK(tapAt({100, 100}));
    Input::SetWindowFocused(true);
}

// What a recogniser said, to the bit.
std::string describe(const GestureEvent& e) {
    return std::to_string(static_cast<int>(e.type)) + " " + std::to_string(e.taps) + " " + std::to_string(e.position.x) + "," +
           std::to_string(e.position.y) + " " + std::to_string(static_cast<int>(e.swipe)) + " " + std::to_string(e.scale) + " " +
           std::to_string(e.rotation) + (e.held ? " held" : "") + (e.cancelled ? " cancelled" : "") + (e.pinching ? " pinch" : "") + (e.rotating ? " rot" : "");
}

// A scripted touch session: a tap, a swipe, a hold, and two fingers spreading and turning. One entry a frame; an empty one is a frame with nothing down.
std::vector<std::vector<RawContact>> touchScript() {
    std::vector<std::vector<RawContact>> frames;
    const auto add = [&](std::initializer_list<RawContact> contacts, int times = 1) {
        for (int i = 0; i < times; ++i) frames.emplace_back(contacts);
    };
    add({RawContact{1, {200, 200}}}, 2);
    add({}, 3);
    add({RawContact{1, {200, 200}}});
    add({RawContact{1, {260, 205}}});
    add({RawContact{1, {420, 210}}});
    add({}, 3);
    add({RawContact{2, {600, 600}}}, 40);
    add({RawContact{2, {600, 600}}, RawContact{3, {800, 600}}}, 4);
    add({RawContact{2, {600, 600}}, RawContact{3, {900, 660}}}, 4);
    add({RawContact{2, {600, 600}}, RawContact{3, {700, 820}}}, 4);
    add({}, 3);
    return frames;
}

std::vector<std::string> play(const std::vector<Input::TickInput>& ticks) {
    TickGestures gestures;
    entt::registry registry;
    std::vector<std::string> log;
    for (const Input::TickInput& tick : ticks) {
        BeginReplayedTickViewport(registry, tick);
        Input::BeginReplayedTick(tick);
        std::vector<GestureEvent> out;
        TickGesturesFromInput(gestures, registry, out);
        for (const GestureEvent& e : out) log.push_back(describe(e));
        Input::EndReplayedTick();
    }
    return log;
}

void testRecordedContactsReplayTheSameGestures() {
    quietInput();
    entt::registry registry;
    ViewportInfo view;
    view.rect = UIRect{{0.0f, 0.0f}, {1920.0f, 1080.0f}};
    view.pointerOverGame = true;
    registry.ctx().emplace<ViewportInfo>(view);

    // Live: a tick every frame for the first half, every other frame for the rest (a slow machine catching up, or a fast display).
    InputRecording recording;
    recording.scenePath = "touch.scene";
    TickGestures live;
    std::vector<std::string> said;
    int frame = 0;
    for (const std::vector<RawContact>& contacts : touchScript()) {
        RawInputState state;
        for (std::size_t i = 0; i < contacts.size(); ++i) state.contacts[i] = contacts[i];
        state.contactCount = static_cast<int>(contacts.size());
        Input::Update(state);
        const int ticks = frame < 30 ? 1 : (frame % 2 == 0 ? 2 : 0);
        ++frame;
        for (int i = 0; i < ticks; ++i) {
            Input::BeginTickInput();
            std::vector<GestureEvent> out;
            TickGesturesFromInput(live, registry, out);
            for (const GestureEvent& e : out) said.push_back(describe(e));
            Input::TickInput tick = Input::CaptureTickInput();
            CaptureViewportInto(registry, tick);
            recording.ticks.push_back(tick);
        }
    }

    const InputRecording read = InputRecording::Parse(InputRecording::Write(recording), "touch", InputRecording::kMaxWidgetLevels);
    CHECK_MSG(read.ok, read.error);
    CHECK_EQ(read.ticks.size(), recording.ticks.size());

    const std::vector<std::string> replayed = play(read.ticks);
    CHECK_MSG(replayed == said, "the replay said " + std::to_string(replayed.size()) + " things, the run " + std::to_string(said.size()));

    // The script really did all of it (a recogniser that said nothing would replay equal).
    const auto any = [&](Type type, const char* mark) {
        for (const std::string& line : said) {
            if (line.rfind(std::to_string(static_cast<int>(type)) + " ", 0) == 0 && line.find(mark) != std::string::npos) return true;
        }
        return false;
    };
    CHECK(any(Type::Tap, ""));
    CHECK(any(Type::DragEnd, ""));
    CHECK(any(Type::Hold, ""));
    CHECK(any(Type::TwoFingerMove, " pinch"));
    CHECK(any(Type::TwoFingerMove, " rot"));

    // CONTROL: one finger moved by a few pixels in the recording and the gestures differ.
    InputRecording changed = read;
    bool moved = false;
    for (Input::TickInput& tick : changed.ticks) {
        for (Contact& contact : tick.contacts) {
            if (contact.id == 3 && !moved) {
                contact.position.x += 50.0f;
                moved = true;
            }
        }
    }
    CHECK(moved);
    CHECK(play(changed.ticks) != said);
}

// ---- The source that is not a device --------------------------------------------------------------------------------------------------------------

bool listed(const std::vector<std::string>& names, const std::string& name) { return std::find(names.begin(), names.end(), name) != names.end(); }

// Holds these, as a widget would: a fresh frame of the devices and then the source's word.
void frameWith(const VirtualInput& source, const RawInputState& devices = RawInputState{}) {
    Input::Update(devices);
    Input::SetVirtualInput(source);
}

VirtualInput holding(std::initializer_list<std::string> actions, std::initializer_list<std::pair<std::string, float>> axes = {}) {
    VirtualInput v;
    v.actions = actions;
    v.axes = axes;
    return v;
}

VirtualInput claiming(std::initializer_list<int> ids) {
    VirtualInput v;
    v.claimedContacts = ids;
    return v;
}

void testVirtualActionsAreLikeKeys() {
    quietInput();
    frameWith(holding({"Jump"}));
    CHECK(Input::IsDown("Jump") && Input::WasPressed("Jump"));
    Input::BeginTickInput();
    CHECK(Input::TickWasPressed("Jump") && !Input::TickWasReleased("Jump"));
    const Input::TickInput first = Input::CaptureTickInput();
    CHECK(listed(first.down, "Jump") && listed(first.pressed, "Jump"));

    // A second frame of holding is not a second press, and no release is left behind.
    frameWith(holding({"Jump"}));
    CHECK(Input::IsDown("Jump") && !Input::WasPressed("Jump") && !Input::WasReleased("Jump"));
    Input::BeginTickInput();
    CHECK(!Input::TickWasPressed("Jump") && !Input::TickWasReleased("Jump"));

    // A frame on which the source says nothing again still holds it.
    Input::Update(RawInputState{});
    CHECK(Input::IsDown("Jump"));
    Input::BeginTickInput();
    CHECK(!Input::TickWasReleased("Jump"));

    frameWith(holding({}));
    CHECK(!Input::IsDown("Jump") && Input::WasReleased("Jump"));
    Input::BeginTickInput();
    CHECK(Input::TickWasReleased("Jump") && !Input::TickWasPressed("Jump"));

    // A press and a release between two ticks are both there for the next one.
    frameWith(holding({"Jump"}));
    frameWith(holding({}));
    Input::BeginTickInput();
    CHECK(Input::TickWasPressed("Jump") && Input::TickWasReleased("Jump") && !Input::IsDown("Jump"));
}

void testVirtualAndDeviceHoldTogether() {
    quietInput();
    Input::BindActionKey("Fire", Key::Space);
    RawInputState space;
    space.keys[Key::Space] = true;

    frameWith(holding({"Fire"}));   // the key is up, the source holds it, for two frames
    Input::BeginTickInput();
    frameWith(holding({"Fire"}));
    CHECK(Input::IsDown("Fire") && !Input::WasReleased("Fire"));
    Input::BeginTickInput();
    CHECK_MSG(!Input::TickWasReleased("Fire"), "an unheld key behind a held source is not a release");

    frameWith(holding({"Fire"}), space);   // the key goes down while the source holds: no second press
    CHECK(!Input::WasPressed("Fire"));
    frameWith(holding({}), space);         // and the source lets go: the key still holds
    CHECK(Input::IsDown("Fire") && !Input::WasReleased("Fire"));
    Input::BeginTickInput();
    CHECK(!Input::TickWasReleased("Fire"));
    frameWith(holding({}));
    CHECK(!Input::IsDown("Fire") && Input::WasReleased("Fire"));

    // A name first held by the source in the frame its binding is first seen makes a press.
    quietInput();
    Input::Update(RawInputState{});
    Input::BindActionKey("Late", Key::L);
    frameWith(holding({"Late"}));
    CHECK(Input::WasPressed("Late"));
}

void testVirtualAxesTakeTheStronger() {
    quietInput();
    Input::BindAxisKeys("MoveX", Key::D, Key::A);
    RawInputState right;
    right.keys[Key::D] = true;

    frameWith(holding({}, {{"MoveX", 0.5f}}), right);
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);
    frameWith(holding({}, {{"MoveX", -1.0f}}), right);
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);   // a tie is the binding's
    frameWith(holding({}, {{"MoveX", -0.5f}}));
    CHECK_NEAR(Input::GetAxis("MoveX"), -0.5f);
    frameWith(holding({}, {{"Aim", 0.25f}, {"Hold", std::numeric_limits<float>::quiet_NaN()}, {"Big", 5.0f}}));
    CHECK_NEAR(Input::GetAxis("Aim"), 0.25f);
    CHECK_NEAR(Input::GetAxis("Hold"), 0.0f);
    CHECK_NEAR(Input::GetAxis("Big"), 1.0f);
    CHECK_NEAR(Input::GetAxis("MoveX"), 0.0f);
    const Input::TickInput captured = Input::CaptureTickInput();
    CHECK(std::find(captured.axes.begin(), captured.axes.end(), std::make_pair(std::string("Aim"), 0.25f)) != captured.axes.end());
    CHECK(std::count_if(captured.axes.begin(), captured.axes.end(), [](const auto& a) { return a.first == "MoveX"; }) == 1);
}

void testApplyMapKeepsTheSourceAndClearDropsIt() {
    quietInput();
    Input::BindActionKey("Jump", Key::Space);
    frameWith(holding({"Jump", "Talk"}, {{"Aim", 0.5f}}));
    Input::BeginTickInput();
    InputMap map;
    InputBinding other;
    other.name = "Other";
    other.sources.push_back(InputSource{InputSource::Kind::Key, Key::O});
    map.actions.push_back(other);
    CHECK(Input::ApplyMap(map));
    CHECK(Input::IsDown("Jump") && Input::IsDown("Talk"));
    CHECK_NEAR(Input::GetAxis("Aim"), 0.5f);
    Input::Update(RawInputState{});
    CHECK(Input::IsDown("Jump") && !Input::WasReleased("Jump"));
    CHECK(listed(Input::CaptureTickInput().down, "Talk"));

    Input::ClearBindings();
    CHECK(!Input::IsDown("Jump") && !Input::IsDown("Talk"));
    CHECK_NEAR(Input::GetAxis("Aim"), 0.0f);
    Input::Update(RawInputState{});
    CHECK(!Input::IsDown("Talk"));
    CHECK(Input::CaptureTickInput().down.empty() && Input::CaptureTickInput().axes.empty());
}

void testNamesAFileCannotHoldAreIgnored() {
    quietInput();
    frameWith(holding({"", "a\nb", "c\rd", "Fine Name"}, {{"", 0.5f}, {"x\ny", 0.5f}}));
    const Input::TickInput captured = Input::CaptureTickInput();
    CHECK_EQ(captured.down.size(), std::size_t{1});
    CHECK(listed(captured.down, "Fine Name"));
    CHECK(captured.axes.empty());
    CHECK(!Input::IsDown("a\nb"));
}

void testVirtualInputReplaysFromTheFile() {
    quietInput();
    InputRecording recording;
    recording.scenePath = "touch.scene";
    const auto tick = [&](const VirtualInput& source) {
        frameWith(source);
        Input::BeginTickInput();
        recording.ticks.push_back(Input::CaptureTickInput());
    };
    tick(holding({"Jump"}, {{"MoveX", 0.75f}}));
    tick(holding({"Jump"}, {{"MoveX", -0.25f}}));
    tick(holding({}, {{"MoveX", 0.0f}}));
    const InputRecording read = InputRecording::Parse(InputRecording::Write(recording), "touch", InputRecording::kMaxWidgetLevels);
    CHECK_MSG(read.ok, read.error);
    CHECK_EQ(read.ticks.size(), std::size_t{3});
    Input::ClearBindings();

    std::vector<std::string> seen;
    for (const Input::TickInput& t : read.ticks) {
        Input::BeginReplayedTick(t);
        seen.push_back(std::string(Input::IsDown("Jump") ? "d" : "u") + (Input::TickWasPressed("Jump") ? "p" : "-") +
                       (Input::TickWasReleased("Jump") ? "r" : "-") + std::to_string(Input::GetAxis("MoveX")));
        Input::EndReplayedTick();
    }
    const std::vector<std::string> expected{"dp-0.750000", "d---0.250000", "u-r0.000000"};
    CHECK(seen.size() == 3 && seen[0] == expected[0] && seen[2] == expected[2] && seen[1] == "d---0.250000");
}

void testTwoSourcesDoNotOverwriteEachOther() {
    quietInput();
    Input::Update(RawInputState{});
    Input::SetVirtualInput(holding({"Widget"}, {{"MoveX", 0.25f}}), VirtualSource::Widgets);
    Input::SetVirtualInput(holding({"Mine"}, {{"MoveX", -0.75f}}));   // a game's own, the same frame
    CHECK(Input::IsDown("Widget") && Input::IsDown("Mine"));
    CHECK_NEAR(Input::GetAxis("MoveX"), -0.75f);
    CHECK(Input::HasVirtualInput(VirtualSource::Widgets) && Input::HasVirtualInput(VirtualSource::Game));
    Input::Update(RawInputState{});
    Input::SetVirtualInput(holding({}), VirtualSource::Game);   // CONTROL: the same source replaces itself
    CHECK(Input::IsDown("Widget") && !Input::IsDown("Mine"));
    CHECK_NEAR(Input::GetAxis("MoveX"), 0.25f);
    CHECK(!Input::HasVirtualInput(VirtualSource::Game));
}

// ---- A claimed finger --------------------------------------------------------------------------------------------------------------------------------

// Two fingers, the first of them also the mouse as a phone reports it.
RawInputState phone(std::initializer_list<RawContact> contacts) {
    RawInputState state = fingers(contacts);
    if (contacts.size() > 0) {
        state.mouseButtons[MouseButton::Left] = true;
        state.mousePosition = contacts.begin()->position;
    }
    return state;
}

void testAClaimedFingerIsHidden() {
    quietInput();
    Input::BindActionMouseButton("Fire", MouseButton::Left);
    Input::Update(RawInputState{});

    // CONTROL: a second finger claimed leaves the pointer alone.
    frameWith(claiming({2}), phone({RawContact{1, {10, 10}}, RawContact{2, {300, 300}}}));
    CHECK_EQ(Input::ContactCount(), 1);
    CHECK_EQ(Input::GetContact(0).id, 1);
    Contact found;
    CHECK(!Input::TryGetContact(2, found));
    CHECK_EQ(Input::DeviceContacts().size(), std::size_t{2});
    CHECK(Input::ContactClaimed(2) && !Input::ContactClaimed(1) && !Input::PointerClaimed());
    CHECK(Input::IsDown("Fire") && Input::IsMouseButtonDown(MouseButton::Left));
    CHECK_EQ(Input::CaptureTickInput().contacts.size(), std::size_t{1});

    // The claim is kept when the source does not name it again, and the finger stays hidden while it moves.
    frameWith(holding({}), phone({RawContact{1, {12, 10}}, RawContact{2, {320, 300}}}));
    CHECK_EQ(Input::ContactCount(), 1);
    CHECK(Input::ContactClaimed(2));

    // It lifts (still hidden on the frame that says so), is forgotten, and a new finger with the same id is a game's again.
    Input::Update(phone({RawContact{1, {12, 10}}}));
    CHECK_EQ(Input::ContactCount(), 1);
    Input::Update(phone({RawContact{1, {12, 10}}, RawContact{2, {50, 50}}}));
    CHECK_EQ(Input::ContactCount(), 2);
    CHECK(!Input::ContactClaimed(2));
}

void testTheClaimedPointerDoesNotFire() {
    quietInput();
    Input::BindActionMouseButton("Fire", MouseButton::Left);
    Input::Update(RawInputState{});

    frameWith(claiming({1}), phone({RawContact{1, {10, 10}}}));
    CHECK_MSG(!Input::IsDown("Fire") && !Input::WasPressed("Fire"), "the thumb on a stick is not a click");
    CHECK(!Input::IsMouseButtonDown(MouseButton::Left));
    CHECK(Input::PointerClaimed());
    CHECK_EQ(Input::ContactCount(), 0);
    Input::BeginTickInput();
    CHECK(!Input::TickWasPressed("Fire"));
    CHECK_EQ(Input::TickMouseDelta().x, 0.0f);

    frameWith(claiming({1}), phone({RawContact{1, {60, 10}}}));
    CHECK_EQ(Input::MouseDelta().x, 0.0f);
    CHECK_EQ(Input::MousePosition().x, 60.0f);
    Input::BeginTickInput();
    CHECK_EQ(Input::TickMouseDelta().x, 0.0f);

    Input::Update(phone({}));   // lifted
    CHECK(Input::PointerClaimed() && !Input::IsDown("Fire") && !Input::WasReleased("Fire"));
    CHECK_EQ(Input::MouseDelta().x, 0.0f);
    Input::Update(phone({}));
    CHECK(!Input::PointerClaimed());

    frameWith(holding({}), phone({RawContact{1, {10, 10}}}));   // a new finger: a game's again
    CHECK(Input::IsDown("Fire") && Input::WasPressed("Fire") && !Input::PointerClaimed());
}

void testMovementBeforeAClaimIsKept() {
    quietInput();
    Input::Update(phone({RawContact{1, {10, 10}}}));
    Input::BeginTickInput();   // drains the jump from nowhere to the first place
    frameWith(holding({}), phone({RawContact{1, {25, 10}}}));   // the pointer moved 15 before anything claimed it
    frameWith(claiming({1}), phone({RawContact{1, {40, 10}}}));
    Input::BeginTickInput();
    CHECK_NEAR(Input::TickMouseDelta().x, 15.0f);
}

// ---- On-screen controls ----------------------------------------------------------------------------------------------------------------------------

// A HUD of widgets at 1920 x 1080, one unit to a pixel, and a frame of fingers at a time.
struct Rig {
    entt::registry registry;
    UIRect view{{0.0f, 0.0f}, {1920.0f, 1080.0f}};
    glm::vec4 insets{0.0f};
    float scale{1.0f};
    bool pointerOverGame{true};
    bool active{true};
    std::function<bool(const glm::vec2&, int32_t, int32_t)> blocked;

    Rig() { quietInput(); }

    entt::entity stick() {
        const entt::entity e = registry.create();
        registry.emplace<UIVirtualStickComponent>(e);
        return e;
    }
    entt::entity button() {
        const entt::entity e = registry.create();
        registry.emplace<UITouchButtonComponent>(e);
        return e;
    }
    void frame(std::initializer_list<RawContact> contacts = {}) {
        Input::Update(fingers(contacts));
        TouchControls::TouchFrame f;
        f.view = view;
        f.scale = scale;
        f.safeInsets = insets;
        f.contacts = Input::DeviceContacts();
        f.pointerOverGame = pointerOverGame;
        f.active = active;
        f.blocked = blocked;
        TouchControls::Update(registry, f);
    }
    TouchControls::Placed placedOf(entt::entity e) {
        for (const TouchControls::Placed& p : TouchControls::Layout(registry, view, insets, scale)) {
            if (p.entity == e) return p;
        }
        return TouchControls::Placed{};
    }
};

// The default stick sits bottom left, the default button bottom right.
constexpr glm::vec2 kStickAt{200.0f, 880.0f};
constexpr glm::vec2 kButtonAt{1780.0f, 940.0f};

void testPlacement() {
    Rig rig;
    const entt::entity stick = rig.stick();
    const entt::entity button = rig.button();
    CHECK(rig.placedOf(stick).centre == kStickAt && rig.placedOf(stick).radius == 140.0f);
    CHECK(rig.placedOf(button).centre == kButtonAt && rig.placedOf(button).radius == 80.0f);

    rig.insets = glm::vec4(100.0f, 0.0f, 30.0f, 50.0f);
    CHECK(rig.placedOf(stick).centre == kStickAt + glm::vec2(100.0f, -50.0f));
    CHECK(rig.placedOf(button).centre == kButtonAt + glm::vec2(-30.0f, -50.0f));
    CHECK(TouchControls::Area(rig.view, rig.insets).min == glm::vec2(100.0f, 0.0f));

    rig.insets = glm::vec4(0.0f);
    rig.view = UIRect{{0.0f, 0.0f}, {960.0f, 540.0f}};
    rig.scale = 0.5f;
    CHECK(rig.placedOf(stick).centre == glm::vec2(100.0f, 440.0f));
    CHECK(rig.placedOf(stick).radius == 70.0f);
}

void testStickValueShape() {
    using TouchControls::StickValue;
    CHECK(StickValue({0.0f, 0.0f}, 100.0f, 0.15f) == glm::vec2(0.0f));
    CHECK(StickValue({14.0f, 0.0f}, 100.0f, 0.15f) == glm::vec2(0.0f));
    CHECK(StickValue({16.0f, 0.0f}, 100.0f, 0.15f).x > 0.0f);
    CHECK_NEAR(StickValue({100.0f, 0.0f}, 100.0f, 0.15f).x, 1.0f);
    CHECK_NEAR(StickValue({0.0f, -100.0f}, 100.0f, 0.15f).y, 1.0f);   // up on the screen is positive
    CHECK_NEAR(StickValue({0.0f, 100.0f}, 100.0f, 0.15f).y, -1.0f);
    CHECK_NEAR(StickValue({57.5f, 0.0f}, 100.0f, 0.15f).x, 0.5f);
    const glm::vec2 corner = StickValue({900.0f, 900.0f}, 100.0f, 0.15f);
    CHECK_NEAR(corner.x, 0.70710677f);
    CHECK_NEAR(corner.y, -0.70710677f);
    CHECK(StickValue({50.0f, 0.0f}, 0.0f, 0.15f) == glm::vec2(0.0f));
}

void testTheStickWritesItsAxes() {
    Rig rig;
    const entt::entity stick = rig.stick();
    rig.frame({RawContact{5, kStickAt + glm::vec2(140.0f, 0.0f)}});
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);
    CHECK_NEAR(Input::GetAxis("MoveY"), 0.0f);
    CHECK(Input::ContactClaimed(5) && Input::ContactCount() == 0);
    CHECK_EQ(rig.registry.get<UIVirtualStickComponent>(stick).contact, 5);

    // Outside the circle it stays held, and reads the full push.
    rig.frame({RawContact{5, kStickAt + glm::vec2(0.0f, -900.0f)}});
    CHECK_NEAR(Input::GetAxis("MoveY"), 1.0f);
    CHECK_NEAR(Input::GetAxis("MoveX"), 0.0f);
    CHECK_NEAR(rig.registry.get<UIVirtualStickComponent>(stick).value.y, 1.0f);

    rig.frame({});
    CHECK_NEAR(Input::GetAxis("MoveY"), 0.0f);
    CHECK_EQ(rig.registry.get<UIVirtualStickComponent>(stick).contact, -1);

    // CONTROL: a finger that lands outside and slides in takes nothing.
    rig.frame({RawContact{6, {900.0f, 500.0f}}});
    rig.frame({RawContact{6, kStickAt}});
    rig.frame({RawContact{6, kStickAt + glm::vec2(100.0f, 0.0f)}});
    CHECK_NEAR(Input::GetAxis("MoveX"), 0.0f);
    CHECK(!Input::ContactClaimed(6) && Input::ContactCount() == 1);
}

void testTheButtonHoldsItsAction() {
    Rig rig;
    rig.button();
    float seconds = 0.0f;
    float strength = 0.0f;
    Input::TakeVibrate(seconds, strength);   // drained
    rig.frame({RawContact{1, kButtonAt}});
    CHECK(Input::IsDown("Jump") && Input::WasPressed("Jump"));
    CHECK_MSG(!Input::TakeVibrate(seconds, strength), "no haptic by default");
    Input::BeginTickInput();
    CHECK(Input::TickWasPressed("Jump") && listed(Input::CaptureTickInput().down, "Jump"));
    rig.frame({});
    CHECK(!Input::IsDown("Jump") && Input::WasReleased("Jump"));

    rig.registry.view<UITouchButtonComponent>().each([](UITouchButtonComponent& b) { b.haptic = 0.05f; });
    rig.frame({RawContact{1, kButtonAt}});
    CHECK(Input::TakeVibrate(seconds, strength));
    CHECK_NEAR(seconds, 0.05f);
    rig.frame({RawContact{1, kButtonAt}});
    CHECK_MSG(!Input::TakeVibrate(seconds, strength), "once, when it is taken");
}

void testOneFingerOneWidget() {
    Rig rig;
    const entt::entity button = rig.button();
    rig.frame({RawContact{1, kButtonAt}});
    rig.frame({RawContact{1, kButtonAt}, RawContact{2, kButtonAt}});
    CHECK_EQ(rig.registry.get<UITouchButtonComponent>(button).contact, 1);
    CHECK_MSG(Input::ContactClaimed(2) && Input::ContactCount() == 0, "a second finger on a held widget is the widget's too: the game sees no tap through it");
    rig.frame({RawContact{2, kButtonAt}});   // the first lifts: the second did not land now, so it takes nothing
    CHECK_EQ(rig.registry.get<UITouchButtonComponent>(button).contact, -1);
    CHECK(!Input::IsDown("Jump") && Input::ContactClaimed(2));
}

void testAHeldWidgetCoversWhatIsUnderIt() {
    Rig rig;
    const entt::entity stick = rig.stick();
    rig.frame({RawContact{1, kStickAt}});
    rig.frame({RawContact{1, kStickAt}, RawContact{2, kStickAt}});
    CHECK_EQ(rig.registry.get<UIVirtualStickComponent>(stick).contact, 1);
    CHECK(Input::ContactClaimed(2) && Input::ContactCount() == 0);
    rig.frame({});

    // CONTROL: beside the held widget the second finger is the game's.
    rig.frame({RawContact{3, kStickAt}});
    rig.frame({RawContact{3, kStickAt}, RawContact{4, {960.0f, 100.0f}}});
    CHECK(!Input::ContactClaimed(4) && Input::ContactCount() == 1);
    rig.frame({});

    // A HUD element above keeps its finger, even where a widget under it is held.
    rig.frame({RawContact{5, kStickAt}});
    rig.blocked = [](const glm::vec2&, int32_t, int32_t) { return true; };
    rig.frame({RawContact{5, kStickAt}, RawContact{6, kStickAt}});
    CHECK_EQ(rig.registry.get<UIVirtualStickComponent>(stick).contact, 5);
    CHECK(!Input::ContactClaimed(6) && Input::ContactCount() == 1);
    rig.frame({});
    rig.blocked = nullptr;

    // Edit mode too: a second finger on a widget being dragged is not a tap on the game under it.
    rig.registry.ctx().insert_or_assign(TouchControls::TouchControlSettings{true});
    rig.frame({RawContact{7, kStickAt}});
    rig.frame({RawContact{7, kStickAt}, RawContact{8, kStickAt}});
    CHECK_EQ(rig.registry.get<UIVirtualStickComponent>(stick).contact, 7);
    CHECK(Input::ContactClaimed(8) && Input::ContactCount() == 0);
}

void testALiftSeenByNoWidgetStillReleases() {
    Rig rig;
    rig.button();
    rig.frame({RawContact{1, kButtonAt}});
    CHECK(Input::IsDown("Jump"));
    Input::Update(fingers({}));   // a frame on which the widgets did not run: the finger lifts
    rig.frame({RawContact{1, {10.0f, 10.0f}}});   // and a new one lands under the same id, elsewhere
    CHECK(!Input::IsDown("Jump") && Input::ContactCount() == 1);
}

void testOverlapGoesToTheOneOnTop() {
    Rig rig;
    const entt::entity stick = rig.stick();
    const entt::entity button = rig.button();
    rig.registry.get<UITouchButtonComponent>(button).anchor = UIAnchor::BottomLeft;   // on the stick
    rig.registry.get<UITouchButtonComponent>(button).offset = {120.0f, 120.0f};
    const glm::vec2 both = rig.placedOf(button).centre;
    rig.frame({RawContact{1, both}});
    CHECK_EQ(rig.registry.get<UITouchButtonComponent>(button).contact, 1);
    CHECK_EQ(rig.registry.get<UIVirtualStickComponent>(stick).contact, -1);
    rig.frame({});

    rig.registry.emplace<UIOrderComponent>(stick).z = 1;   // now the stick is drawn over it
    rig.frame({RawContact{2, both}});
    CHECK_EQ(rig.registry.get<UIVirtualStickComponent>(stick).contact, 2);
    CHECK_EQ(rig.registry.get<UITouchButtonComponent>(button).contact, -1);
    CHECK(TouchControls::Layout(rig.registry, rig.view, rig.insets, rig.scale).back().entity == stick);
    rig.frame({});

    // The one on top is taken: the next finger goes to the free one below.
    rig.frame({RawContact{3, both}});
    rig.frame({RawContact{3, both}, RawContact{4, both}});
    CHECK_EQ(rig.registry.get<UIVirtualStickComponent>(stick).contact, 3);
    CHECK_EQ(rig.registry.get<UITouchButtonComponent>(button).contact, 4);
}

// Releases a held button by `change`, and says whether the action went with it and the finger stayed claimed.
bool releases(const std::function<void(Rig&, entt::entity)>& change) {
    Rig rig;
    const entt::entity button = rig.button();
    rig.frame({RawContact{1, kButtonAt}});
    if (!Input::IsDown("Jump")) return false;
    change(rig, button);
    rig.frame({RawContact{1, kButtonAt}});
    return !Input::IsDown("Jump") && Input::WasReleased("Jump") && Input::ContactClaimed(1) && Input::ContactCount() == 0;
}

void testWhatReleasesAWidget() {
    CHECK(releases([](Rig& r, entt::entity e) { r.registry.get<UITouchButtonComponent>(e).visible = false; }));
    CHECK(releases([](Rig& r, entt::entity e) { r.registry.get<UITouchButtonComponent>(e).enabled = false; }));
    CHECK(releases([](Rig& r, entt::entity e) { Activation::SetActive(r.registry, e, false); }));
    CHECK(releases([](Rig& r, entt::entity e) { r.registry.destroy(e); }));
    CHECK(releases([](Rig& r, entt::entity) { r.registry.ctx().insert_or_assign(UICanvas::UIHudSettings{false}); }));
    CHECK(releases([](Rig& r, entt::entity) { r.active = false; }));
    CHECK(!releases([](Rig&, entt::entity) {}));   // CONTROL: nothing changed, nothing released
}

void testWhatIsNotCaptured() {
    {
        Rig rig;   // a lone finger while the pointer is over something else
        rig.button();
        rig.pointerOverGame = false;
        rig.frame({RawContact{1, kButtonAt}});
        CHECK(!Input::IsDown("Jump") && !Input::ContactClaimed(1));
        rig.frame({});
        rig.frame({RawContact{1, kButtonAt}, RawContact{2, {10.0f, 10.0f}}});   // CONTROL: two fingers are not the pointer
        CHECK(Input::IsDown("Jump"));
    }
    {
        Rig rig;
        rig.button();
        rig.registry.view<UITouchButtonComponent>().each([](UITouchButtonComponent& b) { b.enabled = false; });
        rig.frame({RawContact{1, kButtonAt}});
        CHECK_MSG(Input::ContactClaimed(1) && !Input::IsDown("Jump"), "a disabled button covers");
    }
    {
        Rig rig;
        rig.button();
        rig.active = false;
        rig.frame({RawContact{1, kButtonAt}});
        CHECK(!Input::IsDown("Jump") && !Input::ContactClaimed(1));
    }
}

void testABlockingElementAboveWins() {
    const auto takes = [](int32_t layer, bool blocks) {
        Rig rig;
        rig.button();
        const entt::entity panel = rig.registry.create();
        auto& p = rig.registry.emplace<UIPanelComponent>(panel);
        p.anchor = UIAnchor::BottomRight;
        p.offset = {0.0f, 0.0f};
        p.size = {400.0f, 400.0f};
        p.blocksGame = blocks;
        rig.registry.emplace<UIOrderComponent>(panel).layer = layer;
        rig.blocked = [&rig](const glm::vec2& point, int32_t l, int32_t z) {
            return UIInput::BlockingElementAbove(rig.registry, rig.view, rig.scale, UICanvas::StackedLayout{}, point, l, z);
        };
        rig.frame({RawContact{1, kButtonAt}});
        return Input::IsDown("Jump");
    };
    CHECK(!takes(1, true));
    CHECK(takes(-1, true));   // CONTROL: under the widget
    CHECK(takes(1, false));   // CONTROL: over it, but the game's tap passes through it
    CHECK(takes(0, true));    // the same place: the widget is drawn over the panel
}

void testAHiddenSceneDoesNotTouchAGamesInput() {
    Rig rig;
    Input::Update(RawInputState{});
    Input::SetVirtualInput(holding({"Mine"}));
    rig.frame({});   // no widgets
    CHECK(Input::IsDown("Mine"));
}

void testTheWidgetsAreSavedWithTheScene() {
    entt::registry registry;
    const entt::entity stick = registry.create();
    registry.emplace<TagComponent>(stick).tag = "stick";
    UIVirtualStickComponent& s = registry.emplace<UIVirtualStickComponent>(stick);
    s.name = "move";
    s.axisX = "Strafe";
    s.axisY = "Walk";
    s.anchor = UIAnchor::MiddleLeft;
    s.offset = {11.0f, 22.0f};
    s.radius = 99.0f;
    s.knobRadius = 33.0f;
    s.deadZone = 0.25f;
    s.color = {0.1f, 0.2f, 0.3f, 0.4f};
    s.knobColor = {0.5f, 0.6f, 0.7f, 0.8f};
    s.visible = false;
    s.contact = 3;
    const entt::entity button = registry.create();
    registry.emplace<TagComponent>(button).tag = "button";
    UITouchButtonComponent& b = registry.emplace<UITouchButtonComponent>(button);
    b.name = "fire";
    b.action = "Fire \"A\"";
    b.label = "Go";
    b.anchor = UIAnchor::TopRight;
    b.offset = {1.0f, 2.0f};
    b.radius = 44.0f;
    b.fontSize = 12.0f;
    b.font = "body";
    b.color = {0.9f, 0.8f, 0.7f, 0.6f};
    b.pressedColor = {0.1f, 0.1f, 0.1f, 1.0f};
    b.textColor = {0.0f, 0.0f, 0.0f, 1.0f};
    b.haptic = 0.03f;
    b.visible = false;
    b.enabled = false;
    b.contact = 4;

    const std::string scene = SceneSerializer::SerializeToString(registry);
    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, scene).ok);
    int sticks = 0;
    int buttons = 0;
    for (auto [e, got] : loaded.view<UIVirtualStickComponent>().each()) {
        ++sticks;
        CHECK(got.name == "move" && got.axisX == "Strafe" && got.axisY == "Walk" && got.anchor == UIAnchor::MiddleLeft);
        CHECK(got.offset == s.offset && got.radius == 99.0f && got.knobRadius == 33.0f && got.deadZone == 0.25f);
        CHECK(got.color == s.color && got.knobColor == s.knobColor && !got.visible);
        CHECK_MSG(got.contact == -1, "the finger is not saved");
    }
    for (auto [e, got] : loaded.view<UITouchButtonComponent>().each()) {
        ++buttons;
        CHECK(got.name == "fire" && got.action == b.action && got.label == "Go" && got.anchor == UIAnchor::TopRight);
        CHECK(got.offset == b.offset && got.radius == 44.0f && got.fontSize == 12.0f && got.font == "body");
        CHECK(got.color == b.color && got.pressedColor == b.pressedColor && got.textColor == b.textColor);
        CHECK(got.haptic == 0.03f && !got.visible && !got.enabled && got.contact == -1);
    }
    CHECK_EQ(sticks, 1);
    CHECK_EQ(buttons, 1);

    entt::registry plain;   // CONTROL: a scene without either says nothing about them
    plain.emplace<TagComponent>(plain.create()).tag = "x";
    const std::string bare = SceneSerializer::SerializeToString(plain);
    CHECK(bare.find("UIVirtualStick") == std::string::npos && bare.find("UITouchButton") == std::string::npos);
}

// ---- Drawn where they are found ---------------------------------------------------------------------------------------------------------------------

struct HeadlessImGui {
    HeadlessImGui() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1600.0f, 900.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
    }
    ~HeadlessImGui() { ImGui::DestroyContext(); }
    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};

constexpr UIRect kDrawView{{0.0f, 0.0f}, {1600.0f, 900.0f}};

// What one HUD frame drew, one entry a vertex, in the order drawn.
struct Drawn {
    std::vector<std::pair<glm::vec2, ImU32>> vertices;
    std::optional<UIRect> boundsOf(ImU32 colour) const {
        std::optional<UIRect> out;
        for (const auto& [p, c] : vertices) {
            if (c != colour) continue;
            if (!out) out = UIRect{p, p};
            out->min = glm::min(out->min, p);
            out->max = glm::max(out->max, p);
        }
        return out;
    }
    std::size_t firstOf(ImU32 colour) const {
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            if (vertices[i].second == colour) return i;
        }
        return vertices.size();
    }
};

Drawn draw(entt::registry& registry, const UICanvas::UIPointer& pointer = {}) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1600.0f, 900.0f));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
    UICanvas::UIKeyboard keyboard;
    UISystem::Render(registry, kDrawView, pointer, keyboard, glm::mat4(1.0f));
    ImGui::End();
    ImGui::Render();
    Drawn out;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        for (const ImDrawVert& v : data->CmdLists[list]->VtxBuffer) out.vertices.emplace_back(glm::vec2(v.pos.x, v.pos.y), v.col);
    }
    return out;
}

constexpr ImU32 kRed = IM_COL32(255, 0, 0, 255);
constexpr ImU32 kGreen = IM_COL32(0, 255, 0, 255);
constexpr ImU32 kBlue = IM_COL32(0, 0, 255, 255);
constexpr ImU32 kYellow = IM_COL32(255, 255, 0, 255);
constexpr ImU32 kMagenta = IM_COL32(255, 0, 255, 255);

bool covers(const std::optional<UIRect>& got, const glm::vec2& centre, float radius) {
    if (!got) return false;
    const glm::vec2 low = glm::abs(got->min - (centre - radius));
    const glm::vec2 high = glm::abs(got->max - (centre + radius));
    return low.x <= 2.0f && low.y <= 2.0f && high.x <= 2.0f && high.y <= 2.0f;
}

void testWidgetsAreDrawnWhereAFingerFindsThem() {
    HeadlessImGui imgui;
    Rig rig;
    rig.view = kDrawView;
    rig.scale = 900.0f / 1080.0f;
    const entt::entity stick = rig.stick();
    const entt::entity button = rig.button();
    auto& s = rig.registry.get<UIVirtualStickComponent>(stick);
    s.color = {1.0f, 0.0f, 0.0f, 1.0f};
    s.knobColor = {0.0f, 1.0f, 0.0f, 1.0f};
    auto& b = rig.registry.get<UITouchButtonComponent>(button);
    b.color = {1.0f, 0.0f, 1.0f, 1.0f};
    b.pressedColor = {0.0f, 0.0f, 1.0f, 1.0f};
    b.textColor = {1.0f, 1.0f, 0.0f, 1.0f};
    b.label = "GO";

    const TouchControls::Placed sp = rig.placedOf(stick);
    const TouchControls::Placed bp = rig.placedOf(button);
    Drawn idle = draw(rig.registry);
    CHECK(covers(idle.boundsOf(kRed), sp.centre, sp.radius));
    CHECK(covers(idle.boundsOf(kGreen), sp.centre, 60.0f * rig.scale));
    CHECK(covers(idle.boundsOf(kMagenta), bp.centre, bp.radius));
    CHECK(!idle.boundsOf(kBlue));
    const auto text = idle.boundsOf(kYellow);
    CHECK_MSG(text && text->min.x > bp.centre.x - bp.radius && text->max.x < bp.centre.x + bp.radius, "the label is on its button");

    // A finger pushes the stick right: the knob goes with it, and a held button changes colour.
    rig.frame({RawContact{1, sp.centre + glm::vec2(sp.radius, 0.0f)}, RawContact{2, bp.centre}});
    Drawn held = draw(rig.registry);
    CHECK(covers(held.boundsOf(kGreen), sp.centre + glm::vec2(sp.radius, 0.0f), 60.0f * rig.scale));
    CHECK(covers(held.boundsOf(kBlue), bp.centre, bp.radius) && !held.boundsOf(kMagenta));
    rig.frame({});
    rig.frame({RawContact{3, sp.centre}});
    rig.frame({RawContact{3, sp.centre - glm::vec2(0.0f, sp.radius)}});   // up the screen is up
    CHECK(covers(draw(rig.registry).boundsOf(kGreen), sp.centre - glm::vec2(0.0f, sp.radius), 60.0f * rig.scale));
    rig.frame({});

    // The safe area the frame's work was told is where it is drawn.
    rig.insets = {200.0f, 0.0f, 0.0f, 0.0f};
    rig.frame({});
    CHECK(covers(draw(rig.registry).boundsOf(kRed), sp.centre + glm::vec2(200.0f, 0.0f), sp.radius));
    rig.insets = glm::vec4(0.0f);
    rig.frame({});

    // Layer and z: a panel on the same layer and z is under the widget, a higher z is over it.
    const entt::entity panel = rig.registry.create();
    auto& p = rig.registry.emplace<UIPanelComponent>(panel);
    p.anchor = UIAnchor::BottomLeft;
    p.size = {500.0f, 500.0f};
    p.color = {0.0f, 1.0f, 1.0f, 1.0f};
    constexpr ImU32 kCyan = IM_COL32(0, 255, 255, 255);
    Drawn under = draw(rig.registry);
    CHECK(under.firstOf(kCyan) < under.firstOf(kRed));
    rig.registry.emplace<UIOrderComponent>(panel).z = 1;
    Drawn over = draw(rig.registry);
    CHECK(over.firstOf(kRed) < over.firstOf(kCyan));
    rig.registry.destroy(panel);

    s.visible = false;   // CONTROLS: hidden widgets and a hidden HUD draw nothing
    CHECK(!draw(rig.registry).boundsOf(kRed));
    s.visible = true;
    rig.registry.ctx().insert_or_assign(UICanvas::UIHudSettings{false});
    CHECK(!draw(rig.registry).boundsOf(kRed));
}

void testAHudButtonUnderAClaimedFingerDoesNotPress() {
    HeadlessImGui imgui;
    quietInput();
    const auto clicks = [](bool claimed) {
        entt::registry registry;
        const entt::entity e = registry.create();
        auto& button = registry.emplace<UIButtonComponent>(e);
        button.anchor = UIAnchor::Center;
        button.size = {400.0f, 400.0f};
        const auto pointer = [](bool down, bool wasDown) {
            UICanvas::UIPointer p;
            p.position = {800.0f, 450.0f};
            p.down = down;
            p.wasDown = wasDown;
            p.active = true;
            return p;
        };
        RawInputState state = phone({RawContact{1, {800.0f, 450.0f}}});
        Input::Update(RawInputState{});
        Input::Update(state);
        if (claimed) Input::SetVirtualInput(claiming({1}));
        draw(registry, pointer(true, false));
        Input::Update(RawInputState{});
        draw(registry, pointer(false, true));
        const bool clicked = registry.get<UIButtonComponent>(e).clicked || registry.get<UIButtonComponent>(e).clickPending;
        Input::Update(RawInputState{});
        return clicked;
    };
    CHECK(clicks(false));   // CONTROL
    CHECK(!clicks(true));
}

void testTheOwnershipPassLeavesAClaimedFingerToTheGame() {
    HeadlessImGui imgui;
    quietInput();
    const auto overGame = [](bool claimed) {
        entt::registry registry;
        registry.ctx().insert_or_assign(ViewportInfo{kDrawView, true});
        const entt::entity e = registry.create();
        auto& panel = registry.emplace<UIPanelComponent>(e);
        panel.anchor = UIAnchor::Center;
        panel.size = {400.0f, 400.0f};
        panel.blocksGame = true;
        Input::Update(RawInputState{});
        Input::Update(phone({RawContact{1, {800.0f, 450.0f}}}));
        if (claimed) Input::SetVirtualInput(claiming({1}));
        UISystem::ResolvePointerOwner(registry, nullptr, {800.0f, 450.0f}, true, true);
        const bool over = registry.ctx().get<ViewportInfo>().pointerOverGame;
        Input::Update(RawInputState{});
        return over;
    };
    CHECK(!overGame(false));   // CONTROL: the panel takes an ordinary finger
    CHECK(overGame(true));
}

// ---- The cameras ------------------------------------------------------------------------------------------------------------------------------------

// A thumb pushed past a stick to the edge of the view is the stick's and not a pointer at the edge: neither camera edge-scrolls, while it is down or after it has
// lifted there (a touch screen leaves the pointer where the finger was) until the pointer moves or is pressed again.
void testAThumbAtTheEdgeDoesNotScrollTheCameras() {
    quietInput();
    struct Cameras {
        entt::registry registry;
        entt::entity lens{entt::null}, rig{entt::null};
        StrategyCameraSettings settings;
        StrategyCameraState state;
        Cameras() {
            registry.ctx().insert_or_assign(ViewportInfo{{{0.0f, 0.0f}, {1920.0f, 1080.0f}}, true});
            const entt::entity stick = registry.create();
            auto& widget = registry.emplace<UIVirtualStickComponent>(stick);
            widget.axisX = "Look";   // not the cameras' pan axes: the edge alone is being asked
            widget.axisY.clear();
            const entt::entity camera = registry.create();
            auto& component = registry.emplace<CameraComponent>(camera);
            component.isPrimary = true;
            component.position = {0.0f, 50.0f, 0.0f};
            component.updateCameraVectors();
            registry.emplace<TransformComponent>(camera);
            rig = registry.create();
            registry.emplace<TransformComponent>(rig);
            auto& rts = registry.emplace<CameraRig3DComponent>(rig);
            rts.mode = CameraRigMode::Rts;
            rts.damping = 0.0f;
            rts.collision = false;
            lens = registry.create();   // the strategy camera's own, which no rig drives
            auto& strategy = registry.emplace<CameraComponent>(lens);
            strategy.position = {0.0f, 20.0f, 0.0f};
            strategy.updateCameraVectors();
            settings.panXAxis.clear();
            settings.panYAxis.clear();
        }
        glm::vec3 pivot() { return registry.get<CameraRig3DComponent>(rig).state.pivot; }
        // A frame as the app runs one (poll, widgets), then a tick (the rig) and the layer's strategy camera. Returns what the tick was handed.
        Input::TickInput frame(const RawInputState& devices, bool* strategyInView = nullptr) {
            Input::Update(devices);
            TouchControls::UpdateFromInput(registry, glm::vec4(0.0f), true);
            Input::BeginTickInput();
            CameraRig3DSystem::Update(registry, 1.0f / 60.0f);
            const Input::TickInput handed = Input::CaptureTickInput();
            Input::EndReplayedTick();
            const bool inView = StrategyCameraSystem::ReadInput(registry, registry.get<CameraComponent>(lens), state, settings).pointerInView;
            if (strategyInView != nullptr) *strategyInView = inView;
            return handed;
        }
    } cameras;

    const auto pointer = [](const glm::vec2& at) {
        RawInputState devices;
        devices.mousePosition = at;
        return devices;
    };
    const glm::vec2 edge{3.0f, 880.0f};
    bool inView = true;
    cameras.frame(pointer({900.0f, 500.0f}));
    cameras.frame(phone({RawContact{1, kStickAt}}), &inView);
    CHECK(Input::PointerClaimed() && !inView);
    const glm::vec3 still = cameras.pivot();

    Input::TickInput handed = cameras.frame(phone({RawContact{1, edge}}), &inView);
    CHECK_MSG(!inView, "the strategy camera takes the stick's thumb for a pointer at the edge");
    CHECK_MSG(cameras.pivot() == still, "the camera rig pans under the stick's thumb");
    CHECK(handed.mousePosition == Input::PointerAway());   // what a recording keeps, so a replay's tick does not pan either
    CHECK(Input::MousePosition() == edge);                 // a frame's reader still has the finger (a cursor drawn under it)

    cameras.frame(pointer(edge));                          // lifted: still listed this frame
    handed = cameras.frame(pointer(edge), &inView);        // and gone
    handed = cameras.frame(pointer(edge), &inView);
    CHECK(!Input::PointerClaimed());
    CHECK_MSG(!inView && cameras.pivot() == still && handed.mousePosition == Input::PointerAway(), "the lifted thumb leaves a pointer at the edge");

    // CONTROL: the pointer moved is the game's again, and at the edge it pans both cameras.
    handed = cameras.frame(pointer(edge + glm::vec2(0.0f, -10.0f)), &inView);
    CHECK(inView && !(cameras.pivot() == still) && handed.mousePosition == edge + glm::vec2(0.0f, -10.0f));

    // And so is a press where the thumb left it (a new finger on the world, not on a widget).
    cameras.frame(phone({RawContact{1, kStickAt}}));
    cameras.frame(phone({RawContact{1, edge}}));
    cameras.frame(pointer(edge));
    cameras.frame(pointer(edge));
    const glm::vec3 lifted = cameras.pivot();
    handed = cameras.frame(phone({RawContact{2, edge}}), &inView);
    CHECK(inView && !(cameras.pivot() == lifted) && handed.mousePosition == edge);
}

// ---- The editor's sections ------------------------------------------------------------------------------------------------------------------------

struct InspectorFrames {
    InspectorFrames(entt::registry& r, entt::entity e) : registry(r), entity(e) {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(800.0f, 4000.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
        for (int i = 0; i < 3; ++i) frame();
    }
    ~InspectorFrames() { ImGui::DestroyContext(); }
    void frame() {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(700.0f, 3900.0f));
        panel.OnImGuiRender(registry, entity);
        hovered = ImGui::GetCurrentContext()->HoveredId;
        ImGui::Render();
    }
    // Is there a widget with this label? The pointer is swept down the panel looking for it.
    bool has(const char* label) {
        const ImGuiWindow* window = ImGui::FindWindowByName("Inspector");
        const int entityKey = static_cast<int>(entt::to_integral(entity));
        const ImGuiID id = ImHashStr(label, 0, ImHashData(&entityKey, sizeof(entityKey), window ? window->ID : 0));
        for (float y = 5.0f; y < 3800.0f; y += 3.0f) {
            ImGui::GetIO().AddMousePosEvent(30.0f, y);
            frame();
            if (hovered == id) return true;
        }
        return false;
    }
    entt::registry& registry;
    entt::entity entity;
    InspectorPanel panel;
    ImGuiID hovered{0};
};

void testTheInspectorShowsTheWidgets() {
    for (const bool has : {true, false}) {
        entt::registry registry;
        const entt::entity e = registry.create();
        registry.emplace<TagComponent>(e).tag = "controls";
        if (has) {
            registry.emplace<UIVirtualStickComponent>(e);
            registry.emplace<UITouchButtonComponent>(e);
        }
        InspectorFrames inspector(registry, e);
        CHECK(inspector.has("Axis X##stick") == has);
        CHECK(inspector.has("Dead Zone##stick") == has);
        CHECK(inspector.has("Action##touchbutton") == has);
        CHECK(inspector.has("Haptic##touchbutton") == has);
    }
}

// ---- Player layouts and the edit mode ------------------------------------------------------------------------------------------------------------

void testTheOffsetFromACentreIsPlacesInverse() {
    const UIRect area{{100.0f, 50.0f}, {1700.0f, 950.0f}};
    const float scale = 0.75f;
    const float radius = 40.0f;
    const glm::vec2 centre{600.0f, 420.0f};
    for (int a = 0; a <= 8; ++a) {
        const UIAnchor anchor = static_cast<UIAnchor>(a);
        const glm::vec2 offset = TouchControls::OffsetFor(anchor, centre, radius, area, scale);
        const UIRect placed = UICanvas::Place(anchor, offset * scale, glm::vec2(2.0f * radius * scale), area);
        const glm::vec2 got = (placed.min + placed.max) * 0.5f;
        CHECK_MSG(glm::length(got - centre) < 0.01f, "anchor " + std::to_string(a));
    }
}

void testAnEditedWidgetFollowsItsFinger() {
    Rig rig;
    const entt::entity stick = rig.stick();
    const entt::entity button = rig.button();
    rig.registry.get<UITouchButtonComponent>(button).enabled = false;
    rig.registry.get<UITouchButtonComponent>(button).haptic = 0.5f;
    rig.registry.ctx().insert_or_assign(TouchControls::TouchControlSettings{true});
    const TouchControls::Placed before = rig.placedOf(stick);
    const glm::vec2 landing = before.centre + glm::vec2(30.0f, -10.0f);
    rig.frame({RawContact{1, landing}});
    CHECK(glm::length(rig.placedOf(stick).centre - before.centre) < 0.01f);   // landing moves nothing
    rig.frame({RawContact{1, landing + glm::vec2(300.0f, -200.0f)}});
    const TouchControls::Placed after = rig.placedOf(stick);
    CHECK_MSG(glm::length(after.centre - (before.centre + glm::vec2(300.0f, -200.0f))) < 0.01f, "it keeps the grip it was taken by");
    CHECK(rig.registry.get<UIVirtualStickComponent>(stick).value == glm::vec2(0.0f));
    CHECK(Input::GetAxis("MoveX") == 0.0f && Input::GetAxis("MoveY") == 0.0f);
    CHECK_MSG(Input::ContactCount() == 0, "the finger is the control's while it moves it");
    rig.frame({});
    CHECK(glm::length(rig.placedOf(stick).centre - after.centre) < 0.01f);   // it stays where it was let go

    // Dragged off every edge it stops inside the safe area.
    rig.insets = {40.0f, 30.0f, 20.0f, 10.0f};
    rig.frame({RawContact{2, rig.placedOf(stick).centre}});
    rig.frame({RawContact{2, glm::vec2(-5000.0f, -5000.0f)}});
    CHECK(glm::length(rig.placedOf(stick).centre - glm::vec2(40.0f + before.radius, 30.0f + before.radius)) < 0.01f);
    rig.frame({RawContact{2, glm::vec2(9000.0f, 9000.0f)}});
    CHECK(glm::length(rig.placedOf(stick).centre - glm::vec2(1900.0f - before.radius, 1070.0f - before.radius)) < 0.01f);
    rig.frame({});

    // A disabled button is moved too, and no haptic fires; an action is never written.
    rig.insets = glm::vec4(0.0f);
    const glm::vec2 at = rig.placedOf(button).centre;
    rig.frame({RawContact{3, at}});
    rig.frame({RawContact{3, at - glm::vec2(100.0f, 0.0f)}});
    CHECK(glm::length(rig.placedOf(button).centre - (at - glm::vec2(100.0f, 0.0f))) < 0.01f);
    CHECK(!Input::IsDown("Jump"));
    rig.frame({});

    // A HUD element above keeps its finger here too.
    rig.blocked = [](const glm::vec2&, int32_t, int32_t) { return true; };
    const glm::vec2 held = rig.placedOf(button).centre;
    rig.frame({RawContact{4, held}});
    rig.frame({RawContact{4, held - glm::vec2(100.0f, 0.0f)}});
    CHECK(glm::length(rig.placedOf(button).centre - held) < 0.01f);

    // CONTROL: without the edit mode nothing moves and the stick writes.
    Rig play;
    const entt::entity s = play.stick();
    const glm::vec2 c = play.placedOf(s).centre;
    play.frame({RawContact{1, c}});
    play.frame({RawContact{1, c + glm::vec2(500.0f, 0.0f)}});
    CHECK(glm::length(play.placedOf(s).centre - c) < 0.01f);
    CHECK(Input::GetAxis("MoveX") > 0.9f);
}

// The layout editor's resizing (HU14): a second finger pinches the widget the first one holds, when the game asks.
void testAPinchResizesTheHeldWidgetWhenAsked() {
    Rig rig;
    const entt::entity stick = rig.stick();
    const entt::entity button = rig.button();
    rig.registry.ctx().insert_or_assign(TouchControls::TouchControlSettings{true, true});
    const TouchControls::Placed before = rig.placedOf(stick);
    CHECK(TouchControls::Selected(rig.registry) == entt::null);
    rig.frame({RawContact{1, before.centre}});
    CHECK(TouchControls::Selected(rig.registry) == stick);
    const glm::vec2 second = before.centre + glm::vec2(300.0f, 0.0f);   // on nothing
    rig.frame({RawContact{1, before.centre}, RawContact{2, second}});
    CHECK_MSG(rig.placedOf(stick).radius == 140.0f, "landing resizes nothing");
    CHECK_MSG(Input::ContactCount() == 0, "the second finger is the editor's too");
    rig.frame({RawContact{1, before.centre}, RawContact{2, before.centre + glm::vec2(450.0f, 0.0f)}});
    CHECK(std::abs(rig.placedOf(stick).radius - 210.0f) < 0.01f);
    CHECK(std::abs(rig.registry.get<UIVirtualStickComponent>(stick).knobRadius - 90.0f) < 0.01f);
    CHECK_MSG(glm::length(rig.placedOf(stick).centre - glm::vec2(210.0f, 870.0f)) < 0.01f, "about its finger, and no further than the edge");
    rig.frame({RawContact{1, before.centre}, RawContact{2, before.centre + glm::vec2(5000.0f, 0.0f)}});
    CHECK(rig.placedOf(stick).radius == TouchControls::kMaxRadius);
    rig.frame({RawContact{1, before.centre}, RawContact{2, before.centre + glm::vec2(1.0f, 0.0f)}});
    CHECK(rig.placedOf(stick).radius == TouchControls::kMinRadius);
    rig.frame({RawContact{1, before.centre}, RawContact{2, second}});
    CHECK(std::abs(rig.placedOf(stick).radius - 140.0f) < 0.01f);
    // The second finger lifts: the size stays and the first finger still drags.
    rig.frame({RawContact{1, before.centre}});
    rig.frame({RawContact{1, before.centre + glm::vec2(400.0f, -100.0f)}});
    CHECK(std::abs(rig.placedOf(stick).radius - 140.0f) < 0.01f);
    CHECK(glm::length(rig.placedOf(stick).centre - (before.centre + glm::vec2(400.0f, -100.0f))) < 0.01f);
    rig.frame({});
    // Selected stays after the fingers lift, for a screen's own + and - buttons; it is nothing outside the edit mode.
    CHECK(TouchControls::Selected(rig.registry) == stick);
    rig.frame({RawContact{3, rig.placedOf(button).centre}});
    CHECK(TouchControls::Selected(rig.registry) == button);
    rig.frame({});
    rig.registry.ctx().insert_or_assign(TouchControls::TouchControlSettings{});
    rig.frame({});
    CHECK(TouchControls::Selected(rig.registry) == entt::null);

    // CONTROL: a layout screen that did not ask: the second finger is the game's and nothing is resized.
    Rig plain;
    const entt::entity s = plain.stick();
    plain.registry.ctx().insert_or_assign(TouchControls::TouchControlSettings{true});
    const glm::vec2 c = plain.placedOf(s).centre;
    plain.frame({RawContact{1, c}});
    plain.frame({RawContact{1, c}, RawContact{2, c + glm::vec2(300.0f, 0.0f)}});
    plain.frame({RawContact{1, c}, RawContact{2, c + glm::vec2(450.0f, 0.0f)}});
    CHECK(plain.placedOf(s).radius == 140.0f && Input::ContactCount() == 1);
    plain.frame({});

    // CONTROL: a finger on a HUD element that takes the tap (the screen's "Done") is not a pinch.
    Rig under;
    const entt::entity u = under.stick();
    under.registry.ctx().insert_or_assign(TouchControls::TouchControlSettings{true, true});
    under.blocked = [](const glm::vec2& point, int32_t, int32_t) { return point.x > 700.0f; };
    const glm::vec2 at = under.placedOf(u).centre;
    under.frame({RawContact{1, at}});
    under.frame({RawContact{1, at}, RawContact{2, glm::vec2(900.0f, 500.0f)}});
    under.frame({RawContact{1, at}, RawContact{2, glm::vec2(1200.0f, 500.0f)}});
    CHECK(under.placedOf(u).radius == 140.0f && Input::ContactCount() == 1);
    under.frame({});
}

// Resize about the centre, and back to what the scene authored.
void testResizeAndReset() {
    Rig rig;
    const entt::entity stick = rig.stick();
    const entt::entity button = rig.button();
    rig.registry.get<UITouchButtonComponent>(button).anchor = UIAnchor::BottomCenter;
    const std::vector<TouchControls::ControlPlacement> authored = TouchControls::CurrentLayout(rig.registry);
    const glm::vec2 stickAt = rig.placedOf(stick).centre;
    const glm::vec2 buttonAt = rig.placedOf(button).centre;
    CHECK_EQ(TouchControls::ResetLayout(rig.registry), 0);

    CHECK(TouchControls::Resize(rig.registry, stick, 200.0f));
    CHECK(TouchControls::Resize(rig.registry, button, 40.0f));
    CHECK(rig.placedOf(stick).radius == 200.0f && rig.placedOf(button).radius == 40.0f);
    CHECK(glm::length(rig.placedOf(stick).centre - stickAt) < 0.01f);
    CHECK_MSG(std::abs(rig.placedOf(button).centre.x - buttonAt.x) < 0.01f, "a centred axis keeps its offset");
    CHECK(std::abs(rig.placedOf(button).centre.y - buttonAt.y) < 0.01f);
    CHECK(std::abs(rig.registry.get<UIVirtualStickComponent>(stick).knobRadius - 60.0f * 200.0f / 140.0f) < 0.01f);
    CHECK_MSG(TouchControls::Resize(rig.registry, stick, 300.0f) && rig.registry.get<UIVirtualStickComponent>(stick).offset == glm::vec2(0.0f),
              "a widget at its edge grows inward");
    CHECK(TouchControls::Resize(rig.registry, stick, 200.0f));
    CHECK(!TouchControls::Resize(rig.registry, rig.registry.create(), 100.0f));
    CHECK(!TouchControls::Resize(rig.registry, stick, std::numeric_limits<float>::quiet_NaN()));
    CHECK(TouchControls::Resize(rig.registry, stick, -5.0f) && rig.placedOf(stick).radius == TouchControls::kMinRadius);
    CHECK(TouchControls::Resize(rig.registry, stick, 200.0f));

    // The knob is saved with a resized stick, and only then.
    const std::vector<TouchControls::ControlPlacement> mine = TouchControls::CurrentLayout(rig.registry);
    CHECK(!mine.empty() && mine.front().stick && mine.front().knob > 0.0f);
    CHECK(mine.size() == 2 && mine[1].knob == 0.0f);
    CHECK(!authored.empty() && authored.front().knob == 0.0f);
    const Json::Value json = TouchControls::LayoutToJson(mine);
    const auto parsed = TouchControls::LayoutFromJson(json);
    CHECK(parsed && *parsed == mine);
    Rig other;
    const entt::entity s = other.stick();
    CHECK(parsed && TouchControls::ApplyLayout(other.registry, *parsed) == 1);
    CHECK(other.registry.get<UIVirtualStickComponent>(s).knobRadius == rig.registry.get<UIVirtualStickComponent>(stick).knobRadius);
    CHECK(TouchControls::ResetLayout(other.registry) == 1 && other.registry.get<UIVirtualStickComponent>(s).knobRadius == 60.0f);
    CHECK(other.registry.get<UIVirtualStickComponent>(s).radius == 140.0f);

    CHECK_EQ(TouchControls::ResetLayout(rig.registry), 2);
    CHECK(TouchControls::CurrentLayout(rig.registry) == authored);
    CHECK(rig.registry.get<UIVirtualStickComponent>(stick).knobRadius == 60.0f);
    CHECK_EQ(TouchControls::ResetLayout(rig.registry), 0);

    // A drag is undone by the reset too.
    rig.registry.ctx().insert_or_assign(TouchControls::TouchControlSettings{true});
    rig.frame({RawContact{1, stickAt}});
    rig.frame({RawContact{1, stickAt + glm::vec2(300.0f, -200.0f)}});
    rig.frame({});
    CHECK(glm::length(rig.placedOf(stick).centre - stickAt) > 100.0f);
    CHECK_EQ(TouchControls::ResetLayout(rig.registry), 1);
    CHECK(TouchControls::CurrentLayout(rig.registry) == authored);
}

// The selected widget is ringed, on a layout screen that resizes.
void testTheSelectedWidgetIsRinged() {
    HeadlessImGui imgui;
    const auto verticesWith = [](bool resize) {
        Rig rig;
        rig.view = kDrawView;
        rig.scale = 900.0f / 1080.0f;
        const entt::entity button = rig.button();
        rig.registry.ctx().insert_or_assign(TouchControls::TouchControlSettings{true, resize});
        const glm::vec2 at = rig.placedOf(button).centre;
        rig.frame({RawContact{1, at}});
        rig.frame({});
        return draw(rig.registry).vertices.size();
    };
    CHECK(verticesWith(true) > verticesWith(false));
}

void testChangingTheModeLetsGo() {
    Rig rig;
    const entt::entity stick = rig.stick();
    const glm::vec2 c = rig.placedOf(stick).centre;
    rig.frame({RawContact{1, c}});
    rig.frame({RawContact{1, c + glm::vec2(100.0f, 0.0f)}});
    CHECK(Input::GetAxis("MoveX") > 0.5f);
    rig.registry.ctx().insert_or_assign(TouchControls::TouchControlSettings{true});
    rig.frame({RawContact{1, c + glm::vec2(100.0f, 0.0f)}});
    CHECK(rig.registry.get<UIVirtualStickComponent>(stick).contact == -1);
    CHECK(Input::GetAxis("MoveX") == 0.0f);
    CHECK_MSG(glm::length(rig.placedOf(stick).centre - c) < 0.01f, "a held stick is not dragged by switching modes");
}

void testALayoutRoundTripsThroughTheSettings() {
    Rig rig;
    const entt::entity move = rig.stick();
    const entt::entity jump = rig.button();
    const entt::entity second = rig.button();
    rig.registry.get<UITouchButtonComponent>(second).anchor = UIAnchor::TopRight;
    const std::vector<TouchControls::ControlPlacement> authored = TouchControls::CurrentLayout(rig.registry);
    CHECK_EQ(authored.size(), 3u);

    auto& stick = rig.registry.get<UIVirtualStickComponent>(move);
    stick.offset = {300.0f, 120.0f};
    stick.anchor = UIAnchor::BottomCenter;
    stick.radius = 180.0f;
    rig.registry.get<UITouchButtonComponent>(second).offset = {5.0f, 7.0f};
    const std::vector<TouchControls::ControlPlacement> mine = TouchControls::CurrentLayout(rig.registry);

    PlayerSettings settings;
    CHECK(settings.SetExtra("TouchControls", TouchControls::LayoutToJson(mine)));
    std::string text;
    CHECK(settings.Serialize(text));
    PlayerSettings loaded;
    LoadReport report;
    CHECK(loaded.Parse(text, report));
    const Json::Value* kept = loaded.Extra("TouchControls");
    CHECK(kept != nullptr);
    const auto parsed = kept != nullptr ? TouchControls::LayoutFromJson(*kept) : std::nullopt;
    CHECK(parsed && *parsed == mine);

    // Applied to the scene as authored, the player's layout comes back.
    stick.offset = authored[0].offset;
    stick.anchor = authored[0].anchor;
    stick.radius = 140.0f;
    rig.registry.get<UITouchButtonComponent>(second).offset = glm::vec2(60.0f);
    CHECK(TouchControls::CurrentLayout(rig.registry) == authored);
    CHECK(parsed && TouchControls::ApplyLayout(rig.registry, *parsed) == 3);
    CHECK(TouchControls::CurrentLayout(rig.registry) == mine);
    CHECK_MSG(rig.registry.get<UITouchButtonComponent>(second).offset == glm::vec2(5.0f, 7.0f) &&
                  rig.registry.get<UITouchButtonComponent>(jump).offset == glm::vec2(60.0f),
              "two buttons of one name keep their own places");

    // CONTROLS: another name is not applied; a value that is not a layout is none; a broken entry is skipped.
    rig.registry.get<UIVirtualStickComponent>(move).name = "other";
    CHECK(parsed && TouchControls::ApplyLayout(rig.registry, *parsed) == 2);
    CHECK(!TouchControls::LayoutFromJson(Json::Value(3.0)));
    Json::Value bad;
    CHECK(Json::Parse(R"({"Widgets": [{"Kind": "stick", "Name": "a", "Anchor": 99, "Offset": [1, 2], "Radius": 10},
                                      {"Kind": "stick", "Name": "", "Anchor": 0, "Offset": [1, 2], "Radius": 10},
                                      {"Kind": "lever", "Name": "b", "Anchor": 0, "Offset": [1, 2], "Radius": 10},
                                      {"Kind": "button", "Name": "c", "Anchor": 0, "Offset": [1], "Radius": 10},
                                      {"Kind": "button", "Name": "d", "Anchor": 0, "Offset": [1, 2], "Radius": -1},
                                      {"Kind": "button", "Name": "ok", "Anchor": 4, "Offset": [1, 2], "Radius": 10}]})", bad, text));
    const auto kept6 = TouchControls::LayoutFromJson(bad);
    CHECK(kept6 && kept6->size() == 1 && kept6->front().name == "ok");
}

// ---- A source that speaks at any point of the frame ------------------------------------------------------------------------------------------------------

// A layer's only hooks are OnFixedUpdate (inside a tick) and OnUpdate (after the ticks), so a word said there must not give a tick an edge it already had.
void testAWordSaidAfterTheTicksAddsNoSecondEdge() {
    quietInput();
    Input::BindActionKey("Jump", Key::Space);
    Input::Update(RawInputState{});
    RawInputState space;
    space.keys[Key::Space] = true;
    int presses = 0, releases = 0, fired = 0, unfired = 0;
    // One frame with one tick, the way the driver runs it: the devices, the tick's input, the end of the tick, then a layer's OnUpdate.
    const auto frame = [&](const RawInputState& devices, const VirtualInput& said) {
        Input::Update(devices);
        Input::BeginTickInput();
        presses += Input::TickWasPressed("Jump") ? 1 : 0;
        releases += Input::TickWasReleased("Jump") ? 1 : 0;
        fired += Input::TickWasPressed("Fire") ? 1 : 0;
        unfired += Input::TickWasReleased("Fire") ? 1 : 0;
        Input::EndReplayedTick();
        Input::SetVirtualInput(said);
    };
    frame(space, {});                 // the key goes down
    frame(space, {});
    frame(RawInputState{}, {});       // and up
    frame(RawInputState{}, {});
    frame(RawInputState{}, {});
    CHECK_EQ(presses, 1);
    CHECK_EQ(releases, 1);

    // What the call itself changes is one edge too: a source that takes hold, keeps hold and lets go.
    frame(space, holding({"Fire"}));
    frame(space, holding({"Fire"}));
    frame(RawInputState{}, holding({}));
    frame(RawInputState{}, holding({}));
    frame(RawInputState{}, holding({}));
    CHECK_EQ(presses, 2);
    CHECK_EQ(releases, 2);
    CHECK_EQ(fired, 1);
    CHECK_EQ(unfired, 1);

    // The frame's own queries follow the word at once, and last frame's level is still what they compare against.
    Input::Update(space);
    Input::BeginTickInput();
    Input::EndReplayedTick();
    Input::SetVirtualInput(holding({"Fire"}));
    CHECK(Input::IsDown("Fire") && Input::WasPressed("Fire") && Input::WasPressed("Jump"));
    Input::BeginTickInput();
    CHECK_MSG(!Input::TickWasPressed("Jump") && Input::TickWasPressed("Fire"), "the second tick of the frame: only what the word added");
    Input::EndReplayedTick();

    // Said before any tick, with a claim: the same as it was.
    Input::Update(RawInputState{});
    Input::SetVirtualInput(holding({}));
    Input::BeginTickInput();
    CHECK(Input::TickWasReleased("Fire") && Input::TickWasReleased("Jump") && !Input::TickWasPressed("Fire"));
    Input::EndReplayedTick();
}

// A tick reads one input from its first line to its last: what it is told while it runs is the next tick's.
void testAWordSaidInsideATickIsHeardByTheNext() {
    quietInput();
    Input::Update(phone({RawContact{4, {10, 10}}}));
    Input::BeginTickInput();
    const Input::TickInput before = Input::CaptureTickInput();
    VirtualInput said = holding({"Fire"}, {{"MoveX", 0.5f}});
    said.claimedContacts = {4};
    Input::SetVirtualInput(said);
    CHECK_MSG(!Input::IsDown("Fire") && !Input::WasPressed("Fire") && Input::GetAxis("MoveX") == 0.0f && Input::ContactCount() == 1,
              "the tick in progress is not changed under its feet");
    CHECK(Input::CaptureTickInput().down == before.down && Input::CaptureTickInput().axes == before.axes);
    Input::EndReplayedTick();

    Input::BeginTickInput();   // the next tick of the same frame
    CHECK(Input::IsDown("Fire") && Input::TickWasPressed("Fire"));
    CHECK_NEAR(Input::GetAxis("MoveX"), 0.5f);
    CHECK(Input::ContactCount() == 0 && Input::ContactClaimed(4));
    Input::SetVirtualInput(said);   // said again, every tick
    Input::EndReplayedTick();
    Input::BeginTickInput();
    CHECK(Input::IsDown("Fire") && !Input::TickWasPressed("Fire") && !Input::TickWasReleased("Fire"));
    Input::SetVirtualInput(holding({}));   // let go, by the last tick of the frame
    Input::EndReplayedTick();

    Input::Update(phone({RawContact{4, {10, 10}}}));   // the next frame hears it
    Input::BeginTickInput();
    CHECK(!Input::IsDown("Fire") && Input::TickWasReleased("Fire") && !Input::TickWasPressed("Fire"));
    CHECK_NEAR(Input::GetAxis("MoveX"), 0.0f);
    Input::SetVirtualInput(holding({"Stale"}));
    Input::EndReplayedTick();

    // The newest word is the one that counts: after the ticks, it replaces what the tick said.
    Input::SetVirtualInput(holding({"Fresh"}));
    CHECK(Input::IsDown("Fresh") && !Input::IsDown("Stale"));
    Input::Update(RawInputState{});
    Input::BeginTickInput();
    CHECK(Input::TickWasPressed("Fresh") && !Input::TickWasPressed("Stale") && !Input::IsDown("Stale"));
    Input::EndReplayedTick();
}

// A frame whose input is discarded (a pause menu, the editor) delivers nothing to a later tick, whenever the source speaks on it.
void testADiscardedFrameHearsNothingLate() {
    quietInput();
    Input::BindActionKey("Jump", Key::Space);
    Input::Update(RawInputState{});
    RawInputState space;
    space.keys[Key::Space] = true;
    const auto paused = [](const RawInputState& devices, const VirtualInput& said) {
        Input::Update(devices);
        Input::DiscardPendingTickInput();
        Input::SetVirtualInput(said);
    };
    const auto resumed = [](const RawInputState& devices = RawInputState{}) {
        Input::Update(devices);
        Input::BeginTickInput();
    };
    paused(space, {});
    paused(RawInputState{}, {});
    resumed();
    CHECK_MSG(!Input::TickWasPressed("Jump") && !Input::TickWasReleased("Jump"), "a key pressed and let go in a pause menu");
    Input::EndReplayedTick();

    paused(RawInputState{}, holding({"Fire"}));   // the source takes hold while paused: held afterwards, and no press
    CHECK(Input::IsDown("Fire"));
    resumed();
    CHECK(Input::IsDown("Fire") && !Input::TickWasPressed("Fire"));
    Input::EndReplayedTick();

    paused(RawInputState{}, holding({}));   // and lets go while paused: up, and no release
    resumed();
    CHECK(!Input::IsDown("Fire") && !Input::TickWasReleased("Fire"));
    Input::EndReplayedTick();

    resumed(space);   // CONTROL: the next frame's press is heard
    CHECK(Input::TickWasPressed("Jump"));
    Input::EndReplayedTick();
}

// The driver says where a tick ends: a word from OnFixedUpdate waits for the next tick, one from OnUpdate (after the ticks) is heard at once.
class SpeakingLayer final : public EngineLayer {
public:
    const char* Name() const override { return "speaking"; }
    void OnFixedUpdate(entt::registry&, float) override {
        downInTick.push_back(Input::IsDown("Say"));
        pressedInTick.push_back(Input::TickWasPressed("Say"));
        Input::SetVirtualInput(holding({"Say"}));
        stillInTick.push_back(Input::IsDown("Say"));
    }
    void OnUpdate(entt::registry&, float) override {
        Input::SetVirtualInput(holding({"Say", "Told"}));
        heardInUpdate.push_back(Input::IsDown("Told"));
    }
    std::vector<bool> downInTick, pressedInTick, stillInTick, heardInUpdate;
};

void testTheDriverEndsTheTickItBegan() {
    quietInput();
    Application::ClearQuitRequest();
    {
        entt::registry scene;
        CHECK(SceneSerializer::Serialize(scene, (std::filesystem::temp_directory_path() / "supersonic_test_touch_speaking.scene").generic_string()).ok);
    }
    LaunchOptions options;
    options.headless = true;
    options.scenePath = (std::filesystem::temp_directory_path() / "supersonic_test_touch_speaking.scene").generic_string();
    options.maxFrames = 3;
    options.fixedDelta = 1.0f / 60.0f;
    GameManifest manifest;
    SimulationHost host(options, &manifest);
    auto owned = std::make_unique<SpeakingLayer>();
    SpeakingLayer& layer = *owned;
    host.PushLayer(std::move(owned));
    host.RunFrames(3);
    CHECK_EQ(layer.downInTick.size(), std::size_t{3});
    CHECK_EQ(layer.heardInUpdate.size(), std::size_t{3});
    if (layer.downInTick.size() != 3 || layer.heardInUpdate.size() != 3) return;
    CHECK_MSG(!layer.downInTick[0] && !layer.stillInTick[0], "the first tick has heard nothing and hears nothing from itself");
    CHECK(layer.heardInUpdate[0]);                                       // the tick is over: said after it, heard at once
    CHECK(layer.downInTick[1] && layer.pressedInTick[1]);
    CHECK(layer.downInTick[2] && !layer.pressedInTick[2]);               // and pressed once
    quietInput();
}

void runTests() {
    const ::test::OwnTempFolder ownTemp("touch");
    testSwipes();
    testPinchAndTurn();
    testHoldsCountTicks();
    testDoubleTapsCountTicks();
    testPhasesComeFromTheTicks();
    testUnitsFollowTheView();
    testFromInputInATick();
    testRecordedContactsReplayTheSameGestures();
    testVirtualActionsAreLikeKeys();
    testVirtualAndDeviceHoldTogether();
    testVirtualAxesTakeTheStronger();
    testApplyMapKeepsTheSourceAndClearDropsIt();
    testNamesAFileCannotHoldAreIgnored();
    testTwoSourcesDoNotOverwriteEachOther();
    testVirtualInputReplaysFromTheFile();
    testAClaimedFingerIsHidden();
    testTheClaimedPointerDoesNotFire();
    testMovementBeforeAClaimIsKept();
    testPlacement();
    testStickValueShape();
    testTheStickWritesItsAxes();
    testTheButtonHoldsItsAction();
    testOneFingerOneWidget();
    testAHeldWidgetCoversWhatIsUnderIt();
    testALiftSeenByNoWidgetStillReleases();
    testOverlapGoesToTheOneOnTop();
    testWhatReleasesAWidget();
    testWhatIsNotCaptured();
    testABlockingElementAboveWins();
    testAHiddenSceneDoesNotTouchAGamesInput();
    testTheWidgetsAreSavedWithTheScene();
    testWidgetsAreDrawnWhereAFingerFindsThem();
    testAHudButtonUnderAClaimedFingerDoesNotPress();
    testTheOwnershipPassLeavesAClaimedFingerToTheGame();
    testAThumbAtTheEdgeDoesNotScrollTheCameras();
    testTheInspectorShowsTheWidgets();
    testTheOffsetFromACentreIsPlacesInverse();
    testAnEditedWidgetFollowsItsFinger();
    testAPinchResizesTheHeldWidgetWhenAsked();
    testResizeAndReset();
    testTheSelectedWidgetIsRinged();
    testChangingTheModeLetsGo();
    testALayoutRoundTripsThroughTheSettings();
    testAWordSaidAfterTheTicksAddsNoSecondEdge();
    testAWordSaidInsideATickIsHeardByTheNext();
    testADiscardedFrameHearsNothingLate();
    testTheDriverEndsTheTickItBegan();
}

}   // namespace

// The layout screen's resize and reset bring the count to 417.
TEST_MAIN("test_touch", 417)

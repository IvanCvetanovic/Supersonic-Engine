// Tests for recording a run's input and reading it back.
//
// What was impossible before: sending somebody a bug. A run was already
// reproducible given a scene and a tick count - that is what StateHash proves -
// but a run is also everything the player did, and that had nowhere to be
// written down. So a bug could only be described, which is the thing
// determinism was supposed to stop being necessary.
//
// Two properties carry the whole file and both are easy to get wrong in a way
// that still looks like it works. Levels persist between ticks and edges do
// not: a format that carried a press the way it carries a key-down would report
// one keystroke on every following tick, undoing in the file the latch that
// exists to give a keypress to exactly one tick. And floats are written as
// their bits, because nothing in this repository writes a decimal float that
// reads back bit-identical - a recorded axis would not be the value the tick
// saw, and the replay would diverge for a reason that is not a bug in anything.

#include "TestHarness.hpp"

#include "core/InputRecording.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/Log.hpp"
#include "core/NavSystem.hpp"
#include "core/RandomService.hpp"
#include "core/RecordingSession.hpp"
#include "core/SceneLoadInfo.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationClock.hpp"
#include "core/StateHash.hpp"
#include "core/UIInput.hpp"
#include "core/Input.hpp"
#include "core/ViewportInfo.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <exception>
#include <initializer_list>
#include <sstream>
#include <string>
#include <vector>

#if defined(__linux__)
#include <sys/resource.h>
#endif

using namespace Supersonic;

namespace {

namespace fs = std::filesystem;

fs::path scratchDirectory() {
    return fs::temp_directory_path() / "supersonic_replay_test";
}

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

// A recording of `count` ticks with nothing in them, to hang a case off.
InputRecording emptyRun(size_t count) {
    InputRecording recording;
    recording.scenePath = "assets/scenes/MainScene.scene";
    recording.fixedDelta = 1.0f / 60.0f;
    recording.ticks.assign(count, Input::TickInput{});
    return recording;
}

// Write it, read it back, and insist the read succeeded. Returns the parsed
// value so a case can compare against what it put in.
InputRecording roundTrip(const InputRecording& original) {
    const std::string text = InputRecording::Write(original);
    InputRecording parsed = InputRecording::Parse(text, "roundtrip");
    CHECK_MSG(parsed.ok, "a recording this file wrote must parse: " + parsed.error);
    return parsed;
}

bool sameTick(const Input::TickInput& a, const Input::TickInput& b) { return a == b; }

} // namespace

static void testAnEmptyRunSurvivesTheRoundTrip() {
    // The degenerate case first, because the delta encoding means a run where
    // nothing happens writes no tick lines at all - so this is also the test
    // that the tick COUNT survives on its own, with no data to infer it from.
    const InputRecording original = emptyRun(120);
    const InputRecording parsed = roundTrip(original);

    CHECK_EQ(parsed.ticks.size(), size_t{120});
    CHECK_MSG(parsed.scenePath == original.scenePath, "the scene came back");
    CHECK_MSG(bitsOf(parsed.fixedDelta) == bitsOf(original.fixedDelta),
              "and the step, to the bit");
}

static void testEveryTickComesBackExactlyAsItWentIn() {
    InputRecording original = emptyRun(6);

    original.ticks[0].down = { "Fire" };
    original.ticks[0].pressed = { "Fire" };
    original.ticks[0].axes = { { "MoveX", 1.0f }, { "MoveY", -1.0f } };
    original.ticks[0].mouseDelta = glm::vec2(3.5f, -2.25f);

    original.ticks[1].down = { "Fire" };
    original.ticks[1].axes = { { "MoveX", 1.0f }, { "MoveY", -1.0f } };

    original.ticks[2].down = { "Fire", "Jump" };
    original.ticks[2].pressed = { "Jump" };
    original.ticks[2].axes = { { "MoveX", 0.0f }, { "MoveY", -1.0f } };

    original.ticks[3].axes = { { "MoveX", 0.0f }, { "MoveY", -1.0f } };
    original.ticks[3].released = { "Fire", "Jump" };

    original.ticks[4].axes = { { "MoveX", 0.0f }, { "MoveY", -1.0f } };
    original.ticks[4].clicked = { 7, 12 };

    original.ticks[5].axes = { { "MoveX", 0.0f }, { "MoveY", -1.0f } };

    const InputRecording parsed = roundTrip(original);
    CHECK_EQ(parsed.ticks.size(), original.ticks.size());

    for (size_t i = 0; i < original.ticks.size() && i < parsed.ticks.size(); ++i) {
        CHECK_MSG(sameTick(original.ticks[i], parsed.ticks[i]),
                  "tick " + std::to_string(i) + " came back different");
    }
}

static void testALevelCarriesAndAnEdgeDoesNot() {
    // THE ONE THE FORMAT TURNS ON. A tick that writes no line inherits the
    // previous tick's held keys and axis values, and inherits none of its
    // edges. Getting the second half wrong is the dangerous one, because the
    // recording would still parse, still have the right number of ticks, and
    // report one keypress as a hundred and eighty.
    InputRecording original = emptyRun(4);

    original.ticks[0].down = { "Fire" };
    original.ticks[0].pressed = { "Fire" };
    // Ticks 1..3 hold Fire and press nothing.
    for (size_t i = 1; i < 4; ++i) original.ticks[i].down = { "Fire" };

    const InputRecording parsed = roundTrip(original);
    CHECK_EQ(parsed.ticks.size(), size_t{4});
    if (parsed.ticks.size() != 4) return;

    CHECK_MSG(parsed.ticks[0].pressed.size() == 1, "the press is on the tick that made it");
    for (size_t i = 1; i < 4; ++i) {
        CHECK_MSG(parsed.ticks[i].down.size() == 1,
                  "tick " + std::to_string(i) + " still holds the key");
        CHECK_MSG(parsed.ticks[i].pressed.empty(),
                  "but tick " + std::to_string(i) + " did not press it again");
    }

    // And the file really is small, which is the reason for the encoding rather
    // than a nice-to-have: three of the four ticks write no line.
    const std::string text = InputRecording::Write(original);
    size_t tickLines = 0;
    size_t start = 0;
    while ((start = text.find("\nt ", start)) != std::string::npos) {
        ++tickLines;
        ++start;
    }
    CHECK_MSG(tickLines == 1,
              "only the tick that changed something is written, got " + std::to_string(tickLines));
}

static void testHoldingAKeyForThreeSecondsIsTwoLines() {
    // The saving, stated as the thing it is for. A player holding a movement
    // key at 60 Hz for three seconds is one line when it goes down and one when
    // it comes up, not a hundred and eighty.
    InputRecording original = emptyRun(200);
    for (size_t i = 10; i < 190; ++i) original.ticks[i].down = { "MoveForward" };

    const std::string text = InputRecording::Write(original);
    size_t tickLines = 0;
    size_t start = 0;
    while ((start = text.find("\nt ", start)) != std::string::npos) {
        ++tickLines;
        ++start;
    }
    CHECK_MSG(tickLines == 2, "down and up, got " + std::to_string(tickLines) + " lines");

    const InputRecording parsed = roundTrip(original);
    CHECK_MSG(parsed.ticks[9].down.empty(), "not held before it was pressed");
    CHECK_MSG(parsed.ticks[10].down.size() == 1, "held from the tick it went down");
    CHECK_MSG(parsed.ticks[189].down.size() == 1, "still held on the last tick of the hold");
    CHECK_MSG(parsed.ticks[190].down.empty(), "and let go after");
}

static void testFloatsComeBackToTheBit() {
    // Nothing in this repository writes a decimal float that reads back
    // bit-identical - ComponentCodec uses the iostream default of six
    // significant digits. A recorded axis written that way is not the value the
    // tick saw, so the replay diverges for a reason that is not a bug in
    // anything, and the divergence is tiny and intermittent, which is the worst
    // kind to go looking for.
    const float values[] = {
        0.0f,
        -0.0f,
        1.0f,
        -1.0f,
        0.1f,                       // not representable, and six digits loses it
        1.0f / 3.0f,
        0.18f,                      // the stick deadzone
        3.4028234663852886e+38f,    // FLT_MAX
        1.1754943508222875e-38f,    // the smallest normal
        1.4012984643e-45f,          // a denormal
        123456.789f,
    };

    InputRecording original = emptyRun(sizeof(values) / sizeof(values[0]));
    for (size_t i = 0; i < original.ticks.size(); ++i) {
        original.ticks[i].axes = { { "Value", values[i] } };
        original.ticks[i].mouseDelta = glm::vec2(values[i], -values[i]);
    }

    const InputRecording parsed = roundTrip(original);
    CHECK_EQ(parsed.ticks.size(), original.ticks.size());

    for (size_t i = 0; i < original.ticks.size() && i < parsed.ticks.size(); ++i) {
        CHECK_MSG(parsed.ticks[i].axes.size() == 1, "the axis is there");
        if (parsed.ticks[i].axes.size() != 1) continue;

        CHECK_MSG(bitsOf(parsed.ticks[i].axes[0].second) == bitsOf(values[i]),
                  "axis " + std::to_string(i) + " changed its bits on the way through");
        CHECK_MSG(bitsOf(parsed.ticks[i].mouseDelta.x) == bitsOf(values[i]),
                  "and so did the mouse delta at " + std::to_string(i));
    }
}

static void testANegativeZeroStaysNegative() {
    // Pedantic and cheap, and it caught a real one: the writer skipped a mouse
    // delta whose components compared equal to zero, and negative zero does.
    // The file promises bit-exactness in exactly one place and this was the
    // case where it would not have held.
    InputRecording original = emptyRun(1);
    original.ticks[0].mouseDelta = glm::vec2(-0.0f, 0.0f);

    const InputRecording parsed = roundTrip(original);
    CHECK_MSG(bitsOf(parsed.ticks[0].mouseDelta.x) == bitsOf(-0.0f),
              "negative zero is a different float and must survive as one");
}

static void testAnActionNameWithASpaceIsFine() {
    // Nothing stops a game binding "Move Left", and a format that split names
    // on whitespace would turn that into two actions and an index nobody can
    // resolve. Names go one per line, rest-of-line, so this cannot happen.
    InputRecording original = emptyRun(2);
    original.ticks[0].down = { "Move Left" };
    original.ticks[0].axes = { { "Look X", 0.5f } };
    original.ticks[1].down = { "Move Left" };
    original.ticks[1].axes = { { "Look X", 0.5f } };

    const InputRecording parsed = roundTrip(original);
    CHECK_MSG(parsed.ticks[0].down.size() == 1 && parsed.ticks[0].down[0] == "Move Left",
              "the action name survived with its space");
    CHECK_MSG(parsed.ticks[1].axes.size() == 1 && parsed.ticks[1].axes[0].first == "Look X",
              "and so did the axis name");
}

static void testCheckpointsSurviveAndStayInOrder() {
    InputRecording original = emptyRun(180);
    original.checkpoints = { { 0, 0x0123456789abcdefull },
                             { 60, 0xfedcba9876543210ull },
                             { 120, 1ull },
                             { 180, 0ull } };

    const InputRecording parsed = roundTrip(original);
    CHECK_EQ(parsed.checkpoints.size(), size_t{4});
    if (parsed.checkpoints.size() != 4) return;

    for (size_t i = 0; i < 4; ++i) {
        CHECK_MSG(parsed.checkpoints[i].tick == original.checkpoints[i].tick,
                  "checkpoint " + std::to_string(i) + " kept its tick");
        CHECK_MSG(parsed.checkpoints[i].hash == original.checkpoints[i].hash,
                  "checkpoint " + std::to_string(i) + " kept its hash");
    }
}


// --- The producer -----------------------------------------------------------
//
// EVERY CASE ABOVE BUILDS ITS TICKS BY HAND. That is right for testing the
// format, and it means the function that produces a tick in the actual engine -
// Input::CaptureTickInput, the one thing on the recording path a real session
// goes through - was reached by nothing at all. It has exactly one caller,
// SupersonicApp, which no test runs. A field it forgot to read would be absent
// from every recording ever written and green here from top to bottom, because
// both sides of every comparison above are hand-written.
//
// So this drives the real devices, captures, and asserts the capture says what
// was driven. It is the instrument the pointer work needs, and it is worth
// having on its own.

namespace {

void resetDevices() {
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    Input::BeginTickInput();
}

bool listed(const std::vector<std::string>& names, const std::string& name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

float axisIn(const Input::TickInput& tick, const std::string& name) {
    for (const auto& [axis, value] : tick.axes) {
        if (axis == name) return value;
    }
    return std::nanf("");
}

} // namespace

static void testACaptureSaysWhatTheDevicesWereDoing() {
    resetDevices();
    Input::BindActionKey("Fire", Key::Space);
    Input::BindActionKey("Jump", Key::W);
    Input::BindAxisKeys("MoveX", Key::D, Key::A);

    // An idle frame first: an action seen for the first time is seeded with
    // what it reads, so binding and pressing together is deliberately not an
    // edge. The same note sits beside try_emplace in Input.cpp.
    Input::Update(RawInputState{});
    Input::BeginTickInput();

    RawInputState state{};
    state.keys[Key::Space] = true;
    state.keys[Key::D] = true;
    state.mousePosition = glm::vec2(300.0f, 200.0f);
    Input::Update(state);
    Input::BeginTickInput();

    const Input::TickInput captured = Input::CaptureTickInput();

    CHECK_MSG(listed(captured.down, "Fire"), "a held action is written as held");
    CHECK_MSG(listed(captured.pressed, "Fire"), "and its edge is written too");
    CHECK_MSG(!listed(captured.down, "Jump"), "an action nobody touched is not held");
    CHECK_MSG(!listed(captured.pressed, "Jump"), "and did not fire an edge");

    // EVERY BOUND AXIS, including the ones at rest. The format's reader treats
    // a missing axis as zero, which is only safe because the writer never omits
    // one - so the claim belongs here, at the writer.
    CHECK_NEAR(axisIn(captured, "MoveX"), 1.0f);
    CHECK_MSG(captured.axes.size() == Input::AxisNames().size(),
              "every bound axis is written, not only the ones doing something");

    // And released, on the tick the key comes up.
    Input::Update(RawInputState{});
    Input::BeginTickInput();
    const Input::TickInput after = Input::CaptureTickInput();
    CHECK_MSG(listed(after.released, "Fire"), "the release is written on its own tick");
    CHECK_MSG(!listed(after.down, "Fire"), "and it is no longer held");
    CHECK_NEAR(axisIn(after, "MoveX"), 0.0f);

    resetDevices();
}

// A captured tick survives the file, and the simulation cannot tell the
// difference between the devices and the recording.
static void testACapturedTickReplaysAsItself() {
    resetDevices();
    Input::BindActionKey("Fire", Key::Space);
    Input::BindAxisKeys("MoveX", Key::D, Key::A);
    Input::Update(RawInputState{});
    Input::BeginTickInput();

    RawInputState state{};
    state.keys[Key::Space] = true;
    state.keys[Key::A] = true;
    Input::Update(state);
    Input::BeginTickInput();

    InputRecording recording = emptyRun(1);
    recording.ticks[0] = Input::CaptureTickInput();

    const InputRecording parsed = roundTrip(recording);
    CHECK_MSG(parsed.ticks.size() == 1, "one tick in, one tick out");
    if (parsed.ticks.size() != 1) return;

    CHECK_MSG(parsed.ticks[0] == recording.ticks[0],
              "a captured tick is the same tick after a trip through the file");

    // Read back through the queries a game actually calls, rather than through
    // the struct's own fields: the applier is a separate piece of code from the
    // parser and can lose what the parser kept.
    Input::BeginReplayedTick(parsed.ticks[0]);
    CHECK_MSG(Input::IsDown("Fire"), "the replayed tick reads as held");
    CHECK_MSG(Input::TickWasPressed("Fire"), "and as pressed");
    CHECK_NEAR(Input::GetAxis("MoveX"), -1.0f);
    Input::EndReplayedTick();

    // Hand the devices back at rest. A case that leaves a key down hands it to
    // whichever case runs next, where it arrives with no explanation.
    resetDevices();
}

static void testTheRunCanBeAskedWhatATickShouldHaveHashedTo() {
    // How a replay verifies itself: at every tick, ask whether the recording
    // knows what the world should look like, and compare only when it does.
    InputRecording recording = emptyRun(180);
    recording.checkpoints = { { 0, 11ull }, { 60, 22ull }, { 120, 33ull } };

    const ReplayCheckpoint* atZero = recording.CheckpointAt(0);
    CHECK_MSG(atZero != nullptr && atZero->hash == 11ull, "tick zero is checked");

    const ReplayCheckpoint* atSixty = recording.CheckpointAt(60);
    CHECK_MSG(atSixty != nullptr && atSixty->hash == 22ull, "and so is tick sixty");

    // The ticks in between are not checked, and saying so is the point: a
    // caller that treated a missing checkpoint as a mismatch would report a
    // divergence on every tick of a perfect replay.
    CHECK_MSG(recording.CheckpointAt(1) == nullptr, "a tick nobody checked reports nothing");
    CHECK_MSG(recording.CheckpointAt(59) == nullptr, "nor the one before a checkpoint");
    CHECK_MSG(recording.CheckpointAt(9999) == nullptr, "nor one past the end");
}

// --- what a broken file has to do -----------------------------------------
//
// A replay arrives from somewhere else, which is the whole point of it, so
// every one of these is a file somebody will actually send. None may crash and
// none may be read as valid.

static void testATruncatedFileIsRejected() {
    // THE ONE THE END MARKER EXISTS FOR. Delta encoding makes half a file
    // syntactically perfect: the reader carries the last levels forward, hands
    // back exactly the number of ticks the header promised, and reports success
    // on half a session. Nothing in the data can reveal that.
    InputRecording original = emptyRun(200);
    for (size_t i = 0; i < 200; i += 7) original.ticks[i].pressed = { "Fire" };

    const std::string whole = InputRecording::Write(original);
    CHECK_MSG(InputRecording::Parse(whole, "whole").ok, "the whole file is fine");

    // Cut on a LINE BOUNDARY, which is the case the end marker exists for. A
    // cut in the middle of a line is caught by the grammar and proves nothing
    // about truncation - the file below is perfectly well-formed as far as it
    // goes, and only the missing end marker says it is not all there.
    const size_t midpoint = whole.rfind('\n', whole.size() / 2);
    CHECK_MSG(midpoint != std::string::npos, "the recording has several lines");
    const std::string half = whole.substr(0, midpoint + 1);

    const InputRecording parsed = InputRecording::Parse(half, "half.replay");
    CHECK_MSG(!parsed.ok, "half a recording must not read as a whole one");
    CHECK_MSG(parsed.error.find("truncated") != std::string::npos,
              "and it must say so: " + parsed.error);

    // The other kind, for completeness: a file cut mid-line is rejected by the
    // grammar rather than by the end marker, and must still be rejected.
    const std::string ragged = whole.substr(0, whole.size() / 2);
    CHECK_MSG(!InputRecording::Parse(ragged, "ragged.replay").ok,
              "and a file cut mid-line is not readable either");
}

static void testGarbageIsRejectedRatherThanGuessedAt() {
    struct Case {
        const char* text;
        const char* what;
    };
    const Case cases[] = {
        { "", "an empty file" },
        { "hello\n", "something that is not a replay at all" },
        { "SUPERSONICREPLAY\n", "a magic line with no version" },
        { "SUPERSONICREPLAY 99\nticks 0\nend 0\n", "a version from the future" },
        { "SUPERSONICREPLAY 1\nticks 2\nnonsense 4\nend 2\n", "a keyword nobody knows" },
        { "SUPERSONICREPLAY 1\nstep zzzzzzzz\nticks 0\nend 0\n", "a step that is not hex" },
        { "SUPERSONICREPLAY 1\nstep 00000000\nticks 0\nend 0\n", "a step of zero" },
        { "SUPERSONICREPLAY 1\nticks two\nend 2\n", "a tick count that is not a number" },
        { "SUPERSONICREPLAY 1\nticks 4\nend 5\n", "an end that disagrees with the header" },
        { "SUPERSONICREPLAY 1\nticks 4\nt 0 down 0\nend 4\n", "an action index nobody declared" },
        { "SUPERSONICREPLAY 1\nticks 4\naction Fire\nt 0 down\nend 4\n", "a segment with no value" },
        { "SUPERSONICREPLAY 1\nticks 4\naction Fire\nt 2 press 0\nt 1 press 0\nend 4\n",
          "ticks that go backwards" },
        { "SUPERSONICREPLAY 1\nticks 4\naction Fire\nt 9 press 0\nend 4\n",
          "a tick past the declared count" },
        { "SUPERSONICREPLAY 1\nticks 4\ncheckpoint 900 0\nend 4\n",
          "a checkpoint the run never reached" },
        { "SUPERSONICREPLAY 1\nticks 4\naction Fire\nt 0 press 0\naction Jump\nend 4\n",
          "an action declared after the ticks started" },
        { "SUPERSONICREPLAY 1\nticks 4\naction Fire\nt 0 mouse 3f800000\nend 4\n",
          "a mouse delta with one component" },
        { "SUPERSONICREPLAY 1\nticks 4\naxis X\nt 0 axis 0\nend 4\n",
          "an axis assignment with no value" },
    };

    for (const Case& one : cases) {
        const InputRecording parsed = InputRecording::Parse(one.text, "broken.replay");
        CHECK_MSG(!parsed.ok, std::string("must be rejected: ") + one.what);
        CHECK_MSG(!parsed.error.empty(), std::string("and must say why: ") + one.what);
    }
}

static void testAParseErrorNamesTheFileAndTheLine() {
    const InputRecording parsed =
        InputRecording::Parse("SUPERSONICREPLAY 1\nticks 4\nnonsense 1\nend 4\n",
                              "session.replay");
    CHECK_MSG(!parsed.ok, "the file is broken");
    CHECK_MSG(parsed.error.find("session.replay") != std::string::npos,
              "the message names the file: " + parsed.error);
    CHECK_MSG(parsed.error.find(":3:") != std::string::npos,
              "and the line: " + parsed.error);
    CHECK_MSG(parsed.error.find("nonsense") != std::string::npos,
              "and quotes what it choked on: " + parsed.error);
    CHECK_MSG(parsed.error.find("nothing was replayed") != std::string::npos,
              "and says what was left alone: " + parsed.error);
}

static void testAHandWrittenFileParses() {
    // A format nobody can write by hand is a format nobody can shrink a bug
    // report down to. This is the smallest interesting replay, typed out.
    const std::string text =
        "SUPERSONICREPLAY 1\n"
        "scene assets/scenes/MainScene.scene\n"
        "step 3c888889\n"
        "ticks 3\n"
        "action Fire\n"
        "axis MoveX\n"
        "checkpoint 0 0000000000000001\n"
        "t 0 down - axis 0=3f800000\n"
        "t 1 down 0 press 0\n"
        "t 2 down - rel 0 click 4\n"
        "end 3\n";

    const InputRecording parsed = InputRecording::Parse(text, "typed");
    CHECK_MSG(parsed.ok, "a hand-written replay must parse: " + parsed.error);
    if (!parsed.ok) return;

    CHECK_EQ(parsed.ticks.size(), size_t{3});
    CHECK_MSG(parsed.scenePath == "assets/scenes/MainScene.scene", "the scene path read whole");

    CHECK_MSG(parsed.ticks[0].down.empty(), "nothing held on tick 0");
    CHECK_MSG(parsed.ticks[0].axes.size() == 1 && parsed.ticks[0].axes[0].second == 1.0f,
              "MoveX is fully over");

    CHECK_MSG(parsed.ticks[1].down.size() == 1, "Fire held on tick 1");
    CHECK_MSG(parsed.ticks[1].pressed.size() == 1, "and pressed on tick 1");
    CHECK_MSG(parsed.ticks[1].axes.size() == 1 && parsed.ticks[1].axes[0].second == 1.0f,
              "the axis carried without being restated");

    CHECK_MSG(parsed.ticks[2].down.empty(), "released by tick 2");
    CHECK_MSG(parsed.ticks[2].released.size() == 1, "and the release is reported once");
    // A version 1 click is an index, and an index is now carried as a KEY: 2^62 plus the
    // index, which is what tells it from a stable id (the same button, a different spelling).
    CHECK_MSG(parsed.ticks[2].clicked.size() == 1 &&
                  parsed.ticks[2].clicked[0] == ((uint64_t{1} << 62) | 4u),
              "and the button was clicked");
}

static void testAFileWrittenOnTheOtherPlatformStillReads() {
    // A replay travels between machines - that is what it is for - and a bug
    // report written on Windows and opened on Linux must not fail on the line
    // endings.
    InputRecording original = emptyRun(3);
    original.ticks[1].pressed = { "Fire" };

    std::string text = InputRecording::Write(original);
    std::string withCrLf;
    for (const char c : text) {
        if (c == '\n') withCrLf += '\r';
        withCrLf += c;
    }

    const InputRecording parsed = InputRecording::Parse(withCrLf, "windows.replay");
    CHECK_MSG(parsed.ok, "carriage returns are not a parse error: " + parsed.error);
    CHECK_MSG(parsed.ok && parsed.ticks.size() == 3 && parsed.ticks[1].pressed.size() == 1,
              "and the content survived them");
}

// --- the whole chain, which is the claim ------------------------------------
//
// Everything above tests the FILE: that what went in comes out. None of it
// tests the thing the file exists for, which is that feeding a recorded run
// back produces the same world - and that is a different claim, because it goes
// through Input's replay override and out the other side into state.
//
// It is also the claim most likely to pass for the wrong reason. A scene that
// does not read input reproduces whatever you feed it, so a green end-to-end
// run against the demo scene says nothing at all: measured, changing a recorded
// mouse delta and replaying it produces an identical hash, because nothing in
// that scene reads one. The simulation below therefore reads input and writes
// state, which is what makes the last case here able to fail.

namespace {

// A stand-in for a game's OnFixedUpdate: reads what the tick was handed and
// turns it into world state, which is the only path that matters.
void simulateTick(entt::registry& registry, entt::entity entity) {
    auto& transform = registry.get<TransformComponent>(entity);
    transform.position.x += Input::GetAxis("MoveX") * 0.1f;
    transform.position.z += Input::MouseDelta().x * 0.01f;
    if (Input::TickWasPressed("Jump")) transform.position.y += 1.0f;
    if (Input::TickWasReleased("Jump")) transform.position.y -= 0.5f;
    if (Input::IsDown("Fire")) transform.rotation.y += 0.05f;
}

uint64_t runThrough(const InputRecording& recording) {
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);

    for (const Input::TickInput& tick : recording.ticks) {
        Input::BeginReplayedTick(tick);
        UIInput::BeginReplayedTickClicks(registry, tick.clicked);
        simulateTick(registry, entity);
        Input::EndReplayedTick();
    }
    return StateHash::Compute(registry);
}

// A session with something in it: movement, a jump, a held trigger, mouse look.
InputRecording aSession() {
    InputRecording recording = emptyRun(40);
    for (size_t i = 0; i < recording.ticks.size(); ++i) {
        Input::TickInput& tick = recording.ticks[i];
        tick.axes = { { "MoveX", i < 20 ? 1.0f : -0.5f } };
        tick.mouseDelta = glm::vec2(static_cast<float>(i) * 0.25f, 0.0f);
        if (i >= 10 && i < 30) tick.down = { "Fire" };
    }
    recording.ticks[5].pressed = { "Jump" };
    recording.ticks[5].down = { "Jump" };
    recording.ticks[6].released = { "Jump" };
    return recording;
}

} // namespace

static void testARecordedRunReproducesThroughTheFile() {
    // THE CLAIM, end to end: a session, written to text, read back, fed into a
    // simulation that reads input, lands on the same state to the bit.
    const InputRecording original = aSession();
    const uint64_t direct = runThrough(original);

    const InputRecording parsed = roundTrip(original);
    const uint64_t replayed = runThrough(parsed);

    CHECK_MSG(direct == replayed,
              "a run replayed from its file must land where it landed: " +
                  std::to_string(direct) + " vs " + std::to_string(replayed));

    // And again, because two agreeing could be two copies of one accident.
    CHECK_MSG(runThrough(parsed) == direct, "and again on a third run");
}

static void testChangingOneTicksInputChangesWhereTheRunEnds() {
    // THE ONE THAT STOPS THE TEST ABOVE PASSING FOR NOTHING. If the recorded
    // input were not actually reaching the simulation, every recording would
    // reproduce every other and the test above would be green and worthless.
    // That is not hypothetical - it is exactly what happens against the demo
    // scene, which reads no input at all.
    const InputRecording original = aSession();
    const uint64_t baseline = runThrough(original);

    InputRecording nudged = original;
    nudged.ticks[12].axes = { { "MoveX", 0.75f } };
    CHECK_MSG(runThrough(nudged) != baseline, "one axis, on one tick, moves the world");

    InputRecording unpressed = original;
    unpressed.ticks[5].pressed.clear();
    CHECK_MSG(runThrough(unpressed) != baseline, "and so does one press that did not happen");

    InputRecording steadier = original;
    steadier.ticks[20].mouseDelta = glm::vec2(0.0f);
    CHECK_MSG(runThrough(steadier) != baseline, "and one tick of mouse movement");
}

static void testAnEdgeHeldForOneTickTooLongIsADifferentRun() {
    // The property the format's level/edge split exists for, measured in state
    // rather than in parsed structs. A press carried to the following tick is
    // an extra jump, so the world ends somewhere else - which is what makes
    // getting the encoding wrong a bug somebody would eventually notice, and
    // what makes it worth having a test that notices first.
    InputRecording once = emptyRun(4);
    once.ticks[1].pressed = { "Jump" };

    InputRecording twice = emptyRun(4);
    twice.ticks[1].pressed = { "Jump" };
    twice.ticks[2].pressed = { "Jump" };

    CHECK_MSG(runThrough(once) != runThrough(twice),
              "one press and two presses are different runs");

    // And the file agrees with itself about which of the two it holds.
    CHECK_MSG(runThrough(roundTrip(once)) == runThrough(once),
              "the single press survives the round trip as a single press");
}

static void testTheDevicesComeBackWhenTheTickEnds() {
    // Everything after the tick runs per frame - the editor camera, the UI,
    // ImGui - and a replay that left its recorded input installed would take the
    // view away from whoever is watching the replay.
    //
    // The reset is the point of the case, not scaffolding: "the devices have
    // the input back" is a claim about what the DEVICES read, so it needs them
    // in a known state. Input is file-static and outlives any one case, so
    // without this the assertion below reads whatever the case before it left
    // held - and this one used to pass only because nothing above it had ever
    // touched a real key.
    resetDevices();

    InputRecording recording = emptyRun(1);
    recording.ticks[0].axes = { { "MoveX", 1.0f } };
    recording.ticks[0].down = { "Fire" };

    Input::BeginReplayedTick(recording.ticks[0]);
    CHECK_MSG(Input::ReplayingTick(), "the recorded tick is in force");
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);
    CHECK_MSG(Input::IsDown("Fire"), "and the recorded action reads as held");

    Input::EndReplayedTick();
    CHECK_MSG(!Input::ReplayingTick(), "and it is not in force afterwards");
    CHECK_NEAR(Input::GetAxis("MoveX"), 0.0f);
    CHECK_MSG(!Input::IsDown("Fire"), "the devices have the input back");
}


// --- the pointer ------------------------------------------------------------

static void testAPointerThatStopsMovingStaysWhereItIs() {
    // THE CASE THE LEVEL ENCODING EXISTS FOR, and the one the obvious mistake
    // fails. The mouse delta is skipped whenever it is zero, because a mouse
    // that did not move contributes nothing. Copy that rule for the POSITION
    // and every tick the player holds still is written as no position at all -
    // which reads back as the origin, and every tap after the first still tick
    // lands in the top-left corner of the screen.
    InputRecording original = emptyRun(6);
    for (size_t i = 0; i < original.ticks.size(); ++i) {
        original.ticks[i].mousePosition = glm::vec2(640.0f, 360.0f);
    }
    // Moves once, on tick 3, and STAYS. The ticks after it write no pointer at
    // all, so they are the ones that fail if the reader does not carry it.
    for (size_t i = 3; i < original.ticks.size(); ++i) {
        original.ticks[i].mousePosition = glm::vec2(700.0f, 360.0f);
    }

    const InputRecording parsed = roundTrip(original);
    if (parsed.ticks.size() != 6) { CHECK_MSG(false, "six ticks came back"); return; }

    CHECK_NEAR(parsed.ticks[0].mousePosition.x, 640.0f);
    CHECK_NEAR(parsed.ticks[2].mousePosition.x, 640.0f);
    CHECK_NEAR(parsed.ticks[3].mousePosition.x, 700.0f);

    // The ones AFTER the move, which is where an encoder that only wrote
    // changes but a reader that did not carry them forward would show it.
    CHECK_NEAR(parsed.ticks[4].mousePosition.x, 700.0f);
    CHECK_NEAR(parsed.ticks[5].mousePosition.x, 700.0f);
    CHECK_NEAR(parsed.ticks[5].mousePosition.y, 360.0f);
}

static void testAPointerAtTheOriginCostsNothing() {
    // The other half of the level rule: both sides start at the origin, so a
    // session that never moves the mouse writes no pointer at all. Without
    // this the encoder puts a line on tick zero of every recording ever made.
    InputRecording original = emptyRun(50);
    const std::string text = InputRecording::Write(original);
    CHECK_MSG(text.find(" pointer ") == std::string::npos,
              "a pointer that never left the origin is never written");

    // And one that DID move writes exactly once for the move.
    InputRecording moved = emptyRun(50);
    for (size_t i = 20; i < moved.ticks.size(); ++i) {
        moved.ticks[i].mousePosition = glm::vec2(12.0f, 34.0f);
    }
    const std::string movedText = InputRecording::Write(moved);
    size_t count = 0;
    for (size_t at = movedText.find(" pointer "); at != std::string::npos;
         at = movedText.find(" pointer ", at + 1)) {
        ++count;
    }
    CHECK_MSG(count == 1, "thirty ticks at one position is one line, got " +
                              std::to_string(count));
}

// --- the touches ------------------------------------------------------------

namespace {

Contact aContact(int id, glm::vec2 position, glm::vec2 delta, ContactPhase phase) {
    Contact contact;
    contact.id = id;
    contact.position = position;
    contact.delta = delta;
    contact.phase = phase;
    return contact;
}

} // namespace

static void testATouchSurvivesTheFileWithEveryFieldIntact() {
    InputRecording original = emptyRun(4);
    original.ticks[1].contacts = {
        aContact(0, glm::vec2(101.5f, 202.25f), glm::vec2(0.0f), ContactPhase::Began),
        aContact(7, glm::vec2(-3.75f, 9.125f), glm::vec2(1.5f, -2.5f), ContactPhase::Moved),
    };
    original.ticks[2].contacts = {
        aContact(0, glm::vec2(111.0f, 222.0f), glm::vec2(9.5f, 19.75f), ContactPhase::Ended),
    };

    const InputRecording parsed = roundTrip(original);
    if (parsed.ticks.size() != 4) { CHECK_MSG(false, "four ticks came back"); return; }

    CHECK_MSG(parsed.ticks[1].contacts.size() == 2, "both touches came back");
    if (parsed.ticks[1].contacts.size() != 2) return;

    // FIELD BY FIELD. A comparison of the whole vector would pass on a parser
    // that read the id and defaulted everything else, if the defaults happened
    // to match - and the phase in particular is the field a gesture machine
    // lives on.
    const Contact& first = parsed.ticks[1].contacts[0];
    CHECK_MSG(first.id == 0, "the id");
    CHECK_NEAR(first.position.x, 101.5f);
    CHECK_NEAR(first.position.y, 202.25f);
    CHECK_MSG(first.phase == ContactPhase::Began, "the phase");

    const Contact& second = parsed.ticks[1].contacts[1];
    CHECK_MSG(second.id == 7, "the second id, which is not its index");
    CHECK_NEAR(second.position.x, -3.75f);
    CHECK_NEAR(second.delta.x, 1.5f);
    CHECK_NEAR(second.delta.y, -2.5f);
    CHECK_MSG(second.phase == ContactPhase::Moved, "a Moved is not a Began");

    CHECK_MSG(parsed.ticks[2].contacts.size() == 1, "and the tick after has one");
    if (parsed.ticks[2].contacts.size() == 1) {
        CHECK_MSG(parsed.ticks[2].contacts[0].phase == ContactPhase::Ended,
                  "an Ended survives, which is the frame a tap is decided on");
    }

    // AN EDGE, NOT A LEVEL. A tick with no touch line has no touches, and a
    // finger carried forward across the ticks after it lifted would make every
    // tap in a session last until the next one.
    CHECK_MSG(parsed.ticks[3].contacts.empty(),
              "a tick after the touches is empty rather than carrying them");
    CHECK_MSG(parsed.ticks[0].contacts.empty(), "and so is the tick before");
}

static void testACorruptTouchIsRejectedRatherThanGuessedAt() {
    // The file promises to reproduce a run. A contact with a field missing, or
    // a phase that is not one, is a corrupt recording - and reading it as a
    // plausible touch puts the divergence a long way from the line that caused
    // it.
    const std::string header =
        "SUPERSONICREPLAY 1\n"
        "scene assets/scenes/MainScene.scene\n"
        "step 3c888889\n"
        "ticks 1\n"
        "action Fire\n";
    const std::string footer = "end 1\n";

    struct Case { const char* body; const char* why; };
    const Case bad[] = {
        { "t 0 touch 0,42ca0000,43520000,00000000,00000000\n", "five fields is not a contact" },
        { "t 0 touch 0,42ca0000,43520000,00000000,00000000,1,2\n", "and neither is seven" },
        { "t 0 touch 0,42ca0000,43520000,00000000,00000000,9\n", "9 is not a phase" },
        { "t 0 touch 0,zzzz0000,43520000,00000000,00000000,1\n", "a position must be hex" },
        { "t 0 touch 0\n", "an id on its own is not a contact" },
    };

    for (const Case& one : bad) {
        const InputRecording out = InputRecording::Parse(header + one.body + footer, "corrupt");
        CHECK_MSG(!out.ok, std::string(one.why) + ", but it parsed");
        CHECK_MSG(!out.error.empty(), "and the refusal says something");
    }

    // The same line, correct, must parse - or the cases above prove only that
    // the parser refuses everything, which every one of them would also show.
    const InputRecording good = InputRecording::Parse(
        header + "t 0 touch 0,42ca0000,43520000,00000000,00000000,1\n" + footer, "good");
    CHECK_MSG(good.ok, "the well-formed version parses: " + good.error);
    CHECK_MSG(good.ticks.size() == 1 && good.ticks[0].contacts.size() == 1,
              "and carries its one contact");
    if (!good.ticks.empty() && good.ticks[0].contacts.size() == 1) {
        CHECK_MSG(good.ticks[0].contacts[0].phase == ContactPhase::Moved, "as a Moved");
        CHECK_NEAR(good.ticks[0].contacts[0].position.x, 101.0f);
    }
}

// --- the queries ------------------------------------------------------------

static void testAReplayedTickAnswersThePointerQueriesTheGameCalls() {
    // WHERE A RECORDED FIELD BECOMES REAL. Storing the pointer in the tick,
    // writing it and parsing it back is worth nothing until Input::MousePosition
    // and the contact queries consult it - and a game calls those, not the
    // struct. This project has shipped the other shape: a field written,
    // parsed, and never read, with every test green.
    resetDevices();

    // The DEVICES are somewhere else entirely, which is the point: a replay is
    // watched by somebody whose mouse is wherever they left it.
    RawInputState elsewhere{};
    elsewhere.mousePosition = glm::vec2(5.0f, 5.0f);
    Input::Update(elsewhere);

    InputRecording recording = emptyRun(1);
    recording.ticks[0].mousePosition = glm::vec2(640.0f, 360.0f);
    recording.ticks[0].contacts = {
        aContact(3, glm::vec2(640.0f, 360.0f), glm::vec2(2.0f, 0.0f), ContactPhase::Moved),
    };

    Input::BeginReplayedTick(recording.ticks[0]);
    CHECK_NEAR(Input::MousePosition().x, 640.0f);
    CHECK_NEAR(Input::MousePosition().y, 360.0f);
    CHECK_MSG(Input::ContactCount() == 1, "the recorded contact is the one in force");

    const Contact replayed = Input::GetContact(0);
    CHECK_MSG(replayed.id == 3, "with its id");
    CHECK_MSG(replayed.phase == ContactPhase::Moved, "and its phase");
    CHECK_NEAR(replayed.position.x, 640.0f);

    Contact byId;
    CHECK_MSG(Input::TryGetContact(3, byId), "and it is findable by id");
    CHECK_NEAR(byId.delta.x, 2.0f);
    CHECK_MSG(!Input::TryGetContact(99, byId), "while one that is not there is not found");

    // And the devices come back afterwards, like every other replayed read.
    Input::EndReplayedTick();
    CHECK_NEAR(Input::MousePosition().x, 5.0f);
    CHECK_MSG(Input::ContactCount() == 0, "the watcher's own pointer is theirs again");

    resetDevices();
}

static void testACaptureCarriesThePointerAndTheTouches() {
    // Through the real devices, into the real capture: the half of the claim
    // that hand-built ticks cannot make.
    resetDevices();

    RawInputState state{};
    state.mousePosition = glm::vec2(321.0f, 123.0f);
    state.mouseButtons[0] = true;
    Input::SynthesiseMouseContact(state);
    Input::Update(state);
    Input::BeginTickInput();

    const Input::TickInput captured = Input::CaptureTickInput();
    CHECK_NEAR(captured.mousePosition.x, 321.0f);
    CHECK_NEAR(captured.mousePosition.y, 123.0f);
    CHECK_MSG(captured.contacts.size() == 1,
              "the press the player is making is part of what the tick was handed");
    if (captured.contacts.size() == 1) {
        CHECK_MSG(captured.contacts[0].phase == ContactPhase::Began, "as a Began");
        CHECK_NEAR(captured.contacts[0].position.x, 321.0f);
    }

    // All the way round, and read back through the queries.
    InputRecording recording = emptyRun(1);
    recording.ticks[0] = captured;
    const InputRecording parsed = roundTrip(recording);
    CHECK_MSG(parsed.ticks.size() == 1 && parsed.ticks[0] == captured,
              "a captured tick with a touch in it is the same tick after the file");

    if (parsed.ticks.size() == 1) {
        Input::BeginReplayedTick(parsed.ticks[0]);
        CHECK_MSG(Input::ContactCount() == 1, "and replays as one contact");
        CHECK_NEAR(Input::MousePosition().x, 321.0f);
        Input::EndReplayedTick();
    }

    resetDevices();
}


// --- the viewport -----------------------------------------------------------

static void testTheRectangleThePictureWasDrawnIntoSurvivesTheFile() {
    InputRecording original = emptyRun(5);
    for (size_t i = 0; i < original.ticks.size(); ++i) {
        original.ticks[i].hasViewport = true;
        original.ticks[i].viewportMin = glm::vec2(320.0f, 48.0f);
        original.ticks[i].viewportSize = glm::vec2(1280.0f, 720.0f);
        original.ticks[i].pointerOverGame = true;
    }
    original.ticks[3].pointerOverGame = false;   // the pointer moved onto a panel

    const InputRecording parsed = roundTrip(original);
    if (parsed.ticks.size() != 5) { CHECK_MSG(false, "five ticks came back"); return; }

    CHECK_MSG(parsed.ticks[0].hasViewport, "the first tick has one");
    CHECK_NEAR(parsed.ticks[0].viewportMin.x, 320.0f);
    CHECK_NEAR(parsed.ticks[0].viewportMin.y, 48.0f);
    CHECK_NEAR(parsed.ticks[0].viewportSize.x, 1280.0f);
    CHECK_NEAR(parsed.ticks[0].viewportSize.y, 720.0f);

    // Carried across the ticks that wrote nothing, like the pointer.
    CHECK_MSG(parsed.ticks[2].hasViewport, "and so does the tick that wrote no line");
    CHECK_NEAR(parsed.ticks[2].viewportMin.x, 320.0f);

    CHECK_MSG(parsed.ticks[1].pointerOverGame, "the pointer was over the game");
    CHECK_MSG(!parsed.ticks[3].pointerOverGame,
              "and was not, on the tick it moved onto a panel");
    CHECK_MSG(parsed.ticks[4].pointerOverGame, "and was again after");
}

static void testAViewportThatGoesAwayIsNotAViewportOfNoSize() {
    // The two states a lazy encoding runs together. A tick where nothing
    // published a viewport must come back as nothing published one - NOT as a
    // rectangle of zero width, which reaches a ray cast and divides by it.
    InputRecording original = emptyRun(4);
    for (size_t i = 0; i < 2; ++i) {
        original.ticks[i].hasViewport = true;
        original.ticks[i].viewportMin = glm::vec2(10.0f, 20.0f);
        original.ticks[i].viewportSize = glm::vec2(800.0f, 600.0f);
        original.ticks[i].pointerOverGame = true;
    }
    // Ticks 2 and 3 have none at all.

    const InputRecording parsed = roundTrip(original);
    if (parsed.ticks.size() != 4) { CHECK_MSG(false, "four ticks came back"); return; }

    CHECK_MSG(parsed.ticks[1].hasViewport, "held while it was published");
    CHECK_MSG(!parsed.ticks[2].hasViewport,
              "gone on the tick it stopped being published, rather than carried");
    CHECK_MSG(!parsed.ticks[3].hasViewport, "and still gone the tick after");

    // The absence is WRITTEN, or the reader would carry the last rectangle
    // forward and every tick after it would act on a stale layout.
    const std::string text = InputRecording::Write(original);
    CHECK_MSG(text.find(" view -") != std::string::npos,
              "the tick it went away says so, rather than saying nothing");
}

static void testASessionWithNoViewportWritesNoViewport() {
    // Both sides start at "nobody published one", so the common case - a
    // headless run, or any scene nobody is pointing at - costs nothing.
    const std::string text = InputRecording::Write(emptyRun(60));
    CHECK_MSG(text.find(" view ") == std::string::npos,
              "a session that never published a viewport never writes one");

    // And one that publishes the same rectangle for a minute writes it once.
    InputRecording steady = emptyRun(60);
    for (Input::TickInput& tick : steady.ticks) {
        tick.hasViewport = true;
        tick.viewportMin = glm::vec2(0.0f);
        tick.viewportSize = glm::vec2(1920.0f, 1080.0f);
        tick.pointerOverGame = true;
    }
    const std::string steadyText = InputRecording::Write(steady);
    size_t count = 0;
    for (size_t at = steadyText.find(" view "); at != std::string::npos;
         at = steadyText.find(" view ", at + 1)) {
        ++count;
    }
    CHECK_MSG(count == 1, "sixty ticks of one layout is one line, got " + std::to_string(count));
}

static void testACorruptViewportIsRejected() {
    const std::string header =
        "SUPERSONICREPLAY 1\n"
        "scene assets/scenes/MainScene.scene\n"
        "step 3c888889\n"
        "ticks 1\n"
        "action Fire\n";
    const std::string footer = "end 1\n";

    struct Case { const char* body; const char* why; };
    const Case bad[] = {
        { "t 0 view 00000000,00000000,44f00000\n", "three fields is not a viewport" },
        { "t 0 view 00000000,00000000,44f00000,44870000,1,2\n", "and neither is six" },
        { "t 0 view 00000000,00000000,44f00000,44870000,7\n", "7 is not a yes or a no" },
        { "t 0 view 00000000,zzzzzzzz,44f00000,44870000,1\n", "a corner must be hex" },
    };
    for (const Case& one : bad) {
        const InputRecording out = InputRecording::Parse(header + one.body + footer, "corrupt");
        CHECK_MSG(!out.ok, std::string(one.why) + ", but it parsed");
    }

    const InputRecording good = InputRecording::Parse(
        header + "t 0 view 00000000,00000000,44f00000,44870000,1\n" + footer, "good");
    CHECK_MSG(good.ok, "the well-formed version parses: " + good.error);
    if (good.ok && good.ticks.size() == 1) {
        CHECK_MSG(good.ticks[0].hasViewport, "and carries a viewport");
        CHECK_NEAR(good.ticks[0].viewportSize.x, 1920.0f);
        CHECK_MSG(good.ticks[0].pointerOverGame, "with the pointer over the game");
    }
}

static void testApplyingARecordedViewportPutsItWhereALayerLooks() {
    // The other end of the translation, and the half that is easy to leave out:
    // a tick's viewport reaching the registry a game layer reads, and being
    // REMOVED again on a tick that had none.
    entt::registry registry;

    Input::TickInput withOne;
    withOne.hasViewport = true;
    withOne.viewportMin = glm::vec2(64.0f, 96.0f);
    withOne.viewportSize = glm::vec2(1024.0f, 768.0f);
    withOne.pointerOverGame = true;

    BeginReplayedTickViewport(registry, withOne);
    const auto* installed = registry.ctx().find<ViewportInfo>();
    CHECK_MSG(installed != nullptr, "a layer can find the recorded viewport");
    if (installed != nullptr) {
        CHECK_NEAR(installed->rect.min.x, 64.0f);
        CHECK_NEAR(installed->Size().x, 1024.0f);
        CHECK_NEAR(installed->Size().y, 768.0f);
        CHECK_MSG(installed->pointerOverGame, "and whether the pointer was over the game");
    }

    // AND THE ERASE. Skipping the insert would leave the rectangle above
    // standing, so a game that correctly did nothing during the recording
    // would start acting during the replay, on a layout from a tick that has
    // already passed.
    const Input::TickInput withNone;
    BeginReplayedTickViewport(registry, withNone);
    CHECK_MSG(registry.ctx().find<ViewportInfo>() == nullptr,
              "a tick that had no viewport replays as a tick with no viewport");

    // And capture is its inverse.
    BeginReplayedTickViewport(registry, withOne);
    Input::TickInput captured;
    CaptureViewportInto(registry, captured);
    CHECK_MSG(captured.hasViewport, "what is published is what is captured");
    CHECK_NEAR(captured.viewportMin.y, 96.0f);
    CHECK_NEAR(captured.viewportSize.y, 768.0f);

    registry.ctx().erase<ViewportInfo>();
    Input::TickInput empty;
    empty.hasViewport = true;
    CaptureViewportInto(registry, empty);
    CHECK_MSG(!empty.hasViewport, "and nothing published is nothing captured");
}

// --- the disk ---------------------------------------------------------------

static void testSaveAndLoadRoundTripThroughAFile() {
    const fs::path directory = scratchDirectory();
    std::error_code ec;
    fs::remove_all(directory, ec);

    // Deliberately inside a directory that does not exist yet: ofstream will
    // not create one, and a path somebody chose for a recording is exactly
    // where that bites.
    const fs::path path = directory / "nested" / "session.replay";

    InputRecording original = emptyRun(10);
    original.ticks[3].pressed = { "Jump" };
    original.ticks[3].mouseDelta = glm::vec2(1.5f, -0.25f);
    original.checkpoints = { { 0, 42ull }, { 10, 99ull } };

    std::string error;
    CHECK_MSG(InputRecording::Save(original, path.string(), error),
              "saving must create the directory it was pointed at: " + error);

    const InputRecording loaded = InputRecording::Load(path.string());
    CHECK_MSG(loaded.ok, "and it must read back: " + loaded.error);
    if (loaded.ok) {
        CHECK_EQ(loaded.ticks.size(), size_t{10});
        CHECK_MSG(sameTick(loaded.ticks[3], original.ticks[3]), "the tick with something in it");
        CHECK_EQ(loaded.checkpoints.size(), size_t{2});
    }

    fs::remove_all(directory, ec);
}

static void testLoadingAFileThatIsNotThereSaysSo() {
    const InputRecording loaded =
        InputRecording::Load((scratchDirectory() / "no_such.replay").string());
    CHECK_MSG(!loaded.ok, "a missing file is not an empty recording");
    CHECK_MSG(loaded.error.find("no_such.replay") != std::string::npos,
              "and the message names it: " + loaded.error);
}

// --- the wheel --------------------------------------------------------------
//
// Version 2 of the format. A game that zooms on the wheel from inside the tick
// could not be replayed before it: the wheel was per frame and not in the file.

static void testTheWheelIsWrittenAsAnEdgeAndReadBackBitForBit() {
    // An EDGE, like the mouse delta: the notches belong to the tick that was
    // handed them. A reader that carried them forward would zoom on every tick
    // after one turn of the wheel.
    InputRecording original = emptyRun(5);
    original.ticks[1].scroll = 1.5f;
    original.ticks[3].scroll = -0.0f; // written, because its bits are not zero

    const InputRecording parsed = roundTrip(original);
    if (parsed.ticks.size() != 5) {
        CHECK_MSG(false, "five ticks came back");
        return;
    }
    CHECK_MSG(bitsOf(parsed.ticks[1].scroll) == bitsOf(1.5f), "the notches come back bit for bit");
    CHECK_MSG(bitsOf(parsed.ticks[2].scroll) == 0u, "and are not carried to the next tick");
    CHECK_MSG(bitsOf(parsed.ticks[3].scroll) == bitsOf(-0.0f), "negative zero stays negative zero");
    CHECK_MSG(sameTick(parsed.ticks[1], original.ticks[1]), "the whole tick is the tick written");

    const std::string quiet = InputRecording::Write(emptyRun(50));
    CHECK_MSG(quiet.find(" scroll ") == std::string::npos, "a wheel nobody turned is never written");
}

static void testAReplayedTickAnswersTheWheel() {
    // Where the field becomes real: a game calls TickScroll, not the struct.
    resetDevices();
    InputRecording recording = emptyRun(1);
    recording.ticks[0].scroll = 2.0f;

    Input::BeginReplayedTick(recording.ticks[0]);
    CHECK_NEAR(Input::TickScroll(), 2.0f);
    Input::EndReplayedTick();
    CHECK_NEAR(Input::TickScroll(), 0.0f);
    resetDevices();
}

static void testACaptureCarriesTheWheel() {
    resetDevices();
    RawInputState turned{};
    turned.scroll = 3.0f;
    Input::Update(turned);
    Input::BeginTickInput();
    CHECK_NEAR(Input::CaptureTickInput().scroll, 3.0f);
    resetDevices();
}

// --- the mouse movement a tick was handed (S4) --------------------------------
//
// A recorded tick used to carry Input::MouseDelta(), which is the FRAME's movement: the same
// number on every tick of a frame that ran three, and none at all on a frame that ran none, so
// a recording of a look script was not what the player did. It now carries the tick's own
// share, latched like the wheel.

namespace {

// What a look script does with its tick: turns by the movement THIS TICK was handed.
void lookTick(entt::registry& registry, entt::entity entity) {
    registry.get<TransformComponent>(entity).rotation.y -= Input::TickMouseDelta().x * 0.01f;
}

} // namespace

static void testARecordedTickCarriesTheTicksOwnMouseDelta() {
    resetDevices();

    // Six frames of a pointer moving 5 pixels right each, and how many ticks each ran: none,
    // three, one, none, two, one. The movement of a frame that ran no tick belongs to the
    // next tick that runs, and a frame that ran three hands it to the first of them only.
    const int ticksInFrame[] = {0, 3, 1, 0, 2, 1};
    constexpr int kFrames = 6;
    constexpr float kPixelsPerFrame = 5.0f;

    entt::registry liveWorld;
    const entt::entity liveEntity = liveWorld.create();
    liveWorld.emplace<TransformComponent>(liveEntity);

    InputRecording recording = emptyRun(0);
    for (int frameIndex = 0; frameIndex < kFrames; ++frameIndex) {
        RawInputState state{};
        state.mousePosition = glm::vec2(kPixelsPerFrame * static_cast<float>(frameIndex + 1), 0.0f);
        Input::Update(state);
        for (int tick = 0; tick < ticksInFrame[frameIndex]; ++tick) {
            Input::BeginTickInput();
            recording.ticks.push_back(Input::CaptureTickInput());
            lookTick(liveWorld, liveEntity);
        }
    }
    CHECK_EQ(recording.ticks.size(), size_t{7});

    // Each tick's own share, in order: frames 0 and 1's movement (the tick that follows a
    // frame with no tick gets both), then the two ticks of that frame that moved nothing, then
    // frame 2's, then frames 3 and 4's, then the second tick of frame 4, then frame 5's.
    const float expected[] = {10.0f, 0.0f, 0.0f, 5.0f, 10.0f, 0.0f, 5.0f};
    float total = 0.0f;
    for (size_t i = 0; i < recording.ticks.size(); ++i) {
        CHECK_MSG(recording.ticks[i].mouseDelta.x == expected[i],
                  "tick " + std::to_string(i) + " stored " +
                      std::to_string(recording.ticks[i].mouseDelta.x));
        total += recording.ticks[i].mouseDelta.x;
    }
    CHECK_MSG(total == kPixelsPerFrame * static_cast<float>(kFrames),
              "every pixel the pointer moved is in the recording once: " + std::to_string(total));

    // Through the file and back, into a fresh world: the same ticks, the same state.
    const uint64_t liveHash = StateHash::Compute(liveWorld);
    const auto replayed = [](const InputRecording& source) {
        entt::registry world;
        const entt::entity entity = world.create();
        world.emplace<TransformComponent>(entity);
        for (const Input::TickInput& tick : source.ticks) {
            Input::BeginReplayedTick(tick);
            lookTick(world, entity);
            Input::EndReplayedTick();
        }
        return StateHash::Compute(world);
    };
    const InputRecording parsed = roundTrip(recording);
    CHECK_MSG(replayed(parsed) == liveHash, "replaying the file reproduces the live run");

    // And the delta is what drives it: one tick's movement changed in the file is another run.
    InputRecording nudged = recording;
    nudged.ticks[3].mouseDelta.x += 1.0f;
    CHECK_MSG(replayed(roundTrip(nudged)) != liveHash,
              "a delta changed in the file changes what the look script does");
    resetDevices();
}

// --- click keys and format 3 (X2) --------------------------------------------
//
// A recorded click names its button. It used to name it by EnTT index, which is a slot, and
// slots are reused: a process that had churned before it loaded a scene put the button at a
// different index than a fresh one, so the same recording clicked a different button. A
// click is now keyed by the button's stable id, or - for a button that has none - by 2^62 plus
// its index. The file gets a new version only when its content needs one.

namespace {

constexpr uint64_t kIndexFlag = uint64_t{1} << 62;

void setClicks(Input::TickInput& tick, std::initializer_list<uint64_t> keys) {
    tick.clicked.assign(keys.begin(), keys.end());
}

std::vector<uint64_t> clicksOf(const Input::TickInput& tick) {
    return std::vector<uint64_t>(tick.clicked.begin(), tick.clicked.end());
}

// A scene of three buttons, as text a registry can load.
std::string threeButtons() {
    entt::registry authoring;
    for (const char* name : {"First", "Second", "Third"}) {
        const auto e = authoring.create();
        authoring.emplace<TagComponent>(e, name);
        authoring.emplace<UIButtonComponent>(e);
    }
    return SceneSerializer::SerializeToString(authoring);
}

entt::entity byTag(entt::registry& registry, const std::string& tag) {
    for (auto e : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(e).tag == tag) return e;
    }
    return entt::null;
}

bool clickedThisTick(entt::registry& registry, const std::string& tag) {
    const auto e = byTag(registry, tag);
    return e != entt::null && registry.get<UIButtonComponent>(e).clickedThisTick;
}

} // namespace

static void testAClickRecordedInAChurnedRegistryReplaysOnTheSameButtonInAFreshOne() {
    // THE DEFECT, end to end. Registry A churned before it loaded the scene (three entities
    // made, the first destroyed), so EnTT puts the scene's first button in a recycled slot;
    // registry B is a fresh process and puts it at index 0. A click recorded in A and replayed in
    // B named a slot, and B's slot held another button.
    const std::string scene = threeButtons();

    entt::registry a;
    EntityIds::Attach(a);
    std::vector<entt::entity> dummies;
    for (int i = 0; i < 3; ++i) dummies.push_back(a.create());
    a.destroy(dummies[0]);
    CHECK(SceneSerializer::DeserializeFromString(a, scene).ok);

    entt::registry b;
    EntityIds::Attach(b);
    CHECK(SceneSerializer::DeserializeFromString(b, scene).ok);

    CHECK_MSG(entt::to_entity(byTag(a, "First")) != entt::to_entity(byTag(b, "First")),
              "the churn put the first button in a different slot (the shape of the defect)");
    CHECK_EQ(EntityIds::Of(a, byTag(a, "First")), EntityIds::Of(b, byTag(b, "First")));

    // The player clicks "First" in A, and the tick captures it.
    a.get<UIButtonComponent>(byTag(a, "First")).clickedThisTick = true;
    const auto clicks = UIInput::ClicksThisTick(a);
    CHECK_EQ(clicks.size(), size_t{1});

    InputRecording recording = emptyRun(1);
    recording.ticks[0].clicked = clicks;
    const InputRecording parsed = roundTrip(recording);

    // Replayed in B.
    UIInput::BeginReplayedTickClicks(b, parsed.ticks[0].clicked);
    CHECK_MSG(clickedThisTick(b, "First"), "the click lands on the button it was recorded on");
    CHECK_MSG(!clickedThisTick(b, "Second") && !clickedThisTick(b, "Third"),
              "and on no other: B's slot with the recorded index holds a different button");
}

static void testReplayFormat3AndAVersion2FileStillLoads() {
    // A key is a stable id, or 2^62 plus an index for a button that has none. The writer says
    // version 3 only when a key needs it (an id), so a recording made against a registry with
    // no ids is still version 2, byte for byte as before.
    InputRecording withIds = emptyRun(3);
    setClicks(withIds.ticks[1], {7, kIndexFlag | 3});
    const std::string textThree = InputRecording::Write(withIds);
    CHECK_MSG(textThree.rfind("SUPERSONICREPLAY 3\n", 0) == 0, "an id key makes the file version 3");
    CHECK_MSG(textThree.find(" click 7,4611686018427387907\n") != std::string::npos,
              "and the keys are written whole, the index key with its flag");
    const InputRecording backThree = roundTrip(withIds);
    CHECK_MSG(backThree.ticks.size() == 3 && clicksOf(backThree.ticks[1]) == clicksOf(withIds.ticks[1]),
              "an id key and an index key come back exactly");

    InputRecording indexOnly = emptyRun(3);
    setClicks(indexOnly.ticks[2], {kIndexFlag | 12, kIndexFlag | 3});
    const std::string textTwo = InputRecording::Write(indexOnly);
    CHECK_MSG(textTwo.rfind("SUPERSONICREPLAY 2\n", 0) == 0,
              "a recording whose clicks are all index keys is still version 2");
    CHECK_MSG(textTwo.find(" click 3,12\n") != std::string::npos,
              "with the plain indices a version 2 file always held, sorted");
    const InputRecording backTwo = roundTrip(indexOnly);
    CHECK_MSG(backTwo.ticks.size() == 3 && backTwo.ticks[2].clicked.size() == 2 &&
                  clicksOf(backTwo.ticks[2])[0] == (kIndexFlag | 3) &&
                  clicksOf(backTwo.ticks[2])[1] == (kIndexFlag | 12),
              "and reads back as index keys");

    // A version 2 file somebody made before this build existed, with the buttons it names.
    const std::string old =
        "SUPERSONICREPLAY 2\n"
        "scene a.scene\n"
        "step 3c888889\n"
        "ticks 2\n"
        "t 1 click 0,3\n"
        "end 2\n";
    const InputRecording parsedOld = InputRecording::Parse(old, "v2.replay");
    CHECK_MSG(parsedOld.ok, "a version 2 file still loads: " + parsedOld.error);
    if (parsedOld.ok && parsedOld.ticks.size() == 2) {
        CHECK_MSG(clicksOf(parsedOld.ticks[1]) == std::vector<uint64_t>({kIndexFlag | 0, kIndexFlag | 3}),
                  "its entries are index keys");

        // Replayed into a registry that is not in use, they select the buttons at those indices.
        entt::registry registry;
        std::vector<entt::entity> buttons;
        for (int i = 0; i < 5; ++i) {
            buttons.push_back(registry.create());
            registry.emplace<UIButtonComponent>(buttons.back());
        }
        UIInput::BeginReplayedTickClicks(registry, parsedOld.ticks[1].clicked);
        bool right = true;
        for (size_t i = 0; i < buttons.size(); ++i) {
            const bool wanted = i == 0 || i == 3;
            right = right && registry.get<UIButtonComponent>(buttons[i]).clickedThisTick == wanted;
        }
        CHECK_MSG(right, "and the buttons at indices 0 and 3 are the ones clicked");
    }

    // Version 1 likewise, and a version from the future is refused with the usual message.
    const InputRecording parsedOne = InputRecording::Parse(
        "SUPERSONICREPLAY 1\nticks 1\nt 0 click 5\nend 1\n", "v1.replay");
    CHECK_MSG(parsedOne.ok && clicksOf(parsedOne.ticks[0]) == std::vector<uint64_t>({kIndexFlag | 5}),
              "a version 1 click is an index key too");
    const InputRecording future = InputRecording::Parse("SUPERSONICREPLAY 4\nticks 0\nend 0\n", "v4.replay");
    CHECK_MSG(!future.ok && future.error.find("reads versions 1 to 3") != std::string::npos, future.error);

    // A version 3 file read by hand: keys as written.
    const InputRecording parsedThree = InputRecording::Parse(
        "SUPERSONICREPLAY 3\nticks 1\nt 0 click 7,4611686018427387907\nend 1\n", "v3.replay");
    CHECK_MSG(parsedThree.ok && clicksOf(parsedThree.ticks[0]) == std::vector<uint64_t>({7, kIndexFlag | 3}),
              "a version 3 file's entries are keys as they stand");

    // And a key that is neither an id nor a flagged index is a corrupt file, not a click on nothing:
    // zero, 2^53, an index past 32 bits under the flag, and anything with bit 63 set. (The flag alone,
    // 2^62, is the index key of button 0 and is fine; so is any number from 1 to 2^53 - 1, an id.)
    for (const char* bad : {"0", "9007199254740992", "4611686022722355200", "9223372036854775808", "18446744073709551615"}) {
        const InputRecording refused = InputRecording::Parse(
            std::string("SUPERSONICREPLAY 3\nticks 1\nt 0 click ") + bad + "\nend 1\n", "bad.replay");
        CHECK_MSG(!refused.ok, std::string("a version 3 click of ") + bad + " is not a key");
    }
    const InputRecording tooBig = InputRecording::Parse(
        "SUPERSONICREPLAY 2\nticks 1\nt 0 click 4294967296\nend 1\n", "bad2.replay");
    CHECK_MSG(!tooBig.ok, "a version 2 click past a 32-bit index is not an index");
}

// --- The run seed travels with a recording (S8) -----------------------------------------------------------
//
// A game that wants a different run each time claims a seed from entropy (RandomService::ClaimRunSeed), and a
// replay has no entropy: the file is the only place the numbers the run drew can be asked for again. The line is a
// version 3 key; a recording that never claimed one is the version 2 file it always was.

static void testASeedLineRoundTripsAndOnlyThenIsTheFileVersionThree() {
    // A recording with no seed is written BYTE FOR BYTE as the writer wrote it before the seed existed: these two
    // texts are the output of the writer at the commit before this one (checked out and run), a richer recording
    // and a bare one. Neither carries a seed line and both say version 2.
    InputRecording rich;
    rich.scenePath = "assets/scenes/MainScene.scene";
    rich.fixedDelta = 1.0f / 60.0f;
    rich.ticks.assign(3, Input::TickInput{});
    rich.ticks[1].axes = { { "MoveX", 0.5f } };
    rich.ticks[2].scroll = 1.0f;
    rich.checkpoints = { { 0, 0x0123456789abcdefull }, { 60, 0xfedcba9876543210ull } };
    CHECK_MSG(InputRecording::Write(rich) ==
                  "SUPERSONICREPLAY 2\n"
                  "scene assets/scenes/MainScene.scene\n"
                  "step 3c888889\n"
                  "ticks 3\n"
                  "axis MoveX\n"
                  "checkpoint 0 0123456789abcdef\n"
                  "checkpoint 60 fedcba9876543210\n"
                  "t 1 axis 0=3f000000\n"
                  "t 2 scroll 3f800000\n"
                  "end 3\n",
              "a recording with no seed is written exactly as before");
    InputRecording bare;
    bare.scenePath = "a.scene";
    bare.ticks.assign(2, Input::TickInput{});
    CHECK_MSG(InputRecording::Write(bare) ==
                  "SUPERSONICREPLAY 2\nscene a.scene\nstep 3c888889\nticks 2\nend 2\n",
              "and so is a bare one");

    // With a seed: version 3, the seed line straight after the step, and it comes back exactly.
    InputRecording seeded = rich;
    seeded.checkpoints = { { 0, 0x0123456789abcdefull }, { 2, 0xfedcba9876543210ull } };   // a file only names ticks it reached
    seeded.hasSeed = true;
    seeded.seed = 0x0123456789abcdefull;
    const std::string text = InputRecording::Write(seeded);
    CHECK_MSG(text.rfind("SUPERSONICREPLAY 3\n", 0) == 0, "a seed makes the file version 3");
    CHECK_MSG(text.find("step 3c888889\nseed 0123456789abcdef\nticks 3\n") != std::string::npos,
              "with the seed after the step line");
    const InputRecording back = roundTrip(seeded);
    CHECK_MSG(back.hasSeed && back.seed == 0x0123456789abcdefull, "and it reads back to the bit");
    CHECK_MSG(back.ticks.size() == 3 && back.checkpoints.size() == 2, "with the rest of the file as it was");

    // Zero is a seed (a game can claim 0): the flag is what says there is one, not the number.
    InputRecording zero = bare;
    zero.hasSeed = true;
    zero.seed = 0;
    CHECK_MSG(InputRecording::Write(zero) ==
                  "SUPERSONICREPLAY 3\nscene a.scene\nstep 3c888889\nseed 0000000000000000\nticks 2\nend 2\n",
              "a claimed seed of 0 is written");
    const InputRecording zeroBack = roundTrip(zero);
    CHECK_MSG(zeroBack.hasSeed && zeroBack.seed == 0, "and read back as a seed");

    // The grammar is one union: a seed beside an id click key is one version 3 file with both, and a seed beside
    // index-only clicks is version 3 too (the seed needs it) with the plain index keys intact.
    InputRecording both = emptyRun(3);
    both.hasSeed = true;
    both.seed = 42;
    setClicks(both.ticks[1], {7, kIndexFlag | 3});
    const InputRecording bothBack = roundTrip(both);
    CHECK_MSG(bothBack.hasSeed && bothBack.seed == 42 && clicksOf(bothBack.ticks[1]) == clicksOf(both.ticks[1]),
              "a seed and an id key are one version 3 file and both survive");
    InputRecording indexOnly = emptyRun(3);
    indexOnly.hasSeed = true;
    indexOnly.seed = 9;
    setClicks(indexOnly.ticks[2], {kIndexFlag | 12, kIndexFlag | 3});
    const std::string indexText = InputRecording::Write(indexOnly);
    CHECK_MSG(indexText.rfind("SUPERSONICREPLAY 3\n", 0) == 0 &&
                  indexText.find(" click 4611686018427387907,4611686018427387916\n") != std::string::npos,
              "a seed with index-only clicks is version 3, and in version 3 an index key is written whole, flag and all");
    const InputRecording indexBack = roundTrip(indexOnly);
    CHECK_MSG(indexBack.hasSeed && clicksOf(indexBack.ticks[2]) == std::vector<uint64_t>({kIndexFlag | 3, kIndexFlag | 12}),
              "and they come back, sorted as a file always holds them");
}

static void testVersionThreeIsReadFourIsRefusedAndASeedNeedsVersionThree() {
    for (const int version : {1, 2, 3}) {
        const InputRecording parsed = InputRecording::Parse(
            "SUPERSONICREPLAY " + std::to_string(version) + "\nticks 0\nend 0\n", "v.replay");
        CHECK_MSG(parsed.ok && !parsed.hasSeed, "version " + std::to_string(version) + " is read, with no seed: " + parsed.error);
    }
    const InputRecording four = InputRecording::Parse("SUPERSONICREPLAY 4\nticks 0\nend 0\n", "v4.replay");
    CHECK_MSG(!four.ok && four.error.find("reads versions 1 to 3") != std::string::npos, "version 4 is refused: " + four.error);

    // A version 3 file with no seed line reads as no seed.
    const InputRecording noSeed = InputRecording::Parse("SUPERSONICREPLAY 3\nstep 3c888889\nticks 0\nend 0\n", "n.replay");
    CHECK_MSG(noSeed.ok && !noSeed.hasSeed, "a version 3 file with no seed reads as none");

    // A seed in a file whose magic line cannot carry one is refused, with its line.
    for (const int version : {1, 2}) {
        const InputRecording refused = InputRecording::Parse(
            "SUPERSONICREPLAY " + std::to_string(version) + "\nstep 3c888889\nseed 0123456789abcdef\nticks 0\nend 0\n", "old.replay");
        CHECK_MSG(!refused.ok && refused.error.find("old.replay:3:") != std::string::npos &&
                      refused.error.find("version 3") != std::string::npos,
                  "a seed line in a version " + std::to_string(version) + " file is refused with its line: " + refused.error);
    }

    // Malformed tokens and a second line, all refused with their line numbers.
    const char* badSeeds[] = {"seed 123", "seed 0123456789abcdeg", "seed 0123456789abcdef0", "seed", "seed 0123456789abcdef extra",
                              "seed -123456789abcdef", "seed 0x23456789abcdef"};
    for (const char* line : badSeeds) {
        const InputRecording refused = InputRecording::Parse(
            std::string("SUPERSONICREPLAY 3\n") + line + "\nticks 0\nend 0\n", "bad.replay");
        CHECK_MSG(!refused.ok && refused.error.find("bad.replay:2:") != std::string::npos,
                  std::string("'") + line + "' is not a seed: " + refused.error);
    }
    const InputRecording twice = InputRecording::Parse(
        "SUPERSONICREPLAY 3\nseed 0000000000000001\nseed 0000000000000002\nticks 0\nend 0\n", "two.replay");
    CHECK_MSG(!twice.ok && twice.error.find("two.replay:3:") != std::string::npos, "a second seed line is refused: " + twice.error);

    // And a header keyword may not come after the ticks begin, the seed included.
    const InputRecording late = InputRecording::Parse(
        "SUPERSONICREPLAY 3\nticks 1\nt 0\nseed 0000000000000001\nend 1\n", "late.replay");
    CHECK_MSG(!late.ok, "a seed after the first tick is refused");

    // Upper case hex is read, like every other hex field of the file.
    const InputRecording upper = InputRecording::Parse("SUPERSONICREPLAY 3\nseed ABCDEF0123456789\nticks 0\nend 0\n", "u.replay");
    CHECK_MSG(upper.ok && upper.hasSeed && upper.seed == 0xABCDEF0123456789ull, "upper case digits read");
}

namespace {

// A run as the app makes it, minus the window: a registry, a game that claims a seed from "entropy" in its
// OnAttach and then draws one number a tick from a named stream into a position, checkpoints every 60 ticks. The
// calls are the app's own (InputRecording::CaptureRunSeed on the first tick, PinRunSeed before anything attaches,
// RandomService::ClaimRunSeed), so what this proves is what the app relies on.
struct SeededRun {
    std::vector<uint64_t> checkpoints;   // the hash at ticks 0, 60, 120, ...
    int divergedAt{-1};                  // the first checkpoint tick that disagreed with `expected`, or -1
};

// `deriveLevelSeed`: the game does not use the number it was given directly, it derives its level's root from it
// (RandomService::Reseed) in the same OnAttach, as a game that numbers its levels does. What a recording must then
// keep is the number the game CLAIMED, not the root it derived: the replay's claim is handed the recording's, and the
// game derives the same root from it again.
SeededRun playASeededRun(uint64_t entropy, InputRecording* record, const InputRecording* replay,
                         bool deriveLevelSeed = false) {
    SeededRun run;
    entt::registry registry;
    const entt::entity walker = registry.create();
    registry.emplace<TransformComponent>(walker);

    // SupersonicApp's constructor: a replay pins its recorded seed first.
    if (replay != nullptr) replay->PinRunSeed(registry);
    // The game's OnAttach: it wants a different run each time and asks for entropy; what it USES is what it is given.
    const uint64_t seed = RandomService::Get(registry).ClaimRunSeed(entropy);
    if (deriveLevelSeed) RandomService::Get(registry).Reseed(RandomService::Mix64(seed ^ 0x1E7E15EEDull));

    for (int tick = 0; tick < 180; ++tick) {
        // What RecordingSession::Step does on the first tick it records. The rule there is "the recording has no tick
        // yet", not "tick is 0" (a second tick 0 after a scene load must not take it again: the seed case below runs
        // the class itself for that); this pump has exactly one tick 0, where the two are the same.
        if (record != nullptr && tick == 0) record->CaptureRunSeed(registry);
        if (tick % 60 == 0) {
            const uint64_t hash = StateHash::Compute(registry);
            run.checkpoints.push_back(hash);
            if (replay != nullptr && run.divergedAt < 0) {
                const ReplayCheckpoint* expected = replay->CheckpointAt(static_cast<uint64_t>(tick));
                if (expected != nullptr && expected->hash != hash) run.divergedAt = tick;
            }
            if (record != nullptr) record->checkpoints.push_back(ReplayCheckpoint{static_cast<uint64_t>(tick), hash});
        }
        auto& transform = registry.get<TransformComponent>(walker);
        transform.position.x += RandomService::Get(registry).Stream("walk").Unit() + static_cast<float>(seed & 1u);
    }
    return run;
}

} // namespace

static void testAReplayCarriesTheSeedThatMadeItsRandomness() {
    // Run A claims a seed from entropy, draws in its ticks and records.
    InputRecording recorded = emptyRun(180);
    const SeededRun a = playASeededRun(0xA1A1A1A1A1A1A1A1ull, &recorded, nullptr);
    CHECK_MSG(recorded.hasSeed && recorded.seed == 0xA1A1A1A1A1A1A1A1ull, "the recording kept the seed the game claimed");
    CHECK_EQ(static_cast<int>(a.checkpoints.size()), 3);

    // Through the file, as a person would send it.
    const InputRecording fromFile = roundTrip(recorded);
    CHECK_MSG(fromFile.hasSeed && fromFile.seed == recorded.seed, "and the file kept it");

    // Run B pins the seed from the file. Its game asks for DIFFERENT entropy and is given the recorded seed back,
    // so every checkpoint reproduces.
    const SeededRun b = playASeededRun(0xB2B2B2B2B2B2B2B2ull, nullptr, &fromFile);
    CHECK_MSG(b.divergedAt < 0 && b.checkpoints == a.checkpoints, "a replay with the recorded seed reproduces every checkpoint");

    // Run C is pinned to ANOTHER seed (the file edited): checkpoint 0 agrees (nothing has drawn, so no stream and no
    // seed in the hash yet) and the first checkpoint after a draw does not.
    InputRecording edited = fromFile;
    edited.seed = 0xC3C3C3C3C3C3C3C3ull;
    const SeededRun c = playASeededRun(0xA1A1A1A1A1A1A1A1ull, nullptr, &edited);
    CHECK_MSG(c.divergedAt == 60, "a different seed diverges at the first checkpoint after a draw, tick 60");
    CHECK_MSG(c.checkpoints[0] == a.checkpoints[0], "while checkpoint 0 agrees: nothing had drawn");

    // Run D: the same file with the seed line removed. The game asks for entropy again and is given it, so the
    // run is another run: this is why the seed has to travel.
    InputRecording stripped = fromFile;
    stripped.hasSeed = false;
    stripped.seed = 0;
    const SeededRun d = playASeededRun(0xD4D4D4D4D4D4D4D4ull, nullptr, &stripped);
    CHECK_MSG(d.divergedAt == 60, "a recording without its seed does not reproduce a run that drew from entropy");

    // A game that claims nothing records nothing, and the file is the old one.
    entt::registry quiet;
    InputRecording unclaimed = emptyRun(1);
    unclaimed.CaptureRunSeed(quiet);
    CHECK_MSG(!unclaimed.hasSeed, "no service, no seed");
    RandomService::Get(quiet).Reseed(5);
    unclaimed.CaptureRunSeed(quiet);
    CHECK_MSG(!unclaimed.hasSeed, "and a service whose seed was only set, never claimed, records none");
    CHECK_MSG(InputRecording::Write(unclaimed).rfind("SUPERSONICREPLAY 2\n", 0) == 0, "so the file stays version 2");
}

static void testARecordingKeepsTheSeedAGameClaimedNotTheRootItDerivedFromIt() {
    // A game that numbers its levels claims one seed and derives each level's root from it. The root in force at the
    // first tick is then NOT the claim. If the recording kept the root, the replay would pin it, hand it back to the
    // game's ClaimRunSeed, and the game would derive from the derived root: another run, from the first checkpoint
    // after a draw.
    const uint64_t claim = 0xA1A1A1A1A1A1A1A1ull;
    InputRecording recorded = emptyRun(180);
    const SeededRun a = playASeededRun(claim, &recorded, nullptr, true);
    CHECK_MSG(recorded.hasSeed && recorded.seed == claim, "the recording kept what the game claimed, not the root it derived");

    const InputRecording fromFile = roundTrip(recorded);
    CHECK_MSG(fromFile.hasSeed && fromFile.seed == claim, "and the file did");
    const SeededRun b = playASeededRun(0xB2B2B2B2B2B2B2B2ull, nullptr, &fromFile, true);
    CHECK_MSG(b.divergedAt < 0 && b.checkpoints == a.checkpoints,
              "a replay of a game that derives its root from its claim reproduces every checkpoint");
    CHECK_MSG(a.checkpoints[1] != a.checkpoints[0], "the premise: the run drew, so a wrong root would show at tick 60");
}

static void testAVersionOneRecordingStillReads() {
    // Version 2 only ADDED the wheel, so a version 1 file is a version 2 file
    // that never turned it. Refusing one would throw away every recording made
    // before this build for nothing. Made by writing a real file and turning
    // its magic line back, so it has every line a real one has.
    std::string text = InputRecording::Write(emptyRun(2));
    const std::string current = "SUPERSONICREPLAY 2";
    CHECK_MSG(text.rfind(current, 0) == 0, "this build writes version 2");
    if (text.rfind(current, 0) == 0) text.replace(0, current.size(), "SUPERSONICREPLAY 1");

    const InputRecording parsed = InputRecording::Parse(text, "v1.replay");
    CHECK_MSG(parsed.ok, "a version 1 replay still parses: " + parsed.error);
    CHECK_MSG(parsed.ticks.size() == 2 && parsed.ticks[0].scroll == 0.0f, "with no wheel in it");
}

// A replay file is text a person can edit, so it is also text a person can get
// wrong, and the tick count in its header was an allocation request. The count is
// written twice (the end marker repeats it, to catch truncation) and the tick
// array was sized from it the moment the two agreed.
static void testATickCountIsNotAnAllocationRequest() {
    // Four billion ticks. Each is a few hundred bytes, so this was a terabyte,
    // asked for by a file of forty bytes that passes every check but this one.
    bool threw = false;
    bool ok = true;
    try {
        ok = InputRecording::Parse("SUPERSONICREPLAY 1\nticks 4000000000\nend 4000000000\n", "huge.replay").ok;
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK_MSG(!threw, "a huge tick count is refused, not thrown");
    CHECK_MSG(!ok, "and not accepted");

    // The limit is about 19 hours at 60 ticks a second. A session of one hour
    // parses, whatever it costs, because it is a session somebody could have played.
    CHECK_MSG(InputRecording::Parse("SUPERSONICREPLAY 1\nticks 216000\nend 216000\n", "hour.replay").ok,
              "an hour at 60 Hz is a replay");
}

static void testACountTooBigForTheParserIsNotSilentlyWrapped() {
    // 2^64 + 4 is twenty digits, which the digit-count guard let through, and
    // value * 10 + digit wrapped it to 4 - which matches "end 4", so the file was
    // accepted as a four-tick replay.
    const InputRecording parsed =
        InputRecording::Parse("SUPERSONICREPLAY 1\nticks 18446744073709551620\nend 4\n", "wrapped.replay");
    CHECK_MSG(!parsed.ok, "a count that does not fit in 64 bits is refused, not read modulo 2^64");

    // And the largest count that does fit is read as itself, then refused as too many.
    const InputRecording biggest =
        InputRecording::Parse("SUPERSONICREPLAY 1\nticks 18446744073709551615\nend 18446744073709551615\n",
                              "biggest.replay");
    CHECK(!biggest.ok);
}

// --- the recording session ----------------------------------------------------
//
// setUpRecording, stepRecording and finishRecording used to be members of SupersonicApp, which builds a window, so no case
// could reach them: the in-loop compare of a mid-run checkpoint, the rule that only the FIRST divergence is kept, the
// unreadable-file branch and the stall line were read by no suite and by no script (tools/verify-replay.sh corrupts the LAST
// checkpoint, which only the end of the run compares). HU17 C1 moved them, verbatim, into RecordingSession, and these cases run
// the app's own order around it: Step at the top of a tick, the world moves, the clock counts the tick, Finish at the end.


// --- Widget values: the `uiv` segment (S14, stage 3) -----------------------------------------------------------------------------------------------------------------
//
// A toggle's or a slider's value moves in the UI pass, once per frame and after the ticks, so a tick is HANDED it like a click (UIInput::ValuesThisTick). The file keeps
// it as a LEVEL, delta-encoded like an axis, and the change as an EDGE, which does not carry. Version 3 only when a recording holds one.

namespace {

Input::UiValue toggleEntry(uint64_t key, bool checked, bool changed = false) {
    Input::UiValue value;
    value.key = key;
    value.bits = checked ? 1u : 0u;
    value.changed = changed;
    value.slider = false;
    return value;
}

Input::UiValue sliderEntry(uint64_t key, float level, bool changed = false) {
    Input::UiValue value;
    value.key = key;
    value.bits = bitsOf(level);
    value.changed = changed;
    value.slider = true;
    return value;
}

// The text of tick `index`'s line, or empty when the tick wrote none.
std::string tickLine(const std::string& text, size_t index) {
    const std::string needle = "\nt " + std::to_string(index) + " ";
    const size_t at = text.find(needle);
    if (at == std::string::npos) return {};
    const size_t end = text.find('\n', at + 1);
    return text.substr(at + 1, end == std::string::npos ? std::string::npos : end - at - 1);
}

} // namespace

static void testWidgetValuesAreLevelsWithEdgesAndTheFileIsVersionThree() {
    InputRecording original = emptyRun(8);
    original.ticks[0].uiValues = {toggleEntry(5, false), sliderEntry(5, 0.5f)};
    original.ticks[1].uiValues = {toggleEntry(5, false), sliderEntry(5, 0.5f)};         // nothing moved: no line at all
    original.ticks[2].uiValues = {toggleEntry(5, true, true), sliderEntry(5, 0.5f)};    // the toggle moved and was heard
    original.ticks[3].uiValues = {toggleEntry(5, true), sliderEntry(5, 0.75f, true)};   // the slider moved; the toggle's edge is gone and its level stands
    original.ticks[4].uiValues = {toggleEntry(5, true), sliderEntry(5, 0.75f, true)};   // an edge on a level that did not move: away and back between two ticks
    original.ticks[5].uiValues = {toggleEntry(5, true), sliderEntry(5, 0.25f)};         // a level that moved with no edge: moved while nothing ticked
    original.ticks[6].uiValues = {};                                                     // both widgets are gone (a scene was loaded)
    original.ticks[7].uiValues = {toggleEntry(5, true)};                                 // one is back, and is written in full

    const std::string text = InputRecording::Write(original);
    CHECK_MSG(text.rfind("SUPERSONICREPLAY 3\n", 0) == 0, "a recording that holds a widget value is version 3");
    CHECK_MSG(tickLine(text, 0) == "t 0 uiv t5=00000000,s5=3f000000", "the first tick writes every level: " + tickLine(text, 0));
    CHECK_MSG(tickLine(text, 1).empty(), "a tick that moved nothing writes no line");
    CHECK_MSG(tickLine(text, 2) == "t 2 uiv t5=00000001*", "a moved toggle writes its level and the edge: " + tickLine(text, 2));
    CHECK_MSG(tickLine(text, 3) == "t 3 uiv s5=3f400000*", "only the widget that moved is written: " + tickLine(text, 3));
    CHECK_MSG(tickLine(text, 4) == "t 4 uiv s5=3f400000*", "an edge is written even when the level did not move: " + tickLine(text, 4));
    CHECK_MSG(tickLine(text, 5) == "t 5 uiv s5=3e800000", "a level that moved with no edge has none: " + tickLine(text, 5));
    CHECK_MSG(tickLine(text, 6) == "t 6 uiv t5=-,s5=-", "a widget that is gone is written as gone: " + tickLine(text, 6));
    CHECK_MSG(tickLine(text, 7) == "t 7 uiv t5=00000001", "and one that comes back is written in full: " + tickLine(text, 7));

    const InputRecording parsed = InputRecording::Parse(text, "uiv.replay");
    CHECK_MSG(parsed.ok, "what was written reads back: " + parsed.error);
    if (!parsed.ok || parsed.ticks.size() != original.ticks.size()) return;
    for (size_t i = 0; i < original.ticks.size(); ++i) {
        CHECK_MSG(sameTick(original.ticks[i], parsed.ticks[i]), "tick " + std::to_string(i) + " came back exactly as it went in");
    }

    // The edges, counted: levels persist and edges do not.
    size_t toggleEdges = 0;
    size_t sliderEdges = 0;
    for (const Input::TickInput& tick : parsed.ticks) {
        for (const Input::UiValue& value : tick.uiValues) {
            if (value.changed) (value.slider ? sliderEdges : toggleEdges) += 1;
        }
    }
    CHECK_MSG(toggleEdges == 1 && sliderEdges == 2, "one toggle edge and two slider edges, none carried to a tick that wrote none");
    CHECK_MSG(parsed.ticks[1].uiValues.size() == 2 && parsed.ticks[1].uiValues[1].bits == bitsOf(0.5f), "a tick with no line carries the levels");
    CHECK_MSG(parsed.ticks[6].uiValues.empty(), "and a tick where they are gone carries none");

    // Written again, the parsed recording is the same file.
    CHECK_MSG(InputRecording::Write(parsed) == text, "a parsed recording writes the file it was read from");
}

static void testARecordingWithNoWidgetValueIsTheVersionTwoFileItAlwaysWas() {
    InputRecording plain = emptyRun(6);
    plain.ticks[2].down = {"Fire"};
    plain.ticks[3].clicked = {kIndexFlag | 3u};
    const std::string text = InputRecording::Write(plain);
    CHECK_MSG(text.rfind("SUPERSONICREPLAY 2\n", 0) == 0 && text.find("uiv") == std::string::npos,
              "no widget, no uiv segment, and the version is the one it was before widgets");

    // One widget value on one tick of a long run is enough for 3, and it costs that tick's line and nothing else.
    InputRecording one = emptyRun(120);
    one.ticks[100].uiValues = {sliderEntry(9, 1.0f)};
    const std::string withOne = InputRecording::Write(one);
    CHECK_MSG(withOne.rfind("SUPERSONICREPLAY 3\n", 0) == 0, "a single widget value makes the file version 3");
    CHECK_MSG(tickLine(withOne, 100) == "t 100 uiv s9=3f800000", "written on the tick it appears: " + tickLine(withOne, 100));
    CHECK_MSG(tickLine(withOne, 0).empty() && tickLine(withOne, 99).empty(), "and on no other");
    CHECK_MSG(tickLine(withOne, 101) == "t 101 uiv s9=-", "and is written as gone the tick after, so its level does not outlive it: " + tickLine(withOne, 101));
    const InputRecording back = InputRecording::Parse(withOne, "one.replay");
    CHECK_MSG(back.ok && back.ticks.size() == 120 && sameTick(back.ticks[100], one.ticks[100]) && sameTick(back.ticks[119], one.ticks[119]) &&
                  back.ticks[99].uiValues.empty() && back.ticks[101].uiValues.empty(),
              "and reads back, on that tick only: " + back.error);

    // A version 2 file, as every file before widgets was, still reads and holds none.
    const InputRecording old = InputRecording::Parse(text, "old.replay");
    CHECK_MSG(old.ok && old.ticks.size() == 6 && old.ticks[3].uiValues.empty(), "a version 2 file reads with no widget values");
}

static void testTheWriterDoesNotDependOnTheOrderTheListCameIn() {
    InputRecording canonical = emptyRun(3);
    canonical.ticks[0].uiValues = {toggleEntry(5, false), toggleEntry(9, true), sliderEntry(5, 0.5f)};
    canonical.ticks[1].uiValues = canonical.ticks[0].uiValues;
    canonical.ticks[2].uiValues = {toggleEntry(5, false), toggleEntry(9, true, true), sliderEntry(5, 0.5f)};
    InputRecording shuffled = canonical;
    shuffled.ticks[0].uiValues = {sliderEntry(5, 0.5f), toggleEntry(9, true), toggleEntry(5, false)};
    shuffled.ticks[1].uiValues = {toggleEntry(9, true), sliderEntry(5, 0.5f), toggleEntry(5, false)};
    shuffled.ticks[2].uiValues = {sliderEntry(5, 0.5f), toggleEntry(9, true, true), toggleEntry(5, false)};
    const std::string text = InputRecording::Write(canonical);
    CHECK_MSG(InputRecording::Write(shuffled) == text, "the same values in another order are the same file");
    CHECK_MSG(tickLine(text, 0) == "t 0 uiv t5=00000000,t9=00000001,s5=3f000000", "toggles by key, then sliders by key: " + tickLine(text, 0));
    const InputRecording parsed = InputRecording::Parse(InputRecording::Write(shuffled), "shuffled.replay");
    CHECK_MSG(parsed.ok && parsed.ticks.size() == 3 && sameTick(parsed.ticks[0], canonical.ticks[0]) && sameTick(parsed.ticks[2], canonical.ticks[2]),
              "and reads back in the canonical order: " + parsed.error);
}

static void testAWidgetKeyIsAnIdOrAFlaggedIndexAndKeepsAll64Bits() {
    constexpr uint64_t kBiggestId = 9007199254740991ull;   // 2^53 - 1
    InputRecording original = emptyRun(2);
    original.ticks[0].uiValues = {toggleEntry(1, true), toggleEntry(kBiggestId, false), toggleEntry(kIndexFlag | 7u, true),
                                  sliderEntry(kBiggestId, -0.0f), sliderEntry(kIndexFlag | 7u, 2.5f)};
    original.ticks[1].uiValues = original.ticks[0].uiValues;
    const std::string text = InputRecording::Write(original);
    CHECK_MSG(tickLine(text, 0).find("t4611686018427387911=00000001") != std::string::npos && tickLine(text, 0).find("t9007199254740991=00000000") != std::string::npos,
              "keys are decimal, like a click's, an index key with its flag: " + tickLine(text, 0));
    const InputRecording parsed = InputRecording::Parse(text, "keys.replay");
    CHECK_MSG(parsed.ok && parsed.ticks.size() == 2 && sameTick(parsed.ticks[0], original.ticks[0]) && sameTick(parsed.ticks[1], original.ticks[1]),
              "every key and every bit comes back, a negative zero included: " + parsed.error);
}

static void testAHandWrittenWidgetFileParses() {
    const std::string text =
        "SUPERSONICREPLAY 3\n"
        "step 3c888889\n"
        "ticks 4\n"
        "t 0 uiv t4=00000001,s4=3f800000\n"
        "t 2 uiv s4=3f000000*\n"
        "end 4\n";
    const InputRecording parsed = InputRecording::Parse(text, "typed");
    CHECK_MSG(parsed.ok, "a hand-written widget file parses: " + parsed.error);
    if (!parsed.ok || parsed.ticks.size() != 4) return;
    const std::vector<Input::UiValue> start = {toggleEntry(4, true), sliderEntry(4, 1.0f)};
    CHECK_MSG(parsed.ticks[0].uiValues == start, "tick 0 holds both levels, no edge");
    CHECK_MSG(parsed.ticks[1].uiValues == start, "tick 1 carries them");
    const std::vector<Input::UiValue> moved = {toggleEntry(4, true), sliderEntry(4, 0.5f, true)};
    CHECK_MSG(parsed.ticks[2].uiValues == moved, "tick 2 holds the new slider level and its edge, and the toggle's level");
    const std::vector<Input::UiValue> after = {toggleEntry(4, true), sliderEntry(4, 0.5f)};
    CHECK_MSG(parsed.ticks[3].uiValues == after, "tick 3 carries the levels and not the edge");
    CHECK_MSG(parsed.hasSeed == false, "and nothing else came with it");

    // The same key as a toggle and as a slider is two widgets, in one line.
    const InputRecording both = InputRecording::Parse(
        "SUPERSONICREPLAY 3\nstep 3c888889\nticks 1\nt 0 uiv t4=00000001,s4=3f800000\nend 1\n", "both");
    CHECK_MSG(both.ok && both.ticks.size() == 1 && both.ticks[0].uiValues.size() == 2, "a toggle and a slider with one key are both read: " + both.error);

    // Upper case hex is read, like every other hex field of the file, and the digits need not be padded.
    const InputRecording upper = InputRecording::Parse(
        "SUPERSONICREPLAY 3\nstep 3c888889\nticks 1\nt 0 uiv s4=3F800000,t5=1\nend 1\n", "upper");
    CHECK_MSG(upper.ok && upper.ticks.size() == 1 && upper.ticks[0].uiValues.size() == 2 && upper.ticks[0].uiValues[0] == toggleEntry(5, true) &&
                  upper.ticks[0].uiValues[1] == sliderEntry(4, 1.0f),
              "upper case and short hex read: " + upper.error);
}

static void testAWidgetSegmentInAnOlderFileIsRefusedWithItsLine() {
    for (const int version : {1, 2}) {
        const InputRecording refused = InputRecording::Parse(
            "SUPERSONICREPLAY " + std::to_string(version) + "\nstep 3c888889\nticks 1\nt 0 uiv t5=00000001\nend 1\n", "old.replay");
        CHECK_MSG(!refused.ok && refused.error.find("old.replay:4:") != std::string::npos && refused.error.find("version 3") != std::string::npos &&
                      refused.error.find("uiv") != std::string::npos,
                  "a uiv segment in a version " + std::to_string(version) + " file is refused with its line and the version it belongs to: " + refused.error);
    }
    const InputRecording fine = InputRecording::Parse("SUPERSONICREPLAY 3\nstep 3c888889\nticks 1\nt 0 uiv t5=00000001\nend 1\n", "new.replay");
    CHECK_MSG(fine.ok, "and the same line in a version 3 file is read: " + fine.error);
}

// A toggle's or a slider's level is carried into every tick after the line that wrote it, so the tick array the reader builds holds one UiValue (16 bytes) per
// widget per tick, and the file names the widgets and declares the ticks, each for a few bytes: the same amplification the tick cap exists for (a 2000-widget, 4M-tick
// file was 128 GB). The reader counts the (widget, tick) pairs before it builds anything and refuses a file over its budget.
static std::string widgetNames(int count, const char* level = "3f800000") {
    std::string out;
    for (int i = 1; i <= count; ++i) {
        if (i > 1) out += ",";
        out += "s" + std::to_string(i) + "=" + level;
    }
    return out;
}

static void testAFileThatCarriesMoreWidgetLevelsThanTheBudgetIsRefusedBeforeItIsBuilt() {
    // The boundary, with a small budget so that it can be read: three widgets over four ticks are twelve levels.
    const std::string four = "SUPERSONICREPLAY 3\nstep 3c888889\nticks 4\nt 0 uiv " + widgetNames(3) + "\nend 4\n";
    const InputRecording exact = InputRecording::Parse(four, "exact.replay", 12);
    CHECK_MSG(exact.ok && exact.ticks.size() == 4 && exact.ticks[3].uiValues.size() == 3, "twelve levels under a budget of twelve read: " + exact.error);
    const InputRecording over = InputRecording::Parse(four, "over.replay", 11);
    CHECK_MSG(!over.ok && over.ticks.empty(), "and under a budget of eleven the file is refused and builds nothing");
    CHECK_MSG(over.error.find("over.replay:") != std::string::npos && over.error.find("12") != std::string::npos && over.error.find("11") != std::string::npos &&
                  over.error.find("widget") != std::string::npos,
              "with the file's name, its count and the budget in the words: " + over.error);

    // A widget counts from the line that wrote it, to the last tick or the line that took it away: one widget from tick 2 of 5 is three levels, one gone at tick 3 is three.
    const std::string late = "SUPERSONICREPLAY 3\nstep 3c888889\nticks 5\nt 2 uiv s1=3f800000\nend 5\n";
    CHECK_MSG(InputRecording::Parse(late, "late.replay", 3).ok && !InputRecording::Parse(late, "late.replay", 2).ok, "a widget written at tick 2 of 5 is three levels");
    const std::string gone = "SUPERSONICREPLAY 3\nstep 3c888889\nticks 5\nt 0 uiv s1=3f800000\nt 3 uiv s1=-\nend 5\n";
    CHECK_MSG(InputRecording::Parse(gone, "gone.replay", 3).ok && !InputRecording::Parse(gone, "gone.replay", 2).ok, "and one taken away at tick 3 is three");
    // Two widgets, one of them changed in a later line: its level is carried, not counted twice.
    const std::string changed = "SUPERSONICREPLAY 3\nstep 3c888889\nticks 4\nt 0 uiv s1=3f800000,s2=3f800000\nt 2 uiv s1=40000000\nend 4\n";
    CHECK_MSG(InputRecording::Parse(changed, "changed.replay", 8).ok && !InputRecording::Parse(changed, "changed.replay", 7).ok, "a changed level is the same widget: two widgets over four ticks are eight");
    // The budget is of what a file carries and not of what it writes: a file with no widget costs nothing under a budget of nothing.
    const std::string none = "SUPERSONICREPLAY 2\nstep 3c888889\nticks 4\nend 4\n";
    CHECK_MSG(InputRecording::Parse(none, "none.replay", 0).ok, "a recording that holds no widget is under any budget");

    // The shape that was a hundred gigabytes of a sixty-kilobyte file (two thousand widgets over the four million ticks the tick cap lets a file declare) is refused by the default
    // budget by ARITHMETIC (the asserts below), and is not parsed here: a regression of the budget would build it and take the machine with it. The same shape at a size whose
    // regression is a hundred and sixty megabytes, with a budget to match, is: refused at once, by a refusal and not by an exception.
    const std::string hostile = "SUPERSONICREPLAY 3\nstep 3c888889\nticks 5000\nt 0 uiv " + widgetNames(2000) + "\nend 5000\n";
    bool threw = false;
    bool ok = true;
    try {
        ok = InputRecording::Parse(hostile, "hostile.replay", uint64_t{1} << 20).ok;
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK_MSG(!threw && !ok, "two thousand widgets over five thousand ticks is refused by a budget of a million levels, not thrown");
    static_assert(2000ull * 4194304ull > InputRecording::kMaxWidgetLevels, "the file that was a hundred gigabytes is over the default budget");
    // And a real menu is not: 300 widgets over an hour at 60 Hz are 65M levels, a session somebody could have played, inside the default budget (not parsed here: it is a gigabyte).
    static_assert(300ull * 216000ull <= InputRecording::kMaxWidgetLevels && 311ull * 216000ull > InputRecording::kMaxWidgetLevels, "the default budget's edge is a bit over 310 widgets for an hour");
}

// The peak resident size of this process so far, in megabytes: read from the kernel on Linux and zero elsewhere, where the check below then asserts nothing (the number of checks
// is the same on every platform, which the suite's floor needs; the handoff says the memory check ran on Linux only).
static long peakResidentMegabytes() {
#if defined(__linux__)
    struct rusage usage;
    if (getrusage(RUSAGE_SELF, &usage) == 0) return usage.ru_maxrss / 1024;   // kilobytes on Linux
#endif
    return 0;
}

static void testTheLinesBeforeTheBudgetIsCheckedHoldNoMoreThanTheFileSaid() {
    // The reader used to give every tick LINE a copy of the whole map of carried levels, so a file of 700 kilobytes (2000 widgets, then twenty thousand lines of a button
    // press) held 40 million map nodes, several gigabytes, before the budget could be looked at. A line holds what it wrote. Here eight thousand lines under two thousand widgets
    // (a gigabyte under the old reading) are refused by a budget of a million levels, and the process's peak size does not move by more than a fifth of that gigabyte.
    std::string text = "SUPERSONICREPLAY 3\nstep 3c888889\nticks 10000\naction Jump\nt 0 uiv " + widgetNames(2000) + "\n";
    for (int tick = 1; tick <= 8000; ++tick) text += "t " + std::to_string(tick) + " press 0\n";
    text += "end 10000\n";
    const long before = peakResidentMegabytes();
    bool threw = false;
    bool ok = true;
    try {
        ok = InputRecording::Parse(text, "many.replay", uint64_t{1} << 20).ok;
    } catch (const std::exception&) {
        threw = true;
    }
    const long grew = peakResidentMegabytes() - before;
    CHECK_MSG(!threw && !ok, "eight thousand lines under two thousand widgets is refused, not thrown");
    CHECK_MSG(grew < 200, "and the lines before the budget was looked at held no more than the file said: the peak grew by " + std::to_string(grew) + " MB");
    // The same lines with a budget it fits are read, and every tick still carries its two thousand levels.
    const std::string small = "SUPERSONICREPLAY 3\nstep 3c888889\nticks 30\naction Jump\nt 0 uiv " + widgetNames(40) + "\nt 7 press 0\nt 9 uiv s3=40000000*,s41=3f800000\nend 30\n";
    const InputRecording read = InputRecording::Parse(small, "small.replay");
    CHECK_MSG(read.ok && read.ticks.size() == 30, "a small one reads: " + read.error);
    if (read.ok && read.ticks.size() == 30) {
        CHECK_MSG(read.ticks[6].uiValues.size() == 40 && read.ticks[7].uiValues.size() == 40 && read.ticks[8].uiValues.size() == 40, "the levels are carried over a line that wrote none");
        CHECK_MSG(read.ticks[9].uiValues.size() == 41 && read.ticks[29].uiValues.size() == 41, "and a line that adds one is carried to the end");
        CHECK_MSG(read.ticks[9].uiValues[2].bits == 0x40000000u && read.ticks[9].uiValues[2].changed && !read.ticks[10].uiValues[2].changed && read.ticks[10].uiValues[2].bits == 0x40000000u,
                  "a level written at tick 9 is carried and its edge is not");
    }
}

static void testACorruptWidgetSegmentIsRefusedRatherThanGuessedAt() {
    struct Case {
        const char* body;       // the tick lines, after "ticks 3"
        int line;               // the line the error must name
        const char* fragment;   // what the error must say
        const char* what;
    };
    const Case cases[] = {
        {"t 0 uiv\n", 4, "has no value", "a segment with no value"},
        {"t 0 uiv t5\n", 4, "not a widget value", "an entry with no ="},
        {"t 0 uiv t5=00000001,\n", 4, "not a widget value", "an empty entry after a comma"},
        {"t 0 uiv ,t5=00000001\n", 4, "not a widget value", "an empty entry before one"},
        {"t 0 uiv t5=\n", 4, "not a widget value", "an entry with no level"},
        {"t 0 uiv t5=*\n", 4, "not a widget value", "an edge and no level"},
        {"t 0 uiv t5=0000000g\n", 4, "not a widget value", "a level that is not hex"},
        {"t 0 uiv t5=000000001\n", 4, "not a widget value", "a level of nine digits"},
        {"t 0 uiv t5=00000001**\n", 4, "not a widget value", "two edges"},
        {"t 0 uiv x5=00000001\n", 4, "toggle (t) or a slider (s)", "a kind that is not t or s"},
        {"t 0 uiv 5=00000001\n", 4, "toggle (t) or a slider (s)", "no kind at all"},
        {"t 0 uiv T5=00000001\n", 4, "toggle (t) or a slider (s)", "a capital kind"},
        {"t 0 uiv t=00000001\n", 4, "neither an entity id", "no key"},
        {"t 0 uiv t0=00000001\n", 4, "neither an entity id", "key zero"},
        {"t 0 uiv t-5=00000001\n", 4, "neither an entity id", "a negative key"},
        {"t 0 uiv t5x=00000001\n", 4, "neither an entity id", "a key that is not a number"},
        {"t 0 uiv t9007199254740992=00000001\n", 4, "neither an entity id", "a key past the biggest id that is not an index key"},
        {"t 0 uiv t18446744073709551616=00000001\n", 4, "neither an entity id", "a key that wraps a 64-bit integer"},
        {"t 0 uiv t4611686018427387904000=00000001\n", 4, "neither an entity id", "a key far past 64 bits"},
        {"t 0 uiv t5=00000002\n", 4, "is 0 or 1", "a toggle that is neither checked nor not"},
        {"t 0 uiv t5=3f800000\n", 4, "is 0 or 1", "a toggle holding a float"},
        {"t 0 uiv t5=00000001,t5=00000000\n", 4, "twice", "one toggle twice in a line"},
        {"t 0 uiv s5=3f800000,s5=3f800000*\n", 4, "twice", "one slider twice in a line"},
        {"t 0 uiv t5=00000001 uiv t6=00000001\n", 4, "second 'uiv'", "two uiv segments on one tick"},
        {"t 0 uiv t5=-\n", 4, "never had", "a widget gone that never was"},
        {"t 0 uiv t5=00000001\nt 1 uiv t5=-*\n", 5, "no edge", "an edge on a widget that is gone"},
        {"t 0 uiv t5=00000001\nt 1 uiv t5=-\nt 2 uiv t5=-\n", 6, "never had", "a widget gone twice"},
        {"t 0 uiv t5=00000001\nt 1 uiv s5=-\n", 5, "never had", "a slider gone that was a toggle"},
    };
    for (const Case& c : cases) {
        const InputRecording refused = InputRecording::Parse(
            std::string("SUPERSONICREPLAY 3\nstep 3c888889\nticks 3\n") + c.body + "end 3\n", "bad.replay");
        CHECK_MSG(!refused.ok && refused.error.find("bad.replay:" + std::to_string(c.line) + ":") != std::string::npos &&
                      refused.error.find(c.fragment) != std::string::npos,
                  std::string(c.what) + " is refused with its line and its own words: " + refused.error);
    }

    // And the controls that a refusal means something: the case table's good neighbours read.
    const char* good[] = {"t 0 uiv t5=00000001*\n", "t 0 uiv t5=00000001,s5=3f800000*\n", "t 0 uiv s4611686018427387911=3f800000\n",
                          "t 0 uiv t5=00000001\nt 1 uiv t5=-\nt 2 uiv t5=00000000\n", "t 0 uiv t9007199254740991=00000001\n"};
    for (const char* body : good) {
        const InputRecording read = InputRecording::Parse(std::string("SUPERSONICREPLAY 3\nstep 3c888889\nticks 3\n") + body + "end 3\n", "good.replay");
        CHECK_MSG(read.ok && read.ticks.size() == 3, std::string("the neighbour of the refusals reads: ") + body + read.error);
    }

    // A header keyword after the ticks is still refused, and a file cut in the middle of a widget line still is not a whole file.
    const InputRecording cut = InputRecording::Parse("SUPERSONICREPLAY 3\nstep 3c888889\nticks 3\nt 0 uiv t5=0000", "cut.replay");
    CHECK_MSG(!cut.ok, "a file cut off inside a widget entry is not readable");
}

namespace {

constexpr const char* kSessionScene = "assets/scenes/SessionTest.scene";

fs::path sessionFile(const std::string& name) { return scratchDirectory() / ("session_" + name + ".replay"); }

// The world around a session as the app has it: the clock in the registry's context, and a body the "game" moves by what the
// tick was handed (an axis), so the state hash depends on the recorded input as well as on the tick count.
struct SessionWorld {
    entt::registry registry;
    entt::entity body{entt::null};

    explicit SessionWorld(float fixedDelta = 1.0f / 60.0f) {
        registry.ctx().emplace<SimulationClock>().fixedDelta = fixedDelta;
        body = registry.create();
        registry.emplace<TransformComponent>(body);
    }

    uint64_t clockTick() const { return registry.ctx().get<SimulationClock>().tick; }

    // One tick in the app's order. A recording run reads live devices (a key held in bursts of three ticks in five); a replay
    // is handed its recorded tick by Step and reads none. False when the session ended the run (a replay out of ticks).
    bool tick(RecordingSession& session, bool drivingTheDevices) {
        auto& clock = registry.ctx().get<SimulationClock>();
        if (drivingTheDevices) {
            RawInputState state{};
            state.keys[Key::D] = (clock.tick % 5) < 3;
            Input::Update(state);
            Input::BeginTickInput();
        }
        if (!session.Step(registry, clock.runTick)) return false;
        registry.get<TransformComponent>(body).position.x += Input::GetAxis("MoveX") * 0.1f + 0.01f;
        ++clock.tick;
        ++clock.runTick;   // S19: the tick advances both, as SimulationDriver::Simulate's `clock` step does
        Input::EndReplayedTick();
        return true;
    }
};

void restDevices() {
    resetDevices();
    Input::BindAxisKeys("MoveX", Key::D, Key::A);
}

std::string textOf(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

struct Recorded {
    InputRecording file;        // read back from the disk, as a replay reads it
    uint64_t finalHash{0};      // the hash of the world the run ended in
};

// Records `ticks` ticks of a world whose devices a person is working, through the session, and keeps what the file holds.
Recorded recordASession(const std::string& name, size_t ticks) {
    Recorded out;
    restDevices();
    SessionWorld world;
    RecordingSession session;
    const fs::path file = sessionFile(name);
    std::error_code ec;
    fs::remove(file, ec);
    CHECK_MSG(session.SetUp(world.registry, {"", file.string()}, kSessionScene), "a recording starts");
    for (size_t i = 0; i < ticks; ++i) {
        const bool ran = world.tick(session, true);
        CHECK_MSG(ran, "a recording never ends the run");
        if (!ran) break;
    }
    std::ostringstream said;
    CHECK_MSG(session.Finish(world.registry, file.string(), said), "the recording was written");
    CHECK_MSG(said.str().empty(), "a recording says nothing on stdout: its 'Wrote' line goes to the log");
    out.finalHash = StateHash::Compute(world.registry);
    out.file = InputRecording::Load(file.string());
    CHECK_MSG(out.file.ok, "what the session wrote reads back: " + out.file.error);
    restDevices();
    return out;
}

// A replay session over `recording`, saved first (so a case may have corrupted it), on a world whose devices are at rest: only
// the file can drive it.
struct ReplayRig {
    SessionWorld world;
    RecordingSession session;
    bool started{false};

    ReplayRig(const InputRecording& recording, const std::string& name, float startingDelta = 1.0f / 30.0f)
        : world(startingDelta) {
        restDevices();
        const fs::path file = sessionFile(name);
        std::string error;
        const bool saved = InputRecording::Save(recording, file.string(), error);
        CHECK_MSG(saved, "the replay file is written: " + error);
        started = saved && session.SetUp(world.registry, {file.string(), ""}, kSessionScene);
        CHECK_MSG(started, "the replay starts");
    }
    ~ReplayRig() { resetDevices(); }

    // Runs ticks until the clock reads `until` or the session ends the run; the number that ran.
    uint64_t runTo(uint64_t until) {
        while (world.clockTick() < until) {
            if (!world.tick(session, false)) break;
        }
        return world.clockTick();
    }
};

ReplayCheckpoint& checkpointOf(InputRecording& recording, uint64_t tick) {
    for (ReplayCheckpoint& checkpoint : recording.checkpoints) {
        if (checkpoint.tick == tick) return checkpoint;
    }
    CHECK_MSG(false, "the recording has a checkpoint at tick " + std::to_string(tick));
    static ReplayCheckpoint none;
    return none;
}

int loggedCount(Log::Level level, const std::string& category, const std::string& needle) {
    int count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level == level && entry.category == category && entry.message.find(needle) != std::string::npos) ++count;
    }
    return count;
}

} // namespace

// S14, stage 4: the first frame navigation is on registers six actions, and a recording made across that moment must replay in a process that never turned navigation on.
namespace {

struct NavigationRun {
    Recorded recorded;
    std::string text;       // the file as written
};

// One tick of a "game" whose body is moved by what the tick was handed: the MoveX axis as SessionWorld's, and the navigation's own actions (a menu that reads them in a
// tick, as a game with a pause menu does). `turnOnAt` is the tick at which the game turns navigation on: the frame owner publishes before the tick that follows it.
bool navigationTick(SessionWorld& world, RecordingSession& session, bool drivingTheDevices, uint64_t turnOnAt) {
    auto& clock = world.registry.ctx().get<SimulationClock>();
    if (drivingTheDevices) {
        if (clock.tick == turnOnAt) {
            UICanvas::UINavigationSettings settings;
            settings.enabled = true;
            world.registry.ctx().insert_or_assign(settings);
            UIInput::PublishNavigationInput(world.registry, true);   // registers the six actions, as the app's frame does
        }
        RawInputState state{};
        state.keys[Key::D] = (clock.tick % 5) < 3;
        state.keys[Key::Down] = clock.tick >= 6 && clock.tick < 9;
        state.keys[Key::Enter] = clock.tick >= 9 && clock.tick < 11;
        Input::Update(state);
        Input::BeginTickInput();
    }
    if (!session.Step(world.registry, clock.runTick)) return false;
    float push = Input::GetAxis("MoveX") * 0.1f + 0.01f;
    if (Input::IsDown("UIDown")) push += 0.5f;
    if (Input::IsDown("UIAccept")) push += 0.25f;
    world.registry.get<TransformComponent>(world.body).position.x += push;
    ++clock.tick;
    ++clock.runTick;
    Input::EndReplayedTick();
    return true;
}

NavigationRun recordNavigationRun(const std::string& name, uint64_t turnOnAt) {
    NavigationRun out;
    restDevices();
    SessionWorld world;
    RecordingSession session;
    const fs::path file = sessionFile(name);
    std::error_code ec;
    fs::remove(file, ec);
    CHECK_MSG(session.SetUp(world.registry, {"", file.string()}, kSessionScene), "a recording starts");
    for (uint64_t i = 0; i < 14; ++i) {
        const bool ran = navigationTick(world, session, true, turnOnAt);
        CHECK_MSG(ran, "a recording never ends the run");
        if (!ran) break;
    }
    std::ostringstream said;
    CHECK_MSG(session.Finish(world.registry, file.string(), said), "the recording was written");
    out.recorded.finalHash = StateHash::Compute(world.registry);
    out.recorded.file = InputRecording::Load(file.string());
    CHECK_MSG(out.recorded.file.ok, "what the session wrote reads back: " + out.recorded.file.error);
    out.text = textOf(file);
    restDevices();
    return out;
}

} // namespace

static void testASessionThatTurnsNavigationOnMidRecordingReplaysInAProcessThatNeverDid() {
    const NavigationRun withNavigation = recordNavigationRun("nav_midway", 5);
    // The header lists the actions the ticks mention, and a tick mentions an action that is held in it: the two this run holds, registered at tick 5.
    for (const char* name : {"UIDown", "UIAccept"}) {
        CHECK_MSG(withNavigation.text.find(name) != std::string::npos, std::string("the recording's header lists ") + name + ", registered at tick 5");
    }
    CHECK_MSG(withNavigation.text.rfind("SUPERSONICREPLAY 2", 0) == 0, "and the file is still the version 2 file it always was: no widget, no seed");

    // The control: the same devices with navigation never turned on land elsewhere, so what the tick read of the navigation actions is in the hash.
    const NavigationRun without = recordNavigationRun("nav_never", 100);
    CHECK_MSG(without.recorded.finalHash != withNavigation.recorded.finalHash, "without navigation the same key presses move the body less");
    CHECK_MSG(without.text.find("UIDown") == std::string::npos, "and its file names none of the six");

    // Replayed by a process that has not enabled navigation and has none of the six bound: the file alone drives the actions.
    ReplayRig rig(withNavigation.recorded.file, "nav_midway_replay");
    bool every = true;
    for (uint64_t tick = 0; tick < 14 && every; ++tick) every = navigationTick(rig.world, rig.session, false, 5);
    CHECK_MSG(every, "all fourteen recorded ticks run");
    CHECK_MSG(!rig.session.Diverged(), "no checkpoint of the replay disagreed");
    CHECK_MSG(StateHash::Compute(rig.world.registry) == withNavigation.recorded.finalHash, "and it lands on the hash the recording ended on");
    std::ostringstream verdict;
    CHECK(rig.session.Finish(rig.world.registry, "", verdict));
    CHECK_MSG(verdict.str().rfind("Replay reproduced 14 of 14 recorded tick(s)", 0) == 0, "with the verdict the scripts grep: " + verdict.str());
    CHECK_MSG(!Input::IsDown("UIDown"), "and the replaying process never had the actions bound");
}

// A recorder with a limit (--record-limit) stops at it and the run goes on; so does one whose widget levels would pass what the reader takes. What is written is a whole file
// that replays on its own. It holds the periodic checkpoints and none at its end: a checkpoint there would be taken at the top of a tick and compared after a frame.
static void testARecordingStopsAtItsLimitAndTheRunGoesOn() {
    {
        restDevices();
        SessionWorld world;
        RecordingSession session;
        const fs::path file = sessionFile("limited");
        std::error_code ec;
        fs::remove(file, ec);
        session.SetRecordLimit(130);
        CHECK(session.SetUp(world.registry, {"", file.string()}, kSessionScene));
        bool every = true;
        for (int i = 0; i < 200; ++i) every = every && world.tick(session, true);
        CHECK_MSG(every, "the run goes on past the limit");
        CHECK_EQ(world.clockTick(), uint64_t{200});
        CHECK_EQ(session.RecordingTickCount(), size_t{130});
        CHECK_MSG(session.Recording(), "still a recording run: it is written at the end");
        std::ostringstream said;
        CHECK(session.Finish(world.registry, file.string(), said));
        const InputRecording read = InputRecording::Load(file.string());
        CHECK_MSG(read.ok, "the limited recording reads: " + read.error);
        CHECK_EQ(read.ticks.size(), size_t{130});
        CHECK_EQ(read.checkpoints.size(), size_t{3});
        if (read.checkpoints.size() == 3) CHECK_EQ(read.checkpoints.back().tick, uint64_t{120});

        ReplayRig rig(read, "limited_replay");
        CHECK_EQ(rig.runTo(200), uint64_t{130});
        std::ostringstream verdict;
        CHECK(rig.session.Finish(rig.world.registry, "", verdict));
        CHECK_MSG(!rig.session.Diverged() && verdict.str() == "Replay reproduced 130 of 130 recorded tick(s) across 3 checkpoint(s).\n", verdict.str());
    }
    {   // a limit the run never reaches changes nothing: the file of the same run with none
        const Recorded free = recordASession("limit_free", 70);
        restDevices();
        SessionWorld world;
        RecordingSession session;
        const fs::path file = sessionFile("limit_far");
        session.SetRecordLimit(1000);
        CHECK(session.SetUp(world.registry, {"", file.string()}, kSessionScene));
        for (int i = 0; i < 70; ++i) world.tick(session, true);
        std::ostringstream said;
        CHECK(session.Finish(world.registry, file.string(), said));
        CHECK_MSG(textOf(file) == textOf(sessionFile("limit_free")), "byte for byte");
        CHECK(free.file.ticks.size() == 70);
    }
    {   // the widget budget: a slider is one level a tick, so a budget of 50 keeps 50 ticks, a file that reads under that very budget
        restDevices();
        SessionWorld world;
        world.registry.emplace<UISliderComponent>(world.registry.create());
        RecordingSession session;
        const fs::path file = sessionFile("limit_widgets");
        session.SetRecordLimit(0, 50);
        CHECK(session.SetUp(world.registry, {"", file.string()}, kSessionScene));
        for (int i = 0; i < 80; ++i) world.tick(session, true);
        CHECK_EQ(session.RecordingTickCount(), size_t{50});
        std::ostringstream said;
        CHECK(session.Finish(world.registry, file.string(), said));
        const InputRecording read = InputRecording::Parse(textOf(file), "limit_widgets", 50);
        CHECK_MSG(read.ok, "read under the budget it was kept to: " + read.error);
        CHECK_EQ(read.ticks.size(), size_t{50});
    }
    resetDevices();
}

static void testARecordingSessionStepsAndStopsWhereTheAppDid() {
    // A session with neither path is the plain run: nothing recorded, nothing replayed, every tick accepted, nothing said.
    {
        SessionWorld plain;
        RecordingSession none;
        std::ostringstream said;
        CHECK_MSG(none.SetUp(plain.registry, {"", ""}, kSessionScene), "a run with neither flag starts");
        CHECK_MSG(!none.Recording() && !none.Replaying() && !none.Diverged() && !none.Stalled(), "and is neither");
        CHECK_EQ(none.ReplayTickCount(), size_t{0});
        bool every = true;
        for (uint64_t tick = 0; tick < 130; ++tick) every = every && none.Step(plain.registry, tick);
        CHECK_MSG(every, "every tick of a plain run is accepted");
        CHECK_MSG(none.Finish(plain.registry, "", said) && said.str().empty(), "and the end of it says nothing");
    }

    // RECORDING: the clock's step goes into the file (a scene that authors 20 Hz records 20 Hz), the checkpoints sit at tick 0,
    // every 60 and at the tick the run stopped on, and what the devices did is in the ticks.
    const Recorded run = recordASession("steps", 130);
    CHECK_EQ(run.file.ticks.size(), size_t{130});
    CHECK_MSG(run.file.scenePath == kSessionScene, "the file names the scene it was recorded against");
    CHECK_EQ(bitsOf(run.file.fixedDelta), bitsOf(1.0f / 60.0f));
    CHECK_EQ(run.file.checkpoints.size(), size_t{4});
    if (run.file.checkpoints.size() == 4) {
        CHECK_EQ(run.file.checkpoints[0].tick, uint64_t{0});
        CHECK_EQ(run.file.checkpoints[1].tick, uint64_t{60});
        CHECK_EQ(run.file.checkpoints[2].tick, uint64_t{120});
        CHECK_MSG(run.file.checkpoints[3].tick == 130 && run.file.checkpoints[3].hash == run.finalHash,
                  "and the last is the world the run ended in, at the tick it stopped on");
    }
    CHECK_NEAR(axisIn(run.file.ticks[0], "MoveX"), 1.0f);    // the key was down on tick 0 ...
    CHECK_NEAR(axisIn(run.file.ticks[4], "MoveX"), 0.0f);    // ... and up on tick 4

    {   // the step comes from the clock; the default tick stands in where the clock has none
        const fs::path file = sessionFile("steps_twenty_hertz");
        SessionWorld slow(1.0f / 20.0f);
        RecordingSession session;
        CHECK(session.SetUp(slow.registry, {"", file.string()}, kSessionScene));
        CHECK(session.Step(slow.registry, 0));
        std::ostringstream said;
        CHECK(session.Finish(slow.registry, file.string(), said));
        const InputRecording twenty = InputRecording::Load(file.string());
        CHECK_MSG(twenty.ok, "a 20 Hz recording reads back: " + twenty.error);
        CHECK_EQ(bitsOf(twenty.fixedDelta), bitsOf(1.0f / 20.0f));
        // Finish writes its final checkpoint only where the run has none at that tick: this run stopped on tick 0, whose
        // checkpoint Step already took, and a second one at the same tick would be a file that compares it twice.
        CHECK_MSG(twenty.checkpoints.size() == 1 && twenty.checkpoints[0].tick == 0,
                  "a run that stopped on a tick that has its checkpoint writes no second one there");

        // A world with NO clock. InputRecording's own default is the same 1/60, so this alone cannot tell the fallback from
        // the struct's default (the zero-step clock below can); it holds that the literal 1/60 is what the file says, which
        // is the `step 3c888889` of every hand-written file in this suite.
        entt::registry clockless;
        RecordingSession bare;
        const fs::path bareFile = sessionFile("steps_no_clock");
        CHECK(bare.SetUp(clockless, {"", bareFile.string()}, kSessionScene));
        CHECK(bare.Step(clockless, 0));
        CHECK(bare.Finish(clockless, bareFile.string(), said));
        CHECK_EQ(bitsOf(kDefaultGameTick), uint32_t{0x3C888889u});
        CHECK_EQ(bitsOf(InputRecording::Load(bareFile.string()).fixedDelta), uint32_t{0x3C888889u});

        // A world whose clock has a step of 0 (a world a scene has not yet given one): the session records the default tick
        // and not the 0, which is what `clock->fixedDelta > 0.0f` is for. This is the case that can fail: a file with a step
        // of 0 is one Load refuses ("is not a step"), so a session that copied the 0 would write a recording nobody could
        // replay.
        SessionWorld halted(0.0f);
        RecordingSession stopped;
        const fs::path zeroFile = sessionFile("steps_zero");
        CHECK(stopped.SetUp(halted.registry, {"", zeroFile.string()}, kSessionScene));
        CHECK(stopped.Step(halted.registry, 0));
        CHECK(stopped.Finish(halted.registry, zeroFile.string(), said));
        const InputRecording fromZero = InputRecording::Load(zeroFile.string());
        CHECK_MSG(fromZero.ok, "a recording of a clock with no step is a file that reads: " + fromZero.error);
        CHECK_EQ(bitsOf(fromZero.fixedDelta), uint32_t{0x3C888889u});
    }

    // REPLAYING: the step is the file's and not the world's, every recorded tick is accepted, the tick one past the end is not
    // (the loop stops there, rather than feed the run nothing and call it a reproduction), and the run lands where it did.
    ReplayRig rig(run.file, "steps");
    CHECK_MSG(rig.session.Replaying() && !rig.session.Recording(), "a replay replays");
    CHECK_EQ(rig.session.ReplayTickCount(), size_t{130});
    CHECK_EQ(bitsOf(rig.world.registry.ctx().get<SimulationClock>().fixedDelta), bitsOf(run.file.fixedDelta));
    CHECK_EQ(rig.runTo(130), uint64_t{130});
    CHECK_MSG(!rig.session.Step(rig.world.registry, 130), "the tick past the recording is refused ...");
    CHECK_MSG(!rig.session.Step(rig.world.registry, 131), "... and every one after it");
    CHECK_MSG(!rig.session.Diverged(), "a faithful replay did not diverge");
    CHECK_MSG(StateHash::Compute(rig.world.registry) == run.finalHash, "and landed on the recorded world, from the file alone");
    std::ostringstream verdict;
    CHECK(rig.session.Finish(rig.world.registry, "", verdict));
    CHECK_MSG(verdict.str() == "Replay reproduced 130 of 130 recorded tick(s) across 4 checkpoint(s).\n",
              "the verdict line the scripts grep keeps its words: " + verdict.str());

    // THE CONTROL that keeps the line above from passing for nothing: the same 130 ticks with the devices at rest and no
    // recording land somewhere else, so the replay's landing is the file's doing.
    SessionWorld idle;
    RecordingSession plain;
    CHECK(plain.SetUp(idle.registry, {"", ""}, kSessionScene));
    restDevices();
    for (int i = 0; i < 130; ++i) idle.tick(plain, false);
    CHECK_MSG(StateHash::Compute(idle.registry) != run.finalHash, "without the recorded input the run ends elsewhere");
    resetDevices();
}

static void testReplayExhaustedIsTheOneRuleTheEndOfAReplayIsDecidedBy() {
    // HU17, C6. `Step` refused a tick at or past the recording's end with a comparison of its own (`tick >= ticks.size()`); a loop with no
    // window (RunHeadless) has to ask the same question at the top of a frame, and a second copy of the rule in a caller is what S19's
    // scene lines and S26's input source would each have had to find and edit. It is ONE function now, asked by both.
    {   // a session that replays nothing is never exhausted, whatever the tick (a recording has no end of its own to run out of)
        SessionWorld plain;
        RecordingSession none;
        CHECK(none.SetUp(plain.registry, {"", ""}, kSessionScene));
        CHECK_MSG(!none.ReplayExhausted(0) && !none.ReplayExhausted(130) && !none.ReplayExhausted(~uint64_t{0}), "a plain run never runs out");
        const fs::path file = sessionFile("exhausted_recording");
        SessionWorld recording;
        RecordingSession writing;
        CHECK(writing.SetUp(recording.registry, {"", file.string()}, kSessionScene));
        CHECK_MSG(writing.Recording() && !writing.ReplayExhausted(0) && !writing.ReplayExhausted(1000), "nor does a recording");
    }

    const Recorded run = recordASession("exhausted", 130);
    ReplayRig rig(run.file, "exhausted");
    CHECK_EQ(rig.session.ReplayTickCount(), size_t{130});
    CHECK_MSG(!rig.session.ReplayExhausted(0), "the first tick is there");
    CHECK_MSG(!rig.session.ReplayExhausted(129), "so is the last recorded one (index 129 of 130)");
    CHECK_MSG(rig.session.ReplayExhausted(130), "the tick AT the count is the first one that is not");
    CHECK_MSG(rig.session.ReplayExhausted(131) && rig.session.ReplayExhausted(~uint64_t{0}), "and every one after it");

    // Step and the rule agree at every tick on both sides of the end: the loop stops exactly where the rule says it has run out.
    bool agree = true;
    for (uint64_t tick = 0; tick < 136; ++tick) {
        agree = agree && (rig.session.Step(rig.world.registry, tick) == !rig.session.ReplayExhausted(tick));
    }
    CHECK_MSG(agree, "Step accepts a tick exactly when the replay is not exhausted at it");
    resetDevices();

    // A replay with no ticks has none to give from the first.
    InputRecording empty = run.file;
    empty.ticks.clear();
    empty.checkpoints.clear();
    ReplayRig nothing(empty, "exhausted_empty");
    CHECK_MSG(nothing.session.Replaying() && nothing.session.ReplayExhausted(0), "an empty recording is exhausted at tick 0");
}

static void testAMidRunCheckpointIsComparedBeforeItsTick() {
    // The in-loop compare. The last checkpoint is compared only by Finish (a replay out of ticks leaves Step before its compare),
    // so the corrupted-LAST-checkpoint control of tools/verify-replay.sh never reaches this one: a rewritten checkpoint at tick
    // 60 is the way to see it, here and, through the app, in that script's tick-60 step (added by HU17 C0).
    const Recorded run = recordASession("midrun", 130);
    InputRecording corrupted = run.file;
    const uint64_t truth = checkpointOf(corrupted, 60).hash;
    checkpointOf(corrupted, 60).hash = truth ^ 1ull;

    ReplayRig rig(corrupted, "midrun");
    Log::Clear();
    CHECK_EQ(rig.runTo(60), uint64_t{60});
    CHECK_MSG(!rig.session.Diverged(), "nothing before tick 60 disagreed (tick 0's checkpoint is compared too)");

    // Tick 60: the compare is at the TOP of the tick, against the world after 60 ticks, and the run goes on.
    CHECK_MSG(rig.world.tick(rig.session, false), "a divergence does not stop the replay: Step(60) still returns true");
    CHECK_MSG(rig.session.Diverged(), "and it is seen at tick 60, in the loop, not at the end");
    CHECK_EQ(rig.session.DivergedAtTick(), uint64_t{60});
    CHECK_MSG(rig.session.ExpectedHash() == (truth ^ 1ull), "the expected hash is the file's");
    CHECK_MSG(rig.session.ActualHash() == truth, "the actual one is the world's before the tick ran (what the recorder saw)");
    CHECK_EQ(loggedCount(Log::Level::Error, "Replay", "diverged at tick 60: expected " + std::to_string(truth ^ 1ull) +
                                                          ", got " + std::to_string(truth) + "."), 1);

    CHECK_EQ(rig.runTo(130), uint64_t{130});
    std::ostringstream verdict;
    CHECK(rig.session.Finish(rig.world.registry, "", verdict));
    CHECK_MSG(verdict.str() == "Replay diverged at tick 60: expected " + std::to_string(truth ^ 1ull) + ", got " +
                                   std::to_string(truth) + "\n",
              "the verdict names the tick and both hashes: " + verdict.str());

    // The same file with 60 and 120 corrupted keeps 60: the tick worth reporting is where the two runs stopped agreeing.
    InputRecording both = run.file;
    const uint64_t truth120 = checkpointOf(both, 120).hash;
    checkpointOf(both, 60).hash = truth ^ 1ull;
    checkpointOf(both, 120).hash = truth120 ^ 1ull;
    ReplayRig twice(both, "midrun_two");
    CHECK_EQ(twice.runTo(130), uint64_t{130});
    CHECK_EQ(twice.session.DivergedAtTick(), uint64_t{60});
    CHECK_MSG(twice.session.ExpectedHash() == (truth ^ 1ull) && twice.session.ActualHash() == truth, "with tick 60's hashes");
}

static void testOnlyTheFirstDivergenceIsKept() {
    // After a divergence every later checkpoint disagrees as well. 60, 120 and the final one are all rewritten, and all three
    // compares run (the first two in the loop, the last by Finish): the verdict stays the first, and the log says it once.
    const Recorded run = recordASession("first", 130);
    InputRecording corrupted = run.file;
    const uint64_t truth60 = checkpointOf(corrupted, 60).hash;
    const uint64_t truth120 = checkpointOf(corrupted, 120).hash;
    checkpointOf(corrupted, 60).hash = truth60 ^ 1ull;
    checkpointOf(corrupted, 120).hash = truth120 ^ 1ull;
    checkpointOf(corrupted, 130).hash = run.finalHash ^ 1ull;

    ReplayRig rig(corrupted, "first");
    Log::Clear();
    CHECK_EQ(rig.runTo(121), uint64_t{121});   // past tick 120's compare
    CHECK_EQ(rig.session.DivergedAtTick(), uint64_t{60});
    CHECK_MSG(rig.session.ExpectedHash() == (truth60 ^ 1ull) && rig.session.ActualHash() == truth60,
              "tick 120's disagreement did not replace tick 60's hashes");

    CHECK_EQ(rig.runTo(130), uint64_t{130});
    std::ostringstream verdict;
    CHECK(rig.session.Finish(rig.world.registry, "", verdict));
    CHECK_EQ(rig.session.DivergedAtTick(), uint64_t{60});
    CHECK_MSG(verdict.str() == "Replay diverged at tick 60: expected " + std::to_string(truth60 ^ 1ull) + ", got " +
                                   std::to_string(truth60) + "\n",
              "one verdict line, the first divergence's: " + verdict.str());
    CHECK_EQ(loggedCount(Log::Level::Error, "Replay", "diverged at tick"), 1);
}

static void testFinishComparesTheFinalCheckpointAtTheClocksTick() {
    // THE CASE tools/verify-replay.sh's third step exists for, at ctest level. The loop stops the moment the tick reaches the
    // recorded count, so the checkpoint written AT that count is compared by nothing in the loop: Finish compares it, at the
    // tick the clock reads.
    const Recorded run = recordASession("final", 130);

    InputRecording corrupted = run.file;
    checkpointOf(corrupted, 130).hash = run.finalHash ^ 1ull;
    ReplayRig rig(corrupted, "final");
    Log::Clear();
    CHECK_EQ(rig.runTo(1000), uint64_t{130});   // the session ends the run at 130
    CHECK_MSG(!rig.session.Diverged(), "the loop never compared the final checkpoint: nothing has disagreed yet");
    std::ostringstream verdict;
    CHECK(rig.session.Finish(rig.world.registry, "", verdict));
    CHECK_MSG(rig.session.Diverged(), "Finish compared it");
    CHECK_EQ(rig.session.DivergedAtTick(), uint64_t{130});
    CHECK_MSG(rig.session.ExpectedHash() == (run.finalHash ^ 1ull) && rig.session.ActualHash() == run.finalHash,
              "with the file's hash and the world's");
    CHECK_MSG(verdict.str() == "Replay diverged at tick 130: expected " + std::to_string(run.finalHash ^ 1ull) + ", got " +
                                   std::to_string(run.finalHash) + "\n",
              "and says so on stdout: " + verdict.str());
    CHECK_EQ(loggedCount(Log::Level::Error, "Replay", "diverged at tick 130"), 1);

    // AT THE CLOCK'S TICK, not at the recording's last: a run cut short by --frames at tick 120, which has a checkpoint, is
    // compared there (the loop did not reach tick 120's compare, which sits at the top of the tick that never ran) ...
    InputRecording cut = run.file;
    checkpointOf(cut, 120).hash ^= 1ull;
    ReplayRig prefix(cut, "final_prefix");
    CHECK_EQ(prefix.runTo(120), uint64_t{120});
    CHECK_MSG(!prefix.session.Diverged(), "the cut-short run has not compared tick 120");
    std::ostringstream cutVerdict;
    CHECK(prefix.session.Finish(prefix.world.registry, "", cutVerdict));
    CHECK_EQ(prefix.session.DivergedAtTick(), uint64_t{120});

    // ... and one cut short at a tick with no checkpoint compares nothing and says how far it got.
    ReplayRig between(run.file, "final_between");
    CHECK_EQ(between.runTo(100), uint64_t{100});
    std::ostringstream shortVerdict;
    CHECK(between.session.Finish(between.world.registry, "", shortVerdict));
    CHECK_MSG(!between.session.Diverged(), "a prefix of a faithful replay reproduces");
    CHECK_MSG(shortVerdict.str() == "Replay reproduced 100 of 130 recorded tick(s) across 4 checkpoint(s).\n",
              "and reports the tick the clock reached, of the recorded count: " + shortVerdict.str());
}

static void testASeedClaimWritesTheSeedLineAndVersionThree() {
    restDevices();
    // A game claims its seed in OnAttach: after the app's constructor made the session, before the first tick.
    const fs::path file = sessionFile("seed");
    {
        SessionWorld world;
        RecordingSession session;
        CHECK(session.SetUp(world.registry, {"", file.string()}, kSessionScene));
        CHECK_EQ(RandomService::Get(world.registry).ClaimRunSeed(0xA1A1A1A1A1A1A1A1ull), 0xA1A1A1A1A1A1A1A1ull);
        for (int i = 0; i < 5; ++i) CHECK(world.tick(session, false));
        std::ostringstream said;
        CHECK(session.Finish(world.registry, file.string(), said));
    }
    const std::string written = textOf(file);
    CHECK_MSG(written.rfind("SUPERSONICREPLAY 3\n", 0) == 0, "a recording that claimed a seed is the version 3 file");
    CHECK_MSG(written.find("\nseed a1a1a1a1a1a1a1a1\n") != std::string::npos, "with the claimed seed on its own line");

    // The replay pins it in SetUp, before any layer attaches, so the game's own claim from other entropy is handed it back.
    SessionWorld again;
    RecordingSession player;
    Log::Clear();
    CHECK(player.SetUp(again.registry, {file.string(), ""}, kSessionScene));
    CHECK_EQ(loggedCount(Log::Level::Info, "Replay", "The run seed is pinned to the recorded one."), 1);
    CHECK_EQ(RandomService::Get(again.registry).ClaimRunSeed(0xB2B2B2B2B2B2B2B2ull), 0xA1A1A1A1A1A1A1A1ull);

    // A game that claimed nothing writes the file it always wrote.
    const fs::path quiet = sessionFile("seed_none");
    {
        SessionWorld world;
        RecordingSession session;
        CHECK(session.SetUp(world.registry, {"", quiet.string()}, kSessionScene));
        for (int i = 0; i < 5; ++i) CHECK(world.tick(session, false));
        std::ostringstream said;
        CHECK(session.Finish(world.registry, quiet.string(), said));
    }
    CHECK_MSG(textOf(quiet).rfind("SUPERSONICREPLAY 2\n", 0) == 0 && textOf(quiet).find("seed ") == std::string::npos,
              "a recording that claimed none stays version 2, with no seed line");

    // And a claim made after the first tick is not the run's: it is not recorded.
    const fs::path late = sessionFile("seed_late");
    {
        SessionWorld world;
        RecordingSession session;
        CHECK(session.SetUp(world.registry, {"", late.string()}, kSessionScene));
        CHECK(world.tick(session, false));
        RandomService::Get(world.registry).ClaimRunSeed(0xC3C3C3C3C3C3C3C3ull);
        for (int i = 0; i < 4; ++i) CHECK(world.tick(session, false));
        std::ostringstream said;
        CHECK(session.Finish(world.registry, late.string(), said));
    }
    CHECK_MSG(textOf(late).rfind("SUPERSONICREPLAY 2\n", 0) == 0, "a claim after the first tick is not recorded");

    // The seed is taken on the first tick RECORDED and not on every tick 0: a scene load starts the clock over, so a second
    // level is a second tick 0 in the same recording, and a seed taken again there (here, from a world that carries no claim,
    // as a freshly loaded scene's does) would erase the run's.
    const fs::path reloaded = sessionFile("seed_reloaded");
    uint64_t reloadedFinalHash = 0;
    {
        SessionWorld world;
        RecordingSession session;
        CHECK(session.SetUp(world.registry, {"", reloaded.string()}, kSessionScene));
        RandomService::Get(world.registry).ClaimRunSeed(0xD4D4D4D4D4D4D4D4ull);
        for (int i = 0; i < 3; ++i) CHECK(world.tick(session, false));
        world.registry.ctx().erase<RandomService>();
        world.registry.ctx().get<SimulationClock>().tick = 0;
        for (int i = 0; i < 3; ++i) CHECK(world.tick(session, false));
        std::ostringstream said;
        CHECK(session.Finish(world.registry, reloaded.string(), said));
        reloadedFinalHash = StateHash::Compute(world.registry);
    }
    CHECK_MSG(textOf(reloaded).find("\nseed d4d4d4d4d4d4d4d4\n") != std::string::npos,
              "a second tick 0 does not take the seed again: the file keeps the run's");

    // The same world tells the final checkpoint's tick apart from the recorded count: six ticks were recorded and the scene's
    // tick, which the load started over, reads 3. S19 moved the recording to the RUN's tick, which the load does not start over
    // (here it is a hand-made world that sets only `tick` to 0, as the loader does), so the final checkpoint is at 6, the tick a
    // replay's own run clock reaches, and its hash is the world's. It was at the scene's tick 3 until the recording was keyed by
    // the run tick (UPGRADING: a recording that crossed a load before S19 had its last checkpoint at the scene's tick).
    const InputRecording reloadedBack = InputRecording::Load(reloaded.string());
    CHECK_MSG(reloadedBack.ok, "a recording across a scene load reads back: " + reloadedBack.error);
    CHECK_EQ(reloadedBack.ticks.size(), size_t{6});
    if (!reloadedBack.checkpoints.empty()) {
        CHECK_MSG(reloadedBack.checkpoints.back().tick == 6 && reloadedBack.checkpoints.back().hash == reloadedFinalHash,
                  "the last checkpoint is at the run's tick 6, the six ticks recorded and not the scene's 3, and is the world's hash");
    } else {
        CHECK_MSG(false, "the recording has checkpoints");
    }
    resetDevices();
}

static void testAnUnreadableReplayIsLoggedAndTheRunGoesOn() {
    // A path with nothing at it, and a file that is not a replay: SetUp says false, logs the reason as an error, and the
    // session is a plain run - every tick accepted, nothing said at the end, which is what the app's loop then does.
    const fs::path stray = scratchDirectory() / "session_not_a_replay.txt";
    fs::create_directories(scratchDirectory());
    {
        std::ofstream out(stray, std::ios::binary);
        out << "this is not a replay\n";
    }
    for (const fs::path& path : {scratchDirectory() / "session_absent.replay", stray}) {
        SessionWorld world;
        RecordingSession session;
        Log::Clear();
        CHECK_MSG(!session.SetUp(world.registry, {path.string(), ""}, kSessionScene), "an unreadable replay is refused: " + path.string());
        CHECK_EQ(loggedCount(Log::Level::Error, "Replay", "nothing was replayed"), 1);
        CHECK_MSG(!session.Replaying() && !session.Recording(), "and the session is neither");
        CHECK_EQ(session.ReplayTickCount(), size_t{0});
        bool every = true;
        for (uint64_t tick = 0; tick < 10; ++tick) every = every && session.Step(world.registry, tick);
        CHECK_MSG(every, "the run goes on as a plain one: every tick is accepted");
        std::ostringstream said;
        CHECK_MSG(session.Finish(world.registry, "", said) && said.str().empty() && !session.Diverged() && !session.Stalled(),
                  "and ends saying nothing, neither diverged nor stalled");
    }

    // The branch returns before the recording one, as the old function did: a bad replay path beside a record path (the
    // command line refuses the pair, so only a caller of the class can make it) starts nothing.
    SessionWorld both;
    RecordingSession session;
    CHECK(!session.SetUp(both.registry, {(scratchDirectory() / "session_absent.replay").string(),
                                         sessionFile("never_written").string()}, kSessionScene));
    CHECK_MSG(!session.Recording(), "the record path beside it is not started");
}

static void testAReplayWithNoTicksAndARecordingThatCannotBeSavedAreSaidAloud() {
    // A replay with zero recorded ticks is a replay: it reproduces nothing, and says so as the old code did.
    InputRecording empty;
    empty.fixedDelta = 1.0f / 60.0f;
    ReplayRig rig(empty, "no_ticks");
    CHECK_MSG(rig.session.Replaying(), "a file with no ticks still replays");
    CHECK_EQ(rig.session.ReplayTickCount(), size_t{0});
    CHECK_MSG(!rig.session.Step(rig.world.registry, 0), "and its first tick is refused");
    std::ostringstream verdict;
    CHECK(rig.session.Finish(rig.world.registry, "", verdict));
    CHECK_MSG(verdict.str() == "Replay reproduced 0 of 0 recorded tick(s) across 0 checkpoint(s).\n", "with its own words: " + verdict.str());

    // A recording that cannot be written is logged and reported by Finish's result, and prints nothing: the run's exit status
    // does not change (the app has always ignored it), which is what makes the bool new information and not a new failure.
    const fs::path blocker = scratchDirectory() / "session_blocker";
    fs::create_directories(scratchDirectory());
    {
        std::ofstream out(blocker, std::ios::binary);
        out << "a file where a folder would have to be\n";
    }
    const std::string unwritable = (blocker / "recording.replay").string();
    SessionWorld world;
    RecordingSession session;
    CHECK(session.SetUp(world.registry, {"", unwritable}, kSessionScene));
    CHECK(session.Step(world.registry, 0));
    std::ostringstream said;
    Log::Clear();
    CHECK_MSG(!session.Finish(world.registry, unwritable, said), "a recording that did not save says so");
    CHECK_MSG(said.str().empty(), "on the log, not on stdout");
    int errors = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level == Log::Level::Error && entry.category == "Record" && !entry.message.empty()) ++errors;
    }
    CHECK_EQ(errors, 1);
}

static void testNoteStalledSetsBothFieldsAndFinishPrintsTheStallLine() {
    // The stall guard's two writes are NoteStalled(tick): the flag and the tick it stopped at. A stalled run is not a
    // reproduction of what it never ran, so Finish prints the stall line and not the "reproduced" one.
    const Recorded run = recordASession("stall", 130);
    ReplayRig rig(run.file, "stall");
    CHECK_EQ(rig.runTo(40), uint64_t{40});
    CHECK_MSG(!rig.session.Stalled(), "not stalled until the guard says so");
    rig.session.NoteStalled(40);
    CHECK_MSG(rig.session.Stalled(), "the flag is set");
    std::ostringstream verdict;
    CHECK(rig.session.Finish(rig.world.registry, "", verdict));
    CHECK_MSG(verdict.str() == "Replay stalled at tick 40 of 130 recorded: the game was paused (or its time scale was 0) by code "
                               "that runs per frame, and nothing resumed it\n",
              "the stall line names the tick it was noted at and the recorded count: " + verdict.str());
    CHECK_MSG(!rig.session.Diverged(), "and a stall is not a divergence");

    // Beside a divergence, both are said, the divergence first.
    InputRecording corrupted = run.file;
    const uint64_t truth = checkpointOf(corrupted, 0).hash;
    checkpointOf(corrupted, 0).hash = truth ^ 1ull;
    ReplayRig both(corrupted, "stall_diverged");
    CHECK_EQ(both.runTo(7), uint64_t{7});
    both.session.NoteStalled(7);
    std::ostringstream bothVerdict;
    CHECK(both.session.Finish(both.world.registry, "", bothVerdict));
    CHECK_MSG(bothVerdict.str() ==
                  "Replay diverged at tick 0: expected " + std::to_string(truth ^ 1ull) + ", got " + std::to_string(truth) + "\n" +
                  "Replay stalled at tick 7 of 130 recorded: the game was paused (or its time scale was 0) by code that runs "
                  "per frame, and nothing resumed it\n",
              "a divergence and a stall are both said: " + bothVerdict.str());
}

// HK15: A HIDDEN HUD AND A RECORDING. The flag (UICanvas::UIHudSettings) is neither recorded nor hashed. What the recording holds is what the tick was handed, the
// clicks and ViewportInfo::pointerOverGame, so a tick recorded with the HUD shown replays with it hidden, and the other way round: a replay overwrites the live fold
// with the recorded value.
static void testAClickRecordedWithTheHudShownOrHiddenReplaysAsRecorded() {
    const UIRect screen{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)};
    const glm::vec2 onButton(140.0f, 70.0f);
    const auto addOne = [](entt::registry& registry) {
        const auto entity = registry.create();
        auto& button = registry.emplace<UIButtonComponent>(entity);
        button.anchor = UIAnchor::TopLeft;
        button.offset = glm::vec2(40.0f, 40.0f);
        button.size = glm::vec2(200.0f, 60.0f);
        return entity;
    };
    struct Pointer { glm::vec2 at; bool down; };
    const Pointer plan[4] = {{glm::vec2(900.0f, 500.0f), false}, {onButton, true}, {onButton, false}, {glm::vec2(900.0f, 500.0f), false}};

    for (const bool recordedHidden : {false, true}) {
        const std::string which = recordedHidden ? "recorded hidden" : "recorded shown";
        restDevices();
        const fs::path file = sessionFile(recordedHidden ? "hud_hidden" : "hud_shown");
        std::error_code ec;
        fs::remove(file, ec);
        SessionWorld live;
        const entt::entity button = addOne(live.registry);
        live.registry.ctx().insert_or_assign(UICanvas::UIHudSettings{!recordedHidden});
        live.registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{screen, true});
        RecordingSession recorder;
        CHECK(recorder.SetUp(live.registry, {"", file.string()}, kSessionScene));
        bool over[4] = {};
        bool clicked[4] = {};
        bool wasDown = false;
        for (size_t t = 0; t < 4; ++t) {
            // The app's order: the pre-tick owner pass, the tick (its latched clicks, then the session), then the frame's UI pass and the publication.
            UICanvas::UIPointer pointer;
            pointer.position = plan[t].at;
            pointer.down = plan[t].down;
            pointer.wasDown = wasDown;
            pointer.active = true;
            wasDown = plan[t].down;
            UIInput::ResolvePointerOwner(live.registry, screen, pointer, UICanvas::StackedLayout{});
            UIInput::BeginTickClicks(live.registry);
            over[t] = live.registry.ctx().get<ViewportInfo>().pointerOverGame;
            clicked[t] = live.registry.get<UIButtonComponent>(button).clickedThisTick;
            CHECK(live.tick(recorder, false));
            UIInput::Update(live.registry, screen, pointer, UICanvas::UIKeyboard{}, UICanvas::StackedLayout{});
            live.registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{screen, true});
        }
        std::ostringstream said;
        CHECK(recorder.Finish(live.registry, file.string(), said));
        // What the tick was handed: shown, the button takes the press and is clicked; hidden, the game keeps the pointer and nothing is clicked.
        if (recordedHidden) {
            CHECK_MSG(over[1] && over[2] && !clicked[0] && !clicked[1] && !clicked[2] && !clicked[3], "hidden, the tick reads the pointer as the game's and no click: " + which);
        } else {
            CHECK_MSG(!over[1] && !over[2] && clicked[3] && over[3], "shown, the press is the UI's and the click reaches its tick: " + which);
        }

        const InputRecording back = InputRecording::Load(file.string());
        CHECK_MSG(back.ok && back.ticks.size() == 4, "the recording reads back: " + which);
        if (!back.ok || back.ticks.size() != 4) continue;

        // Replayed with the flag the OTHER way round, against a live pointer that sits on the button the whole time: the tick still reads what the file says.
        ReplayRig rig(back, recordedHidden ? "hud_hidden_replay" : "hud_shown_replay");
        entt::registry& registry = rig.world.registry;
        const entt::entity again = addOne(registry);
        CHECK(again == button);
        registry.ctx().insert_or_assign(UICanvas::UIHudSettings{recordedHidden});
        registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{screen, true});
        for (size_t t = 0; t < 4; ++t) {
            UICanvas::UIPointer pointer;
            pointer.position = onButton;
            pointer.down = true;
            pointer.active = true;
            UIInput::ResolvePointerOwner(registry, screen, pointer, UICanvas::StackedLayout{});
            CHECK_MSG(rig.world.tick(rig.session, false), "the replay accepts the tick");
            const auto* viewport = registry.ctx().find<ViewportInfo>();
            CHECK_MSG(viewport != nullptr && viewport->pointerOverGame == over[t], "pointerOverGame is the recorded tick's (" + which + ", tick " + std::to_string(t) + ")");
            CHECK_MSG(registry.get<UIButtonComponent>(again).clickedThisTick == clicked[t], "and so is the click (" + which + ", tick " + std::to_string(t) + ")");
            UIInput::Update(registry, screen, pointer, UICanvas::UIKeyboard{}, UICanvas::StackedLayout{});
            registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{screen, true});
        }
    }
}

static void testASessionCarriesTheClicksAndTheViewportOfATick() {
    // The two UI facts a tick is handed besides what the devices did: which buttons were clicked (UIInput) and the rectangle
    // the frame was drawn into (ViewportInfo). Step takes both in on the way out of a recording and puts both back on the way
    // into a replay, after the latches and before anything reads them. They were reachable only through the app, and no case
    // ran them through the class: four statements of Step (the replay's click latch and viewport install, the recording's click
    // capture and viewport capture) could be deleted with every engine-side suite green.
    constexpr size_t kTicks = 6;
    const UIRect rects[2] = {UIRect{glm::vec2(320.0f, 48.0f), glm::vec2(1600.0f, 768.0f)},
                             UIRect{glm::vec2(0.0f), glm::vec2(1280.0f, 720.0f)}};
    struct TickPlan {
        int rect;           // -1: nothing published, else an index into `rects`
        bool over;          // the pointer was over the game
        bool first;         // the first button's click edge belongs to this tick
        bool second;
    };
    const TickPlan plan[kTicks] = {
        {-1, false, false, false},   // no viewport at all, and the first thing a replay's stale one must lose to
        { 0, true,  false, false},
        { 0, true,  false, true },
        { 1, false, true,  true },   // a different rectangle, the pointer on a panel, both buttons clicked
        {-1, false, false, false},   // the viewport goes away again
        { 0, true,  false, false},
    };
    auto addButtons = [](entt::registry& registry) {
        std::vector<entt::entity> buttons;
        for (int i = 0; i < 2; ++i) {
            buttons.push_back(registry.create());
            registry.emplace<UIButtonComponent>(buttons.back());
        }
        return buttons;
    };

    // RECORDING. The world has no stable ids, so a button's key is its index with the flag; both worlds make the body and then
    // the two buttons, so the replay's buttons have the keys the recording named.
    restDevices();
    const fs::path file = sessionFile("ui");
    std::error_code ec;
    fs::remove(file, ec);
    SessionWorld live;
    const std::vector<entt::entity> liveButtons = addButtons(live.registry);
    RecordingSession recorder;
    CHECK(recorder.SetUp(live.registry, {"", file.string()}, kSessionScene));
    for (size_t t = 0; t < kTicks; ++t) {
        // What the app has done by the time Step runs: the tick's click edges (BeginTickClicks) and the frame's rectangle.
        live.registry.get<UIButtonComponent>(liveButtons[0]).clickedThisTick = plan[t].first;
        live.registry.get<UIButtonComponent>(liveButtons[1]).clickedThisTick = plan[t].second;
        if (plan[t].rect < 0) {
            live.registry.ctx().erase<ViewportInfo>();
        } else {
            ViewportInfo info;
            info.rect = rects[plan[t].rect];
            info.pointerOverGame = plan[t].over;
            live.registry.ctx().insert_or_assign<ViewportInfo>(std::move(info));
        }
        CHECK(live.tick(recorder, false));
    }
    std::ostringstream said;
    CHECK(recorder.Finish(live.registry, file.string(), said));

    const InputRecording back = InputRecording::Load(file.string());
    CHECK_MSG(back.ok, "what the session wrote reads back: " + back.error);
    if (back.ticks.size() != kTicks) { CHECK_MSG(false, "six ticks came back"); return; }
    for (size_t t = 0; t < kTicks; ++t) {
        const std::string at = " (tick " + std::to_string(t) + ")";
        std::vector<uint64_t> wanted;
        if (plan[t].first) wanted.push_back(kIndexFlag | entt::to_entity(liveButtons[0]));
        if (plan[t].second) wanted.push_back(kIndexFlag | entt::to_entity(liveButtons[1]));
        CHECK_MSG(clicksOf(back.ticks[t]) == wanted, "the file holds the buttons clicked on that tick, by key" + at);
        CHECK_MSG(back.ticks[t].hasViewport == (plan[t].rect >= 0), "and whether a viewport was published" + at);
        if (plan[t].rect >= 0 && back.ticks[t].hasViewport) {
            CHECK_NEAR(back.ticks[t].viewportMin.x, rects[plan[t].rect].min.x);
            CHECK_NEAR(back.ticks[t].viewportMin.y, rects[plan[t].rect].min.y);
            CHECK_NEAR(back.ticks[t].viewportSize.x, rects[plan[t].rect].size().x);
            CHECK_NEAR(back.ticks[t].viewportSize.y, rects[plan[t].rect].size().y);
            CHECK_MSG(back.ticks[t].pointerOverGame == plan[t].over, "and where the pointer was" + at);
        }
    }
    const std::string text = textOf(file);
    CHECK_MSG(text.find(" click ") != std::string::npos && text.find(" view -") != std::string::npos,
              "the file says it in its own words: a click key, and the tick the viewport went away");

    // REPLAYING, into a world that holds what a live run would: a rectangle a frame published that no recorded tick had, a
    // click already latched for the tick on the first button and another still pending on the second. A replay is the file's
    // run and nothing else: the recorded edges replace the live ones, the pending latch is emptied, and the viewport is the
    // tick's own, or none.
    ReplayRig rig(back, "ui");
    entt::registry& registry = rig.world.registry;
    const std::vector<entt::entity> buttons = addButtons(registry);
    CHECK_MSG(buttons == liveButtons, "the replay's buttons are the recording's, entity for entity");
    ViewportInfo stale;
    stale.rect = UIRect{glm::vec2(5.0f), glm::vec2(50.0f)};
    stale.pointerOverGame = true;
    registry.ctx().insert_or_assign<ViewportInfo>(std::move(stale));
    registry.get<UIButtonComponent>(buttons[0]).clickedThisTick = true;
    registry.get<UIButtonComponent>(buttons[1]).clickPending = true;
    for (size_t t = 0; t < kTicks; ++t) {
        CHECK_MSG(rig.world.tick(rig.session, false), "the replay accepts every recorded tick");
        const std::string at = " (tick " + std::to_string(t) + ")";
        // The tick has run and nothing after Step writes either, so this is what Step handed it.
        CHECK_MSG(registry.get<UIButtonComponent>(buttons[0]).clickedThisTick == plan[t].first &&
                      registry.get<UIButtonComponent>(buttons[1]).clickedThisTick == plan[t].second,
                  "each button reads the click the recording has for it, and no live one" + at);
        CHECK_MSG(!registry.get<UIButtonComponent>(buttons[0]).clickPending &&
                      !registry.get<UIButtonComponent>(buttons[1]).clickPending,
                  "and none is left queued for the tick after" + at);
        const auto* viewport = registry.ctx().find<ViewportInfo>();
        if (plan[t].rect < 0) {
            CHECK_MSG(viewport == nullptr, "a tick that had no viewport replays with none, and the stale one is gone" + at);
        } else if (viewport == nullptr) {
            CHECK_MSG(false, "the recorded viewport is installed" + at);
        } else {
            CHECK_NEAR(viewport->rect.min.x, rects[plan[t].rect].min.x);
            CHECK_NEAR(viewport->rect.min.y, rects[plan[t].rect].min.y);
            CHECK_NEAR(viewport->Size().x, rects[plan[t].rect].size().x);
            CHECK_NEAR(viewport->Size().y, rects[plan[t].rect].size().y);
            CHECK_MSG(viewport->pointerOverGame == plan[t].over, "with the pointer where it was" + at);
        }
    }
    // The run lands where it was recorded (neither the clicks nor the viewport are hashed: this is the rest of the session, not
    // the UI facts), so the verdict is the plain one.
    std::ostringstream verdict;
    CHECK(rig.session.Finish(registry, "", verdict));
    CHECK_MSG(!rig.session.Diverged() &&
                  verdict.str() == "Replay reproduced 6 of 6 recorded tick(s) across 2 checkpoint(s).\n",
              "and the replay of it reproduces: " + verdict.str());
    resetDevices();
}

static void testASessionCarriesTheWidgetValuesOfATickAndAReplayIgnoresTheMouse() {
    // The part of Step that reaches the registry: the recording's capture (UIInput::ValuesThisTick) and the replay's install (UIInput::BeginReplayedTickValues), through the
    // class, as the app calls them. A toggle and a slider, the values and edges a tick is handed set directly (what BeginTickClicks leaves), recorded, written, read and played.
    constexpr size_t kTicks = 6;
    struct TickPlan {
        bool checked;
        bool toggleEdge;
        float level;
        bool sliderEdge;
    };
    const TickPlan plan[kTicks] = {
        {false, false, 0.5f,  false},
        {true,  true,  0.5f,  false},   // the toggle was clicked
        {true,  false, 0.75f, true },   // the slider was dragged
        {true,  false, 0.75f, true },   // and again, back to the level it had (an edge on a level that did not move)
        {false, true,  0.1f,  false},   // the toggle again, and the slider moved while the game was paused: a level, no edge
        {false, false, 0.1f,  false},
    };
    auto addWidgets = [](entt::registry& registry) {
        const entt::entity toggle = registry.create();
        registry.emplace<UIToggleComponent>(toggle);
        const entt::entity slider = registry.create();
        registry.emplace<UISliderComponent>(slider);
        return std::pair<entt::entity, entt::entity>(toggle, slider);
    };

    restDevices();
    const fs::path file = sessionFile("uiv");
    std::error_code ec;
    fs::remove(file, ec);
    SessionWorld live;
    const auto [liveToggle, liveSlider] = addWidgets(live.registry);
    RecordingSession recorder;
    CHECK(recorder.SetUp(live.registry, {"", file.string()}, kSessionScene));
    for (size_t t = 0; t < kTicks; ++t) {
        auto& toggle = live.registry.get<UIToggleComponent>(liveToggle);
        auto& slider = live.registry.get<UISliderComponent>(liveSlider);
        toggle.checked = plan[t].checked;
        toggle.changedThisTick = plan[t].toggleEdge;
        slider.value = plan[t].level;
        slider.changedThisTick = plan[t].sliderEdge;
        CHECK(live.tick(recorder, false));
    }
    std::ostringstream said;
    CHECK(recorder.Finish(live.registry, file.string(), said));

    const InputRecording back = InputRecording::Load(file.string());
    CHECK_MSG(back.ok, "what the session wrote reads back: " + back.error);
    if (back.ticks.size() != kTicks) { CHECK_MSG(false, "six ticks came back"); return; }
    const std::string text = textOf(file);
    CHECK_MSG(text.rfind("SUPERSONICREPLAY 3\n", 0) == 0 && text.find(" uiv ") != std::string::npos, "the file is version 3 and says it in a uiv segment");
    for (size_t t = 0; t < kTicks; ++t) {
        const std::string at = " (tick " + std::to_string(t) + ")";
        const std::vector<Input::UiValue> wanted = {toggleEntry(kIndexFlag | entt::to_entity(liveToggle), plan[t].checked, plan[t].toggleEdge),
                                                               sliderEntry(kIndexFlag | entt::to_entity(liveSlider), plan[t].level, plan[t].sliderEdge)};
        CHECK_MSG(back.ticks[t].uiValues == wanted, "the file holds the level and the edge each widget had on that tick" + at);
    }

    // REPLAYING, into a world whose widgets are somewhere else and whose live pointer is busy: between every two ticks a frame drags the slider and queues the change.
    ReplayRig rig(back, "uiv");
    entt::registry& registry = rig.world.registry;
    const auto [toggleEntity, sliderEntity] = addWidgets(registry);
    CHECK_MSG(toggleEntity == liveToggle && sliderEntity == liveSlider, "the replay's widgets are the recording's, entity for entity");
    int toggleEdges = 0;
    int sliderEdges = 0;
    for (size_t t = 0; t < kTicks; ++t) {
        auto& toggle = registry.get<UIToggleComponent>(toggleEntity);
        auto& slider = registry.get<UISliderComponent>(sliderEntity);
        slider.value = 0.99f;
        slider.changedPending = true;
        toggle.checked = !plan[t].checked;
        toggle.changedPending = true;
        CHECK_MSG(rig.world.tick(rig.session, false), "the replay accepts every recorded tick");
        const std::string at = " (tick " + std::to_string(t) + ")";
        CHECK_MSG(toggle.checked == plan[t].checked && bitsOf(slider.value) == bitsOf(plan[t].level),
                  "each widget reads the level the recording has for it, and not what the mouse left" + at);
        CHECK_MSG(toggle.changedThisTick == plan[t].toggleEdge && slider.changedThisTick == plan[t].sliderEdge, "and the edge the recording has, and no other" + at);
        CHECK_MSG(!toggle.changedPending && !slider.changedPending, "and no live change is left queued for the tick after" + at);
        toggleEdges += toggle.changedThisTick ? 1 : 0;
        sliderEdges += slider.changedThisTick ? 1 : 0;
    }
    CHECK_MSG(toggleEdges == 2 && sliderEdges == 2, "the ticks that heard a change are the recording's, however the watcher used the mouse");
    std::ostringstream verdict;
    CHECK(rig.session.Finish(registry, "", verdict));
    CHECK_MSG(!rig.session.Diverged() && verdict.str() == "Replay reproduced 6 of 6 recorded tick(s) across 2 checkpoint(s).\n",
              "and the replay of it reproduces: " + verdict.str());
    resetDevices();
}

static void testAReplayRecordedAgainstAnotherSceneWarnsAndStillReplays() {
    // The scene is a warning and not a refusal: the tick-zero hash is what knows the world, and a project that renamed a level
    // would otherwise fail here for no reason. The replay starts, and the log says so once.
    InputRecording elsewhere = emptyRun(3);
    elsewhere.scenePath = "assets/scenes/Elsewhere.scene";
    Log::Clear();
    {
        ReplayRig rig(elsewhere, "scene_elsewhere");
        CHECK_MSG(rig.session.Replaying(), "a replay recorded against another scene still starts");
        CHECK_EQ(rig.session.ReplayTickCount(), size_t{3});
    }
    CHECK_EQ(loggedCount(Log::Level::Warning, "Replay",
                         "recorded against assets/scenes/Elsewhere.scene but running " + std::string(kSessionScene) + "."), 1);

    // The scene it was recorded against says nothing, and neither does a file that names no scene (a hand-written one).
    InputRecording same = emptyRun(3);
    same.scenePath = kSessionScene;
    InputRecording unnamed = emptyRun(3);
    unnamed.scenePath.clear();
    Log::Clear();
    {
        ReplayRig a(same, "scene_same");
        ReplayRig b(unnamed, "scene_unnamed");
        CHECK_MSG(a.session.Replaying() && b.session.Replaying(), "both replay");
    }
    CHECK_EQ(loggedCount(Log::Level::Warning, "Replay", "recorded against"), 0);
}

// --- Which pads were connected travels with a tick (S12) --------------------------------------------------
//
// A game reads WHETHER a second controller exists from inside a tick, so a replay on a machine with no pad has to be
// told what the recorded run saw. The mask is a level like `down` (written when it changes, carried until it does) and
// a `pads` segment is a version 3 key: a run in which no pad was ever connected writes none and is the version 2 file it
// always was.

static size_t occurrences(const std::string& text, const std::string& what) {
    size_t count = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) ++count;
    return count;
}

static void testARunWithNoPadWritesNoPadsSegmentAndStaysVersionTwo() {
    InputRecording run = emptyRun(10);
    const std::string text = InputRecording::Write(run);
    CHECK_MSG(text.rfind("SUPERSONICREPLAY 2\n", 0) == 0, "no pad needs no version 3");
    CHECK_MSG(text.find("pads") == std::string::npos, "and writes no pads segment");

    // A version 2 file somebody made before there was a pads key reads with no pad on every tick.
    const InputRecording old = InputRecording::Parse(
        "SUPERSONICREPLAY 2\nticks 3\nt 1 click 0,3\nend 3\n", "v2.replay");
    CHECK_MSG(old.ok && old.ticks.size() == 3, "a version 2 file still loads: " + old.error);
    if (old.ok && old.ticks.size() == 3) {
        for (const Input::TickInput& tick : old.ticks) CHECK_EQ(tick.padMask, 0u);
    }
}

static void testThePadMaskIsALevelAndComesBackExactly() {
    InputRecording run = emptyRun(10);
    const uint32_t masks[10] = {0, 1, 1, 3, 3, 0, 0, 0xA, 0xA, 0xF};
    for (size_t i = 0; i < 10; ++i) run.ticks[i].padMask = masks[i];

    const std::string text = InputRecording::Write(run);
    CHECK_MSG(text.rfind("SUPERSONICREPLAY 3\n", 0) == 0, "a pad being there makes the file version 3");
    for (const char* line : {"t 1 pads 1\n", "t 3 pads 3\n", "t 5 pads 0\n", "t 7 pads a\n", "t 9 pads f\n"}) {
        CHECK_MSG(text.find(line) != std::string::npos, std::string("the change is one line: ") + line);
    }
    CHECK_EQ(occurrences(text, "pads"), size_t{5});   // and only the changes: a level carries

    const InputRecording back = roundTrip(run);
    CHECK_EQ(back.ticks.size(), size_t{10});
    if (back.ticks.size() == 10) {
        for (size_t i = 0; i < 10; ++i) CHECK_MSG(back.ticks[i].padMask == masks[i], "tick " + std::to_string(i));
    }
    CHECK_MSG(InputRecording::Write(back) == text, "and writes the same file again, byte for byte");

    // Held for the whole run is one line, however long the run.
    InputRecording held = emptyRun(600);
    for (Input::TickInput& tick : held.ticks) tick.padMask = 0x5;
    const std::string heldText = InputRecording::Write(held);
    CHECK_EQ(occurrences(heldText, "pads"), size_t{1});
    CHECK_MSG(heldText.find("t 0 pads 5\n") != std::string::npos, "on the first tick");
    const InputRecording heldBack = roundTrip(held);
    bool all = heldBack.ticks.size() == 600;
    for (const Input::TickInput& tick : heldBack.ticks) all = all && tick.padMask == 0x5;
    CHECK_MSG(all, "and every tick after it reads the mask");

    // Written by hand, upper case digits included, as every hex field of the file reads them.
    const InputRecording hand = InputRecording::Parse(
        "SUPERSONICREPLAY 3\nticks 5\nt 1 pads 3\nt 3 pads A\nend 5\n", "hand.replay");
    CHECK_MSG(hand.ok && hand.ticks.size() == 5, "a hand-written pads line parses: " + hand.error);
    if (hand.ok && hand.ticks.size() == 5) {
        const uint32_t expected[5] = {0, 3, 3, 0xA, 0xA};
        for (size_t i = 0; i < 5; ++i) CHECK_MSG(hand.ticks[i].padMask == expected[i], "tick " + std::to_string(i));
    }

    // A pad segment shares a line with the others, in any order.
    const InputRecording shared = InputRecording::Parse(
        "SUPERSONICREPLAY 3\nticks 2\nt 1 pads 1 click 7,4611686018427387907\nend 2\n", "shared.replay");
    CHECK_MSG(shared.ok && shared.ticks.size() == 2 && shared.ticks[1].padMask == 1u && shared.ticks[1].clicked.size() == 2,
              "beside a click: " + shared.error);
}

static void testACorruptPadsSegmentIsRefusedWithItsLine() {
    // Header, ticks, then the line under test: line 3.
    const char* bad[] = {"pads zz", "pads 10", "pads 123456789", "pads 0x3", "pads -1", "pads", "pads 3,1", "pads ff"};
    for (const char* segment : bad) {
        const InputRecording refused = InputRecording::Parse(
            std::string("SUPERSONICREPLAY 3\nticks 2\nt 0 ") + segment + "\nend 2\n", "x.replay");
        CHECK_MSG(!refused.ok && refused.error.find("x.replay:3:") != std::string::npos,
                  std::string("'") + segment + "' is not a mask of the pad slots, and the error says where: " + refused.error);
    }

    // The writer does not hide a tick built with a bit past the four slots: it writes it, and the reader refuses it.
    InputRecording wide = emptyRun(2);
    wide.ticks[1].padMask = 0x10;
    const InputRecording refused = InputRecording::Parse(InputRecording::Write(wide), "wide.replay");
    CHECK_MSG(!refused.ok && refused.error.find("wide.replay:") != std::string::npos,
              "a mask past the slots does not survive a round trip as something else: " + refused.error);

    // A file whose magic line predates the key cannot carry it.
    for (const int version : {1, 2}) {
        const InputRecording old = InputRecording::Parse(
            "SUPERSONICREPLAY " + std::to_string(version) + "\nticks 2\nt 1 pads 1\nend 2\n", "old.replay");
        CHECK_MSG(!old.ok && old.error.find("old.replay:3:") != std::string::npos &&
                      old.error.find("version 3") != std::string::npos,
                  "a pads segment in a version " + std::to_string(version) + " file is refused with its line: " + old.error);
    }
}

static void testACaptureCarriesThePadsAndAReplayedTickReadsThemBack() {
    Input::ClearBindings();
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});

    RawInputState two;
    two.pads[0].connected = true;
    two.pads[2].connected = true;
    Input::Update(two);
    Input::BeginTickInput();
    const Input::TickInput captured = Input::CaptureTickInput();
    CHECK_EQ(captured.padMask, 0x5u);

    InputRecording run = emptyRun(3);
    run.ticks[1] = captured;
    run.ticks[2].padMask = captured.padMask;   // still there on the next tick: a level, one line in the file
    const InputRecording back = roundTrip(run);
    CHECK_EQ(back.ticks.size(), size_t{3});
    CHECK_EQ(occurrences(InputRecording::Write(run), "pads"), size_t{1});

    // The machine that plays it back has no pad at all.
    Input::Update(RawInputState{});
    CHECK_EQ(Input::PadMask(), 0u);
    if (back.ticks.size() == 3) {
        Input::BeginReplayedTick(back.ticks[1]);
        CHECK_EQ(Input::PadMask(), 0x5u);
        CHECK(Input::PadConnected(0));
        CHECK(!Input::PadConnected(1));
        CHECK(Input::PadConnected(2));
        CHECK(Input::IsGamepadConnected());
        Input::EndReplayedTick();

        // The tick after it: carried forward, the level is still there.
        Input::BeginReplayedTick(back.ticks[2]);
        CHECK_EQ(Input::PadMask(), 0x5u);
        Input::EndReplayedTick();
        Input::BeginReplayedTick(back.ticks[0]);
        CHECK_EQ(Input::PadMask(), 0u);
        CHECK(!Input::IsGamepadConnected());
        Input::EndReplayedTick();
    }
    CHECK_MSG(sameTick(captured, back.ticks.size() == 3 ? back.ticks[1] : Input::TickInput{}), "the tick is the tick that was captured");
}

// Wave 2's two segments on one tick: a pad mask (S12) and a widget's value (S14) with a seed line (S8), written and read as one file (the merge of the lanes
// that added them had no test that held the three together).
static void testATickCanCarryPadsAndWidgetValuesAndASeedAtOnce() {
    InputRecording run = emptyRun(6);
    run.hasSeed = true;
    run.seed = 0x0123456789abcdefull;
    // Levels, as the file keeps them: the mask and the values stand until a tick changes them, and an edge belongs to one tick.
    run.ticks[0].padMask = 1;
    run.ticks[0].uiValues = {toggleEntry(5, false), sliderEntry(5, 0.5f)};
    run.ticks[1].padMask = 1;
    run.ticks[1].uiValues = {toggleEntry(5, false), sliderEntry(5, 0.5f)};           // nothing moved
    run.ticks[2].padMask = 3;
    run.ticks[2].uiValues = {toggleEntry(5, true, true), sliderEntry(5, 0.5f)};      // a pad joined and the toggle moved
    run.ticks[3].padMask = 3;
    run.ticks[3].uiValues = {toggleEntry(5, true), sliderEntry(5, 0.5f)};            // the edge is gone, the levels stand
    run.ticks[4].padMask = 0;
    run.ticks[4].uiValues = {toggleEntry(5, true), sliderEntry(5, 0.75f, true)};     // both pads left and the slider moved
    run.ticks[5].padMask = 0;
    run.ticks[5].uiValues = {toggleEntry(5, true), sliderEntry(5, 0.75f)};

    const std::string text = InputRecording::Write(run);
    CHECK_MSG(text.rfind("SUPERSONICREPLAY 3\n", 0) == 0, "any one of the three makes the file version 3");
    CHECK_MSG(text.find("seed 0123456789abcdef\n") != std::string::npos, "the seed line is there");
    for (size_t tick : {size_t{0}, size_t{2}, size_t{4}}) {
        const std::string line = tickLine(text, tick);
        CHECK_MSG(line.find(" pads ") != std::string::npos && line.find(" uiv ") != std::string::npos,
                  "tick " + std::to_string(tick) + " carries both segments on one line: " + line);
    }
    CHECK_MSG(tickLine(text, 1).empty(), "and a tick that moved neither writes no line");

    const InputRecording back = InputRecording::Parse(text, "both.replay");
    CHECK_MSG(back.ok, "it reads back: " + back.error);
    if (!back.ok || back.ticks.size() != run.ticks.size()) return;
    CHECK_MSG(back.hasSeed && back.seed == run.seed, "the seed comes back to the bit");
    for (size_t i = 0; i < run.ticks.size(); ++i) {
        CHECK_MSG(sameTick(run.ticks[i], back.ticks[i]), "tick " + std::to_string(i) + " came back exactly as it went in");
        CHECK_MSG(back.ticks[i].padMask == run.ticks[i].padMask, "its pad mask, tick " + std::to_string(i));
    }
    CHECK_MSG(InputRecording::Write(back) == text, "and writes the same file again, byte for byte");

    // Two ticks that differ only in the pad mask, or only in a widget, are two ticks: the delta encoding must see each.
    Input::TickInput a;
    Input::TickInput b;
    a.padMask = 1;
    b.padMask = 1;
    a.uiValues = {toggleEntry(5, true)};
    b.uiValues = {toggleEntry(5, true)};
    CHECK_MSG(a == b, "the same two fields are the same tick");
    b.padMask = 3;
    CHECK_MSG(a != b, "another pad mask is another tick");
    b.padMask = 1;
    b.uiValues = {toggleEntry(5, false)};
    CHECK_MSG(a != b, "another widget level is another tick");
}

// ---- S19, step 2: a recording that crosses a scene load ----------------------------------------------------------------------------

namespace {

std::string writeSceneFile(const std::string& name, float x, bool withMarker) {
    entt::registry source;
    const auto body = source.create();
    source.emplace<TagComponent>(body, "Body");
    source.emplace<TransformComponent>(body, glm::vec3(x, 0.0f, 0.0f));
    if (withMarker) {
        const auto marker = source.create();
        source.emplace<TagComponent>(marker, "Marker");
        source.emplace<TransformComponent>(marker, glm::vec3(x, 5.0f, 0.0f));
    }
    fs::create_directories(scratchDirectory());
    const fs::path file = scratchDirectory() / (name + ".scene");
    CHECK_MSG(SceneSerializer::Serialize(source, file.string()).ok, "the scene file is written");
    return file.string();
}

// A game with two scenes and a body in each, moved by what the tick was handed. The scene manager does the loads (between ticks here, between
// frames in the app), and a load that worked is told to the session as SimulationDriver::ApplyPendingSceneLoad tells it.
struct CrossingWorld {
    entt::registry registry;
    SceneManager scenes;

    explicit CrossingWorld(const std::string& first) {
        EntityIds::Attach(registry);
        CHECK_MSG(SceneSerializer::Deserialize(registry, first).ok, "the first scene loads");
        scenes.AdoptLoaded(first);
    }

    entt::entity body() {
        for (const entt::entity entity : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(entity).tag == "Body") return entity;
        }
        return entt::null;
    }
    const SimulationClock& clock() const { return registry.ctx().get<SimulationClock>(); }

    bool tick(RecordingSession& session, bool drivingTheDevices) {
        auto& c = registry.ctx().get<SimulationClock>();
        if (drivingTheDevices) {
            RawInputState state{};
            state.keys[Key::D] = (c.runTick % 5) < 3;
            Input::Update(state);
            Input::BeginTickInput();
        }
        if (!session.Step(registry, c.runTick)) return false;
        const entt::entity moved = body();
        if (moved != entt::null) registry.get<TransformComponent>(moved).position.x += Input::GetAxis("MoveX") * 0.1f + 0.01f;
        ++c.tick;
        ++c.runTick;
        Input::EndReplayedTick();
        return true;
    }

    // `asMode` is what the info says the load was: a Switch is the scene manager's from step 3 on, and this suite holds the session's half of it.
    bool load(RecordingSession& session, const std::string& path, LoadMode asMode = LoadMode::Replace) {
        scenes.RequestLoad(path);
        SerializationResult result{};
        if (!scenes.ApplyPending(registry, result) || !result.ok) return false;
        if (SceneLoadInfo* info = registry.ctx().find<SceneLoadInfo>(); info != nullptr && asMode != LoadMode::Replace) info->mode = asMode;
        session.NoteSceneLoaded(registry);
        return true;
    }

    // X4: an additive load and an unload, as SimulationDriver::ApplyPendingSceneLoad applies them: one operation, then told to the session.
    bool loadAdditive(RecordingSession& session, const std::string& path, SceneId id) {
        scenes.RequestAdditive(path, id);
        SceneOperationResult done{};
        if (!scenes.ApplyPendingOperation(registry, done) || !done.result.ok) return false;
        session.NoteSceneOperation(registry);
        return true;
    }
    bool unload(RecordingSession& session, SceneId id) {
        scenes.RequestUnload(id);
        SceneOperationResult done{};
        if (!scenes.ApplyPendingOperation(registry, done) || !done.result.ok) return false;
        session.NoteSceneOperation(registry);
        return true;
    }
};

struct Crossing {
    std::string a;
    std::string b;
    std::string bCopy;   // the same scene under another name: a path that differs and a world that does not
    Crossing() : a(writeSceneFile("s19_a", 0.0f, false)), b(writeSceneFile("s19_b", 10.0f, true)), bCopy(writeSceneFile("s19_b_copy", 10.0f, true)) {}
};

// Records `ticks` ticks of the first scene, loading `to` before tick `loadAt` (never, with loadAt >= ticks).
struct CrossingRecorded {
    InputRecording file;
    uint64_t finalHash{0};
    std::string text;
};

CrossingRecorded recordACrossing(const Crossing& scenes, const std::string& name, uint64_t ticks, uint64_t loadAt) {
    CrossingRecorded out;
    restDevices();
    CrossingWorld world(scenes.a);
    RecordingSession session;
    const fs::path file = sessionFile(name);
    std::error_code ec;
    fs::remove(file, ec);
    CHECK_MSG(session.SetUp(world.registry, {"", file.string()}, scenes.a), "a recording starts");
    for (uint64_t i = 0; i < ticks; ++i) {
        if (i == loadAt) CHECK_MSG(world.load(session, scenes.b), "the load applies");
        CHECK_MSG(world.tick(session, true), "a recording never ends the run");
    }
    std::ostringstream said;
    CHECK_MSG(session.Finish(world.registry, file.string(), said), "the recording was written");
    out.finalHash = StateHash::Compute(world.registry);
    out.file = InputRecording::Load(file.string());
    CHECK_MSG(out.file.ok, "what the session wrote reads back: " + out.file.error);
    out.text = textOf(file);
    restDevices();
    return out;
}

struct CrossingReplayed {
    bool diverged{false};
    uint64_t at{0};
    std::string verdict;
    uint64_t runTick{0};
    uint64_t finalHash{0};
};

// Replays `file` in a world that loads `loads` (tick, path, mode) when its run tick is that tick: the world the replay is MEANT to be, or a wrong one.
struct WorldLoad { uint64_t tick; std::string path; LoadMode mode; };

CrossingReplayed replayACrossing(const Crossing& scenes, const InputRecording& file, const std::string& name, const std::vector<WorldLoad>& loads) {
    CrossingReplayed out;
    restDevices();
    CrossingWorld world(scenes.a);
    RecordingSession session;
    const fs::path path = sessionFile(name);
    std::string error;
    CHECK_MSG(InputRecording::Save(file, path.string(), error), "the replay file is written: " + error);
    CHECK_MSG(session.SetUp(world.registry, {path.string(), ""}, scenes.a), "the replay starts");
    for (uint64_t guard = 0; guard < 100000; ++guard) {
        for (const WorldLoad& load : loads) {
            if (load.tick == world.clock().runTick) world.load(session, load.path, load.mode);
        }
        if (!world.tick(session, false)) break;
    }
    std::ostringstream said;
    CHECK(session.Finish(world.registry, "", said));
    out.diverged = session.Diverged();
    out.at = session.DivergedAtTick();
    out.verdict = said.str();
    out.runTick = world.clock().runTick;
    out.finalHash = StateHash::Compute(world.registry);
    restDevices();
    return out;
}

} // namespace

static void testASceneLoadLineRoundTripsAndOnlyThenIsTheFileVersionThree() {
    InputRecording plain = emptyRun(5);
    const std::string plainText = InputRecording::Write(plain);
    CHECK_MSG(plainText.rfind("SUPERSONICREPLAY 2\n", 0) == 0 && plainText.find("\nload ") == std::string::npos,
              "a recording that never loaded is the version 2 file it always was, with no load line");

    InputRecording crossing = emptyRun(5);
    crossing.sceneLoads.push_back({2, LoadMode::Replace, false, "assets/scenes/Second.scene"});
    crossing.sceneLoads.push_back({2, LoadMode::Switch, false, "assets/scenes/Third Level.scene"});
    crossing.sceneLoads.push_back({5, LoadMode::Replace, true, ""});
    const std::string text = InputRecording::Write(crossing);
    CHECK_MSG(text.rfind("SUPERSONICREPLAY 3\n", 0) == 0, "a recording with a load line is version 3");
    CHECK_MSG(text.find("\nload 2 replace assets/scenes/Second.scene\n") != std::string::npos, "a Replace is `load <tick> replace <path>`");
    CHECK_MSG(text.find("\nload 2 switch assets/scenes/Third Level.scene\n") != std::string::npos, "a Switch is `switch`, and the path is the rest of the line (a space is fine)");
    CHECK_MSG(text.find("\nload 5 new\n") != std::string::npos, "a New scene is `new` and names no path");
    // Header lines, before the first tick (a header keyword after one is refused).
    const size_t firstTick = text.find("\nt ");
    CHECK_MSG(firstTick == std::string::npos || text.find("\nload 5 new\n") < firstTick, "the load lines are in the header");

    const InputRecording back = InputRecording::Parse(text, "crossing");
    CHECK_MSG(back.ok, "and it parses: " + back.error);
    CHECK_MSG(back.sceneLoads == crossing.sceneLoads, "with every load as it was written, in order");
    CHECK_MSG(InputRecording::Write(back) == text, "and writes back byte for byte");

    // A load at the declared count is allowed (a load after the last tick ran: the checkpoint's convention), one past it is not.
    const std::string head = "SUPERSONICREPLAY 3\nstep 3c888889\nticks 5\n";
    CHECK_MSG(InputRecording::Parse(head + "load 5 replace a.scene\nend 5\n", "at-end").ok, "a load at the declared tick count is read");
    const InputRecording past = InputRecording::Parse(head + "load 6 replace a.scene\nend 5\n", "past");
    CHECK_MSG(!past.ok && past.error.find("load") != std::string::npos, "a load past the run is refused, naming the line: " + past.error);

    struct Bad { const char* line; const char* why; };
    const Bad refused[] = {
        {"load 3 replace\n", "a replace needs a path"},
        {"load 3 switch\n", "a switch needs a path"},
        {"load 3 new a.scene\n", "a new scene names no path"},
        {"load 3 sideways a.scene\n", "an unknown mode"},
        {"load x replace a.scene\n", "a tick that is not a number"},
        {"load 3\n", "no mode"},
        {"load\n", "nothing at all"},
        {"load 4 replace a.scene\nload 3 replace b.scene\n", "ticks that go backwards"},
        {"load 3 switch   \n", "a switch whose path is nothing but spaces"},
        {"load 3 replace \t \n", "a replace whose path is nothing but blanks"},
        {"load 3 replace  \n", "a replace whose path is one blank (the writer never writes one)"},
    };
    for (const Bad& bad : refused) {
        const InputRecording read = InputRecording::Parse(head + bad.line + "end 5\n", "bad");
        CHECK_MSG(!read.ok, std::string("refused: ") + bad.why);
    }
    // What Write could not say is not written: a CR or LF in a path ends the line (the file would refuse its own line), and a path with nothing visible in it reads as none. A path
    // that differs is only a warning on replay (the checkpoint is the proof), so each CR and LF becomes a '?' and an empty or blank path is written as a '?'; every other
    // path, spaces at either end and a tab inside included, is written as it is and reads back as it was.
    InputRecording awkward = emptyRun(5);
    awkward.sceneLoads.push_back({1, LoadMode::Replace, false, "a\nb.scene"});
    awkward.sceneLoads.push_back({2, LoadMode::Switch, false, "carriage\r"});
    awkward.sceneLoads.push_back({3, LoadMode::Replace, false, "   "});
    awkward.sceneLoads.push_back({4, LoadMode::Switch, false, ""});
    awkward.sceneLoads.push_back({5, LoadMode::Replace, false, "  padded \t name.scene  "});
    awkward.sceneLoads.push_back({5, LoadMode::Switch, false, "\t \t"});   // blank by tabs (the review pass's mutation sweep: a writer that counted only spaces made a file nobody could read)
    const std::string awkwardText = InputRecording::Write(awkward);
    const InputRecording awkwardBack = InputRecording::Parse(awkwardText, "awkward");
    CHECK_MSG(awkwardBack.ok, "a file Write made from paths with a line break or nothing visible in them reads back: " + awkwardBack.error);
    if (awkwardBack.ok && awkwardBack.sceneLoads.size() == 6) {
        CHECK_MSG(awkwardBack.sceneLoads[0].path == "a?b.scene" && awkwardBack.sceneLoads[1].path == "carriage?",
                  "a line break in a path is written as a question mark: '" + awkwardBack.sceneLoads[0].path + "', '" + awkwardBack.sceneLoads[1].path + "'");
        CHECK_MSG(awkwardBack.sceneLoads[2].path == "?" && awkwardBack.sceneLoads[3].path == "?" && awkwardBack.sceneLoads[5].path == "?" && awkwardBack.sceneLoads[5].mode == LoadMode::Switch,
                  "and a path that is blank (by spaces or by tabs) or empty is written as one");
        CHECK_MSG(awkwardBack.sceneLoads[4].path == "  padded \t name.scene  ", "while spaces at either end and a tab inside are kept exactly");
        CHECK_MSG(awkwardBack.sceneLoads[0].mode == LoadMode::Replace && awkwardBack.sceneLoads[1].mode == LoadMode::Switch && awkwardBack.sceneLoads[0].tick == 1 && awkwardBack.sceneLoads[4].tick == 5,
                  "the ticks and the modes are as they were");
        CHECK_MSG(InputRecording::Write(awkwardBack) == awkwardText, "and a second write is the first byte for byte");
    } else if (awkwardBack.ok) {
        CHECK_MSG(false, "the six loads are read back (found " + std::to_string(awkwardBack.sceneLoads.size()) + ")");
    }

    const InputRecording twice = InputRecording::Parse(head + "load 3 replace a.scene\nload 3 replace b.scene\nend 5\n", "twice");
    CHECK_MSG(twice.ok && twice.sceneLoads.size() == 2, "two loads on one tick are allowed: a script can ask twice in a frame and the later wins, but each applied one is a load");

    // The key belongs to version 3: a file that says version 2 and carries one has claimed a grammar without it.
    const InputRecording old = InputRecording::Parse("SUPERSONICREPLAY 2\nstep 3c888889\nticks 5\nload 3 replace a.scene\nend 5\n", "old");
    CHECK_MSG(!old.ok && old.error.find("version 3") != std::string::npos, "a version 2 file with a load line is refused, naming version 3: " + old.error);
    // And after the first tick it is a header keyword out of place, like every other.
    const InputRecording late = InputRecording::Parse(head + "t 0\nload 3 replace a.scene\nend 5\n", "late");
    CHECK_MSG(!late.ok, "a load line after the first tick is refused");
}

static void testARecordingThatCrossesALoadIsKeyedByTheRunTickAndReplaysThroughIt() {
    const Crossing scenes;
    const CrossingRecorded run = recordACrossing(scenes, "crossing", 100, 40);

    CHECK_MSG(run.text.rfind("SUPERSONICREPLAY 3\n", 0) == 0, "a recording that loaded is version 3");
    const ReplaySceneLoad expectedLoad{40, LoadMode::Replace, false, scenes.b};
    CHECK_MSG(run.file.sceneLoads.size() == 1 && run.file.sceneLoads[0] == expectedLoad,
              "it holds the one load, at the run tick it was applied at, in the mode it was, with the path it opened");
    CHECK_EQ(run.file.ticks.size(), size_t{100});
    // Checkpoints at the RUN's ticks 0 and 60 and the final at 100: the scene's tick was 60 at the end, which is the interval's own multiple and
    // used to stand for the final checkpoint, so the end of the run was never checked.
    std::vector<uint64_t> at;
    for (const ReplayCheckpoint& checkpoint : run.file.checkpoints) at.push_back(checkpoint.tick);
    CHECK_MSG((at == std::vector<uint64_t>{0, 60, 100}), "the checkpoints are at run ticks 0, 60 and the final 100 (found " + std::to_string(at.size()) + ")");

    const CrossingReplayed replay = replayACrossing(scenes, run.file, "crossing_replay", {{40, scenes.b, LoadMode::Replace}});
    CHECK_MSG(!replay.diverged, "the replay reproduces: " + replay.verdict);
    CHECK_MSG(replay.verdict.rfind("Replay reproduced 100 of 100 recorded tick(s) across 3 checkpoint(s).", 0) == 0,
              "and says it reached the run's tick 100, not the scene's 60: " + replay.verdict);
    CHECK_MSG(replay.finalHash == run.finalHash && replay.runTick == 100, "on the hash the recording ended on");

    // THE CONTROL that matters: a checkpoint AFTER the load, corrupted, is caught at ITS tick, and so is the final one.
    InputRecording midway = run.file;
    checkpointOf(midway, 60).hash ^= 1ull;
    const CrossingReplayed caughtMid = replayACrossing(scenes, midway, "crossing_mid", {{40, scenes.b, LoadMode::Replace}});
    CHECK_MSG(caughtMid.diverged && caughtMid.at == 60, "a corrupted checkpoint after the load is caught at tick 60 (found " + std::to_string(caughtMid.at) + ")");
    InputRecording last = run.file;
    checkpointOf(last, 100).hash ^= 1ull;
    const CrossingReplayed caughtLast = replayACrossing(scenes, last, "crossing_last", {{40, scenes.b, LoadMode::Replace}});
    CHECK_MSG(caughtLast.diverged && caughtLast.at == 100 && caughtLast.verdict.rfind("Replay diverged at tick 100: expected ", 0) == 0,
              "and the final one at tick 100: " + caughtLast.verdict);
    // And one BEFORE the load, which the load cannot have explained.
    InputRecording first = run.file;
    checkpointOf(first, 0).hash ^= 1ull;
    CHECK_MSG(replayACrossing(scenes, first, "crossing_first", {{40, scenes.b, LoadMode::Replace}}).at == 0, "a corrupted tick 0 is caught at tick 0");
}

static void testAReplayDivergesAtTheLoadWhenTheRunLoadsOtherwiseThanTheFileSays() {
    const Crossing scenes;
    const CrossingRecorded run = recordACrossing(scenes, "linediverge", 100, 40);
    const uint64_t marker = 40;

    // A load the file does not list, on a file with none: the run diverges AT the load's tick, which no checkpoint would reach before 60.
    InputRecording noLines = run.file;
    noLines.sceneLoads.clear();
    const CrossingReplayed unlisted = replayACrossing(scenes, noLines, "linediverge_unlisted", {{40, scenes.b, LoadMode::Replace}});
    CHECK_MSG(unlisted.diverged && unlisted.at == marker, "a load the recording does not list is a divergence at the tick it happened (found " + std::to_string(unlisted.at) + ")");
    CHECK_MSG(unlisted.verdict.rfind("Replay diverged at tick 40: ", 0) == 0 && unlisted.verdict.find("expected") == std::string::npos,
              "said in words and not as two hashes nobody computed: " + unlisted.verdict);

    // A load the file lists and the run never makes.
    const CrossingReplayed missed = replayACrossing(scenes, run.file, "linediverge_missed", {});
    CHECK_MSG(missed.diverged && missed.at == marker, "a listed load the run never makes diverges at the tick the file lists it at (found " + std::to_string(missed.at) + ")");

    // A load on another tick: later is a missed one (found when the run reaches the listed tick), earlier is an unlisted one.
    const CrossingReplayed later = replayACrossing(scenes, run.file, "linediverge_later", {{41, scenes.b, LoadMode::Replace}});
    CHECK_MSG(later.diverged && later.at == marker, "a load one tick late diverges at the listed tick");
    const CrossingReplayed earlier = replayACrossing(scenes, run.file, "linediverge_earlier", {{39, scenes.b, LoadMode::Replace}});
    CHECK_MSG(earlier.diverged && earlier.at == 39, "a load one tick early diverges at the tick it happened (found " + std::to_string(earlier.at) + ")");

    // Another mode, and one load too many.
    const CrossingReplayed switched = replayACrossing(scenes, run.file, "linediverge_mode", {{40, scenes.b, LoadMode::Switch}});
    CHECK_MSG(switched.diverged && switched.at == marker, "a Switch where the file says Replace diverges at the load");
    const CrossingReplayed twice = replayACrossing(scenes, run.file, "linediverge_twice", {{40, scenes.b, LoadMode::Replace}, {70, scenes.b, LoadMode::Replace}});
    CHECK_MSG(twice.diverged && twice.at == 70, "a second load the file does not list diverges at its tick (found " + std::to_string(twice.at) + ")");

    // The first divergence is the one kept, whatever follows it.
    CHECK_MSG(missed.verdict.find("Replay diverged at tick 40") == 0, "the verdict names the first: " + missed.verdict);

    // A PATH that differs is a label that differs (the scene may have been renamed), and the hash is the proof: the same scene under another name reproduces, with a warning.
    Log::Clear();
    const CrossingReplayed renamed = replayACrossing(scenes, run.file, "linediverge_renamed", {{40, scenes.bCopy, LoadMode::Replace}});
    CHECK_MSG(!renamed.diverged, "the same world loaded from another path reproduces: " + renamed.verdict);
    CHECK_MSG(loggedCount(Log::Level::Warning, "Replay", "s19_b_copy") == 1, "and says once that the path is not the recorded one");

    // And a recording with no load line replays exactly as it did: nothing is expected, nothing is flagged.
    const CrossingRecorded flat = recordACrossing(scenes, "linediverge_flat", 100, 1000);
    CHECK_MSG(flat.file.sceneLoads.empty() && flat.text.rfind("SUPERSONICREPLAY 2\n", 0) == 0, "a run that never loaded writes no line and is version 2");
    const CrossingReplayed flatReplay = replayACrossing(scenes, flat.file, "linediverge_flat_replay", {});
    CHECK_MSG(!flatReplay.diverged && flatReplay.verdict.rfind("Replay reproduced 100 of 100", 0) == 0, "and replays: " + flatReplay.verdict);
}

// Added by the mutation pass of S19. A replay world stepped by hand: `ticksRun` ticks through the session as the app steps them, the file's load lines as they were written.
namespace {

struct SteppedReplay {
    CrossingWorld world;
    RecordingSession session;
    SteppedReplay(const Crossing& scenes, const InputRecording& file, const std::string& name) : world(scenes.a) {
        restDevices();
        const fs::path path = sessionFile(name);
        std::string error;
        CHECK_MSG(InputRecording::Save(file, path.string(), error), "the replay file is written: " + error);
        CHECK_MSG(session.SetUp(world.registry, {path.string(), ""}, scenes.a), "the replay starts");
    }
    ~SteppedReplay() { restDevices(); }
};

} // namespace

static void testALoadThatIsDueAtATickIsNoticedAtThatTickAndNotATickLater() {
    const Crossing scenes;
    const CrossingRecorded run = recordACrossing(scenes, "due_step", 100, 40);   // lists one load, at tick 40
    SteppedReplay replay(scenes, run.file, "due_step_replay");
    Log::Clear();
    bool steppedThrough = true;
    for (int i = 0; i < 40; ++i) steppedThrough = replay.world.tick(replay.session, false) && steppedThrough;
    CHECK_MSG(steppedThrough, "forty ticks step");
    CHECK_MSG(!replay.session.Diverged(), "a load listed at tick 40 is not yet due when tick 39 has stepped");
    CHECK_MSG(replay.world.tick(replay.session, false), "tick 40 steps");
    CHECK_MSG(replay.session.Diverged() && replay.session.DivergedAtTick() == 40,
              "and the run that made no load is found AT tick 40, by the step of tick 40 itself and not the next (found " + std::to_string(replay.session.DivergedAtTick()) + ")");
    std::ostringstream said;
    CHECK(replay.session.Finish(replay.world.registry, "", said));
    CHECK_MSG(said.str().find("the run made none by then") != std::string::npos, "in words: " + said.str());
    CHECK_EQ(loggedCount(Log::Level::Error, "Replay", "diverged at tick 40: the recording lists"), 1);   // the log says it once, as an error (the statement sweep of S19 deleted the line)
}

// A load that does not match the file's is found AT the load, in words of its own kind, and nothing else is said about it (the mutation pass and the statement sweep of S19).
static void testALoadThatDoesNotMatchTheFilesIsFoundAtOnceAndSaysNothingMoreAboutItsPath() {
    const Crossing scenes;
    const CrossingRecorded run = recordACrossing(scenes, "mismatch", 100, 40);   // lists a Replace of scenes.b at tick 40

    {   // another mode, on the right tick: found by the load itself, and the path (which is not the file's either) is not remarked on after a finding
        SteppedReplay replay(scenes, run.file, "mismatch_mode");
        Log::Clear();
        for (int i = 0; i < 40; ++i) replay.world.tick(replay.session, false);
        CHECK(replay.world.load(replay.session, scenes.bCopy, LoadMode::Switch));
        CHECK_MSG(replay.session.Diverged() && replay.session.DivergedAtTick() == 40, "a Switch where the file lists a Replace is a divergence at once, before any tick steps");
        std::ostringstream said;
        CHECK(replay.session.Finish(replay.world.registry, "", said));
        CHECK_MSG(said.str().find("the run loaded a Switch of") != std::string::npos && said.str().find("the recording lists a Replace of") != std::string::npos, "in the words of the mode: " + said.str());
        CHECK_MSG(loggedCount(Log::Level::Warning, "Replay", "where the recording opened") == 0, "and says nothing of a path after a finding");
    }
    {   // a tick earlier than the file lists
        SteppedReplay replay(scenes, run.file, "mismatch_early");
        Log::Clear();
        for (int i = 0; i < 39; ++i) replay.world.tick(replay.session, false);
        CHECK(replay.world.load(replay.session, scenes.bCopy));
        CHECK_MSG(replay.session.Diverged() && replay.session.DivergedAtTick() == 39, "a load a tick early is a divergence at once, at the tick it was made");
        CHECK_MSG(loggedCount(Log::Level::Warning, "Replay", "where the recording opened") == 0, "and says nothing of a path after a finding");
    }
    {   // a tick later than the file lists, with no step between
        SteppedReplay replay(scenes, run.file, "mismatch_late");
        Log::Clear();
        replay.world.registry.ctx().get<SimulationClock>().runTick = 50;
        CHECK(replay.world.load(replay.session, scenes.bCopy));
        CHECK_MSG(replay.session.Diverged() && replay.session.DivergedAtTick() == 40, "a load made after the listed tick, with no step to say so, is a divergence at the listed tick");
        CHECK_MSG(loggedCount(Log::Level::Warning, "Replay", "where the recording opened") == 0, "and says nothing of a path after a finding");
    }
    {   // the control: the same path on the right tick in the right mode says it once and does not diverge
        SteppedReplay replay(scenes, run.file, "mismatch_control");
        Log::Clear();
        for (int i = 0; i < 40; ++i) replay.world.tick(replay.session, false);
        CHECK(replay.world.load(replay.session, scenes.bCopy));
        CHECK_MSG(!replay.session.Diverged(), "(the control: the right tick and mode with another path is no divergence)");
        CHECK_MSG(loggedCount(Log::Level::Warning, "Replay", "where the recording opened") == 1, "(and the path is remarked on, once)");
    }
}

static void testALoadTheRunMadeAfterTheTickTheFileListsItIsAFindingEvenWithoutAStepBetween() {
    const Crossing scenes;
    const CrossingRecorded run = recordACrossing(scenes, "late_note", 100, 40);   // lists one load, at tick 40
    SteppedReplay replay(scenes, run.file, "late_note_replay");
    // A caller that carries the run on past tick 40 without a step that reaches it, and loads then: the load is applied at run tick 50 where the file lists tick 40.
    replay.world.registry.ctx().get<SimulationClock>().runTick = 50;
    CHECK_MSG(replay.world.load(replay.session, scenes.b), "the load applies");
    CHECK_MSG(replay.session.Diverged() && replay.session.DivergedAtTick() == 40,
              "the replay diverged where the file lists the load, not where it was made (found " + std::to_string(replay.session.DivergedAtTick()) + ")");
    std::ostringstream said;
    CHECK(replay.session.Finish(replay.world.registry, "", said));
    CHECK_MSG(said.str().find("the run made none there (it loaded") != std::string::npos && said.str().find("at tick 50") != std::string::npos,
              "and says both ticks: " + said.str());
}

static void testALoadListedAtTheTickTheRunEndsOnThatTheRunNeverMadeIsFoundWhenTheReplayEnds() {
    const Crossing scenes;
    const CrossingRecorded flat = recordACrossing(scenes, "due_finish_flat", 100, 1000);   // no load, final checkpoint at 100
    const CrossingReplayed control = replayACrossing(scenes, flat.file, "due_finish_control", {});
    CHECK_MSG(!control.diverged, "(the control: the recording with no load line reproduces: " + control.verdict + ")");

    InputRecording listed = flat.file;
    listed.sceneLoads.push_back({100, LoadMode::Replace, false, scenes.b});   // allowed by the file's rule: a load at the declared count
    const CrossingReplayed missed = replayACrossing(scenes, listed, "due_finish_listed", {});
    CHECK_MSG(missed.diverged && missed.at == 100, "a load listed at tick 100 that a run of 100 ticks never made is a divergence at tick 100 (found " + std::to_string(missed.at) + ")");
    CHECK_MSG(missed.verdict.find("the run made none by then") != std::string::npos, "in words, since every checkpoint agreed: " + missed.verdict);
}

// ---- X4, step 1: a recording that crosses an additive load and an unload ------------------------------------------------------------

namespace {

// A scene of two props, to be opened BESIDE the first one's world: other tags than the Crossing scenes use, so that the body the tick moves is the primary scene's own.
std::string writePropsFile(const std::string& name, float x) {
    entt::registry source;
    const auto prop = source.create();
    source.emplace<TagComponent>(prop, "Prop");
    source.emplace<TransformComponent>(prop, glm::vec3(x, 1.0f, 0.0f));
    const auto lamp = source.create();
    source.emplace<TagComponent>(lamp, "Lamp");
    source.emplace<TransformComponent>(lamp, glm::vec3(x, 3.0f, 0.0f));
    fs::create_directories(scratchDirectory());
    const fs::path file = scratchDirectory() / (name + ".scene");
    CHECK_MSG(SceneSerializer::Serialize(source, file.string()).ok, "the props scene file is written");
    return file.string();
}

struct SceneOp {
    uint64_t tick;
    ReplaySceneLoad::Op op;   // Primary is a Replace load of `path`
    SceneId id;
    std::string path;
};

void doOps(CrossingWorld& world, RecordingSession& session, const std::vector<SceneOp>& ops) {
    const uint64_t at = world.clock().runTick;
    for (const SceneOp& op : ops) {
        if (op.tick != at) continue;
        if (op.op == ReplaySceneLoad::Op::Primary) world.load(session, op.path);
        else if (op.op == ReplaySceneLoad::Op::Additive) world.loadAdditive(session, op.path, op.id);
        else world.unload(session, op.id);
    }
}

CrossingRecorded recordWithOps(const Crossing& scenes, const std::string& name, uint64_t ticks, const std::vector<SceneOp>& ops) {
    CrossingRecorded out;
    restDevices();
    CrossingWorld world(scenes.a);
    RecordingSession session;
    const fs::path file = sessionFile(name);
    std::error_code ec;
    fs::remove(file, ec);
    CHECK_MSG(session.SetUp(world.registry, {"", file.string()}, scenes.a), "a recording starts");
    for (uint64_t i = 0; i < ticks; ++i) {
        doOps(world, session, ops);
        CHECK_MSG(world.tick(session, true), "a recording never ends the run");
    }
    std::ostringstream said;
    CHECK_MSG(session.Finish(world.registry, file.string(), said), "the recording was written");
    out.finalHash = StateHash::Compute(world.registry);
    out.file = InputRecording::Load(file.string());
    CHECK_MSG(out.file.ok, "what the session wrote reads back: " + out.file.error);
    out.text = textOf(file);
    restDevices();
    return out;
}

CrossingReplayed replayWithOps(const Crossing& scenes, const InputRecording& file, const std::string& name, const std::vector<SceneOp>& ops) {
    CrossingReplayed out;
    restDevices();
    CrossingWorld world(scenes.a);
    RecordingSession session;
    const fs::path path = sessionFile(name);
    std::string error;
    CHECK_MSG(InputRecording::Save(file, path.string(), error), "the replay file is written: " + error);
    CHECK_MSG(session.SetUp(world.registry, {path.string(), ""}, scenes.a), "the replay starts");
    for (uint64_t guard = 0; guard < 100000; ++guard) {
        doOps(world, session, ops);
        if (!world.tick(session, false)) break;
    }
    std::ostringstream said;
    CHECK(session.Finish(world.registry, "", said));
    out.diverged = session.Diverged();
    out.at = session.DivergedAtTick();
    out.verdict = said.str();
    out.runTick = world.clock().runTick;
    out.finalHash = StateHash::Compute(world.registry);
    restDevices();
    return out;
}

} // namespace

static void testAnAdditiveLoadLineAndAnUnloadLineRoundTripAndOnlyThenIsTheFileVersionThree() {
    // A recording of a run that opened nothing beside its scene says neither word, and is the file it was.
    InputRecording plain = emptyRun(5);
    plain.sceneLoads.push_back({2, LoadMode::Replace, false, "assets/scenes/Second.scene"});
    const std::string plainText = InputRecording::Write(plain);
    CHECK_MSG(plainText.find("additive") == std::string::npos && plainText.find("\nunload ") == std::string::npos,
              "a recording with only a Replace says neither `additive` nor `unload`");

    InputRecording run = emptyRun(8);
    run.sceneLoads.push_back({1, LoadMode::Replace, false, "assets/scenes/First.scene"});
    run.sceneLoads.push_back({2, LoadMode::Replace, false, "assets/scenes/Extras One.scene", ReplaySceneLoad::Op::Additive, 1});
    run.sceneLoads.push_back({2, LoadMode::Replace, false, "assets/scenes/Extras Two.scene", ReplaySceneLoad::Op::Additive, 4294967295u});
    run.sceneLoads.push_back({6, LoadMode::Replace, false, "", ReplaySceneLoad::Op::Unload, 1});
    run.sceneLoads.push_back({8, LoadMode::Replace, false, "", ReplaySceneLoad::Op::Unload, 4294967295u});
    const std::string text = InputRecording::Write(run);
    CHECK_MSG(text.rfind("SUPERSONICREPLAY 3\n", 0) == 0, "a recording with an additive load or an unload is version 3");
    CHECK_MSG(text.find("\nload 2 additive 1 assets/scenes/Extras One.scene\n") != std::string::npos,
              "an additive load is `load <tick> additive <id> <path>`, the path the rest of the line (a space is fine)");
    CHECK_MSG(text.find("\nunload 6 1\n") != std::string::npos, "an unload is `unload <tick> <id>`");
    CHECK_MSG(text.find("\nload 2 additive 4294967295 assets/scenes/Extras Two.scene\n") != std::string::npos, "the largest id is written whole");
    const size_t firstTick = text.find("\nt ");
    CHECK_MSG(firstTick == std::string::npos || text.find("\nunload 8 4294967295\n") < firstTick, "the lines are in the header, in the order the list had");

    const InputRecording back = InputRecording::Parse(text, "additive");
    CHECK_MSG(back.ok, "and it parses: " + back.error);
    CHECK_MSG(back.sceneLoads == run.sceneLoads, "with every line as it was written, in order, the primary load among them");
    CHECK_MSG(InputRecording::Write(back) == text, "and writes back byte for byte");

    const std::string head = "SUPERSONICREPLAY 3\nstep 3c888889\nticks 5\n";
    CHECK_MSG(InputRecording::Parse(head + "load 5 additive 2 a.scene\nunload 5 2\nend 5\n", "at-end").ok, "both at the declared tick count are read");
    struct Bad { const char* line; const char* why; };
    const Bad refused[] = {
        {"load 3 additive\n", "an additive load needs an id and a path"},
        {"load 3 additive 1\n", "an additive load needs a path"},
        {"load 3 additive 1   \n", "an additive load whose path is nothing but spaces"},
        {"load 3 additive 0 a.scene\n", "scene 0 is the primary scene's"},
        {"load 3 additive x a.scene\n", "an id that is not a number"},
        {"load 3 additive -1 a.scene\n", "a negative id"},
        {"load 3 additive 4294967296 a.scene\n", "an id one past the largest"},
        {"load 3 additive a.scene\n", "a path where the id goes"},
        {"unload 3\n", "an unload needs an id"},
        {"unload 3 0\n", "the primary scene is not unloaded"},
        {"unload 3 x\n", "an id that is not a number"},
        {"unload 3 1 a.scene\n", "an unload names no path"},
        {"unload 3 1 2\n", "nor a second id"},
        {"unload x 1\n", "a tick that is not a number"},
        {"unload\n", "nothing at all"},
        {"load 4 additive 1 a.scene\nunload 3 1\n", "ticks that go backwards, an unload after a load"},
        {"unload 4 1\nload 3 additive 1 a.scene\n", "ticks that go backwards, a load after an unload"},
    };
    for (const Bad& bad : refused) {
        const InputRecording read = InputRecording::Parse(head + bad.line + "end 5\n", "bad");
        CHECK_MSG(!read.ok, std::string("refused: ") + bad.why);
    }
    const InputRecording past = InputRecording::Parse(head + "unload 6 1\nend 5\n", "past");
    CHECK_MSG(!past.ok && past.error.find("unload") != std::string::npos, "an unload past the run is refused, naming the line: " + past.error);
    const InputRecording pastLoad = InputRecording::Parse(head + "load 6 additive 1 a.scene\nend 5\n", "past-load");
    CHECK_MSG(!pastLoad.ok && pastLoad.error.find("load") != std::string::npos, "and so is an additive load: " + pastLoad.error);

    // The two belong to version 3: a file that says version 2 and carries either has claimed a grammar without it.
    const InputRecording oldLoad = InputRecording::Parse("SUPERSONICREPLAY 2\nstep 3c888889\nticks 5\nload 3 additive 1 a.scene\nend 5\n", "old");
    CHECK_MSG(!oldLoad.ok && oldLoad.error.find("version 3") != std::string::npos, "a version 2 file with an additive load is refused, naming version 3: " + oldLoad.error);
    const InputRecording oldUnload = InputRecording::Parse("SUPERSONICREPLAY 2\nstep 3c888889\nticks 5\nunload 3 1\nend 5\n", "old");
    CHECK_MSG(!oldUnload.ok && oldUnload.error.find("version 3") != std::string::npos, "and one with an unload: " + oldUnload.error);
    // And after the first tick each is a header keyword out of place, like every other.
    CHECK_MSG(!InputRecording::Parse(head + "t 0\nunload 3 1\nend 5\n", "late").ok, "an unload after the first tick is refused");
    CHECK_MSG(!InputRecording::Parse(head + "t 0\nload 3 additive 1 a.scene\nend 5\n", "late").ok, "and so is an additive load");
}

static void testARecordingThatOpenedAndClosedAnAdditiveSceneReplaysThroughBothAndSaysWhereItDoesNot() {
    const Crossing scenes;
    const std::string props = writePropsFile("x4_props", 20.0f);
    const std::string more = writePropsFile("x4_more", 40.0f);
    using Op = ReplaySceneLoad::Op;
    const std::vector<SceneOp> ops = {{30, Op::Additive, 1, props}, {50, Op::Additive, 2, more}, {70, Op::Unload, 1, ""}};

    const CrossingRecorded run = recordWithOps(scenes, "additive_run", 100, ops);
    CHECK_MSG(run.text.rfind("SUPERSONICREPLAY 3\n", 0) == 0, "a recording that opened a scene beside its own is version 3");
    const std::vector<ReplaySceneLoad> expected = {{30, LoadMode::Replace, false, props, Op::Additive, 1}, {50, LoadMode::Replace, false, more, Op::Additive, 2},
                                                   {70, LoadMode::Replace, false, "", Op::Unload, 1}};
    CHECK_MSG(run.file.sceneLoads == expected, "it holds the three lines, at the run ticks they were applied at, with the ids and the path that was opened");
    std::vector<uint64_t> at;
    for (const ReplayCheckpoint& checkpoint : run.file.checkpoints) at.push_back(checkpoint.tick);
    CHECK_MSG((at == std::vector<uint64_t>{0, 60, 100}), "the checkpoints are at run ticks 0, 60 and the final 100: the additive scenes did not start the scene's clock over");

    const CrossingReplayed replay = replayWithOps(scenes, run.file, "additive_replay", ops);
    CHECK_MSG(!replay.diverged, "the replay reproduces: " + replay.verdict);
    CHECK_MSG(replay.verdict.rfind("Replay reproduced 100 of 100 recorded tick(s) across 3 checkpoint(s).", 0) == 0, "and says so: " + replay.verdict);
    CHECK_MSG(replay.finalHash == run.finalHash, "on the hash the recording ended on");

    // The checkpoint at 60 is taken with both additive scenes loaded, and the final one with scene 1 gone: each is a check on what the lines did.
    InputRecording midway = run.file;
    checkpointOf(midway, 60).hash ^= 1ull;
    const CrossingReplayed caughtMid = replayWithOps(scenes, midway, "additive_mid", ops);
    CHECK_MSG(caughtMid.diverged && caughtMid.at == 60, "a corrupted checkpoint after the loads is caught at tick 60 (found " + std::to_string(caughtMid.at) + ")");
    InputRecording last = run.file;
    checkpointOf(last, 100).hash ^= 1ull;
    const CrossingReplayed caughtLast = replayWithOps(scenes, last, "additive_last", ops);
    CHECK_MSG(caughtLast.diverged && caughtLast.at == 100, "and the final one, after the unload, at tick 100 (found " + std::to_string(caughtLast.at) + ")");

    // A replay in a world that never opens the scene: the load is due at 30 and is not there.
    const CrossingReplayed never = replayWithOps(scenes, run.file, "additive_never", {});
    CHECK_MSG(never.diverged && never.at == 30 && never.verdict.find("the run made none by then") != std::string::npos,
              "a run that never opens the scene is found at the tick the load was due, in words (found tick " + std::to_string(never.at) + "): " + never.verdict);
    CHECK_MSG(never.verdict.find("an additive scene " + props + " as scene 1") != std::string::npos, "naming the load and its id: " + never.verdict);
    // The right scene under another id, a tick late, and as the wrong kind of operation.
    const CrossingReplayed otherId = replayWithOps(scenes, run.file, "additive_id", {{30, Op::Additive, 7, props}, {50, Op::Additive, 2, more}, {70, Op::Unload, 1, ""}});
    CHECK_MSG(otherId.diverged && otherId.at == 30 && otherId.verdict.find("as scene 7 and the recording lists an additive scene") != std::string::npos,
              "the same scene under another id is a divergence at the load: " + otherId.verdict);
    const CrossingReplayed late = replayWithOps(scenes, run.file, "additive_late", {{31, Op::Additive, 1, props}, {50, Op::Additive, 2, more}, {70, Op::Unload, 1, ""}});
    CHECK_MSG(late.diverged && late.at == 30, "a load one tick late is found at the tick it was due (found " + std::to_string(late.at) + ")");
    const CrossingReplayed noUnload = replayWithOps(scenes, run.file, "additive_nounload", {{30, Op::Additive, 1, props}, {50, Op::Additive, 2, more}});
    CHECK_MSG(noUnload.diverged && noUnload.at == 70 && noUnload.verdict.find("an unload of scene 1 at tick 70 and the run made none by then") != std::string::npos,
              "a run that never unloads is found at the unload's tick, in words (found tick " + std::to_string(noUnload.at) + "): " + noUnload.verdict);
    const CrossingReplayed wrongKind = replayWithOps(scenes, run.file, "additive_kind", {{30, Op::Additive, 1, props}, {50, Op::Additive, 2, more}, {70, Op::Unload, 2, ""}});
    CHECK_MSG(wrongKind.diverged && wrongKind.at == 70 && wrongKind.verdict.find("the run made an unload of scene 2 and the recording lists an unload of scene 1") != std::string::npos,
              "an unload of another scene is found at the unload: " + wrongKind.verdict);
    const CrossingReplayed extra = replayWithOps(scenes, run.file, "additive_extra", {{30, Op::Additive, 1, props}, {50, Op::Additive, 2, more}, {70, Op::Unload, 1, ""}, {80, Op::Unload, 2, ""}});
    CHECK_MSG(extra.diverged && extra.at == 80 && extra.verdict.find("the recording lists no more loads") != std::string::npos,
              "an operation the file does not list is found when the run makes it: " + extra.verdict);

    // A Replace of the primary scene between the two (the additive scene goes with the world) is its own line, in the order the run made them.
    const std::vector<SceneOp> mixed = {{20, Op::Additive, 1, props}, {40, Op::Primary, 0, scenes.b}};
    const CrossingRecorded crossing = recordWithOps(scenes, "additive_mixed", 80, mixed);
    CHECK_MSG(crossing.file.sceneLoads.size() == 2 && crossing.file.sceneLoads[0].op == Op::Additive && crossing.file.sceneLoads[1].op == Op::Primary,
              "an additive load and a Replace are two lines, in the order they were made");
    const CrossingReplayed mixedReplay = replayWithOps(scenes, crossing.file, "additive_mixed_replay", mixed);
    CHECK_MSG(!mixedReplay.diverged && mixedReplay.finalHash == crossing.finalHash, "and the run reproduces: " + mixedReplay.verdict);
}

static void testARunThatMadeNoAdditiveLoadIsTheRecordingItWasBeforeAndAReplayOfItIgnoresTheNewCalls() {
    const Crossing scenes;
    // Version 2 stays version 2: nothing a run that never opened a scene beside its own did is different in the file.
    const CrossingRecorded flat = recordWithOps(scenes, "x4_flat", 70, {});
    CHECK_MSG(flat.text.rfind("SUPERSONICREPLAY 2\n", 0) == 0 && flat.text.find("additive") == std::string::npos && flat.text.find("unload") == std::string::npos,
              "a recording with no additive load and no unload is the version 2 file it always was");
    const CrossingRecorded replaced = recordWithOps(scenes, "x4_replaced", 70, {{30, ReplaySceneLoad::Op::Primary, 0, scenes.b}});
    CHECK_MSG(replaced.text.rfind("SUPERSONICREPLAY 3\n", 0) == 0 && replaced.text.find("additive") == std::string::npos && replaced.text.find("unload") == std::string::npos,
              "one with only a Replace is version 3 for that line, and has neither of the new ones");
    const CrossingReplayed replayed = replayWithOps(scenes, replaced.file, "x4_replaced_replay", {{30, ReplaySceneLoad::Op::Primary, 0, scenes.b}});
    CHECK_MSG(!replayed.diverged && replayed.finalHash == replaced.finalHash, "and a replay of it is as it was: " + replayed.verdict);
    // A refused additive load is not a line: nothing was done, so there is nothing to replay.
    {
        restDevices();
        CrossingWorld world(scenes.a);
        RecordingSession session;
        const fs::path file = sessionFile("x4_refused");
        std::error_code ec;
        fs::remove(file, ec);
        CHECK(session.SetUp(world.registry, {"", file.string()}, scenes.a));
        CHECK_MSG(!world.loadAdditive(session, (scratchDirectory() / "there_is_no_such_scene.scene").string(), 1), "an additive load of a file that is not there is refused");
        CHECK_MSG(!world.loadAdditive(session, scenes.b, 0), "and one into scene 0");
        CHECK_MSG(!world.unload(session, 3), "and an unload of a scene that is not loaded");
        for (int i = 0; i < 3; ++i) CHECK(world.tick(session, true));
        std::ostringstream said;
        CHECK(session.Finish(world.registry, file.string(), said));
        const InputRecording read = InputRecording::Load(file.string());
        CHECK_MSG(read.ok && read.sceneLoads.empty(), "none of the three refusals is a line of the recording");
        restDevices();
    }
}

// S24, step 5: a navigation grid in a recording. The grid is the game's own state and the registry does not hold it, so the oracle sees it only through the contributor
// NavSystem::RegisterContributor puts in. These cases run the real RecordingSession over a world whose game tick writes a wall at tick 40: a replay that writes another wall is
// a different run and must be found at the next checkpoint (tick 60), and a run with no contributor is blind to the same difference (the control that shows the seam is what sees it).
namespace {

constexpr uint64_t kNavWriteTick = 40;

NavGrid navSessionGrid() {
    NavGrid grid;
    grid.Resize(12, 8);
    return grid;
}

// The game tick of the session world: at tick 40 it writes `wall` into the grid, then runs the tick as SessionWorld does.
bool navSessionTick(SessionWorld& world, NavGrid& grid, RecordingSession& session, bool drivingTheDevices, const NavGrid::Cell& wall, uint64_t writeTick = kNavWriteTick) {
    if (world.clockTick() == writeTick) grid.SetCost(wall.x, wall.y, NavGrid::kBlocked);
    return world.tick(session, drivingTheDevices);
}

Recorded recordANavSession(const std::string& name, size_t ticks, const NavGrid::Cell& wall) {
    Recorded out;
    restDevices();
    SessionWorld world;
    NavGrid grid = navSessionGrid();
    NavSystem::Publish(world.registry, "Nav", &grid);
    RecordingSession session;
    const fs::path file = sessionFile(name);
    std::error_code ec;
    fs::remove(file, ec);
    CHECK_MSG(session.SetUp(world.registry, {"", file.string()}, kSessionScene), "a recording starts");
    for (size_t i = 0; i < ticks; ++i) {
        const bool ran = navSessionTick(world, grid, session, true, wall);
        CHECK_MSG(ran, "a recording never ends the run");
        if (!ran) break;
    }
    std::ostringstream said;
    CHECK_MSG(session.Finish(world.registry, file.string(), said), "the recording was written");
    out.finalHash = StateHash::Compute(world.registry);
    out.file = InputRecording::Load(file.string());
    CHECK_MSG(out.file.ok, "what the session wrote reads back: " + out.file.error);
    restDevices();
    return out;
}

struct NavReplayed {
    bool diverged{false};
    uint64_t at{0};
    std::string verdict;
};

NavReplayed replayANavSession(const InputRecording& recording, const std::string& name, const NavGrid::Cell& wall, uint64_t writeTick = kNavWriteTick) {
    NavReplayed out;
    ReplayRig rig(recording, name);
    NavGrid grid = navSessionGrid();
    NavSystem::Publish(rig.world.registry, "Nav", &grid);
    const uint64_t ticks = recording.ticks.size();
    while (rig.world.clockTick() < ticks) {
        if (!navSessionTick(rig.world, grid, rig.session, false, wall, writeTick)) break;
    }
    std::ostringstream said;
    CHECK(rig.session.Finish(rig.world.registry, "", said));
    out.diverged = rig.session.Diverged();
    out.at = rig.session.DivergedAtTick();
    out.verdict = said.str();
    return out;
}

} // namespace

static void testAGridInTheOracleIsHeldByARecordingAndAWallElsewhereIsFoundAtTheNextCheckpoint() {
    StateHash::ClearContributors();
    CHECK_MSG(NavSystem::RegisterContributor("Nav"), "the grid's contributor registers once");
    const NavGrid::Cell wallA{ 5, 3 };
    const NavGrid::Cell wallB{ 6, 3 };

    const Recorded run = recordANavSession("nav_a", 130, wallA);
    CHECK_MSG(run.file.checkpoints.size() == 4 && run.file.checkpoints[1].tick == 60 && run.file.checkpoints[2].tick == 120, "the recording holds checkpoints at 0, 60, 120 and the last tick");
    CHECK_MSG(run.file.checkpoints[1].hash != run.file.checkpoints[0].hash, "and the grid's wall is in the hash by tick 60 as the body's walk is");

    // The same wall reproduces: the oracle holds what a faithful replay writes.
    const NavReplayed same = replayANavSession(run.file, "nav_a_same", wallA);
    CHECK_MSG(!same.diverged && same.verdict.rfind("Replay reproduced 130 of 130", 0) == 0, "the same wall reproduces: " + same.verdict);

    // Another wall at the same tick: the registry is the same, the grid is not, and the replay says so at tick 60, where the first checkpoint after the write is.
    const NavReplayed other = replayANavSession(run.file, "nav_a_other", wallB);
    CHECK_MSG(other.diverged && other.at == 60, "another wall is a divergence at tick 60 (found " + std::to_string(other.at) + ")");
    CHECK_MSG(other.verdict.rfind("Replay diverged at tick 60", 0) == 0, "and the verdict names it: " + other.verdict);

    // The oracle sees what the grid IS and not what was done to it: the same wall written a tick late is the same grid at tick 60 and reproduces, a wall written after tick 60 is not yet there.
    const NavReplayed late = replayANavSession(run.file, "nav_a_late", wallA, kNavWriteTick + 1);
    CHECK_MSG(!late.diverged, "the same wall written one tick later is the same grid at the checkpoint: " + late.verdict);
    const NavReplayed tooLate = replayANavSession(run.file, "nav_a_too_late", wallA, 61);
    CHECK_MSG(tooLate.diverged && tooLate.at == 60, "a wall not yet written at tick 60 is a divergence there (found " + std::to_string(tooLate.at) + ")");

    StateHash::ClearContributors();

    // The control: the same two runs with no contributor on either side. The registry holds nothing of the grid, so a different wall is invisible to the hash and the replay
    // reproduces. Without this the cases above would pass for a reason other than the seam.
    const Recorded blind = recordANavSession("nav_blind", 130, wallA);
    CHECK_MSG(blind.file.checkpoints[1].hash != run.file.checkpoints[1].hash, "a recording made with the contributor differs from one made without (the contributor is in the hash)");
    const NavReplayed unseen = replayANavSession(blind.file, "nav_blind_other", wallB);
    CHECK_MSG(!unseen.diverged && unseen.verdict.rfind("Replay reproduced 130 of 130", 0) == 0, "with no contributor another wall reproduces (the grid is in no hash): " + unseen.verdict);
    CHECK_MSG(blind.finalHash != run.finalHash, "and the final hash of the two recordings differs, by the contributor alone");
    restDevices();
}

// =============================================================================================================================
// S26, step 1: WHO HANDS A TICK ITS INPUT (core/TickInputProvider.hpp)
// =============================================================================================================================
//
// RecordingSession::Step keeps the hash half of a recording and a replay and asks its provider for the input half. These cases hold the provider by itself (what each kind does
// to the tick), through the session (which kind it makes, and when another may be installed) and as the network will use it (a queue that something fills). The bit-for-bit
// claim that the old paths are the old paths is the rest of this suite, which did not change.

namespace {

// A tick of input that moves the session world's body by `moveX` (the axis its tick function reads), all else at rest.
Input::TickInput moveTick(float moveX) {
    Input::TickInput tick;
    tick.axes.emplace_back("MoveX", moveX);
    return tick;
}

bool kindIs(const RecordingSession& session, const char* kind) { return std::string(session.InputKind()) == kind; }

} // namespace

static void testTheSessionMakesTheProviderItsKindOfRunNeeds() {
    restDevices();
    {   // a session nobody set up, and one set up with neither path, are plain runs
        RecordingSession bare;
        CHECK_MSG(kindIs(bare, "live"), std::string("a session nobody set up hands the devices' input: ") + bare.InputKind());
        SessionWorld world;
        RecordingSession plain;
        CHECK(plain.SetUp(world.registry, {"", ""}, kSessionScene));
        CHECK_MSG(kindIs(plain, "live"), std::string("a plain run is live: ") + plain.InputKind());
    }
    {
        SessionWorld world;
        RecordingSession session;
        const fs::path file = sessionFile("provider_kind_recording");
        CHECK(session.SetUp(world.registry, {"", file.string()}, kSessionScene));
        CHECK_MSG(kindIs(session, "recording"), std::string("a recording captures: ") + session.InputKind());
    }
    const Recorded run = recordASession("provider_kind", 3);
    ReplayRig rig(run.file, "provider_kind");
    CHECK_MSG(kindIs(rig.session, "replaying"), std::string("a replay feeds: ") + rig.session.InputKind());
    {   // both paths asked for (the command line refuses it, the session is not asked to): the replay is what runs, and nothing is recorded over it
        SessionWorld world;
        RecordingSession both;
        const fs::path replayFile = sessionFile("provider_kind_both_replay");
        std::string error;
        CHECK(InputRecording::Save(run.file, replayFile.string(), error));
        CHECK(both.SetUp(world.registry, {replayFile.string(), sessionFile("provider_kind_both_record").string()}, kSessionScene));
        CHECK_MSG(kindIs(both, "replaying"), std::string("a session handed both paths replays: ") + both.InputKind());
    }
    restDevices();
}

static void testAProviderCanOnlyBeInstalledOnAPlainSession() {
    restDevices();
    {
        SessionWorld world;
        RecordingSession session;
        CHECK(session.SetUp(world.registry, {"", ""}, kSessionScene));
        CHECK_MSG(!session.SetInputProvider(nullptr), "no provider is refused");
        CHECK_MSG(kindIs(session, "live"), "and the session is still live after it");
        CHECK_MSG(session.SetInputProvider(std::make_unique<QueuedInputProvider>()), "a plain run takes another source of input");
        CHECK_MSG(kindIs(session, "queued"), std::string("and says which: ") + session.InputKind());
        CHECK_MSG(session.SetInputProvider(std::make_unique<LiveInputProvider>()) && kindIs(session, "live"), "and takes the live one back");
    }
    {   // a recording owns its provider: the file it writes is what the provider captured
        SessionWorld world;
        RecordingSession session;
        const fs::path file = sessionFile("provider_refused_recording");
        CHECK(session.SetUp(world.registry, {"", file.string()}, kSessionScene));
        CHECK_MSG(!session.SetInputProvider(std::make_unique<QueuedInputProvider>()), "a recording refuses another provider");
        CHECK_MSG(kindIs(session, "recording"), "and keeps its own");
    }
    const Recorded run = recordASession("provider_refused", 3);
    ReplayRig rig(run.file, "provider_refused");
    CHECK_MSG(!rig.session.SetInputProvider(std::make_unique<QueuedInputProvider>()), "a replay refuses another provider");
    CHECK_MSG(kindIs(rig.session, "replaying"), "and keeps its own");
    {   // THE OTHER ORDER (S26 review): a provider put in first is not replaced, without a word, by the recording or the replay that is asked for after it
        SessionWorld world;
        RecordingSession session;
        const fs::path replayFile = sessionFile("provider_refused_late_replay");
        std::string error;
        CHECK(InputRecording::Save(run.file, replayFile.string(), error));
        CHECK(session.SetInputProvider(std::make_unique<QueuedInputProvider>()));
        CHECK_MSG(!session.SetUp(world.registry, {"", sessionFile("provider_refused_late_record").string()}, kSessionScene), "a session that was handed a provider refuses to be set up to record");
        CHECK_MSG(kindIs(session, "queued") && !session.Recording(), "and keeps the provider it was handed, with nothing recording");
        CHECK_MSG(!session.SetUp(world.registry, {replayFile.string(), ""}, kSessionScene), "and to replay");
        CHECK_MSG(kindIs(session, "queued") && !session.Replaying(), "and keeps it, with nothing replaying");
        CHECK_MSG(session.SetUp(world.registry, {"", ""}, kSessionScene) && kindIs(session, "queued"), "a set-up that asks for neither is a plain run, and leaves the provider alone");
    }
    restDevices();
}

static void testAQueuedTickIsFedAsAReplayedOneIs() {
    // 130 ticks of a recorded run, handed to a plain session through a queue instead of through the file: the world must land where the replay of the file lands, with
    // no hash compared and nothing about a recording in the session.
    const Recorded run = recordASession("provider_queue", 130);
    restDevices();
    SessionWorld world;
    RecordingSession session;
    CHECK(session.SetUp(world.registry, {"", ""}, kSessionScene));
    auto queue = std::make_unique<QueuedInputProvider>();
    QueuedInputProvider* const raw = queue.get();
    CHECK(session.SetInputProvider(std::move(queue)));
    for (uint64_t tick = 0; tick < run.file.ticks.size(); ++tick) CHECK_MSG(raw->Push(tick, run.file.ticks[static_cast<size_t>(tick)]), "a tick is queued");
    CHECK_EQ(raw->Queued(), size_t{130});
    bool every = true;
    for (uint64_t tick = 0; tick < 130; ++tick) every = every && world.tick(session, false);
    CHECK_MSG(every, "every queued tick runs");
    CHECK_EQ(raw->Handed(), uint64_t{130});
    CHECK_EQ(raw->Queued(), size_t{0});
    CHECK_MSG(StateHash::Compute(world.registry) == run.finalHash, "and the world lands where the recorded run did, from the queue alone");
    CHECK_MSG(!Input::ReplayingTick(), "and the devices are the devices again once the tick has ended");
    // THE CONTROL: the same ticks with one input changed land elsewhere, so the landing above is the queue's doing.
    SessionWorld other;
    RecordingSession otherSession;
    CHECK(otherSession.SetUp(other.registry, {"", ""}, kSessionScene));
    auto otherQueue = std::make_unique<QueuedInputProvider>();
    QueuedInputProvider* const otherRaw = otherQueue.get();
    CHECK(otherSession.SetInputProvider(std::move(otherQueue)));
    for (uint64_t tick = 0; tick < 130; ++tick) {
        Input::TickInput input = run.file.ticks[static_cast<size_t>(tick)];
        if (tick == 77) input = moveTick(axisIn(input, "MoveX") + 1.0f);
        CHECK(otherRaw->Push(tick, input));
    }
    for (uint64_t tick = 0; tick < 130; ++tick) other.tick(otherSession, false);
    CHECK_MSG(StateHash::Compute(other.registry) != run.finalHash, "one input changed in the queue is another run");
    restDevices();
}

static void testAMissingQueuedTickIsRefusedAndTheWorldDoesNotAdvance() {
    restDevices();
    SessionWorld world;
    RecordingSession session;
    CHECK(session.SetUp(world.registry, {"", ""}, kSessionScene));
    auto queue = std::make_unique<QueuedInputProvider>();
    QueuedInputProvider* const raw = queue.get();
    CHECK(session.SetInputProvider(std::move(queue)));
    CHECK(raw->Push(0, moveTick(1.0f)));
    CHECK(raw->Push(2, moveTick(1.0f)));   // tick 1 has not arrived
    CHECK_MSG(world.tick(session, false), "tick 0 runs");
    const uint64_t hashAfterZero = StateHash::Compute(world.registry);
    CHECK_MSG(!world.tick(session, false), "tick 1 is not there, so the tick is refused ...");
    CHECK_EQ(world.clockTick(), uint64_t{1});
    CHECK_MSG(StateHash::Compute(world.registry) == hashAfterZero && !Input::ReplayingTick(), "... the world did not move and no replayed tick is left standing");
    CHECK_EQ(raw->Missed(), uint64_t{1});
    CHECK_MSG(!world.tick(session, false) && raw->Missed() == 2, "and it is asked again, and refused again, until it arrives");
    CHECK(raw->Push(1, moveTick(1.0f)));
    CHECK_MSG(world.tick(session, false) && world.tick(session, false), "tick 1 arrives late: it runs, and tick 2 after it");
    CHECK_MSG(!world.tick(session, false), "and then there is no tick 3");
    restDevices();
}

// A provider that hands the tick its input can be recorded (SetRecordableInputProvider): what is written is what it fed, so a name nothing binds here (a network's "P0")
// is in the file, a tick it refused is not, and the checkpoint of a refused tick is the one of the attempt that ran. The replay needs no provider.
static void testARecordingOfAQueuedRunIsWhatTheQueueFed() {
    restDevices();
    const auto step = [](SessionWorld& world, RecordingSession& session) {
        auto& clock = world.registry.ctx().get<SimulationClock>();
        if (!session.Step(world.registry, clock.runTick)) return false;
        world.registry.get<TransformComponent>(world.body).position.x += Input::GetAxis("P0") * 0.1f + 0.01f;
        world.registry.get<TransformComponent>(world.body).position.y += Input::GetAxis("P1");
        ++clock.tick;
        ++clock.runTick;
        Input::EndReplayedTick();
        return true;
    };
    const auto at = [](uint64_t tick) {
        Input::TickInput input;
        input.axes.emplace_back("P0", static_cast<float>(static_cast<int>(tick % 7) - 3) / 4.0f);
        // A name that stops being in the tick: it reads 0 from then on, live, and has to in the replay.
        if (tick < 3) input.axes.emplace_back("P1", 0.5f);
        return input;
    };

    const fs::path file = sessionFile("queued_recorded");
    uint64_t finalHash = 0;
    {
        SessionWorld world;
        RecordingSession session;
        CHECK(session.SetUp(world.registry, {"", file.string()}, kSessionScene));
        CHECK_MSG(!session.SetRecordableInputProvider(nullptr), "no provider is refused");
        CHECK_MSG(!session.SetRecordableInputProvider(std::make_unique<LiveInputProvider>()), "a provider that hands nothing of its own cannot be recorded");
        CHECK(kindIs(session, "recording"));
        auto queue = std::make_unique<QueuedInputProvider>();
        QueuedInputProvider* const raw = queue.get();
        CHECK_MSG(session.SetRecordableInputProvider(std::move(queue)), "a recording takes a queue this way");
        CHECK_MSG(session.Recording() && kindIs(session, "recording queued"), std::string(session.InputKind()));
        uint64_t refusals = 0;
        for (uint64_t tick = 0; tick < 130; ++tick) {
            // Every 20th tick is late: it is asked for twice before it arrives, ticks 0, 60 and 120 among them (the checkpoints' ticks).
            if (tick % 20 == 0) {
                for (int i = 0; i < 2; ++i) refusals += step(world, session) ? 0 : 1;
                CHECK_EQ(session.RecordingTickCount(), static_cast<size_t>(tick));
            }
            CHECK(raw->Push(tick, at(tick)));
            CHECK(step(world, session));
        }
        CHECK_EQ(refusals, uint64_t{14});
        CHECK(!step(world, session));   // the run ends waiting for tick 130
        finalHash = StateHash::Compute(world.registry);
        std::ostringstream said;
        CHECK(session.Finish(world.registry, file.string(), said));
    }
    const InputRecording read = InputRecording::Load(file.string());
    CHECK_MSG(read.ok, "it reads back: " + read.error);
    CHECK_EQ(read.ticks.size(), size_t{130});
    CHECK_EQ(read.checkpoints.size(), size_t{4});
    if (read.checkpoints.size() == 4) CHECK(read.checkpoints[3].tick == 130 && read.checkpoints[3].hash == finalHash);
    if (read.ticks.size() == 130) {
        CHECK_NEAR(axisIn(read.ticks[5], "P0"), 0.5f);
        CHECK_NEAR(axisIn(read.ticks[2], "P1"), 0.5f);
        CHECK_NEAR(axisIn(read.ticks[5], "P1"), 0.0f);
    }

    ReplayRig rig(read, "queued_replay");
    CHECK_MSG(!rig.session.SetRecordableInputProvider(std::make_unique<QueuedInputProvider>()), "a replay feeds the file and nothing else");
    uint64_t ran = 0;
    while (ran < 130 && step(rig.world, rig.session)) ++ran;
    CHECK_EQ(ran, uint64_t{130});
    std::ostringstream verdict;
    CHECK(rig.session.Finish(rig.world.registry, "", verdict));
    CHECK_MSG(!rig.session.Diverged() && StateHash::Compute(rig.world.registry) == finalHash, "the replay of the file is the run the queue fed: " + verdict.str());

    {   // a plain run takes it as SetInputProvider would
        SessionWorld world;
        RecordingSession session;
        CHECK(session.SetUp(world.registry, {"", ""}, kSessionScene));
        CHECK(session.SetRecordableInputProvider(std::make_unique<QueuedInputProvider>()));
        CHECK_MSG(kindIs(session, "queued"), std::string(session.InputKind()));
    }
    {   // the devices' ticks first (a lobby), then the queue's: what was held on the devices is not carried into the ticks that do not name it
        restDevices();
        SessionWorld world;
        RecordingSession session;
        const fs::path mixed = sessionFile("queued_after_live");
        CHECK(session.SetUp(world.registry, {"", mixed.string()}, kSessionScene));
        for (int i = 0; i < 3; ++i) CHECK(world.tick(session, true));   // D is held: MoveX is 1
        auto queue = std::make_unique<QueuedInputProvider>();
        QueuedInputProvider* const raw = queue.get();
        CHECK(session.SetRecordableInputProvider(std::move(queue)));
        for (uint64_t tick = 3; tick < 10; ++tick) {
            CHECK(raw->Push(tick, at(tick)));
            CHECK(world.tick(session, false));
        }
        const uint64_t end = StateHash::Compute(world.registry);
        std::ostringstream said;
        CHECK(session.Finish(world.registry, mixed.string(), said));
        const InputRecording both = InputRecording::Load(mixed.string());
        CHECK_MSG(both.ok && both.ticks.size() == 10, "it reads back: " + both.error);
        if (both.ticks.size() == 10) CHECK_NEAR(axisIn(both.ticks[4], "MoveX"), 0.0f);
        ReplayRig again(both, "queued_after_live_replay");
        CHECK_EQ(again.runTo(10), uint64_t{10});
        std::ostringstream verdictBoth;
        CHECK(again.session.Finish(again.world.registry, "", verdictBoth));
        CHECK_MSG(!again.session.Diverged() && StateHash::Compute(again.world.registry) == end, verdictBoth.str());
    }
    {   // the widget budget counts a tick once, however often it was refused first
        restDevices();
        SessionWorld world;
        world.registry.emplace<UISliderComponent>(world.registry.create());
        RecordingSession session;
        session.SetRecordLimit(0, 5);
        CHECK(session.SetUp(world.registry, {"", sessionFile("queued_widgets").string()}, kSessionScene));
        auto queue = std::make_unique<QueuedInputProvider>();
        QueuedInputProvider* const raw = queue.get();
        CHECK(session.SetRecordableInputProvider(std::move(queue)));
        for (int i = 0; i < 50; ++i) CHECK(!step(world, session));
        for (uint64_t tick = 0; tick < 5; ++tick) {
            CHECK(raw->Push(tick, at(tick)));
            CHECK(step(world, session));
        }
        CHECK_EQ(session.RecordingTickCount(), size_t{5});
        CHECK(!session.RecordingClosed());
        CHECK(raw->Push(5, at(5)));
        CHECK(step(world, session));
        CHECK_MSG(session.RecordingClosed() && session.RecordingTickCount() == 5 && kindIs(session, "queued"), "the sixth does not fit");
    }
    {   // a recording that reaches its limit stops writing and the queue goes on feeding the run
        SessionWorld world;
        RecordingSession session;
        session.SetRecordLimit(10);
        CHECK(session.SetUp(world.registry, {"", sessionFile("queued_limited").string()}, kSessionScene));
        auto queue = std::make_unique<QueuedInputProvider>();
        QueuedInputProvider* const raw = queue.get();
        CHECK(session.SetRecordableInputProvider(std::move(queue)));
        for (uint64_t tick = 0; tick < 20; ++tick) {
            CHECK(raw->Push(tick, at(tick)));
            CHECK(step(world, session));
        }
        CHECK_EQ(session.RecordingTickCount(), size_t{10});
        CHECK_MSG(session.RecordingClosed() && kindIs(session, "queued") && raw->Handed() == 20, "the run is still the queue's");
    }
    restDevices();
}

static void testTheQueueIsFirstWinsAndBoundedAndNeverTakesATickThatHasRun() {
    restDevices();
    QueuedInputProvider queue;
    entt::registry registry;
    CHECK(queue.Push(5, moveTick(0.5f)));
    CHECK_MSG(!queue.Push(5, moveTick(-1.0f)), "a tick already queued is refused: the first one wins");
    CHECK_EQ(queue.Refused(), uint64_t{1});
    CHECK(queue.BeginTick(registry, 5));
    CHECK_MSG(Input::ReplayingTick() && Input::GetAxis("MoveX") == 0.5f, "and what was handed is the first one's");
    Input::EndReplayedTick();
    CHECK_MSG(!queue.Push(5, moveTick(0.5f)) && !queue.Push(4, moveTick(0.5f)), "a tick that has run, and any before it, is never queued again");
    CHECK_EQ(queue.Refused(), uint64_t{3});
    CHECK_MSG(queue.Push(6, moveTick(0.5f)), "the next one is");
    CHECK_MSG(!queue.BeginTick(registry, 7) && queue.Missed() == 1, "a tick nobody queued is a miss");
    CHECK_MSG(!Input::ReplayingTick(), "and a miss starts no replayed tick");
    // The run is at tick 7, so tick 6 can never be handed: the miss dropped it, and what is ahead of the run stays.
    CHECK_MSG(queue.Queued() == 0 && !queue.Push(6, moveTick(0.5f)), "and a tick behind the run is dropped by the ask, and is not taken again");
    CHECK(queue.Push(8, moveTick(0.25f)));
    CHECK(queue.Push(7, moveTick(0.25f)));
    CHECK_MSG(queue.BeginTick(registry, 7) && queue.BeginTick(registry, 8), "the tick the run is at is taken when it arrives, and the one after it when asked for");
    Input::EndReplayedTick();
    CHECK_MSG(!queue.Push(7, moveTick(0.25f)), "and then the ones behind it are over");

    // Bounded: a flood costs a counter and not memory.
    QueuedInputProvider full;
    size_t taken = 0;
    for (uint64_t tick = 0; tick < QueuedInputProvider::kMaxQueued + 10; ++tick) taken += full.Push(tick, moveTick(0.0f)) ? 1 : 0;
    CHECK_EQ(taken, QueuedInputProvider::kMaxQueued);
    CHECK_EQ(full.Queued(), QueuedInputProvider::kMaxQueued);
    CHECK_EQ(full.Refused(), uint64_t{10});

    // The last tick there is: the floor stops there and does not wrap round to 0, which would let every tick that has run be queued again. (The run gets there by being asked for it: a
    // queue that has been asked for nothing is at tick 0, and a tick that far ahead is not taken, see the window below.)
    QueuedInputProvider last;
    CHECK_MSG(!last.BeginTick(registry, UINT64_MAX), "the last tick is asked for before it has arrived");
    CHECK(last.Push(UINT64_MAX, moveTick(0.5f)));
    CHECK_MSG(last.BeginTick(registry, UINT64_MAX), "the last tick is handed");
    Input::EndReplayedTick();
    CHECK_MSG(!last.Push(5, moveTick(0.5f)) && !last.Push(UINT64_MAX - 1, moveTick(0.5f)), "and after it nothing below it is queued again");
    CHECK_MSG(!last.Push(UINT64_MAX, moveTick(0.5f)), "nor is it");
    CHECK_EQ(last.Refused(), uint64_t{3});
    restDevices();
}

static void testTheQueueTakesTheTickTheRunWaitsForWhateverElseIsQueued() {
    // S26 review. The bound used to be a COUNT: 1,024 queued ticks and nothing more was taken, and entries are only dropped when a tick is handed. So 1,024 ticks from far ahead of the run
    // (a peer's flood, or one lying about its tick) left no room for the tick the run was waiting for, and the run waited for ever on a tick it could not be given. The bound is a
    // WINDOW now: a tick is taken from the one the run is at up to kMaxQueued ahead of it, whatever is queued, so the tick that is waited for is always taken.
    restDevices();
    entt::registry registry;
    constexpr uint64_t kWindow = QueuedInputProvider::kMaxQueued;
    {   // far ahead of the run: refused at the door, counted, and nothing is held
        QueuedInputProvider queue;
        size_t taken = 0;
        for (uint64_t i = 0; i < kWindow + 10; ++i) taken += queue.Push(1000000 + i, moveTick(0.0f)) ? 1 : 0;
        CHECK_MSG(taken == 0 && queue.Queued() == 0, "a tick far past the window is refused, and nothing is held");
        CHECK_EQ(queue.Refused(), kWindow + 10);
        size_t needed = 0;
        for (uint64_t tick = 0; tick < 10; ++tick) needed += queue.Push(tick, moveTick(0.25f)) ? 1 : 0;
        CHECK_MSG(needed == 10, "and the ticks the run needs are taken after such a flood");
        CHECK_MSG(queue.BeginTick(registry, 0), "and the run is handed the first");
        Input::EndReplayedTick();
    }
    {   // the whole window full of ticks AHEAD of the one the run waits for, which arrives last
        QueuedInputProvider queue;
        size_t ahead = 0;
        for (uint64_t tick = 1; tick < kWindow; ++tick) ahead += queue.Push(tick, moveTick(0.5f)) ? 1 : 0;
        CHECK_MSG(ahead == kWindow - 1, "every tick of the window but the first is taken");
        CHECK_MSG(!queue.Push(kWindow, moveTick(0.5f)), "the first tick past the window is refused");
        CHECK_MSG(queue.Push(0, moveTick(0.25f)), "and the tick the run waits for is taken with kMaxQueued - 1 ticks behind it in the queue");
        CHECK_EQ(queue.Queued(), size_t{kWindow});
        CHECK_MSG(!queue.Push(0, moveTick(-1.0f)) && queue.Refused() == 2, "(and a repeat of it is refused as any repeat is)");
        CHECK_MSG(queue.BeginTick(registry, 0), "it is handed");
        Input::EndReplayedTick();
        CHECK_MSG(queue.Push(kWindow, moveTick(0.5f)), "and the window moved up by one: the tick that was refused is taken now");
    }
    {   // a queue is asked for the run's tick, not for tick 0: what is behind the run is dropped and the window follows it, so a provider put in mid-run is not stuck below it
        QueuedInputProvider queue;
        CHECK(queue.Push(5, moveTick(0.5f)));
        CHECK(queue.Push(7, moveTick(0.5f)));
        CHECK_MSG(!queue.BeginTick(registry, 6) && queue.Queued() == 1, "a miss at tick 6 drops tick 5, which can no longer be handed");
        CHECK_MSG(!queue.Push(5, moveTick(0.5f)) && queue.Push(6, moveTick(0.5f)), "tick 5 is not taken again and tick 6, the one the run is at, is");
        // The window only moves up: a run never asks for an earlier tick than it has, but the class does not rely on it (the mutation pass: a start that could move back reopened a tick that had run).
        CHECK_MSG(queue.BeginTick(registry, 6) && queue.BeginTick(registry, 7), "the run is handed 6 and 7");
        Input::EndReplayedTick();
        CHECK_MSG(!queue.BeginTick(registry, 2) && !queue.Push(5, moveTick(0.5f)) && !queue.Push(7, moveTick(0.5f)), "an ask for an earlier tick moves the window nowhere: what has run is not taken again");
        QueuedInputProvider late;
        CHECK_MSG(!late.BeginTick(registry, 2000) && late.Missed() == 1, "a run that is already at tick 2000 asks for it");
        CHECK_MSG(!late.Push(1999, moveTick(0.5f)), "a tick behind it is not taken");
        CHECK_MSG(late.Push(2000, moveTick(0.5f)) && late.Push(2000 + kWindow - 1, moveTick(0.5f)) && !late.Push(2000 + kWindow, moveTick(0.5f)),
                  "the window starts at the run's tick: its first and its last tick are taken and the one past it is not");
        CHECK_MSG(late.BeginTick(registry, 2000), "and the run is handed its tick");
        Input::EndReplayedTick();
    }
    restDevices();
}

static void testTheReplayingProviderFeedsTheTickTheFileHoldsAndNoOther() {
    const Recorded run = recordASession("provider_replaying", 6);
    restDevices();
    entt::registry registry;
    ReplayingInputProvider provider(run.file);
    CHECK_MSG(std::string(provider.Kind()) == "replaying", "it says what it is");
    CHECK_MSG(!provider.BeginTick(registry, run.file.ticks.size()) && !Input::ReplayingTick(), "the tick one past the file is refused and starts nothing");
    CHECK_MSG(!provider.BeginTick(registry, 1000000), "and so is one far past it");
    for (uint64_t tick = 0; tick < run.file.ticks.size(); ++tick) {
        CHECK_MSG(provider.BeginTick(registry, tick) && Input::ReplayingTick(), "a tick the file holds is fed");
        CHECK_MSG(bitsOf(Input::GetAxis("MoveX")) == bitsOf(axisIn(run.file.ticks[static_cast<size_t>(tick)], "MoveX")), "with the axis it was recorded with");
        Input::EndReplayedTick();
    }
    restDevices();
}

static void testTheRecordingProviderWritesDownWhatTheTickWasHanded() {
    restDevices();
    InputRecording recording;
    RecordingInputProvider provider(recording);
    entt::registry registry;
    CHECK_MSG(std::string(provider.Kind()) == "recording", "it says what it is");
    for (int tick = 0; tick < 3; ++tick) {
        RawInputState state{};
        state.keys[Key::D] = tick != 1;
        Input::Update(state);
        Input::BeginTickInput();
        CHECK(provider.BeginTick(registry, static_cast<uint64_t>(tick)));
    }
    CHECK_EQ(recording.ticks.size(), size_t{3});
    if (recording.ticks.size() == 3) {
        CHECK_NEAR(axisIn(recording.ticks[0], "MoveX"), 1.0f);
        CHECK_NEAR(axisIn(recording.ticks[1], "MoveX"), 0.0f);
        CHECK_NEAR(axisIn(recording.ticks[2], "MoveX"), 1.0f);
    }
    CHECK_MSG(!Input::ReplayingTick(), "and it feeds nothing");
    restDevices();
}

static void testALiveProviderHandsNothingAndTheDevicesStand() {
    restDevices();
    LiveInputProvider provider;
    entt::registry registry;
    RawInputState state{};
    state.keys[Key::D] = true;
    Input::Update(state);
    Input::BeginTickInput();
    CHECK_MSG(provider.BeginTick(registry, 0) && !Input::ReplayingTick(), "a live tick is accepted and replays nothing");
    CHECK_NEAR(Input::GetAxis("MoveX"), 1.0f);
    CHECK_MSG(std::string(provider.Kind()) == "live", "it says what it is");
    restDevices();
}

static void runTests() {
    const ::test::OwnTempFolder ownTemp("replay");
    testARunWithNoPadWritesNoPadsSegmentAndStaysVersionTwo();
    testThePadMaskIsALevelAndComesBackExactly();
    testACorruptPadsSegmentIsRefusedWithItsLine();
    testACaptureCarriesThePadsAndAReplayedTickReadsThemBack();
    testATickCanCarryPadsAndWidgetValuesAndASeedAtOnce();   // Wave 2 merge
    testARecordingSessionStepsAndStopsWhereTheAppDid();
    testARecordingStopsAtItsLimitAndTheRunGoesOn();
    testASessionThatTurnsNavigationOnMidRecordingReplaysInAProcessThatNeverDid();
    testReplayExhaustedIsTheOneRuleTheEndOfAReplayIsDecidedBy();
    testAMidRunCheckpointIsComparedBeforeItsTick();
    testOnlyTheFirstDivergenceIsKept();
    testFinishComparesTheFinalCheckpointAtTheClocksTick();
    testASeedClaimWritesTheSeedLineAndVersionThree();
    testAnUnreadableReplayIsLoggedAndTheRunGoesOn();
    testAReplayWithNoTicksAndARecordingThatCannotBeSavedAreSaidAloud();
    testNoteStalledSetsBothFieldsAndFinishPrintsTheStallLine();
    testASessionCarriesTheClicksAndTheViewportOfATick();
    testAClickRecordedWithTheHudShownOrHiddenReplaysAsRecorded();
    testASessionCarriesTheWidgetValuesOfATickAndAReplayIgnoresTheMouse();
    testAReplayRecordedAgainstAnotherSceneWarnsAndStillReplays();
    testARecordedTickCarriesTheTicksOwnMouseDelta();
    testATickCountIsNotAnAllocationRequest();
    testACountTooBigForTheParserIsNotSilentlyWrapped();

    // S14, stage 3: widget values in the file.
    testWidgetValuesAreLevelsWithEdgesAndTheFileIsVersionThree();
    testARecordingWithNoWidgetValueIsTheVersionTwoFileItAlwaysWas();
    testTheWriterDoesNotDependOnTheOrderTheListCameIn();
    testAWidgetKeyIsAnIdOrAFlaggedIndexAndKeepsAll64Bits();
    testAHandWrittenWidgetFileParses();
    testAWidgetSegmentInAnOlderFileIsRefusedWithItsLine();
    testACorruptWidgetSegmentIsRefusedRatherThanGuessedAt();
    testAFileThatCarriesMoreWidgetLevelsThanTheBudgetIsRefusedBeforeItIsBuilt();
    testTheLinesBeforeTheBudgetIsCheckedHoldNoMoreThanTheFileSaid();
    testTheWheelIsWrittenAsAnEdgeAndReadBackBitForBit();
    testAReplayedTickAnswersTheWheel();
    testACaptureCarriesTheWheel();
    testAVersionOneRecordingStillReads();
    testASeedLineRoundTripsAndOnlyThenIsTheFileVersionThree();
    testVersionThreeIsReadFourIsRefusedAndASeedNeedsVersionThree();
    testAReplayCarriesTheSeedThatMadeItsRandomness();
    testARecordingKeepsTheSeedAGameClaimedNotTheRootItDerivedFromIt();
    testAClickRecordedInAChurnedRegistryReplaysOnTheSameButtonInAFreshOne();
    testReplayFormat3AndAVersion2FileStillLoads();
    testAnEmptyRunSurvivesTheRoundTrip();
    testEveryTickComesBackExactlyAsItWentIn();
    testALevelCarriesAndAnEdgeDoesNot();
    testHoldingAKeyForThreeSecondsIsTwoLines();
    testFloatsComeBackToTheBit();
    testANegativeZeroStaysNegative();
    testAnActionNameWithASpaceIsFine();
    testCheckpointsSurviveAndStayInOrder();
    testACaptureSaysWhatTheDevicesWereDoing();
    testACapturedTickReplaysAsItself();
    testAPointerThatStopsMovingStaysWhereItIs();
    testAPointerAtTheOriginCostsNothing();
    testATouchSurvivesTheFileWithEveryFieldIntact();
    testACorruptTouchIsRejectedRatherThanGuessedAt();
    testAReplayedTickAnswersThePointerQueriesTheGameCalls();
    testACaptureCarriesThePointerAndTheTouches();
    testTheRectangleThePictureWasDrawnIntoSurvivesTheFile();
    testAViewportThatGoesAwayIsNotAViewportOfNoSize();
    testASessionWithNoViewportWritesNoViewport();
    testACorruptViewportIsRejected();
    testApplyingARecordedViewportPutsItWhereALayerLooks();
    testTheRunCanBeAskedWhatATickShouldHaveHashedTo();
    testATruncatedFileIsRejected();
    testGarbageIsRejectedRatherThanGuessedAt();
    testAParseErrorNamesTheFileAndTheLine();
    testAHandWrittenFileParses();
    testAFileWrittenOnTheOtherPlatformStillReads();
    testARecordedRunReproducesThroughTheFile();
    testChangingOneTicksInputChangesWhereTheRunEnds();
    testAnEdgeHeldForOneTickTooLongIsADifferentRun();
    testTheDevicesComeBackWhenTheTickEnds();
    testSaveAndLoadRoundTripThroughAFile();
    testLoadingAFileThatIsNotThereSaysSo();

    // S19, step 2: a recording that crosses a scene load.
    testASceneLoadLineRoundTripsAndOnlyThenIsTheFileVersionThree();
    testARecordingThatCrossesALoadIsKeyedByTheRunTickAndReplaysThroughIt();
    testAReplayDivergesAtTheLoadWhenTheRunLoadsOtherwiseThanTheFileSays();
    testALoadThatIsDueAtATickIsNoticedAtThatTickAndNotATickLater();
    testALoadThatDoesNotMatchTheFilesIsFoundAtOnceAndSaysNothingMoreAboutItsPath();
    testALoadTheRunMadeAfterTheTickTheFileListsItIsAFindingEvenWithoutAStepBetween();
    testALoadListedAtTheTickTheRunEndsOnThatTheRunNeverMadeIsFoundWhenTheReplayEnds();

    // X4, step 1: an additive load and an unload in a recording.
    testAnAdditiveLoadLineAndAnUnloadLineRoundTripAndOnlyThenIsTheFileVersionThree();
    testARecordingThatOpenedAndClosedAnAdditiveSceneReplaysThroughBothAndSaysWhereItDoesNot();
    testARunThatMadeNoAdditiveLoadIsTheRecordingItWasBeforeAndAReplayOfItIgnoresTheNewCalls();

    // S24, step 5: a navigation grid in the oracle, through a recording.
    testAGridInTheOracleIsHeldByARecordingAndAWallElsewhereIsFoundAtTheNextCheckpoint();

    // S26, step 1: who hands a tick its input.
    testTheSessionMakesTheProviderItsKindOfRunNeeds();
    testAProviderCanOnlyBeInstalledOnAPlainSession();
    testAQueuedTickIsFedAsAReplayedOneIs();
    testARecordingOfAQueuedRunIsWhatTheQueueFed();
    testAMissingQueuedTickIsRefusedAndTheWorldDoesNotAdvance();
    testTheQueueIsFirstWinsAndBoundedAndNeverTakesATickThatHasRun();
    testTheQueueTakesTheTickTheRunWaitsForWhateverElseIsQueued();
    testTheReplayingProviderFeedsTheTickTheFileHoldsAndNoOther();
    testTheRecordingProviderWritesDownWhatTheTickWasHanded();
    testALiveProviderHandsNothingAndTheDevicesStand();
}

// The floor is the count: it was 242, and a whole session case could fall out of runTests() with the suite still green. Raised in step with the cases, never lowered.
// S19, step 2: the three cases of a recording that crosses a scene load (the `load` line's grammar and refusals, a recorded and replayed crossing with its corrupted-checkpoint
// controls, and the replay that diverges at the load) make it 2153: the recordings step a hundred ticks each and check every one, which is most of the difference. Nothing in the suite depends on the machine.
// S19, step 6: the mutation pass's three cases (a load noticed at the tick it is due and not a tick later, a load made after the tick the file lists it with no step between, and a load
// listed at the run's last tick that the run never made) record three more runs of a hundred ticks and make it 2503 (GCC 13.3, Release); the statement sweep's case (a load that does not match the file's,
// found at once and said nothing more about) makes it 2638.
// S19 review pass: a load line whose path is only spaces is refused (three lines) and the writer says a path that has a line break, a blank or none as one that reads back (an awkward-path round trip): 2647. Nothing in the suite depends on the machine.
// X4, step 1: the three cases of an additive load and an unload in a recording (the lines' grammar and refusals; a run that opened and closed scenes beside its own, replayed, with its corrupted
// checkpoints and the six ways a replay can make another run of it; and a run that made none, which is the file it always was) make it 3098 (GCC 13.3, Release). Nothing in the suite depends on the machine.
// S24, step 5: the navigation grid in a recording (one case: the same wall reproduces, another wall is found at tick 60, a wall written a tick late reproduces and one written after tick 60 is found,
// and with no contributor another wall is invisible) is the last case, and it records two runs of 130 ticks and checks every one: 3098 and 292 more make 3390 (GCC 13.3, Release). Nothing in the case depends on the machine.
// S26, step 1: the eight cases of the input provider (the kind a session makes, the install rules, a queue that is fed like a replay and refuses a missing, repeated or late tick,
// the replaying and recording providers by themselves, the live one) make it 3604 (GCC 13.3, Release); the mutation pass's last-tick check in the queue's case and the sweep's session that is handed both paths make it 3612.
// Nothing in the suite depends on the machine.
// S26's review pass: the queue's window (a tick far past the run is refused and the tick the run waits for is always taken, the window follows the run) and a provider that is handed
// before SetUp is not replaced by a recording or a replay: 3641 (GCC 13.3, Release); the mutation pass's check that the window only moves up makes it 3643. Nothing in the suite depends on the machine.
// Wave 5 integration: the two lanes' counts add (3098 + 292 from S24 + 545 from S26 = 3935, measured on the merged tree).
// The recorder's limit (--record-limit and the reader's own limits, one case) brings the count to 4079 (GCC 13.3, Release).
// The recording of a run a queue feeds (RecordedInputProvider) brings it to 4509 (GCC 13.3, Release).
TEST_MAIN("test_replay", 4509)

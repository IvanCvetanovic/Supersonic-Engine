#pragma once

#include <cstdint>
#include <functional>
#include <iosfwd>
#include <string>

namespace Supersonic {

struct GameManifest;
struct LaunchOptions;
class SimulationHost;

// THE HEADLESS RUN (HU17, C6): `--headless`, `SupersonicHeadless`, and what a game's own main calls.
//
// A SupersonicApp builds a window and a device before it can run a tick, so no program that names one runs on a machine with neither.
// RunHeadless is the same simulation without them: it builds a SimulationHost (core/SimulationHost.hpp), runs frames of virtual time
// through SimulationDriver::RunFrame, and ends in ONE verdict line and an exit status a script can act on. Both mains call it
// (src/main.cpp for `SupersonicEngine --headless`, which still NEEDS the Vulkan loader before main runs, and src/headless_main.cpp for
// SupersonicHeadless, which links none), and a game's own main can, with a function that pushes its layers.
//
// THE EXIT STATUS, whole:
//   0  it ran, and for a replay it reproduced. A replay cut short by `--frames` counts (a prefix is a bisection tool, and every checkpoint
//      inside it was compared); the unrun ticks are said on stderr.
//   1  it ran and did not pass: a replay that diverged, stalled, or ended SHORT, and an end by `Application::QuitRequested()` (a layer's or
//      game's own quit, not the stall guard) before the frames asked for or before the recording's last tick. Nobody watches a headless
//      run, so a third of a replay must not read as a pass. LaunchOptions::ReplayFailure is NOT extended for it: a person closing the
//      window of a windowed replay still exits 0, as today.
//   2  it never ran or died: a refusal after parsing (the host's constructor throws HeadlessRefusal: no scene, a scene that did not load, Play
//      that failed, a replay that is missing or empty, a recording that cannot be written, a script nobody registered), an exception from the
//      constructor, a layer's OnAttach or a tick (`[Headless] fatal: <what>`), a window that is the platform's (!SUPERSONIC_WINDOW_GLFW),
//      and, from the mains, a command line the parser refused when `--headless` is among its arguments (LaunchOptions::UsageErrorExit).
// The `[Headless]` result line is printed exactly when the run reached its end (exit 0 or 1), so a verifier that finds none knows it never ran,
// whatever the code says.

enum class HeadlessResult { Ok, Diverged, Stalled, Short };

// What a finished run knows about itself: the inputs of the verdict, so that the decision is a pure function a suite holds one fact at a time.
struct HeadlessFacts {
    bool replaying{false};          // a replay file was being played back
    bool diverged{false};           // RecordingSession::Diverged()
    bool stalled{false};            // RecordingSession::Stalled(): the stall guard stopped it (it also sets the quit latch)
    bool quit{false};               // Application::QuitRequested() when the loop ended
    bool framesGiven{false};        // --frames was given
    long long framesAsked{0};       // its count
    long long framesRun{0};         // the frames the loop ran
    uint64_t ticksReached{0};       // the clock's tick at the end
    uint64_t recordedTicks{0};      // the replay file's tick count (0 when nothing is replayed)
};

// diverged, then stalled (a divergence is said first when both are true, as LaunchOptions::ReplayFailure says it), then short, else ok.
// SHORT is: the quit latch was set by something that is not the stall guard, and either --frames was given and fewer frames ran, or it was
// not given and a replay had not reached its last recorded tick.
HeadlessResult HeadlessVerdict(const HeadlessFacts& facts);
const char* HeadlessResultName(HeadlessResult result);   // "ok", "diverged", "stalled", "short"
int HeadlessExitCode(HeadlessResult result);             // 0 for ok, 1 for the rest

// What a replay cut short by `--frames` says on stderr: empty unless a replay ran fewer ticks than it holds, then one line naming the tick it
// reached, how many recorded ticks that left unrun, and that this is the windowed rule (a prefix counts as a pass).
std::string HeadlessCutShortNote(const HeadlessFacts& facts);

// The grammar of the one result line, stdout, after the session's own verdict lines: `[Headless] scene=<path> step=<seconds> frames=<F>
// ticks=<T> recorded=<N or -> hash=<16 lowercase hex> result=<ok|diverged|stalled|short>`. `step` is the frame step in seconds with the nine
// significant digits a float needs to come back, in the C locale; `recorded` is the ticks the recording holds (a replay's file, or a
// recording's so far) or `-` for neither; the hash is StateHash::Compute after the last frame's last phase, in hex like the replay file's
// `checkpoint <tick> <hash>` lines.
struct HeadlessSummary {
    std::string scene;
    float step{0.0f};
    long long frames{0};
    uint64_t ticks{0};
    bool hasRecorded{false};
    uint64_t recorded{0};
    uint64_t hash{0};
    HeadlessResult result{HeadlessResult::Ok};
};
std::string FormatHeadlessLine(const HeadlessSummary& summary);

// A layer-pushing function a game hands RunHeadless: `[&](SimulationHost& host) { host.PushLayer(...); }`. Called once, after the host is
// built (its world started, the recording session set up) and before the first frame, as SupersonicApp::PushLayer is called after the
// constructor.
using HeadlessAttach = std::function<void(SimulationHost&)>;

// Where the run's two streams go: null is std::cout (the verdict lines and the result line) and std::cerr (the refusals, the notes and the
// fatal line). A suite passes its own to read them.
struct HeadlessStreams {
    std::ostream* out{nullptr};
    std::ostream* err{nullptr};
};

// THE VERB. Builds a SimulationHost for `options` (which `headless` need not be set in: the caller chose this function), runs it and returns
// the exit status above. `manifest` is a game's declared self, as SupersonicApp takes it (null: GameRuntime::Load()). It has a handler of
// its own (catches std::exception and anything else, prints `[Headless] fatal: <what>`, returns 2): it runs before main's `try`, so without
// one a throw would terminate the process. A layer's OnDetach is inside it too (SimulationHost::Detach, before the result line).
//
// IT RESETS NOTHING THE PROCESS OWNS, as the host's constructor resets nothing (core/SimulationHost.hpp). The quit latch (Application::QuitRequested), the Input statics (the live
// devices are left ignored and the window unfocused: IgnoreLiveDevices(true), SetWindowFocused(false)) and the script registry are the caller's, before and after. A latch left set
// by an earlier run (a layer that quit, the stall guard) therefore ends a second run at frame 0 as `short` (exit 1, said in a line), loudly and not silently; a caller that runs
// twice in one process (a game that records and then replays) calls Application::ClearQuitRequest() and Input::IgnoreLiveDevices(false) between the two.
int RunHeadless(const LaunchOptions& options, const GameManifest* manifest = nullptr, const HeadlessAttach& attach = {},
                const HeadlessStreams& streams = {});

} // namespace Supersonic

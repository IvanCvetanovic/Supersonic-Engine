#pragma once

// For uint32_t below. MSVC's <string> drags this in transitively and
// libstdc++'s does not, so leaving it out compiles here and fails under GCC -
// which is exactly what happened to GameRuntime.hpp in the same commit that
// added the window size, and was fixed in only one of the two headers.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/PresentChoice.hpp"
#include "core/ShadowSettings.hpp"

namespace Supersonic {

// Defined in core/Input.hpp. An enum class has a fixed underlying type, so naming it here is a complete type and this header
// does not have to include Input.hpp (and with it every consumer of LaunchOptions).
enum class CursorMode;

// What the engine was asked to do on the command line.
//
// main() took no arguments at all, which meant the engine could only be run by
// a human closing a window. Nothing could launch it for a fixed number of
// frames, so CI could prove the binary links and nothing more - and the
// validation layers, the whole reason the project asks for the SDK, could not
// run anywhere except on a developer's desktop.
struct LaunchOptions {
    // 0 runs until the window is closed, which is the interactive default.
    // Any positive value renders exactly that many frames and exits, which is
    // what makes a headless smoke test possible.
    int maxFrames = 0;

    // Empty means the manifest's startup scene, i.e. unchanged behaviour.
    std::string scenePath;

    // Empty means no capture. Written after the last frame, so it pairs with
    // --frames: the point is a picture CI can compare, not a live viewfinder.
    std::string screenshotPath;

    // --screenshot-every N: also write every Nth rendered frame, beside
    // screenshotPath and named by ScreenshotPathForFrame, and beside
    // screenshotUiPath when that is given. Zero means the flag was not given.
    //
    // It exists because a check of anything that MOVES - a walk cycle, a
    // flicker, a patrol - wants several frames of one run, and each extra
    // frame otherwise costs a whole process launch that loads everything
    // again to reach a frame the previous launch had already drawn.
    //
    // It rides on screenshotPath rather than taking a pattern of its own so
    // the last frame is still written exactly where it always was: a script
    // that compares that file keeps working with the flag added.
    int screenshotEvery = 0;

    // --screenshot-ui <path>: the frame as the window shows it, UI included.
    //
    // --screenshot reads the composited scene, before the ImGui pass draws
    // every UI component over it, so no label, panel or button has ever been
    // in one. This reads the SWAPCHAIN image back after that pass instead.
    // Written at the same moments --screenshot is - after the last frame of a
    // --frames run, and with --screenshot-every at every Nth frame, stamped
    // the same way - and either flag may be given without the other.
    //
    // The readback is recorded into the frame's own commands, since a
    // swapchain image cannot be read once it has been presented, so which
    // frames it takes is decided before each is drawn (ReadsBackSwapchain).
    std::string screenshotUiPath;

    // Feed the simulation a constant delta instead of the measured one.
    //
    // Zero means the real clock, which is the interactive default and what a
    // player must have - a game that ignores how long a frame took plays in
    // slow motion the moment it drops below its target rate.
    //
    // Non-zero makes a run REPRODUCIBLE. The simulation is already
    // deterministic given a tick count; what varies between two runs of the
    // same scene is how many ticks fit into a frame, because that comes from
    // how fast the machine drew the last one. Pinning the delta pins the tick
    // count, so N frames is always exactly the same N frames - which is what
    // lets a rendered image be compared against anything at all.
    float fixedDelta = 0.0f;

    // --window WxH. Zero means the flag was not given, and the manifest - or
    // failing that the engine's default - answers instead.
    //
    // It exists beside the manifest rather than instead of it because the two
    // serve different people. A game states its size once, in the folder it
    // ships as; a developer overrides it for one run, which is what makes a
    // measurement at another resolution repeatable rather than a source edit
    // somebody has to remember to revert.
    uint32_t windowWidth = 0;
    uint32_t windowHeight = 0;

    // --shadow-maps SUN[,LAMP] (HK5): the manifest's shadowMapResolution and lampShadowMapResolution for one run, 16 to 4096 texels a side. 0 is not given; a run that names only the
    // sun has every map at it.
    uint32_t shadowMapSun = 0;
    uint32_t shadowMapLamps = 0;

    // --shadow-casters POINTS[,SPOTS] (HK8): the manifest's shadowCasterBudget for one run, 0 to 4 point lamps and 0 to 4 spot lamps; one number is both kinds. Empty is not given.
    std::optional<ShadowCasterBudget> shadowCasters;

    // --fullscreen and --windowed: open covering the monitor, or in a window,
    // whatever the manifest says. Neither means the manifest answers.
    //
    // Two flags rather than one, because the run that most needs overriding is
    // the other direction: a headless capture of a game that ships fullscreen
    // wants a window, not the whole of the desk it is being run on. Refused
    // together, as --record and --replay are, rather than one quietly winning.
    bool fullscreen = false;
    bool windowed = false;

    // --hidden: the window is created invisible and is never shown, so it
    // never takes focus either. It reads no live input: the pointer position
    // and the pad, which the OS hands to an unfocused window too, are ignored
    // (Input::IgnoreLiveDevices), so a capture cannot follow the mouse of
    // whoever is at the desk. Everything else runs as it would in a window:
    // the swapchain presents, --frames counts, --screenshot writes.
    //
    // It cannot hide a console window. The executable is a console program,
    // and Windows opens one for it, shown and focused, before main runs when
    // the launcher has none to share; a hidden run is started from a console
    // or with CREATE_NO_WINDOW (AGENTS.md).
    //
    // It exists for the run nobody watches on a desk somebody is using. A
    // capture that opens a window steals the keyboard from whatever that
    // person was doing, and a game that ships fullscreen also switches the
    // monitor under them. Refused beside --fullscreen, since the two ask for
    // opposite things; the manifest's Fullscreen key and every request a game
    // makes of WindowControl are ignored, and the window keeps the size it was
    // created at, so the capture's size depends on the command line alone.
    bool hidden = false;

    // --no-audio: build the audio engine HEADLESS (AudioEngine, AudioEngineOptions::headless): a mixer with no device and no
    // thread, pumped by the frame's delta, so every voice call works and nothing is heard. A `--hidden` capture on a desk somebody
    // is using plays its sound aloud otherwise. It does not change what a run computes (audio is outside the state hash and the
    // replay format), and it is accepted beside `--headless`, which has no audio at all, where it changes nothing.
    bool noAudio = false;

    // --headless: run with no window, no device and no audio, in virtual time, through a SimulationHost (core/SimulationHost.hpp) and
    // not a SupersonicApp: `--frames <n>` frames of the scene, or the ticks of a `--replay`, then ONE verdict line (`[Headless] ...`,
    // core/HeadlessRun.hpp) and an exit status of 0 (it ran, and a replay reproduced), 1 (it ran and did not pass: a replay that diverged,
    // stalled or ended short) or 2 (it never ran or died). It implies --fixed-step 1/60 unless a step is given, in either order. It is
    // refused beside every flag that asks for a window, a device, a capture or the present path (Parse says which, naming both flags),
    // needs --frames or --replay (nobody is there to close a window), and --record needs --frames. `--window WxH` is accepted and is the
    // size of the virtual view a layer's ViewportInfo reports; `--import-assets` is not refused: main() runs it, on a line that parses,
    // before anything else and exits, as it does beside every flag it ignores (without --frames or --replay the line does not parse).
    //
    // A SupersonicApp REFUSES it (AppRefusal, below) by throwing from its constructor: a program that constructs one has a window.
    bool headless = false;

    // --vulkan-1-0: ask for a Vulkan 1.0 instance, as on a system whose loader
    // speaks only 1.0 (Android 8). For testing that path on a newer machine:
    // with the validation layers on, every call is then held to 1.0.
    bool vulkanOneZero = false;

    // --compact-scene: build the compact scene set (renderer/SceneLimits.hpp)
    // even on a GPU that covers the full one. For testing it; a lit surface or a
    // sky is then not drawn.
    bool compactScene = false;

    // --gpu-timers: write a timestamp between the passes of every frame and report the GPU time of each pass (a [Gpu] block at
    // the end of a --frames run, the perf readout and the perf log line, the editor's statistics panel). The same as setting
    // GameManifest::gpuTimers. Off, no query pool exists.
    bool gpuTimers = false;

    // --audio-stats: print what the audio engine did (an [Audio] block, core/AudioReadout.hpp) at the end of a --frames run. Off, a
    // run prints what it always did. Refused beside --headless, which has no audio.
    bool audioStats = false;

    // --report-resources: print what is resident and in what memory (a [Resources] block, core/ResourceControl.hpp) at each change of the loaded world and at
    // the end of a --frames run. Off, a run prints what it always did. Refused beside --headless, which holds nothing resident.
    bool reportResources = false;

    // --debug-labels: name every pass, image and buffer for a capture tool (RenderDoc, Nsight, AGI) with VK_EXT_debug_utils, asking the
    // instance for the extension if the loader offers it. The same as GameManifest::debugLabels. Off, the instance asks for
    // nothing the validation layers do not.
    bool debugLabels = false;

    // --debug-draw <colliders,joints,contacts,hitboxes|all>: draw the physics world over the picture (core/DebugDraw.hpp): the shape every
    // collider collides as, joint anchors and hinge limits, the last tick's contacts, and the hit zones bound to skeletons (HP7). A comma list of those four words, or
    // `all`; given more than once the lists add up. Each is a switch of DebugDrawSettings, which the app puts in the registry's
    // context from these and which the editor's View menu can change. A --frames run with any on prints a [DebugDraw] block.
    // Off, nothing is drawn, nothing is printed and no cost is paid.
    bool debugDrawColliders = false;
    bool debugDrawJoints = false;
    bool debugDrawContacts = false;
    bool debugDrawHitboxes = false;
    bool debugDrawAi = false;

    // --present <p>[,<q>]: the present mode to start with (auto, vsync, adaptive, uncapped; core/PresentChoice.hpp), and with a
    // second word the mode to switch to ONCE in the middle of the run, which is how a script exercises a swapchain rebuild
    // under the validation layers (needs --frames of at least 6, since the switch is made at the first frame at or after a
    // third of the run on which no capture is owed, and not on the half-way frame the deferred-destruction self-check
    // uses). `presentGiven` is false when the flag was not given, and the manifest's start value (Auto, today's rule) answers.
    // A command-line value is the START value and beats the manifest's; any later runtime call by a game wins over both.
    bool presentGiven = false;
    PresentPreference present = PresentPreference::Auto;
    bool presentSwitchGiven = false;
    PresentPreference presentSwitchTo = PresentPreference::Auto;

    // --max-fps <n>: a ceiling on the frames per second, 0 for none or 15 to 1000 (core/FramePacer.hpp says why 15). Given or
    // not: an explicit 0 turns a game's own limit off for the run. The ONLY limit that counts under --fixed-step.
    bool maxFpsGiven = false;
    uint32_t maxFps = 0;

    // --cursor-mode <normal|hidden|locked|confined>: the cursor mode the run STARTS asking for (Input::SetCursorMode). An initial
    // request and not a pin: it takes hold only while the window is focused and the host does not hold the pointer (the same two
    // vetoes as any request), and a game's or a script's later request wins over it - the sample MouseLookScript re-asks Locked
    // every frame and would override it. Named --cursor-mode and not --cursor because Penumbra's own developer flag --cursor x,y
    // already exists. Not given, nothing is asked: today's behaviour.
    bool cursorModeGiven = false;
    CursorMode cursorMode{};

    // --fonts <path>: the table of UI font faces this run loads (core/UIFonts.hpp), for one run: it wins over the game manifest's `Fonts` key and over
    // assets/fonts/fonts.json (GameRuntime::ResolveFontTable). Empty is not given. A headless run draws nothing, so it has no font to load and ignores it.
    std::string fontTable;

    // --language <tag|pseudo> (HU4): the language this run shows its strings in, over the system's and the player's saved choice; "pseudo" is pseudo-localised
    // English (core/Localisation.hpp). Empty is not given. A headless run accepts it and draws nothing.
    std::string language;
    // --check-strings <folder> (HU4): check the string tables of that folder against the scenes and prefabs under assets/ (core/StringCheck.hpp) and exit 0, 1 or
    // 2, with no window. Empty is not given.
    std::string checkStrings;
    // --ui-direction <ltr|rtl|language> (HU5): which way this run's HUD reads, over the manifest's "UIDirection".
    std::string uiDirection;

    // --user-data <dir>: where the player's files (settings, controls, saves) live for this run INSTEAD of the platform's folder, with the game's own folder name still
    // appended (platform/ExecutablePath.hpp, SetUserDataRoot). Made absolute against the working directory at the moment of parsing, which is before anything moves it.
    // For a test or a second profile; the environment variable SUPERSONIC_USER_DATA is the same setting without a flag. Empty is not given. A headless run accepts it.
    std::string userDataRoot;

    // Hands userDataRoot to SetUserDataRoot when one was given, and does nothing otherwise (it never clears what another caller set). Both mains, the SupersonicApp
    // constructor and RunHeadless call it, each idempotent; a game that resolves its own folder in main() before building the app calls it first.
    void ApplyUserDataRoot() const;

    // --log-level <spec>: which log lines are taken, for this run (Log::ParseLevelSpec: "warn", "info,Vulkan=trace"). The environment variable SUPERSONIC_LOG_LEVEL is the
    // same setting without a flag, and the flag wins over it. Empty is not given. A spec that does not parse is a usage error naming the flag; a headless run accepts it.
    std::string logLevel;

    // Applies SUPERSONIC_LOG_LEVEL and then logLevel over it to the log's levels, and does nothing when neither was given (it never undoes what another caller set).
    // A variable that does not parse logs one Warning and is ignored. Both mains, the SupersonicApp constructor and RunHeadless call it, each idempotent, so a game
    // with its own main gets the flag and the variable; a refused command line applies nothing.
    void ApplyLogLevels() const;

    // --fail-on-ensure: a --frames or headless run in which a SUPERSONIC_ENSURE failed (core/Assert.hpp) exits non-zero. Off, a failed ensure is logged and the run's
    // status is as before. src/main.cpp and RunHeadless read it.
    bool failOnEnsure = false;

    // Write every tick's input to this file, and a state hash every so often.
    //
    // Empty means record nothing, which is every ordinary run. A recording is
    // what turns "it went wrong on my machine" into a file somebody else can
    // run - see InputRecording for why it stores what the tick was handed
    // rather than what the devices did.
    std::string recordPath;

    // --record-limit <ticks>: the most ticks the recording keeps, 0 (the default) for no limit but the file's own (InputRecording::kMaxTicks, about nineteen hours at 60 Hz).
    // At the limit the recording is closed and the run goes on. Refused without --record.
    uint64_t recordLimit{0};

    // Feed a recorded run back in, and check it against the hashes it stored.
    //
    // Exclusive with recordPath, and the parser says so rather than picking
    // one: a run that is being fed its input and is also writing that input
    // down would produce a file that agrees with itself by construction, which
    // is a test that passes without checking anything.
    std::string replayPath;

    // --state-dump <path> and --state-dump-tick <n> (card HS17): write what the state hash is made of, entity by entity and field by field
    // (core/StateBreakdown.hpp), with the hashes of the recent ticks. With a tick, when the run stands at it, in any run; without one, at a
    // replay's first divergence, so the file is refused without --replay or a tick (nothing would write it). Changes no other output.
    std::string stateDumpPath;
    std::optional<uint64_t> stateDumpTick;

    // Mint an identity for every asset that has none, write the sidecars, and
    // exit without opening a window.
    //
    // A command rather than something the engine does on startup, and that is
    // the whole point: minting is the only part of asset identity that WRITES,
    // so it happens when somebody asks for it. A load path that minted as a
    // side effect would have the test suite creating sidecars in the project's
    // assets folder the first time anyone ran it.
    bool importAssets = false;

    // --help is a request, not a failure: it prints usage and exits zero.
    // Folding it into `ok` would make asking for help an error exit, which
    // breaks any script that checks the status.
    bool helpRequested = false;

    // Parse failures are carried rather than thrown: main() prints usage and
    // exits non-zero, and a test can assert on the message.
    bool ok = true;
    std::string error;

    // What was accepted but is probably not what was meant. Carried like the
    // error rather than printed by Parse, so a suite can assert on it and the
    // one SupersonicApp every game constructs logs it - rather than each of
    // the four mains remembering to.
    std::vector<std::string> warnings;

    // Whether --screenshot-every asks for a capture after `renderedFrames`
    // frames have been drawn. Never at zero: nothing has been drawn yet, and
    // 0 % N would otherwise ask for a picture of no frame.
    //
    // Here rather than inside the frame loop because SupersonicApp needs a
    // device and a window before it exists, so no suite could reach a rule
    // written there.
    bool CapturesFrame(long long renderedFrames) const;

    // Where that capture goes: screenshotPath with "_f<frame>" before its
    // extension, so shots/run.png at frame 30 is shots/run_f30.png. The frame
    // is not zero-padded, matching the _f420 names captures are already
    // filed under.
    std::string ScreenshotPathForFrame(long long renderedFrames) const;

    // The same two answers for --screenshot-ui: whether --screenshot-every
    // asks for its capture after `renderedFrames` frames, and under which
    // name, screenshotUiPath stamped as ScreenshotPathForFrame stamps its own.
    bool CapturesUiFrame(long long renderedFrames) const;
    std::string UiScreenshotPathForFrame(long long renderedFrames) const;

    // Whether the frame about to be drawn as number `frame` (counting from 1)
    // has to be read back from the swapchain: a stamped UI frame, or the last
    // frame of a --frames run when --screenshot-ui is given. Asked BEFORE the
    // frame is drawn, because the copy is recorded into its commands.
    bool ReadsBackSwapchain(long long frame) const;

    // `path` with "_f<frame>" before its extension. Both stamped names are
    // this, so the two captures of one frame are named alike.
    static std::string StampFrame(const std::string& path, long long frame);

    // --present a,b: whether the switch may be made as frame number `frame` (counting from 1, as the loop does): at or after a third
    // of the run, before the last frame, not the half-way frame (the deferred-destruction self-check runs there, and a rebuild's
    // waitIdle would hide what it is for), and owing no capture - the frame a rebuild happens in is not drawn, so a capture owed
    // for it would write the picture before it. The app makes the switch at the first frame this is true of. False without a
    // switch asked for, so a caller never needs to test presentSwitchGiven first.
    bool CanSwitchPresentAt(long long frame) const;

    // The first frame CanSwitchPresentAt is true of, or 0 when there is none: no switch asked, a run shorter than 6 frames, or a
    // capture owed on every frame from a third of the run on (`--screenshot-every 1`). The parser refuses the last two, so
    // a run that asked for a switch cannot end without having made it. The search is bounded - among any few consecutive frames
    // a capture cadence of 2 or more leaves one free of it - so a hostile --frames cannot make the parse take that many steps;
    // test_launchoptions holds it against the full scan for every length and cadence a run can have.
    long long PresentSwitchFrame() const;

    // How many PNGs a --frames run owes by its end: every stamped frame
    // CapturesFrame and CapturesUiFrame pick from 1 to maxFrames, and one
    // final file for each of screenshotPath and screenshotUiPath that is set.
    // Zero without --frames: a run somebody closes by hand ends wherever they
    // closed it, so it has not promised any frame.
    long long CapturesOwed() const;

    // Why a run that wrote `written` captures did not do what it was asked,
    // or empty when it wrote all it owed. main() fails the run on anything
    // else, because every way a capture can fail - a surface that cannot be
    // read back, a frame the swapchain was rebuilt instead of drawn, a format
    // it cannot pack, a disk that refused the file - only logs, and a script
    // that finds last week's PNG at the path it named would otherwise take it
    // for this run's.
    std::string MissingCaptures(long long written) const;

    // What a FINISHED --replay run says about itself, as the one decision both main() and any host that wraps
    // SupersonicApp make (tests/replay_stall_host.cpp): empty when the replay is not a reason to fail the run,
    // else the sentence to print before failing it. `diverged` is SupersonicApp::ReplayDiverged() (a checkpoint
    // hash disagreed: the tick and both hashes have been printed) and `stalled` ReplayStalled() (a pause that
    // nothing resumed stopped it, so most of it was never run). A divergence is said first when both are true.
    // One function, so that deleting or mis-wiring the check in main() fails a gate: tools/verify-replay.sh's
    // corrupted-checkpoint step runs the engine's own main() through the diverged half of the same call.
    static std::string ReplayFailure(bool diverged, bool stalled);

    // The exit status of a command line the parser refused, the one decision src/main.cpp and src/headless_main.cpp both make where
    // each used to return a bare 1: 2 when any argument is spelled exactly `--headless`, else 1. A failed parse hands back the options
    // built so far and does not say whether --headless was among the arguments (`--bogus --headless` stops at the bogus one), so the
    // arguments are read again. WHY: a headless run's 1 means "it ran and a replay did not pass", and a typo in a headless command
    // line must not read like that. A usage error of the plain engine stays 1, as every command-line error is.
    static int UsageErrorExit(int argc, const char* const* argv);

    // What a SupersonicApp says to options it cannot run: empty, or the sentence its constructor throws as std::runtime_error, as the first
    // statement of its body (before the log line and before JobSystem::Initialize: a throw after the workers are up is the hang
    // tools/verify-failed-start.sh was written for). Only `headless` is refused: it needs a SimulationHost, and a program that
    // constructs a SupersonicApp has built a window. A pure function, so that a suite holds the sentence and the position of the call.
    static std::string AppRefusal(const LaunchOptions& options);

    // Whether the run switches the decode cache on (core/AssetPrefetch.hpp, X4): a run a person watches does, and a --hidden capture, a --replay and a --headless run do not, so that nothing
    // they measure or reproduce depends on a worker's timing. (Nothing a prefetch does is in a hash or a recording either way; this keeps the runs that are compared byte for byte
    // as close to the base commit's as they can be.) A SimulationHost never constructs a SupersonicApp and so never asks.
    bool wantsPrefetch() const { return !hidden && !headless && replayPath.empty(); }

    // Whether the run's pictures or its recording are compared with another run's, so that nothing in it may follow the machine's speed: a fixed step, a
    // frame count, a capture, a recording or a replay. (--hidden is not one of them by itself.) What asks this: the start of the dynamic resolution controller
    // and the loading of environments.
    bool reproducible() const {
        return fixedDelta > 0.0f || maxFrames != 0 || !screenshotPath.empty() || !screenshotUiPath.empty() || screenshotEvery != 0 || !recordPath.empty() ||
               !replayPath.empty();
    }

    // The same question, and the one a game's frame cap turns on, by the names the `friction-fixed-tangent` line gave them
    // (core/FrameRateControl.hpp): a cap asked through FrameRateControl is never applied to a reproducible run, which is measured and
    // compared and must not sit out time, nor to a --hidden one, which nobody is watching.
    bool IsReproducibleRun() const { return reproducible(); }
    bool AllowsFrameCap() const { return !reproducible() && !hidden; }

    // Whether the app loads an HDRI or a reflection probe in a job (S21 A2): only for a run a person watches. A reproducible run draws the environment
    // from the frame that first asks, as it always did, and so does a --hidden capture; neither reads the disk cache of baked environments.
    bool loadsEnvironmentsInBackground() const { return !reproducible() && wantsPrefetch(); }

    // Whether a --frames run rewrites materials half way through (SupersonicApp's mid-run self-check: two made half transparent, one emissive), so that the
    // blended and bright passes are drawn under validation whatever the scene holds. A run that was asked for a picture does not: the picture is of the
    // scene as it is. (A packaged game's run never does, whatever this says: the app asks the manifest first.)
    bool restylesMaterialsForSelfCheck() const { return maxFrames != 0 && screenshotPath.empty() && screenshotUiPath.empty(); }

    static LaunchOptions Parse(int argc, const char* const* argv);
    static const char* Usage();
};

} // namespace Supersonic

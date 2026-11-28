# AGENTS.md — Build & Run

Exact commands for building, testing and running **Supersonic Engine**.

## Requirements

- **Compiler**: C++20 (MSVC 2022, GCC 11+, Clang 13+). What has actually been
  built: MSVC on CI's `windows-latest`, GCC 13.3 (every suite builds and passes,
  Release, measured on 1 October 2026) and Clang 18.1.3 (every target builds with
  `SUPERSONIC_WERROR=ON` and all 74 ctest entries pass in Release, with the same
  replay checkpoints as GCC's, `kCanonical` and the random generator's golden
  tables and soak constants included, measured on 28 November 2026 and
  re-measured at S8; before that it was "compiles; not run", and S7's pacer wall
  clock did not compile under it until then). libc++, arm64, macOS and Android
  have not run the determinism suites: the table of legs is
  [docs/planning/2026-11-28-measured-determinism-legs.md](docs/planning/2026-11-28-measured-determinism-legs.md). GCC 11
  and Clang 13 are the stated floor, and no leg or local run has tested them.
- **CMake**: 3.20+.
- **A JDK** (optional; 9 or newer for `javac --release`, measured on 17 only): only for
  `test_reporttext`, which is Skipped without one (see Test below).
- **Graphics**: a Vulkan-capable driver.
- **Vulkan SDK**: strongly recommended, and effectively required for development.
  Without it you get no validation layers and no shader compiler — see below.

### Why the SDK matters

Without `VK_LAYER_KHRONOS_validation`, invalid Vulkan usage does not produce an
error message. It produces an access violation, or nothing at all until the code
runs on someone else's driver. Two showstopper bugs in this repository survived
six commits for exactly that reason.

The SDK also supplies `glslc`. Without it CMake cannot rebuild the shaders and
falls back to the committed `.spv` blobs, so edits to the GLSL are silently
ignored. CMake prints a warning when this happens.

The build **works** without the SDK: it falls back to the vendored Vulkan
headers plus the loader that ships with the driver, generating an import library
from the loader's export table at configure time.

### Linux

Everything is vendored, but GLFW needs the X11 development headers to configure
and the Vulkan loader library to link, and ALSA's headers are what decide whether
the engine gets real audio or its documented no-op. What CI installs:

```bash
sudo apt-get install -y libvulkan-dev libx11-dev libxrandr-dev \
  libxinerama-dev libxcursor-dev libxi-dev libxkbcommon-dev \
  pkg-config libasound2-dev
```

GLFW 3.4 builds a Wayland backend by default, and used to stop the configure with
`Failed to find wayland-scanner` where the Wayland toolchain was absent. The
configure now defaults that backend off when `wayland-scanner` is not found, and
says so. `-DGLFW_BUILD_WAYLAND=ON` or `=OFF` is always honoured, which is what
CI passes explicitly.

### CMake options

| Option | Default | What it does |
|---|---|---|
| `SUPERSONIC_BUILD_EDITOR` | ON when the engine is the top-level project | The `SupersonicEngine` editor executable |
| `SUPERSONIC_BUILD_SCRIPT_PLUGIN` | same | `GameScripts`, the sample hot-reload plugin |
| `SUPERSONIC_BUILD_TESTS` | same | The engine's own suites |
| `SUPERSONIC_BUILD_BENCHMARKS` | OFF everywhere | `tools/bench`: `physics_bench` (three scenes, ms/step and a bitwise checksum of the result) and `dedupe_bench` (hull deduplication, grid against all-pairs). Not in ctest - a timing has no pass or fail. Build Release, run before and after a change: the timings may move, the checksums must not |
| `SUPERSONIC_WERROR` | OFF | Warnings in the engine's own code and suites are errors (vendored code is compiled with its warnings off, so it is not held to this). PRIVATE where applied, so it costs a game nothing. `tools/check.sh build` turns it on |
| `SUPERSONIC_PRECOMPILE_HEADERS` | ON | Precompiles `vulkan.hpp`, EnTT, GLM and the standard headers for the engine's own translation units. PRIVATE to `SupersonicCore`, so a game's targets compile exactly as before; off if a build tool of yours dislikes a precompiled header (ccache caches nothing behind one without its `pch_defines,time_macros` sloppiness) |
| `SUPERSONIC_ENABLE_VALIDATION` | `AUTO` | `ON`, `OFF` or `AUTO`. `AUTO` requests the validation layers on Debug only; `ON` validates in every configuration (CI's Release validation leg), `OFF` in none. A missing layer is a loud warning, not an error |
| `SUPERSONIC_ASSET_ROOT` | empty at the top level; the engine checkout as a subproject | Where a game finds the engine's runtime files when run from elsewhere. Baked into `ExecutablePath.cpp` only |
| `SUPERSONIC_MOLTENVK_LIBRARY` | empty | A MoltenVK library to link directly on Apple targets instead of finding a loader |
| `GLFW_BUILD_WAYLAND` | defaulted off if `wayland-scanner` is missing | GLFW's own option, above |

`SUPERSONIC_ENGINE_DIR` is not an option: it is the engine checkout's root,
published for a game's suites. The contract a game builds against is in
[README.md](README.md#building-a-game-against-the-engine).

## Build

### Configure

```bash
# Single-config generators (Ninja, Makefiles) - build type chosen here.
cmake -B build -DCMAKE_BUILD_TYPE=Debug
cmake -B build -DCMAKE_BUILD_TYPE=Release
```

```powershell
# Visual Studio is a MULTI-CONFIG generator: it ignores CMAKE_BUILD_TYPE.
# Choose the configuration at build time with --config, not here.
cmake -B build -G "Visual Studio 17 2022" -A x64
```

### Compile

```bash
cmake --build build --config Debug      # --config is required for VS/Xcode
cmake --build build --config Release    # and ignored by Ninja/Makefiles
cmake --build build --parallel
```

> Passing `-DCMAKE_BUILD_TYPE=Release` to the Visual Studio generator and then
> building `--config Debug` produces a Debug binary. CMake prints a note about
> this at configure time.

### As a subproject of a game

A game builds the engine with `add_subdirectory(engine)` and gets
`SupersonicCore`, `Supersonic::TestHarness` and `supersonic_add_test` - no
editor, plugin or engine suites, which default ON only when the engine is the
top-level project. The contract and a minimal `CMakeLists.txt` are in
[README.md](README.md#building-a-game-against-the-engine). Two things to keep
true when changing the engine's CMake: nothing a game needs may live only in a
directory-scoped setting (a subproject's parent inherits none of them - carry
it on `SupersonicCore`'s interface instead), and nothing may be added that a
subproject build would define twice.

### Test

```bash
ctest --test-dir build -C Debug --output-on-failure
```

Seventy-three suites. Rather than repeat the list here - the copy that used to
live in this file had fallen thirteen entries behind - see the table in
[README.md](README.md#testing), or read it from the build, which is where CI
gets it:

```bash
# One registrar since the game ports left for their own repositories, and
# digits in the pattern: without them test_light2d is not counted.
grep -cE '^add_engine_test\([a-z0-9_]+\)$' tests/CMakeLists.txt
```

Two of them need a Vulkan device and are labelled `device` (`ctest -L device`): `test_device`, the
renderer's device-facing code, and `test_gpupass`, the first suite that looks at pixels the engine's
passes produced and holds them against a CPU oracle within a stated tolerance, never a recorded picture.
Both are Skipped (exit 77) where there is no device; `SUPERSONIC_REQUIRE_DEVICE=1` makes that a failure.
They cover the maths conventions, transform parenting and play/stop snapshots,
frustum and cascade fitting, viewport picking, mesh generation and OBJ parsing,
glTF import and skinning, animation blending, scene and prefab persistence,
material assets, editor undo/redo, physics, spot and point shadow setup, the UI
canvas and its input routing, the audio mixer and decoders, the job system,
the script registry, packaged-game manifests and command-line parsing. Disable
with `-DSUPERSONIC_BUILD_TESTS=OFF`.

**A suite that hangs costs one test, not the job.** Every engine suite has a 300-second
`TIMEOUT`, and under MSVC Debug the harness (`tests/TestHarness.hpp`, `noModalDialogs`, run
by `TEST_MAIN`) turns a CRT assertion - including the checked STL's "vector subscript out of
range" - into a message on stderr and exit code 3. Before that it opened a modal dialog and
waited for a click, and one such assertion held a CI job for 86 minutes. A program that does
not use `TEST_MAIN` (the editor, a game's own `main`) still shows the dialog. The Linux
sanitizer build compiles with `-D_GLIBCXX_ASSERTIONS` for the same reason: an out-of-range
subscript is an abort there too, not silence.

One more test is listed beside them and is not an executable: `test_reporttext`, the
Android crash report's wording, which is Java (`tests/java/`). It needs a JDK, not a
compiler: `cmake` looks for `javac` and `java` in `JAVA_HOME`, then on `PATH`, when it
configures. Without them (or with a `javac` or `java` that does not answer `-version`,
like the stubs macOS is reported to ship, not tried on a Mac here) ctest lists it as
**Skipped** and its output says why
(`SKIPPED: test_reporttext needs a JDK ...`); that is the wording not checked on this
machine, not a pass. A JDK that answers `-version` and then cannot compile or run it is
a failure.

```bash
ctest --test-dir build -R test_reporttext -V     # the one test, with its pins
# or without CMake's test list, from the repository root:
cmake -DJAVAC=<javac> -DJAVA=<java> -DENGINE_DIR=. -DWORK=<scratch dir> -P tests/java/run_java_test.cmake
```

## Run

**Asset paths are relative to the working directory. Launch from the project
root**, or shaders, scenes and audio will not resolve.

```bash
# Linux / macOS
./build/SupersonicEngine                          # from the project root

# Windows
.\build\Debug\SupersonicEngine.exe                # from the project root
```

Visual Studio's `VS_DEBUGGER_WORKING_DIRECTORY` is set to the project root, so
pressing F5 works without any extra setup.

### Running without a person watching

```bash
# Render 120 frames and exit. Non-zero on a validation error or a crash.
./build/Debug/SupersonicEngine.exe --frames 120

# Same, against a chosen scene, writing a PNG of the last frame.
./build/Debug/SupersonicEngine.exe --frames 120     --scene assets/scenes/MainScene.scene --screenshot shot.png
```

`--frames` is what makes any automated check of the engine possible: the run
exits by itself, and an ERROR-severity validation message makes it exit
non-zero. So does a capture it was asked for and did not write: every stamped
and final PNG of a `--frames` run is counted (`LaunchOptions::CapturesOwed`),
and a run that wrote fewer fails rather than leave an older file at the path to
pass for this run's. Without `--frames` nothing is owed, since whoever closes
the window picks the last frame.

Note that a plain `--frames` run sits in edit mode, so it exercises only the
half of the engine that draws: no physics steps, no script runs, no particle
moves. Passing `--scene` enters Play as well as loading the file, so a check
that wants the simulation running has to pass one. That coupling is a side
effect of the condition packaged games use rather than a designed flag, so do
not rely on it without reading `SupersonicApp.cpp` first. `--screenshot` captures the composited image - the same one the
viewport shows, already tone-mapped and encoded - so a rendering change can be
looked at rather than only reasoned about.

```bash
# Every 30th frame of one reproducible run: shot_f30.png ... shot_f420.png,
# fourteen files, and the last frame still written to shot.png itself.
./build/Debug/SupersonicEngine.exe --frames 420 --fixed-step     --scene assets/scenes/MainScene.scene --screenshot shot.png --screenshot-every 30
```

`--screenshot-every <N>` is for checking anything that moves. Each extra frame
used to cost a whole launch that loads everything again to reach a frame the
last launch had already drawn; one run now writes them all.

- The stamped name is the path's stem, `_f<frame>`, then its extension; the
  frame is the count of frames drawn, not zero-padded.
- `<path>` is still written at the end of a `--frames` run, read back from
  the same presented image as the last stamped frame in the same loop
  iteration, so the two are byte-identical and a script comparing `<path>`
  keeps working.
- Refused, with a non-zero exit, without `--screenshot` or with N below 1.
- It does not need `--frames`, and without it keeps writing every N frames
  until the window closes - pass `--frames` unless that is what you want.
- Without `--fixed-step` it runs but logs a warning: frame N is then not a
  fixed game time, and the frames will not reproduce.
- With `--fixed-step`, frame N is N ticks only while time never stops. `--frames`
  counts FRAMES: a scene that pauses, hit-stops or slows time (a game's own
  `TimeControl`, `ARCHITECTURE.md` 8c) draws fewer ticks than frames, so
  `assets/scenes/TimeStutter.scene` records 105 ticks in 180 frames (its two hit-stops
  and its half-speed stretch; its 30-tick world hold costs none, since a held tick is
  still a tick and is counted). The run is still reproducible; only the frame-to-tick
  count is not the identity.
- Every capture stalls the queue, so the profiler's worst frames and the wall
  time of such a run are the readback's, not the scene's.

```bash
# The window as it is shown, UI included: HUD text, panels, buttons - and in
# the editor, the editor. Beside --screenshot or on its own.
./build/Debug/SupersonicEngine.exe --frames 120 --screenshot shot.png     --screenshot-ui shot_ui.png
```

`--screenshot` reads the composited scene, which the ImGui pass then draws
every UI component over, so no label or panel has ever been in one.
`--screenshot-ui <path>` reads the swapchain image back after that pass
instead, at the window's size.

- It is written when `--screenshot` is: after the last frame of a `--frames`
  run, and with `--screenshot-every N` at every Nth frame as
  `<stem>_f<frame><ext>`. Either path is enough for `--screenshot-every`; the
  two may not name the same file.
- The copy is recorded into the frame itself, because a swapchain image cannot
  be read once presented; a frame that is not drawn (a swapchain rebuilt
  mid-run) logs an error rather than writing an older one, and the run then
  exits non-zero.
- It needs a surface that offers transfer-source swapchain images. One that
  does not logs an error and writes no UI file; the run and `--screenshot`
  go on, and a `--frames` run exits non-zero at the end for the missing file.
- BGRA swapchains are swizzled, and the alpha is written as 255.

```bash
# Open at a chosen size. In game mode this is the render resolution too.
./build/Debug/SupersonicEngine.exe --frames 300 --window 1920x1080
```

`--window <W>x<H>` overrides whatever `game.manifest` asked for, for one run.
It exists so a measurement taken at one resolution can be retaken at another
without editing a literal and rebuilding — which is how the "the GPU is idle,
this is a CPU-bound engine" premise was finally checked at 1080p instead of in
a 755x389 editor viewport. In the editor the flag sizes the window and the
offscreen target still follows the viewport; **in game mode the offscreen
target follows the window**, so there the flag really is the render resolution.

```bash
# Open covering the monitor, at the mode it is already in; or in a window,
# whatever the manifest says.
./build/Debug/SupersonicEngine.exe --fullscreen
./build/Debug/SupersonicEngine.exe --frames 300 --windowed --window 1280x720
```

`--fullscreen` and `--windowed` override a manifest's `Fullscreen` key for one
run, and are refused together. `--windowed` is the one a script wants: a
headless capture of a game that ships fullscreen would otherwise cover the desk
it runs on, and render at the monitor's resolution rather than the one asked
for. A game changes the mode itself, while it runs, through `WindowControl`
(`ARCHITECTURE.md` §8b).

```bash
# The same run with no window on screen at all: created hidden, never shown,
# never focused. The PNG is written as before.
./build/Debug/SupersonicEngine.exe --hidden --frames 300 --fixed-step     --window 1920x1080 --screenshot shot.png
```

`--vulkan-1-0` asks Vulkan for a 1.0 instance, as a system whose loader speaks
nothing newer does (Android 8). It is for testing that path on a newer machine:
with the validation layers on, every call is then held to 1.0. The GPU still
reports its own version; to make it report 1.0 as well, the Vulkan SDK's profiles
layer (`VK_LAYER_KHRONOS_profiles`) can simulate it. `--compact-scene` draws
with the compact scene set of a GPU that allows few storage buffers, on any GPU
(`renderer/SceneLimits.hpp`): no lit surface and no sky, a sprite as before.

`--hidden` is for a capture on a desk somebody is using. Nothing in it shows,
focuses or resizes the window: the manifest's `Fullscreen` key and its fitted
window are skipped, every `WindowControl` request a game makes is dropped (a
restore or a maximise would show it), and a fatal error goes to stderr and the
log rather than to a message box. It reads no live input either: the pointer
position and the first pad are read from the OS whether or not the window has
focus, so under `--hidden` the input snapshot has nothing held, no pad, and the
pointer at (-1, -1), and `Gamepads` lists no pad; `--replay` still drives the
ticks. It is refused beside `--fullscreen`, and warns without `--frames`, since
there is no window to close.

**One window `--hidden` cannot stop is the console.** `SupersonicEngine.exe` is
a console program, so Windows gives it a console of its own - a new window,
shown and focused - whenever whatever launched it has none to hand down: a
double-click, a scheduled task, a GUI program, PowerShell's `Start-Process`
without `-NoNewWindow`. That happens before `main` runs, so no flag can undo
it. Start a hidden run so that it shares its launcher's console or gets none:

- from a terminal or a script running in one, directly, or with PowerShell
  `Start-Process -NoNewWindow` (how the measured hidden run was started);
- from a program with no console, `CreateProcess` with `CREATE_NO_WINDOW`
  (Python: `subprocess.run(..., creationflags=subprocess.CREATE_NO_WINDOW)`).

`Start-Process -WindowStyle Hidden` hides a console window conhost makes;
check it before relying on it where Windows Terminal is the default terminal.
A game's own executable built as a console program - a port's - is launched
the same way.

### Recording a run and playing it back

```bash
# Play, and write down everything each tick was handed.
./build/Debug/SupersonicEngine.exe --scene assets/scenes/MainScene.scene     --record session.replay

# Feed it back and check it against the hashes it stored. Non-zero, with the
# tick number and both hashes, if it does not reproduce.
./build/Debug/SupersonicEngine.exe --frames 180 --fixed-step     --scene assets/scenes/MainScene.scene --replay session.replay
```

`--record` and `--replay` are refused together: a run recording the input it is
being fed writes a file that agrees with itself by construction.

The file is text and delta-encoded — three seconds of the demo scene is about
2 KB — so it can be read, diffed and hand-edited. `ARCHITECTURE.md` §8e explains
the two rules that make it work: levels persist between ticks and edges do not,
and floats are written as their bits.

A game that asks for a different run each time (`RandomService::ClaimRunSeed`, in
`OnAttach`) has its claim written as one `seed <16 hex digits>` line, which makes
the file version 3; a recording of a game that claims nothing is the version 2 file
it always was, byte for byte. `--replay` pins that number before any layer attaches,
so the game's own claim is handed the recorded seed back. What is kept is the seed
CLAIMED, taken once on the first recorded tick, not the root a game derived from it.
`tools/verify-seed-probe.sh` runs the two lines of the app that carry it (see
"Checking the determinism claim before a push").

> **This is about the DEMO SCENE, not about the engine.** Since the pointer
> joined a recorded tick, a session played with a mouse — Wolf Brigade's taps,
> drags and orders included — records and replays. The suite that carries that
> claim end to end, `test_wb_hud` (a tap recorded in one run selects the same
> unit in the next, through the file, with the devices left at rest), moved with
> the port to The-Wolf-Brigade repository's `supersonic/tests`; here,
> `test_replay` holds the engine's half, the pointer in the file included. What
> is still scoped is the SCREENSHOT-level check below.
>
> A replay only tests what the scene actually reads. **`MainScene` reads no
> input inside a tick**, so replaying it reproduces whatever it is fed — change
> a recorded mouse delta and the hash is identical. That is a property of the
> scene, not of the feature; `test_replay` carries the claim that recorded input
> drives state.

### Running CI's checks locally

```bash
tools/check.sh                # docs, shaders, build + every suite
tools/check.sh asan           # ASan + UBSan + LSan over every suite
tools/check.sh --help         # all of them: tsan, tidy, options, all
tools/check.sh frames         # a scene rendered twice: the same picture, and a later frame differs; and a start that cannot succeed exits with its error (tools/verify-failed-start.sh)
tools/check.sh device         # the suites that need a Vulkan device (ctest -L device)
tools/check.sh validation     # the same, and a rendered scene, with the validation layers PROVEN on
tools/install-hooks.sh        # run docs + shaders before every push (tools/git-hooks/pre-push)
```

CI is dispatch-only (the repository is private, so every automatic run is
charged), which means a check that lives only there reports on request. This runs
the same ones on a Linux or macOS machine. The `docs` and `shaders` steps are the
code CI itself runs, not a copy of it. Build trees go under `build-check/`
(ignored); set `JOBS=2` on a small machine.

The replay round trip below is its `replay` step, outside the default set: it
needs a Vulkan device and somewhere to open a window, and is the slowest step by
far on a software device.

#### `validation`: the layers on, proven loaded, and a control that must fail

`frames` and `device` build a Release tree, and a Release tree leaves
`SUPERSONIC_ENABLE_VALIDATION` at `AUTO`, which is Debug only. "Validation clean"
said by either is therefore vacuous: the run is clean because nothing was looking,
and its exit code is the same. The `validation` step is the one that looks. It
builds a second Release tree (`build-check/validation`, only the engine and the
suites labelled `device`) with `-DSUPERSONIC_ENABLE_VALIDATION=ON` and runs, under
`xvfb-run` when there is no display:

1. `ctest -L device` four times with `SUPERSONIC_REQUIRE_DEVICE=1
   SUPERSONIC_REQUIRE_VALIDATION=1`: the plain device, then
   `SUPERSONIC_TEST_VULKAN_1_0=1` (an instance made for Vulkan 1.0, as
   `--vulkan-1-0` makes it), `SUPERSONIC_TEST_COMPACT_SCENE=1` (the device
   chooses the compact scene set, as `--compact-scene` does) and
   `VK_LAYER_VALIDATE_SYNC=1` (synchronization validation: hazards between passes,
   which the plain layers do not see). Each setting is
   asserted to have taken effect, and `SUPERSONIC_REQUIRE_VALIDATION` makes a suite
   FAIL unless the layers loaded (`tests/DeviceFixture.hpp`). Every device suite
   answers to all four variables, and prints `validation: active, N error(s)
   reported` or `validation: not active (this check is vacuous)` at its end.
2. `tools/verify-frames.sh --require-validation` against the validation tree's
   engine, plain, with `--engine-arg --compact-scene` and with synchronization
   validation: it fails unless every run
   printed `[Engine] Clean exit with validation active.`, the line `src/main.cpp`
   prints only when the layers loaded. `--engine-arg` is repeatable and passes one
   argument to every engine run.
3. **The controls**, which are the point: the same `test_device` from the `AUTO`
   Release tree with `SUPERSONIC_REQUIRE_VALIDATION=1` must FAIL saying the layers
   did not load, and `verify-frames.sh --require-validation` against that tree's
   engine must fail too. The legs that set `VK_LAYER_VALIDATE_SYNC=1` have a control
   of their own, because a layer that ignored the switch would let them pass exactly
   as the plain legs do: `test_device` with `SUPERSONIC_TEST_SYNC_HAZARD=1` makes one
   hazard on purpose (two writes to one buffer range with nothing ordering them) and
   runs nothing else. With the switch on the layer must report it (the step wants the
   layer's `SYNC-HAZARD` message, not only an exit code), and the same run without the
   switch must fail saying that nothing was reported. A control that passes is
   reported as broken, and one that fails for another reason as inconclusive: a gate
   that cannot fail is the failure this repository has shipped before.

It never skips. With nowhere to open a window it prints `validation: NOT CHECKED -
there is nowhere to open a window` and fails, and with `VK_LAYER_KHRONOS_validation` not
installed the device suites fail saying `Validation was NOT checked` (which the step
shows): this step exists to make a claim, and a run that could not make it must not
read like one that did. Set
`VK_LAYER_VALIDATE_SYNC=1` before the step to run all of it under synchronization
validation; every run inherits it. Each card that adds a device suite or a rendered check adds one invocation to this
step, and it is in `all`; the pre-push hook does not run it (it needs the second tree),
so run it before pushing a change to the renderer.

### Checking the determinism claim before a push

```bash
tools/verify-replay.sh                 # Linux, macOS
```

```powershell
pwsh tools/verify-replay.ps1           # Windows
```

Records a session, replays it, then **corrupts one checkpoint and requires the
replay to fail at that tick**. The third step is the point: a harness that never
diverges and one that cannot detect divergence produce identical output on the
first two, and this project has shipped that shape of mistake before.

It lives here rather than in CI because CI is dispatch-only — the repository is
private, so automatic runs are charged. Run it before pushing anything that
touches the tick loop, the state hash, or the recording format. It takes under a
minute on a GPU and needs no runner.

It needs no screen either. On a Linux machine with no `DISPLAY` the bash
script starts the engine under `xvfb-run` when there is one, and Mesa's
lavapipe (`mesa-vulkan-drivers`) is a Vulkan device in software - the same pair
CI's validation leg uses. Measured here on lavapipe, four cores, 180 frames of
`MainScene`: about a minute and a half for the three runs, and the corrupted
checkpoint caught at tick 180. Both scripts take `--config`, `--scene` and
`--frames`; the bash one also takes `--exe` for a binary outside `build/`.

A replay that reproduces its own recording says the run is self-consistent and nothing more: a build whose
tick loop was wired wrong (physics running while the world is held, say) records and replays itself cleanly
too. The bash script's `--expect-checkpoints tick:hash,tick:hash,...` compares what step 1 recorded with values
pinned from an earlier, trusted build and fails, printing both lists, when they differ; `tools/check.sh replay`
passes it `MainScene`'s four checkpoints and `TimeStutter`'s three (below), and builds the sample plugin
the second needs. A value that moves on purpose is re-pinned in the commit that carries its `UPGRADING.md` entry,
with the old and the new; never to get green. (`tools/verify-replay.ps1` takes the same pin as `-ExpectCheckpoints`.)

A replay a pause has stopped is not a pass. A tick cannot pause the game (the dial refuses it), but a
layer's `OnUpdate` can, from simulation state, and a hidden replay has no live device to resume it. A
`--replay` run with `--frames` that has been stopped for 600 frames in a row with recorded ticks left logs
`Replay stalled at tick T of N`, ends and **exits non-zero**, where it used to print "Replay reproduced X of N"
and exit 0; a replay without `--frames` is a person's to resume and is never failed. A hit-stop and a counted
hold expire by themselves and never count. `tools/verify-replay-stall.sh` runs it for real, through
`tests/replay_stall_host.cpp` (a layer that pauses from `OnUpdate`), with two controls that must pass (nothing
pausing, and a pause after the last recorded tick, which is an idle replay and not a stalled one); about four
minutes on lavapipe, and `tools/check.sh replay` runs it after the round trip. The verdict is one function,
`LaunchOptions::ReplayFailure`, called by `main()` and by the host alike, and the guard's own rule is
`TickPacer::ReplayIsStalled`, which `test_timecontrol` holds one condition at a time; `main()` itself is run
only through its diverged half, by the corrupted-checkpoint step above. The host also has a pause menu for a
person (`SUPERSONIC_STALL_RESUME_KEY=1`, see the S7 handoff, T5) that no script uses, and a probe of what a layer is delivered under a
world hold (`SUPERSONIC_HOLD_PROBE_AT`, run by `tools/verify-hold-probe.sh` and so by `tools/check.sh replay`): no event, and no contact
edge that was already delivered, through the real `SupersonicApp::Run`, with the vacuity guard that the first held tick did read an edge.

`MainScene` runs only the engine's built-in scripts, so it never emits an event and has no group.
To put the event queue and the groups in the replay, run it on the scene made for that, with the
sample plugin built (`GameScripts` sits beside the engine binary, and the engine loads it from there):

```bash
tools/verify-replay.sh --scene assets/scenes/SignalDemo.scene
```

An emitter pings every 30 ticks and destroys an entity by name on tick 119, two listeners keep a
tally, and an event is pending at each of the checkpoints of tick 60, 120 and 180, so the recorded
hashes hold the pending events and the group names: a replay in which events are not pending
there, or are never delivered, diverges (the control: `BeginTick` removed, or moved above
`stepRecording`, diverges at tick 60). What it does NOT hold: the order two events are delivered
in, and a delivery one tick late (the four checkpoints fall where neither moves a listener's
tally; `test_events` holds both, on the functions), and `EndTick` removed, which nothing catches
(a review item, in the S6 handoff). Without the plugin the scene's scripts are not found, and the
script says `NOT CHECKED` and exits non-zero rather than report a replay of a world that never ran
them.

The scene that makes a recording stutter is `assets/scenes/TimeStutter.scene` (the sample plugin's `TimeStutterScript`
on a conductor beside a floor, three crates and a flipbook), and it needs the plugin the same way:

```bash
tools/verify-replay.sh --scene assets/scenes/TimeStutter.scene
```

Over its default 180 frames it hit-stops at script ticks 30 and 60, slows to half speed at tick 40 and holds the
world for 30 ticks from tick 50, so it records 105 ticks, and the pacing never reaches the file: the replay
supplies its own and reproduces. Recorded here (GCC 13.3, Linux x64) the checkpoints at ticks 0, 60 and 105 are
`6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`; they are the values to compare on another machine and CPU,
and `tools/check.sh replay` fails when this machine's differ.
The hold is state, so the checkpoints at 60 and 105 differ from a run that never held, correctly.

The random service has a scene of its own, `assets/scenes/RandomWalk.scene`: six walkers (the sample plugin's
`RandomWalkScript`) that each draw three numbers a tick from their OWN stream through the script ABI's `rng` block.

```bash
tools/verify-replay.sh --scene assets/scenes/RandomWalk.scene
```

The random streams are in the state hash from the first draw, so checkpoint 0 (before any draw) is the only one that
does not depend on the generator, the conversions and the per-entity keying; recorded here (GCC 13.3, Linux x64) the
checkpoints at ticks 0, 60, 120 and 180 are `f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`, and
`tools/check.sh replay` fails when this machine's differ.

A game that wants a different run each time claims a seed once, in `OnAttach` (`RandomService::Get(registry).ClaimRunSeed(entropy)`),
and `--record` then writes it as a `seed <16 hex digits>` line (the file is version 3; a recording that claimed none is the version 2
file it always was) which `--replay` pins before any layer attaches, so the game's claim from entropy gets the recorded seed back.
Those are two lines of `SupersonicApp` that no suite can construct, so `tools/verify-seed-probe.sh` runs them through the real app
with a layer in `tests/replay_stall_host.cpp` (`SUPERSONIC_SEED_PROBE=1`) that claims a seed from the clock, places an entity by the
number it is given back and draws one number a tick: it records, replays (the layer asks for other entropy and must be given the
recorded seed), and runs the two controls that must FAIL, at tick 0 - the same file with its seed line removed, and with another
seed in it. The layer also derives its level's root from its claim (`RandomService::Reseed`), as a game that numbers its levels does, so
a recording that kept the root and not the claim fails the probe. A claim made after the first recorded tick is not recorded, and a game
that reseeds mid-run does it from simulation state, which a replay reproduces.

### With validation layers, if the SDK is not installed system-wide

```powershell
$env:VK_LAYER_PATH = "C:\path\to\VulkanSDK\Bin"
.\build\Debug\SupersonicEngine.exe
```

Add `$env:VK_LAYER_VALIDATE_SYNC = "1"` to enable synchronization validation,
which catches the frame-overlap hazards a plain validation run does not.

## Hot-reloading scripts

The engine loads `GameScripts` from the build output directory and watches it.

```bash
# with the engine already running:
cmake --build build --config Debug --target GameScripts
```

Edit `plugins/sample_scripts/SampleScripts.cpp`, rebuild that target, and the
new code is swapped in without a restart. The statistics panel shows the reload
count; assign scripts by name in the Inspector.

Disable the plugin with `-DSUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF`; the engine runs with
built-in scripts only.

## Shaders

CMake compiles `assets/shaders/*.vert|frag` to SPIR-V automatically when a
compiler is available. To do it by hand:

```bash
cmake --build build --target Shaders
```

This replaces `compile_shaders.bat`, which is gone. The script was Windows-only
and named its shaders in a list of its own, which had drifted to four of the
twelve the build actually declares — so running it regenerated `shader` and `grid`
and silently left `shadow`, `fullscreen` and the three `bloom` blobs stale. The
CMake target is generated from `SHADER_JOBS`, the same list CI reads, so it
cannot fall behind the build in the first place.

CI compiles every declared shader and compares the result byte for byte against
the committed `.spv`, so a stale blob fails the build rather than shipping.

## Clean

```bash
cmake --build build --target clean
rm -rf build            # or: Remove-Item -Recurse -Force build
```

## Changing what a game sees

The engine may make breaking changes whenever they make it better; a game's upgrade
cost is not a reason to hold a change back. What is required instead is the record:
every change a game could notice - a renamed symbol, a moved picture or hash, a
changed file format, a CMake target - gets an entry in
[UPGRADING.md](UPGRADING.md), in the same commit, from the game's side. Where a
game's own suite can be run against the new engine, run it and record which tests
moved and why. Planning documents dated before 19 November 2026 describe an earlier
policy (anything a game could notice was held for a decision) and are history, not
a constraint.

## Other platforms

Windows is the primary target; Linux builds from the same tree. macOS and Android
run a game (Android not the editor, which needs GLFW), and iOS builds one and
starts it. None of that comes from the scripts under `platform/`: Android and iOS
have a native-surface window backend of their own (`src/platform/android/`,
`src/platform/ios/`), and a game builds the engine as a subproject with its own
`SupersonicMain`. The working Android and Apple builds live in that game's
repository. See the platform table in `ARCHITECTURE.md` and the Platforms section
of `README.md`.

The scripts in `platform/` are older scaffolding. Their headers still say that
GLFW has no Android or iOS backend, which is no longer the reason a build from
them would fail. Whether they are repaired or removed is undecided; it is item
3.10 of
[docs/planning/2026-10-01-engine-hardening-plan.md](docs/planning/2026-10-01-engine-hardening-plan.md).

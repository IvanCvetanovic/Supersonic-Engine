# AGENTS.md — Build & Run

Exact commands for building, testing and running **Supersonic Engine**.

## Branches and releases

- `main` holds releases, each tagged `vMAJOR.MINOR.PATCH`. Nothing is pushed to it but a release.
- `develop` is where new work goes. A larger piece of work gets a short-lived branch from `develop`, merged back and
  deleted.
- A release: `develop` passes its checks, `main` is moved to it, it is tagged, and the entries under *Unreleased* in
  [UPGRADING.md](UPGRADING.md) move under the release's heading. [docs/RELEASE_CHECKLIST.md](docs/RELEASE_CHECKLIST.md)
  is what stands before 1.0.
- The planning records (`docs/planning/`), the shader handoffs of the batches that have landed and the local agent's
  instructions (`LOCAL_AGENT.md`) left the tree after `v0.9.0`. They are whole at
  [the tag](https://github.com/IvanCvetanovic/Supersonic-Engine/tree/v0.9.0/docs/planning), and a path under
  `docs/planning/` in a document or in a comment of the source names a file there.

## Requirements

- **Compiler**: C++20 (MSVC 2022, GCC 11+, Clang 13+). What has actually been
  built: MSVC on CI's `windows-latest`, GCC 13.3 (every suite builds and passes,
  Release, measured on 1 October 2026) and Clang 18.1.3 (every target builds with
  `SUPERSONIC_WERROR=ON` and ctest passes 106 of 106 entries in Release, four of
  them Skipped by their own lines, at the Wave 5 tip, 22 December 2026: `kCanonical`, the
  random generator's golden tables and soak constants and the pins S24, S25 and S26
  added are among them; its engine recorded GCC's replay checkpoints on 28 November
  2026 and later cards repeated it for the pins they touched, but the Wave 5 run at
  the merged tip was the build and ctest, not a replay.
  Before 28 November it was "compiles; not run", and S7's pacer wall clock did not
  compile under it until then). libc++, arm64, macOS and Android
  have not run the determinism suites: the table of legs is
  [docs/planning/2026-11-28-measured-determinism-legs.md](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-11-28-measured-determinism-legs.md). GCC 11
  and Clang 13 are the stated floor. GCC 11 was measured on 27 December 2026 (GCC 11.5.0 and its libstdc++ 11 from Ubuntu 24.04's packages, CMake 3.20.2,
  Release, `SUPERSONIC_BUILD_BENCHMARKS=ON`, `SUPERSONIC_PRECOMPILE_HEADERS=OFF`): every target builds, also with `SUPERSONIC_WERROR=ON`, `ctest` passes 154 of
  its 155 entries with `test_hotreload` Skipped (the run was as root; the two device suites on lavapipe), the window-less programs reproduce every checkpoint
  pin of `tools/check.sh` (the nine `PIN_` sets and the seven corpus worlds), `physics_bench`, `audio_bench` and `skin_bench` print their recorded checksums, and
  the scripts of the `net` and `terrain` checks pass. With the precompiled header (the default) the engine library also builds, with `SUPERSONIC_WERROR=ON`; no
  suite was run on that build. Not run with GCC 11: the windowed replay and corpus, and the sanitizers. `test_speed` has no allocation ceiling recorded for it
  and says so (what it measured equals GCC 13's). Clang 13 has not been tested: Ubuntu 24.04 has no `clang-13` package (its oldest is `clang-14`).
  GCC 15.2.0 was measured on 28 December 2026 on the owner's Linux PC (Ubuntu 26.04;
  [the report](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-12-28-linux-r9700-local-report.md)): `tools/check.sh build` builds, warnings as errors, after three warnings in
  test files were fixed, `ctest` passes 154 of its 155 entries on a Radeon in a desktop session, Skipped ones counted, and the pins of `tools/check.sh`
  agree. The failure was `test_textshaping` (FriBidi 1.0.16), and under Xvfb on llvmpipe (Mesa 26.2.4) `test_device` failed 2 pipeline cache checks as
  well (see Test below). `test_textshaping` was changed afterwards; the whole suite ran on that PC again on 29 December, 155 entries, none failed and six Skipped
  by their own lines, this one not among them ([docs/handoffs/shaders/2026-12-26-wave-6-2.md](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/handoffs/shaders/2026-12-26-wave-6-2.md)).
- **CMake**: 3.20+. The floor was built and tested with 3.20.2, in the GCC 11 run above.
- **A JDK** (optional; 9 or newer for `javac --release`, measured on 17 only): only for
  `test_reporttext`, which is Skipped without one (see Test below).
- **Python** (optional; 3.8 or newer, standard library only, run as `python` or `python3`): for
  `tools/fixtures.py`, `tools/speed.py` and their `tools/check.sh` steps (`fixtures`, `speed`), and for the parts of the
  `docs` step that are Python (the golden tables, the draw order), which print `NOT CHECKED - no python3` without it (a skip,
  never a pass). Nothing in the build or the suites needs it.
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
| `SUPERSONIC_BUILD_HEADLESS` | same | `SupersonicHeadless`, the engine's run with no window, device or audio (`--headless`, `core/HeadlessRun.hpp`). It links `SupersonicCore` and, on Linux, `-Wl,--as-needed`, so its dynamic dependencies are the C and C++ runtimes and nothing of Vulkan, X11 or ALSA (`SupersonicEngine --headless` still needs the Vulkan loader to start: it names a `SupersonicApp`). A game that builds the engine as a subproject gets neither the option nor the target unless it asks |
| `SUPERSONIC_BUILD_PACK_TOOL` | ON when the engine is the top-level project | `SupersonicPack`, the pack tool (HU12): `create <pack> <root> [<subtree>...]`, `list`, `verify` and `index` (the file list an APK's listing needs); exit 0 done, 1 failed, 2 usage (`core/PackTool.hpp`) |
| `SUPERSONIC_BUILD_BENCHMARKS` | OFF everywhere | `tools/bench`: `physics_bench` (seven scenes: a stack, queries, joint chains and kinematic platforms across static triggers, whose four checksums of the bodies the solver left are held by `tools/check.sh bench`, then `exact`, the query layer alone, and `casts`, the shape casts alone, whose checksums are of what the queries return, and `tiles` (S35: 200 crates on a 256 x 64 map of tiles), whose checksum is of the bodies the solver left, all three printed and pinned nowhere; ms/step or ms/iteration and a bitwise checksum of the result) and `spawn_bench` (a four-entity prefab instantiated and destroyed 10,000 times against the same instance switched off and on, and fifty subtree destroys in a 5,000-entity world with and without a hierarchy: the measurement the card's pool is gated on, and since S27 an effect: `Effects::Play` of a two-entity prefab with two emitters and a lifetime script, with its three parameters, and its destroy, 10,000 times, against the 100 effects a second the effects' pool is gated on, and since S19 a level change: a ten-entity file loaded into a world of 5,000 entities by a Replace and by a Switch that keeps one unit of four, twenty times each, and `SceneSwitch::MakePlan` alone, and since X4 a level's decodes: 24 pictures and four clips read by the engine's own decoders on the main thread, against the level prepared on three workers, the main thread's milliseconds for each: a number to read, with no gate) and `dedupe_bench` (hull deduplication, grid against all-pairs) and `speed_bench` (the four speed scenes of `tests/SpeedScenes.hpp` timed with a checksum, and the writer of the `.scene` files `tools/speed.py` runs: `--write-scenes`, `--print-cpu-counts`, `--print-allocations`) and `transform_bench` (S17: the transform pass on 2,000, 10,000 and 50,000 entities, flat and in chains of four, with 0, 1, 10 and 100 percent of them moved between calls, the pass as it was before the memo (`tests/LegacyTransform.hpp`) timed against the shipped one, interleaved per round, median of the rounds, and an exit status of 1 when their matrices differ by one bit; a quiet NaN's sign is the one thing it does not hold, as the card says) and `skin_bench` (HK1: pose evaluation, the palette gather, the shadow cache's seed over the palette and the eighteen pass signatures on 100 to 2,000 synthetic units of 4, 12 and 40 joints, median of `--rounds` (15), with a checksum of the palettes and signatures; `--vary` moves one keyframe and must move it; `tools/check.sh bench` holds that and the palettes' recorded value) and `audio_bench` (HK17: the software mixer mixing 64 looping voices for ten seconds in blocks of 1,024 frames, ms per second of audio and a checksum of the output, for the `default` mix, with the `limiter` on and with a `duck` rule; the default mix's checksum is held by `tools/check.sh bench`) and `spatial_bench` (HS1: the spatial grid's rebuild and its radius, box, nearest and ray queries at 5,000 and 20,000 entries against walking them all, with a checksum of the answers printed and pinned nowhere), `flowfield_bench` (HS3: a flow field at 256, 512 and 1,024 cells a side, open and with walls and mud, to the end in one step and 2,000 cells a step, the direction of every cell and 1,600 requests through the cache, with a checksum of the distances and directions printed and pinned nowhere), `crowd_bench` (HS6: 2,000 and 5,000 units avoiding each other, two armies crossing and a crowd to one point: the median tick of `CrowdStore::Solve` and of `NavAgentSystem::Update` with a crowd in microseconds a unit, with no pool and on the job system, and a checksum of the final positions that must be the same both ways, else exit 1), `ui_bench` (HK15: the HUD's draw pass, `UISystem::Render` over 2,000 elements on 1, 10 and 40 layers with no device: element visits, median ms and a checksum of the vertices and indices, printed and pinned nowhere) and `broadphase_bench` (HS2: 2,000 static and 300 mostly sleeping dynamic colliders, the step, the sweep and its sort, 200 raycasts and 50 overlaps, and the same queries through a `PhysicsQueryIndex` with its build, failing when their answers differ). Not in ctest - a timing has no pass or fail. Build Release, run before and after a change: the timings may move, the checksums must not |
| `SUPERSONIC_WERROR` | OFF | Warnings in the engine's own code and suites are errors (vendored code is compiled with its warnings off, so it is not held to this). PRIVATE where applied, so it costs a game nothing. `tools/check.sh build` turns it on |
| `SUPERSONIC_PRECOMPILE_HEADERS` | ON | Precompiles `vulkan.hpp`, EnTT, GLM and the standard headers for the engine's own translation units. PRIVATE to `SupersonicCore`, so a game's targets compile exactly as before; off if a build tool of yours dislikes a precompiled header (ccache caches nothing behind one without its `pch_defines,time_macros` sloppiness) |
| `SUPERSONIC_ENABLE_ASSERTS` | `AUTO` | `ON`, `OFF` or `AUTO`. `AUTO` checks `SUPERSONIC_ASSERT` and `SUPERSONIC_VERIFY` (`core/Assert.hpp`) without `NDEBUG` only, so a Debug build checks them; `ON` in every configuration, `OFF` in none. `SUPERSONIC_ENSURE` is in every build. A run's `--fail-on-ensure` makes a failed one a non-zero exit |
| `SUPERSONIC_ENABLE_VALIDATION` | `AUTO` | `ON`, `OFF` or `AUTO`. `AUTO` requests the validation layers on Debug only; `ON` validates in every configuration (CI's Release validation leg), `OFF` in none. A missing layer is a loud warning, not an error |
| `SUPERSONIC_SHADERS_INTO_SOURCE` | OFF | Matters only for a shader compiler that is NOT the pin (`assets/shaders/compiler.pin`): by default the `Shaders` target then writes into `<build>/shader-scratch/` instead of `assets/shaders`, with a status line saying so; ON restores writing its bytes into the source tree. The guard is on while `assets/shaders/shaders.lock` has rows, which it has had since 28 December 2026 (see Shaders below) |
| `SUPERSONIC_UTF8_MANIFEST` | ON | Windows only: every executable that links `SupersonicCore` carries `cmake/windows/supersonic-utf8.manifest`, which makes its ANSI code page UTF-8 (Windows 10 1903 and later), as the engine's strings are |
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
subproject build would define twice. `tools/check.sh options` holds the claim: `tests/subproject/CMakeLists.txt`
is a game's `CMakeLists.txt` in a few lines (`add_subdirectory` of the engine with no `SUPERSONIC_*` option) that fails the
configure if the engine made an editor, a plugin, an engine suite or `SupersonicHeadless` for a game that did not ask, builds
one suite through `supersonic_add_test` (`tests/subproject/suite/subproject_probe.cpp`) with, where there is a GLSL compiler, a surface shader of a game's built by
`supersonic_add_surface_shader` (HK9; NOT CHECKED without one) and runs it; a second configure asks for the
headless program and must get it, and a third asks and tells the probe it expects none, which must FAIL with the probe's own words. A CMake cache remembers an option's
value from the first configure of a tree, so a tree kept from an earlier run would hide a default that had become ON; every configure of those trees therefore starts with
`-USUPERSONIC_BUILD_*` (before any `-D`, which a later `-U` would drop), and `tests/subproject/cache-control` is the control that shows the hazard real and the arguments effective.
The probe's suite runs with `ctest --no-tests=error`, so a suite that was no longer registered fails and does not read "No tests were found" and pass.

### Test

```bash
ctest --test-dir build -C Debug --output-on-failure
```

153 suites. Rather than repeat the list here - the copy that used to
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

**A driver bug `test_device` reports.** On Mesa 26.2.4 to 26.2.6 it fails two pipeline cache checks on llvmpipe, so
`tools/check.sh build`, `asan`, `device` and `validation` fail there: that driver writes the 32-byte cache header and
reports 20 bytes. It is Mesa's bug, fixed in 26.2.7 and 26.3.0, so update Mesa; the checks stay as they are.

**A suite that hangs costs one test, not the job.** Every engine suite has a 300-second
`TIMEOUT` (`test_netproof` has 600, because its two- and three-player runs go over real sockets, and `test_crowd` and `test_ai` 900, because their runs take minutes in a Debug build with checked iterators: 422 s and 442 s measured with GCC's), and under MSVC Debug the harness (`tests/TestHarness.hpp`, `noModalDialogs`, run
by `TEST_MAIN`) turns a CRT assertion - including the checked STL's "vector subscript out of
range" - into a message on stderr and exit code 3. Before that it opened a modal dialog and
waited for a click, and one such assertion held a CI job for 86 minutes. A program that does
not use `TEST_MAIN` (the editor, a game's own `main`) still shows the dialog. The Linux
sanitizer build compiles with `-D_GLIBCXX_ASSERTIONS` for the same reason: an out-of-range
subscript is an abort there too, not silence.

**A suite leaves nothing in the temp directory.** One that writes under `std::filesystem::temp_directory_path()` declares
`const ::test::OwnTempFolder ownTemp("name");` as the first line of `runTests()` (`tests/TestHarness.hpp`): the temp
directory is then a folder of the suite's own for the run, removed at the end, and kept, with its path printed, when a check
failed.

Beside those, `test_simdriver`, `test_hotreload`, `test_inputmap`, `test_json`, `test_netsock`, `test_netproof`, `test_savegame`, `test_userdata`, `test_packaging`, `test_exportpreset`, `test_assetio`, `test_scripts`, `test_textshaping` and `test_orderindependence` can end **Skipped** (exit 77, a `SKIPPED:` line, `SKIP_RETURN_CODE 77`), because a leg each holds cannot run in every tree (`test_activation` was one more until S10: its leg that watches a switched-off source's voice stop now runs on a headless audio engine, so it passes on a machine with no sound card, and keeps `SKIP_RETURN_CODE 77` for a leg that cannot run): `test_simdriver` without `GameScripts` beside the test binary (the build copies the plugin there when the plugin is built: `SUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF` trees have none; `test_savegame` too, for its camera-demo case), `test_scripts` without it too (its sample-plugin case), `test_textshaping` where there is no `libfribidi.so.0` to compare the engine's tables, shaping and order with, or no `dlopen` (Windows), `test_hotreload` as a privileged user (root writes into a read-only folder, so the watching path cannot be tried against one) and always on Windows (a folder's read-only attribute does not stop a file being made in it), `test_userdata` where a fault it injects cannot be made (its own header says which), `test_packaging`, `test_exportpreset` and `test_assetio` where a symlink cannot be made (Windows without Developer Mode), `test_orderindependence` on a C++ library that is not libstdc++ (Windows: MSVC's), where the order the contact tracker lists Exit events is that library's and the digest that holds it was recorded with libstdc++ (the same digest with the Exit events sorted is checked everywhere), and `test_inputmap`, `test_json` and `test_savegame` on a machine with no locale whose decimal point is a comma (the leg of each that shows its writer or reader says a point whatever the locale says: `localedef -i de_DE -f UTF-8 <dir>/de_DE.UTF-8` and `LOCPATH=<dir>` make one without installing anything). `test_netsock` and `test_netproof` where no UDP socket can be had on 127.0.0.1 or the loopback does not carry a datagram (a network namespace with it down; each says so on its own `NOT CHECKED` line, and a leg that needs the socket is the only one skipped). `test_audio`, `test_audiospatial` and `test_audiotransport` end Skipped where a leg needs a machine with no audio device and one opens (`test_audio` also where its oversized file cannot be made). Everything else they check passed; the line says what did not run. A suite does it through `::test::notChecked(what)` in `tests/TestHarness.hpp`.

Two more tests are listed beside them and are not suites. `test_shaderlock` holds the shader build path's tool to what it
promises (see Shaders below): a `cmake -P` script, `tests/shaderlock/run_shaderlock_test.cmake`, that needs neither a GPU
nor a glslc. What its compiler legs need from a compiler is a stand-in built beside it
(`tests/shaderlock/fake_glslc.cpp`), and every tree it works on is a copy under its scratch directory. A run that leaves a group out (no stand-in given, no git, a machine that cannot make a symlink) ends with a `SKIPPED:` line
and ctest lists it as **Skipped**, never as a pass; a `-DFAKE_GLSLC` that names a file that is not there (a build of a
subset of the targets) is a failure. It works in a folder `w` of its own inside `-DWORK`, which it empties first, and removes nothing
else there; it also refuses a `-DWORK` that is, or holds, the checkout. Like `scratch`'s own guard, that refusal
follows symlinks and junctions with the tool's own walk and not with CMake's realpath, which on Windows (3.31.6) follows
neither. It was run under CMake 3.20.5 (the floor), 3.28.3, 3.31.6 and 4.3.1, on Linux. The other, `test_reporttext`, is the
Android crash report's wording, which is Java (`tests/java/`). It needs a JDK, not a
compiler: `cmake` looks for `javac` and `java` in `JAVA_HOME`, then on `PATH`, when it
configures. Without them (or with a `javac` or `java` that does not answer `-version`,
like the stubs macOS is reported to ship, not tried on a Mac here) ctest lists it as
**Skipped** and its output says why
(`SKIPPED: test_reporttext needs a JDK ...`); that is the wording not checked on this
machine, not a pass. A JDK that answers `-version` and then cannot compile or run it is
a failure.

```bash
ctest --test-dir build -R 'test_reporttext|test_shaderlock' -V     # the two, with their pins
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

What it prints at the end is `[Profiler]` (CPU zones, median and worst), `[Counts]` (what the frame drew),
and `[Sim]` (what the simulation did: bodies by kind, broad-phase pairs, contact points, transform and
animation work, scripts run; `core/SimCounts.hpp`), each as "Name: median (worst N)" with a row left out when it
was zero all run. `[Counts]` has a `Dropped draws` row when the renderer refused any draw because an
instance buffer was full, and after it `UI image uploads`, `UI upload bytes` and `UI uploads waiting` when a run
updated a HUD image (`UIImageStore::Update`; HK13), `Depth prepass draws` when something asked for the scene's depth (HK6), `Skinned dropped`,
the levels of detail, `Surface shader fallbacks` and `Particle runs` when a frame had one (HK1, HK3, HK9, HK14), and last `UI element visits` when
the scene has a HUD (HK15: how many elements the HUD's draw loops examined, each element once a frame whatever its layer). The text is made by pure
functions (`core/RunReport.hpp`), held by `test_speed`.

Note that a plain `--frames` run sits in edit mode, so it exercises only the
half of the engine that draws: no physics steps, no script runs, no particle
moves. Passing `--scene` enters Play as well as loading the file, so a check
that wants the simulation running has to pass one. That coupling is a side
effect of the condition packaged games use rather than a designed flag, so do
not rely on it without reading `SupersonicApp.cpp` first. `--screenshot` captures the composited image - the same one the
viewport shows, already tone-mapped and encoded - so a rendering change can be
looked at rather than only reasoned about.

A `--frames` run that is not a packaged game and takes no picture also checks
itself half way: it drops a texture and a mesh that are live, makes two materials
half transparent and one emissive, so that the deferred destroy, the blended pass
and the bright pass run under validation (the `[SelfCheck]` lines). A run that
takes a picture (`--screenshot`, `--screenshot-ui`) still drops the two assets and
leaves every material as the scene has it: the picture is of the scene.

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

`--shadow-maps <sun>[,<lamps>]` (HK5) is the manifest's `shadowMapResolution` and `lampShadowMapResolution` for one run, 16 to 4096 texels
a side (one number: every map), for measuring what a size costs with `--gpu-timers`. It does not stop a game asking for other sizes while it
runs (`ShadowQualityControl`), so measure with a game that applies no saved ones.

`--shadow-casters <points>[,<spots>]` (HK8) is the manifest's `shadowCasterBudget` for one run, 0 to 4 of each (one number: both kinds): how many
point lamps and spot lamps may cast a shadow, a lamp past the number shining without one. The sun's four cascades are not part of it. The lamps'
maps are made for the number (none: a 16-texel placeholder), so a smaller budget costs less memory and fewer depth passes.

```bash
# Where the GPU's time went, per pass, and names for a capture tool. Both are off unless asked.
./build/Debug/SupersonicEngine.exe --hidden --frames 120 --fixed-step --gpu-timers --debug-labels \
    --scene assets/scenes/MainScene.scene
```

`--gpu-timers` (or `GameManifest::gpuTimers`) writes a timestamp between the passes of every frame and prints a `[Gpu]`
block at the end of a `--frames` run: one row per pass (Shadow, Scene, Post, Overlay, UI, and the Total) as "median ms
(worst ms on frame N)", over the frames whose read came back (a read is of the frame two before it, so a run of 120
frames has 118). The perf readout gets a fourth line, the perf log line a `, gpu 8.2 (scene 6.1, shadow 1.2, post 0.9)`
segment before its suffix, and the editor's statistics panel a GPU section, each only when a read came back and each
marked as not the frame's time. A device whose graphics queue cannot stamp says so in one log line and prints a `[Gpu]` block
that says it read nothing. On lavapipe the numbers are a software rasteriser's time: the plumbing is checked, nothing else.
`--debug-labels` (or `GameManifest::debugLabels`) names every pass with a `VK_EXT_debug_utils` label for RenderDoc, Nsight
and AGI, gives the engine's images and buffers names (`VulkanDevice::Name`), and asks the instance for the extension only if the loader offers it; it is off by default because the extension
reaches a shipped phone's instance creation, and it is on whenever the validation layers are (they want the extension), so a
validated run labels every pass. The layers flag an end with no begin and do not call a region left open an error, so that the
regions nest is counted by `test_gpupass`, not by a validated run. Neither changes a pixel.

```bash
# The physics world, drawn over the picture: every collider's shape, joint anchors and hinge limits, the last tick's contacts.
./build/Debug/SupersonicEngine.exe --hidden --frames 120 --fixed-step --scene assets/scenes/MainScene.scene \
    --debug-draw colliders,joints,contacts --screenshot shot.png
```

`--debug-draw <list>` takes `colliders`, `joints`, `contacts`, `hitboxes` (HP7: the zones bound to skeletons) and `ai` (HS9: the unit AI's agents, `core/AiDebug.hpp`) in a comma list, or `all` (repeated, the lists add up; an empty or unknown
word is refused with the flag's name). Each is a switch of `DebugDrawSettings` (`core/DebugDraw.hpp`), which lives in the registry's context
and is bound to the editor's View > Debug Draw menu: a view option, in no scene and in no hash. Colliders are drawn by what the solver collides
as (the colour is the class: level geometry, awake, asleep, kinematic, trigger, joint, contact; the owner chooses the palette) and by default
THROUGH geometry, in a list drawn with the depth test off, so an outline shows inside the opaque mesh it belongs to; a contact is an arrow
along its normal from about the middle of where the two colliders' bounds overlap (approximate until the solver reports the point). A
`--frames` run with any switch on prints a `[DebugDraw]` block after the others, rows for the classes that were on ("Collider lines: median
(worst N)") and, with contacts, `Frames with contact lines: N of M`; with none on, nothing is printed and nothing is drawn. `tests/smoke/debugdraw_30hz.scene`
(a tick every other frame at 60 frames a second, a trigger overlap on every tick) is the run that shows the contact view does not blink on the frames
between ticks, and `tools/check.sh validation` requires N of at least M minus 2 on it.

```bash
# The editor's Collider tool (key C, S22b) on the REAL window, with nobody at the mouse: a program that runs the editor with the tool on and one of four colliders
# it adds selected, so that --screenshot-ui shows the outline and the handles through ImGui's own Vulkan backend. A hidden window has no pointer, so this shows
# the tool at rest; dragging is a person's (docs/planning/2026-12-06-s22b-local-handoff.md has the checklist).
SUPERSONIC_COLLIDER_HOST_SELECT=capsule xvfb-run -a -s "-screen 0 1600x900x24" build/tests/collider_tool_host \
    --hidden --frames 12 --fixed-step --window 1600x900 --screenshot-ui shot_ui.png
# SUPERSONIC_COLLIDER_HOST_SELECT=box|sphere|capsule|volume|none, SUPERSONIC_COLLIDER_HOST_TOOL=collider|transform (the control), SUPERSONIC_COLLIDER_HOST_ORTHOGRAPHIC=1
```

`tests/collider_tool_host.cpp` is built with the suites and is not one. The tool's arithmetic and its ImGui layer are `tests/test_collideredit.cpp`, which needs no window and no
device; the host is for the one thing that suite cannot say, that the tool draws on the real window.

```bash
# The editor's placement tools (S23) on the REAL window, with nobody at the mouse: a program that runs the editor on a small scene with the XY grid on, a gizmo placed on
# a selected entity, and a camera in one of the six axis views, so that --screenshot-ui shows the grid and the gizmo's handles. It prints how many grid lines the editor
# emitted in its last frame (`[PlacementHost] scene=2d gridLines=18`): above 0 in a plane view of the 2D scene with the grid on (18 at 1600x900 in the default layout; the count follows the viewport's size), 0 in Play, with the grid off and in every view that is not a plane view.
SUPERSONIC_PLACEMENT_HOST_SCENE=2d SUPERSONIC_PLACEMENT_HOST_VIEW=front SUPERSONIC_PLACEMENT_HOST_SELECT=marker xvfb-run -a -s "-screen 0 1600x900x24" build/tests/placement_host \
    --hidden --frames 12 --fixed-step --window 1600x900 --screenshot-ui shot_ui.png
# SCENE=3d|2d|none (none loads nothing: the Play control, with --scene), VIEW=front|back|left|right|top|bottom|perspective, ORTHOGRAPHIC=1|0, GRID=on|off, SNAP=1, SPACE=local|world,
# PIVOT=origin|center, TOOL=translate|rotate|scale, SELECT=none|marker|crate|volume (each with the prefix SUPERSONIC_PLACEMENT_HOST_)
```

`tests/placement_host.cpp` is built with the suites and is not one. The rules (snapping, pivots, the axis mask, the camera's arithmetic, the grid's lines, the drop point) are
`tests/test_camera.cpp`, which needs no window and no device; the host is for what that suite cannot say, that the grid and the gizmo draw on the real window and that Play and a
packaged game draw no grid. A hidden window has no pointer, so a drag, an orbit, a wheel and a drop are a person's ([docs/planning/2026-12-19-s23-local-handoff.md](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-12-19-s23-local-handoff.md)). It exits non-zero on a
validation error or a capture it owed and did not write, and prints the clean-exit line only when the validation layers were loaded (a Release tree leaves them off).

```bash
tools/verify-placement-host.sh --exe build-check/release/tests/placement_host     # five runs of the host at 1600x900, in a scratch project folder (the checkout's imgui.ini is never touched): the grid's line count above 0 where it must be drawn and 0 where it must not, and the Play control's run really in Play, with eight controls that must fail
```

`tools/verify-placement-host.sh` holds the one statement of `EditorLayer::BuildUI` that decides when the editor emits the XY grid (editing, not Play, the toggle on, a plane view), which no suite can run. It does not compare the picture (the statistics overlay prints the frame time, so two runs differ in that corner), so what the gizmo draws is the handoff's eyes check. It is not part of `tools/check.sh`; NOT CHECKED (exit 77) without a display or `xvfb-run`.

```bash
# The editor's Input Map panel (S12, stage D) on the REAL window, with nobody at the mouse: a program that runs the editor with the panel open on a map, so that
# --screenshot-ui shows it through ImGui's own Vulkan backend. A hidden window has no pointer, so this shows the panel at rest (and, with LISTEN=1, its prompt).
SUPERSONIC_INPUTMAP_HOST_LISTEN=1 xvfb-run -a -s "-screen 0 1600x900x24" build/tests/inputmap_panel_host \
    --hidden --frames 12 --fixed-step --window 1600x900 --screenshot-ui shot_ui.png
# SUPERSONIC_INPUTMAP_HOST_FILE=<map> (default assets/input/default.inputmap), SUPERSONIC_INPUTMAP_HOST_LISTEN=1, SUPERSONIC_INPUTMAP_HOST_PADS=1 (the Pads section open),
# SUPERSONIC_INPUTMAP_HOST_FAKE_PAD=1 (a pad of the host's own in the snapshot; not with --hidden, and with a --scene so that Play runs: that picture shows the monitor's sticks)
```

`tests/inputmap_panel_host.cpp` is built with the suites and is not one. The panel's rules and its ImGui layer (one headless frame) are `tests/test_inputmap.cpp`;
the host is for the one thing that suite cannot say, that the panel draws on the real window. Delete `imgui.ini` (git-ignored) first: a panel's first position is remembered there.

```bash
# A level change on the REAL window with nobody at the controls (X4, step 6): MainScene, then a second level of 24 cubes with a 1024 x 1024 picture each, asked for at tick 240,
# read ahead by SceneManager::Prepare at tick 60 or not (SUPERSONIC_LEVEL_HOST_PREPARE=1 or 0). One `[LevelHost]` block at the end: the frame times, the frame the level appeared in and the three after it, the decode cache's counts.
SUPERSONIC_LEVEL_HOST_PREPARE=1 xvfb-run -a -s "-screen 0 1600x900x24" build/tests/level_change_host \
    --scene assets/scenes/MainScene.scene --frames 420 --fixed-step --window 1280x720
# SUPERSONIC_LEVEL_HOST_PICTURES=24, _SIZE=1024, _CLIP=<a .mp3, .ogg or .flac>, _PREPARE_AT=60, _LOAD_AT=240, _DIR=level_host_assets (written under the working directory and removed when it ends)
```

`tests/level_change_host.cpp` is built with the suites and is not one, and asserts no time: the suites hold that a prepared level loads at the tick that asked for it, that the registries take a finished decode and that the upload budget is counted (`tests/test_sceneload.cpp`, `tests/test_assetprefetch.cpp`); the host is for the one thing they cannot say, whether the change hitches on a real GPU, which a person looks at with the two runs side by side. The cache is off under `--hidden`, `--headless` and `--replay`, so `Prepare` is a dry run there. Lavapipe's frames are 150 to 250 ms: it shows that the host works, never a hitch.

```bash
# HUD images rewritten every frame on the REAL window (HK13): the frame time, the [Gpu] UI row and the [Counts] rows with and without the updates; SUPERSONIC_HUD_HOST_SIZE=256,
# _COUNT=1, _UPDATE=1 (0: the control), _MIPS=0, _DRAW=0 (32: a shrunk picture, with and without mips). It builds against the tree before HK13 too, for the "before".
xvfb-run -a -s "-screen 0 1600x900x24" build/tests/hud_update_host --scene assets/scenes/MainScene.scene --frames 600 --window 1280x720 --gpu-timers
```

`tests/hud_update_host.cpp` is built with the suites and is not one, and asserts no time: `test_gpupass` holds that an update waits on nothing and reaches the screen; the host is for what a
software device cannot say, what the updates cost a real GPU, and for a person's look at the mips.

```bash
# A minimap on the HUD (HS13): a procedural terrain baked once, a team's fog, 300 units as dots and the camera's outline, composed every 6th frame. Run it as a packaged game
# (a copy beside a game.manifest saying "Game": true), because the editor draws the HUD in its viewport panel. In a shown window a click on the minimap moves the camera.
xvfb-run -a -s "-screen 0 1280x1024x24" <copy>/minimap_host --scene assets/scenes/MainScene.scene --frames 120 --fixed-step --window 960x540 --screenshot-ui shot_ui.png
# SUPERSONIC_MINIMAP_HOST_SIZE=256, _PERIOD=6, _UNITS=300. One `[MinimapHost]` line: the median and worst time of a composition and of an upload.
```

`tests/minimap_host.cpp` is built with the suites and is not one, and asserts no time: `test_minimap` holds every picture and mapping; the host is for a person's eyes on the picture, the click, and
what a composition and an upload cost a real machine.

```bash
# A strategy view (HS5, HS6, HS7, HS11, HS12, HS19, DrawPath): a terrain with a walled gap, two teams, the RTS camera, selection by tap and marquee, orders, formations, routes,
# crowd avoidance and, on request, fog of war. A packaged game whose world the layer builds, so it reads no scene and needs no copy beside a manifest.
xvfb-run -a -s "-screen 0 1280x1024x24 -noreset" build/tests/strategy_view_host --window 1280x720
# LMB tap: select (double: all of a kind on screen; Shift adds or removes); drag: pan; hold then drag: marquee. RMB click: order; drag: turn. WASD, arrows, edges, wheel, middle drag: camera.
# Z X C V B: line, column, wedge, box, circle; N break, M reform, F formations off or on, G crowd; K cross, L one point, J gap; R routes; T marquee as lines or HUD; U other team;
# Y fog drawn; H HUD off and on (the "Select blue" button goes with it); Ctrl+1..9 and 1..9: groups.
# SUPERSONIC_STRATEGY_HOST_AUTO=1 (orders by the tick's count, so --record and --replay reproduce them; the pointer's orders are not recorded), _FOG=1 (vision, an overlay, hidden
# enemies, one shooting from inside the fog), _STRESS=1 (with FOG: a 256 x 256 grid and 300 more watchers), _DRAG=1 (a marquee held for a picture), _SHAPE=<line|column|wedge|box|circle> (the formation
# the AUTO order uses). One `[StrategyHost]` line.

# A player's view (HP10, HP2, HP3, HP4, HU18): a room, a walking body with PlayerAimSystem, a recoil pattern and camera feel, a weapon drawn by a second camera with view sway,
# shots with a muzzle flash, shell casings and decals, and a scope that is a third camera's picture. A packaged game, as above.
xvfb-run -a -s "-screen 0 1280x1024x24 -noreset" build/tests/player_view_host --cursor-mode locked --window 1280x720
# Mouse or right stick look; left button or right bumper fire; right button or left bumper scope; WASD or left stick walk; P, Escape or Start pause; I invert pitch; V view sway;
# O the weapon clips into walls; L decals at 6 m or not at all. SUPERSONIC_PLAYER_HOST_AUTO=1 (walks, turns and fires by itself), _INTERPOLATE=1, _RIG=1 (a FirstPerson camera rig).

# A menu to drive with a pad and the keyboard (S14): buttons, a slider, a text field, one named neighbour, and a cube that the left stick or WASD moves while no focus ring shows.
xvfb-run -a -s "-screen 0 1280x1024x24 -noreset" build/tests/menu_host --window 1280x720

# One peer of a match of turns as a process (HS16): a SimulationHost, a real UDP socket, the handshake and a TurnSession. No display. Two terminals on one machine:
SUPERSONIC_TURN_ROLE=host SUPERSONIC_TURN_PORT=47000 build/tests/turn_peer_host
SUPERSONIC_TURN_ROLE=join SUPERSONIC_TURN_PEER=127.0.0.1:47000 build/tests/turn_peer_host
# Type a line and press Enter: p pause, r resume, f faster, s slower, m <x> <z> send your units, k <slot> drop a player (the host), q quit. SUPERSONIC_TURN_BIND is the host's and the
# joiner's LAN address for two machines. The file's header lists the rest (_PLAYERS, _TICKS, _LINK, _DROP_MS, _DROP_AI, _BOT, _CORRUPT and the others).

# A data asset read in a tick (HU16): record on one machine, replay on another; no display. A changed file diverges and is named.
build/tests/data_tick_host --scene assets/scenes/MainScene.scene --frames 600 --record data.replay
build/tests/data_tick_host --scene assets/scenes/MainScene.scene --replay data.replay

# Ragdolls (HP8, rows BK.HP8.02 to .05): a floor and a humanoid walking under a Simulated animator, pushed over, partly limp while the legs walk, killed mid-flinch, and ten
# or twenty of them. A packaged game, run from the repository root (it reads tests/fixtures/humanoid, which tools/make_humanoid.py writes).
xvfb-run -a -s "-screen 0 1600x900x24" build/tests/ragdoll_host --window 1280x720
# The keys are on screen: 1 push (H hard), 2 arm limp, 3 upper body limp, 4 let go, 5 die, F flinch, 6 capsule on a parent, 7 ten, 8 twenty, 0 start over, L keepLimbsOutOfLevel,
# G definition file, C corridor, K lift, B colliders, Z slow, P pause. SUPERSONIC_RAGDOLL_HOST_AUTO=1 (with --hidden --fixed-step --frames 2900) presses them itself.
# One `[RagdollHost]` line.

# The AI debugger in front of the real window (HS9, and the HS8 AI it runs on): six walkers with a panel open. A --scene is needed, since a layer's ticks run in Play.
xvfb-run -a -s "-screen 0 1600x900x24" build/tests/ai_debug_host --scene assets/scenes/MainScene.scene --debug-draw ai
```

`tests/strategy_view_host.cpp`, `tests/player_view_host.cpp`, `tests/menu_host.cpp`, `tests/turn_peer_host.cpp`, `tests/data_tick_host.cpp`, `tests/ragdoll_host.cpp` and `tests/ai_debug_host.cpp` are built with the suites and are not ones, and
assert no time: the suites hold what the calls they make compute; these are for a person's eyes and hands, and the [local testing queue](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-12-05-local-testing-queue.md)
names them in the rows they show. `level_change_host` also takes `SUPERSONIC_LEVEL_HOST_SKY=1` (BK.S21.02): the first level is given an HDRI and the next one another, with a reflection
probe (run it packaged, as `tools/verify-prefetch-host.sh` does, to see it as a game, and with no `--frames` or `--fixed-step`, either of which bakes the sky on the main thread), and `_ROUNDS=<n>` with `_BUDGET_MB=<n>` (BK.HU13.04): the two levels by turns under a scene load budget,
with the longest frame at each change.

```bash
tools/verify-turn-udp.sh --exe build-check/release/tests/turn_peer_host [--ticks 600]   # two processes over 127.0.0.1: equal hashes plain and behind a wifi simulator, a corrupted one found at tick 201, a killed joiner dropped
```

`tools/verify-turn-udp.sh` is the turns' counterpart of `tools/verify-net-udp.sh`, with its own judge controls run first; NOT CHECKED (exit 77) where no UDP socket can be had. It is not part of `tools/check.sh`.

```bash
# How frames reach the screen, a ceiling on the frame rate, and the pointer a run starts asking for.
./build/Debug/SupersonicEngine.exe --hidden --fixed-step --frames 60 --present auto,vsync   # one switch mid-run
./build/Debug/SupersonicEngine.exe --hidden --window 640x360 --frames 601 --max-fps 60
./build/Debug/SupersonicEngine.exe --scene assets/scenes/MainScene.scene --cursor-mode confined
```

`--present <p>[,<q>]` starts with `auto` (today: Mailbox where the surface offers it, else FIFO), `vsync`, `adaptive`
(FIFO-relaxed, else FIFO) or `uncapped` (Immediate, else Mailbox, else FIFO); the swapchain logs every mode the surface
offers and the one it used (`Present modes offered: ... Asked uncapped, using Immediate.`), with a fallback named when the
surface lacks the asked mode. With a second word it switches to it ONCE, by the path a game's `SetPresentPreference` takes:
a `--frames` of at least 6 is needed, and the switch is made at the first frame at or after a third of the run that owes
no capture and is not the half-way frame, because the frame a rebuild happens in is not drawn (so `--screenshot-every`
still writes every file it owes, and exactly one extra `Swapchain recreated` line is the proof; `--screenshot-every 1` leaves no such
frame and is refused with the switch, not run to a clean exit that tested nothing). `--max-fps <n>` limits
the frame rate to n (0 or 15 to 1000: a floor of 15 because 10 Hz is the longest frame the simulation is shown), with a
sleep at the END of every iteration (never inside a tick) to a calibrated guard before the deadline and a short yielding
spin to it, so a frame ends late by a clock read and never early; a `--frames` run that had a limit prints one line, `Frame limit 60
Hz: 601 frames in 10.096 s from the first frame to the last, mean 16.826 ms, calibration 0.32 ms, spinning no`, with a span of at
least (frames - 1) / limit (the first frame waits for nothing). Under `--fixed-step` only `--max-fps` limits (a game's own limit is
ignored with one line, so captures and replays do not slow to real time). The calibration and a machine whose sleeps are too coarse
(which spins instead, and says so) are logged. `--cursor-mode <normal|hidden|locked|confined>` is the cursor request the run starts
with: an initial request and not a pin, held only while the window is focused and the host (the editor between plays) does not hold
the pointer, and replaced by any later request of a game or a script. Whenever the mode is not Normal the engine owns the pointer's
shape (ImGui is told not to write it), and a run in which something else changed the window's cursor mode logs `The cursor mode was
changed behind the engine's back` once and its total at the end. A hidden window has no focus, so under `--hidden` the cursor mode never takes hold (the present mode and the limit do);
a windowed packaged game under Xvfb does have focus, and `tools/check.sh validation` runs one that way with `--cursor-mode hidden` and
`confined` and fails unless each logs its request, takes hold and is never changed behind the engine's back.

```bash
# No sound at all: the audio engine runs headless (a mixer with no device, pumped by the frame's delta). Voices still start and finish.
./build/Debug/SupersonicEngine.exe --hidden --no-audio --frames 300 --fixed-step --screenshot shot.png
```

`--no-audio` (S10) is what keeps a capture on a desk in use silent: `--hidden` suppresses the window, the focus and the live input and
never the sound. The engine is built with `AudioEngineOptions::headless`, so every voice call works exactly as with a device and nothing
is heard; audio is outside the state hash and the replay format, so it changes nothing a run computes. It is accepted beside
`--headless`, which has no audio at all and where it changes nothing.
`tools/verify-no-audio.sh --exe build-check/release/SupersonicEngine` (run by `tools/check.sh frames`) holds the one line that reads the flag: the run with it
logs `[AudioEngine] headless (no device).` and exits 0, the run without it does not log that, and three stand-ins (one that logs the line and exits 1, one that
logs nothing, one that always says it) must each fail a check first; NOT CHECKED, exit 77, with nowhere to open a window.

`--hidden` is for a capture on a desk somebody is using. Nothing in it shows,
focuses or resizes the window: the manifest's `Fullscreen` key and its fitted
window are skipped, every `WindowControl` request a game makes is dropped (a
restore or a maximise would show it), and a fatal error goes to stderr and the
log rather than to a message box. It reads no live input either: the pointer
position and every mapped pad (the four slots) are read from the OS whether or not the window has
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

```bash
# Text from the game's string tables (HU4): assets/lang/<language>.json, else the game manifest's "Strings" folder.
./build/Debug/SupersonicEngine.exe --scene assets/scenes/MainScene.scene --language pseudo
./build/Debug/SupersonicEngine.exe --check-strings assets/lang      # 0, 1 (problems) or 2 (cannot read); no window
```

`--language <tag|pseudo>` shows the tables in that language (or pseudo-localised English) over the system's language and the player's saved one; without it a run
that reads live input takes the system's (`core/Locale.hpp`) and a `--hidden` or `--replay` run takes English, so a capture does not depend on the machine.
`--check-strings <folder>` holds the tables of a folder against the `TextKey`s of `assets/scenes` and `assets/prefabs` (missing, unknown, placeholder and plural
findings fail; a key nothing shows is a note). A headless run draws nothing and loads no table.

```bash
# The HUD read from the right (HU5): mirrored for drawing and clicks alike; "language" follows the string tables' language.
./build/Debug/SupersonicEngine.exe --scene assets/scenes/MainScene.scene --ui-direction rtl
```

`--ui-direction <ltr|rtl|language>` is the manifest's `"UIDirection"` for one run (the flag wins); with neither the HUD reads left to right. Arabic and Hebrew letters are
joined and ordered, and Japanese wraps with kinsoku, whatever the direction (`ARCHITECTURE.md` section 10). The text tables are generated by
`tools/gen_text_tables.py --write src/core/TextTables.inc tests/TextAssigned.inc` under Python 3.13 (`unicodedata` 15.1.0); `tools/check.sh docs` holds them.

```bash
# What the sound did: an [Audio] block at the end of a --frames run (backend, voices, master peak and RMS, mix time, stream counters).
./build/Debug/SupersonicEngine.exe --hidden --frames 600 --fixed-step --scene assets/scenes/MainScene.scene --audio-stats
```

`--audio-stats` (S34) is refused beside `--headless`, which has no audio. With `--no-audio` the block says `backend headless`, so it is a
check of the plumbing and not of a device; `tools/verify-no-audio.sh` holds that. Without the flag nothing new is printed.

```bash
# What is resident: [Resources] blocks at each change of the loaded world, after each trim, and at the end of a --frames run.
./build/Debug/SupersonicEngine.exe --hidden --frames 300 --fixed-step --scene assets/scenes/MainScene.scene --report-resources
```

`--report-resources` (HU13) prints the textures, meshes, HUD pictures and whole clips resident (with what nothing loaded names), the two
budget pools, and each memory heap's figures (the driver's where `VK_EXT_memory_budget` is offered, an estimate where not). Refused beside
`--headless`. Unloading is never automatic: a game asks through `ResourceControl*` (`core/ResourceControl.hpp`) or a person presses
"Unload unused" in the editor's statistics panel. Without the flag nothing new is printed.

```bash
# The UI's named font faces (S13): a table of faces, each a list of font files, merged so a later file fills in what an earlier one lacks.
./build/Debug/SupersonicEngine.exe --hidden --frames 12 --fixed-step --window 1280x720 --fonts tests/fixtures/ui/fonts.json \
    --scene tests/fixtures/ui/ui_text.scene --screenshot-ui shot_ui.png
```

`--fonts <path>` names the table for one run (refused without a path); without it the manifest's `"Fonts"` key (relative to the game's folder) is read, then
`assets/fonts/fonts.json` when that file exists, and with none of them no face is defined and every label draws with the default font as it always did. The table is JSON,
`{"Fonts": {"body": ["fonts/Latin.ttf", "fonts/Japanese.ttf"]}}`, and its file paths are relative to THE TABLE'S OWN FOLDER. A packaged game (`manifest.isGame`) whose table cannot be
read or whose face file is missing stops at startup naming it; the editor logs it and draws the default. The faces are built into ImGui's atlas at the top of the frame
(`UIFonts::FlushPending` in `VulkanRenderer::NewImGuiFrame`), after the backend exists. `--headless` accepts the flag and ignores it. The fixtures `tests/fixtures/ui/fonts.json`
and `ui_text.scene` are the run above: subsets of DejaVu Sans Bold and IPAGothic (`THIRD_PARTY_LICENSES.md`), and its Arabic, written as presentation forms in the order read, is drawn right to left (HU5).
`tools/verify-ui-fonts.sh --exe build-check/release/SupersonicEngine` runs that scene through the real app seven ways (with the table twice and the same picture, without it and a different one, by the manifest key, a game whose table or face file is missing stopping at startup naming it, the editor logging and going on) with controls that must fail; `tools/check.sh frames` runs it.

### Exporting a game: `export_presets.json` (X5)

*File > Export...* in the editor runs a preset of `export_presets.json`, a file at the project root that a game commits (the
dialog writes a default one when there is none). A preset names its output folder and may set the program and library folder, the
startup scene, title, window, input map, UI font table, asset trees, excludes and whether a missing tree is an error. `"Pack": "game.sspk"`
(HU12) puts what would be loose under `assets/` and `cache/` into one pack of that name, which the manifest names and the game mounts. The export
is strict: it is refused, writing nothing, when it can see the result would be broken, and it removes what the previous export
of that folder wrote and this one does not (`ARCHITECTURE.md` section 9). "Package Standalone Game" reads no preset.
`SupersonicPack create <pack> <root> [<subtree>...]`, `list`, `verify` and `index` (the file list an APK's listing needs) work on packs by hand. Every
package also holds `licenses/`, the engine's licence texts (S33; `"Notices": false` leaves them out of a preset's export).

```bash
# The same export from a command line, with no window or Vulkan instance (the binary still needs the loader to start).
./build/SupersonicEngine --package dist/MainGame --package-scene assets/scenes/MainScene.scene
./build/SupersonicEngine --package dist/Release --preset Release     # export_presets.json in the working directory
```

A line with `--package` takes `--preset`, `--package-scene` and `--help` and nothing else (any other word is refused). stdout is one JSON
line (`ok`, `folder`, `files`, `bytes`, `skipped`, `notes`), the reason for a failure also on stderr; exit 0 packaged, 1 partial
(something was written), 2 refused (nothing was written). Without `--preset` it is the default preset, and needs `--package-scene`.

### Running with no window, device or audio at all: `--headless`

```bash
# A scene for 180 frames of virtual time, one verdict line. Needs no display, no GPU and (SupersonicHeadless) no Vulkan loader.
./build/SupersonicHeadless --scene assets/scenes/MainScene.scene --frames 180 --record session.replay
./build/SupersonicHeadless --scene assets/scenes/MainScene.scene --replay session.replay      # the recording ends the run
./build/SupersonicEngine --headless --scene assets/scenes/MainScene.scene --frames 180        # the same, but this binary needs the loader to START
```

`--headless` runs the simulation through a `SimulationHost` (`core/SimulationHost.hpp`) instead of a `SupersonicApp`: the same tick, the same frame phases
(`SimulationDriver::RunFrame`), the same startup, with no window, swapchain, renderer, editor, audio, job system, frame-clock animation or particles (an animator marked `"Simulated": true` does run, on the tick, HP5). It implies
`--fixed-step` 1/60 unless a step is given, needs `--frames <n>` or `--replay <file>` (nobody is there to close a window), `--record` needs `--frames`, and
`--window WxH` is accepted and is the virtual view a layer's `ViewportInfo` reports. It is refused, naming both flags, beside `--hidden`, `--fullscreen`,
`--windowed`, `--screenshot`, `--screenshot-ui`, `--screenshot-every`, `--vulkan-1-0`, `--compact-scene`, `--shadow-maps`, `--shadow-casters`, `--gpu-timers`, `--debug-labels`,
`--debug-draw`, `--present`, `--max-fps` and `--cursor-mode`; `--import-assets` is not refused by the parser (`SupersonicEngine`'s `main` runs the import on a line that parses and exits, so `--headless --import-assets` with no `--frames` or `--replay` is the usage error, exit 2; `SupersonicHeadless` refuses it with exit 2, since it runs a scene). It prints no `[Profiler]`, `[Counts]`,
`[Gpu]`, `[DebugDraw]` or `[Sim]` block, and `tools/speed.py` must not be pointed at it (its frame-clock animators and particles do not run, so its exact counts would
not hold).

What it prints and returns, which a script can rely on: the replay session's own lines first (`Replay reproduced N of M recorded tick(s) ...`, `Replay diverged at
tick T: ...`, the stall line), then ONE result line on stdout, exactly when the run reached its end,

```
[Headless] scene=assets/scenes/MainScene.scene step=0.0166666675 frames=180 ticks=180 recorded=180 hash=146038be260a03e0 result=ok
```

(`step` has the nine digits a float needs to come back through `--fixed-step <s>`; `recorded` is the ticks a recording holds, or `-`; `hash` is `StateHash::Compute` after
the last frame's last phase, the value a windowed final checkpoint would hold; `result` is `ok`, `diverged`, `stalled` or `short`). The exit status is **0** it ran and,
for a replay, reproduced (a `--frames` prefix of a recording counts, and stderr says which ticks it did not run); **1** it ran and did not pass: the replay diverged,
stalled, or ended SHORT (the game quit before the frames asked for, or before the recording's last tick: nobody is watching, so that is not a pass; a person closing the window
of a windowed replay still exits 0); **2** it never ran or died: a refusal after parsing (one line, `[Headless] <reason>`, and NO result line: no scene and not a game, a scene that did
not load, `Play` that failed, a replay that is missing or holds no tick, a recording that cannot be written, a scene whose ENABLED script is not registered (the app is silent about a disabled one), with `No script named '` in the line, a fixed step that is set and not in (0, 1] when the options skipped the parser),
an exception from the constructor, a layer's `OnAttach`, a tick or `OnDetach` (`[Headless] fatal: <what>`), and a command line the parser refused when `--headless` is among its arguments
(any other usage error is 1, as ever). With no `--frames` the recording ends the run, which equals the recorded run's frame count only for a recording made at one tick a frame:
the file records no frame step or count, so a replay is valid at the step it was recorded at, and the step used is printed.

It is a different program from the app in what it leaves out (the contract is in `core/SimulationHost.hpp` and ARCHITECTURE.md): a layer must `find<>` the ctx pointers the
window and the renderer publish (a headless host publishes none of them), and the script ABI's animation calls read as absent. The plugin is loaded in place, so two headless
processes beside one plugin write nothing and a read-only plugin folder works. A second live `SimulationHost` in one process (S26) shares the first's input bindings when it asks for the same ones (the same `InputMap`, game-or-editor mode and title) and is a `std::logic_error` naming bindings, thrown before it touches `Input`, when it asks for others (`Input` is process-global). What stays the process's: the `Application` quit latch (a quit by one host stops every host's `RunFrames`) and the `ScriptRegistry`, so the plugin's scripts belong to the host that LOADED the plugin and go when it goes (a peer, and a host that was refused or failed, take nothing of them).
The windowed app refuses the flag: a `SupersonicApp` constructed with it throws `std::runtime_error` as the first statement of its constructor, and a game's own `main` calls `RunHeadless(options, &manifest, attach)`. `RunHeadless` resets nothing the process owns (the quit latch, the `Input` statics, the script registry): a game that runs it twice in one process clears `Application::ClearQuitRequest()` and `Input::IgnoreLiveDevices(false)` between the runs, or the second ends at frame 0 as `short`.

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

A recording stops at what the reader accepts (2^22 ticks, about nineteen hours at
60 Hz, or 2^26 widget levels), or earlier with `--record-limit <ticks>` (needs
`--record`); the run goes on and the file holds what was kept, with the periodic
checkpoints and none at its end.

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

```bash
# A replay that disagrees: what the state is made of, entity by entity and field by field, at its first divergence; then the same
# tick from the machine that agrees, and a diff of the two (ARCHITECTURE.md 8e, "When a replay disagrees").
./build/SupersonicHeadless --scene assets/scenes/MainScene.scene --replay run.replay --state-dump there.dump
./build/SupersonicHeadless --scene assets/scenes/MainScene.scene --replay run.replay --state-dump here.dump --state-dump-tick 120
```

`--state-dump <path>` (HS17) is refused without `--replay` or `--state-dump-tick <n>`, which would leave nothing to write it;
`--state-dump-tick` writes it when the run stands at that tick, in any run (record, replay or a plain `--frames` run that plays),
and is refused without a path. Both work headless and windowed, and without them no output changes.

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
tools/check.sh docs           # the documented counts, the badge, the Testing table, every path a doc names, the shader pin, the golden tables, the tick's twenty step names (tools/verify-tick-steps.sh), the third-party notices (tools/verify-notices.sh), the Windows includes (tools/verify-windows-includes.sh: `NOMINMAX` before every `<windows.h>`) and the draw order (tools/draw_order.py)
tools/check.sh asan           # ASan + UBSan + LSan over every suite
tools/check.sh --help         # all of them: tsan, tidy, options, terrain, mingw, package, all
tools/check.sh package        # the engine's own project packaged by `SupersonicEngine --package` (S33, tools/verify-package.sh): refusals that write nothing, one JSON line whose file count is the manifest's, licenses/ there, two packages byte for byte equal, the packaged game and the same game in one pack (HU12) with one state hash and one picture, the packaged game run from an empty folder (NOT CHECKED without a display), with controls that must fail
tools/check.sh frames         # a scene rendered twice: the same picture, and a later frame differs; a subtree switched off (`"Active": false`) drawn byte for byte as the scene without it, and the control with it on differing (`tools/verify-activation.sh`); and a start that cannot succeed exits with its error (tools/verify-failed-start.sh), and the two startup paths no corpus line runs held to what the unmodified app printed (`tools/verify-startup-paths.sh`, below), and `--headless` handed straight to a `SupersonicApp` is refused with its sentence, exit 1, no hang (its `--forward-host` leg); and `--no-audio` read by the app (`tools/verify-no-audio.sh`, S10), and the UI font table through the real app (`tools/verify-ui-fonts.sh`, S13: loaded at startup, drawn in the faces, a game that lost its fonts stopped naming them), and the decode cache's windowed path (`tools/verify-prefetch-host.sh`, X4, below), and the app's background loading of environments (`tools/verify-background-environment.sh`, S21, below), and a picture from the editor being of the scene as it is (`tools/verify-capture-scene.sh`, below)
tools/check.sh corpus         # the 29 corpus lines run by the windowed trace host AND the headless one on one tree, every trace column but vp and asp equal, and every recording replayed across the two modes (the windowed half needs a display)
tools/check.sh options        # tests and plugin OFF, SupersonicHeadless there (MainScene's pin), and a game's view of the engine: tests/subproject
tools/check.sh headless       # the window-less run held by real processes, NO display needed (one control, (b) of the two-process leg, opens a window where it can: NOT CHECKED without one, a failure under SUPERSONIC_REQUIRE_DISPLAY=1): the four pins and K9 to K12 through SupersonicHeadless, two processes beside one plugin, the exit-code table, the link check (about fifteen seconds with the tree built)
tools/check.sh device         # the suites that need a Vulkan device (ctest -L device), and again with the capture labels asked for
tools/check.sh validation     # the same, and a rendered scene, with the validation layers PROVEN on
tools/check.sh fixtures       # the eighteen fixture scenes and the two reference scenes, twice each, against this GPU's md5s
tools/check.sh speed          # the four speed scenes: [Counts] and [Sim] held exactly to tools/speed/counts.json; ms only warned about
tools/check.sh bench          # physics_bench's four checksums (stacks, queries, chains, triggers), audio_bench's one and skin_bench's, held to the recorded ones, with controls that must fail; no display needed
tools/check.sh net            # two and three PROCESSES of tests/net_peer_host over real UDP on 127.0.0.1 (S26, round 3: tools/verify-net-udp.sh): the hash of every tick of MainScene equal (the plain pair also equal to the pinned oracle's trail), plain and behind a wifi LinkSimulator that is shown to have damaged datagrams, the negative control that must differ at its tick, and a recorded peer replayed by the same program with no socket; no display and no GPU; NOT CHECKED (77) with no UDP socket or none that carries a datagram, in any pair, a failure under SUPERSONIC_REQUIRE_NET=1
tools/check.sh terrain        # S25's two large terrain scenes, which no suite reads: their maps made by tools/make_heightmap.py, each run by SupersonicHeadless for 240 frames, held to the recorded content and state hashes (tools/verify-terrain-scenes.sh, with a control over another map); needs python3, NOT CHECKED without one
tools/check.sh mingw          # a MinGW `-fsyntax-only` pass over every unit and header with a `_WIN32` branch (tools/verify-mingw-syntax.sh): NOT MSVC, no link, nothing run; NOT CHECKED without MinGW (SUPERSONIC_REQUIRE_MINGW=1 makes that a failure); not in the default set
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

#### One random draw a statement (`tools/draw_order.py`)

```bash
python3 tools/draw_order.py              # src, tests, plugins and tools (tools/check.sh docs runs it, after its selftest)
python3 tools/draw_order.py selftest     # its controls: orders it must find, and ordered pairs it must not report
```

C++ does not say which argument of a call, or which side of `+` or `*`, is evaluated first. `wall(rng.below(10), rng.below(10))`
therefore builds one world under GCC 13 (the last argument's draw first, on x86-64) and its mirror under Clang 18, and every run
under either alone agrees with itself: `test_crowd`'s soak control and `test_formations`' pin failed under Clang for that reason
while GCC passed. Neither compiler warns. Give each draw its own statement; where a pin or a checksum was recorded under GCC,
keep GCC's order (check it in `-fdump-tree-gimple`, not by rule: of two operands of one operator GCC took the left first in one
place here and the right first in another). The braces of `Cell{a(), b()}` order the two draws inside them and not the draws of two
such arguments.

The check reads spelling and not types. What it takes for a generator: a name like `rng` or `random`; a variable declared as `Rng`,
`RandomStream`, `PresentationStream`, a standard engine, or a class of any file whose method takes a generator's step; in the same
file, a class, function or lambda that updates a `seed` or `state` it holds, or takes such a step on any member, capture or reference
parameter (`x ^= x << n`, `x += <large>`, `x = x * <multiplier> + c`); a lambda that hands out `n++`; `rand()`. It MISSES a generator
passed on under another name, a step written another way (through a helper, with a named constant) and a function of another file that
draws from a generator of its own, so a clean run is not proof: a build and run under Clang is the only full check. A line holding
`draw-order-ok:` and a reason is not reported.

#### The tick's twenty step names, held to the driver (HU17, C8)

```bash
tools/verify-tick-steps.sh              # ARCHITECTURE.md 8f's table against src/core/SimulationDriver.cpp (tools/check.sh docs runs it)
tools/verify-tick-steps.sh --selftest   # its seventeen controls: no table or section, a missing row, two rows swapped, a statement that is not there, on two lines, only in a comment (of four kinds), a source that moved, an unknown step, a statement no row quotes, and three that must not fail
```

The tick (`SimulationDriver::Simulate`) is twenty named steps in a fixed order: `contacts-clear`, `interp-begin`, `input-latch`, `input-phase`, `plan`, `events-begin`, `physics`, `clock`, `sprites`,
`contacts-fold`, `debug-contacts`, `tracker`, `layers`, `scripts`, `commands`, `events-end`, `interp-end`, `input-end`, `pace`, `load-break`. **They are the hook points a card or a change cites instead of a line of
`SupersonicApp.cpp`** (the tick is not there any more, and a line number is true for one commit): S1's "tracker before layers" moved `tracker` above `layers` and `contacts-fold` with it (the tracker is fed the list that step completes), so a layer reads THIS tick's contact events, S26's other input source is in
`input-phase` (S19's load lines are written and compared at frame scope, where the load is applied; `input-phase` only reports a listed load that the run never made), S6's events are `events-begin` and `events-end`, S7's dial is `plan` and `pace`. ARCHITECTURE.md 8f gives each name its function, what it is for and the statement that anchors it, plus the
frame's phases as one table (`Run` against `RunFrame`) and the three cadence findings (H1, H3, H7). The check holds that table to the source: one row a name IN THAT SECTION (a table-shaped row elsewhere in the document is not read), in the tick's order, each quoted statement on
exactly one line of `Simulate` once its comments are removed (`//`, `/* */`, `#if 0`), found in the rows' order, and every top-level statement of the tick's loop containing one a row quotes (a
step added without a row fails; a statement added inside a step's own block is the step's, and is not read). It reads spelling and order and never meaning (`if (false)` over a statement, or a step
whose function changed while its statement did not, passes), and `tests/test_simdriver.cpp` holds the same order as source-text markers (`driverPhases`, twenty-six of them: the twenty steps with
`input-latch` as two statements, and the frame's five around them) and by behaviour; an edit that moves a step on purpose edits the table in the same commit. Nine mutants of it are kept
(patches `c8-D1` to `c8-D9` beside [docs/planning/2026-11-29-hu17-mutants/README.md](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-11-29-hu17-mutants/README.md), each caught by `tools/check.sh docs` for its own reason).

#### `headless`: the window-less run, held by real processes (HU17, C7)

```bash
tools/check.sh headless                                   # builds SupersonicHeadless, the headless hosts, the engine and the plugin in the Release tree, then runs the four legs below
tools/verify-headless-link.sh build-check/release          # the link check alone (Linux only; NOT CHECKED, exit 77, elsewhere); --controls-only runs just its controls
tools/verify-headless-two-process.sh --exe build-check/release/SupersonicHeadless --windowed-exe build-check/release/SupersonicEngine   # --frames N, --scene S
tools/verify-headless-exit-table.sh build-check/release --engine     # 31 rows (23 without --engine); --selftest is its own control
```

It needs no display, no Vulkan device and no window, which is the point of it: it is the one claim of HU17 that survives a box where `replay` says NOT CHECKED. Four legs, in this order:

1. **The pins through `SupersonicHeadless`.** `tools/verify-replay.sh --headless` over MainScene, TimeStutter, RandomWalk, SignalDemo and (S18) AnimationDemo with the five pin sets `replay` uses (the values are written
   once, as `PIN_MAINSCENE`, `PIN_TIMESTUTTER`, `PIN_RANDOMWALK`, `PIN_SIGNALDEMO` and `PIN_ANIMATIONDEMO` at the top of `tools/check.sh`, and both steps read them), each plain and as a packaged game, and over K9 to K12 of the
   corpus (the parented collider, the interpolated worlds) through `sim_trace_headless` (`tests/sim_trace_headless.cpp`) with the pins `replay` gives the windowed trace host (`verify_corpus_pins`). Each run is the script's three
   steps plus BOTH corrupted-checkpoint controls (the last checkpoint, and tick 60), which must fail at their tick; a pin that moved is a bug and never a value to re-pin.
2. **Two processes beside one plugin** (`tools/verify-headless-two-process.sh`). Two copies of one MainScene run of 1,000,000 frames (about five seconds each) are started at once beside one
   `GameScripts`, and the folder is listed every 10 ms until both end: both must exit 0, BOTH MUST HAVE LOADED THE PLUGIN (`[HotReload] loaded GameScripts... with N script(s)`: a host that logs "failed to load" and
   goes on, as one does with MainScene, exits 0 with one hash and writes nothing beside a plugin it never opened), with the same `[Headless] ... hash=... result=ok`, and no `*.loaded*` or `*.staged` file may
   appear at any poll (the windowed app copies the plugin to `<stem>.loaded<pid>-<serial><ext>` and sweeps the copies of dead processes; a headless host loads it in place and writes nothing). **The folder's own
   modification and change times, to the nanosecond (`stat`), must also be what they were before the runs**, because a copy made and removed between two polls of 10 ms (copy, dlopen, unlink) is seen by no poll;
   a poll count under 25 (a faster machine ending sooner) is answered with four times the frames, up to three times, and only then fails. Every program runs under `timeout` (`SUPERSONIC_TWO_PROCESS_LIMIT`
   seconds, default 600; `gtimeout` where macOS has coreutils, and a note where it has neither), so a hung host fails with status 124 and does not hang the step. Its controls, run first: a planted
   `GameScripts.loaded7.so` must be seen by the poller; a file made and removed at once must move the folder's times and a plain listing must not; two runs of 100 and 101 frames must have different hashes, a refused
   line must fail the exit check and each control run must have loaded the plugin; a run beside a text file named `GameScripts.so` exits 0 with a hash and must NOT read as loaded; and, where there is somewhere to
   open a window, the windowed engine run in a folder of its own must have ITS copy seen by the same poller. **That last control (b) is NOT CHECKED without a display or `xvfb-run`, and under
   `SUPERSONIC_REQUIRE_DISPLAY=1` that is a FAILURE of the step** (the name `*.loaded*` is otherwise held by `test_hotreload` and by the plant alone).
3. **The exit-code table** (`tools/verify-headless-exit-table.sh`, which was `c6-exit-table.sh` among the mutants' files until C7). Thirty-one rows with `--engine` (23 without), each a real process: its exit status, a sentence of its stderr or
   stdout, and whether it printed the result line. It is the only gate on what a MAIN returns (`SupersonicHeadless`'s and `SupersonicEngine --headless`'s: a refused line is 2, `SupersonicEngine --bogus` stays 1, the
   branch comes before the engine's log sink so a headless run writes no `supersonic.log`); every suite reads `RunHeadless` and the parser, and none can read a main. `--selftest` runs the table against wrappers of the
   real programs (one that exits 1 where they exit 2, one that drops stderr, one that does nothing) and requires each to FAIL, and runs one row against a program that hangs, which must fail with 124
   in one second. Every row runs under `timeout` (`SUPERSONIC_EXIT_TABLE_LIMIT`, default 120 seconds), so a main that hangs, as the rows aimed at the stall guard would if it regressed, fails its row.
4. **The link check** (`tools/verify-headless-link.sh`, Linux only). `SupersonicHeadless`, `test_simdriver`, `sim_trace_headless` and `headless_probe_host` must: (1) NEED none of `libvulkan`, `libasound`,
   `libX11` (`readelf -d`); (2) have no undefined `vk[A-Z]*` or `snd_*` symbol, a weak one included (`nm -u`); (3) DEFINE no `glfw*`, `ImGui_ImplGlfw*`, `ImGui_ImplVulkan*`, `ImGui::`, `Supersonic::Window`,
   `Supersonic::VulkanRenderer` or `Supersonic::EditorLayer` symbol (`nm -C --defined-only`); and (4) the closure of `core/SimulationDriver.hpp`, `RecordingSession.hpp`, `SimulationHost.hpp`,
   `FrameTiming.hpp` and `HeadlessRun.hpp` (`c++ -std=c++20 -M`, with the include path of the compile database and not the precompiled header) must name nothing under the engine's own `src/renderer/`,
   `src/platform/` or `src/editor/` and no path containing imgui, vulkan or glfw. Four checks because GLFW and ImGui are linked STATICALLY (`SupersonicCore` is a static library): a pulled-in object DEFINES their
   symbols, so `nm -u` alone never lists them, and the shared libraries are visible only to (1) and (2). **Each has a control that must fail on `SupersonicEngine`**, which has all four (NEEDS `libvulkan.so.1`
   and `libasound.so.2`, 116 undefined vk and snd symbols, 381 `glfw` symbols and the window, renderer and editor classes, and the closure of `core/SupersonicApp.hpp` reaches 39 headers of
   `src/renderer/`, `src/platform/` and `src/editor/`, as measured at the S12 review pass: the number moves with the engine, and the link check prints the current one); each forbidden pattern is shown to match something there (a pattern that matches nothing cannot fail), `libX11` by a planted line because this tree's
   `SupersonicEngine` does not NEED it, and the third-party `entt/platform/` and `glm`'s `simd/platform.h` in the closure are shown NOT to trip (4). The ImGui CORE is forbidden with the rest: until the time-travel
   panel moved to `src/editor/TimeTravelPanel.cpp`, `PlayMode.cpp`'s call of `TimeTravelDebugger::Clear()` pulled in the object that also defined `RenderImGuiPanel`, and with it 967 `ImGui::` symbols of
   `imgui*.cpp`; a planted `ImGui::NewFrame()` in a headless program is the control. (`ImGui_ImplStbTrueType_*`, the font rasteriser inside `imgui_draw`, is not a backend.) **A stripped program is a failure,
   not a pass**: (2) and (3) read symbols, and `nm` on a stripped binary prints "no symbols" where every name looked for is absent, so each requires what it reads to be there (some undefined symbol; `main`
   among the defined ones) and says the program has no symbols when it is not; a stripped copy of `SupersonicEngine` is the control, and (1), which reads the dynamic section a strip leaves, must still fail it.

What it does not hold: a picture, the windowed engine's own loop (that is `replay`, and `corpus`), MSVC or any other compiler's link (the link check reads ELF), or the plugin folder being read-only (`test_hotreload`
holds that where the suite runs as a user who cannot write there).

#### `corpus`: the windowed run against the headless one, line for line (HU17, C7)

```bash
tools/check.sh corpus                                      # the controls (no display), then every line both ways, then each recording across the two modes
SUPERSONIC_CORPUS_BASE=/path/to/corpus-base tools/check.sh corpus   # and the windowed set, and the headless one, against the OLD binary's traces
SUPERSONIC_CORPUS_VIEW=report tools/check.sh corpus        # vp and asp differences are reported, not failed (a desktop's display scaling)
tools/verify-sim-corpus.sh modes --host build-check/release/tests/sim_trace_host --headless-host build-check/release/tests/sim_trace_headless [--only K1,K9] [--base DIR] [--view-must-match] [--headless-only]
tools/verify-sim-corpus.sh selftest-modes --host build-check/release/tests/sim_trace_host --headless-host build-check/release/tests/sim_trace_headless   # the comparison's own controls
```

`tests/trace/corpus.txt` is run by `tests/sim_trace_host.cpp` (the real `SupersonicApp` as a packaged game, under Xvfb) and by `tests/sim_trace_headless.cpp` (the same observer, included unedited from
the frozen trace headers, on a `SimulationHost` pushed through `RunHeadless`, with `--headless` added and `--hidden` dropped so that one corpus line serves both), both built in the Release tree of `replay`
and `headless`, and what is required is: every trace row equal column for column except the two a window and a virtual view publish from different places, `vp` (the viewport rectangle) and `asp` (the camera's
aspect), which are compared and REPORTED APART; every recording's `checkpoint` lines equal and every other line of it too but the per-tick `t <n> view` ones; the exit statuses equal; the replay session's own
verdict lines (`Replay reproduced N of M ...`, `diverged at tick T`) equal. **K17, K19a to c and K20 are windowed-only anchors**: the headless host refuses `--debug-draw` (nothing is drawn), a replay file that is
missing, garbage or holds no tick, and a record path it cannot write, with exit 2 and its sentence (`[Host] --headless and --debug-draw cannot both be given ...`, `[Headless] the replay file did not load`,
`the replay holds no recorded tick`, `the recording cannot be written`) and no tick run, where the windowed app logs and goes on with exit 0; the refusal is what is asserted, and `selftest-modes` shows each of
its three conditions can fail. Then **across the modes**: each of the twelve lines that record (K1, K4, K6, K7, K9, K10, K11a to d, K12 and K21: the four pinned scenes, the parented and interpolated worlds,
the hull) is replayed by the OTHER mode at the same `--frames`, both directions (a windowed recording by the headless host, a headless one by the windowed app: `Replay reproduced N of N`), and the same file with
its last checkpoint rewritten must fail at that tick in each direction.

**Measured on this box** (GCC 13.3, lavapipe under Xvfb, `--window 320x180`, packaged): 24 lines compared and 5 anchors refused; **every column equal on every line, `vp` and `asp` included** (the windowed window
publishes 320x180, which is what `--window` gives the host); the recordings of the two modes are byte-identical, per-tick view lines included (the editor's panel rectangle, where the two differed in C6's by-hand
runs, is not in a packaged game); all twelve recordings reproduced across the modes both ways with both corrupted controls caught; the headless set is also identical to the OLD binary's traces on trace,
recording and exit, and the windowed one on every file of all 29 lines (**measured at the HU17 tip; since S1 both differ from that base in the `trk` column of the T rows, by design: 382 rows on the windowed set and 352 on the headless one, each the old trace's NEXT tick, because the tracker moved above the layers. [docs/planning/2026-12-06-s1-local-handoff-scripts/](https://github.com/IvanCvetanovic/Supersonic-Engine/tree/v0.9.0/docs/planning/2026-12-06-s1-local-handoff-scripts) compares them (`columndiff.py`, which allows `trk` and fails on anything else, and `shiftcheck.py`), so `compare` against that base reads DIFFERENT until the base is re-recorded**). A column that differs other than `vp` and `asp` is a FINDING with its first differing line, never a value to adjust, and neither host nor any
frozen file is edited to make it go away. `vp` and `asp` are held equal on Linux (`--view-must-match`; the window is the size it was asked for) and reported only elsewhere, because a real desktop's display scaling
can make the framebuffer larger than `--window`: `SUPERSONIC_CORPUS_VIEW=report` or `equal` overrides either way.

`modes` compares only what it can show was compared: a line whose two traces are EMPTY (a trace layer that did not attach in either host, or a `SUPERSONIC_TRACE` path neither honoured) reads as no difference in
any column, so it is a FAILURE with its own sentence, a line with rows on one side only is one too, and the `vp and asp` sentence says how many F rows it compared (and `NOT COMPARED` when none). The
packaged-game line is required of every headless run but K17's, the one anchor the parser refuses before the manifest is read; K19a to c and K20 print it and are held to it. `--base` compares the windowed
set with the old binary's traces on EVERY file, stdout and stderr included, which name the device: that is the same-machine form (the cloud box, where the base was made). On another machine use
`compare --base <set> --files trace,recording.replay,exit` of C0's item, and READ `vp`, `asp`, `ptr` and `cur`, which a window and a pointer legitimately change.

The headless half needs no display and runs first (twice, byte-identical, and every line's pin); the windowed half is NOT CHECKED without a display or `xvfb-run` (the tool exits 77 after the headless half, and
`tools/check.sh` prints it and, under `SUPERSONIC_REQUIRE_DISPLAY=1`, fails like every other step). `SUPERSONIC_CORPUS_BASE` is for HU17's own commits: the old binary's traces go stale the first time a card changes
the tick on purpose, and that card deletes the base directory, not this gate. (S1 is the first such card, and it did NOT delete the base: the shift of one tick between the old traces and the new is the proof of what moved, and `shiftcheck.py` reads it. The next card that changes the tick re-records the base from the old tree built with the new frozen files, as the HU17 handoff's step 14 says, and the scripts' `--allow` is then `none`.)

#### `speed`: counted exactly, timed per machine, never failed on time

The speed suite is a smoke alarm, not a goal. `test_speed` steps four fixed scenes (`tests/SpeedScenes.hpp`: 10,000
cubes, 1,000 physics bodies, 300 animated characters, a lit 2D level with 48 lights) with no Vulkan and asserts the
exact `SimCounts` of each against the `cpu` section of `tools/speed/counts.json`, and, in an optimised build without a
sanitizer, an allocation CEILING per system keyed by toolchain (recorded x 1.10 + 8; every other build prints "not
counted" and asserts nothing). `tools/check.sh speed` builds a tree of its own (the benchmarks are off in the others:
`speed_bench` writes the scenes), runs `tools/speed.py selftest` and then `tools/speed.py check`, which runs the engine
as a packaged game on each scene (`--hidden --fixed-step --frames 300 --window 1280x720 --scene`) and holds its
`[Counts]` and `[Sim]` blocks EXACTLY to the `engine` section of `counts.json`: those are CPU planner and simulation
outputs, the same on lavapipe and on a laptop. Milliseconds are printed against the machine's own baseline
(`tools/speed/baselines/<machine>.json`, the machine from `SUPERSONIC_MACHINE`: `cloud-lavapipe`, `radeon-780m`,
`rtx-3060-laptop`; `python3 tools/speed.py record --machine <id>` writes one) and WARN when a zone is over 1.25 times
the baseline and over 0.3 ms more; they never fail a run. A move in a count is re-recorded
(`python3 tools/speed.py record --counts --replace-counts`) only for a change that is meant, with the reason in the commit
and in `UPGRADING.md`: a counts file edited to make a failing run pass defeats the suite, as a re-pinned replay golden
would. Measured on the cloud box (lavapipe under Xvfb, JOBS=2, tree built): `check` 3 minutes 5 seconds for the four scenes
at 300 frames, `selftest` with its engine leg 2 minutes 23 seconds.

#### `bench`: the solver's four checksums and the skinning checksums, held (S1's review pass, HK1)

```bash
tools/check.sh bench                                                   # builds physics_bench, audio_bench and skin_bench in the speed tree and checks them, with their controls
bash tools/verify-bench-checksums.sh --exe build-w/tools/bench/physics_bench   # the check alone, against any Release build with the benchmarks on
bash tools/verify-skin-bench.sh --exe build-w/tools/bench/skin_bench         # HK1: a repeat equal, a moved keyframe different, the palettes' recorded value
```

`physics_bench` steps four worlds and prints a bitwise checksum of every body the solver left (position, rotation, velocity, spin and the sleep flag; it prints three more lines, `exact` and `casts` (S3 and X1), whose checksums are of what a query or a cast returned, and `tiles` (S35, the bodies the solver left on a tile map), the same on GCC and Clang and held by nothing yet: pin them once the laptops agree):
`stacks d4249878ec95c880`, `queries cbcced82187a528c`, `chains 1742f35dae6322aa` and `triggers 3c82297a7731e98e` (a kinematic platform crossing a static
trigger over dynamic boxes: the one world in which the pair rule of S1 has anything to change). The timings move with a change and are never read; the
checksums may not, unless the change is meant to move the solver, and then the old and the new value go in `UPGRADING.md` and in `tools/verify-bench-checksums.sh`
in the same commit. Until the review pass of S1 they lived in prose only, so the one before-and-after oracle for the pair rule (a kinematic body against a static
trigger) was a test that compared the new code with itself. The step needs no display, and its tool runs controls first (a changed digit, a missing scene, no
output and a crash must each FAIL) because a gate that cannot fail is the failure this repository has shipped before. GCC 13.3 and Clang 18.1.3 print the same four
values since the review pass (`queries` was `8e644dd8cb1f3060` under Clang: the bench's own scene took three random numbers in one argument list, which the two
compilers evaluate in opposite orders, so they built two worlds); MSVC has not run it, and a difference there is a finding to read, not a value to move.

`skin_bench` (HK1) is held the same way by `tools/verify-skin-bench.sh`, with its own stand-ins that must fail: two runs print one total checksum, a run with `--vary`
(one keyframe moved) prints another, and the checksum of the palettes alone equals the value recorded in the script (GCC 13.3 and Clang 18.1.3 agree; MSVC has not run it).
Its milliseconds are a cost model to read and never looked at by the check.

**`audio_bench`'s one (HK17).** The same step then builds `audio_bench` and holds the checksum of its `default` scene, the mix as every game has it
(no duck rule, the limiter off), to `8f1126a66aded9a0` (`--suite audio`, the same controls), recorded before the mixer was touched and the same on GCC 13.3 and Clang 18.1.3
(x86-64; a compiler that contracts a multiply-add, on arm64 say, may give other bits, and that is a finding to read). Its other rows (`limiter`, `duck`) are printed for their cost and held by nothing.


#### `net`: two processes over real UDP, the hash of every tick equal (S26, round 3)

```bash
tools/check.sh net                                                              # builds net_peer_host in the Release tree and runs the script below
tools/verify-net-udp.sh --exe build-check/release/tests/net_peer_host [--frames 300]   # the script alone, from the repository root
```

`tests/net_peer_host.cpp` is `RunHeadless` (what `SupersonicHeadless` is a `main` of) with the layers a lockstep game's own `main` would push (`tests/NetPeer.hpp` is the glue a game copies), a `UdpTransport` on `127.0.0.1` and port 0, a `WallClockTime`, the handshake and a `LockstepSession`; it is configured by environment variables (`SUPERSONIC_NET_ROLE=host|join`, `_PEER`, `_PORT_FILE`, `_PORT`, `_PLAYERS`, `_LINK`, `_CORRUPT`, `_PROTOCOL`, `_WORLD`, `_DELAY`, `_TIMEOUT_MS` and `_BIND`: the header of the file says each; `_BIND` is the one that opens another address than the loopback, for the owner's own two machines, and the script never sets it; a number is decimal digits and nothing else, and one that is not, or a port over 65535, is a usage error, exit 2, naming the variable), prints one `[NetTick] <tick> <hash>` line for every tick and the engine's own `[Headless]` result line, and exits 77 where no UDP socket can be opened. The script starts two processes, then two behind a `wifi` `LinkSimulator` over each real socket, then three, and requires every process to exit 0 with a `result=ok` line, each to have printed at least frames - 20 ticks, the ticks they both printed to have the SAME hash, tick for tick, and the world after the last frame (the result line's hash) to be the same. THE ORACLE (review pass of round 3): two processes that agree with each other prove nothing about a defect they share (a mutant that swapped two players' inputs at tick 60 in EVERY process passed all of the above), so the plain pair is told an input delay of 2 (`SUPERSONIC_NET_DELAY=2`) and the host's first 300 hashes must hash (FNV-1a over their eight bytes, low first, in bash's wrapping 64-bit integers, checked against two values made apart in python) to `9081c46be205e070`, the number `test_netproof` pins for one lone host fed what two players sent; `--frames` must be at least 300 for it. THE LINK: a run over `wifi` must have its logs say the socket was put behind the simulator, its `[NetPeer] done` line say the simulator was offered datagrams, and the pair together say it damaged some (a process that ignored the variable passed this leg), and every other pair must say there was no link. THE NEGATIVE CONTROL flips one input in one process (`SUPERSONIC_NET_CORRUPT=0:150`) and requires the first difference to be exactly tick 150. A RECORDED pair's host runs with `--record`, and the same program replays the file with `--replay`: no socket, no handshake, no session, and every tick of the file reproduced with the recorded run's hash (the host used to throw on a replay, so the one a game copies could not play its own recording). The judge's own controls run FIRST and must each fail their check (agreeing logs of ten ticks, a difference at tick 7, an exit status of 1, no result line, empty logs, a control that agrees where it must differ and one that differs a tick late, a trail that is not the oracle's, with a gap and a short one, a wifi log with no link line, with nothing offered and with no done line, a pair that damaged nothing, a link line where none was asked for, a log at another input delay, a replay that exited 2, gave no result line, did not say it reproduced, differed at a tick, ran ten ticks or opened a socket, and the good ones that must pass), and so do the programs' (a joiner with another protocol id, one offering another world and one told a port nobody holds each end in exit 2 with the handshake's sentence and no tick; six numbers that are not numbers each end in exit 2 naming their variable; and a stale `SUPERSONIC_NET_PORT` and `_LINK` in the caller's shell reach no process: the script runs every process under `env -u` for the twelve variables it reads). It binds `127.0.0.1` and a port of the system's choosing only, needs no display, runs under `timeout`, and takes about eighteen seconds on this box with the tree built. NOT CHECKED (exit 77) where no socket can be had: the host says so itself when it cannot open one OR when a datagram it sends to its own address does not come back within a second (a loopback interface that is down binds and then fails every send), and the script ends 77 naming the pairs that did not run if ANY pair, not only the first, could not (it used to end 0 with "every pair agreed"); `SUPERSONIC_REQUIRE_NET=1` makes that a failure of the step. The two real defects it found in its own first runs (a push that must be retried after every pump, a pump after the host was gone) are written in the card's As built and held by `test_netproof`.

#### `terrain`: the two large heightmap scenes, held

```bash
tools/check.sh terrain                                                          # builds SupersonicHeadless in the Release tree, then the controls and the check
tools/verify-terrain-scenes.sh --exe build-check/release/SupersonicHeadless     # the check alone; --selftest runs its controls instead
```

`tests/fixtures/heightmap/terrain_1025.scene` and `terrain_2049.scene` name maps that are not committed, and no suite reads either, so nothing noticed them rot. The script has `tools/make_heightmap.py` write both into `heightmap_out/` (git-ignored; the same bytes on every machine), holds the content hashes the generator prints (`79db8e487acb0757`, `5f1bfddd89f85b91`), runs each scene for 240 frames through `SupersonicHeadless` and holds the recorded state hashes (`249cc6f88693a3e2`, `6cc115ad9ed469b6`; the S25 handoff, V3, asks the laptops for the same). The controls (`--selftest`, which the step runs first) make a 1025 map with another seed in a scratch folder: its content hash and the scene's state hash must differ, and the recorded map in that folder must give the recorded hash. A difference is a finding about the generator, the file's reading or the physics, never a value to move. About two minutes with the tree built, most of it the 2049 map.

#### `mingw`: the Windows branches, read by a compiler that is not MSVC

```bash
tools/check.sh mingw                                                            # configures the Release tree, runs the controls, then the check
tools/verify-mingw-syntax.sh --db build-check/release/compile_commands.json     # the check alone, against any configured tree with the database
```

The `_WIN32` branches (Winsock, XAudio2, XInput, Media Foundation, the file and process calls) are compiled on no Linux run, so a typo in one is found only on the owner's machine. This runs `x86_64-w64-mingw32-g++ -fsyntax-only` over every `.cpp` of `src/`, `tests/`, `plugins/` and `tools/` with such a branch, plus `AudioMixer.cpp` and the sample plugin, and over every header with one through a unit of its own; include paths and definitions come from the tree's compile database, with the platform definitions replaced by Windows's and the vendored Vulkan headers added. **It is not MSVC** (another front end, other headers and warnings, and `_MSC_VER` branches are not taken), **it does not link** (a missing library or symbol is not seen) **and nothing runs**, so it does not replace building on Windows. Warnings are shown and do not fail. Its controls (a syntax error planted in the Windows branch of a copy of `UdpTransport.cpp` must fail, the same error in its POSIX branch must not, a broken header must fail, and a unit with thousands of errors or warnings must still reach the summary with status 1 or 0) run first. Install the compiler with `apt-get install g++-mingw-w64-x86-64`; about four minutes at `JOBS=2` on this box.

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
   which the plain layers do not see; and `SUPERSONIC_TEST_DEBUG_LABELS=1`, which asks the
   instance for `VK_EXT_debug_utils` as `--debug-labels` does, is for a tree WITHOUT the
   layers, since under them the extension is on anyway: `tools/check.sh device` runs it).
   Each setting is
   asserted to have taken effect, and `SUPERSONIC_REQUIRE_VALIDATION` makes a suite
   FAIL unless the layers loaded (`tests/DeviceFixture.hpp`). Every device suite
   answers to all four variables, and prints `validation: active, N error(s)
   reported` or `validation: not active (this check is vacuous)` at its end.
2. `tools/verify-frames.sh --require-validation` against the validation tree's
   engine, plain, with `--engine-arg --compact-scene` and with synchronization
   validation: it fails unless every run
   printed `[Engine] Clean exit with validation active.`, the line `src/main.cpp`
   prints only when the layers loaded. `--engine-arg` is repeatable and passes one
   argument to every engine run. And once more, plain and with synchronization
   validation, the engine itself with `--gpu-timers --debug-labels` (S28): it must print
   the clean-exit line, which means the layers loaded, no capture label ended without
   a begin and every timestamp query was reset before it was written (that every label
   region nests is not something the layers check: `test_gpupass` counts it), and a
   `[Gpu]` block with a row for each of the six zones. With synchronization validation, `--screenshot`,
   `--screenshot-ui` and `--screenshot-every 1` together must report no hazard (the window capture copies into one
   buffer every time). And the physics debug view (S22a), plain and with
   synchronization validation: `MainScene` with `--debug-draw all` must print the clean-exit line and a
   `[DebugDraw]` block with collider lines, the two pictures must be byte for byte equal, and **the control**,
   the same scene without the flag, must write a DIFFERENT picture (a flag that drew nothing would pass the
   rest); then `tests/smoke/debugdraw_30hz.scene` with `--debug-draw contacts` must show contact lines on at
   least 118 of 120 frames.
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

#### `fixtures`: pictures of what AllPasses and MainScene never draw

`AllPasses` and `MainScene` have one casting sun, two casting points, no environment, no spot, no probe, no cut-out
and no 2D light, so a picture gate over them says nothing about the shader paths an edit to `shader.frag` or
`scene_ubo.glsl` touches. `tests/fixtures/` holds eighteen small scenes that do (`tests/fixtures/fixtures.json` lists
each with what it covers and how to see the feature change the picture), and `tools/fixtures.py` renders them and the
two reference scenes with the capture path every script here uses (`--hidden --fixed-step --frames N --window WxH
--scene S --screenshot P`), **as a packaged game**: it copies the engine beside a `game.manifest` and runs the copy from
the repository root (the fixtures at 640x360, the two references at 1280x720; a flip may change the game.manifest the engine copy is run with instead of the scene):

```bash
python3 tools/fixtures.py list
python3 tools/fixtures.py record --require-validation --exe build-check/validation/SupersonicEngine   # once per GPU and driver
python3 tools/fixtures.py check  --require-validation --exe build-check/validation/SupersonicEngine
python3 tools/fixtures.py diff --base <old engine> --new <new engine>      # where two builds draw differently (--new-arg=--compact-scene: a flag for one side)
python3 tools/fixtures.py selftest --exe build-check/validation/SupersonicEngine
```

- **A baseline is a same-machine oracle, not a portable golden.** `tests/fixtures/baseline/<device>.json` is keyed by the
  SELECTED GPU's name and the Vulkan version and driver number it reports (the engine's own `Selected Physical GPU` and
  `The GPU reports Vulkan` log lines), so another Mesa, another GPU or a laptop's second GPU finds no file: `check` then
  says `NOT CHECKED` and exits 77 (a skip, printed, never a pass) until somebody records one on purpose. The pictures
  are not committed, only md5s; `--png-dir` keeps them outside git for the eyes.
- **`check` renders each entry twice** and requires the two PNGs byte for byte equal with equal `[Counts]`
  (repeatability, the only picture check that pins no driver), then the md5 equal to the recorded one. A moved md5 is a
  finding, never a number to re-record: `diff` shows where.
- **`--require-validation`** fails any run that did not print `[Engine] Clean exit with validation active.`; the
  `fixtures` step runs in the validation tree for that reason. Pictures are the same with the layers on and off.
- **`diff`** renders every entry with two builds on this machine and reports, per fixture, `identical` or the differing
  pixels with their bounding box and largest channel delta (`--region X0,Y0,X1,Y1` splits them inside and outside an
  expected box; `--base-dir` and `--new-dir` compare two folders of `--png-dir` output, which is how two machines are
  compared). It is the acceptance check of every picture-neutral shader change: a build against itself, and the build
  before against the build after, must report 0.
- **`selftest`** is the tool's own control, because a gate that cannot fail is the failure this repository has shipped
  before: a byte flipped in a copy of a rendered picture is exactly one pixel, a different window is a difference, every
  fixture's declared feature flip changes its picture, a missing baseline exits 77, an altered md5 fails and its verdict
  line names the fixture, a log without the clean-exit line fails `--require-validation`, and `diff` of an engine against
  itself is identical while `--compact-scene` on either side alone is not (so a diff that compared the base with itself,
  or dropped a per-side argument, is caught).
- **The picture is a game's, not the editor's viewport.** The viewport panel's size follows the editor's layout and
  `imgui.ini` (read from the working directory, where this tool runs the engine), so one dragged panel moved every md5, and
  the editor draws its own grid into it. A capture is therefore the scene at exactly the window's size (the size is
  recorded beside each md5), every run must say `[GameRuntime] Running as a packaged game` or the tool refuses it, and the
  `selftest` plants a skewed `imgui.ini` in a scratch project folder and requires the capture to be the same picture.
- `record --only` adds to an existing baseline only at the same commit, build and validation state (the file carries one
  of each, for every entry); otherwise it is refused: commit first, or record every entry.

`tests/test_fixturescenes.cpp` is the CPU half and runs in every `ctest`: it holds each fixture to what its `covers`
tags claim. The step is in `all` and not in the default set: it launches the engine about eighty times, and measured on lavapipe (layers on, two jobs, the trees built) the selftest and the check together take about four and a half minutes on a shared box (MainScene's 1280x720, 120-frame picture is about 31 seconds a run and is rendered four times).

#### `frames`' startup paths: a scene named only by `game.manifest`, and a scene that does not load (HU17, C7)

```bash
tools/verify-startup-paths.sh --exe build-check/release/SupersonicEngine --headless-exe build-check/release/SupersonicHeadless    # `tools/check.sh frames` runs it beside verify-failed-start.sh
```

C5 moved the constructor's startup into `LoadStartupWorld`, and its mutants showed two paths that nothing ran, because every launch of every script, the corpus and the fixtures passes `--scene` and a scene
that exists: (X109) a packaged game whose `game.manifest` names `"StartupScene"` and which is run with no `--scene` (an edit that handed the load `--scene`'s path left it in an empty world), and (X111) a scene
that does not load, which the app logs and goes on from (`No scene file at ...`, `Falling back to the built-in scene.`, `Entering play mode`, exit **0**; an edit that made the constructor act on the load's
answer made it a thrown exception and exit 1). The corpus file and its base are frozen, so they are held here by the lines and the exit status the OLD binary printed
(`/home/user/hu17-base/old-tree/SupersonicEngine`, md5 `7302532049baeddec8824eb9082c4177`, measured before this tool was written and passed by it unchanged: P1 to P3), through the new engine: **P1** the
manifest names MainScene, no `--scene`: exit 0, `[GameRuntime] Running as a packaged game: t (assets/scenes/MainScene.scene).`, `[SupersonicApp] Loaded 18 entities from assets/scenes/MainScene.scene.`,
`[PlayMode] Entering play mode (scene snapshotted).`, no fallback line; **P2** `--scene tests/smoke/there_is_no_such_scene.scene`: exit 0, `[SupersonicApp] No scene file at tests/smoke/there_is_no_such_scene.scene.`,
`[SupersonicApp] Falling back to the built-in scene.`, Play entered, no `Loaded N entities from` line; **P3** the manifest names the missing scene itself: the same with its name in the lines. With
`--headless-exe` (**P4**, **P5**): `SupersonicHeadless` starts the manifest's scene too, and REFUSES the missing one with exit 2 and `[Headless] the scene did not load` and no result line (the log above still holds
the shared startup's own fallback lines, which are not asserted absent: `LoadStartupWorld` says what it did before the host reads its answer). **Controls that must fail**: a manifest that names another scene
fails P1's check, a scene that exists given to P2's check fails it (no fallback logged), a stand-in that prints the right lines and exits 1 fails on the status, one that prints nothing and exits 0 fails on the lines.
It needs a window for P1 to P3 (Xvfb is used when there is no display) and says NOT CHECKED, exit 77, without one.

#### `frames`' custom cursor leg (HS21, Linux)

```bash
tools/verify-cursor-host.sh --exe build-check/release/tests/cursor_host     # `tools/check.sh frames` runs it on Linux; NOT CHECKED (77) with no X server, XFixes or python3
```

`tests/cursor_host.cpp` is the real app with a layer that uses one of the four command cursors (`SUPERSONIC_CURSOR_HOST_MODE=hardware|software|hidden|confined|confined-software|none`,
`_CURSOR=move|attack|build|blocked`, `_RELEASE=1`), warps the pointer into the middle of its window (X11) and prints what the engine reports and what the X server shows there (XFixes). The script
runs it as a packaged game under `xvfb-run` with `--screenshot-ui` and holds: the server shows the command's image for a hardware cursor and nothing for a drawn one; the drawn one is in the picture at
the pointer and a hardware one is not; a confined, hidden or unused cursor behaves; the arrow comes back. Every run has the UI ask for a text caret for a dozen frames, so that ImGui writing the pointer
over a game's cursor is a failure. Controls: each check against another run's log or picture, a missing picture and stand-ins that exit 1 or print nothing. On a real desktop it is eyes: the queue's
BK.HS21 rows.

#### `frames`' decode cache leg: the window switches the cache on, and nothing else runs it that way (X4, review pass)

```bash
tools/verify-prefetch-host.sh --exe build-check/release/tests/level_change_host    # `tools/check.sh frames` runs it; NOT CHECKED (77) with nowhere to open a window
```

`SupersonicApp` switches the prefetch cache on for a run that is not `--hidden`, `--replay` or `--headless` (`LaunchOptions::wantsPrefetch()`), registers the texture, mesh and audio
installers and calls `PrewarmStep` once a frame; every other gate of the repository runs the app with the cache off or the headless host, which has no registries, and no suite can
construct the app. `tests/level_change_host.cpp` is the real app with a layer that writes a second level of `MainScene`'s world and a field of cubes with a picture each and asks for it at
tick 120, preparing it at tick 60 or not. The script runs it as a **packaged game** (a copy beside a `game.manifest` saying `"Game": true`, from the repository root: the editor's
`--screenshot` is its viewport panel, which the editor's layout made 115 x 6 pixels, a 700-byte file that two different scenes would write alike), 240 frames at `--fixed-step`, prepared and
not, and holds (1) the prepared run's `decode cache:` line to at least four requested and four taken, no failed decode held, and the layer's `Prepare` having asked for at least four decodes;
(2) the cold run to 0 requested and 0 taken; (3) the two last frames to be the same file byte for byte, and a real picture (over 20,000 bytes; the measured one is about 100 KB). Controls that
must fail: a level of five pictures against the cold run of four (the comparison can see a difference), a 700-byte file and a missing file as a picture, a log with no packaged-game line,
and five stand-ins (exits 1, silent, never requests, holds failures, always requests on a cold run). It is about 50 seconds on lavapipe with two jobs. It does not hold that the picture
is *right*, only that the cache on and off draw the same one; `tests/test_device.cpp` holds the consumers.

#### `frames`' background loading leg: only a watched run loads an environment in a job (S21 A2)

```bash
tools/verify-background-environment.sh --exe build-check/release/SupersonicEngine    # `tools/check.sh frames` runs it; NOT CHECKED (77) with nowhere to open a window
```

`SupersonicApp` asks the renderer to load an HDRI or a reflection probe in a job, and to keep what it baked, only for a run a person watches
(`LaunchOptions::loadsEnvironmentsInBackground()`: not `--hidden`, not `--frames`, no capture, recording, replay or fixed step). The rule is `test_launchoptions`' and the
renderer's background path is `test_device`'s, but the one line that connects them is in a constructor no suite can run, and every other gate runs the app `--hidden` or with
`--frames`. The script runs the editor on `tests/fixtures/ibl_flat.scene` in a scratch project folder with a user data folder of its own (`SUPERSONIC_USER_DATA`): a
`--hidden --frames` run loads the HDRI and keeps nothing; a watched run keeps a `.ibl`; the next says it read it `from the cache.`. A watched run has no end of its own, so
the script stops the engine it started, by its process id, once what it waits for has happened (or 30 s after the HDRI was loaded without it, or after
`SUPERSONIC_BACKGROUND_WAIT` seconds, 180). Stand-ins that must fail run first. About twenty seconds on lavapipe with the tree built.

#### `frames`' capture leg: a picture from the editor is of the scene

```bash
tools/verify-capture-scene.sh --exe build-check/release/SupersonicEngine    # `tools/check.sh frames` runs it; NOT CHECKED (77) with nowhere to open a window
```

The half-way self-check above rewrites materials, and until it left captured runs alone every editor capture of 2 frames or more showed
them rewritten from the half-way frame on (on `spot_shadow`: one cube cream, two objects translucent with the editor's grid through them);
it was read for a fault of the viewport's resize or of lavapipe. The rule is `test_launchoptions`'; no suite can construct the app, so the script runs the editor on
`tests/fixtures/spot_shadow.scene` in a scratch project folder: every frame captured (the frame after the viewport has settled and the last one
must be the same file, and no material may be rewritten), `--screenshot-ui` alone (no material rewritten), and no picture at all (both
rewrites must still happen, so the validation runs keep them). Stand-ins that must fail run first. About five seconds on lavapipe with the
tree built.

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

The same three steps run through a program with no window (HU17, C6), which needs no display and no `xvfb-run`:

```bash
tools/verify-replay.sh --headless --exe build/SupersonicHeadless \
    --expect-checkpoints 0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0
tools/verify-replay.sh --headless --exe build/SupersonicHeadless --scene assets/scenes/TimeStutter.scene \
    --expect-checkpoints 0:6b1ecbde79b924fa,60:2b227727a80e7ed2,105:ca98dbe68e95102f
```

It runs `"$EXE" --headless ...` with no runner and no `--hidden`, keeps both corrupted-checkpoint controls (the last, and tick 60), and maps a headless refusal of an unregistered
script to NOT CHECKED. The pinned recordings (MainScene, TimeStutter, RandomWalk, SignalDemo, S18's AnimationDemo, S16's CameraFollowDemo and S19's LevelSwitchReplace and LevelSwitchSwitch, whose recordings hold a scene load made by a script) are reproduced by `SupersonicHeadless` exactly as by the app, with both controls caught at their ticks.

A replay that reproduces its own recording says the run is self-consistent and nothing more: a build whose
tick loop was wired wrong (physics running while the world is held, say) records and replays itself cleanly
too. The bash script's `--expect-checkpoints tick:hash,tick:hash,...` compares what step 1 recorded with values
pinned from an earlier, trusted build and fails, printing both lists, when they differ; `tools/check.sh replay`
passes it `MainScene`'s four checkpoints and `TimeStutter`'s three (below), and builds the sample plugin
the second needs. A value that moves on purpose is re-pinned in the commit that carries its `UPGRADING.md` entry,
with the old and the new; never to get green. (`tools/verify-replay.ps1` takes the same pin as `-ExpectCheckpoints`, and `-Headless` (HU17, C7: `pwsh tools/verify-replay.ps1 -Headless -Config Release
-ExpectCheckpoints ...`, with `-ExePath` for a program elsewhere) runs the same three steps and both controls through `SupersonicHeadless`, mapping a refused unregistered script to NOT CHECKED; **written and
NOT RUN** (no `pwsh` on the cloud box), the bash form above is the one that has run.)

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
edge that was already delivered, through the real `SupersonicApp::Run`, with the vacuity guard that the tick that asked for the hold did read an edge (the tracker stands above the layers since S1, so that is the tick the real edge is read in; it used to be the first held one).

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
`RecordingSession::Step`, diverges at tick 60). What it does NOT hold: the order two events are delivered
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
Those are two lines of `RecordingSession` (HU17, C1: `SetUp`'s pin and `Step`'s capture, which `test_replay` runs), and the ORDER the app calls them in against a layer's `OnAttach` (the session is set up at the end of the constructor, before any layer is pushed) is the app's, which no suite can construct, so `tools/verify-seed-probe.sh` runs them through the real app
with a layer in `tests/replay_stall_host.cpp` (`SUPERSONIC_SEED_PROBE=1`) that claims a seed from the clock, places an entity by the
number it is given back and draws one number a tick: it records, replays (the layer asks for other entropy and must be given the
recorded seed), and runs the two controls that must FAIL, at tick 0 - the same file with its seed line removed, and with another
seed in it. The layer also derives its level's root from its claim (`RandomService::Reseed`), as a game that numbers its levels does, so
a recording that kept the root and not the claim fails the probe. A claim made after the first recorded tick is not recorded, and a game
that reseeds mid-run does it from simulation state, which a replay reproduces.

#### Packaged, stepped and extra-armed replays (HU17, C0)

`tools/verify-replay.sh` takes four more flags, all additive (absent, it does what it did):

- `--packaged` runs the engine as a PACKAGED GAME: a copy of the binary, the shared libraries beside it (the script plugin) and a
  `game.manifest` saying `"Game": true` go into a scratch folder and the copy is what every step runs, from the repository root, as
  `tools/fixtures.py` does; each run is refused without `[GameRuntime] Running as a packaged game`. The pins were recorded by the
  editor-mode app, where `initECS` builds the demo scene and the load then clears the registry and recycles its handles; a packaged
  game starts from a fresh registry. Measured on the unmodified app (GCC 13.3, lavapipe, 29 November 2026): MainScene, TimeStutter,
  RandomWalk and SignalDemo record EXACTLY the pinned checkpoints as a packaged game (H6 of [docs/planning/2026-11-27-plan/cards/HU17.md](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-11-27-plan/cards/HU17.md)).
- `--step <s>` is `--fixed-step <s>` (absent: the bare flag, 1/60), `--window <W>x<H>` is the engine's `--window` for every run, and
  `--env VAR=VALUE` (repeatable) sets a variable in the environment of the engine runs. `--exe` may name the trace host below.
- A **second negative control** runs after the third step: the checkpoint at tick 60 and every checkpoint after it but the last
  are rewritten, and the replay must fail AT 60 and name no later tick. The control above it corrupts the LAST checkpoint, which
  only `RecordingSession::Finish` compares (`RecordingSession::Step` returns false for a tick at or past the recording's end before it
  compares anything); the comparison inside the tick loop, which every other checkpoint goes through, was run by no script. The later
  checkpoints are rewritten too because the session keeps only the first divergence (`&& !m_replayDiverged`) and a rewritten RECORDED
  hash does not change the world, so the later ones would otherwise still agree and a lost guard would show nothing; a recording
  with only one checkpoint between tick 60 and its last (TimeStutter's) says the guard is NOT CHECKED there, and a recording with
  none says the whole control is, in the last line it prints (the corpus's K18b holds the guard on MainScene).
  `tools/verify-replay.ps1` has it, written and not run.

`tools/check.sh replay` also pins SignalDemo's four checkpoints (`0:6cc46ebd12855acd,60:5ea63bf26c504a49,120:bfefa06d65932525,180:92bb440d1eb04573`,
recorded in the S6 handoff), AnimationDemo's (S18: `0:3740b5914b8c3b26,60:7d5a48786bb87b20,120:6b512592ded1e53d,180:ae041befe60bf23f`, recorded at the commit that added the scene by
`SupersonicHeadless` and the windowed app, plain and as a packaged game, with its two controls caught: a scene whose scripts tween, read sprite events and restart a flipbook) and the parented and interpolated worlds of the simulation corpus (K9 to K12, below); adding a pin is not
re-pinning one, and the values are what the app recorded BEFORE its tick loop moved. `replay` and `headless` also pin a world that holds ADDITIVE scenes (`PIN_ADDITIVE`, after X4):
`tests/additive_replay_host.cpp`, the engine (with `--headless`, `SupersonicHeadless`) plus a layer that loads `tests/smoke/additive_room.scene` beside `tests/smoke/additive_base.scene` twice and unloads
one, with a control (`SUPERSONIC_ADDITIVE_OFF=1`, the layer off) that must be refused for its checkpoints. Recorded on GCC 13.3, Linux x64; MSVC, Clang and a second CPU have not run it. **A step that has nowhere to open a window now
says NOT CHECKED, not "skipping"**, and `SUPERSONIC_REQUIRE_DISPLAY=1` (the same idea as `SUPERSONIC_REQUIRE_DEVICE`) makes that a
FAILURE of `replay`, `frames`, `device`, `fixtures` and `speed`: every HU17 gate runs with it set, so a gate that could not run cannot
read as one that passed.

### The simulation corpus (HU17): the old binary as the oracle

```bash
cmake --build build --target sim_trace_host GameScripts
tools/verify-sim-corpus.sh record   --host build/tests/sim_trace_host --out <dir>      # the unmodified app: every line twice, kept only if identical
tools/verify-sim-corpus.sh compare  --base <dir> --host build/tests/sim_trace_host      # this build twice, then against <dir>, line for line
tools/verify-sim-corpus.sh compare  --base <dir> --host <host> --files trace,recording.replay,exit   # the form for ANOTHER machine
tools/verify-sim-corpus.sh selftest --host build/tests/sim_trace_host                   # the tool's own controls (CONTROL BROKEN when one cannot fail)
tools/verify-sim-corpus.sh modes --host build/tests/sim_trace_host --headless-host build/tests/sim_trace_headless   # HU17, C7: the same corpus through the headless host, and across the modes (above: `corpus`)
tools/verify-sim-corpus.sh selftest-modes --host build/tests/sim_trace_host --headless-host build/tests/sim_trace_headless
tools/verify-sim-corpus.sh list
```

HU17 moves the tick loop out of `SupersonicApp::Run` and the first half must change nothing, which most pinned values cannot show: they
never run the app's loop, and the replay checkpoints that do are blind to the parent world-matrix cache physics reads (H1) and to the
pose a final checkpoint hashes (H3), because no pinned scene has a parented collider or an interpolated entity. So before any `src/`
change the unmodified app was run over `tests/trace/corpus.txt` (K1 to K22, 29 runs: the four pinned scenes, the same worlds at other
frame steps, a parented world, interpolated worlds, a scene load through TimeStutter and one through MainScene (which needs no
plugin, so that `test_simdriver` can be held to the real app's trace of a load), a clock edit, a replay past its end, corrupted checkpoints, an unreadable replay, an unwritable record path, a hull loaded inside a
tick), through `tests/sim_trace_host.cpp`: the real app as a
packaged game with `tests/trace/TraceLayer.hpp`, which writes one `T` line per tick, one `F` line per frame, an `S` line per scene
replacement and an `H` line (are the scripts resolved) in columns the hash cannot see, and `tests/trace/Extras.hpp`
(`SUPERSONIC_TRACE_EXTRAS`: `interp:<tag|*>`, `load@<tick>:<scene>`, `clockedit@<tick>:<seconds>`). Those traces are kept outside git
and every later commit must reproduce them: a trace that differs after a commit that meant to change nothing is a bug in the commit
(or in the corpus, which then has to be shown by reading the old code), never a value to re-record. The three frozen sources are
named by md5 in the base set's `MANIFEST`, and `compare` refuses a base made with other ones: a change to a frozen file regenerates
the base from the OLD tree built with the NEW file. The build copies `GameScripts` beside the host, and the trace's own `H` line (or a
`No script named '` line) makes a run whose plugin is missing NOT CHECKED (exit 77), because TimeStutter, RandomWalk and SignalDemo
would otherwise run script-less and read green. Each line also carries its pin (`pin=`), so a blind run fails when it is made.
These are same-machine values, never portable goldens, like the fixtures' baselines. `tests/test_simdriver.cpp` carries the half that
runs in every `ctest`, on every compiler: `LegacyFrame`, a frozen transcription of the old frame that reproduces the checkpoints the
real app recorded, and runs its replay, scene-load and stall halves against the real app's values for them.

What is stored per run is `trace`, `recording.replay`, `exit`, and `stdout` and `stderr` with the wall-time blocks, the pipeline
cache's own state lines (`cache/pipeline_cache.bin` is git-ignored: a tree without one says "Starting empty" where the base said
"Reusing") and CR at the end of a line removed, the run's folder written `@DIR@` and the checkout's own path `@ROOT@` (the engine
says where its assets resolve from), so a base compares from any checkout and any cache state; a run whose stored text still names
either fails by name. `compare` does not read one number of the stored stdout and stderr, the gamepad scan's milliseconds in
`[Input] Gamepad scan done in N ms; no gamepad.` (a clock reading that is 0 on one run and 1 on the next; both sides are read with it as
`@MS@`, and every other byte of the line and of the files is compared; control 12 of `selftest`). The stdout and stderr still name the machine (the device, the worker count, the audio device): **for another
machine compare `--files trace,recording.replay,exit`**. `compare` refuses a base with no `MANIFEST`, a line it was not asked for
(`--only K11` is not a line: K11a to K11d are), a comparison of no line, and an `--out` that holds a kept set, the base or anything
that is not a set; `record` replaces a kept set only with `--replace`, and only after the new one is made. The base is kept outside
git because it is a same-machine oracle; to move it to another machine, archive it with its `MANIFEST` and give the archive's md5
(`corpus-base.tar.gz`, md5 `d5158a9525f708578076197bc2cfe9b1`, 29 lines, its `MANIFEST` md5 `de5400009054ce9958b6dd620e4f8461`, is the cloud's; the laptop's own check is stronger and needs no
archive: [docs/planning/2026-11-29-hu17-local-handoff.md](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-11-29-hu17-local-handoff.md), step 14, builds the OLD tree (`83acb1e`, whose `src/` is the S9 tip's) from git there, records a base of its own with `record` and compares
the commit under test with it; run on the cloud box by those very commands it agrees with the kept base on every file but the wall-time `ms` ones).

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
count; assign scripts by name in the Inspector. The panel's **Rebuild scripts**
button runs that build itself (the `cmake` named in the `CMakeCache.txt` beside the
editor, or above it for a multi-config tree) and streams its output to the Console.

The engine loads a copy of the plugin, made beside it, so that a rebuild can write the original. Where no file can be made there (a game installed where its player
may not write, as under Program Files), it loads the plugin from where it is, logs that once and does not watch it.

Every load also logs `[HotReload] plugin identity: <file>, <n> bytes, fnv1a <16 hex>.`
of the file it opened. A **game** (`game.manifest` with `"Game": true`) loads the
plugin only when the manifest also says `"ScriptPlugin": true`; the editor and any
run that is not a game load it whenever it is there.

Disable the plugin with `-DSUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF`; the engine runs with
built-in scripts only.

## Shaders

CMake compiles the jobs of `cmake/ShaderJobs.cmake` - one `source|output|arguments` row each, twenty-three today, the one table
`CMakeLists.txt`, `tools/check.sh`, the pre-push hook and CI all read - to SPIR-V when a compiler is available. To do it by hand:

```bash
cmake --build build --target Shaders
```

This replaces `compile_shaders.bat`, which is gone: it named its shaders in a list of its own, which had drifted to four of the
twelve the build declared. The target is generated from the table, so it cannot fall behind the build in the first place.

### One compiler: the pin, the lock and the tool

The committed `.spv` are what ONE compiler makes of the committed GLSL: the Vulkan SDK in `assets/shaders/compiler.pin`
(`sdk 1.4.357.0`, `shaderc v2026.3`; CI installs exactly that SDK, and `tools/check.sh docs` fails if the two disagree; all 18
committed blobs reproduced under that SDK's Linux build on 28 December 2026, `frag_compact.spv` among them; on Windows the 17 there were on 11 November
reproduced then, and `frag_compact.spv` has not been compared there).
glslc's output is not stable across versions, and a Linux glslc once rewrote every committed blob in Penumbra with different
bytes, so the pin changes only by the owner's decision, in its own commit that rebuilds every blob.

`assets/shaders/shaders.lock` has one row per job: the output, a digest of the job's input (its arguments, its source and
every `#include` it reaches, CRLF as LF) and a digest of the blob. It is written by `tools/shaders.sh lock` under the pinned
compiler and by nothing else. It has had its rows since 28 December 2026 (written on the owner's Linux PC; the Outcome of
[docs/planning/2026-11-28-f3-local-handoff.md](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-11-28-f3-local-handoff.md)); a lock with a header and no rows means "no lock yet". With rows, anyone can
tell a stale blob from a clean one with no compiler: that is what makes a cloud session's GLSL edit visible.

`tools/shaders.sh <command>` (a `cmake -P` script, `tools/ShaderTool.cmake`, so it runs wherever CMake does, Git Bash on
the PC included; its header says everything):

| Command | What it does |
|---|---|
| `jobs` | The table, `source`, `output`, `arguments` tab separated. `tools/check.sh` and CI read it |
| `status` | Every job CLEAN, STALE (its source, an include or its arguments changed since the lock, or it has no row), COVERED (stale, and a pending handoff lists it) or BLOB-DRIFT (its input is as the lock says and the bytes are not: another compiler, a hand edit, or a commit without the lock). No compiler needed. Exit 0 clean, 1 stale, 2 blob drift, 3 usage. `--strict`, the merge gate and what a game runs before it bumps its engine pin, excuses nothing and fails on any pending handoff |
| `plan --base <ref>` | Which jobs' source or `#include` closure differ from the base: `May-change` and `Must-not-change`, and `Stale-jobs`, the three header lines of a handoff. `--handoff <file>` compares them with that file's |
| `verify` | Recompiles every job with the PINNED compiler and compares with the committed bytes. A compiler that is not the pin is refused with the words "not the pin" |
| `build` | The pinned compiler rewrites exactly the jobs that are not clean (`--all`: every job), through a temp file, so a blob whose bytes do not change keeps its modification time. It does not touch the lock |
| `lock` | `verify`, then writes the lock |
| `scratch --out <dir>` | ANY compiler, writing outside the tree: a run folder with the tree's assets and blobs made by whatever compiler there is, for iterating on a machine that has none of the pin. Refused where `<dir>/assets/shaders` is this checkout's or another's (the pin or the lock is there), and so is `SHADER_WORK`. Never committed |
| `consistency` | The pin against every `Install Vulkan SDK` step of `.github/workflows/ci.yml`, and a populated lock against the table. `tools/check.sh docs` runs it |

A `cmake -P` script cannot choose its exit status, so the tool ends every run with `shadertool-exit: <code> <word>` and the
wrapper turns that into the status. A comment-only edit to GLSL reads STALE until the owner's PC compiles it again, finds the
same bytes and re-locks: that is the price of needing no compiler to detect staleness, and it is meant. The lock is a tripwire
against accident, not a defence against someone who edits it.

`tools/check.sh shaders` checks the table against the disk, runs `status`, and, when it finds the pinned glslc (on `PATH`, then
`$VULKAN_SDK/bin`), `verify`: it ends with `N of N identical`. A glslc that is not the pin fails with "not the pin" unless
`--any-compiler` asks for a look. Without a glslc the recompile is NOT run, and it says so.

### The Shaders target, and a compiler that is not the pin

With the lock populated, the `Shaders` target runs `glslc --version` at configure time and compares it with the pin. The pin
writes into `assets/shaders` as it always did. Any other compiler - another glslc, or glslangValidator, whose `-V` makes
different bytes for the same names - writes into `<build>/shader-scratch/` instead, and CMake says so: **a GLSL edit then does
not reach a run built that way**; `tools/shaders.sh scratch` makes a run folder, and `-DSUPERSONIC_SHADERS_INTO_SOURCE=ON`
restores the old behaviour. `GLSL_COMPILER=OFF` (or `...-NOTFOUND`, as Penumbra's builds and Magic Portals' Apple jobs configure) means no compiler, as before.
A game's subproject build never builds the target unless it asks for it by name, as before.

### A wave of shader work

The cloud writes GLSL, C++, tests and UPGRADING entries and **never a `.spv`**: blobs are made on the owner's PC by the pinned
compiler, batched per wave. A batch lives on a branch `shaders/wave-<n>` with one handoff file,
`docs/handoffs/shaders/<date>-wave-<n>.md` (from `docs/handoffs/shaders/TEMPLATE.md`), whose header `plan` writes and the PC
checks, with the exact commands, each with its expected result, and an empty `## Outcome`. The branch lands as one squash commit
carrying source, blobs, lock, handoff and entries; `status --strict` runs again on `develop` before the push, because a squash onto
a branch that moved is where a stale lock slips in. After any cloud build `git status -- assets/shaders` must show nothing.

On a machine with no pinned compiler the cloud iterates with `scratch`, and earns trust in it by picture, never by bytes:
`tools/shader-equivalence.sh --exe <engine>` renders AllPasses and MainScene twice with the committed blobs and twice with scratch
blobs of the same sources, and says IDENTICAL, NEAR (at most 0.5 percent of pixels, at most 1/255 in a channel; guesses) or
DIFFERENT, with `--control` to show a deliberate edit reads DIFFERENT and `--base-ref` for the differential when the baseline
does not hold. Its scratch compiler is `tools/glslc_shim.py` over `libshaderc.so.1` when there is no glslc: installing one system
wide would make every CMake configure on the machine find it.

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
[docs/planning/2026-10-01-engine-hardening-plan.md](https://github.com/IvanCvetanovic/Supersonic-Engine/blob/v0.9.0/docs/planning/2026-10-01-engine-hardening-plan.md).

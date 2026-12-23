# Local verification handoff: the simulation driver, the recording session and the headless run (HU17), 30 November 2026

**Read this first if you are the agent asked to verify HU17 on the owner's laptops.**
It says what HU17 is, what the cloud session has and has not checked, and what to run, in order, with the result each step should give
*written down before it runs*. It is the twelfth document of this kind, after
[2026-11-11-local-verification-handoff.md](2026-11-11-local-verification-handoff.md),
[2026-11-28-e0-local-handoff.md](2026-11-28-e0-local-handoff.md) and the per-card handoffs beside it, and it points back to them for what they already say
(the rules, the machine record, the Smart App Control and `pwsh` surprises, absolute screenshot paths) instead of repeating it. Read the Rules of the E0
handoff once.

The work is the "Both laptops", "Both games" and "Eyes" legs of the verification of card [HU17](2026-11-27-plan/cards/HU17.md) in the
[detailed plan](2026-11-27-detailed-plan.md) (the card's design step 9 is this document). The tracker row for HU17 says "in review" and stays so until this
document's Outcome is in. The branch is `integrate/wave0a`; **the code to verify is the tip of `integrate/wave0a` that the message asking you to run this document names**
(a commit cannot name its own hash, so neither this document nor the tracker's HU17 row does; the row lists the stages' commits, and `git log -1` on the tip is the answer to "which one"),
and the HU17 commits in order are: C0 (the characterisation of the old loop, `1bef2f0` to `83acb1e`), C1 (`RecordingSession`, `bf3d0ec` to `6a2972c`), C2
(`FrameTiming`, `61b1f78` to `4dc13f5`), C3 (`SimulationDriver::Simulate`, `994f548` to `db2a424`), C4 (the other phases and `RunFrame`, `dc23bd5` to `cc5c34b`), C5
(the shared startup, `4940473` to `8152269`), C6 (the headless host, `2487b71` to `d70e99e`), C7 (the permanent gates, `6085e71` to `9c7a993`) and C8 (this
document, the step names, the ledger, `62e0314` and the commits after it). `git log --reverse --oneline 7b72507..HEAD` lists them. **Everything before `1bef2f0`
is the S9 tip (`bc4adc2`) plus the card, and `src/` is byte for byte the S9 tip's up to and including `83acb1e`** (`git diff --stat bc4adc2 83acb1e -- src` prints
nothing): that is the OLD tree, the oracle this whole card is held against, and step 14 builds it on your machine. C0, C7 and C8 change no file of `src/`.
Nothing has been pushed to `main`, no tag exists, no game has moved its pin.

**What HU17 does, in one paragraph.** The tick (twenty named steps) and the frame's phases that need no window, device, audio or editor moved out of
`SupersonicApp::Run` into `SimulationDriver`, the recording session into `RecordingSession`, the frame delta's arithmetic into `ComputeFrameDelta`, and the
constructor's startup into `ScriptPluginPath`, `SimulationDriver::PublishContext` and `LoadStartupWorld`, each move verbatim and held against the OLD binary's
traces. On top of them: `--headless`, `SimulationHost`, `RunHeadless`, `HotReloadEngine::LoadInPlace` and a second executable, `SupersonicHeadless`, which runs a
world with no window, device or audio in virtual time and ends in ONE verdict line and an exit status. **No hash, replay file, picture, `[Sim]` count or route
moved**: that is the claim, and it is the thing to be disproved. The cloud's numbers are GCC 13.3's and Clang 18.1.3's on Linux x64; yours are the first
from MSVC and from a second CPU.

**What is NOT in this card, on purpose:** converting the games' test pumps (neither game's engine pin contains the pacer or the driver; it waits for E0-pins and is
a follow-up the owner schedules), a dedicated server, S26's input source, and any repair of the three cadence-dependent behaviours the characterisation pinned (H1,
H3, H7: below). **Not done and optional:** a smaller link closure for `SupersonicHeadless` (the ImGui core is linked in; finding (a) below) and a CI job for the
headless gates (a suggestion, below).

Like the other records in this directory it is a dated snapshot: do not edit the sections above [Outcome](#outcome) to match what you find. Append to Outcome,
on a new branch, `local-verification-hu17`, and not to `main`.

## Rules

1. **A failing check is a finding, not an obstacle.** Do not weaken a test, widen a tolerance, delete an assertion, mark something Skipped or re-record a
   baseline, a golden, a pin, a corpus base or a hash to get green. **Never edit `LegacyFrame`** (the `legacy` namespace of `tests/test_simdriver.cpp`: the frozen
   transcription of the old frame), the three frozen trace sources (`tests/sim_trace_host.cpp`, `tests/trace/TraceLayer.hpp`, `tests/trace/Extras.hpp`) or
   `tests/trace/corpus.txt`: their md5s are in the base's `MANIFEST` and `compare` refuses a base made with other ones. A value that differs is reported with both
   values and the first differing line, and the run goes on.
2. **The expectation for every step is written down before it runs.** A result that differs from it is reported, not explained away.
3. **Commits are the owner's:** author and committer `IvanCvetanovic <icvetanovic99@gmail.com>`, no `Co-Authored-By` or session trailers. Do not push to `main`, do
   not tag, do not bump a game's engine pin, do not edit a game's `CLAUDE.md` or `DEVLOG.md`, do not open a pull request, and do not touch either game's working
   clone (step 20 says where its A/B runs).
4. **Run each executable once** where Smart App Control may refuse it (E0 handoff, Rule 4). `Not Run` is the machine. Read an exit code only from a process that
   started. **A gate that exits 77 is NOT CHECKED, never a pass**; report it as that.
5. **Record the machine** as in Rule 6 of the E0 handoff, for each laptop (OS build, CPU, every GPU Vulkan lists, driver, compiler and CMake versions, SDK), and add:
   the Visual Studio toolset (`cl` version), `git --version`, `bash --version` (the scripts want bash 4.4 or newer for empty arrays under `set -u`; Git Bash ships
   one), `command -v timeout` (it must print `/usr/bin/timeout`; **Windows' own `C:\Windows\System32\timeout.exe` is another tool, it waits for a key, and it would
   hang every limited run if a PATH put it first**), whether you ran an administrator shell (step 2 reads it), and `python --version` (3.8 or newer, for the
   optional fixtures and speed steps; nothing else here needs it).
6. **Run from a terminal, from the repository root** (the console rule in `AGENTS.md`): asset paths resolve against the working directory.
7. **No `.spv` changed.** `git status -- assets/shaders` is empty after every build.
8. **The trees.** Every command below uses `build` for the configure of the commit under test (the Visual Studio generator, `-A x64`, the configuration chosen at
   build time) and `build-old` for the old tree of step 14. Binaries then sit at `build\Release\SupersonicEngine.exe`, `build\Release\SupersonicHeadless.exe`,
   `build\Release\GameScripts.dll` and `build\tests\Release\<test>.exe`. **`tools/check.sh` is Linux and macOS** (its header says so): it does not run on Windows,
   so each leg it runs is run here one script at a time, from Git Bash, with its paths given. The scripts append no `.exe`: name the files in full. A command is
   given in the form that has RUN (Git Bash: the repository's scripts are bash) and, where one exists, in PowerShell; **no PowerShell form of any of these has been
   run**, and `tools/verify-replay.ps1`, including its `-Headless` switch, was written on a box with no `pwsh` (step 6 says what to do with a parse error).

## What the cloud checked, and how far that goes

All of it on one box: GCC 13.3 and Clang 18.1.3, glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe (Vulkan 1.4.318) under Xvfb where a window was
needed and NO display for the headless legs, four CPUs. The run numbers below are those of the C8 tip (`evidence-c8/`, outside git).

| What | Result at the tip |
|---|---|
| The build of every target, `-Werror` | GCC and Clang: no warning; `git status -- assets/shaders` empty |
| `ctest` over the whole tree (`SUPERSONIC_REQUIRE_DEVICE=1`, `xvfb-run -a`) | **79 entries: 78 Passed and `test_hotreload` Skipped** (the box is root: its read-only-folder contrast needs a process that cannot write; as an unprivileged user the same 116 checks end 0) |
| `test_simdriver` | 1788 checks, 0 failures (1774 with no plugin beside the binary, where it ends SKIPPED, exit 77); at least 62 worlds compared with the frozen transcription (the suite's own floor), at least 53 of them through `RunFrame`; floors 1774 whole, 813 driver-only (exact), 226 source-text (exact) |
| `test_launchoptions`, `test_hotreload`, `test_replay`, `test_debugdraw` | 6527, 116, 1469, 343 checks, 0 failures |
| `tools/check.sh docs` | counts, badge, table, registrations, paths, the tick's step table (`tools/verify-tick-steps.sh`), shader pin, golden tables agree |
| `tools/check.sh replay` | the eleven pinned replays (MainScene, TimeStutter, RandomWalk, SignalDemo and K9 to K12), each with both corrupted-checkpoint controls, then the stall, hold and seed probes |
| `tools/check.sh headless` (no display) | the four pins and K9 to K12 through the headless programs with both controls; two processes beside one plugin; the exit-code table (31 rows with the engine, 23 without); the link check with its four controls |
| `tools/check.sh corpus` | 24 corpus lines run by the windowed trace host and by the headless one on one tree: **every trace column equal on every line, `vp` and `asp` included**, the recordings byte-identical; 5 windowed-only anchors refused as designed; 12 recordings replayed across the modes both ways |
| The corpus against the OLD binary's traces | **identical on every file of all 29 lines (128 files)**; this build's host twice byte-identical; `selftest` held every control |
| `options`, `frames`, `speed`, `fixtures`, `validation` | exit 0 (the subproject leg; the startup paths; `[Counts]` and `[Sim]` of four scenes exact; 11 of 11 pictures; layers proven loaded) |
| Uninitialised memory | the sources built with `-ftrivial-auto-var-init=pattern` and `=zero`: `test_simdriver` 1788, K1, K9, K11a to d and K12 identical to the old binary's traces, MainScene's pin through `SupersonicHeadless` |
| Mutants | 310 patches over the stages (`docs/planning/2026-11-29-hu17-mutants/`), each shown against the gate meant to catch it; the few that nothing catches are listed in that README |

**What NOTHING here verified**, so that you do not read a green cloud as a verdict on it: **MSVC** (Debug and Release; every command below that builds is the first
build), **a second CPU** (every hash is from one machine; the cross-CPU claim is step 7's), **real GPUs and real displays** (lavapipe only; the pictures were held by
`fixtures` and `frames` on a software rasteriser), **the editor session by a person** (no gate drives the editor; step 17), **both games' suites** (neither game's
pin contains the pacer or the driver; step 20), **Android, iOS and macOS** (six new translation units compile into `SupersonicCore` for them and were compiled on
none; AppleClang and libc++ never ran the determinism suites), **the free-running branch of `Run` in a window** (step 18), **`pwsh`** (every `.ps1` form), **bash
older than 4.4**, and **ASan** (the orchestrator's single run over the final tree; this document does not claim one). Uninitialised memory is the one thing ASan does not see, and the cloud ran the card's
leg for it: the same sources built with `-ftrivial-auto-var-init=pattern` and again with `=zero` give `test_simdriver` 1788 checks, 0 failures, corpus lines K1, K9, K11a to d and K12 identical to the OLD
binary's traces (trace, recording and exit) and MainScene's four pinned checkpoints through `SupersonicHeadless` (`evidence-c8/20-auto-var-init.txt`); that is GCC on Linux, not MSVC (whose `/RTCs` and
`/sdl` are not asked for here).

**Three behaviours that depend on the cadence, found by the characterisation, pinned and NOT repaired** (ARCHITECTURE.md 8f says each in full; the owner decides
whether a Behaviour card fixes them): **H1**, a parented collider under a moving parent reads the parent's world matrix the previous frame left, so the same tick hashes
`767c2846df990bac` at one tick a frame (K9) and `dfc65f02ab21ca51` at 0.04 s (K10); **H3**, the final checkpoint of an interpolated world hashes the DRAWN pose, which
depends on alpha (K11a against K11b: `a2a03d74d31e2069` in the loop, `dc4a67859e950593` at the end); **H7**, a replay run past the end of an interpolated recording
diverges at its final checkpoint (K16a and K16b, and a headless replay given `--frames` past the end). Neither game is known to reach any of them (whether either
parents an interpolated entity was not checked; Magic Portals adds `InterpolatedTransformComponent` in code).

**Finding (a), the ImGui core is linked into every headless program.** `SupersonicHeadless` NEEDS only the C and C++ runtimes and defines no `glfw*`,
`Supersonic::Window`, `Supersonic::VulkanRenderer` or `Supersonic::EditorLayer` symbol, but 967 `ImGui::` symbols are in it, from four objects (`imgui.cpp`,
`imgui_draw.cpp`, `imgui_widgets.cpp`, `imgui_tables.cpp`; no backend): `PlayMode.cpp` calls `TimeTravelDebugger::Clear()`, and that object also defines
`RenderImGuiPanel`, so the linker takes it whole. The core needs no library, no window and no GPU, so the link check forbids what is a window or a GPU and PRINTS the
count; moving `RenderImGuiPanel` out of that object (about thirty lines of editor code) would let the check say "no `ImGui::` symbol". **Optional, for the owner; not
done.** (Done since, 23 December 2026: the panel is `src/editor/TimeTravelPanel.cpp`, the headless programs define no `ImGui::` symbol and the check forbids one; UPGRADING
"A headless program links no ImGui".)

## Steps

Each step: **Do** (Git Bash first, then PowerShell where one exists), **Expect** (written before it ran, with the cloud's number), and **If it differs**, with what
kind of finding it is. `R` is the repository root; `P` is "the pin" of a scene, from the table under step 4. Run them in this order: 1 to 4 decide whether the rest
means anything (a build that fails or a suite that fails ends the run); 5 to 12 are the pins and the headless claims; 13 to 16 are the corpus; 17 onwards are the people,
the games and the platforms.

### 1. MSVC: the first build of everything HU17 added, Debug and Release

**Do.**

```bash
# Git Bash
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug   --parallel 4 2>&1 | tee build-debug.log
cmake --build build --config Release --parallel 4 2>&1 | tee build-release.log
grep -E 'warning C|error C' build-debug.log build-release.log
```

```powershell
# PowerShell
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug   --parallel 4 2>&1 | Tee-Object build-debug.log
cmake --build build --config Release --parallel 4 2>&1 | Tee-Object build-release.log
Select-String -Path build-*.log -Pattern 'warning C|error C'
```

Fallback: configure without `SUPERSONIC_WERROR` and read the warnings.

**Expect.** The search prints nothing and every target is built: `SupersonicEngine`, **`SupersonicHeadless`**, `GameScripts`, every `test_*`, `sim_trace_host`,
**`sim_trace_headless`**, **`headless_probe_host`**, `replay_stall_host`. The new translation units of `SupersonicCore` are `RecordingSession.cpp`,
`SimulationDriver.cpp`, `ScriptPluginPath.cpp`, `StartupWorld.cpp`, `SimulationHost.cpp`, `HeadlessRun.cpp` (the C6 target's own `main` is `src/headless_main.cpp`); the
files HU17 edited are `SupersonicApp.cpp`/`.hpp`, `LaunchOptions.cpp`, `main.cpp`, `HotReloadEngine.cpp` and `ViewportInfo.hpp`.

**If it differs.** An MSVC-only warning or error is a finding with the compiler's text and the file. The candidates to read first, none seen anywhere: a lambda
that captures `this` as the initialiser of the LAST member of `SupersonicApp` (`/W4`); `std::filesystem::path` in a braced list of two paths (`test_replay`);
`static ReplayCheckpoint none;` in `checkpointOf`; `std::to_string` of `uint64_t`; `std::snprintf` with `%016llx` and `unsigned long long`; `std::nextafter` on `float`;
`std::numeric_limits<float>::quiet_NaN()` under `/fp:precise`; `[[nodiscard]]` on an inline function (all `test_replay` and `test_simdriver`); `std::atomic`,
`<filesystem>` and `<fstream>` in `SimulationHost.cpp`; `<locale>` and `std::snprintf` in `HeadlessRun.cpp`; `_dupenv_s` in both headless test hosts; and the
POSIX-only `dlopen`/`RTLD_NOLOAD` code of `HotReloadEngine.cpp` and `test_hotreload.cpp` (guarded; a Windows branch uses `GetModuleHandleA`, written and never run
there). A warning under `/fp:fast` or contraction that changes `ComputeFrameDelta`'s bits is step 3's finding, not this one's.

### 2. Every suite, Debug and Release

**Do.**

```bash
# Git Bash, and the same from PowerShell
ctest --test-dir build -C Debug   --output-on-failure
ctest --test-dir build -C Release --output-on-failure
ctest --test-dir build -N -C Release | tail -1        # the count, read before the run
```

Run them from the repository root, in an ordinary (not administrator) shell, and once more in an administrator shell if you have one (the one difference below).

**Expect.** `ctest -N` prints `Total Tests: 79`. Every entry Passed except: `test_reporttext` **Skipped** without a JDK; `test_hotreload` **Skipped** (exit 77) where the process can
write into a read-only folder (root on Linux; on Windows probably every user, see step 3: not measured) and Passed where it cannot; `test_device` and
`test_gpupass` Passed with a Vulkan device (set `SUPERSONIC_REQUIRE_DEVICE=1` to make a missing one a failure). **`test_simdriver` should end Passed with `1788 checks, 0 failures` in every configuration**: the build copies the sample plugin beside the test binary
(`sim_trace_host_plugin`, a custom target that `sim_trace_host` and `test_simdriver` both depend on, which copies `$<TARGET_FILE:GameScripts>` into `$<TARGET_FILE_DIR:sim_trace_host>`,
and that is `build\tests\Release\`, the folder `test_simdriver.exe` is built into too). Measured on the cloud box with a Ninja Multi-Config tree (GCC, not a Visual Studio generator):
`tests/Release/GameScripts.so` beside `tests/Release/test_simdriver`, `1788 checks, 0 failures`, exit 0; the same binary copied ALONE to another folder said `1774 checks, 0 failures`, NOT CHECKED for the
two plugin cases and exit 77. So `1774` and Skipped on your machine means the copy did not happen (look for `build\tests\Release\GameScripts.dll`): a finding about the build, not a correct outcome.

**If it differs.** A Debug failure that is a message on stderr and exit code 3 is MSVC's checked STL turning an out-of-range subscript into an abort: a finding
with the suite and the case (the harness prints it). Any other failure is a finding; none of the cases is to be loosened.

### 3. The oracle suite and its neighbours, by name, with their counts

**Do.**

```bash
# Git Bash
for t in test_simdriver test_launchoptions test_hotreload test_replay test_debugdraw; do
  for c in Debug Release; do echo "== $t $c"; "build/tests/$c/$t.exe" 2>&1 | tail -3; echo "exit $?"; done
done
```

```powershell
foreach ($t in 'test_simdriver','test_launchoptions','test_hotreload','test_replay','test_debugdraw') {
  foreach ($c in 'Debug','Release') { "== $t $c"; & "build\tests\$c\$t.exe" 2>&1 | Select-Object -Last 3; "exit $LASTEXITCODE" }
}
```

**Expect** (each in both configurations):

| Suite | Expect |
|---|---|
| `test_simdriver` | `1788 checks, 0 failures` and exit 0 (the build copies `GameScripts.dll` beside the binary; `1774` and exit 77 means it is not there, a finding, and copying it by hand is only a way to carry on); floors 1774 whole, 813 driver-only and 226 source-text, the last two EXACT; at least 62 worlds compared, at least 53 through `RunFrame` (the suite fails below that) |
| `test_launchoptions` | `6527 checks, 0 failures` (one more under Windows is possible: a floor is a lower bound; read it) |
| `test_hotreload` | `116 checks, 0 failures`, and either exit 0 (the read-only-folder contrast was made) or exit 77 with a `SKIPPED:` line (it could not be). **Not measured on Windows, and 77 for every user is the likelier answer**: the suite makes the folder read-only with `std::filesystem::permissions(owner_read\|owner_exec)`, which on Windows only sets the read-only attribute, and Windows does not refuse the creation of files in a folder for it, so the suite's own probe (it opens a file there) would find the folder writable and say NOT CHECKED. Report which one you got in an ordinary shell and in an administrator's, with the `SKIPPED:` line; either is an honest result, and neither is a failure of HU17 |
| `test_replay` | `1469 checks, 0 failures` |
| `test_debugdraw` | `343 checks, 0 failures` |

**If it differs.** `test_simdriver` is the ONE comparison of the old tick and frame against the new that runs under MSVC (the frozen transcription `LegacyFrame` against
`SimulationDriver`, at least 62 worlds). A world that differs names itself and prints the first differing line of the trace, of the owners' state or of the recording: **a finding,
never an edit of `LegacyFrame`, of a case, of a floor or of a value.** MainScene's four checkpoints failing is a BUG (they are the old pins, which MSVC has reproduced
since S6); K9, K10, K11a, K11b or K12 failing is a prediction that failed (they were recorded on GCC and Clang 18 agrees): report both values. A bit that differs between
`ComputeFrameDelta` and its frozen copy is a finding about a flag (`/fp:fast`, or contraction on a target with FMA) or about the compiler, never about the arithmetic:
both are in one translation unit with the same flags. `testLoadInPlaceSaysWhatItDidAndGivesBackWhatItOpened`'s "is it still mapped" check is
`GetModuleHandleA(path)` on Windows and was written and never run there: a FAIL on it is either the engine leaving a refused DLL mapped or `GetModuleHandleA` not matching
a path as `LoadLibrary` was given it; read which.

### 4. The pinned replays through the real app, and the four pins' values

**Do.** The four scenes and their pins (the same text as `PIN_*` at the top of `tools/check.sh`):

| Scene | `P` (the pin) | Ticks |
|---|---|---|
| `assets/scenes/MainScene.scene` | `0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0` | 180 |
| `assets/scenes/TimeStutter.scene` | `0:6b1ecbde79b924fa,60:2b227727a80e7ed2,105:ca98dbe68e95102f` | 105 |
| `assets/scenes/RandomWalk.scene` | `0:f465c7a6937e3500,60:90f318ef7d4b0dbe,120:9aeeb8985b0e3984,180:aaa6b04ec8e48823` | 180 |
| `assets/scenes/SignalDemo.scene` | `0:6cc46ebd12855acd,60:5ea63bf26c504a49,120:bfefa06d65932525,180:92bb440d1eb04573` | 180 |

```bash
# Git Bash: the engine as it is, then as a packaged game; the same line for the other three scenes with their --scene and pin
bash tools/verify-replay.sh --exe build/Release/SupersonicEngine.exe --scene assets/scenes/MainScene.scene --expect-checkpoints 0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0
bash tools/verify-replay.sh --exe build/Release/SupersonicEngine.exe --packaged --scene assets/scenes/MainScene.scene --expect-checkpoints 0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0
```

```powershell
pwsh tools/verify-replay.ps1 -Config Release -Scene assets/scenes/MainScene.scene -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
# the same with -Scene assets/scenes/<TimeStutter|RandomWalk|SignalDemo>.scene and the pin of the table
```

(`--packaged` and the tick-60 control are bash only; the PowerShell form of the tick-60 control is written and NOT run. The plugin sits beside the engine in a
packaged copy, and a multi-config tree's `GameScripts.dll` is in `build\Release\` beside `SupersonicEngine.exe`, which is where the script looks.)

**Expect**, for each of the eight runs: `checkpoints are the pinned ones: <P>`, `Replay reproduced N of N recorded tick(s)` with N = 180, 105, 180 and 180, the
last-checkpoint control `diverged at tick` 180, 105, 180 and 180, and (bash) the mid-run control failing AT tick 60 and naming no later one (TimeStutter has checkpoints at 0, 60 and 105, so its mid-run control still fails at tick 60 but prints
`(NOT CHECKED here: the first-divergence-kept guard. This recording has one checkpoint between tick 60 and its last ...)`, which is correct: corpus line K18b holds that guard). **A packaged checkpoint equals the editor-mode one**
(the card's step 0, "H6": the pins were recorded by the editor-mode app, and the cloud measured every packaged one equal to it; the one difference between the modes is the
per-tick `view` lines of the recording, which the hash does not read).

**If it differs.** An OLD pin that moved is **a bug, never a value to re-pin**: report both lists. A packaged checkpoint that differs from the editor-mode one is H6
failing on MSVC, a finding for the owner before anything else here.

### 5. The corpus's own pins, K9 to K12, through the windowed trace host

**Do.** The trace host is the real app as a packaged game with a recording observer (`tests/sim_trace_host.cpp`, frozen). In Git Bash, from `R`:

```bash
H=build/tests/Release/sim_trace_host.exe
C="--packaged --exe $H --frames 120 --window 320x180"
bash tools/verify-replay.sh $C --scene tests/smoke/driver_parented.scene --expect-checkpoints 0:d0fd46f96f7a3a71,60:767c2846df990bac,120:accb177e80e41b8c
bash tools/verify-replay.sh $C --scene tests/smoke/driver_parented.scene --step 0.04 --expect-checkpoints 0:d0fd46f96f7a3a71,60:dfc65f02ab21ca51,120:5848a79523936935,180:325d724db7d41158,240:02f71bf4caa743c6,287:cb469cd142cff4f1
bash tools/verify-replay.sh $C --scene assets/scenes/MainScene.scene --step 0.04 --env 'SUPERSONIC_TRACE_EXTRAS=interp:*' --expect-checkpoints 0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0,240:a325a94796efdb26,287:5ad917664ecb9e2a
bash tools/verify-replay.sh $C --scene assets/scenes/MainScene.scene --env 'SUPERSONIC_TRACE_EXTRAS=interp:*' --expect-checkpoints 0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:dc4a67859e950593
bash tools/verify-replay.sh $C --scene assets/scenes/RandomWalk.scene --step 0.04 --env 'SUPERSONIC_TRACE_EXTRAS=interp:*' --expect-checkpoints 0:f465c7a6937e3500,60:90f318ef7d4b0dbe,120:9aeeb8985b0e3984,180:aaa6b04ec8e48823,240:5eefd0a74b3f0b9e,287:f15c249421da6486
bash tools/verify-replay.sh $C --scene assets/scenes/RandomWalk.scene --env 'SUPERSONIC_TRACE_EXTRAS=interp:*' --expect-checkpoints 0:f465c7a6937e3500,60:90f318ef7d4b0dbe,120:5cc1cf55bf80b724
bash tools/verify-replay.sh $C --scene tests/smoke/driver_parented.scene --step 0.04 --env 'SUPERSONIC_TRACE_EXTRAS=interp:parent' --expect-checkpoints 0:d0fd46f96f7a3a71,60:3c6b860216f3ef26,120:b9cedab23f084d6e,180:7df787c3bb95fd89,240:0eafd067e0518dcf,287:6bebd6f7cb43fb22
```

These are the seven calls of `verify_corpus_pins` in `tools/check.sh` (K9 at one tick a frame, K10 at 0.04 s, K11a to K11d, K12); `tools/check.sh replay` and `headless`
read the one function. PowerShell has no `--packaged`, `--step` or `--env`: run the same by hand, setting `$env:SUPERSONIC_TRACE_EXTRAS='interp:*'` (and `'interp:parent'`
for the last) before the host, `--fixed-step 0.04` for the 0.04 s lines, and `Remove-Item Env:SUPERSONIC_TRACE_EXTRAS` after.

**Expect**, per line, `checkpoints are the pinned ones` and `Replay reproduced N of N`; the corrupted-checkpoint controls caught at their ticks. K9 against K10 is **H1**
made visible: tick 60 is `767c2846df990bac` against `dfc65f02ab21ca51`; K11a's tick 120 equals MainScene's (`a2a03d74d31e2069`) and K11b's final one is
`dc4a67859e950593` (**H3**); both are PINNED findings, not bugs of this stage.

**If it differs.** These are the new pins (recorded on the OLD code, GCC 13.3, Linux): one that differs on MSVC is a **prediction that failed**, a cross-compiler
finding, reported with both lists and never re-pinned.

### 6. The four pins through `SupersonicHeadless`, which needs no window

**Do.**

```bash
# Git Bash: plain, then --packaged; the same four scenes and pins as step 4
bash tools/verify-replay.sh --headless --exe build/Release/SupersonicHeadless.exe --scene assets/scenes/MainScene.scene --expect-checkpoints <P>
bash tools/verify-replay.sh --headless --packaged --exe build/Release/SupersonicHeadless.exe --scene assets/scenes/MainScene.scene --expect-checkpoints <P>
# and K9 to K12 through the headless trace host (step 5's seven lines with --headless added and --exe build/tests/Release/sim_trace_headless.exe)
```

```powershell
# written, NOT RUN (no pwsh where it was written): the same three steps and both controls
pwsh tools/verify-replay.ps1 -Headless -Config Release -ExePath build\Release\SupersonicHeadless.exe -Scene assets/scenes/MainScene.scene -ExpectCheckpoints "<P>"
```

By hand, which is the fallback and always works: `build\Release\SupersonicHeadless.exe --scene assets/scenes/MainScene.scene --frames 180 --record x.replay`, then
`--replay x.replay`.

**Expect**, for each scene: `checkpoints are the pinned ones`, `Replay reproduced N of N` (N = 180, 105, 180, 180), the last-checkpoint control `diverged at tick` 180,
105, 180 and 180, the mid-run control at tick 60, and the result line `[Headless] scene=<scene> step=0.0166666675 frames=<F> ticks=<T> recorded=<N or -> hash=<16 hex>
result=ok` with exit 0 (MainScene: `hash=146038be260a03e0`, its last checkpoint). By hand: the record prints `[Record] Recording ... to x.replay.` and a `result=ok` line, the
replay prints `Replay reproduced 180 of 180 recorded tick(s) across 4 checkpoint(s).` and the same hash.

**If it differs.** A pin that moved is a bug and never a value to re-pin. **A PowerShell parse or runtime error is a defect of the script with PowerShell's text** (a
first draft's `-Exe` parameter was the script's own `$exe`, PowerShell variable names being case-insensitive, and was renamed on reading): report the line, and use the
bash form, which has run, for the verdict.

### 7. Across the modes, and across the two CPUs (the card's row 8)

**Do.** Record on one laptop, replay on the other, and the reverse, in both modes. On laptop A:

```bash
# Git Bash. On A (the recordings go to an absolute path so that they can be copied):
build/Release/SupersonicHeadless.exe --scene assets/scenes/MainScene.scene --frames 180 --record /c/tmp/A-headless-main.replay
build/Release/SupersonicEngine.exe --hidden --frames 180 --fixed-step --scene assets/scenes/MainScene.scene --record /c/tmp/A-windowed-main.replay
# Copy both files to B, then on B:
build/Release/SupersonicHeadless.exe --scene assets/scenes/MainScene.scene --frames 180 --replay /c/tmp/A-headless-main.replay
build/Release/SupersonicHeadless.exe --scene assets/scenes/MainScene.scene --frames 180 --replay /c/tmp/A-windowed-main.replay
build/Release/SupersonicEngine.exe --hidden --frames 180 --fixed-step --scene assets/scenes/MainScene.scene --replay /c/tmp/A-headless-main.replay
build/Release/SupersonicEngine.exe --hidden --frames 180 --fixed-step --scene assets/scenes/MainScene.scene --replay /c/tmp/A-windowed-main.replay
# and the checkpoint lines of the two modes' recordings of the same run (prints nothing when equal):
diff <(grep '^checkpoint' /c/tmp/A-headless-main.replay) <(grep '^checkpoint' /c/tmp/A-windowed-main.replay)
```

```powershell
# PowerShell, the same commands with the paths of your choice; the comparison:
build\Release\SupersonicHeadless.exe --scene assets/scenes/MainScene.scene --frames 180 --record C:\tmp\A-headless-main.replay
build\Release\SupersonicHeadless.exe --scene assets/scenes/MainScene.scene --frames 180 --replay C:\tmp\A-headless-main.replay
Compare-Object (Select-String -Path C:\tmp\A-headless-main.replay -Pattern '^checkpoint').Line (Select-String -Path C:\tmp\A-windowed-main.replay -Pattern '^checkpoint').Line
```

Then the same with the roles swapped (record on B, replay on A), and for TimeStutter, RandomWalk and SignalDemo (their `--scene`, `--frames 180` for the record and the replay alike:
TimeStutter holds the world for 30 ticks and hit-stops twice, so 180 frames record 105 ticks), and for K9, K11 and K12 through the two trace hosts with their
`SUPERSONIC_TRACE_EXTRAS` lines of step 5 (`sim_trace_headless.exe` takes `--window 320x180 --fixed-step` and no `--hidden`).

**Expect.** Every replay prints `Replay reproduced N of N recorded tick(s)` and exits 0; the headless one also `result=ok`, and a MainScene replay's `hash=146038be260a03e0`.
**The `checkpoint` lines of a windowed and a headless recording of the same run are equal** (compare `grep ^checkpoint`, never the whole file: the per-tick `view` lines
differ between a window's rectangle and the virtual view unless `--window` equals the window). On the cloud, MainScene recorded headless replays windowed and the
reverse, with four equal `checkpoint` lines (`evidence-c8/11-cross-mode-by-hand.txt`).

**If it differs.** An old pin that differs between the two CPUs is a bug; a NEW pin (SignalDemo's, K9 to K12) that differs is a cross-CPU finding with both values. Nothing
is re-recorded. No result of this kind has ever been recorded for the engine (the plan found none), so this step is also the first.

### 8. No Vulkan import in the headless program

**Do.**

```bash
# Git Bash (a Visual Studio developer prompt)
dumpbin /dependents build/Release/SupersonicHeadless.exe        # fallback: link /dump /imports build/Release/SupersonicHeadless.exe
dumpbin /dependents build/tests/Release/test_simdriver.exe
dumpbin /dependents build/Release/SupersonicEngine.exe          # the control: it must list vulkan-1.dll
```

```powershell
dumpbin /dependents build\Release\SupersonicHeadless.exe
```

**Expect.** `SupersonicHeadless.exe` and `test_simdriver.exe` list no `vulkan-1.dll`; `SupersonicEngine.exe` does. (Since 23 December 2026 no ImGui is linked in either; finding (a) is closed.) (On Linux the equivalent is `tools/verify-headless-link.sh`, which does not run here: it reads ELF with GNU `readelf` and `nm` and prints NOT CHECKED, exit 77, anywhere
else.)

**If it differs.** A `vulkan-1.dll` in the headless program: which import pulled it in is the finding, and what to do is the owner's.

### 9. The exit-code table, read off real processes

**Do.** The script names `$B/SupersonicHeadless`, `$B/tests/headless_probe_host` and (with `--engine`) `$B/SupersonicEngine`, with no extension, and a Visual Studio tree keeps
them in three places, so lay out a scratch folder with the names it reads:

```bash
# Git Bash
S=/c/tmp/hu17-table; rm -rf "$S"; mkdir -p "$S/tests"
cp build/Release/SupersonicHeadless.exe build/Release/SupersonicEngine.exe build/Release/GameScripts.dll "$S/"
cp build/tests/Release/headless_probe_host.exe "$S/tests/"
bash tools/verify-headless-exit-table.sh "$S" --engine
bash tools/verify-headless-exit-table.sh "$S" --selftest
```

The script appends no `.exe`; MSYS normally resolves the bare name of an `.exe` for a path test and for exec, and **that has not been tried**. If every row says its program is
missing, that is a defect of the script on Windows (report the first line it printed, and do not edit a row): the rows are the status and the sentence of the commands in
its text, which you can run by hand.

**Expect.** `31` PASS lines with `--engine` (23 without) and `every row of the exit-code table held.`; `--selftest` prints `selftest: every control held.` (one wrapper
that turns every exit 2 into 1 fails 14 rows, one that drops stderr fails 19, one that does nothing and exits 0 fails 23, the plain wrapper passes 23, and a row run
against a program that hangs fails with 124 in one second). The rows are the status and one sentence of stderr or stdout of every way a headless run can end, and of
`SupersonicEngine --headless` (no `supersonic.log` is written beside the copy).

**If it differs.** A `FAIL` names its row. A status of 124 is a program that hung past `SUPERSONIC_EXIT_TABLE_LIMIT` (120 s by default) or `timeout` resolving to
Windows' own tool (Rule 5).

### 10. Two processes beside one plugin, and the plugin folder

**Do.** Two copies of one run started together beside one `GameScripts`, the folder listed every 10 ms, the folder's own modification and change times read before and after:

```bash
# Git Bash (needs GNU stat, timeout and a display for control (b))
SUPERSONIC_REQUIRE_DISPLAY=1 bash tools/verify-headless-two-process.sh --exe build/Release/SupersonicHeadless.exe --windowed-exe build/Release/SupersonicEngine.exe
```

(`GameScripts.dll` must sit beside `SupersonicHeadless.exe`, which `build\Release\` has; without `--windowed-exe` control (b) says NOT CHECKED, and with
`SUPERSONIC_REQUIRE_DISPLAY=1` that is a failure. There is no PowerShell form: the script is bash.)

**Expect.** Both runs exit 0, both log `[HotReload] loaded GameScripts... with N script(s)`, both print the same `[Headless] ... hash=<16 hex> result=ok`, no `*.loaded*` or
`*.staged` file appears beside the plugin at ANY poll (at least 25 polls were made; the cloud's: 232 to 259), and the folder's times are unmoved. The last line is
`two-process leg: passed (both exit 0 with one hash and the plugin loaded, N polls, nothing written beside the plugin, the folder's times unmoved), and every control that
could run held.` The cloud's hash for the default 1,000,000 frames of MainScene is `d2da724fd2521b93` (a faster machine is given four times the frames, up to three times, and the
script says so; a hash for another frame count is not comparable). **Control (b) runs the windowed engine in a folder of its own and must SEE its copy of the plugin**
(`GameScripts.loaded1.dll`; the cloud saw it in 128 of 132 polls): that is the proof that the pattern the leg looks for is still what the windowed app writes.

**If it differs.** A stray file or moved times: the headless host wrote or deleted something beside the plugin, which is the property (HotReloadEngine::LoadInPlace opens a
plugin from its own path and writes nothing); report the name. Both hashes equal but differing from `d2da724fd2521b93` at 1,000,000 frames and no repetition: a
cross-compiler or cross-CPU finding (a 1,000,000-tick MainScene state hash), with both values. **Windows keeps a loaded DLL locked for the run**, which the headless run
accepts (a rebuild of `GameScripts` while it runs fails to write): that is not a finding. `FAIL ... status 124` is `timeout` resolving to the wrong tool (Rule 5).
`test_hotreload`'s read-only-folder contrast (step 2, as an ordinary user) is the other half of this claim: a plugin folder that cannot be written loads in place and not
through the copy.

### 11. The two startup paths no corpus line runs

**Do.**

```bash
# Git Bash (it wraps the engine in xvfb-run only on Linux with no display)
SUPERSONIC_REQUIRE_DISPLAY=1 bash tools/verify-startup-paths.sh --exe build/Release/SupersonicEngine.exe --headless-exe build/Release/SupersonicHeadless.exe
```

**Expect.** Last line `startup paths: held (the two paths no corpus line runs print the lines and exit with the status the unmodified app did), and every control held.`, exit 0.
Its cases, with the lines the OLD binary printed (measured once on it, before any `src/` line moved; `evidence-c7/c-startup-old-binary.txt`): **P1** a packaged game whose
`game.manifest` names `"StartupScene": "assets/scenes/MainScene.scene"` and no `--scene`: exit 0, `[SupersonicApp] Loaded 18 entities from assets/scenes/MainScene.scene.`,
`[PlayMode] Entering play mode (scene snapshotted).`, no `Falling back`; **P2** `--scene tests/smoke/there_is_no_such_scene.scene`: exit 0, `[SupersonicApp] Falling back to the
built-in scene.`, the same Play line, no `Loaded N entities from`; **P3** the manifest naming the missing scene itself; **P4** and **P5** the same through `SupersonicHeadless`
(P5: a scene that does not load is REFUSED, exit 2, `[Headless] the scene did not load`, no result line: the two programs differ in the status by design).

**If it differs.** A different line or exit status is the startup's order or answer having moved: **a finding with the engine's own lines** (the log wording is the same code
on Windows). A control that does not fail is reported as `CONTROL BROKEN`.

**The plugin lookup in a packaged folder** (`ScriptPluginPath`, moved out of the constructor word for word):

```bash
# Git Bash, from R
F=/c/tmp/hu17-pkg; rm -rf "$F"; mkdir -p "$F"
cp build/Release/SupersonicEngine.exe build/Release/GameScripts.dll "$F/"; printf '{"Game": true, "Title": "t"}' > "$F/game.manifest"
"$F/SupersonicEngine.exe" --hidden --frames 2 --fixed-step --window 320x180 --scene assets/scenes/MainScene.scene
rm "$F/GameScripts.dll"
"$F/SupersonicEngine.exe" --hidden --frames 2 --fixed-step --window 320x180 --scene assets/scenes/MainScene.scene
```

```powershell
$F = "$env:TEMP\hu17-pkg"; Remove-Item -Recurse -Force $F -ErrorAction SilentlyContinue; New-Item -ItemType Directory $F | Out-Null
Copy-Item build\Release\SupersonicEngine.exe, build\Release\GameScripts.dll $F; '{"Game": true, "Title": "t"}' | Set-Content "$F\game.manifest"
& "$F\SupersonicEngine.exe" --hidden --frames 2 --fixed-step --window 320x180 --scene assets/scenes/MainScene.scene
Remove-Item "$F\GameScripts.dll"; & "$F\SupersonicEngine.exe" --hidden --frames 2 --fixed-step --window 320x180 --scene assets/scenes/MainScene.scene
```

**Expect** (cloud, Linux, `GameScripts.so`): with the plugin, `[GameRuntime] Running as a packaged game: t (assets/scenes/MainScene.scene).`, fifteen `[ScriptRegistry] Registered plugin script '<name>'.` lines
(`OrbitScript` first, `RandomWalkScript` last) and `[HotReload] loaded GameScripts.so with 15 script(s) (reload #1).`; with the plugin removed, no such line, `[HotReload] plugin not present
(GameScripts.so); built-in scripts only.` and exit 0. A different count of scripts is a finding about the plugin you built, not about the lookup; no `Registered` line with the plugin beside the
executable is the lookup (`ScriptPluginPath`'s first leg) having moved. (`evidence-c8/19-packaged-plugin-lookup.txt`.)

### 12. A game's view of the engine: no editor, plugin, suite or headless program unless it asks

**Do.** `tests/subproject/CMakeLists.txt` is a game's `CMakeLists.txt` in a few lines (`add_subdirectory` of this checkout as the engine, no `SUPERSONIC_*` option). Use fresh
folders (a kept tree remembers an option's first value; `tools/check.sh options` clears them with `-U`, which a fresh folder does not need):

```bash
# Git Bash; the PowerShell form is the same cmake lines
cmake -S tests/subproject -B build-sp -G "Visual Studio 17 2022" -A x64
cmake --build build-sp --config Release --target subproject_probe --parallel 4
ctest --test-dir build-sp -C Release --no-tests=error
cmake -S tests/subproject -B build-sp-asked -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_BUILD_HEADLESS=ON -DSUPERSONIC_SUBPROJECT_EXPECT_HEADLESS=ON
cmake --build build-sp-asked --config Release --target SupersonicHeadless --parallel 4
cmake -S tests/subproject -B build-sp-wrong -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_BUILD_HEADLESS=ON      # the control
```

**Expect.** The first configure passes, the probe suite builds and `ctest` reports `100% tests passed, 0 tests failed out of 1` (the cloud's: `1/1 Test #1: subproject_probe`);
the second configure passes and builds `SupersonicHeadless` (a game that ASKS gets the target); **the third FAILS**, with `SUBPROJECT PROBE: SUPERSONIC_BUILD_HEADLESS is ON in a
subproject build` and `Configuring incomplete` (a probe that cannot fail proves nothing). This holds UPGRADING's claim that a game gets neither the option nor the target
unless it asks. (Cloud, Ninja, cold: about two minutes; `evidence-c8/09-subproject-by-hand.txt`.)

**If it differs.** A configure that passes where the third must fail, or a first configure that fails with `the engine as a subproject made the target X`: a CMake default
that stopped looking at `SUPERSONIC_IS_TOP_LEVEL`; the name in the message is the finding. A compile error in the probe suite under MSVC is a finding with the compiler's text.

### 13. The corpus tool's own controls

**Do.**

```bash
# Git Bash
bash tools/verify-sim-corpus.sh selftest --host build/tests/Release/sim_trace_host.exe                 # needs a display; about a minute on the cloud
bash tools/verify-sim-corpus.sh selftest-modes --host build/tests/Release/sim_trace_host.exe --headless-host build/tests/Release/sim_trace_headless.exe   # no display; under a second
```

**Expect.** `selftest: every control held.` and `selftest-modes: every control held.` Control 6 of `selftest` may print `NOT RUN` where `build/Release` or `build/Debug` of the
checkout holds a `GameScripts.dll` (a Visual Studio tree: the engine finds it from the working directory), which is said and fine; control 6b holds the same claim. The tool does
not read `SUPERSONIC_REQUIRE_DISPLAY` (that is `tools/check.sh`'s); exit 77 is NOT CHECKED (no window, or a plugin that did not resolve), never a pass.

**If it differs.** Any `CONTROL BROKEN` is a finding with its text: a comparison that cannot fail is reported before it is used.

### 14. The OLD tree on your machine, the base it records, and this build against it

This is the card's proof, and the cloud's version of it is the old binary's traces kept outside git. **Do not take the cloud's base on trust: make your own from git**, with
MSVC, on your CPU, from the OLD source. `83acb1e` has `src/` byte for byte the S9 tip's (`git diff --stat bc4adc2 83acb1e -- src` prints nothing) and already carries the
frozen trace host, the corpus and the tool.

**Do.**

```bash
# Git Bash, from R
git worktree add ../Supersonic-old 83acb1e
(cd ../Supersonic-old && cmake -B build-old -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON \
   && cmake --build build-old --config Release --parallel 4 --target sim_trace_host GameScripts)
bash tools/verify-sim-corpus.sh record  --host ../Supersonic-old/build-old/tests/Release/sim_trace_host.exe --out ../corpus-base-laptop
bash tools/verify-sim-corpus.sh compare --base ../corpus-base-laptop --host build/tests/Release/sim_trace_host.exe
```

```powershell
# PowerShell: the git and cmake parts; `record` and `compare` are bash scripts, so run those two in Git Bash
git worktree add ..\Supersonic-old 83acb1e
cmake -S ..\Supersonic-old -B ..\Supersonic-old\build-old -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build ..\Supersonic-old\build-old --config Release --parallel 4 --target sim_trace_host GameScripts
```

(Run `record` and `compare` with the tools of THIS checkout and the OLD tree's host: the tool refuses a base made with other frozen sources, and they are the same files.
`record` runs every line twice and keeps the first set only if the two are byte-identical; 29 runs, a few minutes. Do not edit any file while they run: a bash script edited
while it runs is read from the new bytes.)

**Expect.** `record`: `every file of every line is byte-identical between the two runs (29 line(s), 128 file(s))` and `Kept`. `compare` (the FULL form: no `--files`, no `--once`: on the
machine the base was made on, `stdout` and `stderr` are compared as well): `the two runs of this build are byte-identical (29 line(s), 128 file(s))`, `every file of every line is
identical to the base (29 of its 29 line(s), 128 file(s) compared)` and `compare: identical.`, exit 0. On the cloud (Ninja, GCC), a base freshly built from `83acb1e` by exactly these commands took 3 minutes 20 seconds to record, agrees with the one the stage kept on every file but the
wall-time `ms` ones (136 files), and the commit under test compares `identical` to it in 3 minutes 18 seconds (`evidence-c8/12-laptop-base-record.txt`, `12b-...`, `13-laptop-base-compare.txt`).

**If it differs.** **A trace that differs after a stage that meant to change nothing is a bug in the stage or in the corpus, and is reported, never re-recorded.** The tool names the
first differing line of the first differing file. Read which column moved: `hash16`, `wm`, `trk`, `ev` or `dial` is a cross-compiler finding with both lines (the engine moved a
hash, or MSVC's old tree and its new one disagree); `vp`, `asp`, `ptr` and `cur` are what a real window and pointer may legitimately change and are REPORTED with the column named.
A `record` that fails on its own repeatability (the two runs differ) is a machine property to report first: nothing downstream means anything without it.

### 15. The windowed run against the headless one, one tree

**Do.**

```bash
# Git Bash; a display and the plugin in place
SUPERSONIC_REQUIRE_DISPLAY=1 bash tools/verify-sim-corpus.sh modes --host build/tests/Release/sim_trace_host.exe --headless-host build/tests/Release/sim_trace_headless.exe
```

(`tools/check.sh corpus` is the Linux form; it adds `--view-must-match` on Linux, which makes a `vp` or `asp` difference a failure. Run `modes` WITHOUT it here: a desktop's display
scaling can make the framebuffer larger than `--window`, which the cloud's Xvfb never does, and the difference is then REPORTED, exit 0. Do NOT pass `--base` or set
`SUPERSONIC_CORPUS_BASE`: that compares the windowed set with an old binary's traces on every file, `stdout` included, which names the device and the worker count, and byte for byte
in the trace, where a real window and pointer may legitimately move `vp`, `asp`, `ptr` and `cur`; the same-machine form is step 14.)

**Expect.** `24 line(s) compared, 5 anchor(s) asserted as refused.`; `vp and asp ... EQUAL in every one of the 3510 F row(s) of every line, at equal --window` or, on a scaled display,
`DIFFERENT: vp in N F row(s)` REPORTED with exit 0; `12 recording(s) replayed across the modes in both directions.`; and `modes: identical (every trace column but vp and asp, every
recording's checkpoints, every exit status), the anchors refused, and every recording reproduced across the modes.` The anchors (K17, K19a to c, K20) are windowed-only: the headless host
refuses them with exit 2 and a sentence (`--headless and --debug-draw cannot both be given`, `the replay file did not load` twice, `the replay holds no recorded tick`, `the recording
cannot be written`), which is what is asserted.

**If it differs.** **Any column other than `vp` and `asp` that differs is a FINDING with its first differing line (the tool prints it), never a value to adjust, and neither host nor any
frozen file is edited.** The cloud found none: every column equal on every line, the recordings byte-identical, which is also the result of comparing the headless set with the OLD
binary's traces on `trace`, `recording.replay` and `exit` of the 24 lines it can run (60 files).

### 16. The cloud's base, as a cross-machine cross-check (optional)

If the owner copies `corpus-base.tar.gz` from the cloud box (`/home/user/hu17-base/`; md5 `d5158a9525f708578076197bc2cfe9b1`, 290,927 bytes, 29 lines, its `MANIFEST` md5
`de5400009054ce9958b6dd620e4f8461`; made by `tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner` and `gzip -n`), the comparison across the two machines is:

```bash
mkdir ../corpus-base-cloud && tar -xzf corpus-base.tar.gz -C ../corpus-base-cloud --strip-components=1
bash tools/verify-sim-corpus.sh compare --base ../corpus-base-cloud --host build/tests/Release/sim_trace_host.exe --files trace,recording.replay,exit --once
```

**Expect** `every file of every line is identical to the base (29 of its 29 line(s), 70 file(s) compared, only: trace,recording.replay,exit)` (70 is the base's 29 `trace`, 29 `exit`
and 12 `recording.replay` files) and `compare: identical.` **`--files` is the form for another machine**: the stored `stdout` and `stderr` name the device, the worker count and the
audio device. The base is a SAME-MACHINE oracle that was **deliberately not committed**: it is the old binary's behaviour on one CPU with one compiler, and a copy in the repository
would read as a portable golden; step 14 makes its own. A `hash16`, `wm`, `trk`, `ev` or `dial` that differs from the cloud's is a cross-CPU or cross-compiler finding with both lines;
`vp`, `asp`, `ptr` and `cur` are read and reported. (Check the unpacked folder's own layout first: the tarball's top folder name is the cloud's.)

### 17. THE EDITOR SESSION BY A PERSON (eyes): no gate drives the editor

C3 to C6 moved code the editor reaches (the gate stays in `Run`; the tick, the phases, the startup and the plugin's load are calls), and the only check of the editor's
reaction to a load (a hook that reads the editor layer when it is CALLED; a lambda that had captured the layer's pointer when the driver was built would be null for ever and
nothing else here would show it) is a person. **Run the whole list twice**, first on the OLD build (step 14's `build-old`, `Release\SupersonicEngine.exe`, built with
`--target SupersonicEngine GameScripts`: the S9 tip's `src/`), then on the commit under test, from the repository root of each, and write what each shows. Expect each as on the old
build; **any difference is a finding with the step it happened at.**

**Do.** `build\Release\SupersonicEngine.exe` (the editor, from `R`; PowerShell: `.\build\Release\SupersonicEngine.exe`), then:

1. Play; Pause then Resume; **Step three times** and read the statistics panel's tick (Expect +3: a Step runs exactly one tick whatever the display rate); Stop (the world is
   restored and no burst of ticks follows).
2. **Load a scene from the menu during Play, and File > New** (Expect the selection empty and the undo stack reset afterwards, as on the old build).
3. **The click discard.** No scene of this repository has a UI button, so author one: create a HUD Button (right-click in the Hierarchy panel, `Create HUD Button`; or Inspector >
   Add Component > HUD Button on a new entity), give it the sample plugin's `ClickCounterScript` in the Inspector (it sets the button's label to `CLICKED <n>` on a tick that read a
   click; the authored label is `Play`; build `GameScripts` beside the editor first). Play and click it once: Expect `CLICKED 1`. Press the editor's Pause, click it three times, Resume:
   Expect still `CLICKED 1` (the clicks made while nothing consumed them are dropped, not handed to the first tick after the resume). Click once more: `CLICKED 2`. Stop and Play again:
   the label is `Play`, no `CLICKED`, on the first tick.
4. **Contacts.** With a contact on screen (MainScene), read the statistics panel's `Contacts: N` in Play, then leave Play: Expect 0 and no contact arrows left. View > Debug Draw >
   Contacts on, Pause: the arrows stay; Stop: they go; load a scene: they go.
5. Scrub the time-travel debugger: no tick runs and the world is not simulated while it is dragged.
6. **The world transform order.** Drag a parented object's gizmo in edit mode and in Play (the first pass is before the editor, the second after).
7. **The startup.** Copy `tests/smoke/driver_parented.scene` to a temporary file and run the editor with `--scene <that file>` (PowerShell: `Copy-Item tests\smoke\driver_parented.scene
   $env:TEMP\hu17_parented.scene; .\build\Release\SupersonicEngine.exe --scene $env:TEMP\hu17_parented.scene`): the editor opens in Play over the parented world; press Stop, move an
   object with the gizmo, press Ctrl+S. Expect the temporary file's modification time moves and `git status --short assets/scenes` stays empty (Save wrote the scene that is open,
   which `AdoptLoaded` named, and not `assets/scenes/MainScene.scene`: no gate holds this in the real app). Then `SupersonicEngine.exe` alone: Edit mode over the demo scene `initECS`
   builds; Play, then Stop restores it.
8. **Hot reload.** With the editor running, rebuild the plugin (`cmake --build build --config Release --target GameScripts`): Expect the statistics panel's reload count to move
   (`WatchPlugin` and `ReloadNow` now share two private functions with `LoadInPlace`, and the refused-plugin path runs two statements in the other order).
9. (Optional.) Pause the game from a menu while a click is pending and resume it in the same frame: the click is dropped (the frame's paused flag).

### 18. A free-running window (eyes), and what it can and cannot show

**Do.** `build\Release\SupersonicEngine.exe --scene assets/scenes/MainScene.scene` (windowed, **no** `--fixed-step`), drag the window by its title bar for about two seconds and let go.

**Expect.** The scene carries on from where it was with no burst of catch-up (nothing flies, no ten ticks at once), and animations and particles, which advance by the clamped
`worldDelta`, move on by no more than the clamp's 0.10 s. A scene that jumps ahead means the delta was not clamped (`ComputeFrameDelta`'s `deltaTime` and `clampedAway`).
**This does NOT show `rawDelta`**, the unclamped number the perf sample reports, and no stock-engine readout can: the editor's statistics panel reads ImGui's own clock, and the
engine's `PerfOverlay` exists only when a game's own `main` sets `GameManifest::perfOverlay` or `perfLogSeconds`. That half needs a game built against this engine (both games have
`--perf-overlay on` and `--perf-log <seconds>`; neither pin contains the clamp's function, so it waits for a pin bump): the perf log's line must then say a `max` about the drag's
length and not 100 ms; a `max` that never exceeds 100 ms means `rawDelta` was handed the clamped value. Until then `rawDelta` is held by `LegacyFrameDelta` bit for bit and by a
source-text case, and by no person's eyes.

**On Linux, where there is a shell**, the free-running branch has a probe: `bash docs/planning/2026-11-29-hu17-mutants/c2-freerun-probe.sh build/tests/sim_trace_host <tag> <out dir>`
(it uses `SIGSTOP`, `pkill`, `python3` and, with no display, `xvfb-run`; it prints `NOT CHECKED` and exits 77 where one is missing or nothing could be stopped; not tried on a Mac).
Expect `exit 0, stopped yes, 400 F lines` and a largest one-frame increase of `droppedSeconds` of 0.40 to 0.55 s at frame 100 with 5 ticks that frame, a total of about 0.6 s. About
0.05 s means the clamp's excess is not handed on; no tick at all means the readings are swapped or replaced before the call; a total in the thousands means the replacement was dropped.
Four launches of `tools/check.sh validation` (`--max-fps 15`, `--cursor-mode hidden` and `confined`, and the control without the flag) take this branch and look at nothing it computes.

### 19. The mutant patches and the hostile inputs (optional)

`docs/planning/2026-11-29-hu17-mutants/README.md` says how to replay any of the 310 patches in a scratch worktree of the stage's commit if a gate on the laptop is in doubt; none is
needed for this handoff's pass or fail. On Linux, `bash docs/planning/2026-11-29-hu17-mutants/c7fix-hostile-gates.sh <build tree>` runs four hostile inputs against the gates as C7
shipped them and as they are now and exits 0 only when the old one PASSES and the new one FAILS (it needs `nm`, `strip` and a `stat` that prints times to the nanosecond; NOT RUN on
macOS). `bash docs/planning/2026-11-29-hu17-mutants/c6-nonglfw-probe.sh` compiles the non-GLFW branch of `HeadlessRun.cpp` with the `#if` forced under g++ and clang++
(Android and iOS compile it for real; the platform toolchains' own compile is NOT CHECKED).

### 20. Both games

**Neither game's engine pin contains the pacer, the driver, the event queue, script ABI 14, scene v3 or stable ids**, so neither game compiles against HU17 until E0-pins bumps it:
"NOT RUN, blocked on E0-pins" is a legitimate result, and HU17 can merge with it. When a pin has been bumped, the check is a **two-engine A/B on ONE game commit, in a SCRATCH clone of
each game (never the working clone)**: point `engine/` at (a) `83acb1e` (the old tree) and (b) the commit under test, build and run the game's suites at each, and every verdict,
check count, route record and golden must be identical between (a) and (b): that is what the card claims. The game's own pin against (a) is the other cards' fallout, recorded
separately and not attributed here. The suites to read first: Magic Portals `test_mp_robust` and `test_mp_routes` (128 recorded win routes, six gold routes; `PlayDisplayed`, its
own copy of the pump, is NOT changed by this card), Penumbra `test_pn_all`. At the bump, `--headless` forwarded into a `SupersonicApp` exits 1 with the refusal sentence where it said
"unrecognised option" (both `main`s catch `std::exception`, read as data: Penumbra `game/main.cpp:977, :993`, Magic Portals `:1414-1418`), and a game that wants a headless verdict
routes the flag to `RunHeadless(options, &manifest, attach)` itself (it must `find<>` the renderer's context pointers a headless host leaves absent, and skip its own Vulkan-loader
check). Never edit a game's suite or golden to make the A/B agree; a difference is a finding with the old and new values.

### 21. Android, iOS, macOS and the other compilers

- **macOS (AppleClang, libc++).** Never run: HU17 adds POSIX-only code (`HotReloadEngine`'s `dlopen`, `tests/test_hotreload.cpp`'s `isMapped` with `RTLD_NOLOAD`) and a
  `UNIX AND NOT APPLE` branch of `SupersonicHeadless`'s link flags. `cmake -B build-m -DSUPERSONIC_WERROR=ON && cmake --build build-m --parallel && ctest --test-dir build-m -R
  "test_simdriver|test_launchoptions|test_hotreload|test_replay" -V`. Expect no warning, `test_simdriver: 1788 checks` (the plugin beside the test binary) and the same four pins,
  `SupersonicHeadless` linked without `-Wl,--as-needed`, and `otool -L build-m/SupersonicHeadless` naming no `libvulkan` or `libMoltenVK`. A failure is a finding with the compiler's or
  the linker's text. `tools/check.sh` and its scripts are written for Linux and macOS and have only run on Linux.
- **Android and iOS.** `HeadlessRun.cpp`, `SimulationHost.cpp`, `HotReloadEngine.cpp`, `ScriptPluginPath.cpp`, `StartupWorld.cpp`, `RecordingSession.cpp` and `SimulationDriver.cpp` are in
  `SupersonicCore` for both (the source glob); `!SUPERSONIC_WINDOW_GLFW` answers exit 2 and is not compiled on a desktop. NOT CHECKED here; the games' mobile workflows read the compile of
  the files at their next pin bump: Penumbra `gh workflow run android.yml` and `gh workflow run apple.yml` (jobs `apk`, `macos`, `ios`), Magic Portals `gh workflow run android-emulator.yml`
  and `gh workflow run apple.yml` (jobs `smoke`, `macos`, `ios-device`, `ios-sim`); the workflow and job names are those of the clones at the pins `1a05128` and `1fc77be`, read and not run.
  Expect every job green and no warning that names one of those files.
- **Clang on Linux** (measured on the cloud with 18.1.3 `-Werror`, every target built, `CXX=clang++-18 tools/verify-headless-link.sh <a Clang tree configured with
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON>` passed with every control held): the four headless programs NEED the C and C++ runtimes only. Not run on a laptop; the owner's Linux box would.

## Owner decisions this card asked, and what the code chose

None of these is for the local agent to decide; each was taken by the card's default (the owner has not answered), and the owner may reverse any of them.

1. **H1, H3 and their product stay as they are, pinned and reported (default: yes).** Done: the corpus pins them on the old code; nothing repaired. A fix is a separate Behaviour card (refresh the
   parent cache inside the tick before physics; hash the authoritative pose at the end) that moves the hashes of scenes that use them, none of which is pinned. **Open.**
2. **The games' test-pump swap (the row's step 3) is split out into its own follow-up card behind E0-pins (default: yes), with a tracker row.** Not done here, and no id was invented (the plan's
   vocabulary is the owner's). `TickPacer` and `ComputeFrameDelta` retire Magic Portals' clamp and accumulator arithmetic without the driver. **Open.**
3. **A `--replay` cut short by `--frames` under `--headless`: the windowed rule** (exit 0, `Replay reproduced X of N`, a stderr note naming the unrun ticks); a replay ended by a QUIT is
   `result=short`, exit 1. As the default.
4. **Exit code 2 for "could not run"**, so a verifier tells it from 1 ("did not reproduce"). As the default.
5. **A second executable `SupersonicHeadless` as well as the flag.** As the default: only it starts on a box with no Vulkan loader.
6. **`--window WxH` accepted under `--headless` as the virtual view** (1280x720 or the manifest's size when absent). As the default.
7. **The startup block and the plugin path shared now (C5)**, as a move-only commit that edits the constructor. As the default.
8. **The `test_debugdraw` source-text regex retargeted and kept beside the behavioural case.** As the default.
9. **`check_replay` and `have_a_display` print NOT CHECKED, and FAIL under `SUPERSONIC_REQUIRE_DISPLAY=1`.** As the default (C0).
10. **SignalDemo's four checkpoints and K9 to K12's added to `tools/check.sh replay`** (adding a pin is not re-pinning one; the values come from the OLD code). As the default.
11. **A game's headless host publishes nothing for the GPU ctx pointers** (`WindowControl*`, `ScreenOverlay*`, `TextureRegistry*`, ...): a documented absent set, a layer `find<>`s them. As the
    default; whether either game's layers dereference one unguarded in `OnFixedUpdate` was not checked beyond the sites sampled. **Open.**
12. **Lane lock** (nobody else edits `SupersonicApp.cpp`'s tick or frame while C1 to C5 were open): kept.
13. **The replay file records neither the frame step nor the frame count** (the default: not here; the step is printed in the `[Headless]` line, and the key goes to the S19 and S26 grammar
    ledger). Without it a headless replay without `--frames` matches a recording made at more than one tick a frame only by luck. **Open.**
14. **The Android and Apple compile of the new translation units is a NOT CHECKED row**, owned by the games' mobile builds at their next pin bump (step 21). As the default.
15. **If step 0 (H6) had shown a pinned scene differing as a packaged game: stop.** It did not: all four equal their editor-mode pins (step 4).
16. **One growing UPGRADING entry for C1 to C5** (and one each for C0's tooling and for C6 with C7). As the default.
17. **The one-live-host guard** (a second `SimulationHost` alive in one process is a `std::logic_error`, because `Input` is process-global) is temporary: whichever of S12's per-player input and
    S26's first step first makes `Input` per registry lifts it, with a test. **Open.**

Taken in the course of C7 and C8 and reversible: **the base of the old binary's traces is not committed** (step 14 makes one on the laptop from git; a copy in the repository would read as a portable
golden); **the link check forbids what is a window or a GPU and prints the ImGui core's count** (finding (a)); **the exit-code table and the startup paths are standing gates**
(`tools/verify-headless-exit-table.sh`, `tools/verify-startup-paths.sh`); **`tools/check.sh headless` is in `all` and not in the default set**, and `.github/workflows/ci.yml` was NOT edited (CI is
dispatch-only). **A headless job to suggest**, for the owner: on `ubuntu-24.04`, after the apt line `AGENTS.md` gives for Linux, `tools/check.sh headless` and `tools/check.sh options` (neither
needs a display or a Vulkan device; `options` needs the engine's configure, so the loader's development package), and `tools/check.sh corpus` under `xvfb-run` and lavapipe where the repository
already runs its lavapipe job.

## What changed, for the ledger

The UPGRADING entries HU17 wrote, newest first: "HU17, C6 and C7: `--headless`, `SupersonicHeadless`, `SimulationHost` and `RunHeadless` ..." (C6: `2487b71`, `cab61c3`, `583357d`, `af7dd8e` and
its fix pass; C7: `6085e71` to `9c7a993`; the finish: C8), "HU17, C1 to C5: the recording session, the frame delta, the tick, the phases and the startup move out of `SupersonicApp` ..." and "HU17,
C0: the replay check gains `--packaged`, `--step`, `--window`, `--env` and a mid-run control, ... and the simulation corpus" (`1bef2f0` to `83acb1e`). **Nothing in them moves a hash, a replay file, a
picture, a `[Sim]` count or a route**; the one Behaviour change is a program that forwards `--headless` into a `SupersonicApp` (it now throws: exit 1 with the refusal sentence, where it was
"unrecognised option").

## Known and unknown

- Every hash, every count and every timing here is from ONE machine (GCC 13.3 and Clang 18.1.3, Linux x64, lavapipe). MSVC, a second CPU, libc++, arm64 and macOS have not run the new pins.
- The three cadence findings are pinned on the old code and not repaired. Whether either game parents an interpolated entity was not checked.
- The `[Headless]` line's `step=` is the float with nine significant digits (`0.0166666675`), because that is what `--fixed-step <s>` needs to give the same float back.
- A headless run REFUSES a scene whose enabled script nobody registered (exit 2); the windowed app warns once and runs on (exit 0): a deliberate difference.
- The ImGui core is linked into the headless programs (finding (a)); nothing a game ships changes by it.
- `tools/verify-replay.ps1 -Headless`, the PowerShell forms of this document, the two-process leg's stat stamp in its BSD form, `gtimeout`, bash 3.2 and macOS are written and NOT run.
- ASan over the final tree is the orchestrator's one run; this document does not claim one. `tools/check.sh asan` fails its leak check on `test_device` and `test_gpupass` on the cloud box
  (112 bytes in 2 indirect allocations from Mesa 25.2.8's lavapipe, present at the base commit too): the known issue of that box, not of HU17.

## How to report

Append **Outcome** below on `local-verification-hu17`: per step passed, failed or not run with the exact numbers, surprises first; the two laptops' machine records; and for every difference the
**kind of finding** it is, from this list:

| Kind | What it is | What to do with it |
|---|---|---|
| **BUG** | an OLD pin moved (MainScene, TimeStutter, RandomWalk, SignalDemo), a `LegacyFrame` world differs, a suite fails | report both values; nothing is re-pinned |
| **PREDICTION FAILED** | a NEW pin (SignalDemo's, K9 to K12, K21's checkpoints) differs on MSVC or the other CPU | a cross-compiler or cross-CPU finding with both lists |
| **CROSS-MACHINE** | a `hash16`, `wm`, `trk`, `ev` or `dial` column differs between two machines or two compilers | both lines, the first differing row |
| **WINDOW** | `vp`, `asp`, `ptr` or `cur` differs between a real window and the virtual view | READ and REPORT; not a failure |
| **SCRIPT** | a tool of `tools/` failed on Windows for a reason of its own (a path, `timeout`, `stat`, PowerShell's parser) | the line and PowerShell's or the shell's text; use the form that has run |
| **COMPILER** | an MSVC warning or error in HU17's code | the compiler's text and the file |
| **NOT CHECKED** | a gate exited 77 or said NOT CHECKED | said as that, with the reason; never a pass |

## Outcome

(empty until the local run)

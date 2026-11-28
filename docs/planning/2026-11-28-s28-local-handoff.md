# Local verification handoff: the speed suite, GPU pass timers and capture labels (S28), 28 November 2026

**Read this first if you are the agent asked to verify S28 on the owner's laptops.**
It says what S28 is, what the cloud session has and has not checked, and what to run, in order, with the
result each step should give *written down before it runs*. It is the fifth document of this kind, after
[2026-11-11-local-verification-handoff.md](2026-11-11-local-verification-handoff.md),
[2026-11-28-e0-local-handoff.md](2026-11-28-e0-local-handoff.md),
[2026-11-28-f8-local-handoff.md](2026-11-28-f8-local-handoff.md) and
[2026-11-28-f13-local-handoff.md](2026-11-28-f13-local-handoff.md), and it points back to them for what they
already say (the rules, the machine record, the Smart App Control and `pwsh` surprises, absolute screenshot paths)
instead of repeating it. Read the Rules of the E0 handoff once.

The work is the "One laptop", "Both laptops" and "Eyes" legs of the verification of card
[S28](2026-11-27-plan/cards/S28.md) in the [detailed plan](2026-11-27-detailed-plan.md), and the tracker row for S28
stays "in review" until this document's Outcome is in. The branch is `lane/b`, which carries X2, F8 and F13
beneath it. The code to verify is **the review fix commits `5834686` (the scenes, the suite's checks, `tools/speed.py`) and
`5b9267d` (the readout, the labels, the labels leg of `device`)**, on top of `d62d6bc` (the S28 commits are `38a2595` `SimCounts` and the report text, `745c71b` the speed suite, `speed_bench`,
`tools/speed.py` and the `speed` step, and `d62d6bc` the GPU timers and the capture labels; the commits between `d62d6bc`
and the review fixes change documents and re-record the cloud's baseline, and no code). **A review after `d62d6bc` found
that `bodies_1k`'s layout depended on the compiler (two random draws inside one argument list: GCC and Clang evaluate
them in opposite orders), so the counts file you check against is the re-recorded one** (the old and new values are in the
`745c71b` entry of [UPGRADING.md](../../UPGRADING.md)); a laptop that reports the OLD numbers is running a checkout from
before the fix. Wherever this document says `d62d6bc` it means that code plus those two commits. Nothing has been pushed to `main`,
no tag exists, no game has moved its pin.

Like the other records in this directory it is a dated snapshot: do not edit the sections above
[Outcome](#outcome) to match what you find. Append to Outcome, on a new branch, `local-verification-s28`, and not to
`main`.

## Rules

1. **A failing check is a finding, not an obstacle.** Do not weaken a test, widen a tolerance, delete an assertion,
   mark something Skipped or edit a number in `tools/speed/counts.json` to get green. **A count that differs from the
   cloud's is the most important thing this document can find**: S28's claim is that a count is a property of the
   engine's work and not of a compiler, a CPU or a GPU, and your first run is the first time anyone checks it across
   compilers. Report the number, the row and the machine; do not re-record it.
2. **The expectation for every step is written down before it runs.** A result that differs from it is reported, not
   explained away.
3. **Milliseconds are never a pass or a fail.** `tools/speed.py` warns and exits 0 on them; a laptop's baseline is its
   own and is compared with itself only. The cloud's `cloud-lavapipe` baseline says nothing about a GPU.
4. **Commits are the owner's:** author and committer `IvanCvetanovic <icvetanovic99@gmail.com>`. Do not push to
   `main`, do not tag, do not bump a game's engine pin, do not edit a game's `CLAUDE.md` or `DEVLOG.md`. Commit what you
   record (`tools/speed/baselines/<machine>.json`, and the one allowed edit to `counts.json` in step L4) on
   `local-verification-s28` only.
5. **Run each executable once** where Smart App Control may refuse it (E0 handoff, Rule 4). `Not Run` is the machine:
   report it as that, with the exit code. `tools/speed.py check` launches the engine four times (and `selftest` three more);
   if Smart App Control stops it after the first, say so and stop; do not turn the feature off.
6. **Record the machine** as in Rule 6 of the E0 handoff, for each laptop, and add the Python version and which of
   `python` and `python3` answers (`tools/speed.py` is Python 3.8 or newer, standard library only).
7. **Use absolute paths** for anything written to disk, and run from the repository root: the tool launches the engine
   there, because asset and shader paths resolve against the working directory.

## What S28 is

A smoke alarm for performance. Counts are asserted; milliseconds are recorded. Three instruments and a suite:

- **`SimCounts`** (`src/core/SimCounts.hpp`): a struct in the registry's context that the physics step, the transform
  pass, animation, particles and scripts fill when it is there (`SupersonicApp` puts one there for a `--frames` run and
  the editor). Eight gauges (assigned by each call: colliders and how many are static, kinematic, awake and asleep,
  joints, emitters, particles live) and nine flows (added to: steps, broad-phase pairs, contact points, trigger overlaps,
  matrices composed, animators advanced, poses evaluated, scripts run). Every `--frames` run now prints a `[Sim]` block
  after `[Counts]`, and `[Counts]` gained a `Dropped draws` row. The text of every block is a pure function in
  `src/core/RunReport.cpp`.
- **The speed suite**: `tests/SpeedScenes.hpp` (10,000 cubes; 1,000 bodies in 250 stacks of four on a floor slab; 300
  `bender.gltf` characters; a 2D level of 2,048 lit sprites with 48 lights and, in process only, 64 shadow strips),
  `test_speed` (exact counts, an allocation ceiling per toolchain, the comparator proved able to fail), `speed_bench`,
  `tools/speed.py` and `tools/speed/counts.json`.
- **GPU pass timers** (`--gpu-timers`, `GameManifest::gpuTimers`): a timestamp between the passes of every frame, five
  zones and a total, read two frames late, a `[Gpu]` block, the editor's panel, the perf readout, the perf log line.
- **Capture labels** (`--debug-labels`, `GameManifest::debugLabels`): every pass named with a `VK_EXT_debug_utils` label
  for RenderDoc, Nsight and AGI. Off by default because the extension reaches a shipped phone's instance creation.

Everything is off or inert by default for the two live games. The three UPGRADING entries at the head of
[UPGRADING.md](../../UPGRADING.md) are the commit-by-commit record.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe 25.2.8 (Vulkan 1.4.318, LLVM 20.1.2) under
Xvfb, Python 3.13, validation layer 1.3.275, on a shared 4-CPU box:

- **Build:** every target, `-Wall -Wextra -Werror`, no warning; **all 71 ctest entries pass** (70 suites and
  `test_reporttext`) under `xvfb-run` with `SUPERSONIC_REQUIRE_DEVICE=1`. `tools/check.sh docs` passes (70 suites).
- **`test_speed`** (466 checks in Release in 1.3 s; the ASan and UBSan count is in the tracker row, where allocations are "not
  counted"): every scene's last-frame `SimCounts` and the flows summed over its run equal `tools/speed/counts.json`, and a
  copy of the cpu section a run writes, with any one of its 108 numbers moved by one, fails naming the scene, the field and
  the file's number exactly. A build of `test_speed` with **clang++ 18** against the same engine library (GCC) also holds that
  file: the only compiler-dependent part of the counts is the scene builders, which now draw their random numbers one statement
  at a time (and `test_speed` pins that order). The engine itself has not been built with Clang or run under it. The allocation ceilings (recorded x 1.10 + 8) hold for
  `linux-gcc13-libstdcxx`: physics 16 per step with 1,000 bodies and 0 on the empty scenes, transform 0, poses 2.
- **`tools/speed.py`**: `selftest` 117 checks, **112 with `--no-engine`** (the parser against real text, the sentinel rule, every
  row of a counts file moved by one fails, in each of the four scenes in turn, a doubled time only warns, a missing baseline says so
  and writes nothing, an entry for a scene the run did not produce is said; fifteen mutants of the tool, each caught; the real
  engine on `lit2d` passes against its own recording and fails against one with two numbers moved);
  `check` on the four scenes at 300 frames reproduced the `engine` section **exactly in a second, independent run** (3 min
  5 s). `tools/check.sh speed` is the same in a tree of its own.
- **`physics_bench`** checksums before and after the hooks are identical: stacks `d4249878ec95c880`, queries
  `cbcced82187a528c`, chains `1742f35dae6322aa` (the same as at the merge, E0).
- **Pictures:** with the flags off, `tools/fixtures.py check` matches F13's recorded md5 for all eleven pictures; with
  `--gpu-timers --debug-labels` on, `tools/fixtures.py diff` of the engine against itself is identical for all eleven.
- **GPU timers and labels on lavapipe:** `test_gpupass` (446 checks; 447 with `SUPERSONIC_TEST_DEBUG_LABELS=1`, which
  `tools/check.sh device` now also runs) reads every timer frame two behind, finite and not
  negative, the total the sum of the five zones; a labelled frame draws the same pixels; every label region is closed when
  it should be (counted through the label functions, because **the validation layers do not call an unclosed label region
  an error**: a mutant that closed the scene's region late fails the case). `test_device` (75). `tools/check.sh validation` as a whole step passes at the tip (exit 0, its controls held). In the validation tree both
  device suites report 0 errors plain and with `VK_LAYER_VALIDATE_SYNC=1`, and the engine with `--gpu-timers
  --debug-labels` exits 0 printing `[Engine] Clean exit with validation active.` and a six-row `[Gpu]` block over 28 of 30
  frames, plain and with synchronization validation.
- **Not run in the cloud, so yours:** MSVC (`/W4 /WX`, and `test_speed` in Debug), any real GPU, the two baselines and
  their millisecond numbers, the GPU timer values on a real GPU, a RenderDoc or Nsight capture, validation on either
  laptop's driver, a phone, and both games' suites against this engine.

**The numbers a laptop must reproduce** (`tools/speed/counts.json`, section `engine`, `check` against 300 frames at
1280x720 as a packaged game; medians over the run):

| Scene | Drawn | Draw calls | Binds (pipeline / mesh / material) | Shadow casters (culled) | Sim: bodies, pairs, matrices, animators |
|---|---|---|---|---|---|
| cubes_10k | 10,000 | 2 | 2 / 1 / 1 | 0 | 0, 0, 20,004, 0 |
| bodies_1k | 1,001 | 169 | 2 / 168 / 1 | 1,514 (1,489) | 1,001 (999 awake, 1 asleep), 2,458, 2,006, 0 |
| characters_300 | 300 | 2 | 2 / 1 / 1 | 300 (900), 600 skinned matrices | 0, 0, 604, 300 |
| lit2d | 2,048 | 2 | 3 / 1 / 1 | 0 | 0, 0, 4,194, 0 |

`Dropped draws` is absent (zero) in all four.

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| `test_speed` on MSVC, Release | 0 failures; the allocation case prints `NOT CHECKED: no allocation ceiling is recorded for windows-msvc-release` and the numbers to record | the counts are exact on any compiler; the ceilings are per toolchain |
| `test_speed` on MSVC, Debug | 0 failures; prints `SKIPPED the scene bodies_1k` and `characters_300` with the reason, runs `cubes_10k` and `lit2d`; prints `allocations not counted (a build without NDEBUG ...)` | checked iterators make the heavy scenes too slow (UNVERIFIED how slow: report the suite's wall time) |
| `tools/speed.py check` on each laptop | exit 0, "the [Counts] and [Sim] blocks of 4 scene(s) equal ... exactly" | the counts are CPU planner and simulation output, the same on lavapipe and on a GPU |
| `speed_bench` checksums | different on every machine (not a golden); run twice on one machine they are equal | a same-machine check only |
| `physics_bench` checksums, this engine against `1ed50d9`, same machine and compiler | identical | S28 only counts |
| `[Gpu]` block on a real GPU | six rows, every value finite and not negative; `Scene` the largest of the five zones for `cubes_10k`; `Overlay` the smallest; `Total` within 0.1 ms of the sum | pass-level timestamps; the values are the first real ones on this engine |
| The perf log line without `--gpu-timers` | byte for byte what it was | `test_gameruntime` pins it |
| Pictures with the flags off | each laptop's fixture md5s unchanged from its own earlier run | no picture moves |

## The checklist

### L1: Build and every suite, MSVC

`-DSUPERSONIC_WERROR=ON -DSUPERSONIC_BUILD_BENCHMARKS=ON`, **Debug and Release**, the generator the installed Visual
Studio offers. Expect zero warnings and 71 ctest entries (70 suites and `test_reporttext`, which needs a JDK). A warning
in `tests/SpeedScenes.hpp`, `tests/SpeedCounts.hpp`, `tests/AllocationCounter.hpp` or `src/renderer/GpuTimer.cpp` under
`/W4 /WX` is a real finding in S28's code: report it with the line. In particular the counting `operator new` in
`tests/AllocationCounter.hpp` is MSVC-untried code (its `__declspec(noinline)` helpers and the exception specifications):
if the link complains about a replaced `operator new`, say so; do not disable the counter.
Command: `ctest --test-dir build -C Release --output-on-failure` and the same with `-C Debug`; then
`build\tests\Release\test_speed.exe` from the repository root, once, and write down its wall time ("the scenes took N s")
for **Debug and Release**: the card left the Debug time UNVERIFIED against the 300 second cap (tests/CMakeLists.txt), and
the heavy scenes skip themselves there, so the Debug figure is for the cheap two only.

### L2: Do the counts reproduce? (the first cross-compiler check)

On each laptop, from a Release build with benchmarks on (`speed_bench` is
`build/tools/bench/Release/speed_bench.exe`; `SupersonicEngine` is `build/Release/SupersonicEngine.exe`):

    python tools/speed.py check --exe <absolute>\build\Release\SupersonicEngine.exe --bench <absolute>\build\tools\bench\Release\speed_bench.exe

(`python3` where that is what answers.) Expect exit 0, the sentence in the table above, and a note that no machine id was
given. It runs the engine four times (about a minute each on lavapipe, less on a GPU). **If it exits 1 it names the scene,
the block, the row and both numbers: that is the finding.** Candidates to name if it is the `bodies_1k` rows
(pairs, awake, sleeping): a `float` operation the compiler contracted or reordered (the engine builds with
`-ffp-contract=off` or `/fp:precise`), a `DetMath` difference, or a scene builder whose layout depends on the compiler
(the one such cause found so far was two random draws in one argument list, which GCC and Clang evaluate in opposite orders;
every draw in `SpeedScenes.hpp` is now its own statement, and `std::mt19937`'s raw output is mapped by hand on purpose).
Then the in-process half: `test_speed` (L1) holds the `cpu` section, which is a separate claim; say which of the two failed.
Also run `python tools/speed.py selftest --no-engine` once: **112 checks, 0 failed** (117 with the engine leg, which
`tools/check.sh speed` runs).
**The first launch of the engine from a path with no `game.manifest`: `tools/speed.py` copies the binary and the DLLs
beside it into a temp folder; if Smart App Control refuses the copy, that is Rule 5.**

### L3: Record each laptop's baseline

**Precondition: the E0 handoff's Outcome must exist first.** The plan's cross-card contract makes E0.3 (both laptops and both
games verified at the merge commit, and the baseline record written) the gate for per-machine baselines, S28's among them, and
that Outcome is empty today ([2026-11-28-e0-local-handoff.md](2026-11-28-e0-local-handoff.md)): a baseline recorded before it
describes an engine nobody has verified on that laptop. Do L1, L2, L5 to L7 and L9 now if you like; hold this step until E0.3.

    set SUPERSONIC_MACHINE=radeon-780m
    python tools/speed.py record --exe ... --bench ... --engine-arg=--gpu-timers

(and `rtx-3060-laptop` on the other). It writes `tools/speed/baselines/<machine>.json`: the GPU and driver from the
engine's own log lines, CPU, OS, compiler, build (the CMake cache's `CMAKE_BUILD_TYPE`, or, for a Visual Studio tree whose cache has
none, the engine's own word from its `[Profiler]` header, `release` or `debug`: **`unknown` there is a finding**), engine commit (`+dirty` if the tree has changes: say so), per scene the
counts, the CPU zones and, because the run asked, the `[Gpu]` zones, and the allocations `speed_bench` counted. Then
`python tools/speed.py check` again with the same `SUPERSONIC_MACHINE`: expect exit 0 and, at most, a `WARNING (ms, not a
failure)` for a zone, because two runs of one scene on one machine differ. **Report the largest zone-to-zone ratio between
the record run and the check run**: it says how noisy the 1.25x and 0.3 ms warning rule is on that laptop. Commit the
baseline file on your branch. The RTX laptop's driver, OS and toolchain are unrecorded since 28 August: the first run
writes them down; copy them into your Outcome as well.

### L4: The MSVC allocation ceilings (the one allowed edit to `counts.json`)

From the Release build: `speed_bench.exe --print-allocations`. It prints one block for the toolchain id
(`windows-msvc-release`) in the form `"windows-msvc-release": { "cubes_10k": {"physics": N, ...}, ...}`. Add exactly that block
to the `allocations` section of `tools/speed/counts.json` (beside `linux-gcc13-libstdcxx`), commit it on your branch, and
run `test_speed` again: expect 0 failures and no `NOT CHECKED` line. **Report the numbers**: the cloud's are physics 16 per step
with 1,000 bodies, 0 on the empty scenes, transform 0, poses 2; MSVC's standard library will differ, and a number far from
those (say, hundreds per transform pass) is a finding about an allocation the engine makes that GCC's does not, **and so is
`0` for the physics step of `bodies_1k`** (it allocates local vectors per call; `test_speed` now fails on a counter that sees
none, so an all-zero block means the replaced `operator new` did not take effect, and recording it would make the dead counter
permanent: report it, do not paste it). Never edit the `cpu` or `engine` sections.

### L5: GPU timers on real GPUs, both laptops

`SupersonicEngine.exe --hidden --frames 120 --fixed-step --window 1280x720 --gpu-timers --scene <absolute>\assets\scenes\MainScene.scene`
for MainScene, and for each of the four speed scenes (`speed_bench.exe --write-scenes <absolute dir>` writes them): expect
exit 0, the log line `[GpuTimer] GPU pass timers on: 2 query pools of 8, <bits> valid timestamp bits, <period> ns per tick`
(**write the bits and the period down for each GPU**: the card measured 64 and 1 on lavapipe only), and a `[Gpu]` block of
six rows over 118 frames. Write each scene's six medians into the Outcome: these are the first real GPU pass times on this
engine. Then: is `Total` within 0.1 ms of the sum of the five? Is any value negative or NaN? (Either is a finding.) Is the
`Scene` zone the largest for `cubes_10k`? Does `Shadow` follow the `Shadow casters` row of `[Counts]` (cubes_10k and lit2d
have none and the cloud's lavapipe gives 0.05 ms; bodies_1k has 1,514 and characters_300 has 300, and lavapipe gives 40 and 23
ms)? (It is the casters, not the sun: `characters_300`'s sun is built not to cast.) If a laptop's graphics queue family has no
timestamp bits the log says so and the block says it read nothing: report that as the machine, not a failure.
**The acquire wait, which no cloud number can show.** The frame's submit waits for the swapchain image at
COLOR_ATTACHMENT_OUTPUT and every stamp is bottom-of-pipe, which the specification orders after it, so the wait should not be
inside any zone (`src/renderer/GpuTimer.hpp`, "THE ACQUIRE WAIT"). A driver may not keep to that. Write down the present mode
each run logs (the engine takes Mailbox where it is offered and Fifo otherwise: the perf line's suffix and the swapchain's own
log line say which), and where a laptop offers both, compare `Scene` and `Total` of one scene under each (a manifest or a
game's own switch, if it has one; otherwise note that the comparison could not be made). A zone that grows with the display's
refresh while the GPU is idle is the wait booked to it: report it with both numbers. Do not change the stamps' stage; that is
the owner's.
**Eyes, once:** run the editor or a game with `perfOverlay` and `gpuTimers` on, and look at the readout: is the fourth
line, `gpu 16.7 (scene 12.3 shadow 3.4 post 1.0) not the frame`, clear enough that nobody reads it as the frame time? Does
it fit the corner as the three lines above it do (it is held to 56 characters at the times of a real frame)? Say what you
would change. **And the editor's Statistics panel, once:** with `--gpu-timers` the panel has a GPU PASSES section, and after
a physics step the physics rows (bodies by kind, pairs, contact points, joints from `SimCounts`; a frame with no tick keeps
the last step's rows and does not blank them): are the rows present, in the right section, and plausible next to the `[Sim]`
block of a `--frames` run of the same scene? Nothing tests those two panels; this is their only check.

### L6: Validation on both laptops

On each, in the Debug tree (layers requested by default) with `VK_LOADER_DEBUG=layer` showing
`VK_LAYER_KHRONOS_validation` loaded, once plain and once with `VK_LAYER_VALIDATE_SYNC=1`:
`SupersonicEngine.exe --hidden --frames 30 --fixed-step --gpu-timers --debug-labels --scene <absolute>\assets\scenes\MainScene.scene`.
Expect exit 0, `[Engine] Clean exit with validation active.`, zero validation errors and a six-row `[Gpu]` block over 28
frames. `test_device` and `test_gpupass` with `SUPERSONIC_REQUIRE_DEVICE=1` in the same tree: expect 0 failures
(`validation: active, 0 error(s) reported`). Then, without validation (a Release tree, layers off), once with
`--debug-labels` and once with `SUPERSONIC_TEST_DEBUG_LABELS=1` for the two device suites: expect exit 0 and, for the suites,
`instance Vulkan 1.2, debug utils (asked)`. If the driver's loader does not offer `VK_EXT_debug_utils` the engine logs that
and draws without labels; report it. `tools/check.sh validation` is Linux and macOS only (F8 handoff, F7), and so is the
labels-without-validation leg of `tools/check.sh device` (the cloud runs it); on Windows it is the `SUPERSONIC_TEST_DEBUG_LABELS=1`
run above. Note what the validation layers do and do not prove here: they report an end with no begin, and they do NOT call a
region left open an error, so that every region nests is `test_gpupass`'s counting, not a validated run's clean exit.

### L7: A capture per laptop, with the names in it (eyes)

With RenderDoc (and Nsight on the RTX laptop): launch `SupersonicEngine.exe --frames 60 --fixed-step --debug-labels --scene <absolute>\assets\scenes\MainScene.scene`
and capture a frame. Expect, in the event browser, regions named `Shadow cascade 1` (and the other cascades that were
re-rendered), `Scene` containing `World shapes` only when a shape was drawn, `Bloom and composite`, `ImGui`, and in a
scene with point or spot shadows `Shadow point slot s face f` and `Shadow spot slot s`; `Screen overlay` when a HUD is
drawn. Say whether the names read sensibly. **An agent never marks an eyes item verified**: this is yours to look at and
the owner's to accept. Without `--debug-labels` (and without validation) the capture has no regions: say that too.

### L8: Calibrate against the games (the card's step 8)

The sizes of `lit2d` and the rest are guesses until one real level of each game has been measured. Run each game once with
`--frames 300 --fixed-step` on its heaviest level (Magic Portals' 4-32 is the heaviest per its `docs/android.md`; Penumbra: a
lit arena) and write each `[Counts]` block into the Outcome. Compare with `lit2d` (2,048 drawn, 48 lights, 2 draw calls):
is it the same order of magnitude in drawn sprites, lights, blended draws? Say which numbers in `tests/SpeedScenes.hpp` you
would change; **do not change them** (every count in `counts.json` would move): the owner decides, and a changed scene is a
re-record with a reason in UPGRADING.

### L9: Both games, and the flag-off pictures

At each game's pin, then with the engine at `d62d6bc`: Magic Portals `test_mp_layer` (it links the renderer) and
`test_mp_timebase`; Penumbra `test_pn_smoke`. Expect identical verdicts and counts. The perf line a Magic Portals tester
sends (`docs/android.md:373`) is unchanged until the game sets `gpuTimers`. Then on each laptop `python tools/fixtures.py
check` (F13) against that laptop's own baseline: expect every picture unchanged from its own earlier run (this engine
moves none), and `python tools/fixtures.py diff --base <exe> --new <exe> --new-arg=--gpu-timers --new-arg=--debug-labels`:
expect every fixture identical (timestamps and labels change no pixel). A moved picture is a finding; nothing is
re-recorded.

### L10: The record

Write into the Outcome: both baselines' file names and the largest ratio of step L3; the MSVC allocation block; the
`[Gpu]` medians per scene per laptop with the timestamp bits and period; the test and check counts per configuration;
`test_speed`'s wall time in Debug and Release; whether `counts.json` reproduced on each laptop (yes, or the rows that
did not); the validation and capture results; and the commands you ran, verbatim.

## Owner decisions this document does not make

- Whether GPU timers default on when `perfOverlay` or `perfLogSeconds` is (the card's default: off and opt-in per game: it
  changes the perf line a tester sends), and whether capture labels default on for desktop builds (default: off
  everywhere, because no phone is in the verification plan).
- Whether `tools/speed/baselines/<machine>.json` are committed (they name a CPU model and an OS version; the card's default
  is yes, they are the point of the exercise).
- Whether to add a generated 24-joint rig to `characters_300` (bender has two joints, so 300 characters say little about
  skinning cost) and whether the games' own heaviest levels become speed scenes (needs Magic Portals' `out/` data).
- Whether `speed.py`'s engine-run `lit2d` gets its shadow strips from a test-only layer (so the strip path is timed).

## Not done, and why

- Debug-leg and MSVC allocation ceilings: need MSVC (L1, L4).
- Real GPU numbers, the baselines of both laptops, a capture: need the laptops (L3, L5, L7).
- Object names for images and buffers (the roadmap's F1 residual, about 0.3 weeks) and the sky, opaque and blended
  sub-labels inside the scene pass (they need a hook in `RenderSystem::Render`): left for a second pass.
- The optional feed of GPU time into `DynamicResolution` (F2's optional part): deliberately not done.

## Outcome

Empty until the run. Append, on `local-verification-s28`: passed, failed or not run, with exact numbers, surprises first.

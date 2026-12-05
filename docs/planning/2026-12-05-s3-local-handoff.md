# Local verification handoff: the query layer (S3), 5 December 2026

**Read this first if you are the agent asked to verify S3 on the owner's PC and laptops.** It says what S3 changed, what the cloud
session has and has not checked, and what to run, in order, with the result each step should give written down *before* the run. It is
the next of the documents of this kind (the shape is [2026-11-28-s7-local-handoff.md](2026-11-28-s7-local-handoff.md) and
[2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md)). Their Rules (the E0 handoff's six) and recipes apply here unchanged
and are not repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you
can find; run each executable once (Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver,
compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S3](2026-11-27-plan/cards/S3.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 1, lane B: `Raycast`,
`OverlapSphere` and `IsGrounded` answer about the shapes the solver collides (an oriented box, a true capsule, a hull's faces, terrain)
instead of the world bounding box of each, with a ray that begins inside a solid reporting distance 0 for every shape; and the query layer
gains `RaycastAll`, `OverlapShape`, `OverlapShapeHits`, `OverlapPoint`, `QueryFilter` (with the migration switch `approximateShapes`) and
`PhysicsShape`, and the script ABI gains `raycastAll` and `overlap` (14.5). It sits on branch `wave1/b`, on top of `c877307`. **The code
to verify** is the tip of that branch at which this file exists. The commits are listed in the tracker row of
[2026-11-27-plan-tracker.md](2026-11-27-plan-tracker.md).

This is a dated snapshot: append your results to the Outcome at the foot, on a branch (`local-verification-s3`), and do not edit the
sections above it.

## What S3 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has the entry ("S3: the query layer answers about the shapes the solver collides ..."). In short:

- **What a query answers moves.** A rotated box, a capsule and a hull are what they are and not the box that holds them; a ray that begins
  inside a solid is distance 0, the normal opposite the ray, `startsInside`, for every shape; an exact tie goes to the collider gathered
  first; a collider at NaN is no longer hit by every ray; non-finite input is no hit. `QueryFilter::approximateShapes = true` on the filter
  overload of `Raycast`, `OverlapSphere` or `IsGrounded` gives the old answer back, per call.
- **New:** `RaycastAll`, `OverlapShape`, `OverlapShapeHits`, `OverlapPoint`, `QueryFilter`, `PhysicsShape`; the queries live in
  `src/core/PhysicsQueries.cpp` now and the pure ray tests in `src/core/RayGeometry.cpp`.
- **ABI 14.5:** `raycastAll` and `overlap` appended to `SupersonicScriptPhysics`; `SupersonicScriptRayHit` is 40 bytes and
  `SupersonicScriptShape` 48. Taken as a minor although `raycast` and `isGrounded` answer differently: **the owner decides whether that
  should have been a major** (open, as for S9's 14.4).
- **Moved values: none.** No replay checkpoint, `kCanonical`, trail, state hash, golden table, corpus trace or `physics_bench` body
  checksum moves, because nothing a tick runs calls a query (the only sample script that does, `PlayerScript`, is named by no scene).
  What moved is assertions that name the minor (4 to 5) and the physics block's size (3 to 5 pointers).

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb, the box being a shared 4-CPU container: any timing
here is under load and means little.

Everything here is at the code of commit `d3b13ff` (the tip's code: the commits after it change documents only), GCC 13.3 and Clang 18.1.3 on glibc 2.39, x64,
Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb, the box being a shared 4-CPU container: any timing here is under load and means little. The evidence
(logs, outside git) is in `/home/user/w1-evidence/S3/` on the cloud box and is not part of the branch.

| Check | Result |
|---|---|
| `SUPERSONIC_WERROR=ON` Release build of every target, GCC 13.3 | no warning; a second ninja finds nothing to do |
| The same on Clang 18.1.3 (`-DCMAKE_CXX_COMPILER=clang++-18`) | every one of the 179 build steps of the tree, no warning; all 80 ctest entries pass (the two device suites under Xvfb); `test_queries` prints the same oracle line, the same 21 differential lines and the same trail as GCC |
| `ctest` over the whole tree, GCC (`SUPERSONIC_REQUIRE_DEVICE=1` under `xvfb-run` for the two device suites) | 80 of 80 entries pass; `test_hotreload` Skipped (the cloud runs as root: its read-only-folder leg cannot run), `test_device` and `test_gpupass` ran on lavapipe |
| `test_queries` (new) | 813 checks, 0 failures; the oracle line, the differential and the trail below, the same on GCC and on Clang |
| `test_scriptabi` 588 checks, `test_scripts` 96, `test_physics` 390, `test_determinism` 242 (`kCanonical`, both trails unchanged), `test_replay` 1469, `test_simdriver` 1788 | 0 failures each |
| `git diff c877307 --numstat -- src/core/PhysicsSystem.cpp` | `0 464`: the solver lost the query block and gained nothing |
| `tools/check.sh docs` | the documented counts (78 suites), the badge, the table, the registrations, every path a document names, the tick's step names, the shader pin and the golden tables agree; every control held |
| `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` (eleven pins, the four corrupted-checkpoint controls, the seed probe, the stall and the hold probes) | exit 0: the eleven pinned recordings reproduce and a one-byte change in each is caught at the right tick (both corrupted-checkpoint controls where the recording has a checkpoint to spare; four recordings print `NOT CHECKED here: the first-divergence-kept guard` because they have only one checkpoint between tick 60 and their last, as before: the corpus's K18b holds it), the seed probe and its two controls, the stall and the hold probes |
| The corpus, 29 lines, windowed host and headless host, against the HU17 base (`/home/user/hu17-base/corpus-base`) | `compare: identical`: the two runs of this build are byte-identical (29 lines, 128 files) and every file of every line is identical to the base's |
| `tools/check.sh options` (tests and plugin OFF, `SupersonicHeadless`, a game's view of the engine) | passes (run after the CMake change; no CMake file changed since) |
| `physics_bench`, base `c877307` against the tip, same machine, interleaved three times | `stacks d4249878ec95c880`, `queries cbcced82187a528c` (181952 hits), `chains 1742f35dae6322aa`: equal in all six runs |
| `git status -- assets/shaders` | empty: no `.spv` was written, none was asked to be |

**Failing first.** `test_queries` was written before the code and run against a stub with the final signatures (the old bodies behind the new filter overloads,
every new query returning nothing, `RayGeometry` returning no hit): 473 checks, 231 failures in 29 of its 32 cases, no crash and no missing symbol; three cases
cannot fail against a stub, each for a reason that is its subject (the card's "As built" says which). The cases added since each failed against the mutant they
were written for (`docs/planning/2026-12-05-s3-mutants/`, the section on the first run).

**Mutation and statement deletion.** 83 mutants, one defect at a time: 72 against `test_queries`, of which 68 are killed and the 4 that are not are statements
that do nothing a test could see (a second line of defence, a cache's hygiene, a memo's owner check); 11 against the script ABI's glue, 10 killed. A sweep that
deleted every statement of every function S3 created (559 statements, then 14 more for the bound pass) found one real defect, a sphere's overlap bound too
small under an uneven scale, and cases nothing exercised; each has a test now. The table, the patches and the reasons are in
[2026-12-05-s3-mutants/README.md](2026-12-05-s3-mutants/README.md).

**What the numbers on this machine are, for step 2 below.** The oracle line, the 21 differential lines and the trail line are printed by `test_queries`; the
trail (state hash `ff5a990344033f2a`, query bits `8afedebcd357e2e3`, 5294 hits) is the same on GCC and on Clang, and is the number the laptops are asked to
reproduce.

**Not checked on the cloud, and why:** MSVC (no Windows); a second CPU; AddressSanitizer (the orchestrator runs `tools/check.sh asan` once per integration, not per card); both
games (their repositories are not on this machine, and are treated as read-only); a plugin loaded from a rebuilt `GameScripts` library (`test_scriptabi` drives
the glue through `ScriptEngine::Update` with registered functions, and `test_hotreload` loads libraries that are not the sample); the sample plugin's optional
demonstration of the new calls (not written); the pictures (nothing in the renderer or a shader changed).

## What only a laptop can show

Everything below is NOT CHECKED by the cloud. Each step has the command in a Git Bash form and a PowerShell form, an Expect line, and what a
failure means.

### 1. MSVC builds the branch, every target, Debug and Release, and every suite runs

```bash
cmake -B build-msvc -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build-msvc --config Debug --parallel
cmake --build build-msvc --config Release --parallel
ctest --test-dir build-msvc -C Debug --output-on-failure
ctest --test-dir build-msvc -C Release --output-on-failure
```
```powershell
cmake -B build-msvc -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build-msvc --config Debug --parallel; cmake --build build-msvc --config Release --parallel
ctest --test-dir build-msvc -C Debug --output-on-failure; ctest --test-dir build-msvc -C Release --output-on-failure
```
**Expect:** no warning (the new files are built with `/W4` and `/WX` through the suites' own flags); `100% tests passed` of 80 entries in each
configuration, `test_hotreload` Skipped only if the shell is elevated. **A failure means:** the first compile error or warning is the finding.
Two places the cloud could not see are the likeliest: `src/core/PhysicsQueries.cpp` keeps the old bodies' variables named `near` and `far`
(they were in `PhysicsSystem.cpp` and compile on MSVC today because nothing includes `windows.h` there; the file includes nothing that does), and
`tests/test_queries.cpp` writes OBJ files into `std::filesystem::temp_directory_path()` (a path with a space in it is a finding).

### 2. `test_queries` on both CPUs, and the numbers to compare

```bash
./build-msvc/tests/Release/test_queries.exe | grep -E "oracle:|differential|trail|checks,"
```
```powershell
.\build-msvc\tests\Release\test_queries.exe | Select-String "oracle:|differential|trail|checks,"
```
**Expect:** the last line `test_queries: 813 checks, 0 failures` (the cloud's count on GCC 13.3 and on Clang 18; a different count is a different number of
`CHECK`s in a loop that depends on a branch of the oracle: say which). The oracle line reads `0 disagreement(s)`: the counts in front of it
(`140 scenes, 3920 rays (957 hit, 251 began inside, 2962 missed, 1 left out as ambiguous), 1400 probes (359 found something), 1680 points
(171 inside something)`; the same on GCC and on Clang) come from the generator and the oracle in double with the C library's `sin` and `cos`, so on MSVC a ray within the 2 mm
margin of a surface may fall on the other side: **a difference of a few in "hit" or "ambiguous" is expected and is not a failure; any
`ORACLE DISAGREES` line is.** The differential prints 21 lines, each `0 mismatch(es)`, and the control (the old sphere query against a rotated box)
prints `45 mismatch(es)` of 199 compared on the cloud, or something of the same size, never 0 (a control that finds nothing means the differential could not see the thing it exists to see).
**The number that matters across machines** is this line, which is printed and pinned nowhere:

```
S3 query trail (600 ticks): state hash ff5a990344033f2a, query bits 8afedebcd357e2e3, 5294 hits
```
It is a 600-tick world (a floor, a prism, twelve dynamic bodies) with eight rays, a capsule overlap, a box overlap and a point query fired every
tick, hashed over every bit returned. **Expect the same three numbers on every machine** (GCC 13.3 and Clang 18 on the cloud already agree; MSVC is the third reading, and the suite draws every random number in a stated order for exactly that reason) (the query code is `+ - * /`, `sqrt` and `fabs`, and the world
steps through `DetMath`). If the `state hash` differs and `test_determinism` and the replay pins agree, the difference is the SOLVER's on this
world (record both and the first tick if you can bisect it with the trail's `PhysicsSystem::Update` alone: the test's second half runs the world
with no queries and must give the same hash). If only `query bits` differs, **that is the finding S3 exists to prevent**: a query answered
different bits on a machine that stepped the same world. Do not pin either number in the repository until the cloud and both laptops agree; then
the owner may.

### 3. The solver is untouched: `kCanonical`, the replay pins, the corpus

```bash
tools/verify-replay.sh --expect-checkpoints 0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0
```
```powershell
pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
```
**Expect:** the same four checkpoints as before S3 and the three steps of the script passing (the corrupted checkpoint caught at tick 180 and at tick 60).
`test_determinism` ends `242 checks, 0 failures` with `kCanonical` unchanged. **A failure means:** S3 touched the solver, which it must not have:
`git diff c877307 -- src/core/PhysicsSystem.cpp` is one deletion of the query block at the end of the file and nothing else. The other replay pins
(TimeStutter, RandomWalk, SignalDemo) and the corpus lines run on the cloud, below; a laptop run of them is welcome and not asked for here.

### 4. `physics_bench`: the bodies did not move, and what the exact queries cost

Build the benchmark in two trees, the base commit and the tip, on the SAME machine and compiler (a bench checksum is a same-machine value, not a golden):

```bash
git worktree add ../s3-base c877307
cmake -S ../s3-base -B ../s3-base/build -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_BENCHMARKS=ON && cmake --build ../s3-base/build --config Release --target physics_bench
cmake -S . -B build-bench -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_BENCHMARKS=ON && cmake --build build-bench --config Release --target physics_bench
../s3-base/build/tools/bench/physics_bench ; ./build-bench/tools/bench/physics_bench
```
```powershell
git worktree add ..\s3-base c877307
cmake -S ..\s3-base -B ..\s3-base\build -DSUPERSONIC_BUILD_BENCHMARKS=ON; cmake --build ..\s3-base\build --config Release --target physics_bench
cmake -S . -B build-bench -DSUPERSONIC_BUILD_BENCHMARKS=ON; cmake --build build-bench --config Release --target physics_bench
..\s3-base\build\tools\bench\Release\physics_bench.exe; .\build-bench\tools\bench\Release\physics_bench.exe
```
**Expect:** the `stacks`, `queries` and `chains` checksums are EQUAL between the two runs (the cloud's, for orientation only, are
`d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa`), and `queries`' `hits` is equal too on the cloud (`181952`; if it differs on a laptop, say by how much:
the card allows it to move because the answers are exact now, the checksum may not). The new `exact` and `spheres` lines are new: write down
`exact ... ms/iter`, `checksum` and `hits`, and the `spheres old ... exact ...` pair (cloud, a shared box: old 0.31 to 0.52 ms, exact 0.54 to 0.77 ms per 50 overlaps; scene D `exact` 3.2 to 3.5 ms/iter, checksum `9249785c4fd5949c`, `hits 116`, a same-machine value like the others).
Also write down scene B's `queries` ms/step for the base and the tip: the exact queries cost more than the old ones and the cloud's reading is **1.5 to 1.8 times** (2.9 to 4.2 ms on the base, 4.3 to 6.1 on the tip, interleaved on a shared box; the factor is the thing to compare, not the milliseconds). A laptop reading much worse than that is a finding about the bound pass (`rayMissesBounds`), which no suite times.
**A failure means:** a checksum of A, B or C that moved is a solver change, never a value to accept.

### 5. The plugin ABI, with a real library: 14.5 loads, 14.4 loads in it, 14.5 is refused by 14.4

No cloud suite loads the rebuilt sample plugin (`test_hotreload` loads libraries that are not the sample, and `test_scriptabi` drives the glue through
`ScriptEngine::Update` with registered functions). On the PC, from the branch tip:

1. Build `SupersonicEngine` and `GameScripts` in Debug (`cmake --build build-msvc --config Debug --target SupersonicEngine GameScripts`), run
   `.\build-msvc\Debug\SupersonicEngine.exe --scene assets/scenes/MainScene.scene --frames 120` from the repository root, and read the log:
   **Expect** `[HotReload] loaded GameScripts... with N script(s)` and no refusal. Then edit `plugins/sample_scripts/SampleScripts.cpp`
   (change a constant), rebuild `GameScripts` only while the engine runs without `--frames`, and **expect** the reload count in the statistics panel to go up.
2. Build the BASE commit's `GameScripts` (14.4) into a folder, copy it over the tip's `GameScripts.dll`, start the tip's engine: **Expect** it loads (a 14.4
   plugin is a prefix of 14.5) with no refusal line.
3. Build the TIP's `GameScripts` (14.5), copy it beside a BASE `SupersonicEngine.exe` (14.4): **Expect** one error line that names both numbers, of the form
   `plugin API 14.5 is newer than this engine's 14.4`, and the engine running on without it.
**A failure means:** step 2 refused is a prefix-rule bug; step 3 loaded is the worse one (the plugin could call `raycastAll`, which is not there).

### 6. Both games against the branch

Treat the game repositories as read-only data and work on branches of your own, as the E0 handoff says. Point Magic Portals' `engine/` at this branch and run, in this
order, `test_mp_fire`, `test_mp_boss`, `test_mp_demolish`, `test_mp_ghost`, `test_mp_sight`, `test_mp_player`, `test_mp_arrival`, `test_mp_portal`,
`test_mp_geometry` and `test_mp_routes` (128 routes in `tests/routes`, 6 in `tests/routes_gold`), recording WHICH moved and by what. Most level cases skip with exit
77 without the converted `out/` levels; say which skipped. Then, for each failure, switch the call sites named in UPGRADING's "To do" to the filter overload with
`approximateShapes = true` (Fire.cpp:48, Boss.cpp:246, Player.cpp:281 and Portals.cpp:94 for `OverlapSphere`; Fire.cpp:58 and Ghost.cpp:695 for `Raycast`;
spike/main.cpp:334 and test_mp_geometry.cpp:150 for `IsGrounded`) and run the failed ones again. **Expect:** every test the switch touches returns to what it
was before the pin bump. A test that does NOT come back is the finding: the old body is supposed to be exactly the old answer, and what differs is either
`RayHit`'s new fields or an `entt::null` call (UPGRADING item 6). Build Penumbra against the branch and run its suites once as a compile and regression
check; **expect** no change. Whether a moved golden is closer to the original game's Box2D behaviour or a regression is the owner's call; the engine side is decided by the numbers.

### 7. Eyes

None for the engine. (The debug draw's collider outlines, S22a, draw the solver's shapes and are not a query; this change does not touch them.)

## Still open from Wave 0

S3 touched nothing a Wave 0 handoff asks about except where it says so, but those handoffs are still open and this is where they are listed, so that nothing
that needs a laptop is forgotten. Each file's own Outcome section is where its results go; none has been filled in by the cloud.

| Handoff | What it still needs from a laptop | S3's effect on it |
|---|---|---|
| [E0](2026-11-28-e0-local-handoff.md) | The two lines joined: MSVC build and every suite, determinism on MSVC, the device suites on both GPUs, the replay round trip across the CPUs, the shader byte check, `physics_bench` equality (E6), pictures, both games | `test_queries` is one more suite (80 ctest entries); E6 now prints a scene D beside A to C, whose checksums are unchanged |
| [F13](2026-11-28-f13-local-handoff.md) | The fixture suite: MSVC CPU leg, a baseline recorded per GPU, the check, the cross-GPU diff, the eyes | none: no picture can move (nothing in the renderer, the shaders or a scene changed) |
| [F3](2026-11-28-f3-local-handoff.md) | The pinned shader compiler on Windows: the lock, 18 of 18 blobs, `spirv-val`, the guard through a real configure, the second laptop | none: `git status -- assets/shaders` is empty |
| [F8](2026-11-28-f8-local-handoff.md) | The GPU-pass harness: `test_gpupass` on each GPU, the layers, synchronization validation and its control, the editor under the layers | none |
| [S22a](2026-11-28-s22a-local-handoff.md) | The physics debug view: the device suites on both GPUs, the hull-heavy scene and the editor wiring by eye | none: the view draws the solver's own gather and calls no query |
| [S28](2026-11-28-s28-local-handoff.md) | The speed suite on MSVC (do the counts reproduce), per-machine baselines, the allocation ceilings, GPU timers and capture labels on real GPUs | none: no speed scene queries, and `test_speed`, which asserts the exact `SimCounts`, passes on the cloud (below) |
| [S4](2026-11-28-s4-local-handoff.md) | Script ABI 14.0: MSVC build, the sample plugin under `/we4244`, hot reload by hand with a real DLL, the replays, mouse look by eye, the editor's undo and Stop, both games | **step S3 (hot reload by hand) is the one to repeat on this tip**: the minor is 5 now, and this file's step 5 is the check of the prefix rule against a real library |
| [S6](2026-11-28-s6-local-handoff.md) | Names and groups: the `SignalDemo` replay on MSVC and across the CPUs, the Inspector's chips by eye, both games | none |
| [S7](2026-11-28-s7-local-handoff.md) | Time control: the replays, the hold probe, a stalled replay, the editor and a pause menu by eye, a 600-frame windowed run, both games | none |
| [S8](2026-11-28-s8-local-handoff.md) | The random service: the pinned legs on both laptops, the replays, the seed through the real app on Windows, the look by eye, both games | none |
| [S9](2026-11-28-s9-local-handoff.md) | Present mode, frame limiter, cursor: `PreciseSleep` on MSVC, the modes each laptop offers, the layers, the cursor baseline pair, ABI 14.4 on Windows | the header's history now has a 14.5 entry above 14.4 and the minor is 5: step 12 reads 14.4's numbers, which are all still true |
| [HU17](2026-11-29-hu17-local-handoff.md) | The simulation driver and the headless run: MSVC, every suite, the pinned replays through the real app and through `SupersonicHeadless`, the corpus across the modes and the CPUs, the old tree's base on a laptop, the editor session by eye, both games | none: S3 neither touches the tick nor adds a corpus line, and the corpus compare against the cloud's base was rerun after S3 and is identical (below) |

## Outcome

(Empty. Fill in on a branch.)

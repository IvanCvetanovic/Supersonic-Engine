# Local verification handoff: shape casts (X1), 6 December 2026

> **At the merged line (6 December 2026, `wave1/int3`) three numbers in this document moved, and the rest of it is as its lane wrote it.** The script ABI minors are S1 14.5, S5 14.6 and S3 with X1 together 14.7 (this document calls its own slots 14.5 and a physics block of five or six pointers: at the merged line the block is TEN pointers, S1's four at 3 to 6, then `raycastAll` 7, `overlap` 8 and `shapeCast` 9; the world block is 17 pointers); the repository has 82 registered suites and 84 `ctest` entries (this document counts its lane's 78 or 79 and 80 or 81); and `physics_bench` prints six lines, `stacks`, `queries`, `chains` and `triggers` held by `tools/check.sh bench` and `exact` and `casts` printed and pinned nowhere, with `queries` equal to `cbcced82187a528c` on GCC and on Clang (S1's review pass made the bench draw into locals, so the Clang value this document quotes no longer exists). Where a step below says 14.5, six pointers or offset 3, 4 or 5 for these slots, read 14.7, ten and 7, 8 or 9.

**Read this first if you are the agent asked to verify X1 on the owner's PC and laptops.** It says what X1 changed, what the cloud session has and has not
checked, and what to run, in order, with the result each step should give written down *before* the run. It is the next of the documents of this kind (the
shape is [2026-12-05-s3-local-handoff.md](2026-12-05-s3-local-handoff.md), [2026-11-28-s7-local-handoff.md](2026-11-28-s7-local-handoff.md) and
[2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md)). Their Rules (the E0 handoff's six) and recipes apply here unchanged and are not repeated:
a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you can find; run each executable once (Smart
App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card X1](2026-11-27-plan/cards/X1.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 1, lane B, after S3 on the same branch (`wave1/b`):
`PhysicsSystem::ShapeCast` and `ShapeCastAll` translate a sphere, a capsule or a box along a motion and report the first (or every) contact against every collider
kind, terrain included; `CollisionSAT::Manifold` gains `axisOverlap`, `Heightfield` gains `ForEachTriangle` and `ForEachVertex`, the script ABI gains `shapeCast`
(an append to 14.5), and there is a new suite, `test_shapecast`. **The code to verify** is the tip of that branch at which this file exists. The commits are
in the tracker row of [2026-11-27-plan-tracker.md](2026-11-27-plan-tracker.md).

This is a dated snapshot: append your results to the Outcome at the foot, on a branch (`local-verification-x1`), and do not edit the sections above it.

## What X1 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has the entry ("X1: shape casts ..."). In short:

- **New API, nothing existing changes.** `ShapeCast` (the nearest accepted hit) and `ShapeCastAll` (one hit per entity, ascending, `maxHits`), a `ShapeCastHit`
  (fraction, distance, the point ON the target, the normal from the target toward the shape, `startsOverlapping`, `penetration`, `isTrigger`, `converged`,
  `iterations`) and `ShapeCastOptions` (`reportInitialOverlap`, `initialOverlapDepth` = `kShapeCastRestDepth` = 0.012 m, the `accept` hook). Conservative
  advancement over the pair's oracle with a scale-aware tolerance; terrain in the solver's own model; translation only; targets static; concave level geometry
  waits for HP11 (a hull is cast as the pieces the solver collides). ARCHITECTURE.md 7l has the method, the oracle table and the limits.
- **The cast does not ask the solver's capsule-against-box and capsule-against-hull functions for its gap**, because they are too large for a capsule lying along a face (up to
  0.108 m, measured); it computes an exact segment-to-solid distance. (A finding, and a deviation from the card: below.)
- **ABI 14.5, appended:** `shapeCast` after `overlap` (the physics block is six pointers now), `SupersonicScriptShapeHit` is 48 bytes (the token at offset 40). The
  minor does not move.
- **Moved values: none.** No replay checkpoint (the eleven pins), `kCanonical`, trail, state hash, golden table, corpus trace or `physics_bench` body checksum
  moves: nothing a tick runs calls a cast, and a cast is a read (`testACastIsAReadAndLeavesTheWorldBitIdentical`). What changed in an assertion: the physics block's size (5 to 6
  pointers) in `test_scriptabi`.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb, the box being a shared 4-CPU container: any timing here is under load and means
little. The evidence (logs, outside git) is in `/home/user/w1-evidence/X1/` on the cloud box and is not part of the branch.

| Check | Result |
|---|---|
| `SUPERSONIC_WERROR=ON` Release build of every target, GCC 13.3 | no warning |
| The same on Clang 18.1.3 (`-DCMAKE_CXX_COMPILER=clang++-18`) | no warning (it found an unused constant in the new suite, fixed, and a corpus generator whose two multi-draw expressions built different poses on the two compilers, fixed: GCC and Clang now print the same corpus, hash included) |
| `ctest` over the whole tree, GCC and Clang (`SUPERSONIC_REQUIRE_DEVICE=1` under `xvfb-run` for the two device suites) | 81 of 81 entries pass on both; `test_hotreload` Skipped (the cloud runs as root: its read-only-folder leg cannot run), `test_device` and `test_gpupass` ran on lavapipe |
| `test_shapecast` (new) | 19928 checks (13656 at the first close; the review pass added the rest), 0 failures on both; the numbers it prints are in step 2 (identical on GCC and Clang, and unchanged by the pass but for the one line it added) |
| `test_heightfield` 187 checks (125 before), `test_scriptabi` 655 (588), `test_convexhull` 257 (194: the review pass's mirrored-hull case), `test_queries` 3405, `test_scripts`, `test_physics`, `test_determinism` (`kCanonical`, both trails unchanged), `test_replay`, `test_simdriver` | 0 failures each |
| `git diff 9614317 --stat -- src/core/PhysicsSystem.cpp` | empty: the solver is untouched |
| `tools/check.sh docs` | the documented counts (79 suites), the badge, the table, the registrations, every path a document names, the tick's step names, the shader pin and the golden tables agree; every control held |
| `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` (eleven pins, the corrupted-checkpoint controls, the seed probe, the stall and the hold probes) | exit 0: the eleven pinned recordings reproduce and a one-byte change in each is caught at the right tick |
| The corpus, 29 lines, against the HU17 base (`/home/user/hu17-base/corpus-base`) | identical to the base on every file of every line (29 lines, 128 files), twice: the run of this build is byte-identical to itself as well |
| `physics_bench`, scenes A to C | `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa` on GCC 13.3 with libstdc++, equal to the base built there (scene B's world is drawn through `std::uniform_real_distribution` and a three-argument `glm::vec3(u(rng), ..., u(rng))`, so it is a different world on another compiler or library: A to C are SAME-MACHINE values, step 3); scene D equals S3's tip (`16b9f2fe6af13f97`, 134 hits); scene E: `7ba98c5d509342f9` (106 hits; re-recorded in the review pass, UPGRADING.md has the old number and why), the same on Clang 18.1.3, whose scene D is the same too and whose scene B prints `8e644dd8cb1f3060` (A, C and B are compared with a base built on the same machine; the sunk-start fix did not move any of the five) |
| Mutants: 163, each a deliberate defect of the new code through the gates (`docs/planning/2026-12-06-x1-mutants/README.md`) | 152 killed, 11 survive, each with its reason: X32 the search's ends, X45 a speed-up, Q24 and N70 a cap no exact oracle reaches, H04 a redundant guard, and N23, N27, N28, N31, N33 and N83 of the review pass, each MEASURED by a differential probe over 6,000,000 random terrain casts (N23 changes 44 of them within the tolerance contract, N83 changes which of several tied contacts at fraction 0 is named; the rest change none); the 6 `R` mutants are the first red run's stubs, put back under the final tests |
| The statement-deletion sweeps: every function the card created (466 statements at the first close) and what the review pass changed (280 statements) | first close: 263 killed, 182 not mutants, 21 survive; review pass: 146 killed, 103 not mutants, 31 survive (`sweep-results-review.tsv`); every survivor is accounted for in the README (equivalent, a speed-up, a defence of a state that cannot be built, or measured: 0 of 6,000,000 casts differ for every `ShapeSweep.cpp` row but one, which differs only on starts deeper than the resting band, 6 of 6,000,000) |
| The review pass (`X1 review fix (1 of n)` to `(11 of n)`; the card's As built and UPGRADING's first X1 entry list what each fixed) | its gates re-run at the tip: every target with `SUPERSONIC_WERROR` on GCC and Clang, 81 of 81 ctest entries on both, `tools/check.sh docs`, `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay`, the corpus (29 lines, 128 files identical to the base) and `physics_bench` (above) |
| `tools/check.sh options` (X1 adds a suite and a source file to the glob, so the CMake legs were asked; run before the closing commit, and nothing in CMake changed after it) | exit 0: the tests-and-plugin-off tree, `SupersonicHeadless` there, and a game's view of the engine (`tests/subproject`) |
| `git status -- assets/shaders` | empty: the cloud writes no `.spv` |

What was NOT run here, and why: `tools/check.sh frames`, `fixtures`, `validation` and `speed` (nothing in the renderer, a shader, a scene or a speed scene's counts changed: no scene casts, the tick is not touched, and `git status -- assets/shaders` is empty);
`tools/check.sh asan` (the orchestrator runs it once per integration).

## What the cloud could not check

MSVC (no compiler here); a second CPU (every number the cast prints is the cloud's alone until the laptops agree); a real GPU (nothing here draws); the games (neither
repository is on this machine); the sample plugin through a REAL `dlopen`/`LoadLibrary` calling `shapeCast` (the ABI is exercised through `ScriptEngine::Update` with a registered script,
as S3's was; no sample script calls it); `tools/check.sh asan` (the orchestrator runs it once per integration; `test_shapecast` is built to be its fair share: about
3 s in Release); `libc++`, arm64, macOS and Android.

## What to run, in order

Each step has the command in a Git Bash form and a PowerShell form, an **Expect** line, and what a failure means.

### 1. Build and run every suite on MSVC, both configurations

```bash
cmake -B build-msvc -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build-msvc --config Debug --parallel; cmake --build build-msvc --config Release --parallel
ctest --test-dir build-msvc -C Debug --output-on-failure; ctest --test-dir build-msvc -C Release --output-on-failure
```
```powershell
cmake -B build-msvc -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build-msvc --config Debug --parallel; cmake --build build-msvc --config Release --parallel
ctest --test-dir build-msvc -C Debug --output-on-failure; ctest --test-dir build-msvc -C Release --output-on-failure
```
**Expect:** no warning (the new files are built with `/W4` and `/WX` through the suites' own flags); `100% tests passed` of 81 entries in each configuration, `test_hotreload`
Skipped only if the shell is elevated. `test_shapecast` has a 300 s cap: in Release it takes about 3 s on the cloud box idle (6 s under its load) and the checked STL of a Debug
build is slower by a good factor, so **a Debug run that approaches the cap is a finding with its time** (report it; do not raise the cap). **A failure means:** the first
compile error or warning is the finding. Four places the cloud could not see are the likeliest: `src/core/ShapeSweep.cpp` and the new block of `PhysicsQueries.cpp` use
`min` and `max` through `std::` only and name no variable `near` or `far` (they are macros where `windows.h` is included, which nothing here does); the suite's
`#define CHECK_CLOSE` and `std::array` initialisers; `tests/test_shapecast.cpp` writes OBJ files into `std::filesystem::temp_directory_path()` (a path with a space in it is a finding);
and `Heightfield::ForEachTriangle`'s lambdas in `tests/test_heightfield.cpp` (`static_cast<const glm::vec3*>(triangles[which])`).

### 2. `test_shapecast` on both CPUs, and the numbers to compare

```bash
./build-msvc/tests/Release/test_shapecast.exe | grep -E "^  (settled bodies|axisOverlap|the solver's|shape cast corpus|brute force|worst|inherited|terrain corpus|terrain tolerance|contact at a coarse|capsule gap|mirrored hulls)|test_shapecast:"
```
```powershell
.\build-msvc\tests\Release\test_shapecast.exe | Select-String "^  (settled bodies|axisOverlap|the solver's|shape cast corpus|brute force|worst|inherited|terrain corpus|terrain tolerance|contact at a coarse|capsule gap|mirrored hulls)|test_shapecast:"
```
**Expect** the cloud's lines (GCC 13.3 and Clang 18.1.3 print the same, byte for byte):

```
  contact at a coarse tolerance: 36 hits, 17 of them stopped more than 1 mm from touching
  capsule gap against GJK at the reported pose: 184 hits, the worst difference 1.3e-07 m
  terrain tolerance: 400 of 400 poses reach a grid of scale 4, 9 of them on an edge or a vertex, 11 stop where an unscaled tolerance would not
  settled bodies: 12 cases (a box, a capsule and a sphere on a box, a rotated box, a hull and terrain); deepest resting depth over the last 100 of 300 ticks: 0.005681 m (kSlop 0.005); furthest above the floor: 0.000000 m; kShapeCastRestDepth 0.0120 m
  axisOverlap: 2557 random box pairs apart (the gap was 0.704 of the distance at worst) and 443 overlapping, 20 of which have clipped contact points shallower than the axis' overlap by over a millimetre
  the solver's CollideCapsuleObb reports a gap up to 0.1083 m too large for a capsule 3 long lying along a unit box's face; the cast's own is exact
  mirrored hulls: 600 casts of a sphere, a capsule and a box against five placements, 283 of them hit
  shape cast corpus: 864 poses (549 hit, 315 missed); 445 the oracle says must hit, of which 0 were missed (all 0 of them in a pair whose solver narrowphase cannot see the overlap at any of 2048 samples); 315 missed poses graze either way; 6 hits earlier than the solver's own overlap sees them (inexact pairs only)
  brute force: 216 poses sub-stepped at 2048 samples through OverlapShape, 148 of them overlapped; 0 hits flagged converged = false
  worst iterations 6; hit pose deepest inside the target by 0.000009 m (549 checked; 343 head-on hits tight, 14 of them where the solver's narrowphase has its documented hole); contact point at most 0.000000 m off the target's surface (549 checked)
  inherited holes by cell (cast shape x target): (none listed means none)
  shape cast corpus hash: 429f5a7e8e997a7f
  terrain corpus: 90 poses on random grids (52 hit, 38 missed, 52 the solver's own contact functions touch); worst iterations 4, bisections 0, 0 not converged
test_shapecast: 19928 checks, 0 failures
```

The corpus is built from the engine's own `DetMath` trig, the engine's own `TransformComponent` rotation and a generator whose every draw is in a stated order, so **every number above should be
identical on MSVC and on both CPUs, the hash included**: it is the cross-machine value of this card, printed and pinned nowhere (the card: "pinned only after they agree"). The counts of the
corpus (864 poses, 549 hit, 445 the oracle says must hit and none missed) come from double-precision GJK distances compared at a margin of 0.2 to 0.6 mm and from float poses that
depend only on `+ - * / sqrt`; **a difference of one or two in a count is a pose that fell on the other side of its sandwich on that machine: say which pose** (the suite names it
in its own failure message when it fails; run with a debugger or add a `std::printf` of `label` in `checkPose`) **and never re-pin or widen a margin**. A different corpus HASH
with the same counts is a different last bit of some hit's fraction, point or normal: the finding the hash exists to make. **A failure means:** read the label in the first FAIL line: the pose names its cast shape, its target and its mode.

**What the review pass added to the suite, and what a laptop could disagree with.** Three groups. (a) The cases that SETTLE bodies (the twelve settled-body cases: a body rests 5.68 mm in; the stacks of one to five unit boxes, which rest 5.7, 9.0, 14.1, 5.7 and 9.6 mm in, so a stack of three is past the 12 mm band and a cast from it is an overlap unless the caller passes a skin): these step the solver for 300 ticks, so a laptop that prints other depths has moved the solver and the physics pins will say so first (a larger finding than X1's). (b) The cases built from the engine's own `DetMath` and a stated-order generator (the mirrored-hull casts, the crease and seam cases, the ramp, the hit that a pair ending without one must not take from another, the sunk-start cases, `UnitNormal`'s branches): bit-identical wherever `+ - * / sqrt` are, which is every machine. (c) Anything that casts over a GENERATED terrain grid (`TerrainGenerator::SampleHeight` has the C library's `sin` and `cos` in its heights): its bits follow the libm, the cast adds no libm of its own, and a difference there is a libm difference to report with the libm's name and not an X1 defect; none of the printed numbers above is of that kind. **One new thing the suite pins that is a limit and not a feature:** a shape sunk into the ground that ENTERS a new column in the middle of its motion is not swept (ARCHITECTURE.md 7l: 9 of 31,804 random casts disagree with the solver); a laptop's run does not test it, the number is the cloud's.

### 3. `physics_bench` on each laptop

```bash
cmake -S . -B build-bench -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_BENCHMARKS=ON && cmake --build build-bench --config Release --target physics_bench
./build-bench/tools/bench/Release/physics_bench.exe
```
```powershell
cmake -S . -B build-bench -DSUPERSONIC_BUILD_BENCHMARKS=ON; cmake --build build-bench --config Release --target physics_bench
.\build-bench\tools\bench\Release\physics_bench.exe
```
**Expect:** scenes A to C equal to the BASE BUILT ON THE SAME MACHINE WITH THE SAME COMPILER AND LIBRARY, which is the equality that matters: build the commit before this branch there (`git worktree add ../base 491864f`,
configure and build `physics_bench` the same way) and compare its three checksums with this branch's. On the cloud's GCC 13.3 with libstdc++ they are `stacks d4249878ec95c880`, `queries cbcced82187a528c`,
`chains 1742f35dae6322aa`; **they are not numbers to expect on another compiler or library**: scene B draws its world through `std::uniform_real_distribution` (implementation-defined) and builds
`glm::vec3(u(rng), 0.5f + u(rng) * 0.3f, u(rng))` (an argument order the language leaves open: GCC's is last first, Clang's first first), and scene A to C keep that generator because their pinned checksums
were made with it. A laptop on MSVC, or on Clang with libc++, may print other numbers for B and equal numbers between its own base and its own branch: that is the pass. (The Wave 0 handoff E6 asks the same
of both laptops; a laptop that already ran it against its own base need not repeat it.) Scenes D and E are the scenes whose draws are in a stated order, so their checksums are PRINTED numbers to compare between
the two laptops and with the cloud's: `exact ... checksum 16b9f2fe6af13f97  hits 134` (S3's scene D) and `casts ... checksum 7ba98c5d509342f9  hits 106` (scene E: 100 capsule casts and 100 box casts through 120
colliders, a few tens of microseconds each on the cloud box under load; the review pass named a capsule's two draws, which had been left to the compiler, and re-recorded it from `80621d9a86a6ddef`, 107 hits:
UPGRADING.md). **A scene A to C that moved against its own base is a defect of this change**; a D or E that differs between two machines is a finding about float arithmetic on one of them (the draws are the
same everywhere now).

### 4. The plugin ABI with a real library

The S4 handoff's hot-reload step S3 (a real `GameScripts` DLL loaded, reloaded and refused by hand) repeated on this tip: the minor is still 5, the physics block is six pointers now, and the
header gained `shapeCast`. **Expect:** the sample plugin built against this header loads; one built against S3's header alone (five slots) loads too (it reads five of six); nothing else changes. **And the other direction, which the version gate cannot see** (the review pass's finding: S3's tip and this one both answer minor 5, the blocks carry no size): the sample plugin built against THIS header and loaded by an engine built from S3's tip (`491864f`, five slots) loads without a refusal, and is safe only while no script reads `shapeCast` (the sample has none; a script that did would read a sixth pointer past the end of its block). `ScriptPluginApi.h` says so and says plugins are rebuilt with their engine until 14.5 ships; the bump of the minor is the owner's, with 14.4's cursor constant's open question. **Expect:** the sample plugin loads and runs MainScene's scripts under either engine.
No sample script calls `shapeCast`; a one-off script that does (`ctx->physics->shapeCast(...)`, a sphere moving at a box in the scene) is the way to see it through a real library: its first
call should return 1 with a `fraction` and a `point`. (Optional: the cloud holds it through `ScriptEngine::Update`, in `test_scriptabi`.)

### 5. Both games against the branch

Build Magic Portals and Penumbra against this tip (the engine as a subproject; `SUPERSONIC_ENGINE_DIR` as ever) and run each game's own suites. **Expect:** no test moves, because neither game calls a cast
(the card's survey, which the cloud could not repeat: neither repository is on this machine): the check is that the build still works (one new suite in the engine, `ShapeSweep.cpp` in the glob) and
nothing a game pins has moved. A moved value is the most important thing you can find.

### 6. The eleven replays and the corpus across the CPUs

Part of the Wave 0 queue (E0's replay round trip across the CPUs, HU17's corpus across the modes). **X1 adds nothing to them and should move nothing**: if either moves on a laptop where it
passed before this branch, X1 is a suspect only if the difference names a cast (no tick calls one).

### 7. Eyes

None for the engine. The feel of a character built on casts (step heights, slope sliding, one-way platforms) needs the owner's hands and belongs to S2.


## Still open from Wave 0 (and S3)

X1 touches nothing a Wave 0 handoff asks about except where the last column says so, but the Wave 0 rows of the tracker (E0, S7, S8, X2, S6, S4, S22a, S28, F8, F13, S9,
F3 and HU17) and S3 are all still waiting for a laptop, and this is where they are listed so that nothing that needs one is forgotten. **The authoritative index is the Wave 0
local testing queue**, `docs/planning/2026-12-05-local-testing-queue.md` (commit `6cf2e18` of `claude/beautiful-cray-qs85oy`, which carries `c877307`; it is not on this branch):
674 rows in 16 phases, in the order to run them, each with the machine, who and the number or string to expect, and the owner decisions with their defaults. The table in
[S3's handoff](2026-12-05-s3-local-handoff.md) ("Still open from Wave 0") lists every source file one line each with its row count; X1's effect on each is below, and the
rows of X1's own steps above come after the queue's compiler session on the PC (one MSVC build and `ctest` of the tip serves all the batches).

| Code | What it still needs from a laptop | X1's effect on it |
|---|---|---|
| E0 | The two lines joined: MSVC build and every suite, determinism on MSVC, the device suites on both GPUs, the replay round trip across the CPUs, `physics_bench` equality (E6), pictures, both games | `test_shapecast` is one more suite (81 ctest entries); E6's `physics_bench` prints a scene E beside A to D (A to C's checksums are the equality that matters; D and E are printed numbers to compare between the two laptops) |
| F13, F3, F3B, F8 | The fixtures, the pinned shader compiler and the GPU-pass harness | none: no picture, shader or blob moves (`git status -- assets/shaders` is empty) |
| S22a | The physics debug view by eye and on both GPUs | none: it draws the solver's own gather and calls no cast |
| S28 | The speed suite on MSVC, baselines, allocation ceilings, GPU timers | none: no speed scene casts and `tools/check.sh speed` counts are unmoved |
| S4 | Script ABI 14.0: hot reload by hand with a real DLL, the sample plugin under `/we4244` | **its hot-reload step is the one to repeat on this tip**: the physics block is six pointers now and the header has a `shapeCast` slot |
| S6, S7, S8, S9 | Names and groups, time control, the random service, present mode and cursor | none |
| S3 | The query layer on MSVC, both CPUs' trail, the real plugin load, both games with the switch | the oracle of `test_shapecast` is a second GJK oracle and the same hazards apply (a few poses at a 2 mm margin may fall the other way on MSVC; the suite's own sandwich is the arbiter) |
| HU17 | The simulation driver and headless run: MSVC, the pinned replays, the corpus across modes and CPUs | none: X1 neither touches the tick nor adds a corpus line |
| X2, LEGS, V11 | The reconcile batch, the determinism legs table, the 11 November handoff | LEGS: the `test_shapecast` corpus hash below is a new number for the legs table once the laptops agree on it |

## Outcome

(Empty. Append the results of each step, the machine it ran on, and every finding, on the branch `local-verification-x1`.)

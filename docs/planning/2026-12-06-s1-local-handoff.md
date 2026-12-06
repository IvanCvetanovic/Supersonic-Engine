# Local verification handoff: physics filtering, triggers and the collision event surface (S1), 6 December 2026

**Read this first if you are the agent asked to verify S1 on the owner's PC and laptops.**
It says what S1 changed, what the cloud session has and has not checked, and what to run, in order, with the result each step
should give written down *before* the run. It is the same kind of document as
[2026-12-05-s32-local-handoff.md](2026-12-05-s32-local-handoff.md), [2026-11-28-s7-local-handoff.md](2026-11-28-s7-local-handoff.md)
and [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md); their Rules and recipes apply unchanged and are not
repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you can
find; run each executable once (Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver,
compiler, CMake and SDK versions; report on a branch, not `main`.

**This file was revised by the review pass of S1** (commits `S1 review 1` to `S1 review 15` after `38c9d93`; the card's "As built" has a
"review and fix pass" note): the approach memory is now a time, `IgnoreCollision` wakes sleepers, the bench's `queries` scene no longer depends on the
compiler, and there are new pins and a new `bench` step. Counts and values below are the ones at the tip, not at `38c9d93`.

The work is [card S1](2026-11-27-plan/cards/S1.md) of the [detailed plan](2026-11-27-detailed-plan.md) (its "As built" section is the
record). **It is the first card that moves the tick on purpose**, so unlike S32 it has values that are MEANT to move, and the
first job of every step below is to know which. **The code to verify** is the tip of branch `wave1/a` at which this file exists
(the commits are listed in the card's "As built"; the base is `46d6b1f`, the tip of S32). Nothing has been pushed.

**Everything that Wave 0 still needs run locally is in [the local testing queue](2026-12-05-local-testing-queue.md)** (674 rows
in 16 phases, the one living list, written from the fifteen Wave 0 handoffs; it is on the branch that carries commit `6cf2e18`
(`claude/beautiful-cray-qs85oy`), not on `wave1/a`, so read it there). S1 ran none of it. **Run the queue on the tree it names, the
Wave 0 tip `c877307` (its Section 2's `tip` tree), NOT on this branch**: its numbers are that tree's, and at the S1 tip several differ
(next section). The queue is also where each later wave appends its own checks: **the rows S1 adds are at the foot of this file**
("Rows for the queue") for whoever merges the branches.

### The queue's expectations that differ at the S1 tip (so run those rows at `c877307`)

The queue names the S32 and S1 cards' changes nowhere, so a laptop session that builds this branch and reads a queue row will see
these differ. They are not findings; each is the S32 or S1 change doing what it says. Measured in the cloud (GCC 13.3, Release):

| Queue row | The row says | At the S1 tip |
|---|---|---|
| 5.59, 5.64 (`test_simdriver`) | 1788 checks (1774 and exit 77 with no plugin beside it); floors 1774 whole, 813 driver-only and 226 source-text, the last two exact | 1873 checks (1859 and exit 77 with no plugin); the suite's own floor is 1859, the driver-only floor 845 and the source-text floor 228 (S32 and S1 moved them, each with its reason in the comment above `testTheDriverOnlyCasesWereRun`) |
| 5.33, 5.34, 5.38, 5.40, 5.58 and the rows that quote them | `test_scriptabi` 388 to 491, `test_scripts` 58 to 87, `test_contacts` 96, `test_serialize` 687, `test_undo` 163, `test_determinism` 194 to 242 | `test_scriptabi` 507, `test_scripts` 133, `test_contacts` 225, `test_serialize` 877, `test_undo` 205, `test_determinism` 368, `test_physics` 1351, `test_scenemanager` 75 |
| 5.72 to 5.74 (S9's 12a to 12c, script ABI 14.4) | a plugin built at this commit is 14.4; a 14.3 plugin loads; a 14.4 plugin is refused by 684c255 | the engine is **14.5** (`SUPERSONIC_SCRIPT_API_MINOR` 5): a 14.4 plugin still loads, a 14.5 plugin is refused by an engine of 14.4, naming both |
| 5.16 (the 32-bit ABI pin check) | the pins of the 14.4 header | the physics block is **7** pointers (it was 3) and the world block **14** (it was 13): `check32.cpp` still must print nothing |
| 9.20 (`physics_bench`, this engine against `1ed50d9`) | identical checksums; Cloud GCC stacks `d4249878ec95c880`, queries `cbcced82187a528c`, chains `1742f35dae6322aa` | the same three, and a fourth (`triggers 3c82297a7731e98e`); **the bench's `queries` scene now builds the same world under every compiler** (S1's review), so on MSVC too it should read `cbcced82187a528c` |
| 14.47 (the PC's `queries` checksum differs from Linux's) | not looked into | **explained**: the bench built `glm::vec3(u(rng), ..., u(rng))` from three draws in one argument list, whose evaluation order is unspecified (GCC right to left, Clang left to right); MSVC built its own world. The tip fixes the order, and the row should read: equal to `cbcced82187a528c` on the PC's MSVC build of the tip; a difference there is now an engine finding |
| any row that reads `MainScene`'s, `TimeStutter`'s, `RandomWalk`'s or `SignalDemo`'s checkpoints, `kCanonical`, both trails, the corpus's pins | unchanged | **unchanged** (the tick moved a layer's read, not a hash) |
| 12.x corpus compare against `83acb1e` | identical | **DIFFERENT in the `trk` column of T rows, and nothing else**, by design (step S4 below) |

Run the queue at `c877307`; run THIS handoff at the tip. The two do not share a tree, a build or an expectation.

## What S1 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has six entries for it, newest first: the review pass (the corrections of S1's own code: the wake, the time-based memory, the self-pair, the four sentences of the header, the bench and its step); the script ABI 14.5; a layer reads this tick's contact
events; a trigger reports a kinematic body (the pair rule); a contact says where, how hard and how fast, a trigger's Exit says
it was a trigger, and the tracker keeps the speed a braked pair was closing at; and collision layers can be named and two entities
told to pass through each other. In short:

- **A static trigger reports a kinematic body, and a kinematic trigger reports a static wall** (`Proxy::hasBody`, the broadphase's
  rule). Not admitted: a kinematic body against static solid geometry, two kinematic solids, two statics with a trigger, a static
  trigger against terrain. It adds entries to the contact lists and moves no body (a trigger pair leaves the pair loop before
  anything is written).
- **`Contact` and `ContactTracker::Event` carry `point`, `impulse`, `approachSpeed`**; `PhysicsSystem::Update` takes a fourth
  argument, the list of pairs about to touch; the tracker merges a pair's substeps and remembers how fast a pair the solver
  braked was closing, for half a second of the tick and never fewer than `kApproachMemoryTicks` = 32 silent ticks (the card drafted one tick, which fails its
  own sweep; the first version of the memory was a fixed 32 ticks, which stopped working at a tick of 240 Hz and above: the review's finding, now a time).
- **A trigger's Exit event says `isTrigger == true`** (it said false).
- **The tracker, the contact fold and the debug view's copy stand above the layers in the tick**: a layer's `FixedUpdate` reads
  THIS tick's events. This is the one change that moves a number you will see: the `trk` column of the corpus trace.
- **Layer names** (`Physics.LayerNames` in a scene, written only when a name is not empty) and **per-pair exceptions**
  (`PhysicsSystem::IgnoreCollision`, run-time state in the context, in the hash only while a pair has both handles valid; a call that changes a pair WAKES its two
  entities, a self-pair in a hand-written vector is dropped).
- **Script ABI 14.5**: `raycastEx`, `isGroundedEx`, `layerMask`, `ignoreCollision` on the physics block, `contactAtEx` on the
  world block, appended; the old slots are what they were.
- The Inspector labels the collision layer boxes with names and has a "Collision Layer Names" group under World Physics. **No gate
  drives it: S5 below is yours, and an agent never marks it verified.**

## What moved, and what must not have

Measured in the cloud (GCC 13.3, Release, `SUPERSONIC_WERROR=ON`, lavapipe under Xvfb), against records taken BEFORE the first edit:

| Value | Before | After | Meant to move? |
|---|---|---|---|
| `physics_bench` `stacks`, `queries`, `chains` | `d4249878ec95c880`, `cbcced82187a528c`, `1742f35dae6322aa` | the same | no |
| `physics_bench` `queries` under Clang 18.1.3 (cloud, not GCC) | `8e644dd8cb1f3060` on a Clang build of `22db242` (the card's first commit, the engine code unedited) | `cbcced82187a528c`, GCC's | **yes, and not the engine's**: the bench's own scene was built from an argument list whose evaluation order is unspecified (GCC right to left, Clang left to right), so the two compilers stepped two different worlds (hits 181952 against 181548). The review pass draws the numbers into locals in GCC's order: GCC's value is unchanged to the bit and Clang's now equals it. Under MSVC the same scene is built whichever way it evaluates: **expect `cbcced82187a528c` there too** |
| `physics_bench` `triggers` (the new fourth scene), the checksum | `3c82297a7731e98e` (recorded on the unmodified solver by the commit that adds the scene) | the same | no |
| `physics_bench` `triggers`, trigger contacts over the 600 timed steps | 0 | 14000 | **yes**: the one number meant to move |
| the corpus's `trk` column (T rows), 29 lines against the old binary's traces | | 382 of 4836 T rows differ, on 23 lines (352 on 19 of the headless set's 24); every one is the old trace's NEXT tick (4808 adjacent pairs, the last T row of each of 28 lines having none after it, all hold) | **yes**: the tracker moved above the layers |
| every other corpus column, every recording, every exit status, the eleven replay pins, `kCanonical`, both trails, the hash of `buildScene` (`1412746410774041804`) | | the same | no |

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| `physics_bench` on MSVC, Release, at commit `22db242` (the bench's fourth scene on the UNMODIFIED solver) | four checksums of its own; **write them down** | not a cross-platform golden |
| `physics_bench` on MSVC at the tip | the same four checksums; `trigger contacts` 14000 | the new pairs are trigger pairs, which write nothing |
| ctest, MSVC, Debug and Release | every entry passes, `test_hotreload` as the machine decides | no platform-conditional code |
| the suites S1 touches, last line (GCC and Clang; the cloud's numbers, which MSVC must equal) | `test_physics` 1351, `test_contacts` 225, `test_scripts` 133, `test_scriptabi` 507, `test_serialize` 877, `test_determinism` 368, `test_scenemanager` 75, `test_undo` 205, `test_simdriver` 1873 (with the plugin beside the binary: 1859 without it, and exit 77) | |
| `physics_bench`'s four checksums on MSVC at the tip, by `bash tools/verify-bench-checksums.sh --exe <physics_bench.exe>` (Git Bash) | `stacks d4249878ec95c880`, `queries cbcced82187a528c`, `chains 1742f35dae6322aa`, `triggers 3c82297a7731e98e` | the scenes are now built the same way under every compiler, and the solver is plain float arithmetic: a difference on MSVC is a finding in the engine, never a value to move |
| `test_simdriver`'s new pins: `testAWorldWhoseHashDependsOnEveryFieldOfTheEvents...` (the events' digest `0d6c0d7392358ded` and the hash at tick 150, `11022f846c5e53db`) | pass | recorded with GCC 13.3 and agreed by Clang 18.1.3; the point, impulse and closing speed of an event are plain float arithmetic with no libm, so MSVC should agree. A mismatch is a CROSS-COMPILER FINDING (say which field if you can: the case's digest folds them in order); never a value to move |
| `testTheApproachMemoryIsATimeAndNotACountOfTicks` (`test_physics`), the 480 Hz drops | passes: the Enter's closing speed within 5 percent at 60, 120, 240 and 480 Hz | the physics is the same bit for bit |
| zero warnings, MSVC `/W4` and `/WX` | **zero, and no C4456** | the review found three shadowing locals GCC does not report (`-Wshadow` does); they are renamed. If MSVC reports a C4456, C4457 or C4458 in any file S1 touched, that is the finding |
| `kCanonical`, both recorded trails, the id-seeded constant, the eleven replay pins | unchanged | nothing S1 adds is folded at the defaults |
| `testDefaultExitOrderIsUnchanged` (`test_contacts`) on MSVC | passes | it builds a reference `unordered_set` the way the tracker does and reads the order of THIS library |
| `testApproachSpeedSurvivesTheBrakingStep` (`test_physics`) on MSVC | passes: the Enter's approach speed within 5 percent of `sqrt(2 g h)` at 12 landing phases for a restitution-0 ball, and the plain first-overlap speed below a quarter of it at some phase | the physics is bit for bit the same |
| the corpus on the laptop, old tree `83acb1e` against the tip | only the `trk` column of T rows differs, and each differing row is the old run's next tick | see "What moved" |

## The checklist

### S1: The records on the commit before the pair rule, MSVC

Check out `22db242` (it adds only the bench's fourth scene), **copy the tip's `tools/bench/physics_bench.cpp` over the one in that tree** (at
`22db242` the `queries` scene still takes its numbers from one argument list, so MSVC would build a world of its own there and the two files
would differ in `queries` for a reason that is not the solver; the file is the bench alone and the scenes it steps are the same), configure with the
benchmarks on and build `physics_bench` and `test_determinism`:

```
# Git Bash
cmake -B build-pre -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_BUILD_BENCHMARKS=ON
cmake --build build-pre --config Release --target physics_bench test_determinism
./build-pre/tools/bench/Release/physics_bench.exe | tee physics-bench-pre.txt
./build-pre/tests/Release/test_determinism.exe
```
```
# PowerShell
cmake -B build-pre -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_BUILD_BENCHMARKS=ON
cmake --build build-pre --config Release --target physics_bench test_determinism
.\build-pre\tools\bench\Release\physics_bench.exe | Tee-Object physics-bench-pre.txt
.\build-pre\tests\Release\test_determinism.exe
```

Expect four lines (`stacks`, `queries`, `chains`, `triggers`), each with a `checksum`, and `trigger contacts 0` on the last; **write
them down**. (Compare them with the cloud's four, which the bench now builds the same way on every compiler: `d4249878ec95c880`,
`cbcced82187a528c`, `1742f35dae6322aa`, `3c82297a7731e98e`. On this tree the pair rule is not there, so `triggers` reads the solver as it
was and `trigger contacts 0`.)

### S2: The same at the tip

Build the same two targets at the tip in `build-tip`, run them, compare line for line with S1's file (and run
`bash tools/verify-bench-checksums.sh --exe build-tip/tools/bench/Release/physics_bench.exe`, which holds the four to the cloud's values and has its own
controls). **Expect the four checksums equal to S1's and `trigger contacts 14000`.** A difference in a checksum is a defect of S1 (a trigger pair that wrote something),
never a number to re-pin: report the first scene that differs and stop. A different trigger-contact count is a finding to report
with the number (it is an integer the solver's pair geometry decides; the same bits give the same count).

### S3: Every suite, MSVC

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Expect zero warnings (**none of C4456, C4457, C4458 or C4459 in a file S1 touched**) and every entry passing. Compare the last line of each suite
named in the expectations table with the cloud's. A number of checks that differs is a finding (a case that did not run, or a platform branch).
Then `test_simdriver` by itself: its new pins (the events' digest and the hash at tick 150) are a cross-compiler claim that only GCC and Clang have made.

### S4: The pinned replays and the corpus, MSVC and across the CPUs

1. `pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints ...` for `MainScene`, `TimeStutter`, `RandomWalk` and `SignalDemo`
   with the pins in `tools/check.sh`: unchanged, the corrupted checkpoints caught. (Written, not run, in the cloud.)
2. **Across the CPUs**, in the same round as the other cards': record `MainScene` on one laptop and replay it on the other, and back.
3. **The corpus against the old binary**, the way the HU17 handoff's step 14 builds it (`83acb1e`, `record`, then `compare` with the
   tip): **expect it DIFFERENT, in the `trk` column only.** `compare` keeps the new run only if it is given `--out`, so make the set the two
   scripts read with it (or `record --out <new set>` at the tip):
   `bash tools/verify-sim-corpus.sh compare --base <old set> --host build/tests/Release/sim_trace_host --out <new set>` (its own verdict reads DIFFERENT; that
   is the behaviour change, not a failure of yours). Then run the two scripts of
   [2026-12-06-s1-local-handoff-scripts/](2026-12-06-s1-local-handoff-scripts/); **each now exits 1 on what it does not expect**, so read the exit status:
   `python3 columndiff.py <old set> <new set> --expect-lines 29` (expect `OK`, exit 0: each line's differences are in `trk` or none; the cloud's per-line numbers
   are in [UPGRADING.md](../../UPGRADING.md)'s entry for the tracker's move: K1 24, K2 24, K3 24, K4 12, K5 25, K8 2, K9 7, K10 14, ..., 382 in all) and
   `python3 shiftcheck.py <old set> <new set> --expect-lines 29 --expect-total 4808` (expect `OK`, exit 0, `TOTAL: 4808 equal, 0 not, over 29 lines`: the traces are
   the same on every machine, so the counts are too, and a different count is a finding). For the headless host's set, add
   `--skip K17,K19a,K19b,K19c,K20 --subset` (its five windowed-only anchors are refused by design; 24 lines, 352 `trk` rows, 4527 pairs). **Any other column that
   differs is a defect, with its first line.** (Both scripts have controls in the cloud's evidence folder: a truncated trace, a changed hash column, a missing line
   and an empty trace, a changed recording, and a count that is not so each exit 1.)

### S5: The Inspector, with eyes (and the screenshot rule)

An agent runs it and says what it saw in words; the owner accepts. On BOTH laptops, `--screenshot-ui` once each:

1. World Physics (the Inspector with nothing selected): the closed "Collision Layer Names" group. Open it, type `Default` into layer 0
   and `Player` into layer 1, and look: **nine** fields at first (layers 0 to 8, the ninth empty: the first eight are the ones a collider's boxes always show,
   plus one to type a ninth name into), and a tenth appears when layer 8 gets a name; an empty field is a layer with no name; the title counts the named
   ones. **Then paste a name of 100 characters into layer 2 and click out of the field and back: all 100 must still be there** (the field was a 64-byte
   buffer and cut a name at 63 bytes the moment it was edited; it grows with the text now, and nothing automated looks at it).
2. A Box Collider selected: with names, each layer checkbox in the two "Collision Layers" lists is labelled `N  Name`, one to a line, and
   a named layer above 7 is listed; with no names the rows are the old rows of eight numbered boxes. **Layout is not expected to differ
   between the laptops.**
3. One undo step: rename a layer, press Ctrl+Z, the name goes back; press Play and Stop, the names are still there.

### S6: A kinematic body entering a static trigger, with eyes

In the editor: a static box with Is Trigger on, and a box with a RigidBody set Kinematic that you move through it (the transform gizmo while
playing, or a script). The statistics panel's "Contacts: N (M trigger)" counts the pair while they overlap (before S1 it never counted a
kinematic body in a static trigger). Nothing moves.

### S7: Both games, if a clone is on the machine

Neither game reads engine events or the plugin ABI (the card's search), so no game suite is expected to move. If a clone is present,
build it against the tip and run its suites (Magic Portals' `test_mp_wake`, `test_mp_movers`, `test_mp_timebase`, `test_mp_routes`;
Penumbra's `test_pn_all`) and write down which moved and why. **MP's spike's row 'exit trigger, player kinematic' (`game/spike/main.cpp:598-605`) is
expected to read above 0 now.** Not run in the cloud (no game repository is in its container).

### S8: Other compilers and platforms, if anyone has them

Clang 18.1.3 builds every target with no warning and passes the suites S1 touches in the cloud; libc++, arm64, macOS and a 32-bit
build (the ABI pins are in `sizeof(void*)` units and are reasoned, not compiled, for armeabi-v7a) have not run S1's cases. The one case
that depends on the C++ library is `testDefaultExitOrderIsUnchanged`.

## Rows for the queue

For whoever appends them to `docs/planning/2026-12-05-local-testing-queue.md` (its Section 3 format: row, what, where, who, expect):

| Row | What | Where | Who | Expect |
|---|---|---|---|---|
| S1.01 | The four physics_bench checksums at `22db242` | both | agent | written down |
| S1.02 | The same at the S1 tip, and `trigger contacts` | both | agent | the same four; 14000 |
| S1.03 | Every suite, MSVC, Debug and Release; the nine suites' last lines; zero warnings (no C4456) | both | agent | the table above |
| S1.04 | The four replay pins and the cross-CPU replay | both | agent | unchanged |
| S1.05 | The corpus against `83acb1e`: `columndiff.py` and `shiftcheck.py` | both | agent | `trk` only; `0 not` |
| S1.06 | The Inspector: layer names, the colliders' rows, one undo step | both | eyes | looks right |
| S1.07 | A kinematic body in a static trigger in the editor | both | eyes | counted, nothing moves |
| S1.08 | Both games' suites against the tip | PC | agent | no suite moves; MP spike row above 0 |
| S1.09 | `bash tools/verify-bench-checksums.sh --exe <physics_bench.exe>` at the tip (and the queue's 9.20 and 14.47 read against it) | both | agent | the four equal the cloud's, `queries` included: the PC's old difference is explained |
| S1.10 | `test_simdriver`'s new pins (the events' digest `0d6c0d7392358ded`, the hash at tick 150 `11022f846c5e53db`) on MSVC | both | agent | pass; a mismatch is a cross-compiler finding |
| S1.11 | A 100-character layer name survives an edit of its field | both | eyes | all 100 characters stay |

## Outcome

(empty: the agent that runs this fills it in, on a branch)

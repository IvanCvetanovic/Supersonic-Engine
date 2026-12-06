# Local verification handoff: physics filtering, triggers and the collision event surface (S1), 6 December 2026

**Read this first if you are the agent asked to verify S1 on the owner's PC and laptops.**
It says what S1 changed, what the cloud session has and has not checked, and what to run, in order, with the result each step
should give written down *before* the run. It is the same kind of document as
[2026-12-05-s32-local-handoff.md](2026-12-05-s32-local-handoff.md), [2026-11-28-s7-local-handoff.md](2026-11-28-s7-local-handoff.md)
and [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md); their Rules and recipes apply unchanged and are not
repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you can
find; run each executable once (Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver,
compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S1](2026-11-27-plan/cards/S1.md) of the [detailed plan](2026-11-27-detailed-plan.md) (its "As built" section is the
record). **It is the first card that moves the tick on purpose**, so unlike S32 it has values that are MEANT to move, and the
first job of every step below is to know which. **The code to verify** is the tip of branch `wave1/a` at which this file exists
(the commits are listed in the card's "As built"; the base is `46d6b1f`, the tip of S32). Nothing has been pushed.

**Everything that Wave 0 still needs run locally is in [the local testing queue](2026-12-05-local-testing-queue.md)** (674 rows
in 16 phases, the one living list, written from the fifteen Wave 0 handoffs; it is on the branch that carries commit `6cf2e18`
(`claude/beautiful-cray-qs85oy`), not on `wave1/a`, so read it there). S1 ran none of it and changes none of its expectations
except where the section "What moved" below says so. The queue is also where each later wave appends its own checks: **the rows
S1 adds are at the foot of this file** ("Rows for the queue") for whoever merges the branches.

## What S1 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has five entries for it, newest first: the script ABI 14.5; a layer reads this tick's contact
events; a trigger reports a kinematic body (the pair rule); a contact says where, how hard and how fast, a trigger's Exit says
it was a trigger, and the tracker keeps the speed a braked pair was closing at; and collision layers can be named and two entities
told to pass through each other. In short:

- **A static trigger reports a kinematic body, and a kinematic trigger reports a static wall** (`Proxy::hasBody`, the broadphase's
  rule). Not admitted: a kinematic body against static solid geometry, two kinematic solids, two statics with a trigger, a static
  trigger against terrain. It adds entries to the contact lists and moves no body (a trigger pair leaves the pair loop before
  anything is written).
- **`Contact` and `ContactTracker::Event` carry `point`, `impulse`, `approachSpeed`**; `PhysicsSystem::Update` takes a fourth
  argument, the list of pairs about to touch; the tracker merges a pair's substeps and remembers how fast a pair the solver
  braked was closing, for up to `kApproachMemoryTicks` = 32 silent ticks (the card drafted one tick, which fails its own sweep).
- **A trigger's Exit event says `isTrigger == true`** (it said false).
- **The tracker, the contact fold and the debug view's copy stand above the layers in the tick**: a layer's `FixedUpdate` reads
  THIS tick's events. This is the one change that moves a number you will see: the `trk` column of the corpus trace.
- **Layer names** (`Physics.LayerNames` in a scene, written only when a name is not empty) and **per-pair exceptions**
  (`PhysicsSystem::IgnoreCollision`, run-time state in the context, in the hash only while a pair has both handles valid).
- **Script ABI 14.5**: `raycastEx`, `isGroundedEx`, `layerMask`, `ignoreCollision` on the physics block, `contactAtEx` on the
  world block, appended; the old slots are what they were.
- The Inspector labels the collision layer boxes with names and has a "Collision Layer Names" group under World Physics. **No gate
  drives it: S5 below is yours, and an agent never marks it verified.**

## What moved, and what must not have

Measured in the cloud (GCC 13.3, Release, `SUPERSONIC_WERROR=ON`, lavapipe under Xvfb), against records taken BEFORE the first edit:

| Value | Before | After | Meant to move? |
|---|---|---|---|
| `physics_bench` `stacks`, `queries`, `chains` | `d4249878ec95c880`, `cbcced82187a528c`, `1742f35dae6322aa` | the same | no |
| `physics_bench` `queries` under Clang 18.1.3 (cloud, not GCC) | `8e644dd8cb1f3060` on a Clang build of `22db242` (the card's first commit, the engine code unedited) | the same | no: a difference between the two compilers that was there before S1; the other three scenes' checksums are the same under both compilers |
| `physics_bench` `triggers` (the new fourth scene), the checksum | `3c82297a7731e98e` (recorded on the unmodified solver by the commit that adds the scene) | the same | no |
| `physics_bench` `triggers`, trigger contacts over the 600 timed steps | 0 | 14000 | **yes**: the one number meant to move |
| the corpus's `trk` column (T rows), 29 lines against the old binary's traces | | 382 of 4808 T rows differ, on 23 lines; every one is the old trace's NEXT tick | **yes**: the tracker moved above the layers |
| every other corpus column, every recording, every exit status, the eleven replay pins, `kCanonical`, both trails, the hash of `buildScene` (`1412746410774041804`) | | the same | no |

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| `physics_bench` on MSVC, Release, at commit `22db242` (the bench's fourth scene on the UNMODIFIED solver) | four checksums of its own; **write them down** | not a cross-platform golden |
| `physics_bench` on MSVC at the tip | the same four checksums; `trigger contacts` 14000 | the new pairs are trigger pairs, which write nothing |
| ctest, MSVC, Debug and Release | every entry passes, `test_hotreload` as the machine decides | no platform-conditional code |
| the suites S1 touches, last line (GCC; the cloud's numbers, which MSVC must equal) | `test_physics` 1054, `test_contacts` 225, `test_scripts` 125, `test_scriptabi` 507, `test_serialize` 877, `test_determinism` 364, `test_scenemanager` 75, `test_undo` 205, `test_simdriver` 1832 (with the plugin beside the binary: 1818 without it, and exit 77) | |
| `kCanonical`, both recorded trails, the id-seeded constant, the eleven replay pins | unchanged | nothing S1 adds is folded at the defaults |
| `testDefaultExitOrderIsUnchanged` (`test_contacts`) on MSVC | passes | it builds a reference `unordered_set` the way the tracker does and reads the order of THIS library |
| `testApproachSpeedSurvivesTheBrakingStep` (`test_physics`) on MSVC | passes: the Enter's approach speed within 5 percent of `sqrt(2 g h)` at 12 landing phases for a restitution-0 ball, and the plain first-overlap speed below a quarter of it at some phase | the physics is bit for bit the same |
| the corpus on the laptop, old tree `83acb1e` against the tip | only the `trk` column of T rows differs, and each differing row is the old run's next tick | see "What moved" |

## The checklist

### S1: The records on the commit before the pair rule, MSVC

Check out `22db242` (it adds only the bench's fourth scene), configure with the benchmarks on and build `physics_bench` and
`test_determinism`:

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
them down**.

### S2: The same at the tip

Build the same two targets at the tip in `build-tip`, run them, compare line for line with S1's file. **Expect the four checksums
equal to S1's and `trigger contacts 14000`.** A difference in a checksum is a defect of S1 (a trigger pair that wrote something),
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

Expect zero warnings and every entry passing. Compare the last line of each suite named in the expectations table with the cloud's. A
number of checks that differs is a finding (a case that did not run, or a platform branch).

### S4: The pinned replays and the corpus, MSVC and across the CPUs

1. `pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints ...` for `MainScene`, `TimeStutter`, `RandomWalk` and `SignalDemo`
   with the pins in `tools/check.sh`: unchanged, the corrupted checkpoints caught. (Written, not run, in the cloud.)
2. **Across the CPUs**, in the same round as the other cards': record `MainScene` on one laptop and replay it on the other, and back.
3. **The corpus against the old binary**, the way the HU17 handoff's step 14 builds it (`83acb1e`, `record`, then `compare` with the
   tip): **expect it DIFFERENT, in the `trk` column only.** Then run the two scripts of
   [2026-12-06-s1-local-handoff-scripts/](2026-12-06-s1-local-handoff-scripts/): `columndiff.py <old set> <new set>` (expect, for each line,
   `T rows differing by column: trk N` or `identical`, no `OTHER non-T rows differing`, no `recording.replay differs` or
   `exit differs`; the cloud's per-line numbers are in the card) and `shiftcheck.py <old set> <new set>` (expect `TOTAL: 4808 equal, 0 not`:
   the number of adjacent rows is the cloud's, so on another machine expect `0 not` and an equal count). **Any other column that differs is a defect, with its first line.**

### S5: The Inspector, with eyes (and the screenshot rule)

An agent runs it and says what it saw in words; the owner accepts. On BOTH laptops, `--screenshot-ui` once each:

1. World Physics (the Inspector with nothing selected): the closed "Collision Layer Names" group. Open it, type `Default` into layer 0
   and `Player` into layer 1, and look: eight fields, then a ninth appears when layer 8 gets a name; an empty field is a layer with no
   name; the title counts the named ones.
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
| S1.03 | Every suite, MSVC, Debug and Release; the nine suites' last lines | both | agent | the table above |
| S1.04 | The four replay pins and the cross-CPU replay | both | agent | unchanged |
| S1.05 | The corpus against `83acb1e`: `columndiff.py` and `shiftcheck.py` | both | agent | `trk` only; `0 not` |
| S1.06 | The Inspector: layer names, the colliders' rows, one undo step | both | eyes | looks right |
| S1.07 | A kinematic body in a static trigger in the editor | both | eyes | counted, nothing moves |
| S1.08 | Both games' suites against the tip | PC | agent | no suite moves; MP spike row above 0 |

## Outcome

(empty: the agent that runs this fills it in, on a branch)

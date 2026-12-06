# Local verification handoff: physics project settings (S32), 5 December 2026

**Read this first if you are the agent asked to verify S32 on the owner's PC and laptops.**
It says what S32 changed, what the cloud session has and has not checked, and what to run, in order, with the result
each step should give written down *before* the run. It is the same kind of document as
[2026-11-28-s7-local-handoff.md](2026-11-28-s7-local-handoff.md) and
[2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md); their Rules and recipes apply unchanged and are not
repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing
you can find; run each executable once (Smart App Control); absolute paths for screenshots; record each machine's OS, CPU,
GPU, driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S32](2026-11-27-plan/cards/S32.md) of the [detailed plan](2026-11-27-detailed-plan.md): the solver's
tuning numbers (iteration counts, slop and correction, rest speed, bounce burial, the sleep numbers, the wake distance, the
material of a collider with no body and no material, and the rate of the solver inside a game tick) stop being file-static
constants and become fields of `PhysicsSettings::solver`, with defaults that are the old constants. It is **additive and
meant to move nothing at the defaults**: the proof is a set of records taken on the unmodified tree before the first edit,
and the first job here is to take the same records on each machine.

**The code to verify** is the tip of branch `wave1/a` at which this file exists (the commits are listed in the card's "As
built" and "Review and fix pass"). Nothing has been pushed.

## What S32 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has one entry for it ("The solver's tuning numbers are settings (S32) ..."). In short:

- `PhysicsSettings::solver` is thirteen numbers: `velocityIterations` 8, `jointIterations` 4, `slop` 0.005, `correction` 0.8,
  `restVelocity` 0.1, `bounceBurial` 0.15, `sleepLinearVelocity` 0.05, `sleepAngularVelocity` 0.05, `sleepTime` 0.5,
  `sleepWakeDistance` 1e-4, `defaultFriction` 0.4, `defaultRestitution` 0.3, `stepHz` 60. The solver reads a sanitised copy
  once a step; a scene file carries a key for a value only when it is not the default; the state hash folds the block only
  then; `SimulationDriver::Simulate` applies `stepHz` (rounded to whole steps) for the app and the headless host both, read EVERY TICK right before the solver
  (not once a frame: a rate written from a layer inside tick k steps tick k+1 whatever the frame holds).
- The Inspector has a **Solver** group under World Physics, closed by default. **No gate drives it, and no automated check
  looks at it beyond the unit tests of its pure pieces: S5 is yours and an agent never marks it verified.**
- At the defaults nothing moves: not a hash, a replay checkpoint, a picture, a count, a scene file's text.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe 25.2.8 under Xvfb; Clang 18.1.3 for a build of every target at the tip (354 steps, no warning). The cloud's numbers, from the evidence folder `/home/user/w1-evidence/S32/` (outside git), are in the card's "As built (5 December 2026)" and "Review and fix pass";
the ones to compare a different compiler or machine against:

- `physics_bench` (Release, GCC): `stacks d4249878ec95c880`, `queries cbcced82187a528c`, `chains 1742f35dae6322aa`, before the change (a scratch
  worktree of `c877307`) and after.
- Last line of each suite S32 touches, at the tip (GCC; at `c877307`, in brackets): `test_physics` 813 checks (390), `test_serialize` 846 (687),
  `test_determinism` 321 (242), `test_scenemanager` 57 (45), `test_undo` 186 (163), `test_simdriver` 1822 with the plugin beside the binary (1788); unchanged:
  `test_launchoptions` 6527, `test_replay` 1469, `test_debugdraw` 343, `test_speed` 466. (The counts of the first sitting were 797, 818, 317, 55, 179 and 1808: the review
  pass added checks, see the card's "Review and fix pass". Clang 18.1.3 makes the same six counts.)
- All 79 ctest entries pass on GCC (`test_hotreload` Skipped: the cloud box is root). `tools/verify-headless-link.sh` (inside `tools/check.sh headless`) used to fail by itself under load
  (a `printf | grep -q` under `pipefail`: six copies run at once failed all six); it passes twelve of twelve since the review fixed it, and if it fails on a Linux machine it is a finding (on Windows the link check says NOT CHECKED). `test_scriptabi`'s one wall-clock case (the growth of a hierarchy walk,
  threshold 9) failed in 3 of 8 runs at a load average of 10 to 14 and passes alone: if it fails on a laptop under load, run it alone.
- `tools/check.sh replay` (eleven pins), `headless`, `corpus` (with the old binary's traces as the base), `frames`, `docs` pass; the speed scenes' counts equal
  `tools/speed/counts.json`; `tools/fixtures.py diff` of the old and the new engine: 11 of 11 identical.
- The default hash of `buildScene` with a default `PhysicsSettings` is `1412746410774041804`, and the hash with all thirteen solver fields moved is
  `6751758342330531339` (the second reproduced by an independent FNV-1a in Python over the documented layout). Neither reads a simulated float. With a switch on and the
  DEFAULT solver the hashes are what they were at `c877307` (measured there by a probe against that tree's own library): `StableContactOrder` alone
  `3862434114686834775`, `SortedContactExits` alone `3862435214198462986`, both `3862436313710091197`; with slop 0.006 on top of each (the solver folded AFTER the switches,
  by an independent FNV-1a started from those three): `432635006967452367`, `7687336679525475588`, `15273173620154279441`. `test_determinism` pins all six.
- **What the pre-change record cannot see.** The records taken before the first edit (the bench's three checksums, `kCanonical`, both trails) do not move if the DEFAULT of
  `sleepWakeDistance` is mistyped by 10 per cent (the review raised it to 1.1e-4 and every one of them stood), and the bench alone also misses `defaultFriction`,
  `defaultRestitution` and `sleepAngularVelocity` at +10 per cent (`kCanonical` and the trails catch those three). Nothing is wrong today: the default is bit-equal to the
  deleted `1e-4f`. That default is held by `testDefaultSolverSettingsAreTheConstantsTheEngineAlwaysHad` (the literal) and, since the review, by what it does
  (`testSleepSettings`: a sleeper moved by 0.9e-4 stays asleep and one moved by 1.1e-4 wakes, on each axis). If a laptop's `test_physics` fails there, that is a defect of
  the wake distance's use or default, not a number to widen.
- The Inspector, once, through `--screenshot-ui` on lavapipe with the group forced open in a scratch build (so an agent, and no person, has seen it): ten rows
  (two counts, eight floats) and a Reset beside each, `Solver (3 changed)` over a group with three marked rows, `Advanced (1 changed)`, and the rate line with
  its "asked for" clause; nothing asserted. The pictures are in the evidence folder, not in git.

Not run in the cloud, and so your list: anything under MSVC; a second CPU; a real GPU; the Inspector driven by a person;
PowerShell (`tools/verify-replay.ps1`); both games' own suites (no game repository is in the cloud's container, and the games
are read-only data); `tools/check.sh asan` (the orchestrator runs it once per integration).

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| `physics_bench` on MSVC, Release, on the **parent commit** of the first S32 commit | its own three checksums | taken FIRST, before building S32: the checksums are not a cross-platform golden |
| `physics_bench` on MSVC, Release, at the tip | the same three checksums | S32 changes no arithmetic at the defaults; the build uses `/fp:precise` and no contraction, and a float read at run time is the float folded at compile time |
| `physics_bench` on GCC 13.3 | `stacks d4249878ec95c880`, `queries cbcced82187a528c`, `chains 1742f35dae6322aa` before and after | measured in the cloud before the first edit and after the last |
| ctest, MSVC, Debug and Release | every entry passes; `test_hotreload` as the machine decides | no platform-conditional code in the new cases |
| `test_determinism` on MSVC | `kCanonical`, both recorded trails and the id-seeded constant unchanged | the new cases add checks, the pins are not edited |
| the pinned replays (`MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo`) | their pinned checkpoints, unchanged | the hash folds nothing at the defaults |
| a replay recorded with `--record` under a scene whose Physics block has `"StepHz": 120`, replayed against the same scene with the key removed | `Replay diverged at tick 0` | the hash folds the block when it is not the default |
| a recording made by the windowed engine under a scene whose Physics block has `"StepHz": 120`, replayed by `SupersonicHeadless` (S4, item 5) | `Replay reproduced 120 of 120` and exit 0, and the corrupted-checkpoint control fails at its tick | the step is applied in the shared tick, so both programs make two 1/120 steps a tick |

## The checklist

### S1: The records on the parent commit, MSVC (before anything of S32 is built)

Check out the commit before S32's first one (`git log --oneline` shows it: the tip of HU17, `c877307`), configure with the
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

Expect three lines `stacks`, `queries`, `chains`, each with a `checksum`; **write them down**; and `test_determinism` passing with its `kCanonical`
and trails as they stand. (If the three checksums on MSVC are not GCC's, that is not a finding: they are not a cross-platform golden. If `test_determinism`
fails on the parent commit on this machine, that is a pre-existing finding about the machine and the rest of this checklist compares against it.)

### S2: The same at the tip

Check out the S32 tip, build the same two targets in `build-tip` (benchmarks on), run them, and compare line for line with S1's file.
**Expect the three checksums equal to S1's.** A difference is a defect of S32 (a float read at run time instead of folded at compile time that
the MSVC build treats differently, or a mixed-precision expression nobody noticed), never a number to re-pin: report the first scene that differs
and stop.

### S3: Every suite, MSVC

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Expect zero warnings. The suites S32 touches: `test_physics`, `test_serialize`, `test_determinism`, `test_scenemanager`, `test_undo`, `test_simdriver`;
compare each one's last line with the cloud's (in the card). `test_physics` compares thresholds, not bits, in the cases that look at how a body
settles: a case that fails there on MSVC by a hair is a finding to report with the number (do not widen it).

### S4: The pinned replays and the control, MSVC and across the CPUs

1. `pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"` on
   `MainScene`: 180 of 180, the corrupted checkpoint caught. (The script was written, not run, in the cloud; if it errors, that is a finding about the script.)
2. The same for `TimeStutter`, `RandomWalk` and `SignalDemo` with the pins in `tools/check.sh` (`PIN_TIMESTUTTER`, `PIN_RANDOMWALK`, `PIN_SIGNALDEMO`),
   with `GameScripts.dll` beside the executable.
3. **Across the CPUs**, in the same round as the other cards': record `MainScene` on one laptop and replay it on the other, and back.
4. **The control, once:** author a scene with a non-default setting and show the hash sees it. From the repository root:

```
# Git Bash
./build/Release/SupersonicEngine.exe --hidden --frames 120 --fixed-step --scene assets/scenes/MainScene.scene --record plain.replay
sed 's/"GroundPlaneY": 0 }/"GroundPlaneY": 0, "StepHz": 120 }/' assets/scenes/MainScene.scene > MainScene120.scene
./build/Release/SupersonicEngine.exe --hidden --frames 120 --fixed-step --scene MainScene120.scene --replay plain.replay
```
Expect (if `MainScene.scene` has a Physics line that ends in `"GroundPlaneY": 0 }`; open the file and adjust the pattern if it does not) `Replay diverged at tick 0` and a non-zero exit:
the scene differs from the one recorded, in a setting the hash folds. Then record under `MainScene120.scene` and replay under the same: reproduced.
5. **The two programs, once, with a non-default step** (replaces the loose line "the same scene run `--headless` and windowed", which no step produced: the windowed engine prints no `hash=`; its recording's checkpoints are what carry it). Record
   with the windowed engine under `MainScene120.scene`, replay with the program that has no window:

```
# Git Bash
./build/Release/SupersonicEngine.exe --hidden --frames 120 --fixed-step --scene MainScene120.scene --record rec120.replay
./build/Release/SupersonicHeadless.exe --scene MainScene120.scene --replay rec120.replay
```
```
# PowerShell
.\build\Release\SupersonicEngine.exe --hidden --frames 120 --fixed-step --scene MainScene120.scene --record rec120.replay
.\build\Release\SupersonicHeadless.exe --scene MainScene120.scene --replay rec120.replay
```
   Expect `Replay reproduced 120 of 120 recorded tick(s)` on the second command and exit 0 (a `[Headless] ... result=ok` line). Then the same with `StepHz` removed from the scene given to the second command: `Replay diverged at tick 0`
   and exit 1. (`tools/check.sh headless` and `corpus` run the same crossing for the pinned scenes on Linux; this one puts a non-default step through it.)

### S5: The Inspector, by eye (a person; an agent never marks this verified)

On each laptop, once, from the repository root, open the editor with `assets/scenes/MainScene.scene` and select nothing, so that World Physics shows. Expect, and look at each:

- A **Solver** line below the ground plane's text, **closed**. Open it.
- A grey line `Game tick 60.0 Hz. Solver: 1 step a tick, 60.0 Hz.`, then ten rows (two integers as drags, eight floats), each with a space in front of its label for a mark, and a **Reset** button
  after it that is greyed while the row is at its default. Hover a row: the tooltip says what it is, its unit and its default.
- Drag **Slop** to 0.05: the row gets an orange `*` in front of it, its Reset lights, the group's title reads `Solver (1 changed)`. Press Reset: all of that goes.
- Open **Advanced**: bounce burial, wake distance and step rate. Set **Step Rate** to 90: the grey line reads `... 2 steps a tick, 120.0 Hz (asked for 90.0 Hz: the tick is shared out in whole steps).`
  and the title of the Advanced fold says `(1 changed)`.
- Type a value by Ctrl+click (a velocity iteration count of 500, a slop of -1): the drag clamps it to the row's range, it does not stay out of range.
- **Play**, change Slop while playing, **Stop**: the value is back to what the scene had (live tuning is discarded). Then, with no Play: change a value, press **Ctrl+Z**: one step undoes it and **Ctrl+Y** redoes
  it; save the scene (**Ctrl+S**), reopen it: the value is there; look at the saved `.scene`: the Physics line carries exactly the keys that are not defaults (and a scene with none is the line it always was).
- **Reset all solver settings** puts every row back.
- Layout: nothing overlaps at 100 per cent and at the laptop's display scaling; the unit and default are readable in the tooltip; the mark column does not shift the rows when it appears.
- **The two grey notes wrap.** The rate line under the group's title and the footnote under "Reset all solver settings" are wrapped text (the review of S32 found the footnote clipped at the panel's edge: it ended at "A changed numbe" in a
  1900-pixel window). Drag the Inspector narrower and then wider: both lines re-flow onto more lines and back, and no line is cut off at the panel's edge. (The two older grey lines of World Physics, gravity's and the ground plane's, are the
  panel's and were not changed: if one of them clips when the panel is narrow, that is not a finding about S32.)

Take one `--screenshot-ui` of it on each laptop (the group is closed at launch: open it, close the editor so `imgui.ini` is written, then run
`SupersonicEngine.exe --frames 120 --screenshot-ui C:\absolute\path\solver.png`; ImGui does not persist a tree node's open state, so if the group is
closed in the picture, say so and describe what you saw live instead). No layout difference is expected between the laptops.

### S6: Both games, own suites

Run each game's suites at its own pin, then with the new engine, and compare outputs: Penumbra `test_pn_all`, Magic Portals `test_mp` (the 128 routes, `test_mp_routes`, `test_mp_timebase`,
`test_mp_contact_order`, `test_mp_wake`, `test_mp_hinge`, `test_mp_demolish`). Expect the same verdicts and counts: neither sets a solver field, and Magic Portals assigns a whole
`PhysicsSettings` every tick (`game/sim/Game.cpp:229-240`), which sets the block to its defaults. If one moves, find which setting it reads (none should).

## Owner decisions the cloud took at the card's defaults

Q1: `stepHz` is a scene setting, default 60, under the Advanced fold. Q2: the frame-loop limits stay constants. Q3: bounce burial and the wake distance are settings, under Advanced.
Q4: a value read from a scene file that is out of range is clamped and logged once per load; a value set from code is clamped silently. Q5: scene-wide only. Q6: the game tick is shown, read-only,
and not editable. The plan's standing decisions (one solver, the platformer path first) were in use and nothing here depends on them.

## Rows for the integrator's local-testing queue

The queue the integrator keeps (the "local testing queue" of 5 December, on the integration branch, which this branch does not carry) says in its Section 8 that each landed Wave 1 card appends its rows
as W1.xx with the same six columns. This card could not edit it from here, so the rows are below, ready to paste (numbered W1.xx by the integrator; the Source is this file's step). Two groups of existing
rows are tied to `c877307` and are stale at the S32 tip, and the integrator should re-read them: the MSVC `test_determinism` row (5.58) expects 242 checks, and the S32 tip makes 321; and the two E0.3
rows that take `physics_bench` and `kCanonical` (2.11 and 2.03) are the same measurements as S1 and S2 below, so one run of each can serve both if it is taken at the S32 tip as well as at `c877307`.

| Done | Where | Who | What | Expect | Source |
|---|---|---|---|---|---|
| [ ] | MSVC machine | agent | W1.xx S32 S1: at `c877307` (the parent of S32's first commit) build `physics_bench` (benchmarks on) and `test_determinism`, Release, and run both | Three lines `stacks`, `queries`, `chains` with a checksum each, written down; `test_determinism` passes with `kCanonical` 9336017844395371136 and both trails. MSVC's checksums are not GCC's (`d4249878ec95c880`, `cbcced82187a528c`, `1742f35dae6322aa`) and need not be | S32 S1 |
| [ ] | MSVC machine | agent | W1.xx S32 S2: the same two targets at the S32 tip | The three checksums equal S1's, line for line. A difference is a defect of S32, never a number to re-pin | S32 S2 |
| [ ] | MSVC machine | agent | W1.xx S32 S3: every suite at the S32 tip, Debug and Release, `-DSUPERSONIC_WERROR=ON`, then `ctest` in both | Zero warnings; every entry passes (`test_hotreload` as the machine decides); `test_physics` 813, `test_serialize` 846, `test_determinism` 321, `test_scenemanager` 57, `test_undo` 186, `test_simdriver` 1822 checks (with `GameScripts` beside it) | S32 S3 |
| [ ] | MSVC machine | agent | W1.xx S32 S4.1 to S4.3: the four pinned replays and their controls through `tools/verify-replay.ps1`, then MainScene recorded on one laptop and replayed on the other, both ways | The pinned checkpoints unchanged; 180 of 180 reproduced; the corrupted checkpoint caught; across the CPUs the same hashes | S32 S4 |
| [ ] | one laptop | agent | W1.xx S32 S4.4: record MainScene, then replay it against the same scene with `"StepHz": 120` added | `Replay diverged at tick 0` and a non-zero exit; recording under the 120 scene and replaying under it reproduces | S32 S4 |
| [ ] | one laptop | agent | W1.xx S32 S4.5: record MainScene120 with the windowed engine, replay it with `SupersonicHeadless` | `Replay reproduced 120 of 120 recorded tick(s)`, exit 0; with `StepHz` removed from the scene given to the second command, `Replay diverged at tick 0`, exit 1 | S32 S4 |
| [ ] | both laptops | agent, eyes once | W1.xx S32 S5: the Inspector's Solver group by eye (the closed group, ten rows and their Reset, the orange mark, the title's count, the Advanced fold, the rate line, Play/Stop, undo, save and reopen, the two grey notes wrapping when the panel is narrow) and one `--screenshot-ui` | Each bullet of S5 as written there. An agent never marks this verified | S32 S5 |
| [ ] | the PC or a laptop | agent | W1.xx S32 S6: both games' own suites, at their pin and with the S32 engine (Penumbra `test_pn_all`, Magic Portals `test_mp` and its route suites) | The same verdicts and counts: neither game sets a solver field, and Magic Portals assigns a whole `PhysicsSettings` every tick, which sets the block to its defaults | S32 S6 |

## How to report

Append to the Outcome below, on `local-verification-s32`, passed, failed or not run with exact numbers, surprises first.

## Outcome

(empty: to be appended by the local agent)

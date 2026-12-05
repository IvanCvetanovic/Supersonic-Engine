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
built"). Nothing has been pushed.

## What S32 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has one entry for it ("The solver's tuning numbers are settings (S32) ..."). In short:

- `PhysicsSettings::solver` is thirteen numbers: `velocityIterations` 8, `jointIterations` 4, `slop` 0.005, `correction` 0.8,
  `restVelocity` 0.1, `bounceBurial` 0.15, `sleepLinearVelocity` 0.05, `sleepAngularVelocity` 0.05, `sleepTime` 0.5,
  `sleepWakeDistance` 1e-4, `defaultFriction` 0.4, `defaultRestitution` 0.3, `stepHz` 60. The solver reads a sanitised copy
  once a step; a scene file carries a key for a value only when it is not the default; the state hash folds the block only
  then; `SimulationDriver::Simulate` applies `stepHz` (rounded to whole steps) for the app and the headless host both.
- The Inspector has a **Solver** group under World Physics, closed by default. **No gate drives it, and no automated check
  looks at it beyond the unit tests of its pure pieces: T5 is yours and an agent never marks it verified.**
- At the defaults nothing moves: not a hash, a replay checkpoint, a picture, a count, a scene file's text.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe 25.2.8 under Xvfb; Clang 18.1.3 for the build of what
changed. The cloud's numbers, from the evidence folder `/home/user/w1-evidence/S32/` (outside git), are in the card's "As built (5 December 2026)";
the ones to compare a different compiler or machine against:

- `physics_bench` (Release, GCC): `stacks d4249878ec95c880`, `queries cbcced82187a528c`, `chains 1742f35dae6322aa`, before the change (a scratch
  worktree of `c877307`) and after.
- Last line of each suite S32 touches, at the tip (GCC and Clang agree; at `c877307`, in brackets): `test_physics` 797 checks (390), `test_serialize` 818 (687),
  `test_determinism` 317 (242), `test_scenemanager` 55 (45), `test_undo` 179 (163), `test_simdriver` 1808 with the plugin beside the binary (1788); unchanged:
  `test_launchoptions` 6527, `test_replay` 1469, `test_debugdraw` 343, `test_speed` 466.
- All 79 ctest entries pass on GCC (`test_hotreload` Skipped: the cloud box is root). `test_scriptabi`'s one wall-clock case (the growth of a hierarchy walk,
  threshold 9) failed in 3 of 8 runs at a load average of 10 to 14 and passes alone: if it fails on a laptop under load, run it alone.
- `tools/check.sh replay` (eleven pins), `headless`, `corpus` (with the old binary's traces as the base), `frames`, `docs` pass; the speed scenes' counts equal
  `tools/speed/counts.json`; `tools/fixtures.py diff` of the old and the new engine: 11 of 11 identical.
- The default hash of `buildScene` with a default `PhysicsSettings` is `1412746410774041804`, and the hash with all thirteen solver fields moved is
  `6751758342330531339` (the second reproduced by an independent FNV-1a in Python over the documented layout). Neither reads a simulated float.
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
| the same scene run `--headless` and windowed | the same `hash=` | the step is applied in the shared tick |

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

## How to report

Append to the Outcome below, on `local-verification-s32`, passed, failed or not run with exact numbers, surprises first.

## Outcome

(empty: to be appended by the local agent)

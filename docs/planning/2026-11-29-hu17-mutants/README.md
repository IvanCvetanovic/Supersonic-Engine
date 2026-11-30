# HU17 mutants

Each `.patch` here is one deliberate bug, made as a source edit of the HU17 commit named in its file name's stage
(`c1-` patches apply to the commit that moves the recording session, "HU17 C1: RecordingSession"), so that the owner can
replay what the card's "As built (running)" says caught it (or did not). A gate that cannot fail proves nothing, and a
mutant that no gate catches is a finding.

`c1-` patches apply to the commit "HU17 C1: RecordingSession" and `c2-` patches to the commit "HU17 C2: FrameTiming" (the one that
moves the frame delta; `git log --oneline --grep 'HU17 C2: FrameTiming'`).
`c3-` patches apply to the commit "HU17 C3: SimulationDriver::Simulate" (the one that moves the tick;
`git log --oneline --grep 'HU17 C3: SimulationDriver::Simulate'`). They edit `src/` only, so they apply unchanged to the commit after it as well,
and the results of the table of the thirty-six below are those of `tests/test_simdriver.cpp` as that second commit leaves it (625 checks, 0 failures
unmutated); the section after it ("C3's review and its fix pass", `c3-X53` to `c3-X75`) is run against the fix pass's file (685 checks).
`c5-` patches apply to the commit "HU17 C5: the constructor's startup is shared code" (the one that moves the startup; `git log --oneline --grep 'HU17 C5: the constructor'`; see the section on C5 below).
`c6-` patches apply to the commit "HU17 C6 (3 of 4)" and the one after it (see the section on C6 below).

Replay one in a scratch worktree, never in the working tree:

```bash
git worktree add --detach /tmp/hu17-mut-c1 <the C1 commit>
cd /tmp/hu17-mut-c1
git apply /path/to/docs/planning/2026-11-29-hu17-mutants/c1-M29-no-inloop-compare.patch
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON
cmake --build build --parallel 4 --target SupersonicEngine GameScripts test_replay test_simdriver sim_trace_host replay_stall_host
./build/tests/test_replay                  # the unit catchers
bash tools/verify-sim-corpus.sh compare --base <the base set> --host build/tests/sim_trace_host --once   # K lines
bash tools/verify-replay.sh --exe build/SupersonicEngine --expect-checkpoints <MainScene's four>          # the scripts
git worktree remove --force /tmp/hu17-mut-c1
```

| Patch | The bug | Card id |
|---|---|---|
| `c1-M29-no-inloop-compare.patch` | `RecordingSession::Step` never compares a checkpoint (the in-loop compare is `false &&`) | M29 |
| `c1-M30-no-first-guard.patch` | the first-divergence guard is dropped: every divergence replaces the first | M30 |
| `c1-X1-no-final-compare.patch` | `Finish` never compares the final checkpoint at the clock's tick | this stage's own |
| `c1-X2-stall-tick-dropped.patch` | `NoteStalled` sets the flag and not the tick | this stage's own |
| `c1-X3-app-stalled-reads-diverged.patch` | `SupersonicApp::ReplayStalled()` forwards `Diverged()` | this stage's own |
| `c1-X4-verdict-to-cerr.patch` | the app hands `Finish` `std::cerr`, so the verdict lines leave stdout | this stage's own |
| `c1-X5-seed-keyed-on-tick-zero.patch` | the seed is captured on every tick 0, not on the first tick recorded | this stage's own |
| `c1-X6-step-not-pinned.patch` | a replay does not pin the file's step on the clock | this stage's own |
| `c1-X7-paths-swapped.patch` | the app hands `SetUp` the record path as the replay path and the reverse | this stage's own |
| `c1-X8-no-replayed-click-latch.patch` | a replay never hands the recorded clicks to the tick (`BeginReplayedTickClicks` removed) | the review's fix pass |
| `c1-X9-no-replayed-viewport.patch` | a replay never installs the recorded viewport, nor erases the standing one (`BeginReplayedTickViewport` removed) | the review's fix pass |
| `c1-X10-no-click-capture.patch` | a recording never captures the tick's clicks (`captured.clicked = ...` removed) | the review's fix pass |
| `c1-X11-no-viewport-capture.patch` | a recording never captures the frame's viewport (`CaptureViewportInto` removed) | the review's fix pass |
| `c1-X12-final-checkpoint-always-written.patch` | `Finish` writes a final checkpoint even where the tick already has one (the `CheckpointAt(finalTick) == nullptr` guard is `true`) | the review's fix pass |
| `c1-X13-final-checkpoint-at-recorded-count.patch` | the recording's final checkpoint is at the number of ticks recorded, not at the clock's tick | the review's fix pass |
| `c1-X14-zero-step-recorded.patch` | a clock whose step is 0 is recorded as 0 (the `> 0.0f` of the fallback is dropped) | the review's fix pass |
| `c1-X15-no-scene-warning.patch` | a replay recorded against another scene says nothing | the review's fix pass |
| `c1-X16-scene-warning-always.patch` | the scene warning is said for the scene it was recorded against, and for a file that names none | the review's fix pass |
| `c1-X17-equivalent-no-fallback.patch` | the default-tick fallback is removed altogether (an EQUIVALENT mutant: `InputRecording::fixedDelta` defaults to the same 1/60, so no gate can tell, and none does; the zero-step case holds the 1/60 literal) | the review's fix pass |

What caught each of X8 to X16 (`test_replay`, GCC 13.3 Release; the stage's suite had 1211 checks and failed none of them, the fix pass's has 1320 (1319 when the mutants were run, before the replay half of the UI case also ran `Finish`)): X8 12 checks and X9 19 checks of `testASessionCarriesTheClicksAndTheViewportOfATick` (replay half), X10 5 and X11 9 of the same case (recording half, and the file's `click` and `view` lines), X12 one check of `testARecordingSessionStepsAndStopsWhereTheAppDid` (one checkpoint at tick 0), X13 that one and the seed case's final checkpoint at tick 3, X14 two checks of the zero-step clock, X15 and X16 one check each of `testAReplayRecordedAgainstAnotherSceneWarnsAndStillReplays`.

## C2: the frame delta (`c2-` patches)

Run on the commit that moves the arithmetic into `ComputeFrameDelta` (a scratch worktree at `/tmp/hu17-mut-c2`, removed; one edit at
a time, `test_simdriver` and `sim_trace_host` rebuilt, `test_simdriver` run from the worktree's root, and, for the ten that touch `Run`
or a fixed-step run, `tools/verify-sim-corpus.sh compare --once` against the old binary's base). R is a mutant in `Run`'s wiring and D
one inside the function. `test_simdriver` is 163 checks unmutated.

| Patch | The bug | Card id | `test_simdriver` (failing checks) | corpus |
|---|---|---|---|---|
| `c2-M27-times-swapped.patch` | `ComputeFrameDelta(lastTime, currentTime, ...)` (R) | M27 | 1: the spelling of the call | identical (blind) |
| `c2-M28-no-lastTime-replace.patch` | `lastTime = currentTime;` dropped (R) | M28 | 2: the spelling, one replacement in `Run` | identical (blind) |
| `c2-X18-perf-sample-recomputes.patch` | the perf sample works `rawDelta` out again after `lastTime` was replaced, so it reads 0 (R) | this stage's own | 3: the spelling, no arithmetic left in `Run`, the order | identical (blind) |
| `c2-X19-limiter-reads-clamped.patch` | the limiter's work seconds read `deltaTime`, not `rawDelta` (R) | this stage's own | 2: the spelling, the order chain | identical (blind) |
| `c2-X20-clampedaway-as-zero.patch` | `clampedAway` handed on as 0 (R; the card's M23 at this stage) | M23's analogue | 2: the spelling, the answer read only for its three fields | identical (blind) |
| `c2-X21-delta-is-raw.patch` | the simulation is fed `rawDelta`, unclamped and with no step (R) | this stage's own | 1: the spelling | MOVED |
| `c2-X22-fixed-step-not-passed.patch` | the authored step is not handed to the function, so `--fixed-step` is free-running (R) | this stage's own | 1: the spelling | MOVED |
| `c2-X23-replace-before-call.patch` | `lastTime = currentTime;` before the call: every raw delta is 0 (R) | this stage's own | 1: the spelling (call followed by the replacement) | identical (blind) |
| `c2-X24-cast-before-subtract.patch` | the readings are cast to float first and subtracted as floats (D) | this stage's own | 12: `rawDelta` differs on 9442 of 10,000 frames, the hour-old clock, the stream's corners | not run |
| `c2-X25-clamp-excess-in-double.patch` | the excess is a difference of doubles, not a double of a float difference (D) | this stage's own | 1: `clampedAway` differs on 320 frames (the stream only; the corners are equal) | not run |
| `c2-X26-no-lower-clamp.patch` | the lower bound of the clamp is dropped (D) | this stage's own | 3: `deltaTime` on 111 frames, the backwards clock | not run |
| `c2-X27-excess-under-fixed-step.patch` | time is reported as clamped away under a fixed step too (D) | this stage's own | 5: `clampedAway` on 3462 frames and the fixed-step corners | MOVED |
| `c2-X28-rawdelta-is-clamped.patch` | `rawDelta` handed back is the clamped delta (D) | this stage's own | 8: `rawDelta` on 8452 frames and the corners | not run |
| `c2-X29-fixed-step-ignored.patch` | the fixed step is ignored (D) | this stage's own | 3: `deltaTime` on 6666 frames, the fixed-step corner | MOVED |
| `c2-X30-zero-step-is-fixed.patch` | a step of 0 counts as a fixed step: a free-running run is fed 0 (D) | this stage's own | 6 | not run |
| `c2-X31-clamp-value-moved.patch` | the clamp is 0.11 s (D) | this stage's own | 9: the constant's bits, `deltaTime` on 1940 frames, the source-text pin of the constant | not run |
| `c2-X32-nan-step-complement.patch` | the clamp's report is spelled `!(fixedDelta > 0)`, the complement of the step's test (D) | this stage's own | 2: the NaN corner, and only it | not run |
| `c2-X33-boundary-inclusive.patch` | `>=` for `>` at the clamp (D) | this stage's own | 0: EQUIVALENT (the excess is 0.0 at the boundary either way) | not run |

`c2-freerun-probe.sh` is not a mutant: a ONE-OFF, wall-clock dependent probe of the free-running branch through the real app (the
trace host without `--fixed-step`, stopped for half a second at frame 100). The card said no gate runs this branch, and that was
wrong: four launches of `tools/check.sh validation` take it and look at nothing it computes, so what no gate holds is its value. This shows what a person or a later card can see of it. On this box, GCC 13.3 Release, lavapipe under Xvfb, the unmodified
app (twice) and this build (four times) raised `droppedSeconds` by 0.461 to 0.480 s in frame 100, five ticks in it, a run total of
0.59 to 0.62 s; X20 gave a total of 0.052 s, M27 and X23 ran no tick at all, M28 dropped 2894 s, X21 raised it by 0.917 s in that
frame (1.157 s in all), and X18 (the perf sample) was probed and was not visible, as was to be expected. X19 (the limiter's work
seconds) was not probed and cannot differ in that run (they are read at one place, a dynamic-resolution controller, which a
`--frames` run of the trace host does not build), and X22 is the identity in a free-running run; the perf sample and the limiter
are held by the source-text case alone. Run it as `bash docs/planning/2026-11-29-hu17-mutants/c2-freerun-probe.sh
build/tests/sim_trace_host <tag> <out dir>` (the out dir may be relative to where you are). It needs `pkill`, `python3` and, with
no display on Linux, `xvfb-run`; it prints `NOT CHECKED` and exits 77 where one is missing or nothing could be stopped, and was
measured on Linux only.

## C3: the tick (`c3-*.patch`)

Thirty-six mutants of the moved tick and of what `Run` hands it and does with what it hands back: the card's M1 to M13 and M20 to M22 (M20 is
two: the byte latch and the click latch), eighteen of this stage's own (X34 to X51: the values `Run` hands in, the paused flag's clear, the
edit-mode and load clears, the sinks' feeds, the two dropped-second counters, the stall guard's two effects, alpha, the perf sample's place, the
step count) and X52, M18's shape inside the driver. "D" is inside `SimulationDriver.cpp`, "R" is `SupersonicApp.cpp`'s wiring.
Each was built in a scratch worktree of the move commit (a cold build once, then `cmake --build` of `test_simdriver`, `test_debugdraw`,
`test_replay`, `sim_trace_host` and `GameScripts` after each patch), and run through `test_simdriver` and `test_debugdraw` (the final files),
and through `tools/verify-sim-corpus.sh compare --once` against the unmodified app's traces: which cases fail, and which corpus lines move.

Replay one the same way as the others above, with `c3-` for `c1-`. The corpus column is from the first runs (the corpus does not read the test
files, so the later test edits do not change it).

| Patch | The bug | Card id | `test_simdriver`: failing checks, by case | The corpus |
|---|---|---|---|---|
| `c3-M1-sprites-after-layers.patch` | the sprite flipbooks run after the layers (D) | M1 | 2: the order case 1, the order-of-phases text case 1 | moved: K4 K5 K13 K17 |
| `c3-M2-tracker-above-layers.patch` | the contacts fold and the tracker update above the layers: S1's own edit (D) | M2 | 54: the equal-run worlds 51, the order case 2, the order-of-phases text case 1 | moved: K1 K2 K3 K4 K5 K8 K9 K10 K11a K11b K12 K13 K14 K15 K16a K17 K18a K18b K19a K19b K20 K21 K22 |
| `c3-M3-interp-end-before-scripts.patch` | `InterpolationSystem::EndTick` above the scripts (D) | M3 | 27: the equal-run worlds 23, the six pins 3, the order-of-phases text case 1 | moved: K11a K11b K11c K11d K12 K16a K16b |
| `c3-M4-input-end-dropped.patch` | `Input::EndReplayedTick` dropped: a replayed tick's input stands for `OnUpdate` (D) | M4 | 19: the equal-run worlds 13, the abandoned-tick case 4, the latch case 1, the order-of-phases text case 1 | identical |
| `c3-M5-events-end-above-commands.patch` | `EventQueue::EndTick` above `ApplyPendingCommands` (D) | M5 | 2: the order case 1, the order-of-phases text case 1 | moved: K7 |
| `c3-M6-events-end-dropped.patch` | `EventQueue::EndTick` dropped (D) | M6 | 60: the equal-run worlds 53, the order case 3, the abandoned-tick case 3, the order-of-phases text case 1 | moved: K1 K2 K3 K4 K5 K6 K7 K8 K9 K10 K11a K11b K11c K11d K12 K13 K14 K15 K16a K16b K17 K18a K18b K19a K19b K20 K21 K22 |
| `c3-M7-input-phase-below-pacer-begin.patch` | the recording session's step below the pacer's `BeginTick` (D) | M7 | 4: the abandoned-tick case 3, the order-of-phases text case 1 | moved: K4 |
| `c3-M8-interp-begin-below-input-phase.patch` | `InterpolationSystem::BeginTick` below the recording session's step (D) | M8 | 7: the equal-run worlds 5, the six pins 1, the order-of-phases text case 1 | moved: K11b K11d |
| `c3-M9-tick-length-read-per-tick.patch` | the layers are handed the clock's tick length read per tick, not the frame's (D) | M9 | 5: the equal-run worlds 3, the tick-length case 1, the order-of-phases text case 1 | moved: K14 |
| `c3-M10-contacts-clear-hoisted.patch` | the tick's contact list cleared once a frame, not once a tick (D) | M10 | 49: the equal-run worlds 46, the tracker case 1, the sinks case 1, the order-of-phases text case 1 | moved: K2 K3 K5 K10 K11a K12 K13 K22 |
| `c3-M11-load-break-dropped.patch` | the break after a tick asked for a scene load dropped (D) | M11 | 7: the equal-run worlds 2, the load-break case 2, the spelling case 2, the order-of-phases text case 1 | moved: K13 K22 |
| `c3-M12-held-not-passed-to-events-begin.patch` | `EventQueue::BeginTick` is not told the tick is held (D) | M12 | 3: the sinks case 2, the order-of-phases text case 1 | identical |
| `c3-M13-held-tick-keeps-step-contacts.patch` | a held tick does not clear the step contacts (D) | M13 | 2: the sinks case 2 | identical |
| `c3-M20a-begin-tick-input-dropped.patch` | `Input::BeginTickInput` dropped (D) | M20 | 9: the latch case 6, the equal-run worlds 1, the abandoned-tick case 1, the order-of-phases text case 1 | identical |
| `c3-M20b-begin-tick-clicks-dropped.patch` | `UIInput::BeginTickClicks` dropped (D) | M20 | 3: the latch case 2, the order-of-phases text case 1 | identical |
| `c3-M21-latches-below-step.patch` | the two latches below the recording session's step (D) | M21 | 6: the latch case 3, the equal-run worlds 1, the abandoned-tick case 1, the order-of-phases text case 1 | identical |
| `c3-M22-discard-skipped-while-paused.patch` | the input discard does not cover a paused game (R: in Run's discard bool) | M22 | 1: the spelling case 1 | identical |
| `c3-X34-nobodywatching-always-true.patch` | Run hands the stall guard `true` for "nobody is watching" (R) | this stage | 1: the spelling case 1 | identical |
| `c3-X35-framepaused-not-cleared.patch` | Run does not clear the paused flag where the local was declared (R) | this stage | 2: the spelling case 1, the order-of-phases text case 1 | identical |
| `c3-X36-clearcontactviews-keeps-debug-list.patch` | `ClearContactViews` clears the frame's list and not the debug view's (D) | this stage | 1: the equal-run worlds 1 | identical |
| `c3-X37-frame-contacts-not-cleared-per-frame.patch` | the frame's contact list is not cleared at the start of a frame (D) | this stage | 58: the equal-run worlds 51, the sinks case 6, the order-of-phases text case 1 | identical |
| `c3-X38-debug-list-fed-the-last-step-only.patch` | the debug view is fed the last solver step's contacts, not the tick's (D) | this stage | 7: the equal-run worlds 6, the order-of-phases text case 1; `test_debugdraw` 1 | identical |
| `c3-X39-apply-alpha-zero.patch` | Run hands `InterpolationSystem::Apply` an alpha of 0 (R) | this stage | 2: the spelling case 1, the order-of-phases text case 1 | moved: K11a K11c K12 |
| `c3-X40-perf-ticks-read-before-the-call.patch` | the perf sample's tick count is read before the call: last frame's (R) | this stage | 2: the spelling case 1, the order-of-phases text case 1 | identical |
| `c3-X41-clamp-dropped-not-counted.patch` | the time the clamp threw away is not counted into `droppedSeconds` (D) | this stage | 6: the equal-run worlds 6 | identical |
| `c3-X42-cap-dropped-not-counted.patch` | the time the cap wrote off is not counted into `droppedSeconds` (D) | this stage | 8: the equal-run worlds 8 | moved: K3 |
| `c3-X43-stall-not-noted.patch` | the stall guard does not note the stall on the session (D) | this stage | 7: the stall-guard case 4, the equal-run worlds 2, the spelling case 1 | identical |
| `c3-X44-stall-asks-no-quit.patch` | the stall guard does not ask the process to quit (D) | this stage | 2: the equal-run worlds 1, the stall-guard case 1 | identical |
| `c3-X45-edit-mode-keeps-contact-views.patch` | the edit-mode clear in Run does not clear the contact views (R) | this stage | 2: the spelling case 1, the order-of-phases text case 1 | identical |
| `c3-X46-load-keeps-debug-list.patch` | a successful scene load does not clear the debug view's held list (R) | this stage | 1: the spelling case 1 | identical |
| `c3-X47-editor-count-handed-nothing.patch` | the editor's contact count is handed an empty list (R) | this stage | 1: the spelling case 1 | identical |
| `c3-X48-debug-view-draws-the-frame-list.patch` | the debug view draws the frame's list, not the last tick's (R) | this stage | 1: the spelling case 1 | moved: K17 |
| `c3-X49-click-discard-ignores-framepaused.patch` | the click discard ignores the frame's paused flag (R) | this stage | 1: the spelling case 1 | identical |
| `c3-X50-held-ticks-not-counted.patch` | a held tick is not counted by the clock (D) | this stage | 18: the equal-run worlds 18 | moved: K4 K5 K17 |
| `c3-X51-substeps-truncated.patch` | the solver's step count is truncated, not rounded (D) | this stage | 3: the equal-run worlds 3 | identical |
| `c3-X52-refresh-before-the-frames-ticks.patch` | a refresh of the world matrices before the frame's ticks, inside the driver: M18's shape (D) | this stage (M18's analogue) | 75: the equal-run worlds 69, the six pins 3, the H1 case 2, the order-of-phases text case 1 | moved: K1 K2 K3 K4 K5 K6 K7 K8 K9 K10 K11a K11b K11c K11d K12 K13 K14 K15 K16a K16b K17 K18a K18b K19a K19b K19c K20 K21 K22 |

What the table shows, in order of how much it matters:

- **Every mutant is caught by at least one gate that runs in every `ctest`**, and none is equivalent. The eight caught by the source-text cases
  ALONE (spelling and order, never meaning, which is all `Run`'s wiring can have until C4 lifts it) are all in `Run`: M22, X34, X35, X40, X45,
  X46, X47 and X49; X39 and X48 are also seen by the corpus (K11a, K11c and K12; K17's `[DebugDraw]` block). The handoff says so: no machine but
  the editor session by a person (its contact count, its debug view, a load from the menu, a click made in a pause menu) and a free-running
  window can show what a spelling case holds.
- **The corpus is blind to what the card said it saw.** M13 (a held tick keeps the step contacts) is NOT seen by K17: the `[DebugDraw]` block
  reads `Frames with contact lines: 14 of 180` for the unmodified app and for the mutant, because TimeStutter has no contact at the tick its hold
  begins, so the stale list is empty. M12 (a held tick is told it is not held) is not seen by K4 either: no TimeStutter script emits an event
  that waits through a hold. Both are held by `testTheSinksAreFedEveryTick` alone (M12 also by the order-of-phases text case). M4, M20a, M20b and M21
  are invisible to the corpus, as the card said: no corpus scene reads input inside a tick.
- **Four holes in this stage's own first cases, found by this run and closed in the commit after the move.** M1 (sprites after the layers) was
  caught by the source-text order case and the TimeStutter lines only: no unit world had a flipbook; `testATickRunsItsStepsInTheAppsOrder`
  now reads a flipbook from a layer and holds it to a reference stepped by the sprite system alone. M9 (the tick length read per tick) PASSED
  `testTheTickLengthIsReadOncePerFrame`, which returned silently when the frame after the edit ran no tick (the new tick is longer than a
  frame's delta, so it never reached the line that checked): it now runs on until there is a tick at the new length and FAILS if there is none.
  X36 (the edit-mode clear leaves the debug view's list) and X46 (a load leaves it) passed everything: MainScene has a contact on one tick
  only, so its lists are empty when edit mode begins; three worlds were added (the 30 Hz scene, which holds a contact on every tick, in edit
  mode and with a load asked for) and the use sites of the driver's views are pinned by spelling. X51 (the step count truncated) passed
  everything because every tick length a world used divides into whole solver steps (a 20 Hz tick is 2.99999998 steps, which rounds to 3.0 in a
  float): a 0.11 s tick (6.6 steps) was added.

## C3's review and its fix pass: what the thirty-six did not reach (`c3-X53` to `c3-X75`)

The thirty-six were chosen, and "none escaped" is a statement about those. The review of the stage built ten mutants of its own out of
tree (SimulationDriver.cpp's tracker branch, its switch, the tick length's fallback, its `>` and the substep floor, the four profile scopes, the
stepping flag) and nine of them passed the suite: `test_simdriver` 625 checks, 0 failures, `test_debugdraw` 343, 0 failures, the corpus identical
on the lines it was run on; the tenth, the stepping flag, failed only a source-text check. The fix pass made them patches here (`c3-X53`, `c3-X54`
and `c3-X56` to `c3-X63`, and X55, the held tick that is told nothing, which is its own), ran each in a scratch worktree of the move commit with
the OLD suite first (625 and 0 for X53 to X62, and one failing SPELLING check for X63), wrote the cases that hold them, and then ran a **statement-deletion
sweep** of `SimulationDriver::Simulate` to look for what else the thirty-six and the reviewers' eleven missed: every single-line statement of the function
removed in turn (45; 13 do not compile without it and are not counted as caught), each run through `test_simdriver` and `test_debugdraw`
twice, once with the mutated text in the working directory (the source-text cases see it) and once from the unmodified checkout
(**BEHAVIOUR ONLY**: the same binary, so that only a world or a driver-only case can fail). Every deletion that compiles failed `test_simdriver` on behaviour except the
three profile scopes (spelling only) and `m_p.pacer.EndTick();`, whose removal HANGS the suite (the pacer never counts the tick, and the 300 s
`TIMEOUT` of every engine suite is what stops it: a hang costs one test, not a job, and it is no assertion). The statements the sweep cannot
delete (a condition, a statement over two lines) were mutated by hand, `c3-X64` to `c3-X75`; two of those, **X66 (a held tick runs the
flipbooks)** and **X71 (the flipbooks are handed the solver's step, not the tick's)**, PASSED the suite as it stood after the first part of the fix
pass (680 checks, 0 failures, behaviour only too): no case of the suite read a flipbook through a hold or at a tick that is not a whole solver
step (X66 is seen by the corpus: K4, K5 and K17 move; X71 is seen by nothing else). Two checks were added for them (the sinks case reads a flipbook through the hold; the tick-length case steps a 20 Hz world
and a 240 Hz one against a reference registry, solver and flipbook both). The logs are in `/home/user/hu17-base/evidence-c3-fix/`
(`before/`, `after/`, `hand/`, `final/`, `evidence-c3-fix-sweep.txt`, from `c3-sweep.py` in this directory).

Replay one as the others above (`c3-` patches edit `src/core/SimulationDriver.cpp` only). "D" is inside it, "R" is `SupersonicApp.cpp`'s wiring.
The columns: **before** is the suite of the move's follow-up commit (625 checks) run in the mutated worktree; **after** is the fix pass's
(685 checks) with the mutated text in the working directory and, after the slash, from the unmodified checkout (behaviour only).

| Patch | The bug | Before | After: failing checks (all / behaviour only), by case | The corpus |
|---|---|---|---|---|
| `c3-X53-held-tick-feeds-the-tracker.patch` | a held tick is fed the tracker's empty list (`if (true)` for `if (tickPlan.updateContacts)`): every touching pair reports Exit, then Enter (D) | 625, 0 failures | 5 / 4: the held-tick tracker case 4 (a Stay read at the next tick, the second held tick, the first tick after, and the enter and exit totals), the statement's spelling 1 | identical to the base: the whole corpus (29 lines, 128 files) |
| `c3-X54-sorted-exits-never-applied.patch` | the scene's sorted-exits switch is never applied (`SetSortedExits(false)`) (D) | 625, 0 failures | 4 / 3: the world that opts in (the `exits` column) 1, the exit-order case 2, the spelling 1 | identical on 8 of the 29 lines, K1 K2 K4 K5 K7 K13 K14 K17 (no scene opts in) |
| `c3-X55-held-tick-leaves-the-tracker-alone.patch` | a held tick tells the tracker nothing (`HoldTick` dropped): an Enter and an Exit are delivered again on every held tick (D) | 625, 0 failures | 7 / 6: the held-tick tracker case 6 (the Enter read again, the Exit read again, the totals), the spelling 1 | identical on the same 8 lines |
| `c3-X56-tick-length-fallback-dropped.patch` | a clock step of 0 is used as the tick length (D) | 625, 0 failures | 12 / 11: the equal-run world of a step of 0 3 (trace, owners, end), the tick-length case 8 (three kinds of step that is not a length), the spelling 1 | identical on the 8 lines (no scene writes a step of 0) |
| `c3-X57-zero-tick-length-is-a-length.patch` | `>` for `>=` in the same test: only 0 differs (D) | 625, 0 failures | 7 / 6: the step-of-0 world 3, the tick-length case 3 (the first of the three kinds of step: 0), the spelling 1 | identical on the 8 lines |
| `c3-X58-no-substep-floor.patch` | the solver's substep count has no floor of one: a 240 Hz tick runs the solver 0 times (D) | 625, 0 failures | 5 / 4: the 240 Hz equal-run world 3, the tick-length case 1 (the ball does not move), the spelling 1 | identical on the 8 lines run (no scene runs above 120 Hz) |
| `c3-X59-no-physics-scope.patch` | the Physics profile scope is dropped (D) | 625, 0 failures | 2 / **0**: the scopes' order and count (spelling only) | not run: no value the corpus reads |
| `c3-X60-no-sprites-scope.patch` | the Sprites scope is dropped (D) | 625, 0 failures | 2 / **0**: spelling only | not run |
| `c3-X61-no-game-layers-scope.patch` | the GameLayers scope is dropped (D) | 625, 0 failures | 2 / **0**: spelling only | not run |
| `c3-X62-scripts-in-the-layers-zone.patch` | the script pass is timed as GameLayers (D) | 625, 0 failures | 1 / **0**: the scopes' order (spelling only) | not run |
| `c3-X63-step-not-handed-to-the-pacer.patch` | the editor's Step is not handed to the pacer: a press runs a tick only if the frame owed one (D) | 625, 1 failure: the spelling | 4 / 3: the 144 Hz Step world 3 (its first difference is at frame 12, tick 5), the spelling 1 | identical (the corpus has no editor) |
| `c3-X64-no-solver-call.patch` | the solver is never called (D) | not run | 206 / 204: the equal-run worlds and the pins | not run |
| `c3-X65-held-tick-runs-physics.patch` | a held tick runs the solver (`if (true)` for `if (tickPlan.runPhysics)`) (D) | not run | 20 / 20: the equal-run worlds (the holds) 9, the sinks case | not run |
| `c3-X66-held-tick-runs-sprites.patch` | a held tick runs the flipbooks (D) | not run; **680 checks, 0 failures, behaviour only included, before the sinks case read a flipbook** | 1 / 1: the sinks case's flipbook through the hold | **moved: K4 (its pinned checkpoint at tick 60 too: `06b9a0f3151e6a1f` for `2b227727a80e7ed2`), K5 and K17**, all three TimeStutter, which holds a world with a flipbook in it |
| `c3-X67-held-tick-runs-scripts.patch` | a held tick runs the scripts (D) | not run | 12 / 12: the equal-run worlds (the holds) | not run |
| `c3-X68-last-substeps-contacts-twice.patch` | a tick's last solver step's contacts are folded twice (D) | not run | 59 / 59: the equal-run worlds (`frames`, the owners' contact lists) | not run |
| `c3-X69-earlier-substeps-contacts-dropped.patch` | the earlier solver steps' contacts of a tick are not kept (D) | not run | 9 / 9: the 30 Hz scene's worlds (two substeps) | not run |
| `c3-X70-layers-handed-the-solver-step.patch` | the layers are handed the solver's step, not the tick (D) | not run | 10 / 8: the K column of the 20 Hz and 30 Hz worlds, the tick-length cases | not run |
| `c3-X71-sprites-handed-the-solver-step.patch` | the flipbooks are handed the solver's step, not the tick (D) | not run; **0 failures behaviour only, 680 checks, before the 20 Hz sprite world** | 3 / 1: the tick-length case's 20 Hz flipbook | identical on the 8 lines |
| `c3-X72-scripts-handed-the-solver-step.patch` | the scripts are handed the solver's step, not the tick (D) | not run | 8 / 6: the 20 Hz and 9 Hz worlds' end hash | not run |
| `c3-X73-solver-step-is-the-fixed-step.patch` | each solver step is 1/60 whatever the tick (D) | not run | 8 / 7: the 240 Hz worlds, the tick-length case | not run |
| `c3-X74-stall-noted-every-frame.patch` | the stall guard drops `!Stalled()`: it notes and logs again on every later frame (D) | not run | 2 / 2: the stall guard's one log line, the stalled world | not run |
| `c3-X75-frame-contacts-fold-dropped.patch` | the frame's contacts are never folded into the editor's count (D) | not run | 59 / 58 (and `test_debugdraw` 1) | not run |

What the fix pass's table shows:

- **Every one of the twenty-three is caught by `test_simdriver`, and nineteen of them by a world or a driver-only case (behaviour) and not only by a spelling.**
  The four that are caught by spelling alone are the four profile scopes (X59 to X62): a time is no pass or fail, so no case can read one, and a
  dropped or re-zoned scope is held by the text of the tick (`driverScopes()` and a count of four scopes). They are what no machine but a person
  reading `[Profiler]` or `tools/speed.py`'s attribution can show.
- **The corpus is blind to X53 to X58 and X71, as it is to M12 and M13**: the tracker's two held-tick branches and its switch (no corpus scene
  opts in; no oracle world touches a pair through a hold), a clock step that is not a length, a tick shorter than 1/120 s, and a flipbook stepped
  by the wrong length (no corpus scene has a flipbook at a tick that is not a whole solver step). They are held by the cases above alone, which
  run in every `ctest`. **It is not blind to X66**: TimeStutter holds a world that has a flipbook, the hash reads it, and K4's pinned
  checkpoint at tick 60, K5 and K17 move (the unit suite did not see it until the sinks case read a flipbook through its hold).
- **What is still unheld**: the profile scopes by behaviour (above); the free-running branch and the editor session (C2's note); the log lines of the
  stall guard's message text (a wording is no value); and a removed `EndTick`, which hangs the suite until its 300 s `TIMEOUT` rather than failing a check.
  The sweep covered the single-line statements and the hand mutants the rest of the conditions listed; it is not a proof, and a later stage that edits
  `Simulate` should run it again: `c3-sweep.py` in this directory is the tool (its header says how to run it; about 20 minutes on four CPUs).



## C4: the other frame phases and `RunFrame` (`c4-` patches, `c4-sweep.py`)

The `c4-` patches apply to the commit "HU17 C4: RunFrame - the headless composite" (`git log --oneline --grep 'HU17 C4: RunFrame'`). They edit `src/`
only, so they apply unchanged to the commit after it as well. They were run on a scratch worktree of it (`/tmp/hu17-mut-c4`, an unmodified checkout of the same commit
beside it, both removed) in two passes, each patch one edit at a time on the unmodified tree:

- the FIRST pass, against the suite as the commit leaves it (1391 checks): `test_simdriver` and `test_debugdraw`; the whole corpus
  (`tools/verify-sim-corpus.sh compare --once` against the unmodified app's traces, every file of every line, the host rebuilt from the mutated tree) for the 23 patches
  that touch `Run` or the phases the app calls; and `tools/speed.py check --only cubes_10k` against `tools/speed/counts.json` for M16 to M18;
- the SECOND pass, against the FINAL suite (1400 checks), for all 50, with the corpus again for the three that were rewritten after the first pass (M23, X79 and X98 did
  not build, or did nothing). The corpus and speed columns of the table are the first pass's, the suite columns the second's.

`R` is a mutant in `Run`'s (or `SupersonicApp.hpp`'s) wiring and `D` one inside the driver. "Source read from the mutated tree" is the suite run with the mutated text in
the working directory (the source-text cases read it, so each wiring mutant fails one); "from an unmodified checkout" runs the same binary from a checkout whose
sources are not mutated, so only a world or a driver-only case can fail it: the second number is what BEHAVIOUR holds. Replay one in a scratch worktree, never in the
working tree (the commands at the top of this file; add `--target sim_trace_host SupersonicEngine GameScripts` for the corpus and `tools/speed.py check --exe
<that engine> --bench <speed_bench> --only cubes_10k` for the transform passes).

| Patch | The bug | Card id | R/D | `test_simdriver` failing checks: source read from the mutated tree / from an unmodified checkout (behaviour only) | `test_debugdraw` | corpus |
|---|---|---|---|---|---|---|
| `c4-M14-presimulate-below-the-simulate-block.patch` | Run calls PreSimulate below the simulate block (SyncScene, the discard and the paused flag's clear all after the ticks) | M14 | R | 4 / 0 | 0 | moved 2: K13 K22 |
| `c4-M15-interpolate-below-the-layers.patch` | Run calls Interpolate after the layers' OnUpdate | M15 | R | 3 / 0 | 0 | moved 7: K11a K11b K11c K11d K12 K16a K16b |
| `c4-M16-pass-one-dropped.patch` | Run's first transform pass dropped | M16 | R | 6 / 0 | 0 | moved 29: K1 K2 K3 K4 K5 K6 K7 K8 K9 K10 K11a K11b K11c K11d K12 K13 K14 K15 K16a K16b K17 K18a K18b K19a K19b K19c K20 K21 K22; speed: FAILS |
| `c4-M17-pass-two-dropped.patch` | Run's second transform pass dropped | M17 | R | 5 / 0 | 0 | moved 29: K1 K2 K3 K4 K5 K6 K7 K8 K9 K10 K11a K11b K11c K11d K12 K13 K14 K15 K16a K16b K17 K18a K18b K19a K19b K19c K20 K21 K22; speed: FAILS |
| `c4-M18-extra-pass-before-the-ticks.patch` | Run makes a third pass before PreSimulate, the 'helpful refresh' | M18 | R | 4 / 0 | 0 | moved 29: K1 K2 K3 K4 K5 K6 K7 K8 K9 K10 K11a K11b K11c K11d K12 K13 K14 K15 K16a K16b K17 K18a K18b K19a K19b K19c K20 K21 K22; speed: FAILS |
| `c4-M19-pacer-reset-dropped-from-the-load.patch` | ApplyPendingSceneLoad no longer resets the pacer | M19 | D | 10 / 9 | 0 | moved 2: K13 K22 |
| `c4-M23-clamped-away-handed-as-zero.patch` | Run hands Simulate 0.0 for clampedAway | M23 | R | 1 / 0 | 0 | moved 0: none |
| `c4-M24-stepping-handed-as-false.patch` | Run hands Simulate false for stepping | M24 | R | 1 / 0 | 0 | moved 0: none |
| `c4-M25-close-frame-input-reads-the-play-state-before-the-ui.patch` | Run reads the play state before BuildUI and hands CloseFrameInput that | M25 | R | 3 / 0 | 0 | moved 0: none |
| `c4-M26-discard-expression-without-the-dial.patch` | Run's discard expression without timeControl.DiscardsQueuedInput() | M26 | R | 1 / 0 | 0 | moved 0: none |
| `c4-X76-discard-inverted.patch` | PreSimulate discards when told NOT to | this stage | D | 12 / 11 | 0 | moved 0: none |
| `c4-X77-announce-before-the-discard.patch` | PreSimulate calls SyncScene before the discard (expected equivalent) | this stage | D | 1 / 0 | 0 | - |
| `c4-X78-interpolate-at-alpha-zero.patch` | Interpolate hands Apply an alpha of 0 | this stage | D | 19 / 18 | 0 | moved 3: K11a K11c K12 |
| `c4-X79-layers-handed-the-ticks-step.patch` | UpdateLayers hands the layers the default tick, not the frame's delta | this stage | D | 2 / 1 | 0 | moved 0: none |
| `c4-X80-layers-update-outside-its-scope.patch` | UpdateLayers without its GameLayers profile scope | this stage | D | 1 / 0 | 0 | - |
| `c4-X81-transform-pass-outside-its-scope.patch` | ResolveWorldTransforms without its Transform profile scope | this stage | D | 1 / 0 | 0 | - |
| `c4-X82-hook-before-the-clears.patch` | ApplyPendingSceneLoad calls the hook before the tracker and held-list clears | this stage | D | 3 / 2 | 0 | moved 2: K13 K22 |
| `c4-X83-pacer-reset-before-the-hook.patch` | ApplyPendingSceneLoad resets the pacer before the hook | this stage | D | 3 / 2 | 0 | moved 0: none |
| `c4-X84-a-failed-load-clears-the-tracker.patch` | a failed load clears the tracker | this stage | D | 2 / 1 | 0 | moved 0: none |
| `c4-X85-hook-only-after-a-load-that-worked.patch` | the hook is not called for a failed load | this stage | D | 7 / 6 | 0 | moved 0: none |
| `c4-X86-pacer-reset-only-after-a-load-that-worked.patch` | a failed load does not reset the pacer | this stage | D | 2 / 1 | 0 | moved 0: none |
| `c4-X87-nothing-pending-still-calls-the-hook-and-resets.patch` | both early returns gone: nothing pending still calls the hook and resets the pacer | this stage | D | 256 / 255 | 0 | moved 29: K1 K2 K3 K4 K5 K6 K7 K8 K9 K10 K11a K11b K11c K11d K12 K13 K14 K15 K16a K16b K17 K18a K18b K19a K19b K19c K20 K21 K22 |
| `c4-X88-equivalent-first-early-return-removed.patch` | the HasPending early return removed (EQUIVALENT: the ApplyPending one shields it) | this stage | D | 1 / 0 | 0 | - |
| `c4-X89-equivalent-second-early-return-removed.patch` | the ApplyPending early return removed (EQUIVALENT: HasPending shields it, and it is unreachable with the real SceneManager) | this stage | D | 1 / 0 | 0 | - |
| `c4-X90-click-discard-ignores-the-paused-flag.patch` | CloseFrameInput ignores the state the frame began with | this stage | D | 5 / 4 | 0 | - |
| `c4-X91-click-discard-ignores-the-dial.patch` | CloseFrameInput ignores the dial as it stands | this stage | D | 3 / 2 | 0 | - |
| `c4-X92-click-discard-ignores-the-play-state.patch` | CloseFrameInput ignores its argument | this stage | D | 4 / 3 | 0 | - |
| `c4-X93-click-discard-never-keeps-a-click.patch` | CloseFrameInput always discards | this stage | D | 14 / 13 | 0 | - |
| `c4-X94-tracker-not-republished.patch` | CloseFrameInput does not republish the tracker's pointer | this stage | D | 5 / 4 | 0 | moved 0: none |
| `c4-X95-hook-captures-the-editor-layer-when-the-driver-is-built.patch` | SupersonicApp.hpp's hook captures m_editorLayer.get() when the driver is built (null for ever) | this stage | R | 2 / 0 | 0 | moved 2: K13 K22, stdout only (the editor's `[Editor] Loaded N entities from <scene>.` line is missing: line 90 of K13's, line 103 of K22's; the review's finding, run in the fix pass) |
| `c4-X96-close-frame-input-handed-true.patch` | Run hands CloseFrameInput true instead of the live play state | this stage | R | 3 / 0 | 0 | moved 0: none |
| `c4-X97-layers-handed-the-ticks-step-by-run.patch` | Run hands UpdateLayers 1/60 on a frame that ran ticks | this stage | R | 2 / 0 | 0 | moved 0: none |
| `c4-X98-edit-mode-clear-above-the-load.patch` | Run moves the edit-mode clears above ApplyPendingSceneLoad's call | this stage | R | 2 / 0 | 0 | moved 0: none |
| `c4-R1-runframe-feeds-no-devices.patch` | RunFrame does not call Input::Update | RunFrame | D | 3 / 1 | 0 | - |
| `c4-R2-runframe-never-discards.patch` | RunFrame hands PreSimulate false | RunFrame | D | 2 / 1 | 0 | - |
| `c4-R3-runframe-says-somebody-is-watching.patch` | RunFrame hands Simulate nobodyWatching = false | RunFrame | D | 5 / 4 | 0 | - |
| `c4-R4-runframe-publishes-the-view-before-the-ticks.patch` | RunFrame publishes the virtual view before PreSimulate (H-c) | RunFrame | D | 3 / 2 | 0 | - |
| `c4-R5-runframe-publishes-the-view-after-the-load.patch` | RunFrame publishes the virtual view after the load | RunFrame | D | 2 / 1 | 0 | - |
| `c4-R6-runframe-hands-the-click-discard-false.patch` | RunFrame hands CloseFrameInput false | RunFrame | D | 4 / 3 | 0 | - |
| `c4-R7-runframe-without-its-first-pass.patch` | RunFrame without its first transform pass | RunFrame | D | 6 / 4 | 0 | - |
| `c4-R8-runframe-without-its-second-pass.patch` | RunFrame without its second transform pass | RunFrame | D | 11 / 10 | 0 | - |
| `c4-R9-runframe-layers-before-interpolate.patch` | RunFrame calls UpdateLayers before Interpolate | RunFrame | D | 116 / 115 | 0 | - |
| `c4-R10-runframe-load-after-the-click-discard.patch` | RunFrame applies the load after CloseFrameInput | RunFrame | D | 2 / 1 | 0 | - |
| `c4-R11-runframe-presimulate-after-the-tick.patch` | RunFrame calls PreSimulate after Simulate | RunFrame | D | 13 / 12 | 0 | - |
| `c4-R12-virtual-view-aspect-inverted.patch` | PublishVirtualViewport writes height / width | RunFrame | D | 4 / 4 | 0 | - |
| `c4-R13-virtual-view-pointer-not-over-the-game.patch` | PublishVirtualViewport says the pointer is not over the game | RunFrame | D | 2 / 2 | 0 | - |
| `c4-R14-virtual-view-origin-not-zero.patch` | PublishVirtualViewport's rectangle starts at (1, 1) | RunFrame | D | 2 / 2 | 0 | - |
| `c4-R15-virtual-view-no-camera-aspect.patch` | PublishVirtualViewport leaves the camera alone | RunFrame | D | 4 / 4 | 0 | - |
| `c4-R16-set-virtual-view-swaps-the-extent.patch` | SetVirtualView swaps width and height | RunFrame | D | 3 / 3 | 0 | - |
| `c4-R17-virtual-view-published-for-any-size.patch` | RunFrame publishes a view of 0 by 0 | RunFrame | D | 72 / 71 | 0 | - |

What the C4 table shows:

- **The card's catchers, as run.** M14 (`PreSimulate` below the block) moves K13's and K22's traces (the `S` line that announces the new scene no longer precedes its first tick) and fails the order
  case, and NOTHING that runs the driver sees it (0 behavioural checks): `SyncScene` is `Run`'s call to make. M15 (`Interpolate` after the layers) moves K11a to K11d, K12 and
  K16a and K16b (the `drawn` column) and the spelling. M19 (the pacer's reset dropped from the load) moves K13 and K22 and fails 9 behavioural checks. **M16 and M17 are held
  by more than the card said**: it named `tools/check.sh speed`'s `[Sim] transformPasses` among the hash and trace gates only, and `speed` does fail them ("Transform
  passes" median 1, "Transforms resolved" 10002, where the file says 2 and 20004), but the corpus compares each K run's stdout too, and the `[Sim]` block is in it, so all 29
  lines move (the trace columns do not, as the card said: `wm` is refilled before the next tick either way). M18 moves the `wm` column of every line besides.
- **Held by spelling alone, as the card said** (the behavioural column is 0, and no corpus line or speed count sees it): M23, M24 (`clampedAway` and `stepping` handed as
  0 and false), M25 (the play state read before the UI: a packaged game's `ShouldSimulate()` is constant), M26 (the discard without the dial), and this stage's X96
  (`CloseFrameInput(true)` handed by `Run`), X97 (`UpdateLayers` handed 1/60 where the frame's delta is another number: no corpus layer reads
  its OnUpdate delta), X98 (the edit-mode clears above the load: they write the same state the load clears), and the two profile scopes X80 and X81 (a time is no pass or fail).
  They are what no machine but the editor session and a free-running window can show.
- **X95 is not in that list** (the review's finding: the first draft put it there, and its corpus cell was never filled): the hook capturing `m_editorLayer.get()` when the driver
  is built (null for ever, the original's null guard turning it into silence) moves K13's and K22's STDOUT on this machine, because the editor's hook logs `[Editor] Loaded N
  entities from <scene>.` right after the app's own `[SupersonicApp] Loaded ...` line and a dead hook removes it (the base has it at line 90 of K13 and at line 103 of K22).
  So it is held by the same-machine corpus's stdout, by the text of `SupersonicApp.hpp` (the source-text case), by `testTheSceneLoadedHookIsReadWhenItIsCalled` for the driver's half
  and by the editor session. The cross-machine form of the compare (`--files trace,recording.replay,exit`) does not read stdout, so across machines it is the text and the session.
  X82 (the hook before the clears) moves the same two lines for the same reason, as its row says.
- **Equivalent, and said so**: X88 and X89 (either early return of `ApplyPendingSceneLoad` alone: each shields the other, and the second is unreachable with the real
  `SceneManager`; removing both, X87, fails 255 behavioural checks and moves all 29 lines of the corpus), and X77 (`SyncScene` before the discard: nothing a layer's
  `OnSceneChanged` can reach reads the pending latch the discard clears).
- **Every `RunFrame` mutant (R1 to R17) is caught by behaviour.** Two of them were NOT by the suite as first written, and two cases were added for them: R2 (`PreSimulate(false)`: no
  equal-run world stages input while the game is paused) is now `testRunFrameDiscardsWhatAPausedGameWillNotConsumeAndOnlyThat`, and R10 (the load after the click discard: nothing
  the state hash, a trace or a pending click can show, because the load replaces the buttons) is now `testTheTrackerIsRepublishedAfterTheLoad`, which reads the tracker's context
  pointer from inside the hook (erased before the frame: the hook sees it absent, and the frame leaves it published). Both fail their mutant 2 / 1, and the order case still fails each.
- **Rewritten mutants**: M23 and X79 and X92 did not build under `-Werror` the first time (the variable or parameter they stopped reading is an unused-variable error: with the
  flag off they would have been built with a warning), and X98 moved a call to the place it already stood; the patches in this directory are the rewritten ones.

THE SWEEP (`c4-sweep.py`; its header says how to run it; 31 single-line statements of the six phases, `ClearContactViews`, `RunFrame` and `PublishVirtualViewport`, about 15
minutes on four CPUs): 2 do not build without the statement (`SerializationResult result{};` and the layers' scope line, whose parameter becomes unused), and of the 29 that
do, **28 fail the suite on behaviour alone** (from an unmodified checkout) and the 29th is the HasPending early return, the equivalent mutant X88, which only the spelling
check fails. The first sweep, against the suite as first written (1389 checks), left two lines that nothing but spelling held: the two log lines of `ApplyPendingSceneLoad`
(`SUPERSONIC_LOG_INFO("SupersonicApp") << result.message;` and the error line): a load's message is what an owner reads in the log, and no state shows it. The load case
now asserts each is logged exactly, at its level, in the app's category (and not at the other level), and both rows read 1 failure behaviourally in the second sweep (the raw
rows of both: `/home/user/hu17-base/evidence-c4/c4-sweep.txt` and `c4-sweep-final.txt`). The sweep deletes single-line statements; the multi-line conditions are mutated by
hand (M25, M26, X76 to X98 above).

## C4's review and its fix pass (`c4-X99` to `c4-X102`, `c4-R18` to `c4-R21`, `c4-lift-diff.py`)

Three reviewers read C4 and one of them found a hole in the stage's own gate: the source-text order case holds the TEXTUAL order of the frame's phase calls and nothing about the braces
of the editor's gate (`if (ShouldSimulate() || stepping) { if (!IsRewinding()) { ... } }`), so a `Run` that called `UpdateLayers` outside it (the layers' `OnUpdate` in edit mode, under an editor
Pause and while the debugger scrubs) or the first transform pass inside it (edit mode, a Pause and a scrub skipping the pass the gizmo reads) failed nothing, and no packaged-game corpus
line can reach either: a packaged game is always playing and never rewinds. The finding's two mutants are X99 and X100; the fix pass found two more of the same class with the same
method, X101 (a queued scene load applied only while the editor is playing: an editor in edit mode would never apply a load a menu or a layer asked for) and X102 (the click discard and
the tracker's republish only while playing), which the old text checks let through because the call is still in the text, in the order, with its argument spelled as before. The new
check (`testRunAndRunFrameCallThePhasesInOneOrder`) reads the BRACE DEPTH of every phase call in `Run` (strings and character literals skipped, the text required to end balanced):
`Simulate`, `Interpolate` and `UpdateLayers` stand two levels inside `PreSimulate`'s, the gate does not close between them, and the first transform pass, the load, the click discard
and the second pass stand at its level; in `RunFrame` every call stands at the top of the function body. R18 (the sprite uv apply added to `RunFrame`) is the second finding: the contract
listed it among the omissions, the README, UPGRADING and tracker rows said every omission was checked to be in `Run` and not in `RunFrame`, and the check did not name it (the uv fields are no
part of the hash or the trace, so no world sees it). R19 to R21 hold the delta guard of the first commit of the pass (a host's NaN, infinite or negative delta is a frame of 0 seconds,
logged once, and is NOT clamped to 0.10 s): R19 logs every frame, R20 refuses only the negative delta, R21 refuses a long one as well.

The patches apply to the fix pass's first commit (`git log --oneline --grep 'HU17 C4 fix pass: RunFrame feeds'`) and to the commits after it. They were run in a scratch worktree of it
(`/tmp/hu17-mut-c4fix`, removed), twice: against the suite as the fix pass first wrote it (1443 checks; the corpus for X99 to X102 and for the review's X95, the whole of it against the
unmodified app's traces), and against the FINAL suite (1453 checks; the table). "OLD" is the suite as the review read it plus the delta case (1421 checks), run from the mutated tree:
what the gate said before the fix. Evidence: `/home/user/hu17-base/evidence-c4fix/` (`mutants/` and `mutants2/`).

| Patch | The bug | R/D | `test_simdriver` failing checks, final suite: source read from the mutated tree / from an unmodified checkout (behaviour only) | the OLD suite | corpus (first pass) |
|---|---|---|---|---|---|
| `c4-X99-update-layers-outside-the-editors-gate.patch` | Run calls UpdateLayers after the editor gate has closed (the layers run in edit mode, under an editor Pause and while the debugger scrubs) | R | 2 / 0 | 0 | moved 0: none (every file of every line identical) |
| `c4-X100-first-pass-inside-the-editors-gate.patch` | Run makes its first transform pass inside the editor gate (edit mode, an editor Pause and a scrub skip it) | R | 1 / 0 | 0 | moved 0: none (every file of every line identical) |
| `c4-X101-load-only-while-playing.patch` | Run applies a queued scene load only while the editor is playing | R | 1 / 0 | 0 | moved 0: none (every file of every line identical) |
| `c4-X102-close-frame-input-only-while-playing.patch` | Run calls CloseFrameInput (the click discard, the tracker's republish) only while the editor is playing | R | 1 / 0 | 0 | moved 0: none (every file of every line identical) |
| `c4-R18-runframe-applies-the-sprite-uvs.patch` | RunFrame also runs the sprite uv apply (the contract's tenth omission) | D | 1 / 0 | 0 | - |
| `c4-R19-runframe-says-it-every-frame.patch` | RunFrame logs a bad delta every frame, not once per driver | D | 5 / 5 | 0 | - |
| `c4-R20-runframe-refuses-only-a-negative-delta.patch` | RunFrame refuses a negative delta and lets NaN and infinity through | D | 9 / 9 | 6 | - |
| `c4-R21-runframe-refuses-a-long-delta.patch` | RunFrame refuses a delta above 0.10 s as well (the clamp the contract says it does not make) | D | 4 / 4 | 4 | - |


What the table shows:

- **X99 to X102 and R18 are held by spelling alone, and the spelling is now a brace count**: the behavioural column is 0 (the suite has no editor, so no world can be in edit mode or
  paused or scrubbing), the corpus moves nothing (a packaged game is always playing), and the OLD suite is green on all five. Each fails the new checks by name: X99 two (UpdateLayers at depth 0,
  and the gate closing between Simulate and UpdateLayers), X100, X101 and X102 one each, R18 one (`SpriteAnimationSystem::Apply(` is in `RunFrame`). They are mutants only the editor session
  or a text gate can see, and the text gate no longer needs a person.
- **R19 to R21 are held by behaviour** (the two columns agree): R19 fails 5 checks (one per bad value: the log line count), R20 9 (a NaN and two infinities pass through the guard: the frame
  differs from the control's, the world stops, and nothing is logged) and R21 4 (the equal-run world with a 9 Hz tick, whose 0.11 s frames through `RunFrame` are a delta above 0.10 s that is
  legitimate, three checks, and the case's 0.5 s frame). The OLD suite, which has the delta case without the log count, is green on R19 only; R20 and R21 it fails 6 and 4 already.
- **X95 moves the corpus on this machine** (see the C4 table's row and the bullet above it): K13's and K22's stdout lose the editor's `[Editor] Loaded` line. The first draft of this
  directory's README put it among the mutants no corpus line can see because its corpus cell was never filled in.

`c4-lift-diff.py` is the one-off diff of the six lifted phases that the stage's commit message cited from a copy outside the repository (`/home/user/hu17-base/tools/lift-diff.py`), kept here so
that the owner can run it from git: `python3 -I docs/planning/2026-11-29-hu17-mutants/c4-lift-diff.py db2a424 src/core/SimulationDriver.cpp` prints "4 line(s) removed, 4 line(s) added"
(the two conditions handed in as arguments and the hook's two lines), as at the stage's commit, and the fix pass re-ran it from git (`lift-diff-from-git.txt`).

## C5: the shared startup (`c5-` patches, `c5-lift-diff.py`)

The `c5-` patches apply to the commit "HU17 C5: the constructor's startup is shared code" (`git log --oneline --grep 'HU17 C5: the constructor'`). They edit `src/` only,
so they apply unchanged to the commit after it as well. They were run on a scratch worktree of it (`/tmp/hu17-mut-c5`, an unmodified checkout beside it,
`/tmp/hu17-mut-c5-clean`, both removed), each patch one edit at a time on the unmodified tree, through:

- `test_simdriver` three ways: with the mutated text in the working directory (the source-text cases read it, so every wiring mutant fails one); from an unmodified
  checkout (BEHAVIOUR ONLY: the same binary, so only a world or a driver-only case can fail); and a copy of the mutant's test binary in a folder with NO plugin beside it, run from
  the unmodified checkout, which is the one place the working-directory legs of `ScriptPluginPath` can be reached (the build copies `GameScripts` beside the tests, where the
  unit case can then only hold the beside leg); and `test_debugdraw`;
- the whole corpus against the unmodified app's traces (`tools/verify-sim-corpus.sh compare --once`, every file of every line, the host rebuilt from the mutated tree);
- for the ten patches that edit the constructor, the editor-mode MainScene pin through the mutated `SupersonicEngine`
  (`tools/verify-replay.sh --exe <it> --expect-checkpoints 0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0`).

`R` is a mutant in the constructor's wiring and `D` one inside a moved function. Replay one as the commands at the top of this file say (add `--target sim_trace_host
SupersonicEngine GameScripts` for the corpus and the pin).

| Patch | The bug | Card id | R/D | `test_simdriver` failing checks: source read from the mutated tree / from an unmodified checkout (behaviour only) / no plugin beside the binary | `test_debugdraw` | corpus | editor-mode pin |
|---|---|---|---|---|---|---|---|
| `c5-M31-attach-after-the-load.patch` | `EntityIds::Attach` after the startup load in the constructor | M31 | R | 1 / 0 / 0 | 0 | moved 20: K1 K2 K3 K8 K9 K10 K11a K11b K12 K14 K15 K16a K18a K18b K19a K19b K19c K20 K21 K22 | caught (not the pinned checkpoints) |
| `c5-X103-publish-after-the-load.patch` | `PublishContext` is called after the startup load, not before | this stage's own | R | 1 / 0 / 0 | 0 | none moved | reproduces the pin |
| `c5-X104-load-before-the-demo-scene.patch` | the editor's demo scene (`initECS`) is built after the startup load, not before it | this stage's own | R | 1 / 0 / 0 | 0 | none moved | caught (not the pinned checkpoints) |
| `c5-X105-session-before-the-load.patch` | the recording session is set up before the startup load, not after it | this stage's own | R | 1 / 0 / 0 | 0 | moved 19: K1 K4 K6 K7 K9 K10 K11a K11b K11c K11d K12 K15 K16a K16b K18a K18b K19c K20 K21 | reproduces the pin |
| `c5-X106-plugin-watched-with-no-path.patch` | the plugin is watched with an empty path instead of `ScriptPluginPath()` | this stage's own | R | 2 / 0 / 0 | 0 | moved 29: K1 K2 K3 K4 K5 K6 K7 K8 K9 K10 K11a K11b K11c K11d K12 K13 K14 K15 K16a K16b K17 K18a K18b K19a K19b K19c K20 K21 K22 | reproduces the pin |
| `c5-X107-publish-context-not-called.patch` | the constructor never calls `PublishContext` | this stage's own | R | 2 / 0 / 0 | 0 | moved 27: K1 K2 K3 K4 K5 K6 K7 K9 K10 K11a K11b K11c K11d K12 K13 K14 K15 K16a K16b K17 K18a K18b K19a K19b K20 K21 K22 | reproduces the pin |
| `c5-X108-load-startup-world-not-called.patch` | the constructor never calls `LoadStartupWorld` | this stage's own | R | 3 / 0 / 0 | 0 | moved 29: K1 K2 K3 K4 K5 K6 K7 K8 K9 K10 K11a K11b K11c K11d K12 K13 K14 K15 K16a K16b K17 K18a K18b K19a K19b K19c K20 K21 K22 | caught (not the pinned checkpoints) |
| `c5-X109-load-called-with-the-options-scene.patch` | the constructor hands the load `--scene`'s path and not `startupScene` (the manifest's scene is ignored) | this stage's own | R | 1 / 0 / 0 | 0 | none moved | reproduces the pin |
| `c5-X110-the-gate-ignores-the-scene-flag.patch` | the gate is `m_manifest.isGame` alone: a `--scene` in the editor no longer loads | this stage's own | R | 1 / 0 / 0 | 0 | none moved | caught (not the pinned checkpoints) |
| `c5-X111-the-answer-is-acted-on.patch` | the constructor reads the answer: a load that failed throws | this stage's own | R | 1 / 0 / 0 | 0 | none moved | reproduces the pin |
| `c5-X112-pointers-swapped-in-publish-context.patch` | `PublishContext` publishes the scene manager first and the tracker second | this stage's own | D | 1 / 0 / 0 | 0 | none moved |  |
| `c5-X113-publish-context-tracker-only.patch` | `PublishContext` publishes the tracker and not the scene manager | this stage's own | D | 31 / 30 / 30 | 0 | moved 2: K13 K22 |  |
| `c5-X114-publish-context-scene-manager-only.patch` | `PublishContext` publishes the scene manager and not the tracker | this stage's own | D | 109 / 108 / 108 | 0 | moved 27: K1 K2 K3 K4 K5 K6 K7 K9 K10 K11a K11b K11c K11d K12 K13 K14 K15 K16a K16b K17 K18a K18b K19a K19b K20 K21 K22 |  |
| `c5-X115-close-frame-input-publishes-both.patch` | `CloseFrameInput` calls `PublishContext`: both pointers, every frame | this stage's own | D | 3 / 2 / 2 | 0 | none moved |  |
| `c5-X116-publish-context-attaches-the-ids.patch` | `PublishContext` also puts the registry in use (`EntityIds::Attach`) | this stage's own | D | 2 / 1 / 1 | 0 | none moved |  |
| `c5-X117-play-before-the-manager-adopts.patch` | `PlayMode::Play` before the manager adopts the scene | this stage's own | D | 1 / 0 / 0 | 0 | none moved |  |
| `c5-X118-play-skipped.patch` | Play is never called (`started` is a success that did nothing) | this stage's own | D | 11 / 9 / 9 | 0 | moved 29: K1 K2 K3 K4 K5 K6 K7 K8 K9 K10 K11a K11b K11c K11d K12 K13 K14 K15 K16a K16b K17 K18a K18b K19a K19b K19c K20 K21 K22 |  |
| `c5-X119-adoption-dropped.patch` | the manager never adopts the loaded scene | this stage's own | D | 4 / 2 / 2 | 0 | none moved |  |
| `c5-X120-a-failed-load-is-adopted.patch` | the manager adopts the scene of a load that failed too | this stage's own | D | 2 / 1 / 1 | 0 | none moved |  |
| `c5-X121-fallback-not-announced.patch` | a failed load is not announced (`Falling back to the built-in scene.`) | this stage's own | D | 2 / 1 / 1 | 0 | none moved |  |
| `c5-X122-load-message-under-another-category.patch` | the load's message is logged under another category | this stage's own | D | 5 / 4 / 4 | 0 | moved 29: K1 K2 K3 K4 K5 K6 K7 K8 K9 K10 K11a K11b K11c K11d K12 K13 K14 K15 K16a K16b K17 K18a K18b K19a K19b K19c K20 K21 K22 |  |
| `c5-X123-attached-by-the-startup.patch` | `LoadStartupWorld` attaches the registry's ids itself, a 'helpful' repair of the order | this stage's own | D | 1 / 1 / 1 | 0 | none moved |  |
| `c5-X124-never-attempted.patch` | `attempted` is never set | this stage's own | D | 116 / 116 / 116 | 0 | none moved |  |
| `c5-X125-started-is-the-load.patch` | `started` reports the load's answer, not Play's | this stage's own | D | 5 / 5 / 5 | 0 | none moved |  |
| `c5-X126-no-scene-is-a-failure.patch` | a game with no startup scene reports a failed load | this stage's own | D | 3 / 2 / 2 | 0 | none moved |  |
| `c5-X127-debug-tree-before-release.patch` | `ScriptPluginPath` searches `build/Debug/` before `build/Release/` | this stage's own | D | 1 / 0 / 1 | 0 | none moved |  |
| `c5-X128-nothing-beside-the-executable.patch` | `ScriptPluginPath` has no beside-the-executable leg | this stage's own | D | 2 / 1 / 1 | 0 | moved 29: K1 K2 K3 K4 K5 K6 K7 K8 K9 K10 K11a K11b K11c K11d K12 K13 K14 K15 K16a K16b K17 K18a K18b K19a K19b K19c K20 K21 K22 |  |
| `c5-X129-no-plugin-is-an-empty-path.patch` | `ScriptPluginPath` returns an empty path where it returned the bare name | this stage's own | D | 1 / 0 / 1 | 0 | none moved |  |
| `c5-X130-beside-the-working-directory.patch` | `ScriptPluginPath` looks beside the working directory and not beside the executable | this stage's own | D | 2 / 1 / 1 | 0 | moved 29: K1 K2 K3 K4 K5 K6 K7 K8 K9 K10 K11a K11b K11c K11d K12 K13 K14 K15 K16a K16b K17 K18a K18b K19a K19b K19c K20 K21 K22 |  |

What the run found (raw rows: `/home/user/hu17-base/evidence-c5/mutants-summary.txt`):

- **The card's M31 (`EntityIds::Attach` after the startup load) is caught where the card said**: by checkpoint 0 of the editor-mode pin and by 20 lines of the corpus, and by the
  constructor-order source-text case; it is NOT caught by anything the driver's unit cases run (they cannot construct the constructor), and the same case's control leg shows why it
  matters (a registry whose ids are attached after the load hashes differently from checkpoint 0 of the pin the unmodified app recorded). `X104` (the editor's demo scene built
  after the load) is caught by the pin and by the text and by NO corpus line (a packaged game never builds it); `X110` (a `--scene` ignored in the editor) likewise.
- **Held by spelling alone, and equivalent in behaviour** (no gate that runs anything can tell them from the original, and said so): `X103` (the two pointers are published
  after the load instead of before it: nothing reads either while a scene loads, so no trace, hash or case moves), `X112` (the two independent `insert_or_assign` calls in the other
  order) and `X117` (Play before the manager adopts the scene: `AdoptLoaded` logs nothing and Play reads nothing the manager holds). Each is failed by the order case, which reads the
  constructor, `PublishContext` and `LoadStartupWorld` statement by statement.
- **Held by spelling alone and NOT equivalent: a finding.** `X109` (the load is handed `--scene`'s path, so a game whose scene comes from `game.manifest` and which is run with
  no `--scene` starts in an empty world) and `X111` (the constructor acts on the answer: a scene that did not load throws, where the app logs "Falling back to the built-in scene."
  and goes on to Play) change what the engine did and no standing gate ran either at C5, because every launch of every script, the corpus and the fixtures passes `--scene` and a scene
  that exists. They are distinguishable by hand (`manual-X109-X111.txt`): a packaged game with `"StartupScene": "assets/scenes/MainScene.scene"` in its `game.manifest` and no
  `--scene` prints `[SupersonicApp] Loaded 18 entities from assets/scenes/MainScene.scene.` on the clean build and nothing of the kind on `X109`'s; `--scene` naming a file that is not
  there exits 0 on the clean build (with the fall back announced and Play entered) and 1 on `X111`'s. A standing gate for both needs two more corpus lines (a manifest-only scene and a
  missing one), recorded from the OLD tree, which is not this stage's to add (the corpus and its base are frozen): the handoff lists the two commands. [C7: both are now held, as a tool and not as corpus lines, by `tools/verify-startup-paths.sh` in `tools/check.sh frames` (P1 for X109, P2 for X111; the C7 table below), measured once on the old binary and held to its lines and exit status, with controls.]
- **Caught by behaviour in `test_simdriver` alone** (unmodified checkout, from 1 check up): `X113` and `X114` (the two pointers, one at a time: 30 and 108 checks, and the corpus moves 2
  and 27 lines because scripts read them), `X115` and `X116` (the frame's close publishing both, the driver attaching the ids: 2 and 1), `X118` to `X126` (the moved function's own
  statements: Play skipped 9, the adoption dropped 2, a failed load adopted 1, the fall back not announced 1, the message under another category 4, the startup attaching the ids itself
  1 (the control leg: with Attach inside, "attached after the load" is no longer another world), `attempted` never set 116, `started` reading the load 5, a game with no scene reporting a
  failure 2). The corpus moves for `X118` (29 lines) and `X122` (29: the category is in the stdout the compare reads) and for no other of the group, so these rows are what hold the
  moved function's answers, its log lines and the manager's adoption, which no corpus line reads.
- **`ScriptPluginPath`** (`X127` to `X130`): the beside-the-executable leg is held by the unit case in every tree and by the corpus (its host finds `GameScripts` only that way: `X128` and
  `X130` move all 29 lines); the working-directory legs (`X127` Debug before Release, `X129` an empty path for none) are held by the unit case ONLY where no plugin is beside the test binary
  (the third column: 1 and 1; in the full tree, with the copy the build makes, the second column: 0 and 0) and by the source-text case in every tree.
- **Rewritten**: `X118` and `X119` did not build under `-Werror` the first time (the parameter or local they stopped reading is an unused-variable error), and were rewritten with a `(void)` of
  the parameter; the patches here are the rewritten ones.

THE SWEEP (`c4-sweep.py`, run with `--targets` on the three functions this stage made, 25 single-line statements: `python3 c4-sweep.py <scratch worktree> <unmodified checkout> <out>
--targets "src/core/SimulationDriver.cpp:void SimulationDriver::PublishContext(,src/core/StartupWorld.cpp:StartupWorldResult LoadStartupWorld(,src/core/ScriptPluginPath.cpp:std::string
ScriptPluginPath("`, with no plugin beside the scratch tree's test binary so that the working-directory legs are reachable): 25 single-line statements in the three functions (`/home/user/hu17-base/evidence-c5/c5-sweep.txt`, about 12 minutes on four CPUs): 12 do not build without the statement (an unused parameter or an undeclared name under `-Werror`; the two that matter, the `Play` call and the adoption, are `X118` and `X119` above, rewritten to build), and of the 13 that do, **10 fail the suite on behaviour alone**, from an unmodified checkout (9 by assertion, from 1 check (the working-directory leg of `ScriptPluginPath`) to 119 (`result.loaded = loaded;`); one by a CRASH: without the load itself the 62 worlds start empty and an old case, C4's probe of a child under an interpolated parent, takes a `TransformComponent` of an entity that is not there and segfaults after 373 failures, which is a failure and no verdict, and the probe's unguarded `get` is C4's to harden, not this move's), 2 are the platform names of the plugin that Linux does not compile (`GameScripts.dll` and `GameScripts.dylib`: nothing to delete here; the source-text case now reads all three names, so that a mutated one fails it on this platform), and 1 is the log line of a `Play` that failed (`SUPERSONIC_LOG_ERROR(...) << started.message`), which is unreachable and so an EQUIVALENT mutant: `PlayMode::Play` fails only when `SceneSerializer::SerializeSnapshot` returns an empty string, which `writeScene` never does; it is held by the text only, and kept as the old text had it. The sweep deletes single-line statements; the multi-line edits are the patches above.

THE FLOORS, shown (`floor-controls.txt`): the startup case taken out of the driver-only list fails the floor by name (578 checks of at least 614), the constructor-order case taken out of the source-text list likewise (155 of at least 177), and one more than each count fails both (the floors are exact).

THE FLOORS after C5's fix pass: the driver-only floor is 616, not 614, because the plugin path's case joined the list (it was in neither list: it made 2 checks in a tree with a
plugin beside the test binary and 5 in one without, and nothing counted them, so its call could be dropped from `runTests()` and the suite stayed green: shown on the unfixed suite, 1524
checks, 0 failures, `evidence-c5fix/f1-before-call-dropped.txt`). It reports its legs in ONE check now and makes two checks in every tree, 1526 in the whole suite whether or not a plugin is
beside the binary (it was 1526 and 1529). Its call dropped fails the floor by name ("the driver-only cases made 614 checks (at least 616 are expected: a case was dropped from the list, or lost
checks)", `f1-after-call-dropped.txt`), and one more than the count fails it too (616 exactly, `evidence-c5fix`). `X127` to `X130` were re-run through the reshaped case from a main-worktree
build (`f1-mutants-x127-x130-rerun.txt`): the same failing-check counts as the table, 1 / 0 / 1, 2 / 1 / 1, 1 / 0 / 1 and 2 / 1 / 1.

`c5-lift-diff.py` exited 0 whatever it printed, with the expected numbers only in prose. It now exits 0 only for a move (the statement counts of each function, nothing removed, the added
lines exactly the five of the result) and 1 with the reason after `REFUSED:` otherwise, and `--control` plants three edits in memory (a changed argument, a deleted statement, a statement
slipped in beside the five) and exits 0 only if each is refused (`f8-lift-diff-control.txt`: all three refused; the finding's own scratch-copy scenario, `f8-lift-diff-planted-scratch.txt`,
exits 1). `c4-lift-diff.py` had the same gap and now holds the per-function counts of removed and added lines (4 and 4 in all) and exits 1 when they differ (a planted `Alpha()` to `0.0f`:
exit 1; the real tree: exit 0 with the output it always had).

## C6: the headless host (`c6-` patches, `c6-sweep.py`, `tools/verify-headless-exit-table.sh`)

The `c6-` patches apply to the commit "HU17 C6 (3 of 4)" (the one that adds `main`'s branch, `verify-replay.sh --headless` and the proof runs; `git log --oneline --grep 'HU17 C6 (3 of 4)'`)
and, because they edit `src/` only, to the commit after it, which changes no file of `src/`. There are eighty-four. The card assigns H-a to H-f to this stage; the others are the
stage's own: `A` (the app's refusal), `C` (the recording's tick count), `E` (the exit statuses and the mains), `L` (the loop, the host's own functions and the guard), `LI`
(`LoadInPlace`), `O` (the order and the destruction of the host), `P` (the parser's block), `R` (the refusals after parsing) and `V` (the verdict and the result line). They were run on a scratch
worktree of that commit (`/tmp/hu17-mut-c6`, an unmodified checkout beside it, `/tmp/hu17-mut-c6-clean`, both removed), each patch one edit at a time on the unmodified tree, through:

- `test_simdriver` twice: with the mutated text in the working directory (its source-text cases read it, so every wiring mutant fails one), and from the unmodified checkout (BEHAVIOUR ONLY:
  the same binary, so only a world or a driver-only case can fail); `test_launchoptions`, `test_hotreload` and `test_replay` from the build's `tests/` folder;
- where no suite failed, `tools/verify-replay.sh --headless --exe build/SupersonicHeadless --expect-checkpoints 0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0`
  and `tools/verify-headless-exit-table.sh build` (`--engine` for the patches that edit the mains and the app's refusal); and for those, `tools/verify-failed-start.sh --exe build/SupersonicEngine --forward-host
  build/tests/replay_stall_host` under `xvfb-run -a` (that leg needs a display for its second half: without one it passes the mutant that moves `main`'s routing, which is how the first rerun of E12 read).

**THE SAMPLE PLUGIN MUST BE BESIDE THE TEST BINARY.** The first run of all eighty-four was in a tree whose `build/tests/` had no `GameScripts` (the build copies it there only with the target `sim_trace_host_plugin`),
so the cases that need the plugin said `NOT CHECKED` and ran nothing, which made every verdict below "caught by a suite that never ran the plugin cases": a lesser claim than it read as. It was found when the sweep of the host's own
constructor was read (two statements, `RegisterBuiltInScripts` and `LoadInPlace`, were held by nothing, and the reason was that the case which reaches them had not run). The eighteen patches that nothing but a source-text case or a
process-level gate had caught (A1, A2, A4, E10, E11, E12, H-f2, L11, LI8, O2 to O9, R3) were then rerun with the plugin beside the binary, and the table below is the rerun's for them and the first run's for the other sixty-six (a patch that a behaviour case caught
without the plugin cases is caught by it with them: more cases run, none fewer). The sweeps below were run with the plugin beside the test binary, against the cases of the commit before the ones they asked for were written; the notes after them say which rows were taken again.

Replay one in a scratch worktree, never in the working tree:

```bash
git worktree add --detach /tmp/hu17-mut-c6 <the C6 (3 of 4) commit>
git worktree add --detach /tmp/hu17-mut-c6-clean <the same commit>
cd /tmp/hu17-mut-c6
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON
cmake --build build --parallel 4 --target SupersonicEngine SupersonicHeadless GameScripts sim_trace_host_plugin test_simdriver test_launchoptions test_hotreload test_replay headless_probe_host replay_stall_host
git apply /path/to/docs/planning/2026-11-29-hu17-mutants/c6-E1-diverged-exits-zero.patch
cmake --build build --parallel 4 --target SupersonicEngine SupersonicHeadless test_simdriver test_launchoptions test_hotreload test_replay headless_probe_host replay_stall_host
./build/tests/test_simdriver                              # source text of the mutated tree: the working directory is the tree
(cd /tmp/hu17-mut-c6-clean && /tmp/hu17-mut-c6/build/tests/test_simdriver)    # behaviour only
(cd build/tests && ./test_launchoptions && ./test_hotreload && ./test_replay)
bash tools/verify-replay.sh --headless --exe build/SupersonicHeadless --expect-checkpoints 0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0
bash tools/verify-headless-exit-table.sh build --engine
xvfb-run -a bash tools/verify-failed-start.sh --exe build/SupersonicEngine --forward-host build/tests/replay_stall_host
git worktree remove --force /tmp/hu17-mut-c6 /tmp/hu17-mut-c6-clean
```

`c6-make-mutants.py` writes the patches from the C6 sources (it asserts that each edit applies once and, for the ones that must not change a build, that it does), `c6-run-mutant.sh` is the loop above for one
patch and `c6-table.py` reads its verdicts; the two have the paths of the box they were made on (`/tmp/hu17-mut-c6`, `/tmp/c6-patches`, `/home/user/hu17-base/evidence-c6`), which a reader changes at the top.

| Patch | The bug | What caught it (suites by name; `simdriver (source text)` = the case read the mutated source, `simdriver (behaviour)` = the same binary run from an unmodified checkout, so only a world or a driver-only case can fail; the number is the failing checks) |
|---|---|---|
| `c6-A1-app-refusal-removed.patch` | A1: app refusal removed | test_simdriver (source text) (simdriver=3); also `verify-failed-start.sh --forward-host` FAILS (the app starts and finds no display); the exit table passes |
| `c6-A2-app-refusal-after-the-job-system.patch` | A2: app refusal after the job system | test_simdriver (source text) (simdriver=2); spelling ALONE: the forwarding leg and the exit table pass (a member shuts the job system down when a constructor throws, so there is no hang to see) |
| `c6-A3-app-refusal-says-it-for-every-run.patch` | A3: app refusal says it for every run | test_launchoptions (launchoptions=2) |
| `c6-A4-app-refusal-after-the-log-line.patch` | A4: app refusal after the log line | test_simdriver (source text) (simdriver=2); spelling ALONE: the forwarding leg and the exit table pass |
| `c6-C1-recording-tick-count-is-zero.patch` | C1: recording tick count is zero | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=1 simdriver=1) |
| `c6-E1-diverged-exits-zero.patch` | E1: diverged exits zero | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout), test_launchoptions (simdriver=3 simdriver=3 launchoptions=1) |
| `c6-E10-main-returns-one-for-a-refused-line.patch` | E10: main returns one for a refused line | the exit-table script (4 rows). At C6 caught by NO standing gate; since C7 the script is `tools/verify-headless-exit-table.sh`, a step of `tools/check.sh headless` |
| `c6-E11-main-has-no-headless-branch.patch` | E11: main has no headless branch | the exit-table script (1 row: SupersonicEngine --headless then reaches the app's refusal and exits 1). At C6 caught by NO standing gate; since C7 a step of `tools/check.sh headless` |
| `c6-E12-main-routes-after-the-log-sink.patch` | E12: main routes after the log sink | the exit-table script's log-file row only, which was added for it (at C6 caught by NO standing gate; since C7 a step of `tools/check.sh headless`). The first run read this patch as caught by the forwarding leg of `verify-failed-start.sh` (an exit 5 from the leg's second half); that leg cannot see this main (the forwarding host is a main of its own and the second half starts the engine without `--headless`), it passes the patch on every rerun and six runs of it on the unmodified engine, and the first failure is unexplained and not credited |
| `c6-E2-stalled-exits-zero.patch` | E2: stalled exits zero | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout), test_launchoptions (simdriver=1 simdriver=1 launchoptions=1) |
| `c6-E3-short-exits-zero.patch` | E3: short exits zero | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout), test_launchoptions (simdriver=3 simdriver=3 launchoptions=1) |
| `c6-E4-refusal-exits-one.patch` | E4: refusal exits one | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=6 simdriver=6) |
| `c6-E5-fatal-exits-one.patch` | E5: fatal exits one | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=4 simdriver=4) |
| `c6-E6-unknown-exception-exits-one.patch` | E6: unknown exception exits one | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=1 simdriver=1) |
| `c6-E7-usage-error-exit-always-one.patch` | E7: usage error exit always one | test_launchoptions (launchoptions=5) |
| `c6-E8-usage-error-exit-always-two.patch` | E8: usage error exit always two | test_launchoptions (launchoptions=9) |
| `c6-E9-usage-error-exit-matches-a-prefix.patch` | E9: usage error exit matches a prefix | test_launchoptions (launchoptions=1) |
| `c6-H-a-no-window-unfocus.patch` | H: a no window unfocus | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=3 simdriver=2) |
| `c6-H-b-live-devices-not-ignored.patch` | H: b live devices not ignored | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=2 simdriver=1) |
| `c6-H-c-view-published-before-tick-1.patch` | H: c view published before tick 1 | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=1 simdriver=1) |
| `c6-H-d-attach-after-the-load.patch` | H: d attach after the load | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=8 simdriver=7) |
| `c6-H-e-play-skipped.patch` | H: e play skipped | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=11 simdriver=9) |
| `c6-H-f-stops-after-the-frame-in-which-the-recording-ran-out.patch` | H: f stops after the frame in which the recording ran out | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=5 simdriver=3) |
| `c6-H-f2-exhaustion-tested-after-the-frame-with-the-same-rule.patch` | H: f2 exhaustion tested after the frame with the same rule | test_simdriver (source text) (simdriver=2); EQUIVALENT in behaviour: testing after a frame is testing at the top of the next one; held by spelling (the loop case) only |
| `c6-L1-the-rule-is-greater-than.patch` | L1: the rule is greater than | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout), test_replay |
| `c6-L10-no-guard.patch` | L10: no guard | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=3 simdriver=3) |
| `c6-L11-the-guard-is-a-later-member.patch` | L11: the guard is a later member | test_simdriver (source text) (simdriver=1); spelling alone: the guard's return when a constructor throws is held by the case that refuses a scene, which passes either way here |
| `c6-L2-one-frame-too-many-with-frames.patch` | L2: one frame too many with frames | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=29 simdriver=28) |
| `c6-L3-the-step-ignores-the-options.patch` | L3: the step ignores the options | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=2 simdriver=2) |
| `c6-L4-run-frames-ignores-the-quit-latch.patch` | L4: run frames ignores the quit latch | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=2 simdriver=2) |
| `c6-L5-run-until-asks-after-the-frame.patch` | L5: run until asks after the frame | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=2 simdriver=2) |
| `c6-L6-run-until-ignores-the-quit-latch.patch` | L6: run until ignores the quit latch | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=1 simdriver=1) |
| `c6-L7-the-virtual-view-ignores-window.patch` | L7: the virtual view ignores window | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=3 simdriver=2) |
| `c6-L8-publish-context-not-called.patch` | L8: publish context not called | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=4 simdriver=2) |
| `c6-L9-the-guard-is-not-given-back.patch` | L9: the guard is not given back | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) |
| `c6-LI1-load-in-place-writes-a-copy.patch` | LI1: load in place writes a copy | test_hotreload (hotreload=5) |
| `c6-LI2-poll-reloads-after-load-in-place.patch` | LI2: poll reloads after load in place | test_hotreload (hotreload=1) |
| `c6-LI3-load-in-place-skips-the-gate.patch` | LI3: load in place skips the gate | test_hotreload (hotreload=9) |
| `c6-LI4-load-in-place-deletes-the-plugin-at-unload.patch` | LI4: load in place deletes the plugin at unload | test_simdriver (source text), test_hotreload (simdriver=4) |
| `c6-LI5-load-in-place-registers-nothing.patch` | LI5: load in place registers nothing | test_hotreload (hotreload=7) |
| `c6-LI6-the-first-load-in-place-unloads-first.patch` | LI6: the first load in place unloads first | test_hotreload (hotreload=1) |
| `c6-LI7-a-missing-plugin-counts-as-an-attempt.patch` | LI7: a missing plugin counts as an attempt | test_hotreload (hotreload=1) |
| `c6-LI8-a-refused-plugin-is-not-closed.patch` | LI8: a refused plugin is not closed | test_hotreload (hotreload=1); caught by NOTHING in the first run and so called equivalent (a refused library stays mapped and no number moves); the sweep showed the statement unheld, and `testLoadInPlaceSaysWhatItDidAndGivesBackWhatItOpened` now asks the process whether the module is still mapped (`RTLD_NOLOAD`; Windows `GetModuleHandleA`, written and not run) |
| `c6-LI9-the-copying-path-forgets-its-copy.patch` | LI9: the copying path forgets its copy | test_hotreload (hotreload=1) |
| `c6-O1-session-set-up-before-the-load.patch` | O1: session set up before the load | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=5 simdriver=4) |
| `c6-O2-publish-context-after-the-load.patch` | O2: publish context after the load | test_simdriver (source text) (simdriver=1); spelling alone, and EQUIVALENT in behaviour (C5's X103: nothing reads either pointer while a scene loads) |
| `c6-O3-plugin-before-the-built-in-scripts.patch` | O3: plugin before the built in scripts | test_simdriver (source text) (simdriver=1); SPELLING ALONE, and not for want of a reason that nothing could see it: `ScriptRegistry::Register` is last-wins by name, so a plugin that registers a built-in's name (a game's `RotatorScript`) makes the order observable, and the sample plugin shares no name with a built-in one, which is why no case here can see it. A behaviour case needs a host pointed at a plugin that overrides a built-in's name, and the host loads only `ScriptPluginPath()` (beside the executable, where the build's plugin sits): the C6 review's suggestion was weighed and not taken, the gap is disclosed here, and the rule it rests on (the later registration wins) is `ScriptRegistry`'s own |
| `c6-O4-bindings-after-the-load.patch` | O4: bindings after the load | test_simdriver (source text) (simdriver=1); spelling alone: no scene a case builds binds an action before the host does |
| `c6-O5-devices-answered-after-the-load.patch` | O5: devices answered after the load | test_simdriver (source text) (simdriver=1); spelling alone: the load reads no device |
| `c6-O6-asset-scan-after-the-load.patch` | O6: asset scan after the load | test_simdriver (source text) (simdriver=1); spelling alone: the scan only logs and reads sidecars |
| `c6-O7-the-plugin-is-watched-not-loaded-in-place.patch` | O7: the plugin is watched not loaded in place | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=4 simdriver=1); caught by behaviour only with the sample plugin beside the test binary (the host then writes a `.loaded` copy beside it) |
| `c6-O8-registry-cleared-before-the-layers-detach.patch` | O8: registry cleared before the layers detach | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=2 simdriver=1); caught by behaviour only since the detach case: a layer that reads the world and the tracker's pointer in `OnDetach` (the first run, with no such case, held it by spelling alone) |
| `c6-O9-the-tracker-pointer-is-left-in-the-context.patch` | O9: the tracker pointer is left in the context | test_simdriver (source text) (simdriver=1); spelling alone: a registry that dies with its host holds the pointer harmlessly |
| `c6-P1-max-fps-is-not-refused.patch` | P1: max fps is not refused | test_launchoptions (launchoptions=4) |
| `c6-P2-present-is-not-refused.patch` | P2: present is not refused | test_launchoptions (launchoptions=4) |
| `c6-P3-debug-draw-joints-alone-is-not-refused.patch` | P3: debug draw joints alone is not refused | test_launchoptions (launchoptions=4) |
| `c6-P4-the-message-names-one-flag.patch` | P4: the message names one flag | test_launchoptions (launchoptions=28) |
| `c6-P5-no-fixed-step-is-implied.patch` | P5: no fixed step is implied | test_launchoptions (launchoptions=2) |
| `c6-P6-a-given-step-is-overwritten.patch` | P6: a given step is overwritten | test_launchoptions (launchoptions=2) |
| `c6-P7-record-needs-no-frames.patch` | P7: record needs no frames | test_launchoptions (launchoptions=1) |
| `c6-P8-frames-zero-is-accepted.patch` | P8: frames zero is accepted | test_launchoptions (launchoptions=9) |
| `c6-P9-the-block-comes-after-the-present-checks.patch` | P9: the block comes after the present checks | test_launchoptions (launchoptions=2) |
| `c6-R1-nothing-attempted-is-not-refused.patch` | R1: nothing attempted is not refused | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=2 simdriver=1) |
| `c6-R10-record-without-frames-is-not-refused-by-the-verb.patch` | R10: record without frames is not refused by the verb | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=1 simdriver=1) |
| `c6-R2-a-scene-that-did-not-load-is-not-refused.patch` | R2: a scene that did not load is not refused | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=6 simdriver=5) |
| `c6-R3-a-play-that-failed-is-not-refused.patch` | R3: a play that failed is not refused | test_simdriver (source text) (simdriver=1); spelling ALONE: `PlayMode::Play` fails only when `SerializeSnapshot` returns an empty string, which no world a case can build does |
| `c6-R4-an-unregistered-script-is-not-refused.patch` | R4: an unregistered script is not refused | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=5 simdriver=5) |
| `c6-R5-an-unreadable-replay-is-not-refused.patch` | R5: an unreadable replay is not refused | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=4 simdriver=4) |
| `c6-R6-a-replay-with-no-tick-is-not-refused.patch` | R6: a replay with no tick is not refused | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=4 simdriver=4) |
| `c6-R7-an-unwritable-record-path-is-not-refused-before-the-run.patch` | R7: an unwritable record path is not refused before the run | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=1 simdriver=1) |
| `c6-R8-the-record-probe-leaves-its-file.patch` | R8: the record probe leaves its file | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=1 simdriver=1) |
| `c6-R9-a-programmatic-run-with-no-end-is-not-refused.patch` | R9: a programmatic run with no end is not refused | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout); caught as a HANG: the run has no end, and the suite does not return (stopped by hand after three minutes; ctest's 300-second TIMEOUT is what stops it) |
| `c6-V1-the-hash-printed-is-the-tick.patch` | V1: the hash printed is the tick | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=5 simdriver=4) |
| `c6-V10-a-prefix-is-short.patch` | V10: a prefix is short | test_launchoptions (launchoptions=1) |
| `c6-V11-short-needs-the-frames-to-be-fewer-or-equal.patch` | V11: short needs the frames to be fewer or equal | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout), test_launchoptions (simdriver=1 simdriver=1 launchoptions=1) |
| `c6-V12-the-cut-short-note-is-always-empty.patch` | V12: the cut short note is always empty | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout), test_launchoptions (simdriver=1 simdriver=1 launchoptions=2) |
| `c6-V13-the-cut-short-note-names-the-wrong-range.patch` | V13: the cut short note names the wrong range | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout), test_launchoptions (simdriver=1 simdriver=1 launchoptions=1) |
| `c6-V2-the-hash-is-upper-case.patch` | V2: the hash is upper case | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout), test_launchoptions (simdriver=4 simdriver=4 launchoptions=2) |
| `c6-V3-the-hash-is-not-padded.patch` | V3: the hash is not padded | test_launchoptions (launchoptions=1) |
| `c6-V4-frames-printed-are-the-frames-asked-for.patch` | V4: frames printed are the frames asked for | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=1 simdriver=1) |
| `c6-V5-the-recorded-count-is-always-the-replays.patch` | V5: the recorded count is always the replays | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=1 simdriver=1) |
| `c6-V6-the-step-is-printed-with-six-digits.patch` | V6: the step is printed with six digits | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout), test_launchoptions (simdriver=1 simdriver=1 launchoptions=2) |
| `c6-V8-stalled-before-diverged.patch` | V8: stalled before diverged | test_launchoptions (launchoptions=1) |
| `c6-V9-a-stalled-run-reads-as-short.patch` | V9: a stalled run reads as short | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout), test_launchoptions (simdriver=2 simdriver=2 launchoptions=1) |

What the table says, in the groups the patches fall into:

- **The card's six.** H-a (the window never unfocused), H-b (live devices not ignored), H-c (the view published before tick 1), H-d (`EntityIds::Attach` after the load: eight checks fail, MainScene's checkpoint 0 among them) and H-e (Play skipped)
  are each caught by `test_simdriver` BEHAVIOUR, 1 to 11 checks. **H-f needed rewriting.** The card's wording, "test replay exhaustion after the frame", written as a test AFTER the frame with the same rule is EQUIVALENT (testing after frame k
  is testing at the top of frame k+1): `c6-H-f2`, which only the loop's source-text case sees. The bug the card means is stopping after the frame IN WHICH the recording ran out, one frame too late (`c6-H-f`): the extra frame draws the
  current pose, and `testHeadlessStopsAtTheTopOfTheLoopWhenTheReplayEnds` sees the divergence of the interpolated world's final checkpoint by behaviour.
- **Every exit status of `RunHeadless` and of the parser is caught by a unit case** (E1 to E9: diverged, stalled and short exiting 0, a refusal, a fatal error and an unknown exception exiting 1, `UsageErrorExit` returning 1, 2 or matching
  a prefix). **The mains are the exception**: E10 (`main` returning 1 for a refused line), E11 (the headless branch missing) and E12 (the branch after the log sink) were caught by NO standing gate at C6, only by the exit-table script run with `--engine`
  (E12 by its log-file row alone, which was added for it); C7 promoted it to `tools/verify-headless-exit-table.sh`, a standing step of `tools/check.sh headless`. The first run credited E12 to `tools/check.sh frames`'s forwarding leg; that credit is WITHDRAWN (the leg runs a main of its own, `replay_stall_host`'s, and starts the engine
  without `--headless`: it passes the patch on every rerun, and six runs on the unmodified engine passed too, so the one failure seen is unexplained and not credited). [C7: that gate is `tools/check.sh headless`'s exit-table step, and E10 to E12 are re-run against it in the C7 section below.]
- **The app's refusal.** A1 (removed) is failed by the source-text case and by the forwarding leg (the app starts and finds no display); A2 (after the job system) and A4 (after the log line) are held by SPELLING ALONE, since a member shuts the
  job system down when a constructor throws, so there is no hang to see, and nothing reads the log line's place; A3 (the sentence said for every run) by `test_launchoptions`.
- **Every refusal after parsing is caught by behaviour** except R3 (a `Play` that failed: `PlayMode::Play` fails only for an empty snapshot, which no world a case can build produces) and R9 (a programmatic run with no frames and no
  replay), which is caught as a HANG: the run has no end, and ctest's 300-second `TIMEOUT` is what stops it (stopped by hand after three minutes here).
- **The order and the destruction of the constructor** (O1 to O9): O1 (the session before the load), O7 (the plugin watched and not loaded in place: the plugin's folder gains a copy) and O8 (the registry cleared before the layers detach) are caught by
  behaviour; O2 to O6 and O9 (the pointers, the plugin before the built-ins, the bindings, the devices, the asset scan, the tracker's pointer left in the context) are held by SPELLING ALONE, each with a reason: nothing reads what they move (O2 is
  C5's X103 again). L9, L10 and L11 (the guard not given back, no guard, the guard a later member): the first two are caught by behaviour, L11 by spelling.
- **Gaps the mutants showed in this stage's own cases, closed.** P3 (`--debug-draw joints` alone not refused: the case tried only `contacts`; now `colliders`, `joints` and `all`), P9 (the headless block placed after the `--present` checks:
  `--headless --present vsync,uncapped --frames 5` is told about a frame count and not about `--headless`) and R10 (the verb's `--record needs --frames` guard, reachable only by a caller that gives a recording and a replay).
  Two first versions did not test what they said (A3 and R8 did not build under `-Werror`; O6 and P9 moved nothing) and were rewritten.
- **Caught by NOTHING: none now.** LI8 (a refused plugin's library is not closed) was called equivalent after the first run (a mapping leaks and no number a suite reads moves); the sweep showed its statement unheld, and
  `testLoadInPlaceSaysWhatItDidAndGivesBackWhatItOpened` now asks the process whether the module is still mapped (`RTLD_NOLOAD`), so `test_hotreload` fails it (the LI8 row). The one EQUIVALENT patch is H-f2 (the replay's end tested
  after the frame with the same rule), which only the loop's source-text case sees.
- **`LoadInPlace`** (LI1 to LI9): writing a copy, polling after it, skipping the gate, deleting the plugin at unload, registering nothing, unloading first, counting a missing plugin as an attempt and the copying path forgetting its copy are each
  caught by `test_hotreload` (1 to 9 checks); LI4 also by `test_simdriver`.
- **The verdict and the line** (V1 to V13, C1): the hash printed as the tick, upper case, not padded, the frames printed as the frames asked for, the recorded count always the replay's, the step with six digits, a stalled run read as short, a
  prefix read as short, the note empty or naming the wrong range, stalled before diverged: each caught by `test_launchoptions` (the pure functions' cases), by `test_simdriver`, or by both.

THE SWEEP, SimulationHost (`c6-sweep.py`, with the plugin beside the test binary, the host's twelve functions, `c6-sweep.txt`): 70 statements: 38 do not build without the statement; of the 32 that do, 26 fail a suite on BEHAVIOUR (test_simdriver from an unmodified checkout, or another suite), 4 only on the source text, 2 fail nothing, 0 unparsed

THE SWEEP, the rest (`c6-sweep-b.txt`: `HeadlessRun.cpp`'s six functions, `HotReloadEngine::LoadInPlace`, `checkOpened` and `announceLoaded`, the two pure functions of `LaunchOptions`, `RecordingSession::ReplayExhausted`): 127 statements: 53 do not build without the statement; of the 74 that do, 67 fail a suite on BEHAVIOUR (test_simdriver from an unmodified checkout, or another suite), 0 only on the source text, 7 fail nothing, 0 unparsed

What the sweep of SimulationHost did not catch by behaviour:

```

== HELD BY SPELLING ALONE
  src/core/SimulationHost.cpp:135  throw HeadlessRefusal("the world did not start (Play): " + world.started.message);
  src/core/SimulationHost.cpp:191  m_registry.clear();
  src/core/SimulationHost.cpp:192  m_registry.ctx().erase<ContactTracker*>();
  src/core/SimulationHost.cpp:193  m_registry.ctx().erase<SceneManager*>();

== FAIL NOTHING
  src/core/SimulationHost.cpp:65  SUPERSONIC_LOG_INFO("SimulationHost") << "Packaged game: assets resolve from " << AssetRoot().string();
  src/core/SimulationHost.cpp:79  break;
```

What the sweep of the others did not catch by behaviour:

```

== FAIL NOTHING
  src/core/HeadlessRun.cpp:95  (void)options;
  src/core/HeadlessRun.cpp:96  (void)manifest;
  src/core/HeadlessRun.cpp:97  (void)attach;
  src/core/HeadlessRun.cpp:98  err << "[Headless] refused: --headless is not supported where the window is the platform's (this build has no desktop window system)" << std::endl;
  src/core/HeadlessRun.cpp:99  return 2;
  src/core/HotReloadEngine.cpp:146  m_failureIsPermanent = false;
  src/core/HotReloadEngine.cpp:269  host.opaque = this;
```

Together the two sweeps made 197 single-line statements in 24 functions: 91 do not build without the statement (an unused variable under `-Werror`, a name read afterwards, a missing return), 106 do, and of those 93 fail a
suite on BEHAVIOUR (`test_simdriver` from an unmodified checkout, or one of the three suites that read no source), 4 only on the source text and 9 fail nothing. What is not held by behaviour, each with its reason:

- **Held by spelling alone, four, all in the host's constructor and destructor.** `SimulationHost.cpp:135` (`world.started.ok` becoming a refusal: `PlayMode::Play` fails only for an empty snapshot, which no world a case can build produces; it is the
  same statement as mutant R3), and `:191` to `:193` (the destructor's `m_registry.clear()` and the two `erase<>` of the context's pointers: the registry dies with the host a statement later, and nothing can read it between; the
  layers-first order, which a layer CAN see in `OnDetach`, is held by behaviour).
- **Fail nothing, nine: seven that cannot be reached and two that are unobservable.** `SimulationHost.cpp:65` (the log line for a packaged folder: it needs `assets/shaders` beside the executable, which a test binary has not) and `:79` (the
  `break;` of the last case of a `switch`, which falls off its end either way); `HeadlessRun.cpp:95` to `:99` (the branch of a build with no desktop window system, not compiled here and said so in the code), `HotReloadEngine.cpp:146`
  (`m_failureIsPermanent = false` in a path whose only readers are `Poll` and `WatchPlugin`, which a plugin opened in place never reaches) and `:269` (`host.opaque = this`, which `registerScriptThunk` ignores by name: it is the field's courtesy to a
  plugin that asks for it).
- **The sweeps found gaps in this stage's own cases, and each is closed by a case that was written AFTER the statement was seen to be unheld** (so these are not failing-first; the rows above were taken before them and each was re-taken after).
  First sweep of the host, with no plugin beside the test binary: `Input::LoadDefaultBindings` (the first of the host's calls that nothing held: the ctx case now checks that `Jump` and `MoveX` exist after the constructor), the separator of the
  names of two unregistered scripts (`:150`), `create_directories` of a record path's parent (`:173`: a recording into folders that do not exist yet is not refused and is written), the host's destructor detaching the layers while the registry
  still holds the world (`:190`), and the game-manifest start (the asset root anchored once, said once, in the host's category; the built-in scripts registered, `:68`). Two more statements of that sweep, `RegisterBuiltInScripts` and `LoadInPlace`
  (`:98` and `:99`), read "held by nothing" for a reason that was not the host's: the plugin cases had not run. Sweep of the rest: the two `imbue(std::locale::classic())` of the line and the note (`HeadlessRun.cpp:54` and `:64`: a global locale
  that groups its thousands and has a comma for a decimal point is installed around both, in `test_launchoptions`), `RunHeadless` finding at the end that the recording could not be written (`:127` and `:128`: a directory is made where the file is to go,
  after the constructor's probe), and in `LoadInPlace` the log line for a plugin that is not there (`HotReloadEngine.cpp:141`), the status and the error line of a file that is not a library at all (`:151` to `:153`: the case writes one), the error line of a
  refused plugin (`:158`), a second call unloading the first (`:163`), the line that says a plugin loaded, with its count (`:276`) and the refused library being closed (`:360`, which is mutant LI8: the process's own table of mapped modules is asked).
- **How the sweeps were run.** Both with the plugin beside the test binary, with the suites rebuilt per statement, against the cases of the commit before the ones listed above were added and the floors of `test_simdriver` at 750, 225 and 1638 (lower than
  the exact numbers they were later set to, so a statement whose removal only lost checks could not fail the floor and be counted as caught). The host's sweep and the first 44 statements of the other (through `HeadlessRun.cpp:120`) were run at a 300-second timeout per suite, the rest of it at 60 (`--timeout`: a normal
  run of `test_simdriver` is about a second; a mutant that never ends, like removing the loop's `++frame`, took five minutes a suite at the first setting), and the rows of the statements the new cases were written for were re-taken at the end
  (`--reuse-rows`). A row that reads "no summary (crash or timeout)" counts as a failure: the suite aborted on an uncaught exception (`SimulationHost.cpp:99`: the plugin's scenes then throw `HeadlessRefusal` out of a case that expects a run, and the process terminates after its first failed checks; `HotReloadEngine.cpp:153`: a null handle is handed on and the suite dies of a segmentation fault) or never ended (the loop's statements). The first sweep run of
  `HeadlessRun.cpp` and the files after it was read wrongly by its own table (a suite prints `NOT CHECKED` lines that begin with its name, and the grep for the summary matched them): `c6-sweep.py` now matches the summary line only, and
  `c6-sweep-summary.py` counts a statement as held by behaviour when any suite that reads no source fails, which its first version did not (it called twelve statements of `HotReloadEngine.cpp` "spelling alone" when `test_hotreload` held them).


## C6's fix pass: the mutants and the sweeps of what it wrote (30 November 2026)

`c6-make-mutants.py` writes 107 patches now: the stage's 84 and 23 `c6fix-*`. **Six of the stage's no longer applied to the code the pass changed** (`c6-L3`, `c6-O8`, `c6-O9`, `c6-R4`, `c6-R9`, `c6-V1`: their context moved, or their text did) and were regenerated for the same bugs (L3 now removes `m_step = m_options.fixedDelta;` inside the step's block, O8 moves `m_registry.clear()` above the destructor's try); all 107 apply to the tip. `c6-run-mutant.sh` takes `WT`, `CLEAN`, `PATCHES`, `EVIDENCE` and `SUITE_TIMEOUT` from the environment (the pass used `/tmp/hu17-mut-c6fix`, `/tmp/hu17-mut-c6fix-clean`, `/tmp/c6fix-patches`, `evidence-c6fix/mutants` and `mutants2`, and 45 seconds for S1b, whose bug is a run that never ends) and, for a `c6fix-K*` patch, also runs `c6fix-skip-control.sh`, `ctest` over the two suites and `ninja -t query tests/test_simdriver`. Two runs: the first on the commit before the cases the sweeps asked for (`mutants/`), the second on the tip (`mutants2/`, the table below; the K patches are from the first, whose tree already held the harness).

| Patch | The bug | What caught it |
|---|---|---|
| `c6fix-D1-run-headless-does-not-detach.patch` | D1: RunHeadless does not detach | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=3 simdriver=2) |
| `c6fix-D2-detach-before-the-hash-is-read.patch` | D2: Detach before the hash is read | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=2 simdriver=1) (it was held by the order case's spelling ALONE until `testTheHashOnTheResultLineIsTheWorldBeforeTheLayersDetach`: a layer whose OnDetach only reads leaves the hash as it was) |
| `c6fix-D3-the-destructor-does-not-catch.patch` | D3: the destructor does not catch | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout); the suite ABORTS (`terminate`): no summary line |
| `c6fix-D4-the-flag-is-set-after-the-call.patch` | D4: the flag is set after the call | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=5 simdriver=4) |
| `c6fix-D5-detach-asks-again-on-a-second-call.patch` | D5: Detach asks again on a second call | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=5 simdriver=4) |
| `c6fix-G1-a-disabled-script-is-refused.patch` | G1: a disabled script is refused | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=4 simdriver=3) |
| `c6fix-G2-an-enabled-script-is-skipped-and-a-disabled-one-refused.patch` | G2: an enabled script is skipped and a disabled one refused | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=12 simdriver=11) |
| `c6fix-G3-a-lone-name-is-said-twice.patch` | G3: a lone name is said twice | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=1 simdriver=1) |
| `c6fix-H1-the-out-reference-above-the-platform-branch.patch` | H1: the out reference above the platform branch | caught by NOTHING that runs; caught by NO test and no gate that runs: only `c6-nonglfw-probe.sh` fails it (g++ and clang++ `-Wunused-variable`), and that is a probe, since nothing on a desktop compiles the branch |
| `c6fix-K1-a-suite-with-a-leg-not-run-ends-zero.patch` | K1: a suite with a leg not run ends 0 | `c6fix-skip-control.sh` alone (four rows fail); ctest sees a pass |
| `c6fix-K2-not-checked-counts-no-check.patch` | K2: notChecked counts no check | `c6fix-skip-control.sh` (four rows) and ctest (test_hotreload ran 115 checks against the floor of 116) |
| `c6fix-K3-a-failure-is-hidden-by-the-skip.patch` | K3: a failure is hidden by the skip | `c6fix-skip-control.sh`'s harness row "a failure beats a skip" ALONE: no suite of the engine has both a failure and a leg that did not run |
| `c6fix-K4-hotreload-has-no-skip-return-code.patch` | K4: test_hotreload has no SKIP_RETURN_CODE | ctest alone, as root (exit 77 is then a failure) |
| `c6fix-K5-simdriver-does-not-depend-on-the-plugin-copy.patch` | K5: test_simdriver does not depend on the plugin copy | the build graph (`ninja -t query tests/test_simdriver` no longer lists `sim_trace_host_plugin`) |
| `c6fix-K6-the-floor-of-test-hotreload-is-eight-again.patch` | K6: the floor of test_hotreload is eight again | caught by NOTHING, by its nature: a floor is read only when a case is dropped, and "never lower one" is a review rule (the raised floors' controls are `evidence-c6fix/f3-floors.txt`) |
| `c6fix-M1-import-assets-after-the-parse-refusal.patch` | M1: --import-assets after the parse refusal | exit-table; the exit table (`--import-assets` alone says whose it is) |
| `c6fix-M2-help-exits-one.patch` | M2: --help exits one | exit-table |
| `c6fix-M3-a-refused-line-falls-through-to-the-run.patch` | M3: a refused line falls through to the run | exit-table; the exit table, by the row the sweep of `main()` asked for (`--scene S --frames 5 --bogus` must not run the scene) |
| `c6fix-M4-import-assets-exits-one.patch` | M4: --import-assets exits one | exit-table |
| `c6fix-S1-a-step-of-one-second-is-refused.patch` | S1: a step of one second is refused | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=1 simdriver=1) |
| `c6fix-S1b-a-step-has-no-upper-bound.patch` | S1b: a step has no upper bound | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout); the endless-replay leg HANGS (no summary line within the 45 s the run was given) |
| `c6fix-S2-a-negative-or-nan-step-is-the-default.patch` | S2: a negative or NaN step is the default | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=5 simdriver=5) |
| `c6fix-S3-no-step-given-is-refused.patch` | S3: no step given is refused | test_simdriver (source text), test_simdriver (behaviour, unmodified checkout) (simdriver=1 simdriver=1) |

What the table says:

- **Two patches nothing that runs catches, and each is said.** H1 (the declaration of the output stream back above the platform's-window branch) is caught by `c6-nonglfw-probe.sh` alone; K6 (a floor lowered again) by nothing, by its nature. Everything else in the fix pass's list is caught by a standing gate or by a control script written for the purpose, K1 to K3 by the control script alone.
- **D2 moved from spelling to behaviour** (the order case only read the function's text; a layer whose `OnDetach` moves every transform now shows a hash read after the detach).
- **K3 shows a hole of the harness's own kind**: no suite of the engine ends with both a failure and a leg that did not run, so "a failure beats a skip" had no case; `c6fix-skip-control.sh` builds four tiny suites from the header of the tree under test (a clean run, a skipped leg, a failure beside a skipped leg, a short count beside one) and reads their statuses.
- **The sweep of `SupersonicHeadless`'s `main()`** (`c6fix-main-sweep.py`, the exit table as the judge, `evidence-c6fix/f4-main-sweep.txt`): eight statements compile without; the first run found ONE held by nothing (`return UsageErrorExit(count, args.data());`: with it gone a refused command line whose earlier flags were good fell through to `RunHeadless` and ran the scene), a row was added for exactly that, and all eight are caught by one to eighteen rows. The control (the file as it is) is every row held.
- **The sweep of the new and changed statements of the host** (`c6-sweep.py --only` and `--targets`, `evidence-c6fix/c6fix-sweep.txt`, the plugin beside the test binary): 18 statements, 2 do not build without (`std::ostringstream said;`, the `const ScriptComponent& script` reference), 13 are held by behaviour (the destructor's `Detach();` and its two log lines, `Detach`'s three statements, the step block's `imbue`, `<<`, `throw` and `m_step =`, the disabled-script `continue`, the list of names, and `RunHeadless`'s `host.Detach();`), and 3 by the source text alone (`m_registry.clear();` and the two `erase<>` of the destructor, as before: nothing can read between the statement and the registry's death). Reading the new statements against the cases, BEFORE this sweep was run, showed the two log lines and the number and the locale of the step's sentence held by nothing; the cases that hold them were written first (`test_simdriver` 1783 to 1788 checks, not failing first) and the sweep, run on the tip, confirms each statement held; it was not run before them, so "would have been unheld" is by reading.

## C7: the permanent gates (`c7-` patches, `c7-make-mutants.py`, `c7-run-mutant.sh`)

C7 builds gates, not engine: no file of `src/` changes, so these patches are not of the gates' code but of the THING EACH GATE GUARDS (the headless program's link, the plugin folder, the frame the
headless host runs, a CMake default a game relies on, the two startup paths), and each says which standing step of `tools/check.sh` is meant to catch it. The gates' own failure modes (a comparison
that cannot tell two traces apart, a table that passes a program that does nothing, a poller that cannot see a file) are shown by the CONTROLS that run inside them (`selftest-modes`, `tools/verify-headless-exit-table.sh --selftest`,
the link check's controls, the two-process leg's controls, the startup paths' controls), not by these patches. `c7-` patches apply to any commit of this branch from "HU17 C6 fix pass (5 of 5)" on; `c7-make-mutants.py <folder>` writes
them from a clean checkout (each edit asserted to apply exactly once) and `c7-run-mutant.sh <patch> <step>` runs one against one standing step in a scratch worktree with this checkout's tools copied over its own:

```bash
git worktree add --detach /tmp/hu17-mut-c7 <the commit under test>
cd /tmp/hu17-mut-c7 && cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build --parallel 4 --target SupersonicHeadless SupersonicEngine GameScripts sim_trace_host sim_trace_headless headless_probe_host replay_stall_host test_simdriver
python3 /path/to/c7-make-mutants.py /tmp/c7-patches            # in the clean worktree: writes c7-L1 ... c7-S4
cd /path/to/the/checkout && for step in headless; do bash docs/planning/2026-11-29-hu17-mutants/c7-run-mutant.sh /tmp/c7-patches/c7-L1-headless-needs-libvulkan.patch $step; done
git worktree remove --force /tmp/hu17-mut-c7
```

`WT` (default `/tmp/hu17-mut-c7`) and `EVIDENCE` override the paths. The runner builds nothing itself: `tools/check.sh <step>` run in the worktree builds what the step needs (so a mutant that does not build is `BUILD-FAIL`),
under `SUPERSONIC_REQUIRE_DISPLAY=1`. Every run below was made on the box that measured the rest (GCC 13.3, lavapipe under Xvfb, four CPUs); the logs are in `/home/user/hu17-base/evidence-c7/mutants/<patch>/<step>.txt`, outside git.

| Patch | What it breaks | Step that must catch it | Result |
|---|---|---|---|
| `c7-L1-headless-needs-libvulkan.patch` | `SupersonicHeadless` linked with `-Wl,--no-as-needed vulkan`: DT_NEEDED names `libvulkan.so.1` | `headless`, the link check, sub-check (1) | CAUGHT by (1) alone: `FAIL (1) SupersonicHeadless NEEDS a library the headless run must not: libvulkan.so.1` |
| `c7-L2-headless-references-a-vk-symbol.patch` | `main` takes the address of a weak, undefined `vkCreateInstance` | `headless`, sub-check (2) | CAUGHT by (2) alone: `w vkCreateInstance` (a WEAK undefined symbol counts, which is what the planted control shows) |
| `c7-L3a-headless-defines-a-glfw-symbol.patch` | `main`'s file defines `glfwInit` | `headless`, sub-check (3) | CAUGHT by (3) alone: `glfwInit` (GLFW is static, so a pulled-in object DEFINES its symbols and `nm -u` never lists them) |
| `c7-L3b-headless-defines-supersonic-window.patch` | `main`'s file defines `Supersonic::Window::Probe()` | `headless`, sub-check (3) | CAUGHT by (3) alone: `Supersonic::Window::Probe()` |
| `c7-L4-header-includes-the-renderer.patch` | `core/SimulationHost.hpp` includes `renderer/VulkanContext.hpp`; it compiles and links as before, nothing uses it | `headless`, sub-check (4) | CAUGHT by (4) alone: `src/renderer/VulkanContext.hpp /usr/include/vulkan/vulkan.hpp ...` (the engine's own folder first; with `-MM` the system `vulkan.hpp` would not have been listed at all) |
| `c6-O7-the-plugin-is-watched-not-loaded-in-place.patch` (C6's) | the host loads the plugin through `WatchPlugin`, which copies it beside itself | `headless`, the two-process leg | CAUGHT: `a *.loaded* or *.staged file appeared beside the plugin in 221 polls (the first: GameScripts.loaded1.so.staged)` |
| `c7-T2-the-hash-depends-on-the-process.patch` | the result line's hash is XORed with the process id | `headless`, the two-process leg | CAUGHT, by the leg's control (c) first, whose premise (one run twice has one hash) the patch breaks: `CONTROL BROKEN: (c) the same 100 frames twice differ`. The leg's own comparison is the same `same_hash` function the control shows can fail on 100 against 101 frames |
| `c6-E10-main-returns-one-for-a-refused-line.patch`, `c6-E11-main-has-no-headless-branch.patch`, `c6-E12-main-routes-after-the-log-sink.patch` (C6's) | the mains' exit status, the branch and the log sink | `headless`, the exit table | each CAUGHT, which at C6 only the by-hand script was: `FAIL 2 SupersonicEngine --headless --bogus: exit 1 (wanted 2)`; `FAIL 0 SupersonicEngine --headless runs the same: exit 1 (wanted 0)`; `FAIL 0 SupersonicEngine --headless writes no log file beside the executable: exit 0, log file there: yes` |
| `c6-H-d-attach-after-the-load.patch` (C6's) | `EntityIds::Attach` after the startup load | `headless`, the pins | CAUGHT: `The recorded checkpoints are not the pinned ones` (all four of MainScene's moved, the first included: `0:406f7f32fe5928a4` for `0:4b4f6070b2b09b25`) |
| `c1-X1-no-final-compare.patch` (C1's) | `RecordingSession::Finish` without its final compare | `headless`: both runs of verify-replay's last-checkpoint control; `corpus`: the cross-mode controls | CAUGHT in `headless` by `A corrupted checkpoint replayed CLEANLY`; in `corpus` by K16a's designed non-zero exit (the headless half), and, with the K lines out of the way (`modes --only K1,K4`), by the cross-mode control: `the windowed recording with its last checkpoint (tick 180) corrupted was not caught by the headless replay at that tick (exit 0)` |
| `c7-R1-runframe-does-not-interpolate.patch` | `RunFrame` without `Interpolate()` | `headless` (K11 pins) and `corpus` | CAUGHT by BOTH: the pin of K11b's drawn-pose final checkpoint moves (`The recorded checkpoints are not the pinned ones`; in `corpus`, `FAIL K11a: the checkpoints are not the pinned ones`) |
| `c7-R2-runframe-has-no-second-transform-pass.patch` | `RunFrame` without its second `ResolveWorldTransforms()` (M17's shape, in the headless frame) | `corpus` | **NOT CAUGHT by `headless`** (no pin sees the cache after a load); CAUGHT by `corpus`: `a trace column other than vp and asp differs in 2 row(s), the first: line 58 wm` (K13) and 191 rows of `hash16,wm` of K22, the two lines that load a scene |
| `c7-R3-runframe-never-publishes-the-virtual-view.patch` | `RunFrame` without `PublishVirtualViewport` | `corpus` (`--view-must-match`, the Linux default) | **NOT CAUGHT by `headless`**; CAUGHT by `corpus`: `vp and asp ... DIFFERENT: vp in 3486 F row(s) of 24 line(s)` and `modes: --view-must-match, and vp or asp differ`. With `SUPERSONIC_CORPUS_VIEW=report` the same run is REPORTED and exits 0, by design |
| `c7-R4-runframe-updates-the-layers-before-interpolating.patch` | `RunFrame` calls `UpdateLayers` before `Interpolate` (M15's shape) | `corpus` | **NOT CAUGHT by `headless`**; CAUGHT by `corpus`: `a trace column other than vp and asp differs in 120 row(s), the first: line 4 hash16,drawn` (K11a to d, K12, K16a: every line with an interpolated entity) |
| `c6-H-a-no-window-unfocus.patch` (C6's) | the host never calls `SetWindowFocused(false)` | `corpus` | **NOT CAUGHT**, and said: the trace's `cur` column reads `Input::EffectiveCursorMode()`, which is Normal in both programs whatever the focus flag says unless a game asks for another mode, and no corpus world does. `test_simdriver` holds it (C6). Not a corpus gap to close without a world that locks the pointer |
| `c6-H-b-live-devices-not-ignored.patch` (C6's) | the host does not call `Input::IgnoreLiveDevices(true)` | `corpus` | CAUGHT: `a trace column other than vp and asp differs in 180 row(s), the first: line 3 ptr` (the pointer is read from the machine, not (-1, -1)) |
| `c7-S1-headless-is-on-for-a-game.patch` | `SUPERSONIC_BUILD_HEADLESS` defaults ON for a subproject | `options`, the subproject leg | CAUGHT: `SUBPROJECT PROBE: SUPERSONIC_BUILD_HEADLESS is ON in a subproject build` |
| `c7-S2-the-editor-is-on-for-a-game.patch` | `SUPERSONIC_BUILD_EDITOR` defaults ON | `options` | CAUGHT: `SUBPROJECT PROBE: the engine as a subproject made the target SupersonicEngine, which a game gets only when it asks for it` |
| `c7-S3-the-engine-suites-are-on-for-a-game.patch` | `SUPERSONIC_BUILD_TESTS` defaults ON | `options` | CAUGHT: `SUBPROJECT PROBE: the engine as a subproject made the target test_simdriver, which a game gets only when it asks for it` |
| `c7-S4-headless-needs-the-suites.patch` | `SupersonicHeadless` is built only with the suites | `options` | CAUGHT: `options built no SupersonicHeadless with SUPERSONIC_BUILD_TESTS=OFF and SUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF` (a first version of that check tested for the FILE, a stale binary passed it, and the later `asked` configure caught the patch for the wrong reason; the check now asks the build tool for the target by name) |
| `c5-X109-load-called-with-the-options-scene.patch` (C5's) | the load is handed `--scene`'s path, not the manifest's | `frames`, `tools/verify-startup-paths.sh` | CAUGHT, which at C5 nothing was: `FAIL P1: no "[SupersonicApp] Loaded 18 entities from assets/scenes/MainScene.scene.": a game whose scene is named only by game.manifest did not start in it` |
| `c5-X111-the-answer-is-acted-on.patch` (C5's) | the constructor throws on a load that failed | `frames`, `tools/verify-startup-paths.sh` | CAUGHT, likewise: `FAIL P2: exit 1, the unmodified app exited 0 (a scene that does not load is logged and the run goes on)` |

What the table says, and what it does not:

- **Every gate that was built to catch something caught it, and the three that `headless` cannot see are the ones `corpus` is for**: R2 (a missing transform pass after a load), R3 (a view never published) and R4 (the layers before the interpolation) change nothing a pin reads, so `headless` (which is the pins) cannot see them.
  `corpus` sees all three by comparing the windowed run with the headless one, which is how the runs above caught them (the windowed host, which the patches do not touch, is the other side). **With a base given, the headless set's comparison with the OLD binary's traces reads them too**
  (the headless set is compared on trace, recording and exit, and those traces carry the `wm` and `vp`/`asp` columns the mutants change): measured in the C7 fix pass with `modes --headless-only --base /home/user/hu17-base/corpus-base --only K1,K10,K11a,K11b,K11c,K11d,K12,K13,K16a,K22`
  (`evidence-c7fix/rmut/`), R2 differs in the trace of K13 and K22, R3 in the trace of K1, K10, K11a to d, K12, K13, K16a and K22 (and the recording of K1, K10, K11a to d and K12), R4 in the trace of K11a to d, K12 and K16a. The first version of this sentence said no old-binary trace read them, which was
  true of the windowed set (the patches do not touch the windowed host) and false of the headless one, and the run that credited them used no base.
- **One patch is not caught and is said**: H-a (the focus flag). The trace holds no world that asks for a locked or confined pointer, so `cur` is Normal either way; `test_simdriver` is its catcher, and a corpus line that locks the pointer would have to be added to a corpus that is frozen.
- **Two catches are not the gate's own judgement**: T2 is caught by the two-process leg's control (c), and X1's first catch in `corpus` is a corpus line's designed exit status (K16a), not the cross-mode control, which needed the K lines out of the way to be shown (`--only K1,K4`).
- **The first run of the mutants found four defects of the gates themselves**, each fixed in the commit after it was found: sub-check (4) matched `/src/renderer/` against paths already written from the root and passed vacuously (its own control found it before any mutant); `selftest-modes` control 6 took its view lines from the host and broke
  for the wrong reason on R3; `modes` exited 141 (SIGPIPE from a `| head` under `pipefail`) instead of 1 when vp or asp differed; and the mutant runner's `set -e` lost five verdicts and its subproject trees kept the previous mutant's cached option default (S2 to S4 were first "caught" by S1's cache). **That last one was fixed in the wrong place**: the runner then deleted the trees, so S1 to S3 read CAUGHT, while `tools/check.sh options` itself kept its trees and was blind to them on any machine that had run it once (a reviewer re-ran S2 on a tree kept from a clean run: exit 0). See "The C7 fix pass" below.
- **A finding the link check made on its own**, with no patch: linked by Clang 18, the three headless test programs NEEDED `libvulkan.so.1` and `libasound.so.2` (they relied on Ubuntu's GCC passing `--as-needed`); `tests/CMakeLists.txt` now gives them the flag `SupersonicHeadless` has. The patch that would show it, removing the flag, changes nothing under GCC on Ubuntu (an EQUIVALENT mutant there) and is caught by `CXX=clang++-18 tools/verify-headless-link.sh <a Clang tree>`.
- **What no patch here shows**: `tools/verify-replay.ps1 -Headless` (written, not run), the link check on a platform other than Linux (NOT CHECKED there), and the windowed engine control of the two-process leg on a box with no display (NOT CHECKED, said, and a failure of `tools/check.sh headless` under `SUPERSONIC_REQUIRE_DISPLAY=1` since the C7 fix pass).

## C7's fix pass: the gates' own defects (`c7fix-hostile-gates.sh`, `c7fix-S5`, 30 November 2026)

Three reviewers read the C7 gates (`d70e99e..c25bbf1`) and found fourteen distinct points (the card's "C7's review and its fix pass" lists them). Every one that was about a gate that could not fail was fixed by making it able to, and each fix is shown against the gate as C7 shipped it. Nothing in `src/` changed, so no mutant of the engine's own code is new; what is new is **hostile inputs** (a program or a tree the gate must refuse) and one mutant patch.

**Hostile inputs** (`c7fix-hostile-gates.sh <build tree> [--old-rev c25bbf1]`, 16 seconds, Linux; it runs each input against the old gate, extracted from the revision, and against this checkout's, and exits 0 only when the old one PASSES and the new one FAILS):

| id | the input | what the old gate said | what the new one says |
|---|---|---|---|
| A | a `SupersonicHeadless` that copies the plugin to `GameScripts.loaded1.so` and removes it before it execs the real program (a hardened shadow copy, between two polls) | `two-process leg: passed` (8 runs of 8; the reviewer saw 5 of 6) | `FAIL the folder's modification and change times moved while the runs ran` (6 of 6), by control (a2)'s own premise |
| B | a leg run beside a plugin that does not load (the host logs `failed to load` and exits 0 with a hash) | `passed` | `FAIL run 1 did not load the plugin` (and `CONTROL BROKEN (c)` when every run, controls included, is beside the bad plugin) |
| C | a stripped `SupersonicHeadless` (`nm` prints `no symbols`) | `link check: passed, and every control held` | `FAIL (2) ... nm -u lists no symbol ... stripped` and `FAIL (3) ... no defined main` |
| D | two programs that print the packaged-game line, write no trace and exit 0, on the corpus line K2 | `K2 identical 0 trace row(s)`, `vp and asp ... EQUAL in every F row` | `K2 DIFFERENT 0 trace row(s)`, `both traces are EMPTY`, `NOT COMPARED` |

**The mutants of the pass** (each run in `/tmp/hu17-mut-c7`, a scratch worktree at `c25bbf1` with this checkout's tools and `tests/subproject` copied over it, by `c7-run-mutant.sh`, which no longer deletes the subproject trees: they are KEPT from one mutant to the next, so a mutant is read as an owner's second run reads it; `evidence-c7fix/mutants-run.txt`):

| patch | what it breaks | step | verdict (new gate, kept trees) |
|---|---|---|---|
| `c7-S1-headless-is-on-for-a-game.patch` | `SUPERSONIC_BUILD_HEADLESS` defaults ON for a subproject | `options` | CAUGHT: `SUBPROJECT PROBE: SUPERSONIC_BUILD_HEADLESS is ON in a subproject build` |
| `c7-S2-the-editor-is-on-for-a-game.patch` | `SUPERSONIC_BUILD_EDITOR` defaults ON | `options` | CAUGHT: `SUBPROJECT PROBE: the engine as a subproject made the target` (from the main tree's configure, not the control's) |
| `c7-S3-the-engine-suites-are-on-for-a-game.patch` | `SUPERSONIC_BUILD_TESTS` defaults ON | `options` | CAUGHT: the same words |
| `c7-S4-headless-needs-the-suites.patch` | `SupersonicHeadless` built only with the suites | `options` | CAUGHT: `options built no SupersonicHeadless with SUPERSONIC_BUILD_TESTS=OFF and SUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF` |
| `c7fix-S5-the-probe-suite-is-not-registered.patch` (new) | `supersonic_add_test` builds the suite and never `add_test`s it | `options` | CAUGHT: `Errors while running CTest`, exit 8 (`--no-tests=error`) |
| `c7-T2-the-hash-depends-on-the-process.patch` | the result hash XORed with the process id | `headless` | CAUGHT by control (c): `CONTROL BROKEN: (c) the same 100 frames twice differ` |
| `c7-L1` to `c7-L4` (five patches) | the link check's four sub-checks, one patch each | `headless` | each CAUGHT by its own sub-check and no other: `(1) ... libvulkan.so.1`, `(2) ... w vkCreateInstance`, `(3) ... glfwInit`, `(3) ... Supersonic::Window::Probe()`, `(4) ... src/renderer/VulkanContext.hpp` |
| `c6-E10`, `c6-E11`, `c6-E12` | the mains' exit status, branch and log sink | `headless`, the exit table | each CAUGHT, as before: `exit 1 (wanted 2)`, `exit 1 (wanted 0); stdout lacks 'result=ok'`, `log file there: yes` |

R1 to R4 were not re-run against `check.sh corpus` (`modes` changed in two places the R patches do not reach: the empty-trace refusal and the packaged-line exemption, both covered by `selftest-modes`); R2 to R4 were re-measured against the OLD binary's traces on the headless set, which is new (`evidence-c7fix/rmut/summary.txt`): R2 differs in K13 and K22, R3 in K1, K10, K11a to d, K12, K13, K16a and K22, R4 in K11a to d, K12 and K16a.

**The old gate against a kept tree** (`evidence-c7fix/S2-against-old-gate-stale-tree.txt`, `evidence-c7fix/S5-against-old-gate.txt`): the shipped `tools/check.sh options` with S2 applied (the editor defaulting ON) on trees left by a clean run **ended exit 0**; the first reading of S1 to S3 as CAUGHT was the runner deleting the trees. The shipped gate with S5 applied (the probe suite built and never registered) on the same kept trees **ended exit 0**, with `No tests were found!!!` in its log (`S5-against-old-gate.txt`): `ctest --test-dir` exits 0 when it finds nothing. The new gate fails it with exit 8.

**What the table does not show.** `c7-make-mutants.py` does not write S5 (it is a hand-made `git diff` of `cmake/SupersonicTesting.cmake`); the exit-table `--selftest`'s hang control and the link check's stripped control are held by their own controls and have no patch; the two-process leg's REQUIRE_DISPLAY failure and the bash 3.2 and macOS forms (`stat -f`, `gtimeout`, the guarded expansions) were NOT RUN (no such box).

## C8: the tick's step names (`c8-` patches, `c8-make-mutants.py`, `c8-run-mutant.sh`, 30 November 2026)

C8 writes documents, and its one gate is the check that holds a document to the code: the table of ARCHITECTURE.md 8f ("the tick's twenty steps") against the driver's source,
`tools/verify-tick-steps.sh`, which `tools/check.sh docs` runs with its own `--selftest` (seventeen controls on copies in a scratch folder since the C8 fix pass; eight before it). These patches are not of that tool:
they are nine ways for the TABLE and the SOURCE to stop saying the same thing (D1 to D5 the first gate's, D6 to D9 the holes the C8 review found in it), each made in a scratch worktree of the commit under test and run against `tools/check.sh docs`
(no build: the step reads text). `c8-make-mutants.py <worktree> <folder>` writes them from a clean checkout (each edit asserted to apply once) and `c8-run-mutant.sh <patch>`
runs one (D2 and D5 are written against the table as the fix pass left it, so a worktree of an earlier commit does not take them):

```bash
git worktree add --detach /tmp/hu17-mut-c8 <the commit under test>
python3 -I docs/planning/2026-11-29-hu17-mutants/c8-make-mutants.py /tmp/hu17-mut-c8 /tmp/c8-patches
for p in /tmp/c8-patches/c8-D*.patch; do bash docs/planning/2026-11-29-hu17-mutants/c8-run-mutant.sh $p; done
git worktree remove --force /tmp/hu17-mut-c8
```

| Patch | What it breaks | Result (`tools/check.sh docs`, exit 1 each) |
|---|---|---|
| `c8-D1-the-source-moves-scripts-above-layers.patch` | the SOURCE moves the `scripts` statement above the `layers` one (the edit a card about the tick makes on purpose, made without the table) | CAUGHT: `step 'scripts': the statement ScriptEngine::Update(m_p.registry, gameTick); (line 194) is ABOVE the one quoted for 'tracker' (line 244)` |
| `c8-D2-the-table-loses-the-tracker-row.patch` | the TABLE loses the `tracker` row | CAUGHT: `step 'tracker' has 0 row(s) ... (exactly one is required)` |
| `c8-D3-the-source-renames-an-anchored-statement.patch` | the SOURCE renames the statement `input-end` quotes (`Input::EndReplayedTick();`) | CAUGHT: `step 'input-end': the statement Input::EndReplayedTick(); is not in SimulationDriver::Simulate` |
| `c8-D4-the-source-repeats-an-anchored-statement.patch` | the SOURCE repeats `m_p.pacer.EndTick();`, so the `pace` row's quote names two lines and so neither | CAUGHT: `step 'pace': the statement m_p.pacer.EndTick(); is on 2 lines (275 276)` |
| `c8-D5-the-table-swaps-two-rows.patch` | the TABLE has the `layers` and `tracker` rows swapped | CAUGHT: `the rows are in this order: ... sprites tracker contacts-fold debug-contacts layers scripts ...` |
| `c8-D6-the-source-disables-a-step-in-a-block-comment.patch` | the SOURCE disables `Input::EndReplayedTick();` as `/* Input::EndReplayedTick(); */` | the first gate: **NOT CAUGHT (exit 0)**; the fixed one CAUGHT: `step 'input-end': the statement Input::EndReplayedTick(); is not in SimulationDriver::Simulate` |
| `c8-D7-the-source-leaves-a-statement-in-a-trailing-comment.patch` | the SOURCE replaces that statement and keeps it in `// Input::EndReplayedTick();` after another one | the first gate: **NOT CAUGHT**; the fixed one CAUGHT, the same line |
| `c8-D8-the-source-disables-a-step-with-if-0.patch` | the SOURCE wraps `ScriptEngine::ApplyPendingCommands(...)` in `#if 0` | the first gate: **NOT CAUGHT**; the fixed one CAUGHT: `step 'commands': the statement ScriptEngine::ApplyPendingCommands(m_p.registry); is not in SimulationDriver::Simulate` |
| `c8-D9-the-source-gains-a-step-no-row-quotes.patch` | the SOURCE gains `NewSystem::Update(m_p.registry, gameTick);` between two steps, a twenty-first step the table has no row for | the first gate: **NOT CAUGHT**; the fixed one CAUGHT: `the statement at line 275 NewSystem::Update(...) is in the tick's loop and in no row's quoted statements` |

**The C8 review's four holes (D6 to D9), the order they were done in.** The seventeen controls were written before the check was changed, and the eight new ones that must fail printed `CONTROL BROKEN` against the first check
(`evidence-c8fix/01-selftest-before-the-fix.txt`: a block comment, a block comment of several lines, a trailing comment, `#if 0`, a statement no row quotes, a string holding comment openers, no section 8f, and the
table-shaped row elsewhere in the document that has to PASS). D6 to D9 were then run against the first gate's script (`git show a48a70d:tools/verify-tick-steps.sh`, in a worktree carrying each patch) and against the fixed one, with the
same result as the controls: four NOT CAUGHT, then four CAUGHT (`evidence-c8fix/07-c8-mutants-old-gate.txt` and `07-c8-mutants.txt`). Three things the gate still does not read, said in its header, 8f and AGENTS: meaning (`if (false)` over a statement
passes), a statement added INSIDE a step's own block (the substep loop, the profile scopes: the row describes it, the check does not read it), and the coupling the review also found, that S1's "tracker before layers" has to move `contacts-fold`
with it (the tracker is fed the list that step completes): the `tracker` and `contacts-fold` rows now say so in prose, and only the order of the rows and of the statements is checked.

**The runner's guard.** `c8-run-mutant.sh` resets its worktree between patches (`git checkout -- .`, `git clean -fd -- tools`), and `WT` is documented as overridable, so pointing it at the working checkout discarded uncommitted changes and
deleted untracked files under `tools/`. It refuses now, with exit 2 and before touching anything, a `WT` that is the checkout the script is in, a folder inside some other checkout, a folder that is no checkout and one that is not there, and
its evidence folder defaults to `<WT>.evidence` instead of a path of this machine. `c8fix-runner-guard-probe.sh [runner]` makes a throwaway clone of the repository (the real checkout is never a `WT` in it), plants an uncommitted change and an
untracked file, and runs the runner at each of those four, then at a real linked worktree, which has to be accepted (a guard that refuses everything is no guard). Against the runner as it was (`git show a48a70d:docs/planning/2026-11-29-hu17-mutants/c8-run-mutant.sh`)
it prints `FAILED: WT is the checkout itself (... planted work LOST)` and three more `FAILED` lines; against the fixed one, five `held`. The runners of C6 and C7 (`c6-run-mutant.sh`, `c7-run-mutant.sh`) reset their worktrees the same way and
have no such guard: they are outside the range of that review and unchanged.

What this does not show, and says: the gate reads the SPELLING and the ORDER of statements and never what they mean (a step whose function changed while its statement did not passes), and
`tests/test_simdriver.cpp` (`driverPhases`, with C3's and C4's mutants) is what holds the order by source text and by behaviour; D1, D3 and D4 also fail that suite. The first run of the
tool's own `--selftest` reported CONTROL BROKEN for the swapped rows: the check took the rows by name and never read their order in the document, so a table with two rows swapped passed;
it compares the order of the rows now (D5 is that case on the real table). Logs: `/home/user/hu17-base/evidence-c8/mutants/` and `03-c8-mutants.txt`, outside git.

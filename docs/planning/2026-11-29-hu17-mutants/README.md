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


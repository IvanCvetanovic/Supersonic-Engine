# HU17 mutants

Each `.patch` here is one deliberate bug, made as a source edit of the HU17 commit named in its file name's stage
(`c1-` patches apply to the commit that moves the recording session, "HU17 C1: RecordingSession"), so that the owner can
replay what the card's "As built (running)" says caught it (or did not). A gate that cannot fail proves nothing, and a
mutant that no gate catches is a finding.

`c1-` patches apply to the commit "HU17 C1: RecordingSession" and `c2-` patches to the commit "HU17 C2: FrameTiming" (the one that
moves the frame delta; `git log --oneline --grep 'HU17 C2: FrameTiming'`).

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


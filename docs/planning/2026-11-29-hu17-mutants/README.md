# HU17 mutants

Each `.patch` here is one deliberate bug, made as a source edit of the HU17 commit named in its file name's stage
(`c1-` patches apply to the commit that moves the recording session, "HU17 C1: RecordingSession"), so that the owner can
replay what the card's "As built (running)" says caught it (or did not). A gate that cannot fail proves nothing, and a
mutant that no gate catches is a finding.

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

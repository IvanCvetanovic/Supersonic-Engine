# S17 step 5, held: the final checkpoint from the authoritative pose

Step 5 of S17 asks for the final checkpoint of a recording to be taken from authoritative state, so that a recording of an
interpolated world no longer depends on the last frame's alpha (H3) and a replay run past its end no longer diverges at the
final checkpoint (H7). The item's own rule for it: write the failing test first, run `tools/check.sh replay` and the corpus
compare BEFORE changing the checkpoint code, and if the fix would move any pinned replay value or any corpus trace,
recording or exit column, **do not land it**. It moves seven of them, so it is not landed. This directory keeps everything
needed to land it in one sitting if the owner decides to, outside the build and outside the suites.

Nothing in this directory is compiled, run by `ctest`, or read by `tools/check.sh`.

| File | What it is |
|---|---|
| `step5-failing-test.patch` | `git apply`-able diff of `tests/test_simdriver.cpp`: `testTheFinalCheckpointOfAnInterpolatedWorldDoesNotDependOnTheLastFramesAlpha`. Records `kMainScene` through a `SimulationHost` with every entity interpolated, at a frame time that changes every frame (1/60, 1/45, 1/90, 1/30, 1/144, 1/22, 1/75, 1/50 s, 150 frames), then replays the file under `--fixed-step` 1/60 and requires `code == 0` and `result == ok`. |
| `step5-fix.patch` | `git apply`-able diff of `src/`: `InterpolationSystem::RestoreAuthoritative(registry)` (BeginTick's restore of the authoritative `current*` over the transform, and of the camera pose, without BeginTick's other work) called at the top of `RecordingSession::Finish`, before either side's `StateHash::Compute`. Eleven added lines. |

The test is left out of `tests/` because the harness has no expected-failure mechanism: a suite that is red on purpose would
read as a failure to every gate, and a test written to pass against today's behaviour would pin the hazard it is about.

## The test fails today (the failing-first run)

Against the tree at `4358fb2` (steps 1 to 4 in, no checkpoint change), `test_simdriver` with the patch applied: 1959 checks,
1 failure.

```
Replay diverged at tick 190: expected 2349458019848415589, got 14772935201901832582
[Headless] scene=assets/scenes/MainScene.scene step=0.0166666675 frames=190 ticks=190 recorded=190 hash=cd04024bb738e986 result=diverged
```

That is the hazard in its plainest form: a world nobody edited, the same ticks, the same inputs, and the replay disagrees
only because the recording's last frame was drawn at an alpha the replay's last frame did not have.

## The baselines taken before the checkpoint code was touched

On `4358fb2`, with the held test applied (it fails, as above) and nothing else changed:

* `SUPERSONIC_REQUIRE_DISPLAY=1 SUPERSONIC_REQUIRE_DEVICE=1 JOBS=2 bash tools/check.sh replay`: exit 0, every pin as recorded, both
  corrupted-checkpoint controls caught, the seed, stall and hold probes pass.
* `xvfb-run -a bash tools/verify-sim-corpus.sh compare --base /home/user/corpus-base-w1 --host build-check/release/tests/sim_trace_host --files trace,recording.replay,exit`:
  the two runs of the build byte-identical (29 lines, 70 files), every file of every line identical to the base, `compare: identical.`

So steps 2 to 4 moved no pin. Only this step does.

## What the fix moves (the experiment: `step5-fix.patch` applied, everything rebuilt, then reverted)

`compare` against the base, files `trace,recording.replay,exit`; every line not listed is identical.

| Corpus line | What it is | Column | Old (the base, and the pin in `tests/trace/corpus.txt`) | New |
|---|---|---|---|---|
| K11a | MainScene, `interp:*`, step 0.04 | final checkpoint, tick 287 | `5ad917664ecb9e2a` | `f53110626d660e0e` |
| K11b | MainScene, `interp:*`, 1/60 | final checkpoint, tick 120 | `dc4a67859e950593` | `a2a03d74d31e2069` |
| K11c | RandomWalk, `interp:*`, step 0.04 | final checkpoint, tick 287 | `f15c249421da6486` | `0cf8dd6dbe44e09b` |
| K11d | RandomWalk, `interp:*`, 1/60 | final checkpoint, tick 120 | `5cc1cf55bf80b724` | `9aeeb8985b0e3984` |
| K12 | driver_parented, `interp:parent`, step 0.04 | final checkpoint, tick 287 | `6bebd6f7cb43fb22` | `90d01406ccc295e8` |
| K16a | K11b replayed to `--frames 240` | exit status | 1 (diverged at the final checkpoint) | 0 (reproduces) |
| K16b | K11d replayed to `--frames 240` | exit status | 1 | 0 |

Each moved row is the last `final` line of the trace and the last `checkpoint` line of the recording and nothing else: the
periodic checkpoints (0, 60, 120, 180, 240 on K11a, K11c and K12) did not move, and no trace row of any tick did. The
new values at alpha 0 (K11b, K11d) are exactly the periodic checkpoint at the same tick of the same scene
(`a2a03d74d31e2069` is MainScene's tick-120 pin, `9aeeb8985b0e3984` is RandomWalk's), which is the point: a final checkpoint at alpha 0 is
the authoritative state, and the old value was the drawn pose of the last frame.

`tools/check.sh replay`: the first interpolated pin it reaches fails at once, the packaged MainScene interpolated run
(`pinned: ...,287:5ad917664ecb9e2a`, `actual: ...,287:f53110626d660e0e`), and the script stops there. Every pin before it (MainScene,
TimeStutter, RandomWalk, SignalDemo, and the parented, non-interpolated K9 and K10 worlds) held, with both
corrupted-checkpoint controls caught at their ticks for each of them. The pins after it were not reached; the
corpus compare above is what lists them.

`test_simdriver` with both patches applied: 1959 checks, 27 failures, all of them in tests that hold the old values:

* `kK11a`, `kK11b`, `kK12` (the driver's checkpoints against what the unmodified app recorded);
* the interpolated runs of the frozen `LegacyFrame` oracle at 1, 1.5 and 2 ticks a frame (`oracle.end == other.end`,
  `oracle.file == other.file`): the oracle takes its final hash the old way, so it now differs from `Run` and `RunFrame` at the
  final checkpoint. **The oracle is frozen** and is not edited to make this go away;
* the headless interpolated recordings (`kK11b` at 1/60, `kK11a` at 0.04) and H7 itself, "a replay of an interpolated
  recording run past its end diverges at its final checkpoint": it no longer does;
* K16a's own case, which asserts the divergence at 120 and the value `a2a03d74d31e2069` as the replay's side.

The new test passes with the fix.

## What landing it takes (the owner's decision)

1. Apply `step5-fix.patch` and `step5-failing-test.patch`.
2. Re-pin, each with the old and the new value of the table above in the commit and in an UPGRADING Behaviour entry:
   `tests/trace/corpus.txt` (K11a to K11d and K12's `pin=`, and K16a and K16b's `exit=zero`: **frozen files**, and the corpus base
   is re-recorded from the old tree built with the new frozen files), `tests/test_simdriver.cpp` (`kK11a`, `kK11b`, `kK12`, the H7 and K16a
   cases; the `LegacyFrame` oracle's final-hash transcription: **frozen**), `tools/check.sh` (the interpolated pin of `replay` and of `headless`'s K11 and K12), and
   the documents that quote them (`ARCHITECTURE.md` H3 and H7, `AGENTS.md`).
3. Run the replay, corpus, headless and `test_simdriver` gates again; they must then agree on the new values.

## What the fix does not do

It makes the recorded FINAL value independent of the last frame's alpha. It does not change what the simulation computes,
what any periodic checkpoint holds, or what is drawn: a run's last frame is still drawn at its own alpha, and
`RestoreAuthoritative` leaves the registry in the authoritative state at the end, which is where the next `BeginTick` would
have put it anyway. Whether a game that reads the drawn pose of a parent inside a tick (H1 x H3, K12) should stay as it is,
is a separate question the card lists.

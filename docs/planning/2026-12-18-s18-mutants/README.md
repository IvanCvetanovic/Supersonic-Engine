# S18 mutation pass (card S18, branch `wave3/b`, 18 December 2026)

What was done to the code S18 added, to find out whether the tests that came with it can fail. Nothing here is run by `ctest` or by CI: it is the record of one pass, with the tools that made it, so a later change to the same code can run it again.

Two kinds of mutation, both in a scratch worktree (`/tmp/w3-mut-s18`, a detached checkout of the commit under test with its own Ninja Release tree, `SUPERSONIC_WERROR=ON`; removed afterwards) and never in the working tree:

1. **Hand-written mutants** (`tools/mutants_s18.py`, run by `tools/run_mutants.py`): 158, each one edit of one place in the source, each with the reason it should matter. `patches/` holds each as a unified diff. A mutant is built, the suites that can see it are run, and it is KILLED when one of them fails (a hang over two minutes counts), SURVIVED when none does, BUILD-ERROR when `-Werror` refuses it (those are rewritten, never counted). A test-less mutant is argued equivalent, in the table below, or is a finding.
2. **Statement deletion** (`tools/sweep.py`): every single-line statement the card added to a file, deleted one at a time, the suites that cover the file run, the file restored. A candidate whose deletion does not compile (a declaration, a variable another line reads) is NOT-A-MUTANT and says so. A deletion whose loop body is the only statement of a `for` is removed by the optimiser and reads as "no cleanup".

```bash
cd docs/planning/2026-12-18-s18-mutants/tools
MUTANTS_MODULE=mutants_s18 SUPERSONIC_REQUIRE_DEVICE=1 python3 run_mutants.py <scratch worktree> .. all > results/mutants-final.tsv
SWEEP_BASE=58e2008b60bdf380a4cc20352e1958b58f43af00 python3 sweep.py <scratch worktree> <scratch out> src/core/SocketSystem.cpp 0 0 test_skeletal sw-sockets   # 0 0 = the lines added since SWEEP_BASE
SWEEP_ONLY=90,93 ...                                                                       # only these lines: a second tier against stronger tests
```

## At a glance

| Pass | Tests | Killed | Survived | Build error | File |
|---|---|---|---|---|---|
| Mutants, first run | the suites as step 6 left them | 120 | 30 | 8 | `results/mutants-run1.tsv` |
| Mutants, the 38 that did not die, rewritten and re-run, with the tests the survivors asked for | the first tests written for the survivors | 29 | 9 | 0 | `results/mutants-run2.tsv` |
| **Mutants, the whole list again** | **the final tests** | **153** | **5** | **0** | `results/mutants-final.tsv` |
| Statement deletion, first tier | the tests of the first pass | 235 | 54 | 258 not-a-mutant | `results/sweeps-first.tsv` |
| Statement deletion, the 54 survivors again | the final tests | 31 (+1 in `results/sweeps-third.tsv`) | 22 | 0 | `results/sweeps-second.tsv` |

The mutants run against the final tests were made before the last two cases of `test_tween` were written (`testAStateEntryTheScriptRemovedIsMadeAgainAndTheTweenGoesOn` and the `from`/`id` case of the hash test); those only add checks, and the sweep that asked for them was re-run on its own (`results/sweeps-third.tsv`).

## The mutants

Ids read `<area><n>-<what>`: `e` easing, `t` tween, `h` hash, `x` the script ABI block, `s` sprite events, `q` the codec, `a` skeletal events, `c` the crossing arithmetic, `k` sockets, `d` the driver and the app, `i` the Inspector. The last column is the first thing the first failing suite said.

| Mutant | What it breaks | Result | Caught by (first failing check) |
|---|---|---|---|
| `e1-end-not-exact` | a t of exactly 1 goes through the curve, so an elastic or a back curve does not land on its target to the bit | KILLED | `test_tween`: test_tween: OutExpo: 1 of 22 samples differ from tools/easing_ref.py; the first t=1.000000 got 0x3F7FC000 w... |
| `e1-nan-through` | a NaN reaches the curve and comes out NaN | KILLED | `test_tween`: test_tween: InOutSine: 1 of 22 samples differ from tools/easing_ref.py; the first t=0.000000 got 0x80000000... |
| `e1-back-c2` | the in-out back curve overshoots by another constant | KILLED | `test_tween`: test_tween: InOutBack: 18 of 22 samples differ from tools/easing_ref.py; the first t=0.062500 got 0xBC86EEC... |
| `e1-bounce-n1` | every bounce curve | KILLED | `test_tween`: test_tween: InBounce: 20 of 22 samples differ from tools/easing_ref.py; the first t=0.062500 got 0x3C5C4C2A... |
| `e1-expo-in-offset` | in-expo is shifted | KILLED | `test_tween`: test_tween: InExpo: 20 of 22 samples differ from tools/easing_ref.py; the first t=0.062500 got 0x3B45672A w... |
| `e1-power-loop` | every polynomial curve is one degree too high | KILLED | `test_tween`: test_tween: InQuad: 20 of 22 samples differ from tools/easing_ref.py; the first t=0.062500 got 0x39800000 w... |
| `e1-quart-scale` | in-out quart rises at the wrong rate | KILLED | `test_tween`: test_tween: InOutQuart: 10 of 22 samples differ from tools/easing_ref.py; the first t=0.062500 got 0x388000... |
| `e1-circ-out-sign` | out-circ takes the root of a negative | KILLED | `test_tween`: test_tween: OutCirc: 20 of 22 samples differ from tools/easing_ref.py; the first t=0.062500 got 0xFFC00000 ... |
| `e1-name-outback` | a curve is called by the wrong name | KILLED | `test_tween`: test_tween: kind 23 is called OutBack, not OutBak |
| `e1-kind-past-table` | kind 31, one past the table, is read as a bounce | KILLED | `test_tween,test_scriptabi`: test_tween: a kind this engine does not know is a straight line |
| `e1-sine-out` | out-sine is a cosine | KILLED | `test_tween`: test_tween: OutSine: 19 of 22 samples differ from tools/easing_ref.py; the first t=0.062500 got 0x3F7EC46D ... |
| `e1-elastic-c5` | in-out elastic rings at another rate | KILLED | `test_tween`: test_tween: InOutElastic: 20 of 22 samples differ from tools/easing_ref.py; the first t=0.062500 got 0x396D... |
| `e1-mode-decode` | every curve takes the wrong mode | KILLED | `test_tween`: test_tween: InQuad: 20 of 22 samples differ from tools/easing_ref.py; the first t=0.062500 got 0x3DF80000 w... |
| `e1-family-decode` | every curve takes the wrong family | KILLED | `test_tween`: test_tween: InOutQuad: 19 of 22 samples differ from tools/easing_ref.py; the first t=0.062500 got 0x3A80000... |
| `t1-pingpong-return` | the return half of a ping-pong runs the wrong way | KILLED | `test_tween`: test_tween: ping-pong tick 4 is 0.000000 |
| `t1-pingpong-boundary` | EQUIVALENT: at elapsed == duration the forward fraction and the return fraction are both exactly 1 | SURVIVED |  |
| `t1-once-end-strict` | a Once tween whose step lands exactly on the duration finishes a tick late | KILLED | `test_tween,test_scriptabi`: test_tween: got 33, expected 32 |
| `t1-loop-fmod` | a loop loses the part of the step past its end | KILLED | `test_tween`: test_tween: a step of three and a quarter cycles is a quarter of the way round: 0.000000 |
| `t1-pingpong-period` | a ping-pong has the period of a loop | KILLED | `test_tween`: test_tween: ping-pong tick 3 is 0.000000 |
| `t1-negative-dt` | a negative step runs a tween backwards | KILLED | `test_tween`: test_tween: a zero, negative or NaN step moves nothing |
| `t1-sample-lerp` | the lerp that does not land on `to` exactly | KILLED | `test_tween`: test_tween: e = 1 is exactly `to`: 0.000000 |
| `t1-sample-channels` | a sample loses its last channel (a tint its alpha) | KILLED | `test_tween,test_scriptabi`: test_tween: the entity is at `from` as soon as Start returns, not a tick later |
| `t1-sample-unused-zero` | the unused channels of a sample are not zero | KILLED | `test_tween`: test_tween: a one-channel target leaves channels 1 to 3 at zero |
| `t1-start-instant-finished` | an instant tween never finishes | KILLED | `test_tween`: test_tween: a finished flag is part of the state |
| `t1-start-first-value` | a tween starts at its end | KILLED | `test_tween,test_scriptabi`: test_tween: the entity is at `from` as soon as Start returns, not a tick later |
| `t1-start-loop-zero` | a looping tween of no length is accepted | KILLED | `test_tween,test_scriptabi`: test_tween: a loop with no length has no value to hold |
| `t1-start-cap` | a seventeenth tween is accepted | KILLED | `test_tween,test_scriptabi`: test_tween: the seventeenth is refused |
| `t1-start-state-name` | a state tween with no name is accepted | KILLED | `test_tween,test_scriptabi`: test_tween: exit 139 |
| `t1-start-negative-duration` | a negative duration is accepted | KILLED | `test_tween,test_scriptabi`: test_tween: a negative duration is refused |
| `t1-start-nonfinite-to` | a non-finite end value is accepted | KILLED | `test_tween,test_scriptabi`: test_tween: an infinite `to` is refused |
| `t1-start-no-target` | a tween of a component the entity lacks is accepted | KILLED | `test_tween,test_scriptabi`: test_tween: an entity with no transform cannot be moved |
| `t1-stop-all` | Stop with id 0 stops nothing | KILLED | `test_tween,test_scriptabi`: test_tween: the first sixteen are accepted |
| `t1-stop-removes-component` | the last Stop leaves an empty component (and a hash fold) | KILLED | `test_tween,test_scriptabi`: test_tween: id 0 stops all, and the last one takes the component |
| `t1-isactive-finished` | a finished tween is still active | KILLED | `test_tween,test_scriptabi`: test_tween: and says so, for a layer or script later in that tick |
| `t1-update-keeps-finished` | a finished tween is never removed | KILLED | `test_tween,test_scriptabi,test_simdriver`: test_tween: the next tick's step has taken it away |
| `t1-update-inactive` | a tween on a switched-off entity runs | KILLED | `test_tween`: test_tween: a switched-off entity does not advance its tweens |
| `t1-update-lost-target` | a tween whose component went away runs for ever | KILLED | `test_tween`: test_tween: no transform to write: the tween finishes where it is, it does not crash |
| `t1-update-spent` | an emptied TweenComponent is kept | KILLED | `test_tween,test_scriptabi,test_simdriver`: test_tween: and the component with it, so the entity hashes as it did before |
| `t1-write-state-new` | a state entry that does not exist is never made | KILLED | `test_tween,test_scriptabi`: test_tween: a state value is created under its name at `from` |
| `t1-write-scale` | a scale tween writes one channel three times | KILLED | `test_tween,test_scriptabi`: test_tween: rotation and scale are the transform's |
| `t1-write-ortho` | a camera tween writes the wrong channel | KILLED | `test_tween,test_scriptabi`: test_tween: the camera's ortho height has one |
| `t1-channels-tint` | a tint has three channels | KILLED | `test_tween,test_scriptabi`: test_tween: the tint has four channels |
| `t1-fraction-finished` | EQUIVALENT: a finished Once tween has elapsed == duration, which is fraction 1 either way | KILLED | `test_tween`: test_tween: and what it holds is its end, wherever its clock was |
| `v1-wrap-cell-zero` | a loop wrapping to cell 0 enters nothing | KILLED | `test_sprite`: test_sprite: a loop of four from cell 1 enters 2, 3 and comes round to 0 |
| `v1-finished-flag` | a run that stops reports no finish | KILLED | `test_sprite,test_simdriver`: test_sprite: finished is exactly 'was playing, and is not' at fps 0.500000 delta 0.500000 |
| `v1-budget-off-by-one` | the event step budget is one less than Advance's | KILLED | `test_sprite`: test_sprite: 1024 steps is the budget and not past it |
| `v1-still-frame` | a still keeps a frame Advance would reset | KILLED | `test_sprite`: test_sprite: and so does the copy, entering nothing |
| `v1-finish-elapsed` | the copy keeps the time Advance zeroes on stopping | KILLED | `test_sprite`: test_sprite: SpriteEvents::Advance diverged from SpriteAnimationSystem::Advance at fps 0.500000 delta 0.500... |
| `v1-isfinished-loop` | a looping run that is stopped on its last cell reads as finished | KILLED | `test_sprite`: test_sprite: a looping run that is paused on its last cell is not finished |
| `v1-isfinished-stills` | a still reads as finished | KILLED | `test_sprite`: test_sprite: a single cell is a still, not a finished run |
| `v1-collect-no-clear` | last tick's sprite events are still in the list | KILLED | `test_sprite,test_simdriver`: test_sprite: events fire in the tick their cell was entered, in list order within a cell, and cell 0's on c... |
| `v1-collect-empty-view` | removing the last track leaves its events in the list | KILLED | `test_sprite`: test_sprite: with the last track gone the list is empty and not what it was |
| `v1-collect-inactive` | a switched-off flipbook speaks | KILLED | `test_sprite`: test_sprite: a switched-off flipbook neither advances nor reports |
| `v1-collect-key-match` | a key fires for every later cell | KILLED | `test_sprite,test_simdriver`: test_sprite: events fire in the tick their cell was entered, in list order within a cell, and cell 0's on c... |
| `v1-collect-name-id` | an event has no name id | KILLED | `test_sprite`: test_sprite: an event names its entity, its kind and its name's id |
| `v1-collect-cap` | the list holds one entry too many | KILLED | `test_sprite`: test_sprite: the list holds at most 4096 |
| `v1-collect-truncated` | a step past the budget is not counted | KILLED | `test_sprite`: test_sprite: two fast sprites were cut and two slow ones were not: 0 |
| `v1-collect-finish-frame` | a finish names cell 0 | KILLED | `test_sprite`: test_sprite: the finished entry names the entity and the last cell and no event name |
| `v1-clear-held` | a held tick leaves last tick's events | KILLED | `test_sprite,test_simdriver`: test_sprite: Clear, the held tick's call, empties the list |
| `v1-kind-finished` | a finish is reported as a frame event | KILLED | `test_sprite,test_simdriver`: test_sprite: the entry is made once, on the tick the run stopped on its last cell (it shows it for one peri... |
| `c1-start-included` | a key at the start of an advance fires twice | KILLED | `test_skeletal`: test_skeletal: 0 to 0.5 reaches the key at 0.5, not the one at 0: got [0,1], wanted [1] |
| `c1-end-excluded` | a key at the end of an advance is missed | KILLED | `test_skeletal`: test_skeletal: 0 to 0.5 reaches the key at 0.5, not the one at 0: got [], wanted [1] |
| `c1-reached-end-strict` | a clip that lands exactly on its end does not finish | KILLED | `test_skeletal`: test_skeletal: and that the clip reached its end |
| `c1-backward-first` | a non-looping backward advance misses its last key | KILLED | `test_skeletal`: test_skeletal: 1.0 back to 0.5 reaches 0.5 and not the keys it leaves at 1.0: got [], wanted [1] |
| `c1-backward-ceil` | a backward loop misses the lap its end lands in | KILLED | `test_skeletal`: test_skeletal: backward over the wrap: lap 0's key at 0 first, then lap -1's key at the duration: got [0], ... |
| `c1-laps-truncate` | a hitch of many laps reports one lap too many | KILLED | `test_skeletal`: test_skeletal: round five times: the last four passes are listed: got [0,0,0,0,0], wanted [0,0,0,0] |
| `c1-delta-zero` | EQUIVALENT (argued): a zero delta crosses nothing by arithmetic in both branches | SURVIVED |  |
| `c1-time-range` | a key past the end of its clip is kept | KILLED | `test_skeletal`: test_skeletal: got 5, expected 4 |
| `c1-name-required` | a key with an empty name is kept | KILLED | `test_skeletal`: test_skeletal: got 5, expected 4 |
| `c1-cap` | a clip keeps one key more than 256 | KILLED | `test_skeletal`: test_skeletal: got 257, expected 256 |
| `c1-sort` | keys are sorted latest first | KILLED | `test_skeletal`: test_skeletal: sorted by time |
| `c1-load-clears` | a reload that lost its sidecar keeps its events | KILLED | `test_skeletal`: test_skeletal: a Load with no sidecar leaves the clips with no keys, not with the ones they had |
| `a1-finished-strict` | a clip that plays once never finishes (the clock clamps at the end) | KILLED | `test_skeletal`: test_skeletal: the clock reached the end |
| `a1-finished-no-clip` | an animator whose clip went away stays finished | KILLED | `test_skeletal`: test_skeletal: an animator whose clip does not exist is not finished |
| `a1-clear-list` | last frame's skeletal events are still in the list | KILLED | `test_skeletal`: test_skeletal: the list is of THIS frame: the next one, with no key, is empty |
| `a1-event-time` | a skeletal event has no time | KILLED | `test_skeletal`: test_skeletal: and the key's own time |
| `a1-event-clip` | a skeletal key does not name its clip | KILLED | `test_skeletal`: test_skeletal: named, with its clip |
| `a1-skip-no-events` | a clip with no keys that plays once never reports its finish | KILLED | `test_skeletal`: test_skeletal: and its finish is reported all the same |
| `a1-truncated` | a hitch past the laps limit is not counted | KILLED | `test_skeletal`: test_skeletal: a frame that went round more often than the limit says so, once: 0 |
| `a1-joint-matrix` | the joint matrix keeps the inverse bind | KILLED | `test_skeletal`: test_skeletal: joint 0 is at its rest place under its ancestor: [-4.37114e-08 -1 0 1] [1 -4.37114e-08 0 -1]... |
| `k1-placed-order` | the target's world matrix is on the wrong side of the joint | KILLED | `test_skeletal`: test_skeletal: the prop is at world * joint * offset: got [0.662659 -1.48208 0.544823 8.39655] [0.941943 1.... |
| `k1-offset-order` | the offset is on the wrong side of the joint | KILLED | `test_skeletal`: test_skeletal: the prop is at world * joint * offset: got [0.75187 -0.666989 0.61083 10.2495] [2.02402 1.17... |
| `k1-save-prop` | the prop's own matrix is not remembered | KILLED | `test_skeletal`: test_skeletal: after Restore every world matrix is what the transform pass left, bit for bit (1 differ) |
| `k1-save-child` | a child's matrix is not remembered | KILLED | `test_skeletal`: test_skeletal: after Restore every world matrix is what the transform pass left, bit for bit (2 differ) |
| `k1-child-follows` | a child does not follow its socketed parent | KILLED | `test_skeletal`: test_skeletal: its child is placed relative to it, as the transform pass places a child |
| `k1-restore-order` | EQUIVALENT (argued): nothing is saved twice in one Apply | SURVIVED |  |
| `k1-restore-clear` | a Restore after the next transform pass, with no Apply between, writes the last frame's matrices over the new ones | KILLED | `test_skeletal`: test_skeletal: a Restore with nothing applied since the last one leaves the new matrices alone |
| `k1-apply-clear` | a repeated Apply keeps the first one's saves, and the Restore puts the oldest back | KILLED | `test_skeletal`: test_skeletal: a Restore after a repeated Apply gives back what the transform pass left, not the matrix of ... |
| `k1-target-id` | the target id is ignored (the hierarchy parent is always used) | KILLED | `test_skeletal`: test_skeletal: a prop that names its skeleton by id is placed as one that is its child |
| `k1-joint-cache-generation` | a reloaded rig keeps the joint index of the old one | KILLED | `test_skeletal`: test_skeletal: after it the prop is on the joint now called Upper, found by name again |
| `k1-joint-cache-name` | a changed joint name keeps the old index | KILLED | `test_skeletal`: test_skeletal: a prop on the other joint is on the other joint |
| `k1-cycle-detect` | a cycle of sockets is placed | KILLED | `test_skeletal`: test_skeletal: the two that name each other are left where the transform pass put them |
| `k1-chain-cap` | a chain one link too long is followed | KILLED | `test_skeletal`: test_skeletal: one longer is cut at the bound, once, and the rest are placed: 65 placed, 0 not |
| `k1-inactive-prop` | a switched-off prop is placed | KILLED | `test_skeletal`: test_skeletal: got 2, expected 1 |
| `k1-inactive-target` | a prop follows a switched-off character | KILLED | `test_skeletal`: test_skeletal: a prop does not follow a character that is switched off, and says it could not |
| `k1-offset-rotation` | the offset has no rotation | KILLED | `test_skeletal`: test_skeletal: the offset is the TRS a TransformComponent of those numbers has, to the bit |
| `k1-offset-scale` | the offset has no scale | KILLED | `test_skeletal`: test_skeletal: the offset is the TRS a TransformComponent of those numbers has, to the bit |
| `k1-no-pose` | a rig that has not been evaluated is read | KILLED | `test_skeletal`: test_skeletal: nor does it follow a rig that has no pose yet |
| `k1-findjoint-empty` | an empty joint name finds a joint with an empty name | KILLED | `test_skeletal`: test_skeletal: got 0, expected -1 |
| `k1-count-attached` | the pass does not count what it placed | KILLED | `test_skeletal`: test_skeletal: got 0, expected 1 |
| `x1-null-opaque` | a block with no registry dereferences null | KILLED | `test_scriptabi`: test_scriptabi: exit 139 |
| `x1-start-pointers` | tweenStart reads null arrays | KILLED | `test_scriptabi`: test_scriptabi: exit 139 |
| `x1-start-target-range` | EQUIVALENT: TweenSystem::Start refuses an unknown target itself, so the glue's test is a second guard | KILLED | `test_scriptabi`: test_scriptabi: got 1, expected 0 |
| `x1-start-negative-guards` | EQUIVALENT: a negative number cast to unsigned is past the table | KILLED | `test_scriptabi`: test_scriptabi: four times the depth (a ring) costs 9.512589 times as much: that is the square of the depth... |
| `x1-start-easing-negative` | EQUIVALENT: a negative curve cast to unsigned is past the table and reads as linear | KILLED | `test_scriptabi`: test_scriptabi: four times the depth (a ring) costs 12.694321 times as much: that is the square of the dept... |
| `x1-isactive-any` | id 0 asks about no tween | KILLED | `test_scriptabi`: test_scriptabi: got 0, expected 1 |
| `x1-isactive-any-unfinished` | id 0 says active for a finished tween | KILLED | `test_scriptabi`: test_scriptabi: got 1, expected 0 |
| `x1-isfinished-any` | id 0 says finished for a running tween | KILLED | `test_scriptabi`: test_scriptabi: got 1, expected 0 |
| `x1-isfinished-any-missing` | id 0 asks about no tween | KILLED | `test_scriptabi`: test_scriptabi: got 0, expected 1 |
| `x1-play-rewind` | play on a finished run stays on the last cell and stops again | KILLED | `test_scriptabi`: test_scriptabi: play on a finished run starts it from the first cell |
| `x1-play-playing` | play does not play | KILLED | `test_scriptabi`: test_scriptabi: play on a finished run starts it from the first cell |
| `x1-stop` | stop plays | KILLED | `test_scriptabi`: test_scriptabi: stop keeps the frame and the carried time |
| `x1-restart-elapsed` | restart keeps the time carried into the cell | KILLED | `test_scriptabi`: test_scriptabi: restart is the first cell, no carried time, playing |
| `x1-restart-frame` | restart does not go back to the first cell | KILLED | `test_scriptabi,test_scripts`: test_scriptabi: restart is the first cell, no carried time, playing |
| `x1-setframe-clamp` | setFrame goes past the last cell | KILLED | `test_scriptabi`: test_scriptabi: a frame past the run is the last cell, and a stopped run stays stopped |
| `x1-setframe-elapsed` | setFrame keeps the carried time | KILLED | `test_scriptabi`: test_scriptabi: set frame shows that cell and keeps playing |
| `x1-setframe-no-cells` | setFrame on a run of no cells writes a frame | KILLED | `test_scriptabi`: test_scriptabi: got 1, expected 2 |
| `x1-eventat-bounds` | an index one past the list is read | KILLED | `test_scriptabi`: test_scriptabi: exit 139 |
| `x1-eventat-negative` | EQUIVALENT: a negative index cast to size_t is past the list | SURVIVED |  |
| `x1-eventat-clip` | a skeletal event names no clip to the script | KILLED | `test_scriptabi`: test_scriptabi: four times the depth (a ring) costs 10.762039 times as much: that is the square of the dept... |
| `x1-eventat-frame` | a sprite event has no cell for the script | KILLED | `test_scriptabi`: test_scriptabi: got 0, expected 1 |
| `x1-eventat-time` | a skeletal event has no time for the script | KILLED | `test_scriptabi`: test_scriptabi: got 0.000000, expected 0.500000 |
| `x1-eventat-kind` | every event is a sprite frame to the script | KILLED | `test_scriptabi,test_scripts`: test_scriptabi: the finish, with no name |
| `x1-eventat-name` | an event has no name for the script | KILLED | `test_scriptabi,test_scripts`: test_scriptabi: got 0, expected 3343129103 |
| `x1-skeletal-list` | the skeletal reader reads the sprite list | KILLED | `test_scriptabi`: test_scriptabi: got 0, expected 2 |
| `x1-sprite-count` | the sprite count counts the skeletal list | KILLED | `test_scriptabi,test_scripts`: test_scriptabi: got 0, expected 1 |
| `x1-animator-finished` | every animator is finished | KILLED | `test_scriptabi`: test_scriptabi: got 1, expected 0 |
| `x1-sprite-finished` | every flipbook is finished | KILLED | `test_scriptabi`: test_scriptabi: on its last cell, still playing: it stops when the next step would leave it |
| `x1-stop-entity` | a stop on a destroyed entity is not refused | KILLED | `test_scriptabi`: test_scriptabi: exit 139 |
| `h1-fold-nextid` | a stopped and restarted tween hashes as the first | KILLED | `test_tween`: test_tween: the id a script will be handed next is state: the two runs have not agreed |
| `h1-fold-elapsed` | the hash does not see how far a tween has run | KILLED | `test_tween`: test_tween: how far a tween has run is state, with nothing else different |
| `h1-fold-name` | the hash does not see which state entry a tween drives | KILLED | `test_tween`: test_tween: which entry a tween drives is state, at the same length of name |
| `h1-fold-finished` | the hash does not see a finished flag | KILLED | `test_tween`: test_tween: a finished flag is part of the state |
| `h1-fold-easing` | the hash does not see the curve | KILLED | `test_tween`: test_tween: the curve is state too |
| `h1-fold-to` | the hash does not see where a tween is going | KILLED | `test_tween`: test_tween: where a tween is going is state |
| `h1-fold-count` | the hash does not see how many tweens run | SURVIVED |  |
| `q1-events-frame` | every sprite event key reads as cell 0 | KILLED | `test_sprite`: test_sprite: keys, frames and names round-trip in the order they were authored, escapes included |
| `q1-events-cap` | a scene keeps one sprite event key too many | KILLED | `test_sprite`: test_sprite: the reader keeps at most 256 keys |
| `q1-events-name` | a sprite event key with an empty name is kept | KILLED | `test_sprite`: test_sprite: nothing usable in {"SpriteEvents": [1, "x", null, {}, {"Frame": 1}, {"Frame": 1, "Name": 5}, {... |
| `q1-events-empty` | a scene with no valid keys leaves an empty track | KILLED | `test_sprite`: test_sprite: nothing usable in {"SpriteEvents": 7} leaves no component |
| `q1-events-write-empty` | an empty track is written (every scene with one changes) | KILLED | `test_sprite`: test_sprite: and nor does an entity whose track is empty: byte identical |
| `q1-attach-scale-default` | a socket with no Scale key is squashed to nothing | KILLED | `test_skeletal`: test_skeletal: an offset that is not a vector of three numbers is the default: {"BoneAttach": {"Joint": 5, ... |
| `q1-attach-skinned` | a socket forgets its target | KILLED | `test_skeletal`: test_skeletal: the target and the joint, escapes included |
| `q1-attach-not-object` | a BoneAttach that is not an object makes an attachment | KILLED | `test_skeletal`: test_skeletal: a value that is not an object leaves no component |
| `q1-attach-write-skinned` | a socket's target is not saved | KILLED | `test_skeletal`: test_skeletal: the target and the joint, escapes included |
| `d1-clear-held` | a held tick leaves last tick's sprite events | KILLED | `test_simdriver`: test_simdriver: the layer reads, every tick, what the pass and the system alone give (held ticks empty) |
| `d1-collect-after` | events are collected after the flipbooks have moved | KILLED | `test_simdriver`: test_simdriver: the layer reads, every tick, what the pass and the system alone give (held ticks empty) |
| `d1-tween-before` | tweens run before the flipbooks | KILLED | `test_simdriver`: test_simdriver: the tween step stands inside the sprites block, after the flipbooks |
| `d1-tween-missing` | no tween ever runs | KILLED | `test_simdriver`: test_simdriver: the layer reads, in every tick, what the tween system alone gives after that many un-held t... |
| `d1-tween-held` | a tween runs in a held tick (and the events are never cleared) | KILLED | `test_simdriver`: test_simdriver: the layer reads, in every tick, what the tween system alone gives after that many un-held t... |
| `d1-app-restore` | the tick reads matrices the sockets wrote | KILLED | `test_skeletal`: test_skeletal: every statement named is in the app |
| `d1-app-apply` | no socket is ever placed | KILLED | `test_skeletal`: test_skeletal: every statement named is in the app |
| `p1-restart-on-finish` | the strip is not restarted when it finishes | KILLED | `test_scripts`: test_scripts: the flipbook ran out and was restarted by the script at least four times in three seconds and... |
| `p1-finish-kind` | the script listens for the wrong finish | KILLED | `test_scripts`: test_scripts: the flipbook ran out and was restarted by the script at least four times in three seconds and... |
| `p1-restart-spin` | the spin tween is never restarted | KILLED | `test_scripts`: test_scripts: got 0.000000, expected 1.000000 |
| `p1-step-name` | steps are counted as lands | KILLED | `test_scripts`: test_scripts: and the flipbook's step and land events were counted on the ticks that entered them |
| `p1-only-strip` | the script counts the events of every entity | KILLED | `test_scripts`: test_scripts: got 8.000000, expected 7.000000 |
| `p1-position-loop` | the prop jumps back instead of returning | KILLED | `test_scripts`: test_scripts: the position tween has run two and a half seconds and has not wrapped: 0.483332 |

## The five that stay alive, and why that is the right answer

- `t1-pingpong-boundary`: At `elapsed == duration` of a ping-pong the forward fraction and the return fraction are both exactly 1: the two spellings of the turn give the same number to the bit. (An earlier run called it killed: the only failure was `test_scriptabi`'s wall-clock ratio test, "four times the depth", which fails under load whatever a mutant did; the harness now refuses that as a kill.)
- `c1-delta-zero`: `Crossed` returns early for a delta of zero; without the guard both branches of the arithmetic find an empty interval (the clock did not move, so nothing lies between `from` and `from`), and the same nothing comes out.
- `k1-restore-order`: `Restore` walks the saved list backwards "so an entity saved twice ends as the first save had it". Nothing is saved twice in one `Apply` (an attachment is placed once, a child once, and a child with a socket of its own is skipped by its parent's walk), so a forward walk puts back the same matrices. It is defence for the day something is. (The sweep's deletion of `childrenBuilt = true` makes a child be listed and saved several times, and is invisible too; whether the backward order is what keeps it so was not separated.)
- `x1-eventat-negative`: `eventAt` takes an `int` index from a script; the guard `index < 0` is there for the reader. A negative value is converted to `size_t` for the comparison, lands past the end of the list, and is refused by the upper bound.
- `h1-fold-count`: The count of tweens folded before the records is framing: each record is a fixed layout and a length-prefixed name, so a different number of tweens is a different number of bytes whatever the count says. It would matter only if the bytes that follow the last tween could be read as one more record. Kept as defence in depth, and not worth a golden.

## What the first pass found, and the tests it asked for

The first run left 30 alive and refused 8 for `-Werror` (an unused variable or function in the mutant; rewritten as `&& false`, `|| true` or a mixed constant, and run). Each survivor was either a missing test, written (the failing-first evidence is the survivor itself), or argued equivalent. The tests, by what they hold:

- **Tween** (`test_tween`): every one of the 31 curves has its own name and no two share one; `Sample` lands on both ends to the bit and leaves the channels a target does not use at zero; each field of a tween (elapsed, `to`, duration, loop mode, the name of a state entry at the same length, the next id, the id, `from`) is in the hash on its own; every target runs a quarter at a time and finishes only at the end; the edges of the step (a finished tween does not move, a loop of no length finishes at once, an instant tween lands on `to` as `Start` returns, `Stop` on an entity with none); a state entry the script removed is made again and the tween goes on; a tween writes one entry however often it steps.
- **Sprite events** (`test_sprite`): the step budget is the number `Advance` has to the step; a still is on its first cell whatever it was left on; removing the last track empties the list and a budget cut is counted; a copy keeps no flag from the run before it and gives up where `Advance` does.
- **Skeletal events and sockets** (`test_skeletal`): a clip with no keys still reports its finish and a lost clip is not finished; a hitch past the lap limit is counted; a load replaces what the clips held; the sidecar says what is wrong with it once and a missing one says nothing; a pass repeated without its other half puts nothing stale back; a chain at the bound is placed and one longer is not; a socket is not placed on a switched-off target or a rig with no pose yet; a socket that cannot be placed is named once until it resolves or is taken off; a socket is placed after the NEAREST attachment that places its target; seventy independent sockets do not use up the bound of a chain; a child with no transform is left alone; two animators on one clip each report their own keys and a full list counts what it refuses.
- **Script ABI** (`test_scriptabi`, `test_scripts`): id 0 is "any tween of the entity" for `isFinished` and `stop`, with one finished and one running; a target or a loop mode that is good when read as a byte (256, 257, -255) is refused; the entity with no tween has no "any" finished; play on a finished flipbook clears the carried time; the sample `AnimationDemoScript` turns back at 150 ticks and counts only its own flipbook.

## Statement deletion, per file

| File | Candidates | Killed | Survived (first tier) | Not a mutant | Still alive after the final tests |
|---|---|---|---|---|---|
| `src/core/Easing.cpp` | 39 | 22 | 0 | 17 | 0 |
| `src/core/TweenSystem.cpp` | 107 | 31 | 18 | 58 | 9 |
| `src/core/SpriteEvents.cpp` | 61 | 38 | 5 | 18 | 2 |
| `src/core/ClipEvents.cpp` | 70 | 27 | 6 | 37 | 0 |
| `src/core/SocketSystem.cpp` | 106 | 36 | 14 | 56 | 9 |
| `src/core/AnimationSystem.cpp (the lines S18 added)` | 32 | 17 | 4 | 11 | 1 |
| `src/core/StateHash.cpp (the lines S18 added)` | 14 | 6 | 3 | 5 | 1 |
| `src/core/ScriptEngine.cpp lines 660-830 (the animation block)` | 85 | 29 | 4 | 52 | 1 |
| `src/core/ComponentCodec.cpp (the lines S18 added)` | 26 | 22 | 0 | 4 | 0 |
| `src/core/SimulationDriver.cpp (the lines S18 added)` | 3 | 3 | 0 | 0 | 0 |
| `src/core/SupersonicApp.cpp (the lines S18 added)` | 2 | 2 | 0 | 0 | 0 |
| `src/core/AnimationLibrary.cpp (the lines S18 added)` | 2 | 2 | 0 | 0 | 0 |

Still alive after the second tier, each a statement whose absence changes nothing a caller can see (the line numbers are the scratch file's, which is the committed file):

- `AnimationSystem.cpp` 467: `if (clip->events.empty() && animator.loop) continue;`: a fast path. Without it a looping clip with no keys goes through `Crossed`, which returns nothing for an empty list and no `reachedEnd` for a loop.
- `SocketSystem.cpp` 85, 146: the two early returns (no attachment at all; none placeable). Performance only: the loops after them run over nothing.
- `SocketSystem.cpp` 90: the cleanup of the joint-index cache for entities that are gone. A cache entry is valid only for its own (skeleton, generation, name) and is checked on every use, so a stale one is never read; it is memory, and the compiler removes an empty `for` of this shape, which is how the deletion survives and does not hang.
- `SocketSystem.cpp` 130, 131, 132: the three assignments that keep the joint index for the next frame. Without them the index is looked up again every frame: the same answer, more slowly.
- `SocketSystem.cpp` 184: `state = 2` after an item is ordered. The order is pushed on the line after, and a visited item is skipped by `state != 0` whichever of 1 or 2 it holds; 1 versus 2 only distinguishes "on the path" from "done", and a done item is never on the path again.
- `SocketSystem.cpp` 212: `childrenBuilt = true`: performance, see `k1-restore-order` above.
- `SocketSystem.cpp` 241: `if (!registry.valid(entity)) continue;` in `Restore`: `try_get` on a destroyed handle returns null in EnTT, which the next line already tests.
- `SpriteEvents.cpp` 57, 100: a `return` after a finish whose carried time is zero (the loop would end at once), and `event.kind = SpriteFrame`, which is the default of the field.
- `TweenSystem.cpp` 76, 119, 128, 145, 184, 197, 207, 218: a `return false` that the end of the same function repeats; `return 1.0f` for a finished Once tween whose fraction is 1 anyway; a final `break`; four `registry.valid` guards in front of `try_get`/`all_of` calls that answer null/false for a destroyed handle; and an empty-view fast path.
- `StateHash.cpp` 407: the domain constant that opens the tween fold. A unit test cannot see a constant (the hash is only compared with itself); `PIN_ANIMATIONDEMO` can, and does: with the line deleted `tools/verify-replay.sh --headless` says "The recorded checkpoints are not the pinned ones" and exits 1 (`results/h1-domain-pin-replay.log`). It is killed by `tools/check.sh replay`, not by `ctest`.
- `ScriptEngine.cpp` 822: `findNamed`'s null-name guard, which is old code that the 660-830 window of the sweep happened to include; S18 did not add or change it.

## The review pass of S18 (an independent review of steps 1 to 6; the fixes it asked for)

Fourteen findings were checked against the code; twelve were real (one of them two defects, two only wording) and each was fixed in a small commit: the card's "As built" lists them. This section is what was done to the CODE those fixes changed or pinned, in a second scratch worktree (`/tmp/w3-mut-s18r`, a detached checkout of the commit under test with its own Ninja Release tree; removed afterwards), with the same harness (`MUTANTS_MODULE=mutants_s18_review python3 tools/run_mutants.py <worktree> .. all`, results in `results/mutants-review.tsv`; a statement sweep of the new code in `results/sweeps-review.tsv` and `results/sweeps-review-second.tsv`).

**The harness itself was fixed first.** `run_mutants.py` and `sweep.py` ran each suite with `subprocess.run(shell=True, timeout=)`, which at the timeout kills the shell and leaves a test the shell started running, and `run_mutants.py` did not catch the `TimeoutExpired` at all: a mutant that made a suite loop forever ended the run with the tree still mutated and a test running at full CPU (the first pass of this step left one, over three CPU-hours old, which the review found still running). Both now run a suite in a process group of its own, kill the whole group at the timeout, a Ctrl-C and a SIGTERM, and `run_mutants.py` counts a hang as a kill (`MUTANTS_SUITE_LIMIT`, default 900 s) and restores the file in a `finally`. The control, with the old harness dying and leaving a mutated file and two processes and the new one reporting `KILLED hang` and leaving nothing, is in the commit message.

| Pass | Tests | Killed | Survived | Build error | File |
|---|---|---|---|---|---|
| Review mutants, 21 | the suites as the fixes left them | 20 | 1 | 0 | `results/mutants-review.tsv` |
| The one survivor again, against the case it asked for | `test_sprite` with `testAnEntitysManyEventsKeepTheOrderTheyFiredInWhateverTheSortDoesWithEqualOnes` | 1 | 0 | 0 | `results/mutants-review-rerun.tsv` |
| Statement deletion of `SocketSystem::DescribeJoint` (10 candidates) | `test_skeletal` | 6 | 1 (then killed) | 3 not-a-mutant | `results/sweeps-review.tsv`, `results/sweeps-review-second.tsv` |
| Statement deletion of `animExEventAt` (10 candidates) | `test_scriptabi`, `test_scripts` | 9 | 0 | 1 not-a-mutant | `results/sweeps-review.tsv` |

**Two things the pass found, both fixed with a test.** (1) `r1-sprite-sort-unstable` (`std::sort` for `std::stable_sort`) SURVIVED: under about sixteen elements `std::sort` is an insertion sort, which is stable by accident, and the first test of the sprite order had two events an entity. A case of twenty events on each of three entities made in three orders now fails it (`1k19,1k0,1k1,...`); the line is restored in the scratch tree before the next mutant. (2) The statement sweep showed that deleting the `return choice;` after an index past the joints in `DescribeJoint` was invisible, because reading one joint past the end of a vector in a Release build is not a crash: the test now holds the label of that case (`(no joint 5)`), which only the return produces. The sweep over the sprite sort block had no single-line candidate (the statement spans lines); the four `r1-` mutants cover it.

**What no mutant here can show.** The Inspector's combo itself (`##joint<index>` ids, the disabled rows) is drawn only while the combo is open, which a headless ImGui frame cannot do; the pure rule it follows (`SocketSystem::DescribeJoint`) is what the `r3-` mutants hold, and the picture of the combo on a rig with an unnamed and a repeated joint is the hand-off's. `test_undo`'s new case is killed by the codec mutants (`r6-`), but so are the codecs' own cases: no mutant here is killed by `test_undo` alone, which says the case adds the editor's history and the Play snapshot as a route, not a second oracle of the codec.

| Mutant | What it breaks | Result | Caught by (first failing check) |
|---|---|---|---|
| `r1-sprite-sort-removed` | the list is in the view's order again, which is a property of how the components were added | KILLED | `test_sprite`: test_sprite: entities in the order of their ids, each one's events in the order they fired: 3a3,3b3,2a2,2b2,1a1,1b1, |
| `r1-sprite-sort-handle-order` | sorted by the registry handle and not by the stable id: the order is still a property of how the entities were made | KILLED | `test_sprite`: test_sprite: creation order 1 lists them as order 0 does: 1a1,1b1,3a3,3b3,2a2,2b2, against 1a1,1b1,2a2,2b2,3a3,3b3, |
| `r1-sprite-sort-reversed` | the entities' order, backwards | KILLED | `test_sprite`: test_sprite: entities in the order of their ids, each one's events in the order they fired: 3a3,3b3,2a2,2b2,1a1,1b1, |
| `r1-sprite-sort-unstable` | one entity's events may come out of the order they fired in (std::sort is insertion sort under sixteen elements, which is stable by accident) | SURVIVED the first run; **KILLED** once the many-events case existed | `test_sprite`: test_sprite: sixty events, each entity's twenty in the order they fired: 1k19,1k0,1k1,1k2,1k3,1k4,1k5,1k6,1k7,1k8,1k9,1k11, |
| `r2-event-record-clip` | the record's clip field is no longer zero (it was a skeletal entry's) | KILLED | `test_scriptabi`: test_scriptabi: got 7, expected 0 |
| `r2-event-record-time` | the record's time field is no longer zero | KILLED | `test_scriptabi`: test_scriptabi: got 1.500000, expected 0.000000 |
| `r2-event-record-reserved` | the record's reserved word is not zero | KILLED | `test_scriptabi`: test_scriptabi: got 9, expected 0 |
| `r3-picker-duplicate-targetable` | a later joint of a name an earlier one has can be chosen (and writes a name that reaches the first) | KILLED | `test_skeletal`: test_skeletal: a second Hand cannot be chosen (the name finds the first) and says it is not the first: 'Hand' |
| `r3-picker-duplicate-same-label` | two joints of one name are listed under one label (one ImGui id) | KILLED | `test_skeletal`: test_skeletal: a second Hand cannot be chosen (the name finds the first) and says it is not the first: 'Hand' |
| `r3-picker-unnamed-targetable` | a joint with no name can be chosen, and choosing it writes the empty name, which finds nothing | KILLED | `test_skeletal`: test_skeletal: a joint with no name cannot be chosen (an empty name finds nothing) and is listed as unnamed, by its number: ' |
| `r3-picker-unnamed-label-empty` | a joint with no name is an empty row with nothing to see | KILLED | `test_skeletal`: test_skeletal: a joint with no name cannot be chosen (an empty name finds nothing) and is listed as unnamed, by its number: ' |
| `r3-picker-first-not-targetable` | the first joint of a name cannot be chosen: nothing can | KILLED | `test_skeletal`: test_skeletal: the first Root is chosen by its name |
| `r3-picker-out-of-range-chosen` | an index past the joints can be chosen | KILLED | `test_skeletal`: test_skeletal: an index past the joints is not a crash and is not chosen |
| `r4-finished-erased-while-off` | a finished tween on a switched-off entity is taken away (the header said it was seen "no later" than the next tick); the entity does not advance either way | KILLED | `test_tween`: test_tween: switched off, the step skips the entity: it is still finished five ticks later |
| `r4-stop-keeps-empty-component` | stopping every tween of an entity (id 0) leaves an empty component behind, so the next id continues the count and the entity hashes as one that tweens | KILLED | `test_tween`, `test_scriptabi`: test_tween: id 0 stops all, and the last one takes the component |
| `r5-skeletal-skip-every-empty-clip` | a clip with no keys is skipped whether or not it loops: a non-looping clip with no sidecar no longer reports its finish | KILLED | `test_skeletal`: test_skeletal: and the context exists now, with no sidecar |
| `r6-codec-sprite-events-not-written` | a flipbook's event keys are not written: lost by a save, an undo and a Play/Stop | KILLED | `test_undo`, `test_sprite`: test_undo: after undo: the flipbook's event keys survive, in order, escapes included |
| `r6-codec-boneattach-target-not-written` | a socket's target is not written: after an undo the prop follows its parent in the hierarchy, or nothing | KILLED | `test_undo`, `test_skeletal`: test_undo: after undo: the socket's target, joint and offset survive, to the bit |
| `r6-codec-boneattach-joint-not-read` | a socket's joint is not read back | KILLED | `test_undo`, `test_skeletal`: test_undo: after undo: the socket's target, joint and offset survive, to the bit |
| `r6-codec-boneattach-scale-default` | a socket's offset scale with no key reads as zero, which makes the prop vanish | KILLED | `test_skeletal`: test_skeletal: an offset that is not a vector of three numbers is the default: {"BoneAttach": {"Joint": 5, "Position": 3, "Ro |
| `r7-worldpos-walk-quadratic` | the cycle guard rescans the whole chain for every ancestor again: the square of the depth, which the test is there to see (and must still see after it repeats a measurement) | KILLED | `test_scriptabi`: test_scriptabi: four times the depth (a chain) costs 15.317630 times as much, in the best of four measurements: that is the sq |

## Notes

- The suites must be run from the worktree root (they read source files by relative path); a run from anywhere else fails on its own and looks like a kill.
- Mutant builds take 2 to 25 seconds each (the codec and the script engine are the slow ones), on two jobs, one build at a time.
- Nothing here changed a source file: `git status` of the scratch worktree shows only the tests copied into it.

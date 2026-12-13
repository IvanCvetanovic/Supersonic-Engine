# S10 review pass: mutants and the statement-deletion sweep (13 December 2026)

The review of S10 (`0c09aac..34f7a94`) found real defects and the pass fixed them (commits `68c6e52`, `c5f9012`, `20d1232`, `bfa4927`, `e174a2c`, `d30aa35`, the closing ones below). This folder is what the fixes were asked, in the same shape as
[the first round](../2026-12-12-s10-mutants/README.md) (whose 183 named defects and 212 deletions are unchanged by this pass and still apply to the code it did not touch): each behaviour the fixes added was broken on purpose, one defect at a
time, in a scratch worktree, and the suites that could see it were run. A defect no suite fails is a finding: it got a case, or it is written below with its reason. The machine has no sound card, so what is held is what the mixer COMPUTES
(a headless engine renders to a buffer a test reads), never what anyone hears.

## What is here

| What | Where |
|---|---|
| The 66 named defects, one patch each, against `d30aa35` (the sources the fixes ended in; the three that were rewritten after they did not compile are the rewritten ones) | [patches/](patches/) (`<id>-<name>.patch`) |
| The same list with what each breaks, the first run's verdict and the final run's | [mutants.tsv](mutants.tsv) (and the tables below) |
| The statement-deletion sweep over every statement the review added (38), with its first and final verdict and, for the two that stay, the reason | [sweep-results.tsv](sweep-results.tsv) |
| The tool | [tools/run_mutants.py](tools/run_mutants.py); it imports `common.py` and uses `sweep.py` from [the first round](../2026-12-12-s10-mutants/tools/) |

```bash
git worktree add --detach /tmp/w1-mut-s10r <the review tip>
cmake -S /tmp/w1-mut-s10r -B /tmp/w1-mut-s10r/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DSUPERSONIC_BUILD_EDITOR=OFF     # -DSUPERSONIC_WERROR=OFF for the sweep (below)
WT=/tmp/w1-mut-s10r OUT=/tmp/s10r-out python3 docs/planning/2026-12-13-s10-mutants/tools/run_mutants.py run [IDs...]      # `dry` only checks that every replacement applies exactly once
WT=/tmp/w1-mut-s10r BASE=34f7a94 OUT=/tmp/s10r-sweep python3 docs/planning/2026-12-12-s10-mutants/tools/sweep.py list | run [files...]
```

A mutant is KILLED by the first stage that fails (the mixer's own suite for a defect in `AudioMixer`, `test_audio` and `test_audiospatial` first for `AudioEngine`, `test_audiospatial` first for `AudioSystem`, then the others), and a
defect that does not compile is reported as that and is no verdict. The sweep tree is built WITHOUT `SUPERSONIC_WERROR`, because deleting the only use of a name is a warning-as-error under it and says nothing about the tests: the first pass
of the sweep ran in the WERROR tree by mistake (seven statements did not compile), and the final pass is the one in the tree without it.

## What it found

The first run was of the 59 defects written first (R01 to R72), against the tests as they stood at `d30aa35`: 43 were caught, 2 did not compile (R04 and R15: an unused name under WERROR, rewritten with a `(void)` form) and
**14 survived**. Five of the 14 are equivalent or unreachable (below). The other nine were findings: the fixes were held at the level of "an edit reaches the mixer" and "a clip is not freed", and not at the level of what the engine remembers
about a voice and how a pose is composed. They got cases, and with them R04 and R15 and all nine are killed. Seven more defects (R46, R47, R73 to R77) were written after the sweep, with the new cases already in the tree: five are caught and
two are redundant stop conditions (below).

- **R13, R14, R15, R16, R17 (the pose).** Nothing held the ORDER the ancestors' transforms are composed in (a parent turned about an axis moves its child), the cycle guard, the 256 cap, the climb past the first parent, or an entity that has only a resolved matrix.
  Cases: `testTheClimbToASourcesAncestorsIsBounded` (a 300-deep chain is composed from the nearest 256, a two-entity cycle once round: R14, R15, R17) and `testAPoseIsComposedParentFirstAndAMatrixOnlyEntityKeepsItsMatrix` (a turned parent: R13; a matrix-only entity: R16)
  in `test_audiospatial`, and `testAPoseStopsWhereTheTransformPassStops` (a null, a destroyed and a transform-less parent, each against what the transform pass resolves: the sweep's survivor at `AudioSystem.cpp:42`, R74, R77).
- **R53, R56, R57, R58 (the engine's record of a voice).** The record is what the engine compares an edit with, and it held for the group only by accident of the first live-edit case: nothing started a voice with a loop, a priority or a group other than the default and then edited it to
  something that the record, wrongly read, would call "no change". Case: `testAnEditIsComparedWithWhatTheVoiceWasStartedWith` in `test_audio` (a loop started by its parameters turned off by ONE call, a priority raised and put back, a voice started in a muted group moved out of it, a
  group that does not exist taken for Sfx).
- **R64 (a name that is no group, on a live voice).** The Update call mapped an unknown group name to Master and not Sfx; the first live-edit case checked only that the voice was heard, which Master and Sfx both allow. Case: block (a2) of
  `testAnEditToALiveSourcesGroupLoopAndPriorityReachesItsVoice`, with Sfx at half gain: the voice must stay at half after every Update.
- **The sweep** (38 statements the review added: 14 in `AudioMixer.cpp`, 10 in `AudioSystem.cpp`, 14 in `AudioEngine.cpp`) found the same hole in the climb's stop conditions (line 42, answered by the case above) and seven statements that cannot be deleted under WERROR, which R46, R47 and R73 (and R01 to R04, R09, R30,
  R31, R60 for the others) stand in for. **Final pass: 36 caught, 2 stay** (both equivalent, below).
- **The first round's E08** (a NaN delta to `PumpHeadlessFor` hung the test run until a timeout killed it) now FAILS BY ASSERTION: the pump's whole-frame count is bounded (`std::min(ceiling, ...)`, ten seconds of frames) and the test says so
  (`/home/user/w2-evidence/S10/red/review5-e08-nan-pump-now-fails-by-assertion.txt`: 3 failures where it was a timeout). R70 and R72 hold the two guards.

On the final tests: **59 of the 66 are killed (43 at the first run, 11 after the cases, 5 of the seven written later), 7 stay**, each equivalent or unreachable:

| id | why it stays |
|---|---|
| R33 `mode-revives-finished` | `AudioMixer::SetVoiceMode` returns early for a finished voice; without the line a finished voice's loop, priority and group are edited and nothing reads them (`mixVoice` skips a finished voice, `rebalance` and the cap count only unfinished ones, and `finished` is never cleared). A defensive early return |
| R38 `mode-same-group-fades` | a crossfade from a group to itself: `from + (chain - from) * swap` is `chain` to the bit when `from == chain`, and the case "naming the group it is already in changes nothing" compares the two outputs bit for bit, so what differs is 128 frames on the unsettled path (speed, not sound) |
| R51 `engine-mode-always-forwards` | the engine's comparison only saves the mixer's lock on every `Update`: the mixer's `SetVoiceMode` with the values a voice already has changes nothing, and `rebalance` has already run since the last event that frees a slot |
| R55 `engine-slot-unchecked` | the engine would record a group slot that does not exist; the record is read only by the comparison above, the mixer ignores the slot, and the next edit with a real group is forwarded and ignored as a same-group call. Not observable |
| R71 `pump-bound-nan-passes` | the second guard of the pump handing a NaN back: unreachable behind the first guard (R70 removes that one and is killed) |
| R75 `now-climb-null-parent` | the stop condition `parent == entt::null`: `registry.valid(entt::null)` is false, so the next test of the same line stops there anyway |
| R76 `now-climb-invalid-parent` | the stop condition `!registry.valid(parent)`: a destroyed handle holds no transform, so the third test of the same line stops there anyway. The three overlap because they are the transform pass's own condition, written the same way on purpose; removing all three (R74) and the one that is not redundant (R77) is caught |

The two statements that stay in the sweep are `AudioEngine.cpp:923` (`if (!m_available) return;`: the voice map is empty whenever there is no mixer, so the lookup on the next line returns first, as R55 above) and `AudioEngine.cpp:931` (the no-change comparison: R51).

Nothing here changes a value: the mutated sources were built only in the scratch tree, and the patches are the only trace of them.

### Finding 1: a clip is not freed under a voice the cap took the place of (`IsReadingClip`, `DropFadingVoicesReading`, the engine's three calls)

| id | name | what it breaks | first run | final run |
|---|---|---|---|---|
| R01 | reading-skips-fading | a clip a fading voice reads is said to be free: AddClip replaces it under the voice | killed test_mixer | killed test_mixer |
| R02 | reading-skips-held | a clip a loop the cap holds silent reads is said to be free | killed test_mixer | killed test_mixer |
| R03 | reading-counts-finished | a one-shot that has ended still holds its clip against AddClip | killed test_mixer | killed test_mixer |
| R04 | reading-any-clip | every clip is in use while any voice plays | does not compile | killed test_mixer |
| R05 | drop-removes-live | unloading a clip also removes the voices a caller holds on it | killed test_mixer | killed test_mixer |
| R06 | drop-ignores-clip | unloading one clip ends every fading voice, of any clip | killed test_mixer | killed test_mixer |
| R07 | drop-no-erase | the fading voices are counted and never taken out of the mixer | killed test_mixer | killed test_mixer |
| R08 | drop-count-wrong | the number of voices dropped is one too many | killed test_mixer | killed test_mixer |
| R09 | stop-voices-keeps-fading | StopVoicesUsing leaves a fading voice reading the clip about to be unloaded | killed test_audio | killed test_audio |
| R10 | unload-keeps-fading | UnloadClip frees a clip a fading voice reads | killed test_audio | killed test_audio |
| R11 | addclip-replaces-anyway | AddClip replaces a clip a voice is reading | killed test_audio | killed test_audio |

### Finding 2: a source and a listener are where they are now (`currentWorldMatrix` and its two callers)

| id | name | what it breaks | first run | final run |
|---|---|---|---|---|
| R12 | now-ignores-parents | a source under a moved parent is heard at its local offset | killed test_audiospatial | killed test_audiospatial |
| R13 | now-composes-backwards | a child is moved by its parent the wrong way round | SURVIVED | killed test_audiospatial |
| R14 | now-no-cycle-guard | a hierarchy that is a cycle climbs to the cap and composes the same transforms over and over | SURVIVED | killed test_audiospatial |
| R15 | now-no-chain-cap | a very deep hierarchy costs an unbounded climb | does not compile | killed test_audiospatial |
| R16 | now-no-transform-is-identity | an entity with only a resolved matrix is heard from the origin | SURVIVED | killed test_audiospatial |
| R17 | now-stops-at-first-parent | a grandparent is not part of where a source is | SURVIVED | killed test_audiospatial |
| R18 | listener-reads-cache | the listener is heard from where the last transform pass left it | killed test_audiospatial | killed test_audiospatial |
| R19 | update-reads-cache | a source is heard from where the last transform pass left it | killed test_audiospatial | killed test_audiospatial |

### Finding 3: `ComputeSpatial` at its edges (a reference distance past the maximum, a curve that is not a number)

| id | name | what it breaks | first run | final run |
|---|---|---|---|---|
| R20 | reference-rule-dropped | a reference distance past the maximum steps from full volume to silence | killed test_audiospatial | killed test_audiospatial |
| R21 | reference-rule-strict | a reference exactly at the maximum still steps | killed test_audiospatial | killed test_audiospatial |
| R22 | reference-rule-no-range-guard | a maximum of zero (no range) moves the reference to zero | killed test_audiospatial | killed test_audiospatial |
| R23 | reference-rule-half | the reference is read as half of the maximum, not 0.9 | killed test_audiospatial | killed test_audiospatial |
| R24 | nan-curve-not-silent | an infinite factor with an infinite maximum is a NaN gain | killed test_audiospatial | killed test_audiospatial |
| R25 | nan-curve-is-full | a curve that is not a number is full volume | killed test_audiospatial | killed test_audiospatial |
| R26 | finite-curve-unclamped | a curve that goes negative is a negative gain | killed test_audiospatial | killed test_audiospatial |

### Finding 4, the mixer: `SetVoiceMode` and the crossfade (`mixVoice`)

| id | name | what it breaks | first run | final run |
|---|---|---|---|---|
| R30 | mode-loop-ignored | the loop flag of a playing voice does not change | killed test_mixer | killed test_mixer |
| R31 | mode-priority-ignored | the priority of a playing voice does not change | killed test_mixer | killed test_mixer |
| R32 | mode-group-ignored | the group of a playing voice does not change | killed test_mixer | killed test_mixer |
| R33 | mode-revives-finished | a finished voice is edited (it is not rendered, so nothing is heard) | SURVIVED | SURVIVED |
| R34 | mode-group-immediate | a heard voice changes group with a step, not a crossfade | killed test_mixer | killed test_mixer |
| R35 | mode-from-group-unset | the crossfade starts from the default group, not from the one the voice was in | killed test_mixer | killed test_mixer |
| R36 | mode-swap-starts-done | the crossfade is over before it starts | killed test_mixer | killed test_mixer |
| R37 | mode-slot-unchecked | a group that is not one of the sixteen indexes past the table | killed test_mixer | killed test_mixer |
| R38 | mode-same-group-fades | naming the group the voice is in starts a crossfade from it to itself | SURVIVED | SURVIVED |
| R39 | mode-no-rebalance | a voice moved into a muted group keeps its slot against a held loop | killed test_mixer | killed test_mixer |
| R40 | mix-swap-not-advanced | a crossfade never finishes | killed test_mixer | killed test_mixer |
| R41 | mix-swap-not-unsettled | the block takes the new group's gain whole, whatever the crossfade says | killed test_mixer | killed test_mixer |
| R42 | mix-swap-reversed | the crossfade runs from the new group to the old | killed test_mixer | killed test_mixer |
| R43 | mix-swap-from-new | the crossfade starts from the new group: no fade | killed test_mixer | killed test_mixer |
| R44 | mix-loop-off-wraps | a loop turned off after its last frame goes round once more | killed test_mixer | killed test_mixer |
| R45 | mix-loop-off-renders | a loop turned off after its last frame renders one more frame from the top | killed test_mixer | killed test_mixer |

### Statements of the sweep that could not be deleted under `SUPERSONIC_WERROR`, written as the defect they stand for

| id | name | what it breaks | first run | final run |
|---|---|---|---|---|
| R46 | mix-swap-blend-dropped | the crossfade between two groups is computed and not applied: the voice jumps to the new group at once | killed test_mixer | killed test_mixer |
| R47 | reading-never | no clip is ever in use: AddClip replaces one under a playing voice | does not compile | killed test_mixer |

### Finding 4, the engine: the record of what a voice has (`VoiceRecord`, `SetVoiceMode`)

| id | name | what it breaks | first run | final run |
|---|---|---|---|---|
| R50 | engine-mode-noop | the engine passes nothing on | killed test_audio,test_audiospatial | killed test_audio,test_audiospatial |
| R51 | engine-mode-always-forwards | the mixer is asked every frame, whether or not anything changed | SURVIVED | SURVIVED |
| R52 | engine-record-loop-stale | the engine forgets what it last told the voice about the loop flag | killed test_audio,test_audiospatial | killed test_audio,test_audiospatial |
| R53 | engine-record-priority-stale | the engine forgets what it last told the voice about its priority | SURVIVED | killed test_audio |
| R54 | engine-record-group-stale | the engine forgets what it last told the voice about its group | killed test_audio,test_audiospatial | killed test_audio,test_audiospatial |
| R55 | engine-slot-unchecked | the engine records a group that does not exist | SURVIVED | SURVIVED |
| R56 | play-record-loop-wrong | a voice started as a loop is recorded as a one-shot | SURVIVED | killed test_audio |
| R57 | play-record-priority-wrong | a voice started at another priority is recorded at 128 | SURVIVED | killed test_audio |
| R58 | play-record-group-wrong | a voice started in another group is recorded in Sfx | SURVIVED | killed test_audio |

### Finding 4, `AudioSystem::Update`: the call that sends a source's edits

| id | name | what it breaks | first run | final run |
|---|---|---|---|---|
| R60 | update-mode-not-sent | an edited Group, Looping or Priority never reaches the voice | killed test_audiospatial | killed test_audiospatial |
| R61 | update-loop-not-sent | Looping is not passed | killed test_audiospatial | killed test_audiospatial |
| R62 | update-priority-not-sent | Priority is not passed | killed test_audiospatial | killed test_audiospatial |
| R63 | update-group-not-sent | Group is not passed | killed test_audiospatial | killed test_audiospatial |
| R64 | update-unknown-group-is-master | a group nobody defined is the Master bus once the voice is playing | SURVIVED | killed test_audiospatial |

### The pump's bound (`PumpHeadlessFor`, the E08 of the first round)

| id | name | what it breaks | first run | final run |
|---|---|---|---|---|
| R70 | pump-first-guard-dropped | a NaN delta reaches the carry (E08 of the first pass, which only a timeout caught) | killed test_audiospatial | killed test_audiospatial |
| R71 | pump-bound-nan-passes | the second guard hands a NaN carry back (unreachable behind the first) | SURVIVED | SURVIVED |
| R72 | pump-bound-too-low | a stall of ten seconds renders only one | killed test_audiospatial | killed test_audiospatial |

### `StopVoicesUsing`, the sweep's statement as a defect

| id | name | what it breaks | first run | final run |
|---|---|---|---|---|
| R73 | stop-voices-stops-nothing | StopVoicesUsing finds no voice of the file | killed test_audio | killed test_audio |

### The climb's three stop conditions, whole and one at a time

| id | name | what it breaks | first run | final run |
|---|---|---|---|---|
| R74 | now-climb-no-stop-conditions | the climb goes past a null parent, a destroyed one and one with no transform | killed test_audiospatial | killed test_audiospatial |
| R75 | now-climb-null-parent | a root that carries a hierarchy component with a null parent is composed with the null entity | SURVIVED | SURVIVED |
| R76 | now-climb-invalid-parent | a destroyed parent is composed | SURVIVED | SURVIVED |
| R77 | now-climb-no-transform-parent | a parent that only groups is composed as if it had a transform | killed test_audiospatial | killed test_audiospatial |

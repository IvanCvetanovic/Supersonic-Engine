# S27 mutation pass (card S27, branch `wave3/d`, 18 and 19 December 2026)

What was done to the code S27 added, to find out whether the tests that came with it can fail. Nothing here is run by `ctest` or by CI: it is the record of one pass, with the tools that made it, so a later change to the same code can run it again.

Two kinds of mutation, both in a scratch worktree (`/tmp/w3-mut-s27`, a detached checkout of the commit under test with its own Ninja Release tree, `SUPERSONIC_WERROR=ON`; removed afterwards) and never in the working tree:

1. **Hand-written mutants** (`tools/mutants_s27.py`, run by `tools/run_mutants.py`, S18's harness): 105, each one edit of one place in the source, each with the reason it should matter. `patches/` holds each as a unified diff. A mutant is built, the suites that can see it are run, and it is KILLED when one of them fails (a hang over two minutes counts), SURVIVED when none does, BUILD-ERROR when `-Werror` refuses it (those were rewritten so that the variable they orphan is still used, and are never counted as results). A mutant that no test can tell from the original is argued equivalent, in the table below, or is a finding.
2. **Statement deletion** (`tools/sweep.py`, driven by `tools/run_sweeps.sh`): every single-line statement the card ADDED to nine files (the hunks of `git diff -U0 3e4620e`), deleted one at a time, the suites that cover the file run, the file restored. A candidate whose deletion does not compile (a declaration, a variable another line reads) is NOT-A-MUTANT and says so. The survivors were then written tests for, or argued equivalent, and re-run alone against the stronger suite (`tools/run_resweeps.sh`, `SWEEP_ONLY` being the harness's own switch for a second tier).

```bash
cd docs/planning/2026-12-18-s27-mutants/tools
MUTANTS_MODULE=mutants_s27 SUPERSONIC_REQUIRE_DEVICE=1 python3 run_mutants.py <scratch worktree> .. all > ../results/mutants-final.tsv
./run_sweeps.sh <scratch worktree> ../results        # the first tier (about half an hour with two jobs)
./run_resweeps.sh <scratch worktree> ../results      # the survivors again, against the final tests
```

## At a glance

| Pass | Tests | Killed | Survived | Build error | File |
|---|---|---|---|---|---|
| Mutants, first run | the suites as step 5 left them | 80 | 19 | 6 | `results/mutants-first.tsv` |
| **Mutants, the whole list again** | **the final tests** (`test_feedback`, 20541 checks) | **101** | **4, argued equivalent** | **0** | `results/mutants-final.tsv` |
| Statement deletion, first tier | the tests of the first pass, ten of the new cases already in | 183 | 42 | 196 not-a-mutant | `results/sweep-*.tsv` |
| Statement deletion, the 42 survivors again | the final tests | 27 | 15, argued equivalent | 0 | `results/resweep-*.tsv` |

The first tier's 421 candidates are in nine files: `PresentationRandom.cpp` 9, `Effects.cpp` 73, `SoundCue.cpp` 125, `AnimationFeedback.cpp` 45, `ScriptEffectsBlock.cpp` 14, `ScriptEngine.cpp` 42, `AudioSystem.cpp` 110, `AssetRepointer.cpp` 1 and `ComponentCodec.cpp` 2.

**What the first pass asked for.** Nineteen mutants survived the first run and fifteen of them are now killed, each by a case written for it (the last four are equivalent, below): `eb-flags` (the block drops the flags this engine does not know), `au-ordinal` and `au-ordinal-clock` (three sounds of one cue and key in one drain are ordinals 0, 1, 2, and a sprite sound and a frame sound have separate counts), `au-pitch`, `au-group`, `au-empty-return` and `au-restore` (a refused sound leaves the cue's memory as it was), `ef-stop-min`, `ef-play-flag-scale`, `ef-play-flag-life`, `se-td-guard` (the lifetime script given a context without what it needs), `se-stop-cap`, `af-sprite-finished`, `af-warn-once` and `af-nonfinite`. The statement sweep then asked for more cases (a reversed or NaN `Lerp` range is its bottom; a stop that ends an effect sooner rewrites its end and adds no second entry; a stop with no room in the script's state writes nothing and says so; a `Lifetime` is written for a root whose lifetime script has none; a prefab that is not there leaves no script behind it; a failed effect is not counted in `outSpawned`; an effect that cannot be named is not queued; the empty and the full-id registries; text that is not JSON is called that; a cue file that is missing or refused is one log line; a refused sprite effect is one log line a pass; a skeletal Finished entry and a destroyed entity name nothing; a source's start is the cue's draw for the frame, the key and its start number; a refused start leaves the memory of the starts that sounded; a cap-refused one-shot is over; a plain source that finished its file sounds when it is given a cue; a cue's multipliers are the neutral ones when it is taken away; an edit made while a cue source sounds reaches the voice; a reloaded cue stops its voice), and each is a separate `test_feedback` function.

## The mutants that stay alive, and why

| Mutant | Why no test can tell it from the original |
|---|---|
| `ef-lifetime-step-nan` | an infinite step gives `seconds / inf + 0.5` = 0.5, whose floor is 0, and the floor of one tick reads it as 1: the guard is a second way to the same answer |
| `ef-give-enabled` | `ScriptComponent::isEnabled` is `true` by default, so the assignment states what the component already is |
| `se-stop-sort` | `Effects::Stop` touches only its own subtree and the end it writes does not depend on which other effect was stopped first |
| `pr-lerp-order` | with `hi == lo` the interpolation is `lo + 0 * unit`, which is `lo`; a reversed range and a NaN top are held by the case the sweep asked for |

The fifteen statements the second tier leaves alive, each read in the source:

| Statement | Why it is not observable |
|---|---|
| `AnimationFeedback.cpp:15`, `SoundCue.cpp:223` and `:263` (`if (auto* found = registry.ctx().find<T>()) return *found;`) | `registry.ctx().emplace<T>()` is `try_emplace` in EnTT 3.13.2 and returns the existing object, so the `find` is a shortcut that avoids constructing a `T` |
| `SoundCue.cpp:25` (`if (std::isnan(number)) return false;`) | JSON has no word for a NaN (`Volume: NaN` is refused as not JSON, held by the refusal table), and a literal `1e999` is an infinity and is clamped; the guard is for the helper called on a number the parser did not make |
| `SoundCue.cpp:161` and `:176` (`reserve`) | a capacity, not a value |
| `Effects.cpp:93` (the clamp after `ScaleCount`) | `ScaleCount` already returns at most `kMaxScaledCount` |
| `Effects.cpp:116` and `:180` (`isEnabled = true`) | the component's default is `true` |
| `ScriptEngine.cpp:2097` (`if (root == entt::null \|\| !registry.valid(root)) continue;`) | `Effects::Stop` begins with the same test and returns false |
| `AudioSystem.cpp:105` and `:106` (`found = true;`, `break;` in the drain's tally) | an entry is made only when none matches, so the tally never holds two of one (cue, key, clock) and a missing `found = true` only appends a copy the next lookup never reaches, and a missing `break` finds the same single entry |
| `AudioSystem.cpp:128` and `:129` (`params.group = Sfx;`, `params.priority = 128;`) | the defaults of `AudioPlayParams` are `Sfx` and 128 |
| `AudioSystem.cpp:317` (`source.cueResolved.clear();` after `ReloadClip` stops the voice) | `cueResolved` is read only while the source's voice is valid (the voice that has just been made invalid), and is written again when the next voice starts |

## The mutants

Ids read `<area>-<what>`: `ef` Effects (the arithmetic, `Play`, `Stop`), `eb` the effects block, `se` ScriptEngine (the queue and the `commands` step), `af` the animation glue, `au` the audio system (the drain and the cue source), `sc` the sound cue, `pr` the presentation stream. The last column is the first thing the first failing suite said (`SUPERSONIC_REQUIRE_DEVICE=1`, GCC 13.3, lavapipe, final tests).

| Mutant | What it breaks | First run | Final | Caught by (first failing check) |
|---|---|---|---|---|
| `ef-lifetime-no-half` | a lifetime is floored to a tick and not rounded to the nearest | KILLED | KILLED | `test_feedback`: got 14, expected 15 |
| `ef-lifetime-min` | a lifetime shorter than half a tick is no ticks at all | KILLED | KILLED | `test_feedback`: lifetime 0.001000 s at a step of 0.016667 is 1 ticks, not 0 |
| `ef-lifetime-cap` | the longest lifetime is one tick short of 2^24 | KILLED | KILLED | `test_feedback`: got 16777215, expected 16777216 |
| `ef-scale-infinite` | an infinite count scale is the largest count and not no scale | KILLED | KILLED | `test_feedback`: got 1048576, expected 7 |
| `ef-scale-floor-one` | a count scaled to under half is nothing | KILLED | KILLED | `test_feedback`: got 0, expected 1 |
| `ef-stop-hair` | one second at 50 Hz costs a tick of its own (51) | KILLED | KILLED | `test_feedback`: got 51, expected 50 |
| `ef-tint-alpha` | the start alpha is not multiplied by the tint's | KILLED | KILLED | `test_feedback`: the root's emitter: the tint's rgb at both ends, each alpha halved (0.8 and 0.5) |
| `ef-play-position` | the root stays where the prefab put it | build error (rewritten), then killed | KILLED | `test_feedback`: the root is where it was asked |
| `ef-play-flag-colour` | a colour is applied whether or not the flag asked for it | KILLED | KILLED | `test_feedback`: the colours are not touched by a count |
| `ef-play-nan-colour` | a colour that is not a number is written into the emitters | KILLED | KILLED | `test_feedback`: a NaN tint changes no colour |
| `ef-give-other` | another script on the root is given a Lifetime parameter and nothing is said | KILLED | KILLED | `test_feedback`: a root with another script keeps it and gains no Lifetime |
| `ef-stop-emitter` | a stopped effect keeps emitting | KILLED | KILLED | `test_feedback`: the emitters of the whole subtree stop emitting |
| `ef-stop-subtree` | only the root's own emitter is stopped | KILLED | KILLED | `test_feedback`: the emitters of the whole subtree stop emitting |
| `ef-stop-lengthen` | a second stop moves the end | KILLED | KILLED | `test_feedback`: gone on the 150th: the second stop did not move it |
| `ef-stop-ran` | the end is counted from the effect's first run and not from the stop | KILLED | KILLED | `test_feedback`: alive until its particles have had their 2.5 seconds |
| `se-td-ge` | the entity ends a tick late | KILLED | KILLED | `test_feedback,test_scripts`: test_feedback: got 16, expected 15 |
| `se-td-endat` | a stop can lengthen an effect | KILLED | KILLED | `test_feedback,test_scripts`: test_feedback: and gone on the 150th tick after the stop |
| `se-td-store` | the run count is not kept | KILLED | KILLED | `test_feedback,test_scripts`: test_feedback: got 0, expected 15 |
| `se-td-step` | the lifetime is read in ticks of 1/60 whatever the fixed step is | KILLED | KILLED | `test_feedback`: Lifetime 0.500000 at step 0.033333: gone at the end of tick 15 |
| `se-td-default` | an effect with no Lifetime lives one tick and not a second | KILLED | KILLED | `test_feedback`: the shorter effect ending leaves the others |
| `se-q-cap` | a tick can queue one effect past the cap of 256 | KILLED | KILLED | `test_feedback`: 256 spawns a frame in all, spawnPrefab's and playEffect's together: 57 |
| `se-q-params` | an effect asked for with parameters is spawned plain | KILLED | KILLED | `test_feedback,test_scriptabi,test_scripts`: test_feedback: with the colour and the count asked for |
| `se-q-position` | an effect is made at the origin | KILLED | KILLED | `test_feedback,test_scriptabi,test_scripts`: test_feedback: at the position asked for |
| `se-q-reserve` | the effect is made with an id of its own and the token names nothing | KILLED | KILLED | `test_feedback,test_scriptabi`: test_feedback: the root is made when the commands are applied, and the token names it |
| `eb-flags` | a flag of a later minor is read as a part this engine has | survived, then killed | KILLED | `test_feedback`: with the colour flag and the bits it does not know dropped |
| `af-prefix-anywhere` | a name that has `cue:` anywhere is a cue | KILLED | KILLED | `test_feedback`: ' cue:a' names nothing |
| `af-sprite-counter` | a sprite cue's counter is not the tick | KILLED | KILLED | `test_feedback`: the cue's path, the tick as the counter |
| `af-sprite-flag` | a sprite cue is marked as a frame request | KILLED | KILLED | `test_feedback`: the cue's path, the tick as the counter |
| `af-skeletal-flag` | a skeletal cue is not marked as a frame request, and its counter is 0 | KILLED | KILLED | `test_feedback`: marked as a frame-clock request, with the path and the position |
| `af-skeletal-spawn` | a skeletal effect is made, from frame state | KILLED | KILLED | `test_feedback`: no spawn is queued and no id reserved |
| `af-cap` | the queue holds one past its bound | KILLED | KILLED | `test_feedback`: 256 are held and the rest are counted |
| `af-key` | every entity's footstep is the same draw | KILLED | KILLED | `test_feedback`: the entity's salt as the key (its stable id) |
| `au-ordinal` | two sounds of one cue and key in a frame draw alike | survived, then killed | KILLED | `test_feedback`: sound 3 is the cue's draw for ordinal 2 on its own clock (clip, volume, pitch and counter) |
| `au-key` | the entity's key is not in the draw | KILLED | KILLED | `test_feedback`: tick 1 sounds the clip the cue's draw for that tick says: generated:c |
| `au-restore` | a sound the engine did not start is remembered by the cue | survived, then killed | KILLED | `test_feedback`: and the cue did not count it, remember its clip or begin its cooldown |
| `au-gain-zero` | a sound from past the range starts a voice at no volume | KILLED | KILLED | `test_feedback`: the near one and the one ten units away start a voice, the one past the range does not |
| `au-drain-spent` | a request is played again every frame | KILLED | KILLED | `test_feedback`: the request is spent by the update that follows it, and one sound starts |
| `sc-cooldown-eq` | a cue is quiet for the whole cooldown and one instant more | KILLED | KILLED | `test_feedback`: exactly the cooldown later plays |
| `sc-norepeat` | NoRepeat repeats | KILLED | KILLED | `test_feedback`: play 2 is clip 0, not 1 |
| `sc-shuffle-swap` | a shuffle round begins with the clip the last one ended on | KILLED | KILLED | `test_feedback`: tests/cues/shuffle4.cue: play 8 is 0 |
| `sc-last` | the cue forgets what it played | KILLED | KILLED | `test_feedback`: play 2 is clip 0, not 1 |
| `sc-volume-draw` | volume and pitch are one draw | KILLED | KILLED | `test_feedback`: counter 0 volume bits |
| `pr-ordinal` | the ordinal is not in the key | KILLED | KILLED | `test_feedback`: key of (0, 0, 0, 1) |
| `pr-caller` | the caller is not in the key | KILLED | KILLED | `test_feedback`: key of (0, 0, 1, 0) |
| `pr-below` | a pick is out of range | KILLED | KILLED | `test_feedback`: got 19, expected 9 |
| `ef-lifetime-ceil` | a lifetime rounds up a tick when it is not a whole number of ticks | KILLED | KILLED | `test_feedback`: got 16, expected 15 |
| `ef-lifetime-step-nan` | an infinite step is a lifetime of no ticks and not one | SURVIVED | SURVIVED | EQUIVALENT: an infinite step gives `seconds / inf + 0.5` = 0.5, whose floor is 0, and the floor of one tick reads it as 1; the guard the mutant removes is a second way to the same answer |
| `ef-scale-no-half` | a count is floored and not rounded to the nearest | KILLED | KILLED | `test_feedback`: got 1, expected 2 |
| `ef-scale-cap` | the largest scaled count is one short of the cap | KILLED | KILLED | `test_feedback`: got 1048575, expected 1048576 |
| `ef-stop-floor` | a stopped effect ends before its last particle has gone | KILLED | KILLED | `test_feedback`: got 89, expected 90 |
| `ef-stop-min` | an effect with no emitters ends in no ticks | survived, then killed | KILLED | `test_feedback`: got 0, expected 1 |
| `ef-tint-end` | the end colour is not tinted | KILLED | KILLED | `test_feedback`: the root's emitter: the tint's rgb at both ends, each alpha halved (0.8 and 0.5) |
| `ef-scale-rate` | the rate is not scaled | KILLED | KILLED | `test_feedback`: the capacity and the rate of the root's emitter are halved |
| `ef-scale-bursts` | the bursts are not scaled | KILLED | KILLED | `test_feedback`: and its bursts: 10 to 5, and 3 to 2 (a half rounds up) |
| `ef-scale-capacity` | the capacity is not scaled | KILLED | KILLED | `test_feedback`: and the count scale of the same record still applies |
| `ef-play-flag-scale` | a count scale is applied whether or not the flag asked for it | survived, then killed | KILLED | `test_feedback`: only the colour's flag: the counts and the lifetime are the prefab's |
| `ef-play-flag-life` | a lifetime is given whether or not the flag asked for it | survived, then killed | KILLED | `test_feedback`: only the colour's flag: the counts and the lifetime are the prefab's |
| `ef-play-usable` | a lifetime that is not a number is written into the parameter | build error (rewritten), then killed | KILLED | `test_feedback`: an unusable lifetime is written as one tick's seconds |
| `ef-usable-fallback` | the same: the fallback of an unusable lifetime is gone | build error (rewritten), then killed | KILLED | `test_feedback`: an unusable lifetime is written as one tick's seconds |
| `ef-give-replace` | a root that has the lifetime script keeps its authored lifetime | build error (rewritten), then killed | KILLED | `test_feedback`: an authored Lifetime of ten seconds is replaced by the quarter second |
| `ef-give-enabled` | the script given to a script-less root is not enabled | SURVIVED | SURVIVED | EQUIVALENT: `ScriptComponent::isEnabled` is `true` by default (`Components.hpp`), so the assignment states what the component already is |
| `ef-stop-longest` | the end waits for no particle | KILLED | KILLED | `test_feedback`: alive until its particles have had their 2.5 seconds |
| `ef-stop-script-life` | the script given to a script-less root ends it after a tick whatever the stop says | KILLED | KILLED | `test_feedback`: FAIL /tmp/w3-mut-s27/tests/test_feedback.cpp:1612 |
| `ef-stop-other` | a root with another script is written an end it will never read, and the stop says it ended it | KILLED | KILLED | `test_feedback`: a root with another script is not ended by Stop |
| `ef-stop-invalid` | a stale root is read | KILLED | KILLED | `test_feedback`: [AudioEngine] headless (no device). |
| `se-td-endat-negative` | an unset end (-1) ends the entity at once | KILLED | KILLED | `test_feedback,test_scripts`: test_feedback: got 1, expected 15 |
| `se-td-guard` | a context with no data block is dereferenced | survived, then killed | KILLED | `test_feedback`: exit 139 |
| `se-stop-cap` | a tick can queue one stop past the cap | survived, then killed | KILLED | `test_feedback`: 256 stops are queued in a tick and the rest are refused: 257 |
| `se-stop-sort` | the stops are applied in descending id order (EQUIVALENT if Stop is idempotent in the order of distinct effects) | SURVIVED | SURVIVED | EQUIVALENT: `Effects::Stop` touches only its own subtree and the end it writes does not depend on which other effect was stopped first, so descending id order gives the same world |
| `se-stop-unique` | two stops of one effect are both applied (EQUIVALENT: a second stop never lengthens the first) | build error (rewritten), then killed | KILLED | `test_feedback`: three stops of one effect are one stop: 3 |
| `se-stop-after-spawns` | the queued stops do nothing | KILLED | KILLED | `test_feedback,test_scriptabi,test_scripts`: test_feedback: a stopped effect has the lifetime script that ends it |
| `eb-colour` | the tint's alpha is lost | KILLED | KILLED | `test_feedback,test_scripts`: test_feedback: with the colour and the count asked for |
| `eb-null-position` | a null position is dereferenced | KILLED | KILLED | `test_feedback`: exit 139 |
| `eb-null-opaque` | a null opaque is dereferenced | KILLED | KILLED | `test_feedback,test_scriptabi`: test_feedback: exit 139 |
| `af-prefix-empty` | `cue:` alone is a cue with no path | KILLED | KILLED | `test_feedback`: 'cue:' names nothing |
| `af-prefix-fx-empty` | `fx:` alone is an effect with no path | KILLED | KILLED | `test_feedback`: 'fx:' names nothing |
| `af-prefix-swapped` | a cue is an effect | KILLED | KILLED | `test_feedback`: cue: names a cue, and the path is what follows |
| `af-sprite-finished` | a Finished entry is read as a name (EQUIVALENT: it has none) | survived, then killed | KILLED | `test_feedback`: the sprite cue of that entity is heard from the origin too, and the two Finished entries mad... |
| `af-sprite-valid` | an event on an entity that is gone is read | KILLED | KILLED | `test_feedback`: an entity that is gone, and a Finished entry, queue nothing |
| `af-sprite-position` | an effect is made at the origin | KILLED | KILLED | `test_feedback,test_simdriver`: test_feedback: at the entity's WORLD position (its parent's x added) |
| `af-skeletal-kind` | a skeletal key is ignored | KILLED | KILLED | `test_feedback`: marked as a frame-clock request, with the path and the position |
| `af-skeletal-refuse` | a refused effect is not counted | KILLED | KILLED | `test_feedback`: the three effects are refused and counted, and the log line is the first and only |
| `af-warn-once` | the refusal is logged on every key | survived, then killed | KILLED | `test_feedback`: and the log says so once: 4 |
| `af-dropped` | a refused request is not counted | KILLED | KILLED | `test_feedback`: 256 are held and the rest are counted |
| `af-nonfinite` | a position that is not a number is queued | survived, then killed | KILLED | `test_feedback`: the cue of an entity whose position is NaN is heard from the origin |
| `au-frame-counter` | a frame request is drawn for the counter it carries (0) | KILLED | KILLED | `test_feedback`: and its counter is the audio system's frame count (7), not the one the request carried |
| `au-tick-counter` | a tick request is drawn for the frame count | KILLED | KILLED | `test_feedback`: tick 1 sounds the clip the cue's draw for that tick says: generated:b |
| `au-ordinal-clock` | a tick request and a frame request share their ordinals | survived, then killed | KILLED | `test_feedback`: sound 2 is the cue's draw for ordinal 0 on its own clock (clip, volume, pitch and counter) |
| `au-now` | a cooldown never ends | KILLED | KILLED | `test_feedback`: and one after the second is heard |
| `au-volume` | distance does not make a sound quieter | KILLED | KILLED | `test_feedback`: the near one is at the cue's volume, the one ten units away quieter |
| `au-cue-volume` | the cue's volume is lost | KILLED | KILLED | `test_feedback`: at the cue's volume and pitch |
| `au-pan` | a sound from the right is heard in the middle | KILLED | KILLED | `test_feedback`: and a sound to the listener's right is panned right |
| `au-pitch` | the cue's pitch is lost | survived, then killed | KILLED | `test_feedback`: sound 0 is the cue's draw for ordinal 0 on its own clock (clip, volume, pitch and counter) |
| `au-group` | the sound is in another group | survived, then killed | KILLED | `test_feedback`: pausing the Music group does not touch it |
| `au-played-clear` | what the last drain started is kept | KILLED | KILLED | `test_feedback`: the request is spent by the update that follows it, and one sound starts |
| `au-empty-return` | EQUIVALENT: an empty queue is a loop of nothing (but the histories are made) | survived, then killed | KILLED | `test_feedback`: nothing was made for an empty queue |
| `au-update-call` | the audio system never drains the queue | build error (rewritten), then killed | KILLED | `test_feedback`: the request is spent by the update that follows it, and one sound starts |
| `au-cue-missing` | a missing cue is dereferenced | KILLED | KILLED | `test_feedback`: exit 139 |
| `sc-cooldown-first` | a cue that has never sounded is in its cooldown at time 0 | KILLED | KILLED | `test_feedback`: the first sound plays at time 0 |
| `sc-now-nan` | a time that is not a number is kept as the cue's last sound | KILLED | KILLED | `test_feedback`: and is remembered at time 0 |
| `sc-empty` | a cue with no clip that can play is asked for one | KILLED | KILLED | `test_feedback`: exit 136 |
| `sc-plays` | the cue forgets how many it has played | KILLED | KILLED | `test_feedback`: got 0, expected 16 |
| `sc-last-at` | the cue forgets when it played | KILLED | KILLED | `test_feedback`: and starts the next cooldown from there |
| `sc-clip-draw` | the clip and the volume are one draw | KILLED | KILLED | `test_feedback`: counter 0 picks clip 0, not 1 |
| `pr-lerp-order` | EQUIVALENT: hi == lo is lo + 0 * unit | SURVIVED | SURVIVED | EQUIVALENT: with `hi == lo` the interpolation is `lo + 0 * unit`, which is `lo`, and a NaN is caught by either comparison; a reversed range is held by `testBelowAndLerpAreIntegerAndOnceRounded` (it was a survivor of the statement sweep until that case was written) |


## The review pass of the fixes (19 December 2026)

An independent review of the step (two reviewers, sixteen findings) was checked against the code, and every fix it asked for was tried to be wrong, one edit at a time, in a scratch worktree (`/tmp/w3-mut-s27`, a detached checkout of the commit under test with a Ninja Release tree of its own, `SUPERSONIC_WERROR=ON`, removed afterwards). The fixes: the drain's ordinal counted per (cue, key, clock, TICK) and no longer per drain; `Effects::tickSecondsOf` reading the step as the driver does; the Inspector's Cue field applied on Enter or when left; Retry Load; and the driver-level case of a timed effect at four frame cadences. The module is `tools/mutants_s27_review.py` (`MUTANTS_MODULE=mutants_s27_review python3 run_mutants.py <scratch> <out> all`), the patches are in `patches/` (`au-ord-*`, `tk-*`, `in-*`, `dr-*`), and the results are `results/review-mutants-first.tsv` (against the cases the fixes came with) and `results/review-mutants-final.tsv` (against the final ones). `tools/mutants_s27.py`'s `au-ordinal-clock` was re-pointed at the text the fix moved.

| Pass | Tests | Killed | Survived | Build error |
|---|---|---|---|---|
| Mutants, first run | the cases the fixes came with (`test_feedback`, 20787 checks) | 19 | 4 | 3 (the harness's `-Werror` on an unused variable: rewritten to still use it) |
| **Mutants, again** | **the final cases** (`test_feedback`, 20814 checks) | **25** | **1, argued equivalent** | 0 |
| Statement deletion (`tools/run_review_sweeps.sh`, the statements the pass added to `AudioSystem.cpp`, `Effects.cpp`, `InspectorPanel.cpp`) | the final cases | 1 | 0 | 6 candidates are not a mutant (a deleted declaration or return does not build); the hand-written mutants above are the coverage of those |

**What the first run asked for.** Four survivors, each now killed by a case written for it, which is the finding of the mutation pass: `au-ord-key-ignored`, `au-ord-cue-ignored` and `au-ord-counter-always` (the first ordinal case used one cue and one entity and frame requests that all carry the counter 0, so a tally that dropped the key, the cue or the counter from its match was the same program: `testTheDrainsOrdinalIsPerCueKeyClockAndTickAndNothingWider` puts two entities, two cues, the next tick and two frame requests with different counter fields in one drain and holds each sound to `SoundCue::Resolve`); `tk-always-default` (every degenerate step falls back to 1/60, so a `tickSecondsOf` that never read the clock passed: `testAUsableClockStepThatIsNotTheDefaultIsTheOneStopCountsIn`, a stop at 1/30 and at 1/120 ends after 75 and 300 ticks); and `in-unchanged-reports` (a box that reported a change on every leave: Enter with nothing typed must change nothing and must not clear a failure). `dr-hold-runs-scripts` (a held tick runs the scripts) is the one the driver-level case exists for, and `test_feedback` is among the suites that kill it, with `test_timecontrol` and `test_simdriver`.

**The mutant that stays alive, and why.** `in-no-enter` applies the box only on leaving it (`entered` is dropped from the condition): Enter on a box that returns true on Enter also deactivates it, so `IsItemDeactivatedAfterEdit` is true in the same frame and applies the same text; no input tells the two apart.

**An argued survivor of the first pass, re-read.** `AudioSystem.cpp`'s `found = true;` and `break;` in the tally (above): the tally now holds one entry per (cue, key, clock, tick) and a missing `found = true` or `break` still finds the first match (an entry is made only when none matches, so no two entries are ever equal), so the argument stands for the new text.

| Mutant | What it breaks | First run | Final | Caught by (first failing check) |
|---|---|---|---|---|
| `au-ord-per-drain` | the ordinal counts the sounds of a DRAIN again: two ticks a frame batched are sounds 0 and 1 and the later tick draws another variant | KILLED | KILLED | `test_feedback`: tick 2 with 2 tick(s) a frame is the cue's draw for (tick, key, ordinal 0): generated:d |
| `au-ord-counter-always` | a frame request is counted per its counter field too (the app gives every one the counter 0, so no input of the engine tells it from the original) | SURVIVED | KILLED | `test_feedback`: sound 6 (six.cue, key 11, frame) is the cue's draw for ordinal 1 |
| `au-ord-counter-never` | a sprite request never matches an earlier one of its tick: every sound of a tick is its sound 0 | KILLED | KILLED | `test_feedback`: sound 1 is the cue's draw for ordinal 1 on its own clock (clip, volume, pitch and counter) |
| `au-ord-stored-zero` | the tally remembers no tick: the second sound of a tick starts a new tally and is its sound 0 again | KILLED | KILLED | `test_feedback`: sound 1 is the cue's draw for ordinal 1 on its own clock (clip, volume, pitch and counter) |
| `au-ord-key-ignored` | two entities that sound one cue on one tick share a count: the second is its sound 1 | SURVIVED | KILLED | `test_feedback`: sound 1 (six.cue, key 12, tick 4) is the cue's draw for ordinal 0 |
| `au-ord-cue-ignored` | two cues of one entity on one tick share a count | SURVIVED | KILLED | `test_feedback`: sound 2 (alt.cue, key 11, tick 4) is the cue's draw for ordinal 0 |
| `au-ord-clock-ignored` | a tick request and a frame request of one cue and key share a count | KILLED | KILLED | `test_feedback`: sound 2 is the cue's draw for ordinal 0 on its own clock (clip, volume, pitch and counter) |
| `au-ord-from-one` | the second sound of a tick is its sound 2 and the first of a repeat is 1 | KILLED | KILLED | `test_feedback`: sound 1 is the cue's draw for ordinal 1 on its own clock (clip, volume, pitch and counter) |
| `au-ord-count-start` | the second sound of a tick is its sound 0 again | KILLED | KILLED | `test_feedback`: sound 1 is the cue's draw for ordinal 1 on its own clock (clip, volume, pitch and counter) |
| `tk-no-fallback` | a clock whose step is not a positive number is read raw (the first form) | KILLED | KILLED | `test_feedback`: stopped, the effect lives its particles' 2.5 seconds of ticks of 1/60 (a clock step of 0.000000) |
| `tk-ge` | a step of exactly 0 is read as 0 | KILLED | KILLED | `test_feedback`: stopped, the effect lives its particles' 2.5 seconds of ticks of 1/60 (a clock step of 0.000000) |
| `tk-nan` | a NaN step is read as a NaN | KILLED | KILLED | `test_feedback`: stopped, the effect lives its particles' 2.5 seconds of ticks of 1/60 (a clock step of nan) |
| `tk-negative` | a negative step is read as itself | KILLED | KILLED | `test_feedback`: stopped, the effect lives its particles' 2.5 seconds of ticks of 1/60 (a clock step of -1.000000) |
| `tk-default` | the fallback is another tick than the driver's (1/30, not 1/60) | KILLED | KILLED | `test_feedback`: an unusable lifetime is written as one tick's seconds |
| `tk-always-default` | the clock is never read (a world at 1/50 is counted at 1/60) | build error (rewritten) | KILLED | `test_feedback`: and is gone on the 75th tick after the stop (a clock step of 1/30) |
| `in-per-key` | the box applies at every key (the first form of the Cue field) | build error (rewritten) | KILLED | `test_feedback`: two keys typed: the component's cue is still the one it had (it is applied on Enter or when the box is left) |
| `in-no-leave` | the box is applied on Enter only: clicking away drops the edit | KILLED | KILLED | `test_feedback`: leaving the box with a click elsewhere applies it |
| `in-no-enter` | the box is applied when left only (Enter also leaves a box that returns true on Enter, so no input tells it from the original if it survives) | build error (rewritten) | SURVIVED | `-`: (no suite fails)  |
| `in-edit-in-place` | the box edits the component's own string: every key is the path, and nothing reports a change | KILLED | KILLED | `test_feedback`: two keys typed: the component's cue is still the one it had (it is applied on Enter or when the box is left) |
| `in-no-resize` | a path longer than the buffer is cut when it is edited | KILLED | KILLED | `test_feedback`: Enter applies what was typed (it was typed at the end of the text the click ended in) |
| `in-unchanged-reports` | leaving a box that was only clicked into reports a change (an undo step for nothing) | SURVIVED | KILLED | `test_feedback`: Enter with nothing typed changes nothing and does not clear a failure |
| `in-cue-flag` | a path that is edited after a failure keeps the failure flag: the new cue is not asked for | KILLED | KILLED | `test_feedback`: and a changed cue is a chance to load again |
| `in-retry-flag` | Retry Load does not clear the failure | KILLED | KILLED | `test_feedback`: Retry Load clears the failure |
| `in-retry-forget` | Retry Load clears the flag and the library goes on answering that the cue is missing | KILLED | KILLED | `test_feedback`: and makes the library forget the cue it remembered as missing, so the next start reads the file again |
| `dr-hold-runs-scripts` | a held tick runs the scripts: the effect ages through a hold and ends on the same tick as with none | KILLED | KILLED | `test_feedback,test_timecontrol,test_simdriver`: a counted hold of five ticks, frames of 0.016667 s: the effect was first seen gone on tick 61, not 66 (its 60 |
| `dr-hold-runs-sprites` | a held tick runs the sprite block (and with it the glue): an event is dispatched on a tick that passes no world time | KILLED | KILLED | `test_timecontrol,test_simdriver`: ticks 11 to 40 are held, tick 41 runs everything, and nothing before 11 is held |

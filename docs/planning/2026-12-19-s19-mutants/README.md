# S19 mutation pass (card S19, branch `wave4/a`, 19 December 2026)

What was done to the code S19 added, to find out whether the tests that came with it can fail. Nothing here is run by `ctest` or by CI: it is the record of one pass, with the tools that made it, so a later change to the same code can run it again.

Two kinds of mutation, both in a scratch worktree (`/tmp/w4-mut-s19`, a detached checkout of `202cd13`, the commit that ends step 5, with its own Ninja Release tree, `SUPERSONIC_WERROR=ON`, and the tests of the pass copied in; removed afterwards) and never in the working tree:

1. **Hand-written mutants** (`tools/mutants_s19.py`, run by `tools/run_mutants.py`, S27's harness): 121, each one edit of one place in the source, each with the reason it should matter. `patches/` holds each as a unified diff. A mutant is built, the suites that can see it are run, and it is KILLED when one of them fails (a hang over two minutes counts), SURVIVED when none does, BUILD-ERROR when `-Werror` refuses it. **One change to the harness:** every suite runs under `ulimit -v 3000000` (3 GB of address space), because `ss-chain-ring` (a Parent ring that the walk up a chain no longer stops at) pushes to a vector for ever and, on a shared four-core box with other work on it, would have taken the memory of the machine before the two-minute limit ended it; under the limit it ends in an allocation failure at once (`exit 134`), which is a kill.
2. **Statement deletion** (`tools/sweep.py`, driven by `tools/run_sweeps.sh`, and `tools/run_resweeps.sh` for its second tier): every single-line statement the card ADDED to ten files (the hunks of `git diff -U0 9be84c5`, the Wave 3 integration tip the lane started from), deleted one at a time, the suites that cover the file run, the file restored. A candidate whose deletion does not compile (a declaration, a variable another line reads, a `case` label) is NOT-A-MUTANT and says so. The survivors of the first tier were then read, and each either asked for a case (written, and run again against ALL eight suites that can see any of the files) or is argued equivalent.

```bash
cd docs/planning/2026-12-19-s19-mutants/tools
MUTANTS_MODULE=mutants_s19 MUTANTS_SUITE_LIMIT=120 python3 run_mutants.py <scratch worktree> <out dir> all > ../results/mutants-final.tsv
./run_sweeps.sh <scratch worktree> ../results            # the first tier (about forty minutes with two jobs, the box shared)
./run_resweeps.sh <scratch worktree> ../results <out>    # the survivors again, against the final tests
```

## At a glance

(The mutation run of the REVIEW pass of S19, which came after this one, is the last section below: "The review pass (19 December 2026)".)

| Pass | Tests | Killed | Survived | Build error | File |
|---|---|---|---|---|---|
| Mutants, first run | the suites as step 5 left them | 98 | 12 | 11 | `results/mutants-first.tsv` |
| **Mutants, the whole list again** | **the tests after the pass's first cases** (`test_scenemanager` 287, `test_determinism` 590, `test_replay` 2503, `test_scriptabi` 1513) | **118** | **3, argued equivalent** | **0** | `results/mutants-final.tsv` |
| Statement deletion, first tier | the same tests | 123 | 26 | 158 not-a-mutant (of 307 candidates) | `results/sweep-*.tsv` |
| Statement deletion, the 26 survivors again | **the final tests** (`test_scenemanager` 307, `test_serialize` 1513, `test_replay` 2638, `test_scriptabi` 1515, `test_determinism` 590), all eight suites | 15 | **11, argued equivalent** | 0 | `results/resweep-*.tsv` |

The first tier's 307 candidates are in ten files: `GlobalState.cpp` 51, `StateHash.cpp` 8, `SceneSwitch.cpp` 60, `ScriptGlobalsBlock.cpp` 62, `RecordingSession.cpp` 36, `InputRecording.cpp` 20, `SimulationDriver.cpp` 4, `SceneManager.cpp` 24, `SceneSerializer.cpp` 39 and `ComponentCodec.cpp` 3. A run of the hand-written list takes about twenty-five minutes, the sweeps about forty, on the shared box.

Every new case of the pass was written for a mutant that was alive, so **its failing run is the mutant's**: the first run's row in the table below is that failure shown the other way (the suite passed with the bug in), and the final run's row is the case catching it.

**What the first run asked for.** Twelve mutants survived and eleven did not build. The eleven were rewritten to still use their variables (`(void)x;` and `&& false` forms) and are killed. Of the twelve, nine are now killed, each by a case written for it, and three are argued equivalent (below):

- `gs-name-del`, `gs-name-space`: where the control characters of a global's name end (the DEL byte and a space), in `test_scenemanager`.
- `gs-fold-add`: the globals fold ADDS the entries, and with one entry of a kind a sum and an exclusive or are the same number, so the pinned world could not tell them apart. **A new pin**, `0x00ab9b2bc58bf438` (three numbers and two strings), in `test_determinism`; no existing pin moved.
- `ss-chain-ring`: no case held a Parent ring, so a walk that never stopped was invisible. A case with a ring of two, a chain leading into it, an entity that is its own parent and a ring a kept entity is part of.
- `sr-switching`: `switching = mode == Switch` would make a Switch of a world with nothing tagged leave the id counter and the free list a Replace does not. A case that loads one file both ways into worlds of one history and compares handles, ids, the next entity and the hash.
- `rs-early`, `rs-due-step`, `rs-due-finish`: the three ways a replay finds a load it was not made (made later than listed, due at this tick, listed at the last tick of the run), each at the tick it should be found at and not a tick later; in `test_replay`.
- `gb-get-fallback`: `getGlobal` of a name the store does not hold, in a store that holds others, answers the caller's fallback.

**What the statement sweep asked for.** Twenty-six survivors of the first tier; fifteen are killed by cases written for them: `GlobalState.cpp:69` (a full store of strings still replaces one it holds: the number's twin was held and the string's was not), `ScriptGlobalsBlock.cpp:86` (a read through a null block leaves an empty string, not what the buffer held), `SceneManager.cpp:77` and `:78` (a New scene after a failed load clears the failure and says what it was), `SceneSerializer.cpp:607` (a file that only names the counter attaches the allocator and starts the counter there), `SceneSwitch.cpp:25` (an entity with no tag is named in the log by its stable id), `:107` and `:110` (a kept root and a non-kept child say nothing when the plan re-roots), `:121` and `:123` (a joint that goes with its entity and a kept joint with no other end say nothing), and `RecordingSession.cpp:124`, `:155`, `:160`, `:163` and `:164` (the divergence is logged once as an error; a load that does not match is found at once in the words of its own kind and nothing is said about its path after a finding).

## The mutants that stay alive, and why

The three hand-written ones:

| Mutant | Why no test can tell it from the original |
|---|---|
| `sm-pending` | `SceneManager::ApplyPending` puts the pending mode back to Replace after reading it; `RequestLoad` assigns the mode on every request and `RequestNew` sets Replace, and a pending load exists only after `RequestLoad` has run, so the value the reset leaves is never read |
| `rs-first` | `divergeOnSceneLoad` returns at once if the replay has already diverged; its three callers (`NoteSceneLoaded`, `Step`, `Finish`) each test `!m_replayDiverged` before they call it, so the guard is a second way to the same answer |
| `cc-read-twice` | the codec emplaces the empty `PersistOnLoad` tag a second time; `emplace_or_replace` of an empty type in EnTT 3.13.2 is a no-op the second time |

The eleven statements the second tier leaves alive, each read in the source:

| Statement | Why it is not observable |
|---|---|
| `GlobalState.cpp:19` (`if (auto* found = registry.ctx().find<GlobalState>()) return *found;`) | `registry.ctx().emplace<T>()` is `try_emplace` in EnTT 3.13.2 and returns the existing object, so the `find` is a shortcut that avoids constructing one (the same finding as three of S27's) |
| `RecordingSession.cpp:120` (`if (m_replayDiverged) return;`) | the guard `rs-first` is: its three callers test the same flag first |
| `RecordingSession.cpp:140` (`return;` after a recording appends a load) | a session records or replays, never both (the two flags are refused together), so the statement after it, `if (!m_replay \|\| m_replayDiverged) return;`, returns for a recording at once |
| `SceneManager.cpp:59` and `:89` (`m_pendingMode = LoadMode::Replace;`, in `RequestNew` and in `ApplyPending`) | the same finding as `sm-pending`: a mode is read only after `RequestLoad` has written one |
| `SceneSerializer.cpp:705` (`return;` after a snapshot with no `Globals` block empties the store) | what follows it reads `root["Globals"]` of a block that is not there, finds no object and changes nothing: the same effect by the next statement (the `return` that stops a block with nothing in it from MAKING a store is a different line, and a case holds it) |
| `SceneSwitch.cpp:52` (`if (kept.empty()) return kept;`) | with nothing tagged the walk over the parented entities finds no kept ancestor for any of them and returns the same empty set, with more work |
| `SceneSwitch.cpp:56` (`if (kept.count(start) != 0 \|\| rejected.count(start) != 0) continue;`) | a kept start would meet itself as the first cursor and be anchored with an empty chain, which adds nothing; a rejected one is walked again and rejected again: a shortcut |
| `SceneSwitch.cpp:67` (`if (rejected.count(cursor) != 0) break;`) | a rejected entity's own chain was walked and met no kept entity, and an ancestor of it cannot have become kept since (it would have to be a descendant of a tagged entity, and then so would the rejected one, which would have been anchored on the way): continuing walks to the same end |
| `SceneSwitch.cpp:140` (`if (renumbered.empty()) return;`) | `RewriteReferences` of an empty map rewrites nothing, after a visit of every reference of every incoming entity: the comment on the function says it is a no-op for an empty map |
| `SceneSwitch.cpp:148` (`if (plan.kept.empty()) return;`) | with nothing kept the set of names is empty and no incoming entity matches it: the function returns at its `copies == 0` line |

## The mutants

Ids read `<area>-<what>`: `gs` the globals store, `sh` the state hash, `ss` the Switch's rules (`SceneSwitch.cpp`), `sr` the scene reader (`SceneSerializer.cpp`), `sm` the scene manager, `ir` the replay file (`InputRecording.cpp`), `rs` the recording session, `sd` the simulation driver, `sx` the simulation host, `gb` the script ABI's globals block, `se` the script engine, `cc` the component codec, `ls` the sample `LevelSwitchScript`. The last column is the first thing the first failing suite said in the final run (GCC 13.3, Release).

| Mutant | What it breaks | First run | Final | Caught by (first failing check) |
|---|---|---|---|---|
| `gs-name-empty` | an empty name is a name | KILLED | KILLED | test_scenemanager: a name has at least a byte |
| `gs-name-max` | the longest name is one byte short of 64 | KILLED | KILLED | test_scenemanager: the bound itself is allowed |
| `gs-name-del` | the DEL byte is allowed in a name | SURVIVED | KILLED | test_scenemanager: the DEL byte, the last control character below the space and a zero byte are refused |
| `gs-name-space` | a space is a control character | SURVIVED | KILLED | test_scenemanager: a space, a tilde and a byte past ASCII are names (a level may be called 'level 2') |
| `gs-nonfinite` | an infinity is a number | KILLED | KILLED | test_scenemanager: and so is an infinity |
| `gs-full-float` | a store holds 257 numbers | KILLED | KILLED | test_scenemanager: the 257th number is refused |
| `gs-full-string` | a store holds 257 strings | KILLED | KILLED | test_scenemanager: the 257th string is refused |
| `gs-replace-float` | a second set of a number answers Ok and keeps the first value | KILLED | KILLED | test_scenemanager: a second set of a name replaces it and does not add one |
| `gs-replace-string` | a second set of a string answers Ok and keeps the first value | KILLED | KILLED | test_scriptabi: a second set replaces the value |
| `gs-string-max` | the longest string is one byte short of 1024 | KILLED | KILLED | test_scenemanager: and the bound itself is allowed |
| `gs-has-float` | a number is there when any number is | did not build | KILLED | test_scenemanager: a name that is not there answers the fallback |
| `gs-clear-floats` | Clear leaves the numbers | KILLED | KILLED | test_scenemanager: Clear empties the store and keeps it |
| `gs-clear-strings` | Clear leaves the strings | KILLED | KILLED | test_scenemanager: Clear empties the store and keeps it |
| `gs-fold-counts` | the number of entries of each kind is not folded | KILLED | KILLED | test_determinism: a world with a stream and two globals hashes to the number this build recorded |
| `gs-fold-name` | a number's name is not folded | KILLED | KILLED | test_determinism: and so is the name |
| `gs-fold-value` | a number's value is not folded | KILLED | KILLED | test_determinism: the value is folded |
| `gs-fold-add` | the numbers are combined by xor and not by sum | SURVIVED | KILLED | test_determinism: three numbers and two strings hash to the number this build recorded |
| `gs-fold-seed` | a string and a number start from one seed | KILLED | KILLED | test_determinism: a world with a stream and two globals hashes to the number this build recorded |
| `gs-fold-str-namelen` | a string entry does not fold its name's length | KILLED | KILLED | test_determinism: a world with a stream and two globals hashes to the number this build recorded |
| `gs-fold-str-value` | a string's bytes are not folded (only their count) | KILLED | KILLED | test_determinism: its value is folded |
| `gs-fold-str-vallen` | a string's length is not folded | KILLED | KILLED | test_determinism: a world with a stream and two globals hashes to the number this build recorded |
| `gs-fold-numbers-out` | the sum of the numbers is not folded | KILLED | KILLED | test_determinism: the value is folded |
| `gs-fold-strings-out` | the sum of the strings is not folded | KILLED | KILLED | test_determinism: its value is folded |
| `sh-globals-guard` | a store that exists and is empty is hashed (a registry that set one global and cleared it hashes otherwise) | KILLED | KILLED | test_determinism: a store that was made and holds nothing folds nothing: the hash of a build that never heard of it |
| `sh-globals-domain` | the globals term has no domain word | KILLED | KILLED | test_determinism: a world with a stream and two globals hashes to the number this build recorded |
| `sh-globals-mix` | the globals are folded and not mixed into the hash | KILLED | KILLED | test_scenemanager: the same world with a global set hashes differently from the same world without |
| `sh-persist-domain` | a kept entity's flag has no domain word | KILLED | KILLED | test_determinism: the two-entity world with the second kept is the number this build recorded |
| `sh-persist-flag` | whether an entity is kept is not in the hash | did not build | KILLED | test_determinism: the two-entity world with the second kept is the number this build recorded |
| `ss-descendants` | what hangs from a kept entity does not stay | did not build | KILLED | test_scenemanager: a kept entity keeps what hangs from it, tagged or not, to any depth |
| `ss-chain-ring` | a Parent ring in a hand-edited scene walks forever | SURVIVED | KILLED | test_scenemanager: exit 134 |
| `ss-plan-own-id` | the ids kept entities hold are not reserved against the file's | KILLED | KILLED | test_scenemanager: the camera rig's target of an incoming entity follows the number P was given, and does not find the kept entit |
| `ss-plan-ref-ids` | the ids a kept entity still names are not reserved | KILLED | KILLED | test_scenemanager: the kept camera's target was destroyed and the file has another entity under that number: the camera must not  |
| `ss-room-parent` | a kept entity keeps a parent that is destroyed | KILLED | KILLED | test_scenemanager: the kept entity whose parent went is a root: no handle of a destroyed entity is left in the world |
| `ss-room-world` | a kept entity whose parent goes jumps to its local placement | did not build | KILLED | test_scenemanager: and it stands where it stood in the world (its local placement was rewritten from its world one) |
| `ss-room-parent-kept` | a kept entity under a parent that is not kept is left attached to it | KILLED | KILLED | test_scenemanager: the kept entity whose parent went is a root: no handle of a destroyed entity is left in the world |
| `ss-room-joint` | a kept joint keeps a body that went | KILLED | KILLED | test_scenemanager: a kept joint whose other end was destroyed hangs from the world anchor, and holds no handle of a dead entity |
| `ss-room-joint-kept` | a kept joint is not let go of a body that is not kept | KILLED | KILLED | test_scenemanager: a kept joint whose other end was destroyed hangs from the world anchor, and holds no handle of a dead entity |
| `ss-room-doomed` | the kept entities are the ones destroyed | KILLED | KILLED | test_scenemanager: the kept entity and the file's two stay, the rest are gone: 4 |
| `ss-room-order` | the doomed are destroyed in the reverse of the registry's order, so the free list and the file's handles differ | KILLED | KILLED | test_scenemanager: the slots come back in creation order of what they held: the destroy order is the registry's own, so a replay  |
| `ss-rewrite-apply` | a renumbered entity's references are looked up and not rewritten | KILLED | KILLED | test_scenemanager: the camera rig's target of an incoming entity follows the number P was given, and does not find the kept entit |
| `ss-rewrite-scope` | the references of the KEPT entities are rewritten too | did not build | KILLED | test_scenemanager: the kept camera's target was destroyed and the file has another entity under that number: the camera must not  |
| `ss-foreach-follow` | a camera rig's target is not a reference | KILLED | KILLED | test_scenemanager: the camera rig's target of an incoming entity follows the number P was given, and does not find the kept entit |
| `ss-foreach-attach` | a socket's skinned entity is not a reference | KILLED | KILLED | test_scenemanager: so does a socket's skinned entity |
| `ss-foreach-described` | the described components' entity fields are not references | KILLED | KILLED | test_scenemanager: and a game's own described component |
| `ss-copies-name` | every named entity of the scene is a copy of a kept one | KILLED | KILLED | test_scenemanager: a Switch whose file shares no name with a kept entity logs no warning |
| `ss-copies-none` | a scene with no copy still warns of "0 entities" | KILLED | KILLED | test_scenemanager: a Switch whose file shares no name with a kept entity logs no warning |
| `ss-cut` | a kept interpolated entity slides in from the scene that was left | did not build | KILLED | test_scenemanager: a kept interpolated entity is asked to cut at the next tick's end: no frame slides it from the old scene to th |
| `sr-mode` | a Switch is a Replace | did not build | KILLED | test_scenemanager: the kept entity and the file's two stay, the rest are gone: 2 |
| `sr-switching` | a Switch of a world that keeps nothing is not a Replace (the id counter stays) | SURVIVED | KILLED | test_scenemanager: and the ids: the counter went back to the file's, not on from the world's |
| `sr-mint` | a Switch puts the id counter back to the file's | KILLED | KILLED | test_scenemanager: its stable id is the one it had, and finds it |
| `sr-room` | a Switch clears the registry | KILLED | KILLED | test_scenemanager: the kept entity and the file's two stay, the rest are gone: 2 |
| `sr-reserved` | a file entity takes the id a kept entity holds (AssignExact refuses and the entity has none) | KILLED | KILLED | test_scenemanager: the camera rig's target of an incoming entity follows the number P was given, and does not find the kept entit |
| `sr-rewrite` | the references to a renumbered entity are left naming the kept one | KILLED | KILLED | test_scenemanager: the camera rig's target of an incoming entity follows the number P was given, and does not find the kept entit |
| `sr-warn` | a copy of a kept entity is not warned of | KILLED | KILLED | test_scenemanager: one warning names it: 0 |
| `sr-cut` | the kept entities are not asked to cut | KILLED | KILLED | test_scenemanager: a kept interpolated entity is asked to cut at the next tick's end: no frame slides it from the old scene to th |
| `sr-runtick` | a load starts the run's tick over | KILLED | KILLED | test_replay: it holds the one load, at the run tick it was applied at, in the mode it was, with the path it opened |
| `sr-snapshot-globals` | a snapshot carries no globals | KILLED | KILLED | test_serialize: a snapshot of a registry with globals carries the block, ahead of the entities |
| `sr-globals-empty` | a snapshot of an emptied store writes an empty block | KILLED | KILLED | test_serialize: and a store that is empty writes the same bytes: nothing about it reaches the text |
| `sr-globals-strings` | a snapshot writes no strings | KILLED | KILLED | test_serialize: its numbers and strings are under their names |
| `sr-globals-absent` | a snapshot with no block leaves the store (Stop does not forget what Play set) | KILLED | KILLED | test_serialize: the default empties it |
| `sr-globals-warn` | a hand-edited block that loses entries says nothing | KILLED | KILLED | test_serialize: one warning says that entries were skipped, however many: 0 |
| `sr-globals-restore` | the New scene empties the store | did not build | KILLED | test_scenemanager: the globals are as they were after a New scene, which takes the registry down to nothing |
| `sm-mode` | a load asked for as a Switch is a Replace | KILLED | KILLED | test_scenemanager: the kept entity and the file's two stay, the rest are gone: 2 |
| `sm-pending` | the next request after a Switch is a Switch too | SURVIVED | SURVIVED | argued equivalent |
| `sm-failed` | a load that failed says it did not | KILLED | KILLED | test_scenemanager: the failure is the manager's to report: the flag and the message |
| `sm-new-globals` | a New scene empties the store | KILLED | KILLED | test_scenemanager: the globals are as they were after a New scene, which takes the registry down to nothing |
| `sm-publish-generation` | the info does not say which replacement it was | did not build | KILLED | test_scenemanager: its generation is the SceneGeneration the load produced (0 against 1) |
| `sm-publish-mode` | the info says every load was a Replace | did not build | KILLED | test_scenemanager: the load says it was a Switch |
| `sm-publish-from` | the info does not say the scene that was left | KILLED | KILLED | test_scenemanager: it names the scene that was open: '' |
| `sm-publish-new` | a New scene is published as a load of a file | did not build | KILLED | test_scenemanager: it is marked as a New scene, and a Replace |
| `ir-version` | a recording with a load line is written as the version 2 file | KILLED | KILLED | test_replay: a recording with a load line is version 3 |
| `ir-write-mode` | a Switch is written as a Replace | KILLED | KILLED | test_replay: a Switch is `switch`, and the path is the rest of the line (a space is fine) |
| `ir-write-path` | a load line names no scene | KILLED | KILLED | test_replay: a Replace is `load <tick> replace <path>` |
| `ir-parse-order` | the loads of a file may go backwards in time | KILLED | KILLED | test_replay: refused: ticks that go backwards |
| `ir-parse-declared` | a load at the last tick (a load applied after the run's last tick) is a run that never was | KILLED | KILLED | test_replay: and it parses: crossing:8: a load names tick 5, which the run never reached (nothing was replayed) |
| `ir-parse-newpath` | a New scene may name a path | KILLED | KILLED | test_replay: refused: a new scene names no path |
| `ir-parse-needpath` | a replace or a switch may name no scene | KILLED | KILLED | test_replay: refused: a replace needs a path |
| `ir-parse-switch` | a Switch is read as a Replace | KILLED | KILLED | test_replay: with every load as it was written, in order |
| `rs-runtick` | the session reads the scene's tick and not the run's | KILLED | KILLED | test_replay: the last checkpoint is at the run's tick 6, the six ticks recorded and not the scene's 3, and is the world's h |
| `rs-record` | a recording does not write a load down | KILLED | KILLED | test_replay: a recording that loaded is version 3 |
| `rs-next` | a second load is compared with the first | KILLED | KILLED | test_replay: the replay reproduces: Replay diverged at tick 40: the recording lists a Replace of /tmp/supersonic_replay_tes |
| `rs-early` | a load listed at an earlier tick than the run made it is not a divergence | SURVIVED | KILLED | test_replay: the replay diverged where the file lists the load, not where it was made (found 0) |
| `rs-late` | a load listed at a later tick than the run made it is not a divergence | KILLED | KILLED | test_replay: a load one tick early diverges at the tick it happened (found 60) |
| `rs-mode` | a Switch listed where the run made a Replace is not a divergence | KILLED | KILLED | test_replay: a Switch where the file says Replace diverges at the load |
| `rs-path` | another path is not said | KILLED | KILLED | test_replay: and says once that the path is not the recorded one |
| `rs-due-step` | a load that is due at this tick is noticed one tick late | SURVIVED | KILLED | test_replay: and the run that made no load is found AT tick 40, by the step of tick 40 itself and not the next (found 0) |
| `rs-due-finish` | a load listed at the last tick that the run never made is not noticed | SURVIVED | KILLED | test_replay: a load listed at tick 100 that a run of 100 ticks never made is a divergence at tick 100 (found 0) |
| `rs-why` | a divergence on a load prints two hashes that were never compared | KILLED | KILLED | test_replay: said in words and not as two hashes nobody computed: Replay diverged at tick 40: expected 0, got 0 |
| `rs-first` | a second divergence replaces the first | SURVIVED | SURVIVED | argued equivalent |
| `sd-index` | the recording is indexed by the scene's tick | KILLED | KILLED | test_simdriver: the checkpoints are at the run's ticks 0, 60 and 100 (the final one used to be at the scene's tick, 60: found) |
| `sd-count` | the run's tick is not counted | KILLED | KILLED | test_simdriver: (over 120 seconds: a hang) |
| `sd-note` | the driver does not tell the session of a load | KILLED | KILLED | test_simdriver: the recording is version 3 and holds the one load, at the run's tick 40, with the scene it opened: |
| `sd-stall` | the stall guard counts the scene's ticks against the recording's | KILLED | KILLED | test_simdriver: the stall guard's 'nobody is watching' is what Run hands in: --frames |
| `sx-tick` | the headless host reports the scene's tick as the run's | KILLED | KILLED | test_simdriver: (over 120 seconds: a hang) |
| `cc-write-always` | every entity writes the key (every scene on disk changes) | KILLED | KILLED | test_scenemanager: the file's entities do not carry the tag |
| `cc-read-false` | a `false` does not take the tag off | KILLED | KILLED | test_serialize: false takes it off |
| `cc-read-twice` | the tag is emplaced a second time (equivalent in EnTT 3.13.2 for an empty tag: argued) | SURVIVED | SURVIVED | argued equivalent |
| `se-globals-ctx` | the pass hands a script no globals block | KILLED | KILLED | test_scriptabi: a script is handed every block of the context, none of them null |
| `gb-has` | hasGlobal says 1 for every name once the store exists | KILLED | KILLED | test_scriptabi: a string's name is not a number's, nor the other way round |
| `gb-get-fallback` | getGlobal reads 0 and not the caller's fallback for a name that is not there | SURVIVED | KILLED | test_scriptabi: a name the store does not hold reads the fallback the caller gave, whatever else it holds |
| `gb-set-answer` | a refused number answers 1 | KILLED | KILLED | test_scriptabi: a name the store refuses is refused: 0 |
| `gb-setstr-answer` | a refused string answers 1 | KILLED | KILLED | test_scriptabi: a string past the bound, a null value and a null name are refused |
| `gb-say-once` | a refusal is said every time it happens | KILLED | KILLED | test_scriptabi: four reasons, said once each however often the call repeats: 34 |
| `gb-say-reason` | a bad name and a number that is not finite share their line | KILLED | KILLED | test_scriptabi: four reasons, said once each however often the call repeats: 3 |
| `gb-say-full` | a full store and a string that is too long share their line | KILLED | KILLED | test_scriptabi: four reasons, said once each however often the call repeats: 3 |
| `gb-str-room` | a string is copied one byte too far for its buffer | KILLED | KILLED | test_scriptabi: a buffer too small gets the front of it, zero-terminated, and the FULL length comes back |
| `gb-str-zero` | the copy is not zero-terminated | KILLED | KILLED | test_scriptabi: a buffer that fits it exactly gets it and its zero |
| `gb-str-length` | getGlobalString answers the copied length and not the full one | KILLED | KILLED | test_scriptabi: a buffer too small gets the front of it, zero-terminated, and the FULL length comes back |
| `gb-str-empty` | a name that holds no string leaves the caller's buffer as it was | KILLED | KILLED | test_scriptabi: a name that holds no string is -1 and an empty string is written |
| `gb-mode-unknown` | a mode that is neither number is a Replace | KILLED | KILLED | test_scriptabi: none of them queued a load |
| `gb-mode-map` | loadSceneMode(path, 1) is a Replace | KILLED | KILLED | test_scriptabi: the load published that it was a Switch |
| `gb-mode-say` | an unknown mode is said every time | KILLED | KILLED | test_scriptabi: and an unknown mode says so once: 3 |
| `gb-path` | an empty path queues a load | KILLED | KILLED | test_scriptabi: none of them queued a load |
| `gb-failed` | lastLoadFailed answers the opposite | KILLED | KILLED | test_scriptabi: and the load did not fail |
| `ls-visits` | a level does not count its visit | KILLED | KILLED | test_scripts: the globals are what the first level left them, across the load (46 ticks at half a point) |
| `ls-first` | the visit is counted on every tick | KILLED | KILLED | test_scripts: the globals are what the first level left them, across the load (46 ticks at half a point) |
| `ls-last` | the level's name is not written | KILLED | KILLED | test_scripts: the globals are what the first level left them, across the load (46 ticks at half a point) |
| `ls-score` | the score goes up by a quarter | KILLED | KILLED | test_scripts: the globals are what the first level left them, across the load (46 ticks at half a point) |
| `ls-mode` | the sample always asks for a Replace | KILLED | KILLED | test_scripts: mode 1 switched: the player stayed, the first floor went, the second level's came |
| `ls-at` | the sample asks one tick late | KILLED | KILLED | test_scripts: the request is made on the script's tick 45 and applied at the end of that frame: 46 |
| `ls-guard` | the sample dereferences a null globals block | KILLED | KILLED | test_scripts: exit 139 |

## The review pass (19 December 2026)

The same tools, run again over what the review pass of S19 added (nine findings, `c9eb664..HEAD`): the re-root at the simulation's pose and `InterpolationSystem::{PutWorldPoseBack, AdoptPose}`, `SceneManager::ForgetLastLoad` and its two calls in `PlayMode`, the replay file's `pathTheFileCanCarry` and the refusal of a blank path, the shear warning, the reworded id policy, and the seven cases that hold what the card said S5, S6, S7, S16, S18, S27 and the audio engine do across a Switch. The scratch worktree was `/tmp/w4-mut-s19` again (a detached checkout of the commit named below, its own Ninja Release tree with `SUPERSONIC_WERROR=ON`, and the suites the mutants can reach built there; removed afterwards).

| Pass | Tests | Killed | Survived | File |
|---|---|---|---|---|
| Mutants, first run (45) | at `525a928`, the review's fixes and the seven interaction cases | 36 | 9 | `results/review-mutants-first.tsv` |
| **Mutants, the whole list again (46)** | **at `a1cae06`, after the cases the first run asked for** (`test_scenemanager` 528, `test_replay` 2647) | **44** | **2, argued equivalent** | `results/review-mutants-final.tsv` |
| Mutants, the two survivors again | at `8c6b24e` (`test_scenemanager` 531) | 1 (`ad-drawn-stays`) | 1 (`sh-translation-column`, argued) | `results/review-mutants-rerun.tsv` |
| Statement deletion over the lines the pass added (35 candidates in `SceneSwitch.cpp` 13, `InterpolationSystem.cpp` 13, `InputRecording.cpp` 5, `PlayMode.cpp` 2, `SceneManager.hpp` 2) | at `a1cae06` | 16 | 3 (16 more are not a mutant: they do not build) | `results/review-sweep-*.tsv` |
| Statement deletion, the 3 survivors again | at `8c6b24e` | 1 (`InterpolationSystem.cpp:291`) | 2 (the two guards, argued) | `results/review-resweep-interpolationsystem.tsv` |

```bash
cd docs/planning/2026-12-19-s19-mutants/tools
MUTANTS_MODULE=mutants_s19r MUTANTS_SUITE_LIMIT=120 python3 run_mutants.py <scratch worktree> <out dir> all > ../results/review-mutants-final.tsv
SWEEP_BASE=c9eb664 python3 sweep.py <scratch worktree> <out dir> src/core/SceneSwitch.cpp 0 0 test_scenemanager,test_simdriver,test_replay SceneSwitch.cpp   # likewise the other four files
```

Two changes to the harness came with the pass, both found by its first run: **an exit status of 77 is a Skipped suite and no kill** (`test_simdriver` has no plugin beside it in a scratch tree, so every one of its rows read as killed; its other checks ran and passed), in `run_mutants.py` and `sweep.py` both; and a mutant's row says WHICH checks failed (`at test_scenemanager@1121`, the line numbers of the failing `CHECK`s), so that the case that caught it can be read off, which the table below does.

**The new cases failed first as the mutants that asked for them.** Nine mutants survived the first run. Seven are killed by cases of `a1cae06` written for them: in `test_scenemanager` a re-root that adopts the rotation and the scale, a ring of parents under a kept entity, a mild shear, a turn about x under a parent stretched in x and y, and a placement a hundred thousand times as large with no shear in it; in `test_replay` a load path of tabs. One more (`ad-drawn-stays`) is killed by the case of `8c6b24e`, and one (`sh-translation-column`) is argued equivalent below. The failing run of each case is the first run's SURVIVED row against the final run's KILLED row; the code's own fixes (findings 1, 2, 3, 6 and 8) failed first in their own commits (the logs are quoted in those messages and kept in `/home/user/w4-evidence/S19/review/`, not in git).

What each of those asked for, because three of the nine were not what the mutant's name says:

- `rr-chain-no-seen` and its stronger twin `rr-chain-unbounded` (new, not in the first run): the walk's bound is `seen.size() < kMaxChain`, so without the set there is no bound at all and a ring of parents is walked for ever (the mutant hangs and is killed at the harness's 120 seconds); the first run had no ring under a re-rooted entity and the mutant lived. The case builds a ring of two with a kept entity under one of them.
- `ad-no-previous-rotation`, `ad-no-previous-scale`: only the position of a re-rooted entity's interpolation was held; the platform of the old case had no rotation and no scale. The new case hangs a hand-made component under a platform that turns and is twice the size, and requires the frame with no tick before the next draw to draw the adopted pose with no slide in any of the three (`0.3 against 0.6` and `1.5 against 2`, the failing values of the two mutants).
- `sh-tolerance-1e-1`, `sh-one-column`, `sh-no-magnitude`: the first case's shear is 2.9 in a term, which a tolerance of a tenth sees as well as one of a thousandth, and a comparison of the first column of the 3x3 sees too (the first column of a parent stretched in x only is changed by a turn about z). Three rows more: a shear of 1.4 percent of the matrix (1.05 on x, a turn of 0.3), a turn about x under a parent stretched 3 in x and y (the first column is exact; the shear is in the other two), and a world 100,000 times as large that is no shear at all (float error grows with the terms, so the tolerance is relative to them: one part in a thousand of 1 would warn about rounding).
- `ir-blank-spaces-only`: a path of tabs only (`"\t \t"`) was the sixth path the writer's case needed.

### The mutants

Every row is one edit of one place in the source (`tools/mutants_s19r.py`, patches in `patches/`); "first run" is at `525a928`, "final run" at `a1cae06`.

| Mutant | What it breaks | First run | Final run | Caught by (first failing check) |
|---|---|---|---|---|
| `rr-no-putback` | the re-root reads the frame's drawn pose again (the reviewer's bug: a hash that depends on the frame alpha) | KILLED | KILLED | test_scenemanager, test_simdriver: an interpolated platform under a plain kept entity: the kept entity stands at the simulation's world placement |
| `rr-chain-first-only` | only the entity itself is given its simulation pose back, not the platform it hangs from | KILLED | KILLED | test_scenemanager, test_simdriver: an interpolated platform under a plain kept entity: the kept entity stands at the simulation's world placement |
| `rr-chain-no-seen` | the chain walk does not record the entities it has met (and its bound counts those: a Parent ring is walked for ever) | SURVIVED | KILLED | test_scenemanager: a hang (killed at the 120-second limit) |
| `rr-chain-unbounded` | the chain walk has neither the bound nor the seen-set (a ring of parents is walked for ever: a hang) | not in the first run (added after it) | KILLED | test_scenemanager: a hang (killed at the 120-second limit) |
| `rr-no-adopt` | a kept entity with a hand-made interpolated component is sent back to its old local coordinates by the next tick | KILLED | KILLED | test_scenemanager, test_simdriver: a plain platform under an interpolated kept entity: and the next tick begins from that placement, not from the |
| `ad-no-previous-position` | the adopted pose slides from the old position in a frame with no tick before the draw | KILLED | KILLED | test_scenemanager: a plain platform under an interpolated kept entity: and a frame that runs no tick before the next draw draws i |
| `ad-no-previous-rotation` | the adopted pose slides from the old rotation | SURVIVED | KILLED | test_scenemanager: and the adopted rotation: 0.300000 against 0.600000 |
| `ad-no-previous-scale` | the adopted pose slides from the old scale | SURVIVED | KILLED | test_scenemanager: and the adopted scale: 1.500000 against 2.000000 |
| `ad-no-current-position` | the adopted pose is not the simulation's current one for the position | KILLED | KILLED | test_scenemanager, test_simdriver: a plain platform under an interpolated kept entity: and the next tick begins from that placement, not from the |
| `ad-drawn-stays` | the adopted component is still marked as drawn over (the engine-made component's write detection) | SURVIVED | SURVIVED, then KILLED by the case written for it (the rerun at `8c6b24e`) | test_scenemanager: the adopted pose is the simulation's and not a picture of it |
| `pb-no-interp-guard` | a plain entity in the chain is dereferenced as an interpolated one (crash) | KILLED | KILLED | test_scenemanager, test_simdriver: exit 139 |
| `fl-play-missing` | Play does not forget the last load (Play 2 starts with Play 1's failure) | KILLED | KILLED | test_scenemanager: and a run starts from no failed load, whatever edit mode left |
| `fl-stop-missing` | Stop does not forget the last load | KILLED | KILLED | test_scenemanager: and the run that ended takes its answer with it |
| `fl-resume` | a Resume (the same run, paused) forgets a load that failed in it | KILLED | KILLED | test_scenemanager: a Resume is the same run: the answer stays |
| `fl-keeps-flag` | ForgetLastLoad forgets the sentence and not the answer | KILLED | KILLED | test_scenemanager: and a run starts from no failed load, whatever edit mode left |
| `fl-keeps-message` | ForgetLastLoad forgets the answer and not the sentence | KILLED | KILLED | test_scenemanager: and a run starts from no failed load, whatever edit mode left |
| `ir-cr-kept` | a CR in a load path is written as it is (a file the reader refuses) | KILLED | KILLED | test_replay: a line break in a path is written as a question mark: 'a?b.scene', 'carriage' |
| `ir-lf-kept` | an LF in a load path is written as it is | KILLED | KILLED | test_replay: a file Write made from paths with a line break or nothing visible in them reads back: awkward:6: 'b.scene' is |
| `ir-blank-written` | a blank or empty path is written as it is (a line the reader now refuses) | KILLED | KILLED | test_replay: a file Write made from paths with a line break or nothing visible in them reads back: awkward:7: a load needs |
| `ir-blank-empty` | a blank path is written as nothing | KILLED | KILLED | test_replay: a file Write made from paths with a line break or nothing visible in them reads back: awkward:7: a load needs |
| `ir-blank-spaces-only` | a path of tabs only is written as it is | SURVIVED | KILLED | test_replay: a file Write made from paths with a line break or nothing visible in them reads back: awkward:10: a load needs |
| `ir-parse-accepts-blank` | a load of a path of spaces is accepted (`load 5 switch   `) | KILLED | KILLED | test_replay: refused: a replace needs a path |
| `ir-parse-blank-spaces-only` | a load of a path of tabs is accepted | KILLED | KILLED | test_replay: refused: a replace whose path is nothing but blanks |
| `sh-no-warn` | the shear is never reported | KILLED | KILLED | test_scenemanager: the child that lost its shear is named in one warning: 0 naming it, 0 saying what (one for each of the three s |
| `sh-always-warn` | every re-root is reported | KILLED | KILLED | test_scenemanager: the child that lost its shear is named in one warning: 1 naming it, 7 saying what (one for each of the three s |
| `sh-tolerance-huge` | the tolerance is so wide that the reviewer's shear (2.9) is inside it | KILLED | KILLED | test_scenemanager: the child that lost its shear is named in one warning: 0 naming it, 0 saying what (one for each of the three s |
| `sh-tolerance-zero` | the tolerance is nothing: float error of the decomposition is reported | KILLED | KILLED | test_scenemanager: the child that lost its shear is named in one warning: 1 naming it, 5 saying what (one for each of the three s |
| `sh-tolerance-1e-1` | the tolerance is a tenth of the placement's largest term | SURVIVED | KILLED | test_scenemanager: the child that lost its shear is named in one warning: 1 naming it, 2 saying what (one for each of the three s |
| `sh-translation-column` | the translation column is compared too (exact either way, so a difference there would be the re-root's own error) | SURVIVED | SURVIVED, argued equivalent (below) | nothing |
| `sh-one-column` | only the first column of the 3x3 is compared (a turn about x under a parent stretched in x and y leaves it exact and shears the other two) | SURVIVED | KILLED | test_scenemanager: the child that lost its shear is named in one warning: 1 naming it, 2 saying what (one for each of the three s |
| `sh-no-magnitude` | the tolerance is relative to 1 and not to the placement's largest term | SURVIVED | KILLED | test_scenemanager: the child that lost its shear is named in one warning: 1 naming it, 4 saying what (one for each of the three s |
| `sh-info-line-lost` | the Info line of a re-root is dropped when the shear check was added | KILLED | KILLED | test_scenemanager: one line says which entity was made a root: 0 |
| `id-counter-back` | a Switch puts the counter back to the file's, as a Replace does | KILLED | KILLED | test_scenemanager: its stable id is the one it had, and finds it |
| `id-kept-id-honoured` | a file entity that asks for the id a kept entity holds is given it (two entities with one id) | KILLED | KILLED | test_scenemanager: the camera rig's target of an incoming entity follows the number P was given, and does not find the kept entit |
| `ix-dial-not-reset` | S7: a hit-stop, a hold, a pause and a slow scale of the scene that was left reach the one that opens (any load) | KILLED | KILLED | test_scenemanager, test_timecontrol: no request of the scene that was left reaches the one that opened: no hit-stop, hold, pause or slow motion (a |
| `ix-dial-keeps-hitstop` | S7: only the hit-stop survives the load | KILLED | KILLED | test_scenemanager, test_timecontrol: no request of the scene that was left reaches the one that opened: no hit-stop, hold, pause or slow motion (a |
| `ix-ledger-not-reset` | Audio: the ledger of a script's sounds goes on into the next scene | KILLED | KILLED | test_scenemanager, test_audiotransport: the ledger is the simulation's shadow of what a script started and starts again with the world, as it does in |
| `ix-kept-voice-forgotten` | Audio: a kept source forgets its voice (and the next Update starts another) | KILLED | KILLED | test_scenemanager: the kept source keeps its voice: the hook stops the voices of the sources that are destroyed, and only those |
| `ix-script-state-cleared` | S27: a kept script loses its state (an effect starts its life again) | KILLED | KILLED | test_scenemanager: its thirtieth run ends it: ten before the Switch and twenty after, not thirty after |
| `ix-rig-target-cleared` | S16: a kept camera rig loses its target | KILLED | KILLED | test_scenemanager: and the reference itself is left as it was: a dangling one resolves to nothing, as it does today |
| `ix-socket-owner-cleared` | S18: a kept socket loses the entity it follows | KILLED | KILLED | test_scenemanager: the sword's owner still resolves after the Switch (the reference is the stable id, and the survivor holds it): |
| `ix-kept-groups-cleared` | S6: a kept entity loses its groups | KILLED | KILLED | test_scenemanager: a kept entity keeps its groups |
| `ix-lookup-order-desc` | S6: several-entity answers come back in descending canonical order | KILLED | KILLED | test_scenemanager, test_lookup: the kept one first: the order is ascending by stable id, the survivor holds the smaller, and the incoming one |
| `ix-lookup-findbyname-last` | S6: FindByName answers the entity with the GREATEST key | KILLED | KILLED | test_scenemanager, test_lookup: and FindByName, which keeps the least key in one pass, answers that same kept entity |
| `ix-descendants-dropped` | S5: only the child of a kept root stays, not the grandchildren | KILLED | KILLED | test_scenemanager: a kept entity keeps what hangs from it, tagged or not, to any depth |
| `ix-prefab-root-only` | S5: the tag keeps only the entities that carry it, not what hangs from them | KILLED | KILLED | test_scenemanager: a kept entity keeps what hangs from it, tagged or not, to any depth |

### The mutants that stay alive, and why

| Mutant or statement | Why no test can tell it from the original |
|---|---|
| `sh-translation-column` (the shear check also compares the translation column of the two matrices) | the model matrix of the new transform has the position as its translation column and `SetWorldMatrix` writes the world's translation as the position, bit for bit (`placed[3] == shearedWorld[3]` is a check of the shear case), so the four extra terms are exactly zero and the maximum does not move. A position so large that float error shows in it would move it; the check leaves the column out on purpose, because a translation is not a shear |
| `InterpolationSystem.cpp:276` and `:284` (`if (entity == entt::null \|\| !registry.valid(entity)) return;` in `PutWorldPoseBack` and `AdoptPose`) | the next statements are `registry.try_get<...>(entity)`, which in EnTT 3.13.2 is `cpool && cpool->contains(entt) ? ... : nullptr` and `contains` is false for the null entity and for a handle whose version is stale, so the line after returns at once with the same effect; the guard is `Snap`'s convention (its neighbour) and keeps the function from depending on how a registry answers a handle that is gone |

`ad-drawn-stays` was on this list at the first writing and is off it: through the Switch the statement is one the call before it makes (`PutWorldPoseBack` of the same entity clears the flag first; probed with an engine-made component on a parented kept body, after a draw, the Switch, a write beside it and the next `BeginTick`: the pose, the world cache and the hash are identical bit for bit with and without it), but `AdoptPose` is a public function with a postcondition of its own (the pose it writes is the simulation's and no picture), and a direct case holds that now.

### What the sweep did not read

Statements that span lines are not candidates of `sweep.py`, so the shear warning's `SUPERSONIC_LOG_WARN` and its condition, the call in `Stop` and the other statements of `ForgetLastLoad`'s callers are read by the hand-written mutants above (`sh-no-warn`, `sh-always-warn`, `fl-stop-missing`, `fl-play-missing`). The sixteen candidates that are not a mutant do not build under `-Werror` (a deleted declaration leaves its uses undeclared, or leaves a variable unused).

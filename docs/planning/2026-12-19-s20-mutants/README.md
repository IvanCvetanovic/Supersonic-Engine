# S20 mutation pass (steps 1 to 3), 19 December 2026, and its second round after the review

Seventy mutants of the code S20 added and the review pass changed, each ONE textual change, built and run against the seven suites that carry S20's claims (and `test_replay` for the two that
touch the replay path). The point of the pass is the one the repository keeps making: a check that cannot fail is not a check. The patches are in [patches/](patches/), the runner is
[run_mutants.py](run_mutants.py) (`--check` counts the occurrences of every `old` string and builds nothing), and the verdict of each is in [results.tsv](results.tsv).

| Round | Commit | Mutants | What it found |
|---|---|---|---|
| First (the S20 closing) | `9f8cd49` | M01 to M26 | one survivor, M10 (below), and a contaminated first run (below). 26 of 26 killed after the new leg. [results-first-pass.tsv](results-first-pass.tsv) is that run as it was written, M10 `SURVIVED` in it |
| Second (after the review's fixes) | `3011cb0`, then `e1c4247` and `2c06139` for the tests the pass asked for | M01 to M26 again, R01 to R29 (the review's fixes), D01 to D03 (the determinism cases), W01 to W11 (the statement sweep), R15-nolocale | **68 killed, 2 survived, both explained**; and two real survivors, one of each kind, found and closed (R11, W06), one crash that stood for a failure (M24), and three mutations that did not build and were written again (R16, W10, W11). [results-superseded.tsv](results-superseded.tsv) holds those six rows as they first came out |
| Round 2 (S20 steps 4 to 6, lane D) | `3b035c2` for the first run; `ab20592` and `f464112` carry the cases it asked for | r2-01 to r2-71 | **18 survived the first pass and 4 did not build; each survivor was a gap in what the tests offered and not in the code, closed by cases written against the mutant. 71 of 71 killed.** [results-r2.tsv](results-r2.tsv) |
| Review pass of round 2 (S20 steps 4 to 6) | `efd0f65` for the first run; `0acc70e`, `6476e1f` and `dc54d0b` carry the cases it asked for | rv-01 to rv-72 | **11 survived the first pass and 1 did not build; ten were gaps in what the tests offered and are closed by cases written against the mutant, one (rv-30) was a mutation that did not build and was written again, and one (rv-15) is equivalent for every suite.** 71 of 72 killed. [results-rv.tsv](results-rv.tsv) |

**Totals now: 70 mutants, every one built, 68 killed by a suite, 2 survived: W05 is equivalent, and R15-nolocale is the control that shows what the default run does not hold (a comma locale is needed).**
**Round 2 (steps 4 to 6, `SaveGame`, below) adds r2-01 to r2-71, every one killed on `f464112`: 141 mutants in all, 139 killed and the same 2 that survive for the reasons above. The review pass of round 2 adds rv-01 to rv-72 (the last section below): four of round 2's (r2-01, r2-03, r2-23, r2-24) lost their anchors to the rewrite of the rotation and are superseded by rv-65, rv-20, rv-66 and rv-30, so the runner knows 213 mutants, 209 of them current (the 70 of the first two rounds, r2-01 to r2-71 less those four, and rv-01 to rv-72): 206 of those killed, and 3 survive for the reasons given (W05 and rv-15 are equivalent, R15-nolocale needs a locale).**
M10 is killed on the final tree by `test_userdata` (the leg it asked for); the old README below says so and keeps the history of how it was found.

## How to run it again

```bash
git worktree add --detach /tmp/w4-mut-s20 <the commit under test>      # the second round: 3011cb0
cd /tmp/w4-mut-s20 && cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON
ninja -C build -j2 test_userdata test_savegame test_json test_serialize test_launchoptions test_assetdatabase test_prefabtree test_replay GameScripts     # the baseline: each must pass
cp build/GameScripts.so build/tests/GameScripts.so     # test_savegame's CameraFollowDemo case needs the plugin beside it, or it ends Skipped
python3 /path/to/run_mutants.py --worktree /tmp/w4-mut-s20 --check     # every mutation must apply exactly once
python3 /path/to/docs/planning/2026-12-19-s20-mutants/run_mutants.py --worktree /tmp/w4-mut-s20 --build build --out results.tsv --patches patches [--only M01,M05]
git worktree remove --force /tmp/w4-mut-s20
```

Each `old` string of a mutation must occur exactly once or the runner stops (a mutation that no longer applies must never read as a survivor). After a mutant the tree is restored with `git checkout` AND `git clean`,
because of what the first run found (below). `ctest` is not used: the runner needs only the seven suites, no display and no device. The suites run from the repository root, as `ctest` runs them.

## The first round: M01 to M26

| Id | The change | What it breaks | Killed by |
|---|---|---|---|
| M01 | `UserFile.cpp`: the temp opened `"wb"`, not `"wbx"` | the temp is no longer made by exclusive create: a name that exists is overwritten, so two writers share a temp | `test_userdata` (a colliding name must be skipped and the other file untouched) |
| M02 | the temp's `fsync` skipped (`if (sync && false)`) | flushed, never synced | `test_userdata` (`fsync` calls counted) |
| M03 | the folder `fsync` after the rename skipped | the rename may not survive a power cut | `test_userdata` (the count includes the folder) |
| M04 | the replaced file's permission bits not copied | a save quietly resets a file somebody made group-readable | `test_userdata` |
| M05 | `backupIf` ignored (any non-empty file is kept) | a damaged primary replaces a good `.bak` | `test_userdata`, `test_savegame` (the backup is never made of a file that does not read as settings) |
| M06 | the stale-temp sweep never runs | a killed write's temp stays for ever | `test_userdata` |
| M07 | `ReadWhole` accepts whatever it read | a file replaced under the read is returned half old, half new | `test_userdata` (a file rewritten from the read hook is `Unstable` after three attempts) |
| M08 | `MoveAside` replaces the NEWEST of sixteen `.bad-N`, not the oldest | the evidence of the latest failure is the first thing lost | `test_userdata` (twenty moves, the oldest replaced first) |
| M09 | a missing primary falls through to `.bak` | a deleted file (a reset) is handed back from an old backup | `test_userdata`, `test_savegame` (a first run) |
| **M10** | **an unreadable primary is moved aside as if it were damaged** | **a permission problem, which a later run as the right user would not have, renames the player's file to `.bad-1`** | **SURVIVED; see below; killed by the new leg of `test_userdata`** |
| M11 | the "a part begins with a dot" refusal removed | `..` and hidden names are accepted as a file name under the user folder | `test_userdata` (the guard's table) |
| M12 | the Windows device-name refusal removed (`con`, `nul`, `com1`) | a save that cannot be made on Windows | `test_userdata` (the guard's table) |
| M13 | a relative `--user-data` is used | a hermetic run writes wherever the process was started | `test_userdata` (the override's refusals) |
| M14 | `Json::Writer` allows nesting one level past the parser's 64 | a document the writer makes does not read | `test_json` (the depth refusal at 65) |
| M15 | a non-finite number written as `0`, not `null` | an infinity becomes a plausible value | `test_json` |
| M16 | a key written twice in one object is accepted | the parser keeps the last, the writer's author meant the first | `test_json` |
| M17 | `--user-data` kept as typed, not made absolute | a relative folder follows a later `chdir` | `test_launchoptions` |
| M18 | a size pair is not held to `IsUsableWindowSize` | a 10 by 10 window from a file | `test_savegame` (the 60-row damaged-field table) |
| M19 | `Version` is not kept at the file's larger value | a newer build's file is written back as this build's | `test_savegame` |
| M20 | a fullscreen mode the monitor lacks asks for nothing (the `SetFullscreen(true)` fall-back removed) while the report says it did | the player's save from another monitor leaves them windowed | `test_savegame` (`Apply` against a stand-in window) |
| M21 | `ApplyToManifest` leaves `fitWindowToMonitor` on | the manifest's fitted size overrides the player's chosen one | `test_savegame` |
| M22 | `Save`'s backup probe always true | damage replaces the last good file | `test_savegame` |
| M23 | `ImportPlayerControls` reports success while a replay refused it | a game thinks rebinding worked while the input is a replay's | `test_savegame` (the controls during a replay) |
| M24 | a game's own (non-engine) keys are dropped on read | a save loses a game's own state in the file | `test_savegame` |
| M25 | `Serialize` writes a refresh rate that `Parse` refuses | what was written reads back with a warning | `test_savegame` (what is written reads back without a warning) |
| M26 | `AtomicFile` no longer syncs its temp | the editor's files lose the sync S20 added | `test_serialize` (the count of syncs) |


## The second round: R, D and W

Run on the commit the review pass left (`3011cb0`) with the suites as they stood, then three mutants again on the commits that added the checks they asked for. R15 runs under `LOCPATH=/tmp/ss_loc`
(a `de_DE.UTF-8` made by `localedef -i de_DE -f UTF-8`); everything else runs with none, as a default tree is.

| Id | The change | Killed by |
|---|---|---|
| R01 | `transientErrno` without `EACCES` | `test_userdata` |
| R02 | every open error retried | `test_userdata` |
| R03 | `MoveAside` without its time stamp | `test_userdata` |
| R04 | a huge refused file kept whole, not as its head | `test_userdata` |
| R05 | `farFromNow` one direction only | `test_userdata` (a temp dated ahead) |
| R06 | `AtomicFile` never sweeps | `test_userdata` |
| R07 | a surrogate pair not combined | `test_json` |
| R08 | a non-hex digit in `\u` read as 0 | `test_json` |
| R09 to R13 | `Utf8LengthAt` without its surrogate, overlong-3, overlong-4, past-U+10FFFF and continuation clauses | `test_json`; **R11 survived on `3011cb0`**, three cases were added, and it is killed on `e1c4247` (the failing run: `/home/user/w4-evidence/S20/review/fail-first-overlong4-mutant-R11.log`, four checks) |
| R14 | `FloatText` without its check of the reader's route | `test_json` |
| R15 | `PrintfDigits` leaves printf's decimal comma | `test_json`, **only under a comma locale** (R15-nolocale is the same edit without one: it survives, and `test_json` and `test_savegame` end Skipped saying why) |
| R16 | a document with no usable member accepted | `test_savegame` (the first form did not build: `anyMember` became unused under `-Werror`) |
| R17 | `Serialize` without the compact retry | `test_savegame` |
| R18 | `Serialize` without the size check | `test_savegame` |
| R19 | the merged volume set without its limit | `test_savegame` |
| R20 | `Serialize` without the volume limit | `test_savegame` |
| R21 | the kept keys without their limit | `test_savegame` |
| R22 | a name that is not UTF-8 accepted | `test_savegame` |
| R23 | a warning quotes control bytes raw | `test_savegame` |
| R24 | a game called Con gets a folder | `test_userdata` |
| R25 | `"con .txt"` and `"nul  "` not devices | `test_userdata` |
| R26 | `COM0` and `LPT0` not devices | `test_userdata` |
| R27 | `.BAK` in capitals not a name the layer makes | `test_userdata` |
| R28 | `AtomicFile` sweeps after every write | `test_userdata` |
| R29 | the sweep takes another file's temp | `test_userdata` |
| D01 | `Input::TickWasPressed` reads the live bindings during a replay | `test_savegame` (the recorded press is replayed whatever the controls are) and `test_replay` |
| D02 | a replayed tick keeps the live window's view | `test_savegame` (CameraFollowDemo) and `test_replay` |
| D03 | the player's UI scale never reaches `UIScaleSettings` | `test_savegame` |

D01 to D03 are the proof that the determinism cases of the review can fail: each is a change to the ENGINE (`Input.cpp`, `ViewportInfo.hpp`, `PlayerSettings.cpp`), not to what S20 added, and a case that none of them
could break would be one that pins nothing.

**M24 was killed by a crash.** After the review's fix the root loop of unknown keys goes through `keepOrNote`, so M24 was written again for it; `testTheKeysAGameKeepsAreCapped` then took `front()` of an empty list and the suite ended in
`SIGSEGV` (exit -11), which the runner counted as killed. A crash is a kill and a bad one: it says nothing about WHAT failed. The line is guarded (`!Extras().empty() &&`) and the mutant now ends with 23 failures and exit 1
(`/home/user/w4-evidence/S20/review/fail-first-M24-clean-failure.log`).

## The statement sweep, W01 to W11

The card asks for one statement deleted at a time from each pure function whose bits a hash, a recording or a replay depends on. **S20 adds none** (nothing it writes reaches `StateHash`, a snapshot, a recording or a replay: that is
what the two-folder cases of `test_savegame` hold, and D01 to D03 show they could fail). The review added or changed pure functions that decide what a player's file says, and the sweep is run over those anyway:

| Function | Statements and clauses deleted | Result |
|---|---|---|
| `Utf8LengthAt` | the ASCII return (W01); the lead range's lower bound (W02); the continuation's contribution to the code point (W03); the four clauses of the validity test (R09 to R12); the continuation check (R13) | all killed; `i + length > text.size()` is not swept: it is redundant for a `std::string`, whose terminating NUL is not a continuation byte, so the loop stops there either way |
| `CleanUtf8` | the valid prefix (W04); the early return (W05) | W04 killed; **W05 is equivalent**: the second loop copies a valid character as it is, so the early return only saves an allocation |
| `readHex4` and the `\u` branch | the length check (W06); the non-hex refusal (R08); the pair combination (R07); the lone low half (W07); the resume after a high half with no low half (W08) | all killed; **W06 survived on `e1c4247`**: the document was still refused, with the other reason, and nothing asked for the words. Three checks of the reason were added (the failing run: `fail-first-truncated-escape-mutant-W06.log`, two checks) and it is killed on `2c06139` |
| `FloatText` and `PrintfNumberText` | the reader's-route check (R14); the fall-back's digit limit (W09); the rising precision's `break` (W10); the point put back (R15) | all killed (W10 needed a second form: the first left a variable unused under `-Werror`) |
| `farFromNow`, the guard (`isDeviceName`, `endsLikeAFileLayerArtifact`, `UserDataDirectory`) | one direction (R05); the trailing-space strip (R25); `COM0` (R26); the case fold (R27); the dot split (W11); the device refusal for a folder (R24) | all killed |
| `shortName`, `validName`, `keep`, the merged volume cap | R23, R22, R21, R19 | all killed |

## What the second round found, in the order it found it

1. **R11 and W06 were real survivors, and both were gaps in what the tests OFFERED, not in the code.** The writer's check was right and no case offered an overlong four-byte form; the reader's message was right and no case asked for it.
   The cases were written against the mutants, which is the only order that shows they can fail.
2. **A crash is not a failure (M24).** A kill by `SIGSEGV` hides which assertion would have caught it; the suites now say what failed.
3. **A mutation that does not build proves nothing (R16, W10, W11).** `-Werror` turned an unused variable into a build failure, which the runner reports as `BUILD-FAIL` and which counts for nothing; each was written again so
   that it builds (`&& false`), and ran.
4. **R15 is the honest limit of a default run.** The comma legs of `test_json` and `test_savegame` need a locale that this box lacks until `localedef` makes one, so R15 dies under `LOCPATH` and lives without it.
   That is why the two suites now END Skipped, with a line each, where they used to say `CHECK_MSG(true, ...)`: a machine without the locale does not read as one that passed.
5. **The runner broke on a mutant's output** (R09, the UTF-8 mutant, makes the suite print bytes that are not UTF-8): `subprocess` is now told `errors="replace"`, and the run resumed from R09. The runner does not read
   the output of a mutant for anything but its exit status.

## What the first round found

**M10 survived.** `test_userdata` had a leg that read an unreadable file through `ReadWhole` and a table of what `ReadRecovering` does with a damaged one, and none that asked what `ReadRecovering` does with a
file it simply may not read. The code is right (only a file that is wrong is moved aside: an unreadable one is the machine's, and moving it would hide it from a read that works a moment later); no check said so.
The leg now in `testRecoveryTakesThePrimaryThenTheBackupAndMovesAsideWhatItRefused`: a primary with its mode taken away is read as `nobody` (as root the call drops to `nobody`; else the mode bits do it), the
backup answers, nothing is moved aside and the primary is where it was. **Its first form did not kill the mutant** ([the run is kept](M10-with-new-leg.txt) as it ended with the second form): `nobody` cannot rename
a file in a folder it cannot write to, so the mutated code's move failed and the test saw nothing move. The folder is now open to everybody for that leg, so that the mutated code CAN move the file; with the
mutant the leg fails twice (`movedTo` is `settings.json.bad-1` and the primary is gone), without it `test_userdata` is 270 checks and passes.

**The first run was contaminated, and the way it was found is worth keeping.** M13 (a relative override is used) makes a folder named after the override in the process's working directory. The old check,
`!exists("relative/folder")`, then failed for EVERY mutant after it, so M14 to M26 read as "killed by `test_userdata`" for the wrong reason (a leftover folder, not their own change). The pattern in the log
that gave it away was one suite killing mutants that could not touch it (a JSON writer's depth by the user-data suite). Three repairs, each kept: the runner now runs `git clean` between mutants; the check uses a
name of its own for each run and removes what it made; and M13 to M26 were run again from a clean tree (the table above is the second run's for those). M02 and M12 did not build the first time (`-Werror`
caught the parameter and the function the mutation left unused); they are now written `&& false` and were re-run.

## What the pass does not show

It ran on Linux, as root, so a mutant of the Windows branches (`renameOver`'s retries, `_commit`, `_wfopen`) was neither built nor run: they are `#if _WIN32` code that no gate here compiles. Those are the handoff's
V1 to V6, and a mutation pass of them is the first thing worth doing once an MSVC build exists. Nothing in `PlayerSettings::Apply` past the stand-in window, and the real `SetFullscreenMode` that a monitor's mode
list drives, was mutated either: `tests/settings_host.cpp` is how the laptops look at that.


## Round 2: r2-01 to r2-71, the save slots (19 December 2026)

Seventy-one mutants of what steps 4 to 6 added: `SaveGame.cpp` (rotation and its guards, recovery, the name guard, the migration table, the envelope, the structural scan, the header scan `List` uses, the restore),
`SceneManager.cpp` (the queued restore, its order against a load, `HasPending`), `SceneSerializer.cpp`, `RecordingSession.cpp` (the label on the `load` line) and `UserFile.cpp` (`ReadRange`, `beforeCommit`). The patches
are `patches/r2-NN.patch`; the runner takes `--round r2`, and runs six suites for them (`test_savegame`, `test_userdata`, `test_scenemanager`, `test_serialize`, `test_replay`, `test_simdriver`) with a
`de_DE.UTF-8` made by `localedef` in `LOCPATH` (so the comma legs run) and the plugin beside the binaries. A suite that ends Skipped (exit 77) is not a kill; any other status is.

```bash
git worktree add --detach /tmp/w4-mut-s20 <the commit under test>
cd /tmp/w4-mut-s20 && cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON
ninja -C build -j2 test_savegame test_userdata test_scenemanager test_serialize test_replay test_simdriver GameScripts   # the baseline: each must pass (test_savegame ends Skipped without LOCPATH)
cp build/GameScripts.so build/tests/GameScripts.so
python3 /path/to/run_mutants.py --worktree /tmp/w4-mut-s20 --check                     # every mutation must apply exactly once (141 mutants, 0 that do not)
LOCPATH=<dir with de_DE.UTF-8> python3 /path/to/run_mutants.py --worktree /tmp/w4-mut-s20 --build build --round r2 --out results-r2.tsv --patches patches
```

**The first pass (r2-01 to r2-53): 4 did not build and 8 survived.**

1. **Four mutations did not build** (r2-02, r2-17, r2-20, r2-40): `-Werror` turned an unused parameter, a misleading indentation, a set-but-unused variable and an unused function into build failures, which the runner reports as
   `BUILD-FAIL` and which prove nothing. Each was written again so that it builds (`&& false`, braces, `|| true`) and ran. All four are killed.
2. **r2-26, the engine stamps `SavedAt` from the wall clock when the game gave none, survived, and it is the one that mattered.** The claim "the engine reads no clock" was held by a case that went through `Compose`, which
   is not where a clock would be read: `Write` is. The case now writes with no `SavedAt` and requires the file to say 0.
3. **r2-27 (an empty store is written as a `Globals` block) and r2-39 (a `Globals` inside the snapshot of a hand-edited slot is read as the slot's)** were held only by whole-world cases whose stores were not empty, and
   whose hand-edited slot went through `Queue`, which overwrites the member the mutant left behind. The cases now go to `Compose` and `ParseEnvelope` directly.
4. **r2-33 (`Restore` never recovers a damaged primary)**: `Read` with `recover` was held, `Restore`'s own passing of the option was not. A restore of a damaged primary with older generations behind it, and one told
   not to recover, are cases now.
5. **r2-35 and r2-36 (a load and a restore requested in the two orders)**: the case had a restore then a New scene, and a restore after a New scene; not a restore and a load of a FILE in both orders, where each mutant leaves the
   earlier request pending and the world changes twice.
6. **r2-19 and r2-20 (`List`'s two scanners with strings that hold escaped quotes and brackets) and r2-51 (a cut name is not reported)**: a header whose Note member and slot name hold `\"`, `}` and `[`, and a
   `Compose` whose warnings are each named and not only counted.

**The statement sweep, continued (r2-40 to r2-71)**: one statement or clause at a time over `CleanSlotName`, `GenerationPath`, `Migrate`, `Compose`, `capText`, then (r2-54 to r2-71) `scanStructure`, `readSlotInfo`,
`readVersion`, `looksWhole`, `lastNonSpace` and `LabelFor`. Of the first set (r2-40 to r2-53) one did not build (r2-40) and one survived (r2-51), both above, and the other twelve were killed at once; **ten of the second set survived** and each was a gap: the scan's sentences (a nesting past the limit, a wrong closing bracket, a
string and brackets left open, which a later parser error would have hidden behind the same status); the count of values, which was held by "five million is refused" and not at the limit, so that dropping the count of
containers, of members or of elements after the first could not be seen (the cases now hold a document one value over the limit refused, and one AT the limit passing the scan, for an array and for an object); a primary
with trailing text, with no `Slot` at its head and with no `Version`, which must not be rotated (they would push a good generation out), and one saved with CR LF line endings, which must be (r2-71 would have stopped a
slot an editor touched on Windows from ever being kept as a backup); and the label of a folder written with a trailing separator (r2-68).

**What it does not show.** It ran on Linux, as root, so the Windows branches (`renameReplace`'s six retries over 420 ms, `_commit`, the `#if` legs of the file layer) were neither built nor mutated: hand-off V15 and V16 are
where they are looked at. `r2-32` (a restore that does not put the physics settings back) also crashes `test_serialize` with `SIGSEGV` (the status in the table is -11), as well as failing `test_savegame` for its own reason: a crash is
not a failure, and the case that names it is `test_savegame`'s. Not mutated: `Delete`'s loop beyond its order (r2-23), the candidate ordering and the cap of `List` beyond r2-21 and r2-22 (the 4,146-file case holds them by
a count), `generationsOnDisk`, `skipValue`'s unquoted-value branch, and `tests/settings_host.cpp`. No mutant was found equivalent.

## The review pass of round 2: rv-01 to rv-72 (19 December 2026)

Seventy-two mutants of what the review pass of steps 4 to 6 added or changed, each ONE textual change, run by `--round rv` against `test_savegame` alone for `SaveGame.cpp` (the only suite that uses it) with the plugin beside
it and `LOCPATH` at a `de_DE.UTF-8` made by `localedef`, and against more suites where the change is in the engine's own files: `test_serialize` and `test_scenemanager` for `EntityListCodec`, `SceneSerializer`,
`AssetVersion` and `CameraRigCodec` (rv-09 to rv-11, rv-58 to rv-64), `test_simdriver` for `SimulationDriver` (rv-57 to rv-59). The patches are `patches/rv-NN.patch`, the runner's `--check` reads all 213 mutants of the
file (round 2's four that lost their anchors are listed as superseded and not counted as stale: r2-01 by rv-65, r2-03 by rv-20, r2-23 by rv-66, r2-24 by rv-30), and [results-rv.tsv](results-rv.tsv) has the verdict of the first run and
the final one of each.

| Mutants | What they change | Finding they hold |
|---|---|---|
| rv-01 to rv-05 | `Write` without the pose bracket; the bracket's four parts (the transform, the camera, the interpolation state; and inside a tick) | 1: a slot is the simulation's pose, not the picture |
| rv-06 to rv-11 | `Entities` of numbers, the entity limit at, below and past the boundary in the reader, the codec and a Switch | 9, 10, and the dangling `Parent` |
| rv-12 to rv-15 | `Json::Value::Take`, the moved snapshot, the queued restore's move | 4, 11 (the memory) |
| rv-16 to rv-25, rv-65 | the rotation: the undo, the first-free copy, the gap, the prune to the spare name, the order of the moves and of the undo | 3 |
| rv-26 to rv-31 | recovery: a file over a limit is not damaged, the copy and not a move, the steps, the put-back, no replacement without the evidence | 13, 14, 15 |
| rv-32 to rv-39 | what `Write` refuses: the value count (at the limit and past it), the byte cap's warning, a symlink, a newer build's slot, the head read | 5, 12, 17, TooNew |
| rv-40 to rv-44 | `List`: the byte-order mark, the smallest names kept, the cap's boundary, `truncated`, the order of the answer | 16, 20 |
| rv-45 | `List`'s allowance of directory entries | 20 |
| rv-46 to rv-56 | `PlausibleScenePath` one statement at a time, and `Restore`'s use of it | 19 |
| rv-57 to rv-62 | what a load or a restore resets: the contact tracker, the dial's requests, the event queue, the audio ledger, the sprite events, the collision exceptions | 13 (the measurement) |
| rv-63, rv-64 | a Version 2 snapshot is not given the ground plane; a camera's stored entity reference | 7 |
| rv-66, rv-67 | `Delete`'s order and its highest generation name | 3 (the spare name) |
| rv-68 to rv-72 | `looksWhole` one statement at a time | 3 (what a rotation keeps) |

**What the first pass found: 11 survivors and one mutation that did not build.**

1. **rv-30 did not build** (`-Werror`: the guard of the put-back was a variable that became set and never used): written again as `false && replaceIt`. Killed.
2. **rv-02, a `Write` inside a tick swaps the previous tick's end pose over what the tick had done, survived.** The case held a write between ticks (the three alphas) and a write at the first moment of a tick, where the
   transforms are the world's already: nothing moved after `BeginTick`. A case now moves the body and the camera after it and writes: the file holds the moved pose and the registry still has it (the bracket does nothing
   inside a tick, which the header says). Killed.
3. **rv-07, the reader refuses one entity too early, survived.** The codec's boundary and the loader's were held (rv-10, rv-11), the reader's own was held past the limit only (a million and a hundred thousand). The case
   now reads exactly a million and one: the first reads, the second is `TooLarge` with its number. Killed.
4. **rv-18 and rv-22 survived, and they are each other's cover.** A rotation rename that fails undoes what it moved (rv-22) AND the code after the write undoes it again when the save lands with no copy (rv-18): either
   mutant alone leaves the other undo to do it. rv-22 differs in WHEN: the undo in the rename's own branch happens before the commit, so a writer killed at the commit step leaves the generations where they were; the
   case now reads the folder at the `commit` step (the spare name is empty and the oldest is at its own). rv-18 needs a save that lands with no copy and with the rotation DONE: a folder is made at the first generation's name
   at the `rotated` step, which a file cannot replace, so the copy fails, the save lands, and the oldest generation must be at its own name and not dropped by the prune as the spare. Both killed.
5. **rv-31, a damaged file whose evidence could not be kept is replaced all the same, survived.** The evidence is a copy next to the file, which fails when nothing can be made in the folder: a POSIX leg (root drops to
   `nobody`, as the read-only folder case does) reads a half file in a folder of mode 0555 and requires the older generation, no put-back warning, `recovered` false and the file as it was. Killed.
6. **rv-49, a DEL in a scene path, survived.** The table had the NUL and the newline, not the other end of the rule; it has `0x7f`, `0x1f`, a space and a UTF-8 letter now. Killed.
7. **rv-67, `Delete` leaves the highest generation name, survived.** The case deleted slots of two and three generations; a slot that once kept the most and a save killed in a rotation leave `.bak5` and `.bak8`, which
   a delete must take with the slot. Killed.
8. **rv-45, `List` never stops looking, was unreachable** (a million files) and is not any more: `List` takes the allowance of directory entries as a second argument (`kMaxVisitedEntries` by default, the number the
   file held privately) and a case lowers it to twelve, eleven and five over twelve slots, with two files that are no slots using it up. The case could not fail first against the old signature (it does not compile).
   Killed.
9. **rv-71 and rv-72 (the sweep of `looksWhole`) survived.** A file whose brackets do not match but whose head and last byte look like a slot, and one that says Version and Slot only past the first 16 KiB, were each
   looked for by the code and tried by no case. Three rows of the worth-keeping table hold them now. Killed. rv-68 to rv-70 (the last byte, the Slot, the Version) were killed the first time.

**One survivor stays, and it is equivalent for every suite: rv-15** (`ParseEnvelope` copies the snapshot out of the parsed tree instead of taking it). Both give a slot that reads the same. What differs is the peak of memory
(the review's probe, one 31 MB slot: 1,143,124 KB with the copy and 610,708 KB with the move, GCC 13.3 Release on Linux), which a suite cannot hold without a memory limit it would then have to share with every other
configuration and compiler; `Take`'s own cases (rv-12, rv-13) and the queued restore's (rv-14) hold the parts of it a suite can see. It is not a gap in a test that could be written; it is a number, and the number is in UPGRADING.md.

**How the cases were shown to fail.** These cases pin behaviour that was already right, so none could fail first against the code: each fails under its mutant, which is the evidence. The first run was against `efd0f65`; the
mutants that survived it were run again on the commits that added the cases (`0acc70e`, `6476e1f`, `dc54d0b`), and every case only ADDS checks, so the mutants killed the first time stay killed (a full re-run of all 72 was not done).

**What it does not show.** It ran on Linux as root, so the Windows branches of the rotation, the copy and the folder-in-the-way cases were not mutated; rv-31's leg and the `66,000` List case are POSIX-only by their own `#if`.
Statement deletion was done for the pure functions the review pass changed (`PlausibleScenePath`, `looksWhole`, the byte-order mark of the head scan); `CleanSlotName`, `scanStructure` and `skipValue` were swept in
the earlier rounds and not again. No ASan tree was built (this lane's rule), so a memory error in one of the fixes would be found only by the sanitizer leg of the integration.

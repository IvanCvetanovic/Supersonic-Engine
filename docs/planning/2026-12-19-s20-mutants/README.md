# S20 mutation pass (steps 1 to 3), 19 December 2026

Twenty-six mutants of the code S20 added, each ONE textual change, built and run against the seven suites that carry S20's claims. The point of the pass is the one the repository keeps making: a check that
cannot fail is not a check. **26 of 26 are killed; one (M10) survived the suites as they stood, and a new leg of `test_userdata` was written for it** (below). The patches are in
[patches/](patches/), the runner is [run_mutants.py](run_mutants.py), and the verdict of each is in [results.tsv](results.tsv).

## How to run it again

```bash
git worktree add --detach /tmp/w4-mut-s20 <the commit under test>
cd /tmp/w4-mut-s20 && cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON
ninja -C build -j2 test_userdata test_savegame test_json test_serialize test_launchoptions test_assetdatabase test_prefabtree     # the baseline: each must pass
python3 /path/to/docs/planning/2026-12-19-s20-mutants/run_mutants.py --worktree /tmp/w4-mut-s20 --build build --out results.tsv --patches patches [--only M01,M05]
git worktree remove --force /tmp/w4-mut-s20
```

Each `old` string of a mutation must occur exactly once or the runner stops (a mutation that no longer applies must never read as a survivor). After a mutant the tree is restored with `git checkout` AND `git clean`,
because of what the first run found (below). `ctest` is not used: the runner needs only the seven suites, no display and no device. The suites run from the repository root, as `ctest` runs them.

## The mutants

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

## What the pass found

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

## The statement sweep: not applicable, and why

The card asks for one statement deleted at a time from each pure function whose bits a hash, a recording or a replay depends on. **S20 adds none**: nothing it writes reaches `StateHash`, a snapshot, a recording or
a replay, which is the claim `test_savegame`'s two-folder cases hold (the same run under different settings has the same hash and tick, a recording made under one replays under the other, and a layer that DOES
read a setting into the simulation changes the hash: that last case is the control that shows the harness would see it). The functions whose bits matter here are the writer's number text and the settings'
read and write, and those are what M14 to M25 mutate, a behaviour at a time, against a check for each.

## What the pass does not show

It ran on Linux, as root, so a mutant of the Windows branches (`renameOver`'s retries, `_commit`, `_wfopen`) was neither built nor run: they are `#if _WIN32` code that no gate here compiles. Those are the handoff's
V1 to V6, and a mutation pass of them is the first thing worth doing once an MSVC build exists. Nothing in `PlayerSettings::Apply` past the stand-in window, and the real `SetFullscreenMode` that a monitor's mode
list drives, was mutated either: `tests/settings_host.cpp` is how the laptops look at that.

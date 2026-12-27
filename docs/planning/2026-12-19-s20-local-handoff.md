# Local verification handoff: user files, player settings, save slots and the restore measurement (S20, steps 1 to 6), 19 December 2026

**Read this first if you are the agent asked to verify S20 on the owner's PC and laptops.**
It says what S20 changed, what the cloud session has and has not checked, what it could not test at all, and what to run, in order, with the result each step should give written down
*before* the run. It is a document of the same kind as the others in this directory ([2026-12-13-s14-local-handoff.md](2026-12-13-s14-local-handoff.md),
[2026-12-12-s13-local-handoff.md](2026-12-12-s13-local-handoff.md), [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) and the ones they list). Their Rules and recipes apply
here unchanged and are not repeated: a failing check is a finding and never a number to re-pin; run each executable once (Smart App Control); absolute paths for anything you keep; record each
machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S20](2026-11-27-plan/cards/S20.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 4 lane C, on branch `wave4/c`, on top of `9be84c5`. **Steps 1 to 3 are round 1 (V1 to V13); round 2 (lane D, `wave4/d`, on `976be35`) is steps 4 and 6 and the MEASUREMENT half of step 5: the save envelope and slots, and a table of what a slot does not bring back (V14 to V21 below, and the section "Round 2" after the review pass's).
The checkpoint contract itself, a runtime snapshot that brings the hidden state back, is NOT built and waits for the owner's word (card S20, open question 4).**
**The code to verify** is the tip of that branch at which this file exists. **Nobody has run any of it on Windows, macOS or a real monitor: the cloud box is Linux, runs as root, has a software
Vulkan device and no display but Xvfb's, and everything below that says "Windows" or "on each laptop" is the part that is yours.**

| Commit | What |
|---|---|
| `343704e` | the card |
| `e6fd7b6` | `Json::Writer`, a streaming writer that cannot make a document the reader refuses |
| `293420d` | `UserFile` (the user-file layer) and `AtomicFile`'s unique, synced temporary; the eight checks that named `<file>.tmp` became directory listings |
| `88e2978` | `--user-data` and `SUPERSONIC_USER_DATA` move the player's folder; a file name under it is guarded (`UserDataFile`) |
| `c24a1db` | `PlayerSettings`, the player's volumes and controls as a file, `ExportPlayerControls` and `ImportPlayerControls`, `AudioVoiceControl::GroupByName`, and the new suite `test_savegame` |
| `60ee5c5` | `tests/settings_host.cpp`, the program the Windows and laptop steps below run |
| the commits after it | the mutation pass and what its survivors asked for, the documents (ARCHITECTURE.md 8j, README, the card's As built, the tracker row) and this file |
| `e7a1090` to `3011cb0`, and the commits after them | **the review pass** (two independent reviews of the above, each finding re-checked against the code by a probe and fixed failing-test-first or rejected with evidence): the file layer's retries, move-aside order and sweep, the name guard, the JSON reader's `\u` and the writer's UTF-8 and floats, `PlayerSettings`'s limits, the qualified determinism claim, the suites' floors. UPGRADING's second S20 entry says what changed; the section after the table below says what it adds to the checklist |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the other records in this directory this is a dated snapshot: append your results to the
Outcome at the foot, on a branch (`local-verification-s20`), and do not edit the sections above it.

## What S20 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has two S20 entries, "S20, steps 1 to 3" and "S20, the review pass" (what the second changed is in the section after the cloud's table). In short:

- **A place for the player's files that a run can move.** `--user-data <dir>` and `SUPERSONIC_USER_DATA` replace the platform root (`%APPDATA%`, `~/Library/Application Support`, `$XDG_DATA_HOME`); the
  game's cleaned name is still appended; an override that is relative or unusable gives an EMPTY folder and never the real one. `UserDataFile(application, relative)` refuses a name that would not move
  between machines.
- **A file layer that survives a kill** (`src/platform/UserFile.hpp`): a unique exclusive temp, two halves, flushed and synced, an optional `.bak`, a rename, the folder synced; a refused file moved aside to
  `<name>.bad-N` and its backup read. `AtomicFile` (scenes, prefabs, materials, `.meta`, the input map) takes the unique temp and the sync, and keeps its in-place fallback.
- **`Json::Writer`**, which cannot make a document the reader refuses.
- **`PlayerSettings`** (`src/core/PlayerSettings.hpp`): window and fullscreen mode, present, frame limit, render scale, UI scale, volumes by group name, a language, the player's controls and a game's own keys,
  in one `settings.json`, read tolerantly per field, written back with the keys it did not know, applied through the objects the engine already publishes. **Opt-in: the engine never loads it.**
- **No script ABI change** (no 14.17; the context stays at 200 bytes). No scene key, component, hash, replay, shader or CMake option changes.
- **A rule that did not change, restated:** a player's settings are not simulation state. Nothing here reaches `StateHash`, a snapshot, a recording or a replay, and none of it runs inside a tick step.

**Values that moved on purpose: none.** `MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`, `TimeStutter` `6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`,
`RandomWalk` `f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`, `SignalDemo` `6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`, the bench's four checksums and
the corpus traces are as they were.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Linux, **as root**, Mesa lavapipe under Xvfb where a window was needed. Evidence is in `/home/user/w4-evidence/S20/` on the cloud box and is not in git.

| Gate | What it showed |
|---|---|
| A WERROR build of every target, GCC 13.3, Release | exit 0, no warning |
| `ctest`, `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1` under `xvfb-run -a` | 99 of 99 (97 suites, `test_reporttext`, `test_shaderlock`); `test_inputmap` (no decimal-comma locale) and `test_hotreload` (root) Skipped, as ever |
| `test_userdata` | 353 checks after the review pass (270 at the first closing), with every POSIX leg run (the read-only folder by dropping to `nobody` for the call, the full disk by `RLIMIT_FSIZE`, a child killed by `SIGKILL` between the halves of a write) |
| `test_savegame` (round 1's gate, history: the current counts are V1's and the round 2 paragraph's) | 1136 checks after the review pass (1012 at the first closing; 1145 where a comma locale exists), 21 cases: the tolerance table (60 rows), round trip and byte-stable second save, unknown keys kept, versions, recovery, `Apply` against stand-ins and a headless `AudioEngine`, the manifest, the controls, and the two-folder determinism and replay cases with their control, then (review pass) a run that reads an action inside a tick, one that reads the UI scale, the window's shape against a camera rig, and the frame cadence against a parented world |
| `tests/settings_host.cpp` on Linux | `write`, `write`, then a third `write` killed with `SIGKILL` at the half: the folder then held generation 2 whole, its `.bak`, and a temp of exactly half the bytes that `check` never read. `apply` under Xvfb through a real GLFW window: a windowed size, fullscreen at the desktop mode, fullscreen at an exactly listed mode and back to windowed, each with a PASS verdict |
| `tools/check.sh docs` | exit 0 |
| The mutation pass | see [the mutants' README](2026-12-19-s20-mutants/README.md) |
| `git status -- assets/shaders` | empty: no `.spv` was written |

The remaining gates of the lane (replay, the corpus compare, `options`, `headless`, Clang 18) are listed with their results in the card's As built.

## What the cloud could not implement or test

| What | Why the cloud could not | Step |
|---|---|---|
| **Windows**: `fs::rename` over a file a virus scanner or an indexer holds open; `_commit` (`FlushFileBuffers`) on the temp; `fopen("wbx")` and `_wfopen` under MSVC; a temp killed by `TerminateProcess`; a path past 260 characters; the Debug configuration's checked standard library over the new code | No Windows box. The layer retries a rename six times over 420 ms on Windows; whether that is enough, and what the sentence says when it is not, is the finding | V1 to V6 |
| **`%APPDATA%` with a profile folder that is not ANSI** (a c-acute on a Western European code page) | `UserDataDirectory` reads it wide; nothing here could set it. **`--user-data` and `SUPERSONIC_USER_DATA` are read NARROW**, like every path flag the engine has, so a non-ANSI override is best-fitted by the code page: give such a folder through `APPDATA` | V5 |
| **macOS**: `F_FULLFSYNC` | written, never compiled on a Mac | V8 |
| **A real mode list**: a saved fullscreen mode applied from what a laptop's monitor offers, with the refresh rate. Xvfb offers one mode, `1600x900@0`, so only the exact-mode path ran, and a fall-back from a rate the monitor lacks ran only against a stand-in | No real monitor. The two laptops have different ones | V7, on EACH laptop |
| **A power cut** on a drive that acknowledges a flush without making it | nothing can show it; the layer asks for the flush and says in ARCHITECTURE.md 8j that it cannot do more | none |
| **Penumbra (pin `1a05128`) and Magic Portals (pin `1fc77be`)** against this engine | their repositories are not on the cloud box; neither uses the engine's UI or settings, and both call `UserDataDirectory` with the manifest title, which keeps its paths and its sanitising | V9 |

## What the review pass added to this list

Two independent reviews of steps 1 to 3 gave about two dozen findings. Each was re-checked against the code by a probe; the ones that were real are fixed (failing test first, kept in `/home/user/w4-evidence/S20/review/`) and
the rest are rejected with the evidence in the tip commit's report. What changes for the machines:

- **New code the cloud could only run on Linux, as root:** `ReadWhole` retries an open or a read refused with `EACCES`, `EBUSY`, `EAGAIN`, `EINTR` or `ETXTBSY` (four attempts 25 ms apart) before it answers `Unreadable`. On Windows a sharing violation arrives as `EACCES`
  from `_wfopen`, and that mapping is the thing nobody has seen: V12.
- **Comma-locale legs.** `test_json` (the reader, the writer's point and the printf route for numbers) and `test_savegame` (the file written and read under a decimal comma) ran on the cloud only after `localedef` made a `de_DE.UTF-8`, once (627 and 1145 checks, 0 failures; the default
  run does not have one and ends them Skipped, with a line each): V11.
- **Policies the review recorded, not changed.** A symlink where a player's file should be is written THROUGH (the link stays a link; `MoveAside` moves the link): planting one needs write access to the player's own folder, which already replaces the file outright. And the two `fsync`s a write
  costs (the file, then the folder) were measured once on a VM's `/tmp` at 0.33 ms for a small file against 0.01 ms for a plain stream write; a `.meta` pays them as well, since it carries the guid and cannot be regenerated. Nothing has been measured on the owner's disks: V13.
- **The determinism claim is narrower and is held by cases.** "A replay gives the same result under any settings file" holds for a game whose ticks do not read one; they do through the UI scale (`widgets.uiScale`), the window's shape (a camera rig) and the frame cadence (H1, H3). Nothing for
  the machines to do: V10 stays the check that the tick did not move.

## Round 2 (steps 4 to 6): what changed for the machines

[UPGRADING.md](../../UPGRADING.md) has the entry "S20, steps 4 to 6". In short, what a game sees (all of it opt-in: the engine never writes a slot, and a run that uses none records, hashes and replays as before):

- **`SaveGame`** (`src/core/SaveGame.hpp`): `Write`, `Read`, `List`, `Delete` and `Restore` for save slots, files `<folder>/<name>.sav` holding `{Version, Slot{Name, PlayTime, Scene, EngineVersion, SavedAt}, Globals, Snapshot}`; the game gives `PlayTime` and `SavedAt` and the
  engine reads no clock for either; a name cannot leave the folder; N generations (default 3: `x.sav`, `.bak`, `.bak2`) rotate so that a writer killed at any step leaves a whole slot; `List` reads the head and the last bytes of each file and never a snapshot; a slot from a newer build is refused and never moved; a table of migration hops, empty at version 1.
- **`Restore` is a Replace through the scene manager** (`SceneManager::RequestRestore`, `SceneSerializer::DeserializeSnapshot`), applied at the frame boundary; a recording of a run that restored holds `load <tick> replace saves/<slot>.sav` and the next checkpoint, and NOT the slot's bytes, so a replay needs the same slot. A different slot diverges at the checkpoint on or after the load, at most 59 ticks later (the `load` line has no hash: adding one would change the replay format, card S20 open question 5).
- **What a slot does not bring back** (measured, ARCHITECTURE.md 8j has the table): a body's sleep state, a script's `state`, the clock inside the scene and the random streams. A restore alone continues differently from the original from its first hash; with the four put back by hand the 61 hashes are identical. **`SnapshotMode::Runtime`, the step that would bring them back, is not built.**
- **`UserFile::ReadRange` and `WriteOptions::beforeCommit`**, two additions to the file layer, and **`tests/settings_host.cpp`** with two modes more (`slot-write`, `slot-check`) for the steps below.
- **No script ABI change** (no 14.17: 14.16 stays, the context stays 208 bytes), no scene key, component, hash, replay format, shader or CMake option.
- **What the review pass of round 2 changed** (every item is in the "Review and fix pass" of the card's round 2 and in UPGRADING.md): `Write` saves the simulation's pose (not the drawn one) for interpolated entities; a save that does not land puts the generations back (the rotation has a SPARE name, `.bak<N>`, so the oldest save is not written over until the new one is in place); `Write` refuses what `Read` would refuse (over 4,000,000 values), a slot file that is a symlink, and a primary from a newer build; a recovery reads the older generation first, COPIES the damaged file aside and replaces the primary in one rename, and a file over a LIMIT (`TooLarge`) is never moved or cut; `Read` refuses an `Entities` array that is not objects or holds more than a million entries (a hostile slot made the heap corrupt) and moves the snapshot instead of copying it twice (the peak was twice the stated figure); a slot's `Scene` is adopted as the open path only if it is a relative path of the game; `List` keeps the first names in order past 4,096 files, skips a byte-order mark and takes the number of directory entries it may look at as a second argument (default 1,048,576); and what a restore RESETS beside the four facts (the time dial and holds, pending events, the audio ledger, animation events, collision exceptions, the contact tracker's memory) is measured and written down. V15 to V17 are updated for the spare name and the undo, and V21 is new.

**Values that moved on purpose: none.** Every pin of round 1's list above is unchanged, and the cloud's `replay` and corpus runs of this round say so (the card's As built, round 2, has them).

What the cloud ran for round 2, on Linux, GCC 13.3, Release, `SUPERSONIC_WERROR=ON`, as root and (for `test_savegame`) as `nobody`: every case of `test_savegame` (2104 checks in the minimal configuration, 2109 with the plugin, 2122 with a `de_DE.UTF-8` as well, after the review pass and the mutation pass of its fixes; 132 of them exist only where a process can fork; the first closing of round 2 had 1729, 1734 and 1747), including a forked writer killed with `SIGKILL` at each of seven steps of a three-generation rotation, a read-only folder by dropping to `nobody`, and the whole measurement. `settings_host`'s two new modes were run once by hand: four writes, a fifth killed at `commit`, and a check that read generation 4 whole.

**What it could not run, and who can** (the steps are V14 to V21): Windows and MSVC (the rename over a scanner-held slot, `TerminateProcess` in the middle of a rotation, a slot folder with a non-ANSI name, the Windows branch of the floor); the same bytes and the same hash of a slot on every machine's CPU and compiler; what the extra copy per save and the rotation cost on a real disk; a game that adopts slots. **Neither game is on the cloud box**, so nothing here was run against Penumbra (pin `1a05128`) or Magic Portals (pin `1fc77be`).

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| `ctest` on MSVC, Debug and Release | 99 entries pass; `test_hotreload` RUNS for a user who cannot write into the plugin folder; `test_inputmap` Skipped without a comma locale | no platform-conditional code outside `UserFile.cpp`, `ExecutablePath.cpp` and the POSIX legs of `test_userdata` |
| `test_userdata` on MSVC | passes, ending with `NOT CHECKED` lines for the read-only folder, the full disk and the killed writer (all POSIX); a check count BELOW 353 by those legs' share, never below the floor of 120 (the floor on Windows is NOT a measured count: nobody has run this suite on MSVC) | the three legs are `#if`'d out on Windows and say so with `::test::notChecked` |
| The pinned replays | unchanged on MSVC and both laptops' CPUs | nothing the tick reads changed |
| `settings_host` write, then check, on a profile with a plain name | `generation` read back, `source=primary`, the folder holds `settings.json`, `settings.json.bak` after the second write and nothing else | V2 |
| A write while the file is held open for 150 ms | succeeds (the retries cover 420 ms) | V3 |
| A write while it is held for 3 s | fails with a sentence that names `could not replace` and the system's reason; the old file reads whole; no `.tmp-` file is left | V3 |
| A write whose process is ended by `Stop-Process -Force` after `HALF` | `check` reads the PREVIOUS generation from the primary; the folder holds a `.tmp-` file of about half the bytes; the next write succeeds | V4 |
| `apply` of a mode this monitor lists | `Video.FullscreenMode: WxH at N Hz` asked, the monitor visibly changes mode, verdict PASS | V7 |
| `test_savegame` on MSVC (round 2) | 0 failures; the killed-writer and read-only-folder cases say `NOT CHECKED`, so the suite ends Skipped (exit 77) there as `test_userdata` does; the checks it makes are 1972 or more (2104 on Linux minus the 132 that need `fork`, a link or a drive's worth of files), `[S20] checks that exist only where a process can fork ...: 0`, and the `[S20 measured]` table the same as Linux's | V14 |
| A slot write while its file is held open for 150 ms / for the whole write / while its `.bak` is held | succeeds / fails naming `could not replace`, the old slot reads whole AND the folder is exactly `host.sav`, `.bak`, `.bak2` as before (no generation is lost by a save that does not land) / succeeds with a warning that the older generations were not moved up | V15 |
| `Save` then `save` as slot names, a slot file that is a symlink, a folder of 66,000 files | one slot file (and its `.bak`) on NTFS, two files on a case-sensitive folder; the link is refused with a sentence naming it; `list: 4096 entries, truncated=yes`, the first `f00001` and the last `f04096` | V21 |
| A slot write ended by `Stop-Process -Force` at `temp-half`, `rotate-2-3`, `rotate-1-2`, `rotated` or `commit` (and `committed`, `pruned`) | `slot-check` reads the last finished generation (4, or 5 from `committed` on) from the primary, `recovered=no`, with a `.tmp-` leftover before `committed` and the older generations as V16 lists them for that step; the next write succeeds | V16 |
| A slot folder with a non-ANSI name | `slot-write`, `slot-check` and `List` work through it | V17 |
| The slot written with `GENERATION=1 GENERATIONS=1` | 1,314 bytes, md5 `a66cb434b551d5f217c49fa7f0c45a78`, `restored hash=0c4791ef5ea25171` on every machine (the Linux value) | V18 |

## The checklist

Every command is run from the repository root in PowerShell, and in Git Bash where it differs. `$S` is a scratch folder you make and delete; never run these against a folder that holds real saves.

### V1: Build and every suite, MSVC (once), Debug and Release

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Expect zero warnings and 99 passing entries in each configuration. The suites S20 touches and the last line each should print (GCC and Clang agree on all of them; a lower count on MSVC is a finding unless
it is `test_userdata`'s POSIX legs, which print `NOT CHECKED`): `test_json` 572 (630 where the machine has a locale whose decimal point is a comma, which Windows has as `German_Germany.1252`), `test_userdata` 376 (as root on Linux, every POSIX leg run; fewer on Windows, see above), `test_serialize` 1527, `test_prefabtree` 290, `test_assetdatabase` 338,
`test_launchoptions` 6551, `test_savegame` 2122 (with a comma locale and the plugin; 2109 with the plugin only; 2104 and Skipped with neither: GCC 13.3, Release, Linux; 132 of them exist only where a process can fork or a link can be made, so MSVC's are fewer, V14), `test_inputmap` 1893 (Skipped without a comma locale). `test_json` and `test_savegame` now end Skipped (exit 77) on a machine with no comma locale, as `test_inputmap` does: on Windows and on a Mac they are expected to RUN those legs, and a Skipped there is a finding about the locale list. **A Debug run matters here**: MSVC's CRT asserts and the checked STL are on, and the new code indexes strings and walks
directories; an abort is a finding. Run `test_hotreload` as a user who cannot write to the plugin folder, as the earlier handoffs do.

### V2: The user-file layer on a plain Windows folder

```
$S = "$PWD\scratch\s20"; Remove-Item -Recurse -Force $S -ErrorAction SilentlyContinue; New-Item -ItemType Directory -Force $S | Out-Null
$env:SUPERSONIC_SETTINGS_HOST_FILE = "$S\settings.json"
$env:SUPERSONIC_SETTINGS_HOST_MODE = "write"; $env:SUPERSONIC_SETTINGS_HOST_PADDING_KB = "300"; $env:SUPERSONIC_SETTINGS_HOST_WINDOW = "1280x720"
$env:SUPERSONIC_SETTINGS_HOST_GENERATION = "1"; .\build\tests\Release\settings_host.exe
$env:SUPERSONIC_SETTINGS_HOST_GENERATION = "2"; .\build\tests\Release\settings_host.exe
$env:SUPERSONIC_SETTINGS_HOST_MODE = "check"; .\build\tests\Release\settings_host.exe
```

Expect two `wrote generation N`, then `load: ok=yes source=primary`, `a document was read, generation 2`, and a folder listing of `settings.json` and `settings.json.bak` (both about 307,000 bytes) and nothing else. If a
`settings.json.tmp-...` is left, the rename failed silently or the temp was not removed: a finding. Run it twice in Debug and in Release: `fopen("wbx")` is the MSVC-specific line.

### V3: Rename over a file somebody holds open (the virus scanner)

```
$env:SUPERSONIC_SETTINGS_HOST_MODE = "write"; $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "3"
$hold = [System.IO.File]::Open($env:SUPERSONIC_SETTINGS_HOST_FILE, 'Open', 'Read', 'Read')   # others may read it; nobody may delete or replace it
$p = Start-Process .\build\tests\Release\settings_host.exe -NoNewWindow -PassThru -RedirectStandardOutput "$S\v3a.txt"
Start-Sleep -Milliseconds 150; $hold.Close(); $p.WaitForExit(); Get-Content "$S\v3a.txt"; $p.ExitCode      # the short hold
$env:SUPERSONIC_SETTINGS_HOST_GENERATION = "4"
$hold = [System.IO.File]::Open($env:SUPERSONIC_SETTINGS_HOST_FILE, 'Open', 'Read', 'Read')
$p = Start-Process .\build\tests\Release\settings_host.exe -NoNewWindow -PassThru -RedirectStandardOutput "$S\v3b.txt"
$p.WaitForExit(); $hold.Close(); Get-Content "$S\v3b.txt"; $p.ExitCode                                  # held for the whole write
$env:SUPERSONIC_SETTINGS_HOST_MODE = "check"; .\build\tests\Release\settings_host.exe
```

Expect the short hold to end with `wrote generation 3` and exit 0 (the file was released inside the six retries). Expect the long hold to print `write failed: could not replace ...` with the system's reason, exit 1, and
`check` to read generation 3 whole from the primary, with no `.tmp-` file in the listing. **If the long hold SUCCEEDS**, `fs::rename` replaced a file that was open without delete sharing: Windows 10 and later
do that with POSIX rename semantics when the target was opened with `FILE_SHARE_DELETE`; write down which Windows build this is and say so, it is not a failure. If the SHORT hold fails, 420 ms is too short for this
machine's scanner: write down what held the file and how long (`handle.exe`, Resource Monitor) and the layer's retry count is the thing to change.

### V4: A process ended by TerminateProcess in the middle of a write

```
$env:SUPERSONIC_SETTINGS_HOST_MODE = "write"; $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "5"; $env:SUPERSONIC_SETTINGS_HOST_STALL_MS = "60000"
$p = Start-Process .\build\tests\Release\settings_host.exe -NoNewWindow -PassThru -RedirectStandardOutput "$S\v4.txt"
while (-not (Select-String -Path "$S\v4.txt" -Pattern 'HALF' -Quiet -ErrorAction SilentlyContinue)) { Start-Sleep -Milliseconds 100 }
Stop-Process -Id $p.Id -Force; Start-Sleep -Milliseconds 300
Remove-Item Env:SUPERSONIC_SETTINGS_HOST_STALL_MS
$env:SUPERSONIC_SETTINGS_HOST_MODE = "check"; .\build\tests\Release\settings_host.exe
$env:SUPERSONIC_SETTINGS_HOST_MODE = "write"; $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "6"; .\build\tests\Release\settings_host.exe
```

Expect `check` to say `generation 3` (the last write that finished), `source=primary`, and a folder that holds a `settings.json.tmp-<12 hex digits>` of about half the bytes (about 153,000). Expect the next write to
succeed (`wrote generation 6`) and the temp to STAY (it is younger than a day; the layer removes a file's own stale temps after a good write once they are older than that, and nothing reads one). If `check` reads
a half file, or generation 5, the rename is not atomic on this file system: stop and report the file system (`fsutil fsinfo volumeinfo`).

### V5: A profile folder that is not ANSI, and a path past 260 characters

```
$env:APPDATA = "$PWD\scratch\Žarko Ćirić"; New-Item -ItemType Directory -Force $env:APPDATA | Out-Null
Remove-Item Env:SUPERSONIC_SETTINGS_HOST_FILE
$env:SUPERSONIC_SETTINGS_HOST_MODE = "write"; $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "1"; .\build\tests\Release\settings_host.exe
Get-ChildItem -Recurse "$PWD\scratch\Žarko Ćirić" | Select-Object FullName
$long = "$PWD\scratch\" + ((("d" * 90) + "\") * 3) + "settings.json"; $long.Length
$env:SUPERSONIC_SETTINGS_HOST_FILE = $long; .\build\tests\Release\settings_host.exe
```

Expect the first write to land in `scratch\Žarko Ćirić\SettingsHost\settings.json`, with the real characters in the listing and no `Zarko` or `?` folder beside it. Expect the long path to fail
with a sentence that names a step and the system's reason and leaves nothing half written (the engine asks for no long path support, so `LongPathsEnabled` alone does not change it); write down the sentence and whether it is set. A crash, or a file under another
name, is a finding. (`--user-data` with the same folder is NOT part of this step: it is read narrow, see the table above.)

### V6: Two writers at once on MSVC

```
$env:SUPERSONIC_SETTINGS_HOST_FILE = "$S\settings.json"; $env:SUPERSONIC_SETTINGS_HOST_MODE = "write"; $env:SUPERSONIC_SETTINGS_HOST_PADDING_KB = "300"
$procs = foreach ($g in 7, 8) {
    $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "$g"     # the child inherits the value it is started with
    Start-Process powershell -NoNewWindow -PassThru -ArgumentList '-NoProfile', '-Command', '1..100 | ForEach-Object { & .\build\tests\Release\settings_host.exe | Out-Null }'
}
$procs | Wait-Process
$env:SUPERSONIC_SETTINGS_HOST_MODE = "check"; .\build\tests\Release\settings_host.exe
```

A hundred writes each from two processes at the same file, then `check`: expect a whole document (generation 7 or 8, whichever renamed last), `source=primary`, and a folder that holds `settings.json` and `settings.json.bak`
and nothing else (a writer that lost a race to the other still finishes its own write: each has its own temp). A `.tmp-` file left behind, or `source=backup`, is a finding. The unique temp is what this is for: a shared
`<name>.tmp` truncated the other writer's. (A write that fails because the other process held the target at the instant of its rename is allowed to say so; the retries make it rare, and a count is worth writing down.)

### V7: The settings smoke, on EACH laptop (their monitors differ)

```
$S = "$PWD\scratch\s20-smoke"; New-Item -ItemType Directory -Force $S | Out-Null
$env:SUPERSONIC_SETTINGS_HOST_FILE = "$S\settings.json"; $env:SUPERSONIC_SETTINGS_HOST_MODE = "apply"
.\build\tests\Release\settings_host.exe --window 1280x720 --frames 60 --fixed-step --scene assets/scenes/MainScene.scene      # 1: no file yet, so it lists this monitor's modes
```

Write down every `offered mode:` line and the `desktop mode:` line. Pick a mode in the list that is NOT the desktop's, then:

```
$env:SUPERSONIC_SETTINGS_HOST_MODE = "write"; $env:SUPERSONIC_SETTINGS_HOST_FULLSCREEN = "2560x1440@144"      # a mode from the list
.\build\tests\Release\settings_host.exe
$env:SUPERSONIC_SETTINGS_HOST_MODE = "apply"
.\build\tests\Release\settings_host.exe --window 1280x720 --frames 120 --fixed-step --scene assets/scenes/MainScene.scene   # 2: the saved mode
$env:SUPERSONIC_SETTINGS_HOST_MODE = "write"; $env:SUPERSONIC_SETTINGS_HOST_FULLSCREEN = "1234x777@61"             # a mode no monitor lists
.\build\tests\Release\settings_host.exe
$env:SUPERSONIC_SETTINGS_HOST_MODE = "apply"
.\build\tests\Release\settings_host.exe --window 1280x720 --frames 60 --fixed-step --scene assets/scenes/MainScene.scene    # 3: the mode this monitor lacks
$env:SUPERSONIC_SETTINGS_HOST_MODE = "write"; $env:SUPERSONIC_SETTINGS_HOST_FULLSCREEN = "off"; $env:SUPERSONIC_SETTINGS_HOST_WINDOW = "1000x600"
.\build\tests\Release\settings_host.exe
$env:SUPERSONIC_SETTINGS_HOST_MODE = "apply"
.\build\tests\Release\settings_host.exe --window 1280x720 --frames 60 --fixed-step --scene assets/scenes/MainScene.scene    # 4: back to a window
```

Expect, with your eyes on the monitor: run 2 switches the monitor to that mode (the picture changes size, the monitor may blank for a second), prints `apply asked   Video.FullscreenMode: 2560x1440 at 144 Hz`, and ends
`window at frame 8: fullscreen 2560x1440` and `apply verdict: PASS`; the desktop returns to its own mode when the run ends. Run 3 prints `Video.FullscreenMode: 1234x777 is not offered by this monitor; covering it at
its current mode` and a verdict PASS with the window fullscreen at the desktop's size, and NO `WARN` line from the window about an unlisted mode. Run 4 ends `windowed 1000x600`. **What this does not check**: that the
monitor really runs at the refresh rate asked (the window does not report it back); read it off the monitor's own menu or the driver's panel and write it down. A DPI scale that is not 100 percent may make a windowed size
read back different from the one asked (`MISMATCH`): write down the scale and the two numbers.

### V8: macOS (only if a Mac is to hand)

```
cmake -B build -DSUPERSONIC_WERROR=ON -DCMAKE_BUILD_TYPE=Release && cmake --build build --target settings_host test_userdata test_savegame && ctest --test-dir build -R "test_userdata|test_savegame" --output-on-failure
```

Expect both to build with no warning and pass; `F_FULLFSYNC` is the line this is for (`syncStream` in `src/platform/UserFile.cpp`). Then V2 and V4 in a shell (`kill -9` for V4). Write down the volume's file system (`diskutil info /`).

### V9: The games against this engine (an agent with those checkouts)

Neither game uses `PlayerSettings`, `UserFile` or `--user-data`. Both call `UserDataDirectory` (unchanged) and write through `AtomicFile` (temp name changed to `<file>.tmp-<token>`). Build each against this engine,
run its own suites, and say which moved and why: a game suite that names `<file>.tmp` as a leftover to look for is the one that can (the engine's own eight did, and were turned into directory listings). Expect none.

### V10: The tick did not move (MSVC Release, and both laptops' CPUs)

```
pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
bash tools/check.sh replay        # Git Bash or Linux; all eleven pins, with their corrupted-checkpoint controls
```

Expect the checkpoints unchanged and every corrupted-checkpoint control caught at its tick. S20 touches nothing the tick reads, so a moved pin on one machine only is the most important finding there is.

### V11: The comma-locale legs (the PC, and a Mac if there is one)

```
ctest --test-dir build -C Release -R "test_json|test_savegame|test_inputmap" --output-on-failure -V
```

Expect all three to RUN their comma-locale legs (the PC's `German_Germany.1252` or `German`, a Mac's `de_DE`): `test_json` 627 checks and exit 0, `test_savegame` 1747 checks at round 2 (1145 at round 1) and exit 0 with the plugin beside it, `test_inputmap` its full count and exit 0, and no `NOT CHECKED` line that
names a locale. A suite that ends Skipped here means the locale list of the test (`de_DE.UTF-8`, `de_DE`, `German_Germany.1252`, `German`, `fr_FR.UTF-8`) found nothing on this machine: write down which locales are installed (`Get-WinSystemLocale`, `locale -a`) and the suite is not checked here, which is a
finding about the machine and not a pass. A failure inside a leg is a finding: it is the reader, the writer or the printf route reading a decimal comma.

### V12: A file held without read sharing (the second half of what a scanner does)

```
$env:SUPERSONIC_SETTINGS_HOST_FILE = "$S\settings.json"; $env:SUPERSONIC_SETTINGS_HOST_MODE = "write"; $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "1"; .\build\tests\Release\settings_host.exe
$env:SUPERSONIC_SETTINGS_HOST_GENERATION = "2"; .\build\tests\Release\settings_host.exe
$env:SUPERSONIC_SETTINGS_HOST_MODE = "check"
$hold = [System.IO.File]::Open($env:SUPERSONIC_SETTINGS_HOST_FILE, 'Open', 'Read', 'None')      # nobody may open it, not even to read
$p = Start-Process .\build\tests\Release\settings_host.exe -NoNewWindow -PassThru -RedirectStandardOutput "$S\v12a.txt"
Start-Sleep -Milliseconds 40; $hold.Close(); $p.WaitForExit(); Get-Content "$S\v12a.txt"            # released inside the four attempts
$hold = [System.IO.File]::Open($env:SUPERSONIC_SETTINGS_HOST_FILE, 'Open', 'Read', 'None')
.\build\tests\Release\settings_host.exe; $hold.Close(); Get-ChildItem $S                          # held for the whole read
```

Expect the short hold to end `check: a document was read, generation 2` from `source=primary` (the read waited), and the long hold to read the BACKUP (`source=backup`, generation 1: the primary could not be read, so the backup answered) with the primary still `settings.json` in the listing and
NO `settings.json.bad-1`: an unreadable file is the machine's, and the layer does not move it aside as it does a damaged one. (A process takes tens of milliseconds to reach its first read, so a short hold can be over before the read starts: a pass of the short hold alone proves little, and the long hold is the one that cannot pass by luck.) If the short hold fails, 75 ms is too short for this machine's scanner, or `_wfopen` does not map a sharing violation to `EACCES` here: write down the `errno` the sentence names. If the long
hold produces a `.bad-1`, that is the defect the review's mutant M10 stands for, on Windows.

### V13: What the two `fsync`s cost on the owner's disks

No tool for it is committed. With a throwaway program (not committed) call `UserFile::WriteAtomic` 1,000 times on a 4 KB document into a folder on each drive that matters (the NVMe system drive, the laptops' drives, a network or synced folder if a game would save there), once with `WriteOptions::sync = true` and once with it false,
and write down the milliseconds per write for each, with the drive's model. The cloud's one number (0.33 against 0.01 ms on a VM's `/tmp`) says nothing about a spinning disk or a synced folder. A game saving on every checkpoint, not on every frame, can afford a few milliseconds; a number past 20 ms for a small file is worth saying.

### V14: Round 2's suite on MSVC, Debug and Release, and its floor (the PC)

```
cmake --build build --config Release --target test_savegame settings_host GameScripts
ctest --test-dir build -C Release -R test_savegame --output-on-failure -V
cmake --build build --config Debug --target test_savegame
ctest --test-dir build -C Debug -R test_savegame --output-on-failure -V
```

Expect `0 failures` in both, and the suite to END Skipped (exit 77, reported as Skipped by ctest) on Windows even with the plugin and a comma locale present, because the killed-writer case and the read-only-folder case
say `NOT CHECKED` there (they need `fork` and POSIX permission bits; V15 and V16 are their Windows form). The line `[S20] checks that exist only where a process can fork or drop its privileges: 0` must say 0. The count must be
at least 1972 (the Linux minimal configuration's 2104 minus the 132 that are POSIX-only: a DERIVED number, never measured on Windows), with the plugin 5 more and with a German locale 13 more. **Write down the real count
and put it in the Windows branch of `kMinChecks` at the foot of `tests/test_savegame.cpp`** (and the comment above it). Read the `[S20 measured]` lines: they must be the Linux table, row for row (`restore only` 0 and 61; each of
the single facets 0 and 61; `+ all four` -1 and 0). **A different row is a finding about floating point and not a number to adjust**: write down the row, the compiler flags (`/fp:precise` or `/fp:fast`) and which hash first differed; the measurement says the
hidden state is these four facts, and another machine disagreeing would say there is a fifth. A failure in a rotation, recovery or List case is a finding in `SaveGame.cpp`: the first failing line names the case. One case makes a FOLDER stand where a file belongs, which a rename over it cannot replace (the review's mutation pass asked for it): the last leg of `testASaveThatFailsToCommitLosesNoGeneration` makes one at the first generation's name between the rotation and the copy of the old slot; if it fails on MSVC, its checks say which part of the undo differed, and that is a finding about what `MoveFileExW` does over a directory (Linux: the copy fails with a warning, the save lands, the oldest generation stays at its own name, nothing is left at the spare name).

### V15: A slot's rename over a file somebody holds open (the virus scanner), and a held `.bak`

```
$S = "$env:TEMP\s20r2"; Remove-Item -Recurse -Force $S -ErrorAction SilentlyContinue; New-Item -ItemType Directory $S | Out-Null
$env:SUPERSONIC_SETTINGS_HOST_SLOT_FOLDER = "$S\saves"; $env:SUPERSONIC_SETTINGS_HOST_MODE = "slot-write"
1..3 | ForEach-Object { $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "$_"; .\build\tests\Release\settings_host.exe }
# (a) the slot held for 150 ms, others may read it
$env:SUPERSONIC_SETTINGS_HOST_GENERATION = "4"
$hold = [System.IO.File]::Open("$S\saves\host.sav", 'Open', 'Read', 'Read')
$p = Start-Process .\build\tests\Release\settings_host.exe -NoNewWindow -PassThru -RedirectStandardOutput "$S\v15a.txt"
Start-Sleep -Milliseconds 150; $hold.Close(); $p.WaitForExit(); Get-Content "$S\v15a.txt"; $p.ExitCode
# (b) held for the whole write
$env:SUPERSONIC_SETTINGS_HOST_GENERATION = "5"
$hold = [System.IO.File]::Open("$S\saves\host.sav", 'Open', 'Read', 'Read')
$p = Start-Process .\build\tests\Release\settings_host.exe -NoNewWindow -PassThru -RedirectStandardOutput "$S\v15b.txt"
$p.WaitForExit(); $hold.Close(); Get-Content "$S\v15b.txt"; $p.ExitCode
$env:SUPERSONIC_SETTINGS_HOST_MODE = "slot-check"; .\build\tests\Release\settings_host.exe
# (c) the .bak held, so the rotation cannot move it up
$env:SUPERSONIC_SETTINGS_HOST_MODE = "slot-write"; $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "6"
$hold = [System.IO.File]::Open("$S\saves\host.sav.bak", 'Open', 'Read', 'Read')
$p = Start-Process .\build\tests\Release\settings_host.exe -NoNewWindow -PassThru -RedirectStandardOutput "$S\v15c.txt"
$p.WaitForExit(); $hold.Close(); Get-Content "$S\v15c.txt"; $p.ExitCode
$env:SUPERSONIC_SETTINGS_HOST_MODE = "slot-check"; .\build\tests\Release\settings_host.exe
```

Expect (a) `wrote slot generation 4 ... rotated yes` and exit 0 (the renames retry six times over 420 ms on Windows). Expect (b) `slot write failed: ...` with the system's reason, exit 1, and the check after it to read `generation-global=4` from the primary
with no `.tmp-` file in the folder, `list: host readable=yes name='Host slot 4' older=2`, and the folder holding exactly `host.sav`, `host.sav.bak` and `host.sav.bak2` and NO `host.sav.bak3`: **read all three generations** (`Get-ChildItem $S\saves`, and `slot-check` with `SUPERSONIC_SETTINGS_HOST_GENERATION` unset): the save that did not land must have put the shifted generations back. A `.bak3` or a missing `.bak2` here is the undo not running, a finding in `SaveGame.cpp`'s `putTheShiftsBack`. Expect (c) exit 0 with a `slot write warning: the older generations of ... could not be moved up (...); the new save was written without a backup`, and the check to read `generation-global=6`. **If (b) SUCCEEDS**,
`fs::rename` replaced a file that was open without delete sharing (POSIX rename semantics on a recent Windows 10 or 11 when the other handle has `FILE_SHARE_DELETE`): write down the Windows build; it is not a failure. If (a) fails, 420 ms is too
short for this machine's scanner: write down what held the file and for how long and the retry count in `renameReplace` (`SaveGame.cpp`) is the thing to change. If (c) fails the save instead of warning, the rotation's failure is not being turned into "no backup".
Git Bash: the same with `exec 3< file`-style holds does not hold a Windows share mode; use the PowerShell form.

### V16: A writer ended by `TerminateProcess` at each step of a rotation

```
$S = "$env:TEMP\s20r2"; $env:SUPERSONIC_SETTINGS_HOST_SLOT_FOLDER = "$S\saves"
foreach ($step in 'temp-half','rotate-2-3','rotate-1-2','rotated','commit','committed','pruned') {
  Remove-Item -Recurse -Force "$S\saves" -ErrorAction SilentlyContinue
  $env:SUPERSONIC_SETTINGS_HOST_MODE = "slot-write"; Remove-Item Env:SUPERSONIC_SETTINGS_HOST_STALL_STEP -ErrorAction SilentlyContinue
  1..4 | ForEach-Object { $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "$_"; .\build\tests\Release\settings_host.exe | Out-Null }
  $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "5"; $env:SUPERSONIC_SETTINGS_HOST_STALL_STEP = $step; $env:SUPERSONIC_SETTINGS_HOST_STALL_MS = "60000"
  $p = Start-Process .\build\tests\Release\settings_host.exe -NoNewWindow -PassThru -RedirectStandardOutput "$S\v16-$step.txt"
  while (-not (Select-String -Path "$S\v16-$step.txt" -Pattern 'STEP' -Quiet -ErrorAction SilentlyContinue)) { Start-Sleep -Milliseconds 100 }
  Stop-Process -Id $p.Id -Force; Start-Sleep -Milliseconds 300
  Remove-Item Env:SUPERSONIC_SETTINGS_HOST_STALL_STEP; Remove-Item Env:SUPERSONIC_SETTINGS_HOST_STALL_MS
  "== killed at $step"; $env:SUPERSONIC_SETTINGS_HOST_MODE = "slot-check"; .\build\tests\Release\settings_host.exe
  $env:SUPERSONIC_SETTINGS_HOST_MODE = "slot-write"; $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "6"; .\build\tests\Release\settings_host.exe
}
```

Git Bash form of the loop body: start the host with `&`, wait for `STEP` in its output file, `kill -9 $!` (which is `TerminateProcess` under MSYS), and run the same checks. The step's name is given BEFORE the step is done. Expect, for every step before `committed`: `read: Ok generation=0 recovered=no generation-global=4` (the kill is before
the rename over the primary, so the slot is the last write that finished), `list: host readable=yes`, one `host.sav.tmp-<12 hex digits>` left over (`committed` and `pruned` have none), and the next write succeeding (`wrote slot generation 6`, three files of the slot). What else the folder holds is the rotation's own order (every older generation moves up one name, the oldest onto the spare `.bak3`; then the primary is copied to `.bak`; then the new file replaces the primary; then the spare is dropped). The cloud's run on Linux (GCC 13.3, `/home/user/w4-evidence/S20/handoff/v16-steps.log`), after four writes with the default three generations, killed at:

| Step (killed before it) | The folder holds (every file whole, 1,314 bytes) | `read` |
|---|---|---|
| `temp-half` | primary (4), `.bak` (3), `.bak2` (2), a temp of 657 bytes | generation 4 |
| `rotate-2-3` | primary (4), `.bak` (3), `.bak2` (2), a full temp | generation 4 |
| `rotate-1-2` | primary (4), `.bak` (3), `.bak3` (2: the oldest, moved up), a full temp | generation 4 |
| `rotated` | primary (4), `.bak2` (3), `.bak3` (2) and NO `.bak` (it has just been moved up and the new one is not made yet), a full temp | generation 4 |
| `commit` | primary (4), `.bak` (4, the copy), `.bak2` (3), `.bak3` (2), a full temp | generation 4 |
| `committed` | primary (5), `.bak` (4), `.bak2` (3), `.bak3` (2: the spare, dropped by the next save) | generation 5 |
| `pruned` | primary (5), `.bak` (4), `.bak2` (3) | generation 5 |

**If `read` says Damaged or Missing, or the primary is half a file**, the rename is not atomic on this file system (`fsutil fsinfo volumeinfo`) or the rotation lost the slot: stop and report which step. **What this does and does not show:** a process ended at a step. A power cut between two renames (a file system that makes the second visible without the first) is argued from the order and has not been run on any machine: nobody can make one here.

### V17: A slot folder with a name that is not ANSI

```
$S = "$env:TEMP\s20r2"; $odd = "$S\Zo$([char]0x00EB) $([char]0x00DC)nal $([char]0x65E5)\saves"
$env:SUPERSONIC_SETTINGS_HOST_SLOT_FOLDER = $odd; $env:SUPERSONIC_SETTINGS_HOST_MODE = "slot-write"
1..3 | ForEach-Object { $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "$_"; .\build\tests\Release\settings_host.exe }
$env:SUPERSONIC_SETTINGS_HOST_MODE = "slot-check"; .\build\tests\Release\settings_host.exe
```

Expect three writes and a check that lists `host readable=yes older=2`, reads generation 3 and shows the three files. The folder's name is passed as a path (the code reads it wide), the SLOT's name is cleaned to ASCII (`CleanSlotName`), so a non-ANSI slot NAME becomes underscores by design, and a game that wants one shows its own `Slot.Name` (any UTF-8, up to 128 bytes).
`UserDataDirectory` itself reads `%APPDATA%` wide, so a profile with a non-ANSI name is V5's. A failure here (the write succeeds and `List` or `Read` cannot find the file, or the reverse) is `UserFile::ReadRange` or `ReadWhole` opening a narrow path: write down the name and the error text.

### V18: The same bytes and the same hash on every machine

```
$S = "$env:TEMP\s20r2"; Remove-Item -Recurse -Force "$S\one" -ErrorAction SilentlyContinue
$env:SUPERSONIC_SETTINGS_HOST_SLOT_FOLDER = "$S\one"; $env:SUPERSONIC_SETTINGS_HOST_MODE = "slot-write"; $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "1"; $env:SUPERSONIC_SETTINGS_HOST_GENERATIONS = "1"
.\build\tests\Release\settings_host.exe
(Get-Item "$S\one\host.sav").Length; (Get-FileHash -Algorithm MD5 "$S\one\host.sav").Hash
$env:SUPERSONIC_SETTINGS_HOST_MODE = "slot-check"; .\build\tests\Release\settings_host.exe
```

Run it on the PC and on each laptop (and in Debug and Release). Expect `1314` bytes, MD5 `a66cb434b551d5f217c49fa7f0c45a78` and `restored hash=0c4791ef5ea25171`: the values the cloud measured on Linux (GCC 13.3), and a slot carries no machine, clock or path. The file is the writer's text, so a Windows
build that wrote CRLF or another float text would change the length and the MD5 (the temp is opened `wb`, and `Json::Writer` prints the shortest text that reads back, with a point); the hash is what a registry makes of the same bytes. **If the MD5 differs and the hash does not**, the text differs and the world is
the same: diff the two files and report the first differing line (it is a float's text or a line ending). **If the hash differs**, `StateHash` or the codec reads the same bytes into another world on this machine: that is a determinism finding of the first order, so keep the file and report it with the compiler, CPU and flags.
Copy the file the PC wrote to a laptop and run `slot-check` there with `SUPERSONIC_SETTINGS_HOST_SLOT_FOLDER` pointing at it: the same hash from the PC's bytes is the claim that a slot moves between machines.

### V19: What the rotation and the extra copy cost on the owner's disks

No tool for it is committed. With a throwaway program (not committed) call `SaveGame::Write` 200 times on a world whose snapshot is about 2 MB (a few thousand entities), into a folder on each drive that matters (the NVMe system drive, the laptops' drives, a synced or network
folder if a game would save there), with `generations = 1` and `generations = 3` and with `sync = true` and `false`, and write down the milliseconds per save for each, with the drive's model. A save writes the new file, copies the old primary to `.bak` (one more full write of the file through its own temp),
renames each older generation once and syncs the file and the folder: so a save costs about two writes of the slot's size where V13's settings file cost one, and the cloud measured NOTHING for it. A game saving at a checkpoint can afford tens of milliseconds; a number past 100 ms for 2 MB is worth saying, and the answer
for such a game is `generations = 1` or a smaller snapshot, not a change here.

### V20: A real game's restore, recorded and replayed (an agent with the games' checkouts)

Neither game is on the cloud box and neither uses slots, so this is the first run of `SaveGame` inside a game. If a game adopts them: write a slot from a layer's `OnFixedUpdate` with the game's own `PlayTime` and `SavedAt`, restore it with `SaveGame::Restore(registry, folder, "<slot>")`
at a menu action, record a run that does so (`--record`), and replay it with `--replay` and `--user-data` pointing at a folder that holds THE SAME slot: expect `Replay reproduced N of N`, and in the recording one `load <tick> replace saves/<slot>.sav` line. Replay it against a folder whose slot differs: expect `Replay diverged` at the checkpoint on or after the load.
A game whose recording holds a restore but ships no slot fails its replay by design: keep the slot with the recording. Record which engine pin the game was on and what its own suites said; a game's test that read `SceneManager::HasPending()` is unchanged (a queued restore is pending, as a queued load is).

### V21: Names that differ only in case, a link where a slot should be, and a folder of 66,000 files (the PC; the second needs a privilege)

```
$S = "$env:TEMP\s20v21"; Remove-Item -Recurse -Force $S -ErrorAction SilentlyContinue; New-Item -ItemType Directory $S | Out-Null
$env:SUPERSONIC_SETTINGS_HOST_SLOT_FOLDER = "$S\saves"; $env:SUPERSONIC_SETTINGS_HOST_MODE = "slot-write"
# (a) two names that differ only in case
$env:SUPERSONIC_SETTINGS_HOST_SLOT_NAME = "Save"; $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "1"; .\build\tests\Release\settings_host.exe
$env:SUPERSONIC_SETTINGS_HOST_SLOT_NAME = "save"; $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "2"; .\build\tests\Release\settings_host.exe
Get-ChildItem "$S\saves" | Select-Object Name, Length
# (b) a slot file that is a symbolic link (needs Developer Mode or an elevated prompt)
Remove-Item Env:SUPERSONIC_SETTINGS_HOST_SLOT_NAME; $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "1"; $env:SUPERSONIC_SETTINGS_HOST_SLOT_FOLDER = "$S\linked"
.\build\tests\Release\settings_host.exe; Move-Item "$S\linked\host.sav" "$S\real.sav"; New-Item -ItemType SymbolicLink -Path "$S\linked\host.sav" -Target "$S\real.sav" | Out-Null
$env:SUPERSONIC_SETTINGS_HOST_GENERATION = "2"; .\build\tests\Release\settings_host.exe; $LASTEXITCODE
# (c) a folder of 66,000 files
New-Item -ItemType Directory "$S\big" | Out-Null; 1..66000 | ForEach-Object { [IO.File]::WriteAllText("$S\big\f$($_.ToString('00000')).sav", 'x') }
$env:SUPERSONIC_SETTINGS_HOST_MODE = "slot-check"; $env:SUPERSONIC_SETTINGS_HOST_SLOT_FOLDER = "$S\big"
$out = .\build\tests\Release\settings_host.exe; ($out | Select-String 'list: 4096 entries').Line; ($out | Select-String 'list: f').Count; ($out | Select-String 'list: f' | Select-Object -First 1).Line; ($out | Select-String 'list: f' | Select-Object -Last 1).Line
# (d) a slot path past 260 characters: a folder whose name is 230 characters, then the write
$long = "$S\" + ('d' * 230); $env:SUPERSONIC_SETTINGS_HOST_MODE = "slot-write"; $env:SUPERSONIC_SETTINGS_HOST_SLOT_FOLDER = "$long\saves"; $env:SUPERSONIC_SETTINGS_HOST_GENERATION = "1"
.\build\tests\Release\settings_host.exe; $LASTEXITCODE
```

Git Bash: the same with `export`, `ln -s` (which MSYS makes a copy of unless `MSYS=winsymlinks:nativestrict`; use the PowerShell form for (b)) and `for i in $(seq -f %05g 1 66000); do printf x > "$S/big/f$i.sav"; done`. What Linux (GCC 13.3, Release) gave: (a) two files, `Save.sav` and `save.sav`, one write each, 1 file of the slot; (b) `slot write failed: the slot ...host.sav is a symbolic link, which a save does not write through ...; it was not written`, exit 1, the link still a link, `real.sav` untouched; (c) `list: 4096 entries, truncated=yes`, 4,096 `list: f...` lines, the first `f00001`, the last `f04096`, in about a second.
Expect on Windows: (a) the SECOND write rotates over the FIRST (`wrote slot generation 2 ... (2 file(s) of the slot, rotated yes)`) and the folder holds one slot file (write down whether it is named `Save.sav` or `save.sav`) with its `.bak`: two names, one slot, which is why a game's menu names its slots with names that are clean in both readings and `CleanSlotName` keeps case; (b) the same refusal as Linux, with the link intact (a symbolic link is rare on Windows and a game rarely meets one: this is the check that the refusal reads it there, `fs::symlink_status` on a link made by `mklink` or `New-Item`); a directory JUNCTION is not a symlink to `std::filesystem` on every MSVC, and one where the slot FOLDER is a junction should work (write down what happens); (c) the same four lines as Linux, and the time it takes (a folder of 66,000 entries lists slowly on a spinning disk and on a network share: write the seconds down; the cap on entries looked at is 1,048,576); (d) either a write that succeeds (long paths enabled in the manifest and the registry) or `slot write failed: ...` with the system's reason, exit 1 and the folder not made half way, and no `.tmp-` file: write down which, with the Windows build and `LongPathsEnabled`. **If (a) shows two files on NTFS**, the folder is case-sensitive (`fsutil file queryCaseSensitiveInfo`): not a finding.

## Outcome

(empty: append the results of V1 to V21 here, on a branch, with each machine's versions.)

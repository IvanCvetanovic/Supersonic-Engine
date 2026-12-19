# Local verification handoff: user files and player settings (S20, steps 1 to 3), 19 December 2026

**Read this first if you are the agent asked to verify S20 on the owner's PC and laptops.**
It says what S20 changed, what the cloud session has and has not checked, what it could not test at all, and what to run, in order, with the result each step should give written down
*before* the run. It is a document of the same kind as the others in this directory ([2026-12-13-s14-local-handoff.md](2026-12-13-s14-local-handoff.md),
[2026-12-12-s13-local-handoff.md](2026-12-12-s13-local-handoff.md), [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) and the ones they list). Their Rules and recipes apply
here unchanged and are not repeated: a failing check is a finding and never a number to re-pin; run each executable once (Smart App Control); absolute paths for anything you keep; record each
machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S20](2026-11-27-plan/cards/S20.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 4 lane C, on branch `wave4/c`, on top of `9be84c5`. **Steps 1 to 3 only.** Steps 4 to 6 (the save
envelope and slots, the checkpoint contract, the close-out of slots) are planned for round 2, on the merged tree after S19, and nothing of them exists: this file does not cover them.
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
| `test_savegame` | 1136 checks after the review pass (1012 at the first closing; 1145 where a comma locale exists), 21 cases: the tolerance table (60 rows), round trip and byte-stable second save, unknown keys kept, versions, recovery, `Apply` against stand-ins and a headless `AudioEngine`, the manifest, the controls, and the two-folder determinism and replay cases with their control, then (review pass) a run that reads an action inside a tick, one that reads the UI scale, the window's shape against a camera rig, and the frame cadence against a parented world |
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
it is `test_userdata`'s POSIX legs, which print `NOT CHECKED`): `test_json` 569 (627 where the machine has a locale whose decimal point is a comma, which Windows has as `German_Germany.1252`), `test_userdata` 353 (fewer on Windows, see above), `test_serialize` 1460, `test_prefabtree` 290, `test_assetdatabase` 338,
`test_launchoptions` 6551, `test_savegame` 1136 (1145 with a comma locale; 1131 and Skipped with no GameScripts beside it), `test_inputmap` 1893 (Skipped without a comma locale). `test_json` and `test_savegame` now end Skipped (exit 77) on a machine with no comma locale, as `test_inputmap` does: on Windows and on a Mac they are expected to RUN those legs, and a Skipped there is a finding about the locale list. **A Debug run matters here**: MSVC's CRT asserts and the checked STL are on, and the new code indexes strings and walks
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

Expect the first write to land in `scratch\Žarko Ćirić\SettingsHost\settings.json`, with the real characters in the listing and no `Zarko` or `?` folder beside it. Expect the long path either to succeed (long paths are
enabled on this machine) or to fail with a sentence that names a step and the system's reason and leaves nothing half written; write down which, and whether `LongPathsEnabled` is set. A crash, or a file under another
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

Expect all three to RUN their comma-locale legs (the PC's `German_Germany.1252` or `German`, a Mac's `de_DE`): `test_json` 627 checks and exit 0, `test_savegame` 1145 checks and exit 0 with the plugin beside it, `test_inputmap` its full count and exit 0, and no `NOT CHECKED` line that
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

## Outcome

(empty: append the results of V1 to V13 here, on a branch, with each machine's versions.)

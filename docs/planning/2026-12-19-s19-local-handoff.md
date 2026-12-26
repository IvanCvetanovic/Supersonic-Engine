# Local verification handoff: scene switching with persistent state (S19, steps 1 to 6), 19 December 2026

**Read this first if you are the agent asked to verify S19 on the owner's PC and laptops.**
It says what S19 changed, what the cloud session has and has not checked, what it could not implement or test at all, and what to run, in order, with the result each step should give
written down *before* the run. It is a document of the same kind as the others in this directory ([2026-12-18-s27-local-handoff.md](2026-12-18-s27-local-handoff.md),
[2026-12-13-s14-local-handoff.md](2026-12-13-s14-local-handoff.md), [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) and the ones they list). Their Rules and recipes apply here unchanged and are
not repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you can find; run each executable once (Smart App Control); absolute paths for
screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S19](2026-11-27-plan/cards/S19.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 4 lane A, on branch `wave4/a`, on top of `9be84c5` (the Wave 3 integration tip). **The code to verify** is the tip of that
branch at which this file exists. **Nobody has looked at any of it on a real GPU, used its Inspector checkbox with a mouse, built it with MSVC, or run it in a game: the cloud has no GPU, no pointer, no MSVC and no game that
loads a scene through the manager.** Everything below that says "look" or "click" is the part that is yours. The commits are listed in the card's As built and the tracker row; the steps: card, step 1 (`SceneLoadInfo`),
step 2 (`SimulationClock::runTick`, the replay file's `load` lines), step 3 (`PersistOnLoad` and `LoadMode::Switch`), step 4 (`GlobalState`), step 5 (script ABI 14.16, the sample `LevelSwitchScript`), step 6 (the mutation
pass and the cases it asked for, the level-change measurement, the card's As built, the tracker row and this file).

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the other records in this directory this is a dated snapshot: append your results to the
Outcome at the foot, on a branch (`local-verification-s19`), and do not edit the sections above it.

## What S19 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has five S19 entries (step 5 down to step 1, newest first); ARCHITECTURE.md 8i is the one place that explains the set. In short:

- **Nothing a game already has moved.** No replay pin, picture, default, bench checksum or speed count changed. The tick has the same twenty steps; `input-phase` reads `recording.Step(registry, clock.runTick)`.
  A scene without `"PersistOnLoad"`, a snapshot without `"Globals"` and a recording of a run that never loaded are byte for byte what they were.
- **A level change can keep what is tagged.** `SceneManager::RequestLoad(path, LoadMode::Switch)` (from a script: `loadSceneMode(path, 1)`) keeps every entity that carries the **`PersistOnLoad`** tag (an empty tag, authored like
  `InactiveComponent`, `"PersistOnLoad": true` written only when set, the Inspector's "Persist on load" beside "Active") and every entity with such an ancestor, destroys the rest one at a time and loads the file beside them. A
  kept entity keeps its handle, its stable id and its components; one whose parent goes becomes a root at its world placement; a kept joint whose other body goes hangs from the world; a file entity that asks for an id a kept
  entity holds is renumbered with every reference to it. **A Replace is what it was** and so are Stop, Undo, Redo, New and Play; `LoadMode` defaults to Replace and the void `loadScene` stays a replace.
- **`GlobalState`**: named numbers and named strings (a score, the lives left, a door) that no load touches, in the state hash and the editor's snapshots only while the store holds an entry.
- **A recording is indexed by the run's tick** (`SimulationClock::runTick`), and **a load is a line of the replay file**: `load <tick> <replace|switch|new> [<path>]` (version 3, only when a run loaded). A replay diverges AT
  the load when the world loads otherwise than the file says.
- **Script ABI 14.16**: `ctx->globals`, a block of an opaque and seven calls (`hasGlobal`, `getGlobal`, `setGlobal`, `getGlobalString`, `setGlobalString`, `loadSceneMode`, `lastLoadFailed`); the context is 56 + 19 pointers,
  **208 bytes** on a 64-bit build (200 at 14.15). The sample is `LevelSwitchScript` over `assets/scenes/LevelSwitchReplace.scene` and `LevelSwitchSwitch.scene`; both ask, at the script's tick 45, for
  `assets/scenes/LevelSwitchNext.scene`, which the run applies at run tick 46.
- **Not built, by decision**: a de-duplication of an authored copy of a kept entity (one warning, the game decides); a script token that survives a load (it carries the generation: re-find by name or keep the stable id).

**Values that moved on purpose: none.** Values ADDED (GCC 13.3, Linux x64; the cloud's records, and Clang 18's on the same CPU): in `tests/test_replay.cpp` the two-scene test's checkpoints
`0:4b4f6070b2b09b25,60:94568de850e94d2c,100:f2badbc0f2afe701`; in `tests/test_determinism.cpp` a two-entity world with the second kept `0x2c3582c9481b1a72`, a stream and two globals `0xe9a13044f460066f` (with a
contributor `0xfba606c6024f7e4f`) and three numbers and two strings `0x00ab9b2bc58bf438`; in `tools/check.sh` `PIN_LEVELSWITCH_REPLACE` `0:778181e9889a5038,60:2ba59b0c53c171dd,120:8c21c6666af3c9ab,180:1404df547295f773` and
`PIN_LEVELSWITCH_SWITCH` `0:3ad44278a1ca074e,60:b0f8d495dddec4eb,120:adcf7618ebd2a6e1,180:6c61ab72550d04e9`; the ABI pins of 14.16 in `test_scriptabi` (context 208 bytes, `globals` at offset `56 + 18 * sizeof(void*)`).
`MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after, `TimeStutter` `6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`, `RandomWalk`
`f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`, `SignalDemo` `6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`, `AnimationDemo` and `CameraFollowDemo` as the cards that
added them recorded; the bench's four checksums and the speed counts are untouched (no physics, transform or counted work changed).

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb unless a line says otherwise. The logs are in `/home/user/w4-evidence/S19/` on the cloud box and are not in git.

| Gate | What it showed |
|---|---|
| Every new case failed first | against stubs with the final signatures or the previous code, each suite's log kept: `test_scenemanager` 103 checks and 9 failures (step 1), 191 and 10 (step 3), 273 and 23 (step 4), `test_layerstack` 82 and 4, `test_simdriver` 2001 and 4, 2019 and 14, `test_replay` 2154 and 28, `test_determinism` 562 and 3, 570 and 3, 589 and 13, `test_serialize` 1471 and 8, 1510 and 13, `test_undo` 563 and 6, 576 and 7, `test_scriptabi` 1512 and 32, `test_scripts` 388 and 11 (step 5). The cases step 6 added failed first as the mutants that asked for them |
| A WERROR build of every target, GCC 13.3, Release | exit 0, no warning (at the closing commit; `spawn_bench` and `physics_bench` too, with the benchmarks on) |
| `ctest`, the whole tree, `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1` under `xvfb-run -a` | 98 entries: 96 passed, 2 Skipped by their own lines (`test_inputmap`, no comma locale; `test_hotreload`, the cloud runs as root), 0 failed. `test_scenemanager` 307, `test_serialize` 1513, `test_undo` 576, `test_determinism` 590, `test_replay` 2638, `test_simdriver` 2019 (2005 with no plugin beside the binary: its floor), `test_scriptabi` 1515, `test_scripts` 388 (234 without the plugin: its floor), `test_layerstack` 82, `test_hotreload` 116 (its one Skipped leg named), `test_events` 249, `test_timecontrol` 1011 |
| `tools/check.sh docs` | passed (96 suites counted in README, AGENTS.md and CONTRIBUTING.md, the named paths, the tick's twenty steps, the golden tables) |
| `tools/check.sh replay` | exit 0: 15 pinned lines reproduced (the six old pins, **the two new LevelSwitch pins**, the parented and interpolated worlds K9 to K12), both corrupted-checkpoint controls caught at their ticks, the stall test, the hold probe and the seed probe with its two controls held |
| The simulation corpus `compare` against the Wave 1 base | `trace`, `recording.replay` and `exit` of all 29 lines identical (70 files), twice |
| `tools/check.sh headless` | exit 0: the pins through `SupersonicHeadless`, the two-process leg (296 polls of the plugin folder, nothing written beside it), every row of the exit-code table, the link check with every control held |
| Clang 18.1.3, `-Werror`, its own tree | the touched targets build with no warning (242 steps: nine suites, `GameScripts`, `SupersonicHeadless`, `sim_trace_headless`); every suite reports exactly GCC's count and holds every pin above; `SupersonicHeadless` built by Clang reproduces the `MainScene`, `LevelSwitchReplace` and `LevelSwitchSwitch` pins with both corrupted-checkpoint controls caught. The whole tree was not built by Clang |
| The mutation pass | 121 hand-written mutants (118 killed, 3 argued equivalent; the first run left 12 alive and 11 that did not build), and a deletion of each of the 307 statements the card added to ten files (123 killed, 158 not a mutant, 26 survivors of which 15 were killed by cases written for them and 11 argued equivalent): the README of `2026-12-19-s19-mutants` |
| `spawn_bench` (benchmarks ON), the fifth measurement | a ten-entity file loaded into a world of 5,000 entities (1,250 four-entity units, one kept by a Switch) twenty times each way, three runs: a Replace 0.46 to 0.57 ms, a Switch 2.37 to 2.46 ms, so 1.8 to 2.0 ms more, 0.37 to 0.40 microseconds for each of the 4,996 entities destroyed one by one, of which `SceneSwitch::MakePlan` alone is 0.66 to 0.68 ms and 21,264 of the Switch's 21,671 allocations a load (a Replace makes 379). An earlier set of three runs on a busier box read 0.46 to 0.58 and 2.42 to 2.88 ms. Same-machine records, never asserted |
| `git status -- assets/shaders` | empty: no GLSL, no `.spv`, no shader lock row |

Not run on the cloud, and why: `physics_bench` (nothing under physics or transforms changed), `options` (no CMake file changed), `frames`, `fixtures` and `speed` (no pass, shader, picture or counted work changed: the
Inspector's checkbox is editor UI), the validation tree, ASan and TSan (the orchestrator's), MSVC, a real GPU, either game.

## The review pass (19 December 2026), and what it changed in this file

An independent review of the branch found nine things; the pass re-checked each against the code and fixed what was real (the card's As built, "The review and fix pass", and UPGRADING.md's "S19, the review pass" have them in full).
What changes for the person verifying: **a Switch re-roots a kept entity at the SIMULATION's pose**, so the same recording reproduces at any frame step (the reviewer's recording of a kept child of an interpolated platform reproduced at three frame steps and diverged at six others before; after the fix
`SupersonicHeadless` reproduces my copy of it at all eight steps I tried, `/home/user/w4-evidence/S19/review/e2e/` on the cloud box, and `test_simdriver`'s new case holds the same at seven frame steps through the driver: it runs in every `ctest`, so L1 and L2 carry it);
a re-root that cannot keep a shear logs one Warning (so a `[SceneSwitch] ... was sheared` line in a game's log is this, not a failure); the editor's second Play after a failed load starts with no failure on record (L9);
the replay file's `load` line cannot say a path it could not read back; the id rule is "the counter is never put back", not "ids are not reissued". **The counts above moved:** `test_scenemanager` 307 to 531, `test_replay` 2638 to 2647,
`test_simdriver` 2019 to 2060 with the plugin (2005 to 2046 with none beside the binary: the floor). **No pin, recording, corpus trace or checkpoint moved** (the replay pins and the corpus were run again at the pass's tip: see the card).
The eighth claim of the card's interaction list, that `test_hotreload` holds hot reload across a Switch, was not true when it was written: it is L8 below (which says what holds it now).

## What the cloud could not implement or test

| What | Why the cloud could not | Step |
|---|---|---|
| **MSVC**, a **Debug** build with the CRT's asserts, and `test_hotreload` as a user who cannot write into the plugin folder | Nothing was built with MSVC; the cloud runs as root so `test_hotreload` ends Skipped | L1, L5 |
| **The new pins on another compiler or CPU** (the replays of two levels, the three hash pins, the layout pins) | Only GCC on x64 (and Clang 18 on the same CPU) ran them. The tick's arithmetic is the same as for the old pins and the new terms are integer mixes of strings and doubles written once, so another conforming build should agree, but nothing has proved it on MSVC, libc++, arm64 or Apple silicon. A difference is a finding, never a value to re-pin | L1, L2 |
| **The Inspector's "Persist on load" checkbox with a mouse**, and its undo step | A headless ImGui frame in `test_undo` and the codec cases hold the tag's round trip; a real window and a real pointer are the owner's | L3 |
| **A level change on a real GPU**: that a kept entity is drawn where it was in the first frame after the load (no slide, no one-frame hole), and the validation layers over a load | Lavapipe is a software rasteriser; nothing here looked at a picture of a Switch | L4 |
| **The plugin built by MSVC against the 14.16 header** (a 208-byte context), and the hot-reload swap with `LevelSwitchScript` assigned | No Windows box | L5 |
| **Magic Portals' and Penumbra's suites against this engine** | Neither repository is on the cloud box and neither may be edited. Neither loads a scene through the manager, and the card's reading of both is that they set `SimulationClock::fixedDelta` by name (the new `runTick` sits between `tick` and `fixedDelta`) | L6 |
| **`spawn_bench`'s level-change numbers on the laptops** | The cost of a Switch is one box's timing | L7 |

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | every entry passes (`test_hotreload` RUNS for a user who cannot write into the plugin folder; `test_inputmap` may end Skipped as in the cloud); `test_scenemanager` 531, `test_serialize` 1513, `test_undo` 576, `test_determinism` 590, `test_replay` 2647, `test_simdriver` 2060 (2046 with no plugin beside the binary, which is its floor), `test_scriptabi` 1515, `test_scripts` 388 (a build without the plugin runs fewer: its floor is 234), `test_layerstack` 82, `test_hotreload` 116 | the counts are the cloud's; a platform may differ only in a Skipped leg, never a failure |
| `MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo`, `AnimationDemo`, `CameraFollowDemo` replays | the checkpoints in `tools/check.sh` (`PIN_*`), unchanged, on MSVC and on both CPUs | `runTick == tick` in a run that never loads after its first tick |
| `LevelSwitchReplace` and `LevelSwitchSwitch` replays | `PIN_LEVELSWITCH_REPLACE` and `PIN_LEVELSWITCH_SWITCH` above; each recording is 443 and 441 bytes on the cloud and holds one `load 46 replace ...` or `load 46 switch ...` line | the two scenes differ in one tag and one script parameter, so the first checkpoint differs by the tag's hash term and the script's parameters and the later ones by the world |
| `test_replay`'s two-scene test | checkpoints `0:4b4f6070b2b09b25,60:94568de850e94d2c,100:f2badbc0f2afe701` (the first is MainScene's, which the file's first scene is) | the suite asserts them; read the line it prints if it fails |
| `test_determinism`'s three globals pins | `0xe9a13044f460066f` (`0xfba606c6024f7e4f` with a contributor) and `0x00ab9b2bc58bf438`, and `0x2c3582c9481b1a72` for the kept world | the suite asserts them |
| `test_scriptabi` on MSVC | `sizeof(SupersonicScriptContext)` 208 on a 64-bit build, `globals` at offset `56 + 18 * sizeof(void*)`, the block's eight pointers in the order of `ScriptPluginApi.h` | the layout pins; a 32-bit build is not a target |

## The checklist

Every command is run from the repository root, in PowerShell (Windows) and, where it differs, in Git Bash.

### L1: Build and every suite, MSVC (once)

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Git Bash is the same. Expect zero warnings and every entry passing in each configuration, with the counts of the table above. **What a failure means:** a `test_scriptabi` layout pin that differs is the 208-byte context or the
`globals` offset on another ABI (a struct padded differently: a finding, never an edit of the pin); a `test_determinism` pin that differs is the guarded fold's arithmetic on that compiler (read which of the three
worlds, and whether `/fp:` flags explain it); a `test_replay` failure naming a tick of the two-scene test is the run's tick, the `load` line or the replay's own indexing, and the message says which.

### L2: The replay pins and the two LevelSwitch recordings, on each machine (Windows, both laptops, and one Clang or libc++ build if you have one)

```
pwsh tools/verify-replay.ps1 -Headless -Config Release -ExePath build\Release\SupersonicHeadless.exe -Scene assets/scenes/MainScene.scene -Frames 180 -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
pwsh tools/verify-replay.ps1 -Headless -Config Release -ExePath build\Release\SupersonicHeadless.exe -Scene assets/scenes/LevelSwitchReplace.scene -Frames 180 -ExpectCheckpoints "0:778181e9889a5038,60:2ba59b0c53c171dd,120:8c21c6666af3c9ab,180:1404df547295f773"
pwsh tools/verify-replay.ps1 -Headless -Config Release -ExePath build\Release\SupersonicHeadless.exe -Scene assets/scenes/LevelSwitchSwitch.scene -Frames 180 -ExpectCheckpoints "0:3ad44278a1ca074e,60:b0f8d495dddec4eb,120:adcf7618ebd2a6e1,180:6c61ab72550d04e9"
```

```
SUPERSONIC_REQUIRE_DISPLAY=1 bash tools/check.sh replay
bash tools/verify-replay.sh --headless --exe build/SupersonicHeadless --scene assets/scenes/LevelSwitchSwitch.scene --expect-checkpoints "0:3ad44278a1ca074e,60:b0f8d495dddec4eb,120:adcf7618ebd2a6e1,180:6c61ab72550d04e9"
```

(`verify-replay.ps1` is written and has not been run: it has no `pwsh` on the cloud box; `tools/verify-replay.sh` is the form that has run.) Expect each to end with the round trip reproduced and BOTH corrupted-checkpoint controls
caught (the last, and tick 60), and the other pins the same way (`PIN_TIMESTUTTER`, `PIN_RANDOMWALK`, `PIN_SIGNALDEMO`, `PIN_ANIMATIONDEMO`, `PIN_CAMERAFOLLOWDEMO` in `tools/check.sh`, with the sample plugin built beside the
program). Open the recording of `LevelSwitchSwitch` (`--record`): it holds one `load 46 switch assets/scenes/LevelSwitchNext.scene` header line and its first checkpoint is `3ad44278a1ca074e`. **What a failure means:** a pin that
differs is a bug in the tick or an arithmetic difference on that compiler: bring back the first tick where it differs (the `actual:` list the script prints). A `Replay diverged at tick 46: ...` line that names a load is the
replay file's own check: say what it says.

### L3: The Inspector's "Persist on load" with a mouse (both laptops)

In the editor, with `assets/scenes/LevelSwitchReplace.scene` open: select Player, and look at the checkbox "Persist on load" beside "Active".

1. Tick it. Expect the editor's title to gain a `*`; save the scene to a COPY (`File > Save As`, a path of your own, not the sample) and open the file: the Player has `"PersistOnLoad": true`. Untick and save again: the key is gone.
2. Ctrl+Z over each of the two edits: the box follows, one undo step each.
3. Select an entity without touching anything: the title stays without a `*` (a `*` after only selecting is a number the panel rewrote).
4. Open your copy with the tag set and press Play, then Stop: the play world's Player is the file's Player, and after Stop the edit world is as it was (Stop restores the snapshot's world; nothing that exists only in the play
   world, a global a script set, appears in the edit world).

Expect each to behave as written. **What a failure means:** a checkbox that does not undo is the editor's capture of an Inspector edit (the checkbox adds or removes the tag directly on the registry and relies on the editor noticing the edit, as the other checkboxes do); a `*` after selecting is the panel.

### L4: A level change on a real GPU, and under the validation layers (both laptops)

```
build\Release\SupersonicEngine.exe --scene assets/scenes/LevelSwitchSwitch.scene
build\Release\SupersonicEngine.exe --scene assets/scenes/LevelSwitchReplace.scene
```

(Run them as a packaged game, as `tools/fixtures.py` does, to get the game's picture and not the editor viewport's: a `game.manifest` with `{"Game": true}` beside a copy of the executable and `GameScripts`, run from the
repository root.) Each scene shows a green floor, a cube called Player that bobs and a conductor that asks, 45 ticks after it starts (three quarters of a second), for `LevelSwitchNext.scene` (a floor of another colour and a Marker). **Switch**:
the Player stays, still bobbing, over the new floor, and the old floor is gone. **Replace**: the Player goes with the old level and the Marker is all there is. Expect no frame in which the Player is drawn in a place it is not
(a slide from the old pose, a one-frame jump or a hole: a kept interpolated entity is cut at the load and a Switch reads the same as a Replace on the frames around it), and the log to say `[SceneSwitch]` once
and nothing about a missing id. For a stepped look: `--hidden --frames 90 --fixed-step --window 1280x720 --scene assets/scenes/LevelSwitchSwitch.scene --screenshot-every 10 --screenshot C:\abs\sw.png` (frames 40, 50 and 60
straddle the load; the files are `sw_f40.png` ... and are a same-machine record, never a pin). With the validation layers on (the Vulkan SDK's, or a Debug build) expect
`[Engine] Clean exit with validation active.` and no VUID on either scene: **a load destroys and re-creates entities in the middle of a run, which none of the cloud's validation steps does** (each renders one scene per run), so this is the first look at the
renderer's reaction (an instance buffer, a shadow cache, a mesh that is freed while a frame in flight holds it). **What a failure means:** a validation error naming a buffer or an image freed while in use is a finding for
the renderer with the frame it happened on (a Replace of a loaded scene does the same, so say whether the Replace scene shows it too); a Player that slides or jumps is the cut (`InterpolationSystem::Snap` of every kept entity).

### L5: The plugin built by MSVC against the 14.16 header, and the hot reload (Windows)

```
cmake --build build --config Release --target GameScripts
build\Release\test_scriptabi.exe
build\Release\test_scripts.exe
build\Release\test_hotreload.exe
.\build\Release\SupersonicEngine.exe --scene assets/scenes/LevelSwitchSwitch.scene
```

Expect `test_scripts` to run its plugin cases (388, not the 234 of a build with no plugin) and `test_hotreload` as a user who CANNOT write into the plugin folder to run its read-only leg. In the editor, with the Switch scene
playing, rebuild `GameScripts` twice: the statistics panel's reload count goes up each time, no crash, the log shows `[HotReload] loaded GameScripts ... with 25 script(s)` (the sample plugin registers one more script than
at 14.15: read the number the cloud's own log prints at the foot of `test_scripts`) and the level change still happens after the reload. **What a failure means:** a crash at the first call of the block is a context the
plugin and the engine disagree about the size of (read `sizeof(SupersonicScriptContext)` on both sides); a `LevelSwitchScript` that finds `ctx->globals` null is a plugin built against 14.15's header.

### L6: Magic Portals and Penumbra (the games)

Neither is on the cloud box. Move each game's engine pin to the tip of this branch and run its suites: Magic Portals (`1fc77be`) and Penumbra (`1a05128`); expect none moved. Neither loads a scene through the
manager, so a Switch is invisible to them; the one thing a game's own code can notice is `SimulationClock`'s new field (`runTick`, between `tick` and `fixedDelta`): a game that builds the struct by position instead of by name
would fail to compile, and none is known to. **What a failure means:** a moved test is the most important finding of this document: say which suite and what it compared.

### L7: The cost of a level change on the laptops (a number, not a pass)

```
cmake -B build-bench -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_BUILD_BENCHMARKS=ON
cmake --build build-bench --config Release --target spawn_bench
build-bench\tools\bench\Release\spawn_bench.exe
```

Expect the last block, "a level change (S19)", to print a Replace in a fraction of a millisecond and a Switch about four to five times that (the cloud's: 0.46 to 0.57 and 2.37 to 2.46 ms), `SceneSwitch::MakePlan` alone being
about a quarter of the Switch's time and 21,264 of its 21,671 allocations, and the line "a Switch costs ... more than a Replace here" to be about two milliseconds for the 4,996 entities destroyed. **What it means:** the cloud's numbers are on a shared four-core box; if a laptop reads a
Switch of this world at more than about 10 ms, or `MakePlan` as most of it, hoisting the plan's per-walk containers (the first thing ARCHITECTURE.md 8i names) is a card, with the numbers; it is a finding to report, not
a reason to change the code on the spot.

### L8: Hot reload of `GameScripts` across a Switch (Windows, and one laptop)

The card said `test_hotreload` held this and at the review pass it did not (that suite loaded no scene then; it ends Skipped as root on the cloud box). The claim is that the scripts of a KEPT entity are bound by name, as at any time, so a reload after a Switch (or across one) swaps their code and keeps their state. Since then `test_hotreload` holds it on Linux with its two test plugins (a Switch and a reload in either order), and no change to the engine was needed; this step stays for the real `GameScripts` on Windows.
Copy `assets/scenes/LevelSwitchSwitch.scene` to a path of your own and add `"PersistOnLoad": true` to the entity that holds `LevelSwitchScript` (the conductor), so the plugin script is on a kept entity; open the copy in the editor and press Play. After the level change (about
three quarters of a second), rebuild the plugin twice:

```
cmake --build build --config Debug --target GameScripts
cmake --build build --config Debug --target GameScripts
```

Expect the statistics panel's reload count to go up by one each time, `[HotReload] loaded GameScripts ...` twice in the log, no crash, and the conductor's script (select it: its state `ticks` in the Inspector, if the panel shows script state) to go on counting
from where it was and not from zero (the state is the entity's, the code is the plugin's). **What a failure means:** a script that restarts at 0 after the reload is the plugin's state being copied into the new code by a key the Switch did not keep; a crash is a script token
(it carries the scene generation) held across the load by the plugin: say which. If the Inspector shows no script state, say so and judge by the log alone.

### L9: The editor's second Play after a failed load (one laptop)

`SceneManager::LastLoadFailed()` used to survive Stop and Play in the editor, because the manager lives outside the registry; `PlayMode::Play` and `Stop` now forget it (`test_scenemanager` holds the logic with a manager of its own and a `PlayMode`, with no window).
To see it with the editor: move `assets/scenes/LevelSwitchNext.scene` to a name of your own, open `LevelSwitchReplace.scene`, press Play and wait two seconds (the level change fails and the world stays; the log says the scene is missing), press Stop, put the file back and Play again, then Stop.
Expect the second Play to run the level change as the file says and no `loadFailed` global set by the first tick of it (the script writes `loadFailed` only when `lastLoadFailed` answers 1; the editor has no panel for globals, so this is judged from the second Play reaching the new level
and the log showing no second failure). **What a failure means:** a second Play that behaves as if the first load had failed is `ForgetLastLoad` not reaching the manager the editor owns (`PlayMode` reads the one the registry publishes: say whether the editor published it).

## Outcome

(empty: to be filled in by the verifying agent, on a branch (`local-verification-s19`).)

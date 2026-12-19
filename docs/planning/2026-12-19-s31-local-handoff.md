# Local verification handoff: asset hot reload (S31, steps 1 to 6), 19 December 2026

**Read this first if you are the agent asked to verify S31 on the owner's PC and laptops.**
It says what S31 changed, what the cloud session has and has not checked, what it could not implement or test at all, and what to run, in order, with the result each step should give
written down *before* the run. It is a document of the same kind as the others in this directory ([2026-11-28-s7-local-handoff.md](2026-11-28-s7-local-handoff.md),
[2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md), [2026-12-13-s14-local-handoff.md](2026-12-13-s14-local-handoff.md) and the ones they list). Their Rules and recipes apply
here unchanged and are not repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you can find; run each executable once
(Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S31](2026-11-27-plan/cards/S31.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 4 lane B, on branch `wave4/b`, on top of the Wave 3 integration tip (`9be84c5`).
**The code to verify** is the tip of that branch at which this file exists. **Nobody has watched any of it work on a real screen with a real person saving a file: the cloud has no
GPU, no second CPU and no eyes, and everything below that says "save" or "look" is the part that is yours.** The commits:

| Commit | What |
|---|---|
| `89f7198` | the card |
| `7308853` | steps 1 and 2: `AssetWatcher` looks at each path once an interval at a place of its own, backs off a path that is not a file, reports a file one settle delay after it was seen and not while its time or size is moving; `AssetSweepPacer`; an injectable clock, stat and listing |
| `26f5889` | step 3: `AssetRefs`, the one table of every path a scene holds (the watch sweep and `RepointAssets` both read it), and its lint (`FindDrift`) |
| `f71b2ad` | step 5: the reload callback as a seam (`AssetReload::Targets`, `Dispatch`, `DecideOpenSceneChange`), `SupersonicApp`'s `ReloadTargets` over the real owners |
| `68bfc27` | step 4: the gaps: the gloss map and both HDRIs, a texture's `.meta`, a prefab made later, the open scene's own file, `GameManifest::assetWatchOverlays`; `VulkanRenderer::InvalidateEnvironment` and `EnvironmentSlots` |
| `a3d7b37` | the `Asset Watch` profiler zone (so that the watcher's own CPU can be read), the cost model's pure functions public, `Backoff` stops at a wait of 0, and a case for every mutant of the first rounds |
| `cb769b0`, `17257a3`, `41821b7` | cases the second mutation round and the statement sweep asked for (no source change) |
| `d085910` | the validation step's compact-scene leg found the HDRI case of `test_device` reading colour where there is no sky; its three colour checks are made only where a sky is drawn, and its floor is 154 |
| the first closing commit(s) | the documents (README, ARCHITECTURE, UPGRADING, the card's As built, the tracker row), the mutants' README with its tools and patches, and this file with its files |
| `ad576ae` | **review pass:** the open scene's answer while the editor PLAYS is the log's alone (the status line made two live runs of one scene hash differently: V2 (b)) |
| `1a00716` | review pass: a failed re-read of a changed HDRI keeps the cubes the slot had |
| `b98c7d0` | review pass: a path that stays pending is looked at less often (`UnsettledWait`), and a folder is watched per (folder, extension) |
| `728abb5` | review pass: `EditorLayer::HasUnsavedEdits`, so that an edit the dirty flag has not heard of is not read over |
| `4593370` | review pass: the editor's wiring in `SupersonicApp.cpp` held as source text by `test_simdriver` |
| `6431420`, `2a2d015`, `7fdd821` | review pass: the lint reader (`FindDrift`) rewritten, and a raw string's prefix told from a name that ends in R |
| `574db35` | review pass, documents only: what the table, the scan and the stat counts claim |
| `de32c9c`, `9b9312a`, `af5691d` | review pass: the checks the mutants of the pass asked for, and the statements they showed redundant taken out |
| the review's closing commit | the card's Review and fix pass, the mutants' README section and patches, this file, the tracker row, UPGRADING's Verified line |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the other records in this directory this is a dated snapshot: append your results to the
Outcome at the foot, on a branch (`local-verification-s31`), and do not edit the sections above it.

## What S31 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has one S31 entry, ten numbered changes. In short:

- **A watched file is noticed up to 0.35 s after it was written, not on the next frame** (an interval of 0.25 s plus a settle delay of 0.1 s), and **not while its write time or size is still moving**: two looks a tenth of a second apart must agree, and a file of no bytes never counts as settled. A texture being saved by a tool is no longer decoded half written. A change that has not settled after eight looks (about a second) is looked at less often, once an interval while it moves and with the back-off while it holds still, and the log says once that the path `has not held still`.
- **Frame CPU drops where the watcher is on.** Each path is looked at once an interval, at its own place in it (a golden-ratio sequence: 1,000 paths cost 61 to 64 stats a frame at 64 frames a second, not 1,000), a path that cannot be stat'ed (Penumbra's `penumbra:<variant>:<path>` texture keys) waits twice as long after each failure up to four seconds, and the registry is swept for new paths on the first frame, every eighth frame, after a scene load and when a drag-drop ends, not every frame. `AssetWatcher::Options{0, 0, 0}` is the old behaviour.
- **One table of every path a scene holds** (`core/AssetRefs.hpp`). The watch sweep and `RepointAssets` read it, so a path the repointer moves is a path the watcher watches. **`RepointAssets` now also moves a reflection probe's HDRI**, which it never did. A lint (`AssetRefs::FindDrift`, held by `test_assetwatcher`) fails the suite when a path-looking field is added to `Components.hpp` or `EnvironmentSettings.hpp` and is neither a row nor exempt.
- **New things are noticed:** a gloss map, the scene's and the probes' HDRIs (an edited `.hdr` is read again; **the convolution is seconds of work done inside one frame**, 3.5 s on lavapipe for an 8x4 file, and logged), in the editor a texture's `.meta`, a prefab made or copied into `assets/prefabs` while the editor runs, and the open scene's own file (reloaded when it has no unsaved edits, which the editor is asked about at that moment, and the editor is not playing; kept otherwise, and said so in the log and, when it is not playing, in the status line: **a playing scene's answer is the log's alone**, because the status line moves the viewport and the viewport is hashed). A packaged game watches no `.meta` and no scene file. **What the table does not hold:** a glTF's own textures and buffers (the model file is watched, what it names is not) and the three paths a manifest names (`startupScene`, `inputMap`, `fontTable`). The screen overlay's files (Magic Portals ships 730 lightmaps) are watched only when a game sets `GameManifest::assetWatchOverlays`.
- **The editor's own writes are not read back** (`SceneManager::SetSavedHook`, `AssetReload::AfterTheEnginesOwnMetaWrite`).
- **A new profiler row**, `Asset Watch` (the poll's median, the sweep's worst), so that the per-frame cost can be read from a `--frames` run's `[Profiler]` block, the statistics panel and the perf line. This is what V4 measures.
- **The script ABI takes no minor.** No scene, prefab, replay or hash format changes, no shader, no `.spv`.

**Values that moved on purpose: none.** `MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after, `TimeStutter`
`6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`, `RandomWalk` `f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`, `SignalDemo`
`6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`, `AnimationDemo` `3740b5914b8c3b26 7d5a48786bb87b20 6b512592ded1e53d ae041befe60bf23f`, the bench's four checksums, the corpus's 29 lines and the fixtures' pictures
are as they were. The watcher, the sweep and every reload run outside the tick (`SimulationDriver::Simulate`, steps `contacts-clear` to `load-break`) and in no hash.
**New numbers to compare on your machines (not pins):** the `Asset Watch` median and worst on each machine (V4).

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb unless a line says otherwise, at the closing tree where a row says so. Evidence is in `/home/user/w4-evidence/S31/` on the cloud box and is not in git. **The rows of this first table are the first closing's (`41821b7` and the commits to `d085910`); what the review pass that followed re-ran, and found, is in the second table below it.**

| Gate | Result |
|---|---|
| Every new case failed first | against stubs with the final signatures, or against the previous code, each suite's log kept: `test_assetwatcher` 101 checks and 46 failures (steps 1 and 2: the cost model, the settle rule), 111 and 3 (the sweep pacer), 176 and 51 (step 3: the table and its lint), 302 and 40 (step 5: the seam), 336 and 11 (step 4: the folder, the open scene, the saved hook, the slots); `test_gameruntime` 4090 and 2 (step 4, the overlay key) and the `Asset Watch` zone (the enum without its name made the suite terminate on a null zone name); `test_device` 158 and 3 with `InvalidateEnvironment` stubbed to false. The cases the mutation pass and the sweep asked for failed first as the surviving mutants. **The validation step's compact-scene leg then failed three colour checks of the HDRI case (the compact set draws no sky): found by the gate, fixed in `d085910`** |
| WERROR build of every target | exit 0, no warning (`ninja -j2`, 112 steps at `41821b7`; rebuilt at every later commit) |
| `ctest`, the whole tree, `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1` under `xvfb-run -a` | 98 entries, at `41821b7` and again at the closing tip: 96 passed, 2 Skipped by their own lines (`test_inputmap`, no comma locale; `test_hotreload`, the cloud runs as root), 0 failed. `test_assetwatcher` 462 checks, `test_gameruntime` 4114, `test_materials` 492, `test_simdriver` 1996 (1982 with no plugin beside the binary), `test_assetdatabase` 336, `test_scenemanager` 75, `test_device` 158 (no layers) |
| `tools/check.sh docs` | passed (the counts, the table of suites, the named paths, the tick's twenty steps, the shader pin, the golden tables) |
| `tools/check.sh replay` | exit 0: every pinned recording reproduced as pinned (`MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo`, `AnimationDemo`, K9 to K12), both corrupted-checkpoint controls caught at their ticks, the stall and hold probes held, the seed probe's two controls failed as required |
| The simulation corpus (`verify-sim-corpus.sh compare`, `--files trace,recording.replay,exit`) | every file of every line identical to the Wave 1 base (29 lines, 70 files) |
| A recording made while watched files are touched (at `68bfc27`, the step-4 tip: two 400-frame hidden runs of `MainScene`, the second with `uv_grid.png` touched in a loop) | the eight checkpoints identical and equal to the pins (`0:4b4f6070b2b09b25 60:d6a63d7ced40b341 120:a2a03d74d31e2069 180:146038be260a03e0 240:a325a94796efdb26 300:eca73bcf5b8df64a 360:02babd28be093457 400:3978f55a6b89a743`); the touched run logged six `changed on disk` lines, the plain one none |
| The editor on the real window, with a person's part done by `touch` (at `68bfc27`) | a scene with unsaved edits whose file was touched: kept, said so in the log and the status line; a playing scene: left alone, said so; a `.material` and a texture touched under Play: each reloaded once. Exit 0 |
| `tools/check.sh headless` | link check passed, every control held; the four pins and K9 to K12 through `SupersonicHeadless` |
| `tools/check.sh frames` | passed |
| `tools/check.sh options` | exit 0: the tests-and-plugin-OFF tree builds with `SupersonicHeadless` there, and a game's view of the engine (`tests/subproject`) builds and runs its probe; run because step 3 gave `test_assetwatcher` a `WORKING_DIRECTORY` in `tests/CMakeLists.txt` |
| `tools/check.sh speed` | exit 0: `speed selftest` 117 checks, 0 failed; the `[Counts]` and `[Sim]` blocks of the four scenes equal `tools/speed/counts.json` exactly (the new `Asset Watch` row did not move them); milliseconds not compared (no machine id) |
| `tools/fixtures.py diff` against the Wave 3 gate's engine (`/home/user/gate4/...`) | 11 of 11 fixtures identical |
| `tools/check.sh validation` (layers proven loaded, the controls that must fail) | exit 0 on the second run; the first stopped at the compact-scene leg (above). `test_device` in the validation tree: 157 checks plain, 157 with Vulkan 1.0, 154 with the compact scene set, 157 with synchronization validation, each `validation: active, 0 error(s) reported`; in the tree without the layers 158, 155 compact, 158 with debug labels. **The floor of `test_device` is 154, the count every configuration reaches** (it was 140) |
| Clang 18.1.3, own tree, `SUPERSONIC_WERROR=ON` | every target builds with no warning (441 steps, exit 0); all 98 `ctest` entries pass with the same two Skipped; the eight touched suites report exactly GCC's check counts; `SupersonicHeadless` reproduces `MainScene`'s and `TimeStutter`'s pins with their corrupted-checkpoint controls caught |
| The watcher's cost, measured (`make_many_textures.py`, 1,001 watched files, `Asset Watch` row) | 0.29 to 0.34 ms median at frames of 22 to 24 ms with the shipped cadence; 0.36 to 0.55 ms at frames of 31 to 49 ms on a loaded box; 2.0 to 2.3 ms with `Options{0, 0, 0}` (the old poll) on the same binary and scene: 4 to 6 times cheaper at these long frames, about 15 times at 60 Hz by the stat counts. Against the real Wave 3 poll (`9be84c5` plus the zone-only patch in the handoff's files, compiled with WERROR), at frames of 16 ms on a quieter box: 0.97 to 1.09 ms against 0.16 to 0.19 ms, about 6 times. Laptops: V4 |
| The mutation pass | 89 hand-made mutants: 85 killed, 1 did not build (made again as m03b, killed), 3 survived and are explained (m21b and m64 equivalent; m90 a link artefact, its twin m90c killed); a statement sweep over the 228 statements the card added to five files: 128 killed (20 of them by cases written for the survivors), 6 argued equivalent, 94 refused by the compiler. The cases the passes asked for are listed by round in the README; `test_assetwatcher` ended at 462 checks (336 at the step-4 tip). **The harness was found to link header mutants against a library a .cpp mutant had left mutated; m60 to m80 and the thirteen header statements were run again clean, and m64's true verdict is the survivor it was argued to be.** See [the README](2026-12-19-s31-mutants/README.md) |
| `git status -- assets/shaders` | empty (no GLSL, no `.spv`) |

Not run, and why: `physics_bench` (nothing under physics or transforms changed), ASan and TSan (not built here: the orchestrator's), MSVC, a real GPU, a display with a person at it, a second CPU, NTFS, either game (neither repository is on the box).

### What the review pass checked (after `7208278`; logs in `/home/user/w4-evidence/S31/review/`)

Two independent reviews gave sixteen findings; the [card](2026-11-27-plan/cards/S31.md#review-and-fix-pass) lists them by subject, none was found not real, and seven of them changed code. Each is a commit of its own on this branch (the commits table above), with a case that failed first.

| Gate | Result |
|---|---|
| **The editor, a scene that follows the view, its own file touched in a loop (the finding that mattered)** | `bash docs/planning/2026-12-19-s31-local-handoff-files/editor_touch.sh <engine> assets/scenes/CameraFollowDemo.scene <out> <touch: 0 or 1> 240` on the real app under Xvfb with `--hidden --fixed-step --window 1280x720`. Before `ad576ae`: plain `60:30be6ef17a955e36 120:12383aa8e9166162 240:e4cc65976c398534`, touched `60:3851e45023813975 120:532db1106b2d50df 240:0a0f23e88bf60491`, and a `view` line from tick 6 with the viewport 474 rows high against 497. After: the two recordings byte for byte equal (`cmp`; measured again at the closing tip with `imgui.ini` deleted, where the layout is the editor's default and both read `0:b086263be8971b01 60:33f74599eea8c857 120:a7939fdbd8d7e154 180:5ec126fd8a1d1939 240:0b4a0f11d8246bd1`: the numbers above came from a layout an `imgui.ini` left in the folder had set, which is why the expectation is equality and not a number). The status line is the cause: a row above the viewport, written at a wall-clock moment |
| WERROR build of every target | exit 0, no warning (105 steps at the closing tip) |
| `ctest`, the whole tree, `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1` under `xvfb-run -a` | 98 entries, 96 passed, the same two Skipped, 0 failed. `test_assetwatcher` 592, `test_simdriver` 2015 (2001 with no plugin beside the binary), `test_gameruntime` 4114, `test_materials` 492, `test_assetdatabase` 336, `test_scenemanager` 75, `test_device` 164 (159 with the compact scene set) |
| `test_device` in the validation tree | 163 plain, 163 with Vulkan 1.0, 158 with the compact scene set, 163 with synchronization validation, each `validation: active, 0 error(s) reported`; **the floor is 158** |
| `tools/check.sh docs` | exit 0 (the counts, the table of suites, the named paths, the tick's twenty steps, the shader pin, the golden tables) |
| `tools/check.sh replay` (`SUPERSONIC_REQUIRE_DISPLAY=1`) | exit 0: every pinned recording reproduced as pinned, both corrupted-checkpoint controls caught, the stall and hold probes and the seed probe held (the first-divergence guard is NOT CHECKED on `TimeStutter`'s recording, as ever: the corpus's K18b holds it) |
| The simulation corpus (`verify-sim-corpus.sh compare --files trace,recording.replay,exit`) | every file of every line identical to the Wave 1 base (29 lines, 70 files) |
| `tools/check.sh frames` | exit 0 |
| `tools/fixtures.py diff` against the Wave 3 gate's engine | 11 of 11 identical |
| Clang 18.1.3, own tree, `SUPERSONIC_WERROR=ON` | the four touched targets build with no warning; `test_assetwatcher` 592, `test_simdriver` 2015, `test_gameruntime` 4114, `test_materials` 492, `test_assetdatabase` 336, `test_scenemanager` 75, `test_device` 164: GCC's counts, 0 failures |
| The editor probe at the closing tip | the two recordings byte for byte equal (V2 (b)), the touched run's log holding 27 `changed on disk while it is playing` lines |
| `git status -- assets/shaders` | empty (no GLSL, no `.spv`) |
| Mutants and the statement sweep of the pass | 58 mutants (51 killed, 1 equivalent, 5 statements taken out, 1 control) and 172 statements swept (21 alive: each given a check, taken out or argued): [the mutants' README](2026-12-19-s31-mutants/README.md#the-review-pass-s31-19-december-2026-after-the-first-closing) |


## What the cloud could not implement or test

This is the list kept in one place and mirrored in the card's As built. Each item says what, why, and the step below that settles it.

| What | Why the cloud could not | Step |
|---|---|---|
| **A person saving a texture, a glTF, a `.material` and an HDRI in the running editor**, and what that looks like | No hands and no eyes. The cloud proved the pieces: the watcher fires one settle delay after a write (`test_assetwatcher`, injected clock), the dispatch reaches the owners that hold the path (fakes), and a real lavapipe device reads an edited PNG, an edited mesh and an edited HDRI again after an invalidation (`test_device`). It never ran the editor with a person saving a file | V5 |
| **The watcher's per-frame CPU on the two laptops** (780M and RTX 3060) | The cloud box has one CPU class. It measured the `Asset Watch` row on that CPU (V4 has the numbers) and counted the stats exactly; milliseconds on a laptop are the owner's | V4 |
| **NTFS and real writers**: a large file copied in, a tool that truncates then writes, a tool that writes to a temporary name and renames, antivirus holding a handle | The cloud's file system is ext4 or overlay on Linux. The settle rule is the one `HotReloadEngine` already trusts for the plugin and `test_assetwatcher` drives it with an injected stat that grows, shrinks and returns; nothing here ran a real slow writer, and NTFS may report a stale size or time until the handle closes | V6 |
| **MSVC**, a **Debug** build with the CRT's asserts and the checked STL, and the `<filesystem>` of MSVC (`last_write_time`'s clock, `file_size` of a folder) | Nothing here was built with MSVC. The new code walks maps and vectors and uses `std::regex` in the lint | V1 |
| **`test_device` on a real GPU and under the validation layers and synchronization validation**; the HDRI re-read's timing there | The cloud's device is lavapipe and its tree without the layers (the `validation` step has them; its numbers are in the table above where it ran) | V3 |
| **Both games**: Penumbra's virtual texture keys at its scale, Magic Portals' overlay opt-in, and their own suites against this engine | Neither repository is on the cloud box (and neither may be edited). Both claims in UPGRADING are the card's reading of them | V7, V8 |
| **The editor's wiring in `SupersonicApp::Run`**: the callback's three scene answers, the sweep's four triggers (first frame, every eighth, a scene load, a drag-drop ending), the saved hook, the Texture Import panel's hook | No suite RUNS the windowed loop's watcher block. `test_simdriver` reads the loop's source text (`testTheEditorsAssetWatchingIsWiredTheWayTheCardSays`, 19 checks: the callback's three answers, the four triggers, the saved hook, the panel's hook, the `HasUnsavedEdits` argument, the announcement that keeps the status line out of a playing world; ten mutants of it are killed), which holds the spelling and the order and never that the editor does it; the live editor was run by hand on lavapipe (the log lines are in the table above, and `editor_touch.sh` in V2 (b) runs it twice on a scene that is playing) but with nobody dragging a file or saving a scene | V5 |
| **A drag-drop ending as a sweep trigger** (`ImGui::GetDragDropPayload` going from set to null) | Needs a mouse | V5 |
| **Windows Defender, OneDrive and network folders**: whether a file under a synced folder reports a size and time that settle | None here | V6 |
| **A native OS watcher** (`ReadDirectoryChangesW`, inotify) | Not built: the card's open question is answered "not now", the poll is the design | V9 |
| **LeakSanitizer and AddressSanitizer** over the new code | No sanitizer tree was built (the orchestrator's gate) | the orchestrator's `tools/check.sh asan` |

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 98 entries pass; `test_inputmap` and `test_hotreload` may end Skipped as in the cloud (`test_hotreload` RUNS for a user who cannot write into the plugin folder); `test_assetwatcher` 592, `test_gameruntime` 4114, `test_materials` 492, `test_simdriver` 2015 (2001 with no plugin beside it), `test_assetdatabase` 336, `test_scenemanager` 75 | no platform-conditional code in the new suites; a lower count means a block of cases fell out |
| `test_device` | passes on both GPUs; the HDRI case's log line `Environment slot N: <path> changed on disk and was read again in X ms` with X of the order of a second or more on a CPU convolution (3.5 s on lavapipe for 8x4); the count is the cloud's 164 without the layers, 163 with them, 159 and 158 on the compact scene set (V3); the file's floor is 158 | the three real-file cases read what they wrote |
| `MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo`, `AnimationDemo` replays | the checkpoints above, unchanged, on MSVC and on both CPUs, with the watcher on, and with a watched file touched mid-run (V2) | nothing the watcher does is read by a tick |
| `Asset Watch` row of `[Profiler]` (V4) | **no pass or fail**: record median and worst. The cloud's measurement is in V4: 0.29 to 0.34 ms at 1,001 paths and frames of 22 to 24 ms, which is about 90 stats a frame at about 3 microseconds each, and a worst of 3 to 5 ms on the first frame (the sweep naming 1,001 paths). Expect the median to be (paths x frame time / 0.25 s) x the cost of a stat on YOUR file system, and read the finding in the ratio: a median near 1,001 x that cost on every frame means the interval is 0 somewhere | the poll does 61 to 64 stats a frame at 64 frames a second |
| `[SelfCheck] Watching N asset path(s) for changes.` on a `--frames` run | N is the number of distinct paths; for the V4 scene, 1,001 or 1,002 | one entry per distinct path |
| An edited texture, glTF, `.material` and HDRI in the running editor | within about half a second of the save the scene shows the edit; the log has `[AssetWatcher] <path> changed on disk; reloading.` once per file and for the HDRI the renderer's `Environment slot` line; the HDRI stalls ONE frame for seconds | V5 |
| The open scene edited in another program | clean and not playing: opened again, the status line says so; with unsaved edits (including an edit made in the last few frames, or being made): kept, the status line says so in the warning colour, nothing is lost; **playing: left alone, the LOG says so and the status line does not change** | `DecideOpenSceneChange`, `AnnounceOpenSceneChange`, `HasUnsavedEdits` |
| The editor playing a scene that follows the view, its file saved elsewhere meanwhile | the recording is byte for byte the one made with nobody saving | V2 (b) |
| The editor's own save of the open scene | no `changed on disk` line follows it | `SceneManager::SetSavedHook` |
| A file being written for several seconds | not reloaded until it has held still for 0.1 s, then once | V6 |

## The checklist

Every command is run from the repository root, in PowerShell (Windows) and, where it differs, in Git Bash. A packaged copy of the engine (V3 makes one, as in the S14 handoff) is what every capture below runs: it has no editor panels. The editor steps (V5) run the editor itself.

### V1: Build and every suite, MSVC (once), and `test_hotreload` as a user who cannot write to the plugin folder

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Git Bash is the same. Expect zero warnings and 98 entries in each configuration (the counts of the expectations table). **A Debug run matters here:** MSVC's CRT asserts and the checked STL are on, and the lint's reader walks a string with an index and `std::regex`. An abort is a finding. `test_assetwatcher` writes real files under `%TEMP%\supersonic_test_assetwatcher` and sets a file's write time with `std::filesystem::last_write_time`; a failure of its real-file cases (`testAFileStillBeingWrittenDoesNotFire`, `testTheDefaultStatAndListAreTheFileSystemsAndAreDeterministic`) that the injected-clock cases do not share is the Windows file system's to explain: say what its `last_write_time` resolution is.
One case has a bound in wall-clock time: `testThePureArithmeticOfTheCostModelHoldsItsBits` asserts that `AssetWatcher::Backoff` with an interval of 0 returns in under a second (the loop it replaces took seconds). A machine so loaded that a microsecond call takes a second is the only way it fails.

### V2: The tick did not move, with the watcher on (MSVC Release, and both laptops' CPUs)

```
pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
bash tools/check.sh replay        # Git Bash or Linux; all the pins, with their corrupted-checkpoint controls
```

Expect the checkpoints unchanged and every corrupted-checkpoint control caught at its tick. **Then the one the cloud ran by hand:** a recording made while files are touched. In a packaged game (V3's copy) with the watcher on:

```
C:\scratch\s31pack\SupersonicEngine.exe --hidden --frames 400 --fixed-step --scene assets/scenes/MainScene.scene --record C:\scratch\plain.replay
# in a second terminal, while it runs: (Get-Item assets\textures\uv_grid.png).LastWriteTime = Get-Date    (Git Bash: touch assets/textures/uv_grid.png)
C:\scratch\s31pack\SupersonicEngine.exe --hidden --frames 400 --fixed-step --scene assets/scenes/MainScene.scene --record C:\scratch\touched.replay
```

`--frames 400` of a hidden run is short, so touch the file in a loop (`1..50 | % { (Get-Item ...).LastWriteTime = Get-Date; Start-Sleep -Milliseconds 20 }`) started just before the second run. Expect `checkpoint` lines of the two recordings identical (the cloud's: eight checkpoints, `0:4b4f6070b2b09b25 60:d6a63d7ced40b341 120:a2a03d74d31e2069 180:146038be260a03e0 240:a325a94796efdb26 300:eca73bcf5b8df64a 360:02babd28be093457 400:3978f55a6b89a743`), and the touched run's log to hold `changed on disk; reloading.` lines. **A hash that differs between the two is the most important finding there is.** (The recordings differ in two per-tick `view` lines the editor makes; a packaged game has none.)

**V2 (b), the editor, added by the review pass.** A packaged game has no status line, so the leg above cannot show the one defect the review found: in the editor, a scene that reads the viewport (`CameraFollowDemo`: its camera rig follows the view) hashed differently when its own file was saved while it played, because the editor said so in its status line, a row above the viewport. The recipe is a file of this hand-off, [`2026-12-19-s31-local-handoff-files/editor_touch.sh`](2026-12-19-s31-local-handoff-files/editor_touch.sh); it runs the editor itself (`--hidden`, `--fixed-step`, `--window 1280x720`, `--scene` of a copy, `--record`), with the copy's time moved every 0.4 s in the second run. Git Bash:

```
bash docs/planning/2026-12-19-s31-local-handoff-files/editor_touch.sh build/Release/SupersonicEngine.exe assets/scenes/CameraFollowDemo.scene C:/scratch/etouch-plain 0 240
bash docs/planning/2026-12-19-s31-local-handoff-files/editor_touch.sh build/Release/SupersonicEngine.exe assets/scenes/CameraFollowDemo.scene C:/scratch/etouch-touched 1 240
cmp C:/scratch/etouch-plain.replay C:/scratch/etouch-touched.replay
```

PowerShell has no form of the script; run the engine twice with the same arguments (`--hidden --frames 240 --fixed-step --window 1280x720 --scene <a copy of the scene> --record <file>`) and, in a second terminal for the second run, `1..200 | % { (Get-Item <the copy>).LastWriteTime = Get-Date; Start-Sleep -Milliseconds 400 }`, then `fc.exe /b plain.replay touched.replay`. Delete `imgui.ini` first: the viewport follows the editor's layout, so the checkpoints are a same-machine value and **the expectation is that the two recordings are equal, not a number**. The script makes ONE copy of the scene for both runs (the recording names the scene in its second line, so two temporary copies would differ in that line alone). Expect `cmp` to print nothing, both runs to exit 0, and the touched run's log to hold `changed on disk while it is playing; the playing scene is left alone`. The cloud's values at the closing tip, with `imgui.ini` deleted, are `0:b086263be8971b01 60:33f74599eea8c857 120:a7939fdbd8d7e154 180:5ec126fd8a1d1939 240:0b4a0f11d8246bd1` for both (with the layout an earlier editor run had left in `imgui.ini`, `60:30be6ef17a955e36 120:12383aa8e9166162 240:e4cc65976c398534`: ticks 0 and 180 read the same under both layouts); before the fix the touched run read `60:3851e45023813975 120:532db1106b2d50df 240:0a0f23e88bf60491` and its `view` line from tick 6 had a viewport 23 rows shorter. **A difference between the two recordings is the most important finding there is.**

### V3: `test_device` and the HDRI re-read on a real GPU, then under the validation layers (both laptops, the PC)

```
ctest --test-dir build -C Release -R test_device --output-on-failure -V
```

Expect `test_device: N checks, 0 failures` (the cloud's N on lavapipe: 164 with no layers, 163 with them, 159 with no layers and `SUPERSONIC_TEST_COMPACT_SCENE=1`, 158 with both; **the compact scene set draws no sky and no lit surface, so the HDRI case's three colour checks are not made there**, and its other checks, the renderer's answers and the timing line, are; a GPU that is NOT on the compact set should reach 163 or 164, and one that is should reach 158 or 159; the floor in the file is 158. The HDRI case also writes a garbled `.hdr` over a file the slot has built from and requires the cubes to be kept and the log to say so) and, in the log, one line `[VulkanRenderer] Environment slot 0: ... changed on disk and was read again in X ms` per HDRI case. **Record X for each GPU.** Then with the layers (`VK_LAYER_PATH`, `-DSUPERSONIC_ENABLE_VALIDATION=ON`), plain and with `$env:VK_LAYER_VALIDATE_SYNC = "1"`: expect `validation: active, 0 error(s) reported` and the same count. The new device case builds a texture, a mesh and an environment cube from files it writes, invalidates each and reads them again: a new path through the renderer's registries on a real driver.
Make the packaged copy once (as the S14 handoff's V3: `SupersonicEngine.exe`, the `*.dll`, a `game.manifest` of `{"Game": true, "Title": "S31"}` in `C:\scratch\s31pack`) for the steps below.

### V4: What the watcher costs per frame (both laptops, once; the number is the finding)

The cloud measured the `Asset Watch` row on its own CPU for the scene below (see the table at the end of this step). The laptops' are the ones the card asks for. Make a scene with 1,000 distinct watched files (the generator is the one the cloud used; it writes 1,000 copies of a 4x4 PNG and a scene that names each):

```
python docs/planning/2026-12-19-s31-local-handoff-files/make_many_textures.py 1000 C:\scratch\s31many\tex C:\scratch\s31many\many.scene
python docs/planning/2026-12-19-s31-local-handoff-files/make_many_textures.py 1000 C:\scratch\s31many\tex C:\scratch\s31many\many-invisible.scene invisible
```

The second form switches every quad but one off (`Visible: false`): the 1,000 textures are still read, named by the scene and watched, and the frame draws one quad, so the frame is short and the row is not lost in a rasteriser's time. Run the packaged copy from the repository root, three times each, and read the end of the log:

```
C:\scratch\s31pack\SupersonicEngine.exe --hidden --no-audio --fixed-step --frames 600 --window 640x360 --max-fps 64 --scene C:\scratch\s31many\many-invisible.scene
```

Read `[SelfCheck] Watching N asset path(s)` (1,001 on the cloud: the 1,000 textures and the one prefab `assets/prefabs` holds), the `[Profiler]` row **`Asset Watch`** (the poll's median, and the sweep's worst, which is the first frame), and the line `Frame limit 64 Hz: 600 frames in ... mean ... ms` (a mean over 15.6 ms means the limiter did not bind and the poll visited proportionally more paths per frame: the number of stats a frame is 1,001 x frame time / 0.25 s). **Record both numbers and the GPU, the CPU and the disk (an SSD, a network share and an antivirus-watched folder differ by orders of magnitude here: a stat is a system call).** What the cloud measured, for the comparison (GCC 13.3, Release, lavapipe under Xvfb, an overlay file system, one run of 600 frames each):

| Scene | Frame (mean) | `Asset Watch` median (worst) | Notes |
|---|---|---|---|
| 1,001 visible quads, `--window 1280x720`, no limiter | about 110 ms (lavapipe draws all of them) | 1.012 ms (3.28 ms on frame 229) | the poll visits about 440 paths a frame at this frame time, so about 2.3 microseconds a stat |
| `many-invisible`, `--window 640x360 --max-fps 64`, run 1 | 23.9 ms | 0.287 ms (4.80 ms on frame 1) | about 90 stats a frame, about 3.2 microseconds a stat |
| the same, run 2 | 22.4 ms | 0.294 ms (3.06 ms on frame 1) | |
| the same, run 3 | 22.0 ms | 0.342 ms (2.85 ms on frame 2) | |

Read it as a rate and not as a frame cost: 1,000 paths at four looks a second are 4,000 stats a second, whatever the frame; at 60 Hz that is 67 stats a frame, about 0.2 ms on this box. **What it replaced** polled every path every frame: 1,000 stats a frame at the same cost per stat, about 3 ms of a 16.7 ms frame. **Measured here, on the same binary and scene** (a throwaway build in which an environment variable set `AssetWatcher::Options{0, 0, 0}`, which is documented as the poll this class was, every path on every `Poll`; the switch was removed again and is in no commit; three runs of each, alternating, on a box other builds were also using, so the frames are long):

| Cadence | Frame (mean) | `Asset Watch` median |
|---|---|---|
| every path every poll (the old behaviour), runs 1 to 3 | 53.0, 42.6, 25.6 ms | 2.31, 2.04, 2.07 ms (1,001 stats a frame, about 2 microseconds each) |
| the shipped cadence, runs 1 to 3 | 49.3, 46.6, 30.9 ms | 0.55, 0.54, 0.36 ms (about 120 to 200 stats a frame at these long frames) |

The shipped cadence is 4 to 6 times cheaper at frames this long and about 15 times at 60 Hz (67 stats against 1,001: the cost of the old poll does not depend on the frame; the cost of the new one is proportional to it).

**Measured against the real Wave 3 poll, not a switch of this binary** (the closing pass: `9be84c5` in a second worktree with `docs/planning/2026-12-19-s31-local-handoff-files/asset-watch-zone-on-9be84c5.patch` applied, which adds ONLY the `Asset Watch` zone around the old poll and the old per-frame `Watch` loop, so that the old build has the row to read. The cloud applied it and built `SupersonicEngine` from it with `SUPERSONIC_WERROR=ON`, exit 0, so the patch applies and compiles on GCC 13.3. Both engines packaged, `many-invisible`, `--hidden --no-audio --fixed-step --frames 600 --window 640x360 --max-fps 64`, three rounds interleaved base then new on a quieter box than the table above, each log `Watching 1001 asset path(s)`):

| Engine | Frame (mean), rounds 1 to 3 | `Asset Watch` median (worst), rounds 1 to 3 |
|---|---|---|
| `9be84c5` plus the zone patch (the Wave 3 poll: every path every frame) | 16.5, 16.0, 15.9 ms | 1.088 (1.95), 0.972 (1.92), 1.031 (6.22) ms: 1,001 stats a frame at about 1 microsecond each |
| this branch | 15.8, 15.8, 15.6 ms | 0.170 (1.89), 0.164 (2.11), 0.187 (1.92) ms |

About 6 times cheaper at 64 frames a second on this box (and the worst frame is the same: the sweep's first look at 1,001 paths costs what the old poll cost on one frame, which is why it is paced and then not repeated). The medians are the cost of a stat on THIS file system; a laptop's NTFS behind a filter driver multiplies both rows, and the ratio is the finding. To make the "before" row on a laptop: check `9be84c5` out in a second worktree, `git apply docs/planning/2026-12-19-s31-local-handoff-files/asset-watch-zone-on-9be84c5.patch`, build `SupersonicEngine` Release, package it as above and run the same line; the `Asset Watch` row of THAT build is the old poll. Logs: `/home/user/w4-evidence/S31/v4-base-vs-new-*.log` on the cloud box (outside git). **On a laptop with an SSD and Windows' Defender, expect the per-stat figure to be higher** (NTFS metadata through a filter driver) **and the ratio to hold**: at 60 Hz the median is about 67 stats a frame times the cost of a stat you measure (the old poll was 1,001 times it); a median that grows with the frame time is the interval doing its work, and one that does NOT (a constant 1,001 stats a frame, about 2 ms here) would mean `Options::interval` is 0 somewhere. A second pass with a path that is not a file (rename a texture on disk so the watched path stats as absent, 500 of them): each should cost five stats and then one in four seconds, so the row falls over the first seconds of the run and stays down.

### V5: The editor, hands on (both laptops)

Open the repository in the editor (not the packaged copy), `assets/scenes/MainScene.scene`, and watch the log pane or the terminal. In each case save from the program you really use, not by copying a file over:

1. **A texture.** Save over `assets/textures/uv_grid.png` from your paint program, with a visible change. Expect the surface to show it within about half a second, one `changed on disk; reloading.` line, and no half-drawn texture. **Then its `.meta`:** open the Texture Import panel for it, change the filter and apply: the picture reloads once, and a SECOND `changed on disk` line for the `.meta` must NOT follow (the engine's own write is acknowledged). Edit the `.meta` in a text editor instead: the picture reloads once with the new setting.
2. **A glTF** (an animated one if there is one): re-export over the file. The mesh and, for a rig, the clips are replaced; the collision shape built from it (`ConvexHullCache`) follows, so draw colliders (View > Debug Draw) and compare with the picture.
3. **A `.material`** asset: edit a colour in a text editor or in the editor's material panel and save; every entity naming it changes colour.
4. **An HDRI** that the scene or a reflection probe names: save over it. **Expect one frame to stall for seconds** (the convolution) and the renderer's `Environment slot N: <path> changed on disk and was read again in X ms` line; the sky and the probe's reflections show the new picture afterwards; a file that will not read keeps the old cubes (**save a truncated `.hdr` over it, then a good one**: the scene's lighting must not drop to the hemisphere between the two, and the good save must be read). Record X.
5. **A new prefab:** copy a `.prefab` into `assets/prefabs` while the editor runs, then spawn it by path (a script's `spawnPrefab`, or the Create menu if it lists prefabs): it is found without a restart. Edit an existing prefab: the next spawn is the edited one.
6. **The open scene edited elsewhere.** (a) Clean: edit and save the scene's file in a text editor: it is opened again, the status line says `... changed on disk: opened again.`, the selection and the undo stack are reset. (b) Make an edit in the editor (do not save), then save the file elsewhere: nothing changes, the status line (orange) says the unsaved edits are kept, the log has the warning. **Do it twice: once after waiting a second, and once saving the file elsewhere within a second of the edit, and once while still dragging a gizmo** (the editor's dirty flag is set by a look every eighth frame and not while a drag is in flight; `EditorLayer::HasUnsavedEdits` is asked at that moment, so the edit must not be lost in any of the three). (c) Press Play, save the file elsewhere: the playing scene is left alone and the LOG says so (`changed on disk while it is playing`); **the status line does not change** (it would move the viewport). Stop, and open the scene again by hand to take the new file.
7. **The editor's own save.** Ctrl+S on the open scene: no `changed on disk` line follows within a second or two. Save As to another name and back: the same.
8. **The sweep's other triggers.** Drag a texture from the content browser onto a component's picture box (the end of an ImGui drag-drop asks for a sweep, so the new path is watched within a frame; without it, within eight frames), then edit that texture: it reloads. Load another scene (File > Open): the paths of the new scene are watched (`[SelfCheck] Watching N` is for `--frames` runs only; edit one of the new scene's textures instead).

Say which of these took longer than a second to show, and which showed nothing. A texture that shows nothing is the most important finding of this step.

### V6: Real writers on NTFS (the PC and one laptop)

The settle rule is "two looks a tenth of a second apart saw the same time and a size over zero". Try the writers it is for, each against a watched texture in the running editor (V5's) and read the log:

1. **A slow copy of a large file** over a watched path (`Copy-Item big.png assets\textures\uv_grid.png` for a file of a few hundred megabytes, or one written by `1..50 | % { Add-Content ... ; Start-Sleep -Milliseconds 200 }`): expect NO `changed on disk` line while it grows and ONE a fraction of a second after it stops. A line per step is a finding (the settle rule did not hold on NTFS).
2. **A writer that truncates first** (`Set-Content` of an empty string, then a second later the real contents): the empty file never settles, so expect no reload at the empty moment and one at the end.
3. **A tool that writes `name.tmp` and renames over the target**: the rename is one change. Expect one reload.
4. **A cloud-synced or network folder** (OneDrive, a share) if the project is ever kept in one: say whether an edit is seen at all, and how late.
5. **Antivirus or a tool holding the file open for write while it is read**: the failed decode used to stay cached against the key until the next change; now a stat that fails or a size that moves keeps the change pending. A decode failure in the log followed by a good reload is acceptable; a texture that stays broken after the last write is a finding.

### V7: Penumbra and Magic Portals, by reading and one run each (an agent with those checkouts)

Neither repository is on the cloud box. For each, with the engine pinned to this tip:

- **Penumbra** (pin 1a05128) turns the watcher on for desktop players, and its texture keys (`penumbra:<variant>:<path>`) are virtual. Run its game for a minute with `[SelfCheck]`-style output (or the `Asset Watch` row) and expect the row to FALL over the first seconds and stay down: each virtual key is looked at five times (0.25, 0.5, 1, 2 and 4 seconds apart) and then once in four seconds, so after about eight seconds the median is the cost of the real files only, and the keys cost one stat in four seconds each; before this change each such key cost a stat per frame for ever. `grep -rn "assetWatching\|AssetWatcher" game/` to find what it sets and calls; **an owner of an `AssetWatcher` of its own** (a test that polled it every frame and expected a fire on the next poll) now needs a quarter of a second of polls (UPGRADING's Fallout).
- **Magic Portals** (pin 1fc77be): its players run with the watcher off; attended runs have it on, and its overlay stays unwatched (730 lightmaps). If a person edits a lightmap and expects it to reload, the game's `main` sets `GameManifest::assetWatchOverlays = true`; try it once and read the `Asset Watch` median with it on (730 paths at 4 looks a second is about 2,900 stats a second, 46 a frame at 64 frames a second; **record what it is**, and whether the median is still small against the frame).

### V8: Both games' suites against this engine (an agent with those checkouts)

Build each against this tip and run every suite; expect every verdict and count unchanged. The two suites of the engine that polled the watcher and now poll a quarter of a second of frames (`test_materials`, `test_inputmap`) are the pattern to look for in a game's own: `grep -ln "AssetWatcher\|Poll()" tests/*.cpp`. A suite that fails because a change no longer fires on the very next poll is the documented migration (UPGRADING: poll on a clock of your own with `AssetWatcher::SetClock`), not a defect.

### V9: What is not built, for the owner to rank

A native OS watcher (inotify, `ReadDirectoryChangesW`), so that a change costs nothing until it happens; `Watch` never forgets a path (a long editor session keeps every path it ever named, each now one stat per 0.25 s, the Bulk tier aside); a writer that touches a file for ever never settles and never fires (by design); `AssetDatabase::Import` writes a `.meta` in three cases (a hash it REFRESHED, an identity it ADOPTED from an orphaned sidecar, one it MINTED) and the watcher sees each as a change to that texture's `.meta`, so every texture whose sidecar was just written reloads once (editor, once per Import; the engine's own write through the Texture Import panel is acknowledged and does not); a glTF's INTERNAL textures and a game manifest's paths are not rows of the table and are not watched (the card's table says why); a texture whose decode fails keeps the fallback until the next good save, per owner (pre-existing); `EditorLayer::SetScriptHostInfo` also writes a "Script plugin reloaded" status line from a wall-clock event, and a status line is a row of the editor's bottom bar, so the same hazard as the asset line had before the review, from a wall-clock event (a plugin rebuild); it is the review pass's reading of the code, not a measurement, it is unchanged by this item, and it is yours to say whether it matters (a recording made in the editor across a plugin rebuild is the case to look at); the HDRI reload is seconds of work on the frame thread, logged and not removed (a threaded convolution is the fix); the drag-drop trigger reads ImGui's payload, and a path set another way is caught by the eighth-frame sweep; `SceneManager::RequestNew` sets the current path to `kDefaultScene`, so a "new scene" watches that file; a panel's path spelling and a component's can be two spellings of one file, which reloads it twice. None of these is a check; say which one hurt first.

## Outcome

*(empty: to be filled in by the verifying agent)*

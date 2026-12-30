# Local verification handoff: additive scenes, loaders safe off the main thread, a level read ahead (X4, steps 1 to 6), 19 December 2026

**Read this first if you are the agent asked to verify X4 on the owner's PC and laptops.**
It says what X4 changed, what the cloud session has and has not checked, what it could not implement or test at all, and what to run, in order, with the result each step should give
written down *before* the run. It is a document of the same kind as the others in this directory ([2026-12-19-s19-local-handoff.md](2026-12-19-s19-local-handoff.md),
[2026-12-18-s27-local-handoff.md](2026-12-18-s27-local-handoff.md), [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) and the ones they list). Their Rules and recipes apply here
unchanged and are not repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you can find; run each executable once
(Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card X4](2026-11-27-plan/cards/X4.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 4 lane E, on branch `wave4/e`, on top of `8583321` (the Wave 4 round 1 tip).
**The code to verify** is the tip of that branch at which this file exists. **Nobody has looked at any of it on a real GPU, watched a level change on a real window, heard a clip decode
on a worker, built it with MSVC, or run it in a game: the cloud has no GPU, no eyes, no sound card, no MSVC and no game that loads a scene through the manager.** A software device's
texture upload is a copy, so the one thing X4 exists to remove, a hitch, cannot be shown here at all; the cloud can show that the decodes leave the main thread (below) and that nothing a
run records depends on how fast they do. Everything below that says "look", "watch" or "listen" is the part that is yours.

| Commit | What |
|---|---|
| `206cc2d` | the card |
| `75c10d3` | step 1: a scene opened beside the open one and taken away again (`SceneManager::{RequestAdditive, RequestUnload}`, `SceneMember`, `LoadedScenes`, the replay file's `load <tick> additive <id> <path>` and `unload <tick> <id>` lines), the new suite `test_sceneload` |
| `8c0ce2c` | step 2: the loaders are safe off the main thread (`AssetDatabase` under a lock, `ScopedLoadContext`, `JobSystem::Submit` and `JobHandle`, the decoders' open lock, the audit of the vendored decoders) |
| `0b685f2` | steps 3 to 5: the decode cache (`AssetPrefetch`), the registries taking a decode, the upload budget (`SceneManager::PrewarmStep`), `SceneManager::Prepare` and its answers, `TickScope`, `JobSystem::Dispatch` returning a handle, the new suite `test_assetprefetch`, `spawn_bench`'s sixth measurement |
| the closing commit | step 6: the mutation pass and the cases its survivors asked for, `tests/level_change_host.cpp`, the card's As built, the tracker row and this file |
| `b3b83cc` to `186691d` (fifteen commits) | **the review pass of 20 December** (nineteen findings of two independent reviewers; the card's "Review and fix pass" says what each was and what was done): a handle's wait runs only its own work, `lost` and one batch key per path in `Progress`, `TextureRegistry::Prewarm`, the glTF extraction written through `AtomicFile`, the documents' corrections, `tools/verify-prefetch-host.sh` and its leg of `tools/check.sh frames`, the cases its 45 mutants and seven statement sweeps asked for, and the mutation record in `docs/planning/2026-12-19-x4-mutants/` |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the other records in this directory this is a dated snapshot: append your results to the
Outcome at the foot, on a branch (`local-verification-x4`), and do not edit the sections above it.

## What X4 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has four X4 entries (steps 5, 3 and 4, 2 and 1, newest first). In short:

- **Neither live game loads a scene through `SceneManager`, so both are expected to see nothing** (the card's own search; the repositories are not on the cloud box, so it was not re-run and the word is "expected", read from the engine). Every call below is new and nothing is on until a game makes it.
- **A second scene beside the first** (`RequestAdditive(path, id)`, `RequestUnload(id)`): the primary scene alone owns physics, environment, rendering, the clock and the random streams; an additive file brings entities, each marked `SceneMember{id}`; an unload destroys exactly them. A recording of a run that used neither is the file it was, byte for byte.
- **A level read ahead.** `SceneManager::Prepare("assets/scenes/Level2.scene")` parses the file with the real loader, asks the decode cache for every picture, glTF model and clip it names (workers decode them), and returns; `Progress` and `IsPrepared` feed a loading bar from outside a tick; `RequestLoad` then swaps as ever. A swap that arrives before the workers are done waits for them and is applied by the same call, so **the load happens at the tick that asked for it whatever the decoders did**; nothing here is in a hash or a recording.
- **Uploads stay on the main thread** and `SceneManager::PrewarmStep(maxUploads)` bounds how many a frame does (the app calls it with two): a texture or model the cache holds ready is uploaded a few at a time as the frames go by, so the swap finds it already on the device. The per-upload `waitIdle` is still there (the card's open question: left, and the measurement below is what would decide to take it out).
- **The cache is OFF in the library** and the app switches it on unless the run is `--hidden`, `--headless` or `--replay` (`LaunchOptions::wantsPrefetch()`): no capture, replay or headless run depends on a worker's timing.
- **One signature changed on purpose and one was found:** `JobSystem::Dispatch` returns a `JobHandle` (a caller that ignores the result is unaffected), because a glTF decoded on a worker reached `MeshData::computeTangents`, which called the pool-wide `JobSystem::Wait()`, which waits for the job that is waiting. `computeTangents`, `TerrainGenerator` and `ParticleSystem` now wait for their own dispatch. **This is the one edit in this item that touches code a game's frame already ran** (terrain and particles), and it is on the list below (L3).
- **No ABI minor.** The script ABI stays 14.16, the context 208 bytes and 19 pointers (14.17 is unspent: S20 took no minor).

**Values that moved on purpose: none.** `MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after, `TimeStutter`
`6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`, `RandomWalk` `f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`, `SignalDemo`
`6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`, `AnimationDemo` `3740b5914b8c3b26 7d5a48786bb87b20 6b512592ded1e53d ae041befe60bf23f`, `LevelSwitchReplace`
`778181e9889a5038 2ba59b0c53c171dd 8c21c6666af3c9ab 1404df547295f773` and `LevelSwitchSwitch` `3ad44278a1ca074e b0f8d495dddec4eb adcf7618ebd2a6e1 6c61ab72550d04e9` are as they were, as are the corpus traces and the bench's four
checksums. Seven recordings of the cloud, made before the item and again after each step, are byte for byte equal.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb unless a line says otherwise, at the closing tree where a row says so. The logs are under `/home/user/w4-evidence/X4/`
on the cloud box and are not in git.

| Gate | Result |
|---|---|
| Every new case failed first | each step's cases against a stub with the final signatures (or the HEAD source), the output kept in `/home/user/w4-evidence/X4/`: step 1 `test_sceneload` 148 checks and 65 failures; step 2 `test_assetdatabase` 361 checks and 13 failures, `test_jobs` failing at its first handle case and then hanging against a `Submit` that never ran the task (exit 124); steps 3 to 5 `test_assetprefetch` 11 failures and then SIGSEGV (exit 139), `test_jobs` 2 failures and then abort 134 against a `Dispatch` handle that was already done, `test_device` 14 failures against a stub cache, `test_sceneload` 17 failures and then a hang (exit 124) against a stub cache and 25 failures and a hang against a stub `Prepare`, `test_launchoptions` not compiling against the HEAD `LaunchOptions.hpp`, and the real run that hung on the glTF decoded on a worker (exit 124, the backtrace kept). **The cases of step 6 failed first as the mutants that asked for them** (`results/mutants-first.tsv` against `results/mutants-final.tsv` in the mutants folder) |
| WERROR build of every target (GCC 13.3, Release) | exit 0, no warning (the last step of the closing tree; `level_change_host` included) |
| `ctest`, the whole tree, `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1` under `xvfb-run -a` | 101 entries, **100% passed, 0 failed**; Skipped by their own lines: `test_json`, `test_inputmap`, `test_savegame`, `test_hotreload`. `test_assetprefetch` 203, `test_sceneload` 381, `test_jobs` 96, `test_assetdatabase` 365, `test_gltf` 371, `test_replay` 3098, `test_simdriver` 2124 with the plugin (2110 without), `test_launchoptions` 6557, `test_scenemanager` 531, `test_device` 208 plain, 203 with `SUPERSONIC_TEST_COMPACT_SCENE=1`, 208 with `SUPERSONIC_TEST_VULKAN_1_0=1` (no validation layers in this tree), all at the tip of the review pass |
| `tools/check.sh docs` | exit 0 (99 suites, the table of suites, the badge, the named paths, the tick's twenty steps, the shader pin and the golden tables) |
| `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` | exit 0: 15 pinned lines reproduced as pinned (`MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo`, `AnimationDemo`, `CameraFollowDemo`, `LevelSwitchReplace`, `LevelSwitchSwitch`, K9 to K12 and their variants), both corrupted-checkpoint controls caught at their ticks, the stall, hold and seed probes held |
| The seven recordings, by `SupersonicHeadless`, 180 frames | byte for byte equal to the ones made at `8583321` before the item, for GCC's binary and for Clang's: MainScene `146038be260a03e0`, TimeStutter `ca98dbe68e95102f`, RandomWalk `aaa6b04ec8e48823`, SignalDemo `92bb440d1eb04573`, AnimationDemo `ae041befe60bf23f`, LevelSwitchReplace `1404df547295f773`, LevelSwitchSwitch `6c61ab72550d04e9` |
| The simulation corpus (`verify-sim-corpus.sh compare --base /home/user/corpus-base-w1 --files trace,recording.replay,exit`) | every file of every line identical to the base: 29 lines, 70 files, and the two runs of this build byte-identical |
| `tools/check.sh headless` | exit 0: the pins through `SupersonicHeadless`, the two-process leg, the exit-code table and the link check with every control held (`SceneManager.hpp` does not include `AssetPrefetch.hpp`; only `SceneManager.cpp` does) |
| `tools/check.sh options` | exit 0: the tests and the plugin off, `SupersonicHeadless` there, and a game's view of the engine (`tests/subproject`) including the control that must fail |
| `tools/check.sh frames` | exit 0 (a scene rendered twice, a subtree switched off, the failed starts and the startup paths, `--headless` handed to the app refused, `--no-audio`, the UI fonts) |
| `tools/fixtures.py diff` against the Wave 3 tip's engine (`/home/user/gate4/build-check/release/SupersonicEngine`) | 11 of 11 fixtures identical |
| Clang 18.1.3, `-Werror`, `build-check/clang` | 250 steps, exit 0, no warning: `test_jobs`, `test_assetdatabase`, `test_assetprefetch`, `test_sceneload`, `test_simdriver`, `test_launchoptions`, `test_replay`, `test_scenemanager`, `test_device`, `level_change_host`, `SupersonicHeadless`, `sim_trace_headless`, `GameScripts` (and so the engine library, which they link); every suite reports exactly GCC's count and passes (`test_device` under Xvfb and lavapipe, 194). **At the review pass's tree (20 December):** 277 steps, exit 0, 0 warnings, every target; `test_jobs` 96, `test_sceneload` 381, `test_gltf` 371, `test_assetdatabase` 365, `test_assetprefetch` 203, `test_simdriver` 2124, `test_launchoptions` 6557, `test_replay` 3098, `test_scenemanager` 531 and `test_device` 208 plain, 203 compact, 208 with Vulkan 1.0: GCC's counts exactly |
| TSan (`-fsanitize=thread`, RelWithDebInfo, GCC 13.3, a tree with no `-Werror`) | at the closing tree of 19 December: `test_jobs`, `test_assetdatabase`, `test_assetprefetch`, `test_sceneload`, `test_layerstack`, `test_scripts`, `test_assetwatcher`, `test_log`, `test_mixer` and `test_audio`, exit 0, no ThreadSanitizer report, `halt_on_error=1`. At the review pass's tree (20 December): `test_jobs` 96, `test_assetprefetch` 203, `test_sceneload`, `test_gltf` 371 and `test_assetdatabase` 365, three runs each, exit 0, no report; and the two mutants that only TSan can tell (`stats()` and `size()` without the lock) exit 66 with the new `test_assetdatabase` case and 0 with the old one. `test_device` was not built under TSan |
| The mutation pass | the first pass (19 December): 79 hand-written mutants of steps 3 to 5, 75 killed and 4 argued equivalent, **and no statement sweep and no mutant of steps 1 and 2**. The review pass (20 December) mutated steps 1 and 2 and the fixes: **45 mutants, 42 killed, 3 survivors** (two killed under ThreadSanitizer only, one argued unobservable: no golden of a world holding an additive scene exists) and **seven statement-deletion sweeps** (205 candidates, 74 killed, 114 deletions that do not compile, 17 survivors on the first run, each killed by a case or argued: two equivalent in `SceneManager.cpp`, one in `GltfLoader.cpp`, `AssetVersion::Migrate` in the additive path unobservable today, and `GltfLoader.cpp` line 200, the rename over an open file, **not testable on Linux: L10 below** ) |
| `spawn_bench`, the sixth block | one run, GCC 13.3, a shared four-core box: 24 pictures and 4 clips decoded when asked for take 48.11 ms of the main thread; prepared on 3 workers it pays 2.18 ms for `Prepare`, 0.60 ms for the swap and 1.24 ms for the takes (4.02 ms), and the decodes are ready 33.50 ms after the call. S19's numbers (Replace 0.46 ms, Switch 2.35 ms) are as they were. A same-machine record, never asserted |
| `level_change_host`, one run each, Xvfb and lavapipe, 1280 x 720, 420 frames | it runs and exits 0 with and without `Prepare` (`SUPERSONIC_LEVEL_HOST_PREPARE=0` and `1`): cold, the frame the level appeared in took 704.8 ms, then 170.6 223.4 144.6 169.7 175.2; prepared (30 decodes asked for, 25 taken, 0 of them waited for, 6 misses), 241.7 then 228.0 162.4 187.5 155.6 183.0. **This shows that the host works, and that the frame of the swap is shorter when the level was prepared on a software rasteriser whose frames are 150 to 250 ms; it says nothing about a GPU's hitch** (the medians, 165.7 and 182.7 ms, are lavapipe's drawing, and the two runs shared a box with other work). The logs are `host/level-host-prepare{0,1}.log` |
| `git status -- assets/shaders` | empty (no GLSL, no `.spv`, no shader lock row) |

Not run, and why: `tools/check.sh validation` (it builds a second tree with the layers; the device suites ran with no layers and `test_device`'s floor is derived), `tools/check.sh speed` and `bench` (nothing under physics or transforms or a counted system changed; `physics_bench`'s four checksums are therefore not re-measured, and no suite reads them), `tools/check.sh corpus` (the compare above is the windowed trace host against the base; the headless-against-windowed `modes` run was not repeated), the full `tools/check.sh tsan` (a targeted subset ran instead, above), an AddressSanitizer tree (the box's disk), `test_device` under TSan, MSVC, a real GPU, a sound device, either game (Penumbra `1a05128` and Magic Portals `1fc77be` are not on this machine: read from the engine, not run).

## What the cloud could not implement or test

- **A hitch.** The cloud's device is lavapipe, whose upload is a CPU copy; no frame time measured here says anything about a GPU. What was measured is the main thread's decode time (`spawn_bench`, below) and that the uploads are counted and bounded.
- **MSVC.** `AudioClip.cpp`'s `startMediaFoundation` now runs its start-up under `std::call_once` (step 2; the file's Windows branch is not compiled on Linux), `JobSystem::Dispatch`'s new return type reaches `MeshData.hpp`, `TerrainGenerator.cpp` and `ParticleSystem.cpp`, and the review pass added `TextureRegistry::Prewarm`, the owner filter of `JobHandle::Wait` (`JobSystem.cpp`) and `GltfLoader.cpp`'s use of `AtomicFile`. Nothing was compiled by MSVC; Clang 18 compiled everything else.
- **A rename over a file another process has open (Windows).** The glTF extraction is written to a sibling and renamed over its final name (`AtomicFile`, review pass). On Linux a rename over a file a decoder has open succeeds; on Windows it can be refused, and the loader then answers with the file that is there (the reuse test, `GltfLoader.cpp`, the line after `Commit`). The statement sweep deleted that line and no test here can notice, because the case needs the refusal: this is **L10**.
- **A clip decoded on a worker through Media Foundation.** The repository has no .mp3, .ogg or .flac fixture, so the cloud decoded only WAV on workers; the vendored decoders were audited for mutable globals (the card's As built has the grep), and `TSan` ran the suites that start threads (step 2, a subset, see the card), but the Windows MP3 path is a read of the code and not a run.
- **The validation layers around `test_device`'s new case.** The cloud built the plain tree and ran the device suite plain, with `SUPERSONIC_TEST_COMPACT_SCENE=1` and with `SUPERSONIC_TEST_VULKAN_1_0=1`, all with no layers; the floor (202) is derived (the layers take one off the compact leg's 203), not measured under the validation tree.
- **A person watching.** No eyes were available; `tests/level_change_host.cpp` was written so that yours can be.
- **Both games** (Penumbra `1a05128`, Magic Portals `1fc77be`): not on the cloud box. Read from the engine, not run.
- **An AddressSanitizer run** (not built, by the box's disk) and **a full `tools/check.sh tsan`** (a targeted subset of the suites, with a TSan tree that had no `-Werror`: see the card).

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | every entry passes (`test_hotreload` RUNS for a user who cannot write into the plugin folder; `test_inputmap` may end Skipped as in the cloud); `test_assetprefetch` 203, `test_sceneload` 381, `test_jobs` 96, `test_assetdatabase` 365, `test_gltf` 371, `test_replay` 3098, `test_simdriver` 2124 (2110 with no plugin beside the binary, which is its floor), `test_launchoptions` 6557, `test_device` 208 plain (203 with the compact scene, 208 with Vulkan 1.0, and one fewer in each under the layers; its floor is 202) | the counts are the cloud's; a platform may differ only in a Skipped leg, never a failure |
| The seven pinned replays | the checkpoints in `tools/check.sh` (`PIN_*`), unchanged, on MSVC and on both CPUs | nothing the item added is in a tick of a scene that does not call it |
| `test_assetprefetch` on Windows | passes, with its glTF cases on a worker (it runs from the repository root: `assets/models/embedded_textures.glb` is read) | the decoders are the same code |
| `spawn_bench`, the sixth block | the main thread pays several times less with the level prepared than decoding at the swap; the cloud's numbers are below | the decode moves to workers; on a laptop with a real GPU the uploads are not in either column |
| `level_change_host`, prepared against cold, at the defaults | the frames around the change are shorter prepared; a person sees no stall prepared and a stall cold | what the item is for. If it is the other way round, that is the most important thing to bring back |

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

Expect zero warnings and every entry passing in each configuration, with the counts of the table above. **What a failure means:** a compile error in `AudioClip.cpp` is the `std::call_once` start-up of `startMediaFoundation` (step 2: say which line); one in `MeshData.hpp`, `TerrainGenerator.cpp`
or `ParticleSystem.cpp` is the `JobHandle` returned by `JobSystem::Dispatch`; `test_assetprefetch` failing on its first glTF case is a working directory that is not the repository root (the suite is registered with it, so a hand-run from another folder is the likely cause). A `test_assetprefetch` or `test_sceneload` that HANGS
(the 300-second timeout) is the finding of this item that matters most on another platform: bring back which case and the thread dump.

### L2: The replay pins, the corpus and the bench checksums, on each machine

```
pwsh tools/verify-replay.ps1 -Headless -Config Release -ExePath build\Release\SupersonicHeadless.exe -Scene assets/scenes/MainScene.scene -Frames 180 -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
pwsh tools/verify-replay.ps1 -Headless -Config Release -ExePath build\Release\SupersonicHeadless.exe -Scene assets/scenes/LevelSwitchSwitch.scene -Frames 180 -ExpectCheckpoints "0:3ad44278a1ca074e,60:b0f8d495dddec4eb,120:adcf7618ebd2a6e1,180:6c61ab72550d04e9"
```

```
SUPERSONIC_REQUIRE_DISPLAY=1 bash tools/check.sh replay
```

(`verify-replay.ps1` is written and has not been run; `tools/verify-replay.sh` is the form that has run.) Expect every pinned line to reproduce with both corrupted-checkpoint controls caught, as in the cloud. The other pins (`PIN_TIMESTUTTER`, `PIN_RANDOMWALK`, `PIN_SIGNALDEMO`, `PIN_ANIMATIONDEMO`, `PIN_LEVELSWITCH_REPLACE`) the same way.
**What a failure means:** a pin that differs on a machine where it matched in the cloud is a bug in the tick or an arithmetic difference on that compiler; X4 changes no code on a scene's tick path except `const TickScope tickScope;`, the first statement of `SimulationDriver::Simulate` (a thread-local counter), and the `load-break` statement is untouched. Bring back the first tick that differs.

### L3: Terrain and particles, because `JobSystem::Dispatch` changed under them (both laptops, Windows)

`MeshData::computeTangents`, `TerrainGenerator` (vertices, then indices) and `ParticleSystem` (one dispatch for each emitter that has particles in motion) used to call the pool-wide `JobSystem::Wait()` after a `Dispatch`; each now waits for its own dispatch's handle. Run the editor on a scene with a terrain and one with particles:

```
build\Debug\SupersonicEngine.exe --frames 300 --fixed-step --scene assets/scenes/MainScene.scene --screenshot main.png
```

and a scene of your own with a terrain component and a particle emitter, looking at both for a missing or half-built terrain, particles that stand still or flicker, or a stall at the first frame. Expect no difference from the commit before `0b685f2` (`git worktree add ..\x4-before 8c0ce2c`, built and run the same way): the terrain's geometry, the particles' motion. **What a failure means:** terrain with holes or particles that appear one frame late is a handle that was done early on Windows (`JobSystem::Dispatch`'s last group stores `done` with a release; the wait helps run only the queued groups of its own dispatch while it waits, since the review pass; a handle that never finishes there is a group no thread ran: a hang, not a hole); say which.

### L4: `test_device` on a real GPU, and under the validation layers (both laptops)

```
SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_VALIDATION=1 ctest --test-dir build -C Release -L device --output-on-failure
```

and the same with `SUPERSONIC_TEST_COMPACT_SCENE=1` and `VK_LAYER_VALIDATE_SYNC=1` set in turn (the `tools/check.sh validation` step does it all with the layers proven loaded; on Windows, set the variables by hand). Expect every device case to pass, including `testAPrefetchedPictureAndModelAreInstalledAsThoseReadOnTheMainThreadAre` and `testAPrefetchedPictureTheDeviceRefusesKeepsTheConsumersOwnFallback` (the review pass's: a picture one pixel wider than THAT device's own `maxImageDimension2D` (the case reads the limit, so a 32768 limit writes a 32769 x 1 PNG) is left to the consumer's own fallback), and the `validation: active, 0 error(s) reported` line. **Write down the count `test_device` prints in each configuration**: its floor in `TEST_MAIN` is 202 on the cloud's reasoning (208 plain, 203 compact and 208 with Vulkan 1.0 there, with no layers, and the layers take one off), and the validation tree was not built in the cloud. A count under 202 under the layers is a floor to correct with the number you measured, in a commit of its own (never by skipping the case). **What a failure means:** a picture installed from a decode that differs from one decoded on the main thread, on a real driver, is the prefetch path's pixel handling (`FixAlphaBorder` runs on the taken buffer as on stb_image's): bring back which texel.

### L5: What a level change costs on the main thread, in milliseconds (both laptops: the 780M and the RTX 3060)

```
cmake -B build-bench -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_BUILD_BENCHMARKS=ON
cmake --build build-bench --config Release --target spawn_bench
build-bench\tools\bench\Release\spawn_bench.exe
```

Expect the last block, "a level's decodes (X4)", to print the main thread's decode time at the swap several times larger than what Prepare, the swap and the takes cost it. The cloud's (GCC 13.3, a shared four-core box, three workers, no GPU upload in either column):

```
  decoded when asked for, on the main thread (what the registries did):      48.11 ms   (28 of 28 taken)
  prepared on 3 workers: Prepare (the staging parse and the requests):        2.18 ms
                         until every decode was ready (wall clock):          33.50 ms   (off the main thread)
                         the swap, with the batch ready:                      0.60 ms
                         the takes the registries make instead of decoding:   1.24 ms   (28 of 28 taken)
  so the main thread pays 4.02 ms (Prepare, swap and takes) where it paid 48.11 ms
```

The S19 numbers above it (a Replace 0.46 ms, a Switch 2.35 ms) are unchanged. **What it means:** a laptop whose prepared column is not clearly below its cold column, or whose "until every decode was ready" is longer than the cold decode (workers starved by the machine, or the box's job system set to one worker), is a finding to report with the numbers. It is a timing and nothing asserts it.

### L6: Eyes: a person watching a level change on a real window (both laptops)

This is the check the card asked for and the cloud cannot make. `level_change_host` (built with the suites, run by none) runs MainScene, writes a second level of MainScene's world and a field of cubes, each with a 1024 x 1024 picture of noise of its own (24 of them, uncompressed, so decoding is real work), and asks for it 240 ticks in, with the level read ahead from tick 60 or not.

```
cmake --build build --config Release --target level_change_host
set SUPERSONIC_LEVEL_HOST_PREPARE=0
build\Release\level_change_host.exe --scene assets/scenes/MainScene.scene --frames 420 --fixed-step --window 1280x720
set SUPERSONIC_LEVEL_HOST_PREPARE=1
build\Release\level_change_host.exe --scene assets/scenes/MainScene.scene --frames 420 --fixed-step --window 1280x720
```

(Git Bash: `SUPERSONIC_LEVEL_HOST_PREPARE=0 build/Release/level_change_host.exe ...`.) WATCH the window at about four seconds in. Expect the cold run to stall visibly at the level change (the window freezes for a fraction of a second while 24 pictures are read and uploaded) and the prepared run to change level with no stall you can see, the cubes appearing with their pictures; and the `[LevelHost]` block each prints at the end to show the same: the frame the new level appeared in (`the new level appeared in frame N; the frames from there: ... ms`) several times shorter prepared, and `decode cache: ... taken ...` showing the prepared run took its pictures where the cold run requested none. **The numbers the line should hold, measured in the review pass on lavapipe by varying the picture count (`SUPERSONIC_LEVEL_HOST_SIZE=64`): `N` pictures give `N + 6` decodes asked for, `N + 1` taken, 0 waited for, 6 misses, 3 shared requests and 0 failed decodes held** (24 pictures: `30 requested, 25 taken (0 waited for), 6 misses, 3 shared requests, 0 failed decodes held`; 4 pictures: `10 requested, 5 taken`). The first version of this step said "24 pictures, so 24 taken": that was never measured, and 24 taken is wrong (25). The six requests beyond the pictures and the one take beyond them did not change with the picture count at 4 and 24; what they are was not itemised, so read the line as "consistent with N + 6 and N + 1" and bring back a different relation, with the picture count you used. The cold run says `0 requested, 0 taken`. The logs are `f11-level-host-24-pictures-64px.txt` and `f11-level-host-4-pictures-64px.txt` in the cloud's evidence folder, not in git. Then
try `SUPERSONIC_LEVEL_HOST_PICTURES=4` and `=64`, `SUPERSONIC_LEVEL_HOST_SIZE=512` and `=2048`, and say at which size you can no longer see a difference either way. And try `SUPERSONIC_LEVEL_HOST_CLIP=<path of an .mp3 or .ogg of your own>` on Windows (the clip then decodes on a worker through Media Foundation on the prepared run): expect `[AudioEngine] Loaded <the file>` and `0 failed decodes held`.
**What a failure means:** a prepared run that stalls as the cold one does is the uploads: `PrewarmStep(2)` installs two a frame and the swap finds the rest not ready (the frame times AFTER the change would then show the stall spread over several frames, not one); say how long the spread is, and whether the picture moved once the level was in. A prepared run that is slower in total is what the card's open question about the per-upload `waitIdle` is for: report the numbers and do not change the budget on the spot. A crash is a finding of the first order: bring back the stack.

### L7: Sound (one laptop, with a sound device)

`test_audio`, `test_mixer`, `test_activation` and `test_audiowake` run on a machine with a sound device that the cloud lacks (`test_activation`'s device-watching leg Skips there). Expect them to pass; X4 touched `AudioEngine::LoadClip` only to take a finished decode where it decoded and to `Forget` on `UnloadClip`. Play MainScene in the editor for a minute and listen for the ambient clip: unchanged.

### L8: The games (Magic Portals and Penumbra)

Neither is on the cloud box. Run each game's suites against this branch's engine (the engine submodule at the tip of `wave4/e`) and bring back every test that moved and why. Expected: none move (neither calls a new function; the asset database's lock is uncontended on one thread; `JobSystem::Dispatch`'s return value is ignored by every caller the engine has, and none of theirs is known to look at it). A game that built the `SceneManager` by copy would not compile (the copy constructor is deleted in step 5); none is known to.

### L9: The decode cache's windowed path, as a script (both laptops, Windows; added by the review pass)

`SupersonicApp` switches the cache on for a run that is not `--hidden`, `--replay` or `--headless`, and every other gate in the repository runs the app with it off or the headless host, which has no registries. `tools/verify-prefetch-host.sh` is the one gate that runs the windowed app with the cache on: it copies `level_change_host` beside a `game.manifest` that says `"Game": true`, runs it twice as a packaged game from the repository root (a window, 240 frames, `--fixed-step`, 64 x 64 pictures, 4 of them), prepared and cold, and holds three things. It opens a real window for about a minute.

```
cmake --build build --config Release --target level_change_host
bash tools/verify-prefetch-host.sh --exe build/Release/level_change_host.exe
```

PowerShell has no form of its own (the script is bash, and so is `tools/check.sh frames`, which runs it): in PowerShell, `& "C:\Program Files\Git\bin\bash.exe" tools/verify-prefetch-host.sh --exe build/Release/level_change_host.exe` from the repository root. On Linux or macOS the same line with `build/level_change_host` (or wherever the build put it). Expect exit 0 and, in the cloud's words, `ok (1) PREPARED: decode cache: 10 requested, 5 taken (0 waited for), 6 misses, 3 shared requests, 0 failed decodes held`, `ok (2) COLD: decode cache: 0 requested, 0 taken (0 waited for), 10 misses, 0 shared requests, 0 failed decodes held`, `ok (3) the last frame is the same file with the cache on and off` (102,788 bytes on lavapipe; **your size will differ, and what is held is that the two files are byte for byte equal and no smaller than 20,000 bytes**), then `ok controls: ...` and `verify-prefetch-host: the decode cache's windowed path holds`. Exit 77 is NOT CHECKED (no window): not a pass.
**What a failure means:** (1) failing is the cache not taking what `Prepare` asked for (the installers not registered, or `PrewarmStep` not called) or a failed decode held; (2) failing is the cache on in a run that should not have it; (3) failing is the headline: **the cache on draws a different last frame than the cache off**, which on a GPU would be a texel the prefetch path handled differently (alpha border, sRGB, a refused picture's fallback). Bring back both PNGs. The script was written for Git Bash and Linux; **its `.exe` handling (the packaged copy keeps the `.exe` suffix) has not run on Windows**, so a failure at the very start (the copy not found, or the program not starting) is a finding about the script and not the engine.

### L10: Windows: a glTF extraction while another loader holds the file, and the clips (one laptop)

Two things the cloud could not run, both in code the review pass touched.

1. **`AtomicFile`'s rename over a file another loader has open** (`GltfLoader.cpp`, the line after `Commit`: `if (extractionIsCurrent()) return ...`). Load a model with an embedded base-colour image (`assets/models/embedded_textures.glb`) from two threads at once on Windows, or simply twice in a row from an editor session with the first load's picture still open. Expect both loads to succeed, one extraction under `cache/gltf/`, whole (open it), and **no `[GltfLoader]` error line**; a refused rename is answered by the file that is there and is not an error. Windows can refuse the rename where Linux does not; a statement sweep deleted that answer and nothing here noticed. **What a failure means:** a load that fails with a rename error is the answer missing or wrong on Windows (`extractionIsCurrent` false for a file that is there): bring back the log lines.
2. **A clip decoded on a worker through Media Foundation** (`startMediaFoundation`'s `std::call_once`, MSVC only; and the vendored OGG, MP3 and FLAC decoders on a worker, for which the repository has no fixture): `SUPERSONIC_LEVEL_HOST_CLIP=<path of an .mp3, .ogg or .flac of your own>` with `SUPERSONIC_LEVEL_HOST_PREPARE=1` (L6 has it). Expect `[AudioEngine] Loaded <the file>` and `0 failed decodes held`.

## Outcome

(empty: to be filled in by the verifying agent, on a branch (`local-verification-x4`).)

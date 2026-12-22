# Local verification handoff: terrain from a heightmap (S25, steps 1 to 6), 21 December 2026

**Read this first if you are the agent asked to verify S25 on the owner's PC and laptops.**
It says what S25 changed, what the cloud session has and has not checked, what it could not implement or test at all, and what to run, in order, with the result each step should give
written down *before* the run. It is a document of the same kind as the others in this directory ([2026-12-13-s14-local-handoff.md](2026-12-13-s14-local-handoff.md),
[2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) and the ones they list). Their Rules and recipes apply here unchanged and are not repeated: a failing check is a finding
and never a number to re-pin; a moved value in a game is the most important thing you can find; run each executable once (Smart App Control); absolute paths for screenshots; record each
machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch (`local-verification-s25`), not `main`.

The work is [card S25](2026-11-27-plan/cards/S25.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 5 lane B, on branch `wave5/b`, on top of `7073b2c`.
**The code to verify** is the tip of that branch at which this file exists. **Nobody has looked at any of it on a real screen, on a real GPU, on MSVC or on a second CPU: the cloud renders on Mesa
lavapipe, has no display, no eyes and one kind of processor, and everything below that says "look", "click" or "compare" is the part that is yours.** The commits:

| Commit | What |
|---|---|
| `79451db` | the card |
| `68af8d5` | step 1: the procedural terrain's heights are DetMath's sine and cosine and not libm's (`TerrainGenerator::SampleHeight`), `Heightfield::Build` refuses a height that is not finite. **The one step that moves recorded values** (below) |
| `3143eae` | step 2: the decoder (`HeightmapImage`, `Heightmap::{FormatOfPath, DecodePng, DecodeRaw16, Load, HeightOf, ToHeights, ContentHash}`), three fixtures, `tools/make_heightmap.py`, the suite `test_heightmap` (the hundredth) |
| `8182e01` | step 3: `HeightfieldColliderComponent::sourcePath`, `HeightfieldCache` reads a file once and shares it across scales, the codec key `Source`, an `AssetRefs` row, `AssetReload::Targets::InvalidateHeightmap`, a fold in `StateHash` for a collider that names a file |
| `29c5aca` | step 4: the `Heightmap` mesh primitive (`HeightmapTerrainSystem`: `Bake`, `ChangeKey`, `Sync`), the render system's hook, one device case in `test_device` |
| `d526e73` | step 5: the editor (Create Heightmap Terrain, the collider's Source row, the content browser's `.r16` and `.raw`), `Heightmap::InferSquareSide`, the two laptop scenes `tests/fixtures/heightmap/terrain_1025.scene` and `terrain_2049.scene` |
| the closing commit | step 6: the mutants' folder (tools, patches, a README with every mutant and what caught it), the tests the mutation pass asked for, ARCHITECTURE and README, the card's As built, the tracker row and this file |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the other records in this directory this is a dated snapshot: append your results to the
Outcome at the foot, on a branch, and do not edit the sections above it.

## What S25 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has five S25 entries (steps 5, 4, 3, 2 and 1, newest first). In short:

- **A terrain can be read from a file.** A heightfield collider with a `Source` (a 16-bit or 8-bit grayscale PNG, or a raw little-endian 16-bit file whose size is the collider's Width and Depth, exactly `2 x Width x Depth` bytes) collides with the file's
  heights, white being exactly `HeightScale` tall. The file is decoded once, on first use, in the step or the hash that first needs it, and kept; a hot reload drops it.
- **A mesh draws it.** A `MeshComponent` with the `Heightmap` primitive on the same entity draws the grid the solver collides with, vertex for vertex. A grid over 1,050,625 vertices (1025 x 1025) is refused with a sentence and not drawn;
  `HeightmapMeshSettings::maxVertices` is the game's way to raise it on purpose, and the engine has no scene key or flag for it.
- **The state hash folds the file's content** (not its path) for a collider that names one, so a replay made on one file and run on another diverges at the first checkpoint. A world with no sourced terrain hashes as it did.
- **No value pinned before this item moved.** Step 1 moved the heights of a procedural terrain by the last bit on a platform whose libm rounds differently, and the two terrain trails this item added were pinned under the new expression: see "Values that moved" below.
- **Not done, by decision:** chunked rendering and LOD, splat layers, sculpting, holes, float raw files, EXR, a non-uniform terrain scale in the solver (the inspector and the log warn; the collider documents it).
- **Neither live game uses a terrain** (the card's search; the repositories are not on the cloud box, so it was not re-run): Penumbra (pin `1a05128`) and Magic Portals (pin `1fc77be`) are expected to see no change, with one thing to read:
  the step-1 move changes the heights of a PROCEDURAL terrain by at most the last bit on a platform whose libm rounds differently from DetMath, and a game with a procedural terrain and a recorded replay would see it.

## Values that moved, on purpose

Step 1 changed the expression behind a procedural terrain's heights from `std::sin`/`std::cos` to `DetMath::sin`/`DetMath::cos`. Of the **65,537 integer and half-integer coordinates in [-16384, 16384], 1,730** differ
between libm's `sinf` or `cosf` and DetMath's (a one-dimensional scan, `python3 tools/terrain_ref.py --scan`), and a grid of heights moves where one of its coordinates is one of those, by the last bit or two: 0 of 4,096 heights
at the default 64 x 64, 26 of 4,225 at 65 x 65, 414 of 66,049 at 257 x 257, 11,632 of 1,050,625 at 1025 x 1025 (glibc 2.39; another C runtime's numbers are its own). The two procedural-terrain body trails of `test_determinism`
are new in this item and were pinned under DetMath; the values they had under libm are recorded for comparison:

| Trail | Old (libm) | New (DetMath) |
|---|---|---|
| A, first value | recorded in the step-1 commit message | `7101345926145991440` |
| A, last value | recorded in the step-1 commit message | `14376397897773844184` |
| B, first value | recorded in the step-1 commit message | `15414599851172616321` |
| B, last value | recorded in the step-1 commit message | `8709631426678592849` |

The complete ten-value trails, old and new, are in the step-1 commit message, in `UPGRADING.md`'s step-1 entry and (the new ones) in `tests/test_determinism.cpp`. **The new values must be the same on MSVC, on Clang and on both laptops' CPUs: that is what DetMath is for, and it is the first thing V1 and V2 show.**
Nothing else moved: the four replay pins, the corpus, the bench's four checksums, the fixtures' pictures.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb unless a line says otherwise. The evidence logs are in `/home/user/w5-evidence/S25/` on the cloud box and are not in git.

| Check | Result | Log |
|---|---|---|
| WERROR Release build of every target | 0 warnings, nothing left to build | `closing-full-build.log` |
| `ctest` over the whole tree with `SUPERSONIC_REQUIRE_DEVICE=1`, `SUPERSONIC_REQUIRE_DISPLAY=1` under `xvfb-run` | 102 entries: 98 passed, 4 Skipped with their reasons (`test_json`, `test_inputmap`, `test_savegame`: no decimal-comma locale; `test_hotreload`: root) | `closing-ctest.log` |
| `test_device` plain, `SUPERSONIC_TEST_COMPACT_SCENE=1`, `SUPERSONIC_TEST_VULKAN_1_0=1` (lavapipe, layers not loaded: a Release tree) | 219, 214 and 219 checks, 0 failures (floor 213) | `closing-device-variants.log` |
| `bash tools/check.sh docs` | exit 0 (counts, badge, table, named paths, tick steps, shader pin, golden tables including `tools/terrain_ref.py` and `tools/make_heightmap.py`) | `closing-docs.log` |
| `SUPERSONIC_REQUIRE_DISPLAY=1 bash tools/check.sh replay` | ran to its end: every pin the step prints (15 `checkpoints are the pinned ones` lines, the same values as step 3's run line for line), 18 `Replay reproduced` lines as in step 3's run, every corrupted-checkpoint control caught at its tick, the stall, hold and seed probes held. **The exit status was not captured** (the step was started in the background): the evidence is the log, which has no failure line | `closing-replay.log` |
| `xvfb-run -a bash tools/verify-sim-corpus.sh compare --base /home/user/corpus-base-w1 --host .../sim_trace_host --files trace,recording.replay,exit` | identical: 29 of 29 lines, 70 files | `closing-corpus.log` |
| `bash tools/check.sh bench` | `stacks d4249878ec95c880`, `queries cbcced82187a528c`, `chains 1742f35dae6322aa`, `triggers 3c82297a7731e98e`, all equal, its five controls failed as they must | `closing-bench.log` |
| Clang 18.1.3 Release tree with `SUPERSONIC_WERROR=ON` (own folder, deleted after): `SupersonicEngine`, `test_heightmap`, `test_heightfield`, `test_determinism`, `test_assetwatcher`, `test_undo`, `test_serialize`, `test_device`, `test_replay` | 0 warnings; the same counts as GCC on every suite (at the closing: 640, 222, 646, 599, 595, 1527, 3098, 219 under lavapipe; the review pass's Clang run is its own row below); **the two terrain trails are the new values under Clang as under GCC** | `closing-clang-*.log` |
| `bash tools/check.sh options` | exit and last lines as before: tests and plugin OFF, `SupersonicHeadless` there with MainScene's pin, the subproject leg and its controls held | `closing-options.log` |
| `bash tools/check.sh frames` | held, including the decode cache's windowed path and the startup-path legs; no failure line | `closing-frames.log` |
| `python3 tools/fixtures.py diff --base /home/user/gate4/build-check/release/SupersonicEngine --new .../SupersonicEngine` | 11 of 11 fixtures identical (nothing a scene draws moved) | `closing-fixtures-diff.log` |
| `git status -- assets/shaders` | empty (no shader, no `.spv`) | |
| Mutation pass and statement sweep (`docs/planning/2026-12-21-s25-mutants/`) | at the closing: 66 mutants: 61 caught, 5 equivalent argued; 59 deletions: 54 caught, 5 equivalent argued; eleven findings each answered with a test; `test_heightmap` 640. After the review pass (below): 90 mutants: 85 caught, 5 equivalent argued; 68 deletions: 63 caught, 5 equivalent argued; one more finding (M85), answered | `mutants-final.log`, `sweep-final.log`, `review-mutants.log`, `review-sweep.log` |
| Failing first | every new case was run against a stub or the old code before the change; the logs of each step (`stepN-red*.log`) | `/home/user/w5-evidence/S25/` |
| **Review pass (22 December 2026), the whole tree** | `ninja` of every target, `SUPERSONIC_WERROR=ON`, no warning; `ctest` 102 of 102 passed with `SUPERSONIC_REQUIRE_DEVICE=1` and `SUPERSONIC_REQUIRE_DISPLAY=1` under Xvfb (the same four Skipped); `test_heightmap` 1107 checks (floor 1107), the other suites as above | `review-ctest.log` |
| Review pass: `bash tools/check.sh docs`, `SUPERSONIC_REQUIRE_DISPLAY=1 bash tools/check.sh replay`, the corpus compare | docs exit 0; replay exit 0 (15 pinned-checkpoint lines, 18 `Replay reproduced` lines, every control caught); the corpus 29 of 29 lines and 70 files identical to the base, the two runs of the build byte-identical | `review-docs.log`, `review-replay.log`, `review-corpus.log` |
| Review pass: the two laptop scenes, headless, with the maps generated by `tools/make_heightmap.py` | `terrain_1025` `hash=249cc6f88693a3e2` and `terrain_2049` `hash=6cc115ad9ed469b6`, the values in the table above (the fixes moved no hash) | |
| Review pass: Clang 18.1.3 Release, `SUPERSONIC_WERROR=ON`, a tree of its own outside the repository (`SupersonicCore` and thirteen suites) | 0 warnings; `test_heightmap` 1107, `test_heightfield` 222, `test_determinism` 646, `test_assetwatcher` 599, `test_undo` 595, `test_serialize` 1527, `test_replay` 3098, `test_debugdraw` 360, `test_physics` 1552, `test_queries` 3405, `test_shapecast` 27868, `test_collideredit` 16175, `test_activation` 268, `test_device` 219 under lavapipe (all 0 failures) | `review-clang-build.log` |
| Review pass: `SUPERSONIC_REQUIRE_DISPLAY=1 bash tools/check.sh frames` and `python3 tools/fixtures.py diff` against the gate-4 engine | frames exit 0 (every leg and control held, the decode cache's windowed path included); the fixtures diff 11 of 11 identical (no fixture holds a terrain: this says the engine draws what it drew, not that a heightmap terrain draws the same, which `test_device`'s case and V4 hold) | `review-frames.log`, `review-fixtures-diff.log` |
| Review pass: mutation pass and sweep | 90 mutants and 68 deletions, described above | `review-mutants.log`, `review-mutants-M85.log`, `review-sweep.log`, `review-sweep-S61.log` |
| Review pass: failing first | each fix's new cases were run against the old code first and failed: `review-nan-red.log` (4 failures), `review-cache-red.log` (16), `review-rawlen-red.log` (3), `review-png-red.log` (19), `review-cgbi-red.log` (1), each followed by its `-green.log` | `/home/user/w5-evidence/S25/` |

**Not run by the cloud for the closing tree:** `tools/check.sh speed` (no count can move: no speed scene has a terrain and S25 adds nothing to `[Counts]` or `[Sim]`), `tools/check.sh validation` and `fixtures` (no validation tree was built: the device case ran with the layers NOT loaded, so V6 is where it meets them), `tools/check.sh headless`, `asan` and `tsan` (no sanitizer tree: the disk). One unexplained line to keep an eye on: the Vulkan 1.0 leg of `test_device` once printed `219 checks, 1 failures` at step 4 with no failing line captured, while other lanes were building; twelve more runs of it, loaded and idle, were clean, and so was this one.

## What the cloud could not implement or test

| What | Why the cloud could not | Step |
|---|---|---|
| **How the terrain LOOKS on a real screen**: the shading, the normals' lighting, the winding (no back-faced half), seams, the horizon, the balls resting on it | Lavapipe is a software rasteriser and the agent has no eyes beyond one capture of the 1025 scene at 960 x 540 (a hill field filling the lower picture, a ridge at the horizon, five balls above it: that is all it can say). The suites read the vertices and the indices, so WHERE a vertex lands is checked and HOW it looks is not | V4 |
| **A 1025 x 1025 upload on an integrated and a discrete GPU**: upload time, GPU memory, frame time with the terrain on screen | No such GPUs. The mesh is 1,050,625 vertices of 80 bytes (84,050,000 bytes) and 2,097,152 triangles (25,165,824 bytes of indices), about 109 MB, and lavapipe uploaded it without complaint (one `[MeshRegistry] Uploaded 'heightmap:2' (1050625 vertices, 2097152 triangles)` line); its milliseconds are a software rasteriser's and are quoted nowhere | V5 |
| **A 2049 x 2049 map DRAWN** | The mesh cap (1,050,625 vertices) refuses it with a sentence, and the engine has no scene key, flag or manifest entry that raises `HeightmapMeshSettings::maxVertices`: a game does it in its own code. The shipped `terrain_2049.scene` therefore loads the 2049 x 2049 COLLIDER (decode, grid, 16.8 MB, the hash) and says the refusal once. A draw of it needs a host that raises the cap, which is not in this repository: NOT DONE, and not claimable from the cloud | V5 |
| **MSVC**, a **Debug** build with the CRT's asserts and the checked STL, and `test_hotreload` as a user who cannot write into the plugin folder | Nothing was built with MSVC, and the cloud runs as root, so `test_hotreload` ends Skipped by design. The new code indexes vectors (`Bake`'s heights, `DecodeRaw16`'s bytes at `2 * i + 1`) and a checked STL would abort on an off-by-one that a Release build reads past | V1 |
| **The same hashes on a second CPU and a second compiler**: the two terrain trails, the content hashes of the two generated maps, the headless hash of each laptop scene | One machine, one compiler. The conversion is two IEEE operations on exact operands and DetMath is `+ - * /` only, so they should agree; that is a claim and not a result until it has been compared | V1, V2, V3 |
| **A real-GPU `test_device`**, with and without the validation layers | Lavapipe's. The case `testAHeightmapTerrainKeepsItsOwnMeshAndHandsBackWhatItDrawsWithoutOne` holds the real `RenderSystem::SyncResources` hook against the real `MeshRegistry` (it found one real defect in step 4); a real driver may disagree about a 1,050,625-vertex upload | V6 |
| **The editor's controls by hand**: the hierarchy's Create Heightmap Terrain, a file dropped on the Source row, Clear Source, Use N x N, the Heightmap primitive in the Mesh list, the warnings and their buttons | A hidden window has no pointer. What IS held without a window: the decisions (`AdoptSource`, `Summarize`, `InferSquareSide`, the warning text) and a headless frame of the real `InspectorPanel` over each state of the row (`test_heightmap`), which says each state draws what it needs and that a frame nobody touched changes no number; that a drop or a click does the right thing on a real window is not held | V7 |
| **A hot reload of an edited map while the editor runs** (the asset watcher's registration of `.png`, `.r16` and `.raw`) | No suite runs the windowed loop's watcher over a real file edit. `test_assetwatcher` and `test_heightmap` hold the reload owner and the cache's Invalidate on the functions | V7 |
| **A recording made on one machine and replayed on another** on a sourced terrain | One machine. The suites record and replay across a fresh registry and process-equivalent state, and `SupersonicHeadless` reproduces the laptop scene, but no recording has crossed a machine | V8 |
| **Penumbra's and Magic Portals' suites against this engine** | The repositories are not on the cloud box and may not be edited. Neither is expected to move (above) | V9 |
| **LeakSanitizer and AddressSanitizer over the new suites** | No sanitizer tree was built (the orchestrator's gate, and the disk) | the orchestrator's `tools/check.sh asan` |

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 102 entries (100 suites, `test_reporttext`, `test_shaderlock`); `test_json`, `test_inputmap` and `test_savegame` Skipped without a decimal-comma locale and `test_hotreload` Skipped as root, as in the cloud; each touched suite's last line as in V1 | no platform-conditional code in S25's suites |
| the two terrain trails of `test_determinism` | the new values in the step-1 commit message and `UPGRADING.md`, on every compiler and CPU | DetMath is the one sine and cosine, and the sum and the product are float operations on exact operands |
| `MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo` replays | the checkpoints in `AGENTS.md`, unchanged | no pinned scene has a terrain |
| the maps | `python tools/make_heightmap.py generate --size 1025 --out heightmap_out/hills1025` prints `heightmap_out/hills1025.png: 1025 x 1025, 2102503 bytes`, `.r16` 2101250 bytes, `content hash (16-bit) 79db8e487acb0757, range 9989 to 56535`; `--size 2049`: PNG 8399559 bytes, `.r16` 8396802 bytes, `content hash (16-bit) 5f1bfddd89f85b91, range 7430 to 57336` | everything in the tool is integer arithmetic and the PNG's deflate stream is STORED, so the bytes are the same on every machine; md5 of the four files, from the cloud: `5d89e3d91efcb0810b3cef3e7f6979c5` (hills1025.png), `7180b2148a755b565b74b343f1bd4fe6` (hills1025.r16), `bc917a2680a7736af5b5b001ef6edc92` (hills2049.png), `dc16edc56ff1da3de44ef77cf17b9529` (hills2049.r16) |
| `SupersonicHeadless --scene tests/fixtures/heightmap/terrain_1025.scene --frames 240` | `hash=249cc6f88693a3e2 result=ok` | the state hash folds the file's content, and five balls land on the surface the file describes |
| `SupersonicHeadless --scene tests/fixtures/heightmap/terrain_2049.scene --frames 240` | `hash=6cc115ad9ed469b6 result=ok` | the same at 2049 x 2049 (the mesh is refused by the cap; the solver and the hash do not care) |
| the 1025 scene, hidden, packaged, 6 frames, 960 x 540 | a PNG of about 100 KB: a pale green hill field filling the lower two thirds, a horizon ridge, five brown balls above it | what lavapipe drew; the same picture twice |
| the two engine runs' logs | `[MeshRegistry] Uploaded 'heightmap:N' (1050625 vertices, 2097152 triangles).` for 1025; for 2049 one `[HeightmapTerrain] Entity N: a heightmap terrain of 2049 x 2049 (4198401 vertices) is larger than the 1050625 vertices one mesh may have` line and no upload | the cap |

## The checklist

Every command is run from the repository root, in PowerShell (Windows) and, where it differs, in Git Bash. A packaged copy of the engine (V4 makes one) is what every capture below runs: it has no editor panels.

### V1: Build and every suite, MSVC (once), and the numbers each touched suite should print

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Git Bash is the same. Expect zero warnings and 102 entries in each configuration (the Skipped ones named above). The suites S25 touches and the last line each should print (GCC and, where run, Clang agree on all of them; a different count on
MSVC is a finding, a lower one means a block of cases fell out): `test_heightmap` 1107 (new, the hundredth suite; 640 before the review pass), `test_heightfield` 222, `test_determinism` 646, `test_assetwatcher` 599, `test_undo` 595, `test_device` 213 or more (it needs a
device: V6). **A Debug run matters here:** MSVC's CRT asserts and the checked STL are on, and the new code indexes vectors; an abort is a finding. `test_heightmap` writes its files under the system's temporary folder and one case
decodes a 2049 x 2049 file (8 MB; the suite's peak resident size was about 150 MB on the cloud box): a machine with little memory or a read-only temp folder says so in a failure, which is not a finding about the engine.

**The two terrain trails are the point.** `test_determinism`'s procedural-terrain bodies print their ten values per trail on failure; they must be the new values on MSVC. If they are not, the libm is not what moved them and DetMath is: stop and report which compiler and
which flags (`/fp:fast` or contraction would show here first).

### V2: The tick did not move (MSVC Release, and both laptops' CPUs)

```
pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
bash tools/check.sh replay        # Git Bash or Linux; all the pins with their corrupted-checkpoint controls
bash tools/check.sh bench         # Linux or Git Bash with the benchmarks on: physics_bench's four checksums
```

Expect the checkpoints unchanged, every corrupted-checkpoint control caught at its tick and `Replay reproduced N of N`, and the bench's `stacks d4249878ec95c880`, `queries cbcced82187a528c`, `chains 1742f35dae6322aa`, `triggers 3c82297a7731e98e`. If any pin
moved, stop: S25 does not touch the tick or the solver, and a moved pin on one machine only is the most important finding there is.

### V3: The maps, and the same numbers on every machine (both laptops, the PC)

```
python tools/make_heightmap.py generate --size 1025 --out heightmap_out/hills1025
python tools/make_heightmap.py generate --size 2049 --out heightmap_out/hills2049
python tools/make_heightmap.py info heightmap_out/hills1025.png
python tools/make_heightmap.py selftest
build\Release\SupersonicHeadless.exe --scene tests/fixtures/heightmap/terrain_1025.scene --frames 240
build\Release\SupersonicHeadless.exe --scene tests/fixtures/heightmap/terrain_2049.scene --frames 240
```

(`python3` where that is the name; Git Bash `build/Release/SupersonicHeadless.exe`.) The 2049 generation takes about 45 seconds of one core. **Expect** the sizes and content hashes in the table above, `selftest` ending with every control held, and the two headless lines
`hash=249cc6f88693a3e2 result=ok` and `hash=6cc115ad9ed469b6 result=ok` on every machine. **A different content hash from `info` means the file differs (the tool is integer arithmetic: a Python that differs is a finding about the tool); a different headless hash on a file that matches means the engine's reading or the physics differs
between machines, which is the finding this whole step exists to look for.** Record `Get-FileHash -Algorithm MD5 heightmap_out\*.png, heightmap_out\*.r16` (Git Bash `md5sum heightmap_out/*`) beside the numbers. The `heightmap_out/` folder is git-ignored.

### V4: The picture, eyes on (both laptops and the PC)

Make the packaged copy once:

```
New-Item -ItemType Directory -Force C:\scratch\s25pack | Out-Null
Copy-Item build\Release\SupersonicEngine.exe, build\Release\*.dll C:\scratch\s25pack\
Set-Content C:\scratch\s25pack\game.manifest '{"Game": true, "Title": "S25 terrain"}'
```

Git Bash: `mkdir -p /c/scratch/s25pack && cp build/Release/SupersonicEngine.exe build/Release/*.dll /c/scratch/s25pack/ && echo '{"Game": true, "Title": "S25 terrain"}' > /c/scratch/s25pack/game.manifest`. Then:

```
C:\scratch\s25pack\SupersonicEngine.exe --scene tests/fixtures/heightmap/terrain_1025.scene
C:\scratch\s25pack\SupersonicEngine.exe --hidden --frames 120 --fixed-step --window 1280x720 --scene tests/fixtures/heightmap/terrain_1025.scene --screenshot C:\scratch\terrain_1025.png
```

**Look at the window, and at the PNG.** What should be there: a pale green rolling hill field filling the lower part of the picture, its far edge a gentle horizon ridge against a dark grey sky, and five brown balls that fall onto the hills and come to rest ON the
surface (watch them in the live window: not through it, not floating, none rolling off a seam). A finding is anything a person would call wrong: a black or unlit half (the winding), a visible grid or faceting that follows the 1025-sample lattice in a way the shading
should hide, stripes, a seam down the middle, the terrain shifted from where the balls rest (the mesh is at `Heightfield::VertexAt` and the solver is on the same grid: a ball that stops a visible distance above or below the surface is the worst finding there is),
a ball resting differently on the two laptops. Then the same scene at `--window 1920x1080` and `--window 720x1280`, and with the validation layers where you have the SDK (`tools/check.sh validation`).

### V5: What loading a large map costs, per machine (both laptops)

There is no pass or fail here: the numbers are the finding, and the cloud has none worth quoting. On each laptop, with the packaged copy of V4:

```
C:\scratch\s25pack\SupersonicEngine.exe --hidden --fixed-step --frames 300 --window 1280x720 --gpu-timers --scene tests/fixtures/heightmap/terrain_1025.scene
C:\scratch\s25pack\SupersonicEngine.exe --hidden --fixed-step --frames 300 --window 1280x720 --gpu-timers --scene tests/fixtures/heightmap/terrain_2049.scene
C:\scratch\s25pack\SupersonicEngine.exe --hidden --fixed-step --frames 300 --window 1280x720 --gpu-timers --scene assets/scenes/MainScene.scene
```

Record, side by side in the Outcome: the `[Profiler]` block of each (the worst `ResourceSync` is the frame that baked and uploaded the 1025 mesh, and the worst `Physics` is the step that decoded and built the grid; the median is the steady state), the `[Gpu]` block, the wall time of
`SupersonicHeadless --scene tests/fixtures/heightmap/terrain_1025.scene --frames 1` and of the 2049 one (decode plus grid, on one core), and the GPU memory with the 1025 scene running and with `MainScene` running (Task Manager's GPU memory columns, or `nvidia-smi`, or the vendor tool: the mesh should add about 109 MB of
vertex and index buffers, plus the 84 MB staging buffer while it uploads). **Expect** the 1025 scene's median frame time within noise of `MainScene`'s plus the cost of drawing two million triangles once (a discrete GPU should not notice; an integrated one may), a single hitch of tens of milliseconds
on the frame that uploads, and the 2049 run to draw NO terrain, print one `[HeightmapTerrain] ... is larger than the 1050625 vertices one mesh may have` sentence, and still step its balls on the 2049 collider. **A 2049 x 2049 terrain drawn is not
measurable from this repository** (see the table above); if you want the number, raise `HeightmapMeshSettings::maxVertices` in a host of your own and note what you did.

Two more numbers the review pass made worth having (the cloud has one value each, on a file that is the cheapest case): the time `Heightmap::Load` takes for the 1025 PNG and for the 1025 raw file (the cloud: median 6.5 ms and 5.2 ms over nine loads; `SupersonicHeadless --frames 1` includes the whole start), and what the new bound costs a PNG that really is compressed. A PNG is now inflated once to be measured and once by `stb_image` to be read; the cloud's `tools/make_heightmap.py` PNG is stored blocks, so its inflate takes 0.15 ms, and the same pixels deflated at zlib level 6 (what an image editor writes) cost 18.7 ms (1025 x 1025) and 73.6 ms (2049 x 2049) for the extra inflate, and `Load` of the 2049 one took 154 ms against 26 ms for the tool's file and 15 ms for the raw one, measured with another job running on the box. **Expect** a laptop to land in the same range, one pause on the frame that decodes, and note it: the bound is a safety and the cost is the finding. Make a compressed one by opening `heightmap_out/hills2049.png` in an image editor that keeps 16-bit gray and saving it again over `assets/heightmaps/`, then dropping it on the Source row (V7, step 2) and noting how long the viewport pauses against the file the tool made.

### V6: The device suites on a real GPU

```
ctest --test-dir build -C Release -L device --output-on-failure
$env:SUPERSONIC_REQUIRE_DEVICE = "1"; ctest --test-dir build -C Release -L device --output-on-failure
```

(Git Bash: `SUPERSONIC_REQUIRE_DEVICE=1 ctest --test-dir build -C Release -L device --output-on-failure`; the second form fails instead of Skipping when there is no device.) With the SDK and `tools/check.sh validation` also. **Expect** `test_device` and `test_gpupass` to pass, `test_device` printing 219 checks (the lavapipe count; 214 under `SUPERSONIC_TEST_COMPACT_SCENE=1`, 219 under
`SUPERSONIC_TEST_VULKAN_1_0=1`) and, with the layers, `validation: active, 0 error(s) reported`. The case to read is `testAHeightmapTerrainKeepsItsOwnMeshAndHandsBackWhatItDrawsWithoutOne`: a terrain gets its own mesh through the real `RenderSystem::SyncResources`,
and a terrain that is removed or changed hands the renderable back to the resolve loop (the built-in cube). A failure there on a real driver is a finding.

### V7: The editor by hand (the part no cloud run can click)

Run the editor (`build\Release\SupersonicEngine.exe` from the repository root) with the maps from V3, and copy them where the content browser looks (it browses `assets/`):

```
New-Item -ItemType Directory -Force assets\heightmaps | Out-Null
Copy-Item heightmap_out\hills1025.png, heightmap_out\hills1025.r16 assets\heightmaps\
```

Git Bash: `mkdir -p assets/heightmaps && cp heightmap_out/hills1025.png heightmap_out/hills1025.r16 assets/heightmaps/`. **Delete the folder when you are done; do not commit it.** Then, in this order, and write down what each does:

1. **Hierarchy, Create, "Create Heightmap Terrain".** An entity "Heightmap Terrain" with a mountain icon appears at about (0, -2, 0) and a green hill field fills the viewport (the procedural hills, drawn by the `Heightmap` primitive from its own collider). Inspector, Mesh: Primitive reads `Heightmap`. Inspector, Heightfield Collider: the Source row is empty and the line beneath says `Decoded: the procedural field, 64 x 64 samples`. A `Create 3D Terrain` terrain (delete the first, make that one, compare) looks the same. Press Play: a physics body dropped above either rests on it.
2. **Drop a PNG.** In the content browser open `heightmaps`, drag `hills1025.png` onto the Source box. The box takes the path; the note says `A PNG says its own size, so Width and Depth are not used for it.`; Width and Depth grey out; the Decoded line reads `1025 x 1025 samples, content hash 79db8e487acb0757`; the viewport shows the new surface after a pause (the 2 MB PNG decodes and the 1,050,625-vertex mesh uploads once; look for the hitch, it is one frame).
3. **Height Scale.** Drag the slider: the surface and the solid follow it (the mesh rebakes each frame while it moves: a 1025 map will be slow, which is the card's own named risk; write down how slow). Its maximum reads 1000 for a file.
4. **Drop a raw file.** Drag `hills1025.r16` onto the Source box (it has the mountain icon). Width and Depth become 1025 x 1025 and the note says so (`from the file's length (2 x 1025 x 1025 bytes)`). Then type 64 into Width: the Decoded line turns red and says the file could not be read and where to look, a **Use 1025 x 1025 (the file's length)** button appears, and the Console says `a raw heightmap of 64 x 1025 16-bit samples is 131200 bytes and this file is 2101250 (it would be 1025 x 1025)`. The button puts both numbers back.
5. **A file that is not a heightmap.** Drop `uv_grid.png` from `assets/textures/` (a colour picture): the Console says the picture is colour and a heightmap is 8 or 16 bits of gray, and the Decoded line is red. Drop a `.jpg` or a `.wav`: refused, with the extension sentence, and the collider untouched.
6. **Primitive mismatch.** Set the entity's Primitive to `Cube`: a warning says the mesh does not draw the file and a **Draw the file (Primitive: Heightmap)** button restores it. Set the scale to (1, 2, 8): an orange line says the solver uses the largest axis (8) and the terrain you see and the one bodies rest on will not agree. Reset the scale.
7. **Clear Source** returns to the procedural field. **Ctrl+Z** after each step above: write down what undo does (the cloud did not look; the source row is an ordinary path edit and a drop is a path and a size edit).
8. **Save the scene and load it again.** The terrain is the same; the scene file's collider has a `Source` key with the path and a `SourceGuid` beside it only where the asset database knows the file (a `.png` under `assets/` is imported and has one; a `.r16` or `.raw` has none, by design). Open it in a text editor and write down what it holds.
9. **Hot reload.** With the PNG terrain on screen in the editor, regenerate the file with another seed over the asset copy: `python tools/make_heightmap.py generate --size 1025 --seed 2 --out assets/heightmaps/hills1025` (it overwrites `hills1025.png` and `.r16`). Within a second the surface changes with no restart, in the viewport and, in Play, under a body (the asset watcher invalidates the picture and the grids). Then put seed 1 back.

10. **A drag leaves the memory flat (the review pass).** With the 1025 PNG terrain on screen in the editor (not in Play), open Task Manager (or `Get-Process SupersonicEngine`) and write down the working set; drag the Height Scale slider back and forth for a full minute; write it down again. **Expect** the same number within a few tens of megabytes, not 4 MB a frame more: in edit mode nothing Trims, and the mesh sync and the Source row read the cache without keeping a grid. Then press Play for ten seconds and Stop: the number may move (the solver's own grid is held while Play runs) and must not climb with the slider.

**Expect** all of it to work as written. A finding is anything that differs: a crash, a drop that does nothing, a number that does not update, a mesh that does not follow a reload, the surface and the resting body disagreeing, an undo that corrupts the Source, or a stall a person would call a freeze rather than a hitch.

### V8: A recording across machines

On the first laptop:

```
build\Release\SupersonicHeadless.exe --scene tests/fixtures/heightmap/terrain_1025.scene --frames 240 --record C:\scratch\terrain_1025.replay
```

Copy `terrain_1025.replay` and `heightmap_out\hills1025.png` to the other laptop (generate the map there, do not copy it, and compare the md5s), then there:

```
build\Release\SupersonicHeadless.exe --scene tests/fixtures/heightmap/terrain_1025.scene --replay C:\scratch\terrain_1025.replay
```

**Expect** `Replay reproduced 240 of 240 recorded tick(s)` and `hash=249cc6f88693a3e2 result=ok`, each way (record on either, replay on the other). Then replace the other laptop's map with the seed-2 one and replay again: **Expect** `Replay diverged at tick 0` (the first checkpoint, before any step reads a surface). That
divergence is the hash fold doing its job, and it is the one cross-machine statement the cloud could not make.

### V9: The games (optional, when the repositories are at hand)

Neither uses a terrain, so nothing should move. Build each against this engine, run their suites and compare with their own pin's results: any moved value is the most important finding there is, and the step-1 change (a procedural terrain's heights, at most the last bit) is the only one that could do it.

## Outcome

*(empty: to be filled in by the verifying agent)*

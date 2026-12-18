# Local verification handoff: 2D rendering basics (S15, steps 1 to 5), 18 December 2026

**Read this first if you are the agent asked to verify S15 on the owner's PC and laptops.**
It says what S15 changed, what the cloud session has and has not checked, what it could not implement or test at all, and what to run, in order, with the result each step should give
written down *before* the run. It is a document of the same kind as the others in this directory ([2026-12-13-s14-local-handoff.md](2026-12-13-s14-local-handoff.md),
[2026-12-12-s13-local-handoff.md](2026-12-12-s13-local-handoff.md), [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) and the ones they list). Their Rules and recipes apply
here unchanged and are not repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you can find; run each executable once
(Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S15](2026-11-27-plan/cards/S15.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 3 lane A, on branch `wave3/a`, on top of the Wave 2 tip (`58e2008`).
Steps 1 to 5 of the item are built; **step 6 (billboards) is not built** (the orchestrator cut it), and neither are an atlas asset or packer or a tiled nine-slice.
**The code to verify** is the tip of that branch at which this file exists. **Nobody has looked at any of it on a real screen: the cloud has no GPU, no eyes and no second machine,
and everything below that says "look" or "drag" is the part that is yours.** The commits:

| Commit | What |
|---|---|
| `b79ece7` | the card |
| `ffbc608` | step 3: `AssetDatabase::SetTextureSettings`, `ReadTextureSettings`, `IsTexturePath`, `PixelArtPreset`; the editor's `TextureImportPanel`; a click on a texture tile in the Content Browser opens it; `SupersonicApp`'s asset-watcher callback is now a function the editor also holds (`EditorLayer::SetAssetReloadHook`) |
| `03340a2` | steps 1, 2 and 4 (one commit: the three share the test files): `RenderableComponent::{sortLayer, ySort, ySortOffset}`, both draw orders, the codec keys, the Inspector's controls; `NineSliceComponent` and `NineSliceSystem` (new files), `TextureRegistry::PixelSize`, the codec key, the Inspector's Nine Slice section, the scale-gizmo rule |
| `d6550b5` | step 5: what a sprite scene costs, counted (`test_renderplan`; the numbers are in ARCHITECTURE.md 5b and the card) |
| `ce52c70` | the first mutation pass's two survivors get tests (`RenderSystem::YRankOf`; `test_device` runs the real resolve loop over a nine-slice) |
| `f8f6c9a` | **the scale gizmo no longer compounds on a nine-slice** (`NineSliceSystem::ScaleDrag`), and the statement sweep's other survivors get tests |
| `df8d46a` | the 39 mutants and their README, ARCHITECTURE.md 5b, the README |
| `c0d1b35` | the smoke scene `tests/smoke/s15_2d_basics.scene`, the card's As built, the tracker row, UPGRADING's Verified lines and this file |
| `ce17445` to `43c9320` | **the review pass** (two independent reviewers, twelve findings, each re-checked by a probe): the older-engine wording, the setter test's file time, **a nine-slice whose finite numbers overflow a float draws nothing**, **a copied component is baked for its own entity**, **removing the component hands the entity back to the resource loop** (`NineSliceSystem::WatchRemovals`), **the draw gather is `RenderSystem::GatherDraws` and `test_device` runs it**, **the Texture Import panel keeps unapplied edits per texture**, and the tests the review's mutants asked for |
| the commit of this paragraph | the review pass's mutants (`s15r-m40` to `s15r-m74`), the card's review note, the tracker row, UPGRADING, and this file's updates |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the other records in this directory this is a dated snapshot: append your results to the
Outcome at the foot, on a branch (`local-verification-s15`), and do not edit the sections above it.

## What S15 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has three S15 entries (step 4, then steps 1 and 2, then step 3). In short:

- **Neither live game sets any of it** (the repositories are not on the cloud box, so this was read from the card's own search and not re-run). Penumbra (pin `1a05128`) only emplaces `RenderableComponent` and orders by z through its own rank;
  Magic Portals (pin `1fc77be`) copies a picture's `sortKey` onto edge-cover strips, and `sortKey` keeps its meaning. Both replay `UploadRGBA`'s signature, the `TextureRegistry` cache key format and the no-`.meta` defaults; **none of the three changed**.
  A scene that sets none of the new fields draws, saves and hashes exactly as before: the fixtures diff says so in pictures (11 of 11 identical against the pre-change engine, `MainScene` and `AllPasses` included), `test_draworder` says so in orders.
- **A sorting layer** (`sortLayer`, default 0) is the first key of both passes. In the blended pass (sprites with Transparent on) it **overrules depth** (Unity's and Godot's rule); in the opaque pass it only reorders draw calls, and the Inspector's tooltip says so.
- **Y-sort** (`ySort`, `ySortOffset`): a draw whose world origin is LOWER (smaller y) is drawn later, on top, within its layer, depth and `sortKey`. No system writes `sortKey` per frame.
- **Texture import settings can be written**: the four `.meta` keys, atomically, keeping `Guid` and `Hash`, through a new Texture Import panel (Window menu, or a click on a texture in the Content Browser) with a Pixel art preset.
- **A world nine-slice**: `NineSliceComponent` (size in world units, four borders in texture pixels, pixels per unit, pivot) baked into one mesh of up to nine quads; the picture is the material's albedo; the scale gizmo writes its size.
- **A sprite sheet is one batch; separate pictures are not** (the step-5 numbers; nothing is built on them: no atlas).
- **Script ABI: none.** No block, no pointer, no minor; `SUPERSONIC_SCRIPT_API_MINOR` stayed 11 in this lane's tree (the merged tree's 14 is S18's, X6's and S16's blocks). **No GLSL, UBO, push-constant or `.spv` change** (`git status -- assets/shaders` is empty).

**Values that moved on purpose: none.** `MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after, `TimeStutter`
`6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`, `RandomWalk` `f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`, `SignalDemo`
`6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`, the corpus (29 of 29 lines, 70 files) and the bench's four checksums (not run: nothing in physics or the transform pass changed) are as they were.
**New numbers to compare on your machines (not pins):** the smoke scene's four lavapipe pictures (V5).

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb unless a line says otherwise, at the tree this file is committed with (the smoke scene is the only file added after the engine was last built).
Evidence (the failing-first runs, the gates, the mutation pass and its results) is in `/home/user/w3-evidence/S15/` on the cloud box and is not in git.

| Gate | What it showed |
|---|---|
| A WERROR build of every target, GCC 13.3, Release | exit 0, no warning (115 steps after the mutation pass; the first full build of the step, 231 steps, also exit 0) |
| `ctest --test-dir build-check/release`, `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1` under `xvfb-run -a` | 92 of 92 passed (90 suites, `test_reporttext`, `test_shaderlock`); `test_inputmap` (no comma-decimal locale) and `test_hotreload` (the cloud runs as root) Skipped by design |
| The seven suites S15 extends, last lines | `test_draworder` 159, `test_serialize` 1200, `test_undo` 379, `test_sprite` 291, `test_renderplan` 148, `test_assetdatabase` 336, `test_device` 141 checks, each with no failure |
| Failing first | each new case was run red against a stub with the final signature: `test_draworder` 22 failures in 154 checks, `test_serialize` 15 in 1189, `test_undo` 5 in 359, `test_assetdatabase` 20 in 245 (and 14 in 298 for the panel and the reader), `test_sprite` 97 in 199, `test_device` 5 in 99, and the gizmo drag 9 in 226 (it printed `15.000000 x 7.500000` where 8 x 4 is right); `test_renderplan`'s cases test existing behaviour and could not fail first (each is shown to fail by a mutant). **The review pass:** the overflow case 12 failures in 239 checks, the copied component 5 in 246, the removal 3 in 118 (`test_device`) and 2 in 253 without the listener call (`test_sprite`), the panel's kept edits 7 in 332, the gather case 7 and 8 in 140 against the reviewers' two mutants; the finite predicate's case and the tie-break case were written to kill survivors and could not fail first as written |
| `tools/check.sh docs` | exit 0 (counts, the Testing table, every path a doc names, the shader pin and the lock, the golden tables, the tick's twenty step names) |
| `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` | exit 0: the eleven pins (the four pinned scenes plainly and as packaged games, and the parented and interpolated worlds of the corpus) reproduce their pinned checkpoints, both corrupted-checkpoint controls caught at their ticks, the stall controls, the hold probe `PASS`, the seed probe's two controls failing at tick 0 |
| `tools/verify-sim-corpus.sh compare` against the Wave 1 base (`--files trace,recording.replay,exit`) | 29 of 29 lines, 70 files, identical |
| `python3 tools/fixtures.py diff --base <the Wave 2 gate engine> --new <this engine>` | **11 of 11 identical**: `AllPasses`, `MainScene`, the nine fixtures (`sprites_displayencoded` among them) |
| `tools/check.sh frames` | exit 0 (the picture twice, the start-up paths, activation, `--no-audio`, the UI fonts, each with its controls) |
| `tools/check.sh speed` | exit 0: the speed selftest (117 checks, 0 failed) and the `[Counts]` and `[Sim]` blocks of the four scenes equal to `tools/speed/counts.json` exactly (milliseconds not compared: no machine id) |
| Clang 18.1.3, `SUPERSONIC_WERROR=ON`, a tree of its own | built SupersonicEngine and the seven extended suites with `SUPERSONIC_WERROR=ON` in a tree of its own (213 steps): no warning and no error; every suite passes, through `ctest` (the suites read files from the repository root), with the counts GCC's has: 159, 1200, 379, 226, 148, 299 and 111 (the review pass built the same targets again, 26 steps, no warning, and the seven suites passed with 159, 1200, 379, 291, 148, 336 and 141 checks, GCC's) |
| A lavapipe picture of `tests/smoke/s15_2d_basics.scene` (1280x720, 30 frames, packaged), **looked at**, and four variants | the layers, the y-sort pair and the nine-slice drew as designed (below); md5s in V5; the scene with `SortLayer` removed, with `YSort` removed and with both removed each draw a DIFFERENT picture from the scene, so each key is read; the scene twice is byte for byte the same |
| 39 hand mutants and a one-statement-at-a-time sweep of the pure functions | [the mutants' README](2026-12-18-s15-mutants/README.md): 39 of 39 killed; 22 functions swept, 11 survivors, 7 of them fixed with tests (`f8f6c9a`) and 4 argued equivalent; **then the review pass's 35 more** (`s15r-m40` to `s15r-m74`, in a scratch worktree): 33 killed, 2 argued equivalent, 5 of the 35 surviving their first run (three of them, the finite predicate's checks, now held by `43c9320`) |
| `git status -- assets/shaders` | empty after every build: no `.spv` was written |
| **The review pass's re-run** (GCC 13.3, Release, `SUPERSONIC_WERROR=ON`, at the tip of the review commits) | a WERROR build of every target exit 0 (120 steps, no warning); `ctest` 92 of 92 (`test_inputmap` and `test_hotreload` Skipped as before); `tools/check.sh docs` and `frames` exit 0; `python3 tools/fixtures.py diff` against the Wave 2 gate engine **11 of 11 identical**; the smoke scene's md5 still `70c9bf63e7f26ab9a70fc39c73a3dfc8` (twice). **Not re-run, because nothing they read changed:** `replay`, the corpus, `bench`, `options` and `speed` (no tick, hash, recording, physics, CMake file or count was touched; `git diff c0d1b35 HEAD --stat -- src` lists `NineSliceSystem`, `RenderSystem`, the Texture Import panel and a comment in the codec only) |

What the smoke scene's picture shows (read, not measured): top left, a NEARER orange square on layer 0 under a FARTHER blue one on layer 1 (the layer overrules depth); centre, two y-sorted squares with the HIGHER one listed first, the lower one on top; lower left, the same pair
with no y-sort, the higher one on top (the registry's gather order, as before); right, nine-slices at 6 x 3, 4.37 x 2.61 and 1.5 x 1.5 (the last is the stretched fallback: the whole picture on the box), and a 3 x 1.2 one with a 64 pixel border on a higher layer, every corner one world unit (the first two) or half a unit (the last).

## What the cloud could not implement or test

This is the list the owner asked for, kept in one place and mirrored in the card's As built. Each item says what, why, and the step below that settles it.

| What | Why the cloud could not | Step |
|---|---|---|
| **How any of it LOOKS on a real GPU**: the layered, y-sorted and nine-slice picture, the pixel-art look (nearest edges), the nine-slice seams at fractional sizes and scales | The cloud renders on Mesa lavapipe (a software rasteriser); its picture was looked at, and a second rasteriser is the point of V5 | V5 |
| **The Texture Import panel on a real window**: its layout, the Pixel art preset on a real texture, Apply and the picture changing on the next frame, a click on a Content Browser tile opening it and a drag of the same tile NOT opening it | No suite runs the editor's windowed loop. `test_assetdatabase` draws the panel for one headless ImGui frame and holds its model (open, edit, revert, apply, refuse with a sentence); what a person sees and presses is theirs | V3 |
| **The Inspector's new controls**: Sorting Layer, Y Sort and Y Sort Offset in the Renderable section, and the Nine Slice section (Size, Border, Pixels Per Unit, Pivot, the stretched-quad warning, the Add Component entry), with their tooltips | No suite constructs an Inspector. The codec and undo of every field are held (`test_serialize`, `test_undo`) | V4 |
| **The scale gizmo on a nine-slice** | The gizmo needs a window and a pointer. **The first draft compounded** (a drag to twice the size grew the box to several times it), found by reading `third_party/imguizmo/ImGuizmo.cpp` and fixed in `f8f6c9a` with a pure drag (`NineSliceSystem::ScaleDrag`), whose arithmetic is held by `test_sprite`; **the call site in `InspectorPanel::RenderGizmo` (when `End` is called, the use of `IsUsing`, the restore of the scale) is held by nothing but your hand**: a mutant there would survive | V6 |
| **A Texture Import apply on a texture that a scene is drawing, in the editor, with the watcher running** | The reload hook is held by a fake (`test_assetdatabase`) and the registry's invalidate by `test_device`; the real chain (panel, the app's reload function, the registry, the next frame) needs the windowed app | V3 |
| **MSVC**, a **Debug** build with the CRT's asserts and the checked STL | Nothing here was built with MSVC; `NineSliceSystem::Bake`, the codec and the panel index vectors and walk maps | V1 |
| **Both games' suites against this engine** | The repositories are not on the cloud box and may not be edited. Nothing a game sets changed; the one thing to read is that `Renderable`'s three new fields default to what a game's `RenderableComponent` already had | V7 |
| **The nine-slice under the validation layers and synchronization validation on a real driver** | Lavapipe's layers say nothing about a real driver's view of a mesh replaced every frame; the new meshes are uploaded and replaced | V8 |
| **What a `Replace` costs on a nine-slice that a tween resizes every frame** (the card's own risk: the mesh registry's generation bumps, every entity re-resolves next frame and the shadow cache rebuilds) | **Measured in part** by the review pass, on lavapipe, as throwaway probes: the bake and hash 1.2 microseconds, `SyncResources` 57 microseconds a frame for 1,000 entities (settled) against 166 (resized every frame), 552 against 1,230 for 10,000. **Not measured:** the shadow cache's rebuild and a real driver's upload. A nine-slice that is NOT resized costs one hash per frame | V9 |
| **Removing a Nine Slice in the Inspector, and the Texture Import panel keeping a texture's unapplied edits, on a real window** | Both are held by suites (`test_device` on a lavapipe device for the removal; `test_assetdatabase`'s one headless ImGui frame for the panel), and neither by a person at a mouse | V3, V4 |
| **What the descriptor sets of a sprite scene cost on a device** (the step-5 numbers are counts, not milliseconds) | `PlanPass` counts are device free and exact; the cost of 64 material binds against 1 is a laptop's number | V9 |
| **A scene written by this engine and opened by the engine before it** | The keys are absent from a scene that sets none, so the older engine reads it as it always did; a scene that sets them is read by the older one with the keys ignored (the nine-slice entity has no mesh there and draws the built-in cube): not run | V7 |
| **AddressSanitizer, UBSan and `-D_GLIBCXX_ASSERTIONS` over the new code** | The orchestrator runs them once per integration, and this lane built no sanitizer tree | the orchestrator |
| **The editor-only statements** (`InspectorPanel`'s new controls, `RenderGizmo`'s call site, `EditorLayer`'s hook, `ContentBrowserPanel`'s click) | The mutation pass builds the suites, and no suite constructs them; a deleted statement there fails nothing a machine can check | V3, V4, V6 |

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 92 entries (90 suites, `test_reporttext`, `test_shaderlock`) pass; `test_inputmap` and `test_hotreload` may end Skipped as they did in the cloud (`test_hotreload` RUNS for a user who cannot write into the plugin folder); each extended suite's last line as in the table above | no platform-dependent number in what S15 adds, and no count moved |
| `MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo` replays | the checkpoints above, unchanged, on MSVC and on both CPUs | rendering is outside the state hash and the replay; no new component is read by a tick |
| `python3 tools/fixtures.py diff` of the engine before S15 (`58e2008`) and after, on each GPU | 11 of 11 identical | nothing in a scene that sets none of the new fields is read differently; no shader changed |
| the smoke scene on lavapipe, `--hidden --fixed-step --frames 30 --window 1280x720`, packaged | `70c9bf63e7f26ab9a70fc39c73a3dfc8` (a same-machine value, not a golden) | measured here |
| the same scene with `SortLayer` removed / `YSort` removed / both | three further, different, md5s (V5 lists the cloud's) | each key is read |
| the smoke scene, eyes | as described above, on every GPU | the order of blended draws is a total order and does not depend on the GPU |
| the Texture Import panel, a Pixel art apply on `assets/textures/uv_grid.png` (a copy: it writes the `.meta`) | the `.meta` keeps its `Guid` and `Hash` lines and gains `Filter`, `Wrap` and `Mipmaps` keys; the picture's texels turn into hard squares on the next frame | the setter writes only non-default keys |
| the scale gizmo on a nine-slice, dragged out to about twice the size and back | the Size field follows the mouse **linearly**, ending near twice the start; the corners keep their size in the picture; the Transform's Scale reads (1, 1, 1) the whole time and at the end | the cumulative scale is applied to the size the drag began with |

## The checklist

Every command is run from the repository root, in PowerShell (Windows) and, where it differs, in Git Bash. A packaged copy of the engine (V5 makes one) is what every capture below runs: it has no editor panels.

### V1: Build and every suite, MSVC (once)

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Git Bash is the same. Expect zero warnings and 92 passing entries in each configuration. The suites S15 extends and the last line each should print (GCC and Clang agree on them; a different count on MSVC is a finding, a lower one means a block of cases fell out):
`test_draworder` 159, `test_serialize` 1200, `test_undo` 379, `test_sprite` 291, `test_renderplan` 148, `test_assetdatabase` 336, `test_device` 141 (the last needs a Vulkan device and is Skipped without one).
**A Debug run matters:** MSVC's CRT asserts and the checked STL are on, and the new code indexes vectors (`Bake`'s patches, the codec's arrays) and walks maps. An abort is a finding.

### V2: The tick did not move (MSVC Release, and both laptops' CPUs)

```
pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
bash tools/check.sh replay        # Git Bash or Linux; all eleven pins, with their corrupted-checkpoint controls
```

Expect the checkpoints unchanged and `Replay reproduced N of N`. S15 changes nothing a tick reads; a moved pin is a bug in S15 and the most important finding there is.

### V3: The Texture Import panel, eyes on (PC, and a laptop)

Use a COPY of a texture, because Apply writes the `.meta`. From the repository root, first give the copy its identity (the importer makes `s15_probe.png.meta`; the setter never does), then start the editor:

```
Copy-Item assets\textures\uv_grid.png assets\textures\s15_probe.png
build\Release\SupersonicEngine.exe --import-assets
build\Release\SupersonicEngine.exe
```

Git Bash: `cp assets/textures/uv_grid.png assets/textures/s15_probe.png && build/Release/SupersonicEngine.exe --import-assets && build/Release/SupersonicEngine.exe`. Delete both `s15_probe.png` files (the picture and its `.meta`) afterwards.

1. Window > Texture Import with the panel closed only puts a hint in the status line ("Click a texture in the Content Browser to edit its import settings."). In the Content Browser, **press and release on the `s15_probe.png` tile without moving**: the panel opens on it, showing its path, a Filter combo (Linear, Nearest), a Wrap combo (Repeat, Clamp), Mipmaps and Fix alpha border check boxes and the buttons Pixel art, Revert and Apply; Revert and Apply are greyed until something changes. **Drag the same tile onto a picture box or a material slot**: the panel must NOT open (a drag is not a click). Expect both. A failure of the second means the tile reports a click that the start of a drag also makes: the Content Browser's handshake.
2. Press Pixel art: Filter reads Nearest, Wrap Clamp, Mipmaps and Fix alpha border off, and "(not applied)" appears beside the buttons. Press Revert: the controls go back. Press Pixel art again, then Apply: the editor's status line reads `Applied to assets/textures/s15_probe.png; the texture is read again with them.`
3. With a scene open that draws the texture (add a quad with it as its albedo), **the picture's texels must turn into hard squares on the next frame**, without restarting; zoom the viewport in on it. Open `assets/textures/s15_probe.png.meta` in a text editor: it must still hold its `Guid` and `Hash` lines and now hold the non-default keys (`Filter`, `Wrap`, `Mipmaps`); undo has nothing to do with it (a `.meta` is not part of the scene). Expect no `.tmp` file beside it.
4. Edit the `.meta` by hand while the panel is open on the same texture, then close the panel and press the tile again: it shows what the file holds, not what it held when first opened. (A texture that was never imported is held by `test_assetdatabase` only: the panel says "Not imported yet" and Apply is greyed; the editor imports on its own, so it is not easy to reach by hand.)

5. (review pass) With two copies of the texture, `s15_probe.png` and `s15_probe2.png` (import both first), click the first tile, press Pixel art (do NOT Apply), click the second tile (the panel shows the second texture's own settings and no pending edit), then click the first tile again: **the Pixel art edits are still there**, "(not applied)" showing. Press Apply on it and click the second tile and the first again: nothing pending now. Expect all of it; a failure is the editor's hook, which `test_assetdatabase` holds only through one headless frame.

Report: a screenshot of the panel, the md5 of the viewport before and after step 3 (they must differ), the text of the `.meta`.

### V4: The Inspector's controls, eyes on (PC)

Select an entity with a mesh and a material. In the Renderable section expect, after Draw Order, a **Sorting Layer** drag (whole numbers, from -1000 to 1000), a **Y Sort** check box and, only when it is checked, a **Y Sort Offset** drag. Hover each: the tooltips say that a layer is checked BEFORE depth for blended draws and that an
OPAQUE draw's overlap is still the depth buffer's. Then Add Component > **Nine Slice** on an entity with a Renderable and a Material and no Mesh: a Nine Slice section with Size, Border (L T R B), Pixels Per Unit and Pivot, a note under them. Set the Size smaller than the corners
(`Border` 128 on a 512 texture, `Pixels Per Unit` 128 is a 2 unit span of corners: Size 1.5 x 1.5): the orange sentence "The box is not larger than its own corners ... drawn as ONE stretched quad" appears and the picture is the whole texture on the box. Save, close, reopen the scene: every value is as it was. Edit a value, Ctrl+Z: it goes back; Ctrl+Y: it returns. (Review pass) Then, with the Nine Slice section open on that entity, use its Remove Component: **the panel must stop drawing at once** and the entity must draw what it would without the component, the built-in cube for an entity with no mesh of its own (an entity that has a Mesh component draws that mesh), without selecting anything else first; Ctrl+Z puts the component and the panel back.

### V5: The smoke scene on both GPUs, eyes on and a diff

Make the packaged copy once (no editor panels in it; this is what `tools/fixtures.py` does too):

```
New-Item -ItemType Directory -Force C:\scratch\s15pack | Out-Null
Copy-Item build\Release\SupersonicEngine.exe, build\Release\*.dll C:\scratch\s15pack\
Set-Content C:\scratch\s15pack\game.manifest '{"Game": true, "Title": "S15 look"}'
```

Git Bash: `mkdir -p /c/scratch/s15pack && cp build/Release/SupersonicEngine.exe build/Release/*.dll /c/scratch/s15pack/ && echo '{"Game": true, "Title": "S15 look"}' > /c/scratch/s15pack/game.manifest`.
Then, from the repository root:

```
C:\scratch\s15pack\SupersonicEngine.exe --hidden --no-audio --frames 30 --fixed-step --window 1280x720 --scene tests/smoke/s15_2d_basics.scene --screenshot C:\scratch\s15.png
```

Expect exit 0 and in the log `Loaded 11 entities`, four `[MeshRegistry] Uploaded 'nineslice:N'` lines (three of 36 vertices and one of **4**: the 4 is the stretched fallback). **Eyes:** as described above (the layered pair, the y-sorted pair with the lower one on top, the plain pair with the higher one on top, three nine-slices with their corners the same size and the small one stretched). Compare the PNGs of the PC and each laptop with
`python3 tools/fixtures.py diff --base-dir <one machine's PNG folder> --new-dir <the other's>` (the tool's folder form; or any image diff): **the order must be the same everywhere; a different pixel along a nine-slice seam (a hairline between two patches, which the exact shared edges are meant to prevent) is the finding.** The cloud's md5 on lavapipe is
`70c9bf63e7f26ab9a70fc39c73a3dfc8`; the variants it measured (the same scene with `SortLayer` removed, with `YSort` removed, with both) are `44d9ae0ca7a1472809bc985bd577d906`, `7edb6485c421649d8546d1c72d76faee` and `b937e6ebb502445c3e0f0226abba6211`. Other drivers will differ in the last bits of a blend; do not expect these.
**The pixel-art look:** run the scene again after applying the Pixel art preset to `assets/textures/uv_grid.png` in V3 (on a copy of the tree): the cells' edges must stay hard at a 1280x720 window and at 3840x2160.

### V6: The scale gizmo on a nine-slice, eyes on (PC)

In the editor, select a nine-slice (V4) with Scale 1, press `R` (the scale tool) and drag a handle out to about twice the start, and back. Expect the Size in the Inspector to follow the mouse **linearly**: dragging to twice the length ends near twice the start, not at several times it (the first draft compounded). The picture's corners keep their size in world units while the box grows; **the Transform's Scale reads (1, 1, 1) the whole time and after**; Ctrl+Z puts the whole drag back in ONE step. Release, and drag the same handle a second time: it must begin from the size the first one ended at, not from the size the first one began at (the drag's `End` on a frame the tool is not in use).
Repeat with an entity that has a Scale of (2, 2, 1) before it becomes a nine-slice (or set the Scale first): the box grows by the same ratio and the Scale stays (2, 2, 1). Then with a PLAIN sprite (no nine-slice): the scale tool must scale it as it always did (the Scale changes). Report what each did.

### V7: A game's own suites against this engine (the owner's call)

Penumbra (pin `1a05128`) and Magic Portals (pin `1fc77be`): point each at this engine as it points at any engine pin, build, and run its suites. S15 adds three fields to `RenderableComponent` (all default-initialised, at the end), two fields to the gather's draw records (last, so the positional `{...}` that Magic Portals' tests might build still means what it meant), a component, and three scene keys that are absent
from a scene that sets none. Expect **no test to move**. If one does, the first thing to read is a test that builds an `OpaqueDraw` or a `TransparentDraw` positionally and now has a layer and a rank at the end, and the second a scene text compared byte for byte (a `Renderable` writes `SortLayer`, `YSort` or `YSortOffset` only when non-default).
Also: open a scene saved by this engine (one that sets a layer) in the engine before S15: it must load, with the layer ignored.

### V8: One validation run with a nine-slice (PC)

```
$env:VK_LAYER_PATH = "C:\path\to\VulkanSDK\Bin"
build\Release\SupersonicEngine.exe --hidden --no-audio --frames 120 --fixed-step --window 1280x720 --scene tests/smoke/s15_2d_basics.scene
```

Run it once plain and once with `$env:VK_LAYER_VALIDATE_SYNC = "1"`. Expect `[Engine] Clean exit with validation active.` both times and no VUID: the nine-slice meshes are uploaded (and replaced in `test_device`, on lavapipe).

### V9: Optional numbers

(a) A nine-slice resized every frame: open the smoke scene in the editor, select the 6 x 3 nine-slice and hold a drag on its Size field with `--frames` not set; read the statistics panel's frame time while dragging against the frame time at rest. Nothing is promised: the generation bump re-resolves every entity and rebuilds the shadow cache, and this is the first number for it on a real device. For the CPU half, the review pass's numbers on lavapipe are in UPGRADING (step 4): `SyncResources` +0.1 ms for 1,000 entities and +0.7 ms for 10,000 against a panel that is not resized; compare yours.
(b) The step-5 counts on a device: a scene of 64 sprites from one sheet against 64 from separate PNGs, `--gpu-timers`, the `[Gpu]` Scene row each: the counts say 1 descriptor set against 64 and 1 material bind against 64; the milliseconds are what an atlas would be decided on. Neither is a pass or a fail.

## Outcome

(empty: the verifying agent writes here, on its own branch)

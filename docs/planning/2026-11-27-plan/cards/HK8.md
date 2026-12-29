# HK8: a budget for the lamps that cast a shadow

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The item is in [items-wave-6.md](../items-wave-6.md).

Wave 6, lane w1 | UPGRADING entries: "HK8, step 1", "HK8, step 4", "HK8, step 2" and "HK8, step 3" | Steps 1 and 4 built in the cloud on 24 December 2026 (branch `cloud/w6-frame`); steps 2 and 3 on 25 December 2026 in shader
batch W6-1 (branch `cloud/w6-shaders`), GCC 13.3 and lavapipe, with scratch blobs. Step 3 is its own commit; the owner kept HK8 in the batch (28 December 2026).

## Built

- **The budget.** `ShadowCasterBudget{point, spot}`, 0 to 2 each, two and two by default (the capacity), clamped: `GameManifest::shadowCasterBudget`, `--shadow-casters <points>[,<spots>]`
  (refused beside `--headless`), and `ShadowQualityControl::RequestCasterBudget` / `CurrentBudget` while running. Slots past the number are not given out (`SelectLights` order, as before).
  `RenderSystem::Stats::shadowPasses` is `ShadowSettings::PassCount(budget)` and the editor's statistics say "of N passes skipped"; a map kept past the budget is cleared once and not counted as saved.
- **Maps made for the budget.** One cube and one layer of the spot array per lamp that may cast, and a 16-texel placeholder where none may, since the shader's descriptors must name an image.
  The spot array's view is 2D_ARRAY even of one layer (`VulkanImage`'s new `arrayView`), which the shader's `sampler2DArray` asks for; the elements of the cube array past the cubes name the
  first. Raising the budget past the room replaces the maps through HK5's all-or-nothing path (a failure keeps the old maps and budget); lowering keeps them.
- **The memory function.** `ShadowSettings::MemoryBytes(sizes, budget)`: at the default sizes 120 MiB for 2,2, 92 for 1,1, 64 for 0,0, and 176 for 4,4 (arithmetic only: nothing is made above 2).
- `VulkanRenderer::GetShadowImageShape` (for the test): the cubes, the spot layers, their sides and the cube descriptors written.

## Built, step 2: four spot lamps

- `SpotLight::kMaxShadowCasters` and `ShadowSettings::kSpotCasters` are 4; the default budget stays 2 and 2. `--shadow-casters` takes 0 to 4 spot lamps.
- Decision D3 option A: `UniformBufferObject::spotViewProj` stays two matrices where it was, and `spotViewProjHi[2]` is appended after `surfaceClock` (offset 688, the block 816 bytes).
  `scene_ubo.glsl` declares the same. `test_materials` pins every member's std140 offset.
- The shader: `spotShadowFactor`, the first two lamps', keeps its form. Lamps past the second have `spotShadowFactorPast`, which reads `spotViewProjHi[slot - 2]`. Every shadow map, in
  these two functions and the others, is read with `textureLod` at level 0 (below).
- `ShadowCache::kMaxPasses` is 64, with a `static_assert` in `VulkanRenderer.cpp` that the largest budget's passes fit it. `skin_bench` still models the default budget's eighteen passes.
- `test_gpupass`: four spot lamps, one toward each corner, each with a slab of its own. Each aims off its own shadow in a different direction: with four lamps aimed at their shadows the maps are
  mirror images, and a shadow read from the wrong layer (Vulkan clamps a layer past the end) draws the same picture, which the two-layer control showed before the aims were changed.

## What step 2 found: the light loop's implicit derivatives, and what was done

As step 2 was first built, the shadow maps were sampled with `texture()` inside the light loop, through a sampler with anisotropy on. The loop's control flow differs from pixel to pixel, so the derivatives such a sample takes
from the pixels beside it are undefined (GLSL's rule), and on lavapipe they come out wrong where the neighbours are on another lamp. It is older than this item: with scratch blobs of the unchanged
shader, two pixels of the four-lamp scene at the default budget differ by 0.09 from the sum of the pictures with one lamp casting at a time. Reading every lamp at level 0 removed all of it, and
moved the pictures of that day (174 pixels of the `spot_shadow` fixture, up to 48 of 255), so only the lamps past the second were read at level 0 then.

The plan's form (one function choosing `spotViewProj[slot]` or `spotViewProjHi[slot - 2]`) was tried first. Every form that made both products and chose one kept the default pictures and drew
false shadows of the third and fourth lamps (6 pixels of the test's scene); every form that branched round the products drew right and moved one pixel of `spot_shadow` by one level. A function of
their own, read at level 0, did both: the defaults were identical and the lamps past the second right. (Those measurements are with the first two lamps still on `texture()`.)

The first run of batch W6-1 on the owner's AMD PC (28 December 2026) then failed the four-lamp test on RADV at spot shadow edges. Two changes answer it. The maps' samplers take no
anisotropy (on the development branch before the batch; UPGRADING, "A shadow map is sampled with no anisotropy"), which is where the pictures moved. And the batch reads **every**
shadow map with `textureLod` at level 0, which GLSL defines in any control flow; on lavapipe that moves no pixel once the samplers take none. Whether the two cure what RADV showed is
for the owner's PC to say. No picture on lavapipe can tell the two reads apart now, so `test_materials` holds the rule on the text of `shader.frag`.

## Built, step 3: four point lamps

- `PointShadow::kMaxShadowCasters` and `ShadowSettings::kPointCasters` are 4; the default budget stays 2 and 2. `--shadow-casters` takes 0 to 4 of each.
- Four cube samplers in binding 3. The scene's fragment stage is at 15 of 16 samplers and 16 of 16 sampled images (`SceneLimits.hpp`; `test_materials` reads both counts from the layout). A fifth lamp
  stops the build: the counts no longer match the layout, and with the constants raised to match, 17 sampled images are past the limit (tried with a five-lamp copy of the headers). That is the end of
  this design.
- The shader: `pointShadowFactor`, the first two lamps', keeps its form. Lamps past the second have `pointShadowFactorPast`, which reads cubes 2 and 3 at constant indices. All four cubes
  are read with `textureLod` at level 0.
- `test_gpupass`: the four-lamp case of step 2 with point lamps (32 passes).

## Where it differs from the plan

- The plan's four-way constant-index chain is two chains of two, one in each function: a lamp's fragment reads two cubes a tap, as before, where the driver keeps the branch between the
  functions, and up to four where it does not. What it costs is measured on the owner's hardware (W6.HK8.04).
- The plan's `slot < 2 ? spotViewProj[slot] : spotViewProjHi[slot - 2]` is a second function instead. Every lamp's map is filtered the same way (level 0, no anisotropy), so a lamp that
  moves between slot 1 and slot 2 does not change how its shadow's edge looks.
- "`[Counts]`' out of eighteen wording": `[Counts]` never printed it. The wording was in `Stats`' comment and the editor's statistics line, which now computes it.
- No `PlayerSettings` key for the budget: the plan names the manifest, the flag and the control. A game that lets a player choose stores it itself and asks the control.
- The room is a high-water mark, not the budget: lowering does not free memory until a new size remakes the maps.
- The pass-count test puts a speck of a caster in all six directions around each lamp: a cube face with no caster is not recorded again however the lamp moves, so without them a lamp's six
  passes are not all there to count.

## Not built

- Step 5 is not planned. More than four lamps of a kind.
- No blob (the batch's blobs are made on the owner's PC), no ABI, no script access.

## Verified

- `test_gpupass` on lavapipe: at budgets 2, 1, 0 and 2 the lamps past the number shine with no shadow; the passes counted by the labels and by `Stats`; the images' shape at construction,
  after a raise, a failed raise, a lowering, a new size and the control's requests; the same pictures each time. The same suite with `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`: no VUID.
- `test_gameruntime` (budget, clamping, the manifest's silence, the control, the memory figures), `test_launchoptions` (the flag and its refusal).
- Planted faults, each caught: the gathering ignoring the budget; lowering rebuilding the maps; a raise that does not rebuild; `MemoryBytes` ignoring the budget; the cube descriptors left
  unfilled (validation does not see this through a computed index, so the shape counts them). The spot map without the array view is seen ONLY by the layers
  (`VUID-vkCmdDrawIndexed-viewType-07752`), so `tools/check.sh validation` is what guards it.
- `tools/fixtures.py diff` against the tree before this wave: 11 of 11 identical. `tools/speed.py check`: the four speed scenes' `[Counts]` and `[Sim]` equal `counts.json`.
- Gates: full ctest 109 of 109 with `SUPERSONIC_REQUIRE_DEVICE=1` (`test_json`, `test_inputmap`, `test_savegame`, `test_hotreload` Skipped by their own lines: root, no comma locale);
  `tools/check.sh docs`.

## Verified, step 2

- `test_gpupass`, the four spot lamps: at budgets 2, 4, 3 and 2 again and built at 4; the shadows of the lamps past the number absent; every pixel that changes between 2 and 4 is by a
  shadow of the third or fourth lamp; twenty passes recorded and saved. Red before the C++ (the budget clamped) and red with the committed or unchanged-source scratch blobs (the third and fourth
  shadows, 7 checks), green with the new scratch blobs, also with the validation layers and `VK_LAYER_VALIDATE_SYNC=1` (no message).
- Controls, each failing the case: the lamps past the second sampled with `texture()` (3 pixels changed away from their shadows; measured while the samplers had anisotropy), their transforms read from the first two's array (7 checks),
  and the spot map left at two layers (the third and fourth shadows, the layer count and the pass counts).
- Default identity: the fixtures' pictures and the two reference scenes, engine and scratch blobs of the sources before this step against this one: 18 of 18 identical, and 18 of 18 with
  `--compact-scene`.
- `test_materials`, `test_device`, `test_gameruntime`, `test_launchoptions`, `test_shadowcache`, `test_pointshadow`, `test_fixturescenes` with the new scratch blobs.
- With the committed blobs: `test_gpupass`'s `four spot shadows` case fails 7 checks and `test_materials` fails on the seven blobs that declare the old block (the other `test_gpupass` failures
  there are HK12's, HK11's and HK7's).

## Verified, step 3

- `test_gpupass`, the four point lamps: as step 2's. Red before the C++ (the budget clamped) and, with the older blobs, on the third and fourth shadows (7 checks); green with the new scratch blobs,
  also with the validation layers and `VK_LAYER_VALIDATE_SYNC=1` (no message).
- Controls, each failing the case: the new function reading cubes 0 and 1, and reading cubes 2 and 3 the wrong way round. Not caught: the new cubes sampled with `texture()`, which lavapipe draws
  the same. `textureLod` is there for the rule; no picture holds it, and `test_materials` holds it on the text.
- Default identity: as step 2, 18 of 18 identical, and 18 of 18 with `--compact-scene`.
- `test_materials`, `test_device`, `test_gameruntime`, `test_launchoptions`, `test_shadowcache`, `test_pointshadow`, `test_fixturescenes`, `test_assert` with the new scratch blobs.

## Local

The rows W6.L10a to e and W6.HK8.01 to 04 in [the local testing queue](../../2026-12-05-local-testing-queue.md):

- MSVC build with `-DSUPERSONIC_WERROR=ON` and the five suites: no warning, 0 failures.
- A validation tree on a real driver, plain and `VK_LAYER_VALIDATE_SYNC=1`: no message, no hazard.
- Shadow cost at budgets 0, 1 and 2 with `--gpu-timers` on the integrated chip, both laptops and the R9700: recorded, never gated; and at four spot lamps once the batch's blobs are built.
- Eyes on a lamp losing its slot to another at budget 1 (the popping the plan leaves open), and on a budget raised mid-play.
- Steps 2 and 3: the batch's blobs from the pinned compiler, the four-lamp cases on each real driver, four lamps of each kind looked at in a window, and what the third and fourth cost.

# HK8: a budget for the lamps that cast a shadow

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The item is in [items-wave-6.md](../items-wave-6.md).

Wave 6, lane w1 | UPGRADING entries: "HK8, step 1" and "HK8, step 4" | Built in the cloud on 24 December 2026 (branch `cloud/w6-frame`), GCC 13.3 and lavapipe. **Steps 1 and 4 only.**

## Built

- **The budget.** `ShadowCasterBudget{point, spot}`, 0 to 2 each, two and two by default (the capacity), clamped: `GameManifest::shadowCasterBudget`, `--shadow-casters <points>[,<spots>]`
  (refused beside `--headless`), and `ShadowQualityControl::RequestCasterBudget` / `CurrentBudget` while running. Slots past the number are not given out (`SelectLights` order, as before).
  `RenderSystem::Stats::shadowPasses` is `ShadowSettings::PassCount(budget)` and the editor's statistics say "of N passes skipped"; a map kept past the budget is cleared once and not counted as saved.
- **Maps made for the budget.** One cube and one layer of the spot array per lamp that may cast, and a 16-texel placeholder where none may, since the shader's descriptors must name an image.
  The spot array's view is 2D_ARRAY even of one layer (`VulkanImage`'s new `arrayView`), which the shader's `sampler2DArray` asks for; the elements of the cube array past the cubes name the
  first. Raising the budget past the room replaces the maps through HK5's all-or-nothing path (a failure keeps the old maps and budget); lowering keeps them.
- **The memory function.** `ShadowSettings::MemoryBytes(sizes, budget)`: at the default sizes 120 MiB for 2,2, 92 for 1,1, 64 for 0,0, and 176 for 4,4 (arithmetic only: nothing is made above 2).
- `VulkanRenderer::GetShadowImageShape` (for the test): the cubes, the spot layers, their sides and the cube descriptors written.

## Where it differs from the plan

- "`[Counts]`' out of eighteen wording": `[Counts]` never printed it. The wording was in `Stats`' comment and the editor's statistics line, which now computes it.
- No `PlayerSettings` key for the budget: the plan names the manifest, the flag and the control. A game that lets a player choose stores it itself and asks the control.
- The room is a high-water mark, not the budget: lowering does not free memory until a new size remakes the maps.
- The pass-count test puts a speck of a caster in all six directions around each lamp: a cube face with no caster is not recorded again however the lamp moves, so without them a lamp's six
  passes are not all there to count.

## Not built

- Steps 2 and 3 (spot capacity 4, point lamps 3 or 4): GLSL, shader batch W6-1, needing decision D3 option A. Step 5 is not planned. A budget over 2 is 2.
- No blob, no ABI, no script access.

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

## Local

The rows W6.L10a to e in [the local testing queue](../../2026-12-05-local-testing-queue.md):

- MSVC build with `-DSUPERSONIC_WERROR=ON` and the five suites: no warning, 0 failures.
- A validation tree on a real driver, plain and `VK_LAYER_VALIDATE_SYNC=1`: no message, no hazard.
- Shadow cost at budgets 0, 1 and 2 with `--gpu-timers` on the integrated chip, both laptops and the R9700: recorded, never gated; budgets 3 and 4 wait for steps 2 and 3.
- Eyes on a lamp losing its slot to another at budget 1 (the popping the plan leaves open), and on a budget raised mid-play.

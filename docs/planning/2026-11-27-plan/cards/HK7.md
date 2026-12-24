# HK7: height fog (mist that lies in hollows), the C++ and data half

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The item is in [items-wave-6.md](../items-wave-6.md).

Wave 6, lane w1 | UPGRADING entries: "HK7, step 2" and "HK7, step 3" | Built in the cloud on 24 December 2026 (branch `cloud/w6-frame`), GCC 13.3 and lavapipe. **Steps 1 to 3 only: nothing draws the mist yet.**

## Built

- **The CPU twin** (`src/renderer/FogHeight.hpp`): the density is 1 at and below the base and `exp(-falloff (y - base))` above it; `FogMeanDensity` is its mean along the camera-to-surface
  segment in closed form (wholly below, wholly above, across), with a series for `(1 - exp(-x)) / x` under x = 0.05 (a nearly level ray). `FogVisibility` applies the engine's squared law to
  distance x density x mean. With no falloff it is the distance fog to the bit.
- **The data:** `RenderSettings::fogBaseHeight` and `fogHeightFalloff` (0 and 0), scene keys `FogBaseHeight` and `FogHeightFalloff` written only when the falloff is above 0, two inspector
  fields under the fog's.
- **The uniform:** `UniformBufferObject::fogHeight` appended at the end (decision D3, A): x base, y falloff, z and w zero; all zero when there is no layer (`FogHeightLanes`: a falloff that is
  not above 0 and finite, or a base that is not finite). `VulkanRenderer::GetLastSceneUniforms` for the test.

## Where it differs from the plan

- D3 (A) says one group. The mist has a `vec4` of its own rather than two lanes of a shared one, because HK9's contract (the gather lane) names its clock `surfaceClock.x` and `.y`. At merge keep
  both groups; `scene_ubo.glsl` declares them in C++'s order. `test_materials` looks members up by name, so it needs `surfaceClock` in its table once a blob declares it.
- The inspector's base field is greyed while the falloff is 0: the scene keeps neither key then, so a base typed first would be lost. The text under it says the mist is not drawn yet.
- The fields are after `shadowSplitLambda` in `RenderSettings`, so initialising by position up to the fog colour is unchanged.

## Not built

- Steps 4 to 6: the GLSL (`shader.frag` and the shared fog include), the lavapipe oracle of the drawn picture, the `fog_height` fixture and the eyes. They need `frag.spv` and `frag_compact.spv`
  from shader batch W6-1. Fog on the sky is not in the plan.

## For the W6-1 batch

- `scene_ubo.glsl`: declare `vec4 fogHeight;` after every member C++ has before it (today right after `environmentParams`). The other five jobs that include the file change bytes.
- The fog block: when `ubo.fogHeight.y > 0.0`, multiply `f` by the mean density, transcribed from `FogExpRatio` and `FogMeanDensity`, with heights `ubo.cameraPosition.y` and `fragWorldPos.y`.
- With it, delete "NOT DRAWN YET" in `RenderSettings.hpp`, the inspector's sentence, and add the GPU oracle to `test_gpupass` (its HK7 case already holds that a layer covering the whole ray is
  the distance fog).

## Verified

- `test_cascades`: the closed form against Simpson's rule over 4096 steps on 240 seeded rays of six kinds (relative error under 1e-5), the old fog to the bit with no falloff, continuity as the
  falloff goes to 0, no NaN. `test_serialize`, `test_undo`: the keys, round trip, old scenes, undo, Play/Stop. `test_materials`: every committed blob's declared members are at C++'s offsets.
  `test_gpupass` on lavapipe: the lanes, the zeros, and the distance fog's picture under a layer that covers it.
- Planted faults, each caught: the crossing case's two parts swapped; the series used for large rises; the wrong end of the segment above the layer; a crossing ray taken as below; the mean
  density without its falloff guard (the first run missed it and got a check); keys written at falloff 0; the base not read; a base alone writing keys; the lanes swapped; the lanes not
  sanitised; the new member moved ahead of older ones.
- `tools/fixtures.py diff` against the tree before this wave: 11 of 11 identical. `test_gpupass` with the Khronos validation layer forced on (shown to be loaded by a deliberate hazard in
  `test_device`): no VUID. The renderer, serializer and test files compile under Clang 18 (syntax only, no link).
- Gates: full ctest 109 of 109 with `SUPERSONIC_REQUIRE_DEVICE=1` (`test_json`, `test_inputmap`, `test_savegame`, `test_hotreload` Skipped by their own lines: root, no comma locale);
  `tools/check.sh docs`.

## Local

The rows W6.L09a to c in [the local testing queue](../../2026-12-05-local-testing-queue.md):

- MSVC build with `-DSUPERSONIC_WERROR=ON` and the suites: no warning, 0 failures.
- The editor: the two fields under Fog; the base greyed at falloff 0; both kept across save and load; the picture does not change.
- After W6-1: eyes on mist in hollows (the layer-clamped form against what was expected), and the fog's cost with `--gpu-timers` on the integrated chip and both laptops.

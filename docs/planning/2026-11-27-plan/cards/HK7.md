# HK7: height fog (mist that lies in hollows)

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The item is in [items-wave-6.md](../items-wave-6.md).

Wave 6 | UPGRADING entries: "HK7, step 2", "HK7, step 3" and "HK7, step 4" | Steps 1 to 3 built in the cloud on 24 December 2026 (branch `cloud/w6-frame`); steps 4 and 5 on 25 December 2026 (branch `cloud/w6-shaders`, shader batch W6-1), GCC 13.3 and lavapipe with scratch blobs. **Step 6 (the eyes and a timing) and the pinned blobs are the owner's.**

## Built

- **The CPU twin** (`src/renderer/FogHeight.hpp`): the density is 1 at and below the base and `exp(-falloff (y - base))` above it; `FogMeanDensity` is its mean along the camera-to-surface
  segment in closed form (wholly below, wholly above, across), with a series for `(1 - exp(-x)) / x` under x = 0.05 (a nearly level ray). `FogVisibility` applies the engine's squared law to
  distance x density x mean. With no falloff it is the distance fog to the bit.
- **The data:** `RenderSettings::fogBaseHeight` and `fogHeightFalloff` (0 and 0), scene keys `FogBaseHeight` and `FogHeightFalloff` written only when the falloff is above 0, two inspector
  fields under the fog's.
- **The uniform:** `UniformBufferObject::fogHeight` appended at the end (decision D3, A): x base, y falloff, z and w zero; all zero when there is no layer (`FogHeightLanes`: a falloff that is
  not above 0 and finite, or a base that is not finite). `VulkanRenderer::GetLastSceneUniforms` for the test.

- **The GLSL (step 4, shader batch W6-1):** `assets/shaders/fog.glsl`, a header no job lists, holds `fogExpRatio`, `fogMeanDensity`, `fogVisibility` (the twin line for line, `FOG_SERIES_BELOW`
  held to `kFogSeriesBelow`) and `applyFog(color, worldPos)`; `shader.frag` and the surface interface's `SurfaceFog` both call it and keep no law of their own. `scene_ubo.glsl` declares
  `vec4 fogHeight` and `vec4 surfaceClock`, so `SURFACE_TIME_*` compiles. The inspector's and `RenderSettings.hpp`'s "not drawn" wording is gone.
- **The oracle (step 5):** `test_gpupass` draws a sheet leaning away from a level orthographic camera, emitting a known colour into red fog, so every pixel reads the visibility twice; each is
  held to `FogVisibility` at the point under the pixel within 1/255 (measured worst: 0.00049, the precision of the target), from inside the layer, above it, across it and a view whose rays all
  take the series. The control is a falloff of 0: the distance fog's twin, and the same picture with or without a base named.
- **The fixtures:** `fog_height` (a hollow between two banks with posts, seen from above the layer) and `fog_height_inside` (from inside it), each with the flip that is the falloff and a tag of
  its own in `test_fixturescenes`; their lavapipe baseline entries were rendered from scratch blobs.

## Where it differs from the plan

- The plan names one fixture with a camera above and one inside; a scene has one primary camera, so the two views are two fixtures.
- The plan's step 5 names a flat floor. The oracle's surface leans, seen by an orthographic camera, so that one column covers a range of heights and distances and every pixel's point has a closed
  form; a floor under a level camera would be a line.
- D3 (A) says one group. The mist has a `vec4` of its own rather than two lanes of a shared one, because HK9's contract (the gather lane) names its clock `surfaceClock.x` and `.y`. At merge keep
  both groups; `scene_ubo.glsl` declares them in C++'s order. `test_materials` looks members up by name, so it needs `surfaceClock` in its table once a blob declares it.
- The inspector's base field is greyed while the falloff is 0: the scene keeps neither key then, so a base typed first would be lost.
- The fields are after `shadowSplitLambda` in `RenderSettings`, so initialising by position up to the fog colour is unchanged.

## Not built

- Step 6, the owner's: eyes on the mist on a real GPU and the fog block's cost. Fog on the sky is not in the plan.
- The blobs: shader batch W6-1 is built on the owner's PC with the pinned compiler (`frag.spv`, `frag_compact.spv`, and, because each declares the whole scene block, `vert.spv`, `sky_vert.spv`,
  `sky_frag.spv`, `grid_vert.spv` and `world_shape_vert.spv`). With the blobs committed before the batch, `test_materials` fails (the seven declare 13 of the 15 members), `test_gpupass` fails
  the drawn mist, and `fixtures.py check` differs on `fog_height` and `fog_height_inside`.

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

### Steps 4 and 5 (25 December 2026, scratch blobs on lavapipe)

- Seen failing first: with the committed blobs the drawn mist was 0.51 to 0.90 of a visibility off the twin (the distance law matched it to 0.00049), and `test_materials` named each of the seven
  blobs that declare 13 members and the missing include.
- Planted faults in a copy of `fog.glsl`, each caught by `test_gpupass`: the crossing case ignoring the thinning above the base; the density taken at the surface's height and not as the mean;
  the upper end used above the layer; a wrong term in the series (0.0021 off in the three other views and under the tolerance; the thin-falloff view was added for it and reads 0.015).
- `tools/shader-equivalence.sh --base-ref a31947d --all --control`: every entry IDENTICAL to the scratch build of the GLSL before this step, and the control DIFFERENT.
- No validation or synchronization-validation message from `test_gpupass` with the Khronos layer forced on by `VK_LOADER_LAYERS_ENABLE` (shown loaded by `test_device`'s deliberate hazard).
- The scratch compiler reports no warning for any of the eighteen jobs or for a surface shader that reads the clock and calls `SurfaceFog`.

## Local

The rows W6.L09a to c and W6.HK7.01 to 03 in [the local testing queue](../../2026-12-05-local-testing-queue.md):

- MSVC build with `-DSUPERSONIC_WERROR=ON` and the suites: no warning, 0 failures.
- The editor: the two fields under Fog; the base greyed at falloff 0; both kept across save and load.
- After W6-1: eyes on mist in hollows (the layer-clamped form against what was expected), and the fog's cost with `--gpu-timers` on the integrated chip and both laptops.

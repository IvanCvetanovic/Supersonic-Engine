# HK5: Shadow settings

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The item is in [items-wave-6.md](../items-wave-6.md).

Wave 6, lane w1 | UPGRADING entries: five, additive | no shader, no blob, no script ABI, no state hash, no replay or scene value moves

Built in the cloud on 24 December 2026 (branch `cloud/w6-frame`), GCC 13.3 and lavapipe.

## Built

1. `RenderSettings::{shadowDistance, shadowSplitLambda}` (60, 0.85), scene keys `ShadowDistance` and `ShadowSplitLambda` written only when not the default, two inspector drags under undo.
2. The renderer hands them to `ShadowCascades::Build`; a reach past the camera's far plane is said once in the log. A distance or lambda that is not a finite number is the default.
3. `ShadowMapSizes` (`core/ShadowSettings.hpp`), `GameManifest::lampShadowMapResolution` (0 follows `shadowMapResolution`), `ResolveShadowMapSizes`, `ShadowSettings::MemoryBytes`; a log line at non-default sizes only.
4. `ShadowQualityControl` (sizes and a cap on the reach) published by the windowed app; `VulkanRenderer::ApplyShadowResolution` replaces the maps between frames: `ShadowMap` and `PointShadowMap` split into `Build` and `Adopt`, so replacements are made before anything is swapped, the render passes and pipelines stay, the three descriptors are written again, the shadow cache is emptied, and a failure keeps the old maps. `PlayerSettings` has `Video.ShadowMapSize`, `LampShadowMapSize` and `ShadowDistance`.
5. `--shadow-maps <sun>[,<lamps>]` (one number is every map), 16 to 4096, refused by name; refused beside `--headless`.

## Where it differs from the plan

- The distance is a CAP from the player's side (D9, as recommended): the effective reach is the smaller of the scene's and the cap.
- D8: the quality control lives with the app and outlasts a scene load.
- The plan's "a stored md5" for step 2 became a same-run comparison in `test_gpupass` (naming 60 and 0.85 is the picture of naming neither), which is the suite's own convention (a CPU or same-run oracle, never a recorded picture), and `tools/fixtures.py diff` against the tree before the wave (0 pixels).
- `Resize` is `Build` plus `Adopt`, for the all-or-nothing replacement.
- PCF radius and bias of the point lamps **stay fixed**: five taps at `0.006` of the major axis and a depth-space bias, the same angle at every cube size (about 1.5 texels apart at 512, 9 at 3072). A change would be GLSL, which this wave may not build, and would move every point-lit picture. The sun and spot 3x3 PCF step by one texel, so their soft edge narrows as their maps grow.
- `--shadow-maps` overrides the manifest only: a game's own runtime request (`ShadowQualityControl`, so a `PlayerSettings::Apply` of saved sizes) still replaces it.

## Not built

- The fixture `tests/fixtures/point_shadow_sizes` (plan step 3). Adding one entry to the committed llvmpipe baseline means re-recording all of it (`tools/fixtures.py` refuses to add at another commit, build or validation state), and the wave's rule is that nothing is re-recorded. The picture check is `test_gpupass`: a point lamp's shadow against the geometry at cube sizes 512, 1024 and 3072.
- The plan's grep of Penumbra and Magic Portals for `shadowMapResolution`, `ShadowCascades` and `RenderSettings`: neither game's sources are on the cloud box.
- A seventh GPU stamp for sun against lamps (the plan does not propose it).
- A UI for the sizes: a game's options screen (or the editor) has to ask `ShadowQualityControl`; the editor has no quality panel.

## Local

- MSVC build with `-DSUPERSONIC_WERROR=ON`; `test_cascades`, `test_serialize`, `test_undo`, `test_gameruntime`, `test_launchoptions`, `test_savegame`, `test_gpupass`. Expect no warning and no failure.
- A validation tree on a real driver: `test_gpupass` with `SUPERSONIC_REQUIRE_VALIDATION=1`, plain and under `VK_LAYER_VALIDATE_SYNC=1`. Expect no message (on lavapipe there was none).
- `--gpu-timers` Shadow ms on the four machines with `--shadow-maps 1024,1024`, `2048,1024`, `3072,1024`, then `2048,512`, `2048,2048`, `2048,3072`, on a scene with a sun and both kinds of lamp. Recorded, never gated; HUSK's 172 ms at 3072 and 52 ms at 1024 on its small chip is the one number to set beside it.
- Eyes: sun shadow edges at 1024, 2048 and 3072 and a point lamp's at 512 and 3072 (the sun's sharpen with size; a lamp's stays about as wide). The hitch of a resize, once a game has a graphics row that asks for one.

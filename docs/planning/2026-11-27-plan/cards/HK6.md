# HK6: the scene's depth as a texture (stage B, the C++ half)

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The item is in [items-wave-6.md](../items-wave-6.md).

Wave 6, lane w1 | UPGRADING entries: "HK6, step 7" and "HK6, step 8" | Built in the cloud on 24 December 2026 (branch `cloud/w6-frame`), GCC 13.3 and lavapipe. **Stage B, steps 6 to 8 only. Nothing
reads the depth yet, and it is recorded only when something asks.**

## Built

- **The contract** (`src/renderer/SceneDepth.hpp`): the CPU twin of turning a stored depth into a view distance and back (perspective and orthographic), and the pixel a fragment reads. Its comment
  is the rule a consumer follows: D32, one sample, opaque surfaces only, a 1x1 stand-in holding 1.0 when nothing asked, not bit equal to the scene pass, so a consumer applies its own bias.
- **The prepass** (`src/renderer/DepthPrepass.hpp`, `RenderSystem::GatherDepthPrepassDraws` and `RenderDepthPrepass`): a depth image at the render target's size, written before the scene pass by the
  shadow pass's shaders from the camera, back faces culled, no bias, skinned meshes through the skin path. Blended and cut-out surfaces are not in it; a mesh of several sections contributes its
  uncut ones. An explicit barrier hands it to the fragment stage. Its cost is in the `Scene` row of `--gpu-timers` (it is recorded after the shadow stamp), and it has a debug label of its own.
- **The request** (`src/core/SceneDepthControl.hpp`): `Request()` through the registry context for a layer or a game, or `VulkanRenderer::RequestSceneDepth()`. A request is for one frame. A headless host
  publishes none.
- **The binding:** set 0 binding 14 (`VulkanPipeline::kSceneDepthBinding`), a sampled image with no sampler, in the full and compact sets, written per frame in flight: the prepass's image in a
  frame that records one, else the stand-in. `kSceneFragmentSamplers` (13) and `kSceneFragmentSampledImages` (14) each have a `static_assert` against 16, and the device's `Limits:` line names them.
- A `[Counts]` row, `Depth prepass draws`, only when non-zero (`tools/speed.py` and `tools/speed/counts.json` carry it as zeros).

## Where it differs from the plan

- The request is on the renderer and in the registry context, not `RenderSystem::RequestSceneDepth()` (HK14's text): the renderer owns the frame, and a layer has no renderer to call.
- On a device that cannot sample D32 the prepass image is D16 (not seen: D32 is what lavapipe and the desktop GPUs offer).
- Test seams: `VulkanRenderer::SetAfterSceneDepthForTest` (records a copy of the image) and `GetSceneDepthExtent` (what binding 14 of the last frame reads).

## Not built

Stage A, the grade (waits for S21, decision D2). Step 9, the measurement (the owner's machines). Step 10, a fragment blob so cut-outs occlude (only if step 9 and a consumer ask). Stage C, ambient
occlusion (not scheduled). No shader reads binding 14, there is no quality setting and no ABI.

## Verified

- `test_camera` (911 checks): the twin against both camera types. `test_gpupass` (870): with nothing asking, no prepass and the same pixels; asked either way, the same scene pixels bit for bit,
  and the depth read back equals the analytic depth of planes, orthographic and perspective, again after a resize; blended, cut-out, hidden and inactive surfaces are not in it; binding 14 follows.
  `test_materials` (the layout of both sets), `test_device` (the GPU's two limits), `test_speed` (the row), `tools/speed.py check` (the four scenes' rows equal).
- Faults planted and caught: cut-outs not excluded, blended not excluded, cut sections not excluded, front faces kept instead of back, no rebuild on a resize (caught after the seam was changed
  to hand out the image's own size), the two projections swapped in the twin, the binding not written, the binding left on the image after the request stopped. The barrier left out gave 10
  `SYNC-HAZARD` and 15 `VUID` messages under synchronization validation.
- `tools/fixtures.py diff` against the tree before the wave: 11 of 11 identical, with the full scene set and with `--compact-scene`.
- `tools/check.sh validation` passes. Its first run failed on `test_gpupass`'s own descriptor pool for the scene set (no sampled image), which the
  driver here had allowed; the pool now budgets `kSampledImagesPerSceneSet`, as a game's own pool for that layout must.

Not observable yet: that the descriptor's own contents are right (no shader reads it); the first consumer's pictures are that test.

## Local

Queue rows W6.L07a and W6.L07b. No shipped consumer asks for the depth, so to measure the prepass make `VulkanRenderer::takeSceneDepthRequest` return `true` in a scratch copy (not committed),
build Release, and compare `--gpu-timers` with and without it.

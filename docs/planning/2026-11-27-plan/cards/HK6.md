# HK6: the scene's depth as a texture (stage B, the C++ half), and the colour grade (stage A)

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The item is in [items-wave-6.md](../items-wave-6.md).

Wave 6, lane w1 | UPGRADING entries: "HK6, step 7" and "HK6, step 8" | Built in the cloud on 24 December 2026 (branch `cloud/w6-frame`), GCC 13.3 and lavapipe. **Stage B, steps 6 to 8 only. Nothing
reads the depth yet, and it is recorded only when something asks.** Stage A, the colour grade, was built on 26 December 2026 and landed on 29 December 2026 with shader batch W6-2 (below).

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

Step 9, the measurement (the owner's machines). Step 10, a fragment blob so cut-outs occlude (only if step 9 and a consumer ask). Stage C, ambient
occlusion (not scheduled). No shader reads binding 14, there is no quality setting and no ABI.

## Stage A, the grade (batch W6-2, landed 29 December 2026)

- `RenderSettings::Grade` (lift, gamma, gain, saturation; identity by default), the `"Grade"` scene object written only when not the identity, an inspector section with a reset, undo and Play/Stop.
- In `bloom_composite_fx.frag`, the finishing composite S21 B1 adds (not in `bloom_composite.frag`): after the encoding and before the vignette, on the encoded value in every encoding, `DisplayEncoded` included. Per channel `pow(max(gain * (c + lift * (1 - c)), 0), 1 / gamma)`, then a saturation about Rec. 709 luma. Ten numbers in three `vec4` (the block is 96 of the guaranteed 128 bytes). `NeedsFinishing` says yes only for a grade that is not the identity, so a scene without one still runs the plain composite.
- A render texture's composited picture keeps the grade, as it keeps the exposure and the operator, so a HUD image or a screen-overlay quad of it reads as the view does. A surface wearing the texture samples the scene image, which is not graded, and is graded once, with the view around it.
- No lookup table (D10: parametric first; a table waits for artists' tables).
- Proof, scratch blobs on lavapipe only: a ramp through `BloomPass` within 1/255 of the CPU twin in `LinearHdr` and `DisplayEncoded` with all ten numbers away from the identity, gamma and gain swapped as the control; a shader with the lift applied wrongly fails it; every fixture picture unchanged.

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

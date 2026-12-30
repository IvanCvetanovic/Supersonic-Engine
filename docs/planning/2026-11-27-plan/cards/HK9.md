# HK9: a game's own surface shaders

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [the Wave 6 items](../items-wave-6.md); [tracker](../../2026-11-27-plan-tracker.md).

Built in the cloud on 24 December 2026 on branch `cloud/w6-gather`, commits `HK9, step 1` to `HK9, step 6`. Status: in review. Step 5 (the sample shaders) landed on 29 December 2026 with shader batch W6-2, blobs by the pinned compiler; step 7 (the lit hook) is not built.

## As built

- **The contract (step 1).** `assets/shaders/surface_interface.glsl` (written first under `src/renderer/surface/`), what a shader is written against, and `renderer/SurfaceContract.hpp`, the same numbers in C++. `test_materials` holds the include to `shader.frag` and the header by reading their text.
- **The data (step 2).** `MaterialComponent::surfaceShaderPath` and `surfaceParams[3]`, scene keys `SurfaceShader` and `SurfaceParams` written only when set, `AssetKind::SurfaceShader` (so the packager's missing-file check and the asset watcher see the path), the inspector's path box, `.spv` drag and three rows, undo, and the resource signature (only for a material that names one). `RenderSystem::BuildRecord` is public and writes the twelve numbers into the record only for a draw whose shader was built. The records of `AllPasses` and `MainScene` were pinned by `test_device` before any change and have not moved.
- **The clock (step 3).** `SurfaceClock` (`core/SurfaceClock.hpp`): world and real seconds, wrapped at 4096, advanced beside the animation; `UniformBufferObject::surfaceClock` at its end, uploaded every frame.
- **The registry and the plan (step 4).** `SurfaceShaders` (`renderer/SurfaceShaders.hpp`) builds a pipeline per (path, opaque or blend equation, biased) when the sync meets it; `ScenePipelines` binds it; `PlanPass` and `BlendRuns` cut on the shader id; the `[Counts]` row `Surface shader fallbacks`, last, with zeros added to `tools/speed/counts.json` for the four scenes (nothing else in that file moved).
- **The CMake function (step 6).** `supersonic_add_surface_shader(target source.frag dir)` (`cmake/SupersonicSurfaceShaders.cmake`), with the engine's compiler and pin guard; `tests/subproject` builds one shader where there is a compiler.

## Where it differs from the plan

- The include was written in `src/renderer/surface/`, because that session wrote nothing under `assets/shaders`; step 5 moved it to `assets/shaders/`, beside the samples, so that a sample needs no `-I`. `assets/shaders/fog.glsl`'s comment still names the old folder: changing it would make the blobs of every job that includes it stale, so it waits for the next change to that file.
- D3 taken as option A. The C++ half is in step 3; the `scene_ubo.glsl` member came with shader batch W6-1, so `SURFACE_TIME_WORLD` and `SURFACE_TIME_REAL` compile from that batch on.
- **The plan says an invalid module is stopped by the header check and the driver. Lavapipe does not stop a cut-off one: it segfaults inside `vkCreateGraphicsPipelines`** (a module cut at a word boundary, entry point present). So the engine checks more than the header: every instruction fits, every function is closed and every called one is there, and a fragment `main` exists. It is still not a validator. A complete module with a broken instruction (an unknown type id, an unknown pointer id, an unknown opcode) lavapipe refuses with `ErrorUnknown`, which the registry reports and counts.
- Step 5 builds the three samples of [the Wave 6 items](../items-wave-6.md) (lava, hologram, shield). This card first listed another set (an unlit tint, a dissolve, water and a lit recipe); the items' set was built, since a lit sample needs step 7's hook and the other three are each a variation a game can write from these.
- The registry's device test is in `test_gpupass`, which has a real render pass, not in `test_device`. Its SPIR-V is assembled by hand (`tests/SpirvFixtures.hpp`): this box has no GLSL compiler.
- There is no path that changes MSAA while running; `SurfaceShaders::Rebuild` is for a second `SetOffscreenRenderPass`, and is tested directly.
- The subproject probe was run here with the stand-in compiler of the shader tool's test, never with a real glslc. The guard's branches (the pin writes the asked folder, another compiler writes the build tree) were probed by hand with a lock that has a row.

## Not built, and why

- Step 7, stage B (the lit hook in `shader.frag`): changes the stock shader's blob; a later batch.
- No script ABI (D21).

## Step 5, the samples

- `assets/shaders/surface_lava.frag` (opaque, self-lit veins that flow with the world clock), `surface_hologram.frag` (alpha blended, scanlines and a fresnel rim) and `surface_shield.frag` (additive, pulsing bands and a rim; `SurfaceFog(c) - SurfaceFog(0)`, so the fog dims what it adds and adds nothing of its own). Three rows of `cmake/ShaderJobs.cmake`; each reads at most `SURFACE_PARAM0` and `SURFACE_PARAM1`, written out in its header comment.
- CPU twins in `renderer/SurfaceSamples.hpp`, each its shader line for line without the fog.
- `test_gpupass`: each on a quad turned about y, nine pixels of the HDR scene image against the twin within 0.01 linear at two world times, with controls that must fail (the parameter lanes shifted, the two vectors swapped, the first time held to the second picture, the stock shader). A missing `.spv` is NOT CHECKED; on a compact scene set it asserts the stock draw and the fallback count.
- The fixture `tests/fixtures/surface_lava.scene` (all three samples, a flip each) and its lavapipe md5, which came from scratch blobs; the pinned compiler's blobs render the same picture (the cloud's check of the landed commit, 30 December 2026).

## Limits

- Shadows are drawn from the component's own cutout, never by the custom shader: what a shader discards still casts.
- Not offered with the compact scene set.
- The engine does not validate SPIR-V. A complete but wrong module, or one that breaks the contract (another binding, a varying the vertex stage does not write), is the driver's to refuse or is undefined behaviour.
- A pipeline is built on the render thread the first time the sync meets it; with many distinct shaders in one scene load that is a hitch there.
- A `.spv` changed on disk is read at the next start, not while running; the CMake function does not track a shader's own includes.
- The clock advances while the game plays or is stepped, like the animation: in the editor's Edit mode a shader's time stands still.

## Local (the owner's machines)

The same rows are in the [local testing queue](../../2026-12-05-local-testing-queue.md), Wave 6.

1. MSVC build with `-DSUPERSONIC_WERROR=ON`, then `ctest -C Release`: zero warnings, 0 failures.
2. With the pinned glslc, a game shader that includes `surface_interface.glsl`, built by `supersonic_add_surface_shader` in a game's tree (or `tools/check.sh options`): the `.spv` is written where asked, and the material draws with it under the validation layers with nothing reported. A second configure with another glslc, once the lock has rows, writes into `<build>/shader-scratch/surface/`.
3. Eyes: that shader on a mesh, opaque and Transparent, under each blend mode, in fog, with and without `GroundBias`.
4. Pipeline creation time on the 780M and the RTX 3060, with and without the pipeline cache, for 1, 10 and 50 distinct shaders (the `Surface shader pipeline built` log lines and the frame that shows them); `--gpu-timers` with 1 and 50 distinct shaders.
5. The bad-blob leg (W6.L11), on each real GPU: a `.spv` cut off after the header and one cut inside a function must be refused by the engine (a `[SurfaceShaders]` line, stock shader, the process lives). Then a complete module with one corrupted instruction (an `OpLoad` naming a type id that does not exist, and an unknown opcode): record whether the driver returns an error the engine reports, accepts it, or crashes.
6. After batch W6-2: the three samples on a mesh, eyes, and a shader that reads `SURFACE_TIME_WORLD` (they do), which stops on pause and follows the time scale.

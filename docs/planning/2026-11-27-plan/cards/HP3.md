# HP3: Render-to-texture on a camera (scopes, monitors)

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is `#### HP3:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 3-5.5 person-weeks (guess, the row's) | depends on: HP2 (built), F8 (built) | UPGRADING entry: additive

A camera can draw into a picture instead of the screen, and a material, a HUD image or a screen overlay quad can name that picture as `rt:<name>`. Off by default: a camera has no target unless it is given one, and a scene with none allocates nothing and records the same commands as before. Pure rendering: no tick, hash or aim test reads any of it. Portals and mirrors (an oblique near plane) are NOT built.

**Built today (checked against the code at `1cc0e4a`)**
- `CameraComponent` (`src/core/Components.hpp:281`) has no target. HP2 added `enabled`, `priority`, `renderLayerMask`, `clearMode`; the codec reads them at `ComponentCodec.cpp:1764` on and writes the new ones only when not default. `FindPrimaryCamera` (`core/EcsUtils.hpp:38`) picks the main camera; `CameraViews::Overlays` (`core/CameraViews.cpp`) the views drawn over it.
- The scene pass is one `VulkanOffscreen`: HDR `R16G16B16A16Sfloat` colour with MSAA, depth, a single-sample resolve that is left in shader-read, a bloom and tone-map composite (`BloomPass`) into an `R8G8B8A8Unorm` output, and an ImGui texture id for that output. Its render pass dependencies cover write-after-read and read-after-write against fragment sampling. It is compatible with the scene pipelines when built with the same sample count.
- `TextureRegistry` (`src/renderer/TextureRegistry.hpp`) makes ids from a path (`acquire`, `.cpp:284`) and material sets from five ids (`AcquireMaterialSet`, `.cpp:384`), dropped with `Invalidate`, which also bumps `Generation()`. It has no entry for an image something else owns, and `get(id)->image` is required by the set writer.
- `RenderSystem::SyncResources` resolves every material path to an id; `RenderSystem::GatherDraws` culls by frustum and layer mask; `RenderSystem::Render` appends instance records into one vector a frame (`kMaxInstances` 65536), and only the first call clears it.
- `VulkanRenderer::DrawFrame` (`VulkanRenderer.cpp:2110`) records shadows, the depth prepass, the scene pass (with HP2's overlay views, each with its own uniform, froxel lists and set from `prepareOverlayView`, `:2036`), bloom, the screen overlay (`resolveOverlaySets`, `:3121`), UI image uploads and ImGui. Cascades are fitted to the main camera; a fragment outside a cascade is treated as lit.
- UI images by path come from `UIImageStore::Acquire`, which remembers a failure; the HUD draws them as ImGui commands, so the draw data of the frame names every picture the UI shows.
- `AssetRefs::ForEach` visits every texture path for watching, prefetch and repointing; a name that is not a file would be watched and decoded in vain.

**Design**

1. **Camera** (`CameraComponent`): `std::string targetTexture` (empty: none), `uint32_t targetWidth` and `targetHeight` (512), `uint32_t targetInterval` (1: every frame), `bool targetFollowsMain` (false). A name is `[A-Za-z0-9_.-]{1,64}`; a leading `rt:` is accepted and stripped. Codec keys `TargetTexture`, `TargetWidth`, `TargetHeight`, `TargetInterval`, `TargetFollowsMain`, each written only when not default.
2. **A camera with a target is neither the main camera nor an overlay**: `FindPrimaryCamera` and `CameraViews::Overlays` skip it, whatever its `isPrimary` and `clearMode`, and `CameraViews::List` calls it `Texture`. It is cleared to the scene's colour and draws the sky; `clearMode` is not read. Its pose is its own `position` and angles (a `CameraRig3D` can drive them), or the main view's when `targetFollowsMain` (a scope); its aspect is width over height in both cases.
3. **Selection** (`core/RenderTextures.hpp`, pure): every camera with a valid name, enabled or not, wants a target; at most `kMaxTargets` 4, sides held to 16..2048, at most `kMaxPixels` 2048 x 1024 pixels in all. The budget goes to targets that are drawn before targets that only keep a picture; ties for the budget and for a name are settled by higher priority, then later `EntityIds::Before`; the refused are reported once. A target is DRAWN only if its camera is enabled and active. A target that stops being drawn keeps its last picture (a switched-off monitor freezes).
4. **Targets** (`renderer/RenderTextureTargets`): one `VulkanOffscreen` per name, made with the scene's sample count, cleared to black in the frame that makes it (so that a sampler never meets an undefined image), rebuilt when the size changes and dropped when no camera names it. A dropped or replaced target is kept until the frames in flight that could read it are done, then destroyed; no `waitIdle`.
5. **Names** (`TextureRegistry`): a path starting `rt:` is answered with a render texture id, made the first time it is asked for and kept, never read from disk; until a target exists it samples black, so no order of loading matters. Each name has two ids: the SCENE image (linear, the HDR resolve), which materials sample, and the DISPLAY image (the composite), which `ScreenOverlay` quads sample and `UIImageStore` answers for `rt:` paths. Pointing an id at another image drops the material sets naming it and bumps `Generation()`.
6. **No feedback**: while a target is drawn, every `rt:` id in a material set is the black texture. No view of a render texture can sample a render texture, so nothing samples itself and there is no ordering between targets.
7. **Skip when unsampled**: a target is drawn only if something this frame will show it: a visible, active renderable whose material ids include its scene id, on a layer a main or overlay view draws and inside that view's frustum; or an active particle emitter wearing it; or an overlay quad naming it; or an ImGui command drawing its UI picture.
8. **Interval**: a sampled target is drawn when it has never been drawn, or when `targetInterval` frames have passed since it was; `0` is read as `1`. Frames of the renderer, not ticks.
9. **The pass**: after the shadow passes and before the main view's depth prepass, in priority order. Each has its own uniform, froxel lists and scene set (the overlay view code, generalised), shares the main view's cascades, lamps, probes, LOD choice and palettes, draws geometry, particles and the sky (no world shapes, editor grid or debug lines), and its composite runs with the main target's bloom settings. Its instance records come from the frame's one vector, of which the render textures together may take a quarter.
10. **Counters**: `Stats` gains `renderTextureViews` (targets drawn this frame), `renderTextureSkipped`, `renderTextureDrawn` (entities drawn in them) and `renderTexturePixels` (drawn this frame); `--frames` prints the first two and the last as `[Counts]` rows when not zero.
11. **Assets**: `AssetRefs` does not visit an `rt:` value (nothing to watch, prefetch, package or repoint).
12. **Editor**: the Inspector's camera section gets the five fields and a preview (the UI picture, so the inspector itself keeps the target drawn), and the Cameras panel lists the role.

**Steps**
1. This card (commit alone).
2. The pure half: camera fields, codec, `core/RenderTextures`, main and overlay selection, `AssetRefs`; new suite `tests/test_rendertexture.cpp` (`add_engine_test`, counts, README row). Red first against stubs.
3. The GPU half: registry ids, `RenderTextureTargets`, the pass, skip, interval, size changes, removal, no feedback; cases in `tests/test_gpupass.cpp`.
4. UI and overlay quads (display image), ImGui use detection.
5. `[Counts]` rows, inspector and panel.
6. `tests/smoke/monitor.scene`, ARCHITECTURE.md, queue rows, tracker, `## As built`.

**Tests and controls**
- Selection: a disabled, inactive or unnamed camera; the primary camera with a target is not main; the budget by count, pixels and name, at its edges; the interval rule at 0, 1 and 3 and on a new target. **Control** per rule: the same camera without the field is what it was.
- The codec round trips the five fields and a camera without them writes the bytes it wrote; `AssetRefs` lists no `rt:` path, and still lists a file next to it.
- Device (lavapipe): a camera looking at a red surface, a main view showing a surface that names `rt:t`: the main picture is red there. **Control**: without the camera it is not.
- A target nothing shows is not drawn (counter) and one a surface behind the camera names is not drawn either; **control**: in view it is.
- Interval 3 keeps the old picture until it elapses; **control**: interval 1 shows the new one at once.
- A surface inside the target's view naming its own texture is black, under validation; a resize keeps the picture right; removing the camera makes it black again.
- A screen overlay quad and a UI picture show the composited colours; a UI command drawing the picture is enough to draw it.
- The validation and synchronization layers report nothing (`VK_LAYER_VALIDATE_SYNC=1`), and the fixtures and the replay pins do not move.

**Owner decisions** (the simplest choice that does not close the other door; all recorded in the [local testing queue](../../2026-12-05-local-testing-queue.md), section 5)
- A target is the scene's sample count, format and composite; no per-target format, samples or post settings (the row's MSAA question: no).
- The budget is 4 targets, 2048 a side, one 1080p frame's worth of pixels in all; a camera over it gets no target (black), not a smaller one.
- A target camera always clears and draws the sky; `clearMode` and stacking views into a texture are not read.
- Render textures do not see render textures (black): no nested monitors and no one-frame-late feedback.
- A switched-off target camera freezes its picture.
- The interval is in frames.

**Not built**: portals and mirrors (oblique near plane, a mirrored frustum), a script ABI for targets, per-target resolution scale of the main target, mipmaps of a target, shadows fitted to a target camera (it shares the main view's cascades), a target's own LOD, world shapes and debug lines in a target.

## As built

| Commit | What |
|---|---|
| 7dad474 | This card |
| fcd3462 | The camera fields and codec keys, `core/RenderTextures` (names, selection, budget, interval, view, what would show a picture), main and overlay selection, `AssetRefs`, `tests/test_rendertexture.cpp` |
| db1e5af | `TextureRegistry` `rt:` ids, `renderer/RenderTextureTargets`, the pass, skip, interval, resize, removal, no feedback, `Stats` counters, five picture cases in `tests/test_gpupass.cpp` |
| 421ea6e | The display image for overlay quads and the HUD, detection from quads and ImGui commands |
| c1bf579 | The Inspector fields and preview, the `[Counts]` rows |
| e39cb70 | The camera's name held in place (`RenderTextureName`), found by the whole-suite run |
| 5b1efc3 | A picture case for which way up, on a surface and on the overlay |
| e37c264 | A check that a game's upload keys do not collide with a picture's (the row's key-collision test) |
| closing | `tests/smoke/monitor.scene`, ARCHITECTURE.md 5g, queue rows BK.HP3.01 to .06 and the owner decisions, tracker, this section |

**Differences from the design.** The Cameras panel needed no change (its role text comes from `CameraViews::RoleName`, which got `Texture`). A target is also rebuilt when the scene's sample count changes. `renderTextureSkipped` counts every target not drawn in a frame, whatever the reason (disabled, unseen or not due). `targetTexture` is not a `std::string` but a `RenderTextureName` held in place: with a string, `test_camerarig`, which compares two cameras byte for byte, failed at the whole-suite run, and a camera that stays a plain value is the better property to keep. So it needs no exemption from the drift lint (which reads strings) and `tests/test_assetwatcher.cpp` is as it was.

**Seen to fail before their code.** `test_rendertexture` against stubs: 59 of 99 checks. The five picture cases of `test_gpupass`: 49 failed checks. The overlay and HUD case: 6. The `[Counts]` rows: 1. The Inspector case: 8.

**Controls (each mutated in the renderer and restored).** No hiding of `rt:` ids inside a picture: 3 failures. No skip when unseen: 6. No interval: 4. No detection of UI commands: 1. No detection of overlay quads: 2. An upload no longer winning over a picture's path: 1.

**Also controlled.** A name buffer four characters shorter: 4 failures of `test_rendertexture`. The target camera rolled half a turn: 7 failures of `test_gpupass`, the upright case among them. (A flipped viewport is no control for that case: it reverses the winding and culls everything.)

**Seen on the way.** `test_camerarig` failed at fcd3462 to c1bf579 (the string member), and passes from e39cb70. The first smoke scene used a cube for the screen and showed the picture tinted and upside down, which is the cube primitive's own vertex colours and `v`, not the picture; the scene uses a quad.

**Checks run** (GCC 13.3, Release with `SUPERSONIC_WERROR=ON`, lavapipe under Xvfb). Every target built with no warning. `ctest` with `SUPERSONIC_REQUIRE_DEVICE=1`: 133 entries, 0 failed, 4 Skipped (`test_json`, `test_inputmap` and `test_savegame` for want of a comma locale, `test_hotreload` as root). `test_rendertexture` 128 checks; `test_gpupass` 1126, again with the validation and synchronization layers forced (0 messages), in the compact scene set and on a 1.0 instance (both before the last three added checks); `test_device` 438 under the layers. `tools/check.sh docs` passes. `tools/fixtures.py check`: all 14 pictures match the recorded baseline for this device, so a scene with no target draws as before. `monitor.scene` through the engine as a packaged game, under the layers: no message, and the screen and the HUD picture agree.

**Not run.** Nothing on MSVC, on a real GPU or on a laptop (queue rows BK.HP3.01 to .06); no `tools/check.sh validation` (it needs a second build tree and the disk is shared; the validation and synchronization layers were forced on the Release suites with `VK_INSTANCE_LAYERS`, and `test_device`'s hazard control showed them active); no sanitizer build.

**Review fixes** (each with its test first). A cut-out surface wearing a picture that casts a shadow was sampled by the shadow passes before a new picture had a layout (a validation error) and its pass was served from the cache after the picture changed: new pictures are now cleared before the shadow passes, and each draw stamps the picture into the pass's signature. The budget of pictures now goes to the cameras that are drawn before those only keeping one (design 3).

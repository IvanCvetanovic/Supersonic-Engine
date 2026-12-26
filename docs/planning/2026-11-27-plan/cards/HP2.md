# HP2: A second camera view and a view-model pass

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is `#### HP2:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 4-8 person-weeks (guess, the row's) | depends on: S21 (group A, on the base) | UPGRADING entry: data and behaviour

A game can have a second camera that draws over the first one: its own lens (field of view, near and far plane), its own set of objects (by layer), and a depth-only clear so that what it draws is never cut off by the world (a weapon in first person). A scene with one camera and default masks is drawn by the same draw calls with the same bytes: the new fields all default to what happens today, and no pinned value, replay hash or fixture picture moves.

**Built today (checked against the code at `0ff77a8`)**
- `VulkanRenderer::DrawFrame` (`src/renderer/VulkanRenderer.cpp:1966`) takes one `CameraComponent` and one `VulkanOffscreen`. From that camera come `view` and `proj` (`:1981-1983`), the UBO (`cameraPosition`, `clusterParams` = target size and the camera's near and far, `:2150`), the froxel grid (`ClusterGrid::Assign`, `:2180-2215`), the cascades (`:2234`), the culling frustum (`:2260`), the LOD choice and the palette priority. There is no view index or layer anywhere.
- One descriptor set per frame in flight (`createDescriptorSets`, `:1516`) over one UBO, one cluster-range and light-index buffer (bindings 0, 6, 7) and one instance buffer (binding 11, `kMaxInstances` 65536). Binding 14 is the scene-depth image or its far-plane stand-in (`writeSceneDepthBinding`, `:609`). The layout is `VulkanPipeline::SceneSetLayoutBindings(compact)` (`VulkanPipeline.cpp:359`); the compact set has no bindings 5-7.
- `RenderSystem::Render` (`core/RenderSystem.cpp:1731`) clears the instance vector on entry (`:1744`), plans the opaque pass from instance 0 (`:2039`) and the blended and particle passes after it, and binds the scene set it is handed. `GatherDraws` (`:1624`) culls by the frustum; `GatherDepthPrepassDraws` (`:1399`) gathers the level and ground for the scene depth.
- The scene pass (`VulkanRenderer.cpp` around `:2650`) draws the sky and the world, then the world shapes and the editor grid, then ends. The depth attachment may carry a stencil aspect (`VulkanDevice::FindDepthFormat` picks `D32_SFLOAT` first).
- `CameraComponent` (`core/Components.hpp:272`) has projection, `orthoHeight`, `fov`, `nearPlane`, `farPlane`, pose and `isPrimary`; `RenderableComponent` (`:1259`) has `isVisible`, `castsShadow`, `sortLayer` and no layer mask.
- `FindPrimaryCamera` (`core/EcsUtils.hpp:37`) returns the first active primary camera in view order, else the first active camera. It is used by the app's render camera (`SupersonicApp.cpp:2311`), the camera input, the audio listener, the script camera block, `ViewportInfo`, the editor; `CameraRig3DSystem.cpp:33` has its own copy of the same loop.
- `ComponentCodec` writes the camera (`ComponentCodec.cpp:432`, read `:1755`) and the renderable (`:1566`, read `:2851`), writing the newer renderable keys only when they are not the default. Undo and Play/Stop go through the same codec (`SceneSerializer::SerializeSnapshot`), so a codec key is all undo needs.
- The state hash does not include cameras or renderables, and `CameraComponent` and `RenderableComponent` are already `Carry::Scene` in `RuntimeState`. No new component is needed.

**Design**

1. **Components.** `CameraComponent` gets `enabled` (true), `priority` (0), `renderLayerMask` (all 32 bits), `clearMode` (`Colour`, or `DepthOnly`, or `None`; `Colour`). `RenderableComponent` gets `renderLayers` (bit 0). A renderable is drawn by a view when `(renderLayers & renderLayerMask) != 0`. The `fov` and `nearPlane` overrides of the row are the second camera's own `fov`, `nearPlane`, `farPlane`, projection and `orthoHeight`: nothing else is added for them.
2. **Which camera is the main one** (`FindPrimaryCamera`, now const): among active and enabled cameras, the primary clearing colour with the highest priority (a tie keeps view order, so a scene with no priorities picks what it picked); else the primary with the highest priority that does not (a view-model camera left primary is drawn over the world camera, not instead of it); else the first whose `clearMode` is `Colour`; else the first. None enabled: null, as a scene with no camera. `CameraRig3DSystem` uses the same function.
3. **Which cameras draw over it** (`core/CameraViews.hpp`): every active, enabled camera other than the main one whose `clearMode` is `DepthOnly` or `None`, sorted by priority ascending and then `EntityIds::Before`. At most 4 (the four of highest priority; a note once). A camera left at `Colour` is not drawn, so a scene that has spare cameras today looks as it did. The view is **composed**: the pose (position, front, up, right) and the aspect of the main camera as the frame presents it, with the overlay camera's own lens, mask and clear mode. The overlay's own position and angles are not read.
4. **The frame.** `DrawFrame` takes an optional list of overlay views (none: today). The main view draws as today with its mask; then the world shapes and the editor grid, which so depth-test against the world; then each overlay: a depth-only `vkCmdClearAttachments` for `DepthOnly`, then `RenderSystem::Render` with the overlay's descriptor set, its frustum and its mask, without a sky, appending to the frame's instance vector. The vector is uploaded once, after all of them.
5. **Per view** (per frame in flight, made the first frame an overlay is drawn, in a pool of their own): a UBO (the main one with the overlay's projection and near/far), its cluster ranges and light indices (its own `ClusterGrid::Assign` over the same lights), and a descriptor set: each frame it copies the frame's main set and writes its own bindings 0, 6, 7 and 14 (the far-plane stand-in: an overlay has no scene depth to read). Lights, palettes, UV transforms, instances, shadows, environment and the 2D lights are shared. Cascades, scene bounds, LOD and palette priority come from the main camera alone.
6. **Layers.** The main view's mask filters its draws, its depth prepass and its particles (a particle counts as layer 0). Shadow casters and lights are not filtered: `castsShadow` stays the switch for a shadow.
7. **The app** composes overlays only when it renders through a scene camera (playing, or a packaged game); the editor camera draws every layer and no overlay.
8. **Persistence and editor.** Codec keys `Enabled`, `Priority`, `RenderLayerMask`, `ClearMode` on a camera and `RenderLayers` on a renderable, each written only when not the default. Inspector fields for them, and a **Cameras** panel (View menu) listing every camera with its role (main, overlay, not drawn, disabled, inactive), enabled, priority, clear mode and mask, and selecting on click.
9. **Counts.** `[Counts]` gets `Overlay views`, `Overlay drawn` and `Layer hidden` at the end, printed only when nonzero.

**Steps**
1. This card (commit alone).
2. The components, the codec, the selection rules and `core/CameraViews.hpp`, the new suite `tests/test_cameraviews.cpp` (`add_engine_test`, counts, README row), UPGRADING.
3. The layer mask in `GatherDraws`, the depth prepass and `Render`, the view options of `Render`, the stats and `[Counts]` rows; checks in `test_gpupass`.
4. The overlay pass and its per-view resources, the app's composition, the pixel checks in `test_gpupass`.
5. The inspector and the camera list panel.
6. ARCHITECTURE, README, queue rows, tracker, `## As built`.

**Tests and controls**
- Selection: defaults pick what they picked (two primaries: the same one); a disabled primary is passed over; priority breaks between primaries; an overlay camera is not the fallback while a plain one exists. **Control**: with the priorities swapped the other camera is picked.
- Overlays: `Colour` cameras, disabled and switched-off ones are not listed; order by priority then stable id; the cap. **Control**: ids swapped, the order swaps.
- Composition: pose from the main camera, lens from the overlay. **Control**: an overlay with its own position is drawn from the main one anyway.
- Codec and undo: a default camera and renderable write no new key (and the written text is the one before); every new field survives a round trip and an undo. **Control**: a non-default value writes its key.
- Renderer (`test_gpupass`, lavapipe): a view-model cube behind a wall is seen only with a `DepthOnly` overlay (**control**: `None`, hidden; no overlay: hidden); the pixels of a scene split between the main view and a same-lens overlay are those of the one view that draws all of it, lights and shadows included (**control**: a different lens differs); the main view's mask hides an entity (**control**: default mask shows it); per-view draw counts and `Layer hidden`; a second camera left at `Colour` draws the same pixels as none.
- Byte identity: `tools/fixtures.py check` against the recorded baseline, before and after; the four pinned replay scenes unchanged.

**Owner decisions** (the simplest choice that does not close the other door; all recorded in the [local testing queue](../../2026-12-05-local-testing-queue.md), section 5)
- An overlay camera looks from the main camera (its own pose unused). A later flag could let it use its own.
- A camera draws over only when its clear mode is not `Colour`; no split screen and no picture-in-picture.
- At most 4 overlay views, drawn after the world shapes and the grid; the sky only in the main view.
- Particles are on layer 0; layers filter neither shadows nor lights; cascades, LOD and palette priority are the main camera's.
- Main cameras of equal priority keep today's view order (the row's "entity index" tie-break would change which of two primaries an existing scene uses); overlays tie by stable id.
- Layers are bits with no names.
- No fixture entry: its picture would have to be recorded into the committed baseline, which is the owner's step (queue row); the view-model scene is a smoke scene.

**Not built**: split screen and picture-in-picture, a camera drawing to its own target or texture (HP3), layers on particles, a script ABI for cameras or layers, layer names, per-view post processing, a preview of an overlay in the editor, per-view scene depth.

## As built

On `cloud/bk-physics`, 26 December 2026. What the design says stands, with the differences below. No pinned value, hash, checksum or fixture picture moved, no shader was touched and no script ABI block was taken.

| Commit | What |
|---|---|
| c4f02dd | This card |
| ccd94e9 | Camera `enabled`, `priority`, `renderLayerMask`, `clearMode`, renderable `renderLayers`, the codec, the selection rules, `core/CameraViews.hpp`, `tests/test_cameraviews.cpp` |
| 0638889 | The layer mask in the draw gather, the depth prepass and `RenderSystem::Render`; `Overlay views`, `Overlay drawn`, `Layer hidden` |
| 38b0cb9 | The overlay views in `DrawFrame`, their buffers and sets, the app's composition, the picture tests, `tests/smoke/viewmodel.scene` |
| f583e3e | View > Cameras and the Inspector fields |
| closing | ARCHITECTURE 5f, README, queue rows BK.HP2.01 to .06, owner decisions, tracker, this section |

**Differences from the design**
- `DrawFrame` takes `std::span<const CameraComponent> overlays = {}`. The froxel assignment moved, unchanged, into `VulkanRenderer::assignClusters`, which each view calls with its own buffers; the "too many lights" warning is remembered per view.
- `CameraViews::Overlays` reports how many cameras were left out over the cap, and the app logs it once.
- The editor list and its roles are `CameraViews::List`, `RoleName` and `LayerList`; a camera under a switched-off entity reads "Inactive". The window is `editor/CameraListPanel`. The Inspector shows each layer mask as a node that says the bits set and opens to 32 boxes.

**Seen to fail first, and the controls**
- Selection, composition, codec and undo: 46 of 98 checks failed against stubs.
- Layers: 20 failures in `test_gpupass` and 3 in `test_speed` against stubs that ignored the mask.
- The overlay pass: 12 failures in `test_gpupass` against a `DrawFrame` that drew no overlay. Two defects planted in the finished code: an overlay reading the main view's froxels (the first version of the lighting test let it through, because its lamp reached most tiles; the lamp and the views were changed until it failed), and an overlay's opaque pass planned from instance 0.
- The list and the Inspector: 15 failures of 123 against stubs, then 8 of 142 before the fields. Three defects planted (a disabled camera listed as not drawn, a click that returns the old selection, a box that toggles the next layer): 4 failures.

**Checks run** (GCC 13.3, Release, `SUPERSONIC_WERROR=ON`, lavapipe under Xvfb)
- `test_gpupass` with the validation layer, with synchronization validation and with the compact scene set: no failure and no validation error.
- `tools/fixtures.py check`: all 14 pictures equal the baseline, as they did before the first change.
- The headless replay pins of MainScene, TimeStutter, RandomWalk, SignalDemo, AnimationDemo and CameraFollowDemo reproduce.
- The suites the change touches pass (`test_savegame` ends Skipped by its own line, as before), and `tools/check.sh docs`.
- `tests/smoke/viewmodel.scene` through the real engine as a packaged game: the held item over the wall with Depth Only, hidden with None, no validation error.

**Not run**: the full `ctest`, Clang, the sanitizers, MSVC, a real GPU, and `tools/check.sh` `frames`, `speed`, `bench` and `corpus` (the integration gate's and the queue's).

**Review fixes** (after the branch's review, each with its test first). A primary camera that only clears depth or nothing, the default for a view-model made in code, gives way to a primary camera that clears colour (design 2), so it is drawn over the world and not instead of it.

# HK3: Level of detail

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [the Wave 6 items](../items-wave-6.md); [tracker](../../2026-11-27-plan-tracker.md).

Built in the cloud on 24 December 2026 on branch `cloud/w6-gather`, commits `HK3 step 1` to `HK3 step 4`. Status: in review.

## As built

- **Component (step 1).** `LodComponent { levels: {filePath, distance, unskinned}, hysteresis 0.1 }`; level 0 is the entity's own `MeshComponent`. Codec key `"Lod"`, written only when there are levels. An `AssetRefs` row (watched, fetched, re-pointed). Inspector section and Add Component entry; undo, play/stop and duplicate go through the codec. `Lod::Select` (core/Lod.hpp) is the pure rule: up at the distance, down only below distance x (1 - hysteresis). `LodStateComponent` is what a frame resolved and chose: runtime only, in no scene and no hash.
- **Drawn (step 2).** `RenderSystem::SyncResources` resolves each level once (a file that does not load, or on a rigged unit a rig that is not the unit's, is refused with one log line); `Lod::Update` chooses a level from the camera once a frame, before the palette and both gathers; the opaque, blended and shadow-caster gathers draw the chosen mesh. Culling bounds, picking, physics and the material stay level 0's. Fixture `lod` (`tools/make_lod_fixture.py`): three units, three levels, three colours; flipped by removing the component.
- **Counted (step 3).** `[Counts]` rows `LOD 0 drawn`, `LOD 1 drawn`, `LOD 2 drawn`, `LOD 3+ drawn`, `Triangles drawn`, last, only in a scene with levels. `tools/speed.py` and `tools/speed/counts.json` gained them at zero (added lines only).
- **Rigid far level (step 4).** A unit at an `unskinned` level is drawn rigid: `GatherPalettes` gives it -1, does not count it as left out, and leaves it out of the demand that makes the camera choose.

## Where it differs from the plan

- The level is chosen once a frame by `Lod::Update`, not inside each gather, so the scene pass, the shadow passes and the palette cannot disagree.
- "The level must share the unit's rig" is compared by joint count, names, parents and inverse binds (within 0.001), not by names alone: the palette is built from the unit's inverse binds.
- `RenderSystem::SyncResources` takes an optional `AnimationLibrary*`. A caller that passes none cannot compare rigs, so a skinned unit takes only unskinned levels from it.
- The committed llvmpipe fixture baseline gained its `lod` entry by hand, as HK1's did, recorded by a build with the validation layers not loaded; the other values are untouched.
- `tools/make_lod_fixture.py --crowd` was added: it writes the two scenes the local timing row needs, into a git-ignored `lod_crowd_out/`.

## Not built, and why

- Step 5 is the local sitting below.
- Cross-fade or dither, a simplifier, per-section bounds, terrain chunk levels, impostors: not in the item.
- Not evaluating the pose of a unit drawn rigid: HS14.
- No script ABI (D21).

## Limits

- A level is culled by level 0's box, so levels should fill the same box.
- An unskinned level is the level file's vertices as the loader gives them, placed by the entity's transform: author it as a static mesh (no skin) in the pose it should stand in. A skinned glTF used as one is drawn with its raw vertices, not its rest pose: a scaled or turned armature above the joints gives another size or way up (measured on a copy of bender.gltf under a 0.5-scale armature node: 2.0 units tall raw, 1.0 skinned at rest). Baking the rest pose into such a level is not built.
- A level switches at once, with no blend: hysteresis stops flicker on a boundary, not the pop.
- That `VulkanRenderer::DrawFrame` calls `Lod::Update` is held by the `lod` fixture (`tools/check.sh fixtures`), not by a ctest suite. Removing the call was planted and the fixture failed.
- Editor picking and the collider of a unit are level 0's whatever is drawn.
- A prop on a socket of a unit drawn at an `unskinned` level still follows the animated joint, and so does an emitter that rides it: the body stands still and the prop moves. ARCHITECTURE.md "Sockets"; the decision is in the local testing queue, Section 5.

## Local (the owner's machines)

The same rows are in the [local testing queue](../../2026-12-05-local-testing-queue.md), Wave 6.

1. MSVC build with `-DSUPERSONIC_WERROR=ON`, then `ctest -C Release`: zero warnings, 0 failures.
2. `tools/check.sh fixtures` on each GPU (record a baseline first): in `lod` the near unit is a red and orange sphere, the middle one a green and yellow cube, the far one a blue and cyan pyramid, each with a shadow of its own shape.
3. `--gpu-timers` on the crowd, both laptops, each at 1920x1080, with and without levels, at two triangle counts (`--rings 8`, 256 triangles a sphere, and `--rings 32`, 4,096): `python3 tools/make_lod_fixture.py --crowd 2000 --rings 32`, then `--hidden --fixed-step --frames 300 --gpu-timers --scene lod_crowd_out/crowd_lod.scene` and `crowd_nolod.scene`. Expected `[Counts]` in `crowd_lod` (measured here at 640x360, the same aspect): `Drawables drawn: 1740`, `LOD 0 drawn: 46`, `LOD 1 drawn: 283`, `LOD 2 drawn: 1410`, `Triangles drawn: 23634` at `--rings 8` and `200274` at `--rings 32`; `crowd_nolod` draws the same 1,740 and prints no LOD row. Record Scene, Shadow and Total milliseconds; they are never gated.
4. A person flies the editor camera through the lod fixture scene and through the crowd: where the switch shows, whether it pops, and which distances HUSK would pick.

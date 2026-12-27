# HP4: Decals (placement, pooling, lifetime)

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is `#### HP4:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 1.5-3 person-weeks (guess, the row's) | depends on: HK10 stage A, S27, X2, HP14, HP1, HP9 (all built on this branch); projected decals (RM-Q40) are not built | UPGRADING entry: additive (new API, two optional keys in the surface table; no scene key, no component, no ABI change)

A bullet hole on a wall and a scorch mark on a floor, spawned where something hit, held in a bounded pool that drops the oldest, faded out after their time, stuck to what they are on (a door, a lift), and gone when it is gone. All of it is presentation: no number the simulation computes may change, in this run or in a replay, and a game that names no decal must draw and save exactly what it did.

**Built today (checked against the code at `1a502f8`)**
- A flat quad that lies on a surface without flickering: `MaterialComponent::groundBias` (`core/Components.hpp:1069`, HK10 stage A) picks a depth-biased variant of the blend pipelines (`renderer/ScenePipelines.hpp`). Stage B (projected) is not built.
- The blended pass: `RenderSystem::TransparentDraw` (`core/RenderSystem.hpp:455`), `RenderSystem::GatherDraws` (`core/RenderSystem.cpp:1680`, sorted by sort layer, then back to front, then sort key, then gather order), runs cut on blend, bias and shader, `BuildRecord` makes a draw's push record from its entity's components.
- A surface table names a decal: `SurfaceEntry::decal`, a `.material` (`core/SurfaceTable.hpp:28`, HP14). Nothing draws it. `MaterialLibrary` reads a `.material` (albedo colour, roughness, metallic, AO, the three maps; no blend mode).
- A hit gives a point, a normal, the entity and its surface: `ProjectileHit` (HP1, HP7 adds `hitbox`) and `PhysicsSystem::RayHit`.
- The weapon glue: `WeaponEffects::Impact` and `AfterProjectiles` (`core/WeaponEffects.cpp:58`, `:80`) play a hit's effect and cue inside the tick's `physics` step and write nothing to the simulation (HP9). The effects world keeps cosmetic things outside the simulation registry, emptied when `SceneGeneration` changes.
- Stable ids: `EntityIds::Of` (X2). The cosmetic random stream: `PresentationRandom::Key/Draw` (S27). The clock: `SimulationClock::tick` and `heldTicks`.

**Design**

1. **The pool** (`core/Decals.{hpp,cpp}`): `DecalPool`, held by the simulation registry's context, holds plain records (not entities, not components). Nothing that hashes, saves, checkpoints or runs scripts reads it, so no filter is needed and no entity slot is taken. It is emptied when `SceneGeneration` changes, keeping its settings. Settings: `capacity` 256, `size` 0.15 m, `lifetimeTicks` 1800, `fadeTicks` 120, `offset` 0.002 m, `sortLayer` -1. A spawn past the capacity drops the OLDEST first (counted).
2. **Lifetime in ticks**: a record stores the world tick (`tick - heldTicks`) it was born in. It is gone once `age >= lifetime` (0: only eviction ends it), and its alpha falls linearly over the last `fadeTicks`. A pause, a hit-stop, a hold and a slow dial freeze or slow it, as they do the simulation. Nothing is advanced: age is a subtraction when it is asked.
3. **Placement**: `Decals::Placement(point, normal, size, roll, offset)` is the unit quad's matrix: its +Z the surface's normal, centred `offset` along it, `size` square, turned `roll` about the normal. Nothing for a normal, point or size that cannot be used. The roll of a hit's decal is drawn from the presentation stream (keyed by the tick, the shooter's salt and the pool's spawn count): no simulation stream is read.
4. **Riding**: a spawn on an entity stores the decal in that entity's space, composed from its CURRENT local transforms (`TransformSystem::CurrentWorldMatrix`), and each gather composes it with the entity's RESOLVED world matrix (the drawn, interpolated one). A destroyed entity, or one whose stable id changed, takes its decals with it; a switched-off one hides them. No decal on a skinned or animated entity: a flat quad cannot follow a skin.
5. **The surface helper**: `Decals::SpawnForSurface(registry, entry, site)` spawns the entry's `decal` (nothing without one), at the entry's `decalSize` and `decalTicks` when they are set (new optional keys `DecalSize` and `DecalTicks`, written only when not 0) and the pool's otherwise. `Decals::SpawnForHit(registry, rayHit, counter, key)` looks the entry up in the game's surface table, for a hitscan game. A material that cannot be read spawns nothing.
6. **The weapon glue**: `WeaponEffects::Impact` spawns the entry's decal too; `ImpactSite` gains `on` (what it sticks to) and `decal` (false for a hitbox zone). So a `WeaponFeedbackComponent` game gets bullet holes from data alone.
7. **Gather and draw**: `DecalPool::Gather` (no device) gives each live decal's matrix, colour (the material's albedo, the alpha faded) and look. `RenderSystem::SyncResources` resolves each look's maps and the quad mesh; `RenderSystem::AppendDecalDraws` turns them into blended draws with their own push records (`TransparentDraw` gains `decal`, -1 for every other draw), biased (`groundBias`'s variants), in sort layer -1, culled by the frustum, lit by the anchor's reflection probe, and sorted with the rest. Among decals the order is spawn order, not depth: two holes in one wall overlap newest on top. `Stats::decalsDrawn` and a `Decals` row of `[Counts]`, both absent in a scene with no decal.
8. **Editor**: `Decal Size` and `Decal Ticks` in the surface table's inspector. An authored decal needs nothing new: it is the HK10 recipe (a quad with `groundBias` in a layer below zero).
9. **Samples**: bullet-hole materials and pictures (from `tools/make_weapon_assets.py`) named by `assets/materials/weapons.surfaces`, so `assets/scenes/WeaponEffects.scene` leaves holes.

**Steps** (each: its test first, seen to fail)
1. This card (commit alone).
2. The pool: placement, capacity and eviction, ticks and fade, riding, clearing; new suite `tests/test_decals.cpp` (`add_engine_test`, counts, README row).
3. Gather to blended draws: resources, records, sort, stats, the `[Counts]` row; `test_gpupass` cases.
4. The surface keys, the two helpers, the weapon glue, the inspector boxes.
5. The sample materials, pictures and table rows.
6. ARCHITECTURE, queue rows, owner decisions, tracker, `## As built`.

**Tests and controls** (in `test_decals` unless said)
- Placement: the four corners lie on the plane `offset` above the point, `size` apart, the face's normal is the surface's, for axis and slanted normals; a roll turns the corners about the normal by that angle. **Control**: the flipped normal fails the face check, a zero normal spawns nothing.
- Eviction: oldest first, counted, capacity changes. **Control**: what survives is the newest, named.
- Ticks and fade: visible at `lifetime - 1` ticks, gone at `lifetime`; alpha at written ticks; held ticks age nothing. **Control**: the same ticks unheld end it.
- Riding: a moved and turned entity (with a non-uniform scale) keeps the decal at the same place on its surface; destroyed, gone; switched off, hidden; skinned, not spawned. **Control**: with no anchor the decal stays where it was.
- Cleared by a new generation, settings kept.
- The surface helper and the glue: an entry's decal, size and ticks; no decal, unknown id, unreadable material, a hitbox hit, a trigger, `impacts` off: nothing. The roll differs between two hits and repeats for the same history.
- **Isolation**: the state hash is unchanged by spawns, and (in `test_weaponfx`) two headless runs of one scene, with and without the weapon feedback, end every frame on the same hash. **Control**: a changed projectile velocity changes it.
- The surface table keys: parse, refuse, round trip, defaults write the old bytes; the inspector's boxes (`test_surfaces`).
- `test_gpupass`: a decal is on the wall where its placement says, over it and under nothing nearer, fainter when faded, carried by a moved anchor; counted in `Stats`. **Control**: without the pool the wall is bare.
- The samples: every decal the weapon table names loads and has its picture.

**Owner decisions**
1. Decals are records of a pool outside the simulation, never entities: not hashed, saved, checkpointed or replayed. The row's `CosmeticComponent` filter is not built.
2. No `DecalComponent` and no scene key: an authored decal is the HK10 quad recipe.
3. A global cap of 256 and no per-surface cap (the row's is ambiguous between a surface id and a surface entity); a cap per anchor can be added inside the pool.
4. Decals are drawn in sort layer -1, among themselves oldest first.
5. The decal's size and life are the surface entry's when set, else the pool's (0.15 m, 1800 ticks, 120 of fade).
6. A destroyed surface takes its decals; a switched-off one hides them.
7. No decal on a skinned or animated entity, nor on a hitbox zone.
8. From the table a decal blends by alpha (a `.material` has no blend mode); code may ask for Additive or Premultiplied.
9. `WeaponFeedbackComponent`'s `impacts` covers the decal too.

**Not built**
Projected decals (they need scene depth and a shader); the row's `layerMask` and `maxNormalAngle` (filters of a projection); a per-surface cap; a `DecalComponent`, its gizmo and a scene key; distance culling (frustum only); a script verb; decals in a save, checkpoint or replay; decals on skins; the row's skip of runtime decals on a headless host (below).

## As built

Built on `cloud/bk-effects` in the order of the steps above: 9f4c7f0 (card), ab41c7f (pool), 1263107 (drawing), ddb65ca (surface keys, helpers, weapon glue), f782f04 (sample holes) and the closing commit.

**What a game gets.** `core/Decals.hpp`: `DecalPool` with `Spawn`, `Prune`, `Gather`, `DecalSettings`, and `Decals::Placement`, `WorldTick`, `Fade`, `SpawnForSurface` and `SpawnForHit`; `SurfaceEntry::decalSize` and `decalTicks` (`DecalSize`, `DecalTicks` in a `.surfaces` file, written only when set) with their inspector drags; `WeaponEffects::ImpactSite::on`; `RenderSystem::DecalRecord` and `AppendDecalDraws`, `Stats::decalsDrawn` and the `Decals` row of `[Counts]`; bullet holes for metal, dirt and concrete in the sample assets; ARCHITECTURE.md 8q. No new shader, no new component, no scene key, no script ABI block.

**Where it differs from the plan.**
- `ImpactSite` gained `on` only, not `decal`: the pool itself refuses an entity with hit zones, so a zone hit leaves none without the glue having to say so.
- The pool also refuses an entity that has a skinned or animated one below it (a character whose capsule is the root and whose mesh is a child). Only the animated entities are walked up.
- Decals in one sort layer are given an infinite view depth, so they are the first of that layer and keep spawn order among themselves; `AppendDecalDraws` takes no view position.
- A decal's material is read once per path and kept by the pool: an edited `.material` is seen again only after the scene is replaced.
- The row skips runtime decals on a headless host (HP17). Nothing here does: nothing in the registry says that a host is headless, and `SimulationHost` is also how the suites run the glue. A headless run spawns decals (the pool holds 256) and effect prefabs (the effects world holds 256 and is never advanced there, so each later shot drops the oldest) as a windowed run does. None of it is hashed.

**Tests.** `test_decals` (240 checks, floor 236): placement, roll, pool and eviction, ticks and fade, riding, clearing, the state hash, the surface helpers, the push record. `test_weaponfx`: a hit through the mover and through `Impact`, what gets none, the hash unchanged by the glue with a decal, a headless run, the sample materials. `test_surfaces`: the two keys and the inspector. `test_gpupass`: a decal on its wall, under what is nearer, over a tie by the bias, faded, additive, carried by a moved wall, under a pane of glass, with its picture, counted and culled; also run with the validation and synchronization layers on. `test_speed`: the row. Each was seen to fail first against a stub or a missing file, and mutants were seen to fail (for example the face flipped, the id not checked, held ticks ignored, the newest dropped, the roll not drawn from the count of spawns, the skin walk removed, the decal made after the effect's early return, the struck entity not passed on, the depth bias off).

**Review fixes.** A decal that lives shorter than the pool's fade (a surface's `DecalTicks` under 120) was born see-through: it now fades over its whole life, from opaque, and a `DecalSpawn` that gives `fadeTicks` is taken at its word. The headless hash comparison the plan names did not exist and is now `testAHeadlessRunWithEffectsAndDecalsHashesAsWithout` in `test_weaponfx`. `test_decals` has 252 checks (floor 248).

**Looked at.** A packaged-game frame of the sample scene on lavapipe: a ringed hole in the metal wall, a dark crater in the dirt, a chipped hole in the concrete, each on its wall. Not looked at on a real GPU (z-fighting at distance and at grazing angles is BK.HP4).

**Not built.** As listed above. Also: no decal material hot reload.

## Added later: a decal as an entity, and distance culling

The row's `DecalComponent` route and culling by distance, asked for after the card's first build. Owner decision 2 above ("no `DecalComponent` and no scene key") is thereby reversed as built; it stays the owner's to decide again, and removing the component removes the key.

- **`DecalComponent`** (`core/Decals.hpp`): material, colour, size, offset, lifetime and fade in ticks, blend, unlit, `born` (-1: from the first time it can be drawn) and `placed` (0: authored). The entity's transform is the pose (quad in XY, +Z out), a parent carries it, its scale multiplies the size. `axisU` and `axisV` are the quad's edges in entity space, so that a `Place` on a parent scaled unevenly and turned is exact. Scene key `Decal` (only what differs from a fresh one), inspector section and Add Component, asset-reference row for `materialPath`, `RuntimeState` storage, `StateHash` term for a placed one only.
- **`Decals::Place`**: an entity, made on the tick, parented to what was hit, born now. Past `capacity` (256) it reuses the one that is over or orphaned, else the oldest it made (by the serial, which the scene keeps), destroys any past the capacity, and never touches an authored one. It reads no material, so what the simulation holds does not depend on a file. The pool (records) stays what gunfire uses: it costs no entity and no hash.
- **`DecalSettings::maxDistance`**: 0 by default; `AppendDecalDraws` takes the view position now (the note above that it takes none is from the first build).
- **Choices to check:** a destroyed parent hides the decal (it does not destroy the entity, which the presentation never does); an expired authored decal stays an entity, not drawn; a per-surface cap and a gizmo of its own are still not built.

**Tests.** `test_decals` (339 checks, floor 335): drawn where the entity is and scaled with it, hidden with it and with a destroyed parent, life from the first sight or from `born`, material, `Place` riding a turned and unevenly scaled parent exactly, ring reuse (with expired and orphaned first and a smaller capacity), scene round trip and no key without one, the hash term, the cull distance. `test_gpupass`: a decal entity on a wall with and without a picture, and both kinds left out past the distance. `test_assetwatcher`: the new row. Seen to fail first against stubs; the gpupass cases against a gather and a cull switched off.

## Review fixes (27 December 2026)

**Mirrored surfaces.** `Place` writes the axes as `inverse(basis) * world axes`, so their cross product already is the surface's normal; the turn meant for an authored decal on a mirrored parent then inverted it and put the mark 2 mm inside. `DecalComponent::mirrored` (scene key `Mirrored`) records the handedness at `Place` and the draw turns the face only when the basis is mirrored differently now. Seen to fail first: `test_decals`, a wall mirrored before and after placing (no test covered a mirrored parent before).

**A life that starts unseen.** `born` -1 was stamped at the first sync for every component, so a switched-off or fog-hidden decal used up its life without being drawn. It is stamped only when there is something to draw. Seen to fail first: `test_decals` (switched off, and on a hidden unit; the control, a decal already seen and then switched off, passes before and after).

**A clock that starts again.** `born` is a world tick and a load starts the world's clock at 0, so a decal outlived its life by the old tick (a `PersistOnLoad` entity across a Switch; a scene written mid-level and read back). A Switch now carries each kept decal's age (`Decals::CarryAge`, called by the loader and not by `SceneSwitch::MakeRoom`, which an additive unload uses with the clock running on). Because `lifetimeTicks` 0 means for ever, an age cannot be taken off the life: it is written as a `born` below -1, so `born` and `lifetimeTicks`, which the hash folds for a placed decal, stay one deterministic function of the load. A loaded `born` past the clock is read as the clock's tick (`Decals::ClampBorn`; not on a checkpoint restore), so a scene saved mid-level does not keep how long its decals had lived. Not changed: a prefab keeps the `born` it was saved with. Seen to fail first: `test_decals` (switch, save and reload, additive load and unload, checkpoint restore as the guard). With these three fixes `test_decals` is 438 checks; `test_weaponfx` 459, `test_surfaces` 391.

## Added later: the script calls (ABI 14.19, 27 December 2026)

The script verb is built: `ctx->decals` has `place` (queued, `Decals::Place`, so the mark is an entity; applied before the tick's destroys) and `setMaxDistance` (presentation, put back by the editor's Stop).

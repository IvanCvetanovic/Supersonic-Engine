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
- **Isolation**: the state hash is unchanged by spawns, and a headless scene with decals ends on the hash of the same scene without them. **Control**: a changed projectile velocity changes it.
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
Projected decals (they need scene depth and a shader); the row's `layerMask` and `maxNormalAngle` (filters of a projection); a per-surface cap; a `DecalComponent`, its gizmo and a scene key; distance culling (frustum only); a script verb; decals in a save, checkpoint or replay; decals on skins.

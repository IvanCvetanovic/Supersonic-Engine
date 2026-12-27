# HP9: Weapon effects kit (muzzle flash, tracers, impacts)

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is `#### HP9:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 2-4 person-weeks (guess, the row's) | depends on: HK14, X6, S27, S18, HK2, HP14, HP1 (all built on this branch); HP4 (decals) is not built | UPGRADING entry: additive (three new components, two new asset kinds of file, no ABI change)

A game with guns wants three things it can turn on from data: a tracer that shows where a shot goes, a flash at the muzzle with a pulse of light, and a puff and a sound where it lands, chosen by what was hit. All three are presentation. None of them may change a number the simulation computes, in this run or in a replay, and a game that opts into none of them must draw and save exactly what it did.

**Built today (checked against the code at `bfb0bbf`)**
- Particles: `ParticleEmitterComponent` (`core/Components.hpp`) with shapes, bursts and play control (X6), a picture with an atlas and `frameOverLife`, `blend` and `unlit` (HK14). `RenderSystem::GatherParticleDraws`, `SortParticleDraws`, `PlanParticleRuns` and the record loop at the end of `RenderSystem::Render` draw camera-facing quads, sorted back to front, one instanced draw per run of equal `ParticleKey`. `SyncResources` acquires a textured emitter's picture and the `Quad` mesh (XY plane, uv (0,1) bottom left to (1,0) top right).
- Effects: `Effects::Play(registry, prefab, position, parameters)` and `TimedDestroyScript` with a `Lifetime` parameter (S27). The entities it makes are in the simulation registry and the state hash counts them.
- Presentation cues: `PresentationCueQueue` in the registry context, drained by the audio system on the frame (S27); `PresentationRandom::Key/Draw` is a stateless cosmetic stream.
- Surfaces: `SurfaceLibrary::Lookup(registry, id)` and `SurfaceEntry{impactEffect, decal, impactCue, ...}` (HP14). The engine does nothing with them.
- Hits: `ProjectileSystem::Update` in the tick's `physics` step writes `ProjectileHit{point, normal, surface, isTrigger, ...}`; `Hits` holds one tick's list and the next `Update` (or a held tick) clears it.
- Sockets: `SocketSystem::JointWorld(registry, library, entity, joint)` is frame scope, one frame behind (S18). The particle system asks `SocketedWorld` for an emitter on a joint (HK2).
- Lights: `SelectLights` over the registry's `LightComponent`s, `VulkanRenderer::gatherLights` fills at most `kMaxLights` (256) and keeps the directionals as a prefix.
- A beam, a stretched quad between two points, does not exist. Nor does any second registry: a registry has no place for a thing that is drawn and not simulated.

**Design**

1. **The effects world** (`core/EffectsWorld.{hpp,cpp}`). Cosmetic effects live in a second `entt::registry` held by the simulation registry's context, with a list of the live effects and their ages. Nothing in the engine that hashes, saves, checkpoints, steps physics or runs scripts reads it: the state hash cannot see it. A filtered `CosmeticComponent` in the simulation registry (the row's other option) was not taken, because an effect still takes entity slots, and `StateHash` seeds an entity with no stable id by its slot, so filtering alone would let one more spark move a hash. It is cleared when `SceneGeneration` changes (a load, an undo, a Stop). It holds at most `kMaxEffects` (256) effects and drops the OLDEST when full, counting it.
2. **What an effects-world effect is**: a prefab, instantiated by `Effects::Play` into the effects registry, so the prefab format, the tree prefabs and the parameters are S27's. It draws its emitters and its beams and lights; a mesh, a collider, an audio source or a script other than `TimedDestroyScript` in it does nothing. Its age is in seconds of the frame's world delta (a hit-stop, a hold and a pause freeze it, as they freeze particles), and it ends when its age reaches the root's `Lifetime` parameter (1 second without one).
3. **The beam** (`core/Beam.{hpp,cpp}`): `BeamComponent{start, end, width, color (linear, above 1 is HDR), texturePath (a gradient; u runs tail to head), blend (Additive), unlit (true), trail (0)}`. `start` and `end` are in the entity's space. With `trail > 0` on an entity that has a `ProjectileComponent` it is a tracer instead: the head at the entity's position and the tail back along its velocity by at most `trail` metres and at most what it has flown. It is drawn on HK14's particle path: one more draw, sorted with the particles, keyed by its picture, blend and lighting, with its own model matrix (`BeamModel(tail, head, width, toEye)`: x along the beam, y across it, facing the eye). No new shader and no pipeline.
4. **The tracer** of a hitscan weapon: `EffectsWorld::Tracer(from, to, speed, style)` is a beam whose head is at `min(length, speed * age)` along `from`->`to` and whose tail is at most `style.length` behind it, gone when the tail reaches `to`. `TracerSegment` is pure.
5. **The light pulse**: `LightPulseComponent{duration}` on a light in an effect fades the light's intensity linearly to 0 over `duration` seconds. The effects world's point and spot lights fill the slots the simulation's lights leave, after them and never casting a shadow.
6. **The glue** (`core/WeaponEffects.{hpp,cpp}`): `WeaponEffects::Impact(registry, site)` looks the surface up (`SurfaceLibrary`, or the table the site names, read once), plays `impactEffect` in the effects world at the point with +Y turned to the normal, and pushes `impactCue` onto `PresentationCueQueue`. Every emitter in it with `Seed` 0 gets a seed from `PresentationRandom`, so two impacts differ and no simulation stream is read. `WeaponEffects::Muzzle(registry, prefab, position, direction)` is the flash. A game that does not want to write code puts `WeaponFeedbackComponent{muzzlePrefab, surfaceTable, impacts}` on a projectile: in the tick's `physics` step, before `ProjectileSystem::Update` a projectile with `ticksAlive == 0` gets its flash, and after it every non-trigger hit of such a projectile gets its impact. Nothing is added to the list of tick steps.
7. **Following a socket**: `EffectsWorld::Follow(effect, target, joint)` moves an effect's root to the target's world transform (or the joint's, `SocketSystem::JointWorld`) every frame, one frame behind as sockets are. A dead target leaves it where it was.
8. **Rendering**: `SyncResources` resolves the pictures and the quad of textured emitters and beams in both registries; `Render` gathers the simulation's particles, then the effects world's, then the beams of both, and sorts the lot. With no beam and no effects world the draws are the ones they were.
9. **Editor**: inspector sections for the three components.
10. **Samples**: `assets/prefabs/weapons/` (flash, impact on metal, dirt and concrete), textures and two short clips made by `tools/make_weapon_assets.py`, cues, `assets/materials/weapons.surfaces` and `assets/scenes/WeaponEffects.scene` (walls of three surfaces, slow projectiles with tracers, a static beam). No `default.surfaces` is shipped: a game without one must keep the built-in entry.

**Steps**
1. This card (commit alone).
2. The beam: component, geometry, codec, `RuntimeState` row, lint list, asset table row, draw and resources; new suite `tests/test_weaponfx.cpp` (`add_engine_test`, counts, README row). Red first: the suite does not compile without the header, and the gather test fails before the gather.
3. The effects world: play, age, end, cap, clear, particles, follow, and the renderer reading it (emitters and beams).
4. The light pulse and the spare light slots.
5. The glue, the component and the tick.
6. The samples and the sample scene's test, inspector, docs, queue rows, tracker, `## As built`.

**Tests and controls** (in `test_weaponfx` unless said)
- `BeamModel` against analytic endpoints: the quad's left edge is at the tail and its right edge at the head, its height is the width and it is across both the beam and the eye; a beam along the eye, a zero-length beam and a NaN are finite or skipped. **Control**: swapping tail and head fails the u direction.
- `TracerSegment` and the projectile trail against written numbers; **control**: a doubled speed moves the head twice as far.
- Codec round trip, defaults, absent keys, an entity without the components written byte for byte as before; a Runtime save of a world with all three is not refused.
- `GatherParticleDraws` with a beam, an effects world with a particle and a beam; **control**: without them the list is the list it was.
- A GPU test (`test_gpupass`, needs a device): a beam across the frame is where the geometry says and nowhere else, its gradient runs tail to head.
- Lifetime: gone on the first update at or past `Lifetime`, not before; cap and eviction; cleared by a new generation.
- **Isolation**: a simulation's `StateHash` is the same after many effects-world plays, impacts and updates. **Control**: the same `Effects::Play` into the simulation registry changes it.
- The glue: a hit on surface 1 puts that entry's effect at the point, +Y on the normal, and its cue on the queue; an unknown id takes the built-in entry (nothing), a trigger nothing, no component nothing and no effects world made. **Control**: another id, another effect.
- A scene played headless with and without `WeaponFeedbackComponent` ends on one hash. **Control**: another projectile velocity ends on another.
- The sample prefabs, table and cues load and every path they name exists.

**Owner decisions**
1. A separate effects registry, not a `CosmeticComponent` filtered from the hash (design 1). The filter stays possible later.
2. The beam rides HK14's particle path; no own pipeline, no depth softening, not culled (particles are not).
3. The effects world holds 256 effects and drops the oldest.
4. The muzzle flash is a textured particle with an atlas and `frameOverLife`, not a `SpriteAnimationComponent` with a new billboard orientation: it already faces the camera.
5. A surface table is named per `WeaponFeedbackComponent` (empty: the game's own), and no `default.surfaces` is shipped.
6. The kit is engine-supplied (components, functions and sample assets), and everything in it is optional.
7. Effects-world lights cast no shadow and fill only the slots the scene leaves.
8. No script ABI block: a script has no verb for any of this yet.

**Not built**
Trails and ribbons; shell and debris spawns (the row asks for them: nothing spawns a shell or a piece of debris, and the particle bursts of the impact prefabs are the only debris-like effect) and their bounce; soft particles; decals (HP4 is not built, so `SurfaceEntry::decal` is read by nothing here); a light on a sim-registry entity is not pulsed; meshes in effects-world effects are not drawn; a script verb; effects-world effects are not saved, checkpointed or replayed (a load makes a fresh world).

## As built

Built on `cloud/bk-effects` in the order of the steps above: b42cfcd (card), c9cb9ea (beam), 365019d (effects world), 13b4560 (light pulse and effect lights), 25a257b (glue), fbb5c56 (samples and inspector) and the closing commit.

**What a game gets.** `BeamComponent` (`core/Beam.hpp`), `EffectsWorld` with `Play`, `Tracer`, `Follow`, `Lights` and `Table` (`core/EffectsWorld.hpp`), `LightPulseComponent`, `WeaponFeedbackComponent` and `WeaponEffects` (`core/WeaponEffects.hpp`), `RenderSystem::GatherEffectDraws`, the codec keys `Beam`, `LightPulse` and `WeaponFeedback`, inspector sections and Add Component entries, sample assets and `assets/scenes/WeaponEffects.scene`, and ARCHITECTURE.md 8p. No script ABI block. No shader.

**Where it differs from the plan.** `ProjectileSystem::WouldMove` became public so that the glue asks the mover's own question and a shot that will never move cannot flash every tick. `EffectsWorld::Table` keeps the surface tables a shot names. The beam resolves a white texture when it has none. In a run where nothing advances effects or drains cues (headless), the effects cap and the cue queue (256 each) bound them.

**Tests.** `test_weaponfx` (238 checks, floor 232): geometry, gather, codec, the effects world, the pulse and the cosmetic lights, the glue (including a headless run through the driver), and the shipped samples. `test_gpupass`: a beam equal to the quad it describes, an effects-world tracer on screen, a flash lighting a quad and gone with its effect. Each was seen to fail first against a stub or a missing file, and mutants of the code and of the sample files were seen to fail (for example the cross product's order, the pulse's ramp, the order of the lights, the flash filter, the table a shot names, the driver's two calls, a typo in a prefab key).

**Looked at.** Frames of the sample scene on lavapipe (packaged mode): flashes, tracers, the beam, sparks, puffs and the floor lit by a flash and by a metal hit. The cube walls show the engine cube's own colours. Audio was not heard.

**Review fixes.** A replaced scene's effects are not drawn before the next `Advance` (`EffectsWorld::Find` empties a world from an earlier scene, `For` and `Advance` as before). A tracer to a target nearer than a frame's travel is drawn once. A projectile's trail stops where its leg of flight began, at the spawn or the last bounce (`BeamComponent::legStart`, runtime only, noted around the mover), so it no longer runs through what it bounced off. The metal hit's light is on a child lifted 0.15 m off the surface (on the surface it lit none of it), and `Play` resolves a multi-entity prefab's world transforms at once. `test_weaponfx` has 389 checks (floor 370), HP4's among them.

**Not built.** Trails and ribbons, shell and debris spawns (the row asks for them) and the ground bounce of shells, soft particles, decals (the surface table names one; nothing draws it), a script verb, effects in a save, checkpoint or replay, a pulse on a light in the simulation, meshes in effects.

**Not verified.** MSVC, a real GPU, the validation layers on the sample scene, audio by ear, and the editor's sections by a person: queue rows BK.HP9.01 to .05. The full gate runs at integration.


## Added later: ejected shell casings

The row's "shell and debris spawns" and their bounce, shells only.

- **Where they live.** The effects world, as the flashes: a casing is a prefab played by `Effects::Play` whose root `EffectsWorld::Casing` then flies (`CasingMotion`: velocity, spin, floor, gravity, bounce, friction, rest height). It is drawn as whatever the prefab draws; meshes in effects are still not drawn, so the sample is a short brass beam along x (`assets/prefabs/weapons/casing.prefab`), which lies flat at rest. At most `kMaxCasings` (64) at once, inside `kMaxEffects`.
- **The floor** is one query: a ray straight down from the port when it is thrown (the shooter, triggers and a solid holding the port are not seen), with the world ground plane counted as it is by no query. A casing that flies off a ledge keeps the floor it was given; it does not hit walls. That is the cheap, deterministic-free choice; per-frame casts for 64 casings were not wanted for a cosmetic.
- **The gun.** `WeaponEffects::Eject(registry, EjectSite)` for a hitscan game, and `WeaponFeedbackComponent::{casingPrefab, casingOffset, casingVelocity}` for a projectile: ejected in the tick on the shot's first move, from the projectile's start, in the frame of its velocity (right, up, forward; right is +X for a shot along -Z), ignoring the projectile's owner. Velocity varied by a fifth and the spin drawn from the presentation stream.
- **Not built:** debris, casing sounds, casings as meshes, a script verb.

**Tests.** `test_weaponfx` (446 checks, floor 420): flight, bounce, rest and no floor; the 64 cap leaving other effects; the glue (port and velocity in the shot's frame for two headings, once a shot, the ground, the shooter not the floor, the ground plane, two keys two throws), the codec and the sample. The glue's hash test now throws casings too. Seen to fail first against stubs; a mutant that drops the shooter filter fails.

### Review fix (27 December 2026)

In a world holding all 256 effects, a casing past the casings' cap of 64 first cost the oldest effect of any kind its place (the world's cap) and then a casing (the casings' cap), leaving 255. The casings' cap is looked at first now: the oldest casing goes and nothing else does; a casing whose prefab cannot be had drops nothing. Seen to fail first: `test_weaponfx`, a full world of 192 hits and 64 casings (5 failures).

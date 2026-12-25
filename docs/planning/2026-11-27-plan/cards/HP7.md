# HP7: Animated hitboxes: hit shapes that follow a skeleton

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is `#### HP7:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 2.5-5 person-weeks (guess, the row's) | depends on: HP5, HP1, S3, X1, S22a (all built) | UPGRADING entry: additive

A collider belongs to an entity and follows that entity's transform; a skeleton joint is not an entity, so a hitscan or a projectile against a character gets one undifferentiated hit. This card adds a list of hit zones (sphere, capsule, box) each bound to a joint of the tick-clocked pose (HP5), an exact ray query over them that says which zone and what damage multiplier, the projectile integration, a short history of the zones per tick, editor drawing and a generator. No registry entities and no solver bodies per zone. A registry with no `HitboxSetComponent` is touched by none of it.

**Built today (checked against the code at `7e0bc4e`)**

- A collider is one per entity and follows the entity (`ColliderGeometry::KindOf`, `ColliderGeometry.cpp:14`); nothing binds a shape to a joint (searched `hitbox`: only a comment in `CharacterController.hpp:31`).
- The exact ray maths exist: `RayGeometry::RayObb` and `RayCapsule` (a sphere is a capsule with equal ends), S3 (`RayGeometry.hpp`). The row's "a capsule is queried as its world AABB" is stale: that is `QueryFilter::approximateShapes` only.
- The exact sweeps exist: `ShapeSweep::SweepObb` and `SweepRound` (X1, `ShapeSweep.hpp`), which is what a projectile's cast uses against colliders.
- HP5: `SimAnimationSystem::JointModelMatrices` poses only the asked joints and their parents, without libm, from the animator state as it stands (`SimAnimator.cpp`). The tick moves that state in the `sprites` step (`SimulationDriver.cpp:254`), which runs AFTER the `physics` step where HP1 sweeps projectiles (`:204`).
- HK2's `SocketSystem::JointWorld` reads the frame path's drawn palette (frame clock), so it cannot decide a hit.
- HP1: the sweep takes the first hit of `ShapeCastAll`, ties by `EntityIds::Before`, and refuses self, descendants, owner and what was passed through an `accept` hook (`ProjectileSystem.cpp`).
- The debug view draws colliders, joints and contacts (S22a, `DebugDraw.hpp`), with `WorldShapes::AddSphere`, `AddCapsule` and `AddOrientedBox` available.
- A component needs a `RuntimeState` storage row (`RuntimeState.cpp`, `EngineStorages`), and its header goes on `tests/test_assetwatcher.cpp`'s scanned list.

**Design**

1. **The data**, `core/HitboxSystem.hpp`. `HitboxSetComponent { std::vector<Hitbox> hitboxes; }` on the entity that has the skinned mesh and the simulated animator. A `Hitbox` is `joint` (name, the first of it), `shape` (`Sphere`, `Capsule`, `Box`), `offset` and `rotation` (Euler radians, the Transform's convention, `Rx * Ry * Rz` through `DetMath`) in the joint's space, `radius`, `height` (a capsule's TOTAL height, caps included, along its local Y), `halfExtent`, `group` (a number the game chooses), `damage` (a multiplier) and `layer` (bits a query's `layerMask` meets).
2. **A zone in the world** is `CurrentWorldMatrix(entity) * jointModel * offsetAndRotation`, with the scale rules of the colliders (`ColliderGeometry`): sphere radius times the largest column; capsule radius times the larger of X and Z, half height `max(height/2 * |Y|, radius)` along the normalised Y; box half extents times the column lengths, axes Gram-Schmidt orthonormalised. No zone for: an entity that is switched off, or has no simulated animator or rig; an unknown joint; a negative or non-finite size; a frame with a collapsed or non-finite axis.
3. **The query**, `HitboxSystem::RaycastHitboxes(registry, origin, direction, maxDistance, filter)`, exact through `RayGeometry`, built from the state at the moment of the call (as the physics queries read the world as it stands). Returns `{entity, hitbox, group, damage, point, normal, distance, startsInside, surface}`; `RaycastHitboxesAll` appends every zone the ray meets. **The order: distance, then `EntityIds::Before`, then the zone's index in its set.** Of the filter, `layerMask` (against the zone's layer), `ignore` (that entity and everything under it, as a projectile's owner) and `hitFromInside` are read; triggers, `moverLayer` and `approximateShapes` mean nothing to a zone.
4. **Projectiles (HP1).** `ProjectileComponent::hitHitboxes`, default false, codec key `"HitHitboxes"` written only when set. When a projectile asks, the zones are gathered once at the start of `ProjectileSystem::Update` (the transforms this tick's solver left, the pose the last tick left) and each is swept with `ShapeSweep` as a sphere of the projectile's radius, with the same 2 mm overlap band. **An entity with at least one zone is hit through its zones: its own collider is refused** to that projectile (a set with no zones, say a frame-clocked animator, leaves the collider: a misconfigured character is not invulnerable). A collider on a parent or child entity is not replaced. The nearest of the zones and the colliders wins, ties by the order of point 3. Owner, self and descendants refuse a zone as they refuse a collider; a pierced entity is passed whole. `ProjectileHit` gains `hitbox` (`kNoHitbox` for a collider), `group` (0) and `damage` (1).
5. **The history**, for lag compensation (HP19, not built). A ring of the last `kHitboxHistoryTicks` (64) ticks of zone shapes, each with the entity's stable id, in the registry context. Recorded in the `commands` step's block after scripts, spawns and destroys (the state the next frames are drawn from), every tick including held ones; cleared on a scene load, an undo, a Stop or a rewind. It is NOT state: not hashed, not checkpointed, and nothing in the engine reads it back. The pure `HitboxSystem::Cast(shapes, ...)` answers over any snapshot, which is what a rewind would use. A registry with no set gets no context entry.
6. **Generate from skeleton**, pure: one capsule per bone, from the parent joint to the child in the bind pose, attached to the parent joint, radius 0.2 of the bone's length, group 0, damage 1.
7. **The editor**: an Inspector section and Add Component entry, the "Generate from skeleton" button, warnings (no simulated animator, a joint the rig lacks); a `hitboxes` switch of the debug view (`--debug-draw hitboxes`, in `all`, and View > Debug Draw), drawing the shapes the query sees.
8. **Persistence**: codec object `HitboxSet`, written only when the component is there; a `RuntimeState` row (`Carry::Scene`). No hash term of its own: the zones are authored data over the hashed animator and transform, and what a hit changes is hashed (the row's rule).

**Steps**

1. This card (commit alone).
2. The component, codec, `RuntimeState` row, asset-scan list; new suite `tests/test_hitboxes.cpp` (`add_engine_test`, counts, README row).
3. The zones in the world and the ray query, with the tie order.
4. The history ring and its call in the tick.
5. The projectile integration.
6. Generate from skeleton.
7. The editor: debug draw and inspector.
8. A headless run and replay, a smoke scene, ARCHITECTURE.md, queue rows, tracker, `## As built`.

Each step's cases are written and seen to fail before its code.

**Tests and controls** (`test_hitboxes`)

- A synthetic three-joint chain under a clip: the zones sit where the joints are at time 0 and where the closed form of the clip puts them half way (nlerp of 90 degrees is 45 exactly there). **Control**: the ray that hit the rest position misses once the arm has turned. The entity's translation, rotation and scale carry the zones.
- Ray against a sphere, a capsule's side and cap, a turned box's face: analytic distances and normals; a start inside; `maxDistance` exactly at the hit, and **control** just short of it.
- Layer mask, `ignore` with a descendant, a switched-off entity, a frame-clocked animator, an unknown joint: nothing, each with a **control** that hits.
- Tie order: two equal zones of one set (index), two entities (stable id); **control**: swapping the ids swaps the pick. Nearer first whatever the ids.
- History: the ring keeps 64 ticks and holds each tick's positions; cleared on a load; a registry with no set has no entry.
- Projectile: a head hit reports group, damage and the analytic fraction; **control** without `hitHitboxes` the capsule is hit. A shot between zones passes a character's capsule; a wall in front is hit first; pierce counts one per character; start inside; owner; bounce; a thick shot hits what a thin one misses; a set with no zones leaves the capsule.
- A headless run and a replay: equal hashes and hit lists twice; **control**: a zone moved by a centimetre changes them. A Runtime checkpoint mid-flight resumes to the same hashes.
- Generate: capsule ends on the joints of the bind pose, a turned bone included.
- The debug view draws the zones with the switch and nothing without it, and nothing for a world without a set. The inspector's section draws and its Generate button fills the list.

**Owner decisions** (the simplest choice that does not close the other door; recorded in the [local testing queue](../../2026-12-05-local-testing-queue.md), section 5)

- A projectile asks for zones (`hitHitboxes`, off by default) rather than every projectile using them whenever a set exists.
- A character with zones is not also hit by its own collider: a shot between zones passes. A body fallback is a large torso zone.
- A projectile sees the pose one tick behind the transforms (the pose moves after the physics step).
- Zones need a `simulated` animator.
- `ignore` skips descendants, unlike S3's queries.
- A hit group is a number, not a name; generated zones are all group 0 with multiplier 1.
- The history is a fixed 64 ticks and is not state.
- The query is `HitboxSystem::RaycastHitboxes`, not on `PhysicsSystem` as the row says, so that physics does not depend on animation.

**Not built**: the row's optional overlap query over zones (explosions); real colliders per zone (melee, ragdolls: HP12, HP8); a script ABI call; HP19's rewind itself; a per-zone surface id; a broad phase over zones (every cast walks every zone); joint overrides (presentation, not applied to a simulated pose).

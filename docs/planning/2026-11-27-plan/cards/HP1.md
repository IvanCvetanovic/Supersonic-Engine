# HP1: Fast projectiles, swept movement and hit events

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is `#### HP1:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 2.5-5 person-weeks (guess, the row's) | depends on: X1, S3, S1, S8, E0 (all built) | UPGRADING entry: additive

A new component, a system that runs once a tick inside the physics step, a per-tick hit list, and nothing else. A registry with no `ProjectileComponent` is touched by none of it, so no pinned replay value, checksum or corpus trace moves. The optional continuous-body flag of the row is NOT built (the row recommends it only if a game asks); that is an owner decision below.

**Built today (checked against the code at `3953c0e`)**
- No moving body is swept. `PhysicsSystem::Update` integrates a body (`src/core/PhysicsSystem.cpp:925-955`, gravity, then `DetMath::pow` damping, then the speed clamp) and gathers colliders after (`:1046`, `:1212-1233`), so a 400 m/s body moves 6.7 m a tick at 60 Hz and crosses a 2 cm wall without ever overlapping it.
- The casts a sweep needs exist: `PhysicsSystem::ShapeCastAll` (`PhysicsQueries.cpp:1681`) appends every hit in (fraction, gather order) and `ShapeCast` (`:1745`) is its first. A `PhysicsShape` sphere needs a radius above 0 (`makeProbe`, `:791`). `ShapeCastOptions` (`PhysicsSystem.hpp:193-221`) has `initialOverlapDepth`, the `accept` hook (nearest first, a rejected target is not swept again) and `acceptPart` for one cell of a tile map (at most `kMaxRefusedParts` 16 of one map per cast). `QueryFilter` has `layerMask`, one `ignore` entity and `includeTriggers`.
- The casts see the world as it stands. A tile map's hidden faces are no hits (the seam rule, `PhysicsQueries.cpp:1583-1643`), so a run of adjacent cells along a motion is one surface.
- `PhysicsSystem::AddImpulseAtPoint` (`PhysicsSystem.cpp:638`) pushes a dynamic body and refuses anything else.
- The tick is twenty named steps (ARCHITECTURE.md 8f). The `physics` step's block is `SimulationDriver.cpp:173` on; it already holds `MovingPlatformSystem::Update` beside the solver (S35), which is the precedent for a system that is not a step of its own. `gameTick` is the tick's length (`:86`). A held tick takes the `else` branch.
- A destroy asked for during a tick is queued in `ScriptEngine::PendingCommands` (`ScriptEngine.hpp:124-187`), applied by `ApplyPendingCommands` in the `commands` step (subtrees, `ENTITY_DESTROYED` for an entity with an id); nothing else clears the queue (`ScriptEngine.cpp:2052-2060`).
- A component of the engine lives where its system does (`CameraFollowComponent` in `core/CameraFollow.hpp`), is written by `ComponentCodec` only when present (`MovingPlatform`, `ComponentCodec.cpp:1224-1238`, read `:2243-2258`: authored fields only), and must have a row in `RuntimeState::EngineStorages()` (`RuntimeState.cpp:402`; `tests/test_checkpoint.cpp:976` fails on a `struct ...Component` without one). A checkpoint block is written by `writeComponents` and each of its lists must be present when read (`arrayOf`, `:268`), so a new list has to be optional.
- `StateHash` folds a component only for an entity that has it (`kPlatformDomain`), and names an entity by stable id when it has one. `EntityIds::Before` (`EntityIds.hpp:125`) is a strict total order that does not depend on the registry's slots.
- There is no surface id in the engine (HP14 is its own row), and no script ABI call or event for any of this.

**Design**

1. **`core/ProjectileSystem.hpp`** holds `ProjectileComponent`, `ProjectileHit`, `ProjectileHits` and `ProjectileSystem`.
   Authored (scene data): `velocity` (m/s, world; it is also where the running velocity is kept), `gravityScale` (1), `drag` (0, the body damping rule: `velocity *= DetMath::pow(max(0, 1 - drag), dt)`), `radius` (0.05 m, floored at 0.001), `lifetimeTicks` (600; 0 is no limit), `layerMask` (all), `owner` (an `EntityRef`), `pierceCount` (0), `bounceCount` (0), `restitution` (1, the normal speed kept at a bounce), `hitTriggers` (false), `pushMass` (0 kg).
   Running (not scene data, carried by a checkpoint, hashed): `ticksAlive`, `pierced`, `bounced`, `stopped`, and `passed` (the targets already pierced).
2. **The step** (`ProjectileSystem::Update(registry, dt)`): returns at once, creating nothing, when the registry has no projectile pool or it is empty (a hit list left by an earlier tick is emptied). Otherwise the active, unparented projectiles that have a `TransformComponent`, are not `stopped` and have no dynamic rigid body, **sorted by `EntityIds::Before`**. Each, in that order: gravity (`PhysicsSettings::gravity`, its default when the scene has none) times `gravityScale`, then drag, then a sphere cast from its position along `velocity * dt` (semi-implicit Euler, the solver's order).
3. **A hit**: the nearest of the cast's hits, and among hits at the SAME fraction the one on the entity `EntityIds::Before` calls first (then the lower tile cell). The cast ignores the projectile itself (`QueryFilter::ignore`), and the `accept` hook rejects the projectile's descendants, the owner, the owner's descendants, and a target already passed (for a tile map only while the sphere is still inside it: a different wall of the same map is a new surface hit). `hitTriggers` is `includeTriggers`: a trigger is a target (pierced or stopping), but nothing reflects off one, and one the shot started inside is reported as pierced, spends no pierce and is gone through. The overlap band is 2 mm (`initialOverlapDepth`): deeper is a hit at fraction 0 that STARTS OVERLAPPING.
4. **What happens**: a hit is appended to the list with what the projectile does next. If it has pierces left (`pierced < pierceCount`) it passes through: the target joins `passed` and the sweep goes on with what is left of the tick. Else if it has bounces left (`bounced < bounceCount`) and the hit did not start overlapping, it reflects (`v -= (1 + restitution) * dot(v, n) * n`), steps 0.5 mm (the skin) off the surface along the normal and sweeps what is left of the tick. Else it stops: it rests a skin short of the surface along its path, is marked `stopped` and is queued for destruction. At most 8 sweeps a tick (a corner trap): what is left of the tick after the eighth is dropped.
5. **The list**: `ProjectileHit {projectile, other, point, normal, fraction, approachSpeed, part, isTrigger, startsOverlapping, outcome}`, `fraction` being of the whole tick (0..1), `approachSpeed` the speed along `-normal`. Kept in the registry context, emptied at the start of every `Update` and in a held tick, and stamped with the `SceneGeneration` it was written in: `ProjectileSystem::Hits(registry)` returns an empty list after a scene load, an undo or a Stop. The order is the sorted projectile order, and in time order for one projectile. It is read by layers and scripts in the same tick and is not state (not hashed, not checkpointed).
6. **A dynamic body hit** receives `AddImpulseAtPoint(-normal * approachSpeed * pushMass, point)` when `pushMass > 0`, in the order the hits are made.
7. **The end**: `lifetimeTicks` counts ticks MOVED; the tick in which it is reached ends in a queued destroy. A destroy is a `PendingCommands::destroys` entry, so the entity is still there for the `layers` and `scripts` steps that read the hit and goes at the `commands` step with its subtree.
8. **Where**: a statement in the `physics` step's block after the substep loop (the targets are where the solver left them), `ProjectileSystem::ClearHits` in the held branch. No 21st step; 8f's physics row says so.
9. **Persistence**: codec object `Projectile` (authored fields, written only when the component is there); `StateHash` folds velocity and the running state under a domain of its own; `RuntimeState` gets a storage rule and an optional `Projectiles` list (written only when a projectile exists, so a checkpoint with none is byte for byte what it was).
10. **Inspector**: a `Projectile` section and an Add Component entry, with a warning on a dynamic body or a parent.

**Steps**
1. This card (commit alone).
2. The component: header, codec, `RuntimeState` rule and list, `StateHash` fold, new suite `tests/test_projectiles.cpp` (`add_engine_test`, counts, README row). Red first: the suite does not compile without the header; the round trip, the hash and the checkpoint checks fail before each part.
3. The mover: gravity, drag, lifetime, sweep, stop, destroy queue, hit list, no-component no-op.
4. Pierce, bounce, ties, owner, triggers, tile maps, pushes.
5. The tick: the two statements in `SimulationDriver`, a driver test in `test_simdriver.cpp` (a held tick moves nothing and clears the list; a layer reads the hit in the tick it happened), ARCHITECTURE.md.
6. The inspector.
7. A replay scene `tests/smoke/projectiles.scene` (a closed box of ricocheting shots, a piercing one, a crate), `verify-replay.sh --headless` on it, the four pinned scenes unchanged, docs, queue rows, tracker, `## As built`.

**Tests and controls**
- A 400 m/s bullet at a 2 cm wall is stopped in front of it and reports the hit. **Control**: the same shot as a rigid body goes through, so the wall is one the solver tunnels.
- A spawn inside one step's travel of a wall hits in the first tick at the expected fraction; a spawn inside a wall is a hit at fraction 0 that starts overlapping.
- A glancing hit with bounces keeps the tangential velocity and reflects the normal one; `restitution` 0.5 halves it.
- Pierce 2 on five walls: three hits in distance order, stopped at the third. **Control**: pierce 10 passes all five. A target the bullet ends a tick inside is not counted twice.
- Bounce 3 between two walls: four hits then destroyed; a corner trap ends.
- A tie between two boxes is broken by stable id, not creation order. **Control**: swap the ids and the pick swaps.
- Owner and owner's child ignored; **control**: another owner is hit. Triggers only with `hitTriggers`.
- Lifetime, gravity and drag against a hand integration. A dynamic crate is pushed, a static one is not.
- No projectile component: nothing appears in the context and the hash is unchanged; **control**: with one, it moves. Two runs of one world hash alike; **control**: one tick's difference in velocity hashes differently. A checkpoint taken mid-flight with a pierced target resumes bit for bit; **control**: without the list it does not.
- The pins of `tools/check.sh replay`, `physics_bench`'s four checksums.

**Owner decisions** (the simplest choice that does not close the other door; all recorded in the [local testing queue](../../2026-12-05-local-testing-queue.md), section 5)
- The opt-in `RigidBodyComponent::continuous` flag is NOT built.
- No per-projectile substeps: a tick is one straight segment, gravity bends the next one.
- The owner is ignored by entity (with its descendants), not by a layer rule; `layerMask` is there for team rules.
- A stopped or expired projectile is destroyed; there is no "stick where it hit" (a layer reads the hit and spawns what stays).
- Pierces are spent before bounces; there is no per-target rule.
- Order by stable id (`EntityIds::Before`), where the row says ascending entity index.
- No script ABI calls (spawn, hit poll) and no `EventQueue` events: they ride a later ABI revision.
- The defaults above, and `pushMass` 0.
- A trigger is a target like a solid when `hitTriggers` is set (it can stop a shot or cost a pierce); the two exceptions are in step 3.
- Targets are where this tick's solver left them: a target that moves farther than its size in one tick can be missed (no relative-motion sweep), and a surface moving toward a shot can find it already inside and stop it with its ricochets unspent (reflecting it needs the surface's motion, so it is not done from the overlap alone, which would also put a shot through a thin wall that had passed its centre).

**Not built**: the continuous flag, substeps, ABI calls, events, surface ids (HP14), turning a projectile to face its velocity, per-target pierce rules, relative-motion sweeps, a broadphase for the casts (HS2): each cast walks every collider.

## As built

Built on `cloud/bk-shooter` from `3953c0e`, 25 December 2026, GCC 13.3, Linux x64, Release with `-DSUPERSONIC_WERROR=ON`.

### Commits

| Commit | What it is |
|---|---|
| `deed195` | this card |
| `569a5ee` | `core/ProjectileSystem.hpp`, the codec object `Projectile`, the `StateHash` fold, the checkpoint's optional `Projectiles` list, the new suite `test_projectiles` (108 suites) |
| `0e19020` | the swept mover, its hit list and its destroy queue |
| `f0d2c8b` | pierce, ricochet, ties, owners, triggers, tile maps and pushes |
| `d82031b` | the cases that a first round of mutants of the mover got past |
| `4a770f4` | the tick: two statements in `SimulationDriver`'s `physics` step, a `test_simdriver` leg, a mid-flight checkpoint leg in `test_checkpoint`, ARCHITECTURE.md 7t |
| `541b0f0` | the inspector's Projectile section and Add Component entry |
| `20bfc5d` | a projectile's owner follows a renumbered load |
| `d92e169`, `1ca826c` | the smoke scene `tests/smoke/projectiles.scene`, held by a case and replayed; a light in it |
| `66cde07` | the asset-reference lint scans the new header |
| the closing commit | this section, the queue rows, the tracker row |

### What stands, in the terms of the design above

Points 1 to 10 are built as written except as below. The tick has no new step (8f's physics row says what runs there) and `tools/verify-tick-steps.sh` is unchanged and green.

### Where it differs from the design above

- **A target already passed.** A passed entity is refused for the rest of the flight. For a tile map the refusal is of the cell passed (and of any hit that starts overlapping, so a run of cells the sphere is still inside is one wall); a wall further along the same map is a new hit. The design's "only while the sphere is still inside it" was wrong for the general case.
- **The 8 is of bounces, not of sweeps.** Each pierce removes a target, so pierces are not counted; `kProjectileMaxBouncesPerTick` bounds a corner trap and what is left of the tick after the eighth bounce is dropped.
- **A hit that pushes** applies the impulse to what was hit, never for a trigger, and only when the approach speed is above zero.
- **`SceneSwitch::ForEachReference` visits `ProjectileComponent::owner`.** Not in the design: that list is written by hand, and without the new row an additive or Switch load that renumbered the owner left the projectile refusing the wrong entity (the case failed first).
- **A renumbering is logged once** by the engine, as for every other reference; no new message.

### Seen to fail first, and controls

Each test was run against the tree without its code or against a mutant, and failed. The codec, hash and checkpoint cases before the component (11 failures, and `test_checkpoint`'s missing storage rule); the mover's (11); pierce, ricochet and ties (15); the driver leg (3 of 4265 checks); the inspector's (1); the owner's renumbering (2). The mid-flight checkpoint case passed at once (the block was written in the second step), so it was checked by removing the line that restores `passed`, which failed it. A first round of mutants of the mover (no tie break, no sort, no overlap refusal, no tile part test, no owner, a bounce while overlapping, no skin, no clear on an empty pool, no generation check, a trigger pushed, inactive moved, linear drag) is caught by the suite; the ones that first got past got cases (`d82031b`).

### Checks run at the tip

- Every target (267 build steps, the benchmarks on) with `-DSUPERSONIC_WERROR=ON`, no warning.
- `ctest` under `xvfb-run -a` (lavapipe): 110 entries. The first run failed `test_assetwatcher`, whose list of headers that define a component lacked the new one; with it listed (`66cde07`), 106 pass and four end Skipped by their own lines (`test_json`, `test_inputmap` and `test_savegame` for no comma-decimal locale, `test_hotreload` as root).
- `test_projectiles`: 183 checks, 0 failures.
- `tools/verify-replay.sh --headless` on the smoke scene (600 frames; the last and the tick-60 corrupted checkpoints caught) and on the eight pinned scenes of `tools/check.sh` against their pins: all reproduced, no pin moved.
- `tools/verify-sim-corpus.sh modes` under Xvfb: the windowed and headless traces equal, every recording reproduced across the two, the anchors refused. It compares this tree's two hosts, not the old base.
- `tools/verify-bench-checksums.sh`: `physics_bench`'s four checksums equal.
- `tools/check.sh docs`: green.

### Owner decisions

As listed above, and one found while building: a Gameplay-mode save taken in flight keeps a projectile's velocity and restarts its counts (the running state is not scene data; a Runtime-mode checkpoint carries it). They are in the second table of section 5 of the [local testing queue](../../2026-12-05-local-testing-queue.md).

### After a review of the branch

Five findings on HP1 and HP14, each checked against the code; a case for each was seen to fail first, except the limit.

| Commit | What it is |
|---|---|
| `a312902` | a projectile stopped on a child collider of its own and was destroyed on tick 1; the accept hook now refuses its descendants |
| `458b8fa` | with `hitTriggers` a trigger reflected a ricochet, and a zone the shot started in stopped it: nothing reflects off a trigger now, and one a shot starts inside is reported as pierced, spends no pierce and is gone through. A trigger entered is still a target (owner decision) |
| `1383995` | a surface moving into a ricochet shot stops it with bounces left: kept and stated (ARCHITECTURE 7t), held by a case with a still-wall control; reflecting it needs the surface's motion (the relative-motion sweep, an owner decision) |
| `25e9b45` | the three authored counts wrapped past 32 bits (`asU32`); they saturate (`asCount`) |

`test_projectiles` is 259 checks at these commits. The smoke scene's recorded result (600 frames) is unchanged, `hash=b51f6661e8527f35`.

### Left

MSVC, a second CPU and a person's look: queue rows BK.HP1.01 to 03. Nothing here has run on a real GPU, and nothing here needs one.


## Added later: the script calls (ABI 14.19, 27 December 2026)

The script calls left out above are built for spawning and polling: `ctx->projectiles` has `spawn` (queued as a prefab spawn, so it first moves in the next tick), `hitCount` and `hitAt` (this tick's hits, each with its owner, surface and, for a hit zone, the zone and its multiplier). `EventQueue` events for hits are still not built.

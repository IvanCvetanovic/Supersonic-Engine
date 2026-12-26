# HS2: Persistent broadphase and accelerated physics queries (conditional on a measurement)

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is `#### HS2:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 2.5-4.5 person-weeks (guess, the row's) | depends on: E0, S1, S3, S28 (all built) | UPGRADING entry: additive

The row is conditional on a measurement, so the measurement comes first. **Result: the persistent sweep is NOT built; the query half is** (a grid over collider bounds, as an explicit index a caller builds and queries). Nothing that exists changes: no query, step, recording or save.

## The measurement (26 December 2026)

`tools/bench/broadphase_bench.cpp` (new): 2,000 static colliders (boxes, a tenth capsules, a tenth spheres) and 300 dynamic bodies, 270 asleep and 30 kept moving, over a ground plane; `field` spreads them over 200 x 200 m, `strip` along 2,000 m of X (a side view). GCC 13.3 Release, a shared cloud box (4 CPUs, load average about 3 from other builds), the median of 9 rounds; a second run of 5 rounds agreed to the digits shown for the step and within 4 percent elsewhere.

| Per step, ms | field | strip |
|---|---|---|
| `PhysicsSystem::Update` | 0.600 | 0.601 |
| the sweep (`SweepAndPrune`: sort and scan) | 0.207 (34.5 %) | 0.101 (16.8 %) |
| of which the sort | 0.085 (14.2 %) | 0.081 (13.4 %) |
| statics alone (gather, sort, scan; nothing to solve) | 0.501 | 0.395 |
| 200 raycasts | 25.9 (130 us each) | 25.1 |
| 50 sphere overlaps, radius 3 | 6.0 (120 us each) | 5.9 |

The reconstructed proxies find the pairs the step counted (8 and 8, 337 and 337), so the sweep timed is the step's sweep. A walk of the 2,300 colliders that sees none of them (`layerMask` 0) costs 6 ms per 200 raycasts, so the walk itself is a quarter of a query and the placement memo and the shape test are the rest.

**The decision.**
- **The sweep is not the step's problem.** It is 0.2 ms of a 0.6 ms step, about 1 percent of a 60 Hz frame. A persistent sweep keeps the same scan and can only save the sort, 0.085 ms at most, and pays for finding last step's order again. It is not built (rows 2, 3 of the approach), and the README's "deliberately no persistent broadphase" stands.
- The gather (bodies and proxies rebuilt each step) is the larger share, about 0.3 ms. The row's static cache would cut part of it: not built either (1 percent of a frame or less, and it sits in the solver's hot path where the pinned hashes are). Recorded as an owner decision.
- **Queries are measurably costly**: 250 queries over this world cost 32 ms, twice a 60 Hz frame and 53 times the step. Step 4 of the row is built.

## Built today (checked against the tree at `7188f73`)

- `PhysicsSystem::SweepAndPrune` (`src/core/PhysicsSystem.cpp:466`) sorts by `min.x` with the gather index as tie-break and scans; `Update` calls it at `:1728` on proxies `collect` (`:1161`) makes every step. S1's pair rules are inside it. It is not touched.
- Every query walks every collider: `forEachShape` (`src/core/PhysicsQueries.cpp:445`) visits the eight collider kinds in the solver's gather order, or by stable id under HS18's `canonicalOrder`, places each (memoised, `QueryShapeMemo`) and hands it to the query. `Raycast` (`:1523`), `RaycastAll` (`:1558`), the overlaps (`:1618-1720`), the casts (`:1946`) and `IsGrounded` are that walk plus a test each; a tie goes to the collider walked first.
- The bounds a query rejects on are exact supersets for every kind but terrain: `rayMissesBounds` (slab test with 1e-4 of slack), the AABB test of `overlapAgainstPlaced`, and the swept AABB (with a per-target tolerance) of `castAgainstOnce`. A heightfield is not rejected by any of them.
- HS1 (`SpatialGrid`, `SpatialIndex`) is a planar grid of points with radius, for units and pickups, answering by id. It does not see colliders, and a collider 200 m long would make its "widen by the largest radius" visit everything, so it is not reused.
- S28 (`SimCounts`) already counts broad-phase pairs.
- Engine callers of the queries: scripts (`ScriptEngine.cpp:146-344`), projectiles, the character controller, the 3D camera rig, IK foot placement and editor placement.

## Design

1. **`core/BoundsGrid.{hpp,cpp}`**, pure (no registry, no EnTT): a uniform grid over axis-aligned boxes.
   - `Build(items)`: each item is `{lo, hi, id, always}`. The grid lies on the two axes along which the boxes spread widest (so XZ, XY or YZ without being told); its cell is chosen for about one box a cell and never under twice the mean box side; at most 256 cells a side. A box that would sit in more than 64 cells is kept in a list every query tests. `always` items (and items with a number that is not finite) are a candidate of every query.
   - `Overlapping(lo, hi, out)`: exactly the ids whose closed box overlaps [lo, hi], plus the `always` ids; ascending, unique.
   - `AlongRay(origin, unit direction, length, out)`: exactly the ids whose box passes the slab test `rayMissesBounds` makes (the same float operations, parallel under 1e-8), plus `always`; ascending, unique. The cells are walked column by column along the longer planar component, with a margin of `1e-3 + 1e-5 * the largest coordinate`.
   - Its answers are its own predicates' answers, so a brute force over the items holds them to equality, not just to "superset".
2. **`core/PhysicsQueryIndex.hpp`**, class `PhysicsQueryIndex`, implemented in `PhysicsQueries.cpp`: a snapshot.
   - `Build(registry)` walks every collider once as a query does (same placement, same order, HS18's flag included) and files each one's bounds, slack included, with its kind, entity and compound part. Terrain is `always`; a collider the exact queries cannot see (not placeable) is not filed.
   - `Raycast`, `RaycastAll`, `OverlapSphere`, `OverlapShape`, `OverlapShapeHits`, `OverlapPoint`, `ShapeCast`, `ShapeCastAll`, `IsGrounded`, each with the signature of `PhysicsSystem`'s filter overload (no registry, no filter defaulted). Each asks the grid for candidates, visits them in walk order through the same per-kind code and runs the SAME query body as the walk does. `approximateShapes` asks for every collider (the legacy tests are not bounded by these boxes).
   - **The contract**: between `Build` and the last query nothing that changes a collider or its place may happen (no transform, collider, parent, activation or switch change, no step). The answers are then those of the walk, element for element. Entities destroyed since are left out rather than answered for; nothing else is detected.
3. **One body per query.** The query functions in `PhysicsQueries.cpp` are written over a `walk(wanted, visit)` callable, and `forEachShape`'s per-kind bodies become one emitter each, used by the walk and by the index alike. The walk's behaviour is unchanged; the existing query suites and `physics_bench`'s checksums (the pinned four and `exact`, `casts`) hold it.
4. **Not wired into the engine.** No engine system builds an index on its own, so no existing call changes cost or risk. A game (or a later row) opts in.

## Steps
1. This card (commit alone), with the measurement bench already run; then the bench (commit).
2. `test_queryindex`: the `BoundsGrid` cases against a stub, then the grid.
3. The refactor of `PhysicsQueries.cpp` (emitters, query bodies over a walk), with the existing suites and `physics_bench` unchanged.
4. The index: the differential cases against a stub, then the code.
5. The bench's index rows and checksum equality; ARCHITECTURE 7y, UPGRADING, the queue rows, the tracker, this card's "As built"; mutants of the grid and the index run against the suite.

## Tests and controls
- **Grid oracle**: brute force over the items with the two predicates, on seeded random boxes (huge ones, flat ones, far from the origin) and queries (rays grazing box corners and edges, parallel and nearly parallel to axes, unbounded, from outside the grid). *Controls:* a brute force that forgets the large list, and a tampered answer, must be told apart.
- **Differential** on many seeded worlds with every collider kind (box, capsule, sphere, hull, terrain, tile map, mesh, compound), triggers, layers, masks, parents, uneven and negative scales, NaN and infinite placements, ties at one place, switched-off entities and `canonicalOrder`: every query of both paths compared element by element, floats by their bytes, and the accept and `acceptPart` hooks' call sequence too. *Controls:* a collider moved after `Build` must make them differ (the comparator can see a difference); a world built in the other order must give another tie winner (the tie cases can fail).
- **The index prunes**: a local query's candidates are far fewer than the entries.
- **Stale safely**: destroyed entities and removed components after `Build` are skipped without a crash.
- The pins: `physics_bench`'s checksums, `test_determinism`, `tools/check.sh replay`'s checkpoints.

## Owner decisions (the simplest choice that does not close the other door)
- The persistent sweep and the static proxy cache are not built (the numbers above).
- The index is explicit: a caller builds and queries it. Other way: a registry scope in which `PhysicsSystem`'s own queries use it, or engine systems (projectiles, the script ABI's raycast) building one per tick.
- No script ABI block (a script cannot reach the index).
- Staleness is the caller's to avoid; nothing tracks dirty colliders.
- Terrain is a candidate of every query (its bounds are not a superset of its surface).

## Not built
Incremental updates of the grid, a 3D grid, a persistent broadphase, a static proxy cache, threads, a script block, a distance-sorted overlap (`RaycastAll` is already sorted).

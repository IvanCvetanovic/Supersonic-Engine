# HS1: Deterministic spatial index for simulation queries

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Unplaced (backlog) | lane: cloud | 2-3.5 person-weeks (guess) | depends on: X2, S3, S28 | UPGRADING entry: additive

A uniform grid over the positions of units, projectiles and pickups that answers "who is near" without walking every collider. It is a pure class (no registry) plus a small registry adapter.

**Built today (checked against the tree at `3953c0e`)**
- `PhysicsSystem::Raycast`, `OverlapSphere`, `OverlapShape`, `OverlapPoint`, `RaycastAll` are linear walks over every collider, `forEachShape` (`src/core/PhysicsQueries.cpp:429`; `OverlapSphere` `:1378`, `OverlapShape` `:1407`, `RaycastAll` `:1330`), with a placement memo (ARCHITECTURE.md:3638 quotes 7.6 ms to 2.9 ms a tick for 300 spheres and 250 queries). The row's `PhysicsSystem.cpp:2588, :2756, :2804` cites are stale: the queries left the solver's file in S3.
- The vocabulary S3 built: `QueryFilter` (`src/core/PhysicsSystem.hpp:27`: `layerMask`, `ignore`, `includeTriggers`, `moverLayer`, `approximateShapes`, `hitFromInside`), results APPENDED to the caller's vector, a touch counts, `OverlapSphere` with a radius of 0, NaN or -infinity finds nothing and +infinity finds everything, `RayHit {entity, point, normal, distance, hit, startsInside, isTrigger}`, `RaycastAll` sorted by distance with a tie-break and cut to `maxHits`, a ray from inside is distance 0 unless `hitFromInside` is off.
- A grid placed in the world: `NavBounds` (`src/core/NavGrid.hpp:331`: corner of cell (0, 0), cell size, `Plane::XZ` or `XY`; in `XY` the second cell axis runs DOWN, `NavGrid.cpp:586-605`).
- Stable ids (X2): `IdComponent`, `EntityIds::Of`, and `EntityIds::Before` (`src/core/EntityIds.cpp:203`), a strict total order in which an entity with an id comes before one without and two without are ordered by index.
- Where a parented entity is now: `TransformSystem::CurrentWorldMatrix` (`src/core/TransformSystem.cpp:213`), composed from local transforms (hashed state), not from the cache `UpdateWorldTransforms` fills once a frame.
- Switched off entities: `Activation::Any` and `IsActive` (`src/core/Activation.hpp:67`).
- Ordering discipline: the sweep's strict total order with NaN last (`src/core/PhysicsSystem.cpp:458`, `src/core/FloatOrdering.hpp`).
- Nothing named a spatial hash, uniform grid, quadtree or nearest-N exists (`grep` over `src` and `tests`).

**Design**

1. `core/SpatialGrid.{hpp,cpp}`, class `SpatialGrid`: no registry, no Vulkan, no EnTT.
   - `Config {NavBounds bounds; uint32_t width, height}`: the same placement as a `NavGrid`, so a game can hand both the same `NavBounds`. `Configure` refuses a zero side, more than `kMaxCells` (1,048,576, NavGrid's cap) cells, a non-finite origin and a cell size that is not finite and positive, leaving the grid as it was; a successful call drops the entries.
   - `Entry {uint64_t id; glm::vec3 position; float radius; uint32_t mask; uint32_t handle}`: the row's {stable id, position, radius, 32-bit game mask} plus an opaque `handle` the grid only hands back (the adapter puts the entity there). `id` 0 is `EntityIds::kNone` and means nothing special here.
   - `Build(entries)` refuses a non-finite position (any of its three components) and a non-finite or negative radius, counts them in the report, orders the rest by (id, handle) (skipped when they already are), then counting-sorts them by cell, so each cell holds ascending ids. Nothing is incremental: `Build` replaces everything.
   - **Planar.** Distances, shapes and rays are measured on the grid's plane (XZ: x and z; XY: x and y); the third coordinate is kept in the entry and ignored. Entries outside the bounds are filed in the nearest edge cell and a query's cell range is clamped the same way, so none of them is ever missed (the clamp is monotonic).
   - `OverlapSphere(centre, radius, filter, out)`: every entry whose disc (radius `entry.radius`) touches the query disc: `d² <= (radius + entry.radius)²`. A radius that is not positive (0, negative, NaN) finds nothing, +infinity everything, as S3's.
   - `OverlapBox(centre, halfExtent, filter, out)`: axis-aligned on the plane (the half extent's plane components), entries whose disc touches the rectangle. A negative or NaN half extent finds nothing; 0 is a degenerate rectangle, not nothing.
   - `NearestN(centre, k, maxRadius, filter, out)`: the first `k` of `OverlapSphere(centre, maxRadius)` in ascending (squared distance of centres, id, handle). It searches a disc that doubles until the `k`th entry is inside it, so its cost is that of the neighbourhood and not of the grid. `k` 0 finds nothing.
   - `RaycastAll(origin, direction, maxDistance, filter, out, maxHits)`: the entries whose disc the planar ray meets, in ascending (distance along the planar ray, id, handle), cut to `maxHits` when non-zero. A hit at exactly `maxDistance` counts, a tangent touch counts, a ray from inside a disc is distance 0 (skipped when `filter.hitFromInside` is false), a zero planar direction, a non-finite origin or direction and a non-positive or NaN range find nothing, +infinity is unbounded. It visits, per column the segment spans (widened by the largest radius), only the rows the segment can reach there.
   - `CellWalk(from, to, cells)`: the grid cells the segment between two world points passes through, in order from `from`, clipped to the grid, a corner crossing taking both side cells (the supercover, as `NavGrid::LineOfSight` treats corners). For line of sight over a game's own per-cell map.
   - Overlap and nearest results are appended and in their documented order; the appended part is sorted, the caller's earlier contents are untouched. `Stats {cellsVisited, candidatesTested}` is filled when asked for (added to, not reset).
   - Queries are `const` and touch no member, so several threads may query one built grid at once (HS6 will want that); `Build` and `Configure` may not run beside them.
   - All arithmetic on positions is in `double` from `float` inputs, with `+ - * / sqrt floor` only, and `SupersonicCore` compiles with contraction off.
2. `core/SpatialIndex.{hpp,cpp}`: the registry adapter, class `SpatialIndex`, owning one grid and its scratch.
   - `Rebuild(registry, range, shapeOf)`: `range` is anything that yields entities (a view, a vector); `shapeOf(entity)` returns `std::optional<SpatialShape{radius, mask}>`. An entity that does not exist, has no `TransformComponent`, is switched off (itself or an ancestor) or is refused by `shapeOf` is left out. Position: `transform.position` for a root, `CurrentWorldMatrix` for a parented one (where it is now, not the cached matrix of the last frame). Key: `SpatialKey(registry, entity)`, the stable id, or `2^63 | index` for one without, which is `EntityIds::Before`'s order; handle: `entt::to_integral(entity)`.
   - The same queries as S3, `(centre, radius, outEntities, QueryFilter)` shaped: `OverlapSphere`, `OverlapBox`, `NearestN`, and `RaycastAll` into `std::vector<PhysicsSystem::RayHit>` (entity, point on the ray, planar normal from the centre, planar distance, `startsInside`). `QueryFilter::layerMask`, `ignore` and `hitFromInside` are read; `includeTriggers`, `moverLayer` and `approximateShapes` describe colliders and are not.
   - It is a snapshot: entities destroyed after `Rebuild` are still in the answers until the next one.
3. **No StateHash entry** (the grid is derived from hashed state, rebuilt by whoever uses it) and **no engine call site**: a game builds it from its own layer or script, in the tick's `layers` or `scripts` step (ARCHITECTURE.md 8f).
4. `tools/bench/spatial_bench.cpp`: 5,000 entries, rebuild and query timings and a checksum (printed, not pinned).

**Determinism.** Results are a function of the entry set, never of insertion order: every output is sorted by a total order over its own fields, and the only state is rebuilt from the entries. No `std::unordered_*`, no `std::sort` on a non-total key that can reach an output, no libm transcendental, no time. `double` keeps the intermediate results exact for float inputs in the ranges a game uses; a result is IEEE basic operations on both sides, the same on every machine with contraction off.

**API, ABI and data format.** New headers and sources only. No script ABI change (a script has no registry view to hand the adapter; a later row can add a block), no file format, no component, no editor control.

**UPGRADING.md draft.** `Level: Build` (new source files, no CMake option). Additive: two new classes. Affects: neither live game names them; nothing moves. To do: nothing. Verified: not run against the games (their repositories are not here).

**Steps** (each test seen to fail before its code)
1. This card.
2. `test_spatialgrid` with `Configure`, `Build`, `OverlapSphere`, `OverlapBox` cases against a stub; then the code. Registered with `add_engine_test` and the counts, README table and badge moved in the same commit.
3. `NearestN`: cases, then code.
4. `RaycastAll` and `CellWalk`: cases, then code.
5. The brute-force oracle over seeded scenes, the 50-permutation byte-identity, the counts, and the pinned result hash.
6. `SpatialIndex`: cases through a registry (stable-id order under churn, pool-order independence, switched off, parented, filter), then code.
7. Bench, ARCHITECTURE 7s, UPGRADING, the queue rows, the tracker, this card's "As built"; mutants of the grid and the adapter run against the suite.

**Tests and controls.** `tests/test_spatialgrid.cpp`, one suite.
- Hand-numbered cases for every query: touches, exact range, ties by id, inside, tangent, entries outside the bounds, both planes, refusals.
- **The oracle**: brute force written from the definition (planar distance, ray against circle), with no cells; compared on seeded scenes of hundreds of entries, many outside the grid, radii from 0 to larger than a cell, grids of one cell to thousands. *Control:* the comparison must reject a result with one entry dropped, one swapped out of order, and a brute force that ignores entries outside the grid (so the scenes exercise the clamp).
- **Permutations**: 50 shuffles of one entry set give byte-identical results. *Control:* the shuffles differ from each other and a serialisation of input order differs (the check can see order).
- **Counts**: cells visited and candidates tested on hand scenes; a grid query tests fewer candidates than the brute force on a spread-out scene. No millisecond thresholds.
- **Pinned hash** of the results of a seeded workload, computed from the brute force, the same on every compiler. *Control:* one entry moved by one step changes it.
- **Adapter**: the stable order under destroy/create churn (index order differs from id order, so the test can tell them apart); two registries built in different orders answer alike; a `StateHash` of the world is unchanged by `Rebuild` and queries (*control:* moving a transform changes the hash).

**Open questions for the owner** (the default taken is in brackets)
- One shared grid or one per use? [One per use: the grid is a value the caller owns, nothing global.]
- XZ only, or 3D cells for flyers and multi-storey maps? [XZ or XY, planar distances; the entry keeps the third coordinate, so a 3D metric can be added without changing `Entry` or `Build`.]
- Result type S3's entity or X2's stable id? [Both: the pure class answers ids, the adapter answers entities, ordered by stable id.]
- What is indexed? [Whatever range and shape callback the caller hands the adapter; no new component, nothing in a scene file.]

**Not in this row.** The incremental cell-move path (only if a profile shows the 5,000-entry rebuild over about 0.3 ms); 3D cells; a shape-probe overlap (`OverlapShape` over the grid: the narrowphase is the colliders', units have none); a script ABI block; a parallel build; HS6's avoidance.

## As built (25 December 2026, branch `cloud/bk-strategy`)

- `core/SpatialGrid.{hpp,cpp}` (pure: no registry, no EnTT), `core/SpatialIndex.{hpp,cpp}` (the registry adapter), `tests/test_spatialgrid.cpp` (the 108th suite; 923 checks as first built, 938 after the review pass), `tools/bench/spatial_bench.cpp`. Nothing in the engine calls either class.
- Commits: `7b5c449` the card; `2441748` configure, build, `OverlapSphere`, `OverlapBox` (suite registered, counts); `a7a35ee` `NearestN`; `e117e28` `RaycastAll`, `CellWalk`; `bd38045` the oracle, permutations, counts, pins; `303b2f8` ignore by handle and the hit's centre; `e7d8450` `SpatialIndex`; `f8bb4a6` the mutants' findings; `d26e4b6` `partial_sort`; `35e71a1` the bench; `897d6bd` sequenced random draws; and the closing commit (this section, ARCHITECTURE 7s, AGENTS, the queue, the tracker).

**Where it differs from the design above**
- `Build` does not sort by id. A mutant that removed the sort survived, and rightly: every query sorts its own answer by a total order over the answer's fields, so the order inside a cell is never visible. A rebuild is the counting sort alone.
- `Filter` gained `ignoreHandle` (S3 ignores an entity, not an id), and `Hit` gained `centre`, for the adapter's normal.
- `NearestN` orders only the `k` it keeps. Sorting everything it gathered made a nearest-8 from empty ground cost more than walking all the entries.
- The pinned hash: `OverlapSphere`, `OverlapBox` and `NearestN` answers are held equal to the brute force's in the same run and then pinned; the rays' pin is the grid's own, because the brute force's distances differ in the last bits.
- The oracle builds every fourth query to touch exactly (a disc, a box side or a ray's range on an entry's edge). Random coordinates never landed on a boundary, and the control that a strict comparison must change an answer found none until it did.

**Found while building.** The bench and the suite drew several random numbers inside one argument list, whose order C++ leaves unspecified: GCC and Clang built different bench fields. The suite's pins had not noticed, because swapping x and z is an isometry of the plane. Every draw is now its own statement, and the two compilers agree on the bench's checksum (`3c0c54f7cf3c071a`) and the suite's pins.

**Measured** (the cloud box, GCC 13.3 Release, a shared machine): a rebuild of 5,000 entries 0.1 to 0.2 ms (the row's bar for an incremental path was 0.3 ms: not built), of 20,000 0.3 to 0.6 ms; a 6 m radius query 1 to 5 µs; nearest-8 from a unit's own position 1.5 to 5.5 µs, from far from every cluster 11 to 36 µs (the doubling disc overshoots into a whole cluster; a ring-by-ring search would be the fix).

**Not built.** The incremental cell-move path; 3D cells; `OverlapShape` over the grid; a script ABI block; a parallel build; HS6. `SpatialIndex`'s queries allocate their scratch per call; a hot loop can use `Grid()` with its own vectors.

**Verification (cloud).** Each case was run against a stub or the code before it and seen to fail first; the oracle and pin cases were written after the code and are held by their controls (a brute force that forgets entries outside the grid, one where a touch does not count, a tampered answer, a moved entry). 23 planted defects in the two classes: every one fails `test_spatialgrid` (two first survivors: the off-centre ray-from-inside case was added, and the dead sort removed). GCC 13.3 Release with `SUPERSONIC_WERROR`, Clang 18.1.3, and GCC with AddressSanitizer and UndefinedBehaviorSanitizer: 923 checks, 0 failures. `tools/check.sh docs` passes. The other suites were not run: nothing they compile changed.

**Local.** BK.HS1.01 (MSVC build and suite) and BK.HS1.02 (the bench on both laptops), [local testing queue](../../2026-12-05-local-testing-queue.md). Owner decisions are in its Section 5.

## Review pass (25 December 2026)

A reviewer reported three defects in the grid. Each was reproduced before it was fixed, and each has a case in `test_spatialgrid` that was seen to fail on the code before it.

- **A corner was found only where the two crossing parameters were equal doubles.** With a cell size or an origin that binary cannot hold (0.1, 0.3, 0.32, 1.6, an origin of -3.3), one side cell of a corner was left out: a line of sight built on `CellWalk` passed wall corners that `NavGrid::LineOfSight` refuses, and the two directions of a walk named different cells. A crossing within the float rounding of the two points of a corner (2 float epsilons of the largest coordinate, in cells) now counts as through it. The new case holds the walks between all middles of 12 by 12 cells, nine placements, to the closed supercover in integers. The price: a segment that misses a corner by less than that rounding takes the side cells too; at coordinates of 1,000 with cells of 1 that is about a four-thousandth of a cell.
- **The cell cap was judged in `size_t`,** which is zero for 65,536 by 65,536 on a 32-bit build (armeabi-v7a): `Configure` would have accepted it and `Build` written past one cell start. Now a 64-bit product. This box has no 32-bit toolchain: the case was seen to fail with the product narrowed to 32 bits, and no 32-bit build was run.
- **A ray missed discs it only touches,** radius-0 entries lying exactly on a diagonal ray among them (464 of 1,632 lattice points): the discriminant of a tangent came out below zero. Below zero the perpendicular distance now decides, within its rounding. The rays' pinned hash did not move. The brute force had the same formula, so it now decides who is met in exact integers.


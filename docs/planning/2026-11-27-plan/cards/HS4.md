# HS4: Nav map features: size classes, dynamic obstacles, terrain, placement queries

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Unplaced (backlog) | lane: cloud | 3.5-6.5 person-weeks (guess) | depends on: HS3 (built), S24 (built), S25 (built) | UPGRADING entry: additive

A real map needs units of different sizes, buildings that appear and disappear, terrain that is too steep or too deep, and an answer to "can I put this here". All of it is new code beside the grid; nothing that exists changes.

**Built today (checked against the tree at `b9e99c1`)**
- The costs are a `NavCostMap` (`src/core/NavCostMap.hpp:26`: `uint16`, 0 a wall, outside the map a wall; `Version` and a content `Digest` at `:63`, `SameContent` at `:66`). `NavGrid` stores its costs in one and hands it out as `CostMap()` (`src/core/NavGrid.hpp:195`); only `NavGrid` and the map have `SetCost`.
- `FlowFieldCache::Request` (`src/core/FlowFieldCache.hpp`) takes a `NavCostMap` and an opaque `agentClass`; it snapshots by class (`src/core/FlowFieldCache.cpp:17`), judges freshness by `SameContent` and hashes what a field was built on.
- `NavSystem::StampColliders` (`src/core/NavSystem.cpp:108`) writes walls under boxes and spheres, with S24's `NavStampOptions` (`src/core/NavSystem.hpp:24`: layer mask, height window, capsules, hulls) - the row's optional "layer and height-band filter" is therefore **done**. It only ever blocks. `test_nav` pins the hash of the default stamp (`tests/test_nav.cpp:1937`).
- Publishing into the state hash: `Publish`, `PublishCostMap`, `PublishFlowFields` and `RegisterContributor` (`src/core/NavSystem.cpp:274-311`), which folds what is published under a name, in that order.
- No agent radius, no dynamic obstacle, nothing that reads a heightfield, no placement query (searched `src/core/Nav*` and `FlowField*`).
- Heightfields: `Heightfield::HeightAt` (`src/core/Heightfield.cpp:281`) is the surface the solver collides; `HeightfieldCache::Read` (`src/core/HeightfieldCache.hpp:72`) is the way in for a reader that keeps nothing. The solver puts it in the world with the entity's translation, the normalised columns of its world matrix and the largest column length as one scale, and skips a terrain on an entity with a box, capsule or sphere collider (`src/core/PhysicsSystem.cpp:1327-1375`).

**Design**

1. **Sizes** (`core/NavClearance.{hpp,cpp}`). A class is a radius `r` in cells: a unit that needs `2r+1` cells across. `NavWallDistances(map)` is a two-pass chamfer transform (10 a straight step, 14 a diagonal: the search's integers) giving each cell its distance to the nearest wall, the outside of the map counted as wall. A cell is open to class `r` when it is open and its distance is greater than `10r + 4` (class 0: the map itself). At `r = 1` that is exactly "no wall in the 3 by 3"; the corridor rule at every `r` is "a passage needs `2r+1` open cells"; at larger `r` the disc's corners are rounded. An open cell keeps its own cost (mud under the unit's edge does not slow it). `NavClearance::Map(base, r)` returns the eroded map (radius 0 returns `base` itself), cached per radius and rebuilt only when `base`'s content (size and digest) has changed; one transform serves every radius. A game asks `cache.Request(clearance.Map(grid.CostMap(), r), goals, tick, r)`.
2. **Placement** (same files). `NavCanPlace(map, footprint)`: the footprint (`NavFootprint {x, y, width, height}` in cells, beside `NavCell`) is wholly inside and every cell open. `NavClearance::CanPlace(base, footprint, r)` asks it of class `r`'s map, so it also means "at least `r` open cells between the footprint and any wall". `NavNearestFree(map, from, out, maxRing)`: the open cell first in a fixed spiral: rings of growing Chebyshev distance, within a ring the cells nearest the middle of a side first (`min(|dx|, |dy|)`), then row by row - at ring 1 the order of the engine's neighbour table. `from` must be inside the map; `from` itself is ring 0.
3. **Obstacles** (`core/NavObstacles.{hpp,cpp}`). A value the game owns, one per grid. `Stamp(grid, footprint, &changed)` blocks the footprint's cells and counts them, remembering each covered cell's cost; `Unstamp` takes away one stamp of exactly that footprint and restores a cell's cost when its count reaches zero, so overlapping buildings and a building over a wall or mud come out right in any order. Both are all or nothing (an empty or outside footprint, an unstamped one, or a grid of another size are refused with nothing changed) and give the changed cells sorted by index. The cost write bumps the map's version and stales the fields, which HS3's cache rebuilds under its budget: **no incremental repair**. Both `NavGrid` and `NavCostMap`. The static world is written first: a cost written to a covered cell is replaced when the last obstacle leaves it. `Hash()` folds what an unstamp will read; `NavSystem::PublishObstacles` puts it in the oracle, folded after the cache.
4. **Terrain** (`NavSystem`). `StampHeightfield(bounds, field, world, grid, options)` and `StampHeightfields(registry, bounds, grid, options)` (every terrain the solver would collide, not a trigger, not switched off, on the layer mask). A nav cell is cut into `k` by `k` squares (`k = 0` in the options means `ceil(cellSize / terrain spacing)`, at most 16); each lattice point's height is read once with `HeightAt` and **quantised to whole millimetres**, and every later test is integer. A cell is blocked when a triangle of a square (split as the terrain mesh splits its cells) is steeper than `slopeLimitThousandths` (rise over run; `gx^2 + gz^2` against the limit, in integers) or a lattice point is below `waterLevelMm`. Where the nav grid lines up with an unrotated terrain the triangles are the ones the solver collides. A lattice point off the terrain is not read, so cells outside it are left alone; only XZ grids; a tilted terrain (its up axis not the world's) is refused with a warning. Only blocks, as `StampColliders` does.

**Determinism.** Integers in the erosion, the spiral, the obstacle counts and the terrain tests. Floats only where the heightfield is read (IEEE `+ - * /`, `floor`, `sqrt` for the column lengths, contraction off), on the same asset on every machine. No unordered containers, no libm transcendental, no clock, no thread. Obstacle results do not depend on the order of stamps.

**API, ABI and data format.** New headers and new static functions; `NavStampOptions`, `StampColliders`, `NavGrid` and `FlowFieldCache` unchanged. No script ABI change, no component, no file format, nothing in a scene.

**UPGRADING.md draft.** `Level: Build` (new source files). Additive. Affects neither live game. To do: nothing.

**Steps** (each test written against stubs and seen to fail before its code)
1. This card.
2. `test_navmap` (registered; counts, README table and badge): the chamfer transform against a brute-force oracle, the eroded maps, the cache; then `NavClearance`.
3. `NavNearestFree` and `NavCanPlace` against a sort of every cell; then the code.
4. `NavObstacles`: order independence, overlap, refusals, changed lists, the hash and the contributor; then the code.
5. `StampHeightfield`: hand-numbered ramps and basins, an oracle from `TriangleAt`'s normals on aligned random terrain, sampling, rotation, the registry rules; then the code.
6. ARCHITECTURE, tracker, queue rows, "As built"; planted mutants of the new code against the suite.

**Tests and controls.** `tests/test_navmap.cpp`, one suite. `test_nav` and `test_flowfield` unchanged.
- **Erosion oracle:** for every cell, the least `10 max + 4 min` over every wall cell and the ring of cells outside, on seeded maps with walls and mud; the eroded map cell by cell. *Controls:* an oracle with threshold `10r`, and one that does not count the outside, disagree somewhere.
- **Spiral oracle:** every cell of the map sorted by the spiral key, the first open one. *Control:* a row-major tie order disagrees.
- **Obstacles:** counts and costs against a recount from the list of live footprints, over seeded stamp and unstamp sequences. *Control:* an unstamp that restores at any count is caught.
- **Terrain oracle:** on aligned seeded terrain, a cell is blocked exactly when `Heightfield::TriangleAt`'s normal at a triangle's centroid says it is steeper than the limit (terrain whose slopes are within 1e-3 of the limit are not used). *Control:* a rule by the steepest edge instead of the gradient disagrees. Hand cases at the exact limit and one above, and at the water level.
- **Pins:** a fold of the eroded maps and of a terrain stamp over seeded inputs.

**Open questions for the owner** (the default taken is in brackets)
- A few fixed classes (small, medium, large) or any radius? [Any radius in cells, cached per radius; a game may use three.]
- Is `10r + 4` the clearance wanted, and is the map's edge a wall? [Yes and yes.]
- Should `CanPlace` keep a gap for units around a building? [It asks for the class given: radius 0 is the footprint alone; radius `2r+1` keeps class `r` passing.]
- Tilted terrain? [Refused; only an upright one is read.]
- Hierarchical pathfinding, and a navmesh? [Both stay out, as the row says; the 1,048,576-cell cap stays.]

**Not in this row.** Incremental field repair (D* Lite), incremental erosion, a cost on slopes, a script ABI block, a footprint from a world box, carrying obstacles in a save, `FindPath` of a class (a game copies the eroded costs into a `NavGrid`), HS5's movement.

## As built (25 December 2026, branch `cloud/bk-nav`)

- `core/NavClearance.{hpp,cpp}` (`NavWallDistances`, `NavCanPlace`, `NavNearestFree`, `NavClearance`), `core/NavObstacles.{hpp,cpp}`, `NavFootprint` in `core/NavCostMap.hpp`, `NavTerrainOptions` and `NavSystem::StampHeightfield`, `StampHeightfields`, `PublishObstacles`, `PublishedObstacles`, and `tests/test_navmap.cpp` (the 113th suite, 20,946 checks). Nothing in the engine calls any of it. No component, no script ABI, no file format, no tick step.
- Commits: `09a1748` the card; `2eb9039` size classes (suite registered, counts); `05e11e7` placement queries; `1db8dfd` obstacles and publishing; `6883ff5` terrain; `6fab999` the turned-terrain case; and the closing commit (this section, ARCHITECTURE 12c, the tracker, the queue rows).

**Where it differs from the design above**
- A lattice point within 0.001 terrain units outside the terrain's edge counts as on it. A quarter turn made with sines and cosines is not exact, and without this a turned terrain lost the cells along one edge.
- "Upright" is also refused for a sheared terrain (its two ground axes not level and square to one another), so that the transpose of the axes takes a world point back into the terrain.
- `CanPlace` of class r leaves at least r open cells between the footprint and a wall in the same row or column; on a diagonal the corners are rounded, as the class map's are.

**Found while building.** The turned-terrain case uses exact matrices, which cannot tell whether the edge slack is there, so a second case turns a terrain with `glm::rotate`; removing the slack fails it. The planned claim that a placed footprint keeps r open cells everywhere was wrong on a diagonal (below).

**Measured** (the cloud box, GCC 13.3 Release, two other builds running; medians of five, a map with about one wall in twenty-three)

| map | wall distances | first class map (distances and erosion) | terrain stamp (aligned, one square a cell, 600 thousandths and water) |
|---|---|---|---|
| 256 | 0.6 ms | 1.0 ms | 15 ms |
| 512 | 2.7 ms | 3.9 ms | 50 ms |
| 1,024 | 11 ms | 17 ms | 207 ms |

A terrain is stamped once at load. A class map is remade when the map's content changes, so a game with three classes and a building placed on a 1,024 map pays about one transform and three passes, some tens of milliseconds, on the tick the building lands; incremental erosion is the next step if a game needs it.

**After review** (`a2f8c0e`, `c487a5f`, `f763e05`, `357800b`; each shown by a failing case first). A terrain mirrored in X or Z was stamped: refused now by the handedness of its axes. The sample lattice was anchored at the nav grid, so an offset from the terrain's vertices stepped over pits and steep walls, and a quarter turn judged the other diagonal: a cell wholly on the terrain is now judged by the terrain's own triangles clipped to it unless `samplesPerCell` is named, held by an oracle from `HeightAt` and `TriangleAt` over offsets, cell sizes and quarter turns (exact and made with sines). A cell only partly on the terrain is still read in whole squares, so a sample at the terrain's border between their corners can be stepped over. An aligned stamp costs what it did; a quarter of a unit off the lattice a 1,024 map took 410 ms against 163 ms aligned (256: 29 against 18 ms), the price of judging every triangle that can stop a unit. `NavNearestFree` walked every ring's whole length past the edges (8 s on 65,536 by 16); it is bounded by the map's cells now and can say how many it asked about. 8 planted defects in the new read: all fail `test_navmap`.

**Not built.** Hierarchical pathfinding, a navmesh (the row refuses both), incremental field repair, incremental erosion, a slope cost, a script ABI block, a footprint made from a world box, obstacles in a runtime save, a `NavGrid` path of a class (copy the class map's costs into a grid), a bench in `tools/bench`. Stamping a triangle-mesh collider (HP11, built beside this card): `StampColliders` and `StampHeightfields` do not read `MeshColliderComponent`, so it stamps nothing and a game blocks those cells itself.

**Verification (cloud).** Every part's cases were run against a stub and seen to fail before the code (the class maps against identity, the queries and obstacles against returning false, the terrain against stamping nothing). Controls: the erosion oracle with a threshold a diagonal short and with an open edge, the base map in place of the class map, the spiral with corners first, an obstacle model that restores under a standing building, the slope rule by the steepest edge, one sample a cell stepping over a trench. 20 planted defects in the new code, every one failing `test_navmap`. GCC 13.3 Release with `SUPERSONIC_WERROR`, every target; all 115 ctest entries pass under `xvfb-run` (`test_json`, `test_inputmap`, `test_savegame` and `test_hotreload` Skipped by their own lines, as on this box without a comma locale and as root); `test_navmap` also under AddressSanitizer and UndefinedBehaviorSanitizer with no finding; Clang 18.1.3 `-Werror` accepts the new sources and the suite (syntax only); `tools/check.sh docs` passes. `test_nav`'s pinned default stamp and every other pinned value are unmoved. The full gate runs at integration.

**Local.** BK.HS4.01 (MSVC build and suites), [local testing queue](../../2026-12-05-local-testing-queue.md). Owner decisions are in its Section 5.

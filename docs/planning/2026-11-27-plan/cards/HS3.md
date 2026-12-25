# HS3: Flow-field service: many goals, cached, budgeted

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Unplaced (backlog) | lane: cloud | 3-5.5 person-weeks (guess) | depends on: S24 (built), S28 (built) | UPGRADING entry: additive

One cost map, any number of flow fields over it, cached by goal set, built a fixed number of cells at a time, and read with a direction that glides instead of walking an eight-way staircase. `NavGrid` stays, as a thin wrapper over the same pieces.

**Built today (checked against the tree at `8889566`)**
- `NavGrid` (`src/core/NavGrid.hpp:35`) holds one cost array, one distance field and one goal list per object; `Build` (`NavGrid.cpp:89`) is a whole-grid integer Dijkstra over `std::map<uint32_t, std::vector<uint32_t>>` (`:114`), eight neighbours in a fixed order (`:39`), no corner cutting; `FlowAt` (`:222`) takes the strictly closer neighbour in that order; `Hash` (`:265`) folds size, costs, goals and whether the field is current. `FindPath` (`:311`) is S24's A*, with the rules written a second time on purpose so that the two can be compared.
- A cost write staleness flag throws the field away: any `SetCost` or `Fill` makes `FieldIsCurrent` false, and the next search is the whole grid again.
- `NavSystem::StampColliders` (`NavSystem.cpp:107`) writes walls into a `NavGrid`; `Publish`/`RegisterContributor` (`:248`, `:265`) put a published grid into `StateHash`.
- `test_nav` pins whole fields (`tests/test_nav.cpp:431`), the path pins of S24 and the exact uint32 overflow edge at cost 65,535 (`:483`). Its pins must not move.
- Cells are capped at 1,048,576 (`kMaxCells`). Neither live game names `NavGrid`; the owner's own RTS may.
- HS1's `SpatialGrid` answers "who is near" and shares nothing with this row but `NavBounds`; the row does not ask for it, so it is not used.

**The queue, measured before choosing** (the row asks for 512x512; scratch program, GCC 13.3 -O3, the cloud box with another build running, best of 9 rounds, two runs; all three gave identical distances)

| 512 x 512 scene | `std::map` of vectors (today) | radix heap | Dial circular buckets |
|---|---|---|---|
| open ground | 9-17 ms | 10-19 ms | 10-17 ms (window 15) |
| 20% walls, mud 2-9 | 27-29 ms | 19-21 ms | 18-19 ms (window 127) |
| mud 2-255 | 35-42 ms | 21-27 ms | 24-29 ms (window 3,571) |
| mud 2-65,535 | 57-89 ms | 25-40 ms | 47-58 ms (window 917,463) |

The **radix heap** is taken: never much behind the best, no window, so no cost ceiling (the old objection to Dial stands for a cost of 65,535). `uint16` costs keep their whole range, `test_nav`'s overflow corridor included, and `NavGrid`'s API does not change. The distances are unique, so the queue can move no pinned value; equal keys leave in push order, as the map's buckets did.

**Design**

1. `core/NavCostMap.{hpp,cpp}`: the costs, alone. `NavCell {x, y}`, `uint16` cost with 0 a wall, the constants (`kStraightStep` 10, `kDiagonalStep` 14, `kUnreachable`, `kMaxDistance`, `kMaxCells`), `Resize`, `SetCost`, `Fill`, `CostAt` (blocked outside). `Version()` counts changes (a write of the value already there is none); `Digest()` is a 64-bit sum of a mix of (index, cost) per cell, kept up to date in O(1) per write and recomputed by `Resize` and `Fill`; `SameContent` compares width, height and digest; `Hash()` folds size, digest and version.
2. `core/FlowField.{hpp,cpp}`: `FlowSearch`, the resumable Dijkstra over a radix heap (`Begin` over a cost array and goals, `Step(maxCells)` settles at most that many cells, done when every reached cell is settled), and `FlowField`, one field over a **frozen copy** of a cost map (`shared_ptr<const NavCostMap>`, so fields built from one version share one copy). `Step` until `Complete()`; **every read of an incomplete field answers unreachable**, so a half-built field is never visible. `DistanceAt`, `FlowAt` (the eight-way rule of `NavGrid`), `FlowDirection`.
3. `FlowDirection(x, y)`: a unit `glm::vec2` in cell axes (x to the right, y to the next row). Integers: a 3x3 Sobel difference of the distances, a neighbour that cannot be entered (outside, wall, unreachable, or a diagonal past a wall's corner) counting as the cell's own distance; a component toward a straight neighbour that cannot be entered is dropped (slide, do not walk into it); the answer stands only if the first cell a walk from the cell's middle enters is enterable and strictly closer, else it is the eight-way `FlowAt` direction. Only the last step is floating point: `(gx, gy)` divided by `sqrt(gx*gx + gy*gy)` in `double`. So walking the direction from any reachable cell's middle always moves to a closer cell, and no component points into a wall.
4. `core/FlowFieldCache.{hpp,cpp}`: a value the game owns.
   - `Request(map, goals, agentClass, tick)` returns `{field, current}`: the newest complete field for (goals, agentClass), possibly built against older costs (`current` false), or none yet; and it queues a build when the field is missing or stale. Goals are sorted by (y, x) and deduplicated, so their order is not a different key. `agentClass` is an opaque number for HS4 (a class passes its own cost map).
   - A queued build that has not started takes the newest costs; one that has started **finishes on the costs it began with** (a map that changes every tick cannot starve it) and the next `Request` queues another. A map changed back before the build finishes cancels it. A map of another size drops the old fields.
   - `Step(maxExpansions)` spends at most that many settled cells, the started build first, then by (tick queued, key): the order of `Request` calls within one tick does not matter. The budget is a number the game sets; no clock.
   - Eviction: a soft cap (`Config::capacity`, default 16). Inserting a new key when full evicts the least recently requested entry, ties by key, never one requested in the current tick (the cache grows past the cap rather than thrash).
   - `Find` reads without touching anything (for drawing). `Hash()` folds every entry's key, last tick, the complete field's digest, and a pending build's digest and progress; never a distance, which is a function of the frozen costs and the goals.
5. `NavGrid` is a wrapper: its costs are a `NavCostMap` (`CostMap()` hands it to a cache, so `StampColliders` writes feed both), `Build` runs a `FlowSearch` to completion. `FlowAt`, `FieldIsCurrent` (any write still clears it), `Hash` (byte for byte), `FindPath` and `Smooth` behave as before.
6. `NavBounds::Direction(vec2)`: a cell-axis direction as a world vector (`XZ`: (x, 0, y); `XY`: (x, -y, 0), row 0 at the top).
7. `NavSystem::PublishCostMap` and `PublishFlowFields` beside `Publish`; `RegisterContributor(name)` folds whatever is published under that name (a grid, a map, a cache). A grid alone folds exactly what it did, so no existing hash moves.
8. `tools/bench/flowfield_bench.cpp`: full builds at 256, 512 and 1,024, a budgeted build, direction and request timings, a checksum (printed, not pinned).

**Determinism.** Integers throughout the search and the gradient; `+ - * / sqrt` only for the unit vector, with contraction off as `SupersonicCore` compiles. No unordered containers, no `std::sort` on a partial order, no libm transcendental, no clock, no thread. Results are a function of the request history: the build order within a tick is fixed by (tick, key), eviction by (tick, key).

**API, ABI and data format.** New headers. `NavGrid::Cell` becomes an alias of `NavCell` (source compatible). No script ABI change, no component, no file format, nothing in a scene.

**UPGRADING.md draft.** `Level: Build` (new source files). Additive: the three new classes, `NavGrid::CostMap`, `NavBounds::Direction`, two publish calls. `NavGrid` keeps its API and every value; its search is a radix heap now (faster on the larger grids, nothing observable moves). Affects: neither live game names navigation. To do: nothing. Verified: not run against the games.

**Steps** (each test seen to fail before its code; a characterisation pin of `NavGrid::Hash` and of one field is taken from the code before the refactor)
1. This card.
2. `test_flowfield` (registered; counts, README table and badge): `NavCostMap` cases; then the class, and `NavGrid` stores its costs in it.
3. `FlowSearch` and `FlowField`: a Bellman-Ford oracle written from the definition, budget equivalence, incomplete fields; then the code, and `NavGrid::Build` uses the search.
4. `FlowDirection` and `NavBounds::Direction`: hand numbers and the walk property, then code.
5. `FlowFieldCache`: request, staleness, progress, eviction, order within a tick, hash; then code.
6. The publish calls and the contributor: cases through a registry, then code.
7. Bench, ARCHITECTURE, UPGRADING, queue rows, tracker, "As built"; mutants of the new code against the suites.

**Tests and controls.** `tests/test_flowfield.cpp`, one suite. `test_nav` unchanged.
- **Distance oracle:** relaxation of every edge until nothing changes (no queue, no order), on seeded grids with walls and mud, against `FlowField` and `NavGrid`. *Control:* an oracle that ignores the corner rule, and a field with one distance changed, are rejected.
- **Budget equivalence:** one big step, many small ones, one cell at a time: identical distances and counts, complete after `ceil(reached / budget)` steps. *Control:* one step short is incomplete and reads unreachable everywhere.
- **Direction:** unit length; no component into a cell that cannot be entered; the first cell entered is strictly closer; walks from every reachable cell reach a goal; hand numbers (open ground, goal ten across and three down: (80, 32) normalised). *Control:* the raw gradient without the safety rules breaks the property on a walled grid.
- **Cache:** every rule of point 4 by a case; equal histories give equal hashes. *Control:* a different budget gives a different hash mid-build.
- **Pins:** a hash of the distances of seeded fields (also equal to the oracle's in the same run) and of the direction bits. *Control:* one wall moved changes them.

**Open questions for the owner** (the default taken is in brackets)
- Cost type: `uint8` with a ceiling of 255, or `uint16` with a capped window? [`uint16`, no ceiling: a radix heap needs no window.]
- Is the 10/14 diagonal good enough for the look of paths? [Kept. The direction glides at the angle of the local gradient, which on open ground is one of the octile sector angles (21.8 degrees for "mostly east"), not the straight line to the goal; a line-of-sight-to-goal shortcut would be HS5's or a later row's.]
- Map sizes above 1,048,576 cells? [Cap unchanged; hierarchical search is not in this row.]
- `NavGrid` kept or removed? [Kept as a wrapper: the owner's RTS may use it.]
- A map that changes under a half-built field: finish on the old costs or restart? [Finish: progress is monotonic, and HS4's movement step refuses a blocked cell.]

**Not in this row.** HS4's size classes, stamping and placement; incremental field repair; a script ABI block; building independent fields on worker threads; a line-of-sight flag per cell.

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

## As built (25 December 2026, branch `cloud/bk-strategy`)

- `core/NavCostMap.{hpp,cpp}`, `core/FlowField.{hpp,cpp}` (with `FlowSearch`), `core/FlowFieldCache.{hpp,cpp}`, `core/NavNeighbours.hpp` (the neighbour table the field search, the flow step and `FindPath` share), `NavGrid` on top of them, `NavBounds::Direction`, `NavSystem::PublishCostMap` and `PublishFlowFields`, `tests/test_flowfield.cpp` (the 109th suite; 6,804 checks as first built, 6,821 after the review pass), `tools/bench/flowfield_bench.cpp`. Nothing in the engine calls the new classes.
- Commits: `14e2867` the card; `7c85a23` `NavCostMap`, `NavGrid` storing its costs in one (suite registered, counts); `3065bd0` `FlowSearch`, `FlowField`, `NavGrid::Build` on the search; `6b295ff` `FlowDirection`, `NavBounds::Direction`; `84e6773` `FlowFieldCache`; `11a6f42` publishing into the state hash; `775e904` the bench and ARCHITECTURE 12b; and the closing commit (this section, the queue, the tracker, the started-first and tie cases).

**Where it differs from the design above**
- Eviction happens at the start of `Step`, not when a new key is inserted: inserting evicted a key that was requested later in the same tick, so the result depended on the order of the requests. After `Request` calls and before `Step` the cache can hold more than the cap.
- `Request` is `(map, goals, tick, agentClass = 0)`, the tick before the class so that the class can default.
- The cache's `Hash` also folds the latest tick seen, which eviction reads.
- `NavSystem` has two new publish calls and not overloads of `Publish`, so that `Publish(registry, name, nullptr)` stays unambiguous.
- `NavGrid::FlowAt` and `FlowField::FlowAt` are one function, `FlowStepAt`.

**Found while building.** A goal drawn onto a wall makes a field of nothing, and a cache case that stepped three cells found nothing to settle: the cache cases open their goal cells. A started build being first in the queue could not be observed until a case asked, in one tick, for a key that sorts before it. A tie between two evictable keys cannot be observed at a cap of one, since both go; the case uses a cap of two.

**Measured** (the cloud box, GCC 13.3 Release, another build running; `flowfield_bench --rounds 5`, medians)

| map | one step | `NavGrid::Build` | 2,000 cells a step | every direction |
|---|---|---|---|---|
| 256 open / rough | 2.4 / 4.3 ms | 4.0 / 3.8 ms | 33 / 27 steps, under 1.3 ms each | 3.1 / 2.7 ms |
| 512 open / rough | 9.8 / 22 ms | 9.8 / 18 ms | 132 / 105 steps, under 0.5 ms each | 7.4 / 12 ms |
| 1,024 open / rough | 59 / 80 ms | 42 / 73 ms | 525 / 419 steps, under 0.7 ms each | 24 / 59 ms |

The checksum of distances and directions is `18d98650b7480247` under GCC 13.3 and Clang 18.1.3 (`bb5d2fd90ac0d468` before the review pass changed the directions). The row's 512 by 512 is met by either a budget or a few ticks' patience; 1,024 by 1,024 wants a budget.

**Not built.** HS4 (size classes, dynamic obstacles, terrain, placement), incremental field repair, a script ABI block, threaded building, a line-of-sight shortcut to the goal, `agentClass` beyond an opaque number.

**Verification (cloud).** Every case was run against a stub or the code before it and seen to fail first. The oracles are held by their controls: a relaxation that cuts corners, one cell of budget more, a gradient without its two rules (which breaks the property in 1,141 of 2,691 reachable cells), and a changed cell. `NavGrid`'s distances, flow steps and hashes are held to values read from the code before the change. 22 planted defects in the new code: every one fails `test_flowfield` (two, a corner rule and a wall seeded as a goal, fail `test_nav` too). GCC 13.3 Release with `SUPERSONIC_WERROR`, every target, and `test_flowfield` under AddressSanitizer and UndefinedBehaviorSanitizer (without its registry case) with no finding; Clang 18.1.3 compiles the new sources, the suite and the bench with `-Werror` and agrees on the checksum; `tools/check.sh docs` passes. `test_nav`, `test_determinism`, `test_replay`, `test_netproof` and `test_activation` pass with no pinned value moved. The full gate runs at integration.

**Local.** BK.HS3.01 (MSVC build and suites) and BK.HS3.02 (the bench on both laptops), [local testing queue](../../2026-12-05-local-testing-queue.md). Owner decisions are in its Section 5.

## Review pass (25 December 2026)

A reviewer reported three findings on the field and the cache, the first two of them one defect in the direction. Each was reproduced before it was fixed, and each has a case in `test_flowfield` that was seen to fail on the code before it.

- **A unit that took the direction of the cell it stood in could be held forever, or carried into a wall.** The guarantee of design point 3 was judged from a cell's middle only: two edge-sharing cells could point into their common edge with tangential parts that cancel, and a unit off the middle could leave past a wall's corner or through the diagonal cell of a direction whose two components were both open. A direction now stands only if every cell a unit could cross into by it, from anywhere in the cell, can be entered and is closer (the side cells and, when both components are non-zero, the diagonal one), else it is the eight-way step. A diagonal-only step (no straight neighbour is closer, which only mud makes) is safe only because the two cells beside it point below its distance, so a cell that would point into one of them past that is refused too. The case walks 810 random fields, every reachable cell, and holds that no walk from anywhere in a cell ends in a wall or a loop. **The price is gliding:** on a map with 20% walls the share of cells whose direction is not one of the eight ways fell from 54% to 41% (47% to 27% with mud as well); open ground is unchanged. A direction costs about twice what it did, still tens of nanoseconds. The owner may prefer the old glide with the trap (the decision row in the queue's Section 5).
- **`Request` began every build that had not started,** a `FlowField::Begin` (one walk of the map) each, on every changed map: with 16 goal sets and one cell changed a tick, 0.81 ms a tick at 512 by 512 and 3.8 ms at 1,024 by 1,024, outside the `Step` budget. A waiting build now holds the costs it will take and is begun by the `Step` that comes to it (0.04 and 0.14 ms). `Begun()` counts searches begun. The answers, `Pending()` and `Hash()` were compared with the old cache's over 3,000 ticks of random requests, map changes, resizes, evictions and clears: equal.

The bench checksum (distances and directions) is `18d98650b7480247`; it was `bb5d2fd90ac0d468` before the first fix, and the directions are the whole difference. `test_nav`, `test_determinism`, `test_replay`, `test_netproof` and `test_activation` are as they were.


# HS6: local avoidance, the crowd store, and a parallel solve that gives the same bits

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all detail files](../README.md). Status: [plan tracker](../../2026-11-27-plan-tracker.md). The row is `#### HS6:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. **Re-open every file the card cites: line numbers move.**

**Backlog (unplaced) | lane: cloud | 4-8 person-weeks (guess) | depends on: HS1, HS5, X2, S28 | UPGRADING entry: additive**

Units moved by HS5 walk through each other. This card adds reciprocal local avoidance written from the paper (van den Berg, Guy, Lin and Manocha, "Reciprocal n-body Collision Avoidance", ORCA; no third-party code), a structure-of-arrays store it works in, and a solve split over the job system that gives the same bits at every thread count.

## Built today (checked against the code at `8b37b7a`)

- HS5: `NavAgentSystem::Update` (`src/core/NavAgentSystem.cpp:581-609`) gathers units in stable-id order (`gatherUnits`, `:184`), works out one `Step` per unit from the start of the tick (`stepUnit`, `:475`: orders into a wanted velocity `wantFor`, the stuck rule `watchProgress`, then heading, acceleration, the walls and the ground) and applies them afterwards. `NavAgentWorld` (`src/core/NavAgentSystem.hpp:67`) is what the game owns: bounds, grid, class maps, flow fields. There is no avoidance.
- HS1: `SpatialGrid` (`src/core/SpatialGrid.hpp`): `Build`, then `NearestN` by (squared distance, id, handle); queries are `const` and may run on several threads over one built grid. `SpatialKey` (`src/core/SpatialIndex.cpp:29`) is the stable id, or past every id for an entity without one: `EntityIds::Before`'s order.
- The pool: `JobSystem::Dispatch(count, groupSize, task)` (`src/core/JobSystem.cpp`), inline when no pool runs, returns a `JobHandle` whose `Wait` runs only its own groups. The app starts a pool; a headless run has none.
- Walls of a class: `NavClearance::Map(base, radius)` (`src/core/NavClearance.hpp`); it caches and is not thread-safe, so maps are fetched before the parallel part. `NavCostMap::Blocked` is a `const` read.
- Floating point contraction is off (`CMakeLists.txt:528-542`); `+ - * / sqrt` are exact.
- The state hash covers a unit's running state (`src/core/StateHash.cpp`, `NavAgent` fields).

## Design

1. **`core/CrowdAvoidance.hpp/.cpp`**, two layers.
   - `Orca`, pure functions on planar `glm::vec2`: `PairLine` (the half-plane one unit must stay in because of one other), `WallLines` (half-planes from the blocked cells of a map near a point), and `Solve` (the velocity nearest the preferred one inside every half-plane and the speed disc; when there is none, the one that enters the forbidden sides least, wall lines staying hard).
   - `CrowdStore`, the structure-of-arrays store: per unit an ordering key, position, velocity, preferred velocity, radius, top speed and wall map; `Solve(bounds, dt)` writes a second array of velocities. It files the units by cell each call, derived from the positions. (Review fix: the first build used `SpatialGrid`, whose cells are a dense array over the units' bounding box and so were doubled until it fitted; one unit parked far off made every search walk every unit. The store now keeps a list sorted by cell, in which only occupied cells cost anything, and takes neighbours by the same rule, bit for bit.)
2. **The half-plane of a pair**, from the paper: relative position `p`, relative velocity `v`, combined radius `r`, horizon `tau`. Apart: the velocity obstacle is the cone of the disc `(p, r)` cut off by the disc `(p/tau, r/tau)`; `u` is the smallest change of `v` to its boundary (the cut-off arc or one leg), `n` the outward normal there. Already overlapping: the disc `(p/dt, r/dt)`. The line is through `velocity + share * u` with normal `n`; `share` is 1/2, or 1 when the other will not give way (top speed 0, or it skips). Degenerate cases (same spot and same velocity) take one of eight integer directions picked from the two keys, the lower key going one way and the higher the other.
3. **The solve** is the incremental two-dimensional linear program (lines added in order; a violated one is solved on its own line against the ones before it and the disc), and, when a line cannot be satisfied, the three-dimensional one that minimises the largest penetration. `+ - * / sqrt` only.
4. **Symmetric head-on** would deadlock (both only brake). When a unit's preferred velocity is forbidden by some neighbour, it is turned by `sideBias` (0.01) to the unit's right before the solve: the same handedness for everyone, so two units facing each other pass. A unit nobody is in the way of keeps its preferred velocity to the bit.
5. **Walls** (a class map): for each blocked cell within reach (top speed times `wallHorizon`, at most four cells) whose nearest point is not already covered by a blocked neighbour toward the unit, the half-plane `v . n >= -distance / wallHorizon`. It keeps the unit's middle out of the cell for `wallHorizon`, the rule HS5 moves by (the size class, not the radius, keeps a unit off walls). A unit standing in a wall or off the grid gets none. Outside the grid counts as wall.
6. **Neighbours**: the `maxNeighbours` (10) nearest whose edges are within `neighbourDistance` (5 m), by (squared distance, key).
7. **Idle skip**: a unit with no velocity and no preferred velocity, whose neighbours have none either and none of which it overlaps, is not solved; its neighbours then take the whole correction. It reads only the snapshot.
8. **Parallel**: two passes (neighbours and skip flags; then lines and solve), each `JobSystem::Dispatch` with a fixed group of 64, every unit writing only its own slot, scratch per group. Inline and pooled runs run the same code, so they are bit-equal by construction and the test holds it.
9. **In HS5**: `NavAgentWorld::crowd` (a `CrowdStore*` the game owns, null by default). `Update` works out every unit's wanted velocity first, hands all of them to the store, solves once, then integrates each with the velocity it got. The row's order holds: goal to desired velocity, avoidance modifies it, then acceleration and turn limits. A unit that wanted no velocity and is given one steps aside without turning (no heading or yaw write). With a null crowd the code path and every bit are HS5's: its pinned traces must not move.
10. **State**: the store holds nothing between ticks that is not derived from the components, so nothing new is hashed or saved and a checkpoint or replay needs nothing.
11. **Bench**: `tools/bench/crowd_bench`: 2,000 and 5,000 units, two armies crossing and a crowd converging, inline and on the pool; microseconds per unit per tick and a printed checksum. Never gated.

## Steps

1. This card (commit alone).
2. `Orca::PairLine` and `Orca::Solve` with their oracles (`tests/test_crowd.cpp`, a new suite).
3. `Orca::WallLines` with its property oracle.
4. `CrowdStore`: neighbours, skip rule, parallel solve, the soak.
5. HS5 integration, the behaviour cases, the pinned 500-unit scenario at pool sizes 0, 1 and 4, the replay.
6. `crowd_bench`.
7. Mutants, ThreadSanitizer on the new suite, docs, UPGRADING, queue rows, tracker, As built.

## Tests and controls

- Pair line: hand cases (head-on, a leg, the cut-off arc, overlapping, same spot, zero radius). A reference that computes the closest point of the velocity obstacle's boundary from its angles (libm, in the test only) agrees on thousands of random pairs. **Control**: a share of 1 where 1/2 is meant disagrees.
- The paper's theorem: two units that pick any velocities inside their half-planes do not collide within `tau`. **Control**: with a quarter share each, some do.
- Solve: a reference that enumerates every candidate vertex agrees on random line sets; infeasible sets are compared with a grid search for the least largest penetration. **Control**: the reference given one line less disagrees.
- Walls: a velocity the solve returns never takes a unit's middle into a blocked cell within the horizon, on random maps. **Control**: without the wall lines it does.
- Store: neighbours equal a brute force over all units; the order units are added in does not matter; the skip rule; results equal the same solve done by hand with the brute force's neighbours. **Control**: a brute force with one neighbour fewer differs.
- Soak: 100,000 ticks of 16 random units in a walled field, twice, equal; velocities finite, never faster than the top speed, never deeper than a rounding into a wall. **Control**: one changed input is seen.
- Behaviour: two units swapping places pass without overlapping more than a tenth of their size; a crowd of 60 to one point ends with much less overlap than without; an idle unit steps aside without turning; two units on one spot separate; a narrow gap still gets units through. **Control**: each without the crowd overlaps.
- Pool sizes: 500 units, 600 ticks, `StateHash::Compute` at pool sizes 0, 1 and 4 is one pinned number. **Control**: one unit's speed changed moves it.
- Replay: a recording of a crowd run made with no pool replays with one. **Control**: a faster crowd diverges.

## Owner decisions (recorded in the local testing queue, section 5)

- Float positions with the existing guards, and bit-equality across thread counts is required (no Fast mode).
- k = 10 neighbours within 5 m, a time horizon of 1.5 s, a wall horizon of 0.5 s, side bias 0.01 to the right.
- A unit that makes way does not turn; an arrived unit that is pushed stays where it was pushed.
- No per-unit opt-out of avoidance, and units HS5 does not move are not avoided.
- Walls keep the unit's middle out (HS5's rule), not its radius.

## Not built

Formations (HS7), the order layer (HS10), avoidance of obstacles that are not nav cells, priorities between units, a per-unit opt-out, a GPU or SIMD path, a script ABI block.

## As built

Built on `cloud/bk-crowds` from `ae6bbcd` (on top of HS5), 25 December 2026, GCC 13.3, Linux x64, Release with `-DSUPERSONIC_WERROR=ON`.

### Commits

| Commit | What |
|---|---|
| `b11ebbb` | This card. |
| `31afa87` | `Orca::PairLine` and `Orca::Solve`, and `test_crowd` (new suite). |
| `7e09597` | `Orca::WallLines`. |
| `7a0bef7` | `CrowdStore`: neighbours, the skip rule, the parallel solve, the soak. |
| `5c50dd3` | `NavAgentSystem` with `NavAgentWorld::crowd`. |
| `51c8beb` | The pinned 500-unit run at three pool sizes, and a replay across them. |
| `f0eefc1` | `crowd_bench`. |
| closing | ARCHITECTURE 12e, the local testing queue, the tracker, `test_crowd` in the ThreadSanitizer list, this section. |

### What stands

`Orca::PairLine`, `Orca::Solve`, `Orca::WallLines`, `CrowdStore` with `CrowdSettings`, and `NavAgentWorld::crowd`. A game keeps the store and points at it; nothing in the engine does, so no tick step, component, codec, hash term or script ABI block is new, and no recording of an existing game moves.

### Where it differs from the design

- The bias that lets two facing units pass turns the wanted velocity the same way for everyone (`(y, -x)`); it is not necessarily "to the unit's right" on an XZ ground.
- A wall half-plane leaves a skin of a hundredth of a cell. The soak found it: without it a unit reaching an edge was rounded just inside the cell, given no lines, and wandered in (52 of 1.6 million unit-ticks).
- A unit that stands still and has nothing to do is not pushed by one that has room to go round it (the paper's reciprocity: the mover takes the avoidance early). It is pushed when the mover cannot stop or pass.
- The pinned run shows HS5's stuck rule in a jam: at the end of its 600 ticks, 190 of the 333 units with the default patience (1.5 s) had given up (167 units are exempt so that the jam keeps moving). See the owner decision.
- The store files the units by cell anew each solve from the positions; it shares no grid with the game.
- **Chokepoints jam (review).** Reciprocal avoidance gives neither side priority, so two streams meeting in a gap too narrow for two units to pass lock up and untangle slowly. With 12 units each way through a gap one cell wide, 10 of 24 are across and 14 have given up with the default `stuckSeconds`; with `stuckSeconds` 0 all 24 get across, within about 200 s (without the crowd, where units overlap, within 60 s). One stream alone goes through (12 of 12, one gives up). `test_crowd` holds that two streams clear in the end; priorities or yielding are an owner decision.
- **Turn and acceleration limits come after the solve (review).** ORCA assumes a unit takes its new velocity at once, so a unit that cannot (a low `maxAcceleration` or `maxTurnRate`) overlaps more: two groups of 20 crossing came within 0.93 of their radii's sum at the default limits and 0.66 with `maxAcceleration` 4, and deeper in harsher cases. Constraining the solve to what a unit can reach is not done.

### Seen to fail first, and controls

Each group of tests was run before its code and failed: the pair line and solve (18 of 36 checks), the walls (the property: 6,576 of 12,076 moves entered a wall), the store (11 failures against the stubs), the movement system (6 behaviour checks before the integration). The oracles have controls: a quarter share collides, a reference one line short disagrees, without the wall lines a unit walks into walls, a neighbour brute force one short is told apart, a changed input moves the soak and the pool comparison, no crowd overlaps, no side bias deadlocks, a faster unit moves the pin and diverges the replay.

Thirteen planted defects, each caught by `test_crowd` (two of them by aborting on an empty list): the share of a unit that gives no way, the skip rule, the skip ignoring overlap, one neighbour fewer, no side bias, the leg side, the cut-off condition, the overlap resolved over the horizon, the fallback dropping the wall lines, the wall skip without the neighbour check, a pushed idle unit turning, the crowd without walls, a flipped row direction on XY.

### Cost

`crowd_bench`, 90 ticks, on the shared 4-core build box with a load average near 8 (so no more than an order of magnitude): the store about 1.2 microseconds a unit at 2,000 and 5,000 units, `NavAgentSystem::Update` with a crowd about 1.7. The design target was 2. The pooled column was no faster there, every core being busy.

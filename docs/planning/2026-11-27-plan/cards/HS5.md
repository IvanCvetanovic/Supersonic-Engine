# HS5: agent movement and steering primitives

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all detail files](../README.md). Status: [plan tracker](../../2026-11-27-plan-tracker.md). The row is `#### HS5:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. **Re-open every file the card cites: line numbers move.**

**Backlog (unplaced) | lane: cloud | 3-5.5 person-weeks (guess) | depends on: HS1, HS3, HS4, S24, S8, X2, S17 | UPGRADING entry: additive**

Nothing in the engine moves an agent: the navigation classes answer where the walls are and which way to go, and a game has to turn that into motion itself. This card adds the motion: a component, a system a game calls from its layer on the fixed tick, and pure steering functions a shooter's AI can use without the crowd. Units are plain entities with a transform. They have no collider and no rigid body, so the solver never sees them.

## Built today (checked against the code at `ad2d9ff`)

- Walls: `NavGrid` and its `NavCostMap` (`src/core/NavGrid.hpp`, `src/core/NavCostMap.hpp`); `NavSystem::StampColliders` (`src/core/NavSystem.hpp:160`); `NavGrid::LineOfSight` (`src/core/NavGrid.hpp:280`).
- A route: `NavSystem::FindRoute` (`src/core/NavSystem.hpp:251`), smoothed waypoints in world positions.
- A field for many units: `FlowFieldCache::Request` and `Step` (`src/core/FlowFieldCache.hpp`), `FlowField::FlowDirection` and `DistanceAt` (`src/core/FlowField.hpp:103`), `NavBounds::Direction` (`src/core/NavGrid.hpp`).
- Sizes: `NavClearance::Map(base, radiusCells)` and `NavNearestFree` (`src/core/NavClearance.hpp`).
- Terrain: `Heightfield::HeightAt` (`src/core/Heightfield.hpp:75`), placed as `NavSystem::StampHeightfield` places it (`src/core/NavSystem.cpp:496`).
- Order and randomness: `EntityIds::Before` (`src/core/EntityIds.hpp:125`), `RandomService::Stream` and `EntitySalt` (`src/core/RandomService.hpp`).
- A component with running state, hashed and checkpointed, the pattern to follow: `ProjectileSystem` (`src/core/ProjectileSystem.hpp`), its sort by id (`src/core/ProjectileSystem.cpp:376-379`), its `StateHash` fold, its checkpoint block and storage row (`src/core/RuntimeState.cpp`), its codec and inspector section; a new component header goes on the list in `tests/test_assetwatcher.cpp`.
- A game runs its own simulation from a layer's `OnFixedUpdate` (the `layers` step of the tick, ARCHITECTURE.md 8f).
- There is no `NavAgent`, no steering and no `MoveTo` anywhere in `src`.

## Design

1. **One component, `NavAgentComponent`** (`core/NavAgentSystem.hpp`): authored fields (radius, maxSpeed, maxAcceleration, maxTurnRate in radians per second, arriveRadius, stuckSeconds, sizeClass, faceHeading, followGround, groupArrival) and a nested `State` that the tick writes (velocity, heading, goal kind, status, goal point, path and cursor, the stuck window, repath count), as `CharacterControllerComponent` does. It is an engine component with a hand-written codec and inspector section and not `RegisterDescribedComponent`, which is for game components. Nothing exists unless a game or a scene adds it, so no existing scene, hash or checkpoint changes.
2. **Planar.** A unit moves in the plane of the grid it is given (`NavBounds::Plane`). Rotation is yaw only: `rotation.y` with +Z forward on XZ, `rotation.z` with +X forward on XY.
3. **Movement model.** The heading (a unit vector) turns toward the desired direction by at most `maxTurnRate * dt` (0 is instant). The speed asked for is scaled by the cosine of the angle left between them, so a unit turns before it drives off. The velocity moves toward heading times that speed by at most `maxAcceleration * dt`.
4. **Walls.** A unit's middle never enters a blocked cell of its class's map (nor the outside of the grid), and never squeezes diagonally between two walls. The move is cut into substeps under half a cell; a refused substep keeps whichever single axis is free (the slide). A unit that already stands in a wall (a building placed on it) may move out, and only out: toward the grid's nearest open cell, not across. A unit in its class's margin walks to the nearest cell open to its class (within 16 cells) and never through a wall of the grid. (Review fix: the first build let any unit in a blocked class cell move anywhere, so a large unit beside a wall walked through it, and off the grid.)
5. **Goals.** `MoveTo` (direct seek and arrive), `FollowPath` (a list of waypoints, `FindRoute`'s), `FlowTo` (a field from the game's `FlowFieldCache`: one request per goal cell and class per tick, and the game calls `Step`), `Stop`. A flow goal inside a wall goes to the nearest open cell. A unit waits while its field is not complete and gives up when a current field says it cannot reach the goal.
6. **Arrival.** Within `arriveRadius + 1.2 * radius * sqrt(k)` of the goal, `k` being the units already arrived at the same goal point at the start of the tick, so a crowd settles into a disc instead of jostling for one point (`groupArrival` turns the growth off).
7. **Stuck.** In windows of `round(stuckSeconds / dt)` ticks: stuck when the unit neither moved nor shortened its remaining way by more than `min(0.25 * maxSpeed * stuckSeconds, max(radius, 0.1))`. A path unit of class 0 with a grid repaths (at most twice); any other gives up (`Stuck`). (Review fix: a unit that turns or speeds up slowly has the window lengthened by a half turn's and a reversal's time, since turning on the spot or starting from rest was read as being stuck, and a unit whose turning circle is wider than its arrival tolerates slows to turn onto its aim instead of circling it. Both are off at the default limits.)
8. **Order.** Units are gathered and sorted by stable id, every one reads the start-of-tick state, and the new states are applied afterwards, so no unit sees another's move of the same tick.
9. **Ground.** With `followGround`, y is the highest upright heightfield terrain under the unit (XZ only); where there is none, y is left.
10. **Not moved:** an inactive unit, one with a parent, one with a dynamic rigid body (the inspector says so).
11. **State.** The running state is in `StateHash::Compute` for an entity that has the component, and in the runtime checkpoint as an optional `NavAgents` block. A scene, an undo or a Stop makes it new. (Review fix: a restored run continues bit for bit for `MoveTo`, `FollowPath` and a crowd, but the flow field cache is the game's and is not saved, so for `FlowTo` the game must, after a restore, clear the cache and build its fields (`Request`, then `Step` until complete) before the first tick, or the units wait for the field and part from the uninterrupted run.)
12. **Ticks.** Every rule is written in seconds and converted to ticks, so 20 Hz (the design rate) and 60 Hz give the same behaviour.
13. **Steering** (`core/Steering.hpp`): pure functions on planar `glm::vec2`: `Seek`, `Arrive` (braking distance), `Flee`, `Pursue`, `Wander` (a random walk of the heading, from a stream the caller passes, which by the helper `NavAgentSystem::WanderStream` is keyed by the unit's stable id) and `Separate` (with an id-derived push for two units on one spot). The system does no separation: that is HS6's avoidance.

## Steps

1. This card (commit alone).
2. Steering functions and their tests (`tests/test_navagent.cpp`, a new suite).
3. The component: codec, state hash, checkpoint, header lint, storage row.
4. The system: orders, acceleration and turning, walls and the slide, ground.
5. Goals: paths and flow fields, arrival, stuck and repath.
6. The inspector section and Add Component.
7. The replay case, the soak and the 20 against 60 Hz run; docs, UPGRADING, queue rows, tracker, As built.

## Tests and controls

- Steering: hand-computed values of each function. **Control**: each has a second input whose answer differs (a flee is the negation of a seek, an arrive far away is the full speed and near is not).
- Movement: acceleration and turn limits to the tick (the speed after n ticks, the heading after n ticks). **Control**: the limit removed changes the value.
- Walls: a unit around a wall on a path, along it by sliding, never in a blocked cell at any tick, not between two walls at a corner, a fast unit not through a one-cell wall. **Control**: the same run with no map walks straight through; the check of "never blocked" fails on a map that is edited to block its route.
- Arrival: 200 units to one point all arrive, inside the disc the rule gives, and stop. **Control**: with `groupArrival` off they all finish at the point itself.
- Stuck: a unit walled off gives up after the window, a path unit repaths round a building dropped on its route. **Control**: with the stuck rule off it pushes for ever.
- State: each field of the running state moves the hash; a world without the component hashes as before; a checkpoint taken mid-run continues bit for bit (for `FlowTo`, once the game has rebuilt the fields: see design 11); the codec round-trips the authored fields and not the state.
- Replay: a recording of a run through `RunHeadless` with a layer that orders units replays; **control**: a replay whose layer moves them faster diverges.
- Soak: 20,000 ticks of units with changing orders, twice, hash for hash equal. **Control**: one changed order in the second run is seen.
- 20 Hz against 60 Hz: the same orders end at the same places within a tolerance and in the same seconds within a tick or two.
- Pinned traces: the fold of the positions of the wall, crowd and stuck runs, measured on GCC 13.3 (and Clang 18); **control**: one changed input moves it.

## Owner decisions (recorded in the local testing queue, section 5)

- Yaw only, no flyers or naval units, design tick 20 Hz (the row's open questions, taken as the defaults).
- One component with its running state inside, not two.
- The system does no separation between units; `Separate` is a pure function for a game's own AI, and HS6 adds avoidance.
- A stuck unit gives up (a path unit of class 0 repaths twice first).
- The group disc grows by 1.2 radii per square root of the arrived count.
- Cell cost steers a route and does not slow a unit.
- A gameplay save keeps no orders; a runtime checkpoint keeps everything.

## Not built

Local avoidance (HS6), formations (HS7), the order and command layer (HS10), a script ABI block, speed by terrain cost, flyers and naval units, a slope limit at movement time (the nav stamp blocks steep ground).

## As built

Built on `cloud/bk-crowds` from `ae6bbcd`, 25 December 2026, GCC 13.3, Linux x64, Release with `-DSUPERSONIC_WERROR=ON`.

### Commits

| Commit | What |
|---|---|
| `ad2d9ff` | Before the card: an integration gap. `StampColliders` read no triangle-mesh collider, so a level whose walls were one mesh left the grid open. Its own UPGRADING entry. |
| `d9fe7d1` | This card. |
| `470a835` | `core/Steering.hpp`: the pure functions, and `test_navagent` (new suite). |
| `0cd1c69` | `NavAgentComponent`: codec, state hash (domain `NAVAGENT`), runtime checkpoint block `NavAgents`, storage row, header lint list. |
| `f15e4cb` | `NavAgentSystem`: orders, acceleration, turning, walls, size classes, ground. |
| `1ac73ef` | Paths, flow fields, arriving in a crowd, stuck and re-route. |
| `c97d971` | The inspector section and Add Component. |
| `c5236ab` | Pinned traces, a long run twice, 20 against 60 Hz, a replay. |
| closing | A resumed checkpoint run, docs, queue rows, tracker, this section. |

### What stands

`NavAgentComponent` and `NavAgentSystem::Update`, `MoveTo`, `FollowPath`, `FlowTo`, `Stop`, `GroundHeight`; `Steering::Limit`, `Seek`, `Arrive`, `Flee`, `Pursue`, `Wander`, `Separate`. A game calls `Update` from a layer; nothing in the engine does, so no tick step is new and no recording moves. No script ABI block was added.

### Where it differs from the design

- `Arrive` brakes as an acceleration-limited unit can (`sqrt((a dt / 2)^2 + 2 a d) - a dt / 2`), not the continuous `sqrt(2 a d)`, which overshot by about 0.1 m at 20 Hz.
- The group disc also requires a line of sight on the grid to the point, so a unit does not arrive on the far side of a wall from its crowd.
- A path waypoint is passed within `max(radius, maxSpeed * dt)` of it, or beyond it within a cell, at most two a tick, and (review fix) only once the next waypoint can be walked to from where the unit is, or within a tenth of a cell of the waypoint; before that it brakes onto it. Without the sight test a detour waypoint a cell away was skipped and the unit drove into the wall it was routed round.
- A field that does not reach is believed only once it is current; a stale one is waited for.
- A unit faster than 32 substeps can follow (14.4 cells a tick) goes only that far.
- A size class is clamped to 64.
- The `WanderStream` helper is `RandomService`'s `nav.wander` stream salted by the unit.

### Seen to fail first, and controls

Each group of tests was run before its code and failed (steering 23 of 48, component a crash then 107-108 checks with failures, movement 164 of 521, goals 33 of 1,014, the inspector 1). Planted defects in `NavAgentSystem.cpp`, each caught by `test_navagent`: the corner rule, the slide, the substeps, the wall check, the turn limit, the acceleration limit, group arrival, its line of sight, the stuck rule, the re-route, counting a wait as stuck, parented units moved, the lower terrain, size classes, the yaw axes, trigger ground, the passed-waypoint clause, the walk out of a wall, the goal inside a wall, believing a stale field. Two of them needed a new test to be caught (a waypoint already passed, a field built before a wall came down). One survives and is equivalent: removing the sort of units by stable id changes nothing observable, because every step reads the state as the tick began and `FlowFieldCache` orders same-tick requests by their key. The sort stays as a guard for a rule that would read another unit's new state.

The oracles have controls: a trace moves with 0.001 m/s more speed, the long run with one changed order, 20 against 60 Hz with a third of the ticks, the replay with faster units (it diverges at tick 60), the resumed run without the restore, the order test with one slower unit.

### Checks run at the tip

`test_navagent` 1,489 checks, 0 failures; with it `test_scenemanager`, `test_sceneload`, `test_assetwatcher`, `test_heightfield`, `test_heightmap`, `test_nav`, `test_flowfield`, `test_navmap`, `test_serialize`, `test_determinism`, `test_replay`, `test_componentfields`, `test_uinav`, `test_simdriver`, `test_savegame` (skipped by its own line: no comma-decimal locale here), `test_checkpoint`, `test_undo`, `test_prefabtree`, `test_activation`, `test_projectiles`, `test_statebreakdown`, `test_fixturescenes`: 23 of 23 passed. `bash tools/check.sh docs` passes. Clang 18.1.3 `-Wall -Wextra -Wpedantic -Werror` syntax check of the new code and suites is clean; its pinned traces were not run under Clang or MSVC. The full gate is run at integration.

After review (25 December 2026): fixed were a waypoint passed from the wrong side of its wall, a unit in its class's margin moving through real walls, slow turners and accelerators given up or circling, a turned mesh wall on a grid line blocking two columns, a braking idle unit losing the rotation the game gave it, and a soak whose size-class half could not fail. A restored `FlowTo` run now says it needs its flow fields rebuilt. `test_navagent` 2,180 checks, 0 failures; the stuck trace is now `7e09be76298f3177`. The way out of a margin is searched at most 16 cells each way. A mesh face on a grid line blocks the cells that line opens, so a solid mesh box with every face on a grid line blocks one column and one row more than it covers, on its high sides.

### Owner decisions

The list above, plus: yaw only; no flyers or naval units; designed for 20 Hz and checked at 60; the turn rate turns the heading a unit drives along; the arrival disc formula; the stuck rule; a unit may walk out of a wall put where it stands; orders are not in a gameplay save; units stand on the highest heightfield only; parented and dynamic-bodied units are skipped. Each is a row in Section 5 of the [local testing queue](../../2026-12-05-local-testing-queue.md).

### Left

Avoidance (HS6), formations (HS7), the order layer (HS10), a script ABI block, speed by terrain cost, slopes at movement time, ground on the XY plane. BK.HS5.01 and BK.HS5.02 are waiting in the local testing queue.

### Beside a path follower (found at the merge of the backlog lanes)

HS5 and HU8 were built on separate branches, and both write an entity's position: an entity with a `PathFollowerComponent` and a `NavAgentComponent` left its path by one step of the agent's order every tick, was put back and left it again, and nothing said so. The rule now: while the follower has a path (finished or still included, since it writes the position every tick), `NavAgentSystem::Update` leaves the unit alone, keeps its order and state, and warns once while an order waits; it is not in the crowd. The test `testAUnitAPathFollowerMovesIsLeftAlone` failed 8 checks before the change and `test_navagent` then had 2,202 checks, 0 failures, its three pinned traces unmoved. The alternatives are a row in Section 5 of the [local testing queue](../../2026-12-05-local-testing-queue.md).

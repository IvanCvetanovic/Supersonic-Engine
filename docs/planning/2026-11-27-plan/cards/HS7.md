# HS7: Formations

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md).
The row is `#### HS7:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 2-3.5 person-weeks (guess, the row's) | depends on: HS5, HS6, HS10 | UPGRADING entry: additive

## Built today (checked against the code at `b0e02bb`)

- **Agents (HS5).** `core/NavAgentSystem.hpp`: `NavAgentComponent` (radius, maxSpeed, maxAcceleration, arriveRadius, sizeClass, state with
  velocity, heading, goal, status, target, path, stuck window), `MoveTo`, `FollowPath`, `FlowTo`, `Stop`, `Update`. Every order goes through the
  private `order()`, which resets the stuck window, so a caller that repeats `MoveTo` every tick to a moving point never has a unit give up.
  The waypoint and straight-line walk test (`walkable`) is private to the .cpp. A unit with a path follower is left alone.
- **Crowd (HS6).** `core/CrowdAvoidance.hpp` through `NavAgentWorld::crowd`: nothing for this card to change.
- **Commands and orders (HS10).** `core/Commands.hpp`, `core/OrderSystem.hpp`: a game's command types (64 and up) go to `OrderHandlers`, one call
  per unit that is alive, owned and switched on. A queue leaves a unit alone whose agent was given another target. `OrderSystem::Clear` empties a queue.
- **Flow fields and paths.** `core/FlowFieldCache.hpp` (`Request` shared by goal and size class, `Step` once a tick), `FlowField::FlowDirection`
  (safe from anywhere in a cell for a step under a cell), `NavSystem::FindRoute`, `NavGrid::LineOfSight`, `NavClearance::Map`, `NavNearestFree`
  (the fixed spiral of HS4).
- **State outside components.** `StateHash::RegisterContributor` with a `RuntimeState::RegisterContributor` of the same name, or a Runtime save
  refuses (`core/RuntimeState.cpp`). Gameplay saves carry neither agents' running state nor anything of the game's.
- **Tick.** A system a game calls from `OnFixedUpdate` runs in the `layers` step; no tick step is added.

## Design

1. **A value the game owns.** `core/Formations.hpp`: `FormationStore` holds groups by a counter id (1 up, never reused), iterated in id order. The game
   calls `Update(registry, world, dt)` from `OnFixedUpdate`, BEFORE `NavAgentSystem::Update`, with the same `NavAgentWorld`. No component, no tick step.
2. **Members** are stable ids (`core/EntityIds.hpp`), kept ascending. A unit is in at most one group (`Form` takes it from its old one). A member
   whose entity is gone, switched off or without a `NavAgentComponent` is removed at the next `Update`; an empty group is erased. **The formation does
   not fight the game**: each member remembers what it was handed (goal kind and target); a member whose agent holds something else (another caller
   ordered or stopped it) leaves the group.
3. **Templates** (`formationSlots(template, count)`, pure): `Line`, `Column` and `Box` are ranks of files (files: all, one and the smallest F with
   F*F >= count, or `columns` when set), ranks `spacing` apart behind the front, a short last rank centred; `Wedge` is a filled triangle (rank r holds
   r + 1); `Circle` puts them evenly on a ring, clockwise from the front, neighbours `spacing` apart; `Custom` takes the game's offsets as written
   (and refuses fewer offsets than units). The engine's shapes are centred on their mean, so the leader is the middle of the group; Custom is not.
   Offsets are (right, forward) of the leader's heading; right is what a viewer above sees (from +Y on XZ, from +Z on XY).
4. **The leader** is a point with a heading. It is placed at the members' centroid facing as the lowest-id member does. With a goal it moves at
   `speedFraction` (0.85) of the slowest member's top speed (members that cannot move are not counted), braking to the goal at the least positive
   acceleration: down the flow field of the goal cell (size class the largest member's) when the world has one, straight when nothing stands between,
   else along a `FindRoute` path computed once, else straight (no grid). A goal in a blocked cell is the nearest open cell (the spiral); one the
   field or the search cannot reach makes the group `Stuck`. A new `Move` turns the heading to the way at once; after that it turns at `turnRate`.
5. **Slots** are assigned over the members in stable-id order. Up to `smallGroup` (24) units: each slot in template order takes the nearest unit not
   yet taken by (squared distance, id). Above: units and slots ordered by projection on the formation axis (front first, then left to right; a circle
   by angle), cut into the slots' ranks and paired, so no paths cross; ties by id and slot index. They are kept until the heading has turned more
   than `reassignAngle` (45 degrees) since they were made, or the group or its template changes.
6. **Following.** A slot in a blocked cell of the member's class map, or off the grid, moves to the middle of the nearest open cell. The member is
   sent to its slot plus a lead along the leader's way (`v*v/(2a) + v*dt/2`), so that at the slot it goes the leader's speed. When the walk there is
   clear it goes straight (`NavAgentSystem::Retarget`, new: the goal moves and the stuck window stays); else it follows a `FindRoute` path, searched
   again only when the slot has gone more than `repathCells` (2) from the path's end or the unit has given up.
7. **States.** `Holding` (no goal; members take their slots), `Moving`, `Arrived` (leader there and every member arrived or given up), `Stuck`,
   `Broken`. `Break` (a game's combat, on contact or when an attack-move acquires a target) stops the formation steering its members: their orders are
   then the game's, and no member leaves. `Reform` (or a new `Move`) takes them back, with the leader at their centroid. `Stop` holds where the leader
   is. `SetShape` reassigns. `Disband` forgets the group.
8. **State and saves.** `Encode`/`Decode` are the whole store (settings are not state). `FormationStore::Publish` and `RegisterContributor` register the
   hash contributor AND the runtime checkpoint partner under one name. Gameplay saves and scenes do not carry formations (as they do not carry agents'
   running state). A game that replaces a scene calls `Clear()`.
9. **Commands.** No built-in command type. A game maps its own type (64 and up) through `OrderHandlers`: the handler collects the units, and the game
   clears their order queues, forms the group and calls `Move` after `OrderSystem::Update` (the suite does exactly this).

## Steps

1. Suite `test_formations` (registered, README, counts) and the templates: pinned slot tables.
2. The store: groups, membership, assignment (both kinds), placement in the world.
3. Leader motion, following, walls, `Retarget` and `Walkable`.
4. Break, reform, release, commands.
5. `Encode`/`Decode`, hash and checkpoint registration, soak and determinism.
6. UPGRADING, ARCHITECTURE 12h, README, testing queue rows, tracker, As built.

## Tests and controls

- Slot tables for each shape against numbers worked out by hand; refused spacings and short custom lists. Control: the table comparison fails on a
  table with one slot moved.
- Assignment: nearest-first with id ties, large groups with no crossing, kept while straight and on a small turn, remade past the threshold. Controls
  by editing the code once each (greedy tie by entity handle; no reassign; reassign every tick) and seeing the named check fail.
- Motion: leader speed, turn limit, arrival at slots, the lag under it, blocked slots on the spiral, a gap in a wall with nobody in a wall.
- Break, reform, release, pruning; a command through `OrderSystem`.
- State: round trip, truncations refused, hash moves with the state, a Runtime slot restored bit for bit (control: the Gameplay one is not), two
  10,000-tick runs the same, and a run whose entities were created in the reverse order the same.

## Owner decisions

See the As built section; each is in the local testing queue, Section 5.

## Not built

A final facing at the goal; a leash that slows the leader for stragglers; hollow boxes and V-shaped wedges as engine shapes (Custom does both); a
built-in formation command; combat (who breaks, and when, is the game's); per-unit slots by role (ranged behind); formations of formations; scene or
gameplay-save persistence; a script ABI block.

## As built

Branch `cloud/bk-commands`, on HS16's tip `b0e02bb`. No script ABI block was taken (14.18 stays free).

| Commit | Step |
|---|---|
| `714b090` | this card |
| `b19a6da` | `core/Formations`: the shapes and their slot tables; the new suite `test_formations` |
| `16e7e83` | groups, members by stable id, slot assignment, the leader's place |
| `448d00c` | the leader's movement, the members' following, blocked slots, `NavAgentSystem::Retarget` and `Walkable` |
| `479e556` | `Break`, `Reform`, `Stop`, a unit ordered elsewhere leaving, a game's command through `OrderHandlers` |
| `c40a92b` | `Encode`/`Decode`, the hash and checkpoint contributors, the long run |
| `0dec02c` | two formations passing with a crowd; the suite's check floor |
| `b440d33` | ARCHITECTURE 12h; members that share a place found without a quadratic scan |
| `ea37520` and the closing commit | the pinned long run, README, the local testing queue, the tracker, this section |

**What stands.** The design above, with two additions found by the tests. A member that has come to rest further from its slot than its arrive radius
is sent back (a slot that stops at once, on `Stop` or at a goal, left members 0.4 m past it), unless another member is aimed at the same place, where
they stand as a crowd. And the long run carries a pinned fold (`kFormationPin`), so that another compiler or CPU has something to be held to.

**Seen to fail first.** The tables, the groups, the movement, the breaking and leaving, and the bytes were each written test first against a stub and
seen red (the movement 254 failures, the leaving 11, the bytes 21). The crowd test and the long run passed when first written; their proof is their
controls: without the crowd a unit of each group comes within 0.007 m of the other (0.800 m with it), and units a hundredth slower from tick 5000 are
seen at the next snapshot.

**Planted defects**, 27, each caught by `test_formations` and reverted, among them: a tie by the higher id, no pairing by rank, a circle without its half
sector, slots given out every tick, the heading turned at once, a member never released, a broken group releasing its members, the path left out of the
bytes, duplicate slots accepted, and the shared-place rule removed. Three of them first passed (the path, the duplicate slots, the shared place) and
the tests were made to see them.

**Owner decisions** (the local testing queue, Section 5): which shapes are the engine's; formations in a save; a built-in formation order; break on
contact per group or per unit; a member ordered elsewhere; stragglers; the facing at the end; the numbers.

**Limits.** Where the leader goes down a flow field, a restored checkpoint resumes bit for bit only when the game rebuilds its fields
first (as for `FlowTo`). `FormationSettings` are not state.

**Checks at the tip** (GCC 13.3, Release, `SUPERSONIC_WERROR=ON`, Linux): every target builds; `test_formations` 3,972 checks (floor 3,900);
`test_navagent`, `test_crowd`, `test_orders`, `test_turnsession`, `test_checkpoint`, `test_simdriver` and the other suites the change touches pass;
`bash tools/check.sh docs` passes. No pinned value, golden or recording moved; the one new pin is the long run's. The full gate runs at integration.

**Left.** MSVC, Windows, a second machine and a look at it on screen (BK.HS7.01 to BK.HS7.03).

## Review fixes

Found by review after the closing commit, each written as a test first and seen to fail.

- **A wall on the leader's path (no flow fields).** The path was searched once, so a building on it sent the leader into the wall and out of it for
  ever, `Moving`. It is now checked each tick (the hops still to be walked, on the cells the largest member fits) and searched again when a wall is on
  one or on the leader; a closed way is `Stuck`. The path is also searched among the cells the largest member fits, not over the grid's own map, which
  led a group of big units into gaps they do not fit and held it `Moving`.
- **A slot in a thin wall.** The spiral of `NavNearestFree` takes the lower column or row first, so a slot inside a wall could send its member to the far
  side of it, to walk round it, or stand `Stuck` against a closed one. A cell just as near that the leader can walk to straight is now taken instead.
  `kFormationPin` moved with it, 14329845502060357789 to 657677819654489692 (only slots whose first pick the leader could not walk to are changed).
- **A path searched every tick.** The path's end (the aim, which leads the slot by `v*v/(2a)`) was compared with the slot, so once the lead passed
  `repathCells` every member on a path searched every tick (62% of member-ticks at acceleration 4) and its stuck window never ran. It is now compared
  with the aim point. `kFormationPin` 657677819654489692 to 1281429488758248297.
- **A member that cannot walk.** A child, a dynamic body or a unit a path follower moves could be a member, set the pace and keep the group `Moving` for
  ever. `NavAgentSystem::CanWalk` now says which members the leader's place and pace come from and which are waited for; they stay members.
- **A middle nothing leads to.** Members standing round a walled yard put the leader inside it, and the group went `Stuck` although every member could
  walk to the goal. Where no member walks straight to the middle and no route leads there from the nearest, the leader starts on that member. No pinned
  value moves.
- **Reshaping an arrived group.** `SetShape` (and a lost member) left the status `Arrived` while the members walked to their new slots. The group is now
  `Moving` until they are there, and `Arrived` at once when nobody has to move. `kFormationPin` 1281429488758248297 to 5735455111742410541 (the long run
  reshapes groups that have arrived).

After these fixes `test_formations` has 4,193 checks (floor 4,100); BK.HS7.01 and the tracker say so.

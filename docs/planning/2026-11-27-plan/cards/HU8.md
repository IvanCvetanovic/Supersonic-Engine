# HU8: splines, curves and path following

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is `#### HU8:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 2-3 person-weeks (guess, the row's) | depends on: S18, S22b (both built) | UPGRADING entry: Data, Compile.

**Built today (checked against the code at `b763724`)**

- No curve or waypoint type for gameplay. The only spline is the glTF cubic-spline evaluator inside the animation sampler (`src/core/AnimationSystem.cpp`), which is per keyframe and knows nothing of arc length.
- A moving platform walks a list of waypoints in its parent frame (S35, `src/core/MovingPlatformSystem.cpp`, `MovingPlatformComponent` in `src/core/Components.hpp:2750`): segments, `along`, ping-pong or loop, hashed (`src/core/StateHash.cpp`, `kPlatformDomain`), its progress **not** written to the scene. It is left as it is.
- `PhysicsSystem::MoveKinematic` (`src/core/PhysicsSystem.cpp:695`) moves a kinematic body and sets the velocity that carries what rides on it.
- S18 has easing and tweens (`src/core/Easing.hpp`), S24 returns a route as `NavRoute::waypoints`, the middles of the cells in world space (`src/core/NavSystem.hpp:82`).
- The tick is twenty named steps (ARCHITECTURE.md 8f). Platforms and then projectiles run inside the `physics` step, around the solver (`src/core/SimulationDriver.cpp:174-205`), so a held tick stops them; a statement inside a step's own block is the step's and needs no new name.
- A component needs a row in `RuntimeState::EngineStorages` (`src/core/RuntimeState.cpp`, the table that ends with `JointOverrideComponent`), a header on `tests/test_assetwatcher.cpp`'s scanned list, and a visit in `SceneSwitch::ForEachReference` (`src/core/SceneSwitch.cpp:103`) for any `EntityRef`.
- The editor has the collider tool (S22b: `editor/ColliderEdit` is pure arithmetic, `editor/ColliderGizmo` is the thin ImGui layer), placement tools (S23) and `ViewportTool` (`editor/ViewportTool.hpp`: Transform, Collider). Key P is unused.

**Design**

1. **Pure value types**, `core/Spline.hpp/.cpp`, no registry. `SplineType`: `Polyline`, `CatmullRom` (uniform; a centripetal one needs `pow` and is left out), `Bezier`, `Hermite`; a `closed` flag; one flat list of points.
   - `Polyline`, `CatmullRom`: the points are on the curve. Open: n-1 segments; closed: n. An open Catmull-Rom end uses the reflected neighbour `2 p0 - p1`.
   - `Bezier`: `anchor, control, control, anchor, ...`; open wants 3k+1 points, closed 3k (the last segment returns to the first anchor). Points past the last whole segment are ignored.
   - `Hermite`: pairs `point, tangent` (the tangent is a vector relative to its point).
   - Every curved segment is evaluated as a cubic Bezier (Catmull-Rom and Hermite are converted) by de Casteljau with `(1-u) a + u b`, so both ends are exact; a polyline segment is a plain lerp. Only `+ - * /` and `sqrt` (and `fmod`, which IEEE 754 defines exactly).
2. **Arc length** is a table with a **fixed** number of chords per curved segment (`kSplineSubdivisions = 32`; one per polyline segment), accumulated in double from float sample points. `SplinePath::Build` gives `Length`, `Sample(t)` (t over segments, not over distance), `SampleByDistance(s)`, `TangentByDistance`, and `ClosestPoint`. Zero-length chords are skipped by the search; a tangent that is zero falls back to the chord, and is zero only when the whole path has no length. A non-finite point or length makes the path empty; a single point is a valid path of length 0. At most `kMaxSplinePoints = 4096` points.
3. **Components**, `core/SplineComponents.hpp`. `SplineComponent { type, closed, points }`, the points in the entity's local frame. `PathFollowerComponent { spline (EntityRef), speed (world units a second, may be negative), mode (Once, Loop, PingPong), facing (None, Yaw, Angle2D), distance, backwards, finished, route (world-space polyline) }`.
   - The path it follows: its `route` when that is not empty; else the spline of the entity `spline` names; else the parent's `SplineComponent` (which is what a prefab of a rail and its rider uses, because `EntityRef`s are not renumbered inside a prefab instance). Never its own entity's, which would move the path with the follower.
   - A curve is transformed into the world by its entity's current world matrix before it is measured, so speed and distance are world units. Bezier, Catmull-Rom and Hermite are affine-invariant (Hermite tangents take the linear part only).
4. **The system**, `core/PathFollowerSystem.hpp/.cpp`, one line in the tick after `MovingPlatformSystem::Update`, inside `physics`. Two passes, so the order of followers does not matter: compute every follower's new state and place from the tick's start, then write.
   - `Once`: clamp to `[0, L]`; `finished` when at the end the travel heads for. `Loop`: wrap with `fmod`; crossing the seam of an open path is a jump (position written, velocity zeroed, `InterpolationSystem::Snap`), of a closed one is not. `PingPong`: the phase in `[0, 2L)`, `backwards` in its second half. A step larger than the path works for all three.
   - A kinematic body is moved by `MoveKinematic` (so riders are carried); a plain or static entity by writing the Transform, converted into the parent's frame; a dynamic body is not moved (one warning). An inactive entity does not advance. No usable path: hold still, kinematic velocity zeroed.
   - `Facing::Yaw` sets `rotation.y` so local +Z points along the travel; `Angle2D` sets `rotation.z` so local +X does (`DetMath::atan2`). A zero tangent leaves the rotation.
5. **Hash and persistence.** The follower's whole state is written by the codec (`"PathFollower"`; a new `core/SplineCodec.cpp` beside `CameraRigCodec`), `distance` and `backwards` included when they are not the default, so `distance` doubles as an authored start offset and a save brings a walking unit back where it was; `"Spline"` carries type, closed and points. Both are `Carry::Scene`. `StateHash` folds the follower (spline id, speed, mode, facing, distance, backwards, finished, route) only for an entity that has one, so no pinned value moves; the spline's points are authored and are not hashed, as a platform's waypoints are not.
6. **Routes (S24).** `PathFollowerSystem::FollowRoute(registry, entity, points, speed, options)` puts a list of world points on a follower (emplacing it), clears its spline reference and starts at distance 0; `options.fromEntity` (default) puts the entity's own position first, so it walks to the first cell's middle before the rest; `options.offset` is added to every route point (a unit's half height). Native only.
7. **Editor.** `ViewportTool::Path` (key P, a toolbar button and a menu item). `editor/SplineEdit` is the pure half (handles for points and Hermite tangent tips, drag in the view plane, Ctrl snaps, a dragged Bezier anchor takes its two controls along, append and remove that keep the layout); `editor/SplineGizmo` draws the curve, the control lines and the handles of the selected entity (handles only while editing) and drags them. The inspector gets a Spline and a Path Follower section and Add Component entries.

**Steps**

1. This card (commit alone).
2. `Spline`/`SplinePath` with their tests and `tools/spline_ref.py` (the pinned tables, run by `tools/check.sh docs`).
3. The components, codec, inspector-free plumbing (RuntimeState rows, `ForEachReference`, the scanned header list); round trip, hostile file, undo, renumbering tests.
4. `PathFollowerSystem`, the tick, the hash; motion, riders, pause, replay and save tests, `tests/smoke/splines.scene`.
5. `FollowRoute` and the S24 route end to end.
6. The editor: `SplineEdit`, `ViewportTool::Path`, `SplineGizmo`, the inspector.
7. ARCHITECTURE section, README, UPGRADING, queue rows, tracker, As built.

**Tests and controls** (`tests/test_spline.cpp`)

- Analytic lengths: a polyline of 3 and 4 units; a straight Bezier; the parabola `y = x^2` on `[0,1]` written as a cubic (length `sqrt(5)/2 + asinh(2)/4`), approached from below within 5e-4; a closed square. **Control**: a wrong constant in the expectation or a one-chord table fails it.
- Pinned positions and lengths at fixed distances, from `tools/spline_ref.py`, never from the C++. **Control**: one bit of one point changed gives another table.
- Zero-length segments, repeated points, all points equal, one point, no points, a non-finite point, a cap: no NaN, no crash, the defined answer.
- Two thread counts (1 and 4 `std::thread`s building and sampling the same spline at once) give identical bits.
- Motion: once stops and reports; loop wraps (the seam of a closed spline is continuous); ping-pong turns; a step longer than the path; speed 0 and negative speed; a kinematic rider is carried; a held or zero tick moves nothing; a dynamic body is not moved.
- The hash sees progress and nothing without a follower; codec round trip with exact bits (`SerializeSnapshot`), a file is not trusted, undo, `ForEachReference` renumbers a follower's spline on an additive load.
- Replay: record a run of `tests/smoke/splines.scene` and replay it, `Replay reproduced N of N`; a save mid-walk restored in a fresh process goes on to the same hash. **Control**: a nudged recording diverges; a save whose distance is edited does not.
- Editor: the pure handle and drag arithmetic (a click that does not move writes bit-identical values), one headless ImGui frame of the gizmo, the P key.

**Owner decisions** (recorded in the local testing queue section 5)

- Uniform Catmull-Rom (centripetal would need `pow`); 32 chords a segment, not configurable.
- A follower's progress is written to the scene, unlike a platform's.
- No script ABI block: routes are fed natively (the ABI stays where the base has it).
- A route starts at the unit's own position and walks to the first cell's middle before the rest.
- A dynamic body is left to the solver; a follower on an entity that also has a platform wins, because it runs second.

**Not built**

Script ABI; handles for a follower's `route` (it is runtime data); debug draw of paths in the `--debug-draw` view; speed profiles or easing along a path; banking or an up vector along a curve; camera rails (HU7, HU18 use the sampler); centripetal Catmull-Rom; a surface or patch type.

## As built

Built in seven commits on `cloud/bk-world`: the card, the value types (step 2), the components and codec (step 3), the system, tick and hash (step 4), the routes (step 5), the editor (step 6) and this documentation (step 7).

What changed against the design above:

- **A distance is turned into a parameter inside its chord and the curve is evaluated there**, so a sample is on the curve. The first tolerance written for the distance test (0.01 of the step) was wrong: a chord interpolates the parameter linearly, and the measured spread on the test's curve is 0.0126 at a step of 0.5, so the bound is 1/16 of the step with the reason beside it in the test. No code changed for it.
- **The editor's handles** are points (squares) and controls and tangent tips (circles). A dragged Bezier anchor takes its two controls with it, including the last point of a closed chain for the first anchor, as the card said; a tangent is drawn a third of its length from its point and a drag of it counts three times.
- **A spline reference is renumbered by an additive load** through `SceneSwitch::ForEachReference`; inside a prefab instance it is not (`EntityRef`s are not renumbered there), which is why the parent's spline is the fallback.
- **The inspector** lists the first 256 points of a long spline; removing a Path Follower zeroes a kinematic body's velocity (as removing a Moving Platform does), unless a platform still drives the body.

What holds it: `test_spline` (golden samples and follower steps from `tools/spline_ref.py`, checked by `tools/check.sh docs`; a demo scene with a crate carried by a lift; a replay; a changed scene that diverges at tick 60; a Runtime save mid-walk; the hash; the editor's arithmetic and one headless ImGui frame of the gizmo). Mutants that the suite kills: a follower that writes the Transform instead of `MoveKinematic`, no `* 3` on a tangent drag, a click that writes, the wrong points removed from a Bezier, a tangent drawn at full length, a gizmo that offers handles in Play, one that follows the selection to another spline, one that lights under a floating panel, and a reference that the additive load does not visit.

Not held by any suite: the inspector sections and Add Component entries (nothing drives the inspector here), the toolbar button and the menu item, the P key being read by the editor (the rule it feeds is held), and what the tool looks and feels like on a real window: the local testing queue has them (BK.HU8.03 to BK.HU8.05). No script ABI block: the ABI stays 14.16.

**Review pass (25 December 2026).** Four findings, each reproduced by a failing test first, then fixed:

- A kinematic follower under a moving parent left its path, by the parent's motion within each frame, and the result depended on how many ticks a frame had (`MoveKinematic` reads the parent's per-frame world cache). It is now written from the parent's matrix composed from its locals, with the velocity of its motion within the parent.
- A follower under a parent with a zero scale wrote NaN; it now stays put until the parent has a size.
- A distance past the end of the path (a path cut shorter, a finished `Once` follower made a `Loop`) was walked to in one tick without a snap; it is now a jump. `tools/spline_ref.py` says the same and no golden moved.
- The Path tool treated a closed Bezier chain as open (removing the last anchor broke the three-points-a-segment layout, adding padded the list, the last control hung from the wrong anchor).

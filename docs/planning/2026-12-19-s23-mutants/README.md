# S23 mutants: editor placement tools

Made on `wave4/b` (19 December 2026) against the code of `446b4b8` (the tip after step 6), in a scratch worktree of its own (`/tmp/w4-mut-s23`, a detached checkout, removed when the run was done).
GCC 13.3, Release, `SUPERSONIC_WERROR=ON`. One defect at a time: the harness applies one change to one source file, rebuilds what it feeds, runs the oracle, records the verdict and puts the file back.
The logs of every run, the two harnesses' outputs and the pictures behind the last two rows are in `/home/user/w4-evidence/S23/mutants/` on the cloud box and are not in git; the harnesses are in [`tools/`](tools/mutate_pure.py) as a record (their paths are the cloud's).

**Two kinds of mutant, two oracles.**

1. **The rules** (`m01` to `m20`): a change inside `editor/PlacementMath.cpp`, `editor/PlacementCommands.cpp` or `editor/EditorCamera.cpp`, run against `test_camera`
   ([`tools/mutate_pure.py`](tools/mutate_pure.py)). A mutant is KILLED when the suite prints a failure or exits non-zero. **20 made, 20 killed, none survived, none equivalent.** Three did not compile as first written
   (`m02`, `m12` and `m17` left a variable or a parameter unused, which `-Werror` refuses) and were made again in a form that compiles; the table shows the second form.
2. **The wiring** (`w01` to `w05`): a change in the one statement of `EditorLayer::BuildUI` or `InspectorPanel::RenderGizmo` that connects those rules to the real window, which
   no suite can run (nothing constructs the editor). The oracle is the real editor through `tests/placement_host.cpp` under Xvfb on lavapipe ([`tools/mutate_wiring.py`](tools/mutate_wiring.py)): the number of grid lines the
   editor emitted in its last frame in five configurations, and the pictures. **Five made, three killed by a script that can be run by itself (`tools/verify-placement-host.sh`, added by
   this item for these three), two survived it.**

| Mutant | File | What it breaks | Verdict | First failing check | |
|---|---|---|---|---|---|
| `m01-snap-half-up` | `PlacementMath.cpp` | SnapValue rounds halves toward +infinity instead of away from zero (-0.5 -> 0, not -1) | **KILLED** by `test_camera` (2 failing checks of 732) | `Placement::SnapValue(-0.5f, 1.0f) ~= -1.0f` | [patch](patches/m01-snap-half-up.patch) |
| `m02-snap-every-axis` | `PlacementMath.cpp` | SnapMovedAxes rounds every axis, moved or not (grabbing one handle moves the object on the others; a click jumps it) | **KILLED** by `test_camera` (4 failing checks of 732) | `sameBits(snapped.y, 2.5f) && sameBits(snapped.z, -3.2f)` | logs only |
| `m03-snap-ignores-frame` | `PlacementMath.cpp` | SnapMovedAxes ignores the parent frame: Local snapping lands on the world lattice, not the numbers the inspector shows | **KILLED** by `test_camera` (3 failing checks of 732) | `near3(local, expected, 1e-4f)` | logs only |
| `m04-translate-relative-snap` | `PlacementMath.cpp` | RelativeSnap hands ImGuizmo a translate step: its cumulative snap lands an object at 0.37 on 1.37 | **KILLED** by `test_camera` (1 failing checks of 732) | `Placement::RelativeSnap(settings, true, Placement::GizmoKind::Translate) == 0.0f` | [patch](patches/m04-translate-relative-snap.patch) |
| `m05-ctrl-never-inverts-off` | `PlacementMath.cpp` | SnapActive: Ctrl does not turn snapping ON while the toolbar has it off | **KILLED** by `test_camera` (1 failing checks of 732) | `Placement::SnapActive(settings, true)` | logs only |
| `m06-pivot-local-centre` | `PlacementMath.cpp` | PivotPoint Center is the local centre, not its world image (the gizmo is drawn at the wrong place for any entity that is moved, turned or scaled) | **KILLED** by `test_camera` (3 failing checks of 732) | `near3(centre, glm::vec3(6.0f, 1.0f, -2.0f), 1e-4f)` | [patch](patches/m06-pivot-local-centre.patch) |
| `m07-gizmo-delta-order` | `PlacementMath.cpp` | ApplyGizmoDelta composes the delta on the wrong side: a turn about a pivot is a turn about the world origin | **KILLED** by `test_camera` (4 failing checks of 732) | `near3(glm::vec3(moved * glm::vec4(localCentre, 1.0f)), pivot, 1e-3f)` | [patch](patches/m07-gizmo-delta-order.patch) |
| `m08-axis-mask-y` | `PlacementMath.cpp` | GizmoAxisMask hides Y, not Z, in a plane view (the 2D gizmo shows the wrong axes) | **KILLED** by `test_camera` (2 failing checks of 732) | `!plane.x && !plane.y && plane.z` | logs only |
| `m09-grid-z-sign` | `PlacementMath.cpp` | EmitXYGrid puts the lines behind the plane in the Back view (a tile at z = 0 hides them) | **KILLED** by `test_camera` (44 failing checks of 732) | `vertex.position.z == -Placement::kGridZOffset` | [patch](patches/m09-grid-z-sign.patch) |
| `m10-grid-axis-colours` | `PlacementMath.cpp` | EmitXYGrid colours the x = 0 line as the X axis (red where green is meant) | **KILLED** by `test_camera` (1 failing checks of 732) | `line.colour.g > line.colour.r && line.colour.g > line.colour.b` | logs only |
| `m11-drop-ignores-plane-view` | `PlacementMath.cpp` | ChooseDropPoint lets a collider or sprite bounds decide a drop in the 2D view (a tile lands at z = 0.5) | **KILLED** by `test_camera` (8 failing checks of 732) | `dropped.source == Placement::DropSource::Plane` | [patch](patches/m11-drop-ignores-plane-view.patch) |
| `m12-snapdrop-snaps-surface-axis` | `PlacementMath.cpp` | SnapDrop rounds the axis the surface lies across too (a thing dropped on a floor at 0.3 sinks to 0) | **KILLED** by `test_camera` (2 failing checks of 732) | `sameBits(ground.y, 0.02f)` | logs only |
| `m13-orbit-yaw-sign` | `EditorCamera.cpp` | Orbit turns the other way from the look (a drag to the right swings the scene the wrong way) | **KILLED** by `test_camera` (5 failing checks of 732) | `pose.yaw ~= before.yaw + 37.0f` | [patch](patches/m13-orbit-yaw-sign.patch) |
| `m14-orbit-pole` | `EditorCamera.cpp` | Orbit pitch is allowed to 90: updateCameraVectors has no right vector there (NaN view) | **KILLED** by `test_camera` (2 failing checks of 732) | `pose.pitch > -90.0f && pose.pitch < -89.9f` | logs only |
| `m15-dolly-sign` | `EditorCamera.cpp` | DollyOffset: a wheel up dollies away | **KILLED** by `test_camera` (7 failing checks of 732) | `EditorCamera::DollyOffset(10.0f, 1.0f) ~= 10.0f - 8.8f` | logs only |
| `m16-fly-speed-unclamped` | `EditorCamera.cpp` | FlySpeedAfterScroll has no floor or ceiling (a long scroll stalls or runs away) | **KILLED** by `test_camera` (2 failing checks of 732) | `EditorCamera::FlySpeedAfterScroll(0.3f, -5.0f) == 0.25f` | logs only |
| `m17-ortho-keys-without-latch` | `EditorCamera.cpp` | OrthoKeyPan pans on the button alone, before the drag latch (the W conflict is back for a frame) | **KILLED** by `test_camera` (1 failing checks of 732) | `!EditorCamera::OrthoKeyPan(true, false)` | [patch](patches/m17-ortho-keys-without-latch.patch) |
| `m18-drop-to-ground-up` | `PlacementCommands.cpp` | DropToGround also lifts a thing that is below the surface | **KILLED** by `test_camera` (2 failing checks of 732) | `!Placement::DropToGround(registry, crate)` | logs only |
| `m19-scene-bounds-inactive` | `PlacementCommands.cpp` | SceneBounds counts entities that are switched off (frame-all frames a thing nobody can see) | **KILLED** by `test_camera` (1 failing checks of 732) | `near3(hi, glm::vec3(1.0f, 21.0f, 1.0f), 1e-5f)` | logs only |
| `m20-no-move-guard` | `PlacementMath.cpp` | ApplyGizmoDelta loses the "gizmo did not move" guard (a click on a Center-pivot handle is an ulp-sized edit) | **KILLED** by `test_camera` (1 failing checks of 732) | `Placement::ApplyGizmoDelta(world, before, before) == world` | logs only |
| `w01-grid-in-play` | `EditorLayer.cpp` | the grid is emitted in Play as well as while editing (the editing gate of `GridVisible` is handed `true`) | **KILLED** by `tools/verify-placement-host.sh` (case 5: gridLines=18, wanted 0) | the Play control's count | [patch](patches/w01-grid-in-play.patch) |
| `w02-grid-toggle-ignored` | `EditorLayer.cpp` | View > XY Grid does nothing (the toggle is read as always on) | **KILLED** by `tools/verify-placement-host.sh` (case 3: gridLines=18, wanted 0) | the grid-off count | logs only |
| `w03-grid-never-emitted` | `EditorLayer.cpp` | the viewport half never emits the grid, as before S23 | **KILLED** by `tools/verify-placement-host.sh` (cases 1 and 2: gridLines=0, wanted 18) | the grid-on counts | [patch](patches/w03-grid-never-emitted.patch) |
| `w04-axis-mask-dropped` | `InspectorPanel.cpp` | the 2D view's axis mask is never handed to ImGuizmo (a Z arrow, and in rotate and scale the other rings, show in a plane view) | **SURVIVED every gate that runs by itself**; caught by comparing the pictures (below) | 2,074 pixels of `2d_rotate_ui.png` differ in the gizmo's box (rows 302 to 418, columns 789 to 905) | [patch](patches/w04-axis-mask-dropped.patch) |
| `w05-pivot-inverted` | `InspectorPanel.cpp` | the Center toggle draws the gizmo at the origin and the Origin toggle at the centre | **SURVIVED every gate that runs by itself**; caught by comparing the pictures (below) | 2,064 pixels of `3d_center_ui.png` differ in the gizmo's box (rows 305 to 405, columns 846 to 922) | [patch](patches/w05-pivot-inverted.patch) |

Twelve of the patches are kept in [`patches/`](patches/) (`git apply` over `446b4b8` or any later tip that has not touched those lines); the rest are in the table with the logs outside git.

## What the two survivors are, and what stands between them and a regression

`w04` and `w05` change what ImGuizmo draws, and the only way to see ImGuizmo's draw is the picture. The pictures are NOT a gate: the editor's statistics overlay prints the frame time, so
two runs of one build differ in the corner of the viewport (rows 0 to 229, columns 1100 and on of a 1600 x 900 picture). With that corner left out two runs of one build are equal pixel for pixel
(0 pixels differ in `2d_rotate_ui.png` and in `3d_center_ui.png`), and the two mutants differ by about two thousand pixels each in the gizmo's own box, which is how they were found. That comparison was
made by a script written for this run ([`tools/mutate_wiring.py`](tools/mutate_wiring.py) writes the pictures, and [`tools/compare_pictures.py`](tools/compare_pictures.py) is the comparison), it is not part of `tools/check.sh`, and it needs a baseline picture made by the same driver. **These are
findings and not a pass:** a change that leaves the Z arrow in a 2D view, or swaps the pivot, is held by `test_camera` where it is arithmetic (`GizmoAxisMask`'s answer, `PivotPoint`'s answer,
mutants `m06` and `m08`) and by the handoff's V3 and V6 (eyes) where it is the call: no automatic gate catches a mistake in the call of `ImGuizmo::SetAxisMask` or in the `if` that decides whether the Center
pivot is applied. The cheapest closing of that gap is a baseline picture per driver machine and a comparison that leaves the statistics corner out, in the manner of `tools/fixtures.py`; the item does not ask for it and nothing was added.

## What was NOT swept, and why

The item asks for one statement at a time deleted from each pure function **whose bits a replay or a hash depends on**. None of S23's does: the editor is not in the tick (none of the twenty steps of
ARCHITECTURE.md 8f reads `PlacementMath`, `PlacementCommands`, the `EditorCamera` statics or the grid), nothing here reaches `StateHash::Compute`, a recording, a scene file, a script or a corpus
trace, and `git diff --stat 182bb4b..` names no file under `src/core`, `src/renderer`, `assets/shaders` or `plugins`. A statement sweep of those functions was therefore not run; the twenty
hand-made mutants above are the set, chosen one per rule the card names (the lattice, the moved axes, the frame, the Ctrl table, the relative steps, the pivot, the delta's order, the 2D mask, the grid's side
and colours, the drop's plane view and surface axis, the orbit's sign and pole, the dolly, the fly speed, the key latch, drop-to-ground's direction, the scene bounds' active rule and the no-move guard).
If a later change makes any of them a replay's business (a snapped value written by a script, say) that sweep becomes this item's debt.

## The one case that was found by a test and not a mutant

`ApplyGizmoDelta` gave the entity back only to within an ulp when the gizmo had not moved (`gizmoAfter * inverse(gizmoBefore) * entityWorld` is not the identity in floating point). The case
`testAGizmoThatDidNotMoveLeavesTheEntityBitForBit` was written for it and run red (726 checks, 1 failure), then the guard `if (gizmoAfter == gizmoBefore) return entityWorld;` made it green. `m20` removes the guard and is killed by it.

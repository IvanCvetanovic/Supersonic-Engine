# Local verification handoff: editor placement tools (S23, steps 1 to 6), 19 December 2026

**Read this first if you are the agent asked to verify S23 on the owner's PC and laptops.**
It says what S23 changed, what the cloud session has and has not checked, what it could not implement or test at all, and what to run, in order, with the result each step should give
written down *before* the run. It is a document of the same kind as the others in this directory ([2026-12-13-s14-local-handoff.md](2026-12-13-s14-local-handoff.md),
[2026-12-06-s22b-local-handoff.md](2026-12-06-s22b-local-handoff.md) and the ones they list). Their Rules and recipes apply here unchanged and are not repeated: a failing check is a
finding and never a number to re-pin; run each executable once (Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake and SDK
versions; report on a branch, not `main`.

The work is [card S23](2026-11-27-plan/cards/S23.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 4 lane B (on branch `wave4/b`, after S31, whose review tip is `182bb4b`).
**The code to verify** is the tip of that branch at which this file exists. **Nobody has dragged anything: the cloud has no pointer, no eyes and no real screen, and everything below
that says "drag", "press", "look" or "scroll" is the part that is yours.** What the cloud ran is the rules (`tests/test_camera.cpp`), the build, the replay and corpus gates that show the
tick did not move, and the real editor on a real Vulkan device (lavapipe, under Xvfb) at rest, through `tests/placement_host.cpp`. Every pointer interaction in the checklist is
recorded **NOT DONE** until you have done it.

| Commit | What |
|---|---|
| `2c28c94` | the card |
| `659e18c` | step 1: the pure core: `editor/PlacementMath.{hpp,cpp}`, `editor/PlacementCommands.{hpp,cpp}`, `EditorCamera`'s statics, 64 cases in `test_camera` (written against stubs and run red first) |
| `db03840` | step 2: the gizmo: absolute snap, Local / World, Origin / Center, the 2D axis mask, the toolbar's second row |
| `a88d503` | step 3: the camera: Alt + left drag orbits, middle drag pans, the wheel dollies and sets the fly speed, the numeric keypad's axis views, Home, View > Camera, the W conflict fixed |
| `6a272af` | step 4: the XY grid through `WorldShapes` |
| `f9724ab` | step 5: the viewport's drop target and Edit > Drop to Ground |
| `446b4b8` | step 6: `tests/placement_host.cpp` (built with the suites, not a suite) |
| the closing commits | the mutants folder, ARCHITECTURE.md 7r, README, AGENTS.md, the card's As built, the tracker row and this file |
| `3330526` to `e2b029c` and the commits after it | the review and fix pass (below): the snap, grid, dolly, frame and drop fixes, the orbit's press edge, the axis mask by the gizmo's own axes, the click-frame snap gate, Home and End on the viewport only, the host script in a scratch project, the docs |

Nothing has been pushed, no tag exists, no game has moved its pin and no pull request is open. Like the other records in this directory this is a dated snapshot: append your results to the
Outcome at the foot, on a branch (`local-verification-s23`), and do not edit the sections above it.

## What S23 is, in the terms a game sees

**Nothing.** The editor is not in the tick (none of the twenty named steps of ARCHITECTURE.md 8f reads it), nothing here reaches a hash, a recording, a script, a scene file or a packaged game, and
the card's item says there is **no UPGRADING.md entry**. **No ABI number moved** (the script ABI is untouched). `git diff --stat 182bb4b..` names no file under `src/core`, `src/renderer`,
`assets/shaders` or `plugins`, and `git diff -U0 182bb4b.. -- src/editor/EditorLayer.cpp | grep -n 'buildGameView\|ViewportInfo'` prints nothing: Penumbra's camera rig reads what
`ViewportInfo` publishes and what a packaged game's `buildGameView` does, and neither was touched.

**Values that moved on purpose: none.** The four pins `MainScene` `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`, `TimeStutter` `6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`,
`RandomWalk` `f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`, `SignalDemo` `6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573` and the rest of the
`tools/check.sh replay` set are as they were.

What an author sees:

- **Snapping is absolute.** The toolbar's *Snap* (off at start) rounds a move to the lattice of its steps (default 1, 1, 1), on the axes the drag moved, in the parent's frame; rotate steps by 15 degrees and scale by 0.1 from where the drag began. Ctrl inverts it while held. *Local* / *World* and *Origin* / *Center* sit beside it.
- **In a 2D view** (orthographic, square to Z) the gizmo shows only the axes in the plane, W is not a pan any more unless the right button is held, and an XY grid is drawn at the snap step.
- **Navigation:** Alt + left drag orbits, middle drag pans, the wheel dollies, the wheel with the right button sets the fly speed, the keypad (1, 3, 7, 5) and Home / End / F, and View > Camera.
- **The viewport accepts a drop** of a prefab, mesh or texture from the content browser: one undo step, snapped if Snap is on.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb, at the closing tree unless a row says otherwise. The logs are in `/home/user/w4-evidence/S23/` on the cloud box and
are not in git.

| Gate | What it showed |
|---|---|
| A WERROR build of every target, GCC 13.3, Release | exit 0, no warning |
| `ctest --test-dir build-check/release` under `xvfb-run -a`, `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1` | 98 of 98 entries: 96 passed, `test_hotreload` (the cloud runs as root) and `test_inputmap` (no decimal-comma locale) Skipped |
| `test_camera`, last line | `895 checks, 0 failures` on GCC 13.3 Release, GCC 13.3 Debug and Clang 18.1.3 Release (the suite branches on no configuration, compiler or window) |
| Clang 18.1.3, `SUPERSONIC_WERROR=ON`, every target | no warning; `ctest` 98 entries, 0 failed, the same two Skipped; `test_simdriver` 2015, `test_collideredit` 16175, `test_feedback` 20814, `test_skeletal` 465, `test_camerarig` 268 |
| `tools/check.sh docs` | exit 0 |
| `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` | exit 0, every pin as recorded, every corrupted-checkpoint control caught at its tick |
| corpus compare against the Wave 1 base (`--files trace,recording.replay,exit`) | 29 of 29 lines, 70 files, identical |
| `tools/check.sh frames`, `tools/check.sh options` | exit 0 each |
| `python3 tools/fixtures.py diff --base <the engine before S23's lane> --new <this one>` | 11 of 11 fixtures identical |
| `tools/verify-placement-host.sh --exe build-check/release/tests/placement_host` | held: five cases (grid lines 18, 18, 0, 0, 0; the script holds a relation, plane views above 0, since the count follows the layout), eight controls refused, run in a scratch project so the checkout's `imgui.ini` is untouched |
| `placement_host`, 13 configurations, `--screenshot-ui` | exit 0 each; pictures looked at (the 2D gizmo shows only the in-plane axes, the grid, Center against Origin) |
| `git diff -U0 182bb4b.. -- src/editor/EditorLayer.cpp \| grep -n 'buildGameView\|ViewportInfo'` and `git diff --stat 182bb4b.. -- src/core src/renderer assets/shaders plugins` | nothing printed, nothing listed |
| the mutants ([README](2026-12-19-s23-mutants/README.md)), regenerated in the review pass | 44 of the rules: 43 killed by `test_camera`, 1 equivalent (`m21`); 8 of the wiring: 3 caught by the placement-host script (`w01` to `w03`), 3 by pictures only (`w04`, `w05`, `w07`), **2 by nothing** (`w06`, Home and End read wherever the keyboard focus is, and `w08`, the click-frame gate not asked: the host presses no key and drags nothing): only V17 and V15 hold those two calls |
| `physics_bench`, `tools/check.sh speed` | not run: nothing in `src/core` changed and `test_speed` passed in `ctest` |

The first full `ctest` of the closing tree failed `test_simdriver` (S14's source-text case on the tile brush's call; step 3 had changed that call); it was fixed in the code, not the test (`3dcc675`).

**After the review pass** (the commits listed above `the closing commits`; the card's "Review and fix pass" has the table): a WERROR build of every target (exit 0, no warning), `ctest` 98 entries with 0 failed and the same two Skipped, `bash tools/check.sh docs` and `bash tools/check.sh frames` exit 0, `python3 tools/fixtures.py diff` 11 of 11 identical, `tools/verify-placement-host.sh` held, Clang 18.1.3 (`test_camera`, `test_simdriver`, `SupersonicEngine`, `placement_host`) no warning and 895 and 2015 checks, GCC Debug (`test_camera`, `test_simdriver`) 895 and 2015, and the boundary greps print nothing. The replay and corpus gates, `physics_bench`, `speed` and `options` were **not** run in this pass: it changed no file under `src/core`, `src/renderer`, `assets/shaders` or `plugins` and no CMake file, and the editor is not in the tick. Nothing was dragged or pressed: V14 to V20 below are NOT DONE.

## What the cloud could not implement or test

1. **Every pointer interaction.** A hidden window has no pointer: a drag with snap on, a rotate or scale with a step, a Center-pivot turn, an orbit, a middle-button pan, a wheel dolly, the fly-speed wheel, a drop from the content browser. The pure functions each of these calls are held by `test_camera`; the ImGui calls that connect them are not run by any suite.
2. **The numeric keypad** (`Numpad 1/3/7/5`): a laptop has none, or has it behind NumLock; View > Camera has the same six views.
3. **Alt as a mouse modifier.** Linux window managers commonly take Alt + left drag to move a window, and ImGui's Alt tap focuses the menu bar. The cloud has neither a window manager nor a person.
4. **DPI.** `EditorLayer` reads the pointer in window coordinates (`glfwGetCursorPos`) against the viewport rectangle ImGui gives it; on a display scaled to 150 percent those may differ, which the editor's existing pickers share.
5. **MSVC** and any compiler but GCC 13.3 and Clang 18.1.3; **a real GPU** (the pictures were drawn by lavapipe, and the validation layers were not loaded in the Release tree that ran the host: `[PlacementHost]` runs are not validation-clean claims).
6. **The grid's look against real sprites and tiles.** It sits 0.01 in front of the plane (toward the camera) and a tile map with a different z, or a very distant camera, may z-fight or float over it; only a person can say whether it is readable.
7. **Rotate and scale snaps are relative to where the drag began** (ImGuizmo's own, as the item asks of position only), and ImGuizmo forces the scale tool to the entity's own axes whatever the World toggle says; both are documented, neither is an absolute rule.
8. **A nine-slice keeps the Origin pivot** (S15's scale tool grows its box and a pivot at the middle would move the origin); the Center toggle is ignored for one.
9. **The review pass's pointer and keyboard interactions** (V14 to V20): Alt pressed in the middle of a gizmo drag, a bare click on a scale or rotate handle under a step, a yawed entity in a Front view, Home and End with another panel focused, drops in the side views and at the horizon and from inside a room, Drop to Ground over a group, and a wheel dolly after flying past the selection. The rules each of them calls are held by `test_camera`; the wiring that calls the rules (`EditorCamera::updateDrags`, `InspectorPanel::RenderGizmo`, the Home and End lines of `EditorLayer::BuildUI`) were mutated (`w06` to `w08`, see the mutants' README): `w06` (Home and End) and `w08` (the click-frame gate) survived every script and every picture, and `w07` (the axis mask's axes) is seen only in a picture, so these steps are what hold the calls.

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | every entry passes; `test_hotreload` Skipped for a privileged user, `test_inputmap` Skipped without a decimal-comma locale; `test_camera`'s last line `895 checks, 0 failures` | no platform-conditional code in S23's suite |
| the replay pins, the corpus | unchanged | the editor is not in the tick |
| `placement_host` 2D scene, front view, grid on | `[PlacementHost] scene=2d ... gridLines=18` and a picture with a grid | what the cloud's lavapipe run printed |
| `placement_host` with `SUPERSONIC_PLACEMENT_HOST_GRID=off`, a 3D scene, or the Play control | `gridLines=0` | the grid is drawn only editing, only in a plane view, only with the toggle on |
| `SupersonicEngine --hidden --frames 60 --fixed-step --window 1280x720 --scene assets/scenes/MainScene.scene --screenshot` before S23 (`182bb4b`) and after | byte for byte equal | a game screenshot is a game's picture; the grid and the cross are the editor's |

## The checklist

Every command is run from the repository root, in PowerShell (Windows) and, where it differs, in Git Bash. Every interactive step is **NOT DONE** until you have written what you saw under Outcome.

### V1: Build and every suite, MSVC (once)

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Git Bash is the same. Expect zero warnings and every entry passing. `test_camera` should end `895 checks, 0 failures` in every configuration (the floor is measured; a lower count on MSVC means a block of cases fell out, a different one is a finding). A Debug run matters: the checked STL is on and the new code indexes vectors and divides by lengths; an abort is a finding. `placement_host.exe` is among the Release outputs (`build\tests\Release\placement_host.exe`); it was configured with the same warning options as `collider_tool_host`, so any warning there is a finding.

### V2: The tick did not move (any machine)

```
pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
bash tools/check.sh replay        # Git Bash or Linux; all the pins, with their corrupted-checkpoint controls
```

Expect the checkpoints unchanged. S23 touches no file the tick reads; a moved pin is a bug elsewhere and the most important finding there is.

### V3: The host's pictures on a real GPU (each machine), eyes on

```
# Git Bash (a real display: drop xvfb-run and --hidden if you want to watch)
SUPERSONIC_PLACEMENT_HOST_SCENE=2d SUPERSONIC_PLACEMENT_HOST_VIEW=front SUPERSONIC_PLACEMENT_HOST_SELECT=marker build/tests/placement_host --hidden --frames 12 --fixed-step --window 1600x900 --screenshot-ui C:/work/s23/2d_grid_on_ui.png
SUPERSONIC_PLACEMENT_HOST_SCENE=2d SUPERSONIC_PLACEMENT_HOST_GRID=off SUPERSONIC_PLACEMENT_HOST_SELECT=marker build/tests/placement_host --hidden --frames 12 --fixed-step --window 1600x900 --screenshot-ui C:/work/s23/2d_grid_off_ui.png
SUPERSONIC_PLACEMENT_HOST_SCENE=2d SUPERSONIC_PLACEMENT_HOST_TOOL=rotate SUPERSONIC_PLACEMENT_HOST_SELECT=marker build/tests/placement_host --hidden --frames 12 --fixed-step --window 1600x900 --screenshot-ui C:/work/s23/2d_rotate_ui.png
SUPERSONIC_PLACEMENT_HOST_SCENE=3d SUPERSONIC_PLACEMENT_HOST_PIVOT=center SUPERSONIC_PLACEMENT_HOST_SELECT=volume build/tests/placement_host --hidden --frames 12 --fixed-step --window 1600x900 --screenshot-ui C:/work/s23/3d_center_ui.png
SUPERSONIC_PLACEMENT_HOST_SCENE=3d SUPERSONIC_PLACEMENT_HOST_PIVOT=origin SUPERSONIC_PLACEMENT_HOST_SELECT=volume build/tests/placement_host --hidden --frames 12 --fixed-step --window 1600x900 --screenshot-ui C:/work/s23/3d_origin_ui.png
```

```
# PowerShell
$env:SUPERSONIC_PLACEMENT_HOST_SCENE = "2d"; $env:SUPERSONIC_PLACEMENT_HOST_VIEW = "front"; $env:SUPERSONIC_PLACEMENT_HOST_SELECT = "marker"
build\tests\Release\placement_host.exe --hidden --frames 12 --fixed-step --window 1600x900 --screenshot-ui C:\work\s23\2d_grid_on_ui.png
Remove-Item Env:SUPERSONIC_PLACEMENT_HOST_*      # between runs: the variables are read as they are set
```

Delete `imgui.ini` first (a panel's first position is remembered there). Expect: exit 0 each; each prints `[PlacementHost] scene=... gridLines=N` with N = 18 for the first and third and 0 for the others; the first picture has a grid of fine lines at the snap step with the x = 0 line green and the y = 0 line red, the marker's gizmo shows only X, Y and the XY square (translate), the third only a Z ring; the second has the same scene without a line; in the fifth the gizmo sits on the floor under the volume and in the fourth in the middle of it. A run on a real GPU that prints a different count, or draws the grid over the toolbar, or shows a Z arrow in a 2D view, is a finding.

### V4: Snapping a move, by hand (3D scene, then the 2D one)

Select an entity at a non-whole position (say x = 0.37, in the Inspector), press `W`, click *Snap* (the button turns amber), and drag the X arrow. **Expect** the position to take whole numbers (the step is 1) as you drag, and to read, for example, `1.000` and not `1.370`; the Y and Z fields to keep exactly what they were; then Ctrl held during the drag to do the opposite (no snap); then *Snap* off and Ctrl held to snap. Open the arrow beside *Snap* and set Move to `0.25, 0.25, 0.25`: the drag takes quarters. **Expect one undo step per drag** (`Ctrl+Z` puts it all back). Click a handle without moving: the position must not change (not even in its last digit).

Then parent the entity to one that is rotated 30 degrees about Y and repeat in *Local* (the numbers in the Inspector are whole) and in *World* (the world position is on the lattice). Report anything that jumps on the first frame of a drag.

### V5: Rotate and scale steps, and what stays local

`E`: with Snap on and the default 15 degrees, a drag turns by multiples of 15 from where it began (an entity at 7 degrees goes to 22, 37..., not to 15, 30). `R`: with the default 0.1 a scale drag goes in tenths of a factor from where it began, and the handles lie along the entity's own axes whether the toolbar says *Local* or *World* (ImGuizmo's rule; the tooltip says so). One undo step per drag.

### V6: The Center pivot (3D)

Select a mesh whose origin is at its feet (the volume in the host's 3D scene is one), click *Origin* to read *Center*: **expect** the gizmo to move to the middle of the mesh. `E` and drag: the mesh turns about its middle, not about its feet, and its position field changes to match. `R` and drag: it grows about its middle. Undo once. Switch back to *Origin* and repeat: the old behaviour. **A nine-slice sprite keeps the Origin pivot** by design; check that clicking *Center* does not move its gizmo. A slow creep of the position over a long drag with Center is the ulp drift the card names; report how much.

### V7: The 2D view, by hand (this is the one that was broken)

Open a 2D scene, View > Camera > Front (or `Numpad 1`) with the projection orthographic. **Expect:** the XY grid appears at the snap step (change the step in the popup and the lines follow), thinned as you zoom out (never more than about 64 lines across a view), the x = 0 line green and the y = 0 line red, every tenth line heavier; the translate gizmo has X, Y and the XY square and no Z arrow, rotate only the Z ring, scale X and Y; **`W` (hold nothing else) selects the translate tool and does NOT pan the view**; right button + `W/A/S/D` pans it. Look at the grid against your own sprites and tile layers: report z-fighting, a grid that floats in front of a sprite you wanted in front of it, and whether the lines are readable on your background. View > XY Grid (2D view) off removes it. *Back* (`Ctrl+Numpad 1`) draws it on the other side.

### V8: Navigation, by hand (3D scene)

`Alt` + left drag orbits about the selection (about the point ahead when nothing is selected): the selection keeps its place on the screen and the view does not flip at the poles. Middle drag pans. The wheel moves toward the pivot (not forward through it); right button held + wheel changes the fly speed and the statistics overlay shows `fly speed N (wheel)`. **Expect no gizmo handle to grab, no pick and no tile paint on an Alt click.** Report whether your window manager takes Alt + left (it often does on Linux: `xfwm4`, `GNOME`, `KDE`; `Super` is the usual workaround) and whether tapping Alt focuses ImGui's menu bar mid-orbit. In a 2D view Alt + drag does nothing and the middle button pans.

### V9: The keys

`Numpad 1`, `3`, `7` (with Ctrl: the opposite side), `5` (projection), `Home` (frame everything drawn and switched on; switch an entity off in the Inspector first: it must not be framed), `F` (the selection), `End` (Edit > Drop to Ground: the selection comes down onto the first collider below it, else y = 0, and a thing already below does NOT rise). On a laptop with no keypad, say that and use View > Camera, which has the six views, the projection toggle, *Frame All* and the fly speed slider.

### V10: Dropping from the content browser

Drag a prefab, a mesh file and a texture from the Content Browser onto the viewport, in 3D and then in a 2D view. **Expect:** a yellow cross follows the cursor over the ground or the surface under it while you hover; on release the asset is placed there (a prefab with its root on the point; a mesh with its material imported; a texture as a 1 x 1 unlit transparent sprite), selected, the scene marked as changed, and **one `Ctrl+Z` removes it**. In a 2D view the point is the z = 0 plane whatever a collider or sprite says. With Snap on, the point is rounded on every axis but the surface's own. A drop over a toolbar button or a panel must do nothing. A prefab dropped on a floor made of a collider lands on it; one dropped on empty sky lands 6 units ahead.

### V11: Play, the packaged game and a game screenshot show no grid

```
build/SupersonicEngine --hidden --frames 60 --fixed-step --window 1280x720 --scene assets/scenes/MainScene.scene --screenshot C:/work/s23/after.png
```

Run it for `182bb4b` and for the tip (`git worktree add` one of them): the two PNGs must be byte for byte equal. Enter Play in the editor in a 2D view: the grid vanishes; Stop: it comes back. A packaged game (`game.manifest` with `"Game": true`) draws no cross and no grid.

### V12: DPI and a second monitor

At 125 and 150 percent display scaling and on a monitor that differs from the primary: the drop cross is under the cursor, the orbit's pivot does not slide, and a drop lands where the cross was. Report the scale factors; a constant offset proportional to the scale is the `glfwGetCursorPos` against `m_viewportHeight` convention the editor's picker shares (it is the same bug there if it is one).

### V13: What is not built, for the owner to rank

A view cube; multi-selection (a pivot over several entities); a work plane other than z = 0 and the ground; a snap for the camera's orbit; the scale tool in World space (ImGuizmo does not offer it); a nine-slice with a Center pivot; a grid for the 3D ground at the snap step (the existing ground grid is untouched); relative rotate and scale snap made absolute.

### The review pass's interactions (V14 to V20)

The review of S23 found twenty things; the fixes are in the commits listed at the top, each with a case in `test_camera` that ran red first. What follows is the part of them that only a pointer and a keyboard can show. Every step is **NOT DONE** until you have written what you saw under Outcome.

### V14: Alt in the middle of a drag does not turn the camera

3D scene. Select an entity, `W`, press the left button on the X arrow and start dragging, then press and hold `Alt` WITHOUT letting go and keep dragging. **Expect:** the entity keeps following the pointer and the camera does not move; let go, then hold `Alt` and press the left button on an empty part of the viewport and drag: the camera orbits (and the same click on a gizmo handle with `Alt` already held does not start a gizmo drag, as before). A camera that turns under a gizmo drag is the orbit starting on the level of the two buttons, not on the press (`EditorCamera::OrbitStarts`, `PressEdge`; mutants `m31` and `m32`). Also: hold `Alt`, press the left button OUTSIDE the viewport (the hierarchy), drag into the viewport: no orbit.

### V15: A bare click on a scale or rotate handle changes nothing

3D scene, `R` (scale), Snap on, open the snap popup and set the scale step to 0.3 (and the rotate step to 20 for the next half). Press and release on the X scale handle without moving the pointer. **Expect:** the Inspector's scale does not change (1.000 stays 1.000; before the fix it became 0.9 or 1.2). Press, move the pointer a few pixels, and the scale snaps in steps of 0.3 from where the drag began, as before. Repeat with `E` (rotate): a bare click on a ring leaves the rotation as it was. A bare click that does change the entity is the click-frame gate (`DragSnapGate`, mutants `m34` and `m35`, wiring `w08`).

### V16: A yawed entity in a plane view hides the handle that points into the screen

3D scene or 2D scene with an orthographic Front view (`Numpad 1`, 5 for orthographic). Select an entity and set its Y rotation to 90 in the Inspector. In *Local* the entity's own X axis is the one that points into the screen: **expect** the X arrow hidden (translate) and the other two shown; switch to *World*: the Z arrow is the hidden one, as in the plain 2D view. Press `R`: the handles are the entity's own whatever the toggle says (ImGuizmo's rule), so the same X handle is the one hidden. Before the fix the mask always named the world axis and the wrong arrow was drawn in Local and in scale (`GizmoAxisMask(camera, localAxes, gizmo)`, mutants `m08` and `m33`, wiring `w07`).

### V17: Home and End belong to the viewport

Click a row in the Hierarchy (keyboard focus there, pointer over the Hierarchy) and press `Home` and `End`. **Expect:** the Hierarchy's own list navigation moves its selection to the first and last rows, and the camera does not frame the scene and no entity drops to the ground. Then hover the viewport (no click needed) and press `Home`: the camera frames the scene; select an entity, press `End`: it drops. Also with the keyboard focus in a text field (the Inspector's name): neither key frames or drops. The Home and End lines of `EditorLayer::BuildUI` are `w06`'s statement; `SceneKeysApply` is `m36`'s.

### V18: Drops at the horizon, in the side views and from inside a room

(a) 3D scene, perspective camera looking almost horizontally (pitch about -1 degree): drag a prefab over the viewport near the horizon. **Expect** the cross to stay within the camera's far plane (it falls to six units ahead when the ground is farther than that); before the fix it flew to a point a hundred kilometres away. (b) `Numpad Ctrl+3` (Left) then `Numpad 3` (Right), orthographic: a drop lands on the x = 0 plane with the pointer's y and z, not "six ahead" of the orthographic eye, unless a collider or a bounds is under the pointer (a 3D author in a side view still drops on things). (c) Fly the camera inside a room whose walls and floor are colliders (a box collider you are inside of) and drop a prefab: it lands on the wall or floor the pointer is over, not on the camera. A trigger volume the eye is in is never a drop target. Held by `m37` to `m39` in `test_camera`; the visible cross is yours.

### V19: Drop to Ground over a group and its children

Build a group: an empty entity with two children, each a mesh with a box collider, one of them hanging 2 units lower than the other, above a floor with a collider. Select the group (the root, which has no mesh of its own) and press `End`. **Expect:** the group comes to rest with the LOWEST child's bottom on the floor, once; pressing `End` again does nothing (it does not sink onto its own children's colliders, which are not the ground it lands on). Switch the lowest child off (the Active checkbox): `End` on the group (lift it first with the gizmo) drops it by the remaining child's bottom, and a switched-off child that hangs 100 metres down does not hold the group up. Also: rotate the parent 90 degrees and stretch it, and repeat: the bottom is the lowest point of the world-space boxes. Then Home with only colliders in the scene (no mesh): the camera still frames them; with a hidden mesh and a visible one: only the visible one is framed (`m40` to `m44`).

### V20: Navigation at the edges of a float

(a) Select an entity, fly the camera past it (it is now behind you) and turn the wheel: the camera dollies by a step that scales with how far away the pivot is, not by a few millimetres, and middle-drag pans at a sensible rate (`DollyDepth`, mutants `m27`, `m28`). (b) Put an entity at x = 5e7 (type it in) and press `F` (frame selection): the view stays where it was (the box is further than the editor frames, `kMaxFrameCoordinate = 1e7`) and the status line says the box could not be framed; `Home` with that entity in the scene does the same for the whole scene rather than flying the camera to infinity (`m29`). (c) Select an entity at x = 20000 with Snap on (step 1): drag the Y arrow: x stays at exactly 20000 (not 20000.0156), and a bare click on any handle changes nothing (`m23`, `m24`). (d) Frame a small selection after framing a scene with an entity a million metres out: the far plane comes back down (the statistics overlay's camera line, or the shadow range) and does not stay at its largest (`m30`).

## Outcome

*(empty: to be filled in by the verifying agent)*

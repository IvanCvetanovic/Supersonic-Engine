# Local verification handoff: the editor's Collider tool and collider picking (S22b), 6 December 2026

**Read this first if you are the agent (or the person) asked to verify S22b on the owner's laptops.**
It says what S22b is, what the cloud session has and has not checked, and what to do, in order, with the result each step should
give *written down before it runs*. It is the fourteenth document of this kind, and it sits on top of the thirteen before it, **none
of which has been run yet** (every Outcome section is empty). S22b is an EDITOR feature that no gate drives: most of what it is is
a person using a mouse, and the numbered checklist in step 3 is the part only you can do.

| Still owed from Wave 0 and S5 (run these first, in the order their own files say) | File |
|---|---|
| E0, the engine lines joined | [2026-11-28-e0-local-handoff.md](2026-11-28-e0-local-handoff.md) |
| F3, the shader build path (the owner's PC) | [2026-11-28-f3-local-handoff.md](2026-11-28-f3-local-handoff.md) |
| F8 and F13, the GPU-pass harness and the fixture pictures | [2026-11-28-f8-local-handoff.md](2026-11-28-f8-local-handoff.md), [2026-11-28-f13-local-handoff.md](2026-11-28-f13-local-handoff.md) |
| S4, the plugin ABI | [2026-11-28-s4-local-handoff.md](2026-11-28-s4-local-handoff.md) |
| S6, identity and signals | [2026-11-28-s6-local-handoff.md](2026-11-28-s6-local-handoff.md) |
| S7, time control | [2026-11-28-s7-local-handoff.md](2026-11-28-s7-local-handoff.md) |
| S8, the random service | [2026-11-28-s8-local-handoff.md](2026-11-28-s8-local-handoff.md) |
| S9, window and present mode | [2026-11-28-s9-local-handoff.md](2026-11-28-s9-local-handoff.md) |
| S22a, the physics debug view (S22b draws through its code and moved its placement helpers) | [2026-11-28-s22a-local-handoff.md](2026-11-28-s22a-local-handoff.md) |
| S28, performance guardrails | [2026-11-28-s28-local-handoff.md](2026-11-28-s28-local-handoff.md) |
| HU17, the tick and the headless run | [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) |
| S5, entity lifecycle and activation (S22b's picking and outline honour the flag S5 added) | [2026-12-05-s5-local-handoff.md](2026-12-05-s5-local-handoff.md) |

Their rules (the E0 handoff's six) and recipes apply here unchanged and are not repeated: a failing check is a finding and never a number to
re-pin; run each executable once (Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler,
CMake and SDK versions; report on a branch (`local-verification-s22b`), not `main`. S22b adds nothing to a pinned value, a hash, a replay or a
picture of a scene that never presses `C`, so **a moved value found while verifying this card is more likely one of the thirteen above, and is
reported against that card.**

The work is [card S22b](2026-11-27-plan/cards/S22b.md) of the [detailed plan](2026-11-27-detailed-plan.md). It sits on branch `wave1/c`, after S5.
**The code to verify** is the tip of that branch at which this file exists. Nothing has been pushed, no tag exists, no game has moved its pin.
Like the other records in this directory this is a dated snapshot: append your results to the Outcome at the foot and do not edit the sections above it.

## What S22b is, in the terms a person sees

- **Press `C` in the editor's viewport** (or click the fourth toolbar button, the square beside Scale; Gizmo Mode > Collider). The transform gizmo goes and
  the **Collider tool** takes the viewport: the selected entity's collider is outlined (green for a solid collider, amber for a trigger, grey for one that is
  switched off, a collider the solver ignores dimmed) and has **handles**: a box's six faces (and, in the 2D view looking down one of its axes, its four
  corners), a sphere's radius (a round handle), a capsule's radius and its two ends. Drag one and the collider changes in the inspector, one undo step per
  drag, Ctrl held snaps the distance to 0.25. `W` `E` `R` bring the transform gizmo back. Play shows the outline and no handles.
- **The outline is the shape the solver collides with**, which is the claim the card stands on: it follows rotation, non-uniform scale and parenting, a
  sphere is as large as the LONGEST scale makes it, a capsule's height is the TOTAL, an entity with two colliders shows the one that collides bright.
- **Picking honours a collider's `center`** (it used to test the collider at the entity's origin) and a capsule, and **an invisible trigger volume can be
  selected by clicking while View > Debug Draw > Colliders is on.**
- **The inspector's Box, Sphere and Capsule sections** gain *Fit to mesh bounds* (the mesh's bounds, each axis at least 0.01; the 2D view leaves the depth
  alone) and *Reset center*, and a collider the solver does not use says so in one line.
- **What it does not do:** a convex hull and a heightfield are outline-only (no handles, and a hull-only trigger cannot be picked by its volume);
  a polygon collider is a different component and is the card's open question; joint anchors have no handles; the tool is not remembered between sessions
  (like the gizmo's operation).

## What the cloud checked, and how far that goes

GCC 13.3, Release, `-Werror`, Mesa lavapipe 25.2.8 under Xvfb, one box (no MSVC, no real GPU, nobody at the mouse):

- **`test_collideredit`** (a new suite; 11 437 checks, the same on GCC and on Clang 18) holds everything the tool does
  that is arithmetic, under rotation, non-uniform scale and parenting, in perspective and orthographic: a face drag moves ONE face by the distance the mouse
  moved and the opposite face stays (within 1e-4), a sphere's radius follows the solver's largest-column rule, a capsule's height is the TOTAL and its other cap
  stays, a drag whose ray is parallel to the axis writes nothing and makes no NaN, the projection round-trips with `Raycast::ScreenPointToRay` and clips at the camera
  (nothing mirrored), Fit to mesh bounds, and **the claim**: every vertex of the outline of a box, a sphere and a capsule, solid and as a trigger, over random
  transforms and parents, is on the shape's surface and a trigger probe placed 0.01 outside it touches nothing in ONE real `PhysicsSystem::Update` while one placed 0.01 inside
  does. Its second half drives the ImGui layer through a headless context: the colours of what is drawn, nothing off the viewport with the camera inside a trigger, a
  handle lit and owning the pointer on hover, a drag through ImGui's events moving one face and leaving the opposite, Ctrl rounding, a drag ended by a new selection
  or Play or a deleted entity, one step on the REAL undo stack that restores the component to the bit, the 2D corners.
- **`test_raycast`**: a collider's centre offset, capsules, the collider-only pass (the oriented box, the exact sphere and capsule, nearest entry wins, a switched-off one skipped).
- **The real editor window**, through ImGui's own Vulkan backend (`tests/collider_tool_host.cpp`, under Xvfb on lavapipe, `--screenshot-ui`): the tool's button is lit and its glyph
  is the square (not the missing-glyph box), the outline is drawn over the viewport image in the right colour for a solid box (1 227 pixels of Brand::Good in the viewport), a trigger
  capsule (1 076 of Brand::Warn) and an invisible trigger volume (1 240), and with the transform gizmo as the tool there is none (2 stray pixels). An agent LOOKED at those four
  pictures and at a composite of the gizmo over an engine render of `MainScene` (the gizmo's outline of the static Platform lies on the debug view's outline of it). What an agent saw, and no
  more: a green wireframe where the box is, small white squares on the face centres, a round handle on a sphere's right-hand edge, a capsule with its two ends and its radius handle, an amber
  volume in the sky where nothing is drawn. **Whether it looks right, feels right, or is where you expect, is yours** (step 3).

## What the cloud did NOT check, and cannot

MSVC; a real GPU (lavapipe is a software rasteriser: thin lines, the handle squares and the colours were seen through it only); **any click**: a hidden window has no pointer, so hover, press and drag
ran only in the headless ImGui context (which floors the pointer to a pixel, as the real one does) and never in the editor's own `BuildUI`, whose wiring (`colliderOwnsClick`, the order of the tool and
the pick, the key `C`, the inspector's buttons) **no suite runs** (the mutation pass shows it: of eight defects in those lines, six are now held by pure functions in `editor/ViewportTool.hpp` and two - Fit's `keepDepth` argument and Play's `editing` flag - are held by nothing; items 14 and 15 of the checklist are their gate); how a drag FEELS at several
zoom levels, handle size and hit radius, the colours over real art; the second laptop; either game (neither is in the cloud).

## The steps

### S1: the machines

Rule 5 of the E0 handoff, for each laptop: OS build, CPU, GPU and driver, the validation layer's version, MSVC's version, Python's.

### S2: MSVC, once (either laptop)

```powershell
cmake -S C:\path\to\engine -B C:\path\to\build-msvc -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build C:\path\to\build-msvc --config Release --parallel
cmake --build C:\path\to\build-msvc --config Debug --parallel
ctest --test-dir C:\path\to\build-msvc -C Release --output-on-failure
foreach ($t in "test_collideredit","test_raycast","test_debugdraw") { Push-Location C:\path\to\engine; & "C:\path\to\build-msvc\tests\Release\$t.exe" | Select-Object -Last 1; Pop-Location }
```

(Git Bash: the same commands with `/` and `./build-msvc/tests/Release/$t.exe`, run from the repository root: `test_collideredit` and `test_debugdraw` read assets from the working directory.)

**Expect:** both builds with 0 warnings; 82 ctest entries (80 suites, `test_reporttext` and `test_shaderlock`), the device ones running and not Skipped on a machine with a GPU;
the three lines `test_collideredit: <N> checks, 0 failures` (**N = 11437 on GCC and on Clang; a lower count is the suite having skipped work, and a different count is a data-dependent branch in a case, which is a finding**), `test_raycast: 547 checks, 0 failures`
(it was 28 before S22b), `test_debugdraw: 346 checks, 0 failures` (**unchanged by S22b**: the debug view's placement code moved to `core/ColliderGeometry.cpp` without a change; a failure there on
MSVC and not on the cloud is the first measurement of whether the three copies of the solver's rules, the solver's, `ColliderGeometry`'s and the debug view's, agree across compilers: stop and report it).
**If `test_collideredit`'s equivalence case fails on MSVC and passes on the cloud** (a probe 0.01 outside an outline touching, or 0.01 inside not touching), that is the same finding: report the shape, the trial and the numbers; do not loosen the 0.01.

### S3: the editor checklist, by a person, on one laptop (the first four again on the second)

Build the editor (`SupersonicEngine`) in Release or Debug and run it from the repository root: `.\build-msvc\Release\SupersonicEngine.exe`. `MainScene` loads. Do each item and write down what you saw; **an
item that does not behave as its Expect line says is a finding with a screenshot (absolute path) and the item's number, never "mostly".**

1. **The tool switches on.** Click *Platform (Static)* in the hierarchy, then press `C` with the pointer over the viewport. *Expect:* the fourth toolbar button (a square, right of Scale) is orange and the other three are not;
   the transform gizmo is gone; the Gizmo Mode menu has *Collider (C)* ticked. Hover the button: its tooltip names `C` and Ctrl.
2. **The outline and the handles.** *Expect:* a green wire box exactly where the Platform's collider is (the same box as View > Debug Draw > Colliders draws: turn that on to compare, then off), and small white squares at the
   centres of the faces the camera sees; no square on a face that points straight at or away from you.
3. **A face drag.** Press on the right-hand square and drag to the right. *Expect:* the square turns orange and bigger when the pointer is on it; the right face of the wire box follows the pointer and stays under it; the left face does
   not move; the inspector's Box Collider shows *Size* x growing and *Center* x moving by half as much; the Platform's mesh does not change (it is the collider). Release. **Ctrl+Z** *Expect:* ONE undo step restores size and center (the Edit
   menu's count rises by one for the drag, not by many), **Ctrl+Y** redoes it; the title shows the unsaved star after the drag.
4. **Under rotation, scale and parenting.** Give the Platform a rotation of (0, 0, 30), a scale of (2, 1, 1) and parent it to another entity scaled 1.5 (drag it onto one in the hierarchy). Repeat 3 on each face. *Expect:* the
   dragged face stays under the pointer to within a few pixels through the whole drag, the opposite face does not move, and the box stays a box (nothing shears).
5. **Snap.** Drag a face holding Ctrl. *Expect:* the face moves in steps of 0.25 world units (check the inspector's size: it changes by 0.25 / the axis scale).
6. **Too far.** Drag a face across the opposite one. *Expect:* the size stops at 0.01 and the opposite face stays where it was.
7. **A sphere.** Select *Falling Sphere*. *Expect:* a green wire sphere (three rings) with one round handle on its right-hand edge. Drag it: *Radius* changes; with a scale of (2, 1, 1) on the entity the wire sphere is twice as big as
   *Radius* says (the solver takes the longest scale) and the handle still follows the pointer.
8. **A capsule.** Add an empty entity (right-click in the hierarchy), add a *Capsule Collider* in the inspector. *Expect:* a wire capsule with a square at each end and a round handle on its side; dragging the top moves
   the top only (Height is the TOTAL: it grows by the distance, *Center* y by half of it); dragging the radius widens it.
9. **A trigger is the other colour.** Tick *Is Trigger* on any of them. *Expect:* the outline turns amber; untick, green.
10. **The 2D view.** View > 2D View (Orthographic). **Look straight down an axis first** (the editor keeps its yaw and pitch; pitch to about 0 with the right mouse button or with F on a selection, if it is tilted): for an
    unrotated box whose Z axis points along the view *Expect:* four faces and **four corner squares**, no square on the front and back faces; dragging a corner moves two faces and the opposite corner stays; *Size* z does not change.
    Tilted far from the axis (more than about 15 degrees): no corners. Zoom with the wheel at three levels: *Expect:* the squares stay the same size on the screen and are as easy to hit.
11. **The camera inside a large trigger.** Add an entity with a Box Collider, *Is Trigger* on, Size (40, 20, 40). Select it and fly the camera INSIDE it (right mouse button and W A S D). *Expect:* the outline is the part in
    front of you, drawn to the screen's edges, **never a line that runs across the screen from nowhere or mirrors as you turn**.
12. **An invisible trigger can be selected.** With 11's entity (no mesh) selected, click empty space: it deselects. Now turn View > Debug Draw > Colliders **on** and click inside its outline (not on a mesh): *Expect:* it is selected.
    Turn Colliders **off**: clicking there selects nothing again. (A click on a handle never changes the selection, in either state.)
13. **Switched off, shadowed.** Untick *Active* on the Platform: *Expect:* its outline is grey (and the handles are still there). Re-tick. Add a *Sphere Collider* to the same entity: *Expect:* the box outline bright and the sphere's outline
    DIM, and the Sphere Collider section says in amber *Not used: the solver collides this entity as its Box collider.*
14. **Fit to mesh bounds and Reset center.** On the *Metal Sphere* entity add a Box Collider with Size (5, 5, 5): *Fit to mesh bounds*. *Expect:* Size becomes the mesh's bounds and Center becomes the bounds' centre; on a
    *Quad* (add one from the primitives) Size z becomes 0.01; with the 2D view on, Fit leaves Size z and Center z alone. *Reset center* puts Center at 0. Each is ONE undo step.
15. **Play.** With the tool on and a collider selected press Play. *Expect:* the outline and no squares; the box does not move when you click where a square was. Stop: the squares are back.
16. **A hull is outline only.** Select *Monument (glTF)*, add a *Convex Hull Collider*: *Expect:* its outline and no squares.
17. **W, E, R, C.** *Expect:* W/E/R each bring the transform gizmo back and unlight the button; C returns; none of them while typing in a text box.
18. **A tile brush and the tool.** With a tilemap selected and the brush on, with the tool on: a click on a handle drags it and paints nothing.
19. **Looks.** On the bright floor and on a dark scene: *Expect* the green and the amber are readable; the squares are visible over the art. **Write down anything that is hard to see or hit** (handle size 9 px and hit radius 11 px at the default font; the outline is 1.5 px): those numbers are `ColliderGizmo::kHandleHalfPixels` and `kHitRadiusPixels`, meant to be changed.

**Second laptop:** items 1, 2, 3 and 9 (the card's smoke pass), and 11.

### S4: the real window under the validation layers, on each laptop

```powershell
$env:SUPERSONIC_COLLIDER_HOST_SELECT = "capsule"
& C:\path\to\build-msvc\tests\Release\collider_tool_host.exe --frames 30 --fixed-step --window 1600x900 --screenshot-ui C:\s22b\capsule.png
"exit $LASTEXITCODE"
$env:SUPERSONIC_COLLIDER_HOST_SELECT = "volume"; & C:\path\to\build-msvc\tests\Release\collider_tool_host.exe --frames 30 --fixed-step --window 1600x900 --screenshot-ui C:\s22b\volume.png
$env:SUPERSONIC_COLLIDER_HOST_TOOL = "transform"; & C:\path\to\build-msvc\tests\Release\collider_tool_host.exe --frames 30 --fixed-step --window 1600x900 --screenshot-ui C:\s22b\control.png
```

(Git Bash: `SUPERSONIC_COLLIDER_HOST_SELECT=capsule ./build-msvc/tests/Release/collider_tool_host.exe ...`; with the layers on, a Debug build.) **Expect:** each `exit 0`; `capsule.png` shows an amber capsule outline with two end squares and a round side handle over the viewport,
`volume.png` an amber box outline where nothing is drawn, `control.png` the transform gizmo and no outline. **Look at them**: this is the draw through the real Vulkan backend on a real GPU, with the layers watching (set `VK_LAYER_VALIDATE_SYNC=1` once as well): no validation error, the glyph on the fourth button is a square and not a box with a cross.

### S5: nothing moved with the tool off, on each laptop

The tool draws only into the editor's ImGui draw list, and no pipeline, shader or pass changed, so a picture of a scene that never presses `C` must not move. Build the engine at `761d353` (the commit before S22b: `git worktree add C:\path\to\base 761d353`)
and compare on that laptop's GPU:

```powershell
python tools/fixtures.py diff --base C:\path\to\base-build\Release\SupersonicEngine.exe --new C:\path\to\build-msvc\Release\SupersonicEngine.exe
```

**Expect:** every fixture `identical`, exit 0 (the cloud's own run of this, on lavapipe, is in the card's As built). A line that is not `identical` is a finding: report the fixture, the differing pixels and the largest channel delta, **and against whichever Wave 0 card owns the picture** unless it is a debug-draw picture, which is S22b's: S22b moved the debug view's placement code (`ColliderGeometry`), and `--debug-draw all` pictures must be the same bits.

### S6: the replay and the pins are not touched

```powershell
pwsh tools/verify-replay.ps1 -Config Release
```

**Expect:** as before S22b: the round trip reproduces and the corrupted checkpoint is caught (S22b does not touch the tick, the hash or the recording: this is the same run as S5's handoff step on the same pins).

### S7: both games, on the machine that has them

`Raycast.cpp`, `DebugDraw.cpp` and the new `ColliderGeometry.cpp` and editor files enter `SupersonicCore` for both games by the source glob. Neither game builds the editor and neither (by the card's reading, not re-read here) calls `Raycast::PickEntity` or uses a
collider-with-centre-offset pick: build each against this engine (pin bump on a scratch branch, not committed) and run its suites. **Expect:** nothing moves; the only compile-visible changes are additive (`PickOptions`, `ColliderGeometry::`, `DebugDraw::EmitColliderOf`). Record which suites ran.

## Outcome

*(empty: to be written by whoever runs this, on the branch `local-verification-s22b`)*

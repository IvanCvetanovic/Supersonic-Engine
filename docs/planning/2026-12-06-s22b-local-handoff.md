# Local verification handoff: the editor's Collider tool and collider picking (S22b), 6 December 2026

**Read this first if you are the agent (or the person) asked to verify S22b on the owner's laptops.**
It says what S22b is, what the cloud session has and has not checked, and what to do, in order, with the result each step should
give *written down before it runs*. It is the fourteenth document of this kind, and it sits on top of the thirteen before it, **none
of which has been run yet** (every Outcome section is empty). S22b is an EDITOR feature that no gate drives: most of what it is is
a person using a mouse, and the numbered checklist in step 3 is the part only you can do.

**The queue of everything still owed from Wave 0 is a file of its own, and it is not this table.** `2026-12-05-local-testing-queue.md` indexes every item
that has to be run or looked at on the owner's machines before Wave 0 can be called verified (674 rows in 16 phases: E0, F13, F3 and its bootstrap, F8, S22a,
S28, S4, S6, S7, S8, S9, HU17, X2, the 11 November handoff and the determinism legs). **It lives on the branch `claude/beautiful-cray-qs85oy` (commit `6cf2e18`) and is not on
`wave1/c`**, so it is not linked from here: it joins when the branches do. Run it from its row 1.01 down before this file's own steps, and tick it as you go; its Section 8
is where Wave 1's rows go, and **this card's rows are written at the foot of this file ("Rows for the queue"), ready to be pasted there** with the one line the queue's
Section 1 gains. The table below is only the handoffs on THIS branch that S22b leans on or sits on top of (it used to read as the whole list and was missing four):

| The handoffs on this branch that S22b sits on (the queue above orders them) | File |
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
| F3's bootstrap, the pinned shader compiler on the PC | [../handoffs/shaders/2026-11-28-f3-bootstrap.md](../handoffs/shaders/2026-11-28-f3-bootstrap.md) |
| X2, stable ids (a card section, 8 rows in the queue) | [2026-11-27-plan/cards/X2.md](2026-11-27-plan/cards/X2.md) |
| The 11 November handoff (the first device runs) | [2026-11-11-local-verification-handoff.md](2026-11-11-local-verification-handoff.md) |
| The measured determinism legs (the table of what has run on which compiler and CPU) | [2026-11-28-measured-determinism-legs.md](2026-11-28-measured-determinism-legs.md) |

Their rules (the E0 handoff's six) and recipes apply here unchanged and are not repeated: a failing check is a finding and never a number to
re-pin; run each executable once (Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler,
CMake and SDK versions; report on a branch (`local-verification-s22b`), not `main`. S22b adds nothing to a pinned value, a hash, a replay or a
picture of a scene that never presses `C`, so **a moved value found while verifying this card is more likely one of the Wave 0 cards above, and is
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

- **`test_collideredit`** (a new suite; 16175 checks, the same on GCC and on Clang 18) holds everything the tool does
  that is arithmetic, under rotation, non-uniform scale and parenting, in perspective and orthographic: a face drag moves ONE face by the distance the mouse
  moved and the opposite face stays (within 1e-4), a sphere's radius follows the solver's largest-column rule, a capsule's height is the TOTAL and its other cap
  stays, a drag whose ray is parallel to the axis writes nothing and makes no NaN, the projection round-trips with `Raycast::ScreenPointToRay` and clips at the camera
  (nothing mirrored), Fit to mesh bounds, and **the claim**: every vertex of the outline of a box, a sphere and a capsule, solid and as a trigger, over random
  transforms and parents, is on the shape's surface and a trigger probe placed 0.01 outside it touches nothing in ONE real `PhysicsSystem::Update` while one placed 0.01 inside
  does. Its second half drives the ImGui layer through a headless context: the colours of what is drawn, nothing off the viewport with the camera inside a trigger, a
  handle lit and owning the pointer on hover, a drag through ImGui's events moving one face and leaving the opposite, Ctrl rounding, a drag ended by a new selection
  or Play or a deleted entity, one step on the REAL undo stack that restores the component to the bit, the 2D corners. **The review pass added**: a capsule's end dragged inward stops at the
  ball and the other cap never moves in the world (it used to slide the ball at half the pointer's speed past two radii), a click on a handle changes no number to the bit (a sphere's radius came back one ulp off in
  about one case in thirty, and a ball's authored height was replaced: a dirty scene and an undo step for a click), another active item stops a grab, and the transform gizmo is released and switched back on when `C` takes the tool
  away with the left button down on it (ImGuizmo stayed "in use" and the history stopped committing), and a pointer so far away that a size would overflow the float is refused and writes nothing (a face, a corner, both radii and a capsule's end).
- **`test_raycast`**: a collider's centre offset, capsules, the collider-only pass (the oriented box, the exact sphere and capsule, nearest entry wins, a switched-off one skipped).
  (The pick of an entity with a Capsule and a Sphere and no Box now uses the Capsule's bounds, where it used the Sphere's cube, and one with only a Capsule uses the Capsule's, where it used the mesh's: UPGRADING says so.)
- **The real editor window**, through ImGui's own Vulkan backend (`tests/collider_tool_host.cpp`, under Xvfb on lavapipe, `--screenshot-ui`): the tool's button is lit and its glyph
  is the square (not the missing-glyph box), the outline is drawn over the viewport image in the right colour. **The counts are now reproducible**: `tools/count_colour.py` (new in the review pass, with a selftest of its own)
  counts the pixels of a picture within a tolerance of a colour; on the cloud's pictures at the tip (1600x900, `--tolerance 24`, the whole picture, no region) it reads 1139 pixels of `Brand::Good` for a box, 1091 for a sphere and 818 for a box in a 2D view, and 1007 and 1174 of `Brand::Warn` for a trigger capsule and an invisible trigger volume; the same
  scene with the transform gizmo as the tool reads 2 of `Brand::Good` and 0 of `Brand::Warn`. (The pictures of the first pass were counted by a script that was not kept, at a tolerance it did not say: its 1 227, 1 076, 1 240 and 2 are not reproducible and are dropped.)
  **`collider_tool_host`'s exit 0 means only that the host did not crash and wrote its picture** (it checks no colour): the picture and `count_colour.py` are the gate. An agent LOOKED at those four
  pictures and at a composite of the gizmo over an engine render of `MainScene` (the gizmo's outline of the static Platform lies on the debug view's outline of it). What an agent saw, and no
  more: a green wireframe where the box is, small white squares on the face centres, a round handle on a sphere's right-hand edge, a capsule with its two ends and its radius handle, an amber
  volume in the sky where nothing is drawn. **Whether it looks right, feels right, or is where you expect, is yours** (step 3).
- **The review pass's own gates** (GCC 13.3 Release with WERROR, Clang 18.1.3 with WERROR, lavapipe; the record is the card's As built): the whole ctest, `tools/check.sh docs`, `replay` (the eleven pins, unmoved), `physics_bench` (unmoved), the
  corpus (identical), `tools/verify-headless-link.sh` (which had been failing at random: `grep -q` under `pipefail`, fixed and run 16 times in a row), and the mutants and the statement sweep of the new code.

## What the cloud did NOT check, and cannot

MSVC; a real GPU (lavapipe is a software rasteriser: thin lines, the handle squares and the colours were seen through it only); **any click**: a hidden window has no pointer, so hover, press and drag
ran only in the headless ImGui context (which floors the pointer to a pixel, as the real one does) and never in the editor's own `BuildUI`, whose wiring (`colliderOwnsClick`, the order of the tool and
the pick, the key `C`, the inspector's buttons) **no suite runs** (the mutation pass shows it: of eight defects in those lines, six are now held by pure functions in `editor/ViewportTool.hpp` and two - Fit's `keepDepth` argument and Play's `editing` flag - are held by nothing; items 14 and 15 of the checklist are their gate); how a drag FEELS at several
zoom levels, handle size and hit radius, the colours over real art; the second laptop; either game (neither is in the cloud); **AddressSanitizer, UBSan and `-D_GLIBCXX_ASSERTIONS` over the new code and its probes** (the card's Verification line names `tools/check.sh asan`: it was NOT run in the cloud
passes of this card, and the review found the record read as if it had; the orchestrator runs it once per integration, and valgrind's memcheck was clean on `test_collideredit`, `test_raycast` and `test_debugdraw` in the review); the new
lines in `EditorLayer::BuildUI` (the `else` branch that releases the transform gizmo is held by nothing in the cloud: item 22 below is its gate).

## The steps

### S1: the machines

Rule 6 of the E0 handoff (Rule 5 is the absolute screenshot paths), for each laptop: OS build, CPU, GPU and driver, the validation layer's version, MSVC's version, Python's.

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
the three lines `test_collideredit: <N> checks, 0 failures` (**N = 16175 on GCC and on Clang; a lower count is the suite having skipped work, and a different count is a data-dependent branch in a case, which is a finding**), `test_raycast: 547 checks, 0 failures`
(it was 28 before S22b), `test_debugdraw: 346 checks, 0 failures` (**unchanged by S22b**: the debug view's placement code moved to `core/ColliderGeometry.cpp` without a change; a failure there on
MSVC and not on the cloud is the first measurement of whether the three copies of the solver's rules, the solver's, `ColliderGeometry`'s and the debug view's, agree across compilers: stop and report it).
**`collider_tool_host` and `test_collideredit` are built with `/W4 /WX` here (`-DSUPERSONIC_WERROR=ON`): the review pass replaced their plain `std::getenv` (C4996, an error under `/WX`) with `_dupenv_s`, which no machine but yours can show works: a C4996 or any
other warning from either file is a finding.** **If `test_collideredit`'s equivalence case fails on MSVC and passes on the cloud** (a probe 0.01 outside an outline touching, or 0.01 inside not touching), that is the same finding: report the shape, the trial and the numbers; do not loosen the 0.01.

### S3: the editor checklist, by a person, on one laptop (the first four again on the second)

Build the editor (`SupersonicEngine`) in Release or Debug and run it from the repository root: `.\build-msvc\Release\SupersonicEngine.exe`. `MainScene` loads. Do each item and write down what you saw; **an
item that does not behave as its Expect line says is a finding with a screenshot (absolute path) and the item's number, never "mostly".**

1. **The tool switches on.** Click *Platform (Static)* in the hierarchy, then press `C` with the pointer over the viewport. *Expect:* the fourth toolbar button (a square, right of Scale) is orange and the other three are not;
   the transform gizmo is gone; the Gizmo Mode menu has *Collider (C)* ticked. Hover the button: its tooltip names `C` and Ctrl.
2. **The outline and the handles.** *Expect:* a green wire box exactly where the Platform's collider is (the same box as View > Debug Draw > Colliders draws: turn that on to compare, then off), and small white squares at the
   centres of faces: **on every face whose normal is more than about 15 degrees from your line of sight, front or back** (a box seen from 45 degrees shows squares on its far faces too, because the outline has no depth test), and none on a face that points
   (within 15 degrees) straight at you or straight away.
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

20. **A capsule's end dragged in past the ball (review pass).** On item 8's capsule (Radius 0.5, Height 2, Scale 1) drag the top end down, slowly, past the middle. *Expect:* the BOTTOM end does not move at any point of the drag; the top follows the pointer down
    to one radius above the bottom's cap (the capsule is then a ball of diameter 1) and STOPS there, however far the pointer goes; *Height* in the inspector never reads under 1 (twice the Radius, divided by the Y scale); bring the pointer back up
    and the top follows it again from where it stopped. Repeat with the bottom end. A capsule that is already a ball (Height 0.2, Radius 0.5): dragging an end inward changes nothing, and *Height* still reads 0.2 afterwards.
21. **A click is not an edit (review pass).** Save the scene so the title has no unsaved star. Press and release, with no movement, on: a box face, a sphere's radius handle, a capsule's end, a capsule's radius handle. *Expect:* no star appears, the Edit menu's
    undo depth does not rise, and Ctrl+Z undoes what you did BEFORE the clicks (or says nothing to undo).
22. **`C` pressed with the button down on the transform gizmo (review pass).** Press `W`, select any entity, press the left button on one of the gizmo's axis arrows and drag it; while still holding the button press `C`, then let the button go.
    *Expect:* the entity stops following the pointer when `C` is pressed and the arrow is gone; after the release the title shows the unsaved star and the Edit menu's undo depth rose by exactly ONE (the move); the next edit (a handle drag) is one more step of
    its own. Press `W`: the gizmo is back with its axes coloured (red, green, blue), **not grey**, and drags normally.

**Second laptop:** items 1, 2, 3, 7, 9 and 11 (the card's smoke pass: open the editor, press `C`, drag one face and one radius handle, walk the camera into a trigger; 9 is the trigger colour).

### S4: the real window under the validation layers, on each laptop

```powershell
$env:SUPERSONIC_COLLIDER_HOST_SELECT = "capsule"
& C:\path\to\build-msvc\tests\Release\collider_tool_host.exe --frames 30 --fixed-step --window 1600x900 --screenshot-ui C:\s22b\capsule.png
"exit $LASTEXITCODE"
$env:SUPERSONIC_COLLIDER_HOST_SELECT = "volume"; & C:\path\to\build-msvc\tests\Release\collider_tool_host.exe --frames 30 --fixed-step --window 1600x900 --screenshot-ui C:\s22b\volume.png
$env:SUPERSONIC_COLLIDER_HOST_TOOL = "transform"; & C:\path\to\build-msvc\tests\Release\collider_tool_host.exe --frames 30 --fixed-step --window 1600x900 --screenshot-ui C:\s22b\control.png
```

(Git Bash: `SUPERSONIC_COLLIDER_HOST_SELECT=capsule ./build-msvc/tests/Release/collider_tool_host.exe ...`; with the layers on, a Debug build.) Then count the outline's pixels, with the tool the review pass added (its own selftest first: `python tools/count_colour.py --selftest` must say `14 of 14 held`):

```powershell
python tools/count_colour.py C:\s22b\capsule.png --colour 242,196,79 --tolerance 24 --min 300     # a trigger capsule: Brand::Warn
python tools/count_colour.py C:\s22b\volume.png  --colour 242,196,79 --tolerance 24 --min 300     # an invisible trigger volume
python tools/count_colour.py C:\s22b\control.png --colour 109,206,118 --tolerance 24 --max 20      # the transform gizmo as the tool: no outline (Brand::Good, a solid collider's)
```

The cloud's counts (lavapipe, 1600x900) are 1139 pixels of `Brand::Good` for a box, 1091 for a sphere and 818 for a box in a 2D view, and 1007 and 1174 of `Brand::Warn` for a trigger capsule and an invisible trigger volume and, for the control, 2 of `Brand::Good` and 0 of `Brand::Warn`; a real GPU's anti-aliasing moves them by some tens of percent, so the bounds are floors and a ceiling and not the cloud's numbers. **A `count` under the floor with a picture that looks
right is a finding about the bound, not a pass or a fail: write the number down.**

**Expect:** each `exit 0` (**which means only that the host did not crash and wrote its picture: it checks no colour**) and the three counts inside their bounds; `capsule.png` shows an amber capsule outline with two end squares and a round side handle over the viewport,
`volume.png` an amber box outline where nothing is drawn, `control.png` the transform gizmo and no outline. **Look at them**: this is the draw through the real Vulkan backend on a real GPU, with the layers watching (set `VK_LAYER_VALIDATE_SYNC=1` once as well): no validation error, the glyph on the fourth button is a square and not a box with a cross.

### S5: nothing moved with the tool off, on each laptop

The tool draws only into the editor's ImGui draw list, and no pipeline, shader or pass changed, so a picture of a scene that never presses `C` must not move. Build the engine at `761d353` (the commit before S22b: `git worktree add C:\path\to\base 761d353`)
and compare on that laptop's GPU:

```powershell
python tools/fixtures.py diff --base C:\path\to\base-build\Release\SupersonicEngine.exe --new C:\path\to\build-msvc\Release\SupersonicEngine.exe
```

and again with the physics debug view drawn, which is the one picture S22b's move of the debug view's placement code could change:

```powershell
python tools/fixtures.py diff --base C:\path\to\base-build\Release\SupersonicEngine.exe --new C:\path\to\build-msvc\Release\SupersonicEngine.exe --arg=--debug-draw --arg=all
```

**Expect:** every fixture `identical`, exit 0, **in both runs** (`11 of 11 fixtures identical` each: the cloud's own two runs on lavapipe are in the card's As built; the second one was run on the cloud and was not in this file until the review pass). A line that is not `identical` is a finding: report the fixture, the differing pixels and the largest channel delta, **and against whichever Wave 0 card owns the picture** unless it is a debug-draw picture, which is S22b's: S22b moved the debug view's placement code (`ColliderGeometry`), and `--debug-draw all` pictures must be the same bits.

### S6: the replay and the pins are not touched

```powershell
pwsh tools/verify-replay.ps1 -Config Release
```

**Expect:** as before S22b: the round trip reproduces and the corrupted checkpoint is caught (S22b does not touch the tick, the hash or the recording: this is the same run as S5's handoff step on the same pins).

### S7: both games, on the machine that has them

`Raycast.cpp`, `DebugDraw.cpp` and the new `ColliderGeometry.cpp` and editor files enter `SupersonicCore` for both games by the source glob. Neither game builds the editor and neither (by the card's reading, not re-read here) calls `Raycast::PickEntity` or uses a
collider-with-centre-offset pick: build each against this engine (pin bump on a scratch branch, not committed) and run its suites. **Expect:** nothing moves; the only compile-visible changes are additive (`PickOptions`, `ColliderGeometry::`, `DebugDraw::EmitColliderOf`). Record which suites ran.

## Rows for the queue

The local testing queue (`2026-12-05-local-testing-queue.md`, on the branch `claude/beautiful-cray-qs85oy`, commit `6cf2e18`; not on `wave1/c`) says that each wave card appends its rows to its Section 8, "Wave 1", numbered W1.01 onward with the same six columns, and adds
one code to its Section 1 table in the same commit. That file is not on this branch, so it could not be edited here: **whoever joins `wave1/c` to the queue's branch pastes the block below into Section 8 (renumbering W1.nn after any rows the other Wave 1 cards
have appended), adds `| S22B | docs/planning/2026-12-06-s22b-local-handoff.md | 33 |` to the Section 1 table and adds 33 to its totals** (the "674" and the per-phase counts). The rows are written from this file only; where it does not say, the row says so. S5's rows (its own handoff,
`2026-12-05-s5-local-handoff.md`) are not here: they are that card's to write.

| Done | Where | Who | What | Expect | Source |
|---|---|---|---|---|---|
| [ ] | both | agent | W1.01 Machine record for S22b: OS build, CPU, GPU and driver, validation layer, MSVC, Python (E0 Rule 6) | Written at the head of the S22b Outcome | S22B S1 |
| [ ] | either | agent | W1.02 MSVC build of EVERY target, Release and Debug, with `-DSUPERSONIC_WERROR=ON` | 0 warnings: in particular `collider_tool_host` and `test_collideredit` build under `/W4 /WX` (the review pass replaced their `std::getenv`, C4996, with `_dupenv_s`) | S22B S2 |
| [ ] | either | agent | W1.03 `ctest` over the whole MSVC tree at the S22b tip | 82 entries (80 suites, `test_reporttext`, `test_shaderlock`); the device suites run and are not Skipped on a GPU | S22B S2 |
| [ ] | either | agent | W1.04 `test_collideredit` on MSVC | `test_collideredit: 16175 checks, 0 failures` (a lower count is skipped work, a different one a data-dependent branch: both findings); an equivalence-case failure is reported with shape, trial and numbers, never by loosening 0.01 | S22B S2 |
| [ ] | either | agent | W1.05 `test_raycast` and `test_debugdraw` on MSVC | `test_raycast: 547 checks, 0 failures`; `test_debugdraw: 346 checks, 0 failures` (unchanged by S22b; a failure there is the first cross-compiler measurement of the three copies of the solver's rules: stop and report) | S22B S2 |
| [ ] | one | eyes | W1.06 `C` switches the tool on (platform selected) | The fourth toolbar button is orange, the transform gizmo is gone, Gizmo Mode > Collider is ticked, the tooltip names `C` and Ctrl | S22B S3.1 |
| [ ] | one | eyes | W1.07 The outline and the handles on the Platform | A green wire box exactly where View > Debug Draw > Colliders draws it; squares on every face whose normal is more than about 15 degrees from the line of sight, none on one pointing at or away from you | S22B S3.2 |
| [ ] | one | eyes | W1.08 A face drag | The square lights; the face follows the pointer, the opposite face stays; Size x grows and Center x moves by half; ONE undo step, redo works, the unsaved star appears | S22B S3.3 |
| [ ] | one | eyes | W1.09 A face drag under rotation, scale and parenting | The dragged face stays under the pointer to a few pixels, the opposite face does not move, the box stays a box | S22B S3.4 |
| [ ] | one | eyes | W1.10 Snap with Ctrl | The face moves in steps of 0.25 world units (the size by 0.25 over the axis scale) | S22B S3.5 |
| [ ] | one | eyes | W1.11 A face dragged across the opposite one | The size stops at 0.01 and the opposite face stays | S22B S3.6 |
| [ ] | one | eyes | W1.12 A sphere's radius handle | A wire sphere with one round handle; Radius changes; with scale (2,1,1) the wire sphere is twice as big as Radius says and the handle follows the pointer | S22B S3.7 |
| [ ] | one | eyes | W1.13 A capsule | A wire capsule with a square at each end and a round side handle; the top moves the top only (Height grows by the distance, Center y by half); the radius handle widens it | S22B S3.8 |
| [ ] | one | eyes | W1.14 A trigger is the other colour | Amber with Is Trigger on, green off | S22B S3.9 |
| [ ] | one | eyes | W1.15 The 2D view | Looking down an axis of an unrotated box: four faces and four corner squares, no square on front or back; a corner moves two faces; none when tilted more than about 15 degrees; the squares keep their size over three zoom levels | S22B S3.10 |
| [ ] | one | eyes | W1.16 The camera inside a large trigger | The part in front, to the screen's edges, never a line from nowhere or a mirrored one | S22B S3.11 |
| [ ] | one | eyes | W1.17 An invisible trigger can be selected | Selected by a click inside its outline only while Debug Draw > Colliders is on; a click on a handle never changes the selection | S22B S3.12 |
| [ ] | one | eyes | W1.18 Switched off and shadowed | Grey outline with handles when Active is off; with a Sphere under a Box the box bright, the sphere dim, and the amber line "Not used: ..." | S22B S3.13 |
| [ ] | one | eyes | W1.19 Fit to mesh bounds and Reset center | Size and Center from the bounds; a Quad's Size z is 0.01 (and untouched in the 2D view); Reset center puts Center at 0; each one undo step | S22B S3.14 |
| [ ] | one | eyes | W1.20 Play | The outline and no squares; the box does not move when you click where a square was; Stop brings them back | S22B S3.15 |
| [ ] | one | eyes | W1.21 A hull is outline only | An outline and no squares | S22B S3.16 |
| [ ] | one | eyes | W1.22 W, E, R and C | W/E/R bring the transform gizmo back and unlight the button, C returns, none while typing in a text box | S22B S3.17 |
| [ ] | one | eyes | W1.23 The tile brush and the tool | A click on a handle drags it and paints nothing | S22B S3.18 |
| [ ] | one | eyes | W1.24 Looks | Green and amber readable on a bright floor and a dark scene, squares visible over the art; anything hard to see or hit is written down (handle 9 px, hit radius 11 px, outline 1.5 px) | S22B S3.19 |
| [ ] | one | eyes | W1.25 A capsule's end dragged in past the ball (review pass) | The other end never moves; the dragged end stops one ball's diameter from it and holds there; Height never reads under twice the Radius over the Y scale; back out it follows again; a capsule already a ball is unchanged and keeps its Height | S22B S3.20 |
| [ ] | one | eyes | W1.26 A click is not an edit (review pass) | After clicks with no movement on a face, a radius handle, a capsule end: no unsaved star, the undo depth does not rise | S22B S3.21 |
| [ ] | one | eyes | W1.27 `C` pressed with the button down on the transform gizmo (review pass) | The move stops, ONE undo step after the release with the star, the next handle drag its own step, and on `W` the gizmo's axes are coloured and not grey | S22B S3.22 |
| [ ] | both | agent | W1.28 `collider_tool_host` pictures under the validation layers (also with `VK_LAYER_VALIDATE_SYNC=1`) and `tools/count_colour.py` (`--selftest` first) | Each `exit 0` (no crash only), no validation error, the glyph on the fourth button a square; capsule and volume counts of `Brand::Warn` at or above 300, the control's `Brand::Good` at or under 20 (the cloud: 1139 pixels of `Brand::Good` for a box, 1091 for a sphere and 818 for a box in a 2D view, and 1007 and 1174 of `Brand::Warn` for a trigger capsule and an invisible trigger volume; control 2 of `Brand::Good` and 0 of `Brand::Warn`); looked at | S22B S4 |
| [ ] | both | agent | W1.29 `tools/fixtures.py diff` against the engine at `761d353`, flags off | 11 of 11 identical, exit 0; a difference is reported against the Wave 0 card that owns the picture | S22B S5 |
| [ ] | both | agent | W1.30 The same with `--arg=--debug-draw --arg=all` | 11 of 11 identical, exit 0; a difference here is S22b's (the debug view's placement code moved) | S22B S5 |
| [ ] | one | agent | W1.31 `verify-replay.ps1 -Config Release` | The round trip reproduces and the corrupted checkpoint is caught: S22b does not touch the tick, the hash or the recording | S22B S6 |
| [ ] | PC | agent | W1.32 Both games against this engine (a pin bump on a scratch branch, not committed) | Nothing moves; the compile-visible changes are additive (`PickOptions`, `ColliderGeometry::`, `DebugDraw::EmitColliderOf`, `ViewportToolRules::ReleaseTransformGizmo`); record which suites ran | S22B S7 |
| [ ] | second laptop | eyes | W1.33 The card's smoke pass on the other laptop: items 1, 2, 3, 7, 9 and 11 | As their rows (W1.06, W1.07, W1.08, W1.12, W1.14, W1.16) | S22B S3 |

## Outcome

*(empty: to be written by whoever runs this, on the branch `local-verification-s22b`)*

# Local verification handoff: the physics debug view (S22a), 28 November 2026

**Read this first if you are the agent asked to verify S22a on the owner's laptops.**
It says what S22a is, what the cloud session has and has not checked, and what to run, in order, with the
result each step should give *written down before it runs*. It is the sixth document of this kind, after
[2026-11-11-local-verification-handoff.md](2026-11-11-local-verification-handoff.md),
[2026-11-28-e0-local-handoff.md](2026-11-28-e0-local-handoff.md),
[2026-11-28-f8-local-handoff.md](2026-11-28-f8-local-handoff.md),
[2026-11-28-f13-local-handoff.md](2026-11-28-f13-local-handoff.md) and
[2026-11-28-s28-local-handoff.md](2026-11-28-s28-local-handoff.md), and it points back to them for what they
already say (the rules, the machine record, the Smart App Control and `pwsh` surprises, absolute screenshot paths)
instead of repeating it. Read the Rules of the E0 handoff once.

The work is the "One laptop", "Both laptops" and "Eyes" legs of the verification of card
[S22a](2026-11-27-plan/cards/S22a.md) in the [detailed plan](2026-11-27-detailed-plan.md), and the tracker row for S22a
stays "in review" until this document's Outcome is in. The branch is `lane/b`, which carries X2, F8, F13, S4 and S28
beneath it. **The code to verify is `@@FIX@@`** (the S22a commits are `882c994` the primitives, the overlay list and the
shape pipelines, `db70cbd` the emitter, the flag, the app and editor wiring and the validation probes, the documents after
it, and `@@FIX@@`, the review fix pass: the held contacts fed on every tick, a hull or a heightfield refused whole at the ceiling,
`DrawFrame` clearing the shapes of a frame it does not draw, and the stronger solver-agreement cases, which are what the
counts below are of). Wherever this document says `@@FIX@@` it means that code; if the branch has moved on, check
out `@@FIX@@` itself. Nothing has been pushed to `main`, no tag exists, no game has moved its pin.

**What is NOT in this card, on purpose:** the script plugin ABI's debug block (`SupersonicScriptDebug`, the tick layer the app
would own and append to the frame, `setDepthTested`). The plan lists it under "later still, in no wave" and the ABI header's
table of minors agrees; it waits for the minor that carries it. Nothing here needs a plugin.

Like the other records in this directory it is a dated snapshot: do not edit the sections above
[Outcome](#outcome) to match what you find. Append to Outcome, on a new branch, `local-verification-s22a`, and not to
`main`.

## Rules

1. **A failing check is a finding, not an obstacle.** Do not weaken a test, widen a tolerance, delete an assertion, mark
   something Skipped or re-record anything. `test_debugdraw` holds the picture to the solver (a probe 0.01 outside a drawn
   face must touch nothing and one 0.01 inside must touch, in a real physics step) and `test_gpupass` holds the overlay's
   pixels to colours worked out by hand. **A solver-agreement failure on MSVC is the most interesting thing this document
   can find**: the drawing repeats the solver's placement rules, and a platform whose float operations differ would show it
   here first. Report the case, the face and the numbers; do not loosen the 0.01.
2. **The expectation for every step is written down before it runs.** A result that differs from it is reported, not
   explained away.
3. **Commits are the owner's:** author and committer `IvanCvetanovic <icvetanovic99@gmail.com>`. Do not push to `main`, do
   not tag, do not bump a game's engine pin, do not edit a game's `CLAUDE.md` or `DEVLOG.md`. Commit what you record on
   `local-verification-s22a` only.
4. **Run each executable once** where Smart App Control may refuse it (E0 handoff, Rule 4). `Not Run` is the machine:
   report it as that, with the exit code.
5. **Record the machine** as in Rule 6 of the E0 handoff, for each laptop, and add the validation layer version.
6. **Use absolute paths** for anything written to disk, and run from the repository root: asset and shader paths resolve
   against the working directory.
7. **No `.spv` changed.** `git status -- assets/shaders` and `git diff --name-only -- assets/shaders` must be empty after
   every build you make; if a build on the laptop rewrites a blob, that is the SDK's compiler and not this card's (the plan's
   rule: blobs are built once, on the PC, with the pinned SDK).

## What S22a is

The physics world, made visible. Opt-in, and nowhere the simulation or a scene can see it.

- **`--debug-draw colliders,joints,contacts|all`** (and the editor's View > Debug Draw menu, bound to a `DebugDrawSettings`
  object in the registry's context): every collider outlined as the solver collides with it (coloured by class), joint anchors,
  a hinge's axis, limits and current angle, a Distance joint's strain, and the last tick's contacts as arrows along their
  normals. Drawn through opaque geometry by default. `src/core/DebugDraw.hpp`.
- **`WorldShapes`** gained `AddSphere`, `AddCapsule`, `AddOrientedBox`, `AddArc`, `AddArrow`, `AddCross`, a last
  `WorldShapePass` parameter on every `Add*`, and an OVERLAY list drawn after the depth-tested one by a second pipeline with the
  depth test off (the same two shader blobs). Both lists share one ceiling, and `Append`.
- **The renderer:** `WorldShapePipelineOptions` builds BOTH shape pipelines (so the compact scene set cannot be dropped from
  one of them), `VulkanPipelineOptions::depthTest` (trailing, default on), `VulkanBuffer::UploadData` with an offset.
- **Two corrections:** `WorldShapes::Clear()` now resets `DroppedVertices()`, and the editor's `Contacts: N` no longer keeps the
  last Play frame's number after Stop.
- **A `[DebugDraw]` block** at the end of a `--frames` run with a switch on, and `tests/smoke/debugdraw_30hz.scene`, a 30 Hz scene
  with a trigger overlap on every tick, which `tools/check.sh validation` draws at 60 frames a second to show that the contact
  view does not blink on the frames that run no tick.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe 25.2.8 (Vulkan 1.4.318, a software device) under
Xvfb, validation layer 1.3.275, two jobs on a shared 4-CPU box:

- **Build:** every target, `-Wall -Wextra -Werror`: no warning, no error. **All 73 ctest entries pass** (72 suites and
  `test_reporttext`, which found a JDK) under `xvfb-run -a` with `SUPERSONIC_REQUIRE_DEVICE=1`.
- **Check counts** (the three CPU suites; the device suites per setting, validation-ON tree, `SUPERSONIC_REQUIRE_VALIDATION=1`,
  each printing `validation: active, 0 error(s) reported`):

  | Setting | `test_device` | `test_gpupass` |
  |---|---|---|
  | default (instance 1.2, full scene set) | 86 checks, 0 failures | 458 checks, 0 failures |
  | `SUPERSONIC_TEST_VULKAN_1_0=1` | 86, 0 | 458, 0 |
  | `SUPERSONIC_TEST_COMPACT_SCENE=1` | 86, 0 | 456, 0 (no lit surface in the compact set: two fewer) |
  | `VK_LAYER_VALIDATE_SYNC=1` | 86, 0 | 458, 0 |

  Without the layers (the Release tree) the same suites are 87 and 457. `test_worldshapes` 988, `test_debugdraw` 343 and
  `test_launchoptions` 265 checks, 0 failures. (At `db70cbd` they were 978, 277 and `test_gpupass` 454 with the layers: the fix
  pass added cases to the first three and four checks to `test_gpupass`, one case that resizes the hidden window and calls the real
  `DrawFrame`.)
- **`tools/check.sh validation` exits 0** at `@@FIX@@` (run end to end on the working tree that became it; at `db70cbd` the `AllPasses` leg
  was added after the run and was run on its own), with its controls holding, including the new ones: the engine with
  `--debug-draw all` on `MainScene`, plain and with synchronization validation, printed the clean-exit line and a `[DebugDraw]`
  block with 108 collider lines, wrote the same picture twice and a DIFFERENT one from the run without the flag; the 30 Hz scene
  drew contact lines on 119 of 120 frames. The `verify-frames.sh --require-validation --engine-arg --debug-draw --engine-arg all`
  leg on `AllPasses` passes. A hull-heavy scene made for the occasion (240 hull colliders and a floor: 2892 collider lines,
  1160 contact lines a frame) runs clean under the layers with synchronization validation and writes the same picture with and
  without it.
- **The solver-agreement cases and their mutants.** Eighteen mutants of the emitter were each caught by the suite that pins them at
  `db70cbd` (the box without its `center`, a sphere from the first column, a capsule radius from one lateral scale, a hull without the
  world matrix, a heightfield with a per-axis scale, a joint anchor not through the basis, a held list that appends, and eleven more:
  see the ledger); a review then found that the list had claimed "an unscaled joint anchor" and that mutant was NOT caught, and that a
  heightfield drawn at the wrong SCALE passed too (the only probe was a flat field over the vertex nearest the origin). The fix pass
  closes both, and adds the connected end of a hinge between two bodies, a contact point for every kind of collider, a hull or
  heightfield cut off at the ceiling and the app's held-list wiring; each is shown to fail against the mutant it is for (the ledger
  lists them). One mutant is equivalent and uncaught on purpose: dropping `registry.valid()` from `ContactPoint`, because in EnTT 3.13
  `try_get` on a destroyed or recycled handle already answers null. A view that draws from the frame's contact list instead of the
  held one gets 60 of 120 on the 30 Hz scene where 118 are required, so that probe can fail. An overlay pipeline built without the
  device's scene-set choice fails the source guard in `test_debugdraw` and, under `SUPERSONIC_TEST_COMPACT_SCENE=1`, the renderer's own
  check inside `test_gpupass`.
- **Pictures with the flag off:** `tools/fixtures.py diff` of the engine at `7e72729` against this one: `11 of 11 fixtures identical`
  (lavapipe, both Release, no layers).
- **Determinism:** `tools/verify-replay.sh` reproduces 180 of 180 ticks and catches the corrupted checkpoint at tick 180, with
  checkpoints `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` (unmoved from S4's); a recording made with
  `--debug-draw all` replays 180 of 180 with the flag and without it; `test_determinism` 186 checks, unedited; `physics_bench`
  checksums `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa`, equal to before.
- **ASan and UBSan:** the CPU suites (`test_worldshapes`, `test_debugdraw`, `test_launchoptions`, `test_determinism`, `test_physics`,
  `test_joints`, `test_speed`, `test_gameruntime`) report nothing; `test_device` and `test_gpupass` report only Mesa's 112 bytes in 2
  allocations, which the unmodified base commit shows too (the F8 handoff's "Known, not caused by F8").
- **No `.spv` changed:** `git status -- assets/shaders` was empty after every build, and `tools/check.sh shaders` (no `glslc` on the
  box, so it checked the declared sources only) passes.

**Not checked here, and so your list:** MSVC (`/W4 /WX` has not seen the new headers or the three suites), a real GPU (a
depth test that is off is different hardware on the Radeon 780M and the RTX 3060), the compact scene set on a GPU that is really
short of storage buffers (the cloud asks for it with a switch and lavapipe builds the layout, but no device refuses it), a
hull-heavy scene through the validation layers (MainScene and AllPasses have four colliders each), the palette and the look (eyes),
and both games' suites against this engine.

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| MSVC `/W4 /WX` build, Debug and Release, of `src/core/DebugDraw.cpp`, `src/core/WorldShapes.cpp`, the three renderer files and the four suites | zero warnings | GCC `-Wall -Wextra -Werror` is clean; MSVC has not seen them |
| `test_worldshapes`, `test_debugdraw`, `test_launchoptions`, Release and Debug | exit 0; `988`, `343` and `265` checks, 0 failures | pure arithmetic and the solver; the same on every platform if the claim holds |
| `test_device`, `test_gpupass` on each GPU, default settings | exit 0; `test_device` 86 and `test_gpupass` 458 checks with the layers loaded (87 and 457 without them) | the overlay case adds 7 checks to `test_gpupass`, the frame-that-is-not-drawn case 4, the offset upload 12 to `test_device` |
| The same with `SUPERSONIC_TEST_COMPACT_SCENE=1` and with `SUPERSONIC_TEST_VULKAN_1_0=1` | exit 0, as above (`test_gpupass` two checks fewer under the compact set, as for F8) | both shape pipelines are built with the device's scene-set choice |
| Validation layers on (Debug tree), `VK_LAYER_VALIDATE_SYNC=1`, `--debug-draw all` on `MainScene` and `AllPasses`, plain and `--compact-scene` | exit 0, `[Engine] Clean exit with validation active.`, 0 validation errors | the second pipeline, the two-list upload and the offset bind are GPU work |
| `--debug-draw all` twice, same machine | the same PNG byte for byte; a different PNG from the run without the flag | repeatable, and the flag changes the picture |
| `tools/fixtures.py diff --base <engine at 7e72729> --new <this engine>` with the flag off | `11 of 11 fixtures identical`, exit 0 | nothing draws differently unless asked |
| `tests/smoke/debugdraw_30hz.scene` with `--debug-draw contacts`, 120 frames at 60 fps | `Frames with contact lines: 119 of 120` (at least 118) | the view holds the last tick's contacts through the frames that run none |
| Record with `--debug-draw all`, replay without it (and with it) | `180 of 180` ticks both ways | the view is outside the hash |

## The checklist

Absolute paths for anything written to disk. PowerShell shown; the E0 handoff has the fallbacks when a generator, `pwsh` or
`bash` differs on the PC.

### S1: the machines

Rule 5. For each laptop: OS build, CPU, GPU and driver version, the validation layer's version, MSVC's version, Python's.

### S2: MSVC, once (either laptop)

```powershell
cmake -S C:\path\to\engine -B C:\path\to\build-msvc -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build C:\path\to\build-msvc --config Release --parallel
cmake --build C:\path\to\build-msvc --config Debug --parallel
ctest --test-dir C:\path\to\build-msvc -C Release --output-on-failure
ctest --test-dir C:\path\to\build-msvc -C Debug --output-on-failure
```

**Expect:** both builds with 0 warnings; the 73 ctest entries (72 suites and `test_reporttext`) green in both configurations, with
the two `device` suites running (not Skipped) on a machine with a GPU. Then the three suites by name, for their last line:

```powershell
foreach ($t in "test_worldshapes","test_debugdraw","test_launchoptions") { & "C:\path\to\build-msvc\tests\Release\$t.exe" | Select-Object -Last 1 }
```

**Expect:** `test_worldshapes: 988 checks, 0 failures`, `test_debugdraw: 343 checks, 0 failures`, `test_launchoptions: 265 checks, 0 failures`. **A different count** is reported with the case that failed. **If a `test_debugdraw` case about a
solver (a box, a sphere, a capsule, a hull or a heightfield) fails on MSVC and passes on the cloud, stop and report it before
anything else**: it is the first measurement of whether the emitter's copy of the solver's rules holds across compilers.

### S3: both laptops, the device suites and the layers

With the Vulkan SDK's layers installed and a Debug build (the layers load on Debug by default):

```powershell
$env:SUPERSONIC_REQUIRE_DEVICE = "1"; $env:SUPERSONIC_REQUIRE_VALIDATION = "1"
ctest --test-dir C:\path\to\build-msvc -C Debug -L device --output-on-failure
$env:VK_LAYER_VALIDATE_SYNC = "1"
ctest --test-dir C:\path\to\build-msvc -C Debug -L device --output-on-failure
Remove-Item Env:VK_LAYER_VALIDATE_SYNC
$env:SUPERSONIC_TEST_COMPACT_SCENE = "1"
ctest --test-dir C:\path\to\build-msvc -C Debug -L device --output-on-failure
Remove-Item Env:SUPERSONIC_TEST_COMPACT_SCENE
```

**Expect:** every run exit 0, each suite printing `validation: active, 0 error(s) reported`, `test_device` 86 and `test_gpupass` 458 checks with the layers loaded (87 and 457 without them) (two checks fewer in
`test_gpupass` under the compact set). The overlay case is the first thing that draws a line with the depth test off on
a real GPU: **if it fails, the message says how many green pixels the band held** (at least 24 where an overlay line crosses an
opaque quad, none where a depth-tested one does). Report the count and the GPU. The other new case resizes the suite's hidden window
and calls the real `DrawFrame`: **if the line `test_gpupass: the not-drawn-frame case NOT CHECKED here` is printed, the window
system raised no resize for a hidden window** (the count is then three lower); say so, and which. If it is checked and fails, the
message names how many shape vertices a frame that was not drawn left behind.

### S4: the engine with the view on, under the layers, on each laptop

```powershell
$env:VK_LAYER_VALIDATE_SYNC = "1"
foreach ($scene in "assets/scenes/MainScene.scene","assets/scenes/AllPasses.scene") {
  & C:\path\to\build-msvc\Debug\SupersonicEngine.exe --hidden --frames 60 --fixed-step --window 1280x720 --scene $scene --debug-draw all --screenshot C:\ddraw\$(Split-Path $scene -Leaf).png
  "exit $LASTEXITCODE"
}
& C:\path\to\build-msvc\Debug\SupersonicEngine.exe --hidden --frames 60 --fixed-step --window 1280x720 --compact-scene --scene assets/scenes/MainScene.scene --debug-draw all --screenshot C:\ddraw\compact.png
"exit $LASTEXITCODE"
```

**Expect:** each `exit 0`, each log ending `[Engine] Clean exit with validation active.` with a `[DebugDraw]` block whose
`Collider lines` row is not zero (**MainScene 108 and AllPasses 108**, both measured on the cloud: the two scenes carry the same four colliders) and no `ERROR` validation line. The `--compact-scene`
run is **the one device check the card asks for beyond the others**: the overlay pipeline built with the compact scene set, on a
GPU, with the layers watching. **Then the same command a second time** and `fc.exe /b` on the two PNGs: **identical**; and the run
without `--debug-draw`: **different**.

### S5: the flag-off pictures, on each laptop

Build the engine at `7e72729` (the commit before S22a: `git worktree add C:\path\to\base 7e72729`, configure and build Release
there) and compare it with this one on that laptop's own GPU:

```powershell
python tools/fixtures.py diff --base C:\path\to\base-build\Release\SupersonicEngine.exe --new C:\path\to\build-msvc\Release\SupersonicEngine.exe
```

**Expect:** eleven `identical` lines, then `11 of 11 fixtures identical`, exit 0. This is the acceptance run F13 kept for the
first picture-neutral change. **A line that is not `identical`** is a finding: the overlay's second pipeline, an empty overlay
list or the new draw order changed a pixel of a scene that never asks for it. Report the fixture, the differing pixels, the box and
the largest channel delta.

### S6: the zero-tick smoke on the real GPUs

```powershell
& C:\path\to\build-msvc\Release\SupersonicEngine.exe --hidden --frames 120 --fixed-step --window 640x360 --scene tests/smoke/debugdraw_30hz.scene --debug-draw contacts
```

**Expect:** a `[DebugDraw]` block ending `Frames with contact lines: 119 of 120` (118 is the floor). A lower number is the view
blinking on a frame that ran no tick: report it.

### S7: the replay is not touched by the view

```powershell
$e = "C:\path\to\build-msvc\Release\SupersonicEngine.exe"
& $e --hidden --frames 180 --fixed-step --scene assets/scenes/MainScene.scene --record C:\ddraw\s.replay --debug-draw all
& $e --hidden --frames 180 --fixed-step --scene assets/scenes/MainScene.scene --replay C:\ddraw\s.replay
& $e --hidden --frames 180 --fixed-step --scene assets/scenes/MainScene.scene --replay C:\ddraw\s.replay --debug-draw all
```

**Expect:** all three exit 0 with the replay reproducing (the run prints no divergence). And `pwsh tools/verify-replay.ps1` as
usual: reproduces, and the corrupted checkpoint is caught.

### S8: a hull-heavy scene, and your eyes

Magic Portals builds convex-hull colliders from prism files and hinge joints. With a build of that game against this engine
(it forwards unknown flags to `LaunchOptions::Parse`), on one level with a seesaw, crates and a hull floor:

```powershell
& C:\path\to\mp\build\MagicPortals.exe --level <the id of a level with a seesaw and crates> --hidden --frames 120 --fixed-step --window 1920x1080 --debug-draw colliders,joints --screenshot C:\ddraw\mp.png
```

(`--level <id>` is the game's own flag, `game/main.cpp:740`; the engine's flags are forwarded as they are.)

**Expect:** exit 0; a `[DebugDraw]` block whose `Collider lines` median is **at least 8,730** (about 970 hull colliders, and a convex hull has at
least nine edges: a triangular prism's; the hull-heavy scene made on the cloud, 240 cube hulls and a floor, drew 2,892 lines, about 12 a hull) and well
under the buffer's ceiling of 131,072 lines, so **no `Dropped vertices` row** (a row that is there means the view hit the ceiling and
dropped whole colliders: report the number); and with the layers on 0 validation errors.
**Fallback** if the game does not build against this engine yet: the same numbers from the engine alone, on any scene with a few
hundred `ConvexHullCollider` entities (`"ConvexHullCollider": {"Primitive": "Cube", ...}`, the format of `tests/smoke/debugdraw_30hz.scene`'s
`BoxCollider` beside it): `Collider lines` is 12 a cube hull and 12 a box collider, the cloud's 320-cube scene printed 3,852, and there is
no `Dropped vertices` row. Report which you ran. **Then look at the picture, at the desktop size and at a phone-sized window (`--window 900x405`)**
and answer, each yes or no: are the colour classes readable over the art (under `DisplayEncoded` the same numbers come out brighter
than under `LinearHdr`); is a 1-pixel line visible at 1080p; does a contact arrow sit where the touch is (with `contacts` on, in a
level being played); do the hinge limit arcs look right (the arc is drawn from the other end's reference, so a door hinged to the
world shows its own angle). Nobody but the owner marks an eyes item verified.

### S8b: the editor wiring (eyes, on each laptop)

Nothing in the suites reaches the editor's menu or its statistics panel (`SupersonicApp::Run` and `EditorLayer::BuildUI` need a
window). With the editor, from the repository root, a Release build:

```powershell
& C:\path\to\build-msvc\Release\SupersonicEngine.exe --scene assets/scenes/MainScene.scene
```

Look, in this order, and answer each yes or no. The scene opens in edit mode, so there are colliders and no contacts yet.
1. **View > Debug Draw** lists Colliders, Joints, Contacts (last tick) and, below a separator, Through geometry (checked). Nothing is drawn.
2. Tick **Colliders**: outlines appear on the four collider entities, through the meshes. In the *Engine Statistics* panel a row
   `108 debug lines, 0 dropped` appears (it is one frame behind the menu; it is absent while every item is off). Untick it: the outlines
   and the row go.
3. Untick **Through geometry** with Colliders on: the outlines are hidden where a mesh is in front of them.
4. Press **Play** with **Contacts** on: contact arrows appear where bodies touch and the panel's `Contacts: N` is not 0. Press **Pause**
   (the simulation stops): the arrows stay (the frozen last tick) and do not flicker. Untick Contacts while paused, tick it again: **the
   same arrows come back, not an older set** (the held list is fed every tick, whatever the switch says).
5. Press **Stop**: the arrows are gone at once or within a frame, and `Contacts: 0` follows within a frame (it reads the old number for
   one more frame, as the ledger says).
6. Drag the window's edge while Colliders is on, a few times: the outlines never look doubled or brighter for a frame (a frame that is not
   drawn used to leave its shapes for the next one).

**Expect:** yes to all six. Nobody but the owner marks an eyes item verified. **Fallback** if the editor cannot be started where you are
(no display): none of this can be checked headless (the menu and the panel row are drawn by `EditorLayer::BuildUI`); write "not run: no
display" in the Outcome, and run S4, which draws the same lines without the editor.

### S9: the games' suites

Run each game's suites at its own pin first and then with this engine, as in the E0 handoff. S22a changes nothing either game calls,
so **the expectation is that no suite moves**. Magic Portals: at least `test_mp_hinge`, `test_mp_timebase` and `test_mp_player`
(they step the engine's solver), and the suites that draw through `ScreenOverlay`; Penumbra: `test_pn_all`. A suite that moves is a
finding.

### S10: the record

Write down: the machines (Rule 5); the commands you ran, verbatim; which of them the machine rather than the code prevented; every
count of S2 and S3; the two PNG md5s of S4; the `11 of 11` line of S5 on each laptop; the line of S6; the three exit codes of S7; and
the answers of S8.

## Owner decisions this document does not make

- **The palette.** Static is a cool grey, awake green, asleep blue, kinematic orange, trigger yellow, joints cyan (red when broken),
  contacts magenta, every channel at most 0.8. They are a readable first set, not a choice. Edit `DebugDrawPalette` in
  `src/core/DebugDraw.hpp`, or say what you want.
- **Through geometry by default?** Default: yes (`DebugDrawSettings::throughGeometry`), because an outline is wanted where geometry
  hides it, in 3D (a collider coincides with its own mesh's surface) and for opaque 2D quads. No measurement shows that either live
  game needs it: their 2D art is blended quads, which write no depth. `WorldShapes`' own default stays depth-tested.
- **Should the flag exist in shipped builds?** Default: yes, always parsed, zero cost when off. Both games already hide their own dev
  flags behind a build switch (Magic Portals' `MAGICPORTALS_DEV_TOOLS`) and can filter this one the same way.
- **Draw at the interpolated pose the frame shows (default) or at the last tick's pose the solver used?** They differ only between
  ticks on a display faster than the tick.
- **Draw the shapes the world QUERIES test?** (`Raycast` and `OverlapSphere` treat a capsule as its bounding box.) Default: no; a later
  card makes the queries exact, and a game can wrap a query in `AddSphere` itself.
- **Should the editor's `Contacts: N` use the held last-tick list?** Default: no, it keeps its frame-cumulative meaning, which reads 0
  on a frame that ran no tick.
- **The script ABI block.** Carry it now or only with the ABI minor that owns it? Default: with that minor; this card ships without it.

## Outcome

Empty until the verification above has run. Append here, on `local-verification-s22a`: the machines, then for each step S2 to S9
passed, failed or not run, with the exact numbers, surprises first.

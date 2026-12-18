# Local verification handoff: 2D camera (S16, steps 1 to 6), 18 December 2026

**Read this first if you are the agent asked to verify S16 on the owner's PC and laptops.**
It says what S16 changed, what the cloud session has and has not checked, what it could not implement or test at all, and what to run, in order, with the result each step should give
written down *before* the run. It is a document of the same kind as the others in this directory ([2026-12-13-s14-local-handoff.md](2026-12-13-s14-local-handoff.md),
[2026-12-18-s15-local-handoff.md](2026-12-18-s15-local-handoff.md), [2026-12-12-s13-local-handoff.md](2026-12-12-s13-local-handoff.md), [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) and the ones they list).
Their Rules and recipes apply here unchanged and are not repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you can find; run each executable once
(Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S16](2026-11-27-plan/cards/S16.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 3 lane A, on branch `wave3/a`, on top of S15 (`18cc389`).
All six steps of the item are built. **Nobody has looked at any of it on a real screen: the cloud has no GPU, no eyes and no second machine, and everything below that says "look", "feel" or "drag" is the part that is yours.**
The commits:

| Commit | What |
|---|---|
| `48891fa` | the card |
| `0064221` | steps 1 to 3: `CameraFollowComponent`, `CameraFollowSystem` and the pure functions of `namespace CameraFollow` (the three follow models, the dead zone, the look-ahead, the bounds read through `ViewportInfo`, the zoom, trauma); the rig's statement in the `commands` step; the state hash's rig block |
| `a44b572` | step 4: `CameraPresentation::{Make, PickingCamera, PixelStep, ApplyParallax, RestoreParallax}` and `ParallaxComponent`, called where `SupersonicApp::Run` picks the render camera (fit, shake, pixel snap, parallax); `EditorLayer::pickingCamera` |
| `841de51` | step 5: the scene keys `CameraFollow` and `Parallax` (`CameraRigCodec`), the Inspector's two sections and Add Component entries (`CameraRigInspector`), the viewport overlay (`CameraRigGizmo` over the pure rectangles of `CameraRigOverlay`) |
| `dd025a6` | step 6: the script ABI's camera block (`ctx->camera`, **14.14**, `ScriptCameraBlock`), the sample `CameraDemoScript`, the scene `assets/scenes/CameraFollowDemo.scene` you will look at, and its replay pin `PIN_CAMERAFOLLOWDEMO` in `tools/check.sh` |
| `9f1977d`, `9be7345` | the cases the mutation pass and the statement sweep asked for (no source change) |
| `2ff437b` | the mutants: sixteen patches, the sweep's tools and results, and a README |
| the commit of this file | the card's As built, the tracker row, ARCHITECTURE 5c, the README, UPGRADING's Verified lines and this file |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the other records in this directory this is a dated snapshot: append your results to the
Outcome at the foot, on a branch (`local-verification-s16`), and do not edit the sections above it.

## What S16 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has four S16 entries (step 6, step 5, step 4, and steps 1 to 3, newest first). In short:

- **Neither live game is expected to adopt it.** Penumbra and Magic Portals each own a parity-bound camera (`game/sim/Camera.cpp`, `CameraRig`). **Their repositories are not on the cloud box, so no game suite was run**
  (Penumbra pin `1a05128`, Magic Portals pin `1fc77be`). Nothing a game does moves unless it adds the component: the system's loop is over `CameraFollowComponent`, the hash folds nothing for an entity without one, and a
  camera with no rig is drawn as it is (the copy `CameraPresentation::Make` makes is the camera). The one change a game can see without adding anything is the **script ABI minor, 11 to 14 on this branch** (V8).
- **A camera that has a `CameraFollowComponent` is moved by the simulation.** In the `commands` step's block, after every script and queued spawn or destroy and before the events end and the interpolation captures, under the same
  world-time gate as the scripts (a held tick passes no world time and so moves no camera): `Instant`, `Lag` (a half-life) or `Damped` (the exact critically damped spring, the same whatever the step); a dead zone taken about the camera
  WITHOUT its look-ahead; a look-ahead from the target's velocity or the sign of its `scale.x`; bounds that read the view's shape from `ViewportInfo` (replay-restored, never `CameraComponent::aspect`) and the NEW zoom; a zoom with limits; trauma.
  It writes `CameraComponent::position.xy` and `orthoHeight`, mirrors xy into a ROOT camera's transform, and adds `InterpolatedCameraComponent` when it is missing so the picture is smooth at any frame rate.
- **What is drawn is a copy.** Fit (`None`, `Integer`, `Contain`), shake (along the camera's own right and up) and pixel snap (the last word) are made on a COPY of the camera where the app picks the render camera; `CameraComponent` is never
  written by them, and `Raycast::ScreenPointToRay` includes the shake only for a camera that set `shakeAffectsPicking`. Parallax shifts the world matrices of a layer and its subtree for one `DrawFrame` and puts them back bit for bit.
- **Scene data and editor:** two new keys, `CameraFollow` and `Parallax`, written only on an entity that has the component (every existing scene is unchanged byte for byte); the Inspector has a section for each and an Add Component entry; the
  viewport draws the dead zone, the bounds, the view's footprint and the target for the selected camera.
- **Script access:** `ctx->camera` (`shake`, `setTarget`, `setZoom`, `cut`; token 0 is the primary camera). **The ABI number is 14.14**, taken in this lane's tree where 14.12 (S18) and 14.13 (X6) do not exist: the history table and `test_scriptabi`'s
  `kSlotsByMinor` have placeholder rows for those two, and the integration orders the pointers (V8).

**Values that moved on purpose: none.** `MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after, `TimeStutter` `6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`, `RandomWalk`
`f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`, `SignalDemo` `6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`, the bench's four checksums, the corpus (29 lines), `kCanonical` and the other golden
tables and the speed counts are as they were. **A new pin was ADDED** (never re-pinned): `CameraFollowDemo`, as a packaged game (the headless run is the same number),
`0:b086263be8971b01,60:a7b1991c1bbadc19,120:6f790cded9ba06e6,180:5ec126fd8a1d1939`, in `tools/check.sh` as `PIN_CAMERAFOLLOWDEMO`. **An editor-mode windowed recording of the same scene records DIFFERENT checkpoints from tick 60** (its `ViewportInfo` is the
editor's viewport panel, not `--window`, and the bounds read it); it reproduces itself and is not a finding (V9).

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb unless a line says otherwise, at the tip that carries this file unless a row names a commit. Nothing under `src/` changed after `dd025a6` except one comment (the debug view's place in `CameraPresentation.hpp`, corrected on the last pass: a comment, no code); the build, the whole-tree ctest, the corpus, the fixtures diff and the speed check below were all run AFTER that edit, on the rebuilt tree. The replay, headless, frames and options steps ran just before it, on the same code.
Every log is in `/home/user/w3-evidence/S16/` on the cloud box and is not in git.

| Gate | What it showed |
|---|---|
| A WERROR build of every target, GCC 13.3, Release | exit 0, no warning |
| `ctest --test-dir build-check/release`, `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1` under `xvfb-run -a` | 94 of 94 passed (92 suites, `test_reporttext`, `test_shaderlock`); `test_inputmap` (no comma-decimal locale) and `test_hotreload` (the cloud runs as root) Skipped by design. **`test_scriptabi` was run alone** (see the table below) |
| The touched suites' last lines | `test_camera2d` 546, `test_camerarig` 233, `test_scriptabi` 1109, `test_scripts` 318 (229 without `GameScripts`), `test_simdriver` 1964 (1950 without it), `test_serialize` 1217, `test_undo` 410, every one with no failure |
| `tools/check.sh docs` | exit 0 (counts, the badge, the Testing table, every path a doc names, the shader pin, the golden tables, the tick's twenty step names) |
| `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` | exit 0 in 15 minutes. Every pin unmoved (MainScene `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`, TimeStutter, RandomWalk, SignalDemo as before), the NEW pin of `CameraFollowDemo.scene` (`0:b086263be8971b01,60:a7b1991c1bbadc19,120:6f790cded9ba06e6,180:5ec126fd8a1d1939`, added to `tools/check.sh` as `PIN_CAMERAFOLLOWDEMO`, a pin ADDED and none moved) reproduced with both corrupted-checkpoint controls caught, the parented and interpolated corpus worlds, the hold probe, the seed probe with its controls and the stall guard: 12 "Replay reproduces" blocks. A pin recorded as a packaged game, which is what the headless host also reproduces: a recording of the demo made in the EDITOR window differs from tick 60 (the view is the viewport panel's), see V9 |
| `tools/check.sh headless` | exit 0 in 23 seconds: the four pins through `SupersonicHeadless` (17 reproduce blocks with both controls), the two-process leg (251 polls, nothing written beside the plugin), the exit-code table with its controls, and the link check with every control held |
| `tools/check.sh frames`, `options` | `frames` exit 0 (90 seconds: the activation, failed-start, startup-path, no-audio and UI-font checks with every control held), `options` exit 0 (15 minutes: tests and plugin OFF, `SupersonicHeadless` there, and a game's view of the engine: the subproject probe and its controls) |
| `tools/check.sh corpus` against the Wave 1 base, `--files trace,recording.replay,exit` | identical: 29 of 29 lines and 70 files against `/home/user/corpus-base-w1`, and the two runs of this build byte-identical; the S16 hook runs only when a follow component exists, which no corpus line has |
| `python3 tools/fixtures.py diff` against the pre-change engine | 11 of 11 fixtures identical (AllPasses, MainScene, ibl_flat, probe_box, spot_shadow, sun_noshadow, cutout, skinned_caster, light2d_sprite, light2d_standup_gloss, sprites_displayencoded), the engine of the S15 tip against this one; the render copy of the camera is the camera itself when a camera has no rig |
| `tools/check.sh speed` | exit 0: the `[Counts]` and `[Sim]` blocks of the four scenes equal `tools/speed/counts.json` exactly (it was not re-recorded); milliseconds were not compared with a baseline on this machine |
| Clang 18.1.3, `SUPERSONIC_WERROR=ON`, the changed targets and the touched suites | built `SupersonicEngine`, `GameScripts` and the seven touched suites with no warning (the only CMake warning is the missing glslc); the counts are GCC's: `test_camera2d` 546, `test_camerarig` 233, `test_scripts` 318, `test_simdriver` 1964, `test_serialize` 1217, `test_undo` 410, `test_scriptabi` 1109 |
| `git status -- assets/shaders` | empty after every build: no `.spv` was written; no GLSL was edited |
| Sixteen hand mutants and a statement sweep of 189 | [the mutants' README](2026-12-18-s16-mutants/README.md): the sixteen were run against the first tests (13 killed, M10 by one suite only, M14 and M15 by none) and again against the final ones (16 of 16 killed); the sweep left 38 statements alive after every suite, 30 are now held by a case that fails on the line, one by the replay pin and seven are argued equivalent |
| Every new case written against a stub and run red first | the logs `red-1` to `red-11` and `sweep-red.txt` in the evidence folder; the cards' As built quotes the counts |
| `/home/user/w3-evidence/S16/` has one picture | `demo-f60.png` and `demo-f150.png`: the demo at 640x360 as a packaged game, `--hidden --no-audio --fixed-step`, looked at: the orange runner on the floor row, a row of far boxes higher up, and the view zoomed in by the script between the two frames (the floor's tiles are about 36 pixels wide at frame 60 and about 60 at frame 150). Whether the far row moves at the right rate is V3's to say. Looked at by the cloud, not compared with a baseline, not a feel check (V3) |

**One thing about the cloud's own run that you should know before you read a failure.** `test_scriptabi` holds a wall-clock check (`growth < 9.0`: four times the depth of a script's call chain costs fewer than nine times as much, near line 1012) that is
sensitive to CPU load: it failed once under `ctest -j4` beside other suites and passed alone, serially, every time (three runs plus the whole-tree run with it excluded and then alone). It is S14's and was not touched; it was neither widened nor skipped. On a busy machine run it alone.

## What the cloud could not implement or test

This is the list the owner asked for, kept in one place and mirrored in the card's As built. Each item says what, why, and the step below that settles it.

| What | Why the cloud could not | Step |
|---|---|---|
| **How the camera FEELS**: the dead zone's size (1.5 by 0.75 in the demo), the damping (a `Damped` model with a smooth time of 0.25 s), the look-ahead by facing (1.5 units, half-life 0.2 s), the shake's amplitude (the script's 0.35 trauma at a maximum offset of 0.6 is about 0.07 units, about 8 pixels at 1080p), its decay (1.5 a second) and frequency (18), the zoom's ease and the cut | The suites hold what each number DOES (hand arithmetic, properties, the same state at five frame rates); nobody can say from a log whether it feels right. Every default is the card's, written before the demo was looked at by anyone | V3 |
| **The picture of the snapped and the shaken camera on two GPUs** (pixel snap, the integer fit, parallax, shake at a real size) | The cloud renders on Mesa lavapipe. Snapping rounds the camera to a whole target pixel, and where a GPU puts a texel centre decides whether the picture is one pixel apart between the AMD 780M and the RTX 3060: nobody has measured the inter-GPU picture difference yet ([owner-decisions](2026-11-27-plan/owner-decisions.md) section 7). A one-pixel difference is a finding, not a bug in the plan | V4 |
| **The new per-frame work under the validation layers on a real driver** (a copy of the camera, a shift of matrices and back) | Lavapipe's layers say nothing a real driver's may; nothing new is created, uploaded or recorded, so none is expected | V5 |
| **The editor on a real window**: the Camera Follow and Parallax sections (every control, undo of an edit, Remove Component), the Add Component entries, the viewport overlay (dead zone, bounds, view footprint, target, with the selection changing and the camera moving in Play) | No suite drives an Inspector with a hand: `test_camerarig` runs the pure rectangles, the Add Component rule and the section bodies in a headless ImGui frame, and none can say where a rectangle lands on a real viewport or whether the overlay flickers | V6 |
| **What parallax costs with shadows** (`ShadowPass` rebuilds its cache for a layer whose matrix moves every frame) | The cloud's picture is a software rasteriser's, and the shadow cache's rebuild is a GPU cost. The card's own risk: the matrices are shifted only for one `DrawFrame` and put back | V7 |
| **MSVC, a Debug build with the CRT's asserts, and `test_hotreload` as a user who cannot write into the plugin folder** | Nothing was built with MSVC; the cloud runs as root | V1 |
| **The sample plugin built and RELOADED on Windows with the 14.14 context** (a 176-byte context here, 184 once S18 and X6 merge) | Only GCC built `GameScripts`; the suites load it in place on Linux | V8 |
| **Both games' suites against this engine** | The repositories are not on the cloud box and may not be edited | V10 |
| **A replay recorded in the EDITOR window and reproduced elsewhere** | The cloud ran one: the editor-mode recording reproduces itself and differs from the packaged pin from tick 60 (the viewport panel's size is the bounds' view). Whether two machines' editor windows of the same size agree has no second machine | V9 |
| **The world-anchored UI label** (a label that follows a world position projects through the SIMULATION camera, not the render copy, so it does not shake or snap with the picture) | The card's accepted default (a text label that stays readable is the benefit); how much sliding a shake of that size causes is an eye's | V3 |
| **LeakSanitizer and AddressSanitizer over the new suites** | No sanitizer tree was built (the orchestrator's gate, and the disk) | the orchestrator's `tools/check.sh asan` |

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 94 entries (92 suites, `test_reporttext`, `test_shaderlock`) pass; `test_inputmap` and, as root, `test_hotreload` may end Skipped; `test_hotreload` RUNS for a user who cannot write into the plugin folder; each touched suite's last line as in the table above | no platform-conditional code in S16's suites; a different count on MSVC is a finding and a lower one means a block of cases fell out |
| `MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo` replays | the checkpoints above, unchanged, on MSVC and on both CPUs | S16 adds a statement that loops over a component no pinned scene has, and a hash block that is not folded without it |
| `SupersonicHeadless --scene assets/scenes/CameraFollowDemo.scene --frames 180` | `hash=5ec126fd8a1d1939 result=ok` on every machine and CPU | the rig's state, the script's own state and the physics are all `+ - * /`, comparisons and `DetMath` (`-ffp-contract=off`); no libm call decides a tick |
| the same recorded as a packaged game and windowed | the four checkpoints of `PIN_CAMERAFOLLOWDEMO`, `Replay reproduced 180 of 180`, both corrupted-checkpoint controls caught (at tick 180 and at tick 60) | the packaged game's view is `--window`, as the headless host's virtual one is |
| the demo, hidden, twice, `--fixed-step` | the same PNG byte for byte | nothing in it is time-dependent: the shake is a function of the tick and the draw's alpha |
| the demo under the eyes | a camera that sits still while the orange runner is inside a box about its middle, then follows it a little ahead of its facing, shakes on each turn, eases to a view height of 6 on the turn at the right end and 10 on the turn at the left end, never shows past the left and right walls (at -12 and 12) or the floor and the ceiling (at -2 and 10), and at the 130th tick of the script jumps to the runner's start in one frame; four far boxes that appear to move by half as much as the near ones | see V3 |
| a run with `PixelSnap` on at a whole-number fit (V4's sed) | the same picture on both GPUs, byte for byte | the snap rounds the CAMERA on the CPU; what the GPU does to a pixel is the same on any rasteriser for an axis-aligned orthographic quad at a whole pixel, in theory: a difference is the finding |

## The checklist

Every command is run from the repository root, in PowerShell (Windows) and, where it differs, in Git Bash. A packaged copy of the engine (V3 makes one) is what every capture below runs: it has no editor panels.

### V1: Build and every suite, MSVC (once), and `test_hotreload` as a user who cannot write to the plugin folder

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Git Bash is the same. Expect zero warnings and 94 passing entries in each configuration. The suites S16 touches and the last line each should print (GCC and Clang agree on all of them): `test_camera2d` 546 (new), `test_camerarig` 233 (new),
`test_scriptabi` 1109, `test_scripts` 318 (229 if `GameScripts` was not built), `test_simdriver` 1964 (1950 with no plugin beside it), `test_serialize` 1217, `test_undo` 410. **A Debug run matters here:** MSVC's CRT asserts and the checked STL are on, and the new code indexes vectors and walks
a registry; an abort is a finding. `test_scriptabi` holds a wall-clock check that is sensitive to load (above): on a failure that names "costs N times as much", run it alone before you read anything into it. Run `test_hotreload` as a user who cannot write
into the plugin folder (`ctest --test-dir build -C Release -R test_hotreload -V`); expect it to pass, with `CameraDemoScript` among the plugin's registered scripts and no `failed to load` line.

### V2: The tick did not move, and the new pin holds (MSVC Release, and both laptops' CPUs)

```
pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
pwsh tools/verify-replay.ps1 -Headless -Config Release -Scene assets/scenes/CameraFollowDemo.scene -ExpectCheckpoints "0:b086263be8971b01,60:a7b1991c1bbadc19,120:6f790cded9ba06e6,180:5ec126fd8a1d1939"
build\Release\SupersonicHeadless.exe --scene assets/scenes/CameraFollowDemo.scene --frames 180
bash tools/check.sh replay        # Git Bash or Linux; the pins, with their corrupted-checkpoint controls (the demo's two runs are packaged)
bash tools/check.sh headless      # Git Bash or Linux
```

Expect every checkpoint unchanged, every corrupted-checkpoint control caught at its tick and `Replay reproduced N of N`; the headless run prints `hash=5ec126fd8a1d1939 result=ok`. If any pin moved, stop: S16 does not touch the physics
and its statement is a loop over a component no pinned scene has; a moved pin on one machine only is the most important finding there is. The `.ps1` form is written and was not run (no `pwsh` on the cloud box); the bash form has run.

### V3: The demo through a real window, eyes and hands on (both laptops and the PC): the FEEL

Make the packaged copy once (no editor panels in it; this is what `tools/fixtures.py` does too):

```
New-Item -ItemType Directory -Force C:\scratch\s16pack | Out-Null
Copy-Item build\Release\SupersonicEngine.exe, build\Release\*.dll C:\scratch\s16pack\
Set-Content C:\scratch\s16pack\game.manifest '{"Game": true, "Title": "S16 camera"}'
C:\scratch\s16pack\SupersonicEngine.exe --scene assets/scenes/CameraFollowDemo.scene
```

Git Bash: `mkdir -p /c/scratch/s16pack && cp build/Release/SupersonicEngine.exe build/Release/*.dll /c/scratch/s16pack/ && echo '{"Game": true, "Title": "S16 camera"}' > /c/scratch/s16pack/game.manifest`.

What it is: an orange runner (the sample `CameraDemoScript`) paces along a row of ground cubes between x = -8 and 8 at 6 units a second (it reaches the right end at about tick 80); on each turn it calls `shake(0, 0.35)` and `setZoom(0, ...)` (6 when it turns back from the right end, 10 from the left); at its 130th tick it is about 3 units left of home and it teleports home and calls `cut(0)`
(a bigger hop, in a copy: `"cutAt": 235` puts the jump at x = -7.5).
The camera is `Damped` (0.25 s), has a dead zone of 1.5 by 0.75, looks ahead 1.5 units by the runner's facing, is bounded to x in [-12, 12] and y in [-2, 10] and zooms within [4, 12]; four far boxes have `Parallax` at 0.5.
**Look, and say in words** (the numbers are in the scene's `CameraFollow` object; edit a copy, never the committed file): (1) **the dead zone**: does the camera sit still while the runner walks inside a box about its middle, and is the box
the right size (too wide and the runner reaches the edge of the picture; too narrow and it is the plain Damped follow)? (2) **the damping**: does the camera trail and settle without a visible overshoot, and does a faster runner leave it further behind? (3) **the look-ahead**: does the camera lead the runner
by its facing and EASE (it takes about 0.2 s) when the runner turns, or does it pop? (4) **the shake**: at 0.07 units it is a few pixels: is it noticeable, pleasant, too faint for a hit? Try `ShakeMaxOffset` 2 and `TraumaDecay` 3 in a copy for an impact. Is it smooth between ticks at 144 Hz
(the offset is a function of the draw's alpha) or does it buzz? (5) **the zoom**: is the ease the right speed, and does the camera stay inside the walls while it zooms OUT (the wall is read through the NEW zoom, so the picture should never show past it)?
(6) **the cut**: at tick 130 the camera should be on the runner in ONE frame, with no sweep and no look-ahead left over. (7) **the walls**: push `BoundsMin`/`BoundsMax` in a copy to a rect SMALLER than the view and look: the camera should sit on the rect's middle. (8) **a world-anchored label**
(any `UIText` with `worldSpace` over the runner) projects through the simulation camera, so it does not shake with the picture: say whether the slide is visible at the amplitude you chose. (9) **the camera follows at any frame rate**: run it at `--max-fps 30`
and unlimited on a 144 Hz display: the picture should look the same, only smoother.

Then the same thing recorded and replayed (the deterministic half of the feel): `C:\scratch\s16pack\SupersonicEngine.exe --scene assets/scenes/CameraFollowDemo.scene --fixed-step --frames 180 --record C:\scratch\camera.replay`, then
`C:\scratch\s16pack\SupersonicEngine.exe --frames 180 --fixed-step --scene assets/scenes/CameraFollowDemo.scene --replay C:\scratch\camera.replay`: expect `Replay reproduced 180 of 180` and the pin's checkpoints in the recording
(`findstr checkpoint C:\scratch\camera.replay`; Git Bash `grep checkpoint ...`).

### V4: The same picture on both GPUs, with the pixel snap on: the one-pixel difference (both laptops, the PC if it has a third GPU)

The demo has `PixelSnap` off and the fit `none`, so make a copy that has them on (scratch, never committed; `DesignSize` 320 by 180 and `PixelsPerUnit` 16 are the defaults):

```
(Get-Content assets/scenes/CameraFollowDemo.scene) -replace '"PixelSnap": false','"PixelSnap": true' -replace '"Fit": "none"','"Fit": "integer"' | Set-Content C:\scratch\camera_snap.scene
C:\scratch\s16pack\SupersonicEngine.exe --hidden --no-audio --frames 90 --fixed-step --window 1280x720 --scene C:\scratch\camera_snap.scene --screenshot C:\scratch\snap.png --screenshot-every 30
Get-FileHash C:\scratch\snap*.png -Algorithm MD5
```

Git Bash: `sed -e 's/"PixelSnap": false/"PixelSnap": true/' -e 's/"Fit": "none"/"Fit": "integer"/' assets/scenes/CameraFollowDemo.scene > /c/scratch/camera_snap.scene`, then `md5sum /c/scratch/snap*.png` (the stamped files are `snap_f30.png`, `snap_f60.png`, `snap_f90.png` and `snap.png` itself).
Run it on each GPU (and each laptop's two GPUs if there are two) and put the md5s side by side. Also at `--window 1920x1080` and `--window 640x360` (the integer fit changes the scale). **Expect each machine's pictures to be repeatable (run it twice), and the two machines' to be equal.**
A difference is a finding: open both and say how many pixels, and whether a texel edge moved (that is what the snap is for, and it is exactly what the card said nobody has measured). The cloud's own picture
(lavapipe, the same scene and window) is the reference for what the shapes ARE; it says nothing about what two real GPUs do. Look at the picture too: with `Fit` integer the picture should be the largest whole-number multiple of the 320 by 180 design that fits, centred or letterboxed as the engine draws it
(an integer fit writes the DRAWN camera's `orthoHeight` as `targetHeight / (scale * pixelsPerUnit)`: 11.25 at 640 by 360 (scale 2), 1280 by 720 (4) and 1920 by 1080 (6), so the script's `setZoom` has no visible effect in this variant: the fit overrides the zoom in the copy, while the rig still zooms and clamps against it); say if the picture is surprising at any of the three.

### V5: One validation-layer run (the PC, and a laptop)

```
cmake -B build-val -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_ENABLE_VALIDATION=ON
cmake --build build-val --config Release --target SupersonicEngine
build-val\Release\SupersonicEngine.exe --hidden --frames 300 --fixed-step --window 1280x720 --scene assets/scenes/CameraFollowDemo.scene
$env:VK_LAYER_VALIDATE_SYNC = "1"
build-val\Release\SupersonicEngine.exe --hidden --frames 300 --fixed-step --window 1280x720 --scene assets/scenes/CameraFollowDemo.scene
```

Expect `[Engine] Clean exit with validation active.` both times and no VUID. Nothing new is created, uploaded or recorded (the matrices the renderer reads in `DrawFrame` are shifted and put back), so nothing is expected; it is checked because a renderer path that kept a matrix
beyond the call would have drawn a shifted one, and none does today.

### V6: The editor: the two sections and the viewport overlay, by hand (any machine)

Open `assets/scenes/CameraFollowDemo.scene` in the editor (`build\Release\SupersonicEngine.exe`). **The Inspector:** select `Follow Camera`: a Camera Follow section with the target (a combo of the entities, and a `Target Id` box for a typed stable id), offset, the model, smooth time, dead zone, look-ahead (source, distance, time, half-life),
zoom (target, smooth time, limits), bounds (with the switch), shake and pixel settings; every field edits (dragging, with the limits the codec reads) and undoes (Ctrl+Z); what a drag does to the undo history (one step or one per frame) is for you to say. Select `Far 0`: a Parallax section (factor, anchor). **Add Component** on any entity offers Camera Follow (an entity with no camera is given an orthographic one, which the rig needs) and Parallax, each only while the entity does not have it; **Remove Component** takes them off and undo puts them back. **The overlay:** with `Follow Camera` selected (Edit mode): a rectangle about the camera for the dead zone, one for the bounds, one for what the view covers now and a mark at the target (with its offset);
nothing is drawn for anything else selected. **Press Play:** the camera moves and the overlay follows the live rig (the dead zone about the camera WITHOUT its look-ahead; the view's footprint at the new zoom); the rectangles are the same ones the system uses
(the card: the view's footprint inside the bounds is exactly what the clamp keeps). Say if the overlay flickers, lags a frame behind the camera, is the wrong colour against the grid, or hides the viewport image's own picks (a click on the viewport still picks the world).
Also with `ShakeAffectsPicking` true in a copy of the scene: in Play, click the ground during a shake: the pick should be where the picture shows it, and with it false, where the unshaken camera puts it.

### V7: What parallax costs with shadows (a laptop, the PC)

Run each of these once on each machine and put the two `[Profiler]` blocks side by side (the numbers are the finding, there is no pass or fail here, and lavapipe's are a software rasteriser's so the cloud has none worth quoting):

```
C:\scratch\s16pack\SupersonicEngine.exe --hidden --fixed-step --frames 600 --window 1280x720 --scene assets/scenes/CameraFollowDemo.scene
C:\scratch\s16pack\SupersonicEngine.exe --hidden --fixed-step --frames 600 --window 1280x720 --scene assets/scenes/MainScene.scene
```

Then edit a COPY of the demo so the four `Far` boxes cast shadows (`"CastsShadow": true` in their `Renderable`) and run it again: the shadow cache keys on the matrix and rebuilds when a layer moves every frame; the difference in the `Shadow` zone is the cost.
(`--gpu-timers` prints a `[Gpu]` block with the shadow pass's time on a real device.)

The physics debug view is emitted between `ApplyParallax` and `RestoreParallax`, so it outlines a parallax layer's colliders where the frame draws the layer (not where the simulation has them). To look: add a `BoxCollider` to one `Far` box of a copy of the demo and run it with `--debug-draw colliders --screenshot far.png`; the outline should sit on the box in the picture, and move with the layer as the camera follows. The cloud has not looked at this picture.

### V8: The 14.14 context on Windows, and a plugin hot-reload (the PC)

The ABI number is **14.14** in this lane's tree and the integration reorders the camera pointer against S18's and X6's, so this step is about the context as built HERE: `SUPERSONIC_SCRIPT_API_MINOR` 14, `ctx->camera` the last of the context's 15 pointers (after `widgets`), the context 176 bytes: 56 of head and 15 pointers (`test_scriptabi` pins both). With the engine running a play of the demo (not hidden), edit `plugins/sample_scripts/SampleScripts.cpp` (change the `shake` amount in `CameraDemoScript` from 0.35 to 0.8), then
`cmake --build build --config Release --target GameScripts`: expect `[HotReload] loaded GameScripts` with a higher reload count, the new amplitude on the next turn, and no crash; a plugin built against 14.11 (the previous build of your own plugin, if you have one) must still load unchanged (it never looks past the pointers it knows), and a plugin built against 14.14 must be refused by an engine of 14.11, which no machine here has to hand.

### V9: A replay recorded in the editor window (the PC)

`build\Release\SupersonicEngine.exe --scene assets/scenes/CameraFollowDemo.scene --fixed-step --frames 180 --record C:\scratch\editor.replay`, then replay it: `build\Release\SupersonicEngine.exe --frames 180 --fixed-step --scene assets/scenes/CameraFollowDemo.scene --replay C:\scratch\editor.replay`.
Expect `Replay reproduced 180 of 180` (it reproduces ITSELF) and **checkpoints that differ from the pin from tick 60** (the editor's `ViewportInfo` is the viewport panel's rectangle, not the window, and the bounds read the view's shape from it). That is not a finding; the PINNED run is the packaged one (V2).
If the same recording replayed on the other laptop does NOT reproduce, say so: that is an editor window that disagrees with itself, which would be a finding about `ViewportInfo` and not about the camera.

### V10: Penumbra's and Magic Portals' suites against this engine (the PC, where the repositories are)

Neither game adds the component, so nothing in them should move. Run each game's whole suite against this branch's engine (pin their `engine/` to `wave3/a` in a scratch copy), and record which tests moved. Expect none: the one thing a game can see without adding anything is
the script ABI minor 11 to 14 (a plugin built against 14.11 loads unchanged), and the editor's Add Component list (two entries longer). Both own a parity-bound camera and are not expected to adopt this one.

## What a failure means

- A replay pin that moves: stop. The statement S16 added loops over a component the pinned scenes do not have; an arithmetic difference between machines would show first in `CameraFollowDemo`'s four checkpoints, and a difference in the OLD four would mean something else moved.
- A one-pixel picture difference between two GPUs (V4): the card said to expect it as a finding about where a GPU puts a texel centre; say which pixels.
- The editor-mode recording disagreeing with itself (V9): `ViewportInfo` is not restored or not recorded in that window.
- The overlay drawing a rectangle that the system does not use (V6): the pure rectangles (`CameraRigOverlay`) are held by hand numbers; a difference on screen is the projection in `CameraRigGizmo`.
- `test_scriptabi` failing on "costs N times as much": run it alone; it is a load-sensitive wall-clock check of S14's.

## Outcome

(empty: append the results of V1 to V10 here, on the branch `local-verification-s16`.)

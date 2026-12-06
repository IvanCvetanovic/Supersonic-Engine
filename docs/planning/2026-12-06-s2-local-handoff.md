# Local verification handoff: the character controller and platformer physics (S2), 6 December 2026

**Read this first if you are the agent asked to verify S2 on the owner's PC and laptops, and the person at the keyboard for the one step that needs eyes.** It says what S2 changed, what the cloud session
has and has not checked, and what to run, in order, with the result each step should give written down *before* the run. It is the next of the documents of this kind (the shape is
[2026-12-06-x1-local-handoff.md](2026-12-06-x1-local-handoff.md), [2026-12-05-s3-local-handoff.md](2026-12-05-s3-local-handoff.md) and [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md)).
Their Rules and recipes apply here unchanged and are not repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you can find; run each
executable once (Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S2](2026-11-27-plan/cards/S2.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 1, round 2, on `wave1/d` after S1, S3 and X1 (base `128323f`): per-body `gravityScale`,
`maxLinearSpeed` and `maxFallSpeed`, the impulse API, `MoveKinematic`, `ContactSurface`, the planar preset, the kinematic `CharacterController` with its component, script ABI 14.8 (the character
block), the sample plugin's `PlatformerCharacter` and `PlatformLiftScript`, `assets/scenes/PlatformerDemo.scene`, and a new suite, `test_character`. Its step 0 made the resting band of a shape cast follow the
scene's solver settings. **The code to verify** is the tip of that branch at which this file exists; the commits are in the tracker row of [2026-11-27-plan-tracker.md](2026-11-27-plan-tracker.md).
This is a dated snapshot: append your results to the Outcome at the foot, on a branch (`local-verification-s2`), and do not edit the sections above it.

## What S2 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has the two entries ("S2" and "S2, step 0"); [ARCHITECTURE.md](../../ARCHITECTURE.md) 7p is the controller's long form. In short:

- **Nothing existing moves at the defaults.** A body that sets none of the three fields, a scene with no controller and a game that calls none of the new functions step, save, hash and replay as before: the eleven
  pinned replays, `kCanonical`, the 29-line corpus and the six `physics_bench` checksums are unchanged on the cloud (below). The one answer that moves is `shapeCast`'s default resting band, and only in a scene whose
  physics settings (the solver block OR THE GRAVITY: gravity above about 14.4 m/s^2 at the default solver block, a slop above about 5.3 mm at the default gravity) would rest a lone body deeper than
  about 6 mm, half the band (step 0; the first version of this sentence said "12 mm" and "solver settings", which the review pass corrected).
- **A character is moved, not simulated.** An unparented entity with a kinematic body and a capsule, box or sphere collider; `CharacterController::Move(registry, entity, velocity, dt)` once a tick, `dt` the game tick.
  Collide-and-slide on X1's casts with the collider fattened by `skinWidth`; slopes up to 46 degrees (not 45), floor snap, step offset (0 for 2D, 0.3 for the 3D preset), the carry of an unparented floor tracked in
  its own frame (a turning platform carries exactly), push of a dynamic body (`pushImpulse` kg), bounded depenetration, locked axes applied (a kinematic body reads none).
- **It walks through what the solver is told to ignore** (S1's `IgnoreCollision`, the pairs a joint holds apart); the queries are unchanged and still see them. **That is the card's open decision, taken by default; whether it should be a query option instead is the owner's.**
- **Script ABI 14.8:** `ctx->character` (`move`, `moveKinematic`, `addImpulse`, `addImpulseAtPoint`, `trySetHeight`) and the **own-entity rule** (the engine pushes `ctx->position` into the transform before the call
  and pulls it back after, so `ctx->position` is where the character is). Platforms must move BEFORE the character in a tick; a platform moved after is followed a tick late, never more. **Of two scripts the one whose component was added LATER runs first** (EnTT walks a view newest first): the demo's `Lift` is the LAST entity of the scene file for that reason.
- **The editor:** Inspector rows (Gravity Scale, Max Linear/Fall Speed, a "Planar 2D" button, a Character Controller section, an Add Component entry) and Create 2D / 3D Character in the hierarchy's Create menu.

## What the review pass changed (6 December 2026, after the first version of this file)

A review of the branch (four reviewers, one of them an independent oracle written without reading the tests) found real defects, each fixed with a failing test first; the list is the "review and fix pass"
paragraph of the card's As built and the UPGRADING entry "S2, review pass" (11 items). What a laptop session needs of it: **the demo scene's pin moved once, `fc66785622e987b2` to `e03d10ca9062094c`** (the walk's
slope speed; the card's own pin, never merged), and the numbers `test_character` prints are the review pass's (2108 checks); the scene file has the Lift after the Character; the controller's ties are by stable id;
the carry is cast without its floor; `constantSpeedOnSlope` holds 6 m/s up and down a slope; `TrySetHeight` keeps the feet under a scale; a solid child is not an obstacle; a box crosses the seams of a floor of
tiles. **Left and written** (ARCHITECTURE.md 7p, "Limits the review pass found, and left"): a deep embedding in a wall that stands on a floor swings by the half-metre cap, a box with `stepHeight` 0 can stop at a ramp
foot that lies exactly in the floor's plane, a crush has no answer. The eyes session (step 4) is the one that judges whether the feel is right: the review pass tested numbers, not feel.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb, a shared 4-CPU container: any timing is under load and means little. Evidence (logs, outside git) is in
`/home/user/w1-evidence/S2/` on the cloud box and is not part of the branch.

| Check | Result |
|---|---|
| `SUPERSONIC_WERROR=ON` Release build of every target, GCC 13.3 | no warning |
| `ctest` over the whole tree (`SUPERSONIC_REQUIRE_DEVICE=1` under `xvfb-run`) | see the Outcome of the closing run in the tracker row; 85 entries (83 suites, `test_shaderlock`, `test_reporttext`); `test_hotreload` Skipped (root), `test_activation` Skipped (no audio voice) |
| `test_character` (new) | 2108 checks, 0 failures; the numbers it prints are in step 2 |
| `test_physics` 1552 (1351 before), `test_contacts` 285 (225), `test_determinism` 388 (373), `test_undo` 250 (217), `test_serialize` 920 (885), `test_scripts` 241 (133, the sample plugin REALLY loaded: its two scripts' coyote time, buffer, cut, fall limit and lift are held, and a scripted lift under a scripted rider in both component orders), `test_scriptabi` 788 (764), `test_shapecast` 27868 (19928) | 0 failures |
| `tools/check.sh docs` | the documented counts (83 suites), the badge, the table, the registrations, every path a document names, the tick's step names, the shader pin and the golden tables agree; every control held |
| `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` | exit 0: the eleven pinned recordings reproduce and a one-byte change in each is caught at the right tick; the seed, stall and hold probes pass |
| `tools/verify-replay.sh --scene assets/scenes/PlatformerDemo.scene` (with the plugin beside the engine) | reproduces 180 of 180 ticks; the corrupted checkpoint is caught at tick 180 and at 60 (an IDLE character: the scene reads no input in a tick, so this proves nothing more) |
| The corpus, 29 lines, against `/home/user/corpus-base-w1` | `trace`, `recording.replay` and `exit` identical on all 29 lines (70 files), twice. The full-file form (stdout and stderr too) differs on every line in the same three places and no other: two `[ScriptRegistry] Registered plugin script` lines (`PlatformerCharacter`, `PlatformLiftScript`) and `[HotReload] loaded GameScripts.so with 17 script(s)` where the base said 15 (the sample plugin has two more scripts), and the matching `Dropped 17`; a moved value would be in the trace |
| `physics_bench`, six lines | `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa 3c82297a7731e98e` and the two printed ones `16b9f2fe6af13f97`, `7ba98c5d509342f9`, equal to the base (`128323f`) built in a scratch tree there |
| The review pass (6 December), on the tip | every target builds with no warning (GCC 13.3, `SUPERSONIC_WERROR`; the touched targets on Clang 18.1.3 too, with the same printed numbers); `ctest` 85 of 85 with `test_hotreload` and `test_activation` Skipped; `tools/check.sh docs`; `replay`; `verify-replay.sh` on the demo scene; the corpus against the base identical on `trace`, `recording.replay` and `exit`; the six `physics_bench` checksums equal to the base. NOT run: `options`, `frames`, `fixtures`, `validation`, `speed`, `asan` (see the tracker row) |
| Mutants and statement-deletion sweeps | `docs/planning/2026-12-06-s2-mutants/README.md` (the first pass, and "The review pass") |

What the cloud did not run is in the tracker row (`frames`, `fixtures`, `validation`, `speed`, `asan`, and why).

## What the cloud could not check

MSVC (no compiler here); a second CPU (every number below is the cloud's alone until the laptops agree); a real GPU (nothing here draws, and the Inspector rows are ImGui widgets nobody looked at); **the feel of the
controller, which only a person can judge**; the games (neither repository is on this machine); the sample plugin through a REAL Windows `LoadLibrary` (the suite loads the Linux `.so` in place); `libc++`, arm64, macOS, Android.

## What to run, in order

Each step has the command in a Git Bash form and a PowerShell form, an **Expect** line, and what a failure means.

### 1. Build and run every suite on MSVC, both configurations

```bash
cmake -B build-msvc -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build-msvc --config Debug --parallel; cmake --build build-msvc --config Release --parallel
ctest --test-dir build-msvc -C Debug --output-on-failure; ctest --test-dir build-msvc -C Release --output-on-failure
```
```powershell
cmake -B build-msvc -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build-msvc --config Debug --parallel; cmake --build build-msvc --config Release --parallel
ctest --test-dir build-msvc -C Debug --output-on-failure; ctest --test-dir build-msvc -C Release --output-on-failure
```
**Expect:** no warning; `100% tests passed` of 85 entries in each configuration; `test_hotreload` Skipped only if the shell is elevated; `test_scripts` is NOT Skipped (GameScripts is built beside it:
its sample-plugin case loads `GameScripts.dll` through `HotReloadEngine::LoadInPlace` and runs `PlatformerCharacter`). **A failure means:** the first compile error or warning is the finding. Likeliest: `std::signbit` and
`std::nextafter` in `tests/test_contacts.cpp` and `tests/physics_s2_cases.hpp`; the `Rng` and `ref::` helpers in `tests/test_character.cpp` (`/W4` and `/WX`); `EntityIds::Before` and `entt::to_entity` on an `entt::entity` in the tie-break; `std::istreambuf_iterator` (`<iterator>`) in `test_character`'s source-text case and `std::memcmp` of a `glm::vec3`; the OBJ files the tests write to `temp_directory_path()`; and `test_scripts` "NOT CHECKED" if the plugin was not built (a Skipped there on a Windows tree that builds the plugin is a finding).

### 2. The numbers to compare on every machine

```bash
./build-msvc/tests/Release/test_character.exe | grep -E "^    (the reference|capsules and boxes|the walk's hash|the demo scene's hash)|^test_character"
./build-msvc/tests/Release/test_shapecast.exe | grep -E "settled|resting band|shape cast corpus hash|^test_shapecast"
```
```powershell
.\build-msvc\tests\Release\test_character.exe | Select-String "^    (the reference|capsules and boxes|the walk's hash|the demo scene's hash)|^test_character"
.\build-msvc\tests\Release\test_shapecast.exe | Select-String "settled|resting band|shape cast corpus hash|^test_shapecast"
```
**Expect** the cloud's lines (the suite run from the repository root: `ctest` does it; run by hand from the root too, it loads `assets/scenes/PlatformerDemo.scene`):

```
    the reference: 264 scenes compared (236 with a hit, 76 with a slide), 54 skipped as degenerate, 282 started too near a box; largest difference 0.001612 m (scene 174)
    capsules and boxes: 259 scenes (139 with a clear path, 120 blocked), deepest real overlap afterwards 0.000000 m
    the walk's hash trail: 216ef5eae7630213 e8925ad350635113 699e58436dfec7fb 199c1faf5d97a5ff ad7c67bee8d51c73 640f86935b77378f
    the demo scene's hash after 600 ticks: e03d10ca9062094c (hero (-9.23990, 0.92000, 0.00000), lift (33.00000, 0.27000, 0.00000), crate x -13.7725)
test_character: 2108 checks, 0 failures
  shape cast corpus hash: 429f5a7e8e997a7f
```
`e03d10ca9062094c` is a pin this card made (it was `fc66785622e987b2` until the review pass's fix of the speed on a slope: both are in UPGRADING.md, "S2, review pass", item 6; the walk's trail printed above moved in its fourth number, `651c45255083d8be` before, for the same reason: a number the suite prints for comparison and does not pin) and holds on GCC 13.3 and on Clang 18.1.3, which print the same trail and the same scene counts (the controller is `-ffp-contract=off`, `sqrt`, `DetMath` and glm only, and the demo scene is data); on MSVC and on both CPUs it is a PREDICTION. **A different hash with
the same counts is a different last bit somewhere in the controller or the solver: the finding the pin exists to make** (say which tick: `runDemo` in `tests/test_character.cpp` prints the trail every hundredth tick; never re-pin).
The `reference` counts come from double-precision geometry and float poses that depend on `+ - * / sqrt` only: a difference of one or two is a scene that fell on the other side of a degenerate-skip threshold
(0.1 of tangent, a gap within 2 mm, a face within 0.005 of the slope limit): name the scene.

### 3. `kCanonical`, the opt-in hash cases, and `physics_bench` on each laptop

```bash
./build-msvc/tests/Release/test_determinism.exe | tail -3
cmake -S . -B build-bench -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_BENCHMARKS=ON && cmake --build build-bench --config Release --target physics_bench
./build-bench/tools/bench/Release/physics_bench.exe
```
```powershell
.\build-msvc\tests\Release\test_determinism.exe | Select-Object -Last 3
cmake -S . -B build-bench -DSUPERSONIC_BUILD_BENCHMARKS=ON; cmake --build build-bench --config Release --target physics_bench
.\build-bench\tools\bench\Release\physics_bench.exe
```
**Expect:** `test_determinism: 388 checks, 0 failures` (`kCanonical` and the opt-in case `testTheOptInBodyFieldsAreInTheHashOnlyWhenSet`, which prints `the one-body world with all three limits set: e2f0307762ac5271`, a pin this card made, and holds it); the bench's first four lines (stacks, queries, chains, triggers: NOT the exact-shape scene D of the X1 handoff, which is the printed `exact` line) equal to the BASE BUILT ON THE SAME MACHINE
with the same compiler (`git worktree add ../base 128323f`, the same two commands there): the cloud's are `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa 3c82297a7731e98e`, and the two printed ones
(`exact 16b9f2fe6af13f97`, `casts 7ba98c5d509342f9`) pinned nowhere. Equality with the BASE on the machine is the claim (S2 added nothing the bench steps). **A failure means:** a value moved by S2: the most important finding.

### 4. The eyes session: `assets/scenes/PlatformerDemo.scene` in Play mode (a person, ONE session)

Build the editor and the plugin (`cmake --build build-msvc --config Release --target SupersonicEngine GameScripts`), run `build-msvc\Release\SupersonicEngine.exe` from the repository root, open the scene
(File > Open, `assets/scenes/PlatformerDemo.scene`), press Play. The keys are the default bindings: **MoveX** (A and D, or the left stick), **Jump** (Space or pad A). The character is the yellow box at the origin
(a cube drawn at the size of its capsule: 0.8 wide, 1.8 tall); the playground runs left to right: a crate to push (-3), a head-bump ceiling (-8), steps of 0.1, 0.25 and 0.5 m (2.5, 6, 10), slopes of 30, 45 and
60 degrees (16, 22, 27), a lift (33) that rises 3 m and falls (it is `PlatformLiftScript`; it is the LATER entity of the scene file, so its script runs BEFORE the character's: EnTT walks a view newest first), a ledge to ride it to (37). View > Debug Draw > colliders shows what the
solver and the controller collide.

Judge, and write one line each in the Outcome (a number where there is one): **the jump** (an 11 m/s jump under 30 m/s^2 is 2.0 m high and 0.73 s long: too floaty, too heavy, right; the fall cap of 24 m/s; whether a
tap is a hop and a hold a full jump); **walk acceleration** (there is none: the speed is the axis times 6 m/s, instantly: wanted or not); **coyote time** (6 ticks, 0.1 s: walk off the 0.5 m step's edge and jump late) and **jump
buffering** (6 ticks); **idle on the 30 and 45 degree slopes** (still? it must not creep) and **walking down them** (stays on the ground, no hops); **the 60 degree slope** (a wall: walk at it; it must not climb; jump onto
its face and it must slide off); **the 0.1 and 0.25 steps** (walked up smoothly with the 0.3 step height: a stutter, a pop forward, a sink); **hold into a corner** (jitter against the wall and the floor at once: hold MoveX into
the step 0.5 and into the foot of the 60 degree slope); **the lift** (stand on it as it rises and falls, and at its turnarounds: the character must ride it with no bounce, no float, and the review pass measured exactly that with the real plugin: the height above the lift is constant to a millimetre; step off the top onto the ledge; jump from it); **the speed on the 30 and 45 degree slopes** (6 m/s up and down: it was 8.3 and 12.6 downhill before the review pass); **the
crate** (push it: it moves at the walk speed, tips, comes to rest); **the head bump** (jump under the ceiling at -8: the rise stops, the walk goes on); and **whether it is "tight"**, the owner's word. The numbers to tune are
the controller's (`maxSlopeDegrees` 46, `skinWidth` 0.02, `snapDistance` 0.1, `stepHeight` 0.3, `pushImpulse` 40, in the Inspector on the character) and the script's parameters (`speed`, `jumpSpeed`, `gravity`, `maxFall`,
`coyoteTicks`, `bufferTicks`, `cut`, in its Script section). Record the values you settle on in the Outcome: the plan's card asks for them to be written down in `docs/planning` after this session.
**Known and expected:** the character is drawn at its tick position with no interpolation (a game adds `InterpolatedTransformComponent` for a smooth draw at a frame rate above the tick's: the demo does not); the camera does
not follow it (the editor's camera is a fixed one: fly it with the right mouse button); the capsule is a scaled collider on a cube, so `Create 2D Character` and the scene draw a box.

### 5. The Inspector and the Create menu (a person, with `--screenshot-ui`)

Select the character in the hierarchy. **Expect** under RigidBody Physics: Gravity Scale, Max Linear Speed, Max Fall Speed rows and a "Planar 2D" button (press it on a new cube with a RigidBody: Lock Position Z and Lock Rotation X and
Y tick); a "Character Controller" section with the fields above, a state line (`grounded` or `airborne`, `wall`, `ceiling`, `ticks since grounded`), a warning line in amber on an entity with no kinematic RigidBody; "+ Add Component"
lists "Character Controller"; the hierarchy's Create menu lists "Create 2D Character" and "Create 3D Character" (the 3D one's step height is 0.3). Then, once on each machine,
`SupersonicEngine.exe --frames 120 --screenshot-ui C:\path\inspector.png` with the character selected if the editor persists a selection (it does not: select it by hand and take a screenshot). **A failure means:** an ImGui
assert or a row that edits the wrong field: report the row.

### 6. The replay of the demo scene, on the laptop with a GPU

```bash
bash tools/verify-replay.sh --exe build/Release/SupersonicEngine.exe --scene assets/scenes/PlatformerDemo.scene
```
```powershell
pwsh tools/verify-replay.ps1 -Config Release -Scene assets/scenes/PlatformerDemo.scene
```
**Expect:** `Replay reproduces, and a one-byte change is caught at the right tick.` (the PowerShell form is written and NOT RUN on the cloud, no `pwsh` here). This is an IDLE character: it proves reproduction and detection and nothing about input. The
input-driven claim is `testTwoRunsOfTheDemoSceneAgreeToTheBit` (scripted `TickInput`, in process).

### 7. Both games against the new engine pin

Magic Portals' suites on the laptop that holds `out/` (`test_mp_timebase`, `test_mp_player`, `test_mp_movers`, `test_mp_contact_order`, `test_mp_hinge`, `test_mp_routes`) and Penumbra's `test_pn_all`, against this branch
as the engine pin. **Expect:** no golden moves: neither game aggregate-initialises `RigidBodyComponent`, sets a `gravityScale`, loads a plugin or casts a shape (the card's survey; not re-searched here). **A moved golden is a defect of S2, not an update.**
Magic Portals adopts nothing from S2 in this wave (default); `MoveKinematic` and `gravityScale` are offered to it in UPGRADING.

### 8. The list of Wave 0 and Wave 1 handoffs still open

[2026-12-05-local-testing-queue.md](2026-12-05-local-testing-queue.md) is the index. This file does NOT edit it: the rows for it are at the foot of this file ("Rows for the queue"), for whoever appends them, as S1's handoff does.

## Rows for the queue

For whoever appends them to `docs/planning/2026-12-05-local-testing-queue.md` (its Section 3 format: row, what, where, who, expect); Section 8 of the queue says each wave appends its rows as W1.nn, so the numbers below are
S2's own and are renumbered there.

| Row | What | Where | Who | Expect |
|---|---|---|---|---|
| S2.01 | Build and run every suite, MSVC, Debug and Release; `test_scripts` NOT Skipped | both | agent | 85 entries; zero warnings |
| S2.02 | The numbers `test_character` prints (the reference, the capsules and boxes, the walk's trail, the demo scene's hash) and `test_shapecast`'s corpus hash | both | agent | the cloud's lines in step 2; the demo hash `e03d10ca9062094c` |
| S2.03 | `test_determinism` and the four `physics_bench` lines against the base built on the same machine | both | agent | equal to the base |
| S2.04 | The eyes session on `PlatformerDemo.scene`: jump, walk, slopes (6 m/s both ways), steps, the lift (no bounce), the crate, the head bump, "tight" | one | eyes | the Outcome's lines and the tuned values |
| S2.05 | The Inspector rows, the Create menu entries and `--screenshot-ui` of the Inspector | both | eyes | looks right |
| S2.06 | `verify-replay.sh` on the demo scene with a GPU | one | agent | reproduces; the corrupted checkpoint caught |
| S2.07 | Both games' suites against this branch as the engine pin | both | agent | no golden moves |

## Outcome

(empty: to be filled in by the local agent, on a branch, below this line)

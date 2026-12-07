# Local verification handoff: tilemap collision, one-way and moving platforms, the Tiled importer (S35), 6 December 2026

**Read this first if you are the agent asked to verify S35 on the owner's PC and laptops, and the person at the keyboard for the two steps that need eyes (and one of them needs Tiled).** It says what S35 changed, what the cloud
session has and has not checked, and what to run, in order, with the result each step should give written down *before* the run. It is the next of the documents of this kind (the shape is
[2026-12-06-s2-local-handoff.md](2026-12-06-s2-local-handoff.md), [2026-12-06-x1-local-handoff.md](2026-12-06-x1-local-handoff.md) and [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md)). Their
Rules and recipes apply here unchanged and are not repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you can find; run each executable once
(Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S35](2026-11-27-plan/cards/S35.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 1, round 2, on `wave1/d` after S2 (base `e51a56b`, the S2 tip on the merged round 1): a
`TilemapColliderComponent` that makes a `TilemapComponent` one static collider whose narrowphase asks only the cells under a body (`core/TileGrid.{hpp,cpp}`), with a per-tile shape table (`Empty`, `Solid`,
`OneWayTop`, `Slope45`), a seam rule and a spread-preserving manifold; the queries and the shape cast over the cells (`ShapeCastHit::part`, `OverlapHit::part`); one-way platforms for tiles and for any collider
(`OneWayPlatformComponent`, `core/OneWay.hpp`, `CharacterMoveOptions::dropThrough`); `MovingPlatformComponent` and `MovingPlatformSystem` (once per game tick inside the tick's `physics` step); the Tiled JSON
importer (`core/TiledImport`, File > Import Tiled Map...); the debug view's outline of a map; a `tiles` scene in `physics_bench`; `tests/smoke/tile_world.scene`; and a new suite, `test_tilecollision`. **The code to
verify** is the tip of that branch at which this file exists; the commits are in the tracker row of [2026-11-27-plan-tracker.md](2026-11-27-plan-tracker.md). This is a dated snapshot: append your results to the
Outcome at the foot, on a branch (`local-verification-s35`), and do not edit the sections above it.

## What S35 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has the entry ("S35: tilemap collision ..."); [ARCHITECTURE.md](../../ARCHITECTURE.md) 7q is the long form. In short:

- **Nothing existing moves.** A world with none of the three new components steps, saves, hashes and replays as before: the eleven pinned replays, `kCanonical`, the 29-line corpus and `physics_bench`'s six lines
  are unchanged on the cloud (below). Every changed path is entered only by an entity that carries a new component.
- **A map is one collider.** One proxy in the sweep whatever its size (the 65,536-cell cap), the cells under a body are the cells it is asked about, a cell is a box or a 45 degree prism collided by the solver's own
  functions (so a hull body is a hull against a map, not a ball). Contacts name the map and not the cell; casts and overlaps name the cell (`part`).
- **One-way is one predicate** (`OneWay::AcceptsContact` for the solver, `AcceptsCast` for the controller). **The solver's half is a heuristic** (a velocity and a depth, no history) **and wants eyes** (step 5).
- **A moving platform is moved once per tick, before the substeps, with `dt` the game tick.** A rider at 20 Hz is carried exactly (a test holds it, and holds the wrong dt as the control).
- **The Tiled importer reads a file somebody else made.** Every field name, bit position and byte order is checked against hand-written JSON and the author's memory of Tiled's documentation, **and against nothing
  Tiled wrote**: step 4 is the check that matters.
- **Moved values: none.** New pins: a tile world's four checkpoints over 600 ticks (`52b866576c32a77a` last), and `tests/smoke/tile_world.scene`'s four over 180 ticks.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb, a shared 4-CPU container: any timing here is under load and means little. Clang 18.1.3 for what is said below. Evidence (logs, outside git) is in
`/home/user/w1-evidence/S35/` on the cloud box and is not part of the branch.

| Check | Result |
|---|---|
| `SUPERSONIC_WERROR=ON` Release build of every target, GCC 13.3 and Clang 18.1.3 | no warning on either |
| `ctest` over the whole tree (`SUPERSONIC_REQUIRE_DEVICE=1` under `xvfb-run`) | 86 of 86 on both compilers; `test_hotreload` Skipped (root), `test_activation` Skipped (no audio voice) |
| `test_tilecollision` (new) | 893 checks (684 before the review pass), 0 failures; prints the tile world's hash and a line about the ray walk (step 3), equal on GCC and Clang |
| `test_tilemap` 642 (the importer), `test_serialize` 944, `test_undo` 275, `test_character` 2154, `test_debugdraw` 360, `test_simdriver` 1870 with no plugin beside it (Skipped, 1884 with one) | 0 failures each |
| `tools/check.sh docs` | the counts (84 suites), the badge, the table, the registrations, every path a document names, the tick's step names, the shader pin and the golden tables agree |
| `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` | exit 0: the eleven pinned recordings reproduce and a one-byte change in each is caught at the right tick; the seed, stall and hold probes pass |
| `bench`, `speed` (after the review pass) | exit 0 (the four held bench checksums and the six old lines equal to the base, `tiles 69a943d4e66d9aeb`; `[Counts]` and `[Sim]` of the four speed scenes exact) |
| `options`, `frames`, `validation`, `fixtures` (on the card's tip, not again after the review pass: it changed no CMake file, shader, renderer or tick step) | exit 0 (a game's view of the engine; the startup paths; layers proven loaded and the controls failed; 11 of 11 pictures) |
| The corpus, 29 lines, against `/home/user/corpus-base-w1` | `trace`, `recording.replay` and `exit` identical on all 29 lines (70 files), twice; the full-file form differs only where S2's plugin registers its two new scripts |
| `tools/verify-replay.sh --scene tests/smoke/tile_world.scene` | reproduces 180 of 180 ticks, windowed (packaged) and headless, with the same four checkpoints; the corrupted checkpoint is caught at tick 180 and at 60 |
| `physics_bench`, seven lines | the six old lines equal to the base (`e51a56b`) built on this box; `tiles 69a943d4e66d9aeb` is new (the card's own scene; `9368f9c545ce3110` before the review pass) |
| Mutants and statement-deletion sweep | `docs/planning/2026-12-06-s35-mutants/README.md` (92 named defects, 92 of 92 caught on the final run; 550 statements, 194 survived the first pass, 62 stay, each with a reason) and, for the review pass, `docs/planning/2026-12-07-s35-mutants/README.md` (62 named defects, 60 caught on the final run and 2 equivalent; the sweep of the pass's own statements) |
| **The review pass (7 December 2026)** | the findings of four reviewers (28), each reproduced and fixed or rejected with evidence: the card's "As built" has the list. **It moved the tile scene's checkpoints** at ticks 60, 120 and 180 (step 3 and step 6 have the new values; tick 0 and the tile world of `test_tilecollision` did not move) |


## What the cloud could not check

MSVC (no compiler here); a second CPU (every number below is the cloud's alone until the laptops agree); a real GPU (nothing here draws a map, and the Inspector sections and the Import popup are ImGui widgets nobody
looked at); **a map exported by Tiled** (the importer was held against JSON written by hand); **the feel of a one-way platform, a slope and a platform ride, which only a person can judge**; the games (neither
repository is on this machine); `libc++`, arm64, macOS, Android; **`tools/check.sh asan`** (no AddressSanitizer tree was built by the cloud agent: the orchestrator's step; the review pass's sweep left one statement that only the hardened
`operator[]` of that step sees, `TiledImport.cpp:204`, the guard of a write past a tileset's tile count: with the statement as it is in the tree the step must be clean).

## What to run, in order

Each step has the command in a Git Bash form and a PowerShell form, an **Expect** line, and what a failure means.

### 1. The names, in both games (an agent, five minutes, before anything is built)

```bash
for repo in <the Magic Portals checkout> <the Penumbra checkout>; do
  grep -rnE "\b(TileShape|TileGrid|OneWay|OneWayPlatformComponent|MovingPlatform|MovingPlatformComponent|MovingPlatformSystem|TilemapCollider|TilemapColliderComponent|TiledImport|kNoPart)\b" "$repo" \
    --include='*.cpp' --include='*.hpp' --include='*.h' --include='*.cmake' --include='CMakeLists.txt' | grep -v third_party
done
```
```powershell
foreach ($repo in "<the Magic Portals checkout>", "<the Penumbra checkout>") {
  Get-ChildItem -Recurse -Path $repo -Include *.cpp,*.hpp,*.h,*.cmake,CMakeLists.txt | Where-Object { $_.FullName -notmatch "third_party" } |
    Select-String -Pattern "\b(TileShape|TileGrid|OneWay|OneWayPlatformComponent|MovingPlatform|MovingPlatformComponent|MovingPlatformSystem|TilemapCollider|TilemapColliderComponent|TiledImport|kNoPart)\b"
}
```
**Expect:** nothing. The card's survey found no tilemap and no one-way platform in either game (Magic Portals' levels are converted `.tscn` built into hull, box and sphere colliders, its movers are
kinematic bodies moved by hand; Penumbra's are Ethanon scenes of boxes). **A failure means:** a game has its own symbol of one of these names: a clash at the engine pin bump, to be renamed on the game's side.

### 2. Build and run every suite on MSVC, both configurations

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
**Expect:** no warning; `100% tests passed` of 86 entries in each configuration (84 suites, `test_shaderlock` and `test_reporttext`); `test_hotreload` Skipped only if the shell is elevated, and `test_reporttext` Skipped without a JDK.
**A failure means:** the first compile error or warning is the finding. Likeliest: designated initialisers (`{.position = ...}`) and `QueryFilter{.ignore = ball}` in `tests/test_tilecollision.cpp` (C++20, which MSVC 2022 accepts with
`/std:c++20`); `std::nanf`, `std::round` and `std::snprintf` (`<cmath>`, `<cstdio>`); the scratch OBJ files the tests write under `temp_directory_path()`; `stbi_zlib_decode_buffer` in `core/TiledImport.cpp`
(declared there, defined in the vendored stb: a link error names it); `test_tilecollision` reads `tests/smoke/tile_world.scene` and needs the repository root as its working directory (the CMake sets it).

### 3. The numbers to compare on every machine

```bash
./build-msvc/tests/Release/test_tilecollision.exe | grep -E "tile world hash|ray walk|^test_tilecollision"
./build-msvc/Release/SupersonicHeadless.exe --scene tests/smoke/tile_world.scene --frames 180 --record tile.replay; grep checkpoint tile.replay
cmake -S . -B build-bench -DSUPERSONIC_BUILD_BENCHMARKS=ON; cmake --build build-bench --config Release --target physics_bench; ./build-bench/tools/bench/Release/physics_bench.exe
```
```powershell
.\build-msvc\tests\Release\test_tilecollision.exe | Select-String "tile world hash|ray walk|^test_tilecollision"
.\build-msvc\Release\SupersonicHeadless.exe --scene tests/smoke/tile_world.scene --frames 180 --record tile.replay; Select-String checkpoint tile.replay
cmake -S . -B build-bench -DSUPERSONIC_BUILD_BENCHMARKS=ON; cmake --build build-bench --config Release --target physics_bench; .\build-bench\tools\bench\Release\physics_bench.exe
```
**Expect** the cloud's lines (GCC 13.3 and Clang 18.1.3 print the same):

```
tile world hash after 600 ticks: 52b866576c32a77a (checkpoints 93d568b012a9e5f6 aa53501b0bc9c22f eae26c0974722665 52b866576c32a77a)
ray walk against exhaustive search: 3200 rays, 878 hits, 867 compared cell by cell, 18 corner grazes the walk does not visit
checkpoint 0 e74cb6683ec8acaf
checkpoint 60 00c8bcfc6d9a22cc
checkpoint 120 a137efa9511b2649
checkpoint 180 b18ad28258537230
tiles      <ms> ms/step  checksum 69a943d4e66d9aeb
```
and `physics_bench`'s other six lines equal to the base's built on the same machine (`git worktree add ../base e51a56b`, the same commands there): the cloud's are `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa 3c82297a7731e98e`
and the printed `exact 16b9f2fe6af13f97`, `casts 7ba98c5d509342f9`. **A failure means:** a different last bit somewhere in the tile narrowphase, the platform advance or the tick: **the finding the pins exist to make** (say
which checkpoint; the first of the four that differs is the tick; never re-pin). The `ray walk` line's numbers are a count of rays and corner grazes: a difference of one or two is a ray through a lattice corner that fell the
other way (name it).

### 4. A map exported by Tiled (a person, with Tiled, once)

The importer's field names, bit positions and byte order were checked against hand-written JSON and the author's memory of Tiled's documentation. This is the step that checks them against Tiled.

(The menu and shortcut names below are the author's memory of Tiled, not read from it: what matters is which layer formats and which tile transforms are written.)

1. In Tiled (any 1.10 or later), make a **16 x 16 pixel tile**, orthogonal, **finite** map of 20 x 12 tiles with a tileset of one image (any 64 x 32 PNG cut in a 4 x 2 grid, "Embed in map" ON for the first map,
   OFF for the second), three tile layers (give one the name `Ground`), and in the tileset editor give tile 0 the class `solid`, tile 1 `oneway` and tile 2 `slope45` (Tiled 1.9 and later call the field **Class**; an older
   one called it **Type**: the importer reads either, and a custom property named `collision` too).
2. Paint a floor, a platform of the `oneway` tile, a ramp of the `slope45` tile **flipped horizontally** (press X) and once **vertically** (press Y), and a tile **rotated** (press Z).
3. Export the map as **JSON** (`.tmj`, or `.json`) four times: *Tile Layer Format* **CSV**, **Base64 (uncompressed)**, **Base64 (zlib compressed)**, and **Base64 (gzip compressed)**; and once with the tileset saved as an external **`.tsj`**.
4. Open the editor (`SupersonicEngine.exe` from the repository root), File > Import Tiled Map..., choose each file in turn.

**Expect:** the CSV, uncompressed and zlib files each import the SAME map (the same cells at the same places; the rotated tile is refused by name, so first import it again with that tile removed and say what the message
said), the gzip file is refused naming the layer and saying "gzip", the external `.tsj` imports like the embedded one, the entities are named after the layers, their draw order follows the layer order, every tile with a class
has a `TilemapColliderComponent` whose table is `[1, 2, 3, 0 ...]` in the Inspector, the mirrored ramp's slope faces the other way from the unmirrored one, and a ball dropped on the floor, the platform and the ramp (Play
mode, a Sphere with a RigidBody) lands where it should. **A failure means:** a field name, a bit position or a byte order recalled wrongly: the finding is the exact text of the `.tmj` around it (send the file) and
what the importer said. Write each of the four layer formats' outcome in the Outcome.

### 5. The eyes session: tiles, one-way, slopes and a platform ride, in the editor (a person, ONE session)

Run `build-msvc\Release\SupersonicEngine.exe` from the repository root, File > Open `tests/smoke/tile_world.scene`, press Play. The scene: a floor (the floor's top is y = 1), two walls, a mound and a ramp at the right, a one-way
slab of four tiles at height 3 (a crate is thrown up THROUGH it from below and lands on it; another is dropped on it from above), a lift on a path at the left that a crate rides, a stack on the mound and a ball that rolls down the
ramp. View > Debug Draw > Colliders draws the map as its OUTLINE (every cell face no solid neighbour covers).

Judge, and write one line each in the Outcome: **the one-way slab** (the thrown crate passes up through it and lands on it; the dropped one lands; neither jitters; is a crate resting on it ever pushed down through it?);
**the solver's one-way rule** (it is a heuristic, ARCHITECTURE.md 7q: start a crate partly inside the slab (set its Transform in the Inspector before pressing Play) from the side, from below and from above, and watch which way it goes: the rule is "a body that began the
step more than 3 cm inside it is already through"); **slopes** (the ball rolls down the 45 degree ramp without hopping at the foot or at the top; a crate pushed up it; the join of the ramp and the floor, which the cloud says "can
kick a fast body" and has no test for: roll a ball and a crate fast through it and say what happens); **the seams** (a crate and a ball pushed along the floor at speed never stop at a join between two tiles); **the lift** (a
crate rides it without sliding or hopping at either end and during the 30-tick wait; a character from S2's `PlatformerDemo.scene` on it: the carry is S2's, the motion S35's); **the outline** (no line is drawn between two
solid tiles; the slab's underside is drawn); **the Inspector** (select the map: a Tilemap Collider section with Thickness, Layer, Collides With, Is Trigger and the shape table as a grid of buttons that cycle
Empty, Solid, One-Way, Slope; a warning line in amber when the entity has no Tilemap, when another collider wins, and when the scale is not uniform; "+ Add Component" lists Tilemap Collider, One-Way Platform and Moving Platform;
select the lift: a Moving Platform section with a waypoint list, Use Current Position, Add Waypoint and Remove, and a warning when it is not kinematic) and **undo** (each edit undoes and redoes; Play then Stop puts the lift back at its first waypoint).
**Known and expected:** a script cannot ask a character to drop through a one-way platform (`dropThrough` is a C++ option of `CharacterController::Move`; no script ABI changed); the Tiled importer's entities have
no physics body of their own (the map is static); a non-uniform scale is collided as its largest axis.

### 6. The replay of the tile scene, on the laptop with a GPU

```bash
bash tools/verify-replay.sh --exe build/Release/SupersonicEngine.exe --packaged --scene tests/smoke/tile_world.scene --frames 180 \
    --expect-checkpoints 0:e74cb6683ec8acaf,60:00c8bcfc6d9a22cc,120:a137efa9511b2649,180:b18ad28258537230
bash tools/verify-replay.sh --headless --exe build/Release/SupersonicHeadless.exe --scene tests/smoke/tile_world.scene --frames 180
```
```powershell
pwsh tools/verify-replay.ps1 -Config Release -Scene tests/smoke/tile_world.scene
pwsh tools/verify-replay.ps1 -Headless -Config Release -Scene tests/smoke/tile_world.scene
```
**Expect:** `Replay reproduces, and a one-byte change is caught at the right tick.` on both (the PowerShell forms are written and NOT RUN on the cloud, no `pwsh` here), and the packaged run's checkpoints equal the
pinned four (the cloud's windowed and headless runs agree with each other). The scene reads no input: this proves reproduction and detection and nothing about input.

### 7. Both games against the new engine pin

Magic Portals' suites on the laptop that holds `out/` (`test_mp_timebase`, `test_mp_player`, `test_mp_movers`, `test_mp_contact_order`, `test_mp_hinge`, `test_mp_routes`) and Penumbra's `test_pn_all`, against this branch as the engine pin.
**Expect:** no golden moves: neither game has a tilemap collider, a one-way component or a moving platform, and every changed engine path is entered only by one. **A moved golden is a defect of S35, not an update.**

### 8. The list of Wave 0 and Wave 1 handoffs still open

[2026-12-05-local-testing-queue.md](2026-12-05-local-testing-queue.md) is the index. This file does NOT edit it: the rows for it are at the foot of this file ("Rows for the queue"), for whoever appends them.

### 9. What the review pass changed, to look at (a person, once, ten minutes, in the editor)

The review pass fixed things that tests hold and that a person can see go wrong; this is the look.

1. **A small fast ball over a seam.** In `tests/smoke/tile_world.scene`'s floor (or any map with a solid collider and a table of solid), add a sphere of radius 0.1 with the default restitution and drop it from 3 to 6 m onto the floor
   at a column seam (x = 3.00, 4.00...), a dozen times, moving it along the seam a little each time. **Expect:** every ball lands and rests on the floor (before the pass, about one in five fell through). Then drop one a few centimetres past a seam:
   it lands with no sideways kick and no spin.
2. **A map imported at a small tile size.** In Tiled, a map of 8 x 8 pixel tiles with a `solid` floor; File > Import Tiled Map... with 'Pixels per unit' 16 (the default), and drop a ball on it. **Expect:** it rests ON the drawn floor, not above it
   (the collision grid used to be twice the size it was drawn at).
3. **A one-way row and a solid ceiling in ONE map.** A level of one tilemap with a `oneway` row and a `solid` ceiling above it; press Play and jump a character (the controller's demo scene, or your own) up through the row into the ceiling. **Expect:** it
   passes the one-way row and is stopped by the ceiling (before the pass, the whole map was ignored for that jump and the character went through the ceiling), and walks past a one-way ledge into a wall of the same map and is stopped by it.
4. **A lift of one-way tiles.** A map of four `oneway` cells with a Rigid Body (Kinematic) and a Moving Platform going up, a crate on it. **Expect:** the crate rides it (before the pass it fell through).
5. **Add Component > Moving Platform on a crate** (a body that is not Kinematic). **Expect:** the crate stays dynamic and the log says why; the Moving Platform section's 'Make it Kinematic' button does it on purpose. Remove Component on a platform that is
   carrying something stops it carrying.
6. **A tileset class typed as a person types it.** In Tiled give a tile the class `Solid` (capital) and another `Water`: **Expect:** the first is solid; the log says that `Water` is not a class the importer knows.

**A failure means:** the item's own sentence; say which of the six and what you saw.

## Rows for the queue

For whoever appends them to `docs/planning/2026-12-05-local-testing-queue.md` (its Section 3 format: row, what, where, who, expect); Section 8 of the queue says each wave appends its rows as W1.nn, so the numbers below are
S35's own and are renumbered there.

| Row | What | Where | Who | Expect |
|---|---|---|---|---|
| S35.01 | Both games grepped for the new names | both | agent | nothing |
| S35.02 | Build and run every suite, MSVC, Debug and Release | both | agent | 86 entries; zero warnings |
| S35.03 | The numbers `test_tilecollision` prints, the tile scene's four checkpoints through `SupersonicHeadless` (the review pass's values), and `physics_bench`'s `tiles` line and the six old ones against the base | both | agent | the cloud's lines in step 3 |
| S35.04 | **A map exported by Tiled** in four layer formats and an external `.tsj`, imported | one | person with Tiled | step 4's Expect |
| S35.05 | The eyes session on `tile_world.scene`: one-way, slopes, seams, the lift, the outline, the Inspector, undo | one | eyes | the Outcome's lines |
| S35.06 | `verify-replay.sh` on the tile scene with a GPU, packaged and headless | one | agent | reproduces; the corrupted checkpoint caught |
| S35.07 | Both games' suites against this branch as the engine pin | both | agent | no golden moves |
| S35.08 | The review pass's eyes items (step 9): a small fast ball over a seam, a map imported at 8 pixels, a one-way row under a solid ceiling of ONE map, a lift of one-way tiles, the Add Component menu on a crate | one | eyes | step 9's Expect |
| S35.09 | `tools/check.sh asan` on this branch (the importer's hostile tilesets and the tile branch included) | cloud or any | orchestrator | clean; ONE statement is held by it alone (`TiledImport.cpp:204`, the sweep ledger) |

## Outcome

(empty: to be filled in by the local agent, on a branch, below this line)

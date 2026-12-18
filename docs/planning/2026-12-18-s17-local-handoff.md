# Local verification handoff: the transform memo, interpolation authored and cut, and the held repair of the final checkpoint (S17, steps 1 to 5), 18 December 2026

**Read this first if you are the agent asked to verify S17 on the owner's PC and laptops.**
It says what S17 changed, what the cloud session has and has not checked, what it could not implement or test at all, and what to run, in order, with the result each step should give
written down *before* the run. It is a document of the same kind as the others in this directory ([2026-12-13-s14-local-handoff.md](2026-12-13-s14-local-handoff.md),
[2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) and the ones they list). Their Rules and recipes apply here unchanged and are not repeated: a failing check is a finding and never a number
to re-pin; a moved value in a game is the most important thing you can find; run each executable once (Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler,
CMake and SDK versions; report on a branch, not `main`.

The work is [card S17](2026-11-27-plan/cards/S17.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 3 lane C, on branch `wave3/c`, on top of X6 (`a07d68b`).
**The code to verify** is the tip of that branch at which this file exists. **Nobody has looked at any of it on a real screen: the cloud has no eyes, and everything below that says "look" is the part that is yours.** The commits:

| Commit | What |
|---|---|
| `5c47a67` | the card, with the decision rule for the memo written before any number |
| `1536f3b` | step 1: `tools/bench/transform_bench.cpp` and `tests/LegacyTransform.hpp`, the unmodified pass copied verbatim as the oracle |
| `1fd6d81` | step 2: `TransformMemoComponent` (`core/TransformMemo.hpp`) and its use in `TransformSystem::UpdateWorldTransforms`; `test_hierarchy`'s oracle |
| `a8fb943` | step 3: `InterpolationSystem::Snap` and `SnapAll`; `teleportDistance` and `snapPending` on `InterpolatedTransformComponent` and `InterpolatedCameraComponent` |
| `4358fb2` | step 4: the `"Interpolated"` scene key, the inspector's Interpolated section and Add Component entry, `PhysicsSettings::interpolateDynamicBodies` (default off) with the engine's `automatic` components |
| `741743c` | step 5, **held, not landed**: `docs/planning/2026-12-18-s17-held/` (the failing test, the fix, the old and new values) |
| `c159c0a`, `aa8c852` | the cases the mutation pass and the statement sweeps asked for; `docs/planning/2026-12-18-s17-mutants/` |
| the commit after `aa8c852` | `transform_bench` draws its random numbers one statement at a time (the Clang gate found two worlds from one seed) |
| the closing commit | ARCHITECTURE, README, AGENTS, UPGRADING, the card's As built, the tracker row and this file |
| `aca2438`, `6e930eb`, `716771f` | **review pass:** a write made to a switched body outside a tick is kept (per number, bit for bit), a tick never reads the drawn pose through the cached world matrix, a body that gains a child between ticks is given the world's matrix; `Components.hpp` gains `drawnPosition`, `drawnRotation`, `drawnScale`, `drawn` on `InterpolatedTransformComponent` |
| `6acb39c` | **review pass:** `"Interpolated": false` and `null` (and a number, a text, an array) no longer opt an entity in; the hostile shapes are counted |
| `0c328ac` | **review pass:** the inspector's "Keep On This Entity" button removed (it could not keep anything); the switch's tooltip and `PhysicsSettings.hpp` say the FINAL checkpoint changes |
| `ce4cda9`, `0e3d2cd` | **review pass:** the cases its mutants and sweeps asked for |
| `70e99d9` and the commits after it | **review pass:** 21 mutants and the sweeps (`docs/planning/2026-12-18-s17-mutants/`), then documentation: UPGRADING, ARCHITECTURE, the card's review note, the tracker row and this file |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the other records in this directory this is a dated snapshot: append your results to the
Outcome at the foot, on a branch (`local-verification-s17`), and do not edit the sections above it.

## What S17 is, in the terms a game sees

1. **The transform pass remembers.** `TransformSystem::UpdateWorldTransforms` keeps a `TransformMemoComponent` (168 bytes, runtime only) on every transformed entity and answers an entity whose local transform and left operand are the same BITS without recomputing it.
   The matrices are the old pass's bit for bit (every finite value, infinity, signed zero and subnormal exactly, on GCC and Clang; a NaN lane's sign and payload are the compiler's and the translation unit's, and under Clang 18 they differ between the old and the new pass even compiled alike: UPGRADING, S17 step 2), `WorldTransformComponent::matrix` is written on every call as before, and `SimCounts` still counts a hit as resolved, so nothing printed or pinned moved.
   A world nothing moved resolves about 1.7 to 2.9 times faster; the first pass after EVERYTHING moved is 6 to 21 percent SLOWER, and per frame (the application makes two passes) it is about 1.1 to 1.4 times faster. **That last is a deviation from the card's own decision rule, which read "at most 5 percent slower on the 100-percent scene" for one pass; it is the owner's to overrule (V3).**
2. **A teleport is a cut.** `InterpolationSystem::Snap(registry, entity)` and `SnapAll(registry)`, and `teleportDistance` on either interpolated component (0 is off): the next tick's move is drawn as a jump, not a slide. Nothing the simulation can see is written. Field names of the two components are unchanged; two or three fields are appended.
3. **Interpolation is authored.** A scene or prefab key `"Interpolated": {"TeleportDistance": d}`, the editor's Interpolated section and Add Component entry (one undo step each), and **`PhysicsSettings::interpolateDynamicBodies`** (inspector checkbox "Interpolate Dynamic Bodies" beside Ground Plane, scene key `"InterpolateDynamicBodies": true`, default OFF): when on, every non-kinematic body with no parent and no children is drawn between its last two ticks. It is presentation: not in the state hash, not in a recording, and what a tick reads is the world's value (a write made between ticks is kept, a switched body's cached matrix is the world's, not the drawn one); **the one place it shows is a recording's FINAL checkpoint, which hashes the drawn pose (H3, step 5 below) and so changes with the switch on even at one frame cadence** (V8).
4. **Step 5 is not in the tree.** A recording's FINAL checkpoint hashes the drawn pose of an interpolated entity (H3), so a recording of an interpolated world reproduces at the frame cadence it was recorded at and can read as a divergence at its LAST checkpoint at another one (H7). Step 4 makes that reachable from a scene file. The repair is eleven lines and a failing test, both written and kept; **landing it moves seven corpus values and the pins of `tools/check.sh replay` and `test_simdriver`, so it is yours to decide (V8).**

Script ABI: none. Penumbra (pin 1a05128) interpolates itself and adopts none of it; Magic Portals (pin 1fc77be) adds the component in code and assigns a fresh `PhysicsSettings` every tick, so the switch cannot reach it. Neither repository was available to the cloud session.

## What the cloud checked, and how far that goes

GCC 13.3, Release, `SUPERSONIC_WERROR=ON`, Linux x64, Mesa lavapipe under Xvfb; Clang 18.1.3 for the build and the touched suites. Logs are in `/home/user/w3-evidence/S17/` on the cloud box (outside git).

- **Build:** every target builds with no warning (GCC), and `SupersonicCore`, the touched suites and `transform_bench` build with no warning under Clang 18.
- **ctest:** 94 entries, 92 pass outright and two end Skipped for the reasons they always do here (`test_hotreload` as root, `test_inputmap` with no decimal-comma locale). The touched suites' last lines: `test_hierarchy` 173 (was 84), `test_determinism` 548 (380), `test_serialize` 1361 (1287), `test_undo` 454 (427), `test_simdriver` 1957 (unchanged by S17; 1943 with no plugin beside it); the same counts under Clang.
- **The tick did not move:** `tools/check.sh replay` exit 0 with all eleven pins and every corrupted-checkpoint control caught; the corpus compare against the Wave 1 base identical on all 29 lines (70 files, `trace,recording.replay,exit`); `physics_bench`'s four checksums equal the recorded ones; `tools/check.sh speed` equal to `counts.json` exactly (so the memo moved no flow). `tools/check.sh docs` passes.
- **Failing first:** the memo's cases against a pass with no memo (11 failures), the snap and teleport cases against stub bodies (10 of 423), the authoring cases against fields with no codec and no system, and step 5's test against today's checkpoint (`Replay diverged at tick 190`). Every new case that the mutation pass or the sweeps asked for failed against the mutant first.
- **Mutants and sweeps:** 40 mutants (39 caught, one equivalent) and statement sweeps over the new code, then 21 more for the review pass's fix (20 caught, one equivalent) and sweeps over the new pure functions (three alive statements, each now a case): `docs/planning/2026-12-18-s17-mutants/README.md`.
- - **The review pass's gates** (after the two independent reviews; logs in `/home/user/w3-evidence/S17/review_fix/`): the same build, ctest (94 entries, 92 pass, two Skipped), `replay` (every pin and control), the corpus (29 of 29 lines identical to the Wave 1 base), `headless`, `bench` (four checksums), `speed` (exact), `docs`, `frames` and the fixtures diff (11 of 11 identical) all held at the review pass's last code commit, with `test_determinism` 548 and `test_serialize` 1361; Clang 18 builds and passes the touched suites (`test_speed` 465 there because its allocation ceiling has no Clang row: NOT CHECKED, as before). `transform_bench` was run twice more on a box with a load average of 4: all 18 checksums equal V3's table, the ratios as restated above.
- **The other step gates:** `tools/check.sh options` exit 0 (editor, plugin and tests off; `SupersonicHeadless` there; a game's view of the engine, with its control); `tools/check.sh frames` exit 0 (the picture twice, activation, failed start, startup paths, `--no-audio`, the UI fonts); `python3 tools/fixtures.py diff` between a pre-S17 gate engine and this tip: 11 of 11 fixtures identical (the memo and the interpolation draw nothing the fixtures show); `tools/check.sh headless` exit 0 (the four pins and K9 to K12 through `SupersonicHeadless`, two processes beside one plugin, the exit table, the link check with its controls); `git status -- assets/shaders` empty (no GLSL and no blob touched, so no trip to the owner's PC). Not run: an AddressSanitizer tree (left to the wave's integration gate), `tools/check.sh validation` (S17 changes nothing that is drawn), and `tools/check.sh corpus` (the windowed host against the headless one, line for line; the compare of the windowed host against the Wave 1 base above is the half that bears on S17).

**What that does not say.** No MSVC build, no second CPU, no Magic Portals suite, no picture of an interpolated entity, and no inspector widget has been run or looked at. The oracle of `test_hierarchy` and the bench's checksums are the cross-compiler evidence for the memo: GCC and Clang agree on all 18 bench checksums; MSVC is a prediction.

## What the cloud could not implement or test

- **Step 5.** Held on purpose (above). Its patches apply to this tip; whether to land them, and what re-pinning frozen files means for the corpus base, is the owner's.
- **The inspector's widgets** (Interpolated section, Add Component entry, the checkbox, the engine-made note): no suite has an ImGui seam (the review pass removed the one widget that could not work, a "Keep On This Entity" button). The codec, the system and the undo commands under them are tested; the widgets are V6.
- **A teleport not sliding, on a real screen** (V5), and the switch's glide at a refresh rate above the tick rate (V6): the cloud has no eyes and its lavapipe runs at a software frame rate.
- **MSVC and both laptops' CPUs** for the oracle, the bench, and every pin (V1 to V3).
- **Magic Portals' three suites against the new engine** (V4): the repository is not on the cloud box.
- **The statement of what Penumbra or Magic Portals record.** If either has recordings with interpolated entities, V8's decision touches them; the cloud cannot know.

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 94 entries (92 suites, `test_reporttext`, `test_shaderlock`) pass; `test_hotreload` RUNS for a user who cannot write into the plugin folder (V1) and `test_inputmap` may end Skipped; last lines as listed above | no platform-conditional code in S17 |
| `test_hierarchy` on MSVC | 173 checks, 0 failures | the oracle compares every `matrix` with the unmodified pass bit for bit except that a NaN is any NaN: the sign of a NaN differs between two compilations of one product even on GCC, and between the old and the new pass under Clang 18; a failure on a number that is NOT a NaN is the most important finding there is |
| `MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo` and K9 to K12 replays | the pins of `tools/check.sh replay`, unchanged, on MSVC and on both CPUs | the memo is bit-identical and the interpolation changes are runtime-only |
| `transform_bench`, exit status | 0 on every machine (old and shipped matrices equal for every scene) | the oracle |
| `transform_bench`, the checksum column | the 18 values in V3, on every machine and compiler | the worlds no longer depend on argument evaluation order; DetMath has no libm. A difference on MSVC or another CPU is a cross-compiler finding, never a value to change |
| `transform_bench`, the ratios | a world nothing moved about 1.7 to 2.9x faster; the first pass after everything moved SLOWER by 6 to 21 percent; the second pass about 1.5 to 3.4x faster (1.9 to 3.4 on an idle machine); per frame (first plus second) 1.1 to 1.4x faster at 100 percent. Timings move with load: only the checksums are a gate | the cloud's CPU; other CPUs may differ, and a laptop where the per-frame figure is NOT faster is the case that would overrule the memo |
| Magic Portals' `test_mp_pictures`, `test_mp_layer`, `test_mp_routes` | none moved | the matrices are the old pass's bits and the new fields are appended (V4) |
| the editor, Interpolated component, distance below one tick's move | the entity steps tick to tick instead of gliding | every move is a cut |
| the editor, "Interpolate Dynamic Bodies" on | dynamic bodies with no parent and no children glide at a refresh rate above 60 Hz; off, they step | see V6 |
| the editor, the box ticked, Play, Pause, a crate's position nudged | it stays where it was put, on the paused frame and after Resume or Step (review pass; before it, the nudge was put back at the next tick) | V6.2 |
| a scene with `"Interpolated": false` or `null` on an entity | the entity is not interpolated (review pass; before it, it was) | V6.5 |
| `SupersonicHeadless` on MainScene, 240 frames, with and without `"InterpolateDynamicBodies": true` in its `Physics` block | every PERIODIC checkpoint equal; the FINAL checkpoint different even at one cadence (1/60: `a325a94796efdb26` off, `99c6e16f0c5aecc7` on; GCC 13.3, this CPU) | H3: the final checkpoint hashes the drawn pose. A machine whose periodic checkpoints differ is a finding; the final one differing is the documented consequence (V8) |
| `step5-failing-test.patch` applied to `tests/test_simdriver.cpp` | 1 failure: `Replay diverged at tick 190` (the numbers differ per machine; the tick does not) | H3 and H7 |
| both step 5 patches applied | the new test passes and 27 failures remain, all of them pins and oracles that hold the old values | V8 |

## The checklist

Every command is run from the repository root, in PowerShell (Windows) and, where it differs, in Git Bash.

### V1: Build and every suite, MSVC (once), and `test_hotreload` as a user who cannot write to the plugin folder

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Git Bash is the same. Expect zero warnings and 94 entries in each configuration, with the counts of the list above. **A Debug run matters here:** MSVC's CRT asserts and checked STL are on, and `test_hierarchy` builds and destroys thousands of entities and hierarchies (a destroyed parent, a malformed cycle, a lost transform), `TransformMemoComponent::holds` reads a `float[9]` by reference and `memcmp`s sixteen floats, and the codec reads a key into a component that may already exist; an abort is a finding.
`test_hotreload` as a user who cannot write into the plugin folder: `ctest --test-dir build -C Release -R test_hotreload -V`; expect it to pass.

### V2: The tick did not move (MSVC Release, and both laptops' CPUs)

```
pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
bash tools/check.sh replay        # Git Bash or Linux; every pin, with its corrupted-checkpoint controls
bash tools/check.sh speed         # Git Bash or Linux, with Python: counts must equal tools/speed/counts.json exactly
```

Expect the checkpoints unchanged and every control caught at its tick. If a pin moved, stop: S17 changes no tick and a moved pin on one machine only is the most important finding there is. `check.sh speed`'s `transforms` column (20004 for `cubes_10k`) is the proof that the memo counts a hit as resolved.

### V3: The transform bench, on each machine, and the owner's ruling on the memo

```
cmake -B build-bench -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_BUILD_BENCHMARKS=ON
cmake --build build-bench --config Release --target transform_bench
build-bench\tools\bench\Release\transform_bench.exe
```

Git Bash on Linux: `cmake -B build-bench -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_BENCHMARKS=ON && cmake --build build-bench --target transform_bench && build-bench/tools/bench/transform_bench`.
Run it once on an idle machine; copy the table into the Outcome. Expect exit status 0 and these checksums (the last column), the same on every compiler and CPU:

```
2000 flat 0%  f8793fd5ed48ff32   2000 flat 10%  c90ef72388e2ad97   2000 flat 100%  7823c93ec752a388
2000 chains4 0%  b06dfc75324bb205   2000 chains4 10%  a474cd39c1a3880c   2000 chains4 100%  b59b1b20449130b6
10000 flat 0%  8d953b9113af2b6a   10000 flat 10%  4edb8f6d3523f4cc   10000 flat 100%  0fad6c7e87bad05b
10000 chains4 0%  61c6ab6b15971819   10000 chains4 10%  abc73acdbd03bfed   10000 chains4 100%  66dec85d42b330e5
50000 flat 0%  355b05fceb2350a4   50000 flat 10%  6427a4e87c8fb5c1   50000 flat 100%  f6dda12c56f96654
50000 chains4 0%  a916e7c161f3543a   50000 chains4 10%  53d07ea7dab8a16f   50000 chains4 100%  449e11cdf6a93588
```

And, for the ruling: the "x" columns. On the cloud's CPU (six kept runs, a quiet box and a loaded one): untouched world 1.7 to 2.9, the second pass 1.5 to 3.4 (1.9 to 3.4 quiet), the first pass at 100 percent 0.79 to 0.93 (that is, 7 to 21 percent slower; one scene once read 1.07), and old first plus old second over new first plus new second at 100 percent 1.1 to 1.4. **If a laptop's per-frame figure at 100 percent is below 1.0, or the first-pass figure is much worse than 0.8, say so: the memo is removable by deleting its marked calls in `TransformSystem.cpp`, and the decision rule's one-pass reading would then have been right.** A checksum that differs from the table is a finding.

### V4: Magic Portals' three suites against this engine (an agent with that checkout)

Point Magic Portals' `engine/` at this tip (it adds the engine as a subproject) and run `test_mp_pictures`, `test_mp_layer` and `test_mp_routes`. They call `UpdateWorldTransforms` at `test_mp_layer.cpp:6024`, `:6467` and `test_mp_routes.cpp:692` and read `.matrix` (item text; the cloud has not seen the repository).
Expect **none moved**. Also expect it to compile unchanged: the appended fields are at the end of both interpolated components, every old field keeps its name, type and default, and its pokes (`captured = false`, rewriting `previous*`) still mean what they meant. A game that enumerates every component of every entity sees one more (`TransformMemoComponent`). Record which tests moved, if any, and why.

### V5: A teleport does not slide (any machine with a window; a display above 60 Hz is best)

Open the editor on `assets/scenes/MainScene.scene`, select an entity a built-in script moves every tick (the oscillating one), Add Component, Interpolated. With Teleport Distance 0, press Play: the entity glides on a display above 60 Hz. Set Teleport Distance below one tick's move (try 0.01): it now advances in tick-sized steps, because every tick's move is a cut. Set it to 0 again and it glides.
That is the cut working; the cloud's tests prove the arithmetic and have no eyes. Also try a distance larger than any move (100): it glides as it did. `Snap` and `SnapAll` have no script call (ABI none), so only the distance is reachable from the editor.

### V6: The inspector and the switch, hands on (both laptops)

1. Select an entity; Add Component shows "Interpolated"; adding it shows the Interpolated section with Teleport Distance; drag it; Edit > Undo takes one step back, Redo one forward; remove the component from its header; the entity is back where the simulation has it (not where the last frame drew it).
2. Physics settings, beside Ground Plane: tick "Interpolate Dynamic Bodies"; Play a scene with falling crates on a display above 60 Hz: they glide; select one: its Interpolated section says the engine made it and that it is not saved, and points to Add Component; there is no button. Stop: nothing is left in the scene.
   **Pause, then nudge (review pass):** with the box ticked, Play, Pause, and drag a crate's Position (inspector or gizmo) a clear distance: it stays where you put it, on the paused frame and after Resume or Step (it must not jump back to where it was drawn). Do the same to its Rotation and Scale alone: only that number changes and the position does not move.
3. Save the scene with the box ticked: the file has `"InterpolateDynamicBodies": true` in its `Physics` block and **no** `"Interpolated"` key on any entity the switch made; an entity you gave Add Component > Interpolated in EDIT mode has `"Interpolated": {}` (Teleport Distance shown and editable, also while the box is ticked and the scene plays). Reopen it: the same. Untick the box and save: the key is gone, and a scene saved without ever touching the box is byte for byte what the old editor wrote.
4. A body with children stays out of the switch (its children would read the drawn pose, H1 x H3): confirm a crate with a child collider is not made interpolated by the box.
5. (review pass) Hand-edit a scene so one entity has `"Interpolated": false` and another `"Interpolated": null`, and open it: neither entity shows an Interpolated section (before the review pass both were interpolated).
6. (review pass) Hover the Interpolate Dynamic Bodies checkbox: the tooltip says periodic checkpoints are the same on and off and the FINAL checkpoint is not.

### V7: The hazard, by hand (any machine; this is step 5's evidence on yours)

On a scratch branch: `git apply docs/planning/2026-12-18-s17-held/step5-failing-test.patch`, build `test_simdriver`, run it from the repository root. Expect exactly one failure: `Replay diverged at tick 190` (the two hash numbers differ per machine; a failure at another tick, or no failure, is a finding). Then `git apply docs/planning/2026-12-18-s17-held/step5-fix.patch` and rebuild: the new case passes and 27 failures remain in `test_simdriver`, each a pin or an oracle that holds the old final checkpoint.

### V8: The owner's decision on step 5

The values it moves, each the LAST checkpoint of its recording (every periodic checkpoint and every non-interpolated line is identical): K11a `5ad917664ecb9e2a` to `f53110626d660e0e`, K11b `dc4a67859e950593` to `a2a03d74d31e2069`, K11c `f15c249421da6486` to `0cf8dd6dbe44e09b`, K11d `5cc1cf55bf80b724` to `9aeeb8985b0e3984`, K12 `6bebd6f7cb43fb22` to `90d01406ccc295e8`; K16a and K16b exit 1 to 0; `tools/check.sh replay`'s interpolated pin `287:5ad917664ecb9e2a` to `287:f53110626d660e0e`; 27 failures in `test_simdriver`.
The fix is eleven lines and removes H3 and H7 for good; the cost is re-pinning frozen files and re-recording the corpus base (`docs/planning/2026-12-18-s17-held/README.md` lists each). Step 4 makes the hazard reachable from a scene file and a checkbox, which is the argument for landing it. **Measured at the review pass** (`SupersonicHeadless`, MainScene, 240 frames, the scene copied with `"InterpolateDynamicBodies": true` in its `Physics` block): the final checkpoint differs with the switch on at ONE cadence (1/60: `a325a94796efdb26` off, `99c6e16f0c5aecc7` on; 0.04: `0653eab9f9bb70da` off, `38d144d8e96f2442` on; 0.0137: `14f74aa1e6febb33` off, `fc9f073f0798dab1` on), every periodic checkpoint equal on and off in all three. So until it is decided, the box is off by default, the tooltip and UPGRADING say so, and a game with recordings should not tick it. The alternative to landing step 5 is to leave the box documented and unticked. Decide, and if yes, do it as its own commit with an UPGRADING Behaviour entry carrying the table above, after V7 has been seen on your machine. Record which games have recordings with interpolated entities (the cloud cannot know).

### V9: What is not built, for the owner to rank

- A script call for `Snap` (the script ABI was not touched; `ctx->...` would need a minor).
- A static-hint flag on a transform (the memo answers the same question without one; no consumer asked).
- Interpolating a parent with children by default (left to be authored: V6.4).
- `RestoreAuthoritative` for the editor's scrub and the time-travel debugger (they read the drawn pose between ticks by design: the debugger records the drawn pose, so a rewind of a switched body lands where it was DRAWN and the world resumes from it, review pass).

## Outcome

*(empty: to be filled in by the verifying agent)*

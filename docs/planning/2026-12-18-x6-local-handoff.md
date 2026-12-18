# Local verification handoff: emitter shapes, bursts, play control (X6, steps 1 to 6), 18 December 2026

**Read this first if you are the agent asked to verify X6 on the owner's PC and laptops.**
It says what X6 changed, what the cloud session has and has not checked, what it could not implement or test at all, and what to run, in order, with the result each step should give
written down *before* the run. It is a document of the same kind as the others in this directory ([2026-12-13-s14-local-handoff.md](2026-12-13-s14-local-handoff.md),
[2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) and the ones they list). Their Rules and recipes apply here unchanged and are not repeated: a failing check is a
finding and never a number to re-pin; a moved value in a game is the most important thing you can find; run each executable once (Smart App Control); absolute paths for screenshots; record
each machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch (`local-verification-x6`), not `main`.

The work is [card X6](2026-11-27-plan/cards/X6.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 3 lane C, on branch `wave3/c`, on top of `58e2008` (the Wave 2 local-testing queue).
**The code to verify** is the tip of that branch at which this file exists. **Nobody has looked at any of it on a real screen: the cloud has no GPU, no eyes and no second CPU, and everything
below that says "look" is the part that is yours.**

| Commit | What |
|---|---|
| `8b88c9b` | the card |
| `2d288e3` | step 1: a default emitter pinned whole, on the unmodified code |
| `c63792e` | step 1b, 1c: a parented emitter is born at its WORLD position (`TransformSystem::CurrentWorldMatrix`); the particles a full frame refuses are counted and logged (`Stats::particlesDropped`, `Dropped draws`); the suite `test_emitters` |
| `3dd01d6` | steps 2 to 4: the seed, the shapes and directions, the bursts, the run, play control, the codec for them; `PlayMode::Play` starts every emitter over |
| `5aaa33a` | step 5: the inspector (`EmitterInspector`), the Edit-mode preview, the suite `test_emitterui` |
| `8aad9a1` | step 6: script ABI 14.13, the emitter block (`ctx->emitter`), the sample `EmitterDemoScript` |
| `9e0b67a` | the cases the mutation pass and the first statement sweeps asked for (a prewarm is played once and is the steps of the run it replaces, a frame that is not a time changes nothing, `CurrentWorldMatrix`'s edges, a reset forgets a half-spawned particle, the Add button stops at the cap, a typed value obeys the floor); `ParticleSystem`'s refused-particle count is `RenderSystem::CountRefusedParticles`, a function a suite can call |
| `7ee18a5` | the cases the inspector's statement sweep asked for (every authored field's widget writes that field and no other, a burst row's four fields, which fields each shape and direction shows, the status line `EmitterInspector::StatusLine`, the burst count) |
| `7d263cb` | a preview that is not editing steps nothing, on every frame (the inspector sweep's survivor in `EmitterPreview::Drive`) |
| `9aff62d` | every shape and direction word, and the older emitter fields, held by `test_serialize` (the codec sweep's survivors) |
| the closing commit | the mutants' folder (62 mutants, the sweeps' tables, the harness), the card's As built, the tracker row, the plans index, UPGRADING, this file |
| `0c5e670` to `3c0472b`, and the review pass's closing commit | the review pass (12 findings from two readers, the card's "Review and fix pass"): the claim of one seed one fountain says what was measured; the sample plugin's count is clamped before the int cast; a burst's `Count` and `Cycles` are counts (`asCount`); a prewarm is bounded in span and work (`PlanPrewarm`); a switched-off emitter is not previewed; the tooltip; two UPGRADING sentences; `test_emitterui`'s floor; 16 more mutants (78 patches, all applying at the tip) |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the other records in this directory this is a dated snapshot: append your results to the
Outcome at the foot, on a branch, and do not edit the sections above it.

## What X6 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has four X6 entries (step 6, step 5, steps 2 to 4, step 1; newest first). In short:

- **Neither live game uses the engine's emitter** (the item's own search; the repositories are not on the cloud box, so it was not re-run; Penumbra pin 1a05128, Magic Portals pin 1fc77be). `AllPasses.scene` and `MainScene.scene` each carry one default emitter, and their pictures must not move.
- **A parented emitter's particles are born at the emitter's world position** (they were born at its local offset, as if that were world space). An unparented emitter is unchanged to the bit.
- **A default emitter is the emitter it always was**: no key of a scene file changes (new keys are written only when they differ from their default), its fountain is the same three `3k + j` draws, and its first update is the same arithmetic.
- **New authored fields**: `seed`, `shape` (Point, Sphere, Hemisphere, Cone, Box, Circle in the XY plane, Rectangle, Edge) with `shapeSize` and `shapeShell`, `coneAngle`, `direction` (Legacy, Outward, Axis, Spread) with `directionAxis`, `speedMin`/`speedMax`, `duration`, `loop`, `prewarm`, `playOnAwake`, `bursts`.
- **Play control** (`ParticleSystem::Play/Pause/Stop/Clear/Burst/Preview`), runtime only, presentation, in no hash and no recording. `PlayMode::Play` starts every emitter over.
- **The editor**: every field in the inspector, a burst list, a preview row (Play, Pause, Stop, Clear, Burst, the state, the live count), and an Edit-mode preview of the SELECTED emitter that has been started. Emit Rate and Lifetime are no longer clamped to 1..100 and 0.1..10.
- **Script ABI 14.13**: `ctx->emitter` (`play`, `pause`, `stop`, `clear`, `burst`), writes only. The context is 184 bytes at 14.13 and 192 in the merged tree, where S18's 14.12 `animationEx` sits before `emitter` and S16's 14.14 `camera` after it; this lane's own tree, with no 14.12, measured 176 (168 before).

**Values that moved on purpose: none.** The replay checkpoints, the corpus traces, the bench's four checksums and every fixture picture are as they were (the cloud's numbers are below). **New numbers to compare on your machines (not pins):** none are asked for; the one recorded bit pattern that is a pin on a second compiler is the default-emitter fingerprint of `test_particles` (V1).

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb unless a line says otherwise. Every log is in `/home/user/w3-evidence/X6/` on the cloud box and is not in git.

The table is the run at the end of the implementation (tip `9aff62d` and its documents); the review pass changed code afterwards and every gate was run again, in the table under "Re-run after the review pass" below, which supersedes it where the two differ in a count.

| Gate | What it showed |
|---|---|
| A WERROR build of every target, GCC 13.3, Release | exit 0, 120 steps, no warning |
| `ctest` over the whole tree, `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1` under `xvfb-run -a` | 94 of 94 entries ran, 92 passed outright; `test_hotreload` (the cloud runs as root) and `test_inputmap` (no decimal-comma locale) Skipped by design |
| `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` | exit 0, every pin as it was (MainScene, TimeStutter, RandomWalk, SignalDemo, plainly and packaged, the corpus' parented and interpolated worlds), both corrupted-checkpoint controls caught, the seed probe, stall probe and hold probe pass |
| `tools/verify-sim-corpus.sh compare` against the Wave 1 base, `--files trace,recording.replay,exit` | 29 of 29 lines, 70 files, identical |
| `python3 tools/fixtures.py diff` against the Wave 2 engine (`/home/user/gate4`) | 11 of 11 identical (AllPasses, MainScene and the nine fixtures) |
| `tools/check.sh frames` | exit 0 |
| `tools/check.sh docs` | exit 0 (run on the closing commit's tree) |
| `tools/check.sh speed` | its selftest 117 checks; the `[Counts]` and `[Sim]` blocks of the four scenes equal `tools/speed/counts.json` exactly (milliseconds not compared: no machine id; no scene carries an emitter) |
| Clang 18.1.3, own tree, `SUPERSONIC_WERROR=ON` | the changed targets and the touched suites build with 0 warnings; `test_emitters` 474, `test_particles` 84, `test_emitterui` 220, `test_serialize` 1287, `test_undo` 427, `test_scriptabi` 1037, `test_scripts` 324, `test_draworder` 119, `test_activation` 268, `test_simdriver` 1957 pass; `test_speed` 465 (no allocation ceiling is recorded for `linux-clang18-libstdcxx`: NOT CHECKED, as before this card) |
| `git status -- assets/shaders` | empty (no GLSL touched, no blob written) |
| An engine scene with 100,000 live particles from one emitter (`--hidden --frames 120`, a copy of MainScene with `MaxParticles` and `EmitRate` raised) | one `[RenderSystem] 32807 of 98334 particles had no record left in the frame's 65536 ...` line, `Dropped draws: 34473`, `Particles: 65526`, exit 0 |
| The mutation pass and the statement sweep | [2026-12-18-x6-mutants/README.md](2026-12-18-x6-mutants/README.md) |

## What the cloud could not implement or test

| What | Why the cloud could not | Step |
|---|---|---|
| **MSVC**, Debug (the CRT's asserts, the checked STL) and Release | Nothing here was built with MSVC. The new code indexes the pool and the burst list and walks them every frame | V1 |
| **Whether the bit patterns of `test_particles` and `test_emitters` hold on MSVC and on both CPUs.** The default-emitter fingerprint was recorded from the unmodified code on GCC 13.3; the Legacy draws AND the shape stream's eight draws a spawn (their keys and counters: `kSeedSevenShapeDraws`) are also pinned against `tools/random_ref.py` (a second implementation); what a shape and a direction make of those draws is held by oracles (libm in double, a tolerance) and by a few self-recorded patterns, so a drift in that arithmetic that stays inside the tolerance is exactly what a second compiler would be the first to show | One compiler, one CPU. `DetMath` and IEEE `+ - * / sqrt` are meant to make one seed one fountain everywhere, and FP contraction is off; an MSVC build with `/fp:fast` or an FMA contraction would show here first | V1, V2 |
| **How any of it LOOKS**: each shape, each direction, the burst, the Edit-mode preview, the pause, the clear | No eyes. The cloud checks WHERE a particle is born and WHAT velocity it has, never how a fountain reads | V3, V4 |
| **The inspector on a real window with a real mouse**, in the editor's own font and layout; typing into Emit Rate past 100; the burst list's trash can; the preview row; the preview ending on a change of selection | `test_emitterui` drives the same widgets through a headless ImGui context with a synthetic pointer; it has never seen the editor's layout, font or a hand | V4 |
| **The merged tree's 192-byte context in a plugin built by MSVC** (this lane's own was 176), loaded by the Windows loader, and the Windows hot-reload leg | Only GCC built `GameScripts` here | V5 |
| **The merged numbering** (14.12 S18's, 14.13 this block, 14.14 S16's) | This lane had no 14.12 and said so (a placeholder row in `test_scriptabi`, a placeholder line in the header); the merge replaced them afterwards, in the integration tree, which the owner's machines have not built | V6 |
| **A real GPU's draw of 65,536 records and the one log line** | lavapipe is a software rasteriser; a driver with a smaller storage buffer limit may refuse earlier (`maxInstances` comes from the device) | V7 |
| **AddressSanitizer** over the new suites | the orchestrator's gate (`tools/check.sh asan`) | not here |

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 94 entries (92 suites, `test_reporttext`, `test_shaderlock`) pass; `test_hotreload` RUNS for a user who cannot write into the plugin folder; `test_inputmap` may Skip | X6 adds two suites (`test_emitters`, `test_emitterui`) |
| the last line of each touched suite | `test_emitters` 474, `test_emitterui` 220, `test_particles` 84, `test_serialize` 1287, `test_undo` 427, `test_scriptabi` 1037, `test_scripts` 324 (228 if `GameScripts` was not built); GCC and Clang agree on all of them; a different count on MSVC is a finding | no platform-conditional code in the new cases |
| `MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo` replays | the checkpoints in AGENTS.md, unchanged, on MSVC and on both CPUs | particles are presentation: frame delta, outside the hash and the replay file |
| the fixtures and the two reference scenes on each GPU | each picture byte for byte what the Wave 2 engine drew on the same machine | a default emitter's first update is today's arithmetic, and the default emitter is the only one in them |

### Re-run after the review pass (tip `3c0472b` plus documents; 18 December 2026; logs `review-gate-*.log` beside the others)

The pass changed code in `ParticleSystem` (the prewarm's plan, the preview's activation guard), `JsonInts.hpp` and `ComponentCodec.cpp` (a burst's counts), `SampleScripts.cpp` and the inspector's tooltip, so the gates a particle or a scene read could touch were run again, on the same box as above:

| Gate | What it showed |
|---|---|
| A WERROR build of every target, GCC 13.3, Release | exit 0, 0 warnings (the tree already held every unchanged object, so the log has 110 steps) |
| `ctest` over the whole tree, `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1` under `xvfb-run -a` | 94 of 94 entries ran, 92 passed outright; `test_hotreload` and `test_inputmap` Skipped by design, no failure |
| `tools/check.sh docs` | exit 0 |
| `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` | exit 0, every pin as recorded, both corrupted-checkpoint controls caught, the seed, stall and hold probes (11 min 58 s) |
| `tools/verify-sim-corpus.sh compare` against the Wave 1 base, `--files trace,recording.replay,exit` | 29 of 29 lines, 70 files, identical |
| `tools/fixtures.py diff` against the Wave 2 engine | 11 of 11 identical |
| `tools/check.sh frames` | exit 0 |
| `tools/check.sh speed` | selftest 117 checks, 0 failed; the four scenes' `[Counts]` and `[Sim]` equal `counts.json` exactly |
| Clang 18.1.3, own tree, `SUPERSONIC_WERROR=ON` | the touched targets and the suites build with 0 warnings; `test_emitters` 474, `test_particles` 84, `test_emitterui` 220, `test_serialize` 1287, `test_undo` 427, `test_scriptabi` 1037, `test_scripts` 324, `test_draworder` 119, `test_activation` 268, `test_simdriver` 1957 pass |
| `git status -- assets/shaders` | empty |

Not run in the pass: `tools/check.sh bench` (no physics or transform-pass code changed), `options` (no CMake change), `headless`, `device` and `validation` (no pass of the renderer and no headless code changed), AddressSanitizer and ThreadSanitizer (the orchestrator's gates), MSVC, a real GPU.

## The checklist

Every command is run from the repository root, in PowerShell (Windows) and, where it differs, in Git Bash.

### V1: Build and every suite, MSVC (once), Debug and Release

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Expect zero warnings and 94 entries in each configuration, the last lines above, and no abort in Debug. **What a Debug run is for:** the checked STL and the CRT's asserts see an out-of-range index into the burst list or the pool, which a Release build does not. The cases worth watching: `test_emitterui` (a burst list edited through the trash can and Add), `test_emitters` (a burst cap, a pool of a million asked for, a hand-edited four billion cycles). If `test_particles` or `test_emitters` fails on a BIT PATTERN on MSVC (the default-emitter fingerprint, the shape or direction pins), that is the finding of this step: say which pattern, which compiler flags, and whether the Release and Debug builds differ. Do not re-pin.

### V2: The tick and the pictures did not move (MSVC Release, and both laptops' CPUs)

```
pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
bash tools/check.sh replay        # Git Bash or Linux; all eleven pins, with their corrupted-checkpoint controls
python tools/fixtures.py diff --base <engine built at 58e2008> --new <engine built at this tip>
```

Expect the checkpoints unchanged, every control caught, and `11 of 11 fixtures identical`. A picture that differs in AllPasses or MainScene (each carries one default emitter) is the most important finding there is: say where (`--region`) and by how much.

### V3: The look of every shape and direction (the PC, then each laptop), eyes on

In the editor (`build\Release\SupersonicEngine.exe`), make a new entity, Add Component, Particle Emitter, and in the inspector:

1. Select the emitter and press **Play** in its preview row. A fountain appears in the viewport WITHOUT entering Play mode: Expect an orange-to-red fountain rising from the entity, about ten particles a second, fading out.
2. Shape **Sphere**, Shape Size 1: particles appear anywhere inside a ball of radius 1; with **Shell** on, only on its surface. **Hemisphere**: only the upper half (+Y). **Cone** (Size 0.5, Angle 25) with Direction **Outward**: a spray widening about +Y. **Box**, **Circle** (flat in the XY plane, so it stands upright when the entity is not rotated), **Rectangle**, **Edge** (along X). Rotate the entity 90 degrees about X: every shape, and a direction other than Legacy, turns with it; **Legacy keeps its world axes** (that is deliberate, and the card's risk list names it).
3. Direction **Axis** with an axis of (1, 0, 0) and a speed range: a jet along +X. **Spread** with an angle of 40: a cone of directions about the axis.
4. A **burst**: Add, Time 0.5, Count 50, Cycles 3, Interval 0.5, **Duration** 3, Loop on, Emit Rate 0: a puff of 50 at 0.5, 1.0 and 1.5 seconds into each 3-second run, repeating. Burst (the row's own button): an extra puff now. **Pause**: everything freezes where it is, including the live particles; **Play** resumes. **Stop**: no new particles, the live ones finish. **Clear**: they vanish at once.
5. **Seed** 7 on two entities with the same shape: the two fountains are identical to the eye (and to the bit: they throw one sequence from the entity's own position). Seed 0 on two: different sequences.
6. Select another entity: the previewed emitter's particles vanish (the preview ended). Select it again: it is idle, with nothing in the air. Enter Play (the editor's button): every emitter with Play On Awake on (the default) starts its run from the beginning; one with it off waits for a script.

7. **The call site.** The one line in `EditorLayer` that drives the preview (`m_emitterPreview.Drive(...)`, after the inspector) is held by no suite: nothing constructs an editor layer. Steps 1 and 6 above are its test: the fountain appears for the SELECTED emitter and only while editing. Then untick the entity's Active checkbox with the fountain running: the fountain disappears from the viewport and stops (a switched-off emitter is not previewed; before the review pass it kept filling a pool nobody saw); tick it again and it carries on from where it was. Put the emitter under a parent and switch the PARENT off: the same.

Expect no flicker, no particle at the world origin when the emitter is not there (a NaN or an unset origin would put one there), and no hitch when a hundred particles are in the air. Record, per machine, the shapes that look wrong and the frame time with 1,000 live particles (`[Profiler]`: `Particles`).

### V4: The inspector, hands on (both laptops)

Open the Particle Emitter section. Expect every field of V3 plus Max Particles, the start and end colours, the legacy velocity range and the size. Type 500 into **Emit Rate** and 30 into **Lifetime**: they stay (the old widgets pulled them back to 100 and 10). Type -5: it goes to 0. The **Angle** field shows only while the shape is Cone or the direction is Spread. Hover **Max Particles**: the tooltip says a spawn that finds no free slot is not made until a particle dies (it used to say "recycles the oldest", which was never true). Set Max Particles to 20 and Emit Rate to 200: the live count in the status line climbs to 20 and never passes it (the spawns that find no slot are dropped). The burst list's trash can removes the row you clicked, not the first. **Undo** (Ctrl+Z) after each edit gives the previous value back; a prefab with an emitter saved and instantiated keeps the shape, the bursts and the seed (open the saved `.scene` in a text editor: only the keys you changed are there).

### V5: A plugin built by MSVC against the merged tree's 192-byte context, and the Windows hot-reload leg (the PC)

```
cmake --build build --config Release --target GameScripts
ctest --test-dir build -C Release -R "test_scripts|test_scriptabi|test_hotreload" --output-on-failure
```

Expect `EmitterDemoScript` among the registered scripts in `test_scripts`' output and no `failed to load` line. Then in the editor, add the script to an entity that carries a Particle Emitter with Play On Awake OFF and enter Play: it plays on its first tick, a burst of 12 comes every second (60 ticks), and with `pauseAt` 150, `resumeAt` 210 and `stopAt` 400 set as the script's parameters it pauses at tick 150, plays again at 210 and stops and clears at 400. Rebuild `GameScripts` while the engine runs: the reload keeps working. A plugin built against 14.11 (the old header) still loads and never sees `ctx->emitter`.

### V6: The merged numbering (14.12 S18, 14.13 X6, 14.14 S16), as the integration tree holds it

The lanes met in `src/core/ScriptPluginApi.h`, `src/core/ScriptEngine.{hpp,cpp}`, `plugins/sample_scripts/SampleScripts.cpp`, `tests/test_scriptabi.cpp`, `tests/test_scripts.cpp`, `UPGRADING.md` and the documented counts, and the merge has been made. In the merged tree `offsetof(SupersonicScriptContext, emitter)` is `56 + 15 * sizeof(void*)` (S18's `animationEx` is at `56 + 14`, S16's `camera` at `56 + 16`) and the total is `56 + 17 * sizeof(void*)`, 192 bytes on 64-bit; the `kSlotsByMinor` rows are S18's for 14.12 (the 12), this block's for 14.13 (the 12 and the 6) and S16's for 14.14 (adding the 5). `test_scriptabi` holds the offsets and the total and `test_scripts` the size of each block (the emitter block's six pointers among them). `cmake --build` fails at the `SUPERSONIC_ABI_ASSERT` lines until all of it agrees; that is the pin doing its job. To check it: build the merged tree and run `ctest --test-dir build -C Release -R "test_scripts|test_scriptabi" --output-on-failure`; expect no failure and, as the cloud measured them at the merge, `test_scriptabi` 1387 and `test_scripts` 358 (232 if `GameScripts` was not built).

### V7: 65,536 records on a real GPU (the PC, one laptop)

Make a copy of `assets/scenes/MainScene.scene` and set its emitter to `"MaxParticles": 100000, "EmitRate": 100000, "Prewarm": true` (the `ParticleEmitter` object). Run

```
build\Release\SupersonicEngine.exe --hidden --fixed-step --frames 120 --window 1280x720 --scene <copy>
```

Expect one `[RenderSystem] N of M particles had no record left in the frame's 65536 ...` line (the number is the device's `maxInstances`, which is 65,536 unless the driver reports less), `Dropped draws: <N>` in `[Counts]`, and exit 0. The frame time is the readback and the pool's, not a finding.

A second, short run for the review pass's prewarm bound (any machine, the editor): a Particle Emitter with Max Particles 1048576, Lifetime 5, Emit Rate 1000 and **Prewarm** on. Press **Play** in its preview row and watch the clock. Expect the fountain to start within about a second (a reviewer's probe of the old code on the cloud box, under a load average of about 9, took about 3.1 s for two frames of such an emitter, which is the freeze this bound removes; with the bound a million slots are 32 coarse steps; the cloud's own timing of the new code, a throwaway probe on the same box under a load average of 5 to 8, was 135 to 193 ms for two updates of a prewarmed emitter with 1,048,576 slots and a lifetime of 2 or 5 seconds, and 165 ms for a lifetime of 1e30 with 600,033 particles alive and every position a number) and the editor to stay responsive; the fountain is fuller than a one-second run, not empty. Set Lifetime to 1000000000: Play still starts at once and the particles are somewhere (no particle at the world's far corner or flickering). Neither is a pin, only a number to write in the Outcome.

### V8: What is not built, for the owner to rank

World-space simulation (an emitter that moves and leaves its particles behind), sub-emitters, a `playState` read in the ABI (S27 may ask for one), a shape drawn as a gizmo in the viewport, a burst curve, noise and forces. None is in the card; none is a check.

## Outcome

*(empty: to be filled in by the verifying agent)*

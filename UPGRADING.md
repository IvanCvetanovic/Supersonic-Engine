# Upgrading

What a game has to do when it moves to a newer engine. This file is the ledger of
every change that a game could notice, written from the game's side.

## The policy

On 19 November 2026 the owner decided that **the engine may make breaking changes
whenever they make it better**, and that the cost of upgrading a game is not a
reason to hold a change back. Planning documents older than that (the 1 October
hardening plan is the clearest case) describe the earlier policy, in which anything
a game could notice was held for a decision. For engine changes that policy is
replaced. Those documents stay accurate as history and are not edited.

The price of the freedom is this file. **A breaking change with no entry here is the
one way to get this policy wrong**, because the game finds out by itself, later,
with a bisect.

Determinism stays the default
([docs/planning/2026-11-19-owner-decisions.md](docs/planning/2026-11-19-owner-decisions.md)).
That fixes the *property* (a run reproduces itself, bit for bit, on every machine),
not the *values*: a change that moves a `StateHash` value, a replay file or a golden
is allowed and is recorded here like any other, and a change that makes a run stop
reproducing itself is not.

## What counts, and how it is labelled

Four levels. The silent ones come first because they are the dangerous ones: a
compile error announces itself, and a changed picture does not.

| Level | The game sees | Typical cause |
|---|---|---|
| **Behaviour** (silent) | It builds and loads, and something is different: a picture, a physics result, a hash, a frame time | A new default, a fixed bug a game relied on, a shader change |
| **Data** (silent until loaded) | A saved scene, prefab, `.meta`, manifest, replay or save file loads differently or not at all | A changed key, format version or recording layout |
| **Compile** | The game stops compiling, and the compiler names the site | A renamed or removed type, function or header; a changed signature |
| **Build** | The CMake targets, options, toolchain floor, dependencies or shader build differ | A new required compiler, a renamed target, a new vendored library |

## What an entry carries

```
### <short title>            <commit hash(es)>            <date>
Level:      Behaviour | Data | Compile | Build   (more than one is fine)
Changed:    what is different, in one or two sentences
Affects:    which games, and where - files, symbols, test names - as far as known
To do:      what the game has to change, step by step
Fallout:    which of the game's tests or goldens are expected to move, and why
Migrator:   the tool or loader that does it for you, or "none"
Switch:     how to get the old behaviour back, or "none"
Verified:   which game suites were run against it, or "not run"
```

## Rules

1. **The entry goes in the same commit as the change.** A change without one does
   not merge.
2. **Write what the game will see**, not what the engine did. "Every picture is a
   little darker" is useful. "Replaced the encode" is not.
3. **Say "not run" when it was not run.** An honest unknown beats a missing entry.
   Where a game's own suite can be run against the new engine, run it and record
   the result: the failures it expects belong in the entry, and a failure that is
   not in any entry is a break nobody recorded.
4. **A shim or a migrator is welcome and never required.** It is not a reason to
   hold a change back, and neither is the lack of one.
5. **Newest first.** Entries live under *Unreleased* until a game's pin is bumped
   past them. Then they move under a heading naming the commit that game moved to.

## The games that build against this engine

The repository knows four. The owner confirmed on 19 November 2026 which two are
live: an entry's *Affects* and *Verified* lines are written for those two, and the
other two are not tracked.

| Repository | Status |
|---|---|
| Penumbra-and-the-Castle-of-Shadows-Enhanced | **live**: an entry says what it does to this game |
| Magic-Portals-Enhanced | **live**: an entry says what it does to this game |
| The-Wolf-Brigade | test bed: no entry is written for it, and its suites are not run for the ledger |
| HUSK | test bed: no entry is written for it, and its suites are not run for the ledger |

A test bed still builds against the engine, and a change that breaks one of them may
say so in a line; what it does not get is the work of an entry, a migrator or a
"Verified" run. Either can be promoted back to live by editing this table.

## Unreleased

The ledger starts here. Anything earlier than the oldest entry below is in `git log` and in
[docs/planning/](docs/planning/README.md). The two oldest entries (`The friction line joins main` and
`The improvements branch joins the friction line`) are the two engine lines joining, and each is
written for the game that was on the other line: a game on `main` (Penumbra) reads the first, a game on
`friction-fixed-tangent` (Magic Portals) reads the second. Their headings are the commit ranges they
cover, not the merge commit, because a commit cannot name its own hash; the follow-up commit that records
the pin move and the verification moves them under that hash (rule 5). Entries above them are the plan's
cards landing on the joined engine, newest group first.

### The shader build path: one job table, a compiler pin, a lock beside the blobs, `tools/shaders.sh`, and a `Shaders` target that writes only the pinned compiler's bytes into the source tree    9c3d157, dca37ee, 9d61d95, 9639dce, ae6fce3    28 November 2026
Level:      Build (additive: new files and commands, one CMake option, the job table moved out of `CMakeLists.txt`; and a changed default for a shader compiler that is not the pin, which takes
            effect only once `assets/shaders/shaders.lock` has rows, so not yet). Nothing a game draws, prints or hashes moves: no GLSL, no `.spv`, and no blob's modification time changed.
Changed:    F3, the part the cloud can do. THE TABLE: the 18 shader jobs are `cmake/ShaderJobs.cmake` (`SUPERSONIC_SHADER_JOBS`, rows `source|output|arguments`); `CMakeLists.txt` includes it and
            has no `SHADER_JOBS` of its own any more, and `tools/check.sh` and CI read the same table through `tools/shaders.sh jobs` (each had a private regex that rejected a name with a digit and
            any `.comp`). THE PIN: `assets/shaders/compiler.pin` (`sdk 1.4.357.0`, `shaderc v2026.3`), which `tools/check.sh docs` holds to every `Install Vulkan SDK` step of `.github/workflows/ci.yml`.
            THE LOCK: `assets/shaders/shaders.lock`, per job a digest of its input (arguments, source and `#include` closure, CRLF as LF) and a digest of the blob; today a PLACEHOLDER (a header and
            no rows, "no lock yet") that the first sitting on the owner's PC replaces. THE TOOL: `tools/ShaderTool.cmake` (a `cmake -P` script, CMake 3.20 floor) behind `tools/shaders.sh`:
            `status` says which blobs are stale or drifted with no compiler (exit 0 clean, 1 stale, 2 blob drift, 3 usage; `--strict` excuses nothing and is the check to run before bumping an
            engine pin), `plan`, `verify`, `build` (rewrites exactly the stale blobs, so an untouched blob keeps its modification time), `lock`, `scratch` (any compiler, writes outside the tree) and
            `consistency`. THE TARGET: once the lock has rows, the `Shaders` target asks the compiler for `--version` at configure time; the pin writes into `assets/shaders` as it always did, and
            any other compiler (another glslc, or glslangValidator, whose `-V` makes different bytes for the same names) writes into `<build>/shader-scratch/` and CMake says so; the new option
            `SUPERSONIC_SHADERS_INTO_SOURCE` (OFF) restores the old behaviour. `GLSL_COMPILER=OFF` and `GLSL_COMPILER-NOTFOUND` are no compiler, as before. CMake still prints `Shader compiler: <path>` first, and now a `Shader compiler guard:` line under it (off, or on and what it decided). One behaviour of the `Shaders` target changes whether or not the lock has rows: a compiler is given glslangValidator's `-V` only when its name starts with `glslang` (it used to be given glslc's arguments only when its name was exactly `glslc`, so a wrapper named `glslc-1.4` or `shaderc-wrapper` was handed `-V`; now it gets glslc's). THE STEPS: `tools/check.sh shaders`
            checks the table against the disk and the blobs against the lock, and recompiles with the pinned glslc when it finds one (`N of N identical`); a glslc that is not the pin fails with "not
            the pin" (`--any-compiler` for a look) where it used to try anyway, and with none it says the recompile was NOT run (it used to return success saying only that it skipped). The pre-push
            hook runs it when a push touches the table, the tool, the pin or a handoff. `.gitattributes` gives the pin, the lock and `docs/handoffs/**` `eol=lf`. `docs/handoffs/shaders/TEMPLATE.md`
            is the protocol of a wave's shader batch: the cloud commits GLSL and a handoff and never a `.spv`. `test_shaderlock` is a ctest entry (a `cmake -P` script, not a suite: 72 suites and 74
            ctest entries). `tools/shader-equivalence.sh` and `tools/glslc_shim.py` compare scratch blobs with committed blobs by picture. The "seventeen `.spv`" in `ARCHITECTURE.md` and
            `src/platform/ExecutablePath.hpp` is eighteen.
Affects:    Penumbra (clone d4725ea, engine pin 1a05128) and Magic Portals (clone a010145, engine pin 1fc77be). Neither reads the table: searched each clone, outside `engine/`, for `SHADER_JOBS`,
            `shader_jobs`, `SUPERSONIC_SHADER_JOBS` and `ShaderJobs`: 0 files in Penumbra, and one planning note in Magic Portals (`docs/planning/2026-09-11-magic-portals-remaster.md`, history, not code);
            for `compiler.pin`, `shaders.lock`, `SUPERSONIC_SHADERS_INTO_SOURCE`, `shaders.sh`, `ShaderTool` and `shader-scratch`: 0 files each. Neither runs the engine's `tools/check.sh` from its own tooling (0 files for
            `engine/tools/check` and `check.sh shaders` outside Magic Portals' `docs/planning/2026-09-11-magic-portals-remaster.md`, which records that the engine's own run passed at 1fc77be). The guard only runs where a compiler was found, and neither game finds one it would not already have chosen: Magic Portals configures
            `GLSL_COMPILER` to the SDK 1.4.357.0 `glslc.exe` (`CLAUDE.md:143-146`, `tools/parity/port_build.bat:16`), which is the pin and writes where it always did, and builds `SupersonicCore` only, so the
            `Shaders` target is never built (and its Apple jobs set `-DGLSL_COMPILER=GLSL_COMPILER-NOTFOUND`, `.github/workflows/apple.yml:143,182,364,466`); Penumbra's CI and
            `tools/build_linux.sh` pass `GLSL_COMPILER=OFF` or `-NOTFOUND` (`tools/build_linux.sh:79`, `.github/workflows/apple.yml:121,279,365`, `.github/workflows/release.yml:105,235,343`), and
            `tools/build_linux.sh:83-87` refuses a configure that cached one, which keeps working and which the guard now makes optional; its Windows entry point `tools/build.bat:25-27`
            passes `-DGLSL_COMPILER=%GLSLC%`, which is `%PENUMBRA_GLSLC%` (any compiler a developer names), else the SDK 1.4.357.0 `glslc.exe` (the pin) when that is installed, and `OFF` otherwise.
            So a `PENUMBRA_GLSLC` that is not the pin would, once the lock has rows, send the `Shaders` target's bytes to `<build>/shader-scratch/` if that target were built, which neither
            game does (searched both clones, outside `engine/`, for `--target Shaders` and `target Shaders`: 0 files; Penumbra's own `docs/spec/40-engine-capabilities.md:70` says a game build
            "uses the committed `assets/shaders/*.spv` unless it builds `Shaders` by name"). Both ship the committed blobs: Magic Portals copies and
            counts them (`tools/apple/make_app.sh:205`, `tools/package/package.py:38` "its 18 shaders"), Penumbra copies them (`tools/build_linux.sh:100-101`); no blob is added, renamed or changed, so none
            of that moves. Penumbra pins 1a05128, which has 17 blobs (`frag_compact.spv` arrives with the merged engine), and nothing here is about the count.
To do:      Nothing. Recommended: before moving an engine pin, run `bash engine/tools/shaders.sh status --strict` at the target commit (it needs only CMake; it is meaningful once the lock has
            rows, and until then it says so and fails, on purpose); a game may delete its `GLSL_COMPILER=OFF` workaround once the lock has rows (a glslc that is not the pin then writes into the
            build tree), and Magic Portals' packager could read `assets/shaders/shaders.lock` instead of globbing. A game that ever builds the `Shaders` target with a compiler that is not the pin now
            gets scratch output and a status line: `-DSUPERSONIC_SHADERS_INTO_SOURCE=ON` if it really wants the bytes in the source tree.
Fallout:    None expected: no picture, hash, replay or blob moves, and nothing a game's suites read changes. Conditional, and for the owner's first sitting (not run here): if `frag_compact.spv`, or
            any blob, does not reproduce under the pinned compiler, its bytes change in a standalone commit with its own entry; Magic Portals sets `compactSceneForOldGpus` (`game/main.cpp:1243`) and
            would then run the new bytes on a phone GPU with few storage buffers, which nothing has run on a device. Engine suites that moved: `test_shaderlock` (new, a ctest entry and not a suite),
            `test_reporttext` and every suite unchanged.
Migrator:   none
Switch:     `-DSUPERSONIC_SHADERS_INTO_SOURCE=ON` restores the old Shaders target for any compiler. Nothing else changes behaviour: with the placeholder lock the guard is off.
Verified:   Cloud only (GCC 13.3, Release, WERROR, lavapipe under Xvfb, JOBS=2, CMake 3.28.3, no glslc): every target builds with no warning and all 74 ctest entries pass with
            `SUPERSONIC_REQUIRE_DEVICE=1` (72 suites, `test_reporttext`, `test_shaderlock`); `tools/check.sh docs` passes on the tree with the new docs and the placeholder lock. `test_shaderlock`
            failed before the change (12 checks failed on the base commit, then the script stopped on the missing `cmake/ShaderJobs.cmake`) and passes after: 204 checks, and 282 after the review pass below (186 and a `SKIPPED:` line, which ctest lists
            as Skipped, without the stand-in compiler; 284 on a tree whose lock has rows), under CMake 3.20.5 (the floor), 3.28.3 and 4.3.1 (the owner's PC's), the first and last pip-installed into a
            scratch folder, and (the 204-check version) under ASan and UBSan. 34
            deliberate bugs in the tool and the pin reader, one at a time: 27 caught at once, 3 showed gaps in the first test that were closed and caught on the re-run, 4 equivalent (CMake
            already turns CRLF into LF when it reads a file or captures output). `tools/check.sh docs` passed with ONE of CI's five SDK versions edited before the change (exit 0), and now
            fails naming the step (exit 1); it also fails when the placeholder lock is deleted while a doc names it. The guard through a real configure with a stand-in compiler and a
            populated lock: the pin writes into `assets/shaders`, another version into `<build>/shader-scratch/`, `SUPERSONIC_SHADERS_INTO_SOURCE=ON` into `assets/shaders`; with the
            placeholder lock it is off and says so. `tools/check.sh shaders` here: the table against the disk, `status` ("no lock yet"), and "glslc not found: the recompile was NOT run"; with a
            stand-in glslc on `PATH` it runs `verify`, refuses an unpinned one with "not the pin" and runs it as a look with `--any-compiler`. The squash-onto-a-moved-main walk
            (`docs/planning/2026-11-28-f3-local-handoff.md`, P8) was run in a throwaway clone with a lock written from `digests`: the first `plan --handoff` exits 0, after main moved it exits 1
            (stale handoff), and `status --strict` on the squashed main exits 1. Scratch against committed by picture (`tools/shader-equivalence.sh`, libshaderc 2023.8 through
            `tools/glslc_shim.py`): all 11 fixtures IDENTICAL, 0 pixels differ, the committed-blob md5s equal F13's recorded baseline for this device, the control (`shader.frag` with its colour
            channels swapped) DIFFERENT (60.2 and 59.8 percent of pixels, up to 92/255), the differential IDENTICAL. `git status -- assets/shaders` empty after every build and run. THE REVIEW PASS (9639dce and ae6fce3; three reviewers, every finding reproduced before it was fixed):
            `shaders.sh scratch --out <the tree's own root>` with the stand-in as the compiler rewrote `vert.spv` in a copy of the tree (md5 07948df0... to 1a850aac...) and is now refused with
            exit 3, through `..` and through a symlink to the tree, to its `assets` or to its `assets/shaders` (each case marks a blob first, so an overwrite shows); `test_shaderlock` against a copy of
            the tree with a populated lock failed 7 checks and passes (284); run with `-DWORK` equal to the engine folder it emptied the folder, and now stops first; two mutants of `consistency` (row
            order, the lock's SDK header) that survived the first test are caught; `supersonic_shader_guard` has tests, and a real configure with the stand-in as the compiler printed, under
            `Shader compiler: <path>`, the pin into `assets/shaders`, another version into `<build>/shader-scratch/`, `SUPERSONIC_SHADERS_INTO_SOURCE=ON` into `assets/shaders`, and, with the placeholder
            lock, the guard off. All 74 ctest entries pass again (`SUPERSONIC_REQUIRE_DEVICE=1`); ASan and UBSan were not re-run on it, and the stand-in's `_dupenv_s` branch (MSVC) was not compiled.
            NOT RUN, because they need what the cloud does not have: the pinned `glslc` (the pin's text, 18 of 18 identical, `frag_compact.spv`'s first comparison, the lock's rows), the tool and the test on
            Windows, under Git Bash and under Visual Studio's CMake, MSVC, the second laptop, any GPU other than lavapipe, and both games' suites (this changes nothing a game's suite reads;
            Magic Portals' and Penumbra's were not run). The replay round trip was not run: nothing here touches the tick, the hash, a recording or physics. All of it is the owner's PC's list,
            step by step with the result expected first, in `docs/planning/2026-11-28-f3-local-handoff.md`.
### The physics debug view: `--debug-draw`, `DebugDraw`, an overlay list and six primitives in `WorldShapes`, an offset `UploadData`, and three small corrections    882c994, db70cbd, 281ff70    28 November 2026
Level:      Compile (additive: new headers, new members, one trailing field, one new function, one overload, one new launch flag), Behaviour (one new stdout
            block under the flag only; three small corrections: `WorldShapes::Clear()` now also zeroes `DroppedVertices()`, the editor's `Contacts: N` no
            longer keeps the last Play frame's number after Stop, and a frame the renderer does not draw now clears the world shapes emitted for it). With the flag
            off nothing a game draws, prints or hashes changes.
Changed:    S22a: the physics world, made visible, opt-in. `--debug-draw colliders,joints,contacts|all` (a comma list; repeated, the lists add up; an empty or unknown
            word is refused with the flag's name), a `DebugDrawSettings` object in the registry's context (the editor's View > Debug Draw menu is bound to it), and
            `core/DebugDraw.hpp`: `DebugDraw::Emit` writes into the `WorldShapes` the app already publishes, once a frame after the frame's second transform pass and just
            before the renderer consumes it. Colliders are drawn as the solver collides with them (the solver's own precedence when an entity carries several, its axes,
            its offsets, a sphere's longest scale, a capsule's rotated axis, a hull at the world origin, a heightfield with ONE uniform scale), coloured by class (level
            geometry, awake, asleep, kinematic, trigger; the palette is a first one for the owner to choose); joints show both anchors (the far end at `connectedAnchor`
            for a joint to the world), a Distance joint's rod coloured by strain, a hinge's axis, limit arc and its current angle (`Joints::HingeAngle`), a broken joint red
            and a disabled one dim; and the last tick's contacts are arrows along their normals (the point is the middle of where the two colliders' bounds overlap until
            the solver reports one: approximate on a tilted surface). They are in the OVERLAY list by default (`DebugDrawSettings::throughGeometry`), so an outline
            shows inside an opaque mesh. Nothing is a component, a scene field, a `PhysicsSettings` field or part of the state hash or a replay, and 120 steps with the
            emitter running after each leave the same hash and the same bits as without it. A `--frames` run with a switch on prints a `[DebugDraw]` block after the
            others (median and worst lines per class that was on, and with contacts `Frames with contact lines: N of M`); with none on it prints nothing.
            WorldShapes: `AddSphere`, `AddCapsule`, `AddOrientedBox`, `AddArc`, `AddArrow`, `AddCross`; every `Add*` takes a last parameter `WorldShapePass pass =
            WorldShapePass::DepthTested`, and `Overlay` puts the shape in a second list the renderer draws after the depth-tested one with the depth test off (same two
            shader blobs, same blend, a second pipeline); `OverlayVertices()` is new, `Vertices()` is still the depth-tested list, `Empty()` and `LineCount()` cover both,
            both share the ONE ceiling `kMaxVertices` (a shape is still dropped whole), and `Append(other)` adds another buffer's lists, each all or nothing. In the
            renderer: `VulkanPipelineOptions` gains a trailing `bool depthTest{true}`, `WorldShapePipelineOptions(depthTest, compactSceneSet, samples, cache)` builds the
            options of BOTH shape pipelines (the inline block in `VulkanRenderer.cpp` is gone, so the compact scene set the device chose cannot be dropped from one of
            them), and `VulkanBuffer::UploadData(data, size, offset)` writes and flushes a range inside the buffer and refuses (throws, writes nothing) one that is not,
            including a size that would wrap `offset + size`. THE CORRECTIONS: `DroppedVertices()` is documented as "since the last Clear" and `Clear()` never reset it, so
            one overflowing frame reported the loss for the rest of the run; and `m_frameContacts` was never cleared in edit mode, so after Stop the editor kept the last
            Play frame's contact count (now cleared once Stop has taken effect, so it reads the old number for one more frame). A third, found by review: `DrawFrame` consumes
            and clears the world shapes in the frame it draws, and returned early, before that, on a resized window, an out-of-date swapchain and a lost surface, leaving
            the shapes for the next frame to append its own on top of (the same lines drawn twice, and a view that fills the ceiling had the next emission refused); those
            three paths now clear them, so a shape is drawn in the frame it was emitted for or not at all. REVIEW FIX PASS to the view itself: the held contacts are
            replaced on every tick whatever the contacts switch says (gated on it, a switch turned off and on drew the old list, and one turned on while paused drew an old
            list for the whole pause); a hull or a heightfield that does not fit under the ceiling is refused whole and counted (`WorldShapes::ReserveLines(lines)`, new:
            whether that many more lines fit, counting them as dropped when not), where it used to be cut off part-way; and the emitter's copy of a hinge's other-end axis,
            which `Joints::HingeAngle` never reads, is gone. TWO LIMITS, recorded rather than fixed: the ground plane (`PhysicsSettings::hasGroundPlane`) is a collider with
            no entity and no contact, so it is not drawn and a body resting on it has no arrow; and a heightfield under a NON-UNIFORM scale is outlined as the solver's narrow
            phase has it (one scale, the largest column's) while the solver's broad phase box for it is built from the per-axis matrix, so the solver collides with it only out
            to the smaller box along an axis whose scale is not the largest (measured, 17 x 17 field, scale (1, 2, 3): contacts in x from -8.5 to 7.5 where the outline spans
            -25.5 to 22.5). That is the solver's, it moves what collides and so the hashes, and it is left for the card that next touches the heightfield. Not built: the script plugin ABI's debug block
            (shapes drawn from a script into a tick layer the app owns); it waits for the ABI minor that carries it, which the header lists under "later still, in no wave".
Affects:    Penumbra (clone d4725ea, engine pin 1a05128) and Magic Portals (clone a010145, engine pin 1fc77be). Neither uses anything this changes: searched each clone,
            outside `engine/`, in `game/`, `tests/`, `tools/` and `CMakeLists.txt` for `WorldShapes`, `WorldShapePass`, `NavSystem`, `DroppedVertices`, `VulkanPipelineOptions`,
            `VulkanPipeline::Options`, `UploadData`, `world_shape`, `DebugDraw`, `debug-draw` and `ScriptPluginApi`: 0 files each. Neither has a launch flag, a manifest key or a
            stdout parser by those names (`[Counts]`, `[Sim]` and `[DebugDraw]` are not read by either: 0 files). Both forward the arguments they do not know to
            `LaunchOptions::Parse` (Penumbra `game/main.cpp:675-677`, Magic Portals `game/main.cpp:820`), so the flag reaches the engine in both with no change to either, and both
            print `LaunchOptions::Usage()` for `--help` (one more line). MAGIC PORTALS is the game that benefits: it builds hull colliders from prism files
            (`game/sim/Prism.hpp`, `ConvexHullCache`), hinge joints (`game/sim/Hinge.cpp:246-260`, `JointComponent`), steps them with `PhysicsSystem::Update` and asks
            `OverlapSphere` and `Raycast` questions, so `--debug-draw colliders,joints` shows the shapes its seesaws, crates and sensors run on. PENUMBRA has no solver bodies at all
            (its collision is its own emulation: `RigidBodyComponent` and `BoxColliderComponent` match no file), so the collider, joint and contact views draw nothing for it; the
            new primitives and the overlay list are there if it wants to draw its own boxes. With the flag off no picture, `StateHash`, replay or stdout line of either moves.
            For the fix pass, searched the same places for `ReserveLines`, `DebugContactMemory`, `HeightfieldCollider`, `hasGroundPlane`, `groundPlaneY` and `DrawFrame`: 0 files
            for the first five in either game, and `DrawFrame` in one comment (Penumbra `game/PenumbraLayer.cpp:1308`) and one log pattern (Magic Portals
            `tools/ci/android_smoke.py:83`), neither of which calls it; neither game has a heightfield or a ground plane, so neither limit above reaches it.
            Neither game's pictures move either way for the pipelines: the depth-tested pipeline is built from the options the inline block set, field for field
            (`test_debugdraw`).
To do:      Nothing. To use it: `--debug-draw colliders,joints,contacts` (or `all`), or set fields of `registry.ctx().get<Supersonic::DebugDrawSettings>()` from a layer
            (a game that hides its own dev flags behind a build switch, as Magic Portals does, can filter this one the same way). To draw a world shape of a game's own that must
            show through geometry, pass `WorldShapePass::Overlay` as the last argument. A game that read `WorldShapes::Vertices()` to learn whether anything was queued should read
            `Empty()`, which covers both lists. A game that named `VulkanPipelineOptions` positionally keeps compiling: the new field is last. Lines are one pixel wide (the device
            enables only the features the engine asks for, and wide lines are not among them).
Fallout:    None expected, with the flag off: no draw call, pixel, `StateHash` value, replay or stdout line changes (checked by `tools/fixtures.py diff` of the engine before this change
            against the engine after it on all eleven fixtures, and the pictures of `AllPasses` and `MainScene`, which are two of the eleven). Engine suites that moved: `test_worldshapes`
            (ten new cases, one of which, `testClearAlsoResetsTheDropCount`, fails on the old code, and one, `ReserveLines`, did not compile before the fix pass), `test_debugdraw` (new: 72 suites;
            343 checks after the fix pass, from 277), `test_gpupass` (two new cases: a line behind a quad, and, from the fix pass, a frame that is not drawn dropping its shapes), `test_device`
            (one: the offset upload), `test_launchoptions` (one: the flag). Neither game reads `WorldShapes::DroppedVertices` or the editor's contact count.
Migrator:   none
Switch:     Do not pass the flag and leave `DebugDrawSettings` at its defaults (all off): that is the old behaviour. `WorldShapePass::DepthTested` is the default of every `Add*`.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb, JOBS=2): every target builds with no warning, and all 73 ctest entries (72 suites and
            `test_reporttext`) pass with `SUPERSONIC_REQUIRE_DEVICE=1`. Each new case failed or did not compile before the change: `test_worldshapes` read 262144
            dropped vertices after `Clear()` and had none of the primitives, `test_debugdraw` had no `WorldShapePipelineOptions`, `depthTest` or `core/DebugDraw.hpp`,
            `test_gpupass` and `test_device` did not compile against the base commit's `src/`, `test_launchoptions` had no `debugDrawColliders`. Check counts:
            `test_worldshapes` 978, `test_debugdraw` 277, `test_launchoptions` 265, `test_gpupass` 453 against 446 (454 with the layers loaded,
            452 under the compact scene set), `test_device` 87 against 75 (86 with the layers loaded). Mutation-checked: the emitter placing a box without its `center`
            or the scale of its columns, a sphere from the first column, a capsule radius from one lateral scale, a capsule axis fixed to world Y, a hull without the
            world matrix, a heightfield with a per-axis scale, two colliders both drawn, a hinge arc from the wrong end, a flipped spoke, a joint anchor not through the basis,
            a backwards arrow, an unreported drop, an ignored line budget, a held list that appends or never clears each fail the suite that pins them (this list first read "an
            unscaled joint anchor", which a review ran and found NOT caught: no case had a scaled joint body; see the fix pass below); an overlay
            pipeline that keeps the depth test fails the pixel case ("0 green pixels in the band") and the parity case; an overlay built without the device's scene-set
            choice fails the source guard and, under `SUPERSONIC_TEST_COMPACT_SCENE=1`, the renderer's own check inside `test_gpupass` ("the world shape overlay pipeline
            was built with the full scene set and the device chose the compact one"); a view that draws from the frame's contact list rather than the held one shows
            contact lines on 60 of 120 frames of the 30 Hz scene where at least 118 are required. `tools/check.sh validation` exits 0: both device suites with the layers
            loaded in every setting (0 errors, plain, `VK_LAYER_VALIDATE_SYNC=1`, Vulkan 1.0, compact), the engine with `--debug-draw all` on `MainScene` plain and with
            synchronization validation (the clean-exit line, 108 collider lines, the same picture twice and a different one from the run without the flag) and the 30 Hz
            scene (119 of 120 frames with contact lines), and the controls held; `verify-frames.sh --require-validation --engine-arg --debug-draw --engine-arg all` on
            `AllPasses` passes; a hull-heavy scene (240 hull colliders and a floor, 2892 lines, 1160 contact lines a frame) runs clean under the layers with
            synchronization validation. Pictures with the flag off: `tools/fixtures.py diff` of the engine before this change (`7e72729`) against the engine after it
            reports `11 of 11 fixtures identical`. Determinism: the replay round trip on `MainScene` reproduces 180 of 180 ticks with checkpoints
            `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` (unmoved) and catches a corrupted checkpoint at tick 180; a recording made with
            `--debug-draw all` replays 180 of 180 with the flag and without it; `test_determinism` holds its pins unedited (186 checks); `physics_bench` checksums
            `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa` equal before and after. `test_worldshapes`, `test_debugdraw`, `test_launchoptions`, `test_determinism`,
            `test_physics`, `test_joints`, `test_speed` and `test_gameruntime` pass under ASan and UBSan with nothing reported, and `test_device` and `test_gpupass` report
            only Mesa's 112 bytes in 2 allocations that the unmodified base commit shows too. No committed `.spv` changed. Not run: a real GPU, MSVC, a phone, the games'
            suites, anything with eyes (the palette and the look of the picture), the script ABI block (not built).
            REVIEW FIX PASS (same cloud, same flags, 28 November 2026). Failing first: `test_gpupass` with a hidden window resized and the real `DrawFrame` left "2 depth-tested
            and 2 overlay vertices left"; `test_debugdraw` left a hull with room for all but one of its lines drawn as 11 of 12 and counted 2 dropped vertices against 24, a
            heightfield 143 of 144 lines and 2 against 288, and its read of `SupersonicApp.cpp` found the held-list feed inside an `if`; `test_worldshapes`' `ReserveLines` case did not
            compile against the previous header. The solver-agreement cases that pass on correct code were shown to FAIL against mutants of the emitter: a heightfield drawn at scale 1
            (10 checks, among them "a probe just outside the drawn edge touches the field"), at the entity's Y scale for its heights (the crest probe: "a probe 0.01 outside the drawn
            surface touches the collider"), about a shifted origin, with unnormalised axes; a sphere's bounds collapsed to its centre, a capsule's shifted or without its radius, a hull's
            or a heightfield's without the world placement, a fallback point of (0, 0, 0), a box's bounds missing an axis; a connected anchor without its basis or through a normalised
            one, this end's anchor not through the basis or through a normalised one (**the "unscaled joint anchor"**), the other body's reference taken from this body's basis;
            a hull or a heightfield drawn without asking for its room. Every one failed `test_debugdraw`, the suite with the case. Counts: `test_debugdraw` 343 (from 277),
            `test_worldshapes` 988 (from 978), `test_gpupass` 457 without the layers and 458 with them (456 under the compact scene set), `test_device` 86 with them, 0 validation
            errors in all four settings (plain, Vulkan 1.0, compact, `VK_LAYER_VALIDATE_SYNC=1`). All 73 ctest entries pass under `xvfb-run -a` with `SUPERSONIC_REQUIRE_DEVICE=1`
            (Release, `-Werror`, no warning); `tools/check.sh docs` passes; `tools/check.sh validation` exits 0 END TO END on the working tree that became this commit, `AllPasses` leg
            and controls included (the first record said the step exited 0 at `db70cbd` with that leg in it; the leg was added after that run and run on its own). The replay round
            trip reproduces 180 of 180 ticks with the checkpoints `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` unmoved and catches the corrupted checkpoint
            at tick 180; a recording made with `--debug-draw all` is byte-identical to one made without it and replays 180 of 180 with the view on and off. A hull-heavy scene (320
            cube hulls falling on a floor, 3,852 collider lines, 1,525 contact lines a frame) exits 0 with `[Engine] Clean exit with validation active.` under synchronization
            validation and writes the same picture twice. `AllPasses` and `MainScene` both print `Collider lines: 108`. Under ASan, UBSan and LSan (RelWithDebInfo, `-D_GLIBCXX_ASSERTIONS`) `test_debugdraw`, `test_worldshapes`, `test_determinism`, `test_physics`, `test_joints` and `test_launchoptions` report nothing, and `test_device` (87 checks) and `test_gpupass` (457, the resized-window case run) report only Mesa's 112 bytes in 2 allocations that the unmodified base commit shows too. No committed `.spv` changed (`git status --
            assets/shaders` empty after every build). Not run: the editor's menu and statistics row (nothing reaches them: the handoff's new step S8b), MSVC, a real GPU.

### GPU pass timers and capture labels, both opt-in: `GameManifest::gpuTimers` and `debugLabels`, `--gpu-timers` and `--debug-labels`, a `[Gpu]` block, a `, gpu` segment in the perf line    d62d6bc    28 November 2026
Level:      Behaviour (additive: nothing changes unless asked), Compile (additive: new members, new headers, one defaulted constructor parameter)
Changed:    Two instruments for the renderer, each OFF unless a game or a flag asks. GPU PASS TIMERS: a timestamp written between
            the passes of every frame into one query pool per frame in flight (six stamps: the five zones Shadow, Scene, Post,
            Overlay, UI and the Total), read two frames late with no wait, published as `const GpuTimings*` in the context beside
            the `RenderSystem::Stats` pointer (`valid` is false on a frame whose read did not come back, the first two frames, and
            every frame when the timers are off or the device cannot stamp), printed as a `[Gpu]` block after `[Sim]` in a
            `--frames` run that asked, shown in the editor's statistics panel, as a fourth line of the perf readout ("gpu 8.2 (scene
            6.1 shadow 1.2 post 0.9) not the frame": no unit, and whole milliseconds from a hundred up, so that it fits the 56
            characters of the three above it at the times a real frame has) and as `, gpu 8.2 (scene 6.1, shadow 1.2, post 0.9)` in
            the perf log line after `ticks` and BEFORE the caller's suffix, only when frames had a read (that segment is about 45
            characters, so a log viewer that cuts a line at 170 loses that much more of the suffix: the price of asking). It is
            not fed to `DynamicResolution`. With the timers off, no query pool is created and the perf log line is byte for byte
            what it was (`test_gameruntime` pins both). CAPTURE LABELS: every
            pass of `DrawFrame` is bracketed with a `VK_EXT_debug_utils` label (`Shadow cascade i`, `Shadow point slot s face f`,
            `Shadow spot slot s`, `Scene`, `World shapes`, `Bloom and composite`, `Screen overlay`, `ImGui`) for RenderDoc, Nsight
            and AGI. The instance asks for the extension only when `GameManifest::debugLabels` or `--debug-labels` asks (or the
            validation layers want it, as they always did) AND the loader offers it; the functions are looked up with
            `vkGetInstanceProcAddr` and null-checked. This is the one change here that reaches an instance creation a phone
            build makes, which is why the default is OFF; a labelled frame draws the same pixels as an unlabelled one
            (`test_gpupass`). Compile: `VulkanContext`'s constructor takes a last `bool requestDebugUtils = false` and has
            `HasDebugUtils()`; `VulkanDeviceOptions::instanceHasDebugUtils`; `VulkanRenderer::SetGpuTimers`, `GpuTimersActive`,
            `GetGpuTimings`, `SetDebugLabels`; `FramePerfSample` and `FramePerfSummary` gain GPU fields (appended last);
            `GameManifest` gains the two bools (appended last, not in the manifest text); `LaunchOptions` gains the two flags.
Affects:    Penumbra (clone d4725ea) and Magic Portals (clone a010145). Neither has a flag or a manifest line named
            `--gpu-timers`, `--debug-labels`, `gpuTimers` or `debugLabels` (searched `game/`, `tests/` and `CMakeLists.txt` of
            both: 0 files), neither names `VulkanDeviceOptions`, `FramePerfSample`, `FramePerfSummary`, `FormatPerfLine`,
            `FormatPerfReadout`, a query pool or a debug-utils symbol (0 files), and neither constructs a `VulkanContext`
            (each `game/main.cpp` reads only `ValidationLayersActive` and `ValidationErrorCount`, at Penumbra `:972`, `:1007`
            and Magic Portals `:1336`, `:1392`) or calls a `VulkanRenderer` method (Penumbra's two hits, `game/render/TextureCache.cpp:429`
            and `FontAtlas.cpp:593`, are comments; Magic Portals has none). Both set
            `manifest.perfOverlay` and `perfLogSeconds` from their own flags (Penumbra `game/main.cpp:800-801`, Magic Portals
            `game/sim/EngineTuning.cpp:302-305`); with `gpuTimers` unset, the perf line each prints, and the line Magic Portals
            quotes at `docs/android.md:373`, are unchanged. Neither game's shipped Android or iOS build requests
            `VK_EXT_debug_utils` after this change unless it sets `debugLabels`.
To do:      Nothing. To read the GPU time in a game: `manifest.gpuTimers = true;` (where the game sets `perfOverlay`), then
            `const GpuTimings* const* slot = registry.ctx().find<const GpuTimings*>();` and use it only where
            `slot != nullptr && (*slot)->valid` (the context holds the POINTER, as it does for `RenderSystem::Stats`, so `find`
            gives a pointer to it: Magic Portals' `game/MagicPortalsLayer.cpp:11542` reads the Stats pointer the same way). For labels
            in a capture or perf-diagnostic build: `manifest.debugLabels = true;`. If a game does set `gpuTimers`, the sample line
            in `docs/android.md` of Magic Portals gains the `, gpu ...` segment and should be updated.
Fallout:    None for either game with the options off: no picture, hash or log line moves. Engine suites that moved: `test_gpupass`
            (three new cases: the timers, the labels, and the nesting of the label regions), `test_device` (one), `test_gameruntime`
            (two), `test_launchoptions` (one), `test_speed` (the ring and the tick conversion).
Migrator:   none
Switch:     Leave `gpuTimers` and `debugLabels` false, which is the default.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb): every target builds with no warning; each new test failed or
            did not compile before the change (`test_gpupass` and `test_device` had no `GpuTimersActive`, `SetDebugLabels` or
            `DebugLabels`; the perf-line test had no GPU fields; the flag test had no `gpuTimers`). `test_gpupass` (446 checks plain, 447
            with the variable) and `test_device` (75) pass plain and with `SUPERSONIC_TEST_DEBUG_LABELS=1`: the timers read the frame two before, the
            zones finite and not negative with the total the sum of the five, the frame numbers consecutive; a labelled frame draws
            the same pixels; every label region is closed when it should be (counted through the label functions, because the
            validation layers do not call an unclosed region an error: a mutant that closes the scene's region late fails the
            case, `0 1 1` where `0 0 0` is expected). In the validation tree (the layers proven loaded) both device suites
            report 0 errors, plain and with `VK_LAYER_VALIDATE_SYNC=1`, and the engine with `--gpu-timers --debug-labels` exits 0
            printing `[Engine] Clean exit with validation active.` and a six-row `[Gpu]` block over 28 of 30 frames, plain and with
            synchronization validation. Pictures: `tools/fixtures.py check` with the flags off matches F13's recorded md5 for all
            eleven pictures on this device, and `tools/fixtures.py diff` of the engine against itself with `--gpu-timers
            --debug-labels` is identical for all eleven. Values on lavapipe are a software rasteriser's time and mean nothing about
            a GPU. At the tip of S28 (the documents after this commit change no code): the replay round trip on `MainScene` reproduces
            180 of 180 ticks and catches a corrupted checkpoint at tick 180; `test_determinism` (186 checks) holds its pins
            unedited; the eleven suites S28 touched pass under ASan and UBSan (`test_device` and `test_gpupass` report only Mesa's
            112 bytes in 2 indirect allocations, which the unmodified base commit shows too). Not run: a real GPU, a RenderDoc or
            Nsight capture (the labels' purpose), a phone, MSVC, the games' suites. Review fix pass (5b9267d; what ran after the
            lines above): `test_gameruntime` holds the readout's GPU line to 56 characters at 25, 123, 99.96 and 999 ms (6 of
            its checks failed first, with the earlier wording); `test_device` (75) and `test_gpupass` (446, 447 with the
            variable) pass, and `tools/check.sh device`, which now also runs the device suites with
            `SUPERSONIC_TEST_DEBUG_LABELS=1` (labels with no validation layers), passes; `tools/check.sh validation` as a whole
            step passes at that tip (exit 0, its controls held); the four suites touched pass under ASan and UBSan with only
            Mesa's 112 bytes in 2 indirect allocations in `test_device` and `test_gpupass`. What the validation layers prove
            about the labels is the layers' loading, no end without its begin, and every timestamp query reset before it is
            written; that every region nests is `test_gpupass`'s counting. Not run: a real GPU (whether the acquire wait lands
            in a zone is its to show: `src/renderer/GpuTimer.hpp`).

### The speed suite: four fixed scenes counted exactly, `speed_bench`, `tools/speed.py` and `tools/check.sh speed`    745c71b    28 November 2026
Level:      Build (additive: one benchmark target, one Python tool, one check step), Compile (additive: three headers under `tests/`)
Changed:    A smoke alarm for performance, in which counts are asserted and milliseconds are recorded. `tests/SpeedScenes.hpp`
            builds four scenes from a fixed seed (10,000 cubes; 1,000 physics bodies standing in 250 stacks of four on a floor
            slab; 300 `bender.gltf` characters; a 2D level of 2,048 blended lit sprites with 48 `Light2DComponent`s and, in
            process only, 64 shadow strips); `test_speed` steps each for its own number of frames with no Vulkan and holds the
            last frame's `SimCounts`, and the flows summed over the run, EXACTLY to the `cpu` section of
            `tools/speed/counts.json`, and in an optimised build without a sanitizer holds the allocations per physics step,
            transform pass and pose evaluation to a ceiling (the recorded number x 1.10 + 8) keyed by toolchain id
            (`tests/AllocationCounter.hpp` replaces the global `operator new` in `test_speed` and `speed_bench` only; every other
            build prints "not counted" and asserts nothing). `SUPERSONIC_BUILD_BENCHMARKS` also builds `speed_bench`
            (`--write-scenes`, `--print-cpu-counts`, `--print-allocations`, and a timing table with a checksum). `tools/speed.py`
            (`run`, `check`, `record`, `selftest`; standard library, Python 3.8 or newer) runs the engine as a packaged game on
            each scene (`--hidden --fixed-step --frames 300 --window 1280x720 --scene`), holds its `[Counts]` and `[Sim]` blocks
            exactly to the `engine` section of the counts file, and records per-machine milliseconds in
            `tools/speed/baselines/<machine>.json`, only warning when a zone is over 1.25 times its own baseline and over
            0.3 ms more. `tools/check.sh speed` does it on a tree of its own. Python 3 is now an optional development
            dependency of the engine repository (the build and every suite still need none). The counts file records the
            cloud's GCC build; both laptops must reproduce it exactly, which is the first cross-compiler check of the claim that
            a count is a property of the engine and not of the machine.
            The scenes draw their random numbers one statement at a time (`Seeded::Vec3` takes three in a stated order): the first
            version took two inside one argument list, which GCC and Clang evaluate in opposite orders, so the layout of
            `bodies_1k`, and every count after it, was what GCC happened to do (found by review, below).
Affects:    Penumbra (clone d4725ea) and Magic Portals (clone a010145): not used. Searched each clone, outside `engine/`, for
            `SUPERSONIC_BUILD_BENCHMARKS`, `supersonic_add_benchmark`, `speed_bench`, `SpeedScenes`, `SpeedCounts`,
            `AllocationCounter`, `tools/speed` and `test_speed`: 0 files each (Penumbra's one `operator new` is in its vendored
            tinyxml), and no file named like any of the new headers (`SpeedScenes.hpp`, `SpeedCounts.hpp`,
            `AllocationCounter.hpp`, `SimCounts.hpp`, `RunReport.*`, `GpuTimings.hpp`) exists in either. A game that builds the
            engine as a subproject gets none of it by default (benchmarks and the engine's own suites default OFF there); the
            three headers are on the include path of `Supersonic::TestHarness` (the `tests/` directory) as the harness's own
            always was, and a game's suites may include `SpeedScenes.hpp` to reuse the builders.
To do:      Nothing. To reuse the scenes, link `Supersonic::TestHarness` and include `SpeedScenes.hpp`; the builders read
            `assets/models/bender.gltf` from the working directory for the character scene.
Fallout:    None: no result of any system changes and no file either game reads changes. Engine suite added (`test_speed`; 70
            suites). A RECORDED VALUE MOVED in the review fix pass, and why: `bodies_1k`'s two sideways nudges of each body were
            drawn inside one argument list, which GCC evaluates right to left and Clang left to right, so the x and z jitters were
            swapped between them and the counts file held GCC's layout (`test_speed` built with clang++ 18 against the same
            engine library failed 7 of its checks against the file; the colour draws had the same flaw and moved no count).
            The draws are now in a stated order (x then z, red then green then blue) and the file was re-recorded, old to new.
            `cpu`, last frame: awakeBodies 992 to 996, sleepingBodies 8 to 4, broadphasePairs 3498 to 3541, contactPoints 3914
            to 3822; summed over the 300 frames: broadphasePairs 676292 to 690721, contactPoints 1036684 to 1039916. `engine`,
            `bodies_1k`, median (worst) of a `--frames 300` run on lavapipe: `Shadow casters` 1512 (1515) to 1514 (1516), `Shadow
            culled` 1491 to 1489, `Awake bodies` 997 to 999, `Sleeping bodies` 3 (13) to 1 (4), `Broadphase pairs` 2382 (3537) to
            2458 (3592), `Contact points` 3631 (3916) to 3602 (3910). `cubes_10k`, `characters_300` and `lit2d` did not move, nor
            did an allocation ceiling. Nothing a game reads: neither game includes `tests/SpeedScenes.hpp`.
Migrator:   none
Switch:     Leave `SUPERSONIC_BUILD_BENCHMARKS` OFF (its default) and do not run `tools/check.sh speed`.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb): `test_speed` passes (305 checks in Release in 1.3 s; 293 under
            ASan and UBSan in 24 s, allocations not counted there), failing first (the counts file did not exist: 3 failures),
            and the counts file and the allocation ceiling each fail when one number is moved by one (checked by hand against a
            copy of the file); `tools/speed.py selftest` (108 checks) and eleven mutants of the tool, each caught, the one control
            not; `tools/speed.py check` on the four scenes at 300 frames reproduces the `engine` section exactly in a second,
            independent run (3 minutes 5 seconds), and so does `tools/check.sh speed` in the tree of its own that it builds (no
            suites, no script plugin: its selftest with the real-engine leg, then the check), and a fourth run at the tip against
            the re-recorded baseline. `bodies_1k` is a floor SLAB and not the card's ground plane: the plane has no
            friction, a box on it slides for ever and none of 24 bodies fell asleep in 600 frames. Not run: MSVC (the Debug leg skips
            the two heavy scenes with a printed reason), a real GPU, the laptops' baselines, the games' suites.
            Review fix pass (5834686; what ran after the lines above): `test_speed` is 466 checks in Release and 452 under ASan and
            UBSan, failing first (the draw-order case, 4 checks) and mutation-checked (every lamp disabled, and a counter that
            counts nothing, each passed the old suite and each fails the new one); a build of it with clang++ 18 against the same
            (GCC) engine library holds the same counts file, which the first recording did not; `tools/speed.py selftest` is
            112 checks without the engine and 117 with, and fifteen mutants of the tool are each caught (the four new ones: a `check` that
            skips `cubes_10k`, one that skips `characters_300`, one that compares every scene with `lit2d`'s entry, and one that
            no longer says a file lists a scene it did not run); `tools/check.sh speed` passes at the tip (the engine section re-recorded and
            reproduced exactly). Not run: the Clang build of the ENGINE, MSVC, a real GPU.

### Performance counts: `SimCounts` in the context, a `[Sim]` block and a `Dropped draws` row in every `--frames` run, and the run's report as pure functions    38a2595    28 November 2026
Level:      Behaviour (additive: the stdout of a `--frames` run), Compile (additive: new headers and symbols)
Changed:    The simulation's systems now say what they did, in quantities, when somebody asked. `SimCounts`
            (`core/SimCounts.hpp`) is a plain struct in the registry's context; `PhysicsSystem::Update`,
            `TransformSystem::UpdateWorldTransforms`, `AnimationSystem::Advance` and `EvaluatePoses`,
            `ParticleSystem::Update` and `ScriptEngine::Update` fill it only when it is there (one context lookup each, nothing
            when it is absent), at the point each number becomes known. Eight fields are gauges, assigned by each call (colliders
            and how many are static, kinematic, awake and asleep, joints, particle emitters, particles live); nine are flows,
            added to by each call (physics steps, broad-phase pairs, contact points, trigger overlaps, transform passes and
            matrices composed, animators advanced, poses evaluated, scripts run); `Reset()` clears both. `SupersonicApp`
            puts one in the context for a `--frames` run and for the editor (a shipped game that asked for neither pays
            nothing), resets it once per frame where the finished frame's sample is taken, and a `--frames` run now prints
            it as a `[Sim]` block directly after `[Counts]`, in the same median-and-worst form. `[Counts]` gains a
            `Dropped draws` row, LAST, for `RenderSystem::Stats::dropped` (the draws the renderer refused because an instance
            buffer was full, which was counted since planning was split out and never printed); like every row it is left out
            when it was zero all run, which is the normal case. The text of the `[Profiler]`, `[Counts]` and `[Sim]` blocks
            (and the `[Gpu]` block a later entry adds) is made by pure functions in `core/RunReport.hpp`, which
            `SupersonicApp::Run` calls; the wording of the two old blocks is exactly what it was (checked against a run of
            `MainScene` before and after: same rows, same order, same numbers in `[Counts]`). The editor's Statistics panel
            shows the last physics step's bodies by kind, pairs, contact points and joints. Nothing enters `StateHash` or the
            replay format, and a run is bit for bit the run it was with `SimCounts` present or absent (`test_speed` pins 120
            physics steps both ways).
Affects:    Penumbra (clone d4725ea, engine pin 1a05128): not used. Searched `game/`, `tests/`, `tools/` for `SimCounts`,
            `RunReport`, `RenderSystem::Stats` (0 files; the only hit is its `docs/spec/40-engine-capabilities.md`),
            `Profiler`, `ProfileZone`, `SUPERSONIC_PROFILE` and `FormatPerfLine` (0 files), and for the strings `[Counts]` and
            `[Profiler]` (0 files, so nothing parses the run's stdout); it calls none of the systems that fill the counts
            (`PhysicsSystem::Update`, `UpdateWorldTransforms`, `AnimationSystem`, `ParticleSystem::Update`,
            `ScriptEngine::Update`: 0 files in `game/` and `tests/`). Magic Portals (clone a010145, engine pin 1fc77be):
            reads `RenderSystem::Stats` from the context at `game/MagicPortalsLayer.cpp:11542-11544`; fields are only
            read, none is added to the struct here, so it compiles and behaves as before. It calls `PhysicsSystem::Update` at
            54 lines in 22 files of `game/` and `tests/` (comments excluded) and `TransformSystem::UpdateWorldTransforms` from
            its tests (`tests/test_mp_layer.cpp:6024`, `:6467`, `tests/test_mp_routes.cpp:692`); no signature changed, and with no
            `SimCounts` in the context they write nothing. Neither game parses `[Sim]` (it is new) or `Dropped draws` (0 files).
To do:      Nothing. To read the counts from a game or a test, put one in the context
            (`registry.ctx().emplace<SimCounts>()`) and `Reset()` it at your own frame boundary; `tests/SpeedScenes.hpp` and
            `tools/speed.py` (a later entry) build on it.
Fallout:    None expected for either game: no suite of either reads the `--frames` stdout, and no result of any system
            changes. Engine suite added: `test_speed` (the count of suites is 70).
Migrator:   none
Switch:     Do not put a `SimCounts` in the context: no system writes one. `SupersonicApp` puts one in only for `--frames` and
            the editor.
Verified:   Cloud (GCC 13.3, Release, WERROR): `test_speed` passes (81 checks), failing first (28 of its checks failed with
            every count zero before the systems wrote them, and the report suite did not compile before `RunReport`
            existed); the `MainScene` run (`--hidden --fixed-step --frames 60 --window 1280x720 --scene`, as the editor) prints
            the same `[Profiler]` rows and the same `[Counts]` values as the run before the change and the new `[Sim]` block
            (`Colliders: 4`, `Transform passes: 2`, `Transforms resolved: 30`, `Scripts run: 1`); `physics_bench`
            checksums before and after: `d4249878ec95c880`, `cbcced82187a528c`, `1742f35dae6322aa` (unchanged). Not run: MSVC,
            a real GPU, the games' suites.
### The script ABI 14.0, the tick-scope fixes and the layer seam (S4), in one place: what a game does and what moves    2a5d051 49ca60a 5ea68af 65bba76, fix pass 826db61    28 November 2026
Level:      Compile, Behaviour, Data, Build (the three entries below, one per commit, and this summary)
Changed:    The script plugin ABI takes its one major bump, to 14, with a minor beside it, and two input channels that scripts read inside a
            tick stop being per-frame. What follows from it, one entry each: `Input::TickMouseDelta` and a latched text-field Enter, which a
            recording now stores per tick (2a5d051); the ABI itself - every plugin rebuilt, a plugin of 13 refused naming both versions, a
            required `SupersonicScriptPluginMinor`, entities as 64-bit `SupersonicEntity` tokens, pins that are no longer compiled out,
            `getPosition`, `getWorldPosition`, `setPosition` and a log block, a script's own transform written back after the last script of
            the pass, and `GameScripts` built with narrowing as an error (49ca60a); and `EngineLayer::OnSceneChanged`, driven by
            `LayerStack::SyncScene` from the registry's scene generation (5ea68af). Values that move: none that an engine hash holds.
            `MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after, X2's four, and
            `test_determinism`'s `kCanonical` 9336017844395371136, both recorded trails and the id-seeded 912080616527429447 are untouched. What
            moves is `test_scripts`' pins (version 14; the world block 9 to 13 pointers; `entityId` at 48 where it was at 44), the `mouse` value a
            recording holds for a tick whose frame ran other than one tick, and the hash of a scripted world in a registry that was not in
            use, which a script's handoff now puts in use. Three conditions that the shorthand "an entity is a token" hides. A token is not a
            promise across a scene change: it carries the scene's generation, so one made before a load, an undo or a Stop names nothing
            afterwards, and the id inside it follows X2's rule (reissued after a load puts the counter back), so a script that must recognise an
            entity across scenes keeps its own record. Handing an entity to a script gives it an id: the script's own, a raycast hit and a
            contact partner, in the order the engine hands them out, and that is deterministic in a run and its replay. And `setVelocity` and
            `addForce` are still immediate and order-dependent, now named as such in the header: a scripted world that uses them cannot claim a
            saved game equals the live one, whatever the ids (the card's open question, left for S2). A review fix pass followed the
            three commits; its changes are the last paragraph of the ABI entry (a plugin refused at launch is logged, `CheckPlugin` names
            every missing symbol, `getWorldPosition` costs the depth, `GameScripts` builds with `-ffp-contract=off`) and the header now
            says which functions are tick, queued, frame and immediate, and that three reads callable inside a tick are frame.
            THE MINORS THAT FOLLOW 14.0, which the later cards append WITHOUT another major (the plan's contract: the order and the
            owning card of each, numbered when its card merges, with its functions filed in the header's history when it does; every
            entity parameter is a `SupersonicEntity`, no slot changes signature or meaning, members are only appended):
              14.1  [S6]                lookup and events blocks; event kinds USER 0, ENTITY_DESTROYED 1, SCENE_LOADED 2
              14.2  [S7, S8]            S7's time block (requests only), S8's random block (named streams, a per-entity flag)
              14.3  [S1, S3, X1, S2]    physics and world appends: raycastEx, isGroundedEx, contactAtEx, a layer lookup,
                                        ignoreCollision (S1, leaving the old slots as they are); multi-hit, overlap, shape-cast (S3, X1);
                                        the character block (S2)
              14.4  [S5, S6]            spawnPrefabEx (an X2-reserved token), setActive, isActive, setParent (queued); parentOf, childrenOf
              14.5  [S10, S11]          the audio block (handles from the AudioLedger; wasFinished a one-tick edge) and AUDIO_FINISHED
              14.6  [S12, S13, S14]     input appends (padConnected; rumble, vibrate: outputs) and ui appends (value widgets, setImage),
                                        UI_VALUE_CHANGED; no focus query, because focus is live state that is not recorded
              14.7  [S19, S20]          the globals block, a last-load-failed flag, queued save and load requests
            Later and in no wave yet: S16 camera shake and follow, S18 animation events, sockets and tween, S27 emitter control, S22a
            debug draw, S9 window and fullscreen, S24 path queries. The same table is in the header's history comment.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): neither uses the plugin ABI, the replay, a text field, `TickMouseDelta` or
            `OnSceneChanged`; both build a `SupersonicApp` and override only `Name`, `OnAttach`, `OnDetach`, `OnFixedUpdate` and `OnUpdate`
            of `EngineLayer`. Magic Portals calls `Input::BeginTickInput()` from three test files (the entries give the lines), which behaves
            as before for everything they read. Terms and files are in the three entries; the clones were read as they stand (HEADs d4725ea
            and a010145), and their pins are the engine commits above.
To do:      Build both against the new engine and run each game's own suite once (see Verified), expecting no change.
Fallout:    None expected for either game. Engine suites that moved on purpose: `test_scripts` (the pins above), `test_input`, `test_uiinput`,
            `test_replay`, `test_layerstack` and `test_hotreload` (new cases), `test_entityids` (one case drives its spawn through the ABI
            block instead of from a scripted driver entity, because the driver now gets an id: no assertion changed), and the new
            `test_scriptabi`. That must not move: `test_determinism`'s pins.
Migrator:   none; a plugin is rebuilt, not converted. The loader still reads every recording and scene it read.
Switch:     none for the ABI (the minor lets an older plugin of 14 keep loading); `MouseDelta()` stays for per-frame use.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb), at the tip: every target builds with no warning (a second `ninja` finds
            no work) and `GameScripts` builds under `-Werror=conversion`; all 70 ctest entries pass with `SUPERSONIC_REQUIRE_DEVICE=1`
            (`test_device` ran, 69 checks); `tools/check.sh docs` passes with 69 suites; `tools/verify-replay.sh` on `MainScene` reproduces
            180 of 180 and catches a corrupted checkpoint at tick 180 (checkpoints as above); `tools/verify-frames.sh` on `AllPasses` renders
            the same picture twice and a different one 20 frames later; last lines `test_scriptabi` 388 checks (196 before the fix pass), `test_hotreload` 50 (40),
            `test_scripts` 58, `test_layerstack` 69 (47), `test_input` 178, `test_uiinput` 95, `test_replay` 329, `test_entityids` 277,
            `test_determinism` 186. The fourteen suites S4 and X2 touch (the nine of X2's list, `test_scriptabi`, `test_scripts`,
            `test_hotreload`, `test_layerstack`, `test_input`) pass under ASan, UBSan and LSan, built at 5ea68af (RelWithDebInfo,
            `-D_GLIBCXX_ASSERTIONS`; the other suites are not built in that tree; later commits change comments, documents and the sample
            plugin); with both validity checks of `TokenOf` and `EntityIds::Assign` removed, the contact-exit case fails four checks there
            (with only `TokenOf`'s removed it passes: X2's `Assign` refuses a dead handle itself, which the card did not know). Mutations
            of the gate, a world initialiser, the write-back, the frame cache, the position order, `Push`, the callback, and the frame's
            mouse delta and submit (in the accessors at first; the fix pass made them in the ABI slots too, which no suite had caught) each
            fail the case that pins them (the numbers are in the three entries and the fix pass paragraph of the ABI entry). A real plugin through the real app:
            `GameScripts.so`'s `MouseTurnScript` on an entity added to a copy of `MainScene`, and a recording whose tick 30 carries a
            hand-added `mouse 41200000,40a00000`, replays "180 of 180" three times; with the movement changed to 11 pixels or deleted it
            diverges at tick 60 (`got 1818272511593732414` and `9319146353072875260`). No committed `.spv` changed. Not run: MSVC (the plugin
            target's `/we4244 /we4267`, the pins on a 32-bit ABI), the Windows hot-reload loop with a real DLL and a stale one, the
            validation-layer tree (S4 draws nothing), a mouse recorded live (no pointer to move under Xvfb) and mouse look by eye at two
            refresh rates, a second CPU, Clang, the games' suites, and the editor driven by a person (the app's one `SyncScene` line has run in
            a replacement once, through a throwaway layer and a scene manager load - see the ABI entry's fix pass paragraph - and an undo and a Stop are
            still the editor's). The local agent's list, with each command
            and the value to expect, is [docs/planning/2026-11-28-s4-local-handoff.md](docs/planning/2026-11-28-s4-local-handoff.md).

### A layer is told when its scene was replaced: `EngineLayer::OnSceneChanged` and `LayerStack::SyncScene`    5ea68af    28 November 2026
Level:      Compile (additive), Behaviour
Changed:    A scene load, an editor undo or redo, Stop after Play and a New scene all clear the registry and refill it from a file, so
            every entity handle a layer kept names nothing afterwards or, because EnTT recycles slots, something else; the app told the
            editor and no layer. New virtual `EngineLayer::OnSceneChanged(entt::registry&)`, with an empty default body. `LayerStack` now stores,
            beside each layer, the `SceneGeneration` that layer was last told (the counter every successful load bumps), and the new
            `LayerStack::SyncScene(registry)` calls `OnSceneChanged` on each layer whose stored generation differs from the registry's: once
            per layer however many scenes passed, in push order, walking by index so a layer pushed from inside the callback is handled. `Push`
            records the current generation after `OnAttach`, so a layer is not told about the scene it was built for. `SupersonicApp` makes the
            one call (`m_layers.SyncScene(m_registry)`), once a frame before its tick loop, and that covers a script's `loadScene`, a New scene,
            undo, redo and Stop with no wiring at the sites that cause them. `LayerStack`'s storage is now a vector of a private `Slot`
            (layer plus generation) where it was a vector of `unique_ptr`; it was private, and `Push`, `Clear`, `FixedUpdate`, `Update`, `Size`,
            `Empty` and `At` behave as before. Documentation: `EngineLayer.hpp` lists what a layer can reach through the registry's context
            (`ContactTracker*`, `SceneManager*`, `WindowControl*`, `RenderScaleControl*`, `WorldShapes*`, `ScreenOverlay*`, `UIImageStore*`,
            `MeshRegistry*`, `TextureRegistry*`, and a read-only `const RenderSystem::Stats*`) and ARCHITECTURE.md 8b says how the notice works.
            No pre-physics hook (`OnPreFixedUpdate`) is added: nothing asks for one.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): both layers override only `Name`, `OnAttach`, `OnDetach`, `OnFixedUpdate`
            and `OnUpdate` (Magic Portals `game/MagicPortalsLayer.hpp:329-334`, and the two other layers it pushes in `game/Route.hpp` and
            `game/LevelVisit.hpp`; Penumbra `game/PenumbraLayer.hpp`), so a new virtual with a default body compiles unchanged and neither
            layer is called anything new. Searched the clones as they stand (HEADs d4725ea and a010145) in `game/`, `tests/`, `CMakeLists.txt`,
            `tools/` and `cmake/`: `OnSceneChanged`, `SyncScene`, `SceneGeneration`, `LayerStack`, `m_layers`: 0 files in either. Both games
            build a `SupersonicApp` and push layers into it; neither holds a `LayerStack` of its own.
To do:      Nothing for either game. A layer that keeps entity handles across a scene change can now override `OnSceneChanged` and look its
            entities up again (by the stable id it kept, `EntityIds::Find`), instead of finding out by a stale handle.
Fallout:    None expected for either game; the callback is empty for every existing layer. Engine: `test_layerstack` gains two cases.
Migrator:   none.
Switch:     none needed: a layer that does not override the callback is called and does nothing.
Verified:   Cloud (GCC 13.3, Release, WERROR): `test_layerstack` (47 checks) passes with the two new cases. Before the change it did not compile
            (`OnSceneChanged` did not override anything and `SyncScene` did not exist). With `Push` taking generation 0, a layer pushed into
            a scene was told about it (5 failures); with the callback never called, 10. No suite can construct `SupersonicApp`, so the one line
            it owns has no test of its own: it is exercised only by running the app, and the closing S4 entry says what ran. Not run: the editor driven
            by a person (a layer told after undo, after Stop); the games' suites.

### The script plugin ABI is 14.0: 64-bit entity tokens, a required minor, unconditional pins, and position access that no longer depends on script order    49ca60a, fix pass 826db61    28 November 2026
Level:      Compile, Behaviour, Build
Changed:    The one major bump of the script plugin ABI (13 to 14) that the plan's cards wait on, and from it a version of two
            numbers: a plugin of ABI 14 and any older MINOR keeps loading when later cards append functions. Every plugin must be
            rebuilt now. The engine refuses an old one and says so: `plugin API version 13 does not match engine version 14; rebuild
            the plugin against this engine's header` (a plugin of 14 built against a minor above the engine's is refused as
            `plugin API 14.N is newer than the engine's 14.0`). A plugin exports THREE symbols and all are required:
            `SupersonicScriptPluginVersion`, the new `SupersonicScriptPluginMinor` and `SupersonicScriptPluginRegister`; the header
            macro `SUPERSONIC_SCRIPT_PLUGIN_EXPORTS` defines the first two from the header the plugin was compiled against, and a plugin
            of 14 with no minor export is refused naming it (never read as minor 0). `SupersonicScriptHost` gains `apiMinor`.
            Compile, the slots: every entity parameter and result is now `SupersonicEntity`, a 64-bit opaque token (the entity's stable id
            in bits 0-52, the scene's generation in bits 53-62; 0 means none) where it was the EnTT handle as an `unsigned int`:
            `physics.raycast` (ignore and `outEntity`), `physics.isGrounded` (ignore), `animation.play` and `isPlaying`, all seven
            entity-taking `ui` functions, `data.param`, `getState` and `setState`, `world.contactCount`, `contactAt` (`outOther`),
            `destroyEntity`, `getVelocity`, `setVelocity`, `addForce`, and `SupersonicScriptContext::entityId`. The old "none" of
            `0xFFFFFFFF` is gone: it is not a token and names nothing, and 0 is none. A token of a destroyed entity, of a scene that
            has since been replaced (a load, an undo, a stop), or one a script made up names nothing and every function answers for it
            as for 0; a contact Exit whose partner was destroyed reads `outOther` as 0. Context layout: `unsigned int reserved0` at 44,
            `entityId` (64 bits) at 48, the pointer blocks from 56 (they were from 48), and a `log` pointer appended; the context is 112
            bytes on a 64-bit build (96 before), the world block 13 pointers (9 before), the host 4 (3). Appended in 14.0: `world.entityValid`,
            `getPosition` (the local position), `getWorldPosition` (composed from the locals with `getModelMatrix`, never the
            once-per-frame world-matrix cache) and `setPosition` (queued to the tick boundary; conflicting writes to one entity resolve by the
            target's id and then the bit patterns of the position, the greatest applied last), and a new `SupersonicScriptLog` block with
            `message(level, text)` routed to the engine's log under the `Script` category. The layout pins at the foot of the header were
            wrapped in a conditional on the version being exactly 10 and compiled to nothing from 11 on; they are now unconditional, one
            frozen offset per minor and the current size of each block, and `test_scriptabi` fails if a conditional returns.
            Behaviour, three meanings changed under the bump: `input->mouseDelta` is the movement since the previous TICK (the
            2a5d051 latch), where it was the frame's, so a mouse-look script receives all of the motion once instead of a refresh-rate-dependent
            share of it; `ui->wasSubmitted` is the tick's Enter and is 0 on a replayed tick; and a script's own position, rotation and scale are
            written back to the registry after the LAST script of the pass instead of after each, so no script reads a transform another
            script changed in the same pass: a later script's `raycast`, `isGrounded`, `getPosition` and `getWorldPosition` see the world
            as it stood when the pass began, whatever order the scripts run in (pool order, which depends on how components were
            added). Handing an entity to a script gives it an id if it had none, at that moment and in the order the engine hands entities out
            (the script's own, a raycast hit, a contact partner), and `EntityIds::Assign` puts a registry that was not in use in use: the
            state hash of a scripted world in such a registry then seeds those entities by id and folds the counter (X2's hash entry), and the
            text it writes carries ids. `SupersonicApp`'s own registry is already in use and a scene it loads already numbers every
            entity, so its hash and files do not move from this. C++: `ScriptEngine::MakeBlocks`, `TokenOf`, `EntityOf`,
            `PendingCommands::PositionOp` and `positionOps` (listed in `Empty` and `Clear`), `HotReloadEngine::CheckPlugin` and
            `PluginVerdict`. Build: the sample plugin target `GameScripts` compiles with `-Wconversion -Werror=conversion` (GCC, Clang) and
            `/we4244 /we4267` (MSVC), because narrowing a 64-bit token into an `unsigned int` raised no diagnostic under `-Wall -Wextra`
            or `/W4`; the sample as it stood at 13, keyed by an `unsigned int`, compiles clean against the 14 header and `-Wconversion`
            names the line (measured with GCC 13.3). The sample plugin itself: exports through the macro, keys its click counts by the
            token, and `BobScript` takes its phase from the token's low bits, which are the stable id (ids start at 1, EnTT indices at
            0), so every entity running `BobScript` shifts phase by one step; no shipped scene uses it.
            Review fix pass, same ABI, nothing that a plugin built against 14.0 has to change. A plugin refused AT LAUNCH is now
            logged: `WatchPlugin` kept a permanent refusal as the status string and said nothing, and `Poll`, which logs, only looks
            at a file that changed while the engine runs, so a game started beside a `GameScripts` of the last major - the case this
            bump exists to create, and a packaged game has no Statistics panel to show a status in - had no scripts and no line
            saying why. It is now one `ERROR [HotReload]` line, in the console and in `supersonic.log`, and not repeated. `CheckPlugin`
            names every missing symbol in one message (a plugin of 14 with neither the minor nor the register was told about the
            register, and about the minor only after a rebuild); a plugin whose version names another major is still not told about
            a minor it could not have had. `getWorldPosition` costs the depth of the hierarchy, as the header says: its cycle guard
            rescanned the chain for every ancestor and nothing is memoised on this path, so a call at the bottom of a chain 32000
            deep took 168 ms (11 ms at 8000: the square) and takes 2.5 ms (0.7 ms); the answer is the same bit for bit in every case,
            a cycle included (the guard keeps the transform pass's rule: stop at the first parent already in the chain). The header
            now says which functions are tick, queued, frame and immediate, and that three reads can be called inside a tick and are
            FRAME - `ui->isHovered`, `ui->getText` and `input->cursorMode`: live, not recorded, not reproduced by a replay, so a script
            that lets one decide what the simulation does cannot be replayed (which is why the sample's `MouseLookScript`, gated on
            `cursorMode`, does nothing in a hidden or replayed run); the sentence that nothing frame-scoped is exposed to tick code
            is withdrawn. The token's generation field wraps: a token is recognised as old for 1022 scene replacements, and the
            1023rd can let a very old one name the entity of the same id again, which an editor session reaches (every undo, redo and
            Stop is one replacement). Build: `GameScripts` compiles with `-ffp-contract=off` (MSVC `/fp:precise`). The core's flag is
            PUBLIC on `SupersonicCore` and a plugin links none of it, so the sample's arithmetic was left to the compiler's default,
            which on arm64 (clang) and on GCC with FMA enabled fuses `a*b+c` into one rounding where the source says two: measured on
            `MouseTurnScript`'s own two lines, clang for arm64 emitted `fmsub` and `fmadd` and now `fmul` with `fsub` and `fadd`, and GCC
            `-mfma` emitted 18 fused operations over the sample and now none. On baseline x86-64, which has no FMA, the code is the
            same as before and no recorded value moves.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): neither uses the plugin ABI. Searched in the clones as they stand
            (HEADs d4725ea and a010145) in `game/`, `tests/`, `CMakeLists.txt`, `tools/` and `cmake/`, code and build files (`.cpp`, `.hpp`,
            `.h`, `.txt`, `.cmake`, `.sh`, `.bat`, `.yml`): `ScriptPluginApi`, `SupersonicScript`, `SupersonicEntity`, `ScriptComponent`,
            `ScriptRegistry`, `ScriptEngine`, `HotReloadEngine`, `GameScripts`, `SCRIPT_PLUGIN`, `BUILD_EDITOR`, `PendingCommands`,
            `MakeBlocks`: 0 files in either (prose mentions exist in their planning documents and are not code). Neither builds the plugin
            (the option is off for a subproject). Both override only `Name`, `OnAttach`, `OnDetach`, `OnFixedUpdate` and `OnUpdate` of
            `EngineLayer` (Magic Portals `game/MagicPortalsLayer.hpp:329-334`; Penumbra `game/PenumbraLayer.hpp`), none of which changed.
To do:      Nothing for either game. A plugin author: rebuild against the 14 header; replace the hand-written version export with
            `SUPERSONIC_SCRIPT_PLUGIN_EXPORTS` (or add `SupersonicScriptPluginMinor`); change every `unsigned int` entity variable and
            every container key to `SupersonicEntity` - the compiler will not necessarily tell you, so build with `-Wconversion`; test for 0
            instead of `0xFFFFFFFF`; do not keep a token across a scene change; read mouse movement as per tick and do not scale it by
            the tick length; and if a script depended on reading another entity's transform after that entity's script had run in the same
            pass, read it from the next tick instead. A plugin keeping per-entity state keyed by the old handle: key it by the token.
            A plugin that does simulation arithmetic and is built for arm64, or with FMA enabled, builds with `-ffp-contract=off`
            (MSVC `/fp:precise`), or its hashes differ between machines; `GameScripts` shows where. A script that decides what the
            simulation does from `ui->isHovered`, `ui->getText` or `input->cursorMode` is not replayable: gate on the tick's values.
Fallout:    Neither game's suites are expected to move. Engine: `test_scripts`' pins moved on purpose (version 14; the world block 9 to 13
            pointers; `entityId` at 44 to 48, with `reserved0` at 44) and are the only existing assertions that changed value. One existing
            case changed how it is driven and none of its assertions: `test_entityids::testAReservedIdIsHonouredByAQueuedSpawn` queued its spawn
            from a scripted driver entity, which is now handed a token and so is given id 1 and turns a registry that was not in use on - the
            very behaviour above - so it queues the spawn through the same ABI function (`MakeBlocks(registry).world.spawnPrefab`) with no
            driver; every `CHECK` in it is as X2 wrote it and the suite still runs 277 checks. `test_determinism` (`kCanonical`, the three
            recorded trails and the id-seeded 912080616527429447) did not move; no engine suite has a hash that moved. New: `test_scriptabi`
            (196 checks, 388 after the fix pass) and four plugin libraries built beside `test_hotreload` from one source
            (`tests/hotreload_plugin.cpp`); the fix pass took `test_hotreload` from 40 checks to 50 and `test_layerstack` from 47 to 69.
Migrator:   none: a plugin is rebuilt, not converted.
Switch:     none. Inside the major the minor lets an older plugin keep loading; there is no switch back to the old entity width, the
            frame's mouse delta, or the per-script write-back.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb): every target builds with no warning, including `GameScripts` under
            `-Werror=conversion`; `test_scriptabi` (196 checks), `test_hotreload` (40, four real plugin libraries loaded through
            `dlopen`), `test_scripts` (58), `test_entityids` (277), `test_layerstack`, `test_input`, `test_uiinput`, `test_replay` pass.
            Before the change `test_scriptabi` and `test_hotreload` did not compile (no `MakeBlocks`, `CheckPlugin`, `SupersonicEntity`,
            `apiMinor`, `entityValid`, `SUPERSONIC_SCRIPT_PLUGIN_EXPORTS`). Mutations, each reverted: the engine's version compare removed
            (a version 13 plugin loads: `test_hotreload` fails 2 checks, `test_scriptabi` 4); a world initialiser left out as MSVC would
            compile it (`world: slot 12 is null`); the write-back made immediate again (3 failures); `getWorldPosition` read from the frame
            cache (4); the position ops left unordered (1). A version 13 plugin is refused with the message above, a plugin of 14 with no
            minor with the message naming `SupersonicScriptPluginMinor`, a 14.99 one with `plugin API 14.99 is newer than the engine's
            14.0`, and a refused rebuild leaves the running plugin loaded. Not run: MSVC (the `/we4244 /we4267` pair, the header's pins
            on a 32-bit ABI), the Windows hot-reload loop with a real DLL, the games' suites.
            Fix pass (GCC 13.3, Release, WERROR, lavapipe under Xvfb): every change in behaviour has a case that failed before it, and every
            case added for behaviour that was already right was shown to fail under a mutation of it. The launch refusal: 5 checks
            in `test_hotreload` (no line was logged); the missing-symbols message: 1 in `test_scriptabi`; the cost of `getWorldPosition`:
            four times the depth cost 15.3 times as much for a chain and 15.6 for a ring (11 ms to 168 ms), and 3.4 and 4.4 times after
            (0.7 ms to 2.5 ms); the pin guard, held against its own variants, fails 11 checks when it is made the one-spelling check it
            replaced. The slots the suites pinned only by their type were then mutated, each reverted: `input->mouseDelta` reading
            `Input::MouseDelta()` fails 3 checks, `ui->wasSubmitted` reading `submitted` 5, and each of the eleven conversion sites (in
            seventeen slots) that had no case of its own (`isGrounded`'s ignore, `animation.play` and `isPlaying`, the UI helper all seven UI slots go
            through, `param`, `getState`, `setState`, `contactCount`, `getVelocity`, `setVelocity`, `addForce`) made to take every token
            for "no entity" fails 1 to 9 (and one that casts the token to a handle instead of converting it, 1 to 4); the write-back
            made immediate again now also fails the ray and grounding cases (5 in all, 2 new). A real engine: `SupersonicEngine`
            started beside a version 13 `GameScripts.so` prints and logs the refusal once at launch; a throwaway layer pushed in a
            scratch `main.cpp` that asks the scene manager for a load is told once ("scene changed", at the tick it asked) and not
            for the scene it was pushed into, which is the one line `SupersonicApp` owns running for the first time in a frame that
            replaced a scene; `MouseTurnScript`'s replay through the REBUILT plugin (the new flag) reproduces 180 of 180 and diverges
            at tick 60 with the same two `got` values as before. `tools/verify-replay.sh` on `MainScene`: 180 of 180, the corrupted
            checkpoint caught at tick 180, checkpoints `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` as before.
            All 70 ctest entries pass; these nine pass under ASan, UBSan and LSan, built at the fix pass (`test_scriptabi`,
            `test_hotreload`, `test_layerstack`, `test_scripts`, `test_entityids`, `test_input`, `test_uiinput`, `test_replay`,
            `test_determinism`; the other suites of the 14 above were not rebuilt in that tree, and `tools/check.sh asan` itself was not run).

### The pointer's movement and a text field's Enter belong to the tick: `Input::TickMouseDelta` and a latched submit    2a5d051    28 November 2026
Level:      Behaviour, Data, Compile (additive)
Changed:    Two input channels that a script reads inside a tick were still computed once per FRAME, the defect that script ABI
            versions 11, 12 and 13 each fixed for one channel. The pointer's movement: `Input::MouseDelta()` is the difference of
            two positions per frame, so a frame that ran no tick threw its movement away and a frame that ran three handed the same
            movement to all three (a look script on a 144 Hz display against a 60 Hz tick lost most of its motion, and on a 30 fps
            display applied each delta twice). New `Input::TickMouseDelta()` latches it as the wheel already is: summed into a
            pending value every frame, handed whole to the next tick by `BeginTickInput`, zero to the other ticks of that frame,
            dropped by `DiscardPendingTickInput` when nothing is ticking, and the recorded value while a recorded tick is replayed.
            `Input::CaptureTickInput` now stores the tick's own movement where it stored the frame's, so a recording made across
            frames that ran other than one tick each holds different `mouse` values than one made before (the file grammar is
            unchanged and an old file replays what it recorded). `Input::MouseDelta()` is unchanged, and so is `CameraSystem`. A text
            field's Enter: `UITextFieldComponent::submitted` is true for one frame, so a frame that ran no tick lost the Enter and a
            frame that ran three answered a name box three times. New runtime-only `UITextFieldComponent::submitPending` and
            `submittedThisTick`, latched exactly as a button's `clickPending` and `clickedThisTick` are (`UIInput::BeginTickClicks`
            hands the Enter to one tick, `DiscardPendingClicks` drops it); a REPLAYED tick (`BeginReplayedTickClicks`) hears none,
            because typed text is not part of a recording, so a submit cannot be replayed. Neither field is serialised. Nothing a
            plugin script reads has moved yet: the script ABI still reads the frame values, and the commit that follows (ABI 14.0)
            switches `input->mouseDelta` and `ui->wasSubmitted` onto these, with the major bump that says so.
Affects:    Penumbra and Magic Portals, searched in the clones as they stand (HEADs d4725ea and a010145; engine pins 1a05128 and
            1fc77be) in `game/`, `tests/`, `CMakeLists.txt`, `tools/` and `cmake/`: `MouseDelta`, `TickMouseDelta`, `mouseDelta`,
            `UITextField`, `UITextFieldComponent`, `wasSubmitted`, `submittedThisTick`: 0 files in either. Penumbra reads the pointer
            through `Input::MousePosition()` (`game/PenumbraLayer.cpp:1383`, `game/render/InputMapper.cpp:339`), unchanged. Magic
            Portals calls `Input::BeginTickInput()` from its tests (`tests/test_mp_splashflow.cpp:72,91`, `tests/test_mp_desktop.cpp:487-719`,
            `tests/test_mp_layer.cpp:32317`): same signature, and the function now also moves a pending mouse delta to the tick value,
            which none of them read. Neither game's recordings carry a mouse delta they depend on.
To do:      Nothing for either game. A game of its own that reads `Input::MouseDelta()` inside `OnFixedUpdate` should read
            `Input::TickMouseDelta()` there: the first is the frame's and is wrong on the tick in the two ways above. A game that
            keeps recordings made by an older build: they replay what they recorded.
Fallout:    Engine only: `test_input` (4 new cases), `test_uiinput` (2), `test_replay` (1); nothing existing moved, and `test_determinism`
            (`kCanonical`, the recorded trails) and `MainScene`'s replay hash are untouched because that scene reads no input.
Migrator:   none needed: the recording grammar is unchanged and a file reads as before.
Switch:     none for the new values; `MouseDelta()` is still there for per-frame use.
Verified:   Cloud (GCC 13.3, Release, WERROR): `test_input` (178 checks), `test_uiinput` (95), `test_replay` (329) pass. Before the
            change the three suites did not compile (`Input::TickMouseDelta` and `UITextFieldComponent::submittedThisTick` did not
            exist). With `TickMouseDelta` returning the frame's delta, and with `BeginTickClicks` handing over `submitted` instead of
            the latch, the suites fail 5, 3 and 6 checks. The two games' suites: not run.

### Stable entity ids (X2), in one place: what a game does and what moves    9b379ed 5f9e593 8ff00a7 846aa4b 6cd1920, fix pass 8986650 f8394cf 9de203e 5c2a088    28 November 2026
Level:      Data, Compile, Behaviour (the five entries below, one per commit, amended by the fix pass, and this summary)
Changed:    An entity can now carry a stable 64-bit id that survives a save, a rollback and a replay made in another
            process, where its EnTT handle does not. It is opt-in per registry (`EntityIds::Attach`, or loading a file that
            carries ids), and `SupersonicApp` opts its own registry in. What follows from it, one entry each: scene format 3
            and `AssetVersion` split into `kScene` 3, `kPrefab` 2 and `kMaterial` 2 (9b379ed); the state hash seeds an
            id-bearing entity by its id and folds the counter (5f9e593); `EntityRef`, a described component field that
            refers to another entity (8ff00a7); the app's registry in use, the editor numbering what it creates, and the
            history and Play safety net (846aa4b); a UI click recorded by key, replay format 3, `TickInput::clicked` 64-bit
            (6cd1920). Two conditions that the shorthand "an id names an entity" hides. An id is not reissued while the
            scene stays loaded, and a LOAD puts the counter back where the file had it, so undo, Stop and a scene change
            do reissue (undo a creation and the next entity made takes the undone one's number); anything that must never
            mean two entities across loads keeps its own record. And a world restored from its own snapshot hashes like the
            live one only when the live registry already holds the `PhysicsSettings` a load installs (5f9e593 entry, with
            its To do). A fix pass after review also settled what an `IdComponent` a game puts on an entity by hand is
            (9b379ed entry) and that a change moving only the counter is not an undo step (846aa4b entry). Values that
            move: the hash of every scene the app loads (the engine's `MainScene`, fixed-step,
            checkpoint 0: 406f7f32fe5928a4 before, 4b4f6070b2b09b25 after; and the editor's own demo scene, started with
            no `--scene`, checkpoint 0: 885c00ae4a1b0f3f before, 65d3f5f984e9afec after), the text a scene saved by the app holds (ids,
            version 3), and a replay of an app-loaded scene that clicks a button (version 3). Values that do not move:
            `kCanonical` and the recorded trails of `test_determinism`, the hash of any registry that is not in use, the text
            such a registry writes (apart from the version number), and a recording with no id-keyed click (still version 2).
            Known gap, not closed here: the physics solver applies impulses in gather order, which is the view order of the
            collider pools, so a world restored from a save can resolve a pile-up differently from the live world it was
            saved from even when the ids and the hashes agree at the moment of restore. Ids give the key that would let
            the writer and the gather sort canonically; doing so moves physics results everywhere and is the owner's
            decision (the card's open question, and `HS18`).
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): neither uses the scene, prefab, material, state-hash,
            replay or editor code this touches (searched `game/`, `tests/` and `CMakeLists.txt` of both clones, terms listed
            in the entries), both build a `SupersonicApp` and load no scene, and both create every entity with a bare
            `registry.create()`. One thing to watch at the first build: Magic Portals declares `Input::TickInput` in 10
            test files and none names its `clicked` member (see the replay entry).
To do:      Build both against the new engine and run each game's own suite once (see Verified), expecting no change.
Fallout:    None expected for either game. Engine suites that moved on purpose: `test_serialize`, `test_materials`,
            `test_replay` (the version-1 click is the index key 2^62 + 4); that must not move: `test_determinism`'s
            `kCanonical` and trails, `test_undo`'s and `test_serialize`'s raw-registry round trips.
Migrator:   The loader: a version 2 scene, a version 1 or 2 recording and an unversioned prefab are read as they were.
Switch:     Do not call `EntityIds::Attach` and load no file that carries ids: the registry then behaves exactly as before.
            `SupersonicApp`'s own registry has no switch (the card's open question on a manifest key; the default is none).
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb), measured at the tip of the fix pass (the later
            commits changed tests, comments and documents; the behaviour is that of f8394cf): every target builds with no
            warning (a second `ninja -j2` finds no work); all 68 ctest entries pass with `SUPERSONIC_REQUIRE_DEVICE=1`
            (`test_device` ran, 64 checks); `tools/check.sh docs` passes with 67 suites; `tools/verify-replay.sh` on
            `MainScene` reproduces 180 of 180 ticks and catches a corrupted checkpoint at tick 180 (checkpoints
            4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0, as in the entry for 846aa4b); the nine
            suites this touched (`test_entityids` 277 checks, `test_serialize` 682, `test_determinism` 186,
            `test_componentfields` 108, `test_undo` 155, `test_hierarchy` 124, `test_replay` 316, `test_uiinput` 85,
            `test_materials` 437) pass under ASan, UBSan and LSan, rebuilt at this tip (RelWithDebInfo,
            `-D_GLIBCXX_ASSERTIONS`; the other suites are not built in that tree); a hand-added id-keyed click
            (`t 30 click 19`, version 3) on a scratch copy of `MainScene` with a button replays to "CLICKED 1", the
            button's index key and no click leave "CLICK ME", and a corrupted checkpoint is caught at tick 120 (the
            recipe is in the card); no committed `.spv` changed. Not run: MSVC, a real GPU, a second CPU, Clang, the
            games' suites, and the editor by a person (Create menu, Duplicate, Undo, Redo, Play, Stop and the
            Inspector's `ID` line and `EntityRef` widget). The local agent's list, with the commands and the values to
            expect, is in the card (`docs/planning/2026-11-27-plan/cards/X2.md`, "For the local agent").

### A recorded UI click is keyed by the button's stable id: replay format 3 and `TickInput::clicked` is 64-bit    6cd1920    28 November 2026
Level:      Data, Compile, Behaviour
Changed:    A click in a recording named its button by EnTT index, which is a slot, and slots are reused: a process that
            had churned entities before it loaded the scene put the button at a different index than a fresh one did, and
            the same recording then clicked another button. A click is now recorded as a 64-bit key: the button's stable
            id when it has one, else 2^62 plus its index (an id is at most 2^53 - 1, so they cannot collide). The replay
            file grammar becomes one union version 3 and the writer emits the lowest version that can express what it
            holds: a recording whose clicks are all index keys (a registry with no ids, no clicks at all) is still
            version 2, byte for byte as before, and a click with an id key makes it version 3. The reader accepts 1 to 3
            and refuses 4. A version 3 file's click entries are keys; a version 1 or 2 file's are plain indices and are
            read as index keys, which is what they were. A click entry that is neither an id (1 to 2^53 - 1) nor a flagged
            32-bit index in a version 3 file, or a click above a 32-bit index in a version 1 or 2 file, is now a corrupt
            file and is refused (it was cut to 32 bits and accepted).
            Compile: `Input::TickInput::clicked` is `std::vector<uint64_t>` (was `uint32_t`); `UIInput::ClicksThisTick`
            returns `std::vector<uint64_t>`; `UIInput::BeginReplayedTickClicks` takes `const std::vector<uint64_t>&`; new
            `UIInput::ClickKeyOf` and `UIInput::kIndexKeyFlag`.
            Behaviour: a replay of a session recorded in this app (the 846aa4b entry, directly below this one, puts the
            app's registry in use) is a version 3 file as soon as a numbered button is clicked, so it cannot be read by
            a build before this one.
Affects:    Penumbra (pin 1a05128): no use found. `InputRecording`, `TickInput`, `ClicksThisTick`,
            `BeginReplayedTickClicks` and `UIInput::` are named in no file of `game/`, `tests/` or `CMakeLists.txt`.
            Magic Portals (pin 1fc77be): `InputRecording`, `ClicksThisTick`, `BeginReplayedTickClicks` and `UIInput::` are
            named in no file; `Input::TickInput` is declared in 10 test files (`tests/test_mp_splashflow.cpp`,
            `test_mp_restart.cpp`, `test_mp_langlayer.cpp`, `test_mp_desktop.cpp`, `test_mp_pictures.cpp`,
            `test_mp_contact_order.cpp`, `test_mp_startflow.cpp`, `test_mp_picker.cpp`, `test_mp_layer.cpp`,
            `test_mp_routes.cpp`) and none of them names its `clicked` member (the one hit for the word is a comment,
            `test_mp_layer.cpp:33415`), and none brace-initialises a `TickInput` positionally (searched for a braced
            initialiser after a `TickInput` name: none), so those files should compile unchanged. Its `--replay` option
            (`engine.replayPath`, `game/RunKind.hpp:43`) is the engine's launch flag, and the game reads no
            recording itself.
To do:      Nothing for either game beyond building; Magic Portals' 10 files are the ones to watch at the first build. A
            game that keeps recordings: a version 2 file still reads; re-record any made in the app, since their hashes
            moved in 846aa4b, the entry below this one.
Fallout:    Engine: `test_replay` (the version-1 hand-written file's click is now the index key 2^62 + 4 where it read 4;
            two new cases: a click recorded in a churned registry replays on the same button in a fresh one, and the
            format 3 boundaries), `test_uiinput` (two new cases). Neither game's suites are expected to move.
Migrator:   The reader: a version 1 or 2 recording is read as it always was. There is no tool to rewrite one as 3.
Switch:     A recording of a registry with no ids is written as version 2 exactly as before, which is the only switch.
Verified:   Cloud (GCC 13.3, Release, WERROR): `test_replay` and `test_uiinput` pass; before the change 12 checks of
            `test_replay` and 1 of `test_uiinput` failed (the churn case named another button in the fresh registry, the
            writer said version 2, the reader refused version 3). `tools/verify-replay.sh` on `MainScene` (GCC 13.3,
            lavapipe under Xvfb, Release): records 180 ticks, replays them ("Replay reproduced 180 of 180 recorded
            tick(s) across 4 checkpoint(s)") and catches a corrupted checkpoint at tick 180. The id-keyed click path was
            crossed by hand on a copy of `MainScene` with a button and `ClickCounterScript` added: the recording (version 2,
            no clicks) was turned into version 3 with `t 30 click 19` (the button's id, file order); replayed with
            `--screenshot-ui`, the button reads "CLICKED 1" with the id key and "CLICK ME" with no click and with the
            button's index key `2^62 + 18` (an id-bearing button is not matched by its index, on purpose), all three
            "Replay reproduced 180 of 180" (a click changes no hashed state), and a corrupted checkpoint in the click
            replay is caught at tick 120. Games' suites: not run.

### The app puts its registry in use: every scene it loads gets entity ids, and the editor numbers what it creates    846aa4b    28 November 2026
Level:      Behaviour, Data
Changed:    `SupersonicApp` calls `EntityIds::Attach` on its registry, so the editor and every packaged game run in an
            in-use registry. With no id handed out yet that changes no hash and no file; the first scene the app loads
            (the editor, `--scene`, a game's startup scene, a script's `loadScene`, Stop and undo) gives each entity an id
            in file order if the file has none, so the saved text now carries `"Id"` keys and a `"NextEntityId"`, and
            `StateHash` seeds those entities by id and folds the counter (the 5f9e593 entry, two entries below). Hash values of every scene the
            app loads move once, and a recording made before this commit is void against it. The values for the engine's
            own `assets/scenes/MainScene.scene`, `--frames 180 --fixed-step --hidden`, GCC 13.3 on lavapipe, checkpoints
            0, 60, 120, 180 of a fresh recording:
                before  406f7f32fe5928a4  34036de0540bcb20  3a5ec923493b0ed8  221931bf1fae63a7
                after   4b4f6070b2b09b25  d6a63d7ced40b341  a2a03d74d31e2069  146038be260a03e0
            (the scene is unchanged, still version 2 on disk; the load numbers it.) The editor's own demo scene, the one
            it builds when it is started with no `--scene` (`--hidden --frames 30 --fixed-step --record`, same machine),
            moves as well, because `initECS` now numbers it with `AssignAll`: checkpoint 0 885c00ae4a1b0f3f before,
            65d3f5f984e9afec after. Editor: every entity it creates (the 16 Create menu items, which reach 11
            `AssignIfInUse` sites, the 2 Create Child items, Duplicate, a prefab dragged in) gets a fresh id in an in-use
            registry; the demo scene is numbered when it is built; the Inspector shows `ID n` under the tag; and `EditHistory::capture` and
            `PlayMode::Play` number any entity that has none before they snapshot, so an entity a future editor feature
            makes with a bare `create()` cannot make Stop or Undo look like an edit nobody made. A registry that mixes
            id-bearing and id-less entities hashes the id-less ones by index: the engine does not mint for a game's own
            `registry.create()`. History: the snapshot text carries `NextEntityId` (undo and Stop put the counter back
            with the scene), but `EditHistory::CommitIfChanged` leaves that one line out of its comparison, so a change
            that moves only the counter (an entity created and destroyed between two checks, which the editor's 8-frame
            window makes easy) is not recorded as an undo step and does not empty the redo stack; the history's present
            still takes the new counter, so a later undo does not put it behind an id that was handed out and destroyed.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): both build a `SupersonicApp` (`game/main.cpp` of each),
            so the allocator is attached in their registry, but both clear `manifest.startupScene` (`game/main.cpp:750`
            and `:1252`) and load no scene, `StateHash` and `InputRecording` are named in no file of either, and both
            create every entity with a bare `registry.create()`. Attached with nothing handed out, the allocator adds
            nothing to a hash and nothing to a file, so no value of theirs moves. `EditHistory`, `PlayMode` and
            `SceneHierarchyPanel` are named in neither.
To do:      Nothing for either game beyond building. A game that loads scenes and records or hashes them: re-record its
            replays and re-pin any golden that holds a loaded-scene hash (one entry per value, from the game's side); a
            game that wants a scene it loads to keep today's hash has no switch (the card's open question: a manifest key
            to leave the registry not in use; the default is none, and neither live game needs one).
Fallout:    None expected for either game (above). Engine: no suite constructs `SupersonicApp`, so no engine pin moved
            from this line; `tools/verify-replay.sh` records and replays `MainScene` against itself and its checkpoint
            values differ from any recording made before this commit, as stated.
Migrator:   none (a version 2 scene is numbered by the load; re-saving it writes version 3).
Switch:     none for the app's registry. A game that does not want ids does not load a scene; a suite's raw registry is not
            in use.
Verified:   Cloud (GCC 13.3, lavapipe under Xvfb, Release): `test_undo` (141 checks) and `test_hierarchy` (124) pass with
            the new cases; before the change `test_undo` failed three checks (the phantom step after Play then Stop, and
            two missing ids) and `test_hierarchy` one (a live registry and the one loaded from its snapshot hashed
            differently at the start of Play). Removing the `AssignAll` call from `EditHistory::capture` makes
            `test_undo` fail, and removing it from `PlayMode::Play` makes `test_hierarchy` fail. The checkpoint values
            above are two real recordings, one by the engine at the commit before X2 and one by this commit. The
            counter-only rule came in a later fix pass: `test_undo` (155 checks) failed 6 of them before it and passes
            after, and comparing the whole text again, or not taking the new counter into the present, each fails it.
            The editor's Create menu, Duplicate, Undo, Redo, Play and Stop were not driven by a person (no one looked);
            the Inspector's `ID` line was not looked at. Games' suites: not run.

### A described component can hold a reference to another entity (`EntityRef`)    8ff00a7    28 November 2026
Level:      Data, Compile
Changed:    `RegisterDescribedComponent` accepts a field of the new type `EntityRef` (`core/ComponentFields.hpp`): a
            reference to another entity that stores its stable id (see the entries below), so it survives a save and a
            load, which a handle in a file never did. It is written as a JSON number inside the component's object, read
            back with `asId` (a value that is not an integer from 1 to 2^53 - 1 reads as "no reference" and the rest of
            the component still loads), and turned into a live entity by `EntityRef::Resolve(registry)`, which answers
            `entt::null` for an id nobody holds, a destroyed target included. `FieldVisitor` gains the virtual
            `Entity(name, EntityRef&)` with an empty default body, so a visitor written before it still compiles and
            shows nothing for such a field. The editor's inspector shows the id of an entity read-only under its tag and
            draws an `EntityRef` field as a typed integer with a green "resolves" or red "no entity" marker.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): no use found. `FieldVisitor`,
            `RegisterDescribedComponent`, `ComponentFields`, `EntityRef` and `InspectorPanel` are named in no file of
            `game/`, `tests/` or `CMakeLists.txt` of either clone (searched this run), and neither registers a described
            component. A reference needs an id, which an entity gets only in a registry that is in use; a game's own
            `registry.create()` entities have none.
To do:      Nothing. A game that wants to point one entity at another from a described component declares the field as
            `EntityRef`, gives both entities an id (`EntityIds::Assign`, or load them from a scene in an in-use
            registry), and calls `Resolve`. A game with its own `FieldVisitor` can override `Entity`.
Fallout:    None for either game. Engine: `test_componentfields` gains one case.
Migrator:   none
Switch:     none needed: a component without an `EntityRef` field is written and read exactly as before.
Verified:   Cloud (GCC 13.3, Release, WERROR): `test_componentfields` passes with the new case; before the change it did
            not compile (no `EntityRef`, no `FieldVisitor::Entity`). The inspector widget itself is not exercised
            anywhere on this box (no person looked at it). Games' suites: not run.

### The state hash seeds an entity by its stable id, and folds the id counter    5f9e593    28 November 2026
Level:      Behaviour
Changed:    `StateHash::Compute` seeds an entity that has an id (an `IdComponent` with a non-zero value, see the entry
            below) by a fixed domain constant and that 8-byte id, instead of by its EnTT index, and folds the allocator's
            next id (8 bytes) in once it is above 1, after the entities and before the physics settings. The extended
            coverage contributor (`RegisterExtendedCoverage`) does the same for an id-bearing entity, on its own 8-byte
            seed, so its value for an entity with no id is unchanged. Why: an index is a slot and slots are reused, so
            the same world held by a registry that churned and one that did not (A, B, C, destroy B, create D: live
            indices A0 C2 D1, the same world read into a fresh registry A0 C1 D2) hashed differently. With ids a world
            restored from its own snapshot hashes like the live one, PROVIDED the live registry already holds the
            `PhysicsSettings` a scene load installs: the hash folds the settings in only when the registry's context has
            them, a load always installs them, and a registry built by hand that never loaded a scene has none, so it
            differs from its own restored copy by that fold alone (measured: with no settings on the live registry the
            two hashes were 2530413978893187086 and 912080616527429447, equal once the live one had the defaults; the
            engine's own test gives its live registry the defaults first). An entity with no id, and a registry that
            is not in use or has handed out no id, hashes byte for byte as before: `kCanonical` (9336017844395371136), the recorded
            trails, the 659507729677990463 of the engine's own test scene at tick 0, and the two churn-world values
            (18159749333208168103 live, 14409948574961410087 read into a fresh registry) were all produced by the
            engine before this commit and are unchanged by it.
            Nothing in the app gives an entity an id at this commit, so no running program's hash moves yet; the commit
            that makes `SupersonicApp` put its registry in use records which values move and their old and new values.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): `StateHash` and `RegisterExtendedCoverage` are named
            in no file of `game/`, `tests/` or `CMakeLists.txt` of either clone (searched this run), and both create
            every entity with a bare `registry.create()`, which gets no id. So no value of theirs moves.
To do:      Nothing. A game that does hash a registry and wants the churn defect closed gives the entities it creates by
            hand an id with `EntityIds::Assign` when it makes them; a registry that mixes id-bearing and id-less entities
            still hashes the id-less ones by index. A game that wants a save-game's live world to hash like its restored
            copy also has to make the live registry hold the settings a load installs: put the defaults into a
            hand-built registry before hashing it (`registry.ctx().insert_or_assign<PhysicsSettings>({})`), or load a
            scene into it first. Without that the two differ by the settings fold, ids or no ids.
Fallout:    None expected for either game. Engine: `test_determinism` gains four cases and no existing pin moved; the fix
            pass added one pinned value, 912080616527429447 (the id-seeded hash of the cases' own world, captured on
            GCC 13.3: a value that did not exist before, so nothing moved, and the one MSVC run is what checks it).
Migrator:   none
Switch:     An entity with no `IdComponent` keeps the index seed, so a game that never calls `EntityIds::Attach` or
            `Assign`, and loads no scene that carries ids, hashes as before.
Verified:   Cloud (GCC 13.3, Release, WERROR): `test_determinism` passes (184 checks at this commit, 186 with the fix
            pass's two pin checks) with `kCanonical` and the trails unchanged; before the change four checks in three
            of the new cases failed (the live and the restored world hashed differently, the counter changed nothing,
            and the extended coverage's id seed was the index's, two checks). Changing one bit of the domain constant, or
            folding the id as 4 bytes, fails exactly the two pin checks. Games' suites: not run.

### Scenes can carry stable entity ids: scene format 3, and AssetVersion is split in three    9b379ed    28 November 2026
Level:      Data, Compile
Changed:    A scene file may carry a per-entity `"Id"` (an integer from 1 to 2^53 - 1) and a header `"NextEntityId"`, so
            an entity can be named across a save, a rollback or a replay made in another process, which its EnTT handle
            cannot (a handle's index is reused: A, B, C, destroy B, create D puts D in B's slot, and the same scene read
            into a fresh registry puts it elsewhere). The feature is opt-in per registry (`core/EntityIds.hpp`): a
            registry is "in use" once `EntityIds::Attach` has run on it or a file carrying ids is loaded into it; in an
            in-use registry a scene load, a prefab and a queued spawn give every entity an id, and in any other registry
            nothing changes, so no id, no new key in a file and no change to a hash. Parent and `JointConnectedBody` stay
            array indices. Scene format version 2 becomes 3, because an older build that loaded a version 3 scene would
            drop the ids, report success and save the scene back without them: it refuses it instead ("written by a newer
            build"). Prefabs and materials did not change shape and stay at 2, so an older build keeps loading them.
            An id is not reissued while the scene stays loaded; a LOAD puts the counter back where the file had it
            (`NextEntityId`), so undo, Stop and a scene change do reissue: undo a creation and the next entity made takes
            the undone one's number. An id names an entity within one load of one scene plus whatever a save carries
            across; a game that needs "never two entities" across loads keeps its own record.
            Load refusals, scene left untouched: an `Id` that is not an integer from 1 to 2^53 - 1 or is repeated, a
            `NextEntityId` that is not an integer from 1 to 2^53. The writer and the loader agree on that: the writer
            never emits an `Id` the loader would refuse. `IdComponent` is a public struct, so a game can put one on an
            entity by hand; a value from 1 to 2^53 - 1 that no other entity holds IS the entity's id (`Attach` indexes the
            ones already there, in storage order, and `Assign`, `AssignIfInUse` and `AssignAll` take the ones added later
            and move the counter past them, so it cannot hand the same number to a second entity, which would have made
            the writer emit two entities with one `Id` and the loader refuse the file: undo, Stop and a snapshot restore
            all failed on such a registry). A value that is no id (past 2^53 - 1, or one another entity holds; the earlier
            entity in storage order keeps it) is replaced by a fresh id, logged once per scene, or removed when none is
            left; and the writer leaves such an `Id` out of the file with one log line, so the entity is numbered afresh
            by the load. `AssignAll` places every id already on an entity before it mints for the rest, which it does in
            storage order (creation order only until the first destroy).
            Compile: `AssetVersion::kCurrent` is gone; use `kScene` (3), `kPrefab` (2) and `kMaterial` (2), and
            `AssetVersion::IsReadable` and `TooNewMessage` take the newest version of the kind of file as a last argument.
            New: `IdComponent`, `EntityIds::*`, `SceneGeneration` (a counter in the registry context bumped by every
            successful scene load, in no hash and no file), `PrefabSerializer::InstantiatePrefab`'s optional fourth
            parameter `reservedId`, and `ScriptEngine::PendingCommands::Spawn::reservedId`. Nothing calls `Attach` yet in
            the app (a later X2 commit does), so a build at this commit changes no running program's hash or load
            behaviour; a scene saved by it says Version 3, which a build before it refuses.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): no use found. Searched in `game/`, `tests/` and
            `CMakeLists.txt` of both clones: AssetVersion, kCurrent, IdComponent, EntityRef, EntityIds, SceneGeneration,
            StateHash, InputRecording, SceneSerializer, PrefabSerializer, InstantiatePrefab, PendingCommands,
            MaterialLibrary, ComponentFields, FieldVisitor, RegisterDescribedComponent, PlayMode, EditHistory,
            SceneHierarchyPanel: 0 files each in both. Neither creates a scene, prefab or material file with the engine.
            Both create every entity with a bare `registry.create()` (Magic Portals 81 sites, for example
            `game/sim/LevelBuilder.cpp:45`; Penumbra 6, `game/render/CameraRig.cpp:60`, `ShadowRenderer.cpp:236`,
            `SpriteRenderer.cpp:172`, `ParticleRenderer.cpp:198`, `LightRenderer.cpp:138,147`), and those entities get no
            id. The names `IdComponent`, `EntityRef`, `EntityIds` and `SceneGeneration` occur in neither game, which
            hold 65 `using namespace Supersonic` lines between them.
To do:      Nothing for either game beyond building against the new engine. A game that reads or writes scenes: re-save
            them once (they say version 3), and replace any `AssetVersion::kCurrent` by the constant of the file it
            means. A game that wants an entity it creates by hand to carry an id calls `EntityIds::Assign` on it; one
            that emplaces an `IdComponent` itself after `Attach` calls `Assign` on that entity too, because nothing
            else notices it until `AssignAll` (the editor's undo capture and Play) or a save.
Fallout:    Engine suites that moved: `test_serialize` (the five tests that named `kCurrent` now name the constant of
            their file; a saved scene says Version 3) and `test_materials` (`kMaterial`); new `test_entityids`. No
            hash, replay or golden moved. Neither game's suites are expected to move. Neither game puts an
            `IdComponent` on anything (`IdComponent` and `EntityIds` are named in no file of either), so the rule for
            a hand-made one changes nothing for them.
Migrator:   The loader: a version 2 scene loaded into an in-use registry gets ids 1 to n in file order, and its next save
            writes them. No tool is needed.
Switch:     Do not call `EntityIds::Attach`, and load no file that carries an `Id`: the registry then behaves as it did.
            The newer-build refusal of a version 3 scene by an older build has no switch.
Verified:   Cloud (GCC 13.3, Release, WERROR): the new `test_entityids` and the changed `test_serialize` and
            `test_materials` pass; before the change the three did not compile. The whole ctest run was measured once, on
            the final tree of this work (the summary entry above has it), not at this commit. The hand-made `IdComponent`
            rule and the writer's guard came in a later fix pass: `test_entityids` (277 checks) failed 33 checks of the
            two new cases before it and passes after, and a mutation of each part (Attach's order and its skipped loop,
            Assign returning the value unindexed, `AssignAll`'s first pass, the removal when no id is left, the writer's
            range check and its repeat check taken out one at a time, the writer's log line, the once-only flag) fails
            the suite. Games' suites: not run.

### GPU-pass tests: a pixel suite, seven small additive engine additions, and a synchronization fix in the screen overlay's pass    ea99421 0bc54da and the fix pass after them    28 November 2026
Level:      Compile (additive), Behaviour (a validation message; no picture)
Changed:    Nothing a game draws, hashes, loads or links changes: no picture, no hash, no file format, no shader blob, and
            `stb_image_write`'s one implementation stays in `src/renderer/ScreenCapture.cpp`. One fix, found by the new
            suite: the screen overlay's render pass loads the image the composite has just written and named no
            dependency covering that read, so under synchronization validation (`VK_LAYER_VALIDATE_SYNC=1`) every frame
            that drew an overlay quad reported `SYNC-HAZARD-READ-AFTER-WRITE` at `vkCmdBeginRenderPass`. The pass now
            names it (source: the composite's attachment write; destination: the attachment read), and has a
            framebuffer of its own, because render pass dependencies are part of compatibility and the composite's
            framebuffer is no longer compatible with it. Nothing drawn moves: the overlay blends the same pixels
            (`test_gpupass` holds it to the display-space blend within 1/255 before and after). A new suite, `test_gpupass`
            (device-labelled), reads pixels the engine's own passes produced and holds them against CPU oracles; its two
            headers, `tests/GpuHarness.hpp` (image readers and diff helpers) and `tests/FrameHarness.hpp` (a whole scene
            through the real renderer), are reachable from a game's suites through `Supersonic::TestHarness`. Seven
            engine additions (six new functions and one new parameter), none called by anything in the engine except the
            code that implements them: (1) `ScreenCapture::ReadRgba(device, pool, image, w, h, out, error)` (what
            `WritePng` does before it forces the alpha and writes the file; `WritePng` calls it and writes the same bytes
            as before); (2 to 5) `VulkanOffscreen::SetSceneReadable(bool)`, `GetSceneImage()`, `GetSceneImageUsage()` and
            `SceneReadable()` (they add `eTransferSrc` to the HDR scene image, at both places it is made; off by default,
            and nothing in the engine turns it on, so a phone's image keeps exactly the usage it has today; a change of
            the setting rebuilds the target); (6) `VulkanImage::GetUsage()`; and (7) a sixth parameter of the
            `VulkanRenderer` constructor, `pipelineCachePath`, defaulted to `"cache/pipeline_cache.bin"`, the path that
            was hardwired. In the two test headers, where a suite of a game would notice: `DiffImages` treats a NaN
            (never equal to anything, itself included) and any difference involving an infinity as an infinite difference
            that no tolerance excuses (a float image of nothing but NaN used to diff as identical to zeros);
            `FrameHarness` says where its pipeline-cache file is
            (`CachePath()`) and removes it after its renderer has been destroyed (the renderer saves it as it goes, so it
            used to be left in the temp directory by every harness), and `ResetScene` puts back `EnvironmentSettings` as
            well as the other context entries the renderer reads.
Affects:    Penumbra (pin 1a05128; searched at its clone's HEAD, d4725ea): no use of `ScreenCapture`, `VulkanOffscreen`,
            `VulkanImage`, `stbi_write_png`, `STB_IMAGE_WRITE_IMPLEMENTATION`, `ReadRgba`, `SetSceneReadable`,
            `GetSceneImage`, `DeviceFixture`, `GpuHarness` or `FrameHarness` in `game/` or `tests/`; its only
            `VulkanRenderer` hits are two comments, `game/render/TextureCache.cpp:429` and `game/render/FontAtlas.cpp:593`,
            which name `VulkanRenderer.cpp`, and it constructs none. Its lit 2D path and its HUD overlay are what the
            new suite checks against their CPU twins, which is a reason to adopt the harness later and no work now.
            Magic Portals (pin 1fc77be; searched at its clone's HEAD, a010145): no use of `VulkanRenderer`, `VulkanImage`,
            `ReadRgba`, `SetSceneReadable`, `GetSceneImage`, `DeviceFixture`, `GpuHarness` or `FrameHarness` in `game/` or
            `tests/`; its `VulkanOffscreen` and `ScreenCapture` hits are two data files, `game/data/sky.json:43` and
            `game/data/edge_cover.json:51`, and two comments, `game/sim/PictureBake.cpp:55` and `game/sim/FontBake.cpp:48`.
            ONE COUPLING, and it is unchanged: its code and tests call `stbi_write_png` and `stbi_write_png_to_func`
            (`game/sim/PictureBake.cpp:209`, `game/sim/FontBake.cpp:407`, `game/MagicPortalsLayer.cpp:853` and `:2621`,
            `tests/test_mp_layer.cpp:28388` and `:31317`), whose only definition is the engine's
            `STB_IMAGE_WRITE_IMPLEMENTATION`; `ScreenCapture.cpp` is a file this change edits, and the define is still on
            its fifth line and `stbi_write_png` and `stbi_write_png_to_func` are still defined in its object file (`nm`).
            Its `WritePng` hits are its own `ArtWritePng` helper, not `ScreenCapture::WritePng`.
To do:      Nothing. A game that wants a pixel suite builds against `Supersonic::TestHarness`, links `SupersonicCore`, and
            includes `GpuHarness.hpp` and `FrameHarness.hpp`. When bumping the pin, Magic Portals should confirm it still
            links (its `stbi_write_png` calls resolve against `ScreenCapture.cpp`).
Fallout:    None expected. Pictures, hashes and formats are unchanged; the one default that matters, `SetSceneReadable`, is
            off. A game that builds a `VulkanRenderer` itself (neither does) keeps today's cache path. Both games draw
            the screen overlay: Penumbra's HUD, in 18 files of `game/` and `tests/` that name `ScreenOverlay`
            (`game/PenumbraLayer.{cpp,hpp}`, `game/main.cpp`, `game/render/{CameraRig,Splash,TextureCache,HudRenderer}.{cpp,hpp}`,
            `game/render/{FontAtlas,TextureDecode,View}.hpp`, and `tests/test_pn_render_{english,hud,pause,touch}.cpp`); and
            Magic Portals, in 11 (`game/MagicPortalsLayer.{cpp,hpp}`, `game/sim/Splash.{cpp,hpp}`,
            `tests/test_mp_{desktop,langlayer,layer,picker,splashflow,startflow}.cpp`, and the data file
            `game/data/ui.json`). So a run of either under synchronization validation that reported the hazard stops
            reporting it; that is the only difference, and a validation run that still reports one at the overlay's pass
            is a finding.
Migrator:   none
Switch:     none needed
Verified:   Cloud (GCC 13.3, lavapipe under Xvfb, validation layer 1.3.275): `test_gpupass` did not compile before the
            change (the engine additions it calls were missing) and passes after it. All 68 ctest entries pass in the default
            setting; the two suites that read the other switches, `test_device` and `test_gpupass`, also pass with
            `SUPERSONIC_TEST_VULKAN_1_0=1` (an instance made for Vulkan 1.0) and with `SUPERSONIC_TEST_COMPACT_SCENE=1`
            (no other suite reads either). In the validation-ON tree it reports 0 validation errors, and under
            `VK_LAYER_VALIDATE_SYNC=1` it reported 2 `SYNC-HAZARD-READ-AFTER-WRITE` (one per overlay frame) before the
            overlay pass's dependency and 0 after. Games' suites: not run, and neither game uses what changed. Not run:
            Magic Portals' `test_mp_layer` link against this commit, which only its laptop can do.

### A validation-ON check step, and the device-suite fixture reads its settings in one place    45d08f3, extended by ea99421 and the fix pass after it    28 November 2026
Level:      Build
Changed:    Nothing a game draws, hashes, loads or links changes. `tools/check.sh validation` is a new step: it builds
            a second Release tree with `-DSUPERSONIC_ENABLE_VALIDATION=ON`, runs the device suites in it four ways (the
            plain device, an instance made for Vulkan 1.0, the compact scene set, and synchronization validation,
            `VK_LAYER_VALIDATE_SYNC=1`) and a rendered scene three ways (plain, `--compact-scene`, synchronization
            validation), and requires the validation layers to have LOADED, with three controls that must hold: the same
            suites in a tree without the layers must fail, `verify-frames.sh --require-validation` against an engine
            without them must fail, and for the synchronization legs, whose switch a newer layer could stop honouring
            without any leg noticing, one deliberate hazard (`test_device` with `SUPERSONIC_TEST_SYNC_HAZARD=1`, which
            runs nothing else) that the layer must report with the switch on, in its own `SYNC-HAZARD` words, and that
            the same run must fail to report with the switch off. `tools/verify-frames.sh` gains `--require-validation`
            and a repeatable `--engine-arg`. `tests/DeviceFixture.hpp`, which `Supersonic::TestHarness` exposes to a
            game's suites, gains `EnvironmentFlag`, `CheckValidationRequirement`, `CheckValidationSilent` and
            `StartDeviceSuite` (the skip, failure and requirement logic every device suite's `main` shared by copy),
            reads `SUPERSONIC_TEST_VULKAN_1_0` and `SUPERSONIC_TEST_COMPACT_SCENE` and asserts they took effect, and a
            suite built on it fails under `SUPERSONIC_REQUIRE_VALIDATION=1` unless the layers loaded. A new header,
            `tests/GpuHarness.hpp`, reads images back for a test (`test_device` now uses it instead of a private copy)
            and holds `ProvokeSynchronizationHazard`, the deliberate hazard, which no suite calls in a normal run.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): not used. Searched `game/`, `tests/` and the
            docs of both clones (HEADs d4725ea and a010145) for `DeviceFixture`, `REQUIRE_DEVICE`,
            `REQUIRE_VALIDATION`, `VALIDATE_SYNC`, `StartDeviceSuite`, `SUPERSONIC_TEST_`, `verify-frames` and
            `tools/check.sh`: nothing, except one planning note of Magic Portals that names `tools/check.sh` in
            passing. Neither game has a suite that opens a device (their picture checks are executable runs with
            `--screenshot`).
To do:      Nothing. A game that adds a device suite of its own can use `StartDeviceSuite("name")` as its first line
            and `CheckValidationSilent()` as its last check, and gets the same four environment switches.
Fallout:    None. `DeviceFixture::Create` has the signature it had.
Migrator:   none
Switch:     none needed
Verified:   Cloud (GCC 13.3, lavapipe under Xvfb, Mesa 25.2.8, validation layer 1.3.275): `tools/check.sh validation` passes,
            with its three controls holding; `SUPERSONIC_REQUIRE_VALIDATION=1 test_device` exited 0 in the Release
            tree before the first commit and exits 1 saying the layers did not load after it. The synchronization
            control: with `VK_LAYER_VALIDATE_SYNC=1` the layer reported one `SYNC-HAZARD-WRITE-AFTER-WRITE` for the
            deliberate hazard, and without it nothing was reported and the run failed; the step reports `CONTROL
            BROKEN` when the switch is misnamed (a layer that ignores it) and when the negative leg is left with the
            switch on (both tried). Games' suites: not run, and none of them uses what changed.

### A start that fails after the job system came up exits instead of hanging    the commit after the merge of the two lines    28 November 2026
Level:      Behaviour
Changed:    `SupersonicApp`'s constructor starts the job system's workers and its destructor stops them, and a
            constructor that throws never runs its destructor. A start that failed after that point (a shader that
            will not open, no GPU the engine accepts, a refused swapchain) left the workers waiting, and the process
            then hung at exit in the pool's own destructor instead of returning its error (on glibc it blocks for
            ever; on Windows the still-joinable threads ended the process with `0xC0000409`). A member of the app
            now stops the workers however the constructor ends. The exit code is 1 and the error is printed, as the
            code in `main` and in both games always meant.
Affects:    Both games: Penumbra (`game/main.cpp:982,996`) and Magic Portals (`game/main.cpp:181-190`, "18 of 18 runs
            of the constructor-throw probe") each call `JobSystem::Shutdown()` in their own catch for exactly this
            reason. Their workaround is now redundant and harmless: `Shutdown` is idempotent and returns at once
            when the pool is not running.
To do:      Nothing. Optional: drop the two workarounds and their comments, as a commit of the game's own.
Fallout:    None expected. A run that starts is unchanged. A run that fails to start now ends; a game test that
            relied on a failed start never ending would be the only thing that notices, and neither game has one
            that was found.
Migrator:   none
Switch:     none
Verified:   Cloud (GCC 13.3, lavapipe under Xvfb): the engine run from an empty directory hung (a 90 second timeout
            killed it) before the change and exits 1 with `BloomPass could not open shader` after it;
            `tools/verify-failed-start.sh` fails on the unfixed engine and passes on the fixed one. Games' suites:
            not run.

### The friction line joins main    a2f4873..1fc77be (1700e93 e709342 6167229 21e14b6 6048936 5d3fa31 1fc77be)    20 and 27 November 2026
Level:      Behaviour, Compile, Build
Changed:    Physics, every scene with rigid bodies, no switch: contact friction acts along two tangent axes
            fixed for the step with signed accumulators, so a box at rest stays at rest at every friction
            (before, at a combined friction of 0.4 to 0.6 it was walked sideways at 5.7 to 8.8 units a second,
            awake); a resting body no longer holds a neighbour awake, so stacks sleep (a new runtime field,
            `RigidBodyComponent::stirringAtStepStart`, not saved and not hashed); a bounce happens at the touch
            and not across a gap, and an approach slower than max(0.1, 2 x |g| x dt) metres a second is not a
            bounce. `StateHash` values for scenes with bodies in contact move (`kCanonical` in
            `tests/test_determinism.cpp` went from 6794834318059694172 to 9336017844395371136), and so does the
            picture of any scene whose bodies touch (the engine's `MainScene` at 120 frames).
            Vulkan: `minimumVulkanMinor` may be 0; the instance asks for 1.0 only of a loader that speaks nothing
            newer (before, 1.2 always, a failed start there); the GPU is chosen hardware before software, then
            1.2 or newer, then discrete (before, the first discrete one, else the first), so a machine with
            several GPUs can run on a different one; the ImGui backend is told the instance's version; an
            opt-in compact scene set for GPUs that allow few storage buffers
            (`GameManifest::compactSceneForOldGpus`, default false, and `--compact-scene`, `--vulkan-1-0`);
            both screen-overlay pipelines are built with the device's scene-set choice; a new blob,
            `assets/shaders/frag_compact.spv`; `SHADER_JOBS` accepts a third `=-DNAME` field.
            Compile: `GameRuntime::AllocatorVulkanMinor` takes two arguments, `VulkanDevice`'s constructor takes
            the instance's version, `ScreenOverlayPipelineOptions` takes a required second parameter.
Affects:    Penumbra (pin 1a05128): physics, no use found: `game/`, `tests/` and `CMakeLists.txt` were searched
            for `PhysicsSystem`, `RigidBodyComponent`, `PhysicsMaterial`, `PhysicsSettings`, the collider
            components, `ConvexHull`, `JointComponent`, `stableContactOrder`, `sortedContactExits`, `isSleeping`,
            `ContactTracker`, `Raycast`, `OverlapSphere`, `IsGrounded`, `StateHash` and `InputRecording`
            (nothing; its own Eth layer does the game's collision). Vulkan: `game/main.cpp:759` sets
            `minimumVulkanMinor` to 1 (mobile) or 2, which resolves the same either way; it uses no
            `VulkanDevice`, `VulkanPipeline`, `ScreenOverlayPipelineOptions`, `AllocatorVulkanMinor` or
            `SceneLimits`. The window overlay is used today: `game/main.cpp:822-824` sets
            `Placement::WindowWhenScaled` in a mobile build and `--hud-res picture|scaled|window` selects it on a
            desktop, and its pipeline is built through the function this change touches. Penumbra does not opt
            into the compact set (`compactSceneForOldGpus` is false), so the new flag is false for it and its
            overlay is built as before. A player with several GPUs may now run on a different one. Packaging:
            `tools/make_release.py`, `tools/apple/make_app.sh` and `tools/build_linux.sh` copy every `.spv`, so
            a download gains `frag_compact.spv` (30,508 bytes). Magic Portals (pin 1fc77be): already on this
            line.
To do:      Penumbra: `git -C engine fetch`, check out the merge commit, `git add engine` in a commit of its own;
            rebuild; run `build/tests/test_pn_all.exe` once. No source edit. Optional and separate: set
            `minimumVulkanMinor` 0 and `compactSceneForOldGpus` true as Magic Portals does
            (`game/main.cpp:1240-1243`), after a run on an old phone.
Fallout:    Engine: the pins of `test_determinism` and the tests of `test_physics` are the friction branch's,
            already re-recorded; no further engine golden is expected to move if the checks hold, and `MainScene`
            at 120 frames differs from its 1a05128 picture by design (two bodies land and bounce there) and
            equals 1fc77be's. Penumbra: none expected; `test_pn_all` verdicts and check counts equal at both
            pins (`test_pn_render_hud` was red on the owner's PC before any engine change; a different count
            after the move is a finding, the same count is not); on a machine with several GPUs a changed GPU
            choice changes pictures and is not a finding. Magic Portals: none expected.
Migrator:   none
Switch:     Physics has none: pin at or before 1a05128 for the old solver. The compact set, the 1.0 floor and
            the two command-line flags are opt-in. Device order and the instance version have no switch.
Verified:   not run (this entry is written before the merge is verified; the follow-up commit fills it in).

### The improvements branch joins the friction line    a2f4873..1a05128 (37 commits)    4 to 17 November 2026
Level:      Behaviour, Build
Changed:    Simulation: bit for bit for finite input by the commits' own claims, and measured so on `main` alone
            (the 11 November local run: 91 of 91 Magic Portals suites identical). The one default that can
            change a result: a joint whose effective-mass determinant was under the old absolute floor now
            solves instead of doing nothing, which is the 3x3 case (a body over about 464 kg hung from the
            world, `Joints.cpp:20-27,141-151`) and the 2x2 angular case (a determinant under 1e-8, so a body
            turning with an inertia above roughly 1e4 kg m2, `Joints.cpp:154-163`; derived from the constants,
            not run).
            Opt-in, default off: `PhysicsSettings::stableContactOrder` and `sortedContactExits` (scene keys
            `StableContactOrder` and `SortedContactExits`, written only when on),
            `StateHash::RegisterExtendedCoverage`, `ScreenOverlay::Placement`, `MeshResidency::HostVisible`,
            `RenderScaleControl::RequestCapped` and `NoteScene`, `DynamicResolution` tiers and scene memory.
            The dynamic-resolution controller itself was rewritten and is claimed to behave byte for byte as
            before for a game that sets none of the new fields.
            On paths that already failed: JSON accepts a UTF-8 BOM and reads numbers in the C locale; Play,
            Stop and undo snapshots are written at nine digits (scene files keep six); a prefab or material
            from a newer build is refused; the material writer and the component writers hold the
            finite-number guard and the classic locale.
            Build and tests: `SUPERSONIC_PRECOMPILE_HEADERS` is ON (PRIVATE to `SupersonicCore`, so the first
            build after the pin move recompiles the engine), `SUPERSONIC_BUILD_BENCHMARKS` is OFF, `LICENSE` is
            the MIT text (it was MIT No Attribution, until 15 November), `THIRD_PARTY_LICENSES.md` lists a
            tinygltf patch, and a suite that uses the engine's `TEST_MAIN` calls `test::noModalDialogs()`
            (MSVC: a CRT assertion ends the process with exit code 3, no dialog). A suite with its own `main`
            or its own copy of the macro gets nothing from this.
Affects:    Magic Portals (pin 1fc77be): `PhysicsSettings` is default-constructed and only gravity is set
            (`game/sim/Game.cpp:230-240`, `game/spike/main.cpp:175-177`), so the two new fields stay off;
            `ConvexHullCache` is used directly with an unchanged `Get('', path)`
            (`tests/test_mp_geometry.cpp:75,97`, `tests/test_mp_levels.cpp:421`); hinge and loose-body masses
            are density times area with densities at most 1.0 (`game/data/materials.json`,
            `LevelBuilder.cpp:62`, `MassOf` :346; a seesaw is about 3 kg), far below both thresholds of the
            joint change; `Json` gains BOM and locale tolerance only; `tools/package/test_vulkan_wiring.py`,
            `tools/ci/test_notice.py` and `NOTICE.md` read the engine tree. Dynamic resolution: Magic Portals'
            phone profile turns it on and sets `relaxed_rise`, `min_target_height` and `emergency_below_fps`
            (`game/main.cpp:1228-1236`, `game/data/engine.json:115-141`), which is the controller `main`
            rewrote; the claim that nothing changes rests on the commit messages and the stand-in-device tests
            in `test_gameruntime`, not on any run with a phone. `TEST_MAIN`: Magic Portals does not use the
            engine's; its suites use its own `MP_TEST_MAIN`, a hand copy (`tests/MpSuite.hpp:49-54`), and
            `noModalDialogs` is called nowhere in `game/` or `tests/`, so for it the pin move changes nothing
            and a CRT assertion in `test_mp` still opens a dialog under MSVC Debug. Penumbra (pin 1a05128):
            already on this line; it uses `RenderScaleControl::NoteScene` (`PenumbraLayer.cpp:1271`) and
            `MeshResidency::HostVisible` (`render/ShadowRenderer.cpp:280`), which exist only here. Three of its
            17 suites use `TEST_MAIN` through `supersonic_add_test` (`test_pn_render_input`,
            `test_pn_render_pause`, `test_pn_render_touch`) and gain `noModalDialogs`.
            Data: none; neither game uses `SceneSerializer`, `PrefabSerializer`, `MaterialLibrary`,
            `SceneManager`, `AssetVersion`, `ScriptPluginApi` or `HotReload`.
To do:      Magic Portals: move the pin and rebuild (the configure re-runs by itself,
            `game/CMakeLists.txt:134-141`); no source edit; run the Python suites in `tools/ci` and
            `tools/package`, because they read the engine tree. Optional, the game's own decision and a
            separate commit: call `::test::noModalDialogs()` at the top of `main` in `tests/test_mp.cpp` so a
            CRT assertion ends a suite with exit code 3 instead of a dialog. Later, and also the game's own
            decision: turning `stableContactOrder` on re-records every baseline that holds a large hull
            manifold, so it is not part of this move.
Fallout:    Magic Portals: none expected; the routes, `test_mp_timebase` (132 of 138 loose bodies asleep at
            tick 420), the gold routes, `classic_hud.json`, `menu_screens.json` and the f420 sweep stay as
            they are, and if any moves it is bisected and reported, never re-recorded. Dynamic resolution: no
            desktop capture can show a change (the engine builds no controller for a capture, a `--fixed-step`
            run, a replay or a recording), so the phone profile's behaviour needs a phone run.
Migrator:   none
Switch:     Every new feature is opt-in or off. Precompiled headers: `-DSUPERSONIC_PRECOMPILE_HEADERS=OFF`.
            The hardening fixes have no switch.
Verified:   not run (this entry is written before the merge is verified; the follow-up commit fills it in).

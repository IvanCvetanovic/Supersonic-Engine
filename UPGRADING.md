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

The ledger starts here. Anything earlier than the two entries below is in `git log` and in
[docs/planning/](docs/planning/README.md). The two entries are the two engine lines joining, and each is
written for the game that was on the other line: a game on `main` (Penumbra) reads the first, a game on
`friction-fixed-tangent` (Magic Portals) reads the second. Their headings are the commit ranges they
cover, not the merge commit, because a commit cannot name its own hash; the follow-up commit that records
the pin move and the verification moves them under that hash (rule 5).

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
            `FrameHarness` takes an optional cache path as its last argument and says where its pipeline-cache file is
            (`CachePath()`), removes it after its renderer has been destroyed (the renderer saves it as it goes, so it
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

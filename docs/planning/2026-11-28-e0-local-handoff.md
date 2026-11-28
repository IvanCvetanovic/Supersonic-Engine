# Local verification handoff: the two engine lines joined (E0), 28 November 2026

**Read this first if you are the agent asked to verify the merge on the owner's PC.**
It says what the merge is, what the cloud session has and has not checked, and what to run, in
order, with the result each step should give. It is the second document of this kind; the first
is [2026-11-11-local-verification-handoff.md](2026-11-11-local-verification-handoff.md), whose
commands, fallbacks and recipes (L1 build, L2 replay, L3 device suite, L4 pictures, L5 games, L9
benchmarks) this one points back to instead of repeating. Read its Rules and the three Outcome
sections once: the surprises they record (Smart App Control, `pwsh`, a Git Bash `bash`, absolute
screenshot paths, `build-lv` not git-ignored) will happen again.

The work is gate **E0.3** of [E0](2026-11-27-plan/cards/E0.md) in the
[detailed plan](2026-11-27-detailed-plan.md). The branch is `claude/beautiful-cray-qs85oy`. The code to
verify is **`36ef7ef`**: the `--no-ff` merge `9ac7861` of `origin/friction-fixed-tangent` (1fc77be) into the
planning branch (`origin/main`, 1a05128, plus documents), and one commit on top of it, `36ef7ef`, which
makes a start that fails exit instead of hang (found while testing the merge; see below). Wherever this
document says `36ef7ef` it means that code. If the branch has moved on past `36ef7ef` when you read this,
check out `36ef7ef` itself: later cards change other things. Nothing has been pushed to `main`, no tag
exists, no game has moved its pin, and no pull request is open.

Like the other records in this directory it is a dated snapshot: do not edit the sections above
[Outcome](#outcome) to match what you find. Append to Outcome, on a new branch, `local-verification-e0`,
and not to `main`.

## Rules

1. **A failing check is a finding, not an obstacle.** Do not weaken a test, widen a tolerance, delete an
   assertion, mark something Skipped or re-record a baseline, a golden, a route or a hash to get green.
   Find the cause, say what it is, and stop at anything you cannot explain. A failure at step E1 or E2
   ends the run.
2. **A moved value in a game is the most important thing you can find.** Both games pin an engine commit
   and compare against their own goldens. The expectation for every comparison below is written down
   *before* it runs; a result that differs from it is reported, not explained away, and nothing is
   re-recorded.
3. **Commits are the owner's:** author and committer `IvanCvetanovic <icvetanovic99@gmail.com>`, no
   `Co-Authored-By` or session trailers. Do not push to `main`, do not tag, do not bump a game's engine
   pin, do not edit a game's `CLAUDE.md` or `DEVLOG.md`, and do not open a pull request. Tags, both pin
   bumps and those edits are the plan's separate step **E0-pins**, which the owner starts after this
   document's Outcome is read.
4. **Run each executable once.** Smart App Control may refuse a freshly built one and notify each time.
   A `Not Run` is the machine: report it as that, with the exit code, and do not turn the feature off.
   Read an exit code only from a process that started.
5. **Use absolute paths for screenshots**, or they land inside a submodule.
6. **Record the machine** at the top of your Outcome for each laptop: OS build, CPU, every GPU Vulkan
   lists (`vulkaninfo --summary`), driver versions, compiler and CMake versions, the Vulkan SDK version
   (and whether `glslc` is 1.4.357.0), and whether Smart App Control is enforced. The RTX laptop's are not
   written down anywhere yet; this is the first run that can.

## What the merge is

Two lines of the engine had grown from the same base, `a2f4873`, and neither contained the other.

- `main` (1a05128, 37 commits): the 11 November improvement branch (Linux replay check, simulation fixes,
  same-bit speed-ups, opt-in determinism switches, a device suite), the MIT licence, and render controls
  (`ScreenOverlay::Placement`, `DynamicResolution` tiers, `RenderScaleControl`). **Penumbra pins this.**
- `friction-fixed-tangent` (1fc77be, 7 commits): friction on two tangent axes fixed for the step,
  sleeping stacks, restitution at the touch, a rest speed tied to gravity; a Vulkan 1.0 floor, a compact
  scene set for GPUs with few storage buffers (`frag_compact.spv`), and a new GPU choice order.
  **Magic Portals pins this.**

The merge conflicted in three files (`README.md`, `src/renderer/VulkanRenderer.cpp`,
`tests/test_gameruntime.cpp`), and two more breaks that git cannot see were found by reading. All five are
resolved in the merge commit:

1. `README.md`: the `test_gameruntime` and `test_launchoptions` rows are the union of both sides.
2. `VulkanRenderer.cpp`: main moved the overlay options into one function, `screenOverlayOptions()`, and
   friction's flag was written into the block main deleted. The flag now lives in
   `ScreenOverlayPipelineOptions(cache, compactSceneSet)`, **with no default**, so a caller that forgets it
   does not compile, and `VulkanRenderer::requireDeviceSceneSet` throws, naming the pipeline, when any
   pipeline it builds disagrees with the device's choice (the window overlay's check sits outside the `try`
   that would otherwise turn it into one quiet log line).
3. `test_gameruntime.cpp`: both sides' tests are defined and called; the renamed
   `...ClampedIntoZeroToTwo` is the one called.
4. `tests/DeviceFixture.hpp` called a constructor that friction changed; it now passes the instance's API
   version.
5. A new device test, `testTheOverlayPipelineFollowsTheSceneSetTheDeviceChose` in `test_device`, builds the
   overlay pipeline both ways and checks it answers the choice it was asked.

And one defect that was already there, found by the negative control of item 2: **a start that threw after the
job system's workers were running hung at exit instead of returning its error** (`SupersonicApp`'s constructor
starts the workers, its destructor stops them, and a constructor that throws never runs its destructor). Both
games work around it in their own `main` (Magic Portals measured it on 18 of 18 runs on Windows, as
`0xC0000409`; Penumbra on glibc). Commit `36ef7ef` stops the workers from a member of the app, with its own
UPGRADING entry and `tools/verify-failed-start.sh`, which fails on the unfixed engine and passes on the fixed one.

Also in the commit: the two [UPGRADING.md](../../UPGRADING.md) entries (the friction line for a game on
`main`; the improvements branch for a game on the friction line), the README and ARCHITECTURE claims about
the determinism hash and the overlay, and `tests/test_determinism.cpp`'s comment.
The two entries' headings are commit ranges, not `36ef7ef`, because a commit cannot name its own hash.

## What the cloud checked, and how far that goes

On the planning branch's tree with the merge applied, GCC 13.3 on glibc 2.39, x64, Release,
`SUPERSONIC_WERROR=ON`, Mesa lavapipe (Vulkan 1.4.318) under Xvfb:

- **Build:** every target, Release, `-DSUPERSONIC_WERROR=ON`: no warning, no error.
- **All 67 ctest entries pass** (66 suites and `test_reporttext`, which found a JDK), run under `xvfb-run` with
  `SUPERSONIC_REQUIRE_DEVICE=1`. Without a display `test_device` is Skipped, which is the machine, not a pass.
- **`test_determinism` passes on the merged tree with the friction branch's pins unedited:** `kCanonical`
  9336017844395371136 and both recorded trails. So on GCC, main's changes leave the friction values where they
  were. **This is a GCC result only;** MSVC is step E2.
- **`physics_bench`: identical checksums at 1fc77be (with `tools/bench` copied in) and at the merge:**
  stacks `d4249878ec95c880`, queries `cbcced82187a528c`, chains `1742f35dae6322aa`. Main's speed-ups are bit for
  bit on top of friction, on GCC. Against a main-only build the checksums differ, as expected (stacks
  `983ab6873932e470`, queries `ea11ec86524f5add`, chains `a52c5fcc5f140423`). The queries scene ran in 3.1 ms a
  step at the merge and 8.8 ms at 1fc77be on this shared machine, one measurement each, not a benchmark.
- **`tools/check.sh docs`** (66 suites counted and documented, badge, table, named paths); **the replay round trip**
  (180 ticks, 4 checkpoints, reproduced, and a corrupted checkpoint caught at its tick); **the frame repeatability
  check** (two renders equal, a later frame differs).
- **Validation layers, in a Release tree built with `-DSUPERSONIC_ENABLE_VALIDATION=ON`:** AllPasses for 120 frames
  with `VK_LAYER_VALIDATE_SYNC=1`, plain, with `--compact-scene`, with `--vulkan-1-0` and with both: exit 0 each and
  the line `Clean exit with validation active` (which the engine prints only when the layers loaded), and
  `test_device` passes (64 checks) there.
- **The scene-set guard has a negative control:** with the flag dropped in a scratch edit of
  `screenOverlayOptions()`, `SupersonicEngine --hidden --compact-scene` stops with `VulkanRenderer: the screen
  overlay pipeline was built with the full scene set and the device chose the compact one`. The scratch edit
  was reverted and never committed.
- **The start-failure check** (`tools/verify-failed-start.sh`): the engine run from an empty directory hung (killed
  by a 90 second timeout) before `36ef7ef` and exits 1 with the shader error after it; the script fails on the unfixed
  engine and passes on the fixed one.
- **Not run: ASan, UBSan and LSan** over the bare merge (`tools/check.sh asan`). The build was stopped to save the
  machine for the next cards; the sanitizer run is made once over the integrated tree at the end of Wave 0a.

**Not checked here, and so your list:** anything under MSVC (the friction branch's code has never been
built with `/W4 /WX`), the pinned `glslc`, any real GPU, pictures on either laptop, a GPU that allows only
four storage buffers (the Khronos profiles layer is not installed in the cloud), a phone, Magic Portals'
suites that need its converted levels, and `arm64`, `Clang` and `macOS` at the new `test_determinism` value.

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| `test_determinism` on MSVC | `kCanonical` 9336017844395371136, both recorded trails unedited | the friction branch's own values; the cloud gets them on GCC |
| `physics_bench`, 1fc77be + `tools/bench` against `36ef7ef`, same machine | all three checksums identical | proves main's "bit for bit" speed-ups stay bit for bit on top of friction |
| `physics_bench`, `36ef7ef` against `1a05128` | **different** (the solver changed) | never a finding |
| AllPasses at 40 frames, `36ef7ef` against 1a05128 and against 1fc77be | byte equal to both | both bodies are still falling at frame 40 (reasoned from the scene, not run) |
| MainScene at 30 frames | `36ef7ef` equals 1a05128 | before the first contact |
| MainScene at 120 frames | `36ef7ef` equals 1fc77be, **differs** from 1a05128 | two bodies land and bounce by frame 120: this is the friction line, not the merge. Write both md5s down; do not bisect |
| `--compact-scene` and `--vulkan-1-0` captures | `36ef7ef` equals 1fc77be with the same flags | |
| Penumbra `test_pn_all` | identical verdicts and check counts at 1a05128 and at `36ef7ef` | `test_pn_render_hud` was red on the PC before any engine change: the same red is not a finding, a different count is |
| Magic Portals `test_mp` | 99 suites, 0 failures, 291,269 checks on Windows at 1fc77be and at `36ef7ef` | |
| Magic Portals routes, `test_mp_timebase` (132 of 138 loose bodies asleep at tick 420), gold routes | unchanged | the game already pins the friction line |

## The checklist

Do P0 first: they are the owner's first two jobs from
[2026-11-19-owner-decisions.md](2026-11-19-owner-decisions.md) section 7 and everything else is read
against them.

### P0.1: Write the second laptop down, and render `MainScene` on both

Record each laptop as in Rule 6. Then on each, from a Release build of `36ef7ef`:
`SupersonicEngine --hidden --fixed-step --window 1280x720 --frames 30 --scene assets/scenes/MainScene.scene --screenshot <absolute>.png`
twice, and compare the two runs on the same laptop (they must be byte equal; if not, the run is not
reproducible on that laptop and nothing else about pictures can be said). Then compare the two laptops'
PNGs and report the size of the difference as a number (differing pixels, largest channel delta). Nobody
has measured it; pictures are not assumed equal across the two GPUs, and later steps compare each laptop
only with itself.

Before any picture comparison on a laptop with more than one GPU, compare the `Selected Physical GPU:`
lines of the two logs: the choice rule changed in this merge (hardware before software, 1.2 or newer
before older, then discrete), so two builds could use different GPUs on one machine, and the comparison
then says nothing. Record both choices; if they differ, the comparison is void on that laptop and that is
not a finding.

### P0.2: One replay, recorded on one laptop and played on the other

`--record` `MainScene` on the Ryzen laptop (about 180 ticks), copy the file, and `--replay` it on the
i7-12700H laptop, then the other way round. The hashes must match tick for tick. AMD against Intel is a
better test of the determinism claim than one machine is. Use `tools/verify-replay.ps1` for the
single-machine round trip with its corrupted-checkpoint step (L2 of the earlier handoff).

### E1: Build and every suite (L1)

`-DSUPERSONIC_WERROR=ON`, **Debug and Release**, with the generator the installed Visual Studio offers.
Expect: zero warnings, 67 ctest entries pass (66 suites and `test_reporttext`, which needs a JDK). Anything
`/W4 /WX` reports in the merged friction code is a real finding: fix it in that code only if it is a
warning in test or merge code and say so, and stop at anything in `src/` that is not the merge's own.
Launch each executable once.

### E2: Determinism on MSVC

`ctest -R test_determinism` in both configurations. Expect it to pass with `kCanonical` 9336017844395371136.
If it does not, **do not re-pin**: report the value MSVC produces. Then record the value measured, per
compiler and machine, for the owner to write into README.md, ARCHITECTURE.md and the comment above
`kCanonical`, which now say "measured on GCC 13.3 on glibc 2.39 only".

### E3: The device suite and validation, on both GPUs (L3)

In the **Debug** tree, where the validation layers are requested by default, and **after** a run with
`VK_LOADER_DEBUG=layer` shows `VK_LAYER_KHRONOS_validation` loaded: `test_device` with
`SUPERSONIC_REQUIRE_DEVICE=1`. Expect it passes (it asserts zero validation errors, which is only
meaningful with the layers loaded). Then three launches of the engine, each
`SupersonicEngine --hidden --frames 120 --scene assets/scenes/AllPasses.scene` with
`VK_LAYER_VALIDATE_SYNC=1`: plain, with `--vulkan-1-0`, and with `--compact-scene` (the last draws no lit
surface and no sky, by design). Expect exit 0 and zero validation errors each. Run on both laptops.

### E4: Replay round trip (L2)

`tools/verify-replay.ps1 -Config Release` (or `powershell.exe -NoProfile -File`): it records, replays, then
corrupts one checkpoint and requires the replay to fail at that tick. Expect all three steps.

### E5: The shader byte check

`bash tools/check.sh shaders` (Git Bash), with the pinned compiler: Vulkan SDK 1.4.357.0. Expect
`frag.spv` recompiled from the `#ifdef`-edited `shader.frag` equals the committed blob, and
`frag_compact.spv` reproduces with `-DSCENE_SPRITES_COMPACT`. This is the only check that needs the pinned
`glslc`; if a blob differs, say which and by how many bytes, and rebuild it only if the owner has said so.
If the second laptop has another compiler version, say so: that is the "not checked" case.

### E6: `physics_bench` equality (L9)

Build `physics_bench` (Release, `-DSUPERSONIC_BUILD_BENCHMARKS=ON`) at `36ef7ef`, and at 1fc77be with
`tools/bench` copied in and the benchmark block of `CMakeLists.txt` appended, as L9 of the earlier handoff
did. Expect the three checksums (stacks, queries, chains) identical between 1fc77be and `36ef7ef` on the same
machine and compiler. They are expected to differ from `1a05128`'s (stacks `983ab6873932e470`, queries
`dcd33f0aa4af802c`, chains `a52c5fcc5f140423` on the Radeon laptop with MSVC): that is the physics change.
Never compare checksums across machines.

### E7: Pictures, each laptop against itself (L4)

`--hidden --fixed-step --window 1280x720`, each capture twice, absolute paths, after the GPU-choice lines
agree (P0.1): AllPasses at 40 frames, MainScene at 30 and at 120, and the `--compact-scene` and
`--vulkan-1-0` captures. Expectations are in the table above. Write the two MainScene@120 md5s into the
Outcome so no later item rediscovers that they differ.

### E8: Both games, at their pin first, then at `36ef7ef` (L5)

Per game, on a scratch branch, nothing pushed, one build directory per pin:

- **Penumbra** (pin 1a05128): build, run `build/tests/test_pn_all.exe` once and record every verdict and
  check count; then move `engine/` to `36ef7ef`, rebuild, run once more, and diff verdict for verdict.
  Then `Penumbra.exe --start level1 --window 1280x720 --fixed-step --frames 300 --screenshot <absolute>`,
  the menu, and `pvp_lv2`, at the pin and at `36ef7ef`: bytes equal. **The window overlay**, which its mobile
  builds use and a desktop run reaches with `--hud-res window`: at `36ef7ef` on both laptops run
  `--hud-res window`, then `--hud-res window --compact-scene`, then `--hud-res window --vulkan-1-0`, each
  `--hidden --frames 120`, and require exit 0, no validation errors with the layers proven loaded, and the
  log line `Screen overlay: can be drawn on the window` (otherwise the run proved nothing: a swapchain that
  is not 8-bit UNORM logs a refusal and draws into the picture).
- **Magic Portals** (pin 1fc77be): `tools/parity/port_build.bat`, `test_mp` once (expect 99 suites,
  291,269 checks on Windows), then the Python suites in `tools/ci` and `tools/package`
  (`test_vulkan_wiring.py` and `test_notice.py` read the engine tree and so run at the new pin); then
  `36ef7ef` and the same again. The canary suites that fail with a number: `test_mp_routes` (128 plays, win
  ticks, six gold routes), `test_mp_timebase`, `test_mp_contact_order`, `test_mp_wake`, `test_mp_hinge`,
  `test_mp_movers`, `test_mp_demolish`, `test_mp_geometry`, `test_mp_levels`. Pictures: the 128-level f420
  sweep byte-compared at 1fc77be against `36ef7ef` on the same laptop (regenerate "before" per laptop), and
  `MagicPortals.exe --compact-scene --vulkan-1-0` at both.
- **Dynamic resolution** cannot be captured (the engine builds no controller for a run with `--frames`,
  `--fixed-step`, a screenshot, `--record` or `--replay`). Run one free-running smoke per laptop at 1fc77be
  and at `36ef7ef`: Magic Portals with `--profile mobile` (or `--dynamic-res on`), no `--frames`, closing the
  window after about 60 seconds. Expect the controller's start-up lines, no crash, no validation errors,
  and the settled scale logged at both. The scale depends on the GPU and is not compared byte for byte. A
  phone run is the only real proof of the phone profile and is left to the owner.

Any difference elsewhere is a finding: no golden, baseline or route is updated.

### E9: The record

Write the numbers the next items start from into the Outcome: the merge hash; the `test_determinism` value
per compiler and machine; test and check counts; `physics_bench` checksums at `36ef7ef` per machine (a
baseline for the speed suite, per machine, never across machines); the AllPasses and MainScene md5s per
laptop; the GPU choice lines; evidence that the layers were loaded for every "no validation errors" claim;
both games' verdict counts at both pins; and the commands you ran, verbatim.

## Owner decisions this document does not make

- Whether to push `36ef7ef` to `main`, tag `1a05128` and `1fc77be`, and move each game's pin: step E0-pins of
  the plan, started by the owner after reading the Outcome.
- Whether a phone run must precede Magic Portals' next release (its dynamic resolution and compact overlay
  are not coverable by either laptop).
- Whether the engine's 66 suites, which are separate executables, should get a one-exe runner if Smart App
  Control refuses them (Magic Portals built one after 41 refusals from one merge).

## How to report

Append to Outcome below, on `local-verification-e0`: surprises first, then each step with its numbers,
then the commands you ran. Say "not run" with the reason for anything you did not do, and name which
checks the machine, rather than the code, prevented.

## Outcome

*(empty until the local agent runs)*

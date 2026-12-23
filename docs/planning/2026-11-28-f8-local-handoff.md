# Local verification handoff: the GPU-pass test harness (F8), 28 November 2026

**Read this first if you are the agent asked to verify F8 on the owner's laptops.**
It says what F8 is, what the cloud session has and has not checked, and what to run, in order, with the
result each step should give *written down before it runs*. It is the third document of this kind, after
[2026-11-11-local-verification-handoff.md](2026-11-11-local-verification-handoff.md) and
[2026-11-28-e0-local-handoff.md](2026-11-28-e0-local-handoff.md), and it points back to them for what they
already say (the rules, the machine record, the Smart App Control and `pwsh` surprises, absolute screenshot
paths) instead of repeating it. Read the Rules of the E0 handoff and the three Outcome sections of the first once.

The work is the "Laptops" and "One laptop" legs of the verification of card
[F8](2026-11-27-plan/cards/F8.md) in the [detailed plan](2026-11-27-detailed-plan.md), and the tracker row
for F8 stays "in review" until this document's Outcome is in. The branch is `lane/b` (cut from the planning
branch `claude/beautiful-cray-qs85oy` at `79e780f`, the E0 handoff commit). The code to verify is **`20f77d9`**:
the three F8 commits (`45d08f3` step 0b, `ea99421` the harness and `test_gpupass`, `0bc54da` the reset of the
runtime-only light state) and the three commits of the fix pass after a three-reviewer review (`77c0e35`, the
harness's own defects; `073c9e8`, the control for synchronization validation; `20f77d9`, a case dropped because
it made the sanitizer run worse). The commit after `20f77d9` changes documents only. Wherever this document says
`20f77d9` it means that code; if the branch has moved on, check out `20f77d9` itself. Nothing has been pushed to `main`, no tag exists, no game has moved its pin.

F8 sits on E0's merge. Where an E0 step of the other handoff (E1 to E3, E8) has not run yet, run it first:
a failure here that is also a failure there is E0's, and the way to tell is to have both.

Like the other records in this directory it is a dated snapshot: do not edit the sections above
[Outcome](#outcome) to match what you find. Append to Outcome, on a new branch, `local-verification-f8`,
and not to `main`.

## Rules

1. **A failing check is a finding, not an obstacle.** Do not weaken a test, widen a tolerance, delete an
   assertion, mark something Skipped or re-record anything. `test_gpupass` holds a picture against an oracle
   (an analytic depth, the CPU twin of a shader, a blend worked out by hand) within 1/255 or 2/255 and a
   failure prints the pixel, the value it read, the value the oracle gave and the tolerance. **A failure on one
   GPU is the thing the card exists to find**: a rounding difference of a count or two in a lit sprite, or a
   real bug that lavapipe's arithmetic hides. Report the numbers; do not loosen the tolerance and do not
   record the laptop's value anywhere.
2. **The expectation for every step is written down before it runs.** A result that differs from it is
   reported, not explained away.
3. **Commits are the owner's:** author and committer `IvanCvetanovic <icvetanovic99@gmail.com>`, no
   `Co-Authored-By` or session trailers (the F8 commits on `lane/b` do carry them; see
   [Owner decisions](#owner-decisions-this-document-does-not-make)). Do not push to `main`, do not tag, do not
   bump a game's engine pin, do not edit a game's `CLAUDE.md` or `DEVLOG.md`.
4. **Run each executable once** where Smart App Control may refuse it (E0 handoff, Rule 4). `Not Run` is the
   machine: report it as that, with the exit code.
5. **Record the machine** as in Rule 6 of the E0 handoff, for each laptop, and add the validation layer
   version (`vulkaninfo --summary`, the `VK_LAYER_KHRONOS_validation` line of the loader's log): several
   expectations below are about what that layer prints.

## What F8 is

The first tests in the repository that look at **pixels the engine's own passes produced**, and the plumbing
the next cards of its group lean on.

- `tests/GpuHarness.hpp` (tier A): readers for RGBA8, R8, D32 and RGBA16F images, a one-shot command helper,
  `DiffImages`, `CountIf`, `RegionMean`, and one deliberate synchronization hazard.
- `tests/FrameHarness.hpp` (tier B): the real swapchain, renderer and offscreen target, built on the fixture's
  hidden window, rendering a registry and reading back the composited picture and the HDR scene image.
- `test_gpupass`, a device-labelled suite: a depth-only pass against the analytic depth within 1e-5; an
  emissive 3.0 surface reaching the RGBA16F scene target at one and at four samples; the picture the right way up;
  the screen overlay's display-space blend within 1/255; the 2D light shader against `Light2D::Contribution` and
  `SpecularContribution` at nine points within 2/255; shadow strips against `Light2D::ShadowKeep`;
  `ScreenCapture::ReadRgba` against `WritePng`; an R8 clear round trip; the diff helper seeing what it must.
- Seven small additive engine additions (`ScreenCapture::ReadRgba`; `VulkanOffscreen::SetSceneReadable`,
  `GetSceneImage`, `GetSceneImageUsage`, `SceneReadable`; `VulkanImage::GetUsage`; a `pipelineCachePath`
  parameter of the `VulkanRenderer` constructor), and **one fix found by the suite**: the screen overlay's
  render pass read the composite's output with no dependency naming it, which synchronization validation
  reported on every frame that drew an overlay quad (`BloomPass.cpp`; 2 reports before, 0 after, on lavapipe).
- Step 0b, `tools/check.sh validation`: a second Release tree with the validation layers compiled in, the device
  suites run in it four ways, a rendered scene three ways, the layers *proven* loaded, and controls that must
  fail. The step is written for Linux and macOS (see F7).
- UPGRADING entries: `GPU-pass tests: ...` and `A validation-ON check step, ...`, both Compile/Build, additive.
  No picture, hash, file format or shader blob moves, and **no `.spv` changed** (`git status -- assets/shaders`
  was empty after every build).

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe 25.2.8 (Vulkan 1.4.318, an
LLVM 20.1.2 software device) under Xvfb, validation layer 1.3.275, with 2 jobs on a shared 4-CPU box:

- **Build:** every target, `-Wall -Wextra -Werror`: no warning, no error. **All 68 ctest entries pass**
  (67 suites and `test_reporttext`, which found a JDK) under `xvfb-run -a` with `SUPERSONIC_REQUIRE_DEVICE=1`.
- **Check counts per setting** (validation-ON tree, `SUPERSONIC_REQUIRE_VALIDATION=1`, each printing
  `validation: active, 0 error(s) reported`):

  | Setting | `test_device` | `test_gpupass` |
  |---|---|---|
  | default (instance 1.2, full scene set) | 69 checks, 0 failures | 388 checks, 0 failures |
  | `SUPERSONIC_TEST_VULKAN_1_0=1` | 69, 0 | 388, 0 |
  | `SUPERSONIC_TEST_COMPACT_SCENE=1` | 69, 0 | 386, 0 (no lit surface in the compact set: two checks fewer) |
  | `VK_LAYER_VALIDATE_SYNC=1` | 69, 0 | 388, 0 |

  Only these two suites read those switches; the other 66 ran once, in the default setting.
- **`tools/check.sh validation` exits 0** at `20f77d9`, with all four of its controls holding: the same
  `test_device` in a tree without the layers fails saying `validation layers did not load`;
  `verify-frames.sh --require-validation` against that tree's engine fails saying `Its validation layers were not
  loaded`; a deliberate hazard with `VK_LAYER_VALIDATE_SYNC=1` is reported by the layer
  (`SYNC-HAZARD-WRITE-AFTER-WRITE ... vkCmdFillBuffer`, one error); the same run without the switch reports 0 and
  fails saying `synchronization validation did not report`. Mutation-checked: with the switch misnamed, or the
  negative leg left switched on, the step says `CONTROL BROKEN`.
- **Failing first, then passing** (the fix pass): `test_gpupass` had 9 failing checks before the harness fix
  (7 for a NaN the diff could not see, 1 for a pipeline-cache file the harness left in the temp directory, 1 for
  an `EnvironmentSettings` entry that `ResetScene` did not clear) and 0 after; removing any one of the
  `ResetScene` erase lines, or declaring the cache-file owner after the renderer, fails the suite again. A harness
  whose construction failed (no shaders in the working directory) also left its cache file before the fix and none
  after; that was checked once by hand and is not a standing case, because an engine constructor that throws leaks
  the Vulkan objects it had made, which the sanitizer run would report.
- **`tools/check.sh docs`** passes (67 suites counted and documented).
- **ASan and UBSan** over the two device suites, rebuilt and re-run after the fix pass: no memory error and no
  `runtime error`; the only report is the 112 bytes in 2 allocations of the section "Known, not caused by F8".

**Not checked here, and so your list:** anything under MSVC (`/W4 /WX` has never seen the new headers or the
suite), any real GPU, the layer versions the laptops ship (the cloud has one), 4x MSAA on a GPU that does not
offer exactly the sample counts lavapipe does (1x and 4x), the compact scene set on a GPU that is really short of
storage buffers (the cloud *asks* for it with a switch), the Windows temp directory, and Magic Portals'
`test_mp_layer` link against this commit.

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| MSVC `/W4 /WX` build of `test_gpupass`, `test_device` and the two headers, Debug and Release | zero warnings | GCC `-Wall -Wextra -Werror` is clean; MSVC has not seen them |
| `test_gpupass` on each GPU, default settings | exit 0, `388 checks, 0 failures` | the checks hold arithmetic oracles within 1 or 2 counts; a count other than 388 is reported with the device's sample counts |
| `test_gpupass` with the Vulkan 1.0 switch | exit 0, 388 checks, first line says `instance Vulkan 1.0 (asked: 1.0)` | the instance is made as `--vulkan-1-0` makes it |
| `test_gpupass` with the compact-scene switch | exit 0, 386 checks, first line says `compact scene set (asked)` | no lit surface in the compact set |
| `test_device` in all three settings | exit 0, `69 checks, 0 failures` | |
| Temp files `supersonic-frameharness-*` after `test_gpupass` | none new | the harness removes its pipeline-cache file after its renderer is gone |
| Debug tree, layers loaded, `SUPERSONIC_REQUIRE_VALIDATION=1`, both device suites | pass, each prints `validation: active, 0 error(s) reported` | |
| The same without the layer installed | **fail** saying `Validation was NOT checked` | that is the gate working, not a finding about F8 |
| `VK_LAYER_VALIDATE_SYNC=1`, both device suites | pass, 0 errors | the overlay pass names its dependency now; before it, 2 `SYNC-HAZARD-READ-AFTER-WRITE` on lavapipe |
| `SUPERSONIC_TEST_SYNC_HAZARD=1` with `VK_LAYER_VALIDATE_SYNC=1` | `test_device` exits 0; log holds a `SYNC-HAZARD-WRITE-AFTER-WRITE` at `vkCmdFillBuffer`; `synchronization hazard control: N validation error(s) reported ...` with N at least 1 (1 on layer 1.3.275) | the layer's own switch took effect |
| The same without `VK_LAYER_VALIDATE_SYNC` | `test_device` exits 1; `0 validation error(s) reported`; `synchronization validation did not report` | proves the report came from the switch |
| `AllPasses` 120 frames, hidden, validation-ON or Debug exe, with `VK_LAYER_VALIDATE_SYNC=1`, plain and `--compact-scene` | exit 0 and `[Engine] Clean exit with validation active.` | |
| Magic Portals `test_mp_layer` at this engine commit | links; `stbi_write_png` and `stbi_write_png_to_func` defined in `ScreenCapture.cpp`'s object file; same verdict and check count as at E0's `36ef7ef` | nothing it uses changed; the stb define stayed in `ScreenCapture.cpp` |

## The checklist

Absolute paths for anything written to disk. PowerShell shown; the E0 handoff has the fallbacks when a
generator, `pwsh` or `bash` differs on the PC.

### F0: the machines

Record each laptop as in Rule 5. Run F1 to F6 on **both**; F8 on one.

### F1: build with MSVC (one laptop)

```powershell
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Release --parallel
cmake --build build --config Debug --parallel
$env:SUPERSONIC_REQUIRE_DEVICE = "1"
ctest --test-dir build -C Release --output-on-failure
```

**Expect:** zero warnings; 68 ctest entries pass (67 suites and `test_reporttext`, which needs a JDK), `test_device`
and `test_gpupass` among them as Passed and not Skipped. A warning in `tests/` is fixed in that test code only
and reported; a warning in `src/renderer/` is reported and nothing else is touched. Likely places, since they are
the new code: integer conversions around `std::lround` and `std::abs` in `tests/test_gpupass.cpp`, the
`std::filesystem` calls in `tests/FrameHarness.hpp`, and `_dupenv_s` in `tests/DeviceFixture.hpp`.

### F2: `test_gpupass`, on each GPU

```powershell
$env:SUPERSONIC_REQUIRE_DEVICE = "1"
(Get-ChildItem $env:TEMP -Filter 'supersonic-frameharness-*').Count          # before
ctest --test-dir build -C Release -R test_gpupass -V
(Get-ChildItem $env:TEMP -Filter 'supersonic-frameharness-*').Count          # after
```

**Expect:** exit 0 and `test_gpupass: 388 checks, 0 failures`; the first line names the instance and the scene
set; the last lines say `validation: not active (this check is vacuous)` in a Release tree built without the
layers; the two counts are equal. On a laptop with more than one GPU, read the `Selected Physical GPU:` line and
record which one ran. A failing check names the pixel, the value read and the oracle's value: report all three
and which test it is (the Light2D and shadow cases are the ones whose rounding differs between GPUs; the overlay
and HDR cases are the ones whose tolerance is 1/255 or a range). `test_gpupass` keeps no PNG;
if you want one to look at, run the failing case's scene with `SupersonicEngine --screenshot <absolute path>`.

### F3: the layers loaded, and a clean run (Debug tree)

```powershell
$env:VK_LOADER_DEBUG = "layer"
ctest --test-dir build -C Debug -R '^test_device$' -V 2>&1 | Select-String "VK_LAYER_KHRONOS_validation" | Select-Object -First 3
Remove-Item Env:VK_LOADER_DEBUG
$env:SUPERSONIC_REQUIRE_DEVICE = "1"; $env:SUPERSONIC_REQUIRE_VALIDATION = "1"
ctest --test-dir build -C Debug -L device -V
```

**Expect:** the loader names the layer; both suites pass and each prints `validation: active, 0 error(s)
reported`. If the Vulkan SDK is not installed the suites fail with `Validation was NOT checked`: install it and
rerun; that is the gate, not a finding. (A Release tree leaves the layers to AUTO, which is Debug only: use the
Debug tree, or configure a Release tree with `-DSUPERSONIC_ENABLE_VALIDATION=ON`.)

### F4: the two switches that change what the fixture builds

```powershell
foreach ($setting in "SUPERSONIC_TEST_VULKAN_1_0", "SUPERSONIC_TEST_COMPACT_SCENE") {
    Set-Item "Env:$setting" "1"
    ctest --test-dir build -C Debug -L device -V
    Remove-Item "Env:$setting"
}
```

**Expect:** both suites pass in both settings; the first line of each says `instance Vulkan 1.0 (asked: 1.0)`
or `compact scene set (asked)`; `test_gpupass` counts 388 and 386 respectively, `test_device` 69. If a laptop's
GPU cannot take the compact set, the suite *fails* naming `SUPERSONIC_TEST_COMPACT_SCENE ... did not choose the
compact scene set`: report the GPU and its storage-buffer limit. It is not skipped on purpose.

### F5: synchronization validation, and its control

```powershell
$env:VK_LAYER_VALIDATE_SYNC = "1"
ctest --test-dir build -C Debug -L device -V                                  # (a)
$env:SUPERSONIC_TEST_SYNC_HAZARD = "1"
ctest --test-dir build -C Debug -R '^test_device$' -V; "exit=$LASTEXITCODE"   # (b)
Remove-Item Env:VK_LAYER_VALIDATE_SYNC
ctest --test-dir build -C Debug -R '^test_device$' -V; "exit=$LASTEXITCODE"   # (c)
Remove-Item Env:SUPERSONIC_TEST_SYNC_HAZARD
```

**Expect:** (a) both suites pass with `0 error(s) reported`; **a `SYNC-HAZARD-READ-AFTER-WRITE` at
`vkCmdBeginRenderPass` in the screen overlay's pass is a finding** (it is what the fix removed); any other hazard
the layer names is a finding too, with the message verbatim. (b) the test passes (exit 0), its log holds a `SYNC-HAZARD-WRITE-AFTER-WRITE` message
naming `vkCmdFillBuffer`, and `synchronization hazard control: 1 validation error(s) reported for one deliberate
hazard` (a different layer version may count differently; at least 1 is the expectation, record the number).
(c) the test fails (exit non-zero), `0 validation error(s) reported`, and the line `synchronization validation did not report a deliberate
write-after-write hazard`. If (b) reports nothing on a laptop, that layer version does not honour
`VK_LAYER_VALIDATE_SYNC` and every "sync clean" claim made with it is void on that machine: say which version,
and do not remove the control.

### F6: a rendered scene under the layers

```powershell
$env:VK_LAYER_VALIDATE_SYNC = "1"
.\build\Debug\SupersonicEngine.exe --hidden --fixed-step --frames 120 --scene assets/scenes/AllPasses.scene
.\build\Debug\SupersonicEngine.exe --hidden --fixed-step --frames 120 --compact-scene --scene assets/scenes/AllPasses.scene
Remove-Item Env:VK_LAYER_VALIDATE_SYNC
```

**Expect:** exit 0 each, and the log line `[Engine] Clean exit with validation active.` in each (the engine prints
it only when the layers loaded: no line means nothing was looking, whatever the exit code). The compact run draws
no lit surface and no sky, by design. This overlaps E3 of the E0 handoff; run it once and report it in both.

### F7: `tools/check.sh validation`, the step itself

The step is bash and was written for Linux and macOS: it uses `xvfb-run` where there is no display and calls
`ctest -L device` with no `-C`, which a Visual Studio tree needs. **Do not expect it to run on the Windows
laptops**; F3 to F6 are its equivalents there, one for one. If either laptop has a Linux or macOS partition,
`JOBS=2 bash tools/check.sh validation` is the one command, and **expect exit 0** and the closing line
`validation: the layers loaded in every run above, synchronization validation reported a deliberate hazard, and
the controls failed as they must.` Whether the step should also run on Windows is the owner's question.

### F8: Magic Portals still links (one laptop; after E8 of the E0 handoff)

Magic Portals calls `stbi_write_png` and `stbi_write_png_to_func` and takes their only definition from the
engine's `STB_IMAGE_WRITE_IMPLEMENTATION` in `src/renderer/ScreenCapture.cpp`, which F8 edits. On a scratch
branch of the game, nothing pushed: `tools/parity/port_build.bat` with `engine/` at `20f77d9`; then

```powershell
dumpbin /symbols <build dir>\...\ScreenCapture.cpp.obj | findstr stbi_write_png
```

and run `test_mp_layer` once.

**Expect:** the game and `test_mp_layer` link; both `stbi_write_png` and `stbi_write_png_to_func` appear as
`External` with a section number (defined), not `UNDEF`; `test_mp_layer` gives the same verdict and check count as
at E0's `36ef7ef` (nothing it uses changed; neither game's code mentions the new functions). A link error naming
`stbi_write_png` is the finding this step exists for.

### F9: the record

Write down: the machines (Rule 5); every count above per laptop; the validation layer version per laptop; the
GPU each run selected; the `SYNC-HAZARD` count of F5 (b); the temp-file counts of F2; the commands you ran,
verbatim, and which of them the machine rather than the code prevented.

## Known, not caused by F8

**LeakSanitizer reports 112 bytes in 2 indirect allocations in `test_device` and in `test_gpupass`, and `tools/check.sh
asan` fails its leak check on both on this cloud box.** Each is a 56-byte `calloc` made on a thread the software
Vulkan device started (the stack ends in `asan_thread_start` through frames in libraries with no symbols, none in
this engine's code), and an earlier lane found the same two allocations in the unmodified base commit's `test_device`
against the same tree, so F8's code neither adds nor removes them; the cloud pass that wrote this re-observed exactly them
(112 bytes, 2 allocations) in the sanitizer tree's `test_device` and `test_gpupass`, rebuilt after the fix pass, and
no `runtime error` line from UBSan in either. The attribution to lavapipe's blit during mip generation is the earlier lane's, not re-derived here.
They are not suppressed, on purpose: a suppression file would hide a real leak in the same place the day one
appears, and the leak is in the driver. They do not appear on a machine whose Vulkan driver is a GPU's, so nothing
is asked of the laptops here; if a laptop's sanitizer run (none is asked for) reports the same size, that is
information about Mesa, not about F8.

(Added 23 December 2026: the two blocks are not leaks. The Vulkan loader unloads its drivers at `vkDestroyInstance`, so what only a driver's global pointed at read as
unreachable. `tools/check.sh asan` now sets `VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1`, with no suppression file, and the report is gone.)

## Owner decisions this document does not make

- **The `Co-Authored-By` and `Claude-Session` trailers.** Every F8 commit on `lane/b` carries them, because the
  harness adds them; the detailed plan's "Branches and commits" says the owner's commits carry no AI trailer and
  that the owner's written rule wins, to be confirmed at the go. Strip them or keep them before the branch merges.
- Whether `tools/check.sh validation` should get a Windows form (F7).
- Whether the validation step belongs in the pre-push hook (the card says no: it needs a second tree).
- Whether a failure of a `test_gpupass` tolerance on one laptop should become a per-device tolerance or a bug
  (it is never widened here; see Rule 1).

## How to report

Append to Outcome below, on `local-verification-f8`: surprises first, then each step with its numbers, then the
commands you ran. Say "not run" with the reason for anything you did not do, and name which checks the machine,
rather than the code, prevented. Say which of the expectations in the table above held and which did not.

## Outcome

*(empty until the local agent runs)*

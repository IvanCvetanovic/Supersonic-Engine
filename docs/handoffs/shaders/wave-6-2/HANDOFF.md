# Shader handoff: wave 6-2, 26 December 2026, cut again 29 December 2026

Status: pending
Branch: shaders/wave-6-2-r2
Base: the development branch with wave 6-1 landed (step 1 records this machine's commit; the cloud's was 6adfb18)
Head: the commit that contains this file
Stale-jobs: bloom_composite_fx.spv fxaa.spv surface_lava.spv surface_hologram.spv surface_shield.spv
May-change: bloom_composite_fx.spv fxaa.spv surface_lava.spv surface_hologram.spv surface_shield.spv
Must-not-change: vert.spv frag.spv frag_compact.spv world_shape_vert.spv world_shape_frag.spv grid_vert.spv grid_frag.spv sky_vert.spv sky_frag.spv shadow_vert.spv shadow_frag.spv shadow_cutout_frag.spv fullscreen_vert.spv bloom_bright.spv bloom_blur.spv bloom_composite.spv screen_overlay_vert.spv screen_overlay_frag.spv

## What this is

Wave 6 shader batch W6-2, one batch and one sitting for: the three sample surface shaders of HK9, the finishing composite of
S21 B1 (tone-map operators, exact sRGB, vignette, grain, aberration, dithering), the colour grade of HK6 stage A, the
colour-vision filter of HU10, and FXAA (S21 B2). It is also the batch [the S21 card](../../planning/2026-11-27-plan/cards/S21.md)
calls its own (B3): the two were merged so that there is one sitting. The cloud wrote the GLSL, C++, tests, fixtures and
UPGRADING entries. It wrote no `.spv`: blobs are made on the owner's PC by the pinned compiler
(`assets/shaders/compiler.pin`).

The work travels as six patches in [wave-6-2/](wave-6-2/) and step 1 makes the branch from them. They are kept in a
subfolder because `tools/shaders.sh status --strict`, which wave 6-1 runs, fails on any pending handoff in
`docs/handoffs/shaders/` itself. Step 1 moves this file up, where the shader tool reads it.

**It applies only after [wave 6-1](2026-12-25-wave-6-1.md) has landed**, which it has (29 December 2026, `75b87f4`, on the
development branch). The patches were made on `6adfb18`: `75b87f4` plus commits that change comments and documents only. If
the development branch has since changed a line a patch touches, step 1 stops and the cloud makes the patches again.

| Patch | What it does |
|---|---|
| 0001 | `surface_interface.glsl` moves to `assets/shaders/` |
| 0002 | Three sample surface shaders: lava, hologram, shield |
| 0003 | The finishing composite, `bloom_composite_fx.frag` |
| 0004 | The colour grade in it |
| 0005 | The colour-vision filter in it |
| 0006 | FXAA, `fxaa.frag` |

0006 (FXAA) is the one that could be dropped, but not by editing this handoff: step 1's `git am` line takes every patch in
the folder, and without it the three lists, the job count, step 1's `fxaa.frag` hash and the counts of the later steps all
change. To drop FXAA, stop before step 1 and ask the cloud for a five-patch handoff. The others cannot be dropped: 0004 and
0005 edit what 0003 adds.

## What changed since the first run, and why

The first run (29 December 2026, below) built the blobs and stopped at step 7 on one check of `test_gpupass`. The check was
wrong: it quantised to 5/6/5 the picture FXAA stores without `Rgb565`, which is already rounded to eight bits, so it rounded
twice, while `fxaa.frag` quantises the filtered sample once. A GPU that filters finer than eight bits (the Radeons under
RADV) parts from it where the sample is within half a byte of a 5/6/5 boundary. The check now runs `fxaa.spv` once more into
a 32-bit float target and requires the `Rgb565` picture to be the quantise of that value.

The patches also take what the first run saw by reading:

- 0002: the header of `surface_lava.frag` says the pattern loops only when its product is an **even** whole number.
- 0003: a vignette, grain or aberration that is not a finite number asks for nothing, a softness that is not finite is the
  default 0.5 and the aberration and the softness are held to 65536, so no such number reaches the shader; a scene save
  writes such a number as its default (it wrote the largest float, which draws at full strength read back); the grain's
  pause is stated as it is; a test reads the `ToneMap` words back from a saved scene.
- 0004: a grade number that is not finite is saved as the identity's, which is how it is drawn.
- 0005: a test runs the post settings with each colour-vision mode, as the app's call makes them.
- 0006: the FXAA edge search is held against a CPU twin of `fxaa.frag` (`CompositeMath::Fxaa`) and, with no twin, against
  the area a line leaves in each column; the faint edge in the dark is now one that only the floor threshold keeps (with
  the floor at zero the old one passed).

No shader's code changed; one comment in `surface_lava.frag` did, so its source hash below is new. Branch `shaders/wave-6-2`
on origin holds the first run's commits and its Outcome: **leave it as it is, and never force-push over it**. This handoff's
branch has a new name.

**What lavapipe can and cannot show.** Lavapipe did not catch the wrong check: it appears to hold a filtered sample to eight
bits (inferred from a host model of the shader, not measured), and then both forms of the check agree. The new check is shown
on lavapipe to fail for a composite that quantises before FXAA, a shader that does not quantise, one that quantises to 5/5/5
and one that quantises before it blends. A shader that rounds to eight bits and then to 5/6/5 passes there, in both suites.
That the check passes on a Radeon rests on the reasoning above and that host model: it has not run on one. The same holds
for the twin: its tolerance allows for the device's filter weights (`subTexelPrecisionBits`), and how far a Radeon sits from
it is not measured until step 7's `grep` prints it. The twin and the pictures hold the walk's end threshold, the luma weights
and the two contrast thresholds only coarsely: changed somewhat (0.25 to 0.2, 601 to 709, one eighth to a quarter, 0.0312 to
0.06), each passes `test_gpupass`, and only the pinned lines of `test_screenoverlay` fail.

## The batch

| Item | UPGRADING entry (in the patch) | Jobs it makes stale | Patch |
|---|---|---|---|
| HK9 | The surface shader include moved to `assets/shaders` | none | 0001 |
| HK9 | Three sample surface shaders | surface_lava.spv surface_hologram.spv surface_shield.spv | 0002 |
| S21 B1 | A finishing composite: tone-map operators, exact sRGB, vignette, grain, aberration, dithering | bloom_composite_fx.spv | 0003 |
| HK6 stage A | A parametric colour grade: lift, gamma, gain, saturation | bloom_composite_fx.spv | 0004 |
| HU10 | The colour-vision setting daltonises the 3D picture | bloom_composite_fx.spv | 0005 |
| S21 B2 | FXAA on a single-sampled scene target | fxaa.spv | 0006 |

**Between step 1 and step 4 neither the engine nor the device suites start, and that is expected.** `BloomPass` builds every
pipeline in its constructor, so without `bloom_composite_fx.spv` the engine stops with
`BloomPass could not open shader: assets/shaders/bloom_composite_fx.spv`. Run once in that state (five blobs missing, the
lock at 18 rows), `ctest` failed three entries and no other: `test_device` (aborts), `test_gpupass` (stops after 87
checks) and `test_shaderlock` (no committed blob for five jobs, and a lock that does not match the table).

## What the cloud checked, and with what

Linux, GCC 13.3, Release, `SUPERSONIC_WERROR=ON`, lavapipe under Xvfb, on 29 December 2026, with **scratch blobs** made by
`tools/glslc_shim.py` over libshaderc 2023.8: not the pinned compiler, so every result with them is **provisional**.

In a fresh clone of the development branch with these patches, with a stand-in that answers as the pin:

- Steps 0a to 4 (without the fetch and the pull) gave each line and hash below. Step 1 also applies with no conflict, with
  the same four hashes, in a `core.autocrlf=true` clone.
- Between step 1 and step 4, `ctest` failed the three entries named above and no other.
- Steps 5 and 6 cannot be done there as written: the 18 committed blobs are the pinned compiler's, and libshaderc 2023.8
  makes other bytes for 15 of them. With all 23 built by the stand-in in that throwaway clone, `lock` wrote 23 rows,
  `status --strict` was clean, and `test_shaderlock` and `tools/check.sh docs` passed.
- Step 7, with the 18 committed blobs and the five scratch ones: every target built with no warning. `ctest`: 155 entries,
  1 failed (`test_shaderlock`, for the five rows the lock does not have yet), 1 Skipped by its own line (`test_hotreload`).
  `test_device` 540 checks, `test_gpupass` 1603, `test_screenoverlay` 539, `test_serialize` 1781. In a validation build,
  plain and with synchronization validation: `test_device` 539 and `test_gpupass` 1604 checks, no failure and no message.
  All 20 pictures match the lavapipe baseline, with and without the layers. The `diff` against the build before the patches
  (that of `75b87f4`, which differs in comments only): 19 identical, `finishing` different.
- The commits of patches 0003, 0004 and 0005 each build `test_screenoverlay`, `test_serialize` and `test_gpupass` with no
  warning, and the first two suites pass.
- Mutants: the FXAA walk removed, its 5/6/5 quantise removed or a contrast threshold at zero fails `test_gpupass`; each of
  the four rules for numbers that are not finite, the softness bound, and the writer's guard on the finishing numbers and on
  each of the grade's four, removed alone, fails `test_screenoverlay`. With scratch blobs, `surface_lava.spv` is byte for
  byte the same before and after its changed comment.
- Clang 18.1.3 accepts each `.cpp` file the patches change (`-fsyntax-only -Werror`; no Clang build or run).

The pictures of `surface_lava` and `finishing` were recorded with scratch blobs: **they are provisional** and no evidence
about the pinned compiler until the check under Afterwards passes.

Not repeated this time: the Vulkan 1.0 instance and the compact scene set under the layers, the planted hazard,
`tools/check.sh mingw` and steps 8 to 10 (the cut on `732aab1` ran them). The first cut also built with Clang 18.1.3.

## What the cloud could not do

The blobs. MSVC. A real GPU. Eyes. (When these patches were cut the lock had no rows. The first shader sitting, F3, wrote its
18 on 28 December 2026 on the owner's Linux PC: [the F3 handoff](../../planning/2026-11-28-f3-local-handoff.md), Outcome.)

## What the owner's PC runs

Git Bash at the engine root on Windows, or bash at the engine root on Linux (steps 0 and 7 say what differs), one shell
throughout (step 1 sets a variable). Each step has its expected result written BEFORE it runs; a different result is a
finding, never something to explain away. Record every output in the Outcome.

0. Windows: `export VULKAN_SDK='C:\VulkanSDK\1.4.357.0' PATH='/c/VulkanSDK/1.4.357.0/Bin:'$PATH; glslc --version`.
   Linux, with LunarG's Linux SDK 1.4.357.0 unpacked in `<sdk>`:
   `export VULKAN_SDK="<sdk>/x86_64" PATH="<sdk>/x86_64/bin:$PATH"; glslc --version`. Set both variables:
   `tools/check.sh` takes `glslc` from `PATH` first, `tools/shaders.sh build` and `lock` take it from `VULKAN_SDK` first.
   **Expect** a first line that starts `shaderc v2026.3` and is followed by a space or the end of the line. Record every line.

0a. `git fetch origin; git switch claude/beautiful-cray-qs85oy; git pull --ff-only; git status --short; bash tools/shaders.sh status --strict; echo "exit=$?"`.
   **Expect** a clean tree, `18 lock rows`, `18 clean, 0 stale`, exit 0. The first run left its five blobs and a 23-row lock
   uncommitted: if that checkout still holds them, `git status` shows them; set them aside with
   `git stash push -u -- assets/shaders` and run this step again (do not reuse them: step 4 builds them). A
   `../wave-6-2-base` left over from that run is removed with `git worktree remove --force ../wave-6-2-base`. The first
   run's pictures have the names this run's will have: if `../wave-6-2-png` is there, `mv ../wave-6-2-png ../wave-6-2-png-run1`.

0b. `bash tools/check.sh shaders`. **Expect** `18 of 18 identical`, exit 0. It proves the compiler and the base; if it fails,
   stop.

1. CREATE the branch. `UPGRADING.md` takes new entries at one place, so tell git to keep both sides of that one file while the
   patches apply, then remove the line again:

   ```bash
   BASE=$(git rev-parse HEAD); echo "BASE=$BASE"
   A="$(git rev-parse --git-path info/attributes)"; mkdir -p "${A%/*}"
   printf 'UPGRADING.md merge=union\n' >> "$A"
   git switch -c shaders/wave-6-2-r2 && git am -3 docs/handoffs/shaders/wave-6-2/*.patch; am=$?; echo "exit=$am"
   sed -i '/^UPGRADING.md merge=union$/d' "$A"
   [ "$am" -eq 0 ] &&
     git mv docs/handoffs/shaders/wave-6-2/HANDOFF.md docs/handoffs/shaders/2026-12-26-wave-6-2.md &&
     git commit -m "Shader batch W6-2: the handoff" &&
     git rev-parse HEAD:assets/shaders/bloom_composite_fx.frag HEAD:assets/shaders/fxaa.frag HEAD:assets/shaders/surface_lava.frag HEAD:assets/shaders/surface_interface.glsl
   ```

   **Expect** six `Applying:` lines, no `CONFLICT` (lines about merging `UPGRADING.md` are normal), `exit=0`, and then exactly
   these four hashes. If `exit=` is not 0, nothing after it ran: if a patch stopped, run `git am --abort`, record the file it
   stopped on, and stop (the cloud makes new patches); if `git switch` failed, record what it said and stop. The relative
   links of this file point from `docs/handoffs/shaders/`, where it now is.

   | File | Hash |
   |---|---|
   | `bloom_composite_fx.frag` | `d16937c79338021ea42e7c9e654d4f1cddb51c1c` |
   | `fxaa.frag` | `d9ae32253e2606fd6508fe7f798242341a8db97d` |
   | `surface_lava.frag` | `e6c0f2b8eb3c64e51556144fe4693d1c35b50b21` |
   | `surface_interface.glsl` | `71f3f58fed20195d39e8fd333b8b158a5b5630f9` |

2. `bash tools/shaders.sh plan --base "$BASE" --handoff docs/handoffs/shaders/2026-12-26-wave-6-2.md; echo "exit=$?"`.
   **Expect** `the handoff's three lists are the ones the tree gives`, `exit=0`.

3. `bash tools/shaders.sh status; echo "exit=$?"`. **Expect** `18 clean, 0 stale, 5 covered by a pending handoff, 0 blob drift`,
   `exit=0`, and the five `COVERED` jobs are the ones under `Stale-jobs:`.

4. `bash tools/shaders.sh build; git status --short -- assets/shaders`. **Expect**
   `build: 5 rewritten, 0 compiled to the bytes already there, 0 failed, of 23 jobs`, and `git status` lists the five blobs
   under `May-change:` as `??` and nothing else. An `M` line (a `Must-not-change:` blob) stops the batch.

5. `bash tools/check.sh shaders`, then `spirv-val --target-env vulkan1.0 assets/shaders/<blob>` on each of the five.
   **Expect** `23 of 23 identical`, exit 0, and no output from `spirv-val`.

6. `bash tools/shaders.sh lock`; set `Status: built` in this file; `bash tools/shaders.sh status --strict; echo "exit=$?"`.
   **Expect** `lock: wrote 23 rows`, then `23 clean`, `exit=0`. Until this step `tools/check.sh docs`, `test_shaderlock` and
   the pre-push hook fail on a lock that does not match the table; that is why the lock comes before step 7's tests.

7. Build and run with the new blobs. First set, on Linux, `BIN=SupersonicEngine PY=python3`, and on Windows
   `BIN=Release/SupersonicEngine.exe PY=python`. `CMAKE_BUILD_TYPE` is what makes the Linux builds Release (Visual Studio
   ignores it):

   ```bash
   cmake -B build -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON && cmake --build build --config Release --parallel
   SUPERSONIC_REQUIRE_DEVICE=1 ctest --test-dir build -C Release --output-on-failure
   grep -E "^ +fxaa[ :]" build/Testing/Temporary/LastTest.log
   cmake -B build-validate -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_ENABLE_VALIDATION=ON && cmake --build build-validate --config Release --parallel
   SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_VALIDATION=1 VK_LAYER_VALIDATE_SYNC=1 ctest --test-dir build-validate -C Release -L device --output-on-failure
   $PY tools/fixtures.py check --require-validation --exe "build-validate/$BIN" --png-dir ../wave-6-2-png --only surface_lava,finishing; echo "exit=$?"
   git worktree add ../wave-6-2-base "$BASE" && cmake -S ../wave-6-2-base -B ../wave-6-2-base/build -DCMAKE_BUILD_TYPE=Release && cmake --build ../wave-6-2-base/build --config Release --parallel
   $PY tools/fixtures.py diff --base "../wave-6-2-base/build/$BIN" --new "build/$BIN"; echo "exit=$?"
   ```

   **Expect** zero warnings and both `ctest` runs 0 failed. `test_inputmap` and `test_scriptabi` each compare a file byte for
   byte (`assets/input/default.inputmap`, `src/core/ScriptPluginApi.h`). `.gitattributes` keeps both in LF, but a checkout made
   before it did holds them as CRLF (`core.autocrlf=true`) until they are deleted and checked out again ("Before anything" in
   [LOCAL_AGENT.md](../../../LOCAL_AGENT.md)): if exactly those two fail, do that and run them again. A Skipped line names
   what did not run. The `grep` prints the `fxaa` lines of `test_gpupass`, which a passing `ctest` does not show: record them
   (the `twin` line is how far this GPU sits from the CPU twin, beside its tolerance). An emulation of the code the AMD
   compiler makes for both cards predicts, without having run on one, `31 values differ` on the `rgb565` line (the first
   run's count of the double rounding, which the check no longer asks about) and a `twin` largest difference near 0.82:
   another number with `ctest` passing is worth recording and is not a reason to stop. The `check` prints two `repeatable`
   lines and then `NOT CHECKED against a baseline` with `exit=77`, or, where this GPU already has a baseline file, `the baseline has no entry for it` for both with `exit=1` (the two are new). A validation
   message is a failure. Record the two md5s, look at the two pictures, and record the GPU and the driver. The `diff` draws
   every picture with the build before the patches and the build after, both reading this tree's scenes and blobs: **expect**
   `19 of 20 fixtures identical, 1 differ` and `exit=1`, the one being `finishing` (the old build does not know its keys;
   `surface_lava` is identical because the old build loads the new surface blobs too). Any other fixture differing is a
   finding. Then `git worktree remove --force ../wave-6-2-base`.
   No shader's code and none of the two fixtures' numbers changed since the first run, so on the same card and driver its two
   md5s are expected again (inferred, not measured; the first run's table is below).
   The per-item rows (cost, eyes) are W6.S21.07 to W6.S21.11, W6.L07c and BK.HU10.08 in
   [the local testing queue](../../planning/2026-12-05-local-testing-queue.md).

   **The batch lands only if step 7 gives what is written here.** If it does not: DO NOT LAND. Record the failing lines (for a
   picture, the `diff` line: pixel count, bounding box, largest channel difference), keep the picture folder
   `../wave-6-2-png`, commit this file alone with its Outcome on `shaders/wave-6-2-r2` (not the blobs or the lock), push that
   branch and tell the owner.

8. Commit the five blobs, `assets/shaders/shaders.lock` and this file (with its Outcome) on `shaders/wave-6-2-r2`. Commits are
   the owner's, with no trailer.

9. LAND:

   ```bash
   git switch claude/beautiful-cray-qs85oy && git pull --ff-only
   git merge --squash shaders/wave-6-2-r2
   git commit -m "Shader batch W6-2: HK9, S21, HK6 stage A and HU10"
   ```

   One commit carrying source, blobs, lock, this file and the UPGRADING entries. If the branch moved since step 1 and only
   `UPGRADING.md` conflicts, keep both sides; any other conflict: stop.

10. BEFORE PUSHING: `bash tools/shaders.sh status --strict` and `bash tools/check.sh shaders` again on the development branch
    as it now stands. **Expect** `clean` with exit 0, and `23 of 23 identical`.

## Afterwards

- The second laptop (RTX 3060): the same SDK version if it can be installed (otherwise say `byte reproduction not checked`),
  on the landed commit: step 0, then step 5 without the `spirv-val` part (**expect** `23 of 23 identical`; step 0b is the
  18 jobs of the base and is not run). Then step 7 on its GPU. Step 7 reads `$BASE`, the commit before the batch, which only
  step 1 sets, so set it first:
  `BASE=$(git rev-parse "$(git log --diff-filter=A --format=%H -1 -- docs/handoffs/shaders/2026-12-26-wave-6-2.md)~1"); echo "$BASE"`.
- Both laptops: per-GPU baselines and eyes on the samples, the operators, vignette, grain, aberration, dithering, the grade and
  the colour-vision filter; the `--gpu-timers` `Post` row with and without them. FXAA needs a scene target of one sample and
  the stock app takes four: for those rows only, change `static_cast<vk::SampleCountFlagBits>(GameRuntime::ResolveSceneSamples(m_manifest))`
  to `static_cast<vk::SampleCountFlagBits>(1)` in `src/core/SupersonicApp.cpp`, build, and **do not commit it**.
- Magic Portals' picture gates and a packaged start of both games with the new blobs, before a game's pin moves (W6.S21.08).
- Then the cloud, on lavapipe, on a validation build of the landed commit:
  `python3 tools/fixtures.py check --require-validation --exe build-check/validation/SupersonicEngine`. **Expect** all 20
  pictures to match the baseline recorded with scratch blobs. A different md5 is a finding to read before anything is
  recorded again. When it matches, append `scratch trust: 20 of 20` to the Outcome and set `Status: confirmed`.
- The cloud, after the landing: `finishingNumber` in `src/core/SceneSerializer.cpp` puts the default in place of a number that
  is not finite without a log line, where the writer warned before; give it a warning that names the field.

## Decisions taken that the owner may change

- The colour-vision setting daltonises the picture (it moves what a dichromat cannot tell apart into channels they can), it
  does not simulate a deficiency. The high-contrast half of HU10 is not built.
- A render texture's composited picture, which a HUD image or a screen-overlay quad shows, takes the scene's exposure,
  operator, transfer, grade and dithering and the player's colour-vision filter, but not the vignette, grain, aberration or
  FXAA. A surface wearing the texture samples its scene image, which none of these has touched, and gets them once, with the
  view around it.
- Grain follows the surface clock's real seconds, so it holds still in the editor's Edit mode and Pause, and goes on under a game's own pause (`TimeControl`).
- A vignette is one per picture: split views share it.
- A finishing or grade number that a float cannot hold (`1e999` in a scene file, or `1e300`, which is infinity as a float)
  asks for nothing, and a save writes the default in its place, so the saved scene asks for the same. A Runtime checkpoint of
  a world holding one is still refused. The only upper bounds are 65536 for the aberration (pixels) and the softness.
- FXAA has no manifest key or flag for the sample count. A single-sampled view holds FXAA's second image whether or not a
  scene asks for FXAA (about 33 MB at 3840x2160); a render texture holds none.

## The first run (history, not a step list): the same six patches as first cut, on `75b87f4`, not landed

Its step numbers are the same as above; `Status:` in it speaks of that run's branch, `shaders/wave-6-2` on origin,
which holds the run's commits. What it saw is answered under "What changed since the first run, and why".

#### Sitting on the Linux PC, 29 December 2026: NOT LANDED (step 7, one check of `test_gpupass`)

Radeon AI PRO R9700 and the Raphael iGPU, both RADV, Mesa 26.2.4 (driver 109060100, Vulkan 1.4.354), validation layer
1.4.341, GCC 15.2, SDK 1.4.357.0. All six patches on `75b87f46` (W6-1 as landed). `Status:` stays `built`; the blobs were
built and locked on the PC and are **not committed**. Only this file is added to the branch.

**As expected:** steps 0 to 6 (`18 of 18 identical`, the four hashes, the three lists, `5 rewritten` of 23 and only the
five under `May-change:`, `23 of 23 identical`, `spirv-val` silent, `wrote 23 rows`, `23 clean`). Step 7, both builds from
clean with no warning; on each card the two new pictures repeat byte for byte with validation required (`exit=77`) and look
right, and against the base build `19 of 20 fixtures identical, 1 differ` (`finishing`, 230116 pixels, `exit=1`).

| Picture | R9700 md5 | iGPU md5 |
|---|---|---|
| surface_lava | 775b39f8b69ce31e44fe8a72659eddfc | 40e9f88abbe9c1f4516a63d0b75fff72 |
| finishing | c64599658ec4bd44beaff7c6cff13b33 | 067cac7268d01b6c6673cd38d0694505 |

**Not as expected:** both `ctest` runs have one failure, on both cards: `test_gpupass.cpp:2816`,
`and the quantise of what FXAA writes without it: 31 differ` (1 of 1584 checks; 1 of 1585 under the layers), and
`test_device` had 0 failures. The full 155 entries ran on the R9700 only, where the other 154 passed or skipped themselves
(the six of W6-1's sitting); the iGPU ran the two device suites of each build.

- It is not flaky: 48 of 48 repeats (12 release and 12 synchronization validation on each card) fail that line and no
  other. The compact scene set and the Vulkan 1.0 instance fail on the same line only.
- **What it is, by experiment** (a temporary print in the test, then put back): all 31 values, in 16 pixels and the same
  list on both cards, are the 5/6/5 reading of something within half a byte of what the run without `Rgb565` stored. For
  example pixel (3,20), red: that run stores 103, which quantises to 107; FXAA with `Rgb565` writes 99. The test rounds
  twice (the 8-bit store, then 5/6/5); `fxaa.frag` quantises the filtered sample once, so the two part where the sample is
  next to a boundary. So the shader is not shown to be wrong; the test's expected value is.
- A host model of `fxaa.frag` with 8-bit filter weights (a review on this PC) gives exactly 31; with the filtered result
  held to 8 bits it gives 0, which would explain lavapipe passing (inferred, not measured).
- For the cloud to decide: accepting, at each value, the reading of `plain`, `plain - 0.5` or `plain + 0.5` would leave 0
  of the 31. Nothing in the test or the shader was changed.

**Run beyond the handoff:** `tools/verify-frames.sh --require-validation` on each card, plain, compact set and
synchronization validation: exit 0. `tools/fixtures.py selftest` (R9700): 96 checks, 0 failed, so each flip of
`surface_lava` and `finishing` changes its picture. `tools/check.sh validation` was not used: it stops at this failure.

**Seen by reading while it ran (not tested on a GPU, nothing changed; worth a look before the next cut):**

- The FXAA cases hardly test the edge search. In a host model of the slope-1/4 edge, the real shader, one with the walk
  removed and one with the walk turned across the edge each give 98 in-between pixels and pass, and an inverted end test
  passes with 128. The other FXAA checks compare the shader with itself or only ask for some change.
- `vignetteSoftness` reaches the push constants as written (`BloomPass.hpp`, `FinishValue`), and `AsStrength` lets an
  infinite strength through: `1e999` in a scene file loads as infinity and the vignette computes `inf / inf`.
- `surface_lava.frag`'s header: the pattern loops without a seam only when speed x frequency x 4096 is an **even** whole
  number (the `pools` term has period 2 in x).
- "Decisions taken that the owner may change" says grain holds still while the game is paused. That is so for the editor's Pause; `SupersonicApp.cpp`
  advances the surface clock's real time by the frame's delta under a game's own `TimeControl` pause.
- No test reads back the `ToneMap` words `Aces` or `KhronosNeutral`, and none runs the app's own `PostSettingsFor` call
  with a colour-vision mode.

**Not run:** MSVC and Windows, the per-item rows (W6.S21.07 to .11, W6.L07c, BK.HU10.08), the second laptop, steps 8
(as a landing), 9 and 10.

## Outcome

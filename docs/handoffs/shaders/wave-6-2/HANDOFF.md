# Shader handoff: wave 6-2, 26 December 2026

Status: pending
Branch: shaders/wave-6-2
Base: the development branch with wave 6-1 landed (step 1 records this machine's commit; the cloud's was d26d657 plus the ten W6-1 patches)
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

**It applies only after [wave 6-1](2026-12-25-wave-6-1.md) has landed** (its status `built` or `confirmed`; the
lock has its 18 rows before that too, so the row count does not show it). The patches were made on `d26d657` plus the ten
patches of W6-1's second cut. They are the patches of the cut before, moved there on 28 December 2026 with no change of
content: two places where they met new lines of the branch (an include list in `test_gpupass.cpp`, two neighbouring
sections of the testing queue) keep both. If the development branch has since changed a line a patch touches, step 1
stops and the cloud makes the patches again.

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
lock at 18 rows), `ctest` failed three entries and no other: `test_device` (aborts), `test_gpupass` (stops after 72
checks) and `test_shaderlock` (no committed blob for five jobs, and a lock that does not match the table).

## What the cloud checked, and with what

Linux, GCC 13.3, Release, `SUPERSONIC_WERROR=ON`, lavapipe under Xvfb, on 28 December 2026, with **scratch blobs** made by
`tools/glslc_shim.py` over libshaderc 2023.8: not the pinned compiler, so every result with them is **provisional**. The tree
is `732aab1` plus the nine W6-1 patches plus these six.

The patches were first made on `d179be5`, cut again on `33d490e`, and cut again on `732aab1`, where the plan tracker,
`README.md` and `BloomPass.cpp` had changed under patches 0002 to 0006. Where `BloomPass.cpp` met, one line was added to
patch 0006: it names the new FXAA input image for captures, as the tip names every other image. No shader source changed
between the cuts.

- On a fresh `core.autocrlf=true` clone, the nine W6-1 patches and then these six, and the seven without HK8 and then these
  six, apply with `git am -3` with no conflict, give the four hashes of step 1 and the three lists of step 2.
- Build: every target, no warning, with the validation layers compiled in. The same without HK8.
- `ctest`: 155 entries, 0 failed, 1 Skipped by its own line (`test_hotreload`; a comma-decimal locale was supplied). The
  same without HK8.
- The device suites with the validation layers active, `validation: active, 0 error(s) reported` in each: under
  synchronization validation `test_device` 539 checks and `test_gpupass` 1572; on a Vulkan 1.0 instance (without
  synchronization validation) the same; on the compact scene set (likewise) 529 and 1142. Without HK8, under
  synchronization validation, 539 and 1460. A planted synchronization hazard was reported, and not without
  `VK_LAYER_VALIDATE_SYNC=1`, so the layer was looking.
- `tools/fixtures.py check --require-validation` of all 20 pictures: all match the lavapipe baseline, with and without HK8.
  The entries `surface_lava` and `finishing` were recorded with scratch blobs: **they are provisional** and no evidence
  about the pinned compiler until the check under Afterwards passes.
- The 20 pictures drawn by the engine with W6-1 only and by the engine with these six too, both reading the patched tree:
  19 identical, `finishing` different, as step 7 expects.
- `tools/check.sh docs` and `tools/check.sh mingw` (70 units; syntax only, not MSVC) passed on the patched tree.
- Steps 0a to 6 and 8 to 10 (without the fetch, the pull and `spirv-val`) were rehearsed in a throwaway `core.autocrlf=true`
  clone after W6-1's were, with and without HK8, with a stand-in that answers as the pin: each count and line below appeared.

Not repeated on this cut: the Clang 18.1.3 build of the first cut. `tools/check.sh validation` itself was not run on the
patched tree.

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
   **Expect** a clean tree, `18 lock rows`, `18 clean, 0 stale`, exit 0. If it names a pending handoff,
   [wave 6-1](2026-12-25-wave-6-1.md) comes first. `no lock yet` means the first sitting's commits have not reached this branch.

0b. `bash tools/check.sh shaders`. **Expect** `18 of 18 identical`, exit 0. It proves the compiler and the base; if it fails,
   stop.

1. CREATE the branch. `UPGRADING.md` takes new entries at one place, so tell git to keep both sides of that one file while the
   patches apply, then remove the line again:

   ```bash
   BASE=$(git rev-parse HEAD); echo "BASE=$BASE"
   A="$(git rev-parse --git-path info/attributes)"; mkdir -p "${A%/*}"
   printf 'UPGRADING.md merge=union\n' >> "$A"
   git switch -c shaders/wave-6-2 && git am -3 docs/handoffs/shaders/wave-6-2/*.patch; echo "exit=$?"
   sed -i '/^UPGRADING.md merge=union$/d' "$A"
   git mv docs/handoffs/shaders/wave-6-2/HANDOFF.md docs/handoffs/shaders/2026-12-26-wave-6-2.md
   git commit -m "Shader batch W6-2: the handoff"
   git rev-parse HEAD:assets/shaders/bloom_composite_fx.frag HEAD:assets/shaders/fxaa.frag HEAD:assets/shaders/surface_lava.frag HEAD:assets/shaders/surface_interface.glsl
   ```

   **Expect** six `Applying:` lines, no `CONFLICT` (lines about merging `UPGRADING.md` are normal), `exit=0`, and then exactly
   these four hashes. If a patch stops, run `git am --abort`, record the file it stopped on, and stop: the cloud makes new
   patches. The relative links of this file point from `docs/handoffs/shaders/`, where it now is.

   | File | Hash |
   |---|---|
   | `bloom_composite_fx.frag` | `d16937c79338021ea42e7c9e654d4f1cddb51c1c` |
   | `fxaa.frag` | `d9ae32253e2606fd6508fe7f798242341a8db97d` |
   | `surface_lava.frag` | `654dd2549a65290663b87bb3b34358fe248855c8` |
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
   cmake -B build-validate -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_ENABLE_VALIDATION=ON && cmake --build build-validate --config Release --parallel
   SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_VALIDATION=1 VK_LAYER_VALIDATE_SYNC=1 ctest --test-dir build-validate -C Release -L device --output-on-failure
   $PY tools/fixtures.py check --require-validation --exe "build-validate/$BIN" --png-dir ../wave-6-2-png --only surface_lava,finishing; echo "exit=$?"
   git worktree add ../wave-6-2-base "$BASE" && cmake -S ../wave-6-2-base -B ../wave-6-2-base/build -DCMAKE_BUILD_TYPE=Release && cmake --build ../wave-6-2-base/build --config Release --parallel
   $PY tools/fixtures.py diff --base "../wave-6-2-base/build/$BIN" --new "build/$BIN"; echo "exit=$?"
   ```

   **Expect** zero warnings and both `ctest` runs 0 failed. `test_inputmap` and `test_scriptabi` each compare a file byte for
   byte (`assets/input/default.inputmap`, `src/core/ScriptPluginApi.h`). `.gitattributes` keeps both in LF, but a checkout made
   before it did holds them as CRLF (`core.autocrlf=true`) until they are deleted and checked out again ("Before anything" in
   [LOCAL_AGENT.md](../../../../LOCAL_AGENT.md)): if exactly those two fail, do that and run them again. A Skipped line names
   what did not run. The `check` prints two `repeatable` lines and then `NOT CHECKED against a baseline` with `exit=77`, or, where this GPU
   already has a baseline file, `the baseline has no entry for it` for both with `exit=1` (the two are new). A validation
   message is a failure. Record the two md5s, look at the two pictures, and record the GPU and the driver. The `diff` draws
   every picture with the build before the patches and the build after, both reading this tree's scenes and blobs: **expect**
   `19 of 20 fixtures identical, 1 differ` and `exit=1`, the one being `finishing` (the old build does not know its keys;
   `surface_lava` is identical because the old build loads the new surface blobs too). Any other fixture differing is a
   finding. Then `git worktree remove --force ../wave-6-2-base`.
   The per-item rows (cost, eyes) are W6.S21.07 to W6.S21.11, W6.L07c and BK.HU10.08 in
   [the local testing queue](../../planning/2026-12-05-local-testing-queue.md).

8. Commit the five blobs, `assets/shaders/shaders.lock` and this file (with its Outcome) on `shaders/wave-6-2`. Commits are
   the owner's, with no trailer.

9. LAND:

   ```bash
   git switch claude/beautiful-cray-qs85oy && git pull --ff-only
   git merge --squash shaders/wave-6-2
   git commit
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

## Decisions taken that the owner may change

- The colour-vision setting daltonises the picture (it moves what a dichromat cannot tell apart into channels they can), it
  does not simulate a deficiency. The high-contrast half of HU10 is not built.
- A render texture's composited picture, which a HUD image or a screen-overlay quad shows, takes the scene's exposure,
  operator, transfer, grade and dithering and the player's colour-vision filter, but not the vignette, grain, aberration or
  FXAA. A surface wearing the texture samples its scene image, which none of these has touched, and gets them once, with the
  view around it.
- Grain follows the surface clock, so it holds still in the editor's Edit mode and while the game is paused.
- A vignette is one per picture: split views share it.
- FXAA has no manifest key or flag for the sample count. A single-sampled view holds FXAA's second image whether or not a
  scene asks for FXAA (about 33 MB at 3840x2160); a render texture holds none.

## Outcome

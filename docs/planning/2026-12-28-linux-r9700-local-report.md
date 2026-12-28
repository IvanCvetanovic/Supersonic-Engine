# Local run on the owner's Linux PC, 28 December 2026

For the cloud session. Commit under test: `08e75646` (branch `claude/beautiful-cray-qs85oy`).

**This was not the run the queue describes.** The machine is Linux with GCC, not Windows with MSVC. No box in the queue is
ticked, and row RA.01 is **not** answered.

## Machine

Ubuntu 26.04, Linux 7.0.0-56. AMD Ryzen 9 9950X3D2 (16 cores), AMD Radeon AI PRO R9700 (RADV GFX1201) and the CPU's
Raphael iGPU (RADV), llvmpipe (LLVM 22.1.2), all Mesa 26.2.4. GCC 15.2.0, CMake 4.2.3, validation layer 1.4.341, FriBidi
1.0.16, PipeWire behind ALSA. Pinned `glslc` from the SDK 1.4.357.0 Linux tarball, used for every build. Xvfb unpacked
into a user folder. No Clang, MinGW, clang-tidy or JDK.

Under Xvfb only llvmpipe can present, so a "Radeon" result below comes from a run on the desktop session and says so.

## What to merge

| Branch | What | Why |
|---|---|---|
| `local-verification-f3` | the shader lock, the bootstrap handoff `confirmed`, the Outcome | **18 of 18 blobs reproduce** under the pinned compiler, `frag_compact.spv` included. W6-1 and W6-2 wait for this merge. |
| `local-fixes/gcc15-werror` | three test files | GCC 15 stops a `SUPERSONIC_WERROR=ON` build, so every `check.sh` step that builds failed. No check changes. |
| `local-fixes/surface-query` | `src/renderer/VulkanDevice.cpp` | A real defect: a GPU with no queue that presents was asked for surface capabilities, formats and present modes (VUID 06211, 06525). 10 validation errors in each device suite under Xvfb. |
| `local-fixes/validation-message-id` | `src/renderer/VulkanContext.cpp` | With layer 1.4.341 `check.sh validation` said `CONTROL BROKEN` on both Radeons although the hazard was reported: `SYNC-HAZARD` is only in the message's id name now. The step stopped there, so its later legs never ran. |

The three fixes were tested together (a local branch with all three cherry-picked).

## Results

### `tools/check.sh`, on `08e75646` with the GCC 15 fix, under Xvfb (llvmpipe)

| Step | Result |
|---|---|
| `docs`, `shaders`, `replay`, `headless`, `corpus`, `bench`, `net`, `terrain`, `options`, `package`, `frames`, `speed` | exit 0. `speed` counts equal `counts.json`. |
| `build` | 153 of 155: `test_textshaping` and `test_device`, below. |
| `device`, `validation` | failed on `test_device` and, for `validation`, the surface errors. See the Radeon runs below. |
| `asan` | the four audio suites abort on leaks, and `test_device` and `test_textshaping` fail. All 276 leak blocks have a `libpipewire` or `libspa` frame. The audio suites with `detect_leaks=0`: none fails (`test_audiospatial` and `test_audiotransport` Skipped). |
| `tsan` | 17 of 18: `test_audio` (3103 checks, 0 failures) has two reports inside ALSA and PipeWire, a lock-order cycle and, with `detect_deadlocks=0`, a data race in `snd_pcm_area_copy`. |
| `tidy`, `mingw` | not run: the tools are not installed. |
| `fixtures` | not run through `check.sh`: no committed baseline for these GPUs. See below. |

`git status -- assets/shaders` was empty after every step.

### On the Radeons, desktop session, with the fixes

- `test_device` 532 checks, 0 failures and `test_gpupass` 1256 checks, 0 failures on the R9700 and on the iGPU.
- `check.sh validation`: **exit 0 on the R9700 and on the iGPU** (`MESA_VK_DEVICE_SELECT`), every control held.
- `check.sh build` on the desktop: 154 of 155, `test_textshaping` only. `test_hotreload` **Passed** (not root here).
- AllPasses, 120 frames with synchronization validation: plain, `--vulkan-1-0` and `--compact-scene`, on both GPUs, six clean exits.
- `tools/fixtures.py` into a scratch baseline folder, per GPU: 14 recorded twice byte for byte; `check` with layers 14 match;
  the Release engine without layers draws the same; `--require-validation` against it fails as it must.
- R9700 against iGPU: 10 of 14 identical. AllPasses 1 pixel (delta 1), MainScene 5 (delta 1), `cutout` 2 (delta 1),
  `skinned_caster` 2 (delta 7).

### Determinism: GCC 15.2 on Zen 5 against the cloud's values

All equal:

- the pins `check.sh` holds (`replay`, `headless`, `corpus`, `bench`, `net`, `terrain`);
- the smoke scenes' final hashes: projectiles, meshcollider `04bc08f16bc38aae`, simanimation, hitboxes, camerarig3d,
  animgraph, rootmotion_ik, compound, each replayed. `splines`, which had no cloud value: `fdf69e73a40e52c9`;
- the six interpolation checkpoints of S17 (off and on, three steps), the `feedback_glue` hash `75fd08f1d06f5122`;
- the click replay's four checkpoints; with the click edited in, 180 of 180 and the button reads `CLICKED 1`;
- state dumps at tick 120: headless record, headless replay and windowed run are byte equal;
- `CanonicalOrder` + `CanonicalScriptOrder` on MainScene: 600 of 600, `a02d1025a7b6b40f`;
- `spatial_bench` `3c0c54f7cf3c071a`, `flowfield_bench` `18d98650b7480247`, `audio_bench` `8f1126a66aded9a0`, the 18
  `transform_bench` checksums; `crowd_bench` without `MISMATCH`; `broadphase_bench` equal bit for bit.

This is one machine. No recording was carried between two of the owner's machines.

### Penumbra

Scratch clone; `test_pn_all` at its pin `1a05128` and at `08e75646`: 17 of 17 suites pass at both, with the same check
count in every suite, and neither build warns. Magic Portals was not run.

## Findings left as they are

1. **`test_textshaping`, 1 of 91 checks.** `the bidi classes differ at 6 code points, first class of 1171E`. FriBidi 1.0.16
   follows Unicode 16, where U+1171E is L; the engine's tables are 15.1. The test excludes what 15.0 and 15.1 added, not
   what 16.0 changed. Whether to move the tables or the exclusion is a decision, so nothing was changed.
2. **`test_device` on llvmpipe (LLVM 22.1.2), 2 checks** (`test_device.cpp:1182` and `:1193`): the driver writes a 20-byte
   pipeline cache, shorter than the 32-byte header, and the engine discards it on the next read. Both Radeons pass.

## Not checked

MSVC and everything Windows; the second laptop; Clang, libc++, arm64, macOS, Android, phones; every `eyes` and `owner` row;
gamepads and touch; listening to the audio; Magic Portals; the CRLF legs; the comma-locale legs (`test_json`,
`test_inputmap`, `test_savegame` Skipped); `test_reporttext` (no JDK); the text golden tables in `check.sh docs` (this Python has Unicode 16.0.0, the tables are 15.1.0); shader batches W6-1 and W6-2 (they wait for the merge).

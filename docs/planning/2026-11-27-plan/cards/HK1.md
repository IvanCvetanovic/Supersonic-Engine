# HK1: Crowd-scale skinning

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [the Wave 6 items](../items-wave-6.md); [tracker](../../2026-11-27-plan-tracker.md).

Built in the cloud on 24 December 2026 on branch `cloud/w6-gather`, commits `HK1 step 1` to `HK1 step 5`. Status: in review.

## As built

- **Loud (step 1).** `GatherPalettes` counts the skins left out for lack of room; `Stats::skinnedDropped`, the `Skinned dropped` row (last, only when non-zero) and a warning re-said when the number changes. `tools/speed.py` and `tools/speed/counts.json` gained the row at zero (added lines only).
- **Measured (step 2).** `tools/bench/skin_bench` and `tools/verify-skin-bench.sh` (in `tools/check.sh bench`): a repeat equal, `--vary` different, the palettes' checksum `5b74c16511d4e226` on GCC 13.3 and Clang 18.1.3. `AnimationLibrary::Insert` for a rig built in code.
- **Visible first (step 3).** Over capacity only, the skins whose posed bounds meet the camera's frustum are served first, then the rest, both in registry order (since the review of 26 December 2026, any camera of the frame counts, on the layers it draws: the main one, the overlays and the cameras of the pictures something shows). When everything fits the assignment is what it was (held against a transcribed copy of the old loop).
- **Budget (step 4).** `core/SkinPalette.hpp`, `GameManifest::skinPaletteMatrices` (default 8,192, never under 1,024, never over `maxStorageBufferRange / 64`), the renderer's buffer, descriptor range and gather use it. Fixture `skin_crowd` (13 rigs of 100 joints, `tools/make_crowd_rig.py`), with a flip of the manifest's budget.
- **Step 5, the word-wise half.** `RenderSystem::DigestPalette` seeds the shadow passes eight bytes at a time (9,200 matrices: 0.76 ms to 0.11 ms, shared cloud box, `skin_bench`).

## Where it differs from the plan

- The fixture's scene uses 13 rigs of 100 joints (a generated glTF) and not 650 Benders, to keep the committed file small. `tools/fixtures.py` gained a `manifest` flip.
- `test_skeletal` holds the visible-first cases (the plan allowed either suite); `test_activation` holds the counting.
- The device test checks a skin served from a base past 1,024 by where it is drawn, so a descriptor range left at the old size fails it (planted and seen).
- The committed llvmpipe fixture baseline gained its `skin_crowd` entry by hand, from a recording made at this branch's tree. Its `engineCommit` still names `bb94fbe67c7b`, the other eleven values are untouched, and `fixtures.py check --require-validation` matched all twelve.

## Not built, and why

- **Step 5, the per-caster half** (mixing each caster's own palette slice, so that passes holding no animating skin keep their cache). It would move `Shadow passes saved` for `characters_300` in `tools/speed/counts.json` (the unclaimed point and spot slots, which today record again every frame while anything animates, would be skipped), and this round may not move a recorded count. It is an owner or integrator decision; the CPU cost it would have saved on top of the word-wise half is small (the seed is 0.11 ms at 9,200 matrices), the gain would be GPU passes not recorded.
- HS14's parts (pose cache, animation LOD, parallel evaluation) are HS14's.

## Limits

- Over capacity, a skin out of view whose shadow falls into view can cast a bind-pose shadow, and shadow passes record again when the on-screen set changes.
- The editor's packagers write their own manifest and first dropped a hand-set `SkinPaletteMatrices`; they now take it from the project's own `game.manifest` at the project root (`test_packaging`).
- A game with no skinned mesh pays about 0.9 MiB more device memory at the default.
- A prop on a socket of a skin left out (drawn in bind pose) still follows the animated joint. ARCHITECTURE.md "Sockets"; the decision is in the local testing queue, Section 5.

## Local (the owner's machines)

The same rows are in the [local testing queue](../../2026-12-05-local-testing-queue.md), Wave 6.

1. MSVC build with `-DSUPERSONIC_WERROR=ON`, then `ctest -C Release`: zero warnings, 0 failures.
2. `skin_bench` once on each laptop: the palette checksum is `5b74c16511d4e226` (a difference is a finding about floating point, not a value to move); record the milliseconds.
3. `tools/check.sh fixtures` on each GPU (record a baseline first): `skin_crowd` shows 13 bent towers, and its flip three of them straight.
4. `--gpu-timers` on a 400-unit and a 1,000-unit crowd before and after this card (`python3 tools/make_crowd_rig.py --crowd 400`, then `--crowd 1000`, writes them): record palette upload, Scene and Shadow milliseconds.
5. A person looks at a crowd of 400 units that stood frozen before: every unit moves.

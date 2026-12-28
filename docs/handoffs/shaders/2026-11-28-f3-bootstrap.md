# Shader handoff: the first sitting (F3 bootstrap), 28 November 2026

Status: confirmed
Branch: the branch the PC works on (the F3 handoff asks for local-verification-f3)
Base: the commit that contains this file
Head: the commit that contains this file
Stale-jobs:
May-change:
Must-not-change: vert.spv frag.spv frag_compact.spv world_shape_vert.spv world_shape_frag.spv grid_vert.spv grid_frag.spv sky_vert.spv sky_frag.spv shadow_vert.spv shadow_frag.spv shadow_cutout_frag.spv fullscreen_vert.spv bloom_bright.spv bloom_blur.spv bloom_composite.spv screen_overlay_vert.spv screen_overlay_frag.spv

## What this is

The first sitting of the trusted shader build path ([the card](../../planning/2026-11-27-plan/cards/F3.md)): no GLSL changed and
no blob is meant to, so nothing is stale and every job is listed under `Must-not-change:` (the invariant the PC checks: the
pinned compiler reproduces every committed blob byte for byte). What the sitting does is confirm the compiler pin's text, run
the tool for the first time on Windows and under CMake 4.3.1, and write the lock's rows over the placeholder.

The steps, each with its expected result written before it runs, are in
[docs/planning/2026-11-28-f3-local-handoff.md](../../planning/2026-11-28-f3-local-handoff.md). This file is the part the tool
reads: while `Status:` is `pending`, `bash tools/shaders.sh status --strict` fails on it. Set `Status: confirmed` in the same
commit that writes the lock's rows (step P6 there), and the outcome goes in the Outcome of that document.

## Outcome

Appended to the Outcome of [docs/planning/2026-11-28-f3-local-handoff.md](../../planning/2026-11-28-f3-local-handoff.md), not here.

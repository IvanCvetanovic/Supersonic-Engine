# For the local agent

You run on the owner's machines. The cloud sessions that built this work ran on Linux with a software Vulkan device:
no MSVC, no real GPU, no pinned shader compiler, no sound card, gamepad or phone, and neither game's sources. Your job
is that part.

Last updated by the cloud session: 25 December 2026.

## What is on the branch, and what is still being written

Branch `claude/beautiful-cray-qs85oy`. Built and pushed, and **not verified on any of the owner's machines**:

- Waves 0 to 5 of the plan (`docs/planning/2026-11-27-plan-tracker.md`; "in review" there means built, waiting for you).
- Round A: 16 smaller items that needed nothing local.
- Round B: export presets and command-line export with third-party notices (X5, S33), logging and assertions (S29),
  hot reload (S30), audio diagnostics (S34), and the runtime snapshot mode, the last step of S20 (opt-in).
- Wave 6 (`docs/planning/2026-11-27-plan/items-wave-6.md`), every item but HK4 and HK16. Parts of some items are not built;
  each card in `docs/planning/2026-11-27-plan/cards/` says what it left out.
- Backlog, ten rows of `docs/planning/2026-11-27-plan/hidden-rows.md`: a spatial index for simulation queries (HS1),
  flow fields (HS3), desync diagnosis (HS17), navigation map features (HS4), fast projectiles (HP1), surface types with
  impact responses (HP14), aim, recoil and camera feel (HP10), a triangle-mesh collider (HP11), skeletal animation on the
  tick (HP5) and hit zones on a skeleton (HP7). Their checks are under `### Backlog` in the testing queue.
- The post stack (S21), **group A only**: a CPU twin of the post shaders, the chain as a list of passes, and HDRIs and
  probes loaded in a job with a disk cache. No shader source changed. Its rows are W6.S21.01 to .06 in the testing queue.
- Shader batch W6-1 (HK7, HK8, HK11, HK12): the GLSL, C++ and tests are written and are **not applied to the branch**.
  They are nine patches with their own handoff, `docs/handoffs/shaders/2026-12-25-wave-6-1.md`, because they need blobs that
  only the pinned compiler may make. **Do not run that handoff yet: its step 1 no longer applies to this branch.** `git am`
  stops at patch 0002 (a row of `README.md` and a line of the testing queue, both changed when S21 was merged), with or
  without HK8, and patch 0007 then conflicts on a check floor in `tests/test_launchoptions.cpp`. The patches and the
  handoff have to be made again on this tree, by the cloud.

Some handoffs, cards and queue headings say a thing was built on a `cloud/...` branch. Those branches were never
pushed: all of their commits are on this one.

**Do not implement these: the cloud is still writing them**, and a second copy would collide with it.

- What Wave 6 left out (above), and the next shader batch, W6-2 (HK9's sample shaders, the colour grade of HK6, HK14's soft
  particles, HK10's second stage): the cloud writes the GLSL of a batch, and you compile it when its handoff arrives.
- The new patch set and handoff for batch W6-1 (above).
- The rest of the post stack (S21 group B: the new tone-map operators and finishing, FXAA and their held patches) and of
  the backlog (`docs/planning/2026-11-27-plan/hidden-rows.md`): the owner asked for every open row. A row that reads "in
  review" in `docs/planning/2026-11-27-plan-tracker.md` is on the branch; of S21, group A only.

## Before anything

1. Fetch the branch, note the commit (`git rev-parse HEAD`) and test that commit, even if the branch moves meanwhile.
2. Read `AGENTS.md` (how to build, test and run).
3. Read "Start here" at the top of `docs/planning/2026-12-05-local-testing-queue.md`, then its Section 2 (Who, Where,
   the trees, the NOT CHECKED rule) and Phase 0.

## The order of work

1. **Run the testing queue**, in order: Section 3 (Wave 0), then Section 8 (every later wave; after Wave 5 come the round A
   rows RA.01 to RA.11, the round B rows LT.01 to LT.13, B2.01 to B2.11 and B3.01 to B3.09, the Wave 6 rows under
   `### Wave 6` and the backlog's under `### Backlog`). Where a row names a commit, use that one. Rows marked `eyes` or `owner` need the owner: prepare what the row asks for, say what you
   see, and let them judge.
2. **Implement what only these machines can**, as the queue reaches it:
   - Shader blobs: the pinned compiler session (Phase 3, then Phase 4). Never compile a committed `.spv` with another
     `glslc`.
   - Batch W6-1 comes after that, but **not from the patches that are here now** (above): wait for the new patch set and
     handoff. It will need the lock that Phase 3 writes. Rows that name batch W6-1 wait with it; the rest of the queue
     does not.
   - Whatever MSVC rejects (Phase 5). Nothing here has ever been compiled with it. The Windows half of
     `src/core/net/UdpTransport.cpp`, the XAudio2 and XInput paths and round B's Windows branches (logging, hot
     reload, audio counters) were written blind.
3. **Built nowhere yet. Ask the owner before starting any of these:**
   - Arabic shaping and bidirectional text (S13 stages 5 and 6, `docs/planning/2026-11-27-plan/cards/S13.md`): it
     starts from the two shapers in the games' repositories.
   - Windows MP3 through `dr_mp3` (S11 step 8, `docs/planning/2026-11-27-plan/cards/S11.md`): only after the
     measurement the queue asks for.
   - Building and fixing the Android, iOS and macOS code, which is written and was never compiled.

## Rules

- A failing check is a finding. Report it. Never weaken, skip or delete a test, widen a tolerance, or re-record a hash,
  picture or baseline to make it pass.
- Do not run the tests of two build trees at the same time unless each has its own temporary folder (`TMPDIR`; on
  Windows `TMP`): suites use fixed folder names there, and one run deletes the other's files.
- Do not push to `claude/beautiful-cray-qs85oy`: the cloud session owns it. Put fixes on `local-fixes/<topic>` branches
  and reports on the `local-verification-*` branches the rows name, push them, and tell the owner. The cloud session
  merges the fixes. The one exception is landing a shader batch by its handoff (the steps marked LAND and BEFORE PUSHING):
  pull first, never force, and tell the owner, so that the cloud session fetches before its next push.
- Do not push to `main`, tag, open a pull request, or change either game's engine pin. Do not edit a game's repository
  beyond what a row says.
- Commits follow the queue's Phase 0 rules.

## Reporting

Write each handoff's Outcome as the queue says (Phase 15 closes them). For each failure give the row, the command, what
was expected, what you got and the machine, so that a cloud session can act on it without your screen.

## Decisions waiting for the owner

The queue's Section 5 lists them (batch W6-1's patches add one about how the shadow maps are sampled). Also: whether batch
W6-1 keeps HK8 step 3, four point lamps (patch 0008), which takes the last free sampled image of the scene's fragment stage.
The tested way to leave it out is the handoff's, without HK8 altogether (0007 and 0008); 0008 alone also applies, but that
set was never built. And whether to build HK4 (the plan says defer) and HK16 (the plan says not now) of
Wave 6; the backlog rows marked "not planned" (HU3, HU7, HU9, HU11, HU15); whether the engine gets Lua scripting (HU1,
HU2); and the changes that would move pinned replay values (the S24 smoothing veto, S17 step 5, the HU17 parent-matrix
fix).

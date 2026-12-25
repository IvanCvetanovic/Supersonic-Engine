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
- Wave 6 (`docs/planning/2026-11-27-plan/items-wave-6.md`), every item but HK4 and HK16. Parts of some items are not built,
  most of them GLSL that waits for shader batches W6-1 (HK7, HK8, HK11, HK12) and W6-2 (HK9, HK14); each card in
  `docs/planning/2026-11-27-plan/cards/` says what it left out.

Some handoffs, cards and queue headings say a thing was built on a `cloud/...` branch. Those branches were never
pushed: all of their commits are on this one.

**Do not implement these: the cloud is still writing them**, and a second copy would collide with it.

- What Wave 6 left out (above), its GLSL included: the cloud writes the GLSL of a shader batch, and you compile it when the
  batch's branch arrives.
- The post stack (S21) and the backlog (`docs/planning/2026-11-27-plan/hidden-rows.md`).

## Before anything

1. Fetch the branch, note the commit (`git rev-parse HEAD`) and test that commit, even if the branch moves meanwhile.
2. Read `AGENTS.md` (how to build, test and run).
3. Read "Start here" at the top of `docs/planning/2026-12-05-local-testing-queue.md`, then its Section 2 (Who, Where,
   the trees, the NOT CHECKED rule) and Phase 0.

## The order of work

1. **Run the testing queue**, in order: Section 3 (Wave 0), then Section 8 (every later wave; after Wave 5 come the round A
   rows RA.01 to RA.11, the round B rows LT.01 to LT.13, B2.01 to B2.11 and B3.01 to B3.09, and the Wave 6 rows under
   `### Wave 6`). Where a row names a commit, use that one. Rows marked `eyes` or `owner` need the owner: prepare what the row asks for, say what you
   see, and let them judge.
2. **Implement what only these machines can**, as the queue reaches it:
   - Shader blobs: the pinned compiler session (Phase 3, then Phase 4). Never compile a committed `.spv` with another
     `glslc`.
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
- Do not push to `claude/beautiful-cray-qs85oy`: the cloud session owns it. Put fixes on `local-fixes/<topic>` branches
  and reports on the `local-verification-*` branches the rows name, push them, and tell the owner. The cloud session
  merges the fixes.
- Do not push to `main`, tag, open a pull request, or change either game's engine pin. Do not edit a game's repository
  beyond what a row says.
- Commits follow the queue's Phase 0 rules.

## Reporting

Write each handoff's Outcome as the queue says (Phase 15 closes them). For each failure give the row, the command, what
was expected, what you got and the machine, so that a cloud session can act on it without your screen.

## Decisions waiting for the owner

The queue's Section 5 lists them. Also: whether to build HK4 (the plan says defer) and HK16 (the plan says not now) of
Wave 6; the backlog rows marked "not planned" (HU3, HU7, HU9, HU11, HU15); whether the engine gets Lua scripting (HU1,
HU2); and the changes that would move pinned replay values (the S24 smoothing veto, S17 step 5, the HU17 parent-matrix
fix).

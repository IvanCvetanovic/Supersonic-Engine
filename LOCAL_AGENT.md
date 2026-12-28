# For the local agent

You run on the owner's machines. The cloud sessions that built this work ran on Linux with a software Vulkan device:
no MSVC, no real GPU, no pinned shader compiler, no sound card, gamepad or phone, and neither game's sources. Your job
is that part.

Last updated by the cloud session: 28 December 2026.

## What is on the branch, and what is not built

Branch `claude/beautiful-cray-qs85oy`. Built and pushed, and **not verified on Windows or with MSVC**. One run on the owner's
Linux PC (28 December 2026, `08e75646`, GCC 15.2, two Radeons; `docs/planning/2026-12-28-linux-r9700-local-report.md`) built
it and found the pins of `tools/check.sh` equal to the cloud's; it ticked no box of the testing queue. On the branch:

- Waves 0 to 5 of the plan (`docs/planning/2026-11-27-plan-tracker.md`; "in review" there means built, waiting for you).
- Round A: 16 smaller items that needed nothing local.
- Round B: export presets and command-line export with third-party notices (X5, S33), logging and assertions (S29),
  hot reload (S30), audio diagnostics (S34), and the runtime snapshot mode, the last step of S20 (opt-in).
- Wave 6 (`docs/planning/2026-11-27-plan/items-wave-6.md`), every item but HK4 and HK16. Parts of some items are not built;
  each card in `docs/planning/2026-11-27-plan/cards/` says what it left out.
- Backlog (`docs/planning/2026-11-27-plan/hidden-rows.md`): HS1 to HS21 (the strategy rows), HP1 to HP14 (the shooter
  rows), and HU4, HU5, HU8, HU10, HU12 to HU14, HU16 and HU18. HU17, the headless run, was Wave 0's and covers HS15 and
  HP17. Their checks are under `### Backlog` in the testing queue. HU17 has no rows there: its rows are the ones of source
  HU17 in Section 3, most of them in Phases 5, 8, 10 and 12 and a few in Phases 0, 11, 13 and 15.
  Parts of some backlog rows are not built either; each card says what it left out.
- Script ABI 14.19: a hot-reloaded script's calls for surfaces, hit zones, projectiles, aim, ragdolls, decals, debug lines,
  navigation settings and an effect's fog owner.
- The post stack (S21), group A: a CPU twin of the post shaders, the chain as a list of passes, and HDRIs and probes loaded
  in a job with a disk cache. No shader source changed. Its rows are W6.S21.01 to .06 in the testing queue.
- Two shader batches: the GLSL, C++ and tests are written and are **not applied to the branch**, because they need blobs
  that only the pinned compiler may make. Both sets of patches were cut again on 28 December 2026 on commit `732aab1`
  ("The order of work", item 2).
  - W6-1 (HK7, HK8, HK11, HK12): nine patches with the handoff `docs/handoffs/shaders/2026-12-25-wave-6-1.md`.
  - W6-2, which applies only after W6-1 has landed: six patches with `docs/handoffs/shaders/wave-6-2/HANDOFF.md`. They hold
    HK9's three sample surface shaders, S21 group B (the finishing composite with the tone-map operators, and FXAA), HK6's
    colour grade (stage A) and HU10's colour-vision filter. Soft particles (HK14) and projected decals (HK10 stage B) are
    **not** in it: they are not built.

Some handoffs, cards and queue headings say a thing was built on a `cloud/...` branch. Those branches were never
pushed: all of their commits are on this one.

A row that reads "in review" in `docs/planning/2026-11-27-plan-tracker.md` is on the branch (or, for a shader part, in the
held patches). What is not built is listed under "The order of work", item 3.

## Before anything

1. Fetch the branch, note the commit (`git rev-parse HEAD`) and test that commit, even if the branch moves meanwhile.
   On a clone that already existed with `core.autocrlf=true`, a pull does not rewrite two files that `.gitattributes` now keeps
   in LF. Delete `assets/input/default.inputmap` and `src/core/ScriptPluginApi.h`, run
   `git checkout -- assets/input/default.inputmap src/core/ScriptPluginApi.h`, and check that `git ls-files --eol` on the two
   says `w/lf`; otherwise `test_inputmap` and `test_scriptabi` fail about files nobody changed.
2. Read `AGENTS.md` (how to build, test and run).
3. Read "Start here" at the top of `docs/planning/2026-12-05-local-testing-queue.md`, then its Section 2 (Who, Where,
   the trees, the NOT CHECKED rule) and Phase 0.
4. On the Linux PC, update Mesa to 26.2.7 or later before you run the suites. On 26.2.4 to 26.2.6 `test_device` fails two
   pipeline cache checks on llvmpipe, which is Mesa's bug (`AGENTS.md`, "Test").
5. On Windows, do [WINDOWS.md](WINDOWS.md) first. It is the short list of what matters before a game ships there; the
   rest of the queue can follow.

## The order of work

0. **Build the commit you fetched with MSVC, before the queue:**

   ```powershell
   cmake -B build -G "Visual Studio 18 2026" -A x64 -DSUPERSONIC_WERROR=ON -DGLSL_COMPILER=OFF
   cmake --build build --config Debug --parallel
   ctest --test-dir build -C Debug --output-on-failure
   cmake --build build --config Release --parallel
   ctest --test-dir build -C Release --output-on-failure
   ```

   Use the generator of the Visual Studio the machine has. On 11 November the PC had only Build Tools 2026, and the `cmake`
   on `PATH` was too old for it: use the CMake and CTest that come with Visual Studio
   (`docs/planning/2026-11-11-local-verification-handoff.md` gives the path), or `"Visual Studio 17 2022"` where 2022 is
   there. The same goes for a queue row that names 2022. `-DGLSL_COMPILER=OFF` keeps the build from rewriting the
   committed shaders with whatever `glslc` it finds.

   This is the MSVC check of the work as it stands. Most of the queue's Phase 5 builds `c877307`, the Wave 0 tip, which
   holds none of the later work. Record it as the result of row RA.01, with the commit's hash. The failures already known
   are under "What to expect on Windows".
1. **Run the testing queue**, in order: Section 3 (Wave 0), then Section 8 (every later wave; after Wave 5 come the round A
   rows RA.01 to RA.11, the round B rows LT.01 to LT.13, B2.01 to B2.11 and B3.01 to B3.09, the Wave 6 rows under
   `### Wave 6` and the backlog's under `### Backlog`). Where a row names a commit, use that one. Rows marked `eyes` or `owner` need the owner: prepare what the row asks for, say what you
   see, and let them judge.

   **Some older commits the queue names do not compile with MSVC:** the fixes came later. In such a tree:
   - From `293420d` (save slots) until `9a957d3` came in, `src/platform/UserFile.cpp`, and later `src/core/AudioClip.cpp`
     too, include `<windows.h>` without `NOMINMAX` and then use `std::min` or `std::max`. Add `#define NOMINMAX` on the line
     before the include in the file the error names.
   - If a Debug object is too large (error C1128), set `$env:CL = "/bigobj /utf-8"` before building.
   - Warnings stop a `SUPERSONIC_WERROR=ON` build. Where a row only needs the tree's programs (a record, a picture to
     compare), configure that tree with `-DSUPERSONIC_WERROR=OFF`. Where a row asks for zero warnings, report them, and
     say whether step 0's build has them too.

   Write every such change into the row's result. Anything else that stops a build is a finding.

   A check script in an older tree may also call a correct Windows run a failure, because Windows programs end lines with
   CR LF. Read the line it quotes before reporting it, and try the script of the commit you fetched on the same program.
2. **Implement what only these machines can**, as the queue reaches it:
   - Shader blobs: never compile a committed `.spv` with another `glslc`.
   - The shader lock is written and is on this branch (28 December 2026, from the Linux PC: 18 of 18 identical), so
     `bash tools/shaders.sh status` says `18 clean, 0 stale`. Do not write it again: skip the queue's rows 3.24 to 3.28, 3.45
     and 3.56 to 3.58. The other checks of Phases 3 and 4 are still to run on Windows. Run them on a checkout of this branch,
     not on the queue's `f3` tree: that tree's lock has no rows, so the shader guard is off there and a build with another
     compiler (step P6b's `glslangValidator` build) would rewrite the committed blobs. Some expected results have changed; the
     F3 handoff lists them at its foot. `local-verification-f3` on origin is the Linux PC's, so name the branch for a Windows
     report `local-verification-f3-windows`.
   - Batch W6-1, by `docs/handoffs/shaders/2026-12-25-wave-6-1.md`, and after it has landed batch W6-2, by
     `docs/handoffs/shaders/wave-6-2/HANDOFF.md`. Both can run on the Linux PC. The Windows PC and its MSVC build are still
     needed for everything else listed here. Each handoff's step 1 makes its branch from the patches beside it. They were cut
     on `732aab1`, where step 1 applied them with no conflict, W6-1 with HK8 and without it (whether HK8 goes in is the
     owner's call, below). If the branch has moved since and `git am -3` stops, run `git am --abort`, tell the owner which
     file it stopped on, and stop: a cloud session has to cut them again.
   - Whatever MSVC rejects (step 0 and Phase 5). A cloud session has no MSVC of its own. The one build with it that the cloud has
     of this work is CI's Debug run of 27 December 2026 at `bded123`: everything compiled, with one warning (since
     fixed). The Windows half of `src/core/net/UdpTransport.cpp`, the XAudio2 and XInput paths and round B's Windows
     branches (logging, hot reload, audio counters) were written blind; what the suites do not reach of them has only
     been run under Wine, if at all ("What to expect on Windows").
3. **Built nowhere yet. Ask the owner before starting any of these:**
   - Carrying the two games' Arabic shaping tests across and running them against the engine. HU5 built Arabic shaping and
     right-to-left text in the engine; the games' sources were not on the cloud box.
   - Windows MP3 through `dr_mp3` for loose files played whole (S11 step 8, `docs/planning/2026-11-27-plan/cards/S11.md`):
     only after the measurement the queue asks for. Streamed MP3s (HK19) and packed ones (HU12) already use it on Windows.
   - Building and fixing the Android, iOS and macOS code, which is written and was never compiled. iOS haptics are not
     written at all (`Gamepads::Vibrate` does nothing there).
   - What Wave 6 left out: HK4, HK16, HK14's soft particles, HK10's projected decal (stage B), HK9's lit hook, and the
     other parts each card names.
   - HS20's stage 2 (outline and x-ray silhouettes) and what S21 did not build (pyramid bloom, HDR output, temporal
     anti-aliasing and the rest its card lists).
   - The backlog rows not built: HP15, HP16, HP18, HP19, HU1, HU2, HU3, HU6, HU7, HU9, HU11 and HU15. Each waits for a
     decision (below) or is marked "not planned".

## What to expect on Windows

A cloud session built the engine with MinGW and ran it under Wine. That is neither MSVC nor Windows. The pinned replays
matched there, and Windows defects found that way and by CI were fixed (`UPGRADING.md`, the entries dated 27 December
2026).

CI then ran the MSVC Debug build and its 155 suites once, on 27 December 2026 at `bded123`: 142 passed, 5 were skipped
and 8 failed. Two of the eight are the MP3 failures below. The other six were changed afterwards, and **those changes
have not run on MSVC** (unless a later CI run or the owner says so), so check each:

- `test_orderindependence` should now end Skipped: two of its digests hold the order libstdc++ lists contact Exit events
  in. The same digests with the events sorted must match.
- `test_tilecollision` and `test_camerarig3d` each had a control that could not fail with Microsoft's library; both
  should pass.
- `test_hotreload` hung until the 300 s timeout, inside `LoadLibraryW` on a file that is not a library (the reason,
  a hidden error box, is inferred). It should now finish, and end Skipped.
- `test_userdata` wrote a path over Windows' 259 characters; the engine also had a real defect there, in the name of a
  save's temporary file. It should pass.
- `test_ai` passed the 300 s timeout. It is slow in a checked Debug build, not stuck, and its timeout is now 900 s. Its
  long run has never finished under MSVC, so its pinned hash (`kAiPin`) is unproven there: a mismatch is a finding
  about determinism, not a value to change.

And on any Windows run:

- `test_audio` (the streamed-against-whole MP3 checks) and `test_packedassets` (`tone.mp3`) are expected to **fail**: a
  loose MP3 played whole is decoded by Media Foundation, a streamed or packed one by `dr_mp3`, and the two suites require
  the same samples. CI's MSVC run of 27 December 2026 failed 55 checks in the first and 1 in the second, all this known
  difference; their messages now say "Windows", so another count, or a failure without that note, is new. Queue rows
  W2.58 and W2.59 measure the difference on the games' files, and card S11 step 8 would remove it. Report what you see.
  Until then a loose MP3 played whole differs from the same file streamed or from a pack. With a LAME header it starts
  39 ms later (at 44.1 kHz) and runs longer by an amount that depends on the file's padding (54 ms for the test's stream).
  Without a header it is 12 ms shorter, cut at the front.
- `test_userdata` ("8 writers and a reader") may now and then fail one write with "Permission denied": 3 runs in 12 under
  Wine. Run it several times and report the count.
- `test_crowd` takes minutes in a Debug build. Its timeout is 900 s.
- Programs that link the engine now use UTF-8 as their code page (`SUPERSONIC_UTF8_MANIFEST`). A scene, prefab or material
  that an older Windows build saved with a file name outside ASCII has to be re-saved as UTF-8 (`UPGRADING.md`).
- Seen by reading the code and never tried: a second running copy may truncate the first one's log; a headless run keeps
  the script plugin loaded in place, so it cannot be rebuilt meanwhile; hot reload under a debugger may fail on the PDB
  lock; a packed export finds files by exact case while loose files on Windows do not, so a wrongly cased reference can
  work loose and fail packed.

## Rules

- After any build, `git status -- assets/shaders` must be empty. If a `.spv` changed, another compiler wrote it: restore it
  with `git checkout -- assets/shaders` and say so. A shader batch is the exception until its step 8 commits: the blobs its
  handoff lists under May-change and the lock are meant to change, so do not restore them.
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

Write each handoff's Outcome as the queue says (Phase 15 closes them). The Round A, Wave 6 and Backlog rows have no
handoff: each of those headings in the queue says where their results go. For each failure give the row, the command, what
was expected, what you got and the machine, so that a cloud session can act on it without your screen.

## Decisions waiting for the owner

The queue's Section 5 lists them (batch W6-1's patches add one about how the shadow maps are sampled). Also: whether batch
W6-1 keeps HK8 step 3, four point lamps (patch 0008), which takes the last free sampled image of the scene's fragment stage.
The tested way to leave it out is the handoff's, without HK8 altogether (0007 and 0008); leaving out 0008 alone was never
built. And whether to build HK4 (the plan says defer) and HK16
(the plan says not now) of Wave 6; the open backlog rows (HP15 a navigation mesh, HP16 enemy AI primitives, HP18 a
server-authoritative netcode, HP19 lag compensation, HU6 compressed textures); those marked "not planned" (HU3, HU7, HU9, HU11, HU15); whether the
engine gets Lua scripting (HU1, HU2); the three questions the script calls of ABI 14.19 raised (who steps the aim and the
camera feel in a game of scripts alone, whether projectile hits should be events, whether an effect's fog owner must
survive a checkpoint); and the changes that would move pinned replay values (the S24 smoothing veto, S17 step 5, the HU17
parent-matrix fix).

One of the Section 5 rows is now more than a theory: whether a game whose replays or lockstep matches must agree between
Windows and Linux turns on `StableContactOrder` and `SortedContactExits` (or `CanonicalOrder`). With them off, the order
of contact Exit events, and which of more than sixteen equally deep contact points a hull pair keeps, depend on the C++
library. Turning one on moves that game's baselines.

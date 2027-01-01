# For the local agent

You run on the owner's machines. The cloud sessions that built this work ran on Linux with a software Vulkan device:
no MSVC, no real GPU, no pinned shader compiler, no sound card, gamepad or phone, and neither game's sources. Your job
is that part.

Last updated by the cloud session: 1 January 2027.

## Where the code is, and where to start

- **`main`** holds releases. The first is the tag **`v0.9.0`**.
- **`develop`** is where new work goes. Make a short-lived branch from it for a fix or a report, and delete it once it is
  merged.
- The other branches were deleted on 1 January 2027. Older documents name some of them (`claude/beautiful-cray-qs85oy`,
  `friction-fixed-tangent`, `local-verification-*`, `local-fixes/*`, `shaders/wave-*`): read `claude/beautiful-cray-qs85oy`
  as `main`. The commits they name are in `main`, except the two shader branches, which are kept as the tags
  `archive/shaders-wave-6-1` and `archive/shaders-wave-6-2`.
- **Start with [the release checklist](docs/RELEASE_CHECKLIST.md).** It is the short list before the two live games move.
  The testing queue comes after it.

## What is in `v0.9.0`, and what is not built

Built, released and on `main`. One run on the owner's Linux PC (28 December 2026, `08e75646`, GCC
15.2, two Radeons; `docs/planning/2026-12-28-linux-r9700-local-report.md`) built it and found the pins of `tools/check.sh`
equal to the cloud's. The Windows laptop built and ran it with MSVC on 30 December 2026, at `790f9abb` and then `34b102b`,
and on 31 December at `d85c2272`, where Release and Debug built without a warning and no suite failed (`WINDOWS.md`,
"Results"); **source pushed after `d85c2272` has not been built there** (GitHub's CI built and tested the release on Windows; the release notes say what ran). None
of these runs ticked a box of the testing queue. In the release:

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
- Two shader batches, whose GLSL, C++ and tests were written as held patches, because they need blobs that only the pinned
  compiler may make:
  - W6-1 (HK7, HK8, HK11, HK12): **landed** on 29 December 2026, blobs and lock with it (handoff:
    `docs/handoffs/shaders/2026-12-25-wave-6-1.md`; its first run, on 28 December, did not land).
  - W6-2 (HK9's three sample surface shaders, S21 group B: the finishing composite with the tone-map operators, and FXAA,
    HK6's colour grade, stage A, and HU10's colour-vision filter): **landed** on 29 December 2026, blobs
    and lock with it (handoff: `docs/handoffs/shaders/2026-12-26-wave-6-2.md`; its first run, earlier that day, did not
    land). Soft particles (HK14) and projected decals (HK10 stage B) were **not** in it: they are not built.

Some handoffs, cards and queue headings say a thing was built on a `cloud/...` branch. Those branches were never
pushed: all of their commits are in `main`.

A row that reads "in review" in `docs/planning/2026-11-27-plan-tracker.md` is in the release. What is not built is listed
under "The order of work", item 3.

## Before anything

1. Fetch, check out what you are testing (the tag `v0.9.0` for the release checklist, else `develop`), note the commit
   (`git rev-parse HEAD`) and test that commit, even if the branch moves meanwhile.
   On a clone that already existed with `core.autocrlf=true`, a pull does not rewrite two files that `.gitattributes` now keeps
   in LF. Delete `assets/input/default.inputmap` and `src/core/ScriptPluginApi.h`, run
   `git checkout -- assets/input/default.inputmap src/core/ScriptPluginApi.h`, and check that `git ls-files --eol` on the two
   says `w/lf`; otherwise `test_inputmap` and `test_scriptabi` fail about files nobody changed.
2. Read `AGENTS.md` (how to build, test and run).
3. Read "Start here" at the top of `docs/planning/2026-12-05-local-testing-queue.md`, then its Section 2 (Who, Where,
   the trees, the NOT CHECKED rule) and Phase 0.
4. On the Linux PC, update Mesa to 26.2.7 or later before you run the suites. On 26.2.4 to 26.2.6 `test_device` fails two
   pipeline cache checks on llvmpipe, which is Mesa's bug (`AGENTS.md`, "Test").
5. Do [the release checklist](docs/RELEASE_CHECKLIST.md) first. On Windows, [WINDOWS.md](WINDOWS.md) is the next list: what
   the engine has to do there; the rest of the queue can follow.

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
   - The shader lock is written and committed (first on 28 December 2026, from the Linux PC: 18 of 18 identical; the
     two shader batches have rewritten rows since, and the second added five), so `bash tools/shaders.sh status` says `23 clean, 0 stale`. Do not
     write it again: skip the queue's rows 3.24 to 3.28, 3.45 and 3.56 to 3.58. The other checks of Phases 3 and 4 are still to run on Windows. Run them on a checkout of `develop`,
     not on the queue's `f3` tree: that tree's lock has no rows, so the shader guard is off there and a build with another
     compiler (step P6b's `glslangValidator` build) would rewrite the committed blobs. Some expected results have changed; the
     F3 handoff lists them at its foot. The Linux PC's F3 Outcome is in the handoff; name the branch for a Windows report
     `local-verification-f3-windows`.
   - There is no shader batch left to build: W6-1 and W6-2 have both landed. What their handoffs leave to the second laptop
     (RTX 3060) is under "Afterwards" in the W6-2 handoff and at the foot of "What the owner's PC runs" in the W6-1 one:
     byte reproduction of the landed blobs where its SDK can be installed, and each batch's picture step on its GPU. The
     W6-2 handoff also asks both laptops for per-GPU baselines and eyes, and for Magic Portals' picture gates and a packaged
     start of both games before a game's pin moves. The Windows PC and its MSVC build are still needed for everything else
     listed here.
   - Whatever MSVC rejects (step 0 and Phase 5). A cloud session has no MSVC of its own. The one build with it that the cloud has
     of this work is CI's Debug run of 27 December 2026 at `bded123`: everything compiled, with one warning (since
     fixed). The Windows half of `src/core/net/UdpTransport.cpp`, the XAudio2 and XInput paths and round B's Windows
     branches (logging, hot reload, audio counters) were written blind; what the suites do not reach of them has only
     been run under Wine, if at all ("What to expect on Windows").
3. **Built nowhere yet. Ask the owner before starting any of these:**
   - Carrying the two games' Arabic shaping tests across and running them against the engine. HU5 built Arabic shaping and
     right-to-left text in the engine; the games' sources were not on the cloud box.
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

CI ran the MSVC Debug build and its 155 suites once, on 27 December 2026 at `bded123`: 142 passed, 5 were skipped and 8
failed. Two of the eight were the MP3 failures (below), and the other six were changed afterwards. The laptop's runs of 30
December then had `test_ai` pass (267 s in Debug, so its pinned hash `kAiPin` has been checked under Visual Studio),
`test_camerarig3d` and `test_tilecollision` pass, and `test_hotreload`, `test_orderindependence` and `test_userdata` end
Skipped. `WINDOWS.md` has the whole result; a mismatch with a pinned value is a finding about determinism, not a value to
change.

And on any Windows run:

- `test_audio` and `test_packedassets` **failed** on Windows (55 checks and 1) while a loose MP3 was decoded by Media
  Foundation. Since 30 December 2026 the engine decodes MP3 with `dr_mp3` on every platform, so **both should pass**; an MP3
  failure there is now a finding. Both passed on the laptop on 31 December (3179 and 142 checks).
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
- Work from `develop`. Put fixes on `local-fixes/<topic>` branches and reports on the `local-verification-*` branches the
  rows name, made from `develop`; push them and tell the owner. They are merged into `develop` and then deleted. A shader
  batch lands on `develop` by its handoff (the steps marked LAND and BEFORE PUSHING): pull first, never force.
- Do not push to `main`, tag, open a pull request, or change either game's engine pin. Do not edit a game's repository
  beyond what a row says.
- Commits follow the queue's Phase 0 rules.

## Reporting

Write each handoff's Outcome as the queue says (Phase 15 closes them). The Round A, Wave 6 and Backlog rows have no
handoff: each of those headings in the queue says where their results go. For each failure give the row, the command, what
was expected, what you got and the machine, so that a cloud session can act on it without your screen.

## Decisions waiting for the owner

The queue's Section 5 lists them. Also: whether to build HK4 (the plan says defer) and HK16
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

# Local verification handoff: the present mode, the frame limiter and the cursor (S9), 28 November 2026

**Read this first if you are the agent asked to verify S9 on the owner's laptops.**
It says what S9 is, what the cloud session has and has not checked, and what to run, in order, with the result each step
should give *written down before it runs*. It is the eleventh document of this kind, after
[2026-11-11-local-verification-handoff.md](2026-11-11-local-verification-handoff.md),
[2026-11-28-e0-local-handoff.md](2026-11-28-e0-local-handoff.md) and the per-card handoffs beside it, and it points back to
them for what they already say (the rules, the machine record, the Smart App Control and `pwsh` surprises, absolute
screenshot paths) instead of repeating it. Read the Rules of the E0 handoff once.

The work is the "Both laptops" and "Eyes" legs of the verification of card [S9](2026-11-27-plan/cards/S9.md) in the
[detailed plan](2026-11-27-detailed-plan.md) (the card's step 10 is this document), and the tracker row for S9 stays
"in review" until this document's Outcome is in. The branch is `integrate/wave0a`, which carries X2, F8, F13, S4, S6, S7,
S8, S22a, S28 and F3 beneath it. **The code to verify is the commit named in the tracker's S9 row** (the S9 commits, in
order: `cbac137` the pure decisions, `421711e` the swapchain, the second latch, `FrameLimiter` and `PreciseSleep`,
`bdff8af` the app's wiring, `5fb8ad0` the cursor diagnostic, `f657f27` the cursor fix, `2b426de` Confined, script ABI 14.4
and `--cursor-mode`, `7e255a3` the documents, and `7c2e640`, the closing commit: the validation probes, the review pass, this file; the commits after it are named in the tracker's S9
row). The two cursor commits are SEPARATE on purpose (the diagnostic, then the fix) but are **not runnable as a pair**: `--cursor-mode`,
the only way to ask a packaged game for a Hidden pointer, arrived with Confined in `2b426de`, after both, so on `5fb8ad0` and `f657f27`
the flag is "unrecognised option" and exits 1. Step 7 gets the same pair from the head by commenting out one line. Nothing has been
pushed to `main`, no tag exists, no game has moved its pin.

**What is NOT in this card, on purpose:** a script-ABI call for the present mode or the limit (the card gives scripts only
the Confined constant); a blank custom cursor to hide a confined pointer (GLFW cannot hide a captured one, and a game that
draws its own cursor needs a custom cursor, which is unscheduled); the window title, size limits and icon (nothing in either
game asks); multi-touch verification (a phone job in the game repositories).

Like the other records in this directory it is a dated snapshot: do not edit the sections above [Outcome](#outcome) to match
what you find. Append to Outcome, on a new branch, `local-verification-s9`, and not to `main`.

## Rules

1. **A failing check is a finding, not an obstacle.** Do not weaken a test, widen a tolerance, delete an assertion, mark
   something Skipped or re-record anything. Two numbers below are guesses until you report (the guard's 0.3 ms floor and the
   3 percent bound): the first sitting records the real ones and the owner may adjust them; you do not.
2. **The expectation for every step is written down before it runs.** A result that differs from it is reported, not
   explained away.
3. **Commits are the owner's:** author and committer `IvanCvetanovic <icvetanovic99@gmail.com>`. Do not push to `main`, do
   not tag, do not bump a game's engine pin, do not edit a game's `CLAUDE.md` or `DEVLOG.md`.
4. **Run each executable once** where Smart App Control may refuse it (E0 handoff, Rule 4). `Not Run` is the machine.
5. **Record the machine** as in Rule 6 of the E0 handoff, for each laptop, and add the validation layer version, the
   Windows build (the high-resolution timer needs 10 version 1803 or later), the power plan and whether the laptop is on
   battery (a laptop on battery coarsens timers and clocks differently).
6. **Run from a terminal, not a double-click** (the console rule in `AGENTS.md`), and from the repository root.
7. **No `.spv` changed.** `git status -- assets/shaders` is empty after every build.

## What S9 is

Three things, all opt-in, with today's behaviour as every default, plus one fix.

- **A present mode a game can choose and change while it runs.** `Auto` (today: Mailbox where the surface offers it, else
  FIFO), `Vsync`, `Adaptive`, `Uncapped`, through `--present`, `GameManifest::presentPreference` and
  `WindowControl::SetPresentPreference`; the swapchain logs every mode the surface offers and the one it used (and says when
  it fell back); a change rebuilds the swapchain ONCE by the path a resize takes, and a request equal to what is in force
  costs nothing.
- **A frame limiter,** 15 to 1000 Hz or none: a precise sleep to a calibrated guard before the deadline and a short yielding
  spin to it, at the END of every iteration (never inside a tick), with its own sleep taken off the delta
  `DynamicResolution` reads. `--max-fps`, `GameManifest::frameRateLimit`, `WindowControl::SetFrameRateLimit`. A `--frames` run
  that had a limit prints one line:
  `Frame limit 60 Hz: 601 frames in 10.096 s from the first frame to the last, mean 16.826 ms, calibration 0.32 ms, spinning no`.
  **The Windows half of `PreciseSleep` (a high-resolution waitable timer: `CreateWaitableTimerExW`,
  `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`, `TIMER_ALL_ACCESS`, `SetWaitableTimer` with a negative relative due time in 100 ns
  units) was written from memory of the documentation and has NEVER been compiled or run**, here or on CI. Step 1 is its first
  compile.
- **`CursorMode::Confined`,** the visible pointer fenced in the window (GLFW's `CURSOR_CAPTURED`), `--cursor-mode`, and
  `SUPERSONIC_CURSOR_CONFINED` in script ABI 14.4 (the table of minors moved down by one).
- **The fix:** ImGui's GLFW backend wrote `GLFW_CURSOR_NORMAL` over every cursor mode but a locked one, every frame, so a Hidden
  pointer was undone within the frame it was applied and a Confined one would have been released at once. By a reading of the
  source and, on X11 under Xvfb, by a measurement (below). The engine now owns the pointer's shape whenever the mode is not
  Normal (ImGui is told not to write it).

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe 25.2.8 (Vulkan 1.4.318, a software device) under
Xvfb, two jobs on a shared 4-CPU box. Numbers are from the closing commit, except where the review pass (`21da7a8`, 29 November) is named.

- **Build:** every target, `-Wall -Wextra -Werror`: no warning, no error. **All 78 ctest entries pass** (76 suites, `test_reporttext`
  and `test_shaderlock`) under `xvfb-run -a` with `SUPERSONIC_REQUIRE_DEVICE=1`; the suite count is unchanged, since every test
  went into an existing suite. Clang 18.1.3 (libstdc++): the nine changed engine files and the six changed suites compile under
  `-Werror` with no warning (not linked, not run: S8's Clang legs are the ones that ran).
- **Check counts** (at the review pass; the closing commit's were `test_gameruntime` 4028 and `test_launchoptions` 349, the rest unchanged): `test_gameruntime` 4065,
  `test_launchoptions` 6343 (a full-scan comparison of the `--present` switch frame over every run length and cadence, about 6,000 checks), `test_input` 215, `test_scripts` 96, `test_scriptabi` 494,
  `test_hotreload` 50 (against the 14.4 sample plugin), `test_camera` 56, `test_determinism` 242 and `test_replay` 377 (both
  unedited), `test_device` 87, `test_gpupass` 492 (493 with the validation layers loaded, `validation: active, 0 error(s)
  reported`, plain and with `VK_LAYER_VALIDATE_SYNC=1`).
- **Failing first, each:** `core/FramePacer.hpp`, `core/FrameLimiter.hpp`, `WindowControl::PendingPresent`, `LaunchOptions::maxFps`,
  `InputPolling::CursorModeOverrides`, `Input::CursorShapeIsEngineOwned` and `CursorMode::Confined` did not exist, so the new
  cases did not compile. Mutants, each reverted: the pacer's drift, a burst after a hitch, a sleep not taken off the delta, a
  guard capped at 4 ms, a first call that waits; the limiter with no final spin, and a sleep that returns early.
- **`tools/check.sh validation`, end to end, exit 0,** with its new S9 probes: `--present` for `auto,vsync`, `vsync,uncapped`,
  `uncapped,adaptive` and `adaptive,auto`, plain and with synchronization validation, each held to exactly one more `Swapchain
  recreated` line than a control run without the switch, every one of the 13 captures `--screenshot-every 5` owes still
  written and the clean-exit line; and `--max-fps 15` over 31 frames, a span of 2.000 s. The probes can fail: a switch to what
  is in force makes 0 extra rebuilds, and 31 frames at 30 Hz span 1.007 s. The four existing controls hold. **Re-run at the review pass,
  exit 0, with one more probe:** a packaged WINDOWED game (Xvfb focuses it) started with `--cursor-mode hidden` and then `confined` for 60
  frames must log the request, take hold (`Cursor hidden (asked for hidden)`) and never find the mode changed behind the engine's back,
  with a control run without the flag that logs none of it. It can fail, each shown by a mutant of the app: the one
  `ApplyCursorShapeOwnership` call commented out (58 changes in 60 frames), the `Input::SetCursorMode` line removed (the mode never
  takes hold), and the whole `--cursor-mode` block disabled (no request line). Before it, deleting either app-level cursor line failed
  no suite and no step.
- **The present switch on this box:** `--hidden --fixed-step --frames 60 --present auto,vsync` exits 0 with one extra rebuild, the
  switch at frame 20 (21 beside `--screenshot-every 5`). lavapipe's surface offers all four modes, so each preference builds a
  different mode (`test_gpupass` asserts it against the pure rule), and both world-shape pipelines (S22a) draw on the rebuilt
  swapchain.
- **The limiter on this box** (`sleep_for`, a shared 4-CPU machine, no `--fixed-step`, 601 frames, a window of 640x360): 30 Hz in
  20.141 s (mean 33.569 ms), 60 Hz in 10.096 s (16.826 ms), 144 Hz in 7.169 s (11.948 ms: this box cannot draw that scene in
  6.9 ms, so only the lower bound, 4.167 s, is meaningful there); 31 frames at 15 Hz in 2.000 s. Calibration here: median
  overshoot 0.10 ms, guard 0.32 ms, not spinning.
- **Nothing the defaults draw or compute moved:** `tools/fixtures.py check` reports all 11 pictures equal to the baseline
  recorded for this device at `684c255`; the replay round trip on `MainScene`, `TimeStutter`, `RandomWalk` and `SignalDemo` is
  pinned to its recorded checkpoints and unmoved (`--expect-checkpoints`), with the corrupted checkpoint caught; and the picture of
  `MainScene` with `--max-fps 120 --present vsync` under `--fixed-step` is byte for byte the picture without them.
- **At the review pass (`21da7a8`):** all 78 ctest entries pass again (`SUPERSONIC_REQUIRE_DEVICE=1` under `xvfb-run -a`); `tools/check.sh docs` is clean;
  `tools/check.sh validation` ends with exit 0 (the new cursor probe above included); `tools/check.sh replay` ends with exit 0, with
  `MainScene`, `TimeStutter` and `RandomWalk` at their pinned checkpoints UNMOVED, the stall, hold and seed probes passing, and the corrupted
  checkpoint caught each time; `git status -- assets/shaders` is empty. ASan, UBSan and LSan (`build-check/asan`, the same options as
  `tools/check.sh asan`) over `test_gameruntime`, `test_launchoptions` and `test_scripts`, the three suites the review pass changed or whose
  code it touches: clean. `tools/fixtures.py check` and `tools/check.sh asan` over every suite were NOT re-run (the review pass changed no
  shader, pass or picture path; the last full runs of both are the closing commit's).
- **THE CURSOR FINDING, measured on X11** (the card said the cloud could not see it: a window with no focus keeps the effective
  mode at Normal; but Xvfb with no window manager focuses a windowed packaged game). A packaged game (`game.manifest` beside a
  copy of the engine, run from the repository), `--frames 600 --windowed --window 640x360 --scene assets/scenes/MainScene.scene
  --cursor-mode hidden`, **on the head, built twice**: with the one call that tells ImGui to leave the shape alone commented out (which
  is what `5fb8ad0` did on the cursor path: the diagnostic, no claim; it is NOT that commit's binary, which has no `--cursor-mode`) the
  engine found the window's cursor mode changed behind its back **598 times** and logged the warning once; with the call in place (what
  `f657f27` and every commit after it do) **0 times**, and the same for `confined`. `test_gpupass` holds the same two facts against the real ImGui backend on its hidden window: a Hidden window
  holds Normal after one ImGui frame, and Hidden after five once the engine owns the shape. So ImGui does override Hidden on
  X11, and what is left for you is whether the OS pointer on Windows agrees (step 7).
- **ASan, UBSan and LSan** (RelWithDebInfo, `-D_GLIBCXX_ASSERTIONS`, `build-check/asan`, only the suites S9 touches or builds on):
  `test_gameruntime`, `test_launchoptions`, `test_input`, `test_scripts`, `test_scriptabi`, `test_hotreload`, `test_determinism`, `test_replay` and
  `test_camera` pass with no report; `test_gpupass` passes (492 checks) and LeakSanitizer reports exactly the 112 bytes in 2 indirect allocations that
  Mesa 25.2.8 leaks on this box and the unmodified base commit shows too (not suppressed, not worse). `tools/check.sh asan` itself was not run.

What that does **not** reach: MSVC; a real swapchain (lavapipe offers all four modes, Immediate, Mailbox, Fifo and
FifoRelaxed, and rebuilds fine, which says nothing about what a mode does on a laptop panel: tearing, pacing, the compositor);
any timer that is not Linux's `sleep_for`; the OS pointer on Windows (what GLFW's captured mode does there, and whether the
visible arrow is hidden); Wayland, macOS, Android and iOS (the limiter sleeps the platform's main thread on all of them and
nothing here ran there); both games' suites.

## Steps

Each step: **Do**, **Expect** (written before it ran), and **If it differs**. `R` is the repository root; the validation tree
is `build-check/validation` (`tools/check.sh validation` builds it; on Windows build the engine and the device suites with
`-DSUPERSONIC_ENABLE_VALIDATION=ON` by hand).

### 1. MSVC: the first compile of `PreciseSleep`

**Do.** Release and Debug, `SUPERSONIC_WERROR=ON` (`/W4 /WX`), every target. Then
`ctest --test-dir build -C Release --output-on-failure` and the same in Debug.

**Expect.** No warning and no error; **`src/platform/PreciseSleep.cpp` compiles on the first try** (the one file this card
could not compile). All 78 ctest entries pass (76 suites, `test_reporttext` if a JDK is found, `test_shaderlock`),
`test_gpupass` and `test_device` run (not Skipped) with `SUPERSONIC_REQUIRE_DEVICE=1`. `test_gameruntime`'s real-clock case
`testTheRealSleepNeverReturnsEarlyAndTheRealLimiterHoldsItsRate` passes and prints a `recorded, not asserted:` line: copy it
into the Outcome.

**If it differs.** A compile error in `PreciseSleep.cpp` is the finding to report first (the exact text and line): it is
probably a header spelling (`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` is defined by the file itself if the SDK lacks it;
`TIMER_ALL_ACCESS` is not). A lower-bound failure (a sleep that returned more than 0.1 ms early) is a finding about the
timer, not a tolerance to widen.

### 2. (a) The modes each laptop offers

**Do.** On each laptop: `SupersonicEngine --hidden --fixed-step --frames 5 > a.log` and read the `Present modes offered:` line.

**Expect.** One line like `Present modes offered: Immediate, Mailbox, Fifo, FifoRelaxed. Asked auto, using Mailbox.` followed
by the line the engine has always written (`Present Mode: Mailbox (Triple Buffering)` or `Present Mode: FIFO (V-Sync
Fallback)`). **Auto must be Mailbox when Mailbox is listed and FIFO when it is not**: the Radeon 780M chose FIFO in Magic
Portals' own log, so expect `using Fifo` there; the RTX 3060 Laptop's list is not recorded anywhere and is the thing this
step records. FIFO is always in the list.

**If it differs.** A list without Fifo, or Auto choosing a mode that is not the rule's, is a bug in the choice (the pure
function is `ChoosePresentMode`, held for every subset in `test_gameruntime`): report the list.

### 3. (b) Every preference under the layers, with synchronization validation

**Do.** In the validation tree, for p in `auto vsync adaptive uncapped`:
`VK_LAYER_VALIDATE_SYNC=1 SupersonicEngine --hidden --fixed-step --frames 60 --present p --scene assets/scenes/AllPasses.scene`.
PowerShell: `$env:VK_LAYER_VALIDATE_SYNC = "1"; foreach ($p in "auto","vsync","adaptive","uncapped") { .\SupersonicEngine.exe --hidden
--fixed-step --frames 60 --present $p --scene assets/scenes/AllPasses.scene *>&1 | Tee-Object "pm_$p.log" }; Remove-Item Env:VK_LAYER_VALIDATE_SYNC`
(from the repository root, with the validation tree's executable; read each log for the mode line and the clean-exit line).

**Expect.** Exit 0, `[Engine] Clean exit with validation active.`, **0 validation messages**, and the mode in force logged:
`vsync` is Fifo; `adaptive` is FifoRelaxed if listed else Fifo (the line then says "the fallback"); `uncapped` is Immediate if
listed, else Mailbox, else Fifo (the fallback is named); `auto` as in step 2. Each of the four is also what
`ChoosePresentMode` gives for the list in step 2.

**If it differs.** A validation message is a finding; copy it whole. A mode that is not the rule's is a bug in the swapchain's
mapping (`VulkanSwapchain.cpp`'s `ToEngineMode`).

### 4. (c) The mid-run switch

**Do.** In the validation tree, with and without `VK_LAYER_VALIDATE_SYNC=1`: `--frames 120 --fixed-step --hidden
--present vsync,uncapped` and `--present uncapped,vsync`. Also `tools/check.sh validation` (or its `--present` block) on a Linux or macOS machine, which is
where AGENTS.md says `check.sh` runs; on Windows count by hand,
`(Select-String -Path run.log -Pattern 'Swapchain recreated').Count` for the switch run against the same for a `--present vsync` control, and
list the stamped files (`(Get-ChildItem shot_f*.png).Count`).

**Expect.** Exactly **one** more `Swapchain recreated for window size` line than a control run with `--present vsync` alone, 0
validation messages, the clean-exit line, and `--present: switching to uncapped at frame 40 of 120.` (the first frame at or
after a third of the run that owes no capture and is not frame 60, the half-way self-check). With `--screenshot x.png
--screenshot-every 5` frame 40 owes a capture, so the switch moves to frame 41, and every owed file is still written (24
stamped and the final one: 25 for 120 frames at 5).

`--present a,b` with `--screenshot-every 1` (a capture on every frame, so no frame for the switch) is **refused** by the parser, naming both
flags: that is the intended result of a review pass, not a failure.

**If it differs.** Two rebuilds, or none, is a bug in the request or the switch (`SupersonicApp::applyPresentRequests`).

### 5. (d) The limiter at 30, 60 and 144 Hz, windowed and hidden

**Do.** The trivial scene (the default one the engine opens with, no `--scene`), no `--fixed-step`:
`--frames 601 --window 640x360 --max-fps N` for N in 30, 60, 144, **windowed** (`--windowed`, from a terminal) and with
`--hidden`. Read the `Frame limit N Hz:` line. Also `--hidden --window 320x180 --frames 31 --max-fps 15`.

**Expect.** Asserted (the first sitting may adjust the upper bounds, never the lower):

| N | span (601 frames) at least | mean frame at most (scene work well below the interval) |
|---|---|---|
| 15 (31 frames) | 2.000 s minus 1 ms | 66.67 ms |
| 30 | 20.000 s minus 1 ms | 34.33 ms (3 percent over 33.33) |
| 60 | 10.000 s minus 1 ms | 17.17 ms (3 percent over 16.67) |
| 144 | 4.1667 s minus 1 ms | 7.29 ms (5 percent over 6.944) |

The lower bound is a property: a sleep may overshoot and may not undershoot, because the final spin compares with the
pacer's own clock. **Recorded, not asserted:** the calibration (the `Frame limit calibration:` line: the median overshoot of
eight 1 ms sleeps, the guard), whether `spinning yes` appeared (it must NOT on a Windows 10 1803+ machine with the
high-resolution timer; on the stock tick it is the designed fallback, and a one-line warning), the achieved rate, the
CPU use of the process (Task Manager or `Get-Process`: a spin costs a core for its slice), and for the hidden runs whether
they are coarser than the windowed ones (Windows 11 may coarsen the timer of an invisible window's process: a finding, not a
failure). On the cloud box (`sleep_for`, shared CPUs): 30 Hz 20.141 s, 60 Hz 10.096 s, 15 Hz 31 frames 2.000 s; 144 Hz was
not reachable (a software rasteriser draws this scene in about 12 ms).

**If it differs.** A span below the lower bound is the real failure (an undershoot): report the calibration and whether
`spinning` was on. A mean above the bound with a calibration of several milliseconds is the stock Windows tick: the guard
should then exceed 0.9 of the interval and `spinning yes` should be logged (at 144 Hz, interval 6.9 ms, an overshoot of about
1.4 ms already does that: the designed fallback; record it).

### 6. (e) An unlimited run, GPU utilisation noted

**Do.** One run, no limit, on the trivial scene at `--window 640x360`, windowed, for about 20 seconds with a GPU monitor open
(Task Manager's GPU tab, or `nvidia-smi dmon`), under Auto and then under `--present vsync`.

**Expect.** Recorded only: the GPU utilisation under each, and the frame rate (the perf readout if the game turns it on, or
`--frames 600` and the wall time). It answers whether Auto's Mailbox default costs anything on a trivial 2D scene (Mailbox
draws as fast as it can; Vsync waits for the display).

### 7. (f0) THE CURSOR BASELINE PAIR: is the ImGui override real?

**This is the step that decides whether a Hidden pointer has ever worked on desktop.** Read from source it never has: the
vendored ImGui GLFW backend writes `GLFW_CURSOR_NORMAL` every frame. Penumbra's own port note says its hidden pointer was
checked by hand, which disagrees. The cloud MEASURED it on X11 (below); Windows is yours.

**Do.** Two builds of the SAME commit, the head (the code to verify), on the same machine, differing in one line. The commits `5fb8ad0`
(the diagnostic: it counts and puts the mode back) and `f657f27` (the fix) are the two behaviours, but they cannot be run as a pair:
`--cursor-mode`, the only way to ask a packaged game for a Hidden pointer, does not exist on either (it arrived in `2b426de`, with
Confined; on both the parser answers "unrecognised option" and the run exits 1), and nothing else at those commits asks for one. The head
as built is `f657f27`'s behaviour on the cursor path; the head with the single call below commented out is `5fb8ad0`'s. (The cloud's first 598 and 0 were
measured on the head with the claim removed, not on those two commits. The review pass repeated it with exactly the patch below, built and run
as in step 3: 600 frames, `--cursor-mode hidden` and `confined`, `SupersonicEngine-noclaim` 598 changes behind the engine's back for each,
`SupersonicEngine-claim` 0 for each.)

1. Build the head as it is: the claim is in force. Keep the executable as `SupersonicEngine-claim`.
2. In `src/core/SupersonicApp.cpp` comment out the one call `ApplyCursorShapeOwnership(ImGui::GetIO());` (it is in `Run()`, just
   above `m_renderer->NewImGuiFrame();`), by hand or with this patch, which `git apply --check` accepts on the head (add
   `--ignore-whitespace` if the checkout has CRLF line endings). Build, keep the executable as `SupersonicEngine-noclaim`, and put the
   file back with `git checkout -- src/core/SupersonicApp.cpp`. Do not commit it.

```diff
--- a/src/core/SupersonicApp.cpp
+++ b/src/core/SupersonicApp.cpp
@@ -1973,7 +1973,7 @@ void SupersonicApp::Run() {
 
         // Whose pointer shape this is, before ImGui's backend can write it: NewFrame ends in a write of the cursor mode that, for
         // any mode but a locked pointer, is Normal. While the engine owns the mode (anything but Normal) ImGui is told to leave it.
-        ApplyCursorShapeOwnership(ImGui::GetIO());
+        // ApplyCursorShapeOwnership(ImGui::GetIO());
 
         // NewFrame computes WantCaptureMouse/Keyboard for THIS frame, which is
         // what lets the camera know whether the UI owns the input. Running the
```

3. Run each as a **packaged game, windowed, with the window focused for the whole run** (a hidden or unfocused window never has the
   pointer, and the engine then asks for nothing). A packaged game is a copy of the executable beside a `game.manifest`, run from the
   repository root so that it finds `assets/`:

```
# bash, once per executable (SupersonicEngine-claim, then SupersonicEngine-noclaim):
mkdir probe && cp SupersonicEngine-claim probe/SupersonicEngine && echo '{"Game": true, "Title": "s9 cursor probe"}' > probe/game.manifest
probe/SupersonicEngine --frames 600 --windowed --window 640x360 --scene assets/scenes/MainScene.scene --cursor-mode hidden 2>&1 | tee claim.log
# PowerShell, from the repository root:
New-Item -ItemType Directory probe; Copy-Item SupersonicEngine-claim.exe probe\SupersonicEngine.exe
Set-Content probe\game.manifest '{"Game": true, "Title": "s9 cursor probe"}'
.\probe\SupersonicEngine.exe --frames 600 --windowed --window 640x360 --scene assets/scenes/MainScene.scene --cursor-mode hidden *>&1 | Tee-Object claim.log
```

   Count the `The cursor mode was changed behind the engine's back` lines (`grep -c` or `(Select-String ... ).Count`; the WARN is
   written once, and the total the run prints at the end says `... 598 time(s) this run`). While it runs, move the pointer over the
   picture and look at it. Then do the same with `SupersonicEngine-noclaim`.

**Expect.** `SupersonicEngine-noclaim`: the WARN line once and a total near 598 (every iteration but the first); the pointer visibly
flickers or stays visible. `SupersonicEngine-claim`: no WARN line and no total, and the pointer is **hidden** over the picture. That is
what X11 gave in the cloud (598 and 0, for Hidden and for Confined). **If Penumbra's hand check was right and Windows differs,** both
builds print nothing and the pointer hides on both: report it, because the finding is then X11-only and the UPGRADING entry ("a Hidden
pointer starts to hide on desktop") changes.

**If it differs.** Anything else (a count of a few, or the claim build counting) is a second writer of the cursor mode that the card does
not know about: report the count and which build.

### 8. (f1) `--cursor-mode confined`, by hand

**Do.** The same packaged folder with `SupersonicEngine-claim` (the head as built), `--cursor-mode confined`, windowed, no `--frames`.
`Confined` does not exist on `f657f27`, so there is no run on "the fix commit". As the control of step 7's fix, run
`SupersonicEngine-noclaim` the same way.

**Expect.** With `SupersonicEngine-claim`: the pointer stays **visible**; it stops at the client area's edge and cannot reach the title
bar or leave the window; Alt-Tab frees it; a click back into the window fences it again (GLFW re-captures on focus by itself on Win32); a
Windows Snap or a drag of the title bar is not possible while it is fenced; **60 frames after applying the mode it is still in
force** and the log has zero `behind the engine's back` lines (the cloud's 600 frames: 0). With `SupersonicEngine-noclaim` the fence is
released within the frame and the log counts it (the cloud: 598 in 600). In the EDITOR (no manifest, the claim build):
`SupersonicEngine --scene assets/scenes/MainScene.scene --cursor-mode confined`, the pointer is fenced only while the viewport
is focused during Play, and the editor's Escape still releases it (the host's latch), and clicking the viewport re-fences it.

**If it differs.** A pointer that escapes within a frame with the claim build is the ImGui override not held back (the one call is not in
force: check the build); a fence that does not return after Alt-Tab is a finding about GLFW's Win32 capture (record the Windows build).

### 9. (f2) `--present uncapped`, for tearing (eyes)

**Do.** One person, windowed and then `--fullscreen`, on each laptop: `--scene assets/scenes/MainScene.scene --present uncapped`
(something that moves across the screen), then `--present vsync`.

**Expect.** Recorded only: whether `uncapped` tears on that panel (the Windows compositor may hide it in windowed mode) and that
`vsync` does not. The engine can report the mode in force, not whether tearing happens; the answer decides what a settings row
is called.

### 10. (f3) Minimise during a present switch

**Do.** `--frames 3600 --present vsync,uncapped --scene assets/scenes/MainScene.scene` (windowed). Minimise the window around
frame 1200 (about the switch, at frame 1200) and restore it a few seconds later.

**Expect.** Recorded only: the card says a request made while the window is minimised is applied on restore, and the loop
stalls in `RecreateSwapchain`'s event wait meanwhile, exactly as a resize to 0x0 does today. Whether frames count while
minimised is unverified: record whether the run ends at 3600 frames and how long the stall was.

### 11. Both games, and the pictures and the replay

**Do.** Penumbra (pin `1a05128`) `test_pn_all`, especially `test_pn_render_hud` (StandInWindow) and `test_pn_render_input`; Magic
Portals (pin `1fc77be`) `test_mp_desktop` and `test_mp_routes`; each at its own pin first, then with this engine.
`tools/check.sh replay` (every checkpoint pinned) and `tools/fixtures.py check` against each laptop's baseline.

On Windows `check.sh` does not run (AGENTS.md: a Linux or macOS machine), so the replay is its PowerShell form, one run per scene, from
the repository root, with the checkpoints `check.sh replay` pins (`-ExpectCheckpoints` is the script's parameter for them):

```
pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints 0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0
pwsh tools/verify-replay.ps1 -Config Release -Scene assets/scenes/TimeStutter.scene -ExpectCheckpoints 0:6b1ecbde79b924fa,60:2b227727a80e7ed2,105:ca98dbe68e95102f
pwsh tools/verify-replay.ps1 -Config Release -Scene assets/scenes/RandomWalk.scene -ExpectCheckpoints 0:f465c7a6937e3500,60:90f318ef7d4b0dbe,120:9aeeb8985b0e3984,180:aaa6b04ec8e48823
```

(a replay hash is the same on every machine: it is a property, so these are the values the cloud pinned; a value that differs on a laptop
is a determinism finding, never a number to re-pin). `tools/fixtures.py` runs under `python` or `python3` on either system, but its `check`
needs a baseline for the selected GPU, and the only one committed is llvmpipe's: on a laptop it says `NOT CHECKED` and exits 77, which is a
skip and not a pass. So record first, at `684c255` (the commit before S9) in a separate checkout, with
`python tools/fixtures.py record --require-validation --exe <validation-tree engine>`, then `check` at the head; if card F13's own
laptop `record` step has been done already, `check` at the head is enough.

**Expect.** Nothing moves: no hash, replay, picture or tick (every default is today's). Their `WindowControl` stand-ins still
compile (the new members are non-virtual). Neither game sets a present preference, a limit or a cursor mode; Penumbra's
`SetCursorVisible` every frame (`game/PenumbraLayer.cpp:1385`: Hidden during the intro splash, then wherever its scripts hide the
pointer) is the one call that changes behaviour on desktop IF step 7 finds the override real, so look at the pointer during the splash
first: its suites do not draw a window, so no suite sees it.

### 12. Script ABI 14.4 on Windows

**Do.** Build `GameScripts` from this commit, and one from the commit before S9 (`684c255`, 14.3). Run the engine from this
commit with each under `test_hotreload`'s way of loading or by hand.

**Expect.** The 14.4 plugin loads; the 14.3 plugin **also** loads (a lower minor is accepted); a plugin built from this commit
is refused by the engine at `684c255` naming both versions.

## Owner decisions this card asked, and what the code chose

None of these is for the local agent to decide; each was taken by the card's default (or, for the first, by the cloud session because the
card's table of minors gave S9 no row) so that the work could land, and the owner may reverse any of them.

1. **Script ABI 14.4 is a MINOR although it changes what an existing call may answer.** `cursorMode` can now answer 3 (Confined); the header's
   own rule files a changed answer under a major, which would refuse every plugin. Taken as a minor with a documented reading (an answer other
   than 0 is "not free"), named as the one exception beside the rule in `ScriptPluginApi.h`. The alternative: the engine remembers the loaded
   plugin's minor and answers NORMAL for Confined to a plugin built before 14.4. **Open.**
2. The guard rule's floor (0.3 ms), factor (1.25), addend (0.2 ms) and the spin line (0.9 of the interval), and the 3 and 5 percent upper
   bounds of step 5, are guesses until step 1 and 5 report. The first sitting records the real ones.
3. A floor of 15 Hz for `--max-fps` and `SetFrameRateLimit` (10 Hz sits exactly on the simulation's 0.10 s clamp). Default: yes.
4. A game's own limit is ignored under `--fixed-step` and a command-line `--max-fps` is honoured, so capture sweeps stay fast. Default: as
   stated; held by `test_gameruntime`'s start-rules case.
5. The limiter is honoured on Android and iOS (a game that asks has decided), untested there. The alternative: ignore it there with one line.
6. The default present preference stays Auto (Mailbox else Fifo) and never moves to Vsync until step 6 shows what an uncapped Mailbox loop
   costs a trivial 2D scene; a game opts in per game.
7. `--cursor-mode` is an initial request, not a pin: a game's or a script's later request wins (the sample `MouseLookScript` re-asks Locked
   every frame).
8. Neither live game gets a VSync or frame-limit options row from S9 (game work outside the engine plan).
9. No script-ABI call for the present mode or the limit; no blank custom cursor to hide a confined pointer; no window title, size limits or
   icon; multi-touch verification is a phone job in the game repositories.

## What changed, for the ledger

The UPGRADING entries S9 wrote, newest first: "S9 review pass: `--present a,b` beside a capture on every frame is refused, ..." (`21da7a8`);
"`CursorMode::Confined`, the visible pointer fenced in the window; `SUPERSONIC_CURSOR_CONFINED` and script ABI 14.4; `--cursor-mode`"
(`2b426de`); "The engine owns the pointer's shape whenever its mode is not Normal" (`f657f27`); "The engine asks the window what cursor mode it
holds, and counts, says and corrects it when something else changed it" (`5fb8ad0`); "The present mode and the frame limit, part two (the
wiring)" (`bdff8af`); and "..., part one (the API underneath)" (`421711e`, `cbac137`).

## Known and unknown

- The guard's floor (0.3 ms), the 1.25 factor, the 0.2 ms and the 0.9 spin line are guesses; the 3 and 5 percent bounds too.
- Calibration costs about 10 ms once on a machine that sleeps well and up to 130 ms on the stock Windows tick, at the first
  limited frame.
- A limit sleeps the platform's main thread: Android, iOS and macOS were never run with one.
- X11, Wayland and macOS capture behaviour was not read beyond what ran under Xvfb (an X11 window with no window manager).
- `AndroidInputPolling.cpp` and `IOSInputPolling.cpp` gained a one-line `CursorModeOverrides()` (returns 0) and were not
  compiled.

## How to report

Append **Outcome** below on `local-verification-s9`: per step passed, failed or not run with the exact numbers, surprises
first; the two laptops' mode lists, calibrations and spin flags in one table; and for step 7 the two counts side by side.

## Outcome

(empty until the local run)

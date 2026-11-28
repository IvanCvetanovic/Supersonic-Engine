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
and `--cursor-mode`, `7e255a3` the documents, and `7c2e640`, the closing commit: the validation probes, the review pass, this file). The two cursor commits are
SEPARATE on purpose, so that step F0 can run one and then the other. Nothing has been pushed to `main`, no tag exists, no
game has moved its pin.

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
Xvfb, two jobs on a shared 4-CPU box. Numbers are from the closing commit.

- **Build:** every target, `-Wall -Wextra -Werror`: no warning, no error. **All 78 ctest entries pass** (76 suites, `test_reporttext`
  and `test_shaderlock`) under `xvfb-run -a` with `SUPERSONIC_REQUIRE_DEVICE=1`; the suite count is unchanged, since every test
  went into an existing suite. Clang 18.1.3 (libstdc++): the nine changed engine files and the six changed suites compile under
  `-Werror` with no warning (not linked, not run: S8's Clang legs are the ones that ran).
- **Check counts:** `test_gameruntime` 4028, `test_launchoptions` 349, `test_input` 215, `test_scripts` 96, `test_scriptabi` 494,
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
  is in force makes 0 extra rebuilds, and 31 frames at 30 Hz span 1.007 s. The four existing controls hold.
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
- **THE CURSOR FINDING, measured on X11** (the card said the cloud could not see it: a window with no focus keeps the effective
  mode at Normal; but Xvfb with no window manager focuses a windowed packaged game). A packaged game (`game.manifest` beside a
  copy of the engine, run from the repository), `--frames 600 --windowed --window 640x360 --scene assets/scenes/MainScene.scene
  --cursor-mode hidden`: with the shape claim removed (the behaviour of commit `5fb8ad0`) the engine found the window's cursor mode
  changed behind its back **598 times** and logged the warning once; with the claim (`f657f27` and after) **0 times**, and the same
  for `confined`. `test_gpupass` holds the same two facts against the real ImGui backend on its hidden window: a Hidden window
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

**Expect.** Exit 0, `[Engine] Clean exit with validation active.`, **0 validation messages**, and the mode in force logged:
`vsync` is Fifo; `adaptive` is FifoRelaxed if listed else Fifo (the line then says "the fallback"); `uncapped` is Immediate if
listed, else Mailbox, else Fifo (the fallback is named); `auto` as in step 2. Each of the four is also what
`ChoosePresentMode` gives for the list in step 2.

**If it differs.** A validation message is a finding; copy it whole. A mode that is not the rule's is a bug in the swapchain's
mapping (`VulkanSwapchain.cpp`'s `ToEngineMode`).

### 4. (c) The mid-run switch

**Do.** In the validation tree, with and without `VK_LAYER_VALIDATE_SYNC=1`: `--frames 120 --fixed-step --hidden
--present vsync,uncapped` and `--present uncapped,vsync`. Also `tools/check.sh validation` (or its `--present` block).

**Expect.** Exactly **one** more `Swapchain recreated for window size` line than a control run with `--present vsync` alone, 0
validation messages, the clean-exit line, and `--present: switching to uncapped at frame 40 of 120.` (the first frame at or
after a third of the run that owes no capture and is not frame 60, the half-way self-check). With `--screenshot x.png
--screenshot-every 5` frame 40 owes a capture, so the switch moves to frame 41, and every owed file is still written (24
stamped and the final one: 25 for 120 frames at 5).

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

**Do.** Two builds of the same machine, the commit `5fb8ad0` (the diagnostic: it counts and puts the mode back) and the commit
`f657f27` (the fix). Run each as a **packaged game, windowed, with the window focused for the whole run** (a hidden or
unfocused window never has the pointer, and the engine then asks for nothing):

```
# a folder holding the engine, GameScripts.dll and a game.manifest containing:  {"Game": true, "Title": "s9 cursor probe"}
SupersonicEngine --frames 600 --windowed --window 640x360 --scene assets/scenes/MainScene.scene --cursor-mode hidden
```

run from the repository root (the folder's copy of the executable, launched with the repository as the working directory).
Count `The cursor mode was changed behind the engine's back` WARN lines (one per run) and read the total the run prints at the
end (`... 598 time(s) this run`). While it runs, move the pointer over the picture and look at it.

**Expect.** On `5fb8ad0`: the WARN line once and a total near 598 (every iteration but the first); the pointer visibly
flickers or stays visible. On `f657f27`: no WARN line and no total, and the pointer is **hidden** over the picture. That is
what X11 gave in the cloud (598 and 0, for Hidden and for Confined). **If Penumbra's hand check was right and Windows differs,**
both commits print nothing and the pointer hides on both: report it, because the finding is then X11-only and the card's
UPGRADING entry ("a Hidden pointer starts to hide on desktop") changes.

**If it differs.** Anything else (a count of a few, or the fix commit counting) is a second writer of the cursor mode that the
card does not know about: report the count and which commit.

### 8. (f1) `--cursor-mode confined`, by hand

**Do.** The same packaged folder, `--cursor-mode confined`, windowed, no `--frames`, on the fix commit and on the head.

**Expect.** The pointer stays **visible**; it stops at the client area's edge and cannot reach the title bar or leave the
window; Alt-Tab frees it; a click back into the window fences it again (GLFW re-captures on focus by itself on Win32); a
Windows Snap or a drag of the title bar is not possible while it is fenced; **60 frames after applying the mode it is still in
force** and the log has zero `behind the engine's back` lines (the cloud's 600 frames: 0). In the EDITOR (no manifest):
`SupersonicEngine --scene assets/scenes/MainScene.scene --cursor-mode confined`, the pointer is fenced only while the viewport
is focused during Play, and the editor's Escape still releases it (the host's latch), and clicking the viewport re-fences it.

**If it differs.** A pointer that escapes within a frame is the ImGui override (step 7's fix commit not in force); a fence that
does not return after Alt-Tab is a finding about GLFW's Win32 capture (record the Windows build).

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

**Expect.** Nothing moves: no hash, replay, picture or tick (every default is today's). Their `WindowControl` stand-ins still
compile (the new members are non-virtual). Neither game sets a present preference, a limit or a cursor mode; Penumbra's
`SetCursorVisible(false)` every frame is the one call that changes behaviour on desktop IF step 7 finds the override real: its
suites do not draw a window, so no suite sees it.

### 12. Script ABI 14.4 on Windows

**Do.** Build `GameScripts` from this commit, and one from the commit before S9 (`684c255`, 14.3). Run the engine from this
commit with each under `test_hotreload`'s way of loading or by hand.

**Expect.** The 14.4 plugin loads; the 14.3 plugin **also** loads (a lower minor is accepted); a plugin built from this commit
is refused by the engine at `684c255` naming both versions.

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

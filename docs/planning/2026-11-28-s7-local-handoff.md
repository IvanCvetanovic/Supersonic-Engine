# Local verification handoff: time control (S7), 28 November 2026

**Read this first if you are the agent asked to verify S7 on the owner's PC and laptops.**
It says what S7 changed, what the cloud session has and has not checked, and what to run, in order,
with the result each step should give written down *before* the run. It is the sixth document of this
kind (the others: [2026-11-11-local-verification-handoff.md](2026-11-11-local-verification-handoff.md),
[2026-11-28-e0-local-handoff.md](2026-11-28-e0-local-handoff.md),
[2026-11-28-f8-local-handoff.md](2026-11-28-f8-local-handoff.md),
[2026-11-28-s4-local-handoff.md](2026-11-28-s4-local-handoff.md),
[2026-11-28-s6-local-handoff.md](2026-11-28-s6-local-handoff.md)). Their Rules (the E0 handoff's six)
and recipes apply here unchanged and are not repeated: a failing check is a finding and never a number to
re-pin; a moved value in a game is the most important thing you can find; run each executable once (Smart
App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake
and SDK versions (the RTX laptop's are still unrecorded); report on a branch, not `main`.

The work is [card S7](2026-11-27-plan/cards/S7.md) of the [detailed plan](2026-11-27-detailed-plan.md): a
pacing dial (time scale, pause, hit-stop, a world hold, unscaled time) that changes how many ticks run per
second of real time and never what a tick does, the accumulator it acts on moved out of the app into a class a
suite can run, three script requests of it (ABI 14.2), a scene that makes a recording stutter, and a replay that
a per-frame pause has stopped now failing. It sits on branch `integrate/wave0a`, after X2, S4 and S6. **The code
to verify** is the tip of that branch at which this file exists. The commits:

| Commit | What |
|---|---|
| `5ebe5bb` | step 1: `TickPacer`, the accumulator behind the tick loop, held bit for bit against the old loop (kept verbatim in the new suite `test_timecontrol` as `LegacyTickPump`); `test_determinism`'s five `TickPump` tests now run over an adapter on the real class |
| `2b44b1c` | steps 2 to 4: `TimeControl` (scale, pause, hit-stop, the three rules), the pacer's rules (cap `ceil(5 * scale)`, the 25 ms extra-tick budget, a stop keeps a fraction of a tick, Step is one tick, the stall count), the app's wiring (world delta to animation and particles, input discards, the recorder skip, a scene load resets the dial) |
| `7868b1f` | steps 5 and 6: the world hold (a held tick skips physics, flipbooks, scripts and the contact tracker), `SimulationClock::heldTicks` and `WorldSeconds()`, the hold in the state hash, the editor's toolbar tags and time-scale slider |
| `fb73304` | steps 7 to 9: ABI 14.2 (the `timeControl` block), `TimeStutterScript` and `assets/scenes/TimeStutter.scene`, `ReplayStalled()`, `tests/replay_stall_host.cpp` and `tools/verify-replay-stall.sh` |
| `76ce048` | step 10: the commit hashes in the ledger headings, ARCHITECTURE, README and AGENTS, the card's as-built note, the tracker row, this file |
| `3db279d`, `7ae6e19` | the fix pass, after three reviews: a held tick delivers no events and keeps what is pending, and a layer reads a held contact pair as a Stay (`EventQueue::BeginTick(registry, held)`, `ContactTracker::HoldTick`); the toolbar slider takes a typed 16; `LaunchOptions::ReplayFailure` and `TickPacer::ReplayIsStalled`; `--expect-checkpoints` and a pinned `tools/check.sh replay`; pins for the cap's rounding, a Step through a hold, the pacer's pause flag and the unscaled delta; a property test with a control. UPGRADING's first entry is its account; `7ae6e19` is the Clang 18 fix and the hold probe (`tools/verify-hold-probe.sh`); a records commit follows them |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the
other records in this directory this is a dated snapshot: append your results to the Outcome at the foot,
on a branch (`local-verification-s7`), and do not edit the sections above it.

## What S7 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has five entries and a summary (headings: "S7 fix pass: a hold's events and
contacts, ..." which is the account of what the three reviews changed and comes first, "Time control (S7), in one place:
what a game does and what moves", "Script ABI 14.2: the time block, and a stalled replay now fails", "The world
hold, a held clock and the editor's time controls", "TimeControl: time scale, pause, hit-stop, and the pacer's
rules", "TickPacer: the tick loop's accumulator is a class"). In short:

- **The dial.** `TimeControl::Get(registry)`: `SetScale` (0 to 16), `SetPaused`, `RequestHitStop(seconds)` (real
  time, the longer wins), `SetWorldHeld(bool)` (indefinite) and `RequestWorldHold(ticks)` (counted). It changes how
  many ticks run per second and never what a tick does; nothing about it is recorded or hashed except the hold.
- **Three rules, enforced.** A hold is accepted only inside a tick. A pause, and a scale below 1/16, asked for
  inside a tick are refused or raised. A script can only make requests that expire by themselves.
- **The world hold** skips the engine's physics, flipbooks, scripts and contact tracker for the ticks it covers; layers
  keep ticking; the clock counts the tick and counts it as held; a script's `elapsed` does not jump when a hold
  ends. It is in the state hash only while non-zero. **A held tick delivers no events** (what is pending waits, hashed,
  and a layer's own emit joins it; the first tick after the hold delivers all of it to layers and scripts alike), and a
  layer reading the contact tracker on a held tick reads every touching pair as a Stay and no edge.
- **Behaviour you can see in the editor.** Step is exactly one tick; the toolbar shows GAME PAUSED, HIT-STOP, HELD
  and SLOW or FAST beside PLAYING, with a time-scale slider and a 1x button; skeletal animation and engine
  particles follow the world's delta (frozen while it is).
- **ABI 14.2.** `ctx->timeControl`: `setTimeScale`, `requestHitStop`, `requestWorldHold`; the context is 136 bytes on
  a 64-bit build (128 before). No pause, no getter, on purpose.
- **A replay that a per-frame pause stopped now fails**: `--replay` with `--frames`, stopped for 600 frames with
  recorded ticks left, exits non-zero with `Replay stalled at tick T of N`.

**Values that moved on purpose: none in any engine hash.** `MainScene` records `4b4f6070b2b09b25
d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after S7, `test_determinism`'s `kCanonical`
9336017844395371136, both recorded trails and the id-seeded 912080616527429447 are untouched. What moved is
assertions that name the version: `test_scripts`' minor (1 to 2) and `test_scriptabi`'s table of blocks (a row for
14.2). New values that did not exist before: `TimeStutter`'s checkpoints, below.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe (Vulkan 1.4.318) under Xvfb
unless a line says otherwise.

- **Build:** every target, no warning, `GameScripts` included. A shader build was not possible (no `glslc`) and
  not attempted; `git status -- assets/shaders` is empty.
- **Every ctest entry passes** (73: 72 suites and `test_reporttext`, which found a JDK), with
  `SUPERSONIC_REQUIRE_DEVICE=1`. Last line of each suite S7 touches or builds on, the numbers to compare a
  different compiler against: `test_timecontrol` 1011 checks (976 as it landed), `test_scripts` 79 (58 before), `test_scriptabi` 437
  (425), `test_determinism` 194, `test_hotreload` 50, `test_events` 246 (216), `test_contacts` 96, `test_launchoptions` 230, and unchanged `test_lookup` 151,
  `test_layerstack` 69, `test_hierarchy` 124 (its `testPauseAndStep`, which is run and not edited), `test_replay` 329,
  `test_input` 178, `test_serialize` 687, `test_undo` 163.
- **`tools/check.sh docs`** (72 suites counted and documented), and, after the fix pass, **`tools/check.sh replay` as a whole** (`build-check/release`, exit 0): MainScene and
  TimeStutter each pinned to their checkpoints and their corrupted checkpoint caught, `tools/verify-replay-stall.sh`'s four steps, and the hold probe.
- **`tools/verify-replay.sh` on `MainScene`:** 180 of 180, the corrupted checkpoint caught at tick 180, checkpoints
  unchanged (above), at the first commit and at each later one.
- **`tools/verify-replay.sh --scene assets/scenes/TimeStutter.scene`, the real plugin loaded:** records 105 ticks in
  180 frames, replays 105 of 105 across 3 checkpoints, and catches the corrupted checkpoint at tick 105.
  **Checkpoints on GCC and lavapipe, ticks 0, 60 and 105: `6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`.**
  An independent Python model of the frame loop (float32, the pacer's rules, the script's cadence) predicts the same
  105 ticks, 75 script ticks and 30 held ticks, with hit-stops requested on ticks 31 and 91 (script ticks 30 and 60), the
  scale flipped on tick 41 and the hold requested on tick 51.
- **The app's wiring of the world hold, by mutation, each reverted** (the unmutated checkpoints at ticks 60 and 105 are
  above; no suite can construct the app, so this is the only check the cloud has on it): physics run while held gives
  `bc34aa5d4ac703f7 6fc86199d608f1d4`; sprites run while held `06b9a0f3151e6a1f baf2403e5bea2bfd`; the clock not counting held
  ticks `41f376790a7819fb caf53528ceedec35`; scripts run while held reaches 121 ticks and records `fc305e829895db46
  4758800d2e0ee620 b6a645936513fca0` at ticks 60, 120 and 121.
- **`tools/verify-frames.sh --scene assets/scenes/TimeStutter.scene`:** the same picture and counts twice, and a later
  frame differs.
- **`tools/verify-replay-stall.sh`:** the control (no pause, 650 frames) reproduces 120 of 120; the stalled run
  (the game paused from `OnUpdate` at tick 40) exits 1 with `Replay stalled at tick 40 of 120` at 600 stalled frames and does not
  run its 900. Before the change the same run exited 0 saying `Replay reproduced 40 of 120`. About two and a half
  minutes.
- **Failing first.** `test_timecontrol` did not compile before steps 2 to 6 (`core/TimeControl.hpp`, then
  `SimulationClock::heldTicks`); the ABI cases did not compile before step 7 (`SupersonicScriptTime`). Step 1 is a refactor
  guard and has no failing-first: four mutations of the pacer (`>` for `>=`, a cap of 6, the drop not emptying the
  accumulator, the drop not counted) each fail the oracle.
- **Mutations, each reverted:** 23 of the pacer and the dial (a hit-stop that is not a stop; a hold counted down at the
  end of the tick; a pause allowed inside a tick; a tick that does not re-read the stop; a hold that is a stop; the cap
  staying 5 above scale 1; the budget applied to the base five; no `fmod` when a frame ends stopped; a tick allowed to set
  the scale to 0; input discard following `Stopped()`; a hit-stop not used up; its leftover lost; Step not overriding a
  pause; the world delta ignoring a stop; the stall counting hit-stop frames; the stall surviving a tick; hit-stops that
  add; holds that sum; holds allowed outside a tick; a scene reset keeping the hit-stop; the scale applied while
  paused; the clamp's lost time unscaled; the last held tick of a frame not remembered), 8 of the held clock and the
  hash (a script's elapsed read from the simulation clock; a world clock counting held ticks; a hash that ignores the hold, ignores
  `heldTicks`, folds pause, or ignores the counted hold; a scene load keeping `heldTicks`; and a hold folded when nothing is
  held, which `test_determinism`'s pins catch), 6 of the time block (a script able to stop time outside a tick; a NaN scale
  reaching the dial; the scale and hit-stop slots swapped; a negative hold turned huge; the context's pointer never set; a
  hit-stop that goes nowhere). Each fails the case that pins it.
- **The fix pass's mutations, each reverted:** the cap's `ceil` as `floor` (7 ticks at scale 1.5 where 8 are owed), a Step that does not pay a counted hold (5 left
  where 3 are owed), the per-frame pause flag forced false, the published unscaled delta removed, the stall rule without "nobody watching", the stall guard without
  "recorded ticks left" (caught by `tools/verify-replay-stall.sh`'s second control), a pacer that ignores the dial entirely (fails the property test: 1786 ticks on
  stopped frames), the app's event tick not told the tick is held and the tracker not told (each fails the hold probe through the real app), and an app that runs
  physics while held (fails `--expect-checkpoints`: ticks 60 and 105 become `bc34aa5d4ac703f7 6fc86199d608f1d4`). Failing first: the new tests did not compile, and each stubbed to
  do nothing fails on behaviour (`test_events` 11 of 246, `test_contacts` 11 of 96; the slider, with its old flag, typed 16 and read 4.000000).
- **The property test**, said exactly: a physics world driven through the real pacer with random frame deltas (1 to 40 ms, and a
  100 ms hitch now and then) and random per-frame scale, pause and hit-stop requests runs 600 ticks and has the plain loop's state
  hash at every 60th, for 20 seeds. That is "the pacer yields exactly N ticks of an identical body", read from what the pacer did
  (no tick on a stopped frame, more than five on frames at a scale above 1, frames skipped by slow motion, time dropped), and it has a
  negative control: a tick body that reads the dial is told apart from the plain loop on at least 15 of 20 seeds. It does NOT say
  that no body can notice pacing (nothing can refuse a layer reading it); the end-to-end claim is `TimeStutter`'s replay.
- **Sanitizers.** `tools/check.sh asan` itself was NOT run for S7. The 13 suites S7 touches or builds on (`test_timecontrol`,
  `test_determinism`, `test_scripts`, `test_scriptabi`, `test_hotreload`, `test_hierarchy`, `test_replay`, `test_events`,
  `test_lookup`, `test_layerstack`, `test_input`, `test_serialize`, `test_undo`, with the plugin libraries they load) passed under
  ASan, UBSan and LSan in the existing tree `build-check/asan` (RelWithDebInfo, `-D_GLIBCXX_ASSERTIONS`) at the tip of the
  fourth commit; the other suites are not built there, and `SupersonicEngine`, which holds the app's wiring, was not built
  under a sanitizer, so the pacer's use inside the real loop was not. **The fix pass** ran the 13 above plus `test_contacts` and `test_launchoptions` (15
  suites, the same tree rebuilt at the fix pass's tip, `ASAN_OPTIONS=detect_leaks=1`, `UBSAN_OPTIONS=halt_on_error=1`): every one exits 0 with its
  counts unchanged from the Release run and no sanitizer line in its output, including the headless ImGui slider case and `HoldTick`'s
  erase while iterating. The app, the stall host and the probe were not built under a sanitizer.
- **An agent looked at the editor** through `--screenshot-ui` (lavapipe, `/tmp`, not committed): the toolbar reads
  `PLAYING HIT-STOP` on a hit-stop frame and `PLAYING HELD SLOW 0.50x` while held in slow motion, with the slider and
  the 1x button beside Step. **No person has**; T5 is yours.
- **No committed `.spv` changed.**
- **Clang 18.1.3 (the fix pass):** a Release build of every target with `SUPERSONIC_WERROR=ON`, `GameScripts` included, after one fix (the pacer's
  wall-clock lambda captured `this` without using it under GLFW, which Clang's `-Wunused-lambda-capture` refuses; GCC does not warn); all 73 ctest
  entries pass with the same check counts as GCC; and the Clang-built engine records the same checkpoints as the GCC one (MainScene and TimeStutter pass
  `--expect-checkpoints`) and passes the hold probe. So Clang is no longer on your list.
- **ThreadSanitizer was not run, and is not applicable:** neither S7 nor the fix pass adds a thread, an atomic or a lock (the diff from `f2b8144`
  has no such token), and the suites that use threads are untouched.
- **Not run in the cloud, and so your list:** anything under MSVC; a second CPU; the editor driven by a person
  (Step at a high display rate, the slider, the labels) and the pause menu in T5; a real swapchain (what a hit-stop looks like at Mailbox and FIFO);
  the PowerShell scripts' new parameter (`-ExpectCheckpoints`: there is no PowerShell in the cloud); both games.
- **What no automated check reaches, so a person (T5) or a review has it:** the app's input discards (`timeControl.DiscardsQueuedInput()` at the top of
  the frame and the click discard that reads `framePaused`: the unit tests hold the functions they call and not the two lines), the engine's animation and
  particles being fed `worldDelta` (the 4 mutations of the hold's wiring move TimeStutter's checkpoints; a raw delta there moves nothing hashed), and the
  editor's time-travel recorder skip. Each has an eyes step in T5 where a person can see it.

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 73 entries pass; every suite's last line as above | no platform-conditional code in S7's suites; `test_scriptabi` and `test_timecontrol` read files from the repository root (ctest sets it) |
| `test_determinism` on MSVC | unchanged pins: `kCanonical` 9336017844395371136, both trails, 912080616527429447 | S7 moves no hash a pin holds |
| `MainScene` replay | 180 of 180; checkpoints `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` | unchanged since X2 |
| `TimeStutter` replay, `GameScripts.dll` beside the executable | 105 of 105 on MSVC and on both CPUs; checkpoints at ticks 0, 60, 105 `6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f` | its state is three falling crates (the engine's solver, DetMath), a flipbook and script counters. A difference from GCC with the two laptops agreeing is a compiler difference to report, not a failure of S7; a difference between the laptops is a cross-CPU determinism finding |
| the same run, ticks in 180 frames | exactly 105 | frame delta is the constant 1/60; the pacer's arithmetic is float32 and exact on every IEEE machine |
| `tools/verify-replay-stall.sh` (bash) | both controls reproduce 120 of 120 (nothing pausing; paused after the last recorded tick); the stalled run exits non-zero and prints `Replay stalled at tick 40 of 120` | the same arithmetic |
| `tools/verify-hold-probe.sh` (bash, or the host by hand: T3) | `[Probe] PASS`, exit 0 | the app delivers no event and no repeated contact edge under a hold; the physics is held to the bit across machines |
| the same replays on Clang or any other compiler | the checkpoints above, unchanged | the cloud's Clang 18 engine records exactly GCC's for MainScene and TimeStutter |
| editor Step at a display rate above the tick rate | one tick per press, every press | the grant is one tick whatever the frame fed it |
| hit-stop of 60 to 80 ms | reads as a freeze frame, not a hang | needs a person |
| both games, own suites | the same verdicts and check counts as against the engine they pin or the E0 one | neither uses the dial, the plugin ABI or the engine's replay (searched; see the ledger) |

## The checklist

### T1: Build and every suite, MSVC (once)

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Expect zero warnings and 73 passing entries (`test_device` and `test_gpupass` Skipped without a device or a window is
the machine and not a pass). `test_timecontrol` is the new one: launch it once (Smart App Control may refuse it: "Not
Run" with the exit code) and compare its last line (1011 checks; `test_events` 246, `test_contacts` 96, `test_launchoptions` 230).
The slider case drives ImGui headless (no window, no device) and reads nothing from the machine. Two suites compare
`assets/scenes/TimeStutter.scene` and `SignalDemo.scene` with their own re-save byte for byte: `.gitattributes` keeps `*.scene` LF,
and both ignore a carriage return meanwhile, so a working copy made before that rule (CRLF scenes from a git that converts text files)
does not fail them; if one does, say so, it is not what they check. Its tests with a clock are injected, and the property
test and the oracle use no wall time, so it is not timing-sensitive. `replay_stall_host` is a new executable that ctest does
not run; build it (it is in the same build) and launch it once only in T4. Build the plugin with warnings as errors:
`cmake --build build --config Release --target GameScripts` (expect no warning under `/W4 /we4244 /we4267`; the new script is
`timeStutterScript`).

### T2: The replays, MSVC and across the CPUs (the one that reaches `SupersonicApp`'s wiring)

1. `pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"`
   on `MainScene`: 180 of 180, the corrupted checkpoint caught at tick 180. `-ExpectCheckpoints` is new in the fix pass and the
   cloud had no PowerShell to run it: if it errors, that is a finding about the script (the bash twin, `--expect-checkpoints`, ran).
2. `pwsh tools/verify-replay.ps1 -Config Release -Scene assets/scenes/TimeStutter.scene -ExpectCheckpoints "0:6b1ecbde79b924fa,60:2b227727a80e7ed2,105:ca98dbe68e95102f"`
   with `GameScripts.dll` beside the executable. Expect all three steps: `105 tick(s), 3 checkpoint(s)`, `Replay reproduced 105 of 105`, the corrupted checkpoint
   caught at tick 105, and no `NOT CHECKED`. Read the checkpoints from the file or record by hand:
   `SupersonicEngine.exe --hidden --frames 180 --fixed-step --scene assets/scenes/TimeStutter.scene --record stutter.replay`.
3. **Across the CPUs**, in the same round as X2's and S6's replays: record on the AMD laptop and replay on the Intel one,
   Release on both, with `GameScripts.dll` beside each executable. On the first:
   `SupersonicEngine.exe --hidden --frames 180 --fixed-step --scene assets/scenes/TimeStutter.scene --record stutter.replay`
   (expect `105 tick(s), 3 checkpoint(s)` in the file: `ticks 105`, and `checkpoint` lines at 0, 60 and 105 with the values above);
   copy `stutter.replay` to the second, and there run
   `SupersonicEngine.exe --hidden --frames 180 --fixed-step --scene assets/scenes/TimeStutter.scene --replay stutter.replay`.
   Expect `Replay reproduced 105 of 105 recorded tick(s) across 3 checkpoint(s).`, exit status 0, and then the same two commands
   the other way round.
4. **The control, once, on one laptop** (a check that cannot fail proves nothing; the cloud's values are above). In a
   scratch edit you do not commit, change `if (tickPlan.runPhysics) {` in `src/core/SupersonicApp.cpp` to `if (true) {`,
   rebuild the engine and record the same run. Expect the checkpoints at ticks 60 and 105 to CHANGE (the cloud saw
   `bc34aa5d4ac703f7 6fc86199d608f1d4`); the replay of the correct recording against it then diverges at tick 60.
   Repeat for `tickPlan.runSprites`, `tickPlan.runScripts` and `if (tickPlan.held) ++clock.heldTicks;`. Restore the file.

### T3: What a layer is delivered under a hold: no event, no repeated contact edge

Two lines of `SupersonicApp::Run` carry this, and no suite can construct the app: `EventQueue::BeginTick(m_registry, tickPlan.held)` (a held tick
delivers nothing and keeps what is pending) and `m_contactTracker.HoldTick()` in the `else` of `if (tickPlan.updateContacts)` (a held pair reads as
a Stay, and an Enter or an Exit already delivered is not delivered again). The first version of this section said nothing in the cloud
reached them and that a held tick "reports no Exit" was all to expect; a review found that a layer re-read the last real tick's Enter on every held
tick and that a script emitting `boss_dead` and asking for a hold in one tick was never heard. Both are fixed, and the cloud now runs the real
loop for them: the stalled-replay host with a layer that emits one event and asks for a 5-tick hold at tick 46 of `MainScene`, reading what it
is delivered.

```
bash tools/verify-hold-probe.sh --host build/tests/Release/replay_stall_host.exe
$env:SUPERSONIC_HOLD_PROBE_AT = "46"; replay_stall_host.exe --hidden --frames 120 --fixed-step --scene assets/scenes/MainScene.scene    # without bash
```

Expect `[Probe] PASS` and exit 0, and these lines (GCC and Clang agree): ticks 47 to 51 are `(held)` with 0 events; tick 47 reads contacts `enter 2 stay 0
exit 0` (what the real tick 46 produced, once, as it would without a hold) and ticks 48 to 51 read `enter 0 stay 2 exit 0`; tick 52 reads 1 event
(`host_probe`, emitted at tick 46) and `stay 2`; tick 53 reads 0 events. The physics is the same to the bit on every machine, so the same ticks should carry the same edges
on MSVC; if the probe says `NOTHING TO CHECK` or fails there, list the ticks with edges (`SUPERSONIC_HOLD_PROBE_AT=0`) and report it as a finding, do not move the
tick to get green. What the probe does NOT reach: `m_stepContacts.clear()` in the `else` of `if (tickPlan.runPhysics)`, which keeps the EDITOR's per-frame contact
count (the statistics panel) from re-reporting the last step's contacts under a hold: look at it in T5 (under `HELD` the count reads 0).

### T4: A replay a pause stopped fails (bash; no PowerShell twin was written)

On a machine with Git Bash or WSL and a built tree: `bash tools/verify-replay-stall.sh --exe build/Release/SupersonicEngine.exe
--host build/tests/Release/replay_stall_host.exe`. Four steps: it records 120 ticks; step 2 (nothing pausing) prints `Replay
reproduced 120 of 120`; step 3 (the game paused from `OnUpdate` after the LAST recorded tick, 800 frames) prints the same and
exits 0, because an idle replay is not a stalled one; step 4 (paused at tick 40) prints `Replay stalled at tick 40 of 120`. The script's last
line says a replay a pause stopped fails and an idle one does not. Without bash, by hand in PowerShell (the host is the program; the
pause is the environment variable):

```
SupersonicEngine.exe --hidden --frames 120 --fixed-step --scene assets/scenes/MainScene.scene --record stall.replay
replay_stall_host.exe --hidden --frames 150 --fixed-step --scene assets/scenes/MainScene.scene --replay stall.replay        # exit 0
$env:SUPERSONIC_STALL_AT_TICK = "120"
replay_stall_host.exe --hidden --frames 800 --fixed-step --scene assets/scenes/MainScene.scene --replay stall.replay        # exit 0
$env:SUPERSONIC_STALL_AT_TICK = "40"
replay_stall_host.exe --hidden --frames 900 --fixed-step --scene assets/scenes/MainScene.scene --replay stall.replay        # exit 1
```

Read the exit code of a process that started (a refused launch is "Not Run").

### T5: The editor and a pause menu, by eye (a person; an agent never marks this verified)

**The editor.** On each laptop, once, from the repository root: load `assets/scenes/TimeStutter.scene`, press Play, and look. Expect:
the toolbar shows `HIT-STOP` for a fraction of a second at about tick 30 and 60, `SLOW 0.50x` from tick 40, `HELD` for
about a second from tick 50 (30 ticks at half speed; the crates and the flipbook stand still while the camera and the UI do not), and nothing stuck after. Then, in a fresh Play: drag the time-scale slider to 0.25 (slow motion
should look smooth, not stepped: the frame is drawn between ticks), to 0 (the world stops; the toolbar does not say GAME
PAUSED, which is a game's own pause), then press Step repeatedly: one tick a press at 60 Hz and at the laptop's
highest display rate (that is the defect Step had: most presses ran nothing). **Typing a value**: double-click (or Ctrl+click)
the slider, type `16` and press Enter; the slider reads `time x16.00` and the toolbar `FAST 16.00x`. (In the first version it read x4.00: the
slider clamped what was typed. A cloud test drives this through ImGui; a person confirms it with a real keyboard.) With 16 set on a heavy scene (add a few hundred
bodies, or the heaviest scene you have) expect it to slow down, not freeze: the frame ends after about 25 ms of ticks and the rest is dropped (counted in
`SimulationClock::droppedSeconds`, which the editor does not show), so the world runs slower than 16x and the window stays responsive. A hit-stop of 60 to 80 ms should read as a freeze frame and not a hang; whether it is the same
length on Mailbox and FIFO is the point of looking (it is real seconds). Stop restores real time (the slider reads x1.00). Skeletal animation and
particles hold still under a hold: use any scene with a skinned model and add a `TimeStutterScript` to an entity. **A paused frame does not
shimmer**: with the slider at 0, or during a hit-stop, look at a moving body and at the edge of the picture: it stands perfectly still
(the frame is drawn at a fixed overstep, so nothing jitters), where a loop that kept feeding alpha would crawl.

**A pause menu opened from `OnUpdate`**, which no engine scene has, so there is a host for it (the cloud could not look at one: the card's three
eyes items for it were not in the first version of this file). `replay_stall_host` is a real `SupersonicApp` with one layer; with
`SUPERSONIC_STALL_RESUME_KEY=1` its layer pauses the game from `OnUpdate` once the tick reaches `SUPERSONIC_STALL_AT_TICK`, resumes it
when Space is pressed (read in `OnUpdate`, which runs while paused: that is what a pause menu is), and reports from `OnFixedUpdate` every tick
whose input shows Space as pressed. Windowed, from the repository root, with no `--frames` and no `--hidden`:

```
$env:SUPERSONIC_STALL_AT_TICK = "60"; $env:SUPERSONIC_STALL_RESUME_KEY = "1"
replay_stall_host.exe --scene assets/scenes/MainScene.scene
```

(`--scene` starts Play.) Expect: the console says `Paused from OnUpdate at tick 60. Press Space to resume.` and the toolbar `GAME PAUSED`,
and the picture stands still (nothing falls, nothing shimmers). **It responds while time is stopped:** press Space, and the console says
`Space pressed in OnUpdate while paused: resumed at tick 60`, the world moves again. **The key that resumed does not leak:** no line
`tick N was handed a Space press` follows the resume line (the paused frames dropped what was queued). **The control, so that silence means
something:** press Space again while the game runs and expect one `tick N was handed a Space press (...)` line per press, and with
`SUPERSONIC_STALL_AT_TICK` unset a press made before the pause says the same with `(the game has not been paused yet: the control)`. If the resuming press IS
reported, that is the finding (the input discard at the top of the frame, `timeControl.DiscardsQueuedInput()`, or the click discard that reads
`framePaused`).

### T6: A 600-frame windowed run of the editor, real frame deltas

`SupersonicEngine.exe --frames 600 --scene assets/scenes/TimeStutter.scene` (windowed, not `--hidden`, no `--fixed-step`):
expect it to exit 0 and the log to show no error. **The number of ticks follows real time, not frames**: a fixed-step run of the same 600
frames gives exactly 361 ticks (`ticks 361`, the last checkpoint `361 a6a105e99383be1f`; 600 frames is 10 s of real time, a
hit-stop every 30 script ticks and the scale flipped between 1 and 0.5 every 40 take it to 361, and the 30-tick hold costs none: a
held tick is still a tick), so at a steady 60 frames a second expect about 361 ticks, and at a display rate above that fewer in proportion (600 frames at 144 Hz
is 4.2 s of real time). Read the count from `--record` on the same run (`ticks N` in the file) rather than from the log. This is the one place the
wall clock in the extra-tick budget is read; it is read only at scale above 1, so at the scenes' scales it is never consulted.

### T7: Both games, own suites

Run each game's suites at its own pin, then with the new engine, and compare outputs: Penumbra `test_pn_all`, Magic Portals
`test_mp` (its 128 routes, `test_mp_routes`, `test_mp_timebase`, `test_mp_contact_order`, `tests/golden/classic_hud.json`).
Expect the same verdicts and counts; neither game calls the dial, and the pacer at the defaults is the old loop to the bit.
Magic Portals carries a copy of that loop (`tests/test_mp_routes.cpp:657-690`, `PlayDisplayed`); it stays faithful for as long as
`test_timecontrol`'s oracle passes, which is T1.

## Owner decisions the cloud took at the card's defaults

World hold included; the three rules enforced; a `--frames` replay a per-frame pause stopped fails (after 600 frames);
the extra-tick budget 25 ms and the ceiling 16 kept; paused discards queued input while hit-stop and scale 0 keep it; a
scene load resets the dial; hit-stop counted in real seconds; no per-component "ignore time scale" flag; an editor slider
(0 to 4, typing allowed to 16). Details in the card's "As built".

## How to report

Append to the Outcome below, on `local-verification-s7`, passed, failed or not run with exact numbers, surprises first.

## Outcome

(empty: to be appended by the local agent)

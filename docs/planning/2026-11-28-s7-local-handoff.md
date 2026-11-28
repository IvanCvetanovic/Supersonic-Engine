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
| the closing commit | step 10: the commit hashes in the ledger headings, ARCHITECTURE, README and AGENTS, the card's as-built note, the tracker row, this file |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the
other records in this directory this is a dated snapshot: append your results to the Outcome at the foot,
on a branch (`local-verification-s7`), and do not edit the sections above it.

## What S7 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has four entries and a summary (headings: "Time control (S7), in one place:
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
  ends. It is in the state hash only while non-zero.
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
  different compiler against: `test_timecontrol` 976 checks (new), `test_scripts` 79 (58 before), `test_scriptabi` 437
  (425), `test_determinism` 194, `test_hotreload` 50, and unchanged `test_events` 216, `test_lookup` 151,
  `test_layerstack` 69, `test_hierarchy` 124 (its `testPauseAndStep`, which is run and not edited), `test_replay` 329,
  `test_input` 178, `test_serialize` 687, `test_undo` 163.
- **`tools/check.sh docs`** (72 suites counted and documented).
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
- **The property test:** a physics world driven through the real pacer with random frame deltas (1 to 40 ms, and a 100 ms
  hitch now and then) and random per-frame scale, pause and hit-stop requests gets the plain loop's state hash at every 60th
  tick, for 20 seeds, with time stopped on more than 500 frames and dropped on some.
- **Sanitizers.** `tools/check.sh asan` itself was NOT run for S7. The 13 suites S7 touches or builds on (`test_timecontrol`,
  `test_determinism`, `test_scripts`, `test_scriptabi`, `test_hotreload`, `test_hierarchy`, `test_replay`, `test_events`,
  `test_lookup`, `test_layerstack`, `test_input`, `test_serialize`, `test_undo`, with the plugin libraries they load) passed under
  ASan, UBSan and LSan in the existing tree `build-check/asan` (RelWithDebInfo, `-D_GLIBCXX_ASSERTIONS`) at the tip of the
  fourth commit; the other suites are not built there, and `SupersonicEngine`, which holds the app's wiring, was not built
  under a sanitizer, so the pacer's use inside the real loop was not.
- **An agent looked at the editor** through `--screenshot-ui` (lavapipe, `/tmp`, not committed): the toolbar reads
  `PLAYING HIT-STOP` on a hit-stop frame and `PLAYING HELD SLOW 0.50x` while held in slow motion, with the slider and
  the 1x button beside Step. **No person has**; step S6 is yours.
- **No committed `.spv` changed.**
- **Not run in the cloud, and so your list:** anything under MSVC; Clang; a second CPU; the editor driven by a person
  (Step at a high display rate, the slider, the labels); a real swapchain (what a hit-stop looks like at Mailbox and FIFO);
  both games.

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 73 entries pass; every suite's last line as above | no platform-conditional code in S7's suites; `test_scriptabi` and `test_timecontrol` read files from the repository root (ctest sets it) |
| `test_determinism` on MSVC | unchanged pins: `kCanonical` 9336017844395371136, both trails, 912080616527429447 | S7 moves no hash a pin holds |
| `MainScene` replay | 180 of 180; checkpoints `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` | unchanged since X2 |
| `TimeStutter` replay, `GameScripts.dll` beside the executable | 105 of 105 on MSVC and on both CPUs; checkpoints at ticks 0, 60, 105 `6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f` | its state is three falling crates (the engine's solver, DetMath), a flipbook and script counters. A difference from GCC with the two laptops agreeing is a compiler difference to report, not a failure of S7; a difference between the laptops is a cross-CPU determinism finding |
| the same run, ticks in 180 frames | exactly 105 | frame delta is the constant 1/60; the pacer's arithmetic is float32 and exact on every IEEE machine |
| `tools/verify-replay-stall.sh` (bash) | control reproduces 120 of 120; the stalled run exits non-zero and prints `Replay stalled at tick 40 of 120` | the same arithmetic |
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
Run" with the exit code) and compare its last line (976 checks). Its tests with a clock are injected, and the property
test and the oracle use no wall time, so it is not timing-sensitive. `replay_stall_host` is a new executable that ctest does
not run; build it (it is in the same build) and launch it once only in T4. Build the plugin with warnings as errors:
`cmake --build build --config Release --target GameScripts` (expect no warning under `/W4 /we4244 /we4267`; the new script is
`timeStutterScript`).

### T2: The replays, MSVC and across the CPUs (the one that reaches `SupersonicApp`'s wiring)

1. `pwsh tools/verify-replay.ps1 -Config Release` on `MainScene`: 180 of 180, the corrupted checkpoint caught at tick 180.
2. `pwsh tools/verify-replay.ps1 -Config Release -Scene assets/scenes/TimeStutter.scene` with `GameScripts.dll` beside the
   executable. Expect all three steps: `105 tick(s), 3 checkpoint(s)`, `Replay reproduced 105 of 105`, the corrupted checkpoint
   caught at tick 105, and no `NOT CHECKED`. Read the checkpoints from the file or record by hand:
   `SupersonicEngine.exe --hidden --frames 180 --fixed-step --scene assets/scenes/TimeStutter.scene --record stutter.replay`.
3. **Across the CPUs**, in the same round as X2's and S6's replays: record on the AMD laptop and replay on the Intel one,
   Release on both, `--hidden --frames 180 --fixed-step`, with `--scene assets/scenes/TimeStutter.scene` on both runs.
   Expect `Replay reproduced 105 of 105 recorded tick(s) across 3 checkpoint(s).` each way, and the checkpoints above.
4. **The control, once, on one laptop** (a check that cannot fail proves nothing; the cloud's values are above). In a
   scratch edit you do not commit, change `if (tickPlan.runPhysics) {` in `src/core/SupersonicApp.cpp` to `if (true) {`,
   rebuild the engine and record the same run. Expect the checkpoints at ticks 60 and 105 to CHANGE (the cloud saw
   `bc34aa5d4ac703f7 6fc86199d608f1d4`); the replay of the correct recording against it then diverges at tick 60.
   Repeat for `tickPlan.runSprites`, `tickPlan.runScripts` and `if (tickPlan.held) ++clock.heldTicks;`. Restore the file.

### T3: What nothing in the cloud reaches: the contact tracker and the held tick's contacts

No scene in the repository has a script that reads a contact, so the two lines that keep a held tick from reporting a
false Exit have no check the cloud can make: `m_stepContacts.clear()` in the `else` of `if (tickPlan.runPhysics)` and
`if (tickPlan.updateContacts) { ... m_contactTracker.Update(m_contacts); }` in `SupersonicApp::Run`. They are for
review: read them against `ContactTracker::Update` (an empty list means every touching pair has exited) and confirm that
a held tick calls neither it nor the solver. If you want a run, use the editor: hold a scene in which two bodies rest on
each other (the sample's), with a layer or a debugger watching the tracker's Enter, Stay and Exit, and expect no Exit when
the hold begins or ends.

### T4: A replay a pause stopped fails (bash; no PowerShell twin was written)

On a machine with Git Bash or WSL and a built tree: `bash tools/verify-replay-stall.sh --exe build/Release/SupersonicEngine.exe
--host build/tests/Release/replay_stall_host.exe`. Expect step 2 (the control) to print `Replay reproduced 120 of 120` and step 3
to print `Replay stalled at tick 40 of 120`; the script's last line says a replay a pause stopped fails and an idle one does
not. Without bash, by hand in PowerShell (the host is the program; the pause is the environment variable):

```
SupersonicEngine.exe --hidden --frames 120 --fixed-step --scene assets/scenes/MainScene.scene --record stall.replay
replay_stall_host.exe --hidden --frames 650 --fixed-step --scene assets/scenes/MainScene.scene --replay stall.replay        # exit 0
$env:SUPERSONIC_STALL_AT_TICK = "40"
replay_stall_host.exe --hidden --frames 900 --fixed-step --scene assets/scenes/MainScene.scene --replay stall.replay        # exit 1
```

Read the exit code of a process that started (a refused launch is "Not Run").

### T5: The editor, by eye (a person; an agent never marks this verified)

On each laptop, once, from the repository root: load `assets/scenes/TimeStutter.scene`, press Play, and look. Expect:
the toolbar shows `HIT-STOP` for a fraction of a second at about tick 30 and 60, `SLOW 0.50x` from tick 40, `HELD` for
about a second from tick 50 (30 ticks at half speed; the crates and the flipbook stand still while the camera and the UI do not), and nothing stuck after. Then, in a fresh Play: drag the time-scale slider to 0.25 (slow motion
should look smooth, not stepped: the frame is drawn between ticks), to 0 (the world stops; the toolbar does not say GAME
PAUSED, which is a game's own pause), then press Step repeatedly: one tick a press at 60 Hz and at the laptop's
highest display rate (that is the defect Step had: most presses ran nothing); set 16 on a heavy scene and expect it to slow down,
not freeze. A hit-stop of 60 to 80 ms should read as a freeze frame and not a hang; whether it is the same length on Mailbox and
FIFO is the point of looking (it is real seconds). Stop restores real time (the slider reads x1.00). Skeletal animation and
particles hold still under a hold: use any scene with a skinned model and add a `TimeStutterScript` to an entity.

### T6: A 600-frame windowed run of the editor, real frame deltas

`SupersonicEngine.exe --frames 600 --scene assets/scenes/TimeStutter.scene` (windowed, not `--hidden`, no `--fixed-step`):
expect it to exit 0, the log to show no error, and the number of ticks to follow real time (about 600 less what the
hit-stops and the hold took). This is the one place the wall clock in the extra-tick budget is read; it is read only at scale
above 1, so at the scenes' scales it is never consulted.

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

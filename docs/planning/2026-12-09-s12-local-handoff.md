# Local verification handoff: gamepad and input processing (S12), 9 December 2026

**Read this first if you are the agent asked to verify S12 on the owner's PC and laptops, and the person at the keyboard for the steps that need a controller in hand.** It says what S12 changed, what the cloud
session has and has not checked, and what to run, in order, with the result each step should give written down *before* the run. It is the next of the documents of this kind (the shape is
[2026-12-06-s35-local-handoff.md](2026-12-06-s35-local-handoff.md), [2026-12-06-s2-local-handoff.md](2026-12-06-s2-local-handoff.md) and [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md)).
Their Rules and recipes apply here unchanged and are not repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you can find; run each
executable once (Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S12](2026-11-27-plan/cards/S12.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 2, lane C, on `wave2/c` (base `0c09aac`, the Wave 1 tip with the round 2 queue rows). It lands in
**stages, each with its own commit(s) and its own UPGRADING entry**, and this file grows with them: a section marked "Stage X" describes what that stage's commits carry, and a stage that is not listed in the
tracker row did not land. **The code to verify** is the tip of that branch at which this file exists; the commits are in the tracker row of [2026-11-27-plan-tracker.md](2026-11-27-plan-tracker.md). This is a dated
snapshot: append your results to the Outcome at the foot, on a branch (`local-verification-s12`), and do not edit the sections above it.

**Two things are stated here once and apply to every stage.** First, **the Windows (XInput), Android and iOS code is WRITTEN AND NOT BUILT**: the cloud box has no Windows, no Android SDK or NDK and no Apple
SDK, so what those files hold has been read twice and compiled by nothing. Each such change is a compact commit of its own behind an existing platform seam, so it can be cut; the steps below that compile it are
the first time it is built. Second, **nothing here touches a real controller**: the cloud has no pad, no GLFW joystick and no XInput device, so the slot rule (`PadSlots`) is held by a pure suite and the platform
scan (`platform/Gamepads.cpp`) by reading alone until step 4.

## What S12 is, in the terms a game sees

### Stage A: four sticky pad slots, bindings that name one, stick and trigger processing, pad connection in the tick and the replay file

* `RawInputState` carries `pads[4]` (`RawPadState`: `connected`, `canRumble`, `deviceId`, `buttons`, `axes`), replacing `padConnected`, `padButtons` and `padAxes`. **A compile edge:** a game that built a pad by hand
  writes `pads[slot]`.
* A pad keeps its slot while it is connected (`core/PadSlots.hpp`); `Gamepads::Count` and `Get` list the occupied slots in slot order; `Gamepads::GetSlot` and `SlotMask` are new. The desktop snapshot reads every
  gamepad-mapped device into the slots (it read GLFW joystick 1 only).
* `BindActionPadButton` and `BindAxisPad` take an optional slot; a binding with none hears every pad. `BindActionPadAxis` (a trigger or a stick direction as an action) and `BindAxisPadButtons` (a d-pad as an axis) are new.
* **Two behaviour edges:** a trigger bound to an axis reads 0..1 (it read -1 at rest), and `BindAxisKeys` / `BindAxisPad` add a source instead of replacing the last one (arrows and WASD can share an axis; D against Left
  cancels).
* `StickProcessing` (axial or radial dead zone, saturation, a curve) and `GetVector`; **the defaults are the old arithmetic to the bit, the sign of a zero included** (`test_input` holds it against a copy of the old
  expression over 36,198 comparisons).
* `PadConnected(slot)`, `PadMask()` and `IsGamepadConnected()` answer from the recorded tick during a replay; `TickInput::padMask`; the replay file's `pads <hex>` level (a version 3 key written only by a run in which a
  pad was connected, so every pad-free recording is the file it always was).
* On Android and iOS the snapshot edit the new struct forces (`FillRawInput`, `IOSApp.mm`, `GetSlot`, `SlotMask`): **written and not built.**

## What the cloud checked, and how far that goes

(Stage A.) GCC 13.3 and Clang 18.1.3, Release, `SUPERSONIC_WERROR`; lavapipe under Xvfb for the replay and corpus runs. Every new case failed first (the red output is in the card's "As built"): the three defect
tests against the pre-change `Input.cpp` (8 failures), the rest against a legacy-mode copy of the new code and against stubs of `PadSlots` and of the recording writer. The default-processing guard passes against
BOTH the old and the new code, which is what makes it a guard. The replay pins, the 29 corpus lines against `corpus-base-w1`, `physics_bench`'s checksums and the other gates are as they were (see the card's
"As built" for the list and the commands).

## What the cloud could not check

* A real controller: slot stability across an unplug and a replug, two pads, a pad of a model GLFW does not map, the logged first-scan time and the per-frame cost of the scan (step 4).
* Anything that compiles `platform/android/` or `platform/ios/` (step 5).
* Either game's own suites (step 6): they are not on the cloud box.

## What to run, in order

### 1. The names, in both games (an agent, five minutes, before anything is built)

```bash
for repo in <the Magic Portals checkout> <the Penumbra checkout>; do
  grep -rnE "\b(padConnected|padButtons|padAxes|IsGamepadConnected|BindAxisKeys|BindAxisPad|GetAxis|kStickDeadzone|Gamepads::(Count|Get)|TickInput|CaptureTickInput|BeginReplayedTick|InputRecording)\b" "$repo" \
    --include='*.cpp' --include='*.hpp' --include='*.h' --include='*.mm' --include='CMakeLists.txt' | grep -v third_party
done
```

**Expect:** the sites the UPGRADING entry names and no others: Penumbra's `InputMapper.cpp:351-359` (`Gamepads::Count/Get` under `#if !SUPERSONIC_WINDOW_GLFW`), Magic Portals' `MagicPortalsLayer.cpp:14374-14381`, and ten
Magic Portals suites that build a `TickInput` or a `RawInputState`. **A hit on `padConnected`, `padButtons` or `padAxes` is a compile break to fix; a hit on `BindAxisKeys` or `BindAxisPad` is a place whose
meaning moved (the second call now adds).**

### 2. Build and run every suite on MSVC, both configurations

```bash
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug   && ctest --test-dir build -C Debug   --output-on-failure
cmake --build build --config Release && ctest --test-dir build -C Release --output-on-failure
```

**Expect:** no warning; every entry passes except `test_hotreload` Skipped in an elevated shell; `test_pads` is the new suite and `test_input` and `test_replay` are the changed ones. **A failure means:** the first
compile error or warning is the finding. Likeliest: `RawPadState`'s array members in an aggregate initialiser, `std::nanf` and `std::nextafter` spellings in `tests/test_input.cpp`.

### 3. The numbers to compare on every machine

`test_input` and `test_pads` print their check counts (314 and 119 on the cloud); the replay pins of `tools/check.sh replay` and `physics_bench`'s checksums are listed in the card's "As built" and are unchanged.

```bash
bash tools/check.sh replay      # MainScene 4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0; TimeStutter 6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f; and the other two scenes
bash tools/check.sh bench       # stacks d4249878ec95c880, queries cbcced82187a528c, chains 1742f35dae6322aa, triggers 3c82297a7731e98e
```

**Expect:** the same values. **A moved value is a defect of S12 and the most important thing this document can find**: the default processing, the replay writer and the corpus recordings are the three places a pad change
could reach a pinned value.

### 4. A real controller on the desktop (a person with a pad, ten minutes)

Build a Release `SupersonicEngine`, run it from the repository root with a pad connected, and watch the log. **First:** the log carries `[Input] Gamepad scan done in N ms; a gamepad is connected.` (or `no gamepad`) once, as it
did. **Then, with the Input monitor of the editor or a game of your own that prints `Input::PadMask()`:** (a) one pad is slot 0; (b) plug a second, it is slot 1; (c) unplug the FIRST, the second stays slot 1 and `Count()`
reports one pad; (d) plug a third (or the first again), it takes slot 0 (the first again takes it back); (e) a pad that is not in GLFW's mapping database is not listed at all, as before; (f) hold a stick off centre
while a trigger is released and read `GetAxis` of a trigger binding: +0.0 at rest. Run `--hidden`: no pad, `PadMask()` 0.

**Expect** the sentences above. **A failure means:** (c) is the one the whole design is for: if the second pad becomes slot 0 the identity (`GLFW GUID hash + ordinal`) is not stable on that machine, and the lines the
scan prints for each slot change (`[Input] Pad slot 1: <name> (joystick 2).`, `[Input] Pad slot 0 is free.`) are the finding. Two pads of the SAME model are told apart by their order only, which GLFW's ids do not make stable: a swap of two identical pads' ids on a replug is expected and known.

### 5. Android and iOS compile (an agent with the SDK, or the owner's PC for Android)

```bash
# Penumbra's own Android build script against this engine, then Magic Portals' Apple jobs
```

**Expect:** the engine's `platform/android/` and `platform/ios/` files compile with no new warning. **WRITTEN AND NOT BUILT** is the status of every line in them until this step runs; the edits are the mechanical ones the
snapshot change forces (`AndroidApp.cpp` `FillRawInput` and `GetGamepadSlot` / `GamepadSlotMask`, `AndroidGamepads.cpp` `GetSlot` / `SlotMask`, the same three in `IOSApp.mm`, `IOSApp.hpp` and `IOSGamepads.cpp`).

### 6. Both games against the new engine pin

Run Penumbra `test_pn_render_input`, `test_pn_render_hud`, `test_pn_render_touch` and `test_pn_all`; Magic Portals `test_mp_contact_order`, `test_mp_desktop`, `test_mp_langlayer`, `test_mp_layer`,
`test_mp_picker`, `test_mp_pictures`, `test_mp_restart`, `test_mp_routes`, `test_mp_startflow`, `test_mp_splashflow` and `test_mp_splash`.

**Expect:** no golden moves and no compile error: neither game uses the changed fields, and a replayed tick now carries `padMask` 0, which no Magic Portals code reads. **A moved golden is a defect of S12.**

## Rows for the queue

For whoever appends them to `docs/planning/2026-12-05-local-testing-queue.md` (its Section 3 format: row, what, where, who, expect); Section 8 of the queue says each wave appends its rows as W2.nn, so the numbers
below are S12's own and are renumbered there.

| Row | What | Where | Who | Expect |
|---|---|---|---|---|
| S12.01 | Both games grepped for the changed pad names | both | agent | step 1's sites only |
| S12.02 | Build and run every suite, MSVC, Debug and Release | both | agent | no warning; `test_pads` new |
| S12.03 | `check.sh replay` and `check.sh bench` against the pins | both | agent | no moved value |
| S12.04 | A real pad: slot stability across unplug and replug, a second pad, `--hidden` | one | person with a pad | step 4's Expect |
| S12.05 | The Android and iOS files compile | one | agent with the SDK | no new warning (WRITTEN AND NOT BUILT until then) |
| S12.06 | Both games' suites against this branch as the engine pin | both | agent | no golden moves |

## Outcome

(empty: to be filled in by the local agent, on a branch, below this line)

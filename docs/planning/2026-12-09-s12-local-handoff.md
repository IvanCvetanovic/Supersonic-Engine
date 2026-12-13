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

### Stage B: the `.inputmap` asset

* `assets/input/*.inputmap` is a strict JSON file (`core/InputMap.hpp`: `Parse`, `Serialize`, `Load`, `Save`; a refusal names the element's path; `kMaxBindings` 512, `kMaxSources` 32, `kMaxNameLength` 64) holding actions,
  axes and the two sticks' processing. `core/InputNames.hpp` is the one table of key, mouse button, pad button and pad axis names. `Input::ApplyMap(map)` replaces the live tables (refused, changing nothing, while a
  replayed tick is running) and `Input::CurrentMap()` reads them back.
* A new optional manifest key, `"InputMap": "<path>"`, read and written only when set. A packaged game applies the map its manifest names and nothing else; **the editor and a headless run of a scene that is not a packaged
  game apply `assets/input/default.inputmap`**, which a test holds equal to `LoadDefaultBindings`.
* **A compile edge:** `Key::` gains sixty-two constants (and keeps `Key::Last` at 348) that mirror GLFW (`Semicolon`, `Equal`, the brackets, `Backslash`, `GraveAccent`, `Insert`, `Delete`, `PageUp`, `PageDown`, `Home`, `End`, `CapsLock`,
  `ScrollLock`, `NumLock`, `PrintScreen`, `Pause`, `F1` to `F25`, `Keypad0` to `KeypadEqual`, `LeftSuper`, `RightSuper`, `Menu`). A game that defines a constant of one of those names where the engine's `Key` is in scope clashes
  (Magic Portals defines F11 itself at `game/MagicPortalsLayer.cpp:1338-1342` at its pin: whether that scope can clash is the one thing the cloud could not read).

### Stage C: rebinding and the player's controls file

* `Input::BeginListening(ListenFilter)`, `PollListened(InputSource&)`, `CancelListening`, `Listening` and `Conflicts(source, exceptName)`: arm a listen for a key, mouse button, pad button or pad axis (what is held at that moment
  is ignored until it is let go; a pad axis counts at half deflection of its PROCESSED value; Escape disarms with no answer). Frame-level: they read live devices and answer nothing while a recorded tick is replayed.
* `InputMap::DiffAgainst`, `Overlay`, `Conflicts` and `IsEmpty`; `ControlOverridesPath(title)`, `SaveControlOverrides`, `ResetControlOverrides`, `AuthoredInputMap`; `ApplyStartupInputMap` gains the title and the overrides
  path. **Opt-in:** only a packaged game whose manifest names a map reads a `controls.inputmap` from the user-data folder, and none does today.

### Stage D: the editor's Input Map panel

* Window > Input Map (and a double click on a `.inputmap` tile of the content browser) opens a working copy of a map: rebind by listening, conflicts shown, both sticks' processing, add and remove actions, axes and sources,
  Save, Apply (moves the running bindings) and a watched file (a clean copy follows an outside edit, an edited one says the disk moved on). Editor only: not in a packaged game.
* Its "Pads" section is the **input debugger**: every slot's two sticks drawn with the live dead zone (a circle for Radial, a square for Axial), the raw dot beside the dot a binding reads, both trigger bars and the
  buttons held. `Input::PadAxisValue(slot, axis)` is the new frame-level query behind it (what a binding on that slot reads).
* `tests/inputmap_panel_host.cpp` runs the editor with the panel open on a real window for `--screenshot-ui` (`SUPERSONIC_INPUTMAP_HOST_FILE`, `SUPERSONIC_INPUTMAP_HOST_LISTEN=1`).

### Stage E: rumble, the phone's vibrate and script ABI 14.10 (the number stood at the Wave 2 merge)

* `Input::Rumble(slot, low, high, seconds)`, `StopRumble(slot = -1)` and `Vibrate(seconds, strength)` **return nothing** (a tick cannot learn whether a motor exists or ran); a request for an empty slot, a pad with no motor,
  NaN, no length or no strength is dropped, and so is every request made while a recorded tick is replayed or live devices are ignored (`--hidden`). A request is held to 0..1 and to ten seconds, its countdown runs only
  while the window has focus, and pausing or stopping play in the editor stops every pad. `Input::PadCanRumble(slot)` is the frame-level question for a menu.
* `Gamepads::SetMotors(slot, low, high)` and `Gamepads::Vibrate(seconds, strength)` are the two functions a backend defines. **Desktop Linux and macOS do nothing. Windows (`platform/GamepadsWin32.cpp`) rumbles through
  XInput the one pad it can tell apart: exactly one GLFW joystick whose GUID says XInput and exactly one XInput user index answering; two XInput pads get none (the card's default; GLFW does not say which index is which).
  Android: a pad's stronger motor through `SupersonicActivity.vibrateDevice`, and the phone's own vibrator; iOS: a pad's two motors through CoreHaptics (the phone's vibrate is a no-op there).** All three are WRITTEN AND NOT BUILT.
* **Script ABI 14.10.** `SupersonicScriptInput` grows from 8 to 11 pointers (`padConnected`, `rumble`, `vibrate`), `SUPERSONIC_SCRIPT_API_MINOR` 8 to 10. **The number stood at the Wave 2 merge** (written provisional): the plan's table gives the input
  appends 14.11 beside S13 and S14, and 14.9 and 14.10 belong to S6 and S10/S11, which this branch does not have; the merge renumbers it (`test_scriptabi` has a placeholder 14.9 row that repeats 14.8). The sample plugin
  gains `PadPresenceScript` and so registers **18 scripts** (the load line reads `with 18 script(s)`, it read 17).
* `AndroidManifest.xml` of the scaffolding gains `<uses-permission android:name="android.permission.VIBRATE" />`; a game's own manifest must carry it, and its activity must be (or extend) `SupersonicActivity`.

## What the cloud checked, and how far that goes

(Stages A to E.) GCC 13.3 and Clang 18.1.3, Release, `SUPERSONIC_WERROR`; lavapipe under Xvfb for the replay, corpus and panel-screenshot runs. Every new case failed first (the red output is in the card's "As
built"). The default-processing guard passes against BOTH the old and the new code, which is what makes it a guard. The replay pins (MainScene, TimeStutter, RandomWalk, SignalDemo), the 29 corpus lines against
`corpus-base-w1`, `physics_bench`'s four checksums, `check.sh headless` and the Clang suites are as they were at every stage; the pad-free recordings are the files they always were. A recording that carries a pad is
the one place a replay file is a version 3 and it is written only then. `test_pads` (564 checks after the review pass, 373 before it) holds the slot rule, the processing, the pad mask in the tick and the file, and the whole rumble policy through a
recording sink, with a determinism case (a script that rumbles hashes the same live and replayed on a machine with no pad); `test_inputmap` (1,892 on Linux, 1,891 on Windows and macOS, which skip the XDG check; one more under a comma-decimal locale, and it ends Skipped without one, step 14) holds the asset, rebinding, the controls file and the panel's model;
`test_input` (374), `test_json` (103, or 105 where a comma-decimal locale is installed; 70 before the review pass), `test_replay` (1531), `test_scripts` (259; 216 without the sample plugin) and `test_scriptabi` (796) are the changed suites. The Windows rumble backend was compile-checked with a MinGW cross compiler (`-fsyntax-only` against the
real `xinput.h` and GLFW headers), and the Android `vibrateDevice` method with `javac` against hand-written stub classes: neither is a build.

**Mutation and sweep** ([2026-12-12-s12-mutants/](2026-12-12-s12-mutants/README.md)): 97 deliberate defects in the card's code, one at a time, each held against the suites that read the file, and a deletion of every
statement the card added to nine files (491 of them, one at a time). What nothing noticed got a test or an argument that it cannot matter; the README lists both. Two things the passes found in the code itself are
changed: a dead member of the panel (`m_onDisk`, written in five places and read in none) and an unreachable read-error branch of `InputMap::Load`, and a third dead statement of the panel's `reset()`. The sweep also
found that the radial-stick test had been testing the axial path (its two settings were never made `Radial`): the test is fixed and now holds radial saturation and curve.

**The review and fix pass of 13 December** (commits `058181a` to `64c6bdc`; the card's "Review and fix pass" has the list, UPGRADING.md's "S12 review pass" entry what a game sees): pads of one model keep their slots (`PadIdentities`),
Android and iOS pads say whether they can shake (`canRumble`), a dead zone of 0.95 saves, a repeated key or a control character in a name or a text past 8 MiB is refused, a game's own `Bind*` calls are idempotent and are
not the player's to save, the panel keeps unsaved edits and a click on its own buttons binds nothing, a refused motor command is asked again, a Windows pad that cannot be driven is stopped, and the panel's conflict lines no longer cost
a frame per source. Each behaviour defect has a case that failed on an assertion first (`rv-failing-first-*.txt` in the cloud's evidence folder). **Mutation and sweep** ([2026-12-13-s12-mutants/](2026-12-13-s12-mutants/README.md)):
109 deliberate defects in what the pass wrote (100 caught, 9 survived and argued) and a deletion of each of 121 statements it added (98 caught, 14 not mutants, 9 survived: one dead and removed, one answered with a case, seven argued).
The mutants found one defect in the pass's own first fix (`ApplyMapKeepingBinds` listed a code-bound source again at every reset), fixed in `eeabf16`. Gates at `64c6bdc`: the card's "Gates" paragraph.

## What the cloud could not check

* A real controller: slot stability across an unplug and a replug, two pads, a pad of a model GLFW does not map, the logged first-scan time and the per-frame cost of the scan, and a trigger's and a stick's feel
  against the 0.5 threshold of a listen (step 4).
* **Any motor.** XInput rumble on a real pad (the one-pad rule, the two-pad refusal, the stop on focus loss, on pause and at exit), Android's vibrator (a pad's and the phone's, the `VIBRATE` permission, a pad with one
  vibrator), iOS CoreHaptics (steps 10 to 12).
* Anything that compiles `platform/android/`, `platform/ios/` or `src/platform/GamepadsWin32.*` (steps 2, 5, 10 to 12). The MSVC build of the whole engine and its suites (step 2).
* The Input Map panel with a mouse: a hidden window has no pointer, so the cloud drew the panel and ran its model, but nobody clicked, dragged a slider or pressed a key into a listen (step 8).
* A second CPU's replay: the pad mask rides in the replay file, and every pinned recording is a pad-free version 2 file (step 13).
* Either game's own suites and the `Key::` name clash grep (steps 1 and 6).
* The ABI renumbering: 14.10 is a placeholder until the merge of Wave 2 (the integrator's, not the local agent's).
* **A decimal comma.** The `.inputmap` writer forces a point whatever the C locale says (`InputMap.cpp`, the `if (c == ',') c = '.'` loop of `formatFloat`); the default suite cannot see it on a machine with no comma locale
  and since the review pass ends Skipped (exit 77, a `SKIPPED:` line, ctest's "Skipped"), never a pass (it used to say so in one log line and pass). The cloud made a `de_DE.UTF-8` with `localedef` and ran the suite under `LOCPATH`:
  1,893 checks, 0 failures, and the mutant without the loop fails it. Step 14 runs it on a machine with a real German or Serbian locale (Windows: `German_Germany.1252`).
* **A sanitiser.** AddressSanitizer and UBSan over the new code were not run (no ASan tree on the cloud box; the orchestrator's `tools/check.sh asan` is the gate). Three statements the sweep could not see for that
  reason are named in the mutants README (`PadRumble::Request(-1, ...)` writing `m_slots[-1]` before the object when its guard is deleted, `readPressed` reading `state.pads[slot]` for a slot that does not exist when
  `BeginListening`'s `filter.pad = kAnyPad` is deleted, and `Request(4, ...)`, which the clock probe of `test_pads` sees only where the array's next member is the clock).
* **Mobile hot-plug (card step 5c) is NOT built**: the Android `InputDeviceListener` and the iOS stable counter were not written (the card's own cut line). Android and iOS pads are scanned each frame like the desktop's;
  a pad plugged in while a game runs is picked up at the next scan and a slot is remembered by the same sticky rule, but no device-added callback exists.
* **What the review pass changed and the cloud can only read** (steps 4, 8, 9, 11 and 12 carry a leg each, rows S12.15 to S12.18): the mobile `canRumble` probes (`vibrateDevice` with a zero length on Android,
  `PadHasHaptics` on iOS: written and not built, guarded by source text only); the Windows stop for a pad XInput can no longer drive and the refused-command retry on a real pad (the policy is held on an injected clock, no
  motor was asked); two identical pads with the first unplugged (the rule is held with fake lists, there were no two real pads); the panel's new mouse flows (Revert, Open with unsaved edits, a click on Cancel or Remove, a click
  outside the panel binding a mouse button: one headless ImGui frame with a hover and a held button was run, nobody clicked); and the conflict lines at the format's limits, measured once by a probe outside the tree (29 s a
  frame before, 1.6 s after: the probe is not a test and no suite times anything).

## What to run, in order

### 1. The names, in both games (an agent, five minutes, before anything is built)

```bash
for repo in <the Magic Portals checkout> <the Penumbra checkout>; do
  grep -rnE "\b(padConnected|padButtons|padAxes|IsGamepadConnected|BindAxisKeys|BindAxisPad|GetAxis|kStickDeadzone|Gamepads::(Count|Get)|TickInput|CaptureTickInput|BeginReplayedTick|InputRecording)\b" "$repo" \
    --include='*.cpp' --include='*.hpp' --include='*.h' --include='*.mm' --include='CMakeLists.txt' | grep -v third_party
done
```

Then the names stage B added to `Key::` (a game's own constant of the same name, in a scope where the engine's `Key` is visible, would clash), and the two functions stage E asks of a game's own `Gamepads` backend:

```bash
for repo in <the Magic Portals checkout> <the Penumbra checkout>; do
  grep -rnE "\b(Semicolon|Equal|LeftBracket|Backslash|RightBracket|GraveAccent|Insert|Delete|PageUp|PageDown|Home|End|CapsLock|ScrollLock|NumLock|PrintScreen|Pause|F[0-9]{1,2}|Keypad[0-9A-Za-z]*|LeftSuper|RightSuper|Menu)\b[^;]*=[^=]" "$repo" \
    --include='*.cpp' --include='*.hpp' --include='*.h' | grep -v third_party | grep -E "constexpr|static const|enum|namespace Key|struct Key"
  grep -rnE "Gamepads::(SetMotors|Vibrate)|namespace Gamepads|ScriptInput|SUPERSONIC_SCRIPT_API_MINOR" "$repo" --include='*.cpp' --include='*.hpp' --include='*.h' --include='*.mm' | grep -v third_party
done
```

**Expect (the second grep):** nothing that defines a `Gamepads` backend of the game's own (neither game does: Penumbra's Android and iOS builds use the engine's), and the places a game pins the ABI (`SUPERSONIC_SCRIPT_API_MINOR` at 8,
`sizeof(SupersonicScriptInput)` at 8 pointers) if it has any: those move to 10 and 11 pointers when the pin moves (and to the merged number after the Wave 2 merge). **A hit in the first grep** that defines `F11` (or another of
the names) in a scope the engine's `Key` is also in is a compile error to fix in the game, not in the engine.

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

`test_input`, `test_pads`, `test_inputmap`, `test_json`, `test_scripts` and `test_scriptabi` print their check counts (374, 564, 1,892, 103, 259 and 796 on the cloud; `test_replay` 1531; `test_inputmap` prints 1,891 on Windows and macOS and one more under a comma-decimal locale, and `test_scripts` 216 without the sample plugin); the replay pins of `tools/check.sh replay` and `physics_bench`'s checksums are listed in the card's "As built" and are unchanged.

```bash
bash tools/check.sh replay      # MainScene 4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0; TimeStutter 6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f; and the other two scenes
bash tools/check.sh bench       # stacks d4249878ec95c880, queries cbcced82187a528c, chains 1742f35dae6322aa, triggers 3c82297a7731e98e
```

**Expect:** the same values. **A moved value is a defect of S12 and the most important thing this document can find**: the default processing, the replay writer and the corpus recordings are the three places a pad change
could reach a pinned value.

### 4. A real controller on the desktop (a person with a pad, ten minutes)

Build a Release `SupersonicEngine`, run it from the repository root with a pad connected, and watch the log. **First:** the log carries `[Input] Gamepad scan done in N ms; a gamepad is connected.` (or `no gamepad`) once, as it
did. **Then, with the editor's pad monitor (Window > Input Map, open the "Pads" header: one block per connected slot, a line "Pad N: free" for the rest) or a game of your own that prints `Input::PadMask()`:** (a) one pad is slot 0; (b) plug a second, it is slot 1; (c) unplug the FIRST, the second stays slot 1 and `Count()`
reports one pad (with two pads of ONE model, two Xbox pads for instance: this is the case the review pass fixed, and the one worth a person's ten minutes); (d) plug a third (or the first again), it takes slot 0 (the first again takes it back); (e) a pad that is not in GLFW's mapping database is not listed at all, as before; (f) hold a stick off centre
while a trigger is released and read `GetAxis` of a trigger binding: +0.0 at rest. Run `--hidden`: no pad, `PadMask()` 0.

**Expect** the sentences above. **A failure means:** (c) is the one the whole design is for: if the second pad becomes slot 0 the identity (`GLFW GUID hash + ordinal`) is not stable on that machine, and the lines the
scan prints for each slot change (`[Input] Pad slot 1: <name> (joystick 2).`, `[Input] Pad slot 0 is free.`) are the finding. Two pads of the SAME model are told apart by the order they appeared in (`PadIdentities`, the review pass: the second keeps its slot when the first is unplugged, which the first version did not do): with TWO identical pads, unplug the first and the second must stay slot 1 (c); unplug BOTH and plug them back in the other order and they swap, which is expected, since nothing tells two identical pads apart.

### 5. Android and iOS compile (an agent with the SDK, or the owner's PC for Android)

```bash
# Penumbra's own Android build script against this engine, then Magic Portals' Apple jobs
```

**Expect:** the engine's `platform/android/` and `platform/ios/` files compile with no new warning. **WRITTEN AND NOT BUILT** is the status of every line in them until this step runs; the edits are the mechanical ones the
snapshot change forces (`AndroidApp.cpp` `FillRawInput` and `GetGamepadSlot` / `GamepadSlotMask`, `AndroidGamepads.cpp` `GetSlot` / `SlotMask`, the same three in `IOSApp.mm`, `IOSApp.hpp` and `IOSGamepads.cpp`).
Stage E adds to the same files: `AndroidApp.cpp` (`askActivityToVibrate`, `Android::SetPadMotors`, `Android::Vibrate`), `SupersonicActivity.java` (`vibrateDevice`), `AndroidGamepads.cpp`, `IOSApp.mm` (CoreHaptics),
`IOSGamepads.cpp` and the iOS link list; steps 11 and 12 run them.

### 6. Both games against the new engine pin

Run Penumbra `test_pn_render_input`, `test_pn_render_hud`, `test_pn_render_touch` and `test_pn_all`; Magic Portals `test_mp_contact_order`, `test_mp_desktop`, `test_mp_langlayer`, `test_mp_layer`,
`test_mp_picker`, `test_mp_pictures`, `test_mp_restart`, `test_mp_routes`, `test_mp_startflow`, `test_mp_splashflow` and `test_mp_splash`.

**Expect:** no golden moves and no compile error: neither game uses the changed fields, and a replayed tick now carries `padMask` 0, which no Magic Portals code reads. **A moved golden is a defect of S12.**

### 7. The `.inputmap` asset and the default map (an agent, any machine, no pad needed, ten minutes)

```bash
ctest --test-dir build -C Release -R "test_inputmap|test_gameruntime|test_input|test_pads" --output-on-failure
./build/Release/SupersonicEngine.exe --hidden --frames 120 --fixed-step --window 1280x720 --scene assets/scenes/MainScene.scene --screenshot map.png
```

```powershell
ctest --test-dir build -C Release -R "test_inputmap|test_gameruntime|test_input|test_pads" --output-on-failure
.\build\Release\SupersonicEngine.exe --hidden --frames 120 --fixed-step --window 1280x720 --scene assets/scenes/MainScene.scene --screenshot map.png
```

**Expect:** the four suites pass; the engine's log carries `[InputMap] Applied assets/input/default.inputmap (7 actions, 4 axes).` once and exits 0; the picture is the one a build before S12 draws (the map is the default
bindings, held equal by a test). **A failure means:** if the log line is missing the editor path did not find `assets/input/default.inputmap` (the working directory is not the repository root); if `test_inputmap`'s
Save and Load round trip fails on Windows, the finding is `AtomicFile`'s rename over an existing file (the cloud has never run it on Windows; `core/AtomicFile.cpp` is the place to read).

Then a packaged game that names a map: copy `assets/input/default.inputmap` to `assets/input/mine.inputmap`, change `Jump`'s key to `J`, put `"InputMap": "assets/input/mine.inputmap"` in a copy of the game's
`game.manifest`, run it, and in the log expect `[InputMap] Applied assets/input/mine.inputmap (7 actions, 4 axes).`; with a missing file expect `[InputMap] ... The default bindings stay.` and a run that still starts.

### 8. The Input Map panel, with a mouse and a pad (a person, fifteen minutes)

```bash
./build/Release/SupersonicEngine.exe        # from the repository root; Window > Input Map (or a double click on assets/input/default.inputmap in the content browser)
```

Do each and write down what happened:
(a) the panel lists 7 actions and 4 axes, with the file's path at the top; (b) **Rebind** on Jump's `Key Space` shows "Press the control you want... (Esc cancels)", a press of `J` replaces the source and "(unsaved)" appears;
(c) the same, then Esc: nothing changes and the prompt goes; (d) **Add source** on `Fire`, then push a stick or a trigger past half way (with a pad): a `Pad ... at or above 0.5` source appears; (e) rebind `Interact` to
`Space`: under the source `Also used by: Jump` appears in amber; (f) **Set +** and **Set -** on an axis's key pair take a key each; (g) the Left stick's dead zone slider moves and Saturation is held above it;
(h) **Save** writes the file (`git diff assets/input/default.inputmap` shows the change; **put the file back** afterwards); (i) with the panel clean, edit the file in a text editor and save it: the panel follows; with it
edited, the same outside edit leaves the copy and says "The file changed on disk while this copy has unsaved edits." with **Reload from disk**; (j) **Apply to running game** while in Play moves the live bindings (hold
`J` and watch an input monitor, or a scene whose script reads `Jump`); during a `--replay` it APPLIES too (the review pass corrected this line: `Input::ApplyMap` refuses only INSIDE a replayed tick, and a button click is a frame between ticks; the replay reads the names its recording holds, so a rebound `Jump` reads as never pressed there and the replay still reproduces; the refusal's wording says "inside a replayed tick", which a click cannot reach, and `test_inputmap` reaches it); (k) open the **Pads (n connected)** header with a pad connected: the sticks' grey dot follows the device and the green one follows what a binding reads (it stays at the centre while the grey one is inside the amber ring); the trigger bars read 0 at rest and 1 pulled; the "Down:" line names the buttons held; unplug the pad: its block turns into "Pad N: free"; change a stick's shape to Radial in Sticks and Apply: the ring becomes a circle.

(l) **unsaved edits are kept** (the review pass): with "(unsaved)" showing, close the window (the x, or Window > Input Map) and open it again, or double click the SAME `.inputmap` tile in the content browser: the edits are still there; double click ANOTHER `.inputmap` file: a message in the panel's status line names both files ("<path> has unsaved edits: save or revert them before opening <other>.") and nothing changes; the **Revert** button beside "(unsaved)" puts the file's text back and the mark goes; (m) **a mouse click is not a binding while it is on the panel** (the review pass; the first version bound `Mouse Left` to whatever was being rebound the moment you clicked Cancel): click **Rebind** on an action's source, then click **Cancel** with the mouse: the listen ends and the source is unchanged; click Rebind again and then click **Remove** on the same row: the source is gone and nothing was bound; click Rebind and press a mouse button with the pointer OUTSIDE the panel (the viewport, or the desktop beside the window): `Mouse ...` becomes the source, and on an AXIS row a mouse button is not offered at all; with the pointer over the panel, `Esc` and a key still end the listen as before; (n) with two actions that share a key (for instance after (e)), "Also used by:" lists the other on each, and removing the shared source from one clears the line on the other within a frame.

**Expect** (a) to (n) as written. **A failure means:** (l) and (m) are the review's: a click that binds `Mouse Left` means `m_pointerOver` is false while a button is held (`ImGuiHoveredFlags_AllowWhenBlockedByActiveItem` is what keeps it true; the cloud tested the flag with a synthetic pointer, never a real mouse); a panel that loses edits on reopen means `InputMapPanel::Open`'s dirty rule (a name with a line break cannot be typed into a one-line box, so that refusal is the model's and `test_inputmap` holds it); (b), (c) and (d) are the ones that need real devices: a listen that hears nothing means `Input::PollListened` is not seeing the live snapshot (check `--hidden`, which
reads no live input, was not used); a stick that keeps being heard before it is touched means a drifting stick past half deflection: write the model of the pad down, it is the finding.

### 9. Desktop rumble, Windows, one XInput pad (a person with an Xbox-style pad, ten minutes)

Build the sample plugin (`GameScripts` is built beside the engine). Run the engine from the repository root, open `assets/scenes/MainScene.scene`, select any entity, add a Script component naming `PadPresenceScript`,
press Play and press **X** on the pad (the default map's `Interact`; `E` on the keyboard does nothing to a pad).

**Expect:** the log says `[Input] Rumble: joystick <n> is XInput user <m>.` once when the pad is found; pressing X shakes the pad for a quarter of a second (low motor strongly, high motor lightly); alt-tab away while it
shakes: it stops; pause play in the editor while it shakes: it stops; pressing X in a replayed run (`--replay` of a recording you made with `--record`) shakes nothing. With **two** XInput pads the log says `2 XInput pads are
connected, and GLFW does not say which XInput user index is which joystick: none will rumble.` and neither shakes: that is the rule and not a defect (the owner's open question is whether to read GLFW's private index
instead). A pad of another make (DualShock, Switch Pro through GLFW) is not XInput: it does not shake and nothing is logged beyond the slot line. **The review pass added two legs:** (1) with the one XInput pad shaking (press X: a quarter of a second is short, so run `PadPresenceScript` with a longer shake, or hold Interact in a scene that re-asks every tick), connect a SECOND XInput pad: the first pad must stop within a frame (`Refresh` sends it one zero command when it can no longer be driven; before, it kept shaking until its length ran out or for ever if it was long); (2) unplug the pad while it shakes and plug it back: it does not start shaking again by itself (a refused command is asked again at most five times, and a pad that is gone is not asked at all). **A failure means:** a pad that shakes and does not stop at exit is the
finding that decides whether XInput keeps the last vibration after a crash (the code zeroes it on focus loss, on pause and at shutdown, and not on a crash).

### 10. Windows rumble backend compile (an agent, with step 2)

`src/platform/GamepadsWin32.cpp` and `GamepadsWin32.hpp` and the `#if defined(_WIN32)` lines of `src/platform/Gamepads.cpp` are **written and compile-checked only with MinGW's `-fsyntax-only`**. They load
`xinput1_4.dll` (then `xinput1_3.dll` and `xinput9_1_0.dll`) at run time and link nothing new. **Expect:** the MSVC build of step 2 has no warning from them under `/W4 /WX`. **A failure means:** the first error is the
finding; likeliest is a `GetProcAddress` cast (`reinterpret_cast` of a `FARPROC` to the function pointer type) or an `int`/`DWORD` comparison under `/W4`.

### 11. Android: the vibrator, a pad and the phone (an agent with the SDK and a person with an Android phone and a pad, thirty minutes)

Build Penumbra's (or any game's) Android package against this engine, with `<uses-permission android:name="android.permission.VIBRATE" />` in its manifest and an activity that is or extends `SupersonicActivity`.
**The review pass added:** the log carries one line per pad, the first frame it is seen, `[Android] Gamepad slot N can rumble.` or `[Android] Gamepad slot N has no vibrator.` (a zero-length `vibrateDevice` call asks without shaking: `canRumble` was never set on Android before, so `Input::Rumble` dropped every request for a mobile pad); a pad that says `has no vibrator` must not shake and `PadCanRumble(slot)` must be false for it. **Expect:** it builds with no new warning (`SupersonicActivity.java`'s `vibrateDevice`, `AndroidApp.cpp`'s `askActivityToVibrate`, `Android::SetPadMotors` and `Android::Vibrate`); on the device, with a Bluetooth pad that
has a motor, a script's `rumble` on pad 0 shakes the pad (one vibrator per Android input device, so the stronger of low and high is used), and `vibrate` shakes the phone itself; without the permission nothing shakes
and nothing crashes (the Java method catches `SecurityException`); with a plain `NativeActivity` the log says `Vibration: the activity is not SupersonicActivity; no pad or phone will vibrate.` once. **A failure
means:** a crash in the JNI call is the finding (the method signature `(IJF)Z` must match `vibrateDevice(int, long, float)`).

### 12. iOS: CoreHaptics (an agent with a Mac and Xcode; a person with an iPhone and a MFi or DualSense pad)

`src/platform/ios/IOSApp.mm` (`PadHaptics`, `IOS::SetPadMotors`), `IOSApp.hpp`, `IOSGamepads.cpp` and the iOS link list of `CMakeLists.txt` (`-framework CoreHaptics`) are **never compiled**. **The review pass added** `IOS::PadHasHaptics(slot)` (`controller.haptics != nil` under `@available(iOS 14.0, *)`), which `canRumble` and the panel's slot view read: **Expect:** Magic Portals'
Apple jobs build with no new warning; `RawPadState::canRumble` is true for a pad with haptics and false for one without, and for every pad on iOS 13; on a device with a pad that has haptics (`GCController.haptics`), `rumble` on pad 0 vibrates it; iOS 13 builds do not crash (the CoreHaptics path is behind `@available(iOS 14.0, *)`);
the phone's `vibrate` does nothing on iOS (the card's default). **A failure means:** the first compile error; and a pad whose `haptics` is nil must leave `canRumble` false and shake nothing.

### 13. The pad mask in a replay, on a second CPU (an agent, the laptop, ten minutes)

```bash
bash tools/check.sh replay
```

**Expect:** the pins of step 3, unchanged. The pad-free recordings are byte-for-byte version 2 files; a recording made with a pad connected is version 3 and carries `pads <hex>` on its first tick. To see one, record a
run with a pad (`--record pads.replay`) and `grep -n "pads\|^SUPERSONICREPLAY" pads.replay`: **expect** the magic line to say version 3 and the first tick to carry `pads 1` (slot 0 only); replay it on a machine with no
pad (`--replay pads.replay --frames 60 --fixed-step`): it must reproduce (`Replay reproduced N of N`). **A failure means:** a replay that diverges on the machine with no pad is the finding that matters most here
(`PadMask()` must answer from the recording); report the tick number.

### 14. The writer's point under a comma-decimal locale (an agent, any machine with a German, French or Serbian locale installed, five minutes)

```bash
# Linux: a locale must exist ("locale -a | grep -i de_DE"); if none does, make one in a scratch folder without installing anything:
mkdir -p /tmp/loc && localedef -i de_DE -f UTF-8 /tmp/loc/de_DE.UTF-8
LOCPATH=/tmp/loc ./build/tests/test_inputmap            # from the repository root
```

```powershell
# Windows: the German (Germany) code page is present on every machine with the language pack; the suite tries "German_Germany.1252" itself.
.\build\tests\Release\test_inputmap.exe                # from the repository root
```

**Expect:** `test_inputmap` prints 1,893 checks on Linux (1,892 without the locale) and 0 failures and ends with a plain pass: no `SKIPPED:` line, and ctest lists it as Passed. **A failure means:** a
`.inputmap` or a controls file written under a comma locale would not read back (`0,25` in a JSON number): the finding is `formatFloat` in `src/core/InputMap.cpp`. If the run ends with `SKIPPED: test_inputmap passed every check it made, but 1 case(s) could not run here and were NOT CHECKED`
(exit 77), the machine has no comma locale and the step is NOT CHECKED, which is a skip and never a pass.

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
| S12.07 | The `.inputmap` asset and the default map: suites, the log line, a packaged game naming a map | both | agent | step 7's Expect |
| S12.08 | The Input Map panel with a mouse and a pad (rebinding, conflicts, save, apply, the Pads monitor) | one | person | step 8's (a) to (k) |
| S12.09 | XInput rumble: one pad shakes, two pads none, stops on focus loss, pause and exit; nothing in a replay | one | person with an Xbox-style pad | step 9's Expect |
| S12.10 | `GamepadsWin32.*` builds under MSVC `/W4 /WX` | one | agent | no warning |
| S12.11 | Android: the vibrator for a pad and the phone, the `VIBRATE` permission, a plain `NativeActivity` | one | agent with the SDK; person with a phone and a pad | step 11's Expect |
| S12.12 | iOS: CoreHaptics builds and a pad with haptics vibrates | one | agent with a Mac; person with a device | step 12's Expect |
| S12.13 | A recording with a pad replays on a machine with none; the pins unchanged on the second CPU | both | agent | step 13's Expect |
| S12.14 | `test_inputmap` under a comma-decimal locale (the writer's forced point) | one | agent | step 14's Expect: one check more than without the locale, no `SKIPPED:` line |
| S12.15 | Two pads of ONE model: unplugging the first leaves the second in its slot (`PadIdentities`) | one | person with two identical pads | step 4 (c) with two of one model |
| S12.16 | The Input Map panel with a real mouse: unsaved edits survive a reopen and another file waits, Revert, a click on Cancel or Remove binds nothing, a mouse button outside the panel binds | one | person | step 8 (l) and (m) |
| S12.17 | XInput: a second pad appearing stops the first one's motors; an unplugged pad is not asked again | one | person with two Xbox-style pads | step 9's two review legs |
| S12.18 | Android and iOS say whether a pad can shake (`canRumble`): the log line per pad, `PadCanRumble` false without a vibrator or haptics | one | agent with the SDK and a Mac; person with a phone and a pad | steps 11 and 12 review additions |

## Outcome

(empty: to be filled in by the local agent, on a branch, below this line)

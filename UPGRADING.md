# Upgrading

What a game has to do when it moves to a newer engine. This file is the ledger of
every change that a game could notice, written from the game's side.

## The policy

On 19 November 2026 the owner decided that **the engine may make breaking changes
whenever they make it better**, and that the cost of upgrading a game is not a
reason to hold a change back. Planning documents older than that (the 1 October
hardening plan is the clearest case) describe the earlier policy, in which anything
a game could notice was held for a decision. For engine changes that policy is
replaced. Those documents stay accurate as history and are not edited.

The price of the freedom is this file. **A breaking change with no entry here is the
one way to get this policy wrong**, because the game finds out by itself, later,
with a bisect.

Determinism stays the default
([docs/planning/2026-11-19-owner-decisions.md](docs/planning/2026-11-19-owner-decisions.md)).
That fixes the *property* (a run reproduces itself, bit for bit, on every machine),
not the *values*: a change that moves a `StateHash` value, a replay file or a golden
is allowed and is recorded here like any other, and a change that makes a run stop
reproducing itself is not.

## What counts, and how it is labelled

Four levels. The silent ones come first because they are the dangerous ones: a
compile error announces itself, and a changed picture does not.

| Level | The game sees | Typical cause |
|---|---|---|
| **Behaviour** (silent) | It builds and loads, and something is different: a picture, a physics result, a hash, a frame time | A new default, a fixed bug a game relied on, a shader change |
| **Data** (silent until loaded) | A saved scene, prefab, `.meta`, manifest, replay or save file loads differently or not at all | A changed key, format version or recording layout |
| **Compile** | The game stops compiling, and the compiler names the site | A renamed or removed type, function or header; a changed signature |
| **Build** | The CMake targets, options, toolchain floor, dependencies or shader build differ | A new required compiler, a renamed target, a new vendored library |

## What an entry carries

```
### <short title>            <commit hash(es)>            <date>
Level:      Behaviour | Data | Compile | Build   (more than one is fine)
Changed:    what is different, in one or two sentences
Affects:    which games, and where - files, symbols, test names - as far as known
To do:      what the game has to change, step by step
Fallout:    which of the game's tests or goldens are expected to move, and why
Migrator:   the tool or loader that does it for you, or "none"
Switch:     how to get the old behaviour back, or "none"
Verified:   which game suites were run against it, or "not run"
```

## Rules

1. **The entry goes in the same commit as the change.** A change without one does
   not merge.
2. **Write what the game will see**, not what the engine did. "Every picture is a
   little darker" is useful. "Replaced the encode" is not.
3. **Say "not run" when it was not run.** An honest unknown beats a missing entry.
   Where a game's own suite can be run against the new engine, run it and record
   the result: the failures it expects belong in the entry, and a failure that is
   not in any entry is a break nobody recorded.
4. **A shim or a migrator is welcome and never required.** It is not a reason to
   hold a change back, and neither is the lack of one.
5. **Newest first.** Entries live under *Unreleased* until a game's pin is bumped
   past them. Then they move under a heading naming the commit that game moved to.

## The games that build against this engine

The repository knows four. The owner confirmed on 19 November 2026 which two are
live: an entry's *Affects* and *Verified* lines are written for those two, and the
other two are not tracked.

| Repository | Status |
|---|---|
| Penumbra-and-the-Castle-of-Shadows-Enhanced | **live**: an entry says what it does to this game |
| Magic-Portals-Enhanced | **live**: an entry says what it does to this game |
| The-Wolf-Brigade | test bed: no entry is written for it, and its suites are not run for the ledger |
| HUSK | test bed: no entry is written for it, and its suites are not run for the ledger |

A test bed still builds against the engine, and a change that breaks one of them may
say so in a line; what it does not get is the work of an entry, a migrator or a
"Verified" run. Either can be promoted back to live by editing this table.

## Unreleased

The ledger starts here. Anything earlier than the oldest entry below is in `git log` and in
[docs/planning/](docs/planning/README.md). The two oldest entries (`The friction line joins main` and
`The improvements branch joins the friction line`) are the two engine lines joining, and each is
written for the game that was on the other line: a game on `main` (Penumbra) reads the first, a game on
`friction-fixed-tangent` (Magic Portals) reads the second. Their headings are the commit ranges they
cover, not the merge commit, because a commit cannot name its own hash; the follow-up commit that records
the pin move and the verification moves them under that hash (rule 5). Entries above them are the plan's
cards landing on the joined engine, newest group first.

### S12 review pass: same-model pads keep their slots (`PadIdentities`), the mobile backends say whether a pad can shake, a game's own Bind* calls are idempotent and are not the player's to save (`Input::CodeBoundMap`, `StickSetByCode`, `ApplyMapKeepingBinds`), and the `.inputmap` reader is stricter (`Json::ParseStrict`, `InputMap::IsPlainName`, `kMaxTextBytes`)    S12 review commits recorded in the tracker row, 13 December 2026
Level:      Behaviour (see the numbered items: a Bind* call made twice is one source, the player's controls file no longer carries what the game's code binds, a `.inputmap` that was read last-value-wins is refused, a binding name with a control character is refused, a map text past 8 MiB is refused, a dead zone of 0.95 now reads), Data (a `controls.inputmap` written by the first S12 build may carry sources the game's code adds again: it still reads, the doubled sources are dropped by the Bind* dedupe at the next start and the file is rewritten clean by the next save), Compile (additive: new functions and one new class, below; `Json::Parser`'s constructor gains a defaulted flag; `InputMapPanel::Pump` gains a defaulted parameter), Editor only (item 6: the Input Map panel).
Changed:    (1) PAD SLOTS. `PadIdentities` (`core/PadSlots.hpp`) gives every connected device a model-plus-ordinal identity that is assigned when the device appears and kept while it is present, so two pads of one model keep their slots when the first is unplugged. Before, the identity was the ordinal among the pads PRESENT, which renumbered the survivor to ordinal 0 and handed it the unplugged pad's slot ("player 2 became player 1"). `platform/Gamepads.cpp` builds a model per joystick id, runs `PadIdentities::Update` and passes the identities to `PadSlots::Update`; the slot rule itself did not change. (2) CAN IT SHAKE. `RawPadState::canRumble` was never set by the Android or the iOS backend, so `Input::PadCanRumble` was false on every mobile pad and `Input::Rumble` was dropped there before a motor was asked. Android sets it on the first frame a pad is seen (a zero-length vibrate on the pad's device answers whether it has a vibrator: no Java change) and iOS from `controller.haptics` (`IOS::PadHasHaptics`, iOS 14+). WRITTEN, NOT BUILT here: a source-text case holds that every backend that fills a pad says whether it can shake. (3) BIND IS IDEMPOTENT. Every `Input::BindAction*` and `BindAxis*` call skips a source the name already has, so a call made twice is one source. On an axis the digital sources are summed before the clamp, so `BindAxisKeys("X", D, A)` three times plus `(Right, Left)` read +1 with D and Left held where one of each reads 0. (4) WHAT THE CODE BINDS IS NOT THE PLAYER'S. `Input` remembers the sources the Bind* calls really added and the sticks `SetStickProcessing` set (`CodeBoundMap()`, `StickSetByCode(stick)`; `ApplyMap` keeps an entry only while the new tables still hold it and a stick's mark only while the map hands the same value back; `ClearBindings` forgets; `LoadDefaultBindings` records none). `SaveControlOverrides` writes the live bindings minus those sources (and with a code-set stick standing as the authored map has it), so a game that binds an extra key in `OnAttach` no longer finds it written into the player's file and bound twice at every start, and a save after no change of the player's removes the file. Before, the file grew by the code's sources each session until a binding passed 32 sources and every later save was refused for good. `ResetControlOverrides` applies the authored map through the new `Input::ApplyMapKeepingBinds`, so the code's sources and sticks stay bound (before, a reset lost them). A stick put back to the engine's default over an authored one cannot be written (the file records only what differs from the default); a warning says so. (5) THE FILE. A dead zone of exactly 0.95 (the documented upper bound) was refused by `InputMap::Parse` and `Save` ("is 0.95, outside 0..0.95": the double was compared with a float bound); it reads and saves now. `InputMap::Parse` uses `Json::ParseStrict`, which refuses a key given twice in one object (the plain parser keeps the last value, so a file could carry a hidden, too-new `"Version"` before a readable one). A binding name with a control character other than a tab (`InputMap::IsPlainName`) is refused by `Parse` and ignored by every `Bind*` and by `ApplyMap`: the recording writes `action <name>` as the rest of a line, so a name with a line break could add recording lines. A text past `InputMap::kMaxTextBytes` (8 MiB) is refused before it is parsed, and `Load` checks the size first. (6) THE INPUT MAP PANEL (editor only). `InputMapPanel::Open` no longer replaces unsaved edits: the file the copy is of shows again as it is (Window > Input Map closed and opened the same file used to discard the edits), and another file is refused with a message naming both until the copy is saved or reverted (a new Revert button beside "(unsaved)", which is `Reload`). A mouse button heard while the pointer is over the panel's own window is a click on one of its buttons and no longer binds (the listen goes on; press a mouse button outside the window to bind one); `Pump` takes that as a parameter (default false, so a caller that has none behaves as before). A listen remembers the binding and the source it was armed for and binds nothing when the list changed under it; the list edits are functions of the class now (`RemoveBinding`, `RemoveSource`, `AddBinding`: they end a listen, and a name with a control character is refused) and `Listen` arms nothing for a binding or source that is not there. `ApplyToRunning`'s refusal says what is true: only a call INSIDE a replayed tick is refused, and a frame between the ticks of a replay may apply a map (the replay reads the names its recording holds).
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): neither names an `InputMap` and neither saves a controls file, so (4) and (5) change nothing for them; both call `Bind*` and are touched only by (3), which changes nothing for a call made once. A game with a controls screen that follows the documented pattern is the one that benefits from (4). Their desktop pad slots are as before except that a second pad of one model keeps its slot when the first is unplugged (1).
To do:      Nothing to keep building. A game that adds binds in code AFTER `ApplyStartupInputMap` needs nothing: those are the code's and are left out of the player's file. One that wants the player to be able to REMOVE such a bind cannot: it is not in the file. A game that read `Input::CurrentMap()` after its binds and wrote its own controls file should use `SaveControlOverrides` or subtract `Input::CodeBoundMap()`. A game's Android manifest needs the permission of stage E for (2) to say yes.
Fallout:    A test that binds one source twice and expects two sources reads one. No replay checkpoint, corpus line, bench checksum or picture of the engine moved.
Migrator:   none.
Switch:     none.
Verified:   Cloud only (GCC 13.3, Clang 18.1.3, Release, `SUPERSONIC_WERROR`): every item has a case that failed first on an assertion (1: `test_pads` 8 failures against a stub that ignored the ordinal, `/home/user/w2-evidence/S12/rv-failing-first-identities.txt`; 2: 4 against the mobile sources as they were, `rv-failing-first-canrumble.txt`; 3 and 4: `test_inputmap` 26, `rv-failing-first-codebound.txt`; 5: `test_inputmap` 41, `rv-failing-first-inputmap-file.txt`, and `test_json`'s strict parse, which needed a symbol that did not exist). NOT RUN: the Android and iOS backends (WRITTEN, NOT BUILT), a real pad, the MSVC build, a game's own suites.

### S12 stage E: rumble and the phone's vibrate (`PadRumble`, `Input::Rumble`, `StopRumble`, `Vibrate`, `PadCanRumble`, `AdvanceRumble`, `TakeVibrate`, `PumpRumble`, `Gamepads::SetMotors` and `Vibrate`), script ABI 14.10 (PROVISIONAL number: `padConnected`, `rumble` and `vibrate` on `SupersonicScriptInput`), the sample plugin's `PadPresenceScript`    S12 stage E commits recorded in the tracker row, 12 December 2026
Level:      Compile (additive: new functions, a header-only struct `RumbleCommand`, two functions of `platform/Gamepads.hpp` that a backend of its own must now define), Behaviour (additive: a script built against 14.10 may rumble; a game that never calls the new functions changes nothing), ABI (a MINOR: `SupersonicScriptInput` grows from 8 to 11 pointers, `SUPERSONIC_SCRIPT_API_MINOR` 8 to 10, an append and no existing call changed meaning).
Changed:    (1) `core/PadRumble.*` is the policy, with no clock and no device: a request replaces the slot's earlier one, strengths are held to 0 to 1 and a length to 10 seconds, the countdown starts at the first frame after the request and runs only while the window has focus, and only slots whose command CHANGED are reported, so a stop reaches a pad only if this process commanded it something. (2) `Input::Rumble(slot, low, high, seconds)`, `StopRumble(slot = -1)` and `Vibrate(seconds, strength)` return NOTHING (a tick cannot learn whether a motor exists or ran) and drop a request for an empty slot, a pad with no motor, NaN, no length or no strength (a stop), while a recorded tick is replayed and while live devices are ignored; `PadCanRumble(slot)` is a frame-level question for menus (not on the script table). `Input::PumpRumble(now, sink)` is what the app calls once a frame directly after `InputPolling::Poll` (and once at shutdown after `StopRumble(-1)`), sending the changed slots to `Gamepads::SetMotors` and a pending vibrate to `Gamepads::Vibrate`; `PlayMode::Pause` and `Stop` stop every pad. (3) `Gamepads::SetMotors(slot, low, high)` and `Gamepads::Vibrate(seconds, strength)` are new functions of `platform/Gamepads.hpp`: desktop does nothing in this commit (Windows' XInput backend, Android's vibrator and iOS's haptics are in the commits that follow it and none was built by the cloud). (4) SCRIPT ABI 14.10, provisional number (the plan gives the input appends 14.11 with S13 and S14, and 14.9 and 14.10 to S6 and to S10 and S11, which this branch does not have; the merge renumbers): `padConnected(opaque, pad) -> int` (a TICK query, answered from the recorded mask on a replay, 0 outside 0 to 3), `rumble(opaque, pad, low, high, seconds)` and `vibrate(opaque, seconds, strength)` (outputs, `void`), appended after `cursorMode` at slots 8, 9 and 10; the pins, the history entry and `test_scriptabi`'s table (a 14.9 row that repeats 14.8, S6's not being on this branch, and a 14.10 row) say so. (5) The sample plugin registers a new script, `PadPresenceScript` (the count of pads and their mask in the script's own state, and a short shake of pad 0 on the Interact action): `GameScripts` now registers 18 scripts, 17 before.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): neither calls a new function, so neither changes behaviour. A game's plugin built against 14.8 loads in an engine of 14.10 and has no pad calls; one built against 14.10 is refused by an older engine. A game that implements `Gamepads` itself (neither does: Penumbra's Android and iOS builds use the engine's backends) must define `SetMotors` and `Vibrate`. Magic Portals' recorded `vibrate` values (earthquake.json) can now be sent to `Input::Vibrate` on Android: a game decision, nothing is wired.
To do:      Nothing to keep building. A game that wants rumble calls `Input::Rumble(slot, low, high, seconds)` from a tick or a menu and may offer a vibration option where `Input::PadCanRumble(slot)` is true; a script uses `ctx->input->rumble`. An Android game's own `AndroidManifest.xml` needs `<uses-permission android:name="android.permission.VIBRATE"/>`, and its activity must be (or extend) `SupersonicActivity` for the vibrator calls to find their method; a plain `NativeActivity` rumbles nothing and logs it once.
Fallout:    A game suite that pins `SUPERSONIC_SCRIPT_API_MINOR` at 8 or `sizeof(SupersonicScriptInput)` at 8 pointers moves to 10 and 11 (the engine's own pins moved the same way: `test_scripts`, `test_scriptabi`); a test that counts the sample plugin's scripts (the load line `with 17 script(s)`) reads 18. No replay checkpoint, corpus line, bench checksum or picture moved.
Migrator:   none.
Switch:     none.
Verified:   Cloud only (GCC 13.3, Clang 18.1.3, Release, `SUPERSONIC_WERROR`): the new `test_pads` cases failed first (80 failures against stubs of `PadRumble` and the `Input` functions, `/home/user/w2-evidence/S12/failing-first-pads-stageE.txt`; the pause and stop of play, `failing-first-pads-playmode.txt`; the ABI cases do not compile against the old header, `failing-first-pads-abi.txt`). NOT RUN: any real motor (XInput, Android's vibrator, iOS's haptics), a second CPU's replay, the MSVC build; the Windows, Android and iOS code is WRITTEN AND NOT BUILT (`docs/planning/2026-12-09-s12-local-handoff.md`).

### S12 stage D: the editor's Input Map panel (`InputMapPanel`, Window > Input Map, a `.inputmap` tile in the content browser), `DescribeInputSource` and `AdoptListenedSource`    S12 stage D commit recorded in the tracker row, 12 December 2026
Level:      Editor only (a new panel and one new tile type), Compile (additive: `EditorLayer::OpenInputMap`, `SetAssetWatcher`, `NotifyAssetChanged`, `GetInputMapPanel`, two functions in `core/InputMap.hpp`, `Input::PadAxisValue`). No behaviour of a running game, no file format and no pinned value moves.
Changed:    (1) `src/editor/InputMapPanel.*`: Window > Input Map opens `assets/input/default.inputmap`; a double click on a `.inputmap` tile of the content browser opens that file. The panel edits a working copy (the running bindings move only on Apply), rebinds by listening, shows conflicts, edits the two sticks' processing, adds and removes actions, axes and sources, and saves through `InputMap::Save`. The file is watched: a clean copy follows an outside edit, an edited one is kept and says so. (2) `DescribeInputSource(source, forAxis)` and `AdoptListenedSource(map, isAxis, binding, source, part, heard, why)` in `core/InputMap.hpp` are the pure rules the panel calls (what a heard control becomes in an action and in an axis). (3) `ContentBrowserPanel::ConsumeInputMapClick`. (4) `tests/inputmap_panel_host.cpp`, a host like `collider_tool_host` that opens the panel on a real window for `--screenshot-ui`. (5) The panel's "Pads" section is the input debugger: each slot's sticks with the live dead zone drawn in its shape and size, the raw dot beside the dot a binding reads, both triggers and the buttons held. It reads the frame's snapshot through two pure functions (`ReadStick`, `DescribePadButtonsDown`, in `editor/InputMapPanel.hpp`) and one new frame-level query, `Input::PadAxisValue(slot, padAxis)` (what a binding on that slot would read: a stick through its processing, a trigger as 0 to 1; not recorded, not on the script table).
Affects:    Nothing in Penumbra or Magic Portals: the editor panel is not in a packaged game, and neither game calls the new functions.
To do:      Nothing.
Fallout:    None expected; none in the engine's pinned values.
Migrator:   none.
Switch:     none.
Verified:   Cloud only (GCC 13.3, Clang 18.1.3, Release, `SUPERSONIC_WERROR`): the new `test_inputmap` cases failed first (25 checks against stubs of the new functions, `/home/user/w2-evidence/S12/failing-first-inputmap-stageD.txt`; the pad monitor's, 22 checks against stubs of `ReadStick` and `DescribePadButtonsDown`, `failing-first-padmonitor.txt`, and `Input::PadAxisValue`'s 6 against a stub, `failing-first-padaxisvalue.txt`); the panel was drawn on a real window under Xvfb and lavapipe with `inputmap_panel_host --screenshot-ui` (`/home/user/w2-evidence/S12/shots/`, the listening prompt included). NOT RUN: clicking, dragging and listening with a person's hands (a hidden window has no pointer), a real controller, the MSVC build.

### S12 stage C: rebinding (`Input::BeginListening`, `PollListened`, `CancelListening`, `Listening`, `Conflicts`, `ListenFilter`), `InputMap::DiffAgainst`, `Overlay`, `Conflicts` and `IsEmpty`, the player's controls file (`ControlOverridesPath`, `SaveControlOverrides`, `ResetControlOverrides`, `AuthoredInputMap`), `ApplyStartupInputMap`'s title and overrides parameters    S12 stage C commit recorded in the tracker row, 12 December 2026
Level:      Compile (additive: new functions and a struct; `ApplyStartupInputMap` gains two defaulted parameters), Behaviour (NONE unless a game opts in: only a packaged game whose manifest names an `InputMap` reads a controls file, and none does today), Data (a new optional file, `controls.inputmap`, in the game's user-data folder).
Changed:    (1) `Input::BeginListening(ListenFilter)` arms a listen for a key, mouse button, pad button or pad axis (each can be filtered out, and one slot named); what is held at that moment is ignored until it is let go; `PollListened(InputSource&)` returns the first new press once and disarms; Escape disarms with no answer; `CancelListening` and `ClearBindings` disarm; both queries are frame-level (live devices, not on the script table) and return false while `ReplayingTick()`. A pad axis counts at half deflection of its PROCESSED value. (2) `Input::Conflicts(source, exceptName)` and `InputMap::Conflicts` (pure) list every other action and axis using the same physical input, slot-aware. (3) `InputMap::DiffAgainst(base)`, `Overlay(overrides)` and `IsEmpty()`. (4) `ApplyStartupInputMap(manifestMap, isGame, title, overridesPath)` applies the player's `controls.inputmap` over the authored map for a packaged game whose manifest names one, logging and ignoring a file that does not read; `SaveControlOverrides(path, error)` writes the live bindings' difference from the authored map (and removes the file when none), `ResetControlOverrides` removes it and re-applies the authored map; `ControlOverridesPath(title)` is `UserDataDirectory(title)/controls.inputmap`. (5) `InputMap::Save` refuses text that would not read back (past a limit, say) and writes nothing.
Affects:    Nothing in Penumbra (pin 1a05128) or Magic Portals (pin 1fc77be): neither names an `InputMap`, so neither reads a controls file, and neither calls a new function.
To do:      Nothing. A game with a controls screen binds the buttons to `BeginListening`/`PollListened`, shows `Conflicts`, applies the result with `Input::ApplyMap` and calls `SaveControlOverrides(ControlOverridesPath(title), error)`. A stick put back to the default over an authored map that moved it cannot be saved (no "unset").
Fallout:    None expected in either game's suites; none in the engine's pinned values.
Migrator:   none.
Switch:     none needed (opt-in).
Verified:   Cloud only (GCC 13.3, Clang 18.1.3, Release, `SUPERSONIC_WERROR`): the new `test_inputmap` cases failed first (46 checks against stubs of the new functions, `/home/user/w2-evidence/S12/failing-first-inputmap-stageC.txt`). NOT RUN: a real controller; a real pad's trigger and stick feel against the 0.5 threshold.

### S12 stage B: the `.inputmap` asset (`InputMap`, `InputNames`), `Input::ApplyMap` and `CurrentMap`, the manifest's `InputMap` key, `assets/input/default.inputmap`, a larger `Key` table    S12 stage B commit recorded in the tracker row, 12 December 2026
Level:      Data (a new optional manifest key and a new asset type; a manifest without the key reads and writes exactly as before), Compile (additive: new headers, two new `Input` functions, `GameManifest::inputMap`, thirty-odd new `Key` constants that mirror GLFW's), Behaviour (NONE for a packaged game that names no map; the editor and a headless run of a scene that is not a packaged game now apply `assets/input/default.inputmap`, which a test holds equal to the default bindings).
Changed:    (1) `core/InputMap.hpp`: `InputMap { actions, axes, sticks[2] }` with `Parse`, `Serialize`, `Load`, `Save`, strict and bounded (`kMaxBindings` 512, `kMaxSources` 32, `kMaxNameLength` 64), every refusal naming the element's path. `core/InputNames.hpp` is the one table of key, mouse button, pad button and pad axis names. (2) `Input::ApplyMap(map)` replaces the live action and axis tables and both sticks (an unbindable source is skipped, a replayed tick refuses it and changes nothing) and `Input::CurrentMap()` reads them back. (3) `GameManifest::inputMap` and the manifest key `InputMap` (a path relative to where the game runs, read and written only when set). `ApplyStartupInputMap` is called after `LoadDefaultBindings` by `SupersonicApp` and `SimulationHost`: a packaged game applies the map its manifest names and nothing else (a file that cannot be read is logged and the defaults stay), the editor and a headless scene run apply `assets/input/default.inputmap`. (4) `assets/input/default.inputmap` is what `LoadDefaultBindings` binds, as a file; the packager copies the `assets/input` folder. (5) `Key::` gains the rest of GLFW's table (Semicolon, Equal, the brackets, Backslash, GraveAccent, Insert, Delete, Home, End, PageUp, PageDown, CapsLock, ScrollLock, NumLock, PrintScreen, Pause, F1 to F25, Keypad0 to Keypad9 and the keypad operators, LeftSuper, RightSuper, Menu): values equal GLFW's and to the numbers a game already wrote.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be) define no `.inputmap`, set no `InputMap` key and read none of the new names. A game that defines its own constant with one of the new `Key::` names inside a `using namespace` of the engine's `Key` would clash: Magic Portals defines F11 itself at `game/MagicPortalsLayer.cpp:1338-1342` (found by the plan's search of that pin; the games are not on the cloud box, so whether it is in a scope that can clash with the engine's new `Key::F11` is not known here: the owner's agent greps both games for the new names, handoff step 1).
To do:      Nothing. A game that wants its controls as a file writes `assets/input/<name>.inputmap`, names it in `game.manifest` as `"InputMap": "assets/input/<name>.inputmap"`, and keeps binding its own extras in `OnAttach` (they add on top).
Fallout:    Expected to move in either game's own suites: none. In the engine: the Testing table gains `test_inputmap` (85 suites to 86) and `test_gameruntime` gains one case. No pinned value of this repository moves.
Migrator:   none.
Switch:     A packaged game that names no map is unchanged; one that names a map can drop the key. The editor's default map is the defaults, so there is nothing to switch.
Verified:   Cloud only (GCC 13.3, Clang 18.1.3, Release, `SUPERSONIC_WERROR`): `test_inputmap` failed first (15 failures against the tree with no default map file and an `ApplyMap` that rejected a NaN threshold, `/home/user/w2-evidence/S12/failing-first-inputmap-nodefault.txt`; 1 against a packager without the folder, `failing-first-inputmap-packager.txt`). NOT RUN: a game's own suites.

### S12 stage A: four sticky pad slots (`RawInputState::pads`, `Gamepads::GetSlot` and `SlotMask`, `core/PadSlots.hpp`), bindings that name a slot, stick and trigger processing (`StickProcessing`), a trigger as an axis and as an action, the d-pad as an axis, additive `BindAxisKeys` and `BindAxisPad`, `GetVector`, `PadConnected`, `PadMask`, `TickInput::padMask` and the replay file's `pads` level    S12 stage A commits recorded in the tracker row, 9 December 2026
Level:      Compile (`RawInputState::padConnected`, `padButtons` and `padAxes` are gone: `pads[slot]` replaces them; additive otherwise: new defaulted parameters, new functions, one new defaulted field of `TickInput`), Behaviour (five edges, none at the defaults a game that binds one pad axis to one axis reads: a trigger bound with `BindAxisPad` reads 0..1, a second `BindAxisKeys` or `BindAxisPad` on one axis ADDS, a binding with no slot hears every pad, `IsGamepadConnected` answers from the recorded tick during a replay, `Gamepads::Count` and `Get` list the occupied slots in slot order) and Data (a replay file made with a pad connected carries a `pads` level and says version 3; a file made with none is byte for byte the file it always was).
Changed:    In the order a game meets it.
            (1) `RawInputState` carries `RawPadState pads[Pad::kMaxPads]` (4): `connected`, `canRumble`, `deviceId`, `buttons[Pad::ButtonCount]`, `axes[Pad::AxisCount]`, in SLOT order. The three single-pad fields it replaces were slot 0. `Pad::kMaxPads` and `Pad::kAnyPad` (-1) live in the new `core/InputSource.hpp`, which `Input.hpp` includes.
            (2) A slot is the same pad for as long as that pad is connected (`PadSlots`, pure: a device keeps its slot whatever order the platform lists it in, a slot frees when its device goes, a newcomer takes the slot it last had if that is free and otherwise the lowest free one, a fifth device is ignored and looked at again). The desktop snapshot now reads every gamepad-mapped device into the slots (before: GLFW joystick 1 only, and only when that one was mapped, so a machine whose first joystick was an unmapped HID device and whose second was a pad drove nothing). `Gamepads::kMaxGamepads` is `Pad::kMaxPads`; `Gamepads::Count` and `Get` keep their signatures and list the occupied slots in ascending slot order (which differs from joystick-id order only after an unplug); NEW `Gamepads::GetSlot(slot, state, info)`, `SlotMask()` and `GamepadInfo` (device id, whether mapped, whether it can rumble (always false until stage E), its name). A hidden run lists no pad at any of them, as before. The first-scan log line is unchanged.
            (3) A pad binding can name a slot: `BindActionPadButton(action, button, pad = Pad::kAnyPad)` and `BindAxisPad(axis, padAxis, scale = 1, pad = Pad::kAnyPad)`. A binding that names none hears every connected pad, where before only slot 0 was read; a slot that is not connected drives nothing; a slot out of range binds nothing. Of several pads on a slotless axis the one pushed hardest wins and the lower slot wins a tie.
            (4) NEW `BindActionPadAxis(action, padAxis, threshold = 0.5, pad)`: down at or above a positive threshold, or at or below a negative one, on the PROCESSED value (a trigger is 0..1, a stick has its dead zone), which is how a trigger or a stick direction becomes a button. A threshold of 0 or NaN is 0.5 and one past 1 is 1. NEW `BindAxisPadButtons(axis, positive, negative, pad)`: a d-pad (or any two buttons) as an axis.
            (5) A trigger bound to an axis reads 0..1 and is +0.0f at rest. The device reports -1 at rest and the binding used to read that raw, so a trigger bound to an axis read -1 on a controller nobody was touching.
            (6) `BindAxisKeys` and `BindAxisPad` ADD a source (a second `BindAxisKeys` used to replace the first). An axis resolves the digital group (every key pair and d-pad pair, +1 and -1, summed from +0.0f and clamped, so D against Left cancels and D with Right is 1) and the analog group (the pad axes, the strictly hardest wins), and reads whichever is pushed strictly harder, digital on a tie. `LoadDefaultBindings` is unchanged and a game that binds one key pair and one pad axis to an axis reads exactly what it did.
            (7) NEW `StickProcessing { shape Axial|Radial, deadzone 0.18, saturation 1, exponent 1 }`, `Input::SetStickProcessing(Stick, ...)`, `GetStickProcessing` and `Input::GetVector(x, y)` (two axes as a vector of length at most 1). Out-of-range and NaN settings are the defaults, `ClearBindings` puts both sticks back, and the settings are global like the bindings (in no scene, in no hash). **The defaults are the old arithmetic to the bit, the sign of a zero included**: `test_input` holds the default path against a copy of the old code over 2,011 stick values (2,001 steps from -1 to 1 and the edges of the dead zone) at scale +1 and -1, with the pad alone, the keys alone and both: 36,198 comparisons. `kStickDeadzone` stays.
            (8) NEW `Input::PadConnected(slot)`, `PadMask()` and `IsGamepadConnected()` (replay-aware: live they read the frame's snapshot, in a replayed tick the recorded mask), `Input::PadDevice(slot)` (FRAME level: the pad as the polling layer last read it, answered the same during a replay, for a menu or a tool, never for a tick) and `TickInput::padMask` (last member, 0 by default, so a game that default-constructs a `TickInput` and assigns fields still compiles, and `operator==` compares it). `CaptureTickInput` writes it and `BeginReplayedTick` hands it back, cut to the four slots.
            (9) The replay file gains `pads <hex>`, a level written when it changes (bit i for slot i). It is a version 3 key: the writer says version 3 only when some tick has a mask, so every recording of a run with no pad is the version 2 file it was (the corpus's 29 recordings and the four pinned scenes' are unchanged), `Parse` refuses a `pads` segment in a version 1 or 2 file and a mask with a bit past the four slots, each naming its line. Versions 1, 2 and 3 still read; a pad-free recording written by this build reads in the one before it.
            (10) Android and iOS: `AndroidApp.cpp`'s `FillRawInput` and `IOSApp.mm`'s read fill `pads[slot]` (the slot is the pad's index in the order the platform listed it), and each backend gains `GetSlot` and `SlotMask`. WRITTEN AND NOT BUILT: the cloud has no Android or Apple SDK. The edit is the mechanical one the snapshot change forces and is its own commit.
Affects:    Penumbra (pin 1a05128): `game/render/InputMapper.cpp:351-359` is the only engine pad read (`Gamepads::Count/Get`, compiled only under `#if !SUPERSONIC_WINDOW_GLFW`, so Android and iOS): the list order is still first-heard on Android and GCController order on iOS; the desktop path (`:361-388`) calls GLFW directly and is untouched. No use found of `Input::Bind*`, `GetAxis`, `IsGamepadConnected`, `kStickDeadzone`, `TickInput`, `CaptureTickInput`, `BeginReplayedTick`, `InputRecording`, `LoadDefaultBindings` or `ClearBindings`, and none of the `padConnected`, `padButtons`, `padAxes` fields in `game/` or `tests/`; `RawInputState` is default-constructed and handed to `Input::Update` at `tests/test_pn_render_hud.cpp:4041-4067, 4183-4215`, which still compiles. Magic Portals (pin 1fc77be): `game/MagicPortalsLayer.cpp:14374-14381` calls `Gamepads::Count/Get` for the splash skip (`kPads = 4`), same meaning, still empty under `--hidden`; `:1329-1346` binds keys and the mouse with the old calls, which keep compiling; ten of its test files (`test_mp_contact_order`, `test_mp_desktop`, `test_mp_langlayer`, `test_mp_layer`, `test_mp_picker`, `test_mp_pictures`, `test_mp_restart`, `test_mp_routes`, `test_mp_startflow`, `test_mp_splashflow`) default-construct an `Input::TickInput`, assign fields and pass it to `BeginReplayedTick`, or build a `RawInputState`: source compatible (`padMask` is appended with a default, no pad field is assigned), and a replayed tick now carries `padMask` 0, which no Magic Portals code reads. Neither game has a `.replay` file. These searches were made for the plan on the two games' pins; the games are not on the cloud box, so the owner's agent repeats them (`docs/planning/2026-12-09-s12-local-handoff.md`, step 1).
To do:      Nothing is required to keep building or to keep behaviour. A game that built a `RawInputState` pad by hand writes `pads[slot]` with `connected`, `buttons` and `axes`. A game that bound two key pairs to one axis and relied on the last one winning binds one pair (`ClearBindings` first drops an earlier one). A game that wants the new things: name a slot per player (`BindActionPadButton("P2Jump", Pad::A, 1)`) and read `PadConnected(slot)` inside the tick for "is a second controller there", bind a trigger with `BindActionPadAxis`, set `Input::SetStickProcessing` for a dead-zone slider. Penumbra, optionally and later: `Gamepads::GetSlot` gives a pad an identity that survives an unplug, which `InputMapper::PadOrder` could use instead of a list position.
Fallout:    Expected to move in either game's own suites: none (Penumbra's input suite maps its own `RawPad` and `RawDevices` types, never the engine's; Magic Portals' splash suites hand their own `Devices` struct to the watch; no golden, route or hash of either game depends on engine input state). In the engine: `tests/test_input.cpp`'s pad lines moved to `pads[0]` (a rename, no value), and the three counts of the Testing table (the suite count 84 to 85). No pinned value of this repository moves: the eleven replay pins, `kCanonical`, the random generator's golden tables, the 29 lines of the corpus against `corpus-base-w1`, `physics_bench`'s checksums and the demo scene's hash are as they were. To run on the owner's PC after the pin moves: Penumbra `test_pn_render_input`, `test_pn_render_hud`, `test_pn_render_touch` and `test_pn_all`; Magic Portals `test_mp_contact_order`, `test_mp_desktop`, `test_mp_langlayer`, `test_mp_layer`, `test_mp_picker`, `test_mp_pictures`, `test_mp_restart`, `test_mp_routes`, `test_mp_startflow`, `test_mp_splashflow` and `test_mp_splash`.
Migrator:   none.
Switch:     Stick processing: the defaults are the old maths exactly. A slotless binding hearing every pad: bind slot 0. A trigger as an axis: none (the old reading was unusable; `BindActionPadAxis` is the way to a trigger button). Additive `BindAxisKeys`: bind one pair per axis. `IsGamepadConnected` replay-aware: none (the old answer made a replay diverge). The replay file: none needed, and a pad-free run writes the file it always wrote.
Verified:   Cloud only (GCC 13.3 and, for what changed, Clang 18.1.3, Release, `SUPERSONIC_WERROR`; lavapipe under Xvfb where a window is needed): see the card's "As built". Every behaviour case failed first on an assertion where it could (the red runs are `/home/user/w2-evidence/S12/failing-first-*.txt`: against the pre-change `Input.cpp`, 8 failures of the three defect tests and the default-processing guard PASSING, which is the point of it; against a legacy-mode copy of the new code, `test_input` 32, `test_pads` 19 against a `PadSlots` numbered in the platform's order, `test_replay` 29 against a writer and reader that do not know `pads`). NOT RUN: any real controller, GLFW's joystick layer, XInput; and Android and iOS are written and not built. Neither game's suites were run (they are not on the cloud box).

### S35: tilemap collision (`TilemapColliderComponent`, `TileGrid`), one-way platforms (`OneWayPlatformComponent`, `core/OneWay.hpp`), moving platforms (`MovingPlatformComponent`, `MovingPlatformSystem`), the Tiled JSON importer (`TiledImport`), `ShapeCastHit::part` and `OverlapHit::part`, `CharacterMoveOptions::dropThrough`    S35 commits recorded in the tracker row, 6 December 2026
Level:      Data (three new OPTIONAL scene keys, `TilemapCollider`, `OneWayPlatform` and `MovingPlatform`, read and written by `ComponentCodec`; a scene without them loads and saves exactly as before), Compile (additive: new components, new headers, two new defaulted members of two result structs, one new tick call; nothing renamed or removed), Behaviour (NONE by default: no scene, recording or game has one of the three components, and every changed code path is entered only by an entity that has one. The one reading of an existing name that changes: `CharacterMoveOptions::dropThrough` was reserved with no effect and now passes one-way platforms, so a game that set it, none known, would now fall through them where it fell through nothing)
Changed:    A `TilemapComponent` is decoration until its entity also has a `TilemapColliderComponent`, and then it is ONE static collider (one proxy in the sweep, whatever its size) whose narrowphase asks only the cells under the other shape. A table (`shapes`, a byte of `TileShape` per atlas index: `Empty`, `Solid`, `OneWayTop`, `Slope45`; an empty table makes every non-empty cell `Solid`) says what a cell is, and the cell's flip bits orient a slope. The solver collides a cell with its own box and hull functions, rejects a contact with a face that a solid neighbour covers (the seam rule) and keeps at most four contacts that SPREAD across a run of cells; `Raycast`, `RaycastAll`, `OverlapShape`, `OverlapShapeHits`, `OverlapPoint`, `ShapeCast` and `ShapeCastAll` see the grid, and `ShapeCastHit::part` and `OverlapHit::part` name the cell (`row * width + column`; `kNoPart` for a collider that is one shape). An `OneWayPlatformComponent` makes ANY collider solid from one side (a `OneWayTop` tile needs none), by one predicate (`OneWay::AcceptsContact` for the solver, `AcceptsCast` for the character controller, which also honours `CharacterMoveOptions::dropThrough`). A `MovingPlatformComponent` is a path, a speed, ping-pong or loop and a pause; `MovingPlatformSystem::Update` moves it once per game tick inside the tick's `physics` step (before the substeps; the twenty step names are unchanged) with `MoveKinematic`'s `dt` the game tick, and its three runtime fields are in `StateHash` ONLY for an entity that has the component. `TiledImport::Parse` and `Instantiate` read a Tiled JSON map as hostile input (File > Import Tiled Map... in the editor). The debug view draws a map's outline. `physics_bench` has a `tiles` scene (printed, pinned nowhere). The README's "a tilemap has no collision, on purpose" is replaced. **What the review pass of S35 changed before the card landed** (so none of it is a change from a released engine, and a game that adopts S35 sees all of it at once): a shape that is SUNK past a floor's surface near a seam, which a fast small body is at the end of a step and which used to have no contact and fall through, is pushed out through the nearest exposed face (`TileGrid`); the corner of the NEXT cell is no second support for a ball that has landed past a seam; a one-way MAP that is kinematic and moves is judged by the mover's velocity relative to it, and the rise speed and the embed limit are metres whatever the map's scale (`TileGrid::OneWayInput` has `moverVelocity`, `moverSpin`, `moverCentre`, `surfaceVelocity`, `surfaceSpin`, `surfaceCentre` and `riseSpeed`; `OneWay::AcceptsContact` takes the rise speed as its last, defaulted argument); a full candidate list is reduced instead of keeping the first 32, so a body over hundreds of cells (cells of 1/32 m) is held; `ShapeCastOptions::acceptPart` (and `kMaxRefusedParts`) lets a hook refuse one CELL of a map without refusing the map, which the character controller uses so that a one-way slab it passes no longer hides the solid cells behind it; a `MovingPlatformComponent` with no path (fewer than two waypoints, a waypoint that is not a number) stands still (`MovingPlatformSystem::Halt`, which the Inspector's Remove calls, and `Attach`, which Add Component calls and which leaves a dynamic body dynamic); the importer sets the entity's scale to `(u, u, max(u))` on all three axes (it was `(u, u, 1)`, which collided a tile smaller than a unit as a whole unit), matches a class in any case and says what it does not know, names a tileset file's image from the file's own folder, reads a layer once and refuses a map with more cells in all its layers than 16 Mi (`TiledImport::kMaxMapCells`) or one that would make more than 4096 entities or 16 Mi cells of tilemap (`TiledImport::Measure`, `Cost`, `kMaxInstancedEntities`, `kMaxInstancedCells`; `Instantiate` makes nothing past them), and holds a map's text to 16 MiB (`kMaxJsonBytes`, which was 64 MiB: a layer written as an array of numbers is about eighty times its text once parsed).
Affects:    Nothing found. The two games' sources are not on the cloud box, so this is the engine's side only: an entry that a game's own tilemap collision, one-way platform or Tiled loader would collide with is looked for by name on the local machine (`docs/planning/2026-12-06-s35-local-handoff.md`, step 1: `TileShape`, `TileGrid`, `OneWay`, `TiledImport`, `MovingPlatform`, `kNoPart` and the three component names). A game that built its own tile colliders from box colliders is unchanged and may move to the component at its own pace.
To do:      Nothing to keep working. To make a map solid: add `TilemapColliderComponent` to the entity that has the `TilemapComponent` and set `shapes` (or leave it empty for "every painted cell is solid"); to make one collider passable from below, add `OneWayPlatformComponent` (the local `Normal` is the side that is solid, up by default); to move a kinematic body along a path, add `MovingPlatformComponent` with at least two waypoints (the body must have a kinematic `RigidBodyComponent`, and start at waypoint 0). A game that reads `ShapeCastHit` or `OverlapHit` by position in an aggregate initialiser appends the new last member, and one that builds a `ShapeCastOptions` by position appends `acceptPart` after `acceptUser` (a game's own `accept` hook that refuses one cell of a map and wants the cells behind it sets `acceptPart` too: the hook is asked about the map's nearest cell first). A game that imports a Tiled map with a file larger than 16 MiB of JSON (a layer written as an array of numbers: choose Base64 (zlib) in Tiled's tile layer format) is refused with the cap in the message.
Fallout:    None for a released value: the eleven replay pins, `kCanonical`, the random generator's golden tables, the 29 lines of the corpus against `corpus-base-w1`, `physics_bench`'s first six checksums, and the demo scene's hash are as they were (the gates are in the card's "As built"). The new pins are this card's own: a tile world's four checkpoints over 600 ticks, ending `0x52b866576c32a77a` (`test_tilecollision`, unchanged by the review pass); the tile scene's checkpoints at ticks 60, 120 and 180 (`tests/smoke/tile_world.scene`, not in `tools/check.sh replay`), which the review pass MOVED before the card landed, from `157229081688db1a 0def2d1b51c3def9 c277219b3249e50d` to `00c8bcfc6d9a22cc a137efa9511b2649 b18ad28258537230` (tick 0, `e74cb6683ec8acaf`, is the same): the corner of the next cell is no second support for a ball that landed past a seam, which the scene's ball is; the other pass fixes do not touch it; `physics_bench`'s `tiles` checksum is printed and pins nothing (`9368f9c545ce3110` before the pass, `69a943d4e66d9aeb` after).
Migrator:   none.
Switch:     do not add the components. Nothing else is switchable and nothing needs to be: with none of them in a world, every changed path is skipped.
Verified:   Cloud only (GCC 13.3 and Clang 18.1.3, Release, `SUPERSONIC_WERROR`, lavapipe under Xvfb): every behaviour case failed first on an assertion where it could (the red runs are `/home/user/w1-evidence/S35/red/`: `test_tilecollision` 436 checks and 146 failures against stubs of the final signatures, `test_tilemap` 46 against a stub importer, `test_serialize` 9, `test_undo` 7, `test_character` 15 with no one-way rule in the controller, `test_debugdraw` 3; the cases written afterwards for a mutant or a swept statement cannot fail first on the code they were written against, and each was shown to fail on the defect it was written for), then passed; `test_tilecollision` 893 checks (684 before the review pass), `test_tilemap` 642 (529), `test_serialize` 944, `test_undo` 275, `test_character` 2154 (2144), `test_debugdraw` 360; 86 of 86 ctest entries on both compilers (`test_hotreload` Skipped as root, `test_activation` Skipped without an audio voice); `tools/check.sh docs`, `options`, `replay` (the eleven pins and every control), `bench`, `frames`, `speed`, `validation` and `fixtures` on the card's tip (after the review pass `docs`, `replay`, `bench` and `speed` were run again, and `options`, `frames`, `validation` and `fixtures` were not: it changed no CMake file, shader, renderer or tick step, and none of their scenes has a tile collider); the 29-line corpus against `corpus-base-w1` identical on `trace`, `recording.replay` and `exit` on every line; `physics_bench`'s six lines equal to the base built on this box; the tile scene's recording reproduced windowed and headless with the same four checkpoints (the review pass's, in the Fallout line); 92 named mutants (92 caught on the final run) and 550 statements swept (62 stay, each with its reason): `docs/planning/2026-12-06-s35-mutants/`; the review pass: 62 named defects (60 caught on the final run, two equivalents) and 151 statements of its own swept (126 caught on the first run, six answered with cases, 15 equivalent, two stay): `docs/planning/2026-12-07-s35-mutants/`. **Not run:** MSVC, a second CPU, a real GPU, either game's suites (neither repository is on the cloud box), a map exported by Tiled, the Inspector and the Import popup by a person, `tools/check.sh asan`.

### S2, review pass: the controller's ties, refusals, carry, slopes, crouch and children; what a game that adopted the first S2 sees    S2 review commits recorded in the tracker row, 6 December 2026
Level:      Behaviour (of the controller and of `ContactSurface` in the cases below: all of them are answers the first S2 commit gave wrongly, found by its review before the branch was merged, so no released engine and no game saw the old ones), Compile (additive: one function, two defaulted parameters) and Data (one scene key read through a defined conversion). No recorded value of the engine moved; the card's own new pin, the demo scene's hash, moves once, by the item that says so.
Changed:    In the order the review pass made them.
            (1) NEW `EntityIds::Before(registry, a, b)`: a strict total order on entities by stable id (an id before none, the index between two with none). The controller's tie-breaks (the floor of two coplanar floors, the wall of two equally vertical walls, the nearest hit of several at one distance) are by it, and `ContactSurface::Classify` (both overloads) takes an optional trailing `const entt::registry* ids = nullptr` that does the same for its floor and wall ties. A tie used to go to the lower entity INDEX, which is a slot: one world held in two registries in two creation orders chose another floor at a seam and so hashed differently (`floorEntity`, `floorLocalPoint` and `floorPosition` are state). A registry whose entities carry no ids, and a `Classify` call that passes no registry, are ordered by the index as before, bit for bit. The controller also asks the cast again for every hit when its nearest eight still tie with the first (the cut was made in the walk's order, so with nine tied hits the lowest id could be cut).
            (2) A scene's `CharacterController.MaxSlides` is read through `asI32` (core/JsonInts.hpp: truncates in range, saturates out of it, NaN is 0) and not a bare `static_cast<int>` of a float, which is undefined behaviour out of range and was INT_MIN on x86 and INT_MAX on arm64 for the same file: `"MaxSlides": 1e10` ("a lot") loaded as -2147483648, which `Move` holds to 1 (a character that cannot walk under gravity), and now loads as 2147483647, held to 16. Every in-range value and every absent key reads as it did.
            (3) `CharacterController::TrySetHeight` (and the script's `trySetHeight`) keeps the FEET where they are under any scale and tilt: it moved the centre by half the change in the collider's own units, and a capsule's world height changes by that times the entity's scale, so the character the editor's Create menu makes (scale 0.8 x 1.8 x 0.8) floated 0.16 m after crouching to 0.6 and then could not stand up (the feet sank into the floor and the overlap test refused). The centre now moves by the change in how far the WORLD capsule reaches below it. Three more answers follow: a height is refused when the WORLD capsule would be shorter than it is wide (height x the y scale under twice the radius x the larger lateral scale: the editor's character, whose collider is exactly as tall as it is wide in its own units, can now crouch; at unit scale the rule is the old one, height under twice the radius), a PARENTED capsule is refused (as `Move` refuses it, v1), and growing is refused only for an overlap of more than a millimetre (a touch is not an overlap: a character standing ON its floor can stand up). The call is the controller's own edit and not a teleport: it keeps `state.lastPosition` and the floor point the carry starts from with the character, so a rider that crouches between two ticks of its platform is still carried by the platform's move of that tick (it slipped back by one move of the platform per crouch).
            (4) `CharacterController::Move` refuses (`refused` true, nothing changed, logged once per entity and scene) a velocity and tick whose PRODUCT or length overflows a float (1e20 m/s over a tick is finite, its length is not, and the cast answered with a NaN: the call returned a NaN velocity with `refused` false, which a game that feeds `result.velocity` back, as the sample script does, was then refused on every later tick), a start position that is not a number and a collider that is not (a NaN scale or radius used to let the character walk through every wall and floor). The warn-once memory is keyed by the scene (`SceneGeneration`) as well as the entity and the reason, so a second Play of a scene with the same mistake says so again, and is bounded (64 keys, then forgotten): it was a set that never shrank and remembered a handle across loads. NEW `CharacterController::ForgetWarnings()` empties it (a test that counts lines needs an empty memory; a game has no need of it).
            (5) The platform carry is a motion of its own: cast first, WITHOUT the floor it comes from, against everything else (a carry that meets a wall stops at it, a skin away; one that starts inside something other than its floor is left to the push-out). Folded into the character's own motion (as the first S2 commit had it) a platform that rose into its rider by more than the skin and a millimetre (more than 1.26 m/s at 60 Hz) made the rider's start an overlap, took the whole penetration as a push-out and then added the platform's rise on top: the rider overshot by one tick of the platform's rise and was snapped back the next, 0.025 m peak to peak at 1.5 m/s, 0.06 at 3.6, 0.1 at 6, and lost altogether at 20 Hz and 3.6 m/s (the written kinematic velocity alternated between 0 and twice the platform's, which jerks anything standing on the rider). A horizontal, a falling and a turning platform were exact before and are exact now. `state.floorVelocity` (and the script's `floorVelocity`) is the carry over the tick on the tick the character LEAVES the floor too (a jump, a walk off the edge), where it was zero: the tick a game that gives a jump the platform's speed reads it; `floorEntity` is already null on it. A rider squeezed between a rising platform and a ceiling is a crush the controller has no answer to: the platform's push-out takes it into the ceiling, bounded by what the platform rose.
            (6) `constantSpeedOnSlope` holds the walking speed UP and DOWN a slope for a game that carries the velocity `Move` gives back (the sample script does, and the contract says to): the vertical part of the wish is added to the slope-following motion only when it is not downward. It was added whatever it was, so the fall along a downhill slope, which comes back as the game's vertical speed of the next tick, was counted twice: a wish of 6 m/s walked at 8.3 m/s on a 30 degree hull ramp downhill, 10.7 on 40 and 12.6 on 45 (1 / cos^2 of the slope), and uphill the game's gravity bit 0.25 m/s off it on 30 degrees (5.75). Now 6.00 both ways at 15, 30, 40 and 45 degrees. A walk off a ledge begins its fall one tick later (the first tick of a fall is carried by the floor snap), and `constantSpeedOnSlope = false` is as it was. **The card's own demo-scene pin moves: `test_character`'s hash of `PlatformerDemo.scene` after 600 scripted ticks, `fc66785622e987b2` -> `e03d10ca9062094c`** (the end positions of the hero and the lift are the same to five places, the crate's x moved from -13.7728 to -13.7725; the pin was made by this card and had not been merged). The walk scene's trail that `test_character` prints (not pinned) moved in its fourth number, tick 400, `651c45255083d8be` -> `199c1faf5d97a5ff`, for the same reason.
            (7) What hangs under a character in the hierarchy (a child, a grandchild: a hitbox, a held item, a hat) is not an obstacle to it: the controller's casts, its push-out and `TrySetHeight`'s overlap test skip every descendant of the character (a bounded walk up the parent chain of each candidate hit). The controller ignored only the mover's own collider, so a solid child that overlapped the capsule was pushed out of every tick: one at the centre shoved the character along at 30 m/s for a wish of 3, one a metre above it overlapping the head region froze it. A child is still a collider for every other body, and a parented CHARACTER is still refused.
            (8) A character whose `lockPosition` locks an axis that `up` has a part along (a top-down plane lock on y with the default up) does not take a step: the step lifts it along `up`, and a lock is not the step's to break (88 of 120 ticks of a walk into a 0.2 m step ended with y off its locked value, 1.0055 for 1). A lock on an axis `up` has no part along (the 2D character's z) steps as before. The 2D preset has `stepHeight` 0 and is unaffected.
            (9) A BOX character no longer stops dead at the seams of a floor of coplanar tiles: the fattened collider of a character at rest has its bottom plane in the floor's plane, the edge where the next tile begins lies in it, and the cast reported that edge as a hit at distance 0 with the tile's vertical face as its normal, which was a wall (40 of 42 settings of drop height, skin and step height stopped at the first seam, the worst after 0.35 m; a capsule's round bottom meets the edge with an upward normal and was never affected). A contact with a vertical face (|dot(normal, up)| <= 0.02) whose point is within 2 mm of the shape's lowest plane at the hit is now taken for the edge of the floor and not offered to the slide. Any other box on a floor is unchanged. **Left, and written (ARCHITECTURE.md 7p): a box with `stepHeight` 0 can still stop at the foot of a ramp whose foot edge lies exactly in the floor's plane (10 degrees measured: the cast's tie between the box's face and the ramp's is decided for the face); a step height of a few centimetres or a foot 0.5 mm under the floor walks it, and a capsule is not affected.**
            (10) **The order of two scripts, said the right way round**: of two scripts the one whose component was added LATER runs first (EnTT walks a view newest first; a scene file adds its entities in file order), and four places (the sample plugin's two comments, ARCHITECTURE.md 7p, the card's handoff) said the earlier entity of the scene runs first. `assets/scenes/PlatformerDemo.scene` had its `Lift` before its `Character`, which is the lagging order: the rider sank 2 cm into the rising lift and floated 2 cm above the falling one (a 4 cm swing at each turnaround, measured with the real plugin). The lift is now the LAST entity of the scene file (the entity ids are unchanged: 12 and 16), and `test_scripts` rides a scripted lift under both component orders (exact when the lift's script runs first, one move of the lift late when it runs second, and the order of the view). A game that rebuilds a world by adding the two scripts in the other order sees the lag; the engine adds no script priority (the card's decision), and a layer's `OnFixedUpdate` or a platform system runs before the scripts. The script API's statement that every script sees the world as it stood when the pass began now names its exception: what the character block moves (`move`, `moveKinematic`) is moved at once. The demo scene's hash did not move with the reorder (entities are hashed by their stable ids, and the run never stands on the lift).
            (11) Build (tests only): `test_scripts`'s floor follows what can run. A tree with tests ON and the plugin OFF (`SUPERSONIC_BUILD_SCRIPT_PLUGIN=OFF`, a game's subproject) has no `SUPERSONIC_TEST_SAMPLE_PLUGIN`: the suite reaches 205 checks and, against the single floor of 220 the first commit set, ended FAILED ("the suite skipped work") where the CMake comment, the entry above and the card say it ends Skipped (77). The floor is 230 with the plugin (239 checks) and 200 without (205), and the plugin-less run ends 77 with a `SKIPPED:` line (the suite compiled by hand without the definition and run: 205 checks, exit 77; a configured tests-ON plugin-OFF tree was not built). The floors of `test_serialize` (860 to 895), `test_scriptabi` (760 to 775), `test_contacts` (265 to 275) and `test_character` (1800 to 2000) follow the counts of the cases this branch added to them.
Affects:    Nothing in either game (neither uses the controller, which this review pass finds before any game adopted it; neither calls `ContactSurface`).
To do:      A game that calls `ContactSurface::Classify` and wants a world that classifies the same in every registry that holds it passes the registry as the new last argument.
Fallout:    None in a registry without stable ids. In one with ids a tie between two surfaces may now go to the other of them than the first S2 commit chose: no pinned recording, golden or checkpoint of this repository holds one (the eleven replay pins, `kCanonical`, the 29 lines of the corpus base and the demo scene's hash are unchanged by this item).
Migrator:   none.
Switch:     pass no registry to `Classify`; the controller's order has none.
Verified:   Cloud only (GCC 13.3 and, for what changed, Clang 18.1.3, Release, `SUPERSONIC_WERROR`, lavapipe under Xvfb): every behaviour case failed first on an assertion (the red runs are `/home/user/w1-evidence/S2/review/c*-red.txt`: ties 5 + 5, `MaxSlides` 1, `TrySetHeight` 13, refusals and the warn-once memory 30, the carry 7, the slope speed 8, solid children 6, the locked step 2, tiles 1, the scene's order 1, the `test_scripts` floor exit 1; the cases that guard what already held, the order of the view, the walls, the flush ramp, the deep embedding, the cut, `maxSlides`, say so in their commits), then passed: `test_character` 2108 checks, `test_contacts` 285, `test_serialize` 920, `test_scripts` 241 (exit 77 without the plugin), `test_scriptabi` 788, the rest unchanged; `ctest` 85 of 85; the eleven replay pins, the 29-line corpus (`trace`, `recording.replay`, `exit`) and the six `physics_bench` checksums unchanged. The mutants (44, 41 killed, 3 equivalents) and the sweep (252 statements) are in `docs/planning/2026-12-06-s2-mutants/README.md`, "The review pass". Neither game's own suite was run (not on this machine).

### S2: gravityScale, maxLinearSpeed and maxFallSpeed on a body; the impulse API, `MoveKinematic`, `ContactSurface`, `RigidBodyComponent::LockToPlane`; the kinematic `CharacterController` and its component; script ABI 14.8 (the character block); the sample plugin's `PlatformerCharacter` and `PlatformLiftScript`; `assets/scenes/PlatformerDemo.scene`    S2 commits recorded in the tracker row, 6 December 2026
Level:      Compile and Data, additive; Build (one new suite, one new CMake definition on `test_scripts`); no Behaviour at the defaults (one existing answer moves at non-default PHYSICS settings, the solver block or the gravity: the entry below, S2 step 0). A body that sets none of the three new fields, a scene without the new component and a game that calls none of the new functions step, save, hash and replay exactly as they did. The script API MINOR is 14.8, the number the header's table gave S2 (after S3's and X1's 14.7).
Changed:    In the order a game meets it.
            (1) `RigidBodyComponent` gains `float gravityScale{1}`, `maxLinearSpeed{0}` and `maxFallSpeed{0}` (0 = off) and `static bool LockToPlane(body, axis = 2)`. The scale multiplies the scene's gravity for that body (0 hovers, negative rises); `maxFallSpeed` holds the velocity's component ALONG the scene's gravity (a rising body is not held; no gravity, no clamp); `maxLinearSpeed` holds its length; both run after gravity and the axis locks and before the move, and for a body with `integrateAfterSolve` on the velocity the solve left it (Box2D's order). The three are written to a scene file as `GravityScale`, `MaxLinearSpeed` and `MaxFallSpeed` ONLY when not their default, read with those defaults, and folded into the state hash ONLY when one is not (so no existing scene's hash, no replay file and no `kCanonical` moves). The arithmetic is guarded by the default (`gravityScale != 1.0f`, limits `> 0`), so a body at the defaults executes no multiply and no clamp. **A body whose scale is above 1 also gets larger rest thresholds**: the bounce threshold `max(restVelocity, 2 |g| dt)` is multiplied by the larger `gravityScale` of the pair when it is above 1, and so is the ground plane's rest speed, because a body pressed into its support by `scale x g x dt` a step (0.49 m/s at a scale of 3) is otherwise past the threshold and hops in place for ever at 0.3 of it (0.147 m/s, over the 0.05 m/s sleep speed); a scale of 1 or less multiplies nothing.
            (2) `PhysicsSystem` gains `AddImpulse`, `AddImpulseAtPoint`, `AddAngularImpulse`, `AddRadialImpulse(registry, centre, radius, impulseAtCentre, falloff, layerMask)` (falloff 0 constant, 1 linear to the edge; one push per overlapped dynamic body), `MoveKinematic(registry, entity, worldTarget, dt)`, `WorldInverseInertia` (the tensor the impulses use, exposed so a test can hold it to the solver's) and `CollectIgnoredPartners` (the entities the solver will not pair a body with: S1's exceptions and the joints that hold a pair apart). An impulse is refused (false, nothing changed) for a kinematic body, a mass of 0, an entity with no body, a switched-off entity, an argument that is not finite; unlike `scriptAddForce` (left as it is: it feeds a kinematic body a velocity nothing integrates). `AddImpulseAtPoint` spins the body by the inertia the solver would give it AWAKE: a sleeper's tensor is stored as zero and recomputed on the step that wakes it, and a helper that read the stored one would wake the body and lose the spin (held against a kinematic sphere driven into a box, a rotated box, a capsule, a capsule lying down and a hull, and read back from what the solver did with the spin). **`MoveKinematic`'s `dt` is the GAME TICK and never the physics step**: a 20 Hz tick runs three steps, a rider takes the velocity in each, and a velocity of displacement over the step carries it three times too far (held, with that as the known-wrong control). For an unparented body it is the expression a game that moves its platforms by hand writes, `(target - position) / dt`, bit for bit, with `dt <= 0` giving the zero vector.
            (3) NEW `core/ContactSurface.hpp`: `ContactSurface::Classify` over a contact list (self as a or b) or over `ContactTracker` events, naming floor, wall and ceiling by the slope limit (cosine by `DetMath::cos`, once), the floor the flattest, ties to the lower entity index, triggers and Exit events skipped. The sign is the trap and is held: a contact points from a to b, an event already points away from its reader.
            (4) NEW `core/CharacterController.hpp`: `CharacterController::Move(registry, entity, desiredVelocity, dt, options)` and `TrySetHeight`, and `CharacterControllerComponent` (authored: `up`, `maxSlopeDegrees` 46, `stepHeight` 0, `skinWidth` 0.02, `snapDistance` 0.1, `maxSlides` 4, `stopOnSlope`, `constantSpeedOnSlope`, `inheritPlatformVelocity`, `pushImpulse`; runtime `state`, never serialised, reset by Stop, load and undo, HASHED only for an entity that carries the component). Scene key `CharacterController` (the authored fields only). A character is an UNPARENTED entity with a kinematic body and a capsule, box or sphere collider; the controller is collide-and-slide on X1's casts with the collider fattened by the skin, slopes, floor snap, step offset, the carry of the unparented floor it stands on (tracked in the floor's own frame, so a turning platform carries exactly), push, and depenetration bounded per tick; ARCHITECTURE.md 7p is the long form. **It walks through a partner the solver was told to ignore** (S1's `IgnoreCollision`, and a body a joint holds apart): the QUERIES are unchanged and still find them (`QueryFilter::ForMover` stays layers and masks), the controller filters them itself; whether that should instead be a query option is the owner's. **Platform ordering:** the carry is exact if the platform moved before `Move` in the same tick; a platform moved after is followed one tick late, by at most its move of a tick. A parented character is refused (logged once); a parented floor is not carried (logged once).
            (5) Script ABI 14.8: a new BLOCK `SupersonicScriptCharacter` (`move`, `moveKinematic`, `addImpulse`, `addImpulseAtPoint`, `trySetHeight`) appended after the last pointer of the context (`ctx->character`, 12 pointers now; the context is 152 bytes on 64-bit), and `SupersonicCharacterState` (72 bytes). **The own-entity rule**: for the entity a script runs as, a character call pushes the context's position, rotation and scale into the transform before it and pulls the position back after (a call moves nothing else), so `ctx->position` is where the character is (a teleport the script just made is where the controller starts); a call on another entity writes the registry at once, and one with a script of its own copies its transform at its own turn (pool order: do not rely on it). `ScriptEngine::Blocks` gains `character` and `MakeBlocks` a third, optional argument (`CharacterBinding*`): a caller that aggregate-initialises `Blocks` by hand must add the member (none in the engine; the two games were not searched again, neither repository being on this machine). **One existing answer moved, at non-default settings only**: the script ABI's `shapeCast` follows the scene's resting band (the entry below, S2 step 0), the fifth deliberate exception to "no slot changes meaning" in the header; no signature and no layout moved, and a plugin built against 14.7 loads in an engine of 14.8.
            (6) The sample plugin gains `PlatformerCharacter` (the MoveX axis and the Jump action; variable jump height, coyote time and jump buffering as TICK COUNTERS in the script's per-entity state, which is hashed and survives a hot reload) and `PlatformLiftScript` (a platform that moves itself by `moveKinematic`); `assets/scenes/PlatformerDemo.scene` is a side-on playground (steps of 0.1, 0.25 and 0.5 m, slopes of 30, 45 and 60 degrees, a lift, a ledge, a ceiling to bump the head on, a crate, the character) for a person to feel it in Play mode. The editor: the Inspector gains rows for the three body fields and a "Planar 2D" button, a Character Controller section and an Add Component entry; the hierarchy's Create menu gains "Create 2D Character" and "Create 3D Character" (a kinematic body, a capsule collider under the scale of a cube, the controller; the 2D one locked to the plane, the 3D one with a step height of 0.3).
            (7) Build: one new suite, `test_character` (83 suites, 85 ctest entries; `WORKING_DIRECTORY` is the repository root: it loads the demo scene). `test_scripts` really loads the sample plugin (`SUPERSONIC_TEST_SAMPLE_PLUGIN`, `HotReloadEngine::LoadInPlace`, which writes nothing beside the plugin) and ends Skipped, never passed, in a tree with no `GameScripts` (`SKIP_RETURN_CODE 77`).
Affects:    Magic-Portals-Enhanced (pin 1fc77be) and Penumbra-and-the-Castle-of-Shadows-Enhanced (pin 1a05128), from the card's survey (neither repository is on this machine, so they were not searched again): neither aggregate-initialises `RigidBodyComponent` (no `RigidBodyComponent{` or `RigidBodyComponent rigid{` in game/ or tests/; it is filled field by field at game/sim/Player.cpp:240-259, game/sim/LevelBuilder.cpp:57-70 and :183, tests/test_mp_timebase.cpp and tests/test_mp_player.cpp), neither sets a `gravityScale`, so the rest-threshold change multiplies by nothing for them; neither loads a script plugin, so the ABI block costs them nothing. Adoption candidates, none required and none made: game/sim/Mover.cpp:15-22 (`MoveKinematic`, always called with the step it also steps the solver by, which equals its tick there), game/sim/Player.cpp:347 and game/sim/Game.cpp:98-106 (own gravity and translation clamp: `gravityScale` and `maxLinearSpeed`); game/sim/Impacts.cpp:150-171 mirrors the engine's gravity step from `useGravity` and the settings only, so it would be wrong for a body that sets `gravityScale != 1` (Magic Portals sets none). The controller is for a new 2D platformer and a 3D game: Magic Portals' player is a dynamic capsule reproducing a Box2D original bit for bit.
To do:      Nothing is required. To use the new pieces: set `gravityScale`, `maxLinearSpeed` or `maxFallSpeed` on a body; call `MoveKinematic(registry, entity, target, tick)` in place of a hand-written transform-and-velocity pair; add `CharacterControllerComponent` to an unparented entity with a kinematic body and a collider, move platforms first in the tick, and call `CharacterController::Move` once per tick (or `ctx->character->move` from a script). A plugin author rebuilds against the header to get the block. A game that builds `Blocks` by aggregate initialisation adds the `character` member.
Fallout:    None at the defaults, by construction and by the engine's own oracles: the eleven replay pins, `kCanonical`, the 29 lines of the corpus base (identical on `trace`, `recording.replay` and `exit`; the `stdout` and `stderr` differ only in the plugin's two new `Registered plugin script` lines and its script count: 17 where the base said 15), the `physics_bench` body checksums (`d4249878ec95c880`, `cbcced82187a528c`, `1742f35dae6322aa`, `3c82297a7731e98e`, and the two printed ones `16b9f2fe6af13f97`, `7ba98c5d509342f9`), the speed counts and `test_shapecast`'s corpus hash `429f5a7e8e997a7f` did not move. What changed in an assertion: `test_scriptabi` and `test_scripts` pin 14.8 (the minor, the character block's slots and the context's size). New pins this card made: `test_character`'s demo-scene hash after 600 scripted ticks, `e03d10ca9062094c` (it was `fc66785622e987b2` when this entry was first written; the review pass moved it, item 6 of "S2, review pass" above), the same on GCC 13.3 and Clang 18.1.3 (measured) and a number to compare on the owner's machines (MSVC and a second CPU are a prediction until they run it); `test_determinism`'s hash of a one-body world with a gravity scale of 2.5, a speed limit of 7 and a fall limit of 3, `e2f0307762ac5271` (the limits block's bytes: its tag, its order and its widths); and three sets of numbers `test_character` recorded and holds to 3 mm (the crate's velocity in a wedge, the end of two cluttered overlaps). None of them is an old number moving.
Migrator:   none.
Switch:     leave the new fields at their defaults and add no component: the old behaviour is the default.
Verified:   Cloud only, GCC 13.3 Release with `SUPERSONIC_WERROR` (and Clang 18.1.3, see the tracker row), lavapipe under Xvfb: every new case failed first on an assertion against stubs with the final signatures EXCEPT the ones named below (`test_physics` 76 failures, `test_contacts` 21, `test_determinism` 6, `test_serialize` 6, `test_undo` 5, `test_character` 812, `test_scripts`'s plugin case 1; the record is `/home/user/w1-evidence/S2/red/`; the rest-and-sleep case of a gravity-scaled body and the own-entity cases of `test_scripts` could not fail first on a stub, as the card's As built says, and the 97 cases that answered the first statement-deletion sweep were killed by deleting the statement they answer, with no stub-red run of their own), then passed: `test_physics` 1552 checks (1351 before), `test_character` 2070 after the review pass (1851 in the first pass; new), `test_contacts` 285 (225), `test_determinism` 388 (373), `test_undo` 250 (217), `test_serialize` 920 (885), `test_scripts` 241 (133), `test_scriptabi` 788 (764). 105 mutants (102 killed, 3 equivalent) and 595 statement deletions (256 killed, 11 equivalent or watchdogs, 328 that do not compile; the first run of them found 97 survivors, each now answered by a case or by removed code, except two (`ComponentCodec`'s `AllowSleep` and a box's `Center`) that the mutants README says were dismissed by narrowing the sweep's range and not answered; the 105-defect run was made BEFORE the last edits of seven suites and the review pass did NOT re-run it in full: it ran 44 mutants of the code it changed and swept the lines the first sweeps stopped short of, in `docs/planning/2026-12-06-s2-mutants/README.md`, "The review pass") are in `docs/planning/2026-12-06-s2-mutants/README.md`. Neither game's own suite was run (not on this machine).

### S2, step 0: the resting band of `PhysicsSystem::ShapeCast` (and the script ABI's `shapeCast`) follows the scene's solver settings; `PhysicsSystem::RestingBand`, `kShapeCastSceneRestDepth`    S2 commits recorded in the tracker row, 6 December 2026
Level:      Behaviour at NON-DEFAULT PHYSICS settings only (the solver block OR THE GRAVITY: the review pass of S2 corrected "solver settings only"), and Compile (additive): the default of `ShapeCastOptions::initialOverlapDepth` is now a negative number that means "the scene's", `PhysicsSystem::RestingBand(registry)` and `kShapeCastSceneRestDepth` are new. A scene at its default settings, a scene with a smaller slop, and every caller that names its own band get the answers they had, bit for bit. WHO IS REACHED: the band is TWICE the depth a lone body rests at, so it is wider than the old 12 mm as soon as a lone body would rest deeper than about 6 mm, which is not "a body rests deeper than 12 mm". At the default solver block (slop 5 mm, 60 Hz, correction 0.8) that is any scene gravity above about 14.4 m/s^2 (a platformer's 20 to 40: the band is 11.36 mm at 9.81 and 14.17 at 30), and at the default gravity a slop above about 5.3 mm. Such a scene's default-option `ShapeCast` and script `shapeCast` answers change although no body rests near 12 mm (a differential of 40 random worlds at a gravity of 30 changed the cast's hash in 7 of them, with stepping, the scene text, the round trip and `StateHash` unchanged); `test_shapecast`'s own row of three times the gravity (29.43 m/s^2, the default slop) is in that population.
Changed:    X1 fixed the resting band, the depth a shape may sit in what it stands on and still be touching and not overlapping, at 12 mm, measured at the default slop (5 mm), step rate (60 Hz) and gravity (9.81), and said so: S32 then made all three scene settings and the band did not follow them. A scene with a slop of 2 cm lets a body rest 20.7 mm deep, which is past the band, and every default cast from a body at rest reported an OVERLAP at fraction 0 (the way out, up) instead of a touch: for a C++ caller that could pass its own `initialOverlapDepth`, a nuisance; for a script, whose `shapeCast` takes the default and cannot pass one, a wall. What the solver leaves a lone body at is a closed form, `slop + ((1 - correction) / correction) |g| dt^2` (measured here to the micrometre at 10 settings: the defaults 5.681 mm, slop 2 cm 20.682, slop 5 cm 50.682, slop 1 mm 1.682, 30 steps a second 7.727, 120: 5.170, 240: 5.043, three times the gravity 7.045, slop 2 cm with 30 Hz and 3 g 28.180, slop 1 mm with 120 Hz and half the gravity 1.085), and the default band is now twice that and NEVER LESS than the old constant: `RestingBand` is `kShapeCastRestDepth` to the bit at the defaults and for any smaller slop, wider only where the settings rest a body deeper (clamped to 1 m, the correction held to at least 0.05, a gravity or a settings block that is not a number read as the default). The script ABI's `shapeCast` therefore follows the scene with no change of signature. `ShapeCastOptions::initialOverlapDepth` defaults to `kShapeCastSceneRestDepth` (-1: any negative number is "the scene's"); a number >= 0 is the caller's own, exactly as before.
Affects:    Any game whose scene sets `Physics.Solver.Slop`, the step rate or the GRAVITY so that a lone body would rest deeper than about 6 mm (half the band: slop above about 5.3 mm at the default gravity, gravity above about 14.4 m/s^2 at the default solver block) and that casts from it with the default options (C++ or script): the cast's answer moves (a touch where it reported an overlap, and the other way for a start between the old band and the new). Magic-Portals-Enhanced and Penumbra-and-the-Castle-of-Shadows-Enhanced: neither calls a shape cast (X1's survey), and their scenes carry the default settings, so nothing in either moves. A C++ caller that READ `ShapeCastOptions{}.initialOverlapDepth` and expected 0.012 now reads -1 (no caller in the engine, its suites or the two games did).
To do:      Nothing. A caller that wants a band of its own sets `initialOverlapDepth` to a number >= 0; one that wants the scene's leaves it. A body that carries a load, or whose `gravityScale` is above 1, rests deeper than the lone-body band and passes its own (ARCHITECTURE.md 7l says which).
Fallout:    None at the defaults: `test_shapecast`'s printed corpus hash `429f5a7e8e997a7f` and every number it printed before are unchanged, as are the eleven replay pins, `kCanonical`, the 29 lines of the corpus base and the `physics_bench` checksums (nothing a tick runs calls a cast). The new case `testTheRestingBandFollowsTheScenesSettings` failed first on 33 of its checks against the unchanged code (`test_shapecast: 27838 checks, 33 failures`, every one an assertion).
Migrator:   none.
Switch:     pass `initialOverlapDepth = 0.012f` to get the old constant at any settings.
Verified:   Cloud only (GCC 13.3, Release, `SUPERSONIC_WERROR`, lavapipe under Xvfb): the case failed first on its assertions, then passed with the change; the suite is 27868 checks (19928 before, 7940 of them the new case, which settles 60 bodies for five seconds at ten settings; the 27838 first written here was the count before the case's last additions). The games' own suites were not run (neither repository is on this machine).

### X1 review fix pass: `CollisionHull::ClosestPointOnHull` is right for a hull scaled by an odd number of negative axes (a mirrored hull); the terrain casts lose no contact to a noise normal or a dropped edge; `ShapeCastHit::normal` is always a unit vector    X1 review fix pass, commits recorded in the tracker row, 6 December 2026
Level:      Behaviour: the SOLVER for hulls under a mirrored scale ONLY (item 1), found through X1's shape casts; and the behaviour of X1's own new casts (items 2 to 4), which are unreleased, so for a game they are what `ShapeCast` does from its first call. Nothing else moves.
Changed:    In the order a game meets it.
            (1) A `ConvexHullColliderComponent` whose `TransformComponent::scale` has one or three negative axes (a mirrored prop, `scale = (-1, 1, 1)`) is its own mirror image: its corners wind the other way round its face normals. `CollisionHull::ClosestPointOnHull`'s polygon test read that winding to say which side of an edge is the inside, so a mirrored face had no interior: every point over a face read as outside it, the nearest point was on an edge, and the gap to a sphere or a capsule was too large (a sphere found a mirrored hull LATE: measured 0.4167 of a 60 m fall for a slab whose surface is met at 0.4083) and a body buried in one was pushed out along an edge. It now flips the edge test when the basis has a negative determinant. A hull with an even number of negative axes (including none) takes the old arithmetic bit for bit.
            (2) `PhysicsSystem::ShapeCast` against a mirrored hull (X1, same release) reported NO hit for a sphere or capsule moving straight through one; it now hits where the unmirrored hull does, mirrored. A box caster was never affected (it uses the separating-axis test).
            (3) `PhysicsSystem::ShapeCast` against TERRAIN (X1, same release) lost two kinds of contact, both found by an independent double-precision fuzz (the reviewers'), both fixed in `core/ShapeSweep.cpp`: (a) a box's CORNER (a point of no radius) that lands on a face took its contact normal from rounding (its offset from the face was a few ulps of the coordinates) and the approach test threw the contact away as a graze, so the box passed through the terrain (21 of 13323 box casts over random terrain were late or missed); the normal within the tolerance of a triangle is now the triangle's own, as the solver's is below a micrometre; (b) a shape RESTING in the solver's band (sunk 5.7 mm) and moving toward a crease where the ground starts to rise no longer misses the rise: the sphere's first contact with the ramp is its lower edge, 5 cm before its foot is over the ramp, the face-over-edge rule drops that edge because the floor it rests on has a face contact there, and the drop used to end that triangle's sweep for good (78 of 3000 resting 3 m casts over the default sine terrain ended 4 to 13 cm inside it with no hit); the sweep now resumes where the foot reaches the triangle. A cast over flat ground is unchanged (a sunk sphere still slides over its seams). Over 40000 terrain scenes of each of four seeds, pure and through the registry, the independent oracle's classes "late", "missed" and "inside by more than 2 tolerances" went from 13 to 0 (seed 1, box and capsule, through the registry) and the same for seeds 2 to 4; the one case left is a capsule entering the slab under the surface from the side at the grid's boundary, which X1 documents as not swept. The shape cast corpus hash `test_shapecast` prints, `429f5a7e8e997a7f`, is unchanged.
            (4) `ShapeCastHit::normal` is a unit vector for every placement. A collider whose scale has collapsed an axis (0 on x) has an axis frame that is not orthonormal, and a normal taken through it came out 0 to 2 long (terrain: 893 of 935 swept hits and 9607 of 9858 buried starts in a fuzz of degenerate scales; a collapsed box's push-out normal 0.95 long). A normal within a few ulps of unit (every ordinary placement) is returned as the sweep made it, bit for bit; any other is normalised, and one with no length left is up. The overlap layer's own `OverlapHit::normal` (S3) is not touched and has the same property for such colliders.
            (5) `tools/bench/physics_bench.cpp` scene E (X1's own, unreleased) drew a capsule's radius and height in ONE call's arguments (`MakeCapsule(from, mat3(1), pick(0.3f, 0.5f), pick(1.2f, 2.0f))`), whose order the language leaves to the compiler (GCC evaluates the last first, Clang the first first), so the scene was two different worlds and its checksum two different numbers: the corpus of `test_shapecast` had the same fault and was fixed before the first close, this one was missed. The two draws are now named, radius first. **Scene E's checksum moves from `80621d9a86a6ddef` (107 hits; GCC 13.3's order, height first) to `7ba98c5d509342f9` (106 hits; radius first, GCC 13.3)**; nothing of the engine moved it (the old order, put back, prints the old number from the engine of this pass, to the bit). Scenes A to C (`d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa`) and D (`16b9f2fe6af13f97`, 134 hits) are as they were. Scene E is a printed number to compare between machines of one compiler, never a pin; a laptop that recorded the first number records this one instead.
            (6) `PhysicsSystem::ShapeCast` against TERRAIN (X1, same release) let a shape that RESTS in the ground fall through it when cast down. A feature that starts behind the surface within the slab is in the solver's first branch (`CollectSphere`, "inside the solid": a contact straight up through the top, answered first and alone), and no triangle sees it from the front, so the sweep, which takes a back contact for no hit, had nothing to hit. That is every corner of a box and the lower end of a thin capsule whenever the shape has settled into the ground (it settles 5.7 mm), so a box at rest on terrain and cast straight down, or along and down, tunnelled through the floor and was met, if at all, by a vertex of the grid under it. Found by holding the cast against the solver's own `CollideObb` depth along the motion over random starts in the band (34 of 1804 starts, every one a box), after the statement-deletion sweep's survivors sent the review there. A start behind the surface within the slab (the solver's own `0 < below <= thickness`) is now a hit at fraction 0 with the face's normal, the surface straight above it as the point and minus the depth (the radius and the depth along the normal) as the gap, when the motion closes on the surface (the grazing cut applies); a motion along it or away from it is not a hit, as for a shape on top of the surface. Only the START is answered: a feature that enters the ground's column in the middle of the motion (a box sunk into the ground that slides into the foot of a ramp) is still not swept, which ARCHITECTURE.md 7l measures (9 of 31804 random casts against 371 of the same battery before). Nothing the corpus, the eleven pins or `test_shapecast`'s printed numbers hold moved (the corpus hash is `429f5a7e8e997a7f` as before); a cast whose features are all above the surface is bit for bit what it was.
Affects:    Any game with a hull collider under a scale of odd negative parity. The two games' repositories are not on this machine, so they were not searched; the engine's own scenes, the eleven pinned replays and the HU17 corpus have no such collider (the gates of the review pass show every pin and every corpus line unchanged).
To do:      Nothing. A game that put a negative scale on a hull collider and tuned around the late contact (a positive skin, an offset) will find the contact where the geometry is.
Fallout:    A game's own physics test that stands a sphere, a ball or a capsule on or against a mirrored hull, or buries one in it, may move (more correct, never less). The engine's suites did not move, they only gained cases: `test_convexhull` is 257 checks (194 before), `test_shapecast` 19928 (13656 at X1's first close), and the floors of `TEST_MAIN` of the four suites X1 grew (`test_shapecast`, `test_heightfield`, `test_scriptabi`, `test_convexhull`) now follow their counts (17900, 168, 590, 230).
Migrator:   none.
Switch:     none.
Verified:   Cloud only (GCC 13.3 and Clang 18.1.3, Release, `SUPERSONIC_WERROR`, lavapipe under Xvfb), at the closing commit of the pass. Each new case failed first on its assertions (`test_convexhull`'s mirrored-hull case 16 failures, `test_shapecast`'s 278, the unit-normal case 144, the crease and corner cases 6 and the later ones named in the commits; the first red runs are kept in the evidence folder). A build of every target with no warning on both; all 81 ctest entries pass on both (`test_hotreload` Skipped as root; the two device suites ran with `SUPERSONIC_REQUIRE_DEVICE=1`); `test_shapecast` 19928 checks and every number it prints (the corpus hash `429f5a7e8e997a7f` included) the same on GCC and on Clang, and the same as at X1's first close but for the one line the pass added (`mirrored hulls: 600 casts ..., 283 of them hit`); `test_convexhull` 257; `tools/check.sh docs`; `SUPERSONIC_REQUIRE_DISPLAY=1 SUPERSONIC_REQUIRE_DEVICE=1 tools/check.sh replay` (exit 0: the eleven pinned recordings reproduce, every corrupted-checkpoint control is caught, and the seed, stall and hold probes pass); the HU17 corpus against the base, identical on every file of the 29 lines (128 files); `physics_bench` A to C `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa`, D `16b9f2fe6af13f97` and E `7ba98c5d509342f9` (106 hits) on GCC, and D and E the same on Clang; 163 mutants through the gates (152 killed, 11 survive, each with a reason, the review pass's seven measured over 6,000,000 random casts) and a statement-deletion sweep of the 280 statements the pass changed (146 killed, 103 not mutants, 31 surviving, each accounted for): `docs/planning/2026-12-06-x1-mutants/README.md`. Not run: MSVC, a second CPU, the games, `tools/check.sh asan`, `frames`, `fixtures`, `validation`, `speed` and `options` (nothing in the renderer, a shader, a scene, a speed scene's counts or the CMake files changed); the local handoff has the steps.

### X1: shape casts; `PhysicsSystem::ShapeCast` and `ShapeCastAll`, `ShapeCastHit`, `ShapeCastOptions`, `kShapeCastTolerance`, `kShapeCastRestDepth`; `CollisionSAT::Manifold::axisOverlap`; `Heightfield::ForEachTriangle` and `ForEachVertex`; script ABI 14.7 `shapeCast`; the new files `core/ShapeSweep`    X1 commits recorded in the tracker row, 6 December 2026
Level:      Compile and Build, additive: new API, new files, one new suite, one new script slot. No existing call, hash, replay, picture, scene key or file format changes. The script API MINOR is 14.7, shared with S3 (see (5)).
Changed:    In the order a game meets it.
            (1) NEW, in `src/core/PhysicsSystem.hpp`: `PhysicsSystem::ShapeCast(registry, shape, motion, filter [, options])` and `ShapeCastAll(registry, shape, motion, filter, options, out [, maxHits])`, which translate a sphere, a capsule or a box (S3's `PhysicsShape`; `centre` is where it starts) along `motion` and report the first collider it touches (or one hit per entity, APPENDED to `out` in ascending (fraction, gather index) with NaN last, cut to the nearest `maxHits`). A `ShapeCastHit` is `{entity, fraction (0 to 1 of the motion), distance (fraction * |motion|), point (ON THE TARGET), normal (unit, from the target toward the shape, RayHit's convention), hit, startsOverlapping, penetration, isTrigger, converged, iterations}`. `ShapeCastOptions` (namespace scope, for the Clang default-argument rule QueryFilter already follows) is `{reportInitialOverlap = true, initialOverlapDepth = kShapeCastRestDepth, accept, acceptUser}`: `accept(user, candidate)` is asked nearest first and a false answer rejects that candidate (a one-way platform; the target is not swept again); it must be pure and must not call a query (the walk is not re-entrant). `QueryFilter`'s `layerMask`, `ignore`, `includeTriggers` and `moverLayer` apply as to a ray; `approximateShapes` and `hitFromInside` do not. `kShapeCastTolerance` is 1e-4 m, the floor of a SCALE-AWARE tolerance (`max(floor, 16 * FLT_EPSILON * M)`, M the largest absolute coordinate: about 1 mm at 500 m, about 2 mm at 1000 m, the documented limit of the world: a larger one recentres); `kShapeCastRestDepth` is 0.012 m, the smallest round number at or above twice the 5.68 mm the settled-body case in `test_shapecast` measures (a box, a capsule and a sphere settled for 300 ticks on a box, a rotated box, a hull and terrain).
            (2) WHAT IT DOES, which the header and ARCHITECTURE.md 7l say at length: conservative advancement over the pair's oracle (`core/ShapeSweep`), so a hit is the pose within the tolerance of touching (inside by at most it, apart by a few times it). A start within the solver's resting band (kSlop is 5 mm) is TOUCHING: a cast into the surface hits at distance 0 without `startsOverlapping`, one along it or away does not hit it, and a motion within 1e-4 of the surface's tangent is a slide. A start deeper is reported at fraction 0 with `startsOverlapping`, `penetration` and the push-out normal (the narrowphase's, as `OverlapShapeHits` gives it), or skipped when `reportInitialOverlap` is false. A touch exactly at the end of the motion counts. A zero, non-finite or sub-1e-8 motion, and a shape `OverlapShape` cannot ask about, find nothing (a box's half extents are held to 1e-4). It is a READ (the registry, the hash and every transform are bit for bit as they were) and its arithmetic is + - * / and sqrt, so the same inputs give the same bits on every machine; it is not thread-safe.
            (3) WHAT IT DOES NOT DO. Translation only. Targets are static at their pose now (a kinematic platform that moves later in the tick is not predicted); a sleeping body is a target; the world ground plane is not a target, as for every other query. TERRAIN is swept in the SOLVER's model so that a cast never reports contact the solver does not: a sphere by its centre, a capsule by its two END spheres (a capsule lying across a ridge touching neither end is not hit), a box by its eight corners against the triangles and the surface's vertices against the box (a box sliding on terrain meets every grid vertex that enters its side, in the solver and in the cast), triangles from their FRONT side only, an edge contact dropped where the shape has a face contact, and the slab under the surface not swept (a shape that starts inside it is overlapping; one below the surface moving up passes through). CONCAVE LEVEL GEOMETRY is not exact until the triangle-mesh collider (HP11) exists: a hull is cast as the convex pieces the solver collides (its decomposition, at most eight), not as the mesh it came from, and there is no concave collider kind to refuse. The cast agrees with the solver about touching wherever the solver is right and does not inherit its holes: a capsule against a box or a hull, and a box against a capsule, use an exact segment-to-solid distance, because `CollideCapsuleObb` and `CollideCapsuleHull` report a gap up to 0.108 m too large for a capsule lying along a face (measured by `test_shapecast`).
            (4) NEW, in the engine's own files, nothing a game has to touch: `CollisionSAT::Manifold::axisOverlap` (the winning SAT axis' overlap as measured, negative for a gap; filled by `CollideObbObb` and `CollideHullHull`; nothing in the solver reads it, and a hull pair's `points[0].penetration` is NOT the number a separation may be taken from because clipping can drop the deepest vertex); `Heightfield::ForEachTriangle` and `ForEachVertex` (public templates handing a visitor the solver's own triangles and vertices in its own order); `src/core/ShapeSweep.hpp/.cpp` (the pure sweeps, including `SweepOracle`, which a game with a collider kind of its own can feed). The engine's CMake globs `src/core`, so a game that builds it as a subproject gets them. `tests/test_shapecast.cpp` is a NEW SUITE (78 to 79 registered, 81 ctest entries), and `tools/bench/physics_bench.cpp` gains scene E (casts), which the scenes A to D do not read.
            (5) Script ABI 14.7, with S3's two slots (written on its branch as an append to S3's 14.5 with no minor of its own): `SupersonicScriptPhysics` gains `shapeCast` after `overlap` (10 pointers; offset 9, after S1's four at 3 to 6 and S3's two at 7 and 8), with `SupersonicScriptShapeHit` (48 bytes: point, normal, distance, fraction, penetration, flags, then the 64-bit token at offset 40; the plan's sketch had the token before the flags and 56 bytes with padding), `SUPERSONIC_QUERY_SKIP_INITIAL_OVERLAP` (2) and `SUPERSONIC_SHAPE_HIT_STARTS_OVERLAPPING` / `_TRIGGER` / `_NOT_CONVERGED`. On its branch the two cards shared one unreleased minor, which left a window in which an engine of S3's tip (five slots) and one of X1's (six) both answered 14.5 and the gate could not tell them apart; merged after S1 and S5 they share 14.7 and land together, so no engine answers 14.7 with fewer than all ten slots and every older engine refuses a 14.7 plugin by name. `shapeCast` takes a `SupersonicScriptShape` (S3's), a motion, a layer mask, an ignored token and flags, uses the default resting band and exposes no accept hook.
Affects:    Magic-Portals-Enhanced (pin 1fc77be) and Penumbra-and-the-Castle-of-Shadows-Enhanced (pin 1a05128): no use found, from the card's survey (neither repository is on this machine, so they were not searched again here): neither names ShapeCast, SphereCast, CapsuleCast, BoxCast, sweepTest, ShapeSweep, cast_motion or MoveAndCollide, Magic Portals steers its own capsule and uses only `OverlapSphere`, `Raycast` and `IsGrounded` (S3's entry lists the sites), Penumbra's collision is its own port, and neither uses the script plugin ABI. Nothing either game does moves.
To do:      Nothing. A game that wants swept projectiles or a controller calls `PhysicsSystem::ShapeCast`; S2's character controller passes its own skin through `ShapeCastOptions::initialOverlapDepth`. A plugin author rebuilds against the header to get `shapeCast`.
Fallout:    None expected in either game's suites: no existing call, hash, recording or picture moves. Verified by the cloud on this engine's own pins (below); the games' own suites were not run (not on this machine).
Migrator:   none.
Switch:     none (new API only).
Verified:   Cloud only (GCC 13.3 and Clang 18.1.3, Release, lavapipe under Xvfb), at the closing commit of X1. A `SUPERSONIC_WERROR` build of every target with no warning on both (Clang found an unused constant in the new suite, and a corpus generator whose two multi-draw expressions built different poses on GCC and on Clang, both fixed: every number the suite prints and the corpus hash are the same on both); all 81 ctest entries pass on both (`test_hotreload` Skipped as root; the two device suites ran with `SUPERSONIC_REQUIRE_DEVICE=1`); `test_shapecast` (new) 13656 checks, 0 failures, its numbers printed (the settled-body depth 0.005681 m, 864 corpus poses of which 445 the oracle says must hit and none was missed, the contact point at most 1e-4 off the target, 6 iterations at the worst, a capsule's gap within 1.3e-7 m of a double-precision GJK distance at the pose it reports); `test_heightfield` 187, `test_scriptabi` 655; `tools/check.sh docs`; `tools/check.sh options`; `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` (the eleven pinned recordings reproduce and every corrupted-checkpoint control is caught); the HU17 corpus, 29 lines, identical to the base on every file; `physics_bench` scenes A, B and C equal to the base (`d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa`) with scene E printing `casts` (`80621d9a86a6ddef`, 107 hits: the number of the first run, taken on GCC with the two draws of the capsule's radius and height left to the compiler's order; the review pass named them and re-recorded it, in the entry above); 99 mutants of the new code through the gates (95 killed, the 4 that survive each with a reason) and a statement-deletion sweep of 466 statements (263 killed, 21 survive, each accounted for): `docs/planning/2026-12-06-x1-mutants/README.md`. Not run here: MSVC, a second CPU, the games, `tools/check.sh asan`, and `frames`, `fixtures`, `validation` and `speed` (nothing in the renderer, a shader, a scene or a speed scene's counts changed); the local handoff of the closing commit has the steps. (The review pass, in the entry above, afterwards raised `test_shapecast` to 19928 checks, re-recorded scene E and widened the mutants to 163; the figures in this line are those of the first close.)

### S3: the query layer answers about the shapes the solver collides; `RaycastAll`, `OverlapShape`, `OverlapShapeHits`, `OverlapPoint`, `QueryFilter`, `PhysicsShape`, and filter overloads of `Raycast`, `OverlapSphere` and `IsGrounded`; script ABI 14.7 `raycastAll` and `overlap`; the queries move to `PhysicsQueries.cpp`    S3: 421c426, 0dfe7c4, 390d045, c7c0463, d4167a1, 893abab, 570193e, d3b13ff, f8c43c3; its review fix pass: b5423d1, 52ab545, c6ac1b3, 3cca6ee, 4031160, 260d574, 4eaafa9, 9614317 and the commits after it    5 December 2026
Level:      Behaviour (what `Raycast`, `OverlapSphere` and `IsGrounded` answer moves, for any scene that queries), Compile (additive overloads; one call spelling needed an overload of its own, below; a plugin built against 14.7 is refused by an older engine) and Build (three new source files, which a game that builds the engine as a subproject gets by the engine's own glob). No state hash, replay file, recorded trail, golden table or physics_bench body checksum moves: nothing the tick runs calls a query (no pinned scene, no corpus line and no scene of this repository names a script that does), and a query is a read.
Changed:    In the order a game meets it.
            (1) The ANSWERS. The three old queries tested a cruder world than the solver collides: a rotated box was the world AABB that holds it, a capsule and a hull were the box that holds THEM, and a ray could therefore graze the empty corner of a rotated crate, a capsule's shoulder or the chamfer of a hull and be told it hit. They now ask the solver's own narrowphase functions (an oriented box, a true capsule, a sphere, a hull's faces, terrain as before), with the solver's own placement arithmetic. Four more things moved with it, each deliberately and each held by a case in `tests/test_queries.cpp`: (a) a ray that BEGINS INSIDE a solid reports distance 0 with the normal opposite the ray and `RayHit::startsInside` set, for every shape (a sphere used to answer its far surface and a box a +x normal), and `QueryFilter::hitFromInside = false` skips such a solid instead (Box2D's rule; `IsGrounded` forces the default, so a foot buried 4 mm in a floor is still grounded); (b) two hits at exactly the same distance go to the collider GATHERED FIRST (the later used to win), and a hit at exactly `maxDistance` still counts; (c) a collider whose transform is NaN or infinite, or whose size or radius is negative (not a solid: a big probe used to find it though every ray and point agreed it was empty), is no longer seen by any exact query (the old slab test hit a NaN box at distance 0 from every ray, which also shadowed everything behind it, and a NaN sphere at a NaN distance); a shape so far off that the square of its distance is not a float (about 1e19 units) is a miss and never a hit at a NaN distance; (d) a non-finite origin or direction, a NaN range and a zero direction return no hit, and +infinity is an unbounded ray (and an unbounded `OverlapSphere`: a radius of +infinity is every collider, as it was before). A sphere's hit distance can differ from the old one in the last bit (one quadratic for all round shapes); an axis-aligned box's too (the slab is taken in the box's own frame). `OverlapSphere` is now a sphere probe through the narrowphase (`CollideCapsuleCapsule`, `CollideCapsuleObb`, `CollideCapsuleHull`, `Heightfield::CollideCapsule`), so a probe in the corner of a rotated box's bounding box, in a capsule's box and in a prism's cut corner is no longer reported; terrain and sphere-against-sphere answer as they did: a terrain is the surface of its grid at its LARGEST axis scale, however uneven the scale (a ray's distance is the old march's to the bit, and no bound of the collider cuts it off: the first version of S3 let the world box of an unevenly scaled terrain's matrix do that, and a review caught it), and the solver's own broadphase is not touched.
            (2) NEW, all in `src/core/PhysicsSystem.hpp`. `QueryFilter` (an aggregate at NAMESPACE scope, because a nested class with default member initialisers cannot be a default argument in Clang: `layerMask`, `ignore`, `includeTriggers`, `moverLayer`, `approximateShapes`, `hitFromInside`, and `QueryFilter::ForMover(registry, mover)` which fills the layer mask, the mover's own layer and the ignore from the mover's collider: the solver's two-sided rule, so a mover on layer 0, which collides with nothing, gets a filter that sees nothing), `kQueryAllLayers`, `PhysicsShape` (a sphere, a capsule with a TOTAL height or a box by value, with `MakeSphere`, `MakeCapsule`, `MakeBox` and `OfEntity`, the entity's own collider in its world pose), `PhysicsSystem::OverlapHit`, `RayHit::startsInside` and `RayHit::isTrigger`, and `PhysicsSystem::RaycastAll` (one hit per entity, ascending by distance with the position in the solver's gather order as the tie-break, `maxHits` cuts to the nearest n), `OverlapShape`, `OverlapShapeHits` (the way out for the PROBE and how deep: the narrowphase's penetration, which is NOT a promise that moving by it separates the probe) and `OverlapPoint` (on the surface is inside), plus a filter overload of each old query. An overlap is as exact as the narrowphase function it calls and inherits the solver's holes: a capsule probe against a box or a hull and a box against a capsule miss about one overlapping pair in a thousand (the solver misses the same contacts and is untouched), and a box probe's half extents are held to at least 1e-4 on every axis so that a plate finds a hull as it finds a box. Every old signature is kept and is a wrapper.
            (3) THE SWITCH. `QueryFilter::approximateShapes = true` on the filter overload of `Raycast`, `OverlapSphere` or `IsGrounded` runs the OLD query bodies unchanged (moved to `PhysicsQueries.cpp`, not rewritten): shape model, origin-inside convention, tie rule and NaN behaviour all return to the old answers for that call. `RaycastAll` with it uses the old per-shape tests and its own ordering and one-hit-per-entity rule; `hitFromInside` and the non-finite rules belong to the exact path. It is removed one pin after the games confirm.
            (4) FILES. The queries were the tail of `src/core/PhysicsSystem.cpp` and are now `src/core/PhysicsQueries.cpp`, with `src/core/RayGeometry.hpp/.cpp` (the pure ray tests) beside it; `PhysicsSystem.cpp` lost them and gained nothing else (the solver is untouched: `kCanonical`, both trails, the replay pins and the corpus are unmoved). The engine's CMake globs `src/core`, so a game that builds it as a subproject sees nothing; a build that lists the engine's sources by hand adds the three files. `tools/bench/physics_bench.cpp` gains scene D (the exact queries alone, and the old sphere overlap timed against the exact one); scenes A, B and C keep their body checksums, and scene B's printed "hits" count is documented as allowed to move.
            (5) Script ABI 14.7 (a MINOR; written as 14.5 on its branch, and renumbered when it was merged after S1's 14.5 and S5's 14.6, so that no two cards share a minor). `SupersonicScriptPhysics` gains `raycastAll` and `overlap` after S1's four (slots 7 and 8; X1's `shapeCast` is slot 9), with `SupersonicScriptRayHit` (40 bytes) and `SupersonicScriptShape` (48), `SUPERSONIC_LAYERS_ALL`, `SUPERSONIC_QUERY_TRIGGERS`, `SUPERSONIC_HIT_STARTS_INSIDE`, `SUPERSONIC_HIT_TRIGGER` and `SUPERSONIC_SHAPE_SPHERE`, `_CAPSULE` and `_BOX`; the minor is 7 and the pins at the foot of the header carry the new offsets, the two records and the block's ten pointers. A plugin built against 14.6 or earlier loads in an engine of 14.7 and sees the exact answers of `raycast` and `isGrounded`; one built against 14.7 is refused by an older engine. The two existing calls keep their signatures, and what they answer is item (1): the header's own rule says a change to what a call answers is a MAJOR, the card (S3) took it as a minor on the reading that a collision query answering about the solid the solver collides is the call's meaning made true, and S9 took 14.4's cursor constant and S5 took 14.6's `destroyEntity` the same way (the header's rule paragraph names all three). **Whether that reading stands is the owner's** (open, as cards S9 and S5 leave theirs): the alternative is a major bump, which refuses every plugin built before it. It would take `SUPERSONIC_SCRIPT_API_VERSION` 15 and the minor 0 in `ScriptPluginApi.h` with this entry's history line renumbered 15.0, `test_scriptabi`'s version pin (`CHECK_EQ(SUPERSONIC_SCRIPT_API_VERSION, 14)`) and its table of block sizes per minor restarted for 15, the 14.5, 14.6 and 14.7 slots renumbered 15.x, and every plugin rebuilt. The ABI has no switch for the old shapes. S1 (14.5) and S5 (14.6) landed before this and S2 (14.8) lands after it.
            (6) THE COMPILE TRAP. EnTT's `entt::null` converts to ANY type (its conversion operator is an unconstrained template), so `PhysicsSystem::Raycast(r, o, d, 100.0f, entt::null)`, `OverlapSphere(r, c, radius, out, entt::null)` and `IsGrounded(r, foot, distance, entt::null)` - five or four arguments, the literal as the ignore - were AMBIGUOUS between the entity and the new filter overload. Each has an `entt::null_t` overload that forwards to the old signature. An `entt::entity` VALUE (a variable, `entt::entity{entt::null}`, a hit's entity) never needed it: it converts to the entity and nothing else. The card said the aggregate's lack of a converting constructor settled this; for the literal it does not.
            (7) THE COST. An exact answer costs more than the old one, because the old tests were one cheap test per collider. A ray now runs one slab pass against each collider's bound before its exact test, and the placement of each collider is memoised in the registry's context (`QueryShapeMemo`, 312 bytes a slot on GCC x64 (the card computed 160 before S3), one slot per entity index, never hashed; a registry with a million entity indices holds about 300 MB of it once every index has been queried), and what remains is the walk over every collider, as before. Measured on this repository's `physics_bench` scene B (three hundred resting spheres, two hundred rays and fifty overlaps a step; GCC 13.3 Release, a shared four-CPU container, base and tip interleaved): 2.9 to 4.2 ms a step on the base commit and 4.3 to 6.1 on this one, about 1.5 to 1.8 times, in two interleaved sets on a box other jobs were using (6.9 to 9.0 before the bound pass); scene D, which is new, times the exact queries alone. A game that casts many rays a tick against a large scene will see that difference, and the remedy is the persistent broadphase of the planning documents (HS2), not a switch here.
Affects:    Magic-Portals-Enhanced (pin 1fc77be), from the card's survey of that pin (the game's repository is not on this machine, so it was not searched again here): `game/sim/Fire.cpp:48-49` OverlapSphere (blast reach: a rotated crate, a capsule body or a hull prism is now reached only if the sphere touches the shape, not its box); `game/sim/Fire.cpp:57-58` and `game/sim/Ghost.cpp:694-695` Raycast (line of sight: a ray can now pass the empty corner of one of the 16 triangle prisms or the chamfer of the 956 chamfered boxes, `game/sim/Prism.hpp:8-9`, which their boxes used to block; which levels have one on a blast or sight line is not determined; `Fire.cpp:57-58` also skips an entity whose first obstruction is not itself, and a blast centre inside a static used to give a distance-0 hit and still does under the unified origin-inside rule); `game/sim/Boss.cpp:246-247` OverlapSphere (a thrown rock breaks on a static only when its reach sphere really touches the static; the `find_if` at `Boss.cpp:249-251` applies no geometry test of its own, so this site moves with the engine, and takes the FIRST candidate of the gather order, which the overlaps keep); `game/sim/Player.cpp:281-282` and `game/sim/Portals.cpp:94-95` OverlapSphere (candidates are refined by the game's own exact tests with a 1 px slack, so the set can only shrink to shapes within reach: no change expected); `game/spike/main.cpp:334` IsGrounded (the spike's platforms are all chamfered hulls; the ray goes 4 px down from the feet, normally onto a flat top face: no change expected, not determined for every pose); `tests/test_mp_geometry.cpp:150` IsGrounded under a box resting on a chamfered prism hull (the ray is at x = 0, onto the prism's flat top, away from the chamfers: no change expected). `game/sim/Trigger.hpp:3-9` and `game/sim/Impacts.cpp` carry the game's own exact overlap and are unaffected. Penumbra-and-the-Castle-of-Shadows-Enhanced (pin 1a05128): no use found by the card's search of `game/`, `tests/` and `tools/` for `PhysicsSystem`, `Raycast`, `OverlapSphere`, `IsGrounded`, `ScriptPluginApi` (its collision is its own port); it builds against the new headers unchanged. Neither game uses the script plugin ABI.
To do:      Nothing is required to build. To keep the old result at a call site, move it to the filter overload with `approximateShapes = true`, one line each (`QueryFilter` takes designated initialisers in declaration order: `layerMask`, `ignore`, `includeTriggers`, `moverLayer`, `approximateShapes`, `hitFromInside`): `PhysicsSystem::OverlapSphere(registry, centre, radius, out, QueryFilter{.ignore = <as now>, .includeTriggers = <as now: true unless the call said false>, .approximateShapes = true})`; `PhysicsSystem::Raycast(registry, origin, direction, distance, QueryFilter{.approximateShapes = true})`; `PhysicsSystem::IsGrounded(registry, foot, distance, QueryFilter{.ignore = <as now>, .approximateShapes = true})` (a call that passed `includeTriggers = true` or a `layerMask` keeps them in the filter). **Mind the default of `includeTriggers`:** the old `OverlapSphere` signature's was TRUE and the old `Raycast` and `IsGrounded` signatures' was false, while `QueryFilter{}` is false for all three, so an `OverlapSphere` call site that relied on the default must write `.includeTriggers = true` in its filter or it loses its trigger overlaps. Otherwise run the suites under Fallout and re-record or re-fly what moved. A plugin author rebuilds against the new header. A plugin that handed `raycast` an origin inside a solid and relied on the far surface of a sphere or a +x normal must change.
Fallout:    Expected to move or to skip without `out/`: `tests/test_mp_fire.cpp` (`AWallBehindRockStands` at `:385-400` pins a blast behind a ledge on level15a), `test_mp_ghost`, `test_mp_sight`, `test_mp_boss`, `test_mp_demolish`, `test_mp_player`, `test_mp_arrival`, `test_mp_portal`, `test_mp_geometry`, and `test_mp_routes` (128 recorded routes in `tests/routes`, 6 gold routes in `tests/routes_gold`) if any route's win depends on a blast, a ghost's sight or a rock. Most level cases skip with exit 77 without the owner's converted `out/` levels. The game's own log shows how touchy routes are: one friction fix stopped 6 plays winning and moved 8 more to another winning tick (`DEVLOG.md:5315-5338`). Penumbra: none expected. In THIS repository nothing moved: no pinned replay checkpoint, `kCanonical`, trail, `StateHash` value, golden table or corpus trace (nothing a tick runs calls a query), and `physics_bench` scenes A, B and C keep their body checksums; the existing query tests in `test_physics` and `test_scriptabi` pass unchanged (they were written against single boxes, spheres and terrain, where the exact and the old answer agree to a tolerance).
Migrator:   none.
Switch:     `QueryFilter::approximateShapes = true`, per call, on the three old queries (item 3).
Verified:   Cloud only (GCC 13.3 and Clang 18.1.3, Release, lavapipe under Xvfb): a `SUPERSONIC_WERROR` build of every target with no warning on both; all 80 ctest entries pass on both (`test_hotreload` Skipped as root; the two device suites ran); `test_queries` (new, 813 checks at the first close; 3405 at the fix pass): its oracle (an independent implementation in double precision, 140 seeded scenes, 3920 rays, 1400 probes and 1680 points, 0 disagreements) and its solver differential give the same numbers on GCC and on Clang, and a mutation run (83 mutants, 68 of the 72 aimed at it killed, the four others unobservable) and a statement-deletion sweep (573 statements) found and closed a sphere bound that was too small, a hull a million million times too large and two holes in the ABI's tests (`docs/planning/2026-12-05-s3-mutants/`); failing first against a stub of the final signatures (231 failing checks in 29 of its 32 cases, three that cannot fail against a stub listed in the card's As built); `tools/check.sh docs`; `tools/check.sh replay` (the eleven pins reproduce and both corrupted-checkpoint controls are caught, except for the four recordings with no second checkpoint to rewrite, where the first-divergence-kept guard is NOT CHECKED here and the corpus's K18b holds it); the 29 corpus lines identical to the HU17 base on every file; `physics_bench` checksums equal to the base's. Not run: either game's suites (no game repository here; the local agent runs the list under Fallout against the branch, and again with each site switched to `approximateShapes` to confirm the switch restores it), MSVC, a second CPU (the reproducibility trail's three numbers are the thing to compare), a plugin loaded from a rebuilt `GameScripts` library, `tools/check.sh asan`.

### The review pass of S1: `IgnoreCollision` wakes the sleepers of its pair, the approach memory is half a second and not 32 ticks (`ContactTracker::SetTickSeconds`), and a pair of an entity with itself is no exception (S1)    1bd6b84, aa79c22, 39f6021, aa2a485, 85db478, 244c6e6    6 December 2026
Level:      Behaviour (three corrections of S1's own code, each to a case the first sitting did not run) and Compile (two members, additive). **No `StateHash`, replay checkpoint, recording, picture, `[Sim]` count, `kCanonical`, recorded trail or `physics_bench` checksum moves for a scene or a game that calls neither `IgnoreCollision` nor reads a braked pair's Enter at a tick shorter than 1/64 s**: measured below.
Changed:    (1) `PhysicsSystem::IgnoreCollision(registry, a, b, ignore)` now WAKES the two entities when it CHANGES the pair (clears `isSleeping` and `sleepTimer` of each that has a `RigidBodyComponent`): a body asleep on its support used to stay asleep and hang in the air when a script ignored the support (probe: `y 0.4948, asleep 1` after the call and after 300 more steps), and lifting an exception between two sleepers that overlap left them inside each other. A call that asks for what is already so wakes nobody (a script may say "ignore while I duck" every tick without holding the body awake). A body that rests on the woken one is woken by the pair that is still there, a step later.
            (2) `ContactTracker` has `SetTickSeconds(float)` and `ApproachMemoryTicks()`, and the tick (`SimulationDriver::Simulate`, the `tracker` step: one statement inside its block) tells the tracker the tick's length before each `Update`. **The approach memory, which the first draft of S1 made 32 TICKS (measured at 60 Hz), is now half a second of the tick and never fewer than 32 ticks** (`kApproachMemorySeconds` 0.5, `kApproachMemoryTicks` 32, `kMaxApproachMemoryTicks` 1024): the silence it bridges is about sqrt(2 v dt / g) seconds, which as a count of ticks GROWS as the tick shrinks, so at 240 Hz and above (a scene's `TickRate` is held to 1..480) the Enter of a restitution-0 pair read the braked speed again (4 of 119 drops at 240 Hz, 43 of 119 at 480; a 20 m drop at 480 Hz read 0.76 m/s against 19.8). At 64 Hz and below the window is the 32 ticks it was (so nothing moves for any scene of the corpus, whose ticks are 1/60 and slower); at 120 Hz it is 60, at 240 Hz 120, at 480 Hz 240. A tracker nobody called `SetTickSeconds` on (a game that drives its own) has the 32.
            (3) A pair of an entity with ITSELF in the `CollisionExceptions` vector (which `IgnoreCollision` refuses and a hand-written vector can hold) is dropped by `Update` with the stale pairs and is not folded into the hash: it was kept and hashed as junk state.
            (4) Four sentences of the 14.5 header and of ARCHITECTURE 7k and 7l were wrong or silent and are now what the engine does, each held by a case that passes on the unmodified code (they pin behaviour that was always so): **`isGroundedEx` with a mask of 0 is NOT "never grounded" when the scene has a ground plane** (the plane has no layer, so no mask selects it: grounded under every mask, 0 included; `IsGrounded` always did this, and a plugin that wants only its own ground colliders keeps its feet off the plane or checks its height); an ignored pair gets no Enter or Stay but **a pair that was touching reports ONE Exit on the next tick, and lifting the exception while the two overlap reports a new Enter** (the header said "no event ever"); **a kinematic body's closing speed is its velocity field and nothing else** (a mover moved only by `setPosition` enters at `outApproachSpeed` 0; write the velocity every tick); and the once-per-name warning and the 64-name bound of `layerMask` are now tested (a warning on every call, none at all and a bound of a hundred thousand each passed every suite).
            (5) The editor's "Collision Layer Names" fields grow with the text: they were 64-byte buffers, so a name longer than 63 bytes (a hand-edited scene may carry one of any length) was cut, for good, the moment its field was edited (and a UTF-8 name could be cut inside a character). Nothing in a build or a run of a game changes; no automated check looks at the Inspector (handoff S5).
            (6) `tools/bench/physics_bench`: the `queries` scene drew the three coordinates of each sphere (and two of each ray's origin) inside ONE argument list, which GCC evaluates right to left and Clang left to right, so the two compilers built two different worlds (`queries` was `cbcced82187a528c`, hits 181952 under GCC and `8e644dd8cb1f3060`, hits 181548 under Clang: the S1 card and the S32 entry both called that "the compiler's number", and nothing could be said about the engine's agreement across compilers in `queries`). The numbers are drawn into locals in GCC's order, so GCC's checksum is the recorded one to the bit and **Clang now prints the same `cbcced82187a528c`** (measured: `stacks d4249878ec95c880`, `queries cbcced82187a528c`, `chains 1742f35dae6322aa`, `triggers 3c82297a7731e98e` under both). New: `tools/check.sh bench` and `tools/verify-bench-checksums.sh`, which hold those four values (they lived in prose only, so the one before-and-after oracle for the pair rule was a test that compared the new code with itself), with controls that must fail. A game's own bench or suite that copied the bench's scene should draw into locals too.
            Not a behaviour: three local variables that hid another (`pairs` in `Update`'s exceptions block, `one` in `test_determinism`, `text` in a lambda of `test_serialize`) were renamed, because MSVC at `/W4` reports each as C4456 and `SUPERSONIC_WERROR=ON` makes that an error (GCC's `-Wall -Wextra -Wpedantic` does not see it; `-Wshadow` does).
Affects:    Neither game calls `IgnoreCollision` (new in S1), reads the tracker or runs a tick shorter than 1/64 s with a restitution-0 pair that reads an Enter's approach speed (the card's search; not re-searched here, no game repository is in this container). A game with its own driver that constructs a `ContactTracker` and wants the longer window at a high tick rate calls `SetTickSeconds` before each `Update`.
To do:      Nothing is required. A game that ignores a pair and relied on a sleeper STAYING asleep (a decoration that should hang) puts the body to sleep again after the call, or sets `allowSleep` false.
Fallout:    None expected. The eleven replay pins, `kCanonical`, both recorded trails and `test_replay` are as they were, and the 29-line corpus is what it was at S1's tip: against the old binary's base it differs in the `trk` column and nowhere else (the tracker's move, entry below), the same 382 rows and 4808 of 4808 pairs (see the card's note for the runs at this tip).
Migrator:   none.
Switch:     None. (2) at a tick of 1/64 s or longer is the old behaviour to the bit.
Verified:   Cloud only (GCC 13.3 and Clang 18.1.3). Each correction has a case that FAILED on assertions against the unmodified code before it passed: the wake 6 of 1077 checks of `test_physics`, the self-pair 1 of 1078 (`test_physics`) and 2 of 368 (`test_determinism`), the window 28 of 1334 (`test_physics`: the window's own arithmetic, 24 drops at 240 and 480 Hz) and 6 of 1843 (`test_simdriver`, with the driver's statement removed); the four sentences of (4) pass on the old code and have teeth in mutants (RV19 to RV23 and their README rows). At the review pass's tip: `test_physics` 1351, `test_contacts` 225, `test_scripts` 133, `test_scriptabi` 507, `test_serialize` 877, `test_determinism` 368, `test_scenemanager` 75, `test_undo` 205, `test_simdriver` 1873 (1859 without the plugin), all 79 ctest entries (`test_hotreload` Skipped as root); the eleven replay pins, `kCanonical`, both trails and the corpus's every column but `trk` unmoved; `physics_bench` `d4249878ec95c880`, `cbcced82187a528c`, `1742f35dae6322aa`, `3c82297a7731e98e` under both compilers. **Two NEW pins** (not a re-pin): `test_simdriver`'s events digest `0d6c0d7392358ded` and the hash at tick 150 `11022f846c5e53db`, recorded with GCC and agreed by Clang. Not run: MSVC (where C4456 was reported by the review, not by a build, and where the two new pins are untested), a second CPU, either game, the Inspector by a person.

### The script ABI is 14.5: `raycastEx`, `isGroundedEx`, `layerMask` and `ignoreCollision` on the physics block, `contactAtEx` on the world block (S1)    9d3af3d    5 December 2026
Level:      Compile and Behaviour for a plugin author, additive: `SUPERSONIC_SCRIPT_API_MINOR` is 5 (the major stays 14). **No slot changed signature, and two numbers a plugin reads changed meaning (item (4); the header's rule paragraph lists them among its exceptions)**, so a plugin built against 14.0 to 14.4 loads in this engine and reads a prefix of the blocks; a plugin built against 14.5 is refused by an engine of 14.4 (it may call a slot that is not there), naming both numbers.
Changed:    The first draft of the card changed `raycast`, `isGrounded` and `contactAt` in place; no slot changes signature inside a major, so the new arguments are NEW slots appended after the last pointer of their block, and the old three are exactly what they were (every layer, triggers off for the two queries, no point).
            (1) `SupersonicScriptPhysics` (3 pointers, now 7): `raycastEx(opaque, origin, direction, maxDistance, ignoreEntity, unsigned layerMask, int includeTriggers, outPoint, outNormal, outDistance, outEntity)`; `isGroundedEx(opaque, position, distance, ignoreEntity, unsigned layerMask)` (no triggers argument: a trigger volume is never ground); `unsigned layerMask(opaque, const char* name)`; `int ignoreCollision(opaque, a, b, ignore)`.
            **A layer mask of 0xFFFFFFFF is every layer and 0 matches NOTHING**, so a mask built from a misspelt name hits nothing and never everything. `layerMask` answers `1 << bit` of the layer the SCENE called that (`PhysicsSettings::layerNames`, `"LayerNames"` in the scene's Physics block; the first match wins, the comparison is exact), and 0 for a name no layer has, an empty or a null one; it logs ONE warning per distinct unknown name (at most 64 names are remembered). `ignoreCollision`
            returns 1 if applied and 0 for `a == b`, a token of 0 and a token that names nothing (destroyed, or of another scene), changing nothing; the exceptions are run-time state, reset by every scene load, and in the state hash while they exist. **Its scope is IMMEDIATE**: it acts at once on what the next physics step reads, so two calls about the SAME pair with opposite answers in one script pass depend on the order the scripts ran in (pool order); calls about different pairs commute.
            (2) `SupersonicScriptWorld` (13 pointers, now 14): `contactAtEx(opaque, entity, index, outOther, outNormal, outPhase, outIsTrigger, outPoint[3], outImpulse, outApproachSpeed)`, contactAt plus where, how hard (`impulse`: mass x speed summed over the tick's physics steps; 0 for a trigger and a sleeper) and how fast (`approachSpeed`: the largest closing speed of the tick, and on an Enter the larger of that and the speed seen before the solver braked the pair; **a resting body reads about g x deltaTime, not 0, and it is not an impact speed**). Every out pointer is optional.
            (3) The layout pins at the foot of `ScriptPluginApi.h` and `test_scriptabi`'s table carry the new row (physics 7, world 14); `test_scripts` pins the new sizes and drives every slot against the C++ query it stands for. The sample plugin is unchanged (it only uses slots that were there).
            (4) Two numbers a plugin reads changed meaning without a slot changing, and each is an ENGINE behaviour with an entry of its own below: a trigger's Exit reports `outIsTrigger == 1` (it said 0), and the contacts a script reads include a kinematic body against a static trigger (and a kinematic trigger against a wall).
Affects:    Neither game uses the plugin ABI (the card's search of `game/`, `tests/` and `tools/` for `ScriptPluginApi`, `ScriptRegistry`, `ScriptComponent` and `SupersonicScript*` found nothing in either; not re-searched here). A plugin author outside the repository: rebuild against the new header to use the slots; an old plugin keeps loading.
To do:      Nothing is required. To adopt: pass `0xFFFFFFFF` for every layer and `0` for `includeTriggers` to keep today's reading; name the layers in the scene and look them up with `layerMask` once (the answer is a bit mask: combine with `|`), not every tick.
Fallout:    None: no hash, replay file or picture moves (`test_replay` 1469, `kCanonical`, both trails and the eleven replay pins unedited). The sample plugin loads in an engine of 14.5 (`test_hotreload` 116 checks).
Migrator:   none.
Switch:     None needed; a plugin that does not call the new slots does not see them.
Verified:   Cloud only: `test_scripts` 119 checks and `test_scriptabi` 507 at this commit; the new case drives all five slots and FAILED on eight assertions against stubs of them before it passed. Not run: MSVC, a 32-bit build (the pins are in `sizeof(void*)` units and are reasoned, not compiled, for armeabi-v7a), either game.

### A layer reads THIS tick's contact events: `contacts-fold`, `debug-contacts` and `tracker` stand above `layers` in `SimulationDriver::Simulate` (S1)    2c969c5    5 December 2026
Level:      Behaviour (silent). **No `StateHash`, replay checkpoint, recording, exit status or picture moves for a scene, a plugin or a game that has no LAYER reading the contact tracker**; what moves is one column of the corpus trace and what a layer reads. Compile: none (the tick's twenty step names are the same twenty, in another order).
Changed:    The tick's order was physics, clock, sprites, LAYERS, contact fold, debug view's copy, TRACKER, scripts. A script (after the tracker) read this tick's Enter, Stay and Exit and a layer's `FixedUpdate` (before it) read the previous tick's: two readers of one fact, a tick apart, which `docs/planning` recorded as S4's, S6's and Penumbra's open question. It is now physics, clock, sprites, contact fold, debug view's copy, tracker, LAYERS, scripts:
            a layer reads `registry.ctx().find<ContactTracker*>()` and sees THIS tick's events, and a tick that is held (a world hold) has already turned them into Stays before the layer runs. The three moved together because the tracker is fed the list the fold completes (the last substep's contacts are appended by the fold: the tracker moved alone would read a list without them, an empty one at one substep a tick). The editor's contact count and the physics debug view
            are fed by the same two statements and see no difference (nothing reads them between the old place and the new one). The tracker is fed by the physics step alone, so the move changes WHEN a layer sees an event and nothing the engine computes: a layer that reads the tracker reacts a tick sooner, and whatever that reaction writes (a game's own state, hashed through a contributor) moves with it.
            The corpus against the old binary's traces (29 lines, the windowed host and the headless one): **the `trk` column of the T rows, and nothing else**. 382 of the 4836 T rows differ in it, on 23 of the 29 lines (K1 24, K2 24, K3 24, K4 12, K5 25, K8 2, K9 7, K10 14, K11a 24, K11b 22, K12 14, K13 24, K14 20, K15 24, K16a 22, K17 12, K18a 24, K18b 24, K19a 6, K19b 6, K20 6, K21 8, K22 14) and every one is the old trace's NEXT tick (the new row i is the old row i + 1, for all 4808 adjacent pairs of all 29 lines: the 4836 T rows make 4808 pairs, the last row of each of the 28 lines that ran a tick having none after it); K6, K7, K11c, K11d, K16b and K19c have no
            row that moved. Every other column of every row, every other line of every trace, every recording (the pinned MainScene, TimeStutter, RandomWalk and SignalDemo checkpoints and the parented and interpolated worlds'), every exit status and the windowed host against the headless one (24 lines, `vp` and `asp` included, 12 recordings replayed across the two) are as they were. `tests/test_simdriver.cpp`: the frozen `LegacyFrame` oracle still has the OLD order, so the cases that compare the driver with it carry ONE named exception (`compareRuns`: the `trk` column of the T rows,
            compared to the oracle's next tick of the same frame, and to what the frame left in the tracker for the last tick of a frame, in the 82 comparisons whose world has only a scene and layers, and not compared in the 33 whose world clears the tracker or replaces the scene between ticks; every other column is compared as before), `testATickRunsItsStepsInTheAppsOrder` and the world-hold case read the new time, and the source-text markers and the 8f table are in the new order.
Affects:    Magic Portals: no layer reads the tracker (the card's search for `ContactTracker`, `contactAt` and `contactCount` in `game/`, `tests/` and `tools/` found nothing). Penumbra: `docs/spec/40-engine-capabilities.md:149-152` records that a layer reads the tracker a tick behind a script; it is now the same tick, and that file needs the one line (not re-read here: no game repository is in this container). Any game whose layer polled `ContactTracker::For` and compensated for the lag (read the Enter a tick late and acted a tick later) now acts a tick earlier.
To do:      Nothing for a game that does not read the tracker from a layer. Otherwise remove a compensation for the old lag, and re-record a baseline that a reacting layer fed.
Fallout:    None for the engine's own pins: the eleven replay pins and `kCanonical` and both recorded trails stand (the layers of the pinned scenes read no tracker). A game suite that records a layer's reaction to a contact is the one place a value can move, one tick earlier; neither live game has one by the card's search; not run.
Migrator:   none.
Switch:     None. A layer that wants the old reading keeps the previous tick's events itself.
Verified:   Cloud only: `test_simdriver` 1829 checks, which failed on 112 assertions (104 comparisons of the driver with the oracle, the order case and the hold case) when the move was made and before the named exception and the new expectations were written (19-tracker-move-failing-first-simdriver.txt), `tools/verify-tick-steps.sh` and its seventeen controls, `tools/check.sh docs`; the corpus as above (21-corpus-trackermove-columns.txt, 22-corpus-trackermove-shift.txt). Not run: MSVC, a second CPU, either game.

### A trigger now reports a body that something moves: a kinematic body entering a static trigger, and a kinematic trigger meeting a wall (S1): `PhysicsSystem::SweepAndPrune`'s pair rule    1e17876    5 December 2026
Level:      Behaviour. The engine's contact list GAINS PAIRS, so the tracker's events, the script ABI's `contactCount` and `contactAt`, the editor's "Contacts: N (M trigger)" count, `[Sim]`'s trigger overlaps and **`[Sim]`'s broad-phase pairs (`SimCounts::broadphasePairs`, which counts every pair the broadphase keeps, one that never reaches a hit too, and which `tools/speed` holds EXACTLY: none of its four scenes has a trigger, so `tools/speed/counts.json` does not move, but a game whose scene has a mover beside a static trigger sees its `[Sim]` broad-phase row rise)** rise for a scene with a kinematic body and a static trigger. **No `StateHash`, replay checkpoint, picture or solver result moves**: measured below.
Changed:    The broadphase dropped every pair whose two inverse masses are 0, which meant a static trigger (no rigid body) never reported a KINEMATIC body (inverse mass 0, because code moves it), and a kinematic body that is a trigger never reported a static wall: the usual shape of a platform, a lift, a moving sensor or a character controller moved by code. The pair is now kept when it has a trigger AND a body (`Proxy::hasBody`: the
            entity has a `RigidBodyComponent`, whatever its mass or kinematic flag; never terrain). A mass-0 dynamic body counts as a body. **Not changed (decision Q1): a kinematic body against static SOLID geometry, two kinematic solids, two statics with a trigger between them and a static trigger against terrain stay unreported.** Why it cannot move a hash: a trigger pair leaves the pair loop at the `continue` after its report, before anything is woken, corrected or
            made a constraint, and the loop only reads bodies; the new pairs only add entries to the lists. `testTheNewTriggerPairsLeaveTheSolveBitIdentical` holds it: a stack, a kinematic platform that crosses a static zone and a falling box that crosses another, with and without the triggers and with a list, without one and with both: every body is the same to the bit. The kinematic body is where it was put, and the trigger moves nothing.
            Cost: the new pairs reach the narrowphase every step in which a list is passed (the app always passes one); with no list and no `SimCounts` they are skipped (the early skip, in the entry below). `tools/bench`'s `physics_bench` has a fourth scene for it (40 kinematic platforms across 40 static triggers over 200 dynamic boxes): its checksum is unchanged, its trigger contacts go from 0 to 14000 over the 600 timed steps, and its time moves by less than the noise (0.38 ms a step against 0.40).
Affects:    Magic Portals (read from the card's search, not re-read here: no game repository is in this container): (1) `game/spike/main.cpp:598-605` prints 'exit trigger, player kinematic ... 0 if F2 holds': after this the row reads above 0 on a kinematic player (a measurement row, label 'measured'). (2) `game/sim/LevelBuilder.cpp:130, 157, 163, 487` builds `Area2D` as static trigger colliders and `:183` its movers as kinematic bodies: in the live game the app steps physics with a contact list
            and feeds the tracker, and MP never reads the tracker, so those pairs now cost narrowphase work every step and report to nobody; its own suites and spike step `PhysicsSystem::Update` directly, mostly with no list (`game/sim/Game.cpp:1168`, `tests/test_mp_routes.cpp:216`, `:676`, `tests/test_mp_timebase.cpp:227`, `:284`), and pay only the broadphase for them; only the spike passes a list (`game/spike/main.cpp:444-451`) and sees more contacts. (3) `game/sim/Impacts.cpp:139` copies the broadphase's
            MASK rule, not this one: it is unchanged by this commit. Penumbra: no use found.
To do:      Nothing is required. A game that does not want trigger events for kinematic bodies does not read them. To adopt: read the tracker's Enter and Exit for a trigger volume a platform or a mover crosses, in place of a game-side overlap test.
Fallout:    No game suite is expected to move (neither reads engine events or the ABI, and the solver's constraint set is unchanged by construction). Measured here against the records of the previous commit, GCC 13.3: `physics_bench` `stacks d4249878ec95c880`, `queries cbcced82187a528c`, `chains 1742f35dae6322aa`, `triggers 3c82297a7731e98e` all unchanged; all 79 ctest entries pass with the pinned `kCanonical`, both trails, `test_replay` and `test_speed` unedited. The corpus and the replay pins: see the record of the card.
Migrator:   none.
Switch:     None. The solver is untouched; a game that does not read the pair does not see it.
Verified:   Cloud only: `test_physics` 1021 checks at this commit; the four new cases FAILED against the old rule on assertions (10 failures: the kinematic body not reported on each of three steps, the sensor not reported, four rows of the hand-built broadphase, the platform adding no contacts) and pass with it. Not run: MSVC, a second CPU, either game.

### A contact says where, how hard and how fast, a trigger's Exit says it was a trigger, and the tracker keeps the speed a braked pair was closing at (S1): `PhysicsSystem::Contact`, `Update`'s `outApproaching`, `Proxy::hasBody`, `ContactTracker::Event`, `ContactTracker::Update(contacts, approaching)`, `kApproachMemoryTicks`    56344d5, 71259b4, 526de8c, 65a3dc6    5 December 2026
Level:      Behaviour (ONE case: a trigger pair's Exit event used to say `isTrigger == false` and now says `true`) and Compile (new members and a defaulted parameter, additive). No hash, replay file, picture, `[Sim]` count, `kCanonical`, recorded trail or `physics_bench` checksum moves: the contact list is an output that nothing in the solve reads.
Changed:    In the order a game meets it.
            (1) `PhysicsSystem::Contact` appends `glm::vec3 point` (the manifold's centroid: where the pair touches), `float impulse` (the normal impulse of THIS step summed over the manifold's constraints, mass x speed and not a force: divide by the step for a mean force; **0 for a trigger and for a body asleep, because sleeping removes the response and not the report**) and `float approachSpeed` (metres per second, never negative: the closing
            speed along the normal with each body's velocity AT the point, spin and a kinematic body's own velocity included, read before the solve and after this step's gravity, **so a body resting on a floor reads about g x dt (0.16 at 9.81 and 60 Hz), not 0**: it is the closing speed on the step the engine saw, not a physical impact speed, and not to be filtered). Appended, so every reader and every positional initialiser still compiles.
            (2) `PhysicsSystem::Update(registry, dt, outContacts = nullptr, outApproaching = nullptr)`. The fourth parameter, when given, is cleared by every call and receives a Contact (a NEGATIVE penetration, the closing speed before the solve, the trigger flag) for each SPECULATIVE pair: apart, and inside this step's reach. `outContacts` is unchanged (a speculative pair is still not an overlap, so the editor's count and every existing reader see the list they always saw).
            A trigger pair with a trigger in it is no longer worked out when the caller passed neither list and the context holds no `SimCounts` (it wrote nothing; with a `SimCounts` it is still worked out, so `[Sim]`'s trigger overlaps lose nothing). `Proxy` gains `bool hasBody{false}`, which the broadphase will read; set for every collider whose entity has a `RigidBodyComponent`, never for terrain.
            (3) `ContactTracker::Event` appends `point`, `impulse`, `approachSpeed` (all 0 on an Exit, like its normal). `ContactTracker::Update(contacts, approaching = {})` merges a pair's records over the tick's physics substeps: the FIRST decides the phase, normal, point and trigger flag, the impulses are SUMMED, the closing speed is the LARGEST; events come out in the order the pairs were first seen, and the default Exit order (the set's own, the one recordings were made
            against) is untouched. An ENTER's `approachSpeed` is the larger of its own tick's and the speed the pair was seen closing at before it touched, which `approaching` carries: a pair the solver brakes (a restitution of 0 stops it dead short of the surface, and gravity walks it the rest of the way) reads 0.16 to 1.3 m/s on its first overlap against a real 7.7 (a restitution-0 ball dropped 3 m; 2 to 17 percent of the truth at every one of twelve phases), and with the memory it reads the real one within 5 percent. **The memory outlives
            the pair's last record by `ContactTracker::kApproachMemoryTicks` = 32 silent ticks (at a tick of 1/64 s or longer; **half a second at a shorter one: see the review pass's entry above, which made it a time**), not the one the card drafted**: a stopped body has no reach (its margin is its own speed), so it can creep in unseen for up to 15 ticks (700 drops of 0.3 to 26 m), and with one tick the Enter read the braked speed for 11 of the 12 sweep heights. The limit: a body that stopped approaching for good and touches the same partner within 32 ticks reads the speed it had before. A Stay and a pair touching in the same tick ignore the memory,
            the Enter spends it, `Clear()` drops it and a held tick does not age it. A held tick turns an Enter into a Stay with `impulse` and `approachSpeed` 0 (no physics ran).
            (4) **A trigger pair's Exit says `isTrigger == true`** (it was `false` whatever the pair was: there is no contact to read the flag from, and the tracker hard-coded it). It is the flag of the last tick the pair touched. A script that filtered Exits by `isTrigger == 0` to mean "solid" now sees a volume's Exits as triggers, which is the point.
            (5) The tick (`SimulationDriver::Simulate`) passes `m_stepApproaching` to the solver and hands the tick's `m_approaching` to the tracker; the `physics` and `tracker` statements each gained one argument, and ARCHITECTURE.md 8f's table and `tests/test_simdriver.cpp`'s source-text markers quote them as they now read.
Affects:    Magic Portals (read from the card's search, not re-read here: no game repository is in this container): `game/spike/main.cpp:444-451` passes a contact list and reads `isTrigger` of contacts, not of tracker events; `game/sim/Impacts.hpp:3-26` and `game/sim/Trigger.hpp:3-9` rebuild first-touch, pre-solve speed and trigger overlap in game code, are the evidence for these fields, keep working, and are NOT to be replaced
            without re-measuring against the goldens that depend on them (`kRecentSteps`, `Impacts.hpp:113`); it never reads the tracker (no hit for `ContactTracker`, `contactAt` or `contactCount` in `game/`, `tests/`, `tools/`), so (4) cannot reach it. Its suites step `PhysicsSystem::Update` directly, mostly with no list: the early skip means a trigger pair costs them nothing more. Penumbra: no use found.
To do:      Nothing is required. To adopt: read `ContactTracker` events for trigger volumes and impact data in place of game-side watches (the first design question is `approachSpeed` against `Impacts.cpp`'s own speed: measure before replacing); a script that treated a trigger Exit as solid by `isTrigger == 0` stops doing so.
Fallout:    None expected for a game that does not read the tracker or the new fields. Measured on the cloud box (GCC 13.3, Release, `SUPERSONIC_WERROR=ON`) against records taken BEFORE the first edit of S1: `physics_bench` `stacks d4249878ec95c880`, `queries cbcced82187a528c`, `chains 1742f35dae6322aa` and the new `triggers 3c82297a7731e98e` unchanged; `test_determinism` `kCanonical` and both trails unedited; the 29-line corpus against the old binary's
            traces IDENTICAL (every file of every line, headless and windowed, 12 recordings replayed across the two modes) on the tree after the tracker commit. Games' own suites are NOT RUN here.
Migrator:   none.
Switch:     None needed: the fields are outputs, the second list is optional, the memory only raises an Enter's `approachSpeed`, and the Exit flag is the one behaviour (a script that wants the old reading ignores `isTrigger` on Exits).
Verified:   Cloud only, as above. Each new case was written against a stub first and FAILED on an assertion (14 in `test_contacts` for the tracker, 3 in `test_physics` for the list, 13 in `test_physics` for the fields, 3 in `test_contacts` for the Exit flag); the card's own memory (kApproachMemoryTicks = 0 here) fails its sweep at 11 of 12 heights. Not run: MSVC, a second CPU, either game.

### Collision layers can be named in a scene, and two entities can be told to pass through each other (S1): `PhysicsSettings::layerNames` (`LayerMask`, `LayerName`), `CollisionExceptions`, `PhysicsSystem::IgnoreCollision` and `IsCollisionIgnored`, an optional `LayerNames` key in a scene's Physics object, a fold in the state hash only while an exception is live, and layer names in the Inspector    3f847a1    5 December 2026
Level:      Data (one new OPTIONAL key, written only when a layer has a name) and Compile (new members and functions, additive). **Behaviour for a scene that names nothing and a game that ignores nothing: none**: no hash, replay file, picture, `[Sim]` count, `kCanonical`, recorded trail, `physics_bench` checksum or scene file moves (measured, below).
Changed:    In the order a game meets it.
            (1) `PhysicsSettings` gains `std::vector<std::string> layerNames` (index = bit, at most 32 used, an empty string is a layer with no name), `uint32_t LayerMask(std::string_view) const` (`1 << bit` of the first layer called that; **0 for an empty name and for an unknown one**, and a mask of 0 matches nothing, so a typo in a ray's mask is a ray that hits nothing, not one that hits everything) and
            `std::string_view LayerName(int bit) const`. Names are LABELS: the solver does not read them and the state hash leaves them out. `PhysicsSettings` is no longer trivially copyable (it holds a vector); `SolverSettings`, the 52-byte block the solver copies every step, still is. **A game that assigns a whole fresh `PhysicsSettings` every tick (Magic Portals does, `game/sim/Game.cpp:229-240`, `:416`) discards
            the names a scene authored**, exactly as it already discards `hasGroundPlane`; it can set `layerNames` in the same function.
            (2) The scene file. The Physics object carries `"LayerNames": ["Default", "Player", ...]` after the solver keys, written ONLY when any name is not empty (up to the last named layer, at most 32, each name escaped), in the saved file and in the Play/undo snapshot alike; a scene that names nothing is written byte for byte as before. The reader takes an absent key, a value that is not an array and `null` as no names, an element that is not a string as an empty name, entries past 32 as
            not there, and drops the empty names after the last one. The scene `Version` is not bumped. **An engine from before this change that loads a scene with a `LayerNames` key reads the scene and silently ignores the key.**
            (3) `PhysicsSystem::IgnoreCollision(registry, a, b, ignore = true)` and `IsCollisionIgnored(registry, a, b)`. A pair of entities that must pass through each other, in either argument order, covering every collider of both, trigger pairs included (an ignored pair is in neither the contact list nor the approaching list). Returns `false` and changes nothing for `a == b` and for a handle that is not a live entity. The state is a
            `CollisionExceptions` (sorted keys of the two full handles) in the registry's CONTEXT, **never saved and never in a replay file**: a game re-establishes its exceptions from its own state after a load. It is reset by every file load, snapshot restore (Play and Stop, undo and redo) and New Scene (`applyPhysicsSettings` assigns an empty one), pruned by every `PhysicsSystem::Update` of pairs that hold a handle that is no
            longer valid (a recycled slot is not the entity that was ignored), and folded into `StateHash::Compute` only while a pair has both handles valid, as an added sum over the entities' stable ids (their index where an entity has none): the order the pairs were added in, which way round they were given and how many scenes the process loaded cannot show, and with none the hash is what it was. **The time-travel debugger restores
            transforms and velocities only: a rewind does not restore exceptions.**
            (4) The Inspector: a collider's Collision Layers boxes are labelled with each layer's number and name when the scene names any (and a named layer above 7 is listed), and World Physics has a closed "Collision Layer Names" group. With no names the rows are drawn as they were. No automated check looks at it.
Affects:    Magic Portals (read from the card's search, not re-read here: no game repository is in this container): `game/sim/Impacts.cpp:139` copies the broadphase's mask rule by hand, so **a game that calls `IgnoreCollision` must mirror that rule there too**; `game/sim/Game.cpp:229-240` and `:416` replace `PhysicsSettings` and so lose authored names (MP builds levels from `.tscn`, so there are none) and NOT the exceptions, which are in their own context
            entry; its `LevelBuilder` places entities without going through `applyPhysicsSettings`, which is why `Update` and the hash both ignore a pair with a stale handle. Penumbra: no use found. Both searched in the card, not here.
To do:      Nothing is required. To adopt: name the layers in the scene (or in the `PhysicsSettings` the game builds) and read masks with `LayerMask`; call `IgnoreCollision` for a pair that must not collide and again after every level build, and mirror it in any hand-written pair test.
Fallout:    None expected, measured on the cloud box (GCC 13.3, Release, `SUPERSONIC_WERROR=ON`): `physics_bench` `stacks d4249878ec95c880`, `queries cbcced82187a528c`, `chains 1742f35dae6322aa` unchanged, and the new fourth scene `triggers 3c82297a7731e98e` equal to its value on the unmodified solver; `kCanonical` and both trails unedited (`test_determinism`); the buildScene hash with a default `PhysicsSettings` is
            still `1412746410774041804`; the 29-line corpus against the old binary's traces identical on the tree before this commit. Games' own suites are NOT RUN here.
Migrator:   none.
Switch:     Name nothing and ignore nothing: nothing changes.
Verified:   Cloud only: `test_physics` 990 checks, `test_serialize` 876, `test_determinism` 349, `test_scenemanager` 75, `test_undo` 205 at this commit; each new case FAILED against a stub of the code (66 assertion failures in all) before it passed. Not run: MSVC, a second CPU, the Inspector (no gate drives it), either game.

### The solver's tuning numbers are settings (S32): `PhysicsSettings::solver`, `SolverSettings` (`Sanitised`, `IsDefault`, `Substeps`), `core/SolverSettingsFields.hpp`, thirteen optional keys in a scene's Physics object, a fold in the state hash only when they are not the defaults, the solver's step rate applied in `SimulationDriver::Simulate`, and a Solver group in the Inspector    78d1933, c89d596, a3368ad, b95a7b5; tests from the sweep of deliberate defects 671079a, 9e73f63, b95a4d1    5 December 2026
Level:      Data (thirteen new OPTIONAL keys in the scene's `Physics` object, written only for a value that is not its default) and Compile (a new member of `PhysicsSettings`, a new type and a new header), additive. **Behaviour at the defaults: none.** No hash, replay file, checkpoint, picture, `[Sim]` count, `kCanonical`, recorded trail, `physics_bench` checksum or scene file moves for a scene, a game or a test that sets none of them: measured, below.
Changed:    In the order a game meets it.
            (1) Symbols and headers. `PhysicsSettings` gains one member, last: `SolverSettings solver`, a plain block of thirteen numbers (52 bytes, no allocation): `velocityIterations` 8, `jointIterations` 4, `slop` 0.005, `correction` 0.8, `restVelocity` 0.1, `bounceBurial` 0.15,
            `sleepLinearVelocity` 0.05, `sleepAngularVelocity` 0.05, `sleepTime` 0.5, `sleepWakeDistance` 1e-4, `defaultFriction` 0.4, `defaultRestitution` 0.3 and `stepHz` 60. Every default is the file-static constant it replaced in `PhysicsSystem.cpp` (`kSolverIterations`,
            `kJointPositionIterations`, `kSlop`, `kCorrection`, `kRestVelocity`, `kBounceBurial`, `kSleep*`, `kFriction`, `kRestitution`, and the app's 1/60 step), to the bit, and `test_physics` pins each. The lengths are metres and assume a world at the size of a person and a crate: the engine does not rescale them for a
            game that is not (a 2D game in pixels sets its own). `SolverSettings` has `Sanitised() const` (counts held to 1..64, lengths, times, speeds and the two material numbers to zero or more with a -0 made +0, `correction` to 0..1, `stepHz` to 15..480, and any value that is not a finite number back to its own default; the
            identity for a value in range), `IsDefault() const`, a defaulted `operator==`, and `Substeps(float gameTick) const`, which returns `{count, step}`: the tick over `1 / stepHz` rounded to the nearest whole number, never fewer than 1 nor more than 1024, each of `tick / count` seconds (a tick that is not a length is 1/60; the
            rate is read sanitised). `core/SolverSettingsFields.hpp` is new: the table of the thirteen rows (key, label, unit, tooltip, member, range, format, Advanced) that the scene writer and reader and the Inspector share, and the pure functions over it (`SolverFieldValue`, `SolverFieldIsDefault`, `ResetSolverField`,
            `SolverFieldsChanged`, `EffectiveSolverRate`, `FormatSolverRate`, `SolverGroupTitle`). `core/PhysicsSettings.cpp` and `core/SolverSettingsFields.cpp` are new files in `SupersonicCore`'s glob. The constants are DELETED from `PhysicsSystem.cpp`; a game that read them (they were file-local: none could) is unaffected.
            Nothing in the repository aggregate-initialises `PhysicsSettings` positionally (searched `src`, `tests`, `tools`, `plugins`); a game that does is unaffected by a new trailing member that has a default, and may meet `-Wmissing-field-initializers`.
            (2) The solver reads them, sanitised, once a step. `PhysicsSystem::Update` takes `settings.solver.Sanitised()` at the top and reads nothing else of the block: a value a game assigned from code, a scene file carried or the Inspector is editing in place cannot reach a loop bound, a division or `std::lround` unclamped. Settings come
            from three places that disagree about what is safe, and the values are made safe where they are USED and where they are READ, not once.
            (3) The scene file. Inside the Physics object, after `StableContactOrder` and `SortedContactExits`, a key is written for each value of the SANITISED block that is not its default, and only then (`VelocityIterations`, `JointIterations`, `Slop`, `Correction`, `RestVelocity`, `BounceBurial`, `SleepLinearVelocity`,
            `SleepAngularVelocity`, `SleepTime`, `SleepWakeDistance`, `DefaultFriction`, `DefaultRestitution`, `StepHz`), at `max_digits10` for those keys alone (a tuned 0.0123456789 survives a save; the Gravity keys keep their six digits, so no scene's text moves). A scene with all defaults writes the Physics line it always wrote,
            byte for byte, in both the saved file and the Play/undo snapshot (probed on six worlds against the unmodified tree). The reader takes each key with its default as the fallback and then sanitises, and logs ONE warning per load, `[SceneSerializer] N solver setting(s) in the scene's Physics block were out of range ...`, naming the
            keys, when that changed a value read from a file. A scene is loaded with the block ASSIGNED, never inherited (a load, New Scene, undo and Stop each replace the last scene's). The scene `Version` is not bumped. **An engine from before this change that loads a scene carrying a solver key reads the scene and silently ignores the key.**
            (4) The state hash. `StateHash::Compute` folds the sanitised block, after the two switches, only when it is not the defaults: one marker byte (0x53), then each field in declaration order (a count as four bytes, a float by its bits). At the defaults nothing is mixed, so every recording and golden is what it was; a replay recorded under one
            setting and played under another fails at its first checkpoint instead of agreeing by luck, and a value that sanitises to the default hashes as the default.
            (5) The solver's step rate. `SimulationDriver::Simulate` computes the physics substeps as `SolverSettings::Substeps(tick)` of the scene's `solver.stepHz` every tick, right before the solver (the tick's length is read once a frame, the rate is not: a rate written from a layer or a script inside tick k steps tick k+1, whichever frame that falls in, so the replay of a game that does it does not depend on the frame cadence), so the windowed app and the headless host (`SimulationHost`, `SupersonicHeadless`) both apply it. At 60 Hz the arithmetic is the expression the app used before, to the
            bit (`test_physics` compares them for ten ticks). **The count is rounded**: 90 Hz under a 60 Hz tick runs two steps and is really 120 Hz, and a rate below the tick's own is the tick's own, one step; the Inspector shows the rate that results. **Only that loop applies it.** A driver that calls `PhysicsSystem::Update` itself chooses its own step
            and never sees `stepHz`. `kFixedPhysicsStep` stays declared in `core/SimulationClock.hpp` but nothing in the engine reads it any more: the driver no longer divides by it (the solver's step is the scene's `solver.stepHz`, 60 by default) and the recording's fallback tick is `kDefaultGameTick`. It is kept for a game that names it, and a game that does should read `SolverSettings::stepHz` instead. `tests/test_simdriver.cpp`'s source-text markers for the two statements moved with them (that suite's own header says every commit that moves a statement edits them).
            (6) The Inspector. World Physics gains a Solver group, closed by default: its title counts the rows that are not their defaults ("Solver (2 changed)"), each non-default row has a mark and each row a Reset (and one for all), bounce burial, wake distance and the step rate are under an Advanced fold, a tooltip gives the unit and the default, and
            a read-only line shows the game's tick, the solver's steps in it and the rate they make (it and the footnote under "Reset all solver settings" wrap at the panel's edge). The tick itself (`Simulation.TickRate`) is not editable there. An edit made while playing is live tuning: Stop restores the scene's, and it is never recorded.
Affects:    Magic Portals (read from the card's search, not re-read here: no game repository is in this container): `game/sim/Game.cpp:229-240` (`UseWorldGravity`, `UseNoGravity`), called every tick (`:416`), and `game/spike/main.cpp:175-177` each build a fresh `PhysicsSettings`, set only gravity and assign it: the new block defaults, so nothing moves, **but a game that wants to tune the
            solver must set the fields inside those functions, because they replace the whole object every tick, and anything a scene authored in its Physics block is discarded by that assignment** (as `hasGroundPlane` already is). `game/sim/Game.cpp:94-107` (`ClampTranslations`) and `game/sim/Impacts.cpp:150-175` read only `.gravity`. `game/sim/Resting.hpp:10`, `:53` and
            `game/data/resting.json:31` (`moved_m` 0.0001) describe the engine's eight iterations, its slop and its wake distance: with `sleepWakeDistance` in the settings that number can be read instead of duplicated. Its solver-dependent suites (`test_mp_timebase`, `test_mp_contact_order`, `test_mp_wake`, `test_mp_hinge`, `test_mp_demolish`, the 128 routes of `test_mp_routes`)
            are pinned to the defaults and are expected not to move. **IMPORTANT FOR ADOPTION: `stepHz` is applied only by the app's loop.** Its suites and spike step `PhysicsSystem::Update` directly with their own step (`game/sim/Game.cpp:1168`; `tests/test_mp_routes.cpp:216`, `:676`; `tests/test_mp_timebase.cpp:227`, `:284`; `game/spike/main.cpp:296`, `:327`), and it mirrors the engine's
            gravity-per-step arithmetic from its own `ScriptClock::Step.physicsS` (`Impacts.cpp:150-175`), so a game that sets `stepHz` also changes its drivers and the step it feeds those mirrors. It sets the clock to 1/60 (`game/MagicPortalsLayer.cpp:293-296`) and so gets one 1/60 step a tick as before. Penumbra: no use found (it uses `SimulationClock` at 1/60,
            `game/PenumbraLayer.cpp:19`, `:107`, `:1361`, and no physics component); not re-searched here.
To do:      Nothing. To adopt: set the fields on the `PhysicsSettings` the game builds (Magic Portals: both functions in `game/sim/Game.cpp`), or author them in a scene's Physics block; replace a duplicated engine constant in game data with a read of the setting; a game that sets `stepHz` also updates any driver that calls `PhysicsSystem::Update` on its own;
            keep the lengths in metres or set them for the game's own unit.
Fallout:    None at the defaults, and measured on the cloud box against records taken BEFORE the first edit, on the unmodified tree (`c877307`): `physics_bench` (Release) `stacks d4249878ec95c880`, `queries cbcced82187a528c`, `chains 1742f35dae6322aa` before and after (GCC 13.3; Clang 18.1.3 gave `d4249878ec95c880 8e644dd8cb1f3060 1742f35dae6322aa` on the unmodified tree and on this one alike, which this entry called "the compiler's number": it was the BENCH's, a scene built from an argument list the two compilers evaluate in opposite orders, fixed in S1's review pass, and both give `cbcced82187a528c` now); `test_determinism` 242 checks before, 321 after, `kCanonical` 9336017844395371136
            and both recorded trails unedited; `tools/check.sh replay`: all eleven pins before and after (MainScene `0:4b4f6070b2b09b25 ... 180:146038be260a03e0`, TimeStutter, RandomWalk, SignalDemo and the corpus's K9 to K12); the 29-line corpus against the old binary's traces identical before and after. A game that adopts a non-default setting re-records whatever it moves, and the hash says so from
            the first checkpoint. Games' own replays and goldens are unchanged by construction and are NOT RUN here.
Migrator:   none.
Switch:     Leave the fields at their defaults (they are the old constants), or delete the keys from a scene. There is no global off switch because nothing changes until a setting is set.
Verified:   Cloud only, 5 December 2026, GCC 13.3 and Clang 18.1.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe 25.2.8 under Xvfb: a build of every target with no warning on both (Clang: 354 steps, at the review pass's tip); all 79 ctest entries pass on GCC (`test_hotreload` Skipped: the box is root), the six suites S32 touches pass with the same check counts on GCC and Clang (`test_physics` 813, `test_serialize` 846, `test_determinism` 321, `test_scenemanager` 57, `test_undo` 186, `test_simdriver` 1822: the counts after a review pass that fixed a frame-partition leak in (5), see the card's "Review and fix pass"); `physics_bench`, `kCanonical`, both trails, the eleven pinned replays and the 29-line corpus as under Fallout; `tools/check.sh docs`, `replay`, `headless`, `corpus` and `frames` pass (all of them, and the speed and fixtures runs below, again at the review pass's tip); the four speed scenes' counts equal `counts.json`; the eleven fixtures render identically with the old and the new engine (`tools/fixtures.py diff`: the committed baseline is for another Mesa and says NOT CHECKED here); 182 deliberate defects and deletions of the new code (170 of the first sitting, 12 of the review pass): 163 caught by a test (one, a fourteenth field added alone, by the compiler's `static_assert`), 18 that do not compile under `-Werror` and each have a variant that does and is caught, and 1 equivalent, a dead statement that was removed; no row has a bench checksum as its catcher (`docs/planning/2026-12-05-s32-mutants/`). The final tests were also run against a stub of the whole change, and every suite failed on assertions (161 of 813, 69 of 845, 44 of 321, 1 of 57, 9 of 186, 18 of 1822). NOT RUN: MSVC, a second CPU, a real GPU, PowerShell, `tools/check.sh asan`, `validation` and `options`, a person at the Inspector (an agent looked at it once through `--screenshot-ui`), and either game's suites (no game repository is in the container; the games are read-only data). Local steps: [docs/planning/2026-12-05-s32-local-handoff.md](docs/planning/2026-12-05-s32-local-handoff.md).
### The editor's Collider tool (S22b): `C` draws the selected collider and drags its faces, corners, radius and ends; picking honours a collider's `center`, covers capsules and, on request, selects a collider with nothing to draw; `core/ColliderGeometry.hpp`, `PickOptions`, `ColliderEdit`, `ColliderGizmo`    42f1aa0, 0a3fcb2, c73901f, c58685b, cba34f6, 2e79f9d, 5c74f18, aaefa09, bb70014, d50d6fb (the code and its cases), 3132fcf, 5194cae, 6b62685 (the record), and the review and fix pass 45e2ee5, 572cde1, cecff14, c6129d8, 35abbed, 5b8af6d, 795b680 (a case for the five overflow guards of `ApplyDrag`, and the raised floors), 72f434e (`tools/count_colour.py`) and 9fc4a48 (the mutants and the sweep) and its record (named in the card's "As built (running)")    6 December 2026
Level:      Behaviour (`Raycast::PickEntity` answers differently for an entity whose collider has a `center` offset, and for a Capsule collider; nothing else a game sees: no scene, prefab, hash, replay or picture changes), Compile (additive: new symbols and files, one defaulted parameter)
Changed:    The viewport has a fourth tool beside the transform gizmo's three (key `C`, Gizmo Mode > Collider): the selected entity's collider outline (the one the solver collides as: Box, then Capsule, then Sphere, then Hull, then Heightfield), with handles on a box's faces (and, in a 2D view looking down one of its axes, its four corners), a sphere's radius, and a capsule's radius and two ends, correct under rotation, non-uniform scale and parenting, in perspective or orthographic. A drag is ONE undo step, and a click that does not move is none (it writes every number back to the bit). A capsule's end dragged inward stops where the capsule becomes a ball, and the other end stays where it is; `ColliderEdit::DragState` gains `startRadius` and `authoredHeight`.  The inspector's Box, Sphere and Capsule sections gain "Fit to mesh bounds" and "Reset center", and a collider the solver ignores (a Sphere under a Box) says so. `Raycast::PickEntity` now (1) tests a Box or Sphere collider at its `center` offset, which it ignored (a collider with `center` 0 is tested with the same bits as before), (2) tests a Capsule collider by its own local bounds (radius wide, `max(height / 2, radius)` tall, at its `center`) and takes the three colliders in the solver's order, Box, then Capsule, then Sphere: an entity with a Capsule and no Box was tested at its MESH bounds, and one with a Capsule and a Sphere and no Box at the Sphere's cube, and neither is any more, and (3) takes a third parameter, `PickOptions options = PickOptions{}`: with `includeColliderOnly` it also picks entities that have a Box, Capsule or Sphere collider and no `RenderableComponent`, by the oriented box or the exact sphere or capsule the solver collides as (the editor passes it while Debug Draw > Colliders is on). New public symbols: `ColliderGeometry::` (core/ColliderGeometry.hpp: `Kind`, `KindOf`, `IsTrigger`, `PlaceBox`, `PlaceSphere`, `PlaceCapsule`, `PlaceField` and `ColliderCentre`, which were `DebugDraw.cpp`'s own and are moved: byte for byte but for `IsTrigger`, which reads each component with `try_get` and answers false for an entity that lacks it, where `DebugDraw.cpp`'s `isTriggerOf` read it with `get<>`; no valid call differs; and the new `World`, `Describe`, `DescribeEffective`), `ColliderEdit::` (editor/ColliderEdit.hpp), `ColliderGizmo` (editor/ColliderGizmo.hpp), `PickOptions`, `Raycast::IntersectRaySphere` and `IntersectRayCapsule`, `DebugDraw::EmitColliderOf`, `ViewportTool` and `ViewportToolRules::` (editor/ViewportTool.hpp, including `ReleaseTransformGizmo`, which ends an ImGuizmo drag the editor stopped calling; it is the one function there that touches ImGuizmo; `EditorLayer::ViewportTool` is an alias, with `GetViewportTool` / `SetViewportTool`), `InspectorPanel::SetViewIs2D`, `SupersonicApp::Editor()`. New files enter `SupersonicCore` by the source glob; the build also gains the suite `test_collideredit` and the host `collider_tool_host` (a program that runs the real editor with the tool on; not a suite).
Affects:    Neither game, as far as can be said: the card's reading (taken at an earlier commit and NOT re-read here, since no game repository is in the cloud container) found no use of `PickEntity`, `ImGuizmo`, `InspectorPanel`, `EditorLayer` outside comments, `WorldShapes` or any collider component in Penumbra (it does not build the editor: `CMakeLists.txt:5`), and in Magic Portals only `Raycast::ScreenPointToRay` (`game/MagicPortalsLayer.cpp:6223`), which does not change; it does not build the editor either. A game that calls `PickEntity` and has an entity with a Box, Sphere or Capsule collider that has a non-zero `center` gets a different pick for it. Any game that includes `core/DebugDraw.hpp` gains `EmitColliderOf` and nothing else; `DebugDraw`'s drawing is the same bits.
To do:      Nothing. A game that called `PickEntity` and relied on the collider being tested at the entity's origin offsets the collider accordingly.
Fallout:    No game test or golden is expected to move. The suites of the engine that read `PickEntity` (`test_raycast`: 28 old checks unedited and passing) do not move.
Migrator:   none
Switch:     `PickOptions{}` (the default) keeps collider-only picking off; the centre-offset correction has no switch. The tool is off until `C` is pressed and is not remembered between sessions, like the transform gizmo's operation.
Verified:   cloud only (GCC 13.3, Release with `-Werror`, Mesa lavapipe under Xvfb): `test_collideredit` (new, 16175 checks, the same count on GCC and on Clang 18) and `test_raycast` (547, from 28 checks before), `test_debugdraw` 346 unchanged by the move of its placement code; the tool is held to the SOLVER (a trigger probe 0.01 outside every vertex of the drawn outline of a box, a sphere and a capsule, solid and as a trigger, over random transforms and parents, touches nothing in one real `PhysicsSystem::Update`; one 0.01 inside touches). The real editor (`collider_tool_host`, `--screenshot-ui`, 1600x900) drew the outline through ImGui's Vulkan backend; `tools/count_colour.py` (new in the review pass, selftest of 14 controls; the whole picture, `--tolerance 24`) counts 1139 pixels of `Brand::Good` for a box, 1091 for a sphere and 818 for a box in a 2D view, and 1007 and 1174 of `Brand::Warn` for a trigger capsule and an invisible trigger volume and, with the transform gizmo as the tool, 2 of `Brand::Good` and 0 of `Brand::Warn` (the first pass's 1227, 1076, 1240 and 2 came from a script that was not kept, at a tolerance it did not say, and are dropped; the host's exit 0 means only that it did not crash). The review pass (the card's note) re-ran the mutants (137) and the statement sweep of what it added, and `tools/verify-headless-link.sh` 16 times in a row after its `grep -q` fix. NOT run: AddressSanitizer, UBSan and `-D_GLIBCXX_ASSERTIONS` over the new code (the orchestrator runs them once per integration; valgrind's memcheck was clean on `test_collideredit`, `test_raycast` and `test_debugdraw`), MSVC, a real GPU, a person using the handles (the card's editor checklist is in the handoff `docs/planning/2026-12-06-s22b-local-handoff.md`), and either game (their repositories are not here).

### S5 review fix pass: `SetActive(true)` on an entity that is already on changes nothing, a subtree is collected to its tip, nothing is saved or cloned that could not be read back, a scene that switches nothing off lays the UI out as before, and `SupersonicHeadless` and a script on a switched-off entity    5c95ce2, 31dee7f, 89f0d9f, 2fa1e29, 4dfa540, f556a1f (the code, one commit per item 1 to 6), 853f6a5, 5e7a4b0, b8f593d (cases), fc114a3 (item 7, the documents), e7237e9 (item 8, the picture check), 3a84118 and 0b6447c    5 December 2026
Level:      Behaviour (corrections to the S5 entries below, where each was first recorded; none moves a hash, a replay or a picture of a scene that switches nothing off), Compile: none
Changed:    In the order a game meets it. (1) `Activation::SetActive(registry, entity, true)` on an entity that is already on changes NOTHING and returns false, interpolation state included. It used to clear `InterpolatedTransformComponent::captured` and `InterpolatedCameraComponent::captured` over the entity's whole subtree whether or not it switched anything on, so per-frame code that called it to "make sure" an entity was on, between a drawn frame and the next tick, stopped `BeginTick` restoring the simulated value, and the tick and the state hash after it read the DRAWN one, which depends on the frame's alpha (an interpolated entity ticked 0 then 10 and drawn at alpha 0.25 or 0.75 started the next tick at 2.5 or 7.5 instead of 10, with two different hashes: `test_activation`). A script's queued `setActive(1)` on an entity that is on no longer snaps it every tick either (it used to switch that entity's interpolation off). The history is now forgotten only for what the call switched ON (the entity's own flag went), and only for the members that are on afterwards: a descendant with a flag of its own, or one under an ancestor that still has one, keeps its history until its own turn. The pooling recipe is unchanged: write the transform, then `SetActive(true)` on the entity that is OFF. (2) A subtree is collected to its tip however deep. `CollectSubtree(s)` (and with it `DestroySubtree(s)`, the script ABI's `destroyEntity`, `SavePrefab` and `CloneSubtree`) stopped at depth 4096, the bound `IsDescendantOf` has, so a chain of 5000, which a tree prefab or a scene may hold (a tree prefab's limit is its COUNT, 16384), was destroyed down to level 4096 and the rest left alive, the first of them with a `Parent` that named a destroyed handle. The walk has no depth bound now (each entity is listed once, which is what ends a Parent ring); `IsActive` and `IsDescendantOf` keep their 4096-step bound, which walks up from one entity. (3) Cost only, no result changes. `CollectSubtrees` with no roots builds nothing (the script engine calls it on every tick that queued anything, with no destroy on most of them, and it used to build the child map of every parented entity for the empty list); `SetActive(true)` of an entity that was on builds nothing and does not make the tag's pool; a leaf switched on (a pooled bullet) forgets its history with one pass over the parent links and no allocation, where it built the child map: 13.1 ms to 0.79 ms for 256 switch-ons in a 5000-entity hierarchy with an interpolated entity in ten (GCC 13.3, Release, a shared box), 0.005 ms where nothing is interpolated. (4) What is saved or copied can be read back. `SavePrefab` refuses (`ok == false`, "Cannot save prefab: ...") a subtree of more than `EntityListCodec::kMaxTreeEntities` (16384) entities, which `InstantiatePrefab` already refused, and a root that hangs from something inside its own subtree (a Parent ring, whose element 0 would be written with a `Parent` that `ValidateTree` refuses), BEFORE it touches the file, so a prefab that was there stays; `CloneSubtree` (the editor's Ctrl+D, "Could not duplicate.") returns empty above the same limit, and for a Parent ring no longer adds a second link to the copy's root (an EnTT assertion in a Debug build, the same entity twice in the pool in Release). `InstantiatePrefab` refuses a prefab whose `Entities` key is not an array (an object, a string, a number, true, null) with "Entities is not an array" and creates nothing, where it fell through to the flat layout and instantiated ONE bare "Prefab Entity" with `ok == true`. (5) The UI layout of a scene that switches nothing off is entry for entry what it was before the flag existed: the two `Hidden()` tests the audit added to `layoutStacksImpl` (a switched-off element takes no row; a switched-off stack is not a root) apply only when something IS switched off, so `StackedLayout::rects` is unchanged (a visible stack under a panel under a hidden stack was a root and its children had rectangles; it was skipped). Draws and hits were never affected. (6) `SupersonicHeadless` no longer refuses a scene for a script nobody registered that sits on an entity that is switched off (by its own flag or through a parent): `ScriptEngine::Update` skips such an entity before it looks the name up, so the windowed app says nothing about it, and a refusal where the app is silent is what the check must never be. (7) Documentation, no code: the Activation header, the ABI's `setActive` text, ARCHITECTURE 3d and the README now say that `SetActive(true)` of an entity that is on changes nothing, that ONE script's own `setActive(e, 0)` then `setActive(e, 1)` in a pass leaves `e` OFF (every switch-on before every switch-off, not "the last call wins": a pool holds a just-released entity until the next pass; `test_scriptabi` pins both orders), and that switching a body off makes `ContactTracker` report Exit for its pairs in an unordered container's order unless `PhysicsSettings::sortedContactExits` is set (a game that reads contact events by index while it deactivates bodies that touch something should set it). (8) `tools/verify-activation.sh` runs two more triples of the same shape (a second sun that casts a shadow and has a sky of its own, which an inactive sun must not be; a UI panel with a label and a button, compared through `--screenshot-ui`), six more scenes in `tests/smoke`; a game that runs the script against its own engine pin needs the new files.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): neither calls `Activation::SetActive`, `setActive`, `CollectSubtree(s)`, `DestroySubtree(s)`, `CloneSubtree` or a tree `SavePrefab` (the S5 entries' search of both clones; not repeated here: this container has no game repository), neither builds a hierarchy or switches an entity off (the S5 entries' reading of both), so nothing changes for either; the UI item is a no-op for a scene with nothing switched off by construction.
To do:      Nothing is required of either game. A game that called `SetActive(true)` every frame on an entity that was already on, to force a snap of an interpolated entity, writes the transform INSIDE a tick (simulation state) or switches the entity off and on; a pool never needs the call on an entity that is on. A game that reads a tree prefab or a scene file with a chain deeper than 4096 now gets all of it destroyed, saved and cloned.
Fallout:    No game test is expected to move. In the engine: `test_prefabtree`'s case that pinned a chain of 5000 as "the root and 4096 levels" (4097) now says 5001 and destroys them all; no pinned hash, replay, golden, count or picture moves (`MainScene` `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`, the ten other pins of `tools/check.sh replay`, `kCanonical`, `physics_bench` `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa`, the corpus and the speed counts).
Migrator:   none
Switch:     none (each item is a correction).
Verified:   cloud only, GCC 13.3, Release with `-Werror`, lavapipe under Xvfb: a build of every target with no warning; the whole `ctest` serially, 81 of 81 (`test_activation` Skipped by its own audio line, `test_hotreload` as root); Clang 18.1.3 with `-Werror`, every target, no warning, 81 of 81; `tools/check.sh replay` (all eleven pins as pinned, every corrupted-checkpoint control caught at its tick), `frames` (with `tools/verify-activation.sh`: three triples, each identical, repeatable and different with the control on; and the unmodified engine at `c877307` fails it at step 1 of the first), `speed` (the `[Counts]` and `[Sim]` of the four scenes equal `counts.json` exactly) and `docs`; `physics_bench` `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa` on GCC; the simulation corpus identical to the unmodified app's (29 lines, 128 files). Failing first: each commit's message quotes the run that failed on assertions before it (`test_activation` 15, `test_prefabtree` 4 and 25, `test_speed` 2, `test_uicanvas` 2, `test_simdriver` 2); the cases that cannot fail first say so, and the mutant each fails against is in `docs/planning/2026-12-05-s5-mutants/fixpass/`. Not run: MSVC, a real GPU, a second CPU, an audio device (so the audio leg that watches a real voice stop, and the engine's behaviour at all with a device), `tools/check.sh validation` (the layers are not installed on the box), a recorded fixtures baseline for this Mesa, the editor by a person, both games' suites.

### spawn_bench, and the decision not to build a PrefabPool (S5, step 10)    6d7972e    5 December 2026
Level:      Build (a new benchmark, `spawn_bench`, behind `SUPERSONIC_BUILD_BENCHMARKS`, in no ctest)
Changed:    `tools/bench/spawn_bench.cpp` times instantiating and destroying a four-entity prefab 10,000 times against re-applying its cached document to one instance that is switched off and on (a pool's best case, with the pool's own bookkeeping left out), and destroying fifty roots in a 5,000-entity world with and without a hierarchy, by `TransformSystem::DestroySubtrees` and by the walk it replaced, with the allocation counts where the build counts them. The card gates a `PrefabPool` (Acquire, Release, Prewarm) on reuse being at least twice as fast. Measured here (GCC 13.3, Release, a shared box, lavapipe not involved): 196.9 ms against 163.3 ms, **1.21x**, 65.0 allocations an instantiate-and-destroy against 51.0 a reuse. **The pool is NOT built.** What both games do by hand is what the README now documents as the recipe: switch the entity off instead of destroying it and keep your own free list; to place one from per-frame code write its transform and then `SetActive(true)` in the same step. The destroy numbers: with no hierarchy `DestroySubtrees` takes the fast path, 0 allocations and 0.53 ms for 200 destroys of fifty roots against the old walk's 0.70 ms and 3 allocations; with a hierarchy it destroys four entities for every root (200 entities against 50 that the old walk destroyed, its children surviving), 135.8 us a call against 74.7 us, and it allocates 405 times a call (the one child index, a set and a stack per root): paid only by a tick that destroys a parent in a world that has a hierarchy.
Affects:    Nothing a game builds: the benchmark is off by default and a subproject does not see it.
To do:      Nothing. A game that wants a pool follows the recipe above, or asks for one and shows that its own numbers pass the gate.
Fallout:    None.
Migrator:   none
Switch:     none
Verified:   cloud only, GCC 13.3, Release with -Werror: built and run once (log in /home/user/w1-evidence/S5/spawn-bench-1.log). Timings are a shared box's and are recorded, not asserted; the ratio is far enough from 2 that its noise does not change the decision.

### The editor and subtrees (S5, step 4): Delete takes the subtree, Delete (keep children), Ctrl+D duplicates the subtree, Save as Prefab writes it, an Active checkbox, dimmed rows, and "Entities" in the statistics    31fa724    5 December 2026
Level:      Behaviour (editor only: what Delete, Ctrl+D and Save as Prefab do), Compile (additive: `SceneHierarchyPanel::DeleteEntity`, `ConsumeDeletedCount`, `RequestDelete`'s meaning; `EditorLayer::duplicateEntity` gains an optional count)
Changed:    Delete, in the hierarchy's row menu and on the Delete key, now deletes the entity AND everything under it ("Deleted N entities."), where it used to delete one entity and promote its children; the row's menu has a second item, *Delete (keep children)* (offered only when there are children), that does the old thing. Either is ONE undo step, because the edit history snapshots the scene's text. Ctrl+D duplicates the subtree (up to the 16384 entities a tree prefab may hold: more is "Could not duplicate.") through `EntityListCodec::CloneSubtree`: every child with its own children, the copy of the root parented beside the original with the same local transform (to the bit: the copy used to be made through text at six digits, so a duplicate rounded its position), a joint hung from a body OUTSIDE the subtree kept hung from that body (the rule Ctrl+D always had, and the one a first design would have lost), one hung from a body inside hung from the copy, fresh stable ids, " Copy" on the root's name only. Save as Prefab writes the subtree as a tree prefab and says "Saved prefab to ... (N entities)." where it used to warn that the children were left behind; a root that hangs from a parent is saved where it stands. Placing a prefab selects the root. The Inspector has an *Active* checkbox beside the name (it calls `Activation::SetActive`, so switching on forgets the drawing history) and a note when the entity is off only because a parent is; a hierarchy row dims when its entity is inactive in the hierarchy, and the viewport pick skips an inactive entity (it stays selectable in the hierarchy). The statistics panel's "Active Entities: N", which would now be ambiguous, is "Entities: N" and "(M inactive)" when any are.
Affects:    Neither game builds the editor (the engine is built without it: Penumbra's `CMakeLists.txt:5`, from the card's reading; not re-read here). A game that wraps the editor's panels in its own tool calls `SceneHierarchyPanel::RequestDelete`, which now means the subtree.
To do:      Nothing. A person who relied on Delete leaving the children behind uses *Delete (keep children)*.
Fallout:    None for either game's tests.
Migrator:   none
Switch:     *Delete (keep children)* for the old delete; there is no switch for Ctrl+D (duplicate a childless entity and it is what it was).
Verified:   cloud only, GCC 13.3, Release with `-Werror`: the whole engine builds with the editor; `test_hierarchy` 136 checks (124 before: `DeleteEntity` takes the subtree, promotes with `keepChildren`, returns the count, refuses a handle that is not there), `test_prefabtree` 210 (`CloneSubtree` and the tree prefab the save writes). Failing first: with `DeleteEntity` stubbed to the old delete `test_hierarchy` failed 4 checks (a subtree of three left as one destroyed, "got 1, expected 3"). An agent looked at the editor through `--screenshot-ui` (lavapipe, a scene with an inactive subtree, not committed): the hierarchy row "Pool" is dimmed and the statistics read "Entities: 12 (1 inactive)". NO PERSON has used the checkbox, the two Delete items, Ctrl+D on a parent or on a jointed entity, the "Deleted N entities" wording or the dimming: that walk is in the local handoff. Not run: MSVC.

### Script ABI 14.6: `spawnPrefabEx` (the token of the spawned root), `setActive` (queued) and `isActive`, and `destroyEntity` now takes the subtree (S5, step 8)    169fc6c    5 December 2026
Level:      Compile (additive: the plugin ABI's minor goes from 5 to 6 (S1's physics and world slots are 14.5, which this merged after) and the world block gains three pointers, 14 to 17, after S1's `contactAtEx`; `ScriptEngine::PendingCommands` gains an `activations` vector), Behaviour (ONE meaning change inside the minor: `destroyEntity` destroys the entity AND everything under it; it used to promote the children to roots where they stood)
Changed:    `SupersonicScriptWorld` gains three slots at its END (a plugin of 14.0 to 14.5 loads in an engine of 14.6 and reads a prefix; a plugin built against 14.6 is refused by an older engine, naming both versions): `SupersonicEntity spawnPrefabEx(opaque, path, position)` queues the same spawn `spawnPrefab` queues (the slot that returns nothing is unchanged, with the same cap of 256 a tick and the same root position) and returns the TOKEN the spawned root will have, 0 when refused (no path, the cap, or ids run out). The engine reserves the root's stable id when the spawn is queued (X2's reserved id, which until now no ABI function handed back), so the token names nothing until the tick boundary - `entityValid` and every call that takes an entity answer "no such entity" for it - and names the root from then on; the children of a tree prefab get ids of their own when they are created and are found through the lookup calls. A script can `setActive` or `setPosition` what it just spawned in the same pass. Putting an entity in the world for a script to name puts the registry in use for stable ids, as handing out any token does. `void setActive(opaque, entity, int active)` is QUEUED, like spawn, destroy and `setPosition`, and takes effect at the tick boundary after the spawns and the `setPosition` calls (so a script that places an entity and switches it on is placed first, and the engine forgets that it was drawn where it was: no slide in) and before the destroys. It is queued because applied at once, the first switch-off of a pass would be invisible to the systems that have already looked and visible to the scripts that run after it; queued, every script of a pass sees the world as it stood when the pass began. Two scripts that disagree about one entity resolve the same way in every pool order: every switch-on is applied before every switch-off (each by the target's id), so the entity ends inactive (the same holds for ONE script's own calls: `setActive(e, 0)` then `setActive(e, 1)` in one pass leaves `e` off, as does the reverse order, so a pool that hands a just-released entity out again in the same pass holds it until the next one; and a `setActive(1)` on an entity that is already on changes nothing); a request for an entity destroyed in the same batch is skipped. This is the order-independence rule S4 made for `setPosition` and the group changes, applied here instead of the card's "in call order" (call order is pool order, and pool order depends on how components were added, so a world restored from a file could resolve a pass differently from the live one it was saved from). `int isActive(opaque, entity)` is Unity's activeInHierarchy: 1 when the entity exists and neither it nor an ancestor is switched off, as the pass began (nothing a script of this pass queued has been applied); 0 for an inactive one, a destroyed one, a token of another scene and 0. THE MEANING CHANGE: `destroyEntity` destroys the entity and everything under it, children first, each entity once however the requests are listed (a child and its parent, the same entity twice, a descendant queued before its root), and `ENTITY_DESTROYED` is emitted for every entity that goes and has an id (in id order, once each), not only for the ones a script named. The header's rule is that a change to what an existing function answers is a MAJOR bump; this one is taken as a minor, like 14.4's cursor value, because the card's open question 1 defaults to it (Unity and Godot cascade, the editor keeps "Delete (keep children)", and neither game calls the slot), and whether it stands is the owner's: the alternative is a new slot for the cascading destroy with `destroyEntity` left as it was, and the header says so. A plugin that wants the children to survive does not destroy their parent (a queued `setParent` arrives in a later minor). `ScriptEngine::ApplyPendingCommands` reports the number of entities destroyed, descendants included. S5 wrote this entry, its slots and its tests as 14.5 (it was built beside S1, which took 14.5 as well) and became 14.6 when the two were merged, S1's first: only the number moved, and the slots follow S1's `contactAtEx` in the world block (offsets 14, 15 and 16). The table of minors in `ScriptPluginApi.h` is renumbered as its rule says: the physics and world appends of S1 are 14.5, S5 is 14.6, S3's and X1's physics slots are 14.7 (merged after S5), S2's character block 14.8, S6's `setParent`, `parentOf` and `childrenOf` 14.9, the audio block 14.10, the input and UI appends 14.11, the globals and save requests 14.12 (as renumbered when S3 and X1 landed). NOT BUILT, deliberately: the first draft's spawn tickets (a counter in the registry, a 256-entry ring, `spawnedEntity`): the reserved id is a better ticket, reproducible without a ring, and the card's own API section drops them.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): no use of the plugin ABI (the S8 entry's search of `SupersonicScript`, `SUPERSONIC_SCRIPT`, `ScriptPluginApi`, `ScriptRegistry`, `ScriptComponent`, `HotReload`, `GameScripts` in both clones: none), so nothing to rebuild and no `destroyEntity` caller to surprise. Not searched again here: this container has no game repository.
To do:      A game that ships a script plugin rebuilds it against 14.6 only to use the three slots (a plugin of 14.0 to 14.5 keeps loading). A plugin that calls `destroyEntity` on a parent and wanted the children to live must stop destroying the parent. A plugin that spawns and wants to switch the new entity off before it is first simulated calls `spawnPrefabEx` and `setActive` on the token in the same pass.
Fallout:    None for either game. `test_scripts` (the minor 5 to 6 and the world block's size, 14 to 17 pointers) and `test_scriptabi` (a row for 14.6 in the table of blocks, the new slots' frozen offsets, the gate's two new cases) move, as every minor moves them; and ONE assertion of step 0's characterization case moved on purpose, with its reason beside it: "the child survives its parent as a root" became "a destroy takes the subtree" (`testScriptSpawnAndDestroyThroughTheAbiAsItIsBeforeSubtrees`, destroyed count 1 to 2). No hash, replay, golden or picture moves: `MainScene` `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`, `TimeStutter`, `RandomWalk` and `SignalDemo` record what they recorded, `kCanonical` and `physics_bench` are unchanged.
Migrator:   none
Switch:     Do not call the new slots; `destroyEntity` has none (see Changed).
Verified:   cloud only, GCC 13.3, Release with `-Werror`, `GameScripts` built: `test_scriptabi` 566 checks (503 before), `test_scripts` 96, `test_events` 246, `test_lookup` 151, `test_entityids` 277, `test_determinism` 247 and `test_hotreload` 116 (Skipped as root, as before) pass. Failing first: with the three slots wired to functions that do nothing (and the old destroy) `test_scriptabi` failed 31 of its 564 checks on assertions (log: /home/user/w1-evidence/S5/failing-first/abi-stub-test_scriptabi.log): no token, a switch-off that never happened, `isActive` always 0, two scripts disagreeing, a subtree destroy that took one entity of four, one event where two are owed. Not run: MSVC, a second CPU, a plugin loaded from a real DLL against 14.6 (the sample plugin is rebuilt and loads), both games' suites. AT THE TIP: `test_scriptabi` is 584 checks (another scene's token given to `setActive`, the destroy events in id order and once each, a spawn named in a registry not in use, no registry behind the pointer, ids that have run out).

### Every system honours the flag (S5, step 7): physics, joints and queries, the draw gathers, probes, the camera, the ambient light and the audio listener, lights, scripts, flipbooks, particles, animation, audio, navigation, tilemaps, the UI, the debug draw, and a hidden quad no longer holds a UV slot    6a37468, then 10b41d4 (the particle gather) and 12565a1    5 December 2026
Level:      Behaviour (for an entity that is switched off, and ONE change for entities that are not: hidden or switched-off materials stop holding texture-coordinate slots, and an inactive skin stops holding palette capacity), Compile (additive: `FirstActiveEntityOf` in `core/EcsUtils.hpp`, `AudioSystem::ShouldSound`, `RenderSystem::GatherParticleDraws`)
Changed:    An inactive entity is ABSENT to every system that simulates or draws entities; a few REACT, and a few deliberately do not look. SKIPPED: physics (an inactive body is not integrated, not gathered into the solver, not in a ray, an overlap or a grounding query, so its contacts end and `ContactTracker` reports Exit on the next tick), and a JOINT is ignored when either end is inactive, exactly as one whose partner was destroyed is (a body that hung from an inactive partner falls); the draw gather, the shadow casters, the scene bounds the cascades are fitted to, `SyncResources` (an inactive entity uploads nothing: its first active frame pays), the editor's viewport pick (an inactive entity is not clickable in the viewport and stays selectable in the hierarchy), engine particles (nothing emitted, nothing moved, nothing drawn), skeletal animation (no skeleton loaded, no clock, no pose, no palette), a flipbook (its clock is hashed state and stops, resuming where it was, and its material is not rewritten), scripts (beside `isEnabled == false`: the script clock keeps running with the simulation and is not restarted when the entity comes back), scene lights (`SelectLights`, and the "over the cap" count the renderer says) and 2D lights (`GatherLights2D`, so their shadows too), tilemaps (not baked or uploaded: the draw gather already hid them), navigation (an inactive collider stops blocking the grid), and the physics debug view. SEEDED: the UI has one step and no ten edits - `UISystem::LayoutStacks` puts every inactive entity and all its descendants into the hidden set both passes already test, BEFORE its early return, so a switched-off panel with no stack is hidden too, and a switched-off child of a stack takes no row (its siblings close up exactly as if it were deleted). `VulkanRenderer::syncProbes`: an inactive probe takes the branch of a probe over the cap and sets its slot to -1 (a plain skip would leave the slot it held and go on placing it). CHOSEN: `FindPrimaryCamera` returns the first ACTIVE primary camera, else the first active camera, else null (what a scene with no camera does today: the callers fall back to the editor camera); `FindAmbientLight` considers active lights only; the audio listener is the first ACTIVE camera (it is not the primary camera today, and that stays the audio card's question): a scene whose only camera or only sun is switched off renders as a scene without one. REACTED TO: audio treats an inactive entity's source as not playing (`AudioSystem::ShouldSound`), so the branch that already stops a voice and forgets it runs, and the authored `isPlaying` is untouched. NOT TOUCHED, because they must see inactive entities: the transform pass (an inactive entity keeps a world matrix, so the gizmo and reactivation work), the state hash's walk, the scene writer, the asset repointer, material sync (an inactive material stays current), the audio clip unload walk, the time-travel debugger, the warm-up and asset-watch registrations, and the by-name and by-group lookups (a script finds a pooled entity in order to switch it on); and `InterpolationSystem`, for the determinism reason in the entry above. SLOTS: `MaterialSystem::GatherUvTransforms` now skips a material whose renderable has `isVisible == false` (the main draw, the shadow pass and the bounds all skip such an entity, so no pass reads its slot) or whose entity is inactive, and resets its `uvSlot` to 0 like the no-transform branch does, so a hidden pooled quad no longer holds one of the 4095 slots (a material with no renderable at all is still served); `AnimationSystem::GatherPalettes` skips an inactive skin and sets its `paletteBase` to -1 as the over-capacity branch does, so it no longer starves an active skin behind it in pool order. Every skip leaves the iteration order of what remains untouched, which is why a world with nothing switched off is bit for bit the world it was (`physics_bench` `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa` before and after).
Affects:    Penumbra (pin 1a05128): it hides pooled sprite, particle and light quads with `isVisible = false`; the UV-slot change means those hidden quads no longer hold slots, so its workaround (`game/render/SpriteRenderer.cpp:215-224`, `game/render/ParticleRenderer.cpp:225-233`) and the 1024-particle budget comment (`ParticleRenderer.hpp:66-74`) become redundant and stay correct, `test_pn_render_particles.cpp:350` (a HIDDEN quad has no UV transform) keeps passing because the game still resets `uvScale` and `uvOffset`, and `test_pn_render_textures.cpp:499` (a fresh VISIBLE quad has none) is unaffected. Magic Portals (pin 1fc77be): effect quads hidden with `isVisible = false` (`MagicPortalsLayer.cpp:2655-2672, :2708`) and the edge-cover strip pool (`:6483-6495, :6665-6715`) stop holding slots; `test_mp_layer.cpp` and `test_mp_pictures.cpp` read the flag and are unaffected. Pictures do not change unless a game had exhausted the 4095 slots (which today draws a whole atlas where a cell was asked for). Neither game builds a hierarchy or switches anything off, so every other skip is one untaken branch. From the card's reading of both games (they are not in this container).
To do:      Nothing is required of either game. Optional: switch pooled quads from `isVisible = false` to `Activation::SetActive(registry, quad, false)` to take them out of every system (physics, scripts, audio, lights), not only the draw, and delete the three UV-slot resets; a game that kept a scene's only camera or only sun switched off on purpose gets the editor camera and no ambient from a sun, as for a scene without one.
Fallout:    No game test is expected to move; see Affects for the four to look at first (`test_pn_render_particles`, `test_pn_render_textures`, `test_pn_render_lights`, `test_pn_render_pause` for Penumbra: none can run here). Magic Portals: `test_mp_layer`, `test_mp_pictures`, `test_mp_effects`, `test_mp_sprites`, `test_mp_contact_order`, `test_mp_hinge` and the route suite (the physics gather order is untouched). The engine: `physics_bench`, the pinned replays, `kCanonical`, the corpus and the speed counts are unchanged.
Migrator:   none
Switch:     Item (the slots): none needed, it only removes pressure. Everything else is inert until something is switched off.
Verified:   cloud only, GCC 13.3, Release with `-Werror`: `test_activation` (new: 167 checks), `test_materials` 492, `test_skeletal` 162, `test_lightselection` 22, `test_light2d` 281, `test_nav` 139, `test_physics` 390, `test_uicanvas` 331, `test_uiinput` 95, `test_particles` 50, `test_sprite` 83, `test_tilemap` 213, `test_audio` 295, `test_raycast` 34, `test_debugdraw` 343, `test_scripts` 96, `test_scriptabi` 503 and `test_determinism` 247 pass unedited. Failing first (log in /home/user/w1-evidence/S5/failing-first): with the cases written and no skip in place `test_activation` failed 39 of its 161 checks on assertions (the block in the physics world, the hanging body that did not fall, the zone's Exit, three slots spent on hidden quads, the palette starved, the inactive camera returned, the ambient light, the script that ran, the flipbook that advanced, the emitter that emitted, the selected and gathered lights, the cells it blocked, the UI hidden set, click and row). The draw gather, shadow, bounds, probe-slot and primary-camera sites cannot be reached without a renderer: they are held by `tools/verify-activation.sh` (the next entry). The audio leg that watches a voice stop needs an audio device: it says NOT CHECKED without one and the suite ends Skipped (the decision it watches is held without a device). Not run: MSVC, a second CPU, a real GPU, both games' suites. AT THE TIP: the particle pass's gather is `RenderSystem::GatherParticleDraws` (the loop moved unchanged, so that a switched-off emitter's particles are held not to be drawn; the picture check cannot see it), and `test_activation` is 198 checks (the animation, particle, nav-sphere and palette cases, and the exact hash of the pinned world with one entity switched off, `10547441812884072814`, which the mutation pass and the sweep asked for; Skipped here for the audio leg), `test_tilemap` 216 and `test_debugdraw` 346. The mutation pass and the sweep are in docs/planning/2026-12-05-s5-mutants/README.md.

### Switching entities off (S5, steps 5 and 6): `InactiveComponent`, `Activation::SetActive` / `IsActive` / `IsActiveSelf` / `Any` / `InactiveCount`, `"Active": false` in scenes, prefabs and snapshots, and one byte in the state hash only while set    147f187    5 December 2026
Level:      Data (a new OPTIONAL key `"Active": false` on an entity of a scene, a prefab, a snapshot and an undo step), Behaviour (a state hash gains one term per switched-off entity and nothing for anything else, so no recorded hash moves until a game switches something off), Compile (additive: a new component `InactiveComponent` in `core/Components.hpp` and a new header `core/Activation.hpp`)
Changed:    There was no way to take an entity out of the world: a pooled bullet or spark was a hidden quad that still collided, sounded and held a texture-coordinate slot, and both games pool that way by hand. `InactiveComponent` is an empty authored tag: "this entity is switched off, and so is everything under it". `Activation::IsActive(registry, entity)` (Unity's activeInHierarchy) is false when the entity or any ancestor carries it, walks the parent links with the 4096-step guard `TransformSystem::IsDescendantOf` has, and caches nothing: it is right after `SetParent`, a scene load, a codec read, the editor's direct writes to `HierarchyComponent` and the promotion of a deleted parent's children. The consequence, deliberately: reparenting an entity under an inactive parent makes it inactive, and promoting a child out of a deleted inactive parent makes it active. `IsActiveSelf` asks the entity alone, `Any(registry)` is two pointer reads that tell a system once before its loop whether anything at all is switched off (so a scene that never switches anything off pays one branch per system), and `SetActive(registry, entity, active)` is safe to call twice (it never emplaces a second tag, which EnTT asserts on) and returns whether the entity's own flag changed. `SetActive(true)` on an entity that WAS off also clears `InterpolatedTransformComponent::captured` and `InterpolatedCameraComponent::captured` on the entity and the descendants that are on once its flag is gone, so an entity placed just before it was switched on does not slide in from where it was last drawn (the next tick takes its transform as it is, the first-tick rule of `InterpolationSystem::EndTick`); `SetActive(true)` on an entity that is already on changes nothing (the review fix pass, below), and `SetActive(false)` touches no interpolation state. THE POOLING RECIPE that follows from it and from a rule that already held for every interpolated entity: a write to its `TransformComponent` OUTSIDE a tick is draw-only and the next `BeginTick` puts it back, a write INSIDE a tick is simulation state; so to place a pooled entity from per-frame code, write the transform and then call `SetActive(true)` in the same step, while it is off. `InterpolationSystem` keeps running for an inactive entity on purpose: it is what keeps the hashed `TransformComponent` a function of the simulation and not of the frame rate, however the entity became inactive. The codec writes `"Active": false` only when the tag is present, right after the tag, so every scene, prefab and snapshot written before today is byte for byte what it was (held by `test_serialize`'s literals), and reads it by the layering contract: an absent key, or a value that is not a boolean, leaves the entity alone; `false` switches it off; an explicit `true` switches it on. An instance spawned from a prefab saved from an inactive root starts inactive, a duplicate carries the flag, and an undo, a redo and Play then Stop restore it. `StateHash::Compute` mixes a domain word and one byte for an entity that carries the tag and nothing for one that does not (the pattern of the physics switches), so a recorded hash, a replay checkpoint and `test_determinism`'s pinned values are unchanged until a game switches something off (a world pinned from the unmodified tree reads the same value after: `test_activation`). What is hashed is the entity's OWN flag: "inactive in the hierarchy" is a pure function of the flag and the parent links, which are not hashed (`HierarchyComponent::parent` is not state today, and that stays S6's and X2's question). This commit adds the flag, the question and the persistence; the systems that honour it, and the editor's checkbox, follow in the next entries.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): nothing is switched off by either, and a game that never writes the tag sees no key, no hash term and one extra branch per system once the audit lands. Neither uses the changed API (the card's search: 0 hits for `SetActive`, `activeSelf`, `InactiveComponent`, `DisabledComponent`; the only hit for `SetActive*` is `PerfOverlay::SetActivePreset`, which is unrelated). Not searched again here: this container has no game repository.
To do:      Nothing is required of either game. A game that wants to take an entity out of the world calls `Activation::SetActive(registry, entity, false)` instead of hiding its quad, and back with `true`; and places a pooled entity from per-frame code by writing the transform and then `SetActive(true)` in the same step. A game that keeps its own parallel records of "which entities are off" and reads `HierarchyComponent` itself should ask `IsActive`.
Fallout:    No game test is expected to move: no hash, replay, golden or picture changes while nothing carries the tag (`MainScene` `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`, `kCanonical`, and the scene and flat-prefab literals of `test_serialize` are unchanged).
Migrator:   none
Switch:     Do not write the tag.
Verified:   cloud only, GCC 13.3, Release with `-Werror`: `test_activation` (new), `test_undo` 175 (a case for the flag through undo, redo and Play then Stop), `test_serialize` 693, `test_determinism` 247, `test_hierarchy` 124 and `test_prefabtree` 210 pass. Failing first: with the tag and `Activation` in and the codec and the hash not yet changed, `test_activation` failed the persistence, hash and descendant-interpolation cases on assertions (the key not written, "got 0, expected 1", the hash not moved by a switched-off entity, `captured` not cleared on a descendant) and `test_undo`'s new case failed 6 checks (log: /home/user/w1-evidence/S5/failing-first). Cases that cannot fail first and say so: the interpolation cases of `test_activation` pin a rule that holds before and after (they fail when InterpolationSystem is made to skip an inactive entity, shown by mutation, not by this run). Not run: MSVC, a second CPU, both games' suites.

### Subtrees and tree prefabs (S5, steps 1 to 3): `EntityListCodec`, `TransformSystem::CollectSubtree(s)`, `DestroySubtree(s)` and `DecomposeWorld`, a prefab that is a tree of entities (Version 3, an `Entities` array), a parented prefab root saved at its world placement, `AssetVersion::kPrefabTree`, and optional trailing parameters on `InstantiatePrefab` and `ComponentCodec::Write`    5dfda13    5 December 2026
Level:      Data (a new prefab layout and version; a parented root is now written at its world placement), Compile (additive: `EntityListCodec` and the `TransformSystem` primitives are new, and `InstantiatePrefab` and `ComponentCodec::Write` each gain a trailing defaulted parameter, so every existing call compiles unchanged), Behaviour (saving a PARENTED entity as a prefab writes a different file)
Changed:    (1) `SavePrefab` writes the entity AND ITS SUBTREE. An entity with no children is the FLAT layout every build has written, `"Version": 2`, byte for byte: an unparented, childless entity writes the file it always wrote, rotated roots included (the world-placement rule below never touches an unparented root, because decomposing a matrix re-derives the Euler angles and is not an identity on every triple). An entity with children writes `{ "Version": 3, "Entities": [ root, ...descendants ] }`, each element what a scene writes for an entity with `"Parent"` and `"JointConnectedBody"` as indices into that array (a joint whose partner is outside the saved subtree writes nothing, as before, and hangs from its world anchor in the instance). `InstantiatePrefab` reads either layout and returns the root; a tree is validated BEFORE anything is created (index ranges, entity 0 has no `Parent`, every other entity reaches entity 0, no cycle, at most 16384 entities, and an `Entities` key that is an array: one that is not is a damaged tree and is refused), so a malformed one returns `entt::null` with a message and leaves the registry as it was, and every link is rebuilt INSIDE each instance (spawn one tree prefab twice and each copy's children hang from that copy's root, each joint from that copy's partner). A new optional fifth parameter, `std::vector<entt::entity>* created`, lists every entity made, root first; the root gets the "Prefab Entity" tag and the default transform if the file has none, children are as authored. (2) A PARENTED root is written where it STANDS: the file carries no parent, and it used to write its parent-relative local transform and come back unparented and somewhere else. If the root hangs from a parent that has a transform, `SavePrefab` now writes a copy of its transform overwritten with the decomposed world matrix (`TransformSystem::GetWorldMatrix`, the resolved one: a caller that has moved something since the last resolve resolves first). A root with no such parent is written exactly as stored. (3) The version is per FILE KIND: `AssetVersion::kPrefabTree` (3) is the prefab reader's newest, `kPrefab` stays 2 (a flat prefab keeps it), and the scene (`kScene`, 3 since stable ids) and material (`kMaterial`, 2) readers keep their own, so a material marked 3 is refused whatever the prefab reader has learnt. An older build refuses a tree prefab with the "written by a newer build" message instead of instantiating one empty entity. A prefab file marked 3 used to be refused (`test_serialize`'s `testAFutureSceneIsRefusedAndChangesNothing` pinned it as "the future's"); it is now a tree prefab, and the pin moved to 4 with the message "reads up to 3". (4) The scene writer, its validator and its loader give the mapping of an entity's links to indices to `EntityListCodec` (`WriteArray`, `Validate`, `ReadArray`, plus `ValidateTree` and `CloneSubtree`): the one place a scene, a tree prefab and the editor's duplicate map an entity to an index. A scene is written, refused and read exactly as before, with the same refusals in the same order (a literal captured from the unmodified writer, with and without stable ids, is held by `test_serialize`). (5) New primitives on `TransformSystem`: `CollectSubtrees` / `CollectSubtree` (each root first, then its descendants, parents before children, children in the order `view<HierarchyComponent>` yields them: a function of the registry's state and of nothing an unordered container decides, which is what makes the entity indices a later spawn is given reproducible), `DestroySubtrees` / `DestroySubtree` (children first, the root last; each entity once, however the roots are listed; a root already taken by an ancestor is skipped), and `DecomposeWorld`. Both collectors take ONE pass over the hierarchy for all the roots of a call, have no depth bound (the review fix pass: they stopped at 4096) and build nothing for no roots at all, and return the roots at once when nothing in the registry has a parent (both live games build none), so a tick that destroys fifty bullets costs what it did. `OnParentDestroyed` and `OnParentsDestroyed` are unchanged: they are the primitives behind "delete, keep children". `ComponentCodec::Write` gains a trailing `const TransformComponent* transformOverride` (written as the entity's "Transform" in place of its own).
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): neither uses the changed API (the card's search of `game/` and `tests/` of both for `PrefabSerializer`, `InstantiatePrefab`, `SavePrefab`, `SceneSerializer`, `ComponentCodec`, `AssetVersion`, `HierarchyComponent`, `SetParent`, `OnParentDestroyed`: 0 hits; neither stores a prefab or a scene file). Not searched again here: this container has no game repository. Both games call nothing the scene writer's move touches directly; what they save is written by the same bytes.
To do:      Nothing is required of either game. A game that stores prefabs and re-saves one that was saved from a PARENTED entity writes a different file now (its world placement): re-save it, or edit its Position. A game that reads a prefab file itself (a tool) must handle the tree layout (`Entities`) or keep to flat prefabs. A game's own code that calls `ComponentCodec::Write` or `InstantiatePrefab` compiles as it was.
Fallout:    No game test is expected to move. In the engine: `test_serialize`'s `testAFutureSceneIsRefusedAndChangesNothing` moved from "a Version 3 prefab is refused, reads up to 2" to "a Version 4 prefab is refused, reads up to 3" (above); every other pinned value is unchanged (`MainScene` `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`, `kCanonical`, `physics_bench` `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa`).
Migrator:   none
Switch:     The flat layout needs none; a tree prefab is written only for an entity that has children, so a game that wants the old one-entity file saves a childless entity.
Verified:   cloud only, GCC 13.3, Release with `-Werror`: `test_prefabtree` (new, 210 checks), `test_serialize` 693 (687 before; the two new characterization cases hold the scene writer and a flat prefab to literals captured from the unmodified tree), `test_hierarchy` 124 unchanged. Failing first: with the final signatures stubbed to the old behaviour `test_prefabtree` fails 51 of 155 checks on assertions (no tree is written or read, nothing is collected or destroyed past the roots, no link is rebuilt). Not run: MSVC, a second CPU, both games' suites. AT THE TIP: `test_prefabtree` is 253 checks (the words of each refusal, a stray element among the entities, a dead root with no hierarchy, a tree root's defaults, the success message).

### HU17, C6 and C7: `--headless`, `SupersonicHeadless`, `SimulationHost` and `RunHeadless` run a world with no window, device or audio; `SupersonicApp` refuses `--headless` by throwing; `LaunchOptions::headless`, `UsageErrorExit` and `AppRefusal`; `RecordingSession::ReplayExhausted` and `RecordingTickCount`; `HotReloadEngine::LoadInPlace`; `::test::notChecked`    C6: 2487b71, cab61c3, 583357d, af7dd8e and its fix pass 1783803, 57854df, c3b28f1, b393102, d70e99e; C7: 6085e71, 193d74c, 4b5ab34, c418543, c25bbf1 and its fix pass 6e6cd6a, 629c805, f501982, 0d4029e, ff281e0, 9c7a993; C8 (the finish): 62e0314 and the commits after it    29 and 30 November 2026
Level:      Compile and Build, additive (the headers `core/HeadlessRun.hpp` and `core/SimulationHost.hpp`, new members of `LaunchOptions`, `RecordingSession` and `HotReloadEngine`, the CMake option
            `SUPERSONIC_BUILD_HEADLESS` and the target `SupersonicHeadless`), and Behaviour for ONE case: a program that forwards a command line containing `--headless` into a `SupersonicApp`
            (it now throws; before, the parser said "unrecognised option"). No hash, replay file, picture, `[Sim]` count, route or checkpoint moves.
Changed:    In the order a game meets it.
            (1) Symbols and headers. `LaunchOptions` gains `headless`, `static int UsageErrorExit(int argc, const char* const* argv)` (the status of a refused command line: 2 when `--headless` is among its
            arguments, 1 otherwise, as before) and `static std::string AppRefusal(const LaunchOptions&)` (the sentence `SupersonicApp` throws); `LaunchOptions::Usage()` gains the flag's block, so a test that
            compared it byte for byte moves. `RecordingSession::ReplayExhausted(tick)` is the ONE site of the end-of-replay rule (`Step` asks it where it compared inline) and
            `RecordingSession::RecordingTickCount()` is the ticks a recording holds so far. `HotReloadEngine::LoadInPlace(path)` opens a plugin from its own path (the same ABI gate, the same registration),
            WRITES AND DELETES NOTHING and never watches (`Poll` does nothing after it): `WatchPlugin` copies the plugin to `<stem>.loaded<serial><ext>` beside it, so two headless processes started
            together beside one plugin wrote the same two file names and a read-only plugin folder could not load; `WatchPlugin` is unchanged for the windowed app (its shared tail is two private functions
            now). `core/SimulationHost.hpp`: `SimulationHost` owns a registry, a layer stack, a scene manager, a contact tracker, a pacer, a recording session and a `PlayMode`, with a `SimulationDriver`
            declared last; surface `PushLayer`, `Registry()`, `Driver()`, `Session()`, `RunFrame(float)`, `RunFrames(n)`, `RunUntil(pred, maxFrames)`, `Hash()`, `Tick()`, `Finish(out)`,
            `ReplayExhausted()`, `Detach()`, `StartupScene()`, `Options()`, `Manifest()`, `Step()`. `core/HeadlessRun.hpp`: `RunHeadless(options, manifest = nullptr, attach = {}, streams = {})` (the verb
            both mains call, with a handler of its own; a game's own `main` calls it with `[&](SimulationHost& host) { host.PushLayer(...); }` to run its world headless) and the pure functions
            `HeadlessVerdict`, `HeadlessResultName`, `HeadlessExitCode`, `HeadlessCutShortNote` and `FormatHeadlessLine`. `tests/TestHarness.hpp` gains `::test::notChecked(what)` (additive; a game's suites
            use the same header through `supersonic_add_test`): it prints `NOT CHECKED here: <what>`, counts one check, and a suite that ends with no failure and at least one such call prints
            `SKIPPED: ...` and returns 77, which `ctest` lists as Skipped for a suite registered with `SKIP_RETURN_CODE 77`; a suite that never calls it ends as it did.
            (2) Files. `src/headless_main.cpp` holds a second `main` and is excluded from `SupersonicCore` as `main.cpp` is: **a build that globbed `src/*.cpp` into a target of its own gets two `main`s**.
            `src/main.cpp` routes the flag with one early branch, `if (options.headless) return RunHeadless(options);`, after the `options.ok` check and before the log sink (a headless run opens no
            `supersonic.log`, and the branch is outside `main`'s `try`, which is why `RunHeadless` has a handler of its own); a refused line returns `UsageErrorExit(argc, argv)` where it returned a bare 1.
            `SimulationHost.cpp`, `HeadlessRun.cpp` and, from C1 to C5, `RecordingSession.cpp`, `SimulationDriver.cpp`, `ScriptPluginPath.cpp` and `StartupWorld.cpp` are in `SupersonicCore`'s source glob, so
            Android and iOS compile them too (`!SUPERSONIC_WINDOW_GLFW` answers exit 2): NOT CHECKED here.
            (3) CMake. Option `SUPERSONIC_BUILD_HEADLESS` (default ON only when the engine is the top-level project: **a game that builds the engine as a subproject gets neither the option nor the
            target unless it asks**, `-DSUPERSONIC_BUILD_HEADLESS=ON`) and target `SupersonicHeadless`, linked with `-Wl,--as-needed` on Linux (and, in `tests/CMakeLists.txt`, the headless test programs
            too: under Clang 18 they NEEDED `libvulkan.so.1` and `libasound.so.2` without it). `SupersonicHeadless`, `test_simdriver`, `sim_trace_headless` and `headless_probe_host` NEED only libstdc++,
            libm, libgcc_s and libc (measured with `ldd` and by `tools/verify-headless-link.sh`); `SupersonicEngine` NEEDS the Vulkan loader before `main` runs, which is why a second executable
            exists. `-DSUPERSONIC_BUILD_HEADLESS=OFF` leaves it out of a top-level build.
            (4) The run and its exit status. `--headless` (or `SupersonicHeadless`, which inserts it ahead of the user's arguments) runs `--frames <n>` frames of the scene or the ticks of a `--replay`
            in virtual time, with no window, device or audio, and ends in ONE line on stdout, `[Headless] scene=<path> step=<seconds> frames=<F> ticks=<T> recorded=<N or -> hash=<16 hex>
            result=<ok|diverged|stalled|short>`, after the replay's own unchanged lines (`Replay reproduced N of M recorded tick(s) ...`, `Replay diverged at tick T: ...`); the step is the float with nine
            significant digits (`0.0166666675`, `0.0399999991`), because that is what `--fixed-step <s>` needs to give the same float back. It implies `--fixed-step` 1/60 unless a step is given, needs
            `--frames` or `--replay` (nobody is there to close a window), `--record` needs `--frames`, and `--window WxH` is accepted and is the size of the virtual view a layer's `ViewportInfo` reports.
            Exit status: **0** it ran and, for a replay, reproduced (a `--frames` prefix of a recording counts, and says on stderr which ticks it did not run); **1** it ran and did not pass: a replay that
            diverged, stalled, or ended SHORT (a quit by the game before the frames asked for or before the recording's last tick; `LaunchOptions::ReplayFailure` is NOT extended, so a person closing the window
            of a windowed replay still exits 0); **2** it never ran or died: a refusal after parsing, an exception from the constructor, a layer's `OnAttach`, a tick or `OnDetach` (`[Headless] fatal:
            <what>`), and a command line the parser refused with `--headless` among its arguments. The result line is printed exactly when the run reached its end (exit 0 or 1). Without `--frames` the
            recording ends the run, which equals the recorded run's frame count only for a recording made at one tick a frame: the file records no frame step or count (a replay is valid at the step it was
            recorded at, and the step used is printed). **A replay run past the end of an interpolated recording diverges at its final checkpoint, as the windowed app's does (H7, pinned, not repaired).**
            (5) Refusals. `--headless` is REFUSED, naming both flags in either order (`--headless and --hidden cannot both be given: there is no window to hide`), beside the fourteen flags that ask for a
            window, a device or a picture: `--hidden`, `--fullscreen`, `--windowed`, `--screenshot`, `--screenshot-ui`, `--screenshot-every`, `--vulkan-1-0`, `--compact-scene`, `--gpu-timers`,
            `--debug-labels`, `--debug-draw`, `--present`, `--max-fps` and `--cursor-mode` (exit 2). `SupersonicHeadless --import-assets` is refused (`--import-assets is SupersonicEngine's`, exit 2); beside
            `SupersonicEngine --headless` it is not (`main()` runs it first and exits). **`SupersonicApp`'s constructor refuses `LaunchOptions::headless` as the first statement of its body, by throwing
            `std::runtime_error("--headless needs a SimulationHost: this program constructs a SupersonicApp; SupersonicEngine and SupersonicHeadless route it, a game's main calls RunHeadless")`**
            (before the log line and before the job system starts; a game whose `main` catches `std::exception` exits 1 with the sentence). A host refuses, with `[Headless] <reason>` and exit 2: no scene and
            not a game, a scene that did not load, `Play` that failed, a replay that is missing or holds no tick, a recording that cannot be written, a fixed step set and outside (0, 1] when the options
            skipped the parser, and a scene that names an ENABLED script nobody registered (`No script named '` in the line; a disabled one is skipped, as `ScriptEngine` skips it, so the windowed app
            says nothing about it either, and an enabled one the windowed app only warns about once and runs on: **a scene run both ways without its plugin differs in exit status**).
            (6) What a host publishes and does not. `SimulationHost`'s constructor is `SupersonicApp`'s statement for statement and in the app's order, minus what needs a window: the options' warnings, the
            manifest, the asset root of a game, the virtual view's size (`--window`, else the manifest's, else 1280x720), `Input::LoadDefaultBindings`, the built-in scripts and the plugin loaded IN PLACE,
            `Input::IgnoreLiveDevices(true)` with the window unfocused, `PublishContext`, `EntityIds::Attach` BEFORE the load, the asset scan, `LoadStartupWorld`, the scripts looked up once, and the recording
            session last. It publishes the contact tracker and the scene manager and NOTHING the window or the renderer owns (`MeshRegistry*`, `TextureRegistry*`, `UIImageStore*`, `WindowControl*`,
            `RenderScaleControl*`, `ScreenOverlay*`, `WorldShapes*`, the render counters, the GPU times, `DebugDrawSettings`): **a layer must `find<>` them**. It starts no job system, builds no demo scene, opens
            no audio, keeps no animation or material library, no `SimCounts`, no time-travel recorder and no asset watcher, and never polls the plugin; the script ABI's animation block therefore reads as
            absent (`play` does nothing, `isPlaying` answers 0), and `StateHash` folds no animator, so a script that branches on it and writes hashed state drifts in a headless run only. A second live host
            in one process is a `std::logic_error`, temporarily (`Input` is process-global); sequential reuse is supported and `RunHeadless` RESETS NOTHING the process owns (the quit latch, the `Input`
            statics, the script registry): a latch left set by an earlier run ends the next at frame 0 as `short`, and a game that records and replays in one process calls
            `Application::ClearQuitRequest()` and `Input::IgnoreLiveDevices(false)` between the two.
            (7) The windowed app changes in exactly FIVE places and does what it did: `SupersonicApp`'s constructor (one first statement and its include), `RecordingSession::Step` asking `ReplayExhausted`,
            `LaunchOptions` (the flag, its block, `Usage()`, `UsageErrorExit`), `src/main.cpp` (the branch and `UsageErrorExit(argc, argv)`) and `HotReloadEngine` (the copying path now calls two private
            functions, `checkOpened` and `announceLoaded`, that hold its old tail unchanged, with one swap of two statements inside the refused-plugin path: `discard()` and `m_failureIsPermanent = true`
            run in the other order, which neither reads; `Poll` gains an early return that only a plugin loaded in place reaches).
            (8) Tooling, not a game's concern (a game's subproject build adds none of it; a game that copies the engine's `tools/check.sh` gets the steps and needs `SupersonicHeadless`,
            `sim_trace_headless` and `headless_probe_host` built for them): `tools/check.sh headless` and `tools/check.sh corpus` (both in `all`, neither in the default set), `tools/verify-replay.sh --headless`,
            `tools/verify-headless-link.sh`, `tools/verify-headless-two-process.sh`, `tools/verify-headless-exit-table.sh` (31 rows with `--engine`, 23 without), `tools/verify-startup-paths.sh`,
            `tools/verify-sim-corpus.sh modes` and `selftest-modes`, `tools/verify-replay.ps1 -Headless` (written, NOT run), `tools/verify-failed-start.sh --forward-host`, the subproject leg of
            `tools/check.sh options` (`tests/subproject/`), and the two test hosts that are not suites, `tests/sim_trace_headless.cpp` and `tests/headless_probe_host.cpp`. The handoff is
            `docs/planning/2026-11-29-hu17-local-handoff.md`.
Affects:    Penumbra (clone d4725ea, pin 1a05128) and Magic Portals (clone a010145, pin 1fc77be): not used. Searched `game/`, `tests/`, `tools/`, CMake and the workflows of both, outside `engine/`, for
            `RunHeadless`, `SimulationHost`, `SupersonicHeadless`, `UsageErrorExit`, `AppRefusal`, `ReplayExhausted`, `LoadInPlace`, `RecordingTickCount`, `SUPERSONIC_BUILD_HEADLESS`, `HeadlessRefusal`,
            `HeadlessVerdict`, `HeadlessFacts`, `HeadlessResult`, `HeadlessAttach`, `HeadlessStreams`, `FormatHeadlessLine`, `HeadlessCutShortNote`, `headless_main` and `HeadlessRun`: no file in either; and for
            the tooling, `c6-exit-table`, `verify-headless`, `verify-startup-paths`, `PIN_MAINSCENE`, `subproject_probe`, `SUPERSONIC_CORPUS`, `selftest-modes` and `verify-sim-corpus`: no file in either
            (Penumbra's `docs/spec/40-engine-capabilities.md:512` names the engine's `tools/verify-replay.ps1` as a pattern, in prose; neither game runs the engine's `tools/check.sh`). `--headless` appears in
            neither game's own sources as an engine flag (the word `headless` is a parameter and a local in Penumbra, `game/main.cpp:697` and `game/eth/StartupErrors.hpp`, and appears in Magic Portals only in
            comments). Neither pin contains the pacer or the driver (they predate `TickPacer.hpp`), so nothing changes for either until a pin bump. Penumbra builds `SupersonicApp(options, &manifest)`
            (`game/main.cpp:968`) from options it parsed (`:675-677`) and catches `std::exception` (`:977`) and `...` (`:993`): after a bump `--headless` on its command line parses (when the rest allows) and then
            exits 1 with the refusal sentence, where it was "unrecognised option" before; it derives its own `headless` boolean from `maxFrames`, `screenshotPath` and `fixedDelta` (`:697`), which `--headless`
            satisfies by implying a fixed step; it refuses to start without a Vulkan loader (`:945-951`), which a Penumbra headless host would have to skip; it prints `LaunchOptions::Usage()` (`:685`), whose
            text gains the flag (no clone test compares it, by grep). Magic Portals: the same construction and catch (`game/main.cpp:1323`, `:1414-1418`); its flag table of unattended runs
            (`game/RunKind.hpp:39-42`, held row by row by `tests/test_mp_robust.cpp:410-432`) does not list `headless`, which is harmless because `--headless` requires `--frames` or `--replay`, both in it, and a
            game that wants a row adds one; it prints `Usage()` too (`:822`); `Route::ReplayLayer` could run headless, `LevelVisitLayer` needs the GPU texture registry and could not. Wolf Brigade and HUSK:
            no entry.
To do:      Nothing. Optional, at a later pin: a game's `main` routes `--headless` to `RunHeadless(options, &manifest, attach)` (it must `find<>` the renderer's context pointers a headless host leaves absent, and
            skip its own Vulkan-loader check); a suite or a script that wants a window-less verdict runs `SupersonicHeadless --scene <s> --frames <n> --record <f>` and then `--replay <f>`. The names to catch: a
            test that compared `LaunchOptions::Usage()` byte for byte, a `SupersonicApp` caller that passes options with `headless` set (it throws), a build that globbed `src/*.cpp` into a target of its own
            (the second `main`), and a script that read `ctest`'s "none Skipped" on a box that runs the suites as root (`test_hotreload` ends Skipped there, by design).
Fallout:    None expected for either game. No hash, replay file, picture, `[Sim]` count, route or checkpoint moves, and the corpus of 29 runs against the unmodified app's traces is identical at every commit of
            C6, C7 and C8 (C7 and C8 change no file of `src/`). If a game's suite moves at its next pin bump, that is a finding with the old and the new value, never a re-pin. The engine's own suites moved
            as the numbers say: `test_launchoptions` 6527 checks, `test_replay` 1469, `test_hotreload` 116 (Skipped as root), `test_simdriver` 1788 (1774 with no plugin beside the test
            binary, where it ends Skipped); floors are the counts (6527, 116, 1469, and for `test_simdriver` 1774 whole, 813 driver-only and 226 source-text, the last two exact).
Migrator:   none
Switch:     none needed: omit the flag and the program is as it was.
Verified:   Cloud (GCC 13.3 and Clang 18.1.3 `-Werror`, Release, `SUPERSONIC_WERROR=ON`, lavapipe under Xvfb, no display for any headless run, JOBS=4), at the C8 tip. FAILING FIRST: C6's pure pieces
            against stubs of the final signatures (`test_launchoptions` 6505 checks, 82 failures; `test_replay` 1469, 4; `test_simdriver` 1539, 7), then the host against stubs (`test_hotreload` 88, 14;
            `test_simdriver` 1708, 109), each failing on assertions and none on a missing symbol; the cases of the fix passes were written against stubs too, except the ones the mutants and the sweeps
            showed missing, which are not failing-first (the card's "As built" says which); C7's gates did not exist (`tools/check.sh headless` and `corpus` printed `unknown step`), and each gate has controls
            that must fail and mutants (14 of C7's own and ten of earlier stages re-run, 310 patches in all in `docs/planning/2026-11-29-hu17-mutants/`): every one a gate was built for is caught, and the one
            that is not is said (C6's H-a, the window-focus flag: no corpus world locks the pointer, and `test_simdriver` holds it). AT THE TIP: `ctest` over the whole tree with
            `SUPERSONIC_REQUIRE_DEVICE=1` under `xvfb-run -a`, 79 entries, **78 Passed and `test_hotreload` Skipped (the box is root; as uid 65534 the same 116 checks end 0)**; `test_simdriver` 1788,
            `test_launchoptions` 6527, `test_replay` 1469, `test_debugdraw` 343, 0 failures; the pinned MainScene checkpoints are what a headless run records, in process and through the real
            `SupersonicHeadless`; `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` (the eleven pins, both corrupted-checkpoint controls, the stall, hold and seed probes), `headless` (no display: 15 headless
            pins with both controls, two processes beside one plugin with nothing written there, the exit table's 31 rows, the link check and its four controls), `corpus` (24 lines compared and every column
            equal, `vp` and `asp` included; 5 anchors refused as designed; 12 recordings replayed across the modes both ways with a corrupted checkpoint caught at its tick), `options` (the subproject leg and its
            control), `frames` (the startup paths and the failed-start forwarding leg: `--headless` handed to a `SupersonicApp` exits 1 with the refusal sentence, no hang), `speed`, `fixtures` and
            `validation` all exit 0; the corpus against the unmodified app's traces: this build's host twice byte-identical and every file of every line identical (29 lines, 128 files), and a base made from
            git's old tree (`83acb1e`) on the same box agrees with the kept one. The same sources built with `-ftrivial-auto-var-init=pattern` and with `=zero` give `test_simdriver` 1788 checks and the corpus lines K1, K9, K11a to d and K12 identical to the unmodified app's traces. By hand: every refusal of the fourteen above, `--window` accepted, the step printed as asked, and a MainScene recorded
            headless and replayed windowed and the reverse reproduce with four equal `checkpoint` lines. The three cadence findings are pinned. NOT RUN (the handoff has the commands): MSVC (Debug and
            Release; the Windows check of a refused plugin's mapping is written and not run), a second CPU, the editor session by a person, both games' suites (neither pin contains the driver), Android and
            iOS (the non-GLFW branch passes `-Wall -Wextra -Wpedantic -fsyntax-only` under g++ and clang++ with the `#if` forced, `c6-nonglfw-probe.sh`), macOS with AppleClang and libc++ (the POSIX-only
            `dlopen` and `RTLD_NOLOAD` code and the `UNIX AND NOT APPLE` link flag), the plugin-less leg of CI's arm64 job (it will list `test_simdriver` Skipped), the free-running branch of the windowed
            `Run`, `pwsh` (`verify-replay.ps1 -Headless` is written), bash 3.2, and ASan (the orchestrator's one run over the final tree).

### HU17, C1 to C5: the recording session, the frame delta, the tick, the frame's other phases and the constructor's startup move out of `SupersonicApp` into `RecordingSession`, `ComputeFrameDelta`, `SimulationDriver` (`Simulate`, `PreSimulate`, `Interpolate`, `UpdateLayers`, `ResolveWorldTransforms`, `ApplyPendingSceneLoad`, `CloseFrameInput`, `RunFrame`, `PublishContext`), `ScriptPluginPath` and `LoadStartupWorld`; `kFixedPhysicsStep`, `kDefaultGameTick` and `kMaxFrameDelta` become `Supersonic::` constants    C1 bf3d0ec, C2 61b1f78, C3 994f548, C4 dc23bd5 and 73147ab, C5 4940473, their mutants' commits (5cc4e20, a73ec10, 871ac49, c6f6217, 11ba8ea) and their fix passes (451036b to 6a2972c, 36b3fcf to 4dc13f5, d1c15ce to db2a424, b8c57d8 to cc5c34b, ff84854 to 8152269); C8 (the step names, the finish): 62e0314 and the commits after it    29 and 30 November 2026
Level:      Compile (additive: the new headers `core/RecordingSession.hpp`, `core/FrameTiming.hpp`, `core/SimulationDriver.hpp`, `core/ScriptPluginPath.hpp` and `core/StartupWorld.hpp`, and three constants
            that move into namespace `Supersonic`; `SupersonicApp`'s PRIVATE members change, so a program that includes `core/SupersonicApp.hpp` recompiles). Nothing a game draws, ticks, hashes, records or
            prints moves: every function was MOVED verbatim, with its comments, and held against the OLD binary's traces. The three cadence findings the characterisation made (H1, H3, H7) are pinned and
            NOT repaired.
Changed:    In the order a game meets it.
            (1) Names that moved into `Supersonic::`. `kFixedPhysicsStep` and `kDefaultGameTick` were file-local to `SupersonicApp.cpp`; they are `inline constexpr float` in `core/SimulationClock.hpp`. `kMaxFrameDelta`
            (0.10 s) was file-local too; it is in `core/FrameTiming.hpp` beside `FrameDelta` and `ComputeFrameDelta`. **A game that defines any of those names in namespace `Supersonic` and includes the header
            collides.** `core/ViewportInfo.hpp` now includes `core/Components.hpp` and `core/EcsUtils.hpp` (for `PublishVirtualViewport`'s camera): a game that includes it gets both, and
            `FindPrimaryCamera`, `FindAmbientLight` and `FirstEntityOf` (already engine names) in `Supersonic`.
            (2) New headers and their surface (all in `SupersonicCore`; none has a window, device, audio or editor dependency). `RecordingSession` (`core/RecordingSession.hpp`): `SetUp(registry,
            {replayPath, recordPath}, startupScene)` (false only for a replay file that did not load, logged as before), `Step(registry, tick)` (false when a replay has run out of ticks), `Finish(registry,
            recordPath, std::ostream&)` (false when a recording did not save), `Recording()`, `Replaying()`, `ReplayTickCount()`, `Diverged()`, `Stalled()`, `DivergedAtTick()`, `ExpectedHash()`,
            `ActualHash()` and `NoteStalled(tick)`; `SupersonicApp` owns one by value, passes `std::cout`, and its public `ReplayDiverged()` and `ReplayStalled()` forward to it, unchanged; the stdout lines
            `Replay reproduced N of M recorded tick(s) across K checkpoint(s).`, `Replay diverged at tick T: expected E, got A` and `Replay stalled at tick T of M recorded: ...` are the same bytes.
            `FrameDelta ComputeFrameDelta(double currentTime, double lastTime, float fixedDelta)` (`core/FrameTiming.hpp`, header-only, pure: no clock is read inside it) returns `{rawDelta, deltaTime,
            clampedAway}`: the elapsed seconds cast to float, clamped to `kMaxFrameDelta` unless a fixed step is in force, and the seconds the clamp threw away; a pump of a game's own that repeats the clamp can
            call it. `SimulationDriver` (`core/SimulationDriver.hpp`): `SimulationDriver(const Parts&, SceneLoadedHook = {})` BORROWS the registry, the layer stack, the pacer, the contact tracker, the scene
            manager and the recording session (none changes owner or destruction order; the driver is declared LAST in `SupersonicApp`, so it is destroyed first); `Simulate(const FrameInput&)` is the tick
            (`FrameInput` is `{deltaTime, clampedAway, stepping, nobodyWatching}`, every field defaulted); the other phases are `PreSimulate(bool discard)`, `Interpolate()`, `UpdateLayers(float)`,
            `ResolveWorldTransforms()` (one pass; `Run` calls it twice), `ApplyPendingSceneLoad()` (with the host's hook, called once with the result: `SupersonicApp` hands it a lambda that reads the editor
            layer WHEN IT IS CALLED) and `CloseFrameInput(bool shouldSimulateNow)`; `RunFrame(float deltaTime)` is the same order written once more for a caller with no window, in virtual time (a delta
            that is NaN, infinite or negative is fed as 0 s and said once; it is not clamped to 0.10 s), with `SetVirtualView(int, int)` and `PublishVirtualViewport(registry, w, h)` (the two writes
            `EditorLayer` makes each frame: the primary camera's aspect and `ViewportInfo{(0,0)-(w,h), pointerOverGame: true}`); `PublishContext()` publishes `ContactTracker*` and `SceneManager*` into the
            registry's context; and the driver owns exactly what the moved text alone writes: `FrameContacts()` (the editor's per-frame count), `DebugContacts()` (the debug view's held list),
            `FramePaused()`, `ClearContactViews()`, `ClearDebugContacts()` and `ClearFramePaused()`. `ScriptPluginPath()` (`core/ScriptPluginPath.hpp`) is the plugin lookup: beside the running executable,
            then `build/Release/` and `build/Debug/` under the working directory (Release first: a Release build once loaded a stale Debug plugin), then the bare name. `LoadStartupWorld(registry,
            sceneManager, playMode, startupScene, hasSceneOrIsGame)` (`core/StartupWorld.hpp`) is the constructor's scene load: load the scene if one is named, log its message, announce `Falling back to the
            built-in scene.` for a failure, tell the scene manager which scene is open for a success (`AdoptLoaded`, so Save does not write the open scene over the default scene's file), then
            `PlayMode::Play` (which numbers whatever has no id and takes the snapshot Stop restores); it returns `{attempted, loaded, started}` and the app IGNORES it, as it always did.
            (3) What `SupersonicApp` lost: the eight recording members and the three functions (`m_recording`, `m_replay`, `m_replayDiverged`, `m_replayDivergedAtTick`, `m_replayStalled`,
            `m_replayStalledAtTick`, `m_replayExpectedHash`, `m_replayActualHash`; `setUpRecording`, `stepRecording`, `finishRecording`), the four contact members (`m_stepContacts`, `m_contacts`,
            `m_frameContacts`, `m_debugContacts`), `applyPendingSceneLoad` and the anonymous namespace's `scriptPluginPath`: all private, replaced by two members, the session and the driver. A game that
            includes `core/SupersonicApp.hpp` recompiles; none of the clones reads a private member that went.
            (4) The tick and where to cite it. The tick is twenty named steps in a fixed order, `contacts-clear` to `load-break`, with both of its `break`s, in `SimulationDriver::Simulate`; **their NAMES are the
            hook points other work cites instead of a line of `SupersonicApp.cpp`** (ARCHITECTURE.md 8f has the table, each step's function and the statement that anchors it; `tools/check.sh docs` holds the table
            to the source). `SupersonicApp::Run` keeps the editor's two gates (`ShouldSimulate() || stepping`, not rewinding), audio, animation and particles, the time-travel record, the editor wiring and
            `BuildUI`, the edit-mode clears, `ImGui::Render` and Play, Stop, Step and `OnSceneLoaded`, and calls each phase where it stood, so a change that moves a phase moves it in `Run` AND in `RunFrame`.
            (5) Behaviour: none moves. A replay file written before these commits replays after them, and the file they write is the file the old code wrote (version 2, or 3 with a `seed` line when a game
            claimed one). The values that did not move: `kCanonical` 9336017844395371136, the GCC pin 912080616527429447, MainScene `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`,
            TimeStutter `6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`, RandomWalk `f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`, SignalDemo `6cc46ebd12855acd
            5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`, `physics_bench` `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa`, and the F13 picture baseline. Pins ADDED, with their values recorded
            from the OLD code: SignalDemo's four in `tools/check.sh replay`, and K9 to K12 (the parented and interpolated worlds). The order of the constructor's startup is a determinism property and is
            unchanged: `EntityIds::Attach` comes BEFORE the scene load (for a scene file with no ids, MainScene's version 2 and the `tests/smoke` scenes, it decides how the load numbers entities and how the
            hash seeds them; a file that carries ids, TimeStutter, RandomWalk and SignalDemo, puts the registry in use by itself, so those three pins do not see the order and are not what holds it), the
            plugin is loaded before the pointers are published, and the recording session is set up after the load.
            (6) Three behaviours that depend on the frame cadence, found by the characterisation and NOT repaired (ARCHITECTURE.md 8f): **H1**, a parented collider under a moving parent reads the world matrix
            the previous frame left (the same tick of `driver_parented.scene` hashes `767c2846df990bac` at one tick a frame and `dfc65f02ab21ca51` at 0.04 s); **H3**, the final checkpoint of an interpolated
            world hashes the DRAWN pose, which depends on alpha (`a2a03d74d31e2069` in the loop, `dc4a67859e950593` at the end, MainScene interpolated at 1/60); **H7**, a replay run past the end of an
            interpolated recording diverges at its final checkpoint. Also pinned: `ContactTracker`'s unordered Exit order, the replay's per-scene tick index (a scene load restarts the clock) and a replay that
            does not end the app's loop. Each is a Behaviour card's to fix, and moves the hashes of scenes that use them, none of which is pinned. Neither game is known to reach any of them.
            (7) The engine's own suites and tooling (a game that builds the engine as a subproject adds none of it): `test_replay` gained the session's cases without a window (1469 checks now),
            `test_simdriver` is new in C0 (suite 77: a frozen transcription of the old frame, `LegacyFrame`, that reproduces what the real app recorded, at least 62 worlds compared with the driver (the suite's own floor)) and grows with
            every stage (1788 checks), `test_debugdraw`'s source-text case reads `src/core/SimulationDriver.cpp` (343 checks), and `tools/verify-sim-corpus.sh` with `tests/trace/` (a frozen trace host and
            the corpus K1 to K22) is the oracle against the OLD binary.
Affects:    Penumbra (clone d4725ea, pin 1a05128) and Magic Portals (clone a010145, pin 1fc77be): not used, and neither pin contains the pacer or the driver, so nothing changes for either until a pin bump.
            Searched `game/`, `tests/`, `tools/` and `CMakeLists.txt` of both, and for the later names the whole of both clones (`.git` excluded), as whole words, for `RecordingSession`, `setUpRecording`,
            `stepRecording`, `finishRecording`, `kFixedPhysicsStep`, `kDefaultGameTick`, `ReplayDiverged`, `ReplayStalled`, `kMaxFrameDelta`, `FrameDelta`, `ComputeFrameDelta`, `FrameTiming`, `frameDelta`,
            `SimulationDriver`, `FrameInput`, `FrameContacts`, `DebugContacts`, `FramePaused`, `ClearContactViews`, `ClearDebugContacts`, `ClearFramePaused`, `m_frameContacts`, `m_debugContacts`,
            `m_stepContacts`, `PreSimulate`, `Interpolate`, `UpdateLayers`, `ResolveWorldTransforms`, `ApplyPendingSceneLoad`, `CloseFrameInput`, `SceneLoadedHook`, `applyPendingSceneLoad`, `OnSceneLoaded`,
            `RunFrame`, `SetVirtualView`, `PublishVirtualViewport`, `VirtualViewport`, `ScriptPluginPath`, `scriptPluginPath`, `LoadStartupWorld`, `StartupWorld`, `StartupWorldResult`, `PublishContext` and
            `hasSceneOrIsGame`: no hit in any code, build file or test of either, with these exceptions, none of which collides: Magic Portals' `m_driver` is a private member of its own `Route` class
            (`game/Route.hpp:202`, `game/Route.cpp:589-606`), `Interpolate` is a free function of one file (`game/sim/Cutscene.cpp:41`), and Penumbra's `docs/spec/40-engine-capabilities.md:133`, `:606` and
            `docs/spec/90-synthesis.md:5` mention `kMaxFrameDelta` and a parameter named `frameDelta` in prose (`:133` quotes a line number that is stale after a bump). Both include `core/SimulationClock.hpp`
            (Penumbra `game/PenumbraLayer.cpp`; Magic Portals `game/MagicPortalsLayer.cpp` and `tests/test_mp_layer.cpp`), which now carries two constants neither defines, and both construct `SupersonicApp`
            from `game/main.cpp` (Penumbra `:968`, Magic Portals `:1323`) and so recompile against the changed private members and run the moved code. `core/ViewportInfo.hpp` is included by Penumbra's
            `game/render/CameraRig.cpp` and by Magic Portals' `game/MagicPortalsLayer.cpp` and ten of its test files (`test_mp_contact_order`, `test_mp_desktop`, `test_mp_langlayer`, `test_mp_layer`,
            `test_mp_picker`, `test_mp_pictures`, `test_mp_restart`, `test_mp_routes`, `test_mp_splashflow`, `test_mp_startflow`); nine of those twelve units already include `core/Components.hpp`, and the
            three that do not (`game/MagicPortalsLayer.cpp`, `tests/test_mp_langlayer.cpp`, `tests/test_mp_picker.cpp`) are where a name collision could newly appear: none of the 103 type, enum, alias and
            constant names of the two headers is declared at namespace scope in either game (`Particle`, `Align` and `Kind` exist in other namespaces or function scopes). Magic Portals' `PlayDisplayed`
            pump copy (`tests/test_mp_routes.cpp:657-704`) is NOT changed by this entry and keeps running against its own pin; `ComputeFrameDelta` and `TickPacer` could retire the clamp and accumulator
            arithmetic it copies, without the driver. Wolf Brigade and HUSK: no entry.
To do:      Nothing. Optional: a program that wants a replay's verdict without a window can construct a `RecordingSession`, and a pump of a game's own that repeats the 0.10 s clamp can call
            `ComputeFrameDelta` (neither game's pin has the header, so that waits for a pin bump). A change that must say where in the tick it acts names the step (`input-phase`, `tracker`, ...), not a line
            of `SupersonicApp.cpp`.
Fallout:    None: no hash, replay file, picture, `[Sim]` count or route moves. The frame delta of a free-running game is the same bits (held against the old statements over 10,000 generated frames, and the
            call's spelling read from the source); a free-running window is a person's check (the handoff's step 18). The engine's own suites, as they are at the tip: `test_simdriver` 1788 checks (floors
            1774 whole, 813 driver-only and 226 source-text, the last two exact), `test_replay` 1469, `test_debugdraw` 343; the suite count is 77 (C0 added `test_simdriver`, 76 to 77, in the README badge
            and prose, `AGENTS.md`, `CONTRIBUTING.md` and a Testing-table row). If a game's suite moves at its next pin bump, that is a finding with the old and the new value, never a re-pin.
Migrator:   none
Switch:     none needed (the moved text is the old text).
Verified:   Cloud (GCC 13.3 and Clang 18.1.3 `-Werror`, Release, `SUPERSONIC_WERROR=ON`, lavapipe under Xvfb, JOBS=4). FAILING FIRST, each stage before its move: C1 the eight new `test_replay` cases did not
            compile (74 errors, the first `'RecordingSession' has not been declared`) and the retargeted `test_simdriver` source-text cases failed 6 checks; C2 `test_simdriver` against a stub of the final
            signatures: 163 checks, 26 failures; C3 555 checks, 251 failures; C4 the six phases 801 checks, 200 failures and `RunFrame` 1225 checks, 188 failures; C5 581 checks, 157 failures (every one on an
            assertion, none on a missing symbol; the cases the mutants and the sweeps asked for later are not failing-first, and the card says which). THE PROOF: the characterisation corpus, kept from the
            unmodified app before any `src/` line moved (29 runs, 128 files), compared at every commit of C1 to C8: every file of every line identical, this build's host twice byte-identical, from the GCC
            host and from the Clang 18.1.3 host; a base made from git's old tree (`83acb1e`, whose `src/` is the S9 tip's) on the same box agrees with the kept one. MUTANTS: 310 patches in
            `docs/planning/2026-11-29-hu17-mutants/` (19, 18, 59, 58 and 29 for C1 to C5), each shown against the gate meant to catch it, and the statement-deletion sweeps of the new functions; the ones that
            only a source-text case catches are said (the wiring of `Run`'s phases and operands, which no packaged-game run can vary), and the card's "As built" lists them. AT THE TIP (the C8 commit):
            `ctest` 79 entries, 78 Passed and `test_hotreload` Skipped (the box is root), the build of every target with no warning, `tools/check.sh docs` (which now also holds the tick's step table), `options`,
            `frames`, `speed` (the `[Counts]` and `[Sim]` of four scenes equal `tools/speed/counts.json` exactly: no transform pass added or dropped), `fixtures` (11 of 11 pictures; `fixtures.py diff` of the
            unmodified app's engine against this build: 0 differing pixels), `validation` (the layers proven loaded; contact lines on 119 of 120 frames on the 30 Hz scene, the held list through a real window)
            and `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` (the eleven pinned replays with both corrupted-checkpoint controls, then the stall, hold and seed probes) exit 0. A one-off probe through the
            real app, free-running and stopped for half a second (`c2-freerun-probe.sh`), shows the clamp's excess in the trace of the unmodified app and of this build alike (0.47 s in the frame). NOT RUN (the
            handoff has the commands): MSVC (Debug and Release), a second CPU, the editor session by a person (no gate drives the editor; the scene-loaded hook is where a mistake would hide), both games'
            suites, the free-running branch of `Run` in a window by a person and what it computes (`rawDelta` is held by `LegacyFrameDelta` bit for bit and by a source-text case, and by no person's eyes),
            Android and iOS (the new translation units), macOS, `speed`'s milliseconds (this box has no machine id) and ASan (the orchestrator's one run over the final tree).

### HU17, C0: the replay check gains `--packaged`, `--step`, `--window`, `--env` and a mid-run control, a step with no display says NOT CHECKED (and fails under `SUPERSONIC_REQUIRE_DISPLAY=1`), and the simulation corpus (`tools/verify-sim-corpus.sh`) is added    HU17: 1bef2f0, 428855b, 1f98bf5, and the fix pass of its review 8ba7c66, 422e930, 10ad102    29 November 2026
Level:      Build (additive and tooling only: scripts, a suite and a test host under `tests/`, which a game that builds the engine as a subproject does not add; no `src/` line, no header, no target a game links, no hash, replay or picture moves). The first stage of HU17, which moves the tick loop out of `SupersonicApp::Run` in later commits; this stage characterises the OLD loop first, and each later stage's entry carries what a game can see of it.
Changed:    (1) `tools/verify-replay.sh` takes `--packaged` (the engine copied beside a `game.manifest`, as `tools/fixtures.py` runs it), `--step <s>`, `--window <W>x<H>`, a repeatable `--env VAR=VALUE`, and runs a second negative control after its third step: the checkpoint at tick 60 and every checkpoint after it but the last are rewritten and the replay must fail AT 60 and name no later tick, which is the only script run of the replay's in-loop compare and of the guard that keeps only the first divergence (the last-checkpoint control is compared only by `finishRecording`; a rewritten recorded hash does not change the world, so the later checkpoints are rewritten too or a lost guard would show nothing). `tools/verify-replay.ps1` has the control, written and not run. A recording with no checkpoint at tick 60 before its last one prints NOT CHECKED, and its last line says so; it does not fail; a recording with one mid-run checkpoint says the guard is NOT CHECKED. (2) `tools/check.sh`: a step that needs a window and has no `DISPLAY` and no `xvfb-run` (`replay`, `frames`, `device`, `fixtures`, `speed`) now prints `NOT CHECKED - no DISPLAY and no xvfb-run: the <step> step did not run` where it printed "skipping", and FAILS when `SUPERSONIC_REQUIRE_DISPLAY=1` (the same idea as `SUPERSONIC_REQUIRE_DEVICE`); `check.sh replay` pins SignalDemo's four checkpoints and seven worlds of the corpus (the parented K9 and K10, the interpolated K11a to K11d, and K12) recorded from the unmodified app (adding a pin, not moving one). (3) New: `tools/verify-sim-corpus.sh` and `tests/trace/` (a frozen trace host `tests/sim_trace_host.cpp`, 29 corpus runs, K1 to K22, and traces of the unmodified app kept outside git; the tool stores its text with the checkout written `@ROOT@` and the git-ignored pipeline cache's state lines left out, refuses a comparison of nothing, a base with no `MANIFEST` and an `--out` that holds anything but a set, and `--files trace,recording.replay,exit` is its form for another machine), the suite `test_simdriver` (77 suites now: a frozen transcription of the old frame that reproduces what the real app recorded and runs its replay, scene-load and stall halves against the app's values), and `tests/smoke/driver_parented.scene` and `driver_hull.scene`. (4) `.gitattributes` holds `tests/sim_trace_host.cpp` and `tests/trace/**` at `eol=lf`: a game's checkout never has them (a subproject build does not add `tests/`).
Affects:    Penumbra (clone d4725ea, pin 1a05128) and Magic Portals (clone a010145, pin 1fc77be): neither builds `tests/` of the engine, and neither calls the new names (searched `game/`, `tests/`, `tools/` and `CMakeLists.txt` of both for `SUPERSONIC_REQUIRE_DISPLAY`, `--packaged`, `sim_trace_host`, `verify-sim-corpus`, `test_simdriver`, `NOT CHECKED - no DISPLAY`: 0 files each). Both mention the engine's `tools/verify-replay.ps1` as the pattern or as a check a round ran (Penumbra `docs/spec/40-engine-capabilities.md:512`; Magic Portals `docs/parity-backlog.md:5383`, `DEVLOG.md:4434` and `:4446`): a game that runs it from its engine checkout at its next pin bump runs one engine launch more.
To do:      Nothing. A script that greps `tools/check.sh`'s output for "skipping" reads NOT CHECKED now (none of the two games' files was found to).
Fallout:    None: nothing a game builds, draws, ticks, hashes or records moves. The engine's own suites: one added (`test_simdriver`, 126 checks), the count 76 to 77 in the README badge and prose, AGENTS.md and CONTRIBUTING.md, and a Testing-table row.
Migrator:   none
Switch:     none needed: every flag is additive and absent means what it meant. `SUPERSONIC_REQUIRE_DISPLAY` is read only where it is set.
Verified:   Cloud (GCC 13.3 and Clang 18.1.3 for the new targets, Release, WERROR, lavapipe under Xvfb): `ctest` 79 of 79; `tools/check.sh docs`; `tools/check.sh replay` (every one of the eleven pinned replays reproduces, with the corrupted last checkpoint caught at its tick and the tick-60 one at 60; the stall, hold and seed probes); `tools/check.sh asan` (77 of 79: `test_device` and `test_gpupass` on the 112 bytes of LeakSanitizer that lavapipe leaves, the known issue of this box); `verify-sim-corpus.sh record` (twice identical), `compare` and `selftest`; MainScene, TimeStutter, RandomWalk and SignalDemo run as a packaged game record exactly their editor-mode checkpoints; five negative controls run on the old app and one on the new tick-60 step (the card's "As built (running)", `docs/planning/2026-11-27-plan/cards/HU17.md`). Fix pass of the review of C0 (8ba7c66, 422e930, 10ad102): `ctest` 79 of 79 again (`test_simdriver` 126 checks, also under Clang 18.1.3), `tools/check.sh docs`, `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` (the eleven pinned replays with the strengthened mid-run control), the corpus re-recorded from the old-tree host (29 lines, the first 28 identical to the first record) and compared from the tip's GCC host and its Clang host (every file of every line identical, 29 lines, 128 files) and from a fresh checkout with no pipeline cache at another path; the new selftest controls each failed on the old tool first, and mutants (the first-divergence guard dropped, the load-break deleted) fail the new script and the corpus. Not run: MSVC, a second CPU, `pwsh`, a Windows checkout, the editor, both games' suites (nothing in `src/` moved).

### S9 review pass: `--present a,b` beside a capture on every frame is refused, the limit's start rules are one tested function, and the limiter's own time stays off what DynamicResolution is fed    S9: 21da7a8    29 November 2026
Level:      Compile (additive: `GameRuntime::ResolveStartLimit` with `GameRuntime::StartLimit`, `GameRuntime::GameLimitIsHonoured`, `LaunchOptions::CanSwitchPresentAt` and `LaunchOptions::PresentSwitchFrame`), Behaviour (a flag
            combination that used to run and test nothing is refused; a frame limiter's accounting of its own time; nothing a game draws, ticks, hashes or records moves).
Changed:    Three fixes found by reviewing the S9 commits above. (1) `--present a,b` makes its one switch at the first frame at or after a third of the run that owes no capture. With `--screenshot-every 1` and a capture
            path every frame owes one, so no switch was ever made, and the run exited 0 with a warning: the case the floor of 6 frames already refuses ("a clean exit having tested nothing"). It is now refused at
            parse time, naming both flags. The rule the app switches by is `LaunchOptions::CanSwitchPresentAt(frame)` and the frame it finds is `PresentSwitchFrame()` (0 when there is none): one definition the parser and
            the app share, held against a full scan for every run length from 6 to 120 and every cadence from none to 12, with a bounded search so that a hostile `--frames` cannot make the parse slow. (2) The
            limiter's start rules lived inline in the `SupersonicApp` constructor, which no suite can construct, and nothing held the one that protects every capture sweep and replay (a game's own limit is ignored under
            `--fixed-step`). They are `GameRuntime::ResolveStartLimit(manifest, options)` (the command line's `--max-fps` starts the run, 0 included; else the manifest's value; a value outside 15..1000 is no limit and a
            warning; a game's limit under `--fixed-step` is no limit and one line) and `GameRuntime::GameLimitIsHonoured(options)` (a request a game makes while the run is live wins over both starts, except under `--fixed-step`),
            called by the app and held by `test_gameruntime`. Behaviour is what it was. (3) `FrameLimiter::SetLimit` forgot what the last iteration slept (`FramePacer::Reset` zeroes it), so on the one frame a settings row
            changed the cap, `DynamicResolution` was fed the whole delta, sleep included, as if it were work; it now keeps it. And the first limited frame's calibration (eight 1 ms sleeps: about 10 ms measured here,
            up to about 125 ms on the stock Windows tick, once) was in the next delta and not counted as the limiter's time, so one frame in the controller's window could read as a hitch; it is counted now. The simulation
            is not changed by either: it still gets the full real time, clamped at 0.10 s.
Affects:    Penumbra (clone d4725ea, engine pin 1a05128) and Magic Portals (clone a010145, pin 1fc77be). Neither uses what is new or changed: searched `game/`, `tests/`, `tools/` and `CMakeLists.txt` of both for `ResolveStartLimit`,
            `GameLimitIsHonoured`, `CanSwitchPresentAt`, `PresentSwitchFrame`, `StartLimit`, `FrameLimiter`, `WorkSeconds`, `frameRateLimit`, `presentSwitch` and `--present`: 0 files each. `--screenshot-every` appears in
            Penumbra's `game/main.cpp` and `tests/test_pn_render_pause.cpp` and in Magic Portals' `tests/test_mp_applelayout.cpp`, `test_mp_robust.cpp`, `test_mp_platform.cpp`, `game/sim/AppleLayout.hpp` and
            `game/data/edge_cover.json`, none beside a two-word `--present`, so the new refusal reaches neither; neither sets a frame limit, so (3) reaches neither. A game that sets one and runs
            DynamicResolution (a phone build) now sees the controller fed its own work on the frame it changes the cap.
To do:      Nothing. A script that passed `--present a,b` with `--screenshot-every 1` was testing nothing and now says so: use `--screenshot-every 2` or more, or one mode.
Fallout:    None for any suite: no hash, replay, picture or tick moves (the limiter sits at the end of the iteration and nothing it computes enters the state hash). Engine suites that moved: `test_gameruntime` (the start rules,
            the limiter across a change of limit and through its calibration, a real negative control for the present-request loop, and the real-clock case timed from after the calibration) and `test_launchoptions` (the
            switch frame against the full scan, the refusal).
Migrator:   none
Switch:     none needed: a flag that asked for nothing, or for a switch with a frame to make it in, behaves as it did.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb): each new case failed or did not compile before (`ResolveStartLimit` and `PresentSwitchFrame` did not exist; the limiter cases failed 4 checks: three
            limits after a change and the calibration's 0.124 s fed on as work), and a mutant that shrinks the bounded search is caught by the full-scan comparison. `tools/check.sh validation` has a new probe, a packaged
            WINDOWED game started with `--cursor-mode hidden` and `confined` that must log the request, take hold and never be changed behind the engine's back (it can fail: with the one `ApplyCursorShapeOwnership` call
            removed it reports 58 changes in 60 frames, with the `Input::SetCursorMode` line removed the mode never takes hold, and with the whole `--cursor-mode` block disabled the request line is missing). Not run: MSVC,
            a laptop, both games' suites.
### `CursorMode::Confined`, the visible pointer fenced in the window; `SUPERSONIC_CURSOR_CONFINED` and script ABI 14.4; `--cursor-mode`    S9: 2b426de    28 November 2026
Level:      Compile (a new enumerator: a game that `switch`es over `CursorMode` without a default now has a missed case, an error under `-Werror=switch`; additive otherwise), Behaviour (none by default), Build (none).
            The script plugin ABI is 14.4: a minor, no struct and no slot changed.
Changed:    S9, the cursor half. `CursorMode` gains `Confined` after `Locked` (every existing value keeps its number): the pointer stays visible and cannot leave the window's client area (GLFW's
            `GLFW_CURSOR_CAPTURED`), with its real window coordinates, so `MousePosition` and the mouse's contact need no change and there is no virtual space. The engine's two vetoes apply to it as to the others (the
            host's hold, the window's focus), the request is kept under a veto and restored, and entering or leaving it costs one frame of zero delta like any change of the effective mode. `SetCursorVisible(false)` leaves
            it alone, as it leaves a lock alone. `--cursor-mode <normal|hidden|locked|confined>` is the cursor request a run STARTS with, an initial request and not a pin (the sample `MouseLookScript` re-asks
            Locked every frame and replaces it); the name is not `--cursor` because Penumbra's own developer flag is. For a script: `SUPERSONIC_CURSOR_CONFINED` is 3, `setCursorMode(opaque, 3)` asks for it and `cursorMode`
            answers 3 while it is really in force (and 0 while it is held back, with the request kept). That is a change in what an existing call may ANSWER, which the header's own rule files under a bump; the
            plan's table gave S9 no minor, so it took the next free one, 14.4, and every row below moved down by one (S1, S3, X1 and S2's physics and world appends are now 14.5, S5 and S6's world appends 14.6, the audio block
            14.7, the input and UI appends 14.8, the globals and save requests 14.9). A plugin built against 14.3 or earlier never asks for 3 and sees it only if something other than itself (a C++ layer, `--cursor-mode`) put
            the pointer there: the 14.4 header now says to treat any answer other than 0 as "not free" and nothing else (the 14.3 header said only that `cursorMode` reports what is actually in force, and gave no rule for a
            number a plugin never asked for; the sample plugin tests `!= SUPERSONIC_CURSOR_LOCKED`, which reads a 3 as "not locked"). The strict reading of the header's major rule (a changed answer is a major) would
            refuse every plugin; this is a deliberate reading, which the header's own rule now names as its one exception, and an open question for the owner in the card. A plugin built against 14.4 is refused by an engine of 14.3, naming both versions; one built against 14.3 loads in 14.4.
Affects:    Penumbra (clone d4725ea, engine pin 1a05128) and Magic Portals (clone a010145, pin 1fc77be). Neither switches over `CursorMode`, uses the plugin ABI, or reads the script header (searched `game/` and `tests/` of both for
            `CursorMode`, `SetCursorMode`, `RequestedCursorMode`, `EffectiveCursorMode`, `ScriptPluginApi`, `SUPERSONIC_CURSOR`, `SUPERSONIC_SCRIPT`: Penumbra's `game/PenumbraLayer.cpp:1385` calls `SetCursorVisible`, which does
            not name the enum; nothing else). Both forward flags to `LaunchOptions::Parse`, so `--cursor-mode` is accepted in both; Penumbra's own `--cursor x,y` (`game/main.cpp:481`) is matched by exact
            string and is not affected. The hot-reload sample plugin built from this tree is 14.4 and is refused by an older engine.
To do:      Nothing. A game that wants an edge-scroll pointer asks `Input::SetCursorMode(CursorMode::Confined)` (found through `WindowControl` or `Input`) while its scene is live, and reads the effective mode
            to know whether it has it. A game that switches over `CursorMode` adds the case. A plugin that wants it rebuilds against 14.4 and calls `setCursorMode(opaque, SUPERSONIC_CURSOR_CONFINED)`.
Fallout:    None for any suite: no hash, replay, picture or tick moves (the mode is a request read by the polling layer, and no cursor field is in a recording). Engine suites that moved: `test_input` (a Confined pointer is
            requested, vetoed and rebased like the others, and its contact), `test_gameruntime` (hiding it), `test_launchoptions` (the flag), `test_scripts` (the constant, the minor, a script asks for it and reads 3
            and 0), `test_scriptabi` (the table's new row and the gate for 14.3 and 14.4). `test_hotreload`'s own pin is computed from the header and moved with it.
Migrator:   none
Switch:     none needed: nothing asks for Confined unless a game, a script or the flag does.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb): `test_input` 215, `test_launchoptions` 349, `test_scripts` 96, `test_scriptabi` 494, `test_gameruntime` 4025, `test_hotreload` 50 and `test_camera` 56 checks pass;
            each new case did not compile before (`CursorMode::Confined`, `SUPERSONIC_CURSOR_CONFINED`, `cursorModeGiven` did not exist). A packaged game under Xvfb, whose window IS focused there, started with
            `--cursor-mode confined` logged `Cursor confined (asked for confined)` and, over 600 frames, found the mode changed behind its back 0 times; the same run without the previous commit's shape claim found it
            changed 598 times, for Hidden and for Confined alike, which is the ImGui finding measured at GLFW's stored value on X11. Not run: Windows, where GLFW's capture is a clip rectangle and is what a person sees
            (the f1 steps in `docs/planning/2026-11-28-s9-local-handoff.md`), Wayland, macOS, MSVC, a laptop, both games' suites, the plugin DLL on any platform.
### The engine owns the pointer's shape whenever its mode is not Normal: ImGui no longer writes the cursor mode over a Hidden pointer    S9: f657f27    28 November 2026
Level:      Behaviour (on desktop, a Hidden pointer starts to hide: see Affects; nothing else moves).
Changed:    S9 step 7, commit two of two. ImGui's GLFW backend, run from `NewImGuiFrame` every iteration, wrote `GLFW_CURSOR_NORMAL` over any cursor mode but `GLFW_CURSOR_DISABLED` (a locked pointer), which is why a
            game that asked for Hidden got a visible pointer and a Locked one worked: the engine applied the mode once, remembered it and never looked again. Seen on this box rather than only read: on the vendored backend
            and GLFW 3.4 under X11, a window written to Hidden holds Normal after one ImGui frame, and holds Hidden after five when `ImGuiConfigFlags_NoMouseCursorChange` is set (`test_gpupass`). The app now sets that flag
            on ImGui's IO exactly while `Input::CursorShapeIsEngineOwned()` (new: the effective cursor mode is not Normal) and clears it otherwise (`ApplyCursorShapeOwnership`, `core/CursorShape.hpp`, once an iteration after
            `ApplyCursorMode` and before `NewImGuiFrame`, reading the same effective mode), so in Normal the editor keeps ImGui's own text caret and resize arrows, and a request the host vetoes (the editor between plays, an
            unfocused window) is Normal and keeps them too. Returning to Normal hands the shape back (the backend invalidates its cached cursor on its early return). The diagnostic of the previous commit stays: on a run
            where nothing else writes the mode its count is 0.
Affects:    Penumbra (clone d4725ea, engine pin 1a05128): `game/PenumbraLayer.cpp:1385` calls `WindowControl::SetCursorVisible(!m_splash && (!snapshot.cursorHidden || paused || m_editor.IsOpen() || overBars))` every frame, which
            requests Hidden during the intro splash (unconditionally) and afterwards while its scripts hide the pointer (and not while paused, over the bars or with the editor open). If the finding holds on Windows as it does under X11, the desktop build's system pointer had been visible over the picture all along and now HIDES where
            its scripts ask, as its own port note (`docs/planning/2026-09-27-penumbra-port.md:714-723`) describes as intended; the note also says it was checked by hand, which disagrees, so the owner's two laptops decide
            (the f0 pair in `docs/planning/2026-11-28-s9-local-handoff.md`). Penumbra's `test_pn_render_*` suites do not draw a window. Magic Portals (clone a010145, pin 1fc77be) never asks for a cursor mode (searched
            `game/` and `tests/` of both for `CursorMode`, `SetCursorMode`, `SuppressCursorCapture`, `EffectiveCursorMode`, `NoMouseCursorChange`, `MouseDrawCursor`, `SetMouseCursor`, `ImGuiMouseCursor`: Penumbra's
            `SetCursorVisible` only) and is unaffected. Neither game sets `ImGuiConfigFlags_NoMouseCursorChange` itself, so the engine's use of it collides with nothing.
To do:      Penumbra: after the pin bump, look at the desktop pointer inside the window during the intro splash (where the request is unconditional, so it is the first place a player would see the change) and
            where its scripts hide it. Nothing else.
Fallout:    None for any suite: no hash, replay, picture or tick moves. Engine suites that moved: `test_input` (the pure rule), `test_gpupass` (the real backend, see above).
Migrator:   none
Switch:     There is none short of not asking for Hidden: the flag is set only while the mode is not Normal, and clearing it again would bring back a pointer ImGui resets every frame.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb): `test_input` 196 checks and `test_gpupass` 492 (with `SUPERSONIC_REQUIRE_DEVICE=1`) pass; both new cases did not compile before. A hidden window has no focus
            under Xvfb, so `test_gpupass` shows the shape at GLFW's stored value only; a WINDOWED packaged game under Xvfb is focused, and a run of one with this commit's claim and without it (598 against 0 changes behind the
            engine's back) is in the `2b426de` entry's Verified, where `--cursor-mode` first existed. Not run: Windows (the OS pointer, which is what a person sees), MSVC, a laptop, both games' suites.
### The engine asks the window what cursor mode it holds, and counts, says and corrects it when something else changed it: a diagnostic for the ImGui cursor finding    S9: 5fb8ad0    28 November 2026
Level:      Behaviour (a log line, and a pointer that something else changed is put back; by the source reading below this makes a Hidden pointer flicker on THIS commit and no other).
Changed:    S9 step 7, commit one of two. The engine applied the cursor mode once, remembered what it applied and never looked again (`InputPolling::ApplyCursorMode`: `glfwSetInputMode` is not free). By a reading of the
            vendored ImGui backend (not run), `ImGui_ImplGlfw_NewFrame` ends in `glfwSetInputMode(GLFW_CURSOR, GLFW_CURSOR_NORMAL)` every frame for any mode but `GLFW_CURSOR_DISABLED`, unless
            `ImGuiConfigFlags_NoMouseCursorChange` is set, and `NewImGuiFrame` runs after `ApplyCursorMode` in the same iteration: so a Hidden pointer was applied and undone in one frame (`Locked` survives only because
            of the DISABLED early return). `ApplyCursorMode` now reads what the window holds each iteration (GLFW's stored value: no call into the OS) and, when it is not what the engine last applied, counts the occurrence,
            logs one WARN (`The cursor mode was changed behind the engine's back: applied free, found hidden. ...`, once per run), and applies the mode again; `SupersonicApp::Run` logs the total as a WARN when the run
            ends and it is not zero. `InputPolling::CursorModeOverrides()` is the count. Applying again each time is what makes the count a measurement and not a guess; it is also why a Hidden pointer would flicker on
            this commit (hidden from `ApplyCursorMode` until `NewImGuiFrame` undoes it) and why the next commit, which stops ImGui writing the mode, is a separate one: the laptops compare the count with that claim removed (this commit's behaviour) and in force, on the same
            scene (`docs/planning/2026-11-28-s9-local-handoff.md`, which gives the one-line change, because the flag that asks for Hidden arrived a commit later).
Affects:    Penumbra (clone d4725ea, engine pin 1a05128): `game/PenumbraLayer.cpp:1385` calls `WindowControl::SetCursorVisible(!m_splash && (...))` every frame, which requests Hidden during the intro splash and then while its scripts hide the pointer (and not while
            paused, over the bars or with the editor open): the one place either game would see the line, and the count. Penumbra's own note says its hidden pointer was checked by hand
            (`docs/planning/2026-09-27-penumbra-port.md:714-723`), which disagrees with the source reading; this commit counts instead of deciding. Magic Portals (clone a010145, pin 1fc77be) never asks for a
            cursor mode (searched `game/` and `tests/` of both for `CursorMode`, `SetCursorMode`, `SuppressCursorCapture`, `EffectiveCursorMode`, `NoMouseCursorChange`, `MouseDrawCursor`: Penumbra's `SetCursorVisible`
            only) and is unaffected: nothing writes its cursor mode, so the count stays 0 and nothing is logged.
To do:      Nothing. A game whose log shows the line learns that something other than the engine writes its cursor mode (an ImGui backend it initialised itself, a platform layer): the next commit makes the engine own the
            shape whenever the mode is not Normal.
Fallout:    None for any suite: no hash, replay, picture or tick moves; a window nobody wrote behind the back of reports 0. Engine suites that moved: `test_gpupass` (one device case: the window written directly is found and put
            back, said once, counted every time).
Migrator:   none
Switch:     none (the count is free when it is 0; and the correction is what makes it a measurement).
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb): `test_gpupass` 485 checks pass with `SUPERSONIC_REQUIRE_DEVICE=1`; the new case did not compile before (`InputPolling::CursorModeOverrides` did not exist).
            A hidden window has no focus under Xvfb, so the engine's own request is Normal there and `test_gpupass` (which runs on one) never asks for Hidden through the app; and `--cursor-mode`, which can, did not exist
            until the `2b426de` commit, so this commit has no run of its own. The count it makes was measured later, on the head with the next commit's claim removed (which is this commit's behaviour): a windowed
            packaged game under Xvfb IS focused, and found the mode changed behind its back 598 times in 600 frames (the `2b426de` entry). Whether the same holds on the owner's machines is
            `docs/planning/2026-11-28-s9-local-handoff.md` (step F0). Not run: Windows, MSVC, a laptop.
### The present mode and the frame limit, part two (the wiring): `--present`, `--max-fps`, a request that rebuilds the swapchain once, and a limiter at the end of the frame    S9: bdff8af    28 November 2026
Level:      Behaviour (opt-in: a game or a flag that asks for nothing gets what it always got; a --frames run that had a limit prints one more line), Compile (none beyond part one).
Changed:    `SupersonicApp` now acts on part one. THE START: the swapchain is built with the command line's `--present` (else `GameManifest::presentPreference`, else Auto), so a game that starts Vsync pays no
            rebuild at its first frame; the limit starts as `--max-fps` (else `GameManifest::frameRateLimit`, else none; an out-of-range manifest value is no limit and a warning). THE RUN: every frame, after the
            window's own requests and before events are polled, the app takes the second latch and hands it on: a changed preference is a rebuild by the path a resize takes at the top of the next `DrawFrame` (the
            device waits idle, and the frame it happens in is NOT drawn), and a request equal to what is in force costs nothing, so a settings row may call `SetPresentPreference` every frame; the mode built, and
            every mode the surface offers, are read back through `WindowControl::PresentModeInForce()` and `PresentModesOffered()` and reported again whenever the swapchain is rebuilt, and DynamicResolution is told
            whether the display now paces the loop. `--present a,b` (needs `--frames` of 6 or more, and not `--screenshot-every 1`: see the review-pass entry above) makes ONE switch from a to b through that same call, at the first frame at or after a third of the run on
            which no capture is owed and that is not the half-way frame (where the deferred-destruction self-check runs), so a `--screenshot-every` run still writes every file it owes. THE LIMITER: after
            `DrawFrame`, at the END of the iteration and never inside a tick, a limited run sleeps with the platform's precise sleep to a calibrated guard before the frame's deadline and spins the rest, on the same
            clock the deadlines are on, so a frame can end a clock read late and never early; the time it slept is taken off the delta DynamicResolution is fed (`FrameLimiter::WorkSeconds`; with no limit that is the delta
            itself), so a player's 30 fps cap is not read as a GPU that cannot hold 58. The simulation is NOT changed: it still gets the full real elapsed time, clamped at 0.10 s as always, and runs the ticks it owes;
            a limit changes how many frames are drawn per second and so how many ticks the accumulator runs per frame, never what a tick computes, and nothing it computes enters the state hash, a replay or a
            picture. UNDER `--fixed-step` a limit a game asks for (the manifest's or `SetFrameRateLimit`) is ignored with one log line, so a capture or a replay does not slow to real time; only a command line's
            `--max-fps` limits there. Any request a game makes while the run is live wins over the command line's start and the manifest's: a settings row has to work, and `--max-fps` is a start and not a pin. The one new line of output: a --frames run that had a limit prints
            `Frame limit 60 Hz: 601 frames in 10.096 s from the first frame to the last, mean 16.826 ms, calibration 0.32 ms, spinning no` (N frames in at least (N-1)/L seconds: the first frame waits for nothing); the
            calibration, which the first limited frame runs (eight 1 ms sleeps, 10 to 130 ms once), is logged, and a machine whose sleeps are too coarse for the interval is held by a spin and says so once.
Affects:    Penumbra (clone d4725ea) and Magic Portals (clone a010145). Neither sets `presentPreference`, `frameRateLimit`, `--present` or `--max-fps` (part one's searches), so both run Auto with no limit and
            nothing in either changes: the loop reads no clock and sleeps never while no limit is set. Penumbra's `game/PenumbraLayer.cpp` calls `WindowControl` setters every frame in places (`SetCursorVisible`):
            none of those is present or limit, and a present request would be harmless there for the reason above. Magic Portals' `test_mp_routes` `--display` pump runs the app's own loop copy and not
            `SupersonicApp::Run` (it never reaches the limiter), and neither game's desktop build enables DynamicResolution on a --frames run. Both forward flags to `LaunchOptions::Parse`, so `--present` and
            `--max-fps` work in both with no change. Neither game parses the `Rendered N frame(s)` line or prints through the new one.
To do:      Nothing. A game that wants a VSync row calls `WindowControl::SetPresentPreference(PresentPreference::Vsync)` (the original games ran vsynced: Penumbra `docs/spec/30-ethanon-runtime.md:166`), reads
            `PresentModesOffered()` to grey out what the surface lacks, and a frame-limit row calls `SetFrameRateLimit`. A game that sets a limit on Android or iOS must run it there first: it sleeps the platform's
            main thread, and nothing here has run on either. A game that alternates two preferences every frame would rebuild every frame and see nothing drawn: do not.
Fallout:    None: no replay, hash, tick count, picture or format moves with the defaults (the replay round trip on `MainScene`, `TimeStutter`, `RandomWalk` and `SignalDemo` reproduces its own recording and the pinned checkpoints, unmoved; all 11 fixture pictures equal the baseline recorded for this device before the change, `tools/fixtures.py check`; and `MainScene` with `--max-fps 120 --present vsync` under `--fixed-step` is byte for byte the picture without them). Penumbra's `test_pn_render_hud` and `test_pn_render_input` and Magic Portals' `test_mp_desktop` and `test_mp_routes` were NOT run (the touched seams are `WindowControl` and
            `LaunchOptions`, which they use).
Migrator:   none
Switch:     `--present auto` and `--max-fps 0`, or ask for nothing: that is the old behaviour. A game's limit can be set to 0 at any time.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb, JOBS=2): the engine with `--hidden --fixed-step --frames 60 --present auto,vsync` exits 0 with exactly one extra `Swapchain recreated` line and the
            switch at frame 20; with `--screenshot-every 5` the switch moves to frame 21 and all 13 files are written; `--hidden --window 320x180 --frames 31 --max-fps 15` reports a span of 2.000 s (30 intervals); at
            601 frames `--max-fps 30` took 20.141 s (mean 33.569 ms), `--max-fps 60` 10.096 s (16.826 ms) and `--max-fps 144` 7.169 s (11.948 ms: this shared 4-CPU box draws a frame in about 12 ms under lavapipe, so 144 Hz is
            not reachable here and only the lower bound, 4.167 s, is meaningful). Under the layers (`tools/check.sh validation`, run end to end, exit 0, with new probes): `--present` for four pairs, plain and with
            synchronization validation, each exactly one more `Swapchain recreated` than a control run, every owed capture written, the clean-exit line; `--max-fps 15` over 31 frames spanning 2.000 s; the controls hold.
            All 78 ctest entries pass (`SUPERSONIC_REQUIRE_DEVICE=1`). Not run: MSVC, a real swapchain, both laptops' modes and tearing, both games' suites. The commands, with the
            result expected before each, are in `docs/planning/2026-11-28-s9-local-handoff.md`.
### The present mode and the frame limit, part one (the API underneath): a present preference on the swapchain, a second latch on `WindowControl`, two manifest fields, two flags, `FrameLimiter` and `PreciseSleep`    S9: 421711e, cbac137    28 November 2026
Level:      Compile (additive: new members and files, one new defaulted constructor argument, new fields on `GameManifest` (appended) and `LaunchOptions` (inserted before `recordPath`)), Behaviour (one added log line; two lines unchanged). Nothing a game draws, ticks, hashes or
            records moves, and nothing is applied yet: the commit after this one (the wiring in `SupersonicApp`) is what makes the flags and the requests act, and has its own entry.
Changed:    S9, the present mode and the frame limit, as an API and no more. `core/PresentChoice.hpp`: `PresentMode`, `PresentPreference` (Auto, Vsync, Adaptive, Uncapped), the pure choice from what a surface offers, and
            `PresentSwitch`, the state that makes a request equal to what is in force cost nothing. `VulkanSwapchain` takes a trailing constructor argument `PresentPreference = Auto` (a call that omits it builds what
            it always built: Mailbox where listed, else FIFO), `SetPresentPreference`, `Preference`, `PreferenceOwed`, `PresentModesOffered` and `BuildCount`; `VulkanRenderer::RequestPresentPreference`, and `DrawFrame`
            rebuilds when `IsResized() || PreferenceOwed()`, by the path a resize takes. `WindowControl` gains a SECOND latch, all non-virtual: `SetPresentPreference`, `SetFrameRateLimit` (false, an error in the
            log and nothing latched for 1 to 14 and above 1000), `RequestedPresentPreference`, `FrameRateLimit`, `PresentModeInForce`, `PresentModesOffered`, `PendingPresent`/`TakePresentRequests`, and the
            app's `ReportPresent` and `InitPresent`; none of it is in `Requests::Any()`. `GameManifest` gains `presentPreference` and `frameRateLimit` (set by a game's main, not in `game.manifest`'s text), and
            `LaunchOptions` gains `--present <p>[,<q>]` and `--max-fps <n>` with their fields, inserted after `debugDrawContacts` and before `recordPath` (the later commit adds `--cursor-mode` beside them; the result fields `ok`, `error`
            and `warnings` stay last). New: `core/FramePacer.hpp` (the limiter's arithmetic), `core/FrameLimiter.hpp`
            (the wait, with the clock, the sleep and the calibration injectable) and `platform/PreciseSleep.hpp` (a Windows high-resolution waitable timer, `sleep_for` elsewhere). THE LOG: the swapchain
            now writes `Present modes offered: Immediate, Mailbox, Fifo, FifoRelaxed. Asked auto, using Mailbox.` (every mode the surface lists, the preference, the mode and whether it was a fallback), and then
            the line it has always written, word for word for Auto (`Present Mode: Mailbox (Triple Buffering)` or `Present Mode: FIFO (V-Sync Fallback)`); any other preference writes `Present Mode: <name> (asked <pref>)`.
Affects:    Penumbra (clone d4725ea, engine pin 1a05128) and Magic Portals (clone a010145, engine pin 1fc77be). Neither uses anything this changes: searched each clone's `game/`, `tests/`, `tools/` and
            `CMakeLists.txt` for `PresentModeName`, `VulkanSwapchain`, `RequestPresentPreference`, `SetPresentPreference`, `SetFrameRateLimit`, `PresentPreference`, `frameRateLimit`, `presentPreference`,
            `chooseSwapPresentMode`, `ReportPresent`, `PresentSwitch`, `FramePacer`, `PreciseSleep`, `--present` and `--max-fps`: 0 files each (Penumbra's `docs/spec/40-engine-capabilities.md` names `VulkanSwapchain.cpp:66-72`
            as the place the Mailbox-else-FIFO rule lives, which stays true for Auto). Both subclass `WindowControl` in a suite (Penumbra `tests/test_pn_render_hud.cpp:4737`, `StandInWindow`; Magic Portals
            `tests/test_mp_desktop.cpp:88`, `FakeWindow`) and override exactly the four pure virtuals: every new member is non-virtual, so both still compile. Both forward the arguments they do not know to
            `LaunchOptions::Parse` (Penumbra `game/main.cpp:677`, Magic Portals `game/main.cpp:820`), so `--present` and `--max-fps` become accepted flags in both; neither defines a flag of those names
            (Penumbra's own developer flag is `--cursor`, `game/main.cpp:481`, which is why a later flag of this card is `--cursor-mode`). Neither aggregate-initialises `GameManifest` or `LaunchOptions` (searched
            `GameManifest{`, `LaunchOptions{`: 0 files), so the new fields cost them nothing: `GameManifest`'s two are appended last, and `LaunchOptions`' are inserted mid-struct, which only an aggregate initialiser by position would notice. THE LOG LINES: both games' notes tell a person to read the `Present Mode:` line out of a player's log (Magic Portals
            `docs/android.md:440` and its remaster record, Penumbra `docs/planning/2026-09-27-penumbra-port.md:1018`); that line is still written, unchanged for Auto, after the new one. Neither game's tools parse it
            (searched `tools/` of both for `Present Mode`: 0 files).
To do:      Nothing. To offer a "VSync" or "Frame limit" row a game calls `WindowControl::SetPresentPreference` and `SetFrameRateLimit` (found through `registry.ctx().find<WindowControl*>()`, as Magic Portals
            `game/MagicPortalsLayer.cpp:714` finds it), reads `PresentModesOffered()` to grey out a row the surface lacks, and `PresentModeInForce()` for what was built; or sets `GameManifest::presentPreference`
            and `frameRateLimit` in its main to start that way. Asking for the preference already in force is free, so a settings screen may call it every frame; alternating two every frame is not.
Fallout:    None expected: no picture, tick, hash, replay or format moves, and the new members are not reached by anything either game does. Engine suites that moved: `test_gameruntime` (the pure choice, the switch, the
            pacer, the limiter against a made-up clock and the real sleep, the second latch), `test_launchoptions` (the two flags), `test_gpupass` (a swapchain rebuild for a preference, and that both world-shape
            pipelines still draw on the rebuilt swapchain).
Migrator:   none
Switch:     Do not ask: Auto is today's rule, and no limit is today's loop. Nothing here is applied until the wiring commit.
Verified:   Cloud only (GCC 13.3, Release, WERROR, lavapipe under Xvfb, JOBS=2): every target builds with no warning; `test_gameruntime` (4022 checks), `test_launchoptions` (328) and `test_gpupass` (477, with
            `SUPERSONIC_REQUIRE_DEVICE=1`) pass. Each new case failed or did not compile before: `core/FramePacer.hpp`, `core/FrameLimiter.hpp` and `core/PresentChoice.hpp` did not exist, `WindowControl` had no
            `PendingPresent`, `LaunchOptions` had no `maxFps`. Mutants of the pacer (drift, a burst after a hitch, a sleep not taken off the delta, a capped guard, a first call that waits) and of the limiter (no
            final spin; a sleep that returns early) each fail the case that pins them. lavapipe's X11 surface offers all four modes (Immediate, Mailbox, Fifo, FifoRelaxed), so the rebuild test runs a different
            mode for each preference. Not run: MSVC (the Windows half of `PreciseSleep` was written from memory of the documentation and has never been compiled), a real swapchain on either laptop, both games'
            suites, the validation-layer tree, ASan. All of it is the owner's PC's list, in `docs/planning/2026-11-28-s9-local-handoff.md`.
### The shader build path: one job table, a compiler pin, a lock beside the blobs, `tools/shaders.sh`, and a `Shaders` target that writes only the pinned compiler's bytes into the source tree    9c3d157, dca37ee, 9d61d95, 9639dce, ae6fce3    28 November 2026
Level:      Build (additive: new files and commands, one CMake option, the job table moved out of `CMakeLists.txt`; and a changed default for a shader compiler that is not the pin, which takes
            effect only once `assets/shaders/shaders.lock` has rows, so not yet). Nothing a game draws, prints or hashes moves: no GLSL, no `.spv`, and no blob's modification time changed.
Changed:    F3, the part the cloud can do. THE TABLE: the 18 shader jobs are `cmake/ShaderJobs.cmake` (`SUPERSONIC_SHADER_JOBS`, rows `source|output|arguments`); `CMakeLists.txt` includes it and
            has no `SHADER_JOBS` of its own any more, and `tools/check.sh` and CI read the same table through `tools/shaders.sh jobs` (each had a private regex that rejected a name with a digit and
            any `.comp`). THE PIN: `assets/shaders/compiler.pin` (`sdk 1.4.357.0`, `shaderc v2026.3`), which `tools/check.sh docs` holds to every `Install Vulkan SDK` step of `.github/workflows/ci.yml`.
            THE LOCK: `assets/shaders/shaders.lock`, per job a digest of its input (arguments, source and `#include` closure, CRLF as LF) and a digest of the blob; today a PLACEHOLDER (a header and
            no rows, "no lock yet") that the first sitting on the owner's PC replaces. THE TOOL: `tools/ShaderTool.cmake` (a `cmake -P` script, CMake 3.20 floor) behind `tools/shaders.sh`:
            `status` says which blobs are stale or drifted with no compiler (exit 0 clean, 1 stale, 2 blob drift, 3 usage; `--strict` excuses nothing and is the check to run before bumping an
            engine pin), `plan`, `verify`, `build` (rewrites exactly the stale blobs, so an untouched blob keeps its modification time), `lock`, `scratch` (any compiler, writes outside the tree) and
            `consistency`. THE TARGET: once the lock has rows, the `Shaders` target asks the compiler for `--version` at configure time; the pin writes into `assets/shaders` as it always did, and
            any other compiler (another glslc, or glslangValidator, whose `-V` makes different bytes for the same names) writes into `<build>/shader-scratch/` and CMake says so; the new option
            `SUPERSONIC_SHADERS_INTO_SOURCE` (OFF) restores the old behaviour. `GLSL_COMPILER=OFF` and `GLSL_COMPILER-NOTFOUND` are no compiler, as before. CMake still prints `Shader compiler: <path>` first, and now a `Shader compiler guard:` line under it (off, or on and what it decided). One behaviour of the `Shaders` target changes whether or not the lock has rows: a compiler is given glslangValidator's `-V` only when its name starts with `glslang` (it used to be given glslc's arguments only when its name was exactly `glslc`, so a wrapper named `glslc-1.4` or `shaderc-wrapper` was handed `-V`; now it gets glslc's). THE STEPS: `tools/check.sh shaders`
            checks the table against the disk and the blobs against the lock, and recompiles with the pinned glslc when it finds one (`N of N identical`); a glslc that is not the pin fails with "not
            the pin" (`--any-compiler` for a look) where it used to try anyway, and with none it says the recompile was NOT run (it used to return success saying only that it skipped). The pre-push
            hook runs it when a push touches the table, the tool, the pin or a handoff. `.gitattributes` gives the pin, the lock and `docs/handoffs/**` `eol=lf`. `docs/handoffs/shaders/TEMPLATE.md`
            is the protocol of a wave's shader batch: the cloud commits GLSL and a handoff and never a `.spv`. `test_shaderlock` is a ctest entry (a `cmake -P` script, not a suite: 72 suites and 74
            ctest entries). `tools/shader-equivalence.sh` and `tools/glslc_shim.py` compare scratch blobs with committed blobs by picture. The "seventeen `.spv`" in `ARCHITECTURE.md` and
            `src/platform/ExecutablePath.hpp` is eighteen.
Affects:    Penumbra (clone d4725ea, engine pin 1a05128) and Magic Portals (clone a010145, engine pin 1fc77be). Neither reads the table: searched each clone, outside `engine/`, for `SHADER_JOBS`,
            `shader_jobs`, `SUPERSONIC_SHADER_JOBS` and `ShaderJobs`: 0 files in Penumbra, and one planning note in Magic Portals (`docs/planning/2026-09-11-magic-portals-remaster.md`, history, not code);
            for `compiler.pin`, `shaders.lock`, `SUPERSONIC_SHADERS_INTO_SOURCE`, `shaders.sh`, `ShaderTool` and `shader-scratch`: 0 files each. Neither runs the engine's `tools/check.sh` from its own tooling (0 files for
            `engine/tools/check` and `check.sh shaders` outside Magic Portals' `docs/planning/2026-09-11-magic-portals-remaster.md`, which records that the engine's own run passed at 1fc77be). The guard only runs where a compiler was found, and neither game finds one it would not already have chosen: Magic Portals configures
            `GLSL_COMPILER` to the SDK 1.4.357.0 `glslc.exe` (`CLAUDE.md:143-146`, `tools/parity/port_build.bat:16`), which is the pin and writes where it always did, and builds `SupersonicCore` only, so the
            `Shaders` target is never built (and its Apple jobs set `-DGLSL_COMPILER=GLSL_COMPILER-NOTFOUND`, `.github/workflows/apple.yml:143,182,364,466`); Penumbra's CI and
            `tools/build_linux.sh` pass `GLSL_COMPILER=OFF` or `-NOTFOUND` (`tools/build_linux.sh:79`, `.github/workflows/apple.yml:121,279,365`, `.github/workflows/release.yml:105,235,343`), and
            `tools/build_linux.sh:83-87` refuses a configure that cached one, which keeps working and which the guard now makes optional; its Windows entry point `tools/build.bat:25-27`
            passes `-DGLSL_COMPILER=%GLSLC%`, which is `%PENUMBRA_GLSLC%` (any compiler a developer names), else the SDK 1.4.357.0 `glslc.exe` (the pin) when that is installed, and `OFF` otherwise.
            So a `PENUMBRA_GLSLC` that is not the pin would, once the lock has rows, send the `Shaders` target's bytes to `<build>/shader-scratch/` if that target were built, which neither
            game does (searched both clones, outside `engine/`, for `--target Shaders` and `target Shaders`: 0 files; Penumbra's own `docs/spec/40-engine-capabilities.md:70` says a game build
            "uses the committed `assets/shaders/*.spv` unless it builds `Shaders` by name"). Both ship the committed blobs: Magic Portals copies and
            counts them (`tools/apple/make_app.sh:205`, `tools/package/package.py:38` "its 18 shaders"), Penumbra copies them (`tools/build_linux.sh:100-101`); no blob is added, renamed or changed, so none
            of that moves. Penumbra pins 1a05128, which has 17 blobs (`frag_compact.spv` arrives with the merged engine), and nothing here is about the count.
To do:      Nothing. Recommended: before moving an engine pin, run `bash engine/tools/shaders.sh status --strict` at the target commit (it needs only CMake; it is meaningful once the lock has
            rows, and until then it says so and fails, on purpose); a game may delete its `GLSL_COMPILER=OFF` workaround once the lock has rows (a glslc that is not the pin then writes into the
            build tree), and Magic Portals' packager could read `assets/shaders/shaders.lock` instead of globbing. A game that ever builds the `Shaders` target with a compiler that is not the pin now
            gets scratch output and a status line: `-DSUPERSONIC_SHADERS_INTO_SOURCE=ON` if it really wants the bytes in the source tree.
Fallout:    None expected: no picture, hash, replay or blob moves, and nothing a game's suites read changes. Conditional, and for the owner's first sitting (not run here): if `frag_compact.spv`, or
            any blob, does not reproduce under the pinned compiler, its bytes change in a standalone commit with its own entry; Magic Portals sets `compactSceneForOldGpus` (`game/main.cpp:1243`) and
            would then run the new bytes on a phone GPU with few storage buffers, which nothing has run on a device. Engine suites that moved: `test_shaderlock` (new, a ctest entry and not a suite),
            `test_reporttext` and every suite unchanged.
Migrator:   none
Switch:     `-DSUPERSONIC_SHADERS_INTO_SOURCE=ON` restores the old Shaders target for any compiler. Nothing else changes behaviour: with the placeholder lock the guard is off.
Verified:   Cloud only (GCC 13.3, Release, WERROR, lavapipe under Xvfb, JOBS=2, CMake 3.28.3, no glslc): every target builds with no warning and all 74 ctest entries pass with
            `SUPERSONIC_REQUIRE_DEVICE=1` (72 suites, `test_reporttext`, `test_shaderlock`); `tools/check.sh docs` passes on the tree with the new docs and the placeholder lock. `test_shaderlock`
            failed before the change (12 checks failed on the base commit, then the script stopped on the missing `cmake/ShaderJobs.cmake`) and passes after: 204 checks, and 282 after the review pass below (186 and a `SKIPPED:` line, which ctest lists
            as Skipped, without the stand-in compiler; 284 on a tree whose lock has rows), under CMake 3.20.5 (the floor), 3.28.3 and 4.3.1 (the owner's PC's), the first and last pip-installed into a
            scratch folder, and (the 204-check version) under ASan and UBSan. 34
            deliberate bugs in the tool and the pin reader, one at a time: 27 caught at once, 3 showed gaps in the first test that were closed and caught on the re-run, 4 equivalent (CMake
            already turns CRLF into LF when it reads a file or captures output). `tools/check.sh docs` passed with ONE of CI's five SDK versions edited before the change (exit 0), and now
            fails naming the step (exit 1); it also fails when the placeholder lock is deleted while a doc names it. The guard through a real configure with a stand-in compiler and a
            populated lock: the pin writes into `assets/shaders`, another version into `<build>/shader-scratch/`, `SUPERSONIC_SHADERS_INTO_SOURCE=ON` into `assets/shaders`; with the
            placeholder lock it is off and says so. `tools/check.sh shaders` here: the table against the disk, `status` ("no lock yet"), and "glslc not found: the recompile was NOT run"; with a
            stand-in glslc on `PATH` it runs `verify`, refuses an unpinned one with "not the pin" and runs it as a look with `--any-compiler`. The squash-onto-a-moved-main walk
            (`docs/planning/2026-11-28-f3-local-handoff.md`, P8) was run in a throwaway clone with a lock written from `digests`: the first `plan --handoff` exits 0, after main moved it exits 1
            (stale handoff), and `status --strict` on the squashed main exits 1. Scratch against committed by picture (`tools/shader-equivalence.sh`, libshaderc 2023.8 through
            `tools/glslc_shim.py`): all 11 fixtures IDENTICAL, 0 pixels differ, the committed-blob md5s equal F13's recorded baseline for this device, the control (`shader.frag` with its colour
            channels swapped) DIFFERENT (60.2 and 59.8 percent of pixels, up to 92/255), the differential IDENTICAL. `git status -- assets/shaders` empty after every build and run. THE REVIEW PASS (9639dce and ae6fce3; three reviewers, every finding reproduced before it was fixed):
            `shaders.sh scratch --out <the tree's own root>` with the stand-in as the compiler rewrote `vert.spv` in a copy of the tree (md5 07948df0... to 1a850aac...) and is now refused with
            exit 3, through `..` and through a symlink to the tree, to its `assets` or to its `assets/shaders` (each case marks a blob first, so an overwrite shows); `test_shaderlock` against a copy of
            the tree with a populated lock failed 7 checks and passes (284); run with `-DWORK` equal to the engine folder it emptied the folder, and now stops first; two mutants of `consistency` (row
            order, the lock's SDK header) that survived the first test are caught; `supersonic_shader_guard` has tests, and a real configure with the stand-in as the compiler printed, under
            `Shader compiler: <path>`, the pin into `assets/shaders`, another version into `<build>/shader-scratch/`, `SUPERSONIC_SHADERS_INTO_SOURCE=ON` into `assets/shaders`, and, with the placeholder
            lock, the guard off. All 74 ctest entries pass again (`SUPERSONIC_REQUIRE_DEVICE=1`); ASan and UBSan were not re-run on it, and the stand-in's `_dupenv_s` branch (MSVC) was not compiled.
            NOT RUN, because they need what the cloud does not have: the pinned `glslc` (the pin's text, 18 of 18 identical, `frag_compact.spv`'s first comparison, the lock's rows), the tool and the test on
            Windows, under Git Bash and under Visual Studio's CMake, MSVC, the second laptop, any GPU other than lavapipe, and both games' suites (this changes nothing a game's suite reads;
            Magic Portals' and Penumbra's were not run). The replay round trip was not run: nothing here touches the tick, the hash, a recording or physics. All of it is the owner's PC's list,
            step by step with the result expected first, in `docs/planning/2026-11-28-f3-local-handoff.md`.
### The physics debug view: `--debug-draw`, `DebugDraw`, an overlay list and six primitives in `WorldShapes`, an offset `UploadData`, and three small corrections    882c994, db70cbd, 281ff70    28 November 2026
Level:      Compile (additive: new headers, new members, one trailing field, one new function, one overload, one new launch flag), Behaviour (one new stdout
            block under the flag only; three small corrections: `WorldShapes::Clear()` now also zeroes `DroppedVertices()`, the editor's `Contacts: N` no
            longer keeps the last Play frame's number after Stop, and a frame the renderer does not draw now clears the world shapes emitted for it). With the flag
            off nothing a game draws, prints or hashes changes.
Changed:    S22a: the physics world, made visible, opt-in. `--debug-draw colliders,joints,contacts|all` (a comma list; repeated, the lists add up; an empty or unknown
            word is refused with the flag's name), a `DebugDrawSettings` object in the registry's context (the editor's View > Debug Draw menu is bound to it), and
            `core/DebugDraw.hpp`: `DebugDraw::Emit` writes into the `WorldShapes` the app already publishes, once a frame after the frame's second transform pass and just
            before the renderer consumes it. Colliders are drawn as the solver collides with them (the solver's own precedence when an entity carries several, its axes,
            its offsets, a sphere's longest scale, a capsule's rotated axis, a hull at the world origin, a heightfield with ONE uniform scale), coloured by class (level
            geometry, awake, asleep, kinematic, trigger; the palette is a first one for the owner to choose); joints show both anchors (the far end at `connectedAnchor`
            for a joint to the world), a Distance joint's rod coloured by strain, a hinge's axis, limit arc and its current angle (`Joints::HingeAngle`), a broken joint red
            and a disabled one dim; and the last tick's contacts are arrows along their normals (the point is the middle of where the two colliders' bounds overlap until
            the solver reports one: approximate on a tilted surface). They are in the OVERLAY list by default (`DebugDrawSettings::throughGeometry`), so an outline
            shows inside an opaque mesh. Nothing is a component, a scene field, a `PhysicsSettings` field or part of the state hash or a replay, and 120 steps with the
            emitter running after each leave the same hash and the same bits as without it. A `--frames` run with a switch on prints a `[DebugDraw]` block after the
            others (median and worst lines per class that was on, and with contacts `Frames with contact lines: N of M`); with none on it prints nothing.
            WorldShapes: `AddSphere`, `AddCapsule`, `AddOrientedBox`, `AddArc`, `AddArrow`, `AddCross`; every `Add*` takes a last parameter `WorldShapePass pass =
            WorldShapePass::DepthTested`, and `Overlay` puts the shape in a second list the renderer draws after the depth-tested one with the depth test off (same two
            shader blobs, same blend, a second pipeline); `OverlayVertices()` is new, `Vertices()` is still the depth-tested list, `Empty()` and `LineCount()` cover both,
            both share the ONE ceiling `kMaxVertices` (a shape is still dropped whole), and `Append(other)` adds another buffer's lists, each all or nothing. In the
            renderer: `VulkanPipelineOptions` gains a trailing `bool depthTest{true}`, `WorldShapePipelineOptions(depthTest, compactSceneSet, samples, cache)` builds the
            options of BOTH shape pipelines (the inline block in `VulkanRenderer.cpp` is gone, so the compact scene set the device chose cannot be dropped from one of
            them), and `VulkanBuffer::UploadData(data, size, offset)` writes and flushes a range inside the buffer and refuses (throws, writes nothing) one that is not,
            including a size that would wrap `offset + size`. THE CORRECTIONS: `DroppedVertices()` is documented as "since the last Clear" and `Clear()` never reset it, so
            one overflowing frame reported the loss for the rest of the run; and `m_frameContacts` was never cleared in edit mode, so after Stop the editor kept the last
            Play frame's contact count (now cleared once Stop has taken effect, so it reads the old number for one more frame). A third, found by review: `DrawFrame` consumes
            and clears the world shapes in the frame it draws, and returned early, before that, on a resized window, an out-of-date swapchain and a lost surface, leaving
            the shapes for the next frame to append its own on top of (the same lines drawn twice, and a view that fills the ceiling had the next emission refused); those
            three paths now clear them, so a shape is drawn in the frame it was emitted for or not at all. REVIEW FIX PASS to the view itself: the held contacts are
            replaced on every tick whatever the contacts switch says (gated on it, a switch turned off and on drew the old list, and one turned on while paused drew an old
            list for the whole pause); a hull or a heightfield that does not fit under the ceiling is refused whole and counted (`WorldShapes::ReserveLines(lines)`, new:
            whether that many more lines fit, counting them as dropped when not), where it used to be cut off part-way; and the emitter's copy of a hinge's other-end axis,
            which `Joints::HingeAngle` never reads, is gone. TWO LIMITS, recorded rather than fixed: the ground plane (`PhysicsSettings::hasGroundPlane`) is a collider with
            no entity and no contact, so it is not drawn and a body resting on it has no arrow; and a heightfield under a NON-UNIFORM scale is outlined as the solver's narrow
            phase has it (one scale, the largest column's) while the solver's broad phase box for it is built from the per-axis matrix, so the solver collides with it only out
            to the smaller box along an axis whose scale is not the largest (measured, 17 x 17 field, scale (1, 2, 3): contacts in x from -8.5 to 7.5 where the outline spans
            -25.5 to 22.5). That is the solver's, it moves what collides and so the hashes, and it is left for the card that next touches the heightfield. Not built: the script plugin ABI's debug block
            (shapes drawn from a script into a tick layer the app owns); it waits for the ABI minor that carries it, which the header lists under "later still, in no wave".
Affects:    Penumbra (clone d4725ea, engine pin 1a05128) and Magic Portals (clone a010145, engine pin 1fc77be). Neither uses anything this changes: searched each clone,
            outside `engine/`, in `game/`, `tests/`, `tools/` and `CMakeLists.txt` for `WorldShapes`, `WorldShapePass`, `NavSystem`, `DroppedVertices`, `VulkanPipelineOptions`,
            `VulkanPipeline::Options`, `UploadData`, `world_shape`, `DebugDraw`, `debug-draw` and `ScriptPluginApi`: 0 files each. Neither has a launch flag, a manifest key or a
            stdout parser by those names (`[Counts]`, `[Sim]` and `[DebugDraw]` are not read by either: 0 files). Both forward the arguments they do not know to
            `LaunchOptions::Parse` (Penumbra `game/main.cpp:675-677`, Magic Portals `game/main.cpp:820`), so the flag reaches the engine in both with no change to either, and both
            print `LaunchOptions::Usage()` for `--help` (one more line). MAGIC PORTALS is the game that benefits: it builds hull colliders from prism files
            (`game/sim/Prism.hpp`, `ConvexHullCache`), hinge joints (`game/sim/Hinge.cpp:246-260`, `JointComponent`), steps them with `PhysicsSystem::Update` and asks
            `OverlapSphere` and `Raycast` questions, so `--debug-draw colliders,joints` shows the shapes its seesaws, crates and sensors run on. PENUMBRA has no solver bodies at all
            (its collision is its own emulation: `RigidBodyComponent` and `BoxColliderComponent` match no file), so the collider, joint and contact views draw nothing for it; the
            new primitives and the overlay list are there if it wants to draw its own boxes. With the flag off no picture, `StateHash`, replay or stdout line of either moves.
            For the fix pass, searched the same places for `ReserveLines`, `DebugContactMemory`, `HeightfieldCollider`, `hasGroundPlane`, `groundPlaneY` and `DrawFrame`: 0 files
            for the first five in either game, and `DrawFrame` in one comment (Penumbra `game/PenumbraLayer.cpp:1308`) and one log pattern (Magic Portals
            `tools/ci/android_smoke.py:83`), neither of which calls it; neither game has a heightfield or a ground plane, so neither limit above reaches it.
            Neither game's pictures move either way for the pipelines: the depth-tested pipeline is built from the options the inline block set, field for field
            (`test_debugdraw`).
To do:      Nothing. To use it: `--debug-draw colliders,joints,contacts` (or `all`), or set fields of `registry.ctx().get<Supersonic::DebugDrawSettings>()` from a layer
            (a game that hides its own dev flags behind a build switch, as Magic Portals does, can filter this one the same way). To draw a world shape of a game's own that must
            show through geometry, pass `WorldShapePass::Overlay` as the last argument. A game that read `WorldShapes::Vertices()` to learn whether anything was queued should read
            `Empty()`, which covers both lists. A game that named `VulkanPipelineOptions` positionally keeps compiling: the new field is last. Lines are one pixel wide (the device
            enables only the features the engine asks for, and wide lines are not among them).
Fallout:    None expected, with the flag off: no draw call, pixel, `StateHash` value, replay or stdout line changes (checked by `tools/fixtures.py diff` of the engine before this change
            against the engine after it on all eleven fixtures, and the pictures of `AllPasses` and `MainScene`, which are two of the eleven). Engine suites that moved: `test_worldshapes`
            (ten new cases, one of which, `testClearAlsoResetsTheDropCount`, fails on the old code, and one, `ReserveLines`, did not compile before the fix pass), `test_debugdraw` (new: 72 suites;
            343 checks after the fix pass, from 277), `test_gpupass` (two new cases: a line behind a quad, and, from the fix pass, a frame that is not drawn dropping its shapes), `test_device`
            (one: the offset upload), `test_launchoptions` (one: the flag). Neither game reads `WorldShapes::DroppedVertices` or the editor's contact count.
Migrator:   none
Switch:     Do not pass the flag and leave `DebugDrawSettings` at its defaults (all off): that is the old behaviour. `WorldShapePass::DepthTested` is the default of every `Add*`.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb, JOBS=2): every target builds with no warning, and all 73 ctest entries (72 suites and
            `test_reporttext`) pass with `SUPERSONIC_REQUIRE_DEVICE=1`. Each new case failed or did not compile before the change: `test_worldshapes` read 262144
            dropped vertices after `Clear()` and had none of the primitives, `test_debugdraw` had no `WorldShapePipelineOptions`, `depthTest` or `core/DebugDraw.hpp`,
            `test_gpupass` and `test_device` did not compile against the base commit's `src/`, `test_launchoptions` had no `debugDrawColliders`. Check counts:
            `test_worldshapes` 978, `test_debugdraw` 277, `test_launchoptions` 265, `test_gpupass` 453 against 446 (454 with the layers loaded,
            452 under the compact scene set), `test_device` 87 against 75 (86 with the layers loaded). Mutation-checked: the emitter placing a box without its `center`
            or the scale of its columns, a sphere from the first column, a capsule radius from one lateral scale, a capsule axis fixed to world Y, a hull without the
            world matrix, a heightfield with a per-axis scale, two colliders both drawn, a hinge arc from the wrong end, a flipped spoke, a joint anchor not through the basis,
            a backwards arrow, an unreported drop, an ignored line budget, a held list that appends or never clears each fail the suite that pins them (this list first read "an
            unscaled joint anchor", which a review ran and found NOT caught: no case had a scaled joint body; see the fix pass below); an overlay
            pipeline that keeps the depth test fails the pixel case ("0 green pixels in the band") and the parity case; an overlay built without the device's scene-set
            choice fails the source guard and, under `SUPERSONIC_TEST_COMPACT_SCENE=1`, the renderer's own check inside `test_gpupass` ("the world shape overlay pipeline
            was built with the full scene set and the device chose the compact one"); a view that draws from the frame's contact list rather than the held one shows
            contact lines on 60 of 120 frames of the 30 Hz scene where at least 118 are required. `tools/check.sh validation` exits 0: both device suites with the layers
            loaded in every setting (0 errors, plain, `VK_LAYER_VALIDATE_SYNC=1`, Vulkan 1.0, compact), the engine with `--debug-draw all` on `MainScene` plain and with
            synchronization validation (the clean-exit line, 108 collider lines, the same picture twice and a different one from the run without the flag) and the 30 Hz
            scene (119 of 120 frames with contact lines), and the controls held; `verify-frames.sh --require-validation --engine-arg --debug-draw --engine-arg all` on
            `AllPasses` passes; a hull-heavy scene (240 hull colliders and a floor, 2892 lines, 1160 contact lines a frame) runs clean under the layers with
            synchronization validation. Pictures with the flag off: `tools/fixtures.py diff` of the engine before this change (`7e72729`) against the engine after it
            reports `11 of 11 fixtures identical`. Determinism: the replay round trip on `MainScene` reproduces 180 of 180 ticks with checkpoints
            `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` (unmoved) and catches a corrupted checkpoint at tick 180; a recording made with
            `--debug-draw all` replays 180 of 180 with the flag and without it; `test_determinism` holds its pins unedited (186 checks); `physics_bench` checksums
            `d4249878ec95c880 cbcced82187a528c 1742f35dae6322aa` equal before and after. `test_worldshapes`, `test_debugdraw`, `test_launchoptions`, `test_determinism`,
            `test_physics`, `test_joints`, `test_speed` and `test_gameruntime` pass under ASan and UBSan with nothing reported, and `test_device` and `test_gpupass` report
            only Mesa's 112 bytes in 2 allocations that the unmodified base commit shows too. No committed `.spv` changed. Not run: a real GPU, MSVC, a phone, the games'
            suites, anything with eyes (the palette and the look of the picture), the script ABI block (not built).
            REVIEW FIX PASS (same cloud, same flags, 28 November 2026). Failing first: `test_gpupass` with a hidden window resized and the real `DrawFrame` left "2 depth-tested
            and 2 overlay vertices left"; `test_debugdraw` left a hull with room for all but one of its lines drawn as 11 of 12 and counted 2 dropped vertices against 24, a
            heightfield 143 of 144 lines and 2 against 288, and its read of `SupersonicApp.cpp` found the held-list feed inside an `if`; `test_worldshapes`' `ReserveLines` case did not
            compile against the previous header. The solver-agreement cases that pass on correct code were shown to FAIL against mutants of the emitter: a heightfield drawn at scale 1
            (10 checks, among them "a probe just outside the drawn edge touches the field"), at the entity's Y scale for its heights (the crest probe: "a probe 0.01 outside the drawn
            surface touches the collider"), about a shifted origin, with unnormalised axes; a sphere's bounds collapsed to its centre, a capsule's shifted or without its radius, a hull's
            or a heightfield's without the world placement, a fallback point of (0, 0, 0), a box's bounds missing an axis; a connected anchor without its basis or through a normalised
            one, this end's anchor not through the basis or through a normalised one (**the "unscaled joint anchor"**), the other body's reference taken from this body's basis;
            a hull or a heightfield drawn without asking for its room. Every one failed `test_debugdraw`, the suite with the case. Counts: `test_debugdraw` 343 (from 277),
            `test_worldshapes` 988 (from 978), `test_gpupass` 457 without the layers and 458 with them (456 under the compact scene set), `test_device` 86 with them, 0 validation
            errors in all four settings (plain, Vulkan 1.0, compact, `VK_LAYER_VALIDATE_SYNC=1`). All 73 ctest entries pass under `xvfb-run -a` with `SUPERSONIC_REQUIRE_DEVICE=1`
            (Release, `-Werror`, no warning); `tools/check.sh docs` passes; `tools/check.sh validation` exits 0 END TO END on the working tree that became this commit, `AllPasses` leg
            and controls included (the first record said the step exited 0 at `db70cbd` with that leg in it; the leg was added after that run and run on its own). The replay round
            trip reproduces 180 of 180 ticks with the checkpoints `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` unmoved and catches the corrupted checkpoint
            at tick 180; a recording made with `--debug-draw all` is byte-identical to one made without it and replays 180 of 180 with the view on and off. A hull-heavy scene (320
            cube hulls falling on a floor, 3,852 collider lines, 1,525 contact lines a frame) exits 0 with `[Engine] Clean exit with validation active.` under synchronization
            validation and writes the same picture twice. `AllPasses` and `MainScene` both print `Collider lines: 108`. Under ASan, UBSan and LSan (RelWithDebInfo, `-D_GLIBCXX_ASSERTIONS`) `test_debugdraw`, `test_worldshapes`, `test_determinism`, `test_physics`, `test_joints` and `test_launchoptions` report nothing, and `test_device` (87 checks) and `test_gpupass` (457, the resized-window case run) report only Mesa's 112 bytes in 2 allocations that the unmodified base commit shows too. No committed `.spv` changed (`git status --
            assets/shaders` empty after every build). Not run: the editor's menu and statistics row (nothing reaches them: the handoff's new step S8b), MSVC, a real GPU.

### GPU pass timers and capture labels, both opt-in: `GameManifest::gpuTimers` and `debugLabels`, `--gpu-timers` and `--debug-labels`, a `[Gpu]` block, a `, gpu` segment in the perf line    d62d6bc    28 November 2026
Level:      Behaviour (additive: nothing changes unless asked), Compile (additive: new members, new headers, one defaulted constructor parameter)
Changed:    Two instruments for the renderer, each OFF unless a game or a flag asks. GPU PASS TIMERS: a timestamp written between
            the passes of every frame into one query pool per frame in flight (six stamps: the five zones Shadow, Scene, Post,
            Overlay, UI and the Total), read two frames late with no wait, published as `const GpuTimings*` in the context beside
            the `RenderSystem::Stats` pointer (`valid` is false on a frame whose read did not come back, the first two frames, and
            every frame when the timers are off or the device cannot stamp), printed as a `[Gpu]` block after `[Sim]` in a
            `--frames` run that asked, shown in the editor's statistics panel, as a fourth line of the perf readout ("gpu 8.2 (scene
            6.1 shadow 1.2 post 0.9) not the frame": no unit, and whole milliseconds from a hundred up, so that it fits the 56
            characters of the three above it at the times a real frame has) and as `, gpu 8.2 (scene 6.1, shadow 1.2, post 0.9)` in
            the perf log line after `ticks` and BEFORE the caller's suffix, only when frames had a read (that segment is about 45
            characters, so a log viewer that cuts a line at 170 loses that much more of the suffix: the price of asking). It is
            not fed to `DynamicResolution`. With the timers off, no query pool is created and the perf log line is byte for byte
            what it was (`test_gameruntime` pins both). CAPTURE LABELS: every
            pass of `DrawFrame` is bracketed with a `VK_EXT_debug_utils` label (`Shadow cascade i`, `Shadow point slot s face f`,
            `Shadow spot slot s`, `Scene`, `World shapes`, `Bloom and composite`, `Screen overlay`, `ImGui`) for RenderDoc, Nsight
            and AGI. The instance asks for the extension only when `GameManifest::debugLabels` or `--debug-labels` asks (or the
            validation layers want it, as they always did) AND the loader offers it; the functions are looked up with
            `vkGetInstanceProcAddr` and null-checked. This is the one change here that reaches an instance creation a phone
            build makes, which is why the default is OFF; a labelled frame draws the same pixels as an unlabelled one
            (`test_gpupass`). Compile: `VulkanContext`'s constructor takes a last `bool requestDebugUtils = false` and has
            `HasDebugUtils()`; `VulkanDeviceOptions::instanceHasDebugUtils`; `VulkanRenderer::SetGpuTimers`, `GpuTimersActive`,
            `GetGpuTimings`, `SetDebugLabels`; `FramePerfSample` and `FramePerfSummary` gain GPU fields (appended last);
            `GameManifest` gains the two bools (appended last, not in the manifest text); `LaunchOptions` gains the two flags.
Affects:    Penumbra (clone d4725ea) and Magic Portals (clone a010145). Neither has a flag or a manifest line named
            `--gpu-timers`, `--debug-labels`, `gpuTimers` or `debugLabels` (searched `game/`, `tests/` and `CMakeLists.txt` of
            both: 0 files), neither names `VulkanDeviceOptions`, `FramePerfSample`, `FramePerfSummary`, `FormatPerfLine`,
            `FormatPerfReadout`, a query pool or a debug-utils symbol (0 files), and neither constructs a `VulkanContext`
            (each `game/main.cpp` reads only `ValidationLayersActive` and `ValidationErrorCount`, at Penumbra `:972`, `:1007`
            and Magic Portals `:1336`, `:1392`) or calls a `VulkanRenderer` method (Penumbra's two hits, `game/render/TextureCache.cpp:429`
            and `FontAtlas.cpp:593`, are comments; Magic Portals has none). Both set
            `manifest.perfOverlay` and `perfLogSeconds` from their own flags (Penumbra `game/main.cpp:800-801`, Magic Portals
            `game/sim/EngineTuning.cpp:302-305`); with `gpuTimers` unset, the perf line each prints, and the line Magic Portals
            quotes at `docs/android.md:373`, are unchanged. Neither game's shipped Android or iOS build requests
            `VK_EXT_debug_utils` after this change unless it sets `debugLabels`.
To do:      Nothing. To read the GPU time in a game: `manifest.gpuTimers = true;` (where the game sets `perfOverlay`), then
            `const GpuTimings* const* slot = registry.ctx().find<const GpuTimings*>();` and use it only where
            `slot != nullptr && (*slot)->valid` (the context holds the POINTER, as it does for `RenderSystem::Stats`, so `find`
            gives a pointer to it: Magic Portals' `game/MagicPortalsLayer.cpp:11542` reads the Stats pointer the same way). For labels
            in a capture or perf-diagnostic build: `manifest.debugLabels = true;`. If a game does set `gpuTimers`, the sample line
            in `docs/android.md` of Magic Portals gains the `, gpu ...` segment and should be updated.
Fallout:    None for either game with the options off: no picture, hash or log line moves. Engine suites that moved: `test_gpupass`
            (three new cases: the timers, the labels, and the nesting of the label regions), `test_device` (one), `test_gameruntime`
            (two), `test_launchoptions` (one), `test_speed` (the ring and the tick conversion).
Migrator:   none
Switch:     Leave `gpuTimers` and `debugLabels` false, which is the default.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb): every target builds with no warning; each new test failed or
            did not compile before the change (`test_gpupass` and `test_device` had no `GpuTimersActive`, `SetDebugLabels` or
            `DebugLabels`; the perf-line test had no GPU fields; the flag test had no `gpuTimers`). `test_gpupass` (446 checks plain, 447
            with the variable) and `test_device` (75) pass plain and with `SUPERSONIC_TEST_DEBUG_LABELS=1`: the timers read the frame two before, the
            zones finite and not negative with the total the sum of the five, the frame numbers consecutive; a labelled frame draws
            the same pixels; every label region is closed when it should be (counted through the label functions, because the
            validation layers do not call an unclosed region an error: a mutant that closes the scene's region late fails the
            case, `0 1 1` where `0 0 0` is expected). In the validation tree (the layers proven loaded) both device suites
            report 0 errors, plain and with `VK_LAYER_VALIDATE_SYNC=1`, and the engine with `--gpu-timers --debug-labels` exits 0
            printing `[Engine] Clean exit with validation active.` and a six-row `[Gpu]` block over 28 of 30 frames, plain and with
            synchronization validation. Pictures: `tools/fixtures.py check` with the flags off matches F13's recorded md5 for all
            eleven pictures on this device, and `tools/fixtures.py diff` of the engine against itself with `--gpu-timers
            --debug-labels` is identical for all eleven. Values on lavapipe are a software rasteriser's time and mean nothing about
            a GPU. At the tip of S28 (the documents after this commit change no code): the replay round trip on `MainScene` reproduces
            180 of 180 ticks and catches a corrupted checkpoint at tick 180; `test_determinism` (186 checks) holds its pins
            unedited; the eleven suites S28 touched pass under ASan and UBSan (`test_device` and `test_gpupass` report only Mesa's
            112 bytes in 2 indirect allocations, which the unmodified base commit shows too). Not run: a real GPU, a RenderDoc or
            Nsight capture (the labels' purpose), a phone, MSVC, the games' suites. Review fix pass (5b9267d; what ran after the
            lines above): `test_gameruntime` holds the readout's GPU line to 56 characters at 25, 123, 99.96 and 999 ms (6 of
            its checks failed first, with the earlier wording); `test_device` (75) and `test_gpupass` (446, 447 with the
            variable) pass, and `tools/check.sh device`, which now also runs the device suites with
            `SUPERSONIC_TEST_DEBUG_LABELS=1` (labels with no validation layers), passes; `tools/check.sh validation` as a whole
            step passes at that tip (exit 0, its controls held); the four suites touched pass under ASan and UBSan with only
            Mesa's 112 bytes in 2 indirect allocations in `test_device` and `test_gpupass`. What the validation layers prove
            about the labels is the layers' loading, no end without its begin, and every timestamp query reset before it is
            written; that every region nests is `test_gpupass`'s counting. Not run: a real GPU (whether the acquire wait lands
            in a zone is its to show: `src/renderer/GpuTimer.hpp`).

### The speed suite: four fixed scenes counted exactly, `speed_bench`, `tools/speed.py` and `tools/check.sh speed`    745c71b    28 November 2026
Level:      Build (additive: one benchmark target, one Python tool, one check step), Compile (additive: three headers under `tests/`)
Changed:    A smoke alarm for performance, in which counts are asserted and milliseconds are recorded. `tests/SpeedScenes.hpp`
            builds four scenes from a fixed seed (10,000 cubes; 1,000 physics bodies standing in 250 stacks of four on a floor
            slab; 300 `bender.gltf` characters; a 2D level of 2,048 blended lit sprites with 48 `Light2DComponent`s and, in
            process only, 64 shadow strips); `test_speed` steps each for its own number of frames with no Vulkan and holds the
            last frame's `SimCounts`, and the flows summed over the run, EXACTLY to the `cpu` section of
            `tools/speed/counts.json`, and in an optimised build without a sanitizer holds the allocations per physics step,
            transform pass and pose evaluation to a ceiling (the recorded number x 1.10 + 8) keyed by toolchain id
            (`tests/AllocationCounter.hpp` replaces the global `operator new` in `test_speed` and `speed_bench` only; every other
            build prints "not counted" and asserts nothing). `SUPERSONIC_BUILD_BENCHMARKS` also builds `speed_bench`
            (`--write-scenes`, `--print-cpu-counts`, `--print-allocations`, and a timing table with a checksum). `tools/speed.py`
            (`run`, `check`, `record`, `selftest`; standard library, Python 3.8 or newer) runs the engine as a packaged game on
            each scene (`--hidden --fixed-step --frames 300 --window 1280x720 --scene`), holds its `[Counts]` and `[Sim]` blocks
            exactly to the `engine` section of the counts file, and records per-machine milliseconds in
            `tools/speed/baselines/<machine>.json`, only warning when a zone is over 1.25 times its own baseline and over
            0.3 ms more. `tools/check.sh speed` does it on a tree of its own. Python 3 is now an optional development
            dependency of the engine repository (the build and every suite still need none). The counts file records the
            cloud's GCC build; both laptops must reproduce it exactly, which is the first cross-compiler check of the claim that
            a count is a property of the engine and not of the machine.
            The scenes draw their random numbers one statement at a time (`Seeded::Vec3` takes three in a stated order): the first
            version took two inside one argument list, which GCC and Clang evaluate in opposite orders, so the layout of
            `bodies_1k`, and every count after it, was what GCC happened to do (found by review, below).
Affects:    Penumbra (clone d4725ea) and Magic Portals (clone a010145): not used. Searched each clone, outside `engine/`, for
            `SUPERSONIC_BUILD_BENCHMARKS`, `supersonic_add_benchmark`, `speed_bench`, `SpeedScenes`, `SpeedCounts`,
            `AllocationCounter`, `tools/speed` and `test_speed`: 0 files each (Penumbra's one `operator new` is in its vendored
            tinyxml), and no file named like any of the new headers (`SpeedScenes.hpp`, `SpeedCounts.hpp`,
            `AllocationCounter.hpp`, `SimCounts.hpp`, `RunReport.*`, `GpuTimings.hpp`) exists in either. A game that builds the
            engine as a subproject gets none of it by default (benchmarks and the engine's own suites default OFF there); the
            three headers are on the include path of `Supersonic::TestHarness` (the `tests/` directory) as the harness's own
            always was, and a game's suites may include `SpeedScenes.hpp` to reuse the builders.
To do:      Nothing. To reuse the scenes, link `Supersonic::TestHarness` and include `SpeedScenes.hpp`; the builders read
            `assets/models/bender.gltf` from the working directory for the character scene.
Fallout:    None: no result of any system changes and no file either game reads changes. Engine suite added (`test_speed`; 70
            suites). A RECORDED VALUE MOVED in the review fix pass, and why: `bodies_1k`'s two sideways nudges of each body were
            drawn inside one argument list, which GCC evaluates right to left and Clang left to right, so the x and z jitters were
            swapped between them and the counts file held GCC's layout (`test_speed` built with clang++ 18 against the same
            engine library failed 7 of its checks against the file; the colour draws had the same flaw and moved no count).
            The draws are now in a stated order (x then z, red then green then blue) and the file was re-recorded, old to new.
            `cpu`, last frame: awakeBodies 992 to 996, sleepingBodies 8 to 4, broadphasePairs 3498 to 3541, contactPoints 3914
            to 3822; summed over the 300 frames: broadphasePairs 676292 to 690721, contactPoints 1036684 to 1039916. `engine`,
            `bodies_1k`, median (worst) of a `--frames 300` run on lavapipe: `Shadow casters` 1512 (1515) to 1514 (1516), `Shadow
            culled` 1491 to 1489, `Awake bodies` 997 to 999, `Sleeping bodies` 3 (13) to 1 (4), `Broadphase pairs` 2382 (3537) to
            2458 (3592), `Contact points` 3631 (3916) to 3602 (3910). `cubes_10k`, `characters_300` and `lit2d` did not move, nor
            did an allocation ceiling. Nothing a game reads: neither game includes `tests/SpeedScenes.hpp`.
Migrator:   none
Switch:     Leave `SUPERSONIC_BUILD_BENCHMARKS` OFF (its default) and do not run `tools/check.sh speed`.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb): `test_speed` passes (305 checks in Release in 1.3 s; 293 under
            ASan and UBSan in 24 s, allocations not counted there), failing first (the counts file did not exist: 3 failures),
            and the counts file and the allocation ceiling each fail when one number is moved by one (checked by hand against a
            copy of the file); `tools/speed.py selftest` (108 checks) and eleven mutants of the tool, each caught, the one control
            not; `tools/speed.py check` on the four scenes at 300 frames reproduces the `engine` section exactly in a second,
            independent run (3 minutes 5 seconds), and so does `tools/check.sh speed` in the tree of its own that it builds (no
            suites, no script plugin: its selftest with the real-engine leg, then the check), and a fourth run at the tip against
            the re-recorded baseline. `bodies_1k` is a floor SLAB and not the card's ground plane: the plane has no
            friction, a box on it slides for ever and none of 24 bodies fell asleep in 600 frames. Not run: MSVC (the Debug leg skips
            the two heavy scenes with a printed reason), a real GPU, the laptops' baselines, the games' suites.
            Review fix pass (5834686; what ran after the lines above): `test_speed` is 466 checks in Release and 452 under ASan and
            UBSan, failing first (the draw-order case, 4 checks) and mutation-checked (every lamp disabled, and a counter that
            counts nothing, each passed the old suite and each fails the new one); a build of it with clang++ 18 against the same
            (GCC) engine library holds the same counts file, which the first recording did not; `tools/speed.py selftest` is
            112 checks without the engine and 117 with, and fifteen mutants of the tool are each caught (the four new ones: a `check` that
            skips `cubes_10k`, one that skips `characters_300`, one that compares every scene with `lit2d`'s entry, and one that
            no longer says a file lists a scene it did not run); `tools/check.sh speed` passes at the tip (the engine section re-recorded and
            reproduced exactly). Not run: the Clang build of the ENGINE, MSVC, a real GPU.

### Performance counts: `SimCounts` in the context, a `[Sim]` block and a `Dropped draws` row in every `--frames` run, and the run's report as pure functions    38a2595    28 November 2026
Level:      Behaviour (additive: the stdout of a `--frames` run), Compile (additive: new headers and symbols)
Changed:    The simulation's systems now say what they did, in quantities, when somebody asked. `SimCounts`
            (`core/SimCounts.hpp`) is a plain struct in the registry's context; `PhysicsSystem::Update`,
            `TransformSystem::UpdateWorldTransforms`, `AnimationSystem::Advance` and `EvaluatePoses`,
            `ParticleSystem::Update` and `ScriptEngine::Update` fill it only when it is there (one context lookup each, nothing
            when it is absent), at the point each number becomes known. Eight fields are gauges, assigned by each call (colliders
            and how many are static, kinematic, awake and asleep, joints, particle emitters, particles live); nine are flows,
            added to by each call (physics steps, broad-phase pairs, contact points, trigger overlaps, transform passes and
            matrices composed, animators advanced, poses evaluated, scripts run); `Reset()` clears both. `SupersonicApp`
            puts one in the context for a `--frames` run and for the editor (a shipped game that asked for neither pays
            nothing), resets it once per frame where the finished frame's sample is taken, and a `--frames` run now prints
            it as a `[Sim]` block directly after `[Counts]`, in the same median-and-worst form. `[Counts]` gains a
            `Dropped draws` row, LAST, for `RenderSystem::Stats::dropped` (the draws the renderer refused because an instance
            buffer was full, which was counted since planning was split out and never printed); like every row it is left out
            when it was zero all run, which is the normal case. The text of the `[Profiler]`, `[Counts]` and `[Sim]` blocks
            (and the `[Gpu]` block a later entry adds) is made by pure functions in `core/RunReport.hpp`, which
            `SupersonicApp::Run` calls; the wording of the two old blocks is exactly what it was (checked against a run of
            `MainScene` before and after: same rows, same order, same numbers in `[Counts]`). The editor's Statistics panel
            shows the last physics step's bodies by kind, pairs, contact points and joints. Nothing enters `StateHash` or the
            replay format, and a run is bit for bit the run it was with `SimCounts` present or absent (`test_speed` pins 120
            physics steps both ways).
Affects:    Penumbra (clone d4725ea, engine pin 1a05128): not used. Searched `game/`, `tests/`, `tools/` for `SimCounts`,
            `RunReport`, `RenderSystem::Stats` (0 files; the only hit is its `docs/spec/40-engine-capabilities.md`),
            `Profiler`, `ProfileZone`, `SUPERSONIC_PROFILE` and `FormatPerfLine` (0 files), and for the strings `[Counts]` and
            `[Profiler]` (0 files, so nothing parses the run's stdout); it calls none of the systems that fill the counts
            (`PhysicsSystem::Update`, `UpdateWorldTransforms`, `AnimationSystem`, `ParticleSystem::Update`,
            `ScriptEngine::Update`: 0 files in `game/` and `tests/`). Magic Portals (clone a010145, engine pin 1fc77be):
            reads `RenderSystem::Stats` from the context at `game/MagicPortalsLayer.cpp:11542-11544`; fields are only
            read, none is added to the struct here, so it compiles and behaves as before. It calls `PhysicsSystem::Update` at
            54 lines in 22 files of `game/` and `tests/` (comments excluded) and `TransformSystem::UpdateWorldTransforms` from
            its tests (`tests/test_mp_layer.cpp:6024`, `:6467`, `tests/test_mp_routes.cpp:692`); no signature changed, and with no
            `SimCounts` in the context they write nothing. Neither game parses `[Sim]` (it is new) or `Dropped draws` (0 files).
To do:      Nothing. To read the counts from a game or a test, put one in the context
            (`registry.ctx().emplace<SimCounts>()`) and `Reset()` it at your own frame boundary; `tests/SpeedScenes.hpp` and
            `tools/speed.py` (a later entry) build on it.
Fallout:    None expected for either game: no suite of either reads the `--frames` stdout, and no result of any system
            changes. Engine suite added: `test_speed` (the count of suites is 70).
Migrator:   none
Switch:     Do not put a `SimCounts` in the context: no system writes one. `SupersonicApp` puts one in only for `--frames` and
            the editor.
Verified:   Cloud (GCC 13.3, Release, WERROR): `test_speed` passes (81 checks), failing first (28 of its checks failed with
            every count zero before the systems wrote them, and the report suite did not compile before `RunReport`
            existed); the `MainScene` run (`--hidden --fixed-step --frames 60 --window 1280x720 --scene`, as the editor) prints
            the same `[Profiler]` rows and the same `[Counts]` values as the run before the change and the new `[Sim]` block
            (`Colliders: 4`, `Transform passes: 2`, `Transforms resolved: 30`, `Scripts run: 1`); `physics_bench`
            checksums before and after: `d4249878ec95c880`, `cbcced82187a528c`, `1742f35dae6322aa` (unchanged). Not run: MSVC,
            a real GPU, the games' suites.
### S8 fix pass: a recording keeps the seed a game claimed and not the root it derived from it, `Range` loses a clamp that could not fire, the hash's fold order and three missing checks are pinned    ca6d21b    28 November 2026
Level:      Behaviour (a game that derives its root from a claimed seed now replays: the recording keeps the claim; `ClaimRunSeed` after the first claim, or under a pin, returns the claim and not
            the root; a `Range` over a span past `FLT_MAX`, a precondition violation, gives an infinity and not `hi`), Compile (additive: `RandomService::ClaimedSeed()`), Data
            (`RandomService::ToBytes` gains the claimed seed, 8 bytes, which nothing has saved yet; `assets/scenes/RandomWalk.scene` is re-saved in the engine writer's number format, the same values),
            Build (`test_random` runs from the repository root; `tools/random_ref.py --check` compares each file's set of blocks with the set it must carry; `tools/check.sh docs` tries `python` after
            `python3` and says NOT CHECKED when there is neither)
Changed:    Three independent reviews of S8 (`81c3c7c..86723a7`) found these; each was checked against the code before it was fixed. (1) THE SEED A RECORDING KEEPS. The recorder copied the root in force
            on the first tick. A game that claims a seed in `OnAttach` and derives its level's root from it (`Reseed(f(claim))`, the use `Reseed` is documented for) therefore recorded the DERIVED root; the
            replay pinned that number, the game's `ClaimRunSeed(entropy)` was handed it back, and the game derived `f(f(claim))`: another run from the first checkpoint after a draw
            (`test_replay`: three checks failed before the change, the recording's seed was the root and the replay diverged at tick 60). The service now keeps the claim apart from the root
            (`RandomService::ClaimedSeed()`, set by a claim and by a pin, in `ToBytes`, not in the state hash), the recorder copies it, and `ClaimRunSeed` returns it after a second claim or under a pin.
            For a game that never reseeds the two numbers are one and nothing differs. The capture is also taken once, while the recording has no tick, and not whenever `tick == 0`: a scene load starts the
            clock over, so a second level was a second tick 0 in the same recording. `tools/verify-seed-probe.sh`'s layer now derives its root from its claim, so it fails for a recorder that keeps the
            root (shown: the probe stops at step 1, the file's seed is not the one the layer was given). (2) `Range` HAD A CLAMP THAT COULD NOT FIRE. `value > hi ? hi : value` was written for a sum that
            rounds above `hi`; for a finite span it cannot (`s = fl(hi - lo)` is at most `(hi - lo) + ulp(s)/2`, the largest `Unit()` is `1 - 2^-24` so `fl(u * s)` is at most `s - ulp(s)/2`; 59.6 million
            random finite pairs, a reviewer's 164 million, and `test_random`'s 400,000 at the highest draw found no overshoot), and nothing tested it. It is gone; no value of a finite span moves (the
            golden `range` rows are unchanged). What moves is a span past `FLT_MAX`, which the header already called a precondition violation: it returned `hi`, and now returns what IEEE gives (an
            infinity, or a NaN on a draw of exactly 0, whose payload the hardware picks: x86 and ARM differ, so "the same on every machine" now says "but for the payload of a NaN"). (3) THE HASH'S FOLD
            ORDER was documented as a contract and tested by nothing: moving the random block before the hold, between the hold and the events, or the events before the hold passed every suite.
            `test_determinism` now pins the hash of one small world with a hold, a pending event and a stream together (13354133636452122143 on GCC 13.3), and each of the three swaps fails it and
            only it. (4) THREE MISSING CHECKS, each shown by a mutation to be one the suites passed without: `PinRunSeed` drops every stream; a scene with no `Simulation` block still restarts them (the reset
            sits outside that key's `Has()` check on purpose); and a Stop then Play restarts an engine emitter through the scene load, in one registry (the earlier case used two fresh ones and would have
            passed if `spawnCount` survived a Stop). The new check that `RandomWalk.scene` loads and re-saves to its own bytes FAILED the first time it ran: the shipped file was hand-written with `2.400` and `0.000`
            where the writer writes `2.4` and `0`; it is re-saved, the loaded floats are the same bits, and the pinned replay still gives `f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`.
            (5) THE GOLDEN GATE COULD NOT FAIL. `random_ref.py --check` collected the blocks it found and never read them, so a test file whose `// BEGIN GOLDEN` markers were renamed, or which had none, passed
            (exit 0; shown); it now knows which file each block lives in and fails on a missing or a stray one (exit 1; shown). `tools/check.sh docs` ended "the golden tables agree" even when it had no Python to
            compare with; it now says NOT CHECKED and leaves the clause out. (6) NOT CHANGED, and recorded as open: a stream is never dropped when its entity is destroyed (ids are never reused), so a
            game that spawns and destroys entities that draw per entity, or builds stream names from a counter, grows the hash fold and `ToBytes` with the run. It is documented where a game reads it (the
            header, the ABI comment, ARCHITECTURE 8c); dropping them would be a deterministic engine rule that changes the hash of every run that destroys an entity, a decision for the owner. Also
            corrected, all wording: an orphaned test comment, a sentence of ARCHITECTURE 8e that lost its antecedent, a stale "provisional until the test has run", the AGENTS recording section (which did
            not mention the seed line), a "shared RNG" sentence of section 8, "Clang 18 compiles" in README and ARCHITECTURE (it builds and passes every ctest entry), the handoff's L6/L7 reference and its
            L6 commands, and this ledger's "0 files" for `rng` (it is a whole word in nine files of the two games, as a parameter or local name, never a plugin context member) and its advice to guard `ctx->rng`
            with `host->apiMinor` (a 14.3 plugin is refused by a 14.2 engine before any of its code runs).
Affects:    Penumbra (pin 1a05128, HEAD d4725ea) and Magic Portals (pin 1fc77be, HEAD a010145): none. Neither uses the random service, the recorder's seed or the engine's `ToBytes` (searched
            `RandomService`, `RandomStream`, `ClaimRunSeed`, `ClaimedSeed`, `CaptureRunSeed`, `PinRunSeed`, `InputRecording`, `SRN1` and `RandomWalk` in `game/`, `tests/`, `CMakeLists.txt`, `cmake/` and
            `tools/` of both clones: 0 files; `ToBytes` and `FromBytes` as whole words: 0 files), and no replay either records carries a seed line.
To do:      Nothing for either game. A game that wants a different run each time and derives its levels from the claim now needs nothing special: claim once in `OnAttach`, derive from the number it is given
            back, and the recording replays. A game that keeps `ToBytes` output from a build between `280bb4f` and this commit has none (nothing called it); the format's magic is unchanged because no release
            carried the old one.
Fallout:    None for either game. No engine hash, checkpoint, `kCanonical`, soak constant or golden `range` row moves; the one golden that moves is the bytes row (`kBytesHex`), because the format gained 8
            bytes: old `53524e310500000000000000010200000000000000f8201448bf...` (root 5, flags 1, count 2) and new `53524e3105000000000000000500000000000000010200000000000000f8201448bf...` (root 5,
            claimed seed 5, flags 1, count 2), regenerated by `tools/random_ref.py --write`, not edited. Suites that gain cases: `test_random` (464 to 503 checks), `test_replay` (372 to 377),
            `test_particles` (40 to 50), `test_determinism` (239 to 242).
Migrator:   none
Switch:     None needed: a game that never reseeds sees no difference, and the clamp only ever differed for a span a caller must not pass.
Verified:   cloud only, Release with `-Werror`, `SUPERSONIC_REQUIRE_DEVICE=1` on lavapipe (`test_device` ran): on GCC 13.3 and on Clang 18.1.3 (libstdc++) every target builds with no warning and all 74
            ctest entries pass with the same counts (`test_random` 503, `test_particles` 50, `test_determinism` 242, `test_replay` 377, `test_scripts` 87, `test_scriptabi` 491, `test_detmath` 35), so the
            new fold-order pin and the regenerated bytes row agree on a second compiler; `tools/check.sh docs` (and, with no Python on PATH, its NOT CHECKED line); on GCC `tools/verify-replay.sh` pinned on
            `MainScene` (180 of 180), `TimeStutter` (105 of 105) and `RandomWalk` (180 of 180, with the normalised scene), each catching its corrupted checkpoint, `verify-replay-stall.sh`,
            `verify-hold-probe.sh` and `verify-seed-probe.sh` (130 of 130, both controls fail at tick 0); on Clang the `MainScene` and `RandomWalk` replays and the seed probe; and, for the particle entry
            below that argued from it, `tools/verify-frames.sh` on `AllPasses` (the same picture and counts twice, a later frame differs). Failing first: `test_replay` failed three checks on the old code and `test_random` did
            not compile (no `ClaimedSeed`); the other new checks were shown by a mutation, each reverted: the three reorders of the fold (the new `test_determinism` case fails, and no other suite did),
            `PinRunSeed` without its clear (2 checks), the reset inside the `Simulation` `Has()` (1), `spawnCount = 5` after a scene load (3), `Unit()` able to reach 1.0 (49,135 of the pairs overshoot `hi`), and
            the recorder keeping the root again (the seed probe stops at step 1). The golden gate: with every `// BEGIN GOLDEN` marker renamed and an empty second file the old `random_ref.py --check` exited
            0 and the new one exits 1, naming each missing block. Not run: MSVC, a second CPU, libc++, arm64, macOS, Android, both games' suites, `tools/check.sh frames` and `asan` as whole steps
            (the S8 handoff).

### Random numbers, the run seed and the particles (S8), in one place: what a game does and what moves    280bb4f, 03fe194    28 November 2026
Level:      Compile (additive), Behaviour (the two engine scenes with an emitter render another fountain; a registry whose service has a stream hashes differently from one without),
            Data (an optional `seed` line in a replay file, version 3), Build (one test executable, one generator script, one scene, two probes)
Changed:    The engine has random numbers that are the same on every machine, and what follows from them, one entry each: `RandomService` (named, optionally salted streams on one
            integer generator; in the state hash once one is drawn from; restarted by a scene load; a claimed run seed that travels with a recording), the engine's particles drawing a
            stateless keyed sequence instead of a process-static `std::mt19937`, and script ABI 14.3 (`ctx->rng`). The property all of it serves: what the simulation draws is a function of the
            run's seed, the stream's name and salt and the draw's number, and of nothing else - not the platform, the standard library, the frame rate, the order a refactor creates things in
            or how many scenes the process has loaded - so a run reproduces itself and a replay can carry the seed that made it. At the defaults nothing moves: `MainScene` records
            `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after, `kCanonical` is 9336017844395371136, both recorded trails and the id-seeded
            912080616527429447 are untouched, and no scene or recording changes a byte. What moves: `test_scripts`' pin of the minor (2 to 3) and `test_scriptabi`'s table of blocks (a row for
            14.3), and the emitter pixels of `MainScene` and `AllPasses`. Conditions the shorthand hides. A SCENE LOAD DROPS EVERY STREAM (and keeps the root seed and the claim): a game that wants
            a stream to continue across a level change keeps the numbers it needs itself, or saves the service (`ToBytes`, `FromBytes`: for a save-game or a rollback, S20 and S26), and
            Stop then Play draws what the first Play drew, which is the point. A SHARED STREAM FOLLOWS THE ORDER ITS CALLERS RUN IN, which is the registry's view order and a property of how components
            were added and removed: use a per-entity stream (`Stream(name, RandomService::EntitySalt(registry, entity))`, or `perEntity = 1` from a script) for anything that belongs to one entity,
            and a shared one only where every draw is interchangeable. THE PER-ENTITY SALT IS THE ENTITY'S STABLE ID, its slot when it has none, never its handle: number an entity
            (`EntityIds::AssignIfInUse`) before its first draw if its stream must survive an undo or a Stop after a run that churned entities (a scripted entity is numbered when it is handed to its
            script, so scripts need do nothing). `ClaimRunSeed` is for `OnAttach`, once, before anything draws, and the game uses the number it is GIVEN BACK (a pinned replay seed, a second claim or an
            existing stream make it a logged no-op); `Reseed` is for a game that reseeds from simulation state or derives each level's root from its claim, because the recording keeps the seed
            CLAIMED before the first tick (`RandomService::ClaimedSeed`, which is not the root once a game has reseeded: see the S8 fix pass entry above). Draws belong to the
            tick and to its thread: never from a `JobSystem` job. The hash folds a service from its first stream on, not before, so a game that makes a service and never draws is unchanged, and
            one that starts drawing changes its own hash from the first draw. A recording of a run that claimed a seed is version 3; one that did not is the version 2 file it always was. The
            engine's own particles never create a service, so they cannot move a hash, and they read the root seed if a game made one.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): none. Neither uses the random service, the engine's emitters or its particle system, the replay or the plugin ABI (the searches
            are in the three entries below, HEADs d4725ea and a010145), neither defines a name this adds, and neither's picture moves. Both keep their own generators (Penumbra's
            `Penumbra::Eth::Random`, whose sequence is part of its goldens; Magic Portals' `std::mt19937` behind `std::uniform_real_distribution`, which is library-defined, so its sparkles
            differ between its five platforms today: moving it onto `RandomService` would move every sparkle and the md5 picture baselines, so it is not recommended).
To do:      Nothing for either game; build both against the new engine and run each game's own suite once (see Verified). To adopt later: a stream per entity for anything random that belongs to
            one, `ClaimRunSeed` in `OnAttach` for a different run each time, `perEntity = 1` from a script. A game that stores a screenshot of a scene with an engine emitter re-records it.
Fallout:    None expected for either game: no hash, replay, golden, picture or route moves. Engine suites that gain cases: the new `test_random` (464 checks), `test_particles`, `test_determinism`
            (the guard, the fold's independence from the world hold's, and the physics-free soak), `test_replay` (the `seed` line, the versions, a run that carries its seed), `test_scripts` and
            `test_scriptabi` (the 14.3 pins and the block), with `test_serialize`, `test_undo`, `test_hierarchy`, `test_hotreload` and `test_gameruntime` run unedited. That must not move:
            `test_determinism`'s pins (`kCanonical`, the trails, 912080616527429447).
Migrator:   none
Switch:     Do not ask for a stream, and nothing above is reached: a registry without one hashes as it always did. For the particles there is no switch (the old sequence was a defect).
Verified:   see the three entries below, which carry the detail: all 74 ctest entries on GCC 13.3 and on Clang 18.1.3 (libstdc++, glibc 2.39), `tools/check.sh docs`, the replay of `MainScene`,
            `TimeStutter`, `SignalDemo` and `RandomWalk` pinned to their checkpoints on both compilers' engines, `tools/verify-seed-probe.sh`, `tools/verify-hold-probe.sh`, ASan, UBSan and LSan over the
            21 suites S8 touches or builds on (RelWithDebInfo, the existing `build-check/asan`; `tools/check.sh asan` itself was not run), and eight mutations (the state-hash term disabled, a handle-salted stream, `Below` without its rejection loop, `Chance` with `<=`, the per-entity flag ignored, the ABI salt taken from the token, the recorder's seed capture removed, the replayer's pin removed), each failing the case that pins it. Not run: MSVC, a second CPU, libc++, arm64, macOS, Android, the PowerShell twin of the seed probe, both games' suites (the
            handoff, [2026-11-28-s8-local-handoff.md](docs/planning/2026-11-28-s8-local-handoff.md), and the legs record, [2026-11-28-measured-determinism-legs.md](docs/planning/2026-11-28-measured-determinism-legs.md)).

### Script ABI 14.3: the random block, and a replay seed probe through the real app (S8, step 7)    03fe194    28 November 2026
Level:      Compile (additive: the script ABI's minor goes from 2 to 3 and the context gains a pointer; `ScriptEngine::Blocks::rng`, `ScriptEngine::RandomBinding`, and
            `MakeBlocks` takes an optional second argument), Behaviour (the sample plugin has a new script, and `tools/check.sh replay` pins and runs it), Build (`assets/scenes/RandomWalk.scene`,
            `tools/verify-seed-probe.sh`, a seed probe in the test-only host `tests/replay_stall_host.cpp`)
Changed:    The script plugin ABI is 14.3. `SupersonicScriptContext` gains `rng`, a `SupersonicScriptRandom` block of FOUR draws and the opaque (5 pointers; the context goes from 136 to
            144 bytes on a 64-bit build): `unit(opaque, stream, perEntity)`, `range(opaque, stream, perEntity, lo, hi)`, `intRange(..., lo, hi)` and `chance(..., probability)`, each over a NAMED stream
            of the engine's `RandomService` (the member is `rng` and not `random`, which would shadow `random()` in a plugin that includes `<stdlib.h>`). `perEntity == 0` draws the one stream of that
            name, shared by everybody that names it; `perEntity != 0` draws the stream of THE ENTITY BEING UPDATED, which the ENGINE keys by that entity's stable id, so a script never passes a salt and
            never sees a handle and cannot make the mistake that would key a stream by something a scene load changes (`ctx->entityId` is a token, id plus scene generation, and a salt taken from it would
            make a script's numbers depend on how many scenes the process had loaded: `test_scriptabi` loads a scene once in one registry and three times in another and requires the same numbers, and
            mutating the salt to the token or to nothing fails it). The semantics are the stream's (see the entry below): `unit` in [0, 1) on the 2^-24 grid, `range` closed and either way round (and nothing
            drawn when `lo == hi`), `intRange` inclusive and unbiased over the whole of `int`, `chance` exactly one draw whatever the probability. The `opaque` of this block is NOT the registry: it is a
            small binding the engine builds per scripted entity beside the other blocks (`ScriptEngine::RandomBinding`, on the stack for the call), and a block made by `MakeBlocks(registry)` with none
            answers 0 to every draw and invents no service. Every draw moves a stream and every stream is in the state hash from its first draw, so a script that draws in another order than in the recording
            changes the hash at the next checkpoint instead of silently diverging. A plugin built against 14.0, 14.1 or 14.2 loads in an engine of 14.3 (it reads a prefix of the context); one built against 14.3
            is refused by an older engine, naming both versions. The table of minors in `ScriptPluginApi.h` is renumbered as the plan's contract says: the physics and world appends (S1, S3, X1, S2) are
            14.4, S5 and S6's world appends 14.5, the audio block 14.6, the input and UI appends 14.7, the globals and save requests 14.8. The sample plugin gains `RandomWalkScript` (six walkers, each
            drawing three numbers a tick from its OWN stream, so a walker's place in its stream is its tick count) and `assets/scenes/RandomWalk.scene`, which `tools/check.sh replay` records, replays and
            corrupts through the real app and the real plugin, pinned to `f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823` at ticks 0, 60, 120 and 180 (GCC 13.3, Linux x64; checkpoint 0 is
            before any draw). Last, the app's two seed lines (the recorder's capture on the first tick and the replayer's pin before any layer attaches) are run for real by `tools/verify-seed-probe.sh`
            through the test-only host (`SUPERSONIC_SEED_PROBE=1`: a layer that claims a seed from the steady clock in `OnAttach`, derives its root from the number it is given back (from the fix pass; before it used the number itself), places an entity by that root, and draws one number a
            tick): the recording carries a version 3 file with the seed line, the replay's layer asks for other entropy and is given the recorded seed back and reproduces 130 of 130 ticks, and the two controls
            (the same file with its seed line removed, and with another seed) fail at tick 0. `tools/check.sh replay` runs it; removing the capture, or the pin, fails it (both mutated and shown).
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): no use of the plugin ABI (searched `SupersonicScript`, `SUPERSONIC_SCRIPT`, `ScriptPluginApi`, `ScriptRegistry`, `ScriptComponent`,
            `HotReload`, `GameScripts` in `game/`, `tests/`, `CMakeLists.txt`, `cmake/` and `tools/` of both clones, HEADs d4725ea and a010145: none), so nothing to rebuild, and neither draws from the engine's
            random service (see the entry below). The block's name does not collide with anything either game defines (`SupersonicScriptRandom`: 0 files; `rng` is a whole word in 9 files, as a parameter or local variable of the game's own generator (Penumbra `game/eth/Particles.*` and three particle and scenario tests, Magic Portals four `tests/test_mp_*` files) and never as a member of a plugin's context, which neither game has).
To do:      A game that ships a script plugin rebuilds it against 14.3 only if it wants the random block (a 14.0 to 14.2 plugin keeps loading). A plugin author who wants a number the simulation depends on takes
            it from `ctx->rng` and from nowhere else (`rand()`, `std::mt19937` behind a standard distribution, a clock and an address differ between machines and a replay cannot supply them), draws
            per-entity numbers with `perEntity = 1`, and reserves the shared stream for draws that are interchangeable (a shared stream follows the order the scripts run in, which is the order their components
            were added in and differs between a live world and one restored from a file). A plugin built against the 14.3 header exports minor 3 and is refused by a 14.2 engine before any of its code runs, so
            `ctx->rng` cannot be made optional with a `host->apiMinor` check: a plugin that must load in an older engine is built against the older header and does not draw, and `host->apiMinor` reports
            the engine's minor, which is never below the plugin's.
Fallout:    None for either game. `test_scripts` (the minor pin 2 to 3 and the new block's size pin) and `test_scriptabi` (a row for 14.3 in the table of blocks, the new block's frozen offsets, the context's
            offset and size, the gate's two new cases) move, as every minor moves them; no engine hash, replay, golden or picture moves: `MainScene` still records `4b4f6070b2b09b25 d6a63d7ced40b341
            a2a03d74d31e2069 146038be260a03e0`, `kCanonical` is 9336017844395371136, `TimeStutter` and `SignalDemo` record what they recorded.
Migrator:   none
Switch:     Do not call the block; a plugin that never reads `ctx->rng` is unchanged.
Verified:   cloud only, GCC 13.3, Release with `-Werror`, `GameScripts` included (built with `-Werror=conversion`): `test_scripts` 87 checks (79 before), `test_scriptabi` 491 (437), `test_determinism` 239,
            `test_hotreload` 50, `test_events` 246, `test_lookup` 151, `test_timecontrol` 1011; the real app and the real plugin: `tools/verify-replay.sh` on `RandomWalk` (180 of 180, corrupted checkpoint caught
            at tick 180, two recordings of the same run byte for byte equal) and `tools/verify-seed-probe.sh` (reproduces 130 of 130; both controls fail at tick 0). Failing first: `test_scripts` and
            `test_scriptabi` did not compile before (no `SupersonicScriptRandom`, `ctx->rng` or `RandomBinding`). Mutations, each caught: `perEntity` ignored (8 more checks of `test_scriptabi` fail than
            its baseline, 1 of `test_scripts`, 20 of `test_determinism`), the salt taken from the token (the same), the seed capture removed from the recorder and the pin removed from the replayer (the probe
            fails at step 1 and step 2). Run `test_scriptabi` from the repository root: it reads the header. Not run: MSVC, a second CPU, the PowerShell twin of `verify-replay` on `RandomWalk`, both games' suites.

### Engine particle emitters throw the same fountain on every run, every Play, every frame rate and every standard library (S8, step 6)    280bb4f    28 November 2026
Level:      Behaviour (every engine emitter's particles are different ones from before, so a picture that shows one moves), Compile (additive: `ParticleEmitterComponent::spawnCount`,
            `ParticleSystem::InitialVelocity`)
Changed:    The particle system drew from a function-static `std::mt19937{12345}` behind a `std::uniform_real_distribution<float>`, three draws per spawned particle, shared by every emitter
            in the process and never reseeded. So a second Play, a second scene or a second test in one process continued where the first stopped; adding an emitter to a scene changed every
            other emitter's particles; the float it produced was library-defined (libstdc++, libc++ and the MSVC STL may differ); and the three draws were the arguments of one constructor
            call, whose evaluation order C++ leaves unspecified (GCC evaluates right to left, MSVC left to right), so the same generator could put its numbers on different axes on two
            compilers. Now the k-th particle an emitter spawns is born with a velocity that is a stateless function of (the run seed, the emitter's identity, k): three hashes of a key
            (`ParticleSystem::InitialVelocity`, on the engine's SplitMix64 primitive, see the entry below), drawn in the order x, y, z, with the expression the system always used for what to do with
            them (x and z centred on 0 and scaled by `velocityRange`, y in [0.5, 0.5 + range)). The identity is the emitter's stable id when it has one and its slot when it has not, never its
            handle. `ParticleEmitterComponent::spawnCount` (runtime only, like `emitAccumulator`: not persisted, not hashed, no codec or undo entry) counts spawns and restarts at 0 with every scene
            load, which is what fixes "a second Play continues from the first". The root seed is read from the registry's `RandomService` if a game made one (a game that claims a seed gets
            its own fountain too) and is 0 otherwise; the particle system never creates a service, so engine emitters cannot move a state hash. Particles stay per-frame, on the frame's delta,
            and cosmetic and out of the hash: how many have spawned by a given tick depends on the frame rate, which is why they draw statelessly and not from a hashed stream. What you see:
            the two engine scenes that contain an emitter, `MainScene` and `AllPasses`, render a different fountain, in the emitter's pixels only (268 pixels inside a 34 x 97 box, 755 x 389
            picture, lavapipe, `--hidden --frames 120 --fixed-step --window 1280x720`: `MainScene` md5 f640f118318094bd8cd70f81d1b8efa2 to 34cf89ee4bf4c9db0ca2bcaf4abdf0b2, `AllPasses`
            41ace5642f284c38675b8c855374731a to 5f415fbedd39e67fac8de9f114bd7fdb; a same-machine oracle, not a portable golden). To the agent that rendered them both look like a thin stream of small orange sparks beside the sphere; a person has NOT yet judged the picture on either laptop (handoff L5).
Affects:    Penumbra (pin 1a05128): no use of the engine's emitters or its particle system (searched `ParticleEmitterComponent`, `core/ParticleSystem.hpp`, `Supersonic::ParticleSystem`, `emitAccumulator`,
            `spawnCount` in `game/` and `tests/` of the clone, HEAD d4725ea: 0 files; its `ParticleSystemDef` and `game/eth/Particles.*` are the original game's own, and its generator is
            `Penumbra::Eth::Random`). Magic Portals (pin 1fc77be): none (the same terms in HEAD a010145: 0 files; its particles are its own pooled quads, `game/sim/Particles.*`). Neither game's picture
            moves. A game that adds an engine emitter gets a sequence that is its own and stable from the first.
To do:      Nothing. A game that stores a picture of a scene with an engine emitter (a screenshot baseline) re-records it.
Fallout:    None for either game. Engine: `tools/check.sh frames` compares a scene with itself, so it does not move (`tools/verify-frames.sh` on `AllPasses` was run in the fix pass: the same picture twice, and a later frame differs); no hash, replay or checkpoint moves (particles are not in the hash:
            `MainScene` still records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`). The picture baseline of F13's fixture suite (`tests/fixtures/baseline/`) is the one
            place a picture of these two scenes was stored, and it moved with the merge that joined this card to F13: for the llvmpipe device the md5 of `AllPasses` went from `d1901bbf...` to `555f2ff1...`
            and of `MainScene` from `5ed6f146...` to `cc71cc3b...` (1280x720, packaged-game capture), the other nine entries unchanged. `python3 tools/fixtures.py diff`, the engine before the merge
            against the engine after it: `AllPasses` 512 of 921600 pixels, bounding box (488,279)-(509,365), largest channel delta 99; `MainScene` 771 pixels, (465,218)-(528,396), largest delta 88;
            a crop of `MainScene` from each shows orange cubes at other places in the same fountain and nothing else changed. The old engine, run against the old baseline, still matched it.
Migrator:   none
Switch:     None for the sequence: the old one was a defect (it depended on everything the process had done before). A game that wants its own particles keeps its own generator and nothing here touches it.
Verified:   cloud only, GCC 13.3, Release with `-Werror`, with the entry above: `test_particles` 40 checks (5 before). Failing first: the two cases that need only the old API failed on the old code
            (the second run threw other particles than the first, and an emitter's particles changed when a second emitter joined the scene) and the rest did not compile (`InitialVelocity`,
            `spawnCount`). The eight pinned velocities are bit patterns computed by `tools/random_ref.py`, not by the engine. The "before" picture is the same engine linked against the old
            `ParticleSystem.cpp` (the old object first, the new library behind it); the pixel counts above are from that pair. Not run: MSVC, libc++, both laptops' pictures (the draw is CPU-side, so
            they should agree; the look is the check that it is still a fountain, and the handoff asks a person to look).

### RandomService: portable seeded streams, in the state hash once one is drawn from, restarted by a scene load, and a seed that travels with a recording (S8, steps 1 to 5)    280bb4f    28 November 2026
Level:      Compile (additive: `RandomService`, `RandomStream`, `InputRecording::hasSeed`, `seed`, `CaptureRunSeed` and `PinRunSeed`), Behaviour (a registry whose
            context holds a `RandomService` that has a stream hashes differently from one that does not, and a scene load now drops a service's streams), Data (an
            optional `seed` line in a replay file, which makes the file version 3), Build (one test executable, `test_random`; `tools/random_ref.py`; `tools/check.sh docs`
            compares the golden tables with it)
Changed:    The engine has random numbers that are the same numbers on every machine. `RandomService::Get(registry)` returns a service in the registry's context that
            hands out named streams (`Stream("loot")`), optionally salted (`Stream("loot", RandomService::EntitySalt(registry, entity))`, so each entity has a sequence of
            its own that does not depend on how many others draw or in what order). One 64-bit integer generator (SplitMix64) is the whole of it: the conversions are the
            engine's own and exact (`Unit()` is a multiple of 2^-24 in [0, 1), `UnitDouble()` of 2^-53, `Range(a, b)` is closed and takes its bounds either way round,
            `IntRange(lo, hi)` is inclusive, unbiased and works over the whole of `int`, `Chance(p)`, `Shuffle`), and nothing uses libm or `std::uniform_*`, which differ
            between libstdc++, libc++ and the MSVC STL. `tools/random_ref.py` is a transcription in Python that generates the golden tables `test_random` pins, and
            it asserts the generator's published vectors first. Four rules a game meets. (1) A SCENE LOAD DROPS EVERY STREAM and keeps the root seed, as it gives the clock
            a fresh start, so Stop then Play, a level change and a replay's second launch draw the numbers the first did; the service itself lives on in the context.
            (2) THE STATE HASH folds the root seed and every stream's state in, but only once a stream exists, so no hash that exists moves: `kCanonical`
            9336017844395371136, both recorded trails, the id-seeded 912080616527429447 and every checkpoint of `MainScene` (`4b4f6070b2b09b25 d6a63d7ced40b341
            a2a03d74d31e2069 146038be260a03e0`) are untouched. A run that starts drawing changes its own hash from its first draw, and a script that draws in another order
            than in the recording changes it at the next checkpoint instead of silently diverging. (3) THE RUN SEED. The root seed is 0 until something sets it
            (determinism is the default). A game that wants a different run each time says so once, in `OnAttach`, and uses the number it is given back:
            `const uint64_t seed = RandomService::Get(registry).ClaimRunSeed(wantedFromEntropy);` it takes effect only while no stream exists and nothing has claimed or pinned
            a seed; otherwise it changes nothing, says so once and returns the seed the run was claimed with (the root in force when nothing was). `Reseed(seed)` sets the root and drops the streams
            at any time, for a game that reseeds from simulation state or derives a level's root from its claim. (4) A RECORDING CARRIES THE CLAIMED SEED: `--record` writes a `seed <16 hex digits>`
            line when a seed was claimed (the CLAIM, taken once on the first recorded tick, so neither a root derived from it nor a claim made later is recorded) and `--replay` pins it before any layer attaches, so the game's own `ClaimRunSeed` gets the recorded one back. A file with
            a seed line is version 3 (the plan's one union grammar, beside X2's id click keys); a recording that never claimed one is the version 2 file it always was, byte for
            byte (pinned against the output of the writer before this commit), and versions 1 to 3 are read, 4 is refused, and a `seed` line in a version 1 or 2 file is
            refused with its line number. Other things a game can now call: `RandomService::Mix64`, `Hash(key, counter)` (a stateless draw, the counter-th output of a stream that
            started at the key), `UnitFloat`, `NameKey`, `StreamKey`, `EntitySalt`, `PinRunSeed` (the app's), `ToBytes` and `FromBytes` (the streams as bytes sorted by key,
            for a save-game or a rollback snapshot), and `FoldInto`. THE PER-ENTITY SALT IS THE ENTITY'S STABLE ID (X2) when it has one and its slot when it has none, never
            its handle: a handle carries a version that every `registry.clear()` bumps, so a handle-salted stream would be a function of how many scenes the process had loaded.
            A slot is not safe either: `test_random` loads a scene, destroys an entity and creates another, loads again, and pins that EnTT hands the slots back in another
            order, while the ids come back as the file wrote them, so a stream keyed by id draws what it drew before the run. Number an entity (`EntityIds::AssignIfInUse`) before
            asking for its stream if the stream must survive an undo or a Stop after a run that churned entities. Draws are the tick's: single-threaded by contract, never from a
            `JobSystem` job.
Affects:    Penumbra (pin 1a05128): nothing in `game/` or `tests/` names a symbol this commit adds or changes (searched `RandomService`, `RandomStream`, `ClaimRunSeed`,
            `StateHash`, `InputRecording`, `RegisterContributor`, `--seed`: 0 files, HEAD d4725ea). Its own generator is `Penumbra::Eth::Random` (raw MT19937 words with its own modulo
            and division, identical on every library), reseeded from the game's millisecond counter; it is not touched and migrating it is not recommended (its goldens depend on
            that sequence). It builds the engine as a subproject: 5 of its files have `using namespace Supersonic` and the new names are `RandomService` and `RandomStream`, which
            nothing there defines (searched). Magic Portals (pin 1fc77be): the same terms, 0 files (HEAD a010145); its own `Particles::Random` alias and `std::mt19937` generators
            are untouched, and moving them onto `RandomService` would move every sparkle and the md5 picture baselines, so it is not recommended. Neither game records replays through the
            engine (MP forwards `--record` and `--replay` to it and has no `.replay` file), so no replay file moves.
To do:      Nothing. A game that wants engine randomness asks for a stream inside a tick and, if it wants a different run each time, claims a seed once in `OnAttach` and uses the number
            it is given back. Draw per-entity numbers from a per-entity stream, not from a shared one: a shared stream follows the registry's view order, which depends on how components
            were added and removed. A game that reseeds mid-run does it from simulation state, because the recording keeps only the seed claimed before tick 0.
Fallout:    None for either game: no hash, replay, golden or picture moves (no engine hash moves either; see Changed). `test_scripts`, `test_scriptabi` and the rest do not move.
Migrator:   none
Switch:     Do not ask for a stream: a registry without one hashes as it always did, and nothing else in the engine draws from the service.
Verified:   cloud only, GCC 13.3, Release with `-Werror`: every target builds with no warning; all 74 ctest entries pass (`SUPERSONIC_REQUIRE_DEVICE=1`, `test_device` ran);
            `tools/check.sh docs` (73 suites; the golden tables agree with `tools/random_ref.py`, which asserts the published SplitMix64 vectors for seed 0 and FNV-1a's before it prints a row);
            `tools/verify-replay.sh --expect-checkpoints` on `MainScene` (180 of 180, the four checkpoints above, a corrupted checkpoint caught at tick 180, and the file it writes is
            version 2 with no seed line). Failing first: `test_random` did not compile (`core/RandomService.hpp` did not exist), and with the service there and a scene load that did not
            reset it its load and Play/Stop cases failed (6 checks); `test_replay` did not compile (`InputRecording::hasSeed`); with the state-hash term disabled 5 checks of `test_determinism`
            fail. Mutations, each caught by the case that pins it: a handle-salted stream (3 checks), `Below` without its rejection loop (6), `Chance` with `<=` (1, after two
            edge-of-the-grid cases were added that reach a draw of exactly 0 and of 1 - 2^-24). Counts: `test_random` 464 checks, `test_determinism` 209 (194 before), `test_replay` 372 (329
            before). Not run: MSVC, a second CPU, both games' suites, the editor. (Clang 18 and the other legs of the cross-platform proof are in the closing S8 entry.)

### S7 fix pass: a hold's events and contacts, a slider that takes a typed 16, one verdict for a stalled replay, pinned checkpoints    3db279d, 7ae6e19    28 November 2026
Level:      Behaviour (a world hold: the events a script emitted wait for the first tick after it, and a layer reads the contact tracker as Stay and no
            edge; the editor's slider takes a typed value up to 16), Compile (Clang 18 builds the engine again; additive: `EventQueue::BeginTick(registry, held = false)`,
            `ContactTracker::HoldTick()`, `LaunchOptions::ReplayFailure`, `TickPacer::ReplayIsStalled`, `EditorLayer::DrawTimeScaleSlider`), Build
            (`*.scene` is LF in `.gitattributes`; `tools/verify-replay.sh --expect-checkpoints`; `tools/check.sh replay` builds `GameScripts` and pins
            two scenes' checkpoints and runs the hold probe; `tools/verify-replay-stall.sh` has a second control; `tools/verify-hold-probe.sh` is new;
            `replay_stall_host` has an opt-in pause menu and the probe)
Changed:    Review of S7 found seven things a game could notice or a gate could not see, and this is each of them. (1) A world hold skips every
            script, but the event queue still began and ended its tick on a held tick: it moved what was pending to what the layers read, ran no
            script, and cleared it. So a script that emitted `boss_dead` and asked for a hold in the same tick (the natural pairing) was heard by a
            layer on the first held tick and by no script, ever, and a layer's own emit during a hold was lost to scripts the same way. A held
            tick now DELIVERS NOTHING (`EventQueue::Current` is empty, for layers too) and keeps what is pending, in the hash as ever; `Emit` stays
            legal for a layer, whose events join the wait; the first tick after the hold delivers all of it to layers and scripts alike, in the
            total order. The bound of 4096 is per delivery, so what waits and what a layer emits meanwhile share it. A run that never holds is
            untouched to the bit. (2) The contact tracker is not fed on a held tick (an empty list would report an Exit for every pair), but it kept
            the last real tick's events, and a layer (layers tick under a hold, and read the tracker through the registry) saw the same Enter or Exit on
            every held tick: up to 3600 times for a counted hold, without limit for an indefinite one. `ContactTracker::HoldTick()` is called on a held
            tick: every pair that was touching reads as a Stay, an Exit already delivered is not delivered again, and the pair set is untouched, so the
            first real tick after the hold diffs against the pairs the hold began with. A layer reads the one Enter or Exit the real tick produced, on
            the next tick, exactly as it would without a hold. (3) The toolbar's time-scale slider was built with `ImGuiSliderFlags_AlwaysClamp`, which
            clamps TYPED input to the slider's own 0 to 4, so the "double-click to type up to 16" in its tooltip, in this ledger and in the handoff
            could not be done; it takes a typed 16 now (the dial clamps to its own top) and the function is `EditorLayer::DrawTimeScaleSlider`, driven
            through headless ImGui by `test_timecontrol`. (4) `main()` and the stalled-replay host each carried their own copy of the "diverged or stalled"
            test, and the app's guard was an inline condition no check could vary: the verdict is `LaunchOptions::ReplayFailure(diverged, stalled)`
            (empty or the sentence to print) and the guard's rule is `TickPacer::ReplayIsStalled(stalledFrames, nobodyWatching, tick, recordedTicks)`;
            behaviour is unchanged, and `tools/verify-replay-stall.sh` gains a control that pauses AFTER the last recorded tick and must pass. (5) A replay that
            reproduces its own recording is self-consistent and nothing more: a build that ran physics while the world was held records and replays itself
            cleanly. `tools/verify-replay.sh --expect-checkpoints tick:hash,...` (and `-ExpectCheckpoints` in the PowerShell twin, not run here)
            compares what it recorded with values pinned from a trusted build, and `tools/check.sh replay` now passes it MainScene's four and TimeStutter's
            three, building `GameScripts` for the second. `.gitattributes` keeps `*.scene` LF on every checkout (the writer emits LF and two suites compare a
            scene with its own re-save byte for byte, which a Windows checkout converting to CRLF would have failed). No hash, replay or picture moves:
            `MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`, `TimeStutter` `6b1ecbde79b924fa 2b227727a80e7ed2
            ca98dbe68e95102f`, `SignalDemo` `6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`, as before. (6) The engine did not build
            under Clang 18 with `SUPERSONIC_WERROR=ON`: `SupersonicApp::Run`'s wall clock for the pacer's budget captured `this` in a lambda that, with GLFW,
            does not use it, which Clang's `-Wunused-lambda-capture` refuses (a warning without WERROR, which a game that builds the engine
            as a subproject does not set); it captures `this` only where it is used. AGENTS.md's "Clang 18 (compiles; not run)" was true of the tree before S7.
            (7) The two app lines that carry (1) and (2) are wiring no suite can construct, so `tools/verify-hold-probe.sh` runs them: the stalled-replay
            host (`SUPERSONIC_HOLD_PROBE_AT=46`) runs the real `SupersonicApp` with a layer that emits one event and asks for a 5-tick hold at tick 46 of
            `MainScene`, and reads what it is delivered on the ticks after. `tools/check.sh replay` runs it.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): none. Neither calls the hold, so no tick of either is a held tick (searched `game/`,
            `tests/` and `CMakeLists.txt` of both clones as they stand, HEADs d4725ea and a010145: `ContactTracker`, `EventQueue`,
            `DrawTimeScaleSlider`, `ReplayFailure`, `ReplayIsStalled`, `HoldTick`, `ReplayDiverged`, `ReplayStalled`, `verify-replay`: 0 files in
            either, bar the splash headers' `kHoldTicks` constants, which are a different name for a different thing). Neither game reads the tracker or
            the queue from a layer, so (1) and (2) have nobody to surprise yet. Magic Portals' own emulated hold (`freezeWorld`, `holdWorld`) never
            touched the tracker or the queue either: if it migrates to the engine's hold, its layers will read no events during a popup and Stay for what
            was touching, which is what a held world looks like.
To do:      Nothing for either game. A game that adopts the hold and has a layer that listens for events must expect none during a hold and all of them
            afterwards, in one tick; one that reads the tracker from a layer reads Stay for a held pair. Do not re-pin the checkpoints in
            `tools/check.sh replay` to get green; a value that moves on purpose moves with its UPGRADING entry. On Windows, a working copy made before
            `.gitattributes` gained the `*.scene` rule keeps its CRLF scenes until they are checked out again (`git add --renormalize .` or a fresh
            checkout); the two suites that compare a scene with its re-save ignore a carriage return meanwhile.
Fallout:    None expected for either game: no hash, replay, golden, picture or route moves. Engine suites: `test_events` 246 checks (216 before: a
            held tick delivers nothing and keeps what is pending, through the real pacer and a script that emits and holds in one tick, and what waits is
            in the hash), `test_contacts` 96 (`HoldTick`), `test_launchoptions` 230 (`ReplayFailure`), `test_timecontrol` 1011 (976 before: the slider, the
            stall rule, the cap's rounding at 1.5 and 2.5, a Step through a counted hold, the pacer's per-frame pause flag and the published unscaled
            delta, and a property test that can fail).
Migrator:   none
Switch:     Do not request a hold; nothing above is reached without one. For the checkpoint pins, run `tools/verify-replay.sh` without
            `--expect-checkpoints` (the pins are a gate and not part of the engine).
Verified:   cloud only, GCC 13.3, Release with `-Werror`: all 73 ctest entries with a device (at the tip, after the last source change); `tools/check.sh docs`;
            and `tools/check.sh replay`, the whole step, in `build-check/release` (MainScene and TimeStutter pinned and corrupted-checkpoint-caught, the stall
            script's four steps, the hold probe), exit 0. Failing first: the tests did not
            compile before (`HoldTick`, the two-argument `BeginTick`, `ReplayFailure`, `ReplayIsStalled` and `DrawTimeScaleSlider` did not exist), and with
            each reduced to a stub that does nothing they fail on behaviour: `test_events` 11 of 246 (the listener reads 0 events where 2 were owed),
            `test_contacts` 11 of 96, and the slider with its old flag types 16 and reads 4.000000. Mutations of what the new cases pin, each failing
            the case that pins it: the cap's `ceil` as a `floor` (7 ticks at 1.5, 12 at 2.5), a Step that does not pay a counted hold (5 left where 3 are
            owed), the per-frame pause flag forced false, the published unscaled delta removed, the stall rule without "nobody watching", and the
            stall guard without "recorded ticks left" (caught by the new second control of `tools/verify-replay-stall.sh`, which exits 1); a pacer that
            ignores the dial entirely now fails the property test itself (1786 ticks run on stopped frames), which it could not before, and a tick body that
            reads the scale is told apart from the plain loop on at least 15 of 20 seeds. The pinned gate: `tools/verify-replay.sh --expect-checkpoints`
            passes on MainScene and TimeStutter, fails printing both lists on a wrong pin, and fails on an app that runs physics while held (the
            checkpoints at ticks 60 and 105 become `bc34aa5d4ac703f7 6fc86199d608f1d4`, as the review found) although that app records and replays
            itself cleanly. `tools/verify-replay-stall.sh` passes all four steps. CLANG 18.1.3 (Release, `-Werror`, every target including `GameScripts`): after
            the capture fix above, all 73 ctest entries pass with the same check counts as GCC (`test_timecontrol` 1011, `test_events` 246, `test_contacts`
            96, `test_launchoptions` 230, `test_scripts` 79, `test_scriptabi` 437, `test_determinism` 194 with its pins), and the Clang-built engine
            records the same checkpoints as the GCC one: `tools/verify-replay.sh --expect-checkpoints` passes on MainScene (180 of 180) and on
            TimeStutter (105 of 105), each with its corrupted checkpoint caught. THE HOLD PROBE through the real app: passes (the layer reads 0 events on the five
            held ticks 47 to 51 and 1 on tick 52, an Enter on tick 47 and Stay on 48 to 51, and no event again after); with the app's event tick not told
            the tick is held it FAILS (tick 47 reads 1 event and tick 52 none: the original defect), and with the tracker not told it FAILS (the Enter is read
            again on ticks 48 to 51, which is the stale edge the review found); at tick 49, where the first held tick reads no edge, it fails with
            NOTHING TO CHECK rather than pass vacuously. ASan, UBSan and LSan (the existing `build-check/asan`, RelWithDebInfo, `-D_GLIBCXX_ASSERTIONS`) over the 15 suites this pass touches or builds on
            (`test_timecontrol`, `test_events`, `test_contacts`, `test_launchoptions`, `test_scripts`, `test_scriptabi`, `test_determinism`, `test_hotreload`,
            `test_replay`, `test_hierarchy`, `test_layerstack`, `test_input`, `test_serialize`, `test_undo`, `test_lookup`): each exits 0 with the
            Release run's counts and nothing from a sanitizer; `tools/check.sh asan` itself was not run and the engine and the host were not built under one.
            ThreadSanitizer: not run, and not applicable: neither S7 nor this
            pass adds a thread, an atomic or a lock (the diff from f2b8144 has no such token), and the suites that use threads are untouched. Not run: MSVC, a
            second CPU, a person at the editor or at the host's pause menu, the PowerShell twin's new parameter, both games' suites (the handoff).

### Time control (S7), in one place: what a game does and what moves    5ebe5bb, 2b44b1c, 7868b1f, fb73304    28 November 2026
Level:      Compile (additive), Behaviour (the editor, and a `--frames` replay a pause stopped), Build (one test executable and one script)
Changed:    A game can slow, stop, freeze and hold time, and a script can ask for three of the four. What follows from it, one entry each:
            `TickPacer`, the accumulator behind the tick loop, held bit for bit against the old loop; `TimeControl`, the dial (scale 0 to 16, pause,
            hit-stop in real seconds) and the rules of its pacing; the world hold, the held clock and the editor's toolbar tags and slider; and the
            script ABI's 14.2 minor, the `timeControl` block, with the stalled-replay guard. The property all of it serves: the dial changes how many ticks
            run per second of real time and NEVER what a tick does, so a run reproduces itself tick for tick under any pacing, and nothing but the world
            hold is recorded, hashed or saved. At the defaults nothing moves: `MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341
            a2a03d74d31e2069 146038be260a03e0` before and after, `test_determinism`'s `kCanonical` 9336017844395371136, both recorded trails and the
            id-seeded 912080616527429447 are untouched, and no scene or recording changes a byte. What moves: `test_scripts`' pin of the minor (1 to 2)
            and `test_scriptabi`'s table of blocks (a row for 14.2), the assertions that name the version. Conditions the shorthand hides. THE THREE RULES ARE
            ENFORCED, so a call can be refused: `SetPaused(true)` and a scale below 1/16 from `OnFixedUpdate` (or from any code running inside a tick),
            and `SetWorldHeld` and `RequestWorldHold` from `OnUpdate` (anything outside a tick); each is logged once and counted in
            `TimeControl::refusedRequests`. A game that pauses from its tick-driven code must pause from `OnUpdate`, or hold the world from the tick.
            A scene load RESETS the dial (Unity and Godot persist a time scale across a load, which is a known trap there): a game whose game speed is a
            setting applies it again after a load. A key HELD through a resume reaches the next tick as a held level: the engine drops queued edges,
            not levels, so a game filters its own. A layer that branches on `Stopped()`, the scale or the published deltas INSIDE `OnFixedUpdate` makes the
            simulation depend on pacing a replay does not carry, and nothing can refuse a read: do not. Audio does not follow the dial (it ignores its delta).
            A scene that holds the world hashes differently from the same scene that never did, from the first held tick: that is the property (its world
            clock differs), not a regression. A hold also stops the event queue's delivery and the contact tracker's edges (a held tick delivers no
            events and keeps what waits, and a layer reads a held pair as Stay): see the fix-pass entry above this one, which is the account of both. `TimeStutter` records, over 180 fixed-step frames, 105 ticks and `6b1ecbde79b924fa 2b227727a80e7ed2
            ca98dbe68e95102f` at ticks 0, 60 and 105; `--frames` counts frames, so a run that stops time draws fewer ticks.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): no use of the dial, the plugin ABI or the engine's replay, and nothing they do is changed
            (the searches are in the entries below). Both build a `SupersonicApp`, so the pacer runs for them and is the old loop to the bit while the dial is at
            its defaults, which `test_timecontrol` holds against a verbatim copy of that loop over 10,000 frames. Magic Portals' world-hold emulation
            (`freezeWorld`, `holdWorld`, `thawWorld`, `GameTimeStopped`) is what the engine's hold would replace; do not migrate without running the 128 routes.
            Neither game has a hit-stop; adding one is a new enhancement and the original port's parity is not served by it.
To do:      Nothing for either game; build both against the new engine and run each game's own suite once (see Verified). To adopt later: a hit-stop from a hit
            handler (`TimeControl::Get(registry).RequestHitStop(0.06f)`, anywhere); a pause menu from `OnUpdate` (`SetPaused`); a tick-driven menu with
            `SetWorldHeld` from `OnFixedUpdate`; a fixed freeze with `RequestWorldHold(n)`; and, for a hand-copied loop in a game's suite, `TickPacer`. A plugin
            author: add `timeControl` to what the context reads (14.2), and rebuild only if the plugin wants it: a plugin built against 14.0 or 14.1 keeps loading.
Fallout:    None expected for either game at the defaults: no hash, replay, golden, picture or route moves. Engine suites that gain cases: the new `test_timecontrol`
            (976 checks as it landed, 1011 after the fix pass above), `test_scripts` and `test_scriptabi` (the 14.2 pins, the block, the gate), with `test_determinism` running its `TickPump` tests over the real
            pacer and `test_hierarchy`'s `testPauseAndStep`, `test_hotreload`, `test_replay` and `test_gameruntime` run unedited. That must not move:
            `test_determinism`'s pins.
Migrator:   none
Switch:     Leave the dial at its defaults (scale 1, not paused, no hold, no hit-stop request); there is nothing to turn off. For the old Step there is no
            switch; it was a defect.
Verified:   see the fix-pass entry above and the four entries below, which carry the detail: all 73 ctest entries on GCC 13.3 and lavapipe, `tools/check.sh docs`, `tools/verify-replay.sh` on
            `MainScene` and on `TimeStutter`, `tools/verify-replay-stall.sh`, `tools/verify-frames.sh` on `TimeStutter`, 37 mutations across the pacer, the dial,
            the held clock, the hash and the time block (each fails the case that pins it) and four of the app's wiring of the hold (each moves `TimeStutter`'s
            checkpoints). Not run: MSVC, Clang, a second CPU, a person at the editor, a real swapchain, both games' suites (the handoff,
            [2026-11-28-s7-local-handoff.md](docs/planning/2026-11-28-s7-local-handoff.md)).

### Script ABI 14.2: the time block, and a stalled replay now fails (S7, steps 7 to 9)    fb73304    28 November 2026
Level:      Compile (additive: the script ABI's minor goes from 1 to 2 and the context gains a pointer), Behaviour (a `--frames` replay that a
            per-frame pause has stopped now exits non-zero), Build (`tests/replay_stall_host`, a test-only executable, and
            `tools/verify-replay-stall.sh`)
Changed:    The script plugin ABI is 14.2. `SupersonicScriptContext` gains `timeControl`, a `SupersonicScriptTime` block of THREE functions and
            the opaque (4 pointers; the context goes from 128 to 136 bytes on a 64-bit build): `setTimeScale` (held to 1/16 to 16, never 0,
            a NaN or a negative ignored), `requestHitStop` (seconds of real time; the longer wins; the top is 10 s) and `requestWorldHold`
            (ticks, counted down by the engine; the top is 3600; accepted only inside a tick, which a script always is). There is
            deliberately no `setPaused`, no indefinite hold, no getter and no unscaled time: a script runs inside a tick, where a stop
            nothing can release, or a read of pacing state, would let the simulation depend on something a replay does not carry. A
            plugin built against 14.0 or 14.1 loads in an engine of 14.2 (it reads a prefix of the context); one built against 14.2 is
            refused by an older engine, naming both. The sample plugin gains `TimeStutterScript` (a hit-stop every N of its own executed
            ticks, the scale flipped between 1 and 0.5 every M, and one 30-tick world hold; it cannot count a hold down, because scripts do not
            run while the world is held) and `assets/scenes/TimeStutter.scene` (a floor, three crates, a flipbook, and a conductor
            carrying the script). Second, a replay that has been STOPPED for 600 frames in a row by a pause or a scale of 0 - set by
            per-frame code, a layer's `OnUpdate`, since a tick cannot pause - with recorded ticks left and `--frames` given (nobody
            watching), is reported, ended and FAILED with its own message (`SupersonicApp::ReplayStalled()`, read by `main()` beside
            `ReplayDiverged()`); it used to end as "Replay reproduced X of N" with exit status 0, having never run most of the
            recording. A hit-stop and a counted hold expire by themselves and never count, a recording that simply ends does not count
            (nothing is paused), and a replay without `--frames` is never failed, since a person can resume it.
            `tools/verify-replay-stall.sh` runs it for real through `tests/replay_stall_host.cpp`, which pushes a layer that pauses from
            `OnUpdate` at a chosen tick, with a control that must pass; `tools/check.sh replay` runs it after the round trip. At the defaults no
            hash or replay moves; MainScene still records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`.
            TimeStutter records, over 180 fixed-step frames, 105 ticks and `6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f` at ticks
            0, 60 and 105 (GCC 13.3, Linux x64): a run whose hit-stops, slow motion and a 30-tick hold keep changing how many ticks a frame
            runs, which reproduces itself and catches a corrupted checkpoint at tick 105.
Affects:    Penumbra (pin 1a05128): no use of the plugin ABI (searched `game/`, `tests/`, `CMakeLists.txt`, `cmake/` and `tools/` of the clone,
            HEAD d4725ea: `SupersonicScript`, `SUPERSONIC_SCRIPT`, `ScriptPluginApi`, `ScriptRegistry`, `ScriptComponent`, `HotReload`,
            `GameScripts`: none; the two files that name `--record` and `--replay` only list them as engine launch flags: `game/render/Splash.hpp:151`,
            `tests/test_pn_render_pause.cpp:2633`). It records no replays, so the stall guard cannot fire. Magic Portals (pin 1fc77be): no plugin
            ABI use (the same terms in HEAD a010145: none). Its `main` runs `SupersonicApp::Run()` itself (`game/main.cpp:1363`) and never reads
            `ReplayDiverged()`, so it neither gains nor loses anything from `ReplayStalled()`; its routes are its own and do not go through the
            engine's replay.
To do:      A game that ships a script plugin rebuilds it against 14.2 only if it wants the time block (a 14.0 or 14.1 plugin keeps loading);
            to use it, call through `ctx->timeControl`. A game whose own `main` reads `ReplayDiverged()` to choose its exit status reads
            `ReplayStalled()` beside it. Nothing otherwise.
Fallout:    None expected for either game. Engine: `test_scripts`' pin of the minor goes from 1 to 2 and gains the block's size
            (`sizeof(SupersonicScriptTime) == 4 * sizeof(void*)`) and a case that drives the three calls through the real ABI and the real dial
            (`testAScriptSetsTheTimeScaleAndRequestsAHitStopAndAHold`); `test_scriptabi`'s table of blocks gains the 14.2 row and its pins,
            its wiring case reads the new slots, and its gate case holds that a 14.1 plugin loads in a 14.2 engine; `test_hotreload` runs
            unedited.
Migrator:   none
Switch:     none for the ABI: do not call the block. For the stall guard, give the replay no `--frames` (the guard is for runs nobody is watching).
Verified:   cloud only, GCC 13.3, Release with `-Werror` and `GameScripts` built with it: all ctest entries with a device; `test_scripts` 79
            checks, `test_scriptabi` 437, `test_hotreload` 50 (four real plugin libraries). Failing first: the ABI tests did not compile (the block
            did not exist) and, for the guard, the real app run through the host with the game paused at tick 40 EXITED 0 saying "Replay
            reproduced 40 of 120 recorded tick(s)" (the defect, recorded before the change); after it the same run exits 1, says "Replay
            stalled at tick 40 of 120", and stops at 600 stalled frames instead of running its 900. Six mutations of the time block (a script that
            can stop time outside a tick, a NaN scale reaching the dial, the scale and hit-stop slots swapped, a negative hold turned into a huge
            one, the context's pointer never set, a hit-stop request that goes nowhere) each fail the case that pins them. TimeStutter: `tools/verify-replay.sh --scene
            assets/scenes/TimeStutter.scene` reproduces 105 of 105 and catches the corrupted checkpoint at tick 105; an independent Python model of the
            frame loop (float32, the pacer's rules, the script's cadence) predicts the same 105 ticks, 75 script ticks and 30 held ticks; four mutations of
            the app's wiring of the plan (physics, sprites or scripts run while held, held ticks not counted by the clock) each move the recorded checkpoints
            (those at ticks 60 and 105 become `bc34aa5d4ac703f7 6fc86199d608f1d4` for physics, `06b9a0f3151e6a1f baf2403e5bea2bfd` for sprites
            and `41f376790a7819fb caf53528ceedec35` for the clock's count; with the scripts run while held the run reaches 121 ticks instead of
            105 and records `fc305e829895db46`, `4758800d2e0ee620` and `b6a645936513fca0` at ticks 60, 120 and 121); `tools/verify-frames.sh --scene assets/scenes/TimeStutter.scene` renders it
            twice identically, and `test_timecontrol` holds that the scene loads with its conductor's parameters and re-saves to the same bytes. The contact tracker's skip on a held tick has no check the cloud can make (no script in the scene reads a contact); it is a
            review item. `tools/verify-replay-stall.sh` passes (control reproduces 120 of 120 over 650 frames, the stalled run fails at tick 40).

### The world hold, a held clock and the editor's time controls (S7, steps 5 and 6)    7868b1f    28 November 2026
Level:      Behaviour (additive: a game that never holds sees nothing; a hash moves only after a hold), Compile (additive: `SimulationClock`
            gains `heldTicks`, `WorldSeconds()` and `WorldSecondsF()`; `ScriptEngine` reads the world clock)
Changed:    A WORLD HOLD, the fourth thing the dial (`TimeControl`) does: the engine's own physics, sprite flipbooks, scripts and contact
            events skip for the ticks it covers, while the layers keep ticking (`OnFixedUpdate`, so a tick-driven pause menu runs under
            it and can release it), the clock keeps counting, input is still recorded and interpolation still brackets the tick. Two
            forms: `RequestWorldHold(n)`, counted and expiring by itself, which also exists so that a script (which is not run while held and
            so cannot count held ticks or release anything) has a hold at all; and `SetWorldHeld(bool)`, indefinite, which a layer
            releases. Both are accepted only INSIDE a tick, because a hold changes what ticks do and so has to be a function of tick
            state (a hold asked for from `OnUpdate` would make tick content depend on frame timing, and a replay, which has other frames,
            would diverge), and a hold takes effect on the tick AFTER the request, the boundary Magic Portals' `freezeWorld` uses. A hold
            requested in tick k does not end the frame's ticks (held ticks still run); a hit-stop requested in tick k does. While held the
            frame's engine animation and particles freeze too. The clock counts a held tick (the recording index and the replay tick are
            unchanged) and counts it again as held, `SimulationClock::heldTicks`; the world's own time, `WorldSeconds()`, is the clock's
            less the held ticks, and a script's `elapsed` is now derived from it, so an oscillator is not somewhere else when a hold ends:
            identical to the old `SecondsF()` to the bit whenever nothing was ever held. The hold is STATE and is folded into
            `StateHash::Compute` (the indefinite flag, the counted hold's remaining ticks and `heldTicks`), after the physics settings and
            before the events and a game's contributors, ONLY while any of the three is non-zero: no hash that existed before moves, and a
            run that has held hashes differently from one that never did, correctly, because its world clock differs. Scale, pause, hit-stop
            and the published deltas stay out of the hash and out of snapshots. A scene load gives a fresh clock, so `heldTicks` is 0, and
            resets the dial. The editor: the toolbar shows what the game's dial is doing beside PLAYING (GAME PAUSED, SLOW 0.25x or FAST 4x,
            HIT-STOP, HELD), with a time-scale slider (0 to 4, double-click to type up to 16 - which did not work until the fix pass above) and a 1x button next to Step; the slider sets the
            scale outside a tick, so 0 is allowed, and Stop puts it back. `MainScene`'s checkpoints are unmoved:
            `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`.
Affects:    Penumbra (pin 1a05128): no use found (the terms of the previous entry, plus `SetWorldHeld`, `RequestWorldHold`, `heldTicks`,
            `WorldSeconds`: 0 files in `game/` and `tests/` of the clone, HEAD d4725ea). Its pause is a layer flag that keeps the Machine
            out of the tick (`game/PenumbraLayer.cpp:960-985`, `:1096`) and does not use the engine's. It reads `SimulationClock::alpha`
            (`:1361`), which a hold does not change. Magic Portals (pin 1fc77be): no call of the new API (the same terms in HEAD
            a010145: no call of the new API; the only hit is an unrelated local counter, `watch.heldTicks`, at
            `game/MagicPortalsLayer.cpp:12115-12116` and `.hpp:3093`). Its pause and popups EMULATE this hold with four functions: `freezeWorld` snapshots every body and flipbook in
            the tick that opens a popup, after that tick's physics step (`game/MagicPortalsLayer.cpp:14977-14994`), `holdWorld` puts them back at
            the start of every later popup tick (`:14996`, `:15562-15565`), `thawWorld` releases them, and `GameTimeStopped()` is
            `m_pause.open || m_popup.open` (`game/MagicPortalsLayer.hpp:1715`). The engine's hold is the feature that would replace them, and
            it starts on the tick after the request, which is the same boundary `freezeWorld` uses. Do NOT migrate without running the 128
            routes: the emulation undoes a physics step the app already ran, and the hold never runs it, so velocities, sleep timers and the
            contact tracker (a held tick skips it, so no Exit is reported for a pair that is merely held) are the places a difference
            could show; nothing here ran them.
To do:      Nothing is required of either game. To adopt later: for a tick-driven menu call `SetWorldHeld(true)` from inside a tick and
            `SetWorldHeld(false)` from inside a later one (`OnFixedUpdate` keeps running while held); for a fixed-length freeze call
            `RequestWorldHold(n)` from a tick. A menu that must run under a pause or a hold belongs to a layer, not to a script: both stop
            script ticks. What a held tick means for a layer that reads events or contacts is in the fix-pass entry above: no event is delivered
            under a hold (they wait for the first tick after it), and a held pair reads as Stay. A game that keeps its own state in a layer's native members while held must decide what a held tick does to it
            (the engine holds only its own systems). A game that registers a `StateHash` contributor needs nothing.
Fallout:    None expected for either game at the defaults: no hash, replay, golden, picture or route moves. After a hold, a run's hash differs
            from one that never held: that is the property, not a regression. Engine: `test_timecontrol` gains the held clock, the script
            phase and the hash cases; `test_determinism`'s pins are untouched (and shown to catch a hold term folded when nothing is held).
Migrator:   none
Switch:     Do not request a hold. Nothing is held by default and nothing is hashed for it.
Verified:   cloud only, GCC 13.3, Release with `-Werror`: all 73 ctest entries with a device; `test_timecontrol` 970 checks. Failing first: the
            held-clock and hash cases did not compile (`SimulationClock::heldTicks` did not exist). Eight mutations (a script's elapsed read
            from the simulation clock, a world clock that counts held ticks, a hash that ignores the hold, ignores `heldTicks`, folds pause too,
            ignores the counted hold, or a scene load that keeps `heldTicks`) each fail the case that pins them, and a hash that folds the hold
            when nothing is held fails `test_determinism`'s pins. The app's wiring of the plan (which systems a held tick skips) is not
            reachable from a suite; it is run by the `TimeStutter` replay (a later entry). The toolbar was not looked at by a person.

### TimeControl: time scale, pause, hit-stop, and the pacer's rules (S7, steps 2 to 4)    2b44b1c    28 November 2026
Level:      Compile (additive: `TimeControl`; `TickPacer::BeginFrame` takes the dial, which it had not shipped without), Behaviour (the
            editor only, and only through a dial that is not at its defaults, except for the three listed below)
Changed:    A pacing dial, `TimeControl`, in the registry's context (`TimeControl::Get(registry)`): a time scale from 0 to 16, a pause, and
            a hit-stop (a freeze of N seconds of REAL time, then play on). It changes how many ticks run per second of real time and
            NEVER what a tick does: a tick is the same length, is handed the same input, runs in the same order, and nothing about the dial
            is recorded in a replay or folded into the state hash, so a run reproduces itself tick for tick under any pacing (the
            suite's property test drives a physics world through random per-frame scales, pauses and hit-stops and gets the plain loop's
            hash at every 60th tick, for 20 seeds). Three rules keep that true and are enforced, not documented: a pause (and a scale
            below 1/16) requested INSIDE a tick is refused or raised, because no tick runs while stopped and only code that runs per frame
            could resume - a hidden replay has no live device to do it; a hit-stop is allowed anywhere, since it expires by itself; and
            overlapping hit-stops take the longer and never add. Above a scale of 1 the per-frame tick cap is ceil(5 * scale) (80 at 16x), so
            4x does not turn into dropped time, and ticks beyond the base five are cut off once the frame has used 25 ms of wall time
            (`TickPacer::kExtraTickBudgetSeconds`), so a heavy scene at 16x slows down instead of freezing; the cut-off remainder is counted in
            `SimulationClock::droppedSeconds` like the cap's. The budget is off for a `--fixed-step` run and is never consulted at a scale of
            1 or below, where the pacer is the old loop to the bit. A scene load (`SceneSerializer`, so also Stop and undo in the editor)
            resets every request to real time and keeps `unscaledSeconds`. While the dial is PAUSED the input the player pressed is
            dropped (so a pause menu's keys and clicks do not reach the world on the first tick after it closes); a hit-stop or a scale of
            0 keeps it for the first tick after. Published for layers, per frame: `unscaledDelta` (what `OnUpdate` already receives),
            `worldDelta`, `effectiveScale`, `unscaledSeconds`. At the defaults not one tick sequence, `StateHash` value, replay or picture
            moves (`MainScene` still records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`). Three things DO change
            for the editor: the toolbar's Step now runs exactly one tick (it used to pause and ask for one frame, and a frame owes a tick
            only if the display is slow enough to have fed it one: at 144 Hz most presses ran none); skeletal animation and engine
            particles advance by `worldDelta` instead of the raw frame delta (the same number at the defaults, 0 while the world is
            stopped, so they freeze with it; audio is unchanged); and the time-travel recorder skips a frame on which the dial stopped
            time and no tick ran (the same state would have pushed what is worth scrubbing back through out of its 1200 entries).
Affects:    Penumbra (pin 1a05128): no use found (searched `game/` and `tests/` of the clone as it stands, HEAD d4725ea: `timeScale`,
            `time_scale`, `hitStop`, `hit_stop`, `slowmo`, `SetPaused`, `gameSpeed`, `game_speed`, `TimeControl`, `TickPacer`: 0 files; the one
            hit for `unscaled` is a comment in `game/render/HudRenderer.hpp:134` about geometry). Its pause is a layer flag: `PauseMenu` is
            fed inside `OnFixedUpdate` (`game/PenumbraLayer.cpp:960-985`), a paused tick skips the Machine while engine ticks keep running
            (`:1096` `++m_ticks // engine ticks, paused or not`), and it keeps the engine's pause out of its way entirely. It reads
            `SimulationClock::alpha` (`:1361`) and sets `fixedDelta` in `OnAttach` (`:107`); neither changes. It records no replays, so
            nothing here can strand one. Magic Portals (pin 1fc77be): no call of the new API (searched `game/` and `tests/` of the clone as
            it stands, HEAD a010145, the same terms: no file for any of them but `unscaled`, which hits 40 lines in
            22 files in another sense - an unscaled sprite, halo or crate: comments, test messages, JSON notes, and the identifier
            `unscaled` as a parameter in `game/MagicPortalsLayer.cpp:9694-9731` and `.hpp:2268` and a local array in `game/sim/Effects.cpp:828`;
            none is a time). Its pause and popups EMULATE a world hold:
            `freezeWorld` snapshots every body and flipbook (`game/MagicPortalsLayer.cpp:14977`), `holdWorld` puts them back and `popupTick`
            starts with `holdWorld` (`:15562-15565`, "the step the app just ran is undone"), `GameTimeStopped` is `m_pause.open || m_popup.open`
            (`game/MagicPortalsLayer.hpp:1715`), and its per-frame particles stop through `GameTimeStopped` too (`:15859`). The dial's world
            hold (the next entry) is the feature that would replace those four functions. Its `OnUpdate` reads the raw delta
            (`m_pictureRate.Frame(..., deltaTime, ...)`, `:15851-15853`), which does not change. Both games run through the new animation and particle delta, which is the frame's
            delta to the bit while the dial is at its defaults.
To do:      Nothing is required of either game. To adopt later: call `TimeControl::Get(registry).RequestHitStop(0.06f)` from a hit
            handler (anywhere: it expires by itself); open a pause menu from `OnUpdate` (a per-frame `Input::WasPressed`) with
            `SetPaused(true)` and close it with `SetPaused(false)`; set a slow-motion scale from `OnUpdate` or the toolbar, and note that
            `OnFixedUpdate` can only set it to 1/16 or more. Do NOT call `SetPaused(true)` or `SetScale(0)` from `OnFixedUpdate`: it is
            refused (logged once, counted in `refusedRequests`). Do not branch on `Stopped()`, the scale or the published deltas inside
            `OnFixedUpdate`: a replay's pacing differs from the recording's, and the simulation must not depend on it. A game whose game
            speed is a user setting (an RTS) applies it again after a scene load, which resets the dial. A key held through a resume reaches the
            next tick as a held level: the engine drops queued EDGES, not levels, so a game filters its own (Penumbra's `FilterForGame`,
            `game/render/PauseMenu.cpp`, is the shape).
Fallout:    None expected for either game at the defaults: no hash, replay, golden, picture or route moves. Engine: `test_timecontrol`
            (the new suite) holds every rule above; `test_determinism`'s pins are untouched.
Migrator:   none
Switch:     Leave the dial at its defaults (scale 1, not paused, no hit-stop); there is nothing to turn off. For the old Step there is no
            switch; it was a defect. The extra-tick budget has no switch and cannot act at a scale of 1 or below.
Verified:   cloud only, GCC 13.3, Release with `-Werror`: all 73 ctest entries with a device; `test_timecontrol` 951 checks; `MainScene` replay
            checkpoints unmoved (above) and `tools/verify-replay.sh` reproduces 180 of 180 and catches the corrupted checkpoint at tick 180;
            twenty-three mutations of the pacer and the dial (a hit-stop that is not a stop, a hold counted down at the end of the tick, a pause
            allowed inside a tick, a tick that does not re-read the stop, a hold that is a stop, a cap that stays 5, the budget applied to the
            base five, no fmod at the end of a stopped frame, a tick allowed to set the scale to 0, a discard that follows `Stopped()`, a hit-stop
            not used up, its leftover lost, a Step that does not override a pause, the world delta ignoring a stop, the stall counting hit-stop
            frames or surviving a tick, hit-stops that add, holds that sum or are allowed outside a tick, a scene reset that keeps a hit-stop, a
            pause that does not zero the scale, the clamp's loss unscaled, a held frame not remembered) each fail the case that pins them. The
            game suites were not run; the editor toolbar was not looked at (it has no label yet; that is the next entry).

### TickPacer: the tick loop's accumulator is a class (S7, step 1)    5ebe5bb    28 November 2026
Level:      Compile (additive: a new header and class; nothing existing changes)
Changed:    The accumulator behind `SupersonicApp::Run`'s tick loop - the float, its feed, the five-tick cap, the write-off of what the
            cap refuses and alpha - moved into `core/TickPacer.hpp` (`BeginFrame`, `NextTick`, `EndTick`, `EndFrame`, `Reset`). It does
            exactly what the inline loop did: `tests/test_timecontrol.cpp` keeps the old loop verbatim as an oracle and holds the class to
            it over 10,000 frames of ugly deltas (the 0.10 s clamp applied upstream as the app does, the cap reached on more than a
            hundred frames, the tick rate changing along the way) on the tick count, the bits of the dropped time and the bits of alpha.
            No tick sequence, `StateHash` value, replay or picture moves. `SupersonicApp`'s private `m_physicsAccumulator` and the
            file-local `kMaxPhysicsStepsPerFrame` are gone; neither was reachable from a game.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): no use of the new class, and nothing they do is changed (searched
            `game/`, `tests/` and `CMakeLists.txt` of both clones as they stand, HEADs d4725ea and a010145: `TickPacer` and
            `m_physicsAccumulator`: 0 files in both; `kMaxPhysicsStepsPerFrame`: 0 files in Penumbra, and in Magic Portals two mentions that are
            text and not code - a comment, `game/sim/LevelStart.hpp:17`, and a CHECK message, `tests/test_mp_startflow.cpp:180`
            ("kMaxPhysicsStepsPerFrame is 5"). The constant was file-local to `SupersonicApp.cpp`, so nothing could name it in code; the number
            is unchanged (it is `TickPacer::kMaxTicksPerFrame` now, 5), and the two strings can be reworded whenever). Magic Portals copies the loop in its own suite -
            `tests/test_mp_routes.cpp:657-690`, `PlayDisplayed`: the 0.10 s clamp, the 5-tick cap, the accumulator zeroed on a drop, and an
            extra `!driver.Finished()` condition - and that copy stays faithful for as long as the oracle passes, because the defaults
            are bit-identical. Penumbra drives no loop of its own (its pause is a layer flag and its engine ticks keep running).
To do:      Nothing. To adopt later: a game that carries a hand-copied loop in a suite can drive `TickPacer` instead and stop maintaining
            the copy (Magic Portals' `PlayDisplayed`; its `!driver.Finished()` condition is a `break` before `EndTick`, which the pacer
            does not charge for).
Fallout:    None expected for either game: no hash, replay, golden, picture or route moves. Engine suites: `test_determinism`'s five
            `TickPump` tests now run over a test-local adapter on the real class with their assertions unchanged, and pass; the new
            suite `test_timecontrol` holds the oracle.
Migrator:   none
Switch:     none
Verified:   cloud only, GCC 13.3, Release with `-Werror`: `test_timecontrol` and `test_determinism` pass; four mutations of the pacer
            (`>` for `>=`, a cap of 6, the drop not emptying the accumulator, the drop not counted) each fail the oracle and the
            adapter tests. The game suites were not run.

### Names, groups, lookup and signals for scripts (S6), in one place: what a game does and what moves    95c34cf, fix pass 0c351aa    28 November 2026
Level:      Compile (additive), Data (additive), Behaviour, Build (the three entries below, and this summary)
Changed:    An entity can be found by name or by group, put in a group, and a part of a game can signal another, from native code and
            from a script. What follows from it, one entry each: `GroupsComponent`, `EntityLookup` and the scene key `Groups`; the
            `EventQueue` and its two calls in the tick; and the script ABI's 14.1 minor, the `lookup` and `events` blocks. Nothing
            existing changes meaning, and a registry that never uses them hashes and saves as it did: `MainScene` records
            `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after, `test_determinism`'s `kCanonical`
            9336017844395371136, both recorded trails and the id-seeded 912080616527429447 are untouched, and the scene text a world
            with no groups writes is the bytes it was. What moves: `test_scripts`' pin of the minor (0 to 1) and `test_scriptabi`'s table
            of blocks (a row for 14.1), which are the assertions that name the version. Four conditions that the shorthand hides.
            A NAME is `TagComponent`, unchanged, and is NOT in the state hash (a game that renames entities while it runs and finds
            them by name afterwards registers a `StateHash` contributor for the names, or a replay cannot see that a lookup would have
            answered differently); a GROUP is in the hash. An answer that lists several entities is in one canonical order - the stable id
            ascending - which a live world and the same world restored from a save share only when every entity involved HAS an id: an
            entity made with a bare `registry.create()` in a registry that is in use has none, and is ordered by its slot, which
            depends on what the registry did before (`EntityIds::Assign` on it closes that). An event is delivered one tick after it
            was emitted, in a total order that is not the order it was emitted in (put a counter in `value[0]` when a sequence
            matters), and `Emit` is refused outside a tick - from `OnUpdate`, which runs once per frame, it returns false and is
            logged. And a script's queued destroy of an entity that has an id now puts an `ENTITY_DESTROYED` event in the queue, which
            is pending state until the next tick delivers it: a scene whose scripts destroy entities hashes differently, at the
            checkpoint that follows the destroying tick, from the same scene before this change (a native `registry.destroy()` and
            `clear()` emit nothing, and nothing here was found to do it in either game). The destroyed events of one tick are emitted
            in id order, not queue order (see the event queue entry): past 4096 destroys in a tick, which are kept no longer depends
            on script order. And `tools/verify-replay.sh` and `.ps1` now stop with `NOT CHECKED` and a non-zero exit when the scene
            names a script that is not registered (a run without the plugin beside the engine used to report a green replay of a world
            whose scripts never ran); the scene `MainScene` uses only built-in scripts and is not affected.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): no use found, and nothing they do is changed. Searched in the clones
            as they stand (HEADs d4725ea and a010145) in `game/`, `tests/`, `CMakeLists.txt`, `tools/` and `cmake/`, code, build files
            and scenes: `EventQueue`, `EntityLookup`, `GroupsComponent`, `FindByName`, `findByName`, `FindInGroup`, `AddToGroup`,
            `entt::dispatcher`, `SupersonicEvent`, `SupersonicScriptLookup`, `SupersonicScriptEvents`, `"Groups"`, `GroupOp`,
            `ENTITY_DESTROYED`, `SCENE_LOADED`: 0 files in either. Both read and write `TagComponent` themselves and nothing here changes it:
            Magic Portals `game/sim/Shot.cpp:186`, `game/sim/Resting.cpp:22`, `game/sim/LevelBuilder.cpp:50`, `game/LevelVisit.cpp:232`,
            `game/MagicPortalsLayer.cpp:6635`, and it assigns a tag in `game/sim/Restock.cpp:129`; Penumbra only emplaces tags as labels
            (`game/render/CameraRig.cpp:61`, `ShadowRenderer.cpp:237`, `SpriteRenderer.cpp:173`, `ParticleRenderer.cpp:199`,
            `LightRenderer.cpp:139` and `:148`) and two of its tests count by tag (`tests/test_pn_render_interp.cpp:586-587`,
            `tests/test_pn_render_particles.cpp:131`), which an added component does not disturb. Both build a `SupersonicApp`, so the
            two calls in its tick run for them, doing nothing while no event is emitted. Neither uses the plugin ABI or a scene.
To do:      Nothing for either game; build both against the new engine and run each game's own suite once (see Verified). To adopt later:
            replace a hand-rolled tag scan or name map with `EntityLookup` (cache the id, since a lookup scans), and a cross-system
            notification with `EventQueue::Emit` from `OnFixedUpdate`. A plugin author: add `lookup` and `events` to what the context
            reads (14.1), and rebuild only if the plugin wants them: a plugin built against 14.0 keeps loading.
Fallout:    None expected for either game. Engine suites that gain cases: `test_serialize`, `test_undo`, `test_determinism` (one each:
            groups in the codec, in undo and Play/Stop, in the hash), `test_scriptabi` (the 14.1 pins and gate) and `test_scripts` (the
            minor's value); new suites `test_lookup` and `test_events`. That must not move: `test_determinism`'s pins.
Migrator:   none needed: the key is additive and a scene without it loads as it did.
Switch:     none needed: the features are unused until called. There is no switch for the two tick calls, which do nothing without an event.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb), at the tip: every target builds with no warning (a second `ninja` finds no work) and
            `GameScripts` builds under `-Werror=conversion`; all 72 ctest entries pass with `SUPERSONIC_REQUIRE_DEVICE=1` (`test_device` ran, 69
            checks); `tools/check.sh docs` passes with 71 suites; `tools/verify-replay.sh` on `MainScene` reproduces 180 of 180 and catches a
            corrupted checkpoint at tick 180, with the four checkpoints above (unmoved); and on the new `assets/scenes/SignalDemo.scene`, with the
            real sample plugin loaded by the real engine, it records, replays 180 of 180 and catches the corrupted checkpoint at tick 180
            (checkpoints `6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`; an event is pending at ticks 60, 120 and 180). Last lines:
            `test_lookup` 151 checks, `test_events` 216, `test_scriptabi` 425 (388 before), `test_scripts` 58, `test_serialize` 687 (682),
            `test_undo` 163 (155), `test_determinism` 194 (186), and unchanged `test_hotreload` 50, `test_layerstack` 69, `test_entityids` 277,
            `test_replay` 329. FAILING FIRST: `test_lookup`, `test_events` and the new `test_scriptabi` cases did not compile before (no
            `core/EntityLookup.hpp`, `core/EventQueue.hpp`, `SupersonicScriptLookup`, `SupersonicEvent`, `ctx->lookup`). MUTATIONS, each reverted, each
            failing the case that pins it: delivery sorted by source only, the first draft (4 checks in `test_events`); `Empty()` ignoring group
            ops (10 in `test_lookup`) and `Clear()` ignoring them (1); the reader not normalising (3); the writer not canonical (2 in `test_serialize`); the hash
            without pending events (11, and a replay of the correct `SignalDemo` recording by that engine diverges at tick 60) and without groups (3);
            an order-dependent event fold (1); `Emit` allowed outside a tick (17); group ops in queue order (2); a lookup ordered by index (6); a
            replacement not clearing the queue (8); a script's destroy emitting nothing (6) and a destroy outside a tick emitting (1); the token stored as the source
            (5); the bound off by one (8); `findAllByName` answering the written count (1); a name cut through a letter (1); no `SCENE_LOADED` (11);
            the id check on a queued group op removed (2, through a handle that the slot hands out again after about 4096 recycles). In the real app, with
            the engine changed and the correct `SignalDemo` recording replayed: `BeginTick` removed, and `BeginTick` moved above `stepRecording`, each diverge
            at tick 60 (`expected 6820204598084520521, got 14903838651522643768` and `got 10458838121942152396`). **`EndTick` removed is not caught by
            anything the cloud has** (the replay still reproduces 180 of 180: nothing in the scene reads an event or emits from a per-frame path); it
            is a review item, and the handoff says what to read. The 16 suites S6 touches or builds on (`test_lookup`, `test_events`, `test_scriptabi`, `test_scripts`, `test_serialize`, `test_undo`, `test_determinism`,
            `test_hotreload`, `test_layerstack`, `test_entityids`, `test_replay`, `test_componentfields`, `test_hierarchy`, `test_input`, `test_uiinput`, `test_materials`)
            pass under ASan, UBSan and LSan, built at this tip (RelWithDebInfo, `-D_GLIBCXX_ASSERTIONS`; the other suites are not built in that tree, and
            `tools/check.sh asan` itself was not run, so `test_device` and `test_gpupass`'s known Mesa leak was not in play). No committed `.spv` changed. THE HEADER'S PINS AT
            4-BYTE POINTERS: `gcc -m32 -ffreestanding -fsyntax-only` over a file that includes `ScriptPluginApi.h`, as C11 and as C++20, exits 0 (every 14.1 pin holds),
            and a copy with the `SupersonicScriptLookup` size pin edited fails with `static assertion failed`. FIX PASS, after three reviews of the first commit: the
            destroyed events' order (a case with 5000 destroys queued forward and reversed failed 2 checks before and passes now: both runs keep ids 1 to 4096 and hash
            alike), the replay script without the plugin (exit 0 before, on a copy of the engine with no `GameScripts` beside it; `NOT CHECKED` and exit 1 after, the same
            script on `MainScene` and on `SignalDemo` with the plugin unchanged: 180 of 180 and the corrupted checkpoint caught at tick 180 in both), `EventQueue::Clear` without
            `current.clear()` (the new mid-tick case fails 1 check) and `AddToGroup` without its validity guard (the new pool check fails 1; the old case passed without it), and
            the real app with `EndTick` moved above `ApplyPendingCommands` (diverges at tick 120, `expected 13830449372394104101, got 17574790177767971348`). The mutation counts
            above are as measured at `95c34cf`; four of them (a destroy that emits nothing, a bound off by one, a replacement that does not clear, no `SCENE_LOADED`) now also fail
            the fix pass's new cases and were not re-counted. The `SignalDemo` checkpoints are unmoved by the fix pass. NOT held by the replay, in any form: the order two events are
            delivered in, and a delivery one tick late (the four checkpoints fall where a one-tick shift leaves every listener's tally the same); `test_events` holds both, on the
            functions. Not run: MSVC, Clang, a second CPU, the editor driven by a person (the Inspector's chips), both games' suites, the validation-layer tree (S6 draws nothing and
            issues no Vulkan call), `tools/verify-replay.ps1`'s new check (no `pwsh` here). The local agent's list, with each command and the value to expect, is
            [docs/planning/2026-11-28-s6-local-handoff.md](docs/planning/2026-11-28-s6-local-handoff.md).

### The script ABI 14.1: the `lookup` and `events` blocks    95c34cf, fix pass 0c351aa    28 November 2026
Level:      Compile (additive), Build
Changed:    The first minor appended after 14.0, and the one the plan's table assigns to S6. Two blocks are appended to the script context
            after `log`, so a plugin built against 14.0 reads a prefix of it and keeps loading in an engine of 14.1 (a plugin built
            against 14.1 is refused by an engine that is still 14.0, naming both). `SupersonicScriptLookup` (8 pointers): `findByName`,
            `findAllByName` and `findInGroup` (into the caller's buffer, answering the TOTAL like `snprintf`, so a caller can size one by
            asking with capacity 0), `getName` (into the caller's buffer, cut on a character boundary as `ui->getText` is), `isInGroup`,
            and `addToGroup` and `removeFromGroup`, which are QUEUED to the tick boundary and applied in an order that does not depend on
            the order scripts ran in. `SupersonicScriptEvents` (5 pointers): `nameId` (32-bit FNV-1a of the UTF-8 name), `emit` (queued, legal only
            from tick code), `count` and `at` (what this tick was delivered). `SupersonicEvent` is 40 bytes: `kind`, `name`, `source` and
            `target` as tokens, four floats. The kinds are `SUPERSONIC_EVENT_USER` 0, `ENTITY_DESTROYED` 1 and `SCENE_LOADED` 2, and later
            cards append theirs. The context is 128 bytes on a 64-bit build (112 before), `lookup` at 112 and `events` at 120; every pin
            is in the header (the new blocks' sizes, the last member of each, the event record's offsets, the context's two members and
            its total) and `test_scriptabi` has the row for the minor. C++: `ScriptEngine::Blocks` gains `lookup` and `events`;
            `PendingCommands` gains `GroupOp` and `groupOps`, listed in `Empty()` and `Clear()` (a tick whose only change is a group op
            returned at `ApplyPendingCommands`' early exit before this was written down, and `test_lookup` holds it); and
            `ScriptEngine::TokenFromId` and `IdFromToken` are the only two doors between the queue's raw ids and the ABI's tokens.
            `emit` carries `source` and `target` as the ids inside the tokens, and a token of a scene that has been replaced becomes 0. The sample plugin
            gains `EventEmitScript` and `EventListenScript`, and `assets/scenes/SignalDemo.scene` runs them. An event name whose id
            collides with another name this plugin has emitted is logged once (a collision is a wrong match, never a crash).
Affects:    Penumbra and Magic Portals: neither uses the plugin ABI (searched, see the summary above).
To do:      Nothing for either game. A plugin author who wants the blocks builds against the 14.1 header; that plugin exports minor 1 and an engine
            of 14.0 refuses it before any of its code runs, so it cannot be made to run there with a `host->apiMinor` check (the engine's minor is never
            below the plugin's; a plugin that must load in 14.0 is built against the 14.0 header and has no blocks). Read the scope words in the
            header: the five lookup reads and `nameId`, `count` and `at` are tick; the two group changes and `emit` are queued; a name
            is not in the hash, so a script that lets a name decide something is replayable only while no entity is renamed at run time.
Fallout:    Engine: `test_scripts` pins the minor (0 to 1); `test_scriptabi` gains the 14.1 row of its table, the new blocks' wiring, pins
            and gate cases; no other assertion moved.
Migrator:   none.
Switch:     none: a plugin that does not read the new members is unaffected.
Verified:   Cloud (GCC 13.3, Release, WERROR): `test_scriptabi` (425 checks) and `test_scripts` (58) pass with the 14.1 row, the wiring of both new blocks slot by slot,
            the pins and the gate cases (a plugin of 14.0 accepted by an engine of 14.1, one of 14.1 refused by an engine of 14.0, naming both). Before the
            change the cases did not compile (`SupersonicScriptLookup`, `SupersonicEvent`, `ctx->lookup`, `ctx->events` did not exist). `test_lookup` and
            `test_events` call every slot through `ScriptEngine::MakeBlocks`, and `GameScripts` loaded by the real engine runs the emitter and listener
            through the real app (see the summary above). The pins also hold at 4-byte pointers (GCC `-m32`, C and C++, with a failing control; see the summary). Not run: MSVC, a Windows DLL swap.

### The event queue: `EventQueue`, delivered one tick later in a total order, and the two calls in the tick    95c34cf, fix pass 0c351aa    28 November 2026
Level:      Compile (additive), Behaviour
Changed:    New `EventQueue` (`src/core/EventQueue.hpp`), a per-registry queue in the context for one part of a game to signal another.
            `Emit(registry, event)` queues; `Current(registry)` is what this tick was delivered; the rules are the header's three. An event
            emitted during tick T is delivered during T+1 and to nothing in T, to native layers and scripts alike (delivering it to the scripts that
            run later in the same tick would make what they see depend on script order, which is component-add order); the delivered list
            is ascending in `(source, target, kind, name, the bit patterns of value[0..3])`, so it does not depend on who emitted first and
            emission order is NOT preserved; and `Emit` is legal only between `BeginTick` and `EndTick`, which is tick code - a layer's
            `OnFixedUpdate`, a script, the commands a tick applies - and is refused, counted (`Dropped`) and logged once per tick boundary
            (`BeginTick` re-arms the line: at most once per frame in the app, and a frame that ran no tick adds no second one) from
            anywhere else, `OnUpdate` included. At most 4096 events are accepted in a tick; the newest are dropped, counted, logged once for the
            tick. The first tick after a scene replacement (a load, an undo or redo restore, Stop) is delivered one `SCENE_LOADED`, FIRST, however many
            replacements there were; it is derived from `SceneGeneration` and is in neither the queue nor the hash, and a replacement clears
            what is pending. `SupersonicApp` makes two calls: `BeginTick` right after `stepRecording` and before physics, `EndTick` right
            after `ScriptEngine::ApplyPendingCommands`. THE HASH: what is pending - emitted in the last tick and not yet delivered, which is what
            the checkpoint at the top of a tick sees - is folded after the `PhysicsSettings` terms and before the contributors, one mixed
            value per event added into a sum with the count beside it, so emission order is not state, and only when something is pending;
            a registry that never emits hashes as it did. A script's queued destroy of an entity that has an id emits an `ENTITY_DESTROYED`
            whose source is the id, before the entity goes (so the event names an entity that no longer exists when it is read), when the
            destroy is applied inside a tick; a native `registry.destroy()`, `registry.clear()` and a destroy applied outside a tick emit nothing.
            The destroyed events of a tick are emitted in id order, once per entity, and not in the order the destroys were queued (script
            order, which depends on how components were added): the bound keeps the first 4096 events emitted, so with more than that many
            destroys in one tick the events kept were the first 4096 QUEUED and the hash followed script order, from an emit nobody wrote;
            they are now the lowest ids, whatever the queue order (found in the review of the first S6 commit, fixed in the fix pass).
            The queue holds RAW stable ids and never a token, so the scene generation cannot reach the hash. Not changed: the order
            of a tick's layers and `ContactTracker::Update` (layers first, so a layer reads the previous tick's contacts and a script the
            current one; S1's to move).
Affects:    Penumbra and Magic Portals: no use found (see the summary above); both build a `SupersonicApp`, so the two calls run in their
            tick and do nothing: a sort of an empty list and one lookup of the scene generation. A game that creates its own `SupersonicApp`-less
            loop and calls `ScriptEngine::ApplyPendingCommands` emits nothing, by design.
To do:      Nothing. To emit from a native layer, do it from `OnFixedUpdate`. A source that lives in the frame (audio finished, a UI value
            changed, an animation event) latches per tick and emits from the tick, as `UIInput::BeginTickClicks` latches clicks; the cards
            that add those sources carry that work. A game with its own simulation loop that wants events calls `BeginTick` and `EndTick`
            around its tick.
Fallout:    None expected. `StateHash`'s header now says what is state: a group and a pending event are, a name is not.
Migrator:   none.
Switch:     none needed: nothing emits unless a script, a layer or a destroy does, and an empty queue adds nothing to the hash.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb): `test_events` (216 checks) passes. Before the change it did not compile (no `core/EventQueue.hpp`).
            Mutated one at a time, each fails the case that pins it (the delivery sorted by source alone, `Emit` allowed outside a tick, the bound off by
            one, a replacement not clearing the queue, no `SCENE_LOADED`, the hash without pending events or with an order-dependent fold, the token stored as
            a source, a destroy that does not emit and one that emits outside a tick; numbers in the summary). The two calls in the tick have run through the
            real app: `tools/verify-replay.sh --scene assets/scenes/SignalDemo.scene` reproduces 180 of 180 and catches a corrupted checkpoint, and the listeners
            log `the scene was loaded`, `ping #0` to `ping #4` and `an entity was destroyed`. With `BeginTick` removed, or moved above `stepRecording`, a replay
            of the correct recording diverges at tick 60; with `EndTick` removed it does not (see the summary), and the replay does not hold the delivery
            order or a delivery one tick late (`test_events` does). No suite can construct `SupersonicApp`. The destroyed events' id order:
            `testDestroyedEventsPastTheBoundAreTheLowestIdsWhateverTheQueueOrder` failed 2 checks before and passes. Not run: MSVC, a second CPU, both games.

### Groups and lookup by name: `GroupsComponent`, `EntityLookup` and the scene key `Groups`    95c34cf, fix pass 0c351aa    28 November 2026
Level:      Data (additive), Compile (additive), Behaviour
Changed:    New `GroupsComponent {std::vector<std::string> names}`: group names, kept sorted ascending by byte, unique and non-empty by every
            mutator (`add`, `remove`, `normalise`), the last remove taking the component away so that "no groups" has one spelling. New optional
            scene key `"Groups": ["a", "b"]`, written directly after `Tag` and only when an entity has any, from a canonical copy of the
            names; the reader NORMALISES what it reads (a scene edited by hand or merged with `"b", "a", "b"` loads as `a`, `b` and hashes like
            the sorted one; a non-string, an empty name and a value that is not a list are dropped). `ComponentCodec::Write` is also what a prefab
            save and the editor's duplicate use, so groups travel with both; the prefab file stays at `kPrefab` (an additive optional key), and an
            older build reads the file and ignores the key. The state hash folds each entity's names (sorted and unique, length-prefixed, after its
            other terms) when it has any. Inspector: a row of chips under the tag, a click removes a group, a box adds one. New
            `EntityLookup` (`src/core/EntityLookup.hpp`): `FindByName`, `FindAllByName`, `InGroup`, `FindInGroup`, `AddToGroup` and
            `RemoveFromGroup`. `TagComponent` is the name, unchanged: no rename API and no uniqueness rule. A lookup SCANS (the engine mutates components through
            references so no signal fires, and a game assigns `tag.tag` directly, so a maintained index would go stale silently): cost is
            the number of entities that have a tag or a group, so find once and keep the handle. Lists come back in the canonical order (stable
            id ascending, an id-less entity after every one that has an id, by index). A script's group change is queued to the tick boundary.
Affects:    Penumbra and Magic Portals: no use found; neither reads or writes the key (neither uses scenes). Their own tag scans are unchanged.
To do:      Nothing. A game that edits `GroupsComponent::names` directly calls `normalise()` afterwards (the writer and the hash cope, the
            mutators and `EntityLookup` assume it). A game that finds entities by a name it changes while it runs registers a `StateHash` contributor for
            the names; `TagComponent` is authored data and is not hashed.
Fallout:    None expected. `test_serialize`, `test_undo` and `test_determinism` gain one case each; `test_lookup` is new.
Migrator:   none: a scene without the key loads with no groups, and the one a world with no groups writes is the bytes it was.
Switch:     none needed.
Verified:   Cloud (GCC 13.3, Release, WERROR): `test_lookup` (151 checks) passes, and `test_serialize` (687), `test_undo` (163) and `test_determinism` (194) with their new
            cases; `test_determinism`'s pins are unmoved. Before the change `test_lookup` did not compile (no `core/EntityLookup.hpp`, no `GroupsComponent`).
            Mutated one at a time: the reader not normalising (3 checks), the writer not canonical (2 in `test_serialize`), the hash without groups (3), a lookup
            ordered by index and not id (6), `Empty()` and `Clear()` ignoring group ops (10 and 1), group ops in queue order (2), a name cut through a letter (1),
            `findAllByName` answering the written count (1), the id check on a queued op removed (2). A scene with `Groups` written by the engine
            (`SignalDemo.scene`) loads and re-saves to the same bytes (`test_events` compares them with the file) and replays (see the summary).
            Not run: MSVC, the Inspector's chips driven by a person, both games.

### The script ABI 14.0, the tick-scope fixes and the layer seam (S4), in one place: what a game does and what moves    2a5d051 49ca60a 5ea68af 65bba76, fix pass 826db61    28 November 2026
Level:      Compile, Behaviour, Data, Build (the three entries below, one per commit, and this summary)
Changed:    The script plugin ABI takes its one major bump, to 14, with a minor beside it, and two input channels that scripts read inside a
            tick stop being per-frame. What follows from it, one entry each: `Input::TickMouseDelta` and a latched text-field Enter, which a
            recording now stores per tick (2a5d051); the ABI itself - every plugin rebuilt, a plugin of 13 refused naming both versions, a
            required `SupersonicScriptPluginMinor`, entities as 64-bit `SupersonicEntity` tokens, pins that are no longer compiled out,
            `getPosition`, `getWorldPosition`, `setPosition` and a log block, a script's own transform written back after the last script of
            the pass, and `GameScripts` built with narrowing as an error (49ca60a); and `EngineLayer::OnSceneChanged`, driven by
            `LayerStack::SyncScene` from the registry's scene generation (5ea68af). Values that move: none that an engine hash holds.
            `MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after, X2's four, and
            `test_determinism`'s `kCanonical` 9336017844395371136, both recorded trails and the id-seeded 912080616527429447 are untouched. What
            moves is `test_scripts`' pins (version 14; the world block 9 to 13 pointers; `entityId` at 48 where it was at 44), the `mouse` value a
            recording holds for a tick whose frame ran other than one tick, and the hash of a scripted world in a registry that was not in
            use, which a script's handoff now puts in use. Three conditions that the shorthand "an entity is a token" hides. A token is not a
            promise across a scene change: it carries the scene's generation, so one made before a load, an undo or a Stop names nothing
            afterwards, and the id inside it follows X2's rule (reissued after a load puts the counter back), so a script that must recognise an
            entity across scenes keeps its own record. Handing an entity to a script gives it an id: the script's own, a raycast hit and a
            contact partner, in the order the engine hands them out, and that is deterministic in a run and its replay. And `setVelocity` and
            `addForce` are still immediate and order-dependent, now named as such in the header: a scripted world that uses them cannot claim a
            saved game equals the live one, whatever the ids (the card's open question, left for S2). A review fix pass followed the
            three commits; its changes are the last paragraph of the ABI entry (a plugin refused at launch is logged, `CheckPlugin` names
            every missing symbol, `getWorldPosition` costs the depth, `GameScripts` builds with `-ffp-contract=off`) and the header now
            says which functions are tick, queued, frame and immediate, and that three reads callable inside a tick are frame.
            THE MINORS THAT FOLLOW 14.0, which the later cards append WITHOUT another major (the plan's contract: the order and the
            owning card of each, numbered when its card merges, with its functions filed in the header's history when it does; every
            entity parameter is a `SupersonicEntity`, no slot changes signature or meaning, members are only appended):
              14.1  [S6]                lookup and events blocks; event kinds USER 0, ENTITY_DESTROYED 1, SCENE_LOADED 2
              14.2  [S7, S8]            S7's time block (requests only), S8's random block (named streams, a per-entity flag)
              14.3  [S1, S3, X1, S2]    physics and world appends: raycastEx, isGroundedEx, contactAtEx, a layer lookup,
                                        ignoreCollision (S1, leaving the old slots as they are); multi-hit, overlap, shape-cast (S3, X1);
                                        the character block (S2)
              14.4  [S5, S6]            spawnPrefabEx (an X2-reserved token), setActive, isActive, setParent (queued); parentOf, childrenOf
              14.5  [S10, S11]          the audio block (handles from the AudioLedger; wasFinished a one-tick edge) and AUDIO_FINISHED
              14.6  [S12, S13, S14]     input appends (padConnected; rumble, vibrate: outputs) and ui appends (value widgets, setImage),
                                        UI_VALUE_CHANGED; no focus query, because focus is live state that is not recorded
              14.7  [S19, S20]          the globals block, a last-load-failed flag, queued save and load requests
            Later and in no wave yet: S16 camera shake and follow, S18 animation events, sockets and tween, S27 emitter control, S22a
            debug draw, S9 window and fullscreen, S24 path queries. The same table is in the header's history comment.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): neither uses the plugin ABI, the replay, a text field, `TickMouseDelta` or
            `OnSceneChanged`; both build a `SupersonicApp` and override only `Name`, `OnAttach`, `OnDetach`, `OnFixedUpdate` and `OnUpdate`
            of `EngineLayer`. Magic Portals calls `Input::BeginTickInput()` from three test files (the entries give the lines), which behaves
            as before for everything they read. Terms and files are in the three entries; the clones were read as they stand (HEADs d4725ea
            and a010145), and their pins are the engine commits above.
To do:      Build both against the new engine and run each game's own suite once (see Verified), expecting no change.
Fallout:    None expected for either game. Engine suites that moved on purpose: `test_scripts` (the pins above), `test_input`, `test_uiinput`,
            `test_replay`, `test_layerstack` and `test_hotreload` (new cases), `test_entityids` (one case drives its spawn through the ABI
            block instead of from a scripted driver entity, because the driver now gets an id: no assertion changed), and the new
            `test_scriptabi`. That must not move: `test_determinism`'s pins.
Migrator:   none; a plugin is rebuilt, not converted. The loader still reads every recording and scene it read.
Switch:     none for the ABI (the minor lets an older plugin of 14 keep loading); `MouseDelta()` stays for per-frame use.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb), at the tip: every target builds with no warning (a second `ninja` finds
            no work) and `GameScripts` builds under `-Werror=conversion`; all 70 ctest entries pass with `SUPERSONIC_REQUIRE_DEVICE=1`
            (`test_device` ran, 69 checks); `tools/check.sh docs` passes with 69 suites; `tools/verify-replay.sh` on `MainScene` reproduces
            180 of 180 and catches a corrupted checkpoint at tick 180 (checkpoints as above); `tools/verify-frames.sh` on `AllPasses` renders
            the same picture twice and a different one 20 frames later; last lines `test_scriptabi` 388 checks (196 before the fix pass), `test_hotreload` 50 (40),
            `test_scripts` 58, `test_layerstack` 69 (47), `test_input` 178, `test_uiinput` 95, `test_replay` 329, `test_entityids` 277,
            `test_determinism` 186. The fourteen suites S4 and X2 touch (the nine of X2's list, `test_scriptabi`, `test_scripts`,
            `test_hotreload`, `test_layerstack`, `test_input`) pass under ASan, UBSan and LSan, built at 5ea68af (RelWithDebInfo,
            `-D_GLIBCXX_ASSERTIONS`; the other suites are not built in that tree; later commits change comments, documents and the sample
            plugin); with both validity checks of `TokenOf` and `EntityIds::Assign` removed, the contact-exit case fails four checks there
            (with only `TokenOf`'s removed it passes: X2's `Assign` refuses a dead handle itself, which the card did not know). Mutations
            of the gate, a world initialiser, the write-back, the frame cache, the position order, `Push`, the callback, and the frame's
            mouse delta and submit (in the accessors at first; the fix pass made them in the ABI slots too, which no suite had caught) each
            fail the case that pins them (the numbers are in the three entries and the fix pass paragraph of the ABI entry). A real plugin through the real app:
            `GameScripts.so`'s `MouseTurnScript` on an entity added to a copy of `MainScene`, and a recording whose tick 30 carries a
            hand-added `mouse 41200000,40a00000`, replays "180 of 180" three times; with the movement changed to 11 pixels or deleted it
            diverges at tick 60 (`got 1818272511593732414` and `9319146353072875260`). No committed `.spv` changed. Not run: MSVC (the plugin
            target's `/we4244 /we4267`, the pins on a 32-bit ABI), the Windows hot-reload loop with a real DLL and a stale one, the
            validation-layer tree (S4 draws nothing), a mouse recorded live (no pointer to move under Xvfb) and mouse look by eye at two
            refresh rates, a second CPU, Clang, the games' suites, and the editor driven by a person (the app's one `SyncScene` line has run in
            a replacement once, through a throwaway layer and a scene manager load - see the ABI entry's fix pass paragraph - and an undo and a Stop are
            still the editor's). The local agent's list, with each command
            and the value to expect, is [docs/planning/2026-11-28-s4-local-handoff.md](docs/planning/2026-11-28-s4-local-handoff.md).

### A layer is told when its scene was replaced: `EngineLayer::OnSceneChanged` and `LayerStack::SyncScene`    5ea68af    28 November 2026
Level:      Compile (additive), Behaviour
Changed:    A scene load, an editor undo or redo, Stop after Play and a New scene all clear the registry and refill it from a file, so
            every entity handle a layer kept names nothing afterwards or, because EnTT recycles slots, something else; the app told the
            editor and no layer. New virtual `EngineLayer::OnSceneChanged(entt::registry&)`, with an empty default body. `LayerStack` now stores,
            beside each layer, the `SceneGeneration` that layer was last told (the counter every successful load bumps), and the new
            `LayerStack::SyncScene(registry)` calls `OnSceneChanged` on each layer whose stored generation differs from the registry's: once
            per layer however many scenes passed, in push order, walking by index so a layer pushed from inside the callback is handled. `Push`
            records the current generation after `OnAttach`, so a layer is not told about the scene it was built for. `SupersonicApp` makes the
            one call (`m_layers.SyncScene(m_registry)`), once a frame before its tick loop, and that covers a script's `loadScene`, a New scene,
            undo, redo and Stop with no wiring at the sites that cause them. `LayerStack`'s storage is now a vector of a private `Slot`
            (layer plus generation) where it was a vector of `unique_ptr`; it was private, and `Push`, `Clear`, `FixedUpdate`, `Update`, `Size`,
            `Empty` and `At` behave as before. Documentation: `EngineLayer.hpp` lists what a layer can reach through the registry's context
            (`ContactTracker*`, `SceneManager*`, `WindowControl*`, `RenderScaleControl*`, `WorldShapes*`, `ScreenOverlay*`, `UIImageStore*`,
            `MeshRegistry*`, `TextureRegistry*`, and a read-only `const RenderSystem::Stats*`) and ARCHITECTURE.md 8b says how the notice works.
            No pre-physics hook (`OnPreFixedUpdate`) is added: nothing asks for one.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): both layers override only `Name`, `OnAttach`, `OnDetach`, `OnFixedUpdate`
            and `OnUpdate` (Magic Portals `game/MagicPortalsLayer.hpp:329-334`, and the two other layers it pushes in `game/Route.hpp` and
            `game/LevelVisit.hpp`; Penumbra `game/PenumbraLayer.hpp`), so a new virtual with a default body compiles unchanged and neither
            layer is called anything new. Searched the clones as they stand (HEADs d4725ea and a010145) in `game/`, `tests/`, `CMakeLists.txt`,
            `tools/` and `cmake/`: `OnSceneChanged`, `SyncScene`, `SceneGeneration`, `LayerStack`, `m_layers`: 0 files in either. Both games
            build a `SupersonicApp` and push layers into it; neither holds a `LayerStack` of its own.
To do:      Nothing for either game. A layer that keeps entity handles across a scene change can now override `OnSceneChanged` and look its
            entities up again (by the stable id it kept, `EntityIds::Find`), instead of finding out by a stale handle.
Fallout:    None expected for either game; the callback is empty for every existing layer. Engine: `test_layerstack` gains two cases.
Migrator:   none.
Switch:     none needed: a layer that does not override the callback is called and does nothing.
Verified:   Cloud (GCC 13.3, Release, WERROR): `test_layerstack` (47 checks) passes with the two new cases. Before the change it did not compile
            (`OnSceneChanged` did not override anything and `SyncScene` did not exist). With `Push` taking generation 0, a layer pushed into
            a scene was told about it (5 failures); with the callback never called, 10. No suite can construct `SupersonicApp`, so the one line
            it owns has no test of its own: it is exercised only by running the app, and the closing S4 entry says what ran. Not run: the editor driven
            by a person (a layer told after undo, after Stop); the games' suites.

### The script plugin ABI is 14.0: 64-bit entity tokens, a required minor, unconditional pins, and position access that no longer depends on script order    49ca60a, fix pass 826db61    28 November 2026
Level:      Compile, Behaviour, Build
Changed:    The one major bump of the script plugin ABI (13 to 14) that the plan's cards wait on, and from it a version of two
            numbers: a plugin of ABI 14 and any older MINOR keeps loading when later cards append functions. Every plugin must be
            rebuilt now. The engine refuses an old one and says so: `plugin API version 13 does not match engine version 14; rebuild
            the plugin against this engine's header` (a plugin of 14 built against a minor above the engine's is refused as
            `plugin API 14.N is newer than the engine's 14.0`). A plugin exports THREE symbols and all are required:
            `SupersonicScriptPluginVersion`, the new `SupersonicScriptPluginMinor` and `SupersonicScriptPluginRegister`; the header
            macro `SUPERSONIC_SCRIPT_PLUGIN_EXPORTS` defines the first two from the header the plugin was compiled against, and a plugin
            of 14 with no minor export is refused naming it (never read as minor 0). `SupersonicScriptHost` gains `apiMinor`.
            Compile, the slots: every entity parameter and result is now `SupersonicEntity`, a 64-bit opaque token (the entity's stable id
            in bits 0-52, the scene's generation in bits 53-62; 0 means none) where it was the EnTT handle as an `unsigned int`:
            `physics.raycast` (ignore and `outEntity`), `physics.isGrounded` (ignore), `animation.play` and `isPlaying`, all seven
            entity-taking `ui` functions, `data.param`, `getState` and `setState`, `world.contactCount`, `contactAt` (`outOther`),
            `destroyEntity`, `getVelocity`, `setVelocity`, `addForce`, and `SupersonicScriptContext::entityId`. The old "none" of
            `0xFFFFFFFF` is gone: it is not a token and names nothing, and 0 is none. A token of a destroyed entity, of a scene that
            has since been replaced (a load, an undo, a stop), or one a script made up names nothing and every function answers for it
            as for 0; a contact Exit whose partner was destroyed reads `outOther` as 0. Context layout: `unsigned int reserved0` at 44,
            `entityId` (64 bits) at 48, the pointer blocks from 56 (they were from 48), and a `log` pointer appended; the context is 112
            bytes on a 64-bit build (96 before), the world block 13 pointers (9 before), the host 4 (3). Appended in 14.0: `world.entityValid`,
            `getPosition` (the local position), `getWorldPosition` (composed from the locals with `getModelMatrix`, never the
            once-per-frame world-matrix cache) and `setPosition` (queued to the tick boundary; conflicting writes to one entity resolve by the
            target's id and then the bit patterns of the position, the greatest applied last), and a new `SupersonicScriptLog` block with
            `message(level, text)` routed to the engine's log under the `Script` category. The layout pins at the foot of the header were
            wrapped in a conditional on the version being exactly 10 and compiled to nothing from 11 on; they are now unconditional, one
            frozen offset per minor and the current size of each block, and `test_scriptabi` fails if a conditional returns.
            Behaviour, three meanings changed under the bump: `input->mouseDelta` is the movement since the previous TICK (the
            2a5d051 latch), where it was the frame's, so a mouse-look script receives all of the motion once instead of a refresh-rate-dependent
            share of it; `ui->wasSubmitted` is the tick's Enter and is 0 on a replayed tick; and a script's own position, rotation and scale are
            written back to the registry after the LAST script of the pass instead of after each, so no script reads a transform another
            script changed in the same pass: a later script's `raycast`, `isGrounded`, `getPosition` and `getWorldPosition` see the world
            as it stood when the pass began, whatever order the scripts run in (pool order, which depends on how components were
            added). Handing an entity to a script gives it an id if it had none, at that moment and in the order the engine hands entities out
            (the script's own, a raycast hit, a contact partner), and `EntityIds::Assign` puts a registry that was not in use in use: the
            state hash of a scripted world in such a registry then seeds those entities by id and folds the counter (X2's hash entry), and the
            text it writes carries ids. `SupersonicApp`'s own registry is already in use and a scene it loads already numbers every
            entity, so its hash and files do not move from this. C++: `ScriptEngine::MakeBlocks`, `TokenOf`, `EntityOf`,
            `PendingCommands::PositionOp` and `positionOps` (listed in `Empty` and `Clear`), `HotReloadEngine::CheckPlugin` and
            `PluginVerdict`. Build: the sample plugin target `GameScripts` compiles with `-Wconversion -Werror=conversion` (GCC, Clang) and
            `/we4244 /we4267` (MSVC), because narrowing a 64-bit token into an `unsigned int` raised no diagnostic under `-Wall -Wextra`
            or `/W4`; the sample as it stood at 13, keyed by an `unsigned int`, compiles clean against the 14 header and `-Wconversion`
            names the line (measured with GCC 13.3). The sample plugin itself: exports through the macro, keys its click counts by the
            token, and `BobScript` takes its phase from the token's low bits, which are the stable id (ids start at 1, EnTT indices at
            0), so every entity running `BobScript` shifts phase by one step; no shipped scene uses it.
            Review fix pass, same ABI, nothing that a plugin built against 14.0 has to change. A plugin refused AT LAUNCH is now
            logged: `WatchPlugin` kept a permanent refusal as the status string and said nothing, and `Poll`, which logs, only looks
            at a file that changed while the engine runs, so a game started beside a `GameScripts` of the last major - the case this
            bump exists to create, and a packaged game has no Statistics panel to show a status in - had no scripts and no line
            saying why. It is now one `ERROR [HotReload]` line, in the console and in `supersonic.log`, and not repeated. `CheckPlugin`
            names every missing symbol in one message (a plugin of 14 with neither the minor nor the register was told about the
            register, and about the minor only after a rebuild); a plugin whose version names another major is still not told about
            a minor it could not have had. `getWorldPosition` costs the depth of the hierarchy, as the header says: its cycle guard
            rescanned the chain for every ancestor and nothing is memoised on this path, so a call at the bottom of a chain 32000
            deep took 168 ms (11 ms at 8000: the square) and takes 2.5 ms (0.7 ms); the answer is the same bit for bit in every case,
            a cycle included (the guard keeps the transform pass's rule: stop at the first parent already in the chain). The header
            now says which functions are tick, queued, frame and immediate, and that three reads can be called inside a tick and are
            FRAME - `ui->isHovered`, `ui->getText` and `input->cursorMode`: live, not recorded, not reproduced by a replay, so a script
            that lets one decide what the simulation does cannot be replayed (which is why the sample's `MouseLookScript`, gated on
            `cursorMode`, does nothing in a hidden or replayed run); the sentence that nothing frame-scoped is exposed to tick code
            is withdrawn. The token's generation field wraps: a token is recognised as old for 1022 scene replacements, and the
            1023rd can let a very old one name the entity of the same id again, which an editor session reaches (every undo, redo and
            Stop is one replacement). Build: `GameScripts` compiles with `-ffp-contract=off` (MSVC `/fp:precise`). The core's flag is
            PUBLIC on `SupersonicCore` and a plugin links none of it, so the sample's arithmetic was left to the compiler's default,
            which on arm64 (clang) and on GCC with FMA enabled fuses `a*b+c` into one rounding where the source says two: measured on
            `MouseTurnScript`'s own two lines, clang for arm64 emitted `fmsub` and `fmadd` and now `fmul` with `fsub` and `fadd`, and GCC
            `-mfma` emitted 18 fused operations over the sample and now none. On baseline x86-64, which has no FMA, the code is the
            same as before and no recorded value moves.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): neither uses the plugin ABI. Searched in the clones as they stand
            (HEADs d4725ea and a010145) in `game/`, `tests/`, `CMakeLists.txt`, `tools/` and `cmake/`, code and build files (`.cpp`, `.hpp`,
            `.h`, `.txt`, `.cmake`, `.sh`, `.bat`, `.yml`): `ScriptPluginApi`, `SupersonicScript`, `SupersonicEntity`, `ScriptComponent`,
            `ScriptRegistry`, `ScriptEngine`, `HotReloadEngine`, `GameScripts`, `SCRIPT_PLUGIN`, `BUILD_EDITOR`, `PendingCommands`,
            `MakeBlocks`: 0 files in either (prose mentions exist in their planning documents and are not code). Neither builds the plugin
            (the option is off for a subproject). Both override only `Name`, `OnAttach`, `OnDetach`, `OnFixedUpdate` and `OnUpdate` of
            `EngineLayer` (Magic Portals `game/MagicPortalsLayer.hpp:329-334`; Penumbra `game/PenumbraLayer.hpp`), none of which changed.
To do:      Nothing for either game. A plugin author: rebuild against the 14 header; replace the hand-written version export with
            `SUPERSONIC_SCRIPT_PLUGIN_EXPORTS` (or add `SupersonicScriptPluginMinor`); change every `unsigned int` entity variable and
            every container key to `SupersonicEntity` - the compiler will not necessarily tell you, so build with `-Wconversion`; test for 0
            instead of `0xFFFFFFFF`; do not keep a token across a scene change; read mouse movement as per tick and do not scale it by
            the tick length; and if a script depended on reading another entity's transform after that entity's script had run in the same
            pass, read it from the next tick instead. A plugin keeping per-entity state keyed by the old handle: key it by the token.
            A plugin that does simulation arithmetic and is built for arm64, or with FMA enabled, builds with `-ffp-contract=off`
            (MSVC `/fp:precise`), or its hashes differ between machines; `GameScripts` shows where. A script that decides what the
            simulation does from `ui->isHovered`, `ui->getText` or `input->cursorMode` is not replayable: gate on the tick's values.
Fallout:    Neither game's suites are expected to move. Engine: `test_scripts`' pins moved on purpose (version 14; the world block 9 to 13
            pointers; `entityId` at 44 to 48, with `reserved0` at 44) and are the only existing assertions that changed value. One existing
            case changed how it is driven and none of its assertions: `test_entityids::testAReservedIdIsHonouredByAQueuedSpawn` queued its spawn
            from a scripted driver entity, which is now handed a token and so is given id 1 and turns a registry that was not in use on - the
            very behaviour above - so it queues the spawn through the same ABI function (`MakeBlocks(registry).world.spawnPrefab`) with no
            driver; every `CHECK` in it is as X2 wrote it and the suite still runs 277 checks. `test_determinism` (`kCanonical`, the three
            recorded trails and the id-seeded 912080616527429447) did not move; no engine suite has a hash that moved. New: `test_scriptabi`
            (196 checks, 388 after the fix pass) and four plugin libraries built beside `test_hotreload` from one source
            (`tests/hotreload_plugin.cpp`); the fix pass took `test_hotreload` from 40 checks to 50 and `test_layerstack` from 47 to 69.
Migrator:   none: a plugin is rebuilt, not converted.
Switch:     none. Inside the major the minor lets an older plugin keep loading; there is no switch back to the old entity width, the
            frame's mouse delta, or the per-script write-back.
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb): every target builds with no warning, including `GameScripts` under
            `-Werror=conversion`; `test_scriptabi` (196 checks), `test_hotreload` (40, four real plugin libraries loaded through
            `dlopen`), `test_scripts` (58), `test_entityids` (277), `test_layerstack`, `test_input`, `test_uiinput`, `test_replay` pass.
            Before the change `test_scriptabi` and `test_hotreload` did not compile (no `MakeBlocks`, `CheckPlugin`, `SupersonicEntity`,
            `apiMinor`, `entityValid`, `SUPERSONIC_SCRIPT_PLUGIN_EXPORTS`). Mutations, each reverted: the engine's version compare removed
            (a version 13 plugin loads: `test_hotreload` fails 2 checks, `test_scriptabi` 4); a world initialiser left out as MSVC would
            compile it (`world: slot 12 is null`); the write-back made immediate again (3 failures); `getWorldPosition` read from the frame
            cache (4); the position ops left unordered (1). A version 13 plugin is refused with the message above, a plugin of 14 with no
            minor with the message naming `SupersonicScriptPluginMinor`, a 14.99 one with `plugin API 14.99 is newer than the engine's
            14.0`, and a refused rebuild leaves the running plugin loaded. Not run: MSVC (the `/we4244 /we4267` pair, the header's pins
            on a 32-bit ABI), the Windows hot-reload loop with a real DLL, the games' suites.
            Fix pass (GCC 13.3, Release, WERROR, lavapipe under Xvfb): every change in behaviour has a case that failed before it, and every
            case added for behaviour that was already right was shown to fail under a mutation of it. The launch refusal: 5 checks
            in `test_hotreload` (no line was logged); the missing-symbols message: 1 in `test_scriptabi`; the cost of `getWorldPosition`:
            four times the depth cost 15.3 times as much for a chain and 15.6 for a ring (11 ms to 168 ms), and 3.4 and 4.4 times after
            (0.7 ms to 2.5 ms); the pin guard, held against its own variants, fails 11 checks when it is made the one-spelling check it
            replaced. The slots the suites pinned only by their type were then mutated, each reverted: `input->mouseDelta` reading
            `Input::MouseDelta()` fails 3 checks, `ui->wasSubmitted` reading `submitted` 5, and each of the eleven conversion sites (in
            seventeen slots) that had no case of its own (`isGrounded`'s ignore, `animation.play` and `isPlaying`, the UI helper all seven UI slots go
            through, `param`, `getState`, `setState`, `contactCount`, `getVelocity`, `setVelocity`, `addForce`) made to take every token
            for "no entity" fails 1 to 9 (and one that casts the token to a handle instead of converting it, 1 to 4); the write-back
            made immediate again now also fails the ray and grounding cases (5 in all, 2 new). A real engine: `SupersonicEngine`
            started beside a version 13 `GameScripts.so` prints and logs the refusal once at launch; a throwaway layer pushed in a
            scratch `main.cpp` that asks the scene manager for a load is told once ("scene changed", at the tick it asked) and not
            for the scene it was pushed into, which is the one line `SupersonicApp` owns running for the first time in a frame that
            replaced a scene; `MouseTurnScript`'s replay through the REBUILT plugin (the new flag) reproduces 180 of 180 and diverges
            at tick 60 with the same two `got` values as before. `tools/verify-replay.sh` on `MainScene`: 180 of 180, the corrupted
            checkpoint caught at tick 180, checkpoints `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` as before.
            All 70 ctest entries pass; these nine pass under ASan, UBSan and LSan, built at the fix pass (`test_scriptabi`,
            `test_hotreload`, `test_layerstack`, `test_scripts`, `test_entityids`, `test_input`, `test_uiinput`, `test_replay`,
            `test_determinism`; the other suites of the 14 above were not rebuilt in that tree, and `tools/check.sh asan` itself was not run).

### The pointer's movement and a text field's Enter belong to the tick: `Input::TickMouseDelta` and a latched submit    2a5d051    28 November 2026
Level:      Behaviour, Data, Compile (additive)
Changed:    Two input channels that a script reads inside a tick were still computed once per FRAME, the defect that script ABI
            versions 11, 12 and 13 each fixed for one channel. The pointer's movement: `Input::MouseDelta()` is the difference of
            two positions per frame, so a frame that ran no tick threw its movement away and a frame that ran three handed the same
            movement to all three (a look script on a 144 Hz display against a 60 Hz tick lost most of its motion, and on a 30 fps
            display applied each delta twice). New `Input::TickMouseDelta()` latches it as the wheel already is: summed into a
            pending value every frame, handed whole to the next tick by `BeginTickInput`, zero to the other ticks of that frame,
            dropped by `DiscardPendingTickInput` when nothing is ticking, and the recorded value while a recorded tick is replayed.
            `Input::CaptureTickInput` now stores the tick's own movement where it stored the frame's, so a recording made across
            frames that ran other than one tick each holds different `mouse` values than one made before (the file grammar is
            unchanged and an old file replays what it recorded). `Input::MouseDelta()` is unchanged, and so is `CameraSystem`. A text
            field's Enter: `UITextFieldComponent::submitted` is true for one frame, so a frame that ran no tick lost the Enter and a
            frame that ran three answered a name box three times. New runtime-only `UITextFieldComponent::submitPending` and
            `submittedThisTick`, latched exactly as a button's `clickPending` and `clickedThisTick` are (`UIInput::BeginTickClicks`
            hands the Enter to one tick, `DiscardPendingClicks` drops it); a REPLAYED tick (`BeginReplayedTickClicks`) hears none,
            because typed text is not part of a recording, so a submit cannot be replayed. Neither field is serialised. Nothing a
            plugin script reads has moved yet: the script ABI still reads the frame values, and the commit that follows (ABI 14.0)
            switches `input->mouseDelta` and `ui->wasSubmitted` onto these, with the major bump that says so.
Affects:    Penumbra and Magic Portals, searched in the clones as they stand (HEADs d4725ea and a010145; engine pins 1a05128 and
            1fc77be) in `game/`, `tests/`, `CMakeLists.txt`, `tools/` and `cmake/`: `MouseDelta`, `TickMouseDelta`, `mouseDelta`,
            `UITextField`, `UITextFieldComponent`, `wasSubmitted`, `submittedThisTick`: 0 files in either. Penumbra reads the pointer
            through `Input::MousePosition()` (`game/PenumbraLayer.cpp:1383`, `game/render/InputMapper.cpp:339`), unchanged. Magic
            Portals calls `Input::BeginTickInput()` from its tests (`tests/test_mp_splashflow.cpp:72,91`, `tests/test_mp_desktop.cpp:487-719`,
            `tests/test_mp_layer.cpp:32317`): same signature, and the function now also moves a pending mouse delta to the tick value,
            which none of them read. Neither game's recordings carry a mouse delta they depend on.
To do:      Nothing for either game. A game of its own that reads `Input::MouseDelta()` inside `OnFixedUpdate` should read
            `Input::TickMouseDelta()` there: the first is the frame's and is wrong on the tick in the two ways above. A game that
            keeps recordings made by an older build: they replay what they recorded.
Fallout:    Engine only: `test_input` (4 new cases), `test_uiinput` (2), `test_replay` (1); nothing existing moved, and `test_determinism`
            (`kCanonical`, the recorded trails) and `MainScene`'s replay hash are untouched because that scene reads no input.
Migrator:   none needed: the recording grammar is unchanged and a file reads as before.
Switch:     none for the new values; `MouseDelta()` is still there for per-frame use.
Verified:   Cloud (GCC 13.3, Release, WERROR): `test_input` (178 checks), `test_uiinput` (95), `test_replay` (329) pass. Before the
            change the three suites did not compile (`Input::TickMouseDelta` and `UITextFieldComponent::submittedThisTick` did not
            exist). With `TickMouseDelta` returning the frame's delta, and with `BeginTickClicks` handing over `submitted` instead of
            the latch, the suites fail 5, 3 and 6 checks. The two games' suites: not run.

### Stable entity ids (X2), in one place: what a game does and what moves    9b379ed 5f9e593 8ff00a7 846aa4b 6cd1920, fix pass 8986650 f8394cf 9de203e 5c2a088    28 November 2026
Level:      Data, Compile, Behaviour (the five entries below, one per commit, amended by the fix pass, and this summary)
Changed:    An entity can now carry a stable 64-bit id that survives a save, a rollback and a replay made in another
            process, where its EnTT handle does not. It is opt-in per registry (`EntityIds::Attach`, or loading a file that
            carries ids), and `SupersonicApp` opts its own registry in. What follows from it, one entry each: scene format 3
            and `AssetVersion` split into `kScene` 3, `kPrefab` 2 and `kMaterial` 2 (9b379ed); the state hash seeds an
            id-bearing entity by its id and folds the counter (5f9e593); `EntityRef`, a described component field that
            refers to another entity (8ff00a7); the app's registry in use, the editor numbering what it creates, and the
            history and Play safety net (846aa4b); a UI click recorded by key, replay format 3, `TickInput::clicked` 64-bit
            (6cd1920). Two conditions that the shorthand "an id names an entity" hides. An id is not reissued while the
            scene stays loaded, and a LOAD puts the counter back where the file had it, so undo, Stop and a scene change
            do reissue (undo a creation and the next entity made takes the undone one's number); anything that must never
            mean two entities across loads keeps its own record. And a world restored from its own snapshot hashes like the
            live one only when the live registry already holds the `PhysicsSettings` a load installs (5f9e593 entry, with
            its To do). A fix pass after review also settled what an `IdComponent` a game puts on an entity by hand is
            (9b379ed entry) and that a change moving only the counter is not an undo step (846aa4b entry). Values that
            move: the hash of every scene the app loads (the engine's `MainScene`, fixed-step,
            checkpoint 0: 406f7f32fe5928a4 before, 4b4f6070b2b09b25 after; and the editor's own demo scene, started with
            no `--scene`, checkpoint 0: 885c00ae4a1b0f3f before, 65d3f5f984e9afec after), the text a scene saved by the app holds (ids,
            version 3), and a replay of an app-loaded scene that clicks a button (version 3). Values that do not move:
            `kCanonical` and the recorded trails of `test_determinism`, the hash of any registry that is not in use, the text
            such a registry writes (apart from the version number), and a recording with no id-keyed click (still version 2).
            Known gap, not closed here: the physics solver applies impulses in gather order, which is the view order of the
            collider pools, so a world restored from a save can resolve a pile-up differently from the live world it was
            saved from even when the ids and the hashes agree at the moment of restore. Ids give the key that would let
            the writer and the gather sort canonically; doing so moves physics results everywhere and is the owner's
            decision (the card's open question, and `HS18`).
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): neither uses the scene, prefab, material, state-hash,
            replay or editor code this touches (searched `game/`, `tests/` and `CMakeLists.txt` of both clones, terms listed
            in the entries), both build a `SupersonicApp` and load no scene, and both create every entity with a bare
            `registry.create()`. One thing to watch at the first build: Magic Portals declares `Input::TickInput` in 10
            test files and none names its `clicked` member (see the replay entry).
To do:      Build both against the new engine and run each game's own suite once (see Verified), expecting no change.
Fallout:    None expected for either game. Engine suites that moved on purpose: `test_serialize`, `test_materials`,
            `test_replay` (the version-1 click is the index key 2^62 + 4); that must not move: `test_determinism`'s
            `kCanonical` and trails, `test_undo`'s and `test_serialize`'s raw-registry round trips.
Migrator:   The loader: a version 2 scene, a version 1 or 2 recording and an unversioned prefab are read as they were.
Switch:     Do not call `EntityIds::Attach` and load no file that carries ids: the registry then behaves exactly as before.
            `SupersonicApp`'s own registry has no switch (the card's open question on a manifest key; the default is none).
Verified:   Cloud (GCC 13.3, Release, WERROR, lavapipe under Xvfb), measured at the tip of the fix pass (the later
            commits changed tests, comments and documents; the behaviour is that of f8394cf): every target builds with no
            warning (a second `ninja -j2` finds no work); all 68 ctest entries pass with `SUPERSONIC_REQUIRE_DEVICE=1`
            (`test_device` ran, 64 checks); `tools/check.sh docs` passes with 67 suites; `tools/verify-replay.sh` on
            `MainScene` reproduces 180 of 180 ticks and catches a corrupted checkpoint at tick 180 (checkpoints
            4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0, as in the entry for 846aa4b); the nine
            suites this touched (`test_entityids` 277 checks, `test_serialize` 682, `test_determinism` 186,
            `test_componentfields` 108, `test_undo` 155, `test_hierarchy` 124, `test_replay` 316, `test_uiinput` 85,
            `test_materials` 437) pass under ASan, UBSan and LSan, rebuilt at this tip (RelWithDebInfo,
            `-D_GLIBCXX_ASSERTIONS`; the other suites are not built in that tree); a hand-added id-keyed click
            (`t 30 click 19`, version 3) on a scratch copy of `MainScene` with a button replays to "CLICKED 1", the
            button's index key and no click leave "CLICK ME", and a corrupted checkpoint is caught at tick 120 (the
            recipe is in the card); no committed `.spv` changed. Not run: MSVC, a real GPU, a second CPU, Clang, the
            games' suites, and the editor by a person (Create menu, Duplicate, Undo, Redo, Play, Stop and the
            Inspector's `ID` line and `EntityRef` widget). The local agent's list, with the commands and the values to
            expect, is in the card (`docs/planning/2026-11-27-plan/cards/X2.md`, "For the local agent").

### A recorded UI click is keyed by the button's stable id: replay format 3 and `TickInput::clicked` is 64-bit    6cd1920    28 November 2026
Level:      Data, Compile, Behaviour
Changed:    A click in a recording named its button by EnTT index, which is a slot, and slots are reused: a process that
            had churned entities before it loaded the scene put the button at a different index than a fresh one did, and
            the same recording then clicked another button. A click is now recorded as a 64-bit key: the button's stable
            id when it has one, else 2^62 plus its index (an id is at most 2^53 - 1, so they cannot collide). The replay
            file grammar becomes one union version 3 and the writer emits the lowest version that can express what it
            holds: a recording whose clicks are all index keys (a registry with no ids, no clicks at all) is still
            version 2, byte for byte as before, and a click with an id key makes it version 3. The reader accepts 1 to 3
            and refuses 4. A version 3 file's click entries are keys; a version 1 or 2 file's are plain indices and are
            read as index keys, which is what they were. A click entry that is neither an id (1 to 2^53 - 1) nor a flagged
            32-bit index in a version 3 file, or a click above a 32-bit index in a version 1 or 2 file, is now a corrupt
            file and is refused (it was cut to 32 bits and accepted).
            Compile: `Input::TickInput::clicked` is `std::vector<uint64_t>` (was `uint32_t`); `UIInput::ClicksThisTick`
            returns `std::vector<uint64_t>`; `UIInput::BeginReplayedTickClicks` takes `const std::vector<uint64_t>&`; new
            `UIInput::ClickKeyOf` and `UIInput::kIndexKeyFlag`.
            Behaviour: a replay of a session recorded in this app (the 846aa4b entry, directly below this one, puts the
            app's registry in use) is a version 3 file as soon as a numbered button is clicked, so it cannot be read by
            a build before this one.
Affects:    Penumbra (pin 1a05128): no use found. `InputRecording`, `TickInput`, `ClicksThisTick`,
            `BeginReplayedTickClicks` and `UIInput::` are named in no file of `game/`, `tests/` or `CMakeLists.txt`.
            Magic Portals (pin 1fc77be): `InputRecording`, `ClicksThisTick`, `BeginReplayedTickClicks` and `UIInput::` are
            named in no file; `Input::TickInput` is declared in 10 test files (`tests/test_mp_splashflow.cpp`,
            `test_mp_restart.cpp`, `test_mp_langlayer.cpp`, `test_mp_desktop.cpp`, `test_mp_pictures.cpp`,
            `test_mp_contact_order.cpp`, `test_mp_startflow.cpp`, `test_mp_picker.cpp`, `test_mp_layer.cpp`,
            `test_mp_routes.cpp`) and none of them names its `clicked` member (the one hit for the word is a comment,
            `test_mp_layer.cpp:33415`), and none brace-initialises a `TickInput` positionally (searched for a braced
            initialiser after a `TickInput` name: none), so those files should compile unchanged. Its `--replay` option
            (`engine.replayPath`, `game/RunKind.hpp:43`) is the engine's launch flag, and the game reads no
            recording itself.
To do:      Nothing for either game beyond building; Magic Portals' 10 files are the ones to watch at the first build. A
            game that keeps recordings: a version 2 file still reads; re-record any made in the app, since their hashes
            moved in 846aa4b, the entry below this one.
Fallout:    Engine: `test_replay` (the version-1 hand-written file's click is now the index key 2^62 + 4 where it read 4;
            two new cases: a click recorded in a churned registry replays on the same button in a fresh one, and the
            format 3 boundaries), `test_uiinput` (two new cases). Neither game's suites are expected to move.
Migrator:   The reader: a version 1 or 2 recording is read as it always was. There is no tool to rewrite one as 3.
Switch:     A recording of a registry with no ids is written as version 2 exactly as before, which is the only switch.
Verified:   Cloud (GCC 13.3, Release, WERROR): `test_replay` and `test_uiinput` pass; before the change 12 checks of
            `test_replay` and 1 of `test_uiinput` failed (the churn case named another button in the fresh registry, the
            writer said version 2, the reader refused version 3). `tools/verify-replay.sh` on `MainScene` (GCC 13.3,
            lavapipe under Xvfb, Release): records 180 ticks, replays them ("Replay reproduced 180 of 180 recorded
            tick(s) across 4 checkpoint(s)") and catches a corrupted checkpoint at tick 180. The id-keyed click path was
            crossed by hand on a copy of `MainScene` with a button and `ClickCounterScript` added: the recording (version 2,
            no clicks) was turned into version 3 with `t 30 click 19` (the button's id, file order); replayed with
            `--screenshot-ui`, the button reads "CLICKED 1" with the id key and "CLICK ME" with no click and with the
            button's index key `2^62 + 18` (an id-bearing button is not matched by its index, on purpose), all three
            "Replay reproduced 180 of 180" (a click changes no hashed state), and a corrupted checkpoint in the click
            replay is caught at tick 120. Games' suites: not run.

### The app puts its registry in use: every scene it loads gets entity ids, and the editor numbers what it creates    846aa4b    28 November 2026
Level:      Behaviour, Data
Changed:    `SupersonicApp` calls `EntityIds::Attach` on its registry, so the editor and every packaged game run in an
            in-use registry. With no id handed out yet that changes no hash and no file; the first scene the app loads
            (the editor, `--scene`, a game's startup scene, a script's `loadScene`, Stop and undo) gives each entity an id
            in file order if the file has none, so the saved text now carries `"Id"` keys and a `"NextEntityId"`, and
            `StateHash` seeds those entities by id and folds the counter (the 5f9e593 entry, two entries below). Hash values of every scene the
            app loads move once, and a recording made before this commit is void against it. The values for the engine's
            own `assets/scenes/MainScene.scene`, `--frames 180 --fixed-step --hidden`, GCC 13.3 on lavapipe, checkpoints
            0, 60, 120, 180 of a fresh recording:
                before  406f7f32fe5928a4  34036de0540bcb20  3a5ec923493b0ed8  221931bf1fae63a7
                after   4b4f6070b2b09b25  d6a63d7ced40b341  a2a03d74d31e2069  146038be260a03e0
            (the scene is unchanged, still version 2 on disk; the load numbers it.) The editor's own demo scene, the one
            it builds when it is started with no `--scene` (`--hidden --frames 30 --fixed-step --record`, same machine),
            moves as well, because `initECS` now numbers it with `AssignAll`: checkpoint 0 885c00ae4a1b0f3f before,
            65d3f5f984e9afec after. Editor: every entity it creates (the 16 Create menu items, which reach 11
            `AssignIfInUse` sites, the 2 Create Child items, Duplicate, a prefab dragged in) gets a fresh id in an in-use
            registry; the demo scene is numbered when it is built; the Inspector shows `ID n` under the tag; and `EditHistory::capture` and
            `PlayMode::Play` number any entity that has none before they snapshot, so an entity a future editor feature
            makes with a bare `create()` cannot make Stop or Undo look like an edit nobody made. A registry that mixes
            id-bearing and id-less entities hashes the id-less ones by index: the engine does not mint for a game's own
            `registry.create()`. History: the snapshot text carries `NextEntityId` (undo and Stop put the counter back
            with the scene), but `EditHistory::CommitIfChanged` leaves that one line out of its comparison, so a change
            that moves only the counter (an entity created and destroyed between two checks, which the editor's 8-frame
            window makes easy) is not recorded as an undo step and does not empty the redo stack; the history's present
            still takes the new counter, so a later undo does not put it behind an id that was handed out and destroyed.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): both build a `SupersonicApp` (`game/main.cpp` of each),
            so the allocator is attached in their registry, but both clear `manifest.startupScene` (`game/main.cpp:750`
            and `:1252`) and load no scene, `StateHash` and `InputRecording` are named in no file of either, and both
            create every entity with a bare `registry.create()`. Attached with nothing handed out, the allocator adds
            nothing to a hash and nothing to a file, so no value of theirs moves. `EditHistory`, `PlayMode` and
            `SceneHierarchyPanel` are named in neither.
To do:      Nothing for either game beyond building. A game that loads scenes and records or hashes them: re-record its
            replays and re-pin any golden that holds a loaded-scene hash (one entry per value, from the game's side); a
            game that wants a scene it loads to keep today's hash has no switch (the card's open question: a manifest key
            to leave the registry not in use; the default is none, and neither live game needs one).
Fallout:    None expected for either game (above). Engine: no suite constructs `SupersonicApp`, so no engine pin moved
            from this line; `tools/verify-replay.sh` records and replays `MainScene` against itself and its checkpoint
            values differ from any recording made before this commit, as stated.
Migrator:   none (a version 2 scene is numbered by the load; re-saving it writes version 3).
Switch:     none for the app's registry. A game that does not want ids does not load a scene; a suite's raw registry is not
            in use.
Verified:   Cloud (GCC 13.3, lavapipe under Xvfb, Release): `test_undo` (141 checks) and `test_hierarchy` (124) pass with
            the new cases; before the change `test_undo` failed three checks (the phantom step after Play then Stop, and
            two missing ids) and `test_hierarchy` one (a live registry and the one loaded from its snapshot hashed
            differently at the start of Play). Removing the `AssignAll` call from `EditHistory::capture` makes
            `test_undo` fail, and removing it from `PlayMode::Play` makes `test_hierarchy` fail. The checkpoint values
            above are two real recordings, one by the engine at the commit before X2 and one by this commit. The
            counter-only rule came in a later fix pass: `test_undo` (155 checks) failed 6 of them before it and passes
            after, and comparing the whole text again, or not taking the new counter into the present, each fails it.
            The editor's Create menu, Duplicate, Undo, Redo, Play and Stop were not driven by a person (no one looked);
            the Inspector's `ID` line was not looked at. Games' suites: not run.

### A described component can hold a reference to another entity (`EntityRef`)    8ff00a7    28 November 2026
Level:      Data, Compile
Changed:    `RegisterDescribedComponent` accepts a field of the new type `EntityRef` (`core/ComponentFields.hpp`): a
            reference to another entity that stores its stable id (see the entries below), so it survives a save and a
            load, which a handle in a file never did. It is written as a JSON number inside the component's object, read
            back with `asId` (a value that is not an integer from 1 to 2^53 - 1 reads as "no reference" and the rest of
            the component still loads), and turned into a live entity by `EntityRef::Resolve(registry)`, which answers
            `entt::null` for an id nobody holds, a destroyed target included. `FieldVisitor` gains the virtual
            `Entity(name, EntityRef&)` with an empty default body, so a visitor written before it still compiles and
            shows nothing for such a field. The editor's inspector shows the id of an entity read-only under its tag and
            draws an `EntityRef` field as a typed integer with a green "resolves" or red "no entity" marker.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): no use found. `FieldVisitor`,
            `RegisterDescribedComponent`, `ComponentFields`, `EntityRef` and `InspectorPanel` are named in no file of
            `game/`, `tests/` or `CMakeLists.txt` of either clone (searched this run), and neither registers a described
            component. A reference needs an id, which an entity gets only in a registry that is in use; a game's own
            `registry.create()` entities have none.
To do:      Nothing. A game that wants to point one entity at another from a described component declares the field as
            `EntityRef`, gives both entities an id (`EntityIds::Assign`, or load them from a scene in an in-use
            registry), and calls `Resolve`. A game with its own `FieldVisitor` can override `Entity`.
Fallout:    None for either game. Engine: `test_componentfields` gains one case.
Migrator:   none
Switch:     none needed: a component without an `EntityRef` field is written and read exactly as before.
Verified:   Cloud (GCC 13.3, Release, WERROR): `test_componentfields` passes with the new case; before the change it did
            not compile (no `EntityRef`, no `FieldVisitor::Entity`). The inspector widget itself is not exercised
            anywhere on this box (no person looked at it). Games' suites: not run.

### The state hash seeds an entity by its stable id, and folds the id counter    5f9e593    28 November 2026
Level:      Behaviour
Changed:    `StateHash::Compute` seeds an entity that has an id (an `IdComponent` with a non-zero value, see the entry
            below) by a fixed domain constant and that 8-byte id, instead of by its EnTT index, and folds the allocator's
            next id (8 bytes) in once it is above 1, after the entities and before the physics settings. The extended
            coverage contributor (`RegisterExtendedCoverage`) does the same for an id-bearing entity, on its own 8-byte
            seed, so its value for an entity with no id is unchanged. Why: an index is a slot and slots are reused, so
            the same world held by a registry that churned and one that did not (A, B, C, destroy B, create D: live
            indices A0 C2 D1, the same world read into a fresh registry A0 C1 D2) hashed differently. With ids a world
            restored from its own snapshot hashes like the live one, PROVIDED the live registry already holds the
            `PhysicsSettings` a scene load installs: the hash folds the settings in only when the registry's context has
            them, a load always installs them, and a registry built by hand that never loaded a scene has none, so it
            differs from its own restored copy by that fold alone (measured: with no settings on the live registry the
            two hashes were 2530413978893187086 and 912080616527429447, equal once the live one had the defaults; the
            engine's own test gives its live registry the defaults first). An entity with no id, and a registry that
            is not in use or has handed out no id, hashes byte for byte as before: `kCanonical` (9336017844395371136), the recorded
            trails, the 659507729677990463 of the engine's own test scene at tick 0, and the two churn-world values
            (18159749333208168103 live, 14409948574961410087 read into a fresh registry) were all produced by the
            engine before this commit and are unchanged by it.
            Nothing in the app gives an entity an id at this commit, so no running program's hash moves yet; the commit
            that makes `SupersonicApp` put its registry in use records which values move and their old and new values.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): `StateHash` and `RegisterExtendedCoverage` are named
            in no file of `game/`, `tests/` or `CMakeLists.txt` of either clone (searched this run), and both create
            every entity with a bare `registry.create()`, which gets no id. So no value of theirs moves.
To do:      Nothing. A game that does hash a registry and wants the churn defect closed gives the entities it creates by
            hand an id with `EntityIds::Assign` when it makes them; a registry that mixes id-bearing and id-less entities
            still hashes the id-less ones by index. A game that wants a save-game's live world to hash like its restored
            copy also has to make the live registry hold the settings a load installs: put the defaults into a
            hand-built registry before hashing it (`registry.ctx().insert_or_assign<PhysicsSettings>({})`), or load a
            scene into it first. Without that the two differ by the settings fold, ids or no ids.
Fallout:    None expected for either game. Engine: `test_determinism` gains four cases and no existing pin moved; the fix
            pass added one pinned value, 912080616527429447 (the id-seeded hash of the cases' own world, captured on
            GCC 13.3: a value that did not exist before, so nothing moved, and the one MSVC run is what checks it).
Migrator:   none
Switch:     An entity with no `IdComponent` keeps the index seed, so a game that never calls `EntityIds::Attach` or
            `Assign`, and loads no scene that carries ids, hashes as before.
Verified:   Cloud (GCC 13.3, Release, WERROR): `test_determinism` passes (184 checks at this commit, 186 with the fix
            pass's two pin checks) with `kCanonical` and the trails unchanged; before the change four checks in three
            of the new cases failed (the live and the restored world hashed differently, the counter changed nothing,
            and the extended coverage's id seed was the index's, two checks). Changing one bit of the domain constant, or
            folding the id as 4 bytes, fails exactly the two pin checks. Games' suites: not run.

### Scenes can carry stable entity ids: scene format 3, and AssetVersion is split in three    9b379ed    28 November 2026
Level:      Data, Compile
Changed:    A scene file may carry a per-entity `"Id"` (an integer from 1 to 2^53 - 1) and a header `"NextEntityId"`, so
            an entity can be named across a save, a rollback or a replay made in another process, which its EnTT handle
            cannot (a handle's index is reused: A, B, C, destroy B, create D puts D in B's slot, and the same scene read
            into a fresh registry puts it elsewhere). The feature is opt-in per registry (`core/EntityIds.hpp`): a
            registry is "in use" once `EntityIds::Attach` has run on it or a file carrying ids is loaded into it; in an
            in-use registry a scene load, a prefab and a queued spawn give every entity an id, and in any other registry
            nothing changes, so no id, no new key in a file and no change to a hash. Parent and `JointConnectedBody` stay
            array indices. Scene format version 2 becomes 3, because an older build that loaded a version 3 scene would
            drop the ids, report success and save the scene back without them: it refuses it instead ("written by a newer
            build"). Prefabs and materials did not change shape and stay at 2, so an older build keeps loading them.
            An id is not reissued while the scene stays loaded; a LOAD puts the counter back where the file had it
            (`NextEntityId`), so undo, Stop and a scene change do reissue: undo a creation and the next entity made takes
            the undone one's number. An id names an entity within one load of one scene plus whatever a save carries
            across; a game that needs "never two entities" across loads keeps its own record.
            Load refusals, scene left untouched: an `Id` that is not an integer from 1 to 2^53 - 1 or is repeated, a
            `NextEntityId` that is not an integer from 1 to 2^53. The writer and the loader agree on that: the writer
            never emits an `Id` the loader would refuse. `IdComponent` is a public struct, so a game can put one on an
            entity by hand; a value from 1 to 2^53 - 1 that no other entity holds IS the entity's id (`Attach` indexes the
            ones already there, in storage order, and `Assign`, `AssignIfInUse` and `AssignAll` take the ones added later
            and move the counter past them, so it cannot hand the same number to a second entity, which would have made
            the writer emit two entities with one `Id` and the loader refuse the file: undo, Stop and a snapshot restore
            all failed on such a registry). A value that is no id (past 2^53 - 1, or one another entity holds; the earlier
            entity in storage order keeps it) is replaced by a fresh id, logged once per scene, or removed when none is
            left; and the writer leaves such an `Id` out of the file with one log line, so the entity is numbered afresh
            by the load. `AssignAll` places every id already on an entity before it mints for the rest, which it does in
            storage order (creation order only until the first destroy).
            Compile: `AssetVersion::kCurrent` is gone; use `kScene` (3), `kPrefab` (2) and `kMaterial` (2), and
            `AssetVersion::IsReadable` and `TooNewMessage` take the newest version of the kind of file as a last argument.
            New: `IdComponent`, `EntityIds::*`, `SceneGeneration` (a counter in the registry context bumped by every
            successful scene load, in no hash and no file), `PrefabSerializer::InstantiatePrefab`'s optional fourth
            parameter `reservedId`, and `ScriptEngine::PendingCommands::Spawn::reservedId`. Nothing calls `Attach` yet in
            the app (a later X2 commit does), so a build at this commit changes no running program's hash or load
            behaviour; a scene saved by it says Version 3, which a build before it refuses.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): no use found. Searched in `game/`, `tests/` and
            `CMakeLists.txt` of both clones: AssetVersion, kCurrent, IdComponent, EntityRef, EntityIds, SceneGeneration,
            StateHash, InputRecording, SceneSerializer, PrefabSerializer, InstantiatePrefab, PendingCommands,
            MaterialLibrary, ComponentFields, FieldVisitor, RegisterDescribedComponent, PlayMode, EditHistory,
            SceneHierarchyPanel: 0 files each in both. Neither creates a scene, prefab or material file with the engine.
            Both create every entity with a bare `registry.create()` (Magic Portals 81 sites, for example
            `game/sim/LevelBuilder.cpp:45`; Penumbra 6, `game/render/CameraRig.cpp:60`, `ShadowRenderer.cpp:236`,
            `SpriteRenderer.cpp:172`, `ParticleRenderer.cpp:198`, `LightRenderer.cpp:138,147`), and those entities get no
            id. The names `IdComponent`, `EntityRef`, `EntityIds` and `SceneGeneration` occur in neither game, which
            hold 65 `using namespace Supersonic` lines between them.
To do:      Nothing for either game beyond building against the new engine. A game that reads or writes scenes: re-save
            them once (they say version 3), and replace any `AssetVersion::kCurrent` by the constant of the file it
            means. A game that wants an entity it creates by hand to carry an id calls `EntityIds::Assign` on it; one
            that emplaces an `IdComponent` itself after `Attach` calls `Assign` on that entity too, because nothing
            else notices it until `AssignAll` (the editor's undo capture and Play) or a save.
Fallout:    Engine suites that moved: `test_serialize` (the five tests that named `kCurrent` now name the constant of
            their file; a saved scene says Version 3) and `test_materials` (`kMaterial`); new `test_entityids`. No
            hash, replay or golden moved. Neither game's suites are expected to move. Neither game puts an
            `IdComponent` on anything (`IdComponent` and `EntityIds` are named in no file of either), so the rule for
            a hand-made one changes nothing for them.
Migrator:   The loader: a version 2 scene loaded into an in-use registry gets ids 1 to n in file order, and its next save
            writes them. No tool is needed.
Switch:     Do not call `EntityIds::Attach`, and load no file that carries an `Id`: the registry then behaves as it did.
            The newer-build refusal of a version 3 scene by an older build has no switch.
Verified:   Cloud (GCC 13.3, Release, WERROR): the new `test_entityids` and the changed `test_serialize` and
            `test_materials` pass; before the change the three did not compile. The whole ctest run was measured once, on
            the final tree of this work (the summary entry above has it), not at this commit. The hand-made `IdComponent`
            rule and the writer's guard came in a later fix pass: `test_entityids` (277 checks) failed 33 checks of the
            two new cases before it and passes after, and a mutation of each part (Attach's order and its skipped loop,
            Assign returning the value unindexed, `AssignAll`'s first pass, the removal when no id is left, the writer's
            range check and its repeat check taken out one at a time, the writer's log line, the once-only flag) fails
            the suite. Games' suites: not run.

### GPU-pass tests: a pixel suite, seven small additive engine additions, and a synchronization fix in the screen overlay's pass    ea99421 0bc54da and the fix pass after them    28 November 2026
Level:      Compile (additive), Behaviour (a validation message; no picture)
Changed:    Nothing a game draws, hashes, loads or links changes: no picture, no hash, no file format, no shader blob, and
            `stb_image_write`'s one implementation stays in `src/renderer/ScreenCapture.cpp`. One fix, found by the new
            suite: the screen overlay's render pass loads the image the composite has just written and named no
            dependency covering that read, so under synchronization validation (`VK_LAYER_VALIDATE_SYNC=1`) every frame
            that drew an overlay quad reported `SYNC-HAZARD-READ-AFTER-WRITE` at `vkCmdBeginRenderPass`. The pass now
            names it (source: the composite's attachment write; destination: the attachment read), and has a
            framebuffer of its own, because render pass dependencies are part of compatibility and the composite's
            framebuffer is no longer compatible with it. Nothing drawn moves: the overlay blends the same pixels
            (`test_gpupass` holds it to the display-space blend within 1/255 before and after). A new suite, `test_gpupass`
            (device-labelled), reads pixels the engine's own passes produced and holds them against CPU oracles; its two
            headers, `tests/GpuHarness.hpp` (image readers and diff helpers) and `tests/FrameHarness.hpp` (a whole scene
            through the real renderer), are reachable from a game's suites through `Supersonic::TestHarness`. Seven
            engine additions (six new functions and one new parameter), none called by anything in the engine except the
            code that implements them: (1) `ScreenCapture::ReadRgba(device, pool, image, w, h, out, error)` (what
            `WritePng` does before it forces the alpha and writes the file; `WritePng` calls it and writes the same bytes
            as before); (2 to 5) `VulkanOffscreen::SetSceneReadable(bool)`, `GetSceneImage()`, `GetSceneImageUsage()` and
            `SceneReadable()` (they add `eTransferSrc` to the HDR scene image, at both places it is made; off by default,
            and nothing in the engine turns it on, so a phone's image keeps exactly the usage it has today; a change of
            the setting rebuilds the target); (6) `VulkanImage::GetUsage()`; and (7) a sixth parameter of the
            `VulkanRenderer` constructor, `pipelineCachePath`, defaulted to `"cache/pipeline_cache.bin"`, the path that
            was hardwired. In the two test headers, where a suite of a game would notice: `DiffImages` treats a NaN
            (never equal to anything, itself included) and any difference involving an infinity as an infinite difference
            that no tolerance excuses (a float image of nothing but NaN used to diff as identical to zeros);
            `FrameHarness` says where its pipeline-cache file is
            (`CachePath()`) and removes it after its renderer has been destroyed (the renderer saves it as it goes, so it
            used to be left in the temp directory by every harness), and `ResetScene` puts back `EnvironmentSettings` as
            well as the other context entries the renderer reads.
Affects:    Penumbra (pin 1a05128; searched at its clone's HEAD, d4725ea): no use of `ScreenCapture`, `VulkanOffscreen`,
            `VulkanImage`, `stbi_write_png`, `STB_IMAGE_WRITE_IMPLEMENTATION`, `ReadRgba`, `SetSceneReadable`,
            `GetSceneImage`, `DeviceFixture`, `GpuHarness` or `FrameHarness` in `game/` or `tests/`; its only
            `VulkanRenderer` hits are two comments, `game/render/TextureCache.cpp:429` and `game/render/FontAtlas.cpp:593`,
            which name `VulkanRenderer.cpp`, and it constructs none. Its lit 2D path and its HUD overlay are what the
            new suite checks against their CPU twins, which is a reason to adopt the harness later and no work now.
            Magic Portals (pin 1fc77be; searched at its clone's HEAD, a010145): no use of `VulkanRenderer`, `VulkanImage`,
            `ReadRgba`, `SetSceneReadable`, `GetSceneImage`, `DeviceFixture`, `GpuHarness` or `FrameHarness` in `game/` or
            `tests/`; its `VulkanOffscreen` and `ScreenCapture` hits are two data files, `game/data/sky.json:43` and
            `game/data/edge_cover.json:51`, and two comments, `game/sim/PictureBake.cpp:55` and `game/sim/FontBake.cpp:48`.
            ONE COUPLING, and it is unchanged: its code and tests call `stbi_write_png` and `stbi_write_png_to_func`
            (`game/sim/PictureBake.cpp:209`, `game/sim/FontBake.cpp:407`, `game/MagicPortalsLayer.cpp:853` and `:2621`,
            `tests/test_mp_layer.cpp:28388` and `:31317`), whose only definition is the engine's
            `STB_IMAGE_WRITE_IMPLEMENTATION`; `ScreenCapture.cpp` is a file this change edits, and the define is still on
            its fifth line and `stbi_write_png` and `stbi_write_png_to_func` are still defined in its object file (`nm`).
            Its `WritePng` hits are its own `ArtWritePng` helper, not `ScreenCapture::WritePng`.
To do:      Nothing. A game that wants a pixel suite builds against `Supersonic::TestHarness`, links `SupersonicCore`, and
            includes `GpuHarness.hpp` and `FrameHarness.hpp`. When bumping the pin, Magic Portals should confirm it still
            links (its `stbi_write_png` calls resolve against `ScreenCapture.cpp`).
Fallout:    None expected. Pictures, hashes and formats are unchanged; the one default that matters, `SetSceneReadable`, is
            off. A game that builds a `VulkanRenderer` itself (neither does) keeps today's cache path. Both games draw
            the screen overlay: Penumbra's HUD, in 18 files of `game/` and `tests/` that name `ScreenOverlay`
            (`game/PenumbraLayer.{cpp,hpp}`, `game/main.cpp`, `game/render/{CameraRig,Splash,TextureCache,HudRenderer}.{cpp,hpp}`,
            `game/render/{FontAtlas,TextureDecode,View}.hpp`, and `tests/test_pn_render_{english,hud,pause,touch}.cpp`); and
            Magic Portals, in 11 (`game/MagicPortalsLayer.{cpp,hpp}`, `game/sim/Splash.{cpp,hpp}`,
            `tests/test_mp_{desktop,langlayer,layer,picker,splashflow,startflow}.cpp`, and the data file
            `game/data/ui.json`). So a run of either under synchronization validation that reported the hazard stops
            reporting it; that is the only difference, and a validation run that still reports one at the overlay's pass
            is a finding.
Migrator:   none
Switch:     none needed
Verified:   Cloud (GCC 13.3, lavapipe under Xvfb, validation layer 1.3.275): `test_gpupass` did not compile before the
            change (the engine additions it calls were missing) and passes after it. All 68 ctest entries pass in the default
            setting; the two suites that read the other switches, `test_device` and `test_gpupass`, also pass with
            `SUPERSONIC_TEST_VULKAN_1_0=1` (an instance made for Vulkan 1.0) and with `SUPERSONIC_TEST_COMPACT_SCENE=1`
            (no other suite reads either). In the validation-ON tree it reports 0 validation errors, and under
            `VK_LAYER_VALIDATE_SYNC=1` it reported 2 `SYNC-HAZARD-READ-AFTER-WRITE` (one per overlay frame) before the
            overlay pass's dependency and 0 after. Games' suites: not run, and neither game uses what changed. Not run:
            Magic Portals' `test_mp_layer` link against this commit, which only its laptop can do.

### A validation-ON check step, and the device-suite fixture reads its settings in one place    45d08f3, extended by ea99421 and the fix pass after it    28 November 2026
Level:      Build
Changed:    Nothing a game draws, hashes, loads or links changes. `tools/check.sh validation` is a new step: it builds
            a second Release tree with `-DSUPERSONIC_ENABLE_VALIDATION=ON`, runs the device suites in it four ways (the
            plain device, an instance made for Vulkan 1.0, the compact scene set, and synchronization validation,
            `VK_LAYER_VALIDATE_SYNC=1`) and a rendered scene three ways (plain, `--compact-scene`, synchronization
            validation), and requires the validation layers to have LOADED, with three controls that must hold: the same
            suites in a tree without the layers must fail, `verify-frames.sh --require-validation` against an engine
            without them must fail, and for the synchronization legs, whose switch a newer layer could stop honouring
            without any leg noticing, one deliberate hazard (`test_device` with `SUPERSONIC_TEST_SYNC_HAZARD=1`, which
            runs nothing else) that the layer must report with the switch on, in its own `SYNC-HAZARD` words, and that
            the same run must fail to report with the switch off. `tools/verify-frames.sh` gains `--require-validation`
            and a repeatable `--engine-arg`. `tests/DeviceFixture.hpp`, which `Supersonic::TestHarness` exposes to a
            game's suites, gains `EnvironmentFlag`, `CheckValidationRequirement`, `CheckValidationSilent` and
            `StartDeviceSuite` (the skip, failure and requirement logic every device suite's `main` shared by copy),
            reads `SUPERSONIC_TEST_VULKAN_1_0` and `SUPERSONIC_TEST_COMPACT_SCENE` and asserts they took effect, and a
            suite built on it fails under `SUPERSONIC_REQUIRE_VALIDATION=1` unless the layers loaded. A new header,
            `tests/GpuHarness.hpp`, reads images back for a test (`test_device` now uses it instead of a private copy)
            and holds `ProvokeSynchronizationHazard`, the deliberate hazard, which no suite calls in a normal run.
Affects:    Penumbra (pin 1a05128) and Magic Portals (pin 1fc77be): not used. Searched `game/`, `tests/` and the
            docs of both clones (HEADs d4725ea and a010145) for `DeviceFixture`, `REQUIRE_DEVICE`,
            `REQUIRE_VALIDATION`, `VALIDATE_SYNC`, `StartDeviceSuite`, `SUPERSONIC_TEST_`, `verify-frames` and
            `tools/check.sh`: nothing, except one planning note of Magic Portals that names `tools/check.sh` in
            passing. Neither game has a suite that opens a device (their picture checks are executable runs with
            `--screenshot`).
To do:      Nothing. A game that adds a device suite of its own can use `StartDeviceSuite("name")` as its first line
            and `CheckValidationSilent()` as its last check, and gets the same four environment switches.
Fallout:    None. `DeviceFixture::Create` has the signature it had.
Migrator:   none
Switch:     none needed
Verified:   Cloud (GCC 13.3, lavapipe under Xvfb, Mesa 25.2.8, validation layer 1.3.275): `tools/check.sh validation` passes,
            with its three controls holding; `SUPERSONIC_REQUIRE_VALIDATION=1 test_device` exited 0 in the Release
            tree before the first commit and exits 1 saying the layers did not load after it. The synchronization
            control: with `VK_LAYER_VALIDATE_SYNC=1` the layer reported one `SYNC-HAZARD-WRITE-AFTER-WRITE` for the
            deliberate hazard, and without it nothing was reported and the run failed; the step reports `CONTROL
            BROKEN` when the switch is misnamed (a layer that ignores it) and when the negative leg is left with the
            switch on (both tried). Games' suites: not run, and none of them uses what changed.

### A start that fails after the job system came up exits instead of hanging    the commit after the merge of the two lines    28 November 2026
Level:      Behaviour
Changed:    `SupersonicApp`'s constructor starts the job system's workers and its destructor stops them, and a
            constructor that throws never runs its destructor. A start that failed after that point (a shader that
            will not open, no GPU the engine accepts, a refused swapchain) left the workers waiting, and the process
            then hung at exit in the pool's own destructor instead of returning its error (on glibc it blocks for
            ever; on Windows the still-joinable threads ended the process with `0xC0000409`). A member of the app
            now stops the workers however the constructor ends. The exit code is 1 and the error is printed, as the
            code in `main` and in both games always meant.
Affects:    Both games: Penumbra (`game/main.cpp:982,996`) and Magic Portals (`game/main.cpp:181-190`, "18 of 18 runs
            of the constructor-throw probe") each call `JobSystem::Shutdown()` in their own catch for exactly this
            reason. Their workaround is now redundant and harmless: `Shutdown` is idempotent and returns at once
            when the pool is not running.
To do:      Nothing. Optional: drop the two workarounds and their comments, as a commit of the game's own.
Fallout:    None expected. A run that starts is unchanged. A run that fails to start now ends; a game test that
            relied on a failed start never ending would be the only thing that notices, and neither game has one
            that was found.
Migrator:   none
Switch:     none
Verified:   Cloud (GCC 13.3, lavapipe under Xvfb): the engine run from an empty directory hung (a 90 second timeout
            killed it) before the change and exits 1 with `BloomPass could not open shader` after it;
            `tools/verify-failed-start.sh` fails on the unfixed engine and passes on the fixed one. Games' suites:
            not run.

### The friction line joins main    a2f4873..1fc77be (1700e93 e709342 6167229 21e14b6 6048936 5d3fa31 1fc77be)    20 and 27 November 2026
Level:      Behaviour, Compile, Build
Changed:    Physics, every scene with rigid bodies, no switch: contact friction acts along two tangent axes
            fixed for the step with signed accumulators, so a box at rest stays at rest at every friction
            (before, at a combined friction of 0.4 to 0.6 it was walked sideways at 5.7 to 8.8 units a second,
            awake); a resting body no longer holds a neighbour awake, so stacks sleep (a new runtime field,
            `RigidBodyComponent::stirringAtStepStart`, not saved and not hashed); a bounce happens at the touch
            and not across a gap, and an approach slower than max(0.1, 2 x |g| x dt) metres a second is not a
            bounce. `StateHash` values for scenes with bodies in contact move (`kCanonical` in
            `tests/test_determinism.cpp` went from 6794834318059694172 to 9336017844395371136), and so does the
            picture of any scene whose bodies touch (the engine's `MainScene` at 120 frames).
            Vulkan: `minimumVulkanMinor` may be 0; the instance asks for 1.0 only of a loader that speaks nothing
            newer (before, 1.2 always, a failed start there); the GPU is chosen hardware before software, then
            1.2 or newer, then discrete (before, the first discrete one, else the first), so a machine with
            several GPUs can run on a different one; the ImGui backend is told the instance's version; an
            opt-in compact scene set for GPUs that allow few storage buffers
            (`GameManifest::compactSceneForOldGpus`, default false, and `--compact-scene`, `--vulkan-1-0`);
            both screen-overlay pipelines are built with the device's scene-set choice; a new blob,
            `assets/shaders/frag_compact.spv`; `SHADER_JOBS` accepts a third `=-DNAME` field.
            Compile: `GameRuntime::AllocatorVulkanMinor` takes two arguments, `VulkanDevice`'s constructor takes
            the instance's version, `ScreenOverlayPipelineOptions` takes a required second parameter.
Affects:    Penumbra (pin 1a05128): physics, no use found: `game/`, `tests/` and `CMakeLists.txt` were searched
            for `PhysicsSystem`, `RigidBodyComponent`, `PhysicsMaterial`, `PhysicsSettings`, the collider
            components, `ConvexHull`, `JointComponent`, `stableContactOrder`, `sortedContactExits`, `isSleeping`,
            `ContactTracker`, `Raycast`, `OverlapSphere`, `IsGrounded`, `StateHash` and `InputRecording`
            (nothing; its own Eth layer does the game's collision). Vulkan: `game/main.cpp:759` sets
            `minimumVulkanMinor` to 1 (mobile) or 2, which resolves the same either way; it uses no
            `VulkanDevice`, `VulkanPipeline`, `ScreenOverlayPipelineOptions`, `AllocatorVulkanMinor` or
            `SceneLimits`. The window overlay is used today: `game/main.cpp:822-824` sets
            `Placement::WindowWhenScaled` in a mobile build and `--hud-res picture|scaled|window` selects it on a
            desktop, and its pipeline is built through the function this change touches. Penumbra does not opt
            into the compact set (`compactSceneForOldGpus` is false), so the new flag is false for it and its
            overlay is built as before. A player with several GPUs may now run on a different one. Packaging:
            `tools/make_release.py`, `tools/apple/make_app.sh` and `tools/build_linux.sh` copy every `.spv`, so
            a download gains `frag_compact.spv` (30,508 bytes). Magic Portals (pin 1fc77be): already on this
            line.
To do:      Penumbra: `git -C engine fetch`, check out the merge commit, `git add engine` in a commit of its own;
            rebuild; run `build/tests/test_pn_all.exe` once. No source edit. Optional and separate: set
            `minimumVulkanMinor` 0 and `compactSceneForOldGpus` true as Magic Portals does
            (`game/main.cpp:1240-1243`), after a run on an old phone.
Fallout:    Engine: the pins of `test_determinism` and the tests of `test_physics` are the friction branch's,
            already re-recorded; no further engine golden is expected to move if the checks hold, and `MainScene`
            at 120 frames differs from its 1a05128 picture by design (two bodies land and bounce there) and
            equals 1fc77be's. Penumbra: none expected; `test_pn_all` verdicts and check counts equal at both
            pins (`test_pn_render_hud` was red on the owner's PC before any engine change; a different count
            after the move is a finding, the same count is not); on a machine with several GPUs a changed GPU
            choice changes pictures and is not a finding. Magic Portals: none expected.
Migrator:   none
Switch:     Physics has none: pin at or before 1a05128 for the old solver. The compact set, the 1.0 floor and
            the two command-line flags are opt-in. Device order and the instance version have no switch.
Verified:   not run (this entry is written before the merge is verified; the follow-up commit fills it in).

### The improvements branch joins the friction line    a2f4873..1a05128 (37 commits)    4 to 17 November 2026
Level:      Behaviour, Build
Changed:    Simulation: bit for bit for finite input by the commits' own claims, and measured so on `main` alone
            (the 11 November local run: 91 of 91 Magic Portals suites identical). The one default that can
            change a result: a joint whose effective-mass determinant was under the old absolute floor now
            solves instead of doing nothing, which is the 3x3 case (a body over about 464 kg hung from the
            world, `Joints.cpp:20-27,141-151`) and the 2x2 angular case (a determinant under 1e-8, so a body
            turning with an inertia above roughly 1e4 kg m2, `Joints.cpp:154-163`; derived from the constants,
            not run).
            Opt-in, default off: `PhysicsSettings::stableContactOrder` and `sortedContactExits` (scene keys
            `StableContactOrder` and `SortedContactExits`, written only when on),
            `StateHash::RegisterExtendedCoverage`, `ScreenOverlay::Placement`, `MeshResidency::HostVisible`,
            `RenderScaleControl::RequestCapped` and `NoteScene`, `DynamicResolution` tiers and scene memory.
            The dynamic-resolution controller itself was rewritten and is claimed to behave byte for byte as
            before for a game that sets none of the new fields.
            On paths that already failed: JSON accepts a UTF-8 BOM and reads numbers in the C locale; Play,
            Stop and undo snapshots are written at nine digits (scene files keep six); a prefab or material
            from a newer build is refused; the material writer and the component writers hold the
            finite-number guard and the classic locale.
            Build and tests: `SUPERSONIC_PRECOMPILE_HEADERS` is ON (PRIVATE to `SupersonicCore`, so the first
            build after the pin move recompiles the engine), `SUPERSONIC_BUILD_BENCHMARKS` is OFF, `LICENSE` is
            the MIT text (it was MIT No Attribution, until 15 November), `THIRD_PARTY_LICENSES.md` lists a
            tinygltf patch, and a suite that uses the engine's `TEST_MAIN` calls `test::noModalDialogs()`
            (MSVC: a CRT assertion ends the process with exit code 3, no dialog). A suite with its own `main`
            or its own copy of the macro gets nothing from this.
Affects:    Magic Portals (pin 1fc77be): `PhysicsSettings` is default-constructed and only gravity is set
            (`game/sim/Game.cpp:230-240`, `game/spike/main.cpp:175-177`), so the two new fields stay off;
            `ConvexHullCache` is used directly with an unchanged `Get('', path)`
            (`tests/test_mp_geometry.cpp:75,97`, `tests/test_mp_levels.cpp:421`); hinge and loose-body masses
            are density times area with densities at most 1.0 (`game/data/materials.json`,
            `LevelBuilder.cpp:62`, `MassOf` :346; a seesaw is about 3 kg), far below both thresholds of the
            joint change; `Json` gains BOM and locale tolerance only; `tools/package/test_vulkan_wiring.py`,
            `tools/ci/test_notice.py` and `NOTICE.md` read the engine tree. Dynamic resolution: Magic Portals'
            phone profile turns it on and sets `relaxed_rise`, `min_target_height` and `emergency_below_fps`
            (`game/main.cpp:1228-1236`, `game/data/engine.json:115-141`), which is the controller `main`
            rewrote; the claim that nothing changes rests on the commit messages and the stand-in-device tests
            in `test_gameruntime`, not on any run with a phone. `TEST_MAIN`: Magic Portals does not use the
            engine's; its suites use its own `MP_TEST_MAIN`, a hand copy (`tests/MpSuite.hpp:49-54`), and
            `noModalDialogs` is called nowhere in `game/` or `tests/`, so for it the pin move changes nothing
            and a CRT assertion in `test_mp` still opens a dialog under MSVC Debug. Penumbra (pin 1a05128):
            already on this line; it uses `RenderScaleControl::NoteScene` (`PenumbraLayer.cpp:1271`) and
            `MeshResidency::HostVisible` (`render/ShadowRenderer.cpp:280`), which exist only here. Three of its
            17 suites use `TEST_MAIN` through `supersonic_add_test` (`test_pn_render_input`,
            `test_pn_render_pause`, `test_pn_render_touch`) and gain `noModalDialogs`.
            Data: none; neither game uses `SceneSerializer`, `PrefabSerializer`, `MaterialLibrary`,
            `SceneManager`, `AssetVersion`, `ScriptPluginApi` or `HotReload`.
To do:      Magic Portals: move the pin and rebuild (the configure re-runs by itself,
            `game/CMakeLists.txt:134-141`); no source edit; run the Python suites in `tools/ci` and
            `tools/package`, because they read the engine tree. Optional, the game's own decision and a
            separate commit: call `::test::noModalDialogs()` at the top of `main` in `tests/test_mp.cpp` so a
            CRT assertion ends a suite with exit code 3 instead of a dialog. Later, and also the game's own
            decision: turning `stableContactOrder` on re-records every baseline that holds a large hull
            manifold, so it is not part of this move.
Fallout:    Magic Portals: none expected; the routes, `test_mp_timebase` (132 of 138 loose bodies asleep at
            tick 420), the gold routes, `classic_hud.json`, `menu_screens.json` and the f420 sweep stay as
            they are, and if any moves it is bisected and reported, never re-recorded. Dynamic resolution: no
            desktop capture can show a change (the engine builds no controller for a capture, a `--fixed-step`
            run, a replay or a recording), so the phone profile's behaviour needs a phone run.
Migrator:   none
Switch:     Every new feature is opt-in or off. Precompiled headers: `-DSUPERSONIC_PRECOMPILE_HEADERS=OFF`.
            The hardening fixes have no switch.
Verified:   not run (this entry is written before the merge is verified; the follow-up commit fills it in).

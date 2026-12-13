# Local verification handoff: UI widgets and integration (S14, stages 1 to 5, the close-out), 13 December 2026

**Read this first if you are the agent asked to verify S14 on the owner's PC and laptops.**
It says what S14 changed, what the cloud session has and has not checked, what it could not implement or test at all, and what to run, in order, with the result each step should give
written down *before* the run. It is a document of the same kind as the others in this directory ([2026-11-28-s7-local-handoff.md](2026-11-28-s7-local-handoff.md),
[2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md), [2026-12-12-s13-local-handoff.md](2026-12-12-s13-local-handoff.md) and the ones they list). Their Rules and recipes apply
here unchanged and are not repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you can find; run each executable once
(Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a branch, not `main`.

The work is [card S14](2026-11-27-plan/cards/S14.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 2 lane B, on branch `wave2/b`, on top of S13 (`1ff6593`) which is on top of `0c09aac`.
**The code to verify** is the tip of that branch at which this file exists. **Nobody has looked at any of it on a real screen with a real pad: the cloud has no GPU, no eyes and no gamepad,
and everything below that says "look" or "press" is the part that is yours.** The commits:

| Commit | What |
|---|---|
| `88c7bed` | stage 1: `ViewportInfo::pointerOverGame` is false, as a TICK reads it, while the UI owns the pointer (a pre-tick pass, `UIInput::ResolvePointerOwner`, `UIPointerOwnership`); `blocksGame` on button, text field and panel; the editor's pick and tile brush skip a click that began on UI |
| `48f0fb2` | stage 2: `UIToggleComponent` (checkbox, radio group), `UISliderComponent` (horizontal, vertical), `UIStateSkin` on a button, the pure rules in `UICanvas`, the registry-side writers, the codec, the Inspector sections, the repoint and the prefetch |
| `dcc47ee` | stage 3: a widget's value and change are part of what a tick is handed: `Input::TickInput::uiValues`, the replay file's `uiv` segment (version 3), `UI_VALUE_CHANGED` (`EventQueue::kUiValueChanged`, kind 3) |
| `f2f275e` | stages 1 and 2: tests written for what the first mutation pass left alive (no source change) |
| `1f548d2` | stage 4: focus navigation with a pad and a keyboard, opt-in: six actions, `UICanvas::UpdateNavigation`, the focus ring and a button's focused picture, the capture that holds the game's keys back while the ring shows |
| `5dc4367` | stage 4 review: two stage-3 survivors, the app's hold and the editor's publication held by source text, `test_simdriver`'s floor corrected |
| `4b85f3f` | the stage 4 survivor pass (eleven cases; no source change) |
| `bd44655` | stages 5 and 6: the script ABI's widgets block (`ctx->widgets`, **14.11**), `SUPERSONIC_EVENT_UI_VALUE_CHANGED`, `ui->setVisible` reaches every element, the sample `SettingsMenuScript`, and the fixture menu you will look at (`tests/fixtures/ui/ui_widgets.scene`) |
| the closing commit | the mutants folder (tools, results, a README with every mutant and what caught it), ARCHITECTURE section 10 and 8e, README, the card's As built, the tracker row and this file |
| `210821f`, `5baa258`, `1065a6f`, `0531de0`, `7dd96f4`, `6947e76`, `ccac94e`, `56c9632`, `8f7c7e9`, `c53df36`, `2a24e96`, `48dd7c0` and the commit of this paragraph | **the review pass** (13 December, after an independent review of the work above): the order a full `UI_VALUE_CHANGED` queue keeps; a replay file's budget of widget levels (`InputRecording::kMaxWidgetLevels`); `PlayMode::Stop` gives back the navigation and scale settings; a held slider drag reads the pointer only when it moved (a slider that sets the UI scale no longer flips under a still pointer); six hot-reload `Watch` statements held by a source-text case; comments and documents corrected; 63 mutants and a 48-statement sweep of the fixes; `test_uiinput` runs from the repository root. The card's "Review and fix pass" paragraph lists each, with what was rejected and why |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the other records in this directory this is a dated snapshot: append your results to the
Outcome at the foot, on a branch (`local-verification-s14`), and do not edit the sections above it.

## What S14 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has five S14 entries (stages 5, 4, 3, 2 and 1, newest first). In short:

- **Neither live game uses the engine's UI** (the card's own search; the repositories are not on the cloud box, so it was not re-run). Penumbra and Magic Portals are expected to see no change, with
  ONE thing to read: Magic Portals reads `pointerOverGame` in four places and sets it in nine suites (V9). A scene with no button, text field, toggle, slider or blocking panel takes an early out and the flag is not touched.
- **The tick sees the UI's ownership of the pointer.** `pointerOverGame` is false while the topmost element under the pointer is a button, a text field, a toggle, a slider or a panel with `blocksGame` true (a panel defaults to FALSE), and while a press that began on UI is held or being released. It is decided BEFORE the ticks, so a tap on empty space right after a tap on a button is the game's (the card's touch case; the proof here is a synthetic pointer: V10).
- **New elements.** A checkbox, a radio group and a slider, with pictures per part, and a picture per state on a button. Pure rules, a codec, an Inspector, a layout that stacks and clips them.
- **A widget's value is recorded.** A tick is handed the value and the change edge as it is handed a click; the replay file carries a `uiv` segment (only a recording that holds a widget is version 3); a replay installs the recorded values and edges and the live mouse cannot change them (V5).
- **Navigation is opt-in** (`UINavigationSettings{.enabled = true}` or a script's `setNavigation`): arrows or D-pad, Enter or A, geometric, the highest layer owns it, a ring, no auto-repeat, no left stick (V4).
- **Script access:** `ctx->widgets` (twelve calls) and the event kind 3. **The ABI number is 14.11** (written provisional; the Wave 2 merge kept it, V12).
- **A rule that did not change, restated:** a game's C++ must not read what the UI measured into the tick (ARCHITECTURE.md 10d); a widget's VALUE is the one thing of the UI a tick may read, and it reads it as it was handed.

**Values that moved on purpose: none.** `MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after, `TimeStutter`
`6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`, `RandomWalk` `f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`, `SignalDemo`
`6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`, the bench's four checksums and `test_shapecast`'s `429f5a7e8e997a7f` are as they were. **New numbers to compare on your
machines (not pins):** the fixture menu, 180 headless frames, `1546a1860d7dad2b` (`SupersonicHeadless --scene tests/fixtures/ui/ui_widgets.scene --frames 180`: a script's own state is hashed, the UI is not).

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb unless a line says otherwise, at the closing tree where a row says so, and otherwise at `bd44655` (the stage-5 commit), whose engine and plugin the closing commit does not change: it adds a comment to `UIInput.hpp`, five test files (`test_scriptabi`, `test_scripts`, `test_uiinput`, `test_uilayer` and `test_uinav`: the cases the statement sweeps asked for, and their floors), the documents and the mutants folder. Every log is in
`/home/user/w2-evidence/S14/` on the cloud box and is not in git.

| Gate | What it showed |
|---|---|
| A WERROR build of every target, GCC 13.3, Release | exit 0, no warning (closing tree) |
| `ctest --test-dir build-check/release`, `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1` under `xvfb-run -a` | 88 of 88 passed, `test_activation` and `test_hotreload` Skipped (no audio device; the cloud runs as root). Closing tree |
| Clang 18.1.3, `SUPERSONIC_WERROR=ON`, the touched suites built and run | no warning; `test_uinav` 347, `test_serialize` 1088, `test_uiinput` 430, `test_scriptabi` 924, `test_scripts` 269, `test_uilayer` 248, `test_uicanvas` 1475, `test_events` 249, `test_simdriver` 1931, `test_replay` 1641, `test_input` 286, every one with no failure. Closing tree |
| `tools/check.sh docs` | exit 0 (counts, the Testing table, every path a doc names, the shader pin and the lock, the golden tables, the tick's twenty step names). Closing tree |
| `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay` | exit 0 on the closing tree, with the eleven pins (the four pinned scenes plainly and as packaged games, and the parented and interpolated worlds of the corpus): every recording reproduces its pinned checkpoints, both corrupted-checkpoint controls are caught at their ticks (the last and tick 60), the seed probe's two controls fail at tick 0, the stall probe ends `Replay stalled at tick 40 of 120` and the hold probe passes |
| `tools/check.sh corpus` against the Wave 1 base (`--files trace,recording.replay,exit`) | 29 of 29 lines, 70 files, identical (`bd44655`) |
| `tools/check.sh options`, `headless`, `frames`, `bench`, `speed` | each exit 0: the subproject probe and the headless target; the link check and its controls; the picture twice and the start-up paths; the four bench checksums equal and their controls failing as they must; the speed suite's 117 selftest checks and counts equal to `counts.json` exactly (`bd44655`) |
| `tools/check.sh validation`, and the fixture menu under both validation legs | exit 0, layers proven loaded, the synchronization-hazard control caught; the menu printed `Clean exit with validation active.` plain and under `VK_LAYER_VALIDATE_SYNC=1`, no VUID, one picture (md5 `49967371c7b705c30b3f33ab2f184447`, the same as the Release engine's) (`bd44655`) |
| `python3 tools/fixtures.py diff --base <the Wave 0 engine> --new <this engine>` | 11 of 11 identical (the recorded baseline is keyed to an older Mesa, so `check` says NOT CHECKED here; `diff` is the oracle) (`bd44655`) |
| A UI picture of the engine before S14 (`1ff6593`) against after, `--hidden --fixed-step --frames 30 --window 1280x720 --screenshot-ui`, each twice | `MainScene` `dd22438564aecc8302759c58dce4e459`, `AllPasses` `993658dd6153a746e4daa56caadabcbc`, the activation HUD `69ea227e188ceb38de4dfa87b0186786`: old and new byte-identical and repeatable; the control (the HUD scene with its subtree off) `ae0817e16e2748e8f2501de593a3b644` differs, so the comparison can fail (`bd44655`) |
| `git status -- assets/shaders` | empty after every build: no `.spv` was written |
| **The review pass** (13 December, tip after `48dd7c0`): a WERROR build of every target; `ctest` 88 of 88 (`test_activation`, `test_hotreload` Skipped); Clang 18.1.3 WERROR build of every target and the touched suites; `docs`; `bench`; `replay` (the eleven pins and every control); the corpus against the Wave 1 base on `trace`, `recording.replay` and `exit` | green, with ONE failure found on the way: the first full `ctest` of the pass failed on `test_uiinput` (450 checks of 453) because the new slider case loads `tests/fixtures/ui/ui_widgets.scene` and ctest ran the suite from the build folder; `48dd7c0` runs it from the repository root (a run made by hand from the root had passed, so only the full `ctest` showed it). Suites at the tip: `test_uiinput` 453, `test_uicanvas` 1490, `test_scriptabi` 956, `test_replay` 1655, `test_simdriver` 1957 (1943 with no plugin beside it), `test_uinav` 347, `test_serialize` 1088, `test_undo` 342 |
| 63 mutants of the review pass's fixes and a sweep of the 48 statements it added | [the mutants' README, last section](2026-12-13-s14-mutants/README.md): 57 killed by a suite, 2 by the compiler, 4 alive and argued equivalent; 18 of 48 statements killed, 4 alive and argued, 26 do not build |
| 559 mutants and a statement sweep of 763 | [the mutants' README](2026-12-13-s14-mutants/README.md): 541 killed, 18 alive and argued equivalent; 498 of the 763 statements killed, 228 do not build, 31 equivalent, six held by no suite (V3, hot reload) |


## What the cloud could not implement or test

This is the list the owner asked for, kept in one place and mirrored in the card's As built. Each item says what, why, and the step below that settles it.

| What | Why the cloud could not | Step |
|---|---|---|
| **How any of it LOOKS on a real screen**: the box, the tick, the radio disc, the slider's track, fill and handle, the focus ring and a button's focused picture, the skinned button against the colour one, the dimmed disabled state, the settings menu as a whole | The cloud renders on Mesa lavapipe (a software rasteriser) and has no eyes: the suites read the draw lists a headless ImGui builds, so WHERE a shape lands is checked and HOW it looks is not. One capture was looked at by an agent and said only that each part draws where the layout puts it | V3, V4, V8 |
| **A real gamepad and keyboard**: the D-pad, the face buttons, a stick at rest (the deadzone is S12's and navigation does not read a stick), what a held direction does (one step: there is no auto-repeat), the ring hiding when the mouse moves, the game's own keys held back while the ring shows, the one press that first shows the ring also reaching the game, whether the geometric pick is the one a player expects | No pad and no one to press anything; the navigation is driven in the suites by published `UINavInput` values, never by a device. The doubled sideways rule is the card's default and was found to walk past a narrower element in a menu of unequal widths (the fixture is drawn so that it does not) | V4 |
| **Touch**: a tap on a button, a tap on empty ground right after it, a tap on the button again; a slider under a finger; a tap shorter than the gap between two ticks; hover colours sticking after a tap | No phone and no touch screen. The pre-tick pass exists because the first draft was wrong for exactly this input, and its only evidence is a synthetic pointer that jumps and stays in `test_uiinput`. UNVERIFIED | V10 |
| **A person's menu session recorded on one machine and replayed on another, with the mouse shaken during the replay** | No second machine and no hand. `test_replay` and `test_uiinput` replay synthetic values (a recorded value and edge are installed and a live drag changes neither), and `SupersonicHeadless` reproduces a scene with a script reading a widget; the `uiv` segment's text has never been written by a person's drag | V5 |
| **The new draws under the validation layers and synchronization validation on a real driver** | Lavapipe's layers say nothing about the primitives the UI pass now draws (rounded outlines, circles, nine-sliced quads, the Nearest sampler callbacks round a skin picture); a real driver may | V6 |
| **MSVC**, a **Debug** build with the CRT's asserts, and **`test_hotreload` as a user who cannot write into the plugin folder** | Nothing here was built with MSVC, and the cloud runs as root, so `test_hotreload` ends Skipped by design | V1 |
| **The editor on a real window**: the Inspector's HUD Toggle, HUD Slider and Skin sections, a texture dropped on a picture box, the Create menu's two new entries, a click on a HUD element no longer picking the world behind it, navigation published only for a viewport that is playing and has the keyboard | No suite drives the Inspector, and the editor's guard is `ImGui::IsItemClicked` on the viewport image, which cannot be driven without a window and a hand. The pure rule the editor calls (`ViewportToolRules::ClickPicks`) and the two statements that publish navigation are held by suites and by source text | V8 |
| **Magic Portals' suites against this engine** (the four places it reads `pointerOverGame`, the nine suites that set it, the four that build a `TickInput`) | The repository is not on the cloud box and may not be edited. The pass takes an early out for a registry with no interactive element, so no value should move | V9 |
| **The sample plugin built and loaded by MSVC, and a plugin hearing `UI_VALUE_CHANGED`**; `setImage` swapped through a script on a real picture | Only GCC built `GameScripts` and the engine here (and Clang for the suites). Nothing in the sample plugin listens for the event or calls `setImage`; the suites drive both through the real pass | V11 |
| **The final ABI number** | The block is 14.11 (it was written provisional, and the Wave 2 merge kept the number) because the audio and input lanes take 14.9 and 14.10 in the same wave and their minors are not on this branch (the 14.9 and 14.10 rows of `test_scriptabi` are placeholder copies of 14.8). The owner assigns the numbers at the merge | V12 |
| **Two window shapes, 125 and 150 percent display scaling, and a toggle's label in a named face** (right to left is out of scope) | No such displays. The fixture's strings are English and the face of a label is S13's, which was looked at in S13's own handoff | V3 |
| **Left-stick navigation, auto-repeat, text fields as navigation targets, explicit neighbours by name, a numeric read-out, dropdown, tabs and scroll views** | Not built: the card names left-stick and neighbours as deferred or optional, and the rest are the card's "not covered" list. Not a check: a ranking | V13 |
| **LeakSanitizer and AddressSanitizer over the new suites** | No sanitizer tree was built (the orchestrator's gate, and the disk) | the orchestrator's `tools/check.sh asan` |
| **The editor-only statements S14 added** (`InspectorPanel` 82 single-line statements, `SceneHierarchyPanel` 10, `EditorLayer` 4) were not mutated or swept | The mutation worktree builds `SUPERSONIC_BUILD_EDITOR=OFF` and no suite constructs an Inspector or a hierarchy panel, so a deleted statement there fails nothing a machine can see; the guard the editor calls and the two statements that publish navigation are held by suites and source text, the Inspector's sections by nothing but eyes | V8 |
| **What the pre-tick pass costs on a menu**: it computes a second layout per frame for a scene with an interactive element (the card's own risk, unmeasured) | The speed suite's four scenes hold no button, toggle or slider, so its exact counts do not see the pass, and lavapipe's milliseconds are a software rasteriser's | V3 (the `[Profiler]` blocks) |
| **A build with the standard library's assertions on** (`_GLIBCXX_ASSERTIONS`, MSVC's checked STL in Debug) | One mutant of the `uiv` reader (`s3-r-empty-level-ok`) differs from the code only by reading `back()` of an empty string, which no Release build shows; a checked build would abort on it. No such build of the new suites was run (the Debug tree of the S13 review pass was not rebuilt for S14) | V1 (the Debug leg) |
| **Hot reload of an edited skin, toggle or slider picture while the game runs** (the asset watcher's registration of those paths in `SupersonicApp::Run`) | No suite runs `SupersonicApp::Run`'s windowed loop (`test_simdriver` runs the tick and the frame phases and reads the loop's source text for what it holds), and none edits a PNG on disk during a run and looks at the HUD afterwards, so the six `Watch` statements S14 added there are held by nothing (the sweep deleted each and the suites passed: `sa:2030` to `sa:2040` in the mutants' README; the `empty()` guards in front of them are equivalent, `AssetWatcher::Watch` ignores an empty path itself). The same statement for a plain HUD picture is S13's and has the same gap | V3 (the hot-reload paragraph) |

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 88 entries (86 suites, `test_reporttext`, `test_shaderlock`) pass; `test_activation` and `test_hotreload` may end Skipped as they did in the cloud (`test_hotreload` RUNS for a user who cannot write into the plugin folder: V1); each touched suite's last line as in the list above | no platform-conditional code in S14's suites; `test_serialize` and `test_uinav` read `tests/fixtures/ui/ui_widgets.scene` from the repository root (their `WORKING_DIRECTORY` is set) |
| `MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo` replays | the checkpoints above, unchanged, on MSVC and on both CPUs | S14 adds a pre-tick pass, a recorded segment that is absent for a scene with no widget, and a hash-neutral event; no pinned scene has a widget |
| `SupersonicHeadless --scene tests/fixtures/ui/ui_widgets.scene --frames 180` | `hash=1546a1860d7dad2b result=ok` on every machine | the script's own state (the volume, the mute flag, the scale, a count) is the only hashed thing |
| `--screenshot-ui` of the engine before S14 (`1ff6593`) and after, packaged, hidden, 30 frames, 1280x720, on `MainScene`, `AllPasses` and `tests/smoke/activation_hud_active.scene` | each pair byte for byte equal | a HUD with no button, toggle or slider takes the old draw path (the ring is drawn only for a focused element) |
| the fixture menu, hidden, twice | the same PNG byte for byte; log line `[ScriptRegistry] Registered plugin script 'SettingsMenuScript'.`; `[SupersonicApp] Loaded 19 entities from tests/fixtures/ui/ui_widgets.scene.` | nothing in it is time-dependent |
| the same picture, eyes | a dark panel; a slider with a blue fill at 60 percent; a square box and `Mute`; an orange slider at a third; a radio group of three discs, the middle one with a gold dot; a green vertical fader at half with its fill from the bottom; a blue skinned button with a light frame and a dimmed grey one; a plain dark button | see V3 |

## The checklist

Every command is run from the repository root, in PowerShell (Windows) and, where it differs, in Git Bash. A packaged copy of the engine (V3 makes one) is what every capture below runs: it has no editor panels.

### V1: Build and every suite, MSVC (once), and `test_hotreload` as a user who cannot write to the plugin folder

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Git Bash is the same. Expect zero warnings and 88 passing entries in each configuration. The suites S14 touches and the last line each should print (GCC and Clang agree on all of them; a different
count on MSVC is a finding, a lower one means a block of cases fell out): `test_uiinput` 453, `test_uinav` 347 (new), `test_uilayer` 248, `test_uicanvas` 1490, `test_scriptabi` 956, `test_scripts` 269
(217 if `GameScripts` was not built), `test_events` 249, `test_replay` 1655, `test_input` 286, `test_simdriver` 1957 (1943 with no plugin beside it), `test_serialize` 1088, `test_undo` 342,
`test_assetdatabase` 167. **A Debug run matters here:** MSVC's CRT asserts and the checked STL are on, and the new code indexes vectors and walks maps; an abort is a finding.
One new case there has a reason beyond the abort: the `uiv` reader refuses a piece with nothing after its `=` before it reads `back()` of that empty text, and only a checked standard library can show the difference if the guard is ever removed (`s3-r-empty-level-ok` in the mutants' README is that mutant, equivalent in a Release build); a Debug run of `test_replay` is its only check. **Three more cases of the review pass are worth a Debug run for the same reason (a checked STL and the CRT's asserts see what a Release build does not):** the widget-level budget of `InputRecording::Parse` (`test_replay`: hostile files with 2,000 widgets over millions of ticks, which must be REFUSED before anything is built; an abort or a `bad_alloc` is a finding), `PlayMode::Stop`'s give-back of the navigation and scale settings (`test_scriptabi`, `std::optional` reads) and the sorted emission of `UI_VALUE_CHANGED` (`test_uiinput`). `test_replay`'s peak-size check (`testTheLinesBeforeTheBudgetIsCheckedHoldNoMoreThanTheFileSaid`: 8,000 lines under 2,000 widgets must grow the process's peak memory by under 200 MB) measures only where `getrusage` exists; on MSVC it reads 0 and its other checks (the budget's refusal and its edge) still run, so the cloud's number is the only one for the per-line map copy it guards: read the case's output on Linux if you can. `test_uiinput` now runs from the repository root (its new case loads the fixture menu), as `test_serialize` and `test_uinav` do: a build folder as the working directory shows `No scene file at tests/fixtures/ui/ui_widgets.scene` and a count of 450. `test_activation` ends Skipped where there is no audio device (that is the machine, not a pass). **`test_hotreload` ends Skipped for a privileged user** (the cloud runs as root, so it never ran here): run it as an ordinary user once
(`ctest --test-dir build -C Release -R test_hotreload -V`); expect it to pass. `test_scripts` loads the sample plugin in place: expect `SettingsMenuScript` among its registered scripts and no `failed to load` line.

### V2: The tick did not move (MSVC Release, and both laptops' CPUs)

```
pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"
bash tools/check.sh replay        # Git Bash or Linux; all eleven pins, with their corrupted-checkpoint controls
```

Expect the checkpoints unchanged, every corrupted-checkpoint control caught at its tick and `Replay reproduced N of N`. If any pin moved, stop: S14 does not touch the tick's physics, and a moved pin on one machine only is the most important
finding there is. Also (any machine): `build\Release\SupersonicHeadless.exe --scene tests/fixtures/ui/ui_widgets.scene --frames 180` must print `hash=1546a1860d7dad2b result=ok`.

### V3: The fixture menu through a real window, eyes on (both laptops and the PC)

Make the packaged copy once (no editor panels in it; this is what `tools/fixtures.py` does too):

```
New-Item -ItemType Directory -Force C:\scratch\s14pack | Out-Null
Copy-Item build\Release\SupersonicEngine.exe, build\Release\*.dll C:\scratch\s14pack\
Set-Content C:\scratch\s14pack\game.manifest '{"Game": true, "Title": "S14 menu"}'
```

Git Bash: `mkdir -p /c/scratch/s14pack && cp build/Release/SupersonicEngine.exe build/Release/*.dll /c/scratch/s14pack/ && echo '{"Game": true, "Title": "S14 menu"}' > /c/scratch/s14pack/game.manifest`.
Then, from the repository root:

```
C:\scratch\s14pack\SupersonicEngine.exe --scene tests/fixtures/ui/ui_widgets.scene
C:\scratch\s14pack\SupersonicEngine.exe --hidden --frames 60 --fixed-step --window 1280x720 --scene tests/fixtures/ui/ui_widgets.scene --screenshot-ui C:\scratch\menu_ui.png
```

**Look at the window, and at the PNG** (the cloud looked at one on lavapipe: every widget drew where the layout puts it, the skinned button shows its picture and the disabled one is grey; that is all it can say). What should be there, top to bottom:
a title; `Music volume` and a slider with a blue fill to 60 percent and a round handle; a `Mute` box (empty, rounded square) with its label; `Interface size` and an orange slider with its handle a third of the way; `Difficulty (a radio group)` over
three round discs, `Normal` with a gold dot inside; a vertical green fader on the right at half, its fill coming up from the BOTTOM; a skinned `Apply` button (blue picture with a light 8-pixel frame), a dimmed grey `Disabled (skinned)` and a
plain dark `Back (colour fill)`. A finding is anything a person would call wrong: the handle off its track, a tick that is not a tick, a disc that is not round, the box clipped, text overlapping a box, a skin stretched so that its frame is thick at the sides and thin at the top
(the nine-slice border is 8 of 32 pixels), a label hidden under a picture, flicker between frames, the focus-less state looking half-pressed. **Hover and press, with the mouse:** the box and the handles change colour under the pointer and the
buttons take their hover and pressed pictures; a press on the Mute box and a release on it flips it; a press on it and a release elsewhere flips nothing; a press on the slider's track puts the handle's centre under the pointer, a press ON the handle keeps where it
was taken; dragging past either end clamps; the drag keeps working when the pointer leaves the slider sideways. **Muting greys the volume slider out** (the sample script does that), and unmuting restores it. **Moving the Interface size slider rescales the whole menu**
(0.75 to 1.5 in quarters: the script calls `setUiScale`), and everything stays under the pointer as it grows: hover follows the pointer exactly, the handle you drag is the one under it. **Then hold the button down on the Interface size track and keep the mouse still** (the review pass's finding: the cloud's probe flipped the value between two quarters every tick at 143 of the 559 pixels along the track, the script setting the scale from each flip and the scale moving the track under the pointer; the engine now reads a held drag's pointer only when it moves, and a person cannot be as still as a probe, so only the eyes can say it reads well): the value and the menu's size must settle after the press and not shimmer. **Then drag it slowly:** each move reads the rectangle the last scale left, so the track moves under the hand as the menu grows and the value follows the hand and the layout together; that is the sample applying a scale on every change (a real menu applies it when the drag ends), and what to report is whether it is unusable or only odd. Do it at **two window shapes**
(`--window 1920x1080` and `--window 720x1280`; the layout scale is the window height over 1080, so the portrait window shows a smaller menu on one side) and on both laptops' displays, and at 125 and 150 percent display scaling
where you have it. Note how the labels read at 720p. **Also with the people who read the eleven languages' strings** if any are at hand: copy the scene, give the toggles `"Font": "japanese"` and the labels kana,
run with `--fonts tests/fixtures/ui/fonts.json`; a toggle's label should draw in that face and a slider has no label.

**Hot reload of a skin picture** (nothing in the cloud holds the asset watcher's registration of these paths). With the menu running in a window, from a second terminal replace the Apply button's normal picture with its hover one and then put it back: `cp tests/fixtures/ui/skin/hover.png tests/fixtures/ui/skin/normal.png` (PowerShell: `Copy-Item tests\fixtures\ui\skin\hover.png tests\fixtures\ui\skin\normal.png -Force`), wait a second, and `Apply (skinned)` must now draw the hover picture while the pointer is elsewhere; then `git checkout -- tests/fixtures/ui/skin/normal.png` and it must go back. Do the same to `tests/fixtures/ui/skin/disabled.png` for the disabled button. **Expect** both changes to show without a restart, within about a second. **A failure** (the picture stays, or only shows after a restart) means the watcher never learned the path: the six `Watch` calls in `SupersonicApp::Run` under the comment "the pictures of a button's skin, a toggle and a slider" are not reached, or `assetWatching` is off for the packaged copy; it is a finding, and `git status` must show the fixture clean when you are done.

**What the pre-tick pass costs (the card's unmeasured risk).** The pass computes a second layout each frame for a scene that has a button, text field, toggle, slider or blocking panel, and takes an early out for one that has none. Run each of these once, on each machine, and put the two
`[Profiler]` blocks in the Outcome side by side (the numbers are the finding, there is no pass or fail here, and lavapipe's are a software rasteriser's so the cloud has none worth quoting):

```
C:\scratch\s14pack\SupersonicEngine.exe --hidden --fixed-step --frames 600 --window 1280x720 --scene tests/fixtures/ui/ui_widgets.scene
C:\scratch\s14pack\SupersonicEngine.exe --hidden --fixed-step --frames 600 --window 1280x720 --scene assets/scenes/MainScene.scene
```

### V4: Pad and keyboard navigation, by hand (a laptop with a pad, then each machine's keyboard)

`SettingsMenuScript` turns navigation on at its first tick and puts the focus on the volume slider with the ring HIDDEN. Run the first line of V3 (a window, not hidden) and press only these (arrows and Enter; the D-pad and A of a pad do the same; Escape and B are published and nothing in the menu uses them):

| Press | Expect |
|---|---|
| Down | the ring appears around `Music volume`'s slider and nothing else moves (the first press after the ring was hidden only shows it) |
| Down, Down, Down | `Mute`, then `Interface size`'s slider, then `Easy` |
| Down, Down, Down | `Normal`, `Hard`, then the skinned `Apply` button, which also wears its `focused` picture (the gold-framed one) while the ring is on it |
| Down | nothing: the disabled button below is passed over and the focus stays on `Apply` (wrap is off) |
| Right | the plain `Back` button |
| Up | `Hard` (it was the nearest above) |
| Up x5 | `Normal`, `Easy`, `Interface size`, `Mute`, `Music volume` |
| Right, then Left twice | the volume slider's fill goes from 60 to 65 percent, back to 60, then to 55: one 5 percent step per press, the focus staying on it |
| Down, Enter | `Mute` is checked and the volume slider goes grey; Up from `Mute` then does nothing (a disabled slider is not focusable) |
| Enter again, Right | `Mute` unchecks and the slider is live again; Right from `Mute` focuses the vertical fader |
| Down (on the fader), Up, Up | the fader steps its own way: down 1, then up 2 (UP and DOWN step a vertical slider; LEFT and RIGHT leave it); the focus stays on it. Left leaves it for `Mute` |
| from `Mute`, Down x4, Enter | `Hard` is chosen and `Normal` is cleared (one member of the group at a time) |
| go back to `Interface size`'s slider, Right, Right, then Left x3 | the whole menu grows a notch per Right (1.25, then 1.5, then no more), shrinks per Left (1.25, 1, 0.75), and the ring follows the slider at its new size |

This table is the order `tests/test_uinav.cpp`'s `testTheFixtureSettingsMenuIsWalkedInTheOrderTheHandoffExpects` holds on the reference layout (1920x1080), so on a window of another shape the ORDER is expected the same
(the rule is geometric and the layout scales both axes together) and a different order is a finding with the window size. **Then the things only hands and eyes can say:** (1) the pad's **deadzone**: rest the pad and push nothing: nothing may move or show a ring
(a stick that drifts must not navigate: the stick is not an input of navigation at all); (2) **the D-pad and the face buttons** both ways (A accepts, B does nothing); (3) **holding a direction** moves ONE step: there is no auto-repeat (this is a known gap to rank, not a failure);
(4) **the mouse** hides the ring when it moves and keeps the focus: press a direction afterwards and the FIRST press only shows the ring again, the second moves; (5) **a press and the game**: in a scene with a game that reads the arrow keys (`assets/scenes/MainScene.scene` has flying controls in the editor,
a packaged game with a `PlayerScript` is the better one), while the ring is showing the game's keys are held back and when it is hidden they are not; the press that first shows the ring ALSO reaches the game (known, the one-press leak: say whether it is noticeable); (6) **geometric navigation picks what a player expects**, or does not: the fixture was first drawn with a 360-pixel
mute box under a 560-pixel slider and the doubled sideways rule walked past the box (the cloud found that by test and widened the toggles). Note any menu shape where the pick surprises you; the rule is the card's default (nearest in the half-plane, the sideways offset counted twice) and neighbour overrides were deferred. (7) **left-stick navigation is not built**: say if you miss it.
(8) the focus ring's look: its colour against the panel and against a skinned button, its thickness and distance at 720p and at 1080p, its corners round a rounded button.

### V5: Record a menu session, replay it on another machine, and shake the mouse while it plays

On laptop A, a packaged copy from V3:

```
C:\scratch\s14pack\SupersonicEngine.exe --scene tests/fixtures/ui/ui_widgets.scene --fixed-step --record C:\scratch\menu.replay
```

Drag the volume slider back and forth, click Mute twice, choose Hard with the mouse, press a few arrows and Enter, then close the window. Expect the file's first line `SUPERSONICREPLAY 3` and at least one tick line holding ` uiv ` (`findstr " uiv " C:\scratch\menu.replay`; Git Bash `grep -c ' uiv ' ...`).
Copy it to laptop B and to the PC and on each:

```
build\Release\SupersonicHeadless.exe --scene tests/fixtures/ui/ui_widgets.scene --replay C:\scratch\menu.replay
C:\scratch\s14pack\SupersonicEngine.exe --frames <M> --fixed-step --scene tests/fixtures/ui/ui_widgets.scene --replay C:\scratch\menu.replay
```

(The headless run first: the recording ends it, and it prints `Replay reproduced M of M recorded tick(s)`; that `M` is the `--frames` of the windowed run, because the recording was made with `--fixed-step` and a frame is then a tick while time never stops.) Expect `Replay reproduced N of N recorded tick(s)`, exit 0, and the same `[Headless] ... hash=...` on both machines and on both laptops (the checkpoints are the file's own; a different hash from the recording's checkpoint is `Replay diverged at tick T`, which is the finding).
**Then the control that needs a hand:** replay it windowed (not hidden) and, while it plays, drag the mouse across the sliders and click the Mute box: the replay must still reproduce (a live pointer changes neither the value a script reads nor the number of ticks on which it hears a change), the sliders move as the RECORDING moved them, and the menu may flicker between what you do and what the file says (a view of the live pointer is not the tick's). Report whether the hashes of the same recording agree across the machines and the compilers.

### V6: The menu under the validation layers and synchronization validation (both laptops, the PC)

```
cmake -B build-val -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_ENABLE_VALIDATION=ON
cmake --build build-val --config Release --target SupersonicEngine GameScripts
$env:VK_LAYER_PATH = "<Vulkan SDK>\Bin"
.\build-val\Release\SupersonicEngine.exe --hidden --frames 120 --fixed-step --window 1280x720 --scene tests/fixtures/ui/ui_widgets.scene --screenshot-ui C:\scratch\val_menu.png
$env:VK_LAYER_VALIDATE_SYNC = "1"      # and again
```

(Make the same packaged copy as V3 from the `build-val` binaries and run that, so the editor's panels are not in it.) Expect `[Engine] Clean exit with validation active.` both times and the same PNG as an unvalidated run of the same machine. A UI pass draws through ImGui's own backend and the engine adds nothing to a queue,
so the expectation is no message; **the new things drawn are ImGui draw-list primitives (circles, filled and outlined rounded rectangles, nine-sliced textured quads, the nearest-sampler callbacks around a skin picture that asks for nearest)**, which the cloud's validation run (lavapipe) said nothing about.
Also run `tools/check.sh validation` (Git Bash or WSL) if you have the layers there.

### V7: A UI picture, engine before S14 against after, on real GPUs

Build `1ff6593` (the S13 tip, S14's base) in a second tree, copy each engine beside a `game.manifest` as V3, and run each, twice, from the repository root, on three scenes:

```
<old or new engine> --hidden --fixed-step --frames 30 --window 1280x720 --scene assets/scenes/MainScene.scene --screenshot-ui <abs>\main_old.png        (and main_new.png)
<old or new engine> --hidden --fixed-step --frames 30 --window 1280x720 --scene assets/scenes/AllPasses.scene --screenshot-ui <abs>\all_old.png         (and all_new.png)
<old or new engine> --hidden --fixed-step --frames 30 --window 1280x720 --scene tests/smoke/activation_hud_active.scene --screenshot-ui <abs>\hud_old.png  (and hud_new.png)
```

Expect each old and new PNG **byte for byte equal** (each run twice equal to itself first). All three carry a HUD (panels, texts and, in the smoke scene, a button) that uses nothing S14 added. A difference is the most important finding of this step: the UI draw pass took a new path for a scene with no new element.
**What the cloud measured** (13 December, GCC 13.3, Release, lavapipe under Xvfb; engines built from `1ff6593` and from the S14 tip as packaged copies, each run twice, from the repository root, with a fourth scene, `tests/smoke/activation_hud_inactive.scene`, the same HUD switched off, as the control that a difference CAN show): every old and new pair was byte for byte equal and every run equalled its repeat, on `MainScene` (`dd22438564aecc8302759c58dce4e459`), `AllPasses` (`993658dd6153a746e4daa56caadabcbc`), the smoke scene with its HUD (`69ea227e188ceb38de4dfa87b0186786`) and the control (`ae0817e16e2748e8f2501de593a3b644`); the control differs from the HUD scene, so the comparison is capable of seeing a HUD change. These md5s are lavapipe's and are not values to expect on a laptop: the claim to repeat is old equals new, per machine. The script is `/home/user/w2-evidence/S14/ui-ab.sh` on the cloud box (it is S13's, with the two engine paths changed). The fixtures (`tools/fixtures.py diff`) cannot see the UI pass; this step can.

### V8: The editor, hands on (both laptops)

Open the repository in the editor and `tests/fixtures/ui/ui_widgets.scene`:
1. **The Inspector.** Select `MusicVolume`: a **HUD Slider** section (value, min, max, step, horizontal, anchor, offset, size, four colours, the three picture boxes, enabled, visible, Blocks Game). Select `Muted`: a **HUD Toggle** section (label, group, checked, five colours, the two picture boxes, font, blocks game). Select `Apply Button`: the HUD Button section has a **Skin** node
   with five picture boxes, a border and a texture size. Drag a PNG from the content browser onto a picture box: it is accepted and applied at Enter or when the box is left (as the HUD Image's path is), is an undo step, and survives Save and reopen. Right-click an entity > Add Component lists a HUD Toggle and a HUD Slider; the hierarchy's Create menu lists HUD Toggle and HUD Slider. None of these has ever been clicked by anybody: say what looks wrong (a box too narrow, a label cut, a combo that does not open).
2. **A click on a HUD element does not select the world behind it.** Open `assets/scenes/MainScene.scene`, Create > HUD Button, give it an offset that puts it over a visible object, and click the button in the viewport: nothing is selected or the selection is unchanged (before S14 the object behind it was picked). Click the object elsewhere: it is picked. Drag a selection from the world across the button: the stroke is still the world's.
3. **The keyboard while playing.** Press Play in the editor on the fixture scene, click the viewport (to give it the keyboard) and press Down: the ring appears (the editor publishes navigation input only for a viewport that is playing and has focus); click on another panel (Inspector) and press Down: nothing moves. Stop: the focus and the ring are gone, and Play again starts with no focus.
4. **A script hides each kind.** (With the plugin built: it is beside the editor.) Add a script entity calling `ui->setVisible` on a toggle (nothing in the fixture does: this is covered by `test_scripts`; do it only if it is cheap).

### V9: Magic Portals' pointer-routing suites against this engine (an agent with that checkout)

Magic Portals reads `ViewportInfo::pointerOverGame` at `game/MagicPortalsLayer.cpp:15148, :15239, :15692 and :15762` (line numbers of the card's day) and sets it in nine of its suites; its only engine UI is three non-interactive `UITextComponent` labels (which never block). Build it against this tip and run every suite that sets or reads
`pointerOverGame` (`grep -l pointerOverGame tests/*.cpp` in that repository), once. Expect every verdict and every check count unchanged: the pre-tick pass takes its early out for a registry with no button, text field, toggle, slider or blocking panel, and does not touch the flag. Also build a `Magic Portals` suite that constructs an `Input::TickInput` (four do): `uiValues` is a new member with an empty default and `operator==` compares it, so a brace initialiser that lists members in order may need no change; report any compile error verbatim.
Penumbra uses none of this.

### V10: Touch (UNVERIFIED anywhere): a phone or a touch screen

The card's second manual test. A game with an engine button and a world tap handler (Magic Portals on Android is the one in hand): tap the button; tap empty ground right after; tap the button again right after that. Expect the button's action on the first and third, and the ground tap (not swallowed) on the second. The pointer jumps to the finger at press time and stays where it lifted (the backends feed the engine's pointer from the finger), which is the case the pre-tick pass was designed for, and
the only evidence it works is a synthetic pointer in `test_uiinput`. Report what happens at a tap shorter than the gap between two ticks (a 20 Hz game on a 144 Hz display: the press is folded into the first tick after it), and whether a slider drags under a finger and ends when it lifts, and whether a hover colour sticks after a tap (an old property).

### V11: The cloud's sample plugin, built and loaded by MSVC, hearing a widget change

`SettingsMenuScript` is the only script in this repository that uses `ctx->widgets`, and the cloud ran it only through the real engine built with GCC. On the PC with `GameScripts.dll` built by MSVC: run V3's first command, drag the volume slider and check that the menu behaves as V3 describes (mute greys the slider: the script's `wasChanged`, `setEnabled`; the scale slider rescales the menu: `setUiScale`). Expect the log to show `Registered plugin script 'SettingsMenuScript'` and no refusal. If the engine and the plugin are from different builds
(the plugin built against 14.11 and the engine older), the plugin loader says the plugin is newer than the engine and the menu is just a menu. `UI_VALUE_CHANGED` (the event the script ABI exposes as kind 3) is heard by a plugin through `ctx->events`: nothing in the sample plugin listens for it; `test_scriptabi` drives one through the real pass.

### V12: The renumbering of the ABI minor (the Wave 2 merge kept 14.11)

Not a check, a list. S14's block is **14.11** (written provisional; kept at the Wave 2 merge) (S11's audio block takes 14.9 and S12's input appends take 14.10 in the same wave; whichever order the merge lands in, the owner assigns the numbers; **the review pass added a note to the header's table and nothing else: the three lanes did not file their minors by the table, so after the merge CHECK that 14.9, 14.10 and 14.11 are three different numbers in the history entry, the pins and `kSlotsByMinor`, and that no two blocks claim one minor**). The places that carry the number are: the history entry and `SUPERSONIC_SCRIPT_API_MINOR` and the pins at the foot of `src/core/ScriptPluginApi.h`, the rows of `kSlotsByMinor` in `tests/test_scriptabi.cpp` (the 14.9 and 14.10 rows there are placeholder copies of 14.8 because the other lanes' minors are not on this branch: the merge replaces them with the real ones), the minor pin in `tests/test_scripts.cpp`, the three event-constant pins in `tests/test_events.cpp`, the prose in UPGRADING's stage 3 and 5 entries and the card. The event KIND (3) is not a minor and should survive the merge.

### V13: What is not built, for the owner to rank

Left-stick navigation; auto-repeat when a direction is held; explicit focus neighbours by name (the card deferred it to the entity-reference card); text fields as navigation targets; a numeric read-out on a slider; touch UI rules; dropdown, tabs, spin box, scroll views; data binding. None of these is a check. Say which of them the two laptops' hands miss first.

**Left open by the review pass, for the owner to rank (each is written in the card's "Review and fix pass" and in UPGRADING's review entry):**

- **A moving hand over a layout the slider sets is still a feedback loop.** The review's fix stops a STILL pointer flipping the interface-scale slider (V3 has the eyes check, held still and moved slowly); a hand that moves while the slider changes the layout under it can still jitter, because the value is a function of the layout the value sets. A menu that applies such a slider on release has no loop, and the sample `SettingsMenuScript` says so. Whether the engine should apply a scale change at the end of a drag by itself is a design call this pass did not make.
- **The live recorder's memory is uncapped:** it keeps one 16-byte level per widget per tick of a recording in progress (the budget guards only the file READER). A game with hundreds of widgets recording a long session holds gigabytes; the measurement on a real session, and a delta-encoded in-memory form if it matters, are the owner's.
- **S4's wall-clock case** `testWorldPositionCostsTheDepthOfTheHierarchyAndNotItsSquare` (`test_scriptabi`) compares two timings and can fail under load with nothing wrong; if a slow machine's `ctest` shows it, run the suite again alone before calling it a finding. It is not S14's and was not touched.

## Outcome

*(empty: to be filled in by the verifying agent)*

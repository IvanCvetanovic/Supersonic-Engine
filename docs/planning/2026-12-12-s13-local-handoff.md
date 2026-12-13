# Local verification handoff: UI layout and presentation (S13, stages 1 to 4 and 7), 12 December 2026

**Read this first if you are the agent asked to verify S13 on the owner's PC and laptops.**
It says what S13 changed, what the cloud session has and has not checked, what it could not implement at all, and what to run, in order,
with the result each step should give written down *before* the run. It is a document of the same kind as the others in this directory
([2026-11-28-s7-local-handoff.md](2026-11-28-s7-local-handoff.md), [2026-11-29-hu17-local-handoff.md](2026-11-29-hu17-local-handoff.md) and the ones they list). Their Rules
and recipes apply here unchanged and are not repeated: a failing check is a finding and never a number to re-pin; a moved value in a game is the most important thing you can
find; run each executable once (Smart App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake and SDK versions; report on a
branch, not `main`.

The work is [card S13](2026-11-27-plan/cards/S13.md) of the [detailed plan](2026-11-27-detailed-plan.md), Wave 2 lane B, on branch `wave2/b` after `0c09aac`. **Five of its eight
stages are built; stages 5 (`UIText::Layout`) and 6 (`TextShaping`) are not**, so a label with Arabic in it is still unjoined and left to right, and nothing wraps, shrinks or
gets an ellipsis. **The code to verify** is the tip of that branch at which this file exists. The commits:

| Commit | What |
|---|---|
| `78425bc` | stage 1: `UITextComponent::worldSpace` is saved (`"WorldSpace"` under `UIText`, only when true), and a World Space box in the HUD Text inspector. Before it every save, load, undo step, prefab round trip and Play/Stop turned a world-space label into a screen-space one |
| `5f69aba` | stage 2: `UICanvas::UIScaleSettings` (Height, Width, Shrink, Match, `userScale`, `minScale` and `maxScale` where 0 is no limit), `ScaleFor(size, settings)` and `ScaleOf(registry, rect)`; the draw pass and the input pass take their scale from `ScaleOf`. Absent settings are today's rule to the bit |
| `e8ef70a` | stage 3: `UIImageComponent::path` (a HUD image by asset path, with the file's identity), read by the UI image store through a resolver in the registry context, sampled by the `.meta` (Nearest through the backend's sampler draw callbacks), saved, repointed with a moved PNG, invalidated by the asset watcher, prefetched after a scene load; the Inspector's HUD Image section |
| `28ccf22` | stage 4: `UIFonts` (a table of named faces, each a list of files merged under the first), `font` on UIText, UIButton and UITextField, the `Font` scene key, `--fonts <path>`, the manifest key `Fonts`, the convention `assets/fonts/fonts.json`, the packager, the startup error, `tools/verify-ui-fonts.sh`, the fixtures under `tests/fixtures/ui/` |
| `43b0589` | stage 7: `BitmapFont::Measure` and `BuildText` read UTF-8 (a malformed byte is U+FFFD by the maximal-subpart rule), `BitmapFont::SetByteWise(true)` restores one byte, one glyph id, the public decoder `DecodeUtf8` |
| `94a76d5` | the closing commit: the mutants folder's README for stages 4 and 7, the card's As built, the tracker row and this file |
| `a1c2625` to `2daf695` and what follows | the review pass of 13 December (below): the Debug-build aborts of `test_uilayer` and `test_uitext`, a font file ImGui could not open, `ScaleFor`'s Match ends and non-finite input, `Define` of a face again, the Inspector's Image path, the suites' floors. Its own commits and notes are in the section after "What the cloud checked" |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the other records in this directory this is a dated snapshot: append your
results to the Outcome at the foot, on a branch (`local-verification-s13`), and do not edit the sections above it.

## What S13 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has five S13 entries (stages 7, 4, 3, 2 and 1, newest first). In short:

- **Neither live game uses any of it.** Penumbra and Magic Portals draw their text and UI from their own font code (the card's searches are in its Affects line), so no game's picture,
  hash or suite is expected to move, and the engine UI is not in `--screenshot` (only in `--screenshot-ui`).
- **Everything new is opt-in and its default is today's output to the byte.** A scene that names no face and has no world-space label is written as it always was; an empty `font` draws
  with `ImGui::GetFont()`; absent `UIScaleSettings` is `ScaleFor(size)`; an image with no `path` is the handle it was; a string with no byte above 0x7F measures and builds as before.
- **Fonts.** A game with a table (`--fonts`, the manifest's `Fonts`, or `assets/fonts/fonts.json`) names faces in components; later files of a face are fallbacks per code point;
  a game that lost its table or a face stops at startup naming it (the editor logs it and draws the default).
- **Text in the world.** `BitmapFont` decodes UTF-8; a Latin-1 caller calls `SetByteWise(true)`.
- **A rule for game code (ARCHITECTURE.md 10d):** what `UISystem::LayoutStacks` and a text measure return is a view, made of the window, the display and the C library, and must never
  enter the tick.

**Values that moved on purpose: none.** `MainScene` records `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after, `TimeStutter`
`6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`, `RandomWalk` `f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`, `SignalDemo`
`6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`, the bench's four checksums and `test_shapecast`'s `429f5a7e8e997a7f` are as they were.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe under Xvfb unless a line says otherwise, at the tip `43b0589` (the closing commit `94a76d5` changes documents and one comment of a mutants tool; **the review pass of 13 December changed code after it, and what was re-run is in the section after this one**). Every log is in
`/home/user/w2-evidence/S13/gate/` on the cloud box and is not in git.

- **Build:** every target of `build-check/release` (the engine, the editor, the plugin, the headless program, the hosts, 85 suites), no warning. A shader build was not possible (no `glslc`) and not attempted;
  `git status -- assets/shaders` is empty and no `.spv` was written.
- **ctest, serial (`-j1`, `SUPERSONIC_REQUIRE_DEVICE=1 SUPERSONIC_REQUIRE_DISPLAY=1`, under `xvfb-run`): 100% passed, 0 failed of 87** (`test_activation` and `test_hotreload` Skipped, as before). Last lines of the suites S13 touches, the numbers to compare a
  different compiler against: `test_uitext` 149 checks (new), `test_bitmapfont` 239 (it was 40 at its floor), `test_gameruntime` 4079, `test_launchoptions` 6534, `test_packaging` 51, `test_serialize` 1001, `test_undo` 312, `test_uicanvas` 523,
  `test_uiinput` 99, `test_uilayer` 109, `test_assetdatabase` 153, `test_gpupass` 525, `test_simdriver` 1884, `test_determinism` 388.
- **`tools/check.sh docs`:** the counts (85 suites), the badge, the table, the registrations, the named paths, the tick's step names, the shader pin and the golden tables agree, at every commit of the lane.
- **`SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay`: exit 0.** MainScene 180 of 180 with the pinned checkpoints `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`, TimeStutter 105 of 105 (`6b1ecbde79b924fa 2b227727a80e7ed2 ca98dbe68e95102f`), RandomWalk
  (`f465c7a6937e3500 90f318ef7d4b0dbe 9aeeb8985b0e3984 aaa6b04ec8e48823`), SignalDemo (`6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`), the parented and interpolated worlds, each with its corrupted checkpoint caught, the seed probe and its two controls, the stall and hold probes.
- **The corpus against the Wave 1 base (`/home/user/corpus-base-w1`), `trace,recording.replay,exit`: identical, 29 of 29 lines, 70 files**, the two runs of this build byte-identical.
- **`tools/check.sh headless`: exit 0**, the link check passed with every control (no Vulkan, X11 or ALSA in the headless programs, no window, renderer or editor class, no new include from `src/renderer`, `src/platform` or `src/editor` in the closure).
- **`tools/check.sh frames`: exit 0**, including `tools/verify-ui-fonts.sh`: F1 to F7 and its four controls held (the table is loaded by the app, built into the atlas of a real backend and drawn; the same scene without `--fonts` draws a different picture; a packaged game that lost its table or a face stops naming it; the editor logs and goes on).
- **`tools/check.sh bench`:** `physics_bench`'s four checksums equal the recorded ones: `stacks d4249878ec95c880`, `queries cbcced82187a528c`, `chains 1742f35dae6322aa`, `triggers 3c82297a7731e98e`.
- **`tools/check.sh options`: exit 0** (the suites and plugin OFF, the headless program there, and a game's view of the engine: nothing S13 added leaks into a subproject build; `tests/CMakeLists.txt` changed for `test_uitext`).
- **`tools/check.sh speed`:** the `[Counts]` and `[Sim]` blocks of the four scenes equal `tools/speed/counts.json` exactly.
- **`tools/check.sh validation`: exit 0**, a second Release tree with the layers ON and proven loaded: the device suites four times (plain, Vulkan 1.0, the compact scene, synchronization validation), each setting asserted to have taken effect; `verify-frames.sh --require-validation` plain, compact and synchronized, with `--gpu-timers --debug-labels` and the debug view; every control that must fail failed, the deliberate hazard included. **What that does and does not say about S13:** `test_gpupass` ran the new image path (a Nearest picture between the backend's sampler callbacks, read back from the real pass) under the layers and under synchronization validation on lavapipe; **no validation run drew a font from a table**, because the fixture scene and the table were run through the engine only by `tools/verify-ui-fonts.sh` in the Release tree without the layers. U4 and U5 are therefore the first run of the font flush under the layers, and of the sampler callbacks on a real driver.
- **`tools/fixtures.py diff`** of the Wave 0 engine (`c877307`, which is NOT the lane's base `0c09aac`: U8 compares against that one) against this tip's engine (the validation tree's): **11 of 11 fixtures identical** (the two reference scenes and the nine fixture scenes). **What that says and what it does not:** the fixtures are captured with `--screenshot`, the composited scene BEFORE the ImGui pass, so they say the 3D passes did not move across Wave 1 and S13 together; they cannot see the UI draw pass, where S13's code is. The review pass of 13 December took that picture, `--screenshot-ui` of the engine at `0c09aac` against the review tip on three scenes with a HUD: byte for byte equal (the numbers are under U8 (b)). It is lavapipe's; U8 (b) is yours on real GPUs and MSVC.
- **Clang 18.1.3:** a Release build of every target with `SUPERSONIC_WERROR=ON` (no warning) and all 87 ctest entries pass, with the same check counts as GCC for every suite S13 touches (`test_uitext` 149, `test_bitmapfont` 239, `test_gameruntime` 4079, `test_launchoptions` 6534, `test_packaging` 51, `test_serialize` 1001, `test_undo` 312, `test_uicanvas` 523, `test_uilayer` 109, `test_assetdatabase` 153, `test_gpupass` 525).
- **Failing first**, each against the unmodified code (the logs are in `/home/user/w2-evidence/S13/red/`): stage 1 `test_serialize` 3 failures and `test_undo` 5; stage 2 `test_uicanvas` 10 or more, `test_uiinput` 2, `test_uilayer` 1; stage 3 `test_serialize` 8, `test_undo` 4,
  `test_assetdatabase` 13, `test_uilayer` 8, and the sampler cases (`test_uilayer` 2, `test_gpupass` 1 on the pixels of the real pass); stage 4 `test_launchoptions` 6, `test_gameruntime` 8, `test_packaging` 7, `test_uitext` 10 (and 9 more with only
  the TrueType magic accepted), `test_serialize` 8 of 1001, `test_undo` 4 of 312; stage 7 `test_bitmapfont` 58 of 182 against a stub that kept the byte reading. Cases added later (two live contexts, a face defined again, the shadow and the caret in a face,
  a face with no name, a short font file, a loose font in `assets/fonts`, escaping in the codec, the hook added once, a junk file never handed to ImGui) were validated by the mutation passes, each of them killing a mutant, and not run red one by one.
- **Mutation:** `docs/planning/2026-12-12-s13-mutants/README.md`: 75 mutants for stage 3, 113 for stage 4 (109 killed, 4 equivalent) and 9 through the real engine (8 killed, 1 survives: the order of the font flush against the backend's `NewFrame`, which is U4), 39 for stage 7 (all killed), and statement-deletion sweeps
  over `UIFonts.cpp`, `BitmapFont.cpp` and every function stage 3 created, each survivor tested or explained. The earlier stages' are in `docs/planning/2026-12-09-s13-mutants/`.
- **An agent looked at the fixture scene** through `--screenshot-ui` on lavapipe (the capture is in the cloud's evidence folder, not committed): the faces draw, the Arabic is unjoined and left to right, the kana and ideographs are drawn, the checkerboard is crisp. **No person has**; U2 is yours.
- **Not run in the cloud, and so your list:** everything in the table above, MSVC, the PowerShell scripts' new parameters (none were added by S13), a second CPU, both games' suites, `tools/check.sh asan` and `tsan` (S13 adds no thread, atomic or lock).

## The review pass of 13 December 2026, and what it changes in the lists above

An independent review of `0c09aac..94a76d5` brought eighteen findings. Each was re-checked against the code (a probe, a failing test, or the file's own text) before anything was changed; fifteen were real and were fixed (two of them in part: of the five thin spots, the store's lack of eviction is not changed, and `test_gpupass`'s floor is left where it is), and three are not S13's to change (two layout behaviours that were already so at `0c09aac`, and the fit and truncation rules of stages 5 and 6, which are not built). They are answered below and in the card.
The commits, on top of `94a76d5` and in order: `a1c2625` (the draw-list reader of `test_uilayer` asked ImGui for the texture id of a font-atlas command, which asserts), `944867d` (`ScaleFor`: Match ends exact to the bit, NaN and infinite input, the
`textureSize` comment, the six-argument `LayoutStack`, UPGRADING stage 3), `ad1f164` (`UIFonts`: a font file is checked before ImGui reads it, ImGui's own refusal is a log line, `Define` of a face again is no work), `dc472fb` (the floors),
`aa06753` (the Inspector's HUD Image path), `2daf695` (`maxp` is required, more cases), `fdc1a15` (boundary cases found by the mutation pass) and the commits of documents after it.

**What was wrong that mattered.** (1) **No cloud gate had run with asserts on.** `tools/check.sh` builds only Release trees; the two new suites aborted in a Debug build (`test_uilayer` on `ImDrawCmd::GetTexID()` of a font-atlas command, `test_uitext` on a font file
ImGui could not parse), and so would a Debug editor handed a short or damaged font. (2) **A font file that starts like a font and stops early crashed the process**: stb_truetype trusts the lengths a file states about itself (a 300-byte cut of the Arabic
fixture died with SIGSEGV in a Release probe). The engine now checks the file first: 100 bytes or fewer is refused (ImGui asserts on it), the first word and a collection's header, the table directory and every table inside the file (64-bit sums), the tables a face needs
(`cmap`, `head`, `hhea`, `hmtx`, `maxp`, `loca` or `CFF `) and each long enough for what stb_truetype reads of it; the line names the file and says why. What is INSIDE a table is still not checked, so a file that passes and fails in ImGui's parse is refused by ImGui with
its assert switched off for that one call (and put back). (3) **Two suites' floors were their pre-S13 counts**, so deleting every S13 case from `test_packaging` or `test_assetdatabase` left them green.

**The counts after the pass** (GCC 13.3 Release, and the same in Debug with `-D_GLIBCXX_ASSERTIONS` for every suite listed, and on Clang 18.1.3 for every suite listed): `test_uitext` **408** (was 149), `test_uicanvas` **1186** (was 523), `test_uilayer` 109, `test_packaging` 51, `test_assetdatabase` 153,
`test_serialize` 1001, `test_undo` 312, `test_uiinput` 99, `test_gameruntime` 4079, `test_bitmapfont` 239, `test_launchoptions` 6534, `test_simdriver` 1884, `test_determinism` 388, `test_gpupass` 525 (526 in the Debug tree: a leg that depends on the device). **The floors are now the counts** for every touched suite but `test_gpupass`
(250, deliberately: its count moves with the device and the build), so **a LOWER count on MSVC is a finding, not a floor to lower**; the floors' comment says so. Where a list above gives an older number (149, 523), this paragraph is the current one.

**What the review pass ran, and where** (all on the cloud box: GCC 13.3, Mesa lavapipe under Xvfb, `-j2`; Clang 18.1.3 where said):

- A Debug tree (`build-check/debug`, `-D_GLIBCXX_ASSERTIONS`, `SUPERSONIC_WERROR=ON`): twelve CPU suites (the counts above, `test_launchoptions` and `test_simdriver` included) and `test_gpupass` under Xvfb (526 checks, validation active, 0 errors), all exit 0. **This is the first run of S13's suites with asserts on.**
  U1's Debug leg on MSVC is the same claim on the CRT's asserts, and has not been run.
- Every target of `build-check/release` with `SUPERSONIC_WERROR=ON`: no warning; **ctest serial, 87 of 87 passed** (`test_activation` and `test_hotreload` Skipped as before); the suites above directly, with the counts above.
- `tools/check.sh docs`: passed. `SUPERSONIC_REQUIRE_DISPLAY=1 tools/check.sh replay`: the eleven pinned recordings reproduced with their pins, every corrupted-checkpoint control caught, the stall, hold and seed probes passed (the run was detached, so its exit
  status was not captured; its log runs to the last probe's closing line, and has no failure line). **The corpus against `corpus-base-w1`, `trace,recording.replay,exit`: identical, 29 of 29 lines, 70 files**, the two runs of this build byte-identical.
- **A UI picture, old engine against new (U8 (b), above): byte for byte equal on three scenes with a HUD.** That is the check no earlier gate could make, and it is lavapipe's.
- Clang 18.1.3: `SupersonicEngine` and twelve suites rebuilt, no warning, every suite the same count as GCC.
- **Mutation:** `docs/planning/2026-12-13-s13-mutants/README.md`: 89 mutants of the new code and floors, 88 killed and one equivalent (a font of more than 2 GiB), and statement-deletion sweeps over every line the pass wrote (105 statements, each survivor explained or answered with a case).
  The boundary cases of `fdc1a15` (in `test_uitext` and `test_uicanvas`) exist because a first run left a mutant alive. Three of the mutants are killed only in a build with the standard library's or ImGui's asserts on.
- **Not re-run, with the reason:** `tools/check.sh bench` (no physics code changed), `fixtures`, `validation`, `speed` and `options` (the pass changed no CMake file, shader, renderer, tick step or committed picture, and the UI A/B above is equal).
  `git status -- assets/shaders` is empty, and no `.spv` was written.

**What the review pass adds to your list.** U1: also run a Debug build (MSVC's CRT asserts) and read each touched suite's count against the paragraph above. U3: the packaged folder lacks the fixture image (see U3). U8 (b) is a new picture check. U9: the typed path. Everything else is as it was; the findings the pass did NOT change anything for
(three pre-existing layout behaviours that disagree with comments in `UIStackComponent` and `UIPanelComponent`, the store's lack of eviction, stages 5 and 6) are in the card's As built under "The review pass", and none of them is a step here.

## What the cloud could not implement or test

This is the list the owner asked for, kept in one place and mirrored in the card's As built. Each item says what, why, and the step below that settles it.

| What | Why not in the cloud | Settled by |
|---|---|---|
| **Stage 5, `UIText::Layout`** (wrap, `Overflow` Visible/Clip/Ellipsis/ShrinkToFit, `maxLines`, `maxWidth`, `minFontScale`, `paragraphAlign`, `direction`, the layout memo, `test_uitext`'s layout cases) | The largest stage, and its direction rule and its use of the shaper rest on stage 6; the lane stopped at a stage boundary and does not commit half a stage | U13: a later session builds it |
| **Stage 6, `TextShaping`** (Arabic shaping to Presentation Forms-B, a simplified UAX 9 reorder, Magic Portals' hyphen rule as an option, both games' test corpora as the contract, `test_textshaping`) | It lifts Penumbra's and Magic Portals' `ArabicShaping` sources and copies both games' cases; those repositories are untrusted read-only data and are not on the box, so there was nothing to lift | U13 (an agent with the two checkouts) and U12 (people who read Arabic) |
| **Nearest crispness on a real GPU, and under the validation layers and synchronization validation** | The vendored backend ignores a texture's own sampler, so a picture whose `.meta` says Nearest is drawn between the backend's sampler draw callbacks; lavapipe samples exactly as asked, a real driver may not | U5 |
| **The too-wide-image check** | Decided against the device's own limit, which lavapipe makes 16,384 | U5 |
| **Hot reload of an edited PNG in a running editor** | The store's `Invalidate` and the watcher's call to it are held by suites; no suite constructs `SupersonicApp`'s watcher wiring | U6 |
| **Adding fonts after the Vulkan backend exists, under validation** | The faces are built at the top of `NewImGuiFrame`, before `ImGui::NewFrame`; the engine's own comment calls adding a font after backend init a use-after-free class of bug. The mutation that builds them AFTER the backend's `NewFrame` SURVIVES: on lavapipe the order cannot be seen | U4 |
| **A packaged folder on the owner's machines** (File > Package Standalone Game with `assets/fonts`, the folder run, a face deleted, the startup error) | The packager is held by `test_packaging`, the startup error by `tools/verify-ui-fonts.sh` on a copy of the engine; the editor's menu item and the folder it makes were not run | U3 |
| **MSVC** | Nothing here was built with it | U1 |
| **The Noto subsets and real OpenType-CFF Noto CJK files** | Not on the box; the fixtures are DejaVu and IPAGothic subsets and a 1,092-byte synthetic CFF font | U11 |
| **What Arabic and Japanese look like; eleven languages read by the people who read them** | An agent looked at one capture; the picture is repeatable and differs from the control without the faces, which is all a gate can say. Arabic is unjoined and left to right until stage 6 | U2, U12 |
| **HiDPI** (`AddText` sizes on a display scaled above 100 percent) | No such display | U10 |
| **Android and iOS font files** | Faces are read with `std::ifstream` from `assets/...`; on Android the assets are in the APK. Out of this card's scope | U14 |
| **LeakSanitizer** over `FontDataOwnedByAtlas` | `tools/check.sh asan` was not run (no room for the tree); a suite now counts the font sources the atlas owns | U7 |
| **The Inspector's font combos and the World Space box** | Editor look and feel: no suite reads them | U9 |
| **Magic Portals' suites against this engine** (`BitmapFont`) | The repository is not on the box | U15 |
| **`tools/verify-ui-fonts.sh` on Git Bash** | Written and run on Linux only; there is no PowerShell twin | U2 |

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 87 entries (85 suites, `test_reporttext`, `test_shaderlock`) pass; `test_activation` and `test_hotreload` may end Skipped as they did in the cloud; every suite's last line as in the list above | no platform-conditional code in S13's suites; the fixtures are read from the repository root (ctest sets it) |
| `MainScene`, `TimeStutter`, `RandomWalk`, `SignalDemo` replays | the checkpoints above, unchanged, on MSVC and on both CPUs | S13 does not touch the tick, the hash or the recording; nothing in a replay reads a font, a scale or a `BitmapFont` |
| fixtures: `tools/fixtures.py diff` between the engine before S13 (`0c09aac`) and after | every fixture identical | the 3D passes are not touched (the fixtures cannot see the UI pass: U8 (b) does) |
| `--screenshot-ui` of MainScene, AllPasses and `tests/smoke/activation_hud_active.scene`, old engine and new, packaged, hidden, 30 frames, 1280x720 | each pair byte for byte equal | an empty `font`, absent settings and a path-less image take today's code path (U8 (b)) |
| `ui_text.scene` with `--fonts tests/fixtures/ui/fonts.json`, hidden, twice | the same PNG byte for byte, different from the run without `--fonts`; log line `UI fonts: 3 face(s) from ...`; no `[UIFonts]` line | the faces are built at the same frame every time |
| the same picture, eyes | Latin, kana and ideographs drawn in the faces they name; Arabic letters drawn and UNJOINED and left to right (stage 6 is not built); the unknown name falls back to the default font; a nine-slice-free 8x8 checker crisp (Nearest) | see U2 |
| a packaged game whose manifest names a table or a face that is not there | a non-zero exit before the window, a line `UI fonts (<table>): ...` naming the file | held on Linux by `tools/verify-ui-fonts.sh` F4 and F5 |
| `BitmapFont` on ASCII | bit for bit what it was | held by `test_bitmapfont` against the font's own numbers |

## The checklist

### U1: Build and every suite, MSVC (once)

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Expect zero warnings and 87 passing entries. `test_uitext` (the new suite), `test_bitmapfont`, `test_gameruntime`, `test_launchoptions`, `test_packaging`, `test_serialize`, `test_undo`,
`test_uicanvas`, `test_uiinput`, `test_uilayer`, `test_assetdatabase` and `test_gpupass` are the ones S13 touches: compare each one's last line with the list above. **Run ctest with
`-j1` first** if a `test_packaging` failure says `failed copying cache/gltf`: that is a race with `test_gltf` that exists in the engine as it was (both use `cache/gltf` under the
build folder), found here and not fixed; report it with the `-j` you used. `test_uitext` builds an ImGui context with no backend and reads font files from `tests/fixtures/ui/fonts/`;
`test_gpupass` and `test_device` need a device and a window and are Skipped without one (that is the machine, not a pass).

### U2: The fixture scene through the real window, eyes on it (both laptops and the PC)

Needs a window. By hand (PowerShell; Git Bash is the same with `/`):

```
.\build\Release\SupersonicEngine.exe --fonts tests/fixtures/ui/fonts.json --scene tests/fixtures/ui/ui_text.scene
```

and the capture, as a PACKAGED game so that the editor's panels are not in it (`verify-ui-fonts.sh` makes the same copy: an engine beside a `game.manifest` that says `"Game": true`):

```
bash tools/verify-ui-fonts.sh --exe build/Release/SupersonicEngine.exe        # Git Bash; written and run on Linux only
.\build\Release\SupersonicEngine.exe --hidden --frames 12 --fixed-step --window 1280x720 --fonts tests/fixtures/ui/fonts.json --scene tests/fixtures/ui/ui_text.scene --screenshot-ui C:\scratch\ui_text_ui.png
```

Expect `verify-ui-fonts.sh` to end `held` (exit 0) with its controls; if it fails on Git Bash for a path or a tool, say so and carry on with the by-hand form, which is what matters. **Look at the
picture** in the engine window (the scene is a HUD of labels and a button and a field, and an 8x8 checkerboard image at the top right captioned with its size and `Filter Nearest`):
a line in the default font; `body:` in the merged face (Latin, then Arabic letters, then kana and ideographs); `arabic:` in the Arabic face; `japanese:` in the Japanese face; a line
that names a face the table does not define and so uses the default; a button and a field in the Japanese face. What is EXPECTED and is not a finding: the Arabic letters are
**unjoined and read left to right** (stage 6 is not built), and a line that does not fit is cut by the window and does not wrap (stage 5 is not built). What IS a finding: a missing
glyph box (a square) where a face has the glyph, the wrong face on a line, text off its box, the checkerboard smooth where it should be crisp (U5), or two runs of the capture differing.
Do it at two window shapes (a wide 1920x1080 and a tall 720x1280 or a phone-like 1080x2340 through `--window`) and note how the HUD scales: the default model is today's (window height over
1080), so the labels grow and shrink with the height only.

### U3: A packaged folder carries its fonts

Make a scratch COPY of the engine tree (do not edit the checkout): put `tests/fixtures/ui/fonts.json` and the `fonts/` folder beside it at `assets/fonts/fonts.json` and `assets/fonts/fonts/*.ttf`, and the scene at `assets/scenes/ui_text.scene`. **The packager copies only `assets/{shaders,scenes,textures,models,materials,audio,prefabs,branding,fonts}`**, so `tests/fixtures/ui/pixel8.png` and its `.meta` are NOT in the package folder: either copy both to `assets/textures/` in the scratch copy and edit the scene's image path to `assets/textures/pixel8.png` before packaging, or expect the checkerboard to be absent from the packaged picture (the log then has `Could not load the UI image ...`, which is the engine saying so, not a finding). Run
the editor from the copy, open the scene, **File > Package Standalone Game**. Expect: the status line says the package was written to `dist/GameRelease`; the folder holds `assets/fonts/fonts.json` and the fonts under it, and `game.manifest` has
NO `Fonts` key (the table is at the conventional path). Run the packaged executable from its folder: the log has `UI fonts: 3 face(s) from ...` and the window is the picture of U2. Then delete one face from the package folder and run again:
the process stops before the window with a line `UI fonts (<table>): the font file '<face file>' is not there`, and a non-zero exit. Then move the table to `assets/ui/fonts.json` in the copy, start the editor with `--fonts assets/ui/fonts.json`, package again:
expect the manifest to name `"Fonts": "assets/ui/fonts.json"` and the folder to run. Last, start the editor with `--fonts` naming a table OUTSIDE `assets/` and package: expect the package to FAIL and the status line to say `(the font file '<table>' is not under assets/, so it was not packaged)`.

### U4: Fonts added after the backend started, under validation (the survivor)

`FlushPending` runs at the top of `VulkanRenderer::NewImGuiFrame`, before the frame is begun. Build the validation tree (`cmake -B build-val -DSUPERSONIC_ENABLE_VALIDATION=ON`) and run, once plain and once with `VK_LAYER_VALIDATE_SYNC=1`:

```
$env:VK_LAYER_PATH = "<Vulkan SDK>\Bin"
.\build-val\Release\SupersonicEngine.exe --hidden --frames 120 --fixed-step --window 1280x720 --fonts tests/fixtures/ui/fonts.json --scene tests/fixtures/ui/ui_text.scene --screenshot-ui C:\scratch\val_ui.png
```

Expect `[Engine] Clean exit with validation active.` and no validation line about a texture, an upload or a destroyed resource. Then in the EDITOR with validation on, with a table loaded and a label naming a
face, add a face to the table file and name it in a label (a table is loaded once, at startup; adding a face while the editor runs is a script's `UIFonts::Define` or a later table load, which no menu does yet: the check is
the first frame of the run, in which every face is built at once). If any validation error appears, **record which frame it came on and report it, with the layer's text**; the mutation that builds the faces after the backend's own `NewFrame` is the
one survivor of the stage's mutation run, so the order is held by this step and by nothing else.

### U5: A HUD image by path: crispness and the sampler, on a real GPU

`tests/fixtures/ui/pixel8.png` is 8x8 with a `.meta` asking `Filter: nearest`; the scene shows it large. Expect hard square pixels at both laptops' GPUs and the PC's (an AMD iGPU, an NVIDIA RTX 3060 laptop GPU and whatever the PC has). Then
rename `pixel8.png.meta` away and run again: the same picture becomes smooth (bilinear). If the first is smooth, the backend's sampler draw callbacks do not reach the queue on that driver: that is a finding, with the driver version.
Run the first once more under the validation layers and under `VK_LAYER_VALIDATE_SYNC=1` (U4's command): no sync hazard around the sampler switch. On a device whose largest image is smaller than a source file, the log says `The UI image '<key>' is WxH, larger than the N this device can make an image of - it draws nothing.`
and the image is not drawn (lavapipe's limit is 16,384, which no committed file reaches; make a 20,000-pixel-wide PNG to see it, and delete it afterwards).

### U6: An edited PNG reloads in a running editor

Open `ui_text.scene` in the editor (a copy of the tree), select the image, and edit `pixel8.png` in an image editor, saving over it. Expect the log line `[AssetWatcher] ...pixel8.png changed on disk; reloading.` and the picture to change within a second or two,
with no restart. Then move the PNG in the Project panel: the scene's image keeps pointing at it (the path is re-pointed through the identity stamped into the scene; the status line says how many references were re-pointed).

### U7: LeakSanitizer and AddressSanitizer over the new suites

`tools/check.sh asan` (Linux, or WSL) builds an ASan + UBSan + LSan tree and runs every suite; the cloud did not (no room for the tree). The ones that matter here: `test_uitext` (the atlas owns the font bytes handed to it, and frees them), `test_bitmapfont` (a
decoder over 200,000 bytes of noise), `test_gpupass` (the image store). Expect a clean run, with the same check counts as the Release run.

### U8: Determinism did not move, and the UI pass draws what it drew

Two halves, because they are different claims.

**(a) The tick.** On the PC, MSVC Release, and across the two laptops' CPUs as in the S7 and HU17 handoffs:
`pwsh tools/verify-replay.ps1 -Config Release -ExpectCheckpoints "0:4b4f6070b2b09b25,60:d6a63d7ced40b341,120:a2a03d74d31e2069,180:146038be260a03e0"` (MainScene; the other pins are in `tools/check.sh`'s header).
Expect the checkpoints unchanged and the corrupted-checkpoint controls caught.

**(b) The UI pass, old engine against new, as a picture.** The fixtures (`tools/fixtures.py diff`) are captured with `--screenshot`, which is the scene BEFORE the ImGui pass, so they cannot see anything S13 changed in `UISystem`
(the scale, the image block, the font lookup). `--screenshot-ui` reads the swapchain image after the UI pass; that is the only capture that can. Build the commit before S13 (`0c09aac`) in a second tree, copy each engine beside a
`game.manifest` that says `"Game": true` (a packaged game: no editor panels, which `tools/fixtures.py` and `tools/verify-ui-fonts.sh` do the same way), and run each, from the repository root, on three scenes
with the same arguments:

```
<old or new engine> --hidden --fixed-step --frames 30 --window 1280x720 --scene assets/scenes/MainScene.scene --screenshot-ui <abs>\main_old.png        (and main_new.png)
<old or new engine> --hidden --fixed-step --frames 30 --window 1280x720 --scene assets/scenes/AllPasses.scene --screenshot-ui <abs>\all_old.png         (and all_new.png)
<old or new engine> --hidden --fixed-step --frames 30 --window 1280x720 --scene tests/smoke/activation_hud_active.scene --screenshot-ui <abs>\hud_old.png  (and hud_new.png)
```

Expect each old and new PNG **byte for byte equal** (and each run twice equal to itself first: if a pair differs, check that the old engine against itself is identical before reading anything into it). All three scenes carry a HUD (`MainScene` and `AllPasses` a panel and two texts, the smoke scene a panel, two texts and a button), so each exercises the text, panel and
button paths of the UI pass with no `font`, no image path and no scale settings; none carries an image by path, which `test_gpupass` and the fixture scene hold instead. If the HUD picture differs, that is the most important finding of this step: the UI draw pass took a new path for a scene that names no face and no image path, and the
difference is the evidence for which one. **What the cloud measured (review pass, 13 December 2026; lavapipe under Xvfb, GCC 13.3, Release, both engines built there):** the engine at `0c09aac` and the one at the review tip wrote byte for byte the same `--screenshot-ui` PNG
for `MainScene` (md5 `dd22438564aecc8302759c58dce4e459`), `AllPasses` (`993658dd6153a746e4daa56caadabcbc`) and `tests/smoke/activation_hud_active.scene` (`69ea227e188ceb38de4dfa87b0186786`), each run twice by each engine, every run a packaged
game; the control, `tests/smoke/activation_hud_inactive.scene` (the same HUD switched off), wrote another picture (`ae0817e16e2748e8f2501de593a3b644`), so the capture does see the HUD. The script and its output are `rf-ui-ab.sh` and `ui-ab/` in
`/home/user/w2-evidence/S13/` on the cloud box. These md5s are lavapipe's and are not expected on a GPU: what U8 (b) asks of you is old against new ON YOUR MACHINE, equal.

### U9: The editor, eyes on (both laptops)

Select a HUD Text, a HUD Button and a HUD Text Field: each has a **Font** combo listing `(default)` and the table's faces; picking one is an undo step; saving and reloading the scene keeps it, and a scene saved with no face has no `"Font"` key.
A HUD Text has a **World Space** box: tick it, save, close, reopen: it is still ticked (stage 1's defect). Add a HUD Image (right-click, Add Component): its Path field takes a PNG, Size and the nine-slice fields work.
**Typed paths (review pass):** the HUD Image's Path box used to commit at every keystroke, so typing `assets/textures/a.png` asked the image store, the asset watcher and the log about twelve half-written paths on the way. It now commits when Enter is pressed
or the box is left. Type the path of a file that does not exist there slowly (`assets/textures/nothing.png`, one key at a time) and check the log: before the fix every prefix that was tried (`assets`, `assets/`, `assets/t`, ...) was a path asked of the store and said `Could not load the UI image '<prefix>'`; now there is NO such line while typing, and ONE, for the whole path, once Enter is pressed or the box is clicked away from.
No suite drives the Inspector, so this one is held by a probe of the ImGui call pattern (`/home/user/w2-evidence/S13/rf-probe-pathfield.txt` on the cloud box) and by you.

### U10: HiDPI

On a laptop with display scaling at 125 or 150 percent: run U2's command in the editor window and compare the label sizes against the same scene on a 100 percent display (the HUD scale is the window HEIGHT over 1080 in either, so the labels should be the same
fraction of the window). Report any case where text is blurred, half-sized or clipped.

### U11: The real fonts

Copy `NotoSansJP-Bold.ttf` and `NotoSansArabic-Bold.ttf` from Penumbra's `game/data/fonts` (they are OFL, with their licence texts) into a scratch project beside a `fonts.json` with a face `body: [Latin, NotoSansJP, NotoSansArabic]` and run U2's scene against it: expect the same shapes as the
fixtures at the right weight, the Japanese from one file and the Arabic from the other in one line (the fallback). Also try one real OpenType-CFF font (a Noto Sans CJK `.otf`): the cloud only tried a 1,092-byte synthetic one. Note the first-frame hitch the larger files cost, and the atlas's growth in the log.

### U12: Arabic, and the other ten languages, read by people who read them

Stage 6 is not built, so the ONLY expected Arabic is unjoined, isolated forms in logical order. Ask the people who read Arabic what they see in a label, a button and a field, and write it down verbatim: it is the baseline stage 6 will change. For the other languages the eleven games' strings use
(Latin scripts, Cyrillic, Greek, Japanese), check that every character in a line of each draws: a face is a font with fallbacks, and a code point none of its files has is a box.

### U13: Stages 5 and 6 (an agent with the games' checkouts)

Not a check: the work that is left. Stage 6 lifts Penumbra's `game/render/ArabicShaping.{hpp,cpp}` and Magic Portals' `game/sim/ArabicShaping.{hpp,cpp}` (with its hyphen rule as an option) and both corpora (`test_pn_render_hud.cpp` near :1855-1890, `test_mp_arabic.cpp`) written
as unicode escapes into `src/core/TextShaping.*` and `tests/test_textshaping.cpp`; stage 5 is `UIText::Layout` and its integration in `UISystem`, the codec, the Inspector and `test_uitext`. Both are in the card. They go on this branch, in this order (6 then 5),
each failing first and mutated as the others were, and the suite count then becomes 86.

### U14: Android and iOS

Faces are read with `std::ifstream` from the path in the table. On Android the assets are inside the APK, which a plain `ifstream` cannot open, so a face there is reported unreadable and the default is drawn. Not in this card; to be decided when a game ships a font on a phone.

### U15: Magic Portals' suites against this engine (an agent with that checkout)

`test_mp_utf8`, `test_mp_fontbake`, `test_mp_hud` and `test_mp_langlayer` call `BitmapFont::Measure` on ASCII 32 to 126 plus a newline and on "Part 21", which decode identically, so none can move; run them against this tip once. `test_mp_layer` once for its three developer labels
(`UITextComponent` is unchanged for them). Penumbra uses none of this; its suite need not be run for S13. Report any verdict or check count that differs from the engine it pins.

## Outcome

*(empty: to be filled in by the verifying agent)*

# Local verification handoff: the script ABI 14.0, the tick-scope fixes and the layer seam (S4), 28 November 2026

**Read this first if you are the agent asked to verify S4 on the owner's PC and laptops.**
It says what S4 changed, what the cloud session has and has not checked, and what to run, in order,
with the result each step should give written down *before* the run. It is the fourth document of this
kind (the others: [2026-11-11-local-verification-handoff.md](2026-11-11-local-verification-handoff.md),
[2026-11-28-e0-local-handoff.md](2026-11-28-e0-local-handoff.md),
[2026-11-28-f8-local-handoff.md](2026-11-28-f8-local-handoff.md)). Their Rules (the E0 handoff's six) and
their recipes apply here unchanged and are not repeated: a failing check is a finding and never a number
to re-pin; a moved value in a game is the most important thing you can find; run each executable once;
absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake and SDK
versions (the RTX laptop's are still unrecorded); report on a branch, not `main`.

The work is [card S4](2026-11-27-plan/cards/S4.md) of the [detailed plan](2026-11-27-detailed-plan.md),
the one major bump of the script ABI that 19 other cards wait on. It sits on branch `integrate/wave0a`,
after X2 (stable entity ids) and F8 (the GPU-pass harness). **The code to verify** is the tip of that
branch at which this file exists. Behaviour last changed in the review fix pass (the last two rows below):
the closing commit changed documents and added one sample script (`MouseTurnScript`), and the fix pass changed
what a stale plugin at launch says, what `CheckPlugin` names, how `getWorldPosition` costs, and the flags
`GameScripts` is built with, and added tests. The commits:

| Commit | What |
|---|---|
| `2a5d051` | `Input::TickMouseDelta` and a text field's latched Enter (engine side only; nothing a plugin reads moved yet) |
| `49ca60a` | **ABI 14.0**: the major bump, `SupersonicEntity` tokens, the required minor, unconditional pins, order-independent positions, `test_scriptabi`, real plugin libraries in `test_hotreload` |
| `5ea68af` | `EngineLayer::OnSceneChanged` and `LayerStack::SyncScene` |
| the closing commit | the ledger summary and hashes, the card's as-built note, the tracker row, this file, `MouseTurnScript` |
| the review fix pass (826db61) | a plugin refused at launch is logged once; `CheckPlugin` names every missing symbol; `getWorldPosition` is O(depth) (was O(depth squared)); `GameScripts` builds with `-ffp-contract=off`; the header says which functions are tick, queued, frame and immediate; the pins guard refuses every spelling of a conditional; the ABI slots whose meaning changed (`mouseDelta`, `wasSubmitted`) and the token conversion in seventeen slots are pinned at the ABI; `test_layerstack` covers every route that replaces a scene |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the
other records in this directory this is a dated snapshot: append your results to the Outcome at the foot,
on a branch (`local-verification-s4`), and do not edit the sections above it.

## What S4 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has four entries and a summary (headings: "The script plugin ABI is
14.0", "A layer is told when its scene was replaced", "The pointer's movement and a text field's Enter
belong to the tick", and the summary on top of them). In short:

- **Every plugin must be rebuilt.** A plugin of ABI 13 is refused with `plugin API version 13 does not
  match engine version 14; rebuild the plugin against this engine's header`. A plugin of 14 must export
  three symbols; a missing `SupersonicScriptPluginMinor` is a refusal that names it. A plugin built against
  a minor above the engine's (`14.99` against `14.0`) is refused naming both.
- **An entity is a 64-bit `SupersonicEntity` token** (stable id in bits 0-52, the scene's generation in
  53-62; 0 is none; the old `0xFFFFFFFF` is gone). `SupersonicScriptContext::entityId` moved from offset 44
  to 48. The context is 112 bytes on a 64-bit build (96 before).
- **Three meanings changed under the bump:** `input->mouseDelta` is the movement since the previous tick;
  `ui->wasSubmitted` is the tick's Enter (0 on a replayed tick); and every script's own transform is
  written back after the *last* script of the pass, so no script reads a transform another script changed
  in the same pass.
- **New in 14.0:** `world.entityValid`, `getPosition`, `getWorldPosition`, `setPosition` (queued), a log
  block, `host->apiMinor`.
- **A registry that was not in use is put in use by a script's handoff** (the script's own entity, a
  raycast hit, a contact partner gets an id if it had none). `SupersonicApp`'s own registry is already in
  use, so no hash and no file the app produces moves.
- `GameScripts` (the sample plugin target) compiles with `-Wconversion -Werror=conversion`
  (`/we4244 /we4267` on MSVC).

**Values that moved on purpose:** none in any engine hash. `MainScene` records `4b4f6070b2b09b25
d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after S4 (the same four as X2's), and
`test_determinism`'s `kCanonical` 9336017844395371136, its recorded trails and X2's id-seeded
912080616527429447 are untouched. What moved is `test_scripts`' pins (version 14, the world block 9 to 13
pointers, `entityId` at 48) and the recorded `mouse` value of a tick whose frame ran other than one tick.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe (Vulkan 1.4.318) under Xvfb
unless a line says otherwise.

- **Build:** every target, no warning, including `GameScripts` under `-Werror=conversion`.
- **Every ctest entry passes** (70: 69 suites and `test_reporttext`, which found a JDK), with
  `SUPERSONIC_REQUIRE_DEVICE=1` and `test_device` run. Last line of each suite that S4 touched, the
  numbers to compare a different compiler against: `test_scriptabi` 388 checks, `test_hotreload` 50,
  `test_scripts` 58, `test_layerstack` 69, `test_input` 178, `test_uiinput` 95, `test_replay` 329,
  `test_entityids` 277 (unchanged from X2: no assertion in it moved). One check in `test_scriptabi` is shaped by the wall clock
  (the counts are not): `getWorldPosition`'s depth check asserts that four times the depth costs less than nine
  times the time (about 4 is linear, about 16 is quadratic), best of three. If it fails on a loaded machine, run
  it again before calling it a finding, and say what the two times it prints were.
- **`tools/check.sh docs`** (69 suites counted and documented) and **`tools/verify-replay.sh` on `MainScene`**
  (180 of 180, the corrupted checkpoint caught at tick 180, checkpoints unchanged from X2's).
- **A real plugin library through the real app.** `GameScripts.so` (the sample, built with the new flags) is
  loaded by `SupersonicEngine --hidden` and its `MouseTurnScript` is driven by a hand-edited recording: see
  step S4(b), which this section's numbers are the cloud half of.
- **Mutations, each reverted:** the version compare removed (a 13 plugin loads: `test_hotreload` fails 2
  checks, `test_scriptabi` 4); a world initialiser left out as MSVC would compile it (`world: slot 12 is
  null`); the write-back made immediate again (3); `getWorldPosition` read from the frame cache (4); the
  position ops left unordered (1); `Push` taking generation 0 (5) and the callback never called (10); the
  frame's mouse delta for the tick's in the accessor (5, 3 and 6 in the three suites that pin the latch).
  The fix pass added the same mutations at the ABI slots themselves, which the first pass had not made and
  which no suite caught then: `input->mouseDelta` reading `Input::MouseDelta()` (3 failures in
  `test_scriptabi`), `ui->wasSubmitted` reading `submitted` (5), and each of the eleven entity-taking slots
  that had no case of its own made to treat every token as "no entity" (1 to 9 each).
- **Not run in the cloud, and so your list:** anything under MSVC; the header's pins on a 32-bit ABI (they are
  written to hold on 32-bit ARM, where a 64-bit integer is 8-aligned, and never compiled there); a real
  Windows DLL swap; a mouse; a 144 Hz display; both games; the editor driven by a person; the shader blobs
  (S4 touches no GLSL and no `.spv`: `git status -- assets/shaders` is empty).

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 70 entries pass; every S4 suite's last line as above | S4 has no platform-conditional code in its suites |
| `test_determinism` on MSVC | unchanged pins: `kCanonical` 9336017844395371136, both trails, 912080616527429447 | S4 moves no hash |
| `MainScene` replay, `tools/verify-replay.ps1 -Config Release` | reproduces 180 of 180; checkpoints `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` | X2's values; S4 does not move them |
| the S4 mouse replay (step S4b) | reproduces 180 of 180 on MSVC and on both CPUs | the same float operations on every compiler: `GameScripts` itself is built with `-ffp-contract=off` (MSVC `/fp:precise`), as the core is. (The core's flag is PUBLIC on `SupersonicCore` and does not reach a plugin, which links none of it: until the fix pass the plugin had none, and the result held on x86-64 only because baseline x86-64 has no FMA instruction to contract into. Clang for arm64 fuses this very arithmetic without the flag.) |
| the same file with the movement changed to 11 pixels | diverges at tick 60, `got 1818272511593732414` | the recorded delta drives a plugin script through the ABI |
| the same file with the movement removed | diverges at tick 60, `got 9319146353072875260` (= `8154423bb0c926fc`, the no-mouse recording's checkpoint) | |
| a version 13 plugin DLL over the running 14 one, and one present at launch | refused once, message above, the running plugin stays loaded; at launch the same line is in the log and the console | steps S3.3 and S3.4 of the checklist |
| `GameScripts` on MSVC | builds with no warning under `/W4 /we4244 /we4267` | the sample has no narrowing in it |
| a 13-style narrowing put back in the sample | the build **fails** with C4244 as an error | the negative control for the flag |
| both games, built against this engine, own suites | the same verdicts and check counts as against the E0 engine (36ef7ef) or, if E0.3 has not run, at their own pins | neither uses the plugin ABI, the replay, or a text field (searched; see the ledger) |

## The checklist

### S1: Build and every suite, MSVC (once)

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Expect zero warnings and 70 passing entries (`test_device` and `test_gpupass` Skipped without a device or a
window is the machine and not a pass; `test_reporttext` needs a JDK). Launch each new executable once
(`test_scriptabi`, and the four plugin DLLs `hotreload_plugin_good`, `_old`, `_no_minor`, `_newer`, which are
built beside `test_hotreload` and loaded by it: Smart App Control may refuse any of them; that is the
machine, report it as "Not Run" with the exit code). **Launch `test_scriptabi` from the repository root**
(or let ctest do it: `tests/CMakeLists.txt` gives it that working directory): it reads
`src/core/ScriptPluginApi.h` by a relative path to hold the header's pins, and from the build directory it
fails with "was not found from the working directory", which is the launch's directory and not a finding,
and which would spend the one launch Smart App Control allows. Compare each S4 suite's last line with the cloud's. A
different count is a finding to explain, not to tune. **`test_hotreload` is the first test of this engine
that loads a real plugin DLL on Windows**: it copies one from the build tree to the temp folder, loads the
copy with `LoadLibraryA`, runs its script, and unloads it. If `LoadLibraryA` of a copy fails for a reason that
is not the plugin (a missing runtime, a blocked file), say which.

### S2: The sample plugin and its warning flags, MSVC

`cmake --build build --config Release --target GameScripts`. Expect it builds with no warning. Then the
negative control, in a scratch edit you do not commit: in `plugins/sample_scripts/SampleScripts.cpp` change
`std::unordered_map<SupersonicEntity, int> g_clickCounts;` back to `std::unordered_map<unsigned int, int>`
(and delete the `static_assert` under it). Expect the build to **fail** with `C4244` reported as an error
(the `/we4244` the target now carries; at `/W4` alone it was a warning a build log buries). Revert the edit.
If it builds, the flag is not doing its job: report that, it is the one reason the flags exist.

### S3: Hot reload by hand, with a real DLL (the Windows loop no automated test covers)

1. From the repository root run `build\Release\SupersonicEngine.exe` with `GameScripts.dll` beside it.
   Expect the log line `[HotReload] loaded GameScripts.dll with 11 script(s) (reload #1).`
2. Leave it running. Edit a constant in `breatheScript` and `cmake --build build --config Release --target
   GameScripts`. Expect `Detected change ... reloading.` then `loaded ... (reload #2)`, and the running
   scene using the new code without a restart.
3. **The stale plugin.** Build a plugin of ABI 13: `git worktree add ..\s4-old b018a46`, configure and build
   only `GameScripts` there (`cmake --build ..\s4-old\build --config Release --target GameScripts`), then
   copy that `GameScripts.dll` over `build\Release\GameScripts.dll` while the 14 engine runs. Expect exactly
   one error line, `[HotReload] plugin API version 13 does not match engine version 14; rebuild the plugin
   against this engine's header`, **no** second line for as long as it runs (a refusal is not retried until
   the file changes), and the plugin that was loaded before stays loaded and its scripts keep running.
   Then copy your 14 build back: expect `reload #3`. Remove the worktree.
4. **The stale plugin present at launch** (the case every game started beside an old `GameScripts` meets, and the
   one a packaged game has no panel to show). With the version 13 `GameScripts.dll` from step 3 in place beside
   `SupersonicEngine.exe`, quit the engine and start it again from the repository root. Expect exactly one
   error line in the console and in `supersonic.log`, `[HotReload] plugin API version 13 does not match engine
   version 14; rebuild the plugin against this engine's header`, and no scripts running (the Statistics panel's
   status says the same). Before the fix pass of this card the line was missing: only a file that changed while
   the engine ran was reported. Put your 14 build back afterwards.
5. A plugin with no minor export has no automated Windows case (the cloud's test uses a library built for
   the purpose): skip it here, `test_hotreload` covered it in S1.

### S4: The replays: determinism of the new wiring, on MSVC and across the CPUs

a. `tools\verify-replay.ps1 -Config Release` on `MainScene`. Expect all three steps, and the recorded
   checkpoints (read them from the file the script writes, or record by hand with `--hidden --frames 180
   --fixed-step --scene assets/scenes/MainScene.scene --record main.replay`) equal to
   `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0`. If MSVC records other numbers
   and the Intel laptop agrees with the AMD one, that is a cross-compiler difference to report (keep both
   files); if the laptops disagree, that is the finding.

b. **The mouse replay**, which is the part of S4 a plugin script reaches the recording through. From the
   repository root:

   1. Copy `assets/scenes/MainScene.scene` to `S4-look.scene` (the repository root, not committed) and add
      this as the LAST element of its `"Entities"` array (a comma after the previous `}`):
      ```
      {
        "Tag": "Looker",
        "Transform": { "Position": [0, 1, 0], "Rotation": [0, 0, 0], "Scale": [1, 1, 1] },
        "Script": { "Name": "MouseTurnScript", "Enabled": true, "Parameters": {} }
      }
      ```
      `MouseTurnScript` is in the sample plugin (`GameScripts`), which must be beside the executable: it turns
      the entity by the tick's mouse movement and needs no pointer lock, so it works in a hidden run.
   2. Save this as `S4-look-mouse.replay` (it is what the cloud's GCC run settled on):
      ```
      SUPERSONICREPLAY 2
      scene S4-look.scene
      step 3c888889
      ticks 180
      axis MoveX
      axis MoveY
      axis LookX
      axis LookY
      checkpoint 0 ed89d00ebf026181
      checkpoint 60 2d6a69e43b90774c
      checkpoint 120 9abed579d6ff0396
      checkpoint 180 7b3746c1c8137818
      t 0 axis 0=00000000,1=00000000,2=00000000,3=00000000 pointer bf800000,bf800000
      t 1 view 41200000,42ce0000,449d8000,4417c000,0
      t 2 view 43858000,42ce0000,443cc000,43c28000,0
      t 30 mouse 41200000,40a00000
      end 180
      ```
      (One movement of 10 pixels right and 5 down, on tick 30: `41200000` is 10.0f and `40a00000` 5.0f.)
   3. `SupersonicEngine.exe --hidden --frames 180 --fixed-step --scene S4-look.scene --replay S4-look-mouse.replay`.
      **Expect `Replay reproduced 180 of 180 recorded tick(s) across 4 checkpoint(s).`** on MSVC, on the AMD
      laptop and on the Intel one, the same file on all three. A difference on one machine is a finding:
      keep that machine's `got` hash and the tick.
   4. The two controls. Change the `t 30 mouse` line's `41200000` to `41300000` (11 pixels): expect
      `diverged at tick 60: expected 3272544508210870092, got 1818272511593732414`. Delete the line: expect
      `diverged at tick 60: expected 3272544508210870092, got 9319146353072875260`. If either reproduces, the
      recorded delta is not reaching the script, and that is the failure this check exists for. (To record
      one yourself instead: `--record` on the same scene writes the same file without the `mouse` line and
      with checkpoints `ed89d00ebf026181 8154423bb0c926fc fa109bd355a42c06 1be7eae214059748`; add the line,
      then replay and settle each checkpoint to the `got` it reports, one at a time.)

### S4c: A layer is told when its scene is replaced, in the editor (the one line `SupersonicApp` owns)

`LayerStack::SyncScene` is held by `test_layerstack` through every route that replaces a scene, and
`SupersonicApp` makes the single call that drives it (`m_layers.SyncScene(m_registry)`, once a frame before the
tick loop). No suite can construct the app, so that call has been exercised only by frames that replaced
nothing. In a scratch edit you do not commit, put a layer in `src/main.cpp` before `app.Run();`:

```cpp
struct SceneWatch : Supersonic::EngineLayer {
    const char* Name() const override { return "SceneWatch"; }
    void OnSceneChanged(entt::registry&) override { SUPERSONIC_LOG_INFO("SceneWatch") << "scene changed" << std::endl; }
};
app.PushLayer(std::make_unique<SceneWatch>());
```

(`core/Log.hpp` and `core/EngineLayer.hpp` are what it needs.) Run the editor from the repository root. Expect
the line **once** after each of: the editor's New scene, its Open of a scene file, an edit followed by undo and
then redo, and Play followed by Stop (Stop restores the pre-play snapshot through the loader); **none** for Play
on its own (it only takes the snapshot), for an edit, or for an Open of a file that does not load. Report the
count after each action, and revert the edit.

### S5: Mouse look, by eye (an eyes item: a person judges)

On one laptop that can run its display at 144 Hz (or the highest it offers) and at 60 Hz: in the editor,
select the entity holding the primary camera, give it the script `MouseLookScript` in the Inspector, press
Play, click in the viewport to capture the pointer, and slide the mouse a fixed physical distance (a ruler:
10 cm along the desk, at a steady speed). Do it at each refresh rate, and once more with the window made
slow (a large `--window`, or any load that takes the frame rate down to about 30). Expect the view to turn by
the **same angle** each time, within what a hand can do. For comparison, the same swipe at the commit before
S4 (`b018a46`, built in the worktree of S3) turned a fraction of that at 144 Hz and about twice as far at 30
fps, because it was handed the frame's movement and not the tick's. Report what you saw, per rate, in words and
in degrees if you measure them. An agent does not mark this verified.

### S6: Both games, against this engine

Per game, as E8 of the E0 handoff does (a scratch branch, nothing pushed, one build directory per engine):
Penumbra `test_pn_all`, Magic Portals `test_mp` (and the canary suites it names). Expect the same verdicts
and check counts as against the engine they pinned or the E0 one, with **no suite moved**: neither game
uses the plugin ABI, `TickInput`'s `mouseDelta` (Magic Portals declares `Input::TickInput` in 10 test files
and calls `Input::BeginTickInput()` from three, whose signature and behaviour for what they read are
unchanged), a text field, or `OnSceneChanged`. The first build is where a compile break would show: report
the compiler's words. If a suite moves, that is the most important thing in this document.

### S7: The record

Write the numbers the next cards start from into the Outcome: every S4 suite's last line per compiler and
machine; the `MainScene` and `S4-look` checkpoints per compiler; evidence of what the Windows loader did in
S3 (the log lines, verbatim); the `GameScripts` build's warning count per compiler; both games' verdict counts;
and the commands you ran, verbatim.

## Open questions the cloud answered with the card's defaults

All seven of the card's open questions were taken at their default and none is a decision this document
makes for the owner: the append-only minor mechanism (not a major per card); a stable-id token tagged with
the scene generation, assigned at handoff (not two token forms); no pre-physics hook; `ContactTracker`
before the layers is S1's; the major lands now; `setVelocity` and `addForce` stay immediate and
order-dependent (raise it with S2); calls keep the bare registry pointer for state. The consequence the
owner may want to look at: **an entity handed to a script is given an id**, which puts a registry that was
not in use in use (a suite's bare registry running a script: its hash then seeds by id).

## How to report

Append to Outcome below, on `local-verification-s4`: surprises first, then each step with its numbers, then
the commands you ran. Say "not run" with the reason for anything you did not do, and name which checks the
machine, rather than the code, prevented.

## Outcome

*(empty until the local agent runs)*

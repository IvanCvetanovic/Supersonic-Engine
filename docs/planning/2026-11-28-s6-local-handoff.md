# Local verification handoff: names, groups, lookup and signals for scripts (S6), 28 November 2026

**Read this first if you are the agent asked to verify S6 on the owner's PC and laptops.**
It says what S6 changed, what the cloud session has and has not checked, and what to run, in order,
with the result each step should give written down *before* the run. It is the fifth document of this
kind (the others: [2026-11-11-local-verification-handoff.md](2026-11-11-local-verification-handoff.md),
[2026-11-28-e0-local-handoff.md](2026-11-28-e0-local-handoff.md),
[2026-11-28-f8-local-handoff.md](2026-11-28-f8-local-handoff.md),
[2026-11-28-s4-local-handoff.md](2026-11-28-s4-local-handoff.md)). Their Rules (the E0 handoff's six)
and recipes apply here unchanged and are not repeated: a failing check is a finding and never a number to
re-pin; a moved value in a game is the most important thing you can find; run each executable once (Smart
App Control); absolute paths for screenshots; record each machine's OS, CPU, GPU, driver, compiler, CMake
and SDK versions (the RTX laptop's are still unrecorded); report on a branch, not `main`.

The work is [card S6](2026-11-27-plan/cards/S6.md) of the [detailed plan](2026-11-27-detailed-plan.md):
a way to find an entity by name or by group, put it in a group, and let one part of a game signal another,
from native code and from a script. It sits on branch `integrate/wave0a`, after X2 (stable entity ids) and
S4 (the script ABI 14.0). **The code to verify** is the tip of that branch at which this file exists. The
commits:

| Commit | What |
|---|---|
| `95c34cf` | the whole change: `GroupsComponent` (codec, hash, Inspector, undo), `EntityLookup`, `EventQueue` and its two calls in `SupersonicApp`'s tick, the script ABI **14.1** (`lookup` and `events` blocks, queued group changes, `ENTITY_DESTROYED`), the sample plugin's `EventEmitScript` and `EventListenScript`, `assets/scenes/SignalDemo.scene`, `test_lookup` and `test_events` (new), cases in `test_scriptabi`, `test_scripts`, `test_serialize`, `test_undo` and `test_determinism`, and the documents with the ledger entries |
| the closing commit | the commit hash in the ledger headings, the card's as-built note, the tracker row, this file |
| `0c351aa` | the fix pass: three independent reviews of `95c34cf`, each finding checked against the code before it was fixed or rejected: the destroyed events emitted in id order (a hash that followed script order past 4096 destroys), four test and wording gaps closed (below), the replay script that could pass without the plugin, and the documents' overclaims about what the `SignalDemo` replay holds. The commit after it records its hash in the ledger headings, the card and the tracker. **The code to verify is the tip of the branch at which this file exists, and it includes the fix pass** |

Nothing has been pushed, no tag exists, no game has moved its pin, and no pull request is open. Like the
other records in this directory this is a dated snapshot: append your results to the Outcome at the foot,
on a branch (`local-verification-s6`), and do not edit the sections above it.

## What S6 is, in the terms a game sees

[UPGRADING.md](../../UPGRADING.md) has four entries (headings: "Names, groups, lookup and signals for
scripts (S6), in one place", "The script ABI 14.1", "The event queue", "Groups and lookup by name"). In short:

- **Groups.** `GroupsComponent`: sorted, unique, non-empty names. A new optional scene key
  `"Groups": ["a", "b"]`, written after `Tag` and only when an entity has any; the reader normalises it
  (`"b", "a", "b"` loads as `a`, `b`); it travels with a prefab and an editor duplicate; it is in every undo
  step and in the state hash. The Inspector has a `GROUPS` row of chips under the tag.
- **Lookup.** `EntityLookup::FindByName`, `FindAllByName`, `FindInGroup`, `InGroup`, `AddToGroup`,
  `RemoveFromGroup`. A lookup scans (there is no index, on purpose) and answers in one canonical order, the stable
  id ascending. `TagComponent` is the name, unchanged, and is **not** in the state hash.
- **Events.** `EventQueue`: delivered one tick after they are emitted, to layers and scripts alike, sorted by a
  total key (source, target, kind, name, the value's bits) and not in emission order; `Emit` is legal only inside a
  tick and is refused and logged from `OnUpdate`; bounded at 4096 a tick; a scene replacement clears what is
  pending and the first tick after it is told once by `SCENE_LOADED`; what is pending is in the state hash. A script's
  queued destroy of an entity that has an id emits `ENTITY_DESTROYED`.
- **The ABI is 14.1.** Two blocks after `log` (`lookup`, 8 pointers; `events`, 5), a 40-byte `SupersonicEvent`, the
  context 128 bytes on a 64-bit build (112 before). A plugin built against 14.0 keeps loading.
- **The two calls in the tick.** `EventQueue::BeginTick` right after `stepRecording`, `EventQueue::EndTick` right
  after `ScriptEngine::ApplyPendingCommands`. **No suite can construct `SupersonicApp`, so this placement is
  the part of S6 that only a review and the replay in step S3 can reach.**

**Values that moved on purpose: none in any engine hash.** `MainScene` records `4b4f6070b2b09b25
d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` before and after S6 (X2's four), `test_determinism`'s
`kCanonical` 9336017844395371136, both recorded trails and the id-seeded 912080616527429447 are untouched, and a
world with no groups writes the scene text it wrote. What moved is two assertions that name the version:
`test_scripts`' minor (0 to 1) and `test_scriptabi`'s table of blocks (a row for 14.1). **One thing hashes
differently from before and is not a pin in any suite:** a scene whose scripts destroy an entity that has an id
now has an `ENTITY_DESTROYED` event pending at the checkpoint after the destroying tick. No engine scene does that
(`MainScene` does not), and neither game uses scripts.

## What the cloud checked, and how far that goes

GCC 13.3 on glibc 2.39, x64, Release, `SUPERSONIC_WERROR=ON`, Mesa lavapipe (Vulkan 1.4.318) under Xvfb
unless a line says otherwise.

- **Build:** every target, no warning (a second `ninja` finds no work), including `GameScripts` under
  `-Werror=conversion`.
- **Every ctest entry passes** (72: 71 suites and `test_reporttext`, which found a JDK), with
  `SUPERSONIC_REQUIRE_DEVICE=1` and `test_device` run (69 checks). Last line of each suite S6 touched, the numbers to
  compare a different compiler against: `test_lookup` 151 checks, `test_events` 216, `test_scriptabi` 425 (388 before),
  `test_scripts` 58, `test_serialize` 687 (682), `test_undo` 163 (155), `test_determinism` 194 (186), and unchanged
  `test_hotreload` 50, `test_layerstack` 69, `test_entityids` 277, `test_replay` 329.
- **`tools/check.sh docs`** (71 suites counted and documented).
- **`tools/verify-replay.sh` on `MainScene`:** 180 of 180, the corrupted checkpoint caught at tick 180, checkpoints
  unchanged from X2's.
- **`tools/verify-replay.sh --scene assets/scenes/SignalDemo.scene`, with the real sample plugin loaded:** records, replays
  180 of 180 across 4 checkpoints, and catches the corrupted checkpoint at tick 180. Checkpoints on GCC and
  lavapipe: `6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573`. The console shows the real plugin
  working (the log lines of step S3). Run the same way against a copy of the engine binary with NO plugin beside
  it, the script used to exit 0 (a replay of a world whose emitter and listeners never ran, `got
  5221751687452268793` for the corrupted checkpoint where the real one gives `10573119373322503539`); it now stops
  after the recording with `NOT CHECKED: ... names a script that is not registered` and exits 1.
- **Failing first.** `test_lookup`, `test_events` and the new `test_scriptabi` cases did not compile before the
  change (`core/EntityLookup.hpp`, `core/EventQueue.hpp`, `SupersonicScriptLookup`, `SupersonicEvent`, `ctx->lookup` did
  not exist).
- **Mutations, each reverted** (one at a time, each built and run; the number is the checks that failed):
  delivery sorted by source only, the first draft (`test_events` 4); `PendingCommands::Empty()` ignoring group ops
  (`test_lookup` 10) and `Clear()` ignoring them (1); the codec's reader not normalising (3); the writer not canonical
  (`test_serialize` 2); the hash without the pending events (`test_events` 11) and without groups (`test_lookup` 3); the
  pending-event fold order-dependent (1); `Emit` allowed outside a tick (17); group ops applied in queue order (2);
  lookup ordered by index instead of id (6); a scene replacement not clearing the queue (8); a script's destroy
  emitting nothing (6) and a destroy outside a tick emitting (1); the token stored as the source (5); the bound off by
  one (8); `findAllByName` answering the written count (1); a name cut through a multi-byte letter (1); no
  `SCENE_LOADED` (11); the id check on a queued group op removed (2, via a handle that the slot hands out again after 4096
  recycles). **In the real app, replaying the correct `SignalDemo` recording with the engine changed:** `BeginTick`
  removed diverges at tick 60 (`expected 6820204598084520521, got 14903838651522643768`); `BeginTick` moved above
  `stepRecording` diverges at tick 60 (`got 10458838121942152396`, which is also what the engine with the pending
  events left out of the hash says); the pending events left out of the hash diverges at tick 60 with the same `got`.
  `EndTick` moved above `ApplyPendingCommands` diverges at tick 120 (`expected 13830449372394104101, got
  17574790177767971348`: the destroy on tick 119 is applied outside the tick and emits nothing).
  **`EndTick` removed is NOT caught by anything the cloud has:** the replay still reproduces 180 of 180, because nothing in
  `SignalDemo` reads an event or emits from a per-frame path. It is a review item, as the card says. **What the replay
  does not hold, in any form:** the order two events are delivered in, and a delivery one tick late. The four
  checkpoints (ticks 0, 60, 120, 180) fall where a shift of one tick leaves every listener's tally the same, and the
  tallies (counts, and the last ping's value) do not depend on arrival order; `test_events` holds both, on the functions.
  The failure counts above are as measured at `95c34cf`; the fix pass added cases that four of those mutations (a
  destroy that emits nothing, a bound off by one, a replacement that does not clear, no `SCENE_LOADED`) also fail, and
  they were not re-counted.
- **The fix pass's own failing-first and mutations.** The destroyed-event order: a new case in `test_events` with 5000
  destroys queued forward and reversed failed 2 checks before the change (the reversed run kept ids 905 to 5000, and the
  two hashes differed) and passes after. `EventQueue::Clear` without `current.clear()` fails the new mid-tick case (1
  check, `test_events.cpp:553`). `AddToGroup` without the validity guard fails the new pool check in `test_lookup` (1
  check; the old case passed with the guard removed, since `InGroup` has its own).
- **No committed `.spv` changed** (`git status -- assets/shaders` is empty).
- **The header's pins on a 32-bit ABI**, which this file's first version put on your list, ran in the cloud:
  `gcc -m32 -ffreestanding -std=c11 -fsyntax-only -I src/core check.c` and `g++ -m32 -ffreestanding -std=c++20 -fsyntax-only
  -I src/core check.cpp`, where the file includes `ScriptPluginApi.h` and asserts `sizeof(void*) == 4`, both exit 0 (every
  14.1 pin holds at 4-byte pointers). The control: the same with the `SupersonicScriptLookup` size pin edited to 9 pointers
  fails with `static assertion failed`. An MSVC x86 run is optional, step S2.
- **Sanitizers.** `tools/check.sh asan` itself was NOT run for S6. The 16 suites S6 touches or builds on (`test_lookup`,
  `test_events`, `test_scriptabi`, `test_scripts`, `test_serialize`, `test_undo`, `test_determinism`, `test_hotreload`,
  `test_layerstack`, `test_entityids`, `test_replay`, `test_componentfields`, `test_hierarchy`, `test_input`,
  `test_uiinput`, `test_materials`) passed under ASan, UBSan and LSan in an ad-hoc tree at the tip of the first commit
  (RelWithDebInfo, `-D_GLIBCXX_ASSERTIONS`); the other suites were not built there, and the fix pass did not re-run it.
- **Not run in the cloud, and so your list:** anything under MSVC (including `tools/verify-replay.ps1`'s new `NOT CHECKED`
  check, which was written to match the bash script's and has never been run: there is no `pwsh` here; step S3 has its
  control); Clang; a second CPU; the editor driven by a person (the Inspector's chips); the validation-layer tree
  (S6 draws nothing and issues no Vulkan call); both games.

## The expectations, written down first

| What | Expected | Why |
|---|---|---|
| ctest on MSVC, Debug and Release | 72 entries pass; every S6 suite's last line as above | no platform-conditional code in S6's suites (`test_events` and `test_scriptabi` read files from the repository root; ctest sets that) |
| `test_determinism` on MSVC | unchanged pins: `kCanonical` 9336017844395371136, both trails, 912080616527429447 | S6 moves no hash that a pin holds |
| `MainScene` replay (`tools\verify-replay.ps1 -Config Release`) | 180 of 180; checkpoints `4b4f6070b2b09b25 d6a63d7ced40b341 a2a03d74d31e2069 146038be260a03e0` | X2's values; no event, no group |
| `SignalDemo` replay, with `GameScripts.dll` beside the executable | 180 of 180 on MSVC and on both CPUs; checkpoints `6cc46ebd12855acd 5ea63bf26c504a49 bfefa06d65932525 92bb440d1eb04573` | the scene has no physics body: its state is script counters and transforms, all exactly representable, so the numbers should not depend on the compiler. A difference from GCC with the two laptops agreeing is a cross-compiler finding; if the laptops disagree it is the finding |
| the console of that run | `Listener A: the scene was loaded` and the same for B once each; `ping #0` to `ping #4` once each per listener (the sixth ping is pending at the end and never delivered); `an entity was destroyed` once each | one tick after tick 29, 59, 89, 119, 149; and the destroy queued on tick 119 |
| `GameScripts` on MSVC | builds with no warning under `/W4 /we4244 /we4267` | the two new scripts have no narrowing in them |
| removing the `BeginTick` call, replaying the cloud's `SignalDemo` recording | diverges at **tick 60** | the listeners never hear the events |
| `verify-replay.ps1 -Scene assets/scenes/SignalDemo.scene` with `GameScripts.dll` moved away from beside the exe | stops after step 1 with `NOT CHECKED: ... names a script that is not registered`, non-zero | a world whose scripts never ran is not the one the scene exists to show |
| both games, own suites | the same verdicts and check counts as against the engine they pin or the E0 one | neither uses the plugin ABI, groups, lookup or events (searched; see the ledger) |

## The checklist

### S1: Build and every suite, MSVC (once)

```
cmake -B build -G "Visual Studio 17 2022" -A x64 -DSUPERSONIC_WERROR=ON
cmake --build build --config Debug
cmake --build build --config Release
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

Expect zero warnings and 72 passing entries (`test_device` and `test_gpupass` Skipped without a device or a
window is the machine and not a pass). Launch the two new executables, `test_lookup` and `test_events`, once each:
Smart App Control may refuse them, which is the machine ("Not Run" with the exit code). `test_events` reads
`assets/scenes/SignalDemo.scene` and `test_scriptabi` reads the header, so launch both from the repository
root, or let ctest do it. Compare each S6 suite's last line with the cloud's. A different count is a finding to
explain, not to tune. **`test_lookup` has one case that recycles an EnTT slot until the stale handle comes
round again** (about 4096 creates and destroys): if its premise check fails on MSVC (`the premise: after about 4096
recycles the slot hands out the stale handle again`), EnTT's version width differs there; report it and do not
loosen the case.

### S2: The sample plugin on MSVC

`cmake --build build --config Release --target GameScripts`. Expect it builds with no warning, with the two
new scripts (`EventEmitScript`, `EventListenScript`) in it. Then run the editor from the repository root,
load `assets/scenes/SignalDemo.scene` and press Play with `GameScripts.dll` beside the executable: expect
`[HotReload] loaded GameScripts.dll with 13 script(s)` and, in the Console, the lines of step S3.

Optional, and only if a 32-bit Windows target matters to the owner (the cloud ran the header's pins at 4-byte pointers
with GCC, see above): from an x86 Native Tools prompt, put `#include "ScriptPluginApi.h"` and
`static_assert(sizeof(void*) == 4, "x86");` in `check32.cpp` and run `cl /nologo /Zs /TP /std:c++20 /I src\core check32.cpp`.
Expect no output and exit 0; if it reports a failed `static_assert` on the header, that is the finding.

### S3: The `SignalDemo` replay, MSVC and across the CPUs (the one that reaches `SupersonicApp`'s two calls)

1. `pwsh tools/verify-replay.ps1 -Config Release -Scene assets/scenes/SignalDemo.scene` with `GameScripts.dll`
   beside `SupersonicEngine.exe`. Expect all three steps: it records, replays and reproduces 180 of 180, and the
   corrupted checkpoint is caught at tick 180, with no `NOT CHECKED` line (its absence is the plugin having been found). Read the checkpoints from the file it writes, or record by
   hand: `SupersonicEngine.exe --hidden --frames 180 --fixed-step --scene assets/scenes/SignalDemo.scene --record signal.replay`
   and compare with the table. In that run's console expect the Listener lines of the table above (the
   order of A and B within a tick is not specified and may differ from the cloud's).
2. **Across the CPUs, in the same round as X2's replay** (the card asks for them to travel together, because S6
   adds hash terms: groups and pending events). Record on the AMD laptop and replay on the Intel one, Release on
   both, `--hidden --frames 180 --fixed-step`: `signal.replay` on `assets/scenes/SignalDemo.scene` and, as card X2's "For the local agent" list does
   ([steps 2 and 3](2026-11-27-plan/cards/X2.md); there is no separate X2 handoff file), `main.replay` on
   `assets/scenes/MainScene.scene` and X2's click variant. The SignalDemo commands, with `GameScripts.dll` beside the exe:
   ```
   build\Release\SupersonicEngine.exe --hidden --frames 180 --fixed-step --scene assets/scenes/SignalDemo.scene --record signal.replay
   build\Release\SupersonicEngine.exe --hidden --frames 180 --fixed-step --scene assets/scenes/SignalDemo.scene --replay signal.replay
   ```
   Copy each file between the machines. Expect `Replay reproduced 180 of 180 recorded tick(s) across 4 checkpoint(s).` each way. The Intel
   laptop must reproduce the AMD laptop's whatever the checkpoints are; keep both files on a difference.
3. **The control, once, on one laptop** (a check that cannot fail proves nothing). In a scratch edit you do not commit,
   delete the line `EventQueue::BeginTick(m_registry);` from `src/core/SupersonicApp.cpp`, rebuild the engine, and
   replay the unedited recording from step 1. Expect `diverged at tick 60` (the cloud's numbers are `expected
   6820204598084520521, got 14903838651522643768`: `expected` is checkpoint 60 above in decimal, and yours is whatever
   your recording holds). Put the line back. If it reproduces, the replay cannot see the call it is meant to show. (A second scratch edit, if you
   want it: move `EventQueue::EndTick(m_registry);` above `ScriptEngine::ApplyPendingCommands(m_registry);`; the cloud's
   replay of the same recording diverges at tick 120.)
4. The other half of the card's review item, which no check here can do for you: read the tick in `SupersonicApp.cpp`
   (search `EventQueue::`) and confirm `BeginTick` is the line after `stepRecording`'s `break` and before
   physics, and `EndTick` the line after `ApplyPendingCommands` and before `InterpolationSystem::EndTick`. Removing
   `EndTick` is the one edit the replay does not notice (the cloud tried it: 180 of 180), so this read is the check.
5. **The plugin control for the script itself, once** (the one part of the fix pass the cloud could not run: it is
   PowerShell). Rename `GameScripts.dll` beside `SupersonicEngine.exe` to `GameScripts.dll.off`, run
   `pwsh tools/verify-replay.ps1 -Config Release -Scene assets/scenes/SignalDemo.scene`, and rename it back. Expect two
   `No script named 'Event...Script' is registered` lines, then `NOT CHECKED: assets/scenes/SignalDemo.scene names a script
   that is not registered ...`, and a non-zero exit, with no `2/3  Replaying it` line. If it reports a reproduction with the plugin
   absent, the new check does not work in PowerShell: say so, and fix `tools/verify-replay.ps1` to match
   `tools/verify-replay.sh`, which the cloud did run.

### S4: The Inspector's group chips, by eye (an eyes item: a person judges)

In the editor, from the repository root, on one laptop: select an entity. Under the tag (and the `ID` line) there is a
`GROUPS` row with a box reading "add group" and an `Add` button. Type `enemies` and press Enter: a chip
`enemies  x` appears. Add `bosses`: the chips read `bosses  x` then `enemies  x` (sorted, not in the order added). Click
one: it goes. Ctrl+Z puts it back; Ctrl+Y removes it again. Add `enemies` twice: still one chip. Select another entity: the box is
empty and that entity has its own chips. Ctrl+D (Duplicate) on a grouped entity: the copy has the same chips. Press Play
and Stop: the chips are what they were at Play. Save the scene (Ctrl+S), open the file in a text editor and
look at the entity: `"Groups": ["bosses", "enemies"],` is directly under `"Tag"`, and an entity with no chips has no
`Groups` line at all. Report what you saw, in words, per action. An agent does not mark this verified.

### S5: Both games, against this engine

Per game, as [E8 of the E0 handoff](2026-11-28-e0-local-handoff.md) does (a scratch branch, nothing pushed, one build
directory per engine): Penumbra `tools\build.bat`, then `build\tests\test_pn_all.exe` once; Magic Portals
`tools\parity\port_build.bat`, then `test_mp` once (and the canary suites E8 names). Expect the same verdicts and check counts as
against the engine they pinned or the E0 one, with **no suite moved**: neither game uses the plugin ABI, groups,
`EntityLookup` or `EventQueue` (searched), both read `TagComponent` themselves and nothing here changes it, and the
two calls in the tick do nothing for them. The first build is where a compile break would show: report the compiler's
words. If a suite moves, that is the most important thing in this document.

### S6: The record

Write the numbers the next cards start from into the Outcome: every S6 suite's last line per compiler and machine; the
`MainScene` and `SignalDemo` checkpoints per compiler; the console lines of step S3.1 verbatim; the `GameScripts`
build's warning count per compiler; the result of the control in S3.3; both games' verdict counts; and the commands
you ran, verbatim.

## Open questions the cloud answered with the card's defaults

None is a decision this document makes for the owner. Events are delivered **next tick, in a total key order** (not
the same tick: that would make outcomes depend on script run order); **per-source emission order is not preserved**
(a counter in `value[0]`); groups are **strings**; `ContactTracker` Enter and Exit are **not** mirrored into the queue (S1
decides; S6 provides the kinds and `Emit`); there is **no** rename API and no maintained name index; **`TagComponent` is not in
the hash** (a contributor is the opt-in). Say so if you think any should change.

## How to report

Fill in the Outcome below, on the branch `local-verification-s6`, as the E0 handoff says: passed, failed or not run,
with exact numbers, surprises first, then the commands you ran. Say "not run" with the reason for anything you did not
do, and name which checks the machine, rather than the code, prevented. Do not edit anything above the Outcome.

## Outcome

*(empty until the local agent runs)*

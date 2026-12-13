# S12 review pass: mutants

The S12 card's own mutation pass and statement sweep are in [../2026-12-12-s12-mutants/](../2026-12-12-s12-mutants/README.md) (97 defects, 491 statements). This folder is the same kind of check over what the REVIEW pass wrote after it (commits `058181a` to `f632e0a` over the card's tip `e3e0053`, and the cases and fixes this pass's own results asked for): the same-model pad identities, the mobile `canRumble`, the file hardening, the code-bound registry and `ApplyMapKeepingBinds`, the rumble retry, the panel's guards, `ConflictIndex`, and the widened default-processing sweep. A gate that cannot fail proves nothing, and a mutant that no gate catches is a finding: each survivor of the first run either got a case or an argument below.

109 defects were made, one at a time (`mutants.py` is the specification: the file, the exact text replaced, what replaces it, the suites held against it; `<ID>.patch` is what each one did to the tree). The first run (column "First pass") was against `f632e0a`, the last code commit before this pass's results; the second (column "Final") against `3d1c043`, which holds the cases written for the survivors, the code changes below and the sweep's two (`RF7`'s text was changed for the line `3d1c043` took out of `PadRumble::Advance`; the same run against `ced69e2`, before the sweep, gave the same 100 and 9). **Final: 100 caught, 9 survived, every survivor argued (eight equivalent, one a piece of the panel's drawing).** The first pass left 28 alive.

What the survivors of the first run were, and what became of them:

* **Real findings (a case, and in one place a fix).** `BD9` led to a defect in the review's own code: `Input::ApplyMapKeepingBinds` appended every registry entry it had copied before the apply, so a source that the authored map has, that the player had taken off and the game's code had bound again, was in the registry once after the apply (kept by `ApplyMap`) and once more from the copy, and once more at every further reset: the registry grew by it without bound. Fixed in `eeabf16` (`testAResetDoesNotDoubleASourceTheAuthoredMapAlreadyHas` failed first, three assertions on `CodeBoundMap`'s count; the table's `BD24` is the mutant that puts the defect back). `PI3` and `PI7` (an identity that depended on the other models plugged in, or on the joystick id), `BD8` (a stick that differs only in its curve taken for the code's), `BD19` (`CodeBoundMap` putting every source under every name), `PC1` (an authored name the player emptied dropped from what Save writes, so the next start gave them back their key), `PC8` and `PC9` (the warning that a stick cannot be put back to the default: its wording was held by nothing, so one for the wrong stick or for every stick would have passed), `IP5` and `IP7` (the text limit was not held at its edge and `Load`'s own refusal was not held apart from `Parse`'s), `PN11`, `PN13`, `PN14`, `PN15`, `PN16`, `PN21`, `PN22` (the panel's edits ending a listen and marking the copy, and a listen armed only for what is there) and `PN23` (the hover flag that keeps the pointer over the panel while a widget of it is held: a second mouse button pressed then bound the control; the case holds the button on the window's close button and checks itself with `ImGui::IsAnyItemActive`) each got a case in `ced69e2`.
* **A conditional with an unreachable branch, removed.** `PN2`: the panel re-armed a listen after a click on it with a filter rebuilt from `m_listenAxis`; an axis's listen never hears a mouse button, so the re-arm only runs for an action's and the other branch could not be taken. The panel keeps the `ListenFilter` it armed and arms that again; `PN2`'s text in the table is the mutant of the new line (the first pass's column is of the old one, which is gone).
* **The widened sweep of the default stick arithmetic.** `8032391` added fifteen values that no stick makes (NaN, infinity, an overshoot, the smallest numbers and the largest) to the bit-for-bit guard and could not fail first, since the code already agrees with the old arithmetic on them. `IN31` (an overshoot dropped to zero instead of held at full) and `IN32` (NaN read as full deflection) are two rewrites that the old sweep, which stopped at 1.0, would have passed; both fail `test_input` now (`tests/test_input.cpp:1430`).

## The survivors of the final run

| Id | Why it is not a defect |
|---|---|
| BD13 | The early `g_replayingTick` refusal at the top of `ApplyMapKeepingBinds`: `ApplyMap` refuses in the same way before anything has changed, so without the early return the function copies the registry and the sticks, is refused by `ApplyMap` and returns false. The early return saves the copy. |
| IN33 | `value <= 0.0f ? -scaled : scaled` for a stick at -0.0 or +0.0: a value of zero has magnitude 0, which is inside every dead zone (they are 0 or more), so the function has returned 0.0f three lines earlier. The sign of zero is held by the sweep for the value that does reach the line. |
| IN34 | `!(magnitude > deadzone)` for `magnitude <= deadzone`: they differ for NaN only, which the first returns as 0 and the second as NaN. Every binding reads the same: `GetAxis` takes an analog value only if its magnitude is greater than the one it has (false for NaN), an action's threshold compares false for NaN and for 0 (a threshold is never 0: it reads as 0.5), and a listen's `fabs(value) >= threshold` is false for both. Only `Input::PadAxisValue`, which the panel's monitor shows, would print NaN or 0. |
| IN35 | Clamping a trigger to 0..1: `GetAxis` clamps its result to -1..1 and a threshold is at most 1, so a trigger that overshoots reads the same through every binding. Only `Input::PadAxisValue` differs (1.25 for 1.0). |
| IP10 | Clamping a double to the float range before the narrowing cast. Without it the conversion of a number beyond the float range is undefined behaviour in C++, which on x86-64 is an infinity that the range check then refuses, the same answer; the clamp is there so that the answer does not depend on the machine. It cannot be observed without a sanitiser (`tools/check.sh asan` is the orchestrator's). |
| AT4 | `Conflicts`' early return for a source that listens to nothing: the two loops after it find no shared input for an empty list and return the same empty answer. |
| CI1 | `ConflictIndex`'s test for a binding that listens to one input twice: `Of` sorts and merges the orders it finds, so a doubled entry in a bucket answers the same. It keeps the index smaller. |
| CI3 | The `std::unique` over the orders in `ConflictIndex::Of`: the loop after it skips a name already in the answer, so a repeated order produces the same names. It saves the loop's work. |
| PN26 | `conflicts.Of(source, binding.name)` with an empty name, in the loop that DRAWS a list: the "Also used by" line would then name the binding itself under every source. It is in the panel's drawing (not the model's functions, which the cases reach), where the check is a picture: `inputmap_panel_host` draws the panel, and step 8 (a) of the handoff has a person look at it (the default map shares no input, so no source may carry the line, and (e) makes one appear). |

## The statement sweep

`sweep.py` deletes, one at a time, every statement that `git diff e3e0053..HEAD` shows this pass added to ten files (`PadSlots.cpp`, `PadRumble.cpp`, `InputMap.cpp`, `InputNames.cpp`, `Input.cpp`, `InputRecording.cpp`, `ScriptEngine.cpp`, `PlayMode.cpp`, `InputMapPanel.cpp` and `Json.hpp`), rebuilds the suites that read the file and runs them; the statement is replaced by an empty comment. The panel's drawing (from `// One stick as a picture` to the end of `InputMapPanel.cpp`: ImGui calls whose effect is a picture) is not swept, it is held by one headless frame, `inputmap_panel_host`'s screenshot and the handoff's step 8. A line the heuristic mistook for a statement (a declaration, an `else if` chain, a constructor's initialiser) does not compile without it, and is recorded as `no-build` and is not a finding. `sweep-results.tsv` has every row.

**121 candidates at `ced69e2`: 98 caught, 14 not mutants (the file did not compile without the line), 9 survived.** Each of the nine was read:

| Statement | What became of it |
|---|---|
| `PadRumble.cpp:80` `entry.before = RumbleCommand{};` | **Dead, removed** (`3d1c043`). `before` is written whenever a command is reported, and only a reported command can be refused (`Refused` reads it), so clearing it when a slot's pad goes was never seen. |
| `InputMapPanel.cpp:101` `CancelListen();` in `Listen`'s branch for a binding or source that is not there | **A case was missing, written** (`3d1c043`). `testEveryEditOfTheListsEndsAListenAndMarksTheCopyChanged` now arms a listen before each request for what is not there; the statement's deletion is **caught on the re-run** (`rv-mutants/sweep-rerun.jsonl`, `test_inputmap`). |
| `PadSlots.cpp:40` `break;` | Equivalent: the enclosing `for (bool taken ...)` rescans after it, so the same slot is found. |
| `InputMap.cpp:617` and `InputMap.cpp:655` | Equivalent: `AT4` and `CI3` above (the same statements, found by a second way). |
| `InputMap.cpp:891` `if (binding == list.end()) continue;` | In `playersControls`' `strip`: a guard of an invariant. `CodeBoundMap` lists a name only from the live name tables, and `ApplyMap` drops every registry entry the new tables do not hold (`Input.cpp`, the `std::erase_if` over `g_codeBound`), so a name in `added` is always in the live list and the guard is never false. Kept because without it a broken invariant would be a dereference of `end()`. |
| `Input.cpp:765` `if (g_replayingTick) return false;` | Equivalent: `BD13` above. |
| `InputMapPanel.cpp:109` `m_listenFilter = filter;` | Equivalent in every reachable state: only an action listen re-arms from a click on the panel, and its filter is the default-constructed `ListenFilter`, which is what the member holds anyway. The member is there for the day an axis listen re-arms too, and `PN2` (the re-arm itself) is held. |
| `Json.hpp:213` `explicit Parser(std::string&&, bool = false) = delete;` | A compile-time guard (a `Parser` over a temporary string would dangle): no program that builds can show it. |

After `3d1c043`: 99 caught, 14 not mutants, 7 survivors argued above and 1 statement removed from the code, 121 in all.

## Replaying one

```bash
git worktree add --detach /tmp/w1-mut-s12r 3d1c043
cmake -S /tmp/w1-mut-s12r -B /tmp/w1-mut-s12r/build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DSUPERSONIC_WERROR=OFF
ninja -C /tmp/w1-mut-s12r/build test_pads test_input test_inputmap test_scripts test_replay test_gameruntime test_scriptabi test_json
# test_inputmap ends Skipped (exit 77) where no locale with a decimal comma is installed, and the runner reads any non-zero exit as a catch:
mkdir -p /tmp/s12-locale && localedef -i de_DE -f UTF-8 /tmp/s12-locale/de_DE.UTF-8
LOCPATH=/tmp/s12-locale python3 docs/planning/2026-12-13-s12-mutants/mutants.py --tree /tmp/w1-mut-s12r --build /tmp/w1-mut-s12r/build \
    --out /tmp/s12r-patches --log /tmp/s12r-mutants.jsonl --jobs 3 --only PI3,BD9     # none of --only runs all
git worktree remove --force /tmp/w1-mut-s12r
```

The trees are Debug (-O0) with `SUPERSONIC_WERROR=OFF`, as the card's folder explains, and every suite runs from the tree's root. Before the first mutant each suite was run unmodified: all eight exit 0 (`test_inputmap` under the comma locale; without it, 77). `mutants.py` rebuilds and runs the suites named for the file, in the order that fails soonest. To apply one by hand, `git apply <ID>.patch` at the root of a worktree of `ced69e2`.

## The mutants

Ids: PI `PadIdentities`, RF the rumble retry (`PadRumble::Refused` and the pump's call), BD the Bind* dedupe and the code-bound registry (`Input.cpp`), IN the stick processing, IP the file hardening (`IsPlainName`, the text limit, the float narrowing), JS `Json::ParseStrict`, PC `playersControls` and Reset, AT, CI the conflicts (`Atoms`, `ConflictIndex`), PN the panel's model. The column "First pass" is the run against `f632e0a`, "Final" the one against `ced69e2`.

| Id | Defect | First pass | Final | Held by (final) |
|---|---|---|---|---|
| PI1 | a different model under the same device id inherits the identity of the one that was there | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:445) |
| PI2 | a device that is still here is given an ordinal again, as if it were a newcomer | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:393) |
| PI3 | a newcomer's ordinal is counted against every model, not its own | SURVIVED | CAUGHT | test_pads (tests/test_pads.cpp:460) |
| PI4 | two pads of one model have one identity | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:390) |
| PI5 | an empty device id has the identity of a pad | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:395) |
| PI6 | a device that went away is still present, so its ordinal is never freed | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:394) |
| PI7 | a newcomer starts at its device id and not at the lowest free ordinal | SURVIVED | CAUGHT | test_pads (tests/test_pads.cpp:460) |
| PI8 | the model's name is hashed without the multiply: two names with the same bytes in another order meet | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:431) |
| RF1 | a device that never takes a command is asked at every pump for ever | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:824) |
| RF2 | one attempt too many before it is let go | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:824) |
| RF3 | the command that was refused is not remembered: a retry cannot tell itself from a new command | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:824) |
| RF4 | a refusal is not counted | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:824) |
| RF5 | a different command inherits the attempts the last one used up | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:836) |
| RF6 | the device's state before a command is not kept: a refusal puts back the wrong one | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:847) |
| RF7 | a pad that goes and comes back keeps the attempts the old one used up | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:880) |
| RF8 | the same command asked again resets its own count, so it is never given up | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:824) |
| RF9 | the pump does not tell PadRumble when the device refused | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:1045) |
| RF10 | the pump reports a refusal for a command the device took | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:1029) |
| BD1 | a Bind call made twice adds the source twice (an axis then reads twice what it should) | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1669) |
| BD2 | the engine's own default bindings are remembered as the game code's | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1550) |
| BD3 | what the code binds is not remembered as the code's | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2063) |
| BD4 | ApplyMap keeps the registry entries the new map dropped and drops the ones it kept | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2072) |
| BD5 | ApplyMap never drops a source from the registry: one the player removed is still the code's | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2072) |
| BD6 | applying a map that hands the code's stick back makes it the player's | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2001) |
| BD7 | applying a map with another stick leaves the stick marked as the code's | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2016) |
| BD8 | a stick whose curve differs is the same stick | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2040) |
| BD9 | ApplyMapKeepingBinds adds a code-bound source the map already has a second time | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1888) |
| BD24 | ApplyMapKeepingBinds lists a source the registry already has again, at every reset | NEW | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1889) |
| BD10 | ApplyMapKeepingBinds binds the code's sources again and forgets they are the code's | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1848) |
| BD11 | ApplyMapKeepingBinds puts back the sticks the code did not set | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1586) |
| BD12 | a stick put back after a keep is no longer marked as the code's | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2010) |
| BD13 | the early replay refusal of ApplyMapKeepingBinds (equivalent: ApplyMap refuses the same way and nothing has changed by then) | SURVIVED | SURVIVED |  |
| BD14 | after the defaults are loaded no later Bind call is remembered | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2063) |
| BD15 | ClearBindings leaves the code's registry standing over an empty table | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2063) |
| BD16 | ClearBindings leaves the sticks marked as the code's | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2048) |
| BD17 | SetStickProcessing is not remembered as the code's | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1991) |
| BD18 | ApplyMap looks for an axis's source among the actions | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2072) |
| BD19 | CodeBoundMap puts every source of the list under every name | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1631) |
| BD20 | CodeBoundMap lists the names that have nothing the code added | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2094) |
| BD21 | BindActionKey takes a name with a line break | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:490) |
| BD22 | BindAxisKeys takes a name with a line break | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:490) |
| BD23 | ApplyMap adopts a name with a line break | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:496) |
| IN31 | a stick reading past full deflection (an overshoot a driver reports) is dropped to zero and not held at full | NEW | CAUGHT | test_input (tests/test_input.cpp:1430) |
| IN32 | an axial stick reading NaN is full deflection and not what it always was (nothing) | NEW | CAUGHT | test_input (tests/test_input.cpp:1430) |
| IN33 | a stick at -0.0 reads a negative zero (equivalent: a value of zero is inside every dead zone and has returned before this line) | SURVIVED | SURVIVED |  |
| IN34 | an axial stick reading NaN is 0 here and NaN as it always was (equivalent: GetAxis and an action threshold treat NaN as nothing, so every binding reads the same) | SURVIVED | SURVIVED |  |
| IN35 | a trigger that reads past its range is clamped (equivalent for every binding: GetAxis clamps its result and a threshold is at most 1; only Input::PadAxisValue differs) | SURVIVED | SURVIVED |  |
| IP1 | a tab in a name is refused | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:599) |
| IP2 | DEL (0x7f) is a plain character in a name | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:471) |
| IP3 | a carriage return is a plain character in a name | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:471) |
| IP4 | a file with a line break in a name is read | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:471) |
| IP5 | a text of exactly the limit is refused | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:525) |
| IP6 | Parse takes a text of any size | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:510) |
| IP7 | Load reads a file of any size before Parse refuses it | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:518) |
| IP8 | a member said twice in one object is read, the last one winning | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:448) |
| IP9 | a dead zone of 0.95 (as a double, above the float) is refused, and so is the file Save wrote for it | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:401) |
| IP10 | a number past the float range is converted without the clamp (undefined, so on x86 an infinity that is then refused: equivalent) | SURVIVED | SURVIVED |  |
| JS1 | Json::Parse refuses a repeated key too | CAUGHT | CAUGHT | test_json (tests/test_json.cpp:118) |
| JS2 | ParseStrict accepts a repeated key | CAUGHT | CAUGHT | test_json (tests/test_json.cpp:353) |
| JS3 | ParseStrict is Parse | CAUGHT | CAUGHT | test_json (tests/test_json.cpp:353) |
| JS4 | the refusal does not name the key | CAUGHT | CAUGHT | test_json (tests/test_json.cpp:354) |
| PC1 | a name the authored map has, that the player emptied, is dropped from what is saved | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1915) |
| PC2 | a name only the code has stays in what is saved, empty | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1708) |
| PC3 | the sources the code added are saved as the player's | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1708) |
| PC4 | a stick the code set is saved as the player's | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1994) |
| PC5 | the stick the code did NOT set is treated as the code's | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1550) |
| PC6 | Save writes the live map, the code's sources and all | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1708) |
| PC7 | Reset loses what the code bound | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1843) |
| PC8 | a stick that differs only in its curve is seen as the default | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1967) |
| PC9 | the warning that a stick cannot be put back to default is given for every stick (log text only) | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1961) |
| AT1 | input number 0 (a key or pad button numbered 0) listens to nothing | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1249) |
| AT2 | a source for any pad does not conflict with one for pad 2 | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1257) |
| AT3 | a key and a pad button with the same number conflict | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1249) |
| AT4 | Conflicts answers a source with no input without the early return (equivalent: the loops find nothing) | SURVIVED | SURVIVED |  |
| CI1 | the index keeps a binding's repeated input more than once (equivalent: Of() merges by order; only memory) | SURVIVED | SURVIVED |  |
| CI2 | the index answers in bucket order and not in the map's order | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1346) |
| CI3 | the index does not merge repeated orders (equivalent: the name check below does) | SURVIVED | SURVIVED |  |
| CI4 | the index ignores the pad: pad 1 and pad 2 on one button conflict | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1346) |
| CI5 | an action and an axis of one name are listed twice | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1346) |
| CI6 | the binding that asks is told it conflicts with itself | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1346) |
| CI7 | the index lists the axes before the actions | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1346) |
| CI8 | the index's key forgets the kind of input: a key and a mouse button of one number meet | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1346) |
| CI9 | every binding has the order of the first | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1346) |
| PN1 | a mouse click on the panel's own buttons is bound as the control that was wanted | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2479) |
| PN2 | a click on the panel leaves the panel showing a listen that Input is no longer running | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2480) |
| PN3 | a listen binds to whatever is now at its binding's index | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2542) |
| PN4 | a listen binds to whatever is now at its source's index | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2553) |
| PN5 | opening a file throws away the unsaved edits of the one that is open | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2357) |
| PN6 | opening the same file again does not show the window | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2697) |
| PN7 | another file is shown in place of the unsaved one, and the same one is refused | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2357) |
| PN8 | the listen does not remember which binding it was armed for | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2393) |
| PN9 | the listen does not remember which source it was armed for | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2393) |
| PN10 | a listen on a binding that is not there is armed (and reads past the list) | CAUGHT | CAUGHT | test_inputmap |
| PN11 | a listen on the source one past the last is armed | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2658) |
| PN12 | removing a binding leaves a listen armed over the list that moved | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2523) |
| PN13 | removing a source leaves a listen armed over the list that moved | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2632) |
| PN14 | adding a binding leaves a listen armed | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2642) |
| PN15 | removing a binding does not mark the copy as changed | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2637) |
| PN16 | removing a source does not mark the copy as changed | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2632) |
| PN17 | adding a binding does not mark the copy as changed | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2597) |
| PN18 | a new binding can have a line break in its name | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2594) |
| PN19 | a binding is added under a name the list has | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2590) |
| PN20 | a file reloaded from disk leaves a listen armed over the replaced map | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2572) |
| PN21 | a listen on source -2 is armed | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2662) |
| PN22 | RemoveBinding of the index one past the last erases the end | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2647) |
| PN23 | a click on a button of the panel is not seen as over the panel while the button is held | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2958) |
| PN24 | the panel never knows the pointer is over it | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2921) |
| PN25 | the frame does not hand the pointer to the pump | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:2922) |
| PN26 | a source is shown as also used by the binding it is in | SURVIVED | SURVIVED |  |


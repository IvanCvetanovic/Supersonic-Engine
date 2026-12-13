# S12 mutants

Each `.patch` here is one deliberate defect in `src/`, made against the code of card S12 (`git apply` them at the root of a scratch worktree of the tip the card's "As built (running)" names, `6c2344f`), so that the owner can replay what the card says caught it, or did not. A gate that cannot fail proves nothing, and a mutant that no gate catches is a finding. 97 were made, one at a time (`mutants.py` is the specification: the file, the text replaced, what replaces it, the suites it is held against). A second kind of check follows the table: every statement the card added to nine files was deleted in turn (`sweep.py`, and the section "The statement-deletion sweep" below).

Replay one in a scratch worktree, never in the working tree (a mutant applied there stays there):

```bash
git worktree add --detach /tmp/w1-mut-s12 6c2344f
cmake -S /tmp/w1-mut-s12 -B /tmp/w1-mut-s12/build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DSUPERSONIC_WERROR=OFF
ninja -C /tmp/w1-mut-s12/build test_pads test_input test_inputmap test_scripts test_replay test_gameruntime test_scriptabi
cd /tmp/w1-mut-s12 && git apply /path/to/docs/planning/2026-12-12-s12-mutants/MP9.patch      # one defect, by hand
python3 /path/to/docs/planning/2026-12-12-s12-mutants/mutants.py --tree /tmp/w1-mut-s12 --build /tmp/w1-mut-s12/build \
    --out /tmp/s12-patches --log /tmp/s12-mutants.jsonl --only MP9,IN7           # by script; none of --only runs all
git worktree remove --force /tmp/w1-mut-s12
```

The mutation trees are **Debug (-O0) with `SUPERSONIC_WERROR=OFF`**, because a mutant that leaves a variable unused is then a mutant and not a compile error, and because an -O0 rebuild of one translation unit and a relink of seven suites is seconds and not minutes. Every suite runs from the tree's root (the suites read `assets/input/default.inputmap` relative to the working directory: run from `build/`, `test_inputmap` fails 21 checks with no mutant at all). Before any mutant, each tree's own baseline was run: all seven suites exit 0. `mutants.py` recompiles and runs the suites named for the file (`SUITES` in the script), in the order that fails soonest, and writes the patch of what it did.

What is in this folder:

| File | What it is |
|---|---|
| `mutants.py` | the 97 mutants: id, file, exact text, replacement, what it breaks; and the runner |
| `sweep.py` | the statement-deletion sweep: the candidate rule, the suites per file, the resumable log; `--ids` re-runs a list |
| `<ID>.patch` | one per mutant, against the tip above (`EP3.patch` is the one made against `a2db1e8`: the member it breaks is gone, see below) |
| `results-first-pass.tsv` | the first run of all 97 (against `a2db1e8`, the stage D addendum): the verdict and the first check that failed |
| `results-final.tsv` | the run of all 97 again at the tip, after every case below was added |
| `sweep-first-pass.tsv` | every candidate statement of the first sweep (491, against `2b091e5`): its verdict and the suite that caught it |
| `sweep-rerun.tsv` | the survivors of that sweep run again against the cases written for them (100 at `d139453`, then the 5 that still survived and had a case written, at `6c2344f`) |

Ids: PS `PadSlots`, PR `PadRumble`, IN `Input` (stick and trigger processing, bindings, listening, `ApplyMap`, rumble, `PadAxisValue`), MP `InputMap` (parse, `Overlay`, `DiffAgainst`, `Conflicts`), NM `InputNames`, RC `InputRecording` (the replay file), SC the script ABI's calls, PL `PlayMode`, PM the panel's pad monitor (the pure half), EP the panel's model.

## The mutants

Final: 95 CAUGHT, 1 NO MATCH, 1 SURVIVED. PR9 is caught by a timeout (a vibrate delivered again and again makes the suite's drain loop, `while (Input::TakeVibrate(...)) {}`, spin: a hang is a catch). IN21 is the one equivalent mutant (below) and EP3 mutates a member that no longer exists (its patch is the one that does not apply). The first-pass column is the run against `a2db1e8`; the final one is the run against `6c2344f` with every case of this pass in the suites.

| Id | Defect | First pass (at `a2db1e8`) | Final (at the tip) | Held by (final) |
|---|---|---|---|---|
| PS1 | a returning pad takes its remembered slot even when another pad holds it | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:240) |
| PS2 | the memory ring never advances: the same entry is overwritten, so only the last pad is remembered | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:228) |
| PS3 | the passes swap: list order, not a remembered slot, decides who gets which slot | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:228) |
| PS4 | a pad is freed while it is still there | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:185) |
| PS5 | the connected mask is mirrored | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:166) |
| PS6 | SlotOf(-1) finds the first empty slot | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:261) |
| PS7 | remember() does not stop at the entry it found: the ring fills with copies of one pad | SURVIVED | CAUGHT | test_pads (tests/test_pads.cpp:314) |
| PR1 | the high motor is not held to 1 | SURVIVED | CAUGHT | test_pads (tests/test_pads.cpp:507) |
| PR2 | a request is not capped at ten seconds | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:499) |
| PR3 | the countdown runs while the window is unfocused | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:571) |
| PR4 | what was sent to a slot is kept when its pad goes: the next pad there starts from the old command | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:599) |
| PR5 | a request ends one Advance late | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:405) |
| PR6 | a clock that steps back gives the countdowns time | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:612) |
| PR7 | every slot is reported changed on every Advance | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:390) |
| PR8 | a vibrate is not capped at ten seconds | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:637) |
| PR9 | a vibrate is delivered again and again | CAUGHT | CAUGHT | test_pads (timeout) |
| PR10 | a vibrate of zero strength does not take the earlier one away | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:642) |
| PR11 | a request of zero seconds is a request | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:465) |
| PR12 | the first Advance after a request also spends the time since the last one | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:418) |
| IN1 | a trigger is read raw (-1 at rest) and not 0 to 1 | CAUGHT | CAUGHT | test_input (tests/test_input.cpp:1316) |
| IN2 | the axial clamp is applied at the default saturation too | SURVIVED | CAUGHT | test_input (tests/test_input.cpp:1860) |
| IN3 | a radial stick exactly at its dead zone (or at rest with a zero dead zone) divides by zero | SURVIVED | CAUGHT | test_input (tests/test_input.cpp:1848) |
| IN4 | the radial stick returns the other component | CAUGHT | CAUGHT | test_input (tests/test_input.cpp:1699) |
| IN5 | a saturation equal to the dead zone is accepted (divides by zero) | SURVIVED | CAUGHT | test_input (tests/test_input.cpp:1824) |
| IN6 | a dead zone of 1 is accepted | SURVIVED | CAUGHT | test_input (tests/test_input.cpp:1812) |
| IN7 | the exponent 2 shortcut goes through the engine pow | SURVIVED | CAUGHT | test_input (tests/test_input.cpp:1896) |
| IN8 | an axis action needs to pass its threshold, not reach it | CAUGHT | CAUGHT | test_input (tests/test_input.cpp:1581) |
| IN9 | a pad that is gone is still read | CAUGHT | CAUGHT | test_input (tests/test_input.cpp:139) |
| IN10 | the last pad wins an axis and not the one pushed hardest | CAUGHT | CAUGHT | test_input (tests/test_input.cpp:1557) |
| IN11 | a key and a stick add up | CAUGHT | CAUGHT | test_input (tests/test_input.cpp:1421) |
| IN12 | a replayed tick reads the machine's own pads | CAUGHT | CAUGHT | test_input (tests/test_input.cpp:1367) |
| IN13 | a slot that does not exist hears the pad buttons of every pad | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:921) |
| IN14 | an Escape that was held when the listen started cancels it | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1019) |
| IN15 | listening on any pad binds the slot it heard and not any pad | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:896) |
| IN16 | a heard pad axis loses its direction | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:961) |
| IN17 | ApplyMap swaps the tables under a replay | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:658) |
| IN18 | the right stick takes the left stick's settings | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:568) |
| IN19 | a removed action keeps its release latch for the tick | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1224) |
| IN20 | a threshold of zero or NaN is adopted from a map | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:615) |
| IN21 | an action's axis threshold of zero is bindable | SURVIVED | SURVIVED |  |
| IN22 | a rumble asked in a replayed tick is played | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:701) |
| IN23 | a vibrate asked in a replayed tick is played | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:703) |
| IN24 | a pad with no motor takes a rumble request | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:649) |
| IN25 | rumble goes on while the window has lost focus | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:742) |
| IN26 | a vibrate asked while the window was away is kept and played when it comes back | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:825) |
| IN27 | a vibrate is played while the window is unfocused | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:822) |
| IN28 | BindActionPadAxis accepts a zero threshold | CAUGHT | CAUGHT | test_input (tests/test_input.cpp:1614) |
| MP1 | an override of a named binding is not applied | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1126) |
| MP2 | DiffAgainst leaves out a changed binding and keeps only new ones | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1122) |
| MP3 | DiffAgainst does not see a changed stick exponent | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1173) |
| MP4 | Overlay does not apply a changed stick exponent | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1175) |
| MP5 | a source for any pad and a source for one pad are not a conflict | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1088) |
| MP6 | a pad axis conflicts with the pad button of the same index | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1081) |
| MP7 | the binding being changed conflicts with itself | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1075) |
| MP8 | a threshold outside -1 to 1 is read | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:328) |
| MP9 | a pad slot 4 is read | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:328) |
| MP10 | a key pair that names no key is read | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:328) |
| MP11 | an action's axis source accepts an axis's Scale key | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:328) |
| MP12 | a key code with a fraction is read | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:328) |
| MP13 | the text of a pad button leaves its slot out | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1356) |
| MP14 | the text names a pad by its slot number and not the player's number | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1356) |
| MP15 | a heard key goes to the other side of the pair | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1389) |
| MP15b | a heard pad button goes to the other side of the pair | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1408) |
| MP16 | a source index one past the end is taken | SURVIVED | CAUGHT | test_inputmap |
| NM1 | a key spelled with a sign or a space is read as a number | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:153) |
| NM2 | a number below the first key is a key | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:142) |
| NM3 | two pad buttons share a name | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:177) |
| NM4 | two mouse buttons share a name | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:171) |
| RC1 | the pad mask is written on every tick a pad is there and not when it changes | CAUGHT | CAUGHT | test_replay (tests/test_replay.cpp:2524) |
| RC2 | a recording with a pad is written as a version 2 file | CAUGHT | CAUGHT | test_replay (tests/test_replay.cpp:2522) |
| RC3 | a pad mask with the bit of a fifth slot is read | CAUGHT | CAUGHT | test_replay (tests/test_replay.cpp:2568) |
| RC4 | a version 2 file may carry a pads segment | CAUGHT | CAUGHT | test_replay (tests/test_replay.cpp:2583) |
| RC5 | a pad mask is always written with eight digits | CAUGHT | CAUGHT | test_replay (tests/test_replay.cpp:2524) |
| RC6 | the writer forgets the mask it wrote | CAUGHT | CAUGHT | test_replay (tests/test_replay.cpp:2524) |
| SC1 | padConnected answers for any pad | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:883) |
| SC2 | rumble swaps the two motors | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:889) |
| SC3 | vibrate swaps its two arguments | SURVIVED | CAUGHT | test_scripts (tests/test_scripts.cpp:1758) |
| PL1 | pausing play in the editor leaves the pad shaking | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:852) |
| PL2 | stopping play in the editor leaves the pad shaking | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:852) |
| IN29 | PadAxisValue reads the stale axes of a pad that is gone | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:966) |
| IN30 | PadAxisValue reads one axis past the last | CAUGHT | CAUGHT | test_pads (tests/test_pads.cpp:952) |
| PM1 | the monitor draws the raw stick with its axes swapped | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1738) |
| PM2 | the monitor shows the right stick under the left one's name | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1738) |
| PM3 | a stick pushed along one axis only reads as inside its dead zone | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1759) |
| PM4 | the ring is drawn in the wrong shape | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1744) |
| PM5 | the held buttons run together without a separator | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1785) |
| PM6 | an empty slot is described as having no button held | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1782) |
| PM7 | the ring is always the default size | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1772) |
| EP1 | a change to another file reloads this one | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1493) |
| EP2 | a file changed on disk replaces the player's unsaved edits | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1502) |
| EP3 | Save does not move the on-disk copy | SURVIVED | NO MATCH | 0 matches |
| EP4 | an adopted source does not mark the map changed | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1639) |
| EP5 | a listen that Escape ended is still shown as listening | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1691) |
| EP6 | the opened file is not watched | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1550) |
| EP7 | an axis listens to the mouse buttons | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1682) |
| EP8 | closing the panel leaves the listen armed | CAUGHT | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1526) |
| EP9 | a reload leaves a listen armed over the replaced map | SURVIVED | CAUGHT | test_inputmap (tests/test_inputmap.cpp:1574) |

## What the first pass found

The first run (against `a2db1e8`, the tip before any of this pass's tests) caught 77 of 97; the 20 it missed were:

| Id | What nothing noticed | Answer |
|---|---|---|
| PS7 | `remember()` does not stop at the entry it found, so the ring fills with copies of one pad | `testAPadThatComesAndGoesDoesNotCrowdTheOthersOutOfTheMemory` |
| PR1 | the high motor is not held to 1 | `testStrengthsAreHeldToZeroToOneAndALengthToTheMaximum` now holds BOTH motors in BOTH directions (the first case held only the heavy motor's bound) |
| IN2, IN3, IN5, IN6 | the axial clamp at the default saturation, a radial stick exactly at its dead zone, a saturation equal to the dead zone, a dead zone of 1: the four edges of the stick settings' ranges | `testStickSettingsAtTheEdgesOfTheirRanges` |
| IN7 | the exponent 2 shortcut goes through the engine `pow` | a 848-input rounding-tie case (every odd n / 8192 from 4097 to 5791) that the shortcut and the engine `pow` answer differently |
| IN19 | a removed action keeps its release latch for the tick | `testARemovedNameLeavesNoEdgeInThePendingSetsOrTheTicksLatches` |
| IN21 | an action's axis threshold of zero is bindable | **equivalent**: both callers (`BindActionPadAxis` and `ApplyMap`) already replace a zero threshold through `sanitisedThreshold`, so the check in `sourceIsBindable` can never see one |
| MP3, MP4 | `DiffAgainst` and `Overlay` do not see a changed stick exponent | `testEachFieldOfAStickIsSeenByDiffAgainstAndOverlay` |
| MP9, MP10, MP16 | a pad slot 4, a key pair that names no key and a source index one past the end are read | the refusal cases of `testABadMapIsRefusedWithThePathOfTheFirstBadElement` and the panel's source-index case |
| NM1 | a key spelled with a sign or a space is read as a number | `KeyFromName` cases in `test_inputmap`: every character below `'0'`, `"00065"`, twenty nines |
| SC3 | `vibrate` swaps its two arguments | `testTheEnginesPadCallsReachTheInputWithTheirArgumentsInOrder`: the script ABI's three pad calls reach `Input` with their arguments in order |
| PM3 | a stick pushed along one axis only reads as inside its dead zone | the pad monitor's stick cases (`testThePadMonitorReadsTheLiveSticksAndButtons`) |
| EP3 | `Save` does not move the on-disk copy | the member was **dead**: written in five places and read in none (removed, `2b091e5`); `EP3.patch` no longer applies, and the final run lists it as NO MATCH |
| EP6, EP9 | the opened file is not watched; a reload leaves a listen armed over the replaced map | `testThePanelWatchesItsFileAndDoesNotReadItsOwnSaveBackAsAChange` and the panel's listen cases |

After the cases, all but IN21 (equivalent) and EP3 (dead code, gone) were caught (`/home/user/w2-evidence/S12/mutants-rerun.jsonl`, `mutants-rerun2.jsonl`; IN7 needed a second case, which is why it is in two files).


## The statement-deletion sweep

`sweep.py` takes the lines the card ADDED to the nine files (`git diff 0c09aac..HEAD`, so the base is the Wave 1 tip; an unchanged line is not the card's), keeps those that are one complete statement a deletion could leave compiling (an assignment, a call, an `if (...) return`, a `break`; not a declaration, not `return`, not a `case`, not a brace), replaces it with an empty comment, rebuilds the suites that can see the file and runs them. Three verdicts: **caught** (a suite failed, crashed or timed out), **survived** (every suite passed: nothing noticed the statement was gone) and **no-build** (it did not compile: a declaration the heuristic took for a statement, or a variable left unused; not a mutant). The log is a line of JSON per statement and a finished one is not run again. The panel's DRAWING (`InputMapPanel.cpp` from `// One stick as a picture` to the end: ImGui calls whose effect is a picture) is not swept: it is looked at in a screenshot (`/home/user/w2-evidence/S12/shots/`) and held by one headless ImGui frame, and its model above that line is.

| File | Statements | Caught | Not a mutant | Survived |
|---|---|---|---|---|
| `src/core/Input.cpp` | 138 | 95 | 13 | 30 |
| `src/core/InputMap.cpp` | 221 | 144 | 28 | 49 |
| `src/core/PadSlots.cpp` | 19 | 16 | 0 | 3 |
| `src/core/PadRumble.cpp` | 40 | 32 | 2 | 6 |
| `src/core/InputNames.cpp` | 7 | 6 | 0 | 1 |
| `src/core/InputRecording.cpp` | 7 | 6 | 1 | 0 |
| `src/core/PlayMode.cpp` | 1 | 1 | 0 | 0 |
| `src/core/ScriptEngine.cpp` | 2 | 2 | 0 | 0 |
| `src/editor/InputMapPanel.cpp` | 56 | 41 | 3 | 12 |
| **all nine** | **491** | **343** | **47** | **101** |

**The survivors, all of them read.** 491 statements; 343 killed at the first look, 47 not mutants, **101 survived**. Every survivor was read in the code, and each is one of: a gap (a case was written, 66 of them), a statement that was dead (1, removed, and the unreachable read branch of `InputMap::Load`, whose statement is the 101st), or a statement that cannot matter (33, argued below). The survivors were then run again against the cases written for them: `sweep-rerun.tsv`. Line numbers of `InputMap.cpp` in `sweep-first-pass.tsv` are those of `2b091e5`; after `Load`'s dead branch left they are 4 lower from about line 455 on, which is why `sweep-rerun.tsv` names them differently (its `tree` column says which tree each id belongs to). In the sweep's own order of work, the first look's 101 survivors became 61 caught at the second run, 5 more caught after a third round of cases (`Input.cpp:271`, `:683` and `:913`, `InputMap.cpp:741`, `PadRumble.cpp:15`: the one that the clock probe in `test_pads` answers), 1 dead statement removed and 33 left that nothing can notice.


### Cases written for survivors (66)

Every one of these fails with its statement deleted (the sweep's re-run, `sweep-rerun.tsv`, says which suite). They are grouped by what the statement was for:

| What the statements are for | Statements (ids as in `sweep-rerun.tsv`: `InputMap.cpp` as of `d139453`, four lines below `sweep-first-pass.tsv`'s from about line 455) | The case |
|---|---|---|
| Radial saturation and curve | `Input.cpp:242`, `:243` | `testRadialDeadzoneIsCircularAndSaturationAndExponentApply`, made radial (see "A test the sweep showed was not testing what it said") |
| A source heard as its own kind and not the next kind of the switch | `Input.cpp:271`, `:274`, `:281`, `:913`, `:919` | `testASourceIsHeardAsTheKindItIsAndNotTheNextKind`, `testAKeyCodeThatIsNoRealKeyIsStillOnlyAKey` (key codes 0 to 31 are in range and are the numbers of mouse and pad buttons), `testAnAxisReadsEachOfItsSourcesAsTheKindItIs` |
| The digital side of an axis held to 1 before it meets a stick; `GetVector` held to length 1 | `Input.cpp:933`, `:947` | the second half of `testAnAxisReadsEachOfItsSourcesAsTheKindItIs` (two key pairs against a stick at scale -1.5); six ulp pairs in `testGetVectorIsHeldToLengthOne` whose length is just over 1 |
| A `Bind*` call that is refused leaves no name behind | `Input.cpp:450`, `:455`, `:466`, `:471` | `testABindCallThatIsRefusedLeavesNoNameBehind` |
| `ApplyMap` skipping what a `Bind*` call would refuse | `Input.cpp:496`, `:513`, `:518` | `testApplyMapSkipsWhatABindCallWouldRefuse`: a hand-built map of unbindable sources, an empty name, an axis that keeps only a pad button pair, and the live `GetAxis` read |
| Listening: a pad that is not connected, a slot that does not exist, a second `BeginListening`, a button already held | `Input.cpp:561`, `:580`, `:586`, `:607` | the listening cases of `test_inputmap` (an unplugged pad is not a half-pulled trigger; a nonexistent slot hears no stick; a second arm starts clean; a pad button held at arming then released and pressed) |
| A removed action's last-frame state, between `ApplyMap` and the next frame | `Input.cpp:683` | `testARemovedNameLeavesNoEdgeInThePendingSetsOrTheTicksLatches` asks before the next `Update` |
| Rumble intake: the order of the pad's presence and the request | `Input.cpp:1110` | `test_pads`: the snapshot that changes who can rumble is `Update`d before the first `AdvanceRumble` |
| Every refusal of the `.inputmap` parser, with its path: a missing, extra or mistyped member of each source kind | `InputMap.cpp:92`, `:120`, `:133`, `:154`, `:158`, `:173`, `:186`, `:195`, `:230`, `:233`, `:277` | `testABadMapIsRefusedWithThePathOfTheFirstBadElement`: many more cases, each checking the message as well as the refusal, and the defaults 0.5 and 1.0 |
| The writer's refusal | `InputMap.cpp:475` | `testThePanelKeepsItsOwnCopyUntilSaved`: a path whose parent is a file says "cannot write" |
| `Conflicts` naming a name twice; `Overlay` and `DiffAgainst` over the axes | `InputMap.cpp:565`, `:586`, `:602` | `testConflictsNameEveryOtherUserOfAnInput`, `testDiffAgainstAndOverlayAreInversesOverTheNamesTheBaseHas` |
| `DescribeInputSource` of a source that names nothing | `InputMap.cpp:632` | `testDescribeReadsASourceTheWayAPersonWould` ("none") |
| Why `AdoptListenedSource` refused | `InputMap.cpp:660`, `:665`, `:674`, `:692`, `:701`, `:711`, `:721` | `testAdoptingAHeardControlMakesTheKindTheListWants`: each refusal clears `why` first and checks the cause phrase |
| The controls file: no place without a name; nowhere to save; reset with nothing applied or during a replay | `InputMap.cpp:741`, `:800`, `:815`, `:821` | `testTheControlsFileHasNoPlaceWhenTheGameHasNoUsableName` and `testTheOverridesFileIsTheDifferenceFromTheAuthoredMapAndIsOptIn` |
| A key name of more than four characters or none | `InputNames.cpp:98` | the `KeyFromName` cases |
| The slot memory: a pad that took another slot, one that stays connected, one that got no slot | `PadSlots.cpp:15`, `:29`, `:58` | `testAPadThatTookAnotherSlotIsRememberedAtTheNewOne`, `testAPadThatStaysConnectedKeepsItsSlotWhateverTheMemoryHolds`, `testAPadThatGetsNoSlotTakesNoPlaceInTheMemory` (its sequence was found by a model search: a plain test of "no slot" does not reach `m_ids[-1]`) |
| A request to a slot that does not exist; a non-finite request | `PadRumble.cpp:15`, `:16` | `testBadRequestsAreDroppedAndTheEarlierOneStands`: the vibrate left alone and a clock probe (a request for slot 4 is written over the clock on GCC and Clang's layout, and a request already running would end at once) |
| The panel's model: reset, Save with no file, ApplyToRunning during a replay, watching its file, listening | `InputMapPanel.cpp:16`, `:17`, `:18`, `:24`, `:39`, `:44`, `:51`, `:71`, `:91`, `:93`, `:102` | the panel cases of `test_inputmap` (`testThePanelKeepsItsOwnCopyUntilSaved`, `testOpeningAnotherFileLeavesNothingOfTheLastOne`, `testThePanelWatchesItsFileAndDoesNotReadItsOwnSaveBackAsAChange`, `testAListenFromThePanelRebindsTheSourceItWasAskedFor`) |


### Statements nothing needs to notice, and why (33)

Each of these was read and none can change an answer a game or a recording could see, or none can be seen where the cloud runs. They are in the log as survivors and not as mutants, and this is what stands in for a case.

| Statement (ids as in `sweep-rerun.tsv`) | Why |
|---|---|
| `Input.cpp:202` `if (exponent == 1.0f) return magnitude;` | `pow(m, 1)` is `m` to the bit: `test_input` asserts it over 40,001 values (`DetMath::pow(m, 1.0f)` against `m`), so the shortcut is an optimisation the test proves exact |
| `Input.cpp:286`, `:922` the axis-index range guard of a pad axis | `sourceIsBindable` and every `Bind*` refuse a source whose axis is outside 0 to 5, so no source that reaches the read has one |
| `Input.cpp:291`, `:926` `break;` after the `PadAxis` case | the next case only breaks |
| `Input.cpp:528` `out.reserve(names.size());` | capacity, not content |
| `Input.cpp:1099` `g_replayPadMask = 0;` | the replayed mask is read only while a tick is replayed, and `BeginReplayedTick` sets it first |
| `InputMap.cpp:73`, `:89`, `:117` `out = Pad::kAnyPad;` / `out = -1;` at the head of a parser helper | the callers pass a field that is default-initialised to that value; the helpers' untouched-on-refusal rule is held by the "out untouched" checks of `test_inputmap` |
| `InputMap.cpp:151`, `:169` `source.kind = Key;`, `source.value = 1.0f;` | the defaults of `InputSource` |
| `InputMap.cpp:360` `break;` | the last case of the writer's switch |
| `InputMap.cpp:507` `break;` in `overlayList` | names are unique in any map the engine makes or reads (`CurrentMap` lists each once, and `Parse` refuses a name given twice), so there is no second entry to find |
| `InputMap.cpp:577` `if (wanted.empty()) return out;` | an input that names nothing shares nothing with anything |
| `InputMap.cpp:688`, `:689`, `:716`, `:717` `pair.a = -1; pair.b = -1;` | the defaults of `InputSource` |
| `InputMap.cpp:480` "cannot finish writing" | `AtomicFile::Commit` fails only when the rename or the flush fails (a full disk, a lost share): nothing here can make it |
| `InputMap.cpp:758` `if (!fs::is_regular_file(path, ec)) return false;` | without it the load fails the same way and returns false; only the log line differs |
| `InputMap.cpp:764`, `:768`, `:773`, `:783`, `:785`, `:787` | log lines (`SUPERSONIC_LOG_ERROR` and `_INFO`): the engine has no capture of its own log in a suite; `tools/check.sh headless` and the handoff's step 7 read the "Applied" line |
| `PadRumble.cpp:39`, `:78`, `:93` `started = false;` and `:80` `continue;` | `started` is read only while a slot is active and `Request` sets it false; the `continue` is followed by code that finds nothing to send |
| `Input.cpp:587` `g_listen.filter.pad = Pad::kAnyPad;` | NOT CHECKED here: only an out-of-bounds READ of `state.pads[slot]` for a slot that does not exist, which needs AddressSanitizer |
| `InputMap.cpp:312` `if (c == ',') c = '.';` | NOT CHECKED by the default suite: it matters only under a comma locale; run by `LOCPATH` (above) and by the handoff's step 14 |


### Code the sweep and the mutants found dead, and removed

* `InputMapPanel::m_onDisk` (mutant EP3): a member written in five places and read in none; removed (`2b091e5`).
* The read-error branch of `InputMap::Load` (`if (!file.good() && !file.eof())` after `text << file.rdbuf()`): the stream was opened a line above, so a failure of the read itself is a text cut short, which `Parse` refuses in its own words; no test can make the branch run. Removed (`d139453`).
* `m_working = InputMap{}` in the panel's `reset()`: its only caller, `Open`, assigns the loaded map on the next line. Removed (`8f896d2`).

### A test the sweep showed was not testing what it said

`testRadialDeadzoneIsCircularAndSaturationAndExponentApply` built its `saturating` and `gentle` stick settings without setting `shape = Radial`, so the two cases that read "radial saturation" and "radial curve" ran the AXIAL path and held nothing of the radial one. Deleting the radial saturation and curve statements (`Input.cpp:242` and `:243`) survived for that reason. The settings are now `Radial`, and the case also holds a stick past saturation, the diagonal corner (1, 1) at length 1 and the diagonal under a curve.

## What neither pass can see

* **The panel's drawing** (above): a picture. Looked at, and one headless frame draws it with and without a connected pad.
* **A decimal comma.** `formatFloat` (`InputMap.cpp`, `if (c == ',') c = '.'`, sweep `InputMap.cpp:312`, run 3 times) survives the default suite, which runs under the C locale; `testTheWriterSaysAPointWhateverTheLocaleSays` runs the writer under a German, French or Serbian locale where the machine has one and says in one line that it did NOT when it has none. The cloud box has none, so a `de_DE.UTF-8` was made with `localedef -i de_DE -f UTF-8 <dir>/de_DE.UTF-8` and the suite run with `LOCPATH=<dir>`: the real code passes (943 checks, 0 failures, `/home/user/w2-evidence/S12/locale-real.txt`), and the mutant without the line fails it (`/home/user/w2-evidence/S12/locale-mutant.txt`). The handoff's step 14 runs it on a machine with a real locale.
* **An out-of-range write the layout hides.** `PadRumble::Request(-1, ...)` with its guard deleted writes `m_slots[-1]`, before the object; and `readPressed` reads `state.pads[slot]` for a slot that does not exist if `BeginListening`'s `filter.pad = kAnyPad` is deleted (`Input.cpp:587`). No value changes where those bytes are, so only AddressSanitizer sees them, and the cloud box has no ASan tree (the orchestrator's `tools/check.sh asan` is the gate). `Request(4, ...)` writes over the clock on the layouts GCC and Clang make, and the clock probe of `test_pads` sees that one (where the neighbour is another member it cannot).
* **The Windows, Android and iOS code.** `GamepadsWin32.*`, `AndroidGamepads.cpp`, `SupersonicActivity.vibrateDevice`, `IOSGamepads.mm` and the haptics are written and not built here: no mutant was made of them.
* **A real pad.** Every case drives the snapshot (`RawInputState`); nothing here touches a controller.

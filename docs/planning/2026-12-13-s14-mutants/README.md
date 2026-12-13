# S14 mutants (pointer ownership, toggle and slider, recorded values, focus navigation, the script widgets block)

One deliberate defect at a time in the code of the five stages of S14, built in a scratch worktree (`git worktree add /tmp/w2-mut-s14`, the engine and the suites, `SUPERSONIC_BUILD_EDITOR=OFF`, `SUPERSONIC_BUILD_SCRIPT_PLUGIN=ON`, Release, GCC 13.3) and run against the suites that can see it. **A suite that exits non-zero killed the mutant**; a mutant that does not compile under the tree's flags is not run and is said so. The suites that need a device ran under `xvfb-run -a` with `SUPERSONIC_REQUIRE_DEVICE=1`, on lavapipe. No mutant touches a `.spv`.

**559 mutants: 540 killed by a suite, 1 killed by the compiler (a `static_assert` of the header), 18 alive, every one of them EQUIVALENT with the reason given below, none unexplained.** The counts by stage are in the table at the head of the next section; the statement sweeps are further down. **The review pass of 13 December 2026 adds 63 mutants and 48 swept statements of its own, in the last section of this file** (`tools/mutants6.py`, `results/review.tsv`, `results/sweeps/review-*.tsv`): 57 killed by a suite, 2 by the compiler, 4 alive and argued equivalent.

## How it was run

The harness is `tools/run_mutants.py` (the S13 harness: a `suites` list per mutant, a patch written for every mutation, `MUTANTS_MODULE=mutantsN` to choose the list, and `MUTANTS_SUITES` to re-run a list against other suites), the mutants are `tools/mutants1.py` to `tools/mutants5.py`, one list per stage, each `old` text exactly once in its file as the run began (a text that is not there exactly once is `NO-MATCH` and is not run), `tools/sweep.py` is the statement-deletion sweep and `tools/merge_results.py` merges the result tables (a later result for an id supersedes an earlier one, except that a `NO-MATCH` or a `BUILD-ERROR` never supersedes one that ran). `results/final.tsv` is the merged table (id, status, the suites that ran, what it breaks, the first failing check and the seconds), `patches/` holds the mutation alone for every one of them.

Each stage's list was run against that stage's tree, found survivors, and the survivors got cases in the suites (the commits `f2f275e`, `5dc4367` and `4b85f3f` are those passes; the counts they moved, such as test_uinav 271 to 316 and test_uilayer 234 to 244, are in their messages) or an explanation, and were run again: the `mutants1b`, `2b`, `2c`, `3b`, `4b` and `4c` tables of the evidence folder are those re-runs, merged in. The five that stage 1 to 3 had left and that the later cases might have killed were re-run against the tip (`s1-degenerate-rect-hit`, `s1-wrap-down-dropped`, `s3-eq-kind-number`: killed; `s1-wrap-no-viewport-still-laid-out` and `s3-r-empty-level-ok`: equivalent, below; `s3-rv-toggle-no-break` stays equivalent). `s3-eq-kind-number` needed the right suites: the number of the event kind is pinned in test_events (three checks of stage 5), which stage 3's list did not hold, so its first re-run read SURVIVED and the second, with `MUTANTS_SUITES=test_events,test_scriptabi,test_uiinput`, KILLED.

**Patches.** They are made against the file as each run began. At the tip `bd44655` all but one apply with `git apply --check`: eleven of them (the stage 1 and 2 ones that touch `ComponentCodec.cpp`, `Components.hpp`, `UIInput.cpp` and `UISystem.cpp`, whose neighbouring lines later stages changed) were regenerated from their definitions against the tip, and `s2-us-skin-focused-asked` is history: the line it mutated was rewritten by stage 4 and its text no longer occurs exactly once, so the patch is as it was made at stage 2. The logs are kept outside git, in `/home/user/w2-evidence/S14/` (`mutants<N>/` and `mutants<N>.tsv` per run, `sweeps/` for the sweeps, `gate/` and `red/` for the gates and the failing-first runs).

## Results by stage

| Stage | Mutants | Killed by a suite | Killed by the compiler | Alive (all equivalent) |
|---|---|---|---|---|
| Stage 1: who owns the pointer | 59 | 58 | 0 | 1 |
| Stage 2: toggle, slider, skin | 161 | 156 | 0 | 5 |
| Stage 3: a widget's value in the tick, the recording and the event | 87 | 85 | 0 | 2 |
| Stage 4: focus navigation | 193 | 183 | 0 | 10 |
| Stage 5 and 6: the script widgets block (14.11, provisional) | 59 | 58 | 1 | 0 |
| **All** | **559** | **540** | **1** | **18** |

## The 18 that are alive, and why each is equivalent

An equivalent mutant is one no test can tell from the code it replaces, because the behaviour is the same; each is argued here from the code, not assumed. None of them was left alive because a test was too much work: the ones that were killable were killed, in the commits named above.

| Mutant | Why no observable behaviour changes |
|---|---|
| `s1-wrap-no-viewport-still-laid-out` | a null `ViewportInfo` gives `UIRect{}`, whose size is zero, so `size.x >= 1.0f` refuses the layout by itself: the null test says why, it does not guard anything the size test does not |
| `s2-snap-past-max` | `SnapSliderValue` takes the nearer of the grid point and the end, so a grid point past the maximum is pulled back by the very next line, whichever way the `std::min` goes |
| `s2-update-track-keeps-offset` | the drag state is fresh when a press lands on the track (the offset is already zero) and a press on the handle sets it, so the `else` that zeroes it again writes what is there |
| `s2-update-fraction-unclamped` | `SnapSliderValue` clamps the value into the range, so the fraction the handle sets is clamped one call later whatever it was |
| `s2-in-apply-unknown-entity-true` | the guard is unreachable through the public calls: every caller of the view's apply has just found the entity in that view |
| `s2-codec-slider-value-no-jsonsafe` | the serializer's finite-number net (`jsonSafe` at the end of the writer) rewrites an infinite step anyway, so the text that reaches the file is the same |
| `s3-rv-toggle-no-break` | the reader refuses a widget named twice in one tick, so the loop never meets a second entry of one name and the `break` has nothing to skip |
| `s3-r-empty-level-ok` | a piece with nothing after the `=` is refused either way: with the guard at once, without it by `parseHex` of an empty string with the same sentence (what the mutant adds is a read of `back()` of an empty string, undefined behaviour that no Release build shows and that `_GLIBCXX_ASSERTIONS` or the checked STL would abort on: not built in this lane, see the handoff, step V1) |
| `s4-cc-button-kind` | `UpdateNavigation` tells only a slider from everything else (a slider keeps its own left and right keys), so a button and a toggle are one kind to it |
| `s4-cc-toggle-kind` | the same: a toggle and a button are the same kind to `UpdateNavigation`, and the accept is applied by `UIInput` by what the entity has, not by the kind the candidate was labelled with |
| `s4-nc-focus-null-ignored` | `registry.valid(entt::null)` is false, so the second test already refuses a null focus |
| `s4-ur-disabled-drawn` | `UpdateNavigation` with disabled settings returns the cleared state (`ringVisible` false), so the ring-side `enabled` test repeats a refusal already made; kept as defence in depth |
| `s4-ur-null-focus-valid` | `registry.valid(entt::null)` is false: the null test and the validity test are one test |
| `s4-ur-target-clipped` | `UIInput::Update` drops the focus of an element that is clipped away before `ringedEntity` runs, so the ring-side test repeats a refusal already made (kept as defence in depth) |
| `s4-ur-target-hidden` | the same, for an element a hidden parent hides |
| `s4-ur-target-button-invisible` | the same, for a button whose `visible` is false |
| `s4-ur-target-toggle-invisible` | the same, for a toggle whose `visible` is false |
| `s4-ur-target-slider-invisible` | the same, for a slider whose `visible` is false |

**What the `s4-ur-*` rows, `s4-nc-focus-null-ignored` and the `us:111` to `us:138` statements are equivalent BY (review pass, 13 December).** Each is a test the ring's drawing side repeats after a refusal the input side has already made, and that is the whole argument: `UISystem::Render` calls `UIInput::Update` itself, on the line before `ringedEntity` runs (`UISystem.cpp:659`), and `ringedEntity` and `ringTargetOf` are in an anonymous namespace, so no caller can reach the ring's drawing without the input pass having just dropped the focus of an element that is null, hidden, clipped or invisible. The equivalence is therefore a property of the ORDER inside `Render`, not of the two tests being the same test: a change that let the ring be drawn from a focus the input pass did not just validate (a cached ring, a second entry point, a ring drawn for a frame in which `Update` was skipped) would turn every one of these into a live defect, and no case here would say so, because no case draws a ring without `Update` having run. They stay as defence in depth, as their rows say; if such a change is ever made, these rows are the list of cases it needs.

## Stage 1: who owns the pointer (59 mutants)

UIInput::ResolvePointerOwner and PointerOwnerNeeded, the click latch (`BeginTickClicks`, `DiscardPendingClicks`), UISystem::ResolvePointerOwner, `blocksGame` in the codec and the components, and the two call sites (the app's pass and the editor's guards). Suites: test_uiinput, test_uilayer, test_serialize, test_undo, test_simdriver.

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s1-release-frame-not-owned` | the release frame is not the press's: a game acts on a release the UI took | test_uiinput |
| `s1-owned-is-just-blocks` | no press memory: a drag that began on UI is the game's once it leaves the element, and one that began in the world is the UI's over a button | test_uiinput |
| `s1-press-edge-every-down-frame` | every held frame is a press: a drag from empty space across a button becomes the UI's | test_uiinput |
| `s1-press-edge-from-callers-wasdown` | the caller's wasDown (which a replay, a pause and a skipped frame get wrong) decides the edge | test_uiinput |
| `s1-pressed-never-cleared` | a press that began on UI is remembered for ever (the pointer is "owned" over empty space) | test_uiinput |
| `s1-pressed-on-anything-topmost` | a press on a decorative panel is remembered as the UI's | test_uiinput |
| `s1-anything-topmost-blocks` | blocksGame is not read: a decorative panel eats the game's tap | test_uiinput |
| `s1-nothing-blocks` | no element ever blocks (the whole pass does nothing) | test_uiinput |
| `s1-button-blocksgame-ignored` | a button that lets the game through blocks anyway | test_uiinput |
| `s1-field-blocksgame-ignored` | a field that lets the game through blocks anyway | test_uiinput |
| `s1-panel-blocksgame-ignored` | a decorative panel blocks anyway | test_uiinput |
| `s1-panel-blocksgame-inverted` | a panel blocks exactly when it says it does not | test_uiinput |
| `s1-fold-raises` | the fold is lowered while the game owns the pointer instead of while the UI does | test_uiinput |
| `s1-fold-never` | the answer is never folded into ViewportInfo | test_uiinput |
| `s1-fold-creates-a-viewport` | a registry with no ViewportInfo gets one (and a game with none starts seeing one) | test_uiinput |
| `s1-lastdown-from-callers-wasdown` | the pass's own memory of the last call is the caller's wasDown | test_uiinput |
| `s1-lastdown-never-kept` | the pass never remembers the pointer was down: every held frame is a press edge | test_uiinput |
| `s1-early-out-missing` | a scene with nothing interactive runs the whole pass | test_uiinput |
| `s1-early-out-keeps-pressed` | the early out leaves a press the last scene had on its books | test_uiinput |
| `s1-early-out-keeps-pending` | the early out leaves a pending press behind to fold the first tick of the next scene | test_uiinput |
| `s1-needed-ignores-buttons` | a scene of buttons is thought to need no pass | test_uiinput |
| `s1-needed-ignores-fields` | a scene of fields is thought to need no pass | test_uiinput |
| `s1-needed-ignores-blocking-panels` | a lid panel alone is thought to need no pass | test_uiinput |
| `s1-needed-any-panel` | any panel at all makes a scene need the pass (a HUD of bars pays for a layout) | test_uiinput |
| `s1-pending-always-set` | a press the game owns folds the next tick too | test_uiinput |
| `s1-pending-never-set` | a tap shorter than the gap between two ticks reaches the game | test_uiinput |
| `s1-begintick-no-fold` | BeginTickClicks clears the latch and tells the tick nothing | test_uiinput |
| `s1-begintick-keeps-pending` | the latch is never emptied: every later tick is folded too | test_uiinput |
| `s1-discard-keeps-pending` | a press nothing was ticking for folds the first tick after Play | test_uiinput |
| `s1-topmost-not-reported` | the element that decided is not named | test_uiinput |
| `s1-pointer-inactive-still-hits` | an inactive pointer (off the viewport, locked) is under an element | test_uiinput |
| `s1-degenerate-rect-hit` | a rectangle with no area is a screen | test_uiinput |
| `s1-scale-is-one` | the ownership pass hit-tests at scale 1 whatever the settings say | test_uiinput |
| `s1-wrap-viewport-flag-ignored` | a pointer the window says is over something else is under the UI | test_uilayer |
| `s1-wrap-cursor-ignored` | a locked cursor is on the UI | test_uilayer |
| `s1-wrap-layout-always` | a label-only scene lays a layout out | test_uilayer |
| `s1-wrap-no-layout-used` | the layout is computed and thrown away (a clipped row takes the press) | test_uilayer |
| `s1-wrap-scale-is-one` | the layout is made at scale 1 whatever the settings say | test_uilayer |
| `s1-wrap-position-dropped` | the pointer is at the origin | test_uilayer |
| `s1-wrap-down-dropped` | the button is never down | test_uilayer |
| `s1-wrap-no-viewport-still-laid-out` | with no ViewportInfo a layout is computed against an empty rectangle | **EQUIVALENT, not caught**: a null `ViewportInfo` gives `UIRect{}`, whose size is zero, so `size.x >= 1.0f` refuses the layout by itself: the null test says why, it does not guard anything the size test does not |
| `s1-codec-button-writes-nothing` | a click-through button comes back from a save as one that blocks | test_serialize |
| `s1-codec-field-writes-nothing` | a click-through field comes back from a save as one that blocks | test_serialize |
| `s1-codec-panel-writes-nothing` | a lid panel comes back from a save as decoration | test_serialize |
| `s1-codec-button-writes-always` | every button writes the key (a scene that never mentions it changes bytes) | test_serialize |
| `s1-codec-button-reads-false` | a scene written before the key makes every button click-through | test_serialize |
| `s1-codec-field-reads-false` | a scene written before the key makes every field click-through | test_serialize |
| `s1-codec-panel-reads-true` | a scene written before the key makes every panel a lid | test_serialize |
| `s1-codec-button-not-read` | the key is written and never read | test_serialize |
| `s1-default-button-false` | a new button lets the game's tap through | test_uiinput |
| `s1-default-field-false` | a new field lets the game's tap through | test_uiinput |
| `s1-default-panel-true` | a new panel is a lid | test_uiinput |
| `s1-app-pass-missing` | the app never decides who owns the pointer | test_simdriver |
| `s1-app-pass-reads-imgui` | the pass reads ImGui's pointer and not the engine's snapshot | test_simdriver |
| `s1-app-pass-ignores-button` | the pass watches the wrong button | test_simdriver |
| `s1-app-pass-ignores-lock` | a locked cursor is on the UI | test_simdriver |
| `s1-editor-brush-unguarded` | a stroke that began on a HUD button paints a tile | test_simdriver |
| `s1-editor-pick-unguarded` | a click on a HUD button picks the object behind it | test_simdriver |
| `s1-editor-owner-not-read` | the editor never asks who owns the pointer | test_simdriver |

## Stage 2: toggle, slider, skin (161 mutants)

UICanvas's pure functions (`ChooseSkinState`, `SliderGeometry`, `SnapSliderValue`, `StepSlider`, `UpdateSlider`, `ResolveRadio`), UIInput's two new element kinds and its three registry-side writers, UISystem's drawing and measuring of them, the codec and the repoint. Suites: test_uicanvas, test_uiinput, test_uilayer, test_serialize, test_undo, test_assetdatabase.

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s2-skin-pressed-over-disabled` | a button that is disabled while it is held shows its pressed picture | test_uicanvas |
| `s2-skin-hover-over-pressed` | a held button under the pointer shows its hover picture | test_uicanvas |
| `s2-skin-focused-over-hover` | a focused button hides its hover picture | test_uicanvas |
| `s2-skin-focus-never` | the focused picture is never chosen | test_uicanvas |
| `s2-geom-handle-travel-is-length` | the handle runs off the end of the track at the maximum | test_uicanvas |
| `s2-geom-handle-centre-ignored` | the fill stops at the handle's near edge | test_uicanvas |
| `s2-geom-handle-centre-full` | the fill runs to the handle's far edge | test_uicanvas |
| `s2-geom-track-thickness` | the track is half the rectangle, not 40 percent | test_uicanvas |
| `s2-geom-track-not-centred` | the track hugs the top (left) edge of the rectangle | test_uicanvas |
| `s2-geom-vertical-not-flipped` | a vertical slider's minimum is at the top | test_uicanvas |
| `s2-geom-vertical-fill-from-top` | a vertical fill is drawn from the top down to the handle | test_uicanvas |
| `s2-geom-handle-longer-than-rect` | a rectangle shorter than it is thick gets a handle longer than itself | test_uicanvas |
| `s2-geom-fraction-unclamped` | a value outside its range puts the handle outside its track | test_uicanvas |
| `s2-snap-no-clamp` | a value outside the range is let through | test_uicanvas |
| `s2-snap-nan-is-zero` | a NaN is zero and not the minimum | test_uicanvas |
| `s2-snap-floor-not-round` | a value snaps down to the grid, never to the nearer point | test_uicanvas |
| `s2-snap-from-zero` | the grid starts at zero and not at the minimum | test_uicanvas |
| `s2-snap-past-max` | a grid point past the maximum is let through | **EQUIVALENT, not caught**: `SnapSliderValue` takes the nearer of the grid point and the end, so a grid point past the maximum is pulled back by the very next line, whichever way the `std::min` goes |
| `s2-snap-max-unreachable` | the maximum is unreachable when it is off the grid | test_uicanvas |
| `s2-snap-max-always` | every snapped value jumps to the maximum | test_uicanvas |
| `s2-snap-negative-step-grid` | a zero or negative step is divided by | test_uicanvas |
| `s2-snap-degenerate-range` | a range with no span is divided by | test_uicanvas |
| `s2-step-sign-inverted` | up steps down | test_uicanvas |
| `s2-step-zero-moves` | a step of 0 is a step up | test_uicanvas |
| `s2-step-no-tenth` | a continuous slider cannot be stepped | test_uicanvas |
| `s2-step-tenth-is-fifth` | a step on a continuous slider is a fifth of the range | test_uicanvas |
| `s2-step-no-snap` | a step past the end is not held to the range | test_uicanvas |
| `s2-step-nan-stays` | a NaN value stays NaN under a step | test_uicanvas |
| `s2-update-inactive-keeps-drag` | a drag survives the pointer becoming inactive | test_uicanvas |
| `s2-update-inactive-moves` | an inactive pointer still presses and drags | test_uicanvas |
| `s2-update-hover-never` | a slider is never hovered (and never pressed) | test_uicanvas |
| `s2-update-press-edge-any-down` | every held frame over the slider is a press | test_uicanvas |
| `s2-update-drag-retests-rect` | a drag that leaves the rectangle is dropped | test_uicanvas |
| `s2-update-drag-ends-late` | a drag does not end when the pointer comes up | test_uicanvas |
| `s2-update-handle-always-jumps` | a press on the handle jumps the handle to the pointer | test_uicanvas |
| `s2-update-handle-grab-offset-lost` | a press on the handle forgets where it was taken (the handle snaps its centre to the pointer on the next move) | test_uicanvas |
| `s2-update-handle-press-moves` | a press on the handle recomputes the value from the pointer (a float error reads as a change) | test_uicanvas |
| `s2-update-track-keeps-offset` | a press on the track keeps the last drag's offset | **EQUIVALENT, not caught**: the drag state is fresh when a press lands on the track (the offset is already zero) and a press on the handle sets it, so the `else` that zeroes it again writes what is there |
| `s2-update-no-travel-guard` | a rectangle with no travel is divided by | test_uicanvas |
| `s2-update-changed-always` | a drag that moved nothing says it changed | test_uicanvas |
| `s2-update-changed-never` | a drag that moved the value says it did not | test_uicanvas |
| `s2-update-fraction-unclamped` | a drag past the end sets a value past the end | **EQUIVALENT, not caught**: `SnapSliderValue` clamps the value into the range, so the fraction the handle sets is clamped one call later whatever it was |
| `s2-update-handle-centre-ignored` | the handle's half length is not taken off: the value runs half a handle ahead of the pointer | test_uicanvas |
| `s2-update-vertical-from-top` | a vertical drag measures from the top | test_uicanvas |
| `s2-radio-checkbox-sticks` | a checkbox can only be checked | test_uicanvas |
| `s2-radio-keeps-siblings` | choosing one does not uncheck the others of its group | test_uicanvas |
| `s2-radio-unchecks-other-groups` | choosing one clears every other group too | test_uicanvas |
| `s2-radio-rechoose-changes` | a press on the one already chosen is a change | test_uicanvas |
| `s2-radio-bad-index-true` | an index one past the end is read | test_uicanvas |
| `s2-in-toggle-rank-as-button` | a toggle and a button share a rank (both claim the pointer) | test_uiinput |
| `s2-in-slider-rank-below-toggle` | a slider ranks with a button, under the toggle | test_uiinput |
| `s2-in-toggle-hit-ignores-blocks` | a toggle that lets the game through blocks anyway | test_uiinput |
| `s2-in-slider-hit-ignores-blocks` | a slider that lets the game through blocks anyway | test_uiinput |
| `s2-in-toggle-hit-ignores-clip` | a toggle scrolled out of its clip still covers the pointer | test_uiinput |
| `s2-in-slider-hit-ignores-hidden` | a hidden slider still covers the pointer | test_uiinput |
| `s2-in-toggle-not-topmost` | a toggle under another element answers the press | test_uiinput |
| `s2-in-toggle-disabled-answers` | a disabled toggle flips | test_uiinput |
| `s2-in-toggle-click-not-activated` | a click on a toggle changes nothing | test_uiinput |
| `s2-in-toggle-hidden-keeps-hover` | a toggle that was switched off while held stays pressed | test_uiinput |
| `s2-in-slider-not-topmost` | a slider under another element answers the press | test_uiinput |
| `s2-in-slider-drag-needs-topmost` | a drag that crosses a button or a panel is dropped | test_uiinput |
| `s2-in-slider-disabled-drags` | a disabled slider moves | test_uiinput |
| `s2-in-slider-change-not-latched` | a drag that moved the slider is not a change | test_uiinput |
| `s2-in-slider-change-always-latched` | a held, unmoving drag is a change every frame | test_uiinput |
| `s2-in-slider-hidden-keeps-drag` | a slider that was switched off mid-drag resumes the drag | test_uiinput |
| `s2-in-slider-offset-not-kept` | a drag forgets where the handle was taken | test_uiinput |
| `s2-in-needed-ignores-toggles` | a scene of toggles needs no ownership pass | test_uiinput |
| `s2-in-needed-ignores-sliders` | a scene of sliders needs no ownership pass | test_uiinput |
| `s2-in-activate-disabled-flips` | a registry-side activation flips a disabled toggle | test_uiinput |
| `s2-in-activate-radio-unchecks` | activating the chosen radio unchecks it | test_uiinput |
| `s2-in-activate-no-latch` | a click flips the value and tells nobody | test_uiinput |
| `s2-in-apply-siblings-not-latched` | the radio sibling that was unchecked is not told | test_uiinput |
| `s2-in-apply-siblings-not-written` | the radio group's other members are not unchecked | test_uiinput |
| `s2-in-apply-unknown-entity-true` | an entity that is not a toggle in the view is written | **EQUIVALENT, not caught**: the guard is unreachable through the public calls: every caller of the view's apply has just found the entity in that view |
| `s2-in-set-checked-uncheck-radio-refused` | a radio cannot be unchecked from the registry side | test_uiinput |
| `s2-in-set-slider-no-snap` | a registry-side slider write is not clamped or snapped | test_uiinput |
| `s2-in-set-slider-always-changes` | an unchanged value is a change | test_uiinput |
| `s2-in-set-slider-no-latch` | a registry-side slider write is never latched | test_uiinput |
| `s2-in-set-slider-latch-ignores-flag` | a registry-side write that asked not to be latched is | test_uiinput |
| `s2-in-begintick-toggle-keeps-pending` | a toggle's change is heard by every later tick | test_uiinput |
| `s2-in-begintick-slider-keeps-pending` | a slider's change is heard by every later tick | test_uiinput |
| `s2-in-begintick-toggle-no-latch` | a toggle's change is never delivered to a tick | test_uiinput |
| `s2-in-discard-toggle-keeps` | a change nothing was ticking for is heard by the first tick after Play (toggle) | test_uiinput |
| `s2-in-discard-slider-keeps` | a change nothing was ticking for is heard by the first tick after Play (slider) | test_uiinput |
| `s2-us-toggle-hidden-takes-row` | a hidden toggle takes a row in a stack | test_uicanvas |
| `s2-us-slider-hidden-takes-row` | a hidden slider takes a row in a stack | test_uicanvas |
| `s2-us-toggle-measured-as-slider` | a toggle is measured on its side | test_uicanvas |
| `s2-us-toggle-not-measured` | a toggle takes no row at all | test_uicanvas |
| `s2-us-draw-picture-no-tint` | a dimmed (disabled) picture is drawn at full strength | test_uilayer |
| `s2-us-draw-picture-no-crop` | a slider fill picture is squashed and not cropped | test_uilayer |
| `s2-us-draw-picture-no-nine-slice` | a skin with a border is one stretched quad | test_uilayer |
| `s2-us-draw-picture-file-size-ignored` | the file's own size is not used for a skin's border | test_uilayer |
| `s2-us-draw-picture-texture-size-ignored` | an authored textureSize is not the override | test_uilayer |
| `s2-us-draw-picture-no-sampler` | a Nearest skin is drawn with the linear sampler | test_uilayer |
| `s2-us-draw-picture-sampler-not-restored` | every picture after a Nearest one is crisp | test_uilayer |
| `s2-us-draw-picture-unread-is-drawn` | a skin whose file cannot be read draws nothing (not even the colour fill) | test_uilayer |
| `s2-us-draw-picture-empty-path-drawn` | an empty path is asked of the resolver | test_uilayer |
| `s2-us-skinpath-no-fallback` | a state with no picture of its own draws nothing | test_uilayer |
| `s2-us-skin-disabled-not-dimmed` | a disabled button shows the normal picture undimmed | test_uilayer |
| `s2-us-skin-focused-asked` | every button is drawn focused when it is idle | test_uilayer |
| `s2-us-skin-label-hidden` | the label is not drawn over a picture | test_uilayer |
| `s2-us-skin-fill-always` | the colour fill is drawn under every picture too | test_uilayer |
| `s2-us-toggle-box-side-width` | a narrow toggle draws a box wider than itself | test_uilayer |
| `s2-us-toggle-pressed-under-hover` | a pressed toggle under the pointer shows its hover colour | test_uilayer |
| `s2-us-toggle-mark-when-unchecked` | an unchosen radio has a disc in it | test_uilayer |
| `s2-us-toggle-tick-when-unchecked` | an unchecked box has a tick in it | test_uilayer |
| `s2-us-toggle-radio-square` | a radio is drawn as a box | test_uilayer |
| `s2-us-toggle-picture-by-value` | the on picture is drawn for off | test_uilayer |
| `s2-us-toggle-not-dimmed` | a disabled toggle is drawn at full strength | test_uilayer |
| `s2-us-toggle-label-left` | the gap between box and label does not scale | test_uilayer |
| `s2-us-toggle-hidden-drawn` | a toggle with visible=false is drawn | test_uilayer |
| `s2-us-toggle-other-layer-drawn` | a toggle is drawn on every layer | test_uilayer |
| `s2-us-slider-hidden-drawn` | a slider with visible=false is drawn | test_uilayer |
| `s2-us-slider-other-layer-drawn` | a slider is drawn on every layer | test_uilayer |
| `s2-us-slider-fill-no-crop-vertical` | a vertical fill picture is cropped from the side | test_uilayer |
| `s2-us-slider-fill-part-uncropped` | a fill picture is never cropped | test_uilayer |
| `s2-us-slider-fill-short-drawn` | a fill under a pixel is drawn (a sliver at the minimum) | test_uilayer |
| `s2-us-slider-handle-hover-ignored` | the handle does not change colour under the pointer | test_uilayer |
| `s2-us-slider-drag-not-hot` | the handle goes back to idle while dragged outside the rectangle | test_uilayer |
| `s2-us-slider-not-dimmed` | a disabled slider is drawn at full strength | test_uilayer |
| `s2-us-prefetch-skin-focused` | a focused picture is first read when it is first needed | test_uilayer |
| `s2-us-prefetch-skin-normal` | a normal picture is first read when it is first drawn | test_uilayer |
| `s2-us-prefetch-toggle` | toggle pictures are not prefetched | test_uilayer |
| `s2-us-prefetch-slider-handle` | the handle picture is not prefetched | test_uilayer |
| `s2-codec-skin-not-written` | a button's skin is lost by a save | test_serialize |
| `s2-codec-skin-always-written` | every button writes a skin (a scene of colour fills changes) | test_serialize |
| `s2-codec-skin-hover-not-written` | the hover picture is lost by a save | test_serialize |
| `s2-codec-skin-focused-not-written` | the focused picture is lost by a save | test_serialize |
| `s2-codec-skin-focused-read-as-disabled` | the focused picture is read from the disabled key | test_serialize |
| `s2-codec-skin-pressed-not-read` | the pressed picture is lost by a load | test_serialize |
| `s2-codec-skin-border-not-read` | the skin's border is lost by a load | test_serialize |
| `s2-codec-skin-border-swapped` | the skin's top and right borders trade places | test_serialize |
| `s2-codec-skin-texturesize-not-read` | the skin's texture size is lost by a load | test_serialize |
| `s2-codec-toggle-not-written` | a toggle is lost by a save | test_serialize |
| `s2-codec-toggle-checked-not-written` | a checked toggle comes back unchecked | test_serialize |
| `s2-codec-toggle-group-always` | a checkbox writes its group (the default) | test_serialize |
| `s2-codec-toggle-group-never` | a radio comes back a checkbox | test_serialize |
| `s2-codec-toggle-group-not-read` | a radio comes back a checkbox (read side) | test_serialize |
| `s2-codec-toggle-oncolour-swapped` | the mark colour is read from the box colour | test_serialize |
| `s2-codec-toggle-oimage-not-written` | the on picture is lost by a save | test_serialize |
| `s2-codec-toggle-offimage-read-as-on` | the off picture is read from the on key | test_serialize |
| `s2-codec-toggle-blocksgame-always` | a toggle writes BlocksGame at its default | test_serialize |
| `s2-codec-toggle-blocksgame-default-false` | an old scene's toggle lets the game's tap through | test_serialize |
| `s2-codec-toggle-enabled-default-false` | a toggle with no Enabled key is disabled | test_serialize |
| `s2-codec-toggle-runtime-written` | a toggle saves whether the pointer is over it | test_serialize |
| `s2-codec-slider-value-not-written` | a slider comes back at its default value | test_serialize |
| `s2-codec-slider-value-no-jsonsafe` | an infinite step is written as text no reader takes | **EQUIVALENT, not caught**: the serializer's finite-number net (`jsonSafe` at the end of the writer) rewrites an infinite step anyway, so the text that reaches the file is the same |
| `s2-codec-slider-max-read-as-min` | the maximum is read from the minimum key | test_serialize |
| `s2-codec-slider-horizontal-default-false` | an old scene's slider is vertical | test_serialize |
| `s2-codec-slider-handle-colour-swapped` | the hovered handle colour is the idle one | test_serialize |
| `s2-codec-slider-fillimage-not-read` | the fill picture is lost by a load | test_serialize |
| `s2-codec-slider-trackimage-not-written` | the track picture is lost by a save | test_serialize |
| `s2-codec-slider-visible-not-read` | a hidden slider comes back visible | test_serialize |
| `s2-repoint-skin-focused` | a rename leaves the focused picture behind | test_assetdatabase |
| `s2-repoint-skin-normal` | a rename leaves the normal picture behind | test_assetdatabase |
| `s2-repoint-toggle-off` | a rename leaves the off picture behind | test_assetdatabase |
| `s2-repoint-toggle-on` | a rename leaves the on picture behind | test_assetdatabase |
| `s2-repoint-slider-track` | a rename leaves the track picture behind | test_assetdatabase |
| `s2-repoint-slider-fill` | a rename leaves the fill picture behind | test_assetdatabase |
| `s2-repoint-slider-handle` | a rename leaves the handle picture behind | test_assetdatabase |
| `s2-repoint-uncounted` | a repointed toggle picture is not counted | test_assetdatabase |

## Stage 3: a widget's value in the tick, the recording and the event (87 mutants)

`ValuesThisTick`, `BeginReplayedTickValues`, `EmitValueChangedEvents`, the writer and the reader of the `uiv` segment (and its version-3 rule), `RecordingSession`'s two lines, `TickInput`'s equality, the driver's emit and the event kind's number. Suites: test_uiinput, test_replay, test_simdriver, test_input (and test_events for the number, on the re-run).

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s3-vt-toggle-bits-inverted` | a checked toggle is recorded unchecked | test_uiinput |
| `s3-vt-toggle-changed-pending` | a toggle's edge is the frame's latch and not the tick's | test_uiinput |
| `s3-vt-toggle-changed-dropped` | a toggle's edge is never recorded | test_uiinput |
| `s3-vt-slider-changed-pending` | a slider's edge is the frame's latch and not the tick's | test_uiinput |
| `s3-vt-slider-changed-dropped` | a slider's edge is never recorded | test_uiinput |
| `s3-vt-slider-bits-truncated` | a slider's value is recorded to the thousandth, not as its bits | test_uiinput |
| `s3-vt-slider-flag-false` | a slider is recorded as a toggle | test_uiinput |
| `s3-vt-toggle-flag-true` | a toggle is recorded as a slider | test_uiinput |
| `s3-vt-sort-removed-toggles` | the toggles keep EnTT's order, which two runs do not share | test_uiinput |
| `s3-vt-sort-removed-sliders` | the sliders keep EnTT's order, which two runs do not share | test_uiinput |
| `s3-vt-sort-descending` | the canonical order runs the other way | test_uiinput |
| `s3-vt-sliders-first` | sliders before toggles | test_uiinput |
| `s3-vt-toggle-key-constant` | every toggle has one key | test_uiinput |
| `s3-vt-slider-key-constant` | every slider has one key | test_uiinput |
| `s3-vt-skips-disabled-toggle` | a disabled toggle is not recorded | test_uiinput |
| `s3-rv-toggle-edge-not-cleared` | a toggle the file does not name keeps the change the live frame gave it | test_uiinput |
| `s3-rv-toggle-pending-kept` | a click a watcher made reaches the tick after the replayed one (toggle) | test_uiinput |
| `s3-rv-slider-edge-not-cleared` | a slider the file does not name keeps the change the live frame gave it | test_uiinput |
| `s3-rv-slider-pending-kept` | a drag a watcher made reaches the tick after the replayed one (slider) | test_uiinput |
| `s3-rv-toggle-kind-ignored` | a slider's entry sets the toggle of the same entity | test_uiinput |
| `s3-rv-slider-kind-ignored` | a toggle's entry sets the slider of the same entity | test_uiinput |
| `s3-rv-toggle-key-ignored` | the first listed toggle value is every toggle's | test_uiinput |
| `s3-rv-slider-key-ignored` | the first listed slider value is every slider's | test_uiinput |
| `s3-rv-toggle-eq-one` | a level that is not 0 or 1 is unchecked | test_uiinput |
| `s3-rv-toggle-edge-always` | every listed toggle hears a change | test_uiinput |
| `s3-rv-slider-edge-always` | every listed slider hears a change | test_uiinput |
| `s3-rv-toggle-edge-never` | a replayed toggle never hears a change | test_uiinput |
| `s3-rv-slider-edge-never` | a replayed slider never hears a change | test_uiinput |
| `s3-rv-slider-clamped` | a replayed slider value is clamped to this scene's range | test_uiinput |
| `s3-rv-slider-snapped` | a replayed slider value is snapped to this scene's step | test_uiinput |
| `s3-rv-toggle-no-break` | a later entry of the same name wins (equivalent: the reader refuses a name twice in a tick) | **EQUIVALENT, not caught**: the reader refuses a widget named twice in one tick, so the loop never meets a second entry of one name and the `break` has nothing to skip |
| `s3-em-toggle-value-inverted` | the event says the opposite of the new state | test_uiinput |
| `s3-em-toggle-kind-flag` | a toggle's event says it is a slider | test_uiinput |
| `s3-em-slider-kind-flag` | a slider's event says it is a toggle | test_uiinput |
| `s3-em-toggle-source-zero` | a toggle's event names nobody | test_uiinput |
| `s3-em-slider-source-zero` | a slider's event names nobody | test_uiinput |
| `s3-em-toggle-never` | a toggle's change is never an event | test_uiinput |
| `s3-em-slider-never` | a slider's change is never an event | test_uiinput |
| `s3-em-toggle-always` | every toggle emits every tick | test_uiinput |
| `s3-em-slider-always` | every slider emits every tick | test_uiinput |
| `s3-em-toggle-kind-user` | a toggle's event is a user event | test_uiinput |
| `s3-em-slider-kind-user` | a slider's event is a user event | test_uiinput |
| `s3-em-slider-value-zero` | a slider's event carries no value | test_uiinput |
| `s3-em-toggle-not-emitted` | a toggle's event is built and dropped | test_uiinput |
| `s3-em-slider-not-emitted` | a slider's event is built and dropped | test_uiinput |
| `s3-rs-capture-dropped` | a recording holds no widget value | test_replay |
| `s3-rs-install-dropped` | a replay hands the tick the watcher's widgets | test_replay |
| `s3-eq-ignores-values` | two ticks that differ in a widget's value are equal | test_input |
| `s3-uv-eq-ignores-changed` | two widget values that differ in the edge are equal | test_input |
| `s3-uv-eq-ignores-slider` | a toggle and a slider are equal | test_input |
| `s3-uv-eq-ignores-bits` | two widget values that differ in the level are equal | test_input |
| `s3-uv-eq-ignores-key` | two values of different widgets are equal | test_input |
| `s3-w-version-not-bumped` | a recording with widget values says it is version 2 | test_replay |
| `s3-w-edge-dropped-when-level-same` | a change that left the level where it was is not written | test_replay |
| `s3-w-edge-never-written` | no edge is ever written | test_replay |
| `s3-w-always-rewritten` | every level is written on every tick | test_replay |
| `s3-w-previous-not-updated` | the writer forgets what it wrote (an unchanged level is written again) | test_replay |
| `s3-w-tombstone-never` | a widget that went away is never written as gone | test_replay |
| `s3-w-tombstone-not-erased` | a widget that went away is written as gone on every tick after | test_replay |
| `s3-w-kind-letter-swapped` | toggles are written as sliders | test_replay |
| `s3-w-hex-width` | a level is written in four digits | test_replay |
| `s3-w-kind-collision` | a toggle and a slider on one entity are one widget | test_replay |
| `s3-w-keyword` | the segment has another name | test_replay |
| `s3-w-comma-missing` | the entries are not separated | test_replay |
| `s3-r-version-gate-removed` | a version 2 file may hold a widget segment | test_replay |
| `s3-r-second-segment-allowed` | a tick line may hold two widget segments | test_replay |
| `s3-r-duplicate-allowed` | a widget may be named twice in one tick | test_replay |
| `s3-r-toggle-level-unchecked` | a toggle's level may be 7 | test_replay |
| `s3-r-key-unchecked` | a key may be any number | test_replay |
| `s3-r-key-zero-ok` | the key 0 names a widget | test_replay |
| `s3-r-key-over-max-ok` | a key beyond the largest entity id names a widget | test_replay |
| `s3-r-tombstone-unknown-ok` | a widget that never had a value can be taken away | test_replay |
| `s3-r-tombstone-keeps-level` | a widget taken away keeps its carried level | test_replay |
| `s3-r-tombstone-edge-ok` | a widget that is gone may have an edge | test_replay |
| `s3-r-edge-never-read` | the edge is read and forgotten | test_replay |
| `s3-r-levels-not-recorded` | the levels of a tick line are lost | test_replay |
| `s3-r-levels-not-carried` | a tick with no line has no widget values | test_replay |
| `s3-r-edge-always` | every widget of every tick changed | test_replay |
| `s3-r-edge-carried` | a widget at a non-zero level reads as changed on its own line | test_replay |
| `s3-r-kind-letter-swapped` | sliders are read as toggles | test_replay |
| `s3-r-kind-letter-unchecked` | any letter names a toggle | test_replay |
| `s3-r-star-unread` | a star is not an edge | test_replay |
| `s3-r-hex-width-16` | a level is read in sixteen digits | test_replay |
| `s3-r-empty-level-ok` | a piece with no level after the equals is read | **EQUIVALENT, not caught**: a piece with nothing after the `=` is refused either way: with the guard at once, without it by `parseHex` of an empty string with the same sentence (what the mutant adds is a read of `back()` of an empty string, undefined behaviour that no Release build shows and that `_GLIBCXX_ASSERTIONS` or the checked STL would abort on: not built in this lane, see the handoff, step V1) |
| `s3-sd-emit-dropped` | the layers step does not emit the widgets' events | test_simdriver |
| `s3-sd-emit-after-layers` | the events are emitted after the layers have run (a layer's own emit order moves) | test_simdriver |
| `s3-eq-kind-number` | the event kind has another number (stage 5 pins the number: until then nothing says what it is) | test_events |

## Stage 4: focus navigation (193 mutants)

The pure state machine of UICanvas (`NavigateFocus`, `FirstFocusable`, `UpdateNavigation`), UIInput's candidates and consume-and-apply pass, `PublishNavigationInput`, `ResetNavigation`, `NavigationCapturesGameInput`, Input's hold on the game's keys and pad buttons while the ring shows and its six default bindings, UISystem's ring and focused skin, and the three places the focus is forgotten (a scene load, Play, Stop). Suites: test_uinav, test_input, test_uilayer, test_simdriver, test_replay, test_uiinput.

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s4-nf-origin-missing-returns-from` | a focus that is not among the candidates is handed back and not dropped | test_uinav |
| `s4-nf-centre-is-min` | the focused element is measured from its corner | test_uinav |
| `s4-nf-candidate-centre-is-min` | a candidate is measured by its corner | test_uinav |
| `s4-nf-up-sign` | Up goes down the screen | test_uinav |
| `s4-nf-down-sign` | Down goes up the screen | test_uinav |
| `s4-nf-left-sign` | Left goes right | test_uinav |
| `s4-nf-right-sign` | Right goes left | test_uinav |
| `s4-nf-up-aside-axis` | Up measures the sideways offset along the wrong axis | test_uinav |
| `s4-nf-down-aside-signed` | Down lets a candidate to the left count as a negative offset | test_uinav |
| `s4-nf-left-aside-axis` | Left measures the sideways offset along the wrong axis | test_uinav |
| `s4-nf-right-aside-signed` | Right lets a candidate above count as a negative offset | test_uinav |
| `s4-nf-ahead-not-strict` | a candidate level with the focus counts as ahead (Down reaches the button beside it) | test_uinav |
| `s4-nf-cost-no-aside` | only the distance along counts: the nearer row beats the straighter one | test_uinav |
| `s4-nf-cost-aside-weight-one` | the sideways offset counts once, not twice | test_uinav |
| `s4-nf-cost-aside-weight-three` | the sideways offset counts three times | test_uinav |
| `s4-nf-cost-aside-minus` | the sideways offset is a bonus | test_uinav |
| `s4-nf-beats-tie-takes-later` | two that tie on cost and offset: the later wins | test_uinav |
| `s4-nf-beats-tie-larger-aside` | two that tie on cost: the one farther to the side wins | test_uinav |
| `s4-nf-beats-cost-inverted` | the farthest candidate wins | test_uinav |
| `s4-nf-beats-first-always` | the empty choice is compared like a real one (a cost of 0 and an aside of 0) | test_uinav |
| `s4-nf-behind-nearest` | a wrap lands on the NEAREST element behind, not the farthest | test_uinav |
| `s4-nf-behind-no-aside` | a wrap ignores the sideways offset | test_uinav |
| `s4-nf-behind-aside-wrong-sign` | a wrap prefers the one farther to the side | test_uinav |
| `s4-nf-behind-not-strict` | a candidate level with the focus is a wrap target | test_uinav |
| `s4-nf-wrap-always` | wrap is on whatever the setting says | test_uinav |
| `s4-nf-wrap-never` | wrap never wraps | test_uinav |
| `s4-nf-wrap-before-ahead` | with wrap on the farthest behind wins over a neighbour ahead | test_uinav |
| `s4-nf-nothing-returns-null` | at the edge the focus is lost | test_uinav |
| `s4-ff-lowest-y-gt` | the first focus is the lowest on the screen | test_uinav |
| `s4-ff-tie-x-gt` | in a row the first focus is the rightmost | test_uinav |
| `s4-ff-tie-x-le` | two at one corner: the later is first | test_uinav |
| `s4-ff-no-row-tie` | a row is not split by x | test_uinav |
| `s4-ff-tie-y-always` | the x alone decides when the row differs | test_uinav |
| `s4-un-disabled-not-cleared` | a disabled navigation still moves focus | test_uinav |
| `s4-un-lowest-layer` | the lowest layer is the active one: a menu under a dialog is the one navigated | test_uinav |
| `s4-un-active-all-below` | a layer below the dialog is navigable through it | test_uinav |
| `s4-un-focus-found-in-all` | a focus on a lower layer survives a dialog opening | test_uinav |
| `s4-un-gone-keeps-state` | a focus that is no longer a candidate stays | test_uinav |
| `s4-un-gone-keeps-ring` | a focus that went away leaves its ring flag set | test_uinav |
| `s4-un-pressed-no-accept` | an accept does not count as navigation input | test_uinav |
| `s4-un-pressed-no-up` | an up press does not count as navigation input | test_uinav |
| `s4-un-pressed-no-down` | a down press does not count as navigation input | test_uinav |
| `s4-un-pressed-no-left` | a left press does not count as navigation input | test_uinav |
| `s4-un-pressed-no-right` | a right press does not count as navigation input | test_uinav |
| `s4-un-pointer-keeps-ring` | the pointer moving does not put the ring away | test_uinav |
| `s4-un-pointer-drops-focus` | the pointer moving forgets the focus and not only the ring | test_uinav |
| `s4-un-pointer-beats-press` | the pointer moving in the same frame as a press hides the ring the press would show | test_uinav |
| `s4-un-empty-active-continues` | a press with nothing to focus shows a ring on nothing | test_uinav |
| `s4-un-first-focus-no-ring` | the press that finds the first focus shows no ring | test_uinav |
| `s4-un-first-focus-from-all` | the first focus is picked from every layer, not the active one | test_uinav |
| `s4-un-reveal-acts` | the press that shows a hidden ring also acts | test_uinav |
| `s4-un-reveal-no-ring` | a press while the ring is hidden does not show it | test_uinav |
| `s4-un-horizontal-flag-inverted` | a vertical slider steps with left and right | test_uinav |
| `s4-un-vertical-flag-inverted` | a horizontal slider steps with up and down | test_uinav |
| `s4-un-slider-kind-ignored` | a horizontal button steps left and right | test_uinav |
| `s4-un-vslider-kind-ignored` | a vertical-flagged element that is not a slider steps | test_uinav |
| `s4-un-up-step-sign` | Up lowers a vertical slider | test_uinav |
| `s4-un-down-step-sign` | Down raises a vertical slider | test_uinav |
| `s4-un-left-step-sign` | Left raises a horizontal slider | test_uinav |
| `s4-un-right-step-sign` | Right lowers a horizontal slider | test_uinav |
| `s4-un-up-always-moves` | a vertical slider cannot be stepped with Up | test_uinav |
| `s4-un-left-always-moves` | a horizontal slider cannot be stepped with Left | test_uinav |
| `s4-un-right-always-steps` | a button steps with Right | test_uinav |
| `s4-un-down-always-steps` | a button steps with Down | test_uinav |
| `s4-un-accept-beats-direction` | an accept pressed with a direction wins over it | test_uinav |
| `s4-un-down-beats-up` | down beats up when both arrive in a frame | test_uinav |
| `s4-un-accept-activates-slider` | an accept on a slider activates it | test_uinav |
| `s4-un-accept-never` | an accept activates nothing | test_uinav |
| `s4-un-wrap-ignored` | the wrap setting is ignored by the state machine | test_uinav |
| `s4-un-move-from-previous` | a move may land on a layer that is not the active one | test_uinav |
| `s4-cc-button-invisible` | an invisible button can be focused | test_uinav |
| `s4-cc-button-disabled` | a disabled button can be focused | test_uinav |
| `s4-cc-button-hidden` | a button in a hidden container can be focused | test_uinav |
| `s4-cc-button-clipped` | a button scrolled out of its list can be focused | test_uinav |
| `s4-cc-toggle-invisible` | an invisible toggle can be focused | test_uinav |
| `s4-cc-toggle-disabled` | a disabled toggle can be focused | test_uinav |
| `s4-cc-toggle-hidden` | a toggle in a hidden container can be focused | test_uinav |
| `s4-cc-toggle-clipped` | a clipped toggle can be focused | test_uinav |
| `s4-cc-slider-invisible` | an invisible slider can be focused | test_uinav |
| `s4-cc-slider-disabled` | a disabled slider can be focused | test_uinav |
| `s4-cc-slider-hidden` | a slider in a hidden container can be focused | test_uinav |
| `s4-cc-slider-clipped` | a clipped slider can be focused | test_uinav |
| `s4-cc-button-kind` | a button is a toggle to the navigation | **EQUIVALENT, not caught**: `UpdateNavigation` tells only a slider from everything else (a slider keeps its own left and right keys), so a button and a toggle are one kind to it |
| `s4-cc-toggle-kind` | a toggle is a button to the navigation (an accept sets clicked, not the value) | **EQUIVALENT, not caught**: the same: a toggle and a button are the same kind to `UpdateNavigation`, and the accept is applied by `UIInput` by what the entity has, not by the kind the candidate was labelled with |
| `s4-cc-slider-kind` | a slider is a toggle to the navigation | test_uinav |
| `s4-cc-slider-horizontal` | a vertical slider is steered like a horizontal one | test_uinav |
| `s4-cc-button-layer` | a button is always on layer 0 to the navigation | test_uinav |
| `s4-cc-toggle-layer` | a toggle is always on layer 0 to the navigation | test_uinav |
| `s4-cc-slider-layer` | a slider is always on layer 0 to the navigation | test_uinav |
| `s4-cc-button-scale` | a button is measured at scale 1 | test_uinav |
| `s4-cc-toggle-scale` | a toggle is measured at scale 1 | test_uinav |
| `s4-cc-slider-scale` | a slider is measured at scale 1 | test_uinav |
| `s4-uv-input-not-spent` | a press the pass did not use waits for the next frame | test_uinav |
| `s4-uv-disabled-held-stays` | turning navigation off leaves the last focus in the context | test_uinav |
| `s4-uv-typing-keeps-ring` | a field being typed in leaves the ring showing | test_uinav |
| `s4-uv-typing-drops-focus` | a field being typed in forgets the focus | test_uinav |
| `s4-uv-typing-ignored` | the keys of a field being typed in move the focus | test_uinav |
| `s4-uv-typing-when-disabled` | a disabled navigation keeps a focus while a field has the keyboard | test_uinav |
| `s4-uv-state-not-stored` | the state the pass computed is not kept | test_uinav |
| `s4-uv-state-not-made` | the first state is never stored | test_uinav |
| `s4-uv-click-no-flag` | an accept leaves no clicked flag for the frame | test_uinav |
| `s4-uv-click-no-latch` | an accept leaves no latch for the tick (ClicksThisTick, a recording, wasClicked) | test_uinav |
| `s4-uv-toggle-not-activated` | an accept on a toggle does nothing | test_uinav |
| `s4-uv-step-no-edge` | a step is not a change an observer hears | test_uinav |
| `s4-uv-step-direction` | a step always goes up | test_uinav |
| `s4-uv-step-zero` | a step ignores the slider's step | test_uinav |
| `s4-uv-not-run` | Update never runs the navigation | test_uinav |
| `s4-pn-off-leaves-input` | a frame that is not the game's leaves the last frame's press waiting | test_uinav |
| `s4-pn-active-ignored` | the editor's keys are published as navigation while it is editing | test_uinav |
| `s4-pn-enabled-ignored` | a disabled navigation still publishes (and binds the six actions) | test_uinav |
| `s4-pn-ensure-removed` | the six actions are never bound | test_uinav |
| `s4-pn-up-is-down` | up reads the down action | test_uinav |
| `s4-pn-down-is-up` | down reads the up action | test_uinav |
| `s4-pn-left-is-right` | left reads the right action | test_uinav |
| `s4-pn-right-is-left` | right reads the left action | test_uinav |
| `s4-pn-accept-is-cancel` | accept reads the cancel action | test_uinav |
| `s4-pn-cancel-is-accept` | cancel reads the accept action | test_uinav |
| `s4-pn-cancel-dropped` | cancel is never published | test_uinav |
| `s4-pn-pointer-no-delta-y` | a vertical mouse move is not the pointer in use | test_uinav |
| `s4-pn-pointer-no-delta-x` | a horizontal mouse move is not the pointer in use | test_uinav |
| `s4-pn-pointer-no-button` | a held mouse button is not the pointer in use | test_uinav |
| `s4-pn-pointer-locked-counts` | a locked pointer's camera delta puts the ring away | test_uinav |
| `s4-pn-pointer-locked-only` | only a locked pointer is the pointer in use | test_uinav |
| `s4-rn-state-kept` | a reset leaves the focus | test_uinav |
| `s4-rn-input-kept` | a reset leaves the press that was waiting | test_uinav |
| `s4-nc-enabled-ignored` | a disabled navigation holds the game's input | test_uinav |
| `s4-nc-capture-setting-ignored` | captureGameInput = false is not honoured | test_uinav |
| `s4-nc-ring-ignored` | the game's input is held while the ring is put away | test_uinav |
| `s4-nc-focus-null-ignored` | the game's input is held with nothing focused | **EQUIVALENT, not caught**: `registry.valid(entt::null)` is false, so the second test already refuses a null focus |
| `s4-nc-valid-ignored` | the game's input is held for a focus that was destroyed | test_uinav |
| `s4-nc-state-missing-held` | no state at all is dereferenced (answered false by the null check) | test_uinav |
| `s4-in-keys-not-held` | the arrow keys that move the focus also walk the player | test_input |
| `s4-in-keys-held-by-text-only` | text capture no longer holds the keys | test_input |
| `s4-in-pad-not-held` | the pad's D-pad and A that drive the focus also drive the game | test_input |
| `s4-in-pad-held-always` | text capture holds the pad's buttons (it never did) | test_input |
| `s4-in-exempt-removed` | the navigation's own actions are held by the navigation: it can never press | test_input |
| `s4-in-hold-inverted` | the game's input is held only while the ring is away | test_input |
| `s4-in-hold-never` | the game's input is never held | test_input |
| `s4-in-axis-keys-not-held` | the keyboard half of an axis walks the player under a menu | test_input |
| `s4-in-axis-held-by-nav-only` | a field being typed in no longer holds the keyboard half of an axis | test_input |
| `s4-in-capture-never-set` | the hold can never be turned on | test_input |
| `s4-in-capture-sticky` | the hold can never be turned off | test_input |
| `s4-in-capture-getter` | the hold cannot be read back | test_input |
| `s4-in-isnav-up` | UIUp is held like a game action | test_input |
| `s4-in-isnav-down` | UIDown is held like a game action | test_input |
| `s4-in-isnav-left` | UILeft is held like a game action | test_input |
| `s4-in-isnav-right` | UIRight is held like a game action | test_input |
| `s4-in-isnav-accept` | UIAccept is held like a game action | test_input |
| `s4-in-isnav-cancel` | UICancel is held like a game action | test_input |
| `s4-in-isnav-everything` | every action is exempt from the hold | test_input |
| `s4-in-ensure-clobbers` | a rebound navigation action is bound again over the game's choice | test_input |
| `s4-in-ensure-no-key` | the navigation actions have no key | test_input |
| `s4-in-ensure-no-pad` | the navigation actions have no pad button | test_input |
| `s4-in-ensure-up-key` | UIUp is on W | test_input |
| `s4-in-ensure-down-pad` | UIDown is on the D-pad's up | test_input |
| `s4-in-ensure-left-key` | UILeft is on the right arrow | test_input |
| `s4-in-ensure-right-pad` | UIRight is on the D-pad's left | test_input |
| `s4-in-ensure-accept-key` | UIAccept is on Space | test_input |
| `s4-in-ensure-accept-pad` | UIAccept is on the pad's B | test_input |
| `s4-in-ensure-cancel-key` | UICancel is on Backspace | test_input |
| `s4-in-ensure-cancel-pad` | UICancel is on the pad's A | test_input |
| `s4-ur-ring-hidden-drawn` | the ring and the focused picture show while the ring is put away | test_uilayer |
| `s4-ur-disabled-drawn` | the ring shows with navigation off | **EQUIVALENT, not caught**: `UpdateNavigation` with disabled settings returns the cleared state (`ringVisible` false), so the ring-side `enabled` test repeats a refusal already made; kept as defence in depth |
| `s4-ur-null-focus-valid` | a destroyed focus is drawn | **EQUIVALENT, not caught**: `registry.valid(entt::null)` is false: the null test and the validity test are one test |
| `s4-ur-skin-focus-false` | the focused picture is never chosen | test_uilayer |
| `s4-ur-skin-focus-any` | every button wears the focused picture while a ring shows | test_uilayer |
| `s4-ur-ring-on-every-layer` | the ring is drawn once on every layer | test_uilayer |
| `s4-ur-ring-thickness-zero-drawn` | a ring of no thickness is drawn | test_uilayer |
| `s4-ur-ring-padding-dropped-min` | the ring has no padding at the top left | test_uilayer |
| `s4-ur-ring-padding-dropped-max` | the ring has no padding at the bottom right | test_uilayer |
| `s4-ur-ring-padding-inward` | the ring is inside the element | test_uilayer |
| `s4-ur-ring-padding-unscaled` | the ring's padding does not scale with the UI | test_uilayer |
| `s4-ur-ring-thickness-unscaled` | the ring's thickness does not scale with the UI | test_uilayer |
| `s4-ur-ring-no-rounding` | the ring is square round a rounded button | test_uilayer |
| `s4-ur-ring-rounding-not-grown` | the ring's corners are not stood off with it | test_uilayer |
| `s4-ur-ring-rounding-always` | a square element gets a rounded ring | test_uilayer |
| `s4-ur-ring-not-clipped` | a ring is drawn over the list it is scrolled out of | test_uilayer |
| `s4-ur-ring-colour` | the ring ignores its colour | test_uilayer |
| `s4-ur-target-button-rounding` | a button's ring ignores its corner radius | test_uilayer |
| `s4-ur-target-button-rounding-unscaled` | a button's ring radius does not scale | test_uilayer |
| `s4-ur-target-clipped` | a clipped-away element's ring is drawn | **EQUIVALENT, not caught**: `UIInput::Update` drops the focus of an element that is clipped away before `ringedEntity` runs, so the ring-side test repeats a refusal already made (kept as defence in depth) |
| `s4-ur-target-hidden` | a hidden element's ring is drawn | **EQUIVALENT, not caught**: the same, for an element a hidden parent hides |
| `s4-ur-target-button-invisible` | an invisible button's ring is drawn | **EQUIVALENT, not caught**: the same, for a button whose `visible` is false |
| `s4-ur-target-toggle-invisible` | an invisible toggle's ring is drawn | **EQUIVALENT, not caught**: the same, for a toggle whose `visible` is false |
| `s4-ur-target-slider-invisible` | an invisible slider's ring is drawn | **EQUIVALENT, not caught**: the same, for a slider whose `visible` is false |
| `s4-ur-target-toggle-rounded` | a toggle's ring is rounded | test_uilayer |
| `s4-ur-target-slider-rounded` | a slider's ring is rounded | test_uilayer |
| `s4-ur-target-toggle-unplaced` | a toggle's ring is placed at scale 1 | test_uilayer |
| `s4-ur-target-slider-unplaced` | a slider's ring is placed at scale 1 | test_uilayer |
| `s4-rs-load-not-reset` | a scene load keeps a focus handle that may name something else now | test_simdriver |
| `s4-rs-play-not-reset` | Play starts with the editor's last focus | test_uinav |
| `s4-rs-stop-not-reset` | Stop leaves a focus that names something else | test_uinav |
| `s4-rs-app-capture-false` | the application never holds the game's input for the navigation | test_simdriver |

## Stage 5 and 6: the script widgets block (14.11, provisional) (59 mutants)

The eleven calls of `SupersonicScriptWidgets` in ScriptEngine.cpp, the six elements `ui->setVisible` learned to reach, the block's wiring in `MakeBlocks` and in the pass's context, the two constants of the header, and the sample plugin's `SettingsMenuScript`. Suites: test_scriptabi, test_scripts, test_uiinput, test_events.

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s5-ic-inverted` | isChecked reads the opposite | test_scriptabi |
| `s5-ic-any-toggle` | every toggle reads as checked | test_scriptabi |
| `s5-sc-latches` | a script is told of its own write one tick later | test_scriptabi |
| `s5-sc-inverted` | setChecked writes the opposite | test_scriptabi |
| `s5-sc-no-radio` | a radio group is not resolved by a script write | test_scriptabi |
| `s5-gv-fallback` | an element that is not a slider reads 1 | test_scriptabi |
| `s5-gv-min` | getValue reads the minimum | test_scriptabi |
| `s5-sv-latches` | a script is told of its own slider write | test_scriptabi |
| `s5-sv-raw` | setValue neither clamps nor snaps | test_scriptabi |
| `s5-wc-no-toggle` | a toggle never reports a change | test_scriptabi |
| `s5-wc-no-slider` | a slider never reports a change | test_scriptabi |
| `s5-wc-toggle-pending` | a toggle reports the frame latch and not the tick one | test_scriptabi |
| `s5-wc-slider-pending` | a slider reports the frame latch and not the tick one | test_scriptabi |
| `s5-se-no-button` | a button cannot be enabled or disabled | test_scriptabi |
| `s5-se-no-field` | a text field cannot be enabled or disabled | test_scriptabi |
| `s5-se-no-toggle` | a toggle cannot be enabled or disabled | test_scriptabi |
| `s5-se-no-slider` | a slider cannot be enabled or disabled | test_scriptabi |
| `s5-se-inverted` | setEnabled does the opposite | test_scriptabi |
| `s5-sf-zero-keeps` | the token 0 does not take the focus away | test_scriptabi |
| `s5-sf-refuses-button` | a button cannot be focused by a script | test_scriptabi |
| `s5-sf-refuses-toggle` | a toggle cannot be focused by a script | test_scriptabi |
| `s5-sf-refuses-slider` | a slider cannot be focused by a script | test_scriptabi |
| `s5-sf-accepts-anything` | a label or a text field can be focused | test_scriptabi |
| `s5-sf-shows-ring` | a script that focuses draws the ring for a player on a mouse | test_scriptabi |
| `s5-sf-no-state` | a game that never navigated cannot be given a focus | test_scriptabi |
| `s5-sn-inverted` | setNavigation does the opposite | test_scriptabi |
| `s5-sn-no-create` | a game with no settings cannot turn navigation on | test_scriptabi |
| `s5-sn-resets` | the game's wrap, capture and ring settings are lost | test_scriptabi |
| `s5-us-absent` | no settings reads 0 | test_scriptabi |
| `s5-us-no-finite` | a stored infinity or NaN reads as it is | test_scriptabi |
| `s5-us-no-positive` | a stored zero or negative factor reads as it is | test_scriptabi |
| `s5-sus-no-refusal` | a NaN or an infinity is written | test_scriptabi |
| `s5-sus-negative-kept` | a factor not above zero is stored as given | test_scriptabi |
| `s5-sus-no-create` | a game with no scale settings cannot set one | test_scriptabi |
| `s5-sus-resets` | the game's reference size and mode are lost | test_scriptabi |
| `s5-si-appends` | the path is appended to | test_scriptabi |
| `s5-si-empty-refused` | an empty path does not clear the image | test_scriptabi |
| `s5-vis-no-field` | a text field cannot be hidden by a script | test_scriptabi |
| `s5-vis-no-image` | an image cannot be hidden by a script | test_scriptabi |
| `s5-vis-no-shape` | a shape cannot be hidden by a script | test_scriptabi |
| `s5-vis-no-stack` | a stack cannot be hidden by a script | test_scriptabi |
| `s5-vis-no-toggle` | a toggle cannot be hidden by a script | test_scriptabi |
| `s5-vis-no-slider` | a slider cannot be hidden by a script | test_scriptabi |
| `s5-wire-ctx` | the pass hands a script no widgets block | test_scriptabi |
| `s5-wire-opaque` | the block has no registry to act on | test_scriptabi |
| `s5-wire-swap-read` | isChecked and wasChanged are each other's | test_scriptabi |
| `s5-wire-swap-write` | setChecked and setEnabled are each other's | test_scriptabi |
| `s5-hdr-event` | the event kind a plugin is told is not the engine's | the compiler: a `static_assert` of the header (the mutant does not build, which is the pin working) |
| `s5-hdr-minor` | the engine says it is 14.10 | test_scriptabi |
| `s5-sample-no-navigation` | the menu does not turn navigation on | test_scripts |
| `s5-sample-no-focus` | the menu does not focus its first widget | test_scripts |
| `s5-sample-mute-inverted` | muting enables the slider and unmuting disables it | test_scripts |
| `s5-sample-count-two` | a single edit is not counted | test_scripts |
| `s5-sample-scale-unused` | the scale slider does not set the scale | test_scripts |
| `s5-sample-volume-unkept` | a volume edit is counted and not kept | test_scripts |
| `s5-sample-mute-unkept` | a mute edit is not kept | test_scripts |
| `s5-sample-always-reads` | the volume is read on every tick and not on the ticks with an edit | test_scripts |
| `s5-sample-name` | the script is registered under another name | test_scripts |
| `s5-sample-initial-volume` | the starting volume is not read | test_scripts |

## The statement-deletion sweeps

After the mutants, every single-line statement the card ADDED to a source file was deleted, one at a time (`tools/sweep.py`: `git diff -U0 1ff6593` names the added lines; a comment, a preprocessor line, a `static_assert`, a `using`, a statement that spans lines and a line that is not a statement are skipped), the suites that cover the file were built and run, and the file was restored. A deletion that does not compile (`not a mutant`: a declaration the next line needs) is not counted, and a suite that runs past two minutes is a hang and is a kill. Two tiers: the first runs the cheap suites that cover the file; every survivor was run again against every suite that touches the file (`tier2.sh`), and what still lived was read: it got a case in the suites and a third run (the "killed after" table says which case), or an argument below. The first tier of `uc` and `in` named the wrong suites on purpose to be cheap (the navigation functions of `UICanvas.cpp` are test_uinav's, which the first tier of `uc` did not hold), which is why so many of its statements are "killed after". The raw rows of every run are in `results/sweeps/` (`TAG.tsv` the first tier, `TAGt2.tsv` the second, `TAGt3.tsv` the third), and `tools/tier2.sh` and `tools/tier3.sh` are what ran the later two; a row is `tag:line`, the verdict, the suites that failed, the deleted statement and the first failure line.

**Not swept, and why.** The inline statements of the headers (`Components.hpp`, `UICanvas.hpp`, `UIInput.hpp`, `Input.hpp`, `UISystem.hpp`, `ScriptEngine.hpp`, `EventQueue.hpp`) are declarations, default member values and two small inline helpers: a default is what the `s1-default-*` and `s2-*` mutants touch, and the one number in `EventQueue.hpp` is pinned three ways. `ScriptPluginApi.h` is a C header of declarations whose sizes and offsets `test_scriptabi` pins and whose version numbers `static_assert` pins (a mutant of it fails to build: `s5-hdr-event`). The three editor files (`EditorLayer.cpp` 4 statements, `InspectorPanel.cpp` 82, `SceneHierarchyPanel.cpp` 10) were not swept: the scratch tree is built with `SUPERSONIC_BUILD_EDITOR=OFF` and no suite constructs an Inspector, so a deleted statement there fails nothing that a machine can see; they are the handoff's V8. The statements that span lines were skipped by construction; the mutants cover the multi-line functions by other edits.

| Sweep | File | Suites of the first tier | Statements | Not a mutant (does not build) | Killed by the first tier | Killed after (wider suites, or a case written for it) | Alive |
|---|---|---|---|---|---|---|---|
| `se` | `src/core/ScriptEngine.cpp` | test_scriptabi, test_scripts | 69 | 26 | 29 | 10 | 4 |
| `ss` | `plugins/sample_scripts/SampleScripts.cpp` | test_scripts | 27 | 10 | 16 | 1 | 0 |
| `ir` | `src/core/InputRecording.cpp` | test_replay, test_uiinput | 60 | 22 | 37 | 0 | 1 |
| `ui` | `src/core/UIInput.cpp` | test_uiinput, test_uinav | 211 | 55 | 142 | 2 | 12 |
| `uc` | `src/core/UICanvas.cpp` | test_uiinput, test_uicanvas, test_uilayer | 141 | 45 | 55 | 36 | 5 |
| `cc` | `src/core/ComponentCodec.cpp` | test_serialize, test_uicanvas | 100 | 9 | 91 | 0 | 0 |
| `us` | `src/core/UISystem.cpp` | test_uilayer, test_uiinput, test_uinav | 126 | 54 | 55 | 8 | 9 |
| `ar` | `src/core/AssetRepointer.cpp` | test_assetdatabase, test_undo | 9 | 3 | 6 | 0 | 0 |
| `in` | `src/core/Input.cpp` | test_input, test_uiinput, test_uinav | 7 | 4 | 3 | 0 | 0 |
| `rs` | `src/core/RecordingSession.cpp` | test_replay, test_simdriver | 2 | 0 | 2 | 0 | 0 |
| `pm` | `src/core/PlayMode.cpp` | test_simdriver, test_uiinput, test_uinav | 2 | 0 | 2 | 0 | 0 |
| `sd` | `src/core/SimulationDriver.cpp` | test_simdriver, test_uiinput | 2 | 0 | 2 | 0 | 0 |
| `sa` | `src/core/SupersonicApp.cpp` | test_simdriver | 7 | 0 | 1 | 0 | 6 |
| **All** | | | **763** | **228** | **441** | **57** | **37** |

### Killed only after the first tier

| Statement | What killed it |
|---|---|
| `se:519` `if (entity == entt::null) return 0;` | a new case, `testTheWidgetsBlockToleratesAnOpaqueOfNull` (every call of the block handed a null `opaque`: a deleted guard dereferenced it) |
| `se:538` `if (entity == entt::null) return 0.0f;` | the same case |
| `se:556` `if (entity == entt::null) return 0;` | the same case |
| `se:568` `if (entity == entt::null) return;` | the same case |
| `se:580` `if (!registry) return;` | the same case |
| `se:602` `if (!registry) return;` | the same case |
| `se:607` `if (!settings) settings = &registry->ctx().emplace<UICanvas::UINavigationSettings>();` | the first tier's kill of this one was the timing test of `getWorldPosition` failing under load (see the finding at the end of this section), so it was run again: `setNavigation` with no settings in the context, which the script turned on, now segfaults (exit 139) in `test_scriptabi` and `test_scripts` |
| `se:613` `if (!registry) return 1.0f;` | the same case |
| `se:623` `if (!registry) return;` | the same case |
| `se:640` `if (auto* image = registry->try_get<UIImageComponent>(entity)) image->path = path;` | the same re-run: `setImage` copying the path fails `setImage copies the path` of `test_scriptabi` |
| `ss:601` `if (!ctx->widgets \|\| !ctx->lookup \|\| !ctx->data) return;` | a new case, `testTheSampleSettingsMenuDoesNothingWithAContextThatHasNoWidgets` (the registered script called with a context an engine older than 14.11 would give it: a segmentation fault without the guard) |
| `ui:586` `if (!entries[index].checked) return false;` | a new case: unchecking a radio that is not checked changes nothing and says so (the return value was the only thing the deletion moved) |
| `ui:772` `slider.changedThisTick = false;` | a new case: a slider the replayed tick does not name hears no change, whatever the live pointer latched for it (the toggle twin was held; the slider's was not) |
| `uc:650` `case UINavDirection::Up:    return {-displacement.y, std::fabs(displacement.x)};` | the wider suites |
| `uc:651` `case UINavDirection::Down:  return {displacement.y, std::fabs(displacement.x)};` | the wider suites |
| `uc:652` `case UINavDirection::Left:  return {-displacement.x, std::fabs(displacement.y)};` | the wider suites |
| `uc:653` `case UINavDirection::Right: return {displacement.x, std::fabs(displacement.y)};` | the wider suites |
| `uc:665` `if (entity == entt::null) return true;` | the wider suites |
| `uc:666` `if (otherCost != cost) return otherCost < cost;` | the wider suites |
| `uc:667` `return otherAside < aside;` | the wider suites |
| `uc:678` `origin = &candidate;` | the wider suites |
| `uc:679` `break;` | a new case, `testAnEntityListedTwiceIsTakenAtItsFirstListing` (an entity that holds two widget components is a candidate twice: the walk is from its first listing) |
| `uc:682` `if (origin == nullptr) return entt::null;` | the wider suites |
| `uc:692` `if (ahead.beats(cost, offset.aside)) ahead = Choice{candidate.entity, cost, offset.aside};` | the wider suites |
| `uc:695` `if (behind.beats(cost, offset.aside)) behind = Choice{candidate.entity, cost, offset.aside};` | the wider suites |
| `uc:698` `if (ahead.entity != entt::null) return ahead.entity;` | the wider suites |
| `uc:699` `if (wrap && behind.entity != entt::null) return behind.entity;` | the wider suites |
| `uc:700` `return from;` | the wider suites |
| `uc:708` `best = &candidate;` | the wider suites |
| `uc:711` `return best != nullptr ? best->entity : entt::null;` | the wider suites |
| `uc:723` `if (!any \|\| candidate.layer > top) top = candidate.layer;` | the wider suites |
| `uc:724` `any = true;` | the wider suites |
| `uc:735` `break;` | the same case (an accept reads the first listing's kind) |
| `uc:745` `if (input.pointerMoved) result.state.ringVisible = false;` | the wider suites |
| `uc:748` `if (active.empty()) return result;` | the wider suites |
| `uc:751` `result.state.focused = FirstFocusable(active);` | the wider suites |
| `uc:752` `result.state.ringVisible = true;` | the wider suites |
| `uc:753` `return result;` | the wider suites |
| `uc:756` `result.state.ringVisible = true;` | the wider suites |
| `uc:757` `return result;` | the wider suites |
| `uc:764` `result.state.focused = NavigateFocus(active, focused->entity, direction, settings.wrap);` | the wider suites |
| `uc:767` `result.stepped = focused->entity;` | the wider suites |
| `uc:768` `result.stepDirection = direction;` | the wider suites |
| `uc:771` `if (verticalSlider) step(1); else move(UINavDirection::Up);` | the wider suites |
| `uc:773` `if (verticalSlider) step(-1); else move(UINavDirection::Down);` | the wider suites |
| `uc:775` `if (horizontalSlider) step(-1); else move(UINavDirection::Left);` | the wider suites |
| `uc:777` `if (horizontalSlider) step(1); else move(UINavDirection::Right);` | the wider suites |
| `uc:779` `result.activated = focused->entity;` | the wider suites |
| `uc:781` `return result;` | the wider suites |
| `us:442` `if (!toggle->visible) return false;` | the wider suites |
| `us:443` `out = toggle->size;` | the wider suites |
| `us:444` `return true;` | the wider suites |
| `us:447` `if (!slider->visible) return false;` | the wider suites |
| `us:448` `out = slider->size;` | the wider suites |
| `us:449` `return true;` | the wider suites |
| `us:899` `const ClipScope clip(draw, stacked, entity);` | a new case, `testAToggleAndASliderPartlyOutsideAClippingPanelAreCutAtItsEdge` (a toggle and a slider that cross their container's edge: nothing of them is counted below it with the clip scope, and the box reaches its own bottom without) |
| `us:947` `const ClipScope clip(draw, stacked, entity);` | the same case (the slider half) |

### What stayed alive, and why each is equivalent

| Statement | Why no observable behaviour changes |
|---|---|
| `se:528` `if (entity == entt::null) return;` | the null-entity return of `setChecked`: with a null `opaque` the function would go on with a null registry, but `UIInput::SetToggleChecked` tests `entity == entt::null` before it touches the registry and returns false (the same as `ui:611`), so nothing is read or written; a reference made from a null pointer is undefined behaviour in the language, and no build here shows a difference |
| `se:547` `if (entity == entt::null) return;` | with the guard gone, `UIInput::SetSliderValue` is handed a reference made from a null `opaque` and returns at its own first test (`entity == entt::null`) before reading it: no observable difference, and not something a test can tell apart (a null reference is undefined by the letter and is never read) |
| `se:585` `return;` | the token 0 clears the focus and returns; without the `return` the next lines turn the token 0 into `entt::null` (`ScriptEngine::EntityOf`) and return at once: the same state |
| `se:589` `if (entity == entt::null) return;` | `registry->all_of<...>` of a null entity answers false for each of the three kinds, so the next test returns at once: the same refusal one line later |
| `ir:1036` `tick.uiValues.reserve(widgets.size());` | a `reserve` on a vector that is filled right after: it changes an allocation and nothing a reader can see |
| `ui:412` `continue;` | a hidden or clipped toggle: without the `continue` the pass goes on with a pointer that cannot be active for it (the topmost walk never lists a hidden or clipped element), and `UpdateButton` clears the same two flags the branch cleared |
| `ui:437` `slider.grabOffset = 0.0f;` | a hidden or clipped slider: `grabOffset` is read only while `dragging`, and every press that starts a drag writes it again (`UpdateSlider`), so a stale offset is never read |
| `ui:438` `continue;` | the slider twin of `ui:412`: `dragging` was just set false and the topmost walk never lists the slider, so the pointer is inactive for it and `UpdateSlider` returns the cleared state |
| `ui:530` `return;` | the early out of `ResolvePointerOwner` for a scene with nothing that can own the pointer: without the `return` the function goes on over no elements and writes the same cleared state (`pressedOnUI` and `pressPending` are already false from the lines above); the early out is the cost saving the card asked for, and the "no layout is computed" half is held by the scene of labels in `test_uilayer` |
| `ui:581` `if (!found) return false;` | the `!found` return of the radio writer: every caller has just proved the entity is a toggle (`ActivateToggle`, `SetToggleChecked`), so it cannot be reached (the same reasoning as `s2-in-apply-unknown-entity-true`) |
| `ui:611` `if (entity == entt::null \|\| !registry.valid(entity)) return false;` | `ActivateToggle` of a null or destroyed entity: `registry.try_get` of one answers null for every kind, so the next test returns false at once; the validity test is a belt |
| `ui:620` `if (entity == entt::null \|\| !registry.valid(entity) \|\| !registry.all_of<UIToggleComponent>(entity)) ` | the same for `SetToggleChecked`: `all_of` of a null or destroyed entity is false |
| `ui:625` `if (entity == entt::null \|\| !registry.valid(entity)) return false;` | the same for `SetSliderValue`: `try_get` of a null or destroyed entity is null |
| `ui:733` `value.slider = false;` | `UiValue::slider` is `false` by default, so writing it again for a toggle writes what is there |
| `ui:767` `break;` | the `break` after a toggle took its entry: the reader refuses a widget named twice in one tick, so the loop never meets a second entry of that name (the same as `s3-rv-toggle-no-break`) |
| `ui:779` `break;` | the same for a slider |
| `ui:792` `event.value[1] = 0.0f;` | `Event::value[1]` is zero by default, so writing the 0 that means "a toggle" again writes what is there (the slider's 1 is held) |
| `uc:353` `if (!(amount > 0.0f)) amount = 0.0f;` | `amount` cannot be NaN or negative: `spanOf` returns a finite span of zero or more and a step is used only when it is finite and above zero, so the clamp changes nothing it can be handed |
| `uc:389` `state.grabOffset = 0.0f;` | `state` is a fresh copy whose `grabOffset` is already zero when a press lands on the track (the same as `s2-update-track-keeps-offset`) |
| `uc:655` `return {};` | the `return {}` after a `switch` that returns for every enumerator of `UINavDirection`: it is the line that keeps the compiler from warning of a missing return, and no value reaches it |
| `uc:674` `if (from == entt::null) return entt::null;` | a null `from` is not among the candidates (no candidate is null), so the origin search finds nothing and returns null on the next test |
| `uc:688` `if (candidate.entity == from) continue;` | skipping the origin itself in the scan: its offset is (0, 0), which is neither ahead nor behind, so it was never chosen (a duplicate of the origin is skipped by the same test and the answer is `from` either way) |
| `us:111` `if (state->focused == entt::null \|\| !registry.valid(state->focused)) return entt::null;` | the null-or-stale guard of `ringedEntity` (the same as `s4-ur-null-focus-valid`): without it a null or destroyed focus is handed on, and `ringTargetOf` answers false for it (a null or destroyed entity is in no hidden or clipped set and `try_get` of it is null for each kind), so no ring is drawn either way |
| `us:119` `if (stacked.Hidden(entity) \|\| stacked.Clipped(entity)) return false;` | the hidden-or-clipped test of `ringTargetOf` (the same as `s4-ur-target-hidden` and `s4-ur-target-clipped`): `UIInput::Update` clears a focus that is hidden or clipped away before the pass draws, so the ring is never asked for such an element |
| `us:121` `if (!button->visible) return false;` | a focused button that is not visible (the same as `s4-ur-button-invisible`): the focus was dropped in the same frame by `UIInput::Update` |
| `us:127` `if (!toggle->visible) return false;` | the same for a toggle (`s4-ur-toggle-invisible`) |
| `us:129` `rounding = 0.0f;` | `rounding` is handed in as 0.0 by the one caller, so writing 0.0 for a toggle writes what is there |
| `us:133` `if (!slider->visible) return false;` | the same for a slider (`s4-ur-slider-invisible`) |
| `us:135` `rounding = 0.0f;` | the same as `us:129`, for a slider |
| `us:138` `return false;` | the final `return false` of `ringTargetOf` for an element that is none of button, toggle and slider: only those three can be focused, so no entity reaches it; the line keeps the compiler from warning of a missing return |
| `us:186` `case UICanvas::SkinState::Normal:   break;` | the `Normal` case of the skin picker's `switch`: `own` starts as the normal picture, so the case that breaks with it unchanged is what falling out of the switch does anyway |

### What stayed alive and is NOT equivalent: held by no suite, and by a step of the local handoff

| Statement | Why no suite can hold it, and what does |
|---|---|
| `sa:2030` `if (!path->empty()) m_assetWatcher.Watch(*path);` | the registration of a button skin's five pictures with the asset watcher, inside `SupersonicApp::Run`'s windowed loop. No suite runs that loop (`test_simdriver` reads its source text and runs the tick and frame phases, not the watch pass), and nothing in a suite edits a PNG while a game runs and reads the HUD after. The `empty()` guard in front of each call is equivalent (`AssetWatcher::Watch` returns at once for an empty path), the call is not. Held by the hot-reload paragraph of V3 in the local handoff |
| `sa:2034` `if (!toggle.onImage.empty()) m_assetWatcher.Watch(toggle.onImage);` | the same, for a toggle's on picture (V3, hot reload) |
| `sa:2035` `if (!toggle.offImage.empty()) m_assetWatcher.Watch(toggle.offImage);` | the same, for a toggle's off picture (V3, hot reload) |
| `sa:2038` `if (!slider.trackImage.empty()) m_assetWatcher.Watch(slider.trackImage);` | the same, for a slider's track picture (V3, hot reload) |
| `sa:2039` `if (!slider.fillImage.empty()) m_assetWatcher.Watch(slider.fillImage);` | the same, for a slider's fill picture (V3, hot reload) |
| `sa:2040` `if (!slider.handleImage.empty()) m_assetWatcher.Watch(slider.handleImage);` | the same, for a slider's handle picture (V3, hot reload) |

**A finding that is not S14's: a timing test of S4's fails under load.** `testWorldPositionCostsTheDepthOfTheHierarchyAndNotItsSquare` (`tests/test_scriptabi.cpp`, S4's `826db61`) compares two wall-clock times, a call at 8,000 deep and one at 32,000 deep, and fails when the second is nine times the first (about four is linear, sixteen quadratic). On this box, with two sweeps and another lane's build running (load average 7), it read 9.0 to 12.5 on runs in which nothing near it had changed, and seven statements of the first tier were counted as killed by nothing but that message (`se:528`, `se:607`, `se:640`, `us:119`, `us:127`, `us:138`, `us:186`). The sweep tool was changed to say a suite whose only failure is that case did not kill (`tools/sweep.py`), the seven were run again, and the table above is the result: `se:607` and `se:640` are killed for real (the first by a segmentation fault), the other five are equivalent and are argued. **None of the 559 mutants was affected** (no first failure of them is that message). The test itself was not changed: it is not S14's and its threshold is a tolerance, so that is the owner's to decide; a gate run on a busy machine can fail on it with nothing wrong, and the same run on a quiet one passes. A form that does not read a clock (counting the steps the walk takes, say) would not have this property.

## The review pass (13 December 2026): 63 mutants and 48 swept statements

The review of the card found, among others, six defects of the code and tests above; each was fixed with a failing case first, and this section is the same treatment of what the fixes added. `tools/mutants6.py` holds 63 mutants (run in `/tmp/w2-mut-s14r`, a scratch worktree at `8f7c7e9`, the engine and the suites, `SUPERSONIC_BUILD_EDITOR=OFF`, `SUPERSONIC_BUILD_SCRIPT_PLUGIN=ON`, `SUPERSONIC_WERROR=ON`, Release, GCC 13.3, with the unmutated tree passing all eight suites first); `results/review.tsv` is the merged table (three runs: the first, one that re-ran six repaired or new mutants, and one that re-ran every `s6-ir-*` and `s6-ih-*` against the safer test_replay cases of `c53df36`; a later result supersedes an earlier one), `patches/s6-*.patch` holds the mutation alone for each. The logs are in `/home/user/w2-evidence/S14/review/` (`mutants6*.tsv`, `mutants6*/`, `sweeps/`).

**63 mutants: 57 killed by a suite, 2 killed by the compiler, 4 alive, every one of them equivalent with the reason below.**

| Group | Fix it holds | Mutants | Killed by a suite | By the compiler | Alive |
|---|---|---|---|---|---|
| `ev`: the order of `UI_VALUE_CHANGED` events | F1, `210821f` | 10 | 10 | 0 | 0 |
| `fold`: the press fold of the first tick | F23, `0531de0` | 2 | 2 | 0 | 0 |
| `rv`: a replayed tick reads the recorded level, edge or not | F24, `7dd96f4` | 2 | 2 | 0 | 0 |
| `ir`: the widget-level budget of `InputRecording::Parse` | F5, `5baa258` and `c53df36` | 17 | 17 | 0 | 0 |
| `ih`: the budget's default, in the header | F5 | 2 | 0 | 2 | 0 |
| `pm`: `PlayMode` gives the navigation and scale settings back | F6, `1065a6f` | 11 | 9 | 0 | 2 |
| `uc` and `ui`: a held slider drag reads the pointer only when it moved | F3, `8f7c7e9` | 11 | 9 | 0 | 2 |
| `sa`: the six hot-reload watches (held by a source-text case) | F18, `6947e76` | 8 | 8 | 0 | 0 |
| **All** | | **63** | **57** | **2** | **4** |

What each group breaks, and what caught it:

| Mutant | What it breaks | Caught by |
|---|---|---|
| `s6-ev-no-sort` | the events are emitted in the order EnTT holds the components, so what a full queue keeps depends on how the world was built | test_uiinput, `testTheEventsOfAKindAreOrderedByTheirKeysAndNotByTheirPlaceInTheRegistry` and the cap case |
| `s6-ev-sliders-first`, `s6-ev-kind-ignored`, `s6-ev-slider-flag-false`, `s6-ev-toggle-flag-true` | sliders before toggles, kinds interleaved by key, a slider sorted as a toggle, a toggle sorted as a slider | test_uiinput (the ordering and cap cases) |
| `s6-ev-key-descending`, `s6-ev-emit-reversed` | the highest keys first, so a full queue keeps the highest; the order reversed after the sort | test_uiinput |
| `s6-ev-slider-key-is-index`, `s6-ev-toggle-key-is-index` | a widget ordered by its registry index and not by its key. The first SURVIVED while the cap case numbered ids in creation order (index and key then agree), which is why the case with ids assigned in REVERSE creation order was written | test_uiinput, the reverse-order case |
| `s6-ev-toggle-unchanged-emitted` | a toggle that did not change is emitted | test_uiinput |
| `s6-fold-restored-after-first-tick`, `s6-fold-latch-kept` | the press fold ends after the first tick of a frame; the fold is kept into the next frame | test_uiinput, `testTheFoldOfAPressLastsTheRestOfTheFramesTicksAndNotTheNextFrame` |
| `s6-rv-toggle-edge-only`, `s6-rv-slider-edge-only` | a replayed tick hands a script the recorded level only on the tick of its edge | test_scriptabi, `testAScriptReadsTheRecordedLevelOnEveryReplayedTickWhateverTheLivePointerDid` |
| `s6-ir-*` (17) | the budget compared with `>=` or with a one-higher limit, an argument ignored, the sum assigned and not added, a span of one tick or from zero, the last line given one tick, the next line ignored, a count of zero or of the written levels only, a tombstone or a write not kept, a write's bits zero, a tombstone read as a write and a write as a tombstone, writes not applied, and `s6-ir-map-copy-per-line` (a whole copy of the widget map made for every pending line, which is the F5 defect again) | test_replay and test_uiinput; the map copy by `testTheLinesBeforeTheBudgetIsCheckedHoldNoMoreThanTheFileSaid`'s peak-size check (growth under 200 MB over 8,000 lines under 2,000 widgets) |
| `s6-ih-budget-small`, `s6-ih-budget-huge` | the default of `kMaxWidgetLevels` made smaller or huge | the COMPILER: test_replay `static_assert`s the budget's edge (`2000 * 4194304 > kMaxWidgetLevels`, and the 300 and 311 widget edge), so the mutant does not build. A test that cannot compile is the strongest kill and is recorded as `BUILD-ERROR` in the table |
| `s6-pm-nav-not-saved`, `s6-pm-scale-not-saved`, `s6-pm-nav-not-restored`, `s6-pm-scale-not-restored`, `s6-pm-nav-absent-kept`, `s6-pm-scale-absent-kept`, `s6-pm-nav-swapped-for-scale`, `s6-pm-scale-default-on-restore`, `s6-pm-saved-after-reset-of-state` | `PlayMode::Play` does not save a setting, `Stop` does not give it back, a setting that was absent before Play is kept after Stop, the two are swapped, the default is restored for the saved scale, or the save is made after the state was reset | test_scriptabi, the Play/Stop cases of `1065a6f` ("Stop gives back the navigation settings the game had before Play", "Stop leaves no navigation and no scale settings where the game had none") |
| `s6-uc-always-read`, `s6-uc-never-read`, `s6-uc-x-only`, `s6-uc-y-only`, `s6-uc-last-not-stored`, `s6-uc-press-guarded`, `s6-uc-compare-previous-value`, `s6-ui-last-not-carried-in`, `s6-ui-last-not-stored-back` | a held drag always or never reads the pointer, reads it on a change of x only or y only, forgets the last position, guards the press, compares the value and not the position, or loses `lastPointer` between `UIInput` and `UpdateSlider` | test_uicanvas, `testAHeldDragReadsThePointerOnlyWhenItMoved`, and test_uiinput, `testASliderThatSetsTheUiScaleDoesNotChaseAStillPointer` (the 143 of 559 stationary pixels of the reproduction) |
| `s6-sa-watch-*` (8) | one of the six `m_assetWatcher.Watch` statements of a skin, a toggle and a slider removed, or pointed at another picture | test_simdriver, the source-text case (`kSourceTextChecks` 251 to 277) |

### What stayed alive, and why each is equivalent

| Mutant | Why no observable behaviour changes |
|---|---|
| `s6-pm-nav-not-reset`, `s6-pm-scale-not-reset` | `Stop` does not clear its saved copy of the setting after it gives it back. `Stop` sets `m_state = Edit` BEFORE it restores, so a second `Stop` returns at its first test and never reads the copy, and `Play` writes both optionals before any read, so a stale copy is never read either |
| `s6-uc-last-stored-on-read-only` | `UpdateSlider` stores `lastPointer` only on the frames that read the pointer, not on every frame. A frame that did not read has `pointer.position == lastPointer` already (that is what "did not read" means), so the store writes what is there, and a press always reads |
| `s6-ui-last-not-reset-hidden` | `UIInput` does not zero `lastPointer` when a slider is hidden or clipped. `lastPointer` is read only by a held drag, and a press (which starts every drag) always rewrites it, so a stale position from before the hiding is never read |

**These four, and two of the sweep's, rest on one fact of `UISystem::Render`**: it calls `UIInput::Update` itself (`src/core/UISystem.cpp:659`) right before `ringedEntity`, so the per-frame state is fresh when the ring and the pictures are drawn. The `s4-ur-*` and `us:111` to `us:138` survivors above are equivalent for the same reason; an edit that removed that call would make them observable, and is not what any of these mutants does.

### The statement sweep of the lines the pass added (base `168ce85`)

`tools/sweep.py` with `SWEEP_BASE=168ce85` and no line range deletes each statement ADDED since the base, one at a time, in the file it is in, and runs the suites that can see it (`results/sweeps/review-ui.tsv`, `review-ir.tsv`, `review-pm.tsv` and `review-uc.tsv`).

| File | Candidates | Killed | Alive | Not a mutant (does not build) | Suites |
|---|---|---|---|---|---|
| `src/core/UIInput.cpp` | 22 | 10 | 2 | 10 | test_uiinput, test_uinav |
| `src/core/InputRecording.cpp` | 13 | 4 | 0 | 9 | test_replay, test_uiinput |
| `src/core/PlayMode.cpp` | 10 | 2 | 2 | 6 | test_scriptabi, test_uinav, test_simdriver |
| `src/core/UICanvas.cpp` | 3 | 2 | 0 | 1 | test_uicanvas, test_uiinput |
| **All** | **48** | **18** | **4** | **26** | |

| Statement | Why no observable behaviour changes |
|---|---|
| `ui:438` `slider.lastPointer = glm::vec2(0.0f);` | the hidden-or-clipped branch's reset: the same as `s6-ui-last-not-reset-hidden` above |
| `ui:804` `one.event.value[1] = 0.0f;` | `Event::value[1]` is zero by default, so writing the 0 that means "a toggle" writes what is there (the slider's 1 is held; the same as the old `ui:792`) |
| `pm:92` `m_navigationBefore.reset();`, `pm:93` `m_scaleBefore.reset();` | the same as `s6-pm-nav-not-reset` and `s6-pm-scale-not-reset` above |

**A mutation run found a defect of the tests, and it is worth keeping on record.** The first run of the `s6-ir-*` mutants ended with the kernel's OOM kill (exit 137), not with a verdict: the hostile case of test_replay as `5baa258` wrote it parsed 2,000 widgets over four million ticks with the DEFAULT budget, and a mutant that let the budget through made the test itself allocate until the process died. The case was changed (`c53df36`) to take an explicit small budget (2,000 widgets over 5,000 ticks, budget `1 << 20`), with a `static_assert` that the default would have refused the hostile numbers, and the peak-size check was added for the map-copy mutant. The mutants were then run again against the safer cases and are all killed.

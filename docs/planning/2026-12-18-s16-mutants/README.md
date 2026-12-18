# S16 mutants: what each one breaks, and which gate caught it

Two passes over the 2D camera rig (card [S16](../2026-11-27-plan/cards/S16.md)): sixteen hand mutants of the places where a defect would do the most harm (each a patch in this folder), and a
one-statement-at-a-time sweep of every function whose bits a replay or the state hash depends on (189 statements). Both ran in a scratch worktree of the S16 tree
(`/tmp/w3-mut-s16`, a detached checkout with the suites' own build, `SUPERSONIC_WERROR` off so that a mutant that leaves a variable unused still builds, removed afterwards),
with the scripts in [tools/](tools/) and their output in [results/](results/). The same two scripts are in git because they are short; they edit the working tree in place and need a clean
`src/` and `tests/`, and their paths are the cloud box's.

A mutant is **killed** when a suite the pass runs fails on an assertion and **survived** when all of them pass. The suites run after each hand mutant are `test_camera2d`, `test_camerarig`,
`test_scriptabi`, `test_scripts`, `test_simdriver`, `test_serialize` and `test_undo`. The statement sweep runs in two rings: the suite that owns the function first, and when that passes the other six.
One more gate that no suite can be: the replay pin of `CameraFollowDemo` in `tools/check.sh` (`PIN_CAMERAFOLLOWDEMO`), used for the one statement a suite cannot hold (below).

Every number below is the final tree's unless a row says it is the first run's.

## The sixteen hand mutants

Patches against the S16 tree after step 6 (`git apply` the one you want from the repository root, build the suites above, run them, `git checkout -- src` to undo).
Killed means by the suite named; **first run** is what the suites as first written said, **final** is the run of the same patches against the final tests (`results/mutants-run-final.log`; the first-run lines are `results/mutants-run-1.log` and `-2.log`). Three rows differ in what they say, and those three are the findings below; M02 is also seen by `test_simdriver` since its new case holds the world-time gate.

| Mutant | What it breaks | First run | Final |
|---|---|---|---|
| `s16-m01-follow-reads-the-cameras-aspect` | the bounds read `CameraComponent::aspect` (which the UI rewrites after the ticks) and not the recorded `ViewportInfo` | killed, test_camera2d | killed, test_camera2d |
| `s16-m02-follow-outside-the-world-time-gate` | the follow runs on a held tick (the camera moves while the world is held) | killed, test_camera2d | killed, test_camera2d, test_simdriver |
| `s16-m03-hash-leaves-the-trauma-out` | the state hash's rig block does not fold the trauma | killed, test_camera2d | killed, test_camera2d |
| `s16-m04-snap-before-shake` | the render copy snaps to the pixel grid and then shakes (the shake breaks the grid) | killed, test_camera2d | killed, test_camera2d |
| `s16-m05-restore-parallax-puts-nothing-back` | the layers stay shifted after the frame | killed, test_camera2d | killed, test_camera2d |
| `s16-m06-codec-reads-dead-zone-from-offset` | `DeadZone` is read from the `Offset` key | killed, test_camerarig, test_serialize, test_undo | killed, test_camerarig, test_serialize, test_undo |
| `s16-m07-token-zero-is-the-first-camera` | script token 0 is the first camera and not the primary one | killed, test_scriptabi | killed, test_scriptabi |
| `s16-m08-stale-target-token-clears` | a stale non-zero target token clears the target instead of changing nothing | killed, test_scriptabi | killed, test_scriptabi |
| `s16-m09-context-has-no-camera-block` | `ScriptEngine` hands the context no camera block | killed, test_scriptabi, test_scripts | killed, test_scriptabi, test_scripts |
| `s16-m10-cut-keeps-the-velocity` | `Cut` leaves the velocity where it was | killed, **test_scriptabi only** | killed, test_camera2d, test_scriptabi |
| `s16-m11-bounds-at-the-previous-zoom` | the walls are taken at the zoom of the PREVIOUS tick | killed, test_camera2d | killed, test_camera2d |
| `s16-m12-picking-camera-always-shakes` | `PickingCamera` ignores `shakeAffectsPicking` | killed, test_camera2d | killed, test_camera2d |
| `s16-m13-parented-camera-is-mirrored` | a parented rig camera is mirrored into its local transform too | killed, test_camera2d | killed, test_camera2d |
| `s16-m14-dead-zone-about-the-whole-position` | the dead zone is taken about the camera WITH its look-ahead | **survived every suite** | killed, test_camera2d |
| `s16-m15-follow-before-the-commands` | the rig runs before the scripts' queued commands | **survived every suite** | killed, test_simdriver |
| `s16-m16-codec-forgets-the-target` | the codec does not write `Target` | killed, test_camerarig, test_serialize, test_undo | killed, test_camerarig, test_serialize, test_undo |

Three of the sixteen needed a second try that is not a finding in the code:
the first M11 read the walls' view height from `camera.orthoHeight`, which is the same number as `follow.zoom` at that point, so it was an EQUIVALENT mutant (it survived, correctly), and
is replaced in the table by one that keeps the previous tick's zoom in a variable of its own; the first M12 did not compile (`(void)rig` out of scope) and M13's old text matched twice, so it was given
a line of context. None of that touched the tree under test.

### What the three findings were

A mutant that every gate misses is a missing test, and these three were:

- **M10, `Cut` keeps the velocity.** Only `test_scriptabi` saw it, because a script's `cut` is read there with a hash. `test_camera2d` called `Cut` and then ticked: the tick that acts on a cut puts the
  camera on its goal and clears the velocity itself, so a `Cut` that left the velocity behind passed every check made after that tick. The state hash reads the BETWEEN (a script cuts, the tick hashes at the next
  checkpoint, or a layer reads the rig), so `testCutPutsTheCameraOnItsGoal` now looks at the state right after the call: no last target, velocity zero, look-ahead zero, zoom velocity zero.
  Red against the mutant: `/home/user/w3-evidence/S16/red-11-M10-camera2d.txt` (`test_camera2d.cpp:706`, the velocity).
- **M14, the dead zone about the whole position.** Taken about the camera as it stands, the box moves with the look-ahead: a target standing still reads as walking away from the camera by the
  look-ahead distance, and the camera chases it without end. The pure function was held (`DeadZoneGoal`), and the system's arithmetic around it was not: no case stood a target still with a look-ahead on.
  `testTheLookAheadNeverPushesTheTargetOutOfTheDeadZone` (a dead zone of 2, a look-ahead of 3, a camera that settles at exactly 1, does not drift, and answers to a target that moves).
  Red: `red-11-M14-camera2d.txt` (the camera at 4.999999, 3.499999 and 5.999999 where 1, 1 and 2 are held).
- **M15, the rig before the queued commands.** Moving the statement above `ScriptEngine::ApplyPendingCommands` leaves the rig reading a target that a script destroyed in the same tick (the camera follows a
  ghost for one tick). `test_simdriver` held the order of the other steps and not this one, and no behavioural case destroyed a target from a script. `testTheCameraRigStepsAfterTheCommandsAndInsideTheWorldTimeGate`
  holds the order as source text (the statement once, after `ApplyPendingCommands` and before `EventQueue::EndTick`, inside the world-time gate) and by behaviour (a script that destroys the target on its tenth run:
  the camera holds at the eleventh). Red: `red-11-M15-simdriver.txt` (the order check, and `cameraX[9] != cameraX[8]`, 1.779889 against 1.967636).

## The statement sweep

For each statement of a function, one at a time, the statement is deleted and the suites run. A statement that is a block opener, a declaration the next line needs (the build fails: "does not build") or the
function's last return is not a mutant. 22 functions (the rig's pure functions, the system's, the script block's five and the hash's rig block), 189 statements.

| Function | Statements | Killed by its own suite | Killed by another suite | Do not build | Alive (first pass) | Alive (final) |
|---|---|---|---|---|---|---|
| `SmoothStep` | 22 | 5 | 1 (test_scriptabi) | 9 | 7 | 0 |
| `DeadZoneGoal` | 6 | 2 | 0 | 2 | 2 | 0 |
| `LookAheadGoal` | 13 | 5 | 0 | 4 | 4 | 1 |
| `ViewHalfExtent` | 3 | 1 | 0 | 2 | 0 | 0 |
| `ClampAxis` | 7 | 4 | 0 | 3 | 0 | 0 |
| `ClampToBounds` | 3 | 1 | 0 | 1 | 1 | 0 |
| `ClampZoom` | 6 | 3 | 0 | 2 | 1 | 0 |
| `AddTrauma` (pure) | 2 | 0 | 0 | 2 | 0 | 0 |
| `DecayTrauma` | 2 | 1 | 0 | 1 | 0 | 0 |
| `step` (the per-camera tick) | 49 | 19 | 2 | 17 | 11 | 0 |
| `CameraFollowSystem::Update` | 7 | 2 | 0 | 3 | 2 | 0 |
| `CameraFollowSystem::Cut` | 10 | 7 | 0 | 1 | 2 | 1 |
| `CameraFollowSystem::AddTrauma` | 4 | 2 | 0 | 1 | 1 | 1 |
| `CameraFollowSystem::SetTarget` | 8 | 4 | 0 | 2 | 2 | 2 |
| `CameraFollowSystem::SetZoom` | 4 | 2 | 0 | 1 | 1 | 1 |
| `CameraFollowSystem::WorldPosition` | 13 | 5 | 0 | 5 | 3 | 1 |
| the state hash's rig block | 17 | 14 | 0 | 2 | 1 | 1 (a gate holds it) |
| script block: `shake`, `setTarget`, `setZoom`, `cut`, `cameraOf` | 13 | 7 | 0 | 6 | 0 | 0 |
| **All** | **189** | **84** | **3** | **64** | **38** | **8** |

(The table groups the first pass's own labels: "another suite" is the second ring.) 38 statements were alive after every suite had run, which is the number this pass exists to find. They are:

| Function and statement | What it does | Fate |
|---|---|---|
| `SmoothStep` the value that is not a number: `velocity = 0.0f;` and `return goal;` | a camera whose position is not a number is put on its goal, stopped | **held** by `testSmoothStepsGuardsAreEachHeld` (goal and velocity +0 for every model, a step of none too) |
| `SmoothStep` `if (!finite(velocity)) velocity = 0.0f;` | a velocity that is not a number is no velocity | **held** (the step from rest, not a jump to the goal) |
| `SmoothStep` the settled branch: `velocity = 0.0f;` and `return goal;` | a step so long the spring is spent arrives exactly | **held** (exactly the goal and a velocity of exactly +0 from either side; the closed form's own product is a negative zero from above, and the hash reads bits) |
| `SmoothStep` the overflow branch: `velocity = 0.0f;` and `return goal;` | a step whose arithmetic overflows is put on the goal and stopped | **held** (3e38 to -3e38) |
| `DeadZoneGoal` the two non-finite guards | a camera or target that is not a number or is infinite | **held** by `testTheDeadZoneAndTheLookAheadGuardsAreEachHeld` |
| `LookAheadGoal` `if (!finite(velocity.x) ... !(time > 0.0f) ...)` | a negative time looks behind the target | **held** (a time of -1 and of 0) |
| `LookAheadGoal` `if (!finite(facing))` | an infinite facing is not a facing | **held** |
| `LookAheadGoal` `if (!finite(length))` | a velocity whose square overflows is the zero vector | **held**, as the bits of the zero (the mutant returns a negative zero) |
| `LookAheadGoal` `if (!finite(ahead.x) \|\| !finite(ahead.y))` | | **equivalent**: a non-finite look-ahead has a non-finite length (the square root of an infinity or a NaN), and the guard under it answers the same for every input. Kept as the line that says why the next one is safe |
| `ClampToBounds` `clamped->y = ...` | the y flag | **held** by `testTheClampsReportAndPassWhatTheyShould` (x unmoved while y moved, from flags that start true) |
| `ClampZoom` `if (!finite(orthoHeight)) return orthoHeight;` | an infinite height is the caller's, not a limit | **held** |
| `WorldPosition` `current = up->parent;` | the walk up the generations | **held** by `testWorldPositionWalksEveryGenerationAndRefusesADeadParent` (three generations: (18, 6, 0) by hand) |
| `WorldPosition` `if (current == entt::null \|\| !registry.valid(current)) return false;` | a parent that is gone is no answer | **held** (the partial position the walk had reached is not handed back) |
| `WorldPosition` the first guard (`entity == entt::null \|\| !valid`) | | **equivalent**: the `try_get` after it answers null for the same entities |
| `Update` `if (!(dt > 0.0f) \|\| !isfinite(dt)) return;` | a step that cannot be taken decides nothing | **held** by `testAStepThatCannotBeTakenDecidesNothing` (the first tick of a rig is not taken either) |
| `Update` `if (anyInactive && !IsActive(...)) continue;` | a switched-off camera is not moved | **held** by `testASwitchedOffCameraIsNotMoved` (and one under a switched-off parent) |
| `step` `follow.zoomVelocity = 0.0f;` (first tick) | the zoom starts from rest | **held** by `testTheZoomStartsFromRestAndKeepsItsLimitsWhateverTheSpringDoes` |
| `step` `follow.zoom = ClampZoom(follow.zoom, ...)` after the step | a spring already moving carries the zoom past its limit | **held** (the same case, velocity 50 against a limit of 12) |
| `step` `if (!follow.useBounds) return;` | bounds that are off clamp nothing | **held** by `testBoundsThatAreOffClampNothingAndAWallStopsTheVelocityOnEachAxis` |
| `step` `if (clamped.y) follow.velocity.y = 0.0f;` | a ceiling stops the vertical velocity | **held** (the same case) |
| `step` the no-target branch: `follow.initialised = false;` and `follow.hasLastTarget = false;` | a cleared target is forgotten | **held** by `testALostTargetIsForgottenAndAReacquiredOneIsACut` |
| `step` the first tick: `follow.velocity = vec2(0)` and `follow.lookAheadValue = vec2(0)` | a reacquired target is a cut with none of the old motion | **held** (the same case: the camera is moving and looking ahead when the target is cleared) |
| `step` `if (follow.useBounds) goal = ClampToBounds(goal, ...)` | the camera heads for the wall, not for a target beyond it | **held** by `testTheGoalIsKeptInsideTheWallsBeforeTheCameraHeadsForIt` (9 - 8 (1 + wt) e^-wt after ten ticks, where a camera heading for the target would be ON the wall) |
| `step` `follow.lastTarget = targetXY;` | the target's velocity is read from where it was on the previous tick | **held** by `testATargetIsSeenToMoveFromWhereItWasOnThePreviousTickOnly` (3 units a second for 0.2 s is 0.6; a target never remembered is seen to travel from the origin, and the look-ahead is capped at 2) |
| `step` the unreadable branch: `follow.hasLastTarget = false;` | a lost target forgets where it was | **held** (the same case: a second target 100 units away is not seen to fly there) |
| `Cut` `follow->zoomInitialised = true;` | a cut's zoom is not undone by the first tick | **held** by `testACutThatSetsTheZoomIsNotUndoneByTheFirstTick` |
| `Cut`, `AddTrauma`, `SetTarget`, `SetZoom` the first guard (`camera == entt::null \|\| !valid`) | a null or gone camera | **equivalent**, and the contract is held anyway by `testACameraThatIsNullOrGoneIsRefusedByEveryCall`: EnTT 3.13.2's `try_get` asserts nothing (`registry.hpp:919`), so there is no build in which the lookup after the guard says anything else |
| `SetTarget` `return true;` after clearing a target that is gone | | **equivalent**: without it the call goes on to `EntityIds::Of` and `AssignIfInUse`, which answer `kNone` for a null or gone entity (`EntityIds.cpp:131` and `:197`) and the same id is written |
| the hash's domain separator `hash = mix(hash, &kCameraRigDomain, ...)` | the salt of the rig block | **held by a gate and not by a suite**: no suite pins a value of a world with a rig. With the statement deleted `SupersonicHeadless --scene assets/scenes/CameraFollowDemo.scene --frames 180` prints `hash=fb6ef67c132dca43`, where `PIN_CAMERAFOLLOWDEMO` in `tools/check.sh` holds `5ec126fd8a1d1939`, so `tools/check.sh replay` and `headless` fail (`results/domain-separator.txt`) |

So of the 38: 30 are now held by a case that fails on the line that holds them (the first failing checks of each, from the re-run, are in
[results/sweep-2-first-failing-checks.txt](results/sweep-2-first-failing-checks.txt)), one by the replay pin, and seven are argued equivalent. The 64 statements that do not build are the declarations and
the statements the next line reads; the script block's functions have none alive (its first-run table is in `results/sweep-1-first-pass.log`).

## The final run

The sixteen patches were applied again, one at a time, to the final tree (every case above in place) and the seven suites run: the result of that run is
[results/mutants-run-final.log](results/mutants-run-final.log). M10, M14 and M15 are killed by the case written for each, as the table's last column says, and none of the sixteen survives.

## A note on what the pass cannot say

The sweep is of the functions a replay or the state hash depends on. It did not cover the editor's drawing (`CameraRigGizmo`), the inspector bodies (`CameraRigInspector`) or `EditorLayer::pickingCamera`: the pure rectangles
and rules under them are held by `test_camerarig` and the headless-ImGui cases there, and what they look like on a real window, and whether the overlay follows the mouse, is the local handoff's
([V4 to V6](../2026-12-18-s16-local-handoff.md)). The render copy (`CameraPresentation`) is covered by the hand mutants M04, M05 and M12 and by `test_camera2d`'s cases, not statement by statement.

---

## The review pass (18 December 2026): the mutants of the fixes

The review of S16 (ten findings, [the card's note](../2026-11-27-plan/cards/S16.md)) fixed eight things in code and documented two. This section is the mutation pass over THOSE fixes, run as the card asked: in a scratch worktree
of the review's tip (`/tmp/w3-mut-s16r`, a detached checkout with its own Release build of the seven suites and `GameScripts`, `SUPERSONIC_WERROR` off, removed afterwards), one defect at a time, by
[tools/review_mutants.py](tools/review_mutants.py) (`hand`, `fields` and `sweep`; the paths are the cloud box's). The suites are the same seven as above. The patches are in [patches/](patches/)
(`s16r-r01.patch` to `s16r-r25.patch`, each applies to the tip with `git apply`), the logs in [results/](results/) (`review-hand-run-1.log` and `-2.log`, `review-fields-run.log`, `review-sweep-run.log`, and
`review-red-first-failing-lines.txt`, the first failing lines of each fix's red run before the fix). **Baseline first**: the seven suites pass in the scratch tree before any mutant.

### The twenty-five hand mutants

"First" is the run against the cases written with each fix; "Final" is against the tip after the three cases this pass added (the commit `S16 review: three mutants of the fixes survived ...`).

| Mutant | What it breaks | First | Final |
|---|---|---|---|
| `R01` | F3: a cut and the first tick do not clear the interpolated camera's `captured` (the frames after it are drawn as a slide) | killed, test_camera2d | killed |
| `R02` | F3: `captured` is set to true instead of false | killed, test_camera2d | killed |
| `R03` | F6: `SetTarget` never forgets the old target's place (`hasLastTarget`) | killed, test_camera2d | killed |
| `R04` | F6: `SetTarget` forgets even when the same target is named again (a velocity lost every pass) | killed, test_camera2d | killed |
| `R05` | F6: `SetTarget` forgets only for a NEW target and not for a cleared one | survived | **equivalent**, below |
| `R06` | F4: `DeadZoneCentre` is the camera's position (the look-ahead is ignored) | killed, test_camerarig | killed |
| `R07` | F4: `DeadZoneCentre` adds the look-ahead (the sign) | killed, test_camerarig | killed |
| `R08` | F4: a look-ahead that is not finite on y reaches the rectangle | killed, test_camerarig | killed |
| `R09` | F4: the gizmo draws the dead zone about the position (the old drawing) | killed, test_camerarig | killed |
| `R10` | F9: the shake frequency is written by the old `safe` rule (a zero is written as zero and read back as 12) | killed, test_camerarig | killed |
| `R11` | F9: `nonNegative` writes a valid zero as the default (`>=` becomes `>`) | killed, test_camerarig | killed |
| `R12` | F9: `positive` writes a zero as zero (`>` becomes `>=`) | killed, test_camerarig | killed |
| `R13` | F9: `nonNegative` lets an infinity through (the finiteness test is gone) | **survived** | killed, test_camerarig (`:431`, the new leg) |
| `R14` | F9: the parallax factor is written by the non-negative rule (a negative factor is valid) | killed, test_camerarig | killed |
| `R15` | F10: `ParallaxShift` lets a product that overflows through as an infinity | killed, test_camera2d | killed |
| `R16` | F10: `ApplyParallax` shifts an entity whose sum overflows (the guard on the sum is gone) | killed, test_camera2d | killed |
| `R17` | F10: the sum guard reads x and not y | **survived** | killed, test_camera2d (`:1830`, the y leg) |
| `R18` | F10: the sum guard reads y and not x | killed, test_camera2d | killed |
| `R19` | F10: an entity the guard passes over is saved all the same | **survived** | killed, test_camera2d (`:1822`, the list is empty) |
| `R20` | F8: two layers that are not nested share their entities (the subtree is appended to) | killed, test_camera2d | killed |
| `R21` | F8: the snap rounds x and leaves the y shift as it is | killed, test_camera2d | killed |
| `R22` | F8: a child with no world matrix stops the layer (`continue` becomes `break`) | killed, test_camera2d | killed |
| `R23` | F8: `RestoreParallax` without its `valid()` guard | survived | **equivalent**, below |
| `R24` | F8: a layer is skipped when ONE axis of its shift is zero (`&&` becomes `||`) | killed, test_camera2d | killed |
| `R25` | F9: `positive` lets an infinity through (added in the second run) | n/a | killed, test_camerarig (`:339`, a check that existed) |

**Twenty-three killed, two equivalent.** Three were findings, a missing case each, and are held now: R13 (the writer's not-negative rule had never been given an infinity: `inf >= 0` is true and a stream names it
`inf`, which no reader takes; the cases had NaNs and negative numbers), R17 (both overflow cases put the huge translation on x, so a guard that read x only passed) and R19 (the saved list is what the restore walks and a passed-over
entity in it is a wrong contract, though its restore writes back its own bits). R25 is a mutant of the same defect as R13 on the other rule, and an older check already held it (`test_camerarig.cpp:339`: nothing written
reads "inf" or "nan"), which is why the fix for R13 needed a leg of its own: the two rules are not held by the same line.

**The two equivalent mutants, with what was checked.** R05: whether a cleared target is forgotten by `SetTarget` or by the next tick makes no difference, because the tick of a rig with no target clears `hasLastTarget` itself (the no-target
branch of `step`, held by `testALostTargetIsForgottenAndAReacquiredOneIsACut`), and a new target set afterwards differs from the cleared one and forgets in `SetTarget`; no sequence of the two calls and ticks reads a place that one kept
and the other cleared. R23: `registry.valid()` before `try_get` in `RestoreParallax` answers what `try_get` answers for a stale handle (null: EnTT 3.13.2's `try_get` checks the version of the handle against the sparse set, and asserts nothing), so
the entity destroyed AND its slot reused between the shift and the restore (`testAnEntityDestroyedSinceTheShiftIsPassedOverByTheRestore` destroys and recycles it) is passed over with or without the line; it survives all seven suites by that argument.

### The writer, one field at a time (14 mutants, no patches kept)

The review's finding 9 generalised the reader's own rule to every field of the writer, so the mutation is the rule swapped back for the old `safe` (finite only) on each of the fourteen fields that have one
(`tools/review_mutants.py fields`; [results/review-fields-run.log](results/review-fields-run.log)): `SmoothTime`, `DeadZone`, `LookAheadDistance`, `LookAheadTime`, `LookAheadHalfLife`, `ZoomTarget`, `ZoomSmoothTime`,
`MinOrthoHeight`, `MaxOrthoHeight`, `ShakeMaxOffset`, `TraumaDecay` (not negative) and `ShakeFrequency`, `DesignSize`, `PixelsPerUnit` (positive). **Fourteen of fourteen killed by `test_camerarig`.**

### The statement sweep of the functions the pass touched (36 statements)

One statement deleted at a time from `ParallaxShift`, `SetTarget`, `ApplyParallax`, `RestoreParallax`, `PixelStep`, `PickingCamera`, `DeadZoneCentre` and `DeadZoneRect` (the functions of the pass that are pure or
that a hash or a replay reads; `step`'s first-tick block was covered by the hand mutants R01 and R02, the one statement the pass added to it, and the F1 trauma fold by `testTrauma`'s bit patterns: a mutant that adds the
two floats in a double is equivalent by argument and was not run: rounding a double sum of two floats to a float gives the float sum, since 53 bits is at least twice 24 plus 2). Eighteen were killed by their own suite, fourteen do not build (a declaration the next line needs, or an unused helper
under `-Werror`), four survived:

| Statement | Fate |
|---|---|
| `SetTarget`: `id = EntityIds::Of(registry, target);` | **a finding**: without it a registry with no allocator (`AssignIfInUse` answers `kNone`) did not name an entity that already holds an `IdComponent`; every other case's target got its id from the allocator. `testATargetThatAlreadyHoldsAnIdIsNamedByIt`; red against the line deleted (`test_camera2d.cpp:1102`, [results/review-sweep-run.log](results/review-sweep-run.log)) |
| `SetTarget`: `if (camera == entt::null \|\| !registry.valid(camera)) return false;` | equivalent, as the first guard of the other four calls (above, in the first pass's table): the `try_get` after it answers null for the same entities |
| `RestoreParallax`: `if (!registry.valid(it->entity)) continue;` | equivalent (R23) |
| `ParallaxShift`: `if (!finite(camera) \|\| !finite(from) \|\| !finite(f)) return 0.0f;` | equivalent since the overflow guard of this pass: every input it refuses makes the product after it NaN or infinite (an infinity minus an infinity, an infinity times zero, a NaN), which `finite(shift) ? shift : 0.0f` answers with zero. Kept, as the line that says what the function promises |

### What this pass cannot say

`EditorLayer::BuildUI`'s three calls (the transform gizmo, the collider tool and the rig overlay through `pickingCamera`) are not mutated: they need a Vulkan offscreen pass and a selected entity in Play, which no suite builds.
What is held is the arithmetic they rely on (`PickingCamera`'s fit and snap by `test_camera2d`, the overlay through whatever camera it is given by `test_camerarig`: R09 mutates the overlay's centre) and the wiring is the
local handoff's V11. The leading viewport-less ticks (finding 2) and the fit against the bounds (finding 5) are documented limits with cases that HOLD the numbers (`test_camera2d`), not fixes with a defect to mutate.

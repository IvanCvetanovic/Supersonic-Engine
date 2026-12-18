# S17 mutants and statement sweeps

Written for [card S17](../2026-11-27-plan/cards/S17.md), 18 December 2026, by the cloud session that built it (GCC 13.3, Release, `SUPERSONIC_WERROR=ON`). **40 hand-made mutants** (one defect each, kept as the patch that makes it; 21 more from the review pass, below) and
**statement-deletion sweeps** over the code the card added to `TransformMemo.hpp`, `TransformSystem.cpp`, `InterpolationSystem.cpp`, `ComponentCodec.cpp` and `SceneSerializer.cpp`, and over `BeginTick` and `EndTick`, which it extended. They were run against a scratch worktree of the
branch (`git worktree add --detach /tmp/w3-mut-s17`, its own build tree with the editor off), never against the branch itself, and the worktree was removed afterwards. Nothing in this folder is built by CMake.

The point is the one `AGENTS.md` makes about the replay checks: a gate that cannot fail is the failure this repository has shipped before. A mutant no suite notices is a missing test; the first pass found **three that survived** (one of them equivalent) and the sweeps
found **five statements nobody noticed**, each of which now has the case that kills it (see Findings).

## How to read it

- `<id>.patch`: the one-defect change, as `git diff` of the scratch tree against `741743c` (the held step 5's commit; the source files are those of the S17 tip before the closing commit). `git apply --check` of every one passes at that commit.
- `harness/mutate.py` with `mutants.json`, `mutants2.json`, `mutants3.json` and (the review pass, below) `mutants4.json` (`id`, `file`, `old` text that must occur exactly once, `new`, the suites to run first and the ones to run if those pass; a mutant that needs two places changed at once gives `edits`, a list of `{old, new}`, each of which must occur exactly once; `MUTATE_EVID` names the folder for its logs) applies one mutant, builds the suites, runs them through `ctest` and records the first suite that failed. `harness/sweep.py`
  deletes one complete statement at a time from a range of lines, builds, and runs the binaries under `timeout -s KILL 90`: **killed** is a suite that failed, **alive** is a build that every suite passed, **nobuild** is a deletion that does not compile (a declaration that is used later, a
  parameter or a variable that is no longer used under `-Werror`: not a mutant, and not counted as one). Both have the paths of the box at the top (`/tmp/w3-mut-s17`, `/home/user/w3-evidence/S17/`); the logs are not in git.
- The suites a mutant is held to, in order: `test_hierarchy`, `test_determinism`, `test_serialize` and `test_undo` first, then `test_simdriver` and `test_speed`. The scratch tree builds those six and not the editor, so a mutant in an editor-only file (the inspector) is not here; the inspector's widgets have no suite and are the handoff's.
- `mutants2.json` re-makes five memo mutants and three switch mutants whose first spec did not compile (an unused parameter or variable, under `-Werror`), in a `(void)` form that does; the first run's `DID NOT BUILD` is kept in `results.tsv`'s first rows, and is not a survivor.

## The mutants

| Mutant | File | What it breaks | Caught by |
|---|---|---|---|
| mm01-holds-ignores-the-left-operand | TransformMemo.hpp | a child whose parent moved keeps the matrix it was computed from before | `test_hierarchy` (first spec did not build: an unused parameter under -Werror; re-made as `(void)` form) |
| mm02-holds-ignores-the-kind | TransformMemo.hpp | a root answered with a composed step's result and the other way round (the -0.0 of I * M) | `test_hierarchy` (first spec did not build: an unused parameter under -Werror; re-made as `(void)` form) |
| mm03-holds-reads-only-the-position | TransformMemo.hpp | a rotation or a scale edit is not seen by the memo | `test_hierarchy` |
| mm04-store-forgets-the-left-operand | TransformMemo.hpp | a composed step is remembered against whatever left the memo held before | `test_hierarchy` (first spec did not build: an unused parameter under -Werror; re-made as `(void)` form) |
| mm05-store-forgets-the-result | TransformMemo.hpp | the memo answers with the identity, or with the last thing it kept | `test_hierarchy` (first spec did not build: an unused parameter under -Werror; re-made as `(void)` form) |
| mm06-store-keeps-the-old-local | TransformMemo.hpp | the memo never learns the nine floats it computed from | `test_hierarchy` (first spec did not build: an unused parameter under -Werror; re-made as `(void)` form) |
| mm07-a-hit-is-not-written-to-the-matrix | TransformSystem.cpp | a socket or parallax layer that wrote WorldTransformComponent::matrix keeps its write through a hit | `test_hierarchy` |
| mm08-a-composed-hit-is-not-taken | TransformSystem.cpp | a composed hit leaves the left operand where it was: the child's matrix is its parent's | `test_hierarchy` |
| mm09-a-root-hit-is-not-counted-as-resolved | TransformSystem.cpp | a root the memo answered is not counted in transformsResolved (the speed gate's number) | `test_hierarchy` |
| mm10-pack-local-scale-z-is-scale-y | TransformSystem.cpp | an edit of scale.z alone is not seen | `test_hierarchy` |
| mm11-the-memo-stores-the-right-operand-for-left | TransformSystem.cpp | the left operand stored is the result: a composed step almost never hits again | `test_hierarchy` |
| mm12-the-stats-are-never-written | TransformSystem.cpp | the hit counter a test or the bench reads stays 0 | `test_hierarchy` |
| sn01-snap-pending-is-not-a-cut | InterpolationSystem.cpp | InterpolationSystem::Snap on an entity asks for nothing | `test_determinism` |
| sn02-snap-pending-is-never-cleared | InterpolationSystem.cpp | one Snap cuts every tick after it | `test_determinism` |
| sn03-teleport-limit-is-inclusive | InterpolationSystem.cpp | a move of exactly the limit is a cut | `test_determinism` |
| sn04-zero-limit-is-not-off | InterpolationSystem.cpp | a limit of 0 cuts every move | `test_determinism` |
| sn05-teleport-reads-the-whole-pose-not-the-position | InterpolationSystem.cpp | a half turn is a jump and a long walk is not | `test_determinism` |
| sn06-camera-teleport-removed | InterpolationSystem.cpp | a camera that jumps further than its limit slides | `test_determinism` |
| sn07-snap-ignores-a-camera | InterpolationSystem.cpp | Snap on an entity that is a camera asks for nothing | `test_determinism` |
| sn08-snap-all-skips-the-cameras | InterpolationSystem.cpp | SnapAll leaves a camera sliding across a scene change | `test_determinism` |
| sn09-snap-accepts-a-dead-handle | InterpolationSystem.cpp | Snap on a null or destroyed handle is undefined | SURVIVED (equivalent, see Findings) |
| sn10-a-cut-does-not-reseed-the-previous-pose | InterpolationSystem.cpp | a cut keeps the old scale as the start of the slide | `test_determinism` (**survived the first pass**: the test now named in "Findings" kills it) |
| sw01-kinematic-bodies-are-eligible | InterpolationSystem.cpp | the switch interpolates kinematic bodies, whose script already moves them on the tick | `test_determinism` |
| sw02-a-parent-is-eligible | InterpolationSystem.cpp | a body with children is interpolated and its children read the drawn pose (H1 x H3) | `test_determinism` (first spec did not build: an unused parameter under -Werror; re-made as `(void)` form) |
| sw03-a-child-is-eligible | InterpolationSystem.cpp | a child body is interpolated against its local transform | `test_determinism` |
| sw04-switch-off-keeps-the-drawn-pose | InterpolationSystem.cpp | the body is left where the last frame drew it, off the simulated value | `test_determinism` (first spec did not build: an unused parameter under -Werror; re-made as `(void)` form) |
| sw05-switch-off-takes-a-hand-made-component | InterpolationSystem.cpp | turning the switch off removes an authored or hand-made interpolated component | `test_determinism` |
| sw06-the-made-component-is-not-marked | InterpolationSystem.cpp | the engine's component is taken for a person's, so it is never taken back and is saved | `test_determinism` |
| sw07-the-cheap-exit-forgets-the-automatic | InterpolationSystem.cpp | turning the switch off takes nothing back | `test_determinism` (first spec did not build: an unused parameter under -Werror; re-made as `(void)` form) |
| sw08-the-switch-is-read-inverted | InterpolationSystem.cpp | the switch means the opposite | `test_determinism` |
| au01-an-automatic-component-is-saved | ComponentCodec.cpp | a scene saved with the switch on carries a key per body | `test_serialize` |
| au02-the-distance-is-always-written | ComponentCodec.cpp | an opted-in entity with no limit writes a limit of 0 | `test_serialize` |
| au03-a-negative-distance-is-kept | ComponentCodec.cpp | a hand-edited negative limit is kept | `test_serialize` |
| au04-an-infinite-distance-is-kept | ComponentCodec.cpp | 1e999 reads as infinity and the entity never cuts | `test_serialize` |
| au05-a-non-object-key-is-no-opt-in | ComponentCodec.cpp | "Interpolated": true opts in nothing | `test_serialize` |
| au06-the-read-component-keeps-nothing-fresh | ComponentCodec.cpp | a component that exists is read into, so its pose survives a load | `test_serialize` (**survived the first pass**: the test now named in "Findings" kills it) |
| au07-the-switch-is-always-written | SceneSerializer.cpp | every scene ever saved carries the key | `test_serialize` |
| au08-the-switch-reads-as-on-by-default | SceneSerializer.cpp | every scene without the key interpolates every dynamic body | `test_determinism` |
| sw09-the-switch-adds-nothing | InterpolationSystem.cpp | turning the switch on gives no body a component | `test_determinism` |
| sn11-snap-all-skips-the-transforms | InterpolationSystem.cpp | SnapAll leaves every entity sliding across a scene change and cuts only the cameras | `test_determinism` |

**39 of 40 caught; one equivalent (`sn09`); no mutant survives the final tests.**

## Findings (what the first pass left alive, and what now kills it)

| Alive | What was missing | The case that kills it |
|---|---|---|
| `sn10` (a cut does not reseed the previous SCALE) | every snap and teleport case moved the position only, so a cut that left the old scale as the start of the slide passed | `test_determinism` `testACutReseedsRotationAndScaleToo` (a snapped and a far-teleported entity drawn turned and grown at once; the entity nobody cut slides in all three) |
| `au06` (the codec reads INTO an existing interpolated component) | every codec case started from an empty entity; `Read` is documented to apply onto an existing one (a prefab applied to a reused instance), where the pose, a pending snap and the engine's `automatic` mark would have been carried into the "fresh" component | `test_serialize` `testAnInterpolatedEntityIsAnOptInAndNothingElseIsSaved`, its last block (a read over a captured, automatic, snapping component leaves a fresh one with the scene's distance) |
| `sn09` (Snap without the null and stale-handle guard) | **equivalent.** EnTT's `try_get` is already total over `entt::null` and over a handle whose slot was reused (its sparse set compares the version), so the guard is belt and braces; `testASnapOfSomethingThatCannotBeSnappedIsHarmless` passes with and without it. Kept as written | none needed |

The statement sweeps' survivors, before and after (the first-run files are `sweep/<name>.tsv`, the re-runs `sweep/again-*.tsv`, all in `/home/user/w3-evidence/S17/`):

| Alive statement | What was missing | The case that kills it |
|---|---|---|
| `syncAutomaticComponents`: `transform->rotation = interp.currentRotation;` and `transform->scale = interp.currentScale;` (the switch-off restore) | the switch-off case looked at the position | `testTheSwitchOffRestoresTheWholePoseNotTheMovementAlone` |
| `BeginTick`: `transform.scale = interp.currentScale;` (the restore) and `interp.previousScale = transform.scale;` (the start of the slide) | pre-existing code, and the scale had no case of its own: a game that scales an interpolated entity would draw the previous tick's scale or slide from a stale one | `testAPoseSlidesFromWhereTheTickBeganAndEveryTickPutsItBack` (scale and rotation: alpha 0, 0.5 and 1, and the next tick starting from the simulated value, not the drawn one). `BeginTick`'s two ROTATION lines were killed only by `test_simdriver` before; now by this case too |
| `BeginTick`: `interp.previous = poseOf(camera);` | pre-existing code: no camera case had a THIRD tick, the first whose start is not the cut's seed | `testACameraSlidesFromWhereTheLastTickLeftItOnTheThirdTick` |

## The statement sweeps

One complete statement deleted at a time (first run, against the tests before the findings above): **56 killed, 6 alive, 50 did not build** over:

| File | Range | Killed | Alive | Did not build |
|---|---|---|---|---|
| TransformMemo.hpp | holds and store (37-52) | 0 | 0 | 8 |
| TransformSystem.cpp | packLocal (59-62) | 3 | 0 | 0 |
| TransformSystem.cpp | the first loop and the root loop (80-118) | 9 | 0 | 8 |
| TransformSystem.cpp | the chain loop and the pass counters (166-200) | 12 | 0 | 7 |
| InterpolationSystem.cpp | eligibleForTheSwitch and syncAutomaticComponents (88-136) | 6 | 2 | 11 |
| InterpolationSystem.cpp | BeginTick and EndTick (138-212) | 19 | 3 | 10 |
| InterpolationSystem.cpp | Snap and SnapAll (215-230) | 2 | 1 | 2 |
| ComponentCodec.cpp | the Interpolated write block (996-1008) | 3 | 0 | 0 |
| ComponentCodec.cpp | the Interpolated read block (1845-1857) | 0 | 0 | 4 |
| SceneSerializer.cpp | the switch write (185) | 1 | 0 | 0 |
| SceneSerializer.cpp | the switch read (462) | 1 | 0 | 0 |

The alive ones are the five statements of the Findings table above plus the equivalent guard of `sn09`; after the new cases a re-run of each (`again-*.tsv`) kills every one. The deletions that did not build are declarations and statements whose removal leaves a name or
a parameter unused under `-Werror`; each such statement that matters is a mutant above in a form that does build (`mm01` to `mm06` for `holds` and `store`, `sw02`, `sw04`, `sw07` and `sw09` for the switch, `au03` and `au04` for the read's sanitiser).

## The review pass (commits 6acb39c to 0e3d2cd, base 716771f)

Two independent reviewers found real defects in the first pass's step 4 (a write made outside a tick lost, a tick that could read the drawn pose through the cached matrix, `"Interpolated": false` opting in, a hostile-shape loop that asserted nothing, an inspector button that kept nothing). The fix and its mutants: **21 more mutants** (`rv01` to `rv21`, `harness/mutants4.json`), each the patch that makes it as `git diff` against `716771f`, run against a scratch worktree of that commit (removed afterwards) by the same `mutate.py`. `git apply --check` of every one passes at that commit. **20 caught (`rv01` only after the case below was added: it survived the first run) and one equivalent (`rv15`).**

| Mutant | What it breaks | Caught by |
|---|---|---|
| rv01-a-hand-made-component-records-what-it-drew | `Apply` records `drawn*` for a component somebody made | `test_determinism` (**survived the first run**: the two guards on the engine-made mark (`automatic` here and in `engineMade`) each make the other redundant; `testAWriteToAnAuthoredInterpolatedBodyIsStillPutBack` now checks that the flag stays false) |
| rv02-a-write-is-told-from-the-picture-by-value | a `-0.0` or a NaN written over the drawn number reads as the picture | `test_determinism` |
| rv03-a-tick-never-adopts-a-write | a nudge, a drag, a reparent or a rewind made between ticks is put back | `test_determinism` |
| rv04-a-turn-written-alone-is-put-back | a gizmo that only turns a body has the turn put back | `test_determinism` |
| rv05-a-size-written-alone-is-put-back | a size written alone is put back | `test_determinism` |
| rv06-the-cache-is-not-made-the-worlds | a tick reads the DRAWN pose through `WorldTransformComponent::matrix` (a child placed against it hashes the frame's alpha) | `test_determinism` |
| rv07-the-cache-is-rewritten-on-every-tick | the second tick of a frame reads a pose the frame did not resolve | `test_determinism` |
| rv08-the-cache-is-rewritten-from-the-picture | the cache is made from the drawn pose | `test_determinism` |
| rv09-a-parented-bodys-cache-is-its-local-matrix | a body parented between two ticks has its composed world matrix replaced by its local one | `test_determinism` |
| rv10-a-frame-with-no-tick-draws-over-a-write | at a refresh rate above the tick rate a write lasts until the next frame | `test_determinism` |
| rv11-a-written-number-does-not-start-the-slide-at-rest | a number written on a frame with no tick slides in from where the body was (first spec did not build: an unused parameter under -Werror; re-made in the `(void)` form) | `test_determinism` |
| rv12-apply-forgets-what-it-drew-after-the-first-frame | two frames with no tick between ticks lose the second one's write | `test_determinism` |
| rv13-the-drawn-flag-is-never-cleared | a tick does not say that the frame it began on is over | `test_determinism` |
| rv14-taking-the-component-back-ignores-a-write | a body reparented, or the switch turned off, between ticks loses a write | `test_determinism` |
| rv15-the-engine-made-mark-is-the-whole-test | `engineMade = interp.drawn` without `automatic &&` | **equivalent** (SURVIVED): `drawn` is only set for an automatic component, so the `automatic &&` adds nothing today; it is belt and braces |
| rv16-false-opts-in | `"Interpolated": false` switches interpolation ON | `test_serialize` |
| rv17-true-opts-in-nothing | `"Interpolated": true` opts in nothing | `test_serialize` |
| rv18-null-opts-in | `"Interpolated": null` switches interpolation ON | `test_serialize` |
| rv19-an-object-opts-in-nothing | `{}` and the object that carries a distance opt in nothing | `test_serialize` |
| rv20-a-number-text-or-array-opts-in | `1`, `"yes"` and `[1, 2]` switch interpolation ON | `test_serialize` |
| rv21-both-guards-of-the-engine-made-mark-removed | a component somebody made or authored is given the engine's rule (a write kept, the cache made the world's): rv01 and rv15 together | `test_determinism` |

**What the review pass's first run left alive, and what now kills it.** The earlier fixer's version judged the transform as ONE thing and adopted the drawn position when only a turn was written (alpha-dependent): the cases `testAWriteToOneNumberOfTheTransformAdoptsThatNumberOnly` and its size-alone block were written for that (failing first: 8 of 539 checks), and `rv04`, `rv05` and `rv11` hold them. Three more were found by the sweeps below.

| Alive | What was missing | The case that kills it |
|---|---|---|
| `rv01` | nothing looked at the `drawn` flag of a hand-made component | `testAWriteToAnAuthoredInterpolatedBodyIsStillPutBack` |
| `Apply`: `drawn.fov = ...;` and `drawn.orthoHeight = ...;` (the camera's zoom: code S17 did not write) | no camera case moved the field of view or the orthographic height | `testACameraZoomIsDrawnBetweenTicksToo` |
| `ComponentCodec.cpp`, `InterpolatedKeyOptsIn`: the warning statement | the shapes were counted but not what they log | the hostile-shape table of `testAnInterpolatedEntityIsAnOptInAndNothingElseIsSaved` now counts the warnings (one each for a number, a text and an array, none for the five others) |

**Statement sweeps of the review pass** (`harness/sweep.py`, one statement deleted at a time, the first suites `test_determinism` and `test_serialize`, then `test_hierarchy`, `test_undo`, `test_simdriver`, `test_speed`; logs `review-*.tsv` in the evidence folder):

| Range (at `716771f`) | Killed | Alive | Did not build |
|---|---|---|---|
| `InterpolationSystem.cpp` 81-147: `sameBits`, `putPartBack`, `drawPart`, `putTheWorldsPoseBack`, `eligibleForTheSwitch` | 7 | 0 | 7 |
| `InterpolationSystem.cpp` 149-181: `syncAutomaticComponents` | 5 | 0 | 10 |
| `InterpolationSystem.cpp` 185-211: `BeginTick` | 6 | 0 | 5 |
| `InterpolationSystem.cpp` 275-320: `Apply` | 11 | 2 (the camera's fov and orthographic height, above) | 10 |
| `ComponentCodec.cpp` 150-165: `InterpolatedKeyOptsIn` | 0 | 1 (the warning) | 5 |
| `ComponentCodec.cpp` 1862-1874: the read block | 0 | 0 | 4 |

After the three new cases the three alive statements were re-run (`review-camera.tsv`, `review-codec-warn.tsv`) and are killed. The deletions that do not build are declarations and statements whose removal leaves a name unused under `-Werror`; each that matters is a mutant above in a form that builds. The memo's pure functions (`TransformMemo.hpp`, `TransformSystem.cpp`) were not touched by the review pass and keep the first pass's sweep.

**Not covered:** the inspector (no ImGui seam in any suite; the review pass removed the one widget that could not work and the handoff's V6 holds the rest), and the time-travel debugger's recording of the drawn pose (documented; it reads the transform, which the cases above hold).

## What this does NOT cover

- `InspectorPanel.cpp` (the Interpolated section, the Add Component entry, the checkbox, the restore before a removal): the editor has no ImGui seam in any suite, and the scratch tree builds without it. The handoff's V6 is its check.
- The held step 5 (`../2026-12-18-s17-held/`): not landed, so there is nothing to mutate; its test fails today and passes with its fix, which is its evidence.
- `transform_bench`: a measurement, not a gate; its checksum equality (exit 1 on one differing bit) is checked by the memo cases of `test_hierarchy`, which hold the same oracle.

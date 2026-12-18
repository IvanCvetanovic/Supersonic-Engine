# S17 mutants and statement sweeps

Written for [card S17](../2026-11-27-plan/cards/S17.md), 18 December 2026, by the cloud session that built it (GCC 13.3, Release, `SUPERSONIC_WERROR=ON`). **40 hand-made mutants** (one defect each, kept as the patch that makes it) and
**statement-deletion sweeps** over the code the card added to `TransformMemo.hpp`, `TransformSystem.cpp`, `InterpolationSystem.cpp`, `ComponentCodec.cpp` and `SceneSerializer.cpp`, and over `BeginTick` and `EndTick`, which it extended. They were run against a scratch worktree of the
branch (`git worktree add --detach /tmp/w3-mut-s17`, its own build tree with the editor off), never against the branch itself, and the worktree was removed afterwards. Nothing in this folder is built by CMake.

The point is the one `AGENTS.md` makes about the replay checks: a gate that cannot fail is the failure this repository has shipped before. A mutant no suite notices is a missing test; the first pass found **three that survived** (one of them equivalent) and the sweeps
found **five statements nobody noticed**, each of which now has the case that kills it (see Findings).

## How to read it

- `<id>.patch`: the one-defect change, as `git diff` of the scratch tree against `741743c` (the held step 5's commit; the source files are those of the S17 tip before the closing commit). `git apply --check` of every one passes at that commit.
- `harness/mutate.py` with `mutants.json`, `mutants2.json` and `mutants3.json` (`id`, `file`, `old` text that must occur exactly once, `new`, the suites to run first and the ones to run if those pass) applies one mutant, builds the suites, runs them through `ctest` and records the first suite that failed. `harness/sweep.py`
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

## What this does NOT cover

- `InspectorPanel.cpp` (the Interpolated section, the Add Component entry, the checkbox, the restore before a removal): the editor has no ImGui seam in any suite, and the scratch tree builds without it. The handoff's V6 is its check.
- The held step 5 (`../2026-12-18-s17-held/`): not landed, so there is nothing to mutate; its test fails today and passes with its fix, which is its evidence.
- `transform_bench`: a measurement, not a gate; its checksum equality (exit 1 on one differing bit) is checked by the memo cases of `test_hierarchy`, which hold the same oracle.

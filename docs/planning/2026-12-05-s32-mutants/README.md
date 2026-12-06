# S32 mutants: deliberate defects of the new code, and which gate caught each

Run on 5 December 2026 by `/home/user/w1-evidence/S32/mut/run.py` (outside git) in a scratch worktree (`git worktree add /tmp/w1-mut-s32`, removed after), one defect at a time, each built (Release, `-O1`, `SUPERSONIC_WERROR=ON`) and run against `test_physics`, `test_serialize`, `test_determinism`, `test_scenemanager`, `test_undo` and `physics_bench`'s three checksums, and against `test_simdriver` when the five and the bench all passed. A defect that does not compile is not a test result: it is listed with its variant that does. The replay pins, the corpus and the headless gates were NOT run per defect (they need a window and minutes): where only they would see a defect, this table cannot say so.

**Batch 1** ran against `b95a7b5` (the four S32 commits) and found six behaviours that every gate missed (P05, P06, P07, P17, P20, P22), one rounding that differs from the old statement for an 8 Hz tick (S31), one untested display (T16), one dead statement (F03) and, after the table of fields was added to the hash test, thirteen hash fields (H-*) whose omission no test noticed (the marker byte alone already told a non-default block from the default one). Tests for each were written (commits `671079a` and `9e73f63`) and **batch 2** reran them (against `9e73f63`), added the variants of the defects that did not compile, and swept the deletion of one statement at a time from the new functions.

**Batch 4 and 5** are the review pass of S32 (5 December 2026, the tip after its fifth review commit, `2794079`; the log of every run and the harness are in the evidence folder `/home/user/w1-evidence/S32/review/mut/`, outside git). Batch 4: the review's own defects R01 to R12 (the solver plan read once a frame again, which is the major finding itself; a plan that ignores the scene, one step whatever the count, the whole tick as the step; the solver block folded before the two switches; a warning only when two keys are out of range; the rate line's tolerance; IsDefault of the sanitised block; the wake distance read ten per cent too far, and its default mistyped; a fourteenth field added alone; a row of the table addressed to the wrong member); S21 and S22 re-run (the first sitting's rows predate the removal of the writer's early return, and on the tip they are caught by `test_physics` and `test_determinism` only, not by the five suites the old row listed); and the four writer deletions that used to END `test_serialize` IN A SEGMENTATION FAULT with no FAIL line (they are now caught with a summary line and 30 to 59 failures) and the precision-restore variant. Batch 5 re-ran D01, D01b, D03, D04, F01, F04 and T04, whose stored patches no longer applied to the tip (the driver's plan moved into the tick, the table gained a block after it, the writer's early return went): the same defects, with fresh patches, and the same verdicts.

Patches: `patches/<id>.patch`, made with `git diff` against the commit of the batch that last ran the defect. **All of them apply to the tip (`git apply --check` in a scratch worktree, after the S1 review pass's repair below) except F03**: its patch deletes the writer's early return, which a later commit removed as dead code (the row says so), so there is nothing left to apply it to. The review found that the first sitting's note said this only for the F-series; at the tip the stale ones were D01, D01b, D03, D04, F01, F03, F04 and T04, and all but F03 were re-run (batch 5) and their patches replaced. The review's test-side checks are not patches: a defect of a test is not a defect of the engine. **S1 broke eighteen of them again, and its review pass repaired them** (S1's own card recorded two, `D03` and `R03`): the card moved the driver's `physics` and `tracker` statements (an argument each, a tracker statement in the block, a list cleared in the physics block) and added a `LayerNames` writer and reader beside the solver keys, so the context lines of `D01`, `D01b`, `D03`, `D04`, `F05`, `F07`, `F07b`, `F14`, `F14b`, `F15`, `R01` to `R05`, `S29`, `S30` and `X-Writer-precision-restore` no longer matched. Each was regenerated from S32's own definition (its evidence folder), against the S1 review pass's tip (`F05`, `F15` and `X-Writer-precision-restore` re-anchored on text that moved: the writer's last statement is followed by the layer names' writer now, and the reader assigns the layer names after the solver block), applied with `git apply --check`, built and run once more under the S32 gates: **the same verdicts, row by row** (`D01`, `F07` and `F14` do not compile under `SUPERSONIC_WERROR`, as their rows say, and their variants `D01b`, `F07b` and `F14b` are caught; the other fourteen are caught by `test_simdriver`, `test_serialize`, `test_determinism` or `test_physics` as their rows say). The table below is as S32's review left it.

**Totals over the final row of each id** (182 ids): 163 caught (by a test; R10 by the compiler's static_assert; no row cites a bench checksum as the catcher), 18 do not compile under `-Werror` (each has a variant that does, and that is caught), 0 missed by every gate and not equivalent, 1 equivalent (a dead statement), 0 other. The ids that were missed in a batch and caught in a later one appear once, with their last result; the history is in the commit messages of `671079a`, `9e73f63` and `b95a4d1` and, for batches 4 and 5, of the review commits.

Not covered, and why: the Inspector code (`drawSolverRow`, `drawSolverGroup`) is driven by no gate and no suite, so no defect of it can be caught by one; its pure pieces (the table, the rate line, the title, a reset, a count) are the `T` and `X-Reset`, `X-Changed` and `X-Format` rows, and the drawn group was looked at once through `--screenshot-ui` (see the card). The three statements of the review's `textDisabledWrapped` (the style colour pushed, the wrapped text, the colour popped) are in the same case: drawn by no gate, so a deletion of one cannot be caught, and none was run (the wrapped notes were looked at once, see the card). The statements of the new functions that are declarations (the sanitised copy, the squares, the plan, the marker) are not deletable without a compile error and are covered by the deliberate defects that replace what they hold (P01, P11 to P15, D01 to D04, H04b). The replay pins, the corpus and the headless gates were not run per defect.

| Id | Batch | What it breaks | File | Result |
|---|---|---|---|---|
| P01 | 1 | the solver reads the RAW block, not the sanitised copy (a loop bound from code is unclamped) | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P02 | 1 | velocity iterations: the constant 8 again | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P03 | 1 | joint iterations: the constant 4 again | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P04 | 1 | slop: the constant again | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P05 | 2 | correction: the constant in the position push only | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P06 | 2 | correction: the constant in the cached-bounds shift of body A only | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P07 | 2 | correction: the constant in the cached-bounds shift of body B only | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P08 | 1 | rest velocity: the constant in the contact threshold | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P09 | 1 | rest velocity: the constant on the world ground plane | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P10 | 1 | bounce burial: the constant | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P11 | 1 | sleep speeds: the still test reads the constant linear speed squared | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P12 | 1 | sleep speeds: the still test reads the constant angular speed squared | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P13 | 1 | joint wake rule: the constant linear speed squared | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P14 | 1 | joint wake rule: the constant angular speed squared | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P15 | 1 | the two squares swapped: the linear threshold is the angular setting | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P16 | 1 | sleep time: the constant | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P17 | 2 | wake distance: the constant on z only | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P18 | 1 | wake distance: the constant on x only | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P19 | 1 | default restitution: the constant for side A | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P20 | 2 | default restitution: the constant for side B | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P21 | 1 | default friction: the constant for side A | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P22 | 2 | default friction: the constant for side B | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| P23 | 1 | the default material applied to a collider that HAS a material (side A ignores its component) | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| S01 | 1 | velocity iterations not held to 1..64 (no floor) | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize, test_determinism, test_undo |
| S02 | 1 | velocity iterations not held to 1..64 (no ceiling) | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize, test_determinism |
| S03 | 1 | joint iterations ceiling 65 | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize |
| S04 | 1 | joint iterations floor 0 | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize |
| S05 | 1 | nonNegative lets a negative through | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize, test_determinism |
| S06 | 1 | nonNegative keeps a -0 | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_determinism |
| S07 | 1 | finiteOr lets a NaN through | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize, test_determinism |
| S08 | 1 | finiteOr lets an infinity through (NaN only) | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize, test_determinism |
| S09 | 1 | finiteOr returns 0 instead of the field default | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize, test_determinism |
| S10 | 1 | fraction has no upper bound | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize |
| S11 | 1 | fraction keeps a -0 | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| S12 | 1 | the rate floor is 1 Hz | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| S13 | 1 | the rate ceiling is 4800 Hz | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| S14 | 1 | a non-finite rate is 0 | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize, test_determinism |
| S15 | 1 | Sanitised leaves the step rate raw | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize, test_determinism |
| S16 | 1 | Sanitised leaves the correction raw | `src/core/PhysicsSettings.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| S17 | 1 | Sanitised leaves the default restitution raw | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| S18 | 1 | Sanitised leaves the sleep time raw | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize, test_determinism |
| S19 | 1 | Sanitised leaves the wake distance raw | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| S20 | 1 | Sanitised: the burial falls back to the slop default | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| S21 | 4 | IsDefault compares with the wrong field set (always true) | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_determinism |
| S22 | 4 | IsDefault is never true | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize, test_determinism, test_scenemanager, test_undo |
| S23 | 1 | Substeps: truncates instead of rounding | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| S24 | 1 | Substeps: no floor of one step | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| S25 | 1 | Substeps: no ceiling | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| S26 | 1 | Substeps: reads the raw rate | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| S27 | 1 | Substeps: a bad tick is not replaced | `src/core/PhysicsSettings.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| S28 | 1 | Substeps: a negative tick is kept (only non-finite replaced) | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| S29 | 1 | Substeps: the step is the tick, not the tick over the count | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| S30 | 1 | Substeps: the step is 1/stepHz, not the tick over the count | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| S31 | 2 | Substeps: the ratio multiplies (tick * rate) instead of dividing by the step | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| T01 | 1 | two rows swapped: Slop addresses the correction | `src/core/SolverSettingsFields.hpp` | caught: test_physics, test_serialize, test_scenemanager, test_undo |
| T02 | 1 | a key misspelt | `src/core/SolverSettingsFields.hpp` | caught: test_physics, test_serialize |
| T03 | 1 | burial not Advanced | `src/core/SolverSettingsFields.hpp` | caught: test_physics |
| T04 | 5 | the step rate row ranges 1..480 | `src/core/SolverSettingsFields.hpp` | caught: test_physics |
| T05 | 1 | the iteration row ranges 0..64 | `src/core/SolverSettingsFields.hpp` | caught: test_physics |
| T06 | 1 | SolverFieldValue reads an int row as 0 | `src/core/SolverSettingsFields.cpp` | caught: test_physics, test_serialize, test_undo |
| T07 | 1 | SolverFieldIsDefault is always true for an int row | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| T08 | 1 | ResetSolverField resets the wrong kind (a float row is not reset) | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| T09 | 1 | ResetSolverField resets everything | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| T10 | 1 | SolverFieldsChanged ignores advancedOnly | `src/core/SolverSettingsFields.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| T11 | 1 | SolverFieldsChanged counts the Advanced rows only | `src/core/SolverSettingsFields.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| T12 | 1 | EffectiveSolverRate reports the requested rate | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| T13 | 1 | EffectiveSolverRate reports the tick as the step | `src/core/SolverSettingsFields.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| T14 | 1 | FormatSolverRate never says what was asked for | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| T15 | 1 | FormatSolverRate always says what was asked for | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| T16 | 2 | FormatSolverRate asks about the raw rate | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| T17 | 1 | FormatSolverRate: no plural | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| T18 | 1 | SolverGroupTitle never counts | `src/core/SolverSettingsFields.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| F01 | 5 | the writer writes the raw block, not the sanitised one | `src/core/SceneSerializer.cpp` | caught: test_serialize, test_undo |
| F02 | 1 | the writer writes every key when any differs | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| F03 | 1 | the writer never writes the default-block early return (writes the block always: keys of a default block) | `src/core/SceneSerializer.cpp` | MISSED BY EVERY GATE, and equivalent: with the per-key comparison the early return changes nothing the stream or the file can show; the statement was dead and is removed (671079a) |
| F04 | 5 | the writer keeps six digits | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| F05 | 1 | the writer does not put the precision back | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| F06 | 1 | the writer writes an int row through the float member | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| F07 | 1 | the writer is not called | `src/core/SceneSerializer.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| F08 | 1 | the reader does not sanitise | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| F09 | 1 | the reader never warns | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| F10 | 1 | the reader warns for every load | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| F11 | 1 | the reader warns once per key | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| F12 | 1 | the reader reads an int key with the float reader (truncating a fraction differently: 8.9 -> 9) | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| F13 | 1 | the reader ignores the default fallback (a missing key is 0) | `src/core/SceneSerializer.cpp` | caught: test_serialize, test_determinism, test_scenemanager, test_undo |
| F14 | 1 | the load does not assign the block (inherits the last scene) | `src/core/SceneSerializer.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| F15 | 1 | the load assigns the block only when the scene has a Physics block | `src/core/SceneSerializer.cpp` | caught: test_serialize, test_scenemanager |
| H01 | 1 | the hash folds the block at the defaults | `src/core/StateHash.cpp` | caught: test_determinism |
| H02 | 1 | the hash never folds the block | `src/core/StateHash.cpp` | caught: test_determinism |
| H03 | 1 | the hash folds the raw block | `src/core/StateHash.cpp` | caught: test_determinism |
| H04 | 1 | no marker byte | `src/core/StateHash.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| H05 | 2 | the iteration counts are folded as one byte each | `src/core/StateHash.cpp` | caught: test_determinism |
| H06 | 2 | the two counts swapped | `src/core/StateHash.cpp` | caught: test_determinism |
| H-velocityIterations | 1 | the hash omits velocityIterations | `src/core/StateHash.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| H-jointIterations | 1 | the hash omits jointIterations | `src/core/StateHash.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| H-slop | 2 | the hash omits slop | `src/core/StateHash.cpp` | caught: test_determinism |
| H-correction | 2 | the hash omits correction | `src/core/StateHash.cpp` | caught: test_determinism |
| H-restVelocity | 2 | the hash omits restVelocity | `src/core/StateHash.cpp` | caught: test_determinism |
| H-bounceBurial | 2 | the hash omits bounceBurial | `src/core/StateHash.cpp` | caught: test_determinism |
| H-sleepLinearVelocity | 2 | the hash omits sleepLinearVelocity | `src/core/StateHash.cpp` | caught: test_determinism |
| H-sleepAngularVelocity | 2 | the hash omits sleepAngularVelocity | `src/core/StateHash.cpp` | caught: test_determinism |
| H-sleepTime | 2 | the hash omits sleepTime | `src/core/StateHash.cpp` | caught: test_determinism |
| H-sleepWakeDistance | 2 | the hash omits sleepWakeDistance | `src/core/StateHash.cpp` | caught: test_determinism |
| H-defaultFriction | 2 | the hash omits defaultFriction | `src/core/StateHash.cpp` | caught: test_determinism |
| H-defaultRestitution | 2 | the hash omits defaultRestitution | `src/core/StateHash.cpp` | caught: test_determinism |
| H-stepHz | 2 | the hash omits stepHz | `src/core/StateHash.cpp` | caught: test_determinism |
| H07 | 2 | the hash folds slop twice and omits correction | `src/core/StateHash.cpp` | caught: test_determinism |
| H08 | 2 | the fold is skipped when the switches are on | `src/core/StateHash.cpp` | caught: test_determinism |
| D01 | 5 | the driver ignores the scene (always the defaults) | `src/core/SimulationDriver.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| D03 | 5 | the driver runs the count but at the tick length, not the shared step | `src/core/SimulationDriver.cpp` | caught: test_simdriver |
| D04 | 5 | the driver runs one step whatever the count | `src/core/SimulationDriver.cpp` | caught: test_simdriver |
| S16b | 2 | Sanitised leaves the correction raw (the helper kept used) | `src/core/PhysicsSettings.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| S27b | 2 | Substeps: a bad tick is not replaced (the fallback kept used) | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| T10b | 2 | SolverFieldsChanged ignores advancedOnly | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| T11b | 2 | SolverFieldsChanged counts the Advanced rows only | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| T13b | 2 | EffectiveSolverRate reports the tick as the step | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| T18b | 2 | SolverGroupTitle never counts | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| F07b | 2 | the writer is not called (it is called with the defaults) | `src/core/SceneSerializer.cpp` | caught: test_serialize, test_scenemanager, test_undo |
| F14b | 2 | the load does not read the keys | `src/core/SceneSerializer.cpp` | caught: test_serialize, test_scenemanager, test_undo |
| H04b | 2 | no marker byte (kept used) | `src/core/StateHash.cpp` | caught: test_determinism |
| H-velocityIterationsb | 2 | the hash omits velocityIterations | `src/core/StateHash.cpp` | caught: test_determinism |
| H-jointIterationsb | 2 | the hash omits jointIterations | `src/core/StateHash.cpp` | caught: test_determinism |
| D01b | 5 | the driver ignores the scene (always the defaults) | `src/core/SimulationDriver.cpp` | caught: test_simdriver |
| X-Sanitised-velocityIterations | 2 | statement deleted: safe.velocityIterations = std::clamp(velocityIterations, 1, 64); | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize, test_determinism, test_undo |
| X-Sanitised-jointIterations | 2 | statement deleted: safe.jointIterations = std::clamp(jointIterations, 1, 64); | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize |
| X-Sanitised-slop | 2 | statement deleted: safe.slop = nonNegative(slop, defaults.slop); | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize, test_determinism |
| X-Sanitised-correction | 2 | statement deleted: safe.correction = fraction(correction, defaults.correction); | `src/core/PhysicsSettings.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| X-Sanitised-restVelocity | 2 | statement deleted: safe.restVelocity = nonNegative(restVelocity, defaults.restVelocity); | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| X-Sanitised-bounceBurial | 2 | statement deleted: safe.bounceBurial = nonNegative(bounceBurial, defaults.bounceBurial); | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| X-Sanitised-sleepLinearVelocity | 2 | statement deleted: safe.sleepLinearVelocity = nonNegative(sleepLinearVelocity, defaults.sleepLinearVelocity); | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| X-Sanitised-sleepAngularVelocity | 2 | statement deleted: safe.sleepAngularVelocity = nonNegative(sleepAngularVelocity, defaults.sleepAngularVelocit | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| X-Sanitised-sleepTime | 2 | statement deleted: safe.sleepTime = nonNegative(sleepTime, defaults.sleepTime); | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize, test_determinism |
| X-Sanitised-sleepWakeDistance | 2 | statement deleted: safe.sleepWakeDistance = nonNegative(sleepWakeDistance, defaults.sleepWakeDistance); | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| X-Sanitised-defaultFriction | 2 | statement deleted: safe.defaultFriction = nonNegative(defaultFriction, defaults.defaultFriction); | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| X-Sanitised-defaultRestitution | 2 | statement deleted: safe.defaultRestitution = nonNegative(defaultRestitution, defaults.defaultRestitution); | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| X-Sanitised-stepHz | 2 | statement deleted: safe.stepHz = rate(stepHz); | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize, test_determinism |
| X-Reset-int | 2 | statement deleted: settings.*field.integer = defaults.*field.integer; | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| X-Reset-real | 2 | statement deleted: settings.*field.real = defaults.*field.real; | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| X-Changed-inc | 2 | statement deleted: if ((!advancedOnly // field.advanced) && !SolverFieldIsDefault(field, settings)) ++changed | `src/core/SolverSettingsFields.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| X-Format-snprintf1 | 2 | statement deleted: std::snprintf(line, sizeof(line), "Game tick %.1f Hz. Solver: %d step%s a tick, %.1f Hz",  | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| X-Format-asked | 2 | statement deleted: std::snprintf(line, sizeof(line), " (asked for %.1f Hz: the tick is shared out in whole st | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| X-Format-append | 2 | statement deleted: text += line; | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| X-Writer-key | 4 | statement deleted: file << ", \"" << field.key << "\": "; | `src/core/SceneSerializer.cpp` | caught: test_serialize, test_scenemanager, test_undo |
| X-Writer-int | 4 | statement deleted: file << used.*field.integer; | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| X-Writer-real | 4 | statement deleted: file << used.*field.real; | `src/core/SceneSerializer.cpp` | caught: test_serialize, test_scenemanager, test_undo |
| X-Writer-skip | 4 | statement deleted: if (SolverFieldValue(field, used) == SolverFieldValue(field, defaults)) continue; | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| X-Reader-int | 2 | statement deleted: raw.*field.integer = asI32(value.AsNumber(static_cast<double>(defaults.*field.integer))); | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| X-Reader-real | 2 | statement deleted: raw.*field.real = value.AsFloat(defaults.*field.real); | `src/core/SceneSerializer.cpp` | caught: test_serialize, test_scenemanager, test_undo |
| X-Reader-changed-comma | 3 | statement deleted: the separator between the keys the warning names | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| X-Reader-changed-name | 3 | statement deleted: the key name added to the warning | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| X-Reader-count | 2 | statement deleted: ++count; | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| X-Reader-continue | 2 | statement deleted: if (was == SolverFieldValue(field, safe)) continue; | `src/core/SceneSerializer.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| X-Hash-marker | 2 | statement deleted: hash = mix(hash, &kSolverMarker, 1); | `src/core/StateHash.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| X-Hash-slop | 2 | statement deleted: hash = mixFloat(hash, solver.slop); | `src/core/StateHash.cpp` | caught: test_determinism |
| X-Hash-correction | 2 | statement deleted: hash = mixFloat(hash, solver.correction); | `src/core/StateHash.cpp` | caught: test_determinism |
| X-Hash-restVelocity | 2 | statement deleted: hash = mixFloat(hash, solver.restVelocity); | `src/core/StateHash.cpp` | caught: test_determinism |
| X-Hash-bounceBurial | 2 | statement deleted: hash = mixFloat(hash, solver.bounceBurial); | `src/core/StateHash.cpp` | caught: test_determinism |
| X-Hash-sleepLinearVelocity | 2 | statement deleted: hash = mixFloat(hash, solver.sleepLinearVelocity); | `src/core/StateHash.cpp` | caught: test_determinism |
| X-Hash-sleepAngularVelocity | 2 | statement deleted: hash = mixFloat(hash, solver.sleepAngularVelocity); | `src/core/StateHash.cpp` | caught: test_determinism |
| X-Hash-sleepTime | 2 | statement deleted: hash = mixFloat(hash, solver.sleepTime); | `src/core/StateHash.cpp` | caught: test_determinism |
| X-Hash-sleepWakeDistance | 2 | statement deleted: hash = mixFloat(hash, solver.sleepWakeDistance); | `src/core/StateHash.cpp` | caught: test_determinism |
| X-Hash-defaultFriction | 2 | statement deleted: hash = mixFloat(hash, solver.defaultFriction); | `src/core/StateHash.cpp` | caught: test_determinism |
| X-Hash-defaultRestitution | 2 | statement deleted: hash = mixFloat(hash, solver.defaultRestitution); | `src/core/StateHash.cpp` | caught: test_determinism |
| X-Hash-stepHz | 2 | statement deleted: hash = mixFloat(hash, solver.stepHz); | `src/core/StateHash.cpp` | caught: test_determinism |
| X-Writer-precision-restore | 4 | statement deleted: the stream precision is not put back after the solver keys | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| S16c | 3 | Sanitised leaves the correction raw (the helper kept used) | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize |
| X-Sanitised-correction-b | 3 | statement deleted: Sanitised does not touch the correction (the helper kept used) | `src/core/PhysicsSettings.cpp` | caught: test_physics, test_serialize |
| X-Changed-inc-b | 3 | statement deleted: SolverFieldsChanged counts nothing (the parameters kept used) | `src/core/SolverSettingsFields.cpp` | does not compile under SUPERSONIC_WERROR (an unused name); see the variant |
| X-Reader-continue-b | 3 | statement deleted: the reader names every key, changed or not (the variable kept used) | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| X-Changed-inc-c | 3 | statement deleted: SolverFieldsChanged counts nothing (the parameters and the loop variable kept used) | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| R01 | 4 | the solver plan is read ONCE A FRAME again (the defect the review found): a rate written inside a tick applies at the next frame | `src/core/SimulationDriver.cpp` | caught: test_simdriver |
| R02 | 4 | the driver ignores the scene (always the defaults), in the per-tick plan | `src/core/SimulationDriver.cpp` | caught: test_simdriver |
| R03 | 4 | every substep takes the whole tick as its step | `src/core/SimulationDriver.cpp` | caught: test_simdriver |
| R04 | 4 | the substep count is always one | `src/core/SimulationDriver.cpp` | caught: test_simdriver |
| R05 | 4 | the solver block is folded BEFORE the two switches (E13 of the review) | `src/core/StateHash.cpp` | caught: test_determinism |
| R06 | 4 | the load warns only when two or more keys were out of range (E30) | `src/core/SceneSerializer.cpp` | caught: test_serialize |
| R07 | 4 | the "asked for" tolerance of the rate line is 5 Hz, not 0.05 (E24) | `src/core/SolverSettingsFields.cpp` | caught: test_physics |
| R08 | 4 | IsDefault compares the SANITISED block, not the stored one (E29) | `src/core/PhysicsSettings.cpp` | caught: test_physics |
| R09 | 4 | the solver reads the wake distance 10 per cent too far (the default literal untouched, so only a behaviour can see it) | `src/core/PhysicsSystem.cpp` | caught: test_physics |
| R10 | 4 | a fourteenth field is added to SolverSettings and nothing else (no row, no key, no fold, no rule) | `src/core/PhysicsSettings.hpp` | caught by the compiler: the two static_asserts of the headers fail the build |
| R11 | 4 | the wake distance default is 1.1e-4 (the literal) | `src/core/PhysicsSettings.hpp` | caught: test_physics, test_determinism |
| R12 | 4 | a row of the table is addressed to the wrong member (the Slop row reads the correction) | `src/core/SolverSettingsFields.hpp` | caught: test_physics, test_serialize, test_scenemanager, test_undo |

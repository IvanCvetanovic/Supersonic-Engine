# X6 mutants and statement sweeps

Written for [card X6](../2026-11-27-plan/cards/X6.md), 18 December 2026, by the cloud session that built it (GCC 13.3, Release, `SUPERSONIC_WERROR=ON`). **78 hand-made mutants** (one defect each, kept as the patch that makes it: 62 from the build, 16 from the review pass, section "The review pass" below) and **statement-deletion sweeps** over the code the card added to `ParticleSystem.cpp`, `ScriptEmitterBlock.cpp`, `TransformSystem.cpp`, `RenderSystem.cpp`, `ComponentCodec.cpp` and `EmitterInspector.cpp`. They were run against a scratch worktree of the branch (`git worktree add /tmp/w3-mut-x6`, its own build tree), never against the branch itself, and the worktree was removed afterwards. Nothing in this folder is built by CMake.

The point of both is the one `AGENTS.md` makes about the replay checks: a gate that cannot fail is the failure this repository has shipped before. A mutant no suite notices is a missing test, and that is what the first pass found, four times; the sweeps found more. Each is in its own section below with the case that now kills it.

## How to read it

- `<id>.patch`: the one-defect change, as `git diff` of the scratch tree against the commit it was made at (the first pass at `8aad9a1`, the second at `9e0b67a`, the review pass at `3c0472b`, which is also the commit the five that had stopped applying were re-made at: `rs02` and `rs03` after `CountRefusedParticles` existed, `sw01`, `sw03` and `sw06` after the review pass moved the prewarm's arithmetic into `PlanPrewarm`). `git apply` it to a checkout of that commit to reproduce. **Every one of the 78 passes `git apply --check` at the tip of the review pass** (`for p in *.patch; do git apply --check $p; done` from the repository root), which the build's own 62 did not: the reviewers found `rs02` and `rs03` already stale.
- `harness/mutate.py` and the `mutants*.json` specs (`id`, `file`, `old`, `new`, the suites to run first and the ones to run if those pass) are the harness: it applies a mutant (the old text must occur exactly once), builds the suites, runs them, records the first one that failed and reverts. The statement sweep (`harness/sweep.py`) deletes one complete statement at a time from a range of lines (a statement is the lines up to the next `;`, comments and blank lines are skipped), builds, and runs the suites with `timeout -s KILL 90`: **killed** is a suite that failed, **alive** is a build that every suite passed, **nobuild** is a deletion that does not compile (a declaration whose name is used later: not a mutant, and not counted as one). Both scripts have the paths of the box they ran on at the top (`/tmp/w3-mut-x6`, `/home/user/w3-evidence/X6/`); the evidence logs are not in git.
- The suites a mutant is held to, in order: `test_emitters` and `test_particles` first (the emitter's behaviour), then `test_emitterui`, `test_serialize`, `test_undo`, `test_scriptabi`, `test_scripts` and `GameScripts`, `test_draworder`, `test_speed`, and `test_activation` for the one that asked it.
- A suite run by `ctest` has a 300-second limit that `--timeout` does not shorten, which is how one sweep sat on a statement (`return draws;` deleted: an endless loop) for five minutes; the sweep runs the binary under `timeout -s KILL` instead.

## The first 62 mutants

First pass: 48 mutants, **44 caught at once, 4 survived** (`pm26`, `ei01`, `ei04`, `ei05`) and one spec error (`ts01`, whose text occurs twice). Second pass: the 4 survivors, the mutants the sweeps asked for (`sw01` to `sw07`, `tr01` to `tr03`, `ts01`), `rs03` and `rs04` (what `CountRefusedParticles` is for) and `ac01`: **all caught**. The "caught by" column is the first suite that failed.

| Mutant | File | What it breaks | Caught by |
|---|---|---|---|
| pm01-burst-window-closed | ParticleSystem.cpp | a burst at a window's end also fires in the next window (twice) | test_emitters |
| pm02-burst-window-open-late | ParticleSystem.cpp | a burst at exactly the start of a window (time 0) never fires | test_emitters |
| pm03-burst-zero-cycles | ParticleSystem.cpp | a burst with zero cycles fires nothing (it must be one) | test_emitters |
| pm04-accumulator-debt | ParticleSystem.cpp | a negative rate leaves a debt the next positive rate repays before its first spawn | test_emitters |
| pm05-accumulator-nan | ParticleSystem.cpp | a NaN accumulator reaches a float-to-int conversion | test_emitters |
| pm06-sphere-fill-by-radius | ParticleSystem.cpp | a filled sphere is uniform in radius, not in volume (clusters at the centre) | test_emitters |
| pm07-box-face-pick | ParticleSystem.cpp | a box shell picks the wrong face for a draw (faces get another share of the area) | test_emitters |
| pm08-shape-not-rotated | ParticleSystem.cpp | a shape ignores the emitter's rotation | test_emitters |
| pm09-velocity-not-rotated | ParticleSystem.cpp | a direction ignores the emitter's rotation | test_emitters |
| pm10-seed-reads-run-seed | ParticleSystem.cpp | a seeded emitter's fountain depends on the run seed again | test_particles |
| pm11-parented-origin-local | ParticleSystem.cpp | a parented emitter is born at its local position (the step 1 defect) | test_emitters |
| pm12-play-restarts-playing | ParticleSystem.cpp | Play on a playing emitter restarts the run (a script calling it every tick) | test_emitters |
| pm13-stop-clears-air | ParticleSystem.cpp | Stop kills the live particles instead of letting them finish | test_emitters |
| pm14-burst-wraps | ParticleSystem.cpp | pending bursts wrap around at 2^32 instead of saturating | test_emitters |
| pm15-circle-in-xz | ParticleSystem.cpp | a circle lies in XZ, not the XY plane the card and the header say | test_emitters |
| pm16-hemisphere-both-halves | ParticleSystem.cpp | a hemisphere is a whole sphere | test_emitters |
| pm17-loop-does-not-wrap | ParticleSystem.cpp | a looping emitter does not go back to time 0 at the end of its run | test_emitters |
| pm18-prewarm-non-looping | ParticleSystem.cpp | a one-shot emitter is prewarmed (it has nothing to be warm for) | test_emitters |
| pm19-paused-keeps-moving | ParticleSystem.cpp | a paused emitter's live particles keep moving | test_emitters |
| pm20-reset-keeps-spawn-count | ParticleSystem.cpp | a runtime reset keeps the fountain's position in its sequence | test_emitters |
| pm21-spread-ignores-angle | ParticleSystem.cpp | Spread's cap does not depend on the angle | test_emitters |
| pm22-orientation-unguarded | ParticleSystem.cpp | a zero-scale or NaN matrix gives a NaN orientation | test_emitters |
| pm23-shape-counter-aliases | ParticleSystem.cpp | the shape stream's counters overlap between spawns | test_particles |
| pm24-spawn-counter-stuck | ParticleSystem.cpp | every particle of a frame is the same spawn (one particle, copied) | test_emitters |
| pm25-pending-burst-needs-playing | ParticleSystem.cpp | a burst asked of an idle or stopped emitter is never thrown | test_emitters |
| pm26-stop-keeps-prewarm | ParticleSystem.cpp | a prewarm owed by a run that was stopped before its first update stays owed (found alive by the first pass) | test_emitters (first pass: SURVIVED; killed by a new case) |
| pm27-legacy-counter | ParticleSystem.cpp | the Legacy velocity's y draw is the x draw's | test_particles |
| pm28-cone-rim-inside | ParticleSystem.cpp | a cone shell is half way to the rim | test_emitters |
| pm29-burst-first-cycle-interval | ParticleSystem.cpp | a burst whose interval is NaN loses its first cycle | test_emitters |
| pm30-rectangle-shell-sides | ParticleSystem.cpp | a rectangle's perimeter has only its +X side | test_emitters |
| rs01-fit-off-by-one | RenderSystem.cpp | the record buffer is asked for one more particle than it has room for | test_emitters |
| rs02-refused-miscounted | RenderSystem.cpp | every gathered particle is reported as refused | test_emitters |
| sb01-script-burst-negative | ScriptEmitterBlock.cpp | a script's burst of -1 asks for four billion particles | test_scriptabi |
| sb02-script-pause-is-stop | ScriptEmitterBlock.cpp | a script's pause stops the emitter | test_scriptabi |
| sb03-script-swapped-slots | ScriptEmitterBlock.cpp | stop and clear are in each other's slots | test_scriptabi |
| sb04-script-null-registry | ScriptEmitterBlock.cpp | a null opaque is dereferenced | test_scriptabi |
| pl01-play-keeps-preview | PlayMode.cpp | a pool built by the Edit-mode preview reaches Play | test_particles |
| cc01-bursts-always-written | ComponentCodec.cpp | a default emitter saves an empty "Bursts" array (new bytes) | test_serialize |
| cc02-burst-separator | ComponentCodec.cpp | a burst list starts with a comma (not JSON) | test_serialize |
| cc03-seed-always-written | ComponentCodec.cpp | a default emitter saves "Seed": 0 | test_serialize |
| cc04-burst-cap-off-by-one | ComponentCodec.cpp | a scene with too many bursts keeps one more than the cap | test_serialize |
| cc05-shell-default-wrong | ComponentCodec.cpp | a scene without "ShapeShell" loads with the shell on | test_serialize |
| ei01-drag-not-clamped | EmitterInspector.cpp | a typed negative rate or lifetime is accepted (found alive by the first pass) | test_emitterui (first pass: SURVIVED; killed by a new case) |
| ei02-rate-ceiling-100 | EmitterInspector.cpp | Emit Rate is held to 100 again | test_emitterui |
| ei03-drive-stale-selection | EmitterInspector.cpp | a destroyed or emptied selection stays "previewed" (the defect the first run of test_emitterui found) | test_emitterui |
| ei04-add-burst-past-cap | EmitterInspector.cpp | the Add button offers one burst more than the scene reader keeps (found alive by the first pass) | test_emitterui (first pass: SURVIVED; killed by a new case) |
| ei05-remove-first | EmitterInspector.cpp | the trash can removes the first burst, not the one clicked (found alive by the first pass) | test_emitterui (first pass: SURVIVED; killed by a new case) |
| ei06-end-keeps-preview | EmitterInspector.cpp | ending a preview leaves the pool and the play state in the component | test_emitterui |
| sw01-prewarm-no-integration | ParticleSystem.cpp | a prewarm throws its particles and ages none of them (found alive by the sweep) | test_emitters |
| sw02-prewarm-every-frame | ParticleSystem.cpp | a prewarm is played again at every frame, two more seconds each time (found alive by the sweep) | test_emitters |
| sw03-prewarm-any-lifetime | ParticleSystem.cpp | a NaN, infinite or negative lifetime is prewarmed, and sets the run's clock to it (found alive by the sweep) | test_emitters |
| sw04-reset-keeps-accumulator | ParticleSystem.cpp | a reset keeps the fraction of a particle the accumulator held (found alive by the sweep) | test_emitters |
| sw05-reset-keeps-prewarm-owed | ParticleSystem.cpp | a reset keeps the prewarm a run was owed (found alive by the sweep) | test_emitters |
| sw06-preview-bad-frame | ParticleSystem.cpp | a preview of NaN or negative seconds steps the emitter (found alive by the sweep) | test_emitters |
| sw07-update-bad-frame | ParticleSystem.cpp | an update of NaN or negative seconds steps every emitter (found alive by the sweep) | test_emitters |
| tr01-world-no-transform | TransformSystem.cpp | CurrentWorldMatrix of an entity with no transform dereferences null (found alive by the sweep) | test_emitters |
| tr02-world-unparented-composes | TransformSystem.cpp | an unparented entity is the identity times its model matrix (a negative zero becomes a positive one; found alive by the sweep) | test_emitters |
| tr03-world-loop-runs-on | TransformSystem.cpp | a loop in the hierarchy is composed round to the chain's limit (found alive by the sweep) | test_emitters |
| ts01-chain-order | TransformSystem.cpp | the parent chain is composed child-first | test_emitters |
| rs03-refused-not-in-dropped | RenderSystem.cpp | refused particles are not added to Dropped draws (the row the speed gate holds at zero; found alive by the first pass) | test_emitters |
| rs04-refused-not-counted-apart | RenderSystem.cpp | refused particles are not counted in particlesDropped | test_emitters |
| ac01-switched-off-emitter-runs | ParticleSystem.cpp | a switched-off emitter (`Active` false on it or an ancestor) is still updated | test_activation |


## The review pass (a second reading of steps 1 to 5, 18 December 2026)

Two independent reviewers read the card's steps 1 to 5 and reported 12 findings; the ones that were behaviour got a failing case first (see the card's "review and fix pass") and then these mutants, one defect at a time, against the scratch worktree at `3c0472b`. **16 new mutants: 15 caught at once, 1 equivalent.** One of them (`pw04`) SURVIVED when it was first run, at `cb518d1` (the commit before the case that kills it), and the case was written for it: that is the order in which it was run, and `3c0472b` is the commit with the case. The five patches re-made at `3c0472b` (above) were caught as before.

| Mutant | File | What it breaks | Caught by |
|---|---|---|---|
| pw01-prewarm-span-uncapped | ParticleSystem.cpp | a lifetime past ten minutes is played whole: steps of 1e27 seconds throw every particle to infinity | test_emitters |
| pw02-prewarm-work-uncapped | ParticleSystem.cpp | the steps are not cut by the work budget: a million-slot pool is played in 600 steps (three seconds) | test_emitters (its first spelling did not build, an unused variable under `-Werror`; the kept patch is the compiling one) |
| pw03-prewarm-pool-size-ignored | ParticleSystem.cpp | the budget is divided by one slot whatever the pool | test_emitters (first spelling did not build either) |
| pw04-prewarm-no-minimum-step | ParticleSystem.cpp | a pool whose slots alone pass the budget is played in no steps | test_emitters, **after** `3c0472b`; at `cb518d1` it SURVIVED (a pool of 2^26 slots is unreachable through the system, whose pool is held to 2^20, and `PlanPrewarm` is public) |
| pw05-prewarm-budget-doubled | ParticleSystem.hpp | the work budget is 2^26, not 2^25 | test_emitters |
| pv01-preview-ignores-activation | ParticleSystem.cpp | a switched-off emitter is previewed | test_emitters |
| pv02-preview-checks-self-only | ParticleSystem.cpp | an emitter under a switched-off parent is previewed (`IsActiveSelf`) | test_emitters |
| dr01-dropped-spawn-counted | ParticleSystem.cpp | a spawn that finds the pool full is counted as made (the fountain's sequence runs ahead of its particles) | test_emitters (the dropped-spawn case and the pool cases that count spawns) |
| cn01-count-wraps | ComponentCodec.cpp | a burst's Count of -5 is four billion again | test_serialize |
| cn02-cycles-wraps | ComponentCodec.cpp | a burst's Cycles of -1 is four billion again | test_serialize |
| cn03-count-saturates-late | JsonInts.hpp | exactly 2^32 reaches the out-of-range conversion (0 on x86) | test_serialize |
| cn04-count-never-saturates | JsonInts.hpp | 1e10 is 1410065408 | test_serialize |
| cn05-count-negative-reaches-cast | JsonInts.hpp | a negative count is converted, not none | test_serialize |
| cn06-count-boundary-equivalent | JsonInts.hpp | **equivalent**: the saturation boundary moved from 2^32 - 1 to 2^32; between the two the conversion gives 4294967295 either way, so no input tells them apart (it was the first spelling of `cn03`, which survived for that reason and was re-made one unit further out) | none, by construction |
| sp01-sample-count-unclamped | SampleScripts.cpp | the sample's count is converted to an int unchecked | test_scripts (through the real plugin) |
| sp02-sample-count-nan | SampleScripts.cpp | a NaN count becomes the ceiling (`fmin` returns the number) | test_scripts |

**Statement sweeps over what the review pass added** (the harness's `sweep.py`, one statement deleted at a time): `PlanPrewarm` and `Prewarm` (the two statements that build are killed by `test_emitters`; the six that do not build are declarations whose names are used below, and the behaviour of each is a mutant above), the head of `Preview` (all three that build are killed by `test_emitters`: the frame guard, the activation guard, the missing-component guard) and `asCount` (both statements that build are killed by `test_serialize`). Nothing was left alive. The `Count` and `Cycles` lines of the reader and the sample's cast are `cn01`, `cn02`, `sp01` and `sp02`.

**The review pass's other findings need no mutant** (wording, a floor, the stale patches, a documentation sentence); the floor of `test_emitterui` is checked by the suite itself (`TEST_MAIN` fails if it runs fewer checks than the floor).

## The mutants the first pass did not kill, and what killed them

| Mutant | Why no case saw it | The case that now fails it |
|---|---|---|
| `pm26-stop-keeps-prewarm` | A prewarm owed by a run that was stopped before its first update stayed owed, so a Play after a Stop threw a second prewarm. Nothing stopped an emitter before it ever updated. | `test_emitters`: Stop cancels a prewarm that was owed (in the play-control case) |
| `ei01-drag-not-clamped` | `ImGuiSliderFlags_AlwaysClamp` is what makes a number TYPED into a drag obey its floor, and the case only dragged. | `test_emitterui`: `testATypedValueObeysTheFloorToo` (Ctrl+click, typed text, Enter: a typed -5 is held to 0, a typed 500 and 30 stay) |
| `ei04-add-burst-past-cap` | The Add button was never pressed at the cap. | `testTheAddButtonStopsWhereTheSceneReaderStops` (a 9000-pixel window, 255 bursts, one press adds the 256th and the next adds none) |
| `ei05-remove-first` | The trash can was only pressed on the first row, where "removes the first" is right. | the middle row is pressed first and the survivors' counts are named (11, 22, 33 become 11, 33, then 33) |

## The second pass

- `sw01` to `sw07`, `pm26`: the first statement sweep of `ParticleSystem.cpp` left 20 statements alive (below). Seven of them were behaviour no case looked at, each made a mutant and given a case: a prewarm that integrates (`sw01`: the pool a prewarm leaves is the steps of the run it replaces), is played once (`sw02`), refuses a lifetime that is zero, negative, infinite or not a number (`sw03`), a reset that forgets the fraction of a particle the accumulator held (`sw04`) and a prewarm owed (`sw05`), and a frame that is not a time (NaN, negative, zero) changing nothing in `Preview` (`sw06`) and in `Update` (`sw07`).
- `tr01` to `tr03`, `ts01`: the sweep of `CurrentWorldMatrix` (an entity with no transform, an unparented one that is its own model matrix to the bit, a loop in the hierarchy that is walked round once) and the order the parent chain is composed in. `testCurrentWorldMatrixAtItsEdges`.
- `rs03`, `rs04`: the count of the refused particles was inline in `RenderSystem::Render`, where a suite cannot reach it without a device. It is now `RenderSystem::CountRefusedParticles(Stats&, const ParticleRecordFit&)`, which `Render` calls, and `testTheRefusedParticlesAreCountedInBothCounters` calls the same function. A refactor made for a test, with no change to what is counted. The real run of 100,000 live particles on lavapipe (`Dropped draws: 34473`, the one log line) is in the handoff.
- `ac01`: the statement the sweep said test_activation covers (the switched-off emitter is skipped) was not in the sweep's list of suites; the mutant shows it is.

## The sweeps

A statement is one complete statement: from the first line after the last `;`, `{`, `}` or `:` to the next `;`. It is deleted from the scratch worktree, the suites are built and run, and the file is put back. The tables give the totals and then every statement that stayed alive on the first run, with what became of it: a case written for it (the run is then repeated with the new cases, and the result is in the table: **killed**), or the reason it is not a mutant that matters.

| Sweep | Statements | Killed | Alive | Not a mutant (does not build) |
|---|---|---|---|---|
| `ParticleSystem.cpp` lines 22 to 584 (everything the card added and the code it changed) | 253 | 125 | 20 | 108 |
| `ScriptEmitterBlock.cpp` (the whole file) | 12 | 9 | 1 | 2 |
| `TransformSystem.cpp` 160 to 190 (`CurrentWorldMatrix`) | 14 | 6 | 3 | 5 |
| `RenderSystem.cpp` (`ParticlesThatFit`) | 3 | 1 | 0 | 2 |
| `EmitterInspector.cpp` lines 20 to 243 (the whole file) | 128 | 41 | 73 | 14 |
| `ComponentCodec.cpp` the shape and direction words (168 to 210) | 28 | 14 | 12 | 2 |
| `ComponentCodec.cpp` the emitter writer (924 to 982) | 27 | 24 | 0 | 3 |
| `ComponentCodec.cpp` the emitter reader (1760 to 1810) | 32 | 24 | 3 | 5 |

Each statement was held first to the suite that owns that file (`test_emitters` and `test_particles` for the system, `test_emitterui` for the inspector, `test_serialize` for the codec), and, if that passed, to the others (`test_undo`, `test_emitters`, `test_emitterui`, `test_activation` where the sweep says so).

### `ParticleSystem.cpp`

253 statements; 108 deleted statements do not build (a declaration whose name is used below it), 125 were killed, 20 were alive. The 20, at `9e0b67a`:

| Statement (lines) | Result | Disposition |
|---|---|---|
| `if (axis == 2 && !(areaZ > 0.0f)) axis = areaY > 0.0f ? 1 : 0;` (153-153) | alive | EQUIVALENT: a guard for a face with no area. `t = u * total` is strictly below `total` (u is at most 1 - 2^-24 and that product is at least half an ulp under `total`, so it rounds below it; 200,000 random sets of areas in float agree), so axis 2 is reached only when the third face has area. |
| `break;` (197-197) | alive | EQUIVALENT: the last `break;` of a switch, which falls out of the end into the same statement. |
| `return spawn;` (212-212) | alive | EQUIVALENT by design: the early return of a Point shape with a Legacy direction (a default emitter) skips the shape sampler, which would compute the same two values; it is why a default emitter never touches the shape stream. |
| `break;  // handled above` (226-226) | alive | UNREACHABLE: the case is taken by the branch above it. |
| `break;` (256-256) | alive | EQUIVALENT: the last `break;` of a switch, which falls out of the end into the same statement. |
| `if (!(from < to)) return 0;` (289-289) | alive | EQUIVALENT: the loop below it fires nothing for an empty window. |
| `context.ready = true;` (338-338) | alive | EQUIVALENT in value: a cache flag; without it the emitter context is rebuilt on every call and gives the same numbers (performance only). |
| `particle.color = emitter.startColor;` (343-343) | alive | UNOBSERVABLE: a particle is integrated, which sets its colour from its age, before it is read or drawn. |
| `if (!(lifetime > 0.0f) \|\| !std::isfinite(lifetime)) return;` (432-432) | alive at first, KILLED by `test_emitters` after the new cases |  |
| `IntegrateSerially(emitter, stepTime);` (437-437) | alive at first, KILLED by `test_emitters` after the new cases |  |
| `SUPERSONIC_LOG_WARN("ParticleSystem") << "An emitter asks for " << requested << " particles; keeping " << c...` (451-452) | alive | UNOBSERVABLE: the text of a log line; no suite reads a log. |
| `emitter.prewarmPending = false;` (463-463) | alive at first, KILLED by `test_emitters` after the new cases |  |
| `case EmitterPlayState::Playing: break;` (482-482) | alive | EQUIVALENT: the last case of the switch. |
| `emitter.prewarmPending = false;` (492-492) | alive at first, KILLED by `test_emitters` after the new cases |  |
| `emitter.emitAccumulator = 0.0f;` (506-506) | alive at first, KILLED by `test_emitters` after the new cases |  |
| `emitter.prewarmPending = false;` (511-511) | alive at first, KILLED by `test_emitters` after the new cases |  |
| `if (!(deltaTime > 0.0f)) return;` (515-515) | alive at first, KILLED by `test_emitters` after the new cases |  |
| `if (!(deltaTime > 0.0f)) return;` (527-527) | alive at first, KILLED by `test_emitters` after the new cases |  |
| `if (anyInactive && !Activation::IsActive(registry, entity)) continue;` (550-550) | alive in the first run (its suite list did not include `test_activation`); KILLED by it, no new case needed (`ac01`) |  |
| `JobSystem::Wait();` (568-568) | alive | NOT DECIDABLE by a suite: without the wait the next statement races the integration jobs, and a deterministic assertion of a race does not exist (a ThreadSanitizer run would see it; none was run here, it is the orchestrator's gate). |

`ParticleSystem.cpp` lines 22 to 71 and 73 were swept before the rest (a run stopped on a statement whose deletion made an endless loop, which `ctest`'s 300-second limit does not shorten, and was restarted at the next line), and the table counts all three parts once.

### `ScriptEmitterBlock.cpp`

| Statement (lines) | Result | Disposition |
|---|---|---|
| `if (entity == entt::null) return nullptr;` (20-20) | alive | EQUIVALENT in Release: it guards EnTT's own debug assertion on a null entity (`registry.valid` is false for it and the next line returns the same null). |

### `TransformSystem.cpp`, `CurrentWorldMatrix`

| Statement (lines) | Result | Disposition |
|---|---|---|
| `if (!local) return GetWorldMatrix(registry, entity);` (170-170) | alive at first, KILLED by `test_emitters` after the new cases |  |
| `if (!registry.all_of<HierarchyComponent>(entity)) return local->getModelMatrix();` (171-171) | alive at first, KILLED by `test_emitters` after the new cases |  |
| `if (std::find(chain.begin(), chain.end(), parent) != chain.end()) break;` (178-178) | alive at first, KILLED by `test_emitters` after the new cases |  |

### `EmitterInspector.cpp`

73 of 128 statements were alive at the first run: the inspector's suite found the widgets it drove (Emit Rate, Lifetime, the buttons, the burst list's Add and trash can) and nothing else. Of the 73, 36 are presentation (20 tooltip texts, 5 separators, 6 `SameLine`, 1 `AlignTextToFramePadding`, 2 labels and the 2 lines of the state word's unreachable arm: no state and no hash, and a suite that reads pixels would be a worse test than the thing it tests). **The other 37 were each given a case** (`testEachFieldOfABurstRowEditsItsOwnFieldAndSaysSo`, `testEveryAuthoredFieldHasAWidgetThatWritesItAndNothingElse`, `testTheSectionShowsTheFieldsTheChosenShapeAndDirectionUse`, `testTheStatusLineSaysWhatTheEmitterIsDoing`, `testTheBurstCountFieldIsWhatTheBurstButtonAsksFor`: the pointer finds the widget by ImGui's own hover ID, presses or drags or types into it, and the change must be that field's and no other's), and the whole set was re-run on the new tree: **36 were killed at once**; the 37th, the `return;` of `EmitterPreview::Drive`'s not-editing branch, stayed alive because the existing case looked after an even number of frames, where stepping an emitter on one frame and ending it on the next leaves it as it was; the case now looks after every frame and an odd number of them (`inspector3`: both `return;` statements of `Drive` killed; **all 37 are killed now**).

The statement-by-statement table of the first run (every row, with its result after the new cases):

| Statement (lines) | Result | Disposition |
|---|---|---|
| `return true;` (34-34) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `ImGui::SeparatorText("Bursts");` (39-39) | alive | PRESENTATION: layout or a label; no state, no hash. |
| `ImGui::AlignTextToFramePadding();` (44-44) | alive | PRESENTATION: layout or a label; no state, no hash. |
| `changed \|= dragFloor("##time", &burst.time, 0.01f, 0.0f, "%.2f s");` (48-48) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("Seconds into the run the burst fires at.");` (49-49) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `changed \|= dragCount("##count", &burst.count, 0, 100000, 0.5f);` (52-52) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("Particles in each burst.");` (53-53) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `changed \|= dragCount("##cycles", &burst.cycles, 1, ParticleSystem::kMaxBurstCycles, 0.2f);` (56-56) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("Times it fires: once at Time, then again every Interval. At ...` (57-57) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `changed \|= dragFloor("##interval", &burst.interval, 0.01f, 0.0f, "%.2f s");` (60-60) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("Seconds between a burst's cycles.");` (61-61) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this burst.");` (64-64) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `if (!emitter.bursts.empty()) ImGui::TextDisabled("Time, Count, Cycles, Interval");` (67-67) | alive | PRESENTATION: layout or a label; no state, no hash. |
| `changed = true;` (70-70) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `changed = true;` (75-75) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `case EmitterPlayState::Idle:    return "Idle";` (83-83) | alive | EQUIVALENT: the line after the switch returns the same word, so each of the two lines alone is enough. |
| `case EmitterPlayState::Playing: return "Playing";` (84-84) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `case EmitterPlayState::Paused:  return "Paused";` (85-85) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `case EmitterPlayState::Stopped: return "Stopped";` (86-86) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `return "Idle";` (88-88) | alive | EQUIVALENT: `case Idle` returns the same word, so each of the two lines alone is enough. |
| `if (particle.active) ++live;` (94-94) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `ImGui::SeparatorText("Preview");` (101-101) | alive | PRESENTATION: layout or a label; no state, no hash. |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("Starts the emitter (a paused one resumes). The editor advanc...` (103-103) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `ImGui::SameLine();` (104-104) | alive | PRESENTATION: layout or a label; no state, no hash. |
| `ImGui::SameLine();` (106-106) | alive | PRESENTATION: layout or a label; no state, no hash. |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ends emission; the particles alive finish their lives.");` (108-108) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `ImGui::SameLine();` (109-109) | alive | PRESENTATION: layout or a label; no state, no hash. |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("Removes every live particle at once.");` (111-111) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `ImGui::DragInt("##burst", &burstCount, 0.5f, 0, 100000, "%d", ImGuiSliderFlags_AlwaysClamp);` (115-115) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `ImGui::SameLine();` (116-116) | alive | PRESENTATION: layout or a label; no state, no hash. |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("Spawns this many particles on the next update (a paused emit...` (118-118) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `ImGui::TextDisabled("%s  -  %zu live  -  %.2f s into the run", stateWord(emitter.playState), liveCount(emit...` (120-121) | alive | PRESENTATION: layout or a label; no state, no hash. |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("Particles per second. 0 emits none (bursts still fire).");` (131-131) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `changed \|= dragCount("Max Particles", &emitter.maxParticles, 1, ParticleSystem::kMaxParticlesPerEmitter);` (133-133) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("The pool: a spawn with no free slot recycles the oldest.");` (134-134) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `changed \|= dragFloor("Particle Size", &emitter.particleSize, 0.005f, 0.0f, "%.3f");` (135-135) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `changed \|= ImGui::ColorEdit4("Start Color", glm::value_ptr(emitter.startColor));` (136-136) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `changed \|= ImGui::ColorEdit4("End Color", glm::value_ptr(emitter.endColor));` (137-137) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `ImGui::SeparatorText("Shape");` (140-140) | alive | PRESENTATION: layout or a label; no state, no hash. |
| `emitter.shape = static_cast<EmitterShape>(shape);` (143-143) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `changed = true;` (144-144) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `ImGui::SetTooltip("Where a particle is born, in the emitter's own space: it turns with the entity (a Legacy...` (147-149) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `changed \|= ImGui::DragFloat3("Shape Size", glm::value_ptr(emitter.shapeSize), 0.01f, 0.0f, FLT_MAX, "%.3f"...` (152-152) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `if (emitter.shape != EmitterShape::Edge) changed \|= ImGui::Checkbox("Shell Only", &emitter.shapeShell);` (153-153) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("Only the boundary: a sphere's surface, a cone's rim, a box's...` (154-154) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `ImGui::SeparatorText("Direction");` (158-158) | alive | PRESENTATION: layout or a label; no state, no hash. |
| `if (!usesAngle) return;` (161-161) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `changed \|= ImGui::DragFloat("Angle", &emitter.coneAngle, 0.5f, 0.0f, 180.0f, "%.1f deg", ImGuiSliderFlags_...` (162-162) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("One number: the Cone shape's wall angle from +Y and the Spre...` (163-163) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `emitter.direction = static_cast<EmitterDirection>(direction);` (167-167) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `changed = true;` (168-168) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `changed \|= ImGui::DragFloat3("Velocity Range", glm::value_ptr(emitter.velocityRange), 0.05f);` (171-171) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("The engine's original throw: each axis a random value in +/-...` (172-172) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `drawAngle();` (173-173) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `changed \|= ImGui::DragFloat3("Axis", glm::value_ptr(emitter.directionAxis), 0.01f);` (176-176) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("In the emitter's own space (it turns with the entity). Zero ...` (177-177) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `drawAngle();` (179-179) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `changed \|= dragFloor("Speed Min", &emitter.speedMin, 0.05f, 0.0f);` (180-180) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `changed \|= dragFloor("Speed Max", &emitter.speedMax, 0.05f, 0.0f);` (181-181) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `ImGui::SeparatorText("Run");` (185-185) | alive | PRESENTATION: layout or a label; no state, no hash. |
| `changed \|= dragFloor("Duration", &emitter.duration, 0.05f, 0.0f, "%.2f s");` (186-186) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("Seconds a run lasts. 0 runs for ever.");` (187-187) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `changed \|= ImGui::Checkbox("Loop", &emitter.loop);` (188-188) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `ImGui::SameLine();` (189-189) | alive | PRESENTATION: layout or a label; no state, no hash. |
| `changed \|= ImGui::Checkbox("Prewarm", &emitter.prewarm);` (190-190) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("A run starts with the pool as full as it would be one lifeti...` (191-191) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `ImGui::SameLine();` (192-192) | alive | PRESENTATION: layout or a label; no state, no hash. |
| `changed \|= ImGui::Checkbox("Play On Awake", &emitter.playOnAwake);` (193-193) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off: the emitter waits for a Play (or a Burst) from a script...` (194-194) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `emitter.seed = seed;` (200-200) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `changed = true;` (201-201) | alive at first, KILLED by `test_emitterui` after the new cases |  |
| `ImGui::SetTooltip("0: this entity's own fountain. Another number: that fountain, on any entity and in any r...` (204-205) | alive | PRESENTATION: the wording of a hover tooltip; no state, no hash, and no suite reads a tooltip. |
| `return;` (224-224) | alive at first, KILLED by `test_emitterui` after the new cases |  |

### `ComponentCodec.cpp`, the emitter's words, writer and reader

The writer (everything between `"ParticleEmitter": {` and its closing brace) was fully killed. The words and the reader were not:

| Statement (lines) | Result | Disposition |
|---|---|---|
| `case EmitterShape::Box: return "box";` (173-173) | alive at first, KILLED by `test_serialize` after the new cases |  |
| `case EmitterShape::Circle: return "circle";` (174-174) | alive at first, KILLED by `test_serialize` after the new cases |  |
| `case EmitterShape::Rectangle: return "rectangle";` (175-175) | alive at first, KILLED by `test_serialize` after the new cases |  |
| `case EmitterShape::Edge: return "edge";` (176-176) | alive at first, KILLED by `test_serialize` after the new cases |  |
| `case EmitterShape::Point: break;` (177-177) | alive | EQUIVALENT: Point is the default and is never written as a word, so the writer's arm for it is unreachable by a value that is written. |
| `return "point";` (179-179) | alive | UNREACHABLE: only an enum value outside the eight is left after the switch. |
| `if (word == "box") return EmitterShape::Box;` (187-187) | alive at first, KILLED by `test_serialize` after the new cases |  |
| `if (word == "circle") return EmitterShape::Circle;` (188-188) | alive at first, KILLED by `test_serialize` after the new cases |  |
| `if (word == "rectangle") return EmitterShape::Rectangle;` (189-189) | alive at first, KILLED by `test_serialize` after the new cases |  |
| `if (word == "edge") return EmitterShape::Edge;` (190-190) | alive at first, KILLED by `test_serialize` after the new cases |  |
| `case EmitterDirection::Legacy: break;` (199-199) | alive | EQUIVALENT: Legacy is the default and is never written as a word. |
| `return "legacy";` (201-201) | alive | UNREACHABLE: only an enum value outside the four is left after the switch. |

| Statement (lines) | Result | Disposition |
|---|---|---|
| `emitter.endColor = readVec4(e["EndColor"], glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));` (1771-1771) | alive at first, KILLED by `test_serialize` after the new cases |  |
| `emitter.velocityRange = readVec3(e["VelocityRange"], glm::vec3(0.5f, 2.0f, 0.5f));` (1772-1772) | alive at first, KILLED by `test_serialize` after the new cases |  |
| `SUPERSONIC_LOG_WARN("ComponentCodec") << "An emitter lists " << list.size() << " bursts; keeping the first ...` (1794-1795) | alive | UNOBSERVABLE: the text of a log line; no suite reads a log. |

The words of Box, Circle, Rectangle and Edge, and the reader's end colour and velocity range (keys that existed before X6: nothing loaded them back, only the writer's bytes were held), were real gaps. `testEveryShapeAndEveryDirectionIsTheWordTheFileCarries` writes every shape against every direction and requires the word in the file (and none for the default) and the same pair back; `testTheFieldsAnEmitterHadBeforeX6RoundTripToo` loads the older fields back.

**Outside X6:** the sweep ran a few lines past the emitter's end and met the `SpriteAnimation` writer (8 statements, lines 983 to 990) and reader (9, lines 1819 to 1827): all alive under `test_serialize`, `test_undo` and `test_emitters`. They are not X6's code and nothing here changed them; another suite may hold them (the run did not ask). Recorded for the owner.

## What the mutants and the sweeps found about the CODE

No defect in the shipped code beyond the one `test_emitterui`'s first run found (a destroyed selection stayed "previewed"; fixed in step 5). Everything else they found was a missing case, each listed above, and one place that could not be tested at all (the inline count of refused particles, now a function).

The review pass's reading (not the mutants) found five defects in the shipped code, each fixed with a case that failed first: a prewarm that cost seconds on a large pool and threw particles to infinity for a lifetime past ten minutes, a burst's `Count` and `Cycles` that wrapped as bit patterns, a preview that ignored `Activation`, a float-to-int cast in the sample plugin, and a tooltip that described recycling the pool does not do. The mutants of the review pass above are what holds those fixes.

## What none of this covers

- Deleting a statement from a test, and a mutation of the shaders (nobody changed one: `git status -- assets/shaders` is empty).
- Statements of the edits to files other X6 commits touched in small places: the one-line call in `InspectorPanel.cpp`, the `Drive` call in `EditorLayer::BuildUI` (which no suite constructs an editor layer to run: it is the handoff's V3, by eye), `PlayMode::Play`'s reset (mutant `pl01` holds it), the wiring lines in `ScriptEngine.cpp` (held by `checkEverySlotIsWired` and the real-plugin case) and `EmitterDemoScript` in `SampleScripts.cpp` (run through the real pass by `test_scripts`).
- Concurrency: `JobSystem::Wait()` in `Update`. A ThreadSanitizer run would see it; none was run (the orchestrator's gate), and no AddressSanitizer tree was built.
- MSVC, other CPUs, and any picture: the handoff.

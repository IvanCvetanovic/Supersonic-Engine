# HP5: Tick-clocked skeletal pose evaluation

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is `#### HP5:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 2-4 person-weeks (guess, the row's) | depends on: S18, E0 (both built) | UPGRADING entry: additive

Skeletal animation runs on the frame clock, outside the replay and the hash, so nothing a pose decides (where a hitbox is, where a socket is when a shot leaves it) can be simulation. This card adds an opt-in: an animator marked `simulated` is advanced on the tick, its pose can be asked on the tick with platform-independent arithmetic, and it is in the hash, the Runtime checkpoint and a replay. An animator that is not marked behaves, hashes and draws exactly as before. It is the prerequisite of HP6, HP7, HP8 and HP13.

**Built today (checked against the code at `214e44c`)**

- No item covers this. S18 (done) put sprite events and tweens on the tick and says tick-driven skeletal animation is not part of it (`ARCHITECTURE.md` 8g); HK2's start phase, joint query and joint overrides are all frame-clocked; `HS`, `HU` and `HP` rows that would touch it are not built.
- `AnimationSystem::Advance` runs once a frame on the world delta (`SupersonicApp.cpp:2021`), after the tick loop; `SyncSkeletons` and `EvaluatePoses` run every frame (`:2224`), edit mode included, so the Inspector's time field scrubs. `AnimatorComponent` (`Components.hpp:2125`) holds the clip, time, speed, the cross-fade and `finished`.
- Sampling uses `glm::slerp` (acos and sin of libm) for linear rotation keys and for the cross-fade (`AnimationSystem.cpp:120, :174`). Everything else in the sampler (step, cubic spline, translation and scale, `ComposePose`) is `+ - * /` and `sqrt`, and the engine builds with `-ffp-contract=off` (`CMakeLists.txt:572`).
- The sprites step (`SimulationDriver.cpp:247-255`) is where flipbooks and tweens advance, only for ticks the world runs (`tickPlan.runSprites`).
- `StateHash` folds no animator; `RuntimeState` carries `AnimatorComponent` through the scene codec only (`RuntimeState.cpp:449`), so `activeClip` and a running cross-fade are not carried, which is right for presentation state and wrong for simulation state.
- `AnimationLibrary` (`core/AnimationLibrary.hpp`) is CPU only and the app owns it (`SupersonicApp.cpp:241-243`); the headless host has none, so no rig is ever loaded there.
- Joints are stored parent before child (the loader reorders them), so the chain of one joint is a walk up `Joint::parent`.

**Design**

1. **The opt-in is `AnimatorComponent::simulated`** (default false, codec key `"Simulated": true` written only when set), with an Inspector checkbox. The tick clock's state is a runtime component, `SimAnimatorComponent`, that the tick makes on a simulated animator and removes from one that is no longer marked. Nothing authors it.
2. **The tick.** `SimAnimationSystem::Tick` runs inside the sprites step, after the tweens. For every active entity with a `MeshComponent` and a simulated animator it loads the rig if need be (through an `AnimationLibrary*` the host publishes in the registry's context), runs the same clip-change and cross-fade rules as the frame path (the function is shared, not copied), and moves the clock. A tick the world does not advance (`runSprites` false) moves nothing.
3. **Time is a count.** The state keeps an anchor (the time, the cross-fade's time and remainder, the speed, loop flag and tick length) and the number of ticks since it. `time = wrap or clamp(anchor + ticks * dt * speed)`, computed in double, so a value does not drift with the run's length. Anything that writes the clock from outside (a script, the Inspector, a load) is seen because the bits differ from what the last tick wrote, and re-anchors there.
4. **The deterministic sampler**, `AnimationSystem::SamplePoseDet`: the same key search, step and cubic spline as the frame path; a linear rotation key is a normalised lerp (the second key negated when the dot product is negative, so it takes the short arc) and so is the cross-fade. No libm. The frame path keeps `glm::slerp`, untouched.
5. **Sparse query.** `SimAnimationSystem::JointModelMatrices` poses only the joints asked for and their parent chains, and `JointWorld` composes one with the entity's world matrix. Both read the state as the tick left it (the clip the tick is playing, not one a script has asked for since). The result is the same arithmetic as `ComposePose` up to the inverse bind.
6. **The picture.** `EvaluatePoses` draws a simulated animator with the deterministic sampler at the tick's time less `(1 - alpha)` of the last tick's step, that is, between the last two ticks as interpolated transforms are drawn. A time written from outside since the last tick (a scrub) is drawn as it is. Joint overrides still lie over it (they are presentation).
7. **Events** of a simulated animator keep the frame's scope and list: the tick notes the keys its clock crossed (exact, in double) and the frame's `Advance` lists them, so turning the flag on does not silence a footstep. A headless run keeps at most one list's worth and reads none.
8. **Hash and checkpoint.** Only an entity whose animator is simulated folds anything: the clip names, the clock and cross-fade values, the tick clock's state, and the content hashes of the rig and of the clips in use (not their names' pointers, not the file path). A Runtime checkpoint adds an optional `SimAnimators` list, written only when there is one. A world with none hashes and saves byte for byte as before.
9. **Headless.** `SimulationHost` owns an `AnimationLibrary` and publishes it; the app publishes its own the same way, beside the `const` pointer the socket pass reads.

**Steps**

1. This card.
2. The deterministic sampler, with analytic channel cases and the distance from `slerp`.
3. The flag, the codec and the Inspector.
4. The tick clock, the driver's call, the frame path's skip and events, and the library in both hosts; tick against frame.
5. The sparse query and the render pose.
6. The state hash.
7. The Runtime checkpoint.
8. Replay, headless against windowed, the documents, the queue rows and the close.

**Tests and controls** (`test_simanimation`, a new suite)

- Channels on a synthetic rig with known answers: linear translation, step scale, cubic spline with tangents, linear rotation at a quarter against the closed form of the normalised lerp; control: the frame path's `slerp` differs there by the computed angle, so the oracle tells the two apart.
- Tick against frame over hundreds of ticks on `bender.gltf` and a synthetic rig: clock within 1e-3 s, joint matrices within a stated tolerance; control: a clip whose keys are 170 degrees apart is outside that tolerance.
- Re-anchoring: a scrub, a speed change, a clip change with a cross-fade; control: the same without the write.
- Sparse: the number of joints posed for one leaf is its chain; control: all of them for all.
- Render: at `alpha` 1 bit for bit the query; at 0 the tick before; a scrubbed time as written.
- Hash: a world with no simulated animator is unchanged with and without a library; a changed clip value changes it; loaded cold as warm. Checkpoint: saved, restored into a fresh run, every tick's hash equal; control: the list removed from the block, or the flag's state not restored, is not equal.
- Replay: recorded and replayed through `SimulationHost`, and the same file with a corrupted checkpoint fails. Headless against the frame path run beside it: equal hashes; control: a frame path that advanced the simulated animator would not be.

**Owner decisions** (recorded in [local testing queue](../../2026-12-05-local-testing-queue.md), section 5)

- The flag on `AnimatorComponent` (the row's) or a component of its own. Taken: the flag.
- The picture between the last two ticks (as transforms are drawn) or ahead of the tick by `alpha` (the row's words read both ways). Taken: between.
- The hash in `StateHash::Compute` behind the flag, or through `RegisterExtendedCoverage` first (the row). Taken: `Compute`; no existing content sets the flag, so no pinned value moves.
- Events on the tick (for damage) or only the frame's list. Taken: the frame's list, as before.

**Not built**

- Tick-scope animation events; the script ABI call for a simulated joint; joint overrides in the simulated query; IK, root motion, state machines and ragdoll (HP6 to HP8, HP13).

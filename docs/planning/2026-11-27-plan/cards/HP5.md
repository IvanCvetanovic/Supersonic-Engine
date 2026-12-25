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

## As built

Built on `cloud/bk-anim` from `214e44c`, 25 December 2026, GCC 13.3, Linux x64, Release with `-DSUPERSONIC_WERROR=ON`.

### Commits

| Commit | What it is |
|---|---|
| `f6314dd` | this card |
| `10914c1` | `AnimationSystem::SamplePoseDet`, `BlendPosesDet` and `LocalFromPose`, and the new suite `test_simanimation` |
| `ebbff86` | `AnimatorComponent::simulated`, the codec key `Simulated` and the Inspector checkbox |
| `21a74bc` | `core/SimAnimator.{hpp,cpp}`, the call inside the tick's `sprites` step, the frame path's skip and event list, the rig library published by both hosts, and the Runtime checkpoint's `SimAnimators` list |
| `7f65c0e` | `JointModelMatrices`, `JointWorld` and the picture between the last two ticks |
| `52a0ec4` | the state hash, with `AnimationLibrary::DigestOf` |
| `c1cddf1` | a replay round trip through the headless host, and the frame path run beside the tick |
| `fa7d297` | ARCHITECTURE.md 8l and `tests/smoke/simanimation.scene` |
| `ee88ffc` | a switched-off animator is drawn where it stopped; clip events left out of the digest |
| `d24eef2` | the queue rows, the owner decisions, the tracker row, a restored slot held to the whole world's hash |
| the closing commit | this section |

### What stands, in the terms of the design above

Points 1 to 9 are built as written except as below. The tick has no new step, `tools/verify-tick-steps.sh` is unchanged and green, and `tools/check.sh docs` runs it.

### Where it differs from the design above

- **The Runtime checkpoint (step 7) went in with the tick (step 4).** A new component with no row in `RuntimeState` makes a Runtime save refuse, so `test_checkpoint` failed as soon as the component existed.
- **A contract in `test_simdriver` changed.** It held the headless host's source to publishing no rig library. It now holds it to publishing exactly that one and erasing it. The frozen `LegacyFrame` oracle and its pinned values are untouched.
- **The digest covers every clip of the rig, not only those in use,** and no events: nothing the simulation computes reads an event, so a changed sound cue keeps a recording good.
- **The unit case for replay uses other controls than a corrupted checkpoint** (a walker at another speed, and a rig file with one key changed). The corrupted-checkpoint control was run by hand with `tools/verify-replay.sh --headless` on the smoke scene.
- **Cross-mode was run by hand** on the smoke scene: recorded by the windowed engine under Xvfb and replayed by `SupersonicHeadless` (180 of 180), and the other way round, with equal checkpoints. In the suite the same claim is the frame path run beside the tick.
- **The row's step 6** asked for cases in `test_skeletal`; they are in the new suite.

### Seen to fail first, and controls

Each case was run before its code (against stubs or the tree without the change) and failed: the codec round trip (2 failures), the Runtime slot (3), the render pose (15), the hash (7), the switched-off picture and the events in the digest (1 each). Controls, each caught: the hash without the rig digest (the changed-rig replay passed, so the case failed); the frame path allowed to move a simulated clock (4 checks failed, the run beside the tick among them); the restore without the tick state (the slot case failed on state and on hash). Standing controls in the suite: the frame path's `slerp` differs from the sampler by the computed angle; keys 170 degrees apart are outside the tick-against-frame tolerance; a Gameplay slot does not resume the run; a frame-clocked animator moves no hash.

### Checks run at the tip

- Every target with `-DSUPERSONIC_WERROR=ON`, no error and no warning.
- `ctest` under `xvfb-run -a` (lavapipe): 114 entries, all passed, four Skipped by their own lines (`test_json`, `test_inputmap`, `test_savegame`, `test_hotreload`).
- `test_simanimation`: 141 checks, 0 failures (149 since the cases of "After review" below).
- `tools/verify-replay.sh --headless` on the eight pinned scenes of `tools/check.sh` against their pins, and the windowed one on MainScene: all reproduce. No pinned value moved.
- `tools/check.sh docs`: green.
- Not run: the sanitizers, Clang, the simulation corpus, MSVC, a real GPU.

### Tolerances measured in the suite

Over 600 ticks of `bender.gltf` (keys 50 and 75 degrees apart) the tick and the frame path agree within 1e-3 s of clock and 0.01 in any palette entry (0.02 across a cross-fade). The two samplers are about 0.9 degrees apart a quarter of the way through keys 90 degrees apart.

### After review

- **An event could be dropped where a count started again.** A tick works the clock out in double and the animator holds it as a float; a count started again (a `speed` written, a pause, a loop switched) begins at the float, and a key equal to it lay between the two ticks' intervals when the float was above the double (below it, playing backwards). On a loop whose count rounds up to the clip's end, both keys at the seam went; on a clip played once, the end key and `SkeletalFinished`. The keys are now crossed by the float the animator holds, put back on its lap (`heldAt`, `SimAnimator.cpp`), as the frame path crosses the float it stores. No clock, hash or saved value changes. The six cases of `testACountStartedAgainTellsEveryKeyOnce` failed first; its two cases with nothing written passed before and after.
- **The suite's check floor** was 30 against 149 checks, so most of it could be skipped unnoticed; it is 135.

### Owner decisions

The four above, and two found while building, all in the queue's Section 5: whether clip events belong in the rig digest (taken: no), and nlerp against a `DetMath` slerp that would need `acos` (taken: nlerp).

### Left

Tick-scope animation events, a script call for a simulated joint, joint overrides in the simulated query, and HP6 to HP8 and HP13.

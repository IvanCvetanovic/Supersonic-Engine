# HK2: Animation control

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The plan is [items-wave-6.md](../items-wave-6.md), section 5.

## As built (24 December 2026, branch `cloud/w6-av`)

Steps 1, 2, 3 and 5. No script ABI, no shader, nothing in a tick, the state hash or the recording, and no pinned value moved.

- **Start phase** (step 1): `AnimatorComponent::startPhase` and `keepPhase`; scene keys `StartPhase` and `KeepPhase`, written only when set; inspector fields. The first adoption of a clip keeps a game-set `time`, as before.
- **Where a joint is** (step 2): `SocketSystem::JointWorld(registry, entity, joint or index, offset)`, frame scope, one frame behind; nothing and one log line for a joint the rig does not have. `SocketSystem::SocketedWorld` places an emitter that rides a socket, or hangs under one, at the joint. Proved first by a failing test (the emitter spawned at its own transforms).
- **Turning a joint** (step 3): `JointOverrideComponent`, runtime only, up to 8 {joint, rotation, Additive or Replace, weight}, local space, applied in `EvaluatePoses` after the cross-fade and before `PoseToLocals`. An entity without it takes one `try_get` more; a scratch timing of 2,000 rigs showed no difference (0.39 to 0.40 ms per pass before and after).
- **For eyes:** `tests/joint_override_host.cpp` on `tests/fixtures/hk2/joint_rig.scene`: the bender with a cube, a blue light and a spark emitter on the joint `Upper`.

## Where it differs from the plan

- **The app publishes its rigs.** The plan's `JointWorld(registry, entity, ...)` needs the animation library and no layer could reach it: the app now puts `const AnimationLibrary*` in the registry's context. The form that takes the library stays. A headless host publishes none, so the answer there is nothing.
- **A light on a socket already worked.** The renderer reads the world matrix after the socket pass, so only the emitter needed the fix; a test now holds the light. A spot light's aim is still its own world-space `direction`, which no parent turns: a layer that wants it to follow a barrel reads `JointWorld` and writes it.
- **The query's base is the drawn place:** an entity that itself rides a socket is asked from where the socket puts it, not from where `Restore` left it.
- **An override applies only over a clip the rig has.** An animator that names no clip of the rig is in bind pose and stays there (an override on it is warned about once); a rig with no clips gets no animator, so it cannot be turned at all.
- **No `skin_bench`** (HK1 is not built) and no `transform_bench` row: the cost was looked at with the scratch timing above.

## Not built

- **The model-space or look-at override** (step 4, D7(a): waits on the owner's eyes, row HK2.03). No per-joint mask, animation layers, IK, script call or post-pose hook.

## Verification (cloud)

- Suites: `test_skeletal` 584 (was 465), `test_serialize` 1565, `test_undo` 610, `test_blending` 45, `test_checkpoint` 965 (the storage rule of the new component), `test_particles`, `test_emitters`, `test_emitterui`, `test_scriptabi`.
- Faults planted and caught, then restored: keep-phase ignored, the start not wrapped for a looping clip, the codec always writing the key, the socket chain's children not composed, the emitter keeping the parent's orientation, the query ignoring the entity's own socket, the turn applied before the clip, weight 0 not skipped, a cached joint name never looked up again.
- Picture (lavapipe, `joint_override_host`, 960x720): at 0 degrees the column is straight with the cube above it; at 70 it bends at the joint and the cube, the light on the floor and the sparks go with it; the host prints `tip 0 2 0` and `tip -0.939693 1.34202 0`, which is the fixture's arithmetic.

## Local

Rows HK2.01 to HK2.05 of the [local testing queue](../../2026-12-05-local-testing-queue.md).

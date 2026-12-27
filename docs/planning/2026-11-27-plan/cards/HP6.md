# HP6: IK and root motion

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is `#### HP6:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 4-8 person-weeks (guess, the row's) | depends on: HP5, S18, S2, S3 (all built), HP13 (built on this branch) | UPGRADING entry: additive

Two halves that must not meet. **Root motion** is simulation: a clip's root displacement moves a character body on the tick, with HP5's arithmetic. **IK** (two-bone, look-at, aim, foot placement) is picture: it bends the drawn pose and nothing the simulation computes reads it. Both are opt-in components; a registry with none of them is touched by neither, so no pinned replay value, checksum or corpus trace moves.

**Built today (checked against the code at `96f314f`)**
- A clip is a name, a duration, channels and events (`Skeleton.hpp:85-105`); joints are stored parent-before-child with a `preTransform` (`Skeleton.hpp:25-41`), so a pose is one forward pass (`AnimationSystem::ComposePose`, `AnimationSystem.cpp:242`). Nothing reads a root's motion and there is no IK.
- The frame path poses every animator in `AnimationSystem::EvaluatePoses` (`AnimationSystem.cpp:742`); what follows sampling is in `finishPose` (`:560`): the joint overrides of HK2 (`:565`), `PoseToLocals`, `ComposePose`, the widened bounds. A graph's pose (HP13) goes through the same `finishPose`.
- On the tick a simulated animator has `SimAnimatorComponent` (`SimAnimator.hpp:49`): `ticks`, `anchorTime`, `anchorSpeed`, `anchorFromTime`, `stepSeconds` (0 when the last tick did not move it). `SimAnimationSystem::Tick` computes the unwrapped `before` and `after` clock for the events. `JointModelMatrices` (`SimAnimator.hpp:84`) poses the asked joints and their parents with `SamplePoseDet`, ignoring `JointOverrideComponent`; HP7's hit zones read it.
- The character controller is `CharacterController::Move(registry, entity, velocity, dt)` (`CharacterController.cpp:305`): an unparented kinematic capsule, box or sphere; gravity is the caller's; it returns the velocity with the surfaces it ran into taken out. `RigidBodyComponent::gravityScale` is per body.
- The tick's `sprites` step runs `SimAnimationSystem::Tick` (`SimulationDriver.cpp:255`) after the physics step, so a platform has moved before a character is moved; the held branch is beside it.
- `PhysicsSystem::RaycastAll` (`PhysicsSystem.hpp:463`) gives every collider along a ray, nearest first, once per entity; the world ground plane is in none of the queries.
- `DetMath` has `sincos`, `atan2` and `asin`, no `acos` (`DetMath.hpp`).
- An `EntityRef` in a component must be visited by `SceneSwitch::ForEachReference` (`SceneSwitch.cpp:103`). A `struct ...Component` needs a row in `RuntimeState::EngineStorages()` (`test_checkpoint` fails without one) and its header a line in `test_assetwatcher`'s scanned list. A new list in a Runtime block has to be optional.

**Design**

*Root motion (the tick)*

1. `core/RootMotion.hpp` holds `RootMotionComponent` and `RootMotionSystem`. Authored: `joint` (name; empty is the rig's first joint without a parent), `body` (an `EntityRef`: who is moved; 0 is the hierarchy parent when there is one, else the animated entity itself), `turn` (true: the clip's yaw turns the body), `vertical` (false: the clip's height stays in the pose), `apply` (true: the tick moves the body; false: only the numbers below), `useGravity` (true: a character body falls). Running: `verticalSpeed` (the built-in gravity's; a game writes it to jump). Outputs of the last tick: `motion` (the world displacement asked for) and `turned` (radians).
2. **The baked clip**: per (rig and its generation, clip, joint, `vertical`, `turn`), a table made once: the root's position and unit yaw at its start, one lap's rigid motion, and the root's yaw at even samples (120 a second of clip, 2 to 4,096), unwrapped, so that a clip that turns 270 degrees turns 270 and not -90. The value at a time is evaluated exactly (the tick's sampler on the root and its parents); the table only says which turn it is on. Positions are the root joint's model-space position (x and z; y when `vertical`), yaw is the twist about +Y of the root's rotation against its rotation at the clip's start (`DetMath::atan2`).
3. A clip's **motion up to a time** is the rigid motion M(t) (turn by the yaw, then the offset) that carries the root's place at the start to its place at t. The motion of a tick from unwrapped clock T0 to T1 is `M(t0)^-1 * M(d)^(n1 - n0) * M(t1)` with `n = floor(T / d)` and `t = T - n d`, so a loop's wrap and a clip played backwards are the same formula. A clip that plays once is clamped to [0, d].
4. **A cross-fade** blends the two clips' tick motions (offset and yaw) by the fade's weight at the end of the tick, the weight the pose is blended by.
5. **The body**: with W the animated entity's world matrix, D the tick's motion and P the body's position, the body goes to `W * D(W^-1 * P)` and turns by D's yaw (negated when W mirrors). This is exact for a model offset, turned or scaled under its body. The turn is added to the body's `rotation.y`. A character body (`CharacterControllerComponent`, kinematic) is moved by `CharacterController::Move` with velocity `displacement / dt` plus `up * verticalSpeed`, where `verticalSpeed` falls by `gravity . up * gravityScale * dt` before the move and takes what the move left of it after; any other body has its transform written (through its parent's inverse).
6. **The pose in place**: the clip's root motion is taken out of the pose (the root joint's local pose becomes `M(t)^-1` of it), so the body, not the clip, places the character. Both paths do it: `EvaluatePoses` for the picture and `JointModelMatrices` for the tick (hit zones), on each sampled clip before a cross-fade blends them.
7. **Where**: `RootMotionSystem::Tick` after `SimAnimationSystem::Tick` in the `sprites` step, `RootMotionSystem::Hold` in the held branch (which zeroes `motion` and `turned`). No 21st step. Only clip-driven simulated animators: a frame-clocked animator and a graph-driven one (HP13) are left alone, and each says so once.
8. **Persistence**: codec object `RootMotion` (authored keys, only when not the default); `StateHash` folds the component under a domain of its own (the joint, the body, the flags, `verticalSpeed`), only when it exists; `RuntimeState` gets the storage row and an optional `RootMotions` list; `body` is visited by `SceneSwitch`.

*IK (the picture)*

9. `core/InverseKinematics.hpp`: pure solvers over a `JointPose` vector, and two components. `IKComponent` holds up to 8 `IKChain`: `type` (TwoBone, LookAt, Aim), `joint` (the end joint of a limb, or the joint turned), `tip` (Aim), `target` (an entity) or `point` (world), `pole` (a model-space direction the knee or elbow bends towards; 0 keeps the pose's bend), `axis` (LookAt: the joint's local forward), `weight`, `maxAngleDegrees` (LookAt and Aim: the most it turns from the animated pose).
10. **TwoBone** is analytic on positions: with `a` and `b` the two bones' lengths and `d` the distance to the target clamped to `[|a - b|, a + b]`, the knee is `A + n x + p h` (`x = (a^2 + d^2 - b^2) / 2d`, `h = sqrt(a^2 - x^2)`), no angle needed; the two joints are turned to it by from-to quaternions and the end joint keeps its model-space orientation. A straight limb (no bend plane) bends towards the pole, else towards model +Z, else +X.
11. **LookAt** turns the joint so that its local `axis` points at the target; **Aim** turns it so that the line from the joint to its `tip` (a joint below it) does. Both are from-to quaternions, clamped by `maxAngleDegrees`, blended by `weight`.
12. **Foot IK** (`FootIKComponent`): `hips`, up to 4 `feet` (end joints of two-bone legs), `ground` (model-space height the clips stand on), `maxStep`, `maxDrop`, `layerMask`, `weight`, and (added by the review) `pole`, the way the knees bend. Per foot a `RaycastAll` down from the foot, ignoring the character (the body and everything under it) and hits steeper than 60 degrees; the foot goes by the height found against the character's ground, clamped to [-maxDrop, maxStep]; the hips drop by the lowest foot's; then each leg is solved and the foot keeps the orientation the clip gave it.
13. **Where**: `finishPose`, after the joint overrides and before `PoseToLocals`: feet first, then the chains in order. The frame path alone: a headless host and a server do not evaluate it, the tick's `JointModelMatrices` does not apply it, and it is in no hash. Sockets follow it (they read the drawn palette). A registry with neither component takes the path it took.
14. **Persistence**: codec objects `IK` and `FootIK`; storage rows (scene data, nothing runs); the chain targets visited by `SceneSwitch`.
15. **Inspector**: sections for the three components and Add Component entries.

**Steps**
1. This card (commit alone).
2. The baked clip and its arithmetic (`RootMotion` pure functions), suite `test_rootmotion`. Red first: it does not compile without the header; loop-wrap, yaw and reconstruction checks fail before each part.
3. The system: component, the tick statement, the body, gravity, the pose in place in both paths, codec, hash, runtime state, `SceneSwitch`, a headless run and a Runtime checkpoint.
4. The IK solvers, suite `test_ik`. Red first as above.
5. The components in the picture: codec, `finishPose`, foot IK, hash equality.
6. The inspector.
7. ARCHITECTURE, docs, queue rows, tracker, `## As built`.

**Tests and controls**
- Root motion: the sum of the tick motions over many laps equals laps times the clip's displacement plus the rest (**control**: the sum of `p(t1) - p(t0)` without laps differs); a clip turning 270 degrees turns 270 (**control**: a yaw that is not unwrapped turns -90); a walk that turns 90 degrees a lap returns to its start after four (**control**: without the turn it does not); the pose in place plus the body is the original motion, at times in and across laps and for a model offset, turned, scaled and mirrored under its body (**control**: without the strip the root is counted twice); a character walks a floor, is stopped by a wall, falls off a ledge (**control**: `useGravity` false stays level); the picture and `JointModelMatrices` agree bit for bit; a frame-clocked and a graph-driven animator are left alone.
- Hash and save: a world without the component hashes as before; two runs are alike; a checkpoint mid-run resumes to the same trail (**control**: without `RootMotions` a falling one does not); a codec round trip; a headless host moves the body and a replay reproduces it.
- IK: effector error under 1e-5 of the target for reachable targets (**control**: the unsolved pose is far from it); out of reach and too near end at the reach; the collinear singularity and a target at the joint give finite poses that reach; the knee lies on the pole's side (**control**: flipping the pole flips the side); LookAt and Aim point at the target and the clamp holds; weight 0 leaves the bits; feet on a box step and a slope stand at the ground (**control**: without foot IK they do not).
- **The determinism oracle**: the state hash of a run with the frame path running IK equals that of the same run with no IK component (**control**: a changed simulation input changes it, and the palettes of the two runs differ).
- The pins of `tools/check.sh replay` and `headless` are unchanged.

**Owner decisions** (the simplest choice that does not close the other door; all recorded in the [local testing queue](../../2026-12-05-local-testing-queue.md), section 5)
- Root motion for clip-driven animators only. A graph-driven one (HP13) gets none: its states can sum the baked tables by their weights later.
- The root joint is named on the component, not in a clip sidecar.
- Height is left out by default, and a character body has a built-in gravity (`useGravity`) so it does not float; a game that owns the vertical turns it off.
- The body is the component's `body`, else the hierarchy parent, else the entity.
- IK has no smoothing, no foot-normal alignment, no retargeting and no script ABI (a script moves the target entity).

**Not built**: root motion for graphs or frame-clocked animators, retargeting, a foot's alignment to the slope, IK smoothing over time, chains longer than two bones (FABRIK), a script ABI.

## As built

Commits on `cloud/bk-anim2`: `06cb3ea` (this card), `6adbf8d` (the baked clip), `6a8672a` (the system on the tick), `a7f435c` (the solvers), `ccafdd3` (IK in the picture), `83e6955` (the inspector), and the closing commit. No script ABI block was added: the ABI stays at HP13's minor, 14.18 once merged. No pinned replay value, checksum or corpus trace moved (every headless pin of `tools/check.sh` was reproduced, plain and packaged, with their controls, and the 120 non-device suites pass; four of them end Skipped by their own lines here).

**Root motion** (`core/RootMotion.hpp`)
- As designed: the baked table, motions composed as `M(t0)^-1 * M(d)^laps * M(t1)`, the cross-fade mix, the body rule, the pose in place for both samplers (the fading clip too), the hash domain, the storage row, the optional `RootMotions` list, the scene-switch reference.
- The design did not say it, and the code says it: with `Vertical` on a character body the clip's height ADDS to the built-in gravity.
- A dynamic rigid body is never moved; a kinematic one is moved with `MoveKinematic`, so what stands on it is carried.
- The system adds nothing to the tick's list: it runs inside `sprites`, after `SimAnimationSystem::Tick`.

**Inverse kinematics** (`core/InverseKinematics.hpp`)
- As designed, in `finishPose` after the joint overrides. A ray that begins inside a collider passes it (`hitFromInside` off), so a wall taller than `Max Step` is no step and the foot goes by what is under it. A leg is left as the clip posed it when the hips stayed and its ground is the clip's floor. The world ground plane is not a collider and no ray meets it.
- `tests/smoke/rootmotion_ik.scene` was added for the laptops (not in the design): a bar moved by its root that looks at a cube, beside a plain bar. Its look on the cloud's software device was checked by eye once, which is no substitute for BK.HP6.03.

**Tests and controls**
- `test_rootmotion`: 451 checks, floor 440, when built (1341, floor 1300, after the review pass). Five mutants of the system (the body never moved, no pivot, the pose never stripped, no mirror sign, no cross-fade weight) were each caught.
- `test_ik`: 1078 checks, floor 1050, when built (1146, floor 1130, after the review pass). Ten mutants of the solvers were run: nine caught (the end joint not restored, the conjugation backwards, the pole ignored, the other side, the weight ignored, the clamp in the wrong unit, a tip that is not below the joint, the angle by the arc sine, no floor on the reach); taking out the upper clamp of the reach changes nothing, because past the reach only the direction is read. Eight mutants of the component pass were each caught: a ray from inside counting, the character's own body as ground, any slope as ground, the hips not lowered, no warning for a wrong hips name (caught by a check added for it), no cap on the chains, no foot weight, a switched-off target followed.
- The determinism oracle holds: ninety ticks of a walking character hash the same with foot IK and a chain on it as without, the drawn palettes differ, and a walk at another speed changes the hash.

**Not built**: as listed above. Also not tested: clicking the three Add Component entries (the sections they add are drawn headlessly), MSVC, and anything on a real GPU.

**Review pass** (`935d491` to `49af1d8`; each defect had a failing test first). What changes from the text above:
- A kinematic body that root motion stops moving (the clip ends, pauses, switches, `apply` off, switched off) has the velocity it was given taken back, unless a game has written its own since. The given velocity is hashed while it is not zero and is carried by a Runtime checkpoint.
- A character whose animator root motion does not read (graph-driven, frame-clocked, no rig, a missing joint) is left to the game: no gravity from this system either.
- A parented kinematic body is moved through its parent's matrix as the tick has it, not the last transform pass's.
- The turn goes about the world's up however the body's Euler angles are written, and a root tipped more than 60 degrees holds its heading (a roll or somersault is no turn).
- A rig or model scaled flat on an axis writes no NaN.
- A chain reaches for what rides a bone socket where the picture has it.
- Foot IK bends a knee a hair past straight forwards, and `Foot IK` has a `Pole` (zero is the old choice of side, saved only when set).

**At the merge into the integration branch** (with HU8's path followers and HS5's agents): one body could be placed by two systems. The precedence is now `PathFollower`, then `NavAgent`, then root motion: where the body has a follower with a path, or a `NavAgentComponent`, root motion neither moves nor turns it and a character body does not fall by it, the clip still posed in place and `motion`/`turned` still answered. Owner decision in the local testing queue, Section 5. The new case of `test_rootmotion` failed 15 checks before the rule; 1371 checks (floor 1350) after it.

**Root motion from a graph** (added after the above; it was the part left out). `RootMotionComponent::fromGraph` (`"FromGraph"`, off; the Inspector's From Graph) lets a `simulated` animator that a graph (HP13) drives give the motion: each clip the step advanced over its own stretch, mixed as the pose is for the root joint (blend space samples by weight, a cross-fade by its share, an override layer by its weight and its mask on the root, an additive layer none), and each posed in place. The graph's step records the stretches it made (`AnimationGraphComponent::moved`, runtime only: written and read in one tick, in no hash and no checkpoint). Off, a graph-driven animator gives none, as before. Still not built: frame-clocked animators, and the other items above. `test_rootmotion`'s graph cases failed 22 checks with the switch ignored.


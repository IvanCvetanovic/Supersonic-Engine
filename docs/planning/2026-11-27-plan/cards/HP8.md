# HP8: Ragdoll from a skeleton

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is `#### HP8:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 6-11 person-weeks (guess, the row's) | depends on: HP5, S1, X2 (all built); HP4 not built and not needed (below) | UPGRADING entry: additive (a joint type appended, opt-in components)

A cone-twist joint, a ragdoll definition made from a skeleton, a spawner with a body cap, and the skin driven by the bodies. A registry with no ragdoll and no cone-twist joint is touched by none of it, so no pinned replay value, checksum or corpus trace moves.

**Built today (checked against the code at `e265526`)**
- Joint types are `Point`, `Distance`, `Hinge`, `Weld` (`src/core/Joints.hpp:49`); `JointComponent` (`src/core/Components.hpp:1832`) stores one joint per entity with `anchor`/`connectedAnchor`, `axis`/`connectedAxis`, a hinge limit `minAngle`/`maxAngle`, a spring and a motor. There is no swing limit. The codec writes the type as a number and reads an unknown one as `Point` (`src/core/ComponentCodec.cpp:1977`).
- The hinge stop: the velocity half removes only speed into the stop (`src/core/Joints.cpp:374`), and the position pass turns the bodies back (`turnBack`, `src/core/PhysicsSystem.cpp`, near the joint section at 2857 and on) by `stiffness` of the overshoot. The position pass does not re-derive the arms. A limit window is moved by whole turns to the copy nearest its middle (`limitAngle`, `Joints.cpp:366`), so limits that run past pi work.
- Bodies and colliders are entities; a compound body (HP12) is one entity with parts. Joined pairs do not collide unless `collideConnected`; any other pair is excluded with `PhysicsSystem::IgnoreCollision` (`PhysicsSystem.cpp:552`), whose list is in the registry's context, saved by a Runtime checkpoint and cleared of dead entities by the solver.
- The pose: `AnimationSystem::EvaluatePoses` (`AnimationSystem.cpp:747`) walks `AnimatorComponent + SkinnedMeshComponent` and writes `jointMatrices` (model space, `global * inverseBind`), then widens the render bounds (`finishPose`, `:562`). HK2's `JointOverrideComponent` turns at most 8 joints and is presentation only (`Components.hpp:2239`), so it cannot write a whole pose.
- A simulated animator (HP5) gives model matrices on the tick: `SimAnimationSystem::JointModelMatrices` (`SimAnimator.cpp:287`), which `HitboxSystem` and `SocketSystem::JointWorld` read. The frame clock's pose is not a function of the tick.
- `AnimationLibrary::Insert` takes a skeleton built in code, so a rig needs no file in a suite.
- The tick's `physics` step (`SimulationDriver.cpp`, around 210) holds `ProjectileSystem::Update` beside the solver: the precedent for a system that is not a step of its own.

**Design**

1. **The joint.** `JointComponent::Type::ConeTwist` = 4 is appended, with one new field `swingLimit` (radians, the half angle of a circular cone, default pi/4). `axis` is the bone axis in this body's frame, `connectedAxis` the cone's centre in the connected body's frame. `minAngle`/`maxAngle` are the TWIST limits (about the bone, measured as the hinge angle is, after the swing is taken out), `useLimit` turns both on, and `useSpring` makes both soft (the existing `springFrequency`/`springDamping`; no turning back). Pure functions in `core/Joints.hpp`: the swing angle, the twist angle, the two overshoots. `atan2` and quaternion arithmetic from `DetMath`, no `acos`. Point constraint first, then swing, then twist. The position pass turns the bodies back, and rotates this joint's own arms with them (only for this type: the other types are not changed by a bit).
2. **The definition** (`core/Ragdoll.hpp`): `RagdollDefinition` is a list of bones, parents first. A bone names its skeleton joint and its parent bone's joint, a shape (capsule or box) with its size, its offset and rotation in the joint's frame (without the joint's scale), a mass, a swing limit and a twist range. `Generate(skeleton, options)` works on the rest pose: a joint gets a body when one of its children is at least `minBoneFraction` (0.08) of the rig's largest extent away (at most `maxBones` 24, the topmost and then the longest); one child gives a capsule along the segment, several give a box round the joint and its children; a shorter or leaf joint follows its bone rigidly; masses are by volume, summing to `totalMass` (70). `ToJson`/`Parse` (`"Version": 1`, angles in degrees, an error names what is wrong).
3. **The spawner.** `RagdollSystem::Activate(registry, character, activation)`: the pose is (a) the caller's recorded model matrices, else (b) the simulated animator's, else (c) the rest pose (a warning once for a character with a frame-clock animator). Never `SkinnedMeshComponent`. One body entity per bone (`RigidBodyComponent`, a capsule or box collider, a tag, a `RagdollBoneComponent` naming the character and the joint, a stable id), each but the first jointed to its parent bone by a cone-twist joint whose frames are built from the REST pose (so the limits are about the rest pose) and whose anchors are built from the spawn pose (so nothing snaps). Velocity: the given one, else the character's rigid body or character controller. The impulse goes to the bone nearest the given point (the root bone without one). Limbs of one ragdoll do not collide with each other (`selfCollide` false), and none collides with the character. The animator is stopped (`playing = false`) and the old value kept. `Deactivate` removes the bodies and the state and restores it.
4. **The cap.** `RagdollSettings::maxBodies` (registry context, 96). An activation that would pass it first FREEZES the oldest ragdolls (by spawn serial); one that needs more than the cap on its own is refused with a log line.
5. **The tick.** `RagdollSystem::Tick` is a statement in the `physics` step's block after the projectiles: a body whose character is gone is destroyed; a ragdoll all of whose bodies sleep for `freezeAfter` seconds (0: never) is frozen: its pose is kept as model matrices and its bodies destroyed.
6. **The pose.** `RagdollSystem::ModelPose` gives the whole skeleton's model matrices: a bone's joint from its body (`inverse(characterWorld) * bodyWorld * bind`), every other joint its parent's times its spawn-time local, or the frozen matrices. `AnimationSystem::EvaluatePoses` uses it for a ragdolled entity in place of the clip (interpolated bodies, so drawn between ticks), and `SimAnimationSystem::JointModelMatrices` returns it, so hit zones, `JointWorld` and sockets follow the corpse.
7. **Persistence.** `RagdollComponent` (authored: `definitionPath`, `layer`, `collidesWith`, `selfCollide`, `freezeAfter`) is a codec object and `Carry::Scene`; the running state (`RagdollStateComponent`, `RagdollBoneComponent`) is `Carry::Block` in the Runtime checkpoint and not in a scene file. `StateHash` folds each only for an entity that has it. `SceneSwitch::ForEachReference` rewrites the bone references; a Switch keeps a ragdoll of a persisted character WITH its collision exceptions, which every load otherwise empties (`SceneSwitch::RagdollExclusions`, review). The definition path is an `AssetKind::Ragdoll` row of `AssetRefs`, reloaded and watched like a graph, and its content digest is hashed.
8. **The editor.** The joint section gets the type and `SwingLimit`; a Ragdoll section and Add Component entry, with a button that writes a definition generated from the model beside it.

**Steps**
1. This card (commit alone).
2. The cone-twist joint: `Joints`, the solver wiring, codec, inspector, UPGRADING, new suite `tests/test_ragdoll.cpp` (`add_engine_test`, counts, README row). Red first: the suite does not build without the type.
3. The definition: `Generate`, `ToJson`, `Parse`.
4. The spawner, the cap, the tick, exclusions, velocity and impulse.
5. The pose write-back (frame and tick).
6. Persistence: codec, checkpoint, hash, references, asset path, undo.
7. Editor, ARCHITECTURE, queue rows, tracker, `## As built`.

**Tests and controls** (every oracle has a control that must fail)
- Joint math: swing and twist angles of known rotations, past-pi twist limits, the overshoots.
- A bone hung by a cone-twist joint under gravity stays at the cone's edge; **control**: the same joint without limits swings to the bottom. A spun bone's twist stops at the limit; **control**: unlimited it keeps turning. A soft limit yields under the same load and a hard one does not.
- The generator on a built humanoid: the bone set, parents, shapes, masses; **control**: a lower `minBoneFraction` adds the hands. JSON round trip; a broken file is refused with a reason.
- A spawn gives one body per bone at the rest pose's places; the written pose equals the spawn pose (**control**: a moved body moves its joint and its descendants and no other).
- A 15-body humanoid falls on a floor, settles and sleeps under the cap; nothing is left below the floor; two runs hash alike; **control**: a different impulse hashes differently.
- The cap freezes the oldest; **control**: with room nobody is frozen. `freezeAfter` 0 keeps bodies; a destroyed character takes its bodies.
- A Runtime checkpoint taken mid-fall resumes bit for bit; **control**: without the state list it does not. The codec, Play/Stop and undo keep `RagdollComponent`.
- The four pinned replay scenes, `physics_bench`'s checksums, `test_joints`-type cases of `test_physics` unchanged.

**Owner decisions** (the simplest choice that does not close the other door; all recorded in the [local testing queue](../../2026-12-05-local-testing-queue.md), section 5)
- Ragdolls are SIMULATION bodies (hashed, replayed, a body can block a door), not cosmetic; HP4's cosmetic path is not used.
- One circular cone, no elliptic second half angle. The limits are hard stops unless `useSpring`.
- No blend from the animation into the ragdoll (the row's stretch goal), and no script ABI call: a ragdoll is started by C++ (a layer or a system).
- The cap is a registry setting a game sets in code, not a scene field.
- Self-collision inside one ragdoll is off; a frozen ragdoll has no bodies, so it blocks nothing.

**Not built**: blend-to-ragdoll, a script call, partial (upper body only) ragdolls, per-bone editing in the editor (the JSON file is edited by hand).

## As built

Design points 1 to 8 with the differences below. A registry with no ragdoll and no cone-twist joint is stepped and hashed as before: the replay pins and `physics_bench`'s checksums are as they were.

### Where it differs

- **Settling took three changes the design did not have.** Hard limits pulled a heap's joints apart by 15 to 25 cm and left some of 12 pushes moving for good; so the spawner makes the limits soft (12 Hz, critically damped, `RagdollComponent::limitFrequency`), moves the bodies after the solve (`integrateAfterSolve`, which alone held the joints to millimetres), and puts to sleep itself a ragdoll that has not moved 5 cm in a second (`restDistance`), because a creeping heap never passes the physics' own sleeping. An authored `ConeTwist` joint keeps hard stops. `angularDamping` of 1 or more zeroes the spin every step and was found to make a heap jitter; ragdoll bodies use 0.8.
- The velocity comes from the activation or the character's rigid body; a character controller stores none.
- A motion root (a parentless joint whose only child branches) gets no body, found on a rig whose root sits between the feet.
- A limit the spawn pose already breaks is widened to it.
- A scene switch keeps the bodies of a kept character by adding them to the kept set, not by rewriting references: entity handles are stable through a switch.
- A scene file holds a marker (`"RagdollBody"`) on each body; a body loaded without its owner (a Gameplay slot) is destroyed as it is loaded, before any physics step, and a Gameplay slot writes a ragdolled character with its animator playing as it did before (the joined review; before it, both waited for the first tick and the animator came back stopped).
- The pose pass poses a ragdolled entity with or without an animator, in its own pass.
- A character that is switched off has its ragdoll frozen at the next tick, so its bodies do not go on falling unseen.

### Measured (GCC 13.3, Release)

The test humanoid (15 bodies) pushed six ways and upright comes to rest within 30 s; its capsules' lowest point at rest is within 5 mm of the floor (the deepest mid-fall penetration was 13 mm), the worst joint separation over the run 0.15 m (under 5 cm at rest), the swing past the cone at most 9 degrees (soft limits). Controls: without limits the swing passes 30 degrees, with no collision mask it falls through, with `restDistance` 0 some heap stays awake.

### Seen to fail first, and controls

Each step's tests were run before their code (the persistence tests gave 29 failures first, the inspector's section was checked by taking it out: two failures). Controls in the suite: the same arm without limits swings to the bottom and a spun one keeps turning; a lower `minBoneFraction` adds the hands; a different impulse gives a different hash; with room nobody is frozen; an unmoving `freezeAfter` 0 keeps its bodies; a Gameplay slot does not resume and leaves no body; a non-ragdoll draws its clip; a changed definition file changes the hash.

### Checks run at the tip

`test_ragdoll` 617 checks (floor 595). The replay pins (`MainScene`, `SupersonicHeadless`) and the `physics_bench` checksums equal the recorded ones; `tools/check.sh docs` and the tick step check pass. A full ctest and a full `WERROR` build of all targets: see the lane's report. Not run: `tools/check.sh corpus`, MSVC, Clang (the integration gate and queue rows BK.HP8.01 to .04).

### Left

Blend-to-ragdoll, a script ABI call (no minor taken), partial ragdolls, motors, per-limb self collision, editing bones in the editor, an elliptical cone.

**Review fixes** (each with its test first). A Switch keeps a kept ragdoll's collision exclusions. A hand-made cone-twist joint has its twist zero where the bodies are aligned (ragdoll joints are bit for bit what they were). A rig with shared or missing joint names gets a key per joint. A character mirrored by its scale is ragdolled as its mirror image.

**The limb in the floor** (a weakness of the first version; a switch fixes most of it). The soft swing-limit spring turns a limb that is past its cone into the floor. A contact pushes it out by translation, and the joint position pass, which runs after, pulls it straight back, so it can lie inside the floor for good. `RagdollSettings::keepLimbsOutOfLevel` (off) changes one thing: a bone in a static or kinematic collider by more than the solver's slop, on a surface that faces up against gravity (within about 45 degrees), on a joint more than about a degree past its cone, is not pulled back into that collider by that joint, and the other end takes the share.

It is off because on it moves a pinned value: the yard of HS18's harness (`test_orderindependence`) has a ragdoll on a floor, and on by default its digest changed. A recording of a game with ragdolls would change the same way. Queue Section 5 asks whether it should be on.

Measured on GCC 13.3 with the test figure pushed at the chest (set A: 12 ways, impulses 15, 30 and 50, with and without lift; set B: 16 ways, stronger pushes at three heights, not used to choose the rule), 30 s each:

| | pushes leaving a body over 2 cm in | deepest at rest | joint gap over 5 cm at rest | still awake |
|---|---|---|---|---|
| set A, 72, off | 14 | 9.3 cm | 1 (6.8 cm) | 1 |
| set A, 72, on | 3 | 2.4 cm | 0 | 0 |
| set B, 144, off | 14 | 9.4 cm | 5 (6.6 cm) | 1 |
| set B, 144, on | 0 | 1.9 cm | 1 (11 cm, on a figure still awake) | 3 |

In set A the furthest a joint rests past its cone went from 26 to 13 degrees; in set B it stays high (40 degrees off, 36 on). In 240 piles of three figures (60 s, freezing on) the switch left as many unfrozen as before (75 against 76) and fewer with a body over 2 cm in (48 against 67).

Tried and not kept: turning contacts' position correction into a rotation; a push-out velocity for ragdoll contacts; a split impulse; extra contact iterations (they made it worse, as solving the cone joints first had); applying the rule whether or not the joint is past its cone (piles froze far less often: 122 of 240 did not); blocking any deep body against any pull.

**The trade in a narrow place.** The share a kept bone does not take goes to the other joint end, and where that end has nowhere to go the joint closes less well. A review measured it against walls with the first form of the rule, which acted on any level surface: with two walls 0.6 m apart, 24 pushes, the worst anchor gap of the run went from 0.15 to 0.27 m. The rule is now floor only, so a wall's pull is never handed on (`testAWallIsNoFloorForTheRule`). Measured with the alley (two static walls along the arms, 30 s a push, GCC 13.3):

| gap, pushes | worst joint gap of the run | runs ending over 5 cm / 10 cm | runs with a part over 2 cm in the floor |
|---|---|---|---|
| 0.45 m, 24, off and on | 19 and 18 cm | 16/7 and 13/6 | 2 and 0 |
| 0.6 m, 72, off and on | 15 and 20 cm | 14/3 and 21/4 | 15 and 0 |
| 0.8 m, 24, off and on | 9 and 14 cm | 0/0 and 1/0 | 7 and 1 |
| 1.0 m, 72, off and on | 14 and 15 cm | 10/1 and 5/2 | 25 and 1 |
| open floor, 72, off and on | 8 and 13 cm | 1/0 and 0/0 | 14 and 3 |

So in a narrow place a joint can still open a few centimetres wider than without the switch, and the floor gain is large. The same holds on a kinematic lift, where a review measured the worst transient gap going from 24 to 32 cm with no difference at the end. Handing the share on only while the joint is nearly closed was tried and changed little.

The state hash folds it only when on; no save and no recording carries it, so a game sets it in every run, as it sets `maxBodies`.

What it does not do: it does not act on a wall, a dynamic body, or the world ground plane. **On the ground plane capsules rest about 47 cm high** (a probe: the plane takes every collider but a box and a sphere for a unit box), which predates HP8's switch and is not fixed here.

**Seen to fail first**: `testAHardPushDoesNotLeaveALimbInTheFloor` gave 14 pushes over 2 cm, 9.3 cm and 26 degrees before the rule, and `testABoneInTheLevelIsNotPulledBackIntoIt` failed on the static and the kinematic floor. Both keep the switched-off run as a control.

**A dead character's own collider.** `Activate` does not switch it off: the invisible standing capsule goes on blocking movement, rays, thrown bodies and projectiles that meet it without hit zones. A game switches it off itself, right after `Activate`:

- Remove the collider, or set `isTrigger` (queries that include triggers, and projectiles with `hitTriggers`, still see a trigger), or set both `layer` and `collidesWith` to 0.
- `collidesWith = 0` alone is not enough: contacts and `CharacterController::Move` pass, but a ray and a projectile still meet it.
- A character with a dynamic (not kinematic) body has nothing left to stand on and falls for ever: set `isKinematic = true` in the same call.
- `Deactivate` works with the collider gone or changed (bones destroyed, the animator back). It puts neither the collider nor `isKinematic` back; the game does.
- A projectile with `hitHitboxes` meets a character with hit zones through the zones alone, which follow the limp pose; rays, movement and other projectiles still meet its own collider.

### Partial ragdolls and the blend into one (later, after the card's review)

Two of the pieces above ("blend-to-ragdoll" and "partial ragdolls") are built. `RagdollActivation::from` makes a partial ragdoll (bodies at and below one joint, kinematic anchors for what they hang from, driven each tick by `RagdollSystem::Drive`), and `RagdollActivation::blendSeconds` turns the pose read from the animation into the bodies' over that long while a simulated animator plays on. ARCHITECTURE 8x says how both behave. Both are off by default; an activation without them is what it was.

A whole ragdoll activated with a blend over a partial one turns the limb from how it showed (`RagdollStateComponent::blendFrom`), so the killing shot after a flinch does not snap the arm back to the animation.

A partial ragdoll's limbs pass through the colliders its living character hangs in (`RagdollSystem::OwnColliders`: its own, its parents' up to the first rigid body or controller, root motion's `body`), and a kept one has them back after a Switch. A query whose `QueryFilter::ignore` is the character, or a parent of the model, passes the partial ragdoll's limbs too (rays, sweeps, overlaps, the query index). A whole one passes the character's own entity alone: with the capsule on a parent its bones collide with that capsule, as before, until the game switches it off or calls `IgnoreCollision`.

Choices a game might want changed: a partial ragdoll needs a simulated animator (or none) rather than overlaying a frame-clock pose the tick cannot read; the blend mixes poses and does not drive the bodies toward the animation; a partial one is never frozen and the game ends it; its anchors count toward `maxBodies`. Not built: blending back out (getting up), motors, a script call, and joint overrides or IK on the animated part while the ragdoll is up.

`test_ragdoll` then: 1193 checks (floor 720).

## Added later: the script calls (ABI 14.19, 27 December 2026)

The script call is built: `ctx->ragdoll` has `activate` and `deactivate` (queued, made in the `commands` step after the spawns in the order asked, never for a character destroyed at that boundary), `isRagdoll` and `isPartial`. Two defects in partial ragdolls on a rig with clips and no animator were fixed with it (a test failing first).

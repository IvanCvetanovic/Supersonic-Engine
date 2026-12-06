# S2 mutants and the statement-deletion sweeps

The character controller and platformer physics (card S2) were held to the discipline of S1, S3 and X1: one deliberate defect at a time in the new code, each run through the gates, and then every
statement of every function the card created deleted in turn. This folder has the patches, the harness that made them and the account of what survived. The method is S1's
([2026-12-06-s1-mutants](../2026-12-06-s1-mutants/README.md)): a scratch worktree, one defect at a time, built and run, then put back.

```bash
git worktree add /tmp/w1-mut-s2 <the commit that carries this folder>          # removed after
cmake -S /tmp/w1-mut-s2 -B /tmp/w1-mut-s2/build -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DSUPERSONIC_BUILD_EDITOR=OFF
python3 tools/run_mutants.py /tmp/w1-mut-s2 <out dir> all > mutants.tsv      # the 105 named defects, patches into <out dir>/patches
WT=/tmp/w1-mut-s2 OUT=<out dir> tools/sweeps.sh                              # the statement-deletion sweeps (the line ranges are this commit's)
```

Release, GCC 13.3, `SUPERSONIC_WERROR=ON`, the editor not built (it has no gate here), a shared four-core cloud box. **A gate that exits non-zero KILLED a mutant**, a crash or a hang counts as a kill (a
suite that runs two minutes in a sweep is a hang), and a mutant that does not compile under `-Werror` is not run: it has a variant that does. The suites a mutant runs are all ten that can see S2
(`test_character`, `test_physics`, `test_contacts`, `test_determinism`, `test_serialize`, `test_undo`, `test_scripts`, `test_scriptabi`, `test_shapecast`, `test_replay`), and `test_scripts` loads the
real sample plugin. The suites a sweep row runs are the ones that can see its file (`tools/sweeps.sh`).

**One harness hazard, found and fixed in this card.** The runner restored a mutated file with `git checkout`, which puts the LAST COMMIT's text back: in a tree that carries uncommitted work (the
tests and fixes made between two passes) every restore silently reverted the sources, and a pass ran its later mutants over old sources with new tests. The pass that did it was thrown away and
rerun; the runner now writes back the text the file had when the run began, and writes each patch as the mutation alone (`difflib`), not as `git diff` of the tree. A sweep (`sweep.py`) always wrote back
its own copy.

## The result

**105 named defects, 102 caught and 3 survived** (the three are below, with the reason each cannot be told from the code it replaces). This is ONE COMPLETE RUN of all 105 on the final sources
and the final tests (`/home/user/w1-evidence/S2/mutants/out4.tsv`, outside git, and the table). Earlier passes, on the way: the first (104 defects) caught 70, missed 20, 13 did not compile under `-Werror` and 1 matched nothing; the second (108) caught 96, missed 9, 2 did not
compile and 1 was stale; the third (105) caught 100, missed 4 and 1 did not compile. Every miss of the first three was read, and each was answered by a test
(the band's number and its edges, an Exit event with a normal, a surface exactly at the limit, a zero normal, a fall limit that must not touch a rising body, a pair threshold read from the second
body, the division of `MoveKinematic`, the first body of a pair, a missing controller key, a teleported rider, the skin, a locked axis, depenetration bounded per tick, a falling character that must not be
snapped to a floor below, the own-entity move of a platform, `floorEntity` handed to a script, `maxFallSpeed` in the hash), by redundant code that was removed (the next section), or is one of
the equivalents K14, K32 and K33 below.

**The statement-deletion sweeps: 595 single-line statements of the code the card wrote, 256 caught, 11 survived (all equivalents or watchdogs, below), 328 do not compile without the statement** (a
declaration, a `return` of a value, a lambda's body: not a mutant under `-Werror`, and the named defects above stand where a deletion could not). `sweep-results.tsv` has the verdict on every
statement, with the first failing check. The FIRST run of the sweeps, before any of what they found was answered, had 613 statements: 188 caught, **97 survived**, 328 did not compile. That run is
why `test_character` grew from 1770 to 1851 checks, `test_scripts` from 185 to 233 (one more case that loads the real plugin), `test_physics` from 1521 to 1552, and why the sources are 15 lines
shorter (net) than they were.

## What the sweeps found (the 97 survivors of the first run)

Each group says what no case had asked and what answered it.

- **`CharacterController.cpp` (42).** The log: a call on no entity, a destroyed one and a transform-only entity (`testWhatIsNoEntityIsRefusedWithoutALogLine`: nothing, nothing and one line), and a second reason
  for one entity being a second line. A tick of 0 (`testATickOfNothingChangesNothing...`: the velocity comes back to the bit, the state is what it was, `ticksSinceGrounded` does not count it). A
  position lock on x and on y (only z had been held). The controller's own band: a collider 5 mm off the floor is standing, not overlapping, though the scene's band is 12 mm. The game's own accept
  hook (`CharacterMoveOptions::accept`, S35's way in), with its user pointer. The wall a Move reports when it meets two (the most vertical; the lower entity among equals; a leaning wall after a straight
  one does not take its place). A deep embedding (half a metre out per Move, and the rest a surface it is against), the deepest of several overlaps first, what it is inside before what it touches (both
  need the entities made in the order the walk meets them in: the walk lists the LAST entity made first), four passes and no more on a clutter (a seeded scene), a character walked into the rock from
  deep inside it. `result.moved` is the position's change and `result.slides` counts the slides. The floor and the floor's velocity are forgotten in the air; a floor turned and then still carries nothing, to
  the bit. A step is a slide, and with one slide allowed it is the last (a wall behind the step, taken at 30 m/s); a crate is pushed once per Move however often it is met (a wedge found by a search over
  seeded scenes: 36 of 1056 met a crate twice, and this is the smallest, written out by hand). A parented floor is warned about exactly once. `TrySetHeight`: an ignored partner is not in the way, a refusal
  gives the position back, standing at the height it has changes nothing to the bit (a hash folds the sign of a zero), a zero or non-finite `up` is the world's +y for a crouch too. **Removed as redundant**:
  the null checks of the entity tie-break (the null entity's index is the largest, which does the same), `result = CharacterMoveResult{}` in the refusal (nothing had been written to it), `remaining = 0` after
  the last cast (a dead store), `if (!(glm::length(normal) > 0.5f)) normal = up;` (a zero floor normal makes the slope step do nothing, which is what `up` did), and the entity guard of `TrySetHeight`.
- **`ContactSurface.cpp` (4).** Two equally vertical walls: the lower entity's normal, whichever the list names first; the null checks of the tie-break removed, as above.
- **`PhysicsSystem.cpp`, the impulse API and `MoveKinematic` (22).** The arm and the tensor of EVERY kind of collider: a capsule and a sphere with an offset collider, a sphere that is not of radius 0.5 and one under a scale, a hull
  whose bounds are not centred on its origin (2 x 1 x 1 at (1, 0.5, 0): `WorldInverseInertia`'s centre and tensor), a hull that did not load (no inertia, the push alone). What is not a body takes
  nothing and leaves the helper's outputs zero, whatever they held (no entity, a destroyed one, no transform, no rigid body, no collider). A radius that is not finite pushes nothing (it would be everything
  in the scene), a trigger is not pushed by a blast. The partners of a destroyed entity, of an entity with itself and of a joint to nothing. **Removed as redundant**: the entity guards of `dynamicBodyOf`,
  `WorldInverseInertia` and `MoveKinematic` (EnTT's `try_get` and `all_of` answer for a null or stale handle in every build: `contains` compares the version), a second assignment of the default shape, and
  the capsule's `max(half height, radius)` that `inverseInertiaLocal` takes itself.
- **`ScriptEngine.cpp`, the character glue (10).** The own-entity rule for the rotation and the scale (a script that turns itself on its side, or makes itself half as big again, before the call is
  moved as the collider it set), a crouch after a teleport, and every field of the state a script is given (`onWall`, `onCeiling`, `ticksSinceGrounded`, `wallNormal`, `floorVelocity`) against the controller's own.
  **Removed**: the pull of the rotation and the scale back into the context (a call moves only the position).
- **`StateHash.cpp` (1).** A pin of the limits block's bytes (`e2f0307762ac5271` for a body at gravity scale 2.5, speed limit 7 and fall limit 3): "moves the hash" cannot see a lost domain tag.
- **`PhysicsQueries.cpp` (1).** `if (!std::isfinite(band)) return kShapeCastRestDepth;` was unreachable (every input is bounded and finite by then, and a NaN loses to the constant in the `max`): removed.
- **`ComponentCodec.cpp` (2).** Two lines at the edge of the range that the card did not write (`AllowSleep`, a box's `Center`): the range was narrowed, not the lines answered.
- **The sample plugin's scripts (15).** `PlatformerCharacter`'s coyote time (the sixth tick after the ledge does not jump, the fifth does, a jump uses the window up), jump buffer (pressed four ticks before landing
  jumps, five does not, a hop shorter than the buffer is one hop), fall limit (24 m/s) and `PlatformLiftScript` (the scene's x and z to the bit, a triangle of 3 m at 1.2 m/s along y, axis 0 and the other parameters) were
  held by nothing: the demo scene's run in `test_character` uses TRANSCRIBED copies of the two scripts, not the plugin's. `test_scripts`'s harness, which loads the real plugin, now runs all of it.

Two things found on the way, outside any row. **The random scenes of `test_character` were not the same on GCC and Clang**: a generator that draws inside the arguments of a call (`glm::vec3(rng(), rng(), rng())`) draws
in the order the compiler likes, so the two compilers made different scenes and printed different numbers (264 and 269 scenes compared). It draws in a fixed order now and both print 264 / 236 / 76 / 0.001612 m.
And a walker pressed into the floor by its own gravity spends a slide on the floor each Move, so `maxSlides` 1 walks nowhere: written down at the field and in ARCHITECTURE.md 7p.

## The three named defects that survived, and the eleven statements that did

Each was read, and each is the same behaviour as the code it replaces, for a reason a test cannot get under.

- **K14, a step ignores a ceiling above the lift** (`lift = stepHeight` and not the room under the ceiling). Raising the character into a ceiling is refused anyway by the forward cast at the raised
  height (it starts overlapping, so the room ahead is 0 and no forward is made): the overhead cast saves a wasted attempt and changes nothing.
- **K32, a resting touch is taken for an overlap by the start check** (the pre-pass of a character asked to go nowhere). Its cast goes DOWN a millimetre, so the only resting touch it can find is a floor; pushing out of
  it by a penetration of 0 records the floor, which the floor probe finds anyway.
- **K33, a ceiling is tried as a step.** The step lifts the character first, and a ceiling above it is what stops the lift: no step is made.
- **`CharacterController.cpp` 85 and 86 (the box's reach in `reachDown`).** The guard that refuses a step whose contact is higher above the feet than `stepHeight` exists for a ROUND bottom (a capsule rides a step 5 cm
  taller than the height asked for: K31 holds that). A box has a flat bottom: a contact higher than `stepHeight` above its feet is turned away by the forward cast at the raised height and the `climbed` bound, and
  `testABoxClimbsTheStepsWithinTheOffsetAndNoOther` (0.25 climbed, 0.35 and 1.0 walls) holds the same answers with and without the line.
- **187 and `ContactSurface.cpp` 64, the `break;` at the end of the last `case` of a switch.**
- **257 and `PhysicsSystem.cpp` 650, `reportInitialOverlap = true` and `includeTriggers = false`.** Statements of what the option's default is: they pin the controller and the blast to the behaviour instead of to the
  default, and only a change of the default could tell them from a deletion.
- **340 and 349, `++casts`, and 348, `if (!(length >= kMinMotion)) break;`.** The cast counter is the watchdog under the loops (every loop is also bounded by the slides, the passes and the 0.5 m); the guard is the
  defence for a motion of exactly 0 (a corner stop writes one), which the cast then answers without a hit. A walk into rock from deep inside it, which reaches the nearest thing to that, was tried: the line is not needed there.
- **`PlatformerCharacter` 509 and `PlatformLiftScript` 561, the early returns for a context with no blocks.** A host of this ABI always has them; the guard is for a host that does not.

## What the sweeps and the named defects do not cover

The Inspector and the hierarchy's Create menu (`InspectorPanel.cpp`, `SceneHierarchyPanel.cpp`): ImGui widgets that no gate drives, so no defect of them can be caught by one (the writer, the reader and the undo case
that carry what they edit are rows above). MSVC, a Debug build, a 32-bit build, `libc++` and a second CPU. The 328 statements that do not compile when deleted are held by the named defects where one
was written for them, and by nothing else. The numbers `test_character` pins (the demo scene's hash, the crate's velocity in the wedge, the clutter's end positions, the limits block's hash) are numbers this
build recorded, which a mutant can move and an analytic result cannot confirm: `fc66785622e987b2` is the same on GCC 13.3 and Clang 18.1.3 and a prediction for every other machine.

## The named defects

Patches: `patches/<id>.patch`, made by `tools/run_mutants.py` as the mutation alone against the file as it stood. A row names the first failing check of the first failing suite, not all of them.
`B` (5) are the band of step 0, `A` (14) the body's gravity scale, limits and rest thresholds, `I` (21) the impulse API, `MoveKinematic` and the partners list, `C` (11) the contact surface, `H` (9) the hash and the
codec, `K` (37) the controller and `E` (8) the script glue.

| Id | What it breaks | File | Caught by |
|---|---|---|---|
| B01 | the band never widens: 2 cm slop reads overlapping again | `PhysicsQueries.cpp` | `test_shapecast`: slop 2 cm, a box on a box: as touching, not as overlapping (the default options) |
| B02 | the band may be NARROWER than the constant (a scene at its defaults gets 11.4 mm, not 12) | `PhysicsQueries.cpp` | `test_shapecast`: the defaults: the band is twice the deepest rest, never less than the constant (0.011362 against 0.012000) |
| B03 | the sink term is dropped: gravity and step rate no longer widen the band | `PhysicsQueries.cpp` | `test_shapecast`: slop 2 cm: the band is twice the deepest rest, never less than the constant (0.040000 against 0.041363) |
| B04 | the default is the old constant again | `PhysicsQueries.cpp` | `test_shapecast`: slop 2 cm, a box on a box: as touching, not as overlapping (the default options) |
| B05 | the step rate is not read | `PhysicsQueries.cpp` | `test_shapecast`: 30 steps a second: the band is twice the deepest rest, never less than the constant (0.012000 against 0.015453 |
| A01 | gravityScale is not applied | `PhysicsSystem.cpp` | `test_physics`: a scale of 0.5 falls half as far in a second |
| A02 | a NaN scale reaches the velocity | `PhysicsSystem.cpp` | `test_physics`: a NaN scale falls as the scene's gravity does |
| A03 | a scale under 1 (a float, a hover, a rise) is ignored | `PhysicsSystem.cpp` | `test_physics`: a scale of 0.5 falls half as far in a second |
| A04 | the fall limit also holds a body that is rising (abs of the component) | `PhysicsSystem.cpp` | `test_physics`: maxFallSpeed does not hold, or touch, a body that is rising: two seconds at a scale of -1 is 19.62 m/s (287201 |
| A05 | the fall limit is along world -y and not the scene gravity | `PhysicsSystem.cpp` | `test_physics`: the fall limit is measured along the scene's gravity (here +x) |
| A06 | an over-limit body is stopped, not held | `PhysicsSystem.cpp` | `test_physics`: maxLinearSpeed 5 holds the LENGTH of the vector |
| A07 | a flagged body is clamped before the solve as well as after | `PhysicsSystem.cpp` | `test_physics`: a flagged body's bounce is the solve's 25 m/s held to the limit by the post-solve clamp (peak 5.000000) |
| A08 | a flagged body is never clamped after the solve | `PhysicsSystem.cpp` | `test_physics`: a flagged body leaves every step at or under the limit (peak speed 25.000000) |
| A09 | the rest threshold ignores the gravity scale (the body hops for ever) | `PhysicsSystem.cpp` | `test_physics`: gravityScale 3 on a floor: no upward velocity above 0.05 m/s once it is at rest (it hopped at 0.147156) |
| A10 | the ground plane rest speed ignores the gravity scale | `PhysicsSystem.cpp` | `test_physics`: gravityScale 3 on the world ground plane: no upward velocity above 0.05 m/s once it is at rest (it hopped at 0 |
| A11 | the pair threshold reads only side a | `PhysicsSystem.cpp` | `test_physics`: gravityScale 3 on a floor: no upward velocity above 0.05 m/s once it is at rest (it hopped at 0.147156) |
| A12 | the pair threshold reads only side b | `PhysicsSystem.cpp` | `test_physics`: gravityScale 3, the body first in the pair: rests and sleeps too (hop 0.147359, asleep at -1) |
| A13 | the clamp is gone from the integrate loop | `PhysicsSystem.cpp` | `test_physics`: maxFallSpeed 12: never above 12 m/s along gravity in five seconds of fall |
| A14 | the lock is not applied before the clamp (and not at all) | `PhysicsSystem.cpp` | `test_physics`, `test_determinism`: a body locked along z never moves along it - exactly, not nearly |
| I01 | AddImpulse does not divide by mass | `PhysicsSystem.cpp` | `test_physics`, `test_scripts`: dv = J / m, to the bit |
| I02 | AddImpulse ignores the position lock | `PhysicsSystem.cpp` | `test_physics`: the locked axis takes none |
| I03 | a kinematic body takes an impulse | `PhysicsSystem.cpp` | `test_physics`, `test_scripts`: a kinematic body is refused (unlike scriptAddForce, which feeds it a velocity nothing integrates) |
| I04 | a body of mass 0 takes an impulse (and divides by nothing) | `PhysicsSystem.cpp` | `test_physics`: a body of mass 0 is refused |
| I05 | a NaN impulse is accepted | `PhysicsSystem.cpp` | `test_physics`, `test_scripts`: a NaN impulse is refused |
| I06 | a switched-off entity takes an impulse | `PhysicsSystem.cpp` | `test_physics`: a switched-off entity is not in the world: refused |
| I07 | a sleeper's tensor is the stored zero: the spin vanishes | `PhysicsSystem.cpp` | `test_physics`: the sleeper took the same spin as the awake twin and the closed form I^-1 (r x J) = (0.3, -1.2, 0), not zero ( |
| I08 | the arm starts at the entity origin, not the collider centre | `PhysicsSystem.cpp` | `test_physics`: the arm of a collider with an offset starts at the collider's centre: spin (0, -1.5, 0), not (0, -3, 0) |
| I09 | the inertia is not rotated into the world | `PhysicsSystem.cpp` | `test_physics`: a box turned about two axes: the spin the solver gave equals inverseInertia x (r x J) (solver -7.336472 -23.39 |
| I10 | the rotation lock is not applied to the tensor | `PhysicsSystem.cpp` | `test_physics`: a box with a rotation lock about z: the spin the solver gave equals inverseInertia x (r x J) (solver 0.000000 |
| I11 | the falloff grows with distance | `PhysicsSystem.cpp` | `test_physics`: the body past the radius has no weight and is not counted (got 4) |
| I13 | MoveKinematic multiplies by the reciprocal (not the bits of the division) | `PhysicsSystem.cpp` | `test_physics`: (target - position) / dt at 1/120, bit for bit (not times the reciprocal) |
| I14 | the dt <= 0 guard is gone | `PhysicsSystem.cpp` | `test_physics`: dt <= 0 writes a zero velocity |
| I15 | a parented body is moved by the world delta in local space | `PhysicsSystem.cpp` | `test_physics`: and its local position moved by the world delta carried through the parent (+1 along its own x) |
| I16 | a dynamic body is teleported by MoveKinematic | `PhysicsSystem.cpp` | `test_physics`, `test_scripts`: a dynamic body is refused |
| I17 | collideConnected is ignored by CollectIgnoredPartners | `PhysicsSystem.cpp` | `test_character`, `test_physics`: and one whose joint lets the connected bodies collide is an obstacle |
| I18 | a broken joint still holds a pair apart | `PhysicsSystem.cpp` | `test_physics`: nor a broken one |
| I19 | a joint to a switched-off body still holds a pair apart | `PhysicsSystem.cpp` | `test_physics`: nor one whose other end is switched off |
| I20 | a joint names its partner from one end only | `PhysicsSystem.cpp` | `test_character`, `test_physics`: a body a joint holds apart from the walker is walked through |
| I21 | partners are neither sorted nor unique | `PhysicsSystem.cpp` | `test_physics`: appended after what was there |
| I22 | an exception names its partner from one side only | `PhysicsSystem.cpp` | `test_character`, `test_physics`: a crate the game told the solver to ignore is walked through |
| C01 | the event sign is applied the Contact way (flips twice) | `ContactSurface.cpp` | `test_contacts`: scene 0: the events built from the same contacts give the same flags, normals and floor |
| C02 | self as a: the normal is not flipped | `ContactSurface.cpp` | `test_contacts`: a floor under self as a: floor only |
| C03 | self as b: the normal is flipped | `ContactSurface.cpp` | `test_contacts`: the same floor with self as b: the same answer |
| C04 | a trigger is a surface (contacts) | `ContactSurface.cpp` | `test_contacts`: a trigger is not a surface |
| C05 | an Exit event is a surface | `ContactSurface.cpp` | `test_contacts`: an Exit event with a normal is not a surface |
| C06 | the steepest floor wins | `ContactSurface.cpp` | `test_contacts`: its normal points up, from the floor toward self, and it names the floor |
| C07 | a tie goes to the higher entity index | `ContactSurface.cpp` | `test_contacts`: two equal floors: the lower entity index |
| C08 | the least vertical wall wins | `ContactSurface.cpp` | `test_contacts`: its normal points back at self (-x) |
| C09 | the slope limit is not held to 0..89 | `ContactSurface.cpp` | `test_contacts`: held to 0..89 |
| C10 | a surface exactly at the limit is a wall | `ContactSurface.cpp` | `test_contacts`: a normal exactly at the limit is a floor |
| C11 | a zero normal is a surface | `ContactSurface.cpp` | `test_contacts`: a live event with a zero or a NaN normal is not a surface of any kind |
| H01 | maxFallSpeed is not hashed | `StateHash.cpp` | `test_determinism`: a fall limit of 13 is another state than 12: the value is folded |
| H02 | the three fields are always folded (every hash moves) | `StateHash.cpp` | `test_character`, `test_determinism`: and it is the number this build recorded |
| H03 | floorLocalPoint is not hashed | `StateHash.cpp` | `test_character`: floorLocalPoint moves the hash |
| H04 | the floor entity is not hashed | `StateHash.cpp` | `test_character`: floorEntity moves the hash |
| H05 | ticksSinceGrounded is not hashed | `StateHash.cpp` | `test_character`: ticksSinceGrounded moves the hash |
| H06 | lastPosition is not hashed | `StateHash.cpp` | `test_character`: the position at the end of the last move moves the hash |
| H07 | GravityScale is always written | `ComponentCodec.cpp` | `test_serialize`: and the block is exactly the one written before the key existed: "RigidBody": { "Velocity": [0, 0, 0], "Mass": |
| H08 | MaxFallSpeed is not read | `ComponentCodec.cpp` | `test_serialize`, `test_undo`: the three keys read back to the bit |
| H09 | a missing StepHeight reads 0.3 | `ComponentCodec.cpp` | `test_serialize`: an empty controller object reads every field as its default |
| K01 | the skin is not added to the cast shape | `CharacterController.cpp` | `test_character`, `test_scripts`: a skin's gap above the floor: 0.900000 |
| K02 | the cast calls the skin an overlap | `CharacterController.cpp` | `test_character`: within the skin of the floor and idle: not moved ((0.00000, 0.92000, 0.00000)) |
| K03 | a wall can be climbed by sliding up its face | `CharacterController.cpp` | `test_character`: a 60 degree ramp is not climbed (y 7.879179) |
| K04 | a slide may turn back against the motion (no corner stop) | `CharacterController.cpp` | `test_character`: scene 18: the controller ends within 4 mm of the reference (it is 1.217793 away; reference hits 2) |
| K06 | the snap has no dead band (an idle walker creeps by rounding) | `CharacterController.cpp` | `test_character`: half a millimetre off the contact: grounded, and left where it is (y 0.920000) |
| K07 | stopOnSlope is ignored | `CharacterController.cpp` | `test_character`: 1000 idle ticks on 30 degrees: the position is bit-for-bit what it was, grounded on every one |
| K08 | constantSpeedOnSlope is ignored | `CharacterController.cpp` | `test_character`: with constantSpeedOnSlope it climbs at the speed it walks on the flat, 4 m/s along the slope: 2.712807 to 2.71 |
| K09 | a floor that did not move is carried by its inverse matrix round trip (rounding noise) | `CharacterController.cpp` | `test_character`: and floorVelocity is zero |
| K10 | the carry is the floor's translation only (a turning platform does not carry) | `CharacterController.cpp` | `test_character`: a platform spinning at 1 rad/s with the walker 3 m from the pivot, 60 Hz: its offset in the platform's frame s |
| K12 | partners the solver ignores are obstacles | `CharacterController.cpp` | `test_character`: a crate the game told the solver to ignore is walked through |
| K13 | a shoved crate is pulled | `CharacterController.cpp` | `test_character`: pushImpulse 2: the crate's first velocity is 2 kg x 3 m/s / its 2 kg mass = 3 m/s (-1.731959) |
| K14 | a step ignores a ceiling above the lift | `CharacterController.cpp` | **survived** (see below) |
| K16 | a character that is not grounded is snapped down too (a jump is pulled back) | `CharacterController.cpp` | `test_character`: and it is not grounded yet |
| K17 | a slope's lift comes back to the game as a jump | `CharacterController.cpp` | `test_character`: with constantSpeedOnSlope it climbs at the speed it walks on the flat, 4 m/s along the slope: 5.425614 to 5.42 |
| K18 | a parented character is moved | `CharacterController.cpp` | `test_character`: a parented character is refused |
| K19 | a warning is logged on every call | `CharacterController.cpp` | `test_character`: standing on a parented floor logs one line, when it is first found (10) |
| K20 | ties are not broken by entity index (the first the walk gave) | `CharacterController.cpp` | `test_character`: stepHeight 0.2 meets a step of 0.25 as a wall, at its edge: at (5.80734, 1.17000, 0.00000) |
| K21 | a resting touch beats an overlap at the same distance | `CharacterController.cpp` | `test_character`: out within two ticks |
| K22 | depenetration is not bounded per tick | `CharacterController.cpp` | `test_character`: and by no more than the bound in a tick (0.720000) |
| K23 | a teleport is carried back (lastPosition not recorded) | `CharacterController.cpp` | `test_character`, `test_scripts`: a platform at 2 m/s, 60 Hz: its offset in the platform's frame stays within 1e-3 over 300 ticks (worst 1000000 |
| K24 | a moved character is carried to where its floor point went | `CharacterController.cpp` | `test_character`: the teleported rider stays where it was put (x 0.200000 from 2.166667) |
| K25 | a parented floor is tracked | `CharacterController.cpp` | `test_character`: standing on a parented floor logs one line, when it is first found (0) |
| K26 | floorVelocity is not reported | `CharacterController.cpp` | `test_character`, `test_scripts`: a platform at 2 m/s, 60 Hz: floorVelocity is the platform's displacement over the tick / the tick (worst error |
| K27 | ticksSinceGrounded never counts | `CharacterController.cpp` | `test_character`, `test_scripts`: a jump is not snapped back to the floor: eight airborne ticks, ticksSinceGrounded counts them |
| K28 | a jump is grounded by the probe in the tick it leaves | `CharacterController.cpp` | `test_character`, `test_scripts`: a jump is not snapped back to the floor: eight airborne ticks, ticksSinceGrounded counts them |
| K29 | a NaN tick is accepted | `CharacterController.cpp` | `test_character`, `test_scripts`: a NaN tick: refused |
| K30 | a tick of 0 leaves the body's old velocity | `CharacterController.cpp` | `test_character`: a tick of 0 moves nothing and writes a zero velocity |
| K31 | a step is tried however high what is hit is above the feet | `CharacterController.cpp` | `test_character`: stepHeight 0.2 meets a step of 0.25 as a wall, at its edge: at (5.92811, 1.17000, 0.00000) |
| K32 | a resting touch is taken for an overlap by the start check | `CharacterController.cpp` | **survived** (see below) |
| K33 | a ceiling is tried as a step | `CharacterController.cpp` | **survived** (see below) |
| K34 | an airborne character is held as if idle on a slope | `CharacterController.cpp` | `test_character`, `test_scripts`: standing on the floor: grounded |
| E01 | the context is not pushed into the transform before a move (a teleport is lost) | `ScriptEngine.cpp` | `test_scripts`: got 0.100000, expected 10.050000 |
| E02 | the transform is not pulled back (the stale position overwrites the move) | `ScriptEngine.cpp` | `test_character`, `test_scripts`: and went somewhere: (0.00000, 1.00000, 0.00000) |
| E03 | the own-entity rule is off | `ScriptEngine.cpp` | `test_character`, `test_scripts`: and went somewhere: (0.00000, 1.00000, 0.00000) |
| E04 | moveKinematic: the context is not pushed in | `ScriptEngine.cpp` | `test_scripts`: got 100.000000, expected 40.000000 |
| E05 | moveKinematic: the transform is not pulled back | `ScriptEngine.cpp` | `test_character`, `test_scripts`: the lift rose (to 0.250000 from 0.25) |
| E06 | floorEntity is not reported to a script | `ScriptEngine.cpp` | `test_scripts`: and the floor it stands on, as a token |
| E07 | the velocity to carry is not reported | `ScriptEngine.cpp` | `test_character`, `test_scripts`: and it is the number this build recorded |
| E09 | the binding names no own entity | `ScriptEngine.cpp` | `test_character`, `test_scripts`: and went somewhere: (0.00000, 1.00000, 0.00000) |
| K36 | the passes and the distance of depenetration are not bounded | `CharacterController.cpp` | `test_character`: and what is left of it is a surface it is against, not a silent giving up |
| K37 | a start inside something is not pushed out while the character has a motion to make | `CharacterController.cpp` | `test_character`: put on a 60 degree face it slides down (y 2.350000) |
| K38 | the surface a character is pushed off is not a surface it touches | `CharacterController.cpp` | `test_character`: the wall it was pushed out of is a wall it touched |
| K39 | depenetration ignores the locked axes | `CharacterController.cpp` | `test_character`: and is pushed out along its plane: z is +0 |
| K40 | a standing character is never snapped down (walking down a slope leaves the floor) | `CharacterController.cpp` | `test_character`: 5 cm up, grounded the tick before, within the snap distance: dropped back onto the floor (y 0.970000) |
| K41 | a character asked to move nowhere is not pushed out (the pre-pass is gone) | `CharacterController.cpp` | `test_character`, `test_scripts`: out within two ticks |

The statement-deletion verdicts are in [sweep-results.tsv](sweep-results.tsv) and the harness in `tools/`.

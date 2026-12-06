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

**105 named defects, 102 caught and 3 survived** (the three are below, with the reason each cannot be told from the code it replaces). This is ONE COMPLETE RUN of all 105 on the sources and the tests of the closing commit's parent (seven suites were edited after it ended: the review pass found it and says so below; it re-ran the mutants of the code it changed, not these 105 again) (`/home/user/w1-evidence/S2/mutants/out4.tsv`, outside git, and the table). Earlier passes, on the way: the first (104 defects) caught 70, missed 20, 13 did not compile under `-Werror` and 1 matched nothing; the second (108) caught 96, missed 9, 2 did not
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


## The review pass (6 December 2026)

A review of the branch (`128323f..bc42853`) found real defects; each was fixed with a failing case first (the commits are in the tracker row; the UPGRADING entry "S2, review pass" has the eleven items). The
fixes are code, and code earns the same discipline: **45 defects were named for what the pass wrote or changed** (`tools/mutants_review.py`, run by `tools/run_review_mutants.py`; the patches are
`patches/R*.patch`, 44 of them: R42 was withdrawn when its statement was removed as an equivalent), and **the statements of that code were deleted one at a time** (`tools/sweeps_review.sh`, results in
`sweep-results-review.tsv`). Same box and harness as above (Release, GCC 13.3, `SUPERSONIC_WERROR`, the ten suites that can see S2, `test_scripts` loading the real plugin); the sources of the run are the tip
the pass ended on, less the cases answered below.

**44 named defects: 41 killed, 3 survive as equivalents** (R31, R33, R44, below). The first run (45 entries) killed 37, left 8 alive and built 3 not at all under `-Werror`; each was read:
the three that did not build were given variants that do (R12, R18, R24: killed); R20 and R22 (a carry or a start whose length overflows) were answered by a platform teleported to 1e30 m and a character
standing there; R34 and R35 (the carry cast with its own floor; a blocked carry applied whole) by a tilted platform carried at 8 m/s, deeper than the skin's band, and a platform that jumps 6 m through a 10 cm
wall; R42 (`up * max(rise, 0)`) was an equivalent of dropping the term in a branch where the character is not jumping, and the term was removed. The table is the second run, on the sources and cases the answers left,
with R34, R35, R37 and R38 re-run after the tilted case was turned the way that brings its surface up under the rider.

- **R31, an overlapping hit is taken for the floor's edge too.** An overlap whose normal is vertical and whose point is within 2 mm of the lowest plane needs a vertical overlap of under 2 mm, which the skin's band (2.1 cm)
  forgives: it cannot be reported as an overlap.
- **R33, the point may not lie below the lowest plane (`fabs`).** The contact point is on the cast shape's own surface at the hit, so it is never meaningfully below the shape's lowest plane: the signed test and the
  absolute one answer alike.
- **R44, a step height of 0 does not switch the step off.** With a step height of 0 the step branch refuses after one wasted cast (`lift >= 1 mm` fails); `canStep` without the height is the same answer for the price of that cast.

**The statement-deletion sweep: 252 single-line statements of the new or changed code, 113 killed, 112 do not compile without the statement, 27 survived.** The survivors, each read:

- **16 are not S2's** (`SampleScripts.cpp` 591 to 608: the host guard and the registrations of the plugin's older scripts, which the range took in by accident; `PlatformerCharacter` and `PlatformLiftScript` are 609 and 610, killed).
- **2 are equivalents, kept.** `caster.options.reportInitialOverlap = true` (the option's default; the same entry as the first pass's) and the `scratch.clear()` before the second ask for every hit (the first eight stay
  in the list ahead of the same hits again: a duplicate changes no tie).
- **9 were answered**: `caster.accept.up = up` (a box in a world with up = +z crosses the seams of tiles: `testABoxInAZUpWorldCrossesTheSeamsOfTiles`); the carry's partial move to a wall (the case now holds the rider
  to the wall's skin to 3 mm, for the platform that walks into it and the one that jumps 6 m through it); the NaN scale of `TrySetHeight` (returns false, changes nothing); the floor's saved rotation and scale
  in the crouch's carry bookkeeping (a crouch between a turned, scaled platform's move and the rider's keeps its feet in the platform's frame to 2 mm); and four statements that could not matter and are
  **removed**: `TrySetHeight`'s second `OfEntity` guard (the entity answered a line before), the floor's saved position (a displacement is a direction), and `finiteShape`'s orientation loop (the placement is refused
  upstream when its axes are not numbers). The re-run of the answered statements is at the end of `sweep-results-review.tsv` (RR rows).

**The lines the first pass's sweeps stopped short of** (a finding of the review: `StateHash.cpp` 295 to 335, `ComponentCodec.cpp` 413 to 435 and 1106 to 1110, `PhysicsQueries.cpp` 1486 to 1504 (the effective options),
`ScriptEngine.cpp` 1510 to 1530 and the plugin's 609 and 610) were swept too: 14 + 14 + 4 + 3 + 12 + 2 killed and 11 + 0 + 0 + 8 + 3 that do not compile, none survived (rows X4 to X8 of `sweep-results-review.tsv`).

**Two things the pass learned about its own work.** A test that edits a file by `python` replace must count the functions it expects afterwards: a replacement whose end marker was the NEXT `runTests` deleted the nine
cases written after it, and the suite compiled to a shorter run that still passed; it was found by the compile error of the calls that remained. And the first version of the maxSlides case asserted a behaviour the
slope-speed fix had changed (with `constantSpeedOnSlope` on, a grounded walker is no longer pressed into the floor by its walk, so 1 slide walks, a tick late); the sentence at the field was wrong, and now says both.

### The review's named defects

| Id | What it breaks | File | Result |
|---|---|---|---|
| R01 | two ids are ordered the wrong way round | `EntityIds.cpp` | `test_character`, `test_contacts`: over the seam of two floors it stands on the lower id whichever was created first (102 and 102) |
| R02 | an entity with no id comes before one with an id | `EntityIds.cpp` | `test_contacts`: an id before none (slot three has none and the highest index; slot one has an id) |
| R03 | two entities with no id are ordered by the higher index | `EntityIds.cpp` | `test_character`, `test_contacts`: a 60 degree ramp is not climbed (y 7.860778) |
| R04 | a tie of more than eight is never asked for in full | `CharacterController.cpp` | `test_character`: the lowest id created first: of twelve floors at one distance the lowest id is the floor (chose 5) |
| R05 | the second ask is the same eight | `CharacterController.cpp` | `test_character`: the lowest id created first: of twelve floors at one distance the lowest id is the floor (chose 5) |
| R06 | the tie of the cast goes to the HIGHER entity | `CharacterController.cpp` | `test_character`: over the seam of two floors it stands on the lower id whichever was created first (102 and 102) |
| R07 | the floor and wall ties of the Move are the index again | `CharacterController.cpp` | `test_character`: z wall created first: the wall reported is the one with the lower id, the x wall's ((-0.00000, -0.00000, -1.00 |
| R08 | Classify ignores the registry it was given | `ContactSurface.cpp` | `test_contacts`: with the registry they go to the lower id, which is the entity in the HIGHER slot |
| R09 | MaxSlides is a float-to-int cast again | `ComponentCodec.cpp` | `test_serialize`: a MaxSlides past the int range saturates high on every machine (1e10, 3e9 and 2^31) |
| R10 | the feet move by half the change in the collider's own units (wrong under a scale) | `CharacterController.cpp` | `test_character`: scale 1.8 in y: with its feet where they were (0.180000 from 0.020000) |
| R11 | a crouch is a teleport: the next Move carries nothing | `CharacterController.cpp` | `test_character`: crouching and standing between two ticks of a platform moving 2 m/s leaves the rider where it was on it, along |
| R12 | the floor point the carry starts from stays where the character WAS | `CharacterController.cpp` | `test_character`: crouching and standing between two ticks of a platform moving 2 m/s leaves the rider where it was on it, along |
| R13 | a touch is an overlap: a character on its floor cannot stand up | `CharacterController.cpp` | `test_character`: and it stands up past the height it had |
| R14 | the refusal of a short height is the collider's own units, not the world capsule's | `CharacterController.cpp` | `test_character`: the editor's character, whose collider is as tall as it is wide in its own units, can crouch to 0.8 |
| R15 | a parented capsule is resized | `CharacterController.cpp` | `test_character`: a parented capsule is refused, and nothing changes |
| R16 | any overlap under half a metre is a touch: a low roof does not refuse standing up | `CharacterController.cpp` | `test_character`: standing up under a roof 1.7 above the floor, with a body 1.8 tall, is refused |
| R17 | a hat child refuses standing up | `CharacterController.cpp` | `test_character`: a solid child of the character is not in the way of its standing up |
| R18 | a collider that is not a number is not refused | `CharacterController.cpp` | `test_character`: a character whose scale, radius or position is not a number (or is 1e30 m from the origin) is refused |
| R19 | a motion whose length overflows is not refused | `CharacterController.cpp` | `test_character`: 1 m/s over 3e38 seconds: refused (not moved by an arithmetic that overflowed) |
| R20 | a carry whose length overflows is not refused | `CharacterController.cpp` | `test_character`: a carry whose length overflows is refused, and changes nothing |
| R21 | a velocity whose length overflows with a tiny tick is not refused | `CharacterController.cpp` | `test_character`: a velocity whose length overflows with a tiny tick: refused (not moved by an arithmetic that overflowed) |
| R22 | a start position whose length overflows is not refused | `CharacterController.cpp` | `test_character`: a character whose scale, radius or position is not a number (or is 1e30 m from the origin) is refused |
| R23 | the memory of warnings holds 65, not 64 | `CharacterController.cpp` | `test_character`: and the oldest was forgotten, and says it again (the memory does not grow without limit) |
| R24 | the memory of warnings is not keyed by the scene | `CharacterController.cpp` | `test_character`: each said once, however often it is asked (3 lines) |
| R25 | the memory of warnings is not bounded | `CharacterController.cpp` | `test_character`: and the oldest was forgotten, and says it again (the memory does not grow without limit) |
| R26 | a solid child of the character is an obstacle to it | `CharacterController.cpp` | `test_character`: a solid child 0.000000 m above the centre: the character walks 6 m in 2 s (60.000000) |
| R27 | a grandchild of the character is an obstacle to it | `CharacterController.cpp` | `test_character`: a solid child 0.000000 m above the centre: the character walks 6 m in 2 s (-56.400055) |
| R28 | the walk up the parents stops at the first | `CharacterController.cpp` | `test_character`: a solid child 0.000000 m above the centre: the character walks 6 m in 2 s (-56.400055) |
| R29 | the edge of the floor is a wall again (a box stops at every seam) | `CharacterController.cpp` | `test_character`: and so does a box, in every one of 42 settings of skin, step height and the height it came to rest at (40 stal |
| R30 | any contact at the bottom plane is the floor's edge (a ramp's foot, a lip) | `CharacterController.cpp` | `test_character`, `test_scripts`: with constantSpeedOnSlope off, maxSlides 1 walks nowhere under gravity: the floor takes the only slide (x 0.05 |
| R31 | an overlap at the bottom plane is the floor's edge too | `CharacterController.cpp` | EQUIVALENT: a start-overlapping hit whose normal is vertical and whose point is within 2 mm of the lowest plane needs a vertical overlap under 2 mm, which the skin band (2.1 cm) forgives: it cannot be reported as an overlap. |
| R32 | the lowest plane is taken where the cast started, not where it hit | `CharacterController.cpp` | `test_character`: scene 137: the controller ends within 4 mm of the reference (it is 0.339366 away; reference hits 1) |
| R33 | a contact below the lowest plane is not the floor's edge | `CharacterController.cpp` | EQUIVALENT: the contact point lies on the cast shape's own surface at the hit, so it is never meaningfully below the shape's lowest plane: the signed test and the absolute one answer alike. |
| R34 | the carry is cast with the floor it comes from (the rider overshoots on a rising lift) | `CharacterController.cpp` | `test_character`: carried sideways on a 20 degree platform at 3 and at 8 m/s the rider keeps its place on it to 2 mm over 120 ticks |
| R35 | a carry that meets a wall goes through it | `CharacterController.cpp` | `test_character`: a platform that jumps 6 m through a 10 cm wall does not take its rider through it |
| R36 | a carry that meets a wall does not report it | `CharacterController.cpp` | `test_character`: and it reports the wall |
| R37 | a carry under a metre is not applied | `CharacterController.cpp` | `test_character`, `test_scripts`: carried sideways on a 20 degree platform at 3 and at 8 m/s the rider keeps its place on it to 2 mm over 120 ticks |
| R38 | the carry's floor stays ignored for the character's own motion (it falls through the floor) | `CharacterController.cpp` | `test_character`, `test_scripts`: carried sideways on a 20 degree platform at 3 and at 8 m/s the rider keeps its place on it to 2 mm over 120 ticks |
| R39 | floorVelocity is a displacement, not a velocity | `CharacterController.cpp` | `test_character`, `test_scripts`: riding: floorVelocity is the platform's 2 m/s |
| R40 | floorVelocity is zero (on the tick it leaves the floor, and while riding) | `CharacterController.cpp` | `test_character`, `test_scripts`: riding: floorVelocity is the platform's 2 m/s |
| R41 | the downward vertical wish is counted twice on a slope | `CharacterController.cpp` | `test_character`: with it on, 1 walks and loses the first tick, which settles it onto the floor (x 0.000000) |
| R43 | a character locked along up steps | `CharacterController.cpp` | `test_character`: locked on y (along up): the position never leaves its locked value, to the bit (88 ticks did) |
| R44 | a step height of 0 does not switch the step off | `CharacterController.cpp` | EQUIVALENT: with a step height of 0 the step branch refuses after one wasted cast (no room to lift: `lift >= 1 mm` fails); `canStep` without the height is the same answer for the price of that cast. |
| R45 | the default cut of a released jump is 0.6 | `SampleScripts.cpp` | `test_character`, `test_scripts`: demoCharacter is platformerCharacterScript, less its comments and its guard (1590 and 1590 characters) |

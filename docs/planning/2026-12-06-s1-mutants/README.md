# S1 mutants: deliberate defects of the new code, and which gate caught each

Run on 5 and 6 December 2026 by `/home/user/w1-evidence/S1/mut/run.py` (outside git) in a scratch worktree (`git worktree add /tmp/w1-mut-s1`, removed after), one defect at a time, each built (Release, `-O1`, `SUPERSONIC_WERROR=ON`, no editor) and run against `test_physics`, `test_contacts`, `test_determinism`, `test_serialize`, `test_scenemanager`, `test_undo`, `test_scripts`, `test_scriptabi` and `physics_bench` (its four checksums), stopping at the first that fails, then `tools/verify-tick-steps.sh`, then `test_simdriver` if nothing had caught it (for a defect in `SimulationDriver.cpp` `test_simdriver` runs first). A suite that fails is "caught"; `test_scriptabi` has one wall-clock case that fails under load and passes alone (S32 found it), so its failure is re-run once before it counts.

**Batch 1** is the 107 named defects against `9d3af3d` (the nine code commits): 82 were caught, 6 did not compile under `-Werror` (each has a variant, `b`, that does and is caught) and **19 were missed by every gate**. Each miss was read. Fourteen were behaviours the suites did not hold, and `S1 10` and `S1 12` add the cases (the hull proxy, the early skip for the approaching list alone, a kinematic body's own velocity, a spinning body's point, the peak of a pair's records, a held Stay's impulse, the writer's cap of 32, the exception list's order, a destroyed entity asked about, a hand-written unsorted list, the stable-id seed of the hash fold and its bytes, the tick's clearing of the approaching list, the old `contactAt` after the shared function, a lifted pair); **batch 2** re-ran them against `ffd1cb7` and its successors and every one of those is now caught. The rest are equivalent or unobservable, and the rows say why (CT13 was a DEAD condition and was removed from the code).

Patches: `patches/<id>.patch`, made with `git diff` against the commit of the batch that ran the defect (`9d3af3d` for batch 1, `ffd1cb7` and later for batch 2); the two sets differ only in what the tests were. A statement-deletion row of the sweep has a patch only where it was not caught. **All of them apply to the tip (`git apply --check` in a scratch worktree) except CT12 to CT15**: they were made against `9d3af3d`, whose approach-memory walk had a condition (`approachNow.count(key)`) that `S1 10` removed as dead (CT13 is that condition), so their `old` lines are gone.

**Totals over the final row of each id** (113 ids): 102 caught by a test, 6 do not compile under `-Werror` (each has a caught variant), 5 equivalent or unobservable (with the reason), 0 missed by every gate and not equivalent.

**The statement-deletion sweep** (rows `D001` onward): one statement at a time deleted from every function S1 created or changed (`closingSpeed`, `IgnoreCollision`, `IsCollisionIgnored`, the new blocks of `Update`, `ContactTracker::Update`, `HoldTick` and `Clear`, `LayerMask` and `LayerName`, the scene writer and reader, the hash fold, the ABI glue, the driver's approaching list): 133 candidate statements run, 86 caught, 33 does not compile, 14 equivalent or unobservable. **The 33 statements whose deletion does not compile under `-Werror` (a variable left unused, a return left out) are NOT tested by the sweep**: each would need a variant with a `(void)` in the statement's place, and none was written. The rows the first run missed and that were caught after `S1 14` and `S1 15` say so.

Not covered, and why: the Inspector code (`drawLayerBits`, `drawLayerNamesGroup`) is driven by no gate and no suite, so no defect of it can be caught by one; the writer, the reader and the undo case that carry what it edits are rows here. A 32-bit build, MSVC and a second CPU run none of this.

| Id | What it breaks | File | Result |
|---|---|---|---|
| PR1 | the pair rule admits a trigger whatever its partner is (no hasBody term) | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 3 failures) |
| PR2 | the pair rule admits a pair when BOTH are triggers (\|\| became &&) | `src/core/PhysicsSystem.cpp` | caught: test_physics (1015 checks, 10 failures) |
| PR3 | the pair rule needs BOTH to have a body (\|\| became &&) | `src/core/PhysicsSystem.cpp` | caught: test_physics (1015 checks, 9 failures) |
| PR4 | a box, capsule or sphere proxy never has a body | `src/core/PhysicsSystem.cpp` | caught: test_physics (1015 checks, 6 failures) |
| PR5 | a hull proxy never has a body | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 1 failures) (first run: MISSED by every gate; the case that catches it is S1 10 and 12) |
| PR6 | a terrain proxy HAS a body (terrain is never one) | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 1 failures) |
| PR7 | the old two-immovables rule is gone: every overlapping pair is admitted | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 6 failures) |
| ES1 | the early skip forgets that a SimCounts needs the trigger overlaps counted | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 1 failures) |
| ES2 | the early skip forgets that an approaching list asks about triggers | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 1 failures) (first run: MISSED by every gate; the case that catches it is S1 10 and 12) |
| ES3 | the early skip forgets that a contact list asks about triggers | `src/core/PhysicsSystem.cpp` | caught: test_physics (1013 checks, 13 failures) |
| ES4 | the early skip skips every trigger pair whatever was asked | `src/core/PhysicsSystem.cpp` | caught: test_physics (1010 checks, 13 failures) |
| ES5 | the early skip is on for every pair when nothing was asked (solid pairs skipped) | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 149 failures) |
| CF1 | the contact point is the pair's first centre, not the manifold centroid | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 11 failures) |
| CF2 | the closing speed has the wrong sign (it reads the SEPARATING speed) | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 52 failures) |
| CF3 | the closing speed reads only body b's velocity | `src/core/PhysicsSystem.cpp` | does not compile under -Werror |
| CF4 | the closing speed ignores a body's spin (no arm term) | `src/core/PhysicsSystem.cpp` | does not compile under -Werror |
| CF5 | the closing speed is allowed to be negative (no floor at 0) | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 1 failures) |
| CF6 | a kinematic body presents no velocity to the closing speed | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 1 failures) (first run: MISSED by every gate; the case that catches it is S1 10 and 12) |
| CF7 | the impulse is the LAST constraint's, not the sum | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 1 failures) |
| CF8 | the impulse is never added into the list | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 1 failures) |
| CF9 | a constraint is not tied to its contact (index never set) | `src/core/PhysicsSystem.cpp` | does not compile under -Werror |
| CF10 | the contact's index is one past its place | `src/core/PhysicsSystem.cpp` | caught: test_physics (crash/no summary, exit -11) |
| CF11 | the impulse adds the friction too (tangent impulses folded in) | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 1 failures) |
| CF12 | a speculative contact is reported in the overlap list too | `src/core/PhysicsSystem.cpp` | caught: test_physics (1012 checks, 4 failures) |
| AP1 | the approaching list receives overlaps instead of speculative pairs | `src/core/PhysicsSystem.cpp` | caught: test_physics (1012 checks, 17 failures) |
| AP2 | a step of no time leaves the approaching list as it was | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 1 failures) |
| AP3 | the approaching record is pushed AFTER the trigger exit (a trigger's approach is lost) | `src/core/PhysicsSystem.cpp` | caught: test_physics (1018 checks, 1 failures) |
| AP4 | the approaching record carries a positive penetration | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 4 failures) |
| AP5 | the approaching record has no trigger flag | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 1 failures) |
| AP6 | the approaching record has no closing speed | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 14 failures) |
| CT1 | a pair's impulses are not summed over the tick's records (first only) | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 1 failures) |
| CT2 | the closing speed of a pair's records is the LAST, not the largest | `src/core/ContactTracker.cpp` | caught: test_contacts (223 checks, 2 failures) (first run: MISSED by every gate; the case that catches it is S1 10 and 12) |
| CT3 | the point is taken from the last record of the pair | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 1 failures) |
| CT4 | the events come out in reverse of first-seen order | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 1 failures) |
| CT5 | the second half of a pair reads an unflipped normal | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 2 failures) |
| CT6 | the second half of a pair reads no point | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 1 failures) |
| CT7 | a Stay reads the approach memory too | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 1 failures) |
| CT8 | an Enter ignores the approach memory | `src/core/ContactTracker.cpp` | caught: test_contacts (217 checks, 7 failures) |
| CT9 | an Enter ignores the approach of its own tick (memory only) | `src/core/ContactTracker.cpp` | caught: test_contacts (217 checks, 7 failures) |
| CT10 | an Enter ignores the remembered approach (this tick only) | `src/core/ContactTracker.cpp` | caught: test_contacts (217 checks, 6 failures) |
| CT11 | the memory is not spent by the Enter (a pair that touched keeps it) | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 1 failures) |
| CT12 | a remembered pair that touched is kept (the silent walk forgets to look at what touched) | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 1 failures) |
| CT13 | a remembered pair that is on this tick's list is dropped before it is refreshed | `src/core/ContactTracker.cpp` | EQUIVALENT: the condition was dead (the second walk overwrites the entry), removed in S1 10 - the mutant is the code now |
| CT14 | the memory never ages (a quiet pair is remembered for ever) | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 2 failures) |
| CT15 | the memory ages one tick too fast | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 2 failures) |
| CT16 | a record in the list renews the memory at the larger speed only if... (renewal takes this tick's speed alone) | `src/core/ContactTracker.cpp` | caught: test_contacts (217 checks, 5 failures) |
| CT17 | Clear() keeps the approach memory | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 1 failures) |
| CT18 | Clear() keeps last tick's trigger flags | `src/core/ContactTracker.cpp` | equivalent: after Clear() m_previous is empty, so nothing reads the trigger flags before the next Update replaces them |
| CT19 | a held tick leaves the Enter's impulse on the Stay it makes | `src/core/ContactTracker.cpp` | caught: test_contacts (223 checks, 1 failures) (first run: MISSED by every gate; the case that catches it is S1 10 and 12) |
| CT20 | a held tick leaves the Enter's approach speed on the Stay it makes | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 1 failures) |
| CT21 | the Exit flag is never remembered (always false, as before S1) | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 3 failures) |
| CT22 | the Exit flag is the pair's flag from the tick BEFORE the last (never replaced) | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 2 failures) |
| CT23 | a pair's trigger flag is taken from every record, not the first | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 3 failures) |
| CT24 | an Exit carries the pair's last point (not zero) | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 1 failures) |
| CT25 | an Exit carries an approach speed | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 1 failures) |
| CT26 | the approaching list is read with the roles of its two records swapped (key of a,a) | `src/core/ContactTracker.cpp` | caught: test_contacts (217 checks, 7 failures) |
| CT27 | a null entity in the approaching list is not skipped | `src/core/ContactTracker.cpp` | equivalent: a record with a null entity makes a key no real pair has; nothing reads it |
| NE1 | LayerMask returns the LAST layer of a name | `src/core/PhysicsSettings.cpp` | caught: test_physics (1021 checks, 1 failures) |
| NE2 | LayerMask answers the bit number, not the mask | `src/core/PhysicsSettings.cpp` | caught: test_physics (1021 checks, 4 failures) |
| NE3 | LayerMask looks past the 32nd name | `src/core/PhysicsSettings.cpp` | caught: test_physics (1021 checks, 1 failures) |
| NE4 | an empty name matches the first unnamed layer | `src/core/PhysicsSettings.cpp` | caught: test_physics (1021 checks, 1 failures) |
| NE5 | LayerName is off by one | `src/core/PhysicsSettings.cpp` | caught: test_physics (1021 checks, 1 failures) |
| NE6 | LayerName allows bit 32 | `src/core/PhysicsSettings.cpp` | caught: test_physics (1021 checks, 1 failures) |
| NE7 | the writer keeps the empty names after the last one | `src/core/SceneSerializer.cpp` | caught: test_serialize (876 checks, 4 failures) |
| NE8 | the writer does not escape a name | `src/core/SceneSerializer.cpp` | caught: test_serialize (870 checks, 5 failures) |
| NE9 | the writer writes more than 32 names | `src/core/SceneSerializer.cpp` | caught: test_serialize (877 checks, 1 failures) (first run: MISSED by every gate; the case that catches it is S1 10 and 12) |
| NE10 | the writer writes the key even when every name is empty | `src/core/SceneSerializer.cpp` | caught: test_serialize (crash/no summary, exit -6) |
| NE11 | the reader keeps more than 32 names | `src/core/SceneSerializer.cpp` | caught: test_serialize (876 checks, 1 failures) |
| NE12 | the reader drops a non-string element instead of keeping an empty name | `src/core/SceneSerializer.cpp` | caught: test_serialize (876 checks, 1 failures) |
| NE13 | the reader keeps the empty names after the last one | `src/core/SceneSerializer.cpp` | caught: test_serialize (876 checks, 1 failures) |
| NE14 | the reader reads a non-array as one name | `src/core/SceneSerializer.cpp` | caught: test_serialize (876 checks, 1 failures) |
| NE15 | a scene load does not reset the exceptions | `src/core/SceneSerializer.cpp` | caught: test_scenemanager (75 checks, 3 failures) |
| NE16 | IgnoreCollision accepts an entity with itself | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 2 failures) |
| NE17 | IgnoreCollision accepts a destroyed entity | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 3 failures) |
| NE18 | IgnoreCollision(ignore = false) does not lift the exception | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 5 failures) |
| NE19 | IgnoreCollision inserts the same pair again | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 1 failures) |
| NE20 | IgnoreCollision keeps the vector unsorted (appends) | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 1 failures) (first run: MISSED by every gate; the case that catches it is S1 10 and 12) |
| NE21 | the pair key depends on the argument order | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 2 failures) |
| NE22 | IsCollisionIgnored does not check the handles are valid | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 1 failures) (first run: MISSED by every gate; the case that catches it is S1 10 and 12) |
| NE23 | Update never prunes pairs that hold an invalid handle | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 1 failures) |
| NE24 | Update prunes a pair only when BOTH handles are invalid | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 1 failures) |
| NE25 | Update does not join the exceptions to the skipped pairs | `src/core/PhysicsSystem.cpp` | caught: test_physics (1021 checks, 6 failures) |
| NE26 | Update does not sort a vector written by hand | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 1 failures) (first run: MISSED by every gate; the case that catches it is S1 10 and 12) |
| NE27 | the hash folds exceptions that hold a destroyed handle | `src/core/StateHash.cpp` | caught: test_determinism (349 checks, 2 failures) |
| NE28 | the hash seeds a pair by the entity INDEX alone (not the stable id) | `src/core/StateHash.cpp` | caught: test_determinism (364 checks, 3 failures) (first run: MISSED by every gate; the case that catches it is S1 10 and 12) |
| NE29 | the hash does not put a pair's two seeds in canonical order | `src/core/StateHash.cpp` | caught: test_determinism (349 checks, 2 failures) |
| NE30 | the hash counts a duplicate pair twice | `src/core/StateHash.cpp` | caught: test_determinism (349 checks, 1 failures) |
| NE31 | the hash mixes the sum without its marker | `src/core/StateHash.cpp` | caught: test_determinism (364 checks, 2 failures) (first run: MISSED by every gate; the case that catches it is S1 10 and 12) |
| NE32 | the hash folds a pair as the sorted-order sequence (a non-commutative fold) | `src/core/StateHash.cpp` | caught: test_determinism (364 checks, 1 failures) (first run: MISSED by every gate; the case that catches it is S1 10 and 12) |
| NE33 | the hash folds layer names too | `src/core/StateHash.cpp` | caught: test_determinism (349 checks, 1 failures) |
| TK1 | the tick never clears the approaching list | `src/core/SimulationDriver.cpp` | caught: test_simdriver (1832 checks, 1 failures) (first run: MISSED by every gate; the case that catches it is S1 10 and 12) |
| TK2 | the tick keeps only the LAST substep's approaching pairs | `src/core/SimulationDriver.cpp` | caught: test_simdriver (1829 checks, 1 failures) |
| TK3 | the tick keeps every substep but the last one's approaching pairs | `src/core/SimulationDriver.cpp` | caught: test_simdriver (1829 checks, 1 failures) |
| TK4 | the tracker is not handed the approaching pairs | `src/core/SimulationDriver.cpp` | caught: test_simdriver (1829 checks, 4 failures) |
| TK5 | a held tick does not clear the approaching list | `src/core/SimulationDriver.cpp` | equivalent: a held tick feeds the tracker nothing (HoldTick), so the held branch's clear of the approaching list is read by no one; the tick's physics step clears it first |
| TK6 | the physics step is not handed the approaching list | `src/core/SimulationDriver.cpp` | caught: test_simdriver (1829 checks, 4 failures) |
| AB1 | raycastEx ignores the layer mask | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| AB2 | raycastEx inverts the triggers flag | `src/core/ScriptEngine.cpp` | caught: test_scripts (119 checks, 3 failures) |
| AB3 | isGroundedEx ignores the layer mask | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| AB4 | layerMask answers the bit number, not the mask | `src/core/ScriptEngine.cpp` | caught: test_scripts (119 checks, 1 failures) |
| AB5 | layerMask answers for an empty name | `src/core/ScriptEngine.cpp` | differs only in a log line (LayerMask("") is 0 whatever the guard says; the guard keeps an empty name from being warned about) |
| AB6 | ignoreCollision answers 1 for a token that names nothing | `src/core/ScriptEngine.cpp` | caught: test_scripts (119 checks, 1 failures) |
| AB7 | ignoreCollision ignores its flag (always ignores) | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| AB8 | contactAtEx fills no point | `src/core/ScriptEngine.cpp` | caught: test_scripts (119 checks, 1 failures) |
| AB9 | contactAtEx swaps the impulse and the approach speed | `src/core/ScriptEngine.cpp` | caught: test_scripts (119 checks, 1 failures) |
| AB10 | contactAt (the OLD slot) is wired to the detail function with the point filled in a stray write | `src/core/ScriptEngine.cpp` | caught: test_scripts (121 checks, 1 failures) (first run: MISSED by every gate; the case that catches it is S1 10 and 12) |
| AB11 | the old raycast now hits triggers | `src/core/ScriptEngine.cpp` | caught: test_scripts (119 checks, 2 failures) |
| CF3b | the closing speed reads only body b's velocity (a's multiplied away) | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 2 failures) |
| CF4b | the closing speed ignores a body's spin (arm multiplied away) | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 1 failures) |
| CF9b | a constraint is not tied to its contact (index set to none) | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 1 failures) |
| AB1b | raycastEx ignores the layer mask (the argument kept so it compiles) | `src/core/ScriptEngine.cpp` | caught: test_scripts (121 checks, 2 failures) |
| AB3b | isGroundedEx ignores the layer mask (the argument kept so it compiles) | `src/core/ScriptEngine.cpp` | caught: test_scripts (121 checks, 2 failures) |
| AB7b | ignoreCollision ignores its flag (always ignores; the argument kept so it compiles) | `src/core/ScriptEngine.cpp` | caught: test_scripts (121 checks, 2 failures) |

### The statement-deletion sweep

| Id | The statement deleted | File | Result |
|---|---|---|---|
| D001 | [closingSpeed]: return (surface ? body.rigid->velocity : glm::vec3(0.0f)) + glm::cross(spin, point - body. | `src/core/PhysicsSystem.cpp` | does not compile under -Werror |
| D002 | [closingSpeed]: return std::max(0.0f, -glm::dot(velocityAt(b) - velocityAt(a), normal)); | `src/core/PhysicsSystem.cpp` | does not compile under -Werror |
| D003 | [IgnoreCollision / IsCollisionIgnored]: if (a == b \|\| !registry.valid(a) \|\| !registry.valid(b)) return false; | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 4 failures) |
| D004 | [IgnoreCollision / IsCollisionIgnored]: if (ignore && !present) pairs.insert(at, key); | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 12 failures) |
| D005 | [IgnoreCollision / IsCollisionIgnored]: if (!ignore && present) pairs.erase(at); | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 5 failures) |
| D006 | [IgnoreCollision / IsCollisionIgnored]: return true; | `src/core/PhysicsSystem.cpp` | does not compile under -Werror |
| D007 | [IgnoreCollision / IsCollisionIgnored]: if (a == b \|\| !registry.valid(a) \|\| !registry.valid(b)) return false; | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 1 failures) |
| D008 | [IgnoreCollision / IsCollisionIgnored]: if (exceptions == nullptr) return false; | `src/core/PhysicsSystem.cpp` | caught: test_physics (crash/no summary, exit -11) |
| D009 | [IgnoreCollision / IsCollisionIgnored]: return std::find(exceptions->pairs.begin(), exceptions->pairs.end(), key) != exceptions->p | `src/core/PhysicsSystem.cpp` | does not compile under -Werror |
| D010 | [Update: clears]: if (outContacts) outContacts->clear(); | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 4 failures) |
| D011 | [Update: clears]: if (outApproaching) outApproaching->clear(); | `src/core/PhysicsSystem.cpp` | caught: test_physics (1095 checks, 7 failures) |
| D012 | [Update: clears]: if (deltaTime <= 0.0f) return; | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 2 failures) |
| D013 | [Update: early skip]: if ((a.isTrigger \|\| b.isTrigger) && !outContacts && !outApproaching && !sim) continue; | `src/core/PhysicsSystem.cpp` | unobservable: the early skip is a pure optimisation (a trigger pair nobody asked about); its effect is time, which the bench shows and no suite can assert |
| D014 | [Update: the report and the approach]: contact.normal = normal; | `src/core/PhysicsSystem.cpp` | caught: test_physics (1054 checks, 1 failures) (missed in the first run; the case is S1 14 and 15) |
| D015 | [Update: the report and the approach]: contact.penetration = penetration; | `src/core/PhysicsSystem.cpp` | caught: test_physics (1054 checks, 1 failures) (missed in the first run; the case is S1 14 and 15) |
| D016 | [Update: the report and the approach]: contact.isTrigger = isTrigger; | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 10 failures) |
| D017 | [Update: the report and the approach]: contact.point = point; | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 12 failures) |
| D018 | [Update: the report and the approach]: contact.approachSpeed = closingSpeed(a, b, point, normal); | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 4 failures) |
| D019 | [Update: the report and the approach]: reported = outContacts->size(); | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 1 failures) |
| D020 | [Update: the report and the approach]: outContacts->push_back(contact); | `src/core/PhysicsSystem.cpp` | caught: test_physics (crash/no summary, exit -11) |
| D021 | [Update: the report and the approach]: if (isTrigger && !speculative) ++triggerOverlaps; | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 1 failures) |
| D022 | [Update: the report and the approach]: contact.normal = normal; | `src/core/PhysicsSystem.cpp` | caught: test_physics (1054 checks, 1 failures) (missed in the first run; the case is S1 14 and 15) |
| D023 | [Update: the report and the approach]: contact.penetration = penetration; | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 4 failures) |
| D024 | [Update: the report and the approach]: contact.isTrigger = isTrigger; | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 1 failures) |
| D025 | [Update: the report and the approach]: contact.point = point; | `src/core/PhysicsSystem.cpp` | caught: test_physics (1054 checks, 1 failures) (missed in the first run; the case is S1 14 and 15) |
| D026 | [Update: the report and the approach]: contact.approachSpeed = closingSpeed(a, b, point, normal); | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 14 failures) |
| D027 | [Update: the report and the approach]: outApproaching->push_back(contact); | `src/core/PhysicsSystem.cpp` | caught: test_physics (1029 checks, 16 failures) |
| D028 | [Update: contactIndex]: constraint.contactIndex = reported; | `src/core/PhysicsSystem.cpp` | does not compile under -Werror |
| D029 | [Update: exceptions prune and merge]: !registry.valid(static_cast<entt::entity>(static_cast<uint32_t>(key & 0xFFFFFFFFull))); | `src/core/PhysicsSystem.cpp` | does not compile under -Werror |
| D030 | [Update: exceptions prune and merge]: pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end()); | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 1 failures) |
| D031 | [Update: exceptions prune and merge]: jointedApart.insert(jointedApart.end(), pairs.begin(), pairs.end()); | `src/core/PhysicsSystem.cpp` | caught: test_physics (1044 checks, 8 failures) |
| D032 | [Update: impulse accumulation]: if (constraint.contactIndex != kNoContact) (*outContacts)[constraint.contactIndex].impulse | `src/core/PhysicsSystem.cpp` | does not compile under -Werror |
| D033 | [hasBody (box)]: proxy.hasBody = rigid != nullptr; | `src/core/PhysicsSystem.cpp` | caught: test_physics (1038 checks, 10 failures) |
| D034 | [ContactTracker::Update and HoldTick]: m_events.clear(); | `src/core/ContactTracker.cpp` | caught: test_contacts (261 checks, 76 failures) |
| D035 | [ContactTracker::Update and HoldTick]: m_current.clear(); | `src/core/ContactTracker.cpp` | caught: test_contacts (crash/no summary, exit -6) |
| D036 | [ContactTracker::Update and HoldTick]: if (self == entt::null) return; | `src/core/ContactTracker.cpp` | dead: every caller skips a null entity before this line |
| D037 | [ContactTracker::Update and HoldTick]: m_events[self].push_back(Event{other, normal, isTrigger, phase, point, impulse, approachSp | `src/core/ContactTracker.cpp` | does not compile under -Werror |
| D038 | [ContactTracker::Update and HoldTick]: if (seen.a == entt::null \|\| seen.b == entt::null) continue; | `src/core/ContactTracker.cpp` | unobservable: a null entity makes a key that no real pair has |
| D039 | [ContactTracker::Update and HoldTick]: speed = std::max(speed, seen.approachSpeed); | `src/core/ContactTracker.cpp` | does not compile under -Werror |
| D040 | [ContactTracker::Update and HoldTick]: if (const auto now = approachNow.find(key); now != approachNow.end()) speed = std::max(spe | `src/core/ContactTracker.cpp` | caught: test_contacts (218 checks, 7 failures) |
| D041 | [ContactTracker::Update and HoldTick]: if (const auto before = m_pending.find(key); before != m_pending.end()) speed = std::max(s | `src/core/ContactTracker.cpp` | caught: test_contacts (218 checks, 6 failures) |
| D042 | [ContactTracker::Update and HoldTick]: return speed; | `src/core/ContactTracker.cpp` | does not compile under -Werror |
| D043 | [ContactTracker::Update and HoldTick]: merged.reserve(contacts.size()); | `src/core/ContactTracker.cpp` | performance only (a reserve) |
| D044 | [ContactTracker::Update and HoldTick]: if (contact.a == entt::null \|\| contact.b == entt::null) continue; | `src/core/ContactTracker.cpp` | caught: test_contacts (225 checks, 2 failures) (missed in the first run; the case is S1 14 and 15) |
| D045 | [ContactTracker::Update and HoldTick]: first.impulse += contact.impulse; | `src/core/ContactTracker.cpp` | caught: test_contacts (223 checks, 2 failures) |
| D046 | [ContactTracker::Update and HoldTick]: first.approachSpeed = std::max(first.approachSpeed, contact.approachSpeed); | `src/core/ContactTracker.cpp` | caught: test_contacts (223 checks, 1 failures) |
| D047 | [ContactTracker::Update and HoldTick]: continue; | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 2 failures) |
| D048 | [ContactTracker::Update and HoldTick]: if (contact.isTrigger) currentTriggers.insert(key); | `src/core/ContactTracker.cpp` | caught: test_contacts (223 checks, 3 failures) |
| D049 | [ContactTracker::Update and HoldTick]: slot.emplace(key, merged.size()); | `src/core/ContactTracker.cpp` | caught: test_contacts (crash/no summary, exit -6) |
| D050 | [ContactTracker::Update and HoldTick]: record(pair.a, pair.b, pair.normal, pair.isTrigger, pair.phase, pair.point, pair.impulse,  | `src/core/ContactTracker.cpp` | caught: test_contacts (crash/no summary, exit -11) |
| D051 | [ContactTracker::Update and HoldTick]: record(pair.b, pair.a, -pair.normal, pair.isTrigger, pair.phase, pair.point, pair.impulse, | `src/core/ContactTracker.cpp` | caught: test_contacts (204 checks, 8 failures) |
| D052 | [ContactTracker::Update and HoldTick]: record(a, b, glm::vec3(0.0f), wasTrigger, Phase::Exit, glm::vec3(0.0f), 0.0f, 0.0f); | `src/core/ContactTracker.cpp` | caught: test_contacts (178 checks, 16 failures) |
| D053 | [ContactTracker::Update and HoldTick]: record(b, a, glm::vec3(0.0f), wasTrigger, Phase::Exit, glm::vec3(0.0f), 0.0f, 0.0f); | `src/core/ContactTracker.cpp` | caught: test_contacts (221 checks, 7 failures) |
| D054 | [ContactTracker::Update and HoldTick]: if (!m_current.count(key)) exited.push_back(key); | `src/core/ContactTracker.cpp` | does not compile under -Werror |
| D055 | [ContactTracker::Update and HoldTick]: if (m_current.count(key)) continue; | `src/core/ContactTracker.cpp` | caught: test_contacts (222 checks, 2 failures) |
| D056 | [ContactTracker::Update and HoldTick]: reportExit(key); | `src/core/ContactTracker.cpp` | caught: test_contacts (218 checks, 22 failures) |
| D057 | [ContactTracker::Update and HoldTick]: m_previous = m_current; | `src/core/ContactTracker.cpp` | caught: test_contacts (176 checks, 30 failures) |
| D058 | [ContactTracker::Update and HoldTick]: m_previousTriggers = std::move(currentTriggers); | `src/core/ContactTracker.cpp` | caught: test_contacts (223 checks, 3 failures) |
| D059 | [ContactTracker::Update and HoldTick]: if (remembered.silentTicks + 1 > kApproachMemoryTicks) continue; | `src/core/ContactTracker.cpp` | caught: test_contacts (223 checks, 2 failures) |
| D060 | [ContactTracker::Update and HoldTick]: next[key] = Approach{remembered.speed, remembered.silentTicks + 1}; | `src/core/ContactTracker.cpp` | caught: test_contacts (218 checks, 3 failures) |
| D061 | [ContactTracker::Update and HoldTick]: if (seen.a == entt::null \|\| seen.b == entt::null) continue; | `src/core/ContactTracker.cpp` | unobservable: a null entity makes a key that no real pair has |
| D062 | [ContactTracker::Update and HoldTick]: if (m_current.count(key)) continue; | `src/core/ContactTracker.cpp` | caught: test_contacts (223 checks, 1 failures) |
| D063 | [ContactTracker::Update and HoldTick]: next[key] = Approach{effectiveApproach(key), 0}; | `src/core/ContactTracker.cpp` | caught: test_contacts (218 checks, 6 failures) |
| D064 | [ContactTracker::Update and HoldTick]: m_pending = std::move(next); | `src/core/ContactTracker.cpp` | caught: test_contacts (218 checks, 6 failures) |
| D065 | [ContactTracker::Update and HoldTick]: event.phase = Phase::Stay; | `src/core/ContactTracker.cpp` | caught: test_contacts (223 checks, 8 failures) |
| D066 | [ContactTracker::Update and HoldTick]: event.impulse = 0.0f; | `src/core/ContactTracker.cpp` | caught: test_contacts (223 checks, 1 failures) |
| D067 | [ContactTracker::Update and HoldTick]: event.approachSpeed = 0.0f; | `src/core/ContactTracker.cpp` | caught: test_contacts (223 checks, 1 failures) |
| D068 | [ContactTracker::Update and HoldTick]: it = events.empty() ? m_events.erase(it) : std::next(it); | `src/core/ContactTracker.cpp` | caught: test_contacts:TIMEOUT |
| D069 | [ContactTracker::Clear]: m_events.clear(); | `src/core/ContactTracker.cpp` | caught: test_contacts (223 checks, 1 failures) |
| D070 | [ContactTracker::Clear]: m_previous.clear(); | `src/core/ContactTracker.cpp` | caught: test_contacts (223 checks, 1 failures) |
| D071 | [ContactTracker::Clear]: m_current.clear(); | `src/core/ContactTracker.cpp` | repeated by the first line of every Update |
| D072 | [ContactTracker::Clear]: m_previousTriggers.clear(); | `src/core/ContactTracker.cpp` | unobservable: after Clear() nothing reads the trigger flags before the next Update replaces them (CT18) |
| D073 | [ContactTracker::Clear]: m_pending.clear(); | `src/core/ContactTracker.cpp` | caught: test_contacts (223 checks, 1 failures) |
| D074 | [LayerMask / LayerName]: if (name.empty()) return 0; | `src/core/PhysicsSettings.cpp` | caught: test_physics (1044 checks, 1 failures) |
| D075 | [LayerMask / LayerName]: if (layerNames[bit] == name) return 1u << bit; | `src/core/PhysicsSettings.cpp` | caught: test_physics (1044 checks, 4 failures) |
| D076 | [LayerMask / LayerName]: return 0; | `src/core/PhysicsSettings.cpp` | does not compile under -Werror |
| D077 | [writeLayerNames / readLayerNames]: while (used > 0 && names[used - 1].empty()) --used; | `src/core/SceneSerializer.cpp` | caught: test_serialize (877 checks, 4 failures) |
| D078 | [writeLayerNames / readLayerNames]: if (used == 0) return; | `src/core/SceneSerializer.cpp` | caught: test_serialize (crash/no summary, exit -6) |
| D079 | [writeLayerNames / readLayerNames]: if (bit > 0) file << ", "; | `src/core/SceneSerializer.cpp` | caught: test_serialize (871 checks, 5 failures) |
| D080 | [writeLayerNames / readLayerNames]: file << '"' << Json::Escape(names[bit]) << '"'; | `src/core/SceneSerializer.cpp` | caught: test_serialize (871 checks, 6 failures) |
| D081 | [writeLayerNames / readLayerNames]: const Json::Value& value = node["LayerNames"]; | `src/core/SceneSerializer.cpp` | does not compile under -Werror |
| D082 | [writeLayerNames / readLayerNames]: if (!value.IsArray()) return names; | `src/core/SceneSerializer.cpp` | unobservable: Json::Value::AsArray() of a non-array is empty; the guard says it in words |
| D083 | [writeLayerNames / readLayerNames]: if (names.size() >= 32) break; | `src/core/SceneSerializer.cpp` | caught: test_serialize (877 checks, 1 failures) |
| D084 | [writeLayerNames / readLayerNames]: names.push_back(element.IsString() ? element.AsString("") : std::string()); | `src/core/SceneSerializer.cpp` | does not compile under -Werror |
| D085 | [writeLayerNames / readLayerNames]: while (!names.empty() && names.back().empty()) names.pop_back(); | `src/core/SceneSerializer.cpp` | caught: test_serialize (877 checks, 1 failures) |
| D086 | [writeLayerNames / readLayerNames]: return names; | `src/core/SceneSerializer.cpp` | does not compile under -Werror |
| D087 | [the writer's call]: writeLayerNames(file, physics.layerNames); | `src/core/SceneSerializer.cpp` | does not compile under -Werror |
| D088 | [the reader's call]: physics.layerNames = readLayerNames(node); | `src/core/SceneSerializer.cpp` | does not compile under -Werror |
| D089 | [the reset]: registry.ctx().insert_or_assign<CollisionExceptions>(CollisionExceptions{}); | `src/core/SceneSerializer.cpp` | caught: test_scenemanager (75 checks, 3 failures) |
| D090 | [StateHash: exceptions]: ones.reserve(exceptions->pairs.size()); | `src/core/StateHash.cpp` | performance only (a reserve) |
| D091 | [StateHash: exceptions]: if (!registry.valid(low) \|\| !registry.valid(high)) continue; | `src/core/StateHash.cpp` | caught: test_determinism (364 checks, 2 failures) |
| D092 | [StateHash: exceptions]: if (first > second) std::swap(first, second); | `src/core/StateHash.cpp` | caught: test_determinism (364 checks, 3 failures) |
| D093 | [StateHash: exceptions]: one = mix(one, &first, sizeof(first)); | `src/core/StateHash.cpp` | caught: test_determinism (364 checks, 2 failures) |
| D094 | [StateHash: exceptions]: one = mix(one, &second, sizeof(second)); | `src/core/StateHash.cpp` | caught: test_determinism (364 checks, 2 failures) |
| D095 | [StateHash: exceptions]: ones.push_back(one); | `src/core/StateHash.cpp` | caught: test_determinism (364 checks, 5 failures) |
| D096 | [StateHash: exceptions]: ones.erase(std::unique(ones.begin(), ones.end()), ones.end()); | `src/core/StateHash.cpp` | caught: test_determinism (364 checks, 1 failures) |
| D097 | [StateHash: exceptions]: hash = mix(hash, &kExceptionsDomain, sizeof(kExceptionsDomain)); | `src/core/StateHash.cpp` | caught: test_determinism (364 checks, 2 failures) |
| D098 | [StateHash: exceptions]: hash = mix(hash, &pairTotal, sizeof(pairTotal)); | `src/core/StateHash.cpp` | caught: test_determinism (364 checks, 4 failures) |
| D099 | [ScriptEngine: raycastEx..ignoreCollision]: if (!registry \|\| !origin \|\| !direction) return 0; | `src/core/ScriptEngine.cpp` | caught: test_scripts (crash/no summary, exit -11) (missed in the first run; the case is S1 14 and 15) |
| D100 | [ScriptEngine: raycastEx..ignoreCollision]: if (!hit.hit) return 0; | `src/core/ScriptEngine.cpp` | caught: test_scripts (121 checks, 1 failures) |
| D101 | [ScriptEngine: raycastEx..ignoreCollision]: outNormal[0] = hit.normal.x; outNormal[1] = hit.normal.y; outNormal[2] = hit.normal.z; | `src/core/ScriptEngine.cpp` | caught: test_scripts (125 checks, 1 failures) (missed in the first run; the case is S1 14 and 15) |
| D102 | [ScriptEngine: raycastEx..ignoreCollision]: if (outDistance) *outDistance = hit.distance; | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D103 | [ScriptEngine: raycastEx..ignoreCollision]: if (outEntity) *outEntity = ScriptEngine::TokenOf(*registry, hit.entity); | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D104 | [ScriptEngine: raycastEx..ignoreCollision]: return 1; | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D105 | [ScriptEngine: raycastEx..ignoreCollision]: if (!registry \|\| !name \|\| name[0] == '\0') return 0; | `src/core/ScriptEngine.cpp` | caught: test_scripts (crash/no summary, exit -11) |
| D106 | [ScriptEngine: raycastEx..ignoreCollision]: if (mask != 0u) return mask; | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D107 | [ScriptEngine: raycastEx..ignoreCollision]: static std::unordered_set<std::string> warned; | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D108 | [ScriptEngine: raycastEx..ignoreCollision]: << "' in this scene (Physics.LayerNames); the mask is 0, which matches nothing. Said once  | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D109 | [ScriptEngine: raycastEx..ignoreCollision]: return 0; | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D110 | [ScriptEngine: raycastEx..ignoreCollision]: if (!registry) return 0; | `src/core/ScriptEngine.cpp` | unreachable: the block's opaque pointer is the registry |
| D111 | [ScriptEngine: raycastEx..ignoreCollision]: if (first == entt::null \|\| second == entt::null) return 0; | `src/core/ScriptEngine.cpp` | redundant: IgnoreCollision refuses an invalid entity itself (AB6 holds the answer) |
| D112 | [ScriptEngine: raycastEx..ignoreCollision]: return PhysicsSystem::IgnoreCollision(*registry, first, second, ignore != 0) ? 1 : 0; | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D113 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: if (!registry \|\| index < 0) return 0; | `src/core/ScriptEngine.cpp` | redundant: a negative index is caught by the size comparison behind it |
| D114 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: if (!tracker) return 0; | `src/core/ScriptEngine.cpp` | caught: test_scripts (crash/no summary, exit -11) (missed in the first run; the case is S1 14 and 15) |
| D115 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: if (handle == entt::null) return 0; | `src/core/ScriptEngine.cpp` | redundant: the tracker has no events for the null entity |
| D116 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: if (!events \|\| static_cast<size_t>(index) >= events->size()) return 0; | `src/core/ScriptEngine.cpp` | caught: test_scripts (125 checks, 1 failures) (missed in the first run; the case is S1 14 and 15) |
| D117 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: if (outOther) *outOther = ScriptEngine::TokenOf(*registry, event.other); | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D118 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: outNormal[0] = event.normal.x; | `src/core/ScriptEngine.cpp` | caught: test_scripts (121 checks, 1 failures) |
| D119 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: outNormal[1] = event.normal.y; | `src/core/ScriptEngine.cpp` | caught: test_scripts (121 checks, 1 failures) |
| D120 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: outNormal[2] = event.normal.z; | `src/core/ScriptEngine.cpp` | caught: test_scripts (121 checks, 1 failures) |
| D121 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: if (outPhase) *outPhase = static_cast<int>(event.phase); | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D122 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: if (outIsTrigger) *outIsTrigger = event.isTrigger ? 1 : 0; | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D123 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: outPoint[0] = event.point.x; | `src/core/ScriptEngine.cpp` | caught: test_scripts (121 checks, 1 failures) |
| D124 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: outPoint[1] = event.point.y; | `src/core/ScriptEngine.cpp` | caught: test_scripts (121 checks, 1 failures) |
| D125 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: outPoint[2] = event.point.z; | `src/core/ScriptEngine.cpp` | caught: test_scripts (121 checks, 1 failures) |
| D126 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: if (outImpulse) *outImpulse = event.impulse; | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D127 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: if (outApproachSpeed) *outApproachSpeed = event.approachSpeed; | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D128 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: return 1; | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D129 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: return contactAtDetail(opaque, entity, index, outOther, outNormal, outPhase, outIsTrigger, | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D130 | [ScriptEngine: contactAtDetail, contactAt, contactAtEx]: return contactAtDetail(opaque, entity, index, outOther, outNormal, outPhase, outIsTrigger, | `src/core/ScriptEngine.cpp` | does not compile under -Werror |
| D131 | [driver: clear]: m_approaching.clear(); | `src/core/SimulationDriver.cpp` | caught: test_simdriver (1832 checks, 1 failures) |
| D132 | [driver: accumulate]: m_approaching.insert(m_approaching.end(), m_stepApproaching.begin(), m_stepApproaching.end | `src/core/SimulationDriver.cpp` | caught: test_simdriver (1832 checks, 2 failures) |
| D133 | [driver: held clear (step)]: m_stepApproaching.clear(); | `src/core/SimulationDriver.cpp` | dead: a held tick feeds the tracker nothing (TK5) |

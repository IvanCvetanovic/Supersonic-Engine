# S5 mutants

Each `.patch` here is one deliberate defect in `src/`, made against the code of card S5 (the patches are `git diff`s of the one file; they apply to the tip of the
code, `10b41d4`, and to anything after it that did not touch their file), so that the owner can replay what the card's "As built (running)" says caught it, or did not.
A gate that cannot fail proves nothing, and a mutant that no gate catches is a finding. 107 of them were made, one at a time, and a second, different kind of
check follows the table: every statement of the functions the card created was deleted in turn.

Replay one in a scratch worktree, never in the working tree (the runner refuses any folder that is not `/tmp/...mut...`):

```bash
git worktree add --detach /tmp/s5-mut-x <the tip of wave1/c>
cd /tmp/s5-mut-x
git apply /path/to/docs/planning/2026-12-05-s5-mutants/E02-writearray-joint-partner-not-written.patch
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON
cmake --build build --parallel 4 --target test_prefabtree test_activation test_serialize test_scriptabi test_hierarchy test_undo test_determinism test_tilemap test_debugdraw SupersonicEngine GameScripts
for t in test_prefabtree test_activation test_serialize test_scriptabi test_hierarchy test_undo test_determinism; do ./build/tests/$t; done    # from the repository root
bash tools/verify-activation.sh --exe build/SupersonicEngine                                                                                   # the R patches
git worktree remove --force /tmp/s5-mut-x
```

`mutate.py`, `mutants.py` (the specification: file, the text replaced, what replaces it, the targets and the suites each is held against) and `gen_readme.py` (which wrote the
table below from the results) are the runner as it was used; their paths are the cloud box's and will need editing. `results-first-pass.tsv` and `results-rerun.tsv` are
its output: the first pass ran against the tests of `7644853`, the rerun (every one that was not CAUGHT then, and the 27 respelled ones) against the suites as the cases below left them.
**-Werror and the first spelling:** removing a check often leaves the variable it read unused, and the engine's own build turns that into an error, so twenty-seven mutants did not
build as first written; each is the same defect spelled so that it builds (`(void)anyInactive;` and the like, the `_FIXES` blocks at the end of `mutants.py`), and its patch is the one that built.

## The mutants

Ids: E codec, T subtree primitives, A activation, C component codec, H hash, I interpolation, F prefab and scene files, B script ABI, D editor delete, P physics, N nav, G slots (UV and palette),
L lights, camera and listener, S the other systems that skip, U the UI, R the picture check's mutants (held by `tools/verify-activation.sh`).

| Id | The defect | File | Result | Caught by |
|---|---|---|---|---|
| E01 | writearray parent index off by one | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit -11); test_serialize (exit 1, 695 checks, 4 failures); test_scriptabi (exit 1, 566 checks, 2 failures); test_hierarchy (exit 1, 136 checks, 1 failures); test_undo (exit 1, 175 checks, 3 failures) |
| E02 | writearray joint partner not written | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 5 failures); test_serialize (exit 1, 695 checks, 4 failures) |
| E03 | writearray root transform on every element | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 2 failures) |
| E04 | writearray leading members skipped | `core/EntityListCodec.cpp` | CAUGHT | test_serialize (exit 1, 695 checks, 1 failures); test_scriptabi (exit 1, 566 checks, 3 failures); test_hierarchy (exit 1, 136 checks, 5 failures); test_undo (exit 1, 175 checks, 11 failures); test_determinism (exit 1, 247 checks,  |
| E05 | validate joint range unchecked | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 6 failures) |
| E06 | validatetree cycle accepted | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 12 failures) |
| E07 | validatetree root may have a parent | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 4 failures) |
| E08 | validatetree no size cap | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 4 failures) |
| E09 | validatetree second root accepted | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit -6) |
| E10 | validatetree empty accepted | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit -11) |
| E11 | readarray no parent links | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit -11); test_serialize (exit 1, 695 checks, 2 failures); test_scriptabi (exit 1, 566 checks, 1 failures); test_hierarchy (exit 1, 136 checks, 1 failures); test_undo (exit 1, 175 checks, 3 failures) |
| E12 | readarray no joint remap | `core/EntityListCodec.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_prefabtree (exit 1, 222 checks, 5 failures); test_serialize (exit 1, 695 checks, 2 failures) |
| E13 | readarray before each skipped | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 2 failures); test_scriptabi (exit 1, 566 checks, 8 failures); test_hierarchy (exit 1, 136 checks, 5 failures); test_undo (exit 1, 175 checks, 14 failures); test_determinism (exit 1, 247 checks, |
| E14 | clone outside joint partner lost | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 1 failures) |
| E15 | clone root not parented | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit -11) |
| E16 | clone copies get no ids | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 2 failures) |
| E17 | clone rounds floats to six digits | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 2 failures) |
| T01 | collect siblings in reverse pool order | `core/TransformSystem.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 1 failures) |
| T02 | destroy root first | `core/TransformSystem.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 1 failures) |
| T03 | fast path destroys nothing | `core/TransformSystem.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 2 failures); test_scriptabi (exit 1, 566 checks, 3 failures) |
| T04 | collect no cycle guard | `core/TransformSystem.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 2 failures) |
| T05 | collect no depth guard | `core/TransformSystem.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 1 failures) |
| T06 | decompose world does nothing | `core/TransformSystem.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 13 failures) |
| T07 | destroy skips subtree of later roots | `core/TransformSystem.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 7 failures); test_scriptabi (exit 1, 566 checks, 5 failures); test_hierarchy (exit 1, 136 checks, 4 failures) |
| T08 | collect fast path keeps dead roots | `core/TransformSystem.cpp` | CAUGHT (first pass: MISSED) | test_prefabtree (exit 1, 222 checks, 1 failures) |
| A01 | isactive ignores ancestors | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 12 failures); test_undo (exit 1, 175 checks, 1 failures) |
| A02 | setactive on keeps drawing history | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 3 failures); test_scriptabi (exit 1, 566 checks, 1 failures) |
| A03 | setactive on forgets only the root | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 2 failures) |
| A04 | setactive off clears drawing history | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 3 failures); test_scriptabi (exit 1, 566 checks, 1 failures) |
| A05 | setactive off twice emplaces twice | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 2 failures) |
| A06 | inactivecount always zero | `core/Activation.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 1 failures) |
| A07 | setactive reports no change | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 1 failures) |
| C01 | codec writes active for every entity | `core/ComponentCodec.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 5 failures); test_serialize (exit 1, 695 checks, 4 failures); test_hierarchy (exit 1, 136 checks, 1 failures); test_undo (exit 1, 175 checks, 4 failures); test_determinism (exit 1, 247 checks,  |
| C02 | codec explicit true ignored | `core/ComponentCodec.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 2 failures) |
| C03 | codec non boolean active honoured | `core/ComponentCodec.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 1 failures) |
| C04 | codec false never switches off | `core/ComponentCodec.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 4 failures); test_serialize (exit 1, 695 checks, 1 failures); test_undo (exit 1, 175 checks, 3 failures) |
| H01 | hash folds the flag for every entity | `core/StateHash.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 3 failures); test_determinism (exit 1, 247 checks, 67 failures) |
| H02 | hash ignores the flag | `core/StateHash.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 2 failures) |
| I01 | begintick skips inactive | `core/InterpolationSystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 4 failures) |
| I02 | endtick skips inactive | `core/InterpolationSystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 3 failures) |
| I03 | apply skips inactive | `core/InterpolationSystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 3 failures) |
| F01 | prefab root always decomposed | `core/PrefabSerializer.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 4 failures); test_serialize (exit 1, 695 checks, 1 failures) |
| F02 | prefab root never decomposed | `core/PrefabSerializer.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 3 failures) |
| F03 | tree prefab written as version 2 | `core/PrefabSerializer.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 2 failures) |
| F04 | prefab reader stops at version 2 | `core/PrefabSerializer.cpp` | CAUGHT | test_prefabtree (exit 1, 191 checks, 7 failures); test_scriptabi (exit 1, 566 checks, 2 failures) |
| F05 | prefab tree not validated | `core/PrefabSerializer.cpp` | CAUGHT | test_prefabtree (exit -11) |
| F06 | prefab tree created list not filled | `core/PrefabSerializer.cpp` | CAUGHT | test_prefabtree (exit 1, 191 checks, 5 failures) |
| F07 | prefab save never writes a tree | `core/PrefabSerializer.cpp` | CAUGHT | test_prefabtree (exit 1, 188 checks, 9 failures); test_scriptabi (exit 1, 566 checks, 1 failures) |
| F08 | prefab tree root ignores reserved id | `core/PrefabSerializer.cpp` | CAUGHT | test_scriptabi (exit 1, 566 checks, 2 failures) |
| F09 | prefab flat created list not filled | `core/PrefabSerializer.cpp` | CAUGHT | test_prefabtree (exit 1, 216 checks, 2 failures) |
| F10 | prefab tree root gets no default tag | `core/PrefabSerializer.cpp` | CAUGHT (first pass: MISSED) | test_prefabtree (exit 1, 222 checks, 1 failures) |
| B01 | activation ops switch offs first | `core/ScriptEngine.cpp` | CAUGHT | test_scriptabi (exit 1, 566 checks, 4 failures) |
| B02 | setactive ignores the value | `core/ScriptEngine.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_scriptabi (exit 1, 574 checks, 5 failures) |
| B03 | destroy does not take the subtree | `core/ScriptEngine.cpp` | CAUGHT | test_scriptabi (exit 1, 566 checks, 5 failures) |
| B04 | destroyed events only for the named roots | `core/ScriptEngine.cpp` | CAUGHT | test_scriptabi (exit 1, 564 checks, 1 failures) |
| B05 | spawnex cap not applied | `core/ScriptEngine.cpp` | CAUGHT | test_scriptabi (exit 1, 566 checks, 3 failures) |
| B06 | spawnex token of the wrong id | `core/ScriptEngine.cpp` | CAUGHT | test_scriptabi (exit 1, 566 checks, 7 failures) |
| B07 | isactive always one | `core/ScriptEngine.cpp` | CAUGHT | test_scriptabi (exit 1, 566 checks, 1 failures) |
| B08 | spawnex does not reserve the id it returns | `core/ScriptEngine.cpp` | CAUGHT | test_scriptabi (exit 1, 566 checks, 7 failures) |
| B09 | activations applied after the destroys skipped | `core/ScriptEngine.cpp` | CAUGHT | test_scriptabi (exit 1, 566 checks, 16 failures) |
| B10 | setactive token of another scene accepted | `core/ScriptEngine.cpp` | CAUGHT (first pass: MISSED) | test_scriptabi (exit 1, 574 checks, 1 failures) |
| D01 | delete keeps the children | `editor/SceneHierarchyPanel.cpp` | CAUGHT | test_hierarchy (exit 1, 136 checks, 4 failures) |
| D02 | delete keep children leaves dangling parents | `editor/SceneHierarchyPanel.cpp` | CAUGHT | test_hierarchy (exit 1, 136 checks, 2 failures) |
| P01 | physics integrates inactive bodies | `core/PhysicsSystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 1 failures) |
| P02 | physics solver gathers inactive colliders | `core/PhysicsSystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 13 failures) |
| P03 | physics solver gathers inactive hulls | `core/PhysicsSystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 1 failures) |
| P04 | physics solver gathers inactive heightfields | `core/PhysicsSystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 1 failures) |
| P05 | physics queries see inactive colliders | `core/PhysicsSystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 5 failures) |
| P06 | physics queries see inactive hulls | `core/PhysicsSystem.cpp` | CAUGHT | test_scriptabi (exit 1, 566 checks, 1 failures) |
| P07 | physics queries see inactive heightfields | `core/PhysicsSystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 1 failures) |
| P08 | joint with inactive partner still built | `core/PhysicsSystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 5 failures) |
| P09 | joint ignores an inactive partner | `core/PhysicsSystem.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 4 failures) |
| P10 | jointed apart lists an off joint | `core/PhysicsSystem.cpp` | EQUIVALENT | equivalent: the entry can only name a pair with an inactive body in it, and an inactive body is not gathered, so the pair never reaches the broad phase; the line is kept for the list's own consistency |
| P11 | wake by joint through an off joint | `core/PhysicsSystem.cpp` | CAUGHT | test_scriptabi (exit 1, 566 checks, 1 failures) |
| N01 | nav box stamped while inactive | `core/NavSystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 2 failures) |
| N02 | nav sphere stamped while inactive | `core/NavSystem.cpp` | CAUGHT (first pass: MISSED) | test_activation (exit 1, 186 checks, 2 failures) |
| G01 | uv slot spent on inactive | `core/MaterialSystem.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 1 failures) |
| G02 | uv slot spent on hidden | `core/MaterialSystem.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 1 failures) |
| G03 | uv slot of skipped not reset | `core/MaterialSystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 2 failures) |
| G04 | palette spent on inactive skin | `core/AnimationSystem.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 4 failures) |
| G05 | inactive skin keeps its palette base | `core/AnimationSystem.cpp` | CAUGHT (first pass: MISSED) | test_activation (exit 1, 186 checks, 1 failures) |
| L01 | inactive camera is the primary | `core/EcsUtils.hpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 4 failures) |
| L02 | inactive sun is the ambient light | `core/EcsUtils.hpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 3 failures) |
| L03 | inactive camera is the listener | `core/EcsUtils.hpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 2 failures) |
| L04 | inactive light selected | `core/LightSelection.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 2 failures) |
| L05 | inactive 2d light gathered | `core/Light2D.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 2 failures) |
| S01 | inactive script runs | `core/ScriptEngine.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 1 failures); test_scriptabi (exit 1, 574 checks, 6 failures) |
| S02 | inactive flipbook clock runs | `core/SpriteAnimationSystem.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 1 failures) |
| S03 | inactive flipbook material rewritten | `core/SpriteAnimationSystem.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 1 failures) |
| S04 | inactive emitter emits | `core/ParticleSystem.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 186 checks, 1 failures) |
| S05 | audio source keeps sounding when inactive | `core/AudioSystem.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 197 checks, 2 failures) |
| S06 | inactive skeleton clock runs | `core/AnimationSystem.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_activation (exit 1, 197 checks, 1 failures) |
| S07 | inactive tilemap baked | `core/TilemapSystem.hpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_tilemap (exit 1, 216 checks, 1 failures) |
| S08 | debug draw draws inactive colliders | `core/DebugDraw.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | test_debugdraw (exit 1, 346 checks, 1 failures) |
| U01 | ui inactive entities not seeded | `core/UISystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 5 failures) |
| U02 | ui hidden set seeded after the early return | `core/UISystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 3 failures) |
| U03 | ui hidden element takes a row | `core/UISystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 2 failures) |
| U04 | ui hidden descendants not seeded | `core/UISystem.cpp` | CAUGHT | test_activation (exit 1, 175 checks, 1 failures) |
| R01 | draw gather draws inactive | `core/RenderSystem.cpp` | CAUGHT | bash (exit 1) |
| R02 | shadow casters include inactive | `core/RenderSystem.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | bash (exit 1) |
| R03 | scene bounds include inactive | `core/RenderSystem.cpp` | CAUGHT | bash (exit 1) |
| R04 | sync resources resolves inactive | `core/RenderSystem.cpp` | MISSED (first pass: NOBUILD, the first spelling did not build under -Werror) |  |
| R05 | particles of inactive emitters drawn | `core/RenderSystem.cpp` | CAUGHT (first pass: MISSED) | test_activation (exit 1, 186 checks, 1 failures) |
| R06 | inactive probe claims a slot | `renderer/VulkanRenderer.cpp` | CAUGHT | bash (exit 1) |
| R07 | inactive camera is the primary in the picture | `core/EcsUtils.hpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | bash (exit 1) |
| R08 | inactive sun is the sky in the picture | `core/EcsUtils.hpp` | MISSED (first pass: NOBUILD, the first spelling did not build under -Werror) |  |
| R09 | inactive light lights the picture | `core/LightSelection.cpp` | CAUGHT (first pass: NOBUILD, the first spelling did not build under -Werror) | bash (exit 1) |

107 mutants: 104 CAUGHT, 2 MISSED, 1 EQUIVALENT.

**What the pass found that no gate held, and what became of each.** Seven mutants survived the first pass and, of the 27 respelled ones, four more did (R04, R08, S06, S07); after the cases below
three still survive, and they are findings of three different kinds:

- **P10, equivalent.** `jointedApart` lists a pair for a joint that is switched off. The pair can never reach the broad phase: a switched-off body is not gathered, so there is nothing for the list to suppress.
- **R04, cost only.** `SyncResources` resolves (uploads) the mesh of an entity that is switched off. Nothing drawn, hashed or counted changes: the entity's first active frame no longer pays for the upload, which is the whole of what the skip was for. `SyncResources` needs a device and no
  suite reaches it; it is a design statement that is not held, and says so here.
- **R08, held below the picture.** An inactive sun is the ambient light: the picture scenes switch off no directional light, so the picture does not notice. `FindAmbientLight` is held by `test_activation` (mutant L02 is the same defect and is CAUGHT there).

The others were behaviour with no case, and each got one: T08 (a destroyed or null root with no hierarchy), F10 (a tree root's default tag and place), B10 (another scene's token given to `setActive`), N02 (a sphere on the nav grid), G05 (a skin served and then
switched off), S06 (the skeleton, clock and pose of a switched-off model), S07 (the tilemap: its case existed in `test_tilemap`, which the first spec did not name) and R05 (the particle skip, which sat inside the function that records the pass; the gather moved into
`RenderSystem::GatherParticleDraws` so that it could be held).

## The statement-deletion sweep

For every statement of the functions this card created, in turn: the statement is replaced by `;`, the one translation unit is compiled, each named suite is linked against the unmutated `libSupersonicCore.a` with the mutated object first, and it is
run. KILLED is a suite that failed twice running (one suite, `test_scriptabi`, holds a wall-clock case from S4 that fails on a loaded box; a failure of that case alone is not a verdict about a mutant and is noted); SURVIVED is every suite passing; NOFIT is a mutant that did not compile or did not link, which is no mutant
(a declaration that something after it uses: about a third of all statements). A `return` is never deleted. `sweep.py` is the tool; `sweep/*.tsv` are the first sweep's rows and `sweep/*-second-look.tsv` the second look at its survivors, once the cases below
were added.

| Unit | Statements | Not a mutant (NOFIT) | Killed | Survived | Killed on the second look | Left |
|---|---|---|---|---|---|---|
| `EntityListCodec.cpp` (all of it) | 73 | 25 | 33 | 15 | 9 | 6 |
| `Activation.cpp` (all of it) | 21 | 7 | 13 | 1 | 0 | 1 |
| `SceneHierarchyPanel::DeleteEntity` | 3 | 0 | 3 | 0 | | 0 |
| `TransformSystem.cpp`, the subtree primitives and `DecomposeWorld` | 43 | 16 | 22 | 5 | 0 | 5 |
| `PrefabSerializer.cpp`, the tree paths and the world placement | 31 | 11 | 18 | 2 | 1 | 1 |
| `ScriptEngine.cpp`, the three slots, the activation queue and the destroy walk | 59 | 21 | 22 | 16 | 6 | 10 |
| `ComponentCodec.cpp`, the `"Active"` lines | 12 | 1 | 11 | 0 | | 0 |
| `StateHash.cpp`, the fold of the flag | 4 | 2 | 0 | 2 | 2 | 0 |
| **All** | **246** | **83** | **122** | **41** | **18** | **23** |

The cases the sweep asked for: the words of each refusal of `ValidateTree`, a stray element among the entities (`Validate`'s check and `ReadArray`), a tree prefab's success message, the destroy events in id order and once each, a spawn named in a
registry nobody had put in use, no registry behind the pointer, ids that have run out, and the exact hash of the pinned world with one entity switched off (the domain word and the byte were each redundant for "the number moves").

**The 23 that are left, and why none is a defect of this card's:**

- Equivalent, by reading the code: `Activation.cpp` 43 (a parent that is gone: the next step of the walk finds no component and answers the same); `EntityListCodec.cpp` 135 (the `while` below it already skips a state-2 entity) and 229 (`cannot happen: every element is an object`);
  `TransformSystem.cpp` 285 (a pair with a null parent is never looked up), 362 (the loop over no roots does nothing), 378 (the collector refuses a dead root itself) and 281 (a guard behind the fast path that makes it unreachable); `PrefabSerializer.cpp` 58 (a `TransformComponent` has three fields and the decomposition overwrites all three);
  `ScriptEngine.cpp` 501 and 513 (a null id or a null handle reaches the same no-op one step later), 1380 (`SetActive` refuses a null handle) and 1410 (`EntityIds::Of` answers none for a stale one).
- Cost only: the five `reserve` calls (`EntityListCodec.cpp` 25 and 162, `TransformSystem.cpp` 282, `ScriptEngine.cpp` 1133 and 1408) and `chain.clear()` in `ValidateTree` (137), which without it makes the validator quadratic in the worst tree and changes no answer.
- A log line: `EntityListCodec.cpp` 220.
- Not this card's: `ScriptEngine.cpp` 450, 462, 519 and 1143 are lines of `scriptSpawnPrefab`, `scriptLoadScene` and the `isEnabled` skip that the sweep's ranges included by accident, because they sit beside the card's; the sweep says nothing held them, which is an old finding about old code.

**What the sweep does not cover**, so that nobody reads more into it: the editor's own code (the Inspector's checkbox, the hierarchy's dimming, `EditorLayer`'s Delete, Ctrl+D and Save as Prefab, which no suite can drive: the handoff's L5 is a person's walk), the audit's one-line skips (those are the 107 mutants above, each a skip removed),
`tools/verify-activation.sh` (it has its own `--selftest`) and `spawn_bench` (a measurement).

---

# The review fix pass (5 December 2026)

Four independent reviewers read the card and reported 16 findings (13 distinct: one was found three times and one twice); the fix pass (the commits whose subjects begin "S5 fix pass"; the record is
the card's "As built (running)") changed the code of `Activation::SetActive`, the subtree collector, `CloneSubtree`, `SavePrefab`, `InstantiatePrefab`, the UI layout's two gated
tests and the headless host's script check, and added cases and a picture gate. Everything here was made against the code as the pass left it (the tree of the commit "a case for the early-out of Activation's history walk") in a scratch worktree
(`/tmp/w1-mut-s5fix`, removed); `mutants_fixpass.py` is the specification, `mutate.py` the runner as before, and the patches and `results.tsv` of this pass are in
[fixpass/](fixpass/). Replay one the way the first section says (`git apply fixpass/FA01-....patch`), with `tools/verify-activation.sh --exe build/SupersonicEngine` for the FR patches.

**Six of the first pass's mutants no longer apply** (their anchors moved when the code they mutated was rewritten, so `mutate.py` reports "anchor matched 0 times"): T05 (no depth guard
to remove: the collector has none, FT01 puts one back), A03, A04, A05 and A07 (`Activation::SetActive` was rewritten: FA10, FA11, FA07, FA12 and FA13 are the same defects against the new
text) and U03 (the UI's `Hidden()` test is now gated: FU03). Their old patches stay in this directory as the record of the first pass.

## The mutants of the fix pass

39 of 40 CAUGHT by a gate (the one that is not is equivalent, and says why). Targets and suites are in `mutants_fixpass.py`. FA03 to FA06 and FA14 are the leaf shortcut and the
"nothing is interpolated" early-out: FA05, FA14 and FT02 change no result, only the cost, and are caught ONLY by `test_speed`'s allocation counts, which count in a Release build and not
in the sweep's -O0 one (a mutant that only costs is the reason that case exists).

| Id | The defect | File | Result | Caught by |
|---|---|---|---|---|
| FA01 | redundant switch on clears drawing history | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 242 checks, 17 failures) |
| FA02 | members that stay off forget too | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 242 checks, 3 failures) |
| FA03 | nothing interpolated test is an or | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 242 checks, 5 failures); test_scriptabi (exit 1, 588 checks, 1 failures) |
| FA14 | nothing interpolated early out removed | `core/Activation.cpp` | CAUGHT | test_speed (exit 1, 477 checks, 1 failures) |
| FA04 | leaf shortcut always taken | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 242 checks, 5 failures) |
| FA05 | leaf shortcut never taken | `core/Activation.cpp` | CAUGHT | test_speed (exit 1, 477 checks, 1 failures) |
| FA06 | leaf scan compares the child not the parent | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 242 checks, 4 failures) |
| FA07 | setactive off twice emplaces twice | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 242 checks, 2 failures) |
| FA08 | setactive on of an entity that is on reports a change | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 242 checks, 5 failures) |
| FA09 | setactive on never removes the flag | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 237 checks, 24 failures); test_scriptabi (exit 1, 588 checks, 5 failures) |
| FA10 | setactive on forgets only the root | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 242 checks, 5 failures) |
| FA11 | setactive off clears drawing history | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 242 checks, 6 failures); test_scriptabi (exit 1, 588 checks, 1 failures) |
| FA12 | setactive on reports no change | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 242 checks, 5 failures) |
| FA13 | setactive off reports no change | `core/Activation.cpp` | CAUGHT | test_activation (exit 1, 242 checks, 2 failures) |
| FT01 | collector stops at 4096 again | `core/TransformSystem.cpp` | CAUGHT | test_prefabtree (exit 1, 290 checks, 4 failures) |
| FT02 | collect subtrees builds the map for no roots | `core/TransformSystem.cpp` | CAUGHT | test_speed (exit 1, 477 checks, 1 failures) |
| FC01 | clone of a ring parents the copy twice | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit 1, 290 checks, 3 failures) |
| FC02 | clone size limit not applied | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit 1, 290 checks, 2 failures) |
| FC03 | clone size limit off by one | `core/EntityListCodec.cpp` | CAUGHT | test_prefabtree (exit 1, 290 checks, 1 failures) |
| FS01 | save size limit not applied | `core/PrefabSerializer.cpp` | CAUGHT | test_prefabtree (exit 1, 290 checks, 3 failures) |
| FS02 | save size limit off by one | `core/PrefabSerializer.cpp` | CAUGHT | test_prefabtree (exit 1, 290 checks, 2 failures) |
| FS03 | save of a ring root not refused | `core/PrefabSerializer.cpp` | CAUGHT | test_prefabtree (exit 1, 290 checks, 2 failures) |
| FS04 | save ring refusal reaches the flat layout | `core/PrefabSerializer.cpp` | CAUGHT | test_prefabtree (exit 1, 290 checks, 2 failures) |
| FI01 | entities key that is not an array is a flat prefab | `core/PrefabSerializer.cpp` | CAUGHT | test_prefabtree (exit 1, 290 checks, 15 failures) |
| FI02 | a prefab with no entities key is refused | `core/PrefabSerializer.cpp` | CAUGHT | test_prefabtree (exit -11); test_serialize (exit -11); test_scriptabi (exit 1, 588 checks, 9 failures) |
| FU01 | ui measure skips hidden in every scene | `core/UISystem.cpp` | CAUGHT | test_uicanvas (exit 1, 337 checks, 2 failures) |
| FU02 | ui root loop skips hidden in every scene | `core/UISystem.cpp` | CAUGHT | test_uicanvas (exit 1, 337 checks, 2 failures) |
| FU03 | ui hidden element takes a row | `core/UISystem.cpp` | CAUGHT | test_activation (exit 1, 242 checks, 2 failures) |
| FU04 | ui hidden stack is laid out | `core/UISystem.cpp` | EQUIVALENT | equivalent: every descendant of a switched-off stack is in the hidden set, so `place` would give none of them a row (`measure` returns false for each, FU03 is the line that holds that); the root-loop line only spares the empty walk |
| FU05 | ui text field in the hidden set keeps the keyboard | `core/UIInput.cpp` | CAUGHT | test_activation (exit 1, 242 checks, 3 failures) |
| FH01 | headless refuses a script on a switched off entity | `core/SimulationHost.cpp` | CAUGHT | test_simdriver (exit 1, 1794 checks, 3 failures) |
| FH02 | headless skips only an entity with its own flag | `core/SimulationHost.cpp` | CAUGHT | test_simdriver (exit 1, 1794 checks, 2 failures) |
| FY01 | audio update ignores activation | `core/AudioSystem.cpp` | CAUGHT | test_activation (exit 1, 242 checks, 2 failures) |
| FY02 | audio update stops the voice and keeps the handle | `core/AudioSystem.cpp` | CAUGHT | test_activation (exit 1, 242 checks, 3 failures) |
| FQ01 | activations applied in call order | `core/ScriptEngine.cpp` | CAUGHT | test_scriptabi (exit 1, 588 checks, 4 failures) |
| FR01 | inactive sun is the sky in the picture | `core/EcsUtils.hpp` | CAUGHT | bash (exit 1) |
| FR02 | ui inactive entities not seeded in the picture | `core/UISystem.cpp` | CAUGHT | bash (exit 1) |
| FR03 | draw gather draws inactive | `core/RenderSystem.cpp` | CAUGHT | bash (exit 1) |
| FR04 | inactive camera is the primary in the picture | `core/EcsUtils.hpp` | CAUGHT | bash (exit 1) |
| FR05 | scene bounds include inactive | `core/RenderSystem.cpp` | CAUGHT | bash (exit 1) |

## The first pass's mutants that touch code the fix pass changed, run again against the new tip

`mutants.py` with the ids below, results in [fixpass/earlier/](fixpass/earlier/). R01 and R03 did not build as first spelled (the code around them gained a use of `anyInactive`
that the removed line no longer shares; the same defect respelled with `(void)anyInactive;` is FR03 and FR05, CAUGHT). R04 is the first pass's own MISSED: an inactive entity's resources
are resolved (an upload that no picture shows), which is a cost.

| Id | The defect | Result | Caught by |
|---|---|---|---|
| E14 | clone outside joint partner lost | CAUGHT | test_prefabtree (exit 1, 290 checks, 1 failures) |
| E15 | clone root not parented | CAUGHT | test_prefabtree (exit -11) |
| T01 | collect siblings in reverse pool order | CAUGHT | test_prefabtree (exit 1, 290 checks, 1 failures) |
| T02 | destroy root first | CAUGHT | test_prefabtree (exit 1, 290 checks, 1 failures) |
| T03 | fast path destroys nothing | CAUGHT | test_prefabtree (exit 1, 290 checks, 2 failures); test_scriptabi (exit 1, 588 checks, 3 failures) |
| T04 | collect no cycle guard | CAUGHT | test_prefabtree (exit -6) |
| T07 | destroy skips subtree of later roots | CAUGHT | test_prefabtree (exit 1, 290 checks, 9 failures); test_scriptabi (exit 1, 588 checks, 5 failures); test_hierarchy (exit 1, 136 checks, 4 failures) |
| T08 | collect fast path keeps dead roots | CAUGHT | test_prefabtree (exit 1, 290 checks, 1 failures) |
| A01 | isactive ignores ancestors | CAUGHT | test_activation (exit 1, 242 checks, 16 failures); test_undo (exit 1, 175 checks, 1 failures) |
| A02 | setactive on keeps drawing history | CAUGHT | test_activation (exit 1, 242 checks, 6 failures); test_scriptabi (exit 1, 588 checks, 1 failures) |
| A06 | inactivecount always zero | CAUGHT | test_activation (exit 1, 242 checks, 1 failures) |
| U01 | ui inactive entities not seeded | CAUGHT | test_activation (exit 1, 242 checks, 8 failures) |
| U02 | ui hidden set seeded after the early return | CAUGHT | test_activation (exit 1, 242 checks, 6 failures) |
| U04 | ui hidden descendants not seeded | CAUGHT | test_activation (exit 1, 242 checks, 1 failures) |
| R01 | draw gather draws inactive | NOBUILD as first spelled (-Werror: unused variable); respelled as FR03 and FR05, CAUGHT | cc1plus: all warnings being treated as errors / [2/4] Building CXX object CMakeFiles/SupersonicCore.dir/src/core/UISystem.cpp.o / ninja: build stopped: subcommand failed. |
| R02 | shadow casters include inactive | CAUGHT | bash (exit 1) |
| R03 | scene bounds include inactive | NOBUILD as first spelled (-Werror: unused variable); respelled as FR03 and FR05, CAUGHT |       /                ^~~~~~~~~~~ / cc1plus: all warnings being treated as errors / ninja: build stopped: subcommand failed. |
| R04 | sync resources resolves inactive | MISSED, as in the first pass (a cost, not a picture: see the table above) |  |
| R05 | particles of inactive emitters drawn | CAUGHT | test_activation (exit 1, 242 checks, 1 failures) |
| R06 | inactive probe claims a slot | CAUGHT | bash (exit 1) |
| R07 | inactive camera is the primary in the picture | CAUGHT | bash (exit 1) |
| R08 | inactive sun is the sky in the picture | CAUGHT | bash (exit 1) |
| R09 | inactive light lights the picture | CAUGHT | bash (exit 1) |

## The statement-deletion sweep of the fix pass

`sweep.py` (its archive and the unmutated library now come from the environment, `SWEEP_LIB` and `SWEEP_GLFW`, so that it runs against any tree) over the statements the pass created
or changed: `Activation.cpp` 48-110 (all of `forgetDrawingHistory` and `SetActive`), `TransformSystem.cpp` 290-360 (the collector's walk and `CollectSubtrees`), `EntityListCodec.cpp` 203-265
(`CloneSubtree`) and the two statement-shaped new lines of `PrefabSerializer.cpp`. Results in [fixpass/sweep/](fixpass/sweep/). The sweep deletes simple statements; the `if` blocks of the pass
(the refusals, the gates) are mutated by the table above instead.

| File | Statements | KILLED | SURVIVED | Not mutants (a declaration, or it would not build) |
|---|---|---|---|---|
| `Activation.cpp` | 20 | 12 | 3 | 5 |
| `TransformSystem.cpp` | 21 | 12 | 1 | 8 |
| `EntityListCodec.cpp` | 23 | 10 | 3 | 10 |
| `PrefabSerializer.cpp` | 5 | 2 | 0 | 3 |

The seven survivors, each classified:

- `Activation.cpp:59` (the "nothing interpolated" early-out) and `:78` (the `break` of the leaf scan) and `TransformSystem.cpp:344` (`CollectSubtrees` returns for no roots): **cost only**, no result changes. The sweep builds
  at -O0 and cannot count allocations, so it cannot see them; FA14, FT02 and (for the scan, which has no allocation to count) nothing can: the `break` only saves the rest of a pass over the parent links, and no case can
  tell a scan that stopped from one that did not, short of timing. The early-out and the empty-roots return are held in Release by `test_speed` (FA14, FT02 CAUGHT).
- `Activation.cpp:75` `(void)child;`: a cast that exists to silence an unused-variable warning. Equivalent.
- `EntityListCodec.cpp:210-211` and `:226`: log lines (the refusal that goes with the first is held by the case that asserts the clone is empty and creates nothing, and the second is an old line).
- `EntityListCodec.cpp:235` `if (copies.size() != source.size()) return copies;`: an old guard that cannot be reached (every element of the text just written is an object).

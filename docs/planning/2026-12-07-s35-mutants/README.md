# S35 review pass: mutants and the statement-deletion sweep of the pass's own code

The review pass of S35 (7 December 2026; the findings and the commits are in the card's "As built", `docs/planning/2026-11-27-plan/cards/S35.md`) rewrote or added code in
`TileGrid.cpp`, `PhysicsSystem.cpp` and `PhysicsQueries.cpp` (the tile branch and the cast), `CharacterController.cpp`, `MovingPlatformSystem.cpp`, `TiledImport.cpp` and the headers beside them.
The discipline is the card's own ([2026-12-06-s35-mutants](../2026-12-06-s35-mutants/README.md), which this folder continues): one deliberate defect at a time in the NEW code, each run through the
suites, then every statement the pass added deleted in turn; a defect that no suite fails is a finding and is answered with a case (which is run against the defect again), or stays with its reason.

```bash
git worktree add --detach /tmp/w1-mut-review <commit>          # removed after
cmake -S /tmp/w1-mut-review -B /tmp/w1-mut-review/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_WERROR=ON -DSUPERSONIC_BUILD_EDITOR=OFF
WT=/tmp/w1-mut-review OUT=<out dir> python3 tools/run_mutants.py run [IDs...]          # the 62 named defects, patches into <out dir> (`dry` only checks that each applies once)
WT=/tmp/w1-mut-review BASE=67eb5c1 OUT=<out dir> python3 tools/sweep.py run             # the statement-deletion sweep (BASE: the tip the pass began from)
WT=/tmp/w1-mut-review BASE=67eb5c1 OUT=<out dir> python3 tools/rerun.py 1               # the sweep's survivors again, with the tests as they are then
```

GCC 13.3, Release, `SUPERSONIC_WERROR` for the named defects and OFF for the sweep (a statement whose variable is then unused is a warning in the sweep, where under `-Werror` it did not compile and said nothing about the tests: the first run of the sweep had ten of those in `TileGrid.cpp`, which were run again with the flag off), the editor not built, a shared four-core box, `ninja -j2`. A suite that fails KILLED a mutant. The seven suites each run are the ones that can see the pass:
`test_tilecollision`, `test_character`, `test_tilemap`, `test_serialize`, `test_undo`, `test_debugdraw` and `test_shapecast`. A mutant that does not compile is not a mutant (it is written again
so that it does: an unused parameter or variable is an error under `-Werror`, and `(void)x;` is the cure); `patches/` has each mutant's patch at the commit under test.

## The named defects: 62

**The first complete run caught 41, 14 survived and 7 did not compile. Each survivor was read and answered with a case; the run on the final sources and tests caught 60 of 62.**
`mutants.tsv` has the verdict of the first and the final run on every defect and the case that answered each. The two that stay, R05 and R06, are equivalents:

* **R05 (the way out asked for a gap too: the `overlapping` guard of `collideCell` deleted).** A refused GAP means the shape is on the far side of a covered face, which is the neighbour's side of the seam: its centre is inside the neighbour, whose own answer is then penetrating, and when that is refused it asks the same question itself. What the mutant adds is a second, equal answer to the held-back list, which the manifold merges.
* **R06 (the way out asked for a one-way slab or a slope too: `info.shape != Solid` deleted).** A slab or slope cell whose answer was refused lies beside a cell that has its own exposed face at that place (a slab covers nothing; a slope's covered leg is a solid's face), and that cell's kept contact touches, which shuts the held-back list. No geometry makes the mutant's full-cell box the only answer.

What the survivors taught, in the order it happened: a case that read a hash which folds the setting in could not fail (`stableContactOrder`: the one before the pass, X01 below, which the earlier ledger had counted as held); a spin of 4 mrad a second under the solver's sleep threshold is zeroed (a kinematic body that turns that slowly goes to sleep), so a case about the map's spin could not fail until it turned at half a radian a second; a block two cells off gave a gap contact that the corner rule drops, so a case about a gap in the list could not fail until the block hung straight above the ball; and an equal-gaps case needs no reference point, which the solver's calls always give, so it is a case of the module and says so.

**Boundaries the review's mutants found no case for (X and Y rows).** They are defects of the code the card wrote, run again here against the cases the review's finding asked for: `PhysicsSystem.cpp`'s hand-over of `stableContactOrder` (X01), a layer offset's sign (X09), the atlas's rounding up (X11), a chunk's x scaled by the tile (X12), a `.json` tileset (X20), the slab's top quarter for a point (Y07), the seam cosine (X18) and the controller's one-way normal for a turned tile map (Y10): all caught by the new cases.

| Id | What it breaks | First run | Final run |
|---|---|---|---|
| R01 `no-way-out` | a shape sunk at a seam has no contact: it falls through the floor | killed by test_tilecollision | killed by test_tilecollision |
| R02 `seamless-cell-not-extended` | the cell is asked again as it was: its way out is still the shared face | killed by test_tilecollision | killed by test_tilecollision |
| R03 `staged-always-used` | the second answer is added whenever it exists, not only when nothing else touches | killed by test_tilecollision | killed by test_tilecollision |
| R04 `staged-added-at-once` | the second answer goes straight into the manifold, ahead of what else touches | killed by test_tilecollision | killed by test_tilecollision |
| R05 `fallback-for-gaps` | a refused speculative contact (a gap) is asked again too | SURVIVED | SURVIVED |
| R06 `fallback-not-for-solids-only` | the way out is asked for slabs and slopes as well, with no extension for them | SURVIVED | SURVIVED |
| R07 `corner-kept` | the corner of the next cell is a second support again | killed by test_tilecollision | killed by test_tilecollision |
| R08 `corrected-never-flagged` | the rule never says it corrected: the corner is kept | does not compile | killed by test_tilecollision |
| R09 `staged-cap-1` | the held-back answers keep one point | SURVIVED | killed by test_tilecollision |
| R10 `staged-contacts-not-counted-touching` | a gap counts as a touch: the way out is not asked when only gaps were found | SURVIVED | killed by test_tilecollision |
| R11 `full-list-drops-the-newcomer` | a full list drops the point that arrives (the first version kept the first 32) | killed by test_tilecollision | killed by test_tilecollision |
| R12 `compact-keeps-gaps` | the reduction keeps the gaps beside the touches | SURVIVED | killed by test_tilecollision |
| R13 `compact-nearest-gap-last` | on a tie of gaps the later one is kept, not the earlier | SURVIVED | killed by test_tilecollision |
| R14 `compact-order-lost` | the four kept are left in the order they were chosen in, not the order they were added in | SURVIVED | killed by test_tilecollision |
| R15 `compact-keeps-three` | the reduction loses one of the four | killed by test_tilecollision | killed by test_tilecollision |
| R16 `compact-all-gaps-keeps-none` | a list of gaps that fills is forgotten | killed by test_tilecollision | killed by test_tilecollision |
| R17 `surface-velocity-not-subtracted` | a one-way map that rises reads its crate as rising through it | killed by test_tilecollision | killed by test_tilecollision |
| R18 `surface-velocity-unscaled` | the map's velocity in metres where the mover's is in cells | SURVIVED | killed by test_tilecollision |
| R19 `surface-spin-ignored` | a one-way map that turns does not carry the speed of its turn into the rule | SURVIVED | killed by test_tilecollision |
| R20 `rise-speed-in-metres-of-cells` | the rise speed is 0.01 cells a second, not 0.01 metres | killed by test_tilecollision | killed by test_tilecollision |
| R21 `embed-limit-in-metres-of-cells` | the embed limit is 3 cm of cells | killed by test_tilecollision | killed by test_tilecollision |
| R22 `surface-centre-origin` | the spin of a one-way map is taken about the map's origin, not the centre the solver uses | SURVIVED | killed by test_tilecollision |
| R23 `rise-speed-argument-ignored` | AcceptsContact takes the rise speed and ignores it | does not compile | killed by test_tilecollision |
| R24 `accept-part-ignored` | a map is one hit again: a refused cell takes the map with it | killed by test_character, test_tilecollision | killed by test_character, test_tilecollision |
| R25 `refused-cell-not-skipped` | the same cell is found again and again: nothing behind it is reached | killed by test_character, test_tilecollision | killed by test_character, test_tilecollision |
| R26 `refusal-bound-off-by-one` | a seventeenth refused cell is stored past the array | killed by test_tilecollision | killed by test_tilecollision |
| R27 `skip-ignored-in-overlap` | a cell the character is inside and was refused is reported as the overlap again | killed by test_character | killed by test_character |
| R28 `skip-ignored-in-sweep` | a refused cell is swept again | killed by test_character, test_tilecollision | killed by test_character, test_tilecollision |
| R29 `skip-ignored-in-narrowphase` | the narrowphase does not leave a refused cell out | does not compile | killed by test_character |
| R30 `controller-part-hook-unset` | the controller does not give the cast its one-way decision per cell | does not compile | killed by test_character |
| R31 `part-hook-accepts-all` | the controller's part hook refuses nothing | does not compile | killed by test_character |
| R32 `halt-does-nothing` | a platform that is not driven keeps its last velocity | killed by test_tilecollision | killed by test_tilecollision |
| R33 `halt-keeps-spin` | Halt zeroes the velocity and not the spin | SURVIVED | killed by test_tilecollision |
| R34 `nan-waypoint-drives` | a waypoint that is not a number is followed | killed by test_tilecollision | killed by test_tilecollision |
| R35 `halt-moves-non-kinematic` | Halt zeroes a dynamic body's velocity | SURVIVED | killed by test_tilecollision |
| R36 `attach-kinematic-always` | a dynamic body is made kinematic by the menu | killed by test_tilecollision | killed by test_tilecollision |
| R37 `attach-resets-path` | attaching again replaces the author's path | killed by test_tilecollision | killed by test_tilecollision |
| R38 `scale-z-one` | a tile smaller than a unit is drawn at its size and collided as a whole unit | killed by test_tilemap | killed by test_tilemap |
| R39 `scale-z-min` | a tile that is not square collides as its shorter side | SURVIVED | killed by test_tilemap |
| R40 `map-cells-not-accumulated` | the layers of a map are not counted together | killed by test_tilemap | killed by test_tilemap |
| R41 `map-cells-off-by-one` | a map of exactly the cap is refused | killed by test_tilemap | killed by test_tilemap |
| R42 `entity-cap-off-by-one` | Instantiate refuses exactly the most entities it allows | killed by test_tilemap | killed by test_tilemap |
| R43 `instantiate-cap-removed` | Instantiate makes a map past the caps | killed by test_tilemap | killed by test_tilemap |
| R44 `parse-cost-check-removed` | Parse takes a map that would make thousands of chunk-sized tilemaps | killed by test_tilemap | killed by test_tilemap |
| R45 `measure-cells-by-count-not-chunk` | Measure counts a chunk as one cell | does not compile | killed by test_tilemap |
| R46 `owner-search-off-by-one` | the first gid of a tileset belongs to the one before it | killed by test_tilemap | killed by test_tilemap |
| R47 `pieces-not-ordered` | the entities are made in the order the chunks were walked, not by tileset and chunk | SURVIVED | killed by test_tilemap |
| R48 `slot-not-released` | the next chunk adds to the last one's tilemap | killed by test_tilemap | killed by test_tilemap |
| R49 `resolve-allows-climb` | an image may climb out of the map's folder | killed by test_tilemap | killed by test_tilemap |
| R50 `image-from-map-folder` | a tileset file's image is joined to the map's folder | does not compile | killed by test_tilemap |
| R51 `class-case-sensitive` | a class in capitals is no class | killed by test_tilemap | killed by test_tilemap |
| R52 `class-separators-kept` | "one-way" and "Slope 45" are not the classes | killed by test_tilemap | killed by test_tilemap |
| R53 `unknown-class-silent` | a class that is not known is not said | killed by test_tilemap | killed by test_tilemap |
| R54 `past-the-end-silent` | an entry for a tile that is not there is not said | killed by test_tilemap | killed by test_tilemap |
| X01 `tile-branch-stable-order-dropped` | the tile branch does not hand CollideHullHull the setting | killed by test_tilecollision | killed by test_tilecollision |
| X09 `layer-offset-up` | a layer offset in y runs up | killed by test_tilemap | killed by test_tilemap |
| X11 `atlas-rows-floor` | ten tiles in four columns are two rows | killed by test_tilemap | killed by test_tilemap |
| X12 `chunk-x-unscaled` | a chunk's x is its first column, not the tile size times it | killed by test_tilemap | killed by test_tilemap |
| X18 `seam-cos-wide-2` | a normal 26 degrees off a covered face is on it | killed by test_tilecollision | killed by test_tilecollision |
| X20 `json-tileset-source-refused` | a tileset that is a .json file is refused | killed by test_tilemap | killed by test_tilemap |
| Y07 `slab-band-half` | a one-way slab is half a cell for a point | killed by test_tilecollision | killed by test_tilecollision |
| Y10 `controller-tile-normal-world-up` | a turned one-way tile map is solid from the world's up | killed by test_character | killed by test_character |

## The statement-deletion sweep over the pass's own statements

`tools/sweep.py` (`list` prints the candidates, `run` runs them, `rerun.py` runs the survivors again with the tests as they are then) deletes each statement that the pass added or changed
since `67eb5c1`, one at a time (a line, or the lines joined to the `;` at parenthesis depth 0), builds the seven suites above and runs them (`ctest --timeout 60`: a mutant that hangs is a kill),
and puts the file back. Declarations, a `return <value>;` before a closing brace, comments and braces are not candidates. `sweep-results.tsv` has every statement: its first verdict, its final one and,
for the ones that stay, the reason.

**151 statements in six files: 149 mutants (two deletions leave a dangling `else`, `TiledImport.cpp:122` and `:288`, and are no mutants), 126 caught on the first run and 23 not.** Of the 23, six were real and are answered
(`879c9f4`), 15 are equivalent for a reason that is in the table, and two stay:

| file | statements | caught first | survived | answered with a case | equivalent | stay |
|---|---|---|---|---|---|---|
| `TileGrid.cpp` | 63 | 52 | 11 | 0 | 10 | 1 (`:146`) |
| `TiledImport.cpp` | 63 mutants (65) | 51 | 12 | 6 | 5 | 1 (`:204`) |
| `MovingPlatformSystem.cpp` | 7 | 7 | 0 | | | |
| `PhysicsQueries.cpp` | 8 | 8 | 0 | | | |
| `PhysicsSystem.cpp` | 7 | 7 | 0 | | | |
| `CharacterController.cpp` | 1 | 1 | 0 | | | |

* **A real hole, found by the first run and fixed in `990640e`.** At `8f2a52e` the sweep of `TileGrid.cpp` left `if (ShapeAt(neighbour).shape != Solid) continue;` of `seamlessCell` alive: the way out of a sunk shape was extended only through a
  SOLID neighbour. A probe showed it was no equivalent: a ball sunk in a solid cell beside the vertical leg of a slope (the leg covers the solid's face and the solid covers the leg's: both refuse it) had no contact at 0.05 and 0.1 from the
  leg and 0.2 under the top. The statement is gone (the shape that asks is inside THIS cell and the extension only moves the other sides), the case failed first (893 checks, 2 failures), and the whole file was swept again on the new source: this
  table is that second run.
* **Six real survivors in `TiledImport.cpp`, answered in `879c9f4`** and each run again against the defect it was written for (`killed`): the NUL and the empty path (`:76`), a root, the other root and a drive (`:77`), a path that works out to
  nothing (`:94`), `pieces.clear()` of `Measure` (`:567`: the count of a second layer carried the first's), the log line of Instantiate's refusal (`:586-587`) and `warnedNonSquare = true` (`:618`: the case had one entity).
* **`TileGrid.cpp:146`, `if (!finite3(normal)) return 0;`, stays:** a guard against a narrowphase that answers NaN. No input of any suite does, and a case would have to invent one.
* **`TiledImport.cpp:204` stays, and it is the one to look at:** the `continue` after a tile id past the tileset's tile count is the only guard of `shapes[id]`, an out-of-bounds write into a vector of `tileCount` bytes. A Release run does not see it
  and the suites of this tree do not run the hardened `operator[]`; the asan step (`-D_GLIBCXX_ASSERTIONS`) aborts on it. It was not run here (no AddressSanitizer tree is built in this pass): it is the orchestrator's, and it is in the local handoff.
* **The other 15** are guards that repeat each other (`TileGrid.cpp:144` and `:220`, `:523` and `:525` of the importer), defaults written out (`wider.box = true`, `out = Obb{}`, `count = 0`, a fresh string cleared), bounds a caller has
  already made true (`:190`, `:199`) and the two held-back-way-out statements of the family of R05 and R06 (`:173`, `:223`, `:226`), with `piece.chunkIndex` (the walk is row-major and the sort stable) and `slots.clear()` (time only).
  Each reason is in the table and none is "no case was written".

**What the sweep did not cover:** statements the pass did not add (the card's own sweep is [2026-12-06-s35-mutants](../2026-12-06-s35-mutants/README.md)), the headers, and a statement whose deletion only changes a log line that no case reads
(the case that reads it was written for the one found, `:586-587`). The first run of the sweep was made twice over by a command typed wrong (`sweep.py --help` ran a second copy over the same tree, which was stopped, and the results it could have
touched, four statements of `TiledImport.cpp` and the one it was working on, were thrown away and run again; `sweep.py` now refuses a word that is not `list` or `run`).


# S35 mutants and the statement-deletion sweep

Tile collision, one-way and moving platforms and the Tiled importer (card S35) were held to the discipline of S1, S2, S3 and X1: one deliberate defect at a time in the new code, each run through the
suites, and then every statement of every function the card created deleted in turn. This folder has the patches, the harness that made them and the account of what survived. The method is S2's
([2026-12-06-s2-mutants](../2026-12-06-s2-mutants/README.md)): a scratch worktree, one defect at a time, built, run and put back.

```bash
git worktree add --detach /tmp/w1-mut-s35 <the commit that carries this folder>          # removed after
cmake -S /tmp/w1-mut-s35 -B /tmp/w1-mut-s35/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSUPERSONIC_BUILD_EDITOR=OFF -DSUPERSONIC_BUILD_HEADLESS=OFF -DSUPERSONIC_BUILD_SCRIPT_PLUGIN=ON
WT=/tmp/w1-mut-s35 OUT=<out dir> python3 tools/run_mutants.py run                    # the 92 named defects, patches into <out dir>
WT=/tmp/w1-mut-s35 OUT=<out dir> python3 tools/sweep.py run                           # the statement-deletion sweep (the line numbers are this commit's sources)
WT=/tmp/w1-mut-s35 OUT=<out dir> python3 tools/rerun.py 1                             # the survivors again, with the tests as they are then
```

GCC 13.3, Release, the editor and the headless program not built (neither has a suite that can see S35), a shared four-core box, `ninja -j2`. **A suite that fails KILLED a mutant**; a mutant that loops
is killed by the suite's timeout (300 seconds in the named run, 60 in the sweep: the first hangs of the sweep cost five minutes each, and the limit was lowered). The thirteen suites each run are
the ones that can see S35: `test_tilecollision`, `test_character`, `test_tilemap`, `test_serialize`, `test_undo`, `test_debugdraw`, `test_physics`, `test_queries`, `test_shapecast`, `test_determinism`,
`test_contacts`, `test_heightfield` and `test_simdriver` (with `GameScripts` built beside it, so that its plugin cases run: a first baseline without it failed `test_simdriver`'s floor of checks, which is the floor
working). Unlike S2's sweep the tree is NOT built with `-Werror`: a statement that is a declaration, a `return <value>;` before a closing brace, a comment or a brace is not a candidate (deleting one is a compile error or
undefined behaviour, which says nothing of the tests), and the rest compile. The candidates are the statements whose every line this card added (`git diff e51a56b`).

## The result

**The named defects: 92. The first complete run caught 79 and 13 survived (T11, T16, T19, P03, Q01, Q02, Q07, M06, M07, D02, K04, I05, I06); each survivor was read and answered with a case, and the run on the final sources and tests caught 92 of 92.**
T11 survived its first test (the deep point that followed displaced the equal one the case was written to find, so the case could not fail: it was reordered), and T05 was caught by `test_debugdraw` alone: the covering of a slope's leg is the debug view's outline, and in the solver it is a normal at the corner of the cell beside it that a ball rolling over the join shows only as a small bump, so the normals are asserted by hand, with the seam rule off as the control. `mutants.tsv` has the verdict of both runs on every defect and the case that answered each survivor.

**The statement-deletion sweep: 550 candidates in the code the card wrote, of which 547 are mutants (three deletions do not compile and are no statements of the sweep: `TiledImport.cpp:312`, `DebugDraw.cpp:98`, `PhysicsSystem.cpp:1054-1055`), 194 survived the first pass, 62 stay (62 equivalents, below: the 63rd, line 1710, was NOT one, and the review pass answered it), and the rest were caught by cases written because of them.** `sweep-results.tsv` has the verdict on every statement and, for every one that stays, the reason.

| File | Statements | Survived the first pass | Stay |
|---|---:|---:|---:|
| `src/core/TileGrid.cpp` | 141 | 58 | 21 |
| `src/core/MovingPlatformSystem.cpp` | 44 | 18 | 3 |
| `src/core/TiledImport.cpp` | 153 | 64 | 13 |
| `src/core/OneWay.hpp` | 4 | 0 | 0 |
| `src/core/StateHash.cpp` | 4 | 0 | 0 |
| `src/core/ComponentCodec.cpp` | 34 | 4 | 2 |
| `src/core/DebugDraw.cpp` | 26 | 8 | 1 |
| `src/core/CharacterController.cpp` | 9 | 3 | 2 |
| `src/core/SimulationDriver.cpp` | 1 | 0 | 0 |
| `src/core/PhysicsQueries.cpp` | 65 | 23 | 12 |
| `src/core/PhysicsSystem.cpp` | 69 | 16 | 9 |
| **all** | **550** | **194** | **62** |

The first pass ran while the tests of the card were still being written, so most of its survivors were statements nobody had asked a question about yet; the passes after it (`rerun.py`, with the tests as they then were) show what the answers did.

## What the sweep found

Each of these is a case in the suite named, written because a statement could be deleted without a suite noticing:

- **`test_tilecollision`**: the spread of a manifold (four DIFFERENT points of a run along one line, in both orders; the fourth point a triangle makes with the first three; the order the cells were walked in changes the four kept in 3 of 100 scatters, 64 of 100 when the first point is not the lowest; the deeper of one point; the shallowest of a full list; a reused manifold; the mean of a speculative contact with no reference point); the module at its edges (a map and inputs that cannot collide, the margin on both sides and when it is NaN, a point on an edge, a table entry that is Empty with flip bits); the seam rule by hand (a normal into the face, a contact off the face, the projected normal unit, a speculative contact a tenth short of a covered face); the faces a cell can have covered (a one-way slab has no underside to cover, a slope has two legs); **a ray walk against an exhaustive search over 80 seeded maps and 3200 rays** (which found the one rule that is not a defect, the corner tie: 18 rays touched a cell only at a lattice corner and did not hit it); a box and a ball cast and probed at a map scaled by 2 and turned a quarter (size, axes, normal, deepest point); the filters (layer, trigger, ignore, switched off) and the maps the gather has to skip; the solver (a map that is off, bare, of no thickness or without a place; S1's exception; a kinematic map carrying a crate; a gap as a speculative pair and the same step over a box floor; the point of a contact; a one-way component with no side; `stableContactOrder` reaching a hull, which the first version of this case did NOT hold (it compared a hash that folds the setting in, and its wedge never makes the sixteen equally deep points the setting changes: the review pass found the line deletable and wrote a case with a cylinder of 24 sides, 2026-12-07-s35-mutants, X01)); the platform system (the warning once per scene and its bounded memory, a path of one point, a segment past the end, a speed or a tick that is not a positive move, an overflow, a zero-length segment, a NaN waypoint, a parent with and without a world matrix, the first tick's solver seeing the platform moved).
- **`test_tilemap`**: every refusal of the importer says its own reason (54 cases, each asserting a phrase of its reason; the phrases are not all different: `inside the map's folder` is the one of six cases and seven others are shared by two, which the review pass noted), what is read is read (the columns and count worked out from the image, a class nobody knows, visibility, offsets, groups, the entities a tileset or a chunk without cells does not make, a stale reason), base64 as the alphabet says, every source-path guard held by a file that would otherwise load, and the external-tileset cap held by a VALID tileset past it (the first fixture was a file of spaces, refused for being nothing).
- **`test_debugdraw`**: a slope's uncovered legs in all four orientations, the selected map, a switched-off map, a map that does not fit the room (whole or not at all) and the middle of the overlap a contact arrow starts from. **`test_character`**: a one-way platform under a turned parent. **`test_serialize`**: an empty collider object is the defaults, and the warnings that a table or a path was cut. **`test_simdriver`**: a crate resting on a platform in the first tick.

Two findings about the tests themselves, and one about the engine: a test whose second assertion made its first unable to fail (T11); a fixture that was nothing (the cap); and a random test of mine whose draws were arguments of one constructor, so that GCC and Clang built different rays (the engine agreed with an exhaustive search on both: sequenced, they print one line). About the engine: **a ray through the exact corner of four cells visits the cell across the vertical boundary and not the one across the horizontal**, and **the edge between two cells belongs to the cell on its right and below** (ARCHITECTURE.md 7q, limit 10): rules, written, and held by a test as what they are.

## The statements that stay

62 of the 550 (63 before the review pass moved line 1710 out), each read: a statement whose deletion no suite notices because the same work is done elsewhere on the same path (a restated default, a guard a callee repeats, an early-out of the ray walk), or whose deletion is undefined behaviour or a `reserve` (capacity is not a value). None is a missing case.

**`src/core/TileGrid.cpp`**

- line 56: `if (column < 0 // row < 0 // column >= static_cast<int>(map.width) // row >= static_cast<i` - `covers`: the bounds test repeats `ShapeAt`'s, which answers an empty cell for any cell outside the map.
- line 98: `if (covered == 0u) return true;` - `seamRule`'s fast path: with no covered face both loops that follow do nothing.
- line 130: `if (!found.colliding // found.pointCount == 0) return;` - `addCell`: a manifold that did not collide has no points, and the loop over its points is then empty.
- line 132: `if (!finite3(normal)) return;` - `addCell`: a normal that is not finite needs a shape that is not (a NaN, which each `Collide*` entry has refused before it gets here, or a degenerate normal the narrowphase itself never returns).
- line 215: `out = CellShape{};` - `CellShapeOf`: a reset of a struct that every caller makes fresh.
- line 218: `out.box = true;` - `CellShapeOf`: restates `CellShape::box`'s default.
- line 223: `out.box = true;` - `CellShapeOf`: restates `CellShape::box`'s default.
- line 262: `if (info.shape == TileShape::Empty) continue;` - `ContainsPoint`: an empty cell's `case` of the switch leaves `inside` false, and the next line skips it.
- line 266: `if (!(u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f)) continue;` - `ContainsPoint`: `CellRange` names the cell the point is in, so the point is inside its unit square (the edge belongs to the cell on its right and below).
- line 275: `break;` - `ContainsPoint`: the `break` before `case TileShape::Empty: break;`: falling through to it changes nothing.
- line 358: `count = 0;` - `Manifold::Finish`: `count` starts at 0 and every path that has candidates assigns it.
- line 443: `if (used[i]) continue;` - `Manifold::Finish`: a point is at distance 0 from itself, so `used` matters here only when every other candidate is at the same place.
- line 556: `if (!Valid(map, collider) // !finite3(origin) // !finite3(direction) // !(maxDistance >= 0` - `Raycast`'s guard: for an invalid map, a negative distance and a ray from a NaN origin, the lines after it also answer no hit (an empty box, an interval that ends before it begins); its work is for a NaN direction, where the next cast to `int` is undefined behaviour, and UBSan is that observer (the orchestrator's single run).
- line 565: `if (origin[axis] < low[axis] // origin[axis] > high[axis]) return false;` - `Raycast`: a ray parallel to an axis and outside the slab: the slab arithmetic on the next lines divides by the direction and ends with an empty interval (IEEE infinities), so the answer is the same.
- line 566: `continue;` - `Raycast`: the `continue` of the same case: the same.
- line 572: `enter = std::max(enter, tNear);` - `Raycast`: the span of the ray inside the map's box only begins the walk where the ray enters it; a walk that begins at the clamped cell visits cells the ray is not in, and every one is asked the exact question, which says no.
- line 573: `leave = std::min(leave, tFar);` - `Raycast`: the end of that span, which only ends the walk early.
- line 574: `if (!(enter <= leave)) return false;` - `Raycast`: the early-out of an empty span: the walk after it finds nothing.
- line 612: `if (!(untilX <= leave)) break;` - `Raycast`: the walk's bound by the span of the ray; each cell is asked the exact question with the ray's `maxDistance`.
- line 616: `if (!(untilY <= leave)) break;` - `Raycast`: the same, for the horizontal step.
- line 620: `if (column < 0 // row < 0 // column >= static_cast<int>(map.width) // row >= static_cast<i` - `Raycast`: the walk's bound by the map; `ShapeAt` answers empty outside it and the step count ends the loop.

**`src/core/MovingPlatformSystem.cpp`**

- line 81: `if (!(length > 0.0f)) return from;` - `PositionAt`: a zero-length segment returns `from`, and the clamp on the next lines returns `to`, which is the same point.
- line 132: `if (view.begin() == view.end()) return;` - `Update`'s empty-view early-out: the loop over an empty view does nothing.
- line 150: `if (!finite3(local)) continue;` - `Update`: `MoveKinematic` itself refuses a target that is not finite (S2), so the platform does not move either way.

**`src/core/TiledImport.cpp`**

- line 49: `if (text.size() < tail.size()) return false;` - `endsWith`: without the length test the comparison reads before the start of a string shorter than the suffix (undefined behaviour); ASan and `_GLIBCXX_ASSERTIONS` are its observers, not an assertion.
- line 80: `if (!in) return false;` - `readFile`: a stream that did not open reports a size of -1, which the next line refuses.
- line 116: `out = Tileset{};` - `readTileset`: a reset of a tileset that the caller made fresh.
- line 177: `gids.clear();` - `decodeGids`: a clear of a vector the caller made fresh.
- line 181: `gids.reserve(array.size());` - `decodeGids`: a `reserve`: capacity is not a value.
- line 203: `if (bytes.size() > static_cast<size_t>(std::numeric_limits<int>::max())) return refuse();` - `decodeGids`: dead: the decode is bounded to 64 MiB two lines above, which is under `INT_MAX`; it stays beside the `static_cast<int>` it protects, in case that bound moves.
- line 258: `if (!layer.IsObject()) continue;` - `readLayers`: a layer that is not an object reads as no type, which the next test skips.
- line 262: `continue;` - `readLayers`: the `continue` after a group: the next line skips a layer whose type is not a tile layer, which a group is not.
- line 328: `out.reserve(bytes);` - `DecodeBase64`: a `reserve`: capacity is not a value.
- line 344: `out = Map{};` - `Parse`: the reset of `out` at the start: `out` is not touched again before success, and `fail` resets it (the next one): either alone is enough.
- line 347: `out = Map{};` - `Parse`: the reset of `out` in `fail`: the one at the start (the previous) is enough, since `out` is untouched until success.
- line 425: `if (gid == 0u) continue;` - `Instantiate`: gid 0 belongs to no tileset (every first gid is 1 or more), so the owner is -1 and the next line skips it.
- line 433: `if (!uses[t]) continue;` - `Instantiate`: a tileset the layer does not use makes no entity through the `any` test below (held by the chunks case).

**`src/core/ComponentCodec.cpp`**

- line 1536: `grid.shapes.reserve(count);` - `reserve`: capacity is not a value.
- line 1558: `platform.waypoints.reserve(count);` - `reserve`: capacity is not a value.

**`src/core/DebugDraw.cpp`**

- line 95: `break;` - the `break` before `case TileShape::Empty: break;`: falling through to it changes nothing.

**`src/core/CharacterController.cpp`**

- line 156: `if (transform == nullptr) return local;` - `worldDirectionOf`: an entity without a transform has no collider a cast can have hit.
- line 181: `if (map == nullptr // collider == nullptr // map->width == 0) return false;` - `passesOneWay`: a hit that names a cell is a hit on a map, which has both components.

**`src/core/PhysicsQueries.cpp`**

- line 406: `if (!shape.tiles // !shape.tileCollider) return false;` - `rayHitsTileGrid`: a shape of this kind is made with its map and collider.
- line 595: `if (!TileGrid::Valid(*tiles, collider)) continue;` - the gather's `Valid` test: every query that follows asks `TileGrid`, which answers no for a map that is not valid.
- line 625: `shape.placeable = finite(shape.fieldOrigin) && finite(shape.fieldAxes) && std::isfinite(sh` - `placeable` for a map at a place that is not a number: the cell range of a NaN box is empty, so each query answers no.
- line 654: `break;` - the `break` before the next case of the migration switch's tile case: falling out of it is the same.
- line 1005: `if (!target.tiles // !target.tileCollider) return false;` - the overlap's tile case: the same.
- line 1085: `if (!target.tiles // !target.tileCollider) return false;` - the point's tile case: the same.
- line 1581: `if (!target.tiles // !target.tileCollider) return false;` - the cast's tile case: the same.
- line 1598: `low = local.obb.centre - reach;` - the cast's tile case: the lower corner of the shape's box only widens the cells asked about, each of which is asked the exact question.
- line 1608: `if (!(glm::length(localMotion) >= 1.0e-8f)) return false;` - the cast's tile case: a motion that is no motion in the map's own scale; the entry already returns for a motion shorter than 1e-8 in the world, and a scale that turns a longer one into a shorter one is a million.
- line 1619: `if (!swept.hit) return;` - the cast's tile case: a sweep that missed has `t` = 1 and does not beat a hit, and the cell it names is overwritten by the next.
- line 1625: `swept.normal = hitNormal;` - the cast's tile case: stores the seam rule's corrected normal in a hit that survived the graze test; reached only by a corner contact that is the FIRST of the cast and still leans (a round shape meets a face before the corner it leans over, a box has no leaning normal); not constructed.
- line 1637: `break;` - the `break` that ends the tile case, before the end of the switch: falling out of it is the same.

**`src/core/PhysicsSystem.cpp`**

- line 1409: `if (!TileGrid::Valid(*tiles, tileCollider)) continue;` - the tile gather's `Valid` test: every narrowphase entry asks `TileGrid`, which answers no for a map that is not valid.
- line 1423: `body.worldToLocal = glm::inverse(glm::mat3(parentWorld));` - the tile gather's `worldToLocal`: it is read only to move a body by a positional correction, which a body of no inverse mass never gets.
- line 1426: `body.inverseMass = 0.0f;` - restates `Body::inverseMass`'s default (a map is immovable whatever else is on the entity, as terrain is).
- line 1427: `body.inverseInertia = glm::mat3(0.0f);` - restates `Body::inverseInertia`'s default.
- line 1449: `proxy.entity = entity;` - `proxy.entity` is written by every gather and read by none.
- line 1453: `proxy.inverseMass = 0.0f;` - restates `Proxy::inverseMass`'s default.
- line 1694: `if (aSurface && bSurface) continue;` - the guard of two surfaces: the broadphase has already dropped a pair of two immovable proxies.
- line 1698: `if (!grid.tiles // !grid.tileCollider) continue;` - a body of this shape is made with its map and collider.
- line 1710: `tileOptions.stableContactOrder = settings.stableContactOrder;` - **this row was wrong and the review pass moved it out of the stays**: the setting changes the order of equally deep points of a hull manifold of more than sixteen (a cylinder of 24 sides standing on a cap), and the pose of the body follows; `testTheStableContactOrderReachesAHullOnATileMap` now fails when the line is deleted (2026-12-07-s35-mutants, X01).

## Not run, and why

`src/editor/InspectorPanel.cpp` and `src/editor/EditorLayer.cpp` (the three Inspector sections and File > Import Tiled Map...): ImGui code that no suite constructs a context for, and the scratch tree does not build the editor. They are held by `test_undo` (what the sections edit survives undo and Play/Stop) and by the local handoff's eyes session, which is the only thing that can see a widget.

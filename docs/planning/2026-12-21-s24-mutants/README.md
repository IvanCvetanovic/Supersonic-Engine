# S24 mutation pass and statement sweep

Measured 21 December 2026, GCC 13.3, Release with `-DSUPERSONIC_WERROR=ON`. The first pass (28 mutants and a 69-row sweep) was run at commit `4267e1c` plus the tests
it added; **the review pass re-ran every row at the review's closing commit** (the tables below are from that run, `test_nav` at 482 checks, `test_determinism` at 627 and
`test_replay` at 3,390) and added twelve mutants (M29 to M39 and M32b) that an independent reviewer found no suite could see, each shown to SURVIVE the three suites as they
stood and to be caught by the case written for it. The three suites that hold navigation are `test_nav` (the grid, the search, smoothing, the stamp, the route and its
drawing), `test_determinism` (the pinned path hashes and the grid in the oracle) and `test_replay` (the same through a real recording). A mutant is **caught** when at least
one of them fails (a failed check, a crash or a timeout) and **not caught** when all three pass; the second is a finding, answered with a test or with the reason the mutant
cannot be told from the original.

## How to run it

```bash
git worktree add --detach /tmp/w5-mut-s24 <the commit under test>          # a scratch worktree: the driver edits its sources and puts them back
python3 docs/planning/2026-12-21-s24-mutants/tools/run_mutants.py --repo . --build build-check/release --scratch /tmp/w5-mut-s24 --list
python3 docs/planning/2026-12-21-s24-mutants/tools/run_mutants.py --repo . --build build-check/release --scratch /tmp/w5-mut-s24 [--only M01,M05]
python3 docs/planning/2026-12-21-s24-mutants/tools/run_mutants.py --repo . --build build-check/release --scratch /tmp/w5-mut-s24 --sweep
git worktree remove --force /tmp/w5-mut-s24
```

The build tree must be a Release tree whose `test_nav`, `test_determinism` and `test_replay` are built (the driver links their objects against the mutated
object and does not rebuild them). One mutant is one textual replacement that must match exactly once, so a mutant cannot silently apply to the wrong place or to
nothing; the unified diff of each is in `patches/<id>.patch`; only the mutated translation unit is compiled, with the real build's own flags (precompiled header
and `-Werror` included, so a mutant that merely trips a warning is not counted as caught). **Do not rebuild the build tree's test objects while it runs.**

Alongside it, `tools/nav_reference.py` is an independent implementation of the rules in Python (`selfcheck` compares its A\* with a plain Dijkstra on random grids,
`pins` prints the numbers the tests pin, `hashes` prints the three path hashes `test_determinism` holds: `b5d74b8daa6d3242` over the integers, `158cb161a9a4d2b1` over
the waypoints' float bits off an origin and a cell size that are exact in binary and `2c298dbb6ba3e4a8` off ones that are not, and `review` prints the numbers of the
review pass's cases: the pocket scene's counts, the price of a row of a million cells), which is where the expected numbers of the tests came from rather than from the code
under test.

## The 40 mutants

Forty defects chosen for what a navigation bug in a game looks like: the search's tie-breaks (which decide WHICH of several equal paths a unit takes, so
they are in every pinned hash), the corner rule, the cost model, the overflow guard, the line of sight and its price, smoothing, the stamp's options and the seam.
M01 to M28 are the first pass; M29 to M39 and M32b are the review pass's (the stamp's offsets and its window at infinity, the widths of every price, and what a compiler
that fuses a multiply and an add does to a waypoint). Eleven were **not caught at first** and each got a test: M05, M19, M21 (the first pass) and M29, M30, M31, M33, M34,
M35, M36 and M39 (the review pass, whose survival is in `/home/user/w5-evidence/S24/review/mutants-before-fixes.log`, not in git). Three are **equivalent**: no input tells
them from the original. 37 of the 40 are caught.

| Id | What it breaks | Result | Caught by (failing checks) | First failing check |
|---|---|---|---|---|
| M01 | A*: among equal f the cell FARTHER from the goal is expanded first (the open list's second key reversed) | caught | test_nav (10), test_determinism (3) | `knight.cost == 754u && knight.expanded == 64u && knight.genera...` |
| M02 | A*: a bucket is last-in first-out instead of first-in first-out (the tie-break among equal (f, h)) | caught | test_nav (5), test_determinism (3) | `pathB.cost == 88u && pathB.expanded == 11u && pathB.generated ...` |
| M03 | A*: a diagonal is refused only when BOTH orthogonal neighbours are walls (the corner rule weakened) | caught | test_nav (64), test_determinism (3) | `said.empty()` |
| M04 | A*: a step is charged the cost of the cell ENTERED, not the cell left (enter-cost against the field's leave-cost) | caught | test_nav (51), test_determinism (3) | `said.empty()` |
| M05 | A*: the overflow guard refuses the one step that lands exactly on kMaxDistance | first NOT caught, caught after the test added | test_nav (5) | `exact.found && exact.cost == NavGrid::kMaxDistance` |
| M06 | A*: a stale open-list entry is expanded as well as skipped | caught | test_nav (1), test_determinism (1) | `route.expanded == 37 && route.generated == 80` |
| M07 | A*: the heuristic is twice the octile distance (inadmissible: a dearer path can be taken first) | caught | test_nav (46), test_determinism (3) | `said.empty()` |
| M08 | A*: a cell found again at the SAME cost is re-pushed and re-parented (a push on a not strictly better g) | caught | test_nav (4), test_determinism (3) | `there.cost == 102u && there.expanded == 16u && there.generated...` |
| M09 | digital line: a half rounds DOWN along x instead of up (the price of a shallow line) | caught | test_nav (4), test_determinism (3) | `sum == uint64_t{ 154470 }` |
| M10 | line of sight: a line through a lattice corner no longer looks at the two side cells (a corner is clipped) | caught | test_nav (23), test_determinism (4) | `mismatches == 0` |
| M11 | line of sight: the tie goes to the x branch (the equal case is handled first, so this one should be EQUIVALENT) | equivalent (see below) | none |  |
| M12 | smoothing: a shortcut that costs exactly what it replaces is refused | caught | test_nav (20), test_determinism (4) | `row.Smooth(three) == (std::vector<Cell>{ Cell{ 0, 0 }, last })` |
| M13 | smoothing: the NEAREST qualifying cell is taken, not the farthest | caught | test_nav (17), test_determinism (3) | `smoothA == (std::vector<Cell>{ { 0, 0 }, { 8, 5 } })` |
| M14 | smoothing: sight is enough, the price is not asked (a path across a mud pond) | caught | test_nav (7), test_determinism (3) | `kept == (std::vector<Cell>{ { 0, 1 }, { 2, 0 }, { 5, 0 }, { 6,...` |
| M15 | stamp: all ones is read as bits, so a collider on layer 0 is dropped by the default | caught | test_nav (2) | `stamped(NavStampOptions{}) == all` |
| M16 | stamp: the window is closed at the bottom, so a floor whose top is the window's floor blocks | caught | test_nav (10) | `stamped(heightWindow(0.0f, 2.0f)) == rowsPicture({ ".............` |
| M17 | stamp: the window is written as a positive test, so a NaN bound excludes everything | caught | test_nav (2) | `stamped(heightWindow(0.0f, 2.0f)) == rowsPicture({ ".............` |
| M18 | stamp: a hull with no source of its own does not fall back to the entity's mesh | caught | test_nav (1) | `stamped(asked) == rowsPicture({ "............", "............"...` |
| M19 | stamp: a capsule shorter than its two caps is stamped narrower than a sphere | first NOT caught, caught after the test added | test_nav (2) | `wallCount(lyingGrid) == 4u` |
| M20 | stamp: a sphere ignores the layer mask | caught | test_nav (4) | `stamped(layersOf(1u)) == rowsPicture({ "............", ".##......` |
| M21 | oracle seam: every contributor reads the grid published under "Nav", whatever its own name | first NOT caught, caught after the test added | test_determinism (1) | `airMoved != pair && airMoved != groundMoved` |
| M22 | oracle seam: the contributor folds the grid's size and not its costs (a wall is invisible) | caught | test_determinism (10), test_replay (3) | `firstDifference(a, b) == size_t{ kNavWallTick }` |
| M23 | FindRoute: the route is searched from the goal to the start | caught | test_nav (8) | `route.smoothed == (std::vector<Cell>{ { 1, 1 }, { 4, 6 }, { 6,...` |
| M24 | FindRoute: the waypoints are the middles of the unsmoothed cells | caught | test_nav (3) | `route.waypoints == bounds.CellCenters(route.smoothed)` |
| M25 | DrawPath: the ring is round the first cell, not the last | caught | test_nav (2) | `onTheRing` |
| M26 | A*: a buffer made for a grid of another size is not rebuilt | caught | test_nav (crashed, exit -11) | `exit -11` |
| M27 | smoothing: two cells go through the loop (should be EQUIVALENT: the loop keeps both) | equivalent (see below) | none |  |
| M28 | A*: a goal outside the grid is not refused by the first check (should be EQUIVALENT: Blocked() reads outside as a wall) | equivalent (see below) | none |  |
| M29 | stamp: a capsule's local centre offset is ignored | first NOT caught (review pass), caught after the test added | test_nav (3) | `stamped(NavStampOptions{}) == rowsPicture({ "............", "....` |
| M30 | stamp: a hull's mesh is taken to be centred on the entity's origin | first NOT caught (review pass), caught after the test added | test_nav (2) | `wallPicture(grid) == rowsPicture({ "............", ".............` |
| M31 | stamp: a hull's half-size is its upper bound, not half its extent | first NOT caught (review pass), caught after the test added | test_nav (2) | `wallPicture(grid) == rowsPicture({ "............", ".............` |
| M32 | stamp: the window's bottom is compared even when it is minus infinity (a collider at minus infinity is dropped by the default) | caught (the review pass wrote its test first) | test_nav (3) | `stamped(NavStampOptions{}) == all` |
| M32b | stamp: the window's top is compared even when it is plus infinity (a collider at plus infinity is dropped by the default) | caught (the review pass wrote its test first) | test_nav (4) | `stamped(NavStampOptions{}) == all` |
| M33 | A*: a diagonal step is priced in 16 bits (wraps for a cell dearer than 4,681) | first NOT caught (review pass), caught after the test added | test_nav (18) | `wrong == 0` |
| M34 | A*: f is kept in 32 bits (an entry whose g + h passes 2^32 sorts as a small number) | first NOT caught (review pass), caught after the test added | test_nav (1) | `path.expanded == 6557u && path.generated == 6560u` |
| M35 | digital line: the price is summed in 32 bits (a line dearer than 2^32 wraps) | first NOT caught (review pass), caught after the test added | test_nav (1) | `price == uint64_t{ 687183626250ull }` |
| M36 | smoothing: the running price is kept in 32 bits (a path dearer than 2^32 wraps) | first NOT caught (review pass), caught after the test added | test_nav (1) | `row.Smooth(three) == (std::vector<Cell>{ Cell{ 0, 0 }, last })` |
| M37 | A*: every step is priced in 16 bits (wraps for a cell dearer than 6,553) | caught (by the 6,553-cell corridor already; the review pass added more) | test_nav (26) | `last.found && last.cost == 6553u * kPerStep` |
| M38 | A*: the cost of the cell left is read in 8 bits (a cell of 256 is a wall's price of nothing) | caught (by the 6,553-cell corridor already; the review pass added more) | test_nav (26) | `last.found && last.cost == 6553u * kPerStep` |
| M39 | CellCenter (ground plane): the multiply and the add are fused into one rounding, which is what a compiler that contracts does | first NOT caught (review pass), caught after the test added | test_determinism (1) | `pinned.inexact == 0x2c298dbb6ba3e4a8ull` |

### What survived, and what was done about it

- **M05**, the overflow guard written `>=` instead of `>`, refuses the one step that lands exactly on `kMaxDistance` (4,294,967,294). No test had a path that costs
  exactly that. Added `testARouteThatCostsExactlyTheLargestDistanceIsFoundAndOneMoreIsRefused` (a corridor whose cells cost 65,535 and then 45,873, 1, 1: the route
  costs the largest distance exactly and is found, the same corridor one dearer is refused, and `Build` agrees).
- **M19**, a capsule shorter than its two caps, stamped narrower than a sphere. Every capsule in the tests was longer than its radius. Added a stubby capsule lying
  down (`testCapsulesStampOnly...`), which must stamp at least what the sphere of its radius does.
- **M21**, a contributor that reads the grid published under `"Nav"` whatever its own name. The one contributor the tests registered was called `Nav`. Added a second,
  `Air`, with its own grid, and a check that each name reads its own and that swapping the names changes the hash (`test_determinism`, 590 to 626 checks).
- **M29, M30, M31 (the review pass): a capsule's local `center`, a hull's bounds centre and a hull's half-extent were carried through the entity's matrix and nothing noticed
  when they were not.** Every capsule had a centre of zero and every hull was the unit cube about its own origin, so a footprint that ignored the centre (M29, M30) or took a
  hull's upper corner for its half-size (M31) passed all three suites. Added `testACapsulesLocalCentreMovesItsFootprintAndItsHeightAndTheEntitysScaleMovesTheCentre` (an
  offset capsule, one offset and scaled, one raised three metres: found by a height window and missed by another) and
  `testAHullIsTheBoxAroundItsLocalBoundsWhereverTheMeshSitsAboutItsOrigin` (an OBJ cube from the origin to (2, 2, 2) written to the temp directory, plain and stretched).
- **M32, M32b (the review pass): the height window's two comparisons ran with the DEFAULTS (minus and plus infinity)**, so a collider at an infinite height met `-inf <= -inf`
  and was dropped by the default call, which the three-argument call it stands for had always stamped. Not a survivor: they are the finite guard put back, written after the
  fix and shown caught by `testAColliderAtInfiniteHeightIsStampedByTheDefaultAsItAlwaysWasAndAFiniteWindowSortsIt`, which failed against the unfixed code on five checks.
- **M33 to M36 (the review pass): the widths.** Every cost the oracle drew was a few units, so a diagonal priced in 16 bits (M33, wrong from a cell of 4,682), f kept in 32
  bits (M34, wrong when g + h passes 2^32 while g does not pass `kMaxDistance`), the digital line's total in 32 bits (M35) and `Smooth`'s running price in 32 bits (M36) all
  passed. M37 (every step in 16 bits) and M38 (the cost in 8 bits) were already caught by the 6,553-cell corridor. Added a 2 by 2 grid for EVERY cost from 2 to 65,535 (search,
  field and written-out sum equal), sixteen small grids whose mud draws a random number of bits (`RandomGridWide`), the corridor of M05 with a pocket whose cell has
  f = 2^32 + 28 (6,556 cells, 6,557 expanded, 6,560 generated, from `nav_reference.py review`), and a row of 2^20 cells at 65,535 priced at 687,183,626,250 by the line and
  smoothed from three cells.
- **M39 (the review pass): CellCenter's multiply and add fused (`std::fma` written out, standing in for a contracting compiler).** The waypoint float hash was read off
  an origin and a cell size that are exact in binary (-3.5, 0.25, 12.25 and 0.75), where a fused and a rounded result are the same bits, so it could not see the one thing it
  was for. The old pin stays and a third is added off -3.3, 0.7, 12.1 and 0.1 (`2c298dbb6ba3e4a8`; g++ -O3 -march=haswell -ffp-contract=fast gives `7e8a9efa5b907cd1`).
- **M11**, `viaX <= viaY` for `viaX < viaY` in the line of sight: the case `viaX == viaY` (the line passes exactly through a lattice corner) is taken by an earlier
  branch that tests the two side cells, so the branch the mutant changes is never reached with equal values. Equivalent.
- **M27**, `cells.size() < 2` for `cells.size() <= 2` in `Smooth`: a path of two cells goes through the loop instead of returning at once, and the loop keeps both
  cells, so the answer is the same. Equivalent.
- **M28**, the goal's `Contains` left out of `FindPath`'s first check: `Blocked()` reads outside as a wall, so the line after it refuses a goal outside the grid with the
  same empty result and the same counts. Equivalent (the check is for readers, and is kept).

## The statement sweep: one statement deleted at a time

For each pure function whose result a hash or a replay depends on (`NavGrid::FindPath` and `Build`, `LineOfSight`, the digital line's price, `Smooth`,
`NavBounds::CellCenters`, `NavSystem::StampColliders` with its helpers, `FindRoute`, `DrawPath`, `Publish`, `Published`, the contributor), each statement is
deleted in turn (or replaced by the least that still compiles under `-Werror`: `(void)x;` for what would be unused) and the three suites are run. There are
69 rows (the numbering skips S38, a row that was withdrawn before it ran): 62 are caught, 7 are not, and three of the 62 were not caught at first (S58, S68, and S05 in the
review pass) and got a test.

| Id | What it breaks | Result | Caught by (failing checks) | First failing check |
|---|---|---|---|---|
| S01 | FindPath: the bounds check of the two ends | not caught | none |  |
| S02 | FindPath: the wall check of the two ends | caught | test_nav (49) | `said.empty()` |
| S03 | FindPath: the search number is not reset when the scratch is rebuilt | not caught | none |  |
| S04 | FindPath: the parent table is not rebuilt with the others | caught | test_nav (crashed, exit -11), test_determinism (crashed, exit -11) | `exit -11` |
| S05 | FindPath: the stamps are not cleared when the search number wraps | first NOT caught (review pass), caught after the test added | test_nav (3) | `NavGridTestAccess::Search(shared) == 1u` |
| S06 | FindPath: the start is not stamped | caught | test_nav (11), test_determinism (1) | `last.expanded == 7000u && last.generated == 7000u` |
| S07 | FindPath: the start's g is not written | caught | test_nav (3) | `same` |
| S08 | FindPath: the start is not its own parent | not caught | none |  |
| S09 | FindPath: a drained bucket is not erased | caught | test_nav (crashed, exit -6), test_determinism (crashed, exit -11) | `exit -6` |
| S10 | FindPath: expansions are not counted | caught | test_nav (60), test_determinism (1) | `said.empty()` |
| S11 | FindPath: the goal's pop does not say found | caught | test_nav (77), test_determinism (2) | `said.empty()` |
| S12 | FindPath: the goal's pop does not say the cost | caught | test_nav (81), test_determinism (1) | `said.empty()` |
| S13 | FindPath: the cells are left goal first | caught | test_nav (69), test_determinism (4) | `said.empty()` |
| S14 | FindPath: the negative-coordinate guard (Blocked reads outside as a wall) | not caught | none |  |
| S15 | FindPath: a wall is entered | caught | test_nav (crashed, exit -6), test_determinism (crashed, exit -6) | `exit -6` |
| S16 | FindPath: the corner rule | caught | test_nav (66), test_determinism (3) | `said.empty()` |
| S17 | FindPath: the overflow guard | caught | test_nav (crashed, exit -6) | `exit -6` |
| S18 | FindPath: a found cell is not stamped | caught | test_nav (crashed, exit -6), test_determinism (crashed, exit -6) | `exit -6` |
| S19 | FindPath: a found cell's g is not written | caught | test_nav (118), test_determinism (7) | `said.empty()` |
| S20 | FindPath: a found cell's parent is not written | caught | test_nav (crashed, exit -6), test_determinism (crashed, exit -6) | `exit -6` |
| S21 | FindPath: a found cell is not pushed | caught | test_nav (118), test_determinism (7) | `said.empty()` |
| S22 | FindPath: pushes are not counted | caught | test_nav (58), test_determinism (1) | `said.empty()` |
| S23 | digital line: no step is priced | caught | test_nav (21), test_determinism (3) | `wrong == 0` |
| S24 | digital line: x is not advanced | caught | test_nav (19), test_determinism (3) | `price == 70u` |
| S25 | digital line: y is not advanced | caught | test_nav (18), test_determinism (3) | `price == 5u * 14u + 3u * 10u` |
| S26 | line of sight: the price is not zeroed on a refusal | caught | test_nav (3) | `!grid.LineOfSight(Cell{ 2, 0 }, Cell{ 0, 0 }, &price) && price...` |
| S27 | line of sight: the bounds check of the two ends (Blocked reads outside as a wall) | not caught | none |  |
| S28 | line of sight: the wall check of the two ends | caught | test_nav (4) | `mismatches == 0` |
| S29 | line of sight: a corner crossing does not move the walker | caught | test_nav (18), test_determinism (3) | `mismatches == 0` |
| S30 | line of sight: the cell stepped into is not looked at | caught | test_nav (18), test_determinism (4) | `mismatches == 0` |
| S31 | line of sight: the price is not given | caught | test_nav (21), test_determinism (3) | `wrong == 0` |
| S32 | smoothing: the short-list early return | caught | test_nav (crashed, exit -11), test_determinism (crashed, exit -11) | `exit -11` |
| S33 | smoothing: a list of unreadable cells is read | caught | test_nav (1) | `grid.Smooth(outside) == outside` |
| S34 | smoothing: the running price is never added up | caught | test_nav (20), test_determinism (4) | `row.Smooth(three) == (std::vector<Cell>{ Cell{ 0, 0 }, last })` |
| S35 | smoothing: the first cell is not kept | caught | test_nav (25), test_determinism (3) | `row.Smooth(three) == (std::vector<Cell>{ Cell{ 0, 0 }, last })` |
| S36 | smoothing: the cell chosen is not kept | caught | test_nav (25), test_determinism (5) | `row.Smooth(three) == (std::vector<Cell>{ Cell{ 0, 0 }, last })` |
| S37 | smoothing: the anchor does not move (does not terminate) | caught | test_nav (timed out), test_determinism (timed out) | `FAIL timeout \|` |
| S39 | CellCenters: no reserve (performance only) | not caught | none |  |
| S40 | FindRoute: the start's cell check | caught | test_nav (17) | `route.cost == 148u` |
| S41 | FindRoute: the goal's cell check | caught | test_nav (19) | `route.cost == 148u` |
| S42 | FindRoute: the search's counts are not copied | caught | test_nav (3) | `route.expanded == 37 && route.generated == 80` |
| S43 | FindRoute: a failed search is returned as found | caught | test_nav (2) | `routeIsEmpty(onAWall) && routeIsEmpty(fromAWall)` |
| S44 | FindRoute: the cost is not copied | caught | test_nav (5) | `route.cost == 148u` |
| S45 | FindRoute: no smoothing, no waypoints | caught | test_nav (7) | `route.smoothed == (std::vector<Cell>{ { 1, 1 }, { 4, 6 }, { 6,...` |
| S46 | DrawPath: the empty-list early return | caught | test_nav (crashed, exit -11) | `exit -11` |
| S47 | DrawPath: the lines between the cells | caught | test_nav (2) | `shapes.LineCount() == 3 + 12` |
| S48 | DrawPath: the ring on the end | caught | test_nav (2) | `shapes.LineCount() == 3 + 12` |
| S49 | Publish: a withdrawn name is not erased | caught | test_determinism (1) | `NavSystem::Published(nothing, "Nav") == nullptr && StateHash::...` |
| S50 | Publish: a null grid is also stored (as a null entry) | not caught | none |  |
| S51 | Publish: the directory is not made | caught | test_determinism (crashed, exit -11), test_replay (crashed, exit -11) | `exit -11` |
| S52 | Publish: the grid is not stored | caught | test_determinism (12), test_replay (3) | `firstDifference(a, b) == size_t{ kNavWallTick }` |
| S53 | Published: a registry with no directory | caught | test_determinism (crashed, exit -11) | `exit -11` |
| S54 | Published: a name nothing holds | caught | test_determinism (1) | `NavSystem::Published(nothing, "Nav") == nullptr && StateHash::...` |
| S55 | stamp: a box trigger is stamped | caught | test_nav (5) | `NavSystem::StampColliders(registry, bounds, grid) == 0u` |
| S56 | stamp: a box ignores the layer mask | caught | test_nav (4) | `stamped(layersOf(1u)) == rowsPicture({ "............", ".##......` |
| S57 | stamp: an inactive box is stamped | caught | test_nav (3) | `NavSystem::StampColliders(registry, bounds, none, everything) ...` |
| S58 | stamp: a sphere trigger is stamped | first NOT caught, caught after the test added | test_nav (3) | `NavSystem::StampColliders(registry, bounds, none, everything) ...` |
| S59 | stamp: a capsule trigger is stamped | caught | test_nav (3) | `NavSystem::StampColliders(registry, bounds, none, everything) ...` |
| S60 | stamp: a capsule ignores the layer mask | caught | test_nav (1) | `stamped(onLayer) == rowsPicture({ "............", "..............` |
| S61 | stamp: an inactive capsule is stamped | caught | test_nav (2) | `NavSystem::StampColliders(registry, bounds, none, everything) ...` |
| S62 | stamp: a hull trigger is stamped | caught | test_nav (3) | `NavSystem::StampColliders(registry, bounds, none, everything) ...` |
| S63 | stamp: a hull ignores the layer mask | caught | test_nav (1) | `wallCount([&] { NavGrid grid = stampGrid(); NavSystem::StampCo...` |
| S64 | stamp: an inactive hull is stamped | caught | test_nav (3) | `NavSystem::StampColliders(registry, bounds, none, everything) ...` |
| S65 | stamp: a hull that cannot be built is stamped | caught | test_nav (crashed, exit -11) | `exit -11` |
| S66 | stamp: no bottom of the window | caught | test_nav (18) | `stamped(heightWindow(0.0f, 2.0f)) == rowsPicture({ ".............` |
| S67 | stamp: no top of the window | caught | test_nav (9) | `stamped(heightWindow(0.0f, 2.0f)) == rowsPicture({ ".............` |
| S68 | stamp: a collider off the grid is stamped at cell (0, 0) | first NOT caught, caught after the test added | test_nav (2) | `stampedZero == 0u && walls() == 0u` |
| S69 | stamp: the count of cells blocked is not kept | caught | test_nav (7) | `blocked > 0` |
| S70 | stamp: an inactive sphere is stamped | caught | test_nav (3) | `NavSystem::StampColliders(registry, bounds, none, everything) ...` |

### The seven rows nothing notices, and why

- **S01**, `FindPath`'s first bounds check: `Blocked()` reads outside as a wall, so the next check refuses the cell with the same result and counts. Equivalent.
- **S03**, the search number not reset when a buffer is rebuilt: a rebuilt buffer has every stamp at 0 and the counter only goes up, so no stale stamp can equal it.
  Equivalent.
- **S08**, `parent[start]` never written: nothing reads the start's parent (the walk back stops at the start). Equivalent.
- **S14**, the negative-coordinate guard in `FindPath`'s neighbour loop: a negative coordinate wraps to a huge unsigned number and `Blocked()` reads outside the grid as a
  wall, so the line after it refuses the same cells. Equivalent. The same line is in `Build` and in the next-step search; those two copies were not deleted in turn.
- **S27**, `LineOfSight`'s own bounds check: the line after it refuses a cell outside the grid as a wall, with the same answer and the same price of zero. Equivalent.
- **S39**, `CellCenters`' `reserve`: performance only.
- **S50**, `Publish`'s early return after a null grid removed: it then stores a null entry where it erased one, and `Published` and the contributor read a null entry as
  nothing published. Observably equivalent (the registry's context holds one more map entry).

### What was added because of the sweep

- **S05** (the review pass), the stamps not cleared when the 32-bit search number wraps. This README said it was "not observable in a suite" because 2^32 searches is not
  a thing a case runs and `PathBuffers`' members are private. It was observable: `PathBuffers` now names `NavGridTestAccess` as a friend, and
  `testTheSearchNumberWrapsAndClearsTheStampsSoNothingOfTheLastRoundIsRead` floods a grid with the first search (every stamp 1), sets the number to 0xFFFFFFFF and requires
  forty searches after the wrap to equal the same searches on a fresh buffer and the number to read 1 straight after it. Caught: test_nav (3).

- **S58** (a trigger that is a sphere was stamped) and **S70** (a sphere that is switched off was stamped): the tests had triggers and hidden entities of boxes only. Added a
  sphere trigger and a hidden sphere to `testTriggersAndInactiveEntitiesAreSkippedWhateverTheShapeAndTheOptions`. S70's row was written together with the test and has
  only been run against it.
- **S68**, `StampColliders` without its `CellRange` early return: with a cell size of zero (or a negative one) every cell's middle is the origin, so a box that covers the
  origin blocks the corner cell of a grid that has no extent. Added the two checks to `testStampingAnUnsizedGridIsRefusedRatherThanReadOffItsEnd`.

## The stamp's base value

`StampColliders` gained a defaulted fourth parameter, and the claim is that the default changes nothing. That is only a claim until the OLD code has been asked: the
probe `tools/stamp_base_probe.cpp` builds `navfix::BuildStampScene` (in `tests/NavFixtures.hpp`) into a registry, stamps a 12 by 12 grid with the three-argument
function and prints the number of blocked cells and `NavGrid::Hash()`. It was compiled against the sources of the base commit `7073b2c` (`NavSystem.cpp` and
`NavGrid.cpp` as they were, with the fixture header, in a scratch folder outside the checkout) and printed `blocked 20 hash 1641865468111848095`, the pair
`test_nav` holds the default options to. A run of the same probe on the new code prints the same.

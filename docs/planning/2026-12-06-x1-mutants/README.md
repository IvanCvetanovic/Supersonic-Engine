# X1 mutants and the statement-deletion sweep

The shape cast (card X1) was held to the same discipline as S3: one deliberate defect at a time in the new code, each run through the gates, and then every
statement of every function the card created deleted in turn. This folder has the patches, the harness that made them and the account of what survived.
The method is S3's ([2026-12-05-s3-mutants](../2026-12-05-s3-mutants/README.md)): the mutated translation unit is compiled alone and linked in front of the
pristine library with the gates' own objects, so a mutant costs one compile and a link, not a build of the engine.

```bash
python3 tools/spec.py spec.json                 # the 99 mutants, each `old` checked to match its source exactly once (--check only verifies)
MUT_JOBS=2 python3 tools/mut.py spec.json results.json            # needs a Release tree with the benchmarks on: build-bench, as S3's
python3 tools/report.py results.json spec.json > table.md
python3 tools/sweep.py <label> <source> m <test source> 2 <first-last>   # the statement-deletion sweep over a range of lines
```

`X1_SCRATCH` is where the harness works. A gate that exits non-zero KILLED a mutant; a crash counts as a kill. The gates are `test_shapecast` for everything
in the sweep, `test_scriptabi` for the glue, `test_heightfield` as well for the iteration helpers, and `test_shapecast` for the two functions that fill `axisOverlap`.
The patch of every mutant is in this folder under its name (`<name>.patch`, a unified diff against the sources of the commit that carries this folder), and `sweep-results.tsv` has the
verdict on every statement of the sweep.

## The result

99 mutants, 95 killed and 4 survived. 6 of them (R01 to R06) are not defects but the STUBS of the first red run put back one translation unit at a time under the final
tests: they are how the cases written after the implementation are shown to FAIL on an assertion (the first red run, of the whole suite against a stub, is in
`/home/user/w1-evidence/X1/red-run-stub.txt`: 8088 checks, 1150 failures).

How the table was made: the first complete run on the clean harness (all 99, on the suite before the sweep's additions), then the survivors and the mutants the sweep's additions could change
(X32, X33, X33b, X34, X43, X44, X45, Q14, Q18, Q24 and H04) run again on the suite as it ended. Where a row names a case that was not in the suite for the first run (Q14's
`testTheTerrainToleranceFollowsTheGridsScale`, X33's `testTheGapOfACapsuleIsTheDistanceAtThePoseItReports`), it is from the rerun. A row names the first four cases of the suite that failed,
not all of them. The suite is only ever added to, so a mutant killed by the first run is killed by the last.

| Mutant | What it breaks | Caught by |
|---|---|---|
| A01-axis-overlap-unset-box | CollideObbObb leaves axisOverlap at 0 | `test_shapecast`: testSphereCastClosedForms, testAPlaneLockedPlatformerCharacterCast, testNothingTunnelsThroughAThinWall, testACastAtFiveHundredMetresStillConverges (2646 failing checks) |
| A02-axis-overlap-unset-hull | CollideHullHull leaves axisOverlap at 0 | `test_shapecast`: testSphereCastClosedForms, testAPlaneLockedPlatformerCharacterCast, testNothingTunnelsThroughAThinWall, testAxisOverlapIsAValidSeparationWherePointDepthIsNot (2770 failing checks) |
| A03-axis-overlap-is-the-score | CollideObbObb reports the handicapped score the contest used and not the overlap measured | `test_shapecast`: testAxisOverlapIsAValidSeparationWherePointDepthIsNot (1 failing checks) |
| A04-axis-overlap-is-point-depth | CollideHullHull leaves axisOverlap for the clipped depth to stand in for (it is set after the clip, from the first point) | `test_shapecast`: testSphereCastClosedForms, testAPlaneLockedPlatformerCharacterCast, testNothingTunnelsThroughAThinWall, testAxisOverlapIsAValidSeparationWherePointDepthIsNot (2770 failing checks) |
| H01-cell-range-ceil | the first cell of the range is rounded up: a box inside a cell loses it | `test_heightfield`: testIterationHandsOverTheSolversTrianglesAndVertices (2 failing checks); `test_shapecast`: testSweepAgainstTerrainThroughTheRegistry, testSweepAgainstTerrain, testATerrainUnderATransformIsSweptInItsOwnSpace, testTheTerrainToleranceFollowsTheGridsScale (108 failing checks) |
| H02-cell-range-high-short | the last row of cells is left out | `test_heightfield`: testIterationHandsOverTheSolversTrianglesAndVertices (2 failing checks); `test_shapecast`: testSweepAgainstTerrainThroughTheRegistry, testSweepAgainstTerrain, testATerrainUnderATransformIsSweptInItsOwnSpace, testTheTerrainToleranceFollowsTheGridsScale (129 failing checks) |
| H03-vertex-range-floor | a vertex just outside the box on the low side is visited | `test_heightfield`: testIterationHandsOverTheSolversTrianglesAndVertices (2 failing checks) |
| H04-vertex-range-empty-allowed | a box holding no vertex still visits a row | **SURVIVED** every gate it was run through (test_heightfield, test_shapecast) |
| H05-off-grid-box-clamped | a box wholly beside the grid is clamped onto its edge cells | `test_heightfield`: testIterationHandsOverTheSolversTrianglesAndVertices (2 failing checks) |
| H06-nan-box-visits | a NaN edge reaches the integer conversion | `test_heightfield`: KILLED (timeout) |
| Q01-bounds-not-swept | the reject uses the shape's bounds where it starts and not the region it sweeps | `test_shapecast`: testSphereCastClosedForms, testInitialOverlapIsReportedAtZeroOrSkipped, testShapeCastAllIsSortedOnceEachAndHonoursFilters, testEqualFractionsGoToTheColliderGatheredFirst (414 failing checks) |
| Q02-resting-is-overlapping | any depth is an overlap: the resting band is ignored | `test_shapecast`: testInitialOverlapIsReportedAtZeroOrSkipped, testASettledBodyIsAtRestNotInsideWhatItStandsOn (42 failing checks) |
| Q03-initial-overlap-always-reported | reportInitialOverlap = false does not skip the target | `test_shapecast`: testInitialOverlapIsReportedAtZeroOrSkipped (3 failing checks) |
| Q04-initial-overlap-normal-flipped | a buried shape's normal points into the target | `test_shapecast`: testInitialOverlapIsReportedAtZeroOrSkipped, testEveryKindOfTargetReportsAnInitialOverlap (14 failing checks) |
| Q05-initial-overlap-no-depth | a buried shape reports no depth | `test_shapecast`: testInitialOverlapIsReportedAtZeroOrSkipped, testEveryKindOfTargetReportsAnInitialOverlap (15 failing checks) |
| Q06-all-unsorted | ShapeCastAll is in the walk's order and not the fractions' | `test_shapecast`: testShapeCastAllIsSortedOnceEachAndHonoursFilters, testARejectedHitContinuesToTheNextHit (10 failing checks) |
| Q07-all-tie-reversed | equal fractions go to the collider the walk reached LAST | `test_shapecast`: testEqualFractionsGoToTheColliderGatheredFirst (3 failing checks) |
| Q08-max-hits-counts-offered | maxHits counts the candidates offered and not the ones accepted | `test_shapecast`: testARejectedHitContinuesToTheNextHit (5 failing checks) |
| Q09-accept-ignored | the accept hook is never asked | `test_shapecast`: testARejectedHitContinuesToTheNextHit (8 failing checks) |
| Q10-hull-farthest-piece | a hull answers with its FARTHEST piece | `test_shapecast`: testShapeCastAllIsSortedOnceEachAndHonoursFilters, checkPose (33 failing checks) |
| Q11-hull-first-piece-only | a hull answers with the first piece that is hit, not the nearest | `test_shapecast`: checkPose (7 failing checks) |
| Q12-terrain-normal-not-turned | terrain's normal is left in the grid's own space | `test_shapecast`: testATerrainUnderATransformIsSweptInItsOwnSpace (8 failing checks) |
| Q13-terrain-point-unscaled | terrain's point is taken out of the grid's space without its scale | `test_shapecast`: testATerrainUnderATransformIsSweptInItsOwnSpace (8 failing checks) |
| Q14-terrain-tolerance-unscaled | terrain is swept with the tolerance in world metres inside a grid that is scaled | `test_shapecast`: testTheTerrainToleranceFollowsTheGridsScale (11 failing checks) |
| Q15-trigger-unflagged | a trigger target is not flagged | `test_shapecast`: testShapeCastAllIsSortedOnceEachAndHonoursFilters, testCastsAreReproducibleAndRejectBadInput (2 failing checks) |
| Q16-distance-is-fraction | the distance is the fraction | `test_shapecast`: testSphereCastClosedForms, testInitialOverlapIsReportedAtZeroOrSkipped, testShapeCastAllIsSortedOnceEachAndHonoursFilters, testAPlaneLockedPlatformerCharacterCast (67 failing checks) |
| Q17-zero-motion-allowed | a motion of no length is cast | `test_shapecast`: testCastsAreReproducibleAndRejectBadInput (3 failing checks) |
| Q18-not-placeable-cast | a collider that cannot be placed is a target | `test_shapecast`: testCastsAreReproducibleAndRejectBadInput (4 failing checks) |
| Q19-flattened-hull-cast | a hull flattened to nothing is a target | `test_shapecast`: testCastsAreReproducibleAndRejectBadInput (6 failing checks) |
| Q20-nonfinite-shape-cast | a shape that cannot be asked about is cast anyway | `test_shapecast`: testCastsAreReproducibleAndRejectBadInput (10 failing checks) |
| Q21-single-cast-not-nearest | ShapeCast answers with the FARTHEST hit | `test_shapecast`: testShapeCastAllIsSortedOnceEachAndHonoursFilters, testEqualFractionsGoToTheColliderGatheredFirst, testARejectedHitContinuesToTheNextHit (12 failing checks) |
| Q22-sphere-segment | a capsule target is swept as a sphere | `test_shapecast`: checkPose (99 failing checks) |
| Q23-probe-bounds-not-grown | the target's bounds are a point | `test_shapecast`: testSphereCastClosedForms, testTouchingGrazingAndSeparatingAreNotHits, testInitialOverlapIsReportedAtZeroOrSkipped, testShapeCastAllIsSortedOnceEachAndHonoursFilters (558 failing checks) |
| Q24-converged-dropped | a cast that stopped at a cap does not say so | **SURVIVED** every gate it was run through (test_shapecast) |
| Q25-iterations-dropped | a hit does not report its iterations | `test_shapecast`: testSphereCastClosedForms (1 failing checks) |
| R01-stub-shape-sweep | every pair sweep (box, round, hull piece, the caller's oracle) answers no hit: the stub of the first red run, under the final tests | `test_shapecast`: testSphereCastClosedForms, testTouchingGrazingAndSeparatingAreNotHits, testInitialOverlapIsReportedAtZeroOrSkipped, testShapeCastAllIsSortedOnceEachAndHonoursFilters (822 failing checks) |
| R02-stub-terrain-sweep | the terrain sweep answers no hit | `test_shapecast`: testSweepAgainstTerrainThroughTheRegistry, testSweepAgainstTerrain, testATerrainUnderATransformIsSweptInItsOwnSpace, testTheTerrainToleranceFollowsTheGridsScale (291 failing checks) |
| R03-stub-registry-cast | ShapeCast and ShapeCastAll find nothing: the registry stub of the first red run | `test_shapecast`: testSphereCastClosedForms, testTouchingGrazingAndSeparatingAreNotHits, testInitialOverlapIsReportedAtZeroOrSkipped, testShapeCastAllIsSortedOnceEachAndHonoursFilters (1356 failing checks) |
| R04-stub-script-glue | scriptShapeCast answers 0 for everything | `test_scriptabi`: testShapeCastThroughTheScriptAbi (10 failing checks) |
| R05-stub-cell-range | ForEachTriangle visits nothing | `test_heightfield`: testIterationHandsOverTheSolversTrianglesAndVertices (5 failing checks); `test_shapecast`: testSweepAgainstTerrainThroughTheRegistry, testSweepAgainstTerrain, testATerrainUnderATransformIsSweptInItsOwnSpace, testTheTerrainToleranceFollowsTheGridsScale (282 failing checks) |
| R06-stub-vertex-range | ForEachVertex visits nothing | `test_heightfield`: testIterationHandsOverTheSolversTrianglesAndVertices (2 failing checks); `test_shapecast`: testSweepAgainstTerrain, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (8 failing checks) |
| S01-skip-flag-inverted | SUPERSONIC_QUERY_SKIP_INITIAL_OVERLAP does the opposite | `test_scriptabi`: testShapeCastThroughTheScriptAbi (7 failing checks) |
| S02-entity-token-zero | the hit names no entity | `test_scriptabi`: testShapeCastThroughTheScriptAbi (6 failing checks) |
| S03-fraction-is-distance | the fraction is the distance | `test_scriptabi`: testShapeCastThroughTheScriptAbi (1 failing checks) |
| S04-normal-y-is-x | the normal's y is its x | `test_scriptabi`: testShapeCastThroughTheScriptAbi (1 failing checks) |
| S05-trigger-flag-lost | a trigger is not flagged | `test_scriptabi`: testShapeCastThroughTheScriptAbi (1 failing checks) |
| S06-overlap-flag-lost | an initial overlap is not flagged | `test_scriptabi`: testShapeCastThroughTheScriptAbi (1 failing checks) |
| S07-converged-flag-inverted | every converged hit says it did not | `test_scriptabi`: testShapeCastThroughTheScriptAbi (1 failing checks) |
| S08-penetration-dropped | a buried shape reports no depth | `test_scriptabi`: testShapeCastThroughTheScriptAbi (1 failing checks) |
| S09-null-out-allowed | a null output pointer is written through | `test_scriptabi`:  (1 failing checks) [the suite crashed: exit -11] |
| S10-capsule-as-sphere | a capsule from a script is cast as a sphere | `test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (4 failing checks) |
| S11-ignore-dropped | the ignored token is not ignored | `test_scriptabi`: testShapeCastThroughTheScriptAbi (3 failing checks) |
| S12-mask-dropped | the layer mask is not applied | `test_scriptabi`: testShapeCastThroughTheScriptAbi (3 failing checks) |
| X01-no-grazing-cut | any approach above zero counts, so float noise in dot(motion, n) on a surface the shape slides along is a hit | `test_shapecast`: testTouchingGrazingAndSeparatingAreNotHits (2 failing checks) |
| X02-sliding-is-a-hit-when-touching | a shape that touches the surface it slides along (or leaves) is a hit | `test_shapecast`: testTouchingGrazingAndSeparatingAreNotHits, testInitialOverlapIsReportedAtZeroOrSkipped, testAPlaneLockedPlatformerCharacterCast, testASettledBodyIsAtRestNotInsideWhatItStandsOn (45 failing checks) |
| X03-end-pose-never-asked | the pose at the very end of the motion is never evaluated: a touch exactly at fraction 1 is missed | `test_shapecast`: testTheAdvanceBisectsBackWhenAnOracleOverestimates (7 failing checks) |
| X04-advance-overshoots | every advance takes one and a half times the gap (the refinement has to find the contact again) | `test_shapecast`: testSphereCastClosedForms, testShapeCastAllIsSortedOnceEachAndHonoursFilters, testARejectedHitContinuesToTheNextHit, testAPlaneLockedPlatformerCharacterCast (244 failing checks) |
| X05-advance-halved | every advance takes half the gap: still safe, many more steps | `test_shapecast`: testSphereCastClosedForms, testACastAtFiveHundredMetresStillConverges, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testTheAdvanceBisectsBackWhenAnOracleOverestimates (15 failing checks) |
| X06-advance-ignores-approach | the advance forgets the cosine between the motion and the normal: safe, slower on every oblique approach | `test_shapecast`: checkPose, testCastAgreesWithOraclesOnACorpus (4 failing checks) |
| X07-hit-only-when-inside | a hit needs the shapes to be inside each other, not within the tolerance of touching | `test_shapecast`: testSphereCastClosedForms, testACastAtFiveHundredMetresStillConverges, testTheTerrainToleranceFollowsTheGridsScale, testTheAdvanceBisectsBackWhenAnOracleOverestimates (29 failing checks) |
| X08-hit-tolerance-hundredfold | a hit is within a hundred tolerances of touching | `test_shapecast`: testATerrainUnderATransformIsSweptInItsOwnSpace, testTheAdvanceBisectsBackWhenAnOracleOverestimates, checkPose, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (177 failing checks) |
| X09-no-overshoot-refinement | an advance that lands inside is not refined back (an oracle that overestimates tunnels) | `test_shapecast`: testTheAdvanceBisectsBackWhenAnOracleOverestimates (18 failing checks) |
| X10-refinement-without-step-back | the refinement never steps back by the depth (it halves every time) | `test_shapecast`: testTheAdvanceBisectsBackWhenAnOracleOverestimates (18 failing checks) |
| X12-refinement-band-one-sided | the refinement calls everything apart that is not inside: its band is [-tolerance, 0] | `test_shapecast`: testTheAdvanceBisectsBackWhenAnOracleOverestimates (4 failing checks) |
| X13-iteration-cap-silent | the iteration cap stops conservatively and does not say so | `test_shapecast`: testTheAdvanceBisectsBackWhenAnOracleOverestimates (1 failing checks) |
| X14-refinement-cap-silent | the refinement cap stops conservatively and does not say so | `test_shapecast`: testTheAdvanceBisectsBackWhenAnOracleOverestimates (1 failing checks) |
| X15-no-iteration-count | the oracle evaluations are not counted | `test_shapecast`: testSphereCastClosedForms, testTheAdvanceBisectsBackWhenAnOracleOverestimates (2 failing checks) |
| X16-no-bisection-count | the refinement steps are not counted | `test_shapecast`: testTheAdvanceBisectsBackWhenAnOracleOverestimates (10 failing checks) |
| X17-margin-is-the-tolerance | the oracle is asked within the tolerance only, not the travel that is left | `test_shapecast`: testSphereCastClosedForms, testInitialOverlapIsReportedAtZeroOrSkipped, testShapeCastAllIsSortedOnceEachAndHonoursFilters, testEqualFractionsGoToTheColliderGatheredFirst (1057 failing checks) |
| X18-tolerance-has-no-scale | the tolerance is an absolute 1e-4 | `test_shapecast`: testACastAtFiveHundredMetresStillConverges (2 failing checks) |
| X19-tolerance-scale-one | the scale-aware term is one ulp of the largest coordinate, not sixteen | `test_shapecast`: testACastAtFiveHundredMetresStillConverges (2 failing checks) |
| X20-contact-ignores-gap | the contact point is the support point, not moved onto the target by the gap | `test_shapecast`: testEveryKindOfTargetReportsAnInitialOverlap (12 failing checks) |
| X21-support-first-corner | the support of a box is its first corner and not the centroid of the set that ties | `test_shapecast`: testSphereCastClosedForms, testAPlaneLockedPlatformerCharacterCast, testEveryKindOfTargetReportsAnInitialOverlap (6 failing checks) |
| X22-support-wrong-side | a round shape's support point is on the far side of its radius | `test_shapecast`: testEveryKindOfTargetReportsAnInitialOverlap (8 failing checks) |
| X23-support-no-tie | a capsule lying along a face has one end for its support, not the middle | `test_shapecast`: testEveryKindOfTargetReportsAnInitialOverlap (4 failing checks) |
| X24-segment-contact-dropped | a segment against a solid reports no point of its own, so the support formula is used | `test_shapecast`: checkPose (56 failing checks) |
| X25-capsule-capsule-point-midway | the point on a capsule target is the manifold's midpoint between the two surfaces | `test_shapecast`: testTheContactOnARoundTargetIsItsOwnSurfaceEvenWhenDeep (1 failing checks) |
| X30-hull-uses-clipped-depth | box against a hull piece takes its gap from the first clipped contact point, not the axis' overlap | `test_shapecast`: checkPose (33 failing checks) |
| X31-round-normal-flipped | round against round: the normal points the wrong way | `test_shapecast`: testSphereCastClosedForms, testEqualFractionsGoToTheColliderGatheredFirst, testACastAtFiveHundredMetresStillConverges, testTheContactOnARoundTargetIsItsOwnSurfaceEvenWhenDeep (100 failing checks) |
| X32-segment-ends-not-tried | the ends of a segment do not compete with what the search found | **SURVIVED** every gate it was run through (test_shapecast) |
| X33-search-three-steps | the search along the segment stops after three narrowings | `test_shapecast`: testTheGapOfACapsuleIsTheDistanceAtThePoseItReports (14 failing checks) |
| X33b-search-none | the search along the segment is never run: only the two ends, the middle and the projection back onto the segment compete | `test_shapecast`: testTheGapOfACapsuleIsTheDistanceAtThePoseItReports, checkPose (29 failing checks) |
| X34-no-polish | the projection back onto the segment is not run: a capsule lying along a face has a normal a millimetre off it | `test_shapecast`: testSphereCastClosedForms, testACapsuleLyingAlongAFaceHasTheFacesNormal (2 failing checks) |
| X35-inside-depth-forgotten | a segment through the solid reports its radius as the depth, not the way out | `test_shapecast`: testASegmentThroughASolidIsReportedWithTheWayOut (12 failing checks) |
| X36-box-never-inside | a point inside a box is taken to be on it | `test_shapecast`: testASegmentThroughASolidIsReportedWithTheWayOut (7 failing checks) |
| X37-box-exit-wrong-axis | a point inside a box leaves through the x face whatever is nearer | `test_shapecast`: testASegmentThroughASolidIsReportedWithTheWayOut (4 failing checks) |
| X38-box-box-normal-flipped | box against box: the normal points from the target toward the shape instead of the other way | `test_shapecast`: testSphereCastClosedForms, testTouchingGrazingAndSeparatingAreNotHits, testAPlaneLockedPlatformerCharacterCast, testNothingTunnelsThroughAThinWall (79 failing checks) |
| X39-box-vs-capsule-not-flipped | box against a capsule target: the segment-to-solid pose is not turned around | `test_shapecast`: testSphereCastClosedForms, testACastAtFiveHundredMetresStillConverges, checkPose (51 failing checks) |
| X40-back-faces-hit | a triangle is hit from behind | `test_shapecast`: testSweepAgainstTerrain (1 failing checks) |
| X41-front-always | the front-side test is always true | `test_shapecast`: testSweepAgainstTerrain (1 failing checks) |
| X42-edge-contacts-kept | an edge contact is not dropped where the shape has a face contact (flat ground leans at every seam) | `test_shapecast`: testASettledBodyIsAtRestNotInsideWhatItStandsOn (2 failing checks) |
| X43-farthest-pair-wins | the answer is the farthest terrain pair that was hit, not the nearest | `test_shapecast`: testSweepAgainstTerrain, testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (57 failing checks) |
| X44-first-pair-wins | the answer is the first terrain pair that was hit in the walk, not the nearest | `test_shapecast`: testSweepAgainstTerrain, testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (57 failing checks) |
| X45-no-pruning | a terrain pair does not stop at the nearest hit found so far (a speed-up only) | **SURVIVED** every gate it was run through (test_shapecast) |
| X46-no-vertex-half | a box is swept by its corners only: a surface vertex passes through its underside | `test_shapecast`: testSweepAgainstTerrain, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (8 failing checks) |
| X47-no-corner-half | a box is swept by its surface-vertex half only: the corners are not features | `test_shapecast`: testSweepAgainstTerrain, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (29 failing checks) |
| X48-capsule-lower-end-only-upper | a capsule is swept by its second end sphere only | `test_shapecast`: testSweepAgainstTerrain, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (20 failing checks) |
| X49-vertex-normal-flipped | a surface vertex against a box: the normal points the wrong way | `test_shapecast`: testSweepAgainstTerrain, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (7 failing checks) |
| X50-corner-feature-with-radius | a box corner is a sphere of 0.1 | `test_shapecast`: testSweepAgainstTerrain, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (21 failing checks) |

## What survived, and why

Four of the 99. None is a defect a test could be written for without a new kind of oracle; each says what it is and what would show it.

- **X32, the ends of a segment not tried beside what the search found.** `nearestOnSegment` is a golden-section search of a convex function over 32 narrowings, which leaves its answer
  within 0.618^32, about 2e-7, of the segment's length of either end, so trying the two ends as well can move the answer by about a micrometre. The ends are a belt for a search that could
  stop short of one, and nothing here makes it stop short. An equivalent mutant to within the search's own resolution: it would be killed by a test that compares the distance to an independent
  one to better than 1e-6 m, and `testTheGapOfACapsuleIsTheDistanceAtThePoseItReports` compares it to 2e-5 (the worst difference it sees is 1.3e-7). (X33, the same search narrowed three times
  instead of thirty-two, survived the first clean run and was killed by that test, which the sweep asked for: see below.)
- **X45, no pruning of the later terrain pairs by the nearest hit found so far.** A speed-up: the answer is the same without it, only slower, because each pair is swept to its own first
  contact and the nearest is taken afterwards. The suite times nothing (a timing has no pass or fail), so it is a survivor by construction; `physics_bench` scene E is where its effect would show.
- **Q24, the registry layer not copying `converged`.** A cast stops at a cap (64 advances, 10 refinements) only when its oracle misleads it, and the exact oracles do not: the worst iteration
  count the corpus sees is 6, the terrain corpus's 4. So no cast through the registry that the suite can construct reaches a cap, and the flag is a plain copy of the sweep's. The flag is held where
  it can be made: through `SweepOracle` with oracles that never converge (X13 and X14 are killed, and `testAResultCarriesTheOraclesPoseAtTheFractionItReports` checks the pose a capped result carries),
  and across the script ABI, where the glue maps it to `SUPERSONIC_SHAPE_HIT_NOT_CONVERGED` (S07 is killed). An earlier run of the mutation harness had Q24 killed by `checkPose` with 22 failing
  checks; that was the temp-file race described below.
- **H04, `VertexRange` returning true for an empty range.** The loops of `ForEachVertex` that follow run `for (z = minZ; z <= maxZ)`, which does not run for an empty range, so the guard is
  redundant: an equivalent mutant. It stays because it says the empty case aloud.

One kill is a timeout and reads as one: **H06** (a NaN edge reaches the integer conversion) loops for as long as the suite lets it, and `test_heightfield`'s ctest entry has a 300-second
`TIMEOUT`; the harness's own timeout is what ended it. That is a failure of the gate, which is the kill.

### A hazard of this harness (and of S3's)

A suite that writes files with fixed names in the temp directory makes a parallel mutation run lie: two copies of it write, read and delete the same files, so a mutant is "killed" (or a
survivor "passes") by the race. The first run of this folder's harness had five false kills for that reason (X32, X43, Q14, Q18 and Q24), found by asking why a survivor of the second run had been
a kill in the first. `test_shapecast` writes its OBJ files under a per-process tag (`processTag()`) for exactly that reason, and the run in this folder is the clean one. S3's `test_queries`
wrote fixed names (`supersonic_test_queries_<name>.obj`) and the S3 mutation run used two jobs: its kill counts were not re-run here, and a survivor or a kill of S3's that depended on a file in
`/tmp` is possible. X1's review pass gave `test_queries` the same `processTag()` (so a rerun of S3's harness is now clean), and left a pointer in S3's README
(`docs/planning/2026-12-05-s3-mutants/README.md`, the last section); S3's own kill counts have still not been re-run.

## The statement-deletion sweep

Every statement of the functions the card created, deleted in turn (replaced by `;`), the one translation unit recompiled, linked in front of the pristine library with the gate and run:
KILLED when the gate fails (or crashes, or times out), SURVIVED when it passes, and not a mutant when the deletion does not compile or link (a declaration, a member, a brace). The last
verdict on each statement is in `sweep-results.tsv`; the harness is `tools/sweep.py` (`SWEEP_ONLY=<lines>` reruns chosen statements, which is how the survivors of the first pass were
asked again after the suite had been strengthened).

| Source and lines | Gate | Statements | Killed | Survived | Not a mutant |
|---|---|---|---|---|---|
| `ShapeSweep.cpp` 1-700 (the whole file) | `test_shapecast` | 315 | 168 | 12 | 135 |
| `PhysicsQueries.cpp` 1321-1513 (the "Shape casts (X1)" block) | `test_shapecast` | 92 | 56 | 8 | 28 |
| `ScriptEngine.cpp` 191-256 (`shapeOfScript`, `scriptShapeCast`) | `test_scriptabi` | 35 | 24 | 0 | 11 |
| `Heightfield.cpp` 230-272 (`CellRange`, `VertexRange` and their helpers) | `test_heightfield` | 24 | 15 | 1 | 8 |
| **Total** | | **466** | **263** | **21** | **182** |

What it does NOT cover: the templates `Heightfield::ForEachTriangle` and `ForEachVertex` (they are in the header, which the harness does not mutate; the `H` mutants and `test_heightfield`'s
iteration case hold them), the two statements that fill `axisOverlap` (`A01` to `A04`), and `PhysicsSystem.hpp`'s inline `ShapeCast` overload (a single forwarding line).

**What the first pass found, and what it was answered with.** The first pass over `ShapeSweep.cpp` left 34 survivors, the first pass over the registry layer 16. They were not all equivalent, and
the cases written for them are in the suite now (each is the reason a statement is no longer on the list below):

- A result's normal and gap were never held to be THE ORACLE'S pose at the fraction it reports, so a hit that took its pose from another step of the walk (a refinement's, a cap's) read as right
  whenever the pose it should have carried was a default's. `testAResultCarriesTheOraclesPoseAtTheFractionItReports` scripts an oracle with a leaning normal and holds every way a sweep can end to
  it, pins the refinement's step counts for two scripted oracles (so the far end of the bracket, its depth and its approach are each asked of the pose just answered), and
  `testAnOracleThatBreaksItsContractDoesNotMakeAHit` holds what a sweep does with an oracle that ignores its margin, answers a step of infinity or grazes at the contact.
- The segment search was held only through the times of contact, where an error in the distance is repaired by the next advance. `testTheGapOfACapsuleIsTheDistanceAtThePoseItReports` holds the
  gap to a double-precision GJK distance at the reported pose (worst difference 1.3e-7 m over 184 hits), which kills the search's left branch (four statements) and X33.
- Terrain: a box's surface vertex meeting an EDGE of it, and a vertex INSIDE the box on each of its three axes, were not reached (`testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne`);
  a capsule and a box over a terrain that is moved, turned and doubled were not either (the registry's mapping of their ends and axes into the grid:
  `testACapsuleAndABoxOverATransformedTerrainAreSweptInItsOwnSpaceToo`); the tolerance's division by the grid's scale was not
  (`testTheTerrainToleranceFollowsTheGridsScale`, Q14); and the contact point at a coarse tolerance, where the shape's support and the target's surface are a few centimetres apart, was
  not (`testTheContactPointIsOnTheTargetsSurfaceWhateverTheTolerance`).
- The two refusals that are arithmetic (`testArithmeticThatOverflowsOrVanishesIsRefused`): a pair whose tolerance overflows, and a motion that vanishes in a scaled grid's units. A grid that was
  never built has no cells to visit (`test_heightfield`).
- Q18 (a collider that cannot be placed is a target) was held only by shapes too small to reach the mirrored box a negative size would make; a sphere and a box big enough to reach it are now cast.

**What still survives, statement by statement** (21 of 466; the line numbers are those of the files in this commit):

| Statement | Why no case can tell |
|---|---|
| `ShapeSweep.cpp:233` `if (end.distance < best.distance) best = end;` | X32 above: the search's own resolution is 2e-7 of the segment |
| `ShapeSweep.cpp:242` `if (!(next.distance <= best.distance)) break;` | the projection of a point of the solid back onto the segment is the nearest point of the segment to it and the old point was on the segment, so the distance cannot grow: the guard fires only on rounding |
| `ShapeSweep.cpp:266` `pose.hasContact = true;` (a segment through the solid) | without it the contact is made by the support formula, which for a segment parallel to the face it leaves by is the same point; for a tilted one the tangential coordinate differs, and it is arbitrary there (the search stops anywhere on a stretch where the distance is zero) |
| `ShapeSweep.cpp:272`, `:478`, `:509`: `return pose;` / `if (gap > margin) return pose;` | a pose found at more than the margin is further than the travel left: the advance goes to the end of the motion, asks there and finds it apart, a miss either way; only the iteration count of a miss differs, and a miss carries none |
| `ShapeSweep.cpp:423` `if (!placed.hull) return pose;` | `CollideHullHull` refuses a null hull on its first line; the guard repeats it (`testAFlatBoxIsNotCastAtAHullPiece` holds the behaviour) |
| `ShapeSweep.cpp:534` `if (!field.valid()) return none;` | an unbuilt grid has no cell range and no vertex range (`test_heightfield` holds both), so the loops that follow visit nothing |
| `ShapeSweep.cpp:547` `features[featureCount].radius = 0.0f;` | `Feature::radius` starts at 0; the statement says it aloud |
| `ShapeSweep.cpp:592` `if (!candidate.hit) return;` | a miss's fraction starts at 1.0, which is never below a hit's, and a miss is not taken when there is none; redundant |
| `ShapeSweep.cpp:634`, `:637` `result.converged = ...`, `result.bisections = ...` (terrain) | a terrain pair's oracles are exact: the terrain corpus's worst refinement count is 0 and none stops at a cap (Q24's reason) |
| `PhysicsQueries.cpp:1372` `return false;` (the swept-bounds reject) | a pair the bounds say cannot touch is swept and finds nothing: a speed-up, as X45 |
| `PhysicsQueries.cpp:1376`, `:1388` `out = ShapeCastHit{};`, `out.distance = 0.0f;` | the candidate's hit is a fresh object whose members start at those values |
| `PhysicsQueries.cpp:1410` `if (!piece.valid()) continue;`, `:1422` `if (!target.field) return false;` | a decomposition's pieces are valid by construction and a placeable terrain has its grid: defences no registry can reach |
| `PhysicsQueries.cpp:1447` `break;` | the end of the last case of the switch |
| `PhysicsQueries.cpp:1457` `out.converged = result.converged;` | Q24 |
| `PhysicsQueries.cpp:1469` `if (!finite(motion)) return;` | the length test two lines below refuses everything it does (a NaN component makes `length >= 1e-8` false, an infinite or overflowing one makes the length infinite) |
| `Heightfield.cpp:259` `if (!valid()) return false;` (`VertexRange`) | an unbuilt grid has `lastVertexX = -1`, so the clamps give min 0 and max -1 and `outMinX <= outMaxX` is false: the same answer |

None of these is a reason to keep a test out: each is a statement whose deletion no input the engine can be given changes the answer of, or one that is a speed-up or a defence of a state
that cannot be built. If one of them is ever the one that matters, the case that kills it is the one above it.

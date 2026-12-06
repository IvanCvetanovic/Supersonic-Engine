# X1 mutants and the statement-deletion sweep

The shape cast (card X1) was held to the same discipline as S3: one deliberate defect at a time in the new code, each run through the gates, and then every
statement of every function the card created deleted in turn. This folder has the patches, the harness that made them and the account of what survived.
The method is S3's ([2026-12-05-s3-mutants](../2026-12-05-s3-mutants/README.md)): the mutated translation unit is compiled alone and linked in front of the
pristine library with the gates' own objects, so a mutant costs one compile and a link, not a build of the engine.

```bash
python3 tools/spec.py spec.json                 # the 163 mutants, each `old` checked to match its source exactly once (--check only verifies)
MUT_JOBS=2 python3 tools/mut.py spec.json results.json            # needs a Release tree with the benchmarks on: build-bench, as S3's
python3 tools/report.py results.json spec.json > table.md
python3 tools/sweep.py <label> <source> m <test source> 2 <first-last>   # the statement-deletion sweep over a range of lines
```

`X1_SCRATCH` is where the harness works. A gate that exits non-zero KILLED a mutant; a crash counts as a kill. The gates are `test_shapecast` for everything
in the sweep, `test_scriptabi` for the glue, `test_heightfield` as well for the iteration helpers, and `test_shapecast` for the two functions that fill `axisOverlap`.
The patch of every mutant is in this folder under its name (`<name>.patch`, a unified diff against the sources of the commit that carries this folder: all 163 were regenerated at the
review pass, whose fixes moved the lines of the first 99), `sweep-results.tsv` has the verdict on every statement of the card's own sweep (the numbering of its closing commit), and
`sweep-results-review.tsv` the verdict on every statement of the review pass's sweep (the numbering of the commit that carries this folder).

## The result

163 mutants, 152 killed and 11 survived. 99 are the card's own (the first pass, at its closing commit) and 64 are the review pass's (`N01` to `N94`, numbered by the theme they belong to: the mirrored hull 0x, the
terrain pair's pose 1x, the resume 2x and 3x, the face contact asked at a point 4x, the unit normal 5x, the resting band 6x, the script glue 70, the sunk start 8x and 9x; the gaps are numbers a theme did not use). 6 of the 99 (R01 to R06) are not defects but the STUBS of the first red run put back one translation unit at a time under the final
tests: they are how the cases written after the implementation are shown to FAIL on an assertion (the first red run, of the whole suite against a stub, is in
`/home/user/w1-evidence/X1/red-run-stub.txt`: 8088 checks, 1150 failures).

How the table was made: **one complete run of all 163 on the final sources** (the commit that carries this folder; `build-bench`'s library rebuilt from them first, because a mutated unit is linked in front
of a library, and a stale one gives spurious kills), with the suites as they end. A row names the first four cases of the suite that failed, not all of them, and a case that was written for a
mutant after its first run (X33's `testTheGapOfACapsuleIsTheDistanceAtThePoseItReports`, N84's grazing case, N29's `t <= 1` check) is named where it is the first to fail. The suites are only ever added to, so a
mutant killed by an earlier run is killed by this one: the table is the evidence of the last. Gates: `test_shapecast` ran for 149 of the 163, `test_scriptabi` for 14 (the glue), `test_heightfield` for 8 and `test_convexhull` for 7 (a mutant of the hull code or the cell range runs its own suite and `test_shapecast`).

| Mutant | What it breaks | Caught by |
|---|---|---|
| A01-axis-overlap-unset-box | CollideObbObb leaves axisOverlap at 0 | `test_shapecast`: testSphereCastClosedForms, testAPlaneLockedPlatformerCharacterCast, testNothingTunnelsThroughAThinWall, testACastAtFiveHundredMetresStillConverges (2646 failing checks) |
| A02-axis-overlap-unset-hull | CollideHullHull leaves axisOverlap at 0 | `test_shapecast`: testSphereCastClosedForms, testAPlaneLockedPlatformerCharacterCast, testNothingTunnelsThroughAThinWall, testAxisOverlapIsAValidSeparationWherePointDepthIsNot (2770 failing checks) |
| A03-axis-overlap-is-the-score | CollideObbObb reports the handicapped score the contest used and not the overlap measured | `test_shapecast`: testAxisOverlapIsAValidSeparationWherePointDepthIsNot (1 failing checks) |
| A04-axis-overlap-is-point-depth | CollideHullHull leaves axisOverlap for the clipped depth to stand in for (it is set after the clip, from the first point) | `test_shapecast`: testSphereCastClosedForms, testAPlaneLockedPlatformerCharacterCast, testNothingTunnelsThroughAThinWall, testAxisOverlapIsAValidSeparationWherePointDepthIsNot (2770 failing checks) |
| H01-cell-range-ceil | the first cell of the range is rounded up: a box inside a cell loses it | `test_heightfield`: testIterationHandsOverTheSolversTrianglesAndVertices (2 failing checks); `test_shapecast`: testSweepAgainstTerrainThroughTheRegistry, testSweepAgainstTerrain, testATerrainUnderATransformIsSweptInItsOwnSpace, testTheTerrainToleranceFollowsTheGridsScale (1108 failing checks) |
| H02-cell-range-high-short | the last row of cells is left out | `test_heightfield`: testIterationHandsOverTheSolversTrianglesAndVertices (2 failing checks); `test_shapecast`: testSweepAgainstTerrainThroughTheRegistry, testSweepAgainstTerrain, testATerrainUnderATransformIsSweptInItsOwnSpace, testTheTerrainToleranceFollowsTheGridsScale (1183 failing checks) |
| H03-vertex-range-floor | a vertex just outside the box on the low side is visited | `test_heightfield`: testIterationHandsOverTheSolversTrianglesAndVertices (2 failing checks) |
| H04-vertex-range-empty-allowed | a box holding no vertex still visits a row | **SURVIVED** every gate it was run through (test_heightfield, test_shapecast) |
| H05-off-grid-box-clamped | a box wholly beside the grid is clamped onto its edge cells | `test_heightfield`: testIterationHandsOverTheSolversTrianglesAndVertices (2 failing checks) |
| H06-nan-box-visits | a NaN edge reaches the integer conversion | `test_heightfield`: testIterationHandsOverTheSolversTrianglesAndVertices (1 failing checks) |
| N01-mirrored-never | a hull scaled by an odd number of negative axes is not recognised as mirrored: its faces have no interior again (the original defect) | `test_convexhull`: testAMirroredHullIsTheSameSolidSeenInAMirror (16 failing checks); `test_shapecast`: testAMirroredHullIsCastAsItsMirrorImage (275 failing checks) |
| N02-mirrored-always | every hull is taken for mirrored: an ordinary hull then has no interior to its faces | `test_convexhull`: testAWedgeRestsOnItsSlope, testAHullSquashedOnOneAxisCollidesAsWhatItLooksLike, testACapsuleLyingOnAFaceIsHeldAtBothEnds, testABodyInsideAHullIsPushedOut (22 failing checks); `test_shapecast`: testSphereCastClosedForms, testShapeCastAllIsSortedOnceEachAndHonoursFilters, testAPlaneLockedPlatformerCharacterCast, testNothingTunnelsThroughAThinWall (458 failing checks) |
| N03-mirrored-wrong-sign | the determinant's sign is read backwards | `test_convexhull`: testAWedgeRestsOnItsSlope, testAHullSquashedOnOneAxisCollidesAsWhatItLooksLike, testACapsuleLyingOnAFaceIsHeldAtBothEnds, testABodyInsideAHullIsPushedOut (10 failing checks); `test_shapecast`: testSphereCastClosedForms, testShapeCastAllIsSortedOnceEachAndHonoursFilters, testAPlaneLockedPlatformerCharacterCast, testNothingTunnelsThroughAThinWall (184 failing checks) |
| N04-mirrored-lost-inside | the way out of a mirrored hull (a point inside it) is computed without the mirror | `test_convexhull`: testAMirroredHullIsTheSameSolidSeenInAMirror (4 failing checks); `test_shapecast`: testAMirroredHullIsCastAsItsMirrorImage (39 failing checks) |
| N05-mirrored-lost-outside | the nearest point of a point outside a mirrored hull is computed without the mirror | `test_convexhull`: testAMirroredHullIsTheSameSolidSeenInAMirror (12 failing checks); `test_shapecast`: testAMirroredHullIsCastAsItsMirrorImage (236 failing checks) |
| N06-mirrored-edge-test-ignored | the polygon test reads the winding and never asks whether the basis is mirrored | `test_convexhull`: testAMirroredHullIsTheSameSolidSeenInAMirror (16 failing checks); `test_shapecast`: testAMirroredHullIsCastAsItsMirrorImage (275 failing checks) |
| N07-mirrored-edge-test-swapped | the two senses of the polygon test are exchanged | `test_convexhull`: testAWedgeRestsOnItsSlope, testAHullSquashedOnOneAxisCollidesAsWhatItLooksLike, testACapsuleLyingOnAFaceIsHeldAtBothEnds, testABodyInsideAHullIsPushedOut (10 failing checks); `test_shapecast`: testSphereCastClosedForms, testShapeCastAllIsSortedOnceEachAndHonoursFilters, testAPlaneLockedPlatformerCharacterCast, testNothingTunnelsThroughAThinWall (184 failing checks) |
| N10-surface-normal-from-rounding | a feature on the triangle takes its normal from the offset of a few ulps (the radius-0 corner that lands on a face reads as a graze) | `test_shapecast`: testSweepAgainstTerrain, testACornerThatLandsHeadOnIsAHit, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (10 failing checks) |
| N11-surface-never | no feature is ever on the surface: the offset decides the normal and the face flag whatever the distance | `test_shapecast`: testSweepAgainstTerrain, testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt, testACornerThatLandsHeadOnIsAHit, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (18 failing checks) |
| N12-surface-is-zero | on the surface is within a millimetre of the triangle (kEpsilon squared) and not within the tolerance (a tenth of one) | `test_shapecast`: testASphereOfHalfAMillimetreOnACrestHasTheCrestsDirection (4 failing checks) |
| N13-face-ignores-surface | a feature on the triangle is a face contact only if its rounding offset is along the normal | `test_shapecast`: testACornerThatLandsHeadOnIsAHit (1 failing checks) |
| N14-face-only-on-surface | a face contact is only one within the tolerance (a sphere meets a face from outside with an edge's fate) | `test_shapecast`: testSweepAgainstTerrainThroughTheRegistry, testSweepAgainstTerrain, testATerrainUnderATransformIsSweptInItsOwnSpace, testTheTerrainToleranceFollowsTheGridsScale (2545 failing checks) |
| N15-face-always | every contact is a face contact, so the face-over-edge rule never drops an edge (flat ground has seams) | `test_shapecast`: testASettledBodyIsAtRestNotInsideWhatItStandsOn, testAHitIsNotLostToAPairThatEndedWithoutOne, testAShapeRestingInTheBandMeetsACrease, testAShapeInTheBandSlidesOverTheSeamsOfFlatGround (259 failing checks) |
| N16-front-without-epsilon | a feature exactly on the triangle is behind it | `test_shapecast`: testSweepAgainstTerrain, testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt, testACornerThatLandsHeadOnIsAHit, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (19 failing checks) |
| N20-drop-ends-the-pair | a dropped edge ends the pair (the behaviour before the pass: a resting shape tunnels a crease) | `test_shapecast`: testAShapeRestingInTheBandMeetsACrease, testAGentleRampIsMetWhereTheFootReachesIt, testASphereRestingOnBumpyGroundIsStoppedWhereTheSolverFeelsIt (12 failing checks) |
| N21-resume-ignores-approach | the resume step forgets the cosine of the foot's approach (it stops short: still safe, more resumes) | `test_shapecast`: testASettledBodyIsAtRestNotInsideWhatItStandsOn, testAShapeRestingInTheBandMeetsACrease, testAShapeInTheBandSlidesOverTheSeamsOfFlatGround, testAShapeFloatingWithinTheToleranceSlidesOverTheSeamsToo (93 failing checks) |
| N22-resume-tolerance-steps | the resume steps by a tolerance each time, not the foot's distance to the triangle (the net of resumes runs out) | `test_shapecast`: testAShapeRestingInTheBandMeetsACrease, testAShapeFloatingWithinTheToleranceSlidesOverTheSeamsToo, testAGentleRampIsMetWhereTheFootReachesIt, testASphereRestingOnBumpyGroundIsStoppedWhereTheSolverFeelsIt (25 failing checks) |
| N23-resume-no-floor | the resume step has no floor of a tolerance | **SURVIVED** every gate it was run through (test_shapecast) |
| N24-resume-overshoots | the resume step is three times the foot's distance: it can skip the face contact it is looking for | `test_shapecast`: testAGentleRampIsMetWhereTheFootReachesIt, testASphereRestingOnBumpyGroundIsStoppedWhereTheSolverFeelsIt (4 failing checks) |
| N25-resume-once | a pair is resumed at most once | `test_shapecast`: testAShapeRestingInTheBandMeetsACrease, testAGentleRampIsMetWhereTheFootReachesIt, testASphereRestingOnBumpyGroundIsStoppedWhereTheSolverFeelsIt (12 failing checks) |
| N26-resume-never-attempts | a pair is never swept at all | `test_shapecast`: testSweepAgainstTerrainThroughTheRegistry, testSweepAgainstTerrain, testATerrainUnderATransformIsSweptInItsOwnSpace, testTheTerrainToleranceFollowsTheGridsScale (2640 failing checks) |
| N27-resume-net-huge | the net of resumes is a hundred thousand: no real crease takes two or three, so nothing reaches either number | **SURVIVED** every gate it was run through (test_shapecast) |
| N28-resume-no-approach-guard | a foot that is not approaching the triangle in the plane is resumed anyway | **SURVIVED** every gate it was run through (test_shapecast) |
| N29-resume-past-the-end | a resume is not held to the fraction the sweep may reach | `test_shapecast`: testAGentleRampIsMetWhereTheFootReachesIt (2 failing checks) |
| N30-dropped-contact-stays-a-hit | a pair that ends after a dropped edge still reports that edge as a hit | `test_shapecast`: testAHitIsNotLostToAPairThatEndedWithoutOne, testAShapeInTheBandSlidesOverTheSeamsOfFlatGround (164 failing checks) |
| N31-resume-no-length-guard | a dropped contact whose foot is already on the edge divides by nothing | **SURVIVED** every gate it was run through (test_shapecast) |
| N32-iterations-not-summed | the oracle evaluations of the earlier resumes are not counted | `test_shapecast`: testAShapeInTheBandSlidesOverTheSeamsOfFlatGround, testAGentleRampIsMetWhereTheFootReachesIt (242 failing checks) |
| N33-bisections-not-summed | the refinement steps of the earlier resumes are not counted | **SURVIVED** every gate it was run through (test_shapecast) |
| N34-dropped-asked-at-start | whether the feature has a face contact is asked where it started and not where the contact is | `test_shapecast`: testAHitIsNotLostToAPairThatEndedWithoutOne, testASphereRestingOnBumpyGroundIsStoppedWhereTheSolverFeelsIt (11 failing checks) |
| N36-faces-are-asked | a face contact is also asked whether it is dropped (it is, by itself) | `test_shapecast`: testSweepAgainstTerrainThroughTheRegistry, testSweepAgainstTerrain, testATerrainUnderATransformIsSweptInItsOwnSpace, testTheTerrainToleranceFollowsTheGridsScale (2553 failing checks) |
| N37-resume-start-ignored | a resumed advance begins again from fraction 0 (the same first contact, forever) | `test_shapecast`: testAShapeRestingInTheBandMeetsACrease, testAGentleRampIsMetWhereTheFootReachesIt, testASphereRestingOnBumpyGroundIsStoppedWhereTheSolverFeelsIt (12 failing checks) |
| N40-face-asked-near-the-start | the triangles asked about for a face contact are those around where the feature started, not around the contact | `test_shapecast`: testAHitIsNotLostToAPairThatEndedWithoutOne, testAShapeRestingInTheBandMeetsACrease, testAShapeInTheBandSlidesOverTheSeamsOfFlatGround, testAGentleRampIsMetWhereTheFootReachesIt (68 failing checks) |
| N41-face-from-behind | a triangle behind the feature counts as a face contact for the rule | `test_shapecast`: testASmallSphereWhoseCentreIsBelowTheGroundMeetsAStep (36 failing checks) |
| N42-face-reach-zero | a face contact needs the feature to be on the triangle, not within the tolerance of it | `test_shapecast`: testAHitIsNotLostToAPairThatEndedWithoutOne, testAShapeFloatingWithinTheToleranceSlidesOverTheSeamsToo (15 failing checks) |
| N43-face-direction-loose | a contact 45 degrees off the normal is a face contact | `test_shapecast`: testTheTerrainToleranceFollowsTheGridsScale, testASmallSphereWhoseCentreIsBelowTheGroundMeetsAStep, testASphereRestingOnBumpyGroundIsStoppedWhereTheSolverFeelsIt, testASphereOfHalfAMillimetreOnACrestHasTheCrestsDirection (45 failing checks) |
| N50-normal-never-restored | the normal of a collapsed placement is returned as it came (0 to 2 long) | `test_shapecast`: testANormalIsAUnitVectorEvenForACollapsedPlacement, testUnitNormalKeepsOrdinaryNormalsAndRestoresTheRest (153 failing checks) |
| N51-normal-always-normalised | every normal is divided by its length, a unit one included (a different last bit) | `test_shapecast`: testUnitNormalKeepsOrdinaryNormalsAndRestoresTheRest (167 failing checks) |
| N52-normal-no-fallback | a normal with no length left is returned as it is (zero) | `test_shapecast`: testUnitNormalKeepsOrdinaryNormalsAndRestoresTheRest (5 failing checks) |
| N53-normal-tolerance-wide | a normal 0.95 long is taken for unit | `test_shapecast`: testANormalIsAUnitVectorEvenForACollapsedPlacement, testUnitNormalKeepsOrdinaryNormalsAndRestoresTheRest (45 failing checks) |
| N54-normal-finite-guard-dropped | an infinite normal is divided by its length | `test_shapecast`: testUnitNormalKeepsOrdinaryNormalsAndRestoresTheRest (2 failing checks) |
| N55-normal-min-length-zero | a normal of 1e-7 is stretched to unit instead of falling back to up | `test_shapecast`: testUnitNormalKeepsOrdinaryNormalsAndRestoresTheRest (1 failing checks) |
| N56-overlap-normal-not-restored | the push-out normal of a start inside a collapsed box is not normalised | `test_shapecast`: testANormalIsAUnitVectorEvenForACollapsedPlacement (53 failing checks) |
| N57-swept-normal-not-restored | the normal of a swept hit on a collapsed placement is not normalised | `test_shapecast`: testANormalIsAUnitVectorEvenForACollapsedPlacement (91 failing checks) |
| N60-band-two-and-a-half | the resting band is 3 cm: a start 1.25 or 3 cm deep is touching | `test_shapecast`: testALoadedBodyRestsDeeperThanTheBandAndTheOptionMovesIt, testTheRestingBandEndsWhereItSays, testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt (27 failing checks) |
| N61-band-half | the resting band is 6 mm: a stack of two (9 mm) is an overlap | `test_shapecast`: testInitialOverlapIsReportedAtZeroOrSkipped, testALoadedBodyRestsDeeperThanTheBandAndTheOptionMovesIt, testTheRestingBandEndsWhereItSays, testAnOverlapExactlyAsDeepAsTheBandIsResting (16 failing checks) |
| N62-band-option-ignored | the caller's own skin is ignored: the default band decides | `test_shapecast`: testInitialOverlapIsReportedAtZeroOrSkipped, testALoadedBodyRestsDeeperThanTheBandAndTheOptionMovesIt, testAnOverlapExactlyAsDeepAsTheBandIsResting (7 failing checks) |
| N63-band-edge-inclusive-of-nothing | a depth exactly the band is an overlap and not resting | `test_shapecast`: testAnOverlapExactlyAsDeepAsTheBandIsResting (4 failing checks) |
| N70-not-converged-bit-dropped | a cast that stopped at a cap does not say so through the script ABI (no cast the registry can build stops at one: a survivor, and why) | **SURVIVED** every gate it was run through (test_scriptabi) |
| N79-candidate-miss-considered | a pair that ended without a hit still carries its fraction, and replaces a hit another pair found if it is earlier | `test_shapecast`: testAHitIsNotLostToAPairThatEndedWithoutOne (6 failing checks) |
| N80-inside-never | a feature that starts behind the surface is never in contact: a box resting in the ground is cast down through it | `test_shapecast`: testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt (56 failing checks) |
| N81-inside-slab-unbounded | a feature below the bottom of the slab is still in contact (the solver lets it fall) | `test_shapecast`: testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt (1 failing checks) |
| N82-inside-slab-exclusive | a feature exactly at the bottom of the slab has left it | `test_shapecast`: testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt (1 failing checks) |
| N83-inside-on-the-surface | a feature exactly on the surface is behind it (the front side has the answer for it already) | **SURVIVED** every gate it was run through (test_shapecast) |
| N84-inside-no-grazing-cut | a shape sunk into the ground and sliding along it at 1e-5 is a hit | `test_shapecast`: testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt (4 failing checks) |
| N85-inside-moving-out-hits | a shape sunk into the ground is hit when it moves out of it and not when it moves in | `test_shapecast`: testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt (64 failing checks) |
| N86-inside-always-hits | a shape sunk into the ground is hit whatever it does: sliding along it and lifting off it too | `test_shapecast`: testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt, testASmallSphereWhoseCentreIsBelowTheGroundMeetsAStep (91 failing checks) |
| N87-inside-gap-vertical | the depth under a sloped face is the vertical one (the solver's) and not the one along the normal | `test_shapecast`: testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt (1 failing checks) |
| N88-inside-gap-no-radius | the radius of a sunk sphere is not part of its depth | `test_shapecast`: testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt (2 failing checks) |
| N89-inside-normal-down | the hit says the ground is above the shape (the normal comes out pointing down) | `test_shapecast`: testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt (14 failing checks) |
| N90-inside-contact-at-the-feature | the contact point is the sunk feature itself and not the surface straight above it | `test_shapecast`: testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt (2 failing checks) |
| N91-inside-not-a-face | the contact is reported as an edge | `test_shapecast`: testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt (12 failing checks) |
| N92-inside-up-for-every-slope | the contact normal is straight up on a slope | `test_shapecast`: testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt (2 failing checks) |
| N93-inside-after-the-start | the contact is found a millimetre of the motion late | `test_shapecast`: testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt (15 failing checks) |
| N94-inside-counts-a-search | the answer says no oracle evaluation was made | `test_shapecast`: testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt (12 failing checks) |
| Q01-bounds-not-swept | the reject uses the shape's bounds where it starts and not the region it sweeps | `test_shapecast`: testSphereCastClosedForms, testInitialOverlapIsReportedAtZeroOrSkipped, testShapeCastAllIsSortedOnceEachAndHonoursFilters, testEqualFractionsGoToTheColliderGatheredFirst (417 failing checks) |
| Q02-resting-is-overlapping | any depth is an overlap: the resting band is ignored | `test_shapecast`: testInitialOverlapIsReportedAtZeroOrSkipped, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testALoadedBodyRestsDeeperThanTheBandAndTheOptionMovesIt, testTheRestingBandEndsWhereItSays (71 failing checks) |
| Q03-initial-overlap-always-reported | reportInitialOverlap = false does not skip the target | `test_shapecast`: testInitialOverlapIsReportedAtZeroOrSkipped (3 failing checks) |
| Q04-initial-overlap-normal-flipped | a buried shape's normal points into the target | `test_shapecast`: testInitialOverlapIsReportedAtZeroOrSkipped, testTheRestingBandEndsWhereItSays, testEveryKindOfTargetReportsAnInitialOverlap (32 failing checks) |
| Q05-initial-overlap-no-depth | a buried shape reports no depth | `test_shapecast`: testInitialOverlapIsReportedAtZeroOrSkipped, testALoadedBodyRestsDeeperThanTheBandAndTheOptionMovesIt, testTheRestingBandEndsWhereItSays, testEveryKindOfTargetReportsAnInitialOverlap (28 failing checks) |
| Q06-all-unsorted | ShapeCastAll is in the walk's order and not the fractions' | `test_shapecast`: testShapeCastAllIsSortedOnceEachAndHonoursFilters, testARejectedHitContinuesToTheNextHit (10 failing checks) |
| Q07-all-tie-reversed | equal fractions go to the collider the walk reached LAST | `test_shapecast`: testEqualFractionsGoToTheColliderGatheredFirst (3 failing checks) |
| Q08-max-hits-counts-offered | maxHits counts the candidates offered and not the ones accepted | `test_shapecast`: testARejectedHitContinuesToTheNextHit (5 failing checks) |
| Q09-accept-ignored | the accept hook is never asked | `test_shapecast`: testARejectedHitContinuesToTheNextHit (8 failing checks) |
| Q10-hull-farthest-piece | a hull answers with its FARTHEST piece | `test_shapecast`: testShapeCastAllIsSortedOnceEachAndHonoursFilters, checkPose (33 failing checks) |
| Q11-hull-first-piece-only | a hull answers with the first piece that is hit, not the nearest | `test_shapecast`: checkPose (7 failing checks) |
| Q12-terrain-normal-not-turned | terrain's normal is left in the grid's own space | `test_shapecast`: testATerrainUnderATransformIsSweptInItsOwnSpace, testACapsuleAndABoxOverATransformedTerrainAreSweptInItsOwnSpaceToo (26 failing checks) |
| Q13-terrain-point-unscaled | terrain's point is taken out of the grid's space without its scale | `test_shapecast`: testATerrainUnderATransformIsSweptInItsOwnSpace, testACapsuleAndABoxOverATransformedTerrainAreSweptInItsOwnSpaceToo (26 failing checks) |
| Q14-terrain-tolerance-unscaled | terrain is swept with the tolerance in world metres inside a grid that is scaled | `test_shapecast`: testTheTerrainToleranceFollowsTheGridsScale (11 failing checks) |
| Q15-trigger-unflagged | a trigger target is not flagged | `test_shapecast`: testShapeCastAllIsSortedOnceEachAndHonoursFilters, testCastsAreReproducibleAndRejectBadInput (2 failing checks) |
| Q16-distance-is-fraction | the distance is the fraction | `test_shapecast`: testSphereCastClosedForms, testInitialOverlapIsReportedAtZeroOrSkipped, testShapeCastAllIsSortedOnceEachAndHonoursFilters, testAPlaneLockedPlatformerCharacterCast (67 failing checks) |
| Q17-zero-motion-allowed | a motion of no length is cast | `test_shapecast`: testCastsAreReproducibleAndRejectBadInput (3 failing checks) |
| Q18-not-placeable-cast | a collider that cannot be placed is a target | `test_shapecast`: testCastsAreReproducibleAndRejectBadInput (4 failing checks) |
| Q19-flattened-hull-cast | a hull flattened to nothing is a target | `test_shapecast`: testCastsAreReproducibleAndRejectBadInput (6 failing checks) |
| Q20-nonfinite-shape-cast | a shape that cannot be asked about is cast anyway | `test_shapecast`: testCastsAreReproducibleAndRejectBadInput (10 failing checks) |
| Q21-single-cast-not-nearest | ShapeCast answers with the FARTHEST hit | `test_shapecast`: testShapeCastAllIsSortedOnceEachAndHonoursFilters, testEqualFractionsGoToTheColliderGatheredFirst, testARejectedHitContinuesToTheNextHit (12 failing checks) |
| Q22-sphere-segment | a capsule target is swept as a sphere | `test_shapecast`: checkPose (99 failing checks) |
| Q23-probe-bounds-not-grown | the target's bounds are a point | `test_shapecast`: testSphereCastClosedForms, testTouchingGrazingAndSeparatingAreNotHits, testInitialOverlapIsReportedAtZeroOrSkipped, testShapeCastAllIsSortedOnceEachAndHonoursFilters (589 failing checks) |
| Q24-converged-dropped | a cast that stopped at a cap does not say so | **SURVIVED** every gate it was run through (test_shapecast) |
| Q25-iterations-dropped | a hit does not report its iterations | `test_shapecast`: testSphereCastClosedForms (1 failing checks) |
| R01-stub-shape-sweep | every pair sweep (box, round, hull piece, the caller's oracle) answers no hit: the stub of the first red run, under the final tests | `test_shapecast`: testSphereCastClosedForms, testTouchingGrazingAndSeparatingAreNotHits, testInitialOverlapIsReportedAtZeroOrSkipped, testShapeCastAllIsSortedOnceEachAndHonoursFilters (230 failing checks) [the suite crashed: exit -11] |
| R02-stub-terrain-sweep | the terrain sweep answers no hit | `test_shapecast`: testSweepAgainstTerrainThroughTheRegistry, testSweepAgainstTerrain, testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne, testATerrainUnderATransformIsSweptInItsOwnSpace (2729 failing checks) |
| R03-stub-registry-cast | ShapeCast and ShapeCastAll find nothing: the registry stub of the first red run | `test_shapecast`: testSphereCastClosedForms, testTouchingGrazingAndSeparatingAreNotHits, testInitialOverlapIsReportedAtZeroOrSkipped, testShapeCastAllIsSortedOnceEachAndHonoursFilters (1431 failing checks) |
| R04-stub-script-glue | scriptShapeCast answers 0 for everything | `test_scriptabi`: testShapeCastThroughTheScriptAbi (9 failing checks) |
| R05-stub-cell-range | ForEachTriangle visits nothing | `test_heightfield`: testIterationHandsOverTheSolversTrianglesAndVertices (5 failing checks); `test_shapecast`: testSweepAgainstTerrainThroughTheRegistry, testSweepAgainstTerrain, testATerrainUnderATransformIsSweptInItsOwnSpace, testTheTerrainToleranceFollowsTheGridsScale (2640 failing checks) |
| R06-stub-vertex-range | ForEachVertex visits nothing | `test_heightfield`: testIterationHandsOverTheSolversTrianglesAndVertices (2 failing checks); `test_shapecast`: testSweepAgainstTerrain, testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (22 failing checks) |
| S01-skip-flag-inverted | SUPERSONIC_QUERY_SKIP_INITIAL_OVERLAP does the opposite | `test_scriptabi`: testShapeCastThroughTheScriptAbi (7 failing checks) |
| S02-entity-token-zero | the hit names no entity | `test_scriptabi`: testShapeCastThroughTheScriptAbi (6 failing checks) |
| S03-fraction-is-distance | the fraction is the distance | `test_scriptabi`: testShapeCastThroughTheScriptAbi (1 failing checks) |
| S04-normal-y-is-x | the normal's y is its x | `test_scriptabi`: testShapeCastThroughTheScriptAbi (1 failing checks) |
| S05-trigger-flag-lost | a trigger is not flagged | `test_scriptabi`: testShapeCastThroughTheScriptAbi (1 failing checks) |
| S06-overlap-flag-lost | an initial overlap is not flagged | `test_scriptabi`: testShapeCastThroughTheScriptAbi (1 failing checks) |
| S07-converged-flag-inverted | every converged hit says it did not | `test_scriptabi`: testShapeCastThroughTheScriptAbi (1 failing checks) |
| S08-penetration-dropped | a buried shape reports no depth | `test_scriptabi`: testShapeCastThroughTheScriptAbi (1 failing checks) |
| S09-null-out-allowed | a null output pointer is written through | `test_scriptabi`:  (exit -11) [the suite crashed: exit -11] |
| S10-capsule-as-sphere | a capsule from a script is cast as a sphere | `test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (4 failing checks) |
| S11-ignore-dropped | the ignored token is not ignored | `test_scriptabi`: testShapeCastThroughTheScriptAbi (2 failing checks) |
| S12-mask-dropped | the layer mask is not applied | `test_scriptabi`: testShapeCastThroughTheScriptAbi (3 failing checks) |
| X01-no-grazing-cut | any approach above zero counts, so float noise in dot(motion, n) on a surface the shape slides along is a hit | `test_shapecast`: testTouchingGrazingAndSeparatingAreNotHits, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testAShapeRestingInTheBandMeetsACrease, testAShapeInTheBandSlidesOverTheSeamsOfFlatGround (42 failing checks) |
| X02-sliding-is-a-hit-when-touching | a shape that touches the surface it slides along (or leaves) is a hit | `test_shapecast`: testTouchingGrazingAndSeparatingAreNotHits, testInitialOverlapIsReportedAtZeroOrSkipped, testAPlaneLockedPlatformerCharacterCast, testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne (186 failing checks) |
| X03-end-pose-never-asked | the pose at the very end of the motion is never evaluated: a touch exactly at fraction 1 is missed | `test_shapecast`: testTheAdvanceBisectsBackWhenAnOracleOverestimates, testAResultCarriesTheOraclesPoseAtTheFractionItReports, expectTheOraclesPoseAtTheReportedFraction, testAnOracleThatBreaksItsContractDoesNotMakeAHit (13 failing checks) |
| X04-advance-overshoots | every advance takes one and a half times the gap (the refinement has to find the contact again) | `test_shapecast`: testSphereCastClosedForms, testShapeCastAllIsSortedOnceEachAndHonoursFilters, testARejectedHitContinuesToTheNextHit, testAPlaneLockedPlatformerCharacterCast (641 failing checks) |
| X05-advance-halved | every advance takes half the gap: still safe, many more steps | `test_shapecast`: testSphereCastClosedForms, testACastAtFiveHundredMetresStillConverges, testAHitIsNotLostToAPairThatEndedWithoutOne, testTheAdvanceBisectsBackWhenAnOracleOverestimates (22 failing checks) |
| X06-advance-ignores-approach | the advance forgets the cosine between the motion and the normal: safe, slower on every oblique approach | `test_shapecast`: testAHitIsNotLostToAPairThatEndedWithoutOne, testAResultCarriesTheOraclesPoseAtTheFractionItReports, testAnOracleThatBreaksItsContractDoesNotMakeAHit, checkPose (14 failing checks) |
| X07-hit-only-when-inside | a hit needs the shapes to be inside each other, not within the tolerance of touching | `test_shapecast`: testSphereCastClosedForms, testACastAtFiveHundredMetresStillConverges, testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne, testTheContactPointIsOnTheTargetsSurfaceWhateverTheTolerance (48 failing checks) |
| X08-hit-tolerance-hundredfold | a hit is within a hundred tolerances of touching | `test_shapecast`: testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne, testATerrainUnderATransformIsSweptInItsOwnSpace, testACapsuleAndABoxOverATransformedTerrainAreSweptInItsOwnSpaceToo, testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt (457 failing checks) |
| X09-no-overshoot-refinement | an advance that lands inside is not refined back (an oracle that overestimates tunnels) | `test_shapecast`: testTheAdvanceBisectsBackWhenAnOracleOverestimates, testAResultCarriesTheOraclesPoseAtTheFractionItReports, testAnOracleThatBreaksItsContractDoesNotMakeAHit (32 failing checks) |
| X10-refinement-without-step-back | the refinement never steps back by the depth (it halves every time) | `test_shapecast`: testTheAdvanceBisectsBackWhenAnOracleOverestimates, testAResultCarriesTheOraclesPoseAtTheFractionItReports, testAnOracleThatBreaksItsContractDoesNotMakeAHit (27 failing checks) |
| X12-refinement-band-one-sided | the refinement calls everything apart that is not inside: its band is [-tolerance, 0] | `test_shapecast`: testTheAdvanceBisectsBackWhenAnOracleOverestimates, testAResultCarriesTheOraclesPoseAtTheFractionItReports (8 failing checks) |
| X13-iteration-cap-silent | the iteration cap stops conservatively and does not say so | `test_shapecast`: testTheAdvanceBisectsBackWhenAnOracleOverestimates, testAResultCarriesTheOraclesPoseAtTheFractionItReports (2 failing checks) |
| X14-refinement-cap-silent | the refinement cap stops conservatively and does not say so | `test_shapecast`: testTheAdvanceBisectsBackWhenAnOracleOverestimates, testAResultCarriesTheOraclesPoseAtTheFractionItReports (2 failing checks) |
| X15-no-iteration-count | the oracle evaluations are not counted | `test_shapecast`: testSphereCastClosedForms, testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne, testTheAdvanceBisectsBackWhenAnOracleOverestimates, testAResultCarriesTheOraclesPoseAtTheFractionItReports (247 failing checks) |
| X16-no-bisection-count | the refinement steps are not counted | `test_shapecast`: testTheAdvanceBisectsBackWhenAnOracleOverestimates, testAResultCarriesTheOraclesPoseAtTheFractionItReports, testAnOracleThatBreaksItsContractDoesNotMakeAHit (17 failing checks) |
| X17-margin-is-the-tolerance | the oracle is asked within the tolerance only, not the travel that is left | `test_shapecast`: testSphereCastClosedForms, testInitialOverlapIsReportedAtZeroOrSkipped, testShapeCastAllIsSortedOnceEachAndHonoursFilters, testEqualFractionsGoToTheColliderGatheredFirst (2737 failing checks) |
| X18-tolerance-has-no-scale | the tolerance is an absolute 1e-4 | `test_shapecast`: testACastAtFiveHundredMetresStillConverges, testArithmeticThatOverflowsOrVanishesIsRefused (3 failing checks) |
| X19-tolerance-scale-one | the scale-aware term is one ulp of the largest coordinate, not sixteen | `test_shapecast`: testACastAtFiveHundredMetresStillConverges (2 failing checks) |
| X20-contact-ignores-gap | the contact point is the support point, not moved onto the target by the gap | `test_shapecast`: testEveryKindOfTargetReportsAnInitialOverlap (12 failing checks) |
| X21-support-first-corner | the support of a box is its first corner and not the centroid of the set that ties | `test_shapecast`: testSphereCastClosedForms, testAPlaneLockedPlatformerCharacterCast, testEveryKindOfTargetReportsAnInitialOverlap, testAMirroredHullIsCastAsItsMirrorImage (77 failing checks) |
| X22-support-wrong-side | a round shape's support point is on the far side of its radius | `test_shapecast`: testEveryKindOfTargetReportsAnInitialOverlap (8 failing checks) |
| X23-support-no-tie | a capsule lying along a face has one end for its support, not the middle | `test_shapecast`: testEveryKindOfTargetReportsAnInitialOverlap (4 failing checks) |
| X24-segment-contact-dropped | a segment against a solid reports no point of its own, so the support formula is used | `test_shapecast`: testTheContactPointIsOnTheTargetsSurfaceWhateverTheTolerance, checkPose (67 failing checks) |
| X25-capsule-capsule-point-midway | the point on a capsule target is the manifold's midpoint between the two surfaces | `test_shapecast`: testTheContactPointIsOnTheTargetsSurfaceWhateverTheTolerance, testTheContactOnARoundTargetIsItsOwnSurfaceEvenWhenDeep (7 failing checks) |
| X30-hull-uses-clipped-depth | box against a hull piece takes its gap from the first clipped contact point, not the axis' overlap | `test_shapecast`: testAMirroredHullIsCastAsItsMirrorImage, checkPose (74 failing checks) |
| X31-round-normal-flipped | round against round: the normal points the wrong way | `test_shapecast`: testSphereCastClosedForms, testEqualFractionsGoToTheColliderGatheredFirst, testACastAtFiveHundredMetresStillConverges, testTheContactOnARoundTargetIsItsOwnSurfaceEvenWhenDeep (100 failing checks) |
| X32-segment-ends-not-tried | the ends of a segment do not compete with what the search found | **SURVIVED** every gate it was run through (test_shapecast) |
| X33-search-three-steps | the search along the segment stops after three narrowings | `test_shapecast`: testTheGapOfACapsuleIsTheDistanceAtThePoseItReports (14 failing checks) |
| X33b-search-none | the search along the segment is never run: only the two ends, the middle and the projection back onto the segment compete | `test_shapecast`: testTheGapOfACapsuleIsTheDistanceAtThePoseItReports, checkPose (29 failing checks) |
| X34-no-polish | the projection back onto the segment is not run: a capsule lying along a face has a normal a millimetre off it | `test_shapecast`: testSphereCastClosedForms, testACapsuleLyingAlongAFaceHasTheFacesNormal (2 failing checks) |
| X35-inside-depth-forgotten | a segment through the solid reports its radius as the depth, not the way out | `test_shapecast`: testASegmentThroughASolidIsReportedWithTheWayOut (12 failing checks) |
| X36-box-never-inside | a point inside a box is taken to be on it | `test_shapecast`: testASegmentThroughASolidIsReportedWithTheWayOut (7 failing checks) |
| X37-box-exit-wrong-axis | a point inside a box leaves through the x face whatever is nearer | `test_shapecast`: testASegmentThroughASolidIsReportedWithTheWayOut (4 failing checks) |
| X38-box-box-normal-flipped | box against box: the normal points from the target toward the shape instead of the other way | `test_shapecast`: testSphereCastClosedForms, testTouchingGrazingAndSeparatingAreNotHits, testAPlaneLockedPlatformerCharacterCast, testNothingTunnelsThroughAThinWall (98 failing checks) |
| X39-box-vs-capsule-not-flipped | box against a capsule target: the segment-to-solid pose is not turned around | `test_shapecast`: testSphereCastClosedForms, testACastAtFiveHundredMetresStillConverges, checkPose (51 failing checks) |
| X40-back-faces-hit | a triangle is hit from behind | `test_shapecast`: testSweepAgainstTerrain, testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt, testASmallSphereWhoseCentreIsBelowTheGroundMeetsAStep (50 failing checks) |
| X41-front-always | the front-side test is always true | `test_shapecast`: testSweepAgainstTerrain, testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt, testASmallSphereWhoseCentreIsBelowTheGroundMeetsAStep (50 failing checks) |
| X42-edge-contacts-kept | an edge contact is not dropped where the shape has a face contact (flat ground leans at every seam) | `test_shapecast`: testASettledBodyIsAtRestNotInsideWhatItStandsOn, testAHitIsNotLostToAPairThatEndedWithoutOne, testAShapeRestingInTheBandMeetsACrease, testAShapeInTheBandSlidesOverTheSeamsOfFlatGround (403 failing checks) |
| X43-farthest-pair-wins | the answer is the farthest terrain pair that was hit, not the nearest | `test_shapecast`: testSweepAgainstTerrain, testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne, testAHitIsNotLostToAPairThatEndedWithoutOne, testAShapeRestingInTheBandMeetsACrease (198 failing checks) |
| X44-first-pair-wins | the answer is the first terrain pair that was hit in the walk, not the nearest | `test_shapecast`: testSweepAgainstTerrain, testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne, testAHitIsNotLostToAPairThatEndedWithoutOne, testAShapeRestingInTheBandMeetsACrease (198 failing checks) |
| X45-no-pruning | a terrain pair does not stop at the nearest hit found so far (a speed-up only) | **SURVIVED** every gate it was run through (test_shapecast) |
| X46-no-vertex-half | a box is swept by its corners only: a surface vertex passes through its underside | `test_shapecast`: testSweepAgainstTerrain, testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (22 failing checks) |
| X47-no-corner-half | a box is swept by its surface-vertex half only: the corners are not features | `test_shapecast`: testSweepAgainstTerrain, testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne, testACapsuleAndABoxOverATransformedTerrainAreSweptInItsOwnSpaceToo, testASettledBodyIsAtRestNotInsideWhatItStandsOn (104 failing checks) |
| X48-capsule-lower-end-only-upper | a capsule is swept by its second end sphere only | `test_shapecast`: testSweepAgainstTerrain, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (21 failing checks) |
| X49-vertex-normal-flipped | a surface vertex against a box: the normal points the wrong way | `test_shapecast`: testSweepAgainstTerrain, testABoxMeetsASurfaceVertexByAnEdgeAndStartsAroundOne, testASettledBodyIsAtRestNotInsideWhatItStandsOn, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (11 failing checks) |
| X50-corner-feature-with-radius | a box corner is a sphere of 0.1 | `test_shapecast`: testSweepAgainstTerrain, testAFeatureSunkIntoTheGroundIsHitWhereTheSolverFeelsIt, testACornerThatLandsHeadOnIsAHit, testTerrainSweepsAgreeWithAnIndependentOracleOnRandomGrids (35 failing checks) |

## What survived, and why

Eleven of the 163: four of the card's own pass (X32, X45, Q24, H04) and seven of the review pass's (N23, N27, N28, N31, N33, N70, N83). None is a defect a test could be written for without a new kind of oracle or a test that pins an
arbitrary tie; each says what it is and what would show it. **The seven new ones were measured and not only argued**: each was run through a differential probe (kept outside git, with its outputs, in
`/home/user/w1-evidence/X1/review-fix/`: `probe4.cpp`) that casts a sphere, a capsule or a box at random over seven kinds of ground (bumpy, a step, a slope, a checkerboard, a ridge up and a ridge down, and flat), from
above, from within the resting band and from a skin's height, with a random motion, and compares the bits of every field of the result between the pristine library and the mutant's: 3 seeds of 2,000,000 casts, 6,000,000 in all.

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

- **N23, the resume step with no floor of a tolerance.** The only survivor that is not equal to the pristine code on the probe: **44 of 6,000,000 casts differ** (a sphere or a capsule; the hit never flips), by up to 3.5
  percent of the motion in the fraction, and in 32 of the 44 in the normal. Each is a shape sliding nearly PARALLEL to a seam whose foot is within a tolerance of the triangle in the plane: the floor makes the step at least
  a tolerance, which overshoots the foot's distance by up to a tolerance divided by the cosine of the approach (7 cm of travel for a cosine of 0.03), and the pose it finds there is a contact the solver also has;
  without the floor the step is exactly the foot's distance and the pose is the earlier one. Both are within the tolerance of touching in the foot's own plane, and both pass the check the probe makes against the SOLVER's
  contact functions (the hit is no later than the solver is 12.5 mm into the ground, and no deeper than the band plus two tolerances at the reported pose) in every one of the 44. The floor exists so that a resume cannot
  stall (a step below a float's resolution at the fraction it starts from would end the pair, a contact lost); the probe never reached such a step (no hit flipped), and a case that does needs a dropped edge
  whose foot is a micron from the triangle on a motion of hundreds of metres, which nothing here builds. So this is NOT an equivalent mutant: it moves a result within the contract (a hit is "within the tolerance of
  touching", ARCHITECTURE.md 7l), and a test would have to pin which of two valid poses a resume lands on. Not killed, on purpose.
- **N27, the net of resumes a hundred thousand instead of sixteen.** 0 of 6,000,000 differ: no crease takes more than two or three resumes (the ramp case takes two; N25, once, is killed), and the net is for a
  pathological chain of dropped edges that no ground the probe or the suite builds produces. N26 (never) and N25 (once) are killed, so what the net must at least allow is held; its upper limit is a bound on the work.
- **N28, a foot that is not approaching the triangle is resumed anyway.** 0 of 6,000,000 differ. Without the guard a foot moving parallel to the seam (a cosine of 0 or less) steps to infinity or backwards: the clamp to the
  end of the motion or the `next > t` test ends the pair after the same edge is dropped again at the end, the same miss reached by another line.
- **N31, a dropped contact whose foot is exactly on the edge.** 0 of 6,000,000 differ, and a reason: the foot's distance is 0, so the direction toward it is 0 divided by 0, a NaN, and the approach test two lines
  below (`!(approach > kGrazingCos)`) ends the pair for a NaN as the removed guard did. The guard says the case aloud and is subsumed by the line after it.
- **N33, the refinement counts of the earlier resumes not summed.** 0 of 6,000,000 differ: a terrain pair's oracle is exact and never refines (`bisections` is 0 on every terrain cast of the probe, of the
  corpus and of the suite), so there is nothing to sum. The iterations are summed and held (N32 is killed).
- **N70, the script glue not mapping `converged = false` to its flag bit.** The same as Q24, one layer up: no cast the registry can build stops at a cap, so the glue never meets a not-converged hit; the inverse
  (the bit set when it should not be) is S07 and is killed, and the bit's value (4) is pinned by `test_scriptabi`.
- **N83, a feature exactly ON the surface is answered by the sunk-start pass as well as by the front pair.** The hit, its fraction (always 0) and its side never differ: **0 hits flipped, 0 fractions moved**. What
  differs is which of several contacts that all begin at fraction 0 names the point, the normal and the gap, and by at most the band: 465 of 49,592 casts that start within the resting band (about 1 percent, every one
  a box whose lowest corner is exactly on the ground, with a second contact of another normal, a ridge's or a step's vertex, beginning at the same fraction) take the pre-pass's corner and not the walk's first pair; the normal then differs by up to 0.31 in a
  component and the gap by up to the band. The documented tie rule is "the earlier in the walk on an exact tie", and the sunk-start pass comes before the walk; two contacts at one fraction are
  both true, and a test that named one would pin an order the contract does not give. Not killed, on purpose; the hit and the fraction a game acts on are the same.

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

**What still survived at the card's closing commit, statement by statement** (21 of 466; the line numbers are those of `6564c80`, which the review pass has since moved: the last rows of this section's table are re-run below, with this commit's numbering):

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

## The review pass (6 December 2026)

Three independent reviews of the closing commit gave about twenty-five findings. Each was reproduced first, then fixed with a case that FAILED on an assertion before the change (the red runs are in
`/home/user/w1-evidence/X1/review-fix/`) or rejected with evidence; the commits are `X1 review fix (1 of n)` to `(11 of n)`. What the pass changed in the new code, and what each change is held by:

| Finding | Fixed in | Held by (mutants of this folder) |
|---|---|---|
| A sphere or capsule cast through a hull scaled by an ODD number of negative axes (a mirrored prop) found no hit: `closestPointOnFace` read the winding of the corners, which a mirror reverses | `CollisionHull.cpp` (the solver's own `ClosestPointOnHull`, for mirrored hulls only: UPGRADING.md) | N01 to N07 |
| A box's CORNER (a point of no radius) that lands on a terrain face took its normal from rounding, and the approach test threw the hit away as a graze | `ShapeSweep.cpp`, `sweepFeatureTriangle` | N10 to N16 |
| An EDGE the face-over-edge rule drops ended that triangle's sweep for good, so a shape resting 5.7 mm in the floor and sliding toward a ramp tunnelled the crease | `ShapeSweep.cpp`: the pair resumes where the FOOT reaches the face | N20 to N43 |
| `ShapeCastHit::normal` was not a unit vector for a placement that has collapsed an axis (0 to 2 long) | `ShapeSweep::UnitNormal`, used by the two call sites of `PhysicsQueries.cpp` | N50 to N57 |
| The resting band's two ends and a loaded stack were held by nothing | tests only (neither found a defect) | N60 to N63 |
| `physics_bench` scene E drew a capsule's radius and height in one call's arguments (a compiler's order): two worlds, two checksums | `physics_bench.cpp` (UPGRADING.md: `80621d9a86a6ddef` to `7ba98c5d509342f9`) | not a code defect: held by the printed number |
| The ABI header did not say what the unbumped minor cannot tell apart | `ScriptPluginApi.h` (a comment) | nothing can hold a comment (N70 is the glue's bit, which no cast reaches) |
| **Found by this pass's own sweep, not by a reviewer:** a shape AT REST in terrain (the solver settles a body 5.7 mm into it) cast down fell through the ground, because a feature behind the surface within the slab is the solver's first branch ("inside the solid") and no triangle sees it from the front | `ShapeSweep.cpp`, the sunk-start pass of `SweepTerrain` | N80 to N94 (and N79, the survivor that started it) |

**The method.** The 64 N mutants were written for the new behaviour and run through every gate; the first run left twenty survivors, each answered with a case (commit 8: the crease and seam cases, a ramp
met where the foot reaches it, `UnitNormal` branch by branch, the band's edge) or an argument (the seven that remain, above). The statement-deletion sweep of what the pass changed was then run, and
one of its survivors, `if (!candidate.hit) return;`, changed 2,312 of 3,000,000 random casts, which sent the review to hold the cast against the solver's own `CollideObb` depth along the motion over random starts within the band:
34 of 1,804 starts, every one a box, tunnelled the floor. That is the sunk-start finding, and N80 to N94 are its mutants (N79 is the survivor that started it). A start within the solver's own `0 < below <= thickness` is now a hit at fraction 0 with the
face's normal, the surface straight above the feature as the point and minus the depth as the gap, when the motion closes on the surface (the grazing cut applies). Only the START is answered: a feature that enters the
ground's column in the middle of the motion is not swept (ARCHITECTURE.md 7l: 9 of 31,804 random casts disagree with the solver, down from 371).

### The review pass's sweep (`sweep-results-review.tsv`)

The functions the pass created or changed, every statement deleted in turn, on the sources of the commit that carries this folder; `ShapeSweep.cpp` is swept by `test_shapecast`, `CollisionHull.cpp` by `test_convexhull` AND
`test_shapecast` (a statement is a survivor only when it survives both), `PhysicsQueries.cpp` by `test_shapecast`. The statement splitter reads a call that opens a lambda as no statement, so the bodies of `SweepTerrain`'s lambdas are forced
in by hand (`SWEEP_FORCE`, a comment of `tools/sweep.py` says how). The library linked behind each mutated unit was rebuilt from these sources first.

| Source and lines | Gate | Statements | Killed | Survived | Not a mutant |
|---|---|---|---|---|---|
| `ShapeSweep.cpp` 46-143, 290-295, 472-553, 591-729 (`bisectBack`, `advance`, `UnitNormal`, `sweepFeatureTriangle`, `SweepTerrain`) | `test_shapecast` | 178 | 93 | 17 | 68 |
| `CollisionHull.cpp` 140-185, 430-480 (`closestPointOnFace`, `ClosestPointOnHull`) | `test_convexhull`, `test_shapecast` | 49 | 15 | 9 | 25 |
| `PhysicsQueries.cpp` 1380-1465 (`castAgainst`, its swept-bounds and normal handling) | `test_shapecast` | 53 | 38 | 5 | 10 |
| **Total** | | **280** | **146** | **31** | **103** |

**What survives, statement by statement** (31 of 280; line numbers of this commit). For `ShapeSweep.cpp` each row was run through the differential probe described above, the statement deleted from the final source and the
result compared with the pristine library over 3 x 2,000,000 random terrain casts: **0 of 6,000,000 differ for every row but 532**.

| Statement | Why no case can tell |
|---|---|
| `ShapeSweep.cpp:502` `if (gap > margin) return pose;` | the distance to a triangle is exactly 1-Lipschitz along the motion: a pose found beyond the margin makes the advance go to the end of the motion, ask there and find a miss, which is what the guard returns; only the work differs |
| `ShapeSweep.cpp:525`, `:527`, `:727` the terrain pair's `bisections` | terrain pairs never refine: `bisections` is 0 on every terrain cast of the probe, of the corpus and of the suite; there is nothing to sum |
| `ShapeSweep.cpp:532` `return outcome;` after a back contact | **6 of 6,000,000 differ, every one a start deeper than the resting band** (the probe's own check says so: `A-1`); the registry layer reports such a start as an initial overlap and never sweeps it, so no cast through `ShapeCast` reaches it with the default `initialOverlapDepth` |
| `ShapeSweep.cpp:542`, `:544`, `:546` the three guards of a resume | each is covered by another: 542 by the two after it (a foot distance of 0 makes the direction NaN, which fails 544's comparison, and a step from the end of the motion is 0, which fails 546's); 544 by 546 for a foot that is leaving (a step backwards) and, for one moving parallel, by the pair's end (the resume goes to the end of the motion, where the same edge is dropped again); 546 by the net (a step that does not advance repeats the same attempt until the sixteen are spent and the pair ends as a miss: the same answer by more work). N31 is 542's first half and N28 is 544, removed as mutants of the other table, with the same measurement |
| `ShapeSweep.cpp:550`-`:552` the net's `none` result | the sixteen resumes are never used up (N27): the line after the loop is a net and no input reaches it |
| `ShapeSweep.cpp:593` `if (!field.valid()) return none;` | an unbuilt grid has no cell range and no vertex range (`test_heightfield` holds both), so the loops that follow visit nothing |
| `ShapeSweep.cpp:606` `features[featureCount].radius = 0.0f;` | `Feature::radius` starts at 0; the statement says it aloud |
| `ShapeSweep.cpp:637` `if (found) return;` | a pure early-out of the face-contact search |
| `ShapeSweep.cpp:699`-`:702`, `:712` the swept-bounds reject and the vertex's height reject | speed-ups (X45's kind): a pair or a vertex that cannot reach is swept and finds nothing |
| `ShapeSweep.cpp:724` `result.converged = best.converged;` | Q24's reason: no terrain cast reaches a cap |
| `CollisionHull.cpp:161` `if (count == 0) return point;` | a face has at least three corners; the guard is for a hull that was never built |
| `CollisionHull.cpp:176` `break;` | an early-out of the edge loop once a point is outside one edge |
| `CollisionHull.cpp:438`, `:439` `outInside = false;`, `if (!hull.hull || !hull.hull->valid()) return point;` | the caller initialises the out parameter, and an invalid hull has no faces for the loops below to visit |
| `CollisionHull.cpp:453` `if (count == 0) continue;`, `:458` `break;` | defences of a face with no corners and an early-out of the nearest-face loop |
| `CollisionHull.cpp:468` `return closestPointOnFace(hull, exitFace, point, mirrored);` | for a point inside the hull the nearest-face loop picks the same exit face, and its closest point on it is the same point |
| `CollisionHull.cpp:145`, `:433` | outside the functions the pass changed (`gatherFace`'s own `count = 0`, which its caller also sets, and the last line of `CollideHullHull`); swept as a by-product, unchanged by the pass |
| `PhysicsQueries.cpp:1388` `out.distance = 0.0f;` | the hit is a fresh object whose member starts at 0 |
| `PhysicsQueries.cpp:1410` `if (!piece.valid()) continue;`, `:1422` `if (!target.field) return false;`, `:1447` `break;` | defences no registry can reach, and the end of the last case of a switch |
| `PhysicsQueries.cpp:1457` `out.converged = result.converged;` | Q24 |

The closing commit's table above still stands for every statement outside these ranges, which the review pass did not change; its line numbers are those of `6564c80`.

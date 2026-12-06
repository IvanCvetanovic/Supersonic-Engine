# S3 mutants and the statement-deletion sweep (5 December 2026)

One deliberate defect at a time in the new query code, each run through the gates, as the plan asks of every card. A mutant is a patch
against the S3 tip (`git apply` it to `src/core/PhysicsQueries.cpp`, `src/core/RayGeometry.cpp` or `src/core/ScriptEngine.cpp`; the
files are named in each patch). `mut.py` builds the mutated translation unit alone and links it in front of the pristine library with each
gate's own object (`tests/test_queries.cpp`, `tests/test_physics.cpp`, `tests/test_scriptabi.cpp`), runs from the repository root, and
records which cases failed: that is the "Which gate caught it" column. `tools/spec.json` is the list, `tools/mut.py` the harness and `tools/sweep.py` the statement-deletion sweep.
Neither is part of the build.

**Reading the table.** A gate is a suite run against the mutated object. `test_queries` is the suite S3 adds; `test_physics` and
`test_scriptabi` are the two EXISTING suites that call the queries (the first directly, the second through the script ABI), listed when they
noticed too. Two things the table does not hide: (1) `test_scriptabi` has a case that measures time
(`testWorldPositionCostsTheDepthOfTheHierarchyAndNotItsSquare`) and failed on a loaded box with no mutant at all; a kill whose only failing
case is that one is NOT counted (the harness drops it); (2) a mutant that appears under no gate is a finding, and each is accounted for
under "What survived".


## The mutants

| Mutant | What it breaks | Which gate caught it |
|---|---|---|
| `M01-obb-world-axes` | RayObb ignores the box's axes: a rotated box is its world AABB again (the old answer) | `test_queries`: testRayObbHandNumbers, testARotatedBoxIsHitAsTheBoxNotItsBounds, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (12 failing checks) |
| `M02-obb-normal-sign` | RayObb returns the entry normal with the wrong sign | `test_queries`: testRayObbHandNumbers, testRayObbConventions, testARotatedBoxIsHitAsTheBoxNotItsBounds, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (7 failing checks)<br>`test_physics`: testRaycastHitsTheNearestCollider (1 failing checks)<br>`test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (5 failing checks) |
| `M03-obb-inside-plusx` | a box ray from inside answers the old +x normal instead of the direction reversed | `test_queries`: testRayObbConventions, testEveryShapeReportsAnInsideOriginTheSameWay, testAnOriginInsideASolidReportsDistanceZeroForEveryKind, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (6 failing checks)<br>`test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (1 failing checks) |
| `M04-obb-range-exclusive` | RayObb refuses a hit at exactly maxDistance (and an origin on a face) | `test_queries`: testRayObbConventions, testAnExactTieGoesToTheEarlierColliderInGatherOrder (3 failing checks) |
| `M05-obb-parallel-hit` | RayObb treats a ray parallel to a slab as inside it, whatever its offset | `test_queries`: testRayObbHandNumbers, testRayObbConventions, testARotatedBoxIsHitAsTheBoxNotItsBounds (3 failing checks) |
| `M06-capsule-no-caps` | RayCapsule is a bare cylinder: no end spheres (a sphere of no length still works) | `test_queries`: testRayCapsuleHandNumbers, testRayCapsuleInsideAndAlongTheAxis, testACapsuleIsHitAsACapsuleNotItsBox, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (17 failing checks) |
| `M07-capsule-far-root` | a ray from inside a capsule or sphere answers a far surface instead of distance 0 | `test_queries`: testRayCapsuleIsASphereWhenItsEndsMeet, testRayCapsuleInsideAndAlongTheAxis, testEveryShapeReportsAnInsideOriginTheSameWay, testAnOriginInsideASolidReportsDistanceZeroForEveryKind [oracle: ray] (14 failing checks) |
| `M08-capsule-open-surface` | the capsule is not a closed solid: an origin on its surface is outside | `test_queries`: testRayCapsuleInsideAndAlongTheAxis (1 failing checks) |
| `M09-capsule-cylinder-unbounded` | RayCapsule keeps a cylinder hit beyond the ends of the straight section (an infinite cylinder) | `test_queries`: testRayCapsuleHandNumbers, testACapsuleIsHitAsACapsuleNotItsBox, testAHullIsHitAsItsFacesNotItsBounds, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (16 failing checks) |
| `M10-capsule-parallel-axis` | RayCapsule skips the cylinder for any ray more than a hair off the axis | `test_queries`: testRayCapsuleHandNumbers, testRayCapsuleInsideAndAlongTheAxis, testACapsuleWithUnevenLateralScaleTakesTheLargerRadius, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (9 failing checks) |
| `M11-hull-no-inverse` | RayConvexPiece does not carry the ray into the hull's own space (scale and rotation ignored) | `test_queries`: testRayConvexPieceCarriesScaleAndTranslation, testRayConvexPieceRefusesWhatItCannotUse, testAHullIsHitAsItsFacesNotItsBounds, testAPointIsInAHullIfItIsInAnyPieceAndAFlattenedHullIsNotThere [oracle: ray] (10 failing checks)<br>`test_physics`: testQueriesSeeAHull (4 failing checks) |
| `M12-hull-normal-basis` | RayConvexPiece carries the normal by the basis, not its inverse transpose (wrong under non-uniform scale) | `test_queries`: testRayConvexPieceCarriesScaleAndTranslation (2 failing checks) |
| `M13-hull-parallel-pass` | RayConvexPiece lets a ray parallel to a face and outside it through | `test_queries`: testAHullIsHitAsItsFacesNotItsBounds, testATwoPieceHullAnswersOnceForTheEntity (2 failing checks) |
| `M14-nonfinite-origin` | RayObb takes a non-finite origin | `test_queries`: testRayGeometryRefusesNonFiniteInput (1 failing checks) |
| `M20-tie-later-wins` | an exact tie goes to the LATER collider again (the old rule) | `test_queries`: testAnExactTieGoesToTheEarlierColliderInGatherOrder, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (2 failing checks) |
| `M21-range-exclusive` | a hit at exactly maxDistance does not count | `test_queries`: testAnExactTieGoesToTheEarlierColliderInGatherOrder (1 failing checks) |
| `M22-frominside-ignored` | Raycast ignores hitFromInside = false | `test_queries`: testAnOriginInsideASolidReportsDistanceZeroForEveryKind, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (3 failing checks) |
| `M23-all-frominside-ignored` | RaycastAll ignores hitFromInside = false | `test_queries`: testRaycastAllIsSortedOneHitPerEntityAndTruncatedToTheNearest, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (3 failing checks) |
| `M24-grounded-no-force` | IsGrounded does not force hitFromInside: a foot buried in the floor is not grounded when the filter says so | `test_queries`: testAnOriginInsideASolidReportsDistanceZeroForEveryKind (1 failing checks) |
| `M25-nonfinite-visible-ray` | Raycast sees a collider whose placement is not finite | **no gate** |
| `M26-nonfinite-visible-overlap` | OverlapShapeHits sees a collider whose placement is not finite | **no gate** |
| `M27-all-unsorted` | RaycastAll is not sorted | `test_queries`: testRaycastAllIsSortedOneHitPerEntityAndTruncatedToTheNearest, testForMoverAppliesTheSolversTwoSidedRule, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (16 failing checks)<br>`test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (15 failing checks) |
| `M28-all-tiebreak-reversed` | RaycastAll breaks a tie by the LATER gather index | `test_queries`: testAnExactTieGoesToTheEarlierColliderInGatherOrder, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (3 failing checks) |
| `M29-all-no-cut` | RaycastAll ignores maxHits | `test_queries`: testRaycastAllIsSortedOneHitPerEntityAndTruncatedToTheNearest, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (4 failing checks) |
| `M30-all-farthest` | RaycastAll keeps the FARTHEST n instead of the nearest | `test_queries`: testRaycastAllIsSortedOneHitPerEntityAndTruncatedToTheNearest, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (3 failing checks)<br>`test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (1 failing checks) |
| `M31-hull-every-piece` | a hull answers its FARTHEST piece, not the nearest | `test_queries`: testATwoPieceHullAnswersOnceForTheEntity, testRaycastAllIsSortedOneHitPerEntityAndTruncatedToTheNearest (2 failing checks) |
| `M32-prereject-halfextent` | the overlap pre-reject uses the box that holds a capsule, which is shorter than a capsule of height under twice its radius | `test_queries`: testASquatCapsuleIsASphereToEveryQuery (3 failing checks) |
| `M33-capsule-bounds-short` | a capsule's exact bound forgets its radius | `test_queries`: testACapsuleIsHitAsACapsuleNotItsBox, testAnOriginInsideASolidReportsDistanceZeroForEveryKind, testOverlapSphereIsExactAgainstARotatedBoxACapsuleAndAPrism, testOverlapShapeBoxCapsuleAndPointAgreeWithHandPlacedCases [oracle: ray] (29 failing checks) |
| `M34-normal-sign-box` | OverlapShapeHits: a box probe is pushed the wrong way out of a box | `test_queries`: testOverlapShapeBoxCapsuleAndPointAgreeWithHandPlacedCases (1 failing checks) |
| `M35-normal-sign-capsule` | OverlapShapeHits: a round probe is pushed the wrong way out of a round collider | `test_queries`: testTheWayOutOfEveryKindOfColliderIsTheWayTheProbeLeaves (4 failing checks) |
| `M36-depth-zero` | OverlapShapeHits reports depth 0 | `test_queries`: testOverlapShapeBoxCapsuleAndPointAgreeWithHandPlacedCases, testTheWayOutOfEveryKindOfColliderIsTheWayTheProbeLeaves (5 failing checks) |
| `M37-precedence-hull-vs-terrain` | an entity with a hull and a terrain is gathered twice (as the hull too) | `test_queries`: testAnEntityWithAHullAndATerrainIsGatheredOnceAsTerrain (6 failing checks) |
| `M38-precedence-capsule-vs-box` | an entity with a box and a capsule is gathered twice | `test_queries`: testAnEntityWithSeveralCollidersIsReportedOnce, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: overlap, point, ray] (4 failing checks)<br>`test_physics`: testAnEntityWithTwoCollidersPicksOneShape (1 failing checks) |
| `M39-precedence-sphere` | an entity with a capsule and a sphere is gathered twice | `test_queries`: testAnEntityWithSeveralCollidersIsReportedOnce, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: point, ray] (2 failing checks) |
| `M40-mover-layer-ignored` | the mover half of the two-sided mask rule is not applied | `test_queries`: testForMoverAppliesTheSolversTwoSidedRule, testATerrainHonoursTheFilterAndFlagsATrigger, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: overlap, ray] (4 failing checks) |
| `M41-layer-mask-ignored` | the layer mask is not applied | `test_queries`: testRaycastAllIsSortedOneHitPerEntityAndTruncatedToTheNearest, testForMoverAppliesTheSolversTwoSidedRule, testOldSignaturesKeepTheirDefaults, testATerrainHonoursTheFilterAndFlagsATrigger [oracle: point, ray] (11 failing checks)<br>`test_physics`: testRaycastRespectsItsLayerMask (1 failing checks)<br>`test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (2 failing checks) |
| `M42-trigger-ignored` | triggers are always seen | `test_queries`: testRaycastAllIsSortedOneHitPerEntityAndTruncatedToTheNearest, testOldSignaturesKeepTheirDefaults, testATerrainHonoursTheFilterAndFlagsATrigger, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: point, ray] (26 failing checks)<br>`test_physics`: testRaycastIgnoresTheCasterAndTriggers, testQueriesSeeAHull (2 failing checks)<br>`test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (7 failing checks) |
| `M43-ignore-ignored` | the ignored entity is seen | `test_queries`: testRaycastAllIsSortedOneHitPerEntityAndTruncatedToTheNearest, testOldSignaturesKeepTheirDefaults, testATerrainHonoursTheFilterAndFlagsATrigger, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: overlap, point, ray] (9 failing checks)<br>`test_physics`: testRaycastIgnoresTheCasterAndTriggers (2 failing checks)<br>`test_scriptabi`: testATokenNamesAnEntityAndAStaleOneIsRefused, testEveryEntityTakingSlotResolvesItsTokenAndRefusesOneThatNamesNothing, testRaycastAllAndOverlapThroughTheScriptAbi (4 failing checks) |
| `M44-memo-owner-only` | the placement memo is keyed on the owner alone: a moved, resized or turned collider is stale | `test_queries`: testAColliderChangedInKindIsSeenOnTheNextQuery, testAQueryAnswersTheSameOnAMemoHitAndAMiss (25 failing checks)<br>`test_physics`: testColliderCenterMovesTheCollider, testAQuerySeesWhatMovedSinceTheLastQuery (3 failing checks)<br>`test_scriptabi`: testARayAndAGroundingQueryInThePassSeeAColliderWhereThePassFoundIt (2 failing checks) |
| `M45-memo-index-only` | the memo does not check the owner: a recycled entity index reads the previous tenant's shape when the inputs agree | **no gate** |
| `M46-memo-hull-parent` | the memo does not key on the parent's world matrix | `test_queries`: testAQueryAnswersTheSameOnAMemoHitAndAMiss (4 failing checks) |
| `M47-hull-origin-centre` | a hull is placed at the middle of its bounds instead of from its own origin | `test_queries`: testATwoPieceHullAnswersOnceForTheEntity, testRaycastAllIsSortedOneHitPerEntityAndTruncatedToTheNearest, testAPointIsInAHullIfItIsInAnyPieceAndAFlattenedHullIsNotThere, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (15 failing checks) |
| `M48-capsule-halfsegment-full` | a capsule's straight section is its whole half height (the caps are counted twice) | `test_queries`: testACapsuleIsHitAsACapsuleNotItsBox, testOverlapSphereIsExactAgainstARotatedBoxACapsuleAndAPrism, testOverlapShapeBoxCapsuleAndPointAgreeWithHandPlacedCases, testPhysicsShapeOfEntityIsTheEntitysPlacedCollider [oracle: ray] (25 failing checks) |
| `M49-capsule-radius-min` | a capsule's radius is the smaller lateral scale | `test_queries`: testACapsuleWithUnevenLateralScaleTakesTheLargerRadius (3 failing checks) |
| `M50-axes-identity` | placement ignores the world matrix's axes (the old query path's drift) | `test_queries`: testARotatedBoxIsHitAsTheBoxNotItsBounds, testACapsuleIsHitAsACapsuleNotItsBox, testPhysicsShapeOfEntityIsTheEntitysPlacedCollider, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: overlap, point, ray] (28 failing checks) |
| `M51-extent-unscaled` | placement drops the scale from the extents | `test_queries`: testARotatedBoxIsHitAsTheBoxNotItsBounds, testPhysicsShapeOfEntityIsTheEntitysPlacedCollider, testACapsuleWithUnevenLateralScaleTakesTheLargerRadius, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: overlap, point, ray] (8 failing checks) |
| `M52-point-open` | OverlapPoint: the surface of a box is outside it | `test_queries`: testAnExactTieGoesToTheEarlierColliderInGatherOrder, testOverlapShapeBoxCapsuleAndPointAgreeWithHandPlacedCases (2 failing checks) |
| `M53-point-hull-last-piece` | OverlapPoint tests only the first piece of a hull | `test_queries`: testAPointIsInAHullIfItIsInAnyPieceAndAFlattenedHullIsNotThere (1 failing checks) |
| `M54-point-capsule-radius` | OverlapPoint: a capsule's radius is not squared | `test_queries`: testOverlapShapeBoxCapsuleAndPointAgreeWithHandPlacedCases, testASphereWithUnevenScaleTakesTheLargestScaleAsItsRadius, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: point] (3 failing checks) |
| `M55-sphere-overlap-legacy` | OverlapSphere always runs the old bounding-box body | `test_queries`: testOverlapSphereIsExactAgainstARotatedBoxACapsuleAndAPrism, testApproximateShapesRestoresTheOldAnswers, testASquatCapsuleIsASphereToEveryQuery (6 failing checks) |
| `M56-approximate-ignored` | approximateShapes is ignored by Raycast | `test_queries`: testARotatedBoxIsHitAsTheBoxNotItsBounds, testACapsuleIsHitAsACapsuleNotItsBox, testAHullIsHitAsItsFacesNotItsBounds, testAnOriginInsideASolidReportsDistanceZeroForEveryKind (16 failing checks) |
| `M57-write` | OverlapPoint nudges a transform: a query that WRITES | `test_queries`: testAnExactTieGoesToTheEarlierColliderInGatherOrder, testOverlapShapeBoxCapsuleAndPointAgreeWithHandPlacedCases, testAnEntityWithSeveralCollidersIsReportedOnce, testAQueryAnswersTheSameOnAMemoHitAndAMiss (21 failing checks) |
| `M58-normal-zero-direction` | a zero direction is not refused (it normalises into a NaN) | `test_queries`: testRaycastAllIsSortedOneHitPerEntityAndTruncatedToTheNearest (8 failing checks) |
| `M59-inf-range-refused` | +infinity is not clamped: an unbounded ray finds nothing | `test_queries`: testRaycastAllIsSortedOneHitPerEntityAndTruncatedToTheNearest, testAPointIsInAHullIfItIsInAnyPieceAndAFlattenedHullIsNotThere, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (7 failing checks) |
| `M60-nan-range-accepted` | a NaN range is accepted | `test_queries`: testATerrainAtNaNIsInvisibleAndABadRayFindsNoTerrain (2 failing checks) |
| `M61-terrain-trim-removed` | forEachShape stops trimming the terrain cache before its loop (not observable by a result: a leak of grids) | **no gate** |
| `M62-ofentity-height` | OfEntity: a capsule's height forgets its caps | `test_queries`: testPhysicsShapeOfEntityIsTheEntitysPlacedCollider, testASquatCapsuleIsASphereToEveryQuery, testACapsuleWithUnevenLateralScaleTakesTheLargerRadius, testQueriesAgreeWithTheSolverAboutWhatTouches (10 failing checks) |
| `M63-formover-swapped` | ForMover swaps the two masks | `test_queries`: testForMoverAppliesTheSolversTwoSidedRule (5 failing checks) |
| `M64-hull-unusable-ignored` | a hull whose basis is flattened to nothing is still ray-tested | `test_queries`: testAPointIsInAHullIfItIsInAnyPieceAndAFlattenedHullIsNotThere (2 failing checks) |
| `M66-heightfield-box-halfextent` | a box probe against scaled terrain keeps its unscaled extent | `test_queries`: testQueriesAgreeWithTheSolverAboutWhatTouches (1 failing checks) |
| `M67-startsinside-flag-dropped` | Raycast does not flag a ray that began inside | `test_queries`: testAnOriginInsideASolidReportsDistanceZeroForEveryKind, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: ray] (8 failing checks) |
| `M68-trigger-flag-dropped` | RaycastAll does not flag a trigger | `test_queries`: testRaycastAllIsSortedOneHitPerEntityAndTruncatedToTheNearest (1 failing checks)<br>`test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (1 failing checks) |
| `M80-abi-capacity-ignored` | raycastAll writes past its capacity | **no gate** |
| `M82-abi-trigger-flag` | the glue ignores SUPERSONIC_QUERY_TRIGGERS | `test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (3 failing checks) |
| `M83-abi-ignore` | the glue ignores the ignore token | `test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (4 failing checks) |
| `M84-abi-mask` | the glue ignores the layer mask (every layer is seen) | `test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (4 failing checks) |
| `M85-abi-rotation` | overlap ignores the shape's rotation | `test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (5 failing checks) |
| `M86-abi-hit-flags` | the glue swaps the two hit flags | `test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (4 failing checks) |
| `M87-abi-overlap-cut` | overlap writes every entity found, past its capacity | `test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (2 failing checks) |
| `M88-abi-kind-box-as-sphere` | overlap answers a box as a sphere | `test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (3 failing checks) |
| `M89-abi-unknown-kind` | overlap guesses a sphere for a kind it does not know | `test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (4 failing checks) |
| `M90-abi-nullout` | raycastAll does not tolerate a null output array | `test_scriptabi`:  (exit -11) [the suite crashed: exit -11] |
| `M91-abi-token` | raycastAll hands back no entity token | `test_scriptabi`: testRaycastAllAndOverlapThroughTheScriptAbi (8 failing checks) |
| `M69-hull-normal-floor` | RayConvexPiece refuses a normal under an absolute 1e-12 (the first version: a hull scaled by 1e12 has no hit) | `test_queries`: testAPointIsInAHullIfItIsInAnyPieceAndAFlattenedHullIsNotThere (4 failing checks) |
| `M70-hull-determinant-overflow` | a hull whose basis determinant overflows a float is usable (its inverse is zero and a ray carried by it answers a bogus hit) | `test_queries`: testAPointIsInAHullIfItIsInAnyPieceAndAFlattenedHullIsNotThere (1 failing checks) |
| `M71-hull-zero-direction-guard` | RayConvexPiece carries a ray by a zero inverse and reads the zero vector as an origin inside the hull | `test_queries`: testRayConvexPieceRefusesWhatItCannotUse (2 failing checks) |
| `M72-sphere-bounds-unscaled` | a sphere's overlap bound is the box of its UNSCALED radius pushed through the world matrix (too small under an uneven scale) | `test_queries`: testASphereWithUnevenScaleTakesTheLargestScaleAsItsRadius, testQueriesEqualABruteForceLoopOverRandomScenes [oracle: point] (4 failing checks) |
| `M73-memo-kind-key` | the placement memo does not key on the collider kind (a box replaced by a sphere of the same extents reads the box's slot) | `test_queries`: testAColliderChangedInKindIsSeenOnTheNextQuery (3 failing checks) |
| `M74-terrain-first-contact` | OverlapShapeHits pushes a probe out of terrain along the FIRST contact's normal and not the deepest's | `test_queries`: testTheWayOutOfTerrainIsTheDeepestContactsNormal (42 failing checks) |
| `M75-terrain-bounds-centre` | terrain's bound loses the half-cell offset of the grid's centre | `test_queries`: testTheEdgeOfATerrainIsInsideItsBounds (2 failing checks) |
| `M76-box-probe-orientation` | PhysicsShape::MakeBox drops the orientation | `test_queries`: testMoreUnaskableShapesFindNothing, testThePhysicsShapeFactoriesFillEveryMemberAndATurnedBoxProbeIsTurned (3 failing checks) |
| `M77-ray-bound-halved` | the ray pre-reject uses half the bound: rays that graze a shape's outer part are dropped | `test_queries`: testARotatedBoxIsHitAsTheBoxNotItsBounds, testACapsuleIsHitAsACapsuleNotItsBox, testAHullIsHitAsItsFacesNotItsBounds, testAnOriginInsideASolidReportsDistanceZeroForEveryKind [oracle: ray] (31 failing checks)<br>`test_physics`: testQueriesSeeAHull, testTheGroundCheckSeesTerrain, testARayStopsAtTheSurfaceAndNotAtTheBoundingBox (7 failing checks) |
| `M78-ray-bound-capsule-short` | the ray pre-reject's entry is 1 cm late (a ray that enters a shape within a centimetre of its bound is dropped) | `test_queries`: testAnExactTieGoesToTheEarlierColliderInGatherOrder (2 failing checks) |

## What the table says, and what it does not

**Eighty-three mutants.** Fifty-six edit `PhysicsQueries.cpp`, sixteen `RayGeometry.cpp` and eleven the script ABI's glue in `ScriptEngine.cpp`
(the numbers are not contiguous: M81 and a few others were drafted and dropped before they were run, and none was removed for surviving). Seventy-two
are held against `test_queries`: **sixty-eight are killed by it, four are not** (M25, M26, M45, M61 below). The eleven glue mutants are held against
`test_scriptabi` alone, the only suite that reaches the glue: ten are killed, one (M80) is redundant. `test_physics`, the existing suite that
calls the queries directly, kills eight of them on its own account (M02, M11, M38, M41, M42, M43, M44, M77), and `test_scriptabi` nineteen: that is
the part of the old suites that holds the new code, and it is why this card could leave `test_physics` as it was.

**Five survive, and each is a statement that does nothing a test could see:**

| Mutant | Why it survives |
|---|---|
| M25 `nonfinite-visible-ray`, M26 `nonfinite-visible-overlap` | `Raycast` and `OverlapShapeHits` drop `if (!shape.finite) return;`. The collider whose placement is not finite is then handed to the exact tests, every one of which refuses a non-finite number itself (`RayObb`, `RayCapsule`, `RayConvexPiece` and the heightfield march return a miss, `rayMissesBounds` rejects nothing and the overlap's pre-reject compares negatively). The flag is a second line of defence: `testANonFiniteColliderIsInvisibleToTheExactQueries` holds the PROPERTY (such a collider is never seen by any query) and passes with or without the line. M26 was killed in an earlier run (one failing check of `testQueriesAgreeWithTheSolverAboutWhatTouches`, before the generator's draws were put in a stated order) and passes in this one: that kill came from a scene the generator happened to make, not from a case written for the statement, so it is listed here as unobservable and not as covered |
| M45 `memo-index-only` | The memo slot is keyed on the entity's index and its inputs; the mutant drops the check that the slot's `owner` is the entity. A slot's outputs are a function of its inputs alone, so a slot reused across owners with byte-equal inputs holds the right shape. M44 (the owner check kept and the INPUT comparison dropped) is killed by four cases, which is the half that matters |
| M61 `terrain-trim-removed` | `HeightfieldCache::Trim()` before the terrain loop is cache hygiene (a leak of grids the registry no longer holds), not an answer. The solver's own gather trims too |
| M80 `abi-capacity-ignored` | `scriptRaycastAll`'s `if (written >= capacity) break;`: `RaycastAll` already cuts to `capacity` (its last argument), so the loop never has more than `capacity` hits to write; the line is the glue's own bound on a buffer it does not own |

**Two things the first full run found about the harness and the tests, fixed before this table was made:**

- *The harness had a hole.* A run that crashed (a signal, an abort) AND had also failed the one timing case in `test_scriptabi`
  (`testWorldPositionCostsTheDepthOfTheHierarchyAndNotItsSquare`, which measures time and fails on a loaded box with no mutant at all) was classified
  "passed, a timing case failed under load". A crash is a kill however the timing case did; `mut.py` now says so (`rc < 0 or rc > 1`), and M90 (a null output
  array) went from "survived" to "killed (the suite crashed: exit -11)" with no change to a test.
- *Two real gaps, in the tests.* M88 (an ABI `overlap` of a box answered as a sphere of its first half extent) and M89 (an unknown shape kind guessed as
  a sphere) survived `test_scriptabi`: its box probe was a cube whose sphere gives the same answer, and its unknown kind had a radius of 0, which no sphere can
  ask about anyway. `testRaycastAllAndOverlapThroughTheScriptAbi` now has a tall thin box that only a box finds, and an unknown kind (9 and -1) given every
  member a collider could be found by, and requires nothing to be written for them; both mutants are killed.

**What the table cannot say.** A mutant is one edit of one expression, chosen by the person who wrote the code; the oracle and the sweep below
are the checks that do not depend on that person's imagination. **Time is held by no gate:** `rayMissesBounds` can only be removed, or made to
skip less, without any test noticing (M77 and M78 make it skip too much, which is an answer, and are killed); what it saves is what
`physics_bench`'s scene B shows.

**Replaying them.** `tools/mut.py` and `tools/spec.json` (the mutants as `(file, old, new)` edits) and `tools/sweep.py` with the three `*_ranges.txt` files
(the line ranges of each swept file, taken at the tip before the last commit) are the harnesses. Their paths at the top (`SP`, `R`, `B`) name the cloud box's scratch
directory and its `build-bench` tree, a Release build of the library (`cmake -DSUPERSONIC_BUILD_BENCHMARKS=ON`) that every mutated object is linked in front of; edit
them to run elsewhere. Each `.patch` applies on its own to the tip with `git apply`, in a scratch worktree, never in the working tree.


## The statement-deletion sweep

Every statement of every function S3 created, deleted in turn (replaced by `;`), the one translation unit rebuilt, the suite run (`sweep.py`;
`tests/test_scriptabi.cpp` for the script-ABI glue). A "statement" is a line or a run of lines ending in `;`; a mutant that does not compile or
link (a declaration whose name is then undeclared, a member, a `const`) is not a mutant and is counted apart. A survivor is classified, and each
real one got a test; the survivors left are listed with the reason.

| File | Statements | Killed | Not mutants | Survived | Of which |
|---|---|---|---|---|---|
| `src/core/RayGeometry.cpp` | 116 | 50 | 62 | 4 | 4 equivalent or unreachable (below) |
| `src/core/PhysicsQueries.cpp` (the functions S3 wrote and the old bodies' wrappers; not the moved `rayHitsAabb`, `rayHitsSphere` and `rayHitsHeightfield`) | 407 | 251 | 126 | 30 | 30 equivalent, dead or unreachable (below); 25 more were killed by cases written for the first 55 survivors, and one of them was a defect |
| `src/core/PhysicsQueries.cpp`, `rayMissesBounds` (added by the last commit, after the run above, and swept alone) | 14 | 3 | 7 | 4 | 4 answer-preserving: seen only as time (below) |
| the script-ABI glue in `src/core/ScriptEngine.cpp` (`scriptFilter`, `scriptRaycastAll`, `scriptOverlap`) | 36 | 23 | 12 | 1 | 1 redundant (below) |

**What the first run found, and what became of it** (the PhysicsQueries.cpp run: 55 survivors of 407):

- **A DEFECT:** a sphere's overlap bound was the world AABB of the box of its UNSCALED radius pushed through the world matrix, so a sphere of radius 1.5
  (radius 0.5 scaled by (1, 3, 2)) had a bound 0.5 across on x and a probe touching it from the side was rejected before the narrowphase saw it. The
  oracle's spheres were uniformly scaled and could not see it; they are not now (M72), and `testASphereWithUnevenScaleTakesTheLargestScaleAsItsRadius`
  has the numbers by hand.
- **Cases nothing exercised, each now written:** a collider with no transform and a hull asset that is not a file and a terrain of one vertex (three
  null guards); an entity holding a terrain and a box, a capsule or a sphere; a terrain's layer, mask, ignore, mover mask and trigger flag; the half-cell
  offset of a terrain's bound; the old bodies over terrain; the old bodies' refusals; the old OverlapSphere signature's ignore and mask; a collider
  changed in kind with the same extents (M73); the deepest contact's normal as the way out of terrain (M74); ForMover of nothing; OfEntity's capsule and
  sphere offsets; the factories' members (M76); more probes nobody can ask about; and, from RayGeometry's run, a hull a million million times too large
  (a normal floor of an absolute 1e-12 refused it: M69) and one whose determinant overflows (M70).
- **One defect in the TEST, found by running the suite under Clang:** the same seed built different scenes on GCC and Clang, because
  `glm::vec3(f(rng), f(rng), f(rng))` leaves the order of its three draws open. Every multi-draw expression is now in a stated order, and the
  oracle line and the reproducibility trail (the two numbers the laptops are asked to compare) are the same under both compilers.

**What survived, and why each is unobservable or redundant** (an equivalent mutant is a finding about the code, not about the suite: the statement
does nothing a test could see):

| Where | Statement | Why nothing can see it |
|---|---|---|
| RayGeometry, `insideHit` | `hit.t = 0.0f;` | `Hit::t` is already 0 |
| RayGeometry, `RayCapsule` | `if (c > 0.0f && b > 0.0f) return;` | an early out: without it the root is negative and the next test refuses it |
| RayGeometry, `RayCapsule` | `if (found && t == best) return;` | keeps the first of two exactly equal hits, and the two candidate normals at an exact tie (the ring where a cap meets the cylinder) are the same vector |
| RayGeometry, `RayConvexPiece` | `if (!(length > 0.0f) || !std::isfinite(length)) return miss;` | the entry face's normal through a consistent `Instance` (its normal basis the inverse transpose of its basis) cannot be zero; reaching it needs an `Instance` the placement never builds |
| PhysicsQueries, `place` | a sphere's `placed.halfExtent = vec3(radius)` | the legacy field of a sphere, read by nothing (the sphere's bound is `bounds`, and the old tests read `radius`) |
| PhysicsQueries, `place` and `exactShapeRay` | a `break;` falling into the next case | the next case recomputes the same numbers (a sphere through the capsule's arithmetic with a segment of no length; a capsule through the hull's, whose outputs nothing reads) |
| PhysicsQueries, `forEachShape` | `slot.owner = entity;` and `slot.inputs = inputs;` | the memo is never filled and every query misses: the same answers, slower. A slot's outputs are a function of its inputs, so an owner mismatch with equal inputs holds the right shape (the owner check is the old memo's, and M45 shows it equivalent) |
| PhysicsQueries, `forEachShape` | `shape.finite = placed.finite;` and the terrain's `finite` | every exact test refuses a non-finite number itself (`RayObb`, `RayCapsule`, `RayConvexPiece`, the heightfield march, the pre-reject's negated comparisons); the flag is a second line of defence |
| PhysicsQueries, `forEachShape` | `HeightfieldCache::For(registry).Trim();` | cache hygiene: a leak of grids, not a different answer |
| PhysicsQueries, `exactShapeRay` | `placed.basis = shape.hullBasis;` | `RayConvexPiece` reads the basis only to check it is finite, and the normal basis it is given is the one it carries rays by |
| PhysicsQueries, `prepareRay`, `makeProbe` and `OverlapPoint` | the non-finite checks of an origin, a direction, a centre, a point and an extent | the same: the callee refuses a non-finite input, or the pre-reject's negated comparison does |
| PhysicsQueries, `overlapAgainstPlaced` | `penetration < 0.0f`; `piece.valid()`; `probeBox.hull`; `target.field`; the `return false;` that ends a switch every case of which returns | a speculative capsule pair exists only on the margin's boundary; a decomposition's pieces are valid; `CollideHullHull` refuses a null hull itself; a terrain with no grid is not visited; the end of the function is unreachable |
| PhysicsQueries, the wrappers | `out.reserve(...)`; a factory's `shape.kind = Kind::Sphere;` (the default); `registry.valid(...)` before a `try_get` that answers null for an invalid entity | performance, a default, and a second line of defence |
| PhysicsQueries, `rayMissesBounds` | `continue;` after a parallel axis is inside its slab; `if (near > tEnter) tEnter = near;`; `if (far < tExit) tExit = far;`; `if (tEnter > tExit) return true;` | the function only ever SKIPS an exact test of a collider the ray cannot reach, so a statement whose deletion makes it skip less (the parallel axis falls through to a division whose infinities lose every comparison; an entry or exit never narrowed; the rejection itself gone) changes how many exact tests run and never an answer. Only a clock sees it, and no gate holds a time: `physics_bench` scene B is the instrument (the handoff's step 4), and mutants M77 and M78 above hold the other direction, a pre-reject that skips too much, which IS an answer |
| ScriptEngine glue | `if (written >= capacity) break;` | `RaycastAll` already cuts to `capacity`, so the loop never runs past it; the line is the glue's own bound on a buffer it does not own |

## A note added by X1's review pass

`tests/test_queries.cpp` wrote its hull fixtures to `<temp>/supersonic_test_queries_<name>.obj`, one name for every process. The harness in `tools/` runs several copies of the suite at once, and each deletes
its files when it ends, so one copy's `remove` could take a hull away from another that was still reading it: X1's harness (`docs/planning/2026-12-06-x1-mutants/README.md`, "temp-file race") found that
five of its first run's kills were that and nothing else. The suite now names its files with a per-process tag (`processTag()`, as `test_shapecast` does) in the X1 review pass. **The kills this folder's
README reports for S3's mutants were taken before that change**: none of them was re-run, and a kill listed here whose only failing line is a hull that "did not load" (the harness's temp files)
should be read as unproven until it is run again with the tagged names. The S3 harness itself (`tools/mut.py`) is unchanged.

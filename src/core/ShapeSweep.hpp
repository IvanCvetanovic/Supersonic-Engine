#pragma once

#include <cstdint>

#include <glm/glm.hpp>

#include "core/CollisionHull.hpp"
#include "core/CollisionSAT.hpp"

namespace Supersonic {

class Heightfield;

// The pure half of a shape cast (X1): translate ONE convex shape along a motion against ONE convex target, with no registry, no
// components and no placement, so that every number can be checked by hand and the whole module by a brute-force oracle. The
// registry layer (PhysicsSystem::ShapeCast, in PhysicsQueries.cpp) walks the world, places each collider, and calls one of these per
// piece; the contract the user sees is documented on PhysicsSystem::ShapeCast and in ARCHITECTURE.md 7l.
//
// THE METHOD is conservative advancement. At fraction t the pair's narrowphase function (the very one the solver collides the pair
// with, asked with a speculative margin equal to the travel that is left) gives a unit normal n from the cast shape toward the target
// and a signed gap g along it. n is a SEPARATING AXIS when g > 0, so the shapes cannot touch until the cast shape's support point has
// moved g along n, and it moves at most dot(direction, n) * |motion| per unit of fraction: t may grow by g / (c * |motion|) with c =
// dot(direction, n) and no contact is skipped. That is the Bullet convex-cast rule, and it needs a valid separating axis and not the
// closest one, which is why an SAT answer will do. An empty manifold means the pair is further apart than the travel left: a miss.
//
//   c <= kGrazingCos: the motion does not approach this target along n (it slides along it, or leaves): a miss for the pair.
//   g <= tolerance:   touching (or inside): a hit at t.
//   otherwise:        advance. Past the end of the motion the pose AT the end is asked once more, so a touch exactly at fraction 1 is a hit.
//
// THE ORACLES. Box against box, box against hull and round against round are the solver's own narrowphase functions (CollideObbObb,
// CollideHullHull, CollideCapsuleCapsule), exact. Capsule (or sphere) against a box or a hull piece, and a box against a capsule, are NOT:
// CollideCapsuleObb and CollideCapsuleHull find the nearest points by eight alternating projections and, for a capsule lying along a surface,
// replace the middle contact with the two END contacts, so their gap is too large wherever the capsule is longer than the face it lies on (measured by
// tests/test_shapecast.cpp: a capsule 3 long lying against the face of a unit box reports a gap 28 mm too large at 4 m and 81 mm too large at 1 m, the
// error vanishing as they touch). An advance by a gap that is too large lands inside the target. These pairs use an exact segment-to-solid distance computed here instead (a
// golden-section search along the segment of its distance to the solid, a convex function, with the box's clamp or CollisionHull::
// ClosestPointOnHull as the solid), which is the same quantity the solver's functions approximate, so the cast agrees with the solver wherever the
// solver is right and does not inherit its holes. The solver's functions are still what PhysicsSystem asks whether a shape STARTS overlapping.
//
// WHEN AN ORACLE OVERESTIMATES ANYWAY (rounding in the search, or a caller's own oracle: SweepOracle), an advance can land inside the target. After
// every advance a pose deeper than the tolerance is refined back between the last pose known to be apart and this one (at most kMaxBisections
// steps, alternating a step back by the depth from the inside end, which lands in the band at once for an oracle that is honest once the shapes
// overlap, with a halving, which cannot fail to close), which is what makes the hit pose "inside by at most the tolerance" whatever the oracle's accuracy. On either cap
// (kMaxIterations advances, kMaxBisections refinements) the answer is the last pose known to be apart, flagged converged = false: a conservative
// stop, short of a contact it did not reach. The SAT oracles report the gap of the winning axis as MEASURED (CollisionSAT::Manifold::axisOverlap),
// never the clipped contact depth, which can be smaller than the true separation and would let the advance tunnel.
//
// ARITHMETIC is + - * / and sqrt, fabs, min and max only (and isfinite, which is a test and not a computation), and nothing here reads a clock, a thread-local of its own or an unordered
// container: the same inputs give the same bits on every machine.
namespace ShapeSweep {

// The floor of the scale-aware tolerance (PhysicsSystem.hpp's kShapeCastTolerance, which PhysicsQueries.cpp holds equal).
inline constexpr float kToleranceFloor = 1.0e-4f;

// cos of the smallest angle between the motion and the normal at which a pair counts as approaching. Below it the motion is sliding
// along the surface: a float's noise in dot(motion, n) is what it would otherwise be decided by (a character walking along a tilted
// floor must not be stopped by it).
inline constexpr float kGrazingCos = 1.0e-4f;

inline constexpr int kMaxIterations = 64;
inline constexpr int kMaxBisections = 10;

// The tolerance for a cast whose largest absolute coordinate (the shape, the end of its motion and the target's bounds) is
// `largestCoordinate`: max(kToleranceFloor, 16 * FLT_EPSILON * largestCoordinate). About 1 mm at 500 m, where a float step is
// 6e-5 m and an absolute 1e-4 would stop converging; about 2 mm at 1000 m, the limit of the supported world.
float Tolerance(float largestCoordinate);

// A normal that is a unit vector whatever the placement did to it (ShapeCastHit::normal's contract). A collider whose scale has collapsed an axis
// has an axis frame that is not orthonormal (the terrain's falls back to the world axis), and a normal taken through it comes out 0 to 2 long; a
// box's push-out normal from the overlap layer is 0.95 long. The normal of an ordinary placement is within a few ulps of unit and is returned as it
// is, so a cast against one is bit for bit what it was; a normal with no length to restore (a placement with nothing left of it, or one that is not
// a number) is up. Public so that each of its four branches is held by a test that hands it the number.
glm::vec3 UnitNormal(const glm::vec3& normal);

// The cast shape at fraction 0: a sphere or a capsule (a segment with a radius; equal ends are a sphere) or a box.
struct Caster {
    bool box{false};

    // Round shapes.
    glm::vec3 endA{0.0f};
    glm::vec3 endB{0.0f};
    float radius{0.0f};

    // Box shapes: columns are the unit, orthonormal world axes, halfExtent is along them.
    CollisionSAT::Obb obb;
};

// What one sweep found. Nothing in it is meaningful unless `hit`.
struct Result {
    bool hit{false};

    // The fraction of the motion at which the shapes are within the tolerance of touching, in [0, maxFraction].
    float t{1.0f};

    // Unit, from the TARGET toward the cast shape (RayHit's convention), at the pose `t`.
    glm::vec3 normal{0.0f, 1.0f, 0.0f};

    // On the TARGET, at that pose: the cast shape's support point along -normal moved onto the target's surface along the normal by the gap
    // (the centroid of the support set when a face or an edge ties within the tolerance); for terrain the nearest point of the triangle or the
    // surface vertex. Not the solver's manifold centroid, which for several pairs is not on the target.
    glm::vec3 point{0.0f};

    // The signed separation along the normal at the pose (negative is inside).
    float gap{0.0f};

    // False when an iteration or a bisection cap ended the sweep: `t` is then the last pose known to be apart.
    bool converged{true};

    // Oracle evaluations in the advance loop (the winning pair's, for terrain), and bisection halvings.
    uint8_t iterations{0};
    uint8_t bisections{0};

    // Terrain only: the nearest point was the perpendicular foot of a triangle (a FACE contact) and not on its edge or corner, the rule
    // CollectSphere applies so that flat ground gives vertical normals, applied across the pairs of a sweep.
    bool faceContact{false};
};

// Where a cast shape touches its target at a pose, for a normal that points from the target toward the shape and a signed gap along it: the
// shape's support point along -normal (the centroid of the support set when a face or an edge ties within `tolerance`), moved onto the target's
// surface along the normal by the gap. `delta` is how far the shape has been translated from the Caster as given. The registry layer uses it for a
// shape that starts overlapping, where the gap is minus the depth.
glm::vec3 ContactPoint(const Caster& caster, const glm::vec3& delta, const glm::vec3& normal, float gap, float tolerance);

// The support point alone, on the shape's own surface: the farthest point of the shape along -normal (the centroid of the tied set).
glm::vec3 SupportPoint(const Caster& caster, const glm::vec3& delta, const glm::vec3& normal, float tolerance);

// `motion` must be finite and at least 1e-8 long (the registry layer refuses anything else). `maxFraction` in (0, 1] stops the sweep there: a
// touch AT maxFraction counts, one beyond it is a miss. `tolerance` is Tolerance(M) for the pair, or any positive number a test wants.

// Against an oriented box.
Result SweepObb(const Caster& caster, const glm::vec3& motion, const CollisionSAT::Obb& target, float tolerance,
                float maxFraction = 1.0f);

// Against a sphere or a capsule: a segment [a, b] and a radius (equal ends are a sphere).
Result SweepRound(const Caster& caster, const glm::vec3& motion, const glm::vec3& a, const glm::vec3& b, float radius,
                  float tolerance, float maxFraction = 1.0f);

// Against ONE placed convex piece of a hull (the registry layer calls this for each piece of a decomposition).
Result SweepHullPiece(const Caster& caster, const glm::vec3& motion, const CollisionHull::Instance& piece, float tolerance,
                      float maxFraction = 1.0f);

// Against an oracle of the caller's own: conservative advancement over `oracle(user, delta, margin)`, which answers for the cast shape translated by
// `delta` whether the pair is within `margin` and, if so, the unit normal from the shape toward the target and the signed gap along it. The pair
// functions above are this with their oracle filled in; it is public so that a test can hand the loop an oracle that overestimates (to see the
// bisection catch it) and one that never converges (to see the iteration cap), and so that a game with a collider kind of its own can sweep it.
struct OraclePose {
    bool found{false};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    float gap{0.0f};
};
using OracleFunction = OraclePose (*)(void* user, const glm::vec3& delta, float margin);
Result SweepOracle(const Caster& caster, const glm::vec3& motion, OracleFunction oracle, void* user, float tolerance,
                   float maxFraction = 1.0f);

// Against terrain, in the SOLVER'S contact model (Heightfield::CollideSphere, CollideCapsule and CollideObb), all in the grid's own space:
// the caster, the motion and the tolerance are already divided by the field's scale and turned into its frame; `t` is the same, and the
// normal and the point are in the grid's space for the caller to take back.
//   a sphere is its centre with its radius; a capsule is its TWO END SPHERES (a capsule lying across a ridge touching neither end is not hit,
//   which is Heightfield.hpp's documented limit); a box is its eight corners as radius-0 points against the triangles AND the surface's vertices
//   against the box. Each (point, triangle) and (vertex, box) pair is a target of its own and the hit is the nearest, because a nearer
//   triangle can be reached last. Triangles count from their FRONT side only. The slab under the surface is not swept.
Result SweepTerrain(const Caster& caster, const glm::vec3& motion, const Heightfield& field, float tolerance,
                    float maxFraction = 1.0f);

} // namespace ShapeSweep
} // namespace Supersonic

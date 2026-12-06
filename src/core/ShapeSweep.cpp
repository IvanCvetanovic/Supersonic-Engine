#include "core/ShapeSweep.hpp"

#include "core/Heightfield.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace Supersonic::ShapeSweep {

namespace {

// Heightfield.cpp's kEpsilon, which its front-side test and its normals use: a triangle's front side is where the shape is on the normal's side
// or within a millimetre of the triangle (a squared distance under this).
constexpr float kEpsilon = 1.0e-6f;

// What an oracle says of the pair at one pose.
struct Pose {
    bool found{false};                    // false: further apart than the margin it was asked with, so they cannot meet in the travel left
    glm::vec3 normal{0.0f, 1.0f, 0.0f};   // unit, from the cast shape TOWARD the target
    float gap{0.0f};                      // signed separation along it: negative is inside
    glm::vec3 contact{0.0f};              // the point on the TARGET the oracle found, where it found one (terrain always; a segment against a solid)
    bool hasContact{false};
    bool face{false};                     // terrain only: that point is the perpendicular foot (a face contact), not an edge or a corner
    bool front{true};                     // terrain only: the shape is on the triangle's front side (the solver ignores a back contact)
};

struct Outcome {
    bool hit{false};
    float t{1.0f};
    Pose pose;
    bool converged{true};
    int iterations{0};
    int bisections{0};
};

// A pose deeper than the tolerance after an advance: find the pose between the last one known to be apart (`lo`, the gap there above the
// tolerance) and this one (`hi`, inside by more than it) where the gap is within the band. Each step keeps that bracket true, and the steps
// alternate between two ways of choosing the next pose:
//   a step back by the DEPTH, from the inside end: the penetration there along the normal is a distance, so the contact is that far back along
//     the motion (divided by how squarely the motion meets it). Exact when the oracle is honest once the shapes overlap, which is how the ones
//     that overestimate the gap of a pair that is apart behave (the solver's capsule against box, in its two-end form): one step lands in the band;
//   a halving, which cannot fail to close, for an oracle that is wrong on the inside as well.
// (An interpolation of the gap between the two ends was tried and dropped: on a gap that kinks at the contact it leaves one end of the bracket
// where it is and converges more slowly than the two above.) Ten steps, as the card has it. The exact oracles never overshoot, so this is the net.
template <typename Oracle>
void bisectBack(Outcome& out, const glm::vec3& motion, float length, float tolerance, float maxFraction, Oracle& oracle, float safeT,
                const Pose& safePose, float deepT, const Pose& deepPose) {
    const glm::vec3 direction = motion / length;
    float lo = safeT;
    float hi = deepT;
    float hiGap = deepPose.gap;
    float hiApproach = glm::dot(direction, deepPose.normal);
    Pose loPose = safePose;
    for (int k = 0; k < kMaxBisections; ++k) {
        ++out.bisections;
        float mid = 0.5f * (lo + hi);
        if (k % 2 == 0 && hiApproach > kGrazingCos) mid = hi + hiGap / (hiApproach * length);   // hiGap is negative: back along the motion
        // Strictly inside the bracket, or no progress is made: a step that lands on an end (or past it) is a halving instead.
        const float margin = (hi - lo) * 1.0e-3f;
        if (!(mid > lo + margin && mid < hi - margin)) mid = 0.5f * (lo + hi);

        const float askMargin = (maxFraction - mid) * length + tolerance;
        const Pose pose = oracle(motion * mid, askMargin);
        if (!pose.found || !std::isfinite(pose.gap) || pose.gap > tolerance) {
            // Apart (by more than the margin, or by more than the tolerance): safe.
            lo = mid;
            if (pose.found && std::isfinite(pose.gap)) loPose = pose;
            continue;
        }
        if (pose.gap < -tolerance) {
            hi = mid;
            hiGap = pose.gap;
            hiApproach = glm::dot(direction, pose.normal);
            continue;
        }
        if (!(glm::dot(direction, pose.normal) > kGrazingCos)) return;   // the contact it found is a graze: not a hit
        out.hit = true;
        out.t = mid;
        out.pose = pose;
        return;
    }
    // The steps ran out: the last pose known to be apart, which is a conservative stop and says so.
    out.hit = true;
    out.t = lo;
    out.pose = loPose;
    out.converged = false;
}

// Conservative advancement of one pair. `oracle(delta, margin)` answers a Pose for the cast shape translated by `delta`, asked with `margin`:
// the travel that is left plus the tolerance. A hit is at most `maxFraction`.
//
// `startT` is where the advance begins: 0 for a sweep, and for the terrain's resumed pairs (sweepFeatureTriangle) the fraction its caller has
// moved to, a pose the pair has no safe pose before.
template <typename Oracle>
Outcome advance(const glm::vec3& motion, float length, float tolerance, float maxFraction, Oracle&& oracle, float startT = 0.0f) {
    Outcome out;
    const glm::vec3 direction = motion / length;
    float t = startT;
    float safeT = startT;
    Pose safePose;
    bool haveSafe = false;
    for (int step = 0; step < kMaxIterations; ++step) {
        ++out.iterations;
        const Pose pose = oracle(motion * t, (maxFraction - t) * length + tolerance);
        if (!pose.found || !std::isfinite(pose.gap)) return out;   // further apart than the travel left (or not a number): a miss

        // A pose deeper than the tolerance after an advance is an overshoot, possible only where the oracle overestimated the distance.
        if (pose.gap < -tolerance && haveSafe) {
            bisectBack(out, motion, length, tolerance, maxFraction, oracle, safeT, safePose, t, pose);
            return out;
        }

        const float approach = glm::dot(direction, pose.normal);
        if (!(approach > kGrazingCos)) return out;   // sliding along it, or leaving it: this axis says the pair never meets
        if (pose.gap <= tolerance) {
            out.hit = true;
            out.t = t;
            out.pose = pose;
            return out;
        }

        // Apart: the support point along the normal has to travel `gap` before they can touch, at `approach * length` a unit of fraction.
        float next = t + pose.gap / (approach * length);
        if (!std::isfinite(next)) return out;
        safeT = t;
        safePose = pose;
        haveSafe = true;
        if (!(next < maxFraction)) {
            if (t >= maxFraction) return out;   // the pose at the very end of the motion was asked, and is apart
            next = maxFraction;
        }
        t = next;
    }
    // The iterations ran out: stop at the last pose known to be apart (conservative, and it says so).
    if (haveSafe) {
        out.hit = true;
        out.t = safeT;
        out.pose = safePose;
        out.converged = false;
    }
    return out;
}

// ---- A segment against a convex solid, exactly -----------------------------------------------------------------

// The nearest point of a convex solid to `point`: a box or a hull piece.
struct Nearest {
    glm::vec3 point{0.0f};
    bool inside{false};                      // the point is on the solid or inside it
    glm::vec3 exitDirection{0.0f, 1.0f, 0.0f};   // inside only: the unit direction in which the point is nearest to leaving
    float exitDepth{0.0f};                       // inside only: how far it is from leaving that way
};

Nearest nearestOnObb(const CollisionSAT::Obb& box, const glm::vec3& p) {
    const glm::vec3 relative = p - box.centre;
    const glm::vec3 local(glm::dot(relative, box.axes[0]), glm::dot(relative, box.axes[1]), glm::dot(relative, box.axes[2]));
    const glm::vec3 clamped = glm::clamp(local, -box.halfExtent, box.halfExtent);
    Nearest nearest;
    nearest.point = box.centre + box.axes * clamped;
    nearest.inside = local == clamped;
    if (nearest.inside) {
        // The face it is nearest to leaving through, as CollideSphereObb picks it.
        const glm::vec3 toFace = box.halfExtent - glm::abs(local);
        int axis = 0;
        if (toFace.y < toFace[axis]) axis = 1;
        if (toFace.z < toFace[axis]) axis = 2;
        nearest.exitDirection = box.axes[axis] * (local[axis] < 0.0f ? -1.0f : 1.0f);
        nearest.exitDepth = toFace[axis];
    }
    return nearest;
}

Nearest nearestOnHull(const CollisionHull::Instance& piece, const glm::vec3& p) {
    Nearest nearest;
    bool inside = false;
    nearest.point = CollisionHull::ClosestPointOnHull(piece, p, inside);
    nearest.inside = inside;
    if (inside) {
        const glm::vec3 out = nearest.point - p;
        const float depth = glm::length(out);
        nearest.exitDepth = depth;
        nearest.exitDirection = depth > 1.0e-9f ? out / depth : glm::vec3(0.0f, 1.0f, 0.0f);
    }
    return nearest;
}

// The point of segment [a, b] nearest a convex solid, found by golden-section search of the distance along the segment (a convex function of
// the parameter: the distance between a convex set and a point that moves in a straight line), the final interval a few millionths of the segment
// long. `closest(point)` is the solid's nearest-point function. Exact where the solver's alternating projection is not, and as cheap as thirty-odd
// calls of it.
struct SegmentNearest {
    glm::vec3 onSegment{0.0f};
    Nearest onSolid;
    float distance{0.0f};   // zero when the point is inside
};

template <typename ClosestFn>
SegmentNearest nearestOnSegment(const glm::vec3& a, const glm::vec3& b, ClosestFn&& closest) {
    const glm::vec3 along = b - a;
    const auto evaluate = [&](float s) {
        SegmentNearest result;
        result.onSegment = a + along * s;
        result.onSolid = closest(result.onSegment);
        result.distance = result.onSolid.inside ? 0.0f : glm::length(result.onSegment - result.onSolid.point);
        return result;
    };
    if (!(glm::dot(along, along) > 0.0f)) return evaluate(0.0f);   // a sphere: one point

    constexpr float kGolden = 0.6180339887f;   // (sqrt 5 - 1) / 2
    float lo = 0.0f;
    float hi = 1.0f;
    float x1 = hi - kGolden * (hi - lo);
    float x2 = lo + kGolden * (hi - lo);
    SegmentNearest f1 = evaluate(x1);
    SegmentNearest f2 = evaluate(x2);
    for (int i = 0; i < 32; ++i) {
        if (f1.distance <= f2.distance) {
            hi = x2;
            x2 = x1;
            f2 = f1;
            x1 = hi - kGolden * (hi - lo);
            f1 = evaluate(x1);
        } else {
            lo = x1;
            x1 = x2;
            f1 = f2;
            x2 = lo + kGolden * (hi - lo);
            f2 = evaluate(x2);
        }
    }
    // The minimum can be at an end of the segment, which the search only approaches: the ends and the middle compete with what it found.
    SegmentNearest best = f1.distance <= f2.distance ? f1 : f2;
    for (const float s : {0.0f, 1.0f}) {
        const SegmentNearest end = evaluate(s);
        if (end.distance < best.distance) best = end;
    }

    // Polish: where the distance is the same along a stretch of the segment (a capsule lying along a face) the search stops anywhere on it, and a
    // float cannot tell the points apart to a millimetre, so the normal it implies leans by that much. Projecting the solid's nearest point back onto
    // the segment (which never makes them further apart) lands on the end of the stretch and the normal is the face's, exactly.
    for (int pass = 0; pass < 4 && !best.onSolid.inside; ++pass) {
        const float s = std::min(std::max(glm::dot(best.onSolid.point - a, along) / glm::dot(along, along), 0.0f), 1.0f);
        const SegmentNearest next = evaluate(s);
        if (!(next.distance <= best.distance)) break;
        best = next;
    }
    return best;
}

// The point of the solid's SURFACE nearest `p`: the nearest point when `p` is outside, the point of the way out when it is inside.
glm::vec3 surfacePointNear(const Nearest& nearest, const glm::vec3& p) {
    return nearest.inside ? p + nearest.exitDirection * nearest.exitDepth : nearest.point;
}

// A segment with a radius (the cast shape, or a capsule target) against a convex solid: the pose, from the segment's shape toward the solid. The
// gap is the distance between the nearest points less the radius, and where the segment passes through the solid, minus the radius and the
// depth of the way out.
template <typename ClosestFn>
Pose segmentSolidPose(const glm::vec3& a, const glm::vec3& b, float radius, float margin, ClosestFn&& closest) {
    Pose pose;
    const SegmentNearest nearest = nearestOnSegment(a, b, closest);
    pose.found = true;
    if (nearest.onSolid.inside) {
        pose.gap = -(radius + nearest.onSolid.exitDepth);
        // The segment has to leave the way the solid's nearest face is: the solid is the other way from that.
        pose.normal = -nearest.onSolid.exitDirection;
        pose.contact = nearest.onSegment + nearest.onSolid.exitDirection * nearest.onSolid.exitDepth;
        pose.hasContact = true;
        return pose;
    }
    const float gap = nearest.distance - radius;
    if (gap > margin) {
        pose.found = false;
        return pose;
    }
    pose.gap = gap;
    pose.normal = nearest.distance > 1.0e-9f ? (nearest.onSolid.point - nearest.onSegment) / nearest.distance : glm::vec3(0.0f, 1.0f, 0.0f);
    pose.contact = nearest.onSolid.point;
    pose.hasContact = true;
    return pose;
}

} // namespace

float Tolerance(float largestCoordinate) {
    return std::max(kToleranceFloor, 16.0f * FLT_EPSILON * largestCoordinate);
}

glm::vec3 UnitNormal(const glm::vec3& normal) {
    const float lengthSquared = glm::dot(normal, normal);
    if (std::fabs(lengthSquared - 1.0f) <= 1.0e-5f) return normal;
    if (std::isfinite(lengthSquared) && lengthSquared > 1.0e-12f) return normal / std::sqrt(lengthSquared);
    return glm::vec3(0.0f, 1.0f, 0.0f);
}

glm::vec3 SupportPoint(const Caster& caster, const glm::vec3& delta, const glm::vec3& normal, float tolerance) {
    // The support point of the shape along -normal (toward the target), the centroid of the set of points that tie for it within the tolerance.
    if (!caster.box) {
        const glm::vec3 a = caster.endA + delta;
        const glm::vec3 b = caster.endB + delta;
        const float da = glm::dot(a, -normal);
        const float db = glm::dot(b, -normal);
        const glm::vec3 base = std::fabs(da - db) <= tolerance ? (a + b) * 0.5f : (da > db ? a : b);
        return base - normal * caster.radius;
    }
    glm::vec3 corners[8];
    float best = -FLT_MAX;
    for (int corner = 0; corner < 8; ++corner) {
        corners[corner] = caster.obb.centre + delta +
                          caster.obb.axes[0] * ((corner & 1) ? caster.obb.halfExtent.x : -caster.obb.halfExtent.x) +
                          caster.obb.axes[1] * ((corner & 2) ? caster.obb.halfExtent.y : -caster.obb.halfExtent.y) +
                          caster.obb.axes[2] * ((corner & 4) ? caster.obb.halfExtent.z : -caster.obb.halfExtent.z);
        best = std::max(best, glm::dot(corners[corner], -normal));
    }
    glm::vec3 support(0.0f);
    int count = 0;
    for (int corner = 0; corner < 8; ++corner) {
        if (glm::dot(corners[corner], -normal) >= best - tolerance) {
            support += corners[corner];
            ++count;
        }
    }
    return support / static_cast<float>(count);
}

glm::vec3 ContactPoint(const Caster& caster, const glm::vec3& delta, const glm::vec3& normal, float gap, float tolerance) {
    // From the shape's surface, along the way to the target, by the gap: onto the target's.
    return SupportPoint(caster, delta, normal, tolerance) - normal * gap;
}

namespace {

Result assemble(const Outcome& outcome, const Caster& caster, const glm::vec3& motion, float tolerance) {
    Result result;
    result.iterations = static_cast<uint8_t>(std::min(outcome.iterations, 255));
    result.bisections = static_cast<uint8_t>(std::min(outcome.bisections, 255));
    result.converged = outcome.converged;
    if (!outcome.hit) return result;
    result.hit = true;
    result.t = outcome.t;
    result.normal = -outcome.pose.normal;
    result.gap = outcome.pose.gap;
    // The nearest point the oracle itself found, where it found one; otherwise the support point of the shape moved onto the target (a face or an edge).
    result.point = outcome.pose.hasContact ? outcome.pose.contact : ContactPoint(caster, motion * outcome.t, result.normal, result.gap, tolerance);
    return result;
}

} // namespace

// ---- Against an oriented box ----------------------------------------------------------------------------------

Result SweepObb(const Caster& caster, const glm::vec3& motion, const CollisionSAT::Obb& target, float tolerance, float maxFraction) {
    const float length = glm::length(motion);
    const auto oracle = [&](const glm::vec3& delta, float margin) {
        if (caster.box) {
            Pose pose;
            CollisionSAT::Obb moved = caster.obb;
            moved.centre += delta;
            // The winning axis' overlap as measured, which is a separation (and a valid axis) where it is negative: points[0].penetration is the
            // deepest CLIPPED contact for an overlapping pair and is not.
            const CollisionSAT::Manifold manifold = CollisionSAT::CollideObbObb(moved, target, margin);
            if (!manifold.colliding) return pose;
            pose.found = true;
            pose.normal = manifold.normal;
            pose.gap = -manifold.axisOverlap;
            return pose;
        }
        return segmentSolidPose(caster.endA + delta, caster.endB + delta, caster.radius, margin,
                                [&](const glm::vec3& p) { return nearestOnObb(target, p); });
    };
    Outcome outcome = advance(motion, length, tolerance, maxFraction, oracle);
    if (outcome.hit && caster.box) {
        // The SAT answer has no contact of its own: the point of the target's surface nearest the support of the box (the centroid of the face or edge
        // that ties), which for a face on a face is the face's foot and for an edge across an edge is on the target, not on the caster's edge.
        const glm::vec3 support = SupportPoint(caster, motion * outcome.t, -outcome.pose.normal, tolerance);
        outcome.pose.contact = surfacePointNear(nearestOnObb(target, support), support);
        outcome.pose.hasContact = true;
    }
    return assemble(outcome, caster, motion, tolerance);
}

// ---- Against a sphere or a capsule --------------------------------------------------------------------------

Result SweepRound(const Caster& caster, const glm::vec3& motion, const glm::vec3& a, const glm::vec3& b, float radius, float tolerance,
                  float maxFraction) {
    const float length = glm::length(motion);
    const auto oracle = [&](const glm::vec3& delta, float margin) {
        if (caster.box) {
            // The target's segment against the box that moves: the segment's pose is toward the box, so the normal from the box to the target is the
            // other way.
            CollisionSAT::Obb moved = caster.obb;
            moved.centre += delta;
            Pose pose = segmentSolidPose(a, b, radius, margin, [&](const glm::vec3& p) { return nearestOnObb(moved, p); });
            if (pose.found) {
                // The contact the oracle found is on the box (the cast shape); the target is the capsule, whose surface is a radius from its segment toward
                // the box. The segment's own nearest point is the box's minus the normal times the distance, but the pose carries only the box's
                // point and the gap: the capsule's surface point is the box's point moved along the normal (to the box) by the gap.
                pose.contact = pose.contact - pose.normal * pose.gap;
                pose.normal = -pose.normal;
            }
            return pose;
        }
        Pose pose;
        glm::vec3 normal(0.0f, 1.0f, 0.0f);
        float penetration = 0.0f;
        glm::vec3 point(0.0f);
        if (!CollisionSAT::CollideCapsuleCapsule(caster.endA + delta, caster.endB + delta, caster.radius, a, b, radius, normal, penetration,
                                                 point, margin)) {
            return pose;
        }
        pose.found = true;
        pose.normal = normal;   // from the first (the cast shape) toward the second
        pose.gap = -penetration;
        // CollideCapsuleCapsule's point is midway between the two surfaces along the normal: the target's near surface is half the penetration back toward the shape.
        pose.contact = point - normal * (penetration * 0.5f);
        pose.hasContact = true;
        return pose;
    };
    return assemble(advance(motion, length, tolerance, maxFraction, oracle), caster, motion, tolerance);
}

// ---- Against one convex piece of a hull ---------------------------------------------------------------------

Result SweepHullPiece(const Caster& caster, const glm::vec3& motion, const CollisionHull::Instance& piece, float tolerance, float maxFraction) {
    const float length = glm::length(motion);
    const auto oracle = [&](const glm::vec3& delta, float margin) {
        if (caster.box) {
            Pose pose;
            CollisionSAT::Obb moved = caster.obb;
            moved.centre += delta;
            const CollisionHull::Instance placed = CollisionHull::InstanceFromObb(moved);
            if (!placed.hull) return pose;   // a box too thin to place as a hull
            const CollisionSAT::Manifold manifold = CollisionHull::CollideHullHull(placed, piece, margin, false);
            if (!manifold.colliding) return pose;
            pose.found = true;
            pose.normal = manifold.normal;
            pose.gap = -manifold.axisOverlap;
            return pose;
        }
        return segmentSolidPose(caster.endA + delta, caster.endB + delta, caster.radius, margin,
                                [&](const glm::vec3& p) { return nearestOnHull(piece, p); });
    };
    Outcome outcome = advance(motion, length, tolerance, maxFraction, oracle);
    if (outcome.hit && caster.box) {
        const glm::vec3 support = SupportPoint(caster, motion * outcome.t, -outcome.pose.normal, tolerance);
        outcome.pose.contact = surfacePointNear(nearestOnHull(piece, support), support);
        outcome.pose.hasContact = true;
    }
    return assemble(outcome, caster, motion, tolerance);
}

// ---- An oracle of the caller's own -------------------------------------------------------------------------

Result SweepOracle(const Caster& caster, const glm::vec3& motion, OracleFunction oracle, void* user, float tolerance, float maxFraction) {
    const float length = glm::length(motion);
    const auto wrapped = [&](const glm::vec3& delta, float margin) {
        Pose pose;
        const OraclePose answer = oracle(user, delta, margin);
        pose.found = answer.found;
        pose.normal = answer.normal;
        pose.gap = answer.gap;
        return pose;
    };
    return assemble(advance(motion, length, tolerance, maxFraction, wrapped), caster, motion, tolerance);
}

// ---- Terrain, in the solver's model --------------------------------------------------------------------------

namespace {

struct Feature {
    glm::vec3 point{0.0f};
    float radius{0.0f};
};

// How many times one (feature, triangle) pair may have its first contact dropped by the face-over-edge rule and be resumed before it is given up. Each
// resume lands the feature's foot on the triangle (or on the line it is moving along), so two or three is what a real crease takes; this is the net.
constexpr int kMaxEdgeResumes = 16;

// One feature (a point and a radius) against one triangle, from its front. `dropped(point)` says whether an EDGE or VERTEX contact of this feature at
// `point` is one the solver would not keep, because the feature has a face contact on some triangle there (CollectSphere's rule, per query point).
//
// A pair whose contact is dropped is not over: the rule says only that the edge is not what the solver feels while the shape rests on a face, and the
// shape goes on moving. Its next contact is the triangle's own FACE, which begins when the feature's foot (the point moved along the normal onto the
// triangle's plane) enters the triangle, so the sweep resumes from the fraction at which the foot, moving in the plane toward the point the edge contact
// had found, has covered its distance to it. That step cannot skip a face contact (the foot cannot enter the triangle sooner than it covers the distance to
// the nearest point of it, at most as fast as the motion's component in the plane), and it cannot stall, because it is at least a tolerance. A foot that
// is not approaching the triangle in the plane (a seam beside the shape's path) ends the pair: its edge is there for as long as the face it is dropped
// for, and nothing else of it will be met.
template <typename Dropped>
Outcome sweepFeatureTriangle(const Feature& feature, const glm::vec3& motion, float length, float tolerance, float maxFraction,
                             const glm::vec3* triangle, const glm::vec3& normal, Dropped&& dropped) {
    const auto oracle = [&](const glm::vec3& delta, float margin) {
        Pose pose;
        const glm::vec3 point = feature.point + delta;
        const glm::vec3 closest = CollisionSAT::ClosestPointOnTriangle(triangle[0], triangle[1], triangle[2], point);
        const glm::vec3 offset = point - closest;
        const float distanceSquared = glm::dot(offset, offset);
        const float distance = std::sqrt(distanceSquared);
        const float gap = distance - feature.radius;
        if (gap > margin) return pose;
        pose.found = true;
        pose.gap = gap;
        pose.contact = closest;
        // From the shape toward the surface (the solver's contact normal points the other way, from the surface toward the shape). A feature within the
        // tolerance of the triangle has no direction to it that rounding has not chosen: a point of no radius that lands on a face has advanced its whole
        // gap, and what is left is an offset of a few ulps of the coordinates, which can point anywhere and fail the approach test as a graze. There the
        // triangle's own normal is the direction (the solver's is the same below a micrometre, Heightfield.cpp; the tolerance is how far this sweep's
        // own positions can be trusted), and a point that close to the triangle is on its face for the purposes of the face-over-edge rule.
        const bool onSurface = distance <= tolerance;
        pose.normal = !onSurface ? -(offset / distance) : -normal;
        const float along = glm::dot(offset, normal);
        pose.front = along > 0.0f || distanceSquared <= kEpsilon;
        pose.face = onSurface || along * along >= distanceSquared * (1.0f - 1.0e-4f);
        return pose;
    };
    const glm::vec3 direction = motion / length;
    int iterations = 0;
    int bisections = 0;
    float from = 0.0f;
    for (int attempt = 0; attempt < kMaxEdgeResumes; ++attempt) {
        Outcome outcome = advance(motion, length, tolerance, maxFraction, oracle, from);
        iterations += outcome.iterations;
        bisections += outcome.bisections;
        outcome.iterations = iterations;
        outcome.bisections = bisections;
        // Behind a triangle is the inside of the solid, which the solver answers another way (and a cast reports as an initial overlap): a back contact
        // is no hit.
        if (!outcome.hit || !outcome.pose.front) {
            outcome.hit = false;
            return outcome;
        }
        const glm::vec3 point = feature.point + motion * outcome.t;
        if (outcome.pose.face || !dropped(point)) return outcome;

        // Dropped: resume where the foot reaches the triangle.
        const float along = glm::dot(point - outcome.pose.contact, normal);
        const glm::vec3 toTriangle = outcome.pose.contact - (point - normal * along);   // in the triangle's plane, from the foot to the edge's point
        const float inPlane = glm::length(toTriangle);
        outcome.hit = false;
        if (!(inPlane > 0.0f) || !(outcome.t < maxFraction)) return outcome;
        const float approach = glm::dot(direction, toTriangle / inPlane);
        if (!(approach > kGrazingCos)) return outcome;
        const float next = std::min(outcome.t + std::max(inPlane, tolerance) / (approach * length), maxFraction);
        if (!(next > outcome.t)) return outcome;
        from = next;
    }
    Outcome none;
    none.iterations = iterations;
    none.bisections = bisections;
    return none;
}

// A surface vertex against the box that moves: the dual half of the solver's CollideObb. The vertex touches the box when it is on it or inside it.
Outcome sweepVertexBox(const CollisionSAT::Obb& box, const glm::vec3& vertex, const glm::vec3& motion, float length, float tolerance,
                       float maxFraction) {
    const glm::mat3 intoBox = glm::transpose(box.axes);
    const auto oracle = [&](const glm::vec3& delta, float margin) {
        Pose pose;
        const glm::vec3 local = intoBox * (vertex - (box.centre + delta));
        const glm::vec3 clamped = glm::clamp(local, -box.halfExtent, box.halfExtent);
        const glm::vec3 outside = local - clamped;
        const float distanceSquared = glm::dot(outside, outside);
        pose.contact = vertex;
        if (distanceSquared > 0.0f) {
            const float distance = std::sqrt(distanceSquared);
            if (distance > margin) return pose;
            pose.found = true;
            pose.gap = distance;
            // From the box toward the vertex.
            pose.normal = box.axes * (outside / distance);
            return pose;
        }
        // On the box or inside it: the face the vertex is nearest to leaving through, as the solver's contact has it (the vertex leaves along
        // sign(local), so that face is on the vertex's side of the box).
        const glm::vec3 remaining = box.halfExtent - glm::abs(local);
        int axis = 0;
        if (remaining.y < remaining[axis]) axis = 1;
        if (remaining.z < remaining[axis]) axis = 2;
        pose.found = true;
        pose.gap = -remaining[axis];
        pose.normal = box.axes[axis] * (local[axis] < 0.0f ? -1.0f : 1.0f);
        return pose;
    };
    return advance(motion, length, tolerance, maxFraction, oracle);
}

} // namespace

Result SweepTerrain(const Caster& caster, const glm::vec3& motion, const Heightfield& field, float tolerance, float maxFraction) {
    Result none;
    if (!field.valid()) return none;
    const float length = glm::length(motion);

    // The features the solver collides: a sphere is its centre; a capsule is its two end spheres (and one when the ends are the same place, as
    // CollideCapsule collects it once); a box is its eight corners as spheres of no radius, in CollideObb's order.
    Feature features[8];
    int featureCount = 0;
    if (caster.box) {
        for (int corner = 0; corner < 8; ++corner) {
            features[featureCount].point = caster.obb.centre +
                                           caster.obb.axes[0] * ((corner & 1) ? caster.obb.halfExtent.x : -caster.obb.halfExtent.x) +
                                           caster.obb.axes[1] * ((corner & 2) ? caster.obb.halfExtent.y : -caster.obb.halfExtent.y) +
                                           caster.obb.axes[2] * ((corner & 4) ? caster.obb.halfExtent.z : -caster.obb.halfExtent.z);
            features[featureCount].radius = 0.0f;
            ++featureCount;
        }
    } else {
        features[featureCount++] = {caster.endA, caster.radius};
        const glm::vec3 along = caster.endB - caster.endA;
        if (glm::dot(along, along) > kEpsilon) features[featureCount++] = {caster.endB, caster.radius};
    }

    // The region of the grid the motion can reach: every feature's path, grown by its radius and a margin.
    const float grow = tolerance * 4.0f;
    glm::vec3 low(FLT_MAX);
    glm::vec3 high(-FLT_MAX);
    for (int i = 0; i < featureCount; ++i) {
        const glm::vec3 end = features[i].point + motion * maxFraction;
        low = glm::min(low, glm::min(features[i].point, end) - glm::vec3(features[i].radius + grow));
        high = glm::max(high, glm::max(features[i].point, end) + glm::vec3(features[i].radius + grow));
    }

    // Each (feature, triangle) and (vertex, box) pair is a target of its own: a farther triangle that faces the motion can be reached first, so the
    // answer is the minimum over all of them, the earlier in the walk on an exact tie.
    Outcome best;
    // An EDGE contact is dropped wherever the same feature has a FACE contact at that pose (CollectSphere's rule, per query point: on flat ground a
    // sphere over one triangle is also within reach of its neighbour's shared edge, whose normal leans sideways out of a surface that is not bent).
    // The rule is applied by each pair as it sweeps (sweepFeatureTriangle): a pair whose first contact is such an edge is not over, and goes on to the
    // face contact it has when the shape's foot is over it, which the solver does feel (a shape resting 5.7 mm into the floor and sliding toward a ramp
    // meets the ramp's edge first, with the floor's face contact there to drop it).
    const auto faceContactAt = [&](const Feature& feature, const glm::vec3& at) {
        const glm::vec3 reach(feature.radius + tolerance * 2.0f);
        bool found = false;
        field.ForEachTriangle(at - reach, at + reach, [&](const glm::vec3* triangle, uint32_t, uint32_t, int) {
            if (found) return;
            glm::vec3 normal = glm::cross(triangle[1] - triangle[0], triangle[2] - triangle[0]);
            const float normalLength = glm::length(normal);
            normal = normalLength > kEpsilon ? normal / normalLength : glm::vec3(0.0f, 1.0f, 0.0f);
            const glm::vec3 offset = at - CollisionSAT::ClosestPointOnTriangle(triangle[0], triangle[1], triangle[2], at);
            const float distanceSquared = glm::dot(offset, offset);
            const float along = glm::dot(offset, normal);
            if (!(along > 0.0f || distanceSquared <= kEpsilon)) return;
            if (std::sqrt(distanceSquared) - feature.radius > tolerance) return;
            if (along * along >= distanceSquared * (1.0f - 1.0e-4f)) found = true;
        });
        return found;
    };
    const auto consider = [&](const Outcome& candidate) {
        if (!candidate.hit) return;
        if (!best.hit || candidate.t < best.t) best = candidate;
    };
    // Once something is found, a pair has only to beat it to matter.
    const auto limit = [&]() { return best.hit ? std::min(maxFraction, best.t) : maxFraction; };

    // A feature that STARTS behind the surface, within the slab, is in the solver's first branch ("inside the solid", CollectSphere): answered first and alone,
    // by a contact straight up through the top, with the depth the feature is under it. No triangle sees it from the front, so the pairs below cannot hit it,
    // and it is the ordinary state of a shape at rest: the solver settles a body 5.7 mm into the ground, and a box's corners and a thin capsule's ends are
    // points of (almost) no radius, so they are under the surface by all of it. A cast INTO the ground from there hits at fraction 0 (the contract of a shape
    // within the resting band); one along it or away from it does not, as for a shape on top of the surface. Only the start is answered: a feature that
    // enters the ground's column in the middle of the motion (a shape sunk into the ground and sliding into a ramp) is not swept (ARCHITECTURE.md 7l).
    {
        const glm::vec3 direction = motion / length;
        for (int i = 0; i < featureCount; ++i) {
            const glm::vec3 where = features[i].point;
            float surface = 0.0f;
            if (!field.HeightAt(where.x, where.z, surface)) continue;
            const float below = surface - where.y;
            if (!(below > 0.0f && below <= field.thickness())) continue;
            glm::vec3 corners[3];
            glm::vec3 up(0.0f, 1.0f, 0.0f);
            if (!field.TriangleAt(where.x, where.z, corners, up)) continue;
            if (!(glm::dot(direction, -up) > kGrazingCos)) continue;
            Outcome inside;
            inside.hit = true;
            inside.t = 0.0f;
            inside.iterations = 1;
            inside.pose.gap = -(features[i].radius + below * up.y);
            inside.pose.normal = -up;
            inside.pose.contact = glm::vec3(where.x, surface, where.z);
            inside.pose.face = true;   // (found and front are not read once the pair is chosen; front is true by default)
            consider(inside);
        }
    }

    field.ForEachTriangle(low, high, [&](const glm::vec3* triangle, uint32_t, uint32_t, int) {
        glm::vec3 normal = glm::cross(triangle[1] - triangle[0], triangle[2] - triangle[0]);
        const float normalLength = glm::length(normal);
        normal = normalLength > kEpsilon ? normal / normalLength : glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::vec3 triLow = glm::min(triangle[0], glm::min(triangle[1], triangle[2]));
        const glm::vec3 triHigh = glm::max(triangle[0], glm::max(triangle[1], triangle[2]));
        for (int i = 0; i < featureCount; ++i) {
            // A feature's own swept box against the triangle's: most pairs in the cell range are nowhere near.
            const glm::vec3 end = features[i].point + motion * maxFraction;
            const glm::vec3 reach(features[i].radius + grow);
            const glm::vec3 fLow = glm::min(features[i].point, end) - reach;
            const glm::vec3 fHigh = glm::max(features[i].point, end) + reach;
            if (!(fHigh.x >= triLow.x && triHigh.x >= fLow.x && fHigh.y >= triLow.y && triHigh.y >= fLow.y && fHigh.z >= triLow.z &&
                  triHigh.z >= fLow.z)) {
                continue;
            }
            const Feature& feature = features[i];
            consider(sweepFeatureTriangle(feature, motion, length, tolerance, limit(), triangle, normal,
                                          [&](const glm::vec3& at) { return faceContactAt(feature, at); }));
        }
    });

    if (caster.box) {
        // The surface's vertices inside the swept footprint of the box, against the box.
        field.ForEachVertex(low, high, [&](uint32_t, uint32_t, const glm::vec3& vertex) {
            if (!(vertex.y >= low.y && vertex.y <= high.y)) return;
            consider(sweepVertexBox(caster.obb, vertex, motion, length, tolerance, limit()));
        });
    }

    Result result;
    if (!best.hit) return result;
    result.hit = true;
    result.t = best.t;
    result.normal = -best.pose.normal;
    result.gap = best.pose.gap;
    result.point = best.pose.contact;
    result.converged = best.converged;
    result.faceContact = best.pose.face;
    result.iterations = static_cast<uint8_t>(std::min(best.iterations, 255));
    result.bisections = static_cast<uint8_t>(std::min(best.bisections, 255));
    return result;
}

} // namespace Supersonic::ShapeSweep

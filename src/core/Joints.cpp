#include "core/Joints.hpp"
#include "core/DetMath.hpp"

#include <algorithm>
#include <cmath>

namespace Supersonic {
namespace Joints {

namespace {

constexpr float kEpsilon = 1.0e-8f;

// How small a determinant may be, RELATIVE to the matrix it came from, and
// still be the determinant of a matrix that can be inverted.
//
// The effective mass of a joint scales with the inverse masses, so its
// determinant scales with their cube (a 3x3) or their square (a 2x2). An
// absolute floor is therefore a floor on the MASS: kEpsilon alone put it at
// 464 kg for a body hung from the world at its own centre, where the matrix is
// imB down the diagonal and the determinant is imB cubed. Above that the solve
// returned without a word and the joint did nothing - a boulder fell off its
// chain, a vehicle drove off its hinge - while the matrix itself was perfectly
// conditioned. What an inverse cannot survive is a determinant small against
// the entries, which is what this measures; float rounding leaves a genuinely
// singular matrix at about 1e-7 of its scale, and this sits a decade above it.
constexpr float kRelativeEpsilon = 1.0e-6f;

// The inverse mass a body presents along a unit direction: all of it unless a
// position lock takes some axes away. Branched, so an unlocked body sees exactly
// the number it always did - the rule PhysicsSystem's contacts follow.
float linearInverseMass(const Body& body, const glm::vec3& direction) {
    if (!body.hasLinearLock) return body.inverseMass;
    return body.inverseMass * glm::dot(direction * direction, body.linearFactor);
}

// The matrix M for which M * v is cross(r, v).
//
// glm is column-major, so each triple below is a COLUMN. Written out rather
// than assembled from rows, because the transposed version of this is also a
// valid skew matrix - of -r - and the mistake produces a joint that pulls
// almost right and drifts.
glm::mat3 skew(const glm::vec3& r) {
    return glm::mat3( 0.0f,  r.z, -r.y,
                     -r.z,  0.0f,  r.x,
                      r.y, -r.x,  0.0f);
}

// The effective mass of the two anchors moving relative to each other:
// how much relative velocity one unit of impulse buys.
//
// (imA + imB) I - skew(rA) IinvA skew(rA) - skew(rB) IinvB skew(rB).
//
// The two skew terms are what make an off-centre anchor different from a
// central one. Drop them and a joint on the edge of a crate pulls the crate
// bodily without ever turning it, so a door swings by sliding.
glm::mat3 effectiveMass(const Body& a, const Body& b,
                        const glm::vec3& armA, const glm::vec3& armB) {
    const glm::mat3 crossA = skew(armA);
    const glm::mat3 crossB = skew(armB);
    if (!a.hasLinearLock && !b.hasLinearLock) {
        return glm::mat3(a.inverseMass + b.inverseMass) -
               crossA * a.inverseInertia * crossA -
               crossB * b.inverseInertia * crossB;
    }

    // A position lock makes the linear term diagonal rather than a multiple of
    // I: along a locked axis only the other body's mass counts. An axis NEITHER
    // end can move along leaves a row of zeros, which would make the whole
    // matrix uninvertible and drop the joint - a plane-locked pendulum would
    // fall off its pivot. That row's impulse is masked off when it is applied,
    // so any finite diagonal serves; 1 keeps the rest of the constraint intact.
    glm::mat3 mass(0.0f);
    for (int axis = 0; axis < 3; ++axis)
        mass[axis][axis] = a.inverseMass * a.linearFactor[axis] + b.inverseMass * b.linearFactor[axis];
    mass = mass - crossA * a.inverseInertia * crossA - crossB * b.inverseInertia * crossB;
    for (int axis = 0; axis < 3; ++axis) {
        if (mass[0][axis] == 0.0f && mass[1][axis] == 0.0f && mass[2][axis] == 0.0f) mass[axis][axis] = 1.0f;
    }
    return mass;
}

// Velocity of the anchor, which is the body's own velocity plus whatever the
// spin contributes at that distance from the centre.
glm::vec3 anchorVelocity(const Body& body, const glm::vec3& arm) {
    return body.velocity + glm::cross(body.angularVelocity, arm);
}

void applyImpulse(Constraint& joint, Body& a, Body& b,
                  const glm::vec3& armA, const glm::vec3& armB, const glm::vec3& impulse) {
    // Equal and opposite, always. This is the one place linear momentum can be
    // created out of nothing, and a test asserts it is not.
    a.velocity -= impulse * a.inverseMass * a.linearFactor;
    a.angularVelocity -= a.inverseInertia * glm::cross(armA, impulse);
    b.velocity += impulse * b.inverseMass * b.linearFactor;
    b.angularVelocity += b.inverseInertia * glm::cross(armB, impulse);

    joint.appliedLinear += impulse;
}

void applyAngularImpulse(Constraint& joint, Body& a, Body& b, const glm::vec3& impulse) {
    a.angularVelocity -= a.inverseInertia * impulse;
    b.angularVelocity += b.inverseInertia * impulse;
    joint.appliedAngular += impulse;
}

// The hinge-axis constraints - the motor and the stop - both speak in terms of
// "how fast is A turning about the axis RELATIVE to B", so they share one apply
// and one effective mass.
//
// Positive lambda INCREASES that relative speed, which is the opposite sign
// from applyAngularImpulse's convention, and that is exactly why this exists:
// writing it inline twice is two chances to get the sign backwards, and a
// backwards motor drives the door shut.
void applyAxisImpulse(Constraint& joint, Body& a, Body& b,
                      const glm::vec3& axis, float lambda) {
    const glm::vec3 impulse = axis * lambda;
    a.angularVelocity += a.inverseInertia * impulse;
    b.angularVelocity -= b.inverseInertia * impulse;
    joint.appliedAngular += impulse;
}

float axisMass(const Body& a, const Body& b, const glm::vec3& axis) {
    const glm::mat3 inertia = a.inverseInertia + b.inverseInertia;
    return glm::dot(axis, inertia * axis);
}

float axisSpeed(const Body& a, const Body& b, const glm::vec3& axis) {
    return glm::dot(a.angularVelocity - b.angularVelocity, axis);
}

// Whether a 3x3 effective mass can be inverted at all.
//
// It cannot when neither body can move - two static bodies bolted together,
// which is a joint an author is entitled to build and which must cost nothing
// rather than produce a matrix of infinities that then flows into a velocity.
//
// The absolute test first, and the relative one only when it fails, so every
// joint that solved before this had two tests solves through the same branch
// with the same bits; the relative test only ever admits more.
bool invertible(const glm::mat3& matrix) {
    const float determinant = std::fabs(glm::determinant(matrix));
    if (determinant > kEpsilon) return true;
    float scale = 0.0f;
    for (int column = 0; column < 3; ++column) {
        for (int row = 0; row < 3; ++row) {
            scale = std::max(scale, std::fabs(matrix[column][row]));
        }
    }
    return determinant > scale * scale * scale * kRelativeEpsilon;
}

// The same, for a 2x2 whose determinant the caller has already worked out.
bool invertible2(const glm::mat2& matrix, float determinant) {
    const float magnitude = std::fabs(determinant);
    // `>=`: the test this replaced skipped on `< kEpsilon`, so a determinant of
    // exactly kEpsilon solved, and still does. (The 3x3 above it skipped on
    // `<=` and keeps that boundary.)
    if (magnitude >= kEpsilon) return true;
    const float scale = std::max(std::max(std::fabs(matrix[0][0]), std::fabs(matrix[0][1])),
                                 std::max(std::fabs(matrix[1][0]), std::fabs(matrix[1][1])));
    return magnitude > scale * scale * kRelativeEpsilon;
}

void perpendicularBasis(const glm::vec3& axis, glm::vec3& outFirst, glm::vec3& outSecond) {
    outFirst = PerpendicularTo(axis);
    outSecond = glm::cross(axis, outFirst);
}

void solvePointVelocity(Constraint& joint, Body& a, Body& b) {
    const glm::mat3 mass = effectiveMass(a, b, joint.armA, joint.armB);
    if (!invertible(mass)) return;

    const glm::vec3 relative = anchorVelocity(b, joint.armB) - anchorVelocity(a, joint.armA);

    // No bias term. The position error is taken out by moving the bodies, the
    // way a contact's is - see SolvePosition - so all this has to do is stop
    // the anchors moving relative to each other.
    const glm::vec3 impulse = glm::inverse(mass) * -relative;

    joint.linearImpulse += impulse;
    applyImpulse(joint, a, b, joint.armA, joint.armB, impulse);
}

void solveDistanceVelocity(Constraint& joint, Body& a, Body& b) {
    const glm::vec3 separation = Separation(joint, a, b);
    const float length = glm::length(separation);
    // Coincident anchors have no direction to constrain along, and normalising
    // them is a NaN that spreads into the velocity and never comes out.
    if (length < kEpsilon) return;

    const glm::vec3 direction = separation / length;

    // A slack rope constrains nothing. Checked on the CURRENT separation rather
    // than once per step, because an earlier iteration may have pulled the
    // bodies together far enough that there is no longer anything to hold.
    if (joint.rope && length < joint.distance) return;

    const glm::vec3 angularA = glm::cross(joint.armA, direction);
    const glm::vec3 angularB = glm::cross(joint.armB, direction);
    const float mass = linearInverseMass(a, direction) + linearInverseMass(b, direction) +
                       glm::dot(angularA, a.inverseInertia * angularA) +
                       glm::dot(angularB, b.inverseInertia * angularB);
    if (mass < kEpsilon) return;

    const glm::vec3 relative = anchorVelocity(b, joint.armB) - anchorVelocity(a, joint.armA);
    float lambda = -glm::dot(relative, direction) / mass;

    if (joint.rope) {
        // Clamp the ACCUMULATED impulse, not this pass's change: a rope may
        // only pull, so the total has to stay non-positive, and a pass is
        // allowed to push as long as it is undoing an earlier over-pull.
        const float previous = joint.scalarImpulse;
        joint.scalarImpulse = std::min(previous + lambda, 0.0f);
        lambda = joint.scalarImpulse - previous;
    } else {
        joint.scalarImpulse += lambda;
    }

    applyImpulse(joint, a, b, joint.armA, joint.armB, direction * lambda);
}

void solveAxisVelocity(Constraint& joint, Body& a, Body& b) {
    glm::vec3 first(0.0f);
    glm::vec3 second(0.0f);
    perpendicularBasis(joint.axisA, first, second);

    // The rate of change of axisB . first is (wB - wA) . (axisB x first), so
    // those cross products ARE the Jacobian rows. Using `first` and `second`
    // directly is the usual shortcut and is only correct while the two axes
    // already agree, which is exactly when the constraint has nothing to do.
    const glm::vec3 rowFirst = glm::cross(joint.axisB, first);
    const glm::vec3 rowSecond = glm::cross(joint.axisB, second);

    const glm::mat3 inertia = a.inverseInertia + b.inverseInertia;
    const glm::vec3 inertiaFirst = inertia * rowFirst;
    const glm::vec3 inertiaSecond = inertia * rowSecond;

    const glm::mat2 mass(glm::dot(rowFirst, inertiaFirst), glm::dot(rowSecond, inertiaFirst),
                         glm::dot(rowFirst, inertiaSecond), glm::dot(rowSecond, inertiaSecond));
    const float determinant = mass[0][0] * mass[1][1] - mass[0][1] * mass[1][0];
    // Neither body can turn, so there is no misalignment anything could fix.
    if (!invertible2(mass, determinant)) return;

    const glm::vec3 relative = b.angularVelocity - a.angularVelocity;

    // The misalignment itself, fed in as a velocity the solver should reach.
    // Without it the constraint only stops the axes drifting FURTHER apart and
    // never brings them back, so a hinge knocked out of true stays that way.
    const glm::vec2 error(glm::dot(joint.axisB, first) * joint.angularBias,
                          glm::dot(joint.axisB, second) * joint.angularBias);

    const glm::vec2 rate(glm::dot(relative, rowFirst), glm::dot(relative, rowSecond));
    const glm::vec2 target = -(rate + error);

    const glm::vec2 lambda((target.x * mass[1][1] - target.y * mass[1][0]) / determinant,
                           (target.y * mass[0][0] - target.x * mass[0][1]) / determinant);

    joint.angularImpulse += lambda;
    applyAngularImpulse(joint, a, b, rowFirst * lambda.x + rowSecond * lambda.y);
}

// All three rotational degrees of freedom, for a weld.
//
// Velocity only: it holds the relative orientation the two bodies had when the
// joint started acting, rather than driving them to one it was told about.
// There is nowhere to store a rest orientation and no way to derive one - and
// holding what they have is what a weld MEANS, since welding two things is not
// supposed to move either of them.
//
// The price, stated: with the relative angular velocity driven to zero every
// step there is no systematic drift, only the float error of the integration,
// which accumulates far too slowly to see. A weld that had to survive being
// left alone for an hour would need its rest orientation stored.
void solveAngularLock(Constraint& joint, Body& a, Body& b) {
    glm::mat3 inertia = a.inverseInertia + b.inverseInertia;
    // A rotation lock leaves rows of zeros: axes neither body may turn about.
    // Inverting the whole would drop the weld. The impulse about a locked axis
    // goes through the locked tensor when it is applied and comes to nothing,
    // so a unit diagonal there keeps the free axes held.
    if (a.hasAngularLock || b.hasAngularLock) {
        for (int axis = 0; axis < 3; ++axis) {
            if (inertia[0][axis] == 0.0f && inertia[1][axis] == 0.0f && inertia[2][axis] == 0.0f)
                inertia[axis][axis] = 1.0f;
        }
    }
    if (!invertible(inertia)) return;

    const glm::vec3 relative = b.angularVelocity - a.angularVelocity;
    const glm::vec3 impulse = glm::inverse(inertia) * -relative;

    joint.lockImpulse += impulse;
    applyAngularImpulse(joint, a, b, impulse);
}

void solveMotor(Constraint& joint, Body& a, Body& b) {
    if (!joint.useMotor) return;

    const float mass = axisMass(a, b, joint.axisA);
    if (mass < kEpsilon) return;

    float lambda = (joint.motorSpeed - axisSpeed(a, b, joint.axisA)) / mass;

    // Clamped against the TOTAL, not this pass's change, and clamped at all
    // because a motor with no cap is infinitely strong: it drives whatever is
    // in the way straight through a wall rather than stalling against it.
    const float previous = joint.motorImpulse;
    joint.motorImpulse =
        std::clamp(previous + lambda, -joint.maxMotorImpulse, joint.maxMotorImpulse);
    lambda = joint.motorImpulse - previous;

    applyAxisImpulse(joint, a, b, joint.axisA, lambda);
}

// A soft constraint pulling the hinge toward springRestAngle.
//
// The arithmetic is the standard soft-constraint form and every term earns its
// place:
//
//   lambda = -massScale * (Cdot + C * biasRate) / K  -  impulseScale * Lambda
//
// where K is the inverse effective mass this file calls `mass`, C is the angle
// error and Cdot the relative speed about the axis. The last term is the one
// that makes it a spring rather than an energy source: it bleeds the ACCUMULATED
// impulse, so the constraint relaxes instead of insisting, and the softer it is
// the more it relaxes.
//
// With the scales at their rigid defaults - biasRate 0, massScale 1,
// impulseScale 0 - this is exactly `-Cdot / mass`, the same expression
// solveMotor uses against a zero target. That is not a coincidence to be
// admired, it is the reason a joint with no spring takes the identical float
// path it took before any of this existed.
void solveSpring(Constraint& joint, Body& a, Body& b) {
    if (!joint.useSpring) return;

    const float mass = axisMass(a, b, joint.axisA);
    if (mass < kEpsilon) return;

    const float error = HingeAngle(joint) - joint.springRestAngle;
    const float rate = axisSpeed(a, b, joint.axisA);

    // No clamp. A spring is not a motor: its strength is what the frequency
    // says, and capping it would make the authored frequency a lie at exactly
    // the amplitudes where somebody would notice.
    const float lambda =
        -joint.springMassScale * (rate + error * joint.springBiasRate) / mass -
        joint.springImpulseScale * joint.springImpulse;

    joint.springImpulse += lambda;
    applyAxisImpulse(joint, a, b, joint.axisA, lambda);
}

// The hinge angle on the turn of the circle that holds the limits.
//
// HingeAngle is an atan2, so it reads in (-pi, pi] and can never read past +pi. A stop can sit past it: a limit is stated as a range of angles,
// and a game that authors "so far each way from where the hinge rests" gets a window that runs over pi when the hinge rests near it (Magic
// Portals' 2-31 seesaw rests at 2.7576 and runs 1.6251 to 3.1958, its upper stop 0.054 past pi). A body that turned a hair past pi then read
// about -3.1, which is 4.7 radians BELOW the window's lower stop, and the position pass turned it 270 degrees in one step to put it back,
// onto the far stop: the stop it had just reached could never hold it.
//
// So the reading is moved by whole turns to the copy nearest the MIDDLE of the window, which is the copy inside it whenever the window is
// under a turn wide. A reading already within half a turn of the middle gets a turn count of zero and comes back as the same float, so no
// window of under a turn that was fine before changes by a bit. A window a turn wide or more has no 'nearest copy' (every reading is inside
// some turn of it) and one with an infinite bound has no middle: those keep the plain reading, as they always had. floor, + - * / only
// (DetMath's rule: nothing a libm may round differently).
float nearestTurn(float angle, float minAngle, float maxAngle) {
    constexpr float kTurn = 6.28318530717958647692f;
    if (!(maxAngle - minAngle < kTurn)) return angle;   // also false for NaN and for an infinite bound
    const float middle = 0.5f * (minAngle + maxAngle);
    return angle + kTurn * std::floor((middle - angle) / kTurn + 0.5f);
}

float limitAngle(const Constraint& joint) {
    return nearestTurn(HingeAngle(joint), joint.minAngle, joint.maxAngle);
}

void solveLimit(Constraint& joint, Body& a, Body& b) {
    if (!joint.useLimit) return;

    const float angle = limitAngle(joint);

    // Which stop it is pressing against, if either. Away from both, a limit is
    // not a constraint at all - that is the difference between a hinge that
    // STOPS at ninety degrees and one welded at ninety degrees.
    float overshoot = 0.0f;
    float sign = 0.0f;
    if (angle < joint.minAngle) {
        overshoot = joint.minAngle - angle;
        sign = 1.0f;            // has to turn positively to get back into range
    } else if (angle > joint.maxAngle) {
        overshoot = angle - joint.maxAngle;
        sign = -1.0f;
    } else {
        // Off the stop entirely, so the accumulator has to go too: leave it and
        // the next time the door touches, the clamp below starts from an old
        // total and the door bounces off nothing.
        joint.limitImpulse = 0.0f;
        return;
    }

    const float mass = axisMass(a, b, joint.axisA);
    if (mass < kEpsilon) return;

    // Measured in the direction that RETURNS to range, so both stops are one
    // piece of arithmetic rather than two that can disagree about a sign.
    // NO bias, and that is the whole design of this stop.
    //
    // A bias asks the solver to reach a RETURN SPEED, and the body keeps that
    // speed once it is back in range because nothing takes it away again - so
    // the stop hands out energy and the door bounces off its own frame. At the
    // full rate it crossed its entire range and slammed into the opposite stop;
    // softened to half a radian a second it still drifted forty-five degrees
    // back off a ninety degree stop.
    //
    // So this removes only the speed going INTO the stop. The overshoot -
    // bounded by one step's travel - is walked out by ROTATING the body in the
    // position pass, exactly as the linear half of every joint is walked out by
    // moving it. See LimitOvershoot.
    (void)overshoot;
    const float returning = axisSpeed(a, b, joint.axisA) * sign;
    float lambda = -returning / mass;

    // An inequality: a stop may push back into range and may never pull the
    // door away from itself.
    const float previous = joint.limitImpulse;
    joint.limitImpulse = std::max(previous + lambda, 0.0f);
    lambda = joint.limitImpulse - previous;

    applyAxisImpulse(joint, a, b, joint.axisA, lambda * sign);
}

// The cone's two stops (HP8). Each removes only speed out of the range, and the hard one keeps no bias for the reason solveLimit keeps none;
// the soft one is the same spring arithmetic as a hinge's (solveSpring), with the overshoot as the error. With a zero frequency the scales
// are the rigid ones and the soft expression is the hard one.
void solveSwing(Constraint& joint, Body& a, Body& b) {
    if (!joint.useLimit) return;

    const float over = SwingAngle(joint) - joint.swingLimit;
    if (!(over > 0.0f)) {
        joint.swingImpulse = 0.0f;
        return;
    }

    const glm::vec3 axis = SwingAxis(joint);
    const float mass = axisMass(a, b, axis);
    if (mass < kEpsilon) return;

    // Positive is swinging further out.
    const float rate = axisSpeed(a, b, axis);
    float lambda = joint.useSpring ? -joint.springMassScale * (rate + over * joint.springBiasRate) / mass - joint.springImpulseScale * joint.swingImpulse
                                   : -rate / mass;

    const float previous = joint.swingImpulse;
    joint.swingImpulse = std::min(previous + lambda, 0.0f);
    lambda = joint.swingImpulse - previous;
    applyAxisImpulse(joint, a, b, axis, lambda);
}

void solveTwist(Constraint& joint, Body& a, Body& b) {
    if (!joint.useLimit) return;

    const float over = TwistOvershoot(joint);
    if (over == 0.0f) {
        joint.twistImpulse = 0.0f;
        return;
    }

    const glm::vec3 axis = TwistAxis(joint);
    const float mass = axisMass(a, b, axis);
    if (mass < kEpsilon) return;

    // Speed toward the range, so both ends are one piece of arithmetic.
    const float sign = over > 0.0f ? 1.0f : -1.0f;
    const float returning = axisSpeed(a, b, axis) * sign;
    float lambda = joint.useSpring ? -joint.springMassScale * (returning - std::fabs(over) * joint.springBiasRate) / mass -
                                         joint.springImpulseScale * joint.twistImpulse
                                   : -returning / mass;

    const float previous = joint.twistImpulse;
    joint.twistImpulse = std::max(previous + lambda, 0.0f);
    lambda = joint.twistImpulse - previous;
    applyAxisImpulse(joint, a, b, axis, lambda * sign);
}

} // namespace

float SwingAngle(const Constraint& joint) {
    const float sine = glm::length(glm::cross(joint.axisB, joint.axisA));
    return DetMath::atan2(sine, glm::dot(joint.axisB, joint.axisA));
}

glm::vec3 SwingAxis(const Constraint& joint) {
    const glm::vec3 across = glm::cross(joint.axisB, joint.axisA);
    const float length = glm::length(across);
    return length > 1.0e-6f ? across / length : PerpendicularTo(joint.axisB);
}

namespace {

// The shortest turn that takes `from` onto `to`, both unit, from square roots alone. Folded right back there is no one turn: a half turn about
// an axis across `from`.
glm::quat shortestArc(const glm::vec3& from, const glm::vec3& to) {
    const float w = 1.0f + glm::dot(from, to);
    if (!(w > 1.0e-6f)) {
        const glm::vec3 axis = PerpendicularTo(from);
        return glm::quat(0.0f, axis.x, axis.y, axis.z);
    }
    const glm::vec3 v = glm::cross(from, to);
    const float length = std::sqrt(w * w + glm::dot(v, v));
    return glm::quat(w / length, v.x / length, v.y / length, v.z / length);
}

} // namespace

glm::vec3 ConeReferenceB(const glm::vec3& axis, const glm::vec3& connectedAxis) {
    const float bone = glm::length(axis);
    const float middle = glm::length(connectedAxis);
    // No middle given: the cone is round the bone, and the two references are one.
    if (!(bone > kEpsilon) || !(middle > kEpsilon)) return PerpendicularTo(axis);
    return shortestArc(axis / bone, connectedAxis / middle) * PerpendicularTo(axis);
}

float TwistAngle(const Constraint& joint) {
    const glm::vec3 axis = joint.axisA;
    // B's reference carried along with the swing lies across the bone, where A's does: what is left between them is the twist.
    const glm::vec3 carried = shortestArc(joint.axisB, joint.axisA) * joint.referenceB;
    glm::vec3 fromA = joint.referenceA - axis * glm::dot(joint.referenceA, axis);
    glm::vec3 fromB = carried - axis * glm::dot(carried, axis);
    const float lengthA = glm::length(fromA);
    const float lengthB = glm::length(fromB);
    if (lengthA < kEpsilon || lengthB < kEpsilon) return 0.0f;
    fromA /= lengthA;
    fromB /= lengthB;
    return DetMath::atan2(glm::dot(glm::cross(fromB, fromA), axis), glm::dot(fromB, fromA));
}

glm::vec3 TwistAxis(const Constraint& joint) {
    const glm::vec3 sum = joint.axisA + joint.axisB;
    const float length = glm::length(sum);
    return length > 1.0e-3f ? sum / length : joint.axisA;
}

float SwingOvershoot(const Constraint& joint) {
    if (!joint.useLimit) return 0.0f;
    return std::max(SwingAngle(joint) - joint.swingLimit, 0.0f);
}

float TwistOvershoot(const Constraint& joint) {
    if (!joint.useLimit) return 0.0f;
    const float angle = nearestTurn(TwistAngle(joint), joint.minAngle, joint.maxAngle);
    if (angle < joint.minAngle) return joint.minAngle - angle;
    if (angle > joint.maxAngle) return joint.maxAngle - angle;
    return 0.0f;
}

glm::vec3 PerpendicularTo(const glm::vec3& axis) {
    // The reference is chosen by the axis's SMALLEST component, which is what
    // stops the cross product collapsing: picking a fixed reference gives a
    // zero-length result whenever the axis happens to be parallel to it, and a
    // hinge about world Y is not an unusual thing to build.
    const glm::vec3 magnitude = glm::abs(axis);
    glm::vec3 reference(0.0f, 0.0f, 1.0f);
    if (magnitude.x <= magnitude.y && magnitude.x <= magnitude.z) {
        reference = glm::vec3(1.0f, 0.0f, 0.0f);
    } else if (magnitude.y <= magnitude.z) {
        reference = glm::vec3(0.0f, 1.0f, 0.0f);
    }

    const glm::vec3 perpendicular = glm::cross(axis, reference);
    const float length = glm::length(perpendicular);
    return length > kEpsilon ? perpendicular / length : glm::vec3(1.0f, 0.0f, 0.0f);
}

float HingeAngle(const Constraint& joint) {
    const glm::vec3 axis = joint.axisA;

    // Both references are perpendicular to their OWN axis, and the two axes
    // drift a little apart between solves - so both are projected into the
    // plane of this one before the angle is taken. Without that the angle
    // wobbles by whatever the misalignment happens to be, and a limit set near
    // a stop chatters on and off.
    glm::vec3 fromA = joint.referenceA - axis * glm::dot(joint.referenceA, axis);
    glm::vec3 fromB = joint.referenceB - axis * glm::dot(joint.referenceB, axis);

    const float lengthA = glm::length(fromA);
    const float lengthB = glm::length(fromB);
    // A reference parallel to the axis has no direction in the plane. Zero is
    // the only answer that is not a NaN, and a NaN here would leave the limit
    // permanently on.
    if (lengthA < kEpsilon || lengthB < kEpsilon) return 0.0f;

    fromA /= lengthA;
    fromB /= lengthB;

    // A relative to B, so a door hinged to the world reads as the DOOR's angle:
    // the world is B and never moves. The other convention is just as correct
    // and reads backwards to everyone who has to author one.
    return DetMath::atan2(glm::dot(glm::cross(fromB, fromA), axis), glm::dot(fromB, fromA));
}

float LimitOvershoot(const Constraint& joint) {
    if (!joint.useLimit) return 0.0f;

    const float angle = limitAngle(joint);
    if (angle < joint.minAngle) return joint.minAngle - angle;   // turn positively to return
    if (angle > joint.maxAngle) return joint.maxAngle - angle;   // negatively
    return 0.0f;
}

glm::vec3 Separation(const Constraint& joint, const Body& a, const Body& b) {
    return (b.position + joint.armB) - (a.position + joint.armA);
}

void SolveVelocity(Constraint& joint, Body& a, Body& b) {
    switch (joint.type) {
    case Type::Distance:
        solveDistanceVelocity(joint, a, b);
        break;
    case Type::Hinge:
        // The point constraint first, because everything after it is a
        // correction to a joint that is already holding position: solving the
        // rotation of a hinge whose pin has drifted apart is answering the
        // wrong question.
        solvePointVelocity(joint, a, b);
        solveAxisVelocity(joint, a, b);
        // Then the motor, then the stop - in that order, so a motor driving
        // into a limit is overruled by the limit rather than fighting it to a
        // draw. A door held shut by a stop is not a door being driven open.
        solveSpring(joint, a, b);
        solveMotor(joint, a, b);
        // The stop LAST, after everything that can drive the hinge, so that a
        // spring pulling toward a rest angle outside the limits still ends the
        // pass inside them.
        solveLimit(joint, a, b);
        break;
    case Type::Weld:
        solvePointVelocity(joint, a, b);
        solveAngularLock(joint, a, b);
        break;
    case Type::Point:
        solvePointVelocity(joint, a, b);
        break;
    case Type::ConeTwist:
        solvePointVelocity(joint, a, b);
        solveSwing(joint, a, b);
        solveTwist(joint, a, b);
        break;
    }
}

bool SolvePosition(const Constraint& joint, const Body& a, const Body& b, float factor,
                   glm::vec3& outShiftA, glm::vec3& outShiftB) {
    outShiftA = glm::vec3(0.0f);
    outShiftB = glm::vec3(0.0f);

    const float total = a.inverseMass + b.inverseMass;
    // Neither body can be moved, so there is nothing to share out. Two static
    // bodies bolted together is a joint an author may build, and it has to cost
    // nothing rather than divide by zero.
    if (total < kEpsilon) return false;

    const glm::vec3 separation = Separation(joint, a, b);

    glm::vec3 correction(0.0f);
    if (joint.type == Type::Distance) {
        const float length = glm::length(separation);
        if (length < kEpsilon) return false;

        const float error = length - joint.distance;
        // Slack. A rope shorter than its rest length is doing nothing, and
        // pushing the bodies apart to reach it would make it a rod.
        if (joint.rope && error <= 0.0f) return false;
        if (std::fabs(error) < kEpsilon) return false;

        correction = (separation / length) * error;
    } else {
        // Point, Hinge and Weld share their linear half exactly.
        correction = separation;
        if (glm::dot(correction, correction) < kEpsilon * kEpsilon) return false;
    }

    const glm::vec3 scaled = correction * factor;
    // A position lock takes its axes out of the share, as it does out of every
    // impulse.
    outShiftA = scaled * (a.inverseMass / total) * a.linearFactor;
    outShiftB = -scaled * (b.inverseMass / total) * b.linearFactor;
    return true;
}

} // namespace Joints
} // namespace Supersonic

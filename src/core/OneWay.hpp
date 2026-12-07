#pragma once

#include <glm/glm.hpp>

namespace Supersonic {

// ONE-WAY PLATFORMS: the predicate, in ONE place (card S35).
//
// A one-way platform is solid from one side. It is the `normal` side (a platform's up): a mover that is above it and coming down stands on
// it; a mover below it passes up through it; a mover inside it falls out of its far side and is not thrown out of its near one. Two things
// ask the question and they ask it of the same numbers, which is why this is a header of its own and not a function of either:
//   * the SOLVER, about a contact it has just found (a tile's OneWayTop cell, or any collider that carries an OneWayPlatformComponent),
//     which it keeps or drops before it reports or resolves it (PhysicsSystem.cpp, TileGrid.cpp), and
//   * the CHARACTER CONTROLLER, about a hit of its shape cast (CharacterController.cpp), which it accepts or skips.
//
// Pure arithmetic on vectors, no registry and no state, so that the two answers can be compared in a test with numbers that were written down.
// The solver's half is a heuristic (it knows a velocity and a depth, not a history) and is flagged for the owner's eyes; the controller's half
// is exact (it knows the whole motion).
namespace OneWay {

// A contact (or a hit) is the platform's surface when its normal is within 45 degrees of the platform's: an underside and a side are
// not. 0.7 and not 0.7071: a cube's face normal arrives as exactly 1 and a tilted shape's edge as anything, and what lies between is
// not a stable place to put a threshold.
inline constexpr float kFacesCos = 0.7f;

// The solver: how far a mover may already be INTO the platform (metres, along the contact normal, at the start of the step) and still
// be standing on it, at least. The solver's own slop is smaller than a loaded stack's sinking (5.7, 9.0 and 14.1 mm for one to three
// boxes: tests/test_shapecast.cpp's loaded-stack case), and a stack of crates that fell through its one-way floor would be the failure
// nobody forgives; 3 cm holds every stack that was measured, as the shape cast's skin guidance does, and is well under the quarter of a cell
// of a OneWayTop slab. A body further in than this was already through.
inline constexpr float kEmbedLimit = 0.03f;

// A mover rising relative to the platform at more than this (metres a second) is passing up through it. A hair above 0: a body at rest on a
// platform that rises under it, and the noise of a float, are not rising. A caller that works in other units than metres (a tile map's own, which
// are its cells) hands AcceptsContact this number in those units: a speed is not the same size in a different ruler.
inline constexpr float kRiseSpeed = 0.01f;

// THE SOLVER. `platformNormal` and `contactNormal` are unit vectors; the contact normal points from the PLATFORM toward the MOVER (the
// solver's a-toward-b with the platform as a, flipped when it is b). `relativeVelocity` is the mover's velocity minus the platform's, `depth`
// the contact's penetration in metres (negative for a speculative contact: the gap), `dt` the step, `embedLimit` the deepest a mover may
// begin the step inside the platform (max(solver slop, kEmbedLimit) in the solver), `riseSpeed` the speed above which a mover is rising (kRiseSpeed, in the
// units the other numbers are in).
//
// False (ignore the contact: the mover passes) when:
//   - the contact is not the platform's surface (its normal is not within kFacesCos of the platform's: a side, an underside);
//   - the mover is moving up through it (relative speed along the platform's normal above kRiseSpeed);
//   - the mover began the step further inside it than embedLimit: its depth now less what it travelled into it this step.
inline bool AcceptsContact(const glm::vec3& platformNormal, const glm::vec3& contactNormal, const glm::vec3& relativeVelocity, float depth,
                           float dt, float embedLimit, float riseSpeed = kRiseSpeed) {
    if (!(glm::dot(contactNormal, platformNormal) >= kFacesCos)) return false;
    const float along = glm::dot(relativeVelocity, platformNormal);
    if (!(along <= riseSpeed)) return false;
    // `along` is at most a hair above zero here, so this is the depth the mover had BEFORE the step moved it into the platform.
    const float depthAtStart = depth + along * dt;
    return depthAtStart <= embedLimit;
}

// THE CONTROLLER. A cast hit against a platform: `hitNormal` is the cast's (from the target toward the cast shape), `motion` the cast's
// motion. False (skip the hit: the character passes) when the character began the cast overlapping the platform, when the game asks to drop
// through it, when the hit is not the platform's surface (a side, an underside: the character rising from below, or walking into the
// side), or when the motion is not into the surface (moving away along the normal or along the surface). The card's own sentence
// says only "ignore when motion dot normal >= 0, when the cast started overlapping, or when dropThrough"; without the facing test a
// character jumping from below would be STOPPED by the underside (a normal pointing down and a motion pointing up are opposite).
inline bool AcceptsCast(const glm::vec3& platformNormal, const glm::vec3& hitNormal, const glm::vec3& motion, bool startedOverlapping,
                        bool dropThrough) {
    if (dropThrough || startedOverlapping) return false;
    if (!(glm::dot(hitNormal, platformNormal) >= kFacesCos)) return false;
    return glm::dot(motion, hitNormal) < 0.0f;
}

} // namespace OneWay
} // namespace Supersonic

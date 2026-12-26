#include "core/Activation.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/FloatOrdering.hpp"
#include "core/ColliderGeometry.hpp"
#include "core/CollisionSAT.hpp"
#include "core/CompoundCollider.hpp"
#include "core/Heightfield.hpp"
#include "core/CollisionHull.hpp"
#include "core/CanonicalOrder.hpp"
#include "core/ConvexHullCache.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/MeshColliderCache.hpp"
#include "core/MeshContacts.hpp"
#include "core/Joints.hpp"
#include "core/Log.hpp"
#include "core/OneWay.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/RagdollSystem.hpp"
#include "core/SimCounts.hpp"
#include "core/TileGrid.hpp"

#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/quaternion.hpp>
#include "core/Components.hpp"
#include "core/DetMath.hpp"

#include <algorithm>
#include <cstring>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace Supersonic {

namespace {

// THE SOLVER'S TUNING NUMBERS are fields of PhysicsSettings::solver (core/PhysicsSettings.hpp, which says what each is, in what unit, why it is what it
// is and what scale of world it assumes): the two iteration counts, the slop and the correction, the rest velocity, the bounce burial, the three sleep
// numbers, the wake distance, the friction and the restitution of a collider with neither a body nor a material, and the step rate (which is the app's:
// SimulationDriver::Simulate). They were file-static constants here. Update takes a sanitised copy of them once a step and reads only that, so a value a
// game assigned from code or the Inspector edited in place cannot reach a loop bound or a division unclamped. Their defaults are those constants, to
// the bit: a scene that says nothing about them steps as it always did.

// Slower than this along a contact's surface and the contact is taken to be at rest, so
// its first friction axis is chosen from the normal alone and not from a direction that
// is noise (the step's friction axes: PhysicsSystem's velocity solve). A numeric epsilon, not a setting.
constexpr float kSlideAxisSpeed = 1e-3f;

// How two surfaces combine.
//
// Restitution takes the larger of the two: a superball dropped on concrete
// bounces, and taking the smaller or the average would mean any dead surface
// killed every ball that touched it.
float combineRestitution(float a, float b) {
    return std::clamp(std::max(a, b), 0.0f, 0.99f);
}

// Friction is the geometric mean, which is the usual choice and has the
// property that matters: ice against anything is still slippery, because a
// zero on either side takes the result to zero. An average would let a rough
// floor grip a puck.
float combineFriction(float a, float b) {
    const float clampedA = std::clamp(a, 0.0f, 4.0f);
    const float clampedB = std::clamp(b, 0.0f, 4.0f);
    return std::sqrt(clampedA * clampedB);
}

// A sphere is a capsule whose segment has no length, which is why there is no
// separate sphere test below: keeping them apart means two implementations that
// can disagree about a case neither author thought of.
//
// Heightfield is the odd one out and stays that way on purpose: it is always
// immovable, it is the only shape whose collision lives outside CollisionSAT,
// and it is a SURFACE rather than a volume. Folding it in with the others would
// mean every one of those three facts becoming a branch somewhere.
//
// TileGrid (S35) is the heightfield's sibling: a tilemap's cells, one static proxy for the whole map whose narrowphase asks only the cells under the other
// shape (core/TileGrid.hpp). It is entered FIRST in the pair chain (below), because the hull branch takes every partner that is not a box for a capsule: a hull body
// against a grid has to be collided as the hull it is.
enum class Shape { Box, Sphere, Capsule, Heightfield, Hull, TileGrid, Mesh };

struct Body {
    entt::entity entity{entt::null};
    Shape shape{Shape::Box};

    // The entity's transform and rigid body, looked up ONCE as it is gathered.
    // The step reads them for every pair, every constraint and every solver
    // iteration, and used to look each up again at each of those: sixteen
    // sparse-set lookups per constraint per step, before the pairs and the
    // wake-ups. Nothing in a step adds or removes a component, which is what
    // lets a pointer into a pool be held for the length of one. Null where the
    // entity has none, exactly where try_get was.
    TransformComponent* transform{nullptr};
    RigidBodyComponent* rigid{nullptr};

    // World space.
    glm::vec3 centre{0.0f};
    glm::vec3 halfExtent{0.5f}; // boxes: WORLD-AXIS-ALIGNED, for the broadphase
    float radius{0.5f};         // spheres and capsules

    // Half the length of a capsule's straight section, along axes[1]. Zero for
    // a sphere, which is the whole of the difference between the two.
    float halfSegment{0.0f};

    // ---- Hulls only ----
    //
    // The hull itself, owned by the registry's ConvexHullCache, and the basis
    // that places it. The basis carries SCALE as well as rotation, which for a
    // hull is exact rather than an approximation - see the component.
    const ConvexDecomposition* pieces{nullptr};
    glm::mat3 hullBasis{1.0f};

    // ---- Heightfields only ----
    //
    // The grid itself, owned by the registry's HeightfieldCache and valid for
    // as long as the step is.
    const Heightfield* field{nullptr};

    // ---- Triangle meshes only (HP11) ----
    //
    // Where the placed mesh is in the step's list of them (kept apart, so a body does not carry two matrices it has no use for).
    size_t placed{0};

    // ---- Tile grids only (S35) ----
    //
    // The map and its collider, valid for the step as every other pointer here is (nothing in a step adds or removes a component). The frame is the
    // heightfield's: fieldOrigin, fieldScale (the largest axis scale, one number, so that a cell stays a unit square) and the unit axes.
    const TilemapComponent* tiles{nullptr};
    const TilemapColliderComponent* tileCollider{nullptr};

    // The entity's world ORIGIN, which for a heightfield is not `centre`: the
    // grid is not centred on it, so `centre` carries the offset to the middle
    // of the bounds and this carries the point the local space is measured
    // from.
    glm::vec3 fieldOrigin{0.0f};

    // One number, because a heightfield's local space has to stay a heightfield
    // - a non-uniform scale would turn a sphere queried against it into an
    // ellipsoid. The largest axis wins, which is the same choice a sphere
    // collider already makes and errs by over-reporting.
    float fieldScale{1.0f};

    // The box in its own frame, which is what the narrowphase needs.
    //
    // halfExtent above is the world AABB - the enclosing box, not the box - and
    // using it for collision is what made a rotated crate collide as the volume
    // that contains it. It is still what the sweep-and-prune sorts on, because a
    // broadphase wants the conservative bound.
    glm::vec3 localHalfExtent{0.5f};
    glm::mat3 axes{1.0f};

    // Per-axis distance travelled this step, used to widen the broadphase bound
    // and to decide how large a gap is worth reporting.
    glm::vec3 sweep{0.0f};

    glm::vec3 min{0.0f};
    glm::vec3 max{0.0f};

    float inverseMass{0.0f};
    bool isTrigger{false};

    // World-space inverse inertia. Zero for anything that cannot turn, which
    // makes the impulse arithmetic treat it as infinitely hard to turn without
    // a branch at every use.
    glm::mat3 inverseInertia{0.0f};

    // The rigid body's per-axis locks as factors - 1 on a free axis, 0 on a
    // locked one - and whether any is set. See linearFactorOf.
    glm::vec3 linearFactor{1.0f};
    glm::vec3 angularFactor{1.0f};
    bool hasLinearLock{false};
    bool hasAngularLock{false};

    // Converts a world-space displacement into the entity's local space. A
    // parented body stores its position relative to its parent, so applying a
    // world-space push to it directly moves it by the wrong amount and in the
    // wrong direction the moment the parent is rotated or scaled.
    glm::mat3 worldToLocal{1.0f};

    // ---- Where the body turns, and the parts of one entity (HP12) ----
    //
    // The point constraint arms and contact velocities are taken about: `centre` for every single collider (the same float, moved with it), the centre of
    // mass of a dynamic compound, the transform origin of a kinematic one (what MoveKinematic moves).
    glm::vec3 massCentre{0.0f};
    // A compound's part (its index in the component), and the run of this entity's bodies in the list. partCount is 1 for a single collider.
    uint32_t part{kNoPart};
    size_t partFirst{0};
    size_t partCount{1};
    // A compound part's own surface id (reported in the contacts); 0 takes the entity's.
    SurfaceId surface{kDefaultSurface};
    // A compound's inverse inertia while awake, locks applied: what a wake puts back.
    glm::mat3 awakeInverseInertia{0.0f};
};

// The inverse of a compound's inertia: zero when the body cannot turn, and when the parts have no extent to turn about.
// How many bodies the compounds could add, for one reservation.
size_t compoundParts(entt::registry& registry) {
    size_t parts = 0;
    for (auto entity : registry.view<CompoundColliderComponent>()) parts += CompoundCollider::Count(registry.get<CompoundColliderComponent>(entity));
    return parts;
}

glm::mat3 compoundInverseInertia(const RigidBodyComponent* rigid, const glm::mat3& inertia) {
    if (rigid == nullptr || rigid->isKinematic || rigid->freezeRotation || !(rigid->mass > 0.0f)) return glm::mat3(0.0f);
    const float determinant = glm::determinant(inertia);
    if (!(determinant > 1e-24f)) return glm::mat3(0.0f);
    return glm::inverse(inertia);
}

// Parent's world matrix, or identity. Read from the cache TransformSystem fills
// once per frame; within a frame's several fixed steps a moving parent's matrix
// is therefore one step stale, which is far cheaper than re-resolving the whole
// hierarchy per step and is invisible at 60Hz.
glm::mat4 parentWorldMatrix(entt::registry& registry, entt::entity entity) {
    const auto* hierarchy = registry.try_get<HierarchyComponent>(entity);
    if (!hierarchy || hierarchy->parent == entt::null) return glm::mat4(1.0f);
    if (!registry.valid(hierarchy->parent)) return glm::mat4(1.0f);

    if (const auto* world = registry.try_get<WorldTransformComponent>(hierarchy->parent)) {
        return world->matrix;
    }
    return glm::mat4(1.0f);
}

// Axis-aligned world bounds of a local box under a transform: centre through
// the matrix, extent through its absolute basis. Exact for translation and
// scale, and conservative for rotation - a rotated box collides as the box that
// encloses it, which over-reports rather than letting things pass through.
void worldBounds(const glm::mat4& transform, const glm::vec3& localHalfExtent,
                 glm::vec3& outCentre, glm::vec3& outHalfExtent) {
    outCentre = glm::vec3(transform[3]);

    const glm::mat3 basis(transform);
    outHalfExtent = glm::vec3(
        std::abs(basis[0].x) * localHalfExtent.x + std::abs(basis[1].x) * localHalfExtent.y + std::abs(basis[2].x) * localHalfExtent.z,
        std::abs(basis[0].y) * localHalfExtent.x + std::abs(basis[1].y) * localHalfExtent.y + std::abs(basis[2].y) * localHalfExtent.z,
        std::abs(basis[0].z) * localHalfExtent.x + std::abs(basis[1].z) * localHalfExtent.y + std::abs(basis[2].z) * localHalfExtent.z);
}

// A body's two speed limits (RigidBodyComponent::maxFallSpeed and maxLinearSpeed, 0 = off), applied to its velocity. The fall limit holds the component ALONG the scene's gravity
// (towards where it pulls: a body that is rising is not held by it, and with no gravity there is no fall to hold); the linear limit then holds the length of the vector. Called only for
// a body that set one, so a body at the defaults runs no arithmetic of it.
void clampSpeeds(RigidBodyComponent& body, const glm::vec3& gravity) {
    if (body.maxFallSpeed > 0.0f) {
        const float pull = glm::length(gravity);
        if (pull > 0.0f && std::isfinite(pull)) {
            const glm::vec3 down = gravity / pull;
            const float along = glm::dot(body.velocity, down);
            if (along > body.maxFallSpeed) body.velocity -= down * (along - body.maxFallSpeed);
        }
    }
    if (body.maxLinearSpeed > 0.0f) {
        const float squared = glm::dot(body.velocity, body.velocity);
        if (squared > body.maxLinearSpeed * body.maxLinearSpeed) body.velocity *= body.maxLinearSpeed / std::sqrt(squared);
    }
}

float inverseMassOf(const RigidBodyComponent* rigidBody) {
    // No rigid body at all means a static obstacle, which is how the ground and
    // level geometry participate without needing to be simulated.
    if (!rigidBody) return 0.0f;
    if (rigidBody->isKinematic) return 0.0f;
    if (rigidBody->mass <= 0.0f) return 0.0f;
    return 1.0f / rigidBody->mass;
}

// ---- Per-axis locks ----
//
// RigidBodyComponent::lockPosition and lockRotation as the solver uses them: 1
// on an axis the body may move along or turn about, 0 on one it may not.
//
// Multiplying an impulse by one of these is exact on a free axis - x * 1 is x -
// so the apply sites multiply unconditionally. The two places a lock would
// otherwise change the arithmetic of a body that has none, an effective mass and
// the inverse inertia, branch on the Body's flags instead, so a scene with no
// locks steps bit for bit as it did before they existed (test_determinism).
glm::vec3 linearFactorOf(const RigidBodyComponent* rigidBody) {
    if (!rigidBody) return glm::vec3(1.0f);
    return glm::vec3(rigidBody->lockPosition.x ? 0.0f : 1.0f, rigidBody->lockPosition.y ? 0.0f : 1.0f,
                     rigidBody->lockPosition.z ? 0.0f : 1.0f);
}

glm::vec3 angularFactorOf(const RigidBodyComponent* rigidBody) {
    if (!rigidBody) return glm::vec3(1.0f);
    return glm::vec3(rigidBody->lockRotation.x ? 0.0f : 1.0f, rigidBody->lockRotation.y ? 0.0f : 1.0f,
                     rigidBody->lockRotation.z ? 0.0f : 1.0f);
}

void setLocks(Body& body, const RigidBodyComponent* rigidBody) {
    body.linearFactor = linearFactorOf(rigidBody);
    body.angularFactor = angularFactorOf(rigidBody);
    body.hasLinearLock = rigidBody && glm::any(rigidBody->lockPosition);
    body.hasAngularLock = rigidBody && glm::any(rigidBody->lockRotation);
}

// The world inverse inertia with the locked world axes taken out - P I^-1 P,
// for P the diagonal of the angular factor. No torque turns the body about a
// locked axis, and no effective mass counts a turn it cannot make. Applied once,
// where the tensor is built, so everything downstream - contacts and joints -
// sees the locked tensor without being told.
glm::mat3 withLocks(const Body& body, const glm::mat3& inverseInertia) {
    if (!body.hasAngularLock) return inverseInertia;
    glm::mat3 locked = inverseInertia;
    for (int column = 0; column < 3; ++column) {
        for (int row = 0; row < 3; ++row) locked[column][row] *= body.angularFactor[column] * body.angularFactor[row];
    }
    return locked;
}

// The inverse mass a body presents along a unit direction: the scalar, unless an
// axis is locked, and then only the part of the direction it can move along.
// Branched rather than multiplied through, because the dot product rounds and an
// unlocked body must see exactly the number it always did.
float linearInverseMass(const Body& body, const glm::vec3& direction) {
    if (!body.hasLinearLock) return body.inverseMass;
    return body.inverseMass * glm::dot(direction * direction, body.linearFactor);
}

// Whether a contact reads this body's velocity and spin: yes for what the solver
// moves, and yes for a kinematic body, whose owner moves it and writes the
// velocity that says so. Read, never written - the impulses stay gated on
// inverse mass, so nothing here pushes a kinematic body.
//
// Left out, a platform looks still to the solve. A crate on one sliding sideways
// feels no friction and is left behind; on one going down it is caught, stopped
// dead and dropped again, a step at a time.
bool presentsVelocity(const RigidBodyComponent* rigidBody, const Body& body) {
    return rigidBody && (body.inverseMass > 0.0f || rigidBody->isKinematic);
}

// How fast two bodies are closing along a contact's normal, for Contact::approachSpeed: -(vB - vA) . normal, never negative, each body's velocity taken AT the
// contact point the way the constraints take it (its velocity where it presents one, plus its spin crossed with the arm from its centre to the point). Read where the
// pair loop is, before any impulse of this step and after this step's gravity, so it is the speed the solve is about to be handed. A function of its inputs alone and
// fed into nothing: only the contact list reads it. A NaN velocity reads as 0 (std::max keeps its first argument when the comparison is false).
float closingSpeed(const Body& a, const Body& b, const glm::vec3& point, const glm::vec3& normal) {
    const auto velocityAt = [&point](const Body& body) {
        const bool surface = presentsVelocity(body.rigid, body);
        const glm::vec3 spin = surface ? body.rigid->angularVelocity : glm::vec3(0.0f);
        return (surface ? body.rigid->velocity : glm::vec3(0.0f)) + glm::cross(spin, point - body.massCentre);
    };
    return std::max(0.0f, -glm::dot(velocityAt(b) - velocityAt(a), normal));
}


// Inverse inertia, in the body's own axes, as a diagonal.
//
// Both shapes are symmetric enough that the tensor is diagonal in local axes,
// which is what keeps this three floats instead of a matrix: a box about its
// centre and a solid sphere both have no products of inertia.
//
// A body that cannot rotate - static, kinematic, or explicitly frozen - gets
// zero, which falls out of the impulse arithmetic as "infinitely hard to
// turn" without needing a branch at every use.
glm::vec3 inverseInertiaLocal(const RigidBodyComponent* rigidBody, Shape shape,
                              const glm::vec3& halfExtent, float radius) {
    if (!rigidBody || rigidBody->isKinematic || rigidBody->freezeRotation) return glm::vec3(0.0f);
    if (rigidBody->isSleeping) return glm::vec3(0.0f);
    if (rigidBody->mass <= 0.0f) return glm::vec3(0.0f);

    const float mass = rigidBody->mass;

    if (shape == Shape::Sphere) {
        // Solid sphere: 2/5 m r^2 about every axis.
        const float inertia = 0.4f * mass * radius * radius;
        return inertia > 1e-9f ? glm::vec3(1.0f / inertia) : glm::vec3(0.0f);
    }

    if (shape == Shape::Capsule) {
        // A solid cylinder of the same radius and total height, which is an
        // approximation: it puts the mass of the hemispherical caps slightly
        // further from the axis than it really is, so a capsule is a few
        // percent harder to tip end over end than it should be. Wrong in the
        // stable direction, and invisible next to the fact that the shape
        // exists mostly for characters, which usually freeze rotation anyway.
        //
        // halfExtent.y is half the TOTAL height here, caps included.
        const float halfHeight = std::max(halfExtent.y, radius);
        const float full = halfHeight * 2.0f;
        const float aboutAxis = 0.5f * mass * radius * radius;
        const float acrossAxis = mass * (3.0f * radius * radius + full * full) / 12.0f;
        return glm::vec3(acrossAxis > 1e-9f ? 1.0f / acrossAxis : 0.0f,
                         aboutAxis > 1e-9f ? 1.0f / aboutAxis : 0.0f,
                         acrossAxis > 1e-9f ? 1.0f / acrossAxis : 0.0f);
    }

    // Solid box, from FULL extents: m/12 * (y^2 + z^2) about x, and so on.
    const glm::vec3 full = halfExtent * 2.0f;
    const glm::vec3 inertia(
        mass * (full.y * full.y + full.z * full.z) / 12.0f,
        mass * (full.x * full.x + full.z * full.z) / 12.0f,
        mass * (full.x * full.x + full.y * full.y) / 12.0f);

    return glm::vec3(inertia.x > 1e-9f ? 1.0f / inertia.x : 0.0f,
                     inertia.y > 1e-9f ? 1.0f / inertia.y : 0.0f,
                     inertia.z > 1e-9f ? 1.0f / inertia.z : 0.0f);
}

// The same tensor in world axes: R * I * R^T, which for a diagonal I is the
// sum of each axis scaled by its column.
glm::mat3 worldInverseInertia(const glm::vec3& inverseLocal, const glm::mat3& orientation) {
    glm::mat3 result(0.0f);
    for (int axis = 0; axis < 3; ++axis) {
        const glm::vec3 column = orientation[axis];
        result += inverseLocal[axis] * glm::outerProduct(column, column);
    }
    return result;
}

// A body's box in its own frame, for the narrowphase.
CollisionSAT::Obb obbOf(const Body& body) {
    CollisionSAT::Obb obb;
    obb.centre = body.centre;
    obb.halfExtent = body.localHalfExtent;
    obb.axes = body.axes;
    return obb;
}

// The two endpoints of a body's capsule axis. A sphere returns the same point
// twice, which is exactly what makes it a capsule with no length.
void capsuleEnds(const Body& body, glm::vec3& outA, glm::vec3& outB) {
    const glm::vec3 half = body.axes[1] * body.halfSegment;
    outA = body.centre - half;
    outB = body.centre + half;
}

// Turns a body by its angular velocity for one step.
//
// A function of its own because there are two places a body is turned: the
// integrate loop, for every body, and the end of the step, for a body that asked
// to be moved after the solve (RigidBodyComponent::integrateAfterSolve). Written
// out twice, a fix to one would quietly leave the other behind.
//
// Integrated as a rotation MATRIX and written back as Euler angles.
//
// Adding the angular velocity to the Euler triple directly is only
// correct for spin about one axis at a time: Euler rates are not
// the angular velocity, and a body tumbling about two axes at once
// would wander off in a way that looks like the physics is broken.
// The transform stores Euler because that is what an inspector can
// sensibly edit, so the conversion happens here, once per step.
//
// Through the transform's OWN matrix, not through glm::quat(vec3).
// That constructor composes the three angles in the opposite order
// from getModelMatrix, so for any orientation with more than one
// non-zero angle it is a different rotation - 0.33 out on a matrix
// entry for (0.5, 0.7, 0.3). Both halves of the old round trip used
// it, so it was self-consistent and every test passed, while the
// spin was applied about the wrong axes relative to the matrix that
// renders and collides the body. A body turning about ONE axis has
// one non-zero angle and the two conventions agree exactly there,
// which is why nothing caught it until a hinged door swung past
// ninety degrees and picked up a second.
void advanceRotation(TransformComponent& transform, const RigidBodyComponent& rigidBody,
                     float deltaTime) {
    const float speed = glm::length(rigidBody.angularVelocity);
    if (speed > 1e-6f) {
        // The spin is in WORLD space, so it multiplies on the left.
        const glm::mat3 spin = glm::mat3_cast(
            DetMath::angleAxis(speed * deltaTime, rigidBody.angularVelocity / speed));
        transform.rotation =
            TransformComponent::EulerFromRotation(spin * transform.getRotationMatrix());
    }
}

// ---- A ragdoll bone resting in the level (HP8) --------------------------------
//
// Contacts push a penetrating body out by translation, and the joint position pass, which runs after them, pulls it back by translation. A ragdoll's soft
// swing limit (RagdollSystem.cpp) goes on turning a limb that is past its cone, and a limb it has turned into the floor cannot turn back out: the contact
// lifts it and the joint returns it, every step, so it lies inside the floor for good. With RagdollSettings::keepLimbsOutOfLevel the joint pass does not
// pull such a bone back into the level. The level is the floor only: a surface that faces up against gravity (kFloorCos). A wall is left alone, because handing
// its pull to the other end of the joint pushes a figure in a narrow place across into the other wall, and its joints come apart.

// Level geometry: nothing the solver can move, a static collider or a kinematic body. A sleeping dynamic body is not level.
bool isLevelGeometry(const Body& body) { return body.rigid == nullptr || body.rigid->isKinematic; }

// How far past its swing cone a joint must be for the rule to apply, radians: about a degree, so a limb that only sags against its spring is left as it was.
constexpr float kRestingConeSlop = 0.02f;

// How nearly a surface must face up for the rule to take it for a floor: the cosine between its way out and up, about 45 degrees.
constexpr float kFloorCos = 0.7f;

} // namespace

void PhysicsSystem::SweepAndPrune(std::vector<Proxy>& proxies,
                                  std::vector<std::pair<size_t, size_t>>& outPairs) {
    outPairs.clear();
    if (proxies.size() < 2) return;

    // Sorted on X, then a forward scan that stops as soon as the next proxy
    // starts past the current one's end. This is what turns the O(n^2) all-pairs
    // test into something that costs a sort plus the actual overlaps.
    //
    // A TOTAL ORDER, and the index is what makes it one. Comparing on min.x
    // alone leaves every tie to std::sort, which is introsort and is free to
    // order equal elements however its implementation feels - so a row of
    // crates all starting at the same x, which is what a stacked or grid-placed
    // scene is made of, came out in one order under MSVC and potentially
    // another under libstdc++.
    //
    // That reaches the simulation rather than stopping at the broadphase: the
    // pair list is emitted in this order, the solver applies impulses in the
    // order it receives pairs, and floating-point addition is not associative.
    // Two machines would resolve the same pile-up to slightly different
    // positions and drift apart from there - which is a determinism hole that
    // no amount of fixing the clock or the input would close, and which only
    // ever shows up as "the replay from my machine does not reproduce on
    // yours".
    //
    // And NaN-safe, with NaN last (FloatOrdering.hpp): `lhs != rhs` then `lhs < rhs`
    // is not a strict weak ordering with a NaN in the data, and a body at NaN is
    // a proxy. The sort then left finite proxies out of order, and the sweep below
    // stops at the first proxy that starts past the current one's end, so a pair of
    // healthy bodies could be silently skipped. For finite data the order is exactly
    // what it was.
    std::sort(proxies.begin(), proxies.end(), [](const Proxy& lhs, const Proxy& rhs) {
        if (AscendingNaNLast(lhs.min.x, rhs.min.x)) return true;
        if (AscendingNaNLast(rhs.min.x, lhs.min.x)) return false;
        return lhs.index < rhs.index;
    });

    // Every bound test below is written as the NEGATION OF THE OVERLAP rather
    // than as the separation - `!(b.min.x <= a.max.x)` where `b.min.x > a.max.x`
    // reads more naturally. For any two numbers the two are the same test. For
    // a NaN they are opposite answers, and the opposite answer is the right
    // one: the separation test is false against NaN, so a proxy at NaN was "not
    // separated" from anything. The sort puts the NaN proxies last, the scan
    // never broke out of them, and every finite body whose scan reached the
    // tail of the list was paired with each of them. A sphere pair then took
    // the NaN reach as "not out of range" and reported a hit at any distance,
    // and the solver applied a NaN impulse to the HEALTHY body - so one body a
    // script had sent to NaN took its neighbours with it, a tick at a time. A
    // proxy with a NaN bound on any axis now overlaps nothing, and for finite
    // data the pair list is exactly what it was.
    for (size_t i = 0; i < proxies.size(); ++i) {
        const Proxy& a = proxies[i];
        for (size_t j = i + 1; j < proxies.size(); ++j) {
            const Proxy& b = proxies[j];
            if (!(b.min.x <= a.max.x)) break;

            // The parts of one body (HP12) never collide with each other. (A hand-made proxy with no entity is nobody's part.)
            if (a.entity == b.entity && a.entity != entt::null) continue;

            // Two immovable things can overlap all they like - with ONE exception (S1): a TRIGGER, and a BODY that something moves. A kinematic body (and a body of
            // mass 0) has an inverse mass of 0 like level geometry, and used to be dropped here, so a platform, a lift or a player moved by code never entered a
            // static trigger and a kinematic sensor never saw a wall. A trigger is only ever REPORTED: the pair leaves the pair loop before anything is woken, corrected
            // or solved, so admitting it cannot move a body. A solid kinematic body against solid level geometry stays dropped (it would have nothing to report but
            // contacts the game's own controller already knows), and so do two statics with a trigger between them: neither has a body, and terrain is never one.
            if (a.inverseMass == 0.0f && b.inverseMass == 0.0f &&
                !((a.isTrigger || b.isTrigger) && (a.hasBody || b.hasBody))) {
                continue;
            }

            // BOTH sides must agree. One-way filtering would let A push B while
            // B ignored A, which the solver resolves as a one-sided impulse -
            // an object that shoves things it is not touching.
            if ((a.collidesWith & b.layer) == 0 || (b.collidesWith & a.layer) == 0) continue;

            if (!(a.max.y >= b.min.y) || !(b.max.y >= a.min.y)) continue;
            if (!(a.max.z >= b.min.z) || !(b.max.z >= a.min.z)) continue;

            outPairs.emplace_back(i, j);
        }
    }
}

SurfaceId PhysicsSystem::SurfaceOf(const entt::registry& registry, entt::entity entity) {
    if (entity == entt::null || !registry.valid(entity)) return kDefaultSurface;
    const auto* material = registry.try_get<PhysicsMaterialComponent>(entity);
    return material != nullptr ? material->surface : kDefaultSurface;
}

bool PhysicsSystem::IgnoreCollision(entt::registry& registry, entt::entity a, entt::entity b, bool ignore) {
    if (a == b || !registry.valid(a) || !registry.valid(b)) return false;

    const uint64_t key = CollisionExceptions::KeyFor(a, b);
    auto& pairs = (registry.ctx().find<CollisionExceptions>() ? registry.ctx().get<CollisionExceptions>() : registry.ctx().emplace<CollisionExceptions>()).pairs;
    const auto at = std::lower_bound(pairs.begin(), pairs.end(), key);
    const bool present = at != pairs.end() && *at == key;
    if (ignore && !present) pairs.insert(at, key);
    if (!ignore && present) pairs.erase(at);
    if (ignore == present) return true;   // already as asked: nothing changed, so nothing is woken (a script may ask every tick)

    // The pair's rule just changed, and a sleeper is woken only by pair processing: an ignored pair is dropped before the pair loop, so a body asleep on its ignored support
    // (a crate on a trapdoor a script then opens) would hang in the air for ever, and a lifted exception between two sleepers that overlap would leave them inside each
    // other, because nobody pushes a sleeping pair apart. The same two statements as the step's own "something wrote to a sleeper" wake; a body resting on the woken one
    // is woken by the pair that is still there, a step or two later, as in any stack.
    for (const entt::entity entity : {a, b}) {
        if (auto* rigid = registry.try_get<RigidBodyComponent>(entity)) {
            rigid->isSleeping = false;
            rigid->sleepTimer = 0.0f;
        }
    }
    return true;
}

bool PhysicsSystem::IsCollisionIgnored(const entt::registry& registry, entt::entity a, entt::entity b) {
    if (a == b || !registry.valid(a) || !registry.valid(b)) return false;
    const auto* exceptions = registry.ctx().find<const CollisionExceptions>();
    if (exceptions == nullptr) return false;
    // A linear find and not a binary search: the vector is a game's few pairs, and one a game wrote to directly without sorting it must not make the answer wrong.
    const uint64_t key = CollisionExceptions::KeyFor(a, b);
    return std::find(exceptions->pairs.begin(), exceptions->pairs.end(), key) != exceptions->pairs.end();
}

// ---- Impulses and kinematic moves (S2) ----------------------------------------------------------------------------------------------------------------------
//
// What the declarations in PhysicsSystem.hpp say, in the solver's own terms: the inverse mass and the lock factors of `inverseMassOf` and `linearFactorOf`, and the inverse inertia of
// `inverseInertiaLocal`, `worldInverseInertia` and `withLocks`, built from the same extents `collect` builds them from, but as if the body were awake. Nothing here is a copy of a
// formula: the one thing mirrored is the extent arithmetic of the gather (the transform's matrix columns and the collider's size), because collect is the hot path and is not refactored.

namespace {

bool finite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// The rigid body that can take an impulse, or null: a live, switched-on entity with a transform and a dynamic body of mass above 0.
RigidBodyComponent* dynamicBodyOf(entt::registry& registry, entt::entity entity) {
    // No entity, a destroyed one or a stale handle fails the first test below: the pools answer for a handle they do not hold (EnTT's `contains` compares the version too).
    if (!registry.all_of<TransformComponent>(entity)) return nullptr;
    auto* body = registry.try_get<RigidBodyComponent>(entity);
    if (body == nullptr || body->isKinematic || !(body->mass > 0.0f)) return nullptr;
    if (Activation::Any(registry) && !Activation::IsActive(registry, entity)) return nullptr;
    return body;
}

} // namespace

bool PhysicsSystem::WorldInverseInertia(entt::registry& registry, entt::entity entity, glm::mat3& outInverseInertia, glm::vec3& outCentre) {
    outInverseInertia = glm::mat3(0.0f);
    outCentre = glm::vec3(0.0f);
    auto* transform = registry.try_get<TransformComponent>(entity);
    auto* rigid = registry.try_get<RigidBodyComponent>(entity);
    if (transform == nullptr || rigid == nullptr) return false;

    // The collider the solver gathers for this entity, in its precedence: a box, else a capsule, else a sphere; a hull only when it has none of those and no terrain.
    Shape shape = Shape::Box;
    glm::vec3 half(0.5f);
    glm::vec3 localCenter(0.0f);
    const ConvexDecomposition* hull = nullptr;
    if (const auto* box = registry.try_get<BoxColliderComponent>(entity)) {
        half = box->size * 0.5f;
        localCenter = box->center;
    } else if (const auto* capsule = registry.try_get<CapsuleColliderComponent>(entity)) {
        shape = Shape::Capsule;
        half = glm::vec3(capsule->radius, capsule->height * 0.5f, capsule->radius);
        localCenter = capsule->center;
    } else if (const auto* sphere = registry.try_get<SphereColliderComponent>(entity)) {
        shape = Shape::Sphere;
        half = glm::vec3(sphere->radius);
        localCenter = sphere->center;
    } else if (const auto* authored = registry.try_get<ConvexHullColliderComponent>(entity); authored != nullptr && !registry.all_of<HeightfieldColliderComponent>(entity)) {
        hull = ConvexHullCache::For(registry).Get(registry, entity, *authored);
        if (hull == nullptr) return false;
        shape = Shape::Hull;
    } else if (CompoundCollider::Active(registry, entity)) {
        const auto& compound = registry.get<CompoundColliderComponent>(entity);
        if (CompoundCollider::Count(compound) == 0) return false;
        const glm::mat4 entityWorld = parentWorldMatrix(registry, entity) * transform->getModelMatrix();
        const CompoundCollider::MassProps mass = CompoundCollider::Mass(compound, entityWorld, rigid->mass);
        RigidBodyComponent awake = *rigid;
        awake.isSleeping = false;
        Body locks;
        setLocks(locks, rigid);
        outInverseInertia = withLocks(locks, compoundInverseInertia(&awake, mass.inertia));
        outCentre = rigid->isKinematic ? glm::vec3(entityWorld[3]) : mass.centre;
        return true;
    } else {
        return false;
    }

    const glm::mat4 parentWorld = parentWorldMatrix(registry, entity);
    const glm::mat4 world = parentWorld * transform->getModelMatrix();

    glm::vec3 axes[3];
    glm::vec3 localHalfExtent(0.5f);
    float radius = 0.5f;
    glm::vec3 centre(world[3]);
    glm::mat3 basis(1.0f);
    for (int axis = 0; axis < 3; ++axis) {
        const glm::vec3 column = glm::vec3(world[axis]);
        const float length = glm::length(column);
        axes[axis] = length > 1e-6f ? column / length : glm::vec3(axis == 0, axis == 1, axis == 2);
        basis[axis] = axes[axis];
        if (shape != Shape::Hull) localHalfExtent[axis] = half[axis] * length;
    }
    if (shape == Shape::Hull) {
        const glm::vec3 localMin = hull->boundsMin();
        const glm::vec3 localMax = hull->boundsMax();
        for (int axis = 0; axis < 3; ++axis) localHalfExtent[axis] = (localMax[axis] - localMin[axis]) * 0.5f * glm::length(glm::vec3(world[axis]));
        centre = glm::vec3(world[3]) + glm::vec3(world * glm::vec4((localMin + localMax) * 0.5f, 0.0f));
    } else if (localCenter != glm::vec3(0.0f)) {
        centre += glm::vec3(world * glm::vec4(localCenter, 0.0f));
    }
    if (shape == Shape::Sphere) {
        radius = std::max({localHalfExtent.x, localHalfExtent.y, localHalfExtent.z});
    } else if (shape == Shape::Capsule) {
        radius = std::max(localHalfExtent.x, localHalfExtent.z);   // (the tensor takes the larger of the half height and the radius itself)
    }

    // A sleeper's tensor is stored as zero while it sleeps and recomputed on the step that wakes it: this is the one it will have.
    RigidBodyComponent awake = *rigid;
    awake.isSleeping = false;
    Body locks;
    setLocks(locks, rigid);
    outInverseInertia = withLocks(locks, worldInverseInertia(inverseInertiaLocal(&awake, shape == Shape::Hull ? Shape::Box : shape, localHalfExtent, radius), basis));
    outCentre = centre;
    return true;
}

bool PhysicsSystem::AddImpulse(entt::registry& registry, entt::entity entity, const glm::vec3& impulse) {
    RigidBodyComponent* body = dynamicBodyOf(registry, entity);
    if (body == nullptr || !finite3(impulse)) return false;
    body->velocity += impulse * inverseMassOf(body) * linearFactorOf(body);
    return true;
}

bool PhysicsSystem::AddImpulseAtPoint(entt::registry& registry, entt::entity entity, const glm::vec3& impulse, const glm::vec3& worldPoint) {
    RigidBodyComponent* body = dynamicBodyOf(registry, entity);
    if (body == nullptr || !finite3(impulse) || !finite3(worldPoint)) return false;
    glm::mat3 inverseInertia(0.0f);
    glm::vec3 centre(0.0f);
    const bool hasInertia = WorldInverseInertia(registry, entity, inverseInertia, centre);
    body->velocity += impulse * inverseMassOf(body) * linearFactorOf(body);
    if (hasInertia) body->angularVelocity += inverseInertia * glm::cross(worldPoint - centre, impulse);
    return true;
}

bool PhysicsSystem::AddAngularImpulse(entt::registry& registry, entt::entity entity, const glm::vec3& impulse) {
    RigidBodyComponent* body = dynamicBodyOf(registry, entity);
    if (body == nullptr || !finite3(impulse)) return false;
    glm::mat3 inverseInertia(0.0f);
    glm::vec3 centre(0.0f);
    if (WorldInverseInertia(registry, entity, inverseInertia, centre)) body->angularVelocity += inverseInertia * impulse;
    return true;
}

int PhysicsSystem::AddRadialImpulse(entt::registry& registry, const glm::vec3& centre, float radius, float impulseAtCentre, float falloff, uint32_t layerMask) {
    if (!finite3(centre) || !std::isfinite(radius) || !(radius > 0.0f) || !std::isfinite(impulseAtCentre)) return 0;
    const float fall = std::isfinite(falloff) ? std::min(std::max(falloff, 0.0f), 1.0f) : 0.0f;
    QueryFilter filter;
    filter.layerMask = layerMask;
    filter.includeTriggers = false;
    std::vector<entt::entity> found;
    OverlapSphere(registry, centre, radius, found, filter);
    int pushed = 0;
    for (const entt::entity entity : found) {
        PhysicsShape shape;
        glm::vec3 where;
        if (PhysicsShape::OfEntity(registry, entity, shape)) {
            where = shape.centre;
        } else {
            const glm::mat4 entityWorld = parentWorldMatrix(registry, entity) * registry.get<TransformComponent>(entity).getModelMatrix();
            // A compound is pushed away from its centre of mass (HP12); anything else from its origin.
            where = CompoundCollider::Active(registry, entity)
                        ? CompoundCollider::Mass(registry.get<CompoundColliderComponent>(entity), entityWorld, 0.0f).centre
                        : glm::vec3(entityWorld[3]);
        }
        const glm::vec3 offset = where - centre;
        const float distance = glm::length(offset);
        const glm::vec3 direction = distance > 1.0e-6f ? offset / distance : glm::vec3(0.0f, 1.0f, 0.0f);
        const float weight = std::min(std::max(1.0f - fall * (distance / radius), 0.0f), 1.0f);
        if (!(weight > 0.0f)) continue;
        if (AddImpulse(registry, entity, direction * (impulseAtCentre * weight))) ++pushed;
    }
    return pushed;
}

bool PhysicsSystem::MoveKinematic(entt::registry& registry, entt::entity entity, const glm::vec3& worldTarget, float dt) {
    auto* transform = registry.try_get<TransformComponent>(entity);
    auto* rigid = registry.try_get<RigidBodyComponent>(entity);
    if (transform == nullptr || rigid == nullptr || !rigid->isKinematic) return false;
    if (!finite3(worldTarget) || !std::isfinite(dt)) return false;

    const auto* hierarchy = registry.try_get<HierarchyComponent>(entity);
    if (hierarchy == nullptr || hierarchy->parent == entt::null || !registry.valid(hierarchy->parent)) {
        // Unparented: the expression a game that moves its platforms by hand writes, on float vec3, in this order, with the `dt <= 0` guard.
        rigid->velocity = dt > 0.0f ? (worldTarget - transform->position) / dt : glm::vec3(0.0f);
        transform->position = worldTarget;
        return true;
    }
    // Parented: the world delta, carried into the parent's space the way the solver carries a velocity (the parent's matrix is the per-frame cache, one step stale).
    const glm::mat4 parentWorld = parentWorldMatrix(registry, entity);
    const glm::vec3 worldPosition = glm::vec3(parentWorld * glm::vec4(transform->position, 1.0f));
    const glm::vec3 delta = worldTarget - worldPosition;
    rigid->velocity = dt > 0.0f ? delta / dt : glm::vec3(0.0f);
    transform->position += glm::inverse(glm::mat3(parentWorld)) * delta;
    return true;
}

void PhysicsSystem::CollectIgnoredPartners(const entt::registry& registry, entt::entity entity, std::vector<entt::entity>& out) {
    if (entity == entt::null || !registry.valid(entity)) return;
    const size_t first = out.size();
    if (const auto* exceptions = registry.ctx().find<const CollisionExceptions>()) {
        for (const uint64_t key : exceptions->pairs) {
            const auto low = static_cast<entt::entity>(static_cast<uint32_t>(key & 0xFFFFFFFFull));
            const auto high = static_cast<entt::entity>(static_cast<uint32_t>(key >> 32));
            if (low == high) continue;
            const entt::entity other = low == entity ? high : (high == entity ? low : static_cast<entt::entity>(entt::null));
            if (other != entt::null && registry.valid(other)) out.push_back(other);
        }
    }
    // The solver's joint rule: an enabled, unbroken joint that does not let its bodies collide holds the pair apart, unless either end is switched off (then the joint is ignored).
    const bool anyInactive = Activation::Any(registry);
    for (const entt::entity jointEntity : registry.view<const JointComponent>()) {
        const auto& joint = registry.get<const JointComponent>(jointEntity);
        if (!joint.enabled || joint.broken || joint.collideConnected) continue;
        if (joint.connectedBody == entt::null || !registry.valid(joint.connectedBody)) continue;
        if (anyInactive && (!Activation::IsActive(registry, jointEntity) || !Activation::IsActive(registry, joint.connectedBody))) continue;
        if (jointEntity == entity) out.push_back(joint.connectedBody);
        else if (joint.connectedBody == entity) out.push_back(jointEntity);
    }
    std::sort(out.begin() + static_cast<std::ptrdiff_t>(first), out.end());
    out.erase(std::unique(out.begin() + static_cast<std::ptrdiff_t>(first), out.end()), out.end());
}

namespace {

// The world height of the lowest point of the collider the solver uses, for the ground plane under PhysicsSettings::groundPlaneUsesShapes, placed as the solver
// places it (ColliderGeometry for the box, sphere and capsule; the world matrix for the hull and the mesh; PlaceField for terrain and tile maps). `bottom` is
// written only when there is a shape to measure: a body with no collider, and one whose asset did not load, keep the unit box; a compound has its own rule.
void lowestPointOfCollider(entt::registry& registry, entt::entity entity, const glm::mat4& world, float& bottom) {
    // A box of local space placed as terrain is: the eight corners, the lowest of them (exact while upright).
    const auto lowestCorner = [&world](const glm::vec3& low, const glm::vec3& high) {
        const ColliderGeometry::FieldPlacement placed = ColliderGeometry::PlaceField(world);
        float lowest = std::numeric_limits<float>::max();
        for (int corner = 0; corner < 8; ++corner) {
            const glm::vec3 local((corner & 1) != 0 ? high.x : low.x, (corner & 2) != 0 ? high.y : low.y, (corner & 4) != 0 ? high.z : low.z);
            lowest = std::min(lowest, placed.at(local).y);
        }
        return lowest;
    };
    const auto lowestVertex = [&world](const std::vector<glm::vec3>& vertices, float low) {
        const glm::mat3 basis(world);
        for (const glm::vec3& vertex : vertices) low = std::min(low, world[3].y + (basis * vertex).y);
        return low;
    };

    switch (ColliderGeometry::KindOf(registry, entity)) {
    case ColliderGeometry::Kind::Box: {
        const auto placed = ColliderGeometry::PlaceBox(world, registry.get<BoxColliderComponent>(entity));
        bottom = placed.centre.y - (std::fabs(placed.halfAxes[0].y) + std::fabs(placed.halfAxes[1].y) + std::fabs(placed.halfAxes[2].y));
        return;
    }
    case ColliderGeometry::Kind::Sphere: {
        const auto placed = ColliderGeometry::PlaceSphere(world, registry.get<SphereColliderComponent>(entity));
        bottom = placed.centre.y - placed.radius;
        return;
    }
    case ColliderGeometry::Kind::Capsule: {
        const auto placed = ColliderGeometry::PlaceCapsule(world, registry.get<CapsuleColliderComponent>(entity));
        bottom = std::min(placed.a.y, placed.b.y) - placed.radius;
        return;
    }
    case ColliderGeometry::Kind::Hull: {
        const ConvexDecomposition* hull = ConvexHullCache::For(registry).Get(registry, entity, registry.get<ConvexHullColliderComponent>(entity));
        if (hull == nullptr) return;
        float low = std::numeric_limits<float>::max();
        for (const ConvexHull& piece : hull->pieces()) low = lowestVertex(piece.vertices(), low);
        if (low < std::numeric_limits<float>::max()) bottom = low;
        return;
    }
    case ColliderGeometry::Kind::Mesh: {
        const TriangleMesh* mesh = MeshColliderCache::For(registry).Get(registry, entity, registry.get<MeshColliderComponent>(entity));
        if (mesh == nullptr || mesh->vertices().empty()) return;
        bottom = lowestVertex(mesh->vertices(), std::numeric_limits<float>::max());
        return;
    }
    case ColliderGeometry::Kind::Heightfield: {
        const Heightfield* field = HeightfieldCache::For(registry).Get(registry.get<HeightfieldColliderComponent>(entity));
        if (field != nullptr) bottom = lowestCorner(field->LocalMin(), field->LocalMax());
        return;
    }
    case ColliderGeometry::Kind::None: {
        const auto* tiles = registry.try_get<TilemapComponent>(entity);
        const auto* collider = registry.try_get<TilemapColliderComponent>(entity);
        if (tiles != nullptr && collider != nullptr && TileGrid::Valid(*tiles, *collider)) {
            bottom = lowestCorner(TileGrid::LocalMin(*tiles, *collider), TileGrid::LocalMax(*tiles, *collider));
        }
        return;
    }
    case ColliderGeometry::Kind::Compound:
        return;
    }
}

} // namespace

float PhysicsSystem::CombineRestitution(float a, float b) { return combineRestitution(a, b); }
float PhysicsSystem::CombineFriction(float a, float b) { return combineFriction(a, b); }

void PhysicsSystem::Update(entt::registry& registry, float deltaTime,
                           std::vector<Contact>* outContacts, std::vector<Contact>* outApproaching) {
    if (outContacts) outContacts->clear();
    if (outApproaching) outApproaching->clear();
    if (deltaTime <= 0.0f) return;

    // What this step did, for whoever asked (core/SimCounts.hpp). Absent for a game that never asked, which then pays
    // this one lookup and nothing else; written AT THE POINT each number is known, so the early return further down
    // reports what the step had learnt by then. Nothing here reads a value back: the step is the step it was without it.
    SimCounts* const sim = registry.ctx().find<SimCounts>();
    if (sim) ++sim->physicsSteps;

    // Gravity and the ground plane come from the scene, not from a constant in
    // this file. A scene that has never heard of them gets the defaults, which
    // is why nothing had to be changed to install them.
    static const PhysicsSettings kDefaults;
    const PhysicsSettings* stored = registry.ctx().find<PhysicsSettings>();
    const PhysicsSettings& settings = stored ? *stored : kDefaults;
    // Every pass below whose order reaches a result walks its view through this (card HS18): the view's own order, or stable ids when the scene asks.
    const auto walk = [&](auto view) { return CanonicalOrder::Walk(registry, std::move(view), settings.canonicalOrder); };

    // The solver's tuning numbers, made safe to use ONCE for the step and read only through this copy (52 bytes, never an allocation): the
    // settings come from a scene file, from game code that assigns a whole PhysicsSettings every tick and from the Inspector, which edits the
    // object in place mid-drag, so what is stored here is not known to be a count of at least one or a number at all. At the defaults it is
    // the constants these were, field for field. The sleep speeds are compared squared, as they always were: the same single float product the
    // compiler used to fold, made once a step.
    const SolverSettings solver = settings.solver.Sanitised();
    const float sleepLinearSquared = solver.sleepLinearVelocity * solver.sleepLinearVelocity;
    const float sleepAngularSquared = solver.sleepAngularVelocity * solver.sleepAngularVelocity;

    // ---- Inactive entities (core/Activation.hpp) are not in the world ----
    //
    // Read ONCE for the step: a world that never switches anything off pays this one branch, and every site below tests
    // `anyInactive` before it asks about an entity. An inactive body has no collider in the solver, is not integrated, and
    // joins no pair, so its contacts end and ContactTracker reports Exit on the next tick; a joint is ignored when EITHER end
    // is inactive, exactly as the "partner was destroyed" branch ignores one (a body that hung from an inactive partner falls).
    // Skipping leaves the order of what remains untouched, which is why a world with nothing switched off is bit for bit the
    // world it was (physics_bench's checksums).
    const bool anyInactive = Activation::Any(registry);
    const auto inactive = [&registry, anyInactive](entt::entity entity) {
        return anyInactive && !Activation::IsActive(registry, entity);
    };
    // Whether any collider is a one-way platform (S35), read once: a scene with none pays this one lookup and nothing per pair.
    const bool anyOneWay = registry.storage<OneWayPlatformComponent>().size() > 0;
    const auto jointIsOff = [&registry, &inactive](entt::entity jointEntity, const JointComponent& joint) {
        if (inactive(jointEntity)) return true;
        return joint.connectedBody != entt::null && registry.valid(joint.connectedBody) && inactive(joint.connectedBody);
    };

    // ---- Joints reach across sleep ----
    //
    // Before anything else, so a body woken here is integrated AND gathered
    // this step rather than one behind. A chain whose top link is knocked has
    // to wake all the way down, or half of it hangs frozen in mid-air while the
    // rest swings.
    //
    // The same accepted limitation the contact solver documents: waking travels
    // one link per step, because a body woken here is still motionless while
    // the rest of this loop runs and so does not itself wake its neighbour
    // until the next one. At 60Hz nobody sees a chain wake from the top down.
    {
        // An awake but equally STILL neighbour must not count, exactly as it
        // must not for a contact: two settled links either side of a joint
        // would otherwise hold each other awake forever, which is the usual way
        // a sleep implementation ends up never sleeping at all.
        const auto stirring = [&](const RigidBodyComponent* rigid) {
            if (!rigid) return false;
            if (rigid->isKinematic) return true;   // moved by code the solver cannot see
            if (rigid->isSleeping) return false;
            return glm::dot(rigid->velocity, rigid->velocity) >= sleepLinearSquared ||
                   glm::dot(rigid->angularVelocity, rigid->angularVelocity) >= sleepAngularSquared;
        };

        for (auto entity : walk(registry.view<JointComponent>())) {
            const auto& joint = registry.get<JointComponent>(entity);
            if (!joint.enabled) continue;
            if (jointIsOff(entity, joint)) continue;
            if (joint.connectedBody == entt::null) continue;   // the world never stirs
            if (!registry.valid(joint.connectedBody)) continue;

            auto* here = registry.try_get<RigidBodyComponent>(entity);
            auto* there = registry.try_get<RigidBodyComponent>(joint.connectedBody);

            if (here && here->isSleeping && stirring(there)) {
                here->isSleeping = false;
                here->sleepTimer = 0.0f;
            }
            if (there && there->isSleeping && stirring(here)) {
                there->isSleeping = false;
                there->sleepTimer = 0.0f;
            }
        }
    }

    // ---- Bodies that move after the solve (RigidBodyComponent::integrateAfterSolve) ----
    //
    // Box2D's order for the bodies that ask for it. The integrate loop below
    // still gives such a body its gravity, its damping and its axis locks, but
    // leaves its rotation and position to be advanced from the velocity the
    // solve leaves it. They are collected there and applied here, once, by the
    // two places a step can end: after the solve (before the joints are checked
    // for breaking), or on the early return when there is nothing to solve - a
    // body that touches nothing and hangs from nothing is still moved by its
    // velocity, or it would never move at all in a scene with no contacts.
    //
    // A list that lives for this call and no longer: nothing is kept between
    // steps, and an empty one costs nothing, which is what every scene that
    // never sets the flag has.
    struct DeferredMove {
        entt::entity entity;
        glm::mat3 worldToLocal; // as the integrate loop saw its parent, which has not moved on since
    };
    std::vector<DeferredMove> deferredMoves;

    // The turn of a body: a dynamic compound (HP12) turns about its centre of mass, so the origin is moved to keep that point where the linear motion has it
    // (not along a locked axis). Everything else turns about its origin, exactly as it always did.
    const auto turnBody = [&](entt::entity entity, TransformComponent& transform, RigidBodyComponent& body, const glm::mat4& parentWorld, const glm::mat3& worldToLocal) {
        if (!CompoundCollider::Active(registry, entity)) {
            advanceRotation(transform, body, deltaTime);
            return;
        }
        const glm::vec3 local = CompoundCollider::Mass(registry.get<CompoundColliderComponent>(entity), parentWorld * transform.getModelMatrix(), 0.0f).localCentre;
        const glm::vec3 before = glm::mat3(parentWorld * transform.getModelMatrix()) * local;
        advanceRotation(transform, body, deltaTime);
        const glm::vec3 after = glm::mat3(parentWorld * transform.getModelMatrix()) * local;
        transform.position += worldToLocal * ((before - after) * linearFactorOf(&body));
    };

    const auto applyDeferredMoves = [&]() {
        for (const DeferredMove& move : deferredMoves) {
            auto* transform = registry.try_get<TransformComponent>(move.entity);
            auto* rigidBody = registry.try_get<RigidBodyComponent>(move.entity);
            if (!transform || !rigidBody) continue;
            // The speed limits of a body moved after the solve act on the velocity the solve left it (Box2D's order); the integrate loop leaves them to here.
            if (rigidBody->maxLinearSpeed > 0.0f || rigidBody->maxFallSpeed > 0.0f) clampSpeeds(*rigidBody, settings.gravity);
            if (!rigidBody->freezeRotation) turnBody(move.entity, *transform, *rigidBody, parentWorldMatrix(registry, move.entity), move.worldToLocal);
            transform->position += move.worldToLocal * (rigidBody->velocity * deltaTime);
        }
    };

    // ---- Integrate, and resolve against the world ground plane ----
    auto dynamics = registry.view<TransformComponent, RigidBodyComponent>();
    for (auto entity : dynamics) {
        auto& transform = dynamics.get<TransformComponent>(entity);
        auto& rigidBody = dynamics.get<RigidBodyComponent>(entity);

        // An inactive body is not integrated: it is not in the world.
        if (inactive(entity)) continue;

        // Kinematic bodies are moved by whatever owns them and never sleep.
        if (rigidBody.isKinematic) continue;

        if (rigidBody.isSleeping) {
            // A sleeping body has EXACTLY zero velocity, because that is what
            // was written when it went to sleep and nothing here has touched it
            // since. Anything non-zero was therefore written from outside - a
            // script, the inspector, the time-travel debugger - and is a request
            // to start moving again.
            const bool pushed = glm::dot(rigidBody.velocity, rigidBody.velocity) > 0.0f ||
                                glm::dot(rigidBody.angularVelocity, rigidBody.angularVelocity) > 0.0f;

            // Same argument for the transform: a sleeping body is not integrated,
            // so if it is somewhere else it was put there. Without this an editor
            // gizmo drags a settled crate into the air and it hangs.
            const glm::vec3 drift = glm::abs(transform.position - rigidBody.sleepPosition);
            const bool moved = drift.x > solver.sleepWakeDistance || drift.y > solver.sleepWakeDistance ||
                               drift.z > solver.sleepWakeDistance;

            if (!pushed && !moved) continue;

            rigidBody.isSleeping = false;
            rigidBody.sleepTimer = 0.0f;
        }

        // Whether it has been still long enough to stop simulating.
        //
        // Read BEFORE this step integrates, so the velocity being judged is the
        // one the previous step's solve settled on - which is the whole question
        // being asked. Done here rather than after the solve because Update
        // returns early when there are fewer than two colliders, and a lone body
        // resting on the floor is exactly the case that must still be able to
        // sleep.
        const bool still =
            glm::dot(rigidBody.velocity, rigidBody.velocity) < sleepLinearSquared &&
            glm::dot(rigidBody.angularVelocity, rigidBody.angularVelocity) < sleepAngularSquared;
        // What a neighbour's contact is told about this body (the wake rule below), judged here, before gravity is added.
        rigidBody.stirringAtStepStart = !still;

        if (rigidBody.allowSleep) {
            if (!still) {
                rigidBody.sleepTimer = 0.0f;
            } else {
                rigidBody.sleepTimer += deltaTime;
                if (rigidBody.sleepTimer >= solver.sleepTime) {
                    rigidBody.isSleeping = true;
                    rigidBody.velocity = glm::vec3(0.0f);
                    rigidBody.angularVelocity = glm::vec3(0.0f);
                    rigidBody.sleepPosition = transform.position;
                    continue;
                }
            }
        } else {
            rigidBody.sleepTimer = 0.0f;
        }

        if (rigidBody.useGravity) {
            if (rigidBody.gravityScale != 1.0f) {
                // This body's own pull (S2): the scene's gravity times its scale. A scale that is not a number is the default, and the default runs the line below.
                const float scale = std::isfinite(rigidBody.gravityScale) ? rigidBody.gravityScale : 1.0f;
                rigidBody.velocity += settings.gravity * deltaTime * scale;
            } else {
                rigidBody.velocity += settings.gravity * deltaTime;
            }
        }

        // Not under the ground plane: that is resolved just below, against the
        // position written in this loop, so the move cannot wait for the solve.
        const bool moveAfterSolve = rigidBody.integrateAfterSolve && !settings.hasGroundPlane;

        // Velocity is world space; position is relative to the parent. Without
        // the conversion a parented body drifts along its parent's axes instead
        // of falling straight down.
        const glm::mat4 parentWorld = parentWorldMatrix(registry, entity);
        const glm::mat3 worldToLocal = glm::inverse(glm::mat3(parentWorld));
        // Air resistance. Framerate-independent: a fixed multiplier per step
        // would damp twice as hard at 120Hz as at 60Hz, so the same scene
        // would behave differently on a faster machine.
        if (rigidBody.linearDamping > 0.0f) {
            rigidBody.velocity *= DetMath::pow(std::max(0.0f, 1.0f - rigidBody.linearDamping),
                                           deltaTime);
        }

        // Per-axis locks. The solver never pushes along a locked axis; this takes
        // out what gravity, damping and anything written from outside put there.
        // Skipped outright for a body with no lock, which is every body in every
        // scene written before they existed.
        if (glm::any(rigidBody.lockPosition)) rigidBody.velocity *= linearFactorOf(&rigidBody);

        // The speed limits (S2), after gravity and the locks and before the body is moved. A body that moves after the solve is clamped there, on the velocity the solve leaves it.
        if (!moveAfterSolve && (rigidBody.maxLinearSpeed > 0.0f || rigidBody.maxFallSpeed > 0.0f)) clampSpeeds(rigidBody, settings.gravity);

        if (rigidBody.freezeRotation) {
            rigidBody.angularVelocity = glm::vec3(0.0f);
        } else {
            if (glm::any(rigidBody.lockRotation)) rigidBody.angularVelocity *= angularFactorOf(&rigidBody);
            if (rigidBody.angularDamping > 0.0f) {
                rigidBody.angularVelocity *=
                    DetMath::pow(std::max(0.0f, 1.0f - rigidBody.angularDamping), deltaTime);
            }

            // Integrated as a rotation matrix, written back as Euler angles:
            // see advanceRotation for why. A body that moves after the solve is
            // turned there, by the spin the solve leaves it.
            if (!moveAfterSolve) turnBody(entity, transform, rigidBody, parentWorld, worldToLocal);
        }

        if (moveAfterSolve) {
            deferredMoves.push_back({entity, worldToLocal});
        } else {
            transform.position += worldToLocal * (rigidBody.velocity * deltaTime);
        }

        // The optional world ground plane. Off unless the scene asks for it,
        // which is the whole of the change: it used to be unconditional, so
        // nothing could fall below y = 0 whether or not the scene had a floor,
        // and there was no switch.
        if (!settings.hasGroundPlane) continue;

        // Resolved against the bottom of the collider, not the transform
        // origin. Clamping the origin buried every body by half its height and
        // made it impossible to rest anything below the plane.
        //
        // Measured in WORLD space, through the collider's world bounds. Testing
        // the local position puts the floor wherever the parent happens to be,
        // so a body parented ten units up rested in mid-air and never fell at
        // all.
        glm::vec3 localHalfExtent(0.5f);
        bool isSphere = false;
        if (const auto* box = registry.try_get<BoxColliderComponent>(entity)) {
            localHalfExtent = box->size * 0.5f;
        } else if (const auto* sphere = registry.try_get<SphereColliderComponent>(entity)) {
            localHalfExtent = glm::vec3(sphere->radius);
            isSphere = true;
        }

        const glm::mat4 world = parentWorld * transform.getModelMatrix();

        glm::vec3 centre(0.0f);
        glm::vec3 halfExtent(0.5f);
        worldBounds(world, localHalfExtent, centre, halfExtent);

        // A sphere's size comes from the SCALE, not from the bounding box of a
        // rotated transform - the same argument as the collector below, and the
        // same bug: a ball that had been turned at all rested above the plane by
        // the size of the box that contains it rather than by its own radius,
        // which for a general orientation is up to 1.73 times too high.
        if (isSphere) {
            const glm::mat3 basis(world);
            const float scale = std::max({glm::length(basis[0]), glm::length(basis[1]),
                                          glm::length(basis[2])});
            halfExtent = glm::vec3(localHalfExtent.x * scale);
        }

        float bottom = centre.y - halfExtent.y;
        if (settings.groundPlaneUsesShapes) lowestPointOfCollider(registry, entity, world, bottom);
        // A compound stands on the lowest point of its SOLID parts (HP12): a sensor holds nothing up. A compound of triggers alone is held by them, as a body with one
        // trigger collider is.
        if (CompoundCollider::Active(registry, entity)) {
            const auto& compound = registry.get<CompoundColliderComponent>(entity);
            const std::size_t count = CompoundCollider::Count(compound);
            bool anySolid = false;
            for (std::size_t i = 0; i < count; ++i) anySolid = anySolid || !compound.parts[i].isTrigger;
            bool found = false;
            for (std::size_t i = 0; i < count; ++i) {
                if (anySolid && compound.parts[i].isTrigger) continue;
                const CompoundCollider::Placed placed = CompoundCollider::Place(compound.parts[i], world);
                const float low = placed.centre.y - placed.halfExtent.y;
                bottom = found ? std::min(bottom, low) : low;
                found = true;
            }
        }
        if (bottom < settings.groundPlaneY) {
            transform.position +=
                worldToLocal * glm::vec3(0.0f, settings.groundPlaneY - bottom, 0.0f);

            // Only reflect when actually moving into the plane. Inverting
            // unconditionally re-launched bodies that were already rising.
            if (rigidBody.velocity.y < 0.0f) {
                rigidBody.velocity.y = -rigidBody.velocity.y *
                    std::clamp(rigidBody.restitution, 0.0f, 0.99f);
                // The rest speed of a body with a stronger pull than the scene's is that much larger (S2): its own approach per step is gravityScale times as fast, and a bounce
                // of 0.3 of it must still be under the speed that is called rest. A scale of 1 or less leaves the number as it was.
                const float restSpeed = rigidBody.gravityScale > 1.0f ? solver.restVelocity * rigidBody.gravityScale : solver.restVelocity;
                if (std::fabs(rigidBody.velocity.y) < restSpeed) {
                    rigidBody.velocity.y = 0.0f;
                }
            }
        }
    }

    // ---- Gather every collider in the scene ----
    //
    // Colliders without a rigid body are included as immovable obstacles, which
    // is how level geometry participates without being simulated. Before this,
    // BoxColliderComponent and SphereColliderComponent were stored, shown in the
    // inspector, serialised - and never tested against anything.
    std::vector<Body> bodies;
    std::vector<Proxy> proxies;
    {
        // An upper bound, since an entity with two colliders is gathered once:
        // one allocation each instead of the doubling walk up to it.
        const size_t colliders = registry.storage<BoxColliderComponent>().size() +
                                 registry.storage<CapsuleColliderComponent>().size() +
                                 registry.storage<SphereColliderComponent>().size() +
                                 registry.storage<ConvexHullColliderComponent>().size() +
                                 registry.storage<HeightfieldColliderComponent>().size() +
                                 registry.storage<TilemapColliderComponent>().size() +
                                 registry.storage<MeshColliderComponent>().size() + compoundParts(registry);
        bodies.reserve(colliders);
        proxies.reserve(colliders);
    }

    const auto collect = [&](entt::entity entity, Shape shape,
                             const glm::vec3& localHalfExtent, bool isTrigger,
                             const glm::vec3& localCenter, uint32_t layer,
                             uint32_t collidesWith) {
        if (inactive(entity)) return;
        auto* transform = registry.try_get<TransformComponent>(entity);
        if (!transform) return;

        auto* rigid = registry.try_get<RigidBodyComponent>(entity);

        Body body;
        body.entity = entity;
        body.shape = shape;
        body.transform = transform;
        body.rigid = rigid;
        body.isTrigger = isTrigger;

        // A sleeping body is immovable until something wakes it. Said once, here,
        // rather than branched on at each use, so every part of the response -
        // positional correction, the constraint list, the impulses - treats it
        // as the static obstacle it is pretending to be with no further changes.
        body.inverseMass = (rigid && rigid->isSleeping)
                               ? 0.0f
                               : inverseMassOf(rigid);
        setLocks(body, rigid);

        const glm::mat4 parentWorld = parentWorldMatrix(registry, entity);
        const glm::mat4 world = parentWorld * transform->getModelMatrix();
        body.worldToLocal = glm::inverse(glm::mat3(parentWorld));

        worldBounds(world, localHalfExtent, body.centre, body.halfExtent);

        // The box's own frame. The columns of the world matrix carry rotation
        // AND scale, so the length of each is that axis's scale - which has to
        // come out into the half extent, or a scaled crate collides at its
        // unscaled size.
        for (int axis = 0; axis < 3; ++axis) {
            const glm::vec3 column = glm::vec3(world[axis]);
            const float length = glm::length(column);
            body.axes[axis] = length > 1e-6f ? column / length : glm::vec3(axis == 0, axis == 1, axis == 2);
            body.localHalfExtent[axis] = localHalfExtent[axis] * length;
        }

        // The offset is in the collider's LOCAL space, so it goes through the
        // same world matrix the extents did - rotating the entity has to swing
        // the offset with it, or a door's collider stays on the wrong side.
        // Direction only, hence the w = 0.
        if (localCenter != glm::vec3(0.0f)) {
            body.centre += glm::vec3(world * glm::vec4(localCenter, 0.0f));
        }

        if (shape == Shape::Sphere) {
            // From the SCALE, not from the world AABB.
            //
            // A sphere is the same shape whichever way it is turned. The
            // bounding box of a rotated transform is not: worldBounds sums the
            // three scaled axes' contributions to each world axis, which for a
            // rotation of 45 degrees about one axis is 1.41 times the radius and
            // for a general orientation up to 1.73.
            //
            // Read from there, a ROLLING ball grew as it rolled. Slowly,
            // invisibly, and without limit: every step the orientation changed,
            // the "radius" went up by a fraction of a millimetre, the contact
            // pushed the ball that much higher, and the ball ended up hovering
            // further and further above whatever it was rolling on. It never
            // showed because until terrain arrived nothing in the suite rolled -
            // a ball dropped straight onto a box does not turn, and its
            // orientation stays exactly identity.
            //
            // localHalfExtent already carries the per-axis scale and nothing
            // else, which is where a radius has to come from. A non-uniform
            // scale still has to collapse to one number; the largest keeps it
            // conservative, as before.
            body.radius = std::max({body.localHalfExtent.x, body.localHalfExtent.y,
                                    body.localHalfExtent.z});
            body.halfExtent = glm::vec3(body.radius);
        } else if (shape == Shape::Capsule) {
            // localHalfExtent arrives as (radius, height/2, radius), already
            // through the per-axis scale by the loop above. A capsule has one
            // radius, so the two lateral scales collapse to the larger.
            body.radius = std::max(body.localHalfExtent.x, body.localHalfExtent.z);
            const float halfHeight = std::max(body.localHalfExtent.y, body.radius);

            // The straight section. A capsule shorter than twice its radius is a
            // sphere, which falls out as a segment of zero length rather than
            // needing to be rejected.
            body.halfSegment = std::max(halfHeight - body.radius, 0.0f);

            // The exact bound of a capsule, not the bound of the box that holds
            // it: the two end spheres, swept along the axis. worldBounds gave
            // the enclosing box's AABB, which for a capsule lying diagonally is
            // noticeably larger than it needs to be.
            body.halfExtent = glm::abs(body.axes[1]) * body.halfSegment + glm::vec3(body.radius);

            // What the inertia is built from, in the capsule's own frame.
            body.localHalfExtent = glm::vec3(body.radius, halfHeight, body.radius);
        }

        body.min = body.centre - body.halfExtent;
        body.max = body.centre + body.halfExtent;

        // From the same extents the collision uses, and in the same frame.
        //
        // The tensor is built in the box's OWN axes and then rotated into the
        // world by them, which is the pair of things that has to agree with the
        // narrowphase. It did not used to: the tensor came from the world
        // AABB with no rotation applied, which was right while box-box collided
        // as its bounding box and became wrong the moment SAT started
        // colliding the box itself. A crate rotated 45 degrees about Y has an
        // AABB 1.41 times wider than it is, so it was roughly twice as hard to
        // turn as the identical crate sitting square - the same object, two
        // different masses, decided by which way it happened to be facing.
        //
        // A sphere is isotropic, so this costs it nothing either way.
        body.inverseInertia = withLocks(body, worldInverseInertia(
            inverseInertiaLocal(rigid, shape, body.localHalfExtent, body.radius),
            body.axes));

        // How far this body travels in one step. The broadphase bound is
        // expanded by it so a pair that will meet during the step is found
        // BEFORE they touch - a projectile crossing a wall between two frames is
        // never a candidate pair otherwise, and nothing downstream gets a chance
        // to stop it.
        glm::vec3 sweep(0.0f);
        if (presentsVelocity(rigid, body)) {
            sweep = glm::abs(rigid->velocity) * deltaTime;
        }
        body.sweep = sweep;

        Proxy proxy;
        proxy.entity = entity;
        proxy.index = bodies.size();
        proxy.min = body.min - sweep;
        proxy.max = body.max + sweep;
        // The TRUE mass, not the zeroed one above. The broadphase drops a pair
        // where both sides are immovable, so handing it the pretence would stop
        // a sleeping body's contacts being reported at all - every settled body
        // would fire a spurious exit at whatever is watching the contact list,
        // and a trigger volume would forget about anything that fell asleep
        // inside it. Sleeping removes the response, not the report.
        proxy.inverseMass = inverseMassOf(rigid);
        proxy.isTrigger = isTrigger;
        proxy.layer = layer;
        proxy.collidesWith = collidesWith;
        proxy.hasBody = rigid != nullptr;

        bodies.push_back(body);
        proxies.push_back(proxy);
    };

    for (auto entity : walk(registry.view<BoxColliderComponent>())) {
        const auto& box = registry.get<BoxColliderComponent>(entity);
        collect(entity, Shape::Box, box.size * 0.5f, box.isTrigger,
                box.center, box.layer, box.collidesWith);
    }
    for (auto entity : walk(registry.view<CapsuleColliderComponent>())) {
        if (registry.all_of<BoxColliderComponent>(entity)) continue;
        const auto& capsule = registry.get<CapsuleColliderComponent>(entity);
        collect(entity, Shape::Capsule,
                glm::vec3(capsule.radius, capsule.height * 0.5f, capsule.radius),
                capsule.isTrigger, capsule.center, capsule.layer, capsule.collidesWith);
    }
    for (auto entity : walk(registry.view<SphereColliderComponent>())) {
        // An entity carrying more than one collider would otherwise be added
        // twice and then collide with itself. Box wins, then capsule, then
        // sphere, then heightfield - one order, stated once, and the queries
        // below repeat it.
        if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent>(entity)) continue;
        const auto& sphere = registry.get<SphereColliderComponent>(entity);
        collect(entity, Shape::Sphere, glm::vec3(sphere.radius), sphere.isTrigger,
                sphere.center, sphere.layer, sphere.collidesWith);
    }

    // Hulls. Gathered on their own because the collider's SIZE is the asset's,
    // not a number on the component: everything else here is described by an
    // extent somebody typed, and a hull is described by the mesh.
    ConvexHullCache::For(registry).Trim();
    for (auto entity : walk(registry.view<ConvexHullColliderComponent>())) {
        if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent,
                            SphereColliderComponent, HeightfieldColliderComponent>(entity)) {
            continue;
        }
        if (inactive(entity)) continue;

        auto* transform = registry.try_get<TransformComponent>(entity);
        if (!transform) continue;

        const auto& authored = registry.get<ConvexHullColliderComponent>(entity);
        const ConvexDecomposition* hull =
            ConvexHullCache::For(registry).Get(registry, entity, authored);
        if (!hull) continue;

        auto* rigid = registry.try_get<RigidBodyComponent>(entity);

        const glm::mat4 parentWorld = parentWorldMatrix(registry, entity);
        const glm::mat4 world = parentWorld * transform->getModelMatrix();

        Body body;
        body.entity = entity;
        body.shape = Shape::Hull;
        body.transform = transform;
        body.rigid = rigid;
        body.isTrigger = authored.isTrigger;
        body.pieces = hull;
        body.hullBasis = glm::mat3(world);
        body.worldToLocal = glm::inverse(glm::mat3(parentWorld));
        body.inverseMass = (rigid && rigid->isSleeping) ? 0.0f : inverseMassOf(rigid);
        setLocks(body, rigid);

        // The hull's own origin is wherever the asset had it, which is not
        // necessarily its middle - so the bounds go through the world matrix
        // the way a box collider's `center` offset does, or the broadphase bound
        // sits off to one side of the shape it is meant to hold.
        const glm::vec3 localMin = hull->boundsMin();
        const glm::vec3 localMax = hull->boundsMax();
        worldBounds(world, (localMax - localMin) * 0.5f, body.centre, body.halfExtent);
        body.centre += glm::vec3(world * glm::vec4((localMin + localMax) * 0.5f, 0.0f));

        // The inertia of the box that contains it, which over-estimates how
        // hard a hull is to turn by however much the hull is smaller than its
        // bounds. Wrong in the stable direction, and the alternative - the real
        // tensor of a polyhedron - is an integral over its tetrahedra that
        // nothing else here would use.
        for (int axis = 0; axis < 3; ++axis) {
            const glm::vec3 column = glm::vec3(world[axis]);
            const float length = glm::length(column);
            body.axes[axis] = length > 1e-6f ? column / length
                                             : glm::vec3(axis == 0, axis == 1, axis == 2);
            body.localHalfExtent[axis] = (localMax[axis] - localMin[axis]) * 0.5f * length;
        }
        body.inverseInertia = withLocks(body, worldInverseInertia(
            inverseInertiaLocal(rigid, Shape::Box, body.localHalfExtent, body.radius), body.axes));

        glm::vec3 sweep(0.0f);
        if (presentsVelocity(rigid, body)) sweep = glm::abs(rigid->velocity) * deltaTime;
        body.sweep = sweep;

        body.min = body.centre - body.halfExtent;
        body.max = body.centre + body.halfExtent;

        Proxy proxy;
        proxy.entity = entity;
        proxy.index = bodies.size();
        proxy.min = body.min - sweep;
        proxy.max = body.max + sweep;
        proxy.inverseMass = inverseMassOf(rigid);
        proxy.isTrigger = authored.isTrigger;
        proxy.layer = authored.layer;
        proxy.collidesWith = authored.collidesWith;
        proxy.hasBody = rigid != nullptr;

        bodies.push_back(body);
        proxies.push_back(proxy);
    }

    // Terrain. Gathered on its own rather than through `collect`, because
    // almost nothing it needs is what `collect` computes: the grid's bounds are
    // not centred on the entity, its mass is zero whatever the scene says, and
    // the narrowphase wants the grid's frame rather than an oriented box.
    // Before the loop, never inside it: Trim frees every grid the cache holds,
    // and the bodies below keep pointers into them for the rest of the step.
    HeightfieldCache::For(registry).Trim();

    for (auto entity : walk(registry.view<HeightfieldColliderComponent>())) {
        if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent,
                            SphereColliderComponent>(entity)) continue;
        if (inactive(entity)) continue;

        auto* transform = registry.try_get<TransformComponent>(entity);
        if (!transform) continue;

        const auto& terrain = registry.get<HeightfieldColliderComponent>(entity);
        const Heightfield* field = HeightfieldCache::For(registry).Get(terrain);
        if (!field) continue;

        const glm::mat4 parentWorld = parentWorldMatrix(registry, entity);
        const glm::mat4 world = parentWorld * transform->getModelMatrix();

        Body body;
        body.entity = entity;
        body.shape = Shape::Heightfield;
        body.transform = transform;
        // Looked up, not assumed absent: the wake-up below asks every body for
        // one, and terrain carrying a RigidBodyComponent answered then too.
        body.rigid = registry.try_get<RigidBodyComponent>(entity);
        body.isTrigger = terrain.isTrigger;
        body.field = field;
        body.fieldOrigin = glm::vec3(world[3]);
        body.worldToLocal = glm::inverse(glm::mat3(parentWorld));

        // Immovable whatever else is on the entity. A RigidBodyComponent
        // attached to terrain would otherwise make the ground fall, and nothing
        // about that reads as a mistake in an inspector.
        body.inverseMass = 0.0f;
        body.inverseInertia = glm::mat3(0.0f);

        float largestScale = 0.0f;
        for (int axis = 0; axis < 3; ++axis) {
            const glm::vec3 column = glm::vec3(world[axis]);
            const float length = glm::length(column);
            body.axes[axis] = length > 1e-6f ? column / length
                                             : glm::vec3(axis == 0, axis == 1, axis == 2);
            largestScale = std::max(largestScale, length);
        }
        body.fieldScale = largestScale > 1e-6f ? largestScale : 1.0f;

        // The grid's local bounds are NOT centred on the origin - a 64-wide
        // field spans -32 to +31 - so the offset to the middle of them goes
        // through the world matrix exactly the way a box collider's `center`
        // does. Skip it and the broadphase bound sits half a cell off, which
        // loses the pair at one edge of the terrain and invents one at the other.
        const glm::vec3 localMin = field->LocalMin();
        const glm::vec3 localMax = field->LocalMax();
        worldBounds(world, (localMax - localMin) * 0.5f, body.centre, body.halfExtent);
        body.centre += glm::vec3(world * glm::vec4((localMin + localMax) * 0.5f, 0.0f));

        body.min = body.centre - body.halfExtent;
        body.max = body.centre + body.halfExtent;

        Proxy proxy;
        proxy.entity = entity;
        proxy.index = bodies.size();
        proxy.min = body.min;
        proxy.max = body.max;
        proxy.inverseMass = 0.0f;
        proxy.isTrigger = terrain.isTrigger;
        proxy.layer = terrain.layer;
        proxy.collidesWith = terrain.collidesWith;
        // hasBody stays false: terrain is immovable whatever else is on its entity (see the body's inverse mass above), and never a body in the sense the broadphase asks.

        bodies.push_back(body);
        proxies.push_back(proxy);
    }

    // Tilemap colliders (S35). One proxy for a whole map, the bounds of the grid the narrowphase collides: a map of 65,536 cells is one entry here, and what a
    // body costs is the cells under it (TileGrid). The last of the one-collider precedence: an entity with a box, capsule, sphere, hull or heightfield collider
    // is that and not a grid. The frame is the heightfield's and so is the scale rule (the largest axis, one number, so that a cell stays a unit square), but the
    // bounds are the grid's own: the world box of the uniform-scale frame the narrowphase works in, which is also what the queries use, so that a non-uniformly scaled
    // map is where it collides and the broadphase does not lose a pair at one edge.
    for (auto entity : walk(registry.view<TilemapColliderComponent>())) {
        if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent, ConvexHullColliderComponent,
                            HeightfieldColliderComponent>(entity)) continue;
        if (inactive(entity)) continue;

        auto* transform = registry.try_get<TransformComponent>(entity);
        const auto* tiles = registry.try_get<TilemapComponent>(entity);
        if (!transform || !tiles) continue;

        const auto& tileCollider = registry.get<TilemapColliderComponent>(entity);
        if (!TileGrid::Valid(*tiles, tileCollider)) continue;

        const glm::mat4 parentWorld = parentWorldMatrix(registry, entity);
        const glm::mat4 world = parentWorld * transform->getModelMatrix();

        Body body;
        body.entity = entity;
        body.shape = Shape::TileGrid;
        body.transform = transform;
        body.rigid = registry.try_get<RigidBodyComponent>(entity);
        body.isTrigger = tileCollider.isTrigger;
        body.tiles = tiles;
        body.tileCollider = &tileCollider;
        body.fieldOrigin = glm::vec3(world[3]);
        body.worldToLocal = glm::inverse(glm::mat3(parentWorld));

        // Immovable whatever else is on the entity, as terrain is.
        body.inverseMass = 0.0f;
        body.inverseInertia = glm::mat3(0.0f);

        float largestScale = 0.0f;
        for (int axis = 0; axis < 3; ++axis) {
            const glm::vec3 column = glm::vec3(world[axis]);
            const float length = glm::length(column);
            body.axes[axis] = length > 1e-6f ? column / length : glm::vec3(axis == 0, axis == 1, axis == 2);
            largestScale = std::max(largestScale, length);
        }
        body.fieldScale = largestScale > 1e-6f ? largestScale : 1.0f;

        const glm::vec3 localMin = TileGrid::LocalMin(*tiles, tileCollider);
        const glm::vec3 localMax = TileGrid::LocalMax(*tiles, tileCollider);
        const glm::vec3 localCentre = (localMin + localMax) * 0.5f;
        const glm::vec3 localHalf = (localMax - localMin) * 0.5f * body.fieldScale;
        body.centre = body.fieldOrigin + body.axes * (localCentre * body.fieldScale);
        body.halfExtent = glm::abs(body.axes[0]) * localHalf.x + glm::abs(body.axes[1]) * localHalf.y + glm::abs(body.axes[2]) * localHalf.z;

        body.min = body.centre - body.halfExtent;
        body.max = body.centre + body.halfExtent;

        Proxy proxy;
        proxy.entity = entity;
        proxy.index = bodies.size();
        proxy.min = body.min;
        proxy.max = body.max;
        proxy.inverseMass = 0.0f;
        proxy.isTrigger = tileCollider.isTrigger;
        proxy.layer = tileCollider.layer;
        proxy.collidesWith = tileCollider.collidesWith;
        // hasBody stays false, as for terrain: a map is level geometry whatever else is on its entity.

        bodies.push_back(body);
        proxies.push_back(proxy);
    }

    // Triangle meshes (HP11), after every other collider so that no pair of them is moved: a mesh is appended, and the broadphase breaks its ties on the
    // index. The last of the one-collider precedence: an entity with any other collider is that and not a mesh. Static whatever else is on the entity, as
    // terrain is, and more so: no rigid body is looked up, so a contact reads no velocity from it and it wakes nothing.
    std::vector<MeshCollision::Placed> placedMeshes;
    MeshColliderCache::Stats* meshStats = nullptr;
    if (auto* counted = registry.ctx().find<MeshColliderCache>()) counted->lastStep = {};
    if (auto meshes = registry.view<MeshColliderComponent>(); !meshes.empty()) {
        MeshColliderCache& cache = MeshColliderCache::For(registry);
        meshStats = &cache.lastStep;
        cache.Trim();
        for (auto entity : walk(meshes)) {
            if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent, ConvexHullColliderComponent,
                                HeightfieldColliderComponent, TilemapColliderComponent>(entity)) continue;
            if (inactive(entity)) continue;

            auto* transform = registry.try_get<TransformComponent>(entity);
            if (!transform) continue;

            const auto& collider = registry.get<MeshColliderComponent>(entity);
            const TriangleMesh* mesh = cache.Get(registry, entity, collider);
            if (!mesh) continue;

            const glm::mat4 parentWorld = parentWorldMatrix(registry, entity);
            const glm::mat4 world = parentWorld * transform->getModelMatrix();

            MeshCollision::Placed placed;
            if (!MeshCollision::Place(*mesh, world, collider.doubleSided, placed)) continue;   // a scale of zero has no triangles
            cache.lastStep.trianglesGathered += mesh->triangles().size();

            Body body;
            body.entity = entity;
            body.shape = Shape::Mesh;
            body.transform = transform;
            body.isTrigger = collider.isTrigger;
            body.placed = placedMeshes.size();
            body.worldToLocal = glm::inverse(glm::mat3(parentWorld));
            body.inverseMass = 0.0f;
            body.inverseInertia = glm::mat3(0.0f);
            for (int axis = 0; axis < 3; ++axis) {
                const glm::vec3 column = glm::vec3(world[axis]);
                const float length = glm::length(column);
                body.axes[axis] = length > 1e-6f ? column / length : glm::vec3(axis == 0, axis == 1, axis == 2);
            }

            const glm::vec3 localMin = mesh->boundsMin();
            const glm::vec3 localMax = mesh->boundsMax();
            worldBounds(world, (localMax - localMin) * 0.5f, body.centre, body.halfExtent);
            body.centre += glm::vec3(world * glm::vec4((localMin + localMax) * 0.5f, 0.0f));
            body.min = body.centre - body.halfExtent;
            body.max = body.centre + body.halfExtent;

            Proxy proxy;
            proxy.entity = entity;
            proxy.index = bodies.size();
            proxy.min = body.min;
            proxy.max = body.max;
            proxy.inverseMass = 0.0f;
            proxy.isTrigger = collider.isTrigger;
            proxy.layer = collider.layer;
            proxy.collidesWith = collider.collidesWith;
            // hasBody stays false, as for terrain and maps: level geometry, whatever else is on its entity.

            placedMeshes.push_back(placed);
            bodies.push_back(body);
            proxies.push_back(proxy);
        }
    }

    // COMPOUNDS (HP12), LAST, so that no other body's place in the list moves: one body per part, all sharing the entity's rigid body, mass and inertia.
    for (auto entity : walk(registry.view<CompoundColliderComponent>())) {
        if (!CompoundCollider::Active(registry, entity) || inactive(entity)) continue;
        auto* transform = registry.try_get<TransformComponent>(entity);
        if (!transform) continue;
        const auto& compound = registry.get<CompoundColliderComponent>(entity);
        const size_t count = CompoundCollider::Count(compound);
        if (count == 0) continue;

        auto* rigid = registry.try_get<RigidBodyComponent>(entity);
        const glm::mat4 parentWorld = parentWorldMatrix(registry, entity);
        const glm::mat4 world = parentWorld * transform->getModelMatrix();
        const CompoundCollider::MassProps mass = CompoundCollider::Mass(compound, world, rigid ? rigid->mass : 0.0f);
        const bool dynamic = rigid && !rigid->isKinematic;

        // Awake, then asleep: a sleeper is immovable until something wakes it, which puts these back.
        RigidBodyComponent awake;
        if (rigid) awake = *rigid;
        awake.isSleeping = false;
        const glm::mat3 inertia = compoundInverseInertia(rigid ? &awake : nullptr, mass.inertia);
        const bool sleeping = rigid && rigid->isSleeping;

        const size_t first = bodies.size();
        for (size_t i = 0; i < count; ++i) {
            const ColliderPart& part = compound.parts[i];
            const CompoundCollider::Placed placed = CompoundCollider::Place(part, world);

            Body body;
            body.entity = entity;
            body.shape = part.shape == ColliderPart::Shape::Sphere ? Shape::Sphere : part.shape == ColliderPart::Shape::Capsule ? Shape::Capsule : Shape::Box;
            body.transform = transform;
            body.rigid = rigid;
            body.isTrigger = part.isTrigger;
            body.inverseMass = sleeping ? 0.0f : inverseMassOf(rigid);
            setLocks(body, rigid);
            body.worldToLocal = glm::inverse(glm::mat3(parentWorld));
            body.centre = placed.centre;
            body.halfExtent = placed.halfExtent;
            body.axes = placed.axes;
            body.localHalfExtent = placed.localHalfExtent;
            body.radius = placed.radius;
            body.halfSegment = placed.halfSegment;
            body.min = body.centre - body.halfExtent;
            body.max = body.centre + body.halfExtent;
            body.awakeInverseInertia = withLocks(body, inertia);
            body.inverseInertia = sleeping ? glm::mat3(0.0f) : body.awakeInverseInertia;
            body.massCentre = dynamic ? mass.centre : glm::vec3(world[3]);
            body.part = static_cast<uint32_t>(i);
            body.surface = part.surface;
            body.partFirst = first;
            body.partCount = count;
            const glm::vec3 sweep = presentsVelocity(rigid, body) ? glm::abs(rigid->velocity) * deltaTime : glm::vec3(0.0f);
            body.sweep = sweep;

            Proxy proxy;
            proxy.entity = entity;
            proxy.index = bodies.size();
            proxy.min = body.min - sweep;
            proxy.max = body.max + sweep;
            proxy.inverseMass = inverseMassOf(rigid);
            proxy.isTrigger = part.isTrigger;
            proxy.layer = part.layer;
            proxy.collidesWith = part.collidesWith;
            proxy.hasBody = rigid != nullptr;

            bodies.push_back(body);
            proxies.push_back(proxy);
        }
    }

    // Every single collider turns about its own centre (HP12): the same float as `centre`, moved with it.
    for (Body& body : bodies) {
        if (body.part == kNoPart) body.massCentre = body.centre;
    }

    // The gather is complete: what the step has to work with, by kind. Gauges, assigned (SimCounts).
    if (sim) {
        sim->colliders = static_cast<uint32_t>(bodies.size());
        sim->staticBodies = sim->kinematicBodies = sim->awakeBodies = sim->sleepingBodies = 0;
        for (const Body& body : bodies) {
            if (body.part != kNoPart && &body != &bodies[body.partFirst]) continue;   // a compound's other parts are the same body
            if (!body.rigid) ++sim->staticBodies;
            else if (body.rigid->isKinematic) ++sim->kinematicBodies;
            else if (body.rigid->isSleeping) ++sim->sleepingBodies;
            else ++sim->awakeBodies;
        }
    }

    // NOT an early return any more, and this is the change joints needed.
    //
    // A pendulum is one collider on a static anchor, and a bob on a rope may
    // have no collider at all - so both "fewer than two bodies" and "no pairs
    // touching" are ordinary states for a scene that still has constraints to
    // solve. The loops below do nothing when the lists are empty, and there is
    // one combined return further down once both are built.
    std::vector<std::pair<size_t, size_t>> pairs;
    if (bodies.size() >= 2) SweepAndPrune(proxies, pairs);
    if (sim) sim->broadphasePairs += static_cast<uint32_t>(pairs.size());

    // ---- Narrowphase and response ----
    // One entry per contact POINT, not per pair.
    //
    // A face-to-face rest between two boxes is up to four points, and resolving
    // it as one is what leaves a crate balanced on a single spot in its own
    // footprint, free to rotate about it. The SAT narrowphase has been
    // producing these points since it landed; this is the first thing to
    // consume them.
    constexpr size_t kNoContact = static_cast<size_t>(-1);
    struct Constraint {
        size_t bodyA{0};
        size_t bodyB{0};
        glm::vec3 normal{0.0f, 1.0f, 0.0f};
        glm::vec3 armA{0.0f};
        glm::vec3 armB{0.0f};

        // Computed once, from the velocities as they were BEFORE any impulse.
        // Recomputing restitution per iteration feeds the solver its own output
        // and a resting stack slowly climbs.
        float targetVelocity{0.0f};
        float normalMass{0.0f};

        // Accumulated across iterations and clamped to stay non-negative, so
        // the contact can only ever push. Without the accumulator, N iterations
        // apply N full impulses and everything launches.
        float normalImpulse{0.0f};

        // Friction acts along TWO tangent axes that are FIXED when the constraint is
        // built, each with its own SIGNED accumulator clamped to +-(friction x the
        // accumulated normal impulse) - Box2D's solver, whose tangent is
        // cross(normal, 1) for the contact's life. Deriving the axis again on every
        // pass from the contact's current sliding direction, with one unsigned
        // accumulator, was the engine's friction until this was written: after a pass
        // overshot (a box at rest is overshot by the point solved before it) the
        // sliding direction reversed, so the new axis was the opposite one and the
        // accumulator, already at its clamp, had nothing left to undo it with. A box
        // lying on a floor at a combined friction of 0.4 to 0.6 was walked sideways
        // for ever at 5.7 to 8.8 units a second, awake; at 0.1 to 0.3 it slid a few
        // units and stopped, and at 0.6 and over it held, which is why a game that
        // wanted a barrel to slide had to give every body a friction of 1.
        glm::vec3 tangent1{1.0f, 0.0f, 0.0f};
        glm::vec3 tangent2{0.0f, 0.0f, 1.0f};
        float tangentMass1{0.0f};
        float tangentMass2{0.0f};
        float tangentImpulse1{0.0f};
        float tangentImpulse2{0.0f};

        float friction{0.0f};

        // Which entry of the caller's contact list this constraint's normal impulse is added into once the solve is done (Contact::impulse), or kNoContact for a
        // constraint made from a contact that was not reported: a speculative pair, or any pair when the caller asked for no list.
        size_t contactIndex{kNoContact};
    };
    std::vector<Constraint> constraints;
    constraints.reserve(pairs.size() * 2);

    // The pairs a joint holds together and does not want colliding.
    //
    // Gathered here rather than filtered inside SweepAndPrune because that is a
    // pure function over proxies with no registry to ask, and is exposed for
    // testing on exactly that basis. This changes MEMBERSHIP only: the order the
    // broadphase emits pairs in is left as it was, which the sort up there is so
    // careful about for determinism.
    const auto pairKey = [](entt::entity lhs, entt::entity rhs) -> unsigned long long {
        const auto low = static_cast<unsigned int>(lhs < rhs ? lhs : rhs);
        const auto high = static_cast<unsigned int>(lhs < rhs ? rhs : lhs);
        return (static_cast<unsigned long long>(high) << 32) | low;
    };
    std::vector<unsigned long long> jointedApart;
    for (auto entity : registry.view<JointComponent>()) {
        const auto& joint = registry.get<JointComponent>(entity);
        if (!joint.enabled || joint.broken || joint.collideConnected) continue;
        if (jointIsOff(entity, joint)) continue;
        if (joint.connectedBody == entt::null || !registry.valid(joint.connectedBody)) continue;
        jointedApart.push_back(pairKey(entity, joint.connectedBody));
    }

    // The pairs a game told to pass through each other (PhysicsSystem::IgnoreCollision) join them, and are skipped the same way, before anything is worked out for them.
    // The context survives registry.clear(), so first drop every pair that holds a handle that is no longer valid: a destroyed entity's exception must not outlive it, and
    // the entity that recycles its slot has another version and is not in it. What is left keeps its sorted, unique order (a game that wrote the vector by hand is
    // sorted here rather than trusted: this is what makes the binary search below sound).
    if (auto* exceptions = registry.ctx().find<CollisionExceptions>(); exceptions != nullptr && !exceptions->pairs.empty()) {
        auto& ignored = exceptions->pairs;   // not `pairs`: the broad phase's list of that name is in scope here, and a name that hides another is a warning on MSVC (C4456)
        // A pair of an entity with ITSELF is dropped with the stale ones: IgnoreCollision refuses it and the solver can never meet a body with itself, but a game that wrote
        // the vector by hand can leave one, and it would otherwise be kept (and hashed) as state that means nothing.
        ignored.erase(std::remove_if(ignored.begin(), ignored.end(), [&registry](uint64_t key) {
                          const auto low = static_cast<uint32_t>(key & 0xFFFFFFFFull);
                          const auto high = static_cast<uint32_t>(key >> 32);
                          return low == high || !registry.valid(static_cast<entt::entity>(high)) || !registry.valid(static_cast<entt::entity>(low));
                      }),
                      ignored.end());
        if (!std::is_sorted(ignored.begin(), ignored.end()) || std::adjacent_find(ignored.begin(), ignored.end()) != ignored.end()) {
            std::sort(ignored.begin(), ignored.end());
            ignored.erase(std::unique(ignored.begin(), ignored.end()), ignored.end());
        }
        jointedApart.insert(jointedApart.end(), ignored.begin(), ignored.end());
    }
    std::sort(jointedApart.begin(), jointedApart.end());

    // Wakes `sleeper` if `other` is something that can disturb it, and does it
    // IN PLACE, restoring the mass properties that were zeroed while it slept.
    //
    // In place because one step of latency is not a small difference here: the
    // positional correction separates the pair on the step of the impact, so by
    // the next step there is no contact left and the body that was hit never
    // receives the impulse at all. A ball would bounce off a sleeping crate and
    // leave it sitting exactly where it was.
    const auto wake = [&](Body& sleeper, const Body& other) {
        auto* rigid = sleeper.rigid;
        if (!rigid) return;

        // Static level geometry wakes nothing. Resting on the floor is the
        // reason to sleep, not a reason to stay awake.
        const auto* otherRigid = other.rigid;
        if (!otherRigid) return;

        if (otherRigid->isKinematic) {
            // A kinematic body is moved by code the solver cannot see. The
            // contact reads the velocity its owner writes, but nothing here can
            // know that velocity is about to change - a lift stops, a platform
            // turns back - so nothing resting on one is allowed to sleep at all:
            // the timer below is reset every step the contact lasts.
        } else {
            if (otherRigid->isSleeping) return;

            // An awake but equally still neighbour must NOT count, or two crates
            // settling side by side hold each other awake forever, which is the
            // usual way a sleep implementation ends up never sleeping. "Still" is
            // what the neighbour's velocity was when the step began: by now its
            // gravity for this step is in the live velocity (0.16 m/s at 60 Hz, over
            // the 0.05 threshold), and judged on that every awake body that rests on
            // anything is moving, which is exactly the stack that never slept.
            const bool moving = otherRigid->stirringAtStepStart;
            if (!moving) return;
        }

        rigid->sleepTimer = 0.0f;
        if (!rigid->isSleeping) return;
        rigid->isSleeping = false;

        // The same expressions collect uses, own-axes extent and orientation
        // included. Passing the world AABB extent here instead would quietly
        // give a woken body a different inertia from an identical one that
        // never slept, and nothing would ever report it.
        if (sleeper.part != kNoPart) {
            for (size_t i = sleeper.partFirst; i < sleeper.partFirst + sleeper.partCount; ++i) {
                bodies[i].inverseMass = inverseMassOf(rigid);
                bodies[i].inverseInertia = bodies[i].awakeInverseInertia;
            }
            return;
        }
        sleeper.inverseMass = inverseMassOf(rigid);
        sleeper.inverseInertia = withLocks(sleeper, worldInverseInertia(
            inverseInertiaLocal(rigid, sleeper.shape, sleeper.localHalfExtent, sleeper.radius),
            sleeper.axes));
    };

    // A push moves the whole entity: its one body, or every part of a compound.
    const auto moveParts = [&](Body& body, const glm::vec3& shift) {
        if (body.part == kNoPart) {
            body.centre += shift;
            body.massCentre += shift;
            return;
        }
        for (size_t i = body.partFirst; i < body.partFirst + body.partCount; ++i) {
            bodies[i].centre += shift;
            bodies[i].massCentre += shift;
        }
    };

    // Overlaps reported to a trigger, counted here and handed to SimCounts after the loop.
    uint32_t triggerOverlaps = 0;

    // One collector for every mesh pair of the step.
    MeshCollision::Collector meshContacts;

    // HP8: each ragdoll bone resting in level geometry this step, with the way out of it, in pair order. Read by the joint position pass below. Empty unless a
    // game asked for it (RagdollSettings::keepLimbsOutOfLevel).
    const RagdollSettings* ragdollSettings = registry.ctx().find<RagdollSettings>();
    const bool keepLimbsOut = ragdollSettings != nullptr && ragdollSettings->keepLimbsOutOfLevel;
    std::vector<std::pair<std::size_t, glm::vec3>> rests;
    const float pullLength = glm::length(settings.gravity);
    const glm::vec3 up = pullLength > 0.0f ? settings.gravity * (-1.0f / pullLength) : glm::vec3(0.0f, 1.0f, 0.0f);
    const auto floorLike = [&up](const glm::vec3& out) { return glm::dot(out, up) > kFloorCos; };

    for (const auto& [pi, pj] : pairs) {
        Body& a = bodies[proxies[pi].index];
        Body& b = bodies[proxies[pj].index];

        // A joint is the more specific statement about how these two are
        // related, so it wins over the contact. Jointed bodies are normally
        // built overlapping - a hinge sits inside the frame it swings on - and
        // left colliding, the solver shoves them apart every step while the
        // joint pulls them back: a platform that climbs out of its own pivot.
        if (!jointedApart.empty() &&
            std::binary_search(jointedApart.begin(), jointedApart.end(), pairKey(a.entity, b.entity))) {
            continue;
        }

        // A trigger pair that nobody asked about. A trigger is REPORTED and never resolved: it leaves this loop at the `continue` below the report before it wakes
        // anything, corrects anything or makes a constraint, and the loop only reads bodies, so a trigger pair writes nothing but the lists and the step's counts.
        // With neither list given and no SimCounts to feed (`sim`: its triggerOverlaps counts the same overlaps) the narrowphase would be work with no reader.
        if ((a.isTrigger || b.isTrigger) && !outContacts && !outApproaching && !sim) continue;

        glm::vec3 normal(0.0f, 1.0f, 0.0f);
        float penetration = 0.0f;
        glm::vec3 point = (a.centre + b.centre) * 0.5f;
        bool hit = false;

        // A speculative contact is a pair that is APART but closing fast enough
        // to meet inside this step. `penetration` is negative for one, and it
        // must not be pushed apart or reported as an overlap - the bodies are
        // not touching yet.
        bool speculative = false;

        // Where this pair touches. One entry for the shapes that produce a
        // single point, up to four for a box face resting on a box face.
        glm::vec3 manifoldPoints[CollisionSAT::kMaxContactPoints];
        int manifoldCount = 0;

        // One normal per POINT, which only terrain needs. Two boxes touching
        // face to face really do share a normal, and so do a capsule's two ends
        // resting on one flat surface; a capsule lying across a ridge does not,
        // and holding both its ends to the ridge's average would push each of
        // them into the ground on its own side.
        glm::vec3 manifoldNormals[CollisionSAT::kMaxContactPoints];
        bool perPointNormals = false;

        // And one depth per point, which only a triangle mesh needs: a body resting on a floor can be a gap short of the wall it is pushed against,
        // and one allowance for the pair would stop it at the floor's distance from the wall.
        float manifoldDepths[CollisionSAT::kMaxContactPoints] = {};
        bool perPointDepths = false;

        // How far this pair can close during the step. Anything further apart
        // than this cannot meet before the next step, so reporting it would only
        // make the solver brake for something it will never reach.
        const float pairMargin = glm::length(a.sweep) + glm::length(b.sweep);

        if (a.shape == Shape::Mesh || b.shape == Shape::Mesh) {
            // A TRIANGLE MESH (HP11) against a shape. Two surfaces are both immovable and never collide: the broadphase has dropped them already unless
            // one is a trigger with a body, which no surface is.
            const bool aSurface = a.shape == Shape::Mesh || a.shape == Shape::Heightfield || a.shape == Shape::TileGrid;
            const bool bSurface = b.shape == Shape::Mesh || b.shape == Shape::Heightfield || b.shape == Shape::TileGrid;
            if (aSurface && bSurface) continue;

            const bool meshIsA = a.shape == Shape::Mesh;
            const Body& level = meshIsA ? a : b;
            const Body& shape = meshIsA ? b : a;
            const MeshCollision::Placed& placed = placedMeshes[level.placed];

            meshContacts.Clear();
            uint64_t* const visits = &meshStats->nodesVisited;   // a mesh pair has a mesh, so the counters are there
            uint64_t* const tests = &meshStats->trianglesTested;
            if (shape.shape == Shape::Hull) {
                const glm::vec3 worldOrigin = glm::vec3(shape.centre) - shape.hullBasis * ((shape.pieces->boundsMin() + shape.pieces->boundsMax()) * 0.5f);
                for (const ConvexHull& piece : shape.pieces->pieces()) {
                    CollisionHull::Instance instance;
                    if (!CollisionHull::MakeInstance(piece, worldOrigin, shape.hullBasis, instance)) continue;
                    meshContacts.Hull(placed, instance, pairMargin, visits, tests);
                }
            } else if (shape.shape == Shape::Box) {
                meshContacts.Hull(placed, CollisionHull::InstanceFromObb(obbOf(shape)), pairMargin, visits, tests);
            } else if (shape.shape == Shape::Sphere) {
                meshContacts.Sphere(placed, shape.centre, shape.radius, pairMargin, visits, tests);
            } else {
                glm::vec3 endA(0.0f);
                glm::vec3 endB(0.0f);
                capsuleEnds(shape, endA, endB);
                meshContacts.Capsule(placed, endA, endB, shape.radius, pairMargin, visits, tests);
            }

            const MeshCollision::Manifold manifold = meshContacts.Reduce();
            if (manifold.count > 0) {
                hit = true;
                perPointNormals = true;
                perPointDepths = true;
                // Deepest first. The normals come out of the mesh toward the shape, which is a-toward-b when the mesh is a.
                const float facing = meshIsA ? 1.0f : -1.0f;
                penetration = manifold.points[0].penetration;
                normal = manifold.points[0].normal * facing;
                speculative = penetration < 0.0f;

                // The centroid of what touches, or of everything when nothing does.
                glm::vec3 centroid(0.0f);
                int touching = 0;
                for (int i = 0; i < manifold.count; ++i) {
                    manifoldPoints[manifoldCount] = manifold.points[static_cast<size_t>(i)].point;
                    manifoldNormals[manifoldCount] = manifold.points[static_cast<size_t>(i)].normal * facing;
                    manifoldDepths[manifoldCount] = manifold.points[static_cast<size_t>(i)].penetration;
                    if (speculative || manifoldDepths[manifoldCount] >= 0.0f) {
                        centroid += manifoldPoints[manifoldCount];
                        ++touching;
                    }
                    ++manifoldCount;
                }
                point = centroid / static_cast<float>(touching);
            }
        } else if (a.shape == Shape::TileGrid || b.shape == Shape::TileGrid) {
            // A TILE GRID against anything (S35), and FIRST in the chain on purpose: the hull branch below is entered by any pair with a hull that is not a
            // heightfield pair and takes every partner that is not a box for a default capsule, so a hull body against a map collided there would be a ball of
            // radius 0.5. Here the hull is the hull. Two surfaces (a grid and a grid, or a grid and terrain) are both immovable and never collide: the broadphase
            // has dropped them already, and this is the guard.
            const bool aSurface = a.shape == Shape::TileGrid || a.shape == Shape::Heightfield;
            const bool bSurface = b.shape == Shape::TileGrid || b.shape == Shape::Heightfield;
            if (aSurface && bSurface) continue;

            const Body& grid = (a.shape == Shape::TileGrid) ? a : b;
            const Body& shape = (a.shape == Shape::TileGrid) ? b : a;
            if (!grid.tiles || !grid.tileCollider) continue;

            // Into the map's own space, where a cell is one unit across, as the heightfield does it.
            const glm::mat3 intoGrid = glm::transpose(grid.axes);
            const float scale = grid.fieldScale;
            const float inverseScale = 1.0f / scale;
            const auto toGrid = [&](const glm::vec3& position) {
                return intoGrid * (position - grid.fieldOrigin) * inverseScale;
            };

            TileGrid::Options tileOptions;
            tileOptions.margin = pairMargin * inverseScale;
            tileOptions.stableContactOrder = settings.stableContactOrder;
            // What a OneWayTop cell asks of the mover (core/OneWay.hpp): its velocity RELATIVE to the map, which for a map that moves (a kinematic lift of one-way cells) is
            // the mover's less the map's, each at the contact as the constraints take it (the component form of the rule does exactly this: velocityAt(mover) -
            // velocityAt(platform)); in the map's own units; and how deep it may begin the step. A map that is not moved presents no velocity, and the arithmetic is the one
            // it was.
            const bool moverMoves = presentsVelocity(shape.rigid, shape);
            const bool mapMoves = presentsVelocity(grid.rigid, grid);
            tileOptions.oneWay.active = true;
            tileOptions.oneWay.moverVelocity = moverMoves ? intoGrid * shape.rigid->velocity * inverseScale : glm::vec3(0.0f);
            tileOptions.oneWay.moverSpin = moverMoves ? intoGrid * shape.rigid->angularVelocity : glm::vec3(0.0f);
            tileOptions.oneWay.moverCentre = toGrid(shape.centre);
            tileOptions.oneWay.surfaceVelocity = mapMoves ? intoGrid * grid.rigid->velocity * inverseScale : glm::vec3(0.0f);
            tileOptions.oneWay.surfaceSpin = mapMoves ? intoGrid * grid.rigid->angularVelocity : glm::vec3(0.0f);
            tileOptions.oneWay.surfaceCentre = toGrid(grid.centre);
            tileOptions.oneWay.dt = deltaTime;
            tileOptions.oneWay.embedLimit = std::max(solver.slop, OneWay::kEmbedLimit) * inverseScale;
            tileOptions.oneWay.riseSpeed = OneWay::kRiseSpeed * inverseScale;

            TileGrid::Manifold local;
            // Where a speculative contact is placed: the shape's own centre, so that the brake of a body about to land on several cells passes through it.
            local.reference = toGrid(shape.centre);
            local.hasReference = true;
            if (shape.shape == Shape::Hull) {
                // Every piece of the hull against the cells, merged into one manifold, as the heightfield does it.
                const glm::vec3 worldOrigin = glm::vec3(shape.centre) - shape.hullBasis * ((shape.pieces->boundsMin() + shape.pieces->boundsMax()) * 0.5f);
                for (const ConvexHull& piece : shape.pieces->pieces()) {
                    CollisionHull::Instance instance;
                    if (!CollisionHull::MakeInstance(piece, toGrid(worldOrigin), intoGrid * shape.hullBasis * inverseScale, instance)) continue;
                    TileGrid::CollideHull(*grid.tiles, *grid.tileCollider, instance, tileOptions, local);
                }
            } else if (shape.shape == Shape::Box) {
                CollisionSAT::Obb box;
                box.centre = toGrid(shape.centre);
                box.halfExtent = shape.localHalfExtent * inverseScale;
                box.axes = intoGrid * shape.axes;
                TileGrid::CollideObb(*grid.tiles, *grid.tileCollider, box, tileOptions, local);
            } else {
                glm::vec3 endA(0.0f);
                glm::vec3 endB(0.0f);
                capsuleEnds(shape, endA, endB);
                TileGrid::CollideCapsule(*grid.tiles, *grid.tileCollider, toGrid(endA), toGrid(endB), shape.radius * inverseScale, tileOptions, local);
            }
            local.Finish();

            if (local.count > 0) {
                hit = true;
                speculative = local.speculative;
                perPointNormals = true;

                // The contact normal comes out of the SURFACE toward the shape: a-toward-b when the grid is a, and the reverse when it is b.
                const float facing = (a.shape == Shape::TileGrid) ? 1.0f : -1.0f;

                glm::vec3 centroid(0.0f);
                float deepest = -std::numeric_limits<float>::max();
                for (int i = 0; i < local.count && manifoldCount < CollisionSAT::kMaxContactPoints; ++i) {
                    const glm::vec3 worldPoint = grid.fieldOrigin + grid.axes * (local.points[i].position * scale);

                    manifoldNormals[manifoldCount] = grid.axes * local.points[i].normal * facing;
                    manifoldPoints[manifoldCount] = worldPoint;
                    ++manifoldCount;

                    centroid += worldPoint;

                    // The deepest point says how far to push and along what; the centroid says where.
                    const float depth = local.points[i].penetration * scale;
                    if (depth > deepest) {
                        deepest = depth;
                        normal = manifoldNormals[manifoldCount - 1];
                    }
                }
                penetration = deepest;
                point = centroid / static_cast<float>(manifoldCount);
            }
        } else if ((a.shape == Shape::Hull || b.shape == Shape::Hull) &&
            a.shape != Shape::Heightfield && b.shape != Shape::Heightfield) {
            // A hull against anything that is not terrain.
            //
            // An oriented box IS the unit cube hull with its half extents on the
            // basis, so box-against-hull goes through the hull path rather than
            // being a fifth pair test with its own bugs.
            const bool hullIsA = a.shape == Shape::Hull;
            const Body& hullBody = hullIsA ? a : b;
            const Body& other = hullIsA ? b : a;

            // A collider is a DECOMPOSITION now, so it can be several convex
            // pieces. Each is tested on its own and every contact is kept with
            // its own normal - which needs nothing new from the solver, because
            // terrain already needed per-point normals and has had them since
            // heightfield collision landed.
            //
            // Keeping them all rather than only the deepest piece is the
            // difference between a chair that rests on its seat AND its legs and
            // one that rocks between them a step at a time.
            //
            // Every piece shares one hull-local origin: the body centre is the
            // centre of the WHOLE decomposition bounds, so subtracting each
            // piece's own centroid instead would stack them on top of each
            // other.
            const glm::vec3 wholeCentroid =
                (hullBody.pieces->boundsMin() + hullBody.pieces->boundsMax()) * 0.5f;
            const glm::vec3 hullOrigin =
                glm::vec3(hullBody.centre) - hullBody.hullBasis * wholeCentroid;

            glm::vec3 centroidSum(0.0f);
            int totalPoints = 0;
            float deepest = -std::numeric_limits<float>::max();
            glm::vec3 deepestNormal(0.0f);
            bool anySpeculative = false;

            const auto keep = [&](const CollisionSAT::Manifold& manifold,
                                  const glm::vec3& pieceNormal) {
                anySpeculative = anySpeculative || manifold.speculative;
                for (int i = 0; i < manifold.pointCount; ++i) {
                    centroidSum += manifold.points[i].position;
                    ++totalPoints;
                    if (manifold.points[i].penetration > deepest) {
                        deepest = manifold.points[i].penetration;
                        deepestNormal = pieceNormal;
                    }
                    if (manifoldCount < CollisionSAT::kMaxContactPoints) {
                        manifoldPoints[manifoldCount] = manifold.points[i].position;
                        manifoldNormals[manifoldCount] = pieceNormal;
                        ++manifoldCount;
                    }
                }
            };

            // The other body's pieces, placed once for this pair (filled by the
            // first piece below that meets a hull).
            std::vector<CollisionHull::Instance> otherInstances;

            for (const ConvexHull& piece : hullBody.pieces->pieces()) {
                CollisionHull::Instance hullInstance;
                if (!CollisionHull::MakeInstance(piece, hullOrigin, hullBody.hullBasis,
                                                 hullInstance)) {
                    continue;
                }

                if (other.shape == Shape::Hull) {
                    // Both sides can be several pieces, so the inner loop is the
                    // other body's. Quadratic in the piece counts, which is what
                    // the cap in ConvexDecomposition bounds.
                    //
                    // The other body's instances are placed ONCE for the pair.
                    // Each is a determinant, an inverse and a transpose of the
                    // same basis, and they were rebuilt for every piece of this
                    // body - P times Q placements where P plus Q would do. The
                    // same inputs give the same bits, so the manifolds are what
                    // they were.
                    if (otherInstances.empty()) {
                        const glm::vec3 otherCentroid =
                            (other.pieces->boundsMin() + other.pieces->boundsMax()) * 0.5f;
                        const glm::vec3 otherOrigin =
                            glm::vec3(other.centre) - other.hullBasis * otherCentroid;
                        otherInstances.reserve(other.pieces->pieces().size());
                        for (const ConvexHull& otherPiece : other.pieces->pieces()) {
                            CollisionHull::Instance placed;
                            // A piece that cannot be placed is skipped, as it
                            // was: an unset hull pointer marks it below.
                            if (!CollisionHull::MakeInstance(otherPiece, otherOrigin,
                                                             other.hullBasis, placed)) {
                                placed.hull = nullptr;
                            }
                            otherInstances.push_back(placed);
                        }
                    }

                    for (const CollisionHull::Instance& otherInstance : otherInstances) {
                        if (otherInstance.hull == nullptr) continue;
                        const CollisionSAT::Manifold pairManifold =
                            CollisionHull::CollideHullHull(hullInstance, otherInstance, pairMargin,
                                                           settings.stableContactOrder);
                        if (!pairManifold.colliding || pairManifold.pointCount == 0) continue;

                        // From a toward b: the manifold speaks from the first
                        // hull, so it is already right when the hull is a.
                        keep(pairManifold, hullIsA ? pairManifold.normal : -pairManifold.normal);
                    }
                    continue;
                }

                CollisionSAT::Manifold manifold;
                bool normalPointsFromHull = true;

                if (other.shape == Shape::Box) {
                    manifold = CollisionHull::CollideHullHull(
                        hullInstance, CollisionHull::InstanceFromObb(obbOf(other)), pairMargin,
                        settings.stableContactOrder);
                } else {
                    glm::vec3 endA(0.0f);
                    glm::vec3 endB(0.0f);
                    capsuleEnds(other, endA, endB);
                    manifold = CollisionHull::CollideCapsuleHull(endA, endB, other.radius,
                                                                 hullInstance, pairMargin);
                    // That one reports from the HULL toward the round shape,
                    // which is what the hull-hull path above already does.
                    normalPointsFromHull = true;
                }

                if (!manifold.colliding || manifold.pointCount == 0) continue;

                glm::vec3 pieceNormal = manifold.normal;
                if (!hullIsA || !normalPointsFromHull) pieceNormal = -pieceNormal;
                keep(manifold, pieceNormal);
            }

            if (totalPoints > 0) {
                hit = true;
                // One normal per contact, filled above, because two pieces of
                // the same collider can face different ways.
                perPointNormals = true;
                normal = deepestNormal;
                penetration = deepest;
                speculative = anySpeculative;
                point = centroidSum / static_cast<float>(totalPoints);
            }
        } else if (a.shape == Shape::Heightfield || b.shape == Shape::Heightfield) {
            // Two of them never collide: both are immovable surfaces, so there
            // is nothing a contact between them could do to either.
            if (a.shape == Shape::Heightfield && b.shape == Shape::Heightfield) continue;

            const Body& terrain = (a.shape == Shape::Heightfield) ? a : b;
            const Body& shape = (a.shape == Shape::Heightfield) ? b : a;
            if (!terrain.field) continue;

            // Into the grid's own space, where a cell is one unit across and
            // the surface is the function Heightfield knows how to answer for.
            // The axes are orthonormal, so the transpose is the inverse.
            const glm::mat3 intoField = glm::transpose(terrain.axes);
            const float scale = terrain.fieldScale;
            const float inverseScale = 1.0f / scale;
            const auto toField = [&](const glm::vec3& position) {
                return intoField * (position - terrain.fieldOrigin) * inverseScale;
            };

            Heightfield::Manifold local;
            if (shape.shape == Shape::Hull) {
                // Every vertex of the hull against the surface, and every vertex
                // of the surface against the hull - the same two halves the box
                // path runs, with the corners read from the hull instead of
                // counted out.
                //
                // This used to collide as the BOX containing the hull, so a
                // wedge on a hill rested on a corner of something nobody could
                // see and floated by the gap between the two.
                //
                // Into the grid's space like every other shape here. A hull's
                // basis carries rotation and scale together, so the field
                // transform composes onto it rather than needing a case of its
                // own - which is exactly why the basis was built that way.
                const glm::vec3 worldOrigin =
                    glm::vec3(shape.centre) -
                    shape.hullBasis *
                        ((shape.pieces->boundsMin() + shape.pieces->boundsMax()) * 0.5f);

                // Every piece against the surface, merged into one manifold.
                // Manifold::Add already keeps the deepest points, so a collider
                // in several parts is held by the parts that are actually
                // touching rather than by whichever was tested first.
                for (const ConvexHull& piece : shape.pieces->pieces()) {
                    CollisionHull::Instance instance;
                    if (!CollisionHull::MakeInstance(piece, toField(worldOrigin),
                                                     intoField * shape.hullBasis * inverseScale,
                                                     instance)) {
                        continue;
                    }
                    const Heightfield::Manifold pieceManifold =
                        terrain.field->CollideHull(instance, pairMargin * inverseScale);
                    for (int i = 0; i < pieceManifold.count; ++i) {
                        local.Add(pieceManifold.points[i]);
                    }
                    // Speculative only while NOTHING is really touching: one
                    // piece in contact makes the whole collider in contact.
                    if (local.count == 0 || !pieceManifold.speculative) {
                        local.speculative = local.speculative && pieceManifold.speculative;
                    }
                }
            } else if (shape.shape == Shape::Box) {
                CollisionSAT::Obb box;
                box.centre = toField(shape.centre);
                box.halfExtent = shape.localHalfExtent * inverseScale;
                box.axes = intoField * shape.axes;
                local = terrain.field->CollideObb(box, pairMargin * inverseScale);
            } else {
                // A sphere is a capsule with no length, exactly as everywhere
                // else here, so this is both round shapes at once.
                glm::vec3 endA(0.0f);
                glm::vec3 endB(0.0f);
                capsuleEnds(shape, endA, endB);
                local = terrain.field->CollideCapsule(toField(endA), toField(endB),
                                                      shape.radius * inverseScale,
                                                      pairMargin * inverseScale);
            }

            if (local.count > 0) {
                hit = true;
                speculative = local.speculative;
                perPointNormals = true;

                // The contact normal comes out of the SURFACE toward the shape,
                // which is a-toward-b when the terrain is a and the reverse
                // when it is b.
                const float facing = (a.shape == Shape::Heightfield) ? 1.0f : -1.0f;

                glm::vec3 centroid(0.0f);
                float deepest = -std::numeric_limits<float>::max();
                for (int i = 0; i < local.count &&
                                manifoldCount < CollisionSAT::kMaxContactPoints; ++i) {
                    const glm::vec3 worldPoint =
                        terrain.fieldOrigin + terrain.axes * (local.points[i].position * scale);

                    manifoldNormals[manifoldCount] = terrain.axes * local.points[i].normal * facing;
                    manifoldPoints[manifoldCount] = worldPoint;
                    ++manifoldCount;

                    centroid += worldPoint;

                    // Same split as box-box: the deepest point says how far to
                    // push and along what, the centroid says where.
                    const float depth = local.points[i].penetration * scale;
                    if (depth > deepest) {
                        deepest = depth;
                        normal = manifoldNormals[manifoldCount - 1];
                    }
                }
                penetration = deepest;
                point = centroid / static_cast<float>(manifoldCount);
            }
        } else if (a.shape == Shape::Box && b.shape == Shape::Box) {
            // SAT over fifteen axes, against the boxes' own frames rather than
            // their world AABBs. The manifold can carry up to four points; the
            // solver still resolves one, so the deepest is used - the extra
            // points are what a warm-started multi-iteration solver will need,
            // and generating them now keeps that change to the solver alone.
            const CollisionSAT::Manifold manifold =
                CollisionSAT::CollideObbObb(obbOf(a), obbOf(b), pairMargin);
            if (manifold.colliding && manifold.pointCount > 0) {
                hit = true;
                normal = manifold.normal;

                // The CENTROID of the manifold, with the DEEPEST penetration.
                //
                // Two different questions. How far to push is set by the worst
                // point, or the deepest corner stays inside. Where to push is
                // the centre of the touching region, because the solver still
                // applies one impulse per pair: at a corner that impulse is a
                // torque about the centre of mass, and a crate resting flat
                // spins up out of nothing. Measured at 0.32 rad/s before this,
                // against a test that allows 0.05.
                //
                // Averaging is what a four-point manifold would achieve anyway
                // once the solver can apply all four with accumulated impulses.
                // Until then this is the same answer arrived at more cheaply,
                // and it is why the manifold's extra points are generated but
                // not yet consumed.
                glm::vec3 centroid(0.0f);
                float deepest = manifold.points[0].penetration;
                for (int i = 0; i < manifold.pointCount; ++i) {
                    centroid += manifold.points[i].position;
                    deepest = std::max(deepest, manifold.points[i].penetration);
                }
                penetration = deepest;
                point = centroid / static_cast<float>(manifold.pointCount);
                speculative = manifold.speculative;

                // Every point becomes its own velocity constraint. The centroid
                // above is still what the positional correction uses, because
                // pushing out once per point would move the body four times as
                // far as the overlap requires.
                for (int i = 0; i < manifold.pointCount; ++i) {
                    manifoldPoints[manifoldCount++] = manifold.points[i].position;
                    if (manifoldCount >= CollisionSAT::kMaxContactPoints) break;
                }
            }
        } else if (a.shape == Shape::Box || b.shape == Shape::Box) {
            // One box and one round thing. Solved with the box as the reference
            // and the normal flipped when the box is b, so there is one
            // implementation rather than two that can disagree about which face
            // a corner belongs to.
            const Body& box = (a.shape == Shape::Box) ? a : b;
            const Body& round = (a.shape == Shape::Box) ? b : a;

            glm::vec3 roundA(0.0f);
            glm::vec3 roundB(0.0f);
            capsuleEnds(round, roundA, roundB);

            const CollisionSAT::Manifold manifold = CollisionSAT::CollideCapsuleObb(
                roundA, roundB, round.radius, obbOf(box), pairMargin);

            if (manifold.colliding && manifold.pointCount > 0) {
                hit = true;
                normal = manifold.normal;
                speculative = manifold.speculative;

                // Same split as box-box: the deepest point says how far to push,
                // the centroid says where. A capsule lying along a surface is
                // held by both its ends, and one impulse at the average of them
                // is what stops it rocking about a single spot in between.
                glm::vec3 centroid(0.0f);
                float deepest = manifold.points[0].penetration;
                for (int i = 0; i < manifold.pointCount; ++i) {
                    centroid += manifold.points[i].position;
                    deepest = std::max(deepest, manifold.points[i].penetration);
                    manifoldPoints[manifoldCount++] = manifold.points[i].position;
                }
                penetration = deepest;
                point = centroid / static_cast<float>(manifold.pointCount);

                if (a.shape != Shape::Box) normal = -normal;
            }
        } else {
            // Two round things. A sphere is a capsule with no length, so this is
            // sphere-sphere, capsule-sphere and capsule-capsule at once.
            glm::vec3 firstA(0.0f);
            glm::vec3 firstB(0.0f);
            glm::vec3 secondA(0.0f);
            glm::vec3 secondB(0.0f);
            capsuleEnds(a, firstA, firstB);
            capsuleEnds(b, secondA, secondB);

            hit = CollisionSAT::CollideCapsuleCapsule(firstA, firstB, a.radius,
                                                      secondA, secondB, b.radius,
                                                      normal, penetration, point, pairMargin);
            speculative = hit && penetration < 0.0f;
        }

        if (!hit) continue;

        const bool isTrigger = a.isTrigger || b.isTrigger;

        // A ONE-WAY PLATFORM (S35: any collider with an OneWayPlatformComponent; a tile's OneWayTop cell was asked inside the grid's own narrowphase) keeps or drops the
        // contact it has just been found in, BEFORE it is reported or resolved, so that a body passing through it emits no contact. The predicate is
        // core/OneWay.hpp's, the one the character controller asks of its casts. Not for a trigger: a trigger reports and resolves nothing, and which side a
        // mover came from is no part of it. Read only when the scene has one.
        if (anyOneWay && !isTrigger) {
            const auto rejects = [&](const Body& platform, const Body& mover, const glm::vec3& towardMover) {
                const auto* one = registry.try_get<OneWayPlatformComponent>(platform.entity);
                if (one == nullptr) return false;
                const glm::vec3 side = platform.axes * one->normal;
                const float sideLength = glm::length(side);
                if (!(sideLength > 1e-6f)) return false;   // a platform with no side to stand on has no rule
                // Each body's velocity AT THE CONTACT, its spin included: a crate that lands off-centre has a centre that rises and a corner that is still sinking, and it is
                // the corner that is in the platform.
                const auto velocityAt = [&point](const Body& body) {
                    if (!presentsVelocity(body.rigid, body)) return glm::vec3(0.0f);
                    return body.rigid->velocity + glm::cross(body.rigid->angularVelocity, point - body.massCentre);
                };
                return !OneWay::AcceptsContact(side / sideLength, towardMover, velocityAt(mover) - velocityAt(platform), penetration, deltaTime,
                                               std::max(solver.slop, OneWay::kEmbedLimit));
            };
            if (rejects(a, b, normal) || rejects(b, a, -normal)) continue;
        }

        // Only real overlaps are reported. A speculative pair has not touched,
        // so announcing it would fire a trigger volume for something that is
        // still on its way and may yet be stopped by something else.
        size_t reported = kNoContact;
        if (outContacts && !speculative) {
            Contact contact;
            contact.a = a.entity;
            contact.b = b.entity;
            contact.normal = normal;
            contact.penetration = penetration;
            contact.isTrigger = isTrigger;
            contact.point = point;
            contact.approachSpeed = closingSpeed(a, b, point, normal);
            contact.partA = a.part;
            contact.partB = b.part;
            contact.surfaceA = a.surface != kDefaultSurface ? a.surface : SurfaceOf(registry, a.entity);
            contact.surfaceB = b.surface != kDefaultSurface ? b.surface : SurfaceOf(registry, b.entity);
            reported = outContacts->size();
            outContacts->push_back(contact);
        }
        if (isTrigger && !speculative) ++triggerOverlaps;

        // A pair that is apart and about to touch, for whoever asked (Update's outApproaching), pushed BEFORE the trigger exit below so a trigger's approach
        // is in it too. Its penetration is the negative gap, and its approach speed is the pre-brake one: this is the step the solver is about to brake it in.
        if (outApproaching && speculative) {
            Contact contact;
            contact.a = a.entity;
            contact.b = b.entity;
            contact.normal = normal;
            contact.penetration = penetration;
            contact.isTrigger = isTrigger;
            contact.point = point;
            contact.approachSpeed = closingSpeed(a, b, point, normal);
            contact.partA = a.part;
            contact.partB = b.part;
            contact.surfaceA = a.surface != kDefaultSurface ? a.surface : SurfaceOf(registry, a.entity);
            contact.surfaceB = b.surface != kDefaultSurface ? b.surface : SurfaceOf(registry, b.entity);
            outApproaching->push_back(contact);
        }

        // A trigger reports the overlap and lets the body pass through, which is
        // the entire point of marking a collider as one.
        if (isTrigger) continue;

        // Before anything reads the masses, because waking restores them. A body
        // woken here is dynamic for THIS step's solve.
        //
        // Accepted limitation: a body woken this way still has zero velocity
        // while this step's pairs are being walked, so it does not itself wake
        // ITS sleeping neighbours until the next step. A toppled stack therefore
        // wakes one layer per step rather than all at once, which at 60Hz is not
        // something anyone sees.
        wake(a, b);
        wake(b, a);

        const float inverseSum = a.inverseMass + b.inverseMass;
        if (inverseSum <= 0.0f) continue;

        auto* transformA = a.transform;
        auto* transformB = b.transform;
        if (!transformA || !transformB) continue;

        // Positional correction, shared out by inverse mass so the heavier body
        // moves less and an immovable one does not move at all.
        // Never for a speculative contact: there is nothing to push out of.
        //
        // A locked axis takes no share: each body presents its inverse mass ALONG
        // the normal, and its push is masked by its factor - position and the
        // cached centre both, or the bounds disagree with the body.
        const float alongSum = linearInverseMass(a, normal) + linearInverseMass(b, normal);
        const float correctable =
            (speculative || alongSum <= 0.0f) ? 0.0f : std::max(penetration - solver.slop, 0.0f);
        if (correctable > 0.0f) {
            const glm::vec3 push = normal * (correctable * solver.correction / alongSum);
            transformA->position -= a.worldToLocal * (push * a.inverseMass * a.linearFactor);
            transformB->position += b.worldToLocal * (push * b.inverseMass * b.linearFactor);

            // Keep the cached bounds honest for the pairs still to be resolved
            // this step, or a body wedged between two others gets pushed twice
            // as far as it should be.
            const glm::vec3 shiftA = -normal * (correctable * solver.correction / alongSum) * a.inverseMass * a.linearFactor;
            const glm::vec3 shiftB = normal * (correctable * solver.correction / alongSum) * b.inverseMass * b.linearFactor;
            moveParts(a, shiftA);
            moveParts(b, shiftB);
        }

        if (keepLimbsOut && !speculative && penetration > solver.slop) {
            if (isLevelGeometry(b) && floorLike(-normal) && registry.all_of<RagdollBoneComponent>(a.entity)) rests.emplace_back(proxies[pi].index, -normal);
            if (isLevelGeometry(a) && floorLike(normal) && registry.all_of<RagdollBoneComponent>(b.entity)) rests.emplace_back(proxies[pj].index, normal);
        }

        auto* rigidA = a.rigid;
        auto* rigidB = b.rigid;

        // Shapes other than box-box report one point; the box path filled the
        // array above.
        if (manifoldCount == 0) {
            manifoldPoints[0] = point;
            manifoldCount = 1;
        }

        // Every path but terrain's produces one normal for the whole manifold.
        if (!perPointNormals) {
            for (int i = 0; i < manifoldCount; ++i) manifoldNormals[i] = normal;
        }

        // A rigid body carries its own material. A collider without one takes
        // its PhysicsMaterialComponent's, and the constants only when it has
        // neither - so a scene that uses none steps exactly as it did.
        const auto* materialA = rigidA ? nullptr : registry.try_get<PhysicsMaterialComponent>(a.entity);
        const auto* materialB = rigidB ? nullptr : registry.try_get<PhysicsMaterialComponent>(b.entity);
        const float bounceA = rigidA ? rigidA->restitution : (materialA ? materialA->restitution : solver.defaultRestitution);
        const float bounceB = rigidB ? rigidB->restitution : (materialB ? materialB->restitution : solver.defaultRestitution);
        const float gripA = rigidA ? rigidA->friction : (materialA ? materialA->friction : solver.defaultFriction);
        const float gripB = rigidB ? rigidB->friction : (materialB ? materialB->friction : solver.defaultFriction);
        const float grip = combineFriction(gripA, gripB);

        for (int pointIndex = 0; pointIndex < manifoldCount; ++pointIndex) {
            // A speculative point is apart; the allowance is how fast it may still close without going through. A mesh says it point by point, every
            // other shape for the pair.
            const bool pointSpeculative = perPointDepths ? manifoldDepths[pointIndex] < 0.0f : speculative;
            const float pointDepth = perPointDepths ? manifoldDepths[pointIndex] : penetration;
            const float allowedApproach = pointSpeculative ? (-pointDepth / deltaTime) : 0.0f;

            Constraint constraint;
            constraint.bodyA = proxies[pi].index;
            constraint.bodyB = proxies[pj].index;
            constraint.contactIndex = reported;
            constraint.normal = manifoldNormals[pointIndex];
            constraint.armA = manifoldPoints[pointIndex] - a.massCentre;
            constraint.armB = manifoldPoints[pointIndex] - b.massCentre;
            constraint.friction = grip;

            // Effective mass along the normal, including how hard each body is
            // to turn about this contact. The linear term alone applies an
            // impulse far too large for a glancing hit near a corner.
            const glm::vec3 angularA = glm::cross(
                a.inverseInertia * glm::cross(constraint.armA, constraint.normal), constraint.armA);
            const glm::vec3 angularB = glm::cross(
                b.inverseInertia * glm::cross(constraint.armB, constraint.normal), constraint.armB);
            const float effectiveMass = linearInverseMass(a, constraint.normal) +
                                        linearInverseMass(b, constraint.normal) +
                                        glm::dot(angularA + angularB, constraint.normal);
            if (effectiveMass <= 1e-9f) continue;
            constraint.normalMass = effectiveMass;

            // Restitution from the velocities as they are NOW, before any
            // impulse. Recomputing it inside the iteration would feed the
            // solver its own output, and a resting stack climbs.
            const bool surfaceA = presentsVelocity(rigidA, a);
            const bool surfaceB = presentsVelocity(rigidB, b);
            const glm::vec3 spinA = surfaceA ? rigidA->angularVelocity : glm::vec3(0.0f);
            const glm::vec3 spinB = surfaceB ? rigidB->angularVelocity : glm::vec3(0.0f);
            const glm::vec3 velocityA =
                (surfaceA ? rigidA->velocity : glm::vec3(0.0f))
                + glm::cross(spinA, constraint.armA);
            const glm::vec3 velocityB =
                (surfaceB ? rigidB->velocity : glm::vec3(0.0f))
                + glm::cross(spinB, constraint.armB);
            const float alongNormal = glm::dot(velocityB - velocityA, constraint.normal);

            // Bounce dies out near rest, or a settling box jitters forever. "Near rest" is an approach slower than what gravity alone adds in a
            // step, twice over (Box2D's own threshold is a fixed 1 m/s, which is the same idea for its 1/60 s step): a body lying on a floor is
            // pulled into it by g * dt every step, 0.16 m/s at 9.81 and 60 Hz and 1.3 m/s where a game carries a stronger gravity, and a
            // fixed 0.1 m/s let that look like an impact, so every resting body with a restitution bounced in place for ever.
            float restThreshold = std::max(solver.restVelocity, 2.0f * glm::length(settings.gravity) * deltaTime);
            // A body with a stronger pull than the scene's (RigidBodyComponent::gravityScale above 1) presses into its support by that much more a step, so what is "near rest" is that
            // much faster: the larger scale of the pair multiplies the threshold, or the body hops in place for ever (0.3 of an approach of 0.49 m/s is over the 0.05 sleep speed). A pair
            // of bodies at the default scale executes no multiply: the number is the one it always was.
            float pull = 1.0f;
            if (rigidA && rigidA->gravityScale > pull) pull = rigidA->gravityScale;
            if (rigidB && rigidB->gravityScale > pull) pull = rigidB->gravityScale;
            if (pull > 1.0f) restThreshold *= pull;
            const float restitution = (std::abs(alongNormal) < restThreshold)
                                    ? 0.0f
                                    : combineRestitution(bounceA, bounceB);

            // A bounce is for a CONTACT, not for a gap: a pair that is apart and
            // will meet inside this step is let through, and bounces next step.
            // Not for a body that is moved AFTER the solve (integrateAfterSolve): it moves by the velocity the solve leaves it, so what the solve does
            // not take out of its approach it buries itself with.
            // (Under the world ground plane the flag is ignored, as the integrate loop ignores it.)
            if (pointSpeculative && restitution > 0.0f && alongNormal < 0.0f && !(rigidA && rigidA->integrateAfterSolve && !settings.hasGroundPlane) &&
                !(rigidB && rigidB->integrateAfterSolve && !settings.hasGroundPlane)) {
                const float gap = -pointDepth;
                const float travel = -alongNormal * deltaTime;
                if (travel >= gap && travel - gap <= solver.bounceBurial) continue;
            }

            // The bounce says how fast the body should be leaving; the
            // allowance says it may still approach fast enough to close the
            // remaining gap. The larger wins, so restitution decides when there
            // is a bounce and the allowance only decides anything when there is
            // not.
            constraint.targetVelocity = std::max(-restitution * alongNormal, -allowedApproach);

            // The friction axes, fixed for this step. The first is the direction the
            // contact is SLIDING in as the step begins, so that a sliding body is
            // slowed along the line it slides on and not by two component clamps at an
            // angle to it; with no slide to speak of (a body at rest) it is any
            // direction at right angles to the normal, chosen by the normal alone so
            // every point of a face agrees on it. The second is at right angles to
            // both.
            const glm::vec3 sliding = (velocityB - velocityA) - constraint.normal * alongNormal;
            const float slidingSpeed = glm::length(sliding);
            if (slidingSpeed > kSlideAxisSpeed) {
                constraint.tangent1 = sliding / slidingSpeed;
            } else {
                const glm::vec3 helper = std::abs(constraint.normal.x) < 0.57f ? glm::vec3(1.0f, 0.0f, 0.0f)
                                                                               : glm::vec3(0.0f, 1.0f, 0.0f);
                constraint.tangent1 = glm::normalize(glm::cross(constraint.normal, helper));
            }
            constraint.tangent2 = glm::normalize(glm::cross(constraint.normal, constraint.tangent1));
            for (int axis = 0; axis < 2; ++axis) {
                const glm::vec3& tangent = axis == 0 ? constraint.tangent1 : constraint.tangent2;
                const glm::vec3 tangentialA =
                    glm::cross(a.inverseInertia * glm::cross(constraint.armA, tangent), constraint.armA);
                const glm::vec3 tangentialB =
                    glm::cross(b.inverseInertia * glm::cross(constraint.armB, tangent), constraint.armB);
                const float tangentMass = linearInverseMass(a, tangent) + linearInverseMass(b, tangent) +
                                          glm::dot(tangentialA + tangentialB, tangent);
                (axis == 0 ? constraint.tangentMass1 : constraint.tangentMass2) = tangentMass;
            }

            constraints.push_back(constraint);
        }
    }

    // The narrow phase is done: the contact points that became constraints, and the trigger overlaps it reported.
    if (sim) {
        sim->contactPoints += static_cast<uint32_t>(constraints.size());
        sim->triggerOverlaps += triggerOverlaps;
    }

    // ---- Joints -------------------------------------------------------------
    //
    // Built after the contacts, because the contact correction has already
    // moved bodies this step and a joint has to measure where things ACTUALLY
    // are rather than where they were when the step began.
    //
    // A joint end may be an entity with no collider at all - an anchor, a bob
    // on a rope - so this cannot simply index into `bodies`. Where the entity
    // IS in there, its mass properties are taken from there rather than worked
    // out again: two different answers for one body's inertia is exactly the
    // kind of drift this engine keeps stamping out.
    struct JointEnd {
        TransformComponent* transform{nullptr};
        RigidBodyComponent* rigid{nullptr};
        glm::mat3 worldToLocal{1.0f};
        glm::mat3 basis{1.0f};        // world rotation AND scale

        // Kept so the position sweep can re-derive where the body is after
        // another joint has moved it, without re-walking the hierarchy.
        glm::mat4 parentWorld{1.0f};

        Joints::Body state;
        bool usable{false};
        std::size_t index{std::numeric_limits<std::size_t>::max()};  // into `bodies`, when the step gathered one

        // A dynamic compound (HP12) has its centre of mass away from the transform origin: the joint solver's position is the centre of mass, the anchors are still
        // authored from the origin. Zero and unused for every other end.
        glm::vec3 massOffset{0.0f};
        bool offsetMass{false};
    };

    struct JointRuntime {
        Joints::Constraint constraint;
        JointEnd a;
        JointEnd b;
        float stiffness{0.8f};

        // Carried so the break check after the solve knows what to compare
        // against and what to mark.
        entt::entity owner{entt::null};
        float breakForce{0.0f};
        float breakTorque{0.0f};
        int32_t solveOrder{0};
    };

    std::vector<JointRuntime> joints;

    {
        // The entity-to-body map serves the joint ends below and nothing else,
        // and most scenes have no joint at all. Built only when one does, so
        // the ordinary step does not pay a hash map of every body for it.
        auto jointView = registry.view<JointComponent>();
        std::unordered_map<entt::entity, size_t> byEntity;
        if (jointView.begin() != jointView.end()) {
            byEntity.reserve(bodies.size());
            for (size_t i = 0; i < bodies.size(); ++i) byEntity.emplace(bodies[i].entity, i);
        }

        const auto makeEnd = [&](entt::entity entity) {
            JointEnd end;
            if (entity == entt::null || !registry.valid(entity)) return end;

            auto* transform = registry.try_get<TransformComponent>(entity);
            if (!transform) return end;

            end.transform = transform;
            end.rigid = registry.try_get<RigidBodyComponent>(entity);

            end.parentWorld = parentWorldMatrix(registry, entity);
            const glm::mat4 world = end.parentWorld * transform->getModelMatrix();
            end.worldToLocal = glm::inverse(glm::mat3(end.parentWorld));
            end.basis = glm::mat3(world);
            end.state.position = glm::vec3(world[3]);

            const auto found = byEntity.find(entity);
            if (found != byEntity.end()) {
                end.index = found->second;
                end.state.inverseMass = bodies[found->second].inverseMass;
                end.state.inverseInertia = bodies[found->second].inverseInertia;
                end.state.linearFactor = bodies[found->second].linearFactor;
                end.state.hasLinearLock = bodies[found->second].hasLinearLock;
                end.state.hasAngularLock = bodies[found->second].hasAngularLock;
                const Body& placed = bodies[found->second];
                if (placed.part != kNoPart && placed.rigid && !placed.rigid->isKinematic) {
                    end.offsetMass = true;
                    end.massOffset = placed.massCentre - end.state.position;
                    end.state.position += end.massOffset;
                }
            } else {
                end.state.inverseMass = (end.rigid && end.rigid->isSleeping)
                                            ? 0.0f
                                            : inverseMassOf(end.rigid);
                end.state.linearFactor = linearFactorOf(end.rigid);
                end.state.hasLinearLock = end.rigid && glm::any(end.rigid->lockPosition);
                // No collider means no extent, and no extent means no lever for
                // a torque to act on. Zero inverse inertia is the convention the
                // contact solver already uses for anything that must not turn.
                end.state.inverseInertia = glm::mat3(0.0f);
            }

            end.usable = true;
            return end;
        };

        for (auto entity : walk(registry.view<JointComponent>())) {
            const auto& authored = registry.get<JointComponent>(entity);
            if (!authored.enabled) continue;
            // A joint with an end that is switched off is ignored, as one whose partner was destroyed is: a body that
            // hung from an inactive partner falls.
            if (jointIsOff(entity, authored)) continue;
            // A joint that has already let go stays let go until something
            // clears the flag - a script, the inspector, or reloading the
            // scene, which does not carry it.
            if (authored.broken) continue;

            // A joint to itself has no two bodies to hold apart, and every
            // effective mass it produces is singular.
            if (authored.connectedBody == entity) continue;

            JointRuntime runtime;
            runtime.a = makeEnd(entity);
            if (!runtime.a.usable) continue;

            if (authored.connectedBody == entt::null) {
                // Anchored to a fixed point in the WORLD. The far end is an
                // immovable body sitting exactly on it, which is what makes a
                // pendulum one entity rather than two.
                runtime.b.state.position = authored.connectedAnchor;
                runtime.b.usable = true;
            } else {
                runtime.b = makeEnd(authored.connectedBody);
                // A joint pointing at an entity that has been destroyed, or one
                // that never had a transform, is ignored rather than crashed
                // on: a scene outlives the things it references.
                if (!runtime.b.usable) continue;
            }

            // Neither end can be moved, so the joint can never do anything and
            // every matrix it builds is singular.
            if (runtime.a.state.inverseMass <= 0.0f && runtime.b.state.inverseMass <= 0.0f &&
                glm::determinant(runtime.a.state.inverseInertia) == 0.0f &&
                glm::determinant(runtime.b.state.inverseInertia) == 0.0f) {
                continue;
            }

            Joints::Constraint& constraint = runtime.constraint;
            switch (authored.type) {
            case JointComponent::Type::Distance: constraint.type = Joints::Type::Distance; break;
            case JointComponent::Type::Hinge:    constraint.type = Joints::Type::Hinge; break;
            case JointComponent::Type::Weld:     constraint.type = Joints::Type::Weld; break;
            case JointComponent::Type::Point:    constraint.type = Joints::Type::Point; break;
            case JointComponent::Type::ConeTwist: constraint.type = Joints::Type::ConeTwist; break;
            }

            // Through the full basis, scale included: an anchor is a point ON
            // the object, so scaling the object has to move it. Direction only,
            // hence no translation - the arm is an offset from the centre.
            constraint.armA = runtime.a.basis * authored.anchor;
            constraint.armB = (authored.connectedBody == entt::null)
                                  ? glm::vec3(0.0f)
                                  : runtime.b.basis * authored.connectedAnchor;
            if (runtime.a.offsetMass) constraint.armA -= runtime.a.massOffset;
            if (runtime.b.offsetMass) constraint.armB -= runtime.b.massOffset;

            constraint.distance = std::max(authored.distance, 0.0f);
            constraint.rope = authored.rope;

            const glm::vec3 axis = runtime.a.basis * authored.axis;
            const float axisLength = glm::length(axis);
            // An axis of zero length has no hinge in it. Straight up is the
            // only answer that leaves a door hanging the way it was built.
            constraint.axisA = axisLength > 1e-6f ? axis / axisLength : glm::vec3(0.0f, 1.0f, 0.0f);

            // The other end's axis, in world space. For a world anchor it is
            // already there; for a body it comes out through that body's basis,
            // so the two turn independently and the constraint is the
            // difference between them.
            const glm::vec3 other = (authored.connectedBody == entt::null)
                                        ? authored.connectedAxis
                                        : runtime.b.basis * authored.connectedAxis;
            const float otherLength = glm::length(other);
            constraint.axisB = otherLength > 1e-6f ? other / otherLength : constraint.axisA;

            // The reference directions the hinge angle is measured between.
            //
            // Derived from each end's LOCAL axis and then taken into the world,
            // so each rotates with its own body. Deriving them from the world
            // axes instead would give directions that wander as the solver
            // nudges the axes, and the angle - and with it the limit - would
            // wander too.
            constraint.referenceA =
                glm::normalize(runtime.a.basis * Joints::PerpendicularTo(authored.axis));
            // A cone twist written by hand has its twist zero where the two bodies are turned alike (Joints.hpp, ConeReferenceB). A ragdoll's own joint keeps the
            // reference its spawner measured its twist range against (RagdollSystem.cpp, framesOf), which is the hinge's.
            const glm::vec3 localReferenceB = authored.type == JointComponent::Type::ConeTwist && !registry.all_of<RagdollBoneComponent>(entity)
                                                  ? Joints::ConeReferenceB(authored.axis, authored.connectedAxis)
                                                  : Joints::PerpendicularTo(authored.connectedAxis);
            constraint.referenceB =
                (authored.connectedBody == entt::null)
                    ? localReferenceB
                    : glm::normalize(runtime.b.basis * localReferenceB);

            constraint.useLimit = authored.useLimit;
            // Ordered, so a min above a max is an empty range that traps the
            // door between two stops rather than a range that means nothing.
            constraint.minAngle = std::min(authored.minAngle, authored.maxAngle);
            constraint.maxAngle = std::max(authored.minAngle, authored.maxAngle);

            // A half angle; NaN or less than nothing is a straight bone that cannot swing, more than a half turn is any direction at all.
            constraint.swingLimit = authored.swingLimit >= 0.0f ? std::min(authored.swingLimit, 3.14159265f) : 0.0f;

            constraint.useMotor = authored.useMotor;
            constraint.motorSpeed = authored.motorSpeed;
            // A torque becomes an impulse here, because the step is something
            // only this side knows. Negative is treated as zero rather than as
            // a motor that pulls the other way.
            constraint.maxMotorImpulse = std::max(authored.maxMotorTorque, 0.0f) * deltaTime;

            // The soft constraint, turned from what an author can reason about -
            // a frequency and a damping ratio - into the three numbers the
            // solver multiplies by. The step is in here, which is why this is
            // computed on this side rather than in Joints.
            //
            //   a1 = 2*zeta + h*omega        a2 = h*omega*a1        a3 = 1/(1+a2)
            //
            // This is constraint-force mixing written so gamma never has to be
            // materialised: 1/(K + gamma) reduces to m_eff * a2 * a3 and
            // gamma/(K + gamma) reduces to a3, so the solver needs a scale on
            // the mass and a scale on the accumulated impulse and nothing else.
            //
            // Both scales are mass-free, which is the point of authoring
            // (frequency, ratio): the same pair behaves the same on a light
            // door and a heavy one.
            constraint.useSpring = authored.useSpring;
            constraint.springRestAngle = authored.springRestAngle;
            {
                const float omega = 6.2831853f * std::max(authored.springFrequency, 0.0f);
                const float zeta = std::max(authored.springDamping, 0.0f);
                const float a1 = 2.0f * zeta + deltaTime * omega;

                if (omega > 0.0f && a1 > 0.0f) {
                    const float a2 = deltaTime * omega * a1;
                    const float a3 = 1.0f / (1.0f + a2);
                    constraint.springBiasRate = omega / a1;
                    constraint.springMassScale = a2 * a3;
                    constraint.springImpulseScale = a3;
                } else {
                    // Zero frequency means RIGID, not absent: these are the
                    // values that make solveSpring's expression reduce to
                    // -Cdot / mass exactly. A spring authored at 0 Hz holds the
                    // angle it is at, which is the honest reading of "infinitely
                    // stiff" and keeps the collapse to the existing float path
                    // something a test can assert.
                    constraint.springBiasRate = 0.0f;
                    constraint.springMassScale = 1.0f;
                    constraint.springImpulseScale = 0.0f;
                }
            }

            runtime.stiffness = std::clamp(authored.stiffness, 0.0f, 1.0f);
            // The angular half is corrected through the velocity solver rather
            // than by moving anything, so its share of the error arrives as a
            // rate. See JointComponent for why the two halves differ.
            constraint.angularBias = runtime.stiffness / deltaTime;

            runtime.owner = entity;
            runtime.breakForce = std::max(authored.breakForce, 0.0f);
            runtime.breakTorque = std::max(authored.breakTorque, 0.0f);

            runtime.solveOrder = authored.solveOrder;
            joints.push_back(runtime);
        }
    }

    // The order the author asked for, applied ONCE and before both sweeps.
    //
    // Both loops below are Gauss-Seidel over this vector, so the order is the
    // answer, not a detail of it. Sorting between them would let the position
    // sweep and the velocity sweep disagree, which is worse than either order
    // on its own.
    //
    // Stable, so joints that share a solveOrder keep the order the walk above
    // gave them: the entity pool's, which is what makes every scene written
    // before this field existed solve exactly as it did, or stable ids when
    // the scene asks (canonicalOrder).
    std::stable_sort(joints.begin(), joints.end(),
                     [](const JointRuntime& left, const JointRuntime& right) {
                         return left.solveOrder < right.solveOrder;
                     });
    if (sim) sim->joints = static_cast<uint32_t>(joints.size());

    // The positional half, exactly where a contact's happens and for the same
    // reason: positions are integrated BEFORE this solve (for an unflagged body;
    // a body with integrateAfterSolve moves after it), so a velocity change
    // alone cannot take out the error this step introduced, and a hanging body
    // would settle a centimetre below where it belongs.
    //
    // Swept several times, and re-reading the transform at the top of each
    // joint rather than trusting the copy taken when the list was built. That
    // is the difference between a Jacobi sweep and a Gauss-Seidel one, and on a
    // chain it is the difference between a rope that hangs at its length and
    // one that hangs three per cent longer: link five has to see where link
    // four has just been put, not where it was at the start of the step.
    // Turns one end of a joint about a world axis, writing the result back
    // through the transform's OWN Euler convention, and returns the rotation it
    // applied so the caller can carry the joint's cached directions with it.
    //
    // World-space, so the spin multiplies on the LEFT - and, like the rotation
    // integrator it mirrors, it writes a world rotation into a parent-local
    // triple. For an unparented body those are the same thing; for a parented
    // one it is the same approximation the integrator has always made, and
    // fixing it belongs there rather than here.
    const auto turnBack = [](JointEnd& end, const glm::vec3& axis, float radians) {
        if (!end.transform || std::fabs(radians) < 1.0e-6f) return glm::mat3(1.0f);

        const glm::mat3 spin = glm::mat3_cast(DetMath::angleAxis(radians, axis));
        end.transform->rotation =
            TransformComponent::EulerFromRotation(spin * end.transform->getRotationMatrix());
        end.basis = spin * end.basis;
        // A compound turns about its centre of mass here too.
        if (end.offsetMass) {
            const glm::vec3 turned = spin * end.massOffset;
            end.transform->position += end.worldToLocal * (end.massOffset - turned);
            end.massOffset = turned;
        }
        return spin;
    };

    // Column 3 of parentWorld * model, and nothing else of the product.
    //
    // The model matrix's own column 3 is the position exactly - getModelMatrix
    // assigns it, bit for bit - so the product's column 3 is p[0]*x + p[1]*y +
    // p[2]*z + p[3]*1, summed left to right. That is the order glm's matrix
    // product uses for every column (type_mat4x4.inl, operator*), and it is the
    // order written here, so the bits are the product's bits; three DetMath
    // sincos and a 4x4 product per joint end per pass are not. It is NOT
    // `parentWorld * glm::vec4(position, 1)`: glm's matrix-times-vector adds
    // its terms in a different order, and the difference is in the last bit,
    // which the state hash sees.
    const auto worldPositionOf = [](const JointEnd& end) {
        const glm::mat4& p = end.parentWorld;
        const glm::vec3& position = end.transform->position;
        const glm::vec4 column =
            p[0] * position.x + p[1] * position.y + p[2] * position.z + p[3] * 1.0f;
        if (end.offsetMass) return glm::vec3(column) + end.massOffset;
        return glm::vec3(column);
    };

    // A cone twist past its cone or its twist range is turned back as a hinge past a stop is, about the axis that says how: the two
    // ends share it by how hard each is to turn. The joint's own cached directions and arms go with them (a cone twist's anchors are at the
    // ends of bones, where a turn moves them a long way). A soft limit is left to the velocity solver's spring.
    const auto turnPair = [&turnBack](JointRuntime& joint, const glm::vec3& axis, float radians) {
        const float aboutA = glm::dot(axis, joint.a.state.inverseInertia * axis);
        const float aboutB = glm::dot(axis, joint.b.state.inverseInertia * axis);
        const float total = aboutA + aboutB;
        if (!(total > 1e-9f)) return;
        const glm::mat3 spunA = turnBack(joint.a, axis, radians * (aboutA / total));
        joint.constraint.referenceA = spunA * joint.constraint.referenceA;
        joint.constraint.axisA = spunA * joint.constraint.axisA;
        joint.constraint.armA = spunA * joint.constraint.armA;
        const glm::mat3 spunB = turnBack(joint.b, axis, -radians * (aboutB / total));
        joint.constraint.referenceB = spunB * joint.constraint.referenceB;
        joint.constraint.axisB = spunB * joint.constraint.axisB;
        joint.constraint.armB = spunB * joint.constraint.armB;
    };

    // HP8 (see isLevelGeometry above): takes the part of `shift` that would pull a bone back into the level it rests in out of it, and gives it to the other
    // end where that can move, so the joint closes from that side instead.
    const auto keepOut = [&rests](const JointEnd& end, glm::vec3& shift, const JointEnd& other, glm::vec3& otherShift) {
        for (const auto& [body, out] : rests) {
            if (body != end.index) continue;
            const float into = glm::dot(shift, out);
            if (into >= 0.0f) continue;
            shift = (shift - out * into) * end.state.linearFactor;
            if (other.transform && other.state.inverseMass > 0.0f) otherShift -= out * into * other.state.linearFactor;
        }
    };

    if (!joints.empty()) {
        for (int pass = 0; pass < solver.jointIterations; ++pass) {
            for (JointRuntime& joint : joints) {
                // Where the bodies ACTUALLY are now. The pass above may have
                // moved either of them, and on the first pass this is what the
                // list was built with anyway.
                //
                // The ARMS are not re-derived and do not need to be: they are
                // offsets from each centre and depend on the body's rotation,
                // which nothing in this sweep changes. Anything that adds an
                // angular positional correction has to refresh them here.
                if (joint.a.transform) joint.a.state.position = worldPositionOf(joint.a);
                if (joint.b.transform) joint.b.state.position = worldPositionOf(joint.b);

                // A hinge past one of its stops is turned back, which is the
                // angular twin of the shift below. It only became writable once
                // EulerFromRotation existed: putting a rotation back into a
                // transform means going through its Euler triple, and until
                // that could be done in the convention getModelMatrix reads,
                // doing it would have corrupted the orientation.
                //
                // Split by how hard each end is to turn ABOUT THE AXIS, so a
                // door hinged to the world takes all of it and a hinge between
                // two crates shares it the way their inertias say.
                const bool cone = joint.constraint.type == Joints::Type::ConeTwist;
                if (cone && !(joint.constraint.useSpring && joint.constraint.springBiasRate > 0.0f)) {
                    const float swing = Joints::SwingOvershoot(joint.constraint);
                    if (swing > 1.0e-5f) turnPair(joint, Joints::SwingAxis(joint.constraint), -swing * joint.stiffness);
                    const float twist = Joints::TwistOvershoot(joint.constraint);
                    if (std::fabs(twist) > 1.0e-5f) turnPair(joint, Joints::TwistAxis(joint.constraint), twist * joint.stiffness);
                }

                // A cone twist's limits are not a hinge angle, so the hinge's pass does not read them.
                const float overshoot = cone ? 0.0f : Joints::LimitOvershoot(joint.constraint);
                if (std::fabs(overshoot) > 1.0e-5f) {
                    const glm::vec3 axis = joint.constraint.axisA;
                    const float aboutA = glm::dot(axis, joint.a.state.inverseInertia * axis);
                    const float aboutB = glm::dot(axis, joint.b.state.inverseInertia * axis);
                    const float total = aboutA + aboutB;

                    if (total > 1e-9f) {
                        const float corrected = overshoot * joint.stiffness;

                        // The joint's cached directions have to travel with the
                        // bodies, or the next pass measures the angle from
                        // where they used to be and corrects the same overshoot
                        // four times over.
                        const glm::mat3 spunA =
                            turnBack(joint.a, axis, corrected * (aboutA / total));
                        joint.constraint.referenceA = spunA * joint.constraint.referenceA;
                        joint.constraint.axisA = spunA * joint.constraint.axisA;

                        const glm::mat3 spunB =
                            turnBack(joint.b, axis, -corrected * (aboutB / total));
                        joint.constraint.referenceB = spunB * joint.constraint.referenceB;
                        joint.constraint.axisB = spunB * joint.constraint.axisB;
                    }
                }

                glm::vec3 shiftA(0.0f);
                glm::vec3 shiftB(0.0f);
                if (!Joints::SolvePosition(joint.constraint, joint.a.state, joint.b.state,
                                           joint.stiffness, shiftA, shiftB)) {
                    continue;
                }
                if (cone && !rests.empty() && Joints::SwingOvershoot(joint.constraint) > kRestingConeSlop) {
                    keepOut(joint.a, shiftA, joint.b, shiftB);
                    keepOut(joint.b, shiftB, joint.a, shiftA);
                }

                // Velocity is world space; position is relative to the parent.
                // Without the conversion a parented body is corrected along its
                // parent's axes instead of the world's.
                if (joint.a.transform) {
                    joint.a.transform->position += joint.a.worldToLocal * shiftA;
                    joint.a.state.position += shiftA;
                }
                if (joint.b.transform) {
                    joint.b.transform->position += joint.b.worldToLocal * shiftB;
                    joint.b.state.position += shiftB;
                }
            }
        }
    }

    if (constraints.empty() && joints.empty()) {
        applyDeferredMoves();
        return;
    }

    // ---- Velocity solve ----------------------------------------------------
    //
    // Sequential impulses. Each pass revisits every contact and applies only
    // the CHANGE needed to satisfy it, with the total per contact accumulated
    // and clamped so it can never pull. Without the accumulator, eight passes
    // apply eight full impulses and the scene launches; without the passes,
    // every contact is resolved as though it were alone and a stack sinks.
    for (int iteration = 0; iteration < solver.velocityIterations; ++iteration) {
        for (auto& constraint : constraints) {
            Body& bodyA = bodies[constraint.bodyA];
            Body& bodyB = bodies[constraint.bodyB];

            auto* rigidA = bodyA.rigid;
            auto* rigidB = bodyB.rigid;

            const bool movableA = rigidA && bodyA.inverseMass > 0.0f;
            const bool movableB = rigidB && bodyB.inverseMass > 0.0f;
            if (!movableA && !movableB) continue;

            // Read from whatever moves, pushed only where the solver moves it:
            // a kinematic body's velocity is part of the contact, and nothing
            // below writes to one.
            const bool surfaceA = presentsVelocity(rigidA, bodyA);
            const bool surfaceB = presentsVelocity(rigidB, bodyB);
            const glm::vec3 spinA = surfaceA ? rigidA->angularVelocity : glm::vec3(0.0f);
            const glm::vec3 spinB = surfaceB ? rigidB->angularVelocity : glm::vec3(0.0f);
            const glm::vec3 velocityA =
                (surfaceA ? rigidA->velocity : glm::vec3(0.0f)) + glm::cross(spinA, constraint.armA);
            const glm::vec3 velocityB =
                (surfaceB ? rigidB->velocity : glm::vec3(0.0f)) + glm::cross(spinB, constraint.armB);

            const glm::vec3 relative = velocityB - velocityA;

            // ---- Normal ----
            const float alongNormal = glm::dot(relative, constraint.normal);
            float lambda = (constraint.targetVelocity - alongNormal) / constraint.normalMass;

            // Clamp the ACCUMULATED impulse, not this pass's change. A contact
            // may pull during one pass as long as the total stays a push, which
            // is what lets later passes correct earlier over-corrections.
            const float previousNormal = constraint.normalImpulse;
            constraint.normalImpulse = std::max(previousNormal + lambda, 0.0f);
            lambda = constraint.normalImpulse - previousNormal;

            const glm::vec3 normalImpulse = constraint.normal * lambda;
            if (movableA) {
                rigidA->velocity -= normalImpulse * bodyA.inverseMass * bodyA.linearFactor;
                rigidA->angularVelocity -= bodyA.inverseInertia * glm::cross(constraint.armA, normalImpulse);
            }
            if (movableB) {
                rigidB->velocity += normalImpulse * bodyB.inverseMass * bodyB.linearFactor;
                rigidB->angularVelocity += bodyB.inverseInertia * glm::cross(constraint.armB, normalImpulse);
            }

            // ---- Friction ----
            //
            // Along the two axes fixed when the constraint was built, each solved
            // against the contact's velocity AS IT IS NOW - after the normal impulse
            // and after the other axis - spin included: friction acts on the SURFACE
            // speed, which is zero for a ball rolling without slipping and is the
            // entire reason a ball rolls rather than slides. Each axis accumulates a
            // SIGNED impulse clamped to what the contact is actually being pressed
            // together with, so friction can slow sliding and, when a pass has
            // overshot, take back what it overshot by - which an accumulator along an
            // axis that turns round with the slide cannot.
            const float maxFriction = constraint.friction * constraint.normalImpulse;
            for (int axis = 0; axis < 2; ++axis) {
                const glm::vec3& tangent = axis == 0 ? constraint.tangent1 : constraint.tangent2;
                const float tangentMass = axis == 0 ? constraint.tangentMass1 : constraint.tangentMass2;
                if (tangentMass <= 1e-9f) continue;

                const glm::vec3 postSpinA = surfaceA ? rigidA->angularVelocity : glm::vec3(0.0f);
                const glm::vec3 postSpinB = surfaceB ? rigidB->angularVelocity : glm::vec3(0.0f);
                const glm::vec3 postRelative =
                    ((surfaceB ? rigidB->velocity : glm::vec3(0.0f)) + glm::cross(postSpinB, constraint.armB)) -
                    ((surfaceA ? rigidA->velocity : glm::vec3(0.0f)) + glm::cross(postSpinA, constraint.armA));

                float frictionLambda = -glm::dot(postRelative, tangent) / tangentMass;
                float& accumulated = axis == 0 ? constraint.tangentImpulse1 : constraint.tangentImpulse2;
                const float previousTangent = accumulated;
                accumulated = std::clamp(previousTangent + frictionLambda, -maxFriction, maxFriction);
                frictionLambda = accumulated - previousTangent;

                const glm::vec3 frictionImpulse = tangent * frictionLambda;
                if (movableA) {
                    rigidA->velocity -= frictionImpulse * bodyA.inverseMass * bodyA.linearFactor;
                    rigidA->angularVelocity -= bodyA.inverseInertia * glm::cross(constraint.armA, frictionImpulse);
                }
                if (movableB) {
                    rigidB->velocity += frictionImpulse * bodyB.inverseMass * bodyB.linearFactor;
                    rigidB->angularVelocity += bodyB.inverseInertia * glm::cross(constraint.armB, frictionImpulse);
                }
            }
        }

        // Joints, INSIDE the same iteration as the contacts rather than in a
        // loop of their own. A body hanging from a rope and resting on the
        // ground has to satisfy both at once; solving them separately lets each
        // undo the other, and the body walks a little further out of place
        // every step it is held by two things.
        for (JointRuntime& joint : joints) {
            Joints::Body a = joint.a.state;
            Joints::Body b = joint.b.state;

            // The live velocities, because the contact pass just above may have
            // changed them. Read and written per pass rather than kept in the
            // Joints::Body, so there is one place a velocity lives and it is
            // the component - the same rule the contact solver follows.
            if (joint.a.rigid) {
                a.velocity = joint.a.rigid->velocity;
                a.angularVelocity = joint.a.rigid->angularVelocity;
            }
            if (joint.b.rigid) {
                b.velocity = joint.b.rigid->velocity;
                b.angularVelocity = joint.b.rigid->angularVelocity;
            }

            Joints::SolveVelocity(joint.constraint, a, b);

            // Only what can move gets written back. A static anchor's state was
            // built with a zero inverse mass, so the solver never gave it any
            // velocity to begin with - but a kinematic body has one that
            // something else owns, and writing to it would take it over.
            if (joint.a.rigid && a.inverseMass > 0.0f) {
                joint.a.rigid->velocity = a.velocity;
                joint.a.rigid->angularVelocity = a.angularVelocity;
            }
            if (joint.b.rigid && b.inverseMass > 0.0f) {
                joint.b.rigid->velocity = b.velocity;
                joint.b.rigid->angularVelocity = b.angularVelocity;
            }
        }
    }

    // What each REPORTED contact's constraints finally pushed with, added into it in constraint order (a contact has up to four points). Read from the accumulators the
    // solve above already owns and written to nothing the next step reads: the list is an output.
    if (outContacts) {
        for (const Constraint& constraint : constraints) {
            if (constraint.contactIndex != kNoContact) (*outContacts)[constraint.contactIndex].impulse += constraint.normalImpulse;
        }
    }

    // The bodies that move after the solve, by what the solve left them.
    applyDeferredMoves();

    // ---- What broke ---------------------------------------------------------
    //
    // After every pass, not inside them: the impulse a joint applied is the
    // TOTAL over the step, and checking part way through would break a joint on
    // the first iteration's over-correction that the seventh was about to undo.
    //
    // Impulse back to force by dividing by the step, so the threshold an author
    // types is a force and stays the same number whatever the step is. Compared
    // separately from the torque, because they are not the same quantity: a
    // rope snapping under load and a hinge shearing off its frame are different
    // failures and adding their magnitudes would compare metres per second to
    // radians per second.
    for (const JointRuntime& joint : joints) {
        if (joint.breakForce <= 0.0f && joint.breakTorque <= 0.0f) continue;
        if (!registry.valid(joint.owner)) continue;

        auto* authored = registry.try_get<JointComponent>(joint.owner);
        if (!authored || authored->broken) continue;

        const float force = glm::length(joint.constraint.appliedLinear) / deltaTime;
        const float torque = glm::length(joint.constraint.appliedAngular) / deltaTime;

        const bool tore = joint.breakForce > 0.0f && force > joint.breakForce;
        const bool sheared = joint.breakTorque > 0.0f && torque > joint.breakTorque;
        if (!tore && !sheared) continue;

        authored->broken = true;
        SUPERSONIC_LOG_INFO("PhysicsSystem")
            << "A joint let go: " << (tore ? "pulled at " : "twisted at ")
            << (tore ? force : torque) << " against a limit of "
            << (tore ? joint.breakForce : joint.breakTorque) << "." << std::endl;
    }
}


} // namespace Supersonic

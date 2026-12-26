#pragma once

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Components.hpp"

namespace Supersonic {

// WHERE A COLLIDER IS IN THE WORLD, the way the solver puts it there - written once, outside the solver.
//
// PhysicsSystem places a collider by rules of its own (Box, then Capsule, then Sphere, then a Hull, then a Heightfield: an entity
// that carries two collides as the first; the columns of the world matrix are the axes and their lengths the scales; the offset
// goes through the whole matrix as a direction; a sphere takes the LONGEST column for its radius, a capsule the larger lateral one
// and its Y column for its length; a heightfield has ONE scale), and everything that has to SHOW or EDIT a collider needs the same
// answers: the physics debug view (core/DebugDraw.cpp) draws them, the editor's Collider tool (editor/ColliderEdit.cpp) puts
// handles on them and drags them, and viewport picking (core/Raycast.cpp) tests a ray against them.
//
// A TWIN OF THE SOLVER'S GATHER, NOT A REFACTOR OF IT. The solver's gather is a hot loop whose bits are in the state hash, and a
// shared function there is a change to what collides; so the rules are repeated here, read-only, and held to the solver by the
// suites that ask it: tests/test_debugdraw.cpp (probes 0.01 outside and inside every drawn face, in a real physics step) and
// tests/test_collideredit.cpp (the same for the outline the editor draws, with the shape both solid and a trigger). A later
// change to the solver's placement rules makes these lie until they follow, and those two suites are what says so.
//
// The placement functions below were DebugDraw.cpp's own (S22a) and moved here unchanged; the world description (`World`) is new
// (S22b).
namespace ColliderGeometry {

// Which collider an entity has, by the solver's precedence: Box, then Capsule (not with a Box), then Sphere (not with either), then
// a Hull (only with none of those and no Heightfield), then a Heightfield (not with Box, Capsule or Sphere), then, with none of those and no
// tile-map collider, a triangle Mesh, then, with none of those either, a Compound of several boxes, spheres and capsules (HP12). An entity carrying two collides as the first and never as the second.
enum class Kind { None, Box, Capsule, Sphere, Hull, Heightfield, Mesh, Compound };

Kind KindOf(const entt::registry& registry, entt::entity entity);

// The `isTrigger` of the collider of `kind` on the entity (false for None, or when the entity has no such component).
bool IsTrigger(const entt::registry& registry, entt::entity entity, Kind kind);

// The offset of a collider's centre from the entity's origin is in the entity's LOCAL space and goes through the whole world matrix
// as a direction (w = 0), so rotating or scaling the entity swings and stretches it with it.
glm::vec3 ColliderCentre(const glm::mat4& world, const glm::vec3& localCenter);

struct BoxPlacement {
    glm::vec3 centre{0.0f};
    glm::mat3 halfAxes{0.0f};   // column i: world column i times half the size along it
};
BoxPlacement PlaceBox(const glm::mat4& world, const BoxColliderComponent& box);

struct SpherePlacement {
    glm::vec3 centre{0.0f};
    float radius{0.0f};
};
SpherePlacement PlaceSphere(const glm::mat4& world, const SphereColliderComponent& sphere);

struct CapsulePlacement {
    glm::vec3 a{0.0f};
    glm::vec3 b{0.0f};
    float radius{0.0f};
};
CapsulePlacement PlaceCapsule(const glm::mat4& world, const CapsuleColliderComponent& capsule);

// A heightfield is NOT placed like a box: its origin is the world origin, its axes are the NORMALISED columns, and there is
// ONE scale, the largest column's, so that the local space stays a heightfield. A vertex is at origin + axes * (VertexAt(x, z) * scale).
struct FieldPlacement {
    glm::vec3 origin{0.0f};
    glm::mat3 axes{1.0f};
    float scale{1.0f};

    glm::vec3 at(const glm::vec3& local) const { return origin + axes * (local * scale); }
};
FieldPlacement PlaceField(const glm::mat4& world);

// ---- The three shapes the editor can edit, in the terms the editing arithmetic needs ----

// A box, a sphere or a capsule in the world: its centre, the three unit axes of the world matrix's columns (the identity axis for a
// column with no length, as the solver has it), the length of each column (the scale the solver multiplies a local length by), and
// the shape's own numbers in world units. `isTrigger` is the component's.
//
//   Box     halfExtent = half size x column length, per axis.
//   Sphere  radius = the component's x the LONGEST column; halfExtent is (radius) on every axis.
//   Capsule radius = the component's x the larger of the X and Z columns; `halfHeight` is half the visible height, the larger of
//           half the component's height x the Y column and the radius (a capsule shorter than twice its radius is a sphere);
//           `halfSegment` = halfHeight - radius is the straight section either side of the centre, along axes[1].
struct World {
    Kind kind{Kind::None};
    bool isTrigger{false};
    glm::vec3 centre{0.0f};
    glm::vec3 axes[3]{glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f)};
    glm::vec3 scale{1.0f};
    glm::vec3 halfExtent{0.0f};
    float radius{0.0f};
    float halfHeight{0.0f};
    float halfSegment{0.0f};
};

// The world description of the collider of exactly `kind` (Box, Capsule or Sphere) that the entity carries, whether or not it is the
// one the solver uses, from the entity's WorldTransformComponent. False for another kind, an entity without the component, or one
// without a world transform. Not the solver's gather: it reads the cached world matrix, as the debug view and picking do.
bool Describe(const entt::registry& registry, entt::entity entity, Kind kind, World& out);

// The same for the collider the solver uses (KindOf). False for None, Hull, Heightfield, Mesh and Compound (whose parts are CompoundCollider::Place's), which have no such description.
bool DescribeEffective(const entt::registry& registry, entt::entity entity, World& out);

} // namespace ColliderGeometry

} // namespace Supersonic

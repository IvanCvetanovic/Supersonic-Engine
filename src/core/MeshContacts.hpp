#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "core/CollisionHull.hpp"
#include "core/CollisionSAT.hpp"
#include "core/TriangleMesh.hpp"

namespace Supersonic {

// THE NARROWPHASE AGAINST A TRIANGLE MESH (HP11): a convex shape against the triangles its box touches.
//
// Each triangle is placed in the world (so a non-uniform and a mirrored scale are exact) and collided with the shape; a contact's normal points
// from the MESH toward the shape, its penetration is positive inside and negative for a speculative gap, and its point is on the mesh.
//
// SEAMS. A flat grid is triangles, and the edge between two of them is not a ridge: a shape sliding across it must not catch. Each edge of a
// triangle is ACTIVE when it is a ridge (convex) or has nothing across it (a valley or a plane continues the surface), and a contact on an
// inactive edge or corner takes the triangle's own normal, so it cannot tip the shape sideways. A round shape's contact on an inactive
// feature is dropped altogether when a neighbour that shares the feature supplies a real contact, and kept (with the face normal) when none
// does, so no rounding can open a hole along a seam.
//
// ONE-SIDED by default: a shape whose centre is behind a triangle does not touch it. A double-sided mesh turns the normal to the shape's side.
//
// ARITHMETIC is + - * / and sqrt, fabs, min, max and comparisons: the same inputs give the same bits on every machine.
namespace MeshCollision {

// A mesh in the world. Build it with Place.
struct Placed {
    const TriangleMesh* mesh{nullptr};
    glm::mat4 world{1.0f};
    glm::mat4 inverse{1.0f};
    // A negative determinant turns every triangle round, so the front stays the front.
    bool mirrored{false};
    bool doubleSided{false};
    // Off, only for a test, every edge and corner keeps its own normal.
    bool filterSeams{true};
};

// False for a mesh that is not there or a matrix that flattens space (no inside and no inverse).
bool Place(const TriangleMesh& mesh, const glm::mat4& world, bool doubleSided, Placed& out);

// One triangle in world space, wound so its front is `normal` whatever the placement did.
struct WorldTriangle {
    std::array<glm::vec3, 3> p{};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    std::array<TriangleMesh::EdgeKind, 3> edge{};
    std::array<uint32_t, 3> neighbour{};
    std::array<uint32_t, 3> vertex{};
    uint32_t index{0};
};

// False for a triangle that the placement collapsed to nothing.
bool Triangle(const Placed& placed, uint32_t index, WorldTriangle& out);

// The triangles (ascending) whose box meets the world box, grown by nothing: the caller adds its own margin.
void Candidates(const Placed& placed, const glm::vec3& worldLow, const glm::vec3& worldHigh, std::vector<uint32_t>& out, uint64_t* visits = nullptr);

// The feature of a triangle a point is nearest to: 0 the face, 1 to 3 the edge v[k-1] -> v[k], 4 to 6 the corner v[k-4].
struct Closest {
    glm::vec3 point{0.0f};
    int feature{0};
};
Closest ClosestOnTriangle(const WorldTriangle& triangle, const glm::vec3& point);

// Whether a contact on `feature` may keep its own normal; `front` is which side of the triangle the shape is on.
bool ActiveFeature(const WorldTriangle& triangle, int feature, bool front);

struct Contact {
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec3 point{0.0f};
    float penetration{0.0f};
    uint32_t triangle{0};
};

// At most four points, deepest first. Gaps (negative penetrations) are kept only where no touching contact has the same normal, so a body
// resting on a floor is still braked before a wall it is about to meet.
struct Manifold {
    int count{0};
    std::array<Contact, CollisionSAT::kMaxContactPoints> points{};
};

// Gathers contacts from one or several shapes (a hull's pieces) and reduces them once.
class Collector {
public:
    void Sphere(const Placed& placed, const glm::vec3& centre, float radius, float margin, uint64_t* visits = nullptr, uint64_t* tests = nullptr);
    void Capsule(const Placed& placed, const glm::vec3& a, const glm::vec3& b, float radius, float margin, uint64_t* visits = nullptr,
                 uint64_t* tests = nullptr);
    void Hull(const Placed& placed, const CollisionHull::Instance& hull, float margin, uint64_t* visits = nullptr, uint64_t* tests = nullptr);
    Manifold Reduce() const;
    // Forgets what has been gathered, so one collector serves pair after pair without allocating again.
    void Clear() { m_candidates.clear(); }

private:
    struct Candidate {
        Contact contact;
        // Set for a round shape's contact on an inactive feature: the feature and its triangle, to ask whether a neighbour covers it.
        bool welded{false};
        int feature{0};
        std::array<uint32_t, 3> neighbour{};
        std::array<uint32_t, 3> vertex{};
    };
    void sphereOn(const Placed& placed, const WorldTriangle& triangle, const glm::vec3& centre, float radius, float margin);

    std::vector<Candidate> m_candidates;
    std::vector<uint32_t> m_triangles;
};

} // namespace MeshCollision
} // namespace Supersonic

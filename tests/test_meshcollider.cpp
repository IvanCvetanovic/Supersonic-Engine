// The triangle-mesh static collider (HP11): the welded mesh and its tree, the narrowphase against triangles, the component, the solver and the
// queries. Most of it against brute-force oracles over random triangle soups, every one with a control that must disagree.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "TestHarness.hpp"
#include "core/MeshColliderCache.hpp"
#include "core/MeshContacts.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/CharacterController.hpp"
#include "core/Components.hpp"
#include "core/ConvexHull.hpp"
#include "core/DebugDraw.hpp"
#include "core/TransformSystem.hpp"
#include "core/WorldShapes.hpp"
#include "editor/ColliderEdit.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/ModelLoader.hpp"
#include "core/RuntimeState.hpp"
#include "core/SceneSerializer.hpp"
#include "core/StateHash.hpp"
#include "core/TriangleMesh.hpp"

using namespace Supersonic;

namespace {

// A generator of this suite's own, so a soup is the same everywhere.
struct Lcg {
    uint32_t state{1u};
    uint32_t next() {
        state = state * 1664525u + 1013904223u;
        return state >> 8;
    }
    float range(float low, float high) { return low + (high - low) * static_cast<float>(next() % 100000u) / 99999.0f; }
    // One draw a statement, z first: the order GCC took, which every world here was built with (tools/draw_order.py).
    glm::vec3 point(float half) {
        const float z = range(-half, half);
        const float y = range(-half, half);
        const float x = range(-half, half);
        return glm::vec3(x, y, z);
    }
};

struct Soup {
    std::vector<glm::vec3> positions;
    std::vector<uint32_t> indices;
};

// `count` triangles of about `size`, scattered in a cube of half side `half`, none sharing a vertex.
Soup randomSoup(Lcg& rng, int count, float half, float size) {
    Soup soup;
    for (int t = 0; t < count; ++t) {
        const glm::vec3 centre = rng.point(half);
        for (int corner = 0; corner < 3; ++corner) {
            soup.indices.push_back(static_cast<uint32_t>(soup.positions.size()));
            soup.positions.push_back(centre + rng.point(size));
        }
    }
    return soup;
}

// The unit cube with each face as two triangles, four vertices per face (as a model file has them), wound outward; `inside` turns every
// triangle round, which makes a room.
Soup cube(float half, bool inside) {
    const glm::vec3 p[8] = {
        {-half, -half, -half}, {half, -half, -half}, {half, half, -half}, {-half, half, -half},
        {-half, -half, half},  {half, -half, half},  {half, half, half},  {-half, half, half},
    };
    const int faces[6][4] = {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 4, 7, 3}, {1, 2, 6, 5}, {3, 7, 6, 2}, {0, 1, 5, 4}};
    Soup soup;
    for (const auto& face : faces) {
        const uint32_t base = static_cast<uint32_t>(soup.positions.size());
        for (int i = 0; i < 4; ++i) soup.positions.push_back(p[face[i]]);
        const uint32_t tris[6] = {0, 1, 2, 0, 2, 3};
        for (int i = 0; i < 6; i += 3) {
            soup.indices.push_back(base + tris[i]);
            soup.indices.push_back(base + tris[i + (inside ? 2 : 1)]);
            soup.indices.push_back(base + tris[i + (inside ? 1 : 2)]);
        }
    }
    return soup;
}

// A flat grid in the XZ plane at y = 0, `cells` x `cells`, front up.
Soup grid(int cells, float cell) {
    Soup soup;
    const float half = cell * static_cast<float>(cells) * 0.5f;
    for (int z = 0; z <= cells; ++z) {
        for (int x = 0; x <= cells; ++x) {
            soup.positions.push_back(glm::vec3(static_cast<float>(x) * cell - half, 0.0f, static_cast<float>(z) * cell - half));
        }
    }
    const auto at = [cells](int x, int z) { return static_cast<uint32_t>(z * (cells + 1) + x); };
    for (int z = 0; z < cells; ++z) {
        for (int x = 0; x < cells; ++x) {
            for (const uint32_t i : {at(x, z), at(x, z + 1), at(x + 1, z + 1), at(x, z), at(x + 1, z + 1), at(x + 1, z)}) {
                soup.indices.push_back(i);
            }
        }
    }
    return soup;
}

int countEdges(const TriangleMesh& mesh, TriangleMesh::EdgeKind kind) {
    int count = 0;
    for (const auto& triangle : mesh.triangles()) {
        for (const auto edge : triangle.edge) count += edge == kind ? 1 : 0;
    }
    return count;
}

std::vector<uint8_t> bytesOf(const TriangleMesh& mesh) {
    std::vector<uint8_t> out;
    const auto put = [&out](const void* data, size_t size) {
        const auto* bytes = static_cast<const uint8_t*>(data);
        out.insert(out.end(), bytes, bytes + size);
    };
    for (const auto& v : mesh.vertices()) put(&v, sizeof(v));
    for (const auto& t : mesh.triangles()) {
        put(t.v.data(), sizeof(uint32_t) * 3);
        put(t.neighbour.data(), sizeof(uint32_t) * 3);
        put(t.edge.data(), sizeof(TriangleMesh::EdgeKind) * 3);
        put(&t.normal, sizeof(t.normal));
        put(&t.boundsMin, sizeof(t.boundsMin));
        put(&t.boundsMax, sizeof(t.boundsMax));
    }
    for (const auto& node : mesh.nodes()) {
        put(&node.min, sizeof(node.min));
        put(&node.first, sizeof(node.first));
        put(&node.max, sizeof(node.max));
        put(&node.count, sizeof(node.count));
    }
    for (const uint32_t i : mesh.order()) put(&i, sizeof(i));
    const uint64_t hash = mesh.contentHash();
    put(&hash, sizeof(hash));
    return out;
}

std::vector<uint32_t> bruteOverlapping(const TriangleMesh& mesh, const glm::vec3& low, const glm::vec3& high) {
    std::vector<uint32_t> out;
    for (uint32_t i = 0; i < mesh.triangles().size(); ++i) {
        const auto& t = mesh.triangles()[i];
        if (t.boundsMin.x <= high.x && t.boundsMax.x >= low.x && t.boundsMin.y <= high.y && t.boundsMax.y >= low.y && t.boundsMin.z <= high.z &&
            t.boundsMax.z >= low.z) {
            out.push_back(i);
        }
    }
    return out;
}

// Moller-Trumbore, both faces, this suite's own.
bool rayTriangle(const glm::vec3& o, const glm::vec3& d, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, float& t) {
    const glm::vec3 e1 = b - a;
    const glm::vec3 e2 = c - a;
    const glm::vec3 p = glm::cross(d, e2);
    const float det = glm::dot(e1, p);
    if (det > -1e-9f && det < 1e-9f) return false;
    const float inv = 1.0f / det;
    const glm::vec3 s = o - a;
    const float u = glm::dot(s, p) * inv;
    if (u < -1e-6f || u > 1.000001f) return false;
    const glm::vec3 q = glm::cross(s, e1);
    const float v = glm::dot(d, q) * inv;
    if (v < -1e-6f || u + v > 1.000001f) return false;
    t = glm::dot(e2, q) * inv;
    return t >= 0.0f;
}

struct Nearest {
    float t{std::numeric_limits<float>::max()};
    uint32_t triangle{TriangleMesh::kNoTriangle};
};

void consider(const TriangleMesh& mesh, uint32_t index, const glm::vec3& o, const glm::vec3& d, Nearest& nearest) {
    const auto& tri = mesh.triangles()[index];
    float t = 0.0f;
    if (!rayTriangle(o, d, mesh.vertices()[tri.v[0]], mesh.vertices()[tri.v[1]], mesh.vertices()[tri.v[2]], t)) return;
    if (t < nearest.t || (t == nearest.t && index < nearest.triangle)) nearest = {t, index};
}

// ---- The welded mesh ------------------------------------------------------------------------------------------------------

void testBuildWeldsAndRefuses() {
    // A quad as two triangles with their own copies of the shared corners, a degenerate third one and a corner a hair away from another.
    std::vector<glm::vec3> positions = {{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 0}, {1.000001f, 0, 1}, {0, 0, 1}, {2, 0, 0}, {2, 0, 0}, {2, 0, 1}};
    std::vector<uint32_t> indices = {0, 2, 1, 3, 5, 4, 6, 7, 8};
    TriangleMesh mesh;
    CHECK(mesh.Build(positions, indices).empty());
    CHECK_EQ(mesh.triangles().size(), static_cast<size_t>(2));
    CHECK_EQ(mesh.vertices().size(), static_cast<size_t>(4));
    CHECK_MSG(countEdges(mesh, TriangleMesh::EdgeKind::Flat) == 2, "the welded diagonal is flat from both sides");
    CHECK_MSG(countEdges(mesh, TriangleMesh::EdgeKind::Boundary) == 4, "and the outline is boundary");

    TriangleMesh refused;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(!refused.Build({{0, 0, 0}, {nan, 0, 0}, {0, 0, 1}}, {0, 1, 2}).empty());
    CHECK(!refused.valid());
    CHECK(!refused.Build(positions, {0, 1}).empty());
    CHECK(!refused.Build(positions, {0, 1, 99}).empty());
    CHECK(!refused.Build({{0, 0, 0}, {1, 0, 0}, {2, 0, 0}}, {0, 1, 2}).empty());
    CHECK(!refused.Build({}, {}).empty());
    std::vector<glm::vec3> many = {{0, 0, 0}, {1, 0, 0}, {0, 0, 1}};
    std::vector<uint32_t> tooMany;
    for (uint32_t i = 0; i <= TriangleMesh::kMaxTriangles; ++i) tooMany.insert(tooMany.end(), {0u, 2u, 1u});
    CHECK(!refused.Build(many, tooMany).empty());
}

void testEdgesKnowRidgesFromSeams() {
    const Soup outward = cube(1.0f, false);
    TriangleMesh box;
    CHECK(box.Build(outward.positions, outward.indices).empty());
    CHECK_EQ(box.vertices().size(), static_cast<size_t>(8));
    CHECK_EQ(box.triangles().size(), static_cast<size_t>(12));
    // Twelve edges of the cube, each seen by two triangles, and six face diagonals.
    CHECK_EQ(countEdges(box, TriangleMesh::EdgeKind::Convex), 24);
    CHECK_EQ(countEdges(box, TriangleMesh::EdgeKind::Flat), 12);
    CHECK_EQ(countEdges(box, TriangleMesh::EdgeKind::Concave), 0);
    CHECK_EQ(countEdges(box, TriangleMesh::EdgeKind::Boundary), 0);
    for (uint32_t i = 0; i < box.triangles().size(); ++i) {
        const auto& t = box.triangles()[i];
        const glm::vec3 centroid = (box.vertices()[t.v[0]] + box.vertices()[t.v[1]] + box.vertices()[t.v[2]]) / 3.0f;
        CHECK(glm::dot(t.normal, centroid) > 0.0f);
        for (int k = 0; k < 3; ++k) {
            const uint32_t n = t.neighbour[k];
            CHECK(n != TriangleMesh::kNoTriangle);
            bool back = false;
            for (const uint32_t other : box.triangles()[n].neighbour) back = back || other == i;
            CHECK(back);
        }
    }

    const Soup inward = cube(1.0f, true);
    TriangleMesh room;
    CHECK(room.Build(inward.positions, inward.indices).empty());
    CHECK_EQ(countEdges(room, TriangleMesh::EdgeKind::Concave), 24);
    CHECK_EQ(countEdges(room, TriangleMesh::EdgeKind::Convex), 0);

    const Soup flat = grid(4, 1.0f);
    TriangleMesh floor;
    CHECK(floor.Build(flat.positions, flat.indices).empty());
    CHECK_EQ(countEdges(floor, TriangleMesh::EdgeKind::Boundary), 16);
    CHECK_EQ(countEdges(floor, TriangleMesh::EdgeKind::Convex) + countEdges(floor, TriangleMesh::EdgeKind::Concave), 0);
    // 32 triangles have 96 edge slots: 16 on the outline, the rest seams.
    CHECK_EQ(countEdges(floor, TriangleMesh::EdgeKind::Flat), 80);

    // The control: one triangle wound the other way cannot be judged across its edges, so every edge it has is boundary.
    Soup flipped = cube(1.0f, false);
    std::swap(flipped.indices[1], flipped.indices[2]);
    TriangleMesh broken;
    CHECK(broken.Build(flipped.positions, flipped.indices).empty());
    CHECK(countEdges(broken, TriangleMesh::EdgeKind::Boundary) > 0);
    CHECK(countEdges(broken, TriangleMesh::EdgeKind::Convex) < 24);
}

void testTheVertexLists() {
    const Soup flat = grid(2, 1.0f);
    TriangleMesh mesh;
    CHECK(mesh.Build(flat.positions, flat.indices).empty());
    size_t total = 0;
    for (uint32_t v = 0; v < mesh.vertices().size(); ++v) {
        const uint32_t* begin = mesh.trianglesAtBegin(v);
        const uint32_t* end = mesh.trianglesAtEnd(v);
        total += static_cast<size_t>(end - begin);
        for (const uint32_t* it = begin; it != end; ++it) {
            const auto& t = mesh.triangles()[*it];
            CHECK(t.v[0] == v || t.v[1] == v || t.v[2] == v);
            if (it != begin) CHECK(it[-1] < *it);
        }
    }
    CHECK_EQ(total, mesh.triangles().size() * 3);
}

// ---- The tree -------------------------------------------------------------------------------------------------------------

void testTheTreeAgreesWithBruteForce() {
    Lcg rng{7u};
    size_t boxes = 0;
    size_t found = 0;
    size_t hits = 0;
    for (const int count : {1, 5, 40, 500, 3000}) {
        const Soup soup = randomSoup(rng, count, 8.0f, 1.0f);
        TriangleMesh mesh;
        CHECK(mesh.Build(soup.positions, soup.indices).empty());
        CHECK_EQ(mesh.order().size(), mesh.triangles().size());
        std::vector<uint32_t> fromTree;
        for (int i = 0; i < 200; ++i) {
            const glm::vec3 centre = rng.point(9.0f);
            const glm::vec3 half = glm::abs(rng.point(i % 3 == 0 ? 6.0f : 1.0f));
            mesh.Overlapping(centre - half, centre + half, fromTree);
            const std::vector<uint32_t> brute = bruteOverlapping(mesh, centre - half, centre + half);
            CHECK(fromTree == brute);
            ++boxes;
            found += brute.size();

            const glm::vec3 origin = rng.point(10.0f);
            glm::vec3 direction = rng.point(1.0f);
            if (i % 7 == 0) direction = glm::vec3(0.0f, i % 14 == 0 ? -1.0f : 1.0f, 0.0f);
            if (glm::dot(direction, direction) < 1e-4f) continue;
            Nearest tree;
            float maxT = std::numeric_limits<float>::max();
            mesh.AlongRay(origin, direction, maxT, [&](uint32_t index) {
                consider(mesh, index, origin, direction, tree);
                if (tree.t < maxT) maxT = tree.t;
            });
            Nearest all;
            for (uint32_t t = 0; t < mesh.triangles().size(); ++t) consider(mesh, t, origin, direction, all);
            CHECK(tree.triangle == all.triangle);
            CHECK(tree.t == all.t);
            hits += all.triangle != TriangleMesh::kNoTriangle ? 1 : 0;
        }
    }
    CHECK(boxes == 1000);
    CHECK_MSG(found > 1000 && hits > 50, "the queries find things, or the agreement says nothing");

    // A node count worth having: a small box among 3000 triangles looks at a handful of nodes.
    const Soup soup = randomSoup(rng, 3000, 20.0f, 0.3f);
    TriangleMesh big;
    CHECK(big.Build(soup.positions, soup.indices).empty());
    uint64_t visits = 0;
    std::vector<uint32_t> out;
    big.Overlapping(glm::vec3(-0.1f), glm::vec3(0.1f), out, &visits);
    CHECK_MSG(visits < 400, "visited " + std::to_string(visits));
}

void testABrokenTreeIsCaught() {
    // The control for the oracle above: a mesh with one triangle missing does not answer as the whole soup does.
    Lcg rng{11u};
    Soup soup = randomSoup(rng, 60, 4.0f, 1.0f);
    TriangleMesh whole;
    CHECK(whole.Build(soup.positions, soup.indices).empty());
    const auto& dropped = whole.triangles()[17];
    soup.indices.erase(soup.indices.begin() + 17 * 3, soup.indices.begin() + 18 * 3);
    TriangleMesh reduced;
    CHECK(reduced.Build(soup.positions, soup.indices).empty());
    std::vector<uint32_t> a;
    std::vector<uint32_t> b;
    whole.Overlapping(dropped.boundsMin, dropped.boundsMax, a);
    reduced.Overlapping(dropped.boundsMin, dropped.boundsMax, b);
    CHECK(a.size() == b.size() + 1);
}

void testASecondBuildIsTheSameBytes() {
    Lcg rng{3u};
    Soup soup = randomSoup(rng, 700, 6.0f, 1.0f);
    // Some shared vertices and many equal centroids, which is where a tie-break shows.
    for (int i = 0; i < 40; ++i) {
        const uint32_t base = static_cast<uint32_t>(soup.positions.size());
        soup.positions.insert(soup.positions.end(), {{0, 0, 0}, {1, 0, 0}, {0, 0, 1}});
        soup.indices.insert(soup.indices.end(), {base, base + 1, base + 2});
    }
    TriangleMesh first;
    TriangleMesh second;
    CHECK(first.Build(soup.positions, soup.indices).empty());
    CHECK(second.Build(soup.positions, soup.indices).empty());
    CHECK(bytesOf(first) == bytesOf(second));
    CHECK(first.contentHash() == second.contentHash());

    soup.positions[5].x += 0.25f;
    TriangleMesh nudged;
    CHECK(nudged.Build(soup.positions, soup.indices).empty());
    CHECK(bytesOf(nudged) != bytesOf(first));
    CHECK(nudged.contentHash() != first.contentHash());
}


// ---- Contacts with round shapes ---------------------------------------------------------------------------------------------

struct Level {
    TriangleMesh mesh;
    MeshCollision::Placed placed;
};

void build(Level& level, const Soup& soup, const glm::mat4& world = glm::mat4(1.0f), bool doubleSided = false) {
    CHECK(level.mesh.Build(soup.positions, soup.indices).empty());
    CHECK(MeshCollision::Place(level.mesh, world, doubleSided, level.placed));
}

MeshCollision::Manifold sphereContacts(const Level& level, const glm::vec3& centre, float radius, float margin = 0.0f) {
    MeshCollision::Collector collector;
    collector.Sphere(level.placed, centre, radius, margin);
    return collector.Reduce();
}

MeshCollision::Manifold capsuleContacts(const Level& level, const glm::vec3& a, const glm::vec3& b, float radius, float margin = 0.0f) {
    MeshCollision::Collector collector;
    collector.Capsule(level.placed, a, b, radius, margin);
    return collector.Reduce();
}

// The distance from a point to a triangle by looking at a grid of points on it: an oracle that shares nothing with the code under test. The
// answer is at most `spacing` (of the longest edge over the steps) above the true one.
float sampledDistance(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, int steps) {
    float best = std::numeric_limits<float>::max();
    for (int i = 0; i <= steps; ++i) {
        for (int j = 0; j <= steps - i; ++j) {
            const float u = static_cast<float>(i) / static_cast<float>(steps);
            const float v = static_cast<float>(j) / static_cast<float>(steps);
            const glm::vec3 q = a + (b - a) * u + (c - a) * v;
            best = std::min(best, glm::length(p - q));
        }
    }
    return best;
}

float sampledSegmentDistance(const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
    float best = std::numeric_limits<float>::max();
    for (int s = 0; s <= 60; ++s) {
        best = std::min(best, sampledDistance(p0 + (p1 - p0) * (static_cast<float>(s) / 60.0f), a, b, c, 60));
    }
    return best;
}

void testClosestPointsAgreeWithSampling() {
    Lcg rng{21u};
    for (int i = 0; i < 300; ++i) {
        MeshCollision::WorldTriangle t;
        t.p = {rng.point(2.0f), rng.point(2.0f), rng.point(2.0f)};
        const glm::vec3 cross = glm::cross(t.p[1] - t.p[0], t.p[2] - t.p[0]);
        if (glm::dot(cross, cross) < 0.01f) continue;
        t.normal = glm::normalize(cross);
        const glm::vec3 p = rng.point(3.0f);
        const MeshCollision::Closest closest = MeshCollision::ClosestOnTriangle(t, p);
        const float found = glm::length(p - closest.point);
        const float sampled = sampledDistance(p, t.p[0], t.p[1], t.p[2], 200);
        CHECK(found <= sampled + 1e-3f);
        CHECK(found >= sampled - 0.05f);
    }
}

// A soup of separate triangles (every edge a boundary), double-sided: the deepest contact of a sphere and of a capsule is the radius less the
// smallest sampled distance.
void testRoundContactsAgreeWithSampling() {
    Lcg rng{5u};
    const Soup soup = randomSoup(rng, 40, 2.0f, 0.8f);
    Level level;
    build(level, soup, glm::mat4(1.0f), true);
    int touching = 0;
    for (int i = 0; i < 120; ++i) {
        const glm::vec3 centre = rng.point(2.5f);
        const float radius = rng.range(0.1f, 0.6f);
        const bool capsule = i % 2 == 1;
        const glm::vec3 half = capsule ? rng.point(0.8f) : glm::vec3(0.0f);
        float nearest = std::numeric_limits<float>::max();
        for (const auto& tri : level.mesh.triangles()) {
            const auto& v = level.mesh.vertices();
            nearest = std::min(nearest, capsule ? sampledSegmentDistance(centre - half, centre + half, v[tri.v[0]], v[tri.v[1]], v[tri.v[2]])
                                                : sampledDistance(centre, v[tri.v[0]], v[tri.v[1]], v[tri.v[2]], 60));
        }
        if (std::fabs(nearest - radius) < 0.06f) continue;   // too close to call by sampling
        const MeshCollision::Manifold manifold =
            capsule ? capsuleContacts(level, centre - half, centre + half, radius) : sphereContacts(level, centre, radius);
        const bool expected = nearest < radius;
        CHECK_MSG((manifold.count > 0) == expected, "i " + std::to_string(i) + " nearest " + std::to_string(nearest) + " radius " + std::to_string(radius));
        if (expected && manifold.count > 0) {
            ++touching;
            const float depth = manifold.points[0].penetration;
            // A segment that crosses a triangle reports the radius plus the depth of its back end, which is more than the radius.
            if (nearest > 0.05f) CHECK_MSG(std::fabs(depth - (radius - nearest)) < 0.08f, "depth " + std::to_string(depth) + " vs " + std::to_string(radius - nearest));
            CHECK(std::fabs(glm::length(manifold.points[0].normal) - 1.0f) < 1e-4f);
        }
    }
    CHECK_MSG(touching > 15, "touching " + std::to_string(touching));
}

void testACapsuleTouchesInTheMiddle() {
    // A small triangle under the middle of a long capsule: the two end spheres are nowhere near it.
    Soup soup;
    soup.positions = {{-0.1f, 0.0f, -0.1f}, {0.0f, 0.0f, 0.1f}, {0.1f, 0.0f, -0.1f}};
    soup.indices = {0, 1, 2};
    Level level;
    build(level, soup);
    CHECK(sphereContacts(level, {-2.0f, 0.2f, 0.0f}, 0.25f).count == 0);
    CHECK(sphereContacts(level, {2.0f, 0.2f, 0.0f}, 0.25f).count == 0);
    const MeshCollision::Manifold manifold = capsuleContacts(level, {-2.0f, 0.2f, 0.0f}, {2.0f, 0.2f, 0.0f}, 0.25f);
    // Where it comes over the triangle and where it leaves it.
    CHECK_EQ(manifold.count, 2);
    for (int p = 0; p < manifold.count; ++p) {
        CHECK_NEAR(manifold.points[static_cast<size_t>(p)].penetration, 0.05f);
        CHECK_NEAR(manifold.points[static_cast<size_t>(p)].normal.y, 1.0f);
    }
    // And a capsule whose segment goes through a triangle pushes out along its front.
    const MeshCollision::Manifold through = capsuleContacts(level, {0.0f, -0.3f, 0.0f}, {0.0f, 0.5f, 0.0f}, 0.1f);
    CHECK_EQ(through.count, 1);
    CHECK_NEAR(through.points[0].normal.y, 1.0f);
    CHECK_NEAR(through.points[0].penetration, 0.4f);
}

void testACapsuleLyingOnAFloorRestsOnBothEnds() {
    Level level;
    build(level, grid(4, 1.0f));
    const MeshCollision::Manifold manifold = capsuleContacts(level, {-1.5f, 0.2f, 0.1f}, {1.5f, 0.2f, 0.1f}, 0.25f);
    CHECK(manifold.count >= 2);
    float low = 0.0f;
    float high = 0.0f;
    for (int i = 0; i < manifold.count; ++i) {
        CHECK_NEAR(manifold.points[static_cast<size_t>(i)].normal.y, 1.0f);
        low = std::min(low, manifold.points[static_cast<size_t>(i)].point.x);
        high = std::max(high, manifold.points[static_cast<size_t>(i)].point.x);
    }
    CHECK(low < -1.4f);
    CHECK(high > 1.4f);
}

// ---- Seams, ridges and corners ------------------------------------------------------------------------------------------------

void testSeamsAreInvisibleToASphere() {
    Level level;
    build(level, grid(4, 1.0f));
    Level unfiltered;
    build(unfiltered, grid(4, 1.0f));
    unfiltered.placed.filterSeams = false;
    int slanted = 0;
    int checked = 0;
    // Across seams, along them, over diagonals and exactly over corners.
    for (int i = -30; i <= 30; ++i) {
        for (int j = -6; j <= 6; ++j) {
            const glm::vec3 centre(static_cast<float>(i) * 0.05f, 0.3f - 0.001f * static_cast<float>((i + j) & 1), static_cast<float>(j) * 0.25f);
            const float radius = 0.35f;
            const MeshCollision::Manifold manifold = sphereContacts(level, centre, radius);
            ++checked;
            CHECK(manifold.count >= 1);
            if (manifold.count < 1) continue;
            CHECK_NEAR(manifold.points[0].penetration, radius - centre.y);
            for (int p = 0; p < manifold.count; ++p) {
                CHECK_MSG(manifold.points[static_cast<size_t>(p)].normal.y > 0.99999f, "slanted at " + std::to_string(centre.x) + "," + std::to_string(centre.z));
            }
            const MeshCollision::Manifold raw = sphereContacts(unfiltered, centre, radius);
            for (int p = 0; p < raw.count; ++p) slanted += raw.points[static_cast<size_t>(p)].normal.y < 0.999f ? 1 : 0;
        }
    }
    CHECK(checked == 61 * 13);
    CHECK_MSG(slanted > 0, "the control: without the filter a sphere over a seam meets the neighbour's edge at a slant");
}

void testARidgeKeepsItsEdgeAndAValleyDoesNot() {
    // The top of a cube (a ridge all round) from outside, and the inside corner of a room.
    Level block;
    build(block, cube(1.0f, false));
    const float diagonal = 0.2f / std::sqrt(2.0f);
    const MeshCollision::Manifold edge = sphereContacts(block, {1.0f + diagonal, 1.0f + diagonal, 0.0f}, 0.25f);
    CHECK_EQ(edge.count, 1);
    CHECK_NEAR(edge.points[0].normal.x, std::sqrt(0.5f));
    CHECK_NEAR(edge.points[0].normal.y, std::sqrt(0.5f));
    CHECK_NEAR(edge.points[0].penetration, 0.05f);

    Level room;
    build(room, cube(1.0f, true));
    const MeshCollision::Manifold corner = sphereContacts(room, {0.8f, -0.8f, 0.0f}, 0.25f);
    CHECK_EQ(corner.count, 2);
    bool floor = false;
    bool wall = false;
    for (int p = 0; p < corner.count; ++p) {
        const glm::vec3 n = corner.points[static_cast<size_t>(p)].normal;
        floor = floor || n.y > 0.999f;
        wall = wall || n.x < -0.999f;
        CHECK_NEAR(corner.points[static_cast<size_t>(p)].penetration, 0.05f);
    }
    CHECK(floor && wall);
}

void testOneSidedAndMirrored() {
    Level floor;
    build(floor, grid(2, 2.0f));
    CHECK_EQ(sphereContacts(floor, {0.3f, -0.1f, 0.3f}, 0.25f).count, 0);
    Level both;
    build(both, grid(2, 2.0f), glm::mat4(1.0f), true);
    const MeshCollision::Manifold under = sphereContacts(both, {0.3f, -0.1f, 0.3f}, 0.25f);
    CHECK(under.count >= 1);
    CHECK_NEAR(under.points[0].normal.y, -1.0f);

    // A mirrored scale turns the winding round; the front stays up.
    Level mirrored;
    glm::mat4 flip(1.0f);
    flip[0][0] = -1.0f;
    build(mirrored, grid(2, 2.0f), flip);
    CHECK(mirrored.placed.mirrored);
    const MeshCollision::Manifold above = sphereContacts(mirrored, {0.3f, 0.2f, 0.3f}, 0.25f);
    CHECK(above.count >= 1);
    CHECK_NEAR(above.points[0].normal.y, 1.0f);
    CHECK_EQ(sphereContacts(mirrored, {0.3f, -0.1f, 0.3f}, 0.25f).count, 0);

    // A singular placement is no placement.
    glm::mat4 flat(1.0f);
    flat[1][1] = 0.0f;
    MeshCollision::Placed placed;
    CHECK(!MeshCollision::Place(floor.mesh, flat, false, placed));
}

void testAGapIsKeptForTheNearestSurfaceOnly() {
    Level room;
    build(room, cube(1.0f, true));
    // 0.02 short of the floor and 0.05 short of the wall, both within the margin: two speculative points, each with its own gap.
    const MeshCollision::Manifold corner = sphereContacts(room, {0.7f, -0.73f, 0.0f}, 0.25f, 0.1f);
    CHECK_EQ(corner.count, 2);
    CHECK_NEAR(corner.points[0].penetration, -0.02f);
    CHECK_NEAR(corner.points[1].penetration, -0.05f);
    // Touching the floor: the wall gap stays (another normal), the floor has no gap points beside its contact.
    const MeshCollision::Manifold touching = sphereContacts(room, {0.7f, -0.76f, 0.0f}, 0.25f, 0.1f);
    CHECK_EQ(touching.count, 2);
    CHECK(touching.points[0].penetration > 0.0f);
    CHECK_NEAR(touching.points[1].penetration, -0.05f);
}


// ---- Contacts with boxes and hulls --------------------------------------------------------------------------------------------

CollisionSAT::Obb obbAt(const glm::vec3& centre, const glm::vec3& half, const glm::mat3& axes = glm::mat3(1.0f)) {
    CollisionSAT::Obb box;
    box.centre = centre;
    box.halfExtent = half;
    box.axes = axes;
    return box;
}

MeshCollision::Manifold boxContacts(const Level& level, const CollisionSAT::Obb& box, float margin = 0.0f) {
    MeshCollision::Collector collector;
    collector.Hull(level.placed, CollisionHull::InstanceFromObb(box), margin);
    return collector.Reduce();
}

glm::mat3 randomRotation(Lcg& rng) {
    glm::vec3 x = rng.point(1.0f);
    if (glm::dot(x, x) < 0.01f) x = glm::vec3(1, 0, 0);
    x = glm::normalize(x);
    glm::vec3 y = rng.point(1.0f);
    y -= x * glm::dot(x, y);
    if (glm::dot(y, y) < 0.01f) y = glm::cross(x, glm::vec3(0, 0, 1));
    y = glm::normalize(y);
    return glm::mat3(x, y, glm::cross(x, y));
}

// Whether a box and a triangle intersect, by another route than a separating axis: a corner or edge of the triangle in the box, or an edge of
// the box through the triangle.
bool boxMeetsTriangle(const CollisionSAT::Obb& box, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
    const glm::mat3 back = glm::transpose(box.axes);
    const glm::vec3 local[3] = {back * (a - box.centre), back * (b - box.centre), back * (c - box.centre)};
    const glm::vec3 h = box.halfExtent;
    const auto segmentInBox = [&h](const glm::vec3& p, const glm::vec3& q) {
        float low = 0.0f;
        float high = 1.0f;
        const glm::vec3 d = q - p;
        for (int axis = 0; axis < 3; ++axis) {
            if (d[axis] == 0.0f) {
                if (std::fabs(p[axis]) > h[axis]) return false;
                continue;
            }
            float t0 = (-h[axis] - p[axis]) / d[axis];
            float t1 = (h[axis] - p[axis]) / d[axis];
            if (t0 > t1) std::swap(t0, t1);
            low = std::max(low, t0);
            high = std::min(high, t1);
        }
        return low <= high;
    };
    for (int k = 0; k < 3; ++k) {
        if (segmentInBox(local[k], local[(k + 1) % 3])) return true;
    }
    for (int axis = 0; axis < 3; ++axis) {
        for (int i = 0; i < 4; ++i) {
            glm::vec3 p(0.0f);
            p[(axis + 1) % 3] = (i & 1) ? h[(axis + 1) % 3] : -h[(axis + 1) % 3];
            p[(axis + 2) % 3] = (i & 2) ? h[(axis + 2) % 3] : -h[(axis + 2) % 3];
            glm::vec3 q = p;
            p[axis] = -h[axis];
            q[axis] = h[axis];
            float t = 0.0f;
            if (rayTriangle(p, q - p, local[0], local[1], local[2], t) && t <= 1.0f) return true;
        }
    }
    return false;
}

// The same question with face directions only, which is what a separating-axis test without the edge pairs would answer.
bool facesOnlyMeets(const CollisionSAT::Obb& box, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c) {
    const glm::vec3 n = glm::normalize(glm::cross(b - a, c - a));
    const glm::vec3 axes[4] = {n, box.axes[0], box.axes[1], box.axes[2]};
    for (const glm::vec3& axis : axes) {
        float reach = 0.0f;
        for (int k = 0; k < 3; ++k) reach += std::fabs(glm::dot(box.axes[k], axis)) * box.halfExtent[k];
        const float centre = glm::dot(box.centre, axis);
        const float low = std::min(glm::dot(a, axis), std::min(glm::dot(b, axis), glm::dot(c, axis)));
        const float high = std::max(glm::dot(a, axis), std::max(glm::dot(b, axis), glm::dot(c, axis)));
        if (low > centre + reach || high < centre - reach) return false;
    }
    return true;
}

void testBoxContactsAgreeWithIntersection() {
    Lcg rng{9u};
    int met = 0;
    int missed = 0;
    int facesAloneWrong = 0;
    for (int i = 0; i < 600; ++i) {
        Soup soup = randomSoup(rng, 1, 0.3f, 1.2f);
        const glm::vec3 a = soup.positions[0];
        const glm::vec3 b = soup.positions[1];
        const glm::vec3 c = soup.positions[2];
        Level level;
        if (!level.mesh.Build(soup.positions, soup.indices).empty()) continue;
        CHECK(MeshCollision::Place(level.mesh, glm::mat4(1.0f), true, level.placed));
        // Here and below, the draws are statements of their own, in the order GCC took them.
        const glm::mat3 turn = randomRotation(rng);
        const glm::vec3 half = glm::abs(rng.point(0.6f)) + 0.1f;
        const CollisionSAT::Obb box = obbAt(rng.point(1.0f), half, turn);
        CollisionSAT::Obb smaller = box;
        smaller.halfExtent *= 0.995f;
        CollisionSAT::Obb bigger = box;
        bigger.halfExtent *= 1.005f;
        const bool exact = boxMeetsTriangle(smaller, a, b, c);
        if (exact != boxMeetsTriangle(bigger, a, b, c)) continue;
        const MeshCollision::Manifold manifold = boxContacts(level, box);
        CHECK_MSG((manifold.count > 0) == exact, "case " + std::to_string(i));
        if (exact) {
            ++met;
        } else {
            ++missed;
            if (facesOnlyMeets(box, a, b, c)) ++facesAloneWrong;
        }
        if (exact && manifold.count > 0) {
            // Pushed out along the normal by the depth, the box no longer meets the triangle.
            const MeshCollision::Contact& deepest = manifold.points[0];
            CollisionSAT::Obb moved = box;
            moved.centre += deepest.normal * (deepest.penetration + 0.02f);
            CHECK_MSG(!boxMeetsTriangle(moved, a, b, c), "case " + std::to_string(i) + " not separated by " + std::to_string(deepest.penetration));
        }
    }
    CHECK_MSG(met > 80 && missed > 80, "met " + std::to_string(met) + " missed " + std::to_string(missed));
    CHECK_MSG(facesAloneWrong > 0, "the control: without the edge pairs some separated boxes look like they meet");
}

// The same for a general hull: any convex shape that meets a triangle is told so. The oracle clips the triangle, in doubles, by every plane through three
// of the hull's corners that has all the others behind it. It asks the hull for its corners only: ConvexHull's faces are merged with a tolerance, and a
// merged face can lie a centimetre off one of its own corners.
bool hullMeetsTriangle(const std::vector<glm::vec3>& corners, const std::array<glm::vec3, 3>& tri, double grow) {
    glm::dvec3 centre(0.0);
    for (const glm::vec3& v : corners) centre += glm::dvec3(v);
    centre /= static_cast<double>(corners.size());
    std::vector<glm::dvec3> grown;
    for (const glm::vec3& v : corners) grown.push_back(centre + (glm::dvec3(v) - centre) * grow);
    std::vector<glm::dvec3> polygon(tri.begin(), tri.end());
    for (size_t i = 0; i < grown.size(); ++i) {
        for (size_t j = i + 1; j < grown.size(); ++j) {
            for (size_t k = j + 1; k < grown.size(); ++k) {
                glm::dvec3 normal = glm::cross(grown[j] - grown[i], grown[k] - grown[i]);
                if (glm::length(normal) < 1e-12) continue;
                normal = glm::normalize(normal);
                double low = 0.0;
                double high = 0.0;
                for (const glm::dvec3& v : grown) {
                    low = std::min(low, glm::dot(normal, v - grown[i]));
                    high = std::max(high, glm::dot(normal, v - grown[i]));
                }
                if (high > 1e-9 && low < -1e-9) continue;   // corners on both sides: not a face
                if (high > 1e-9) normal = -normal;
                std::vector<glm::dvec3> kept;
                for (size_t n = 0; n < polygon.size(); ++n) {
                    const glm::dvec3 a = polygon[n];
                    const glm::dvec3 b = polygon[(n + 1) % polygon.size()];
                    const double da = glm::dot(normal, a - grown[i]);
                    const double db = glm::dot(normal, b - grown[i]);
                    if (da <= 0.0) kept.push_back(a);
                    if ((da > 0.0) != (db > 0.0)) kept.push_back(a + (b - a) * (da / (da - db)));
                }
                polygon = kept;
                if (polygon.empty()) return false;
            }
        }
    }
    return true;
}

void testHullContactsAgreeWithClipping() {
    Lcg rng{1u};
    int met = 0;
    int apart = 0;
    int silent = 0;
    for (int round = 0; round < 60000 && met < 20000; ++round) {
        std::vector<glm::vec3> points;
        const int count = 4 + static_cast<int>(rng.next() % 5u);
        for (int i = 0; i < count; ++i) points.push_back(rng.point(1.0f));
        ConvexHull hull;
        if (!hull.Build(points)) continue;
        const std::array<glm::vec3, 3> tri{rng.point(1.5f), rng.point(1.5f), rng.point(1.5f)};
        Level level;
        if (!level.mesh.Build({tri[0], tri[1], tri[2]}, {0, 1, 2}).empty()) continue;
        CHECK(MeshCollision::Place(level.mesh, glm::mat4(1.0f), true, level.placed));
        CollisionHull::Instance instance;
        instance.hull = &hull;
        const std::vector<glm::vec3>& vertices = hull.vertices();
        const bool meets = hullMeetsTriangle(vertices, tri, 0.99);
        const bool misses = !hullMeetsTriangle(vertices, tri, 1.01);
        if (!meets && !misses) continue;
        MeshCollision::Collector collector;
        collector.Hull(level.placed, instance, 0.0f);
        const MeshCollision::Manifold manifold = collector.Reduce();
        float deepest = -1.0f;
        for (int i = 0; i < manifold.count; ++i) deepest = std::max(deepest, manifold.points[static_cast<size_t>(i)].penetration);
        if (misses) {
            ++apart;
            CHECK_MSG(deepest < 0.02f, "round " + std::to_string(round) + " apart, but " + std::to_string(deepest) + " deep");
            continue;
        }
        ++met;
        if (deepest < 0.0f) {
            ++silent;
            continue;
        }
        // Pushed out along the deepest contact, again and again as a solver would, it comes free.
        CollisionHull::Instance moved = instance;
        bool free = false;
        for (int step = 0; step < 32 && !free; ++step) {
            MeshCollision::Collector again;
            again.Hull(level.placed, moved, 0.0f);
            const MeshCollision::Manifold now = again.Reduce();
            const MeshCollision::Contact* worst = nullptr;
            for (int i = 0; i < now.count; ++i) {
                const MeshCollision::Contact& contact = now.points[static_cast<size_t>(i)];
                if (worst == nullptr || contact.penetration > worst->penetration) worst = &contact;
            }
            if (worst != nullptr && worst->penetration > 0.0f) moved.origin += worst->normal * (worst->penetration + 0.005f);
            std::vector<glm::vec3> at;
            for (const glm::vec3& v : vertices) at.push_back(v + moved.origin);
            free = !hullMeetsTriangle(at, tri, 0.99);
        }
        CHECK_MSG(free, "round " + std::to_string(round) + " never came free");
    }
    CHECK_MSG(met > 5000 && apart > 5000, "met " + std::to_string(met) + " apart " + std::to_string(apart));
    CHECK_MSG(silent == 0, std::to_string(silent) + " of " + std::to_string(met) + " overlapping hulls were told of nothing");
}

// A step's riser whose seams and concave foot are welded, and a box leaning over the step: it dips 9 mm into the riser's lower triangle from in front while the
// rest of it reaches 0.67 m behind the riser's plane, above it. The seam filter swaps the least axis for the riser's normal, whose overlap is that 0.67 m, and
// the contact made from the cut was told so: a shove of 0.67 m out of a wall it was barely in (meshcollider.scene did it to the crate on its steps).
void testAGrazeOfARiserIsNotAsDeepAsTheHullReachesBehindIt() {
    Soup soup;
    soup.positions = {{-2.5f, 0.5f, -2.0f}, {-2.5f, 0.75f, -2.0f}, {-2.5f, 0.75f, 2.0f}, {-2.5f, 0.5f, 2.0f},    // the riser, 0-3
                      {-2.0f, 0.5f, -2.0f}, {-2.0f, 0.5f, 2.0f},                                                  // the step below it, 4-5
                      {-3.0f, 0.75f, -2.0f}, {-3.0f, 0.75f, 2.0f}};                                               // and above it, 6-7
    soup.indices = {0, 1, 2, 0, 2, 3, 0, 5, 4, 0, 3, 5, 6, 7, 2, 6, 2, 1};
    Level level;
    build(level, soup);
    const CollisionSAT::Obb box = obbAt({-2.47134113f, 1.31186485f, 1.03374779f}, glm::vec3(0.5f),
                                        glm::mat3(glm::vec3(0.866728365f, -0.498765767f, 0.00383993611f), glm::vec3(0.497377783f, 0.864842176f, 0.0682890937f),
                                                  glm::vec3(-0.0373811983f, -0.0572781898f, 0.997658193f)));
    // How far toward the riser's front the box must go to leave the lower triangle, found by moving it there.
    const auto meets = [&](float moved) {
        CollisionSAT::Obb at = box;
        at.centre.x += moved;
        return boxMeetsTriangle(at, soup.positions[0], soup.positions[2], soup.positions[3]);
    };
    float low = 0.0f;
    float high = 1.0f;
    CHECK(meets(low) && !meets(high));
    for (int i = 0; i < 24; ++i) {
        const float half = 0.5f * (low + high);
        (meets(half) ? low : high) = half;
    }
    CHECK_MSG(high > 0.005f && high < 0.015f, std::to_string(high));
    const MeshCollision::Manifold manifold = boxContacts(level, box);
    int risers = 0;
    for (int i = 0; i < manifold.count; ++i) {
        const MeshCollision::Contact& contact = manifold.points[static_cast<size_t>(i)];
        if (contact.normal.x > 0.9f) {
            ++risers;
            CHECK_MSG(std::fabs(contact.penetration - high) < 1e-4f, "riser contact " + std::to_string(contact.penetration) + " deep, not " + std::to_string(high));
        } else {
            CHECK_MSG(contact.penetration < 0.1f, "step contact " + std::to_string(contact.penetration) + " deep");
        }
    }
    CHECK(risers > 0);
}

// The face test lets a point lie over an edge by a hair. On a thin triangle a slack on each edge's half-plane runs far past the tip, so that a
// point well beyond it was "over the face": a floor or a wall that is not there, up to a radius wide at the end of a ledge.
void testASliverHasNoFaceBeyondItsTip() {
    for (const float height : {2e-5f, 1e-4f, 1e-3f, 1e-2f}) {
        const std::string name = "height " + std::to_string(height);
        Soup soup;
        soup.positions = {{0.0f, 0.0f, 0.0f}, {5.0f, 0.0f, height}, {10.0f, 0.0f, 0.0f}};
        soup.indices = {0, 1, 2};
        Level level;
        build(level, soup, glm::mat4(1.0f), true);
        MeshCollision::WorldTriangle t;
        CHECK(MeshCollision::Triangle(level.placed, 0, t));

        const glm::vec3 beyond(10.45f, 0.45f, 0.0f);
        const MeshCollision::Closest closest = MeshCollision::ClosestOnTriangle(t, beyond);
        CHECK_MSG(closest.feature != 0, name + ": past the tip is not over the face");
        CHECK_MSG(std::fabs(glm::length(beyond - closest.point) - std::sqrt(0.45f * 0.45f * 2.0f)) < 1e-3f, name);
        CHECK_MSG(sphereContacts(level, beyond, 0.5f).count == 0, name + ": and a sphere of 0.5 there, 0.64 from it, touches nothing");

        // Falling past the tip, the sphere meets the tip itself, 0.45 to the side: its centre 0.218 above, not 0.5 as on a face.
        ShapeSweep::Caster caster;
        caster.endA = caster.endB = glm::vec3(10.45f, 2.0f, 0.0f);
        caster.radius = 0.5f;
        uint32_t triangle = 0;
        const ShapeSweep::Result fall = MeshCollision::Sweep(level.placed, caster, glm::vec3(0.0f, -2.0f, 0.0f), 1e-4f, triangle);
        CHECK_MSG(fall.hit && std::fabs((2.0f - 2.0f * fall.t) - std::sqrt(0.25f - 0.45f * 0.45f)) < 1e-2f,
                  name + ": centre at " + std::to_string(2.0f - 2.0f * fall.t));

        // A box reaching past the tip and a little into the sliver is held on the sliver, and nowhere beyond it.
        const MeshCollision::Manifold box = boxContacts(level, obbAt({10.3f, 0.45f, 0.0f}, glm::vec3(0.5f), glm::mat3(1.0f)));
        CHECK_MSG(box.count > 0, name);
        for (int i = 0; i < box.count; ++i) {
            const glm::vec3 point = box.points[static_cast<size_t>(i)].point;
            CHECK_MSG(point.x < 10.001f, name + ": a contact at x " + std::to_string(point.x));
            CHECK_MSG(std::fabs(box.points[static_cast<size_t>(i)].penetration - 0.05f) < 1e-3f, name);
        }
    }
    // Over the sliver itself the face is still the face, and so is a point a hair outside an edge.
    Soup soup;
    soup.positions = {{0.0f, 0.0f, 0.0f}, {5.0f, 0.0f, 0.1f}, {10.0f, 0.0f, 0.0f}};
    soup.indices = {0, 1, 2};
    Level level;
    build(level, soup, glm::mat4(1.0f), true);
    MeshCollision::WorldTriangle t;
    CHECK(MeshCollision::Triangle(level.placed, 0, t));
    CHECK_EQ(MeshCollision::ClosestOnTriangle(t, {5.0f, 0.3f, 0.05f}).feature, 0);
    CHECK_EQ(MeshCollision::ClosestOnTriangle(t, {4.0f, 0.3f, -5e-5f}).feature, 0);
    CHECK(MeshCollision::ClosestOnTriangle(t, {4.0f, 0.3f, -5e-4f}).feature != 0);
}

void testABoxOnAFloorRestsOnItsCorners() {
    Level level;
    build(level, grid(8, 0.7f));
    const CollisionSAT::Obb box = obbAt({0.1f, 0.49f, -0.2f}, {0.5f, 0.5f, 0.5f});
    const MeshCollision::Manifold manifold = boxContacts(level, box);
    CHECK_EQ(manifold.count, 4);
    float minX = 1.0f;
    float maxX = -1.0f;
    float minZ = 1.0f;
    float maxZ = -1.0f;
    for (int p = 0; p < manifold.count; ++p) {
        const MeshCollision::Contact& c = manifold.points[static_cast<size_t>(p)];
        CHECK_NEAR(c.normal.y, 1.0f);
        CHECK_NEAR(c.penetration, 0.01f);
        minX = std::min(minX, c.point.x);
        maxX = std::max(maxX, c.point.x);
        minZ = std::min(minZ, c.point.z);
        maxZ = std::max(maxZ, c.point.z);
    }
    // The patch is the box's own footprint, not one triangle's.
    CHECK_NEAR(minX, -0.4f);
    CHECK_NEAR(maxX, 0.6f);
    CHECK_NEAR(minZ, -0.7f);
    CHECK_NEAR(maxZ, 0.3f);
    // A tilted box over seams keeps vertical normals.
    for (int i = -10; i <= 10; ++i) {
        const float angle = 0.02f * static_cast<float>(i);
        const glm::mat3 axes(glm::vec3(std::sqrt(1.0f - angle * angle), angle, 0), glm::vec3(-angle, std::sqrt(1.0f - angle * angle), 0), glm::vec3(0, 0, 1));
        const CollisionSAT::Obb tilted = obbAt({0.05f * static_cast<float>(i), 0.45f, 0.0f}, {0.5f, 0.45f, 0.5f}, axes);
        const MeshCollision::Manifold m = boxContacts(level, tilted);
        CHECK(m.count >= 1);
        for (int p = 0; p < m.count; ++p) CHECK_MSG(m.points[static_cast<size_t>(p)].normal.y > 0.99999f, "slant at " + std::to_string(i));
    }
}

void testABoxInACornerAndOverARidge() {
    Level room;
    build(room, cube(2.0f, true));
    const MeshCollision::Manifold corner = boxContacts(room, obbAt({1.6f, -1.6f, 0.0f}, {0.41f, 0.42f, 0.3f}));
    bool floor = false;
    bool wall = false;
    for (int p = 0; p < corner.count; ++p) {
        const glm::vec3 n = corner.points[static_cast<size_t>(p)].normal;
        floor = floor || n.y > 0.999f;
        wall = wall || n.x < -0.999f;
        CHECK_MSG(n.y > 0.999f || n.x < -0.999f, "no diagonal in a corner");
    }
    CHECK(floor && wall);

    // Balanced on the top edge of a block from outside, turned so its corner points down and in: the ridge's own direction.
    Level block;
    build(block, cube(1.0f, false));
    const float c = std::sqrt(0.5f);
    const glm::mat3 turned(glm::vec3(c, c, 0), glm::vec3(-c, c, 0), glm::vec3(0, 0, 1));
    const MeshCollision::Manifold ridge = boxContacts(block, obbAt({1.0f + 0.2f, 1.0f + 0.2f, 0.0f}, {0.3f, 0.3f, 0.2f}, turned));
    CHECK(ridge.count >= 1);
    for (int p = 0; p < ridge.count; ++p) {
        CHECK_NEAR(ridge.points[static_cast<size_t>(p)].normal.x, c);
        CHECK_NEAR(ridge.points[static_cast<size_t>(p)].normal.y, c);
        CHECK_NEAR(ridge.points[static_cast<size_t>(p)].penetration, 0.3f - 0.2f * std::sqrt(2.0f));
    }
}


// ---- The component, its cache, the file formats and the hash -----------------------------------------------------------------

std::string writeObj(const std::string& name, const Soup& soup) {
    const std::filesystem::path path = std::filesystem::temp_directory_path() / name;
    std::ofstream file(path, std::ios::binary);
    for (const glm::vec3& v : soup.positions) file << "v " << v.x << " " << v.y << " " << v.z << "\n";
    for (size_t i = 0; i + 2 < soup.indices.size(); i += 3) {
        file << "f " << soup.indices[i] + 1 << " " << soup.indices[i + 1] + 1 << " " << soup.indices[i + 2] + 1 << "\n";
    }
    return path.string();
}

// A glTF of one floor quad, its front up, under one node of the given scale.
std::string writeFloorGltf(const std::string& name, const glm::vec3& scale) {
    const float positions[12] = {-2.0f, 0.0f, -2.0f, -2.0f, 0.0f, 2.0f, 2.0f, 0.0f, 2.0f, 2.0f, 0.0f, -2.0f};
    const uint32_t indices[6] = {0, 1, 2, 0, 2, 3};
    std::string bytes(reinterpret_cast<const char*>(positions), sizeof(positions));
    bytes.append(reinterpret_cast<const char*>(indices), sizeof(indices));
    static const char* const kDigits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string encoded;
    for (size_t i = 0; i < bytes.size(); i += 3) {   // 72 bytes: a multiple of three, so there is no padding
        uint32_t group = 0;
        for (size_t k = 0; k < 3; ++k) group = (group << 8) | static_cast<uint8_t>(bytes[i + k]);
        for (int k = 3; k >= 0; --k) encoded += kDigits[(group >> (6 * k)) & 63u];
    }
    const std::filesystem::path path = std::filesystem::temp_directory_path() / name;
    std::ofstream file(path, std::ios::binary);
    file << R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0,"scale":[)" << scale.x << "," << scale.y << "," << scale.z
         << R"(]}],"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],"accessors":[{"bufferView":0,"componentType":5126,"count":4,)"
         << R"("type":"VEC3","min":[-2,0,-2],"max":[2,0,2]},{"bufferView":1,"componentType":5125,"count":6,"type":"SCALAR"}],"bufferViews":[{"buffer":0,)"
         << R"("byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":24}],"buffers":[{"byteLength":72,)"
         << R"("uri":"data:application/octet-stream;base64,)" << encoded << R"("}]})";
    return path.string();
}

// A node that mirrors its mesh turns the winding over with it, and the collider's faces are one-sided: they must still point where the file says.
void testAMirroredGltfNodeKeepsItsFront() {
    const std::array<glm::vec3, 4> scales{glm::vec3(1.0f), glm::vec3(-1.0f, 1.0f, 1.0f), glm::vec3(1.0f, 1.0f, -1.0f), glm::vec3(-1.0f, 1.0f, -1.0f)};
    for (size_t i = 0; i < scales.size(); ++i) {
        MeshColliderCache cache;
        const TriangleMesh* mesh = cache.Get("", writeFloorGltf("hp11_mirror" + std::to_string(i) + ".gltf", scales[i]));
        CHECK(mesh != nullptr);
        if (mesh == nullptr) continue;
        CHECK_EQ(mesh->triangles().size(), size_t{2});
        for (const TriangleMesh::Triangle& triangle : mesh->triangles()) {
            CHECK_MSG(triangle.normal.y > 0.99f, "scale " + std::to_string(i) + ": the front faces " + std::to_string(triangle.normal.y));
        }
    }
}

void testTheCacheBuildsOnceAndRemembersFailure() {
    MeshColliderCache cache;
    const TriangleMesh* box = cache.Get("Cube", "");
    CHECK(box != nullptr);
    if (box) {
        CHECK_EQ(box->triangles().size(), size_t{12});
        CHECK_EQ(box->vertices().size(), size_t{8});
        // The primitives wind outward: a one-sided collider made of one is solid from outside.
        for (const TriangleMesh::Triangle& t : box->triangles()) {
            const glm::vec3 centre = (box->vertices()[t.v[0]] + box->vertices()[t.v[1]] + box->vertices()[t.v[2]]) / 3.0f;
            CHECK(glm::dot(t.normal, centre) > 0.0f);
        }
    }
    CHECK(cache.Get("Cube", "") == box);
    const TriangleMesh* plane = cache.Get("Plane", "");
    CHECK(plane != nullptr);
    if (plane) {
        for (const TriangleMesh::Triangle& t : plane->triangles()) CHECK_NEAR(t.normal.y, 1.0f);
    }
    const TriangleMesh* ball = cache.Get("Sphere", "");
    CHECK(ball != nullptr);
    if (ball) {
        for (const TriangleMesh::Triangle& t : ball->triangles()) {
            CHECK(glm::dot(t.normal, ball->vertices()[t.v[0]]) > 0.0f);
        }
    }
    CHECK_EQ(cache.size(), size_t{3});
    CHECK(cache.Get("Nonsense", "") == nullptr);
    CHECK(cache.Get("", "no/such/file.obj") == nullptr);
    CHECK_EQ(cache.size(), size_t{5});
    CHECK(cache.Get("Nonsense", "") == nullptr);
    CHECK_EQ(cache.size(), size_t{5});

    const std::string path = writeObj("hp11_cache.obj", grid(1, 1.0f));
    const TriangleMesh* flat = cache.Get("", path);
    CHECK(flat != nullptr && flat->triangles().size() == 2);
    writeObj("hp11_cache.obj", grid(2, 1.0f));
    CHECK(cache.Get("", path) == flat && flat->triangles().size() == 2);
    CHECK_EQ(cache.Invalidate(path), size_t{1});
    CHECK_EQ(cache.Invalidate(path), size_t{0});
    const TriangleMesh* again = cache.Get("", path);
    CHECK(again != nullptr && again->triangles().size() == 8);
}

void testTheCacheKeepsWhatTheLastStepUsed() {
    MeshColliderCache cache;
    std::vector<std::string> paths;
    for (size_t i = 0; i <= MeshColliderCache::kMaxMeshes; ++i) paths.push_back(writeObj("hp11_trim" + std::to_string(i) + ".obj", grid(1, 1.0f)));
    cache.Trim();
    for (const std::string& path : paths) CHECK(cache.Get("", path) != nullptr);
    CHECK_EQ(cache.size(), MeshColliderCache::kMaxMeshes + 1);
    cache.Trim();
    // All were used by the generation just ended, so all stay.
    CHECK_EQ(cache.size(), MeshColliderCache::kMaxMeshes + 1);
    CHECK(cache.Get("", paths[0]) != nullptr);
    cache.Trim();
    CHECK_EQ(cache.size(), size_t{1});
    entt::registry registry;
    CHECK(&MeshColliderCache::For(registry) == &MeshColliderCache::For(registry));
}

void testAnEmptySourceIsTheMeshYouSee() {
    entt::registry registry;
    MeshColliderCache& cache = MeshColliderCache::For(registry);
    const entt::entity drawn = registry.create();
    registry.emplace<MeshComponent>(drawn).primitiveType = "Cube";
    registry.emplace<MeshColliderComponent>(drawn);
    const entt::entity bare = registry.create();
    registry.emplace<MeshColliderComponent>(bare);
    const TriangleMesh* mesh = cache.Get(registry, drawn, registry.get<MeshColliderComponent>(drawn));
    CHECK(mesh != nullptr && mesh->triangles().size() == 12);
    CHECK(cache.Get(registry, bare, registry.get<MeshColliderComponent>(bare)) == nullptr);
    // A source of its own wins over the drawn mesh.
    MeshColliderComponent own;
    own.sourcePrimitive = "Plane";
    const TriangleMesh* plane = cache.Get(registry, drawn, own);
    CHECK(plane != nullptr && plane->triangles().size() != 12);
}

void testTheSceneFileCarriesTheCollider() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity).tag = "Level";
    registry.emplace<TransformComponent>(entity);
    MeshColliderComponent& collider = registry.emplace<MeshColliderComponent>(entity);
    collider.sourcePath = "assets/models/level.obj";
    collider.sourcePrimitive = "Cube";
    collider.doubleSided = true;
    collider.isTrigger = true;
    collider.layer = 4u;
    collider.collidesWith = 5u;
    const entt::entity plain = registry.create();
    registry.emplace<TagComponent>(plain).tag = "Plain";
    registry.emplace<TransformComponent>(plain);
    registry.emplace<MeshColliderComponent>(plain);

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK(text.find("MeshCollider") != std::string::npos);
    entt::registry back;
    CHECK(SceneSerializer::DeserializeFromString(back, text).ok);
    int found = 0;
    for (auto [e, tag, mesh] : back.view<TagComponent, MeshColliderComponent>().each()) {
        ++found;
        if (tag.tag == "Level") {
            CHECK(mesh.sourcePath == "assets/models/level.obj" && mesh.sourcePrimitive == "Cube");
            CHECK(mesh.doubleSided && mesh.isTrigger);
            CHECK_EQ(mesh.layer, 4u);
            CHECK_EQ(mesh.collidesWith, 5u);
        } else {
            CHECK(mesh.sourcePath.empty() && mesh.sourcePrimitive.empty() && !mesh.doubleSided && !mesh.isTrigger);
            CHECK_EQ(mesh.layer, CollisionLayer::kDefault);
            CHECK_EQ(mesh.collidesWith, CollisionLayer::kAll);
        }
    }
    CHECK_EQ(found, 2);
}

void testARuntimeSaveTakesIt() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<MeshColliderComponent>(entity).sourcePrimitive = "Cube";
    registry.ctx().emplace<RuntimeState::DriverHooks>(
        RuntimeState::DriverHooks{[]() { return RuntimeState::DriverState{}; }, []() { return false; }});
    std::string why;
    const std::string block = RuntimeState::Capture(registry, why);
    CHECK_MSG(!block.empty() && why.empty(), why);
}

void testTheHashFollowsTheFileItCollides() {
    const std::string path = writeObj("hp11_hash.obj", grid(1, 1.0f));
    const auto make = [&path](entt::registry& registry) {
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        registry.emplace<MeshColliderComponent>(entity).sourcePath = path;
    };
    entt::registry first;
    make(first);
    const uint64_t cold = StateHash::Compute(first);
    CHECK_EQ(StateHash::Compute(first), cold);   // warm: the cache is not state
    entt::registry second;
    make(second);
    CHECK_EQ(StateHash::Compute(second), cold);

    writeObj("hp11_hash.obj", grid(2, 1.0f));
    entt::registry changed;
    make(changed);
    CHECK(StateHash::Compute(changed) != cold);
    std::filesystem::remove(path);
    entt::registry missing;
    make(missing);
    CHECK(StateHash::Compute(missing) != cold);
}


// ---- The solver --------------------------------------------------------------------------------------------------------------

struct Field {
    entt::registry registry;
    int files{0};

    entt::entity addMesh(const Soup& soup, const std::string& name, const glm::vec3& at = glm::vec3(0.0f), bool doubleSided = false) {
        const std::string path = writeObj("hp11_" + name + ".obj", soup);
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity).position = at;
        MeshColliderComponent& collider = registry.emplace<MeshColliderComponent>(entity);
        collider.sourcePath = path;
        collider.doubleSided = doubleSided;
        // No bounce from the level, so a body that stops stays where it stopped.
        registry.emplace<PhysicsMaterialComponent>(entity).restitution = 0.0f;
        return entity;
    }
    entt::entity body(const glm::vec3& at, const glm::vec3& velocity, float friction = 0.4f) {
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity).position = at;
        RigidBodyComponent& rigid = registry.emplace<RigidBodyComponent>(entity);
        rigid.velocity = velocity;
        rigid.restitution = 0.0f;
        rigid.friction = friction;
        return entity;
    }
    entt::entity box(const glm::vec3& at, const glm::vec3& size, const glm::vec3& velocity = glm::vec3(0.0f), float friction = 0.4f) {
        const entt::entity entity = body(at, velocity, friction);
        registry.emplace<BoxColliderComponent>(entity).size = size;
        return entity;
    }
    entt::entity sphere(const glm::vec3& at, float radius, const glm::vec3& velocity = glm::vec3(0.0f), float friction = 0.4f) {
        const entt::entity entity = body(at, velocity, friction);
        registry.emplace<SphereColliderComponent>(entity).radius = radius;
        return entity;
    }
    entt::entity capsule(const glm::vec3& at, float radius, float height, const glm::vec3& velocity = glm::vec3(0.0f)) {
        const entt::entity entity = body(at, velocity);
        CapsuleColliderComponent& collider = registry.emplace<CapsuleColliderComponent>(entity);
        collider.radius = radius;
        collider.height = height;
        return entity;
    }
    glm::vec3 at(entt::entity entity) const { return registry.get<TransformComponent>(entity).position; }
    void step(int ticks, std::vector<PhysicsSystem::Contact>* contacts = nullptr) {
        for (int i = 0; i < ticks; ++i) PhysicsSystem::Update(registry, 1.0f / 60.0f, contacts);
    }
};

Soup stairs() {
    Soup soup;
    const auto quad = [&soup](const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d) {
        const uint32_t base = static_cast<uint32_t>(soup.positions.size());
        for (const glm::vec3& v : {a, b, c, d}) soup.positions.push_back(v);
        for (const uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) soup.indices.push_back(base + i);
    };
    for (int k = 0; k < 4; ++k) {
        const float x0 = static_cast<float>(k);
        const float y = 0.25f * static_cast<float>(k);
        quad({x0, y, -2.0f}, {x0, y, 2.0f}, {x0 + 1.0f, y, 2.0f}, {x0 + 1.0f, y, -2.0f});   // tread, up
        if (k > 0) quad({x0, y - 0.25f, -2.0f}, {x0, y - 0.25f, 2.0f}, {x0, y, 2.0f}, {x0, y, -2.0f});   // riser, -x
    }
    return soup;
}

void testBodiesRestOnAMeshFloor() {
    Field field;
    field.addMesh(grid(10, 1.0f), "floor");
    const entt::entity box = field.box({0.1f, 1.0f, -0.2f}, glm::vec3(1.0f));
    const entt::entity ball = field.sphere({2.5f, 1.0f, 2.0f}, 0.5f);
    const entt::entity pill = field.capsule({-2.5f, 1.5f, 1.0f}, 0.3f, 1.2f);
    std::vector<PhysicsSystem::Contact> contacts;
    field.step(1);
    field.step(180, &contacts);
    CHECK_MSG(std::fabs(field.at(box).y - 0.5f) < 0.02f, "box " + std::to_string(field.at(box).y));
    CHECK_MSG(std::fabs(field.at(ball).y - 0.5f) < 0.02f, "ball " + std::to_string(field.at(ball).y));
    CHECK_MSG(std::fabs(field.at(pill).y - 0.6f) < 0.02f, "capsule " + std::to_string(field.at(pill).y));
    // It drifts a little as it lands, on a box floor as on a mesh one (the solver takes its points in turn): the same box on a box of that size is
    // the measure.
    Field boxes;
    const entt::entity slab = boxes.registry.create();
    boxes.registry.emplace<TransformComponent>(slab).position = glm::vec3(0.0f, -0.5f, 0.0f);
    boxes.registry.emplace<BoxColliderComponent>(slab).size = glm::vec3(10.0f, 1.0f, 10.0f);
    boxes.registry.emplace<PhysicsMaterialComponent>(slab).restitution = 0.0f;
    const entt::entity twin = boxes.box({0.1f, 1.0f, -0.2f}, glm::vec3(1.0f));
    boxes.step(181);
    CHECK_MSG(std::fabs(field.at(box).x - boxes.at(twin).x) < 0.03f && std::fabs(field.at(box).z - boxes.at(twin).z) < 0.03f,
              std::to_string(field.at(box).x) + " " + std::to_string(field.at(box).z) + " against " + std::to_string(boxes.at(twin).x) + " " +
                  std::to_string(boxes.at(twin).z));
    CHECK(field.registry.get<RigidBodyComponent>(box).isSleeping);
    CHECK(field.registry.get<RigidBodyComponent>(ball).isSleeping);
    CHECK(!contacts.empty());
}

void testSlidingAndRollingAcrossSeamsIsSmooth() {
    Field field;
    field.addMesh(grid(16, 0.5f), "seams");
    const entt::entity box = field.box({-3.0f, 0.5f, -1.5f}, glm::vec3(1.0f), {4.0f, 0.0f, 0.3f}, 0.0f);
    const entt::entity ball = field.sphere({-3.0f, 0.25f, 1.5f}, 0.25f, {4.0f, 0.0f, 0.2f}, 0.0f);
    float worstBox = 0.0f;
    float worstBall = 0.0f;
    for (int i = 0; i < 80; ++i) {
        field.step(1);
        worstBox = std::max(worstBox, std::fabs(field.at(box).y - 0.5f));
        worstBall = std::max(worstBall, std::fabs(field.at(ball).y - 0.25f));
    }
    CHECK_MSG(worstBox < 0.01f, "box bumps " + std::to_string(worstBox));
    CHECK_MSG(worstBall < 0.01f, "ball bumps " + std::to_string(worstBall));
    CHECK_MSG(field.at(box).x > 2.0f, "box keeps going " + std::to_string(field.at(box).x));
    CHECK_MSG(field.at(ball).x > 2.0f, "ball keeps going " + std::to_string(field.at(ball).x));
}

void testStairs() {
    Field field;
    field.addMesh(stairs(), "stairs");
    const entt::entity low = field.sphere({0.5f, 0.8f, 0.0f}, 0.3f);
    const entt::entity high = field.box({3.5f, 2.0f, 0.0f}, glm::vec3(0.6f));
    // Rolled at the riser from the tread below it, it stops against it, on the tread.
    const entt::entity roller = field.sphere({1.5f, 0.45f, 1.2f}, 0.2f, {2.0f, 0.0f, 0.0f}, 0.0f);
    field.step(200);
    CHECK_MSG(std::fabs(field.at(low).y - 0.3f) < 0.02f, "low " + std::to_string(field.at(low).y));
    CHECK_MSG(std::fabs(field.at(high).y - 1.05f) < 0.02f, "high " + std::to_string(field.at(high).y));
    CHECK_MSG(field.at(roller).x < 2.0f - 0.18f && field.at(roller).x > 2.0f - 0.25f, "roller " + std::to_string(field.at(roller).x));
    CHECK_MSG(std::fabs(field.at(roller).y - 0.45f) < 0.02f, "roller height " + std::to_string(field.at(roller).y));
}

// A wall a gap away while the floor touches: the mesh must treat the wall as two boxes would treat it, gap and all, and not as a pair that already
// touches. The same room made of boxes is the oracle, for a ball that stops at the wall and one that bounces off it.
void testAGapIsAGapWhateverElseTouches() {
    const auto run = [](bool mesh, float speed, float bounce) {
        Field field;
        if (mesh) {
            const entt::entity room = field.addMesh(cube(4.0f, true), "room");
            field.registry.get<PhysicsMaterialComponent>(room).restitution = bounce;
        } else {
            for (const auto& [centre, size] : {std::pair<glm::vec3, glm::vec3>{{0.0f, -4.5f, 0.0f}, {8.0f, 1.0f, 8.0f}},
                                               std::pair<glm::vec3, glm::vec3>{{4.5f, 0.0f, 0.0f}, {1.0f, 8.0f, 8.0f}}}) {
                const entt::entity wall = field.registry.create();
                field.registry.emplace<TransformComponent>(wall).position = centre;
                field.registry.emplace<BoxColliderComponent>(wall).size = size;
                field.registry.emplace<PhysicsMaterialComponent>(wall).restitution = bounce;
            }
        }
        const entt::entity ball = field.sphere({1.0f, -3.751f, 0.0f}, 0.25f, {speed, 0.0f, 0.0f}, 0.0f);
        field.registry.get<RigidBodyComponent>(ball).restitution = bounce;
        std::vector<float> xs;
        for (int i = 0; i < 60; ++i) {
            field.step(1);
            xs.push_back(field.at(ball).x);
        }
        return xs;
    };
    for (const float speed : {5.3f, 7.0f, 11.0f}) {
        for (const float bounce : {0.0f, 0.8f}) {
            const std::vector<float> boxes = run(false, speed, bounce);
            const std::vector<float> triangles = run(true, speed, bounce);
            float worst = 0.0f;
            for (size_t i = 0; i < boxes.size(); ++i) worst = std::max(worst, std::fabs(boxes[i] - triangles[i]));
            CHECK_MSG(worst < 0.01f, "speed " + std::to_string(speed) + " bounce " + std::to_string(bounce) + " differs by " + std::to_string(worst));
        }
    }
}

void testAFastSphereDoesNotPassThrough() {
    Field field;
    field.addMesh(grid(4, 4.0f), "thin");
    const entt::entity ball = field.sphere({0.3f, 1.0f, 0.3f}, 0.1f, {0.0f, -40.0f, 0.0f});
    field.step(30);
    CHECK_MSG(field.at(ball).y > 0.05f, "through: " + std::to_string(field.at(ball).y));
    CHECK_MSG(field.at(ball).y < 0.2f, "left hanging: " + std::to_string(field.at(ball).y));
}

void testOneSidedMeshInTheSolver() {
    Field one;
    one.addMesh(grid(4, 1.0f), "onesided");
    const entt::entity below = one.sphere({0.0f, -0.3f, 0.0f}, 0.2f);
    one.step(60);
    CHECK_MSG(one.at(below).y < -2.0f, "a shape under a one-sided floor falls on: " + std::to_string(one.at(below).y));
    Field two;
    two.addMesh(grid(4, 1.0f), "twosided", glm::vec3(0.0f), true);
    const entt::entity under = two.sphere({0.0f, -1.0f, 0.0f}, 0.2f, {0.0f, 12.0f, 0.0f});
    two.step(3);
    CHECK_MSG(two.at(under).y < -0.19f, "a double-sided floor stops a shape from below: " + std::to_string(two.at(under).y));
}

// Spheres dropped on a bumpy triangle field: none may end up deeper in it than the solver's slop, by the brute-force distance to every triangle.
void testSpheresDroppedOnBumpyGroundRestOnIt() {
    Lcg rng{77u};
    Soup ground = grid(12, 0.5f);
    for (glm::vec3& v : ground.positions) v.y = rng.point(0.25f).x;
    Field field;
    const entt::entity level = field.addMesh(ground, "bumps");
    std::vector<entt::entity> balls;
    for (int i = 0; i < 25; ++i) {
        const float x = -2.0f + static_cast<float>(i % 5);
        const float z = -2.0f + static_cast<float>(i / 5);
        balls.push_back(field.sphere({x * 0.9f, 1.0f + 0.1f * static_cast<float>(i % 3), z * 0.9f}, 0.2f, glm::vec3(0.0f), 0.8f));
    }
    field.step(360);
    const TriangleMesh* mesh = MeshColliderCache::For(field.registry).Get(field.registry, level, field.registry.get<MeshColliderComponent>(level));
    CHECK(mesh != nullptr);
    if (!mesh) return;
    const auto distanceTo = [mesh](const glm::vec3& p, float& above) {
        float nearest = 1e9f;
        for (const TriangleMesh::Triangle& t : mesh->triangles()) {
            MeshCollision::WorldTriangle world;
            for (int k = 0; k < 3; ++k) world.p[static_cast<size_t>(k)] = mesh->vertices()[t.v[static_cast<size_t>(k)]];
            const float d = sampledDistance(p, world.p[0], world.p[1], world.p[2], 100);
            if (d < nearest) {
                nearest = d;
                above = glm::dot(p - world.p[0], t.normal);
            }
        }
        return nearest;
    };
    int resting = 0;
    for (const entt::entity ball : balls) {
        const glm::vec3 p = field.at(ball);
        if (std::fabs(p.x) > 2.9f || std::fabs(p.z) > 2.9f) continue;   // rolled off the edge
        float above = 0.0f;
        const float d = distanceTo(p, above);
        CHECK_MSG(above > 0.0f, "under the ground at y " + std::to_string(p.y));
        CHECK_MSG(d > 0.2f - 0.015f, "buried " + std::to_string(0.2f - d));
        if (d < 0.2f + 0.02f) ++resting;
    }
    CHECK_MSG(resting > 15, "resting " + std::to_string(resting));
}

void testAMeshThatTouchesNothingChangesNothing() {
    const auto run = [](bool withMesh, const glm::vec3& meshAt) {
        Field field;
        const entt::entity floor = field.registry.create();
        field.registry.emplace<TransformComponent>(floor).position = glm::vec3(0.0f, -0.5f, 0.0f);
        field.registry.emplace<BoxColliderComponent>(floor).size = glm::vec3(20.0f, 1.0f, 20.0f);
        if (withMesh) field.addMesh(grid(2, 1.0f), "far", meshAt);
        std::vector<entt::entity> bodies;
        for (int i = 0; i < 6; ++i) bodies.push_back(field.box({0.1f * static_cast<float>(i), 0.6f + 1.05f * static_cast<float>(i), 0.0f}, glm::vec3(1.0f)));
        field.step(90);
        std::vector<glm::vec3> out;
        for (const entt::entity e : bodies) out.push_back(field.at(e));
        return out;
    };
    const std::vector<glm::vec3> without = run(false, glm::vec3(0.0f));
    const std::vector<glm::vec3> far = run(true, glm::vec3(50.0f, 0.0f, 0.0f));
    CHECK(std::memcmp(without.data(), far.data(), without.size() * sizeof(glm::vec3)) == 0);
    // The control: a mesh under the stack's feet, above the floor, is collided and moves the stack.
    const std::vector<glm::vec3> near = run(true, glm::vec3(0.0f, 0.05f, 0.0f));
    CHECK(std::memcmp(without.data(), near.data(), without.size() * sizeof(glm::vec3)) != 0);
}

void testATriggerMeshReportsAndLetsThrough() {
    Field field;
    const entt::entity level = field.addMesh(grid(4, 1.0f), "trigger");
    field.registry.get<MeshColliderComponent>(level).isTrigger = true;
    const entt::entity ball = field.sphere({0.0f, 0.5f, 0.0f}, 0.2f);
    bool touched = false;
    for (int i = 0; i < 60; ++i) {
        std::vector<PhysicsSystem::Contact> contacts;
        field.step(1, &contacts);
        for (const PhysicsSystem::Contact& c : contacts) touched = touched || c.isTrigger;
    }
    CHECK(touched);
    CHECK(field.at(ball).y < -1.0f);
}

void testAHullOnAMeshFloor() {
    Field field;
    field.addMesh(grid(8, 0.5f), "hullfloor");
    const entt::entity hull = field.body({0.3f, 1.0f, 0.1f}, glm::vec3(0.0f));
    field.registry.emplace<ConvexHullColliderComponent>(hull).sourcePrimitive = "Cube";
    field.step(180);
    const float half = ModelLoader::kCubeSize * 0.5f;
    CHECK_MSG(std::fabs(field.at(hull).y - half) < 0.02f, "hull " + std::to_string(field.at(hull).y));
}

void testASecondRunIsTheSameBytes() {
    const auto run = []() {
        Lcg rng{5u};
        Soup ground = grid(8, 0.5f);
        for (glm::vec3& v : ground.positions) v.y = rng.point(0.2f).x;
        Field field;
        field.addMesh(ground, "twice");
        std::vector<entt::entity> bodies;
        for (int i = 0; i < 12; ++i) {
            const glm::vec3 p(-1.5f + 0.3f * static_cast<float>(i), 0.8f + 0.3f * static_cast<float>(i), 0.1f * static_cast<float>(i % 4));
            bodies.push_back(i % 3 == 0 ? field.box(p, glm::vec3(0.4f)) : i % 3 == 1 ? field.sphere(p, 0.2f) : field.capsule(p, 0.15f, 0.6f));
        }
        field.step(120);
        std::vector<uint8_t> out;
        for (const entt::entity e : bodies) {
            const auto& t = field.registry.get<TransformComponent>(e);
            const auto* bytes = reinterpret_cast<const uint8_t*>(&t.position);
            out.insert(out.end(), bytes, bytes + sizeof(t.position));
            const auto* spin = reinterpret_cast<const uint8_t*>(&t.rotation);
            out.insert(out.end(), spin, spin + sizeof(t.rotation));
        }
        return out;
    };
    CHECK(run() == run());
}

// ---- The queries --------------------------------------------------------------------------------------------------------------

// The oracles below are in doubles and this suite's own: a closest point of a triangle (Ericson, Real-Time Collision Detection 5.1.5), and the distances
// built on it.
using Tri = std::array<glm::dvec3, 3>;

glm::dvec3 nearestOnTri(const glm::dvec3& p, const Tri& t) {
    const glm::dvec3 ab = t[1] - t[0], ac = t[2] - t[0], ap = p - t[0];
    const double d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) return t[0];
    const glm::dvec3 bp = p - t[1];
    const double d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) return t[1];
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) return t[0] + ab * (d1 / (d1 - d3));
    const glm::dvec3 cp = p - t[2];
    const double d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) return t[2];
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) return t[0] + ac * (d2 / (d2 - d6));
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) return t[1] + (t[2] - t[1]) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const double denom = 1.0 / (va + vb + vc);
    return t[0] + ab * (vb * denom) + ac * (vc * denom);
}

double pointDistance(const glm::dvec3& p, const Tri& t) { return glm::length(p - nearestOnTri(p, t)); }

double segmentsApart(const glm::dvec3& p0, const glm::dvec3& p1, const glm::dvec3& q0, const glm::dvec3& q1) {
    const glm::dvec3 d1 = p1 - p0, d2 = q1 - q0, r = p0 - q0;
    const double a = glm::dot(d1, d1), e = glm::dot(d2, d2), f = glm::dot(d2, r);
    double s = 0.0, u = 0.0;
    const double c = glm::dot(d1, r), b = glm::dot(d1, d2);
    const double denom = a * e - b * b;
    if (denom > 1e-18) s = glm::clamp((b * f - c * e) / denom, 0.0, 1.0);
    u = e > 0.0 ? (b * s + f) / e : 0.0;
    if (u < 0.0) {
        u = 0.0;
        s = a > 0.0 ? glm::clamp(-c / a, 0.0, 1.0) : 0.0;
    } else if (u > 1.0) {
        u = 1.0;
        s = a > 0.0 ? glm::clamp((b - c) / a, 0.0, 1.0) : 0.0;
    }
    return glm::length((p0 + d1 * s) - (q0 + d2 * u));
}

double segmentToTri(const glm::dvec3& a, const glm::dvec3& b, const Tri& t) {
    const glm::dvec3 n = glm::cross(t[1] - t[0], t[2] - t[0]);
    const double ha = glm::dot(a - t[0], n), hb = glm::dot(b - t[0], n);
    if ((ha < 0.0) != (hb < 0.0)) {
        const glm::dvec3 x = a + (b - a) * (ha / (ha - hb));
        if (glm::length(x - nearestOnTri(x, t)) < 1e-12) return 0.0;
    }
    double best = std::min(pointDistance(a, t), pointDistance(b, t));
    for (int k = 0; k < 3; ++k) best = std::min(best, segmentsApart(a, b, t[static_cast<size_t>(k)], t[static_cast<size_t>((k + 1) % 3)]));
    return best;
}

double nearestOf(const std::vector<Tri>& tris, const glm::dvec3& a, const glm::dvec3& b) {
    double best = 1e30;
    for (const Tri& t : tris) best = std::min(best, segmentToTri(a, b, t));
    return best;
}

TransformComponent placement(Lcg& rng, bool mirrored) {
    TransformComponent transform;
    transform.position = rng.point(1.5f);
    transform.rotation = rng.point(3.1f);
    {
        const float z = rng.range(0.7f, 1.6f);
        const float y = rng.range(0.7f, 1.6f);
        const float x = rng.range(0.7f, 1.6f);
        transform.scale = glm::vec3(x, y, z);
    }
    if (mirrored) transform.scale.x = -transform.scale.x;
    return transform;
}

// A registry with one mesh in it, and its triangles in the world.
struct MeshScene {
    entt::registry registry;
    entt::entity mesh{entt::null};
    std::vector<Tri> tris;

    MeshScene(const Soup& soup, const std::string& name, const TransformComponent& transform, bool doubleSided) {
        const std::string path = writeObj("hp11_q_" + name + ".obj", soup);
        mesh = registry.create();
        registry.emplace<TransformComponent>(mesh) = transform;
        MeshColliderComponent& collider = registry.emplace<MeshColliderComponent>(mesh);
        collider.sourcePath = path;
        collider.doubleSided = doubleSided;
        const glm::mat4 world = transform.getModelMatrix();
        for (size_t i = 0; i + 2 < soup.indices.size(); i += 3) {
            Tri t;
            for (size_t k = 0; k < 3; ++k) t[k] = glm::dvec3(glm::vec3(world * glm::vec4(soup.positions[soup.indices[i + k]], 1.0f)));
            tris.push_back(t);
        }
    }
};

// Moller-Trumbore in doubles, either face; false also when the answer is at an edge or a corner, where the boundary tests decide instead.
bool clearRayHit(const glm::dvec3& o, const glm::dvec3& d, const Tri& t, double& out, bool& near) {
    near = false;
    const glm::dvec3 e1 = t[1] - t[0], e2 = t[2] - t[0], p = glm::cross(d, e2);
    const double det = glm::dot(e1, p);
    if (std::fabs(det) < 1e-12) return false;
    const glm::dvec3 s = o - t[0], q = glm::cross(s, e1);
    const double u = glm::dot(s, p) / det, v = glm::dot(d, q) / det, w = 1.0 - u - v;
    out = glm::dot(e2, q) / det;
    if (out < 0.0) return false;
    if (std::min({u, v, w}) < -1e-4) return false;
    near = std::min({u, v, w}) < 1e-4;
    return true;
}

void testRaysAgreeWithEveryTriangle() {
    Lcg rng{71u};
    int hits = 0;
    int misses = 0;
    int controlDisagreements = 0;
    for (int round = 0; round < 12; ++round) {
        const Soup soup = randomSoup(rng, 60, 2.0f, 0.7f);
        const TransformComponent transform = placement(rng, round % 3 == 0);
        MeshScene scene(soup, "rays" + std::to_string(round), transform, false);
        // The control: every tenth triangle missing, asked the same questions against the whole list.
        Soup holed = soup;
        holed.indices.clear();
        for (size_t i = 0; i + 2 < soup.indices.size(); i += 3) {
            if ((i / 3) % 4 != 0) holed.indices.insert(holed.indices.end(), soup.indices.begin() + static_cast<long>(i), soup.indices.begin() + static_cast<long>(i) + 3);
        }
        MeshScene broken(holed, "raysholed" + std::to_string(round), transform, false);
        for (int ray = 0; ray < 150; ++ray) {
            const glm::vec3 origin = rng.point(6.0f);
            const glm::vec3 direction = glm::normalize(rng.point(2.0f) - origin);
            const float range = 12.0f;
            double best = 1e30;
            double nearest = 1e30;   // of the ambiguous ones
            glm::dvec3 normal(0.0);
            for (const Tri& t : scene.tris) {
                double at = 0.0;
                bool near = false;
                if (!clearRayHit(glm::dvec3(origin), glm::dvec3(direction), t, at, near) || at > range) continue;
                if (near) {
                    nearest = std::min(nearest, at);
                } else if (at < best) {
                    best = at;
                    normal = glm::normalize(glm::cross(t[1] - t[0], t[2] - t[0]));
                    if (glm::dot(normal, glm::dvec3(direction)) > 0.0) normal = -normal;
                }
            }
            if (nearest <= best + 1e-4 && nearest < 1e29) continue;
            const auto hit = PhysicsSystem::Raycast(scene.registry, origin, direction, range, QueryFilter{});
            const auto holedHit = PhysicsSystem::Raycast(broken.registry, origin, direction, range, QueryFilter{});
            if (best > range) {
                ++misses;
                CHECK(!hit.hit);
                continue;
            }
            ++hits;
            CHECK(hit.hit && hit.entity == scene.mesh);
            if (!hit.hit) continue;
            CHECK_MSG(std::fabs(hit.distance - best) < 1e-4 * (1.0 + best), "distance " + std::to_string(hit.distance) + " for " + std::to_string(best));
            CHECK_MSG(glm::dot(glm::dvec3(hit.normal), normal) > 0.999, "normal");
            CHECK(!hit.startsInside);
            if (!holedHit.hit || std::fabs(holedHit.distance - best) > 1e-3) ++controlDisagreements;
        }
    }
    CHECK_MSG(hits > 200 && misses > 100, std::to_string(hits) + " hits, " + std::to_string(misses) + " misses");
    CHECK_MSG(controlDisagreements > 20, "a mesh with holes agreed: " + std::to_string(controlDisagreements));
}

// Straight down on every inner vertex and edge of a turned and shifted grid: the ray goes through the seam, not between the two triangles.
void testRaysDoNotSlipBetweenTriangles() {
    const Soup soup = grid(8, 0.37f);
    TransformComponent transform;
    transform.position = glm::vec3(0.13f, -0.7f, 0.29f);
    transform.rotation = glm::vec3(0.0f, 0.3f, 0.0f);
    transform.scale = glm::vec3(1.3f, 1.0f, 0.9f);
    MeshScene scene(soup, "seamrays", transform, false);
    const glm::mat4 world = transform.getModelMatrix();
    int tried = 0;
    const auto down = [&](const glm::vec3& local) {
        const glm::vec3 target = glm::vec3(world * glm::vec4(local, 1.0f));
        const auto hit = PhysicsSystem::Raycast(scene.registry, target + glm::vec3(0.0f, 2.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), 10.0f, QueryFilter{});
        ++tried;
        CHECK_MSG(hit.hit && std::fabs(hit.distance - 2.0f) < 1e-4f && hit.normal.y > 0.999f,
                  "slipped at " + std::to_string(local.x) + " " + std::to_string(local.z));
    };
    const float cell = 0.37f;
    const float half = cell * 4.0f;
    for (int z = 1; z < 8; ++z) {
        for (int x = 1; x < 8; ++x) {
            const glm::vec3 at(static_cast<float>(x) * cell - half, 0.0f, static_cast<float>(z) * cell - half);
            down(at);                                                  // a vertex
            down(at + glm::vec3(cell * 0.5f, 0.0f, 0.0f));             // an edge
            down(at + glm::vec3(0.0f, 0.0f, cell * 0.5f));
            down(at + glm::vec3(cell * 0.5f, 0.0f, cell * 0.5f));      // a diagonal
        }
    }
    CHECK_EQ(tried, 196);
}

// The queries of before S3 had no mesh to be approximate about: under that switch a mesh is still its triangles, not their box.
void testTheApproximateQueriesSeeTheTriangles() {
    Soup one;
    one.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 1}};
    one.indices = {0, 1, 2};
    MeshScene scene(one, "onetriangle", TransformComponent{}, true);
    QueryFilter old;
    old.approximateShapes = true;
    // Down through the part of the triangle's box that the triangle is not in.
    CHECK(!PhysicsSystem::Raycast(scene.registry, {0.9f, 3.0f, 0.9f}, {0.0f, -1.0f, 0.0f}, 10.0f, old).hit);
    CHECK(PhysicsSystem::Raycast(scene.registry, {0.2f, 3.0f, 0.2f}, {0.0f, -1.0f, 0.0f}, 10.0f, old).hit);
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapSphere(scene.registry, {0.95f, 0.9f, 0.9f}, 0.2f, found, old);
    CHECK(found.empty());
    PhysicsSystem::OverlapSphere(scene.registry, {0.2f, 0.25f, 0.2f}, 0.2f, found, old);
    CHECK_EQ(found.size(), static_cast<size_t>(1));
    std::vector<PhysicsSystem::RayHit> all;
    PhysicsSystem::RaycastAll(scene.registry, {0.2f, 3.0f, 0.2f}, {0.0f, -1.0f, 0.0f}, 10.0f, old, all);
    CHECK_EQ(all.size(), static_cast<size_t>(1));
}

void testOverlapsAgreeWithEveryTriangle() {
    Lcg rng{73u};
    int inside[3] = {0, 0, 0};
    int outside[3] = {0, 0, 0};
    for (int round = 0; round < 10; ++round) {
        const Soup soup = randomSoup(rng, 40, 1.5f, 0.6f);
        MeshScene scene(soup, "overlap" + std::to_string(round), placement(rng, round % 3 == 0), true);
        for (int i = 0; i < 80; ++i) {
            const glm::vec3 centre = rng.point(2.5f);
            const float radius = rng.range(0.1f, 0.6f);
            const glm::vec3 axis = glm::normalize(rng.point(1.0f) + glm::vec3(1e-3f));
            const int kind = i % 3;
            std::vector<PhysicsSystem::OverlapHit> hits;
            PhysicsShape probe;
            bool expected = false;
            double apart = 0.0;
            if (kind == 2) {
                const glm::mat3 turn = randomRotation(rng);
                const float hz = rng.range(0.1f, 0.6f);
                const float hy = rng.range(0.1f, 0.6f);
                const float hx = rng.range(0.1f, 0.6f);
                const CollisionSAT::Obb box = obbAt(centre, glm::vec3(hx, hy, hz), turn);
                CollisionSAT::Obb bigger = box;
                CollisionSAT::Obb smaller = box;
                bigger.halfExtent += glm::vec3(1e-3f);
                smaller.halfExtent -= glm::vec3(1e-3f);
                bool some = false;
                bool sure = false;
                for (const Tri& t : scene.tris) {
                    some = some || boxMeetsTriangle(bigger, glm::vec3(t[0]), glm::vec3(t[1]), glm::vec3(t[2]));
                    sure = sure || boxMeetsTriangle(smaller, glm::vec3(t[0]), glm::vec3(t[1]), glm::vec3(t[2]));
                }
                if (some != sure) continue;
                expected = sure;
                probe = PhysicsShape::MakeBox(box.centre, box.axes, box.halfExtent);
            } else {
                const float length = kind == 1 ? rng.range(0.2f, 1.2f) : 0.0f;
                const glm::vec3 a = centre - axis * (length * 0.5f);
                const glm::vec3 b = centre + axis * (length * 0.5f);
                apart = nearestOf(scene.tris, glm::dvec3(a), glm::dvec3(b));
                if (std::fabs(apart - radius) < 1e-3) continue;
                expected = apart < radius;
                if (kind == 0) {
                    probe = PhysicsShape::MakeSphere(centre, radius);
                } else {
                    // The capsule's y axis along `axis`.
                    const glm::vec3 side = glm::normalize(glm::cross(axis, std::fabs(axis.x) < 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 0, 1)));
                    probe = PhysicsShape::MakeCapsule(centre, glm::mat3(side, axis, glm::cross(side, axis)), radius, length + radius * 2.0f);
                }
            }
            PhysicsSystem::OverlapShapeHits(scene.registry, probe, hits, QueryFilter{});
            (expected ? inside : outside)[kind] += 1;
            CHECK_MSG(hits.size() == (expected ? 1u : 0u), "kind " + std::to_string(kind) + " expected " + std::to_string(expected ? 1 : 0));
            if (hits.size() != 1) continue;
            CHECK(hits[0].entity == scene.mesh);
            CHECK(hits[0].part < scene.tris.size());
            CHECK_MSG(std::fabs(glm::length(hits[0].normal) - 1.0f) < 1e-3f, "unit normal");
            if (kind == 0 && hits[0].part < scene.tris.size() && apart > 1e-3) {
                const double deep = radius - pointDistance(glm::dvec3(centre), scene.tris[hits[0].part]);
                CHECK_MSG(std::fabs(hits[0].depth - deep) < 1e-3, "depth " + std::to_string(hits[0].depth) + " for " + std::to_string(deep));
                CHECK_MSG(std::fabs(hits[0].depth - (radius - apart)) < 1e-3, "not the deepest");
                const glm::dvec3 away = glm::normalize(glm::dvec3(centre) - nearestOnTri(glm::dvec3(centre), scene.tris[hits[0].part]));
                CHECK(glm::dot(glm::dvec3(hits[0].normal), away) > 0.99);
            }
        }
    }
    for (int kind = 0; kind < 3; ++kind) {
        CHECK_MSG(inside[kind] > 20 && outside[kind] > 20, std::to_string(kind) + ": " + std::to_string(inside[kind]) + " in, " + std::to_string(outside[kind]) + " out");
    }
}

// A mesh is a surface: no point is inside it, whatever it encloses.
void testNoPointIsInsideAMesh() {
    MeshScene scene(cube(1.0f, false), "hollow", TransformComponent{}, false);
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapPoint(scene.registry, {0.0f, 0.0f, 0.0f}, found, QueryFilter{});
    CHECK(found.empty());
    entt::registry solid;
    const entt::entity box = solid.create();
    solid.emplace<TransformComponent>(box);
    solid.emplace<BoxColliderComponent>(box).size = glm::vec3(2.0f);
    PhysicsSystem::OverlapPoint(solid, {0.0f, 0.0f, 0.0f}, found, QueryFilter{});
    CHECK_EQ(found.size(), static_cast<size_t>(1));
}

void testQueriesRespectTheFilterAndTheSide() {
    Field field;
    const entt::entity floor = field.addMesh(grid(4, 1.0f), "filtered");
    MeshColliderComponent& collider = field.registry.get<MeshColliderComponent>(floor);
    collider.layer = 4u;
    collider.isTrigger = true;
    const glm::vec3 above(0.3f, 1.0f, 0.2f);
    const glm::vec3 down(0.0f, -1.0f, 0.0f);
    QueryFilter filter;
    CHECK(!PhysicsSystem::Raycast(field.registry, above, down, 10.0f, filter).hit);   // triggers are not asked for
    filter.includeTriggers = true;
    CHECK(PhysicsSystem::Raycast(field.registry, above, down, 10.0f, filter).hit);
    filter.layerMask = 1u;
    CHECK(!PhysicsSystem::Raycast(field.registry, above, down, 10.0f, filter).hit);
    filter.layerMask = 4u;
    CHECK(PhysicsSystem::Raycast(field.registry, above, down, 10.0f, filter).hit);
    filter.ignore = floor;
    CHECK(!PhysicsSystem::Raycast(field.registry, above, down, 10.0f, filter).hit);

    // One-sided: a ray hits either face (as it does terrain); a shape from behind is not stopped and not overlapped.
    collider.isTrigger = false;
    const auto below = PhysicsSystem::Raycast(field.registry, {0.3f, -1.0f, 0.2f}, {0.0f, 1.0f, 0.0f}, 10.0f, QueryFilter{});
    CHECK(below.hit && below.normal.y < -0.999f);
    std::vector<entt::entity> found;
    PhysicsSystem::OverlapShape(field.registry, PhysicsShape::MakeSphere({0.3f, -0.1f, 0.2f}, 0.3f), found, QueryFilter{});
    CHECK(found.empty());
    PhysicsSystem::OverlapShape(field.registry, PhysicsShape::MakeSphere({0.3f, 0.1f, 0.2f}, 0.3f), found, QueryFilter{});
    CHECK_EQ(found.size(), static_cast<size_t>(1));
    const PhysicsShape ball = PhysicsShape::MakeSphere({0.3f, -1.0f, 0.2f}, 0.3f);
    CHECK(!PhysicsSystem::ShapeCast(field.registry, ball, {0.0f, 2.0f, 0.0f}, QueryFilter{}).hit);
    collider.doubleSided = true;
    const ShapeCastHit hit = PhysicsSystem::ShapeCast(field.registry, ball, {0.0f, 2.0f, 0.0f}, QueryFilter{});
    CHECK_MSG(hit.hit && std::fabs(hit.distance - 0.7f) < 1e-3f && hit.normal.y < -0.999f, "from below " + std::to_string(hit.distance));
    CHECK(PhysicsSystem::IsGrounded(field.registry, {0.3f, 0.05f, 0.2f}, 0.1f));
    CHECK(!PhysicsSystem::IsGrounded(field.registry, {0.3f, 0.2f, 0.2f}, 0.1f));
}

// Each cast against every triangle, sampled along the motion: at the answer the shape touches, and before it it did not.
void testCastsAgreeWithSteppedSweeps() {
    Lcg rng{79u};
    int hits[3] = {0, 0, 0};
    int clear[3] = {0, 0, 0};
    for (int round = 0; round < 8; ++round) {
        const Soup soup = randomSoup(rng, 30, 1.5f, 0.6f);
        MeshScene scene(soup, "casts" + std::to_string(round), placement(rng, round % 3 == 0), true);
        for (int i = 0; i < 90; ++i) {
            const int kind = i % 3;
            const glm::vec3 centre = rng.point(3.5f);
            const float stretch = rng.range(0.5f, 1.4f);
            const glm::vec3 motion = (rng.point(1.5f) - centre) * stretch;
            const float radius = rng.range(0.1f, 0.4f);
            const glm::vec3 axis = glm::normalize(rng.point(1.0f) + glm::vec3(1e-3f));
            const float length = kind == 1 ? rng.range(0.2f, 0.9f) : 0.0f;
            const glm::mat3 turn = randomRotation(rng);
            const float hz = rng.range(0.1f, 0.4f);
            const float hy = rng.range(0.1f, 0.4f);
            const float hx = rng.range(0.1f, 0.4f);
            const CollisionSAT::Obb box = obbAt(centre, glm::vec3(hx, hy, hz), turn);
            const float travel = glm::length(motion);
            if (travel < 0.5f) continue;

            // Whether the shape, moved by `fraction` of the motion and grown by `grow`, meets the mesh.
            const auto meets = [&](double fraction, double grow) {
                const glm::vec3 at = motion * static_cast<float>(fraction);
                if (kind == 2) {
                    CollisionSAT::Obb moved = box;
                    moved.centre += at;
                    moved.halfExtent += glm::vec3(static_cast<float>(grow));
                    for (const Tri& t : scene.tris) {
                        if (boxMeetsTriangle(moved, glm::vec3(t[0]), glm::vec3(t[1]), glm::vec3(t[2]))) return true;
                    }
                    return false;
                }
                const glm::vec3 half = axis * (length * 0.5f);
                return nearestOf(scene.tris, glm::dvec3(centre + at - half), glm::dvec3(centre + at + half)) <= radius + grow;
            };
            if (meets(0.0, 0.02)) continue;   // a start in the mesh is the overlap's business

            PhysicsShape shape;
            if (kind == 0) {
                shape = PhysicsShape::MakeSphere(centre, radius);
            } else if (kind == 1) {
                const glm::vec3 side = glm::normalize(glm::cross(axis, std::fabs(axis.x) < 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 0, 1)));
                shape = PhysicsShape::MakeCapsule(centre, glm::mat3(side, axis, glm::cross(side, axis)), radius, length + radius * 2.0f);
            } else {
                shape = PhysicsShape::MakeBox(box.centre, box.axes, box.halfExtent);
            }
            const ShapeCastHit hit = PhysicsSystem::ShapeCast(scene.registry, shape, motion, QueryFilter{});
            const double end = hit.hit ? hit.fraction : 1.0;
            if (hit.hit) {
                ++hits[kind];
                CHECK(hit.entity == scene.mesh && !hit.startsOverlapping);
                CHECK(hit.part < scene.tris.size());
                CHECK_MSG(meets(hit.fraction, 3e-3), "kind " + std::to_string(kind) + " stopped short of the mesh at " + std::to_string(hit.fraction));
                CHECK(std::fabs(glm::length(hit.normal) - 1.0f) < 1e-3f);
                CHECK_MSG(glm::dot(hit.normal, motion) < 0.0f, "the normal faces the motion");
            } else {
                ++clear[kind];
            }
            // Nothing was passed on the way: sampled every few millimetres, a shape a little smaller meets nothing before the answer.
            const int samples = static_cast<int>(travel * end / 0.01) + 1;
            for (int k = 0; k <= samples; ++k) {
                const double fraction = end * k / samples - (hit.hit ? 3e-3 / travel : 0.0);
                if (fraction <= 0.0) continue;
                if (meets(fraction, -3e-3)) {
                    CHECK_MSG(false, "kind " + std::to_string(kind) + " went through at " + std::to_string(fraction) + " of " + std::to_string(end));
                    break;
                }
            }
        }
    }
    for (int kind = 0; kind < 3; ++kind) {
        CHECK_MSG(hits[kind] > 30 && clear[kind] > 20, std::to_string(kind) + ": " + std::to_string(hits[kind]) + " hits, " + std::to_string(clear[kind]) + " clear");
    }
}

// Sliding along a floor of many triangles stops at nothing, resting on it or a hair into it; into a step or down onto the floor it stops where it touches.
void testCastsSlideOverSeamsAndStopAtSteps() {
    Field field;
    field.addMesh(grid(10, 1.0f), "slide");
    const glm::vec3 along(6.0f, 0.0f, 1.7f);
    for (const float sink : {0.0f, 0.002f}) {
        const PhysicsShape ball = PhysicsShape::MakeSphere({-3.0f, 0.5f - sink, 0.13f}, 0.5f);
        const PhysicsShape box = PhysicsShape::MakeBox({-3.0f, 0.5f - sink, 0.13f}, glm::mat3(1.0f), glm::vec3(0.5f));
        const glm::mat3 lying(glm::vec3(1, 0, 0), glm::vec3(0, 0, 1), glm::vec3(0, -1, 0));
        const PhysicsShape capsule = PhysicsShape::MakeCapsule({-3.0f, 0.3f - sink, 0.13f}, lying, 0.3f, 1.6f);
        for (const PhysicsShape& shape : {ball, box, capsule}) {
            const ShapeCastHit hit = PhysicsSystem::ShapeCast(field.registry, shape, along, QueryFilter{});
            CHECK_MSG(!hit.hit, "caught on a seam at " + std::to_string(hit.distance) + ", part " + std::to_string(hit.part) + " sink " + std::to_string(sink));
        }
    }
    // The control: with the seams not filtered the same floor stops the box.
    {
        const std::string path = field.registry.get<MeshColliderComponent>(field.registry.view<MeshColliderComponent>().front()).sourcePath;
        const TriangleMesh* mesh = MeshColliderCache::For(field.registry).Get("", path);
        MeshCollision::Placed placed;
        CHECK(mesh && MeshCollision::Place(*mesh, glm::mat4(1.0f), false, placed));
        ShapeSweep::Caster caster;
        caster.box = true;
        caster.obb = obbAt({-3.0f, 0.498f, 0.13f}, glm::vec3(0.5f), glm::mat3(1.0f));
        uint32_t part = 0;
        CHECK(!MeshCollision::Sweep(placed, caster, along, 1e-4f, part).hit);
        placed.filterSeams = false;
        CHECK_MSG(MeshCollision::Sweep(placed, caster, along, 1e-4f, part).hit, "the unfiltered sweep caught nothing: the control shows nothing");
    }
    // Down onto a vertex of the grid: the distance to the floor, the floor's own normal.
    for (const PhysicsShape& shape : {PhysicsShape::MakeSphere({0.0f, 2.0f, 0.0f}, 0.5f), PhysicsShape::MakeBox({0.0f, 2.0f, 0.0f}, glm::mat3(1.0f), glm::vec3(0.5f)),
                                      PhysicsShape::MakeCapsule({0.0f, 2.0f, 0.0f}, glm::mat3(1.0f), 0.25f, 1.0f)}) {
        const ShapeCastHit hit = PhysicsSystem::ShapeCast(field.registry, shape, {0.0f, -5.0f, 0.0f}, QueryFilter{});
        CHECK_MSG(hit.hit && std::fabs(hit.distance - 1.5f) < 1e-3f && hit.normal.y > 0.999f, "down " + std::to_string(hit.distance));
    }
    // Into the riser of a step from its tread: the wall's distance and normal.
    Field steps;
    steps.addMesh(stairs(), "caststairs");
    const glm::vec3 into(1.0f, 0.0f, 0.0f);
    const ShapeCastHit ball = PhysicsSystem::ShapeCast(steps.registry, PhysicsShape::MakeSphere({0.5f, 0.2f, 0.0f}, 0.2f), into, QueryFilter{});
    CHECK_MSG(ball.hit && std::fabs(ball.distance - 0.3f) < 1e-3f && ball.normal.x < -0.999f, "ball " + std::to_string(ball.distance));
    const ShapeCastHit box = PhysicsSystem::ShapeCast(steps.registry, PhysicsShape::MakeBox({0.5f, 0.2f, 0.0f}, glm::mat3(1.0f), glm::vec3(0.2f)), into, QueryFilter{});
    CHECK_MSG(box.hit && std::fabs(box.distance - 0.3f) < 1e-3f && box.normal.x < -0.999f, "box " + std::to_string(box.distance));
    const ShapeCastHit capsule = PhysicsSystem::ShapeCast(steps.registry, PhysicsShape::MakeCapsule({0.5f, 0.3f, 0.0f}, glm::mat3(1.0f), 0.15f, 0.6f), into, QueryFilter{});
    CHECK_MSG(capsule.hit && std::fabs(capsule.distance - 0.35f) < 1e-3f && capsule.normal.x < -0.999f, "capsule " + std::to_string(capsule.distance));
}

// The mover walks a floor of many triangles and up a mesh staircase as it walks on boxes.
void testACharacterWalksOnAMesh() {
    const auto walk = [](Field& field, const glm::vec3& from, float speed, int ticks, std::vector<glm::vec3>& path) {
        const entt::entity walker = field.registry.create();
        field.registry.emplace<TransformComponent>(walker).position = from;
        RigidBodyComponent& rigid = field.registry.emplace<RigidBodyComponent>(walker);
        rigid.isKinematic = true;
        CapsuleColliderComponent& capsule = field.registry.emplace<CapsuleColliderComponent>(walker);
        capsule.radius = 0.3f;
        capsule.height = 1.0f;
        field.registry.emplace<CharacterControllerComponent>(walker).stepHeight = 0.3f;
        glm::vec3 velocity(0.0f);
        for (int i = 0; i < ticks; ++i) {
            velocity.x = speed;
            velocity.y -= 9.81f / 60.0f;
            velocity = CharacterController::Move(field.registry, walker, velocity, 1.0f / 60.0f).velocity;
            path.push_back(field.registry.get<TransformComponent>(walker).position);
        }
        return walker;
    };
    Field flat;
    flat.addMesh(grid(12, 0.5f), "walkfloor");
    std::vector<glm::vec3> path;
    const entt::entity walker = walk(flat, {-2.5f, 0.525f, 0.1f}, 2.0f, 120, path);
    CHECK(flat.registry.get<CharacterControllerComponent>(walker).state.grounded);
    CHECK_MSG(std::fabs(path.back().x - 1.5f) < 0.02f, "walked to " + std::to_string(path.back().x));
    float bumps = 0.0f;
    for (const glm::vec3& at : path) bumps = std::max(bumps, std::fabs(at.y - path.front().y));
    CHECK_MSG(bumps < 0.005f, "bumped " + std::to_string(bumps));

    Field steps;
    steps.addMesh(stairs(), "walkstairs");
    path.clear();
    const entt::entity climber = walk(steps, {0.4f, 0.525f, 0.0f}, 1.5f, 120, path);
    CHECK(steps.registry.get<CharacterControllerComponent>(climber).state.grounded);
    // Three treads up: the fourth starts at x = 3, and it is at 0.75.
    CHECK_MSG(path.back().x > 3.0f && std::fabs(path.back().y - 1.27f) < 0.05f, "climbed to " + std::to_string(path.back().x) + " " + std::to_string(path.back().y));
}

// A piercing shot through two walls of one mesh, on their seams: each wall is one hit, and the second wall of the same mesh is a new one.
void testAPiercingShotMeetsEachWallOfAMeshOnce() {
    Soup walls;
    for (const float x : {2.0f, 4.0f}) {
        const uint32_t base = static_cast<uint32_t>(walls.positions.size());
        for (const glm::vec3& v : {glm::vec3(x, -1.0f, -1.0f), glm::vec3(x, -1.0f, 1.0f), glm::vec3(x, 1.0f, 1.0f), glm::vec3(x, 1.0f, -1.0f)}) walls.positions.push_back(v);
        for (const uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) walls.indices.push_back(base + i);
    }
    Field field;
    const entt::entity mesh = field.addMesh(walls, "walls");
    const entt::entity shot = field.registry.create();
    field.registry.emplace<TransformComponent>(shot);   // at the origin, so its path crosses both diagonals
    ProjectileComponent& projectile = field.registry.emplace<ProjectileComponent>(shot);
    projectile.velocity = glm::vec3(600.0f, 0.0f, 0.0f);
    projectile.gravityScale = 0.0f;
    projectile.radius = 0.05f;
    projectile.pierceCount = 5;
    std::vector<ProjectileHit> hits;
    for (int i = 0; i < 2; ++i) {
        ProjectileSystem::Update(field.registry, 1.0f / 60.0f);
        for (const ProjectileHit& hit : ProjectileSystem::Hits(field.registry)) hits.push_back(hit);
    }
    CHECK_EQ(hits.size(), static_cast<size_t>(2));
    if (hits.size() == 2) {
        CHECK(hits[0].other == mesh && hits[1].other == mesh);
        CHECK(std::fabs(hits[0].point.x - 2.0f) < 0.01f && std::fabs(hits[1].point.x - 4.0f) < 0.01f);
    }
}

// ---- The counters, the debug view and the editor ----

// A ball on a floor of 20,000 triangles asks the tree about a handful of them: the guardrail is counts, not milliseconds.
// A quad with its front toward whoever sees a, b, c counter-clockwise.
void addQuad(Soup& soup, const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d) {
    const uint32_t base = static_cast<uint32_t>(soup.positions.size());
    for (const glm::vec3& v : {a, b, c, d}) soup.positions.push_back(v);
    for (const uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) soup.indices.push_back(base + i);
}

// The hits of one piercing (and bouncing) shot against one mesh over `ticks` ticks.
std::vector<ProjectileHit> shootAt(const Soup& soup, const std::string& name, const glm::vec3& from, const glm::vec3& velocity, int ticks,
                                   uint32_t pierces, uint32_t bounces = 0) {
    Field field;
    field.addMesh(soup, name);
    const entt::entity shot = field.registry.create();
    field.registry.emplace<TransformComponent>(shot).position = from;
    ProjectileComponent& projectile = field.registry.emplace<ProjectileComponent>(shot);
    projectile.velocity = velocity;
    projectile.gravityScale = 0.0f;
    projectile.radius = 0.05f;
    projectile.pierceCount = pierces;
    projectile.bounceCount = bounces;
    std::vector<ProjectileHit> hits;
    for (int i = 0; i < ticks; ++i) {
        ProjectileSystem::Update(field.registry, 1.0f / 60.0f);
        for (const ProjectileHit& hit : ProjectileSystem::Hits(field.registry)) hits.push_back(hit);
    }
    return hits;
}

std::string pointsOf(const std::vector<ProjectileHit>& hits) {
    std::string out = std::to_string(hits.size()) + " hits";
    for (const ProjectileHit& hit : hits) out += " (" + std::to_string(hit.point.x) + ", " + std::to_string(hit.point.y) + ", " + std::to_string(hit.point.z) + ")";
    return out;
}

// A floor of two quads with a partition standing on the line between them: the partition's foot is welded to the floor.
Soup floorAndPartition() {
    Soup soup;
    addQuad(soup, {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f, 1.0f}, {2.0f, 0.0f, 1.0f}, {2.0f, 0.0f, -1.0f});
    addQuad(soup, {2.0f, 0.0f, -1.0f}, {2.0f, 0.0f, 1.0f}, {6.0f, 0.0f, 1.0f}, {6.0f, 0.0f, -1.0f});
    addQuad(soup, {2.0f, 0.0f, -1.0f}, {2.0f, 0.0f, 1.0f}, {2.0f, 2.0f, 1.0f}, {2.0f, 2.0f, -1.0f});
    return soup;
}

// Surfaces of one mesh that share a corner are not for that one surface: a shot through a wall still meets the floor it stands on and the wall
// that leans against it.
void testAPiercingShotMeetsASurfaceThatSharesACorner() {
    const std::vector<ProjectileHit> floor = shootAt(floorAndPartition(), "partition", {0.0f, 1.5f, 0.3f}, {60.0f, -30.0f, 0.0f}, 6, 5);
    CHECK_MSG(floor.size() == 2 && std::fabs(floor[0].point.x - 2.0f) < 0.01f && std::fabs(floor[1].point.y) < 0.01f && floor[1].point.x > 2.5f,
              "the partition, then the floor behind it: " + pointsOf(floor));

    // Its one pierce spent on the partition, it bounces off that floor.
    const std::vector<ProjectileHit> bounced = shootAt(floorAndPartition(), "partition_bounce", {0.0f, 1.5f, 0.3f}, {60.0f, -30.0f, 0.0f}, 6, 1, 1);
    CHECK_MSG(bounced.size() == 2 && bounced[1].outcome == ProjectileOutcome::Bounced, "a bounce off the floor: " + pointsOf(bounced));

    // Two walls that meet at an edge, the second coming back toward the shot's line, turned 45 and 30 degrees from the first and crossed well away from the edge.
    for (const float lean : {2.0f, 1.1547f}) {
        Soup wedge;
        addQuad(wedge, {2.0f, -1.0f, 0.0f}, {2.0f, -1.0f, 2.0f}, {2.0f, 1.0f, 2.0f}, {2.0f, 1.0f, 0.0f});
        addQuad(wedge, {2.0f, -1.0f, 2.0f}, {2.0f + lean, -1.0f, 0.0f}, {2.0f + lean, 1.0f, 0.0f}, {2.0f, 1.0f, 2.0f});
        // The second wall's front must be the shot's side.
        std::swap(wedge.indices[7], wedge.indices[8]);
        std::swap(wedge.indices[10], wedge.indices[11]);
        const std::vector<ProjectileHit> hits = shootAt(wedge, "wedge" + std::to_string(lean), {0.0f, 0.1f, 0.5f}, {600.0f, 0.0f, 0.0f}, 2, 5);
        CHECK_MSG(hits.size() == 2 && std::fabs(hits[1].point.x - (2.0f + lean * 0.75f)) < 0.1f, "both walls of the wedge: " + pointsOf(hits));
    }
}

// One wall is one hit, however finely it is cut and whether or not it curves; and the wall behind it in the same mesh is still there.
void testAPiercingShotMeetsOneWallOfSmallTrianglesOnce() {
    for (const bool curved : {false, true}) {
        Soup soup;
        const int across = 40;
        const int up = 40;
        const float step = 0.02f;
        const auto at = [&](int i, int j) {
            const float along = (static_cast<float>(i) - across / 2) * step;
            const float y = (static_cast<float>(j) - up / 2) * step;
            // Curved: an arc of radius 1 whose near point is at x = 2, its front toward the shot.
            return curved ? glm::vec3(3.0f - std::cos(along), y, std::sin(along)) : glm::vec3(2.0f, y, along);
        };
        for (int i = 0; i < across; ++i) {
            for (int j = 0; j < up; ++j) addQuad(soup, at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j + 1));
        }
        addQuad(soup, {3.5f, -1.0f, -1.0f}, {3.5f, -1.0f, 1.0f}, {3.5f, 1.0f, 1.0f}, {3.5f, 1.0f, -1.0f});
        const std::string name = curved ? "fine_curved" : "fine_flat";
        for (const glm::vec2& off : {glm::vec2(0.0f), glm::vec2(0.007f, 0.013f), glm::vec2(0.01f, 0.01f)}) {
            const std::vector<ProjectileHit> hits = shootAt(soup, name, {0.0f, off.x, off.y}, {600.0f, 0.0f, 0.0f}, 2, 100);
            CHECK_MSG(hits.size() == 2 && std::fabs(hits[0].point.x - 2.0f) < 0.05f && std::fabs(hits[1].point.x - 3.5f) < 0.01f, name + ": " + pointsOf(hits));
        }
        // Slower, so that ticks end inside the wall.
        const std::vector<ProjectileHit> slow = shootAt(soup, name + "_slow", {1.9f, 0.007f, 0.013f}, {1.2f, 0.0f, 0.0f}, 100, 100);
        CHECK_MSG(slow.size() == 2, name + " slowly: " + pointsOf(slow));
    }
}

// A wall that bends by 22.5 degrees is one wall at its seam.
void testAPiercingShotMeetsABentWallOnceAtItsSeam() {
    Soup soup;
    const float lean = std::tan(0.3926991f);
    addQuad(soup, {2.0f, -1.0f, -1.0f}, {2.0f, -1.0f, 0.0f}, {2.0f, 1.0f, 0.0f}, {2.0f, 1.0f, -1.0f});
    addQuad(soup, {2.0f, -1.0f, 0.0f}, {2.0f + lean, -1.0f, 1.0f}, {2.0f + lean, 1.0f, 1.0f}, {2.0f, 1.0f, 0.0f});
    for (const float z : {-0.02f, 0.0f, 0.02f}) {
        const std::vector<ProjectileHit> hits = shootAt(soup, "bent" + std::to_string(z), {0.0f, 0.1f, z}, {600.0f, 0.0f, 0.0f}, 2, 5);
        CHECK_MSG(hits.size() == 1, "z " + std::to_string(z) + ": " + pointsOf(hits));
    }
}

void testTheCountersCountWhatWasWalked() {
    Field field;
    const entt::entity floor = field.addMesh(grid(100, 0.5f), "counted");
    field.sphere({0.1f, 0.5f, 0.2f}, 0.5f);   // resting on it
    field.step(2);
    MeshColliderCache& cache = MeshColliderCache::For(field.registry);
    CHECK_MSG(cache.lastStep.trianglesGathered == 20000u, std::to_string(cache.lastStep.trianglesGathered));
    CHECK_MSG(cache.lastStep.trianglesTested > 0 && cache.lastStep.trianglesTested < 64, std::to_string(cache.lastStep.trianglesTested));
    CHECK_MSG(cache.lastStep.nodesVisited > 0 && cache.lastStep.nodesVisited < 300, std::to_string(cache.lastStep.nodesVisited));

    // The control: a ball as wide as the level walks all of it.
    Field all;
    all.addMesh(grid(100, 0.5f), "counted_all");
    all.sphere({0.0f, 30.0f, 0.0f}, 40.0f);
    all.step(1);
    CHECK_MSG(MeshColliderCache::For(all.registry).lastStep.trianglesTested == 20000u,
              std::to_string(MeshColliderCache::For(all.registry).lastStep.trianglesTested));

    // A query is not a step.
    const MeshColliderCache::Stats before = cache.lastStep;
    CHECK(PhysicsSystem::Raycast(field.registry, {0.0f, 1.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 5.0f).hit);
    CHECK(cache.lastStep.trianglesTested == before.trianglesTested && cache.lastStep.nodesVisited == before.nodesVisited);

    // The last step only: with the floor gone there is nothing to count.
    field.registry.destroy(floor);
    field.step(1);
    CHECK(cache.lastStep.trianglesGathered == 0u && cache.lastStep.trianglesTested == 0u && cache.lastStep.nodesVisited == 0u);
}

void testTheDebugViewDrawsTheMesh() {
    Field field;
    const entt::entity mesh = field.addMesh(grid(4, 1.0f), "drawn", {0.0f, 2.0f, 0.0f});
    TransformSystem::UpdateWorldTransforms(field.registry);
    DebugDrawSettings settings;
    WorldShapes shapes;
    // 20 edges along x, 20 along z and 16 diagonals, each once.
    uint32_t drawn = DebugDraw::EmitColliders(field.registry, shapes, settings);
    CHECK_MSG(drawn == 56u, std::to_string(drawn));
    CHECK(!shapes.OverlayVertices().empty() && std::fabs(shapes.OverlayVertices().front().position.y - 2.0f) < 1e-5f);
    const DebugDrawPalette palette;
    CHECK(shapes.OverlayVertices().front().color == palette.staticBody);

    // The tree's leaves, on request.
    const TriangleMesh* triangles = MeshColliderCache::For(field.registry).Get(field.registry, mesh, field.registry.get<MeshColliderComponent>(mesh));
    CHECK(triangles != nullptr);
    uint32_t leaves = 0;
    for (const TriangleMesh::Node& node : triangles->nodes()) leaves += node.count > 0 ? 1u : 0u;
    settings.meshBvh = true;
    shapes.Clear();
    drawn = DebugDraw::EmitColliders(field.registry, shapes, settings);
    CHECK_MSG(drawn == 56u + 12u * leaves, std::to_string(drawn) + " for " + std::to_string(leaves) + " leaves");

    // A trigger is the trigger colour.
    settings.meshBvh = false;
    field.registry.get<MeshColliderComponent>(mesh).isTrigger = true;
    shapes.Clear();
    CHECK(DebugDraw::EmitColliderOf(field.registry, shapes, mesh, settings) == 56u);
    CHECK(shapes.OverlayVertices().front().color == palette.trigger);

    // A large mesh is held to a budget, and still drawn all over it.
    Field large;
    large.addMesh(grid(80, 1.0f), "drawn_large");
    TransformSystem::UpdateWorldTransforms(large.registry);
    shapes.Clear();
    const uint32_t lines = DebugDraw::EmitColliders(large.registry, shapes, settings);
    CHECK_MSG(lines <= DebugDraw::kMeshLineBudget && lines > DebugDraw::kMeshLineBudget / 2, std::to_string(lines));
    float farthest = 0.0f;
    for (const WorldShapes::Vertex& vertex : shapes.OverlayVertices()) farthest = std::max(farthest, vertex.position.z);
    CHECK_MSG(farthest > 38.0f, std::to_string(farthest));
}

void testTheEditorKnowsAMeshCollider() {
    Field field;
    const entt::entity mesh = field.addMesh(grid(4, 1.0f), "edited");
    TransformSystem::UpdateWorldTransforms(field.registry);
    CHECK(ColliderEdit::Effective(field.registry, mesh) == ColliderEdit::Kind::Mesh);
    CHECK(!ColliderEdit::Editable(ColliderEdit::Kind::Mesh));
    std::vector<ColliderEdit::Segment> outline;
    CHECK(ColliderEdit::Outline(field.registry, mesh, ColliderEdit::Kind::Mesh, outline) && outline.size() == 56u);

    // A contact with it has a place: the middle of where the two bounds overlap.
    const entt::entity ball = field.sphere({1.0f, 0.45f, 1.0f}, 0.5f);
    TransformSystem::UpdateWorldTransforms(field.registry);
    glm::vec3 point(0.0f);
    CHECK(DebugDraw::ContactPoint(field.registry, {ball, mesh}, point) && std::fabs(point.y) < 0.1f && std::fabs(point.x - 1.0f) < 0.1f);

    // With a box beside it the box is what collides, and the mesh is shadowed.
    field.registry.emplace<BoxColliderComponent>(mesh);
    CHECK(ColliderEdit::Effective(field.registry, mesh) == ColliderEdit::Kind::Box);
    const std::vector<ColliderEdit::Kind> shadowed = ColliderEdit::Shadowed(field.registry, mesh);
    CHECK(shadowed.size() == 1u && shadowed[0] == ColliderEdit::Kind::Mesh);
}

// The smoke scene (tests/smoke/meshcollider.scene: a floor of squares, three steps and four walls, one mesh) does what its name says, and two runs of it are
// the same hash. Loaded from the repository root, as the file names its mesh there.
void testTheSmokeSceneRestsOnItsLevel() {
    const auto run = [](uint64_t& hash, bool check) {
        entt::registry registry;
        const SerializationResult loaded = SceneSerializer::Deserialize(registry, "tests/smoke/meshcollider.scene");
        CHECK_MSG(loaded.ok, loaded.message);
        if (!loaded.ok) return;
        const auto named = [&registry](const char* name) {
            for (auto [entity, tag] : registry.view<const TagComponent>().each()) {
                if (tag.tag == name) return entity;
            }
            return entt::entity{entt::null};
        };
        const entt::entity ball = named("Ball"), crate = named("Crate"), pill = named("Pill"), steps = named("OnTheSteps");
        CHECK(registry.valid(ball) && registry.valid(crate) && registry.valid(pill) && registry.valid(steps));
        if (!registry.valid(ball) || !registry.valid(crate) || !registry.valid(pill) || !registry.valid(steps)) return;
        float ballLowest = 10.0f;
        for (int tick = 0; tick < 300; ++tick) {
            PhysicsSystem::Update(registry, 1.0f / 60.0f);
            ballLowest = std::min(ballLowest, registry.get<TransformComponent>(ball).position.y);
        }
        hash = StateHash::Compute(registry);
        if (!check) return;
        const auto at = [&registry](entt::entity e) { return registry.get<TransformComponent>(e).position; };
        // The ball went off the ledge, down the steps and along the floor, and never into it.
        CHECK_MSG(at(ball).x > 0.0f, "ball x " + std::to_string(at(ball).x));
        CHECK_MSG(ballLowest > 0.45f, "ball lowest " + std::to_string(ballLowest));
        // The crate and the pill came to rest on the floor, the other crate on the steps or below them.
        CHECK_MSG(std::fabs(at(crate).y - 0.5f) < 0.02f, "crate " + std::to_string(at(crate).y));
        CHECK_MSG(std::fabs(at(pill).y - 1.0f) < 0.02f, "pill " + std::to_string(at(pill).y));
        CHECK_MSG(at(steps).y > 0.45f && at(steps).y < 1.7f && std::fabs(at(steps).x) < 4.0f, "crate on the steps " + std::to_string(at(steps).x) + " " + std::to_string(at(steps).y));
        for (const entt::entity e : {ball, crate, pill, steps}) CHECK(std::fabs(at(e).z) < 2.0f && at(e).y > 0.3f);
    };
    uint64_t first = 0;
    uint64_t second = 1;
    run(first, true);
    run(second, false);
    CHECK(first == second);
}

void runTests() {
    const ::test::OwnTempFolder ownTemp("meshcollider");
    testBuildWeldsAndRefuses();
    testEdgesKnowRidgesFromSeams();
    testTheVertexLists();
    testTheTreeAgreesWithBruteForce();
    testABrokenTreeIsCaught();
    testASecondBuildIsTheSameBytes();
    testClosestPointsAgreeWithSampling();
    testASliverHasNoFaceBeyondItsTip();
    testRoundContactsAgreeWithSampling();
    testACapsuleTouchesInTheMiddle();
    testACapsuleLyingOnAFloorRestsOnBothEnds();
    testSeamsAreInvisibleToASphere();
    testARidgeKeepsItsEdgeAndAValleyDoesNot();
    testOneSidedAndMirrored();
    testAGapIsKeptForTheNearestSurfaceOnly();
    testBoxContactsAgreeWithIntersection();
    testHullContactsAgreeWithClipping();
    testAGrazeOfARiserIsNotAsDeepAsTheHullReachesBehindIt();
    testABoxOnAFloorRestsOnItsCorners();
    testABoxInACornerAndOverARidge();
    testTheCacheBuildsOnceAndRemembersFailure();
    testAMirroredGltfNodeKeepsItsFront();
    testTheCacheKeepsWhatTheLastStepUsed();
    testAnEmptySourceIsTheMeshYouSee();
    testTheSceneFileCarriesTheCollider();
    testARuntimeSaveTakesIt();
    testTheHashFollowsTheFileItCollides();
    testBodiesRestOnAMeshFloor();
    testSlidingAndRollingAcrossSeamsIsSmooth();
    testStairs();
    testAGapIsAGapWhateverElseTouches();
    testAFastSphereDoesNotPassThrough();
    testOneSidedMeshInTheSolver();
    testSpheresDroppedOnBumpyGroundRestOnIt();
    testAMeshThatTouchesNothingChangesNothing();
    testATriggerMeshReportsAndLetsThrough();
    testAHullOnAMeshFloor();
    testASecondRunIsTheSameBytes();
    testRaysAgreeWithEveryTriangle();
    testRaysDoNotSlipBetweenTriangles();
    testTheApproximateQueriesSeeTheTriangles();
    testOverlapsAgreeWithEveryTriangle();
    testNoPointIsInsideAMesh();
    testQueriesRespectTheFilterAndTheSide();
    testCastsAgreeWithSteppedSweeps();
    testCastsSlideOverSeamsAndStopAtSteps();
    testACharacterWalksOnAMesh();
    testAPiercingShotMeetsEachWallOfAMeshOnce();
    testAPiercingShotMeetsASurfaceThatSharesACorner();
    testAPiercingShotMeetsOneWallOfSmallTrianglesOnce();
    testAPiercingShotMeetsABentWallOnceAtItsSeam();
    testTheCountersCountWhatWasWalked();
    testTheDebugViewDrawsTheMesh();
    testTheEditorKnowsAMeshCollider();
    testTheSmokeSceneRestsOnItsLevel();
}

} // namespace

TEST_MAIN("test_meshcollider", 100)

// The triangle-mesh static collider (HP11): the welded mesh and its tree, the narrowphase against triangles, the component, the solver and the
// queries. Most of it against brute-force oracles over random triangle soups, every one with a control that must disagree.

#include <algorithm>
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
#include "core/Components.hpp"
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
    glm::vec3 point(float half) { return glm::vec3(range(-half, half), range(-half, half), range(-half, half)); }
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
        const CollisionSAT::Obb box = obbAt(rng.point(1.0f), glm::abs(rng.point(0.6f)) + 0.1f, randomRotation(rng));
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

void runTests() {
    testBuildWeldsAndRefuses();
    testEdgesKnowRidgesFromSeams();
    testTheVertexLists();
    testTheTreeAgreesWithBruteForce();
    testABrokenTreeIsCaught();
    testASecondBuildIsTheSameBytes();
    testClosestPointsAgreeWithSampling();
    testRoundContactsAgreeWithSampling();
    testACapsuleTouchesInTheMiddle();
    testACapsuleLyingOnAFloorRestsOnBothEnds();
    testSeamsAreInvisibleToASphere();
    testARidgeKeepsItsEdgeAndAValleyDoesNot();
    testOneSidedAndMirrored();
    testAGapIsKeptForTheNearestSurfaceOnly();
    testBoxContactsAgreeWithIntersection();
    testABoxOnAFloorRestsOnItsCorners();
    testABoxInACornerAndOverARidge();
    testTheCacheBuildsOnceAndRemembersFailure();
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
}

} // namespace

TEST_MAIN("test_meshcollider", 100)

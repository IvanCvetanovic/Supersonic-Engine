// The triangle-mesh static collider (HP11): the welded mesh and its tree, the narrowphase against triangles, the component, the solver and the
// queries. Most of it against brute-force oracles over random triangle soups, every one with a control that must disagree.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "TestHarness.hpp"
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

void runTests() {
    testBuildWeldsAndRefuses();
    testEdgesKnowRidgesFromSeams();
    testTheVertexLists();
    testTheTreeAgreesWithBruteForce();
    testABrokenTreeIsCaught();
    testASecondBuildIsTheSameBytes();
}

} // namespace

TEST_MAIN("test_meshcollider", 100)

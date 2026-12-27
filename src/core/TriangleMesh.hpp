#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace Supersonic {

// A CONCAVE level surface as something a shape can touch: welded vertices, triangles with their neighbours and edge kinds, and a bounding
// volume tree over them (HP11).
//
// Pure geometry in the mesh's own space, no registry and no Vulkan, like Heightfield and ConvexHull beside it. Placement in the world is the
// caller's (PhysicsSystem and the queries transform each candidate triangle, so a non-uniform and a mirrored scale are exact).
//
// DETERMINISM. Everything is + - * / sqrt and comparisons. Every sort is over a strict total order, so a second build of the same input is the
// same bytes on every standard library, and a query returns triangle indices in ascending order, so no answer depends on the tree's shape.
class TriangleMesh {
public:
    // Past this a mesh is refused (a budget, not a limit of the arithmetic).
    static constexpr uint32_t kMaxTriangles = 262144;
    static constexpr uint32_t kNoTriangle = 0xFFFFFFFFu;
    // Two vertices closer than this on every axis (in the mesh's own units) are one.
    static constexpr float kWeldTolerance = 1e-5f;
    static constexpr uint32_t kLeafSize = 4;
    // A dihedral whose sine is at most this is flat: a seam, not a ridge.
    static constexpr float kFlatSine = 1e-4f;
    // Two triangles of one flat stretch face the same way at least this closely.
    static constexpr float kFlatCosine = 0.999999f;

    // What lies across one edge. Boundary: nothing (or more than one neighbour, or a neighbour wound the other way). Convex: the surface bends
    // away behind this triangle's front, a ridge. Concave: it bends up into the front, a valley. Flat: a seam in a plane.
    enum class EdgeKind : uint8_t { Boundary, Convex, Concave, Flat };

    struct Triangle {
        // Welded vertex indices, counter-clockwise seen from the front.
        std::array<uint32_t, 3> v{};
        // Across the edge v[k] -> v[(k + 1) % 3]; kNoTriangle for a Boundary.
        std::array<uint32_t, 3> neighbour{kNoTriangle, kNoTriangle, kNoTriangle};
        std::array<EdgeKind, 3> edge{EdgeKind::Boundary, EdgeKind::Boundary, EdgeKind::Boundary};
        // Unit, the front.
        glm::vec3 normal{0.0f, 1.0f, 0.0f};
        glm::vec3 boundsMin{0.0f};
        glm::vec3 boundsMax{0.0f};
        // The flat stretch this triangle is part of: the lowest index of the triangles it reaches across Flat edges that face its way. Derived from
        // what contentHash already covers.
        uint32_t patch{0};
        // Which triangle of the input this one is: degenerate ones are dropped, so the two counts may differ.
        uint32_t source{0};
    };

    // A leaf when count > 0: the triangles are order()[first .. first + count). Otherwise its children are the next node and node `first`.
    struct Node {
        glm::vec3 min{0.0f};
        uint32_t first{0};
        glm::vec3 max{0.0f};
        uint32_t count{0};
    };

    // Welds, drops degenerate triangles, records the edges and builds the tree. Returns an empty string on success and otherwise why not (a
    // number that is not finite, an index out of range, not a multiple of three, too many triangles, nothing left after welding).
    std::string Build(const std::vector<glm::vec3>& positions, const std::vector<uint32_t>& indices);

    // The asset's material of each triangle, by name (HP14): `names`, and for every triangle of the INPUT an index into it. No names: none has one. Not part of contentHash, since what
    // a surface is changes no step.
    void SetMaterials(std::vector<std::string> names, std::vector<uint32_t> perInputTriangle);
    const std::vector<std::string>& materials() const { return m_materials; }
    // The material of a triangle of this mesh, "" when the asset names none.
    const std::string& material(uint32_t triangle) const;

    bool valid() const { return !m_triangles.empty(); }
    const std::vector<glm::vec3>& vertices() const { return m_vertices; }
    const std::vector<Triangle>& triangles() const { return m_triangles; }
    const std::vector<Node>& nodes() const { return m_nodes; }
    const std::vector<uint32_t>& order() const { return m_order; }
    glm::vec3 boundsMin() const { return m_nodes.empty() ? glm::vec3(0.0f) : m_nodes.front().min; }
    glm::vec3 boundsMax() const { return m_nodes.empty() ? glm::vec3(0.0f) : m_nodes.front().max; }

    // FNV-1a over the welded vertices and the triangles: what the state hash folds, so that a changed file is a different world.
    uint64_t contentHash() const { return m_contentHash; }

    // The triangles that use a welded vertex, ascending.
    const uint32_t* trianglesAtBegin(uint32_t vertex) const { return m_vertexTriangles.data() + m_vertexStart[vertex]; }
    const uint32_t* trianglesAtEnd(uint32_t vertex) const { return m_vertexTriangles.data() + m_vertexStart[vertex + 1]; }

    // `out` is cleared and filled with the triangles whose own box overlaps [low, high], touching included, ascending. `visits` counts the
    // nodes looked at when it is given.
    void Overlapping(const glm::vec3& low, const glm::vec3& high, std::vector<uint32_t>& out, uint64_t* visits = nullptr) const;

    // Walks the tree along origin + t * direction for t in [0, maxT] and calls `visit(triangle)` for every triangle of every leaf whose box
    // the ray reaches no later than maxT. `visit` may lower maxT, which prunes the rest; a node entered exactly at maxT is still walked, so
    // that of two triangles hit at one t the caller can choose by index. `direction` need not be unit: t is preserved by an affine placement.
    template <typename Visit>
    void AlongRay(const glm::vec3& origin, const glm::vec3& direction, float& maxT, Visit&& visit, uint64_t* visits = nullptr) const {
        if (m_nodes.empty()) return;
        uint32_t stack[kMaxDepth];
        int top = 0;
        stack[top++] = 0;
        while (top > 0) {
            const uint32_t index = stack[--top];
            const Node& node = m_nodes[index];
            if (visits) ++*visits;
            if (!rayReachesBox(origin, direction, maxT, node.min, node.max)) continue;
            if (node.count > 0) {
                for (uint32_t i = 0; i < node.count; ++i) visit(m_order[node.first + i]);
            } else {
                stack[top++] = node.first;
                stack[top++] = index + 1;
            }
        }
    }

private:
    // A median split halves the count, so the depth is under 32 for any count the budget admits.
    static constexpr int kMaxDepth = 64;

    static bool rayReachesBox(const glm::vec3& origin, const glm::vec3& direction, float maxT, const glm::vec3& low, const glm::vec3& high) {
        float enter = 0.0f;
        float leave = maxT;
        for (int axis = 0; axis < 3; ++axis) {
            if (direction[axis] == 0.0f) {
                if (origin[axis] < low[axis] || origin[axis] > high[axis]) return false;
                continue;
            }
            float t0 = (low[axis] - origin[axis]) / direction[axis];
            float t1 = (high[axis] - origin[axis]) / direction[axis];
            if (t0 > t1) {
                const float swap = t0;
                t0 = t1;
                t1 = swap;
            }
            if (t0 > enter) enter = t0;
            if (t1 < leave) leave = t1;
            // A hair of slack, so that rounding cannot turn away a ray that runs along a face of a box (Ize, Robust BVH Ray Traversal).
            if (enter > leave * 1.0000004f + 1e-6f) return false;
        }
        return true;
    }

    void buildNode(uint32_t first, uint32_t count);

    std::vector<glm::vec3> m_vertices;
    std::vector<Triangle> m_triangles;
    std::vector<Node> m_nodes;
    std::vector<uint32_t> m_order;
    std::vector<uint32_t> m_vertexStart;
    std::vector<uint32_t> m_vertexTriangles;
    std::vector<std::string> m_materials;
    std::vector<uint32_t> m_inputMaterial;
    uint64_t m_contentHash{0};
};

} // namespace Supersonic

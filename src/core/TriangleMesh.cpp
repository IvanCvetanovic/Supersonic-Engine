#include "core/TriangleMesh.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace Supersonic {

namespace {

// How far a triangle's box is grown in the tree, so that a ray grazing a flat face is not lost to the rounding of the slab test.
constexpr float kNodePad = 1e-4f;

uint64_t fnv1a(uint64_t hash, const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 0x100000001b3ull;
    }
    return hash;
}

bool finite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// Vertices within kWeldTolerance on every axis become one. `ids` gets one id per input vertex and `welded` the surviving positions, numbered in
// the order their first use appears in the input. A sweep over the vertices sorted by (x, y, z, index): each either joins an earlier
// representative within reach or becomes one. The sort is a total order, so the answer is one answer.
void weld(const std::vector<glm::vec3>& positions, std::vector<uint32_t>& ids, std::vector<glm::vec3>& welded) {
    const uint32_t count = static_cast<uint32_t>(positions.size());
    std::vector<uint32_t> sorted(count);
    for (uint32_t i = 0; i < count; ++i) sorted[i] = i;
    std::sort(sorted.begin(), sorted.end(), [&positions](uint32_t a, uint32_t b) {
        const glm::vec3& p = positions[a];
        const glm::vec3& q = positions[b];
        if (p.x != q.x) return p.x < q.x;
        if (p.y != q.y) return p.y < q.y;
        if (p.z != q.z) return p.z < q.z;
        return a < b;
    });

    constexpr float kEps = TriangleMesh::kWeldTolerance;
    std::vector<uint32_t> representative(count);
    std::vector<uint32_t> reps;   // in x order, because they are appended in sweep order
    for (const uint32_t index : sorted) {
        const glm::vec3& p = positions[index];
        uint32_t found = TriangleMesh::kNoTriangle;
        for (size_t back = reps.size(); back > 0; --back) {
            const glm::vec3& q = positions[reps[back - 1]];
            if (p.x - q.x > kEps) break;
            if (std::fabs(p.y - q.y) <= kEps && std::fabs(p.z - q.z) <= kEps) {
                found = reps[back - 1];
                break;
            }
        }
        if (found == TriangleMesh::kNoTriangle) {
            representative[index] = index;
            reps.push_back(index);
        } else {
            representative[index] = found;
        }
    }

    // Numbered by first appearance in the input, so the ids do not come out in spatial order.
    std::vector<uint32_t> number(count, TriangleMesh::kNoTriangle);
    ids.resize(count);
    welded.clear();
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t rep = representative[i];
        if (number[rep] == TriangleMesh::kNoTriangle) {
            number[rep] = static_cast<uint32_t>(welded.size());
            welded.push_back(positions[rep]);
        }
        ids[i] = number[rep];
    }
}

struct EdgeUse {
    uint32_t low;
    uint32_t high;
    uint32_t triangle;
    uint32_t side;   // which of the three edges
    bool forward;    // low -> high in the triangle's winding
};

} // namespace

std::string TriangleMesh::Build(const std::vector<glm::vec3>& positions, const std::vector<uint32_t>& indices) {
    m_vertices.clear();
    m_triangles.clear();
    m_nodes.clear();
    m_order.clear();
    m_vertexStart.clear();
    m_vertexTriangles.clear();
    m_materials.clear();
    m_inputMaterial.clear();
    m_contentHash = 0;

    if (indices.empty() || positions.empty()) return "no triangles";
    if (indices.size() % 3 != 0) return "the index count is not a multiple of three";
    if (indices.size() / 3 > kMaxTriangles) {
        return std::to_string(indices.size() / 3) + " triangles, over the budget of " + std::to_string(kMaxTriangles);
    }
    for (const uint32_t index : indices) {
        if (index >= positions.size()) return "an index is out of range";
    }
    for (const glm::vec3& p : positions) {
        if (!finite3(p)) return "a vertex is not a finite number";
    }

    std::vector<uint32_t> ids;
    std::vector<glm::vec3> welded;
    weld(positions, ids, welded);

    // The triangles that have an area, and then only the vertices they use.
    std::vector<uint32_t> used(welded.size(), kNoTriangle);
    for (size_t i = 0; i < indices.size(); i += 3) {
        const uint32_t a = ids[indices[i]];
        const uint32_t b = ids[indices[i + 1]];
        const uint32_t c = ids[indices[i + 2]];
        if (a == b || b == c || c == a) continue;
        const glm::vec3 e1 = welded[b] - welded[a];
        const glm::vec3 e2 = welded[c] - welded[a];
        const glm::vec3 e3 = welded[c] - welded[b];
        const glm::vec3 cross = glm::cross(e1, e2);
        const float longest = std::max(glm::dot(e1, e1), std::max(glm::dot(e2, e2), glm::dot(e3, e3)));
        const float area2 = glm::dot(cross, cross);
        // Twice the area against the longest edge squared: a triangle whose height is nothing next to its length has no normal worth the name.
        if (!(area2 > 1e-16f * longest * longest)) continue;
        Triangle triangle;
        triangle.source = static_cast<uint32_t>(i / 3);
        triangle.normal = cross / std::sqrt(area2);
        const uint32_t corners[3] = {a, b, c};
        for (int k = 0; k < 3; ++k) {
            if (used[corners[k]] == kNoTriangle) {
                used[corners[k]] = static_cast<uint32_t>(m_vertices.size());
                m_vertices.push_back(welded[corners[k]]);
            }
            triangle.v[static_cast<size_t>(k)] = used[corners[k]];
        }
        triangle.boundsMin = glm::min(welded[a], glm::min(welded[b], welded[c]));
        triangle.boundsMax = glm::max(welded[a], glm::max(welded[b], welded[c]));
        m_triangles.push_back(triangle);
    }
    if (m_triangles.empty()) {
        m_vertices.clear();
        return "no triangle with an area";
    }

    // Edges, sorted, so that the triangles sharing one are side by side.
    std::vector<EdgeUse> uses;
    uses.reserve(m_triangles.size() * 3);
    for (uint32_t t = 0; t < m_triangles.size(); ++t) {
        for (uint32_t k = 0; k < 3; ++k) {
            const uint32_t a = m_triangles[t].v[k];
            const uint32_t b = m_triangles[t].v[(k + 1) % 3];
            uses.push_back(EdgeUse{std::min(a, b), std::max(a, b), t, k, a < b});
        }
    }
    std::sort(uses.begin(), uses.end(), [](const EdgeUse& x, const EdgeUse& y) {
        if (x.low != y.low) return x.low < y.low;
        if (x.high != y.high) return x.high < y.high;
        if (x.triangle != y.triangle) return x.triangle < y.triangle;
        return x.side < y.side;
    });

    for (size_t first = 0; first < uses.size();) {
        size_t last = first + 1;
        while (last < uses.size() && uses[last].low == uses[first].low && uses[last].high == uses[first].high) ++last;
        // Exactly two triangles, winding the edge opposite ways, or it cannot be judged.
        if (last - first == 2 && uses[first].forward != uses[first + 1].forward) {
            for (size_t side = 0; side < 2; ++side) {
                const EdgeUse& mine = uses[first + side];
                const EdgeUse& theirs = uses[first + 1 - side];
                Triangle& triangle = m_triangles[mine.triangle];
                const Triangle& other = m_triangles[theirs.triangle];
                triangle.neighbour[mine.side] = theirs.triangle;
                const glm::vec3& a = m_vertices[triangle.v[mine.side]];
                const glm::vec3& b = m_vertices[triangle.v[(mine.side + 1) % 3]];
                const glm::vec3& opposite = m_vertices[other.v[(theirs.side + 2) % 3]];
                const glm::vec3 edge = b - a;
                const glm::vec3 across = glm::cross(opposite - a, edge);
                // The other triangle's height over the shared edge, and how far that is above this triangle's plane.
                const float height = std::sqrt(glm::dot(across, across) / glm::dot(edge, edge));
                const float over = glm::dot(triangle.normal, opposite - a);
                EdgeKind kind = EdgeKind::Flat;
                if (over > kFlatSine * height) {
                    kind = EdgeKind::Concave;
                } else if (over < -kFlatSine * height) {
                    kind = EdgeKind::Convex;
                } else if (glm::dot(triangle.normal, other.normal) < 0.0f) {
                    kind = EdgeKind::Convex;   // folded flat onto itself: a knife edge
                }
                triangle.edge[mine.side] = kind;
            }
        }
        first = last;
    }

    // The flat stretches. Each grows from its lowest triangle and takes only what faces as that one does, so that a long chain of nearly-flat seams
    // cannot carry it round a bend.
    for (Triangle& triangle : m_triangles) triangle.patch = kNoTriangle;
    std::vector<uint32_t> frontier;
    for (uint32_t seed = 0; seed < m_triangles.size(); ++seed) {
        if (m_triangles[seed].patch != kNoTriangle) continue;
        m_triangles[seed].patch = seed;
        frontier.assign(1, seed);
        while (!frontier.empty()) {
            const uint32_t at = frontier.back();
            frontier.pop_back();
            for (size_t side = 0; side < 3; ++side) {
                const uint32_t next = m_triangles[at].neighbour[side];
                if (m_triangles[at].edge[side] != EdgeKind::Flat || next == kNoTriangle || m_triangles[next].patch != kNoTriangle) continue;
                if (glm::dot(m_triangles[next].normal, m_triangles[seed].normal) < kFlatCosine) continue;
                m_triangles[next].patch = seed;
                frontier.push_back(next);
            }
        }
    }

    // The triangles at each vertex.
    m_vertexStart.assign(m_vertices.size() + 1, 0);
    for (const Triangle& triangle : m_triangles) {
        for (const uint32_t v : triangle.v) ++m_vertexStart[v + 1];
    }
    for (size_t i = 1; i < m_vertexStart.size(); ++i) m_vertexStart[i] += m_vertexStart[i - 1];
    m_vertexTriangles.resize(m_triangles.size() * 3);
    std::vector<uint32_t> cursor(m_vertexStart.begin(), m_vertexStart.end() - 1);
    for (uint32_t t = 0; t < m_triangles.size(); ++t) {
        for (const uint32_t v : m_triangles[t].v) m_vertexTriangles[cursor[v]++] = t;
    }

    m_order.resize(m_triangles.size());
    for (uint32_t i = 0; i < m_order.size(); ++i) m_order[i] = i;
    m_nodes.reserve(2 * m_triangles.size());
    buildNode(0, static_cast<uint32_t>(m_triangles.size()));

    uint64_t hash = 0xcbf29ce484222325ull;
    const uint32_t counts[2] = {static_cast<uint32_t>(m_vertices.size()), static_cast<uint32_t>(m_triangles.size())};
    hash = fnv1a(hash, counts, sizeof(counts));
    for (const glm::vec3& v : m_vertices) hash = fnv1a(hash, &v, sizeof(v));
    for (const Triangle& t : m_triangles) hash = fnv1a(hash, t.v.data(), sizeof(uint32_t) * 3);
    m_contentHash = hash;
    return {};
}

void TriangleMesh::SetMaterials(std::vector<std::string> names, std::vector<uint32_t> perInputTriangle) {
    m_materials = std::move(names);
    m_inputMaterial = std::move(perInputTriangle);
}

const std::string& TriangleMesh::material(uint32_t triangle) const {
    static const std::string none;
    if (triangle >= m_triangles.size()) return none;
    const uint32_t source = m_triangles[triangle].source;
    if (source >= m_inputMaterial.size() || m_inputMaterial[source] >= m_materials.size()) return none;
    return m_materials[m_inputMaterial[source]];
}

void TriangleMesh::buildNode(uint32_t first, uint32_t count) {
    Node node;
    node.min = m_triangles[m_order[first]].boundsMin;
    node.max = m_triangles[m_order[first]].boundsMax;
    glm::vec3 centreMin = node.min + node.max;
    glm::vec3 centreMax = centreMin;
    for (uint32_t i = first; i < first + count; ++i) {
        const Triangle& t = m_triangles[m_order[i]];
        node.min = glm::min(node.min, t.boundsMin);
        node.max = glm::max(node.max, t.boundsMax);
        // Twice the box centre: only its order is used.
        const glm::vec3 centre = t.boundsMin + t.boundsMax;
        centreMin = glm::min(centreMin, centre);
        centreMax = glm::max(centreMax, centre);
    }
    node.min -= glm::vec3(kNodePad);
    node.max += glm::vec3(kNodePad);

    if (count <= kLeafSize) {
        std::sort(m_order.begin() + first, m_order.begin() + first + count);
        node.first = first;
        node.count = count;
        m_nodes.push_back(node);
        return;
    }

    const glm::vec3 spread = centreMax - centreMin;
    int axis = 0;
    if (spread.y > spread[axis]) axis = 1;
    if (spread.z > spread[axis]) axis = 2;
    const uint32_t half = count / 2;
    // A strict total order, so the set on each side of the median is one set whatever the library does inside.
    std::nth_element(m_order.begin() + first, m_order.begin() + first + half, m_order.begin() + first + count,
                     [this, axis](uint32_t a, uint32_t b) {
                         const float x = m_triangles[a].boundsMin[axis] + m_triangles[a].boundsMax[axis];
                         const float y = m_triangles[b].boundsMin[axis] + m_triangles[b].boundsMax[axis];
                         if (x != y) return x < y;
                         return a < b;
                     });

    const size_t self = m_nodes.size();
    node.count = 0;
    m_nodes.push_back(node);
    buildNode(first, half);
    m_nodes[self].first = static_cast<uint32_t>(m_nodes.size());
    buildNode(first + half, count - half);
}

void TriangleMesh::Overlapping(const glm::vec3& low, const glm::vec3& high, std::vector<uint32_t>& out, uint64_t* visits) const {
    out.clear();
    if (m_nodes.empty()) return;
    const auto overlaps = [&low, &high](const glm::vec3& min, const glm::vec3& max) {
        return min.x <= high.x && max.x >= low.x && min.y <= high.y && max.y >= low.y && min.z <= high.z && max.z >= low.z;
    };
    uint32_t stack[kMaxDepth];
    int top = 0;
    stack[top++] = 0;
    while (top > 0) {
        const uint32_t index = stack[--top];
        const Node& node = m_nodes[index];
        if (visits) ++*visits;
        if (!overlaps(node.min, node.max)) continue;
        if (node.count > 0) {
            for (uint32_t i = 0; i < node.count; ++i) {
                const uint32_t triangle = m_order[node.first + i];
                if (overlaps(m_triangles[triangle].boundsMin, m_triangles[triangle].boundsMax)) out.push_back(triangle);
            }
        } else {
            stack[top++] = node.first;
            stack[top++] = index + 1;
        }
    }
    std::sort(out.begin(), out.end());
}

} // namespace Supersonic

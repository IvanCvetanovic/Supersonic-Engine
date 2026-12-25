#include "core/MeshContacts.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace Supersonic::MeshCollision {

namespace {

// How far from the triangle's outline, outside it, a point's projection may lie and still count as over the face, in world units. It closes the
// hairline that two triangles' rounding would leave between them. A distance, and not a slack on each edge's half-plane: on a thin triangle the
// half-planes of the two long edges meet far beyond the tip.
constexpr float kFaceSlack = 1e-4f;
// Two contact normals closer than this are one surface.
constexpr float kSameSurface = 0.99f;

float dot2(const glm::vec3& v) { return glm::dot(v, v); }

bool finite3(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

} // namespace

bool Place(const TriangleMesh& mesh, const glm::mat4& world, bool doubleSided, Placed& out) {
    if (!mesh.valid()) return false;
    const float det = glm::determinant(glm::mat3(world));
    // Written so that a NaN is refused.
    if (!(std::fabs(det) > 1e-12f) || !std::isfinite(det) || !finite3(glm::vec3(world[3]))) return false;
    out.mesh = &mesh;
    out.world = world;
    out.inverse = glm::inverse(world);
    out.mirrored = det < 0.0f;
    out.doubleSided = doubleSided;
    out.filterSeams = true;
    return true;
}

bool Triangle(const Placed& placed, uint32_t index, WorldTriangle& out) {
    const TriangleMesh::Triangle& source = placed.mesh->triangles()[index];
    // A mirrored placement swaps the last two corners, so the edges are read the other way round.
    const int order[3] = {0, placed.mirrored ? 2 : 1, placed.mirrored ? 1 : 2};
    const int edges[3] = {placed.mirrored ? 2 : 0, 1, placed.mirrored ? 0 : 2};
    for (int k = 0; k < 3; ++k) {
        const uint32_t v = source.v[static_cast<size_t>(order[k])];
        out.vertex[static_cast<size_t>(k)] = v;
        out.p[static_cast<size_t>(k)] = glm::vec3(placed.world * glm::vec4(placed.mesh->vertices()[v], 1.0f));
        out.edge[static_cast<size_t>(k)] = source.edge[static_cast<size_t>(edges[k])];
        out.neighbour[static_cast<size_t>(k)] = source.neighbour[static_cast<size_t>(edges[k])];
    }
    out.index = index;
    const glm::vec3 e1 = out.p[1] - out.p[0];
    const glm::vec3 e2 = out.p[2] - out.p[0];
    const glm::vec3 cross = glm::cross(e1, e2);
    const float longest = std::max(dot2(e1), std::max(dot2(e2), dot2(out.p[2] - out.p[1])));
    const float area2 = dot2(cross);
    if (!(area2 > 1e-16f * longest * longest)) return false;
    out.normal = cross / std::sqrt(area2);
    return true;
}

void Candidates(const Placed& placed, const glm::vec3& worldLow, const glm::vec3& worldHigh, std::vector<uint32_t>& out, uint64_t* visits) {
    const glm::vec3 centre = (worldLow + worldHigh) * 0.5f;
    const glm::vec3 half = (worldHigh - worldLow) * 0.5f;
    const glm::vec3 local = glm::vec3(placed.inverse * glm::vec4(centre, 1.0f));
    // The local box round the world box's image: the absolute values of the inverse's linear part times the half extents.
    glm::vec3 reach(0.0f);
    for (int column = 0; column < 3; ++column) reach += glm::abs(glm::vec3(placed.inverse[column])) * half[column];
    // A hair more than that, against the rounding of the two transforms.
    reach += glm::vec3(1e-4f);
    placed.mesh->Overlapping(local - reach, local + reach, out, visits);
}

Closest ClosestOnTriangle(const WorldTriangle& triangle, const glm::vec3& point) {
    const glm::vec3& n = triangle.normal;
    const glm::vec3 projected = point - n * glm::dot(point - triangle.p[0], n);
    bool inside = true;
    for (int k = 0; k < 3 && inside; ++k) {
        const glm::vec3& a = triangle.p[static_cast<size_t>(k)];
        const glm::vec3& b = triangle.p[static_cast<size_t>((k + 1) % 3)];
        inside = glm::dot(glm::cross(b - a, projected - a), n) >= 0.0f;
    }
    if (inside) return Closest{projected, 0};

    Closest best;
    float bestDistance = 0.0f;
    for (int k = 0; k < 3; ++k) {
        const glm::vec3& a = triangle.p[static_cast<size_t>(k)];
        const glm::vec3& b = triangle.p[static_cast<size_t>((k + 1) % 3)];
        const glm::vec3 edge = b - a;
        const float t = glm::dot(point - a, edge) / dot2(edge);
        Closest candidate;
        if (t <= 0.0f) {
            candidate = Closest{a, 4 + k};
        } else if (t >= 1.0f) {
            candidate = Closest{b, 4 + (k + 1) % 3};
        } else {
            candidate = Closest{a + edge * t, 1 + k};
        }
        const float distance = dot2(point - candidate.point);
        if (k == 0 || distance < bestDistance) {
            best = candidate;
            bestDistance = distance;
        }
    }
    if (dot2(projected - best.point) <= kFaceSlack * kFaceSlack) return Closest{projected, 0};
    return best;
}

bool ActiveFeature(const WorldTriangle& triangle, int feature, bool front) {
    if (feature == 0) return true;
    const auto activeEdge = [&triangle, front](int k) {
        const TriangleMesh::EdgeKind kind = triangle.edge[static_cast<size_t>(k)];
        return kind == TriangleMesh::EdgeKind::Boundary ||
               kind == (front ? TriangleMesh::EdgeKind::Convex : TriangleMesh::EdgeKind::Concave);
    };
    if (feature <= 3) return activeEdge(feature - 1);
    const int corner = feature - 4;
    return activeEdge(corner) || activeEdge((corner + 2) % 3);
}

void Collector::sphereOn(const Placed& placed, const WorldTriangle& triangle, const glm::vec3& centre, float radius, float margin) {
    const float height = glm::dot(centre - triangle.p[0], triangle.normal);
    if (!placed.doubleSided && height < 0.0f) return;
    const bool front = height >= 0.0f;
    const glm::vec3 normal = front ? triangle.normal : -triangle.normal;

    const Closest closest = ClosestOnTriangle(triangle, centre);
    const glm::vec3 delta = centre - closest.point;
    const float distance = std::sqrt(dot2(delta));
    if (!(distance <= radius + margin)) return;

    Candidate candidate;
    candidate.contact.triangle = triangle.index;
    candidate.contact.point = closest.point;
    candidate.neighbour = triangle.neighbour;
    candidate.vertex = triangle.vertex;
    candidate.feature = closest.feature;
    if (closest.feature == 0) {
        candidate.contact.normal = normal;
        candidate.contact.penetration = radius - std::fabs(height);
    } else if (placed.filterSeams && !ActiveFeature(triangle, closest.feature, front)) {
        candidate.welded = true;
        candidate.contact.normal = normal;
        candidate.contact.penetration = radius - distance;
    } else {
        candidate.contact.normal = distance > 1e-6f ? delta / distance : normal;
        candidate.contact.penetration = radius - distance;
    }
    m_candidates.push_back(candidate);
}

bool Collector::skipped(uint32_t triangle) const {
    for (int i = 0; i < m_skipCount; ++i) {
        if (m_skip[i] == triangle) return true;
    }
    return false;
}

void Collector::Sphere(const Placed& placed, const glm::vec3& centre, float radius, float margin, uint64_t* visits, uint64_t* tests) {
    const glm::vec3 reach(radius + margin);
    Candidates(placed, centre - reach, centre + reach, m_triangles, visits);
    WorldTriangle triangle;
    for (const uint32_t index : m_triangles) {
        if (tests) ++*tests;
        if (!skipped(index) && Triangle(placed, index, triangle)) sphereOn(placed, triangle, centre, radius, margin);
    }
}

void Collector::Capsule(const Placed& placed, const glm::vec3& a, const glm::vec3& b, float radius, float margin, uint64_t* visits,
                        uint64_t* tests) {
    const glm::vec3 reach(radius + margin);
    Candidates(placed, glm::min(a, b) - reach, glm::max(a, b) + reach, m_triangles, visits);
    const glm::vec3 axis = b - a;
    const float length2 = dot2(axis);
    WorldTriangle triangle;
    for (const uint32_t index : m_triangles) {
        if (tests) ++*tests;
        if (skipped(index) || !Triangle(placed, index, triangle)) continue;
        sphereOn(placed, triangle, a, radius, margin);
        if (!(length2 > 1e-12f)) continue;
        sphereOn(placed, triangle, b, radius, margin);

        // The segment through the triangle: push out along the front of the side its middle is on, by as far as the far end is behind.
        const float heightA = glm::dot(a - triangle.p[0], triangle.normal);
        const float heightB = glm::dot(b - triangle.p[0], triangle.normal);
        if ((heightA < 0.0f) != (heightB < 0.0f)) {
            const glm::vec3 crossing = a + axis * (heightA / (heightA - heightB));
            if (ClosestOnTriangle(triangle, crossing).feature == 0) {
                const float middle = (heightA + heightB) * 0.5f;
                if (!placed.doubleSided && middle < 0.0f) continue;
                const float side = middle >= 0.0f ? 1.0f : -1.0f;
                Candidate candidate;
                candidate.contact.triangle = triangle.index;
                candidate.contact.point = crossing;
                candidate.contact.normal = triangle.normal * side;
                candidate.contact.penetration = radius - std::min(heightA * side, heightB * side);
                candidate.neighbour = triangle.neighbour;
                candidate.vertex = triangle.vertex;
                m_candidates.push_back(candidate);
                continue;
            }
        }

        // The middle of the segment: where it passes closest to an edge, strictly between its ends. With the segment not through the face, the
        // nearest point of the two is at an end (done above) or here.
        std::array<glm::vec3, 3> onSegment{};
        std::array<float, 3> squared{};
        std::array<bool, 3> interior{};
        float nearest = 0.0f;
        for (int k = 0; k < 3; ++k) {
            const auto slot = static_cast<size_t>(k);
            glm::vec3 onEdge(0.0f);
            CollisionSAT::ClosestPointsBetweenSegments(a, b, triangle.p[slot], triangle.p[static_cast<size_t>((k + 1) % 3)], onSegment[slot], onEdge);
            squared[slot] = dot2(onSegment[slot] - onEdge);
            const float along = glm::dot(onSegment[slot] - a, axis) / length2;
            interior[slot] = along > 1e-3f && along < 0.999f;
            if (k == 0 || squared[slot] < nearest) nearest = squared[slot];
        }
        for (size_t k = 0; k < 3; ++k) {
            // Every edge as near as the nearest: a segment lying over the face is held where it comes onto it and where it leaves.
            if (interior[k] && std::sqrt(squared[k]) <= std::sqrt(nearest) + 1e-3f) sphereOn(placed, triangle, onSegment[k], radius, margin);
        }
    }
}

namespace {

// A convex hull placed in the world, with its normals and edge directions worked out once for all the triangles it is tested against.
struct WorldHull {
    std::vector<glm::vec3> vertices;
    std::vector<glm::vec3> faceNormals;
    std::vector<glm::vec3> edgeDirections;
    const ConvexHull* hull{nullptr};
    glm::vec3 centre{0.0f};
    glm::vec3 low{0.0f};
    glm::vec3 high{0.0f};
};

bool makeWorldHull(const CollisionHull::Instance& instance, WorldHull& out) {
    if (!instance.hull || !instance.hull->valid()) return false;
    out.hull = instance.hull;
    const std::vector<glm::vec3>& local = instance.hull->vertices();
    out.vertices.reserve(local.size());
    for (const glm::vec3& v : local) out.vertices.push_back(instance.origin + instance.basis * v);
    out.centre = instance.origin + instance.basis * ((instance.hull->boundsMin() + instance.hull->boundsMax()) * 0.5f);
    out.low = out.high = out.vertices.front();
    for (const glm::vec3& v : out.vertices) {
        out.low = glm::min(out.low, v);
        out.high = glm::max(out.high, v);
    }
    out.faceNormals.reserve(instance.hull->faces().size());
    for (const ConvexHull::Face& face : instance.hull->faces()) {
        const glm::vec3 normal = instance.normalBasis * face.normal;
        const float length2 = dot2(normal);
        out.faceNormals.push_back(length2 > 1e-12f ? normal / std::sqrt(length2) : glm::vec3(0.0f, 1.0f, 0.0f));
    }
    out.edgeDirections.reserve(instance.hull->edges().size());
    for (const ConvexHull::Edge& edge : instance.hull->edges()) out.edgeDirections.push_back(out.vertices[edge.b] - out.vertices[edge.a]);
    return true;
}

constexpr int kClip = 64;
struct Polygon {
    std::array<glm::vec3, kClip> p{};
    int count{0};
};

// Keeps the part of `in` behind the plane through `point` with outward normal `outward` (within `slack`).
void clip(const Polygon& in, const glm::vec3& point, const glm::vec3& outward, float slack, Polygon& out) {
    out.count = 0;
    const float offset = glm::dot(outward, point) + slack;
    for (int i = 0; i < in.count && out.count < kClip; ++i) {
        const glm::vec3& a = in.p[static_cast<size_t>(i)];
        const glm::vec3& b = in.p[static_cast<size_t>((i + 1) % in.count)];
        const float da = glm::dot(outward, a) - offset;
        const float db = glm::dot(outward, b) - offset;
        if (da <= 0.0f) out.p[static_cast<size_t>(out.count++)] = a;
        if ((da > 0.0f) != (db > 0.0f) && out.count < kClip) out.p[static_cast<size_t>(out.count++)] = a + (b - a) * (da / (da - db));
    }
}

// Clips `subject` to the prism over the polygon `reference` seen along `along`: for each of its sides, the part on the inner side, or within `slack`
// outside it. Which way round the reference is wound does not matter: each side's outward normal is turned away from its centre. A reference that
// may be a sliver is given no slack: past its tip, the half-planes of two long sides grown by any amount still enclose a long way of nothing.
void clipToSides(Polygon& subject, const glm::vec3* reference, int count, const glm::vec3& along, float slack) {
    glm::vec3 centre(0.0f);
    for (int i = 0; i < count; ++i) centre += reference[i];
    centre /= static_cast<float>(count);
    Polygon scratch;
    for (int i = 0; i < count && subject.count > 0; ++i) {
        const glm::vec3& a = reference[i];
        const glm::vec3& b = reference[(i + 1) % count];
        glm::vec3 outward = glm::cross(b - a, along);
        const float length2 = dot2(outward);
        if (!(length2 > 1e-12f)) continue;
        outward /= std::sqrt(length2);
        if (glm::dot(outward, centre - a) > 0.0f) outward = -outward;
        clip(subject, a, outward, slack, scratch);
        subject = scratch;
    }
}

// How far along `direction` the hull must move to stop meeting the triangle. Two convex shapes are apart when one of the separating axes says so, so
// it is the least that any of those axes asks for.
float clearingDistance(const WorldHull& hull, const WorldTriangle& triangle, const glm::vec3& direction) {
    float least = std::numeric_limits<float>::max();
    const auto along = [&](const glm::vec3& axis) {
        const float speed = glm::dot(axis, direction);
        if (!(std::fabs(speed) > 1e-6f)) return;
        float hullLow = glm::dot(hull.vertices.front(), axis);
        float hullHigh = hullLow;
        for (const glm::vec3& v : hull.vertices) {
            hullLow = std::min(hullLow, glm::dot(v, axis));
            hullHigh = std::max(hullHigh, glm::dot(v, axis));
        }
        float low = glm::dot(triangle.p[0], axis);
        float high = low;
        for (int k = 1; k < 3; ++k) {
            low = std::min(low, glm::dot(triangle.p[static_cast<size_t>(k)], axis));
            high = std::max(high, glm::dot(triangle.p[static_cast<size_t>(k)], axis));
        }
        least = std::min(least, speed > 0.0f ? (high - hullLow) / speed : (hullHigh - low) / -speed);
    };
    along(triangle.normal);
    for (const glm::vec3& normal : hull.faceNormals) along(normal);
    for (const glm::vec3& edge : hull.edgeDirections) {
        for (int side = 0; side < 3; ++side) {
            const glm::vec3 other = triangle.p[static_cast<size_t>((side + 1) % 3)] - triangle.p[static_cast<size_t>(side)];
            const glm::vec3 axis = glm::cross(edge, other);
            const float length2 = dot2(axis);
            if (length2 > 1e-10f * dot2(edge) * dot2(other)) along(axis / std::sqrt(length2));
        }
    }
    return std::max(least, 0.0f);
}

// How the axis is compared: the smallest overlap wins, handicapped so that noise does not turn a face contact into an edge one.
float handicapped(float overlap, float bias) { return overlap >= 0.0f ? overlap * bias : overlap / bias; }

struct Axis {
    float separation{0.0f};
    float score{0.0f};
    glm::vec3 direction{0.0f};   // from the triangle toward the hull
    int owner{0};                // 0 the triangle, 1 a hull face, 2 an edge pair
    size_t face{0};
    size_t hullEdge{0};
    int side{0};
};

} // namespace

void Collector::Hull(const Placed& placed, const CollisionHull::Instance& instance, float margin, uint64_t* visits, uint64_t* tests) {
    WorldHull hull;
    if (!makeWorldHull(instance, hull)) return;
    const glm::vec3 grow(margin);
    Candidates(placed, hull.low - grow, hull.high + grow, m_triangles, visits);

    WorldTriangle triangle;
    for (const uint32_t index : m_triangles) {
        if (tests) ++*tests;
        if (skipped(index) || !Triangle(placed, index, triangle)) continue;

        const float centreHeight = glm::dot(hull.centre - triangle.p[0], triangle.normal);
        if (!placed.doubleSided && centreHeight < 0.0f) continue;
        const bool front = centreHeight >= 0.0f;
        const glm::vec3 up = front ? triangle.normal : -triangle.normal;
        const glm::vec3 centroid = (triangle.p[0] + triangle.p[1] + triangle.p[2]) / 3.0f;

        // The separating axes: the triangle's normal, the hull's faces, the edges crossed. Any that separates by more than the margin ends it.
        Axis best;
        bool apart = false;
        {
            float lowest = glm::dot(hull.vertices.front() - triangle.p[0], up);
            for (const glm::vec3& v : hull.vertices) lowest = std::min(lowest, glm::dot(v - triangle.p[0], up));
            best = Axis{lowest, handicapped(-lowest, 1.0f), up, 0, 0, 0, 0};
            apart = lowest > margin;
        }
        const auto consider = [&](float separation, const glm::vec3& direction, int owner, size_t face, size_t hullEdge, int side, float bias) {
            const float score = handicapped(-separation, bias);
            if (score < best.score) best = Axis{separation, score, direction, owner, face, hullEdge, side};
        };
        const std::vector<ConvexHull::Face>& faces = hull.hull->faces();
        for (size_t f = 0; f < faces.size() && !apart; ++f) {
            const glm::vec3& outward = hull.faceNormals[f];
            const glm::vec3& onFace = hull.vertices[hull.hull->indices()[faces[f].first]];
            float separation = glm::dot(triangle.p[0] - onFace, outward);
            for (int k = 1; k < 3; ++k) separation = std::min(separation, glm::dot(triangle.p[static_cast<size_t>(k)] - onFace, outward));
            if (separation > margin) apart = true;
            consider(separation, -outward, 1, f, 0, 0, 1.02f);
        }
        for (size_t e = 0; e < hull.edgeDirections.size() && !apart; ++e) {
            for (int side = 0; side < 3 && !apart; ++side) {
                glm::vec3 axis = glm::cross(hull.edgeDirections[e],
                                            triangle.p[static_cast<size_t>((side + 1) % 3)] - triangle.p[static_cast<size_t>(side)]);
                const float length2 = dot2(axis);
                if (!(length2 > 1e-10f * dot2(hull.edgeDirections[e]) *
                                    dot2(triangle.p[static_cast<size_t>((side + 1) % 3)] - triangle.p[static_cast<size_t>(side)]))) {
                    continue;
                }
                axis /= std::sqrt(length2);
                if (glm::dot(axis, hull.centre - centroid) < 0.0f) axis = -axis;
                float hullLow = glm::dot(hull.vertices.front(), axis);
                for (const glm::vec3& v : hull.vertices) hullLow = std::min(hullLow, glm::dot(v, axis));
                float triangleHigh = glm::dot(triangle.p[0], axis);
                for (int k = 1; k < 3; ++k) triangleHigh = std::max(triangleHigh, glm::dot(triangle.p[static_cast<size_t>(k)], axis));
                const float separation = hullLow - triangleHigh;
                if (separation > margin) apart = true;
                consider(separation, axis, 2, 0, e, side, 1.05f);
            }
        }
        if (apart) continue;

        // A seam: an axis that would press on an inactive edge or corner of the triangle gives way to the triangle's own normal.
        if (best.owner != 0 && placed.filterSeams) {
            float reach = glm::dot(triangle.p[0], best.direction);
            for (int k = 1; k < 3; ++k) reach = std::max(reach, glm::dot(triangle.p[static_cast<size_t>(k)], best.direction));
            int at[3] = {0, 0, 0};
            int extreme = 0;
            for (int k = 0; k < 3; ++k) {
                if (glm::dot(triangle.p[static_cast<size_t>(k)], best.direction) >= reach - 1e-4f) at[extreme++] = k;
            }
            int feature = 0;
            if (extreme == 1) {
                feature = 4 + at[0];
            } else if (extreme == 2) {
                feature = 1 + (at[1] == (at[0] + 1) % 3 ? at[0] : at[1]);
            }
            if (!ActiveFeature(triangle, feature, front) || glm::dot(best.direction, up) > 0.999f) {
                float lowest = glm::dot(hull.vertices.front() - triangle.p[0], up);
                for (const glm::vec3& v : hull.vertices) lowest = std::min(lowest, glm::dot(v - triangle.p[0], up));
                best = Axis{lowest, 0.0f, up, 0, 0, 0, 0};
            }
        }

        bool touching = false;
        const auto push = [&](const glm::vec3& normal, const glm::vec3& point, float penetration) {
            if (penetration < -margin) return;
            touching = touching || penetration >= 0.0f;
            Candidate candidate;
            candidate.contact = Contact{normal, point, penetration, triangle.index};
            candidate.vertex = triangle.vertex;
            candidate.neighbour = triangle.neighbour;
            m_candidates.push_back(candidate);
        };

        if (best.owner == 0) {
            // The hull face most against the normal, cut to the triangle's own prism, and any corner of the hull below it: each point's depth is
            // how far it is under the plane.
            size_t incident = 0;
            for (size_t f = 1; f < faces.size(); ++f) {
                if (glm::dot(hull.faceNormals[f], up) < glm::dot(hull.faceNormals[incident], up)) incident = f;
            }
            Polygon polygon;
            for (uint32_t i = 0; i < faces[incident].count && polygon.count < kClip; ++i) {
                polygon.p[static_cast<size_t>(polygon.count++)] = hull.vertices[hull.hull->indices()[faces[incident].first + i]];
            }
            clipToSides(polygon, triangle.p.data(), 3, up, 0.0f);
            const auto depthOf = [&](const glm::vec3& p) { return glm::dot(triangle.p[0] - p, up); };
            for (int i = 0; i < polygon.count; ++i) {
                const glm::vec3& p = polygon.p[static_cast<size_t>(i)];
                const float depth = depthOf(p);
                push(up, p + up * depth, depth);
            }
            for (const glm::vec3& v : hull.vertices) {
                const float depth = depthOf(v);
                if (depth < -margin) continue;
                const Closest closest = ClosestOnTriangle(triangle, v);
                if (closest.feature == 0) push(up, v + up * depth, depth);
            }
        } else if (best.owner == 1) {
            // The triangle cut to the hull face's prism; each point's depth is how far it is behind the face.
            const glm::vec3 outward = hull.faceNormals[best.face];
            std::array<glm::vec3, kClip> reference{};
            int count = 0;
            for (uint32_t i = 0; i < faces[best.face].count && count < kClip; ++i) {
                reference[static_cast<size_t>(count++)] = hull.vertices[hull.hull->indices()[faces[best.face].first + i]];
            }
            Polygon polygon;
            polygon.count = 3;
            for (int k = 0; k < 3; ++k) polygon.p[static_cast<size_t>(k)] = triangle.p[static_cast<size_t>(k)];
            clipToSides(polygon, reference.data(), count, outward, 1e-5f);
            for (int i = 0; i < polygon.count; ++i) {
                const glm::vec3& p = polygon.p[static_cast<size_t>(i)];
                push(-outward, p, glm::dot(reference[0] - p, outward));
            }
        } else {
            const ConvexHull::Edge& edge = hull.hull->edges()[best.hullEdge];
            glm::vec3 onHull(0.0f);
            glm::vec3 onTriangle(0.0f);
            CollisionSAT::ClosestPointsBetweenSegments(hull.vertices[edge.a], hull.vertices[edge.b],
                                                       triangle.p[static_cast<size_t>(best.side)],
                                                       triangle.p[static_cast<size_t>((best.side + 1) % 3)], onHull, onTriangle);
            push(best.direction, onTriangle, -best.separation);
        }

        // Each of the three looks for the overlap on one feature, and a hull can meet a triangle somewhere else: through a side face, or with no
        // corner over it. Where the axes say the two meet and nothing touching was found, the triangle cut down to the inside of the hull is where,
        // and how deep is how far along the axis the hull must go to leave the triangle. That is not the axis's overlap: an axis the seam filter put
        // in measures everything the hull has behind the triangle's plane, wherever it is. (Cut to nothing, they do not meet: an edge axis is
        // measured on one side only.)
        if (!touching && best.separation < 0.0f) {
            Polygon polygon;
            Polygon scratch;
            polygon.count = 3;
            for (int k = 0; k < 3; ++k) polygon.p[static_cast<size_t>(k)] = triangle.p[static_cast<size_t>(k)];
            for (size_t f = 0; f < faces.size() && polygon.count > 0; ++f) {
                clip(polygon, hull.vertices[hull.hull->indices()[faces[f].first]], hull.faceNormals[f], 0.0f, scratch);
                polygon = scratch;
            }
            glm::vec3 middle(0.0f);
            for (int i = 0; i < polygon.count; ++i) middle += polygon.p[static_cast<size_t>(i)];
            if (polygon.count > 0) {
                const float depth = clearingDistance(hull, triangle, best.direction);
                push(best.direction, middle / static_cast<float>(polygon.count), depth);
                for (int i = 0; i < polygon.count; ++i) push(best.direction, polygon.p[static_cast<size_t>(i)], depth);
            }
        }
    }
}

void Collector::Refuse(bool (*keep)(void* user, const Contact& contact), void* user, float from, std::vector<uint32_t>& refused) {
    const size_t before = refused.size();
    for (const Candidate& candidate : m_candidates) {
        if (candidate.contact.penetration > from && !keep(user, candidate.contact)) refused.push_back(candidate.contact.triangle);
    }
    if (refused.size() == before) return;
    std::erase_if(m_candidates, [&](const Candidate& candidate) {
        return std::find(refused.begin(), refused.end(), candidate.contact.triangle) != refused.end();
    });
}

Manifold Collector::Reduce() const {
    Manifold manifold;
    if (m_candidates.empty()) return manifold;

    // A contact on a seam or a corner is dropped where a neighbour sharing the feature speaks for itself.
    std::vector<size_t> kept;
    kept.reserve(m_candidates.size());
    for (size_t i = 0; i < m_candidates.size(); ++i) {
        const Candidate& candidate = m_candidates[i];
        bool covered = false;
        if (candidate.welded) {
            for (const Candidate& other : m_candidates) {
                if (other.welded) continue;
                if (candidate.feature <= 3) {
                    const uint32_t across = candidate.neighbour[static_cast<size_t>(candidate.feature - 1)];
                    covered = other.contact.triangle == across || other.contact.triangle == candidate.contact.triangle;
                } else {
                    const uint32_t corner = candidate.vertex[static_cast<size_t>(candidate.feature - 4)];
                    covered = other.vertex[0] == corner || other.vertex[1] == corner || other.vertex[2] == corner;
                }
                if (covered) break;
            }
        }
        if (!covered) kept.push_back(i);
    }

    // Deepest first; equal depths stay in the order they were found, which is triangle order.
    std::stable_sort(kept.begin(), kept.end(), [this](size_t x, size_t y) {
        return m_candidates[x].contact.penetration > m_candidates[y].contact.penetration;
    });

    // A gap is kept only where nothing touches on the same surface, and then only the nearest one of that surface; a contact as good as
    // another already kept is dropped.
    std::vector<size_t> unique;
    for (const size_t i : kept) {
        const Contact& contact = m_candidates[i].contact;
        bool drop = false;
        for (const size_t j : unique) {
            const Contact& other = m_candidates[j].contact;
            const float alike = glm::dot(contact.normal, other.normal);
            if (contact.penetration < 0.0f && alike > kSameSurface) drop = true;
            if (alike > 0.999f && dot2(contact.point - other.point) < 1e-6f) drop = true;
            if (drop) break;
        }
        if (!drop) unique.push_back(i);
    }

    // At most four: the deepest of each surface first, then the points farthest from those chosen, so a patch keeps its corners.
    constexpr size_t kMost = static_cast<size_t>(CollisionSAT::kMaxContactPoints);
    std::vector<size_t> chosen;
    std::vector<bool> taken(unique.size(), false);
    std::vector<bool> grouped(unique.size(), false);
    for (size_t n = 0; n < unique.size() && chosen.size() < kMost; ++n) {
        if (grouped[n]) continue;
        // The points of this surface, and their middle. The one taken is the outermost of the deepest, so that the points after it spread from a
        // corner of the patch rather than from inside it, and a box set down on a seam is held by its corners.
        const Contact& first = m_candidates[unique[n]].contact;
        glm::vec3 middle(0.0f);
        int members = 0;
        for (size_t m = n; m < unique.size(); ++m) {
            if (grouped[m] || glm::dot(first.normal, m_candidates[unique[m]].contact.normal) <= kSameSurface) continue;
            middle += m_candidates[unique[m]].contact.point;
            ++members;
        }
        middle /= static_cast<float>(members);
        size_t pick = n;
        float outermost = dot2(first.point - middle);
        for (size_t m = n; m < unique.size(); ++m) {
            const Contact& other = m_candidates[unique[m]].contact;
            if (grouped[m] || glm::dot(first.normal, other.normal) <= kSameSurface) continue;
            grouped[m] = true;
            if (other.penetration < first.penetration - 1e-4f) continue;
            const float away = dot2(other.point - middle);
            if (away > outermost) {
                outermost = away;
                pick = m;
            }
        }
        chosen.push_back(pick);
        taken[pick] = true;
    }
    while (chosen.size() < kMost) {
        size_t best = unique.size();
        float bestSpread = 1e-6f;
        for (size_t n = 0; n < unique.size(); ++n) {
            if (taken[n]) continue;
            float spread = -1.0f;
            for (const size_t c : chosen) {
                const float apart = dot2(m_candidates[unique[n]].contact.point - m_candidates[unique[c]].contact.point);
                if (spread < 0.0f || apart < spread) spread = apart;
            }
            if (spread > bestSpread) {
                bestSpread = spread;
                best = n;
            }
        }
        if (best == unique.size()) break;
        chosen.push_back(best);
        taken[best] = true;
    }
    std::sort(chosen.begin(), chosen.end());
    for (const size_t n : chosen) manifold.points[static_cast<size_t>(manifold.count++)] = m_candidates[unique[n]].contact;
    return manifold;
}

SegmentClosest SegmentToTriangle(const glm::vec3& a, const glm::vec3& b, const WorldTriangle& triangle) {
    const float heightA = glm::dot(a - triangle.p[0], triangle.normal);
    const float heightB = glm::dot(b - triangle.p[0], triangle.normal);
    if ((heightA < 0.0f) != (heightB < 0.0f)) {
        const glm::vec3 crossing = a + (b - a) * (heightA / (heightA - heightB));
        const Closest through = ClosestOnTriangle(triangle, crossing);
        if (through.feature == 0) return SegmentClosest{crossing, Closest{crossing, 0}, 0.0f};
    }

    SegmentClosest best;
    float bestSquared = 0.0f;
    const auto offer = [&](const glm::vec3& onSegment) {
        const Closest closest = ClosestOnTriangle(triangle, onSegment);
        const float squared = dot2(onSegment - closest.point);
        if (bestSquared <= 0.0f || squared < bestSquared) {
            best.onSegment = onSegment;
            best.onTriangle = closest;
            bestSquared = squared > 0.0f ? squared : std::numeric_limits<float>::min();
            best.distance = std::sqrt(squared);
        }
    };
    offer(a);
    if (dot2(b - a) > 1e-12f) {
        offer(b);
        for (int k = 0; k < 3; ++k) {
            glm::vec3 onSegment(0.0f);
            glm::vec3 onEdge(0.0f);
            CollisionSAT::ClosestPointsBetweenSegments(a, b, triangle.p[static_cast<size_t>(k)], triangle.p[static_cast<size_t>((k + 1) % 3)], onSegment, onEdge);
            offer(onSegment);
        }
    }
    return best;
}

void BoxTriangleGap(const CollisionSAT::Obb& box, const WorldTriangle& triangle, glm::vec3& normal, float& gap) {
    bool first = true;
    const auto axis = [&](glm::vec3 direction, float bias) {
        const float length2 = dot2(direction);
        if (!(length2 > 1e-12f)) return;
        direction /= std::sqrt(length2);
        const float centre = glm::dot(direction, box.centre);
        float reach = 0.0f;
        for (int k = 0; k < 3; ++k) reach += std::fabs(glm::dot(direction, box.axes[k])) * box.halfExtent[k];
        const float d0 = glm::dot(direction, triangle.p[0]);
        const float d1 = glm::dot(direction, triangle.p[1]);
        const float d2 = glm::dot(direction, triangle.p[2]);
        const float above = std::min(d0, std::min(d1, d2)) - (centre + reach);
        const float under = (centre - reach) - std::max(d0, std::max(d1, d2));
        const float separation = std::max(above, under);
        if (first || separation > gap + bias) {
            gap = separation;
            normal = above >= under ? direction : -direction;
            first = false;
        }
    };
    // The triangle's own normal first, and another axis only where it is clearly wider, so a box set on a face is told the face.
    axis(triangle.normal, 0.0f);
    for (int k = 0; k < 3; ++k) axis(box.axes[k], 1e-5f);
    for (int k = 0; k < 3; ++k) {
        const glm::vec3 edge = triangle.p[static_cast<size_t>((k + 1) % 3)] - triangle.p[static_cast<size_t>(k)];
        for (int i = 0; i < 3; ++i) axis(glm::cross(box.axes[i], edge), 1e-5f);
    }
}

namespace {

// Woop, Benthin and Wald's watertight ray and triangle, either face: the edge functions of two triangles on a shared edge are exact negations,
// so a ray cannot pass between them. (No fused multiply-add: the build sets -ffp-contract=off.)
bool rayTriangle(const glm::vec3& origin, const glm::vec3& direction, const WorldTriangle& triangle, float maxT, float& t) {
    int kz = 0;
    if (std::fabs(direction.y) > std::fabs(direction[kz])) kz = 1;
    if (std::fabs(direction.z) > std::fabs(direction[kz])) kz = 2;
    if (direction[kz] == 0.0f) return false;
    int kx = (kz + 1) % 3;
    int ky = (kx + 1) % 3;
    if (direction[kz] < 0.0f) std::swap(kx, ky);
    const float sx = direction[kx] / direction[kz];
    const float sy = direction[ky] / direction[kz];
    const float sz = 1.0f / direction[kz];
    const glm::vec3 a = triangle.p[0] - origin;
    const glm::vec3 b = triangle.p[1] - origin;
    const glm::vec3 c = triangle.p[2] - origin;
    const float ax = a[kx] - sx * a[kz], ay = a[ky] - sy * a[kz];
    const float bx = b[kx] - sx * b[kz], by = b[ky] - sy * b[kz];
    const float cx = c[kx] - sx * c[kz], cy = c[ky] - sy * c[kz];
    float u = cx * by - cy * bx;
    float v = ax * cy - ay * cx;
    float w = bx * ay - by * ax;
    if (u == 0.0f || v == 0.0f || w == 0.0f) {
        u = static_cast<float>(static_cast<double>(cx) * by - static_cast<double>(cy) * bx);
        v = static_cast<float>(static_cast<double>(ax) * cy - static_cast<double>(ay) * cx);
        w = static_cast<float>(static_cast<double>(bx) * ay - static_cast<double>(by) * ax);
    }
    if ((u < 0.0f || v < 0.0f || w < 0.0f) && (u > 0.0f || v > 0.0f || w > 0.0f)) return false;
    const float det = u + v + w;
    if (det == 0.0f) return false;
    t = (u * (sz * a[kz]) + v * (sz * b[kz]) + w * (sz * c[kz])) / det;
    return t >= 0.0f && t <= maxT;
}

struct RoundPose {
    glm::vec3 a{0.0f};
    glm::vec3 b{0.0f};
    float radius{0.0f};
    const WorldTriangle* triangle{nullptr};
    glm::vec3 faceTowardShape{0.0f};
};

ShapeSweep::OraclePose roundPose(void* user, const glm::vec3& delta, float margin) {
    const RoundPose& shape = *static_cast<const RoundPose*>(user);
    const SegmentClosest closest = SegmentToTriangle(shape.a + delta, shape.b + delta, *shape.triangle);
    ShapeSweep::OraclePose pose;
    pose.gap = closest.distance - shape.radius;
    pose.normal = closest.distance > 1e-6f ? (closest.onTriangle.point - closest.onSegment) / closest.distance : -shape.faceTowardShape;
    pose.found = pose.gap <= margin;
    return pose;
}

struct BoxPose {
    CollisionSAT::Obb box;
    const WorldTriangle* triangle{nullptr};
};

ShapeSweep::OraclePose boxPose(void* user, const glm::vec3& delta, float margin) {
    const BoxPose& shape = *static_cast<const BoxPose*>(user);
    CollisionSAT::Obb box = shape.box;
    box.centre += delta;
    ShapeSweep::OraclePose pose;
    BoxTriangleGap(box, *shape.triangle, pose.normal, pose.gap);
    pose.found = pose.gap <= margin;
    return pose;
}

// The feature of a triangle that faces a box along `towardTriangle`: the corners nearest the box along it, three the face, two an edge.
int supportFeature(const WorldTriangle& triangle, const glm::vec3& towardTriangle) {
    std::array<float, 3> along{};
    for (size_t k = 0; k < 3; ++k) along[k] = glm::dot(triangle.p[k], towardTriangle);
    const float nearest = std::min(along[0], std::min(along[1], along[2]));
    std::array<bool, 3> facing{};
    int count = 0;
    for (size_t k = 0; k < 3; ++k) {
        facing[k] = along[k] <= nearest + 1e-3f;
        count += facing[k] ? 1 : 0;
    }
    if (count == 3) return 0;
    if (count == 2) {
        for (int k = 0; k < 3; ++k) {
            if (facing[static_cast<size_t>(k)] && facing[static_cast<size_t>((k + 1) % 3)]) return 1 + k;
        }
    }
    for (int k = 0; k < 3; ++k) {
        if (facing[static_cast<size_t>(k)]) return 4 + k;
    }
    return 0;
}

struct SweepCandidate {
    ShapeSweep::Result result;
    uint32_t triangle{0};
    bool welded{false};
    int feature{0};
    std::array<uint32_t, 3> neighbour{};
    std::array<uint32_t, 3> vertex{};
};

} // namespace

bool ContinuesSheet(const Placed& placed, uint32_t passed, uint32_t hit, const glm::vec3& point, float reach) {
    const std::vector<TriangleMesh::Triangle>& triangles = placed.mesh->triangles();
    if (passed >= triangles.size() || hit >= triangles.size()) return false;
    if (triangles[passed].patch == triangles[hit].patch) return true;

    // How many triangles a walk looks at before it gives up and calls the hit another surface.
    constexpr size_t kMaxWalk = 4096;
    const auto nearby = [&](const WorldTriangle& triangle) {
        const glm::vec3 offset = ClosestOnTriangle(triangle, point).point - point;
        return glm::dot(offset, offset) <= reach * reach;
    };
    WorldTriangle start;
    if (!Triangle(placed, passed, start) || !nearby(start)) return false;

    std::vector<uint32_t> walk{passed};
    std::unordered_set<uint32_t> seen{passed};   // asked "was it", never walked, so its order is not part of any answer
    WorldTriangle next;
    for (size_t i = 0; i < walk.size() && seen.size() <= kMaxWalk; ++i) {
        for (const uint32_t vertex : triangles[walk[i]].v) {
            for (const uint32_t* t = placed.mesh->trianglesAtBegin(vertex); t != placed.mesh->trianglesAtEnd(vertex); ++t) {
                if (!seen.insert(*t).second) continue;
                if (!Triangle(placed, *t, next) || glm::dot(next.normal, start.normal) < kSheetCosine || !nearby(next)) continue;
                if (*t == hit) return true;
                walk.push_back(*t);
            }
        }
    }
    return false;
}

bool Ray(const Placed& placed, const glm::vec3& origin, const glm::vec3& ray, float maxDistance, float& distance, glm::vec3& normal, uint32_t& triangle,
         uint64_t* visits, uint64_t* tests) {
    // The tree is walked in the mesh's own space, where the same parameter is the same distance; the triangles are tested in the world.
    const glm::vec3 localOrigin = glm::vec3(placed.inverse * glm::vec4(origin, 1.0f));
    const glm::vec3 localRay = glm::mat3(placed.inverse) * ray;
    float best = maxDistance;
    uint32_t found = TriangleMesh::kNoTriangle;
    WorldTriangle candidate;
    placed.mesh->AlongRay(
        localOrigin, localRay, best,
        [&](uint32_t index) {
            if (tests) ++*tests;
            if (!Triangle(placed, index, candidate)) return;
            float at = 0.0f;
            if (!rayTriangle(origin, ray, candidate, best, at)) return;
            if (found != TriangleMesh::kNoTriangle && !(at < best || index < found)) return;
            best = at;
            found = index;
            normal = glm::dot(candidate.normal, ray) > 0.0f ? -candidate.normal : candidate.normal;
        },
        visits);
    if (found == TriangleMesh::kNoTriangle) return false;
    distance = best;
    triangle = found;
    return true;
}

ShapeSweep::Result Sweep(const Placed& placed, const ShapeSweep::Caster& caster, const glm::vec3& motion, float tolerance, uint32_t& triangle,
                         const uint32_t* skip, int skipCount, uint64_t* visits, uint64_t* tests, SweepKeep keep, void* keepUser) {
    ShapeSweep::Result nearest;
    const float length = glm::length(motion);
    if (!(length > 0.0f)) return nearest;

    glm::vec3 low(0.0f);
    glm::vec3 high(0.0f);
    glm::vec3 middle(0.0f);
    if (caster.box) {
        glm::vec3 reach(0.0f);
        for (int k = 0; k < 3; ++k) reach += glm::abs(caster.obb.axes[k]) * caster.obb.halfExtent[k];
        low = caster.obb.centre - reach;
        high = caster.obb.centre + reach;
        middle = caster.obb.centre;
    } else {
        low = glm::min(caster.endA, caster.endB) - glm::vec3(caster.radius);
        high = glm::max(caster.endA, caster.endB) + glm::vec3(caster.radius);
        middle = (caster.endA + caster.endB) * 0.5f;
    }
    const glm::vec3 grow(tolerance);
    std::vector<uint32_t> triangles;
    Candidates(placed, glm::min(low, low + motion) - grow, glm::max(high, high + motion) + grow, triangles, visits);

    std::vector<SweepCandidate> hits;
    WorldTriangle candidate;
    for (const uint32_t index : triangles) {
        if (tests) ++*tests;
        if (std::find(skip, skip + skipCount, index) != skip + skipCount) continue;
        if (!Triangle(placed, index, candidate)) continue;
        const float startHeight = glm::dot(middle - candidate.p[0], candidate.normal);
        if (!placed.doubleSided && startHeight < 0.0f) continue;

        SweepCandidate hit;
        if (caster.box) {
            BoxPose shape{caster.obb, &candidate};
            hit.result = ShapeSweep::SweepOracle(caster, motion, &boxPose, &shape, tolerance);
        } else {
            RoundPose shape{caster.endA, caster.endB, caster.radius, &candidate, startHeight >= 0.0f ? candidate.normal : -candidate.normal};
            hit.result = ShapeSweep::SweepOracle(caster, motion, &roundPose, &shape, tolerance);
        }
        if (!hit.result.hit) continue;

        // Which feature of the triangle is touched, where it touches.
        const glm::vec3 delta = motion * hit.result.t;
        const bool front = glm::dot(middle + delta - candidate.p[0], candidate.normal) >= 0.0f;
        if (caster.box) {
            hit.feature = supportFeature(candidate, -hit.result.normal);
        } else {
            hit.feature = SegmentToTriangle(caster.endA + delta, caster.endB + delta, candidate).onTriangle.feature;
        }
        if (placed.filterSeams && hit.feature != 0 && !ActiveFeature(candidate, hit.feature, front)) {
            const glm::vec3 face = front ? candidate.normal : -candidate.normal;
            if (glm::dot(motion, face) >= -ShapeSweep::kGrazingCos * length) continue;
            hit.welded = true;
            hit.result.normal = face;
            hit.result.point = ShapeSweep::ContactPoint(caster, delta, face, hit.result.gap, tolerance);
        }
        hit.triangle = index;
        hit.neighbour = candidate.neighbour;
        hit.vertex = candidate.vertex;
        hits.push_back(hit);
    }

    // What the caller says is there, asked only about a hit that could matter and once each: 0 not yet, 1 kept, 2 refused.
    std::vector<uint8_t> asked(keep != nullptr ? hits.size() : 0, 0);
    const auto kept = [&](size_t i) {
        if (keep == nullptr) return true;
        if (asked[i] == 0) asked[i] = keep(keepUser, hits[i].triangle, hits[i].result) ? 1 : 2;
        return asked[i] == 1;
    };

    // A welded hit is left to a neighbour that shares its edge or corner and is met as soon.
    const float slack = 2.0f * tolerance / length;
    const SweepCandidate* best = nullptr;
    for (size_t h = 0; h < hits.size(); ++h) {
        const SweepCandidate& hit = hits[h];
        // Ascending index, and only a strictly sooner one replaces it.
        if (best != nullptr && !(hit.result.t < best->result.t)) continue;
        if (hit.welded) {
            bool covered = false;
            for (size_t o = 0; o < hits.size(); ++o) {
                const SweepCandidate& other = hits[o];
                if (other.welded || o == h || other.result.t > hit.result.t + slack) continue;
                if (hit.feature <= 3) {
                    covered = other.triangle == hit.neighbour[static_cast<size_t>(hit.feature - 1)];
                } else {
                    const uint32_t corner = hit.vertex[static_cast<size_t>(hit.feature - 4)];
                    covered = other.vertex[0] == corner || other.vertex[1] == corner || other.vertex[2] == corner;
                }
                covered = covered && kept(o);
                if (covered) break;
            }
            if (covered) continue;
        }
        if (kept(h)) best = &hit;
    }
    if (best != nullptr) {
        nearest = best->result;
        triangle = best->triangle;
    }
    return nearest;
}

} // namespace Supersonic::MeshCollision

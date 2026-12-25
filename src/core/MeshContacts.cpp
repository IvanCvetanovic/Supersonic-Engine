#include "core/MeshContacts.hpp"

#include <algorithm>
#include <cmath>

namespace Supersonic::MeshCollision {

namespace {

// How far outside an edge a point's projection may lie and still count as over the face, in world units. It closes the hairline that two
// triangles' rounding would leave between them.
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
        const glm::vec3 edge = b - a;
        inside = glm::dot(glm::cross(edge, projected - a), n) >= -kFaceSlack * std::sqrt(dot2(edge));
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

void Collector::Sphere(const Placed& placed, const glm::vec3& centre, float radius, float margin, uint64_t* visits, uint64_t* tests) {
    const glm::vec3 reach(radius + margin);
    Candidates(placed, centre - reach, centre + reach, m_triangles, visits);
    WorldTriangle triangle;
    for (const uint32_t index : m_triangles) {
        if (tests) ++*tests;
        if (Triangle(placed, index, triangle)) sphereOn(placed, triangle, centre, radius, margin);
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
        if (!Triangle(placed, index, triangle)) continue;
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

// Clips `subject` to the prism over the polygon `reference` seen along `along`: for each of its sides, the part on the inner side. Which way round
// the reference is wound does not matter: each side's outward normal is turned away from its centre.
void clipToSides(Polygon& subject, const glm::vec3* reference, int count, const glm::vec3& along) {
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
        clip(subject, a, outward, 1e-5f, scratch);
        subject = scratch;
    }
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
        if (!Triangle(placed, index, triangle)) continue;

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

        const auto push = [&](const glm::vec3& normal, const glm::vec3& point, float penetration) {
            if (penetration < -margin) return;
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
            clipToSides(polygon, triangle.p.data(), 3, up);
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
            clipToSides(polygon, reference.data(), count, outward);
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
    }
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

} // namespace Supersonic::MeshCollision

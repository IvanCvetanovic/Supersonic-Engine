#include "core/WorldShapes.hpp"

#include <algorithm>
#include <cmath>

namespace Supersonic {

namespace {

// Two unit vectors spanning the plane whose normal this is.
//
// The seed axis is chosen to be the one LEAST aligned with the normal, which is
// what stops the cross product collapsing: seeding with a fixed up vector gives
// a zero-length tangent for a circle whose normal IS up, and that is the ground
// plane - the single most common case there is.
void planeBasis(const glm::vec3& normal, glm::vec3& outU, glm::vec3& outV) {
    const glm::vec3 n = glm::length(normal) > 1e-6f ? glm::normalize(normal)
                                                    : glm::vec3(0.0f, 1.0f, 0.0f);

    const glm::vec3 seed = (std::fabs(n.x) < std::fabs(n.y) && std::fabs(n.x) < std::fabs(n.z))
                               ? glm::vec3(1.0f, 0.0f, 0.0f)
                               : (std::fabs(n.y) < std::fabs(n.z) ? glm::vec3(0.0f, 1.0f, 0.0f)
                                                                  : glm::vec3(0.0f, 0.0f, 1.0f));

    outU = glm::normalize(glm::cross(n, seed));
    outV = glm::cross(n, outU);
}

} // namespace

bool WorldShapes::Reserve(size_t additional) {
    // Both lists count: one buffer holds them, so one ceiling.
    if (m_vertices.size() + m_overlay.size() + additional > kMaxVertices) {
        m_dropped += additional;
        return false;
    }
    return true;
}

void WorldShapes::pushLine(std::vector<Vertex>& list, const glm::vec3& from, const glm::vec3& to,
                           const glm::vec4& color) {
    list.push_back(Vertex{from, color});
    list.push_back(Vertex{to, color});
}

void WorldShapes::pushRing(std::vector<Vertex>& list, const glm::vec3& center, float radius,
                           const glm::vec4& color, int segments, const glm::vec3& normal) {
    glm::vec3 u(0.0f);
    glm::vec3 v(0.0f);
    planeBasis(normal, u, v);

    // The first point is computed once and reused as the LAST point, so the
    // ring closes exactly rather than to within a float of exactly. Computing
    // it twice from the angle leaves a hairline gap that shows at large radii.
    const glm::vec3 first = center + u * radius;
    glm::vec3 previous = first;

    for (int i = 1; i < segments; ++i) {
        const float angle = 6.283185307179586f * static_cast<float>(i) / static_cast<float>(segments);
        const glm::vec3 point =
            center + (u * std::cos(angle) + v * std::sin(angle)) * radius;

        list.push_back(Vertex{previous, color});
        list.push_back(Vertex{point, color});
        previous = point;
    }

    list.push_back(Vertex{previous, color});
    list.push_back(Vertex{first, color});
}

void WorldShapes::AddLine(const glm::vec3& from, const glm::vec3& to, const glm::vec4& color,
                          WorldShapePass pass) {
    if (!Reserve(2)) return;
    pushLine(listFor(pass), from, to, color);
}

void WorldShapes::AddCircle(const glm::vec3& center, float radius, const glm::vec4& color,
                            int segments, const glm::vec3& normal, WorldShapePass pass) {
    // Three is the fewest that is a ring rather than a line drawn twice.
    const int count = std::max(segments, 3);

    if (!Reserve(static_cast<size_t>(count) * 2)) return;
    pushRing(listFor(pass), center, radius, color, count, normal);
}

void WorldShapes::AddGroundRect(const glm::vec3& min, const glm::vec3& max,
                                const glm::vec4& color, WorldShapePass pass) {
    if (!Reserve(8)) return;
    std::vector<Vertex>& list = listFor(pass);

    // The height of the FIRST corner for all four, so a rectangle given two
    // corners at different heights is still flat. A caller that wants a
    // quadrilateral in space wants four lines, not this.
    const float y = min.y;
    const glm::vec3 a(min.x, y, min.z);
    const glm::vec3 b(max.x, y, min.z);
    const glm::vec3 c(max.x, y, max.z);
    const glm::vec3 d(min.x, y, max.z);

    pushLine(list, a, b, color);
    pushLine(list, b, c, color);
    pushLine(list, c, d, color);
    pushLine(list, d, a, color);
}

void WorldShapes::AddBox(const glm::vec3& min, const glm::vec3& max, const glm::vec4& color,
                         WorldShapePass pass) {
    if (!Reserve(24)) return;
    std::vector<Vertex>& list = listFor(pass);

    const glm::vec3 corners[8] = {
        {min.x, min.y, min.z}, {max.x, min.y, min.z}, {max.x, min.y, max.z}, {min.x, min.y, max.z},
        {min.x, max.y, min.z}, {max.x, max.y, min.z}, {max.x, max.y, max.z}, {min.x, max.y, max.z},
    };

    // Four along the bottom, four along the top, four uprights.
    for (int i = 0; i < 4; ++i) {
        pushLine(list, corners[i], corners[(i + 1) % 4], color);
        pushLine(list, corners[i + 4], corners[((i + 1) % 4) + 4], color);
        pushLine(list, corners[i], corners[i + 4], color);
    }
}

void WorldShapes::AddSphere(const glm::vec3& center, float radius, const glm::vec4& color, int segments,
                            WorldShapePass pass) {
    const int count = std::max(segments, 3);
    if (!Reserve(static_cast<size_t>(count) * 2 * 3)) return;

    std::vector<Vertex>& list = listFor(pass);
    pushRing(list, center, radius, color, count, glm::vec3(1.0f, 0.0f, 0.0f));
    pushRing(list, center, radius, color, count, glm::vec3(0.0f, 1.0f, 0.0f));
    pushRing(list, center, radius, color, count, glm::vec3(0.0f, 0.0f, 1.0f));
}

void WorldShapes::AddCapsule(const glm::vec3& a, const glm::vec3& b, float radius, const glm::vec4& color,
                             int segments, WorldShapePass pass) {
    const int count = std::max(segments, 3);
    const glm::vec3 along = b - a;
    const float length = glm::length(along);

    // No straight section is a sphere, and has no axis to hang rings on.
    if (!(length > 1e-6f)) {
        AddSphere(a, radius, color, count, pass);
        return;
    }

    // A half circle needs at least two lines to look like one rather than a corner.
    const int half = std::max(count / 2, 2);
    const size_t lines = static_cast<size_t>(count) * 2 + 4 + static_cast<size_t>(half) * 4;
    if (!Reserve(lines * 2)) return;

    std::vector<Vertex>& list = listFor(pass);
    const glm::vec3 axis = along / length;
    glm::vec3 u(0.0f);
    glm::vec3 v(0.0f);
    planeBasis(axis, u, v);

    pushRing(list, a, radius, color, count, axis);
    pushRing(list, b, radius, color, count, axis);

    // The sides: the four points of the ring on its two diameters, carried along the axis.
    const glm::vec3 sides[4] = {u, -u, v, -v};
    for (const glm::vec3& side : sides) {
        pushLine(list, a + side * radius, b + side * radius, color);
    }

    // The caps: a half circle at each end in each of the two planes that contain the axis, from one side of the ring
    // through the pole to the other. Every point is radius from the end it hangs on, so every vertex of the capsule is
    // radius from the segment.
    const glm::vec3 lateral[2] = {u, v};
    for (const glm::vec3& direction : lateral) {
        for (int end = 0; end < 2; ++end) {
            const glm::vec3 base = end == 0 ? a : b;
            const glm::vec3 pole = end == 0 ? -axis : axis;
            glm::vec3 previous = base + direction * radius;
            for (int i = 1; i <= half; ++i) {
                const float angle = 3.141592653589793f * static_cast<float>(i) / static_cast<float>(half);
                const glm::vec3 point =
                    base + (direction * std::cos(angle) + pole * std::sin(angle)) * radius;
                pushLine(list, previous, point, color);
                previous = point;
            }
        }
    }
}

void WorldShapes::AddOrientedBox(const glm::vec3& center, const glm::mat3& scaledAxes, const glm::vec4& color,
                                 WorldShapePass pass) {
    if (!Reserve(24)) return;
    std::vector<Vertex>& list = listFor(pass);

    // Corner i takes the plus side of axis k when bit k of i is set.
    glm::vec3 corners[8];
    for (int i = 0; i < 8; ++i) {
        corners[i] = center + scaledAxes[0] * ((i & 1) ? 1.0f : -1.0f) +
                     scaledAxes[1] * ((i & 2) ? 1.0f : -1.0f) + scaledAxes[2] * ((i & 4) ? 1.0f : -1.0f);
    }

    // The four edges along each axis: the corner pairs that differ in that axis's bit alone.
    for (int axis = 0; axis < 3; ++axis) {
        const int bit = 1 << axis;
        for (int i = 0; i < 8; ++i) {
            if ((i & bit) == 0) pushLine(list, corners[i], corners[i | bit], color);
        }
    }
}

void WorldShapes::AddArc(const glm::vec3& center, float radius, const glm::vec3& normal, const glm::vec3& startDir,
                         float fromRad, float toRad, const glm::vec4& color, int segments, WorldShapePass pass) {
    const int count = std::max(segments, 1);
    if (!Reserve(static_cast<size_t>(count) * 2)) return;

    const glm::vec3 n = glm::length(normal) > 1e-6f ? glm::normalize(normal) : glm::vec3(0.0f, 1.0f, 0.0f);

    // The start direction in the plane of the normal. One along the normal has no direction in it: any in-plane axis
    // will do, and which is whatever the ring basis chooses.
    glm::vec3 s = startDir - n * glm::dot(startDir, n);
    if (glm::length(s) > 1e-6f) {
        s = glm::normalize(s);
    } else {
        glm::vec3 unused(0.0f);
        planeBasis(n, s, unused);
    }
    const glm::vec3 t = glm::cross(n, s);

    std::vector<Vertex>& list = listFor(pass);
    const auto pointAt = [&](int i) {
        // Weighted rather than from + (to - from) * w: at w = 1 this is `to` exactly, where the subtraction form can be
        // an ulp off, and the stops of a limit are the one place the end of the arc is the whole point.
        const float w = static_cast<float>(i) / static_cast<float>(count);
        const float angle = fromRad * (1.0f - w) + toRad * w;
        return center + (s * std::cos(angle) + t * std::sin(angle)) * radius;
    };

    glm::vec3 previous = pointAt(0);
    for (int i = 1; i <= count; ++i) {
        const glm::vec3 point = pointAt(i);
        pushLine(list, previous, point, color);
        previous = point;
    }
}

void WorldShapes::AddArrow(const glm::vec3& from, const glm::vec3& to, const glm::vec4& color, float head,
                           WorldShapePass pass) {
    const glm::vec3 along = to - from;
    const float length = glm::length(along);
    // No length, no direction: nothing to draw, and nothing the caller did wrong enough to count as a drop.
    if (!(length > 1e-6f)) return;

    const float headLength = std::min(std::max(head, 0.0f), 0.5f * length);
    if (!(headLength > 0.0f)) {
        AddLine(from, to, color, pass);
        return;
    }

    if (!Reserve(10)) return;
    std::vector<Vertex>& list = listFor(pass);

    const glm::vec3 axis = along / length;
    glm::vec3 u(0.0f);
    glm::vec3 v(0.0f);
    planeBasis(axis, u, v);

    pushLine(list, from, to, color);
    const glm::vec3 base = to - axis * headLength;
    const float spread = 0.4f * headLength;
    const glm::vec3 wings[4] = {u, -u, v, -v};
    for (const glm::vec3& wing : wings) {
        pushLine(list, to, base + wing * spread, color);
    }
}

void WorldShapes::AddCross(const glm::vec3& center, float half, const glm::vec4& color, WorldShapePass pass) {
    if (!Reserve(6)) return;
    std::vector<Vertex>& list = listFor(pass);
    pushLine(list, center - glm::vec3(half, 0.0f, 0.0f), center + glm::vec3(half, 0.0f, 0.0f), color);
    pushLine(list, center - glm::vec3(0.0f, half, 0.0f), center + glm::vec3(0.0f, half, 0.0f), color);
    pushLine(list, center - glm::vec3(0.0f, 0.0f, half), center + glm::vec3(0.0f, 0.0f, half), color);
}

void WorldShapes::Append(const WorldShapes& other) {
    if (&other == this) return;

    // Each list on its own: all of it or none, and judged against what the OTHER list has taken by then.
    const auto take = [this](const std::vector<Vertex>& from, std::vector<Vertex>& into) {
        if (from.empty()) return;
        if (!Reserve(from.size())) return;
        into.insert(into.end(), from.begin(), from.end());
    };
    take(other.m_vertices, m_vertices);
    take(other.m_overlay, m_overlay);

    // What the source could not hold is not in this picture either.
    m_dropped += other.m_dropped;
}

} // namespace Supersonic

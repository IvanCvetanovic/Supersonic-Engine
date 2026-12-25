#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

namespace Supersonic {

// CURVES FOR GAMEPLAY (HU8): a polyline, a Catmull-Rom, a cubic Bezier or a Hermite curve, measured by arc length.
//
// Pure values, no registry. A SplinePath is BUILT from a list of control points and then read: where is the point a
// distance s along it, which way does it head there, which point of it is nearest.
//
// DETERMINISM. Every operation is + - * / sqrt (and std::fmod in the callers, which IEEE 754 defines exactly), with no
// adaptive step: a curved segment is measured by exactly kSplineSubdivisions chords, a polyline segment by one. So the
// same points give the same table on every conforming compiler and thread, and a follower that walks it replays.
//
// THE POINT LAYOUT (`points` is one flat list; anything past the last whole segment is ignored):
//   Polyline, CatmullRom  the points are on the curve. Open: n - 1 segments; closed: n (the last returns to the first).
//                         Catmull-Rom is the uniform one; an open end uses the reflected neighbour 2 p0 - p1.
//   Bezier                anchor, control, control, anchor, ...  Open wants 3k + 1 points; closed 3k, the last segment
//                         ending on the first anchor.
//   Hermite               point, tangent, point, tangent, ...  A tangent is a vector relative to its point.
enum class SplineType : uint8_t { Polyline = 0, CatmullRom = 1, Bezier = 2, Hermite = 3 };

// Chords per curved segment. Fixed, so that nothing about a result depends on a tolerance.
inline constexpr int kSplineSubdivisions = 32;

// What Build and the codec accept: a list longer than this is refused (Build) or truncated with a warning (a file).
inline constexpr size_t kMaxSplinePoints = 4096;

class SplinePath {
public:
    struct Closest {
        glm::vec3 point{0.0f};      // on the curve
        float distance{0.0f};       // along the path, from its start
        float squaredDistance{0.0f};   // from the point asked about
    };

    SplinePath() = default;

    // Empty when there is no point, more than kMaxSplinePoints, a coordinate that is not finite, or a length that is not
    // finite. Points that form no whole segment (one point, a Bezier of three) are a path of length 0 at the first.
    static SplinePath Build(SplineType type, bool closed, const std::vector<glm::vec3>& points);

    bool Empty() const { return m_samples.empty(); }
    size_t Segments() const { return m_segments.size(); }
    // Closed AND with something to close: a single point is not a loop.
    bool Closed() const { return m_closed && !m_segments.empty(); }
    float Length() const;

    // t over the SEGMENTS (0 is the start, 1 the end, each segment an equal share), clamped. Not a distance.
    glm::vec3 Sample(float t) const;
    // The point a distance s along the path, clamped to [0, Length()]; {0, 0, 0} for an empty path.
    glm::vec3 SampleByDistance(float s) const;
    // The unit direction of travel there; {0, 0, 0} only when the path has no length.
    glm::vec3 Tangent(float t) const;
    glm::vec3 TangentByDistance(float s) const;
    // The nearest point of the path (the nearest of its chords, then the curve at that parameter; the first on a tie).
    Closest ClosestPoint(const glm::vec3& p) const;

    // The points the arc length is measured over, for drawing: Segments() * chords-per-segment + 1 of them.
    const std::vector<glm::vec3>& Samples() const { return m_samples; }

private:
    struct Segment {
        glm::vec3 b0{0.0f}, b1{0.0f}, b2{0.0f}, b3{0.0f};
    };

    glm::vec3 evaluate(size_t segment, float u) const;
    glm::vec3 derivative(size_t segment, float u) const;
    // The chord that holds distance s: its end sample (1..count-1) and how far into it, both only for a chord of some
    // length. False when the path has no length.
    bool locate(double s, size_t& chordEnd, float& fraction) const;
    // The unit direction at (chordEnd, fraction), falling back to the chord.
    glm::vec3 direction(size_t chordEnd, float fraction) const;

    bool m_closed{false};
    bool m_straight{false};   // a polyline: a segment is a line, b0 to b3
    int m_chords{1};          // per segment
    std::vector<Segment> m_segments;
    std::vector<glm::vec3> m_samples;
    std::vector<double> m_lengths;   // cumulative, from 0; the same size as m_samples
};

} // namespace Supersonic

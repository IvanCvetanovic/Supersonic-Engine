#include "core/Spline.hpp"

#include <algorithm>
#include <cmath>

namespace Supersonic {
namespace {

bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// (1 - u) a + u b, so that both ends come out exactly as they went in.
glm::vec3 mix(const glm::vec3& a, const glm::vec3& b, float u) { return (1.0f - u) * a + u * b; }

// In double: a chord of huge coordinates must not overflow before the square root, and the accumulated length keeps its precision.
double chord(const glm::vec3& a, const glm::vec3& b) {
    const double x = static_cast<double>(b.x) - static_cast<double>(a.x);
    const double y = static_cast<double>(b.y) - static_cast<double>(a.y);
    const double z = static_cast<double>(b.z) - static_cast<double>(a.z);
    return std::sqrt(x * x + y * y + z * z);
}

// The unit vector of (x, y, z), or zero when it has no length.
glm::vec3 unit(double x, double y, double z) {
    const double length = std::sqrt(x * x + y * y + z * z);
    if (!(length > 0.0) || !std::isfinite(length)) return glm::vec3(0.0f);
    return glm::vec3(static_cast<float>(x / length), static_cast<float>(y / length), static_cast<float>(z / length));
}

} // namespace

SplinePath SplinePath::Build(SplineType type, bool closed, const std::vector<glm::vec3>& points) {
    SplinePath path;
    const size_t n = points.size();
    if (n == 0 || n > kMaxSplinePoints) return path;
    for (const glm::vec3& p : points) {
        if (!finite(p)) return path;
    }

    path.m_closed = closed;
    path.m_straight = type == SplineType::Polyline;
    path.m_chords = path.m_straight ? 1 : kSplineSubdivisions;

    switch (type) {
    case SplineType::Polyline:
        if (n >= 2) {
            const size_t count = closed ? n : n - 1;
            for (size_t i = 0; i < count; ++i) {
                const glm::vec3& a = points[i];
                const glm::vec3& b = points[(i + 1) % n];
                path.m_segments.push_back({a, a, b, b});
            }
        }
        break;
    case SplineType::CatmullRom:
        if (n >= 2) {
            const size_t count = closed ? n : n - 1;
            const long long size = static_cast<long long>(n);
            const auto at = [&](long long i) {
                if (closed) return points[static_cast<size_t>(((i % size) + size) % size)];
                if (i < 0) return points[0] * 2.0f - points[1];
                if (i >= size) return points[n - 1] * 2.0f - points[n - 2];
                return points[static_cast<size_t>(i)];
            };
            for (size_t i = 0; i < count; ++i) {
                const long long k = static_cast<long long>(i);
                const glm::vec3 p0 = at(k - 1), p1 = at(k), p2 = at(k + 1), p3 = at(k + 2);
                path.m_segments.push_back({p1, p1 + (p2 - p0) / 6.0f, p2 - (p3 - p1) / 6.0f, p2});
            }
        }
        break;
    case SplineType::Bezier: {
        const size_t count = closed ? n / 3 : (n - 1) / 3;
        for (size_t i = 0; i < count; ++i) {
            size_t end = 3 * i + 3;
            if (closed) end %= 3 * count;
            path.m_segments.push_back({points[3 * i], points[3 * i + 1], points[3 * i + 2], points[end]});
        }
        break;
    }
    case SplineType::Hermite: {
        const size_t knots = n / 2;
        if (knots >= 2) {
            const size_t count = closed ? knots : knots - 1;
            for (size_t i = 0; i < count; ++i) {
                const size_t j = (i + 1) % knots;
                const glm::vec3& p0 = points[2 * i];
                const glm::vec3& t0 = points[2 * i + 1];
                const glm::vec3& p1 = points[2 * j];
                const glm::vec3& t1 = points[2 * j + 1];
                path.m_segments.push_back({p0, p0 + t0 / 3.0f, p1 - t1 / 3.0f, p1});
            }
        }
        break;
    }
    }

    if (path.m_segments.empty()) {
        path.m_samples.push_back(points[0]);
        path.m_lengths.push_back(0.0);
        return path;
    }

    const size_t chords = static_cast<size_t>(path.m_chords);
    path.m_samples.reserve(path.m_segments.size() * chords + 1);
    path.m_lengths.reserve(path.m_segments.size() * chords + 1);
    path.m_samples.push_back(path.evaluate(0, 0.0f));
    path.m_lengths.push_back(0.0);
    double total = 0.0;
    for (size_t s = 0; s < path.m_segments.size(); ++s) {
        for (size_t j = 1; j <= chords; ++j) {
            const glm::vec3 point = path.evaluate(s, static_cast<float>(j) / static_cast<float>(chords));
            total += chord(path.m_samples.back(), point);
            path.m_samples.push_back(point);
            path.m_lengths.push_back(total);
        }
    }
    if (!std::isfinite(static_cast<float>(total))) return SplinePath{};
    return path;
}

float SplinePath::Length() const { return m_lengths.empty() ? 0.0f : static_cast<float>(m_lengths.back()); }

glm::vec3 SplinePath::evaluate(size_t segment, float u) const {
    const Segment& s = m_segments[segment];
    if (m_straight) return mix(s.b0, s.b3, u);
    const glm::vec3 q0 = mix(s.b0, s.b1, u), q1 = mix(s.b1, s.b2, u), q2 = mix(s.b2, s.b3, u);
    return mix(mix(q0, q1, u), mix(q1, q2, u), u);
}

glm::vec3 SplinePath::derivative(size_t segment, float u) const {
    const Segment& s = m_segments[segment];
    if (m_straight) return s.b3 - s.b0;
    const glm::vec3 d0 = s.b1 - s.b0, d1 = s.b2 - s.b1, d2 = s.b3 - s.b2;
    return mix(mix(d0, d1, u), mix(d1, d2, u), u) * 3.0f;
}

bool SplinePath::locate(double s, size_t& chordEnd, float& fraction) const {
    if (m_lengths.empty()) return false;
    const double total = m_lengths.back();
    if (!(total > 0.0)) return false;
    // The ends choose the first and the last chord of some length; in between, the chord s is inside, which has one by construction.
    if (!(s > 0.0)) {
        chordEnd = static_cast<size_t>(std::upper_bound(m_lengths.begin(), m_lengths.end(), 0.0) - m_lengths.begin());
        fraction = 0.0f;
    } else if (s >= total) {
        chordEnd = static_cast<size_t>(std::lower_bound(m_lengths.begin(), m_lengths.end(), total) - m_lengths.begin());
        fraction = 1.0f;
    } else {
        chordEnd = static_cast<size_t>(std::upper_bound(m_lengths.begin(), m_lengths.end(), s) - m_lengths.begin());
        fraction = static_cast<float>((s - m_lengths[chordEnd - 1]) / (m_lengths[chordEnd] - m_lengths[chordEnd - 1]));
    }
    return true;
}

namespace {

// Which segment chord `chordEnd` belongs to and the parameter `fraction` of the way along it.
void parameterOf(size_t chordEnd, float fraction, int chords, size_t& segment, float& u) {
    const size_t index = chordEnd - 1;
    const size_t per = static_cast<size_t>(chords);
    segment = index / per;
    u = (static_cast<float>(index % per) + fraction) / static_cast<float>(chords);
}

} // namespace

glm::vec3 SplinePath::direction(size_t chordEnd, float fraction) const {
    size_t segment = 0;
    float u = 0.0f;
    parameterOf(chordEnd, fraction, m_chords, segment, u);
    const glm::vec3 d = derivative(segment, u);
    const glm::vec3 out = unit(d.x, d.y, d.z);
    if (out != glm::vec3(0.0f)) return out;
    // A cusp, or a Hermite end with no tangent: the chord it lies on says which way it goes.
    const glm::vec3& a = m_samples[chordEnd - 1];
    const glm::vec3& b = m_samples[chordEnd];
    return unit(static_cast<double>(b.x) - a.x, static_cast<double>(b.y) - a.y, static_cast<double>(b.z) - a.z);
}

glm::vec3 SplinePath::SampleByDistance(float s) const {
    if (m_samples.empty()) return glm::vec3(0.0f);
    if (!(s > 0.0f) || m_segments.empty()) return m_samples.front();
    if (s >= Length() || static_cast<double>(s) >= m_lengths.back()) return m_samples.back();
    size_t chordEnd = 0;
    float fraction = 0.0f;
    if (!locate(s, chordEnd, fraction)) return m_samples.front();
    size_t segment = 0;
    float u = 0.0f;
    parameterOf(chordEnd, fraction, m_chords, segment, u);
    return evaluate(segment, u);
}

glm::vec3 SplinePath::TangentByDistance(float s) const {
    size_t chordEnd = 0;
    float fraction = 0.0f;
    if (!locate(s, chordEnd, fraction)) return glm::vec3(0.0f);
    return direction(chordEnd, fraction);
}

glm::vec3 SplinePath::Sample(float t) const {
    if (m_samples.empty()) return glm::vec3(0.0f);
    if (!(t > 0.0f) || m_segments.empty()) return m_samples.front();
    if (t >= 1.0f) return m_samples.back();
    const float at = t * static_cast<float>(m_segments.size());
    const size_t segment = std::min(static_cast<size_t>(at), m_segments.size() - 1);
    return evaluate(segment, at - static_cast<float>(segment));
}

glm::vec3 SplinePath::Tangent(float t) const {
    if (m_segments.empty() || !(m_lengths.back() > 0.0)) return glm::vec3(0.0f);
    const float clamped = !(t > 0.0f) ? 0.0f : (t >= 1.0f ? 1.0f : t);
    const float at = clamped * static_cast<float>(m_segments.size());
    const size_t segment = std::min(static_cast<size_t>(at), m_segments.size() - 1);
    const float u = at - static_cast<float>(segment);
    const glm::vec3 d = derivative(segment, u);
    const glm::vec3 out = unit(d.x, d.y, d.z);
    if (out != glm::vec3(0.0f)) return out;
    // The same fallback, by the distance of that parameter.
    const float inChord = u * static_cast<float>(m_chords);
    const size_t j = std::min(static_cast<size_t>(inChord), static_cast<size_t>(m_chords) - 1);
    const size_t index = segment * static_cast<size_t>(m_chords) + j;
    const double along = m_lengths[index] + static_cast<double>(inChord - static_cast<float>(j)) * (m_lengths[index + 1] - m_lengths[index]);
    size_t chordEnd = 0;
    float fraction = 0.0f;
    if (!locate(along, chordEnd, fraction)) return glm::vec3(0.0f);
    return direction(chordEnd, fraction);
}

SplinePath::Closest SplinePath::ClosestPoint(const glm::vec3& p) const {
    Closest out;
    if (m_samples.empty()) return out;
    out.point = m_samples.front();
    if (!finite(p)) return out;
    const auto squared = [&p](const glm::vec3& q) {
        const double x = static_cast<double>(q.x) - p.x, y = static_cast<double>(q.y) - p.y, z = static_cast<double>(q.z) - p.z;
        return x * x + y * y + z * z;
    };
    size_t bestChord = 0;
    float bestFraction = 0.0f;
    double best = 0.0;
    for (size_t i = 1; i < m_samples.size(); ++i) {
        const glm::vec3& a = m_samples[i - 1];
        const glm::vec3& b = m_samples[i];
        const double ex = static_cast<double>(b.x) - a.x, ey = static_cast<double>(b.y) - a.y, ez = static_cast<double>(b.z) - a.z;
        const double length = ex * ex + ey * ey + ez * ez;
        if (!(length > 0.0)) continue;
        double f = ((static_cast<double>(p.x) - a.x) * ex + (static_cast<double>(p.y) - a.y) * ey + (static_cast<double>(p.z) - a.z) * ez) / length;
        f = f < 0.0 ? 0.0 : (f > 1.0 ? 1.0 : f);
        const double dx = a.x + f * ex - p.x, dy = a.y + f * ey - p.y, dz = a.z + f * ez - p.z;
        const double distance = dx * dx + dy * dy + dz * dz;
        if (bestChord != 0 && !(distance < best)) continue;   // the first chord wins a tie
        best = distance;
        bestChord = i;
        bestFraction = static_cast<float>(f);
    }
    if (bestChord == 0) {
        out.squaredDistance = static_cast<float>(squared(out.point));
        return out;
    }
    size_t segment = 0;
    float u = 0.0f;
    parameterOf(bestChord, bestFraction, m_chords, segment, u);
    out.point = evaluate(segment, u);
    out.distance = static_cast<float>(m_lengths[bestChord - 1] + static_cast<double>(bestFraction) * (m_lengths[bestChord] - m_lengths[bestChord - 1]));
    out.squaredDistance = static_cast<float>(squared(out.point));
    return out;
}

} // namespace Supersonic

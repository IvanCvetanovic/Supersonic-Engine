#include "core/Easing.hpp"

#include "core/DetMath.hpp"

#include <cmath>

namespace Supersonic::Easing {

namespace {

// Written so that tools/easing_ref.py can say it again line for line: every expression is a double with the
// association it is written in (contraction is off for the whole engine), every transcendental is a DetMath call
// that takes and gives a float, and nothing here is a libm function. Do not "simplify" an expression without
// changing the transcription: a different association is a different last bit.
constexpr double kPi = 3.141592653589793;
constexpr double kHalfPi = 1.5707963267948966;
constexpr double kBackC1 = 1.70158;
constexpr double kBackC2 = kBackC1 * 1.525;
constexpr double kBackC3 = kBackC1 + 1.0;
constexpr double kElasticC4 = (2.0 * kPi) / 3.0;
constexpr double kElasticC5 = (2.0 * kPi) / 4.5;
constexpr double kBounceN1 = 7.5625;
constexpr double kBounceD1 = 2.75;

double dsin(double angle) { return static_cast<double>(DetMath::sin(static_cast<float>(angle))); }
double dcos(double angle) { return static_cast<double>(DetMath::cos(static_cast<float>(angle))); }
// 2^e, with the exponent rounded to a float first, as DetMath::pow takes it.
double pow2(double e) { return static_cast<double>(DetMath::pow(2.0f, static_cast<float>(e))); }

// x^n for n in 2..5 by repeated multiplication, left to right.
double power(double x, int n) {
    double r = x;
    for (int i = 1; i < n; ++i) r = r * x;
    return r;
}

double outBounce(double t) {
    if (t < 1.0 / kBounceD1) return kBounceN1 * t * t;
    if (t < 2.0 / kBounceD1) {
        t -= 1.5 / kBounceD1;
        return kBounceN1 * t * t + 0.75;
    }
    if (t < 2.5 / kBounceD1) {
        t -= 2.25 / kBounceD1;
        return kBounceN1 * t * t + 0.9375;
    }
    t -= 2.625 / kBounceD1;
    return kBounceN1 * t * t + 0.984375;
}

// t is strictly inside (0, 1) here.
double curve(uint32_t kind, double t) {
    if (kind == kLinear || kind >= kCount) return t;
    const uint32_t family = (kind - 1u) / 3u;
    const uint32_t mode = (kind - 1u) % 3u;
    switch (family) {
    case Quad:
    case Cubic:
    case Quart:
    case Quint: {
        const int n = static_cast<int>(family) + 2;
        const double scale = n == 2 ? 2.0 : n == 3 ? 4.0 : n == 4 ? 8.0 : 16.0;
        if (mode == In) return power(t, n);
        if (mode == Out) return 1.0 - power(1.0 - t, n);
        return t < 0.5 ? scale * power(t, n) : 1.0 - power(-2.0 * t + 2.0, n) / 2.0;
    }
    case Sine:
        if (mode == In) return 1.0 - dcos(t * kHalfPi);
        if (mode == Out) return dsin(t * kHalfPi);
        return -(dcos(kPi * t) - 1.0) / 2.0;
    case Expo:
        if (mode == In) return pow2(10.0 * t - 10.0);
        if (mode == Out) return 1.0 - pow2(-10.0 * t);
        return t < 0.5 ? pow2(20.0 * t - 10.0) / 2.0 : (2.0 - pow2(-20.0 * t + 10.0)) / 2.0;
    case Circ:
        if (mode == In) return 1.0 - std::sqrt(1.0 - t * t);
        if (mode == Out) return std::sqrt(1.0 - (t - 1.0) * (t - 1.0));
        return t < 0.5 ? (1.0 - std::sqrt(1.0 - (2.0 * t) * (2.0 * t))) / 2.0
                       : (std::sqrt(1.0 - (-2.0 * t + 2.0) * (-2.0 * t + 2.0)) + 1.0) / 2.0;
    case Back:
        if (mode == In) return kBackC3 * t * t * t - kBackC1 * t * t;
        if (mode == Out) return 1.0 + kBackC3 * power(t - 1.0, 3) + kBackC1 * power(t - 1.0, 2);
        return t < 0.5 ? (power(2.0 * t, 2) * ((kBackC2 + 1.0) * (2.0 * t) - kBackC2)) / 2.0
                       : (power(2.0 * t - 2.0, 2) * ((kBackC2 + 1.0) * (t * 2.0 - 2.0) + kBackC2) + 2.0) / 2.0;
    case Elastic:
        if (mode == In) return -pow2(10.0 * t - 10.0) * dsin((10.0 * t - 10.75) * kElasticC4);
        if (mode == Out) return pow2(-10.0 * t) * dsin((10.0 * t - 0.75) * kElasticC4) + 1.0;
        return t < 0.5 ? -(pow2(20.0 * t - 10.0) * dsin((20.0 * t - 11.125) * kElasticC5)) / 2.0
                       : (pow2(-20.0 * t + 10.0) * dsin((20.0 * t - 11.125) * kElasticC5)) / 2.0 + 1.0;
    default: // Bounce
        if (mode == In) return 1.0 - outBounce(1.0 - t);
        if (mode == Out) return outBounce(t);
        return t < 0.5 ? (1.0 - outBounce(1.0 - 2.0 * t)) / 2.0 : (1.0 + outBounce(2.0 * t - 1.0)) / 2.0;
    }
}

} // namespace

float Evaluate(uint32_t kind, float t) {
    if (!(t > 0.0f)) return 0.0f; // also a NaN
    if (t >= 1.0f) return 1.0f;
    return static_cast<float>(curve(kind, static_cast<double>(t)));
}

const char* Name(uint32_t kind) {
    static const char* const kNames[kCount] = {
        "Linear",
        "InQuad",    "OutQuad",    "InOutQuad",    "InCubic",   "OutCubic",   "InOutCubic",
        "InQuart",   "OutQuart",   "InOutQuart",   "InQuint",   "OutQuint",   "InOutQuint",
        "InSine",    "OutSine",    "InOutSine",    "InExpo",    "OutExpo",    "InOutExpo",
        "InCirc",    "OutCirc",    "InOutCirc",    "InBack",    "OutBack",    "InOutBack",
        "InElastic", "OutElastic", "InOutElastic", "InBounce",  "OutBounce",  "InOutBounce",
    };
    return kind < kCount ? kNames[kind] : "Unknown";
}

} // namespace Supersonic::Easing

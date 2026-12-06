#include "core/PhysicsSettings.hpp"

#include <algorithm>
#include <cmath>

namespace Supersonic {

namespace {

// A finite float, or the fallback for a NaN or an infinity. std::isfinite is a classification, not libm maths: it reads the exponent bits.
float finiteOr(float value, float fallback) { return std::isfinite(value) ? value : fallback; }

// A float that is not below zero: a negative is +0 and so is a -0 (the state hash reads bits, and -0 is not +0 there).
float nonNegative(float value, float fallback) {
    const float finite = finiteOr(value, fallback);
    return finite > 0.0f ? finite : 0.0f;
}

// 0 to 1, with the same +0 for a -0.
float fraction(float value, float fallback) {
    const float finite = finiteOr(value, fallback);
    return finite > 0.0f ? (finite < 1.0f ? finite : 1.0f) : 0.0f;
}

// The solver's step rate: 15 to 480 Hz, and 60 where it is not a number.
float rate(float hz) { return std::clamp(finiteOr(hz, 60.0f), 15.0f, 480.0f); }

} // namespace

// Defined here and not in the header so that the solver, the scene writer, the hash and the Inspector each read ONE copy of the rules, and so that a
// change to a rule is one translation unit's rebuild.
SolverSettings SolverSettings::Sanitised() const {
    const SolverSettings defaults;
    SolverSettings safe = *this;
    safe.velocityIterations = std::clamp(velocityIterations, 1, 64);
    safe.jointIterations = std::clamp(jointIterations, 1, 64);
    safe.slop = nonNegative(slop, defaults.slop);
    safe.correction = fraction(correction, defaults.correction);
    safe.restVelocity = nonNegative(restVelocity, defaults.restVelocity);
    safe.bounceBurial = nonNegative(bounceBurial, defaults.bounceBurial);
    safe.sleepLinearVelocity = nonNegative(sleepLinearVelocity, defaults.sleepLinearVelocity);
    safe.sleepAngularVelocity = nonNegative(sleepAngularVelocity, defaults.sleepAngularVelocity);
    safe.sleepTime = nonNegative(sleepTime, defaults.sleepTime);
    safe.sleepWakeDistance = nonNegative(sleepWakeDistance, defaults.sleepWakeDistance);
    safe.defaultFriction = nonNegative(defaultFriction, defaults.defaultFriction);
    safe.defaultRestitution = nonNegative(defaultRestitution, defaults.defaultRestitution);
    safe.stepHz = rate(stepHz);
    return safe;
}

bool SolverSettings::IsDefault() const { return *this == SolverSettings{}; }

SolverSettings::Substep SolverSettings::Substeps(float gameTick) const {
    constexpr float kFallbackTick = 1.0f / 60.0f;
    const float tick = (std::isfinite(gameTick) && gameTick > 0.0f) ? gameTick : kFallbackTick;
    const float ratio = std::clamp(tick / (1.0f / rate(stepHz)), 1.0f, 1024.0f);
    const int count = static_cast<int>(std::lround(ratio));
    return {count, tick / static_cast<float>(count)};
}

uint32_t PhysicsSettings::LayerMask(std::string_view name) const {
    if (name.empty()) return 0;
    const size_t layers = std::min<size_t>(layerNames.size(), 32);
    for (size_t bit = 0; bit < layers; ++bit) {
        if (layerNames[bit] == name) return 1u << bit;
    }
    return 0;
}

std::string_view PhysicsSettings::LayerName(int bit) const {
    if (bit < 0 || bit >= 32 || static_cast<size_t>(bit) >= layerNames.size()) return {};
    return layerNames[static_cast<size_t>(bit)];
}

} // namespace Supersonic

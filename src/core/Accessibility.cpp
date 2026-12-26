#include "core/Accessibility.hpp"

#include <algorithm>
#include <cmath>

namespace Supersonic::Accessibility {

namespace {

float held(float value, float low, float high, float otherwise) { return std::isfinite(value) ? std::clamp(value, low, high) : otherwise; }

} // namespace

AccessibilitySettings Of(const entt::registry& registry) {
    const auto* stored = registry.ctx().find<AccessibilitySettings>();
    if (stored == nullptr) return {};
    const AccessibilitySettings defaults;
    AccessibilitySettings out = *stored;
    out.textScale = held(out.textScale, kMinTextScale, kMaxTextScale, defaults.textScale);
    out.flashLimit = held(out.flashLimit, 0.0f, 1.0f, defaults.flashLimit);
    out.captionSize = held(out.captionSize, kMinCaptionSize, kMaxCaptionSize, defaults.captionSize);
    out.captionBacking = held(out.captionBacking, 0.0f, 1.0f, defaults.captionBacking);
    return out;
}

float TextScale(const entt::registry& registry) { return Of(registry).textScale; }
bool ReduceMotion(const entt::registry& registry) { return Of(registry).reduceMotion; }
float FlashLimit(const entt::registry& registry) { return Of(registry).flashLimit; }

glm::mat3 ColourFilterMatrix(ColourVision mode, bool daltonise) {
    // Written by rows, as published; glm takes columns.
    const auto rows = [](const glm::vec3& first, const glm::vec3& second, const glm::vec3& third) { return glm::transpose(glm::mat3(first, second, third)); };
    glm::mat3 seen(1.0f);    // what this viewer sees of a colour
    glm::mat3 shift(0.0f);   // where what they lose is moved to
    switch (mode) {
    case ColourVision::None:
        return glm::mat3(1.0f);
    case ColourVision::Protanopia:
        seen = rows({0.152286f, 1.052583f, -0.204868f}, {0.114503f, 0.786281f, 0.099216f}, {-0.003882f, -0.048116f, 1.051998f});
        shift = rows({0.0f, 0.0f, 0.0f}, {0.7f, 1.0f, 0.0f}, {0.7f, 0.0f, 1.0f});
        break;
    case ColourVision::Deuteranopia:
        seen = rows({0.367322f, 0.860646f, -0.227968f}, {0.280085f, 0.672501f, 0.047413f}, {-0.011820f, 0.042940f, 0.968881f});
        shift = rows({0.0f, 0.0f, 0.0f}, {0.7f, 1.0f, 0.0f}, {0.7f, 0.0f, 1.0f});
        break;
    case ColourVision::Tritanopia:
        seen = rows({1.255528f, -0.076749f, -0.178779f}, {-0.078411f, 0.930809f, 0.147602f}, {0.004733f, 0.691367f, 0.303900f});
        shift = rows({1.0f, 0.0f, 0.7f}, {0.0f, 1.0f, 0.7f}, {0.0f, 0.0f, 0.0f});
        break;
    }
    return daltonise ? glm::mat3(1.0f) + shift * (glm::mat3(1.0f) - seen) : seen;
}

} // namespace Supersonic::Accessibility

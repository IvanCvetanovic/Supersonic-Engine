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

} // namespace Supersonic::Accessibility

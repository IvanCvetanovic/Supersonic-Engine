#include "core/CameraRigOverlay.hpp"

#include <cmath>

#include "core/CameraFollow.hpp"

namespace Supersonic {

namespace CameraRigOverlay {

namespace {

float extentOrZero(float halfExtent) { return std::isfinite(halfExtent) && halfExtent > 0.0f ? halfExtent : 0.0f; }

} // namespace

Rect DeadZoneRect(const glm::vec2& camera, const glm::vec2& halfExtent) {
    const glm::vec2 half(extentOrZero(halfExtent.x), extentOrZero(halfExtent.y));
    return Rect{camera - half, camera + half};
}

bool BoundsRect(const glm::vec2& a, const glm::vec2& b, Rect& out) {
    if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y)) return false;
    out.min = glm::min(a, b);
    out.max = glm::max(a, b);
    return true;
}

Rect ViewRect(const glm::vec2& camera, float orthoHeight, float aspect) {
    // The same half extent the bounds clamp takes, so what is drawn is what the system keeps inside the bounds.
    const glm::vec2 half = CameraFollow::ViewHalfExtent(orthoHeight, aspect);
    return Rect{camera - half, camera + half};
}

bool Contains(const Rect& outer, const Rect& inner) {
    // Written so that a number that is not finite fails a comparison and so the answer is false.
    return outer.min.x <= inner.min.x && outer.min.y <= inner.min.y && inner.max.x <= outer.max.x && inner.max.y <= outer.max.y;
}

} // namespace CameraRigOverlay

} // namespace Supersonic

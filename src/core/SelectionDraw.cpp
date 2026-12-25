#include "core/SelectionDraw.hpp"

#include <cmath>

#include "core/Activation.hpp"
#include "core/Raycast.hpp"
#include "core/TransformSystem.hpp"

namespace Supersonic::SelectionDraw {

namespace {

// The rectangle's corners in screen pixels, clipped to the view, going round from the top left. False when there is nothing to draw.
bool cornersOf(const UIRect& view, const glm::vec2& a, const glm::vec2& b, std::array<glm::vec2, 4>& out) {
    if (!(view.max.x > view.min.x && view.max.y > view.min.y)) return false;
    if (!(std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(b.x) && std::isfinite(b.y))) return false;
    const glm::vec2 lo = glm::clamp(glm::min(a, b), view.min, view.max);
    const glm::vec2 hi = glm::clamp(glm::max(a, b), view.min, view.max);
    out = {glm::vec2(lo.x, lo.y), glm::vec2(hi.x, lo.y), glm::vec2(hi.x, hi.y), glm::vec2(lo.x, hi.y)};
    return true;
}

} // namespace

void Rings(WorldShapes& shapes, const entt::registry& registry, std::span<const entt::entity> entities, const SelectionRingStyle& style,
           const std::function<float(entt::entity)>& radiusOf) {
    const bool anyOff = Activation::Any(registry);
    for (const entt::entity entity : entities) {
        if (!registry.valid(entity) || !registry.all_of<TransformComponent>(entity)) continue;
        if (anyOff && !Activation::IsActive(registry, entity)) continue;
        const float radius = radiusOf ? radiusOf(entity) : style.radius;
        if (!(radius > 0.0f)) continue;
        const glm::vec3 centre = glm::vec3(TransformSystem::CurrentWorldMatrix(registry, entity)[3]) + style.up * style.lift;
        shapes.AddCircle(centre, radius, style.color, style.segments, style.up, style.pass);
    }
}

void OrderLine(WorldShapes& shapes, std::span<const glm::vec3> path, const OrderLineStyle& style) {
    if (path.size() < 2) return;
    const glm::vec3 lift = style.up * style.lift;
    for (std::size_t i = 1; i < path.size(); ++i) shapes.AddLine(path[i - 1] + lift, path[i] + lift, style.color, style.pass);
    if (style.markerRadius > 0.0f) {
        shapes.AddCircle(path.back() + lift, style.markerRadius, style.color, style.segments, style.up, style.pass);
    }
}

void Marquee(WorldShapes& shapes, const CameraComponent& camera, const UIRect& view, const glm::vec2& cornerA, const glm::vec2& cornerB,
             const glm::vec4& color) {
    std::array<glm::vec2, 4> corners{};
    if (!cornersOf(view, cornerA, cornerB, corners)) return;

    // Each corner at one depth along the camera, a tenth of the way to the far plane: depth tests are off in this pass, so the depth is
    // only there to keep the lines inside the frustum and their positions well clear of rounding.
    const float depth = camera.nearPlane + (camera.farPlane - camera.nearPlane) * 0.1f;
    std::array<glm::vec3, 4> world{};
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const Ray ray = Raycast::ScreenPointToRay(corners[i] - view.min, view.size(), camera);
        const float along = glm::dot(ray.direction, camera.front);
        if (!(along > 1e-6f)) return;
        const float t = (depth - glm::dot(ray.origin - camera.position, camera.front)) / along;
        world[i] = ray.origin + ray.direction * t;
    }
    for (std::size_t i = 0; i < world.size(); ++i) shapes.AddLine(world[i], world[(i + 1) % world.size()], color, WorldShapePass::Overlay);
}

std::array<UIShapeComponent, 4> MarqueeShapes(const entt::registry& registry, const UIRect& view, const glm::vec2& cornerA,
                                              const glm::vec2& cornerB, const MarqueeStyle& style) {
    std::array<UIShapeComponent, 4> out{};
    std::array<glm::vec2, 4> corners{};
    const bool drawn = cornersOf(view, cornerA, cornerB, corners);
    const float scale = UICanvas::ScaleOf(registry, view);
    const bool mirrored = UICanvas::FlowOf(registry).rightToLeft;
    for (std::size_t i = 0; i < out.size(); ++i) {
        UIShapeComponent& line = out[i];
        line.kind = UIShapeComponent::Kind::Line;
        line.worldSpace = false;
        line.anchor = UIAnchor::TopLeft;
        line.color = style.color;
        line.visible = drawn && scale > 0.0f;
        if (!line.visible) continue;
        line.thickness = style.thickness / scale;
        const glm::vec2 from = corners[i];
        const glm::vec2 to = corners[(i + 1) % corners.size()];
        // The HUD places a screen shape from the right edge and runs its lines leftwards under a right-to-left HUD.
        line.offset = glm::vec2(mirrored ? view.max.x - from.x : from.x - view.min.x, from.y - view.min.y) / scale;
        line.endpoint = glm::vec3((mirrored ? from.x - to.x : to.x - from.x) / scale, (to.y - from.y) / scale, 0.0f);
    }
    return out;
}

} // namespace Supersonic::SelectionDraw

#include "editor/CameraRigGizmo.hpp"

#include <algorithm>
#include <cmath>

#include "core/CameraFollow.hpp"
#include "core/CameraRigOverlay.hpp"
#include "core/ViewportInfo.hpp"
#include "editor/ColliderEdit.hpp"
#include "editor/Theme.hpp"

namespace Supersonic {

namespace CameraRigGizmo {

namespace {

ImU32 colour(const ImVec4& c, float alphaScale = 1.0f) { return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, c.w * alphaScale)); }

// One world segment, through the projection that clips at the camera and then at the viewport rectangle, as a line. A segment that is
// behind the eye or off the rectangle is not drawn, and so no vertex ever lands outside the viewport.
void line(ImDrawList* list, const glm::mat4& viewProj, const glm::vec2& pos, const glm::vec2& size, const glm::vec3& a, const glm::vec3& b,
          ImU32 lineColour, float thickness) {
    glm::vec2 from(0.0f);
    glm::vec2 to(0.0f);
    if (!ColliderEdit::ProjectSegment(viewProj, pos, size, a, b, from, to)) return;
    if (!ColliderEdit::ClipSegmentToRect(from, to, pos, pos + size)) return;
    list->AddLine(ImVec2(from.x, from.y), ImVec2(to.x, to.y), lineColour, thickness);
}

// A rectangle of the plane z = 0 (the plane a 2D game is made on). One that has no area is not drawn: a dead zone of nothing is a
// point, and a line of zero length is a dot of the line's thickness.
void rect(ImDrawList* list, const glm::mat4& viewProj, const glm::vec2& pos, const glm::vec2& size, const CameraRigOverlay::Rect& r,
          ImU32 lineColour, float thickness) {
    if (!std::isfinite(r.min.x) || !std::isfinite(r.min.y) || !std::isfinite(r.max.x) || !std::isfinite(r.max.y)) return;
    if (!(r.max.x > r.min.x) && !(r.max.y > r.min.y)) return;
    const glm::vec3 corners[4] = {glm::vec3(r.min.x, r.min.y, 0.0f), glm::vec3(r.max.x, r.min.y, 0.0f), glm::vec3(r.max.x, r.max.y, 0.0f),
                                  glm::vec3(r.min.x, r.max.y, 0.0f)};
    for (int i = 0; i < 4; ++i) line(list, viewProj, pos, size, corners[i], corners[(i + 1) % 4], lineColour, thickness);
}

} // namespace

void Draw(entt::registry& registry, entt::entity selected, const CameraComponent& viewCamera, const ImVec2& viewportPos,
          const ImVec2& viewportSize) {
    if (selected == entt::null || !registry.valid(selected)) return;
    const auto* rig = registry.try_get<CameraFollowComponent>(selected);
    const auto* camera = registry.try_get<CameraComponent>(selected);
    if (rig == nullptr || camera == nullptr) return;
    if (!std::isfinite(camera->position.x) || !std::isfinite(camera->position.y)) return;

    const glm::vec2 pos(viewportPos.x, viewportPos.y);
    const glm::vec2 size(viewportSize.x, viewportSize.y);
    const glm::mat4 viewProj = viewCamera.getProjectionMatrix() * viewCamera.getViewMatrix();
    const float ui = std::clamp(ImGui::GetFontSize() / 15.0f, 1.0f, 3.0f);
    const glm::vec2 centre(camera->position.x, camera->position.y);

    ImDrawList* list = ImGui::GetWindowDrawList();
    list->PushClipRect(viewportPos, ImVec2(viewportPos.x + viewportSize.x, viewportPos.y + viewportSize.y), true);

    // What the camera covers now, at the shape the tick reads it at: the viewport's (core/ViewportInfo.hpp), and the camera's own
    // aspect when nothing was published.
    float aspect = camera->aspect;
    if (const auto* viewport = registry.ctx().find<ViewportInfo>()) {
        const glm::vec2 shape = viewport->Size();
        if (std::isfinite(shape.x) && std::isfinite(shape.y) && shape.x > 0.0f && shape.y > 0.0f) aspect = shape.x / shape.y;
    }
    rect(list, viewProj, pos, size, CameraRigOverlay::ViewRect(centre, camera->orthoHeight, aspect), colour(Brand::Text, 0.55f), 1.0f * ui);

    // The bounds the view stays inside.
    CameraRigOverlay::Rect bounds;
    if (rig->useBounds && CameraRigOverlay::BoundsRect(rig->boundsMin, rig->boundsMax, bounds)) {
        rect(list, viewProj, pos, size, bounds, colour(Brand::Warn), 1.5f * ui);
    }

    // The dead zone where the system keeps it: about the camera WITHOUT its look-ahead (the target of a camera that has settled stands on this box's edge). About the
    // camera's position itself it sat the look-ahead off in Play.
    rect(list, viewProj, pos, size, CameraRigOverlay::DeadZoneRect(CameraRigOverlay::DeadZoneCentre(centre, rig->lookAheadValue), rig->deadZone), colour(Brand::Amber), 1.5f * ui);

    // The target, with the offset the camera aims at it by: a cross where the picture is headed, and a line to it from the camera.
    glm::vec3 targetPosition(0.0f);
    const entt::entity target = rig->target.Resolve(registry);
    if (target != entt::null && CameraFollowSystem::WorldPosition(registry, target, targetPosition) && std::isfinite(targetPosition.x) &&
        std::isfinite(targetPosition.y) && std::isfinite(rig->offset.x) && std::isfinite(rig->offset.y)) {
        const glm::vec3 goal(targetPosition.x + rig->offset.x, targetPosition.y + rig->offset.y, 0.0f);
        constexpr float kArm = 0.25f;   // world units
        const ImU32 goodColour = colour(Brand::Good);
        line(list, viewProj, pos, size, goal - glm::vec3(kArm, 0.0f, 0.0f), goal + glm::vec3(kArm, 0.0f, 0.0f), goodColour, 1.5f * ui);
        line(list, viewProj, pos, size, goal - glm::vec3(0.0f, kArm, 0.0f), goal + glm::vec3(0.0f, kArm, 0.0f), goodColour, 1.5f * ui);
        line(list, viewProj, pos, size, glm::vec3(centre.x, centre.y, 0.0f), goal, colour(Brand::Good, 0.35f), 1.0f * ui);
    }

    list->PopClipRect();
}

} // namespace CameraRigGizmo

} // namespace Supersonic

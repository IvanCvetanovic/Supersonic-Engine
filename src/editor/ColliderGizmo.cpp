#include "editor/ColliderGizmo.hpp"

#include <algorithm>

#include "core/Activation.hpp"
#include "core/Raycast.hpp"
#include "editor/Theme.hpp"

namespace Supersonic {

namespace {

using ColliderEdit::Handle;
using ColliderEdit::Kind;
using ColliderEdit::Segment;

ImU32 colour(const ImVec4& c, float alphaScale = 1.0f) { return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, c.w * alphaScale)); }

glm::vec2 toGlm(const ImVec2& v) { return glm::vec2(v.x, v.y); }

// Every segment, through the projection that clips at the camera, then at the viewport rectangle, as lines of one colour. A segment that
// is wholly behind the eye or wholly outside the rectangle is not drawn.
void drawSegments(ImDrawList* list, const std::vector<Segment>& segments, const glm::mat4& viewProj, const glm::vec2& pos,
                  const glm::vec2& size, float minW, ImU32 lineColour, float thickness) {
    for (const Segment& segment : segments) {
        glm::vec2 a(0.0f);
        glm::vec2 b(0.0f);
        if (!ColliderEdit::ProjectSegment(viewProj, pos, size, segment.a, segment.b, a, b, minW)) continue;
        if (!ColliderEdit::ClipSegmentToRect(a, b, pos, pos + size)) continue;
        list->AddLine(ImVec2(a.x, a.y), ImVec2(b.x, b.y), lineColour, thickness);
    }
}

} // namespace

void ColliderGizmo::Cancel() {
    m_dragging = false;
    m_drag = ColliderEdit::DragState{};
    m_dragEntity = entt::null;
}

void ColliderGizmo::Draw(entt::registry& registry, entt::entity selected, const CameraComponent& camera, const ImVec2& viewportPos,
                         const ImVec2& viewportSize, bool editing, bool viewportHovered) {
    m_hovered = -1;
    m_handles.clear();

    const Kind effective = ColliderEdit::Effective(registry, selected);
    const bool placed = effective != Kind::None && registry.all_of<WorldTransformComponent>(selected);
    if (!placed || !(viewportSize.x >= 1.0f) || !(viewportSize.y >= 1.0f)) {
        Cancel();
        return;
    }
    // A drag belongs to the entity it began on, and to the edit mode: a selection that moved on, or a Play that started, ends it.
    if (m_dragging && (selected != m_dragEntity || !editing)) Cancel();

    const glm::vec2 pos = toGlm(viewportPos);
    const glm::vec2 size = toGlm(viewportSize);
    const glm::mat4 viewProj = camera.getProjectionMatrix() * camera.getViewMatrix();
    // A perspective camera draws nothing nearer than its near plane, so neither does the outline.
    const float minW = camera.isOrthographic() ? ColliderEdit::kMinW : std::max(ColliderEdit::kMinW, camera.nearPlane);
    const float ui = std::clamp(ImGui::GetFontSize() / 15.0f, 1.0f, 3.0f);

    ImDrawList* list = ImGui::GetWindowDrawList();
    list->PushClipRect(viewportPos, ImVec2(viewportPos.x + viewportSize.x, viewportPos.y + viewportSize.y), true);

    // ---- The mouse first, so that what is drawn is the collider as this frame's drag leaves it ----

    std::vector<Handle> handles;
    if (editing && ColliderEdit::Editable(effective)) {
        const ImGuiIO& io = ImGui::GetIO();
        const glm::vec2 mouse = toGlm(io.MousePos);
        const bool twoD = camera.isOrthographic();
        handles = ColliderEdit::HandlesFor(registry, selected, camera, twoD);
        const Ray ray = Raycast::ScreenPointToRay(mouse - pos, size, camera);

        if (m_dragging) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                if (ColliderEdit::ApplyDrag(registry, selected, m_drag, ray, io.KeyCtrl ? kCtrlSnap : 0.0f)) {
                    handles = ColliderEdit::HandlesFor(registry, selected, camera, twoD);
                }
            } else {
                m_dragging = false;
                m_drag = ColliderEdit::DragState{};
                m_dragEntity = entt::null;
            }
        }
        // Not "else": the frame a drag ends on is also a frame the pointer may be over a handle, and the tool owns the pointer then.
        if (!m_dragging && viewportHovered && !ImGui::IsAnyItemActive()) {
            const int index = ColliderEdit::NearestHandle(handles, viewProj, pos, size, mouse, kHitRadiusPixels * ui);
            if (index >= 0) {
                m_hovered = index;
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    const ColliderEdit::DragState state = ColliderEdit::BeginDrag(registry, selected, handles[static_cast<size_t>(index)], ray);
                    if (state.valid) {
                        m_dragging = true;
                        m_drag = state;
                        m_dragEntity = selected;
                    }
                }
            }
        }
        if (m_dragging) {
            // The handle being dragged is the lit one, wherever the mouse is.
            m_hovered = -1;
            for (size_t i = 0; i < handles.size(); ++i) {
                if (ColliderEdit::SameHandle(handles[i], m_drag.handle)) m_hovered = static_cast<int>(i);
            }
        }
    } else if (m_dragging) {
        // Play, or a collider with no handles (a hull, a heightfield): the outline below and nothing to grab.
        Cancel();
    }

    // ---- The outline: no depth test (it is the draw list, over the finished picture), so a trigger inside a mesh is seen ----

    // Brand::Good for a solid collider, Warn for a trigger, TextDim for a collider that is switched off (card S5).
    const bool switchedOff = !Activation::IsActive(registry, selected);
    const ImVec4 outlineColour = switchedOff ? Brand::TextDim
                                             : (ColliderGeometry::IsTrigger(registry, selected, effective) ? Brand::Warn : Brand::Good);
    std::vector<Segment> segments;
    for (const Kind shadowed : ColliderEdit::Shadowed(registry, selected)) {
        // The solver ignores a collider the entity has a stronger one over: shown dim, because it is there and does nothing.
        if (!ColliderEdit::Editable(shadowed)) continue;
        segments.clear();
        if (ColliderEdit::Outline(registry, selected, shadowed, segments)) {
            const ImVec4 shadowedColour = ColliderGeometry::IsTrigger(registry, selected, shadowed) ? Brand::Warn : Brand::Good;
            drawSegments(list, segments, viewProj, pos, size, minW, colour(shadowedColour, 0.30f), 1.0f * ui);
        }
    }
    segments.clear();
    if (ColliderEdit::Outline(registry, selected, effective, segments)) {
        drawSegments(list, segments, viewProj, pos, size, minW, colour(outlineColour), 1.5f * ui);
    }

    // ---- The handles ----

    for (size_t i = 0; i < handles.size(); ++i) {
        glm::vec2 at(0.0f);
        if (!ColliderEdit::ProjectPoint(viewProj, pos, size, handles[i].position, at)) continue;
        const bool lit = static_cast<int>(i) == m_hovered;
        const ImU32 fill = colour(lit ? Brand::Amber : Brand::Text);
        const ImU32 edge = colour(Brand::Bg0);
        const float half = (lit ? kHandleHalfPixels + 1.0f : kHandleHalfPixels) * ui;
        if (handles[i].role == Handle::Role::Radius) {
            list->AddCircleFilled(ImVec2(at.x, at.y), half, fill, 16);
            list->AddCircle(ImVec2(at.x, at.y), half, edge, 16, 1.0f);
        } else {
            list->AddRectFilled(ImVec2(at.x - half, at.y - half), ImVec2(at.x + half, at.y + half), fill);
            list->AddRect(ImVec2(at.x - half, at.y - half), ImVec2(at.x + half, at.y + half), edge, 0.0f, 0, 1.0f);
        }
    }
    m_handles = std::move(handles);

    list->PopClipRect();
}

} // namespace Supersonic

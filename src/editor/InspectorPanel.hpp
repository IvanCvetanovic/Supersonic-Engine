#pragma once

#include <functional>

#include <entt/entt.hpp>
#include "imgui.h"
#include "ImGuizmo.h"
#include "core/Components.hpp"
#include "core/NineSliceSystem.hpp"
#include "editor/ColliderEdit.hpp"
#include "editor/PlacementMath.hpp"

namespace Supersonic {

class AnimationLibrary;
class MaterialLibrary;

class InspectorPanel {
public:
    // Non-owning; null simply means the material section edits the entity's own
    // values, which is what it did before assets existed.
    void SetMaterialLibrary(MaterialLibrary* library) { m_materialLibrary = library; }

    // So the animator can offer the clips a rig actually has, instead of asking
    // someone to type a name and spell it the same way the exporter did.
    void SetAnimationLibrary(AnimationLibrary* library) { m_animationLibrary = library; }

    InspectorPanel() = default;

    void OnImGuiRender(entt::registry& registry, entt::entity selectedEntity);
    void RenderGizmo(
        entt::registry& registry,
        entt::entity selectedEntity,
        const CameraComponent& camera,
        const ImVec2& viewportPos,
        const ImVec2& viewportSize
    );

    // Whether the viewport is the 2D (orthographic) view, set by the editor each frame before OnImGuiRender. A collider's "Fit to mesh
    // bounds" leaves the depth alone in it: a 2D level's depth is draw order, not geometry.
    void SetViewIs2D(bool twoD) { m_viewIs2D = twoD; }

    ImGuizmo::OPERATION GetGizmoOperation() const { return m_gizmoOperation; }
    void SetGizmoOperation(ImGuizmo::OPERATION op) { m_gizmoOperation = op; }

    // What the viewport toolbar holds about the gizmo (card S23): snapping, the space its handles lie in and where it sits. Editor state,
    // like the tile brush: not in a scene, not persisted, not in any hash. The defaults are today's gizmo (no rounding, the entity's own
    // axes, drawn at its origin).
    struct GizmoSettings {
        Placement::SnapSettings snap;
        bool worldSpace{false};   // false = Local, as the gizmo has always been
        Placement::PivotMode pivot{Placement::PivotMode::Origin};
    };
    GizmoSettings& GizmoSettingsRef() { return m_gizmoSettings; }
    const GizmoSettings& GetGizmoSettings() const { return m_gizmoSettings; }

    // The tilemap brush. Editor state rather than a component's, because
    // which tile the next click paints is a fact about the person editing
    // and not about the map - it is not saved with the scene, it survives
    // selecting another map, and two maps are painted with one brush.
    struct TileBrush {
        // While set, a left click in the viewport paints the selected map
        // instead of picking. Off by default so a scene with a map in it
        // still selects like any other scene.
        bool painting{false};

        int atlasIndex{0};
        bool flipH{false};
        bool flipV{false};
        bool erase{false};

        // The cell value a stroke writes.
        int32_t Cell() const {
            if (erase) return TilemapComponent::kEmpty;
            return TilemapComponent::MakeCell(static_cast<uint32_t>(atlasIndex < 0 ? 0 : atlasIndex),
                                              flipH, flipV);
        }
    };

    const TileBrush& GetTileBrush() const { return m_tileBrush; }

private:
    TileBrush m_tileBrush;
    MaterialLibrary* m_materialLibrary{nullptr};
    AnimationLibrary* m_animationLibrary{nullptr};

    void drawComponents(entt::registry& registry, entt::entity entity);

    template <typename Component>
    bool removableHeader(const char* label, entt::registry& registry, entt::entity entity);

    // A removal asked for from a component header's context menu, applied
    // after the draw that asked for it: the draw holds references into the
    // pool the removal would compact.
    std::function<void()> m_pendingRemoval;

    // Scene-level physics, drawn where the inspector would otherwise be
    // empty: it belongs to no entity, so there is nothing to select to
    // reach it.
    void drawWorldSettings(entt::registry& registry);

    // Decomposes using TransformComponent::getModelMatrix's own Euler order,
    // rather than ImGuizmo's, which is a different convention.
    static void decomposeToTransform(const glm::mat4& model, TransformComponent& transform);

    ImGuizmo::OPERATION m_gizmoOperation{ImGuizmo::TRANSLATE};
    GizmoSettings m_gizmoSettings;
    Placement::DragSnapGate m_dragSnapGate;   // S23: the relative snap waits for the pointer to move, so a bare click changes nothing
    // The drag of the scale tool over a nine-slice (S15): the box it began with, so that a cumulative scale is not applied to every frame's size.
    NineSliceSystem::ScaleDrag m_nineSliceDrag;
    bool m_viewIs2D{false};

    // The Heightfield Collider section's Source row (S25): the sentence the last drop of a file made (what was inferred, or why it was refused), and the length of
    // the raw file shown, read at most twice a second. Editor state, in no scene.
    std::string m_heightmapNote;
    std::string m_heightmapSizedPath;
    uint64_t m_heightmapSizedBytes{0};
    int m_heightmapSizedFrame{-1000};

    // The one-line note under a collider that the solver does not use because the entity carries a stronger one, and, for a box, a sphere
    // and a capsule, the "Fit to mesh bounds" and "Reset center" buttons (card S22b).
    void drawColliderNote(entt::registry& registry, entt::entity entity, ColliderEdit::Kind kind);
    void drawColliderButtons(entt::registry& registry, entt::entity entity, ColliderEdit::Kind kind, const char* idSuffix);
};

} // namespace Supersonic

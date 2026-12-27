#include "editor/EditorLayer.hpp"
#include "core/ConsoleView.hpp"
#include "core/CameraPresentation.hpp"
#include "core/EntityListCodec.hpp"
#include "core/Activation.hpp"
#include "core/DebugDraw.hpp"
#include "core/EntityIds.hpp"
#include "core/AssetDatabase.hpp"
#include "core/AssetRepointer.hpp"
#include "core/AudioEngine.hpp"
#include "core/AudioReadout.hpp"
#include "core/ResourceControl.hpp"
#include "core/Log.hpp"
#include "platform/ExecutablePath.hpp"
#include "editor/CameraRigGizmo.hpp"
#include "editor/EditorIcons.hpp"
#include "editor/PlacementCommands.hpp"
#include "editor/Theme.hpp"
#include "core/MaterialSystem.hpp"

#include <algorithm>
#include "core/JobSystem.hpp"
#include "core/Profiler.hpp"
#include "core/Components.hpp"
#include "core/Input.hpp"
#include "core/SceneSerializer.hpp"
#include "core/UIInput.hpp"
#include "core/UISystem.hpp"
#include "core/WorldShapes.hpp"
#include "core/ViewportInfo.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/ComponentCodec.hpp"
#include "core/Json.hpp"
#include "core/TransformSystem.hpp"
#include "renderer/Frustum.hpp"
#include "core/Raycast.hpp"
#include "core/TiledImport.hpp"
#include "core/TilemapSystem.hpp"
#include "core/TimeControl.hpp"
#include "core/TimeTravelDebugger.hpp"
#include "core/EcsUtils.hpp"
#include "editor/GamePackager.hpp"
#include "renderer/WindowOverlay.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include "ImGuizmo.h"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

namespace Supersonic {

namespace {
constexpr float kStatusVisibleSeconds = 6.0f;
} // namespace

void EditorLayer::Init(VulkanDevice& device, uint32_t initialWidth, uint32_t initialHeight,
                       vk::SampleCountFlagBits maxSamples) {
    m_offscreenPass = std::make_unique<VulkanOffscreen>(device, initialWidth, initialHeight, maxSamples);
    m_thumbnails = std::make_unique<ThumbnailCache>(device);
    m_contentBrowserPanel.SetThumbnails(m_thumbnails.get());
    SUPERSONIC_LOG_INFO("EditorLayer") << "Dockable Editor Layer & Offscreen Viewport initialized." << std::endl;
}

void EditorLayer::SetMaterialLibrary(MaterialLibrary* library) {
    m_materialLibrary = library;
    m_inspectorPanel.SetMaterialLibrary(library);
    m_contentBrowserPanel.SetMaterialLibrary(library);
}

bool EditorLayer::OpenDataAsset(const std::string& path) {
    std::string error;
    if (!m_dataAssetPanel.Open(path, error)) {
        SetStatus("Could not open " + path + ": " + error, true);
        return false;
    }
    return true;
}

bool EditorLayer::OpenInputMap(const std::string& path) {
    std::string error;
    if (!m_inputMapPanel.Open(path, error)) {
        SetStatus("Could not open " + path + ": " + error, true);
        return false;
    }
    return true;
}

void EditorLayer::SetAnimationLibrary(AnimationLibrary* library) {
    m_animationLibrary = library;
    m_inspectorPanel.SetAnimationLibrary(library);
}

void EditorLayer::Shutdown() {
    // Before the offscreen target, and both before ImGui_ImplVulkan_Shutdown:
    // each holds ImGui descriptor sets that have to be handed back first.
    m_contentBrowserPanel.SetThumbnails(nullptr);
    m_thumbnails.reset();
    m_offscreenPass.reset();
    SUPERSONIC_LOG_INFO("EditorLayer") << "Editor Layer shutdown cleanly." << std::endl;
}

void EditorLayer::SetStatus(const std::string& message, bool isError) {
    m_statusMessage = message;
    m_statusIsError = isError;
    m_statusAge = 0.0f;
    if (isError) {
        SUPERSONIC_LOG_ERROR("Editor") << message;
    } else {
        SUPERSONIC_LOG_INFO("Editor") << message;
    }
}

void EditorLayer::SetScriptHostInfo(bool pluginLoaded, const std::string& status, uint32_t reloadCount) {
    if (m_pluginLoaded && reloadCount > m_scriptReloadCount) {
        SetStatus("Script plugin reloaded (" + std::to_string(reloadCount) + ").");
    }
    m_pluginLoaded = pluginLoaded;
    m_scriptHostStatus = status;
    m_scriptReloadCount = reloadCount;
}

bool EditorLayer::HasUnsavedEdits(entt::registry& registry) {
    if (m_sceneManager && m_sceneManager->IsDirty()) return true;
    // The conditions under which handleUndoRedo does not look: a gizmo drag, an active widget or a held button is an edit being made, and the scene is changing every frame.
    // Not committed from here either (one undo step a frame is what that rule exists to avoid); the scene has an unsaved edit and that is the answer. Without an ImGui
    // context there is no pointer and no item, so nothing is in flight. (`ImGuizmo::IsUsing()` is true only while a drag holds the button, so it adds nothing to the
    // button's condition that a suite could tell apart; it stays as the statement of what the check is for.)
    if (ImGui::GetCurrentContext() &&
        (ImGuizmo::IsUsing() || ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left))) {
        return true;
    }
    if (m_history.CommitIfChanged(registry)) {
        if (m_sceneManager) m_sceneManager->MarkDirty();
        return true;
    }
    return false;
}

void EditorLayer::ApplyPendingResize() {
    if (!m_offscreenPass) return;
    if (m_desiredViewportWidth == 0 || m_desiredViewportHeight == 0) return;
    m_offscreenPass->RequestResize(m_desiredViewportWidth, m_desiredViewportHeight);
    m_offscreenPass->ApplyPendingResize();
}


void EditorLayer::OnSceneLoaded(entt::registry& registry, const SerializationResult& result) {
    SetStatus(result.message, !result.ok);
    if (result.ok) {
        // The selection is an entt::entity into a registry that no longer
        // exists. EnTT recycles handles, so a stale one does not dangle - it
        // resolves to a completely different entity in the new scene.
        m_hierarchyPanel.SetSelectedEntity(entt::null);
        // Reset, not Clear: its own comment says to call this after a load,
        // because undoing past one makes no sense - the undo stack describes a
        // scene that is no longer open.
        //
        // Unless the load is a TICK'S - a script's loadScene during Play. Stop
        // restores the scene the history describes, and resetting here made
        // the play-time level the history's present: the first commit after
        // Stop then recorded the authored scene as an edit away from it.
        if (!m_playMode || m_playMode->IsEditing()) m_history.Reset(registry);
    }
}

void EditorLayer::drawViewportOverlay(const ImVec2& viewportPos, const ImVec2& viewportSize) {
    const float pad = 12.0f;

    // Both overlays are child-less windows placed over the viewport image.
    // NoInputs on the readout matters: it sits where the user drags to orbit,
    // and a panel that swallowed those clicks would be worse than no panel.
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking |
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_NoMove;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 7.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(Brand::Bg0.x, Brand::Bg0.y, Brand::Bg0.z, 0.82f));
    ImGui::PushStyleColor(ImGuiCol_Border, Brand::Line);

    // ---- Gizmo mode, top left ----
    ImGui::SetNextWindowPos(ImVec2(viewportPos.x + pad, viewportPos.y + pad), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.82f);
    if (ImGui::Begin("##viewport_tools", nullptr, kFlags)) {
        const ImGuizmo::OPERATION current = m_inspectorPanel.GetGizmoOperation();
        const bool transformTool = m_tool == ViewportTool::Transform;

        const auto modeButton = [&](const char* label, ImGuizmo::OPERATION op, const char* tip) {
            const bool active = transformTool && current == op;
            if (active) ImGui::PushStyleColor(ImGuiCol_Button, Brand::Amber);
            if (ImGui::Button(label, ImVec2(34.0f, 28.0f))) {
                m_inspectorPanel.SetGizmoOperation(op);
                m_tool = ViewportTool::Transform;
            }
            if (active) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
        };

        modeButton(ICON_FA_ARROWS, ImGuizmo::TRANSLATE, "Translate  (W)");
        ImGui::SameLine();
        modeButton(ICON_FA_ROTATE, ImGuizmo::ROTATE, "Rotate  (E)");
        ImGui::SameLine();
        modeButton(ICON_FA_MAXIMIZE, ImGuizmo::SCALE, "Scale  (R)");
        ImGui::SameLine();

        // The collider tool (card S22b): drag the faces, corners, radius and ends of the selected entity's collider. A glyph the icon
        // font already holds, because the font is a subset and a new name needs it regenerated.
        {
            const bool active = m_tool == ViewportTool::Collider;
            if (active) ImGui::PushStyleColor(ImGuiCol_Button, Brand::Amber);
            if (ImGui::Button(ICON_FA_SQUARE "##colliderTool", ImVec2(34.0f, 28.0f))) m_tool = ViewportTool::Collider;
            if (active) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Collider  (C)\nDrag the selected collider's faces, corners, radius and ends.\n"
                                  "Hold Ctrl to snap to 0.25.");
            }
        }
        ImGui::SameLine();

        // The path tool (card HU8): drag the points and tangents of the selected entity's spline.
        {
            const bool active = m_tool == ViewportTool::Path;
            if (active) ImGui::PushStyleColor(ImGuiCol_Button, Brand::Amber);
            if (ImGui::Button(ICON_FA_DIAGRAM "##pathTool", ImVec2(34.0f, 28.0f))) m_tool = ViewportTool::Path;
            if (active) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Path  (P)\nDrag the selected spline's points, controls and tangents.\n"
                                  "Snaps with the translate step when snapping is on (Ctrl flips it).");
            }
        }

        // The placement row (card S23): snapping, the space the handles lie in and where they sit. Words and not icons, because the icon
        // font is a subset and each of these is a state to read, not a verb. None of it is in a scene or persisted.
        {
            InspectorPanel::GizmoSettings& gizmo = m_inspectorPanel.GizmoSettingsRef();
            const auto stateButton = [&](const char* label, bool lit, const char* tip) {
                if (lit) ImGui::PushStyleColor(ImGuiCol_Button, Brand::Amber);
                const bool pressed = ImGui::Button(label);
                if (lit) ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
                return pressed;
            };

            if (stateButton("Snap##gizmoSnap", gizmo.snap.enabled,
                            "Snap to a grid while dragging a handle.\nMove rounds to the lattice of the steps (not to a step from where you began);\n"
                            "rotate and scale step from where the drag began.\nHold Ctrl to do the opposite while you drag.")) {
                gizmo.snap.enabled = !gizmo.snap.enabled;
            }
            ImGui::SameLine(0.0f, 2.0f);
            if (ImGui::ArrowButton("##gizmoSnapSteps", ImGuiDir_Down)) ImGui::OpenPopup("##gizmoSnapStepsPopup");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Snap steps");
            if (ImGui::BeginPopup("##gizmoSnapStepsPopup")) {
                ImGui::TextUnformatted("Snap steps");
                ImGui::DragFloat3("Move", &gizmo.snap.step.x, 0.01f, 0.001f, 1000.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                ImGui::DragFloat("Rotate", &gizmo.snap.rotateDegrees, 0.5f, 0.1f, 180.0f, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
                ImGui::DragFloat("Scale", &gizmo.snap.scaleStep, 0.005f, 0.001f, 10.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                ImGui::EndPopup();
            }
            ImGui::SameLine();
            if (stateButton(gizmo.worldSpace ? "World##gizmoSpace" : "Local##gizmoSpace", gizmo.worldSpace,
                            "The space the move and rotate handles lie in: the entity's own axes (Local) or the world's (World).\n"
                            "The scale handles are always the entity's own.")) {
                gizmo.worldSpace = !gizmo.worldSpace;
            }
            ImGui::SameLine();
            const bool centre = gizmo.pivot == Placement::PivotMode::Center;
            if (stateButton(centre ? "Center##gizmoPivot" : "Origin##gizmoPivot", centre,
                            "Where the handles sit and what a turn or a scale is about:\nthe entity's origin, or the middle of its bounds.")) {
                gizmo.pivot = centre ? Placement::PivotMode::Origin : Placement::PivotMode::Center;
            }
        }
    }
    ImGui::End();

    // ---- Live counters, top right ----
    ImGui::SetNextWindowPos(ImVec2(viewportPos.x + viewportSize.x - pad, viewportPos.y + pad),
                            ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.82f);
    if (ImGui::Begin("##viewport_stats", nullptr, kFlags | ImGuiWindowFlags_NoInputs)) {
        ImGui::PushStyleColor(ImGuiCol_Text, Brand::TextDim);
        ImGui::Text("%.1f fps", ImGui::GetIO().Framerate);
        ImGui::PopStyleColor();

        ImGui::SameLine();
        ImGui::TextColored(Brand::Cyan, "%.2f ms", m_smoothedFrameTime);

        ImGui::PushStyleColor(ImGuiCol_Text, Brand::TextDim);
        ImGui::Text(ICON_FA_EYE "  %u drawn  %u culled", m_renderStats.drawn, m_renderStats.culled);
        ImGui::PopStyleColor();

        // While the right button holds the fly camera: how fast it flies, which the wheel changes (card S23).
        if (m_editorCamera.IsLooking() && !m_editorCamera.IsOrthographic() && (!m_playMode || m_playMode->IsEditing())) {
            ImGui::PushStyleColor(ImGuiCol_Text, Brand::TextDim);
            ImGui::Text("fly speed %.2f  (wheel)", m_editorCamera.FlySpeed());
            ImGui::PopStyleColor();
        }
    }
    ImGui::End();

    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

void EditorLayer::drawStatusBar() {
    if (m_statusMessage.empty()) return;

    m_statusAge += ImGui::GetIO().DeltaTime;
    if (m_statusAge > kStatusVisibleSeconds) {
        m_statusMessage.clear();
        return;
    }

    const ImVec4 colour = m_statusIsError ? ImVec4(1.0f, 0.45f, 0.40f, 1.0f)
                                          : ImVec4(0.55f, 0.85f, 0.60f, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, colour);
    ImGui::TextUnformatted(m_statusMessage.c_str());
    ImGui::PopStyleColor();
}

const CameraComponent& EditorLayer::viewportCamera(entt::registry& registry) const {
    // Edit mode looks through the editor's own camera; play mode looks through
    // the scene's, which is what makes Play show the game's point of view.
    if (m_playMode && !m_playMode->IsEditing()) {
        if (const auto entity = FindPrimaryCamera(registry); entity != entt::null) {
            return registry.get<CameraComponent>(entity);
        }
    }
    return m_editorCamera.Get();
}

CameraComponent EditorLayer::pickingCamera(entt::registry& registry) {
    if (m_playMode && !m_playMode->IsEditing()) {
        if (const auto entity = FindPrimaryCamera(registry); entity != entt::null) {
            // Without a target the fit and the snap have nothing to fit to and are skipped (0 by 0 is "not known").
            const uint32_t width = m_offscreenPass ? m_offscreenPass->GetWidth() : 0;
            const uint32_t height = m_offscreenPass ? m_offscreenPass->GetHeight() : 0;
            return CameraPresentation::PickingCamera(registry, entity, registry.get<CameraComponent>(entity), width, height);
        }
    }
    return m_editorCamera.Get();
}

bool EditorLayer::paintTiles(entt::registry& registry, entt::entity selected, bool imageHovered, bool cameraOwnsClick,
                             const ImVec2& viewportPos, const ImVec2& viewportSize) {
    const InspectorPanel::TileBrush& brush = m_inspectorPanel.GetTileBrush();
    if (!brush.painting) return false;
    if (selected == entt::null || !registry.valid(selected)) return false;
    if (!registry.all_of<TilemapComponent, WorldTransformComponent>(selected)) return false;

    // From here the brush owns the click even when nothing is painted: a
    // stroke that runs off the edge of the map must not pick whatever is
    // behind it and drop the map out of the inspector mid-stroke.
    // `cameraOwnsClick`: Alt + the left button is the editor camera's orbit (card S23), which paints nothing. It is a parameter of its own and not folded into
    // `imageHovered` so that the caller's `imageHovered && !uiOwnsTheClick` (held as source text by test_simdriver) stays what S14 wrote.
    if (!imageHovered || cameraOwnsClick || ImGuizmo::IsOver() || ImGuizmo::IsUsing()) return true;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) return true;

    const ImVec2 mousePos = ImGui::GetMousePos();
    const glm::vec2 localMouse(mousePos.x - viewportPos.x, mousePos.y - viewportPos.y);
    const CameraComponent camera = pickingCamera(registry);
    const Ray ray = Raycast::ScreenPointToRay(
        localMouse, glm::vec2(viewportSize.x, viewportSize.y), camera);

    auto& map = registry.get<TilemapComponent>(selected);
    const glm::mat4& world = registry.get<WorldTransformComponent>(selected).matrix;

    uint32_t column = 0;
    uint32_t row = 0;
    if (!TilemapSystem::CellFromRay(map, world, ray, column, row)) return true;

    // Only when it changes, so holding the button over one cell is one write
    // and not sixty a second - and so the content hash the renderer compares
    // each frame sees a map that has settled rather than one being rewritten
    // with the same value.
    const int32_t cell = brush.Cell();
    if (map.At(column, row) != cell) map.Set(column, row, cell);
    return true;
}

void EditorLayer::buildLayout(unsigned int dockspaceId, int preset) {
    ImGui::DockBuilderRemoveNode(dockspaceId);
    ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspaceId, ImGui::GetMainViewport()->WorkSize);

    float leftRatio = 0.20f;
    float rightRatio = 0.24f;
    float bottomRatio = 0.30f;

    if (preset == 1) {          // Viewport focused
        leftRatio = 0.14f; rightRatio = 0.16f; bottomRatio = 0.22f;
    } else if (preset == 2) {   // Inspector focused
        leftRatio = 0.16f; rightRatio = 0.40f; bottomRatio = 0.26f;
    }

    // Splitting a node turns it into a parent, so the original id is no longer
    // a leaf you can dock into. The last argument returns the id of the
    // remaining half, and that is what must be docked to - passing nullptr
    // there is why panels ended up floating.
    ImGuiID centre = dockspaceId;
    ImGuiID left = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Left, leftRatio, nullptr, &centre);
    ImGuiID right = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right, rightRatio, nullptr, &centre);
    const ImGuiID bottom = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Down, bottomRatio, nullptr, &centre);

    ImGuiID leftTop = left;
    const ImGuiID leftBottom = ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.45f, nullptr, &leftTop);

    ImGuiID rightTop = right;
    const ImGuiID rightBottom = ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.55f, nullptr, &rightTop);

    ImGui::DockBuilderDockWindow("Scene Hierarchy", leftTop);
    ImGui::DockBuilderDockWindow("Content Browser", leftBottom);
    ImGui::DockBuilderDockWindow("Viewport", centre);
    ImGui::DockBuilderDockWindow("Inspector", bottom);
    ImGui::DockBuilderDockWindow("Time-Travel Rewind Debugger", bottom);
    ImGui::DockBuilderDockWindow("Engine Statistics", rightTop);
    ImGui::DockBuilderDockWindow("Camera Preview", rightBottom);
    ImGui::DockBuilderDockWindow("Console", bottom);

    ImGui::DockBuilderFinish(dockspaceId);
}

namespace {

// The pointer, as the UI sees it.
//
// Taken from ImGui rather than the engine's Input layer for one reason: the UI
// is drawn into an ImGui draw list, in ImGui's coordinate space, and hit
// testing has to happen in the same space as the drawing or the click target
// drifts from what is on screen. `active` is where the two worlds meet - the
// editor hands it false whenever a panel, a menu or a drag owns the mouse.
UICanvas::UIPointer uiPointer(bool active) {
    const ImGuiIO& io = ImGui::GetIO();

    UICanvas::UIPointer pointer;
    pointer.position = glm::vec2(io.MousePos.x, io.MousePos.y);
    pointer.down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    // Down last frame, which is what separates a press from a hold. Derived
    // rather than remembered, so it cannot fall out of step with the frame.
    pointer.wasDown = pointer.down ? !ImGui::IsMouseClicked(ImGuiMouseButton_Left)
                                   : ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    // A locked pointer is not anywhere.
    //
    // io.MousePos above comes from glfwGetCursorPos, and under GLFW_CURSOR_
    // DISABLED that reports unbounded VIRTUAL coordinates - ImGui's backend
    // passes them through without checking the mode. A HUD hit-tested against
    // them hovers and fires buttons at random under a cursor nobody can see,
    // and a shipped game hands this `true` unconditionally because nothing else
    // on screen competes for the pointer. There being no pointer at all is the
    // case that assumption missed.
    pointer.active = active && Input::EffectiveCursorMode() != CursorMode::Locked;
    return pointer;
}

// The keyboard for one frame, from two sources.
//
// Characters come from the ENGINE's snapshot, not from io.InputQueueCharacters,
// and not only for layering: ImWchar is 16 bits in this build, so ImGui's queue
// cannot carry a codepoint above the basic plane, while GLFW hands us UTF-32.
//
// The edit keys come from ImGui, because ImGui is the only thing here that
// knows the operating system's key repeat delay and rate - and holding
// Backspace has to erase more than one character. That split is why no key
// callback is needed.
UICanvas::UIKeyboard uiKeyboard(bool active) {
    const ImGuiIO& io = ImGui::GetIO();

    UICanvas::UIKeyboard keyboard;
    keyboard.characters = Input::TypedCharacters();
    keyboard.characterCount = Input::TypedCharacterCount();

    keyboard.backspace     = ImGui::IsKeyPressed(ImGuiKey_Backspace, true);
    keyboard.deleteForward = ImGui::IsKeyPressed(ImGuiKey_Delete, true);
    keyboard.caretLeft     = ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true);
    keyboard.caretRight    = ImGui::IsKeyPressed(ImGuiKey_RightArrow, true);
    keyboard.caretHome     = ImGui::IsKeyPressed(ImGuiKey_Home, false);
    keyboard.caretEnd      = ImGui::IsKeyPressed(ImGuiKey_End, false);
    keyboard.submit        = ImGui::IsKeyPressed(ImGuiKey_Enter, false);
    keyboard.cancel        = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    // Read by a field with bidiEditing only: Shift and an arrow or a click extend its selection, Ctrl+A takes all of it.
    keyboard.extendSelection = io.KeyShift;
    keyboard.selectAll       = io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false);

    // An ImGui widget already has the keyboard. Both it and a HUD field are fed
    // by the same GLFW callback, so without this, renaming an entity in the
    // inspector would also type into whatever field the scene happens to have.
    keyboard.active = active && !io.WantTextInput;
    return keyboard;
}

} // namespace

void EditorLayer::buildGameView(entt::registry& registry) {
    // A shipped game has no dockable panels to remember, and writing an
    // imgui.ini into the player's game folder is editor litter.
    ImGui::GetIO().IniFilename = nullptr;

    // The scene already renders into the offscreen target and comes back tone
    // mapped; presenting it is one textured quad filling the window. Doing it
    // through ImGui rather than a dedicated blit keeps a single presentation
    // path - the same image, the same descriptor, drawn edge to edge instead of
    // inside a dockable panel.
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
                                   ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoBringToFrontOnFocus |
                                   ImGuiWindowFlags_NoNavFocus |
                                   ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoDocking |
                                   ImGuiWindowFlags_NoBackground;

    ImGui::Begin("##GameView", nullptr, flags);

    // A game owns the mouse and keyboard outright. In the editor these track
    // whether the pointer is over the viewport panel, because the panel is one
    // window among many; here there is nothing else to give input to.
    m_viewportHovered = true;
    m_viewportFocused = true;

    const ImVec2 size = viewport->Size;
    if (m_offscreenPass && size.x >= 1.0f && size.y >= 1.0f) {
        // The target is the window's size times the render scale (1 unless a game's DynamicResolution says otherwise): see
        // ScaledExtent. ImGui::Image below stretches it to the window.
        m_desiredViewportWidth = ScaledExtent(size.x, m_renderScale);
        m_desiredViewportHeight = ScaledExtent(size.y, m_renderScale);

        // The render target is the window now, not a panel inside it, so the
        // camera's aspect comes from the window.
        const float aspect = size.x / size.y;
        if (const auto camEntity = FindPrimaryCamera(registry); camEntity != entt::null) {
            registry.get<CameraComponent>(camEntity).aspect = aspect;
        }
        m_editorCamera.SetAspect(aspect);
        m_editorCamera.SetViewportHeight(size.y);

        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImGui::Image(m_offscreenPass->GetTextureID(), size);

        // The screen overlay on the window, right after the picture and before
        // the HUD below (SetWindowOverlayHook): when the picture this frame draws
        // is not the size it is shown at, the overlay drawn into it would be
        // stretched with it. This frame's size is the target's now - the resize
        // asked for above applies at the top of the next frame - and the shown
        // size is the image's, in the framebuffer's pixels.
        if (m_overlayDraw != nullptr && (m_overlayReady == nullptr || m_overlayReady(m_overlayRenderer))) {
            const ImVec2 framebufferScale = ImGui::GetIO().DisplayFramebufferScale;
            const glm::uvec2 picture(m_offscreenPass->GetWidth(), m_offscreenPass->GetHeight());
            const glm::uvec2 image(static_cast<uint32_t>(std::lround(size.x * framebufferScale.x)),
                                   static_cast<uint32_t>(std::lround(size.y * framebufferScale.y)));
            if (ScreenOverlay::AtWindowResolution(m_overlayPlacement, picture, image)) {
                // Where ImGui::Image put the picture: inside its border, when a
                // style gives it one.
                const float border = ImGui::GetStyle().ImageBorderSize;
                const ImVec2 imageMin(origin.x + border, origin.y + border);
                const ImVec2 imageMax(imageMin.x + size.x, imageMin.y + size.y);
                PlaceWindowOverlay(*ImGui::GetWindowDrawList(), m_overlayDraw, m_overlayRenderer, imageMin, imageMax);
            }
        }

        // The HUD, over the game and nothing else. Nothing else is on screen
        // to take the pointer, so it is always the game's.
        // The camera the viewport is SHOWING, chosen exactly as SupersonicApp
        // chooses it - editor camera while editing, the scene's primary camera
        // otherwise. A world-space label placed through a different camera than
        // the one that drew the frame lands somewhere plausible and wrong.
        const CameraComponent* uiCamera = &m_editorCamera.Get();
        if (m_playMode && !m_playMode->IsEditing()) {
            if (const auto camEntity = FindPrimaryCamera(registry); camEntity != entt::null) {
                uiCamera = &registry.get<CameraComponent>(camEntity);
            }
        }
        const glm::mat4 uiViewProj =
            uiCamera->getProjectionMatrix() * uiCamera->getViewMatrix();

        const UIRect gameRect{ glm::vec2(origin.x, origin.y),
                               glm::vec2(origin.x + size.x, origin.y + size.y) };

        // Where the game is, for the game. Published every frame rather than
        // once, because the window can be resized and a layer holding a stale
        // rectangle would unproject a click to somewhere plausible and wrong.
        // Always the pointer's, here: in a packaged game there is nothing else
        // on screen for it to be over.
        registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{ gameRect, true });

        // The navigation's input for this frame (S14, stage 4): the six named actions and the pointer, assembled as the keyboard is. A packaged game always has the keys.
        UIInput::SetNavigationFrameTime(registry, ImGui::GetIO().DeltaTime);
        UIInput::PublishNavigationInput(registry, true);

        UISystem::Render(registry, gameRect, uiPointer(true), uiKeyboard(true), uiViewProj);
        DrawAiLabels(registry, uiViewProj, gameRect, *ImGui::GetWindowDrawList());   // the AI debug draw's labels (--debug-draw ai)
    }

    ImGui::End();
    ImGui::PopStyleVar(3);
}

bool EditorLayer::DrawTimeScaleSlider(entt::registry& registry) {
    const TimeControl& dial = TimeControl::Get(registry);
    float shown = dial.scale;
    // NOT ImGuiSliderFlags_AlwaysClamp: that clamps a TYPED value to the slider's own range, which is a drag range
    // here (0 to kTimeScaleSliderMax) and not the dial's (0 to 16). Without it a typed value goes through to
    // TimeControl::SetScale, which clamps to the dial's top and ignores a NaN or a negative; dragging still stops
    // at the slider's end.
    bool changed = false;
    if (ImGui::SliderFloat("##timescale", &shown, 0.0f, kTimeScaleSliderMax, "time x%.2f")) {
        TimeControl::Get(registry).SetScale(shown);
        changed = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Time scale: ticks per second of real time. 0.25 is slow motion, 0 stops the world.\n"
                          "A tick is the same tick at any scale; double-click or Ctrl+click to type a value (up to 16).");
    }
    return changed;
}

void EditorLayer::BuildUI(entt::registry& registry, Window& window) {
    if (m_gameMode) {
        // Nothing below this line runs in a shipped game: no menu bar, no
        // dockspace, no panels, and none of the editor keyboard shortcuts,
        // which would otherwise let a player press Ctrl+Z during play.
        buildGameView(registry);
        return;
    }

    settlePlayMemory();

    // 1. Enable Fullscreen Central Dockspace
    ImGuiDockNodeFlags dockspaceFlags = ImGuiDockNodeFlags_None;
    ImGuiWindowFlags windowFlags = ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoDocking;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();

    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    windowFlags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
    windowFlags |= ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;

    ImGui::Begin("DockSpace Demo", nullptr, windowFlags);
    ImGui::PopStyleVar(2);

    ImGuiIO& io = ImGui::GetIO();
    ImGuiID dockspaceId = 0;


    // 2. Editor Main Menu Bar
    if (ImGui::BeginMenuBar()) {
        // Saving, reloading and starting over are EDIT-MODE actions. During
        // Play the registry is the simulation's - a thousand ticks of physics
        // over the authored scene - and saving it wrote that over the file;
        // the same key after a tick's loadScene wrote one level over another.
        const bool canEdit = !m_playMode || m_playMode->IsEditing();
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem(ICON_FA_FLOPPY "  Save Scene", "Ctrl+S", false, canEdit)) {
                const auto result = m_sceneManager->Save(registry);
                SetStatus(result.message, !result.ok);
            }
            if (ImGui::MenuItem(ICON_FA_FLOPPY "  Save Scene As...", nullptr, false, canEdit)) {
                m_showSaveAs = true;
            }
            if (ImGui::MenuItem(ICON_FA_FOLDER_OPEN "  Reload Scene", "Ctrl+O", false, canEdit)) {
                // Deferred: this runs inside BuildUI, while panels are iterating
                // views over the registry a load would clear and refill.
                requestGuarded(registry, window, GuardedAction::Reload);
            }
            if (ImGui::MenuItem(ICON_FA_PLUS "  New Scene", nullptr, false, canEdit)) {
                requestGuarded(registry, window, GuardedAction::NewScene);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Import Tiled Map...", nullptr, false, canEdit)) {
                m_showImportTiled = true;
            }
            if (ImGui::MenuItem("Import Assets")) {
                // Mints an identity for anything under assets/ that has none,
                // and recovers the identity of anything that was renamed
                // outside the editor by matching it on contents. The only part
                // of asset identity that writes, which is why it is a menu item
                // rather than something that happens on load.
                const auto result = AssetDatabase::Instance().Import("assets");
                if (!result.ok) {
                    SetStatus("Import Assets: no 'assets' folder here.", true);
                } else {
                    // The scene that is already OPEN. Identity has survived a
                    // rename since asset identity landed, but only through the
                    // file: a component holds a path, the guid that would
                    // resolve it was spent at load time, so the running editor
                    // went on naming a file that is not there any more.
                    //
                    // Not undoable, on purpose. The old path does not exist -
                    // undoing this would restore a broken reference, which is
                    // not a state anybody wants back. It marks the scene dirty
                    // instead, because the change is real and has to be saved
                    // to survive.
                    const RepointResult repointed =
                        RepointAssets(registry, m_materialLibrary, result.moved);
                    if (repointed.Total() > 0 && m_sceneManager) m_sceneManager->MarkDirty();

                    std::string message = "Imported assets: " + std::to_string(result.minted) +
                                          " new, " + std::to_string(result.adopted) +
                                          " recovered from a rename";
                    if (repointed.Total() > 0) {
                        message += ", " + std::to_string(repointed.Total()) +
                                   " reference(s) in this scene re-pointed";
                    }
                    SetStatus(message + ". Save the scene to stamp the identities into it.",
                              false);
                }
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Export...")) {
                m_exportDialog.Open();
            }
            if (ImGui::MenuItem("Package Standalone Game")) {
                const auto result = GamePackager::PackageStandaloneGame(
                    "dist/GameRelease", m_sceneManager->CurrentPath());
                SetStatus(result.message, !result.ok);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Exit", "Alt+F4")) {
                requestGuarded(registry, window, GuardedAction::Exit);
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Edit")) {
            const bool menuEditing = !m_playMode || m_playMode->IsEditing();
            ImGui::BeginDisabled(!menuEditing || !m_history.CanUndo());
            if (ImGui::MenuItem(m_history.UndoLabel().c_str(), "Ctrl+Z")) {
                Undo(registry);
            }
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!menuEditing || !m_history.CanRedo());
            if (ImGui::MenuItem(m_history.RedoLabel().c_str(), "Ctrl+Y")) {
                Redo(registry);
            }
            ImGui::EndDisabled();
            ImGui::Separator();
            ImGui::BeginDisabled(!menuEditing || m_hierarchyPanel.GetSelectedEntity() == entt::null);
            if (ImGui::MenuItem("Drop to Ground", "End")) dropSelectedToGround(registry);
            ImGui::EndDisabled();
            ImGui::Separator();
            ImGui::TextDisabled("%zu step(s) of history", m_history.UndoDepth());
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Gizmo Mode")) {
            if (ImGui::MenuItem(ICON_FA_ARROWS "  Translate (W)")) { m_inspectorPanel.SetGizmoOperation(ImGuizmo::TRANSLATE); m_tool = ViewportTool::Transform; }
            if (ImGui::MenuItem(ICON_FA_ROTATE "  Rotate (E)")) { m_inspectorPanel.SetGizmoOperation(ImGuizmo::ROTATE); m_tool = ViewportTool::Transform; }
            if (ImGui::MenuItem(ICON_FA_MAXIMIZE "  Scale (R)")) { m_inspectorPanel.SetGizmoOperation(ImGuizmo::SCALE); m_tool = ViewportTool::Transform; }
            if (ImGui::MenuItem(ICON_FA_SQUARE "  Collider (C)", nullptr, m_tool == ViewportTool::Collider)) { m_tool = ViewportTool::Collider; }
            if (ImGui::MenuItem(ICON_FA_DIAGRAM "  Path (P)", nullptr, m_tool == ViewportTool::Path)) { m_tool = ViewportTool::Path; }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            // The 2D switch, and the reason it is a viewport control rather
            // than a scene one: it changes how you are LOOKING at the level,
            // not what the level is. A game's own camera says whether it is 2D
            // in its CameraComponent, which the inspector can now author; this
            // is the editor's own eye, and authoring a 2D scene through a
            // perspective view is the thing that was impossible.
            bool ortho = m_editorCamera.IsOrthographic();
            if (ImGui::MenuItem("2D View (Orthographic)", nullptr, &ortho)) {
                m_editorCamera.SetOrthographic(ortho);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("The middle button pans, the wheel zooms, and with the right button down the drag pans and WASD pans too. "
                                  "Flying forward is not offered because under a "
                                  "parallel projection it changes nothing you can see.");
            }
            // The six views down an axis, the projection toggle and "frame all" (card S23). The keys are the numeric keypad's, as in the tools
            // people already know (Ctrl for the opposite side), and the menu is for a keyboard that has no keypad.
            if (ImGui::BeginMenu("Camera")) {
                const auto axisItem = [&](const char* label, EditorCamera::AxisView view) {
                    if (ImGui::MenuItem(label)) m_editorCamera.SetAxisView(view);
                };
                axisItem("Front   (Numpad 1)", EditorCamera::AxisView::Front);
                axisItem("Back   (Ctrl+Numpad 1)", EditorCamera::AxisView::Back);
                axisItem("Right   (Numpad 3)", EditorCamera::AxisView::Right);
                axisItem("Left   (Ctrl+Numpad 3)", EditorCamera::AxisView::Left);
                axisItem("Top   (Numpad 7)", EditorCamera::AxisView::Top);
                axisItem("Bottom   (Ctrl+Numpad 7)", EditorCamera::AxisView::Bottom);
                ImGui::Separator();
                if (ImGui::MenuItem("Perspective / Orthographic   (Numpad 5)")) {
                    m_editorCamera.SetOrthographic(!m_editorCamera.IsOrthographic());
                }
                if (ImGui::MenuItem("Frame All   (Home)")) frameAll(registry);
                ImGui::Separator();
                float flySpeed = m_editorCamera.FlySpeed();
                ImGui::SetNextItemWidth(160.0f);
                if (ImGui::SliderFloat("Fly speed", &flySpeed, 0.25f, 200.0f, "%.2f", ImGuiSliderFlags_Logarithmic)) {
                    m_editorCamera.SetFlySpeed(flySpeed);
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Also the wheel while the right button is down.");
                ImGui::EndMenu();
            }
            ImGui::MenuItem("XY Grid (2D view)", nullptr, &m_viewGrid);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Lines on the snap step across the 2D (front or back) view. Drawn only while editing; never in Play or in a game.");
            }
            // What the physics debug view draws (core/DebugDraw.hpp), bound to the registry's context object: a view option,
            // never part of the scene. Also --debug-draw.
            if (auto* debugDraw = registry.ctx().find<DebugDrawSettings>()) {
                if (ImGui::BeginMenu("Debug Draw")) {
                    ImGui::MenuItem("Colliders", nullptr, &debugDraw->colliders);
                    ImGui::MenuItem("Joints", nullptr, &debugDraw->joints);
                    ImGui::MenuItem("Contacts (last tick)", nullptr, &debugDraw->contacts);
                    ImGui::MenuItem("Hit zones", nullptr, &debugDraw->hitboxes);
                    ImGui::MenuItem("AI agents", nullptr, &debugDraw->ai);
                    ImGui::Separator();
                    ImGui::MenuItem("Through geometry", nullptr, &debugDraw->throughGeometry);
                    ImGui::MenuItem("Selected only", nullptr, &debugDraw->selectedOnly);
                    ImGui::MenuItem("Mesh collider tree leaves", nullptr, &debugDraw->meshBvh);
                    ImGui::EndMenu();
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Layout Presets")) {
            if (ImGui::MenuItem("Default Layout")) { m_pendingLayoutPreset = 0; }
            if (ImGui::MenuItem("Viewport Focused")) { m_pendingLayoutPreset = 1; }
            if (ImGui::MenuItem("Inspector Focused")) { m_pendingLayoutPreset = 2; }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Window")) {
            if (ImGui::MenuItem("Input Map", nullptr, m_inputMapPanel.IsOpen())) {
                if (m_inputMapPanel.IsOpen()) m_inputMapPanel.Close();
                else OpenInputMap("assets/input/default.inputmap");
            }
            if (ImGui::MenuItem("Cameras", nullptr, m_cameraListPanel.IsOpen())) {
                if (m_cameraListPanel.IsOpen()) m_cameraListPanel.Close();
                else m_cameraListPanel.Open();
            }
            if (ImGui::MenuItem("Texture Import", nullptr, m_textureImportPanel.IsOpen())) {
                if (m_textureImportPanel.IsOpen()) m_textureImportPanel.Close();
                else SetStatus("Click a texture in the Content Browser to edit its import settings.");
            }
            if (ImGui::MenuItem("AI Debugger", nullptr, m_aiDebugPanel.IsOpen())) {
                if (m_aiDebugPanel.IsOpen()) m_aiDebugPanel.Close();
                else m_aiDebugPanel.Open();
            }
            ImGui::MenuItem("ImGui Demo Window", nullptr, &m_showDemoWindow);
            ImGui::EndMenu();
        }
        ImGui::EndMenuBar();
    }

    // ---- Play / Pause / Stop toolbar ----
    if (m_playMode) {
        const bool playing = m_playMode->IsPlaying();
        const bool paused = m_playMode->IsPaused();

        // Tinted while simulating, so the mode is obvious at a glance rather
        // than something you infer from whether things are moving.
        if (playing) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.45f, 0.22f, 1.0f));
        } else if (paused) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.50f, 0.42f, 0.12f, 1.0f));
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.22f, 0.26f, 1.0f));
        }

        if (ImGui::Button(playing ? ICON_FA_PAUSE "  Pause##play" : ICON_FA_PLAY "  Play##play", ImVec2(96, 0))) {
            if (playing) {
                m_playMode->Pause();
                SetStatus("Paused.");
            } else {
                // From edit mode, not from a pause: a resume keeps what the
                // first Play wrote down.
                const bool fromEdit = m_playMode->IsEditing();
                const auto result = m_playMode->Play(registry);
                SetStatus(result.message, !result.ok);
                if (result.ok && fromEdit && m_sceneManager) {
                    m_scenePathAtPlay = m_sceneManager->CurrentPath();
                    m_dirtyAtPlay = m_sceneManager->IsDirty();
                }
            }
        }
        ImGui::PopStyleColor();

        ImGui::SameLine();
        ImGui::BeginDisabled(m_playMode->IsEditing());
        if (ImGui::Button(ICON_FA_STOP "  Stop##play", ImVec2(90, 0))) {
            const auto result = m_playMode->Stop(registry);
            SetStatus(result.message, !result.ok);
            m_hierarchyPanel.SetSelectedEntity(entt::null);

            // Stop restored the scene Play started from, so the editor is on
            // that file again whatever a tick loaded in between - and as dirty
            // as it was, since a load in between cleared the flag. Settled here
            // for this frame's Save, and again at the top of every frame in case
            // Play ended some other way.
            settlePlayMemory();
        }
        ImGui::SameLine();
        if (ImGui::Button(ICON_FA_FORWARD_STEP "  Step##play", ImVec2(90, 0))) {
            if (m_playMode->IsPlaying()) m_playMode->Pause();
            m_playMode->RequestSingleStep();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Runs exactly one tick, whatever the display rate, and through a game-level pause or hit-stop.");
        }

        // The game's own pacing dial (core/TimeControl.hpp), for looking at slow motion by eye. Set here, between
        // frames and outside a tick, so a scale of 0 is allowed: it stops the world as a game's pause menu would,
        // which Step then walks through one tick at a time. A scene load - Stop included - puts it back to 1.
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.0f);
        {
            DrawTimeScaleSlider(registry);
            ImGui::SameLine();
            if (ImGui::SmallButton("1x##timescale")) TimeControl::Get(registry).SetScale(1.0f);
        }
        ImGui::EndDisabled();

        ImGui::SameLine();
        const char* label = playing ? "PLAYING" : (paused ? "PAUSED" : "EDIT MODE");
        const ImVec4 colour = playing ? ImVec4(0.55f, 0.90f, 0.60f, 1.0f)
                            : paused  ? ImVec4(0.95f, 0.82f, 0.35f, 1.0f)
                                      : ImVec4(0.60f, 0.62f, 0.68f, 1.0f);
        ImGui::TextColored(colour, "%s", label);

        // What the GAME's dial is doing to time, beside the editor's own mode: a world that is not moving
        // because the game paused it, held it or froze it for a hit, or is running at a speed that is not real
        // time, is otherwise indistinguishable from one that is broken.
        if (playing) {
            const TimeControl& dial = TimeControl::Get(registry);
            if (dial.paused) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.95f, 0.82f, 0.35f, 1.0f), "GAME PAUSED");
            }
            if (dial.hitStopRemaining > 0.0f) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.95f, 0.55f, 0.35f, 1.0f), "HIT-STOP");
            }
            if (dial.Held()) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.55f, 0.75f, 0.95f, 1.0f), "HELD");
            }
            if (dial.scale != 1.0f && !dial.paused) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.55f, 0.85f, 0.95f, 1.0f), "%s %.2fx", dial.scale < 1.0f ? "SLOW" : "FAST",
                                   static_cast<double>(dial.scale));
            }
        }

        if (!m_playMode->IsEditing()) {
            ImGui::SameLine();
            ImGui::TextDisabled("- Stop restores the scene as it was before Play.");
        }

        // The file being edited, and a star when it holds edits the disk does
        // not. Nothing showed either before, so "is this saved" was a question
        // answered by saving.
        if (m_sceneManager) {
            ImGui::SameLine();
            ImGui::TextDisabled("|");
            ImGui::SameLine();
            const std::string file = std::filesystem::path(m_sceneManager->CurrentPath()).filename().string();
            ImGui::TextDisabled("%s%s", file.c_str(), m_sceneManager->IsDirty() ? " *" : "");
        }
        ImGui::Separator();
    }

    drawStatusBar();

    // Hotkeys. Suppressed whenever anything is routing keys to a text box, so
    // typing "Rock" into one no longer switches gizmo modes or wipes the scene.
    //
    // Two flags because there are two kinds of text box. io.WantTextInput
    // covers ImGui's own - the inspector's name field, the content browser's
    // filter. TextCaptureActive covers the HUD's, which ImGui has never heard
    // of: without it, typing an R or an S into a field the GAME drew would
    // still re-bind the gizmo and save the scene.
    const bool editing = !m_playMode || m_playMode->IsEditing();

    // Not while the Unsaved Changes question is open. A modal blocks the mouse and
    // not the keyboard: Delete deleted the selection behind it, Ctrl+Z undid, and
    // Ctrl+O replaced the action the question was about with a reload, so Discard
    // then did something other than what had been asked.
    if (!io.WantTextInput && !Input::TextCaptureActive() &&
        !ImGui::IsMouseDown(ImGuiMouseButton_Right) &&
        m_pendingGuarded == GuardedAction::None) {
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S)) {
            if (editing) {
                const auto result = m_sceneManager->Save(registry);
                SetStatus(result.message, !result.ok);
            } else {
                // See the File menu: the registry is the simulation's now.
                SetStatus("Stop before saving: Play is running over the scene, and Stop restores it.", true);
            }
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_O)) {
            if (editing) requestGuarded(registry, window, GuardedAction::Reload);
            else SetStatus("Stop before reloading.", true);
        }
        if (editing && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D)) {
            const entt::entity selected = m_hierarchyPanel.GetSelectedEntity();
            if (selected != entt::null && registry.valid(selected)) {
                std::size_t copied = 0;
                const entt::entity copy = duplicateEntity(registry, selected, &copied);
                if (copy != entt::null) {
                    m_hierarchyPanel.SetSelectedEntity(copy);
                    SetStatus(copied > 1 ? "Duplicated " + std::to_string(copied) + " entities." : "Duplicated.");
                }
            }
        }
        // Gated on edit mode, matching the Edit menu. Undo replaces the whole
        // registry, so running it mid-play wiped the simulating scene - and
        // because handleUndoRedo bails out during play, nothing rebalanced the
        // stacks afterwards and the history collapsed for good.
        if (editing && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z)) {
            // Ctrl+Shift+Z is the other half of the same muscle memory.
            const char* held = "Let go of the mouse button first.";
            if (io.KeyShift) {
                if (!Redo(registry)) SetStatus(buttonHeld() ? held : "Nothing to redo.");
            } else {
                if (!Undo(registry)) SetStatus(buttonHeld() ? held : "Nothing to undo.");
            }
        }
        if (editing && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y)) {
            if (!Redo(registry)) SetStatus(buttonHeld() ? "Let go of the mouse button first." : "Nothing to redo.");
        }
        // Gizmo mode shortcuts only in edit mode. During play they served no
        // purpose and the play camera's own W/A/S/D re-forced TRANSLATE on every
        // frame the key was held.
        if (editing && !io.KeyCtrl) {
            const bool keyW = ImGui::IsKeyPressed(ImGuiKey_W);
            const bool keyE = ImGui::IsKeyPressed(ImGuiKey_E);
            const bool keyR = ImGui::IsKeyPressed(ImGuiKey_R);
            if (keyW) m_inspectorPanel.SetGizmoOperation(ImGuizmo::TRANSLATE);
            if (keyE) m_inspectorPanel.SetGizmoOperation(ImGuizmo::ROTATE);
            if (keyR) m_inspectorPanel.SetGizmoOperation(ImGuizmo::SCALE);
            // C: the collider tool (card S22b). P: the path tool (card HU8). W, E and R take the viewport back to the transform gizmo, as they always switched it.
            m_tool = ViewportToolRules::AfterKeys(m_tool, keyW, keyE, keyR, ImGui::IsKeyPressed(ImGuiKey_C), ImGui::IsKeyPressed(ImGuiKey_P));

            // F frames the selection, Delete deletes it. Both existed as code
            // - EditorCamera::FocusOn, the hierarchy's deferred delete - and
            // neither had a key.
            const entt::entity selected = m_hierarchyPanel.GetSelectedEntity();
            if (selected != entt::null && registry.valid(selected)) {
                if (ImGui::IsKeyPressed(ImGuiKey_F)) focusSelected(registry, selected);
                if (ImGui::IsKeyPressed(ImGuiKey_Delete)) {
                    // The subtree (card S5): the panel deletes it at the end of its next render and reports how many went.
                    m_hierarchyPanel.RequestDelete(selected);
                }
            }
        }

        // The camera's keys (card S23), edit mode only (the editor camera is not what Play looks through). The keypad's 1, 3 and 7 are the
        // six views (Ctrl for the other side of each), 5 flips the projection, Home frames everything that is drawn and End drops the selection to the ground. None of these is a
        // letter, so a field that is being typed in never sees them (WantTextInput stands this whole block down).
        if (editing) {
            const auto axisKey = [&](ImGuiKey key, EditorCamera::AxisView side, EditorCamera::AxisView opposite) {
                if (ImGui::IsKeyPressed(key, false)) m_editorCamera.SetAxisView(io.KeyCtrl ? opposite : side);
            };
            axisKey(ImGuiKey_Keypad1, EditorCamera::AxisView::Front, EditorCamera::AxisView::Back);
            axisKey(ImGuiKey_Keypad3, EditorCamera::AxisView::Right, EditorCamera::AxisView::Left);
            axisKey(ImGuiKey_Keypad7, EditorCamera::AxisView::Top, EditorCamera::AxisView::Bottom);
            if (ImGui::IsKeyPressed(ImGuiKey_Keypad5, false)) m_editorCamera.SetOrthographic(!m_editorCamera.IsOrthographic());
            // Home and End are ImGui's navigation keys too (the hierarchy's first and last row), so the scene takes them only where the viewport is
            // being worked in; the keypad's keys above are nobody else's.
            const bool sceneKeys = Placement::SceneKeysApply(m_viewportHovered, m_viewportFocused);
            if (sceneKeys && !io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Home, false)) frameAll(registry);
            if (sceneKeys && !io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_End, false)) dropSelectedToGround(registry);
        }
    }

    // The dockspace is submitted AFTER the menu bar, toolbar and status
    // line, because DockSpace() consumes every remaining pixel of the
    // window. Anything drawn after it has no room and silently vanishes.
    if (io.ConfigFlags & ImGuiConfigFlags_DockingEnable) {
        dockspaceId = ImGui::GetID("MyDockSpace");

        // Layout construction must happen BEFORE DockSpace() and before any
        // panel is submitted. DockSpace() creates the node itself, so testing
        // for a missing node after calling it never fires, and building the
        // layout at the end of the frame leaves every window half-docked.
        // DockBuilderDockWindow works by name, so the windows need not exist.
        if (!m_defaultLayoutApplied && ImGui::DockBuilderGetNode(dockspaceId) == nullptr) {
            m_pendingLayoutPreset = 0;   // fresh install: build the default layout
        }
        if (m_pendingLayoutPreset >= 0) {
            buildLayout(dockspaceId, m_pendingLayoutPreset);
            m_pendingLayoutPreset = -1;
            m_defaultLayoutApplied = true;
        }

        ImGui::DockSpace(dockspaceId, ImVec2(0.0f, 0.0f), dockspaceFlags);
    }

    // 3. Render Hierarchy, Inspector, and Content Browser Panels
    m_hierarchyPanel.SetRegistry(registry);
    m_hierarchyPanel.OnImGuiRender();
    if (const std::size_t deleted = m_hierarchyPanel.ConsumeDeletedCount(); deleted > 0) {
        SetStatus(deleted == 1 ? std::string("Deleted 1 entity.")
                               : "Deleted " + std::to_string(deleted) + " entities.");
    }

    entt::entity selectedEntity = m_hierarchyPanel.GetSelectedEntity();
    // Whether the viewport is the 2D view, for the collider's Fit to mesh bounds (which leaves the depth alone there).
    m_inspectorPanel.SetViewIs2D(viewportCamera(registry).isOrthographic());
    m_inspectorPanel.OnImGuiRender(registry, selectedEntity);

    // The selected emitter's preview (X6): after the inspector, so a Play pressed this frame is stepped this frame, and by the selection as it
    // is NOW (the inspector may have deleted or deselected). Edit mode only; entering Play ends it (PlayMode::Play also resets every emitter).
    m_emitterPreview.Drive(registry, m_hierarchyPanel.GetSelectedEntity(), !m_playMode || m_playMode->IsEditing(), ImGui::GetIO().DeltaTime,
                           m_animationLibrary);

    if (const auto browserStatus = m_contentBrowserPanel.OnImGuiRender(); !browserStatus.empty()) {
        SetStatus(browserStatus, true);
    }

    if (const std::string inputMap = m_contentBrowserPanel.ConsumeInputMapClick(); !inputMap.empty()) {
        OpenInputMap(inputMap);
    }
    {
        bool inputMapError = false;
        if (const std::string said = m_inputMapPanel.OnImGuiRender(inputMapError); !said.empty()) SetStatus(said, inputMapError);
    }
    {
        // The AI Debugger (card HS9): it reads the registry and follows the hierarchy's selection.
        bool aiError = false;
        m_aiDebugPanel.Follow(registry, m_hierarchyPanel.GetSelectedEntity());
        if (const std::string said = m_aiDebugPanel.OnImGuiRender(registry, aiError); !said.empty()) SetStatus(said, aiError);
    }

    // HP2: the camera list; a click selects the camera, whose settings are the Inspector's.
    if (const entt::entity clickedCamera = m_cameraListPanel.OnImGuiRender(registry, m_hierarchyPanel.GetSelectedEntity()); clickedCamera != entt::null) {
        m_hierarchyPanel.SetSelectedEntity(clickedCamera);
    }

    if (const std::string data = m_contentBrowserPanel.ConsumeDataAssetClick(); !data.empty()) {
        OpenDataAsset(data);
    }
    {
        bool dataError = false;
        if (const std::string said = m_dataAssetPanel.OnImGuiRender(dataError); !said.empty()) SetStatus(said, dataError);
    }

    // A texture clicked in the browser opens in the Texture Import panel (S15), which writes the .meta beside it on Apply.
    if (const std::string texture = m_contentBrowserPanel.ConsumeTextureClick(); !texture.empty()) {
        std::string openError;
        if (!m_textureImportPanel.Open(texture, openError)) SetStatus(openError, true);
    }
    {
        bool importError = false;
        if (const std::string said = m_textureImportPanel.OnImGuiRender(importError); !said.empty()) SetStatus(said, importError);
    }

    // Clicking a material in the browser assigns it to whatever is selected.
    // The browser reports the click and the editor owns the selection, so
    // neither has to know about the other.
    if (const std::string clicked = m_contentBrowserPanel.ConsumeMaterialClick(); !clicked.empty()) {
        if (m_materialLibrary && selectedEntity != entt::null && registry.valid(selectedEntity)) {
            if (MaterialSystem::Assign(registry, selectedEntity, *m_materialLibrary, clicked)) {
                SetStatus("Assigned " + clicked + ".");
            } else {
                SetStatus("Could not load " + clicked + ".", true);
            }
        } else {
            SetStatus("Select an entity first, then click a material to assign it.");
        }
    }

    // Save as Prefab, from the hierarchy row's context menu.
    if (const entt::entity toSave = m_hierarchyPanel.ConsumePrefabSaveRequest();
        toSave != entt::null && registry.valid(toSave)) {
        // Named after the tag, so a prefab is findable in the browser without
        // a save dialog the editor does not have. Non-filename characters are
        // stripped rather than rejected: a tag is free-form text.
        std::string name = "Prefab";
        if (const auto* tag = registry.try_get<TagComponent>(toSave); tag && !tag->tag.empty()) {
            name.clear();
            for (const char c : tag->tag) {
                const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                  (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ' ';
                name += safe ? c : '_';
            }
            if (name.empty()) name = "Prefab";
        }

        // A name nothing holds yet. Two entities tagged "Cube" wrote over the
        // same file, the second silently replacing the first.
        std::string path = "assets/prefabs/" + name + ".prefab";
        std::error_code exists;
        for (int n = 2; std::filesystem::exists(path, exists) && n < 1000; ++n) {
            path = "assets/prefabs/" + name + "_" + std::to_string(n) + ".prefab";
        }
        // The entity and everything under it (card S5): a tree prefab for an entity with children, and the message says how many
        // entities it holds ("Saved prefab to ... (N entities)."). A root that hangs from a parent is saved where it stands.
        const auto result = PrefabSerializer::SavePrefab(registry, toSave, path);
        SetStatus(result.message, !result.ok);
    }

    // Double-clicking a .prefab tile places it.
    if (const std::string scene = m_contentBrowserPanel.ConsumeSceneClick(); !scene.empty()) {
        if (editing) requestGuarded(registry, window, GuardedAction::Load, scene);
        else SetStatus("Stop before opening a scene.", true);
    }

    if (const std::string prefab = m_contentBrowserPanel.ConsumePrefabClick(); !prefab.empty()) {
        SerializationResult result;
        const entt::entity placed = PrefabSerializer::InstantiatePrefab(registry, prefab, &result);
        SetStatus(result.message, !result.ok);
        if (placed != entt::null) {
            // In front of the editor camera, not at the position the prefab
            // was saved from. A clone that lands exactly on top of its
            // original is invisible, and double-clicking a prefab then looks
            // like it did nothing at all.
            if (auto* transform = registry.try_get<TransformComponent>(placed)) {
                const CameraComponent& camera = m_editorCamera.Get();
                transform->position = camera.position + camera.front * 6.0f;
            }

            m_hierarchyPanel.SetSelectedEntity(placed);
            // Placing an entity is an edit like any other. Without this the
            // scene text changes and handleUndoRedo picks it up on the next
            // settled frame anyway - but recording it here means the step
            // exists before anything else can be done to the new entity.
            // And an edit the disk has not seen: the star and the question before a
            // reload are made of exactly this call.
            if (m_history.CommitIfChanged(registry) && m_sceneManager) m_sceneManager->MarkDirty();
        }
    }

    TimeTravelDebugger::RenderImGuiPanel(registry);

    // 4. Game Viewport Window displaying Offscreen Texture
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    m_gridLinesLastFrame = 0;   // set again below when the viewport is drawn and its view takes a grid
    const bool viewportVisible = ImGui::Begin("Viewport");

    // Sampled here rather than from io.WantCaptureMouse, which is true
    // everywhere inside an ImGui window and therefore true across the whole
    // viewport.
    m_viewportHovered = viewportVisible && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
    m_viewportFocused = viewportVisible && ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);

    if (viewportVisible && m_offscreenPass) {
        const ImVec2 viewportPanelSize = ImGui::GetContentRegionAvail();

        if (viewportPanelSize.x >= 1.0f && viewportPanelSize.y >= 1.0f) {
            m_desiredViewportWidth = static_cast<uint32_t>(viewportPanelSize.x);
            m_desiredViewportHeight = static_cast<uint32_t>(viewportPanelSize.y);

            // The scene rasterises into the offscreen target, not the OS window,
            // so the camera's aspect ratio has to come from this panel. Taking it
            // from the window squashed everything by ~14% at the default layout.
            const float aspect = viewportPanelSize.x / viewportPanelSize.y;
            m_editorCamera.SetAspect(aspect);
            m_editorCamera.SetViewportHeight(viewportPanelSize.y);
            if (const auto camEntity = FindPrimaryCamera(registry); camEntity != entt::null) {
                registry.get<CameraComponent>(camEntity).aspect = aspect;
            }
        }

        // Exact top-left of the image in screen space; used to convert mouse
        // position into viewport-local coordinates for picking and the gizmo.
        const ImVec2 viewportPos = ImGui::GetCursorScreenPos();

        ImGui::Image(m_offscreenPass->GetTextureID(), viewportPanelSize);

        // Read here, while the image is still the last item. The overlay
        // below is its own window, so a pointer over one of its buttons is
        // not over the image - which is what keeps a brush stroke from
        // landing on the cell under a tool button.
        const bool imageHovered = ImGui::IsItemHovered();

        // The viewport takes what the content browser drags (card S23). Right after the image, which the target is attached to, and only while
        // editing: Play is the simulation's registry, and Stop would revert a placement.
        if (!m_playMode || m_playMode->IsEditing()) acceptViewportDrop(registry, viewportPos, viewportPanelSize);

        // After the image, so it draws over it rather than under.
        drawViewportOverlay(viewportPos, viewportPanelSize);

        // The game's own UI, drawn against the viewport rather than the window,
        // so a HUD authored here lands in the same place when the game ships.
        // Live only while the viewport owns the mouse, and never while a gizmo
        // is being dragged: a menu button under the gizmo would otherwise
        // swallow the drag, and clicking through a panel that happens to
        // overlap the viewport would press a button the user cannot see.
        const bool uiOwnsPointer = m_viewportHovered && !ImGuizmo::IsUsing();

        // Same camera choice as the game-mode path above, and for the same
        // reason: a world-space label has to be projected through whatever
        // camera drew the frame it is being drawn over.
        const CameraComponent* uiCamera = &m_editorCamera.Get();
        if (m_playMode && !m_playMode->IsEditing()) {
            if (const auto camEntity = FindPrimaryCamera(registry); camEntity != entt::null) {
                uiCamera = &registry.get<CameraComponent>(camEntity);
            }
        }
        const glm::mat4 uiViewProj =
            uiCamera->getProjectionMatrix() * uiCamera->getViewMatrix();

        const UIRect gameRect{ glm::vec2(viewportPos.x, viewportPos.y),
                               glm::vec2(viewportPos.x + viewportPanelSize.x,
                                         viewportPos.y + viewportPanelSize.y) };

        // The same publication the game-mode path makes, and the reason it is
        // in both: a game running inside the editor has to see the PANEL, not
        // the window. The origin here is most of the way across the screen,
        // and a layer that assumed zero would unproject every click to a point
        // that is off by exactly the inspector's width.
        //
        // `uiOwnsPointer` rather than mere containment: a point inside the
        // viewport rectangle can still be under a floating tool window or a
        // gizmo being dragged, and a game acting on that click would be acting
        // on one the person meant for the editor.
        registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{ gameRect, uiOwnsPointer });

        // The navigation's input (S14, stage 4), only while a game is playing in a viewport that has the keyboard: in edit mode the arrow keys are the editor's (the
        // camera, a nudge), and a pad's A must not press a button the author is placing.
        UIInput::SetNavigationFrameTime(registry, ImGui::GetIO().DeltaTime);
        UIInput::PublishNavigationInput(registry, m_viewportFocused && m_playMode && !m_playMode->IsEditing());

        UISystem::Render(registry, gameRect,
                         uiPointer(uiOwnsPointer),
                         // FOCUS, not hover: moving the pointer off the viewport
                         // while typing must not lose half a name.
                         uiKeyboard(m_viewportFocused),
                         uiViewProj);
        DrawAiLabels(registry, uiViewProj, gameRect, *ImGui::GetWindowDrawList());

        // The collider tool (card S22b), when it is the viewport's tool: it draws the selected collider and runs its handles BEFORE the
        // click below is acted on, because a click on a handle is the start of a drag and never a pick. Play shows the outline and no
        // handles (Stop would revert what they wrote). It submits no ImGui item, so the image is still the last item here.
        //
        // Alt + the left button orbits the editor camera (card S23, perspective, edit mode): that press is the camera's, so it neither picks, paints a
        // tile nor starts a handle of either tool. ImGuizmo is switched off for it in RenderGizmo. The selection's centre is also handed to the camera
        // each frame: it is what an orbit turns about and a dolly runs toward (the next frame's Update reads it).
        const bool editingForCamera = !m_playMode || m_playMode->IsEditing();
        const bool altOrbit = editingForCamera && io.KeyAlt && !m_editorCamera.IsOrthographic();
        if (glm::vec3 selectionCentre(0.0f); editingForCamera && Placement::SelectionCentre(registry, selectedEntity, selectionCentre)) {
            m_editorCamera.SetPivotHint(selectionCentre);
        } else {
            m_editorCamera.ClearPivotHint();
        }

        // The XY grid of the 2D view (card S23), through WorldShapes like every other line the world shows: the depth-tested list, cleared by the renderer
        // in the frame it draws. Only here, in the editor's viewport while editing: Play, a packaged game (BuildUI hands a game to its own view and returns before this half) and
        // the --screenshot of a game never see it. Its step is the snap step's X and Y, so the lines are the lattice a snapped move lands on.
        m_gridLinesLastFrame = 0;
        if (Placement::GridVisible(editingForCamera, m_gameMode, m_viewGrid, m_editorCamera.Get())) {
            if (auto** shapeSlot = registry.ctx().find<WorldShapes*>(); shapeSlot != nullptr && *shapeSlot != nullptr) {
                const glm::vec3& step = m_inspectorPanel.GetGizmoSettings().snap.step;
                m_gridLinesLastFrame = Placement::EmitXYGrid(**shapeSlot, m_editorCamera.Get(), glm::vec2(step.x, step.y));
            }
        }

        bool colliderOwnsClick = false;
        if (m_tool == ViewportTool::Collider) {
            const bool editingNow = !m_playMode || m_playMode->IsEditing();
            // The handles are projected through the camera a click is (pickingCamera), so they sit on what the picture shows (the review of S16: through the raw
            // camera a rig's fit and snap put them off the drawn object).
            const CameraComponent handleCamera = pickingCamera(registry);
            m_colliderGizmo.Draw(registry, selectedEntity, handleCamera, viewportPos, viewportPanelSize, editingNow, imageHovered && !altOrbit);
            colliderOwnsClick = m_colliderGizmo.OwnsPointer();
        } else {
            m_colliderGizmo.Cancel();
        }

        // The path tool (card HU8), in the same place and for the same reason: a click on a point is the start of a drag and never a pick.
        bool splineOwnsClick = false;
        if (m_tool == ViewportTool::Path) {
            const bool editingNow = !m_playMode || m_playMode->IsEditing();
            const Placement::SnapSettings& snap = m_inspectorPanel.GetGizmoSettings().snap;
            const glm::vec3 step = Placement::SnapActive(snap, io.KeyCtrl) ? snap.step : glm::vec3(0.0f);
            m_splineGizmo.Draw(registry, selectedEntity, pickingCamera(registry), viewportPos, viewportPanelSize, editingNow, imageHovered && !altOrbit, step);
            splineOwnsClick = m_splineGizmo.OwnsPointer();
        } else {
            m_splineGizmo.Cancel();
        }

        // The 2D camera rig's overlay (S16): for a selected camera that has one, the dead zone, the bounds, the view and the target. It draws into the
        // same draw list and submits no item, and draws nothing for any other selection.
        CameraRigGizmo::Draw(registry, selectedEntity, pickingCamera(registry), viewportPos, viewportPanelSize);

        // The tilemap brush takes the click when it is on. Dragging keeps
        // painting, one cell per frame the pointer is over a new one, and the
        // whole stroke is one undo step because handleUndoRedo waits for the
        // button to come up before it commits.
        //
        // A press that began on the game's own UI (a HUD button, a field, a panel that blocks: UIInput::PointerOwner, decided before the frame's ticks) is that
        // element's: it neither picks the world object behind it nor paints a tile (S14). A stroke that began in the world and crosses a button is not "owned", so
        // it keeps painting.
        const bool uiOwnsTheClick = UIInput::PointerOwner(registry).owned;
        const bool brushOwnsClick =
            !colliderOwnsClick && !splineOwnsClick && paintTiles(registry, selectedEntity, imageHovered && !uiOwnsTheClick, altOrbit, viewportPos, viewportPanelSize);

        // ImGuizmo's "over" is the transform gizmo's, and is only meaningful while that is the tool (it keeps its last answer when it is not
        // called): ViewportToolRules::ClickPicks says whether this click picks.
        if (ViewportToolRules::ClickPicks(brushOwnsClick, colliderOwnsClick || splineOwnsClick, ImGui::IsItemClicked(ImGuiMouseButton_Left) && !uiOwnsTheClick && !altOrbit, m_tool, ImGuizmo::IsOver())) {
            const ImVec2 mousePos = ImGui::GetMousePos();
            const glm::vec2 localMouse(mousePos.x - viewportPos.x, mousePos.y - viewportPos.y);

            {
                const CameraComponent camera = pickingCamera(registry);
                const Ray ray = Raycast::ScreenPointToRay(
                    localMouse, glm::vec2(viewportPanelSize.x, viewportPanelSize.y), camera);
                // An invisible trigger volume is selectable exactly when it is visible: while Debug Draw > Colliders is on.
                const entt::entity picked = Raycast::PickEntity(registry, ray, ViewportToolRules::PickOptionsFor(registry));
                m_hierarchyPanel.SetSelectedEntity(picked);
                selectedEntity = picked;
            }
        }

        // The gizmo-mode buttons moved into drawViewportOverlay, which draws
        // them as icons in a floating panel rather than as a row of labelled
        // buttons pinned to the image with a hardcoded cursor position.

        // The transform gizmo, unless the collider tool is the tool: that removes any arbitration between two sets of handles.
        if (ViewportToolRules::DrawsTransformGizmo(m_tool)) {
            const CameraComponent camera = pickingCamera(registry);
            m_inspectorPanel.RenderGizmo(registry, selectedEntity, camera, viewportPos, viewportPanelSize);
        } else {
            // Not called, so ImGuizmo would never see the button of a drag it was in the middle of let go of (C pressed with it down).
            ViewportToolRules::ReleaseTransformGizmo();
        }
    }

    ImGui::End();
    ImGui::PopStyleVar();

    // 5. Engine Statistics Panel
    ImGui::Begin("Engine Statistics");
    const float fps = io.Framerate;

    // io.DeltaTime, not 1000/io.Framerate. io.Framerate is ImGui's own mean
    // over the last 60 frames, so feeding it to the graph plotted a smoothed
    // series and then smoothed it again - a 100 ms stall arrived as a 1.7 ms
    // bump, under a comment promising that hitches stayed visible. The raw
    // per-frame delta is the only series that can contain one.
    const float frameTime = io.DeltaTime * 1000.0f;

    // storage<entt::entity>().size() counts released entities too, because EnTT
    // uses swap_only deletion. free_list() is the live count.
    const auto& entityStorage = registry.storage<entt::entity>();
    const auto entityCount = static_cast<uint32_t>(entityStorage.free_list());

    // Rolling history. The instantaneous number swings by several milliseconds
    // frame to frame, which reads as noise; the shape over two seconds is the
    // part that actually tells you something.
    m_frameTimes[m_frameTimeCursor] = frameTime;
    m_frameTimeCursor = (m_frameTimeCursor + 1) % kFrameHistory;
    m_smoothedFrameTime = m_smoothedFrameTime == 0.0f
                        ? frameTime
                        : m_smoothedFrameTime * 0.92f + frameTime * 0.08f;

    float worstFrame = 0.0f;
    for (const float sample : m_frameTimes) worstFrame = std::max(worstFrame, sample);

    ImGui::Text("Graphics API:    Vulkan 1.2 (VMA 3.1)");
    ImGui::Text("Frame Time:      %.2f ms", static_cast<double>(m_smoothedFrameTime));
    ImGui::Text("Framerate:       %.1f FPS", fps);

    // Scaled to the worst frame in the window rather than a fixed ceiling, so a
    // hitch is visible instead of being flattened against the top.
    ImGui::PushStyleColor(ImGuiCol_FrameBg, Brand::Bg0);
    ImGui::PlotLines("##frametime", m_frameTimes, kFrameHistory, m_frameTimeCursor,
                     nullptr, 0.0f, std::max(worstFrame * 1.15f, 4.0f),
                     ImVec2(-1.0f, 34.0f));
    ImGui::PopStyleColor();
    // Every live entity, switched off or not: the old label, "Active Entities", would now be ambiguous.
    if (const std::size_t inactive = Activation::InactiveCount(registry); inactive > 0) {
        ImGui::Text("Entities: %u (%zu inactive)", entityCount, inactive);
    } else {
        ImGui::Text("Entities: %u", entityCount);
    }
    if (m_offscreenPass) {
        ImGui::Text("Viewport Res:    %ux%u", m_offscreenPass->GetWidth(), m_offscreenPass->GetHeight());
    }

    ImGui::Separator();
    Theme::SectionLabel(ICON_FA_CLOCK "  CPU FRAME");
    {
        // Measured, not apportioned: these are the phases Run() executes in
        // sequence, each bracketed where it is called. They do not sum to the
        // frame time - present, the swap and the driver's own work are outside
        // every zone - so the total is shown rather than implied.
        double measured = 0.0;
        for (std::size_t i = 0; i < Profiler::kZoneCount; ++i) {
            measured += Profiler::Milliseconds(static_cast<ProfileZone>(i));
        }

        for (std::size_t i = 0; i < Profiler::kZoneCount; ++i) {
            const auto zone = static_cast<ProfileZone>(i);
            const double ms = Profiler::Milliseconds(zone);

            // Zones that cost nothing this frame are dimmed rather than hidden:
            // a row that vanishes is a row nobody notices coming back.
            if (ms < 0.005) {
                ImGui::TextDisabled("%-16s   --", Profiler::Name(zone));
            } else {
                ImGui::Text("%-16s %5.2f ms", Profiler::Name(zone), ms);
            }
        }
        ImGui::Separator();
        ImGui::Text("%-16s %5.2f ms", "Measured", measured);
    }

    // GPU time per pass, when the timers are on (--gpu-timers or the manifest's gpuTimers). Its own section: this is the
    // GPU's clock, read two frames late, and it overlaps the CPU rows above rather than adding to them.
    if (m_gpuTimings) {
        if (m_gpuTimings->valid) m_lastGpuTimings = *m_gpuTimings;
        ImGui::Separator();
        Theme::SectionLabel(ICON_FA_MICROCHIP "  GPU PASSES");
        if (m_lastGpuTimings.valid) {
            for (std::size_t i = 0; i < kGpuZoneCount; ++i) {
                const float ms = m_lastGpuTimings.ms[i];
                if (ms < 0.005f) {
                    ImGui::TextDisabled("%-16s   --", GpuZoneName(static_cast<GpuZone>(i)));
                } else {
                    ImGui::Text("%-16s %5.2f ms", GpuZoneName(static_cast<GpuZone>(i)), static_cast<double>(ms));
                }
            }
            ImGui::TextDisabled("of frame %llu, read two frames late",
                                static_cast<unsigned long long>(m_lastGpuTimings.frame));
        } else {
            ImGui::TextDisabled("No timestamp read yet");
        }
    }

    ImGui::Separator();
    Theme::SectionLabel(ICON_FA_MICROCHIP "  JOBS");
    if (JobSystem::IsInitialized()) {
        ImGui::Text("Workers: %u", JobSystem::ThreadCount());
    } else {
        ImGui::TextDisabled("Single-threaded");
    }

    ImGui::Separator();
    Theme::SectionLabel(ICON_FA_CUBES "  PHYSICS");
    ImGui::Text("Contacts: %u  (%u trigger)", m_contactCount, m_triggerCount);
    if (m_simCounts) {
        // The step's own numbers (SimCounts): what it gathered and what it found, which a contact count alone does not say.
        ImGui::Text("Bodies: %u  (%u static, %u kinematic, %u awake, %u asleep)", m_simCounts->colliders,
                    m_simCounts->staticBodies, m_simCounts->kinematicBodies, m_simCounts->awakeBodies,
                    m_simCounts->sleepingBodies);
        ImGui::Text("Pairs: %u  Contact points: %u  Joints: %u", m_simCounts->broadphasePairs,
                    m_simCounts->contactPoints, m_simCounts->joints);
    }
    // What the debug view drew on the PREVIOUS frame: the renderer clears the shapes once it has used them, and this panel is
    // built before the view is emitted.
    if (const auto* debugView = registry.ctx().find<DebugDrawSettings>(); debugView != nullptr && debugView->Any()) {
        if (const auto* drawn = registry.ctx().find<DebugDrawStats>()) {
            ImGui::Text("%u debug lines, %u dropped", drawn->TotalLines(), drawn->droppedVertices);
        }
    }

    drawSoundSection();
    drawResourceSection(registry);

    ImGui::Separator();
    Theme::SectionLabel(ICON_FA_EYE "  CULLING");
    ImGui::Text("Scene:  %u drawn / %u culled", m_renderStats.drawn, m_renderStats.culled);
    // The skipped count belongs beside the other two, not instead of them.
    // Once depth passes started being skipped, a still scene showed
    // "Shadow: 0 drawn / 0 culled" - which is what a broken shadow pass looks
    // like, and there is no other signal that the pass ran at all.
    ImGui::Text("Shadow: %u drawn / %u culled / %u of %u passes skipped",
                m_renderStats.shadowDrawn, m_renderStats.shadowCulled,
                m_renderStats.shadowPassesSkipped, m_renderStats.shadowPasses);

    ImGui::Separator();
    Theme::SectionLabel(ICON_FA_CODE "  SCRIPT HOST");
    if (m_pluginLoaded) {
        ImGui::TextColored(ImVec4(0.55f, 0.85f, 0.60f, 1.0f), "Plugin loaded");
        ImGui::Text("Reloads:         %u", m_scriptReloadCount);
    } else {
        ImGui::TextDisabled("Built-in scripts only");
    }
    if (!m_scriptHostStatus.empty()) {
        ImGui::TextWrapped("%s", m_scriptHostStatus.c_str());
    }
    // Rebuild the plugin with the CMake that configured this build; its lines go to the Console, and the plugin reloads by itself when the file is written.
    if (!m_pluginBuild) m_pluginBuild = FindPluginBuild(ExecutablePath().parent_path());
    const bool building = m_scriptRebuild.IsBuilding();
    ImGui::BeginDisabled(building || m_pluginBuild->argv.empty());
    if (ImGui::Button(building ? "Building..." : "Rebuild scripts")) m_scriptRebuild.Start(*m_pluginBuild);
    ImGui::EndDisabled();
    if (m_pluginBuild->argv.empty()) {
        ImGui::TextWrapped("%s", m_pluginBuild->reason.c_str());
    } else if (!building) {
        const std::string result = m_scriptRebuild.LastResult();
        if (!result.empty()) {
            const ImVec4 colour = m_scriptRebuild.LastSucceeded() ? ImVec4(0.55f, 0.85f, 0.60f, 1.0f) : ImVec4(0.95f, 0.45f, 0.45f, 1.0f);
            ImGui::TextColored(colour, "%s", result.c_str());
        }
    }
    ImGui::End();

    // 6. Camera Preview Window (Picture-in-Picture)
    ImGui::Begin("Camera Preview");
    ImGui::TextDisabled("Mirrors the active viewport camera.");
    ImGui::Separator();
    if (m_offscreenPass) {
        ImGui::Image(m_offscreenPass->GetTextureID(), ImVec2(240, 135));
    }
    ImGui::End();

    // 7. Console
    //
    // The engine's diagnostics used to exist only on a terminal, which a
    // packaged game does not have and an editor user is not looking at. Every
    // message explaining why an entity will not move, why a surface is
    // untextured or why an asset failed to load went somewhere nobody reads.
    // Begin is false when the panel is hidden behind a tab or collapsed, and then nothing is copied out of the log (Snapshot is a copy of up to 2048 entries).
    // What is shown and how it collapses is core/ConsoleView.hpp's, held by test_log; this draws it.
    if (ImGui::Begin("Console")) {
        ImGui::Checkbox("Trace", &m_consoleShowTrace);
        ImGui::SameLine();
        ImGui::Checkbox("Info", &m_consoleShowInfo);
        ImGui::SameLine();
        ImGui::Checkbox("Warnings", &m_consoleShowWarnings);
        ImGui::SameLine();
        ImGui::Checkbox("Errors", &m_consoleShowErrors);
        ImGui::SameLine();
        ImGui::Checkbox("Time", &m_consoleShowTime);
        ImGui::SameLine();
        ImGui::Checkbox("Collapse", &m_consoleCollapse);
        ImGui::SameLine();
        ImGui::Checkbox("Scroll", &m_consoleAutoScroll);
        ImGui::SameLine();
        if (ImGui::Button("Clear")) Log::Clear();
        ImGui::SameLine();
        const bool copy = ImGui::Button("Copy");

        const auto entries = Log::Snapshot();
        ImGui::SetNextItemWidth(180.0f);
        if (ImGui::BeginCombo("##consolecategory", m_consoleCategory.empty() ? "All categories" : m_consoleCategory.c_str())) {
            if (ImGui::Selectable("All categories", m_consoleCategory.empty())) m_consoleCategory.clear();
            for (const std::string& category : ConsoleView::Categories(entries)) {
                if (ImGui::Selectable(category.c_str(), category == m_consoleCategory)) m_consoleCategory = category;
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        m_consoleFilter.Draw("##consolefilter", -1.0f);

        ConsoleView::Filter filter;
        filter.trace = m_consoleShowTrace;
        filter.info = m_consoleShowInfo;
        filter.warning = m_consoleShowWarnings;
        filter.error = m_consoleShowErrors;
        filter.category = m_consoleCategory;
        filter.collapse = m_consoleCollapse;
        const auto rows = ConsoleView::BuildRows(entries, filter, [this](const std::string& line) { return m_consoleFilter.PassFilter(line.c_str()); });
        if (copy) ImGui::SetClipboardText(ConsoleView::Text(entries, rows, m_consoleShowTime).c_str());

        ImGui::Separator();
        if (const std::size_t dropped = Log::DroppedCount(); dropped > 0) {
            // A console that has lost history says so, rather than quietly
            // starting mid-story and looking complete.
            ImGui::TextDisabled("%zu earlier message(s) dropped from the buffer.", dropped);
        }

        ImGui::BeginChild("##consolescroll", ImVec2(0, 0), false,
                          ImGuiWindowFlags_HorizontalScrollbar);
        for (const ConsoleView::Row& row : rows) {
            const Log::Entry& entry = entries[row.index];
            ImVec4 colour = Brand::TextDim;
            if (entry.level == Log::Level::Error)        colour = ImVec4(1.0f, 0.45f, 0.40f, 1.0f);
            else if (entry.level == Log::Level::Warning) colour = Brand::Amber;

            const std::string line = ConsoleView::FormatRow(entry, row.count, m_consoleShowTime);
            ImGui::PushStyleColor(ImGuiCol_Text, colour);
            ImGui::TextUnformatted(line.c_str());
            ImGui::PopStyleColor();
        }
        // Only when already at the bottom, so scrolling back to read something
        // is not yanked away by the next frame's log line.
        if (m_consoleAutoScroll && ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) {
            ImGui::SetScrollHereY(1.0f);
        }
        ImGui::EndChild();
    }
    ImGui::End();

    // The unsaved-changes question, before Save As below.
    if (m_openUnsavedPopup) {
        ImGui::OpenPopup("Unsaved Changes");
        m_openUnsavedPopup = false;
    }
    if (ImGui::BeginPopupModal("Unsaved Changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s has changes that are not saved.", m_sceneManager->CurrentPath().c_str());
        // Exit is the one action still offered while Play runs, and the registry
        // is then the simulation's, not the file's: Save would write a thousand
        // ticks of physics over the scene. Stop first, or discard.
        const bool canSave = !m_playMode || m_playMode->IsEditing();
        if (!canSave) ImGui::TextDisabled("Play is running. Stop to save; the edits are held until then.");
        ImGui::Spacing();
        ImGui::BeginDisabled(!canSave);
        if (ImGui::Button("Save", ImVec2(110, 0))) {
            const auto result = m_sceneManager->Save(registry);
            SetStatus(result.message, !result.ok);
            if (result.ok) {
                performGuarded(registry, window);
            } else {
                m_pendingGuarded = GuardedAction::None;
                m_pendingGuardedPath.clear();
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Discard", ImVec2(110, 0))) {
            performGuarded(registry, window);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(110, 0))) {
            m_pendingGuarded = GuardedAction::None;
            m_pendingGuardedPath.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    // Closed some way the buttons do not cover (Escape): the question is over and
    // so is the action it was about, or every guarded action would be ignored from
    // here on and the hotkeys would stay off.
    if (m_pendingGuarded != GuardedAction::None && !m_openUnsavedPopup &&
        !ImGui::IsPopupOpen("Unsaved Changes")) {
        m_pendingGuarded = GuardedAction::None;
        m_pendingGuardedPath.clear();
    }

    // Save As. A modal rather than a menu field so the path is committed by an
    // explicit press: typing into a live field would rename the open scene on
    // every keystroke.
    if (m_showSaveAs) {
        ImGui::OpenPopup("Save Scene As");
        m_showSaveAs = false;
    }
    if (ImGui::BeginPopupModal("Save Scene As", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        static char pathBuffer[512] = {};
        if (pathBuffer[0] == '\0') {
            const std::string& current = m_sceneManager->CurrentPath();
            const size_t n = std::min(current.size(), sizeof(pathBuffer) - 1);
            std::memcpy(pathBuffer, current.data(), n);
        }
        ImGui::TextDisabled("Relative to the project root.");
        ImGui::SetNextItemWidth(420.0f);
        ImGui::InputText("##saveaspath", pathBuffer, sizeof(pathBuffer));

        if (ImGui::Button("Save", ImVec2(120, 0))) {
            const auto result = m_sceneManager->SaveAs(registry, pathBuffer);
            SetStatus(result.message, !result.ok);
            pathBuffer[0] = '\0';
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0))) {
            pathBuffer[0] = '\0';
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // Export (X5): a preset of export_presets.json, run over the open scene. What happened goes to the status line.
    {
        bool exportError = false;
        const std::string said = m_exportDialog.OnImGuiRender(m_sceneManager ? m_sceneManager->CurrentPath() : std::string(), exportError);
        if (!said.empty()) SetStatus(said, exportError);
    }

    // Import Tiled Map (S35). A path to a Tiled JSON map, relative to the project root; the tilesets and images it names are looked for beside it. The importer is the only
    // place a file is read and it treats the file as hostile (core/TiledImport.hpp): what it refuses is said in the status line, naming the layer or tileset, and nothing is
    // made. What it makes is ordinary entities, one per layer and tileset and chunk, and it is one undo step like any other edit of the scene.
    if (m_showImportTiled) {
        ImGui::OpenPopup("Import Tiled Map");
        m_showImportTiled = false;
    }
    if (ImGui::BeginPopupModal("Import Tiled Map", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        static char mapPath[512] = {};
        static float pixelsPerUnit = 16.0f;
        ImGui::TextDisabled("A Tiled map saved as JSON (.tmj or .json), relative to the project root.");
        ImGui::TextDisabled("Orthogonal and finite; tilesets embedded or .tsj files beside it; zlib or plain base64 or CSV layers.");
        ImGui::SetNextItemWidth(420.0f);
        ImGui::InputText("##tiledpath", mapPath, sizeof(mapPath));
        ImGui::DragFloat("Pixels per unit", &pixelsPerUnit, 0.5f, 1.0f, 1024.0f);
        if (ImGui::Button("Import", ImVec2(120, 0))) {
            std::string text;
            {
                std::ifstream in(mapPath, std::ios::binary | std::ios::ate);
                const std::streamoff size = in ? static_cast<std::streamoff>(in.tellg()) : -1;
                if (size >= 0 && static_cast<uint64_t>(size) <= TiledImport::kMaxJsonBytes) {
                    text.resize(static_cast<size_t>(size));
                    in.seekg(0);
                    in.read(text.data(), size);
                }
            }
            if (text.empty()) {
                SetStatus(std::string("Import Tiled Map: '") + mapPath + "' could not be read (missing, empty or over the size cap).", true);
            } else {
                TiledImport::Map imported;
                std::string error;
                const std::string directory = std::filesystem::path(mapPath).parent_path().generic_string();
                if (!TiledImport::Parse(text, directory, imported, error)) {
                    SetStatus("Import Tiled Map: " + error, true);
                } else {
                    TiledImport::Options options;
                    options.pixelsPerUnit = pixelsPerUnit;
                    const auto made = TiledImport::Instantiate(registry, imported, options);
                    if (!made.empty()) m_hierarchyPanel.SetSelectedEntity(made.front());
                    SetStatus("Imported " + std::to_string(imported.layers.size()) + " tile layer(s) as " + std::to_string(made.size()) + " tilemap entit" + (made.size() == 1 ? "y" : "ies") + ".");
                }
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    if (m_showDemoWindow) {
        ImGui::ShowDemoWindow(&m_showDemoWindow);
    }

    // What "Selected only" in the debug view draws (View > Debug Draw): written after every panel has had its say, since the view is
    // emitted after the UI is built (SupersonicApp), so it follows the selection on the frame it changes.
    if (auto* debugDraw = registry.ctx().find<DebugDrawSettings>()) debugDraw->selected = m_hierarchyPanel.GetSelectedEntity();

    // Recorded last, after every panel has had its say, so one frame of
    // editing is one undo step.
    handleUndoRedo(registry);

    ImGui::End(); // End DockSpace
}

void EditorLayer::drawResourceSection(entt::registry& registry) {
    auto* const* control = registry.ctx().find<ResourceControl*>();
    if (control == nullptr) return;
    ImGui::Separator();
    if (!Theme::SectionHeader(ICON_FA_CUBE "  RESOURCES", false)) return;

    if (const double now = ImGui::GetTime(); now >= m_resourceDue) {
        m_resourceDue = now + 0.5;
        (*control)->RequestReport();
    }
    constexpr double kMiB = 1024.0 * 1024.0;
    if (const ResourceReport* report = (*control)->LastReport()) {
        for (size_t i = 0; i < kResourceKindCount; ++i) {
            const ResourceTotals& totals = report->summary.kinds[i];
            const std::string_view name = ResourceKindName(static_cast<ResourceKind>(i));
            ImGui::Text("%-11.*s %zu, %.1f MiB (%zu unused)", static_cast<int>(name.size()), name.data(), totals.count,
                        static_cast<double>(totals.bytes) / kMiB, totals.unreferenced);
        }
        for (const MemoryHeapFigure& heap : report->memory.heaps) {
            ImGui::Text("Heap %u%s: %.0f of %.0f MiB", heap.index, heap.deviceLocal ? " (device)" : "",
                        static_cast<double>(heap.usageBytes) / kMiB, static_cast<double>(heap.budgetBytes) / kMiB);
        }
        ImGui::TextDisabled("%s", report->memory.driverBudget ? "The driver's figures" : "Estimated");
    }
    if (ImGui::Button("Unload unused")) {
        (*control)->Trim();
        m_resourceDue = 0.0;
    }
}

void EditorLayer::drawSoundSection() {
    if (!m_audioEngine) return;
    ImGui::Separator();
    // Open by itself once something has been heard (and left as the person left it after that).
    if (!Theme::SectionHeader(ICON_FA_VOLUME "  SOUND", m_audioEngine->PeakVoices() > 0)) return;

    if (const double now = ImGui::GetTime(); now >= m_audioDue) {
        m_audioDue = now + 0.1;
        m_audioShown = m_audioEngine->Diagnostics();
    }
    const AudioDiagnostics& audio = m_audioShown;
    if (!audio.available) {
        ImGui::TextWrapped("No output: %s", audio.status.c_str());
        return;
    }

    // The master's level, after the clamp: the bar is the peak of the last block, and the words beside it are the peak and the RMS.
    const int sides = audio.channels >= 2 ? 2 : 1;
    for (int side = 0; side < sides; ++side) {
        char said[64];
        std::snprintf(said, sizeof(said), "%.3f  rms %.3f", static_cast<double>(audio.master.peak[side]),
                      static_cast<double>(audio.master.rms[side]));
        ImGui::ProgressBar(audio.master.peak[side], ImVec2(-40.0f, 0.0f), said);
        ImGui::SameLine();
        ImGui::TextDisabled("%s", sides == 1 ? "M" : (side == 0 ? "L" : "R"));
    }

    ImGui::Text("Voices: %u  (peak %u, %u virtual)", audio.stats.voices, audio.stats.peakVoices, audio.stats.virtualVoices);
    if (const std::string limited = FormatAudioLimiterLine(audio); !limited.empty()) ImGui::TextUnformatted(limited.c_str());
    if (!audio.voices.empty() &&
        ImGui::BeginTable("##voices", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY,
                          ImVec2(0.0f, std::min(static_cast<float>(audio.voices.size()) + 1.5f, 10.0f) * ImGui::GetTextLineHeightWithSpacing()))) {
        ImGui::TableSetupColumn("Clip", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("Group", ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn("Vol", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableHeadersRow();
        for (const AudioVoiceInfo& voice : audio.voices) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const std::size_t slash = voice.path.find_last_of("/\\");
            ImGui::TextUnformatted(slash == std::string::npos ? voice.path.c_str() : voice.path.c_str() + slash + 1);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", voice.path.c_str());
            ImGui::TableNextColumn();
            const char* group = "?";
            for (const AudioGroupRow& row : audio.groups) {
                if (row.group == voice.row.group) group = row.name.c_str();
            }
            ImGui::TextUnformatted(group);
            ImGui::TableNextColumn();
            ImGui::Text("%.2f%s%s", static_cast<double>(voice.row.volume), voice.row.isVirtual ? " (virtual)" : "",
                        voice.row.paused ? " (paused)" : "");
            ImGui::TableNextColumn();
            ImGui::Text("%.1f/%.1f%s", voice.row.positionSeconds, voice.row.durationSeconds, voice.row.loop ? " L" : "");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("seconds of the clip%s", voice.row.loop ? ", looping" : "");
        }
        ImGui::EndTable();
    }

    if (ImGui::BeginTable("##groups", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Group", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("Gain", ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn("Voices", ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableHeadersRow();
        for (const AudioGroupRow& group : audio.groups) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%s%s", group.name.c_str(), group.paused ? " (paused)" : "");
            ImGui::TableNextColumn();
            if (group.duck < 1.0f) {
                ImGui::Text("%.2f (duck %.2f)", static_cast<double>(group.gain), static_cast<double>(group.duck));
            } else {
                ImGui::Text("%.2f", static_cast<double>(group.gain));
            }
            ImGui::TableNextColumn();
            ImGui::Text("%u", group.voices);
        }
        ImGui::EndTable();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s%s", FormatAudioStreamLine(audio).c_str(), audio.stale ? " (stale)" : "");
    ImGui::PopStyleColor();
}

void EditorLayer::SetContacts(const std::vector<PhysicsSystem::Contact>& contacts) {
    m_contactCount = static_cast<uint32_t>(contacts.size());
    m_triggerCount = 0;
    for (const auto& contact : contacts) {
        if (contact.isTrigger) ++m_triggerCount;
    }
}

void EditorLayer::handleUndoRedo(entt::registry& registry) {
    // Play mode mutates the scene every frame by design; recording that would
    // fill the history with physics ticks and bury the actual edits. PlayMode
    // restores the pre-Play scene on Stop, which is the state already recorded
    // here, so nothing is lost by skipping it.
    if (m_playMode && !m_playMode->IsEditing()) return;

    // Only once the edit has settled. Mid-drag the scene changes every frame,
    // and a gizmo drag would otherwise become a hundred undo steps that each
    // rewind by a pixel.
    if (ImGuizmo::IsUsing()) return;
    if (ImGui::IsAnyItemActive()) return;
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) return;

    {
        SUPERSONIC_PROFILE(UndoCommit);
        if (++m_framesSinceUndoCheck >= kFramesBetweenUndoChecks) {
            m_framesSinceUndoCheck = 0;
            // An edit the history saw is an edit the disk has not: this is
            // what the star in the toolbar and the question before a reload
            // are made of. SceneManager::MarkDirty had one caller, the asset
            // import, and IsDirty had none.
            if (m_history.CommitIfChanged(registry) && m_sceneManager) m_sceneManager->MarkDirty();
        }
    }
}

bool EditorLayer::Undo(entt::registry& registry) {
    if ((m_playMode && !m_playMode->IsEditing()) || buttonHeld()) return false;
    recordPendingEdit(registry);
    const EntityIds::Id selected = selectedId(registry);
    if (!m_history.Undo(registry)) return false;
    afterHistoryJump(registry, selected, "Undone.");
    return true;
}

bool EditorLayer::Redo(entt::registry& registry) {
    if ((m_playMode && !m_playMode->IsEditing()) || buttonHeld()) return false;
    recordPendingEdit(registry);
    const EntityIds::Id selected = selectedId(registry);
    if (!m_history.Redo(registry)) return false;
    afterHistoryJump(registry, selected, "Redone.");
    return true;
}

void EditorLayer::recordPendingEdit(entt::registry& registry) {
    // handleUndoRedo looks once in kFramesBetweenUndoChecks frames, so an edit made a moment ago may be in no step yet. A step of the history taken then went past
    // it: Undo took back the one before it, and the edit was lost with no redo; Redo wrote over it.
    if (m_history.CommitIfChanged(registry) && m_sceneManager) m_sceneManager->MarkDirty();
}

bool EditorLayer::buttonHeld() {
    // With no ImGui context there is no pointer.
    return ImGui::GetCurrentContext() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
}

EntityIds::Id EditorLayer::selectedId(const entt::registry& registry) {
    const entt::entity selected = m_hierarchyPanel.GetSelectedEntity();
    return selected != entt::null && registry.valid(selected) ? EntityIds::Of(registry, selected) : EntityIds::kNone;
}

void EditorLayer::afterHistoryJump(entt::registry& registry, EntityIds::Id selected, const std::string& what) {
    // Deserialisation rebuilds the registry from scratch, so the selected
    // handle means nothing any more - and picking a stale handle out of EnTT is
    // how you get a crash, or another entity, rather than the selection. The
    // entity is found by the stable id the snapshot carries; one that is not in
    // the restored scene is no longer selected. Without an id (a registry that
    // is not in use, or an entity made since the last snapshot) only a handle
    // that is gone is cleared.
    const entt::entity handle = m_hierarchyPanel.GetSelectedEntity();
    if (selected != EntityIds::kNone) {
        m_hierarchyPanel.SetSelectedEntity(EntityIds::Find(registry, selected));
    } else if (handle != entt::null && !registry.valid(handle)) {
        m_hierarchyPanel.SetSelectedEntity(entt::null);
    }
    // The scene is a step away from what it was, which may or may not be what
    // the disk holds; dirty is the honest answer.
    if (m_sceneManager) m_sceneManager->MarkDirty();
    SetStatus(what);
}

void EditorLayer::requestGuarded(entt::registry& registry, Window& window, GuardedAction action,
                                 const std::string& path) {
    // One question at a time: a second request while the first is being asked
    // would silently replace the action Discard is about to perform.
    if (m_pendingGuarded != GuardedAction::None) return;
    m_pendingGuarded = action;
    m_pendingGuardedPath = path;
    if (m_sceneManager && m_sceneManager->IsDirty()) {
        // Asked, not assumed: the popup is drawn by BuildUI and performs the
        // action, or drops it, on the answer.
        m_openUnsavedPopup = true;
        return;
    }
    performGuarded(registry, window);
}

void EditorLayer::performGuarded(entt::registry& registry, Window& window) {
    const GuardedAction action = m_pendingGuarded;
    const std::string path = m_pendingGuardedPath;
    m_pendingGuarded = GuardedAction::None;
    m_pendingGuardedPath.clear();
    (void)registry;

    switch (action) {
    case GuardedAction::NewScene:
        m_sceneManager->RequestNew();
        break;
    case GuardedAction::Reload:
        // Deferred: this runs inside BuildUI, while panels are iterating views
        // over the registry a load would clear and refill.
        m_sceneManager->RequestLoad(m_sceneManager->CurrentPath());
        break;
    case GuardedAction::Load:
        m_sceneManager->RequestLoad(path);
        break;
    case GuardedAction::Exit:
#if SUPERSONIC_WINDOW_GLFW
        glfwSetWindowShouldClose(window.GetNativeWindow(), GLFW_TRUE);
#else
        // The editor never runs on a borrowed window (WindowBackend.hpp);
        // this keeps the file compiling there.
        (void)window;
#endif
        break;
    case GuardedAction::None:
        break;
    }
}

void EditorLayer::focusSelected(entt::registry& registry, entt::entity selected) {
    // The middle of what the entity draws, at a distance its size suggests;
    // its origin, from five metres, when it draws nothing.
    const glm::mat4 world = TransformSystem::GetWorldMatrix(registry, selected);
    glm::vec3 target(world[3]);
    float distance = 5.0f;
    if (const auto* renderable = registry.try_get<RenderableComponent>(selected)) {
        glm::vec3 worldMin(0.0f);
        glm::vec3 worldMax(0.0f);
        Frustum::TransformAABB(world, renderable->localBoundsMin, renderable->localBoundsMax,
                               worldMin, worldMax);
        const glm::vec3 size = worldMax - worldMin;
        const float extent = glm::length(size);
        if (std::isfinite(extent) && extent > 0.0f) {
            target = (worldMin + worldMax) * 0.5f;
            distance = std::max(1.0f, extent * 1.25f);
        }
    }
    if (!std::isfinite(target.x) || !std::isfinite(target.y) || !std::isfinite(target.z)) return;
    m_editorCamera.FocusOn(target, distance);
}

void EditorLayer::acceptViewportDrop(entt::registry& registry, const ImVec2& viewportPos, const ImVec2& viewportSize) {
    if (!ImGui::BeginDragDropTarget()) return;

    // The three payload types the content browser makes that a viewport can place. AcceptBeforeDelivery makes the payload visible while the
    // cursor is over the viewport (the preview), and it is delivered on release.
    static constexpr const char* kTypes[] = {"SUPERSONIC_PREFAB", "SUPERSONIC_MESH", "SUPERSONIC_TEXTURE"};
    for (const char* type : kTypes) {
        const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
            type, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
        if (payload == nullptr) continue;

        // A path is a NUL-terminated string the browser copied at drag time; anything else is not ours to read.
        const char* data = static_cast<const char*>(payload->Data);
        if (data == nullptr || payload->DataSize < 2 || data[payload->DataSize - 1] != '\0') break;

        const CameraComponent camera = pickingCamera(registry);
        const ImVec2 mouse = ImGui::GetMousePos();
        const Ray ray = Raycast::ScreenPointToRay(glm::vec2(mouse.x - viewportPos.x, mouse.y - viewportPos.y),
                                                  glm::vec2(viewportSize.x, viewportSize.y), camera);
        const InspectorPanel::GizmoSettings& gizmo = m_inspectorPanel.GetGizmoSettings();
        const bool snap = Placement::SnapActive(gizmo.snap, ImGui::GetIO().KeyCtrl);
        const Placement::DropPoint drop = Placement::DropPointUnderRay(registry, camera, ray, snap, gizmo.snap.step);

        if (payload->IsDelivery()) {
            Placement::AssetKind kind = Placement::AssetKind::Prefab;
            Placement::AssetKindForPayload(type, kind);
            const std::string path(data);
            const Placement::PlaceResult placed = Placement::PlaceAsset(registry, kind, path, drop.point);
            if (placed.ok) {
                m_hierarchyPanel.SetSelectedEntity(placed.entity);
                // The whole drop, entity and any children, is one step: committed here, once, as the prefab double-click does.
                if (m_history.CommitIfChanged(registry) && m_sceneManager) m_sceneManager->MarkDirty();
                SetStatus(placed.message.empty() ? "Placed " + std::filesystem::path(path).filename().string() + "." : placed.message);
            } else {
                SetStatus(placed.message, true);
            }
        } else if (auto** shapeSlot = registry.ctx().find<WorldShapes*>(); shapeSlot != nullptr && *shapeSlot != nullptr) {
            // Where it would land, as a cross in the overlay list (drawn over geometry): about 3 percent of the view across, whatever the zoom.
            const float reach = camera.isOrthographic() ? camera.orthoHeight : std::max(glm::length(drop.point - camera.position), 1.0f);
            (*shapeSlot)->AddCross(drop.point, 0.03f * reach, glm::vec4(1.0f, 0.85f, 0.2f, 1.0f), WorldShapePass::Overlay);
        }
        break;
    }
    ImGui::EndDragDropTarget();
}

void EditorLayer::dropSelectedToGround(entt::registry& registry) {
    const entt::entity selected = m_hierarchyPanel.GetSelectedEntity();
    if (selected == entt::null || !registry.valid(selected)) {
        SetStatus("Select an entity first, then drop it to the ground.");
        return;
    }
    if (Placement::DropToGround(registry, selected)) {
        if (m_history.CommitIfChanged(registry) && m_sceneManager) m_sceneManager->MarkDirty();
        SetStatus("Dropped to the ground.");
    } else {
        SetStatus("Nothing to drop: the entity is already resting, or has no size to rest on.");
    }
}

void EditorLayer::frameAll(entt::registry& registry) {
    glm::vec3 lo(0.0f);
    glm::vec3 hi(0.0f);
    if (!Placement::SceneBounds(registry, lo, hi)) {
        SetStatus("Nothing to frame: no entity in the scene has a size.");
        return;
    }
    if (!m_editorCamera.FrameBounds(lo, hi)) {
        SetStatus("Nothing to frame: the scene reaches further from the origin than a view can show (10 million metres).", true);
    }
}

entt::entity EditorLayer::duplicateEntity(entt::registry& registry, entt::entity source, std::size_t* outCount) {
    // The entity and everything under it, through the one codec that maps an entity's links to indices
    // (EntityListCodec::CloneSubtree), so the copy carries every component the original does - the same argument that moved
    // prefabs off a hand-written list - and every child with its own children and joints. The copy of the root is parented
    // beside the original with the same local transform, so it sits exactly where the original does; a joint whose partner is
    // INSIDE the subtree is hung from the copy of that partner, and one hung from a body OUTSIDE it from the same body as the
    // original (a copy that lost it was hung from the world point its anchor names, which is where a rope would swing from
    // the wrong place). Fresh ids, never the original's.
    const std::vector<entt::entity> copies = EntityListCodec::CloneSubtree(registry, source);
    if (outCount != nullptr) *outCount = copies.size();
    if (copies.empty()) {
        SetStatus("Could not duplicate.", true);
        return entt::null;
    }
    if (auto* tag = registry.try_get<TagComponent>(copies.front())) tag->tag += " Copy";
    return copies.front();
}

void EditorLayer::settlePlayMemory() {
    if (!m_playMode || !m_sceneManager) return;

    if (m_playMode->IsEditing()) {
        // Play is over, however it ended: the registry is the scene Play started
        // from again, so the editor is on that file again whatever a tick loaded
        // in between - and as dirty as it was, since that load cleared the flag.
        if (m_scenePathAtPlay.empty()) return;
        if (m_sceneManager->CurrentPath() != m_scenePathAtPlay) {
            m_sceneManager->AdoptLoaded(m_scenePathAtPlay);
        }
        if (m_dirtyAtPlay) m_sceneManager->MarkDirty();
        m_scenePathAtPlay.clear();
        m_dirtyAtPlay = false;
        return;
    }

    // Playing or paused, with nothing noted: Play began somewhere other than the
    // toolbar - the app enters it itself for --scene and for a packaged game - and
    // this is the first frame the editor sees it. BuildUI runs before a tick's
    // pending load is applied, so the path is still the one Play started from.
    if (m_scenePathAtPlay.empty()) {
        m_scenePathAtPlay = m_sceneManager->CurrentPath();
        m_dirtyAtPlay = m_sceneManager->IsDirty();
    }
}

} // namespace Supersonic

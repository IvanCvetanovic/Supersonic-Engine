#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>

#include "imgui.h"

#include "core/AudioTypes.hpp"
#include "core/EntityIds.hpp"
#include "core/PlayMode.hpp"
#include "core/ScriptBuild.hpp"
#include "core/SceneManager.hpp"
#include "core/ScreenOverlay.hpp"
#include "renderer/VulkanDevice.hpp"
#include "renderer/VulkanOffscreen.hpp"
#include "editor/SceneHierarchyPanel.hpp"
#include "editor/InspectorPanel.hpp"
#include "editor/EmitterInspector.hpp"
#include "editor/ContentBrowserPanel.hpp"
#include "editor/AiDebugPanel.hpp"
#include "editor/DataAssetPanel.hpp"
#include "editor/InputMapPanel.hpp"
#include "editor/ExportDialog.hpp"
#include "editor/CameraListPanel.hpp"
#include "editor/TextureImportPanel.hpp"
#include "editor/ThumbnailCache.hpp"
#include "editor/EditorCamera.hpp"
#include "editor/EditHistory.hpp"
#include "editor/ColliderGizmo.hpp"
#include "editor/SplineGizmo.hpp"
#include "editor/ViewportTool.hpp"
#include "core/RenderSystem.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/GpuTimings.hpp"
#include "core/SimCounts.hpp"
#include "core/MaterialLibrary.hpp"
#include "platform/Window.hpp"

namespace Supersonic {

class AudioEngine;

// Owns the editor UI and the offscreen target the scene renders into.
//
// This used to be a by-value member of VulkanRenderer, with OnImGuiRender
// called from inside DrawFrame. That inversion is what allowed the editor to
// destroy GPU resources the renderer had already recorded into a live command
// buffer. SupersonicApp now owns the editor and drives it before the renderer.
class EditorLayer {
public:
    EditorLayer() = default;
    ~EditorLayer() = default;

    EditorLayer(const EditorLayer&) = delete;
    EditorLayer& operator=(const EditorLayer&) = delete;

    // Must be called after the ImGui Vulkan backend is initialised, because the
    // offscreen target registers a descriptor set with it.
    void Init(VulkanDevice& device, uint32_t initialWidth, uint32_t initialHeight,
              vk::SampleCountFlagBits maxSamples = vk::SampleCountFlagBits::e4);

    // Must be called before ImGui_ImplVulkan_Shutdown.
    void Shutdown();

    // Builds the whole editor UI for this frame. Mutates ECS state and records
    // the desired viewport size, but never touches GPU resource lifetimes.
    void BuildUI(entt::registry& registry, Window& window);

    // A packaged game runs the same binary as the editor, so the difference is
    // this flag rather than a separate build. When set, BuildUI draws the game
    // filling the window and nothing else: no menu bar, no dockspace, no
    // panels, no editor shortcuts.
    void SetGameMode(bool gameMode) { m_gameMode = gameMode; }
    // The scene target's size against the window's, in a game (DynamicResolution): the picture is drawn
    // at this fraction of the window's width and height and stretched to the window, which is how it was
    // shown at 1. Clamped into 0.1 to 1; what the player touches and sees of the HUD is placed by the
    // window's size, never this one.
    void SetRenderScale(float scale) { m_renderScale = scale < 0.1f ? 0.1f : (scale > 1.0f ? 1.0f : scale); }
    float RenderScale() const { return m_renderScale; }
    // One extent of the scene target for a window extent and a scale: the window's own at 1, else the scaled one, even, at
    // least 64. The start (SupersonicApp creates the target at it) and every frame (BuildUI) use this one function, so they can
    // never differ by a pixel.
    static uint32_t ScaledExtent(float extent, float scale) {
        if (scale >= 1.0f) return static_cast<uint32_t>(extent);
        const uint32_t evened = static_cast<uint32_t>(extent * scale) & ~1u;
        return evened < 64u ? 64u : evened;
    }

    // The toolbar's time-scale slider, beside Step (core/TimeControl.hpp): drag for 0 to kTimeScaleSliderMax, or double-click
    // or Ctrl+click and TYPE a value up to the dial's own top (TimeControl::kMaxScale, 16: the slider's range is a drag
    // range and not a limit, and the dial clamps what is typed). A function of its own so that a suite can drive it through
    // ImGui: the first version clamped typed input to the slider's own range, so a 16 could not be typed and the tooltip,
    // the ledger and the handoff all said it could. Returns whether the user changed the scale this frame. Edit mode and
    // Play both: it is set outside a tick, where a scale of 0 is allowed.
    static constexpr float kTimeScaleSliderMax = 4.0f;
    static bool DrawTimeScaleSlider(entt::registry& registry);

    // The screen overlay on the window (ScreenOverlay::Placement, renderer/WindowOverlay.hpp). With a callback set, the
    // game view places `draw`, carrying `renderer`, right after the picture's image whenever `placement` says the picture
    // is drawn at another size than it is shown at; the renderer still decides whether to draw there. Only the game view:
    // the editor's viewport panel keeps the picture path. Unset, the default, places nothing.
    // `ready` is asked every frame before anything is placed: a renderer that could not build the window path (a
    // swapchain format it refuses, or a recreate that dropped it) then gets a draw list without the callback and its
    // reset, exactly the one it had before there was a window path.
    void SetWindowOverlayHook(ScreenOverlay::Placement placement, ImDrawCallback draw, bool (*ready)(const void*),
                              void* renderer) {
        m_overlayPlacement = placement;
        m_overlayDraw = draw;
        m_overlayReady = ready;
        m_overlayRenderer = renderer;
    }

    // Applies any viewport resize requested during BuildUI. Call at the top of
    // the frame, before the renderer starts recording.
    void ApplyPendingResize();

    // Performed by SupersonicApp between frames, NOT from inside BuildUI: a
    // load clears and refills the registry, and BuildUI is running while
    // panels iterate views over it.
    // The editor no longer decides when a scene load happens - the app does,
    // because a layer or a script can ask for one and neither can see an
    // editor. This is what the editor still has to do about it.
    void OnSceneLoaded(entt::registry& registry, const SerializationResult& result);

    // Borrowed, not owned. Set once at startup, the way the play mode and the
    // material library are.
    void SetSceneManager(SceneManager* manager) { m_sceneManager = manager; }

    // Whether the open scene holds changes that are not on disk, for the one caller that has to decide NOW: the asset watcher saying the scene's own file changed under
    // the editor (S31 review). SceneManager::IsDirty is not that answer: the flag is the undo check's, which runs once every kFramesBetweenUndoChecks frames and not at
    // all while an edit is in flight, so an edit made a moment ago, or being made this frame, is in no flag yet, and reading the file over it would drop it. True when
    // the flag is set; true, without touching the history, while an edit is in flight (a gizmo drag, a field being edited, the left button down: committing mid-drag
    // is a step a frame); and true when the history sees a change now, which it records and flags as the next check would have. Serialises the scene, so ask only when
    // the answer decides something. Needs no ImGui context (without one nothing is in flight).
    bool HasUnsavedEdits(entt::registry& registry);

    // One step of the history, as Ctrl+Z, Ctrl+Y and the Edit menu take it: false, changing nothing, when there is none to take, in
    // Play, and while the left button is held (a gizmo drag, a brush stroke or a handle would write over the restored scene). An edit
    // the history's own check has not seen yet is recorded first, so that it is the step an undo takes back (and it ends the redo
    // branch, as any new edit does). The selection stays on the same entity, by its stable id (core/EntityIds.hpp), while that entity
    // is in the restored scene, and is cleared when it is not.
    bool Undo(entt::registry& registry);
    bool Redo(entt::registry& registry);

    VulkanOffscreen& GetOffscreen() { return *m_offscreenPass; }
    SceneHierarchyPanel& GetHierarchyPanel() { return m_hierarchyPanel; }
    InspectorPanel& GetInspectorPanel() { return m_inspectorPanel; }

    // Transient status line shown in the editor, so failures stop being
    // console-only messages a GUI user never sees.
    void SetStatus(const std::string& message, bool isError = false);

    // Hot-reload state, shown in the statistics panel.
    void SetScriptHostInfo(bool pluginLoaded, const std::string& status, uint32_t reloadCount);

    // Drives the Play/Pause/Stop toolbar. Non-owning.
    void SetPlayMode(PlayMode* playMode) { m_playMode = playMode; }

    // The viewport's own fly camera, used in edit mode so flying around does
    // not move the scene's game camera.
    EditorCamera& GetEditorCamera() { return m_editorCamera; }

    // What the viewport's tool is drawing and dragging: the transform gizmo (ImGuizmo, W / E / R) or the collider tool (C: the selected
    // entity's collider and its handles, editor/ColliderGizmo.hpp). Separate modes, and not two sets of handles under one pointer, at the
    // price of a key press. Like the gizmo's operation it is not saved between sessions.
    using ViewportTool = ::Supersonic::ViewportTool;   // editor/ViewportTool.hpp, with the rules the editor decides by
    ViewportTool GetViewportTool() const { return m_tool; }
    void SetViewportTool(ViewportTool tool) { m_tool = tool; }

    // The XY grid of the 2D view (card S23): the View menu's switch (on by default; a view option, in no scene) and how many lines the last frame emitted
    // (0 in Play, in a packaged game, with the switch off and in any view that is not a plane view), which a host reads to show the draw happened.
    bool ViewGridVisible() const { return m_viewGrid; }
    void SetViewGridVisible(bool visible) { m_viewGrid = visible; }
    int GridLinesLastFrame() const { return m_gridLinesLastFrame; }

    // Whether the viewport panel currently owns the pointer / the keyboard.
    // The camera used to be gated on ImGui's WantCaptureMouse, which is true
    // for the whole viewport window - so right-drag look never fired at all.
    bool IsViewportHovered() const { return m_viewportHovered; }
    bool IsViewportFocused() const { return m_viewportFocused; }

    // Shared material assets, for the inspector's editor and the browser's
    // create/assign actions. Non-owning.
    void SetMaterialLibrary(MaterialLibrary* library);

    // The Input Map panel (S12): opens a .inputmap file for editing (the content browser's double click, and Window > Input Map). Returns
    // false, and says why in the status line, for a file that does not read. The watcher is the app's: an edit made to the open
    // file in another program reaches the panel through NotifyAssetChanged.
    bool OpenInputMap(const std::string& path);
    void SetAssetWatcher(AssetWatcher* watcher) {
        m_inputMapPanel.SetAssetWatcher(watcher);
        m_dataAssetPanel.SetAssetWatcher(watcher);
    }
    void NotifyAssetChanged(const std::string& path) {
        m_inputMapPanel.OnFileChanged(path);
        m_dataAssetPanel.OnFileChanged(path);
    }
    InputMapPanel& GetInputMapPanel() { return m_inputMapPanel; }
    AiDebugPanel& GetAiDebugPanel() { return m_aiDebugPanel; }
    // The Data Asset panel (HU16): opens a .dataasset file for editing, from the content browser's double click. Returns false, and says why
    // in the status line, for a file that does not read.
    bool OpenDataAsset(const std::string& path);

    // S15: what the Texture Import panel does with a texture it has just rewritten the settings of: the app's asset-reload function.
    void SetAssetReloadHook(TextureImportPanel::ReloadHook hook) { m_textureImportPanel.SetReloadHook(std::move(hook)); }
    TextureImportPanel& GetTextureImportPanel() { return m_textureImportPanel; }
    void SetAnimationLibrary(AnimationLibrary* library);

    // Last frame's culling counters, shown in the statistics panel.
    void SetRenderStats(const RenderSystem::Stats& stats) { m_renderStats = stats; }

    // This frame's collision contacts. Counted in the statistics panel, because
    // collision that resolves correctly is otherwise indistinguishable from
    // collision that never ran.
    void SetContacts(const std::vector<PhysicsSystem::Contact>& contacts);

    // What the last physics step did (bodies by kind, broad-phase pairs, contact points, joints): the app hands over the
    // SimCounts of the last frame that stepped, so a frame that ran no tick does not blank the rows. Null hides them.
    void SetSimCounts(const SimCounts* counts) { m_simCounts = counts; }

    // The last GPU pass timings read (renderer/GpuTimer.hpp), or null when the timers are off. Shown as GPU rows beside the
    // CPU ones, labelled as GPU time: it is not a part of the CPU frame and does not add to it.
    void SetGpuTimings(const GpuTimings* timings) { m_gpuTimings = timings; }

    // The engine whose sound the statistics panel's SOUND section shows (S34); null hides the section.
    void SetAudioEngine(const AudioEngine* engine) { m_audioEngine = engine; }

private:
    void drawStatusBar();

    // Floating chrome over the viewport image: gizmo mode on the left, live
    // counters on the right. Overlaid rather than docked, because a 3D viewport
    // is the one panel whose whole value is its area.
    void drawViewportOverlay(const ImVec2& viewportPos, const ImVec2& viewportSize);

    // Ctrl+Z / Ctrl+Y and the Edit menu, plus the once-per-frame commit that
    // turns "the scene changed" into an undo step.
    void handleUndoRedo(entt::registry& registry);

    // An undo swaps the whole registry, so every entity handle the panels are
    // holding is stale. `selected` is the selection's stable id from before it.
    void afterHistoryJump(entt::registry& registry, EntityIds::Id selected, const std::string& what);
    EntityIds::Id selectedId(const entt::registry& registry);
    void recordPendingEdit(entt::registry& registry);
    static bool buttonHeld();

    // Actions that throw away unsaved edits - a new scene, a reload, a load, an
    // exit - go through requestGuarded, which performs them at once while the
    // scene is saved and otherwise asks Save / Discard / Cancel first. Exit
    // through the window's own close button is not guarded: the window does
    // not ask the editor.
    enum class GuardedAction { None, NewScene, Reload, Load, Exit };
    void requestGuarded(entt::registry& registry, Window& window, GuardedAction action,
                        const std::string& path = std::string());
    void performGuarded(entt::registry& registry, Window& window);
    GuardedAction m_pendingGuarded{GuardedAction::None};
    std::string m_pendingGuardedPath;
    bool m_openUnsavedPopup{false};

    // F frames the selection; Ctrl+D copies it beside itself.
    void focusSelected(entt::registry& registry, entt::entity selected);
    // Home (card S23): the view that holds everything that is drawn and switched on, or a status line saying there is nothing to frame.
    void frameAll(entt::registry& registry);
    // The viewport as a drop target for the content browser's prefabs, meshes and textures (card S23): the last item must be the viewport image. A
    // drop lands on the ground under the cursor (Placement::DropPointUnderRay), selects what it made and is ONE undo step.
    void acceptViewportDrop(entt::registry& registry, const ImVec2& viewportPos, const ImVec2& viewportSize);
    // Edit > Drop to Ground (End): the selected entity straight down onto the first collider below it, else y = 0. One undo step.
    void dropSelectedToGround(entt::registry& registry);
    // Copies the entity and everything under it (EntityListCodec::CloneSubtree) and returns the copy of the root, or entt::null.
    // `outCount` receives how many entities were copied.
    entt::entity duplicateEntity(entt::registry& registry, entt::entity source, std::size_t* outCount = nullptr);

    // What Play started from, so Stop puts the editor back on that file even
    // when a tick switched scenes in between: the registry Stop restores is
    // that file's, and a Ctrl+S afterwards wrote it over the other level.
    std::string m_scenePathAtPlay;
    bool m_dirtyAtPlay{false};

    // Keeps that memory true however Play began or ended: noted on the first
    // frame the editor finds itself playing - the app enters Play itself for
    // --scene and for a packaged game's manifest, with no toolbar press - and
    // acted on, once, on the first frame it finds itself editing again.
    void settlePlayMemory();

    // Must be called right after DockSpace(), before any panel is submitted.
    void buildLayout(unsigned int dockspaceId, int preset);

    std::unique_ptr<VulkanOffscreen> m_offscreenPass;
    std::unique_ptr<ThumbnailCache> m_thumbnails;
    SceneHierarchyPanel m_hierarchyPanel;
    InspectorPanel m_inspectorPanel;
    EmitterInspector::EmitterPreview m_emitterPreview;
    const AnimationLibrary* m_animationLibrary{nullptr};   // the rigs, for a preview on a socket (HK2)
    ContentBrowserPanel m_contentBrowserPanel;
    InputMapPanel m_inputMapPanel;
    DataAssetPanel m_dataAssetPanel;
    TextureImportPanel m_textureImportPanel;
    AiDebugPanel m_aiDebugPanel;
    CameraListPanel m_cameraListPanel;   // HP2

    bool m_gameMode{false};
    bool m_viewGrid{true};
    int m_gridLinesLastFrame{0};
    float m_renderScale{1.0f};
    bool m_showDemoWindow{false};

    // SetWindowOverlayHook's.
    ScreenOverlay::Placement m_overlayPlacement{ScreenOverlay::Placement::Picture};
    ImDrawCallback m_overlayDraw{nullptr};
    bool (*m_overlayReady)(const void*){nullptr};
    void* m_overlayRenderer{nullptr};

    std::string m_statusMessage;
    bool m_statusIsError{false};
    float m_statusAge{0.0f};

    // Set by BuildUI, consumed by ApplyPendingResize.
    uint32_t m_desiredViewportWidth{0};
    uint32_t m_desiredViewportHeight{0};

    // Rebuild scripts (core/ScriptBuild.hpp): the command is looked for once, when the Statistics panel is first drawn.
    std::optional<PluginBuild> m_pluginBuild;
    ScriptRebuild m_scriptRebuild;
    bool m_pluginLoaded{false};
    std::string m_scriptHostStatus;
    uint32_t m_scriptReloadCount{0};

    // The camera the viewport is currently looking through: the editor's in
    // edit mode, the scene's primary in play mode. Picking, the gizmo and the
    // renderer all choose THEIR camera by this, so they cannot disagree about
    // which one it is. (What the renderer draws is a copy of it, made where
    // SupersonicApp picks the render camera: pickingCamera below is the copy a
    // click and the handles go through.) Its own uses are what needs the
    // simulation's camera as it is: whether the view is 2D.
    const CameraComponent& viewportCamera(entt::registry& registry) const;

    // The camera a pointer ray goes through, and the transform gizmo, the collider tool and the camera rig's overlay are projected through (S16): viewportCamera as
    // the picture is drawn, which for a scene camera with a 2D rig is its fit and snap, and its shake only when the rig's shakeAffectsPicking is set
    // (CameraPresentation::PickingCamera), so that a handle sits on the object the picture shows and a click lands on it. By value: it is a copy.
    CameraComponent pickingCamera(entt::registry& registry);

    // Paints a cell of the selected tilemap under the pointer while the
    // inspector's brush is on and the left button is down. Returns true
    // whenever the brush OWNS the click - whether or not a cell was hit - so
    // the caller skips picking: a stroke that missed the map by a pixel must
    // not deselect the map it was painting.
    bool paintTiles(entt::registry& registry, entt::entity selected, bool imageHovered, bool cameraOwnsClick,
                    const ImVec2& viewportPos, const ImVec2& viewportSize);

    // The whole of the UI in game mode: the rendered scene, edge to edge.
    void buildGameView(entt::registry& registry);

    PlayMode* m_playMode{nullptr};
    ViewportTool m_tool{ViewportTool::Transform};
    ColliderGizmo m_colliderGizmo;
    SplineGizmo m_splineGizmo;
    EditorCamera m_editorCamera;
    EditHistory m_history;
    MaterialLibrary* m_materialLibrary{nullptr};
    bool m_viewportHovered{false};
    bool m_viewportFocused{false};
    RenderSystem::Stats m_renderStats{};
    const SimCounts* m_simCounts{nullptr};
    const GpuTimings* m_gpuTimings{nullptr};
    // The last timings that were valid: a frame whose read has not come back (the timer reads two frames late) must not
    // blank the rows, which would flicker.
    GpuTimings m_lastGpuTimings{};
    // The SOUND section: what is shown is a copy asked for ten times a second, and only while the section is open.
    const AudioEngine* m_audioEngine{nullptr};
    AudioDiagnostics m_audioShown;
    double m_audioDue{0.0};
    void drawSoundSection();
    // HU13: what is resident and in what memory, and the button that lets go of what nothing names. Asked for twice a second, only while the section is open.
    double m_resourceDue{0.0};
    void drawResourceSection(entt::registry& registry);

    // Rolling frame-time history for the statistics graph. A single number
    // jitters too much to read; the shape of the last two seconds does not.
    // Console panel state. Info is on by default and warnings and errors are
    // never off by default: a filter that hides errors until someone turns them
    // on is a filter that hides errors.
    // How many frames may pass between undo checks.
    //
    // EditHistory::CommitIfChanged serialises the whole scene to text and
    // compares it, because there is no other way to notice an edit made through
    // a registry.get<T>() reference - which is how this codebase mutates almost
    // everything, and why EnTT's on_update sinks would never fire for it.
    //
    // Measured at 1.59 ms of a 2.64 ms editor frame on an eighteen-entity
    // scene: the largest single cost in an idle editor, growing linearly with
    // the scene. MainScene.scene is 549 bytes per entity, so a few thousand
    // entities would be megabytes of float formatting at 60 Hz to answer "no".
    //
    // Throttled here rather than inside EditHistory, because "check whether the
    // scene changed" is what that function means to every other caller and to
    // its tests; making it sometimes not check would be a different function
    // wearing the same name.
    //
    // Throttling rather than a dirty flag, deliberately. A flag has to be set
    // at every mutation site - every inspector widget, the gizmo, the
    // hierarchy, the content browser, prefab instantiation - and missing one
    // gives a silently unrecordable edit. A throttle cannot miss anything: the
    // worst case is a step recorded a few frames late, and two edits inside one
    // window merging into a single step, which is what "call it when the edit
    // has settled" already asked for.
    static constexpr int kFramesBetweenUndoChecks = 8;
    int m_framesSinceUndoCheck{kFramesBetweenUndoChecks};

    SceneManager* m_sceneManager{nullptr};
    bool m_showSaveAs{false};
    bool m_showImportTiled{false};   // File > Import Tiled Map...: a path, read by TiledImport (S35)
    ExportDialog m_exportDialog;     // File > Export...: the project's export presets (X5)

    bool m_consoleShowTrace{true};
    bool m_consoleShowInfo{true};
    bool m_consoleShowWarnings{true};
    bool m_consoleShowErrors{true};
    bool m_consoleShowTime{false};
    bool m_consoleCollapse{false};
    bool m_consoleAutoScroll{true};
    std::string m_consoleCategory;   // empty = every category
    ImGuiTextFilter m_consoleFilter;

    static constexpr int kFrameHistory = 120;
    float m_frameTimes[kFrameHistory]{};
    int m_frameTimeCursor{0};
    float m_smoothedFrameTime{0.0f};
    uint32_t m_contactCount{0};
    uint32_t m_triggerCount{0};

    // Ensures the built-in layout is applied once on a fresh install rather
    // than fighting a user's saved arrangement every frame.
    bool m_defaultLayoutApplied{false};

    // Preset requested from the menu, applied at the top of the next frame.
    int m_pendingLayoutPreset{-1};
};

} // namespace Supersonic

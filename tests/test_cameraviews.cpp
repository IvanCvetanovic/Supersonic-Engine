// HP2: a second camera view. What this suite holds on the CPU: which camera is the main one and which are drawn over it, the view an overlay camera makes, the layer test between a
// renderable and a camera, the codec keys (written only when they are not the default) and undo, the editor's camera list. What the two views draw is test_gpupass's.

#include "TestHarness.hpp"
#include "core/Activation.hpp"
#include "core/CameraRig3D.hpp"
#include "core/CameraRig3DSystem.hpp"
#include "core/CameraViews.hpp"
#include "core/Components.hpp"
#include "core/EcsUtils.hpp"
#include "core/EntityIds.hpp"
#include "core/PlayerAim.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ViewSway.hpp"
#include "editor/CameraListPanel.hpp"
#include "editor/EditHistory.hpp"
#include "editor/InspectorPanel.hpp"
#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

entt::entity camera(entt::registry& registry, const char* tag, bool primary, CameraClearMode clear = CameraClearMode::Colour) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, TagComponent{tag});
    registry.emplace<TransformComponent>(entity);
    CameraComponent component;
    component.isPrimary = primary;
    component.clearMode = clear;
    registry.emplace<CameraComponent>(entity, component);
    return entity;
}

CameraComponent& cameraOf(entt::registry& registry, entt::entity entity) { return registry.get<CameraComponent>(entity); }

std::vector<entt::entity> overlaysOf(const entt::registry& registry) { return CameraViews::Overlays(registry, FindPrimaryCamera(registry)); }

void testTheMainCameraIsWhatItWasWhenNothingSaysOtherwise() {
    entt::registry registry;
    CHECK(FindPrimaryCamera(registry) == entt::null);
    const entt::entity ordinary = camera(registry, "Ordinary", false);
    CHECK(FindPrimaryCamera(registry) == ordinary);
    const entt::entity first = camera(registry, "First", true);
    const entt::entity second = camera(registry, "Second", true);
    // View order: the last made is walked first, so of two primaries of equal priority it is the second, as it always was.
    CHECK(FindPrimaryCamera(registry) == second);
    CHECK(cameraOf(registry, first).enabled);
    CHECK_EQ(cameraOf(registry, first).priority, 0);
    CHECK_EQ(cameraOf(registry, first).renderLayerMask, kAllRenderLayers);
    CHECK(cameraOf(registry, first).clearMode == CameraClearMode::Colour);
}

void testADisabledCameraIsPassedOverAndPriorityDecidesAmongPrimaries() {
    entt::registry registry;
    const entt::entity ordinary = camera(registry, "Ordinary", false);
    const entt::entity first = camera(registry, "First", true);
    const entt::entity second = camera(registry, "Second", true);

    cameraOf(registry, second).enabled = false;
    CHECK_MSG(FindPrimaryCamera(registry) == first, "a disabled primary gives way to the next one");
    cameraOf(registry, second).enabled = true;

    cameraOf(registry, first).priority = 1;
    CHECK_MSG(FindPrimaryCamera(registry) == first, "a higher priority beats view order");
    // CONTROL: the priorities swapped pick the other camera, so the check above was not view order by luck.
    cameraOf(registry, second).priority = 2;
    CHECK(FindPrimaryCamera(registry) == second);
    cameraOf(registry, first).priority = 3;
    CHECK(FindPrimaryCamera(registry) == first);
    cameraOf(registry, first).priority = -1;
    cameraOf(registry, second).priority = -2;
    CHECK_MSG(FindPrimaryCamera(registry) == first, "negative priorities still order, and any primary beats a plain camera");
    cameraOf(registry, ordinary).priority = 100;
    CHECK_MSG(FindPrimaryCamera(registry) == first, "a camera that is not primary does not win by priority");

    cameraOf(registry, first).enabled = false;
    cameraOf(registry, second).enabled = false;
    CHECK(FindPrimaryCamera(registry) == ordinary);
    cameraOf(registry, ordinary).enabled = false;
    CHECK_MSG(FindPrimaryCamera(registry) == entt::null, "with every camera disabled the scene has none, as a scene with no camera");
}

void testAnOverlayCameraIsNotTheFallbackWhileAPlainOneExists() {
    entt::registry registry;
    const entt::entity plain = camera(registry, "Plain", false);
    const entt::entity overlay = camera(registry, "Overlay", false, CameraClearMode::DepthOnly);
    // The overlay is walked first (made last); the plain one is still the main camera.
    CHECK(FindPrimaryCamera(registry) == plain);
    cameraOf(registry, plain).enabled = false;
    CHECK_MSG(FindPrimaryCamera(registry) == overlay, "CONTROL: with no other camera the overlay is all there is to draw through");
    cameraOf(registry, plain).enabled = true;
    cameraOf(registry, overlay).isPrimary = true;
    CHECK_MSG(FindPrimaryCamera(registry) == overlay, "a primary camera is the main one whatever its clear mode says");
}

// A view-model camera left primary, which is the default, is drawn over the world camera and is not the main one, whatever its priority: a main view that only
// cleared depth and drew the view-model's layers would leave the world out.
void testAPrimaryOverlayGivesWayToAPrimaryThatClearsColour() {
    entt::registry registry;
    const entt::entity world = camera(registry, "World", true);
    const entt::entity held = camera(registry, "Held", true, CameraClearMode::DepthOnly);
    cameraOf(registry, held).priority = 1;
    CHECK(FindPrimaryCamera(registry) == world);
    CHECK(overlaysOf(registry) == (std::vector<entt::entity>{held}));
    // CONTROL: of two that clear colour the priority still decides, and with the world camera off the other is all there is.
    cameraOf(registry, held).clearMode = CameraClearMode::Colour;
    CHECK(FindPrimaryCamera(registry) == held);
    cameraOf(registry, held).clearMode = CameraClearMode::None;
    cameraOf(registry, world).enabled = false;
    CHECK(FindPrimaryCamera(registry) == held);
}

void testTheRigDrivesTheCameraTheSceneDrawsThrough() {
    entt::registry registry;
    camera(registry, "Plain", false);
    const entt::entity main = camera(registry, "Main", true);
    const entt::entity rig = registry.create();
    registry.emplace<CameraRig3DComponent>(rig);
    registry.emplace<TransformComponent>(rig);
    CHECK(CameraRig3DSystem::CameraOf(registry, rig) == main);
    const entt::entity other = camera(registry, "Other", true);
    cameraOf(registry, main).priority = 5;
    CHECK_MSG(CameraRig3DSystem::CameraOf(registry, rig) == main, "the rig follows the same choice as the renderer");
    cameraOf(registry, main).enabled = false;
    CHECK(CameraRig3DSystem::CameraOf(registry, rig) == other);
}

void testTheCamerasDrawnOverTheMainOneAreTheOnesThatDoNotClearColour() {
    entt::registry registry;
    const entt::entity main = camera(registry, "Main", true);
    camera(registry, "Spare", false);                                        // Colour: a spare camera is not drawn
    const entt::entity high = camera(registry, "High", false, CameraClearMode::DepthOnly);
    const entt::entity low = camera(registry, "Low", false, CameraClearMode::None);
    const entt::entity disabled = camera(registry, "Disabled", false, CameraClearMode::DepthOnly);
    const entt::entity off = camera(registry, "Off", false, CameraClearMode::DepthOnly);
    cameraOf(registry, high).priority = 5;
    cameraOf(registry, low).priority = -1;
    cameraOf(registry, disabled).enabled = false;
    Activation::SetActive(registry, off, false);

    CHECK(overlaysOf(registry) == (std::vector<entt::entity>{low, high}));
    cameraOf(registry, high).priority = -2;
    CHECK_MSG(overlaysOf(registry) == (std::vector<entt::entity>{high, low}), "CONTROL: the order follows the priority");

    // The main camera is never drawn over itself, whatever its clear mode.
    cameraOf(registry, main).clearMode = CameraClearMode::DepthOnly;
    CHECK(overlaysOf(registry) == (std::vector<entt::entity>{high, low}));

    // A scene with one camera, or none, has no overlay.
    entt::registry single;
    camera(single, "Only", true, CameraClearMode::DepthOnly);
    CHECK(overlaysOf(single).empty());
    entt::registry none;
    CHECK(overlaysOf(none).empty());
}

void testOverlaysOfEqualPriorityAreOrderedByStableIdAndCapped() {
    entt::registry registry;
    camera(registry, "Main", true);
    const entt::entity a = camera(registry, "A", false, CameraClearMode::DepthOnly);
    const entt::entity b = camera(registry, "B", false, CameraClearMode::DepthOnly);
    CHECK(EntityIds::AssignExact(registry, a, 20));
    CHECK(EntityIds::AssignExact(registry, b, 10));
    CHECK_MSG(overlaysOf(registry) == (std::vector<entt::entity>{b, a}), "by stable id, not by view order");
    // CONTROL: the ids swapped swap the order.
    registry.remove<IdComponent>(a);
    registry.remove<IdComponent>(b);
    CHECK(EntityIds::AssignExact(registry, a, 10));
    CHECK(EntityIds::AssignExact(registry, b, 20));
    CHECK(overlaysOf(registry) == (std::vector<entt::entity>{a, b}));

    entt::registry many;
    camera(many, "Main", true);
    std::vector<entt::entity> made;
    for (int i = 0; i < 6; ++i) {
        made.push_back(camera(many, "Overlay", false, CameraClearMode::DepthOnly));
        cameraOf(many, made.back()).priority = i;
    }
    std::size_t dropped = 0;
    const std::vector<entt::entity> kept = CameraViews::Overlays(many, FindPrimaryCamera(many), &dropped);
    CHECK_EQ(CameraViews::kMaxOverlayViews, static_cast<std::size_t>(4));
    CHECK(kept == (std::vector<entt::entity>{made[2], made[3], made[4], made[5]}));
    CHECK_EQ(dropped, static_cast<std::size_t>(2));
    dropped = 0;
    CHECK_EQ(CameraViews::ComposeOverlays(many, FindPrimaryCamera(many), CameraComponent{}, &dropped).size(), static_cast<std::size_t>(4));
    CHECK_EQ(dropped, static_cast<std::size_t>(2));
}

void testAnOverlayViewLooksFromTheMainCameraThroughItsOwnLens() {
    CameraComponent main;
    main.position = glm::vec3(1.0f, 2.0f, 3.0f);
    main.yaw = 10.0f;
    main.pitch = -20.0f;
    main.updateCameraVectors();
    main.aspect = 2.0f;
    main.fov = 80.0f;
    main.nearPlane = 0.5f;
    main.farPlane = 500.0f;

    CameraComponent overlay;
    overlay.position = glm::vec3(9.0f, 9.0f, 9.0f);
    overlay.yaw = 45.0f;
    overlay.updateCameraVectors();
    overlay.aspect = 1.0f;
    overlay.fov = 54.0f;
    overlay.nearPlane = 0.01f;
    overlay.farPlane = 8.0f;
    overlay.projection = CameraComponent::Projection::Orthographic;
    overlay.orthoHeight = 3.0f;
    overlay.renderLayerMask = 2u;
    overlay.clearMode = CameraClearMode::DepthOnly;
    overlay.priority = 7;

    const CameraComponent view = CameraViews::Compose(main, overlay);
    CHECK(view.position == main.position);
    CHECK(view.front == main.front);
    CHECK(view.up == main.up);
    CHECK(view.right == main.right);
    CHECK(view.getViewMatrix() == main.getViewMatrix());
    CHECK_EQ(view.aspect, main.aspect);
    CHECK_EQ(view.fov, 54.0f);
    CHECK_EQ(view.nearPlane, 0.01f);
    CHECK_EQ(view.farPlane, 8.0f);
    CHECK(view.projection == CameraComponent::Projection::Orthographic);
    CHECK_EQ(view.orthoHeight, 3.0f);
    CHECK_EQ(view.renderLayerMask, 2u);
    CHECK(view.clearMode == CameraClearMode::DepthOnly);
    CHECK_MSG(view.position != overlay.position, "CONTROL: the overlay camera's own position is not where it looks from");
    CHECK_MSG(view.fov != main.fov, "CONTROL: and the lens is its own");

    // The whole list, composed in draw order, from the presented main camera and not from the stored one.
    entt::registry registry;
    const entt::entity mainEntity = camera(registry, "Main", true);
    const entt::entity second = camera(registry, "Second", false, CameraClearMode::DepthOnly);
    const entt::entity third = camera(registry, "Third", false, CameraClearMode::None);
    cameraOf(registry, second).fov = 30.0f;
    cameraOf(registry, third).fov = 60.0f;
    cameraOf(registry, third).priority = -1;
    CameraComponent presented = cameraOf(registry, mainEntity);
    presented.position = glm::vec3(5.0f, 0.0f, 0.0f);
    const std::vector<CameraComponent> views = CameraViews::ComposeOverlays(registry, mainEntity, presented);
    CHECK_EQ(views.size(), static_cast<std::size_t>(2));
    if (views.size() == 2) {
        CHECK_EQ(views[0].fov, 60.0f);
        CHECK_EQ(views[1].fov, 30.0f);
        CHECK(views[0].position == presented.position);
        CHECK(views[1].position == presented.position);
    }
    CHECK(CameraViews::ComposeOverlays(registry, entt::null, presented).empty());
}

void testAViewDrawsTheRenderablesItsMaskShares() {
    CHECK(CameraViews::Draws(RenderableComponent{}.renderLayers, CameraComponent{}.renderLayerMask));
    CHECK_EQ(RenderableComponent{}.renderLayers, 1u);
    CHECK(CameraViews::Draws(1u, 1u));
    CHECK(!CameraViews::Draws(2u, 1u));
    CHECK(CameraViews::Draws(3u, 2u));
    CHECK(!CameraViews::Draws(0u, kAllRenderLayers));
    CHECK(!CameraViews::Draws(kAllRenderLayers, 0u));
    CHECK(CameraViews::Draws(0x80000000u, kAllRenderLayers));
}

void testADefaultCameraAndRenderableWriteNoNewKey() {
    entt::registry registry;
    const entt::entity entity = camera(registry, "Cam", true);
    registry.emplace<RenderableComponent>(entity);
    const std::string text = SceneSerializer::SerializeToString(registry);
    for (const char* key : {"\"Enabled\"", "\"Priority\"", "\"RenderLayerMask\"", "\"ClearMode\"", "\"RenderLayers\""}) {
        CHECK_MSG(text.find(key) == std::string::npos, std::string("a default scene has no ") + key);
    }

    // CONTROL: each value that is not the default writes its own key, so the search above could have found one.
    CameraComponent& component = cameraOf(registry, entity);
    component.enabled = false;
    component.priority = -3;
    component.renderLayerMask = 0x5u;
    component.clearMode = CameraClearMode::DepthOnly;
    registry.get<RenderableComponent>(entity).renderLayers = 6u;
    const std::string changed = SceneSerializer::SerializeToString(registry);
    for (const char* key : {"\"Enabled\": false", "\"Priority\": -3", "\"RenderLayerMask\": 5", "\"ClearMode\": \"DepthOnly\"", "\"RenderLayers\": 6"}) {
        CHECK_MSG(changed.find(key) != std::string::npos, std::string("a changed scene writes ") + key);
    }
}

void testEveryNewFieldSurvivesASceneAndASnapshot() {
    entt::registry registry;
    const entt::entity entity = camera(registry, "Cam", false, CameraClearMode::None);
    registry.emplace<RenderableComponent>(entity);
    CameraComponent& component = cameraOf(registry, entity);
    component.enabled = false;
    component.priority = 12;
    component.renderLayerMask = 0x80000001u;
    registry.get<RenderableComponent>(entity).renderLayers = 0xFFFFFFFFu;

    for (const bool snapshot : {false, true}) {
        const std::string text = snapshot ? SceneSerializer::SerializeSnapshot(registry) : SceneSerializer::SerializeToString(registry);
        entt::registry loaded;
        CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
        std::size_t cameras = 0;
        for (const entt::entity found : loaded.view<CameraComponent, RenderableComponent>()) {
            const CameraComponent& read = loaded.get<CameraComponent>(found);
            CHECK(!read.enabled);
            CHECK_EQ(read.priority, 12);
            CHECK_EQ(read.renderLayerMask, 0x80000001u);
            CHECK(read.clearMode == CameraClearMode::None);
            CHECK_EQ(loaded.get<RenderableComponent>(found).renderLayers, 0xFFFFFFFFu);
            ++cameras;
        }
        CHECK_EQ(cameras, static_cast<std::size_t>(1));
    }

    // A file from before the keys, or with a word this build does not know, is the default.
    entt::registry old;
    const std::string text = SceneSerializer::SerializeToString(registry);
    std::string unknown = text;
    const std::string was = "\"ClearMode\": \"None\"";
    const std::size_t at = unknown.find(was);
    CHECK(at != std::string::npos);
    if (at != std::string::npos) unknown.replace(at, was.size(), "\"ClearMode\": \"Sparkle\"");
    CHECK(SceneSerializer::DeserializeFromString(old, unknown).ok);
    for (const entt::entity found : old.view<CameraComponent>()) CHECK(old.get<CameraComponent>(found).clearMode == CameraClearMode::Colour);
}

void testAnEditOfAViewIsUndone() {
    entt::registry registry;
    const entt::entity entity = camera(registry, "Cam", true);
    registry.emplace<RenderableComponent>(entity);
    EditHistory history;
    history.Reset(registry);

    cameraOf(registry, entity).clearMode = CameraClearMode::DepthOnly;
    cameraOf(registry, entity).priority = 4;
    registry.get<RenderableComponent>(entity).renderLayers = 8u;
    CHECK(history.CommitIfChanged(registry));

    // The one camera of the registry, whatever entity it is in after a restore.
    const auto theCamera = [&registry]() {
        for (const entt::entity found : registry.view<CameraComponent, RenderableComponent>()) return found;
        return entt::entity{entt::null};
    };
    CHECK(history.Undo(registry));
    CHECK(theCamera() != entt::null);
    if (theCamera() != entt::null) {
        CHECK(cameraOf(registry, theCamera()).clearMode == CameraClearMode::Colour);
        CHECK_EQ(cameraOf(registry, theCamera()).priority, 0);
        CHECK_EQ(registry.get<RenderableComponent>(theCamera()).renderLayers, 1u);
    }
    CHECK(history.Redo(registry));
    CHECK(theCamera() != entt::null);
    if (theCamera() != entt::null) {
        CHECK(cameraOf(registry, theCamera()).clearMode == CameraClearMode::DepthOnly);
        CHECK_EQ(cameraOf(registry, theCamera()).priority, 4);
        CHECK_EQ(registry.get<RenderableComponent>(theCamera()).renderLayers, 8u);
    }
}

// HP2: the editor's camera list. The main camera first, then the ones drawn over it in draw order, then the rest by stable id, each with what it does.
void testTheListSaysWhatEachCameraDoes() {
    entt::registry registry;
    const entt::entity main = camera(registry, "World", true);
    const entt::entity high = camera(registry, "High", false, CameraClearMode::DepthOnly);
    registry.get<CameraComponent>(high).priority = 3;
    const entt::entity spare = camera(registry, "Spare", false);
    const entt::entity low = camera(registry, "Low", false, CameraClearMode::None);
    const entt::entity off = camera(registry, "Off", false, CameraClearMode::DepthOnly);
    registry.get<CameraComponent>(off).enabled = false;
    const entt::entity asleep = camera(registry, "Asleep", false, CameraClearMode::DepthOnly);
    Activation::SetActive(registry, asleep, false);

    using Role = CameraViews::Role;
    const auto list = CameraViews::List(registry);
    std::vector<entt::entity> order;
    std::vector<Role> roles;
    for (const CameraViews::ListedCamera& row : list) {
        order.push_back(row.entity);
        roles.push_back(row.role);
    }
    CHECK(order == (std::vector<entt::entity>{main, low, high, spare, off, asleep}));
    CHECK(roles == (std::vector<Role>{Role::Main, Role::Overlay, Role::Overlay, Role::NotDrawn, Role::Disabled, Role::SwitchedOff}));
    CHECK(std::string(CameraViews::RoleName(Role::Main)) == std::string("Main"));
    CHECK(std::string(CameraViews::RoleName(Role::Overlay)) == std::string("Overlay"));
    CHECK(std::string(CameraViews::RoleName(Role::NotDrawn)) == std::string("Not drawn"));
    CHECK(std::string(CameraViews::RoleName(Role::Disabled)) == std::string("Disabled"));
    CHECK(std::string(CameraViews::RoleName(Role::SwitchedOff)) == std::string("Inactive"));

    // Over the cap, the lowest priorities are listed as not drawn, which is what the frame does.
    entt::registry many;
    camera(many, "Main", true);
    std::vector<entt::entity> made;
    for (int i = 0; i < 5; ++i) {
        made.push_back(camera(many, "Over", false, CameraClearMode::DepthOnly));
        many.get<CameraComponent>(made.back()).priority = i;
    }
    const auto capped = CameraViews::List(many);
    CHECK_EQ(capped.size(), static_cast<std::size_t>(6));
    int overlays = 0;
    for (const CameraViews::ListedCamera& row : capped) {
        if (row.role == Role::Overlay) ++overlays;
        if (row.entity == made[0]) CHECK(row.role == Role::NotDrawn);
    }
    CHECK_EQ(overlays, 4);
    CHECK(CameraViews::List(entt::registry{}).empty());

    CHECK(CameraViews::LayerList(kAllRenderLayers) == std::string("all"));
    CHECK(CameraViews::LayerList(0u) == std::string("none"));
    CHECK(CameraViews::LayerList(1u) == std::string("0"));
    CHECK(CameraViews::LayerList(1u | 8u | 0x80000000u) == std::string("0, 3, 31"));

    const auto rows = CameraListPanel::Rows(registry);
    CHECK_EQ(rows.size(), static_cast<std::size_t>(6));
    if (rows.size() == 6) {
        CHECK(rows[0].name == std::string("World"));
        CHECK(rows[1].role == std::string("Overlay"));
        CHECK(rows[1].clearMode == std::string("None"));
        CHECK(rows[2].clearMode == std::string("Depth only"));
        CHECK_EQ(rows[2].priority, 3);
        CHECK(rows[3].clearMode == std::string("Colour"));
        CHECK_EQ(rows[4].enabled, false);
        CHECK(rows[1].layers == std::string("all"));
    }
}

// The window draws the rows, and a click on a row is the camera the editor selects. ImGui with no backend, as test_inputmap makes it.
void testAClickInTheListSelectsTheCamera() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 720.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.IniFilename = nullptr;
    io.AddFocusEvent(true);

    entt::registry registry;
    const entt::entity main = camera(registry, "World", true);
    const entt::entity held = camera(registry, "Held", false, CameraClearMode::DepthOnly);
    CameraListPanel panel;
    entt::entity clicked = entt::null;
    const auto frame = [&] {
        ImGui::NewFrame();
        clicked = panel.OnImGuiRender(registry, main);
        ImGui::Render();
    };
    frame();
    CHECK(clicked == entt::null);
    CHECK_EQ(panel.RowPositions().size(), static_cast<std::size_t>(0));   // closed: nothing drawn
    panel.Open();
    frame();
    frame();
    CHECK_EQ(panel.RowPositions().size(), static_cast<std::size_t>(2));
    if (panel.RowPositions().size() == 2) {
        const ImVec2 at = panel.RowPositions()[1];
        io.AddMousePosEvent(at.x, at.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        CHECK(clicked == held);
        frame();
        CHECK(clicked == entt::null);
    }
    panel.Close();
    frame();
    CHECK_EQ(panel.RowPositions().size(), static_cast<std::size_t>(0));
    ImGui::DestroyContext();
}

// The Inspector with nothing but itself, driven headless: the pointer walks down the window until ImGui says which widget it is over (as test_hitboxes does it).
struct InspectorFrames {
    InspectorFrames(entt::registry& registry, entt::entity entity) : registry(registry), entity(entity) {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 4000.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
        for (int i = 0; i < 3; ++i) frame();
    }
    ~InspectorFrames() { ImGui::DestroyContext(); }
    void frame() {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(700.0f, 3900.0f));
        panel.OnImGuiRender(registry, entity);
        hovered = ImGui::GetCurrentContext()->HoveredId;
        ImGui::Render();
    }
    // The widget `label` of the entity's sections, or `label` inside the tree node `parent` of them.
    bool click(const char* label, const char* parent = nullptr) {
        const ImGuiWindow* window = ImGui::FindWindowByName("Inspector");
        const int entityKey = static_cast<int>(entt::to_integral(entity));
        ImGuiID seed = ImHashData(&entityKey, sizeof(entityKey), window ? window->ID : 0);
        if (parent != nullptr) seed = ImHashStr(parent, 0, seed);
        const ImGuiID id = ImHashStr(label, 0, seed);
        for (float y = 5.0f; y < 3800.0f; y += 2.0f) {
            for (float x = 12.0f; x < 640.0f; x += parent != nullptr ? 12.0f : 640.0f) {
                ImGui::GetIO().AddMousePosEvent(x, y);
                frame();
                if (hovered != id) continue;
                ImGui::GetIO().AddMouseButtonEvent(0, true);
                frame();
                ImGui::GetIO().AddMouseButtonEvent(0, false);
                frame();
                return true;
            }
        }
        return false;
    }
    entt::registry& registry;
    entt::entity entity;
    InspectorPanel panel;
    ImGuiID hovered{0};
};

void testTheInspectorEditsAViewsCameraAndARenderablesLayers() {
    entt::registry registry;
    const entt::entity view = camera(registry, "View", false, CameraClearMode::DepthOnly);
    {
        InspectorFrames inspector(registry, view);
        CHECK_MSG(inspector.click("Enabled##camera"), "the camera section has an Enabled box");
        CHECK(!cameraOf(registry, view).enabled);
        CHECK_MSG(inspector.click("Layer Mask##camera"), "and a layer mask");
        CHECK(inspector.click("3", "Layer Mask##camera"));
        CHECK_EQ(cameraOf(registry, view).renderLayerMask, kAllRenderLayers & ~(1u << 3));
    }
    const entt::entity thing = registry.create();
    registry.emplace<TagComponent>(thing, TagComponent{"Thing"});
    registry.emplace<TransformComponent>(thing);
    registry.emplace<RenderableComponent>(thing);
    {
        InspectorFrames inspector(registry, thing);
        CHECK_MSG(inspector.click("Render Layers##renderable"), "the renderable section has its layers");
        CHECK(inspector.click("1", "Render Layers##renderable"));
        CHECK_EQ(registry.get<RenderableComponent>(thing).renderLayers, 3u);
    }
    // HP10: the sway's section on the overlay camera, and the recoil pattern's rows.
    registry.emplace<ViewSwayComponent>(view);
    registry.emplace<PlayerAimComponent>(thing);
    registry.emplace<RecoilComponent>(thing);
    {
        InspectorFrames inspector(registry, view);
        CHECK_MSG(inspector.click("Look Lag##sway"), "the view sway section has its look lag");
    }
    {
        InspectorFrames inspector(registry, thing);
        CHECK_MSG(inspector.click("Add Shot##recoil"), "the recoil section adds a shot to the pattern");
        CHECK_EQ(registry.get<RecoilComponent>(thing).pattern.size(), size_t{1});
    }
}

// ---- view-model sway (HP10) --------------------------------------------------------------------------------------------------------

glm::vec3 heading(float yaw, float pitch = 0.0f) { return glm::vec3(std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)); }

// The main view turned `yaw` right of -Z, `pitch` up, at `position`.
CameraComponent viewAt(float yaw, float pitch = 0.0f, const glm::vec3& position = glm::vec3(0.0f)) {
    CameraComponent view;
    view.position = position;
    view.front = heading(yaw, pitch);
    view.right = glm::normalize(glm::cross(view.front, glm::vec3(0.0f, 1.0f, 0.0f)));
    view.up = glm::normalize(glm::cross(view.right, view.front));
    return view;
}

void testAViewModelSwaysBehindTheViewAndCatchesUp() {
    entt::registry registry;
    const entt::entity main = camera(registry, "Main", true);
    const entt::entity hands = camera(registry, "Hands", false, CameraClearMode::DepthOnly);
    const entt::entity other = camera(registry, "Other", false, CameraClearMode::DepthOnly);
    cameraOf(registry, other).priority = 1;   // drawn after the hands, and with no sway
    auto& sway = registry.emplace<ViewSwayComponent>(hands);
    sway.maxAngle = 0.1f;

    std::vector<CameraComponent> views;
    const auto frame = [&](const CameraComponent& presented, float step = 1.0f / 60.0f) {
        views = CameraViews::ComposeOverlays(registry, main, presented);
        ViewSway::PresentOverlays(registry, main, presented, step, views);
        CHECK_EQ(views.size(), size_t{2});
    };
    const auto untouched = [&](const CameraComponent& view, const CameraComponent& presented) {
        return view.front == presented.front && view.right == presented.right && view.up == presented.up && view.position == presented.position;
    };

    // The first frame knows no earlier view: nothing moves.
    frame(viewAt(0.0f));
    CHECK(views.size() == 2 && untouched(views[0], viewAt(0.0f)) && untouched(views[1], viewAt(0.0f)));

    // Turning right, the hands' view is turned further right than the main one (so they trail on screen), by less than the turn.
    frame(viewAt(0.06f));
    const CameraComponent turned = viewAt(0.06f);
    float past = glm::dot(views[0].front, turned.right);
    CHECK_MSG(past > 0.005f && past < std::sin(0.06f), std::to_string(past));
    CHECK(test::nearly(glm::length(views[0].front), 1.0f, 1e-5f) && test::nearly(glm::dot(views[0].front, views[0].right), 0.0f, 1e-5f));
    CHECK(untouched(views[1], turned));   // the other overlay has no sway
    CHECK(views[0].position == turned.position);

    // Still, it catches up and is at last the main view bit for bit.
    for (int i = 0; i < 40; ++i) frame(viewAt(0.06f));
    CHECK(glm::dot(views[0].front, turned.right) < past * 0.1f);
    for (int i = 0; i < 200; ++i) frame(viewAt(0.06f));
    CHECK(untouched(views[0], turned));

    // Looking up, it lags the same way; the limit holds however fast the turn.
    frame(viewAt(0.06f, 0.05f));
    CHECK(glm::dot(views[0].front, viewAt(0.06f, 0.05f).up) > 0.005f);
    frame(viewAt(1.3f, 0.05f));
    CHECK_MSG(std::fabs(sway.angle.x) <= sway.maxAngle + 1e-6f && sway.angle.x > 0.05f, std::to_string(sway.angle.x));

    // No time: nothing moves (a pause), and the next frame carries on from the view it saw.
    const glm::vec2 held = sway.angle;
    frame(viewAt(1.3f, 0.05f), 0.0f);
    CHECK(sway.angle == held);

    // A cut (a turn past a right angle, a jump of metres) starts again at nothing.
    frame(viewAt(-1.8f, 0.05f));
    CHECK(sway.angle == glm::vec2(0.0f) && untouched(views[0], viewAt(-1.8f, 0.05f)));
    frame(viewAt(-1.8f, 0.05f, {10.0f, 0.0f, 0.0f}));
    CHECK(sway.offset == glm::vec3(0.0f));

    // Stepping right, the hands' view goes on further right (they trail left), no further than the limit.
    const CameraComponent stepped = viewAt(-1.8f, 0.05f, glm::vec3(10.0f, 0.0f, 0.0f) + viewAt(-1.8f, 0.05f).right * 0.05f);
    frame(stepped);
    const float along = glm::dot(views[0].position - stepped.position, stepped.right);
    CHECK_MSG(along > 0.005f && along <= sway.maxOffset + 1e-6f, std::to_string(along));
    frame(viewAt(-1.8f, 0.05f, glm::vec3(10.0f, 0.0f, 0.0f) + viewAt(-1.8f, 0.05f).right * 1.5f));
    CHECK(glm::dot(views[0].position, stepped.right) - glm::dot(viewAt(-1.8f, 0.05f, glm::vec3(10.0f, 0.0f, 0.0f) + viewAt(-1.8f, 0.05f).right * 1.5f).position, stepped.right) <=
          sway.maxOffset + 1e-5f);

    // Written to a scene without its running state, and not at all without the component.
    entt::registry scene;
    const entt::entity eye = camera(scene, "Hands", false, CameraClearMode::DepthOnly);
    CHECK(SceneSerializer::SerializeToString(scene).find("ViewSway") == std::string::npos);
    auto& authored = scene.emplace<ViewSwayComponent>(eye);
    authored.lookLag = 0.25f;
    authored.moveLag = 0.75f;
    authored.maxAngle = 0.2f;
    authored.maxOffset = 0.1f;
    authored.recovery = 5.0f;
    authored.angle = {0.1f, 0.1f};
    entt::registry back;
    CHECK(SceneSerializer::DeserializeFromString(back, SceneSerializer::SerializeToString(scene)).ok);
    size_t read = 0;
    for (auto [entity, s] : back.view<ViewSwayComponent>().each()) {
        ++read;
        CHECK(s.lookLag == 0.25f && s.moveLag == 0.75f && s.maxAngle == 0.2f && s.maxOffset == 0.1f && s.recovery == 5.0f);
        CHECK(s.angle == glm::vec2(0.0f) && !s.seen);
    }
    CHECK_EQ(read, size_t{1});
}

void runTests() {
    testTheMainCameraIsWhatItWasWhenNothingSaysOtherwise();
    testADisabledCameraIsPassedOverAndPriorityDecidesAmongPrimaries();
    testAnOverlayCameraIsNotTheFallbackWhileAPlainOneExists();
    testAPrimaryOverlayGivesWayToAPrimaryThatClearsColour();
    testTheRigDrivesTheCameraTheSceneDrawsThrough();
    testTheCamerasDrawnOverTheMainOneAreTheOnesThatDoNotClearColour();
    testOverlaysOfEqualPriorityAreOrderedByStableIdAndCapped();
    testAnOverlayViewLooksFromTheMainCameraThroughItsOwnLens();
    testAViewDrawsTheRenderablesItsMaskShares();
    testADefaultCameraAndRenderableWriteNoNewKey();
    testEveryNewFieldSurvivesASceneAndASnapshot();
    testAnEditOfAViewIsUndone();
    testTheListSaysWhatEachCameraDoes();
    testAClickInTheListSelectsTheCamera();
    testTheInspectorEditsAViewsCameraAndARenderablesLayers();
    testAViewModelSwaysBehindTheViewAndCatchesUp();
}

} // namespace

TEST_MAIN("test_cameraviews", 140)

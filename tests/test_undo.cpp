// Regression tests for editor undo/redo.
//
// The failure modes here are quiet ones: a redo stack that survives a new edit
// replays a scene that no longer exists, a commit that fires mid-drag turns one
// gizmo movement into a hundred steps, and an unbounded stack grows forever in
// a long session. None of those show up as a crash.

#include "TestHarness.hpp"
#include "editor/EditHistory.hpp"
#include "core/Activation.hpp"
#include "core/ComponentCodec.hpp"
#include "core/ComponentFields.hpp"
#include "core/CameraFollow.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/Easing.hpp"
#include "core/EntityLookup.hpp"
#include "core/GlobalState.hpp"
#include "core/NineSliceSystem.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PlayMode.hpp"
#include "core/RenderSettings.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SocketSystem.hpp"
#include "core/SpriteEvents.hpp"
#include "core/TweenSystem.hpp"
#include "editor/EditorLayer.hpp"

#include <imgui.h>

#include <functional>
#include <string>
#include <vector>
#include <cstring>
#include <cmath>

using namespace Supersonic;

static size_t entityCount(entt::registry& registry) {
    size_t count = 0;
    for ([[maybe_unused]] auto entity : registry.view<entt::entity>()) ++count;
    return count;
}

static entt::entity addEntity(entt::registry& registry, const std::string& name,
                              const glm::vec3& position = glm::vec3(0.0f)) {
    const auto entity = registry.create();
    registry.emplace<TagComponent>(entity, name);
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = position;
    return entity;
}

// X2: an undo and a redo rebuild the registry, so every handle the editor held is new; the selection is an entity by its stable id
// (core/EntityIds.hpp) and stays on it. Through the editor's own Undo and Redo, which Ctrl+Z, Ctrl+Y and the Edit menu call.
static void testTheSelectionStaysOnItsEntityAcrossUndoAndRedo() {
    entt::registry registry;
    EntityIds::Attach(registry);   // as the app does, so that its entities have ids
    const auto a = addEntity(registry, "a");
    const auto b = addEntity(registry, "b");
    (void)a;

    EditorLayer layer;
    SerializationResult loaded;
    loaded.ok = true;
    layer.OnSceneLoaded(registry, loaded);   // the history's present is this scene
    const auto selected = [&] { return layer.GetHierarchyPanel().GetSelectedEntity(); };
    const auto tagOfSelection = [&] {
        const entt::entity entity = selected();
        return entity != entt::null && registry.valid(entity) ? registry.get<TagComponent>(entity).tag : std::string("<none>");
    };
    const auto xOfSelection = [&] {
        const entt::entity entity = selected();
        return entity != entt::null && registry.valid(entity) ? registry.get<TransformComponent>(entity).position.x : -1.0f;
    };

    registry.get<TransformComponent>(b).position.x = 5.0f;
    CHECK(layer.HasUnsavedEdits(registry));   // records the step, as the editor's own check does
    layer.GetHierarchyPanel().SetSelectedEntity(b);
    const EntityIds::Id id = EntityIds::Of(registry, b);
    CHECK(id != EntityIds::kNone);

    CHECK(layer.Undo(registry));
    CHECK_MSG(tagOfSelection() == "b" && selected() != entt::null && EntityIds::Of(registry, selected()) == id, "after the undo: " + tagOfSelection());
    CHECK_EQ(xOfSelection(), 0.0f);
    CHECK(layer.Redo(registry));
    CHECK_MSG(tagOfSelection() == "b" && selected() != entt::null && EntityIds::Of(registry, selected()) == id, "after the redo: " + tagOfSelection());
    CHECK_EQ(xOfSelection(), 5.0f);
    CHECK_MSG(!layer.Redo(registry) && tagOfSelection() == "b", "nothing to redo leaves the selection where it is");

    // The selected entity is the one an undo takes away: nothing is selected, and the redo that brings it back does not select it again.
    const auto c = addEntity(registry, "c");
    CHECK(layer.HasUnsavedEdits(registry));
    layer.GetHierarchyPanel().SetSelectedEntity(c);
    CHECK(layer.Undo(registry));
    CHECK_MSG(selected() == entt::null, "the creation was undone: " + tagOfSelection());
    CHECK(layer.Redo(registry));
    CHECK(selected() == entt::null);

    // A deletion undone: the entity comes back, and a selection of another one is still that other one.
    entt::entity bNow = entt::null;
    for (const auto entity : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(entity).tag == "b") bNow = entity;
    }
    registry.destroy(bNow);
    CHECK(layer.HasUnsavedEdits(registry));
    for (const auto entity : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(entity).tag == "c") layer.GetHierarchyPanel().SetSelectedEntity(entity);
    }
    CHECK(layer.Undo(registry));
    CHECK_MSG(tagOfSelection() == "c", "after undoing the deletion of another: " + tagOfSelection());

    // Nothing selected stays nothing.
    layer.GetHierarchyPanel().SetSelectedEntity(entt::null);
    CHECK(layer.Redo(registry));
    CHECK(selected() == entt::null);
}

// X2: Ctrl+Z is read while the left button is still down on the transform gizmo (Ctrl is its snap key). The selection stays on its entity
// across an undo, so a drag that is still going would write the dragged position back over the restored scene on the next frame, record it
// as a new step and lose the redo stack. A step of the history is therefore refused while the button is held, as the history's own check
// waits for it (EditorLayer::HasUnsavedEdits). Real ImGui and ImGuizmo frames through InspectorPanel::RenderGizmo, with no window or device.
static void testUndoAndRedoWaitForTheHeldButtonOfADrag() {
    const ImVec2 viewPos(100.0f, 50.0f);
    const ImVec2 viewSize(800.0f, 600.0f);
    const ImVec2 centre(viewPos.x + viewSize.x * 0.5f, viewPos.y + viewSize.y * 0.5f);

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 720.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.IniFilename = nullptr;
    io.ConfigInputTrickleEventQueue = false;   // a press and the move before it are one frame's input
    io.AddFocusEvent(true);
    {
        entt::registry registry;
        EntityIds::Attach(registry);
        const auto box = addEntity(registry, "box");
        EditorLayer layer;
        SerializationResult loaded;
        loaded.ok = true;
        layer.OnSceneLoaded(registry, loaded);
        const EntityIds::Id id = EntityIds::Of(registry, box);   // given by the history's first snapshot
        CHECK(id != EntityIds::kNone);
        // One earlier edit, so there is a step to undo while the drag is going.
        registry.get<TransformComponent>(box).position.y = 1.0f;
        CHECK(layer.HasUnsavedEdits(registry));
        layer.GetHierarchyPanel().SetSelectedEntity(box);

        CameraComponent camera;   // looks at the box, which is in the middle of the viewport
        camera.position = glm::vec3(0.0f, 1.0f, 10.0f);
        camera.aspect = viewSize.x / viewSize.y;

        const auto frame = [&] {
            ImGui::NewFrame();
            ImGuizmo::BeginFrame();
            ImGui::SetNextWindowPos(viewPos);
            ImGui::SetNextWindowSize(viewSize);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            ImGui::Begin("Viewport", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground);
            layer.GetInspectorPanel().RenderGizmo(registry, layer.GetHierarchyPanel().GetSelectedEntity(), camera, viewPos, viewSize);
            ImGui::End();
            ImGui::PopStyleVar();
            ImGui::Render();
        };
        const auto position = [&] {
            const entt::entity entity = EntityIds::Find(registry, id);
            return entity != entt::null ? registry.get<TransformComponent>(entity).position : glm::vec3(-99.0f);
        };
        const auto at = [](const glm::vec3& p) {
            return "(" + std::to_string(p.x) + ", " + std::to_string(p.y) + ", " + std::to_string(p.z) + ")";
        };

        io.AddMousePosEvent(centre.x, centre.y);
        for (int i = 0; i < 3; ++i) frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMousePosEvent(centre.x + 60.0f, centre.y);
        frame();
        frame();
        const glm::vec3 dragged = position();
        CHECK_MSG(ImGuizmo::IsUsing() && dragged.x > 0.3f, "the drag is on the gizmo, or the case proves nothing: " + at(dragged));

        CHECK_MSG(!layer.Undo(registry), "Ctrl+Z in the middle of the drag takes no step");
        CHECK_MSG(position() == dragged, "and changes nothing: " + at(position()));
        frame();
        CHECK_MSG(position() == dragged, "nor on the frame after: " + at(position()));
        CHECK_MSG(!layer.Redo(registry), "Ctrl+Y in the middle of the drag takes no step either");
        io.AddMousePosEvent(centre.x + 90.0f, centre.y);
        frame();
        frame();
        const glm::vec3 released = position();
        CHECK_MSG(released.x > dragged.x, "the drag goes on: " + at(released));

        io.AddMouseButtonEvent(0, false);
        frame();
        frame();
        CHECK_MSG(position() == released, "let go: " + at(position()));
        CHECK(layer.HasUnsavedEdits(registry));   // the drag is one step, as the editor's own check records it
        CHECK(layer.Undo(registry));
        frame();
        CHECK_MSG(position() == glm::vec3(0.0f, 1.0f, 0.0f), "the undo of the drag holds: " + at(position()));
        CHECK_MSG(layer.Redo(registry), "and the redo stack is there");
        frame();
        CHECK_MSG(position() == released, "redone: " + at(position()));

        // The same wait for a button held anywhere, not only on the gizmo: a brush stroke and a collider or path handle are edits being
        // made too, and each would write over the restored scene.
        io.AddMousePosEvent(viewPos.x + 5.0f, viewPos.y + 5.0f);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        CHECK_MSG(!ImGuizmo::IsUsing(), "the press is on empty viewport, not on a handle");
        CHECK_MSG(!layer.Undo(registry), "no step while any left button is held");
        CHECK_MSG(position() == released, at(position()));
        io.AddMouseButtonEvent(0, false);
        frame();
        CHECK(layer.Undo(registry));
        frame();
        CHECK(position() == glm::vec3(0.0f, 1.0f, 0.0f));
        CHECK(!ImGuizmo::IsUsing());   // ImGuizmo's state is the process's: nothing left for a later case
    }
    ImGui::DestroyContext();
}

// The editor looks for an edit only every few frames (EditorLayer's kFramesBetweenUndoChecks), so Ctrl+Z just after a drag is let go found the drag recorded
// nowhere: it took back the step BEFORE the drag, and the drag was lost with no redo for it. A step of the history records a pending edit first.
static void testUndoAndRedoRecordAnEditTheCheckHasNotSeenYet() {
    const ImVec2 viewPos(100.0f, 50.0f);
    const ImVec2 viewSize(800.0f, 600.0f);
    const ImVec2 centre(viewPos.x + viewSize.x * 0.5f, viewPos.y + viewSize.y * 0.5f);

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 720.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.IniFilename = nullptr;
    io.ConfigInputTrickleEventQueue = false;
    io.AddFocusEvent(true);
    {
        entt::registry registry;
        EntityIds::Attach(registry);
        const auto box = addEntity(registry, "box");
        EditorLayer layer;
        SerializationResult loaded;
        loaded.ok = true;
        layer.OnSceneLoaded(registry, loaded);
        const EntityIds::Id id = EntityIds::Of(registry, box);
        // An earlier edit, recorded: the step a too-early Ctrl+Z took instead of the drag.
        registry.get<TransformComponent>(box).position.y = 1.0f;
        CHECK(layer.HasUnsavedEdits(registry));
        layer.GetHierarchyPanel().SetSelectedEntity(box);

        CameraComponent camera;
        camera.position = glm::vec3(0.0f, 1.0f, 10.0f);
        camera.aspect = viewSize.x / viewSize.y;
        const auto frame = [&] {
            ImGui::NewFrame();
            ImGuizmo::BeginFrame();
            ImGui::SetNextWindowPos(viewPos);
            ImGui::SetNextWindowSize(viewSize);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            ImGui::Begin("Viewport", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground);
            layer.GetInspectorPanel().RenderGizmo(registry, layer.GetHierarchyPanel().GetSelectedEntity(), camera, viewPos, viewSize);
            ImGui::End();
            ImGui::PopStyleVar();
            ImGui::Render();
        };
        const auto position = [&] {
            const entt::entity entity = EntityIds::Find(registry, id);
            return entity != entt::null ? registry.get<TransformComponent>(entity).position : glm::vec3(-99.0f);
        };
        const auto at = [](const glm::vec3& p) {
            return "(" + std::to_string(p.x) + ", " + std::to_string(p.y) + ", " + std::to_string(p.z) + ")";
        };
        const glm::vec3 before(0.0f, 1.0f, 0.0f);

        io.AddMousePosEvent(centre.x, centre.y);
        for (int i = 0; i < 3; ++i) frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMousePosEvent(centre.x + 60.0f, centre.y);
        frame();
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        frame();   // two frames after the release: fewer than the editor waits between its looks, so nothing has recorded the drag
        const glm::vec3 dragged = position();
        CHECK_MSG(dragged.x > 0.3f && !ImGuizmo::IsUsing(), "a drag that was let go, or the case proves nothing: " + at(dragged));

        CHECK(layer.Undo(registry));
        CHECK_MSG(position() == before, "Ctrl+Z takes back the drag and nothing else: " + at(position()));
        CHECK_MSG(layer.Redo(registry), "and the drag can be redone");
        CHECK_MSG(position() == dragged, "as it was let go: " + at(position()));
        CHECK(layer.Undo(registry));
        CHECK(layer.Undo(registry));
        CHECK_MSG(position() == glm::vec3(0.0f), "the step before the drag is still there, after it: " + at(position()));
        CHECK(layer.Redo(registry));
        CHECK(position() == before);

        CHECK(!ImGuizmo::IsUsing());
    }
    ImGui::DestroyContext();
}

// The same for Ctrl+Y: an edit not yet recorded is a new edit, which ends the redo branch. It is kept, not written over by the redo. Without an ImGui context
// there is no pointer, so no button is held.
static void testRedoKeepsAnEditTheCheckHasNotSeenYet() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const auto box = addEntity(registry, "box");
    EditorLayer layer;
    SerializationResult loaded;
    loaded.ok = true;
    layer.OnSceneLoaded(registry, loaded);
    const EntityIds::Id id = EntityIds::Of(registry, box);
    const auto transform = [&]() -> TransformComponent& { return registry.get<TransformComponent>(EntityIds::Find(registry, id)); };
    transform().position.y = 1.0f;
    CHECK(layer.HasUnsavedEdits(registry));
    CHECK(layer.Undo(registry));
    CHECK_EQ(transform().position.y, 0.0f);   // there is a step to redo

    transform().position.z = 4.0f;
    CHECK_MSG(!layer.Redo(registry), "nothing to redo once something new was done");
    CHECK_MSG(transform().position.y == 0.0f && transform().position.z == 4.0f, "and the new edit is kept");
    CHECK(layer.Undo(registry));
    CHECK_MSG(transform().position.z == 0.0f, "and undone on its own");

    // An edit with no step before it at all is one that can be undone.
    layer.OnSceneLoaded(registry, loaded);
    transform().position.x = 2.0f;
    CHECK_MSG(layer.Undo(registry), "the one edit, not yet recorded");
    CHECK_EQ(transform().position.x, 0.0f);
}

static void testFreshHistoryHasNothingToUndo() {
    entt::registry registry;
    addEntity(registry, "Cube");

    EditHistory history;
    history.Reset(registry);

    CHECK_MSG(!history.CanUndo(), "a freshly reset history must have no steps");
    CHECK_MSG(!history.CanRedo(), "and nothing to redo");
    CHECK_MSG(!history.Undo(registry), "undoing an empty history must be a no-op");
    CHECK_MSG(!history.Redo(registry), "and so must redoing one");
}

static void testCommitWithoutChangeRecordsNothing() {
    entt::registry registry;
    addEntity(registry, "Cube");

    EditHistory history;
    history.Reset(registry);

    CHECK_MSG(!history.CommitIfChanged(registry), "an unchanged scene must not become a step");
    CHECK_MSG(!history.CommitIfChanged(registry), "however many times it is asked");
    CHECK_EQ(history.UndoDepth(), size_t{0});
}

static void testUndoRestoresAValueToTheBitAndSeesASmallEdit() {
    // The history is text, and the text was at six significant digits: an undo
    // rounded every transform it restored, and an edit smaller than the sixth
    // digit changed nothing the history could see - the step was never recorded.
    entt::registry registry;
    const auto entity = addEntity(registry, "Cube");
    registry.get<TransformComponent>(entity).position = glm::vec3(1234.5678f, 0.0f, 0.0f);

    EditHistory history;
    history.Reset(registry);

    // 1234.5678f and its neighbour differ in the seventh digit.
    const float before = registry.get<TransformComponent>(entity).position.x;
    const float after = std::nextafter(before, 2000.0f);
    registry.get<TransformComponent>(entity).position.x = after;
    CHECK_MSG(history.CommitIfChanged(registry), "a change below the sixth digit is a change");

    CHECK(history.Undo(registry));
    float restored = 0.0f;
    for (auto e : registry.view<TransformComponent>()) restored = registry.get<TransformComponent>(e).position.x;
    CHECK_MSG(std::memcmp(&restored, &before, sizeof(before)) == 0,
              "undo gives back the exact float, not the nearest six digits of it");
}

static void testUndoRestoresADeletedEntity() {
    entt::registry registry;
    addEntity(registry, "Cube");
    const auto doomed = addEntity(registry, "Sphere");

    EditHistory history;
    history.Reset(registry);

    registry.destroy(doomed);
    CHECK_EQ(entityCount(registry), size_t{1});
    CHECK_MSG(history.CommitIfChanged(registry), "a deletion must be recorded");

    CHECK_MSG(history.Undo(registry), "undo must succeed");
    CHECK_EQ(entityCount(registry), size_t{2});
}

static void testUndoRemovesACreatedEntity() {
    entt::registry registry;
    addEntity(registry, "Cube");

    EditHistory history;
    history.Reset(registry);

    addEntity(registry, "Sphere");
    CHECK(history.CommitIfChanged(registry));

    CHECK(history.Undo(registry));
    CHECK_EQ(entityCount(registry), size_t{1});
}

static void testUndoRestoresAFieldEdit() {
    entt::registry registry;
    const auto entity = addEntity(registry, "Cube", glm::vec3(1.0f, 2.0f, 3.0f));

    EditHistory history;
    history.Reset(registry);

    registry.get<TransformComponent>(entity).position = glm::vec3(9.0f, 9.0f, 9.0f);
    CHECK(history.CommitIfChanged(registry));
    CHECK(history.Undo(registry));

    // The handle is stale after a restore, so the value is checked by name.
    bool found = false;
    for (auto e : registry.view<TagComponent, TransformComponent>()) {
        if (registry.get<TagComponent>(e).tag != "Cube") continue;
        found = true;
        const auto& t = registry.get<TransformComponent>(e);
        CHECK_NEAR(t.position.x, 1.0f);
        CHECK_NEAR(t.position.y, 2.0f);
        CHECK_NEAR(t.position.z, 3.0f);
    }
    CHECK_MSG(found, "the entity must still exist after the undo");
}

// The inspector's ground bias checkbox (HK10) is a plain edit in place: the history sees it because the scene text
// does, and undoing it takes it off again.
// HK9: a surface shader and its numbers are part of the material's snapshot, so changing them is an ordinary history step.
static void testUndoPutsBackASurfaceShaderAndItsNumbers() {
    entt::registry registry;
    const auto entity = addEntity(registry, "Lava");
    registry.emplace<MaterialComponent>(entity);

    EditHistory history;
    history.Reset(registry);

    auto& material = registry.get<MaterialComponent>(entity);
    material.surfaceShaderPath = "assets/shaders/lava.spv";
    material.surfaceParams[1].z = 0.5f;
    CHECK_MSG(history.CommitIfChanged(registry), "naming a shader is an edit");
    registry.get<MaterialComponent>(entity).surfaceParams[2].w = 3.0f;
    CHECK_MSG(history.CommitIfChanged(registry), "and so is a number alone");

    const auto lava = [&] {
        for (auto [e, tag, m] : registry.view<TagComponent, MaterialComponent>().each()) {
            (void)e;
            if (tag.tag == "Lava") return m;
        }
        return MaterialComponent{};
    };
    CHECK(history.Undo(registry));
    CHECK_MSG(lava().surfaceParams[2].w == 0.0f && lava().surfaceParams[1].z == 0.5f, "undone: the last number only");
    CHECK(history.Undo(registry));
    CHECK_MSG(lava().surfaceShaderPath.empty() && lava().surfaceParams[1].z == 0.0f, "undone again: no shader, no numbers");
    CHECK(history.Redo(registry));
    CHECK(history.Redo(registry));
    CHECK_MSG(lava().surfaceShaderPath == "assets/shaders/lava.spv" && lava().surfaceParams[2].w == 3.0f, "redone: all of it");
}

static void testUndoTakesTheGroundBiasOffAgain() {
    entt::registry registry;
    const auto entity = addEntity(registry, "Decal");
    registry.emplace<MaterialComponent>(entity).transparent = true;

    EditHistory history;
    history.Reset(registry);

    registry.get<MaterialComponent>(entity).groundBias = true;
    CHECK_MSG(history.CommitIfChanged(registry), "ticking the box is an edit");
    CHECK(history.Undo(registry));
    int found = 0;
    for (auto [e, tag, material] : registry.view<TagComponent, MaterialComponent>().each()) {
        (void)e;
        if (tag.tag == "Decal") found += material.groundBias ? 100 : 1;
    }
    CHECK_MSG(found == 1, "undone: the decal is there and has no bias");
    CHECK(history.Redo(registry));
    for (auto [e, tag, material] : registry.view<TagComponent, MaterialComponent>().each()) {
        (void)e;
        if (tag.tag == "Decal") CHECK_MSG(material.groundBias, "redone: it has it again");
    }
}

static void testRedoReappliesTheChange() {
    entt::registry registry;
    addEntity(registry, "Cube");

    EditHistory history;
    history.Reset(registry);

    addEntity(registry, "Sphere");
    CHECK(history.CommitIfChanged(registry));

    CHECK(history.Undo(registry));
    CHECK_EQ(entityCount(registry), size_t{1});
    CHECK_MSG(history.CanRedo(), "an undo must leave something to redo");

    CHECK(history.Redo(registry));
    CHECK_EQ(entityCount(registry), size_t{2});
    CHECK_MSG(!history.CanRedo(), "and the redo stack must then be empty");
}

static void testNewEditDiscardsTheRedoBranch() {
    entt::registry registry;
    addEntity(registry, "Cube");

    EditHistory history;
    history.Reset(registry);

    addEntity(registry, "Sphere");
    CHECK(history.CommitIfChanged(registry));
    CHECK(history.Undo(registry));
    CHECK(history.CanRedo());

    // Diverging from the undone state must drop the branch that was undone.
    addEntity(registry, "Cone");
    CHECK(history.CommitIfChanged(registry));
    CHECK_MSG(!history.CanRedo(), "a new edit must invalidate the redo branch");
}

static void testSeveralStepsUnwindInOrder() {
    entt::registry registry;
    EditHistory history;
    history.Reset(registry);

    for (int i = 0; i < 5; ++i) {
        addEntity(registry, "Entity" + std::to_string(i));
        CHECK(history.CommitIfChanged(registry));
    }
    CHECK_EQ(entityCount(registry), size_t{5});
    CHECK_EQ(history.UndoDepth(), size_t{5});

    for (int i = 4; i >= 0; --i) {
        CHECK(history.Undo(registry));
        CHECK_EQ(entityCount(registry), static_cast<size_t>(i));
    }
    CHECK_MSG(!history.CanUndo(), "the history must bottom out at the reset state");
}

static void testHistoryDepthIsBounded() {
    entt::registry registry;
    EditHistory history;
    history.Reset(registry);

    // Deliberately past the cap: an editor left open all day must not grow a
    // snapshot per edit forever.
    for (size_t i = 0; i < EditHistory::kMaxDepth + 20; ++i) {
        addEntity(registry, "Entity" + std::to_string(i));
        history.CommitIfChanged(registry);
    }
    CHECK_EQ(history.UndoDepth(), EditHistory::kMaxDepth);
}

static void testResetClearsBothStacks() {
    entt::registry registry;
    EditHistory history;
    history.Reset(registry);

    addEntity(registry, "Cube");
    CHECK(history.CommitIfChanged(registry));
    CHECK(history.Undo(registry));

    history.Reset(registry);
    CHECK_MSG(!history.CanUndo(), "Reset must drop the undo stack");
    CHECK_MSG(!history.CanRedo(), "and the redo stack with it");
}

static void testLabelsDescribeTheStep() {
    entt::registry registry;
    const auto entity = addEntity(registry, "Cube");
    EditHistory history;
    history.Reset(registry);

    registry.get<TransformComponent>(entity).position.x = 5.0f;
    CHECK(history.CommitIfChanged(registry));
    CHECK_MSG(history.UndoLabel() == "Undo Edit", history.UndoLabel());

    addEntity(registry, "Sphere");
    CHECK(history.CommitIfChanged(registry));
    CHECK_MSG(history.UndoLabel() == "Undo Create Entity", history.UndoLabel());

    CHECK(history.Undo(registry));
    CHECK_MSG(history.RedoLabel() == "Redo Create Entity", history.RedoLabel());
}

static void testCommitBeforeResetSelfInitialises() {
    // The editor never calls Reset explicitly - the first commit of the session
    // has to establish the baseline rather than record a step against an empty
    // scene the user never had.
    entt::registry registry;
    addEntity(registry, "Cube");

    EditHistory history;
    CHECK_MSG(!history.CommitIfChanged(registry), "the first commit is the baseline, not a step");
    CHECK_MSG(!history.CanUndo(), "so there is nothing to undo yet");

    addEntity(registry, "Sphere");
    CHECK_MSG(history.CommitIfChanged(registry), "and the next change is a real step");
}

static void testCommitAfterUndoRecordsNothing() {
    // The editor runs CommitIfChanged at the end of every frame, including the
    // frame Ctrl+Z fired in. Undo used to assume a restore reproduced the exact
    // text it was restored from; it did not, because the serializer rebuilt the
    // scene in the opposite order, so that commit saw a phantom change, pushed a
    // step and cleared the redo stack. Redo could therefore never do anything
    // and undo was stuck at a single step.
    entt::registry registry;
    addEntity(registry, "Cube");

    EditHistory history;
    history.Reset(registry);

    addEntity(registry, "Sphere");
    CHECK(history.CommitIfChanged(registry));
    CHECK(history.Undo(registry));
    CHECK_MSG(history.CanRedo(), "the undo must leave a redo available");

    CHECK_MSG(!history.CommitIfChanged(registry),
              "the frame's commit right after an undo must record nothing");
    CHECK_MSG(history.CanRedo(), "and must not wipe the redo stack");
    CHECK_EQ(entityCount(registry), size_t{1});

    CHECK_MSG(history.Redo(registry), "redo must still work");
    CHECK_EQ(entityCount(registry), size_t{2});
}

static void testUndoWalksBackSeveralStepsThroughFrameCommits() {
    // The same failure, seen from the user's side: undo, undo, undo with a
    // frame commit in between each, as the editor actually runs it.
    entt::registry registry;
    EditHistory history;
    history.Reset(registry);

    for (int i = 0; i < 4; ++i) {
        addEntity(registry, "Entity" + std::to_string(i));
        CHECK(history.CommitIfChanged(registry));
    }
    CHECK_EQ(entityCount(registry), size_t{4});

    for (int expected = 3; expected >= 0; --expected) {
        CHECK(history.Undo(registry));
        history.CommitIfChanged(registry); // the end-of-frame commit
        CHECK_EQ(entityCount(registry), static_cast<size_t>(expected));
    }
}

static void testSnapshotTextIsStableAcrossARoundTrip() {
    // The root cause, pinned directly: capture(restore(T)) must equal T, or
    // every consumer of "has the scene changed?" gets a false positive.
    entt::registry registry;
    const auto a = addEntity(registry, "A", glm::vec3(1.0f, 0.0f, 0.0f));
    addEntity(registry, "B", glm::vec3(2.0f, 0.0f, 0.0f));
    const auto c = addEntity(registry, "C", glm::vec3(3.0f, 0.0f, 0.0f));
    registry.emplace<HierarchyComponent>(c, a);

    // Deliberately awkward floats, and every component block that carries them:
    // a value that does not survive the text round trip makes the whole snapshot
    // unstable, and every consumer of "has the scene changed?" then sees a
    // change that is not there.
    auto& animator = registry.emplace<AnimatorComponent>(c);
    animator.clipName = "Bend";
    animator.time = 0.8333333f;
    animator.speed = 1.4285714f;
    auto& emitter = registry.emplace<ParticleEmitterComponent>(a);
    emitter.emitRate = 33.333333f;
    emitter.particleSize = 0.1234567f;

    const std::string first = SceneSerializer::SerializeToString(registry);
    CHECK(SceneSerializer::DeserializeFromString(registry, first).ok);
    const std::string second = SceneSerializer::SerializeToString(registry);

    CHECK_MSG(first == second, "a scene written, loaded and written again must be identical");

    CHECK(SceneSerializer::DeserializeFromString(registry, second).ok);
    CHECK_MSG(SceneSerializer::SerializeToString(registry) == first,
              "and stable over any number of round trips, not merely period-2");
}

static entt::entity byTag(entt::registry& registry, const std::string& tag) {
    for (auto entity : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(entity).tag == tag) return entity;
    }
    return entt::null;
}

static void testAnIdLessEntityInAnInUseRegistryRecordsNoPhantomStep() {
    // The failure the editor's safety net exists for. In a registry that is in use the loader
    // gives an id to every entity that has none, so an entity made with a bare create() (a
    // future editor feature that forgot, a game's own) is id-less only until the first
    // snapshot is LOADED - and then the live text changes against the history's current text
    // and CommitIfChanged records a step nobody made, which also empties the redo stack.
    //
    // The net is EntityIds::AssignAll at the top of EditHistory::capture, which every Reset,
    // CommitIfChanged, Undo and Redo goes through, and in PlayMode::Play before it snapshots.
    entt::registry registry;
    EntityIds::Attach(registry);
    const auto bare = addEntity(registry, "Bare");
    CHECK_EQ(EntityIds::Of(registry, bare), EntityIds::kNone);

    EditHistory history;
    history.Reset(registry);
    CHECK_MSG(EntityIds::Of(registry, bare) == 1, "the history gave the bare entity its id before it snapshotted");
    CHECK_MSG(!history.CommitIfChanged(registry), "so nothing has changed since the reset");

    // Play then Stop straight after the reset: Stop restores a snapshot, which is where an
    // entity numbered only by the load made the live text differ from the history's present.
    PlayMode play;
    CHECK(play.Play(registry).ok);
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(!history.CommitIfChanged(registry), "Play then Stop is not an edit");
    CHECK_MSG(EntityIds::Of(registry, byTag(registry, "Bare")) == 1, "and the entity has the id it had");

    // A real edit: a second bare entity. Its creation is a step, and it is numbered by the capture.
    const auto second = addEntity(registry, "Second");
    CHECK(history.CommitIfChanged(registry));
    CHECK_EQ(EntityIds::Of(registry, second), EntityIds::Id{2});

    CHECK(history.Undo(registry));
    CHECK_MSG(!history.CommitIfChanged(registry), "an undo is not followed by a phantom step");
    CHECK_MSG(history.CanRedo(), "and the redo it made is still there");
    CHECK(history.Redo(registry));
    CHECK_MSG(!history.CommitIfChanged(registry), "nor is a redo");
    CHECK(history.CanUndo());

    // Play then Stop with a redo waiting: it must neither record a step nor empty the redo stack.
    CHECK(history.Undo(registry));
    CHECK(play.Play(registry).ok);
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(!history.CommitIfChanged(registry), "Play then Stop is not an edit, with a redo waiting either");
    CHECK_MSG(history.CanRedo(), "and it leaves the redo stack alone");

    // And the same entity registered again with no history in the way: period one.
    const std::string first = SceneSerializer::SerializeSnapshot(registry);
    CHECK(SceneSerializer::DeserializeFromString(registry, first).ok);
    CHECK_MSG(SceneSerializer::SerializeSnapshot(registry) == first,
              "a snapshot of an in-use registry written, loaded and written again is the same text");
}

static void testACounterOnlyChangeIsNotAStep() {
    // The snapshot text carries NextEntityId, and it has to: undo and Stop put the counter back
    // with the scene. But a change that moves ONLY the counter - an entity created and destroyed
    // between two checks, which the editor's 8-frame window makes easy - is no edit anyone can
    // see, and recording it would be a step whose undo does nothing and a redo stack emptied for
    // no reason. The comparison leaves that one line out; the snapshot keeps it.
    entt::registry registry;
    EntityIds::Attach(registry);
    const auto keep = addEntity(registry, "Keep");
    EntityIds::AssignIfInUse(registry, keep);
    EditHistory history;
    history.Reset(registry);
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{2});

    const auto transient = addEntity(registry, "Transient");
    CHECK_EQ(EntityIds::AssignIfInUse(registry, transient), EntityIds::Id{2});
    registry.destroy(transient);
    CHECK_EQ(EntityIds::NextToAllocate(registry), EntityIds::Id{3});
    CHECK_MSG(!history.CommitIfChanged(registry), "created and destroyed between two checks is not a step");
    CHECK_MSG(!history.CanUndo() && history.UndoDepth() == 0, "and there is nothing to undo");

    // A real edit after it, and then an undo of that edit: the counter the history holds for the
    // present is the one the registry had (3), not the one the last real step had (2), so the id
    // the transient used is not handed out again by an undo.
    const auto real = addEntity(registry, "Real");
    CHECK_EQ(EntityIds::AssignIfInUse(registry, real), EntityIds::Id{3});
    CHECK(history.CommitIfChanged(registry));
    CHECK(history.Undo(registry));
    CHECK_MSG(EntityIds::NextToAllocate(registry) == 3,
              "the present carried the counter it had: an undo does not put it behind the transient's id");
    CHECK_MSG(history.CanRedo(), "and the undo left a redo");

    // With that redo waiting, another counter-only change must not empty it.
    const auto again = addEntity(registry, "Again");
    EntityIds::AssignIfInUse(registry, again);
    registry.destroy(again);
    CHECK_MSG(!history.CommitIfChanged(registry), "a counter-only change with a redo waiting records nothing");
    CHECK_MSG(history.CanRedo(), "and does not empty the redo stack");
    CHECK(history.Redo(registry));
    CHECK_MSG(byTag(registry, "Real") != entt::null, "the redo still brings the real edit back");
}

static void testUndoRestoresADeletedEntityWithItsId() {
    entt::registry registry;
    EntityIds::Attach(registry);
    std::vector<entt::entity> made;
    for (int i = 1; i <= 7; ++i) {
        made.push_back(addEntity(registry, "E" + std::to_string(i)));
        EntityIds::Assign(registry, made.back());
    }
    CHECK_EQ(EntityIds::Of(registry, made[6]), EntityIds::Id{7});

    EditHistory history;
    history.Reset(registry);
    registry.destroy(made[6]);
    CHECK(history.CommitIfChanged(registry));
    CHECK_MSG(EntityIds::Find(registry, 7) == entt::null, "id 7 went with its entity");

    CHECK(history.Undo(registry));
    const entt::entity back = EntityIds::Find(registry, 7);
    CHECK_MSG(back != entt::null && registry.get<TagComponent>(back).tag == "E7",
              "undo brings the entity back with the id it had");
    const auto next = addEntity(registry, "Next");
    CHECK_MSG(EntityIds::AssignIfInUse(registry, next) == 8, "and the next entity does not take 7");
}

static void testAnEntitysGroupsAreAStepAndSurviveUndoRedoAndPlayStop() {
    // GroupsComponent is authored data, so it is in the codec and must be in the history: a component the
    // codec does not write is silently destroyed by every undo and every Stop. The change itself has to
    // be a step too, and a group touched during Play must not leak out of it.
    entt::registry registry;
    EntityIds::Attach(registry);
    const auto enemy = addEntity(registry, "Goblin");
    EntityIds::Assign(registry, enemy);
    EntityLookup::AddToGroup(registry, enemy, "enemies");

    EditHistory history;
    history.Reset(registry);
    EntityLookup::AddToGroup(registry, enemy, "bosses");
    CHECK_MSG(history.CommitIfChanged(registry), "putting an entity in a group is a step");
    CHECK(history.Undo(registry));
    {
        const auto* groups = registry.try_get<GroupsComponent>(EntityIds::Find(registry, 1));
        CHECK_MSG(groups != nullptr && groups->names == std::vector<std::string>({"enemies"}),
                  "undo restores the groups the entity had, and does not drop them");
    }
    CHECK(history.Redo(registry));
    {
        const auto* groups = registry.try_get<GroupsComponent>(EntityIds::Find(registry, 1));
        CHECK_MSG(groups != nullptr && groups->names == std::vector<std::string>({"bosses", "enemies"}),
                  "redo puts the second one back, sorted");
    }

    PlayMode play;
    CHECK(play.Play(registry).ok);
    EntityLookup::RemoveFromGroup(registry, EntityIds::Find(registry, 1), "bosses");
    EntityLookup::AddToGroup(registry, EntityIds::Find(registry, 1), "ghosts");
    CHECK(play.Stop(registry).ok);
    const auto* after = registry.try_get<GroupsComponent>(EntityIds::Find(registry, 1));
    CHECK_MSG(after != nullptr && after->names == std::vector<std::string>({"bosses", "enemies"}),
              "Stop restores the groups the scene had at Play");
}

static void testAnEntitysActiveFlagIsAStepAndSurvivesUndoRedoAndPlayStop() {
    // InactiveComponent is authored data (card S5), so it is in the codec and must be in the history: a component the
    // codec does not write is silently destroyed by every undo and every Stop (CONTRIBUTING.md, Serialization).
    // Switching an entity off is an edit like any other and has to be a step, and a flag a game flips during Play
    // must not leak out of it.
    entt::registry registry;
    EntityIds::Attach(registry);
    const auto crate = addEntity(registry, "Crate");
    EntityIds::Assign(registry, crate);

    EditHistory history;
    history.Reset(registry);
    Activation::SetActive(registry, crate, false);
    CHECK_MSG(history.CommitIfChanged(registry), "switching an entity off is a step");
    CHECK(history.Undo(registry));
    CHECK_MSG(!registry.all_of<InactiveComponent>(EntityIds::Find(registry, 1)), "undo switches it back on");
    CHECK(history.Redo(registry));
    CHECK_MSG(registry.all_of<InactiveComponent>(EntityIds::Find(registry, 1)), "redo switches it off again");

    // A subtree: the flag is on the root and the child answers through the parent.
    const auto child = addEntity(registry, "Child");
    EntityIds::Assign(registry, child);
    registry.emplace<HierarchyComponent>(child, EntityIds::Find(registry, 1));
    CHECK(history.CommitIfChanged(registry));
    CHECK(history.Undo(registry));
    CHECK(history.Redo(registry));
    CHECK_MSG(!Activation::IsActive(registry, EntityIds::Find(registry, 2)),
              "the child of an inactive entity is still inactive after an undo and a redo");

    PlayMode play;
    CHECK(play.Play(registry).ok);
    Activation::SetActive(registry, EntityIds::Find(registry, 1), true);
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(registry.all_of<InactiveComponent>(EntityIds::Find(registry, 1)),
              "Stop restores the flag the scene had at Play");
}

static void testAnEntitysPersistOnLoadTagIsAStepAndSurvivesUndoRedoAndPlayStop() {
    // PersistOnLoadComponent is authored data (card S19), so it is in the codec and in the history, like the Active flag: an undo that
    // lost it would turn a level switch's kept entity into one that is destroyed. And Stop gives the snapshot's world back, so a tag a
    // game wrote during Play does not leak out of it (and a kept entity of the play world is not in the edit world).
    entt::registry registry;
    EntityIds::Attach(registry);
    const auto hero = addEntity(registry, "Hero");
    EntityIds::Assign(registry, hero);

    EditHistory history;
    history.Reset(registry);
    registry.emplace<PersistOnLoadComponent>(hero);
    CHECK_MSG(history.CommitIfChanged(registry), "keeping an entity across scene switches is a step");
    CHECK(history.Undo(registry));
    CHECK_MSG(!registry.all_of<PersistOnLoadComponent>(EntityIds::Find(registry, 1)), "undo takes the tag off");
    CHECK(history.Redo(registry));
    CHECK_MSG(registry.all_of<PersistOnLoadComponent>(EntityIds::Find(registry, 1)), "redo puts it back");

    PlayMode play;
    CHECK(play.Play(registry).ok);
    CHECK_MSG(registry.all_of<PersistOnLoadComponent>(EntityIds::Find(registry, 1)), "Play keeps what the scene had (the snapshot carries the tag)");
    registry.remove<PersistOnLoadComponent>(EntityIds::Find(registry, 1));
    const auto spawned = addEntity(registry, "SpawnedInPlay");
    EntityIds::Assign(registry, spawned);
    registry.emplace<PersistOnLoadComponent>(spawned);
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(registry.all_of<PersistOnLoadComponent>(EntityIds::Find(registry, 1)), "Stop restores the tag the scene had at Play");
    size_t kept = 0;
    for (const auto entity : registry.view<PersistOnLoadComponent>()) {
        (void)entity;
        ++kept;
    }
    CHECK_MSG(kept == 1, "and the entity the play world made, with its tag, is not in the edit world: " + std::to_string(kept));
}

static void testTheGlobalsAreStateOfTheSnapshotSoStopForgetsWhatPlayMadeAndAnUndoRestoresThem() {
    // The globals (card S19, core/GlobalState.hpp) are in the snapshot while there are any, so Stop puts back what Play found and an undo step puts back
    // what its snapshot held. Without it a score set during Play outlived Stop, and the next Play began with it.
    entt::registry registry;
    EntityIds::Attach(registry);
    const auto hero = addEntity(registry, "Hero");
    EntityIds::Assign(registry, hero);
    GlobalState::Of(registry).SetFloat("score", 3.0f);
    GlobalState::Of(registry).SetString("slot", "A");

    PlayMode play;
    CHECK(play.Play(registry).ok);
    CHECK_MSG(GlobalState::Of(registry).GetFloat("score") == 3.0f && GlobalState::Of(registry).GetString("slot") == "A", "Play does not disturb them (it snapshots, and loads nothing)");
    GlobalState::Of(registry).SetFloat("score", 900.0f);
    GlobalState::Of(registry).SetFloat("made-in-play", 1.0f);
    GlobalState::Of(registry).SetString("slot", "C");
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(GlobalState::Of(registry).GetFloat("score") == 3.0f && GlobalState::Of(registry).GetString("slot") == "A", "Stop puts back the values Play found");
    CHECK_MSG(!GlobalState::Of(registry).HasFloat("made-in-play") && GlobalState::Of(registry).FloatCount() == 1, "and takes away what Play made");

    // A Play that started with none: whatever it set is gone at Stop.
    entt::registry bare;
    EntityIds::Attach(bare);
    const auto lone = addEntity(bare, "Lone");
    EntityIds::Assign(bare, lone);
    PlayMode playBare;
    CHECK(playBare.Play(bare).ok);
    GlobalState::Of(bare).SetFloat("score", 7.0f);
    CHECK(playBare.Stop(bare).ok);
    CHECK_MSG(GlobalState::Of(bare).Empty(), "a Play that began with no globals ends with none");

    // History: the store is part of what a step compares, and an undo puts back the store its snapshot held.
    entt::registry edited;
    EntityIds::Attach(edited);
    const auto thing = addEntity(edited, "Thing");
    EntityIds::Assign(edited, thing);
    EditHistory history;
    history.Reset(edited);
    GlobalState::Of(edited).SetFloat("score", 5.0f);
    CHECK_MSG(history.CommitIfChanged(edited), "a change to the globals is a step, as a change to a component is");
    CHECK(history.Undo(edited));
    CHECK_MSG(GlobalState::Of(edited).Empty(), "undo puts back the store it found: none");
    CHECK(history.Redo(edited));
    CHECK_MSG(GlobalState::Of(edited).GetFloat("score") == 5.0f && GlobalState::Of(edited).FloatCount() == 1, "redo puts the value back");
}

static void testEmitterSettingsSurviveAnUndo() {
    // The emitter was written as a bare `true`, so every authored setting was
    // reset by the next undo - and, because the text never changed when those
    // fields were edited, the edit was not undoable in the first place.
    entt::registry registry;
    const auto emitterEntity = addEntity(registry, "Emitter");
    auto& emitter = registry.emplace<ParticleEmitterComponent>(emitterEntity);
    emitter.emitRate = 60.0f;
    emitter.particleLifetime = 7.5f;
    emitter.maxParticles = 512;
    emitter.startColor = glm::vec4(0.1f, 0.2f, 0.9f, 1.0f);
    emitter.particleSize = 0.25f;

    EditHistory history;
    history.Reset(registry);

    // An unrelated edit elsewhere in the scene.
    const auto other = addEntity(registry, "Cube");
    registry.get<TransformComponent>(other).position.x = 5.0f;
    CHECK(history.CommitIfChanged(registry));
    CHECK(history.Undo(registry));

    bool found = false;
    for (auto e : registry.view<ParticleEmitterComponent>()) {
        found = true;
        const auto& restored = registry.get<ParticleEmitterComponent>(e);
        CHECK_NEAR(restored.emitRate, 60.0f);
        CHECK_NEAR(restored.particleLifetime, 7.5f);
        CHECK_EQ(restored.maxParticles, uint32_t{512});
        CHECK_NEAR(restored.startColor.z, 0.9f);
        CHECK_NEAR(restored.particleSize, 0.25f);
    }
    CHECK_MSG(found, "the emitter must still exist");
}

static void testEmitterEditIsItselfUndoable() {
    entt::registry registry;
    const auto emitterEntity = addEntity(registry, "Emitter");
    registry.emplace<ParticleEmitterComponent>(emitterEntity);

    EditHistory history;
    history.Reset(registry);

    registry.get<ParticleEmitterComponent>(emitterEntity).emitRate = 99.0f;
    CHECK_MSG(history.CommitIfChanged(registry), "changing an emitter field must be a recordable edit");
    CHECK(history.Undo(registry));

    for (auto e : registry.view<ParticleEmitterComponent>()) {
        CHECK_NEAR(registry.get<ParticleEmitterComponent>(e).emitRate, 10.0f);
    }
}

// X6: each new authored field is an edit that can be undone and redone, and so is a change to the burst list. (Undo is the scene text, so a
// field the codec leaves out is an edit that commits nothing, which is what this holds against.)
static void testEveryNewEmitterFieldAndTheBurstListAreUndoable() {
    using Edit = void (*)(ParticleEmitterComponent&);
    const Edit edits[] = {
        [](ParticleEmitterComponent& e) { e.seed = 77u; },
        [](ParticleEmitterComponent& e) { e.shape = EmitterShape::Hemisphere; },
        [](ParticleEmitterComponent& e) { e.shapeSize = glm::vec3(2.0f, 3.0f, 4.0f); },
        [](ParticleEmitterComponent& e) { e.shapeShell = true; },
        [](ParticleEmitterComponent& e) { e.coneAngle = 61.0f; },
        [](ParticleEmitterComponent& e) { e.direction = EmitterDirection::Axis; },
        [](ParticleEmitterComponent& e) { e.directionAxis = glm::vec3(0.0f, 0.0f, 1.0f); },
        [](ParticleEmitterComponent& e) { e.speedMin = 0.125f; },
        [](ParticleEmitterComponent& e) { e.speedMax = 8.0f; },
        [](ParticleEmitterComponent& e) { e.duration = 4.5f; },
        [](ParticleEmitterComponent& e) { e.loop = false; },
        [](ParticleEmitterComponent& e) { e.prewarm = true; },
        [](ParticleEmitterComponent& e) { e.playOnAwake = false; },
        [](ParticleEmitterComponent& e) { e.bursts.push_back(EmitterBurst{1.0f, 12u, 2u, 0.5f}); },
    };
    int index = 0;
    for (const Edit edit : edits) {
        entt::registry registry;
        const auto entity = addEntity(registry, "Emitter");
        registry.emplace<ParticleEmitterComponent>(entity);
        EditHistory history;
        history.Reset(registry);

        edit(registry.get<ParticleEmitterComponent>(entity));
        const std::string label = "emitter edit " + std::to_string(index++);
        CHECK_MSG(history.CommitIfChanged(registry), label + " is a recordable edit");
        const ParticleEmitterComponent edited = registry.get<ParticleEmitterComponent>(entity);
        CHECK_MSG(history.Undo(registry), label + " undoes");

        // The component after the undo is the default one in every authored field, and after the redo it is the edited one.
        const auto compare = [&](const ParticleEmitterComponent& a, const ParticleEmitterComponent& b) {
            return a.seed == b.seed && a.shape == b.shape && a.shapeSize == b.shapeSize && a.shapeShell == b.shapeShell &&
                   a.coneAngle == b.coneAngle && a.direction == b.direction && a.directionAxis == b.directionAxis &&
                   a.speedMin == b.speedMin && a.speedMax == b.speedMax && a.duration == b.duration && a.loop == b.loop &&
                   a.prewarm == b.prewarm && a.playOnAwake == b.playOnAwake && a.bursts == b.bursts;
        };
        const ParticleEmitterComponent defaults;
        for (auto e : registry.view<ParticleEmitterComponent>()) {
            CHECK_MSG(compare(registry.get<ParticleEmitterComponent>(e), defaults), label + ": undone to the defaults");
        }
        CHECK_MSG(history.Redo(registry), label + " redoes");
        for (auto e : registry.view<ParticleEmitterComponent>()) {
            CHECK_MSG(compare(registry.get<ParticleEmitterComponent>(e), edited), label + ": redone to the edit");
        }
    }

    // A burst list is undone as a whole: adding, then editing one burst, then removing it, each its own step.
    entt::registry registry;
    const auto entity = addEntity(registry, "Emitter");
    registry.emplace<ParticleEmitterComponent>(entity);
    EditHistory history;
    history.Reset(registry);
    registry.get<ParticleEmitterComponent>(entity).bursts.push_back(EmitterBurst{0.0f, 10u, 1u, 0.1f});
    CHECK(history.CommitIfChanged(registry));
    registry.get<ParticleEmitterComponent>(entity).bursts[0].count = 30u;
    CHECK_MSG(history.CommitIfChanged(registry), "changing one burst's count is an edit");
    registry.get<ParticleEmitterComponent>(entity).bursts.clear();
    CHECK_MSG(history.CommitIfChanged(registry), "removing the last burst is an edit");
    CHECK(history.Undo(registry));
    for (auto e : registry.view<ParticleEmitterComponent>()) {
        CHECK_MSG(registry.get<ParticleEmitterComponent>(e).bursts.size() == 1 && registry.get<ParticleEmitterComponent>(e).bursts[0].count == 30u,
                  "undoing the removal brings the edited burst back");
    }
    CHECK(history.Undo(registry));
    for (auto e : registry.view<ParticleEmitterComponent>()) {
        CHECK_MSG(registry.get<ParticleEmitterComponent>(e).bursts.size() == 1 && registry.get<ParticleEmitterComponent>(e).bursts[0].count == 10u,
                  "undoing the edit brings the first count back");
    }

    // The play state and the pool are not edits: a playing emitter with live particles commits nothing.
    entt::registry running;
    const auto live = addEntity(running, "Emitter");
    auto& component = running.emplace<ParticleEmitterComponent>(live);
    EditHistory runningHistory;
    runningHistory.Reset(running);
    component.playState = EmitterPlayState::Playing;
    component.systemTime = 3.0f;
    component.pendingBurst = 5u;
    component.spawnCount = 12u;
    component.emitAccumulator = 0.5f;
    component.particles.resize(8);
    CHECK_MSG(!runningHistory.CommitIfChanged(running), "play state and the pool are presentation: no edit");
}

static void testColliderAndCameraFlagsSurviveAnUndo() {
    // SphereColliderComponent and AudioListenerComponent were not serialised at
    // all, and BoxCollider::isTrigger and Camera::isPrimary were dropped - so an
    // undo silently deleted colliders and moved the primary camera.
    entt::registry registry;

    const auto ball = addEntity(registry, "Ball");
    auto& sphere = registry.emplace<SphereColliderComponent>(ball);
    sphere.radius = 1.75f;
    sphere.isTrigger = true;

    const auto crate = addEntity(registry, "Crate");
    registry.emplace<BoxColliderComponent>(crate).isTrigger = true;

    const auto camA = addEntity(registry, "Camera A");
    registry.emplace<CameraComponent>(camA).isPrimary = false;
    const auto camB = addEntity(registry, "Camera B");
    registry.emplace<CameraComponent>(camB).isPrimary = true;

    const auto ears = addEntity(registry, "Listener");
    registry.emplace<AudioListenerComponent>(ears);

    EditHistory history;
    history.Reset(registry);

    addEntity(registry, "Something Else");
    CHECK(history.CommitIfChanged(registry));
    CHECK(history.Undo(registry));

    bool sawSphere = false, sawTriggerBox = false, sawListener = false;
    for (auto e : registry.view<TagComponent>()) {
        const std::string& tag = registry.get<TagComponent>(e).tag;
        if (tag == "Ball") {
            const auto* restored = registry.try_get<SphereColliderComponent>(e);
            CHECK_MSG(restored != nullptr, "the sphere collider must survive an undo");
            if (restored) {
                sawSphere = true;
                CHECK_NEAR(restored->radius, 1.75f);
                CHECK_MSG(restored->isTrigger, "and keep its trigger flag");
            }
        }
        if (tag == "Crate") {
            const auto* restored = registry.try_get<BoxColliderComponent>(e);
            if (restored) sawTriggerBox = restored->isTrigger;
        }
        if (tag == "Listener") sawListener = registry.all_of<AudioListenerComponent>(e);
        if (tag == "Camera B") {
            CHECK_MSG(registry.get<CameraComponent>(e).isPrimary,
                      "the primary camera must stay the primary camera");
        }
        if (tag == "Camera A") {
            CHECK_MSG(!registry.get<CameraComponent>(e).isPrimary,
                      "and a non-primary camera must not become one");
        }
    }
    CHECK_MSG(sawSphere, "the ball entity must be found");
    CHECK_MSG(sawTriggerBox, "the box collider's trigger flag must survive");
    CHECK_MSG(sawListener, "the audio listener must survive");
}

// The solver settings the registry holds NOW: FAILS by name when the context has none (an undo or a Stop that dropped them) and hands back the defaults, because `get` of a
// context variable that is not there is undefined behaviour (in Release a segmentation fault with no FAIL line at all).
static const SolverSettings& solverNow(entt::registry& registry) {
    static const SolverSettings none;
    const auto* settings = registry.ctx().find<PhysicsSettings>();
    CHECK_MSG(settings != nullptr, "the registry holds PhysicsSettings");
    return settings != nullptr ? settings->solver : none;
}

static void testASolverSettingEditIsOneUndoStepAndSurvivesPlayAndStop() {
    // S32: the Inspector edits PhysicsSettings in place. Undo, redo and Play/Stop all work by serialising the registry, so a setting the scene
    // text does not carry is silently reset by the next undo and never recorded as a step: what is held here is that it IS carried.
    entt::registry registry;
    addEntity(registry, "Cube");
    registry.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});

    EditHistory history;
    history.Reset(registry);
    CHECK_MSG(!history.CommitIfChanged(registry), "the default settings are no change");

    registry.ctx().get<PhysicsSettings>().solver.slop = 0.0123456789f;
    CHECK_MSG(history.CommitIfChanged(registry), "an edit of solver.slop is a step");
    CHECK_MSG(!history.CommitIfChanged(registry), "and one step, however often it is asked");
    CHECK_EQ(history.UndoDepth(), size_t{1});

    // A drag that passes through an unsafe value is the value the solver uses: iterations 0 is recorded as 1, and so is a later 1.
    registry.ctx().get<PhysicsSettings>().solver.velocityIterations = 0;
    CHECK_MSG(history.CommitIfChanged(registry), "a mid-drag zero in the iteration count is recorded as the 1 it is used as");
    registry.ctx().get<PhysicsSettings>().solver.velocityIterations = 1;
    CHECK_MSG(!history.CommitIfChanged(registry), "and the 1 that follows it is the same state, not a second step");

    CHECK(history.Undo(registry));
    CHECK_MSG(solverNow(registry).velocityIterations == 8, "undo gives the iteration count back");
    CHECK_MSG(solverNow(registry).slop == 0.0123456789f, "and leaves the slop, to the bit");
    CHECK(history.Undo(registry));
    CHECK_MSG(solverNow(registry).IsDefault(), "a second undo is back to the defaults");
    CHECK(history.Redo(registry));
    CHECK_MSG(solverNow(registry).slop == 0.0123456789f, "and redo puts the slop back, to the bit");

    // Play snapshots the scene and Stop restores it: a setting edited while playing is live tuning, discarded at Stop.
    PlayMode play;
    CHECK(play.Play(registry).ok);
    auto* playing = registry.ctx().find<PhysicsSettings>();
    CHECK_MSG(playing != nullptr, "Play leaves the settings in the context");
    if (playing != nullptr) {
        playing->solver.sleepTime = 3.0f;
        playing->solver.slop = 0.5f;
    }
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(solverNow(registry).sleepTime == 0.5f && solverNow(registry).slop == 0.0123456789f,
              "Stop restores the settings the scene had at Play, and discards the ones tuned during it");
}

static void testInterpolationIsOneUndoStepAndSurvivesPlayAndStop() {
    // Card S17, step 4: an entity made interpolated, its teleport distance and the world's "interpolate dynamic bodies" switch are scene state the
    // Inspector edits in place; undo, redo and Play/Stop all work by serialising the registry, so what is held is that each IS carried and each is ONE step.
    entt::registry registry;
    const auto crate = addEntity(registry, "Crate");
    registry.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});

    // The entity and its component as the registry holds them NOW. An undo, a redo and a Stop reload the scene, so a handle taken before
    // them is not the entity: it is found again by its name. FAILS by name when it is not there (a `get` of a missing component is UB).
    const auto crateNow = [&]() {
        for (const auto entity : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(entity).tag == "Crate") return entity;
        }
        return entt::entity{entt::null};
    };
    const auto interpolated = [&]() -> InterpolatedTransformComponent& {
        static InterpolatedTransformComponent none;
        const entt::entity entity = crateNow();
        auto* found = entity == entt::null ? nullptr : registry.try_get<InterpolatedTransformComponent>(entity);
        CHECK_MSG(found != nullptr, "the entity is interpolated");
        return found != nullptr ? *found : none;
    };

    EditHistory history;
    history.Reset(registry);

    registry.emplace<InterpolatedTransformComponent>(crate);   // the handle is good until the first undo   // "Add Component > Interpolated"
    CHECK_MSG(history.CommitIfChanged(registry), "adding the component is a step");
    interpolated().teleportDistance = 12.5f;
    CHECK_MSG(history.CommitIfChanged(registry), "and so is its distance");
    CHECK_MSG(!history.CommitIfChanged(registry), "once");
    registry.ctx().get<PhysicsSettings>().interpolateDynamicBodies = true;
    CHECK_MSG(history.CommitIfChanged(registry), "and so is the world switch");
    // The runtime fields move on every tick and are not an edit.
    interpolated().captured = true;
    interpolated().currentPosition = glm::vec3(4.0f);
    CHECK_MSG(!history.CommitIfChanged(registry), "a tick of interpolation is not an edit");
    CHECK_EQ(history.UndoDepth(), size_t{3});

    CHECK(history.Undo(registry));
    CHECK_MSG(!registry.ctx().get<PhysicsSettings>().interpolateDynamicBodies, "undo turns the switch back off");
    CHECK(history.Undo(registry));
    CHECK_MSG(crateNow() != entt::null && registry.all_of<InterpolatedTransformComponent>(crateNow()) && interpolated().teleportDistance == 0.0f,
              "undo gives the distance back");
    CHECK(history.Undo(registry));
    CHECK_MSG(!registry.all_of<InterpolatedTransformComponent>(crateNow()), "and the last undo takes the component away");
    CHECK(history.Redo(registry));
    CHECK(history.Redo(registry));
    CHECK_MSG(interpolated().teleportDistance == 12.5f, "redo puts the distance back, to the bit");

    PlayMode play;
    CHECK(play.Play(registry).ok);
    interpolated().teleportDistance = 99.0f;
    registry.ctx().get<PhysicsSettings>().interpolateDynamicBodies = false;
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(interpolated().teleportDistance == 12.5f, "Stop restores the authored distance and discards the tuned one");
    CHECK_MSG(!interpolated().captured, "and the interpolation starts over, as a loaded entity does");
}

// HK5 step 1: the sun's shadow distance and split lambda are scene settings the Inspector edits in place; undo, redo and Play/Stop work by serialising the registry, so what is held is
// that each is carried and each is one step.
static void testTheShadowSettingsAreAStepEachAndSurviveUndoRedoAndPlayStop() {
    entt::registry registry;
    addEntity(registry, "Cube");
    registry.ctx().insert_or_assign<RenderSettings>(RenderSettings{});
    const auto now = [&]() { return registry.ctx().get<RenderSettings>(); };

    EditHistory history;
    history.Reset(registry);
    CHECK_MSG(!history.CommitIfChanged(registry), "the default settings are no change");

    registry.ctx().get<RenderSettings>().shadowDistance = 150.0f;
    CHECK_MSG(history.CommitIfChanged(registry), "an edit of the shadow distance is a step");
    registry.ctx().get<RenderSettings>().shadowSplitLambda = 0.4f;
    CHECK_MSG(history.CommitIfChanged(registry), "and so is one of the split lambda");
    CHECK_EQ(history.UndoDepth(), size_t{2});

    CHECK(history.Undo(registry));
    CHECK_MSG(now().shadowSplitLambda == 0.85f && now().shadowDistance == 150.0f, "undo gives the lambda back and leaves the distance");
    CHECK(history.Undo(registry));
    CHECK_MSG(now().shadowDistance == 60.0f, "and a second the distance");
    CHECK(history.Redo(registry));
    CHECK_MSG(now().shadowDistance == 150.0f, "redo puts it back");

    PlayMode play;
    CHECK(play.Play(registry).ok);
    registry.ctx().get<RenderSettings>().shadowDistance = 5.0f;
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(now().shadowDistance == 150.0f, "Stop restores the distance the scene had at Play");
}

// HK7 step 2: the mist layer's base and falloff, edited in place like the fog beside them.
static void testTheHeightFogIsAStepEachAndSurvivesUndoRedoAndPlayStop() {
    entt::registry registry;
    addEntity(registry, "Cube");
    registry.ctx().insert_or_assign<RenderSettings>(RenderSettings{});
    const auto now = [&]() { return registry.ctx().get<RenderSettings>(); };

    EditHistory history;
    history.Reset(registry);
    registry.ctx().get<RenderSettings>().fogHeightFalloff = 0.2f;
    CHECK_MSG(history.CommitIfChanged(registry), "an edit of the falloff is a step");
    registry.ctx().get<RenderSettings>().fogBaseHeight = 7.0f;
    CHECK_MSG(history.CommitIfChanged(registry), "and so is one of the base height");
    CHECK_EQ(history.UndoDepth(), size_t{2});

    CHECK(history.Undo(registry));
    CHECK_MSG(now().fogBaseHeight == 0.0f && now().fogHeightFalloff == 0.2f, "undo gives the base back and leaves the falloff");
    CHECK(history.Undo(registry));
    CHECK_MSG(now().fogHeightFalloff == 0.0f, "and a second the falloff");
    CHECK(history.Redo(registry));
    CHECK(history.Redo(registry));
    CHECK_MSG(now().fogBaseHeight == 7.0f && now().fogHeightFalloff == 0.2f, "redo puts both back");

    PlayMode play;
    CHECK(play.Play(registry).ok);
    registry.ctx().get<RenderSettings>().fogBaseHeight = -1.0f;
    registry.ctx().get<RenderSettings>().fogHeightFalloff = 5.0f;
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(now().fogBaseHeight == 7.0f && now().fogHeightFalloff == 0.2f, "Stop restores the mist the scene had at Play");
}

// Card S21 B1: the finishing settings, edited in place like the fog.
static void testTheFinishingSettingsSurviveUndoRedoAndPlayStop() {
    entt::registry registry;
    addEntity(registry, "Cube");
    registry.ctx().insert_or_assign<RenderSettings>(RenderSettings{});
    const auto now = [&]() { return registry.ctx().get<RenderSettings>(); };

    EditHistory history;
    history.Reset(registry);
    registry.ctx().get<RenderSettings>().toneMap = RenderSettings::ToneMap::AgX;
    CHECK_MSG(history.CommitIfChanged(registry), "choosing a tone map is a step");
    registry.ctx().get<RenderSettings>().vignette = 0.5f;
    CHECK_MSG(history.CommitIfChanged(registry), "and so is a vignette");

    CHECK(history.Undo(registry));
    CHECK_MSG(now().vignette == 0.0f && now().toneMap == RenderSettings::ToneMap::AgX, "undo gives the vignette back and leaves the tone map");
    CHECK(history.Undo(registry));
    CHECK_MSG(now().toneMap == RenderSettings::ToneMap::Reinhard, "and a second the tone map");
    CHECK(history.Redo(registry));
    CHECK(history.Redo(registry));
    CHECK_MSG(now().vignette == 0.5f && now().toneMap == RenderSettings::ToneMap::AgX, "redo puts both back");

    // The grade (HK6 stage A) is a step of its own, and the reset the inspector offers is one too.
    registry.ctx().get<RenderSettings>().grade.saturation = 0.25f;
    CHECK_MSG(history.CommitIfChanged(registry), "a grade is a step");
    registry.ctx().get<RenderSettings>().grade = RenderSettings::Grade{};
    CHECK_MSG(history.CommitIfChanged(registry), "and so is resetting it");
    CHECK(history.Undo(registry));
    CHECK_MSG(now().grade.saturation == 0.25f, "undoing the reset gives the grade back");
    CHECK(history.Undo(registry));
    CHECK_MSG(now().grade == RenderSettings::Grade{} && now().vignette == 0.5f, "and a second takes it away, leaving the vignette");
    CHECK(history.Redo(registry));
    CHECK_MSG(now().grade.saturation == 0.25f, "redo puts it back");

    PlayMode play;
    CHECK(play.Play(registry).ok);
    registry.ctx().get<RenderSettings>().grain = 0.1f;
    registry.ctx().get<RenderSettings>().dither = true;
    registry.ctx().get<RenderSettings>().fxaa = true;
    registry.ctx().get<RenderSettings>().grade.gain = {2.0f, 2.0f, 2.0f};
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(now().grain == 0.0f && !now().dither && !now().fxaa && now().vignette == 0.5f, "Stop restores the finishing the scene had at Play");
    CHECK_MSG(now().grade.gain[0] == 1.0f && now().grade.saturation == 0.25f, "and the grade it had");
}

// S2: the RigidBody's three opt-in fields and the character controller's authored fields survive an undo, a redo and a Play/Stop (which all work by serialising the registry), and the
// controller's runtime State does not: it is reset by each, like a sleeping flag, because a scene saved with a character "grounded on" an entity that no longer exists would be wrong.
static void testTheBodyFieldsAndTheControllerSurviveAnUndoAndPlayStop() {
    entt::registry registry;
    const auto hero = addEntity(registry, "Hero", glm::vec3(1.0f, 2.0f, 3.0f));
    {
        auto& body = registry.emplace<RigidBodyComponent>(hero);
        body.isKinematic = true;
        body.gravityScale = 2.5f;
        body.maxLinearSpeed = 33.0f;
        body.maxFallSpeed = 17.5f;
        auto& controller = registry.emplace<CharacterControllerComponent>(hero);
        controller.up = glm::vec3(0.0f, 0.0f, 1.0f);
        controller.maxSlopeDegrees = 52.5f;
        controller.stepHeight = 0.3f;
        controller.skinWidth = 0.031f;
        controller.snapDistance = 0.25f;
        controller.maxSlides = 6;
        controller.stopOnSlope = false;
        controller.constantSpeedOnSlope = false;
        controller.inheritPlatformVelocity = false;
        controller.pushImpulse = 40.0f;
        controller.state.grounded = true;
        controller.state.onWall = true;
        controller.state.floorNormal = glm::vec3(0.0f, 1.0f, 0.0f);
        controller.state.floorVelocity = glm::vec3(2.0f, 0.0f, 0.0f);
        controller.state.ticksSinceGrounded = 9;
    }
    const auto plain = addEntity(registry, "Plain");
    registry.emplace<RigidBodyComponent>(plain);

    EditHistory history;
    history.Reset(registry);
    addEntity(registry, "Something Else");
    CHECK(history.CommitIfChanged(registry));

    const auto find = [&](const char* name) {
        for (auto e : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(e).tag == name) return e;
        }
        return entt::entity{entt::null};
    };
    const auto checkHero = [&](const std::string& when, bool stateKept) {
        const auto e = find("Hero");
        CHECK_MSG(e != entt::null, when + ": the hero is there");
        if (e == entt::null) return;
        const auto* body = registry.try_get<RigidBodyComponent>(e);
        CHECK_MSG(body != nullptr && body->gravityScale == 2.5f && body->maxLinearSpeed == 33.0f && body->maxFallSpeed == 17.5f, when + ": the three opt-in body fields survive, to the bit");
        const auto* controller = registry.try_get<CharacterControllerComponent>(e);
        CHECK_MSG(controller != nullptr, when + ": the controller survives");
        if (controller == nullptr) return;
        CHECK_MSG(controller->up == glm::vec3(0.0f, 0.0f, 1.0f) && controller->maxSlopeDegrees == 52.5f && controller->stepHeight == 0.3f && controller->skinWidth == 0.031f &&
                      controller->snapDistance == 0.25f && controller->maxSlides == 6 && !controller->stopOnSlope && !controller->constantSpeedOnSlope &&
                      !controller->inheritPlatformVelocity && controller->pushImpulse == 40.0f,
                  when + ": every authored field survives, to the bit");
        CHECK_MSG(stateKept == controller->state.grounded, when + ": the runtime state is " + (stateKept ? "kept" : "reset"));
        if (!stateKept) {
            CHECK_MSG(!controller->state.onWall && controller->state.floorNormal == glm::vec3(0.0f) && controller->state.floorVelocity == glm::vec3(0.0f) &&
                          controller->state.floorEntity == entt::null && controller->state.ticksSinceGrounded == 0u,
                      when + ": all of it");
        }
    };
    checkHero("before the undo", true);
    CHECK(history.Undo(registry));
    checkHero("after undo", false);
    CHECK(history.Redo(registry));
    checkHero("after redo", false);
    const auto plainBody = registry.try_get<RigidBodyComponent>(find("Plain"));
    CHECK_MSG(plainBody != nullptr && plainBody->gravityScale == 1.0f && plainBody->maxLinearSpeed == 0.0f && plainBody->maxFallSpeed == 0.0f, "a body that set none of them reads the defaults back");
    CHECK_MSG(registry.try_get<CharacterControllerComponent>(find("Plain")) == nullptr, "and has no controller");

    // An edit of one of the new fields is a step of its own.
    auto* plainBodyAgain = registry.try_get<RigidBodyComponent>(find("Plain"));
    auto* heroController = registry.try_get<CharacterControllerComponent>(find("Hero"));
    CHECK_MSG(plainBodyAgain != nullptr && heroController != nullptr, "the entities the edits are made on are there");
    if (plainBodyAgain == nullptr || heroController == nullptr) return;
    plainBodyAgain->gravityScale = 0.5f;
    CHECK_MSG(history.CommitIfChanged(registry), "an edit of gravityScale is a step");
    plainBodyAgain->gravityScale = 1.0f;
    heroController->stepHeight = 0.4f;
    CHECK_MSG(history.CommitIfChanged(registry), "so is an edit of the controller's step height");

    // Play snapshots the scene and Stop restores it: the controller comes back as authored, the state of the run is gone.
    heroController->stepHeight = 0.3f;
    heroController->state.grounded = true;
    PlayMode play;
    CHECK(play.Play(registry).ok);
    if (auto* playing = registry.try_get<CharacterControllerComponent>(find("Hero"))) {
        playing->state.grounded = true;
        playing->skinWidth = 0.5f;   // live tuning, discarded at Stop
    }
    CHECK(play.Stop(registry).ok);
    checkHero("after Play and Stop", false);
}

// S35: the tile collider, the one-way platform and the moving platform survive an undo, a redo and a Play/Stop (which all work by serialising the registry), and the
// platform's runtime state does not: it is reset by each, like a sleeping flag. An edit of each is a step of its own.
static void testTheTileColliderAndThePlatformsSurviveAnUndoAndPlayStop() {
    entt::registry registry;
    const auto map = addEntity(registry, "Map", glm::vec3(1.0f, 2.0f, 3.0f));
    registry.emplace<TilemapComponent>(map).Resize(4, 3);
    {
        auto& collider = registry.emplace<TilemapColliderComponent>(map);
        collider.isTrigger = true;
        collider.layer = 8u;
        collider.collidesWith = 0x3u;
        collider.thickness = 1.75f;
        collider.shapes = {1, 2, 3, 0};
    }
    const auto ledge = addEntity(registry, "Ledge");
    registry.emplace<OneWayPlatformComponent>(ledge).normal = glm::vec3(0.0f, 0.0f, 1.0f);
    const auto lift = addEntity(registry, "Lift");
    registry.emplace<RigidBodyComponent>(lift).isKinematic = true;
    {
        auto& platform = registry.emplace<MovingPlatformComponent>(lift);
        platform.waypoints = {glm::vec3(0.0f), glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(2.0f, 5.0f, 1.0f)};
        platform.speed = 1.5f;
        platform.pingPong = false;
        platform.pauseTicks = 30;
        platform.segment = 1;
        platform.along = 2.5f;
        platform.pauseLeft = 4;
    }

    EditHistory history;
    history.Reset(registry);
    addEntity(registry, "Something Else");
    CHECK(history.CommitIfChanged(registry));

    const auto find = [&](const char* name) {
        for (auto e : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(e).tag == name) return e;
        }
        return entt::entity{entt::null};
    };
    const auto check = [&](const std::string& when, bool stateKept) {
        const auto* collider = registry.try_get<TilemapColliderComponent>(find("Map"));
        CHECK_MSG(collider != nullptr && collider->isTrigger && collider->layer == 8u && collider->collidesWith == 0x3u && collider->thickness == 1.75f &&
                      collider->shapes == std::vector<uint8_t>({1, 2, 3, 0}),
                  when + ": the tile collider survives, to the bit");
        const auto* oneWay = registry.try_get<OneWayPlatformComponent>(find("Ledge"));
        CHECK_MSG(oneWay != nullptr && oneWay->normal == glm::vec3(0.0f, 0.0f, 1.0f), when + ": the one-way normal survives");
        const auto* platform = registry.try_get<MovingPlatformComponent>(find("Lift"));
        CHECK_MSG(platform != nullptr && platform->waypoints.size() == 3 && platform->waypoints[2] == glm::vec3(2.0f, 5.0f, 1.0f) && platform->speed == 1.5f && !platform->pingPong &&
                      platform->pauseTicks == 30,
                  when + ": the platform's path and authored fields survive");
        if (platform == nullptr) return;
        if (stateKept) CHECK_MSG(platform->segment == 1u && platform->along == 2.5f && platform->pauseLeft == 4, when + ": the runtime state is kept");
        else CHECK_MSG(platform->segment == 0u && platform->along == 0.0f && platform->pauseLeft == 0, when + ": the runtime state is reset");
    };
    check("before the undo", true);
    CHECK(history.Undo(registry));
    check("after undo", false);
    CHECK(history.Redo(registry));
    check("after redo", false);

    // Each edit is a step of its own. (try_get and not get: a component the codec had not read is a failed assertion here and not a crash.)
    auto* editedCollider = registry.try_get<TilemapColliderComponent>(find("Map"));
    auto* editedOneWay = registry.try_get<OneWayPlatformComponent>(find("Ledge"));
    auto* editedPlatform = registry.try_get<MovingPlatformComponent>(find("Lift"));
    CHECK_MSG(editedCollider != nullptr && editedCollider->shapes.size() == 4 && editedOneWay != nullptr && editedPlatform != nullptr, "the three components are there to be edited");
    if (editedCollider == nullptr || editedCollider->shapes.size() != 4 || editedOneWay == nullptr || editedPlatform == nullptr) return;
    editedCollider->shapes[2] = 1;
    CHECK_MSG(history.CommitIfChanged(registry), "an edit of the shape table is a step");
    editedOneWay->normal = glm::vec3(1.0f, 0.0f, 0.0f);
    CHECK_MSG(history.CommitIfChanged(registry), "so is an edit of a one-way normal");
    editedPlatform->waypoints.push_back(glm::vec3(9.0f));
    CHECK_MSG(history.CommitIfChanged(registry), "so is a new waypoint");
    editedPlatform->waypoints.pop_back();
    editedCollider->shapes[2] = 3;
    editedOneWay->normal = glm::vec3(0.0f, 0.0f, 1.0f);

    // Play snapshots the scene and Stop restores it: the platform comes back as authored at the start of its path, whatever the run did.
    PlayMode play;
    CHECK(play.Play(registry).ok);
    if (auto* playing = registry.try_get<MovingPlatformComponent>(find("Lift"))) {
        playing->segment = 2;
        playing->along = 0.75f;
        playing->speed = 99.0f;   // live tuning, discarded at Stop
    }
    CHECK(play.Stop(registry).ok);
    check("after Play and Stop", false);
}

// S18: a flipbook's event keys and a socket (BoneAttach) survive an undo, a redo and a Play/Stop (all of which work by serialising the registry, the failure CONTRIBUTING.md names),
// an edit of either is a step of its own, and a tween, which is something a script started and is in no scene, is gone after each. The codecs' own round trips are in test_sprite
// and test_skeletal; this is the half they cannot say: that the editor's history and the Play snapshot carry them.
static void testSpriteEventsAndASocketSurviveAnUndoAndPlayStopAndATweenDoesNot() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const auto rig = addEntity(registry, "Rig");
    const EntityIds::Id rigId = EntityIds::Assign(registry, rig);
    const auto flip = addEntity(registry, "Flip");
    registry.emplace<SpriteAnimationComponent>(flip);
    {
        auto& keys = registry.emplace<SpriteEventsComponent>(flip);
        keys.events.push_back({3u, "step"});
        keys.events.push_back({7u, "land \"hard\""});
    }
    const auto prop = addEntity(registry, "Sword");
    {
        auto& attach = registry.emplace<BoneAttachComponent>(prop);
        attach.skinned.id = rigId;
        attach.joint = "Hand";
        attach.offsetPosition = glm::vec3(0.5f, -1.0f, 2.0f);
        attach.offsetRotation = glm::vec3(0.25f, 0.5f, 0.75f);
        attach.offsetScale = glm::vec3(2.0f, 1.0f, 0.5f);
    }

    EditHistory history;
    history.Reset(registry);
    addEntity(registry, "Something Else");
    CHECK(history.CommitIfChanged(registry));

    const auto find = [&](const char* name) {
        for (auto e : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(e).tag == name) return e;
        }
        return entt::entity{entt::null};
    };
    const auto check = [&](const std::string& when) {
        const auto* keys = registry.try_get<SpriteEventsComponent>(find("Flip"));
        CHECK_MSG(keys != nullptr && keys->events.size() == 2 && keys->events[0].frame == 3u && keys->events[0].name == "step" && keys->events[1].frame == 7u &&
                      keys->events[1].name == "land \"hard\"",
                  when + ": the flipbook's event keys survive, in order, escapes included");
        const auto* attach = registry.try_get<BoneAttachComponent>(find("Sword"));
        CHECK_MSG(attach != nullptr && attach->joint == "Hand" && attach->skinned.id == rigId && attach->offsetPosition == glm::vec3(0.5f, -1.0f, 2.0f) &&
                      attach->offsetRotation == glm::vec3(0.25f, 0.5f, 0.75f) && attach->offsetScale == glm::vec3(2.0f, 1.0f, 0.5f),
                  when + ": the socket's target, joint and offset survive, to the bit");
        CHECK_MSG(attach != nullptr && attach->skinned.Resolve(registry) == find("Rig"), when + ": and the target still resolves to the rig by its stable id");
        CHECK_MSG(registry.try_get<TweenComponent>(find("Flip")) == nullptr && registry.try_get<TweenComponent>(find("Sword")) == nullptr, when + ": no tween (a tween is runtime only)");
    };
    check("before the undo");
    // A tween started before the undo is in no snapshot, so the undo does not bring it back.
    const float from[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float to[4] = {4.0f, 0.0f, 0.0f, 0.0f};
    CHECK(TweenSystem::Start(registry, find("Sword"), TweenTarget::Position, Easing::kLinear, from, to, 1.0f, TweenLoop::Once) != 0u);
    CHECK_MSG(!history.CommitIfChanged(registry), "starting a tween is not an edit (the history reads the scene text)");
    CHECK(history.Undo(registry));
    check("after undo");
    CHECK(history.Redo(registry));
    check("after redo");

    // Each edit is a step of its own.
    auto* editedKeys = registry.try_get<SpriteEventsComponent>(find("Flip"));
    auto* editedAttach = registry.try_get<BoneAttachComponent>(find("Sword"));
    CHECK_MSG(editedKeys != nullptr && editedAttach != nullptr, "both are there to be edited");
    if (editedKeys == nullptr || editedAttach == nullptr) return;
    editedKeys->events[1].frame = 9u;
    CHECK_MSG(history.CommitIfChanged(registry), "moving a key is a step");
    editedKeys->events.push_back({11u, "extra"});
    CHECK_MSG(history.CommitIfChanged(registry), "so is a new key");
    editedAttach->joint = "Head";
    CHECK_MSG(history.CommitIfChanged(registry), "so is naming another joint");
    editedAttach->offsetScale = glm::vec3(1.0f);
    CHECK_MSG(history.CommitIfChanged(registry), "so is the offset");
    CHECK(history.Undo(registry));
    CHECK(history.Undo(registry));
    CHECK(history.Undo(registry));
    CHECK(history.Undo(registry));
    check("after undoing all four edits");

    // Play snapshots the scene and Stop restores it: both come back as authored whatever the run did, and a tween the run started is discarded.
    PlayMode play;
    CHECK(play.Play(registry).ok);
    if (auto* playing = registry.try_get<SpriteEventsComponent>(find("Flip"))) playing->events.clear();
    if (auto* playing = registry.try_get<BoneAttachComponent>(find("Sword"))) playing->joint = "Elsewhere";
    CHECK(TweenSystem::Start(registry, find("Sword"), TweenTarget::Position, Easing::kLinear, from, to, 1.0f, TweenLoop::Once) != 0u);
    CHECK(play.Stop(registry).ok);
    check("after Play and Stop");
}

// HK3: a level of detail survives an undo, a redo and a Play/Stop (all of which serialise the registry), an edit of any of its fields is a step of its own, and the
// state it resolves to is not one: it is never serialised, so changing it commits nothing.
static void testALevelOfDetailSurvivesAnUndoAndPlayStopAndItsRuntimeStateIsNotAStep() {
    entt::registry registry;
    const auto unit = addEntity(registry, "Unit");
    {
        auto& lod = registry.emplace<LodComponent>(unit);
        lod.hysteresis = 0.2f;
        lod.levels = {{"mid.gltf", 30.0f, false}, {"far.gltf", 80.0f, true}};
    }

    EditHistory history;
    history.Reset(registry);
    addEntity(registry, "Something Else");
    CHECK(history.CommitIfChanged(registry));

    const auto find = [&](const char* name) {
        for (auto e : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(e).tag == name) return e;
        }
        return entt::entity{entt::null};
    };
    const auto check = [&](const std::string& when) {
        const auto* lod = registry.try_get<LodComponent>(find("Unit"));
        CHECK_MSG(lod != nullptr && lod->hysteresis == 0.2f && lod->levels.size() == 2 && lod->levels[0].filePath == "mid.gltf" && lod->levels[0].distance == 30.0f &&
                      !lod->levels[0].unskinned && lod->levels[1].filePath == "far.gltf" && lod->levels[1].distance == 80.0f && lod->levels[1].unskinned,
                  when + ": the levels and the hysteresis survive, in order");
    };
    check("before the undo");
    registry.emplace<LodStateComponent>(find("Unit")).level = 1;
    CHECK_MSG(!history.CommitIfChanged(registry), "the runtime state is not an edit");
    CHECK(history.Undo(registry));
    check("after undo");
    CHECK(history.Redo(registry));
    check("after redo");

    const auto edit = [&](const std::function<void(LodComponent&)>& change, const char* what) {
        auto* lod = registry.try_get<LodComponent>(find("Unit"));
        CHECK_MSG(lod != nullptr, "there to be edited");
        if (lod == nullptr) return;
        change(*lod);
        CHECK_MSG(history.CommitIfChanged(registry), std::string(what) + " is a step");
    };
    edit([](LodComponent& l) { l.levels[0].distance = 40.0f; }, "moving a distance");
    edit([](LodComponent& l) { l.levels[1].unskinned = false; }, "turning unskinned off");
    edit([](LodComponent& l) { l.hysteresis = 0.3f; }, "the hysteresis");
    edit([](LodComponent& l) { l.levels.pop_back(); }, "removing a level");
    for (int i = 0; i < 4; ++i) CHECK(history.Undo(registry));
    check("after undoing all four edits");

    PlayMode play;
    CHECK(play.Play(registry).ok);
    if (auto* playing = registry.try_get<LodComponent>(find("Unit"))) playing->levels.clear();
    CHECK(play.Stop(registry).ok);
    check("after Play and Stop");
}

// S13: a world-space label and a HUD image with a path are unchanged by an undo, a redo and a Play/Stop (all of which work by serialising the registry; CONTRIBUTING.md names this
// failure).
static void testUiComponentsSurviveUndoAndPlayStop() {
    entt::registry registry;
    {
        const auto plate = addEntity(registry, "Plate", glm::vec3(1.0f, 2.0f, 3.0f));
        auto& label = registry.emplace<UITextComponent>(plate);
        label.text = "Town Hall";
        label.worldSpace = true;
        label.align = UITextComponent::Align::Left;
        label.fontSize = 41.0f;
        label.font = "body";   // S13: a named face (core/UIFonts.hpp) is part of what an undo and a Play/Stop must keep
        label.textKey = "town.name";   // HU4: the key and its arguments are authored state too
        label.args = {{"level", "3"}};
        registry.emplace<UIButtonComponent>(plate).font = "title";
        registry.emplace<UITextFieldComponent>(plate).font = "mono";
        registry.get<UIButtonComponent>(plate).textKey = "menu.play";
        registry.get<UITextFieldComponent>(plate).textKey = "name.prompt";
        registry.get<UITextFieldComponent>(plate).args = {{"a", "1"}, {"b", "2"}};
        // S14: whether a tap on each is the game's too is authored state, and an undo and a Play/Stop must keep it.
        registry.get<UIButtonComponent>(plate).blocksGame = false;
        registry.get<UITextFieldComponent>(plate).blocksGame = false;
        registry.emplace<UIPanelComponent>(plate).blocksGame = true;
        // S14: a button's skin, a toggle and a slider are authored state too.
        registry.get<UIButtonComponent>(plate).skin.hover = "assets/ui/btn_hover.png";
        registry.get<UIButtonComponent>(plate).skin.border = UIImageComponent::Border{3.0f, 3.0f, 3.0f, 3.0f};
        auto& agree = registry.emplace<UIToggleComponent>(plate);
        agree.label = "Agree";
        agree.checked = true;
        agree.group = 2;
        agree.onImage = "assets/ui/on.png";
        agree.blocksGame = false;
        auto& level = registry.emplace<UISliderComponent>(plate);
        level.value = 0.8f;
        level.minValue = -2.0f;
        level.maxValue = 4.0f;
        level.step = 0.5f;
        level.horizontal = false;
        level.handleImage = "assets/ui/knob.png";
        // And a HUD image by path (the second half of the case: an image used to be written by no codec at all).
        auto& crest = registry.emplace<UIImageComponent>(plate);
        crest.path = "assets/ui/crest.png";
        crest.size = glm::vec2(96.0f, 48.0f);
        crest.border = UIImageComponent::Border{4.0f, 4.0f, 4.0f, 4.0f};
        crest.textureSize = glm::vec2(32.0f, 32.0f);
        crest.fillWidth = true;   // HK15
        crest.tint = glm::vec4(1.0f, 0.5f, 0.25f, 1.0f);
        crest.texture = 99;   // a runtime handle: not part of the entity's saved state
    }

    EditHistory history;
    history.Reset(registry);
    addEntity(registry, "Something Else");
    CHECK(history.CommitIfChanged(registry));

    const auto find = [&](const char* name) {
        for (auto e : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(e).tag == name) return e;
        }
        return entt::entity{entt::null};
    };
    const auto check = [&](const std::string& when) {
        const auto* label = registry.try_get<UITextComponent>(find("Plate"));
        CHECK_MSG(label != nullptr, when + ": the label is there");
        if (label == nullptr) return;
        CHECK_MSG(label->worldSpace, when + ": the label is still world-space");
        CHECK_MSG(label->text == "Town Hall" && label->align == UITextComponent::Align::Left && label->fontSize == 41.0f, when + ": and the rest of it is as authored");
        CHECK_MSG(label->font == "body" && registry.get<UIButtonComponent>(find("Plate")).font == "title" && registry.get<UITextFieldComponent>(find("Plate")).font == "mono",
                  when + ": and every face it names");
        CHECK_MSG(!registry.get<UIButtonComponent>(find("Plate")).blocksGame && !registry.get<UITextFieldComponent>(find("Plate")).blocksGame && registry.get<UIPanelComponent>(find("Plate")).blocksGame,
                  when + ": and whether a tap on each is the game's too (S14)");
        const auto& fielded = registry.get<UITextFieldComponent>(find("Plate"));
        const std::vector<TextArg> labelArgs{{"level", "3"}};
        const std::vector<TextArg> fieldArgs{{"a", "1"}, {"b", "2"}};
        const bool keyed = label->textKey == "town.name" && label->args == labelArgs && registry.get<UIButtonComponent>(find("Plate")).textKey == "menu.play" &&
                           fielded.textKey == "name.prompt" && fielded.args == fieldArgs;
        CHECK_MSG(keyed, when + ": the text keys and their arguments (HU4)");
        const auto& skinned = registry.get<UIButtonComponent>(find("Plate")).skin;
        CHECK_MSG(skinned.hover == "assets/ui/btn_hover.png" && skinned.border.left == 3.0f && skinned.normal.empty(), when + ": the button's skin (S14)");
        const auto* agreed = registry.try_get<UIToggleComponent>(find("Plate"));
        CHECK_MSG(agreed != nullptr, when + ": the toggle is there (S14)");
        if (agreed != nullptr) {
            CHECK_MSG(agreed->label == "Agree" && agreed->checked && agreed->group == 2 && agreed->onImage == "assets/ui/on.png" && !agreed->blocksGame,
                      when + ": and its label, value, group, picture and blocksGame");
        }
        const auto* leveled = registry.try_get<UISliderComponent>(find("Plate"));
        CHECK_MSG(leveled != nullptr, when + ": the slider is there (S14)");
        if (leveled != nullptr) {
            CHECK_MSG(leveled->value == 0.8f && leveled->minValue == -2.0f && leveled->maxValue == 4.0f && leveled->step == 0.5f && !leveled->horizontal &&
                          leveled->handleImage == "assets/ui/knob.png",
                      when + ": and its value, range, step, direction and picture");
        }
        const auto* crest = registry.try_get<UIImageComponent>(find("Plate"));
        CHECK_MSG(crest != nullptr, when + ": the image is there");
        if (crest == nullptr) return;
        CHECK_MSG(crest->path == "assets/ui/crest.png" && crest->size == glm::vec2(96.0f, 48.0f) && crest->border.left == 4.0f && crest->textureSize == glm::vec2(32.0f, 32.0f) &&
                      crest->tint == glm::vec4(1.0f, 0.5f, 0.25f, 1.0f) && crest->fillWidth && !crest->fillHeight,
                  when + ": the image keeps its path, size, border, texture size, tint and fill");
    };
    check("before the undo");
    CHECK(history.Undo(registry));
    check("after undo");
    CHECK(history.Redo(registry));
    check("after redo");

    // Flipping the flag is an edit, so a step of its own.
    registry.get<UITextComponent>(find("Plate")).worldSpace = false;
    CHECK_MSG(history.CommitIfChanged(registry), "switching a label to screen space is a step");
    CHECK(history.Undo(registry));
    check("after undoing the flip");

    PlayMode play;
    CHECK(play.Play(registry).ok);
    registry.get<UITextComponent>(find("Plate")).worldSpace = false;   // live tuning, discarded at Stop
    CHECK(play.Stop(registry).ok);
    check("after Play and Stop");
}

static void testALayerNameEditIsOneUndoStepAndSurvivesPlayAndStop() {
    // S1: the Inspector edits the layers' names in the scene's own PhysicsSettings, in place. They are a step of undo only if the scene text carries them (the Physics block
    // does), and Play and Stop restore them the same way.
    entt::registry registry;
    addEntity(registry, "Cube");
    registry.ctx().insert_or_assign<PhysicsSettings>(PhysicsSettings{});
    const auto namesNow = [&registry]() {
        const auto* settings = registry.ctx().find<PhysicsSettings>();
        CHECK_MSG(settings != nullptr, "the registry holds PhysicsSettings");
        return settings != nullptr ? settings->layerNames : std::vector<std::string>();
    };

    EditHistory history;
    history.Reset(registry);
    CHECK_MSG(!history.CommitIfChanged(registry), "no names is no change");

    registry.ctx().get<PhysicsSettings>().layerNames = {"Default", "Player"};
    CHECK_MSG(history.CommitIfChanged(registry), "naming layers is a step");
    CHECK_MSG(!history.CommitIfChanged(registry), "and one step, however often it is asked");
    registry.ctx().get<PhysicsSettings>().layerNames[1] = "Hero";
    CHECK_MSG(history.CommitIfChanged(registry), "renaming one is another");
    // The editor leaves the vector longer than the last name while a field is being edited: the empty tail is no change.
    registry.ctx().get<PhysicsSettings>().layerNames.resize(9);
    CHECK_MSG(!history.CommitIfChanged(registry), "empty names after the last one are not state");

    CHECK(history.Undo(registry));
    CHECK_MSG(namesNow() == std::vector<std::string>({"Default", "Player"}), "undo gives the old name back");
    CHECK(history.Undo(registry));
    CHECK_MSG(namesNow().empty(), "a second undo is back to no names");
    CHECK(history.Redo(registry));
    CHECK(history.Redo(registry));
    CHECK_MSG(namesNow() == std::vector<std::string>({"Default", "Hero"}), "and redo walks forward again");

    PlayMode play;
    CHECK(play.Play(registry).ok);
    registry.ctx().get<PhysicsSettings>().layerNames = {"Tuned while playing"};
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(namesNow() == std::vector<std::string>({"Default", "Hero"}), "Stop restores the names the scene had at Play");
}


static void testListenerSpaceSurvivesUndo() {
    // S10: the listener's space and the audio source's new fields are authored data, so an undo that restores a scene from
    // text must bring them back (CONTRIBUTING's rule: a component with authored data goes in the codec, or Play/Stop and undo
    // destroy it).
    entt::registry registry;

    const auto ears = addEntity(registry, "Listener");
    auto& listener = registry.emplace<AudioListenerComponent>(ears);
    listener.space = ListenerSpace::PlaneXY;
    listener.isPrimary = false;

    const auto speaker = addEntity(registry, "Speaker");
    auto& audio = registry.emplace<AudioSourceComponent>(speaker);
    audio.spatialBlend = 0.25f;
    audio.rolloff = AudioRolloff::Linear;
    audio.rolloffFactor = 1.5f;
    audio.group = "Music";
    audio.priority = 220;
    audio.cue = "assets/audio/step.cue";   // S27
    audio.lowPassAtMaxHz = 800.0f;         // HK18

    EditHistory history;
    history.Reset(registry);
    addEntity(registry, "Something Else");
    CHECK(history.CommitIfChanged(registry));
    CHECK(history.Undo(registry));

    bool sawListener = false, sawSpeaker = false;
    for (auto e : registry.view<TagComponent>()) {
        const std::string& tag = registry.get<TagComponent>(e).tag;
        if (tag == "Listener") {
            const auto* restored = registry.try_get<AudioListenerComponent>(e);
            CHECK_MSG(restored != nullptr, "the listener survives an undo");
            if (restored) {
                sawListener = true;
                CHECK_MSG(restored->space == ListenerSpace::PlaneXY && !restored->isPrimary, "with its space and its primary flag");
            }
        }
        if (tag == "Speaker") {
            const auto* restored = registry.try_get<AudioSourceComponent>(e);
            CHECK_MSG(restored != nullptr, "the source survives an undo");
            if (restored) {
                sawSpeaker = true;
                CHECK_MSG(restored->spatialBlend == 0.25f && restored->rolloff == AudioRolloff::Linear && restored->rolloffFactor == 1.5f &&
                              restored->group == "Music" && restored->priority == 220,
                          "with its blend, rolloff, factor, group and priority");
                CHECK_MSG(restored->cue == "assets/audio/step.cue", "and its cue (S27)");
                CHECK_MSG(restored->lowPassAtMaxHz == 800.0f, "and its muffling (HK18)");
            }
        }
    }
    CHECK_MSG(sawListener && sawSpeaker, "both entities are found after the undo");
}

// S15: the sorting layer, the y-sort flag and offset, and a world nine-slice survive an undo, a redo and a Play/Stop (all of which serialise the registry), and an edit of
// each is a step of its own. The nine-slice's renderer scratch is not state: a restored one has never been baked.
static void testTheSortingLayerYSortAndANineSliceSurviveAnUndoAndPlayStop() {
    entt::registry registry;
    const auto actor = addEntity(registry, "Actor");
    {
        auto& renderable = registry.emplace<RenderableComponent>(actor);
        renderable.sortLayer = 3;
        renderable.ySort = true;
        renderable.ySortOffset = -0.75f;
        renderable.sortKey = 2;
    }
    const auto panel = addEntity(registry, "Panel");
    registry.emplace<RenderableComponent>(panel);
    {
        auto& slice = registry.emplace<NineSliceComponent>(panel);
        slice.size = glm::vec2(4.5f, 2.25f);
        slice.border = NineSliceComponent::Border{3.0f, 4.0f, 5.0f, 6.0f};
        slice.pixelsPerUnit = 8.0f;
        slice.pivot = glm::vec2(0.25f, 0.75f);
        slice.bakedHash = 77;
        slice.meshID = 5;
    }

    EditHistory history;
    history.Reset(registry);
    addEntity(registry, "Something Else");
    CHECK(history.CommitIfChanged(registry));

    const auto find = [&](const char* name) {
        for (auto e : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(e).tag == name) return e;
        }
        return entt::entity{entt::null};
    };
    const auto check = [&](const std::string& when) {
        const auto* renderable = registry.try_get<RenderableComponent>(find("Actor"));
        CHECK_MSG(renderable != nullptr && renderable->sortLayer == 3 && renderable->ySort && renderable->ySortOffset == -0.75f && renderable->sortKey == 2,
                  when + ": the layer, the y-sort flag and offset and the key survive, to the bit");
        const auto* slice = registry.try_get<NineSliceComponent>(find("Panel"));
        CHECK_MSG(slice != nullptr && slice->size == glm::vec2(4.5f, 2.25f) && (slice->border == NineSliceComponent::Border{3.0f, 4.0f, 5.0f, 6.0f}) &&
                      slice->pixelsPerUnit == 8.0f && slice->pivot == glm::vec2(0.25f, 0.75f),
                  when + ": the nine-slice's authored fields survive, to the bit");
        if (slice != nullptr && when != "before the undo") {
            CHECK_MSG(slice->bakedHash == 0 && slice->meshID == NineSliceComponent::kNoMesh, when + ": a restored nine-slice has never been baked");
        }
    };
    check("before the undo");
    CHECK(history.Undo(registry));
    check("after undo");
    CHECK(history.Redo(registry));
    check("after redo");

    auto* renderable = registry.try_get<RenderableComponent>(find("Actor"));
    auto* slice = registry.try_get<NineSliceComponent>(find("Panel"));
    CHECK_MSG(renderable != nullptr && slice != nullptr, "both are there to be edited");
    if (renderable == nullptr || slice == nullptr) return;
    renderable->sortLayer = 4;
    CHECK_MSG(history.CommitIfChanged(registry), "an edit of the sorting layer is a step");
    renderable->ySort = false;
    CHECK_MSG(history.CommitIfChanged(registry), "so is the y-sort flag");
    renderable->ySortOffset = 1.5f;
    CHECK_MSG(history.CommitIfChanged(registry), "so is the offset");
    slice->size.x = 9.0f;
    CHECK_MSG(history.CommitIfChanged(registry), "so is the nine-slice's size");
    slice->border.bottom = 1.0f;
    CHECK_MSG(history.CommitIfChanged(registry), "so is a border");
    CHECK(history.Undo(registry));
    CHECK(history.Undo(registry));
    CHECK(history.Undo(registry));
    CHECK(history.Undo(registry));
    CHECK(history.Undo(registry));
    check("after five undos");

    PlayMode play;
    CHECK(play.Play(registry).ok);
    if (auto* playing = registry.try_get<RenderableComponent>(find("Actor"))) playing->sortLayer = 99;
    CHECK(play.Stop(registry).ok);
    check("after Play and Stop");
}

// S16: the 2D camera rig's authored fields survive an undo, a redo and a Play/Stop and an edit of one is a step of its own; what a tick leaves in it is
// not part of the scene, so it is never a step and a restored rig starts from nothing.
static void testTheCameraRigSurvivesAnUndoAndPlayStopAndItsRuntimeIsNotAStep() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const auto hero = addEntity(registry, "Hero", glm::vec3(5.0f, 3.0f, 0.0f));
    EntityIds::Assign(registry, hero);
    const auto camera = addEntity(registry, "Camera");
    EntityIds::Assign(registry, camera);
    registry.emplace<CameraComponent>(camera);
    {
        auto& rig = registry.emplace<CameraFollowComponent>(camera);
        rig.target.id = EntityIds::Of(registry, hero);
        rig.model = CameraFollowComponent::Model::Lag;
        rig.smoothTime = 0.7f;
        rig.deadZone = glm::vec2(1.1f, 0.3f);
        rig.useBounds = true;
        rig.boundsMax = glm::vec2(60.7f, 22.2f);
        rig.shakeSeed = 4000000007u;
        rig.pixelSnap = true;
    }
    const auto layer = addEntity(registry, "Hills");
    EntityIds::Assign(registry, layer);
    registry.emplace<ParallaxComponent>(layer).factor = glm::vec2(0.1f, 0.6f);

    EditHistory history;
    history.Reset(registry);
    addEntity(registry, "Something Else");
    CHECK(history.CommitIfChanged(registry));

    const auto find = [&](const char* name) {
        for (auto e : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(e).tag == name) return e;
        }
        return entt::entity{entt::null};
    };
    const auto check = [&](const std::string& when) {
        const auto* rig = registry.try_get<CameraFollowComponent>(find("Camera"));
        CHECK_MSG(rig != nullptr, when + ": the rig is there");
        if (rig == nullptr) return;
        CHECK_MSG(rig->target.id == EntityIds::Of(registry, find("Hero")), when + ": the target is the same entity");
        CHECK_MSG(rig->model == CameraFollowComponent::Model::Lag && rig->smoothTime == 0.7f && rig->deadZone == glm::vec2(1.1f, 0.3f) && rig->useBounds &&
                      rig->boundsMax == glm::vec2(60.7f, 22.2f) && rig->shakeSeed == 4000000007u && rig->pixelSnap,
                  when + ": the authored fields survive, to the bit");
        CHECK_MSG(!rig->initialised && rig->trauma == 0.0f && rig->position == glm::vec2(0.0f), when + ": a restored rig starts from nothing");
        const auto* parallax = registry.try_get<ParallaxComponent>(find("Hills"));
        CHECK_MSG(parallax != nullptr && parallax->factor == glm::vec2(0.1f, 0.6f), when + ": the layer's factor survives, to the bit");
    };

    // What a tick leaves in the rig is not an edit of the scene.
    {
        auto& rig = registry.get<CameraFollowComponent>(find("Camera"));
        rig.initialised = true;
        rig.position = glm::vec2(9.0f, 9.0f);
        rig.velocity = glm::vec2(1.0f, 1.0f);
        rig.trauma = 1.0f;
    }
    CHECK_MSG(!history.CommitIfChanged(registry), "the rig's runtime state is never a step");
    CHECK(history.Undo(registry));
    check("after undo");
    CHECK(history.Redo(registry));
    check("after redo");

    auto* rig = registry.try_get<CameraFollowComponent>(find("Camera"));
    auto* parallax = registry.try_get<ParallaxComponent>(find("Hills"));
    CHECK_MSG(rig != nullptr && parallax != nullptr, "both are there to be edited");
    if (rig == nullptr || parallax == nullptr) return;
    rig->smoothTime = 0.9f;
    CHECK_MSG(history.CommitIfChanged(registry), "an edit of the smooth time is a step");
    parallax->factor.x = 0.3f;
    CHECK_MSG(history.CommitIfChanged(registry), "so is a parallax factor");
    CHECK(history.Undo(registry));
    CHECK(history.Undo(registry));
    check("after two undos");

    PlayMode play;
    CHECK(play.Play(registry).ok);
    if (auto* playing = registry.try_get<CameraFollowComponent>(find("Camera"))) {
        playing->smoothTime = 5.0f;
        playing->initialised = true;
    }
    CHECK(play.Stop(registry).ok);
    check("after Play and Stop");
}

// S25: a heightfield collider's Source (the picture or the raw file that is the terrain) survives an undo, a redo and a Play/Stop, all of which work by serialising the registry, and an edit
// of it is a step of its own. A collider with no source is the old object: the case holds both on one entity's edit, so a path that fell out of the codec is a step that records nothing.
static void testAHeightfieldsSourceSurvivesAnUndoAndPlayStopAndAnEditOfItIsAStep() {
    entt::registry registry;
    const auto ground = addEntity(registry, "Ground", glm::vec3(0.0f, -1.0f, 0.0f));
    {
        auto& terrain = registry.emplace<HeightfieldColliderComponent>(ground);
        terrain.sourcePath = "assets/terrain/hills.png";
        terrain.width = 17;
        terrain.depth = 9;
        terrain.heightScale = 12.5f;
        terrain.thickness = 3.0f;
    }

    EditHistory history;
    history.Reset(registry);
    addEntity(registry, "Something Else");
    CHECK(history.CommitIfChanged(registry));

    const auto find = [&](const char* name) {
        for (auto e : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(e).tag == name) return e;
        }
        return entt::entity{entt::null};
    };
    const auto check = [&](const std::string& when, const char* source) {
        const auto* terrain = registry.try_get<HeightfieldColliderComponent>(find("Ground"));
        CHECK_MSG(terrain != nullptr && terrain->sourcePath == source && terrain->width == 17u && terrain->depth == 9u && terrain->heightScale == 12.5f && terrain->thickness == 3.0f,
                  when + ": the source and the rest of the collider are as authored");
    };
    check("before the undo", "assets/terrain/hills.png");
    CHECK(history.Undo(registry));
    check("after undo", "assets/terrain/hills.png");
    CHECK(history.Redo(registry));
    check("after redo", "assets/terrain/hills.png");

    // Pointing the collider at another file is one step, and undoing it brings the first back; clearing the path is one more (back to the procedural terrain, the old one-line object).
    auto* edited = registry.try_get<HeightfieldColliderComponent>(find("Ground"));
    CHECK_MSG(edited != nullptr, "the collider is there to be edited");
    if (edited == nullptr) return;
    edited->sourcePath = "assets/terrain/dunes.r16";
    CHECK_MSG(history.CommitIfChanged(registry), "another file is a step");
    check("after the edit", "assets/terrain/dunes.r16");
    CHECK(history.Undo(registry));
    check("after undoing the edit", "assets/terrain/hills.png");
    CHECK(history.Redo(registry));
    registry.get<HeightfieldColliderComponent>(find("Ground")).sourcePath.clear();
    CHECK_MSG(history.CommitIfChanged(registry), "clearing the path is a step");
    check("with no source", "");
    CHECK(history.Undo(registry));
    check("after undoing the clear", "assets/terrain/dunes.r16");

    PlayMode play;
    CHECK(play.Play(registry).ok);
    registry.get<HeightfieldColliderComponent>(find("Ground")).sourcePath = "assets/terrain/during_play.png";   // live tuning, discarded at Stop
    CHECK(play.Stop(registry).ok);
    check("after Play and Stop", "assets/terrain/dunes.r16");
}

// HK2: an animator's start phase and keep-phase switch are authored fields, so an edit of them is a step and Play/Stop keeps them.
static void testAnAnimatorsStartPhaseSurvivesAnUndoAndPlayStop() {
    entt::registry registry;
    const auto entity = addEntity(registry, "Walker", glm::vec3(0.0f));
    registry.emplace<AnimatorComponent>(entity).clipName = "Bend";

    EditHistory history;
    history.Reset(registry);

    const auto check = [&](const char* when, float phase, bool keep) {
        bool found = false;
        for (const auto e : registry.view<TagComponent, AnimatorComponent>()) {
            if (registry.get<TagComponent>(e).tag != "Walker") continue;
            found = true;
            CHECK_MSG(registry.get<AnimatorComponent>(e).startPhase == phase, when);
            CHECK_MSG(registry.get<AnimatorComponent>(e).keepPhase == keep, when);
        }
        CHECK_MSG(found, when);
    };
    const auto walker = [&]() -> AnimatorComponent& {
        for (const auto e : registry.view<TagComponent, AnimatorComponent>()) {
            if (registry.get<TagComponent>(e).tag == "Walker") return registry.get<AnimatorComponent>(e);
        }
        return registry.get<AnimatorComponent>(entity);
    };

    walker().startPhase = 0.375f;
    walker().keepPhase = true;
    CHECK(history.CommitIfChanged(registry));
    CHECK(history.Undo(registry));
    check("undone", 0.0f, false);
    CHECK(history.Redo(registry));
    check("redone", 0.375f, true);

    PlayMode play;
    CHECK(play.Play(registry).ok);
    walker().startPhase = 0.9f; // live tuning, discarded at Stop
    CHECK(play.Stop(registry).ok);
    check("after Play and Stop", 0.375f, true);
}

// HP12: a compound collider and every field of its parts survive an undo, a redo and a Play/Stop.
static void testTheCompoundColliderSurvivesAnUndoAndPlayStop() {
    entt::registry registry;
    const auto rock = addEntity(registry, "Rock");
    {
        auto& compound = registry.emplace<CompoundColliderComponent>(rock);
        ColliderPart part;
        part.shape = ColliderPart::Shape::Capsule;
        part.center = glm::vec3(1.0f, 2.0f, 3.0f);
        part.rotation = glm::vec3(0.0f, 0.5f, 0.0f);
        part.radius = 0.75f;
        part.height = 2.5f;
        part.isTrigger = true;
        part.layer = 8u;
        part.collidesWith = 3u;
        part.surface = 4;
        compound.parts = {ColliderPart{}, part};
    }
    EditHistory history;
    history.Reset(registry);

    const auto check = [&](const char* when) {
        for (auto e : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(e).tag != "Rock") continue;
            const auto* compound = registry.try_get<CompoundColliderComponent>(e);
            CHECK_MSG(compound != nullptr && compound->parts.size() == 2, when);
            if (compound == nullptr || compound->parts.size() != 2) return;
            const ColliderPart& part = compound->parts[1];
            CHECK_MSG(part.shape == ColliderPart::Shape::Capsule && part.center == glm::vec3(1.0f, 2.0f, 3.0f) && part.rotation == glm::vec3(0.0f, 0.5f, 0.0f), when);
            CHECK_MSG(part.radius == 0.75f && part.height == 2.5f && part.isTrigger && part.layer == 8u && part.collidesWith == 3u && part.surface == 4, when);
            return;
        }
        CHECK_MSG(false, when);
    };

    for (auto e : registry.view<CompoundColliderComponent>()) registry.get<CompoundColliderComponent>(e).parts[1].radius = 0.25f;
    CHECK_MSG(history.CommitIfChanged(registry), "an edit of a part is a step");
    CHECK(history.Undo(registry));
    check("after an undo");
    CHECK(history.Redo(registry));
    CHECK(history.Undo(registry));
    check("after a redo and an undo");
    PlayMode play;
    CHECK(play.Play(registry).ok);
    for (auto e : registry.view<CompoundColliderComponent>()) registry.get<CompoundColliderComponent>(e).parts.clear();
    CHECK(play.Stop(registry).ok);
    check("after Play and Stop");
}

// HU16: a game's component that names a data asset (a ComponentFields AssetLink field) is one undo step like any other value.
namespace {
struct Loadout {
    AssetLink weapon;
};
}  // namespace

static void testAReferenceToADataAssetSurvivesUndoAndRedo() {
    ComponentFields::Clear();
    ComponentCodec::ClearRegisteredComponents();
    CHECK(RegisterDescribedComponent<Loadout>("Loadout", ComponentFields::Field("weapon", &Loadout::weapon)));
    const auto weaponOf = [](entt::registry& registry) {
        const entt::entity holder = registry.view<Loadout>().front();
        return holder == entt::null ? std::string("no loadout") : registry.get<Loadout>(holder).weapon.path;
    };
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<Loadout>(entity, Loadout{AssetLink{"", "assets/data/bow.dataasset"}});
    EditHistory history;
    history.Reset(registry);
    registry.get<Loadout>(entity).weapon = AssetLink{"", "assets/data/sword.dataasset"};
    CHECK_MSG(history.CommitIfChanged(registry), "a new reference is an edit");
    CHECK(history.Undo(registry));
    CHECK_MSG(weaponOf(registry) == "assets/data/bow.dataasset", weaponOf(registry));
    CHECK(history.Redo(registry));
    CHECK_MSG(weaponOf(registry) == "assets/data/sword.dataasset", weaponOf(registry));
    ComponentFields::Clear();
    ComponentCodec::ClearRegisteredComponents();
}

static void runTests() {
    testCommitAfterUndoRecordsNothing();
    testUndoWalksBackSeveralStepsThroughFrameCommits();
    testSnapshotTextIsStableAcrossARoundTrip();
    testAnIdLessEntityInAnInUseRegistryRecordsNoPhantomStep();
    testACounterOnlyChangeIsNotAStep();
    testUndoRestoresADeletedEntityWithItsId();
    testAnEntitysGroupsAreAStepAndSurviveUndoRedoAndPlayStop();
    testAnEntitysActiveFlagIsAStepAndSurvivesUndoRedoAndPlayStop();
    testAnEntitysPersistOnLoadTagIsAStepAndSurvivesUndoRedoAndPlayStop();
    testTheGlobalsAreStateOfTheSnapshotSoStopForgetsWhatPlayMadeAndAnUndoRestoresThem();
    testEmitterSettingsSurviveAnUndo();
    testEmitterEditIsItselfUndoable();
    testEveryNewEmitterFieldAndTheBurstListAreUndoable();
    testColliderAndCameraFlagsSurviveAnUndo();
    testListenerSpaceSurvivesUndo();
    testFreshHistoryHasNothingToUndo();
    testCommitWithoutChangeRecordsNothing();
    testUndoRestoresADeletedEntity();
    testUndoRestoresAValueToTheBitAndSeesASmallEdit();
    testUndoRemovesACreatedEntity();
    testUndoRestoresAFieldEdit();
    testUndoTakesTheGroundBiasOffAgain();
    testUndoPutsBackASurfaceShaderAndItsNumbers();
    testRedoReappliesTheChange();
    testNewEditDiscardsTheRedoBranch();
    testSeveralStepsUnwindInOrder();
    testHistoryDepthIsBounded();
    testResetClearsBothStacks();
    testLabelsDescribeTheStep();
    testCommitBeforeResetSelfInitialises();
    testASolverSettingEditIsOneUndoStepAndSurvivesPlayAndStop();
    testInterpolationIsOneUndoStepAndSurvivesPlayAndStop();
    testALayerNameEditIsOneUndoStepAndSurvivesPlayAndStop();
    testTheBodyFieldsAndTheControllerSurviveAnUndoAndPlayStop();
    testTheTileColliderAndThePlatformsSurviveAnUndoAndPlayStop();
    testSpriteEventsAndASocketSurviveAnUndoAndPlayStopAndATweenDoesNot();
    testALevelOfDetailSurvivesAnUndoAndPlayStopAndItsRuntimeStateIsNotAStep();
    // S13.
    testUiComponentsSurviveUndoAndPlayStop();
    testAReferenceToADataAssetSurvivesUndoAndRedo();
    testTheSelectionStaysOnItsEntityAcrossUndoAndRedo();
    testUndoAndRedoWaitForTheHeldButtonOfADrag();
    testUndoAndRedoRecordAnEditTheCheckHasNotSeenYet();
    testRedoKeepsAnEditTheCheckHasNotSeenYet();
    // S15.
    testTheSortingLayerYSortAndANineSliceSurviveAnUndoAndPlayStop();
    // S16.
    testTheCameraRigSurvivesAnUndoAndPlayStopAndItsRuntimeIsNotAStep();
    // S25.
    testAHeightfieldsSourceSurvivesAnUndoAndPlayStopAndAnEditOfItIsAStep();
    // HK5.
    testTheShadowSettingsAreAStepEachAndSurviveUndoRedoAndPlayStop();
    testTheHeightFogIsAStepEachAndSurvivesUndoRedoAndPlayStop();
    testTheFinishingSettingsSurviveUndoRedoAndPlayStop();
    // HK2.
    testAnAnimatorsStartPhaseSurvivesAnUndoAndPlayStop();
    testTheCompoundColliderSurvivesAnUndoAndPlayStop();
}

// The floor is the count (GCC 13.3 and Clang 18.1.3 agree, Linux x64): a floor far under what a suite makes lets a block of cases fall out of runTests() and stay green. Raised in step with the cases, never lowered
// (S19 step 3: the tag's case adds ten checks, 553 to 563; step 4: the globals' case adds thirteen, 563 to 576; S25: the heightfield source's case adds nineteen, 576 to 595; nothing here depends on the machine; HK5 step 1 adds thirteen, 595 to 608)
// HK18: the restored low-pass adds one, 595 to 596.
// HK2 step 1: the start phase case adds fourteen, 596 to 610.
// (Wave 6 integration: the three lanes counted 621, 632 and 610 on their own trees, so together 595 + 26 + 37 + 15 = 673.)
// HP12: the compound collider's case adds fifteen (the suite made 678 before it).
// X2: raised to the count, 738, with the selection's case, the held button's case and those since HP12 that had not raised it.
// X2 again: an edit the check has not seen yet (a drag just let go, and Redo after a new edit) adds twenty-one, 738 to 759.
TEST_MAIN("test_undo", 759)

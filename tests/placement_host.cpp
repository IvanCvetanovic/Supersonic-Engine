// A host that runs the real SupersonicApp in EDIT mode with a scene to place things in, the editor's placement toolbar in a chosen state, the 2D view (or
// one of the six axis views) and one entity selected, so that a scripted run can put the gizmo and the XY grid in front of ImGui's own Vulkan backend and
// a person (or --screenshot-ui) can look at them (card S23).
//
// WHY IT EXISTS. The placement tools' arithmetic is held by tests/test_camera.cpp with no window: the snap, the pivot, the gizmo's delta, the axis mask, the
// grid's lines, the drop point, the camera's orbit, pan, dolly and framing. Whether the grid is DRAWN on the real window, through the world-shapes pass and
// the validation layers, and whether the gizmo for a plane view shows only the axes that mean something, is something only a run of the editor can say.
// This is the smallest program that starts the editor looking at that: it clears the demo scene, adds a floor and three crates (or, for the 2D scene, a row
// of unlit sprites on a lattice and a tile-sized marker), sets the toolbar and the view from the environment and selects one entity.
//
//   placement_host [every engine argument: --hidden --frames N --fixed-step --window WxH --screenshot-ui shot_ui.png --screenshot shot.png ...]
//   SUPERSONIC_PLACEMENT_HOST_SCENE=3d|2d|none     the scene to build (default 2d; 3d is a floor and three crates, one a trigger volume with an offset centre; none builds
//                                                  and clears nothing: the control that runs Play over a --scene, where the grid must be 0 lines)
//   SUPERSONIC_PLACEMENT_HOST_VIEW=front|back|left|right|top|bottom|perspective   the editor's view (default: front in an orthographic camera for 2d, perspective for 3d)
//   SUPERSONIC_PLACEMENT_HOST_ORTHOGRAPHIC=1|0     overrides the projection the view is looked at in (an axis view in a perspective camera is the 0 case)
//   SUPERSONIC_PLACEMENT_HOST_GRID=on|off          View > XY Grid (default on)
//   SUPERSONIC_PLACEMENT_HOST_SNAP=1               the toolbar's Snap on (a gizmo at rest looks the same; it proves the settings are accepted)
//   SUPERSONIC_PLACEMENT_HOST_SPACE=local|world    the gizmo's space (default local)
//   SUPERSONIC_PLACEMENT_HOST_PIVOT=origin|center  the gizmo's pivot (default origin; center shows on the volume, whose centre is not its origin)
//   SUPERSONIC_PLACEMENT_HOST_TOOL=translate|rotate|scale   the gizmo's operation (default translate)
//   SUPERSONIC_PLACEMENT_HOST_SELECT=none|marker|crate|volume   which entity starts selected (default marker in 2d, crate in 3d)
//
// It prints one line at the end, `[PlacementHost] view=... grid=... gridLines=N ...`, where gridLines is what the editor reported for the LAST frame
// (EditorLayer::GridLinesLastFrame): the number a run in Play, a run with the grid off or a view that is not a plane view must show as 0.
//
// A hidden window has no pointer, so nothing here hovers, drags, orbits, pans, wheels or drops: this shows the tools at rest, which is the picture.
// Every real pointer interaction is the owner's checklist (docs/planning/2026-12-19-s23-local-handoff.md). It returns what the engine's own main() does for
// a run that ends by itself: non-zero on a validation error or a capture that was owed and not written (it reads the same two numbers main() does).

#include "core/Components.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SupersonicApp.hpp"
#include "editor/EditorLayer.hpp"
#include "renderer/VulkanContext.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <string>

namespace {

// The value of an environment variable, or `fallback` when it is unset or empty. getenv is what MSVC calls unsafe (C4996, an error under /WX, which
// SUPERSONIC_WERROR gives this target), so the Windows branch asks the CRT for a copy, as tests/DeviceFixture.hpp and the other hosts do.
std::string envText(const char* name, const char* fallback) {
#ifdef _WIN32
    std::string out;
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, name) == 0 && text != nullptr) out = text;
    std::free(text);
    return out.empty() ? std::string(fallback) : out;
#else
    const char* value = std::getenv(name);
    return value != nullptr && *value != '\0' ? std::string(value) : std::string(fallback);
#endif
}

} // namespace

int main(int argc, char** argv) {
    using namespace Supersonic;
    const auto options = LaunchOptions::Parse(argc, argv);
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return EXIT_FAILURE;
    }
    try {
        SupersonicApp app(options);
        entt::registry& registry = app.Registry();
        EditorLayer& editor = *app.Editor();

        const std::string scene = envText("SUPERSONIC_PLACEMENT_HOST_SCENE", "2d");
        const bool twoD = scene != "3d";
        const bool build = scene != "none";

        // The demo scene is not what is being looked at; a plane view of it is a plane view of a lit museum. Cleared, as a scene load does.
        if (build) registry.clear();

        const auto place = [&](const char* name, const glm::vec3& at, const glm::vec3& rotation, const glm::vec3& scale) {
            const entt::entity entity = registry.create();
            registry.emplace<TagComponent>(entity, name);
            TransformComponent& transform = registry.emplace<TransformComponent>(entity);
            transform.position = at;
            transform.rotation = rotation;
            transform.scale = scale;
            return entity;
        };
        const auto draw = [&](entt::entity entity, const char* primitive, const glm::vec4& colour, bool sprite) {
            MeshComponent mesh;
            mesh.primitiveType = primitive;
            MaterialComponent material;
            material.albedoColor = colour;
            if (sprite) {
                material.unlit = true;
                material.transparent = true;
                material.blend = MaterialComponent::BlendMode::Alpha;
                material.clampToEdge = true;
            }
            RenderableComponent renderable;
            renderable.castsShadow = !sprite;
            registry.emplace<MeshComponent>(entity, std::move(mesh));
            registry.emplace<MaterialComponent>(entity, std::move(material));
            registry.emplace<RenderableComponent>(entity, std::move(renderable));
        };

        entt::entity marker = entt::null;
        entt::entity crate = entt::null;
        entt::entity volume = entt::null;
        if (!build) {
            // Nothing: the scene the engine loaded for --scene (and entered Play over) is what runs.
        } else if (twoD) {
            // A row of one-by-one sprites on the lattice, and a marker half a cell off it: what a snapped move would round, seen against the grid.
            const glm::vec4 colours[] = {{0.9f, 0.4f, 0.3f, 1.0f}, {0.3f, 0.7f, 0.9f, 1.0f}, {0.5f, 0.9f, 0.4f, 1.0f}, {0.9f, 0.8f, 0.3f, 1.0f}};
            for (int i = 0; i < 4; ++i) {
                const entt::entity tile = place("Host Tile", glm::vec3(-3.0f + 2.0f * static_cast<float>(i), (i % 2) ? 1.0f : -1.0f, 0.0f), glm::vec3(0.0f), glm::vec3(1.0f));
                draw(tile, "Quad", colours[i], true);
            }
            marker = place("Host Marker", glm::vec3(0.5f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 20.0f), glm::vec3(1.0f));
            draw(marker, "Quad", glm::vec4(1.0f, 1.0f, 1.0f, 0.85f), true);
        } else {
            const entt::entity floor = place("Host Floor", glm::vec3(0.0f, -0.1f, 0.0f), glm::vec3(0.0f), glm::vec3(14.0f, 0.2f, 14.0f));
            draw(floor, "Cube", glm::vec4(0.55f, 0.55f, 0.6f, 1.0f), false);
            registry.emplace<BoxColliderComponent>(floor).size = glm::vec3(1.0f);
            const entt::entity a = place("Host Crate A", glm::vec3(-2.5f, 0.5f, 0.0f), glm::vec3(0.0f), glm::vec3(1.0f));
            draw(a, "Cube", glm::vec4(0.8f, 0.5f, 0.3f, 1.0f), false);
            crate = place("Host Crate B", glm::vec3(0.5f, 0.5f, 0.0f), glm::vec3(0.0f, 35.0f, 0.0f), glm::vec3(1.0f));
            draw(crate, "Cube", glm::vec4(0.4f, 0.7f, 0.9f, 1.0f), false);
            // A volume whose centre is not its origin: the Center pivot puts the gizmo up in its middle, where the Origin pivot leaves it on the floor.
            volume = place("Host Volume", glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(0.0f, 20.0f, 0.0f), glm::vec3(1.0f));
            BoxColliderComponent& zone = registry.emplace<BoxColliderComponent>(volume);
            zone.size = glm::vec3(2.0f, 3.0f, 2.0f);
            zone.center = glm::vec3(0.0f, 1.5f, 0.0f);
            zone.isTrigger = true;
        }

        // The view: the projection first (SetOrthographic squares a plane view to Front unless an axis view is already set), then the axis.
        EditorCamera& camera = editor.GetEditorCamera();
        const std::string view = envText("SUPERSONIC_PLACEMENT_HOST_VIEW", twoD ? "front" : "perspective");
        const std::string ortho = envText("SUPERSONIC_PLACEMENT_HOST_ORTHOGRAPHIC", twoD ? "1" : "0");
        if (ortho == "1") camera.SetOrthographic(true);
        if (view == "front") camera.SetAxisView(EditorCamera::AxisView::Front);
        else if (view == "back") camera.SetAxisView(EditorCamera::AxisView::Back);
        else if (view == "left") camera.SetAxisView(EditorCamera::AxisView::Left);
        else if (view == "right") camera.SetAxisView(EditorCamera::AxisView::Right);
        else if (view == "top") camera.SetAxisView(EditorCamera::AxisView::Top);
        else if (view == "bottom") camera.SetAxisView(EditorCamera::AxisView::Bottom);
        // Frame what is there, so the picture shows the scene and not wherever the demo's camera stood.
        glm::vec3 lo(0.0f);
        glm::vec3 hi(0.0f);
        if (twoD) {
            lo = glm::vec3(-5.0f, -2.5f, -0.5f);
            hi = glm::vec3(5.0f, 2.5f, 0.5f);
        } else {
            lo = glm::vec3(-7.0f, -0.2f, -7.0f);
            hi = glm::vec3(7.0f, 3.0f, 7.0f);
        }
        camera.FrameBounds(lo, hi);

        editor.SetViewGridVisible(envText("SUPERSONIC_PLACEMENT_HOST_GRID", "on") != "off");

        InspectorPanel::GizmoSettings& gizmo = editor.GetInspectorPanel().GizmoSettingsRef();
        gizmo.snap.enabled = envText("SUPERSONIC_PLACEMENT_HOST_SNAP", "0") == "1";
        gizmo.worldSpace = envText("SUPERSONIC_PLACEMENT_HOST_SPACE", "local") == "world";
        gizmo.pivot = envText("SUPERSONIC_PLACEMENT_HOST_PIVOT", "origin") == "center" ? Placement::PivotMode::Center : Placement::PivotMode::Origin;
        const std::string tool = envText("SUPERSONIC_PLACEMENT_HOST_TOOL", "translate");
        editor.GetInspectorPanel().SetGizmoOperation(tool == "rotate" ? ImGuizmo::ROTATE : tool == "scale" ? ImGuizmo::SCALE : ImGuizmo::TRANSLATE);
        editor.SetViewportTool(EditorLayer::ViewportTool::Transform);

        const std::string select = envText("SUPERSONIC_PLACEMENT_HOST_SELECT", twoD ? "marker" : "crate");
        entt::entity selected = entt::null;
        if (select == "marker") selected = marker;
        else if (select == "crate") selected = crate;
        else if (select == "volume") selected = volume;
        editor.GetHierarchyPanel().SetSelectedEntity(selected);

        app.Run();

        std::string missingCaptures = options.MissingCaptures(app.CapturesWritten());

        std::cout << "[PlacementHost] scene=" << scene << " view=" << view << " orthographic=" << (camera.IsOrthographic() ? 1 : 0)
                  << " grid=" << (editor.ViewGridVisible() ? "on" : "off") << " snap=" << (gizmo.snap.enabled ? 1 : 0)
                  << " space=" << (gizmo.worldSpace ? "world" : "local") << " pivot=" << (gizmo.pivot == Placement::PivotMode::Center ? "center" : "origin")
                  << " tool=" << tool << " selected=" << select << " gridLines=" << editor.GridLinesLastFrame() << std::endl;

        // What main() decides for a run that ends by itself: a validation error the layers reported, or a capture that was asked for and not
        // written, fails the run (a PNG left from an older run must not read as this one's).
        if (const unsigned validationErrors = VulkanContext::ValidationErrorCount(); validationErrors > 0) {
            std::cerr << "[Host] " << validationErrors << " Vulkan validation error(s) were reported; failing the run." << std::endl;
            return EXIT_FAILURE;
        }
        if (!missingCaptures.empty()) {
            std::cerr << "[Host] " << missingCaptures << "; failing the run." << std::endl;
            return EXIT_FAILURE;
        }
        if (VulkanContext::ValidationLayersActive()) std::cout << "[Engine] Clean exit with validation active." << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

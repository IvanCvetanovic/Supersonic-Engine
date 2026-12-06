// A host that runs the real SupersonicApp in EDIT mode with the editor's COLLIDER TOOL switched on and one entity selected (card S22b), so that
// a scripted run can put the tool in front of ImGui's own Vulkan backend and a person (or --screenshot-ui) can look at it.
//
// WHY IT EXISTS. The collider tool is an editor feature: its arithmetic is held by tests/test_collideredit.cpp, and its ImGui layer by the same
// suite through a headless context, but whether it draws on the real window - through the Vulkan backend, over the viewport image, under the
// validation layers - is something only a run of the editor can say, and a run of the editor starts with nothing selected and the transform
// gizmo on. This is the smallest program that starts it the other way: it adds three colliders through the app's registry in front of the
// editor's camera (a solid box, a sphere, a capsule trigger, and a box that is only a trigger volume with nothing to draw), turns the collider
// tool on and selects one of them.
//
//   collider_tool_host [every engine argument: --hidden --frames N --fixed-step --window WxH --screenshot-ui shot.png ...]
//   SUPERSONIC_COLLIDER_HOST_SELECT=box|sphere|capsule|volume|none   which entity starts selected (default box)
//   SUPERSONIC_COLLIDER_HOST_TOOL=collider|transform                 the tool the viewport starts with (default collider; transform is the control:
//                                                                    the same scene and selection with the transform gizmo, no collider outline)
//   SUPERSONIC_COLLIDER_HOST_ORTHOGRAPHIC=1                          the editor's 2D view (the box then shows its corner handles)
//
// A hidden window has no pointer, so nothing here hovers or drags a handle: this shows the outline and the handles at rest, which is the
// picture. Dragging is the owner's checklist (docs/planning/*-s22b-local-handoff.md). It returns what the engine's own main() does for a
// run that ends by itself: non-zero on a validation error or a capture that was owed and not written.

#include "core/Components.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SupersonicApp.hpp"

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

        if (envText("SUPERSONIC_COLLIDER_HOST_ORTHOGRAPHIC", "0") == "1") editor.GetEditorCamera().SetOrthographic(true);
        // In front of the editor's camera, spread across the view.
        const CameraComponent& eye = editor.GetEditorCamera().Get();
        const glm::vec3 centre = eye.position + eye.front * 7.0f;
        const auto place = [&](const char* name, const glm::vec3& at, const glm::vec3& rotation, const glm::vec3& scale) {
            const entt::entity entity = registry.create();
            registry.emplace<TagComponent>(entity, name);
            TransformComponent& transform = registry.emplace<TransformComponent>(entity);
            transform.position = at;
            transform.rotation = rotation;
            transform.scale = scale;
            return entity;
        };

        const entt::entity box = place("Collider Host Box", centre + eye.right * 2.6f, glm::vec3(0.0f, 0.5f, 0.2f), glm::vec3(1.0f, 1.0f, 1.0f));
        registry.emplace<BoxColliderComponent>(box).size = glm::vec3(2.0f, 1.2f, 1.0f);

        const entt::entity sphere = place("Collider Host Sphere", centre - eye.right * 2.2f + eye.up * 0.4f, glm::vec3(0.0f), glm::vec3(1.0f, 1.0f, 1.0f));
        registry.emplace<SphereColliderComponent>(sphere).radius = 0.9f;

        const entt::entity capsule = place("Collider Host Capsule", centre - eye.up * 0.3f, glm::vec3(0.0f, 0.0f, 0.35f), glm::vec3(1.0f, 1.0f, 1.0f));
        CapsuleColliderComponent& pill = registry.emplace<CapsuleColliderComponent>(capsule);
        pill.radius = 0.45f;
        pill.height = 2.4f;
        pill.isTrigger = true;

        // A volume: a collider and nothing to draw, so it is not in the viewport picture and the tool is the only thing that shows it.
        const entt::entity volume = place("Collider Host Volume", centre + eye.up * 2.0f, glm::vec3(0.0f), glm::vec3(1.0f, 1.0f, 1.0f));
        BoxColliderComponent& zone = registry.emplace<BoxColliderComponent>(volume);
        zone.size = glm::vec3(3.0f, 1.0f, 2.0f);
        zone.isTrigger = true;

        const std::string select = envText("SUPERSONIC_COLLIDER_HOST_SELECT", "box");
        entt::entity selected = entt::null;
        if (select == "box") selected = box;
        else if (select == "sphere") selected = sphere;
        else if (select == "capsule") selected = capsule;
        else if (select == "volume") selected = volume;
        editor.GetHierarchyPanel().SetSelectedEntity(selected);
        editor.SetViewportTool(envText("SUPERSONIC_COLLIDER_HOST_TOOL", "collider") == "transform" ? EditorLayer::ViewportTool::Transform
                                                                                                 : EditorLayer::ViewportTool::Collider);
        app.Run();
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

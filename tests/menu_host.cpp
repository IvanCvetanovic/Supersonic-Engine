// A MENU TO DRIVE WITH A PAD AND THE KEYBOARD ON THE REAL WINDOW (S14's focus navigation): a column of buttons, a slider and a text field, one button with a named neighbour that
// sits far off to the side, and a cube the game moves with the left stick or WASD while no focus ring shows. UINavigationSettings is on with the left stick, text fields and a
// repeat (0.4 s, then every 0.1 s). A PACKAGED game whose world the layer builds. Not a suite and it asserts nothing: test_uicanvas and test_inputmap hold the arithmetic
// of the moves; whether it feels right is a person's (docs/planning/2026-12-05-local-testing-queue.md, BK.S14.01).
//
//   menu_host                      the left stick or D-pad or the arrows move the ring, A or Enter presses, B or Escape leaves a text field
//
// One `[MenuHost] pressed <name>` line for every press.

#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/GameRuntime.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SupersonicApp.hpp"
#include "core/UICanvas.hpp"
#include "core/UINavigationNeighbours.hpp"

#include <cstdio>
#include <exception>
#include <memory>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

class MenuHostLayer final : public EngineLayer {
public:
    const char* Name() const override { return "MenuHost"; }

    void OnAttach(entt::registry& registry) override {
        UICanvas::UINavigationSettings navigation;
        navigation.enabled = true;
        navigation.leftStick = true;
        navigation.textFields = true;
        navigation.repeatDelay = 0.4f;
        navigation.repeatInterval = 0.1f;
        registry.ctx().insert_or_assign<UICanvas::UINavigationSettings>(std::move(navigation));

        const entt::entity camera = registry.create();
        registry.emplace<TransformComponent>(camera);
        CameraComponent lens;
        lens.position = {0.0f, 12.0f, 9.0f};
        lens.pitch = -52.0f;
        lens.flyControlsEnabled = false;
        lens.isPrimary = true;
        lens.updateCameraVectors();
        registry.emplace<CameraComponent>(camera, lens);
        const entt::entity sun = registry.create();
        registry.emplace<TransformComponent>(sun);
        registry.emplace<LightComponent>(sun).direction = {0.3f, 1.0f, 0.5f};
        box(registry, {0.0f, -0.5f, 0.0f}, {20.0f, 0.5f, 14.0f}, {0.2f, 0.22f, 0.25f});
        m_cube = box(registry, {-6.0f, 0.3f, 2.0f}, {0.8f, 0.8f, 0.8f}, {1.0f, 0.5f, 0.2f});

        button(registry, "Start", {0.0f, -190.0f});
        button(registry, "Options", {0.0f, -110.0f});
        const entt::entity credits = button(registry, "Credits", {0.0f, -30.0f});
        const entt::entity slider = registry.create();
        UISliderComponent volume;
        volume.offset = {0.0f, 50.0f};
        volume.step = 0.05f;
        registry.emplace<UISliderComponent>(slider, volume);
        m_slider = slider;
        m_field = registry.create();
        UITextFieldComponent name;
        name.offset = {0.0f, 130.0f};
        name.placeholder = "Type a name";
        registry.emplace<UITextFieldComponent>(m_field, name);
        button(registry, "Quit", {0.0f, 210.0f});

        // Off to the side and up, and named as what is LEFT of Credits, where the geometry finds nothing: only the name can take the ring there.
        const entt::entity help = button(registry, "Help (named)", {420.0f, -260.0f});
        UINavigationNeighboursComponent neighbours;
        neighbours.left.id = EntityIds::Assign(registry, help);
        registry.emplace<UINavigationNeighboursComponent>(credits, neighbours);

        UITextComponent hint;
        hint.offset = {24.0f, 20.0f};
        hint.fontSize = 18.0f;
        hint.text = "Left stick / D-pad / arrows: move the ring   A / Enter: press   B / Escape: leave a text field\n"
                    "From Credits, LEFT goes to Help (a named neighbour). While the ring shows, the cube does not move; WASD or the stick moves it when it does not.";
        registry.emplace<UITextComponent>(registry.create(), hint);
        m_status = registry.create();
        UITextComponent status;
        status.anchor = UIAnchor::BottomLeft;
        status.offset = {24.0f, 20.0f};
        status.fontSize = 20.0f;
        registry.emplace<UITextComponent>(m_status, status);
    }

    void OnFixedUpdate(entt::registry& registry, float dt) override {
        const glm::vec2 move = Input::GetVector("MoveX", "MoveY");
        registry.get<TransformComponent>(m_cube).position += glm::vec3(move.x, 0.0f, -move.y) * 4.0f * dt;
    }

    void OnUpdate(entt::registry& registry, float) override {
        for (const entt::entity e : m_buttons) {
            const auto& pressed = registry.get<UIButtonComponent>(e);
            if (pressed.clicked) {
                m_last = pressed.label;
                std::printf("[MenuHost] pressed %s\n", m_last.c_str());
                std::fflush(stdout);
            }
        }
        const glm::vec3 at = registry.get<TransformComponent>(m_cube).position;
        char line[200];
        std::snprintf(line, sizeof(line), "pressed: %s   slider %.2f   name '%s'   cube %.1f, %.1f", m_last.c_str(), registry.get<UISliderComponent>(m_slider).value,
                      registry.get<UITextFieldComponent>(m_field).text.c_str(), at.x, at.z);
        registry.get<UITextComponent>(m_status).text = line;
    }

private:
    static entt::entity box(entt::registry& registry, const glm::vec3& centre, const glm::vec3& size, const glm::vec3& colour) {
        const entt::entity e = registry.create();
        TransformComponent& transform = registry.emplace<TransformComponent>(e);
        transform.position = centre;
        transform.scale = size;
        registry.emplace<MeshComponent>(e).primitiveType = "Cube";
        registry.emplace<RenderableComponent>(e);
        registry.emplace<MaterialComponent>(e).albedoColor = glm::vec4(colour, 1.0f);
        return e;
    }

    entt::entity button(entt::registry& registry, const char* label, const glm::vec2& offset) {
        const entt::entity e = registry.create();
        UIButtonComponent ui;
        ui.label = label;
        ui.offset = offset;
        ui.size = {280.0f, 56.0f};
        ui.fontSize = 24.0f;
        registry.emplace<UIButtonComponent>(e, ui);
        m_buttons.push_back(e);
        return e;
    }

    std::vector<entt::entity> m_buttons;
    std::string m_last{"nothing"};
    entt::entity m_cube{entt::null};
    entt::entity m_slider{entt::null};
    entt::entity m_field{entt::null};
    entt::entity m_status{entt::null};
};

}  // namespace

int main(int argc, char** argv) {
    const LaunchOptions options = LaunchOptions::Parse(argc, argv);
    if (!options.error.empty() || options.headless) {
        std::fprintf(stderr, "[Host] %s\n", options.headless ? "this host draws a window; --headless does not apply to it" : options.error.c_str());
        return 2;
    }
    GameManifest manifest;
    manifest.isGame = true;
    manifest.startupScene.clear();
    manifest.title = "Menu";
    try {
        SupersonicApp app(options, &manifest);
        app.PushLayer(std::make_unique<MenuHostLayer>());
        app.Run();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[Host] fatal: %s\n", error.what());
        return 1;
    }
}

// A host that runs the real SupersonicApp with the selection highlight of card HS20 on four units in front of the scene's camera: two are "selected" (a green ring, a
// steady glow, a health bar), one is "hovered" (a pulsing yellow tint and a ring) and one is left alone. The suite holds the draw record, the set and the bar's place; what
// it cannot say is how the highlight reads on a real screen under real light.
//
//   highlight_host --scene assets/scenes/MainScene.scene --frames 600 [--window 1280x720] [--screenshot shot.png] [--fixed-step]
//   SUPERSONIC_HIGHLIGHT_HOST_OFF=1   the same units and no highlight, ring or bar: the picture to compare with
//
// It prints one `[HighlightHost]` line at the end and asserts nothing. Not in ctest.

#include "core/Components.hpp"
#include "core/EcsUtils.hpp"
#include "core/EngineLayer.hpp"
#include "core/Highlight.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SelectionDraw.hpp"
#include "core/SupersonicApp.hpp"
#include "core/ViewportInfo.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

// getenv is what MSVC calls unsafe (C4996, an error under /WX), so the Windows branch asks the other way.
std::string envText(const char* name) {
#ifdef _WIN32
    std::string out;
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, name) == 0 && text != nullptr) out = text;
    std::free(text);
    return out;
#else
    const char* text = std::getenv(name);
    return text != nullptr ? text : "";
#endif
}

class HighlightHostLayer final : public Supersonic::EngineLayer {
public:
    explicit HighlightHostLayer(bool off) : m_off(off) {}
    const char* Name() const override { return "Highlight"; }

    void OnAttach(entt::registry& registry) override {
        using namespace Supersonic;
        CameraComponent camera;
        const entt::entity seen = FindPrimaryCamera(registry);
        if (seen != entt::null) camera = registry.get<CameraComponent>(seen);
        camera.updateCameraVectors();
        const glm::vec3 middle = camera.position + camera.front * 6.0f - camera.up * 0.6f;
        const std::array<glm::vec4, 4> colours{glm::vec4(0.35f, 0.45f, 0.6f, 1.0f), glm::vec4(0.6f, 0.3f, 0.25f, 1.0f), glm::vec4(0.5f, 0.55f, 0.35f, 1.0f),
                                               glm::vec4(0.4f, 0.4f, 0.4f, 1.0f)};
        for (std::size_t i = 0; i < colours.size(); ++i) {
            const glm::vec3 at = middle + camera.right * ((static_cast<float>(i) - 1.5f) * 1.5f);
            const entt::entity unit = make(registry, at, 0.8f, colours[i], i == 2);
            m_units[i] = unit;
        }
        // A turret on the second: highlighted with its unit.
        const entt::entity turret = make(registry, glm::vec3(0.0f, 0.8f, 0.0f), 0.5f, colours[1], false);
        registry.emplace<HierarchyComponent>(turret).parent = m_units[1];
    }

    void OnUpdate(entt::registry& registry, float deltaTime) override {
        using namespace Supersonic;
        m_seconds += deltaTime;
        if (m_off) return;
        const std::array<entt::entity, 2> selected{m_units[0], m_units[1]};
        const std::array<entt::entity, 1> hovered{m_units[2]};
        HighlightStyle chosen;
        chosen.tint = glm::vec3(1.25f, 1.25f, 1.25f);
        chosen.glow = glm::vec3(0.03f, 0.18f, 0.05f);
        HighlightStyle pointed;
        pointed.tint = glm::vec3(1.8f, 1.6f, 0.6f);
        pointed.glow = glm::vec3(0.25f, 0.2f, 0.0f);
        pointed.pulseHz = 1.5f;
        const std::array<HighlightGroup, 2> groups{HighlightGroup{selected, chosen}, HighlightGroup{hovered, pointed}};
        Highlights::Apply(registry, groups, m_seconds);
        m_most = std::max(m_most, registry.view<HighlightComponent>().size());

        if (auto** shapes = registry.ctx().find<WorldShapes*>()) {
            SelectionRingStyle ring;
            ring.radius = 0.75f;
            ring.lift = -0.4f;
            SelectionDraw::Rings(**shapes, registry, selected, ring);
            ring.color = glm::vec4(1.0f, 0.85f, 0.2f, 1.0f);
            SelectionDraw::Rings(**shapes, registry, hovered, ring);
        }
        auto** overlay = registry.ctx().find<ScreenOverlay*>();
        const auto* view = registry.ctx().find<ViewportInfo>();
        const entt::entity seen = FindPrimaryCamera(registry);
        if (overlay == nullptr || view == nullptr || seen == entt::null) return;
        const CameraComponent& camera = registry.get<CameraComponent>(seen);
        const std::array<float, 3> health{0.8f, 0.45f, 0.2f};
        const std::array<entt::entity, 3> barred{m_units[0], m_units[1], m_units[2]};
        for (std::size_t i = 0; i < barred.size(); ++i) {
            const auto* transform = registry.try_get<TransformComponent>(barred[i]);
            if (transform == nullptr) continue;
            HealthBarStyle style;
            style.offset = glm::vec2(0.0f, -10.0f);
            if (health[i] < 0.5f) style.fillColor = glm::vec4(0.95f, 0.7f, 0.1f, 1.0f);
            if (SelectionDraw::HealthBar(**overlay, registry, camera, view->rect, transform->position + glm::vec3(0.0f, i == 1 ? 1.3f : 0.7f, 0.0f), health[i], style)) ++m_bars;
        }
    }

    void OnDetach(entt::registry&) override {
        std::cout << "[HighlightHost] " << (m_off ? "off" : "on") << ": most highlighted " << m_most << ", health bars drawn " << m_bars << std::endl;
    }

private:
    static entt::entity make(entt::registry& registry, const glm::vec3& at, float scale, const glm::vec4& colour, bool unlit) {
        using namespace Supersonic;
        const entt::entity entity = registry.create();
        auto& transform = registry.emplace<TransformComponent>(entity);
        transform.position = at;
        transform.scale = glm::vec3(scale);
        registry.emplace<MeshComponent>(entity).primitiveType = "Cube";
        auto& material = registry.emplace<MaterialComponent>(entity);
        material.albedoColor = colour;
        material.unlit = unlit;
        registry.emplace<RenderableComponent>(entity);
        return entity;
    }

    bool m_off;
    double m_seconds{0.0};
    std::size_t m_most{0};
    long m_bars{0};
    std::array<entt::entity, 4> m_units{entt::null, entt::null, entt::null, entt::null};
};

} // namespace

int main(int argc, char** argv) {
    using namespace Supersonic;
    const auto options = LaunchOptions::Parse(argc, argv);
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return EXIT_FAILURE;
    }
    try {
        const bool off = envText("SUPERSONIC_HIGHLIGHT_HOST_OFF") == "1";
        SupersonicApp app(options);
        app.PushLayer(std::make_unique<HighlightHostLayer>(off));
        app.Run();
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

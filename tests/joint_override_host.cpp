// A host that runs the real SupersonicApp as a packaged game on tests/fixtures/hk2/joint_rig.scene, with a layer that lays a rotation
// over one joint of the rig (card HK2), so that a scripted run can show it: the bent bender, a cube, a blue light and a spark emitter
// on the joint "Upper", turned or not. A suite holds the matrices (tests/test_skeletal.cpp); that the drawn mesh, the socket props, the
// light and the sparks move together is something only a picture says.
//
//   joint_override_host [every engine argument: --hidden --frames N --fixed-step --window WxH --screenshot shot.png ...]
//   SUPERSONIC_JOINT_HOST_DEGREES=<d>   turn the joint d degrees about its local z (0, the default: no override component at all)
//   SUPERSONIC_JOINT_HOST_JOINT=<name>  the joint (default Upper)
//   SUPERSONIC_JOINT_HOST_REPLACE=1     Replace the clip's rotation instead of adding to it
//
// Run it from the repository's root. It prints, at the end, where the joint's tip is (SocketSystem::JointWorld, as a layer asks it): on
// the fixture, "tip 0 2 0" with no override and "tip -0.939693 1.34202 0" at 70 degrees. It is built with the suites and is not one.

#include "core/Components.hpp"
#include "core/GameRuntime.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SocketSystem.hpp"
#include "core/SupersonicApp.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <string>

namespace {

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

using namespace Supersonic;

class JointOverrideLayer : public EngineLayer {
public:
    JointOverrideLayer(float degrees, std::string joint, bool replace) : m_degrees(degrees), m_joint(std::move(joint)), m_replace(replace) {}

    const char* Name() const override { return "JointOverrideHost"; }

    // Before the poses of the same frame, so this frame is drawn turned.
    void OnUpdate(entt::registry& registry, float) override {
        if (m_degrees == 0.0f && !m_replace) return;
        for (const auto entity : registry.view<AnimatorComponent>()) {
            auto& overrides = registry.get_or_emplace<JointOverrideComponent>(entity);
            overrides.overrides[0] = JointOverride{m_joint, glm::angleAxis(glm::radians(m_degrees), glm::vec3(0.0f, 0.0f, 1.0f)),
                                                   m_replace ? JointOverride::Mode::Replace : JointOverride::Mode::Additive, 1.0f};
            overrides.count = 1;
        }
    }

    void OnDetach(entt::registry& registry) override {
        for (const auto entity : registry.view<AnimatorComponent>()) {
            const auto tip = SocketSystem::JointWorld(registry, entity, m_joint, glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 0.0f)));
            if (tip) std::cout << "[JointHost] tip " << (*tip)[3][0] << " " << (*tip)[3][1] << " " << (*tip)[3][2] << std::endl;
            else std::cout << "[JointHost] tip none" << std::endl;
        }
    }

private:
    float m_degrees;
    std::string m_joint;
    bool m_replace;
};

} // namespace

int main(int argc, char** argv) {
    const auto options = LaunchOptions::Parse(argc, argv);
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return EXIT_FAILURE;
    }
    try {
        GameManifest manifest;
        manifest.isGame = true;
        manifest.title = "JointHost";
        manifest.startupScene = "tests/fixtures/hk2/joint_rig.scene";
        manifest.assetWatching = false;
        SupersonicApp app(options, &manifest);
        app.PushLayer(std::make_unique<JointOverrideLayer>(std::strtof(envText("SUPERSONIC_JOINT_HOST_DEGREES", "0").c_str(), nullptr),
                                                           envText("SUPERSONIC_JOINT_HOST_JOINT", "Upper"),
                                                           envText("SUPERSONIC_JOINT_HOST_REPLACE", "0") == "1"));
        app.Run();
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

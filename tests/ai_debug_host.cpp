// A host that runs the real SupersonicApp with the editor and a small AI world published (card HS9), so that a scripted run can put the AI Debugger panel and
// the overlay in front of ImGui's own Vulkan backend and the renderer, and a person (or --screenshot-ui) can look at them.
//
// WHY IT EXISTS. The records, the text, the lines, the labels and the panel's ImGui layer are held by tests/test_aidebug.cpp; whether they draw on the real
// window, and read well over a scene, only a run can say, and the engine ships no game with an AI world in it.
//
//   ai_debug_host --scene assets/scenes/MainScene.scene --debug-draw ai [--hidden --frames N --fixed-step --window WxH --screenshot-ui shot.png ...]
//
// Six units stroll on the XZ plane, perceiving 3 m ahead; the panel is open on the first, which is watched with a second. NOT a suite: nothing here
// asserts, and it is not in ctest. A --scene is needed, since a layer's ticks run in Play.

#include "core/AiWorld.hpp"
#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/LaunchOptions.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/OrderSystem.hpp"
#include "core/RandomService.hpp"
#include "core/SupersonicApp.hpp"
#include "editor/EditorLayer.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace Supersonic;

AiStatus stroll(AiContext& c) {
    const float x = c.Random().Range(-5.0f, 5.0f);
    const float z = c.Random().Range(-5.0f, 5.0f);
    c.SetVec3(c.Key("goal"), glm::vec3(x, 0.5f, z));
    c.Issue(CommandType::Move, glm::vec3(x, 0.5f, z));
    return AiStatus::Success;
}

const char* kBrain = R"({"Version": 1, "Period": 4,
 "Blackboard": [ {"Key": "goal", "Type": "Vec3"}, {"Key": "perception.range", "Type": "Float", "Default": 3}, {"Key": "perception.angle", "Type": "Float", "Default": 80} ],
 "Tree": {"Type": "Sequence", "Children": [ {"Type": "Action", "Leaf": "stroll"}, {"Type": "Wait", "Ticks": 120} ]}})";

struct AiHost final : EngineLayer {
    AiLeafRegistry leaves;
    std::unique_ptr<AiWorld> world;
    OrderWorld orders;
    std::vector<Command> commands;
    EditorLayer* editor{nullptr};
    bool made{false};

    AiHost() {
        leaves.RegisterAction("stroll", stroll);
        world = std::make_unique<AiWorld>(leaves);
        std::string error;
        if (!world->LoadBrain("walker", kBrain, error)) std::cerr << "[Host] " << error << std::endl;
    }
    const char* Name() const override { return "AiHost"; }
    void OnAttach(entt::registry& registry) override { AiWorld::Publish(registry, "host.ai", world.get()); }
    void OnDetach(entt::registry& registry) override { AiWorld::Publish(registry, "host.ai", nullptr); }
    void OnFixedUpdate(entt::registry& registry, float dt) override {
        if (!made) {
            made = true;
            EntityIds::Attach(registry);
            for (int i = 0; i < 6; ++i) {
                const entt::entity unit = registry.create();
                registry.emplace<TransformComponent>(unit).position = glm::vec3(-4.0f + 1.6f * static_cast<float>(i), 0.5f, i % 2 == 0 ? -1.0f : 1.0f);
                registry.emplace<TagComponent>(unit).tag = "walker " + std::to_string(i + 1);
                registry.emplace<NavAgentComponent>(unit).maxSpeed = 1.5f;
                registry.emplace<OwnerComponent>(unit, OwnerComponent{PlayerId{1}, TeamId{1}});
                world->Add(registry, unit, "walker");
                if (i < 2) world->Trace().Watch(EntityIds::Of(registry, unit));
                if (i == 0 && editor != nullptr) editor->GetAiDebugPanel().Select("host.ai", EntityIds::Of(registry, unit));
            }
        }
        commands.clear();
        AiInputs inputs;
        inputs.commands = &commands;
        world->Update(registry, inputs);
        OrderSystem::Update(registry, commands, orders);
        NavAgentSystem::Update(registry, orders.nav, dt);
    }
};

} // namespace

int main(int argc, char** argv) {
    const auto options = LaunchOptions::Parse(argc, argv);
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return EXIT_FAILURE;
    }
    try {
        SupersonicApp app(options);
        auto layer = std::make_unique<AiHost>();
        layer->editor = app.Editor();
        if (layer->editor != nullptr) layer->editor->GetAiDebugPanel().Open();
        app.PushLayer(std::move(layer));
        app.Run();
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

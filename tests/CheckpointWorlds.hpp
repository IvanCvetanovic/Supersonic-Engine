#pragma once

// THE WORLD THE SAVE SLOT IS MEASURED ON, for tests/test_savegame.cpp (what a Gameplay slot does not bring back) and tests/test_checkpoint.cpp (what a Runtime one does): a floor,
// five crates that fall onto it and sleep, a Conductor whose script keeps a counter and a timer in its own state, a Drifter a layer moves by a random stream.

#include <memory>
#include <string>

#include <glm/glm.hpp>

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityLookup.hpp"
#include "core/RandomService.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptPluginApi.h"
#include "core/ScriptRegistry.hpp"

namespace checkpointworlds {

constexpr int kSaveAt = 240;     // the ticks run before the save: five crates land and are asleep long before
constexpr int kContinue = 60;    // the ticks compared after it

// A script with the two things a game keeps in a script: a counter and a timer, in the script's own state.
inline void saveProbeScript(SupersonicScriptContext* context) {
    const SupersonicScriptData* data = context->data;
    const SupersonicEntity self = context->entityId;
    const float counter = data->getState(data->opaque, self, "counter", 0.0f);
    const float timer = data->getState(data->opaque, self, "timer", 0.0f);
    data->setState(data->opaque, self, "counter", counter + 1.0f);
    data->setState(data->opaque, self, "timer", timer + context->deltaTime);
}

inline void registerProbe() {
    Supersonic::ScriptRegistry::Get().Register("SaveProbe", &saveProbeScript, Supersonic::ScriptRegistry::Origin::Plugin);
}

// A layer that draws from a random stream every tick and moves "Drifter" by it: a game whose world depends on its random streams.
struct DrifterLayer final : Supersonic::EngineLayer {
    const char* Name() const override { return "DrifterProbe"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const entt::entity drifter = Supersonic::EntityLookup::FindByName(registry, "Drifter");
        if (drifter == entt::null) return;
        registry.get<Supersonic::TransformComponent>(drifter).position.x += Supersonic::RandomService::Get(registry).Stream("drift").Unit() - 0.5f;
    }
};

// The measured world. `full` false: the floor alone, the scene a restoring host starts in.
inline void writeMeasuredWorld(const std::string& file, bool full) {
    using namespace Supersonic;
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity floor = registry.create();
    registry.emplace<TagComponent>(floor, TagComponent{"Floor"});
    registry.emplace<TransformComponent>(floor).position = glm::vec3(0.0f, -0.5f, 0.0f);
    registry.emplace<BoxColliderComponent>(floor).size = glm::vec3(40.0f, 1.0f, 40.0f);
    EntityIds::Assign(registry, floor);
    if (full) {
        for (int i = 0; i < 5; ++i) {
            const entt::entity crate = registry.create();
            registry.emplace<TagComponent>(crate, TagComponent{"Crate " + std::to_string(i)});
            registry.emplace<TransformComponent>(crate).position = glm::vec3(static_cast<float>(i) * 3.0f - 6.0f, 0.6f + 0.05f * static_cast<float>(i), 0.0f);
            registry.emplace<BoxColliderComponent>(crate);
            registry.emplace<RigidBodyComponent>(crate);
            EntityIds::Assign(registry, crate);
        }
        const entt::entity conductor = registry.create();
        registry.emplace<TagComponent>(conductor, TagComponent{"Conductor"});
        registry.emplace<TransformComponent>(conductor).position = glm::vec3(0.0f, 5.0f, 0.0f);
        registry.emplace<ScriptComponent>(conductor).scriptName = "SaveProbe";
        EntityIds::Assign(registry, conductor);
        const entt::entity drifter = registry.create();
        registry.emplace<TagComponent>(drifter, TagComponent{"Drifter"});
        registry.emplace<TransformComponent>(drifter).position = glm::vec3(0.0f, 8.0f, 0.0f);
        EntityIds::Assign(registry, drifter);
    }
    CHECK(SceneSerializer::Serialize(registry, file).ok);
}

} // namespace checkpointworlds

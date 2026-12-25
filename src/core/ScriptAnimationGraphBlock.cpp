#include "core/ScriptAnimationGraphBlock.hpp"

#include "core/AnimationGraph.hpp"
#include "core/AnimationGraphSystem.hpp"
#include "core/Components.hpp"
#include "core/ScriptEngine.hpp"

#include <cmath>
#include <string>

namespace Supersonic {
namespace ScriptAnimationGraphBlock {

namespace {

// The graph component of the entity a token names, with its graph read: false for a null registry, a token that names nothing, an entity
// with no graph and a graph that cannot be read.
struct Driven {
    AnimationGraphComponent* component{nullptr};
    const AnimationGraph* graph{nullptr};
    bool onTick{false};  // its animator is simulated, so its states are the simulation's to read
};

bool find(void* opaque, SupersonicEntity token, Driven& out) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (registry == nullptr) return false;
    const entt::entity entity = ScriptEngine::EntityOf(*registry, token);
    if (entity == entt::null) return false;
    out.component = registry->try_get<AnimationGraphComponent>(entity);
    if (out.component == nullptr || out.component->graphPath.empty()) return false;
    out.graph = AnimationGraphLibrary::For(*registry).Acquire(out.component->graphPath);
    if (out.graph == nullptr) return false;
    const AnimatorComponent* animator = registry->try_get<AnimatorComponent>(entity);
    out.onTick = animator != nullptr && animator->simulated;
    return true;
}

// Stores `value` in a declared parameter, as its type holds it. `trigger` asks that the parameter be one.
int store(void* opaque, SupersonicEntity token, const char* name, float value, bool trigger) {
    Driven driven;
    if (name == nullptr || !std::isfinite(value) || !find(opaque, token, driven)) return 0;
    const int index = driven.graph->findParameter(name);
    if (index < 0) return 0;
    const AnimGraphParamType type = driven.graph->parameters[static_cast<std::size_t>(index)].type;
    if (trigger && type != AnimGraphParamType::Trigger) return 0;
    double held = static_cast<double>(value);
    if (type == AnimGraphParamType::Int) held = std::round(held);
    if (type == AnimGraphParamType::Bool || type == AnimGraphParamType::Trigger) held = held != 0.0 ? 1.0 : 0.0;
    AnimationGraphSystem::SetParameter(*driven.component, name, held);
    return 1;
}

int scriptSetParameter(void* opaque, SupersonicEntity entity, const char* name, float value) { return store(opaque, entity, name, value, false); }

int scriptSetTrigger(void* opaque, SupersonicEntity entity, const char* name) { return store(opaque, entity, name, 1.0f, true); }

float scriptGetParameter(void* opaque, SupersonicEntity entity, const char* name, float fallback) {
    Driven driven;
    if (name == nullptr || !find(opaque, entity, driven) || !driven.onTick) return fallback;
    const int index = driven.graph->findParameter(name);
    if (index < 0) return fallback;
    return static_cast<float>(AnimationGraphSystem::ParameterValue(*driven.graph, *driven.component, index));
}

int scriptIsInState(void* opaque, SupersonicEntity entity, const char* layer, const char* state) {
    Driven driven;
    if (state == nullptr || !find(opaque, entity, driven) || !driven.onTick) return 0;
    const std::string wanted = layer != nullptr ? layer : "";
    for (std::size_t i = 0; i < driven.graph->layers.size() && i < driven.component->layers.size(); ++i) {
        if (!wanted.empty() && driven.graph->layers[i].name != wanted) continue;
        return driven.component->layers[i].state == state ? 1 : 0;
    }
    return 0;
}

} // namespace

SupersonicScriptAnimationGraph Make(entt::registry& registry) {
    return SupersonicScriptAnimationGraph{&registry, scriptSetParameter, scriptSetTrigger, scriptGetParameter, scriptIsInState};
}

} // namespace ScriptAnimationGraphBlock
} // namespace Supersonic

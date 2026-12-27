#include "core/ScriptEffectsBlock.hpp"

#include "core/Effects.hpp"
#include "core/ScriptEngine.hpp"

namespace Supersonic {

namespace ScriptEffectsBlock {

namespace {

// The record's flags are the engine's own numbers (Effects::kApply*), so the conversion is a copy and the two can not drift.
static_assert(SUPERSONIC_EFFECT_COLOUR == Effects::kApplyColour && SUPERSONIC_EFFECT_COUNT_SCALE == Effects::kApplyCountScale &&
                  SUPERSONIC_EFFECT_LIFETIME == Effects::kApplyLifetime,
              "the ABI's effect flags are the engine's");

// A null opaque (a plugin that calls with the pointer it was never given) answers 0 and queues nothing, as the camera block does.
entt::registry* registryOf(void* opaque) { return static_cast<entt::registry*>(opaque); }

SupersonicEntity playEffect(void* opaque, const char* prefabPath, const float position[3], const SupersonicEffectParams* params) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr || prefabPath == nullptr || *prefabPath == '\0') return SUPERSONIC_ENTITY_NONE;
    const glm::vec3 where = position ? glm::vec3(position[0], position[1], position[2]) : glm::vec3(0.0f);
    if (params == nullptr) return ScriptEngine::QueueEffect(*registry, prefabPath, where, nullptr);
    Effects::Parameters parameters;
    // Only the flags this engine knows: a plugin of a later minor that sets a bit this one lacks is read as the parts it has.
    parameters.flags = params->flags & (Effects::kApplyColour | Effects::kApplyCountScale | Effects::kApplyLifetime);
    parameters.colour = glm::vec4(params->colour[0], params->colour[1], params->colour[2], params->colour[3]);
    parameters.countScale = params->countScale;
    parameters.lifetime = params->lifetime;
    return ScriptEngine::QueueEffect(*registry, prefabPath, where, &parameters);
}

int stopEffect(void* opaque, SupersonicEntity effect) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr) return 0;
    return ScriptEngine::QueueEffectStop(*registry, effect);
}

int setOwner(void* opaque, SupersonicEntity effect, SupersonicEntity owner) {
    entt::registry* registry = registryOf(opaque);
    if (registry == nullptr) return 0;
    return ScriptEngine::QueueEffectOwner(*registry, effect, owner);
}

} // namespace

SupersonicScriptEffects Make(entt::registry& registry) {
    return SupersonicScriptEffects{&registry, &playEffect, &stopEffect, &setOwner};
}

} // namespace ScriptEffectsBlock

} // namespace Supersonic

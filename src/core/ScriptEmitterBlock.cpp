#include "core/ScriptEmitterBlock.hpp"

#include "core/Components.hpp"
#include "core/ParticleSystem.hpp"
#include "core/ScriptEngine.hpp"

#include <cstdint>

namespace Supersonic {
namespace ScriptEmitterBlock {

namespace {

// The emitter of the entity a token names, or null: a null registry, the token 0, a token of another scene or of an entity that is gone, and an entity with no emitter all read as
// "nothing to do".
ParticleEmitterComponent* emitterOf(void* opaque, SupersonicEntity entityId) {
    auto* registry = static_cast<entt::registry*>(opaque);
    if (registry == nullptr) return nullptr;
    const entt::entity entity = ScriptEngine::EntityOf(*registry, entityId);
    if (entity == entt::null) return nullptr;
    return registry->try_get<ParticleEmitterComponent>(entity);
}

void scriptEmitterPlay(void* opaque, SupersonicEntity entityId) {
    if (ParticleEmitterComponent* emitter = emitterOf(opaque, entityId)) ParticleSystem::Play(*emitter);
}

void scriptEmitterPause(void* opaque, SupersonicEntity entityId) {
    if (ParticleEmitterComponent* emitter = emitterOf(opaque, entityId)) ParticleSystem::Pause(*emitter);
}

void scriptEmitterStop(void* opaque, SupersonicEntity entityId) {
    if (ParticleEmitterComponent* emitter = emitterOf(opaque, entityId)) ParticleSystem::Stop(*emitter);
}

void scriptEmitterClear(void* opaque, SupersonicEntity entityId) {
    if (ParticleEmitterComponent* emitter = emitterOf(opaque, entityId)) ParticleSystem::Clear(*emitter);
}

void scriptEmitterBurst(void* opaque, SupersonicEntity entityId, int count) {
    if (count <= 0) return;   // a count of 0 or less asks for nothing, and an unsigned conversion of a negative one would ask for four billion
    if (ParticleEmitterComponent* emitter = emitterOf(opaque, entityId)) ParticleSystem::Burst(*emitter, static_cast<uint32_t>(count));
}

} // namespace

SupersonicScriptEmitter Make(entt::registry& registry) {
    return SupersonicScriptEmitter{&registry, scriptEmitterPlay, scriptEmitterPause, scriptEmitterStop, scriptEmitterClear, scriptEmitterBurst};
}

} // namespace ScriptEmitterBlock
} // namespace Supersonic

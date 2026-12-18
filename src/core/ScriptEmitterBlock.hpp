#pragma once

#include "core/ScriptPluginApi.h"

#include <entt/entt.hpp>

namespace Supersonic {

// The engine side of SupersonicScriptEmitter (script ABI 14.13, X6): play, pause, stop, clear and burst on the emitter an entity carries, named by a SupersonicEntity token.
//
// Its own file because ScriptEngine.cpp is the one every card adds a block to; the block needs only the registry (its `opaque`) and the five ParticleSystem calls the editor's
// preview row makes, so it stands apart. A token that names nothing, an entity that is gone and an entity with no ParticleEmitterComponent are all refused without a write.
// What every call writes is presentation (core/ParticleSystem.hpp): the emitter's play state, pool and pending burst, in no hash and no recording.
namespace ScriptEmitterBlock {

// The block as the context hands it out, over `registry`. The registry must outlive every call made through it (the engine builds it per update, on its stack).
SupersonicScriptEmitter Make(entt::registry& registry);

} // namespace ScriptEmitterBlock

} // namespace Supersonic

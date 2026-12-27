#pragma once

#include <entt/entt.hpp>

#include "core/ScriptPluginApi.h"

namespace Supersonic {

// The engine's side of SupersonicScriptEffects (script ABI 14.15, S27): playEffect and stopEffect, and 14.19's setOwner (the fog of war). A file of its own so that ScriptEngine.cpp only gains the one call that builds
// the block. The block carries only the registry; it is valid for as long as the registry is. The calls are queued (ScriptEngine::QueueEffect, QueueEffectStop and QueueEffectOwner) and applied in
// the `commands` step of the tick that asked.
namespace ScriptEffectsBlock {

SupersonicScriptEffects Make(entt::registry& registry);

} // namespace ScriptEffectsBlock

} // namespace Supersonic

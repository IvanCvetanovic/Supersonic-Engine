#pragma once

#include <entt/entt.hpp>

#include "core/ScriptPluginApi.h"

namespace Supersonic {

// The engine's side of SupersonicScriptProjectiles (script ABI 14.19, HP1): spawn, hitCount and hitAt. A file of its own so that ScriptEngine.cpp only gains the one call that builds the
// block. The block carries only the registry; it is valid for as long as the registry is. spawn is queued (ScriptEngine::QueueProjectile) and applied in the `commands` step of the tick that
// asked; the hits are ProjectileSystem::Hits of this tick.
namespace ScriptProjectilesBlock {

SupersonicScriptProjectiles Make(entt::registry& registry);

} // namespace ScriptProjectilesBlock

} // namespace Supersonic

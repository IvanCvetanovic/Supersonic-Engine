#pragma once

#include <entt/entt.hpp>

#include "core/ScriptPluginApi.h"

namespace Supersonic {

// The engine's side of SupersonicScriptDecals (script ABI 14.19, HP4): place, queued (ScriptEngine::QueueDecal, made by Decals::Place in the `commands` step of the tick that asked), and setMaxDistance, the
// DecalPool setting the renderer reads. A file of its own so that ScriptEngine.cpp only gains the one call that builds the block. The block carries only the registry; it is valid for as long as the registry is.
namespace ScriptDecalsBlock {

SupersonicScriptDecals Make(entt::registry& registry);

} // namespace ScriptDecalsBlock

} // namespace Supersonic

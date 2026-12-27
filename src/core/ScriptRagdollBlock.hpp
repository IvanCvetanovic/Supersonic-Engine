#pragma once

#include <entt/entt.hpp>

#include "core/ScriptPluginApi.h"

namespace Supersonic {

// The engine's side of SupersonicScriptRagdoll (script ABI 14.19, HP8): activate and deactivate, queued (ScriptEngine::QueueRagdoll, applied in the `commands` step of the tick that asked), and isRagdoll and
// isPartial over RagdollSystem. A file of its own so that ScriptEngine.cpp only gains the one call that builds the block. The block carries only the registry; it is valid for as long as the registry is.
namespace ScriptRagdollBlock {

SupersonicScriptRagdoll Make(entt::registry& registry);

} // namespace ScriptRagdollBlock

} // namespace Supersonic

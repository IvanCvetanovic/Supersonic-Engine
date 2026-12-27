#pragma once

#include <entt/entt.hpp>

#include "core/ScriptPluginApi.h"

namespace Supersonic {

// The engine's side of SupersonicScriptAim (script ABI 14.19, HP10): angles, look, kick, fire, direction and spread over PlayerAimSystem (core/PlayerAim.hpp). A file of its own so that
// ScriptEngine.cpp only gains the one call that builds the block. The block carries only the registry; it is valid for as long as the registry is. The calls act at once.
namespace ScriptAimBlock {

SupersonicScriptAim Make(entt::registry& registry);

} // namespace ScriptAimBlock

} // namespace Supersonic

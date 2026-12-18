#pragma once

#include <entt/entt.hpp>

#include "core/ScriptPluginApi.h"

namespace Supersonic {

// The engine's side of SupersonicScriptCamera (script ABI 14.14, S16): the four calls a script makes on the 2D camera rig. A file of its own so that ScriptEngine.cpp only
// gains the one call that builds the block. The block carries only the registry; it is valid for as long as the registry is.
namespace ScriptCameraBlock {

SupersonicScriptCamera Make(entt::registry& registry);

} // namespace ScriptCameraBlock

} // namespace Supersonic

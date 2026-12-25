#pragma once

#include <entt/entt.hpp>

#include "core/ScriptPluginApi.h"

namespace Supersonic {

// The engine's side of SupersonicScriptAnimationGraph (script ABI 14.17, HP13): the parameters and states of an animator that an animation graph drives
// (core/AnimationGraphSystem.hpp). The block carries only the registry; it is valid for as long as the registry is.
namespace ScriptAnimationGraphBlock {

SupersonicScriptAnimationGraph Make(entt::registry& registry);

} // namespace ScriptAnimationGraphBlock

} // namespace Supersonic

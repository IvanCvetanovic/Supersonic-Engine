#pragma once

#include <entt/entt.hpp>

#include "core/ScriptPluginApi.h"

namespace Supersonic {

// The engine's side of SupersonicScriptGlobals (script ABI 14.16, S19): the five calls on the globals store (core/GlobalState.hpp) and the scene load that says which kind it is. A file of its own so that
// ScriptEngine.cpp only gains the one call that builds the block. The block carries only the registry; it is valid for as long as the registry is. The store's calls act at once (they are the simulation's
// own state, in the pass's order); loadSceneMode is queued by the SceneManager to the end of the frame, as loadScene is.
namespace ScriptGlobalsBlock {

SupersonicScriptGlobals Make(entt::registry& registry);

} // namespace ScriptGlobalsBlock

} // namespace Supersonic

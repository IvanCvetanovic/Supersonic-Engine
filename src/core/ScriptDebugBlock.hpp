#pragma once

#include <entt/entt.hpp>

#include "core/ScriptPluginApi.h"
#include "core/WorldShapes.hpp"

namespace Supersonic {

struct DebugDrawStats;

// What the scripts of the LAST tick that ran scripts drew through SupersonicScriptDebug (script ABI 14.19, card S22a's step 6). In the registry's context and published by the windowed app ONLY, so a
// headless run has none and every call of the block does nothing. ScriptEngine::Update empties it before the first script of a tick, so a frame with no tick keeps the last one's lines and a frame with
// several shows only the last; the driver empties it where it empties the held debug contacts (Stop, a successful load). Nothing in it is in the state hash.
struct DebugTickLayer {
    WorldShapes shapes;
    bool depthTested{false};   // set by the script that draws and reset before each script; false is the overlay list, over the geometry
};

// The engine's side of the block. A file of its own so that ScriptEngine.cpp only gains the calls that build it and empty the layer. The block carries only the registry.
namespace ScriptDebugBlock {

SupersonicScriptDebug Make(entt::registry& registry);

// What the app does with the layer before DrawFrame: its lines go into the frame's shapes, `stats.scriptLines` says how many did and `stats.droppedVertices` gains what the frame's ceiling refused.
void AppendTo(const DebugTickLayer& layer, WorldShapes& frame, DebugDrawStats& stats);

} // namespace ScriptDebugBlock

} // namespace Supersonic

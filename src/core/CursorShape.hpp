#pragma once

#include "core/Input.hpp"
#include "imgui.h"

namespace Supersonic {

// Tells ImGui whether the engine owns the pointer's shape this frame (Input::CursorShapeIsEngineOwned), by the one flag its
// backends honour for it: ImGuiConfigFlags_NoMouseCursorChange. The vendored GLFW backend, run from NewFrame, otherwise writes
// GLFW_CURSOR_NORMAL over every mode but DISABLED (or HIDDEN when ImGui wants no cursor), which undid a Hidden pointer the engine
// had applied within the same frame and would release a Confined one. Called once an iteration, after InputPolling::ApplyCursorMode
// and before the renderer's NewImGuiFrame; set exactly when owned and CLEARED otherwise, so in Normal the editor keeps ImGui's own
// text caret and resize cursors. Returning to Normal hands the shape back: the backend invalidated its cached cursor on its early
// return, so it sets the arrow again on the next frame.
//
// `gameCursor` (HS21): the game's own cursor image is in place (core/CursorDriver.hpp), which the backend would otherwise replace with an arrow every frame.
inline void ApplyCursorShapeOwnership(ImGuiIO& io, bool gameCursor = false) {
    if (gameCursor || Input::CursorShapeIsEngineOwned()) {
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    } else {
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    }
}

} // namespace Supersonic

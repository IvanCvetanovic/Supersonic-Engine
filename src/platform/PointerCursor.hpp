#pragma once

#include <cstdint>

#include "core/MouseCursors.hpp"

namespace Supersonic {

class Window;

// The window system's side of the custom cursor (HS21, core/CursorDriver.hpp): the few things only the platform can say, and the hardware cursor where it has one.
//
// Desktop goes to GLFW. Android and iOS have no pointer of their own: there is no hardware cursor, the window is the screen, and the game's cursor is drawn over the
// picture at the last touch.
namespace PointerCursor {

bool HasHardwareCursors();

// The window's content scale (1 at 100%) and its framebuffer pixels per screen unit; 1 where the platform does not say.
float ContentScale(Window& window);
float FramebufferScale(Window& window);

// Whether the window has the focus and the pointer is over it, asked of the platform now rather than as the engine last recorded it.
bool Focused(Window& window);
bool Hovered(Window& window);

// A hardware cursor of this image, or 0 where the platform refuses (or has none).
uint64_t Create(const CursorImage& image);
void Destroy(uint64_t cursor);
// 0 gives the system's arrow back.
void Show(Window& window, uint64_t cursor);

} // namespace PointerCursor

} // namespace Supersonic

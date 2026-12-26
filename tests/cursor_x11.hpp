#pragma once

// The X server, as cursor_host asks it: where the pointer goes and which cursor image the server shows there. A unit of its own because Xlib's headers define
// words (None, Status, Bool) that the engine's headers use.

#include <cstdint>
#include <vector>

struct XCursorShot {
    bool ok{false};
    uint32_t width{0};
    uint32_t height{0};
    uint32_t hotX{0};
    uint32_t hotY{0};
    std::vector<uint8_t> rgba;   // straight alpha, row major from the top
};

// Puts the pointer in the middle of the largest visible window on the screen. False where there is no X server or no Xlib.
bool XWarpToLargestWindow();

// The cursor the server is showing under the pointer now (XFixes). ok is false where it cannot be read.
XCursorShot XReadCursor();

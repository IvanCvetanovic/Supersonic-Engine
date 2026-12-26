#include "cursor_x11.hpp"

// Only a Linux build with the Xlib and XFixes headers can ask; anywhere else the host says it could not look. The libraries are opened at run time, so that the
// build needs no link to them.
#if defined(__linux__) && __has_include(<X11/Xlib.h>) && __has_include(<X11/extensions/Xfixes.h>)

#include <X11/Xlib.h>
#include <X11/extensions/Xfixes.h>
#include <dlfcn.h>

namespace {

struct Calls {
    Display* (*openDisplay)(const char*){nullptr};
    int (*closeDisplay)(Display*){nullptr};
    Window (*defaultRoot)(Display*){nullptr};
    Status (*queryTree)(Display*, Window, Window*, Window*, Window**, unsigned int*){nullptr};
    Status (*getAttributes)(Display*, Window, XWindowAttributes*){nullptr};
    int (*warpPointer)(Display*, Window, Window, int, int, unsigned int, unsigned int, int, int){nullptr};
    int (*sync)(Display*, Bool){nullptr};
    int (*freeData)(void*){nullptr};
    XFixesCursorImage* (*cursorImage)(Display*){nullptr};
    bool ready{false};
};

const Calls& calls() {
    static const Calls loaded = [] {
        Calls c;
        void* x11 = dlopen("libX11.so.6", RTLD_NOW | RTLD_GLOBAL);
        void* fixes = dlopen("libXfixes.so.3", RTLD_NOW | RTLD_GLOBAL);
        if (x11 == nullptr || fixes == nullptr) return c;
        c.openDisplay = reinterpret_cast<decltype(c.openDisplay)>(dlsym(x11, "XOpenDisplay"));
        c.closeDisplay = reinterpret_cast<decltype(c.closeDisplay)>(dlsym(x11, "XCloseDisplay"));
        c.defaultRoot = reinterpret_cast<decltype(c.defaultRoot)>(dlsym(x11, "XDefaultRootWindow"));
        c.queryTree = reinterpret_cast<decltype(c.queryTree)>(dlsym(x11, "XQueryTree"));
        c.getAttributes = reinterpret_cast<decltype(c.getAttributes)>(dlsym(x11, "XGetWindowAttributes"));
        c.warpPointer = reinterpret_cast<decltype(c.warpPointer)>(dlsym(x11, "XWarpPointer"));
        c.sync = reinterpret_cast<decltype(c.sync)>(dlsym(x11, "XSync"));
        c.freeData = reinterpret_cast<decltype(c.freeData)>(dlsym(x11, "XFree"));
        c.cursorImage = reinterpret_cast<decltype(c.cursorImage)>(dlsym(fixes, "XFixesGetCursorImage"));
        c.ready = c.openDisplay && c.closeDisplay && c.defaultRoot && c.queryTree && c.getAttributes && c.warpPointer && c.sync && c.freeData && c.cursorImage;
        return c;
    }();
    return loaded;
}

} // namespace

bool XWarpToLargestWindow() {
    const Calls& c = calls();
    if (!c.ready) return false;
    Display* display = c.openDisplay(nullptr);
    if (display == nullptr) return false;
    const Window root = c.defaultRoot(display);
    Window rootOut = 0;
    Window parent = 0;
    Window* children = nullptr;
    unsigned int count = 0;
    long best = 0;
    int x = 0;
    int y = 0;
    if (c.queryTree(display, root, &rootOut, &parent, &children, &count) != 0) {
        for (unsigned int i = 0; i < count; ++i) {
            XWindowAttributes attributes{};
            if (c.getAttributes(display, children[i], &attributes) == 0 || attributes.map_state != IsViewable) continue;
            const long area = static_cast<long>(attributes.width) * attributes.height;
            if (area > best) {
                best = area;
                x = attributes.x + attributes.width / 2;
                y = attributes.y + attributes.height / 2;
            }
        }
        if (children != nullptr) c.freeData(children);
    }
    if (best > 0) c.warpPointer(display, 0, root, 0, 0, 0, 0, x, y);
    c.sync(display, False);
    c.closeDisplay(display);
    return best > 0;
}

XCursorShot XReadCursor() {
    XCursorShot shot;
    const Calls& c = calls();
    if (!c.ready) return shot;
    Display* display = c.openDisplay(nullptr);
    if (display == nullptr) return shot;
    c.sync(display, False);
    if (XFixesCursorImage* image = c.cursorImage(display)) {
        shot.ok = true;
        shot.width = image->width;
        shot.height = image->height;
        shot.hotX = image->xhot;
        shot.hotY = image->yhot;
        shot.rgba.resize(size_t{shot.width} * shot.height * 4);
        for (size_t i = 0; i < size_t{shot.width} * shot.height; ++i) {
            // Premultiplied ARGB in the low 32 bits of a long.
            const unsigned long pixel = image->pixels[i];
            const unsigned alpha = (pixel >> 24) & 0xFF;
            const auto straight = [alpha](unsigned long channel) {
                return static_cast<uint8_t>(alpha == 0 ? 0 : ((channel & 0xFF) * 255 + alpha / 2) / alpha);
            };
            shot.rgba[i * 4] = straight(pixel >> 16);
            shot.rgba[i * 4 + 1] = straight(pixel >> 8);
            shot.rgba[i * 4 + 2] = straight(pixel);
            shot.rgba[i * 4 + 3] = static_cast<uint8_t>(alpha);
        }
        c.freeData(image);
    }
    c.closeDisplay(display);
    return shot;
}

#else

bool XWarpToLargestWindow() { return false; }
XCursorShot XReadCursor() { return {}; }

#endif

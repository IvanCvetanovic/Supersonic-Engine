#include "platform/PointerCursor.hpp"

#include <algorithm>

#include "core/Input.hpp"
#include "platform/Window.hpp"
#include "platform/WindowBackend.hpp"

#if SUPERSONIC_WINDOW_GLFW
#include <GLFW/glfw3.h>
#endif

namespace Supersonic {
namespace PointerCursor {

#if SUPERSONIC_WINDOW_GLFW

bool HasHardwareCursors() { return true; }

float ContentScale(Window& window) {
    float x = 1.0f;
    float y = 1.0f;
    if (GLFWwindow* native = window.GetNativeWindow()) glfwGetWindowContentScale(native, &x, &y);
    return std::max(x, y);
}

float FramebufferScale(Window& window) {
    GLFWwindow* native = window.GetNativeWindow();
    if (!native) return 1.0f;
    int width = 0;
    int height = 0;
    int framebufferWidth = 0;
    int framebufferHeight = 0;
    glfwGetWindowSize(native, &width, &height);
    glfwGetFramebufferSize(native, &framebufferWidth, &framebufferHeight);
    return width > 0 && framebufferWidth > 0 ? static_cast<float>(framebufferWidth) / static_cast<float>(width) : 1.0f;
}

bool Focused(Window& window) {
    GLFWwindow* native = window.GetNativeWindow();
    return native && glfwGetWindowAttrib(native, GLFW_FOCUSED) == GLFW_TRUE;
}

bool Hovered(Window& window) {
    GLFWwindow* native = window.GetNativeWindow();
    return native && glfwGetWindowAttrib(native, GLFW_HOVERED) == GLFW_TRUE;
}

uint64_t Create(const CursorImage& image) {
    if (image.width == 0 || image.height == 0 || image.rgba.size() != size_t{image.width} * image.height * 4) return 0;
    // GLFW reads the pixels and copies them; its structure is not const.
    GLFWimage pixels;
    pixels.width = static_cast<int>(image.width);
    pixels.height = static_cast<int>(image.height);
    pixels.pixels = const_cast<unsigned char*>(image.rgba.data());
    GLFWcursor* cursor = glfwCreateCursor(&pixels, static_cast<int>(image.hotX), static_cast<int>(image.hotY));
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(cursor));
}

void Destroy(uint64_t cursor) {
    if (cursor != 0) glfwDestroyCursor(reinterpret_cast<GLFWcursor*>(static_cast<uintptr_t>(cursor)));
}

void Show(Window& window, uint64_t cursor) {
    if (GLFWwindow* native = window.GetNativeWindow()) glfwSetCursor(native, reinterpret_cast<GLFWcursor*>(static_cast<uintptr_t>(cursor)));
}

#else

bool HasHardwareCursors() { return false; }
float ContentScale(Window&) { return 1.0f; }
float FramebufferScale(Window&) { return 1.0f; }
bool Focused(Window&) { return Input::WindowFocused(); }
bool Hovered(Window&) { return true; }
uint64_t Create(const CursorImage&) { return 0; }
void Destroy(uint64_t) {}
void Show(Window&, uint64_t) {}

#endif

} // namespace PointerCursor
} // namespace Supersonic

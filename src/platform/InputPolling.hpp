#pragma once

#include "core/Input.hpp"
#include "platform/WindowBackend.hpp"

namespace Supersonic {

class Window;

// Reads the real devices into a RawInputState and hands it to Input.
//
// Separate from Input itself so the mapping and edge detection can be tested
// without a window: this file is the only one that touches GLFW, and no test
// target links it.
class InputPolling {
public:
    // Once per frame, before anything queries input.
    static void Poll(Window& window);

    // Puts the window into the cursor mode Input has settled on.
    //
    // Separate from Poll, and called EARLIER in the frame - straight after
    // glfwPollEvents, before ImGui's new frame. ImGui reads the cursor position
    // itself, and under a locked pointer GLFW reports unbounded virtual
    // coordinates that neither ImGui backend callback guards against; applying
    // the mode after ImGui had already sampled would leave the two disagreeing
    // about where the pointer is for a frame.
    //
    // Reports whether the window has focus into Input on the way, because
    // losing focus is the guaranteed way out of a locked pointer.
    //
    // `hidePointer` (HS21): the engine is drawing a cursor of the game's where the system's would be, so a Normal pointer is applied as Hidden. It is not the game's
    // request and is not logged as one; a Locked, Hidden or Confined pointer is as it was.
    static void ApplyCursorMode(Window& window, bool hidePointer = false);

    // How many times ApplyCursorMode found the window holding a cursor mode other than the one the engine last applied: something
    // else wrote it. The engine applies once and remembers (glfwSetInputMode is not free), so before this it could not know. Each
    // occurrence is put right at once, the first is logged as a warning, and the app logs the total when the run ends. Zero on a
    // run where nothing else owns the cursor, and that is the claim to check: ImGui's GLFW backend writes the mode every frame
    // from ImGui_ImplGlfw_NewFrame unless told not to (ImGuiConfigFlags_NoMouseCursorChange), and an engine that applies a Hidden
    // pointer once and never looks again would not see it undone.
    static int CursorModeOverrides();

    // Registers the callbacks for the input GLFW does not let you poll.
    //
    // Must run BEFORE ImGui's GLFW backend is initialised. That backend keeps
    // whatever callback it displaces and calls it first on every event, so
    // installed before it both get everything; installed after it, ours
    // silently REPLACES ImGui's and every text box in the editor stops
    // accepting characters, with nothing anywhere reporting why. There is no
    // way to make that a compile error, so this logs one if it finds a callback
    // already installed.
    static void InstallCallbacks(Window& window);

    // Scroll and characters arrive by callback rather than as pollable state,
    // accumulate here, and are drained into the snapshot by the next Poll.
    static void AccumulateScroll(float delta);
    static void AccumulateCharacter(unsigned int codepoint);

#if SUPERSONIC_WINDOW_GLFW
    // Whether Poll also reports a key or mouse button that went down since the last one and is up
    // again, as down for that one snapshot (core/Input.hpp's PressLatch). Off, the default, a
    // snapshot is the levels GLFW holds when it is taken, except the first one after it is turned
    // off. SupersonicApp turns it on while a frame-rate limit is in force. Desktop only: the phones'
    // backends always report such a press.
    static void SetKeepShortPresses(bool keep);

    // From the key and button callbacks, drained or dropped by the next Poll.
    static void AccumulateKeyPress(int key);
    static void AccumulateMouseButtonPress(int button);
#endif
};

} // namespace Supersonic

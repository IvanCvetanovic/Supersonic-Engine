// A host that runs the real SupersonicApp with a custom cursor (card HS21). The suite holds the table, the plan and the driver against a fake platform; what it cannot say is
// whether the platform is given the image, whether the drawn one lands on the pointer, and what either looks like on a screen.
//
//   cursor_host --scene assets/scenes/MainScene.scene --frames 45 --fixed-step --window 640x360 [--screenshot-ui shot.png]
//   SUPERSONIC_CURSOR_HOST_MODE=hardware    hardware | software | hidden | confined | confined-software | none
//   SUPERSONIC_CURSOR_HOST_CURSOR=attack    move | attack | build | blocked (the built-in command cursors), or a name the game defines
//   SUPERSONIC_CURSOR_HOST_RELEASE=1        hands the arrow back at tick 25 and looks again
//
// Run it as a packaged game (a copy beside a game.manifest saying "Game": true), so that the game view is the whole window. At tick 3 it warps the pointer into the middle of
// its window (X11 only: elsewhere move the mouse there yourself), at tick 20 it prints one line of what the engine reports and what the X server shows, and on a real screen
// the pointer is there for the eyes. It asserts nothing and is not in ctest; tools/verify-cursor-host.sh reads its lines.
//
//   [CursorHost] shown path=hardware pointer=320,180 cursor=32x32 hot=16,16 is=attack

#include "cursor_x11.hpp"

#include "core/EngineLayer.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/MouseCursors.hpp"
#include "core/SupersonicApp.hpp"
#include "core/WindowControl.hpp"
#include "imgui.h"

#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <string>
#include <utility>

namespace {

// getenv is what MSVC calls unsafe (C4996, an error under /WX), so the Windows branch asks the other way.
std::string envText(const char* name, const char* fallback) {
#ifdef _WIN32
    std::string out;
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, name) == 0 && text != nullptr) out = text;
    std::free(text);
#else
    const char* text = std::getenv(name);
    const std::string out = text != nullptr ? text : "";
#endif
    return !out.empty() ? out : std::string(fallback);
}

const char* pathName(Supersonic::CursorPath path) {
    switch (path) {
    case Supersonic::CursorPath::Hardware: return "hardware";
    case Supersonic::CursorPath::Software: return "software";
    case Supersonic::CursorPath::Off: break;
    }
    return "off";
}

// Which of the command cursors the server is showing, "blank" for nothing to see, "other" otherwise (the system's arrow).
std::string whichCursor(const XCursorShot& shot) {
    using namespace Supersonic;
    if (!shot.ok) return "unread";
    bool blank = true;
    for (size_t i = 3; i < shot.rgba.size(); i += 4) blank = blank && shot.rgba[i] <= 1;
    if (blank) return "blank";
    for (const CommandCursor kind : {CommandCursor::Move, CommandCursor::Attack, CommandCursor::Build, CommandCursor::Blocked}) {
        const CursorImage image = CommandCursorImage(kind);
        if (shot.width == image.width && shot.height == image.height && shot.hotX == image.hotX && shot.hotY == image.hotY && shot.rgba == image.rgba) {
            return CommandCursorName(kind);
        }
    }
    return "other";
}

class CursorLayerHost final : public Supersonic::EngineLayer {
public:
    CursorLayerHost(std::string mode, std::string cursor, bool release) : m_mode(std::move(mode)), m_cursor(std::move(cursor)), m_release(release) {}
    const char* Name() const override { return "Cursor"; }

    void OnUpdate(entt::registry& registry, float) override {
        using namespace Supersonic;
        const auto* found = registry.ctx().find<WindowControl*>();
        if (found == nullptr || *found == nullptr) return;
        WindowControl& window = **found;
        const long tick = ++m_tick;
        if (tick == 1) {
            DefineCommandCursors(window.Cursors());
            if (m_mode != "none") window.UseCursor(m_cursor);
            window.SetSoftwareCursor(m_mode == "software" || m_mode == "confined-software");
            if (m_mode == "hidden") Input::SetCursorMode(CursorMode::Hidden);
            if (m_mode == "confined" || m_mode == "confined-software") Input::SetCursorMode(CursorMode::Confined);
        }
        if (tick == 3 && !XWarpToLargestWindow()) std::cout << "[CursorHost] the pointer could not be moved here: move it onto the window" << std::endl;
        // Something in the UI asks for another pointer (a text field's caret): while the game's cursor is in place, ImGui is told not to write it, and it must still be there
        // when it is read. A tick runs inside ImGui's frame, so the next NewFrame is where the backend would act on this.
        if (tick >= 6 && tick <= 18) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
        if (tick == 20) report("shown", window);
        if (m_release && tick == 25) window.UseCursor("");
        if (m_release && tick == 40) report("released", window);
    }

private:
    void report(const char* when, const Supersonic::WindowControl& window) {
        const XCursorShot shot = XReadCursor();
        const glm::vec2 pointer = Supersonic::Input::MousePosition();
        std::cout << "[CursorHost] " << when << " path=" << pathName(window.CursorPathInForce()) << " pointer=" << static_cast<int>(pointer.x) << ","
                  << static_cast<int>(pointer.y) << " cursor=" << shot.width << "x" << shot.height << " hot=" << shot.hotX << "," << shot.hotY << " is=" << whichCursor(shot)
                  << std::endl;
    }

    std::string m_mode;
    std::string m_cursor;
    bool m_release;
    long m_tick{0};
};

} // namespace

int main(int argc, char** argv) {
    using namespace Supersonic;
    const auto options = LaunchOptions::Parse(argc, argv);
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return EXIT_FAILURE;
    }
    try {
        SupersonicApp app(options);
        app.PushLayer(std::make_unique<CursorLayerHost>(envText("SUPERSONIC_CURSOR_HOST_MODE", "hardware"), envText("SUPERSONIC_CURSOR_HOST_CURSOR", "attack"),
                                                        envText("SUPERSONIC_CURSOR_HOST_RELEASE", "") == "1"));
        app.Run();
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

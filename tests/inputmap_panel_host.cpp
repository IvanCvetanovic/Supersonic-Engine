// A host that runs the real SupersonicApp in EDIT mode with the editor's INPUT MAP PANEL open on a map (card S12, stage D), so that a scripted
// run can put the panel in front of ImGui's own Vulkan backend and a person (or --screenshot-ui) can look at it.
//
// WHY IT EXISTS. The panel's rules (what a heard control becomes in an axis, when the file on disk replaces the copy, what Save refuses) are held
// by tests/test_inputmap.cpp, and its ImGui layer by the same suite through a headless context; whether it draws on the real window, with the
// editor's fonts and docking, is something only a run of the editor can say. A hidden window has no pointer, so this shows the panel at rest:
// dragging a slider, pressing Rebind and pressing a control are a person's (docs/planning/2026-12-09-s12-local-handoff.md has the checklist).
//
//   inputmap_panel_host [every engine argument: --hidden --frames N --fixed-step --window WxH --screenshot-ui shot.png ...]
//   SUPERSONIC_INPUTMAP_HOST_FILE=<path>   the map to open (default assets/input/default.inputmap)
//   SUPERSONIC_INPUTMAP_HOST_LISTEN=1       start with the first action's first source listening, so the prompt is in the picture
//   SUPERSONIC_INPUTMAP_HOST_PADS=1         start with the Pads section (the live monitor) open; with no pad it shows four free slots
//   SUPERSONIC_INPUTMAP_HOST_FAKE_PAD=1     feed the input snapshot a pad of its own each frame (a stick pushed up and right, one inside its dead zone, a trigger
//                                           half pulled, A and the right bumper held) so that the monitor has something to draw; needs a window that is NOT --hidden
//                                           (a hidden run ignores live devices, and this is one) and a --scene (a layer's OnUpdate runs in Play)
//
// NOT a suite: nothing here asserts, and it is not in ctest.

#include "core/EngineLayer.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SupersonicApp.hpp"
#include "editor/EditorLayer.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <string>

namespace {

std::string envText(const char* name, const char* fallback) {
#ifdef _WIN32
    std::string out;
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, name) == 0 && text != nullptr) out = text;
    std::free(text);
    return out.empty() ? std::string(fallback) : out;
#else
    const char* value = std::getenv(name);
    return value != nullptr && *value != '\0' ? std::string(value) : std::string(fallback);
#endif
}

// A pad that is not there, put in the snapshot after the polling layer read the devices.
class FakePadLayer final : public Supersonic::EngineLayer {
public:
    const char* Name() const override { return "FakePad"; }
    void OnUpdate(entt::registry&, float) override {
        using namespace Supersonic;
        RawInputState state;
        RawPadState& pad = state.pads[0];
        pad.connected = true;
        pad.canRumble = true;
        pad.deviceId = 1;
        pad.axes[Pad::LeftX] = 0.55f;
        pad.axes[Pad::LeftY] = -0.8f;
        pad.axes[Pad::RightX] = 0.1f;
        pad.axes[Pad::RightY] = 0.05f;
        pad.axes[Pad::LeftTrigger] = -1.0f;
        pad.axes[Pad::RightTrigger] = 0.2f;
        pad.buttons[Pad::A] = true;
        pad.buttons[Pad::RightBumper] = true;
        Input::Update(state);
    }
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
        EditorLayer& editor = *app.Editor();
        const std::string file = envText("SUPERSONIC_INPUTMAP_HOST_FILE", "assets/input/default.inputmap");
        if (!editor.OpenInputMap(file)) {
            std::cerr << "[Host] the map " << file << " did not open" << std::endl;
            return EXIT_FAILURE;
        }
        if (envText("SUPERSONIC_INPUTMAP_HOST_LISTEN", "0") == "1") editor.GetInputMapPanel().Listen(false, 0, 0, SourcePart::Whole);
        if (envText("SUPERSONIC_INPUTMAP_HOST_PADS", "0") == "1") editor.GetInputMapPanel().SetPadMonitorOpen(true);
        if (envText("SUPERSONIC_INPUTMAP_HOST_FAKE_PAD", "0") == "1") app.PushLayer(std::make_unique<FakePadLayer>());
        app.Run();
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

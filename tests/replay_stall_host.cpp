// A host that runs the real SupersonicApp with one layer that no game would write: it PAUSES THE
// GAME FROM OnUpdate, forever, once the simulation has reached a tick.
//
// WHY IT EXISTS. The time dial refuses a pause asked for inside a tick (no tick runs while paused, so
// nothing in a tick could ever resume), which leaves one way to strand a replay: per-frame code - a
// layer's OnUpdate, which runs once per frame - pausing from simulation state ("the player died") with
// nothing to resume it, and a --hidden replay has no live device to do that. The run would stop
// advancing and end as "Replay reproduced X of N" with exit status 0: a verification that passes
// without checking most of what it was asked to. SupersonicApp now counts the frames a replay
// has been stopped for and fails the run with its own message. That is app wiring, which no suite
// can construct (it needs a window and a device), so this is the smallest host that runs it for real:
// tools/verify-replay-stall.sh records a short run with the engine and replays it through this.
//
//   replay_stall_host [every engine argument: --hidden --frames N --fixed-step --scene ... --replay f]
//   SUPERSONIC_STALL_AT_TICK=N     pause from OnUpdate once the simulation tick reaches N
//                                  (unset, or 0, never: the control that must pass)
//   SUPERSONIC_STALL_RESUME_KEY=1  A PAUSE MENU FOR A PERSON, not part of any scripted check: the pause above ends
//                                  when Space is pressed (read in OnUpdate, which runs while the game is paused:
//                                  that is what a pause menu is), and the layer then reports, from OnFixedUpdate, every
//                                  tick whose input shows Space as pressed. The press that RESUMED must not be one
//                                  of them (a paused game drops the input queued meanwhile, so a key made in a menu
//                                  does not reach the world when it closes); a press made while the game is running
//                                  must be reported once (the control: the probe can see a press at all). Run windowed
//                                  with a scene (--scene starts Play) and no --frames, and press Space.
//
// It returns what the engine's own main() does for a replay: non-zero when it diverged, and
// non-zero when it stalled (LaunchOptions::ReplayFailure, the call main() makes).

#include "core/EngineLayer.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SimulationClock.hpp"
#include "core/SupersonicApp.hpp"
#include "core/TimeControl.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <string>

namespace {

class PauseFromUpdateLayer final : public Supersonic::EngineLayer {
public:
    PauseFromUpdateLayer(unsigned long long stallAtTick, bool resumeOnKey)
        : m_stallAtTick(stallAtTick), m_resumeOnKey(resumeOnKey) {}
    const char* Name() const override { return "PauseFromUpdate"; }

    void OnAttach(entt::registry&) override {
        if (m_resumeOnKey) Supersonic::Input::BindActionKey(kProbe, Supersonic::Key::Space);
    }

    // Per frame, which is the only place a pause is accepted: the decision reads simulation state
    // (the clock's tick), as "the player died" would, and nothing here ever resumes it - unless a person
    // asked for the pause menu (SUPERSONIC_STALL_RESUME_KEY), which resumes once, on Space.
    void OnUpdate(entt::registry& registry, float) override {
        if (m_stallAtTick == 0) return;
        auto& dial = Supersonic::TimeControl::Get(registry);
        if (m_resumeOnKey && m_paused && Supersonic::Input::WasPressed(kProbe)) {
            dial.SetPaused(false);
            m_paused = false;
            m_resumed = true;
            const auto* clock = registry.ctx().find<Supersonic::SimulationClock>();
            std::cout << "[Host] Space pressed in OnUpdate while paused: resumed at tick "
                      << (clock != nullptr ? clock->tick : 0) << ". No tick below should report that press." << std::endl;
            return;
        }
        if (m_resumed) return;
        const auto* clock = registry.ctx().find<Supersonic::SimulationClock>();
        if (clock != nullptr && clock->tick >= m_stallAtTick) {
            if (!m_paused && m_resumeOnKey) {
                std::cout << "[Host] Paused from OnUpdate at tick " << clock->tick << ". Press Space to resume." << std::endl;
            }
            m_paused = true;
            dial.SetPaused(true);
        }
    }

    // What a tick was handed: a press edge on Space. Read only when the pause menu is asked for.
    void OnFixedUpdate(entt::registry& registry, float) override {
        if (!m_resumeOnKey || !Supersonic::Input::TickWasPressed(kProbe)) return;
        const auto* clock = registry.ctx().find<Supersonic::SimulationClock>();
        std::cout << "[Host] tick " << (clock != nullptr ? clock->tick : 0) << " was handed a Space press"
                  << (m_resumed ? "" : " (the game has not been paused yet: the control)") << "." << std::endl;
    }

private:
    static constexpr const char* kProbe = "HostProbe";
    unsigned long long m_stallAtTick;
    bool m_resumeOnKey;
    bool m_paused{false};
    bool m_resumed{false};
};

} // namespace

int main(int argc, char** argv) {
    const auto options = Supersonic::LaunchOptions::Parse(argc, argv);
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return EXIT_FAILURE;
    }
    // The tick to pause at. getenv is what MSVC calls unsafe (C4996, an error under /WX), so the Windows branch asks
    // the CRT for a copy, as tests/DeviceFixture.hpp does for its switches.
    unsigned long long stallAt = 0;
#ifdef _WIN32
    {
        char* text = nullptr;
        size_t length = 0;
        if (_dupenv_s(&text, &length, "SUPERSONIC_STALL_AT_TICK") == 0 && text != nullptr) {
            stallAt = std::strtoull(text, nullptr, 10);
        }
        std::free(text);
    }
#else
    if (const char* text = std::getenv("SUPERSONIC_STALL_AT_TICK")) stallAt = std::strtoull(text, nullptr, 10);
#endif

    bool resumeOnKey = false;
#ifdef _WIN32
    {
        char* text = nullptr;
        size_t length = 0;
        if (_dupenv_s(&text, &length, "SUPERSONIC_STALL_RESUME_KEY") == 0 && text != nullptr) resumeOnKey = text[0] == '1';
        std::free(text);
    }
#else
    if (const char* text = std::getenv("SUPERSONIC_STALL_RESUME_KEY")) resumeOnKey = text[0] == '1';
#endif

    try {
        Supersonic::SupersonicApp app(options);
        app.PushLayer(std::make_unique<PauseFromUpdateLayer>(stallAt, resumeOnKey));
        app.Run();
        // The very call the engine's own main() makes, so the exit status below is the one a real run gets.
        if (const std::string failure = Supersonic::LaunchOptions::ReplayFailure(app.ReplayDiverged(), app.ReplayStalled());
            !failure.empty()) {
            std::cerr << "[Host] " << failure << "; failing the run." << std::endl;
            return EXIT_FAILURE;
        }
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

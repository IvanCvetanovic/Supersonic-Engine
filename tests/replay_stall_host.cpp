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
//
// It returns what the engine's own main() does for a replay: non-zero when it diverged, and
// non-zero when it stalled.

#include "core/EngineLayer.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SimulationClock.hpp"
#include "core/SupersonicApp.hpp"
#include "core/TimeControl.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>

namespace {

class PauseFromUpdateLayer final : public Supersonic::EngineLayer {
public:
    explicit PauseFromUpdateLayer(unsigned long long stallAtTick) : m_stallAtTick(stallAtTick) {}
    const char* Name() const override { return "PauseFromUpdate"; }

    // Per frame, which is the only place a pause is accepted: the decision reads simulation state
    // (the clock's tick), as "the player died" would, and nothing here ever resumes it.
    void OnUpdate(entt::registry& registry, float) override {
        if (m_stallAtTick == 0) return;
        const auto* clock = registry.ctx().find<Supersonic::SimulationClock>();
        if (clock != nullptr && clock->tick >= m_stallAtTick) {
            Supersonic::TimeControl::Get(registry).SetPaused(true);
        }
    }

private:
    unsigned long long m_stallAtTick;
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

    try {
        Supersonic::SupersonicApp app(options);
        app.PushLayer(std::make_unique<PauseFromUpdateLayer>(stallAt));
        app.Run();
        if (app.ReplayDiverged()) {
            std::cerr << "[Host] The replay did not reproduce; failing the run." << std::endl;
            return EXIT_FAILURE;
        }
        if (app.ReplayStalled()) {
            std::cerr << "[Host] The replay stopped advancing and was failed, as the engine's own main() does." << std::endl;
            return EXIT_FAILURE;
        }
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

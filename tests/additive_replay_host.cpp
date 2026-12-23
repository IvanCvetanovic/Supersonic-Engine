// THE ADDITIVE REPLAY HOST (X4): the engine with one layer that loads and unloads ADDITIVE scenes at fixed ticks of the run, so that a recording of a world that holds two of them at once can be
// made, replayed and pinned (tools/check.sh replay through the windowed app, headless through RunHeadless, both through tools/verify-replay.sh). Not a suite. Same arguments as SupersonicEngine;
// with --headless it is SupersonicHeadless.
//
//   additive_replay_host [the engine's arguments: --scene S --frames N | --replay F ... [--headless]]
//   SUPERSONIC_ADDITIVE_OFF=1   the same program that loads nothing: the control. Its checkpoints must NOT be the pinned ones, or the pin would not be a pin of the additive world.
//
// No script or plugin ABI call asks for an additive scene (core/SceneManager.hpp: RequestAdditive is C++'s), so a layer is what does it, as a game's would, and every request is applied at the end
// of the frame after its tick and written in the recording as a `load <tick> additive <id> <path>` or `unload <tick> <id>` line, which a replay checks. The layer counts the clock's ticks, which is
// simulation state, so a replay asks for the same scene on the same tick. The schedule, over tests/smoke/additive_base.scene:
//     tick 10    the room as scene 1
//     tick 50    the room again as scene 2 (its ids are the first copy's and are renumbered)
//     tick 90    scene 1 is unloaded
//     tick 100   the room a third time as scene 3
// so the checkpoints of ticks 60, 120 and 180 each hold two additive scenes and not the same two.

#include "core/EngineLayer.hpp"
#include "core/HeadlessRun.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SceneManager.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/SupersonicApp.hpp"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <memory>
#include <string>

namespace {

constexpr const char* kRoom = "tests/smoke/additive_room.scene";

bool switchedOff() {
#ifdef _WIN32
    char* text = nullptr;
    size_t length = 0;
    const bool set = _dupenv_s(&text, &length, "SUPERSONIC_ADDITIVE_OFF") == 0 && text != nullptr;
    std::free(text);
    return set;
#else
    return std::getenv("SUPERSONIC_ADDITIVE_OFF") != nullptr;
#endif
}

class AdditiveLayer final : public Supersonic::EngineLayer {
public:
    const char* Name() const override { return "AdditiveScenes"; }

    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<Supersonic::SimulationClock>();
        auto* const* manager = registry.ctx().find<Supersonic::SceneManager*>();
        if (clock == nullptr || manager == nullptr || *manager == nullptr) return;
        switch (clock->tick) {
            case 10: (*manager)->RequestAdditive(kRoom, 1); break;
            case 50: (*manager)->RequestAdditive(kRoom, 2); break;
            case 90: (*manager)->RequestUnload(1); break;
            case 100: (*manager)->RequestAdditive(kRoom, 3); break;
            default: break;
        }
    }
};

} // namespace

int main(int argc, char** argv) {
    const auto options = Supersonic::LaunchOptions::Parse(argc, argv);
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return Supersonic::LaunchOptions::UsageErrorExit(argc, argv);
    }
    const bool additive = !switchedOff();

    if (options.headless) {
        Supersonic::HeadlessAttach attach;
        if (additive) attach = [](Supersonic::SimulationHost& host) { host.PushLayer(std::make_unique<AdditiveLayer>()); };
        return Supersonic::RunHeadless(options, nullptr, attach);
    }
    try {
        Supersonic::SupersonicApp app(options);
        if (additive) app.PushLayer(std::make_unique<AdditiveLayer>());
        app.Run();
        // The very call the engine's own main() makes, so the exit status below is the one a real run gets.
        if (const std::string failure = Supersonic::LaunchOptions::ReplayFailure(app.ReplayDiverged(), app.ReplayStalled()); !failure.empty()) {
            std::cerr << "[Host] " << failure << "; failing the run." << std::endl;
            return EXIT_FAILURE;
        }
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

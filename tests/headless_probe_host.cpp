// THE HEADLESS PROBE HOST (HU17, C6): a program that runs RunHeadless with one layer that does what a game's code could do to a run, so that the exit-code table of a headless
// run is read off REAL PROCESSES (an exit status is what a script sees, and no unit case can see it). Not a suite. Same arguments as SupersonicHeadless.
//
//   headless_probe_host [the engine's arguments: --scene S --frames N | --replay F ...]    (--headless is added)
//   SUPERSONIC_PROBE=<what>   quit@<tick>         the game quits (Application::RequestQuit) from OnFixedUpdate when the clock reaches the tick: `short` (exit 1)
//                             stall@<tick>        a layer's OnUpdate pauses the game and nothing resumes it: a replay `stalled` (exit 1)
//                             throw-attach        a layer's OnAttach throws a std::runtime_error: `[Headless] fatal:` (exit 2)
//                             throw-tick@<tick>   a layer's OnFixedUpdate throws at the tick: exit 2
//                             throw-int@<tick>    ... something that is not a std::exception: `unknown exception` (exit 2)
//                             throw-detach        a layer's OnDetach throws a std::runtime_error, which used to be std::terminate AFTER the result line (exit 134): `[Headless] fatal:`, exit 2, no result line
//                             (unset: no layer, which is SupersonicHeadless itself)
//
// It returns what RunHeadless returns, and 2 for a probe it does not know.

#include "core/Application.hpp"
#include "core/EngineLayer.hpp"
#include "core/HeadlessRun.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/TimeControl.hpp"

#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::string envText(const char* name) {
#ifdef _WIN32
    std::string out;
    char* text = nullptr;
    size_t length = 0;
    if (_dupenv_s(&text, &length, name) == 0 && text != nullptr) out = text;
    std::free(text);
    return out;
#else
    const char* text = std::getenv(name);
    return text != nullptr ? text : "";
#endif
}

enum class Kind { Quit, Stall, ThrowInAttach, ThrowInTick, ThrowInt, ThrowInDetach };

class ProbeLayer final : public Supersonic::EngineLayer {
public:
    ProbeLayer(Kind kind, unsigned long long tick) : m_kind(kind), m_tick(tick) {}
    const char* Name() const override { return "HeadlessProbe"; }

    void OnAttach(entt::registry&) override {
        if (m_kind == Kind::ThrowInAttach) throw std::runtime_error("the probe's OnAttach threw");
    }
    void OnDetach(entt::registry&) override {
        if (m_kind == Kind::ThrowInDetach) throw std::runtime_error("the probe's OnDetach threw");
    }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<Supersonic::SimulationClock>();
        if (clock == nullptr || clock->tick != m_tick) return;
        if (m_kind == Kind::Quit) Supersonic::Application::RequestQuit();
        if (m_kind == Kind::ThrowInTick) throw std::runtime_error("the probe's OnFixedUpdate threw");
        if (m_kind == Kind::ThrowInt) throw 42;
    }
    // Per frame, which is the only place a pause is accepted: from simulation state, once the clock reaches the tick, and never resumed.
    void OnUpdate(entt::registry& registry, float) override {
        if (m_kind != Kind::Stall) return;
        const auto* clock = registry.ctx().find<Supersonic::SimulationClock>();
        if (clock != nullptr && clock->tick >= m_tick) Supersonic::TimeControl::Get(registry).SetPaused(true);
    }

private:
    Kind m_kind;
    unsigned long long m_tick;
};

} // namespace

int main(int argc, char** argv) {
    std::vector<const char*> args{argc > 0 ? argv[0] : "headless_probe_host", "--headless"};
    for (int i = 1; i < argc; ++i) args.push_back(argv[i]);
    const int count = static_cast<int>(args.size());
    const auto options = Supersonic::LaunchOptions::Parse(count, args.data());
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return Supersonic::LaunchOptions::UsageErrorExit(count, args.data());
    }

    const std::string probe = envText("SUPERSONIC_PROBE");
    Supersonic::HeadlessAttach attach;
    if (!probe.empty()) {
        const std::size_t at = probe.find('@');
        const std::string name = probe.substr(0, at);
        const unsigned long long tick = at == std::string::npos ? 0 : std::strtoull(probe.c_str() + at + 1, nullptr, 10);
        Kind kind{};
        if (name == "quit") {
            kind = Kind::Quit;
        } else if (name == "stall") {
            kind = Kind::Stall;
        } else if (name == "throw-attach") {
            kind = Kind::ThrowInAttach;
        } else if (name == "throw-tick") {
            kind = Kind::ThrowInTick;
        } else if (name == "throw-int") {
            kind = Kind::ThrowInt;
        } else if (name == "throw-detach") {
            kind = Kind::ThrowInDetach;
        } else {
            std::cerr << "[Host] SUPERSONIC_PROBE: unknown probe '" << probe << "'" << std::endl;
            return 2;
        }
        attach = [kind, tick](Supersonic::SimulationHost& host) { host.PushLayer(std::make_unique<ProbeLayer>(kind, tick)); };
    }
    return Supersonic::RunHeadless(options, nullptr, attach);
}

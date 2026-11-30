// THE HEADLESS TRACE HOST (HU17, C6): the second half of the corpus's pair.
//
// tests/sim_trace_host.cpp (FROZEN) runs the real SupersonicApp with the observer (tests/trace/TraceLayer.hpp) and the corpus's extras (tests/trace/Extras.hpp) and
// writes one text line per tick and per frame. THIS is the same observer and the same extras, included from those two files UNEDITED, pushed on a SimulationHost
// through RunHeadless, so that a corpus line can be run both ways and what a window changes can be read off the difference: the traces of the two should be equal in every column
// but `vp` and `asp` (the viewport rectangle and the camera's aspect, which a window publishes from its panels and the host from `--window`). The comparison itself, run over every line of the
// corpus on one tree and across the two modes, is `tools/check.sh corpus` (`tools/verify-sim-corpus.sh modes`); the host is also run by hand.
//
//   sim_trace_headless [the engine's arguments, as for sim_trace_host: --hidden --window 320x180 --frames N --fixed-step [s] --scene S --record F | --replay F ...]
//   SUPERSONIC_TRACE=<file>          where the trace goes (unset: no file; the layer still runs, so the run is the same run)
//   SUPERSONIC_TRACE_EXTRAS=<list>   the extras, a comma list: interp:<tag or *>, load@<tick>:<scene>, clockedit@<tick>:<seconds>. An item this host does not know is refused (exit 2).
//
// `--headless` is added to the arguments, and `--hidden` (which a corpus line passes for the windowed host, and which --headless refuses) is dropped, so that one line of
// tests/trace/corpus.txt serves both hosts. It returns what RunHeadless returns, so a corpus line's stored exit status of 0, 1 or 2 is comparable with the windowed host's where the
// two agree and says where they must not (K17's --debug-draw, K19's unreadable replay and K20's unwritable record path are windowed-only anchors: refused here, exit 2).
//
// The script plugin is found from beside this program, as the engine finds it: the build copies it next to sim_trace_host, which is where this one is built.

#include "core/EngineLayer.hpp"
#include "core/HeadlessRun.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"

#include "trace/Extras.hpp"
#include "trace/TraceLayer.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

// The value of an environment variable, or empty (see tests/sim_trace_host.cpp for why the Windows branch asks the CRT for a copy).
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

// The last line of sim_trace_host's trace: `final <tick> <hash16>`, written when the layers are detached, which is after the last frame and while the world is still whole
// (the host clears its layers before its registry). Pushed last, so it is detached first.
class FinalLine final : public Supersonic::EngineLayer {
public:
    explicit FinalLine(std::ostream* out) : m_out(out) {}
    const char* Name() const override { return "SimTraceFinal"; }
    void OnDetach(entt::registry& registry) override {
        if (m_out == nullptr) return;
        const auto* clock = registry.ctx().find<Supersonic::SimulationClock>();
        *m_out << "final " << (clock != nullptr ? clock->tick : 0) << " " << Supersonic::Trace::Hex16(Supersonic::StateHash::Compute(registry)) << '\n';
        m_out->flush();
    }

private:
    std::ostream* m_out;
};

} // namespace

int main(int argc, char** argv) {
    // --headless first, and --hidden gone: one corpus line serves the windowed and the headless host.
    std::vector<const char*> args{argc > 0 ? argv[0] : "sim_trace_headless", "--headless"};
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--hidden") continue;
        args.push_back(argv[i]);
    }
    const int count = static_cast<int>(args.size());
    const auto options = Supersonic::LaunchOptions::Parse(count, args.data());
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return Supersonic::LaunchOptions::UsageErrorExit(count, args.data());
    }

    // The extras before the host: a name this host does not know must cost nothing.
    std::vector<std::unique_ptr<Supersonic::EngineLayer>> extras;
    if (std::string error; !Supersonic::Trace::MakeExtras(envText("SUPERSONIC_TRACE_EXTRAS"), extras, error)) {
        std::cerr << "[Host] SUPERSONIC_TRACE_EXTRAS: " << error << std::endl;
        return 2;
    }

    std::ofstream trace;
    const std::string tracePath = envText("SUPERSONIC_TRACE");
    if (!tracePath.empty()) {
        trace.open(tracePath, std::ios::binary | std::ios::trunc);
        if (!trace.is_open()) {
            std::cerr << "[Host] Could not open " << tracePath << " for writing." << std::endl;
            return 2;
        }
    }

    // The extras and the observer, in the order sim_trace_host pushes them (the extras first, so what the trace reads on a tick is the world after what they did on it).
    return Supersonic::RunHeadless(options, nullptr, [&](Supersonic::SimulationHost& host) {
        for (auto& extra : extras) host.PushLayer(std::move(extra));
        host.PushLayer(std::make_unique<Supersonic::Trace::TraceLayer>(trace.is_open() ? &trace : nullptr));
        host.PushLayer(std::make_unique<FinalLine>(trace.is_open() ? &trace : nullptr));
    });
}

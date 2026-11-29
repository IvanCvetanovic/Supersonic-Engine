// THE TRACE HOST OF THE SIMULATION CORPUS (HU17, C0). FROZEN once C0 lands.
//
// The real SupersonicApp with the observer (tests/trace/TraceLayer.hpp) and the corpus's extras
// (tests/trace/Extras.hpp) pushed, so that tools/verify-sim-corpus.sh can run a scene, write down what each tick and each
// frame looked like, and compare that text between two builds of the engine. It uses only what the OLD tree already
// exposes (SupersonicApp(options), PushLayer, Run, Registry(), ctx types), so ONE source file compiles against the tree
// before the tick loop was moved out of SupersonicApp::Run and against every tree after it: the traces of the
// unmodified app are kept, and every later commit must reproduce them. A change to this file or to either header
// regenerates those base traces from the OLD tree built with the NEW file, which is why the md5 of all three is printed
// by the tool and kept in the handoff.
//
//   sim_trace_host [every engine argument: --hidden --window 320x180 --frames N --fixed-step [s] --scene S
//                   --record F | --replay F | --debug-draw contacts ...]
//   SUPERSONIC_TRACE=<file>          where the trace goes (unset: no file; the layer still runs, so the run is the same run)
//   SUPERSONIC_TRACE_EXTRAS=<list>   the extras, a comma list: interp:<tag or *>, load@<tick>:<scene>,
//                                    clockedit@<tick>:<seconds>. An item this host does not know is refused (exit 1).
//
// It runs as a PACKAGED GAME when a game.manifest sits beside it, which is how the corpus runs it (tools/verify-sim-corpus.sh
// and tools/verify-replay.sh --packaged copy it beside one), and it finds the script plugin the way the engine does: beside
// itself. The host is built into <tree>/tests/ and GameScripts into <tree>/, so its build copies the plugin beside it
// (tests/CMakeLists.txt); without that TimeStutter, RandomWalk and SignalDemo would run script-less here and read green, and
// the `H` line of the trace says whether they did.
//
// It returns what the engine's own main() returns for a replay: non-zero when it diverged or stalled
// (LaunchOptions::ReplayFailure, the call main() makes), and 1 for an exception or a command line the parser refused.

#include "core/EngineLayer.hpp"
#include "core/LaunchOptions.hpp"
#include "core/SimulationClock.hpp"
#include "core/StateHash.hpp"
#include "core/SupersonicApp.hpp"

#include "trace/Extras.hpp"
#include "trace/TraceLayer.hpp"

#include <cstdlib>
#include <exception>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

// The value of an environment variable, or empty. getenv is what MSVC calls unsafe (C4996, an error under /WX), so the
// Windows branch asks the CRT for a copy, as tests/replay_stall_host.cpp and tests/DeviceFixture.hpp do.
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

} // namespace

int main(int argc, char** argv) {
    const auto options = Supersonic::LaunchOptions::Parse(argc, argv);
    if (!options.ok) {
        std::cerr << "[Host] " << options.error << std::endl;
        return EXIT_FAILURE;
    }

    // The extras before the app: a name this host does not know must cost no window and no device.
    std::vector<std::unique_ptr<Supersonic::EngineLayer>> extras;
    if (std::string error; !Supersonic::Trace::MakeExtras(envText("SUPERSONIC_TRACE_EXTRAS"), extras, error)) {
        std::cerr << "[Host] SUPERSONIC_TRACE_EXTRAS: " << error << std::endl;
        return EXIT_FAILURE;
    }

    std::ofstream trace;
    const std::string tracePath = envText("SUPERSONIC_TRACE");
    if (!tracePath.empty()) {
        trace.open(tracePath, std::ios::binary | std::ios::trunc);
        if (!trace.is_open()) {
            std::cerr << "[Host] Could not open " << tracePath << " for writing." << std::endl;
            return EXIT_FAILURE;
        }
    }

    try {
        Supersonic::SupersonicApp app(options);
        for (auto& extra : extras) app.PushLayer(std::move(extra));
        app.PushLayer(std::make_unique<Supersonic::Trace::TraceLayer>(trace.is_open() ? &trace : nullptr));
        app.Run();

        if (trace.is_open()) {
            const auto* clock = app.Registry().ctx().find<Supersonic::SimulationClock>();
            trace << "final " << (clock != nullptr ? clock->tick : 0) << " "
                  << Supersonic::Trace::Hex16(Supersonic::StateHash::Compute(app.Registry())) << '\n';
            trace.flush();
        }

        // The very call the engine's own main() makes, so the exit status below is the one a real run gets.
        if (const std::string failure = Supersonic::LaunchOptions::ReplayFailure(app.ReplayDiverged(), app.ReplayStalled());
            !failure.empty()) {
            std::cerr << "[Host] " << failure << "; failing the run." << std::endl;
            return EXIT_FAILURE;
        }
    } catch (const std::exception& e) {
        std::cerr << "[Host] " << e.what() << std::endl;
        return EXIT_FAILURE;
    } catch (...) {
        std::cerr << "[Host] unknown exception" << std::endl;
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

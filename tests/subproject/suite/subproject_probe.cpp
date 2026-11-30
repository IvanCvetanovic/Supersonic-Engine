// The one suite of tests/subproject: a game's test, built by supersonic_add_test against SupersonicCore as a SUBPROJECT (HU17, C7). It is not one of the engine's suites
// (add_engine_test registers those, and tools/check.sh docs counts them): it exists so that `tools/check.sh options` can show that a game's suite compiles against the
// engine's PUBLIC interface alone, links, and runs, which no engine target proves.
#include "TestHarness.hpp"
#include "core/HeadlessRun.hpp"
#include "core/LaunchOptions.hpp"

#include <vector>

using namespace Supersonic;

namespace {
void testTheEngineLinksAndParses() {
    // A symbol of SupersonicCore the linker has to find, and an answer only the engine's parser gives: --headless needs --frames or --replay.
    std::vector<const char*> argv{"MyGame", "--headless", "--frames", "5"};
    const LaunchOptions options = LaunchOptions::Parse(static_cast<int>(argv.size()), argv.data());
    CHECK_MSG(options.ok, "a headless run of five frames parses: " + options.error);
    CHECK_MSG(options.headless, "the flag is carried");

    std::vector<const char*> bare{"MyGame", "--headless"};
    const LaunchOptions refused = LaunchOptions::Parse(static_cast<int>(bare.size()), bare.data());
    CHECK_MSG(!refused.ok, "a headless run with no frames and no replay is refused: nobody is there to close a window");
}
} // namespace

void runTests() {
    testTheEngineLinksAndParses();
}

TEST_MAIN("subproject_probe", 3)

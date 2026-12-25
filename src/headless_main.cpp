// SupersonicHeadless: the engine's window-less run as a program of its own (HU17, C6). It links no Vulkan loader, GLFW or ALSA symbol, so it starts on a box with none
// of them, which `SupersonicEngine --headless` cannot (that binary names a SupersonicApp, so the loader is needed before main runs). It parses, forces `--headless` and
// calls the function both mains share, core/HeadlessRun.hpp's RunHeadless; every flag the engine's own refuses beside --headless is refused here too, since the flag is
// inserted ahead of the arguments the user typed. A command line the parser refused is exit 2, as for the engine's own `--headless`: this program has nothing that a 1 means.
#include "core/HeadlessRun.hpp"
#include "core/LaunchOptions.hpp"

#include <cstdlib>
#include <iostream>
#include <vector>

int main(int argc, char** argv) {
    std::vector<const char*> args{argc > 0 ? argv[0] : "SupersonicHeadless", "--headless"};
    for (int i = 1; i < argc; ++i) args.push_back(argv[i]);
    const int count = static_cast<int>(args.size());
    const auto options = Supersonic::LaunchOptions::Parse(count, args.data());
    options.ApplyUserDataRoot();
    options.ApplyLogLevels();

    if (options.helpRequested) {
        std::cout << Supersonic::LaunchOptions::Usage();
        return EXIT_SUCCESS;
    }
    // BEFORE the parser's refusal: `--import-assets` alone is refused by the parse (a headless run needs --frames or --replay), and that sentence would send the user to add a
    // frame count to a command that is not this program's at all. Exit 2 either way; the rest of the command line is looked at once the right program is chosen.
    if (!options.checkStrings.empty()) {
        std::cerr << "[Headless] --check-strings checks files and runs no game: use SupersonicEngine --check-strings\n";
        return 2;
    }
    if (options.importAssets) {
        std::cerr << "[Headless] --import-assets is SupersonicEngine's: it writes sidecars and exits, and this program runs a scene\n";
        return 2;
    }
    if (!options.ok) {
        std::cerr << "[Headless] " << options.error << "\n\n" << Supersonic::LaunchOptions::Usage();
        return Supersonic::LaunchOptions::UsageErrorExit(count, args.data());
    }
    return Supersonic::RunHeadless(options);
}

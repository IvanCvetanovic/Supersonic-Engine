#include "core/StringCheck.hpp"
#include "core/Assert.hpp"
#include "core/AssetDatabase.hpp"
#include "core/MaterialLibrary.hpp"
#include "core/SceneSerializer.hpp"

#include <entt/entt.hpp>
#include "core/SupersonicApp.hpp"
#include "core/HeadlessRun.hpp"
#include "core/LaunchOptions.hpp"
#include "core/Log.hpp"
#include "renderer/VulkanContext.hpp"
#include "editor/ExportCommand.hpp"
#include "platform/ExecutablePath.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <exception>
#include <cstdlib>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

// Beside the executable, not in the working directory: a packaged game is
// launched from wherever its shortcut points, and a log written somewhere the
// player cannot find is a log nobody will ever send you.
std::string logFilePath() {
    const std::filesystem::path exe = Supersonic::ExecutablePath();
    if (exe.empty()) return "supersonic.log";
    return (exe.parent_path() / "supersonic.log").string();
}

// A fatal error during init happens before there is a window, and on Windows a
// GUI build has no console for the message to land in. Printing it and exiting
// looks, to the person running it, exactly like nothing happening at all.
//
// Not under --hidden: a message box is a window, it takes focus, and it waits
// for a click nobody is there to give. That run was launched by a script,
// which reads the exit code and the log.
void reportFatal(const std::string& what, bool dialog) {
    std::cerr << "[Engine Fatal Exception]: " << what << std::endl;
#if defined(_WIN32)
    if (dialog) {
        const std::string body = what + "\n\nFull details are in:\n" + logFilePath();
        MessageBoxA(nullptr, body.c_str(), "Supersonic Engine - fatal error",
                    MB_OK | MB_ICONERROR);
    }
#else
    (void)dialog;
#endif
}

// `--package` (S33): the whole line is the export command's own. No window, no Vulkan instance and no log file; the packaged folder is
// the one thing it writes. One JSON line on stdout, the reason for a failure on stderr too.
int runExport(const std::vector<std::string>& arguments) {
    Supersonic::ExportCommand::Line line;
    std::string error;
    Supersonic::ExportCommand::Outcome outcome;
    try {
        if (!Supersonic::ExportCommand::Parse(arguments, line, error)) {
            outcome = Supersonic::ExportCommand::Refused(error);
        } else if (line.help) {
            std::cout << Supersonic::ExportCommand::Usage();
            return EXIT_SUCCESS;
        } else {
            outcome = Supersonic::ExportCommand::Run(line, ".");
        }
    } catch (const std::exception& e) {
        // Not a refusal: the packager may have written before it threw.
        outcome = Supersonic::ExportCommand::Refused(e.what());
        outcome.exitCode = 1;
    }
    std::cout << outcome.json << std::endl;
    if (!outcome.reason.empty()) std::cerr << "[Engine] " << outcome.reason << std::endl;
    return outcome.exitCode;
}

} // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> arguments = Supersonic::ExportCommand::Arguments(argc, argv);
    if (Supersonic::ExportCommand::Wants(arguments)) return runExport(arguments);

    const auto options = Supersonic::LaunchOptions::Parse(argc, argv);
    // --user-data, before anything resolves a player's folder (a refused command line applies nothing).
    options.ApplyUserDataRoot();
    // --log-level and SUPERSONIC_LOG_LEVEL, before the first line anyone would filter.
    options.ApplyLogLevels();

    // Program output, not diagnostics: usage text is what the program was asked
    // to produce, so it goes to stdout whether or not anyone is filtering logs.
    if (options.helpRequested) {
        std::cout << Supersonic::LaunchOptions::Usage() << Supersonic::ExportCommand::Usage();
        return EXIT_SUCCESS;
    }

    // A refused line does nothing at all: --import-assets writes into the project, so it is not looked at until the whole line parsed.
    if (!options.ok) {
        std::cerr << "[Engine] " << options.error << "\n\n"
                  << Supersonic::LaunchOptions::Usage();
        // 2 when --headless is among the arguments, else 1 as ever: a refused headless command line must not read like a diverged replay.
        return Supersonic::LaunchOptions::UsageErrorExit(argc, argv);
    }

    // --check-strings (HU4): reads the tables, the scenes and the prefabs and prints what is wrong. No window, no device.
    if (!options.checkStrings.empty()) {
        const Supersonic::StringCheck::Report report = Supersonic::StringCheck::Check(options.checkStrings, {"assets/scenes", "assets/prefabs"});
        std::cout << Supersonic::StringCheck::Describe(report);
        if (!report.ran) return 2;
        return report.Failed() ? 1 : EXIT_SUCCESS;
    }

    // Before any window, any Vulkan device and any scene: this writes sidecars
    // and then exits, so a project can be given identities from a script or a
    // build step without a GPU anywhere in sight.
    if (options.importAssets) {
        const auto result = Supersonic::AssetDatabase::Instance().Import("assets");
        if (!result.ok) {
            std::cerr << "--import-assets: no 'assets' folder here.\n";
            return EXIT_FAILURE;
        }
        std::cout << "Imported assets: " << result.minted << " new, "
                  << result.adopted << " recovered from a rename, "
                  << result.refreshed << " re-hashed.\n";

        // Minting alone changes nothing for the files that do the REFERENCING.
        // A `.material` names three textures by path and goes on naming them by
        // path until it is written again, so the import writes them again -
        // otherwise "give this project identities" leaves half of it without
        // any.
        //
        // Scenes have to be restamped too, and they are where it matters most:
        // MainScene alone names eighteen textures. Leaving them to be re-saved
        // in the editor would mean the project's own scene was the one thing
        // the feature did not protect.
        //
        // The risk is real and worth guarding rather than reasoning about: a
        // scene has to be loaded into a registry and written back out, so a
        // component the codec does not carry would be silently dropped.
        //
        // So each scene is written to a STRING, read back into a second
        // registry, and written again - and only committed to disk when the two
        // strings are IDENTICAL. That is a fixed point, which is a much
        // stronger statement than "the same number of entities came back": it
        // says every field the codec writes survives being read, for every
        // entity, or the file is left exactly as it was.
        size_t restamped = 0;
        std::error_code ec;
        const std::filesystem::path materials("assets/materials");
        if (std::filesystem::is_directory(materials, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(materials, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                if (entry.path().extension() != ".material") continue;

                const std::string path = entry.path().generic_string();
                std::ifstream in(path, std::ios::binary);
                if (!in.is_open()) continue;
                const std::string text((std::istreambuf_iterator<char>(in)),
                                       std::istreambuf_iterator<char>());
                in.close();

                Supersonic::MaterialAsset asset;
                std::string error;
                if (!Supersonic::MaterialLibrary::Deserialize(text, asset, error)) {
                    std::cerr << "  could not re-stamp " << path << ": " << error << "\n";
                    continue;
                }

                std::ofstream out(path, std::ios::binary | std::ios::trunc);
                if (!out.is_open()) continue;
                out << Supersonic::MaterialLibrary::Serialize(asset);
                if (out.good()) ++restamped;
            }
        }
        size_t scenes = 0;
        size_t refused = 0;
        const std::filesystem::path sceneDir("assets/scenes");
        if (std::filesystem::is_directory(sceneDir, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(sceneDir, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                if (entry.path().extension() != ".scene") continue;
                const std::string path = entry.path().generic_string();

                entt::registry loaded;
                const auto read = Supersonic::SceneSerializer::Deserialize(loaded, path);
                if (!read.ok) {
                    std::cerr << "  could not re-stamp " << path << ": " << read.message << "\n";
                    continue;
                }
                const std::string rewritten =
                    Supersonic::SceneSerializer::SerializeToString(loaded);

                entt::registry check;
                const auto verified =
                    Supersonic::SceneSerializer::DeserializeFromString(check, rewritten);
                if (!verified.ok ||
                    Supersonic::SceneSerializer::SerializeToString(check) != rewritten) {
                    std::cerr << "  REFUSING to re-stamp " << path
                              << ": the round trip did not come back whole.\n";
                    ++refused;
                    continue;
                }

                std::ofstream out(path, std::ios::binary | std::ios::trunc);
                if (!out.is_open()) continue;
                out << rewritten;
                if (out.good()) ++scenes;
            }
        }

        std::cout << "Re-stamped " << restamped << " material asset(s) and " << scenes
                  << " scene(s).\n";
        if (refused > 0) {
            std::cerr << refused << " scene(s) were left alone; see above.\n";
            return EXIT_FAILURE;
        }
        return EXIT_SUCCESS;
    }

    // `--headless` is the run with no window, device or audio (HU17, C6), and it is decided here, before the log sink opens supersonic.log and before any
    // SupersonicApp is built: a headless run opens no file of its own and its log lines go to the console, as Log already routes them (the --import-assets
    // branch above is the precedent for a path that needs no window). This binary still NEEDS the Vulkan loader to start, because it names a SupersonicApp;
    // SupersonicHeadless is the program that does not. RunHeadless runs OUTSIDE main's `try` below, which is why it has a handler of its own.
    if (options.headless) return Supersonic::RunHeadless(options);

    const std::string logPath = logFilePath();
    if (!Supersonic::Log::SetFileSink(logPath)) {
        std::cerr << "[Engine] Could not open " << logPath
                  << " for writing; continuing without a log file." << std::endl;
    }

    // Whether a --replay run disagreed with the hashes it was checked against.
    //
    // Kept out here rather than returned from Run, because the validation-layer
    // check below is a second reason the same run can fail and both have to be
    // able to say so. A replay that reported a divergence only in its own log
    // would be a verification no CI job could act on, and running without a
    // person watching is the whole point of one.
    bool replayDiverged = false;

    // And whether a --frames replay was STOPPED by a pause that nothing resumed (SupersonicApp::ReplayStalled): it
    // did not diverge, it simply never ran most of what it was asked to check, which must not read as a pass.
    bool replayStalled = false;

    // And whether it wrote every capture it was asked for, for the same
    // reason: each way a capture fails only logs.
    std::string missingCaptures;

    try {
        Supersonic::SupersonicApp app(options);
        app.Run();
        replayDiverged = app.ReplayDiverged();
        replayStalled = app.ReplayStalled();
        missingCaptures = options.MissingCaptures(app.CapturesWritten());
    } catch (const std::exception& e) {
        reportFatal(e.what(), !options.hidden);
        Supersonic::Log::CloseFileSink();
        return EXIT_FAILURE;
    } catch (...) {
        reportFatal("unknown exception", !options.hidden);
        Supersonic::Log::CloseFileSink();
        return EXIT_FAILURE;
    }

    // A clean shutdown is not the same as a clean run. The validation layers
    // report through a callback that cannot fail a process on its own, so
    // before this the engine could emit any number of errors - a null sampler
    // in a descriptor, a framebuffer freed mid-recording - and still exit 0.
    // Two showstoppers survived six commits behind precisely that gap.
    const unsigned validationErrors = Supersonic::VulkanContext::ValidationErrorCount();
    if (validationErrors > 0) {
        std::cerr << "[Engine] " << validationErrors
                  << " Vulkan validation error(s) were reported; failing the run."
                  << std::endl;
        Supersonic::Log::CloseFileSink();
        return EXIT_FAILURE;
    }

    // --fail-on-ensure (S29): an ensure that failed was logged where it happened; the run's status says so only when asked to.
    if (const std::uint64_t failed = Supersonic::Assert::FailureCount(); options.failOnEnsure && failed > 0) {
        std::cerr << "[Engine] " << failed << " ensure(s) failed; failing the run (--fail-on-ensure)." << std::endl;
        Supersonic::Log::CloseFileSink();
        return EXIT_FAILURE;
    }

    // A replay that did not reproduce, or that stopped advancing (the game was paused by per-frame code and
    // nothing resumed it, so most of the recording was never run), fails the run: the process finished, and what it
    // was asked to check did not hold. The tick it stopped at, or the tick and both hashes, have been printed by
    // the time this is reached. ONE call decides it (LaunchOptions::ReplayFailure), which is the call the
    // stalled-replay host makes too, and the corrupted-checkpoint step of tools/verify-replay.sh runs this one.
    if (const std::string replayFailure = Supersonic::LaunchOptions::ReplayFailure(replayDiverged, replayStalled);
        !replayFailure.empty()) {
        std::cerr << "[Engine] " << replayFailure << "; failing the run." << std::endl;
        Supersonic::Log::CloseFileSink();
        return EXIT_FAILURE;
    }

    // A capture run whose PNG is missing fails, rather than leaving a script
    // to find an older file at the same path and take it for this run's.
    if (!missingCaptures.empty()) {
        std::cerr << "[Engine] " << missingCaptures << "; failing the run." << std::endl;
        Supersonic::Log::CloseFileSink();
        return EXIT_FAILURE;
    }

    // Said out loud, because a green run that never loaded the layer proves
    // nothing and looks identical to one that did.
    if (Supersonic::VulkanContext::ValidationLayersActive()) {
        std::cout << "[Engine] Clean exit with validation active." << std::endl;
    }

    Supersonic::Log::CloseFileSink();
    return EXIT_SUCCESS;
}

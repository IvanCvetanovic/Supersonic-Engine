#include "core/ScriptBuild.hpp"

#include "core/Log.hpp"
#include "platform/Process.hpp"

#include <fstream>

namespace fs = std::filesystem;

namespace Supersonic {

namespace {

// UTF-8, forward slashes: what an argument of a program is (platform/Process.hpp), and CMake reads either slash.
std::string argumentFor(const fs::path& path) {
    const std::u8string utf8 = path.generic_u8string();
    return std::string(utf8.begin(), utf8.end());
}

} // namespace

PluginBuild FindPluginBuild(const fs::path& exeDir) {
    PluginBuild build;
    if (exeDir.empty()) {
        build.reason = "where this program is could not be found out, so neither can its CMakeCache.txt";
        return build;
    }
    std::error_code ec;
    std::string configuration;
    fs::path tree = exeDir;
    if (!fs::exists(tree / "CMakeCache.txt", ec)) {
        tree = exeDir.parent_path();
        configuration = argumentFor(exeDir.filename());
    }
    if (tree.empty() || !fs::exists(tree / "CMakeCache.txt", ec)) {
        build.reason = "no CMakeCache.txt beside the program or above it: a packaged game, or a program not run from its build folder";
        return build;
    }

    std::ifstream cache(tree / "CMakeCache.txt");
    const std::string key = "CMAKE_COMMAND:INTERNAL=";
    std::string command;
    for (std::string line; std::getline(cache, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind(key, 0) == 0) {
            command = line.substr(key.size());
            break;
        }
    }
    if (command.empty()) {
        build.reason = "the CMakeCache.txt names no CMAKE_COMMAND";
        return build;
    }

    build.directory = tree;
    build.argv = {command, "--build", argumentFor(tree), "--target", "GameScripts"};
    if (!configuration.empty()) {
        build.argv.push_back("--config");
        build.argv.push_back(configuration);
    }
    return build;
}

ScriptRebuild::~ScriptRebuild() {
    m_cancel = true;
    Wait();
}

bool ScriptRebuild::Start(const PluginBuild& build) {
    if (build.argv.empty() || m_building.load()) return false;
    Wait(); // the last one has ended; its thread has still to be joined
    m_cancel = false;
    m_building = true;
    m_thread = std::thread([this, argv = build.argv, folder = build.directory] {
        SUPERSONIC_LOG_INFO("Build") << "rebuilding the script plugin." << std::endl;
        const ProcessResult ran = RunProcess(
            argv, folder, [](std::string_view line) { SUPERSONIC_LOG_INFO("Build") << line << std::endl; }, &m_cancel);
        const bool succeeded = ran.started && ran.exitCode == 0;
        std::string result;
        if (!ran.started) {
            result = "the build could not start: " + ran.error;
        } else if (m_cancel.load() && !succeeded) {
            result = "the build was cancelled";
        } else if (!succeeded) {
            result = "the build failed with exit code " + std::to_string(ran.exitCode);
        } else {
            result = "the build succeeded";
        }
        if (succeeded) {
            SUPERSONIC_LOG_INFO("Build") << result << "." << std::endl;
        } else {
            SUPERSONIC_LOG_ERROR("Build") << result << "." << std::endl;
        }
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            m_result = result;
            m_succeeded = succeeded;
        }
        m_building = false;
    });
    return true;
}

void ScriptRebuild::Wait() {
    if (m_thread.joinable()) m_thread.join();
}

std::string ScriptRebuild::LastResult() const {
    const std::lock_guard<std::mutex> lock(m_mutex);
    return m_result;
}

bool ScriptRebuild::LastSucceeded() const {
    const std::lock_guard<std::mutex> lock(m_mutex);
    return m_succeeded;
}

} // namespace Supersonic

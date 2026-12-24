#pragma once

#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace Supersonic {

// How to rebuild the script plugin the running program loads: the command, or why there is none.
struct PluginBuild {
    std::vector<std::string> argv;    // `cmake --build <tree> --target GameScripts [--config <C>]`; empty when there is nothing to run
    std::filesystem::path directory;  // the build tree
    std::string reason;               // why there is none
};

// Reads CMakeCache.txt in `exeDir` (a single-config tree) or in its parent (a multi-config one, where the folder's name is the configuration) and
// takes the CMake it names. Nothing is compiled into the program: a packaged game has no cache beside it, finds nothing and carries no path of the
// machine that built it.
PluginBuild FindPluginBuild(const std::filesystem::path& exeDir);

// One rebuild at a time, on a thread of its own, every line of it into the log (category "Build"), and again as errors if it fails while --log-level hid them
// (the last thousand). The editor's Rebuild scripts button.
class ScriptRebuild {
public:
    ScriptRebuild() = default;
    // Ends a running build (and everything it started) and waits for the thread: a detached one would log into a program that is gone.
    ~ScriptRebuild();

    ScriptRebuild(const ScriptRebuild&) = delete;
    ScriptRebuild& operator=(const ScriptRebuild&) = delete;

    // False, doing nothing, when a build is running or there is nothing to run.
    bool Start(const PluginBuild& build);
    bool IsBuilding() const { return m_building.load(); }
    // Blocks until the running build has ended.
    void Wait();

    // What the last build came to, "" before the first; true when it succeeded.
    std::string LastResult() const;
    bool LastSucceeded() const;

private:
    std::thread m_thread;
    std::atomic<bool> m_building{false};
    std::atomic<bool> m_cancel{false};
    mutable std::mutex m_mutex;
    std::string m_result;
    bool m_succeeded{false};
};

} // namespace Supersonic

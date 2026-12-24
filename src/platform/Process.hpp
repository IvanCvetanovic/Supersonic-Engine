#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Supersonic {

// What running a program came to.
struct ProcessResult {
    bool started{false};  // the program was run at all
    int exitCode{-1};     // what it returned (128 and the signal's number for one a signal ended); -1 when it was not started
    std::string error;    // why it did not start
};

// Runs argv[0] with the rest as its arguments, in `cwd` (the current one when empty), with no input, and hands every line it writes on stdout AND
// stderr to `onLine`, on the calling thread. There is no shell: nothing in an argument is expanded. The strings are UTF-8.
//
// Blocks until the program ends. It runs in a group of its own (a job object on Windows), so when `*cancel` becomes true it AND everything it
// started are ended: a build's compilers would otherwise run on and hold the pipe open.
//
// On Android and iOS nothing can be started and the result says so.
ProcessResult RunProcess(const std::vector<std::string>& argv, const std::filesystem::path& cwd,
                         const std::function<void(std::string_view)>& onLine, const std::atomic<bool>* cancel = nullptr);

} // namespace Supersonic

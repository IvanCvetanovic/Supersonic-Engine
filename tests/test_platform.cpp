// The thin platform layer: what a desktop build answers when asked about a screen it
// does not have.
//
// SafeArea is how a game keeps its buttons clear of a notch, a rounded corner or a home
// indicator, and a game asks it every frame. On the desktop nothing covers the window,
// so the answer must be zero - not undefined, not a stale value from a previous window.
// The native-surface backends (Android, iOS) define their own; those need a device.

#include "TestHarness.hpp"
#include "core/Log.hpp"
#include "core/ScriptBuild.hpp"
#include "platform/Process.hpp"
#include "platform/SafeArea.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;

static void testADesktopWindowHasNoSafeAreaInsets() {
    const SafeAreaInsets insets = SafeArea::Get();
    CHECK_MSG(insets.IsZero(), "nothing covers a desktop window");
    CHECK(insets.left == 0.0f && insets.top == 0.0f && insets.right == 0.0f && insets.bottom == 0.0f);

    // Asked every frame, and the answer does not drift.
    for (int frame = 0; frame < 100; ++frame) CHECK(SafeArea::Get() == insets);
}

static void testInsetsCompareByValue() {
    SafeAreaInsets a;
    SafeAreaInsets b;
    CHECK(a == b);
    CHECK(a.IsZero());

    a.top = 44.0f;
    CHECK_MSG(!(a == b), "an inset is a difference");
    CHECK_MSG(!a.IsZero(), "and a nonzero one is not zero, whichever edge it is on");

    b.top = 44.0f;
    CHECK(a == b);

    for (int edge = 0; edge < 4; ++edge) {
        SafeAreaInsets one;
        float* sides[4] = {&one.left, &one.top, &one.right, &one.bottom};
        *sides[edge] = 1.0f;
        CHECK_MSG(!one.IsZero(), "any one edge is enough");
    }
}

// --- running a program (S30) ----------------------------------------------------------------------------------------------------
//
// The program run is CMake's own command mode (tests/CMakeLists.txt hands its path over): it is there on every machine this suite is built on, and echoes,
// fails, sleeps and runs scripts the same way on all of them.

namespace {

const char* const kCMake = SUPERSONIC_TEST_CMAKE;

struct Ran {
    ProcessResult result;
    std::vector<std::string> lines;
    bool has(const std::string& line) const {
        for (const std::string& each : lines) {
            if (each == line) return true;
        }
        return false;
    }
};

Ran run(const std::vector<std::string>& argv, const fs::path& cwd = {}, const std::atomic<bool>* cancel = nullptr) {
    Ran ran;
    ran.result = RunProcess(argv, cwd, [&](std::string_view line) { ran.lines.emplace_back(line); }, cancel);
    return ran;
}

fs::path freshFolder(const char* name) {
    const fs::path folder = fs::temp_directory_path() / "supersonic-test-platform" / name;
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    return folder;
}

std::string text(const fs::path& path) {
    const std::u8string utf8 = path.generic_u8string();
    return std::string(utf8.begin(), utf8.end());
}

double secondsSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

// A PROGRAM TREE THAT IS CANCELLED, held by what it does and never by how long anything took: a loaded machine can freeze a test for seconds at any point of it.
// child.cmake takes a file lock (held for as long as it lives), says it has started, and waits for a file called `release` that only the test makes, after the cancel;
// let go, it writes `survived`. So a cancel that reaches the whole tree leaves the lock free and no `survived`, and nothing here has to beat a sleep. parent.cmake runs it,
// so that only ending the WHOLE tree stops it, and gone.cmake waits for the lock. The counts below are guards against a hang, not allowances: a child nobody ends
// gives up after at least two minutes, and the lock is waited for as long.
void writeWaitingTree(const fs::path& folder) {
    std::ofstream(folder / "child.cmake") << "file(LOCK \"${CMAKE_CURRENT_LIST_DIR}/alive.lock\")\n"
                                              "file(WRITE \"${CMAKE_CURRENT_LIST_DIR}/started\" \"x\")\n"
                                              "set(rounds 0)\n"
                                              "while(NOT EXISTS \"${CMAKE_CURRENT_LIST_DIR}/release\" AND rounds LESS 1200)\n"
                                              "  execute_process(COMMAND \"${CMAKE_COMMAND}\" -E sleep 0.1)\n"
                                              "  math(EXPR rounds \"${rounds} + 1\")\n"
                                              "endwhile()\n"
                                              "file(WRITE \"${CMAKE_CURRENT_LIST_DIR}/survived\" \"x\")\n";
    std::ofstream(folder / "parent.cmake") << "execute_process(COMMAND \"${CMAKE_COMMAND}\" -P \"${CMAKE_CURRENT_LIST_DIR}/child.cmake\")\n";
    std::ofstream(folder / "gone.cmake") << "file(LOCK \"${CMAKE_CURRENT_LIST_DIR}/alive.lock\" TIMEOUT 120 RESULT_VARIABLE result)\n"
                                             "if(NOT result STREQUAL \"0\")\n"
                                             "  message(FATAL_ERROR \"the child still holds the lock: ${result}\")\n"
                                             "endif()\n";
}

// Waits for the file the child writes once the tree is up. False when `over` was set first (what would have started it has ended), or after the guard.
bool waitForStart(const fs::path& folder, const std::atomic<bool>* over = nullptr) {
    const auto start = std::chrono::steady_clock::now();
    while (!fs::exists(folder / "started")) {
        if ((over && over->load()) || secondsSince(start) > 120.0) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}

// The child is gone (its lock is free). Then it is let go, so that one a broken cancel had left behind ends now rather than at its guard.
bool endedAndReleased(const fs::path& folder) {
    const Ran gone = run({kCMake, "-P", "gone.cmake"}, folder);
    std::ofstream(folder / "release") << "x";
    return gone.result.started && gone.result.exitCode == 0;
}

size_t buildLines(Log::Level level, const std::string& needle) {
    size_t found = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level == level && entry.category == "Build" && entry.message.find(needle) != std::string::npos) ++found;
    }
    return found;
}

} // namespace

static void testAProgramsLinesArriveAndItsExitCodeIsSaid() {
    const Ran echo = run({kCMake, "-E", "echo", "hello", "world"});
    CHECK_MSG(echo.result.started && echo.result.exitCode == 0, "it ran and returned 0: " + echo.result.error);
    CHECK_MSG(echo.lines.size() == 1 && echo.has("hello world"), "its one line arrived, without the newline");

    const Ran unended = run({kCMake, "-E", "echo_append", "no newline at the end"});
    CHECK_MSG(unended.lines.size() == 1 && unended.has("no newline at the end"), "a last line with no newline arrives too");

    const Ran literal = run({kCMake, "-E", "echo", "$HOME", "a  b", "*", "\"quoted\""});
    CHECK_MSG(literal.has("$HOME a  b * \"quoted\""), "there is no shell: the arguments arrive as they are (" + (literal.lines.empty() ? std::string() : literal.lines[0]) + ")");

    const Ran failed = run({kCMake, "-E", "false"});
    CHECK_MSG(failed.result.started && failed.result.exitCode != 0, "a failing program ran, and said so: " + std::to_string(failed.result.exitCode));

    const Ran missing = run({"supersonic-no-such-program"});
    CHECK_MSG(!missing.result.started && missing.result.exitCode == -1, "a program that is not there was not started");
    CHECK_MSG(!missing.result.error.empty(), "and why is said");
    CHECK_MSG(!RunProcess({}, {}, [](std::string_view) {}).started, "nothing at all is nothing to start");
}

static void testBothStreamsArriveAndTheFolderIsTheOneAsked() {
    const fs::path folder = freshFolder("streams");
    std::ofstream(folder / "say.cmake") << "message(\"on stderr\")\nexecute_process(COMMAND \"${CMAKE_COMMAND}\" -E echo \"on stdout\")\n";
    const Ran said = run({kCMake, "-P", "say.cmake"}, folder);
    CHECK_MSG(said.result.started && said.result.exitCode == 0, "the script ran from the folder asked for: " + std::to_string(said.result.exitCode));
    CHECK_MSG(said.has("on stderr") && said.has("on stdout"), "stdout and stderr are both heard");

    const Ran touched = run({kCMake, "-E", "touch", "made-here"}, folder);
    CHECK_MSG(touched.result.exitCode == 0 && fs::exists(folder / "made-here"), "a relative path is the folder's");

    const Ran nowhere = run({kCMake, "-E", "true"}, folder / "no-such-folder");
    CHECK_MSG(!nowhere.result.started && !nowhere.result.error.empty(), "a folder that is not there starts nothing");
}

static void testCancellingEndsTheProgramAndEverythingItStarted() {
    const fs::path folder = freshFolder("tree");
    writeWaitingTree(folder);
    std::atomic<bool> cancel{false};
    std::atomic<bool> over{false};
    bool wasUp = false;
    std::thread canceller([&] {
        wasUp = waitForStart(folder, &over);
        cancel = true;
    });
    const Ran cancelled = run({kCMake, "-P", "parent.cmake"}, folder, &cancel);
    const bool askedFirst = cancel.load();
    over = true;
    canceller.join();
    CHECK_MSG(wasUp, "the whole tree was running when the cancel was asked for");
    CHECK_MSG(askedFirst, "and it ended after that, not by itself before");
    CHECK_MSG(cancelled.result.started && cancelled.result.exitCode != 0, "it was started and did not finish");
    CHECK_MSG(endedAndReleased(folder), "everything it started is gone");
    CHECK_MSG(!fs::exists(folder / "survived"), "nothing it started went on to write");
}

static void testTheBuildIsFoundByTheCacheBesideTheProgramOrAboveIt() {
    const fs::path root = freshFolder("find");
    std::error_code ec;
    const auto cache = [&](const fs::path& folder, const std::string& body) {
        fs::create_directories(folder, ec);
        std::ofstream(folder / "CMakeCache.txt") << body;
    };
    const std::string named = "# made by a test\r\nCMAKE_BUILD_TYPE:STRING=Release\r\nCMAKE_COMMAND:INTERNAL=/opt/cmake/bin/cmake\r\nCMAKE_CTEST_COMMAND:INTERNAL=/opt/cmake/bin/ctest\n";
    cache(root / "single", named);
    cache(root / "multi", named);
    fs::create_directories(root / "multi" / "Release", ec);
    cache(root / "silent", "CMAKE_BUILD_TYPE:STRING=Release\n");

    const PluginBuild single = FindPluginBuild(root / "single");
    CHECK_MSG((single.argv == std::vector<std::string>{"/opt/cmake/bin/cmake", "--build", text(root / "single"), "--target", "GameScripts"}),
              "a single-configuration tree: the cache is beside the program (" + single.reason + ")");
    CHECK_MSG(single.directory == root / "single", "and the tree is that folder");

    const PluginBuild multi = FindPluginBuild(root / "multi" / "Release");
    CHECK_MSG((multi.argv == std::vector<std::string>{"/opt/cmake/bin/cmake", "--build", text(root / "multi"), "--target", "GameScripts", "--config", "Release"}),
              "a multi-configuration tree: the cache is above, and the folder's name is the configuration (" + multi.reason + ")");

    const PluginBuild none = FindPluginBuild(root / "find-nothing" / "here");
    CHECK_MSG(none.argv.empty() && none.reason.find("CMakeCache.txt") != std::string::npos, "no cache: nothing to run, and it says what was looked for: " + none.reason);

    const PluginBuild unknown = FindPluginBuild({});
    CHECK_MSG(unknown.argv.empty() && !unknown.reason.empty(), "a program whose folder is not known finds nothing, not a cache in the working directory");

    const PluginBuild silent = FindPluginBuild(root / "silent");
    CHECK_MSG(silent.argv.empty() && silent.reason.find("CMAKE_COMMAND") != std::string::npos, "a cache that names no CMake: " + silent.reason);
}

static void testARebuildRunsOnItsOwnThreadAndSaysWhatItCameTo() {
    PluginBuild works;
    works.argv = {kCMake, "-E", "echo", "built it"};
    ScriptRebuild rebuild;
    CHECK_MSG(!rebuild.IsBuilding() && rebuild.LastResult().empty(), "nothing has been built");
    CHECK_MSG(!rebuild.Start(PluginBuild{}), "a build with no command is not started");
    const size_t heard = buildLines(Log::Level::Info, "built it");
    CHECK_MSG(rebuild.Start(works), "it starts");
    rebuild.Wait();
    CHECK_MSG(!rebuild.IsBuilding() && rebuild.LastSucceeded(), "and succeeds: " + rebuild.LastResult());
    CHECK_MSG(rebuild.LastResult().find("succeeded") != std::string::npos, "saying so");
    CHECK_MSG(buildLines(Log::Level::Info, "built it") > heard, "its output is in the log, category Build");

    PluginBuild fails;
    fails.argv = {kCMake, "-E", "false"};
    CHECK_MSG(rebuild.Start(fails), "a second build starts when the first has ended");
    rebuild.Wait();
    CHECK_MSG(!rebuild.LastSucceeded() && rebuild.LastResult().find("exit code 1") != std::string::npos, "a failure is said with its code: " + rebuild.LastResult());
    CHECK_MSG(buildLines(Log::Level::Error, "exit code 1") >= 1, "as an error");

    PluginBuild missing;
    missing.argv = {"supersonic-no-such-program"};
    CHECK_MSG(rebuild.Start(missing), "started as a job");
    rebuild.Wait();
    CHECK_MSG(!rebuild.LastSucceeded() && rebuild.LastResult().find("could not start") != std::string::npos, "and the job says the program could not: " + rebuild.LastResult());

    const fs::path folder = freshFolder("rebuild");
    writeWaitingTree(folder);
    PluginBuild slow;
    slow.argv = {kCMake, "-P", text(folder / "parent.cmake")};
    {
        ScriptRebuild other;
        CHECK_MSG(other.Start(slow) && other.IsBuilding(), "a long build is running");
        CHECK_MSG(waitForStart(folder), "and its whole tree is up");
        CHECK_MSG(!other.Start(works), "and a second is refused while it does");
    }
    CHECK_MSG(endedAndReleased(folder), "destroying it ended the build and everything it started");
    CHECK_MSG(!fs::exists(folder / "survived"), "and did not wait for it to finish");
}

// With --log-level above Info (S29) the streamed output is filtered and only the result line used to show: a failed build's own lines then come out as errors.
static void testAFailedBuildsOutputReachesAFilteredLog() {
    const fs::path folder = freshFolder("filtered");
    std::ofstream(folder / "fail.cmake") << "message(NOTICE \"plugin.cpp(3): error C2065: the first complaint\")\n"
                                            "message(FATAL_ERROR \"the second complaint\")\n";
    PluginBuild fails;
    fails.argv = {kCMake, "-P", "fail.cmake"};
    fails.directory = folder;
    ScriptRebuild rebuild;

    Log::Clear();
    CHECK(rebuild.Start(fails));
    rebuild.Wait();
    CHECK_MSG(buildLines(Log::Level::Info, "the first complaint") == 1 && buildLines(Log::Level::Error, "the first complaint") == 0,
              "with nothing filtered the output is streamed once and not said again");

    Log::LevelSpec errorsOnly;
    errorsOnly.base = Log::Level::Warning;
    Log::SetLevels(errorsOnly);
    Log::Clear();
    CHECK(rebuild.Start(fails));
    rebuild.Wait();
    CHECK_MSG(!rebuild.LastSucceeded(), "it failed");
    CHECK_MSG(buildLines(Log::Level::Error, "the first complaint") == 1 && buildLines(Log::Level::Error, "the second complaint") == 1,
              "the compiler's words arrive as errors, which no level hides");
    CHECK_MSG(buildLines(Log::Level::Error, "exit code 1") == 1, "and the result with them");

    // A long output keeps its end, and says how much of its start it left out.
    std::ofstream(folder / "long.cmake") << "foreach(i RANGE 1 1100)\n  message(NOTICE \"line ${i} of the output\")\nendforeach()\n"
                                            "message(FATAL_ERROR \"last\")\n";
    PluginBuild longFails;
    longFails.argv = {kCMake, "-P", "long.cmake"};
    longFails.directory = folder;
    Log::Clear();
    CHECK(rebuild.Start(longFails));
    rebuild.Wait();
    CHECK_MSG(buildLines(Log::Level::Error, "line 1100 of the output") == 1, "the end of a long output is there");
    CHECK_MSG(buildLines(Log::Level::Error, "line 1 of the output") == 0, "its first line is not");
    CHECK_MSG(buildLines(Log::Level::Error, "earlier lines not shown") == 1, "and the log says so");

    // A build that succeeds says nothing more, filtered or not.
    PluginBuild works;
    works.argv = {kCMake, "-E", "echo", "quietly built"};
    Log::Clear();
    CHECK(rebuild.Start(works));
    rebuild.Wait();
    CHECK_MSG(rebuild.LastSucceeded() && buildLines(Log::Level::Error, "quietly built") == 0, "a success is not repeated as an error");

    Log::SetLevels(Log::LevelSpec{});
    Log::Clear();
}

static void runTests() {
    const ::test::OwnTempFolder ownTemp("platform");
    testADesktopWindowHasNoSafeAreaInsets();
    testInsetsCompareByValue();
    testAProgramsLinesArriveAndItsExitCodeIsSaid();
    testBothStreamsArriveAndTheFolderIsTheOneAsked();
    testCancellingEndsTheProgramAndEverythingItStarted();
    testTheBuildIsFoundByTheCacheBesideTheProgramOrAboveIt();
    testARebuildRunsOnItsOwnThreadAndSaysWhatItCameTo();
    testAFailedBuildsOutputReachesAFilteredLog();
}

TEST_MAIN("test_platform", 162)

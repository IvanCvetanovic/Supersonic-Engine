// Tests for core/Assert.hpp: the engine's ENSURE, ASSERT and VERIFY.
//
// Asserts are a build switch, and a tree can only be configured one way, so both modes are held by two translation units of this target (assert_mode_on.cpp and
// assert_mode_off.cpp, each defining SUPERSONIC_ENABLE_ASSERTS itself). ENSURE is in every build and is used from this file.

#include "TestHarness.hpp"
#include "assert_modes.hpp"
#include "core/Assert.hpp"
#include "core/Log.hpp"
#include "core/MaterialSystem.hpp"

#include <entt/entt.hpp>

#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <csignal>
#include <cstdio>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace Supersonic;

namespace {

struct Recorded {
    std::string expression;
    std::string file;
    int line;
    std::string message;
    bool fatal;
};
std::mutex g_mutex;
std::vector<Recorded> g_recorded;

// What a fatal failure throws here, so that a suite can go on: the handler runs before std::abort().
struct FatalThrown {};

void record(const Assert::Failure& failure) {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_recorded.push_back({failure.expression, failure.file, failure.line, failure.message, failure.fatal});
    }
    if (failure.fatal) throw FatalThrown{};
}

// The harness counts a failed ENSURE as a failure of the suite, so a case that provokes one installs its own handler and puts the harness's back.
struct Recording {
    Assert::Handler previous = Assert::SetHandler(&record);
    Recording() {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_recorded.clear();
    }
    ~Recording() { Assert::SetHandler(previous); }
    std::vector<Recorded> seen() {
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_recorded;
    }
};

std::size_t logLines(const char* category, Log::Level level) {
    std::size_t lines = 0;
    for (const Log::Entry& entry : Log::Snapshot()) lines += entry.category == category && entry.level == level ? 1u : 0u;
    return lines;
}

bool startsWith(const std::string& text, const std::string& prefix) { return text.rfind(prefix, 0) == 0; }

} // namespace

static void testEnsureIsTheConditionAndCountsAFailure() {
    Recording recording;
    const std::uint64_t before = Assert::FailureCount();
    int evaluated = 0;
    const bool held = SUPERSONIC_ENSURE((++evaluated, true));
    CHECK_MSG(held && evaluated == 1, "a true condition is true and evaluated once");
    CHECK_EQ(Assert::FailureCount() - before, 0u);
    const bool broken = SUPERSONIC_ENSURE((++evaluated, false));
    CHECK_MSG(!broken && evaluated == 2, "a false one is false, and evaluated once");
    CHECK_EQ(Assert::FailureCount() - before, 1u);

    // The text is built only for a failure.
    int texts = 0;
    const auto text = [&texts] {
        ++texts;
        return std::string("the reason");
    };
    CHECK(SUPERSONIC_ENSURE_MSG(evaluated == 2, text()));
    CHECK_EQ(texts, 0);
    CHECK(!SUPERSONIC_ENSURE_MSG(evaluated == 3, text()));
    CHECK_EQ(texts, 1);

    // A pointer, and anything with an explicit bool.
    const std::unique_ptr<int> nothing;
    const int something = 1;
    // Named, not `&something` in the condition: GCC 11 warns (-Waddress) that the address of a local is never null.
    const int* const pointer = &something;
    CHECK(!SUPERSONIC_ENSURE(nothing));
    CHECK(SUPERSONIC_ENSURE(pointer));
    CHECK_EQ(Assert::FailureCount() - before, 3u);
}

static void testTheHandlerIsToldWhatFailed() {
    Log::Clear();
    Recording recording;
    const int line = __LINE__ + 1;
    CHECK(!SUPERSONIC_ENSURE_MSG(2 + 2 == 5, "arithmetic"));
    const std::vector<Recorded> seen = recording.seen();
    CHECK_EQ(seen.size(), 1u);
    if (seen.size() != 1) return;
    CHECK_MSG(seen[0].expression == "2 + 2 == 5", "the expression as written: " + seen[0].expression);
    CHECK_MSG(startsWith(seen[0].file, "tests/test_assert.cpp") || startsWith(seen[0].file, "tests\\test_assert.cpp"), "from tests/ on: " + seen[0].file);
    CHECK_EQ(seen[0].line, line);
    CHECK_MSG(seen[0].message == "arithmetic", "the text: " + seen[0].message);
    CHECK(!seen[0].fatal);

    CHECK_EQ(logLines("Ensure", Log::Level::Error), 1u);
    bool said = false;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.category != "Ensure") continue;
        said = entry.message == seen[0].file + ":" + std::to_string(line) + ": 2 + 2 == 5: arithmetic";
        CHECK_MSG(said, "file:line: expression: text, got '" + entry.message + "'");
    }
    CHECK(said);
    Log::Clear();
}

static void testOneLogLineAPerCallSiteAndACountPerFailure() {
    Log::Clear();
    Recording recording;
    const std::uint64_t before = Assert::FailureCount();
    for (int i = 0; i < 3; ++i) {
        CHECK(!SUPERSONIC_ENSURE(i < 0));
    }
    CHECK_EQ(Assert::FailureCount() - before, 3u);
    CHECK_EQ(recording.seen().size(), 3u);
    CHECK_EQ(logLines("Ensure", Log::Level::Error), 1u);
    CHECK(!SUPERSONIC_ENSURE(before == ~std::uint64_t{0}));
    CHECK_EQ(logLines("Ensure", Log::Level::Error), 2u);
    Log::Clear();
}

static void testFourThreadsFailingOneSiteCountEveryFailureAndLogOnce() {
    Log::Clear();
    Recording recording;
    const std::uint64_t before = Assert::FailureCount();
    const auto fail = [] { return SUPERSONIC_ENSURE(Assert::FailureCount() == ~std::uint64_t{0}); };
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&fail] {
            for (int i = 0; i < 1000; ++i) fail();
        });
    }
    for (std::thread& thread : threads) thread.join();
    CHECK_EQ(Assert::FailureCount() - before, 4000u);
    CHECK_EQ(recording.seen().size(), 4000u);
    CHECK_EQ(logLines("Ensure", Log::Level::Error), 1u);
    Log::Clear();
}

static void testSettingAHandlerReturnsTheOneThereWas() {
    const Assert::Handler harness = Assert::SetHandler(&record);
    CHECK_MSG(harness != nullptr, "there is one already (TEST_MAIN's), and it is returned");
    const Assert::Handler mine = Assert::SetHandler(nullptr);
    CHECK(mine == &record);
    const Assert::Handler standard = Assert::SetHandler(harness);
    CHECK_MSG(standard != nullptr && standard != &record && standard != harness, "nullptr restores the default, a handler of its own");
    const std::uint64_t before = Assert::FailureCount();
    {
        // The default does nothing beyond the log line: a failure counts and goes on.
        Assert::SetHandler(nullptr);
        CHECK(!SUPERSONIC_ENSURE(harness == nullptr));
        Assert::SetHandler(harness);
    }
    CHECK_EQ(Assert::FailureCount() - before, 1u);
}

static void testDisabledAssertsEvaluateNothingAndVerifyStillDoes() {
    Recording recording;
    const std::uint64_t before = Assert::FailureCount();
    int evaluations = 0;
    assert_modes::offAssert(evaluations, false);
    CHECK_MSG(evaluations == 0, "ASSERT evaluates nothing when disabled");
    CHECK_EQ(assert_modes::offVerify(evaluations, 0), 0);
    CHECK_MSG(evaluations == 1, "VERIFY is evaluated in every build");
    CHECK_EQ(assert_modes::offVerify(evaluations, 9), 9);
    CHECK_EQ(Assert::FailureCount() - before, 0u);
    CHECK(recording.seen().empty());
}

static void testEnabledAssertsAreFatal() {
    Log::Clear();
    Recording recording;
    const std::uint64_t before = Assert::FailureCount();
    int evaluations = 0;
    assert_modes::onAssert(evaluations, true);
    CHECK_EQ(evaluations, 1);
    CHECK_EQ(assert_modes::onVerify(evaluations, 7), 7);
    int value = 5;
    CHECK_MSG(&assert_modes::onVerifyKeepsAReference(value) == &value, "VERIFY of an lvalue is that lvalue");
    CHECK_EQ(Assert::FailureCount() - before, 0u);

    bool threw = false;
    try {
        assert_modes::onAssert(evaluations, false);
    } catch (const FatalThrown&) {
        threw = true;
    }
    CHECK_MSG(threw, "ASSERT reaches the handler");
    threw = false;
    try {
        assert_modes::onVerify(evaluations, 0);
    } catch (const FatalThrown&) {
        threw = true;
    }
    CHECK_MSG(threw, "and so does VERIFY");
    CHECK_EQ(Assert::FailureCount() - before, 2u);
    const std::vector<Recorded> seen = recording.seen();
    CHECK_EQ(seen.size(), 2u);
    if (seen.size() != 2) return;
    CHECK_MSG(seen[0].fatal && seen[1].fatal, "both fatal");
    CHECK_MSG(seen[0].expression == "(++evaluations, condition)", "ASSERT's expression: " + seen[0].expression);
    CHECK_MSG(seen[1].expression == "(++evaluations, value)", "VERIFY's: " + seen[1].expression);
    CHECK_MSG(seen[0].file.find("assert_mode_on.cpp") != std::string::npos && seen[0].line > 0, "where: " + seen[0].file);
    CHECK_EQ(logLines("Assert", Log::Level::Error), 2u);
    Log::Clear();
}

#if !defined(_WIN32)
// TEST_MAIN's handler makes a failed ENSURE a failure of the suite, which only a child's own summary can show.
static void testTheHarnessCountsAFailedEnsureAsAFailure() {
    std::fflush(nullptr);
    const pid_t child = ::fork();
    if (child == 0) {
        ::test::countEnsureFailures();
        CHECK(!SUPERSONIC_ENSURE(false));  // the check holds, and the ensure fails
        const int code = ::test::summary("child", 0);
        std::fflush(nullptr);
        ::_exit(code);
    }
    CHECK(child > 0);
    int status = 0;
    CHECK(::waitpid(child, &status, 0) == child);
    CHECK_MSG(WIFEXITED(status) && WEXITSTATUS(status) == 1, "the child's suite failed: status " + std::to_string(status));
}

// With the default handler a fatal failure ends the process by abort(), which only a child process can show.
static void testAFatalFailureAbortsTheProcess() {
    std::fflush(nullptr);
    const pid_t child = ::fork();
    if (child == 0) {
        Assert::SetHandler(nullptr);
        int evaluations = 0;
        assert_modes::onAssert(evaluations, false);
        ::_exit(0);  // not reached
    }
    CHECK(child > 0);
    int status = 0;
    CHECK(::waitpid(child, &status, 0) == child);
    CHECK_MSG(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT, "the child ended by abort: status " + std::to_string(status));
}
#endif

static void testASourcePathStartsAtTheEnginesFolders() {
    struct Row {
        const char* file;
        const char* expected;
    };
    const Row rows[] = {
        {"/home/u/Supersonic-Engine/src/core/A.cpp", "src/core/A.cpp"},
        {"C:\\dev\\engine\\tests\\test_x.cpp", "tests\\test_x.cpp"},
        {"/opt/tests/engine/src/core/B.cpp", "src/core/B.cpp"},
        {"/w/plugins/sample/P.cpp", "plugins/sample/P.cpp"},
        {"src/C.cpp", "src/C.cpp"},
        {"/home/u/game/Foo.cpp", "Foo.cpp"},
        {"/x/mysrc/Foo.cpp", "Foo.cpp"},
        {"/x/src", "src"},
        {"Foo.cpp", "Foo.cpp"},
        {"", ""},
    };
    for (const Row& row : rows) {
        CHECK_MSG(std::strcmp(Assert::SourcePath(row.file), row.expected) == 0,
                  std::string("'") + row.file + "' is logged as '" + row.expected + "', got '" + Assert::SourcePath(row.file) + "'");
    }
}

// The two engine sites that use ENSURE today. Each was a silent "cannot happen" and still returns as it did; EntityListCodec's cannot be driven from outside.
static void testTheUvTransformGatherEnsuresItsCapacity() {
    Recording recording;
    entt::registry registry;
    std::vector<UvTransform> out;
    const std::uint64_t before = Assert::FailureCount();
    CHECK_EQ(MaterialSystem::GatherUvTransforms(registry, out, 4), 1u);
    CHECK_EQ(Assert::FailureCount() - before, 0u);
    CHECK_EQ(MaterialSystem::GatherUvTransforms(registry, out, 0), 1u);
    CHECK_EQ(Assert::FailureCount() - before, 1u);
    CHECK(out.size() == 1u);
    const std::vector<Recorded> seen = recording.seen();
    CHECK(seen.size() == 1u && seen[0].expression == "capacity != 0");
}

static void runTests() {
#if !defined(_WIN32)
    testTheHarnessCountsAFailedEnsureAsAFailure();  // these two first: before this process has made a thread
    testAFatalFailureAbortsTheProcess();
#endif
    testEnsureIsTheConditionAndCountsAFailure();
    testTheHandlerIsToldWhatFailed();
    testOneLogLineAPerCallSiteAndACountPerFailure();
    testFourThreadsFailingOneSiteCountEveryFailureAndLogOnce();
    testSettingAHandlerReturnsTheOneThereWas();
    testDisabledAssertsEvaluateNothingAndVerifyStillDoes();
    testEnabledAssertsAreFatal();
    testASourcePathStartsAtTheEnginesFolders();
    testTheUvTransformGatherEnsuresItsCapacity();
}

// The floor is the count; the two cases that need a child process are not built on Windows.
#if defined(_WIN32)
TEST_MAIN("test_assert", 72)
#else
TEST_MAIN("test_assert", 78)
#endif

#pragma once

// A deliberately tiny, dependency-free assertion harness.
//
// The engine vendors no test framework, and pulling one in for a handful of
// pure-logic checks would cost more than it returns. Each test binary is a
// plain executable that returns non-zero on failure, which is all CTest needs.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#if defined(_MSC_VER)
#include <crtdbg.h>
#endif

// The engine's assertions, where the engine is on the include path: the harness is header-only, and a build that links no SupersonicCore has none to hook.
#if __has_include("core/Assert.hpp")
#include "core/Assert.hpp"
#define SUPERSONIC_TEST_HAS_ASSERT 1
#endif

namespace test {

#if defined(_MSC_VER) && defined(_DEBUG)
// The debug CRT reports an assertion - including MSVC's checked STL ("vector subscript out
// of range") - through _CrtDbgReport, which opens a modal dialog and WAITS FOR A CLICK. In
// CI nobody clicks: one such assertion held a job for 86 minutes until its cap cancelled
// it. The hook prints the message and ends the process with a failing exit code instead,
// so it costs the one test and says what happened.
inline int __cdecl crtReportHook(int type, char* message, int* returnValue) {
    if (type == _CRT_ASSERT || type == _CRT_ERROR) {
        std::fprintf(stderr, "CRT assertion (the suite is ended, not left on a dialog): %s\n",
                     message != nullptr ? message : "(no message)");
        std::fflush(stderr);
        std::_Exit(3);
    }
    if (returnValue != nullptr) *returnValue = 0;
    return 0;   // _CRT_WARN and the rest: carry on as the CRT would
}
#endif

// Called first by TEST_MAIN. No dialogs from the runtime: neither the CRT's assertions
// (above) nor abort()'s message box, and runtime errors go to stderr. A no-op off MSVC.
inline void noModalDialogs() {
#if defined(_MSC_VER)
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _set_error_mode(_OUT_TO_STDERR);
#if defined(_DEBUG)
    _CrtSetReportHook(&crtReportHook);
#endif
#endif
}

inline int g_failures = 0;
// Failed SUPERSONIC_ENSUREs (S29), which count as failures of the suite. Atomic, unlike the counters beside it: an ensure fails on whichever thread ran it.
inline std::atomic<int> g_ensureFailures{0};
inline int g_checks = 0;
inline int g_notChecked = 0;
inline std::string g_notCheckedWhat;

// What TEST_MAIN installs: a failed ENSURE (or a fatal failure on its way to abort) is printed and counted. A case that provokes one on purpose installs its own
// handler and puts this one back.
inline void countEnsureFailures() {
#if defined(SUPERSONIC_TEST_HAS_ASSERT)
    ::Supersonic::Assert::SetHandler([](const ::Supersonic::Assert::Failure& failure) {
        ++g_ensureFailures;
        std::printf("  FAIL %s:%d\n    %s failed: %s%s%s\n", failure.file, failure.line, failure.fatal ? "an assert" : "an ensure", failure.expression,
                    failure.message[0] != '\0' ? "\n    " : "", failure.message);
        std::fflush(stdout);
    });
#endif
}

inline void report(bool ok, const char* expr, const char* file, int line, const std::string& extra) {
    ++g_checks;
    if (ok) return;
    ++g_failures;
    std::printf("  FAIL %s:%d\n    %s\n", file, line, expr);
    if (!extra.empty()) std::printf("    %s\n", extra.c_str());
}

// A case that cannot run HERE (a script plugin that is not beside the test binary, a process with more privilege than the contrast it makes needs) says so with this and returns.
// It prints the line, counts ONE check (so a suite's floor counts the case as it always did), and remembers: a suite that ends with no failure and at least one such case prints
// `SKIPPED: ...` and returns 77 (see summary), which ctest lists as Skipped for a suite registered with SKIP_RETURN_CODE 77 (tests/CMakeLists.txt). A leg that did not run is never
// a pass, however many other checks did. A suite that never calls it is unchanged.
inline void notChecked(const std::string& what) {
    std::printf("  NOT CHECKED here: %s\n", what.c_str());
    ++g_notChecked;
    if (!g_notCheckedWhat.empty()) g_notCheckedWhat += "; ";
    g_notCheckedWhat += what;
    report(true, "(NOT CHECKED)", __FILE__, __LINE__, what);
}

// The names beside `path` that a writer's temporary would carry: `<name>.tmp`, `<name>.tmp-<token>`, `<name>.part`. A check that "no temporary is
// left" used to look for the one fixed name `<name>.tmp`; AtomicFile's temps are unique since S20, so a check for that name alone can never fail.
inline std::vector<std::string> tempFilesBeside(const std::string& path) {
    namespace fs = std::filesystem;
    std::vector<std::string> found;
    std::error_code ec;
    const fs::path file(path);
    const fs::path folder = file.parent_path().empty() ? fs::path(".") : file.parent_path();
    const std::string base = file.filename().string();
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.rfind(base + ".tmp", 0) == 0 || name.rfind(base + ".part", 0) == 0) found.push_back(name);
    }
    std::sort(found.begin(), found.end());
    return found;
}

// What the environment holds for `name`, or nothing. std::getenv is what MSVC calls unsafe (C4996, an error under /WX), so the Windows branch asks the CRT for a copy.
inline std::optional<std::string> environmentValue(const char* name) {
#if defined(_WIN32)
    char* text = nullptr;
    size_t length = 0;
    std::optional<std::string> out;
    if (_dupenv_s(&text, &length, name) == 0 && text != nullptr) out = text;
    std::free(text);
    return out;
#else
    const char* value = std::getenv(name);
    if (value == nullptr) return std::nullopt;
    return std::string(value);
#endif
}

// Unsets an environment variable for the life of the object and puts back what it held. SUPERSONIC_USER_DATA moves every player folder (S20), so a developer who exports it
// for portable runs made two suites that assume the platform's own root fail with nothing to say why; a suite that asks "where does it go with nothing set" scrubs it first.
class ScopedUnsetEnv {
public:
    explicit ScopedUnsetEnv(const char* name) : m_name(name) {
        if (const std::optional<std::string> value = environmentValue(name)) {
            m_had = true;
            m_value = *value;
        }
        set(nullptr);
    }
    ~ScopedUnsetEnv() { set(m_had ? m_value.c_str() : nullptr); }
    ScopedUnsetEnv(const ScopedUnsetEnv&) = delete;
    ScopedUnsetEnv& operator=(const ScopedUnsetEnv&) = delete;

private:
    void set(const char* value) const {
#if defined(_WIN32)
        _putenv_s(m_name.c_str(), value != nullptr ? value : "");
#else
        if (value != nullptr) ::setenv(m_name.c_str(), value, 1);
        else ::unsetenv(m_name.c_str());
#endif
    }
    std::string m_name;
    std::string m_value;
    bool m_had{false};
};

// The temp directory, moved for the life of the object into a new folder that is removed with everything in it. A suite that writes under std::filesystem::temp_directory_path() declares one as the first
// line of runTests(), and need not remember each file. TMPDIR (TMP and TEMP on Windows: what temp_directory_path() and a child process read) names the folder, and is put back after.
// Only the folder this object made is removed: create_directory says it was not there before. KEPT, and its path printed, when a check or an ensure has failed, so that what the failure left can be
// looked at; a crash, an abort or a std::exit keeps it too. A forked child must leave by _exit, as the ones here do, or it removes its parent's folder.
class OwnTempFolder {
public:
    explicit OwnTempFolder(const std::string& suite) {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path base = fs::temp_directory_path(ec);
        if (ec) return;
        // Letters, and no vowels: a suite searches its log for numbers, and a run of digits in the folder's name would match them.
        std::string stamp;
        for (auto t = static_cast<unsigned long long>(std::chrono::steady_clock::now().time_since_epoch().count()); stamp.size() < 5; t /= 20)
            stamp += "bcdfghjklmnpqrstvwxz"[t % 20];
        for (int n = 0; n < 100 && m_path.empty(); ++n) {
            const fs::path candidate = base / ("ss_" + suite + "_" + stamp + "_" + std::to_string(n));
            if (fs::create_directory(candidate, ec)) m_path = candidate;
        }
        if (m_path.empty()) return;   // nothing was made, so nothing is moved and nothing will be removed
        for (const Char* name : kNames) {
            m_before.push_back(read(name));
            write(name, m_path.native());
        }
    }
    ~OwnTempFolder() {
        if (m_path.empty()) return;
        for (std::size_t i = 0; i < m_before.size(); ++i) write(kNames[i], m_before[i]);
        if (g_failures != 0 || g_ensureFailures.load() != 0) {
            std::printf("  kept for a look, because a check failed: %s\n", m_path.string().c_str());
            return;
        }
        std::error_code ec;
        makeRemovable(m_path);
        std::filesystem::remove_all(m_path, ec);
        if (ec) std::printf("  NOTE: could not remove %s: %s\n", m_path.string().c_str(), ec.message().c_str());
    }
    OwnTempFolder(const OwnTempFolder&) = delete;
    OwnTempFolder& operator=(const OwnTempFolder&) = delete;

private:
    // Wide on Windows: a profile folder outside the ANSI code page must survive the round trip.
    using Char = std::filesystem::path::value_type;
    using Text = std::filesystem::path::string_type;
#if defined(_WIN32)
    static constexpr const Char* kNames[] = {L"TMP", L"TEMP"};
    static std::optional<Text> read(const Char* name) {
        wchar_t* text = nullptr;
        size_t length = 0;
        std::optional<Text> out;
        if (_wdupenv_s(&text, &length, name) == 0 && text != nullptr) out = text;
        std::free(text);
        return out;
    }
    static void write(const Char* name, const std::optional<Text>& value) { _wputenv_s(name, value ? value->c_str() : L""); }
#else
    static constexpr const Char* kNames[] = {"TMPDIR"};
    static std::optional<Text> read(const Char* name) { return environmentValue(name); }
    static void write(const Char* name, const std::optional<Text>& value) {
        if (value) ::setenv(name, value->c_str(), 1);
        else ::unsetenv(name);
    }
#endif

    // A case may leave a folder or a file read-only, which stops the removal. A symlink is left alone: what it points at is not ours.
    static void makeRemovable(const std::filesystem::path& at) {
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::file_status status = fs::symlink_status(at, ec);
        if (ec || fs::is_symlink(status)) return;
        const bool folder = fs::is_directory(status);
        fs::permissions(at, folder ? fs::perms::owner_all : fs::perms::owner_write, fs::perm_options::add, ec);
        if (!folder) return;
        for (fs::directory_iterator it(at, ec), end; !ec && it != end; it.increment(ec)) makeRemovable(it->path());
    }

    std::filesystem::path m_path;
    std::vector<std::optional<Text>> m_before;
};

// The bytes a text-mode stream writes for `text`: on Windows every '\n' becomes "\r\n". For a suite that compares, byte for byte, a file the engine
// wrote in text mode.
inline std::string textModeBytes(const std::string& text) {
#if defined(_WIN32)
    std::string out;
    for (const char c : text) {
        if (c == '\n') out += '\r';
        out += c;
    }
    return out;
#else
    return text;
#endif
}

inline bool nearly(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps;
}

// minChecks is the floor below which "no failures" stops meaning anything.
//
// g_checks was tracked and never used, so a suite that ran zero assertions
// exited 0 and CTest reported it green. That is not hypothetical: test_gltf
// skipped five of its seven cases when its fixture was not reachable from the
// working directory, printed a note, and passed. The floor turns a suite that
// quietly stopped testing into a red run, which is the only way anyone finds
// out. It is set per suite well below the real count, so adding or removing a
// handful of checks does not trip it - only a wholesale skip does.
inline int summary(const char* suite, int minChecks) {
    g_failures += g_ensureFailures.exchange(0);
    std::printf("%s: %d checks, %d failures\n", suite, g_checks, g_failures);
    if (g_checks < minChecks) {
        std::printf("  FAIL %s ran %d checks, expected at least %d - the suite skipped work\n",
                    suite, g_checks, minChecks);
        return 1;
    }
    if (g_failures != 0) return 1;
    if (g_notChecked > 0) {
        std::printf("SKIPPED: %s passed every check it made, but %d case(s) could not run here and were NOT CHECKED: %s\n", suite, g_notChecked, g_notCheckedWhat.c_str());
        return 77;
    }
    return 0;
}

} // namespace test

#define CHECK(expr) \
    ::test::report((expr), #expr, __FILE__, __LINE__, {})

#define CHECK_MSG(expr, msg) \
    ::test::report((expr), #expr, __FILE__, __LINE__, (msg))

// Both arguments are evaluated exactly once.
//
// These used to mention each argument twice - once to compare, once to build
// the failure message - and the order of the two is unspecified. A call with a
// side effect therefore ran twice, in whichever order the compiler chose, and
// the message reported a different evaluation than the one compared. The
// symptom is a test failing with "got 1, expected 1", which sends you looking
// for a bug in the code under test.
#define CHECK_NEAR(a, b) \
    do { \
        const auto _checkA = (a); \
        const auto _checkB = (b); \
        ::test::report(::test::nearly(_checkA, _checkB), #a " ~= " #b, __FILE__, __LINE__, \
            "got " + std::to_string(_checkA) + ", expected " + std::to_string(_checkB)); \
    } while (false)

#define CHECK_EQ(a, b) \
    do { \
        const auto _checkA = (a); \
        const auto _checkB = (b); \
        ::test::report(_checkA == _checkB, #a " == " #b, __FILE__, __LINE__, \
            "got " + std::to_string(_checkA) + ", expected " + std::to_string(_checkB)); \
    } while (false)

// Two arguments, deliberately: every suite must state its floor. A default
// would let a new suite be written without one, which is the case the floor
// exists to catch.
#define TEST_MAIN(suite, minChecks) \
    int main() { ::test::noModalDialogs(); ::test::countEnsureFailures(); runTests(); return ::test::summary(suite, minChecks); }

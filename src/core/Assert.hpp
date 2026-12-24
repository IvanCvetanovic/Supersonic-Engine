#pragma once

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

// Whether SUPERSONIC_ASSERT checks. CMake defines this for SUPERSONIC_ENABLE_ASSERTS=ON or OFF; AUTO defines nothing and falls back to NDEBUG, so a Debug build checks
// and a Release build does not.
#ifndef SUPERSONIC_ENABLE_ASSERTS
#  ifdef NDEBUG
#    define SUPERSONIC_ENABLE_ASSERTS 0
#  else
#    define SUPERSONIC_ENABLE_ASSERTS 1
#  endif
#endif

// ---- The macros ----------------------------------------------------------------------------------------------------------------------------------
//
//   SUPERSONIC_ENSURE(expr), SUPERSONIC_ENSURE_MSG(expr, text)   In every build, not fatal, and the condition is the value:
//                                                                  if (!SUPERSONIC_ENSURE(p)) return;
//   SUPERSONIC_ASSERT(expr)                                       When asserts are enabled, a false is fatal; disabled, nothing is evaluated.
//   SUPERSONIC_VERIFY(expr)                                       Evaluated in every build and returned; when asserts are enabled a false is fatal.
//
// Prefixed, because Apple's AssertMacros.h defines check, verify and require. __FILE__ and __LINE__, one level of macro (the old MSVC preprocessor).
//
// A failed ENSURE counts, calls the handler and logs ONE Error line (category `Ensure`, `file:line: expression`) per call site. A failed ASSERT or VERIFY counts, logs
// (category `Assert`), calls the handler with `fatal` true, breaks into an attached debugger (MSVC) and calls std::abort(). A handler may throw, which a suite does.

namespace Supersonic {
namespace Assert {

struct Failure {
    const char* expression;
    // __FILE__ from its last src/, tests/ or plugins/ component on (SourcePath), so a player's log does not carry the build machine's folders.
    const char* file;
    int line;
    // SUPERSONIC_ENSURE_MSG's text, "" for the others.
    const char* message;
    bool fatal;
};

using Handler = void (*)(const Failure&);

// Replaces the handler and returns the one there was; nullptr restores the default, which does nothing (the log line is written either way). Safe from any thread.
Handler SetHandler(Handler handler);

// Every failed ENSURE, ASSERT and VERIFY of this process so far: what a --fail-on-ensure run looks at.
std::uint64_t FailureCount();

// `file` from its last `src`, `tests` or `plugins` component on, or the file's own name when it has none. Either separator.
const char* SourcePath(const char* file);

// What the macros call; not for use by hand.
bool EnsureFailed(std::atomic<bool>& logged, const char* expression, const char* file, int line, const std::string& message);
// Counts, logs and calls the handler. True when the caller should break into the debugger before it aborts.
bool FatalFailed(const char* expression, const char* file, int line);

template <typename T>
T Identity(T&& value) {
    return std::forward<T>(value);
}

} // namespace Assert
} // namespace Supersonic

#if defined(_MSC_VER)
#define SUPERSONIC_DEBUG_BREAK_() __debugbreak()
#else
#define SUPERSONIC_DEBUG_BREAK_() ((void)0)
#endif

#define SUPERSONIC_ENSURE_MSG(expr, text)                                                                                              \
    (static_cast<bool>(expr) ||                                                                                                        \
     ::Supersonic::Assert::EnsureFailed([]() -> ::std::atomic<bool>& { static ::std::atomic<bool> logged{false}; return logged; }(),    \
                                        #expr, __FILE__, __LINE__, (text)))
#define SUPERSONIC_ENSURE(expr)                                                                                                        \
    (static_cast<bool>(expr) ||                                                                                                        \
     ::Supersonic::Assert::EnsureFailed([]() -> ::std::atomic<bool>& { static ::std::atomic<bool> logged{false}; return logged; }(),    \
                                        #expr, __FILE__, __LINE__, {}))

#if SUPERSONIC_ENABLE_ASSERTS
#define SUPERSONIC_ASSERT(expr)                                                                \
    do {                                                                                        \
        if (!static_cast<bool>(expr)) {                                                         \
            if (::Supersonic::Assert::FatalFailed(#expr, __FILE__, __LINE__)) SUPERSONIC_DEBUG_BREAK_(); \
            ::std::abort();                                                                     \
        }                                                                                       \
    } while (false)
#define SUPERSONIC_VERIFY(expr) ::Supersonic::Assert::Verify((expr), #expr, __FILE__, __LINE__)

namespace Supersonic {
namespace Assert {

// The enabled VERIFY: the value handed back (by reference for an lvalue, by value for a temporary).
template <typename T>
T Verify(T&& value, const char* expression, const char* file, int line) {
    if (!static_cast<bool>(value)) {
        if (FatalFailed(expression, file, line)) SUPERSONIC_DEBUG_BREAK_();
        std::abort();
    }
    return std::forward<T>(value);
}

} // namespace Assert
} // namespace Supersonic
#else
// sizeof: nothing is evaluated, and the names stay used (no unused-variable warning in a release build).
#define SUPERSONIC_ASSERT(expr) ((void)sizeof(!(expr)))
#define SUPERSONIC_VERIFY(expr) ::Supersonic::Assert::Identity(expr)
#endif

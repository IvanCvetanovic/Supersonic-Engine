#pragma once

// HOW MANY TIMES A CALL ASKED THE ALLOCATOR, for the speed suite's ceilings.
//
// Included only by the executables that count (test_speed, test_aidebug, tools/bench/speed_bench and spawn_bench), each of which defines
// SUPERSONIC_DEFINE_ALLOCATION_COUNTER once before including it: that is what replaces the global operator new, and it replaces
// it in no other program.
//
// IT COUNTS ONLY WHERE THE COUNT MEANS SOMETHING. The number of allocations a call makes depends on the standard library (how a
// vector grows, how long a string must be to stay off the heap), and MSVC's Debug iterators allocate; under a sanitizer the
// allocator is the sanitizer's and replacing operator new beside it is a second opinion about who owns what. So the counter is
// compiled in only for an optimised build (NDEBUG) without a sanitizer, and everywhere else Countable() is false, the suite
// prints "not counted" and asserts nothing. What it asserts, where it counts, is a CEILING keyed by toolchain: the recorded
// number x 1.10 + 8.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <string>

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define SUPERSONIC_UNDER_SANITIZER 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SUPERSONIC_UNDER_SANITIZER 1
#endif

#if defined(NDEBUG) && !defined(SUPERSONIC_UNDER_SANITIZER) && defined(SUPERSONIC_DEFINE_ALLOCATION_COUNTER)
#define SUPERSONIC_ALLOCATIONS_COUNTABLE 1
#endif

namespace Supersonic::Allocations {

inline std::atomic<uint64_t>& Counter() {
    static std::atomic<uint64_t> count{0};
    return count;
}

// Allocations so far, in this process, from any thread.
inline uint64_t Count() { return Counter().load(std::memory_order_relaxed); }

// Not constexpr, so that `if (!Countable())` is not a constant condition to MSVC (C4127).
inline bool Countable() {
#ifdef SUPERSONIC_ALLOCATIONS_COUNTABLE
    return true;
#else
    return false;
#endif
}

// Why a build does not count, in a word for the line the suite prints.
constexpr const char* WhyNotCounted() {
#ifdef SUPERSONIC_ALLOCATIONS_COUNTABLE
    return "";
#elif defined(SUPERSONIC_UNDER_SANITIZER)
    return "a sanitizer owns the allocator";
#elif !defined(NDEBUG)
    return "a build without NDEBUG (checked iterators allocate)";
#else
    return "this executable does not replace operator new";
#endif
}

// operating system, compiler and its major version, and the standard library: what the number of allocations depends on.
inline std::string ToolchainId() {
#if defined(_WIN32)
    std::string os = "windows";
#elif defined(__APPLE__)
    std::string os = "macos";
#elif defined(__ANDROID__)
    std::string os = "android";
#elif defined(__linux__)
    std::string os = "linux";
#else
    std::string os = "unknown";
#endif
#if defined(__clang__)
    std::string compiler = "clang" + std::to_string(__clang_major__);
#elif defined(_MSC_VER)
    std::string compiler = "msvc";
#elif defined(__GNUC__)
    std::string compiler = "gcc" + std::to_string(__GNUC__);
#else
    std::string compiler = "unknown";
#endif
#if defined(_LIBCPP_VERSION)
    std::string library = "libcxx";
#elif defined(_MSVC_STL_VERSION)
    std::string library = "msvcstl";
#elif defined(__GLIBCXX__)
    std::string library = "libstdcxx";
#else
    std::string library = "unknown";
#endif
    // MSVC's Debug and Release are different standard libraries as far as allocations go; the id says which of the two it is.
#if defined(_MSC_VER) && !defined(__clang__)
#ifdef NDEBUG
    return os + "-" + compiler + "-release";
#else
    return os + "-" + compiler + "-debug";
#endif
#else
    return os + "-" + compiler + "-" + library;
#endif
}

// The ceiling for a recorded number: ten per cent and eight allocations of slack, so that a standard library that grows a vector
// one step differently does not fail the suite and a call that starts allocating in a loop does.
inline uint64_t CeilingFor(uint64_t recorded) {
    return recorded + recorded / 10 + (recorded % 10 != 0 ? 1 : 0) + 8;
}

} // namespace Supersonic::Allocations

#ifdef SUPERSONIC_ALLOCATIONS_COUNTABLE

// The replacement. malloc and free, counted; nothing else about allocation changes.
//
// The two helpers are not inlined on purpose: GCC's -Wmismatched-new-delete follows a pointer from an inlined operator new to an
// inlined operator delete, sees malloc on one side and free on the other of what it believes is a new/delete pair, and reports
// a mismatch that is not there (this IS the pair). Behind a call it cannot follow, there is nothing to report.
namespace Supersonic::Allocations {
#if defined(_MSC_VER)
#define SUPERSONIC_NOINLINE __declspec(noinline)
#else
#define SUPERSONIC_NOINLINE __attribute__((noinline))
#endif
SUPERSONIC_NOINLINE inline void* Acquire(std::size_t size) noexcept {
    Counter().fetch_add(1, std::memory_order_relaxed);
    return std::malloc(size != 0 ? size : 1);
}
SUPERSONIC_NOINLINE inline void Release(void* pointer) noexcept { std::free(pointer); }
} // namespace Supersonic::Allocations

void* operator new(std::size_t size) {
    if (void* pointer = Supersonic::Allocations::Acquire(size)) return pointer;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) {
    if (void* pointer = Supersonic::Allocations::Acquire(size)) return pointer;
    throw std::bad_alloc();
}
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return Supersonic::Allocations::Acquire(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return Supersonic::Allocations::Acquire(size); }
void operator delete(void* pointer) noexcept { Supersonic::Allocations::Release(pointer); }
void operator delete[](void* pointer) noexcept { Supersonic::Allocations::Release(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { Supersonic::Allocations::Release(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { Supersonic::Allocations::Release(pointer); }
void operator delete(void* pointer, const std::nothrow_t&) noexcept { Supersonic::Allocations::Release(pointer); }
void operator delete[](void* pointer, const std::nothrow_t&) noexcept { Supersonic::Allocations::Release(pointer); }

#endif

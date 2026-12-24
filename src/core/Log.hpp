#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Supersonic {

// Engine diagnostics.
//
// There were 139 bare std::cout and std::cerr calls across the engine and no
// logging type of any kind - no level, no category, no sink, no way to redirect
// or filter. Those calls are the whole diagnostic surface for the failures
// users actually hit: why an entity will not move, why a surface is untextured,
// why the engine died during init. None of it reached the window the user was
// looking at, because there was no console panel to reach.
//
// The sites already carried a "[Subsystem]" prefix, so the categories were
// there in spirit; they were just baked into the message text where nothing
// could filter on them.
//
// One thing deliberately does NOT go through here: program output. --help text
// and the --frames profiler report are what the program was asked to produce,
// not diagnostics about producing it, and they belong on stdout whether or not
// anyone is filtering logs.
//
// Nothing in here logs or asserts (core/Assert.hpp logs, through here): a line
// is written under one lock, and a call back in would wait for it forever.
namespace Log {

enum class Level { Trace, Info, Warning, Error };

const char* LevelName(Level level);

// The logcat priority a line of this level is written at on Android: android/log.h's VERBOSE, INFO, WARN and ERROR (2, 4, 5, 6). Split out, and a plain number,
// so that a suite holds the table where there is no NDK; Log.cpp static_asserts it against the header on Android.
int AndroidPriority(Level level);

struct Entry {
    Level level = Level::Info;
    std::string category;
    std::string message;
    // Seconds since the log was first used (the zero of the file sink's elapsed
    // times), and a small ordinal given to each thread at its first line.
    // Diagnostics only: nothing in a run's outcome reads either.
    double seconds{0.0};
    std::uint32_t thread{0};
};

// Writes to the console sink, the file sink and the ring buffer, all under one
// lock, so a line is whole everywhere and the three agree on the order of lines.
// Safe to call from any thread: the job system's workers log, and so does the
// Vulkan debug messenger, which the driver invokes on whichever thread made the
// call. A line the levels below refuse goes nowhere.
void Submit(Level level, std::string category, std::string message);

// A copy, because the editor draws this while other threads may still be
// logging. The buffer is bounded; DroppedCount() reports how many entries fell
// off the back, so a console that has lost history says so instead of quietly
// starting mid-story.
std::vector<Entry> Snapshot();
std::size_t DroppedCount();
void Clear();

// ---- Which lines are taken --------------------------------------------------

// The least level a line needs: `base` for every category without a rule of its
// own, and `categories` for the named ones (matched exactly; the last rule of a
// name wins). There is no "off": an error cannot be silenced. The default takes
// everything.
struct LevelSpec {
    Level base{Level::Trace};
    std::vector<std::pair<std::string, Level>> categories;
};

// "warn", "info,Vulkan=trace": a comma list, where a bare level sets the base and
// `Category=level` one category. The level names are trace, info, warn (or
// warning) and error, in any case; spaces around a word are ignored. On a refusal
// `out` is left alone and `error` says what was wrong.
bool ParseLevelSpec(std::string_view text, LevelSpec& out, std::string& error);
void SetLevels(LevelSpec spec);
bool Enabled(Level level, std::string_view category);

// ---- The file sink ------------------------------------------------------------

// Mirrors everything to a file. A shipped game gets WIN32_EXECUTABLE and has no
// console at all, so without this its diagnostics go nowhere.
struct FileSinkOptions {
    // How many previous files to keep: opening removes `path.N`, renames `path.k` to `path.k+1` and `path` to `path.1`, so the
    // last N runs' logs stay beside the new one. 0 keeps none (the file is truncated, as ever); at most 100.
    int keepPrevious{0};
    // A cap on the file's lines in bytes as the file holds them (FileBytes), 0 for none. The first line that would pass it writes one marker line and the file
    // takes nothing more (the console and the ring go on). Note that the newest lines are the ones a cap loses.
    std::uint64_t maxBytes{0};
};
// The bytes `text` takes in a file opened in text mode: each '\n' is written as CR LF on Windows (`crlf`). Split out so a suite can hold it on any platform.
std::uint64_t FileBytes(std::string_view text, bool crlf);

bool SetFileSink(const std::string& path);
bool SetFileSink(const std::string& path, const FileSinkOptions& options);
void CloseFileSink();

// Opt-in: the file sink's lines then carry the seconds since the first line was
// logged - "INFO +1.234s [Window] ..." instead of "INFO [Window] ...". Off by
// default, so no log anyone reads or diffs changes unless its program asks.
//
// For a shipped game's log, which is what a player sends when a start stalls:
// without times it cannot say a slow start from a stuck one, and the last line
// is all it can name. The console is not stamped, being read live; the in-memory
// entries carry their seconds as a field (Entry::seconds), which the editor's
// Console shows on request.
void SetElapsedTimestamps(bool enabled);

// "+1.234s": the form the file sink writes. Split out so a suite can check it
// without a clock.
std::string FormatElapsed(double seconds);

// ---- Once, and every Nth ------------------------------------------------------

// The count a SUPERSONIC_LOG_ONCE or _EVERY_N call site keeps: true when this
// call is one that logs. Count based and not time based, so a suite can hold it.
inline bool TakeOnce(std::atomic<std::uint64_t>& calls) {
    return calls.fetch_add(1, std::memory_order_relaxed) == 0;
}
inline bool TakeEveryN(std::atomic<std::uint64_t>& calls, long long n) {
    const std::uint64_t every = n > 1 ? static_cast<std::uint64_t>(n) : 1u;
    return calls.fetch_add(1, std::memory_order_relaxed) % every == 0;
}

// Built into an ostringstream and submitted on destruction, so the existing
// call sites keep their streaming form and their ordering.
class Stream {
public:
    Stream(Level level, std::string category)
        : m_level(level), m_category(std::move(category)) {}

    ~Stream() { Submit(m_level, std::move(m_category), m_buffer.str()); }

    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;

    template <typename T>
    Stream& operator<<(const T& value) {
        m_buffer << value;
        return *this;
    }

    // Absorbs a trailing std::endl. The call sites this replaced ended in one,
    // and letting it through would embed a newline in the stored message and
    // put a blank line in the console panel.
    Stream& operator<<(std::ostream& (*)(std::ostream&)) { return *this; }

private:
    Level m_level;
    std::string m_category;
    std::ostringstream m_buffer;
};

} // namespace Log
} // namespace Supersonic

#define SUPERSONIC_LOG_TRACE(category) \
    ::Supersonic::Log::Stream(::Supersonic::Log::Level::Trace, (category))
#define SUPERSONIC_LOG_INFO(category) \
    ::Supersonic::Log::Stream(::Supersonic::Log::Level::Info, (category))
#define SUPERSONIC_LOG_WARN(category) \
    ::Supersonic::Log::Stream(::Supersonic::Log::Level::Warning, (category))
#define SUPERSONIC_LOG_ERROR(category) \
    ::Supersonic::Log::Stream(::Supersonic::Log::Level::Error, (category))

// A line a call site logs once, or on its 1st, (n+1)th, (2n+1)th ... call, used as the macros above are:
//     SUPERSONIC_LOG_ONCE(WARN, "Physics") << "a body with no mass";
// `level` is the word TRACE, INFO, WARN or ERROR. Once per CALL SITE and not per entity, so a warning that names one entity does not use this:
// the second entity's would be hidden (ScriptComponent::warnedMissing keeps one per entity). A `for`, so an `else` after it binds to the `if`
// around it; the count is a static of a lambda of its own per expansion.
#define SUPERSONIC_LOG_CALL_COUNTER_() \
    []() -> ::std::atomic<::std::uint64_t>& { static ::std::atomic<::std::uint64_t> calls{0}; return calls; }()
#define SUPERSONIC_LOG_ONCE(level, category)                                                                      \
    for (bool supersonicLogNow_ = ::Supersonic::Log::TakeOnce(SUPERSONIC_LOG_CALL_COUNTER_()); supersonicLogNow_; \
         supersonicLogNow_ = false)                                                                               \
    SUPERSONIC_LOG_##level(category)
#define SUPERSONIC_LOG_EVERY_N(level, category, n)                                                                       \
    for (bool supersonicLogNow_ = ::Supersonic::Log::TakeEveryN(SUPERSONIC_LOG_CALL_COUNTER_(), (n)); supersonicLogNow_; \
         supersonicLogNow_ = false)                                                                                      \
    SUPERSONIC_LOG_##level(category)

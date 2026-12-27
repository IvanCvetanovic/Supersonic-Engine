// The engine log: a bounded, thread-safe ring of entries with an optional file behind it.
//
// Log had no suite, and it is the one thing every other subsystem talks to when
// something goes wrong - including from the job system's worker threads. The property
// worth pinning is the bound: an engine that runs for an hour with an asset error in
// the frame loop must not grow the log without limit, and must say how much it threw
// away.

#include "TestHarness.hpp"
#include "core/ConsoleView.hpp"
#include "core/Log.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <set>
#include <sstream>
#include <streambuf>
#include <string>
#include <thread>
#include <vector>

using namespace Supersonic;

namespace {

constexpr size_t kCapacity = 2048;   // Log.cpp's, and the reason this test fills past it

std::string slurp(const std::string& path) {
    std::ifstream file(path);
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

// A console that keeps every write it is handed, one string per call. It has no put area, so a stream formatting a line in pieces
// makes several calls, and a line written whole makes one. Its own lock, because a log that does not take one would otherwise break
// this recorder instead of failing the case.
class RecordingBuffer : public std::streambuf {
public:
    std::vector<std::string> Writes() {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_writes;
    }

protected:
    std::streamsize xsputn(const char* text, std::streamsize count) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_writes.emplace_back(text, static_cast<std::size_t>(count));
        return count;
    }
    int_type overflow(int_type c) override {
        if (!traits_type::eq_int_type(c, traits_type::eof())) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_writes.emplace_back(1, traits_type::to_char_type(c));
        }
        return traits_type::not_eof(c);
    }

private:
    std::mutex m_mutex;
    std::vector<std::string> m_writes;
};

// std::cout and std::cerr into a recorder each, for the life of the object.
struct RecordedConsole {
    RecordingBuffer out;
    RecordingBuffer err;
    std::streambuf* oldOut = std::cout.rdbuf(&out);
    std::streambuf* oldErr = std::cerr.rdbuf(&err);
    ~RecordedConsole() {
        std::cout.rdbuf(oldOut);
        std::cerr.rdbuf(oldErr);
    }
};

// Whether a console write is one whole line of the log: "[category] message" and one newline, at its end.
bool wholeLine(const std::string& write) {
    return write.size() > 3 && write.front() == '[' && write.back() == '\n' && write.find('\n') == write.size() - 1 &&
           write.find("] ") != std::string::npos;
}

std::vector<std::string> messagesOf(const std::string& category) {
    std::vector<std::string> messages;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.category == category) messages.push_back(entry.message);
    }
    return messages;
}

} // namespace

static void testALevelHasAName() {
    CHECK(std::string(Log::LevelName(Log::Level::Trace)) == "TRACE");
    CHECK(std::string(Log::LevelName(Log::Level::Info)) == "INFO");
    CHECK(std::string(Log::LevelName(Log::Level::Warning)) == "WARN");
    CHECK(std::string(Log::LevelName(Log::Level::Error)) == "ERROR");
}

static void testEntriesComeBackInTheOrderTheyWereSubmitted() {
    Log::Clear();
    Log::Submit(Log::Level::Info, "alpha", "first");
    Log::Submit(Log::Level::Warning, "beta", "second");
    Log::Submit(Log::Level::Error, "gamma", "third");

    const auto entries = Log::Snapshot();
    CHECK_EQ(static_cast<int>(entries.size()), 3);
    if (entries.size() != 3) return;
    CHECK(entries[0].category == "alpha" && entries[0].message == "first" && entries[0].level == Log::Level::Info);
    CHECK(entries[1].category == "beta" && entries[1].level == Log::Level::Warning);
    CHECK(entries[2].message == "third" && entries[2].level == Log::Level::Error);
    Log::Clear();
}

static void testAStreamIsOneEntryAndFlushesWhenItEnds() {
    Log::Clear();
    SUPERSONIC_LOG_INFO("stream") << "loaded " << 42 << " things in " << 1.5f << "s" << std::endl;
    SUPERSONIC_LOG_ERROR("stream") << "bad";

    const auto entries = Log::Snapshot();
    CHECK_EQ(static_cast<int>(entries.size()), 2);
    if (entries.size() != 2) return;
    CHECK_MSG(entries[0].message == "loaded 42 things in 1.5s",
              "the pieces are one message, and std::endl is not part of it: '" + entries[0].message + "'");
    CHECK(entries[1].level == Log::Level::Error && entries[1].message == "bad");
    Log::Clear();
}

static void testTheLogIsBoundedAndSaysWhatItDropped() {
    Log::Clear();
    constexpr size_t kExtra = 25;
    for (size_t i = 0; i < kCapacity + kExtra; ++i) {
        Log::Submit(Log::Level::Trace, "flood", std::to_string(i));
    }

    const auto entries = Log::Snapshot();
    CHECK_MSG(entries.size() == kCapacity, "the log holds no more than its capacity");
    CHECK_MSG(Log::DroppedCount() == kExtra, "and counts what it threw away");
    if (entries.size() == kCapacity) {
        CHECK_MSG(entries.front().message == std::to_string(kExtra),
                  "the OLDEST are the ones dropped, so the newest news is kept");
        CHECK(entries.back().message == std::to_string(kCapacity + kExtra - 1));
    }

    Log::Clear();
    CHECK_MSG(Log::Snapshot().empty() && Log::DroppedCount() == 0, "Clear empties it and resets the count");
}

static void testTheFileSinkWritesEveryLineAndStopsWhenClosed() {
    Log::Clear();
    const std::string path = "test_log_sink_tmp.log";
    std::remove(path.c_str());

    CHECK_MSG(Log::SetFileSink(path), "a writable path opens");
    Log::Submit(Log::Level::Info, "disk", "one");
    Log::Submit(Log::Level::Error, "disk", "two");
    // Flushed per line: a crash is exactly when the last line matters, so the file
    // is complete without closing it.
    const std::string whileOpen = slurp(path);
    CHECK_MSG(whileOpen == "INFO [disk] one\nERROR [disk] two\n",
              "each line is level, category and message, already on disk: '" + whileOpen + "'");

    Log::CloseFileSink();
    Log::Submit(Log::Level::Info, "disk", "after");
    CHECK_MSG(slurp(path) == whileOpen, "a closed sink takes nothing more");

    // Reopening starts the file again rather than appending to a previous run's.
    CHECK(Log::SetFileSink(path));
    Log::Submit(Log::Level::Warning, "disk", "fresh");
    Log::CloseFileSink();
    CHECK_MSG(slurp(path) == "WARN [disk] fresh\n", "and a new sink truncates");

    std::remove(path.c_str());
    Log::Clear();
}

static void testASinkThatCannotOpenSaysSoAndLogsOnRegardless() {
    Log::Clear();
    CHECK_MSG(!Log::SetFileSink("test_log_no_such_directory_tmp/inner/file.log"),
              "a path that cannot be opened is reported");
    Log::Submit(Log::Level::Info, "still", "works");
    CHECK_MSG(Log::Snapshot().size() == 1, "and the in-memory log is unaffected");
    Log::Clear();
}

static void testManyThreadsLoggingLoseNothingThatWasKept() {
    // The job system's workers log. Four threads past the capacity: nothing may
    // be lost or double-counted, whatever order they interleave in.
    Log::Clear();
    constexpr int kThreads = 4;
    constexpr int kEach = 550;

    RecordedConsole console;
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([t] {
            for (int i = 0; i < kEach; ++i) {
                Log::Submit(Log::Level::Trace, "thread" + std::to_string(t), std::to_string(i));
            }
        });
    }
    for (auto& thread : threads) thread.join();

    const size_t total = static_cast<size_t>(kThreads) * kEach;
    CHECK_MSG(Log::Snapshot().size() + Log::DroppedCount() == total,
              "every submit is either kept or counted as dropped");
    CHECK(Log::Snapshot().size() == kCapacity);

    // Within one thread, entries stay in the order that thread wrote them.
    int previous[kThreads];
    for (int& p : previous) p = -1;
    bool inOrder = true;
    for (const auto& entry : Log::Snapshot()) {
        const int thread = entry.category.back() - '0';
        const int number = std::stoi(entry.message);
        if (number <= previous[thread]) inOrder = false;
        previous[thread] = number;
    }
    CHECK_MSG(inOrder, "and no thread's own lines are reordered");

    // Every write the console got, from four threads at once, is one line of its own.
    const std::vector<std::string> writes = console.out.Writes();
    CHECK_MSG(writes.size() == total, "one write per line: " + std::to_string(writes.size()));
    std::size_t broken = 0;
    for (const std::string& write : writes) broken += wholeLine(write) ? 0u : 1u;
    CHECK_MSG(broken == 0, std::to_string(broken) + " write(s) were not a whole line");
    Log::Clear();
}

static void testTheAndroidPriorityOfEveryLevel() {
    // android/log.h: VERBOSE 2, INFO 4, WARN 5, ERROR 6 (Log.cpp static_asserts them there). An error must arrive as an error.
    CHECK_EQ(Log::AndroidPriority(Log::Level::Trace), 2);
    CHECK_EQ(Log::AndroidPriority(Log::Level::Info), 4);
    CHECK_EQ(Log::AndroidPriority(Log::Level::Warning), 5);
    CHECK_EQ(Log::AndroidPriority(Log::Level::Error), 6);
}

static void testAConsoleLineIsOneWrite() {
    Log::Clear();
    RecordedConsole console;
    Log::Submit(Log::Level::Info, "whole", "a line with 42 in it");
    Log::Submit(Log::Level::Warning, "whole", "a warning");

    const std::vector<std::string> out = console.out.Writes();
    const std::vector<std::string> err = console.err.Writes();
    CHECK_MSG(out.size() == 1 && out[0] == "[whole] a line with 42 in it\n",
              "an info line reaches stdout in one write: " + std::to_string(out.size()) + " write(s)");
    CHECK_MSG(err.size() == 1 && err[0] == "[whole] a warning\n",
              "a warning reaches stderr in one write: " + std::to_string(err.size()) + " write(s)");
    Log::Clear();
}

static void testAnEntryCarriesItsTimeAndItsThread() {
    Log::Clear();
    Log::Submit(Log::Level::Info, "when", "first");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    Log::Submit(Log::Level::Info, "when", "second");
    std::thread other([] {
        Log::Submit(Log::Level::Info, "when", "third");
        Log::Submit(Log::Level::Info, "when", "fourth");
    });
    other.join();
    Log::Submit(Log::Level::Info, "when", "fifth");

    const auto entries = Log::Snapshot();
    CHECK_EQ(static_cast<int>(entries.size()), 5);
    if (entries.size() != 5) return;
    CHECK_MSG(entries[0].seconds >= 0.0, "seconds are since the log was first used");
    CHECK_MSG(entries[1].seconds - entries[0].seconds >= 0.015, "20 ms later is later in the entry");
    bool never = true;
    for (std::size_t i = 1; i < entries.size(); ++i) never = never && entries[i].seconds >= entries[i - 1].seconds;
    CHECK_MSG(never, "and no entry is earlier than the one before it");
    CHECK_MSG(entries[0].thread != 0, "a thread has an ordinal");
    CHECK_MSG(entries[0].thread == entries[1].thread && entries[0].thread == entries[4].thread, "one thread keeps its own");
    CHECK_MSG(entries[2].thread == entries[3].thread, "and so does the other");
    CHECK_MSG(entries[2].thread != entries[0].thread, "two threads have two");
    Log::Clear();
}

static void testALevelSpecIsReadOrRefused() {
    using Log::Level;
    struct Accepted {
        const char* text;
        Level base;
        std::vector<std::pair<std::string, Level>> categories;
    };
    const Accepted accepted[] = {
        {"warn", Level::Warning, {}},
        {"Warning", Level::Warning, {}},
        {"INFO", Level::Info, {}},
        {"trace", Level::Trace, {}},
        {"error", Level::Error, {}},
        {"info,Vulkan=trace", Level::Info, {{"Vulkan", Level::Trace}}},
        {"Vulkan=error", Level::Trace, {{"Vulkan", Level::Error}}},
        {" info , HotReload = warn ", Level::Info, {{"HotReload", Level::Warning}}},
        {"Cat=info,Cat=error", Level::Trace, {{"Cat", Level::Error}}},
        {"info,error", Level::Error, {}},
    };
    for (const Accepted& row : accepted) {
        Log::LevelSpec spec;
        std::string error = "untouched";
        const bool ok = Log::ParseLevelSpec(row.text, spec, error);
        CHECK_MSG(ok, std::string("'") + row.text + "' is accepted: " + error);
        CHECK_MSG(spec.base == row.base, std::string("'") + row.text + "': the base level");
        CHECK_MSG(spec.categories == row.categories, std::string("'") + row.text + "': the category rules");
    }
    const char* refused[] = {"", " ", ",", "info,", "info,,warn", "=info", "Cat=", "verbose", "off", "Cat=off", "a=b=c", "warns"};
    for (const char* text : refused) {
        Log::LevelSpec spec;
        spec.base = Level::Error;
        std::string error;
        CHECK_MSG(!Log::ParseLevelSpec(text, spec, error), std::string("'") + text + "' is refused");
        CHECK_MSG(!error.empty(), std::string("'") + text + "' says why");
        CHECK_MSG(spec.base == Level::Error && spec.categories.empty(), std::string("'") + text + "' leaves the spec alone");
    }
}

static void testAThresholdHidesALineEverywhere() {
    Log::Clear();
    const std::string path = "test_log_level_tmp.log";
    std::remove(path.c_str());
    CHECK(Log::SetFileSink(path));

    Log::LevelSpec spec;
    spec.base = Log::Level::Warning;
    spec.categories = {{"Loud", Log::Level::Trace}, {"Quiet", Log::Level::Error}};
    Log::SetLevels(spec);
    CHECK_MSG(!Log::Enabled(Log::Level::Info, "other") && Log::Enabled(Log::Level::Warning, "other"), "the base");
    CHECK_MSG(Log::Enabled(Log::Level::Trace, "Loud") && !Log::Enabled(Log::Level::Warning, "Quiet") &&
                  Log::Enabled(Log::Level::Error, "Quiet"),
              "a category's own level, lower or higher than the base");
    {
        RecordedConsole console;
        Log::Submit(Log::Level::Info, "other", "hidden info");
        Log::Submit(Log::Level::Warning, "other", "shown warning");
        Log::Submit(Log::Level::Trace, "Loud", "shown trace");
        Log::Submit(Log::Level::Warning, "Quiet", "hidden warning");
        Log::Submit(Log::Level::Error, "Quiet", "shown error");
        CHECK_EQ(static_cast<int>(console.out.Writes().size()), 1);
        CHECK_EQ(static_cast<int>(console.err.Writes().size()), 2);
    }
    CHECK_MSG(slurp(path) == "WARN [other] shown warning\nTRACE [Loud] shown trace\nERROR [Quiet] shown error\n",
              "the file holds only what passed: '" + slurp(path) + "'");
    const auto entries = Log::Snapshot();
    CHECK_MSG(entries.size() == 3, "and so does the ring: " + std::to_string(entries.size()));

    // The default takes everything again.
    Log::SetLevels(Log::LevelSpec{});
    Log::Clear();
    CHECK(Log::Enabled(Log::Level::Trace, "anything"));
    Log::Submit(Log::Level::Trace, "anything", "back");
    CHECK_MSG(Log::Snapshot().size() == 1, "and the default hides nothing");

    Log::CloseFileSink();
    std::remove(path.c_str());
    Log::Clear();
}

static void testOnceAndEveryNth() {
    Log::Clear();
    int evaluated = 0;
    for (int i = 0; i < 5; ++i) {
        SUPERSONIC_LOG_ONCE(WARN, "once") << "site one " << ++evaluated;
    }
    SUPERSONIC_LOG_ONCE(ERROR, "once") << "site two";
    CHECK_MSG((messagesOf("once") == std::vector<std::string>{"site one 1", "site two"}),
              "one line per call site, however often it is reached");
    CHECK_MSG(evaluated == 1, "and a line that is not logged is not built: " + std::to_string(evaluated));

    for (int i = 1; i <= 7; ++i) {
        SUPERSONIC_LOG_EVERY_N(INFO, "nth", 3) << "call " << i;
    }
    CHECK_MSG((messagesOf("nth") == std::vector<std::string>{"call 1", "call 4", "call 7"}), "every third, from the first");
    for (int i = 1; i <= 2; ++i) {
        SUPERSONIC_LOG_EVERY_N(INFO, "every", 0) << "call " << i;   // below 1 reads as 1
    }
    CHECK_EQ(static_cast<int>(messagesOf("every").size()), 2);

    // An else after one binds to the if around it.
    bool no = false; // not const: a constant condition is a warning under MSVC (C4127)
    if (no) SUPERSONIC_LOG_ONCE(INFO, "dangling") << "the if";
    else SUPERSONIC_LOG_INFO("dangling") << "the else";
    CHECK_MSG((messagesOf("dangling") == std::vector<std::string>{"the else"}), "the else ran, so it is the if's");
    Log::Clear();
}

// ---- Retention (S29 step 2) -----------------------------------------------------

static void testTheSinkKeepsPreviousLogs() {
    Log::Clear();
    namespace fs = std::filesystem;
    const std::string path = "test_log_keep_tmp.log";
    const std::string one = path + ".1";
    const std::string two = path + ".2";
    const std::string three = path + ".3";
    for (const std::string& file : {path, one, two, three}) fs::remove_all(file);

    Log::FileSinkOptions keep;
    keep.keepPrevious = 2;
    for (const char* run : {"first", "second", "third", "fourth"}) {
        CHECK(Log::SetFileSink(path, keep));
        Log::Submit(Log::Level::Info, "run", run);
        Log::CloseFileSink();
    }
    CHECK_MSG(slurp(path) == "INFO [run] fourth\n", "the new file is this open's: '" + slurp(path) + "'");
    CHECK_MSG(slurp(one) == "INFO [run] third\n", "path.1 is the one before: '" + slurp(one) + "'");
    CHECK_MSG(slurp(two) == "INFO [run] second\n", "path.2 the one before that: '" + slurp(two) + "'");
    CHECK_MSG(!fs::exists(three), "and no third file is kept: the oldest is gone");

    // None asked for: the file is truncated, as ever, and nothing is renamed.
    CHECK(Log::SetFileSink(path, Log::FileSinkOptions{}));
    Log::CloseFileSink();
    CHECK_MSG(slurp(path).empty() && slurp(one) == "INFO [run] third\n", "keepPrevious 0 truncates and renames nothing");
    CHECK(Log::SetFileSink(path));
    Log::CloseFileSink();
    CHECK_MSG(slurp(one) == "INFO [run] third\n", "and so does the one-argument form");
    for (const std::string& file : {path, one, two, three}) fs::remove_all(file);
}

static void testAFailedRenameDoesNotStopTheOpen() {
    Log::Clear();
    namespace fs = std::filesystem;
    const std::string path = "test_log_blocked_tmp.log";
    const std::string one = path + ".1";
    fs::remove_all(path);
    fs::remove_all(one);
    CHECK(Log::SetFileSink(path));
    Log::Submit(Log::Level::Info, "old", "the previous run");
    Log::CloseFileSink();
    // A folder with something in it where path.1 belongs: it can be neither removed nor renamed onto.
    fs::create_directory(one);
    std::ofstream(one + "/kept") << "x";
    Log::Clear();

    Log::FileSinkOptions keep;
    keep.keepPrevious = 1;
    CHECK_MSG(Log::SetFileSink(path, keep), "the open still happens");
    Log::Submit(Log::Level::Info, "new", "this run");
    Log::CloseFileSink();

    std::size_t warnings = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        warnings += entry.level == Log::Level::Warning && entry.category == "Log" && entry.message.find(path) != std::string::npos ? 1u : 0u;
    }
    CHECK_MSG(warnings == 1, "one warning names the file that could not be kept: " + std::to_string(warnings));
    CHECK_MSG(slurp(path).find("INFO [new] this run\n") != std::string::npos, "the new file takes lines: '" + slurp(path) + "'");
    CHECK_MSG(fs::exists(one + "/kept"), "and what was there is left as it was");
    fs::remove_all(path);
    fs::remove_all(one);
    Log::Clear();
}

// The cap is on bytes of the file, and Windows' text mode writes each '\n' as two of them.
static void testTheCapCountsWhatTheFileHolds() {
    CHECK(Log::FileBytes("INFO [cap] line 1\n", false) == 18);
    CHECK(Log::FileBytes("INFO [cap] line 1\n", true) == 19);
    CHECK_MSG(Log::FileBytes("INFO [cap] one\ntwo\n", true) == Log::FileBytes("INFO [cap] one\ntwo\n", false) + 2,
              "every newline of a message of several lines, not only the last");
    CHECK(Log::FileBytes("", true) == 0);
#if defined(_WIN32)
    constexpr std::uint64_t kExtraPerLine = 1;
#else
    constexpr std::uint64_t kExtraPerLine = 0;
#endif
    Log::Clear();
    const std::string path = "test_log_capbytes_tmp.log";
    std::remove(path.c_str());
    Log::FileSinkOptions capped;
    capped.maxBytes = 2 * (18 + kExtraPerLine);
    CHECK(Log::SetFileSink(path, capped));
    Log::Submit(Log::Level::Info, "cap", "line 1");
    Log::Submit(Log::Level::Info, "cap", "line 2");
    Log::CloseFileSink();
    std::error_code ec;
    CHECK_MSG(std::filesystem::file_size(path, ec) == capped.maxBytes, "two lines on disk are exactly the cap: " + std::to_string(std::filesystem::file_size(path, ec)));
    // One byte less and the second line does not fit, whatever a newline costs on this platform.
    capped.maxBytes -= 1;
    CHECK(Log::SetFileSink(path, capped));
    Log::Submit(Log::Level::Info, "cap", "line 1");
    Log::Submit(Log::Level::Info, "cap", "line 2");
    Log::CloseFileSink();
    CHECK_MSG(slurp(path).find("line 2") == std::string::npos, "one byte short of two lines takes one: '" + slurp(path) + "'");
    std::remove(path.c_str());
    Log::Clear();
}

static void testACappedFileWritesOneMarkerAndStops() {
#if defined(_WIN32)
    constexpr bool kTextModeWritesCrLf = true;
#else
    constexpr bool kTextModeWritesCrLf = false;
#endif
    Log::Clear();
    const std::string path = "test_log_cap_tmp.log";
    std::remove(path.c_str());
    Log::FileSinkOptions capped;
    capped.maxBytes = 40;
    CHECK(Log::SetFileSink(path, capped));
    // "INFO [cap] line 1\n" is 18 bytes: two fit in 40, the third would pass it.
    for (int i = 1; i <= 5; ++i) Log::Submit(Log::Level::Info, "cap", "line " + std::to_string(i));
    Log::Submit(Log::Level::Error, "cap", "x");
    const std::string expected = "INFO [cap] line 1\nINFO [cap] line 2\n"
                                 "WARN [Log] file capped at 40 bytes; later lines are not written\n";
    CHECK_MSG(slurp(path) == expected, "lines that fit, then one marker, then nothing: '" + slurp(path) + "'");
    CHECK_MSG(messagesOf("cap").size() == 6, "the ring keeps every line");

    // A new open starts the count again.
    CHECK(Log::SetFileSink(path, capped));
    Log::Submit(Log::Level::Info, "cap", "again");
    Log::CloseFileSink();
    CHECK_MSG(slurp(path) == "INFO [cap] again\n", "the count starts again with the file: '" + slurp(path) + "'");

    // A line that lands exactly on the cap fits. Two lines of 18 bytes, one more each where the text mode writes CR LF.
    capped.maxBytes = Log::FileBytes("INFO [cap] line 1\nINFO [cap] line 2\n", kTextModeWritesCrLf);
    CHECK(Log::SetFileSink(path, capped));
    Log::Submit(Log::Level::Info, "cap", "line 1");
    Log::Submit(Log::Level::Info, "cap", "line 2");
    Log::CloseFileSink();
    CHECK_MSG(slurp(path) == "INFO [cap] line 1\nINFO [cap] line 2\n", "exactly the cap is inside it: '" + slurp(path) + "'");

    std::remove(path.c_str());
    Log::Clear();
}

// ---- The editor's Console (S29 step 4) ------------------------------------------

static std::vector<Log::Entry> consoleEntries() {
    using Log::Level;
    std::vector<Log::Entry> entries = {
        {Level::Trace, "Render", "a trace", 0.5, 1},
        {Level::Info, "Assets", "loaded", 1.0, 1},
        {Level::Info, "Assets", "loaded", 1.5, 1},
        {Level::Warning, "Assets", "loaded", 2.0, 1},   // the same words, another level: its own row
        {Level::Warning, "Physics", "slow", 2.5, 2},
        {Level::Warning, "Physics", "slow", 3.0, 2},
        {Level::Warning, "Physics", "slow", 3.25, 2},
        {Level::Error, "Assets", "missing", 4.0, 1},
        {Level::Info, "Assets", "loaded", 5.0, 1},
    };
    return entries;
}

#define CHECK_TEXT(got, expected) CHECK_MSG((got) == (expected), "got '" + std::string(got) + "'")

static std::string rowsOf(const std::vector<ConsoleView::Row>& rows) {
    std::string text;
    for (const ConsoleView::Row& row : rows) text += std::to_string(row.index) + "x" + std::to_string(row.count) + " ";
    return text;
}

static void testTheConsoleShowsTheLevelsAndTheCategoryAndTheText() {
    const auto entries = consoleEntries();
    ConsoleView::Filter all;
    CHECK_MSG(rowsOf(ConsoleView::BuildRows(entries, all, {})) == "0x1 1x1 2x1 3x1 4x1 5x1 6x1 7x1 8x1 ",
              "everything by default, one row an entry: " + rowsOf(ConsoleView::BuildRows(entries, all, {})));

    struct Levels {
        bool trace, info, warning, error;
        const char* expected;
    };
    const Levels table[] = {
        {true, false, false, false, "0x1 "},
        {false, true, false, false, "1x1 2x1 8x1 "},
        {false, false, true, false, "3x1 4x1 5x1 6x1 "},
        {false, false, false, true, "7x1 "},
        {false, false, false, false, ""},
    };
    for (const Levels& row : table) {
        ConsoleView::Filter filter;
        filter.trace = row.trace;
        filter.info = row.info;
        filter.warning = row.warning;
        filter.error = row.error;
        CHECK_MSG(rowsOf(ConsoleView::BuildRows(entries, filter, {})) == row.expected,
                  std::string("levels: expected ") + row.expected + ", got " + rowsOf(ConsoleView::BuildRows(entries, filter, {})));
    }

    ConsoleView::Filter physics;
    physics.category = "Physics";
    CHECK_TEXT(rowsOf(ConsoleView::BuildRows(entries, physics, {})), "4x1 5x1 6x1 ");
    physics.category = "Phys";
    CHECK_MSG(ConsoleView::BuildRows(entries, physics, {}).empty(), "a category is matched whole");

    std::vector<std::string> asked;
    const auto slow = [&asked](const std::string& line) {
        asked.push_back(line);
        return line.find("slow") != std::string::npos;
    };
    CHECK_TEXT(rowsOf(ConsoleView::BuildRows(entries, ConsoleView::Filter{}, slow)), "4x1 5x1 6x1 ");
    CHECK_MSG(!asked.empty() && asked.front() == "[Render] a trace", "the text test sees category and message together: " + (asked.empty() ? "" : asked.front()));
}

static void testTheConsoleCollapsesConsecutiveRepeatsOnly() {
    const auto entries = consoleEntries();
    ConsoleView::Filter collapse;
    collapse.collapse = true;
    CHECK_TEXT(rowsOf(ConsoleView::BuildRows(entries, collapse, {})), "0x1 2x2 3x1 6x3 7x1 8x1 ");
    // Visible rows: what the filter hides between two repeats does not keep them apart, since they are next to each other on screen.
    ConsoleView::Filter noPhysics = collapse;
    noPhysics.warning = false;
    noPhysics.error = false;
    CHECK_TEXT(rowsOf(ConsoleView::BuildRows(entries, noPhysics, {})), "0x1 8x3 ");
    // A repeat that is not next to the first is its own row (the last "loaded" above, with everything shown).
    const auto rows = ConsoleView::BuildRows(entries, collapse, {});
    CHECK(rows.size() == 6u);
}

static void testTheConsolesCategoryListAndRowText() {
    const auto entries = consoleEntries();
    const std::vector<std::string> categories = ConsoleView::Categories(entries);
    CHECK_MSG((categories == std::vector<std::string>{"Assets", "Physics", "Render"}), "each once, sorted");
    CHECK(ConsoleView::Categories({}).empty());

    CHECK_TEXT(ConsoleView::FormatRow(entries[1], 1, false), "[Assets] loaded");
    CHECK_TEXT(ConsoleView::FormatRow(entries[1], 1, true), "+1.000s [Assets] loaded");
    CHECK_TEXT(ConsoleView::FormatRow(entries[6], 3, false), "[Physics] slow (x3)");
    CHECK_TEXT(ConsoleView::FormatRow(entries[6], 3, true), "+3.250s [Physics] slow (x3)");

    ConsoleView::Filter filter;
    filter.collapse = true;
    filter.category = "Physics";
    const auto rows = ConsoleView::BuildRows(entries, filter, {});
    CHECK_TEXT(ConsoleView::Text(entries, rows, false), "[Physics] slow (x3)\n");
    filter.category = "Assets";
    CHECK_TEXT(ConsoleView::Text(entries, ConsoleView::BuildRows(entries, filter, {}), true),
             "+1.500s [Assets] loaded (x2)\n+2.000s [Assets] loaded\n+4.000s [Assets] missing\n+5.000s [Assets] loaded\n");
}

static void runTests() {
    testALevelHasAName();
    testEntriesComeBackInTheOrderTheyWereSubmitted();
    testAStreamIsOneEntryAndFlushesWhenItEnds();
    testTheLogIsBoundedAndSaysWhatItDropped();
    testTheFileSinkWritesEveryLineAndStopsWhenClosed();
    testASinkThatCannotOpenSaysSoAndLogsOnRegardless();
    testManyThreadsLoggingLoseNothingThatWasKept();
    testTheAndroidPriorityOfEveryLevel();
    testAConsoleLineIsOneWrite();
    testAnEntryCarriesItsTimeAndItsThread();
    testALevelSpecIsReadOrRefused();
    testAThresholdHidesALineEverywhere();
    testOnceAndEveryNth();
    testTheSinkKeepsPreviousLogs();
    testAFailedRenameDoesNotStopTheOpen();
    testTheCapCountsWhatTheFileHolds();
    testACappedFileWritesOneMarkerAndStops();
    testTheConsoleShowsTheLevelsAndTheCategoryAndTheText();
    testTheConsoleCollapsesConsecutiveRepeatsOnly();
    testTheConsolesCategoryListAndRowText();
}

TEST_MAIN("test_log", 175)

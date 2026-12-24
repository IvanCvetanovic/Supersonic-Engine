#include "core/Log.hpp"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iostream>
#include <mutex>

namespace Supersonic::Log {

namespace {

// Bounded on purpose. An engine that runs for an hour with an asset error in
// the frame loop would otherwise grow this without limit, and an out-of-memory
// crash caused by the log is a poor way to learn about a missing texture.
constexpr std::size_t kCapacity = 2048;

struct State {
    std::mutex mutex;
    std::deque<Entry> entries;
    std::size_t dropped = 0;
    std::ofstream file;
    bool elapsed = false;
    LevelSpec levels;
    // Taken when the state is first built, which is the first use of the log: the
    // zero of Entry::seconds and of the times SetElapsedTimestamps writes.
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
};

// Function-local so it is constructed on first use. A namespace-scope object
// would be racing static initialisation against the first subsystem that logs
// during construction, which on this codebase is JobSystem::Initialize.
State& state() {
    static State s;
    return s;
}

// A small ordinal per thread, given at the first line it gets through: what Entry::thread holds. Zero is "none".
std::uint32_t threadOrdinal() {
    static std::atomic<std::uint32_t> next{0};
    thread_local const std::uint32_t mine = next.fetch_add(1, std::memory_order_relaxed) + 1;
    return mine;
}

bool passes(const LevelSpec& spec, Level level, std::string_view category) {
    // From the back, so the last rule of a name is the one that holds.
    for (auto rule = spec.categories.rbegin(); rule != spec.categories.rend(); ++rule) {
        if (rule->first == category) return level >= rule->second;
    }
    return level >= spec.base;
}

std::string_view trimmed(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    return text;
}

// The level a word names, in any case: trace, info, warn or warning, error. There is no "off".
bool levelOfWord(std::string_view word, Level& out) {
    std::string lower(word);
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower == "trace") out = Level::Trace;
    else if (lower == "info") out = Level::Info;
    else if (lower == "warn" || lower == "warning") out = Level::Warning;
    else if (lower == "error") out = Level::Error;
    else return false;
    return true;
}

} // namespace

const char* LevelName(Level level) {
    switch (level) {
        case Level::Trace:   return "TRACE";
        case Level::Info:    return "INFO";
        case Level::Warning: return "WARN";
        case Level::Error:   return "ERROR";
    }
    return "?";
}

void Submit(Level level, std::string category, std::string message) {
    // The line as the console writes it, built before the lock.
    std::string line;
    line.reserve(category.size() + message.size() + 4);
    line += '[';
    line += category;
    line += "] ";
    line += message;
    line += '\n';

    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!passes(s.levels, level, category)) return;

    const std::uint32_t thread = threadOrdinal();
    // Read under the lock, so the ring's times never go backwards.
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.start).count();

    // Warnings and errors to stderr, everything else to stdout - which is what
    // the call sites this replaced already did, so piping behaviour is
    // unchanged for anyone who was redirecting one and not the other. ONE write,
    // under the lock that the file and the ring are written under: a line from a
    // job worker cannot land inside another one, and the three agree on order.
    std::ostream& console = (level >= Level::Warning) ? std::cerr : std::cout;
    console.write(line.data(), static_cast<std::streamsize>(line.size()));
    console.flush();

    if (s.file.is_open()) {
        s.file << LevelName(level);
        if (s.elapsed) s.file << ' ' << FormatElapsed(seconds);
        s.file << " [" << category << "] " << message << '\n';
        s.file.flush();  // a crash is exactly when the last line matters most
    }

    if (s.entries.size() >= kCapacity) {
        s.entries.pop_front();
        ++s.dropped;
    }
    s.entries.push_back(Entry{level, std::move(category), std::move(message), seconds, thread});
}

std::vector<Entry> Snapshot() {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    return std::vector<Entry>(s.entries.begin(), s.entries.end());
}

std::size_t DroppedCount() {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    return s.dropped;
}

void Clear() {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.entries.clear();
    s.dropped = 0;
}

bool SetFileSink(const std::string& path) {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.file.close();
    s.file.clear();
    s.file.open(path, std::ios::out | std::ios::trunc);
    return s.file.is_open();
}

void CloseFileSink() {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.file.close();
}

void SetElapsedTimestamps(bool enabled) {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.elapsed = enabled;
}

bool ParseLevelSpec(std::string_view text, LevelSpec& out, std::string& error) {
    LevelSpec spec;
    std::size_t start = 0;
    while (true) {
        const std::size_t comma = text.find(',', start);
        const std::string_view entry =
            trimmed(text.substr(start, comma == std::string_view::npos ? std::string_view::npos : comma - start));
        const std::size_t equals = entry.find('=');
        const std::string_view category =
            equals == std::string_view::npos ? std::string_view() : trimmed(entry.substr(0, equals));
        const std::string_view word = equals == std::string_view::npos ? entry : trimmed(entry.substr(equals + 1));
        if (entry.empty()) {
            error = "an empty entry in '" + std::string(text) + "': a level, or Category=level, comma separated";
            return false;
        }
        if (equals != std::string_view::npos && category.empty()) {
            error = "'" + std::string(entry) + "' names no category before '='";
            return false;
        }
        Level level = Level::Trace;
        if (!levelOfWord(word, level)) {
            error = "'" + std::string(word) + "' is not a level: trace, info, warn (or warning) or error";
            return false;
        }
        if (equals == std::string_view::npos) {
            spec.base = level;
        } else {
            bool replaced = false;
            for (auto& rule : spec.categories) {
                if (rule.first != category) continue;
                rule.second = level;
                replaced = true;
            }
            if (!replaced) spec.categories.emplace_back(std::string(category), level);
        }
        if (comma == std::string_view::npos) break;
        start = comma + 1;
    }
    out = std::move(spec);
    error.clear();
    return true;
}

void SetLevels(LevelSpec spec) {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.levels = std::move(spec);
}

bool Enabled(Level level, std::string_view category) {
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    return passes(s.levels, level, category);
}

std::string FormatElapsed(double seconds) {
    char text[32];
    std::snprintf(text, sizeof(text), "+%.3fs", seconds < 0.0 ? 0.0 : seconds);
    return text;
}

} // namespace Supersonic::Log

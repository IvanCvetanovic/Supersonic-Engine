#include "core/ConsoleView.hpp"

#include <set>

namespace Supersonic {
namespace ConsoleView {
namespace {

bool wantsLevel(const Filter& filter, Log::Level level) {
    switch (level) {
        case Log::Level::Trace:   return filter.trace;
        case Log::Level::Info:    return filter.info;
        case Log::Level::Warning: return filter.warning;
        case Log::Level::Error:   return filter.error;
    }
    return true;
}

bool repeats(const Log::Entry& a, const Log::Entry& b) {
    return a.level == b.level && a.category == b.category && a.message == b.message;
}

} // namespace

std::vector<Row> BuildRows(const std::vector<Log::Entry>& entries, const Filter& filter, const TextPass& textPass) {
    std::vector<Row> rows;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const Log::Entry& entry = entries[i];
        if (!wantsLevel(filter, entry.level)) continue;
        if (!filter.category.empty() && entry.category != filter.category) continue;
        // Category and message together, so "Vulkan" finds the subsystem and "texture" finds the thing that went wrong.
        if (textPass && !textPass('[' + entry.category + "] " + entry.message)) continue;

        // Against the last VISIBLE row: what the filter hides does not keep two repeats apart on screen.
        if (filter.collapse && !rows.empty() && repeats(entries[rows.back().index], entry)) {
            rows.back().index = i;
            ++rows.back().count;
        } else {
            rows.push_back(Row{i, 1});
        }
    }
    return rows;
}

std::vector<std::string> Categories(const std::vector<Log::Entry>& entries) {
    std::set<std::string> found;
    for (const Log::Entry& entry : entries) found.insert(entry.category);
    return std::vector<std::string>(found.begin(), found.end());
}

std::string FormatRow(const Log::Entry& entry, std::uint32_t count, bool withTime) {
    std::string text = withTime ? Log::FormatElapsed(entry.seconds) + ' ' : std::string();
    text += '[' + entry.category + "] " + entry.message;
    if (count > 1) text += " (x" + std::to_string(count) + ")";
    return text;
}

std::string Text(const std::vector<Log::Entry>& entries, const std::vector<Row>& rows, bool withTime) {
    std::string text;
    for (const Row& row : rows) text += FormatRow(entries[row.index], row.count, withTime) + '\n';
    return text;
}

} // namespace ConsoleView
} // namespace Supersonic

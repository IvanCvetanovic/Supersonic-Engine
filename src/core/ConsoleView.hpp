#pragma once

#include "core/Log.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// What the editor's Console shows of the log: which entries, which of them collapse into one row, and what a row says. No ImGui, so a suite holds the rules and the panel
// only draws them.
namespace Supersonic {
namespace ConsoleView {

struct Filter {
    bool trace{true};
    bool info{true};
    bool warning{true};
    bool error{true};
    // Only this category's lines; empty for every category.
    std::string category;
    // Consecutive visible entries equal in level, category and message become one row with a count.
    bool collapse{false};
};

struct Row {
    // Into the entries given to BuildRows: the LAST entry the row stands for, whose time it shows.
    std::size_t index{0};
    std::uint32_t count{1};
};

// The text test the panel's filter box runs on "[category] message"; an empty function passes everything.
using TextPass = std::function<bool(const std::string& line)>;

std::vector<Row> BuildRows(const std::vector<Log::Entry>& entries, const Filter& filter, const TextPass& textPass);

// Every category in the entries once, sorted.
std::vector<std::string> Categories(const std::vector<Log::Entry>& entries);

// "[category] message", with "+1.234s " before it when asked and " (x3)" after it for a row that stands for three.
std::string FormatRow(const Log::Entry& entry, std::uint32_t count, bool withTime);

// The rows as text, one line each: what Copy puts on the clipboard.
std::string Text(const std::vector<Log::Entry>& entries, const std::vector<Row>& rows, bool withTime);

} // namespace ConsoleView
} // namespace Supersonic

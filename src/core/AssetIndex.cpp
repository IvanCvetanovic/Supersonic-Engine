#include "core/AssetIndex.hpp"

#include <algorithm>

#include "core/AssetIO.hpp"

namespace Supersonic {
namespace {

// The paths under `folder` are a run in the sorted list, since they all begin with "<folder>/".
std::vector<std::string>::const_iterator firstUnder(const std::vector<std::string>& paths, const std::string& prefix) {
    return std::lower_bound(paths.begin(), paths.end(), prefix);
}

} // namespace

bool AssetIndex::Parse(const std::string& text, AssetIndex& out, std::string& error) {
    out.m_paths.clear();
    std::vector<std::string> paths;
    std::size_t start = 0;
    std::size_t line = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string path = text.substr(start, end - start);
        start = end + 1;
        ++line;
        if (!path.empty() && path.back() == '\r') path.pop_back();
        if (path.empty()) continue;
        std::string logical;
        if (!AssetIO::LogicalPath(path, logical) || logical != path) {
            error = "line " + std::to_string(line) + " of the asset index is not a logical path: '" + path + "'";
            return false;
        }
        paths.push_back(std::move(path));
    }
    std::sort(paths.begin(), paths.end());
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    for (const std::string& path : paths) {
        const std::string under = path + "/";
        const auto next = firstUnder(paths, under);
        if (next != paths.end() && next->rfind(under, 0) == 0) {
            error = "the asset index names '" + path + "' as a file and as a folder";
            return false;
        }
    }
    out.m_paths = std::move(paths);
    return true;
}

bool AssetIndex::HasFile(const std::string& logical) const { return std::binary_search(m_paths.begin(), m_paths.end(), logical); }

bool AssetIndex::HasFolder(const std::string& logical) const {
    if (logical.empty()) return true;
    const std::string under = logical + "/";
    const auto next = firstUnder(m_paths, under);
    return next != m_paths.end() && next->rfind(under, 0) == 0;
}

void AssetIndex::ListFiles(const std::string& folder, bool recursive, std::vector<std::string>& out) const {
    const std::string under = folder.empty() ? std::string() : folder + "/";
    for (auto it = firstUnder(m_paths, under); it != m_paths.end() && it->rfind(under, 0) == 0; ++it) {
        if (recursive || it->find('/', under.size()) == std::string::npos) out.push_back(*it);
    }
}

} // namespace Supersonic

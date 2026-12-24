#include "core/ScriptPluginPath.hpp"

#include "platform/ExecutablePath.hpp"

#include <filesystem>

namespace Supersonic {

// MOVED out of the anonymous namespace of SupersonicApp.cpp (HU17, C5), where it was `scriptPluginPath()`, with its comments and no other change
// than the name and the namespace. S30 then made it return a std::filesystem::path instead of a narrow string: the same search, the same order, and
// no conversion through the ANSI code page on the way to the loader.
//
// The script plugin lives next to the executable, so this works both from a build tree and from a packaged folder.
std::filesystem::path ScriptPluginPath() {
#if defined(_WIN32)
    constexpr const char* name = "GameScripts.dll";
#elif defined(__APPLE__)
    constexpr const char* name = "GameScripts.dylib";
#else
    constexpr const char* name = "GameScripts.so";
#endif
    std::error_code ec;

    // Next to the running executable first. Checking build/Debug before
    // build/Release meant a Release build loaded a stale Debug plugin - which
    // the ABI version check caught, but only as a refusal to load any scripts
    // at all, with a message that blamed the plugin rather than the lookup.
    const std::filesystem::path exePath = ExecutablePath();
    if (!exePath.empty()) {
        const std::filesystem::path beside = exePath.parent_path() / name;
        if (std::filesystem::exists(beside, ec)) return beside;
    }

    // Then the usual build trees, relative to the working directory.
    for (const char* config : {"build/Release/", "build/Debug/"}) {
        const std::filesystem::path candidate = std::filesystem::path(config) / name;
        if (std::filesystem::exists(candidate, ec)) return candidate;
    }
    return name;
}

} // namespace Supersonic

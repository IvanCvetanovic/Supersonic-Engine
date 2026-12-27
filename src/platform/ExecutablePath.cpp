#include "platform/ExecutablePath.hpp"

#include "core/AssetIO.hpp"

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <cstdint>
#elif defined(__ANDROID__)
#include <unistd.h>
#include "platform/android/AndroidApp.hpp"
#else
#include <unistd.h>
#endif

namespace Supersonic {

std::filesystem::path ExecutablePath() {
    std::error_code ec;

#if defined(_WIN32)
    // Grown rather than fixed at MAX_PATH: a path longer than that made the
    // old copy in SupersonicApp return empty, which quietly disabled the
    // beside-the-executable plugin lookup and sent it to the build tree.
    std::vector<wchar_t> buffer(MAX_PATH);
    for (;;) {
        const DWORD written = GetModuleFileNameW(nullptr, buffer.data(),
                                                 static_cast<DWORD>(buffer.size()));
        if (written == 0) return {};
        if (written < buffer.size()) {
            return std::filesystem::path(std::wstring(buffer.data(), written));
        }
        buffer.resize(buffer.size() * 2);
    }
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buffer(size + 1, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) return {};
    return std::filesystem::weakly_canonical(std::filesystem::path(buffer.data()), ec);
#else
    const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::filesystem::path{} : self;
#endif
}

std::filesystem::path ExecutableDirectory() {
    const std::filesystem::path exe = ExecutablePath();
    return exe.empty() ? std::filesystem::path{} : exe.parent_path();
}


bool LooksLikeAPackagedFolder(const std::filesystem::path& directory) {
    if (directory.empty()) return false;

    // ONLY IF THE ASSETS ARE ACTUALLY THERE.
    //
    // A packaged game has its assets copied in beside the executable, and
    // anchoring is what makes it survive being launched from a shortcut whose
    // working directory is somewhere else entirely. The same binary run out of
    // a BUILD TREE does not: the executable sits in build/<config>/ and the
    // assets are at the project root, several levels up.
    //
    // Anchoring unconditionally therefore broke exactly the case a game
    // developer is in all day. The first failure is BloomPass throwing about a
    // missing fullscreen_vert.spv during pipeline creation - a message about a
    // shader, a long way from the working directory that actually caused it,
    // and one that appears the moment a game declares itself a game.
    //
    // Checking is cheap and it is also honest: "my assets are beside me" is a
    // fact about the layout on disk, not something a manifest can assert.
    //
    // `assets/shaders` rather than `assets`, and the difference is not
    // pedantry. An empty `assets` directory turns up beside a build output for
    // all sorts of reasons - a previous run of the game creating one relative
    // to the working directory is enough - and anchoring to a folder that has
    // the right NAME and none of the contents fails in exactly the way this
    // check exists to prevent. Shaders are also the first thing the renderer
    // opens, so if they are not here nothing else being here would save it.
    //
    // This is one of TWO descriptions of the same layout. The other is
    // GamePackager, which chooses the directories it copies beside the
    // executable. If that list ever stops including shaders, a packaged game
    // silently stops anchoring and dies on a missing .spv - so
    // test_executable_path builds a folder the way the packager describes one
    // and asserts this agrees, rather than leaving the two to drift.
    return HoldsEngineAssets(directory);
}

bool HoldsEngineAssets(const std::filesystem::path& directory) {
    if (directory.empty()) return false;
    std::error_code exists;
    return std::filesystem::is_directory(directory / "assets" / "shaders", exists) && !exists;
}

AssetRootChoice ChooseAssetRoot(
    const std::filesystem::path& executableDirectory,
    const std::filesystem::path& workingDirectory,
    const std::filesystem::path& configuredRoot,
    const std::function<bool(const std::filesystem::path&)>& holdsEngineAssets,
    const std::filesystem::path& mountedRoot) {
    // An empty path is never asked about. An unknown executable directory or
    // an unset root must not turn into a question about the filesystem root.
    const auto holds = [&](const std::filesystem::path& candidate) {
        return !candidate.empty() && holdsEngineAssets(candidate);
    };

    if (holds(executableDirectory)) {
        return {AssetRootSource::PackagedFolder, executableDirectory};
    }
    if (holds(workingDirectory)) {
        return {AssetRootSource::WorkingDirectory, workingDirectory};
    }
    if (holds(configuredRoot)) {
        return {AssetRootSource::ConfiguredRoot, configuredRoot};
    }
    if (!mountedRoot.empty()) {
        return {AssetRootSource::MountedSources, mountedRoot};
    }
    return {AssetRootSource::Unresolved, workingDirectory};
}

std::filesystem::path ConfiguredAssetRoot() {
#if defined(SUPERSONIC_ASSET_ROOT)
    // Written by CMake as a narrow string literal, like every other path a
    // build bakes in here. A checkout path is plain ASCII in practice.
    return std::filesystem::path(SUPERSONIC_ASSET_ROOT);
#else
    return {};
#endif
}

AssetRootChoice AnchorAssetRoot(bool packedAssetsBesideExecutable) {
    std::error_code ec;
    std::filesystem::path working = std::filesystem::current_path(ec);
    if (ec) working.clear();

    const std::filesystem::path executable = ExecutableDirectory();
    // Where a game that mounted its own assets writes, when no directory holds them.
    std::filesystem::path mountedRoot;
    if (AssetIO::MountedFolder("assets/shaders")) {
#if defined(__ANDROID__)
        mountedRoot = std::filesystem::path(Android::InternalDataPath());
#else
        mountedRoot = executable;
#endif
    }

    AssetRootChoice choice = ChooseAssetRoot(executable, working, ConfiguredAssetRoot(), [&](const std::filesystem::path& candidate) {
        return (packedAssetsBesideExecutable && candidate == executable) || HoldsEngineAssets(candidate);
    }, mountedRoot);

    const bool moves = choice.source == AssetRootSource::PackagedFolder ||
                       choice.source == AssetRootSource::ConfiguredRoot ||
                       choice.source == AssetRootSource::MountedSources;
    if (moves) {
        std::filesystem::current_path(choice.root, ec);
        // A directory that could not be entered is not where anything
        // resolves from, whatever the rule said.
        if (ec) return {AssetRootSource::Unresolved, working};
    }
    return choice;
}

std::filesystem::path AssetRoot() {
    std::error_code ec;
    const std::filesystem::path here = std::filesystem::current_path(ec);
    return ec ? std::filesystem::path{} : here;
}

std::string SanitiseForPathComponent(const std::string& name) {
    // TRIMMED FIRST, THEN MAPPED, and the order is the whole of it. Mapping
    // first turns a trailing dot into an underscore, and there is then nothing
    // left for the trim to find - so "Game..." becomes "Game___" rather than
    // "Game", which is a folder name nobody chose.
    //
    // Leading and trailing spaces and dots are stripped rather than replaced
    // because Windows silently drops a trailing dot from a directory name: a
    // folder CREATED as "Game." is later OPENED as "Game", and the two names
    // stop agreeing about where the save is.
    const auto notPadding = [](char c) { return c != ' ' && c != '.'; };
    const auto first = std::find_if(name.begin(), name.end(), notPadding);
    const auto last = std::find_if(name.rbegin(), name.rend(), notPadding).base();
    if (first >= last) return {};

    std::string out;
    out.reserve(static_cast<std::size_t>(last - first));

    for (auto it = first; it != last; ++it) {
        // An allow-list, not a deny-list. A deny-list is a guess about which
        // separators the platform has, and this string is written by whoever
        // named the game rather than by the engine.
        const unsigned char c = static_cast<unsigned char>(*it);
        const bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                          (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_';
        out.push_back(keep ? static_cast<char>(c) : '_');
    }

    return out;
}

namespace {
bool isDeviceName(std::string part);
}

std::filesystem::path UserDataDirectory(const std::string& application) {
    const std::string folder = SanitiseForPathComponent(application);
    if (folder.empty()) return {};
    // A folder named for a Windows device cannot be made there (a game called "Con"), and a save must not depend on which machine it is on: no folder, as for a name with nothing usable.
    if (isDeviceName(folder)) return {};

    // An override (--user-data, SUPERSONIC_USER_DATA) REPLACES the platform's root; the game's own folder name still follows it. One that is not an absolute path is
    // refused, and the platform's folder is never the fallback: a test that asked for a scratch folder must not write to the player's own.
    std::filesystem::path base = UserDataRoot();
    const bool overridden = !base.empty();
    if (overridden && !base.is_absolute()) return {};

    if (!overridden) {
    #if defined(_WIN32)
        // Read wide, not through getenv. The narrow environment is the wide one
        // converted to the ANSI code page, so a profile folder with a character
        // that page lacks - the c-acute of a Serbian surname on a Western European
        // system - comes back best-fitted or as '?', and the save goes to a folder
        // that is not the player's.
        const DWORD needed = GetEnvironmentVariableW(L"APPDATA", nullptr, 0);
        if (needed > 1) {
            std::wstring appData(needed, L'\0');
            const DWORD written = GetEnvironmentVariableW(L"APPDATA", appData.data(), needed);
            if (written > 0 && written < needed) {
                appData.resize(written);
                base = std::filesystem::path(appData);
            }
        }
    #elif defined(__APPLE__)
        if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
            base = std::filesystem::path(home) / "Library" / "Application Support";
        }
    #elif defined(__ANDROID__)
        // The app's private internal storage (Context.getFilesDir()), which is
        // what an Android app has instead of a home directory: nobody else can
        // read it, it needs no permission, and uninstalling removes it. Before the
        // Linux branch below, which __ANDROID__ would otherwise fall into - and
        // there HOME is unset or "/" for an app process.
        base = std::filesystem::path(Android::InternalDataPath());
    #else
        // XDG first, and only when it is ABSOLUTE. The specification says a
        // relative value is invalid and must be ignored, and honouring one would
        // put the save wherever the game happened to be started from - which is
        // the failure this whole function exists to avoid.
        if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg != nullptr && *xdg != '\0') {
            const std::filesystem::path candidate(xdg);
            if (candidate.is_absolute()) base = candidate;
        }
        if (base.empty()) {
            if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
                base = std::filesystem::path(home) / ".local" / "share";
            }
        }
    #endif

    }

    if (base.empty()) return {};

    const std::filesystem::path directory = base / folder;

    std::error_code ec;
    std::filesystem::create_directories(directory, ec);

    // create_directories reports "already there" as a non-error with a false
    // return, so the error code is what to read - but a race with another
    // process creating the same directory sets one too. Ask the filesystem
    // what is actually there rather than trusting either.
    if (!std::filesystem::is_directory(directory, ec)) return {};

    return directory;
}

namespace {

std::mutex g_userRootMutex;
std::filesystem::path g_userRoot;

// SUPERSONIC_USER_DATA, read wide on Windows for the reason UserDataDirectory reads %APPDATA% wide.
std::filesystem::path userRootFromEnvironment() {
#if defined(_WIN32)
    const DWORD needed = GetEnvironmentVariableW(L"SUPERSONIC_USER_DATA", nullptr, 0);
    if (needed > 1) {
        std::wstring value(needed, L'\0');
        const DWORD written = GetEnvironmentVariableW(L"SUPERSONIC_USER_DATA", value.data(), needed);
        if (written > 0 && written < needed) {
            value.resize(written);
            return std::filesystem::path(value);
        }
    }
    return {};
#else
    const char* value = std::getenv("SUPERSONIC_USER_DATA");
    return (value != nullptr && *value != '\0') ? std::filesystem::path(value) : std::filesystem::path{};
#endif
}

bool isDeviceName(std::string part) {
    // The name before the first dot, in lower case: Windows reserves "con.txt" as it reserves "con". And the spaces after the base are ignored there as the dot's tail is
    // ("con .txt" and "nul  " are the devices), which Go's own list of reserved names strips for the same reason.
    const std::size_t dot = part.find('.');
    if (dot != std::string::npos) part.resize(dot);
    while (!part.empty() && part.back() == ' ') part.pop_back();
    for (char& c : part) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    if (part == "con" || part == "prn" || part == "aux" || part == "nul") return true;
    // COM0 and LPT0 are reserved too (Microsoft's naming page lists 0 to 9 since the superscript digits joined it).
    return part.size() == 4 && (part.compare(0, 3, "com") == 0 || part.compare(0, 3, "lpt") == 0) && part[3] >= '0' && part[3] <= '9';
}

// What UserFile makes beside a file: ".bak", ".bad-<digits>" and ".tmp-<letters or digits>", at the END of a part, whatever the case: the file systems Windows uses and macOS's
// default do not tell ".BAK" from ".bak", so a name that differs from the layer's own only in case IS the layer's own there.
bool endsLikeAFileLayerArtifact(std::string part) {
    for (char& c : part) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    const auto endsWith = [&](const char* suffix) {
        const std::size_t n = std::char_traits<char>::length(suffix);
        return part.size() >= n && part.compare(part.size() - n, n, suffix) == 0;
    };
    if (endsWith(".bak")) return true;
    for (const char* marker : {".bad-", ".tmp-"}) {
        const std::size_t at = part.rfind(marker);
        if (at == std::string::npos || at == 0) continue;
        const bool digitsOnly = marker[1] == 'b';
        bool token = at + 5 < part.size();
        for (std::size_t i = at + 5; token && i < part.size(); ++i) {
            const char c = part[i];
            token = digitsOnly ? (c >= '0' && c <= '9') : ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z'));
        }
        if (token) return true;
    }
    return false;
}

} // namespace

void SetUserDataRoot(const std::filesystem::path& root) {
    std::lock_guard<std::mutex> lock(g_userRootMutex);
    g_userRoot = root;
}

std::filesystem::path UserDataRoot() {
    {
        std::lock_guard<std::mutex> lock(g_userRootMutex);
        if (!g_userRoot.empty()) return g_userRoot;
    }
    return userRootFromEnvironment();
}

bool IsSafeUserRelativePath(const std::string& relative, std::string* why) {
    const auto refuse = [&](const std::string& reason) {
        if (why != nullptr) *why = reason;
        return false;
    };
    if (relative.empty()) return refuse("the name is empty");

    std::size_t parts = 0;
    std::size_t start = 0;
    for (;;) {
        const std::size_t slash = relative.find('/', start);
        const std::string part = relative.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        ++parts;
        if (parts > 8) return refuse("the name is too deep: more than 8 parts");
        if (part.empty()) return refuse("a part of the name is empty (a leading, a doubled or a trailing '/')");
        if (part.front() == '.') return refuse("a part of the name begins with a dot ('.', '..' and hidden names are refused): '" + part + "'");
        if (part.back() == '.') return refuse("a part of the name ends with a dot (Windows drops it): '" + part + "'");
        if (part.front() == ' ' || part.back() == ' ') return refuse("a part of the name begins or ends with a space: '" + part + "'");
        if (part.size() > 100) return refuse("a part of the name is longer than 100 characters");
        for (const char c : part) {
            const bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '.' || c == '-' || c == '_';
            if (!keep) return refuse("a part of the name has a character outside letters, digits, space, '.', '-' and '_': '" + part + "'");
        }
        if (isDeviceName(part)) return refuse("a part of the name is a Windows device name (con, prn, aux, nul, com1 to 9, lpt1 to 9): '" + part + "'");
        if (endsLikeAFileLayerArtifact(part)) return refuse("a part of the name ends in what the user-file layer makes beside a file (.bak, .bad-N, .tmp-token), which is reserved: '" + part + "'");
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return true;
}

std::filesystem::path UserDataFile(const std::string& application, const std::string& relative, std::string* why) {
    if (!IsSafeUserRelativePath(relative, why)) return {};
    const std::filesystem::path directory = UserDataDirectory(application);
    if (directory.empty()) {
        if (why != nullptr) {
            *why = "there is no folder for the player's data: the game's name has nothing usable in it, the platform names no home, or the override is not an absolute path";
        }
        return {};
    }
    return directory / std::filesystem::path(relative);
}

} // namespace Supersonic

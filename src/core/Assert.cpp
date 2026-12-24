#include "core/Assert.hpp"
#include "core/Log.hpp"

#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace Supersonic {
namespace Assert {
namespace {

void defaultHandler(const Failure&) {}

std::atomic<Handler> g_handler{&defaultHandler};
std::atomic<std::uint64_t> g_failures{0};

void logFailure(const char* category, const char* path, const char* expression, int line, const std::string& message) {
    std::string text = std::string(path) + ':' + std::to_string(line) + ": " + expression;
    if (!message.empty()) text += ": " + message;
    Log::Submit(Log::Level::Error, category, std::move(text));
}

} // namespace

Handler SetHandler(Handler handler) {
    return g_handler.exchange(handler != nullptr ? handler : &defaultHandler);
}

std::uint64_t FailureCount() {
    return g_failures.load();
}

const char* SourcePath(const char* file) {
    const char* name = file;
    const char* from = nullptr;
    for (const char* p = file; *p != '\0'; ++p) {
        if (p != file && p[-1] != '/' && p[-1] != '\\') continue;
        name = p;
        for (const char* folder : {"src", "tests", "plugins"}) {
            const std::size_t length = std::strlen(folder);
            if (std::strncmp(p, folder, length) == 0 && (p[length] == '/' || p[length] == '\\')) from = p;
        }
    }
    return from != nullptr ? from : name;
}

bool EnsureFailed(std::atomic<bool>& logged, const char* expression, const char* file, int line, const std::string& message) {
    g_failures.fetch_add(1);
    const char* path = SourcePath(file);
    if (!logged.exchange(true)) logFailure("Ensure", path, expression, line, message);
    g_handler.load()(Failure{expression, path, line, message.c_str(), false});
    return false;
}

bool FatalFailed(const char* expression, const char* file, int line) {
    g_failures.fetch_add(1);
    const char* path = SourcePath(file);
    logFailure("Assert", path, expression, line, {});
    g_handler.load()(Failure{expression, path, line, "", true});
#if defined(_WIN32)
    return ::IsDebuggerPresent() != 0;
#else
    return false;
#endif
}

} // namespace Assert
} // namespace Supersonic

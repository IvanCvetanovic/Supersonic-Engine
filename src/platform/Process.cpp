#include "platform/Process.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__APPLE__)
#include <TargetConditionals.h>
#endif

// Android and iOS start no programs: there is no shell to run a build from, and an app may not.
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
#define SUPERSONIC_NO_PROCESSES 1
#elif !defined(_WIN32)
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#endif

namespace Supersonic {

#if defined(SUPERSONIC_NO_PROCESSES)

ProcessResult RunProcess(const std::vector<std::string>&, const std::filesystem::path&, const std::function<void(std::string_view)>&,
                         const std::atomic<bool>*) {
    ProcessResult result;
    result.error = "programs cannot be started on this platform";
    return result;
}

#else

namespace {

// Bytes in, whole lines out: a read ends anywhere, a line ends at a newline. The `\r` of a Windows line ending is not part of the line.
class Lines {
public:
    explicit Lines(const std::function<void(std::string_view)>& onLine) : m_onLine(onLine) {}
    void Take(const char* bytes, size_t count) {
        for (size_t i = 0; i < count; ++i) {
            if (bytes[i] == '\n') {
                Emit();
            } else {
                m_line += bytes[i];
            }
        }
    }
    // The last line, if the program ended without a newline.
    void Finish() {
        if (!m_line.empty()) Emit();
    }

private:
    void Emit() {
        if (!m_line.empty() && m_line.back() == '\r') m_line.pop_back();
        m_onLine(m_line);
        m_line.clear();
    }
    const std::function<void(std::string_view)>& m_onLine;
    std::string m_line;
};

} // namespace

#if defined(_WIN32)

namespace {

std::wstring widen(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring wide(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), length);
    return wide;
}

// One argument as the C runtime of the program being started will read it back (CommandLineToArgvW's rules): quoted when it has a space, a tab or a
// quote or is empty; a run of backslashes is doubled only where a quote follows it.
void appendArgument(std::wstring& line, const std::wstring& argument) {
    if (!line.empty()) line += L' ';
    if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        line += argument;
        return;
    }
    line += L'"';
    size_t backslashes = 0;
    for (const wchar_t c : argument) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        line.append(c == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
        backslashes = 0;
        line += c;
    }
    line.append(backslashes * 2, L'\\');
    line += L'"';
}

struct Handle {
    HANDLE value{nullptr};
    ~Handle() { Close(); }
    void Close() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
        value = nullptr;
    }
};

std::string lastError(const char* what) {
    return std::string(what) + " failed: OS error " + std::to_string(static_cast<unsigned long>(GetLastError()));
}

} // namespace

ProcessResult RunProcess(const std::vector<std::string>& argv, const std::filesystem::path& cwd,
                         const std::function<void(std::string_view)>& onLine, const std::atomic<bool>* cancel) {
    ProcessResult result;
    if (argv.empty()) {
        result.error = "no program to run";
        return result;
    }
    std::wstring commandLine;
    for (const std::string& argument : argv) appendArgument(commandLine, widen(argument));

    SECURITY_ATTRIBUTES inherit{};
    inherit.nLength = sizeof inherit;
    inherit.bInheritHandle = TRUE;
    Handle readEnd;
    Handle writeEnd;
    if (!CreatePipe(&readEnd.value, &writeEnd.value, &inherit, 0)) {
        result.error = lastError("CreatePipe");
        return result;
    }
    SetHandleInformation(readEnd.value, HANDLE_FLAG_INHERIT, 0);
    Handle noInput;
    noInput.value = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);

    // A job object that ends everything in it when its last handle is closed, so a cancel reaches the build's compilers and not only the build tool.
    Handle job;
    job.value = CreateJobObjectW(nullptr, nullptr);
    if (job.value) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    }

    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = noInput.value;
    startup.hStdOutput = writeEnd.value;
    startup.hStdError = writeEnd.value;
    PROCESS_INFORMATION started{};
    // Suspended until it is in the job: a child it started before that would be outside it.
    if (!CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                        cwd.empty() ? nullptr : cwd.c_str(), &startup, &started)) {
        result.error = argv[0] + ": " + lastError("CreateProcess");
        return result;
    }
    Handle process;
    process.value = started.hProcess;
    Handle thread;
    thread.value = started.hThread;
    if (job.value) AssignProcessToJobObject(job.value, process.value);
    ResumeThread(thread.value);
    writeEnd.Close();
    noInput.Close();
    result.started = true;

    Lines lines(onLine);
    char buffer[4096];
    bool ended = false;
    const auto endIfCancelled = [&] {
        if (!ended && cancel && cancel->load()) {
            if (!job.value || !TerminateJobObject(job.value, 1)) TerminateProcess(process.value, 1);
            ended = true;
        }
    };
    for (;;) {
        endIfCancelled();
        DWORD available = 0;
        if (!PeekNamedPipe(readEnd.value, nullptr, 0, nullptr, &available, nullptr)) break; // every writer has closed
        if (available > 0) {
            DWORD got = 0;
            if (!ReadFile(readEnd.value, buffer, sizeof buffer, &got, nullptr) || got == 0) break;
            lines.Take(buffer, got);
        } else if (WaitForSingleObject(process.value, 50) == WAIT_OBJECT_0) {
            // The program has gone and there is nothing left to read, though something it started may still hold the pipe.
            if (!PeekNamedPipe(readEnd.value, nullptr, 0, nullptr, &available, nullptr) || available == 0) break;
        }
    }
    lines.Finish();
    while (WaitForSingleObject(process.value, 50) != WAIT_OBJECT_0) endIfCancelled();
    DWORD code = 0;
    if (GetExitCodeProcess(process.value, &code)) result.exitCode = static_cast<int>(code);
    return result;
}

#else

namespace {

// Both ends close on exec, so no other program started meanwhile holds one.
bool makePipe(int ends[2]) {
    if (pipe(ends) != 0) return false;
    fcntl(ends[0], F_SETFD, FD_CLOEXEC);
    fcntl(ends[1], F_SETFD, FD_CLOEXEC);
    return true;
}

} // namespace

ProcessResult RunProcess(const std::vector<std::string>& argv, const std::filesystem::path& cwd,
                         const std::function<void(std::string_view)>& onLine, const std::atomic<bool>* cancel) {
    ProcessResult result;
    if (argv.empty()) {
        result.error = "no program to run";
        return result;
    }
    // Everything the child needs is made before the fork: between fork and exec only calls that are safe in a signal handler may be made, since
    // another thread of this program may have held the allocator's lock at the moment of the fork.
    std::vector<char*> arguments;
    arguments.reserve(argv.size() + 1);
    for (const std::string& argument : argv) arguments.push_back(const_cast<char*>(argument.c_str()));
    arguments.push_back(nullptr);
    const std::string folder = cwd.string();

    int output[2];
    int report[2]; // the child's errno, if it could not become the program
    if (!makePipe(output)) {
        result.error = std::string("pipe failed: ") + std::strerror(errno);
        return result;
    }
    if (!makePipe(report)) {
        result.error = std::string("pipe failed: ") + std::strerror(errno);
        close(output[0]);
        close(output[1]);
        return result;
    }

    const pid_t child = fork();
    if (child == 0) {
        setpgid(0, 0); // a group of its own: a cancel ends all of it
        const int nothing = open("/dev/null", O_RDONLY);
        if (nothing >= 0) dup2(nothing, STDIN_FILENO);
        dup2(output[1], STDOUT_FILENO);
        dup2(output[1], STDERR_FILENO);
        if (folder.empty() || chdir(folder.c_str()) == 0) execvp(arguments[0], arguments.data());
        const int error = errno;
        [[maybe_unused]] const ssize_t told = write(report[1], &error, sizeof error);
        _exit(127);
    }
    close(output[1]);
    close(report[1]);
    if (child < 0) {
        result.error = std::string("fork failed: ") + std::strerror(errno);
        close(output[0]);
        close(report[0]);
        return result;
    }
    setpgid(child, child); // here too, so the group exists whichever of the two runs first

    // The report pipe closes unwritten when exec succeeds.
    int childError = 0;
    ssize_t got = 0;
    do {
        got = read(report[0], &childError, sizeof childError);
    } while (got < 0 && errno == EINTR);
    close(report[0]);
    if (got == static_cast<ssize_t>(sizeof childError)) {
        waitpid(child, nullptr, 0);
        close(output[0]);
        result.error = argv[0] + ": " + std::strerror(childError);
        return result;
    }
    result.started = true;

    // Asked first and killed two seconds later if it is still there: a build tool removes a half-written output when it is asked to stop.
    bool asked = false;
    bool killed = false;
    std::chrono::steady_clock::time_point askedAt{};
    const auto endIfCancelled = [&] {
        if (!cancel || !cancel->load() || killed) return;
        if (!asked) {
            kill(-child, SIGTERM);
            asked = true;
            askedAt = std::chrono::steady_clock::now();
        } else if (std::chrono::steady_clock::now() - askedAt > std::chrono::seconds(2)) {
            kill(-child, SIGKILL);
            killed = true;
        }
    };

    Lines lines(onLine);
    char buffer[4096];
    int status = 0;
    bool reaped = false;
    for (;;) {
        endIfCancelled();
        pollfd watched{output[0], POLLIN, 0};
        const int ready = poll(&watched, 1, 50);
        if (ready > 0) {
            const ssize_t n = read(output[0], buffer, sizeof buffer);
            if (n > 0) {
                lines.Take(buffer, static_cast<size_t>(n));
            } else if (n == 0 || errno != EINTR) {
                break; // every writer has closed
            }
        } else if (ready == 0) {
            // The program has gone and there is nothing left to read, though something it started may still hold the pipe.
            if (reaped) break;
            reaped = waitpid(child, &status, WNOHANG) == child;
        } else if (errno != EINTR) {
            break;
        }
    }
    close(output[0]);
    lines.Finish();
    while (!reaped) {
        endIfCancelled();
        const pid_t waited = waitpid(child, &status, WNOHANG);
        if (waited == child) {
            reaped = true;
        } else if (waited < 0 && errno != EINTR) {
            return result; // somebody else reaped it: how it ended is not known
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    if (WIFEXITED(status)) result.exitCode = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) result.exitCode = 128 + WTERMSIG(status);
    return result;
}

#endif
#endif

} // namespace Supersonic

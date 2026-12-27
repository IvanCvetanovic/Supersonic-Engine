#include "platform/UserFile.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <io.h>
#include <share.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace Supersonic::UserFile {

namespace fs = std::filesystem;

namespace {

// A temp is tried this many names before the write gives up: a collision is a coincidence or a planted file, and sixteen
// in a row is neither.
constexpr int kTempTries = 16;
// The part of the target's name a temp's name keeps. A target's name may already be at the filesystem's limit, and the temp has
// to add its suffix to it.
constexpr size_t kTempStemUnits = 48;
constexpr int kBadCopies = 16;

std::mutex g_sourceMutex;
std::function<std::string(int)> g_source;
std::atomic<std::uint64_t> g_syncCalls{0};
std::atomic<std::uint64_t> g_counter{0};

std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::string reason(int code) { return std::error_code(code, std::generic_category()).message(); }

// An open or a read that failed for a reason another try may not repeat: the file is held for the moment (a sharing or a lock violation from the C runtime on Windows is EACCES,
// which is what a virus scanner or an indexer gives for the few milliseconds it has the file), it is busy, or the call was interrupted. A permission that is really missing is
// EACCES too, and costs the other tries (three waits of the read's delay) before it is answered as what it is.
bool transientErrno(int code) {
    if (code == EACCES || code == EBUSY || code == EAGAIN || code == EINTR) return true;
#if defined(ETXTBSY)
    if (code == ETXTBSY) return true;
#endif
    return false;
}

std::string describe(const std::string& what, const fs::path& path, const std::string& why) {
    return what + " " + utf8(path) + ": " + why;
}

fs::path parentOf(const fs::path& path) {
    fs::path parent = path.parent_path();
    return parent.empty() ? fs::path(".") : parent;
}

std::uint64_t mix(std::uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// Unique per process (clock, process id, an address that ASLR moves), per thread and per call.
std::string defaultToken() {
    static const std::uint64_t boot = [] {
        std::uint64_t seed = static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        seed ^= static_cast<std::uint64_t>(std::chrono::system_clock::now().time_since_epoch().count()) * 31;
#if defined(_WIN32)
        seed ^= static_cast<std::uint64_t>(GetCurrentProcessId()) << 32;
#else
        seed ^= static_cast<std::uint64_t>(::getpid()) << 32;
#endif
        int local = 0;
        seed ^= static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(&local));
        return mix(seed);
    }();
    const std::uint64_t n = ++g_counter;
    const std::uint64_t thread = std::hash<std::thread::id>{}(std::this_thread::get_id());
    std::uint64_t value = mix(boot ^ mix(n) ^ (thread << 1)) & 0xFFFFFFFFFFFFull;
    static const char* digits = "0123456789abcdef";
    std::string token(12, '0');
    for (int i = 11; i >= 0; --i) {
        token[static_cast<size_t>(i)] = digits[value & 0xF];
        value >>= 4;
    }
    return token;
}

std::string tokenFor(int attempt) {
    std::function<std::string(int)> source;
    {
        std::lock_guard<std::mutex> lock(g_sourceMutex);
        source = g_source;
    }
    if (!source) return defaultToken();
    std::string token;
    for (const char c : source(attempt)) {
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) token += c;
    }
    return token.empty() ? "x" : token;
}

// The start of a target's temp names: its filename cut to kTempStemUnits (never inside a character) and ".tmp-".
fs::path::string_type tempPrefix(const fs::path& target) {
    fs::path::string_type stem = target.filename().native();
    if (stem.size() > kTempStemUnits) {
        size_t cut = kTempStemUnits;
#if defined(_WIN32)
        // Wide units: a surrogate pair is two, and a cut between them is not a name.
        if (cut > 0 && stem[cut - 1] >= 0xD800 && stem[cut - 1] <= 0xDBFF) --cut;
#else
        // UTF-8: the first dropped byte may be the middle of a character; back up to the one before it.
        while (cut > 0 && (static_cast<unsigned char>(stem[cut]) & 0xC0) == 0x80) --cut;
#endif
        stem.resize(cut);
    }
    return stem + fs::path(".tmp-").native();
}

// _wfopen is C4996 under MSVC /WX. _wfsopen with _SH_DENYNO is what _wfopen does; _wfopen_s would open unshared, which changes what another process sees.
FILE* openFile(const fs::path& path, const char* narrowMode, const wchar_t* wideMode) {
#if defined(_WIN32)
    (void)narrowMode;
    return _wfsopen(path.c_str(), wideMode, _SH_DENYNO);
#else
    (void)wideMode;
    return std::fopen(path.c_str(), narrowMode);
#endif
}

// The path in the form Windows takes at any length, when it needs it: a path is limited to 259 characters otherwise (long path support is a manifest entry and a registry
// setting, and the engine asks for neither), and a temporary's name is up to seventeen characters longer than the file's it is made for (".tmp-" and a token beside a short
// name), so a file the system takes could not be saved. Only what the layer names itself goes through here; the file the caller named is opened and replaced as it was
// given, and a name too long for the system is still refused with a sentence.
fs::path reachable(const fs::path& path) {
#if defined(_WIN32)
    const DWORD needed = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);   // with the terminating zero
    if (needed == 0 || needed <= MAX_PATH) return path;
    std::wstring full(needed, L'\0');
    const DWORD length = GetFullPathNameW(path.c_str(), needed, full.data(), nullptr);
    if (length == 0 || length >= needed) return path;
    full.resize(length);
    if (full.rfind(L"\\\\?\\", 0) == 0 || full.rfind(L"\\\\.\\", 0) == 0) return fs::path(full);
    if (full.rfind(L"\\\\", 0) == 0) return fs::path(L"\\\\?\\UNC\\" + full.substr(2));
    return fs::path(L"\\\\?\\" + full);
#else
    return path;
#endif
}

// The temp, made by exclusive create: a name that exists is skipped, whatever it holds.
FILE* makeTemp(const fs::path& target, fs::path& tempPath, std::string& error) {
    const fs::path folder = parentOf(target);
    const fs::path::string_type prefix = tempPrefix(target);
    int lastErrno = EEXIST;
    for (int attempt = 0; attempt < kTempTries; ++attempt) {
        const fs::path candidate = reachable(folder / fs::path(prefix + fs::path(tokenFor(attempt)).native()));
        errno = 0;
        FILE* file = openFile(candidate, "wbx", L"wbx");
        if (file != nullptr) {
            tempPath = candidate;
            return file;
        }
        lastErrno = errno;
        // Another name cannot fix a refusal that is not "taken": no permission, no space, no such folder.
        if (lastErrno != EEXIST) break;
    }
    error = describe("could not make a temporary file for", target,
                     lastErrno == EEXIST ? "every one of " + std::to_string(kTempTries) + " names tried was taken" : reason(lastErrno));
    return nullptr;
}

bool syncStream(FILE* file, std::string& error) {
    ++g_syncCalls;
    if (std::fflush(file) != 0) {
        error = reason(errno);
        return false;
    }
#if defined(_WIN32)
    if (_commit(_fileno(file)) != 0) {
        error = reason(errno);
        return false;
    }
#elif defined(__APPLE__)
    // fsync on macOS hands the data to the drive and not necessarily to the platter; F_FULLFSYNC asks the drive to flush.
    if (::fcntl(::fileno(file), F_FULLFSYNC) == -1 && ::fsync(::fileno(file)) != 0) {
        error = reason(errno);
        return false;
    }
#else
    if (::fsync(::fileno(file)) != 0) {
        error = reason(errno);
        return false;
    }
#endif
    return true;
}

void removeQuietly(const fs::path& path) {
    std::error_code ignored;
    fs::remove(path, ignored);
}

// A symlinked file is written through: the temp is made beside what it points at and replaces that.
fs::path resolveLink(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_symlink(path, ec)) return path;
    const fs::path resolved = fs::canonical(path, ec);
    return ec ? path : resolved;
}

// Writes `bytes` to a fresh temp for `target` (two halves, flushed, synced) and returns its path, or empty with `error`.
fs::path writeTemp(const fs::path& target, const std::string& bytes, bool sync, const WriteOptions* hooks, std::string& error) {
    fs::path temp;
    FILE* file = makeTemp(target, temp, error);
    if (file == nullptr) return {};

    const size_t half = bytes.size() / 2;
    bool ok = std::fwrite(bytes.data(), 1, half, file) == half && std::fflush(file) == 0;
    int failure = ok ? 0 : errno;
    if (ok && hooks != nullptr && hooks->afterFirstHalf) hooks->afterFirstHalf(temp);
    if (ok) {
        const size_t rest = bytes.size() - half;
        ok = std::fwrite(bytes.data() + half, 1, rest, file) == rest;
        if (!ok) failure = errno;
    }
    std::string syncError;
    if (ok) {
        if (sync) {
            ok = syncStream(file, syncError);
        } else {
            ok = std::fflush(file) == 0;
            if (!ok) failure = errno;
        }
    }
    if (std::fclose(file) != 0 && ok) {
        ok = false;
        failure = errno;
    }
    if (!ok) {
        removeQuietly(temp);
        error = describe("could not write", target, syncError.empty() ? reason(failure) : syncError);
        return {};
    }
    return temp;
}

// Whether a modification time is further than `seconds` from now in EITHER direction: a temp made when the clock was wrong is dated ahead, and never becomes old.
bool farFromNow(fs::file_time_type modified, fs::file_time_type now, std::int64_t seconds) {
    const auto limit = std::chrono::seconds(seconds);
    return modified > now ? modified - now > limit : now - modified > limit;
}

} // namespace

bool RenameOver(const fs::path& from, const fs::path& to, std::string& error) {
    std::error_code ec;
#if defined(_WIN32)
    // A file a virus scanner or an indexer has open cannot be replaced for the moment it holds it.
    for (int attempt = 0; attempt < 6; ++attempt) {
        ec.clear();
        fs::rename(from, to, ec);
        if (!ec) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20 * (attempt + 1)));
    }
#else
    fs::rename(from, to, ec);
    if (!ec) return true;
#endif
    error = ec.message();
    return false;
}

WriteResult WriteAtomic(const fs::path& requested, const std::string& bytes, const WriteOptions& options) {
    WriteResult result;
    if (requested.empty() || !requested.has_filename()) {
        result.error = "no file name to write to";
        return result;
    }
    const fs::path target = resolveLink(requested);
    const fs::path folder = parentOf(target);

    std::error_code ec;
    if (options.makeDirectories) {
        fs::create_directories(folder, ec);
        if (ec && !fs::is_directory(folder, ec)) {
            result.error = describe("could not make the folder for", target, ec.message());
            return result;
        }
    }
    // A directory standing where the file should be is the one thing a rename over it cannot do; say so before a byte is written.
    ec.clear();
    if (fs::is_directory(target, ec)) {
        result.error = describe("could not replace", target, "it is a folder, not a file");
        return result;
    }

    std::string error;
    const fs::path temp = writeTemp(target, bytes, options.sync, &options, error);
    if (temp.empty()) {
        result.error = error;
        return result;
    }

#if !defined(_WIN32)
    // The replaced file's permission bits, so a save does not quietly reset a file somebody made group-readable.
    struct stat existing {};
    if (::stat(target.c_str(), &existing) == 0) ::chmod(temp.c_str(), existing.st_mode & 07777);
#endif

    // The file this replaces, kept - made through a temp of its own, so the backup is never half written, and only when it was
    // worth keeping. A backup that cannot be made is not a reason to lose the save.
    if (options.keepBackup) {
        const fs::path bak = BackupPath(target);
        ReadOptions once;
        once.attempts = 1;
        const ReadResult old = ReadWhole(target, once);
        if (old.ok()) {
            const bool worth = options.backupIf ? options.backupIf(old.text) : !old.text.empty();
            if (worth) {
                std::string backupError;
                const fs::path bakTemp = writeTemp(bak, old.text, options.sync, nullptr, backupError);
                if (bakTemp.empty()) {
                    result.warning = "no backup was made: " + backupError;
                } else if (!RenameOver(bakTemp, bak, backupError)) {
                    removeQuietly(bakTemp);
                    result.warning = describe("no backup was made, could not replace", bak, backupError);
                } else {
                    result.backedUp = true;
                }
            }
        }
    }

    if (options.beforeCommit) options.beforeCommit();
    if (!RenameOver(temp, target, error)) {
        removeQuietly(temp);
        result.error = describe("could not replace", target, error);
        return result;
    }
    if (options.sync) {
        std::string syncError;
        if (!SyncFolder(folder, &syncError) && result.warning.empty()) {
            result.warning = describe("the folder of", target, "was not synced: " + syncError);
        }
    }
    if (options.staleAfterSeconds > 0) {
        std::string sweepWarning;
        SweepStaleTemps(target, options.staleAfterSeconds, &sweepWarning);
        if (result.warning.empty()) result.warning = sweepWarning;
    }
    result.ok = true;
    return result;
}

ReadResult ReadWhole(const fs::path& path, const ReadOptions& options) {
    ReadResult result;
    const int attempts = std::max(1, options.attempts);
    for (int attempt = 0; attempt < attempts; ++attempt) {
        const bool last = attempt + 1 == attempts;
        auto retry = [&] {
            if (!last) std::this_thread::sleep_for(std::chrono::milliseconds(std::max(0, options.retryDelayMs)));
        };

        std::error_code ec;
        const fs::file_status status = fs::status(path, ec);
        if (status.type() == fs::file_type::not_found) {
            result.status = ReadStatus::Missing;
            result.error = describe("there is no file", path, "");
            return result;
        }
        if (ec) {
            result.status = ReadStatus::Unreadable;
            result.error = describe("could not look at", path, ec.message());
            return result;
        }
        if (status.type() != fs::file_type::regular) {
            result.status = ReadStatus::NotAFile;
            result.error = describe("not a file:", path, "it is a folder or a special file");
            return result;
        }
        const std::uintmax_t sizeBefore = fs::file_size(path, ec);
        const auto timeBefore = fs::last_write_time(path, ec);
        if (ec) {
            result.status = ReadStatus::Unreadable;
            result.error = describe("could not look at", path, ec.message());
            return result;
        }
        if (sizeBefore > options.maxBytes) {
            result.status = ReadStatus::TooLarge;
            result.error = describe("too large to read:", path, std::to_string(sizeBefore) + " bytes, the limit is " + std::to_string(options.maxBytes));
            return result;
        }

        errno = 0;
        const int injected = options.openFault ? options.openFault(attempt) : 0;
        FILE* file = injected != 0 ? nullptr : openFile(path, "rb", L"rb");
        if (file == nullptr) {
            const int code = injected != 0 ? injected : errno;
            if (code == ENOENT) {
                // Gone between the look and the open: somebody is replacing it. Look again.
                result.status = ReadStatus::Unstable;
                result.error = describe("could not open", path, reason(code));
                retry();
                continue;
            }
            result.status = ReadStatus::Unreadable;
            result.error = describe("could not open", path, reason(code));
            if (transientErrno(code)) {
                // Held for the moment: a scanner, an indexer, a sync client. Wait and ask again; after the last attempt it is what the system said, Unreadable.
                result.error += last ? "" : " (will try again)";
                retry();
                continue;
            }
            return result;
        }
        std::string text;
        char chunk[64 * 1024];
        bool tooLarge = false;
        bool failed = false;
        for (;;) {
            const size_t got = std::fread(chunk, 1, sizeof chunk, file);
            if (got > 0) {
                if (text.size() + got > options.maxBytes) {
                    tooLarge = true;
                    break;
                }
                text.append(chunk, got);
            }
            if (got < sizeof chunk) {
                failed = std::ferror(file) != 0;
                break;
            }
        }
        const int readErrno = errno;
        std::fclose(file);
        if (tooLarge) {
            result.status = ReadStatus::TooLarge;
            result.error = describe("too large to read:", path, "it grew past " + std::to_string(options.maxBytes) + " bytes");
            return result;
        }
        if (failed) {
            result.status = ReadStatus::Unreadable;
            result.error = describe("could not read", path, reason(readErrno));
            if (transientErrno(readErrno)) {
                // A byte range another process has locked reads as a violation, for as long as it holds it.
                retry();
                continue;
            }
            return result;
        }

        if (options.afterRead) options.afterRead(attempt);

        // The same file when the read began and when it ended: the size and the modification time are what a replacement changes.
        ec.clear();
        const std::uintmax_t sizeAfter = fs::file_size(path, ec);
        const auto timeAfter = ec ? timeBefore : fs::last_write_time(path, ec);
        if (!ec && sizeAfter == sizeBefore && timeAfter == timeBefore && text.size() == sizeBefore) {
            result.status = ReadStatus::Ok;
            result.text = std::move(text);
            result.error.clear();
            return result;
        }
        result.status = ReadStatus::Unstable;
        result.error = describe("kept changing while it was read:", path, std::to_string(attempts) + " attempt(s)");
        retry();
    }
    result.text.clear();
    return result;
}

RangeResult ReadRange(const fs::path& path, std::uint64_t offset, std::uint64_t length) {
    RangeResult result;
    std::error_code ec;
    const fs::file_status status = fs::status(path, ec);
    if (status.type() == fs::file_type::not_found) {
        result.status = ReadStatus::Missing;
        result.error = describe("there is no file", path, "");
        return result;
    }
    if (ec) {
        result.status = ReadStatus::Unreadable;
        result.error = describe("could not look at", path, ec.message());
        return result;
    }
    if (status.type() != fs::file_type::regular) {
        result.status = ReadStatus::NotAFile;
        result.error = describe("not a file:", path, "it is a folder or a special file");
        return result;
    }
    const std::uintmax_t size = fs::file_size(path, ec);
    if (ec) {
        result.status = ReadStatus::Unreadable;
        result.error = describe("could not look at", path, ec.message());
        return result;
    }
    result.fileSize = size;
    errno = 0;
    FILE* file = openFile(path, "rb", L"rb");
    if (file == nullptr) {
        result.status = ReadStatus::Unreadable;
        result.error = describe("could not open", path, reason(errno));
        return result;
    }
    bool ok = true;
    if (offset < size && length > 0) {
#if defined(_WIN32)
        ok = _fseeki64(file, static_cast<__int64>(offset), SEEK_SET) == 0;
#else
        ok = ::fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
        if (ok) {
            const std::uint64_t want = std::min<std::uint64_t>(length, size - offset);
            result.text.resize(static_cast<std::size_t>(want));
            const std::size_t got = std::fread(result.text.data(), 1, result.text.size(), file);
            result.text.resize(got);
            ok = got == want || std::ferror(file) == 0;
        }
    }
    const int readErrno = errno;
    std::fclose(file);
    if (!ok) {
        result.status = ReadStatus::Unreadable;
        result.text.clear();
        result.error = describe("could not read", path, reason(readErrno));
        return result;
    }
    result.status = ReadStatus::Ok;
    return result;
}

namespace {

// The name `<path>.bad-N` an aside file goes to: the first of 1..kBadCopies not taken, or, when all are, the one put there FIRST (cleared). Empty, with `error`, when there is nothing at
// `path` or the oldest cannot be cleared.
fs::path asideName(const fs::path& path, std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error != nullptr) *error = why;
        return fs::path{};
    };
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(path, ec))) return fail(describe("nothing to move aside at", path, "it is not there"));

    const fs::path folder = parentOf(path);
    const std::string name = utf8(path.filename());
    auto candidate = [&](int n) { return folder / fs::path(name + ".bad-" + std::to_string(n)); };

    fs::path chosen;
    for (int n = 1; n <= kBadCopies && chosen.empty(); ++n) {
        ec.clear();
        if (!fs::exists(fs::symlink_status(candidate(n), ec))) chosen = candidate(n);
    }
    if (chosen.empty()) {
        // All taken: the oldest is replaced, so the newest evidence is what is kept.
        fs::file_time_type oldest = fs::file_time_type::max();
        for (int n = 1; n <= kBadCopies; ++n) {
            ec.clear();
            const auto modified = fs::last_write_time(candidate(n), ec);
            if (ec) {
                chosen = candidate(n);
                break;
            }
            if (modified < oldest) {
                oldest = modified;
                chosen = candidate(n);
            }
        }
        ec.clear();
        fs::remove_all(chosen, ec);
        if (ec) return fail(describe("could not clear", chosen, ec.message()));
    }
    return chosen;
}

// A rename keeps the modification time of the CONTENTS, and "the oldest is replaced" must mean the one moved aside first: a file written a year ago that was moved aside a
// second ago is the newest evidence there is. Stamped now (best effort: where it cannot be, the order falls back to the contents', as it was).
void stampNow(const fs::path& chosen) {
    std::error_code ec;
    fs::last_write_time(chosen, fs::file_time_type::clock::now(), ec);
}

} // namespace

fs::path MoveAside(const fs::path& path, std::string* error) {
    const fs::path chosen = asideName(path, error);
    if (chosen.empty()) return chosen;
    std::error_code ec;
    fs::rename(path, chosen, ec);
    if (ec) {
        if (error != nullptr) *error = describe("could not move aside", path, ec.message());
        return fs::path{};
    }
    stampNow(chosen);
    return chosen;
}

fs::path CopyAside(const fs::path& path, std::string* error) {
    std::error_code ec;
    if (fs::is_directory(path, ec)) {
        if (error != nullptr) *error = describe("could not copy aside", path, "it is a folder (MoveAside moves one)");
        return fs::path{};
    }
    const fs::path chosen = asideName(path, error);
    if (chosen.empty()) return chosen;
    ec.clear();
    fs::copy_file(path, chosen, fs::copy_options::none, ec);
    if (ec) {
        std::error_code ignored;
        fs::remove(chosen, ignored);
        if (error != nullptr) *error = describe("could not copy aside", path, ec.message());
        return fs::path{};
    }
    stampNow(chosen);
    return chosen;
}

RecoverResult ReadRecovering(const fs::path& path,
                             const std::function<bool(const std::string&, std::string*)>& accepts,
                             const ReadOptions& options) {
    RecoverResult out;
    const ReadResult primary = ReadWhole(path, options);
    out.primary = primary.status;
    if (primary.status == ReadStatus::Missing) return out;

    std::string why;
    if (primary.ok()) {
        if (accepts(primary.text, &why)) {
            out.source = RecoverSource::Primary;
            out.text = primary.text;
            return out;
        }
        why = why.empty() ? "it was not a usable document" : why;
    } else {
        why = primary.error;
    }

    // What is moved aside is what is wrong with the FILE. A file over the reader's LIMIT is not damaged: it is never moved, cut or replaced here (the rule of the slot store, SaveGame), the .bak is
    // read in its place, and whoever writes over the name next keeps a copy of it first (PlayerSettings::Save). An unreadable or unstable one is the machine's, and moving it would only hide it
    // from a read that may work in a moment.
    const bool moveIt = primary.ok() || primary.status == ReadStatus::NotAFile;
    std::string note = utf8(path.filename()) + " was not used (" + why + ")";
    if (moveIt) {
        std::string moveError;
        out.movedTo = MoveAside(path, &moveError);
        note += out.movedTo.empty() ? "; it could not be moved aside (" + moveError + ")" : "; moved to " + utf8(out.movedTo.filename());
    } else if (primary.status == ReadStatus::TooLarge) {
        note += "; left where it is";
    }

    const fs::path bak = BackupPath(path);
    const ReadResult backup = ReadWhole(bak, options);
    std::string backupWhy;
    if (backup.ok() && accepts(backup.text, &backupWhy)) {
        out.source = RecoverSource::Backup;
        out.text = backup.text;
        out.note = note + "; read " + utf8(bak.filename()) + " instead";
        return out;
    }
    out.note = note + (backup.status == ReadStatus::Missing ? "; there is no " + utf8(bak.filename())
                                                            : "; " + utf8(bak.filename()) + " was not usable either");
    return out;
}

fs::path BackupPath(const fs::path& path) {
    return parentOf(path) / fs::path(utf8(path.filename()) + ".bak");
}

bool IsTempName(const std::string& filename) {
    const size_t at = filename.rfind(".tmp-");
    if (at == std::string::npos || at == 0) return false;
    const size_t tokenStart = at + 5;
    if (tokenStart >= filename.size()) return false;
    for (size_t i = tokenStart; i < filename.size(); ++i) {
        const char c = filename[i];
        const bool alnum = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (!alnum) return false;
    }
    return true;
}

fs::path CreateTemp(const fs::path& target, std::string* error) {
    std::string why;
    fs::path temp;
    FILE* file = makeTemp(target, temp, why);
    if (file == nullptr) {
        if (error != nullptr) *error = why;
        return {};
    }
    std::fclose(file);
    return temp;
}

int SweepStaleTemps(const fs::path& target, std::int64_t olderThanSeconds, std::string* warning) {
    const fs::path folder = parentOf(target);
    const std::vector<fs::path::string_type> prefixes = {tempPrefix(target), tempPrefix(BackupPath(target))};
    int removed = 0;
    std::error_code ec;
    const auto now = fs::file_time_type::clock::now();
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path::string_type name = it->path().filename().native();
        if (!IsTempName(utf8(it->path().filename()))) continue;
        bool ours = false;
        for (const fs::path::string_type& prefix : prefixes) {
            if (name.compare(0, prefix.size(), prefix) == 0) ours = true;
        }
        if (!ours) continue;
        std::error_code entryError;
        const fs::path file = reachable(it->path());   // a temporary can be past the limit where the folder is not
        if (!fs::is_regular_file(file, entryError)) continue;
        const auto modified = fs::last_write_time(file, entryError);
        if (entryError) continue;
        if (!farFromNow(modified, now, olderThanSeconds)) continue;
        if (fs::remove(file, entryError)) {
            ++removed;
        } else if (entryError && warning != nullptr && warning->empty()) {
            *warning = describe("could not remove the stale temporary file", it->path(), entryError.message());
        }
    }
    return removed;
}

bool SyncFile(const fs::path& path, std::string* error) {
    ++g_syncCalls;
#if defined(_WIN32)
    FILE* file = _wfsopen(path.c_str(), L"r+b", _SH_DENYNO);
    if (file == nullptr) {
        if (error != nullptr) *error = describe("could not open", path, reason(errno));
        return false;
    }
    const bool ok = _commit(_fileno(file)) == 0;
    const int code = errno;
    std::fclose(file);
    if (!ok && error != nullptr) *error = describe("could not sync", path, reason(code));
    return ok;
#else
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        if (error != nullptr) *error = describe("could not open", path, reason(errno));
        return false;
    }
    const bool ok = ::fsync(fd) == 0;
    const int code = errno;
    ::close(fd);
    if (!ok && error != nullptr) *error = describe("could not sync", path, reason(code));
    return ok;
#endif
}

bool SyncFolder(const fs::path& folder, std::string* error) {
    ++g_syncCalls;
#if defined(_WIN32)
    // There is no folder to sync: the rename was made durable by the flush of the file and the move.
    (void)folder;
    (void)error;
    return true;
#else
    const int fd = ::open(folder.c_str(), O_RDONLY);
    if (fd < 0) {
        if (error != nullptr) *error = describe("could not open", folder, reason(errno));
        return false;
    }
    const bool ok = ::fsync(fd) == 0;
    const int code = errno;
    ::close(fd);
    if (!ok && error != nullptr) *error = describe("could not sync", folder, reason(code));
    return ok;
#endif
}

void SetTempNameSource(std::function<std::string(int)> source) {
    std::lock_guard<std::mutex> lock(g_sourceMutex);
    g_source = std::move(source);
}

std::uint64_t SyncCalls() { return g_syncCalls.load(); }

} // namespace Supersonic::UserFile

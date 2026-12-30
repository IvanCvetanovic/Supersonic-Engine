// Where a game writes what belongs to the player.
//
// The engine had no answer to this at all, which is why the one game in the
// tree constructed a Profile it never saved and handed its Match an empty run
// path. Both obvious answers are wrong in a way that only shows up after
// shipping: beside the executable fails on a read-only install, and the working
// directory is whatever the shortcut pointed at.
//
// Two things are checked here and they need different instruments. The
// SANITISER is pure, so it is checked directly and exhaustively. The DIRECTORY
// touches the real environment and the real filesystem, so it is checked
// through properties that hold whatever this machine's %APPDATA% happens to be
// - it is absolute, it exists afterwards, it is under the platform's own root,
// and two names do not collide - rather than against a path written down here,
// which would pass only on the machine that wrote it.

#include "TestHarness.hpp"

#include "core/AtomicFile.hpp"
#include "platform/ExecutablePath.hpp"
#include "platform/UserFile.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <csignal>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace Supersonic;

namespace {

#if defined(_WIN32)
// Read wide, the way UserDataDirectory reads it, so the comparisons below
// cannot disagree with it about a name the ANSI code page cannot spell.
std::filesystem::path environmentPath(const wchar_t* name) {
    wchar_t* raw = nullptr;
    std::size_t length = 0;
    if (_wdupenv_s(&raw, &length, name) != 0 || raw == nullptr) return {};
    std::filesystem::path value(raw);
    std::free(raw);
    return value;
}
#endif

// --- The sanitiser -------------------------------------------------------

void testAnOrdinaryNameIsLeftAlone() {
    CHECK(SanitiseForPathComponent("Wolf Brigade") == "Wolf Brigade");
    CHECK(SanitiseForPathComponent("HUSK") == "HUSK");
    CHECK(SanitiseForPathComponent("game-2_v3") == "game-2_v3");
}

void testASeparatorCannotEscapeTheFolderItNames() {
    // The whole reason the name is sanitised rather than trusted. `title` comes
    // out of a manifest a game author wrote, and a path component is not a
    // place to discover that they used a slash.
    CHECK(SanitiseForPathComponent("a/b") == "a_b");
    CHECK(SanitiseForPathComponent("a\\b") == "a_b");
    CHECK(SanitiseForPathComponent("..") == "");
    CHECK(SanitiseForPathComponent("../../etc") == "____etc");
    CHECK(SanitiseForPathComponent("C:name") == "C_name");
}

void testTrailingDotsAndSpacesAreStrippedRatherThanReplaced() {
    // Windows drops a trailing dot from a directory name silently, so a folder
    // CREATED as "Game." is later OPENED as "Game" and the two names stop
    // agreeing about where the save is. Replacing it with an underscore would
    // keep them agreeing but on a name nobody chose.
    CHECK(SanitiseForPathComponent("Game.") == "Game");
    CHECK(SanitiseForPathComponent("Game...") == "Game");
    CHECK(SanitiseForPathComponent("  Game  ") == "Game");
    CHECK(SanitiseForPathComponent(" . Game . ") == "Game");
}

void testANameWithNothingUsableInItIsRefused() {
    // Empty rather than a made-up default. A game whose title sanitises to
    // nothing has a bug in its manifest, and inventing "Supersonic" for it
    // would put two such games in the same folder.
    CHECK(SanitiseForPathComponent("") == "");
    CHECK(SanitiseForPathComponent("...") == "");
    CHECK(SanitiseForPathComponent("   ") == "");
}

void testTheDotInAVersionSurvivesInTheMiddle() {
    // Only the padding is stripped. A dot between two kept characters is a
    // legitimate part of a name and there is no reason to lose it.
    CHECK(SanitiseForPathComponent("Game v1.2") == "Game v1_2");
}

// --- The directory -------------------------------------------------------

void testTheDirectoryIsAbsoluteAndExistsAfterwards() {
    const std::filesystem::path directory = UserDataDirectory("Supersonic Test Suite");

    CHECK_MSG(!directory.empty(), "this platform must be able to say where home is");
    if (directory.empty()) return;

    CHECK_MSG(directory.is_absolute(), "a save path a shortcut can move is not a save path");

    std::error_code ec;
    CHECK_MSG(std::filesystem::is_directory(directory, ec),
              "it is CREATED, because every caller would otherwise have to");

    // And it is genuinely writable, which is the only property the caller
    // actually wants. A directory that exists and refuses writes is the exact
    // failure that ruled out installing beside the executable.
    const std::filesystem::path probe = directory / "write_probe.txt";
    {
        std::ofstream out(probe, std::ios::binary);
        out << "ok";
    }
    CHECK_MSG(std::filesystem::exists(probe, ec), "and written into");

    std::filesystem::remove(probe, ec);
    std::filesystem::remove(directory, ec);
}

void testItSitsUnderThePlatformsOwnRootRatherThanBesideTheExecutable() {
    const std::filesystem::path directory = UserDataDirectory("Supersonic Test Suite");
    if (directory.empty()) return;

    // Compared against the environment this machine actually has, not against a
    // path written down here - a literal would pass only where it was written.
#if defined(_WIN32)
    const std::filesystem::path root = environmentPath(L"APPDATA");
#else
    const char* home = std::getenv("HOME");
    const std::filesystem::path root = home ? std::filesystem::path(home) : std::filesystem::path();
#endif
    CHECK_MSG(!root.empty(), "the platform names a root");
    if (root.empty()) return;

    const std::string prefix = root.string();
    CHECK_MSG(directory.string().rfind(prefix, 0) == 0,
              "the save goes under the user's own root: got " + directory.string());

    // And explicitly NOT beside the binary, which is the answer this function
    // exists to replace.
    CHECK_MSG(directory.parent_path() != ExecutableDirectory(),
              "not beside the executable, which a read-only install forbids");

    std::error_code ec;
    std::filesystem::remove(directory, ec);
}

void testTwoGamesDoNotShareASaveFolder() {
    const std::filesystem::path first = UserDataDirectory("Supersonic Test One");
    const std::filesystem::path second = UserDataDirectory("Supersonic Test Two");
    if (first.empty() || second.empty()) return;

    CHECK_MSG(first != second, "each game gets its own folder");

    std::error_code ec;
    std::filesystem::remove(first, ec);
    std::filesystem::remove(second, ec);
}

void testASeparatorInTheNameDoesNotNestTheSaveFolder() {
    // The directory-side half of the sanitiser check, and it is here because
    // the pure tests above cannot reach it: they call SanitiseForPathComponent
    // themselves, so a UserDataDirectory that stopped calling it would leave
    // every one of them green. A name carrying a separator would then create a
    // NESTED directory that exists and is writable, which passes every other
    // property in this file.
    const std::filesystem::path nested = UserDataDirectory("Supersonic/Test/Nested");
    if (nested.empty()) return;

    CHECK_MSG(nested.filename() == "Supersonic_Test_Nested",
              "the whole name is one component: got " + nested.filename().string());

    const std::filesystem::path plain = UserDataDirectory("Supersonic Test Suite");
    CHECK_MSG(nested.parent_path() == plain.parent_path(),
              "and it sits beside an ordinary game rather than under one");

    std::error_code ec;
    std::filesystem::remove(nested, ec);
    std::filesystem::remove(plain, ec);
}

void testAProfileFolderOutsideTheCodePageIsFoundByItsRealName() {
#if defined(_WIN32)
    // The narrow environment is the wide one pushed through the ANSI code
    // page, so on a Western European system a c-acute comes back from getenv
    // as a plain c and a CJK character as '?' - and the save goes to a folder
    // that is not the player's, or to none. Pointing APPDATA at such a folder
    // for one call is the only way to see it: the real profile on a build
    // machine is almost always plain ASCII, where the narrow and wide reads
    // agree. Built from code points because the build names no source charset,
    // and MSVC would read a raw UTF-8 literal through the code page under test.
    const std::filesystem::path original = environmentPath(L"APPDATA");
    std::error_code ec;
    const std::wstring folder =
        std::wstring(L"Supersonic Cvetanovi") + wchar_t{0x0107} + L' ' + wchar_t{0x96EA};
    const std::filesystem::path root = std::filesystem::temp_directory_path(ec) / folder;
    std::filesystem::create_directories(root, ec);
    CHECK_MSG(!ec, "the stand-in profile folder can be made");
    if (ec) return;

    _wputenv_s(L"APPDATA", root.c_str());
    const std::filesystem::path directory = UserDataDirectory("Supersonic Test Suite");
    _wputenv_s(L"APPDATA", original.c_str());

    CHECK_MSG(directory.parent_path() == root,
              "the save goes under the folder the profile is really called");
    CHECK_MSG(std::filesystem::is_directory(directory, ec), "and it is really there");

    std::filesystem::remove_all(root, ec);
#endif
}

void testAGameWithNoUsableNameGetsNoDirectory() {
    // It must not fall back to the root itself. Creating %APPDATA% and handing
    // it back would put one game's save beside every other application's data.
    CHECK_MSG(UserDataDirectory("").empty(), "an empty name gets nothing");
    CHECK_MSG(UserDataDirectory("...").empty(), "and so does one that sanitises away");
    // A folder named for a Windows device cannot be made there, and a save that moves between machines must not depend on which one it is on.
    for (const char* device : {"CON", "nul", "Aux", "COM1", "lpt0", "  con  "}) {
        CHECK_MSG(UserDataDirectory(device).empty(), std::string("a game called '") + device + "' gets nothing");
    }
    CHECK_MSG(SanitiseForPathComponent("CON") == "CON", "the sanitiser is only text, and says what it always said");
    {
        std::error_code ec;
        const std::filesystem::path console = UserDataDirectory("Supersonic Console Test");
        CHECK_MSG(!console.empty(), "a name that merely starts like a device is a name");
        std::filesystem::remove(console, ec);
    }
}

void testTheSameNameGivesTheSamePlaceTwice() {
    // A save the game cannot find again is not a save. This is the property the
    // working-directory answer fails.
    const std::filesystem::path first = UserDataDirectory("Supersonic Test Suite");
    const std::filesystem::path second = UserDataDirectory("Supersonic Test Suite");
    CHECK_MSG(first == second, "asking twice gives one answer");

    std::error_code ec;
    std::filesystem::remove(first, ec);
}


// --- The user-file layer (S20) -------------------------------------------------------------------------------------
//
// What a player's file has to survive: a kill part way through a write, a full disk, a folder that cannot be written, a file
// that is replaced while it is read, a name already taken, a directory where the file should be. The box these run on is
// ROOT, for which a read-only folder is no obstacle, so the write permission is taken away by becoming `nobody` for the call
// (or, not as root, by chmod); where neither can be done the case says NOT CHECKED and the suite ends Skipped.
// The POSIX guarantees are what runs here. Windows' (a rename over a file a virus scanner holds open, a flush on close, a path
// over 260) are the owner's machines, in docs/planning/2026-12-19-s20-local-handoff.md.

namespace uf = Supersonic::UserFile;
namespace fs = std::filesystem;

struct Scratch {
    fs::path dir;
    explicit Scratch(const std::string& tag) {
        static std::atomic<int> counter{0};
        std::error_code ec;
        dir = fs::temp_directory_path(ec) / ("ss_userfile_" + tag + "_" +
#if defined(_WIN32)
            std::to_string(static_cast<long>(std::chrono::steady_clock::now().time_since_epoch().count())) + "_"
#else
            std::to_string(static_cast<long>(::getpid())) + "_"
#endif
            + std::to_string(counter++));
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
#if !defined(_WIN32)
        ::chmod(dir.c_str(), 0755);
#endif
    }
    ~Scratch() {
        std::error_code ec;
        fs::permissions(dir, fs::perms::owner_all, fs::perm_options::add, ec);
        fs::remove_all(dir, ec);
    }
    fs::path operator/(const std::string& name) const { return dir / name; }
};

void put(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::vector<std::string> listing(const fs::path& dir) {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) names.push_back(entry.path().filename().string());
    std::sort(names.begin(), names.end());
    return names;
}

void mkdirs(const fs::path& path) {
    std::error_code ec;
    fs::create_directories(path, ec);
}

void rm(const fs::path& path) {
    std::error_code ec;
    fs::remove_all(path, ec);
}

std::uintmax_t sizeOf(const fs::path& path) {
    std::error_code ec;
    const std::uintmax_t size = fs::file_size(path, ec);
    return ec ? static_cast<std::uintmax_t>(-1) : size;
}

std::string joined(const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& name : names) out += (out.empty() ? "" : ", ") + name;
    return "[" + out + "]";
}

bool accepts(const std::string& text, std::string* why) {
    if (!text.empty() && text.front() == '{' && text.back() == '}') return true;
    if (why != nullptr) *why = "not a document";
    return false;
}

// Runs `call` as somebody who may not write to `folder` (or read `file`): `nobody` where this process is root, else with the mode
// bits taken away. False when neither could be arranged here.
#if !defined(_WIN32)
bool asSomeoneWithoutAccess(const fs::path& entry, mode_t modeWhile, const std::function<void()>& call) {
    struct stat before {};
    if (::stat(entry.c_str(), &before) != 0) return false;
    if (::geteuid() == 0) {
        if (::chmod(entry.c_str(), modeWhile) != 0) return false;
        if (::seteuid(65534) != 0) {
            ::chmod(entry.c_str(), before.st_mode & 07777);
            return false;
        }
        call();
        const int back = ::seteuid(0);
        ::chmod(entry.c_str(), before.st_mode & 07777);
        return back == 0;
    }
    if (::chmod(entry.c_str(), modeWhile) != 0) return false;
    call();
    ::chmod(entry.c_str(), before.st_mode & 07777);
    return true;
}
#endif

void testAWriteIsWholeAndReplacesTheOldOneLeavingNothingElse() {
    Scratch scratch("write");
    const fs::path target = scratch / "settings.json";

    uf::WriteResult first = uf::WriteAtomic(target, "{\"one\":1}");
    CHECK_MSG(first.ok, first.error);
    CHECK(!first.backedUp);
    CHECK(slurp(target) == "{\"one\":1}");
    CHECK_MSG(uf::WriteAtomic(target, "{\"two\":2}").ok, "a replace");
    CHECK(slurp(target) == "{\"two\":2}");
    CHECK_MSG(listing(scratch.dir) == std::vector<std::string>{"settings.json"}, joined(listing(scratch.dir)));

    // Any bytes: NULs, CRLF, a long run. 3 MiB goes through the two halves and the flush as one file.
    std::string bytes;
    for (int i = 0; i < 3 * 1024 * 1024; ++i) bytes += static_cast<char>((i * 31 + (i >> 8)) & 0xFF);
    bytes.append("\r\n\0tail", 7);   // by length: a plain += stops at the NUL and the tail is never written
    bytes.push_back('\0');
    CHECK(uf::WriteAtomic(target, bytes).ok);
    CHECK_MSG(slurp(target) == bytes, "the bytes come back as written, a NUL and a CRLF included");

    // Nothing at all is a file too, and one byte (whose first half is empty).
    CHECK(uf::WriteAtomic(target, "").ok && sizeOf(target) == 0);
    CHECK(uf::WriteAtomic(target, "x").ok && slurp(target) == "x");

#if !defined(_WIN32)
    // A symlinked file (a dotfiles manager's) is written THROUGH: the link stays a link and what it points at is replaced.
    const fs::path real = scratch / "real.json";
    const fs::path link = scratch / "link.json";
    put(real, "{\"real\":1}");
    std::error_code linkError;
    fs::create_symlink(real, link, linkError);
    if (!linkError) {
        CHECK(uf::WriteAtomic(link, "{\"through\":1}").ok);
        CHECK_MSG(fs::is_symlink(link) && slurp(real) == "{\"through\":1}", "the link is still a link and its target is the new file");
    }
    fs::remove(link, linkError);
    fs::remove(real, linkError);
#endif

    // The folder is made when asked for (default), and refused when not.
    const fs::path nested = scratch / "a" / "b" / "c.json";
    CHECK(uf::WriteAtomic(nested, "{}").ok && slurp(nested) == "{}");
    uf::WriteOptions noDirs;
    noDirs.makeDirectories = false;
    const uf::WriteResult refused = uf::WriteAtomic(scratch / "x" / "y.json", "{}", noDirs);
    CHECK(!refused.ok && !refused.error.empty() && !fs::exists(scratch / "x"));

    // The hook sees a temp holding half the bytes, with the old file whole and the new one not yet there.
    const std::string payload(1000, 'p');
    put(target, "{\"old\":true}");
    std::uintmax_t seenSize = 0;
    std::string seenTarget;
    bool seenTemp = false;
    uf::WriteOptions spy;
    spy.afterFirstHalf = [&](const fs::path& temp) {
        seenTemp = uf::IsTempName(temp.filename().string()) && temp.parent_path() == target.parent_path();
        seenSize = sizeOf(temp);
        seenTarget = slurp(target);
    };
    CHECK(uf::WriteAtomic(target, payload, spy).ok);
    CHECK_MSG(seenTemp && seenSize == 500, "the temp has the first half (" + std::to_string(seenSize) + ")");
    CHECK_MSG(seenTarget == "{\"old\":true}", "and the target is still the old file");
    CHECK(slurp(target) == payload);
}

void testTheBackupIsTheFileThatWasReplacedAndOnlyWhenItWasWorthKeeping() {
    Scratch scratch("backup");
    const fs::path target = scratch / "settings.json";
    const fs::path bak = uf::BackupPath(target);
    CHECK(bak.filename() == "settings.json.bak");

    uf::WriteOptions keep;
    keep.keepBackup = true;
    uf::WriteResult first = uf::WriteAtomic(target, "{\"v\":1}", keep);
    CHECK_MSG(first.ok && !first.backedUp && !fs::exists(bak), "nothing to back up the first time");
    uf::WriteResult second = uf::WriteAtomic(target, "{\"v\":2}", keep);
    CHECK_MSG(second.ok && second.backedUp && slurp(bak) == "{\"v\":1}", "the replaced file is the backup");
    CHECK(uf::WriteAtomic(target, "{\"v\":3}", keep).backedUp && slurp(bak) == "{\"v\":2}" && slurp(target) == "{\"v\":3}");

    // A file that does not parse must not push a good backup out: the caller's predicate says what is worth keeping.
    put(target, "garbage");
    uf::WriteOptions picky = keep;
    picky.backupIf = [](const std::string& text) { return text.size() > 2 && text.front() == '{'; };
    const uf::WriteResult skipped = uf::WriteAtomic(target, "{\"v\":4}", picky);
    CHECK_MSG(skipped.ok && !skipped.backedUp && slurp(bak) == "{\"v\":2}", "the .bak is still the last good one");

    // With no predicate an empty file is not worth keeping either.
    put(target, "");
    CHECK(!uf::WriteAtomic(target, "{\"v\":5}", keep).backedUp && slurp(bak) == "{\"v\":2}");

    // A backup is never half written: it is made through a temp of its own, and a directory where the .bak should be is a warning, not a lost save.
    rm(bak);
    mkdirs(bak / "inside");
    const uf::WriteResult noBackup = uf::WriteAtomic(target, "{\"v\":6}", keep);
    CHECK_MSG(noBackup.ok && !noBackup.backedUp && !noBackup.warning.empty() && slurp(target) == "{\"v\":6}", noBackup.warning);
    rm(bak);
    CHECK_MSG(listing(scratch.dir) == std::vector<std::string>{"settings.json"}, joined(listing(scratch.dir)));
}

void testATempNameAnotherWriterOrAStaleFileHoldsIsSkippedNeverOverwritten() {
    CHECK(uf::IsTempName("settings.json.tmp-3f9a"));
    CHECK(!uf::IsTempName("settings.json") && !uf::IsTempName("settings.json.tmp") && !uf::IsTempName("settings.json.bak"));
    CHECK(!uf::IsTempName("settings.json.bad-1") && !uf::IsTempName("tmp-3f9a"));

    Scratch scratch("collide");
    const fs::path target = scratch / "settings.json";
    put(scratch / "settings.json.tmp-fixed", "somebody else's half");

    std::atomic<int> asked{0};
    uf::SetTempNameSource([&](int attempt) {
        ++asked;
        return attempt == 0 ? std::string("fixed") : "other" + std::to_string(attempt);
    });
    const uf::WriteResult result = uf::WriteAtomic(target, "{\"x\":1}");
    uf::SetTempNameSource(nullptr);
    CHECK_MSG(result.ok, result.error);
    CHECK_MSG(asked == 2, "the colliding name was asked for, then another (" + std::to_string(asked.load()) + ")");
    CHECK_MSG(slurp(scratch / "settings.json.tmp-fixed") == "somebody else's half", "the other writer's temp is untouched");
    CHECK(slurp(target) == "{\"x\":1}");
    CHECK_MSG(listing(scratch.dir) == (std::vector<std::string>{"settings.json", "settings.json.tmp-fixed"}), joined(listing(scratch.dir)));

    // A source that only ever names a taken file ends the write with a reason after a bounded number of tries, and the target stays.
    std::atomic<int> tries{0};
    uf::SetTempNameSource([&](int) { ++tries; return std::string("fixed"); });
    const uf::WriteResult stuck = uf::WriteAtomic(target, "{\"x\":2}");
    uf::SetTempNameSource(nullptr);
    CHECK_MSG(!stuck.ok && !stuck.error.empty(), "no temp could be made");
    CHECK_MSG(tries >= 2 && tries <= 32, "bounded tries (" + std::to_string(tries.load()) + ")");
    CHECK(slurp(target) == "{\"x\":1}" && slurp(scratch / "settings.json.tmp-fixed") == "somebody else's half");

    // Two temps made for one target are two files.
    std::string error;
    const fs::path a = uf::CreateTemp(target, &error);
    const fs::path b = uf::CreateTemp(target, &error);
    CHECK_MSG(!a.empty() && !b.empty() && a != b && fs::exists(a) && fs::exists(b), error);
    CHECK(uf::IsTempName(a.filename().string()) && a.parent_path() == scratch.dir);
}

void testEightThreadsWritingOneFileLeaveOneWholeVersionAndNoTemps() {
    Scratch scratch("threads");
    const fs::path target = scratch / "settings.json";
    // Each payload names its own length and is one repeated letter: a mix of two writers, or a half, cannot pass as one.
    auto payload = [](int writer, int round) {
        const size_t length = 20000 + static_cast<size_t>((writer * 131 + round * 17) % 4000);
        std::string text = "{" + std::to_string(length) + ":";
        text += std::string(length, static_cast<char>('a' + writer));
        text += "}";
        return text;
    };
    auto whole = [](const std::string& text) {
        const size_t colon = text.find(':');
        if (colon == std::string::npos || text.front() != '{' || text.back() != '}') return false;
        const size_t length = static_cast<size_t>(std::strtoull(text.c_str() + 1, nullptr, 10));
        if (text.size() != colon + 1 + length + 1) return false;
        for (size_t i = colon + 1; i + 1 < text.size(); ++i) {
            if (text[i] != text[colon + 1]) return false;
        }
        return true;
    };
    CHECK(uf::WriteAtomic(target, payload(0, 0)).ok);

    std::atomic<int> failedWrites{0};
    std::atomic<int> wholeReads{0};
    std::atomic<int> torn{0};
    std::atomic<bool> stop{false};
    std::thread reader([&] {
        while (!stop) {
            const uf::ReadResult read = uf::ReadWhole(target);
            if (read.ok()) {
                ++wholeReads;
                if (!whole(read.text)) ++torn;
            }
        }
    });
    std::vector<std::thread> writers;
    for (int w = 0; w < 8; ++w) {
        writers.emplace_back([&, w] {
            for (int round = 0; round < 25; ++round) {
                if (!uf::WriteAtomic(target, payload(w, round)).ok) ++failedWrites;
            }
        });
    }
    for (std::thread& t : writers) t.join();
    stop = true;
    reader.join();

    CHECK_MSG(failedWrites == 0, std::to_string(failedWrites.load()) + " of 200 writes failed");
    CHECK_MSG(torn == 0, std::to_string(torn.load()) + " reads were not one writer's whole document");
    CHECK_MSG(wholeReads > 0, "the reader read at least once");
    const uf::ReadResult last = uf::ReadWhole(target);
    CHECK_MSG(last.ok() && whole(last.text), "the file at the end is one whole version");
    CHECK_MSG(listing(scratch.dir) == std::vector<std::string>{"settings.json"}, joined(listing(scratch.dir)));
}

void testAFolderThatCannotBeWrittenIsAnErrorAndTheFileIsLeftAlone() {
#if defined(_WIN32)
    ::test::notChecked("a read-only folder: the POSIX mode bits are not what Windows refuses a write with");
#else
    Scratch scratch("readonly");
    const fs::path target = scratch / "settings.json";
    put(target, "{\"old\":1}");
    uf::WriteResult result;
    const bool ran = asSomeoneWithoutAccess(scratch.dir, 0555, [&] { result = uf::WriteAtomic(target, "{\"new\":2}"); });
    if (!ran) {
        ::test::notChecked("a read-only folder: this process can neither drop to nobody nor chmod");
        return;
    }
    CHECK_MSG(!result.ok && !result.error.empty(), "refused with a reason: " + result.error);
    CHECK_MSG(result.error.find("settings.json") != std::string::npos, "and the reason names the file");
    CHECK_MSG(slurp(target) == "{\"old\":1}", "the file is as it was");
    CHECK_MSG(listing(scratch.dir) == std::vector<std::string>{"settings.json"}, "no temp is left: " + joined(listing(scratch.dir)));
#endif
}

void testAFullDiskIsAnErrorAndTheFileIsLeftAlone() {
#if defined(_WIN32)
    ::test::notChecked("a full disk: RLIMIT_FSIZE is POSIX");
#else
    Scratch scratch("full");
    const fs::path target = scratch / "settings.json";
    put(target, "{\"old\":1}");

    // A limit on the size of any file this process writes is the same failure a full disk is to fwrite: the write is refused part way.
    struct rlimit saved {};
    if (::getrlimit(RLIMIT_FSIZE, &saved) != 0) {
        ::test::notChecked("a full disk: RLIMIT_FSIZE cannot be read");
        return;
    }
    void (*oldHandler)(int) = std::signal(SIGXFSZ, SIG_IGN);
    struct rlimit tight = saved;
    tight.rlim_cur = 4096;
    uf::WriteResult result;
    bool limited = ::setrlimit(RLIMIT_FSIZE, &tight) == 0;
    if (limited) {
        result = uf::WriteAtomic(target, std::string(200000, 'z'));
        ::setrlimit(RLIMIT_FSIZE, &saved);
    }
    std::signal(SIGXFSZ, oldHandler);
    if (!limited) {
        ::test::notChecked("a full disk: RLIMIT_FSIZE cannot be set");
        return;
    }
    CHECK_MSG(!result.ok && !result.error.empty(), "refused with a reason: " + result.error);
    CHECK_MSG(slurp(target) == "{\"old\":1}", "the file is as it was");
    CHECK_MSG(listing(scratch.dir) == std::vector<std::string>{"settings.json"}, "the half-written temp is removed: " + joined(listing(scratch.dir)));
#endif
}

void testADirectoryWhereTheFileShouldBeIsAnErrorAndCanBeMovedAside() {
    Scratch scratch("dir");
    const fs::path target = scratch / "settings.json";
    mkdirs(target / "inside");
    put(target / "inside" / "file", "x");

    const uf::WriteResult result = uf::WriteAtomic(target, "{}");
    CHECK_MSG(!result.ok && !result.error.empty(), "a write over a directory is refused: " + result.error);
    CHECK_MSG(fs::is_directory(target) && fs::exists(target / "inside" / "file"), "and the directory is as it was");
    CHECK_MSG(listing(scratch.dir) == std::vector<std::string>{"settings.json"}, "no temp left: " + joined(listing(scratch.dir)));
    CHECK(uf::ReadWhole(target).status == uf::ReadStatus::NotAFile);

    std::string error;
    const fs::path moved = uf::MoveAside(target, &error);
    CHECK_MSG(moved.filename() == "settings.json.bad-1" && fs::is_directory(moved), error + " " + moved.string());
    CHECK(!fs::exists(target));
    CHECK(uf::WriteAtomic(target, "{}").ok && slurp(target) == "{}");
}

void testALongNameIsWrittenThroughATempWithABoundedName() {
    Scratch scratch("long");
    size_t stem = 240;
#if defined(_WIN32)
    // A path on Windows is 259 characters at most (the engine asks for no long path support), so the name is what the folder leaves of that; 240 would make a path of about 310.
    const size_t folderLength = scratch.dir.native().size() + 1 + 5;   // the separator and ".json"
    stem = std::min<size_t>(stem, folderLength < 259 ? 259 - folderLength : 0);
    if (stem <= 100) {
        ::test::notChecked("a long name through a bounded temp: the temporary folder's own path leaves no room for a name longer than 100 characters");
        return;
    }
#endif
    const std::string name = std::string(stem, 'n') + ".json";
    const fs::path target = scratch / name;
    size_t tempNameLength = 0;
    uf::WriteOptions spy;
    spy.afterFirstHalf = [&](const fs::path& temp) { tempNameLength = temp.filename().string().size(); };
    const uf::WriteResult result = uf::WriteAtomic(target, "{\"long\":1}", spy);
    CHECK_MSG(result.ok, result.error);
    CHECK_MSG(tempNameLength > 0 && tempNameLength <= 100, "the temp's name is bounded, not the target's plus a suffix: " + std::to_string(tempNameLength));
    CHECK(uf::ReadWhole(target).ok() && uf::ReadWhole(target).text == "{\"long\":1}");
    CHECK_MSG(listing(scratch.dir) == std::vector<std::string>{name}, "only the target is left");

    // A name of multi-byte characters is cut on a character boundary, never inside one.
    std::string accented;
    for (int i = 0; i < 100; ++i) accented += "\xC3\xA9";
    const fs::path odd = scratch / (accented + ".json");
    std::string seen;
    uf::WriteOptions spy2;
    spy2.afterFirstHalf = [&](const fs::path& temp) { seen = temp.filename().string(); };
    CHECK_MSG(uf::WriteAtomic(odd, "{}", spy2).ok, "a long multi-byte name");
    const size_t at = seen.find(".tmp-");
    CHECK_MSG(at != std::string::npos && at % 2 == 0, "the cut falls between two characters: " + std::to_string(at));
}

// The temporary is made beside the file and its name is longer than a short file's, so near Windows' limit of 259 characters for a path the temporary was past it where the
// file was not, and the save failed with "could not make a temporary file". The folder here is 244 characters, the file 251 and its temporary at least 268. Elsewhere the
// lengths mean nothing to the system, and the case is the same code on the same names.
void testAShortNameDeepDownIsStillSavedThroughATemp() {
    Scratch scratch("deep");
    constexpr size_t kFolder = 244;
    fs::path folder = scratch.dir;
    while (folder.native().size() + 42 <= kFolder) folder /= std::string(40, 'd');
    if (folder.native().size() + 2 > kFolder) {
        ::test::notChecked("a save near the end of Windows' path limit: the temporary folder's own path is already too long for the case");
        return;
    }
    folder /= std::string(kFolder - folder.native().size() - 1, 'd');
    mkdirs(folder);
    const fs::path target = folder / "s.json";
    CHECK_MSG(fs::is_directory(folder) && target.native().size() == kFolder + 7, "the folder was made: " + std::to_string(target.native().size()));

    fs::path temp;
    uf::WriteOptions spy;
    spy.afterFirstHalf = [&](const fs::path& made) { temp = made; };
    spy.keepBackup = true;
    const uf::WriteResult first = uf::WriteAtomic(target, "{\"n\":1}", spy);
    CHECK_MSG(first.ok, first.error);
    CHECK_MSG(temp.native().size() > 259, "the case is about a temporary past the limit: " + std::to_string(temp.native().size()));
    const uf::WriteResult second = uf::WriteAtomic(target, "{\"n\":2}", spy);
    CHECK_MSG(second.ok && second.backedUp && second.warning.empty(), second.error + second.warning);
    CHECK(uf::ReadWhole(target).text == "{\"n\":2}" && uf::ReadWhole(uf::BackupPath(target)).text == "{\"n\":1}");
    CHECK_MSG(listing(folder) == (std::vector<std::string>{"s.json", "s.json.bak"}), "no temporary is left: " + joined(listing(folder)));

    // The editor's writer makes its temporary the same way. Where it cannot it writes in place, so that a temporary was made is asked for by itself.
    std::string error;
    const fs::path left = uf::CreateTemp(target, &error);
    CHECK_MSG(!left.empty(), error);
    AtomicFile file(folder / "a.json");
    file.Stream() << "{}";
    CHECK(file.Commit() && slurp(folder / "a.json") == "{}");

    // And a temporary a killed save left there is found and removed by the sweep.
    std::error_code ec;
    fs::last_write_time(left, fs::file_time_type::clock::now() - std::chrono::hours(48), ec);
    CHECK_MSG(!ec, ec.message());
    CHECK_MSG(uf::SweepStaleTemps(target, 24 * 60 * 60) == 1, "the stale temporary is swept");
    CHECK_MSG(listing(folder) == (std::vector<std::string>{"a.json", "s.json", "s.json.bak"}), joined(listing(folder)));

#if defined(_WIN32)
    // The file's own name is not helped: past the limit it is refused with a sentence, and nothing is left behind.
    const fs::path tooLong = folder / std::string(20, 'x');
    const uf::WriteResult refused = uf::WriteAtomic(tooLong, "{}");
    CHECK_MSG(!refused.ok && refused.error.find("could not replace") != std::string::npos, refused.error);
    CHECK_MSG(listing(folder) == (std::vector<std::string>{"a.json", "s.json", "s.json.bak"}), "and leaves nothing: " + joined(listing(folder)));
#endif
}

void testAReadSaysWhichOfSixThingsItFound() {
    Scratch scratch("read");
    const fs::path target = scratch / "settings.json";

    CHECK(uf::ReadWhole(target).status == uf::ReadStatus::Missing);
    put(target, "{\"a\":1}");
    uf::ReadResult read = uf::ReadWhole(target);
    CHECK(read.ok() && read.text == "{\"a\":1}" && read.error.empty());

    uf::ReadOptions small;
    small.maxBytes = 4;
    read = uf::ReadWhole(target, small);
    CHECK_MSG(read.status == uf::ReadStatus::TooLarge && read.text.empty() && !read.error.empty(), read.error);

    mkdirs(scratch / "folder");
    CHECK(uf::ReadWhole(scratch / "folder").status == uf::ReadStatus::NotAFile);

    // A file replaced during the read is read again, and the answer is the new one, whole.
    int attempts = 0;
    uf::ReadOptions swapping;
    swapping.retryDelayMs = 1;
    swapping.afterRead = [&](int attempt) {
        attempts = attempt + 1;
        if (attempt == 0) uf::WriteAtomic(target, "{\"b\":2,\"padding\":\"longer than the first\"}");
    };
    read = uf::ReadWhole(target, swapping);
    CHECK_MSG(read.ok() && read.text == "{\"b\":2,\"padding\":\"longer than the first\"}", "read: " + read.text + " " + read.error);
    CHECK_MSG(attempts == 2, "one retry (" + std::to_string(attempts) + " attempts)");

    // A file that never settles is Unstable, never a half: the answer after the last attempt.
    int rounds = 0;
    uf::ReadOptions churning;
    churning.attempts = 3;
    churning.retryDelayMs = 1;
    churning.afterRead = [&](int) {
        ++rounds;
        uf::WriteAtomic(target, "{\"round\":" + std::to_string(rounds) + std::string(static_cast<size_t>(rounds), ' ') + "}");
    };
    read = uf::ReadWhole(target, churning);
    CHECK_MSG(read.status == uf::ReadStatus::Unstable && read.text.empty() && !read.error.empty(), read.error);
    CHECK_MSG(rounds == 3, "three attempts, no more (" + std::to_string(rounds) + ")");

#if !defined(_WIN32)
    put(target, "{\"secret\":1}");
    uf::ReadResult denied;
    const bool ran = asSomeoneWithoutAccess(target, 0000, [&] { denied = uf::ReadWhole(target); });
    if (ran) {
        CHECK_MSG(denied.status == uf::ReadStatus::Unreadable && !denied.error.empty(), "unreadable: " + denied.error);
    } else {
        ::test::notChecked("an unreadable file: this process can neither drop to nobody nor chmod");
    }
#endif
}

void testRecoveryTakesThePrimaryThenTheBackupAndMovesAsideWhatItRefused() {
    Scratch scratch("recover");
    const fs::path target = scratch / "settings.json";
    const fs::path bak = uf::BackupPath(target);

    // Nothing: None, and not a note, and no backup read.
    uf::RecoverResult none = uf::ReadRecovering(target, accepts);
    CHECK(none.source == uf::RecoverSource::None && none.primary == uf::ReadStatus::Missing && none.note.empty());
    put(bak, "{\"from\":\"backup\"}");
    none = uf::ReadRecovering(target, accepts);
    CHECK_MSG(none.source == uf::RecoverSource::None, "a deleted file is a reset: the old backup is not handed back");

    put(target, "{\"from\":\"primary\"}");
    uf::RecoverResult good = uf::ReadRecovering(target, accepts);
    CHECK(good.source == uf::RecoverSource::Primary && good.text == "{\"from\":\"primary\"}" && good.note.empty() && good.movedTo.empty());

    // A file cut short, an empty one and one of zero bytes of the right length each go aside and the backup answers.
    const std::string bad[] = {"{\"from\":\"prim", "", std::string(40, '\0'), "<<<<<<< merge conflict", "\xEF\xBB\xBF"};
    int generation = 0;
    for (const std::string& text : bad) {
        ++generation;
        put(target, text);
        const uf::RecoverResult recovered = uf::ReadRecovering(target, accepts);
        CHECK_MSG(recovered.source == uf::RecoverSource::Backup && recovered.text == "{\"from\":\"backup\"}", "case " + std::to_string(generation));
        CHECK_MSG(!recovered.note.empty() && recovered.movedTo.filename() == "settings.json.bad-" + std::to_string(generation), recovered.movedTo.string());
        CHECK_MSG(!fs::exists(target) && slurp(recovered.movedTo) == text, "the refused file is kept as it was, where the next save will not overwrite it");
    }

    // Both bad: nothing, and the backup is left where it is.
    put(target, "garbage");
    put(bak, "also garbage");
    const uf::RecoverResult neither = uf::ReadRecovering(target, accepts);
    CHECK_MSG(neither.source == uf::RecoverSource::None && !neither.note.empty() && slurp(bak) == "also garbage", neither.note);
    CHECK(!fs::exists(target));

    // A directory where the file should be is moved aside whole.
    mkdirs(target / "inside");
    put(bak, "{\"from\":\"backup\"}");
    const uf::RecoverResult dir = uf::ReadRecovering(target, accepts);
    CHECK_MSG(dir.source == uf::RecoverSource::Backup && dir.primary == uf::ReadStatus::NotAFile && fs::is_directory(dir.movedTo), dir.note);

#if !defined(_WIN32)
    // A primary this process may not read is the machine's trouble and not damage in the file: it is NOT moved aside (a later run, as the right user, reads
    // it), and the backup answers meanwhile. (The mutant that moved it aside survived every other check: S20's mutation pass, M10.)
    {
        Scratch denied("denied");
        const fs::path file = denied / "settings.json";
        put(file, "{\"from\":\"primary\"}");
        put(uf::BackupPath(file), "{\"from\":\"backup\"}");
        uf::RecoverResult unreadable;
        // The folder is open to everybody, so that the one who cannot read the file COULD move it aside: a refusal to move it would otherwise hide a layer that tried.
        std::error_code modeError;
        fs::permissions(denied.dir, fs::perms::all, modeError);
        const bool ran = asSomeoneWithoutAccess(file, 0000, [&] { unreadable = uf::ReadRecovering(file, accepts); });
        if (ran) {
            CHECK_MSG(unreadable.primary == uf::ReadStatus::Unreadable, "the primary is unreadable, not missing or damaged: " + unreadable.note);
            CHECK_MSG(unreadable.source == uf::RecoverSource::Backup && unreadable.text == "{\"from\":\"backup\"}", "the backup answers: " + unreadable.note);
            CHECK_MSG(unreadable.movedTo.empty(), "nothing was moved aside: " + unreadable.movedTo.string());
            CHECK_MSG(slurp(file) == "{\"from\":\"primary\"}" && listing(denied.dir).size() == 2, "the primary is where it was, as it was: " + joined(listing(denied.dir)));
        } else {
            ::test::notChecked("an unreadable primary: this process can neither drop to nobody nor chmod");
        }
    }
#endif

    // Aside is bounded: sixteen are kept and the 17th replaces the oldest.
    Scratch many("aside");
    const fs::path file = many / "f.json";
    for (int i = 1; i <= 20; ++i) {
        put(file, "bad " + std::to_string(i));
        std::string error;
        const fs::path moved = uf::MoveAside(file, &error);
        CHECK_MSG(!moved.empty(), error);
        // Distinct modification times for "the oldest" to mean something even on a coarse clock.
        std::error_code ec;
        fs::last_write_time(moved, fs::file_time_type::clock::now() - std::chrono::hours(100 - i), ec);
    }
    const std::vector<std::string> kept = listing(many.dir);
    CHECK_MSG(kept.size() == 16, "sixteen kept: " + joined(kept));
    CHECK_MSG(std::find(kept.begin(), kept.end(), "f.json.bad-1") != kept.end() && std::find(kept.begin(), kept.end(), "f.json.bad-16") != kept.end(), joined(kept));
    // 20 moves: 1..16 filled, then the oldest (bad-1, 'bad 1') was replaced by 'bad 17', and so on.
    CHECK_MSG(slurp(many / "f.json.bad-1") == "bad 17" && slurp(many / "f.json.bad-4") == "bad 20" && slurp(many / "f.json.bad-5") == "bad 5", "oldest replaced first");
}

void testAWriteKilledHalfWayLeavesTheOldFileAndALaterWriteSucceeds() {
#if defined(_WIN32)
    ::test::notChecked("a writer killed half way: fork and SIGKILL are POSIX (TerminateProcess is in the handoff)");
#else
    Scratch scratch("killed");
    const fs::path target = scratch / "settings.json";
    put(target, "{\"old\":true}");

    const pid_t child = ::fork();
    if (child == 0) {
        uf::WriteOptions kill;
        kill.afterFirstHalf = [](const fs::path&) { ::raise(SIGKILL); };
        uf::WriteAtomic(target, std::string(100000, 'k'), kill);
        ::_exit(3); // not reached when the kill works
    }
    CHECK(child > 0);
    int status = 0;
    ::waitpid(child, &status, 0);
    CHECK_MSG(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL, "the child was killed in the hook");

    CHECK_MSG(slurp(target) == "{\"old\":true}", "the old file reads whole");
    const uf::ReadResult read = uf::ReadWhole(target);
    CHECK(read.ok() && read.text == "{\"old\":true}");
    std::vector<std::string> left = listing(scratch.dir);
    CHECK_MSG(left.size() == 2 && uf::IsTempName(left[1]), "the temp it died with is there: " + joined(left));
    const fs::path stale = scratch / (left.size() == 2 ? left[1] : std::string("no-temp-was-left"));
    CHECK_MSG(sizeOf(stale) == 50000, "holding half");

    // The next write works; the temp is recent, so it is left (it may be another process's).
    CHECK(uf::WriteAtomic(target, "{\"new\":true}").ok && slurp(target) == "{\"new\":true}");
    CHECK_MSG(fs::exists(stale), "a recent temp is not swept");

    // Backdated a couple of days, the next write sweeps it - and only it: another file's temp stays.
    put(scratch / "other.json.tmp-1", "x");
    std::error_code ec;
    fs::last_write_time(stale, fs::file_time_type::clock::now() - std::chrono::hours(48), ec);
    fs::last_write_time(scratch / "other.json.tmp-1", fs::file_time_type::clock::now() - std::chrono::hours(48), ec);
    CHECK(uf::WriteAtomic(target, "{\"newer\":true}").ok);
    CHECK_MSG(!fs::exists(stale), "the stale temp is gone");
    CHECK_MSG(fs::exists(scratch / "other.json.tmp-1"), "another file's temp is not this write's to remove");
    uf::WriteOptions never;
    never.staleAfterSeconds = 0;
    put(scratch / "settings.json.tmp-old", "x");
    fs::last_write_time(scratch / "settings.json.tmp-old", fs::file_time_type::clock::now() - std::chrono::hours(48), ec);
    CHECK(uf::WriteAtomic(target, "{}", never).ok && fs::exists(scratch / "settings.json.tmp-old"));
#endif
}

void testAWriteSyncsTheFileAndTheFolderAndAnExistingFilesModeSurvives() {
    Scratch scratch("sync");
    const fs::path target = scratch / "settings.json";
    const std::uint64_t before = uf::SyncCalls();
    CHECK(uf::WriteAtomic(target, "{}").ok);
    const std::uint64_t after = uf::SyncCalls();
    CHECK_MSG(after >= before + 2, "the temp and the folder were synced: " + std::to_string(after - before));

    uf::WriteOptions quick;
    quick.sync = false;
    CHECK(uf::WriteAtomic(target, "{}", quick).ok);
    CHECK_MSG(uf::SyncCalls() == after, "and none when it was told not to");

    std::string why;
    CHECK_MSG(uf::SyncFile(target, &why), why);
    CHECK_MSG(uf::SyncFolder(scratch.dir, &why), why);
    CHECK(!uf::SyncFile(scratch / "not there", &why) && !why.empty());

#if !defined(_WIN32)
    ::chmod(target.c_str(), 0640);
    CHECK(uf::WriteAtomic(target, "{\"again\":1}").ok);
    struct stat info {};
    CHECK(::stat(target.c_str(), &info) == 0);
    CHECK_MSG((info.st_mode & 0777) == 0640, "a file made group readable stays so: " + std::to_string(info.st_mode & 0777));
#endif
}


// --- What the review of S20 found: a lock that clears, a size that is bounded, an order that means what it says, a sweep that reaches the editor's files --------------------

void testAnOpenThatFailsForAMomentIsRetriedAndOneThatFailsForGoodIsNotHidden() {
    Scratch scratch("transient");
    const fs::path target = scratch / "settings.json";
    put(target, "{\"gen\":2}");
    put(uf::BackupPath(target), "{\"gen\":1}");

    // A scanner or an indexer holding the file answers the open with a sharing violation (EACCES from the C runtime) for a few milliseconds. The read waits and tries again; it does
    // not take the answer for the file's, read the older generation and let the next save replace the newer one with it.
    for (const int code : {EACCES, EBUSY, EAGAIN}) {
        int calls = 0;
        uf::ReadOptions lock;
        lock.retryDelayMs = 1;
        lock.openFault = [&](int attempt) { ++calls; return attempt < 2 ? code : 0; };
        const uf::ReadResult read = uf::ReadWhole(target, lock);
        CHECK_MSG(read.ok() && read.text == "{\"gen\":2}", "errno " + std::to_string(code) + ": " + read.error);
        CHECK_MSG(calls == 3, "errno " + std::to_string(code) + ": two refusals and the open that worked (" + std::to_string(calls) + " calls)");
    }

    // Recovery takes the PRIMARY when the lock clears, and moves nothing aside.
    {
        uf::ReadOptions lock;
        lock.retryDelayMs = 1;
        lock.openFault = [](int attempt) { return attempt == 0 ? EACCES : 0; };
        const uf::RecoverResult recovered = uf::ReadRecovering(target, accepts, lock);
        CHECK_MSG(recovered.source == uf::RecoverSource::Primary && recovered.text == "{\"gen\":2}", "the newer generation: " + recovered.note);
        CHECK_MSG(recovered.movedTo.empty() && listing(scratch.dir).size() == 2, "and nothing moved: " + joined(listing(scratch.dir)));
    }

    // A refusal that does not clear is Unreadable after the last attempt (and not before it), not moved aside, and the backup answers: what the permission leg of M10 holds.
    {
        int calls = 0;
        uf::ReadOptions locked;
        locked.attempts = 4;
        locked.retryDelayMs = 1;
        locked.openFault = [&](int) { ++calls; return EACCES; };
        const uf::ReadResult read = uf::ReadWhole(target, locked);
        CHECK_MSG(read.status == uf::ReadStatus::Unreadable && !read.error.empty() && read.text.empty(), read.error);
        CHECK_MSG(calls == 4, "every attempt was made (" + std::to_string(calls) + ")");
    }
    // An error that is not a lock is final at once: another open would say the same.
    {
        int calls = 0;
        uf::ReadOptions broken;
        broken.retryDelayMs = 1;
        broken.openFault = [&](int) { ++calls; return EIO; };
        const uf::ReadResult read = uf::ReadWhole(target, broken);
        CHECK_MSG(read.status == uf::ReadStatus::Unreadable && calls == 1, "EIO is answered once (" + std::to_string(calls) + " calls): " + read.error);
    }
    // A file that vanished between the look and the open still reads Unstable when it never comes back, and Ok when it does.
    {
        int calls = 0;
        uf::ReadOptions vanishing;
        vanishing.retryDelayMs = 1;
        vanishing.openFault = [&](int attempt) { ++calls; return attempt == 0 ? ENOENT : 0; };
        CHECK_MSG(uf::ReadWhole(target, vanishing).ok() && calls == 2, "a vanished file is looked for again");
    }
}

void testAFileTooLargeToReadIsNeverMovedCutOrReplaced() {
    // The policy the slot store took in its review (S20 finding 14) holds for the settings' recovery too: a file over a LIMIT is not damaged. It is not moved, not cut and not replaced, and the .bak is
    // read in its place. (It used to be moved aside and cut to the limit, which left a truncated copy of a file that may be all that a player or a support person has to look at.)
    Scratch scratch("toolarge");
    const fs::path target = scratch / "settings.json";
    const std::string big = "{\"pad\":\"" + std::string(100000, 'x') + "\"}";
    put(uf::BackupPath(target), "{\"gen\":1}");
    put(target, big);

    uf::ReadOptions small;
    small.maxBytes = 4096;
    // Every start of a game reads it again: nothing may pile up, and nothing of the file may change, however often that is.
    for (int start = 1; start <= 20; ++start) {
        const uf::RecoverResult recovered = uf::ReadRecovering(target, accepts, small);
        CHECK_MSG(recovered.primary == uf::ReadStatus::TooLarge && recovered.source == uf::RecoverSource::Backup && recovered.text == "{\"gen\":1}", "start " + std::to_string(start) + ": " + recovered.note);
        CHECK_MSG(recovered.movedTo.empty(), "start " + std::to_string(start) + ": nothing was moved: " + recovered.movedTo.string());
        CHECK_MSG(sizeOf(target) == big.size() && slurp(target) == big, "start " + std::to_string(start) + ": the file is where it was, byte for byte");
        CHECK_MSG(listing(scratch.dir).size() == 2, "start " + std::to_string(start) + ": and nothing beside it: " + joined(listing(scratch.dir)));
        CHECK_MSG(recovered.note.find("left where it is") != std::string::npos && recovered.note.find("settings.json.bak") != std::string::npos, "and the note says so: " + recovered.note);
    }

    // With no .bak there is nothing to read and still nothing is done to the file.
    fs::remove(uf::BackupPath(target));
    const uf::RecoverResult alone = uf::ReadRecovering(target, accepts, small);
    CHECK_MSG(alone.source == uf::RecoverSource::None && alone.movedTo.empty() && slurp(target) == big && listing(scratch.dir).size() == 1,
              "no .bak: None, and the file untouched: " + alone.note);
    CHECK_MSG(alone.note.find("left where it is") != std::string::npos && alone.note.find("there is no settings.json.bak") != std::string::npos, "the note says both: " + alone.note);

    // MoveAside itself keeps what it is asked to move whole (a file that was refused for another reason is all the evidence there is).
    put(scratch / "other.json", std::string(10000, 'y'));
    const fs::path whole = uf::MoveAside(scratch / "other.json");
    CHECK_MSG(sizeOf(whole) == 10000, "a plain move is a rename: " + std::to_string(sizeOf(whole)));
}

void testTheCopyThatIsReplacedWhenAllSixteenAreTakenIsTheOneMovedAsideFirst() {
    // "The oldest" is by when a file was moved aside, not by the modification time of its contents, which a rename keeps: a file whose content was last written a year ago and
    // that was moved aside a second ago is the NEWEST evidence, and replacing it first throws away what the layer exists to keep.
    Scratch scratch("rotation");
    const fs::path file = scratch / "f.json";
    for (int i = 1; i <= 17; ++i) {
        put(file, "bad " + std::to_string(i));
        std::error_code ec;
        // Contents last written longer ago the later they are moved aside: content time and move order disagree.
        fs::last_write_time(file, fs::file_time_type::clock::now() - std::chrono::hours(24 * i), ec);
        std::string error;
        CHECK_MSG(!uf::MoveAside(file, &error).empty(), error);
    }
    CHECK_MSG(slurp(scratch / "f.json.bad-1") == "bad 17", "the first moved aside was replaced: " + slurp(scratch / "f.json.bad-1"));
    CHECK_MSG(slurp(scratch / "f.json.bad-16") == "bad 16", "and the last of the sixteen, with the oldest contents, was kept: " + slurp(scratch / "f.json.bad-16"));
}

void testACopyAsideTakesTheSameNamesAndLeavesTheFileWhereItWas() {
    // S20's review pass: a reader that replaces a refused file with a good one in a single rename keeps the refused one by COPYING it, because a MoveAside leaves the name empty until
    // the put-back and a kill in between left no file at all.
    Scratch scratch("copyaside");
    const fs::path file = scratch / "f.json";
    put(file, "refused");
    std::string error;
    const fs::path first = uf::CopyAside(file, &error);
    CHECK_MSG(first.filename() == "f.json.bad-1" && slurp(first) == "refused" && slurp(file) == "refused", "a copy at the first free name, and the original is where it was: " + error);
    const fs::path second = uf::CopyAside(file, &error);
    CHECK_MSG(second.filename() == "f.json.bad-2" && slurp(second) == "refused", "the next copy takes the next name: " + error);
    const fs::path moved = uf::MoveAside(file, &error);
    CHECK_MSG(moved.filename() == "f.json.bad-3" && !fs::exists(file), "and a MoveAside after them takes the third, so the two share one numbering: " + error);

    CHECK_MSG(uf::CopyAside(file, &error).empty() && !error.empty(), "a file that is not there is refused with a sentence: " + error);
    const fs::path folder = scratch / "d.json";
    fs::create_directories(folder / "inside");
    error.clear();
    CHECK_MSG(uf::CopyAside(folder, &error).empty() && error.find("folder") != std::string::npos && fs::is_directory(folder), "a folder is refused: MoveAside is what moves one: " + error);

    // All sixteen taken: the one made first is replaced, as MoveAside does, and the copy is stamped with when it was made.
    const fs::path crowded = scratch / "c.json";
    for (int i = 1; i <= 17; ++i) {
        put(crowded, "copy " + std::to_string(i));
        std::error_code ec;
        fs::last_write_time(crowded, fs::file_time_type::clock::now() - std::chrono::hours(24 * i), ec);
        CHECK_MSG(!uf::CopyAside(crowded, &error).empty(), error);
    }
    CHECK_MSG(slurp(scratch / "c.json.bad-1") == "copy 17" && slurp(scratch / "c.json.bad-16") == "copy 16" && slurp(crowded) == "copy 17", "the seventeenth copy replaced the first: " + slurp(scratch / "c.json.bad-1"));
}

// Windows refuses to rename over a file while another handle holds it without FILE_SHARE_DELETE, which is every ordinary reader: an indexer, a virus
// scanner, a sync client, an editor, this engine's own loader. The player's files waited that moment out (WriteAtomic); the files a person authors did
// not, so a scene save failed on it. On POSIX a rename over an open file succeeds at once, so this holds there either way.
void testAnAtomicFileReplacesATargetSomebodyHasOpenForAMoment() {
    Scratch scratch("held");
    const fs::path target = scratch / "level.scene";
    put(target, "old");
    std::atomic<bool> holding{false};
    std::thread holder([&] {
        std::ifstream reader(target, std::ios::binary);
        holding = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
    });
    while (!holding) std::this_thread::yield();
    AtomicFile file(target, /*binary*/ true);
    CHECK(file.IsOpen());
    file.Stream() << "new";
    const bool committed = file.Commit();
    holder.join();
    CHECK_MSG(committed, "a reader that holds the target for 60 ms does not fail the save");
    CHECK_MSG(slurp(target) == "new", "and the save is there: " + slurp(target));
    CHECK_MSG(listing(scratch.dir) == std::vector<std::string>{"level.scene"}, joined(listing(scratch.dir)));
}

void testAStaleTempIsSweptWhetherItsClockWasRightOrNot() {
    Scratch scratch("sweep");
    const fs::path target = scratch / "settings.json";
    const auto now = fs::file_time_type::clock::now();
    std::error_code ec;
    put(scratch / "settings.json.tmp-past", "x");
    put(scratch / "settings.json.tmp-future", "x");
    put(scratch / "settings.json.tmp-skew", "x");
    fs::last_write_time(scratch / "settings.json.tmp-past", now - std::chrono::hours(72), ec);
    fs::last_write_time(scratch / "settings.json.tmp-future", now + std::chrono::hours(72), ec);
    fs::last_write_time(scratch / "settings.json.tmp-skew", now + std::chrono::minutes(5), ec);
    CHECK(uf::WriteAtomic(target, "{}").ok);
    CHECK_MSG(!fs::exists(scratch / "settings.json.tmp-past"), "a temp from three days ago is gone");
    CHECK_MSG(!fs::exists(scratch / "settings.json.tmp-future"), "and one dated three days AHEAD (a clock that was wrong when it was made) is gone too");
    CHECK_MSG(fs::exists(scratch / "settings.json.tmp-skew"), "five minutes ahead is a little skew, and may be another process's: left");

    std::string warning;
    CHECK_MSG(uf::SweepStaleTemps(target, 3600, &warning) == 0 && fs::exists(scratch / "settings.json.tmp-skew"), "the function counts what it removed: none");
    fs::last_write_time(scratch / "settings.json.tmp-skew", now - std::chrono::hours(2), ec);
    CHECK_MSG(uf::SweepStaleTemps(target, 3600, &warning) == 1 && !fs::exists(scratch / "settings.json.tmp-skew") && warning.empty(), "and one: " + warning);
}

void testAnEditorsFileLeavesNoStaleTempBehindItEither() {
    // AtomicFile moved from one fixed "<file>.tmp", which the next save overwrote, to a temp of its own name: one more file per killed save, for ever, unless something sweeps.
    Scratch scratch("atomicsweep");
    const fs::path scene = scratch / "level.scene";
    const auto old = fs::file_time_type::clock::now() - std::chrono::hours(240);
    std::error_code ec;
    put(scratch / "level.scene.tmp-deadbeef0001", "half");
    put(scratch / "other.scene.tmp-deadbeef0002", "half");
    fs::last_write_time(scratch / "level.scene.tmp-deadbeef0001", old, ec);
    fs::last_write_time(scratch / "other.scene.tmp-deadbeef0002", old, ec);
    {
        AtomicFile file(scene.string());
        CHECK(file.IsOpen());
        file.Stream() << "{}";
        CHECK(file.Commit());
    }
    CHECK_MSG(!fs::exists(scratch / "level.scene.tmp-deadbeef0001"), "the file's own stale temp is swept by its next good save");
    CHECK_MSG(fs::exists(scratch / "other.scene.tmp-deadbeef0002"), "another file's is not its to remove");
    CHECK_MSG(slurp(scene) == "{}", "and the save is the save");

    // Once per file per run: a second save does not list the folder again (a kill between the two leaves a temp the third run's save takes).
    put(scratch / "level.scene.tmp-deadbeef0003", "half");
    fs::last_write_time(scratch / "level.scene.tmp-deadbeef0003", old, ec);
    {
        AtomicFile file(scene.string());
        file.Stream() << "{\"again\":1}";
        CHECK(file.Commit());
    }
    CHECK_MSG(fs::exists(scratch / "level.scene.tmp-deadbeef0003"), "the folder is listed once per file per run, not on every save");

    // A caller that writes thousands of files into one folder says no, and the folder is not listed at all.
    const fs::path meta = scratch / "texture.png.meta";
    put(scratch / "texture.png.meta.tmp-deadbeef0004", "half");
    fs::last_write_time(scratch / "texture.png.meta.tmp-deadbeef0004", old, ec);
    {
        AtomicFile file(meta.string(), /*binary*/ true, /*sweepStaleTemps*/ false);
        file.Stream() << "{}";
        CHECK(file.Commit());
    }
    CHECK_MSG(fs::exists(scratch / "texture.png.meta.tmp-deadbeef0004"), "the opt-out leaves the folder alone");
}

// --- Where it goes, and which names a game may give a file (S20) --------------------------------------------------------

// The override is process-global: a case that sets it puts it back.
struct OverrideGuard {
    ~OverrideGuard() {
        SetUserDataRoot({});
#if !defined(_WIN32)
        ::unsetenv("SUPERSONIC_USER_DATA");
#endif
    }
};

void testTheGuardAcceptsOnlyANameThatIsSafeToJoinToThePlayersFolder() {
    const char* accepted[] = {"settings.json", "controls.inputmap", "saves/slot1.sav", "a/b/c/d.txt", "My Settings.json", "profile-2_v3.dat",
                              "x", "a.b.c", "slot.1", "saves/autosave"};
    for (const char* name : accepted) {
        std::string why;
        CHECK_MSG(IsSafeUserRelativePath(name, &why), std::string("accepted: ") + name + " (" + why + ")");
    }
    // Each refusal is one rule, and says which: a game that is told "no" has to be able to read why.
    struct Refused { std::string name; const char* word; };
    const Refused refused[] = {
        {"", "empty"},
        {"/etc/passwd", "empty"},
        {"a//b", "empty"},
        {"a/", "empty"},
        {"..", "dot"},
        {"../x", "dot"},
        {"a/../b", "dot"},
        {".", "dot"},
        {".hidden", "dot"},
        {"a/.b", "dot"},
        {"ends.", "dot"},
        {"ends ", "space"},
        {" starts", "space"},
        {"back\\slash", "character"},
        {"C:x", "character"},
        {"a:b", "character"},
        {"tab\tname", "character"},
        {"naïve.json", "character"},
        {"star*.json", "character"},
        {"CON", "device"},
        {"con.txt", "device"},
        {"a/NUL", "device"},
        {"aux", "device"},
        {"COM1.json", "device"},
        {"lpt9", "device"},
        {"settings.json.bak", "reserved"},
        {"settings.json.bad-1", "reserved"},
        {"settings.json.tmp-ab12", "reserved"},
        // What the review found past the first table: Windows ignores the spaces after a device's name, knows COM0 and LPT0, and its file systems (and macOS's default) do not
        // tell .BAK from .bak, so a name that differs from the layer's own only in case is the same file there.
        {"con .txt", "device"},
        {"nul  .json", "device"},
        {"Aux ", "space"},
        {"COM0", "device"},
        {"lpt0.log", "device"},
        {"settings.json.BAK", "reserved"},
        {"settings.json.Bak", "reserved"},
        {"a.Bad-1", "reserved"},
        {"a.json.BAD-16", "reserved"},
        {"a.json.TMP-abc", "reserved"},
        {"saves/slot.json.Tmp-3F9A", "reserved"},
        {"a/b/c/d/e/f/g/h/i.json", "deep"},
        {std::string(101, 'n'), "long"},
        {std::string("a\0b", 3), "character"},
    };
    for (const Refused& item : refused) {
        std::string why;
        CHECK_MSG(!IsSafeUserRelativePath(item.name, &why), "refused: '" + item.name + "'");
        CHECK_MSG(why.find(item.word) != std::string::npos, "'" + item.name + "' says why in the rule's own word '" + item.word + "': " + why);
    }
    // The boundary: 100 characters is a name, 101 is not; eight parts, not nine.
    CHECK(IsSafeUserRelativePath(std::string(100, 'n')));
    CHECK(IsSafeUserRelativePath("a/b/c/d/e/f/g/h"));
    // Windows devices are named whatever the case, and "console" is not one.
    CHECK(!IsSafeUserRelativePath("Com3") && !IsSafeUserRelativePath("nUl.txt"));
    CHECK(IsSafeUserRelativePath("console.json") && IsSafeUserRelativePath("com10") && IsSafeUserRelativePath("com") && IsSafeUserRelativePath("lpt"));
    // And what is near a rule without being it stays accepted: a space INSIDE the base is a name, ".bak" in the middle is a name, a ".tmp-" with nothing after it is a name.
    CHECK(IsSafeUserRelativePath("con x.txt") && IsSafeUserRelativePath("a.bak.json") && IsSafeUserRelativePath("a.tmp-") && IsSafeUserRelativePath("a.bad-x") && IsSafeUserRelativePath("com5x"));
}

void testAFileNameIsJoinedToTheGamesFolderAndNothingElseIsMade() {
    OverrideGuard guard;
    const std::filesystem::path root = std::filesystem::temp_directory_path() / ("ss_userroot_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    SetUserDataRoot(root);

    std::string why;
    const std::filesystem::path file = UserDataFile("Supersonic Test Suite", "saves/slot1.sav", &why);
    CHECK_MSG(file == root / "Supersonic Test Suite" / "saves" / "slot1.sav", why + " " + file.string());
    CHECK_MSG(std::filesystem::is_directory(root / "Supersonic Test Suite", ec), "the game's folder is made");
    CHECK_MSG(!std::filesystem::exists(root / "Supersonic Test Suite" / "saves", ec), "and nothing below it: the writer makes that");

    why.clear();
    CHECK_MSG(UserDataFile("Supersonic Test Suite", "../escape.json", &why).empty() && !why.empty(), "an unsafe name is refused with a reason: " + why);
    why.clear();
    CHECK_MSG(UserDataFile("...", "settings.json", &why).empty() && !why.empty(), "a game with no usable name has no folder: " + why);

    std::filesystem::remove_all(root, ec);
}

void testTheOverrideReplacesThePlatformRootAndTheGamesFolderStillFollows() {
    OverrideGuard guard;
    const std::filesystem::path root = std::filesystem::temp_directory_path() / ("ss_userroot2_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    std::filesystem::create_directories(root, ec);

    const std::filesystem::path platformDirectory = UserDataDirectory("Supersonic Override Test");
    SetUserDataRoot(root);
    CHECK(UserDataRoot() == root);
    const std::filesystem::path overridden = UserDataDirectory("Supersonic Override Test");
    CHECK_MSG(overridden == root / "Supersonic Override Test", "the root is replaced and the game's name still follows: " + overridden.string());
    CHECK_MSG(std::filesystem::is_directory(overridden, ec), "and the folder is made");
    CHECK_MSG(overridden != platformDirectory || platformDirectory.empty(), "it is not the platform's");
    CHECK_MSG(UserDataDirectory("Other Game") == root / "Other Game", "two games under one override have two folders");
    CHECK_MSG(UserDataDirectory("a/b") == root / "a_b", "and the name is sanitised as ever");

    // A relative override is refused, not guessed at, and the real folder is not the fallback.
    // A name of its own for this run, and removed after: a leftover from a run that made it (a build that used the relative override) would otherwise fail every run after it.
    const std::string relativeName = "ss_relative_override_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    SetUserDataRoot(std::filesystem::path(relativeName) / "folder");
    CHECK_MSG(UserDataDirectory("Supersonic Override Test").empty(), "a relative override gives no folder at all");
    CHECK(!std::filesystem::exists(std::filesystem::path(relativeName), ec));
    std::filesystem::remove_all(std::filesystem::path(relativeName), ec);
    std::string why;
    CHECK(UserDataFile("Supersonic Override Test", "settings.json", &why).empty());

    // Cleared, the platform's folder is back.
    SetUserDataRoot({});
    CHECK(UserDataRoot().empty());
    CHECK_MSG(UserDataDirectory("Supersonic Override Test") == platformDirectory, "cleared, it is the platform's again");

#if !defined(_WIN32)
    // The environment variable is the same setting without a flag; SetUserDataRoot wins over it; a relative one is refused the same way.
    ::setenv("SUPERSONIC_USER_DATA", root.c_str(), 1);
    CHECK(UserDataRoot() == root);
    CHECK(UserDataDirectory("Supersonic Override Test") == root / "Supersonic Override Test");
    const std::filesystem::path second = root / "second";
    std::filesystem::create_directories(second, ec);
    SetUserDataRoot(second);
    CHECK_MSG(UserDataDirectory("Supersonic Override Test") == second / "Supersonic Override Test", "the call wins over the variable");
    SetUserDataRoot({});
    ::setenv("SUPERSONIC_USER_DATA", "not/absolute", 1);
    CHECK_MSG(UserDataDirectory("Supersonic Override Test").empty(), "a relative variable is refused like a relative call");
    ::setenv("SUPERSONIC_USER_DATA", "", 1);
    CHECK_MSG(UserDataDirectory("Supersonic Override Test") == platformDirectory, "an empty variable is not set");
#endif
    // Asking for the platform's folder made it, under the player's own root. The name is this case's alone, and fs::remove takes an empty folder only.
    std::filesystem::remove(platformDirectory, ec);
    std::filesystem::remove_all(root, ec);
}

} // namespace

static void runTests() {
    // The platform's own root is what half of these cases ask about: an ambient override (a developer's export, a CI job's) is taken away for the run and put back.
    ::test::ScopedUnsetEnv ambientOverride("SUPERSONIC_USER_DATA");
    testAnOrdinaryNameIsLeftAlone();
    testASeparatorCannotEscapeTheFolderItNames();
    testTrailingDotsAndSpacesAreStrippedRatherThanReplaced();
    testANameWithNothingUsableInItIsRefused();
    testTheDotInAVersionSurvivesInTheMiddle();

    testTheDirectoryIsAbsoluteAndExistsAfterwards();
    testItSitsUnderThePlatformsOwnRootRatherThanBesideTheExecutable();
    testTwoGamesDoNotShareASaveFolder();
    testASeparatorInTheNameDoesNotNestTheSaveFolder();
    testAProfileFolderOutsideTheCodePageIsFoundByItsRealName();
    testAGameWithNoUsableNameGetsNoDirectory();
    testTheSameNameGivesTheSamePlaceTwice();

    testAWriteIsWholeAndReplacesTheOldOneLeavingNothingElse();
    testTheBackupIsTheFileThatWasReplacedAndOnlyWhenItWasWorthKeeping();
    testATempNameAnotherWriterOrAStaleFileHoldsIsSkippedNeverOverwritten();
    testEightThreadsWritingOneFileLeaveOneWholeVersionAndNoTemps();
    testAFolderThatCannotBeWrittenIsAnErrorAndTheFileIsLeftAlone();
    testAFullDiskIsAnErrorAndTheFileIsLeftAlone();
    testADirectoryWhereTheFileShouldBeIsAnErrorAndCanBeMovedAside();
    testALongNameIsWrittenThroughATempWithABoundedName();
    testAShortNameDeepDownIsStillSavedThroughATemp();
    testAReadSaysWhichOfSixThingsItFound();
    testRecoveryTakesThePrimaryThenTheBackupAndMovesAsideWhatItRefused();
    testAWriteKilledHalfWayLeavesTheOldFileAndALaterWriteSucceeds();
    testAWriteSyncsTheFileAndTheFolderAndAnExistingFilesModeSurvives();
    testAnOpenThatFailsForAMomentIsRetriedAndOneThatFailsForGoodIsNotHidden();
    testAFileTooLargeToReadIsNeverMovedCutOrReplaced();
    testTheCopyThatIsReplacedWhenAllSixteenAreTakenIsTheOneMovedAsideFirst();
    testACopyAsideTakesTheSameNamesAndLeavesTheFileWhereItWas();
    testAnAtomicFileReplacesATargetSomebodyHasOpenForAMoment();
    testAStaleTempIsSweptWhetherItsClockWasRightOrNot();
    testAnEditorsFileLeavesNoStaleTempBehindItEither();

    testTheGuardAcceptsOnlyANameThatIsSafeToJoinToThePlayersFolder();
    testAFileNameIsJoinedToTheGamesFolderAndNothingElseIsMade();
    testTheOverrideReplacesThePlatformRootAndTheGamesFolderStillFollows();
}

// THE FLOOR, per platform, because the cases that run differ. POSIX (Linux, macOS): 376 checks measured on Linux (GCC 13.3, Release), as root and as `nobody`, which is every case
// running. When every fault-injection leg says NOT CHECKED (a container that can neither drop to nobody nor chmod: the read-only folder, the full disk, the two unreadable-file legs)
// they leave out 13 checks, and the cases added by the review pass (the retried open, the kept head, the order of the sixteen copies, the sweep, AtomicFile's temp, the guard's rows)
// need no privilege and make 31 more, and S20's second review pass added 23 (CopyAside, no privilege either), so that configuration is 363 - DERIVED from the per-case counts and not measured, since this box can do either - and the floor is 359: tight
// enough that a case which falls out of runTests() fails, and under what a Skipped run still makes. The case of the file over the limit (never moved, cut or replaced) makes 97 more than the one
// it replaced, none of them needing a privilege (473 measured), and the case of a short name saved deep down makes 11 more that need none (488 measured with the cases added since), so
// the POSIX floor is 359 + 97 + 11. WINDOWS: the first MSVC run (the CI job, 27 December 2026) made 449 checks before that case was added; the floor there stays at the old conservative
// 120 until a run of the suite as it now is records its count (docs/planning/2026-12-19-s20-local-handoff.md says to, and to put it here).
#if defined(_WIN32)
constexpr int kMinChecks = 120;
#else
constexpr int kMinChecks = 467;
#endif
TEST_MAIN("test_userdata", kMinChecks)

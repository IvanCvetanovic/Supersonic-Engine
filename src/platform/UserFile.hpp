#pragma once

// The player's files: written so that nothing a player did is lost to a crash, read so that nothing a player (or a virus
// scanner, or a half-finished sync) did to the file takes the game down (S20).
//
// AtomicFile (core/AtomicFile.hpp) is for files a person AUTHORS, where a failed save must leave the previous file and the
// save may fall back to writing in place rather than refuse. A player's settings and saves are the opposite case: nobody
// has the previous version in version control, an in-place write that is killed half way is a destroyed save, and a save
// that quietly did the lesser thing is the bug. So this layer has no fallback, and it says what it did:
//
//   WriteAtomic   a temp file made by EXCLUSIVE create beside the target (a name another writer or a stale file holds is
//                 skipped, never overwritten), written in two halves, flushed and fsynced, the target replaced by rename,
//                 the folder fsynced. Optionally the file it replaces is kept as <name>.bak first. A temp that cannot be
//                 made, a full disk, a read-only folder and a directory standing where the file should be are errors with
//                 words, and the target is untouched. A temp a killed process left is never read as the file and is swept
//                 (more than a day from now, in either direction: a clock that was wrong dates one ahead) by the next write. On Windows a target over 259
//                 characters is refused (no long path support is asked for); a temporary past that beside a target that is not is handled.
//   ReadWhole     the file, to its end, once its size and modification time are the same before and after (a file being
//                 replaced under the read is read again, a few times, never half; so is a file another process holds for the
//                 moment - an open that is refused with EACCES, EBUSY or EAGAIN, which is what a scanner's sharing violation
//                 looks like - and only after the last attempt is that "unreadable"). Missing, not a file, too large,
//                 unreadable and unstable are different answers.
//   MoveAside     a file the reader refused is moved to <name>.bad-N (N from 1 to 16, then the one moved aside FIRST is
//                 replaced: the move stamps the copy with the time it was made, a rename alone would keep the contents' time),
//                 so the next save does not overwrite the one thing that would explain what happened; a directory standing
//                 where the file should be is moved too.
//   CopyAside     the same name, taken by a copy that leaves the original (a reader that replaces a refused file in one rename).
//   ReadRecovering  the three together: the primary, else (after moving it aside) the .bak, else nothing - and which. A file refused for its SIZE is not
//                 damaged: it is never moved, cut or replaced, only passed over for the .bak, and a store keeps a copy of it before it writes over it.
//
// A SYMLINK where the file should be is written THROUGH, on purpose: the temp is made beside what the link points at and replaces that, so the link
// stays a link (a dotfile manager, a synced folder and a portable install on another drive all keep a player's file this way, and a rename over the
// link itself would silently cut it). It is not a hole: a link can only be put there by whoever can write the player's own folder, and that person
// can replace the settings file outright. The layer therefore does not refuse a link and does not follow one in the folder part of the path any
// differently from the system; a game that holds a stricter policy checks `std::filesystem::is_symlink` before it calls. MoveAside moves the LINK
// (a rename), never what it points at.
//
// POSIX and Windows differ in what rename over an existing file and fsync promise: the guarantees held by
// tests/test_userdata.cpp are the POSIX ones (the suite runs where it runs); the Windows ones are in the S20 handoff for the
// owner's machines. Nothing here throws.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace Supersonic::UserFile {

struct WriteOptions {
    // Keep the file being replaced as <name>.bak, made through a temp of its own so the .bak is itself never half written.
    bool keepBackup = false;
    // Only when this accepts the bytes of the file being replaced (a file that does not parse must not push a good .bak out).
    // Empty: any non-empty file is kept.
    std::function<bool(const std::string& existing)> backupIf;
    // Create the folder the file lives in.
    bool makeDirectories = true;
    // fsync the temp file and the folder. Off only for a caller that measures.
    bool sync = true;
    // Remove this file's own stale temps (named <name>.tmp-*, older than staleAfterSeconds) after a good write. 0: never.
    std::int64_t staleAfterSeconds = 24 * 60 * 60;
    // Test hook: called with the temp's path after the first half of the bytes is written and flushed, before the second.
    std::function<void(const std::filesystem::path& temp)> afterFirstHalf;
    // Test hook (S20, round 2): called after the new bytes are in their temp and the backup, if one is kept, is in place, and before the rename over the target. A child killed
    // here leaves the old file whole AND its copy as the backup: the one moment of a save with two names for the same bytes.
    std::function<void()> beforeCommit;
};

struct WriteResult {
    bool ok = false;
    // The file that was replaced was kept as <name>.bak.
    bool backedUp = false;
    // Why not, when ok is false: one sentence with the path and the system's reason.
    std::string error;
    // Something that did not stop the write (a .bak that could not be made, a stale temp that could not be removed).
    std::string warning;
};

WriteResult WriteAtomic(const std::filesystem::path& path, const std::string& bytes, const WriteOptions& options = {});

// std::filesystem::rename, waited out on Windows: there a rename over a file that another handle holds without FILE_SHARE_DELETE (an indexer,
// a virus scanner, any ordinary reader) is refused for as long as it is held, so a few short tries are made (under half a second in all).
// The last step of WriteAtomic and of AtomicFile::Commit. False, with the system's reason in `error`, when it could not be done.
bool RenameOver(const std::filesystem::path& from, const std::filesystem::path& to, std::string& error);

enum class ReadStatus { Ok, Missing, NotAFile, TooLarge, Unreadable, Unstable };

struct ReadOptions {
    std::uint64_t maxBytes = 64ull * 1024 * 1024;
    // Reads attempted while the file changes under the read, and the wait between them.
    int attempts = 4;
    int retryDelayMs = 25;
    // Test hook: called after each attempt's read and before it checks the file stayed as it was; the argument is the attempt (0...).
    std::function<void(int attempt)> afterRead;
    // Test hook: called with the attempt (0...) before it opens the file; a non-zero answer is an errno the open fails with, as the system would have said it (EACCES is what a
    // Windows scanner holding the file gives), and 0 opens for real. A lock cannot be planted on a file portably, and a process with the privilege to read anything cannot be refused.
    std::function<int(int attempt)> openFault;
};

struct ReadResult {
    ReadStatus status = ReadStatus::Missing;
    std::string text;
    std::string error;
    bool ok() const { return status == ReadStatus::Ok; }
};

ReadResult ReadWhole(const std::filesystem::path& path, const ReadOptions& options = {});

struct RangeResult {
    ReadStatus status = ReadStatus::Missing;   // Ok, Missing, NotAFile or Unreadable
    std::uint64_t fileSize = 0;                // the file's size when it was looked at
    std::string text;                          // the bytes from `offset`, at most `length` of them
    std::string error;
    bool ok() const { return status == ReadStatus::Ok; }
};

// At most `length` bytes of the file from `offset` (clamped to its end), and the size it had: the head and the tail of a file whose middle nobody wants to read (S20 round 2:
// SaveGame::List reads the first 16 KiB and the last 64 bytes of each slot and never its snapshot). One look and no retry, because a listing is a glance and a file that changed
// under it is listed as it was a moment ago; a file larger than anything is fine, since only the range is read. Nothing throws.
RangeResult ReadRange(const std::filesystem::path& path, std::uint64_t offset, std::uint64_t length);

// <path>.bad-N for the first N in 1..16 not taken; when all 16 are, the oldest is replaced. Returns where it went, or empty
// with `error` set. Works on a directory.
std::filesystem::path MoveAside(const std::filesystem::path& path, std::string* error = nullptr);

// The same name, taken by a COPY: the file stays where it is. For a reader that is about to replace a refused file with a good one in a single rename, so that the name is never
// empty in between (a kill after a MoveAside and before the put-back leaves no file at all; a kill after a CopyAside leaves the refused one, and its copy). A file only; a folder is
// refused with `error`, and MoveAside is what moves one. Through a symlink it copies what the link points at.
std::filesystem::path CopyAside(const std::filesystem::path& path, std::string* error = nullptr);

enum class RecoverSource { None, Primary, Backup };

struct RecoverResult {
    RecoverSource source = RecoverSource::None;
    std::string text;
    // What happened, for the log: empty when the primary was simply good or simply absent.
    std::string note;
    // Where a refused primary went, when it was moved aside.
    std::filesystem::path movedTo;
    // How the primary read.
    ReadStatus primary = ReadStatus::Missing;
};

// `accepts` says whether the text is a document the caller can use (and may say why not through `why`).
// A primary that is missing is None and the .bak is not read (a player who deleted the file to reset it is not handed the old one
// back); a primary that is not a file or refused by `accepts` is moved aside and the .bak is tried. One over `maxBytes` is NOT moved,
// cut or replaced (it is not damage: a newer build, or a player's own hand, can make a whole file that is larger) and the .bak is
// tried; one that is unreadable or unstable is not moved either (that is the machine, not the file) and the .bak is tried.
RecoverResult ReadRecovering(const std::filesystem::path& path,
                             const std::function<bool(const std::string& text, std::string* why)>& accepts,
                             const ReadOptions& options = {});

// <name>.bak beside `path`.
std::filesystem::path BackupPath(const std::filesystem::path& path);

// Removes the temps of `target` (named <name>.tmp-* and <name>.bak's) in its folder whose modification time is more than `olderThanSeconds` from now, in either direction (a clock
// that was wrong when one was made leaves one dated in the future). Returns how many were removed; a failure to remove one is a sentence in `warning`.
int SweepStaleTemps(const std::filesystem::path& target, std::int64_t olderThanSeconds, std::string* warning = nullptr);

// Whether `filename` is a temp WriteAtomic (or AtomicFile) makes for some file: contains ".tmp-" followed by a token.
bool IsTempName(const std::string& filename);

// A temp file made by exclusive create beside `target`, empty, ready to be written and renamed over it. Empty path and `error`
// set when none could be made. The caller owns it (writes it, renames it, or removes it).
std::filesystem::path CreateTemp(const std::filesystem::path& target, std::string* error = nullptr);

// fsync a file, and a folder (POSIX; Windows has no folder sync and flushes the file). False with a reason on failure.
bool SyncFile(const std::filesystem::path& path, std::string* error = nullptr);
bool SyncFolder(const std::filesystem::path& folder, std::string* error = nullptr);

// Tests: the token the nth attempt to name a temp uses (nullptr or an empty function: the default, unique per process, thread
// and call). A hook that returns the same token twice is how a collision is made on purpose. Process-global, set by one test at a time.
void SetTempNameSource(std::function<std::string(int attempt)> source);

// Tests: how many file and folder syncs have been asked for since the process began.
std::uint64_t SyncCalls();

} // namespace Supersonic::UserFile

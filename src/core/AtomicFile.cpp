#include "core/AtomicFile.hpp"

#include "platform/UserFile.hpp"

#include <filesystem>
#include <mutex>
#include <set>
#include <system_error>

namespace Supersonic {

namespace fs = std::filesystem;

namespace {

// A temp a killed save left is removed once it is a day old, by the first good save of its file in a run: once per file, because a save does not need the folder listed every time
// (a scene is saved over and over) and the temp only ever comes from a run that ended badly, which is not this one.
constexpr std::int64_t kStaleTempSeconds = 24 * 60 * 60;

void sweepOnce(const fs::path& target) {
    static std::mutex mutex;
    static std::set<fs::path> done;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!done.insert(target).second) return;
    }
    UserFile::SweepStaleTemps(target, kStaleTempSeconds);
}

} // namespace

AtomicFile::AtomicFile(Native, const fs::path& path, bool binary, bool sweepStaleTemps) : m_target(path), m_sweep(sweepStaleTemps) {
    const std::ios::openmode mode =
        std::ios::out | std::ios::trunc | (binary ? std::ios::binary : std::ios::openmode{});

    // A symlink is written THROUGH: the temporary is made beside the file it
    // points at and replaces that, rather than the rename replacing the link with
    // a regular file and leaving what it pointed at behind.
    std::error_code ec;
    if (fs::is_symlink(m_target, ec)) {
        const fs::path resolved = fs::canonical(m_target, ec);
        if (!ec) m_target = resolved;
    }

    // The temporary is a name of its own, made by exclusive create (UserFile::CreateTemp): a second writer of the same file, a temporary a
    // killed run left and a file somebody planted are never overwritten or renamed away, which the one fixed "<file>.tmp" could not say.
    const std::filesystem::path temp = UserFile::CreateTemp(m_target);
    if (!temp.empty()) {
        m_temp = temp;
        m_stream.open(m_temp, mode);
        if (m_stream.is_open()) return;
        std::error_code ignored;
        fs::remove(m_temp, ignored);
    }

    // The temporary could not be made - a directory that cannot be written to,
    // beside a file that can (or every name it tried was taken). That is a case the old in-place write handled, and
    // refusing to save where it used to work would be a regression, so fall back
    // to exactly what it did. Atomicity is lost for that save and nothing else.
    m_temp.clear();
    m_stream.clear();
    m_stream.open(m_target, mode);
}

AtomicFile::~AtomicFile() {
    if (m_finished) return;

    // Abandoned: never committed, or an exception passed through. Whatever was
    // written to the temporary is not wanted, and the target was never touched.
    m_stream.close();
    if (!m_temp.empty()) {
        std::error_code ec;
        fs::remove(m_temp, ec);
    }
}

bool AtomicFile::Commit() {
    if (m_finished) return false;
    m_finished = true;

    m_stream.flush();
    const bool wroteEverything = static_cast<bool>(m_stream);
    m_stream.close();
    const bool closedCleanly = !m_stream.fail();

    // Written in place: nothing to rename, and nothing to preserve either.
    if (m_temp.empty()) return wroteEverything && closedCleanly;

    std::error_code ec;
    if (!wroteEverything || !closedCleanly) {
        fs::remove(m_temp, ec);
        return false;
    }

    // The target's permissions, so a save does not quietly reset a file somebody
    // made group-writable. Only when there is a target; a failure here is not a
    // reason to lose the save.
    if (fs::exists(m_target, ec)) {
        const fs::file_status existing = fs::status(m_target, ec);
        if (!ec) fs::permissions(m_temp, existing.permissions(), ec);
    }

    // The bytes to the disk before the name changes: a rename that reaches the disk ahead of the data it names is the file that is empty after a power cut. Best effort - a
    // filesystem that refuses a sync (some network shares) saved before and saves still; the player's files (UserFile::WriteAtomic) make a failed sync a warning of their own.
    UserFile::SyncFile(m_temp);

    // Waited out on Windows, where a reader that has the target open for a moment refuses the rename.
    std::string renameError;
    if (!UserFile::RenameOver(m_temp, m_target, renameError)) {
        std::error_code ignored;
        fs::remove(m_temp, ignored);
        return false;
    }
    UserFile::SyncFolder(m_target.parent_path().empty() ? fs::path(".") : m_target.parent_path());
    if (m_sweep) sweepOnce(m_target);
    return true;
}

} // namespace Supersonic

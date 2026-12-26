#pragma once

#include <concepts>
#include <filesystem>
#include <fstream>
#include <string>

namespace Supersonic {

// A file written so that a save which fails or is killed part-way leaves the
// PREVIOUS file, not half of the new one.
//
// A plain `std::ofstream file(path)` truncates the target the moment it opens,
// before a byte of the new content exists. A crash, a full disk or a power cut
// anywhere after that leaves a short file where a scene used to be - and for a
// .meta it is worse than a lost file: a truncated identity file fails its
// guid check, the asset is minted a NEW identity on the next import, and every
// scene that referenced the old one by guid is orphaned.
//
// So the content goes to a sibling temporary first, and replaces the target only
// once the stream is known good. The rename is atomic on the same volume, which a
// sibling always is. PipelineCache has done this since it was written; this is
// the same thing for the files a person authors.
//
// The temporary has a name of its own ("<file>.tmp-<token>", made by exclusive create, S20)
// and its bytes are synced before the rename and the folder after it. It used to be the one
// fixed "<file>.tmp": two writers of one file shared it, and a stale one was overwritten.
// Where no temporary can be made the save is still written in place, as it always was; a
// PLAYER's file has no such fallback (platform/UserFile.hpp).
//
//     AtomicFile file(path);
//     if (!file.IsOpen()) return failure;
//     file.Stream() << content;
//     if (!file.Commit()) return failure;
//
// A file that goes out of scope without Commit is abandoned: the temporary is
// removed and the target is untouched, which is also what an exception thrown
// part-way through writing does.
class AtomicFile {
public:
    // `binary` is the mode the caller wrote in before. A text-mode stream on
    // Windows turns "\n" into "\r\n" and a binary one does not, and a save has to
    // write the bytes it always wrote.
    //
    // `sweepStaleTemps`: after a good Commit, remove this file's own temporaries that a killed save left more than a day ago (UserFile::SweepStaleTemps), once per file per run.
    // Off for a caller that writes thousands of files into one folder (the import's .meta files), where a listing of the folder per file would cost more than the writes.
    explicit AtomicFile(const std::string& path, bool binary = false, bool sweepStaleTemps = true)
        : AtomicFile(Native{}, std::filesystem::path(path), binary, sweepStaleTemps) {}
    // The same for a path that is already one, taken as the file system has it: on Windows a std::filesystem::path is wide, and a narrow string of it throws for a name the
    // system's code page cannot hold. Constrained to exactly a path, so that a string or a literal still picks the constructor above.
    template <std::same_as<std::filesystem::path> Path>
    explicit AtomicFile(const Path& path, bool binary = false, bool sweepStaleTemps = true) : AtomicFile(Native{}, path, binary, sweepStaleTemps) {}
    ~AtomicFile();

    AtomicFile(const AtomicFile&) = delete;
    AtomicFile& operator=(const AtomicFile&) = delete;

    bool IsOpen() const { return m_stream.is_open(); }
    std::ostream& Stream() { return m_stream; }

    // Flushes and closes, and replaces the target only if every write succeeded.
    // Returns false, leaving the target as it was, if any of them did not.
    bool Commit();

private:
    struct Native {};
    AtomicFile(Native, const std::filesystem::path& path, bool binary, bool sweepStaleTemps);

    std::filesystem::path m_target;
    // Empty when the file is being written in place; see the constructor.
    std::filesystem::path m_temp;
    std::ofstream m_stream;
    bool m_finished{false};
    bool m_sweep{true};
};

} // namespace Supersonic

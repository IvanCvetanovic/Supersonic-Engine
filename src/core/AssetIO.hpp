#pragma once

// THE ENGINE'S ONE WAY TO READ AN ASSET (HU12, ARCHITECTURE.md 8ac).
//
// Every read of game content by the runtime goes through here: a list of MOUNTED sources (a pack file, a folder, an APK's assets), searched in priority order, and then
// the filesystem. With nothing mounted a read opens the same file, with the same flags, as it did before this existed. What stays on the filesystem is what the engine or
// a developer WRITES, user data, the caches it keeps, native libraries, recordings, state dumps and captures, editor scans and the asset watcher (cards/HU12.md has the
// list). Content a command line names (--scene, --fonts) is read like any other: a mounted file wins over a loose one.
//
// A mounted source answers only LOGICAL paths: relative to the game folder, '/' between the parts, no "." or "..". A path the engine names with '\' or "./" is the same
// logical path; an absolute one, or one that climbs above the root, is answered by no source and goes to the filesystem. A pack and an APK match names CASE-SENSITIVELY;
// a folder source matches as its disk does (Windows' is case-insensitive), so a name's case that is wrong there is found to be wrong by the export, not by a mount.
//
// Cache keys (textures, meshes, materials, ...) stay the path string a component or a file names: nothing here changes what a key is.
//
// Threads: sources are immutable and every member of one is safe from any thread; the mount list is a snapshot a reader takes, so a worker's decode (core/AssetPrefetch.hpp)
// reads whole sources while the main thread mounts and unmounts.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <ios>
#include <istream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/AssetWatcher.hpp"

namespace Supersonic {
namespace AssetIO {

enum class Kind : std::uint8_t { Missing, File, Folder };

struct Info {
    Kind kind{Kind::Missing};
    std::uint64_t size{0};   // of a File
    std::uint32_t crc{0};    // of a File when the source keeps one (a pack), else 0
};

// One place assets can come from. Built once and then only read.
class AssetSource {
public:
    virtual ~AssetSource() = default;
    // `logical` is a logical path (LogicalPath); "" is the source's root folder.
    virtual Info Stat(const std::string& logical) const = 0;
    // The whole file. False with `error`, and `out` empty, when it is not there or cannot be read whole and right.
    virtual bool Read(const std::string& logical, std::vector<std::uint8_t>& out, std::string& error) const = 0;
    // Appends the logical paths of the files under the folder `logical` (those directly in it, or every file below it), in any order: callers sort.
    virtual void ListFiles(const std::string& logical, bool recursive, std::vector<std::string>& out) const = 0;
    // What says that a File is still the one that was read (Stamp below). By default its CRC and size, which is right for a source whose content never changes.
    virtual bool Stamp(const std::string& logical, AssetStat& out) const;
    // One line: its kind and where it reads from.
    virtual std::string Describe() const = 0;
};

// The logical form of `path`: '\' read as '/', "." and empty parts dropped, ".." resolved. False (and `out` empty) when the path is absolute (a leading '/', or a drive
// letter) or climbs above the root. "" and "." are the root, "".
bool LogicalPath(std::string_view path, std::string& out);

// A directory of the filesystem as a source: a mod folder, or a second root.
class FolderSource final : public AssetSource {
public:
    explicit FolderSource(std::filesystem::path root);
    Info Stat(const std::string& logical) const override;
    bool Read(const std::string& logical, std::vector<std::uint8_t>& out, std::string& error) const override;
    void ListFiles(const std::string& logical, bool recursive, std::vector<std::string>& out) const override;
    bool Stamp(const std::string& logical, AssetStat& out) const override;   // the file's write time and size: a folder's files change
    std::string Describe() const override;

private:
    std::filesystem::path full(const std::string& logical) const;
    std::filesystem::path m_root;
};

// ---- The mounts ----------------------------------------------------------------------------------------------------------------

using MountId = std::uint64_t;   // never 0

// Puts `source` in front of the filesystem. A higher `priority` is searched first; of equal priorities the one mounted first is. 0 for a null source.
MountId Mount(std::shared_ptr<const AssetSource> source, int priority = 0);
bool Unmount(MountId id);
bool HasMounts();
// The mounted sources, in the order they are searched. This order is part of what a run's content is (HU11).
std::vector<std::string> DescribeMounts();
// Moves with every Mount and Unmount, so a cache can tell that what a path means may have changed.
std::uint64_t MountGeneration();

// A mount that ends with the object.
class ScopedMount {
public:
    ScopedMount() = default;
    explicit ScopedMount(std::shared_ptr<const AssetSource> source, int priority = 0) : m_id(Mount(std::move(source), priority)) {}
    ~ScopedMount() { reset(); }
    ScopedMount(ScopedMount&& other) noexcept : m_id(other.m_id) { other.m_id = 0; }
    ScopedMount& operator=(ScopedMount&& other) noexcept {
        if (this != &other) {
            reset();
            m_id = other.m_id;
            other.m_id = 0;
        }
        return *this;
    }
    ScopedMount(const ScopedMount&) = delete;
    ScopedMount& operator=(const ScopedMount&) = delete;
    void reset() {
        if (m_id != 0) Unmount(m_id);
        m_id = 0;
    }
    MountId id() const { return m_id; }

private:
    MountId m_id{0};
};

// ---- Reading what the engine names by path: the mounts first, then the filesystem -----------------------------------------------

Info Stat(const std::string& path);
bool Exists(const std::string& path);
bool IsFile(const std::string& path);     // a mounted file, or std::filesystem::is_regular_file
bool IsFolder(const std::string& path);

// For a reader that keeps its own filesystem code (an image or audio library that opens a path): what the mounts say about `path`.
enum class MountedRead { NotMounted, Ok, Failed };
MountedRead ReadMounted(const std::string& path, std::vector<std::uint8_t>& out, std::string& error);
bool Mounted(const std::string& path);   // a mounted FILE

// An input stream over `path`, or null when it cannot be opened. On the filesystem it is a std::ifstream opened with `mode`, exactly; a mounted file is read whole (and
// its CRC checked) into a string stream, `ate` honoured, and on Windows a text-mode open drops CR before LF as the file stream would. A mounted file that cannot be read
// is logged and null.
std::unique_ptr<std::istream> Open(const std::string& path, std::ios::openmode mode = std::ios::in);
// The whole file as bytes, from the mounts or the filesystem. False with `error`.
bool Read(const std::string& path, std::vector<std::uint8_t>& out, std::string& error);

// What a cache stamps to see that a file is no longer the one it read: a mounted file's size, CRC and the mount generation, else the filesystem's StatAssetFile.
bool Stamp(const std::string& path, AssetStat& out);

// The logical paths of every mounted file under `folder` (sorted by bytes, each once). Empty with nothing mounted, and for a folder that is no logical path.
std::vector<std::string> MountedFiles(const std::string& folder, bool recursive);
bool MountedFolder(const std::string& folder);   // some mount holds a folder there
// Every file under `folder`, mounted and on disk, each once, sorted by bytes. A listing never carries the order an operating system enumerates in.
std::vector<std::string> ListFiles(const std::string& folder, bool recursive);

// What a text-mode read on Windows does to bytes: a CR directly before an LF is dropped. (Pure, so it is tested everywhere.)
std::string TranslateTextMode(std::string_view bytes);

} // namespace AssetIO
} // namespace Supersonic

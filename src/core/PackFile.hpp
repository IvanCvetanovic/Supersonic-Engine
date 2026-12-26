#pragma once

// THE ENGINE'S PACK FILE (HU12, ARCHITECTURE.md 8ac): many files in one, stored as they are, each with a CRC-32, and a source that reads them (core/AssetIO.hpp).
//
// Version 1, every number little-endian:
//   header, 40 bytes: "SSPK", u32 version (1), u32 entry count, u32 flags (0), u64 table offset, u64 table size, u32 CRC-32 of the table, u32 CRC-32 of the 36 bytes before it
//   the files' bytes, one after another
//   the table, which ends the file: for each entry a u16 path length, the path, u8 method (0 = stored), u64 offset, u64 size, u32 CRC-32 of the file's bytes;
//   the entries sorted strictly by the path's bytes
//
// A path is a LOGICAL path (AssetIO::LogicalPath): relative, '/' between the parts, no "." or "..". A file is never also a folder. The reader refuses, with a sentence, anything
// that is not exactly that: nothing is read outside the bytes of the pack, whatever the header and the table claim. Each read checks the file's CRC, so a damaged file is a
// failed read and never wrong bytes. The same files give the same pack, byte for byte: no time, no host and no order of the caller's goes into it.
//
// The bytes of a pack come through PackReader, so that a pack in an APK's assets (platform/android) is read by the same code as one on a disk.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "core/AssetIO.hpp"

namespace Supersonic {

inline constexpr std::uint32_t kPackVersion = 1;
inline constexpr std::size_t kPackHeaderBytes = 40;
inline constexpr std::size_t kPackMaxPathBytes = 4096;

// CRC-32 (IEEE 802.3, reflected, 0xEDB88320; "123456789" gives 0xCBF43926). `seed` is a CRC already made, so that a file read in pieces can be summed as it goes.
std::uint32_t PackCrc32(const void* data, std::size_t size, std::uint32_t seed = 0);

// Where a pack's bytes come from. Every member is safe from any thread.
class PackReader {
public:
    virtual ~PackReader() = default;
    virtual std::uint64_t Size() const = 0;
    // Exactly `size` bytes from `offset`, or false. Asked only for ranges inside Size().
    virtual bool ReadAt(std::uint64_t offset, void* out, std::size_t size) const = 0;
};

// A pack that is a file on the disk, opened afresh for each read.
std::shared_ptr<const PackReader> OpenPackFileReader(const std::filesystem::path& path, std::string& error);
// A pack that is bytes in memory.
std::shared_ptr<const PackReader> MakeMemoryPackReader(std::vector<std::uint8_t> bytes);

struct PackEntry {
    std::string path;
    std::uint64_t offset{0};
    std::uint64_t size{0};
    std::uint32_t crc{0};
};

class PackSource final : public AssetIO::AssetSource {
public:
    // Reads and checks the header and the table. Null with `error`, a sentence, for anything that is not a whole version 1 pack. `name` is how Describe says it.
    static std::shared_ptr<const PackSource> Open(std::shared_ptr<const PackReader> reader, std::string name, std::string& error);
    static std::shared_ptr<const PackSource> OpenFile(const std::filesystem::path& path, std::string& error);

    AssetIO::Info Stat(const std::string& logical) const override;
    bool Read(const std::string& logical, std::vector<std::uint8_t>& out, std::string& error) const override;
    void ListFiles(const std::string& logical, bool recursive, std::vector<std::string>& out) const override;
    std::string Describe() const override;

    // In table order, which is the order of the paths' bytes.
    const std::vector<PackEntry>& Entries() const { return m_entries; }
    // Every file read and its CRC checked; false at the first that fails, with `error` naming it.
    bool Verify(std::string& error) const;

private:
    PackSource(std::shared_ptr<const PackReader> reader, std::string name, std::vector<PackEntry> entries);
    const PackEntry* find(const std::string& logical) const;

    std::shared_ptr<const PackReader> m_reader;
    std::string m_name;
    std::vector<PackEntry> m_entries;
};

// One file to put in a pack: its logical path in the pack, and where its bytes are.
struct PackInput {
    std::string path;
    std::filesystem::path file;
};

// Writes the pack of `inputs` to `output`, through a temporary beside it. False with `error`, and `output` as it was, for a path that is not a logical path, one named
// twice, a file that is also a folder, or a file that cannot be read. `bytesPacked`, when given, is the sum of the files' sizes.
bool WritePack(std::vector<PackInput> inputs, const std::filesystem::path& output, std::string& error, std::uint64_t* bytesPacked = nullptr);

} // namespace Supersonic

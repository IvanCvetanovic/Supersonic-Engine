#include "core/PackFile.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <limits>

#include "core/AtomicFile.hpp"

namespace Supersonic {
namespace {

namespace fs = std::filesystem;

constexpr std::array<char, 4> kMagic{'S', 'S', 'P', 'K'};
// The least a table entry can be: the length, a one-byte path, the method, the offset, the size and the CRC.
constexpr std::uint64_t kMinEntryBytes = 2 + 1 + 1 + 8 + 8 + 4;
constexpr std::size_t kChunk = 1u << 16;

constexpr std::array<std::uint32_t, 256> makeCrcTable() {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        std::uint32_t c = i;
        for (int bit = 0; bit < 8; ++bit) c = (c & 1u) != 0u ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        table[i] = c;
    }
    return table;
}
constexpr std::array<std::uint32_t, 256> kCrcTable = makeCrcTable();

std::uint32_t le32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) | (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}
std::uint64_t le64(const std::uint8_t* p) { return static_cast<std::uint64_t>(le32(p)) | (static_cast<std::uint64_t>(le32(p + 4)) << 32); }

void put(std::vector<std::uint8_t>& out, std::uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}

// The logical path and nothing else: what a writer may put in and a reader may find.
bool isPackPath(const std::string& path) {
    std::string logical;
    return !path.empty() && path.size() <= kPackMaxPathBytes && path.find('\0') == std::string::npos && AssetIO::LogicalPath(path, logical) && logical == path;
}

// Whether any of the sorted `paths` names a folder that another of them is a file of ("a" beside "a/b").
bool fileThatIsAFolder(const std::vector<std::string>& paths, std::string& which) {
    for (const std::string& path : paths) {
        const std::string prefix = path + "/";
        const auto at = std::lower_bound(paths.begin(), paths.end(), prefix);
        if (at != paths.end() && at->compare(0, prefix.size(), prefix) == 0) {
            which = path;
            return true;
        }
    }
    return false;
}

class FileReader final : public PackReader {
public:
    FileReader(fs::path path, std::uint64_t size) : m_path(std::move(path)), m_size(size) {}
    std::uint64_t Size() const override { return m_size; }
    bool ReadAt(std::uint64_t offset, void* out, std::size_t size) const override {
        // A stream of its own for each read: any thread may read, and a pack that changed under the game is read as it is now (and fails its CRC).
        std::ifstream file(m_path, std::ios::binary);
        if (!file) return false;
        file.seekg(static_cast<std::streamoff>(offset));
        if (size > 0) file.read(static_cast<char*>(out), static_cast<std::streamsize>(size));
        return static_cast<bool>(file);
    }

private:
    fs::path m_path;
    std::uint64_t m_size;
};

class MemoryReader final : public PackReader {
public:
    explicit MemoryReader(std::vector<std::uint8_t> bytes) : m_bytes(std::move(bytes)) {}
    std::uint64_t Size() const override { return m_bytes.size(); }
    bool ReadAt(std::uint64_t offset, void* out, std::size_t size) const override {
        if (offset > m_bytes.size() || size > m_bytes.size() - offset) return false;
        if (size > 0) std::memcpy(out, m_bytes.data() + offset, size);
        return true;
    }

private:
    std::vector<std::uint8_t> m_bytes;
};

// A path as text for a sentence or a name, UTF-8 everywhere. The narrow string() of a path is the ANSI code page on Windows and throws for a name it cannot hold.
std::string shown(const fs::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

} // namespace

std::uint32_t PackCrc32(const void* data, std::size_t size, std::uint32_t seed) {
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::uint32_t crc = seed ^ 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i) crc = kCrcTable[(crc ^ bytes[i]) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

std::shared_ptr<const PackReader> OpenPackFileReader(const fs::path& path, std::string& error) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) {
        error = "there is no file '" + shown(path) + "'";
        return nullptr;
    }
    const std::uintmax_t size = fs::file_size(path, ec);
    if (ec) {
        error = "'" + shown(path) + "' cannot be read: " + ec.message();
        return nullptr;
    }
    // Absolute, so that a pack mounted before the working directory moved is still the same file.
    fs::path held = fs::absolute(path, ec);
    if (ec) held = path;
    return std::make_shared<FileReader>(std::move(held), static_cast<std::uint64_t>(size));
}

std::shared_ptr<const PackReader> MakeMemoryPackReader(std::vector<std::uint8_t> bytes) { return std::make_shared<MemoryReader>(std::move(bytes)); }

PackSource::PackSource(std::shared_ptr<const PackReader> reader, std::string name, std::vector<PackEntry> entries)
    : m_reader(std::move(reader)), m_name(std::move(name)), m_entries(std::move(entries)) {}

std::shared_ptr<const PackSource> PackSource::OpenFile(const fs::path& path, std::string& error) {
    auto reader = OpenPackFileReader(path, error);
    if (!reader) return nullptr;
    return Open(std::move(reader), shown(path.filename()), error);
}

std::shared_ptr<const PackSource> PackSource::Open(std::shared_ptr<const PackReader> reader, std::string name, std::string& error) {
    const auto refuse = [&](const std::string& why) -> std::shared_ptr<const PackSource> {
        error = "'" + name + "' is not a usable pack: " + why;
        return nullptr;
    };
    if (!reader) return refuse("there is nothing to read");
    const std::uint64_t total = reader->Size();
    std::array<std::uint8_t, kPackHeaderBytes> header{};
    if (total < kPackHeaderBytes || !reader->ReadAt(0, header.data(), header.size())) return refuse("it is shorter than a pack's header");
    if (std::memcmp(header.data(), kMagic.data(), kMagic.size()) != 0) return refuse("it does not begin with SSPK");
    const std::uint32_t version = le32(&header[4]);
    if (version != kPackVersion) return refuse("it is version " + std::to_string(version) + " and this engine reads version " + std::to_string(kPackVersion));
    if (le32(&header[36]) != PackCrc32(header.data(), 36)) return refuse("its header is damaged (the checksum does not match)");
    const std::uint32_t count = le32(&header[8]);
    if (le32(&header[12]) != 0) return refuse("it sets flags this engine does not know");
    const std::uint64_t tableOffset = le64(&header[16]);
    const std::uint64_t tableSize = le64(&header[24]);
    // The table ends the file, so both are inside it: nothing below is read past `total`.
    if (tableOffset < kPackHeaderBytes || tableOffset > total || tableSize != total - tableOffset) return refuse("its table is not where it says it is");
    if (tableSize > std::numeric_limits<std::size_t>::max()) return refuse("its table is too large for this machine");
    if (static_cast<std::uint64_t>(count) > tableSize / kMinEntryBytes) return refuse("it says more entries than its table can hold");
    std::vector<std::uint8_t> table(static_cast<std::size_t>(tableSize));
    if (!table.empty() && !reader->ReadAt(tableOffset, table.data(), table.size())) return refuse("its table cannot be read");
    if (le32(&header[32]) != PackCrc32(table.data(), table.size())) return refuse("its table is damaged (the checksum does not match)");

    std::vector<PackEntry> entries;
    entries.reserve(count);
    std::size_t at = 0;
    const auto left = [&]() { return table.size() - at; };
    for (std::uint32_t i = 0; i < count; ++i) {
        if (left() < 2) return refuse("its table is cut short");
        const std::size_t length = static_cast<std::size_t>(table[at]) | (static_cast<std::size_t>(table[at + 1]) << 8);
        at += 2;
        if (length == 0 || left() < length + 1 + 8 + 8 + 4) return refuse("its table is cut short");
        PackEntry entry;
        entry.path.assign(reinterpret_cast<const char*>(&table[at]), length);
        at += length;
        if (!isPackPath(entry.path)) return refuse("it names a path that is not one inside a game: '" + entry.path + "'");
        const std::uint8_t method = table[at++];
        if (method != 0) return refuse("'" + entry.path + "' is stored by a method this engine does not read (" + std::to_string(method) + ")");
        entry.offset = le64(&table[at]);
        at += 8;
        entry.size = le64(&table[at]);
        at += 8;
        entry.crc = le32(&table[at]);
        at += 4;
        // Inside the files' region: after the header and before the table. Written so that nothing can overflow.
        if (entry.offset < kPackHeaderBytes || entry.offset > tableOffset || entry.size > tableOffset - entry.offset) {
            return refuse("'" + entry.path + "' lies outside the pack's files");
        }
        if (!entries.empty() && !(entries.back().path < entry.path)) return refuse("its table is not in the order of its paths, or names one twice");
        entries.push_back(std::move(entry));
    }
    if (at != table.size()) return refuse("its table has bytes after its last entry");
    std::vector<std::string> paths;
    paths.reserve(entries.size());
    for (const PackEntry& entry : entries) paths.push_back(entry.path);
    std::string both;
    if (fileThatIsAFolder(paths, both)) return refuse("'" + both + "' is named as a file and as a folder");
    return std::shared_ptr<const PackSource>(new PackSource(std::move(reader), std::move(name), std::move(entries)));
}

const PackEntry* PackSource::find(const std::string& logical) const {
    const auto at = std::lower_bound(m_entries.begin(), m_entries.end(), logical, [](const PackEntry& entry, const std::string& path) { return entry.path < path; });
    return at != m_entries.end() && at->path == logical ? &*at : nullptr;
}

AssetIO::Info PackSource::Stat(const std::string& logical) const {
    if (const PackEntry* entry = find(logical)) return {AssetIO::Kind::File, entry->size, entry->crc};
    if (logical.empty()) return {AssetIO::Kind::Folder, 0, 0};
    const std::string prefix = logical + "/";
    const auto at = std::lower_bound(m_entries.begin(), m_entries.end(), prefix, [](const PackEntry& entry, const std::string& path) { return entry.path < path; });
    if (at != m_entries.end() && at->path.compare(0, prefix.size(), prefix) == 0) return {AssetIO::Kind::Folder, 0, 0};
    return {};
}

bool PackSource::Read(const std::string& logical, std::vector<std::uint8_t>& out, std::string& error) const {
    out.clear();
    error.clear();
    const PackEntry* entry = find(logical);
    if (entry == nullptr) {
        error = "there is no file '" + logical + "' in " + Describe();
        return false;
    }
    if (entry->size > std::numeric_limits<std::size_t>::max()) {
        error = "'" + logical + "' is too large for this machine";
        return false;
    }
    out.resize(static_cast<std::size_t>(entry->size));
    if (!out.empty() && !m_reader->ReadAt(entry->offset, out.data(), out.size())) {
        out.clear();
        error = "'" + logical + "' cannot be read from " + Describe();
        return false;
    }
    if (PackCrc32(out.data(), out.size()) != entry->crc) {
        out.clear();
        error = "'" + logical + "' in " + Describe() + " is damaged (its checksum does not match)";
        return false;
    }
    return true;
}

void PackSource::ListFiles(const std::string& logical, bool recursive, std::vector<std::string>& out) const {
    const std::string prefix = logical.empty() ? std::string() : logical + "/";
    auto at = std::lower_bound(m_entries.begin(), m_entries.end(), prefix, [](const PackEntry& entry, const std::string& path) { return entry.path < path; });
    for (; at != m_entries.end() && at->path.compare(0, prefix.size(), prefix) == 0; ++at) {
        if (recursive || at->path.find('/', prefix.size()) == std::string::npos) out.push_back(at->path);
    }
}

std::string PackSource::Describe() const { return "pack " + m_name; }

bool PackSource::Verify(std::string& error) const {
    std::vector<std::uint8_t> bytes;
    for (const PackEntry& entry : m_entries) {
        if (!Read(entry.path, bytes, error)) return false;
    }
    return true;
}

bool WritePack(std::vector<PackInput> inputs, const fs::path& output, std::string& error, std::uint64_t* bytesPacked) {
    std::sort(inputs.begin(), inputs.end(), [](const PackInput& a, const PackInput& b) { return a.path < b.path; });
    std::vector<std::string> paths;
    paths.reserve(inputs.size());
    for (const PackInput& input : inputs) {
        if (!isPackPath(input.path)) {
            error = "'" + input.path + "' is not a path a pack can hold: relative, '/' between the parts, no '.' or '..'";
            return false;
        }
        if (!paths.empty() && paths.back() == input.path) {
            error = "'" + input.path + "' is named twice";
            return false;
        }
        paths.push_back(input.path);
    }
    std::string both;
    if (fileThatIsAFolder(paths, both)) {
        error = "'" + both + "' is named as a file and as a folder";
        return false;
    }
    if (inputs.size() > std::numeric_limits<std::uint32_t>::max()) {
        error = "too many files for one pack";
        return false;
    }

    std::error_code ec;
    if (output.has_parent_path()) fs::create_directories(output.parent_path(), ec);
    AtomicFile file(output, /*binary*/ true);
    if (!file.IsOpen()) {
        error = "'" + shown(output) + "' cannot be written";
        return false;
    }
    std::ostream& stream = file.Stream();
    // The header goes in last: until then a half-written pack has no magic and no reader takes it.
    const std::array<char, kPackHeaderBytes> blank{};
    stream.write(blank.data(), blank.size());

    std::vector<std::uint8_t> table;
    std::uint64_t offset = kPackHeaderBytes;
    std::uint64_t packed = 0;
    std::vector<char> chunk(kChunk);
    for (const PackInput& input : inputs) {
        std::ifstream source(input.file, std::ios::binary);
        if (!fs::is_regular_file(input.file, ec) || !source) {
            error = "'" + shown(input.file) + "' cannot be read";
            return false;
        }
        std::uint64_t size = 0;
        std::uint32_t crc = 0;
        while (source) {
            source.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
            const std::streamsize got = source.gcount();
            if (got <= 0) break;
            crc = PackCrc32(chunk.data(), static_cast<std::size_t>(got), crc);
            stream.write(chunk.data(), got);
            size += static_cast<std::uint64_t>(got);
        }
        if (source.bad() || !stream) {
            error = "'" + shown(input.file) + "' could not be copied into the pack";
            return false;
        }
        put(table, input.path.size(), 2);
        table.insert(table.end(), input.path.begin(), input.path.end());
        table.push_back(0);   // stored
        put(table, offset, 8);
        put(table, size, 8);
        put(table, crc, 4);
        offset += size;
        packed += size;
    }
    stream.write(reinterpret_cast<const char*>(table.data()), static_cast<std::streamsize>(table.size()));

    std::vector<std::uint8_t> header(kMagic.begin(), kMagic.end());
    put(header, kPackVersion, 4);
    put(header, inputs.size(), 4);
    put(header, 0, 4);
    put(header, offset, 8);
    put(header, table.size(), 8);
    put(header, PackCrc32(table.data(), table.size()), 4);
    put(header, PackCrc32(header.data(), header.size()), 4);
    stream.seekp(0);
    stream.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
    stream.seekp(0, std::ios::end);
    if (!stream || !file.Commit()) {
        error = "'" + shown(output) + "' could not be written whole";
        return false;
    }
    if (bytesPacked != nullptr) *bytesPacked = packed;
    return true;
}

} // namespace Supersonic

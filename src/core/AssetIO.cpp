#include "core/AssetIO.hpp"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>

#include "core/Log.hpp"

namespace Supersonic {
namespace AssetIO {
namespace {

namespace fs = std::filesystem;

struct Mounting {
    MountId id{0};
    int priority{0};
    std::shared_ptr<const AssetSource> source;
};
using MountList = std::vector<Mounting>;   // in search order

struct State {
    std::mutex mutex;
    std::shared_ptr<const MountList> list{std::make_shared<MountList>()};
    std::atomic<std::size_t> count{0};        // of `list`, so that a read with nothing mounted takes no lock
    std::atomic<std::uint64_t> generation{0};
    MountId nextId{1};
};

// Never destroyed: a mount held by a global of a game may be released after this file's statics would have been.
State& state() {
    static State* const instance = new State();
    return *instance;
}

// The mounts as they are now, or null when there are none. The list a reader holds is never changed under it.
std::shared_ptr<const MountList> snapshot() {
    State& s = state();
    if (s.count.load(std::memory_order_acquire) == 0) return nullptr;
    const std::lock_guard<std::mutex> lock(s.mutex);
    return s.list->empty() ? nullptr : s.list;
}

// The first mount that holds a FILE at `path`, or null. `logical` is filled with the path's logical form, and `info` with what that mount says of it.
const AssetSource* holderOfFile(const MountList& mounts, const std::string& path, std::string& logical, Info& info) {
    if (!LogicalPath(path, logical) || logical.empty()) return nullptr;
    for (const Mounting& mount : mounts) {
        info = mount.source->Stat(logical);
        if (info.kind == Kind::File) return mount.source.get();
    }
    return nullptr;
}

fs::path utf8Path(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::string utf8Text(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

// Every regular file under `folder` on disk (directly in it, or below it), as its path relative to `folder`, '/' between the parts.
void diskFiles(const fs::path& folder, bool recursive, std::vector<std::string>& out) {
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) return;
    if (recursive) {
        for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code type;
            if (it->is_regular_file(type)) out.push_back(utf8Text(it->path().lexically_relative(folder)));
        }
    } else {
        for (fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code type;
            if (it->is_regular_file(type)) out.push_back(utf8Text(it->path().filename()));
        }
    }
}

std::string joined(const std::string& folder, const std::string& name) {
    if (folder.empty()) return name;
    return folder.back() == '/' ? folder + name : folder + "/" + name;
}

void sortAndUnique(std::vector<std::string>& names) {
    std::sort(names.begin(), names.end());   // std::string compares its chars as unsigned bytes
    names.erase(std::unique(names.begin(), names.end()), names.end());
}

// Takes the path as the file system has it (wide on Windows), and `shown` for the sentences: a mounted folder's names are UTF-8, which a narrow string is not there.
bool readDisk(const fs::path& path, const std::string& shown, std::vector<std::uint8_t>& out, std::string& error) {
    std::error_code ec;
    if (fs::is_directory(path, ec)) {
        error = "'" + shown + "' is a folder";
        return false;
    }
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        error = "'" + shown + "' cannot be opened";
        return false;
    }
    const std::streamoff size = file.tellg();
    if (size < 0) {
        error = "'" + shown + "' cannot be read";
        return false;
    }
    out.resize(static_cast<std::size_t>(size));
    file.seekg(0, std::ios::beg);
    if (size > 0) file.read(reinterpret_cast<char*>(out.data()), size);
    if (!file) {
        out.clear();
        error = "'" + shown + "' cannot be read whole";
        return false;
    }
    return true;
}

// Mixes a mount's generation and a source's own stamp into one number: only ever compared.
std::uint64_t mixed(std::uint64_t a, std::uint64_t b) {
    std::uint64_t x = a * 0x9E3779B97F4A7C15ull ^ (b + 0x632BE59BD9B4E019ull);
    x ^= x >> 31;
    x *= 0xBF58476D1CE4E5B9ull;
    return x ^ (x >> 29);
}

} // namespace

bool LogicalPath(std::string_view path, std::string& out) {
    out.clear();
    std::string text(path);
    std::replace(text.begin(), text.end(), '\\', '/');
    if (!text.empty() && text.front() == '/') return false;
    const bool drive = text.size() >= 2 && text[1] == ':' && ((text[0] >= 'a' && text[0] <= 'z') || (text[0] >= 'A' && text[0] <= 'Z'));
    if (drive) return false;

    std::vector<std::string_view> parts;
    std::size_t start = 0;
    const std::string_view view(text);
    while (start <= view.size()) {
        std::size_t end = view.find('/', start);
        if (end == std::string_view::npos) end = view.size();
        const std::string_view part = view.substr(start, end - start);
        start = end + 1;
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            if (parts.empty()) return false;
            parts.pop_back();
            continue;
        }
        parts.push_back(part);
    }
    for (const std::string_view part : parts) {
        if (!out.empty()) out += '/';
        out += part;
    }
    return true;
}

bool AssetSource::Stamp(const std::string& logical, AssetStat& out) const {
    const Info info = Stat(logical);
    if (info.kind != Kind::File) return false;
    out.writeTime = static_cast<int64_t>(info.crc);
    out.size = info.size;
    return true;
}

// ---- A folder -----------------------------------------------------------------------------------------------------------------

FolderSource::FolderSource(std::filesystem::path root) : m_root(std::move(root)) {
    // Absolute, so that a folder mounted before the working directory moved (AnchorAssetRoot) is still the same folder; an empty root is the directory it is made in.
    std::error_code ec;
    const std::filesystem::path held = std::filesystem::absolute(m_root.empty() ? std::filesystem::path(".") : m_root, ec);
    if (!ec) m_root = held;
}

std::filesystem::path FolderSource::full(const std::string& logical) const { return logical.empty() ? m_root : m_root / utf8Path(logical); }

Info FolderSource::Stat(const std::string& logical) const {
    std::string checked;
    if (!LogicalPath(logical, checked) || checked != logical) return {};   // never outside the root
    const fs::path path = full(logical);
    std::error_code ec;
    const fs::file_status status = fs::status(path, ec);
    if (ec) return {};
    if (fs::is_directory(status)) return {Kind::Folder, 0, 0};
    if (!fs::is_regular_file(status)) return {};
    const std::uintmax_t size = fs::file_size(path, ec);
    if (ec) return {};
    return {Kind::File, static_cast<std::uint64_t>(size), 0};
}

bool FolderSource::Read(const std::string& logical, std::vector<std::uint8_t>& out, std::string& error) const {
    out.clear();
    error.clear();
    if (Stat(logical).kind != Kind::File) {
        error = "there is no file '" + logical + "' in " + Describe();
        return false;
    }
    const fs::path path = full(logical);
    return readDisk(path, utf8Text(path), out, error);
}

void FolderSource::ListFiles(const std::string& logical, bool recursive, std::vector<std::string>& out) const {
    if (Stat(logical).kind != Kind::Folder) return;
    std::vector<std::string> names;
    diskFiles(full(logical), recursive, names);
    for (const std::string& name : names) out.push_back(joined(logical, name));
}

std::string FolderSource::Describe() const { return "folder " + utf8Text(m_root); }

bool FolderSource::Stamp(const std::string& logical, AssetStat& out) const {
    if (Stat(logical).kind != Kind::File) return false;
    return StatAssetPath(full(logical), out);
}

// ---- The mounts ----------------------------------------------------------------------------------------------------------------

MountId Mount(std::shared_ptr<const AssetSource> source, int priority) {
    if (!source) return 0;
    State& s = state();
    const std::lock_guard<std::mutex> lock(s.mutex);
    auto next = std::make_shared<MountList>(*s.list);
    const MountId id = s.nextId++;
    // Before the first mount of a LOWER priority: a higher priority is searched first, and of equal ones the earlier mount is.
    const auto at = std::find_if(next->begin(), next->end(), [priority](const Mounting& other) { return other.priority < priority; });
    next->insert(at, Mounting{id, priority, std::move(source)});
    s.list = std::move(next);
    s.generation.fetch_add(1);
    s.count.store(s.list->size(), std::memory_order_release);
    return id;
}

bool Unmount(MountId id) {
    if (id == 0) return false;
    State& s = state();
    std::shared_ptr<const MountList> previous;   // destroyed after the lock is let go: a source's destructor may be slow
    const std::lock_guard<std::mutex> lock(s.mutex);
    auto next = std::make_shared<MountList>(*s.list);
    const auto at = std::find_if(next->begin(), next->end(), [id](const Mounting& mount) { return mount.id == id; });
    if (at == next->end()) return false;
    next->erase(at);
    previous = std::move(s.list);
    s.list = std::move(next);
    s.generation.fetch_add(1);
    s.count.store(s.list->size(), std::memory_order_release);
    return true;
}

bool HasMounts() { return state().count.load(std::memory_order_acquire) != 0; }

std::vector<std::string> DescribeMounts() {
    std::vector<std::string> out;
    if (const auto mounts = snapshot()) {
        for (const Mounting& mount : *mounts) out.push_back(mount.source->Describe());
    }
    return out;
}

std::uint64_t MountGeneration() { return state().generation.load(); }

// ---- Reads ---------------------------------------------------------------------------------------------------------------------

Info Stat(const std::string& path) {
    if (const auto mounts = snapshot()) {
        std::string logical;
        Info info;
        if (holderOfFile(*mounts, path, logical, info) != nullptr) return info;
    }
    std::error_code ec;
    const fs::file_status status = fs::status(path, ec);
    if (!ec && fs::is_regular_file(status)) {
        const std::uintmax_t size = fs::file_size(path, ec);
        return {Kind::File, ec ? std::uint64_t{0} : static_cast<std::uint64_t>(size), 0};
    }
    if ((!ec && fs::is_directory(status)) || MountedFolder(path)) return {Kind::Folder, 0, 0};
    return {};
}

bool IsFile(const std::string& path) {
    if (Mounted(path)) return true;
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec);
}

bool IsFolder(const std::string& path) {
    if (MountedFolder(path)) return true;
    std::error_code ec;
    return std::filesystem::is_directory(path, ec);
}

bool Exists(const std::string& path) {
    if (Mounted(path) || MountedFolder(path)) return true;
    std::error_code ec;
    return std::filesystem::exists(path, ec);
}

MountedRead ReadMounted(const std::string& path, std::vector<std::uint8_t>& out, std::string& error) {
    out.clear();
    error.clear();
    const auto mounts = snapshot();
    if (!mounts) return MountedRead::NotMounted;
    std::string logical;
    Info info;
    const AssetSource* source = holderOfFile(*mounts, path, logical, info);
    if (source == nullptr) return MountedRead::NotMounted;
    if (source->Read(logical, out, error)) return MountedRead::Ok;
    out.clear();
    return MountedRead::Failed;
}

bool Mounted(const std::string& path) {
    const auto mounts = snapshot();
    if (!mounts) return false;
    std::string logical;
    Info info;
    return holderOfFile(*mounts, path, logical, info) != nullptr;
}

std::unique_ptr<std::istream> Open(const std::string& path, std::ios::openmode mode) {
    std::vector<std::uint8_t> bytes;
    std::string error;
    switch (ReadMounted(path, bytes, error)) {
        case MountedRead::Failed:
            SUPERSONIC_LOG_ERROR("Assets") << path << ": " << error << "." << std::endl;
            return nullptr;
        case MountedRead::Ok: {
            std::string text(bytes.begin(), bytes.end());
#if defined(_WIN32)
            if ((mode & std::ios::binary) == std::ios::openmode{}) text = TranslateTextMode(text);
#endif
            auto stream = std::make_unique<std::istringstream>(std::move(text), mode | std::ios::in);
            if ((mode & std::ios::ate) != std::ios::openmode{}) stream->seekg(0, std::ios::end);
            return stream;
        }
        case MountedRead::NotMounted: break;
    }
    auto file = std::make_unique<std::ifstream>(path, mode);
    if (!file->is_open()) return nullptr;
    return file;
}

bool Read(const std::string& path, std::vector<std::uint8_t>& out, std::string& error) {
    switch (ReadMounted(path, out, error)) {
        case MountedRead::Ok: return true;
        case MountedRead::Failed: return false;
        case MountedRead::NotMounted: break;
    }
    return readDisk(fs::path(path), path, out, error);
}

bool Stamp(const std::string& path, AssetStat& out) {
    if (const auto mounts = snapshot()) {
        std::string logical;
        Info info;
        if (const AssetSource* source = holderOfFile(*mounts, path, logical, info)) {
            if (!source->Stamp(logical, out)) return false;
            out.writeTime = static_cast<int64_t>(mixed(MountGeneration(), static_cast<std::uint64_t>(out.writeTime)));
            return true;
        }
    }
    return StatAssetFile(path, out);
}

std::vector<std::string> MountedFiles(const std::string& folder, bool recursive) {
    std::vector<std::string> out;
    const auto mounts = snapshot();
    std::string logical;
    if (!mounts || !LogicalPath(folder, logical)) return out;
    for (const Mounting& mount : *mounts) mount.source->ListFiles(logical, recursive, out);
    sortAndUnique(out);
    return out;
}

bool MountedFolder(const std::string& folder) {
    const auto mounts = snapshot();
    std::string logical;
    if (!mounts || !LogicalPath(folder, logical)) return false;
    return std::any_of(mounts->begin(), mounts->end(), [&logical](const Mounting& mount) { return mount.source->Stat(logical).kind == Kind::Folder; });
}

std::vector<std::string> ListFiles(const std::string& folder, bool recursive) {
    std::vector<std::string> out = MountedFiles(folder, recursive);
    std::string prefix;
    if (!LogicalPath(folder, prefix)) prefix = utf8Text(utf8Path(folder));   // an absolute folder: the disk alone, under its own name
    std::vector<std::string> names;
    diskFiles(folder.empty() ? fs::path(".") : utf8Path(folder), recursive, names);
    for (const std::string& name : names) out.push_back(joined(prefix, name));
    sortAndUnique(out);
    return out;
}

std::string TranslateTextMode(std::string_view bytes) {
    std::string out;
    out.reserve(bytes.size());
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (bytes[i] == '\r' && i + 1 < bytes.size() && bytes[i + 1] == '\n') continue;
        out += bytes[i];
    }
    return out;
}

} // namespace AssetIO
} // namespace Supersonic

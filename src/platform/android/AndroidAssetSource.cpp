#include "platform/android/AndroidAssetSource.hpp"

#if defined(__ANDROID__)

#include <android/asset_manager.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

#include "core/AssetIndex.hpp"
#include "core/PackTool.hpp"

namespace Supersonic::Android {
namespace {

// Closes what it holds.
struct Asset {
    Asset(AAssetManager* manager, const std::string& name, int mode) : handle(AAssetManager_open(manager, name.c_str(), mode)) {}
    ~Asset() {
        if (handle != nullptr) AAsset_close(handle);
    }
    Asset(const Asset&) = delete;
    Asset& operator=(const Asset&) = delete;
    AAsset* handle;
};

// Exactly `size` bytes from where the asset is, or false.
bool readExactly(AAsset* asset, void* out, std::size_t size) {
    auto* to = static_cast<std::uint8_t*>(out);
    while (size > 0) {
        const std::size_t step = std::min<std::size_t>(size, std::size_t{1} << 20);
        const int got = AAsset_read(asset, to, step);
        if (got <= 0) return false;
        to += got;
        size -= static_cast<std::size_t>(got);
    }
    return true;
}

bool readAsset(AAssetManager* manager, const std::string& name, std::vector<std::uint8_t>& out) {
    out.clear();
    const Asset asset(manager, name, AASSET_MODE_BUFFER);
    if (asset.handle == nullptr) return false;
    const off64_t length = AAsset_getLength64(asset.handle);
    if (length < 0 || static_cast<std::uint64_t>(length) > std::numeric_limits<std::size_t>::max()) return false;
    out.resize(static_cast<std::size_t>(length));
    if (!readExactly(asset.handle, out.data(), out.size())) {
        out.clear();
        return false;
    }
    return true;
}

class ApkAssetSource final : public AssetIO::AssetSource {
public:
    ApkAssetSource(AAssetManager* manager, std::string prefix, AssetIndex index, bool indexed)
        : m_manager(manager), m_prefix(std::move(prefix)), m_index(std::move(index)), m_indexed(indexed) {}

    AssetIO::Info Stat(const std::string& logical) const override {
        AssetIO::Info info;
        if (!logical.empty()) {
            const Asset asset(m_manager, full(logical), AASSET_MODE_UNKNOWN);
            if (asset.handle != nullptr) {
                const off64_t length = AAsset_getLength64(asset.handle);
                info.kind = AssetIO::Kind::File;
                info.size = length > 0 ? static_cast<std::uint64_t>(length) : 0;
                return info;
            }
        }
        if (m_indexed ? m_index.HasFolder(logical) : !directFiles(logical).empty()) info.kind = AssetIO::Kind::Folder;
        return info;
    }

    bool Read(const std::string& logical, std::vector<std::uint8_t>& out, std::string& error) const override {
        out.clear();
        if (!logical.empty() && readAsset(m_manager, full(logical), out)) return true;
        error = "the asset '" + full(logical) + "' cannot be read from the APK";
        return false;
    }

    void ListFiles(const std::string& logical, bool recursive, std::vector<std::string>& out) const override {
        if (m_indexed) {
            m_index.ListFiles(logical, recursive, out);
            return;
        }
        // Without the index, what AAssetDir says: the folder's own files.
        for (const std::string& name : directFiles(logical)) out.push_back(logical.empty() ? name : logical + "/" + name);
    }

    std::string Describe() const override { return "the APK's assets" + (m_prefix.empty() ? std::string() : " under " + m_prefix); }

private:
    std::string full(const std::string& logical) const {
        if (m_prefix.empty()) return logical;
        return logical.empty() ? m_prefix : m_prefix + "/" + logical;
    }

    std::vector<std::string> directFiles(const std::string& logical) const {
        std::vector<std::string> names;
        AAssetDir* folder = AAssetManager_openDir(m_manager, full(logical).c_str());
        if (folder == nullptr) return names;
        while (const char* name = AAssetDir_getNextFileName(folder)) names.emplace_back(name);
        AAssetDir_close(folder);
        return names;
    }

    AAssetManager* m_manager;
    std::string m_prefix;
    AssetIndex m_index;
    bool m_indexed;
};

class ApkPackReader final : public PackReader {
public:
    ApkPackReader(AAssetManager* manager, std::string name, std::uint64_t size) : m_manager(manager), m_name(std::move(name)), m_size(size) {}

    std::uint64_t Size() const override { return m_size; }

    bool ReadAt(std::uint64_t offset, void* out, std::size_t size) const override {
        const Asset asset(m_manager, m_name, AASSET_MODE_RANDOM);
        if (asset.handle == nullptr) return false;
        if (AAsset_seek64(asset.handle, static_cast<off64_t>(offset), SEEK_SET) != static_cast<off64_t>(offset)) return false;
        return readExactly(asset.handle, out, size);
    }

private:
    AAssetManager* m_manager;
    std::string m_name;
    std::uint64_t m_size;
};

} // namespace

std::shared_ptr<const AssetIO::AssetSource> MakeApkAssetSource(AAssetManager* manager, const std::string& prefix, std::string& error) {
    if (manager == nullptr) {
        error = "there is no asset manager";
        return nullptr;
    }
    std::string root;
    if (!AssetIO::LogicalPath(prefix, root)) {
        error = "'" + prefix + "' is not a folder of the APK's assets";
        return nullptr;
    }
    const std::string indexName = root.empty() ? std::string(kAssetIndexName) : root + "/" + kAssetIndexName;
    std::vector<std::uint8_t> bytes;
    AssetIndex index;
    const bool indexed = readAsset(manager, indexName, bytes);
    if (indexed && !AssetIndex::Parse(std::string(bytes.begin(), bytes.end()), index, error)) return nullptr;
    return std::make_shared<const ApkAssetSource>(manager, std::move(root), std::move(index), indexed);
}

std::shared_ptr<const PackReader> OpenApkPackReader(AAssetManager* manager, const std::string& asset, std::string& error) {
    if (manager == nullptr) {
        error = "there is no asset manager";
        return nullptr;
    }
    const Asset handle(manager, asset, AASSET_MODE_RANDOM);
    const off64_t length = handle.handle != nullptr ? AAsset_getLength64(handle.handle) : -1;
    if (length < 0) {
        error = "there is no asset '" + asset + "' in the APK";
        return nullptr;
    }
    return std::make_shared<const ApkPackReader>(manager, asset, static_cast<std::uint64_t>(length));
}

} // namespace Supersonic::Android

#endif

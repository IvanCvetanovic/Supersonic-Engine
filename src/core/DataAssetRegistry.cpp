#include "core/DataAssetRegistry.hpp"
#include "core/AssetIO.hpp"

#include "core/Log.hpp"

#include <entt/entt.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <utility>

namespace Supersonic {

namespace {

// The same type with the same fields in the same order: one record's values can be written into the other's.
bool sameShape(const DataAsset& a, const DataAsset& b) {
    return a.type == b.type &&
           std::equal(a.fields.begin(), a.fields.end(), b.fields.begin(), b.fields.end(),
                      [](const DataAsset::Field& x, const DataAsset::Field& y) { return x.name == y.name; });
}

}  // namespace

DataAssetRegistry& DataAssetRegistry::For(entt::registry& registry) {
    auto& context = registry.ctx();
    if (auto* found = context.find<DataAssetRegistry>()) return *found;
    return context.emplace<DataAssetRegistry>();
}

DataAssetRegistry* DataAssetRegistry::Find(entt::registry& registry) { return registry.ctx().find<DataAssetRegistry>(); }

const DataAssetRegistry* DataAssetRegistry::Find(const entt::registry& registry) { return registry.ctx().find<DataAssetRegistry>(); }

bool DataAssetRegistry::read(const std::string& path, Entry& entry, DataAsset& out) {
    entry.problems.clear();
    const std::unique_ptr<std::istream> file = AssetIO::Open(path, std::ios::binary);
    if (!file) {
        entry.problems.push_back("it cannot be opened");
        SUPERSONIC_LOG_ERROR("Data") << path << ": " << entry.problems.front() << "." << std::endl;
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(*file)), std::istreambuf_iterator<char>());
    DataParse parsed = ParseDataAsset(text, out);
    if (!parsed.ok) {
        entry.problems.push_back(parsed.error);
        SUPERSONIC_LOG_ERROR("Data") << path << ": " << parsed.error << "." << std::endl;
        return false;
    }
    entry.problems = std::move(parsed.warnings);
    for (const std::string& warning : entry.problems) SUPERSONIC_LOG_WARN("Data") << path << ": " << warning << "." << std::endl;
    out.path = path;
    return true;
}

const DataAsset* DataAssetRegistry::Get(const std::string& path) {
    const std::string key = AssetDatabase::NormalisePath(path);
    if (key.empty()) return nullptr;
    Entry& entry = m_entries[key];
    if (!entry.asset) {
        // A failure is kept: the same file would fail the same way, and say so once a call. It is looked at again when the file is
        // reported changed (Reload) or a type was registered since.
        if (entry.failed && entry.failedAt == DataTypes::Generation()) return nullptr;
        DataAsset record;
        if (!read(key, entry, record)) {
            entry.failed = true;
            entry.failedAt = DataTypes::Generation();
            return nullptr;
        }
        entry.failed = false;
        entry.asset = std::make_unique<DataAsset>(std::move(record));
    }
    if (!entry.used) {
        entry.used = true;
        m_used.push_back({key, DataContentHash(*entry.asset)});
    }
    return entry.asset.get();
}

const DataAsset* DataAssetRegistry::Get(const AssetLink& ref) {
    AssetLink resolved = ref;
    ResolveAssetLink(resolved);
    return resolved.path.empty() ? nullptr : Get(resolved.path);
}

bool DataAssetRegistry::Reload(const std::string& path) {
    const std::string key = AssetDatabase::NormalisePath(path);
    const auto found = m_entries.find(key);
    if (found == m_entries.end()) return false;
    if (m_frozen) {
        if (m_refused.insert(key).second) {
            SUPERSONIC_LOG_WARN("Data") << key << " changed, and this run is recorded or replayed: it keeps what it read. Restart to take the change." << std::endl;
        }
        return false;
    }
    Entry& entry = found->second;
    DataAsset record;
    if (!read(key, entry, record)) {
        if (!entry.asset) entry.failed = true;
        entry.failedAt = DataTypes::Generation();
        return false;
    }
    entry.failed = false;
    if (entry.asset) {
        // A game may hold a field's DataValue (DataAsset::Find), so the values are written into the fields that are there. A record of another shape (another type, or a
        // schema registered again) has other fields, and the old ones are kept: a held pointer reads the last values it had.
        if (sameShape(*entry.asset, record)) {
            for (std::size_t i = 0; i < record.fields.size(); ++i) entry.asset->fields[i].value = std::move(record.fields[i].value);
        } else {
            entry.retired.push_back(std::move(entry.asset->fields));
            *entry.asset = std::move(record);
        }
    } else {
        entry.asset = std::make_unique<DataAsset>(std::move(record));
    }
    return true;
}

std::vector<std::string> DataAssetRegistry::Paths() const {
    std::vector<std::string> paths;
    paths.reserve(m_entries.size());
    for (const auto& [path, entry] : m_entries) paths.push_back(path);
    return paths;
}

bool DataAssetRegistry::Failed(const std::string& path) const {
    const auto found = m_entries.find(AssetDatabase::NormalisePath(path));
    return found != m_entries.end() && !found->second.asset && found->second.failed;
}

std::vector<std::string> DataAssetRegistry::Problems(const std::string& path) const {
    const auto found = m_entries.find(AssetDatabase::NormalisePath(path));
    return found == m_entries.end() ? std::vector<std::string>{} : found->second.problems;
}

}  // namespace Supersonic

#pragma once

// The data assets a world has read (card HU16), kept in the registry's context so that a scene load does not drop them.
//
// A game asks by path or by AssetLink and gets the same record every time. A record is the game's to read and never to
// change; when the editor's watcher reports the file changed, the record is read again IN PLACE, so a pointer a game
// holds sees the new values, a pointer to a field's DataValue (DataAsset::Find) included while the type keeps its fields
// (a change of type or a schema registered again leaves the old pointer reading what it last had). A pointer into a
// string value's characters is not kept. A run that is being recorded or replayed freezes the registry: what was read is what the
// whole run computes with, and the recording says what it held (core/RecordingSession.cpp).

#include "core/DataAsset.hpp"

#include <entt/entity/fwd.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace Supersonic {

// A file the run read, and the content hash of the record it gave.
struct DataUse {
    std::string path;
    std::uint64_t hash{0};
};

class DataAssetRegistry {
public:
    DataAssetRegistry() = default;
    // Not copied: the records' addresses are what games hold. (std::map would claim it could be, and the registry's context
    // would then try.)
    DataAssetRegistry(const DataAssetRegistry&) = delete;
    DataAssetRegistry& operator=(const DataAssetRegistry&) = delete;
    DataAssetRegistry(DataAssetRegistry&&) = default;
    DataAssetRegistry& operator=(DataAssetRegistry&&) = default;

    // The world's registry, made on the first call.
    static DataAssetRegistry& For(entt::registry& registry);
    // The world's registry if anything has made one, else null.
    static DataAssetRegistry* Find(entt::registry& registry);
    static const DataAssetRegistry* Find(const entt::registry& registry);

    // The record of the file at `path`, read on the first call. Null, with the reason logged once, for a file that cannot
    // be read; that is kept until the file is reported changed (Reload) or a type is registered.
    const DataAsset* Get(const std::string& path);
    // The same for a reference: the file its GUID names now, else its path.
    const DataAsset* Get(const AssetLink& ref);

    // The file at `path` changed. Nothing for one nobody has asked for; refused, with a warning, while frozen. True when the
    // file was read again; a file that no longer parses keeps the record it had.
    bool Reload(const std::string& path);

    void Freeze() { m_frozen = true; }
    bool Frozen() const { return m_frozen; }

    // Every file the run read, in the order it first read them.
    const std::vector<DataUse>& Used() const { return m_used; }
    // Every file asked for, read or not, for a watcher.
    std::vector<std::string> Paths() const;
    // True for a file that was asked for and could not be read.
    bool Failed(const std::string& path) const;
    // What the last read of `path` said: the warnings, or the error. Empty for a file never asked for.
    std::vector<std::string> Problems(const std::string& path) const;

private:
    struct Entry {
        std::unique_ptr<DataAsset> asset;   // null while the file has not been read
        std::vector<std::vector<DataAsset::Field>> retired;   // fields a reload of another shape replaced, still pointed at
        bool used{false};                   // handed to a caller, and so in m_used
        bool failed{false};
        std::uint64_t failedAt{0};          // DataTypes::Generation() at the failure
        std::vector<std::string> problems;
    };

    bool read(const std::string& path, Entry& entry, DataAsset& out);

    std::map<std::string, Entry> m_entries;
    std::vector<DataUse> m_used;
    std::set<std::string> m_refused;   // files a frozen registry has already said it would not read
    bool m_frozen{false};
};

}  // namespace Supersonic

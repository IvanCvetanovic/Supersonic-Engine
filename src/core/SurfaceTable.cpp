#include "core/SurfaceTable.hpp"
#include "core/AssetIO.hpp"

#include "core/AtomicFile.hpp"
#include "core/Json.hpp"
#include "core/JsonWriter.hpp"
#include "core/Log.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <utility>

namespace Supersonic {

namespace {

constexpr uint32_t kLastId = std::numeric_limits<SurfaceId>::max();

const SurfaceEntry& builtInDefault() {
    static const SurfaceEntry entry{kDefaultSurface, "default", {}, {}, {}, {}, 0.0f};
    return entry;
}

// The optional path `key` of an entry: absent leaves `out` empty, anything but a string is refused.
bool readPath(const Json::Value& item, const char* key, std::string& out, std::string& error) {
    if (!item.Has(key)) return true;
    if (!item[key].IsString()) {
        error = std::string(key) + " is not text";
        return false;
    }
    out = item[key].AsString();
    return true;
}

bool byId(const SurfaceEntry& entry, SurfaceId id) { return entry.id < id; }

} // namespace

bool SurfaceTable::Parse(const std::string& text, SurfaceTable& out, std::string& error) {
    Json::Value root;
    std::string why;
    if (!Json::Parse(text, root, why)) {
        error = "not JSON: " + why;
        return false;
    }
    if (!root.IsObject()) {
        error = "a surface table is a JSON object";
        return false;
    }
    if (root.Has("Version") && (!root["Version"].IsNumber() || root["Version"].AsNumber() != static_cast<double>(kVersion))) {
        error = "unsupported Version (this engine reads " + std::to_string(kVersion) + ")";
        return false;
    }
    if (!root.Has("Surfaces") || !root["Surfaces"].IsArray()) {
        error = "Surfaces must be an array";
        return false;
    }

    SurfaceTable table;
    std::size_t index = 0;
    for (const Json::Value& item : root["Surfaces"].AsArray()) {
        const std::string where = "surface " + std::to_string(index++);
        const auto refuse = [&error, &where](const std::string& reason) {
            error = where + ": " + reason;
            return false;
        };
        if (!item.IsObject()) return refuse("not an object");
        if (!item.Has("Id") || !item["Id"].IsNumber()) return refuse("it has no Id");
        const double id = item["Id"].AsNumber();
        if (!(id >= 0.0 && id <= static_cast<double>(kLastId) && std::floor(id) == id)) return refuse("an Id is a whole number from 0 to " + std::to_string(kLastId));

        SurfaceEntry entry;
        entry.id = static_cast<SurfaceId>(id);
        if (table.Find(entry.id) != nullptr) return refuse("the Id " + std::to_string(entry.id) + " is used twice");
        if (!item.Has("Name") || !item["Name"].IsString() || item["Name"].AsString().empty()) return refuse("it has no Name");
        entry.name = item["Name"].AsString();
        if (table.Named(entry.name) != nullptr) return refuse("the Name \"" + entry.name + "\" is used twice");

        std::string reason;
        if (!readPath(item, "ImpactEffect", entry.impactEffect, reason) || !readPath(item, "Decal", entry.decal, reason) ||
            !readPath(item, "FootstepCue", entry.footstepCue, reason) || !readPath(item, "ImpactCue", entry.impactCue, reason)) {
            return refuse(reason);
        }
        if (item.Has("Penetration")) {
            const Json::Value& penetration = item["Penetration"];
            if (!penetration.IsNumber() || std::isnan(penetration.AsNumber())) return refuse("Penetration is not a number");
            // A literal like 1e999 reads as infinity: held to a number a float keeps.
            entry.penetration = static_cast<float>(std::clamp(penetration.AsNumber(), 0.0, 1.0e9));
        }
        if (item.Has("DecalSize")) {
            const Json::Value& size = item["DecalSize"];
            if (!size.IsNumber() || std::isnan(size.AsNumber())) return refuse("DecalSize is not a number");
            entry.decalSize = static_cast<float>(std::clamp(size.AsNumber(), 0.0, 1.0e9));
        }
        if (item.Has("DecalTicks")) {
            const Json::Value& ticks = item["DecalTicks"];
            const double count = ticks.IsNumber() ? ticks.AsNumber() : -1.0;
            if (!(count >= 0.0 && count <= 4294967295.0 && std::floor(count) == count)) return refuse("DecalTicks is a whole number of ticks");
            entry.decalTicks = static_cast<std::uint32_t>(count);
        }
        if (!table.Set(entry)) return refuse("it could not be added");
    }
    out = std::move(table);
    return true;
}

std::string SurfaceTable::ToJson() const {
    Json::Writer writer;
    writer.BeginObject();
    writer.Key("Version").Int(kVersion);
    writer.Key("Surfaces").BeginArray();
    for (const SurfaceEntry& entry : m_entries) {
        writer.BeginObject();
        writer.Key("Id").Int(entry.id);
        writer.Key("Name").String(entry.name);
        const auto path = [&writer](const char* key, const std::string& value) {
            if (!value.empty()) writer.Key(key).String(value);
        };
        path("ImpactEffect", entry.impactEffect);
        path("Decal", entry.decal);
        path("FootstepCue", entry.footstepCue);
        path("ImpactCue", entry.impactCue);
        if (entry.penetration != 0.0f) writer.Key("Penetration").Float(entry.penetration);
        if (entry.decalSize != 0.0f) writer.Key("DecalSize").Float(entry.decalSize);
        if (entry.decalTicks != 0u) writer.Key("DecalTicks").Int(entry.decalTicks);
        writer.EndObject();
    }
    writer.EndArray();
    writer.EndObject();
    return writer.Take();
}

const SurfaceEntry* SurfaceTable::Find(SurfaceId id) const {
    const auto found = std::lower_bound(m_entries.begin(), m_entries.end(), id, &byId);
    return found != m_entries.end() && found->id == id ? &*found : nullptr;
}

const SurfaceEntry& SurfaceTable::Get(SurfaceId id) const {
    if (const SurfaceEntry* entry = Find(id)) return *entry;
    if (const SurfaceEntry* zero = Find(kDefaultSurface)) return *zero;
    return builtInDefault();
}

const SurfaceEntry* SurfaceTable::Named(std::string_view name) const {
    for (const SurfaceEntry& entry : m_entries) {
        if (entry.name == name) return &entry;
    }
    return nullptr;
}

bool SurfaceTable::Set(const SurfaceEntry& entry) {
    if (entry.name.empty()) return false;
    const SurfaceEntry* other = Named(entry.name);
    if (other != nullptr && other->id != entry.id) return false;
    const auto at = std::lower_bound(m_entries.begin(), m_entries.end(), entry.id, &byId);
    if (at != m_entries.end() && at->id == entry.id) *at = entry;
    else m_entries.insert(at, entry);
    return true;
}

const SurfaceEntry* SurfaceTable::Add(const std::string& name) {
    if (name.empty() || Named(name) != nullptr) return nullptr;
    // The lowest free id from 1: the entries are sorted by id, so the first gap.
    uint32_t free = 1;
    for (const SurfaceEntry& entry : m_entries) {
        if (entry.id == free) ++free;
    }
    if (free > kLastId) return nullptr;
    SurfaceEntry entry;
    entry.id = static_cast<SurfaceId>(free);
    entry.name = name;
    Set(entry);
    return Find(entry.id);
}

bool SurfaceTable::Remove(SurfaceId id) {
    const auto at = std::lower_bound(m_entries.begin(), m_entries.end(), id, &byId);
    if (at == m_entries.end() || at->id != id) return false;
    m_entries.erase(at);
    return true;
}

// ---- the library ------------------------------------------------------------------------------------------------------------------------

SurfaceLibrary& SurfaceLibrary::For(entt::registry& registry) {
    if (auto* found = registry.ctx().find<SurfaceLibrary>()) return *found;
    return registry.ctx().emplace<SurfaceLibrary>();
}

const SurfaceEntry& SurfaceLibrary::Lookup(entt::registry& registry, SurfaceId id) { return For(registry).Table().Get(id); }

void SurfaceLibrary::SetPath(std::string path) {
    if (path == m_path) return;
    m_path = std::move(path);
    Reload();
}

void SurfaceLibrary::Reload() {
    m_table = SurfaceTable{};
    m_error.clear();
    m_loaded = false;
    m_fromFile = false;
}

SurfaceTable& SurfaceLibrary::Table() {
    load();
    return m_table;
}

const std::string& SurfaceLibrary::Error() {
    load();
    return m_error;
}

void SurfaceLibrary::load() {
    if (m_loaded) return;
    m_loaded = true;   // once, whatever it says: a failure is remembered and said once

    if (m_path == kDefaultPath && !AssetIO::Exists(m_path)) return;   // most games have no table
    const std::unique_ptr<std::istream> file = AssetIO::Open(m_path, std::ios::binary);
    if (!file) {
        m_error = "No surface table at '" + m_path + "'.";
    } else {
        std::ostringstream text;
        text << file->rdbuf();
        std::string why;
        if (SurfaceTable::Parse(text.str(), m_table, why)) m_fromFile = true;
        else m_error = "The surface table '" + m_path + "' is not usable: " + why;
    }
    if (!m_error.empty()) SUPERSONIC_LOG_WARN("Surfaces") << m_error << std::endl;
}

bool SurfaceLibrary::CanSave() {
    load();
    if (m_fromFile) return true;
    std::error_code ec;
    return !std::filesystem::exists(m_path, ec) || std::filesystem::is_directory(m_path, ec);   // a folder is refused by the write itself
}

bool SurfaceLibrary::Save(std::string& error) {
    if (!CanSave()) {
        error = "'" + m_path + "' is not what the table was read from, so it is not written over: fix or remove the file, then Reload";
        SUPERSONIC_LOG_WARN("Surfaces") << error << std::endl;
        return false;
    }
    std::error_code ec;
    const std::filesystem::path path(m_path);
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    bool written = false;
    if (!std::filesystem::is_directory(path, ec)) {
        AtomicFile file(m_path);
        if (file.IsOpen()) {
            file.Stream() << m_table.ToJson() << '\n';
            written = file.Commit();
        }
    }
    if (!written) {
        error = "cannot write '" + m_path + "'";
        SUPERSONIC_LOG_WARN("Surfaces") << error << std::endl;
        return false;
    }
    m_error.clear();   // what is on disk is what is in memory now
    m_fromFile = true;
    return true;
}

} // namespace Supersonic

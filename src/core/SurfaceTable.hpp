#pragma once

// THE SURFACE TABLE (HP14): what each surface number (core/SurfaceId.hpp) means to the game, one JSON file:
//
//   { "Version": 1, "Surfaces": [
//       { "Id": 1, "Name": "metal", "ImpactEffect": "assets/prefabs/sparks.prefab", "Decal": "assets/materials/scratch.material",
//         "FootstepCue": "assets/cues/step_metal.cue", "ImpactCue": "assets/cues/hit_metal.cue", "Penetration": 0.2, "DecalSize": 0.2, "DecalTicks": 3600 } ] }
//
// NOTHING HERE ACTS ON A HIT. A game reads the entry for the number a query or a contact gave it and makes its own calls (Effects::Play for the prefab, the presentation cue queue for a cue,
// core/Decals.hpp for the decal), or asks for the weapon kit, whose `WeaponEffects::Impact` makes all three (core/WeaponEffects.hpp). Nothing here is random, clocked or hashed. Penetration is a number the game authored; a rule that uses it keeps what
// follows in its own hashed state.
//
// STRICT, like a cue: a file that is not JSON or not an object, another Version, no Surfaces array, an entry without a whole-number Id in 0..65535 or with an Id or Name another entry has, an
// empty Name, or a path that is not text or a Penetration that is not a number, is refused WHOLE: a half-read table would be one surface silently being another. A negative Penetration is 0;
// keys it does not know are ignored; the four paths are optional.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <entt/entt.hpp>

#include "core/SurfaceId.hpp"

namespace Supersonic {

struct SurfaceEntry {
    SurfaceId id{kDefaultSurface};
    std::string name;
    std::string impactEffect;   // a prefab, for Effects::Play
    std::string decal;          // a material
    std::string footstepCue;    // a .cue
    std::string impactCue;      // a .cue
    float penetration{0.0f};    // never below 0
    float decalSize{0.0f};      // the decal's side in metres; 0: the pool's (HP4)
    std::uint32_t decalTicks{0};// and its life in ticks; 0: the pool's

    bool operator==(const SurfaceEntry&) const = default;
};

class SurfaceTable {
public:
    static constexpr int kVersion = 1;

    // False and `error` set, `out` untouched, for a text that is refused.
    static bool Parse(const std::string& text, SurfaceTable& out, std::string& error);
    std::string ToJson() const;

    // Sorted by id.
    const std::vector<SurfaceEntry>& Entries() const { return m_entries; }

    // The entry of an id, or null.
    const SurfaceEntry* Find(SurfaceId id) const;
    // The entry of an id; else the table's entry 0; else the built-in one, whose name is "default". Never fails, so a game reads it without asking.
    const SurfaceEntry& Get(SurfaceId id) const;
    const SurfaceEntry* Named(std::string_view name) const;

    // Puts an entry in, replacing the one with its id. False, and nothing changed, for an empty name or a name another id has.
    bool Set(const SurfaceEntry& entry);
    // A new entry called `name` with the lowest id from 1 that is free. Null for a name that cannot be taken (empty, or in use) or when every id is.
    const SurfaceEntry* Add(const std::string& name);
    bool Remove(SurfaceId id);

private:
    std::vector<SurfaceEntry> m_entries;
};

// The table the game is reading, in the registry's context: the file is read on first use and again on Reload. A file that cannot be used leaves the table empty and says why, once. A MISSING
// default file is silent, because most games have no surfaces. The path is not stored in a scene or a manifest: a game that keeps its table elsewhere says so with SetPath.
class SurfaceLibrary {
public:
    // Under assets/materials, one of the folders an export copies (core/ExportPreset.hpp), so a packaged game has its table.
    static constexpr const char* kDefaultPath = "assets/materials/default.surfaces";

    static SurfaceLibrary& For(entt::registry& registry);
    // For(registry).Table().Get(id): what a hit's surface means.
    static const SurfaceEntry& Lookup(entt::registry& registry, SurfaceId id);

    const std::string& Path() const { return m_path; }
    // Another file, read the next time the table is asked for. Nothing happens for the same path.
    void SetPath(std::string path);

    SurfaceTable& Table();
    // Read the file again, edits in memory included in what is dropped.
    void Reload();
    // Why the table is empty, "" when it came from the file or there is no default file.
    const std::string& Error();
    // Whether Save may write. False when a file is at Path() that the table was not read from (or written to): one that was refused or could not be read, or one put there after it was found
    // missing. Writing over it would cost whatever it holds. Fix or remove it and Reload.
    bool CanSave();
    // Writes the table to Path(), atomically, making the folder. False and `error` set when it cannot, or may not (CanSave).
    bool Save(std::string& error);

private:
    void load();

    std::string m_path{kDefaultPath};
    SurfaceTable m_table;
    std::string m_error;
    bool m_loaded{false};
    bool m_fromFile{false};   // the table was read from m_path, or written to it
};

} // namespace Supersonic

#pragma once

// One data asset (card HU16): a typed record read from a `.dataasset` file,
//
//     { "type": "unit", "fields": { "health": 100, "speed": 2.5, "target": 42,
//                                   "icon": { "guid": "...", "path": "assets/textures/archer.png" } } }
//
// A field the file does not mention keeps the type's default, so adding a field to a type is safe for files already
// written. A game reads an asset through DataAssetRegistry and never changes it.

#include "core/DataSchema.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace Supersonic {

struct DataAsset {
    struct Field {
        std::string name;
        DataValue value;

        bool operator==(const Field&) const = default;
    };

    std::string type;
    std::string path;            // where it was read from; empty for one made in memory
    std::vector<Field> fields;   // one per field of the type, in the type's order

    const DataValue* Find(const std::string& name) const;

    // The field's value when it holds a T, else `fallback`.
    template <typename T>
    T Get(const std::string& name, T fallback = T{}) const {
        const DataValue* value = Find(name);
        if (value == nullptr) return fallback;
        const T* held = std::get_if<T>(value);
        return held == nullptr ? fallback : *held;
    }
};

// A record of the type with every field at its default.
DataAsset DefaultDataAsset(const DataSchema& schema);

// What reading a file says. Errors (the record is not usable): not JSON, a key given twice, no "type", a type nobody
// registered, "fields" that is not an object. Warnings (the record is usable, the field keeps its default): a field the
// type does not have, a value of the wrong kind.
struct DataParse {
    bool ok{false};
    std::string error;
    std::vector<std::string> warnings;
};
DataParse ParseDataAsset(const std::string& text, DataAsset& out);

// The file's text. Every field is written, floats as the shortest text that reads back as the same float.
std::string WriteDataAsset(const DataAsset& asset);

// What the run computed with: the type name and every field sorted by name with its kind and value bits. Line endings,
// spacing, key order, the order a type lists its fields in and the path an asset reference happened to have (when it
// has a GUID) do not move it.
std::uint64_t DataContentHash(const DataAsset& asset);

// --- a C++ struct as a data type ------------------------------------------------------------------------------------

namespace detail {

template <typename C>
struct DataBinding {
    std::string type;
    std::function<void(const DataAsset&, C&)> fill;
};

template <typename C>
DataBinding<C>& DataBindingOf() {
    static DataBinding<C> binding;
    return binding;
}

template <typename T>
inline constexpr bool kIsDataValue = std::is_same_v<T, bool> || std::is_same_v<T, int> || std::is_same_v<T, float> || std::is_same_v<T, std::string> ||
                                     std::is_same_v<T, glm::vec2> || std::is_same_v<T, glm::vec3> || std::is_same_v<T, glm::vec4> ||
                                     std::is_same_v<T, EntityRef> || std::is_same_v<T, AssetLink>;

}  // namespace detail

// Registers a type from the fields of a C++ struct, the defaults taken from a default-constructed `C`:
//
//     RegisterDataType<UnitStats>("unit", Field("health", &UnitStats::health), Field("speed", &UnitStats::speed));
//
// False, registering nothing, for what DataTypes::Register refuses.
template <typename C, typename... Ts>
[[nodiscard]] bool RegisterDataType(std::string type, ComponentFields::FieldOf<C, Ts>... fields) {
    static_assert((detail::kIsDataValue<Ts> && ...),
                  "RegisterDataType: a field type cannot be held. Supported: bool, int, float, std::string, glm::vec2, "
                  "glm::vec3, glm::vec4, EntityRef, AssetLink.");
    const C defaults{};
    DataSchema schema;
    schema.type = type;
    (schema.fields.push_back(DataField{fields.name, DataValue(defaults.*(fields.member))}), ...);
    if (!DataTypes::Register(std::move(schema))) return false;

    detail::DataBinding<C>& binding = detail::DataBindingOf<C>();
    binding.type = std::move(type);
    binding.fill = [fields...](const DataAsset& asset, C& out) {
        ((out.*(fields.member) = asset.Get<Ts>(fields.name, out.*(fields.member))), ...);
    };
    return true;
}

// The record as a `C`, or nothing when `C` was not registered or the asset is of another type.
template <typename C>
std::optional<C> ReadData(const DataAsset& asset) {
    const detail::DataBinding<C>& binding = detail::DataBindingOf<C>();
    if (binding.type.empty() || binding.type != asset.type) return std::nullopt;
    C out{};
    binding.fill(asset, out);
    return out;
}

}  // namespace Supersonic

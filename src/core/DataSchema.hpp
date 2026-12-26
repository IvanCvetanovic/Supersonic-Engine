#pragma once

// The shape of a data asset (card HU16): a type name and a list of named, typed fields with defaults.
//
// A run-time object with no C++ type in it, so that a type can be made from a list in C++ (RegisterDataType, in
// core/DataAsset.hpp) or, later, from a description a script or a file gives (HU1's script-defined components),
// with the same codec, registry and editor behind it.

#include "core/AssetLink.hpp"
#include "core/ComponentFields.hpp"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace Supersonic {

// What a field holds. The order is the order of DataValue's alternatives: KindOf is the index.
enum class DataKind : std::uint8_t { Bool, Int, Float, String, Vec2, Vec3, Vec4, Entity, Asset };

using DataValue = std::variant<bool, int, float, std::string, glm::vec2, glm::vec3, glm::vec4, EntityRef, AssetLink>;

inline DataKind KindOf(const DataValue& value) { return static_cast<DataKind>(value.index()); }

struct DataField {
    std::string name;
    DataValue defaultValue;
};

struct DataSchema {
    std::string type;
    std::vector<DataField> fields;

    // The index of the field called `name`, or -1.
    int IndexOf(const std::string& name) const;
};

// The types a data file may name, process-wide like the components' codecs: a type does not change meaning between
// scenes. Register once at start-up (a layer's OnAttach is early enough: nothing is read before a game asks).
namespace DataTypes {

// False, and nothing registered: an empty type name, no fields, an empty or repeated field name, or a type that is
// already registered (call Unregister first to replace one).
bool Register(DataSchema schema);
// The registered type, or null. The pointer stays good until that type is unregistered or Clear is called.
const DataSchema* Find(const std::string& type);
std::vector<std::string> Names();   // sorted
bool Unregister(const std::string& type);
void Clear();
// Bumps on every change, so a cache that remembered "no such type" knows to look again.
std::uint64_t Generation();

}  // namespace DataTypes

}  // namespace Supersonic

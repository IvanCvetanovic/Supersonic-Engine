#include "core/DataSchema.hpp"

#include <map>
#include <utility>

namespace Supersonic {

int DataSchema::IndexOf(const std::string& name) const {
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (fields[i].name == name) return static_cast<int>(i);
    }
    return -1;
}

namespace DataTypes {
namespace {

struct Store {
    std::map<std::string, DataSchema> types;   // a node stays where it is until it is erased, which is what Find promises
    std::uint64_t generation{0};
};

Store& store() {
    static Store types;
    return types;
}

}  // namespace

bool Register(DataSchema schema) {
    if (schema.type.empty() || schema.fields.empty()) return false;
    for (std::size_t i = 0; i < schema.fields.size(); ++i) {
        // IndexOf finds the FIRST of a name, so a second copy of it does not find itself.
        if (schema.fields[i].name.empty() || schema.IndexOf(schema.fields[i].name) != static_cast<int>(i)) return false;
    }
    const std::string type = schema.type;
    if (!store().types.emplace(type, std::move(schema)).second) return false;
    ++store().generation;
    return true;
}

const DataSchema* Find(const std::string& type) {
    const auto it = store().types.find(type);
    return it == store().types.end() ? nullptr : &it->second;
}

std::vector<std::string> Names() {
    std::vector<std::string> names;
    names.reserve(store().types.size());
    for (const auto& [name, schema] : store().types) names.push_back(name);
    return names;
}

bool Unregister(const std::string& type) {
    if (store().types.erase(type) == 0) return false;
    ++store().generation;
    return true;
}

void Clear() {
    if (store().types.empty()) return;
    store().types.clear();
    ++store().generation;
}

std::uint64_t Generation() { return store().generation; }

}  // namespace DataTypes

}  // namespace Supersonic

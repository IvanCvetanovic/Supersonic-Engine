#include "core/DataAsset.hpp"

#include "core/Json.hpp"
#include "core/JsonWriter.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace Supersonic {

const DataValue* DataAsset::Find(const std::string& name) const {
    for (const Field& field : fields) {
        if (field.name == name) return &field.value;
    }
    return nullptr;
}

DataAsset DefaultDataAsset(const DataSchema& schema) {
    DataAsset asset;
    asset.type = schema.type;
    asset.fields.reserve(schema.fields.size());
    for (const DataField& field : schema.fields) asset.fields.push_back({field.name, field.defaultValue});
    return asset;
}

namespace {

// A number that a float holds: 1e300 reads as a double and would become infinity.
bool floatOf(const Json::Value& node, float& out) {
    if (!node.IsNumber()) return false;
    const float value = static_cast<float>(node.AsNumber());
    if (!std::isfinite(value)) return false;
    out = value;
    return true;
}

template <typename Vec>
bool vectorOf(const Json::Value& node, Vec& out, int count) {
    if (!node.IsArray() || node.AsArray().size() != static_cast<std::size_t>(count)) return false;
    Vec read = out;
    for (int i = 0; i < count; ++i) {
        if (!floatOf(node.AsArray()[static_cast<std::size_t>(i)], read[i])) return false;
    }
    out = read;
    return true;
}

bool assetLinkOf(const Json::Value& node, AssetLink& out) {
    if (node.IsString()) {
        out = AssetLink{{}, node.AsString()};
        return true;
    }
    if (!node.IsObject()) return false;
    AssetLink read;
    for (const std::string& key : node.OrderedKeys()) {
        if ((key != "guid" && key != "path") || !node[key].IsString()) return false;
        (key == "guid" ? read.guid : read.path) = node[key].AsString();
    }
    out = std::move(read);
    return true;
}

// The JSON `node` into `value`, which keeps the kind it holds. False, leaving it, with `wanted` saying what was expected.
bool readValue(const Json::Value& node, DataValue& value, const char*& wanted) {
    switch (KindOf(value)) {
        case DataKind::Bool:
            wanted = "true or false";
            if (!node.IsBool()) return false;
            value = node.AsBool();
            return true;
        case DataKind::Int: {
            wanted = "a whole number";
            if (!node.IsNumber()) return false;
            const double number = node.AsNumber();
            if (number != std::floor(number) || number < std::numeric_limits<int>::min() || number > std::numeric_limits<int>::max()) return false;
            value = static_cast<int>(number);
            return true;
        }
        case DataKind::Float: {
            wanted = "a number a float holds";
            float read = 0.0f;
            if (!floatOf(node, read)) return false;
            value = read;
            return true;
        }
        case DataKind::String:
            wanted = "a string";
            if (!node.IsString()) return false;
            value = node.AsString();
            return true;
        case DataKind::Vec2:
            wanted = "a list of 2 numbers";
            return vectorOf(node, std::get<glm::vec2>(value), 2);
        case DataKind::Vec3:
            wanted = "a list of 3 numbers";
            return vectorOf(node, std::get<glm::vec3>(value), 3);
        case DataKind::Vec4:
            wanted = "a list of 4 numbers";
            return vectorOf(node, std::get<glm::vec4>(value), 4);
        case DataKind::Entity: {
            wanted = "an entity id, a whole number from 0";
            if (!node.IsNumber()) return false;
            const double number = node.AsNumber();
            const EntityIds::Id id = asId(number);
            if (id == EntityIds::kNone && number != 0.0) return false;
            value = EntityRef{id};
            return true;
        }
        case DataKind::Asset:
            wanted = "a path, or an object with a guid and a path";
            return assetLinkOf(node, std::get<AssetLink>(value));
    }
    wanted = "a known kind";
    return false;
}

void writeValue(Json::Writer& out, const DataValue& value) {
    switch (KindOf(value)) {
        case DataKind::Bool: out.Bool(std::get<bool>(value)); return;
        case DataKind::Int: out.Int(std::get<int>(value)); return;
        case DataKind::Float: out.Float(std::get<float>(value)); return;
        case DataKind::String: out.String(std::get<std::string>(value)); return;
        case DataKind::Vec2: {
            const glm::vec2& v = std::get<glm::vec2>(value);
            out.BeginArray(Json::Writer::Layout::Inline).Float(v.x).Float(v.y).EndArray();
            return;
        }
        case DataKind::Vec3: {
            const glm::vec3& v = std::get<glm::vec3>(value);
            out.BeginArray(Json::Writer::Layout::Inline).Float(v.x).Float(v.y).Float(v.z).EndArray();
            return;
        }
        case DataKind::Vec4: {
            const glm::vec4& v = std::get<glm::vec4>(value);
            out.BeginArray(Json::Writer::Layout::Inline).Float(v.x).Float(v.y).Float(v.z).Float(v.w).EndArray();
            return;
        }
        case DataKind::Entity: out.Int(static_cast<long long>(std::get<EntityRef>(value).id)); return;
        case DataKind::Asset: {
            const AssetLink& ref = std::get<AssetLink>(value);
            out.BeginObject().Key("guid").String(ref.guid).Key("path").String(ref.path).EndObject();
            return;
        }
    }
}

// FNV-1a, fed byte by byte in one order, so that two machines that read the same record compute the same number.
class Fold {
public:
    void Byte(std::uint8_t byte) {
        m_hash ^= byte;
        m_hash *= 1099511628211ull;
    }
    void Number(std::uint64_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) Byte(static_cast<std::uint8_t>(value >> (8 * i)));
    }
    void Text(const std::string& text) {
        Number(text.size(), 8);
        for (const char c : text) Byte(static_cast<std::uint8_t>(c));
    }
    void Float(float value) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        Number(bits, 4);
    }
    std::uint64_t Result() const { return m_hash; }

private:
    std::uint64_t m_hash{14695981039346656037ull};
};

void foldValue(Fold& fold, const DataValue& value) {
    fold.Byte(static_cast<std::uint8_t>(KindOf(value)));
    switch (KindOf(value)) {
        case DataKind::Bool: fold.Byte(std::get<bool>(value) ? 1 : 0); return;
        case DataKind::Int: fold.Number(static_cast<std::uint32_t>(std::get<int>(value)), 4); return;
        case DataKind::Float: fold.Float(std::get<float>(value)); return;
        case DataKind::String: fold.Text(std::get<std::string>(value)); return;
        case DataKind::Vec2: {
            const glm::vec2& v = std::get<glm::vec2>(value);
            fold.Float(v.x);
            fold.Float(v.y);
            return;
        }
        case DataKind::Vec3: {
            const glm::vec3& v = std::get<glm::vec3>(value);
            fold.Float(v.x);
            fold.Float(v.y);
            fold.Float(v.z);
            return;
        }
        case DataKind::Vec4: {
            const glm::vec4& v = std::get<glm::vec4>(value);
            fold.Float(v.x);
            fold.Float(v.y);
            fold.Float(v.z);
            fold.Float(v.w);
            return;
        }
        case DataKind::Entity: fold.Number(std::get<EntityRef>(value).id, 8); return;
        case DataKind::Asset: {
            // The GUID is the reference's identity: a file that moved is the same reference. Without one, its path is all there is.
            const AssetLink& ref = std::get<AssetLink>(value);
            fold.Byte(ref.guid.empty() ? 'p' : 'g');
            fold.Text(ref.guid.empty() ? AssetDatabase::NormalisePath(ref.path) : ref.guid);
            return;
        }
    }
}

}  // namespace

DataParse ParseDataAsset(const std::string& text, DataAsset& out) {
    DataParse result;
    Json::Value root;
    if (!Json::ParseStrict(text, root, result.error)) return result;
    if (!root.IsObject()) {
        result.error = "a data asset is an object with a \"type\" and \"fields\"";
        return result;
    }
    for (const std::string& key : root.OrderedKeys()) {
        // A "field" where "fields" was meant would otherwise give every default without a word.
        if (key != "type" && key != "fields") {
            result.error = "\"" + key + "\" is not a member of a data asset (it has \"type\" and \"fields\")";
            return result;
        }
    }
    if (!root["type"].IsString()) {
        result.error = "\"type\" is missing or is not a string";
        return result;
    }
    const std::string type = root["type"].AsString();
    const DataSchema* schema = DataTypes::Find(type);
    if (schema == nullptr) {
        result.error = "no data type \"" + type + "\" is registered";
        return result;
    }
    if (root.Has("fields") && !root["fields"].IsObject()) {
        result.error = "\"fields\" is not an object";
        return result;
    }

    DataAsset asset = DefaultDataAsset(*schema);
    const Json::Value& fields = root["fields"];
    for (const std::string& name : fields.OrderedKeys()) {
        const int index = schema->IndexOf(name);
        if (index < 0) {
            result.warnings.push_back("\"" + name + "\" is not a field of type \"" + type + "\"; it is ignored");
            continue;
        }
        const char* wanted = "";
        if (!readValue(fields[name], asset.fields[static_cast<std::size_t>(index)].value, wanted)) {
            result.warnings.push_back("\"" + name + "\" must be " + wanted + "; the default is kept");
        }
    }
    out = std::move(asset);
    result.ok = true;
    return result;
}

std::string WriteDataAsset(const DataAsset& asset) {
    Json::Writer out;
    out.BeginObject().Key("type").String(asset.type).Key("fields").BeginObject();
    for (const DataAsset::Field& field : asset.fields) {
        out.Key(field.name);
        writeValue(out, field.value);
    }
    out.EndObject().EndObject();
    return out.Take();
}

std::uint64_t DataContentHash(const DataAsset& asset) {
    std::vector<const DataAsset::Field*> sorted;
    sorted.reserve(asset.fields.size());
    for (const DataAsset::Field& field : asset.fields) sorted.push_back(&field);
    std::sort(sorted.begin(), sorted.end(), [](const DataAsset::Field* a, const DataAsset::Field* b) { return a->name < b->name; });

    Fold fold;
    fold.Text(asset.type);
    fold.Number(sorted.size(), 8);
    for (const DataAsset::Field* field : sorted) {
        fold.Text(field->name);
        foldValue(fold, field->value);
    }
    return fold.Result();
}

}  // namespace Supersonic

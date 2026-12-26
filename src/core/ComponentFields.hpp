#pragma once

// One declaration per component, for a game's own components.
//
// Saving a component needs a writer and a reader registered with ComponentCodec.
// Editing it in the inspector needs a third piece of code, hand-written per
// component - the inspector is a very large file of exactly that. A game with a
// dozen components of its own would write four pieces for each, and the pieces
// drift: a field added to the struct and to the writer and forgotten in the
// reader reads back as its default, with nothing to say so.
//
// This is the cheap shape for the common case: a component that is a plain list
// of fields. Name them once, and the codec and the inspector both come from that
// list.
//
//     struct Health { int current{100}; int maximum{100}; float regen{0.5f};
//                     std::string label; glm::vec3 spawn{0.0f}; bool alive{true}; };
//
//     using ComponentFields::Field;     // it lives in the nested namespace, and ADL
//                                       // does not find it from a game's own type
//     RegisterDescribedComponent<Health>("Health",
//         Field("current", &Health::current),
//         Field("maximum", &Health::maximum),
//         Field("regen",   &Health::regen),
//         Field("label",   &Health::label),
//         Field("spawn",   &Health::spawn),
//         Field("alive",   &Health::alive));
//
// WHAT IT IS NOT. Not reflection, and not a replacement for the engine's own
// components, which keep their hand-written codec and inspector code: they have
// units, ranges, asset pickers and per-field rules a name and a pointer cannot
// say. A component that needs those writes its own pair, as before; ComponentCodec
// is still open to it.
//
// Supported field types: bool, int, float, std::string, glm::vec2, glm::vec3,
// glm::vec4, EntityRef, a reference to another entity by its stable id (below), and
// AssetLink (core/AssetLink.hpp), a reference to a project file by its identity.
// Anything else is a compile error that names the type - a component with a field this
// cannot describe should be written by hand, not half-saved. So is a component with no
// data at all (a tag): there is nothing to describe, and the registry returns nothing
// for it. Register a tag with ComponentCodec directly.
//
// Field names are the keys in the file. They must be non-empty and distinct within
// the component, or the registration is refused (false, nothing registered): two
// fields of one name would write one key twice and read both back as the second.
//
// THE FILE FORMAT is a game component's own, inside the scene's "Game" member where
// ComponentCodec puts every registered component, so it cannot collide with an
// engine key: { "current": 100, "label": "Boss", "spawn": [0, 1, 0] }. A key absent
// from a file leaves the field at the value a default-constructed component gives
// it, which is what makes adding a field later safe for scenes already saved.

#include "core/AssetLink.hpp"
#include "core/ComponentCodec.hpp"
#include "core/EntityIds.hpp"
#include "core/Json.hpp"
#include "core/JsonInts.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <ostream>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace Supersonic {

// A reference from one entity to another, for a described component.
//
// It stores the STABLE ID (core/EntityIds.hpp), not a handle: a handle means nothing in
// a file, and a field of it would read back as whatever occupied that slot. An id is
// written as a number, read back as the same number, and turned into a live entity by
// Resolve - so no second pass over the scene is needed, and ComponentReader keeps its
// signature. 0 means no reference. An id nobody holds (a target that was destroyed, or
// that is not in this scene) resolves to nothing, never to whatever took its slot.
//
// In a registry that is not in use no entity has an id, so a reference there can only
// ever be empty or dangling: a game that wants references puts its registry in use
// (SupersonicApp does) and gives the entities it creates by hand an id with
// EntityIds::Assign.
struct EntityRef {
    EntityIds::Id id{EntityIds::kNone};

    // The live entity this names, or entt::null.
    entt::entity Resolve(const entt::registry& registry) const { return EntityIds::Find(registry, id); }

    bool operator==(const EntityRef&) const = default;
};

// What the inspector (or any other tool) does with each field of a described
// component. Implemented in the editor with ImGui widgets and in tests by a
// recorder, so what a described component offers can be checked without a window.
// Each call gets the field's name and a reference to the live value; changing it
// edits the component.
class FieldVisitor {
public:
    virtual ~FieldVisitor() = default;
    virtual void Bool(const char* name, bool& value) = 0;
    virtual void Int(const char* name, int& value) = 0;
    virtual void Float(const char* name, float& value) = 0;
    virtual void String(const char* name, std::string& value) = 0;
    virtual void Vec2(const char* name, glm::vec2& value) = 0;
    virtual void Vec3(const char* name, glm::vec3& value) = 0;
    virtual void Vec4(const char* name, glm::vec4& value) = 0;
    // Not pure, so a visitor written before EntityRef existed still compiles; it shows
    // nothing for such a field, which is what it would have done for a type it did not know.
    virtual void Entity(const char* name, EntityRef& value) { (void)name; (void)value; }
    // A reference to a project file (HU16). Not pure for the same reason.
    virtual void Asset(const char* name, AssetLink& value) { (void)name; (void)value; }
};

namespace ComponentFields {

// A component the inspector and the codec know about, with its operations erased
// to the registry and an entity.
struct Described {
    std::string key;
    std::function<bool(const entt::registry&, entt::entity)> has;
    std::function<void(entt::registry&, entt::entity)> add;
    std::function<void(entt::registry&, entt::entity)> remove;
    std::function<void(entt::registry&, entt::entity, FieldVisitor&)> visit;
};

// Every described component, in registration order.
const std::vector<Described>& All();

// Adds one. False (and nothing added) when the key is taken.
bool Add(Described described);

// Removes the entry for `key`. False when there is none.
bool Remove(const std::string& key);

// Forgets them all. For tests, and for a game tearing down. Does not touch what
// ComponentCodec holds: ClearRegisteredComponents is its own call. The other way
// round is handled: after ClearRegisteredComponents, registering a described
// component again works (see RegisterDescribedComponent), so a game that tears down
// with only the codec's call and registers again is not left half-registered.
void Clear();

// --- one field ---------------------------------------------------------------

template <typename C, typename T>
struct FieldOf {
    // Owned, not a pointer: a name built at run time (Field(n.c_str(), ...) with a
    // local string) would otherwise dangle the moment its registration function
    // returned, and be read on every save, load and inspector frame after.
    std::string name;
    T C::*member;
};

template <typename C, typename T>
FieldOf<C, T> Field(std::string name, T C::*member) {
    return FieldOf<C, T>{std::move(name), member};
}

namespace detail {

template <typename T>
inline constexpr bool kAlwaysFalse = false;

// The four things done with a field, by type: write its JSON value, read it back,
// and hand it to a visitor. Anything not listed is a static_assert with its type in
// the message, rather than a field that silently does not save.

template <typename T>
void WriteValue(std::ostream& out, const T& value) {
    if constexpr (std::is_same_v<T, bool>) {
        out << (value ? "true" : "false");
    } else if constexpr (std::is_same_v<T, int>) {
        out << value;
    } else if constexpr (std::is_same_v<T, float>) {
        out << value;
    } else if constexpr (std::is_same_v<T, std::string>) {
        out << '"' << Json::Escape(value) << '"';
    } else if constexpr (std::is_same_v<T, glm::vec2>) {
        out << '[' << value.x << ", " << value.y << ']';
    } else if constexpr (std::is_same_v<T, glm::vec3>) {
        out << '[' << value.x << ", " << value.y << ", " << value.z << ']';
    } else if constexpr (std::is_same_v<T, glm::vec4>) {
        out << '[' << value.x << ", " << value.y << ", " << value.z << ", " << value.w << ']';
    } else if constexpr (std::is_same_v<T, EntityRef>) {
        // An integer, never through the float path: the largest id is exact only as one.
        out << value.id;
    } else if constexpr (std::is_same_v<T, AssetLink>) {
        // With the identity of the file it names, as the engine's own references are saved, so that a file moved
        // afterwards is still found.
        const std::string guid = value.guid.empty() && !value.path.empty() ? AssetDatabase::Instance().GuidForPath(value.path) : value.guid;
        out << "{ \"guid\": \"" << Json::Escape(guid) << "\", \"path\": \"" << Json::Escape(value.path) << "\" }";
    } else {
        static_assert(kAlwaysFalse<T>,
                      "ComponentFields: this field type cannot be described. Supported: bool, int, "
                      "float, std::string, glm::vec2, glm::vec3, glm::vec4, EntityRef, AssetLink. Write a codec "
                      "and an inspector section by hand for a component that needs more.");
    }
}

// An array of N numbers into `out`, each falling back to what is already there: a
// file that holds a short or non-numeric array changes only the entries it has.
template <typename Vec>
void ReadVector(const Json::Value& node, Vec& out, int count) {
    if (!node.IsArray()) return;
    const auto& items = node.AsArray();
    for (int i = 0; i < count && static_cast<size_t>(i) < items.size(); ++i) {
        out[i] = items[static_cast<size_t>(i)].AsFloat(out[i]);
    }
}

template <typename T>
void ReadValue(const Json::Value& node, T& value) {
    if (node.GetType() == Json::Type::Null) return;   // absent: the field keeps what a default component gave it
    if constexpr (std::is_same_v<T, bool>) {
        value = node.AsBool(value);
    } else if constexpr (std::is_same_v<T, int>) {
        value = asI32(node.AsNumber(static_cast<double>(value)));
    } else if constexpr (std::is_same_v<T, float>) {
        value = node.AsFloat(value);
    } else if constexpr (std::is_same_v<T, std::string>) {
        value = node.AsString(value);
    } else if constexpr (std::is_same_v<T, glm::vec2>) {
        ReadVector(node, value, 2);
    } else if constexpr (std::is_same_v<T, glm::vec3>) {
        ReadVector(node, value, 3);
    } else if constexpr (std::is_same_v<T, glm::vec4>) {
        ReadVector(node, value, 4);
    } else if constexpr (std::is_same_v<T, EntityRef>) {
        // A number that is not an id (zero, negative, fractional, past 2^53 - 1) is no
        // reference; a value that is not a number leaves the field as it was.
        if (node.IsNumber()) value.id = asId(node.AsNumber(0.0));
    } else if constexpr (std::is_same_v<T, AssetLink>) {
        if (ReadAssetLink(node, value)) ResolveAssetLink(value);
    } else {
        static_assert(kAlwaysFalse<T>, "ComponentFields: unsupported field type");
    }
}

template <typename T>
void VisitValue(FieldVisitor& visitor, const char* name, T& value) {
    if constexpr (std::is_same_v<T, bool>) {
        visitor.Bool(name, value);
    } else if constexpr (std::is_same_v<T, int>) {
        visitor.Int(name, value);
    } else if constexpr (std::is_same_v<T, float>) {
        visitor.Float(name, value);
    } else if constexpr (std::is_same_v<T, std::string>) {
        visitor.String(name, value);
    } else if constexpr (std::is_same_v<T, glm::vec2>) {
        visitor.Vec2(name, value);
    } else if constexpr (std::is_same_v<T, glm::vec3>) {
        visitor.Vec3(name, value);
    } else if constexpr (std::is_same_v<T, glm::vec4>) {
        visitor.Vec4(name, value);
    } else if constexpr (std::is_same_v<T, EntityRef>) {
        visitor.Entity(name, value);
    } else if constexpr (std::is_same_v<T, AssetLink>) {
        visitor.Asset(name, value);
    } else {
        static_assert(kAlwaysFalse<T>, "ComponentFields: unsupported field type");
    }
}

}  // namespace detail

}  // namespace ComponentFields

// Registers `C` with the codec (so scenes, prefabs, snapshots and undo carry it) and
// with the inspector (so it can be added, edited and removed), from one list of
// fields. Returns false, registering nothing, when the key is already taken by
// either; nothing is half-registered.
//
// Global, like ComponentCodec's own registration: it maps a TYPE to its format, and
// a type does not change meaning between scenes. Call it once at start-up, before
// the first scene is loaded.
template <typename C, typename... Ts>
[[nodiscard]] bool RegisterDescribedComponent(std::string key, ComponentFields::FieldOf<C, Ts>... fields) {
    static_assert(!std::is_empty_v<C>,
                  "ComponentFields: a component with no data (a tag) has no fields to describe, and "
                  "EnTT stores nothing for it. Register a tag with ComponentCodec::RegisterComponent.");

    // Names are the keys in the file: empty or repeated ones are refused before
    // anything is registered.
    {
        const std::vector<std::string> names{fields.name...};
        for (size_t i = 0; i < names.size(); ++i) {
            if (names[i].empty()) return false;
            for (size_t j = i + 1; j < names.size(); ++j) {
                if (names[i] == names[j]) return false;
            }
        }
    }

    // The inspector's registry is checked first and the codec's second, and the
    // inspector entry is the one added last, so a clash leaves neither changed.
    //
    // An entry the inspector holds for a key the codec no longer does is STALE: the
    // codec was emptied (ClearRegisteredComponents, the documented call for a game
    // tearing down) and this list was not. Refusing it as a duplicate left the codec
    // empty - nothing saved or loaded - while the inspector still offered the
    // component. Only an entry both hold is a duplicate.
    bool inInspector = false;
    for (const auto& existing : ComponentFields::All()) {
        if (existing.key == key) inInspector = true;
    }
    if (inInspector) {
        if (ComponentCodec::IsRegisteredComponent(key)) return false;
        ComponentFields::Remove(key);
    }

    const auto members = std::make_tuple(fields...);

    const bool saved = ComponentCodec::RegisterComponent(
        key,
        // Writes only the VALUE: the codec owns the key and the punctuation around it.
        [members](const entt::registry& registry, entt::entity entity, std::ostream& out) {
            const C* component = registry.try_get<C>(entity);
            if (component == nullptr) return false;
            out << "{ ";
            bool first = true;
            std::apply(
                [&](const auto&... field) {
                    ((out << (first ? "" : ", ") << '"' << Json::Escape(field.name) << "\": ",
                      ComponentFields::detail::WriteValue(out, component->*(field.member)),
                      first = false),
                     ...);
                },
                members);
            out << " }";
            return true;
        },
        [members](entt::registry& registry, entt::entity entity, const Json::Value& value) {
            // A default-constructed component, replaced if one is already there, so
            // a field the file does not mention is what the type says it defaults to.
            C& component = registry.emplace_or_replace<C>(entity);
            std::apply(
                [&](const auto&... field) {
                    (ComponentFields::detail::ReadValue(value[field.name], component.*(field.member)), ...);
                },
                members);
        });
    if (!saved) return false;

    ComponentFields::Described described;
    described.key = key;
    described.has = [](const entt::registry& registry, entt::entity entity) {
        return registry.all_of<C>(entity);
    };
    described.add = [](entt::registry& registry, entt::entity entity) {
        if (!registry.all_of<C>(entity)) registry.emplace<C>(entity);
    };
    described.remove = [](entt::registry& registry, entt::entity entity) {
        registry.remove<C>(entity);
    };
    described.visit = [members](entt::registry& registry, entt::entity entity, FieldVisitor& visitor) {
        C* component = registry.try_get<C>(entity);
        if (component == nullptr) return;
        std::apply(
            [&](const auto&... field) {
                (ComponentFields::detail::VisitValue(visitor, field.name.c_str(), component->*(field.member)), ...);
            },
            members);
    };
    return ComponentFields::Add(std::move(described));
}

}  // namespace Supersonic

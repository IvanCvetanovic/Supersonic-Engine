#pragma once

#include <cstddef>
#include <functional>
#include <ostream>
#include <string>
#include <vector>

#include <entt/entt.hpp>

#include "core/Components.hpp"
#include "core/Json.hpp"

namespace Supersonic {

// A LIST OF ENTITIES AS A JSON ARRAY, and the one place that turns the two links between entities into
// array indices and back.
//
// There are exactly two entity-valued fields in the component set - HierarchyComponent::parent and
// JointComponent::connectedBody - and a handle means nothing in a file (it is an index and a version
// that are recycled), so both are written as the INDEX of the other entity in the array they are
// written with. Before this file that was written in the scene serializer, checked in its validator
// and rebuilt in its loader, three places that had to agree, and a prefab that wanted a tree would
// have been a fourth. A scene, a tree prefab and the editor's duplicate are now the same code over
// different lists.
//
// WHAT AN ELEMENT HOLDS. An object per entity: any leading members the caller asks for (a scene's
// "Id"), then "Parent" and "JointConnectedBody" when the other end is IN THE LIST, then everything
// ComponentCodec::Write writes. A link whose other end is outside the list writes nothing: a child
// whose parent is not saved is a root in the copy, and a joint whose partner is not saved hangs from
// its world anchor, which is what the absence of the key means on the way back in.
namespace EntityListCodec {

// The most entities a tree prefab or a clone may hold. A hostile or broken file asking for a million
// entities is refused before any is created.
inline constexpr std::size_t kMaxTreeEntities = 16384;

// The most entities a SCENE may hold, and so the most a save slot's snapshot may (card S20, review pass). The registry's entity number has twenty bits, 1,048,575 of them
// before it wraps into the version bits, and past that a Release build corrupts the heap (an assertion in a Debug one): a file asking for more is refused before any is created,
// exactly as one asking for a bad Parent is. A million is far past any world a frame can simulate and leaves room for the entities a Switch keeps (SceneSerializer's applyScene
// adds the kept count to the file's). A slot is a file the player can edit, so this is the first loader whose input is not the game's own.
inline constexpr std::size_t kMaxSceneEntities = 1'000'000;

// Extra members written at the head of each element, before its links, for a caller whose elements
// carry something the codec does not know (the scene's stable id). Each member it writes ends in ",\n".
using LeadingMembers =
    std::function<void(entt::entity entity, std::ostream& out, const std::string& memberIndent)>;

// Writes `ordered` as the BODY of a JSON array: one `{ ... }` per entity at `indent`, separated by
// commas, a newline after each, and no brackets (the caller owns those, and an empty list writes
// nothing). `ordered[i]` is element i, which is what a Parent or JointConnectedBody index means.
//
// `rootTransform`, when given, is written as the TRANSFORM of ordered[0] instead of its own: a tree
// prefab's root that hangs from a parent outside the saved tree is written at its WORLD placement
// (see PrefabSerializer). Every other element writes its own.
void WriteArray(entt::registry& registry, const std::vector<entt::entity>& ordered, std::ostream& out,
                const std::string& indent, const TransformComponent* rootTransform = nullptr,
                const LeadingMembers& leading = {});

// A check a caller wants made on each object element, in file order, BEFORE its links are checked
// (the scene's "Id"). Returns false with `error` filled to refuse the document.
using EntityCheck =
    std::function<bool(const Json::Value& node, std::size_t index, std::string& error)>;

// The structural check a scene runs before it clears the registry: every "Parent" and
// "JointConnectedBody" is a number that names an element of the array (a non-object element is not
// an element: it is skipped, and does not count). Nothing is created. `each` runs first on every
// object element, in order.
bool Validate(const Json::Array& array, std::string& error, const EntityCheck& each = {});

// Validate plus the rules of a TREE: at least one and at most kMaxTreeEntities elements, every one an
// object, element 0 has no "Parent", every other element reaches element 0 by following "Parent"
// (so there is one root, and no cycle, and nothing hangs from nowhere). Nothing is created.
bool ValidateTree(const Json::Array& array, std::string& error);

// Called for each object element, in order, after every entity of the list exists and before its
// components are read: where a scene places the id the file gave an entity and a prefab gives it a
// fresh one.
using BeforeEach = std::function<void(entt::entity entity, const Json::Value& node)>;

// Creates one entity per OBJECT element, all of them first, so a "Parent" or a joint may name an
// element later in the array, then reads each (links, then components, then the joint's partner).
// Returns the created entities in array order. Assumes the array was validated. `make`, when given, makes the i-th object's entity instead of registry.create() (a checkpoint restore
// puts each entity back under the handle it had).
std::vector<entt::entity> ReadArray(entt::registry& registry, const Json::Array& array,
                                    const BeforeEach& beforeEach = {}, const std::function<entt::entity(std::size_t)>& make = {});

// Copies the subtree under `root` in memory: WriteArray, parse, ReadArray. Returns the copies in the
// order TransformSystem::CollectSubtree lists the originals (the root's copy first), or nothing for a
// root that does not exist.
//
//  - the copy of the root is parented to the original's parent and has the same LOCAL transform, so
//    it sits beside the original;
//  - a joint whose partner is INSIDE the subtree points at the copy of that partner;
//  - a joint whose partner is OUTSIDE it keeps pointing at that same partner (what Ctrl+D has always
//    done: a copy that lost it was hung from the world point its anchor names);
//  - every copy gets a fresh stable id in a registry that is in use; the original's is never shared.
// Floats are written with the digits that name them uniquely, so the copy is bit for bit the original.
std::vector<entt::entity> CloneSubtree(entt::registry& registry, entt::entity root);

} // namespace EntityListCodec

} // namespace Supersonic

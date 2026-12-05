#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include <entt/entt.hpp>

#include "core/EntityIds.hpp"
#include "core/SceneSerializer.hpp"

namespace Supersonic {

class PrefabSerializer {
public:
    // Writes the entity's actual component data, not just a list of which
    // components it happened to have.
    //
    // THE ENTITY AND EVERYTHING UNDER IT. An entity with no children is the FLAT layout - the file every build has
    // written, Version 2, the entity's components at the top level - and an entity with children is a TREE:
    // { "Version": 3, "Entities": [ root, ...descendants ] }, each element what a scene writes for an entity, with
    // "Parent" and "JointConnectedBody" as indices into that array (core/EntityListCodec.hpp). A joint whose
    // partner is outside the saved subtree writes nothing, and hangs from its world anchor in the instance.
    //
    // THE ROOT'S PLACEMENT. A root that hangs from a parent (one that has a transform) is written where it STANDS:
    // its world placement, decomposed back into a position, a rotation and a scale, because the file does not
    // carry the parent and an instance would land where the parent-relative numbers say instead. A root with no
    // parent is written exactly as it is stored, which keeps an unparented prefab byte for byte what it was
    // (the decomposition re-derives Euler angles and is not an identity on every triple, so it must never touch
    // a root that does not need it). The world placement is read from the resolved matrix
    // (TransformSystem::GetWorldMatrix): a caller that has moved something since the last resolve resolves first.
    static SerializationResult SavePrefab(entt::registry& registry, entt::entity entity, const std::string& filepath);

    // Reads the file back. Returns entt::null when the prefab is missing or
    // malformed, so a broken asset is distinguishable from a working one.
    //
    // In a registry that is in use (EntityIds.hpp) the new entity gets an id: a FRESH one,
    // never anything from the file, which carries none - the prefab is a template and
    // every copy of it is a different entity. `reservedId` is for a spawn that was queued
    // earlier and promised its id before the entity existed (EntityIds::Reserve); it is
    // given exactly that one instead of a new one, and falls back to a new one if that
    // id has been taken since (a scene was loaded in between).
    //
    // Reads either layout and returns the ROOT (entity 0 of a tree). A tree is checked before anything is
    // created (index ranges, one root, every entity reaching it, no cycle, a size cap), so a malformed one
    // returns entt::null with a message and leaves the registry as it was, and every link is rebuilt INSIDE the
    // instance: spawn one prefab twice and each copy's children hang from that copy's root and each joint from
    // that copy's partner. `created`, when given, is cleared and then lists every entity made, root first.
    // The root gets the "Prefab Entity" tag and the default transform when the file has none; children are
    // as authored. Entities are created in file order, and that order is part of determinism: an entity that has
    // no stable id is hashed by its index.
    static entt::entity InstantiatePrefab(entt::registry& registry, const std::string& filepath,
                                          SerializationResult* outResult = nullptr,
                                          EntityIds::Id reservedId = EntityIds::kNone,
                                          std::vector<entt::entity>* created = nullptr);

    // Forgets every parsed prefab, so the next spawn reads from disk again.
    //
    // Called when a prefab file changes on disk (the asset watcher does, and the files under assets/prefabs are
    // watched from start-up), after a save, and by tests, which would otherwise write a file, instantiate it,
    // rewrite it and get the first version back.
    static void ClearCache();

    // How many prefabs are parsed and held. For tests and for anyone wondering
    // where the memory went.
    static std::size_t CachedPrefabCount();
};

} // namespace Supersonic

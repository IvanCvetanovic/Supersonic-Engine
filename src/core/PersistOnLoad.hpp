#pragma once

#include <entt/entt.hpp>

namespace Supersonic {

// "This entity stays when the game switches scene" (card S19, step 3). An empty tag, authored like InactiveComponent: it is written to a scene, a prefab,
// a duplicate and an undo snapshot as `"PersistOnLoad": true` and ONLY when present (every scene written before it is the bytes it was), read by
// ComponentCodec, shown in the Inspector next to Active, and folded into the state hash only when some entity has it (core/StateHash.cpp), so no scene,
// replay or hash from before it existed moves.
//
// What it does, and only on a Switch (LoadMode::Switch, core/SceneLoadInfo.hpp): the entity, and every entity that hangs from it by the parent chain,
// is kept when the next scene is loaded beside it; every other entity is destroyed first. A Replace - which is every load there ever was, and what a
// load asks for unless it says Switch - ignores the tag, and so do Stop, Undo, Redo, New and Play, which restore a whole world: the tag is data in the
// snapshot like any other and Stop gives the snapshot's world back. See core/SceneSwitch.hpp for the rules of a Switch.
struct PersistOnLoadComponent {};

namespace PersistOnLoad {

// True when at least one entity in the registry carries the tag. One pointer read and one size read, so the hash and a Switch pay nothing in a world that never uses it.
inline bool Any(const entt::registry& registry) {
    const auto* storage = registry.storage<PersistOnLoadComponent>();
    return storage != nullptr && !storage->empty();
}

} // namespace PersistOnLoad

} // namespace Supersonic

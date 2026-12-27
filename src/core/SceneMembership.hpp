#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <entt/entt.hpp>

#include "core/SceneLoadInfo.hpp"
#include "core/SceneSerializer.hpp"

namespace Supersonic {

// ADDITIVE SCENES (card X4, step 1): a second level loaded beside the one that is open, and unloaded again, without touching the rest.
//
// The PRIMARY scene is what a Replace or a Switch loads: it owns the world's settings (Physics, Environment, Rendering, the clock, the random streams, the audio ledger) and it
// carries no marker. An ADDITIVE scene is loaded under a SceneId the caller chooses (1 and up) and every entity it creates carries a SceneMember with that id, which is how an
// unload finds them. The marker is RUNTIME ONLY: it is in no scene file, no prefab, no undo snapshot and no Play snapshot, so a restore (undo, redo, Stop) and a New scene flatten
// every additive scene into the world they restore, and forget that any was loaded.
//
// What an additive load does NOT do, and why each is a defect if it did (the cases are in tests/test_sceneload.cpp):
//   - it applies none of the file's world settings (Physics, Environment, Rendering) and replaces none of the world's state (the clock, TimeControl, the random streams, the
//     audio ledger, the collision exceptions, the animation event lists, the event queue): they belong to the primary scene alone, and the world is running;
//   - it does not bump SceneGeneration, so a script token or a layer's handle stays valid, and publishes no SceneLoadInfo, which a layer reads as "the world was replaced";
//   - it is not told to the editor, the contact tracker or the pacer: the world that was running goes on.
// What it does do is create the file's entities, in the file's order, after the ones that exist, keep the file's own Parent and JointConnectedBody links and nobody else's, and say
// what it made in LoadedScenes below. An entity gets the id its file carries unless a live entity holds that number or a live entity's EntityRef still names it (the Switch's rule, S19), in
// which case it is renumbered and the references of the file follow; an entity the file does not number gets the counter's next number. The COUNTER never hands a number out twice
// and never goes down. A number the FILE carries is another matter: it is placed whenever nothing alive holds or names it, even if an entity that is gone held it, so reloading a
// scene gives its entities back the numbers it has in its file (where nobody holds them) and a number kept for an entity of an unloaded scene is not a handle (review pass, finding 1).
//
// An unload destroys the entities that carry SceneMember{id}, one at a time in the registry's own order. An entity that is NOT a member and hangs from one (another scene's entity, a
// spawned effect) is made a root at the world placement it had, as a Switch does for a kept entity whose parent goes, and a joint whose other end goes is released. A decal that
// Decals::Place made on a member is the exception: it goes with its surface.
struct SceneMember {
    SceneId id{kPrimaryScene};
};

// One additive scene that is loaded now.
struct AdditiveScene {
    SceneId id{kPrimaryScene};
    std::string path;
    uint32_t entities{0};   // how many entities the file made, when it was loaded
};

// The last additive load or unload that was APPLIED, which RecordingSession reads as it reads SceneLoadInfo (a refused one leaves it as it was).
struct SceneOperation {
    enum class Kind : uint8_t { None, Additive, Unload };
    Kind kind{Kind::None};
    SceneId id{kPrimaryScene};
    std::string path;       // the file of an additive load; empty for an unload
    uint32_t entities{0};   // what the load made, or what the unload destroyed
};

// In the registry's context, made by the first additive load. `scenes` is in load order. `operations` counts the loads and unloads that were applied, and is never reset (a Replace
// empties `scenes` and keeps it), so a layer can tell "something changed since I looked".
struct LoadedScenes {
    std::vector<AdditiveScene> scenes;
    SceneOperation last;
    uint64_t operations{0};
};

// What SceneManager::ApplyPendingOperation reports.
struct SceneOperationResult {
    SerializationResult result;
    SceneOperation::Kind kind{SceneOperation::Kind::None};
    SceneId id{kPrimaryScene};
};

namespace SceneMembership {

LoadedScenes* Find(entt::registry& registry);
const LoadedScenes* Find(const entt::registry& registry);

// Whether any additive scene is loaded now. The guard of StateHash's terms for membership: a registry that never loaded one hashes as it always did.
bool Any(const entt::registry& registry);

bool IsLoaded(const entt::registry& registry, SceneId id);

// The entities that carry SceneMember{id}, in the registry's own view order. `id` 0 has none (the primary scene carries no marker).
std::vector<entt::entity> MembersOf(const entt::registry& registry, SceneId id);

// Unloads scene `id`: refused (registry untouched, a sentence) for id 0 and for an id that is not loaded; otherwise the members (and the decals placed on them) are destroyed one at a
// time and the entry is dropped.
SerializationResult Unload(entt::registry& registry, SceneId id);

// A Replace (a load, New, an undo, a redo, Stop): every additive scene is forgotten. `operations` is kept.
void ForgetAll(entt::registry& registry);

// A Switch: the entities that stay are the new world's, so each loses its SceneMember, and every additive scene is forgotten.
void Flatten(entt::registry& registry);

} // namespace SceneMembership

} // namespace Supersonic

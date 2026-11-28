#pragma once

#include <glm/glm.hpp>

#include <vector>

#include <string>

#include <entt/entt.hpp>

#include "core/EntityIds.hpp"
#include "core/ScriptPluginApi.h"

namespace Supersonic {

class ScriptEngine {
public:
    // Registers the built-in scripts with ScriptRegistry. Call once at startup.
    static void RegisterBuiltInScripts();

    static void Update(entt::registry& registry, float deltaTime);

    // The blocks the engine hands a script, built in one place so a test can look at exactly
    // what a script is handed. They carry only the registry pointer and engine function
    // pointers, so they are valid for as long as the registry is.
    //
    // Built with positional initialisers, which is why this exists as a function a suite can
    // call: a member added to the ABI header and forgotten here is a missing initialiser, a
    // warning under GCC and Clang -Wextra (an error under SUPERSONIC_WERROR) and NOTHING under
    // MSVC /W4, where it is a null pointer a plugin calls. test_scriptabi checks every slot.
    struct Blocks {
        SupersonicScriptInput input;
        SupersonicScriptPhysics physics;
        SupersonicScriptAnimation animation;
        SupersonicScriptUI ui;
        SupersonicScriptData data;
        SupersonicScriptWorld world;
        SupersonicScriptLog log;
    };
    static Blocks MakeBlocks(entt::registry& registry);

    // The entity token a script holds (ScriptPluginApi.h, SupersonicEntity): the entity's
    // stable id in bits 0-52 and the scene's generation in bits 53-62. 0 is none.
    //
    // TokenOf answers 0 for entt::null and for a handle that is no longer valid - a contact's
    // other entity is rebuilt from a packed pair key and can have been destroyed at the end of
    // the previous tick - and does so BEFORE it touches the id allocator, because Assign on an
    // invalid entity emplaces into a pool, which is undefined behaviour where ENTT_ASSERT is off.
    // For a valid entity it calls EntityIds::Assign, so an entity handed to a script that has no
    // id gets one, in the order the engine hands entities out (the order of hits, contacts and
    // scripts, which is deterministic), and a registry that was not in use becomes one.
    //
    // EntityOf is the other direction: entt::null for 0, for a token whose generation is not
    // the scene's current one, and for an id nobody holds.
    //
    // Tokens carry the scene generation, which differs between an editor session with an undo
    // history and a fresh process, so they never enter the state hash, an event queue or a
    // recording: those keep raw ids.
    static SupersonicEntity TokenOf(entt::registry& registry, entt::entity entity);
    static entt::entity EntityOf(const entt::registry& registry, SupersonicEntity token);

    // Deferred entity commands.
    //
    // spawn and destroy both mutate the registry, and scripts run inside a view
    // over it - creating an entity there invalidates the iteration the caller
    // is in the middle of. Requests are queued during the script pass and
    // applied by the caller afterwards, which is also why the ABI's spawn
    // returns nothing: the entity does not exist yet.
    struct PendingCommands {
        struct Spawn {
            std::string prefabPath;
            glm::vec3 position{0.0f};
            // The id the entity will have, taken when the spawn was queued so a script can
            // be told what it is calling the thing before it exists (EntityIds::Reserve).
            // kNone when the registry is not in use. If the spawn fails the id stays burned.
            EntityIds::Id reservedId{EntityIds::kNone};
        };

        // A setPosition, queued. Applied in a canonical order (see ApplyPendingCommands), so
        // two scripts that disagree about one entity resolve the same way in every run.
        struct PositionOp {
            entt::entity entity{entt::null};
            // The target's stable id, taken when the op was queued: the sort key, and the check
            // at apply time that the handle still holds the entity that was asked about.
            EntityIds::Id id{EntityIds::kNone};
            glm::vec3 position{0.0f};
        };

        std::vector<Spawn> spawns;
        std::vector<entt::entity> destroys;
        std::vector<PositionOp> positionOps;

        // positionOps is listed here and in Clear: a tick whose only change is a setPosition
        // must not return at the early exit as though nothing had been asked.
        bool Empty() const { return spawns.empty() && destroys.empty() && positionOps.empty(); }
        void Clear() { spawns.clear(); destroys.clear(); positionOps.clear(); }
    };

    // Applies whatever the frame's scripts asked for, and clears the queue.
    // Returns how many entities were created and destroyed.
    //
    // In this order: spawns, then setPosition (skipping entities that are gone, ordered by the
    // target's id and then the bit patterns of the position, so the greatest pattern is applied
    // last and wins), then destroys.
    static void ApplyPendingCommands(entt::registry& registry, size_t* outSpawned = nullptr,
                                     size_t* outDestroyed = nullptr);
};

} // namespace Supersonic

#pragma once

#include <glm/glm.hpp>

#include <vector>

#include <string>

#include <entt/entt.hpp>

#include "core/Decals.hpp"
#include "core/EntityIds.hpp"
#include "core/Effects.hpp"
#include "core/RagdollSystem.hpp"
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
        SupersonicScriptLookup lookup;   // 14.1
        SupersonicScriptEvents events;   // 14.1
        SupersonicScriptTime timeControl;   // 14.2
        SupersonicScriptRandom rng;   // 14.3
        SupersonicScriptCharacter character;   // 14.8
        SupersonicScriptAudio audio;   // 14.9
        SupersonicScriptWidgets widgets;   // 14.11
        SupersonicScriptAnimationEx animationEx;   // 14.12
        SupersonicScriptEmitter emitter;   // 14.13
        SupersonicScriptCamera camera;   // 14.14
        SupersonicScriptEffects effects;   // 14.15
        SupersonicScriptGlobals globals;   // 14.16
        SupersonicScriptAnimationGraph animGraph;   // 14.18
        SupersonicScriptProjectiles projectiles;   // 14.19
        SupersonicScriptAim aim;   // 14.19
        SupersonicScriptRagdoll ragdoll;   // 14.19
        SupersonicScriptDecals decals;   // 14.19
        SupersonicScriptDebug debug;   // 14.19
    };

    // What the random block draws through (ScriptPluginApi.h, SupersonicScriptRandom): the world and the entity
    // being updated, so "this entity's own stream" is something the ENGINE derives and a script never names. The
    // block's `opaque` points at one of these, which lives on the caller's stack for the call it is built for -
    // Update makes one per scripted entity, beside the blocks. The salt is computed at the draw, from the
    // entity's identity (RandomService::EntitySalt: its stable id, its slot when it has none, never its handle).
    struct RandomBinding {
        entt::registry* registry{nullptr};
        entt::entity entity{entt::null};
    };

    // What the character block acts through (ScriptPluginApi.h, SupersonicScriptCharacter): the world, the script's own context and the entity it is running as, so that a call on
    // THAT entity can keep the context and the transform coherent (the own-entity rule of the 14.8 entry): the context's position, rotation and scale are pushed into the transform
    // before the call, and the transform is pulled back after it. A call on any other entity writes the registry. Update makes one per scripted entity, on the stack, beside the
    // blocks; a binding with no context (a test that calls the block directly) writes the registry for every entity.
    struct CharacterBinding {
        entt::registry* registry{nullptr};
        SupersonicScriptContext* context{nullptr};
        entt::entity self{entt::null};
    };

    // `random` is the binding the rng block draws through. Omitted, the block is still wired, and answers 0 for every
    // draw (there is no world to draw in): the other blocks carry only the registry and need nothing of the kind.
    // `character` is the binding the character block acts through. Omitted, the block is wired to nothing and every call answers 0: the other blocks carry only the registry and need nothing of the kind.
    static Blocks MakeBlocks(entt::registry& registry, RandomBinding* random = nullptr, CharacterBinding* character = nullptr);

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

    // The event queue's side of the same conversion (core/EventQueue.hpp): the queue holds RAW stable
    // ids and the ABI hands out tokens, so these are the two doors, and the only ones.
    //
    // TokenFromId makes this scene's token for an id, with no check that an entity holds it (an
    // ENTITY_DESTROYED event names one that is gone, and must still carry its number), and mints
    // nothing; 0 for 0 and for a value that is no id. IdFromToken is the other way: the id inside a
    // token of THIS scene, 0 for 0, for a token of a scene that has been replaced and for one this
    // engine could not have made. A token of a destroyed entity still has its id.
    static SupersonicEntity TokenFromId(const entt::registry& registry, EntityIds::Id id);

    // The effects block's two calls (14.15), as the engine's own functions so the block's file is only the ABI's shape: queue an effect's spawn
    // (parameters null for the prefab as authored) and get the token its root will have, SUPERSONIC_ENTITY_NONE for an empty path, the shared cap of
    // 256 spawns a tick (the queue is applied in every tick's `commands` step) and ids that have run out; queue a stop for the effect a token names, 1 when queued and 0 for a token that names nothing
    // in this scene.
    static SupersonicEntity QueueEffect(entt::registry& registry, const char* prefabPath, const glm::vec3& position, const Effects::Parameters* parameters);
    static int QueueEffectStop(entt::registry& registry, SupersonicEntity token);
    // 14.19, the effects block's setOwner: whose unit an effect is for the fog of war (Effects::SetOwner), queued. `effect` and `owner` are tokens of live entities or of spawns queued earlier in this
    // tick, `owner` also 0 (nobody's). 1 when queued, 0 for a token of nothing and for a full queue (the spawn cap's number).
    static int QueueEffectOwner(entt::registry& registry, SupersonicEntity effect, SupersonicEntity owner);
    static EntityIds::Id IdFromToken(const entt::registry& registry, SupersonicEntity token);

    // 14.19. The id a queued call keeps for `token`: that of a live entity, or one that a spawn queued earlier in this tick will have (so what a script made a moment ago can be named), kNone for
    // anything else. The entity is looked for again when the call is applied.
    static EntityIds::Id QueuedIdOf(const entt::registry& registry, SupersonicEntity token);

    // 14.19, the projectiles block's spawn: QueueEffect's queue, cap and reserved id, with the velocity and the shooter the projectile is given when it is made. SUPERSONIC_ENTITY_NONE for an empty
    // path, the cap and ids that have run out. The vectors are the caller's to check.
    static SupersonicEntity QueueProjectile(entt::registry& registry, const char* prefabPath, const glm::vec3& position, const glm::vec3& velocity, SupersonicEntity owner);

    // 14.19, the ragdoll block's two queued calls: `how` is what activate was asked for (deactivate ignores it). 1 when queued, 0 for a token that names nothing and is reserved for nothing and for a full queue
    // (the spawn cap's number, both together).
    static int QueueRagdoll(entt::registry& registry, SupersonicEntity token, bool activate, const RagdollActivation& how);

    // 14.19, the decals block's place: `on` is 0 for the world, else a token (of a live entity, or of a spawn queued earlier in this tick). 1 when queued, 0 for a token that names nothing and for a full queue
    // (the spawn cap's number). The spawn's own `on` is filled in when the op is applied.
    static int QueueDecal(entt::registry& registry, SupersonicEntity on, const DecalSpawn& spawn);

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
            // An effect (14.15, playEffect): the spawn is made by Effects::Play with these parameters. `hasParameters` false is a plain
            // spawn, which is what spawnPrefab and spawnPrefabEx always queued.
            bool hasParameters{false};
            Effects::Parameters parameters{};
            // A projectile (14.19): the root is given a ProjectileComponent (and a transform) if the prefab has none, with this velocity and shooter.
            bool projectile{false};
            glm::vec3 velocity{0.0f};
            EntityIds::Id owner{EntityIds::kNone};
        };

        // A stopEffect, queued (14.15): the effect's root by its stable id, resolved when the op is applied (so an effect played in the same
        // tick is found), in id order, each once.
        struct StopEffectOp {
            EntityIds::Id id{EntityIds::kNone};
        };

        // An effect's setOwner, queued (14.19), by stable id, applied after the tick's stops in the order asked: an owner that has gone by then changes nothing, kNone takes the effect from its owner.
        struct EffectOwnerOp {
            EntityIds::Id effect{EntityIds::kNone};
            EntityIds::Id owner{EntityIds::kNone};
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

        // An addToGroup or removeFromGroup, queued (14.1). Applied at the tick boundary in a canonical
        // order (see ApplyPendingCommands), so scripts that disagree resolve the same way in every run.
        struct GroupOp {
            entt::entity entity{entt::null};
            // The target's stable id, taken when the op was queued: a sort key, and the check at apply
            // time that the handle still holds the entity that was asked about.
            EntityIds::Id id{EntityIds::kNone};
            std::string name;
            bool add{true};
        };

        // A setActive, queued (14.6). Applied in a canonical order (see ApplyPendingCommands): every switch-on before every
        // switch-off, then by the target's id, so two scripts that disagree about one entity leave it inactive in every run.
        struct ActivationOp {
            // The target's stable id, from the token, and RESOLVED WHEN THE OP IS APPLIED rather than held as a handle: the sort
            // key, and the reason a token returned by spawnPrefabEx in the same pass reaches the entity the same boundary creates.
            EntityIds::Id id{EntityIds::kNone};
            bool active{true};
        };

        // A ragdoll's activate or deactivate, queued (14.19). Applied in the order queued, after the groups and switches of the tick: the character is resolved by id when the op is applied, so a token a spawn
        // of this tick returned is found, and one that the tick is about to destroy is skipped.
        struct RagdollOp {
            EntityIds::Id id{EntityIds::kNone};
            bool activate{true};
            RagdollActivation how{};
        };

        // A decal placed by a script, queued (14.19) and made by Decals::Place after the switches and before the destroys, so that a surface going at this boundary takes its decal with it. The surface is
        // resolved by id when the op is applied; one that has gone by then skips the whole op, and never turns it into a decal in the world.
        struct DecalOp {
            DecalSpawn spawn{};
            EntityIds::Id on{EntityIds::kNone};
            bool world{true};
        };

        std::vector<Spawn> spawns;
        std::vector<entt::entity> destroys;
        std::vector<PositionOp> positionOps;
        std::vector<GroupOp> groupOps;
        std::vector<ActivationOp> activations;
        std::vector<StopEffectOp> stopEffects;
        std::vector<EffectOwnerOp> effectOwners;
        std::vector<RagdollOp> ragdolls;
        std::vector<DecalOp> decals;

        // Every list is named here and in Clear: a tick whose only change is a setPosition, an addToGroup, a stopEffect or a ragdoll must not return at the early exit as though nothing had been asked.
        bool Empty() const {
            return spawns.empty() && destroys.empty() && positionOps.empty() && groupOps.empty() && activations.empty() && stopEffects.empty() && effectOwners.empty() && ragdolls.empty() && decals.empty();
        }
        void Clear() {
            spawns.clear(); destroys.clear(); positionOps.clear(); groupOps.clear(); activations.clear(); stopEffects.clear(); effectOwners.clear(); ragdolls.clear(); decals.clear();
        }
    };

    // Applies whatever the frame's scripts asked for, and clears the queue.
    // Returns how many entities were created and destroyed.
    //
    // In this order: spawns, stopEffects, effect owners (in the order asked), then setPosition (skipping entities that are gone, ordered by the
    // target's id and then the bit patterns of the position, so the greatest pattern is applied
    // last and wins), then group changes (every add, by the target's id and then the name, and then
    // every remove likewise, so an add and a remove of one name on one entity leave it out whichever
    // script asked first), then activation changes (every switch-on and then every switch-off, each by
    // the target's id: two scripts that disagree leave the entity inactive), then decals (in the order asked), then ragdolls (in the order asked, not for a character that
    // is about to be destroyed), then destroys. A destroy
    // takes the entity AND EVERYTHING UNDER IT, children first, each entity once (TransformSystem::
    // DestroySubtrees); the count returned is of entities destroyed, descendants included.
    //
    // Each destroy of an entity that has an id, applied INSIDE A TICK (EventQueue::InTick), emits an
    // ENTITY_DESTROYED event whose source is that id, before the entity goes (so the id is still there
    // to read); the event is delivered next tick, naming an entity that no longer exists. Only a script's
    // queued destroy does this: a native registry.destroy() and registry.clear() emit nothing, and
    // neither does a destroy applied outside a tick - the engine's emit is for the tick's own code, not
    // a call a test or a game's own loop made, and counting that as a refused emit would be a false alarm.
    static void ApplyPendingCommands(entt::registry& registry, size_t* outSpawned = nullptr,
                                     size_t* outDestroyed = nullptr);
};

} // namespace Supersonic

#pragma once

// A ragdoll in the world (HP8): a skinned character whose joints are moved by bodies.
//
// ACTIVATE takes a character (a MeshComponent with a rig, and its transform) and makes one body per bone of its definition: a capsule or a box,
// jointed to its parent bone by a cone-twist joint. The bodies are ordinary simulation bodies, so they are hashed, replayed and checkpointed as
// any other, and they collide with the world but not with each other or with the character (a partial one: nor with what its character hangs in,
// OwnColliders). The character's animator is stopped.
//
// THE POSE it spawns in is, in this order: the caller's recorded model matrices; the simulated animator's (HP5); the rig's rest pose. A pose the
// frame clock has made is never read: it is not a function of the tick.
//
// THE PICTURE and every tick-side reader of a joint follow the bodies (ModelPose): a bone's joint comes from its body, every other joint hangs
// from its parent as it did at the spawn. A ragdoll that has lain asleep for `freezeAfter` seconds is FROZEN: its pose is kept and its bodies are
// destroyed. So is the oldest one when a new one would pass RagdollSettings::maxBodies, and one whose character is switched off (Activation).
//
// A PARTIAL ragdoll (RagdollActivation::from) has bodies only for the bones at and below one joint, a limb or the upper body. The bones they hang
// from are KINEMATIC bodies with no collider (the anchors), which Drive puts where the animation has those joints, every tick, before the solver.
// The animator plays on; a simulated bone's joint takes its body's turn and keeps the animation's place under its parent, so a limb never comes
// off, and every other joint is the animation's. The tick reads the animation of a SIMULATED animator (HP5) alone, so a character with a
// frame-clock animator cannot have one, nor can one with no animator whose rig has clips (the windowed app gives such a rig a frame-clock animator
// a frame later, and a headless run does not: both must answer the same); with no animator and a rig without clips the rest keeps the spawn pose.
// It is never frozen: the game calls Deactivate, and the cap or a switched-off character does so.
//
// A BLEND (RagdollActivation::blendSeconds) shows the animation turning into the bodies' pose over that long, joint by joint in each parent's
// frame, while a simulated animator plays on. The bodies simulate from the first tick as they would without it: only the pose read is mixed.
// One that replaces a partial ragdoll turns the limb that ragdoll held from how it showed (blendFrom), not from the animation: nothing jumps.

#include "core/Components.hpp"
#include "core/Ragdoll.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

namespace Supersonic {

// AUTHORED: how this character ragdolls. A character without it ragdolls with these defaults and a definition generated from its rig.
struct RagdollComponent {
    std::string definitionPath;  // empty: generated from the rig (Ragdoll::Generate)
    std::uint32_t layer{CollisionLayer::kDefault};
    std::uint32_t collidesWith{CollisionLayer::kAll};
    bool selfCollide{false};
    float freezeAfter{2.0f};  // seconds all of it sleeps before it is frozen; 0: never
    // A ragdoll none of whose bodies has moved this far (metres) in a second is put to sleep: the solver leaves a heap of joints creeping at speeds
    // the physics' own sleeping does not pass over. 0: only the physics' own sleeping.
    float restDistance{0.05f};
    // The joints' limits yield like a spring of this many Hz (critically damped); 0: hard stops, which pull the joints of a heap apart by
    // centimetres.
    float limitFrequency{12.0f};
};

struct RagdollLink {
    std::uint32_t joint{0};
    entt::entity body{entt::null};
    glm::mat4 bind{1.0f};  // the joint in the body's frame
};

// A joint a blend turns from somewhere other than the animation: its matrix in its parent's frame (a root's: in the model's).
struct RagdollBlendJoint {
    std::uint32_t joint{0};
    glm::mat4 local{1.0f};
};

// SIMULATION STATE, on the character while it is a ragdoll. Never authored.
struct RagdollStateComponent {
    std::uint64_t serial{0};  // the order of activation; the cap freezes the lowest
    bool frozen{false};
    float asleepFor{0.0f};
    float stillFor{0.0f};                // seconds since a body last moved restDistance from where `stillAt` has it
    bool resting{false};                 // the system put them to sleep
    std::vector<glm::vec3> stillAt;      // one a link
    bool wasPlaying{false};  // the animator's `playing` before; with none, whether the rig has clips (the windowed app gives such a rig a playing one)
    std::vector<RagdollLink> links;       // parents first; empty once frozen
    std::vector<RagdollLink> anchors;     // a partial one: the kinematic bodies the animation moves; empty for a whole one
    float blendSeconds{0.0f};             // a blend still going; 0: none, or over
    float blendFor{0.0f};                 // and how long it has gone
    std::vector<RagdollBlendJoint> blendFrom;  // a blend that replaced a partial one: how the limp joints showed; empty otherwise
    std::vector<glm::mat4> rest;          // every joint at the spawn, relative to its parent (above the first bone: to the first bone's)
    std::vector<glm::mat4> frozenPose;    // frozen: every joint's model matrix
};

// SIMULATION STATE, on each body of a ragdoll.
struct RagdollBoneComponent {
    entt::entity owner{entt::null};
    std::uint32_t joint{0};
};

// Registry context, set by a game.
struct RagdollSettings {
    std::uint32_t maxBodies{96};
    // Keep a limb that is past its swing cone from being pulled back into the floor by its own joint, where the spring can otherwise leave it lying inside
    // (PhysicsSystem.cpp). Off: a ragdoll simulates as it always has. A game sets it before its first tick, as it sets maxBodies; a recording made with it
    // on replays with it on. It acts on a floor of static colliders or kinematic bodies (a surface facing up against gravity), not on walls or on the world
    // ground plane. The state hash folds it when on, so a peer or a replay that differs is told at its first checkpoint; no save or recording carries it, so
    // the game sets it in each run, as it sets maxBodies.
    bool keepLimbsOutOfLevel{false};
};

// Definitions read from files, by path, and definitions a game makes in code. Registry context.
class RagdollLibrary {
public:
    static RagdollLibrary& For(entt::registry& registry);

    // The definition at `path`, read the first time it is asked for. nullptr for a file that cannot be read or is not one (ErrorOf says why); that
    // answer is kept, and logged once, until a Reload. The pointer is good until the next Reload.
    const RagdollDefinition* Acquire(const std::string& path);

    // A definition made in code, under a key a RagdollComponent can name.
    void Insert(const std::string& key, RagdollDefinition definition);

    // Reads `path` again. True when a new definition replaced what was there; a file that no longer loads keeps the one that did.
    bool Reload(const std::string& path);
    // Reload, for a path that has been asked for; false otherwise.
    bool ReloadIfAsked(const std::string& path);

    // The digest of the content at `path` for the state hash (read now if it was not, so cold and warm answer alike); 0 when it cannot be read.
    static std::uint64_t ContentDigest(const entt::registry& registry, const std::string& path);
    // 0 for a path with no definition.
    std::uint64_t DigestOf(const std::string& path) const;
    std::string ErrorOf(const std::string& path) const;

private:
    struct Slot {
        std::optional<RagdollDefinition> definition;
        std::uint64_t digest{0};
        std::string error;
    };
    void apply(RagdollDefinition definition, Slot& slot);

    // std::map: a node does not move when another is added.
    std::map<std::string, Slot> m_slots;
};

struct RagdollActivation {
    std::vector<glm::mat4> pose;  // the model matrices of every joint (recorded state); empty: the animator's or the rest pose
    std::optional<glm::vec3> velocity;  // of every body; without one, the character's rigid body's
    glm::vec3 impulse{0.0f};
    std::optional<glm::vec3> impulsePoint;  // world; the bone nearest it is pushed there. Without one the first bone is, at its centre.
    // A PARTIAL ragdoll: bodies only for the bones at and below this joint (a name, or the key of Ragdoll::JointKeys). Empty: all of them. A
    // joint with no bone at or below it is refused; one with every bone below it gives a whole ragdoll.
    std::string from;
    // Over this long the pose read goes from the animation to the bodies (above). 0, or with no simulated animator: at once.
    float blendSeconds{0.0f};
};

class RagdollSystem {
public:
    // False (and nothing changes) for an entity that is already a ragdoll or cannot be one: no rig, a definition that does not load or names a
    // joint the rig has not, more bones than RagdollSettings::maxBodies. A PARTIAL ragdoll is not in the way of a WHOLE one: the new one takes
    // its place, spawning in the pose it showed.
    static bool Activate(entt::registry& registry, entt::entity character, const RagdollActivation& activation = {});

    // The bodies and the state go, and an animator the ragdoll stopped plays again if it did. False for an entity that is not a ragdoll.
    static bool Deactivate(entt::registry& registry, entt::entity character);

    // Keeps the pose and destroys the bodies. False for an entity that is not a ragdoll, is frozen already or is a partial one.
    static bool Freeze(entt::registry& registry, entt::entity character);

    static bool IsRagdoll(const entt::registry& registry, entt::entity entity);
    static bool IsPartial(const entt::registry& registry, entt::entity entity);
    // Whether `body` is a bone of a partial ragdoll of `whole`, or of an entity under it: the character's own body to a query that ignores `whole`.
    static bool IsPartialLimbOf(const entt::registry& registry, entt::entity body, entt::entity whole);

    // What the limbs of a PARTIAL ragdoll of `character` pass through, itself first: its own collider and those of its parents up to the first that has a
    // rigid body or a character controller (a capsule over a model, the usual shape), and the body its root motion moves (RootMotionComponent::body).
    // What that body is parented to (a lift, a ship) is the world to them. A whole ragdoll passes the character's own collider alone.
    static std::vector<entt::entity> OwnColliders(const entt::registry& registry, entt::entity character);

    // The bodies that all ragdolls hold, anchors included.
    static std::size_t BodyCount(const entt::registry& registry);

    // The model matrices of every joint of the ragdoll's rig, as its bodies have them now (frozen: as they were kept): a bone's joint follows its
    // body, every other joint hangs from its parent as at the spawn. False (and `out` untouched) for an entity that is not a ragdoll or whose rig
    // is not the one it spawned from.
    static bool ModelPose(entt::registry& registry, entt::entity character, std::vector<glm::mat4>& out);
    // The same for a caller that has the rig (the pose pass).
    static bool ModelPose(entt::registry& registry, entt::entity character, const Skeleton& skeleton, std::vector<glm::mat4>& out);

    // In the tick's physics step, before the solver: the anchors of every partial ragdoll are moved to where the animation has their joints.
    // Nothing at all in a registry with no ragdoll.
    static void Drive(entt::registry& registry, float tickSeconds);

    // In the tick's physics step, after the solver: bodies of a character that is gone are destroyed, a blend goes on, and a ragdoll that has
    // lain asleep long enough, or whose character is switched off, is frozen (a partial one let go). Nothing at all in a registry with no ragdoll.
    static void Tick(entt::registry& registry, float tickSeconds);
};

} // namespace Supersonic

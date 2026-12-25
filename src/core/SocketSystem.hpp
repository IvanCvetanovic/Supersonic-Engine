#pragma once

// Sockets (S18, step 4): an entity that rides a named joint of a skinned entity's skeleton.
//
// A sword in a hand, a lantern on a belt, a particle emitter at a muzzle: the prop is an ordinary entity with a
// BoneAttachComponent, and while the skeleton animates the prop's WORLD matrix is (a light on it follows: the renderer reads that matrix
// after Apply; a spot light's aim is its own world-space `direction`, as for every light. An EMITTER spawns at the joint too, one frame
// behind, because the particle system runs before the poses: it asks SocketedWorld, below)
//
//     world(skinned entity) * joint model matrix * offset matrix
//
// where the joint model matrix is the joint's transform in the skinned entity's own space at the pose this frame drew
// (AnimationSystem::JointModelMatrix) and the offset is the component's position, Euler rotation (radians) and scale, the
// same TRS TransformComponent has. The prop's own TransformComponent is not read while it is attached. Its children follow:
// they are placed relative to the new matrix as the transform pass places a child relative to its parent.
//
// WHEN, AND WHY IT IS PRESENTATION. The pose a joint has comes from AnimationSystem::EvaluatePoses, which runs once a frame
// on the FRAME clock after the frame's ticks and its two transform passes, and (by an order the frame keeps, see
// SupersonicApp::Run) after RenderSystem::SyncResources. Apply runs immediately after it, rewrites the world matrices of the
// attached entities and their descendants, and the renderer and the debug view read them from there. The editor's gizmo and its picking read earlier in the frame
// (BuildUI, between the two transform passes, before the poses exist), so they see the prop where the transform pass put it, not in the hand; and the debug
// view's collider outline is a collider's matrix as Apply left it, that is the prop in the hand, which is not where the solver collides it (the solver
// used the restored matrix).
// Nothing that is simulated may depend on them: the tick reads the world matrices the LAST transform pass left (a parented
// collider reads its parent's, the H1 cache), and a matrix the pose changed would make the tick a function of the frame clock.
// So Apply remembers what each matrix was before it wrote, and Restore, called at the top of the next frame before anything
// runs, puts every one back: the tick sees exactly the matrices a world without sockets would have had, and the next transform
// pass recomputes everything as it always did. Skeletal animation is not on the tick; a socket is where a model's hand IS on
// the screen, and never where a game decides a hit is (documented in ARCHITECTURE.md, "Sockets").
//
// WHAT IS LEFT ALONE. An attachment with no target (an empty `skinned` and no hierarchy parent, or an id that names nothing),
// a target with no rig or a rig that has not been evaluated, a joint the skeleton does not have, a non-finite matrix, a
// switched-off prop or target, and every member of a cycle (a socketed prop that carries a socket whose target is the first
// prop) leave the entity where the transform pass put it. Each such entity is named once in the log until it resolves. Nothing
// is thrown and nothing hangs.
//
// NOT THE DRAW. The pose is followed whatever the renderer draws: an owner at an unskinned level of detail (HK3) or left out of a
// full joint palette (HK1, drawn in bind pose) stands still while its prop keeps moving with the joint (ARCHITECTURE.md, "Sockets").
//
// ORDER. Attachments are placed in dependency order, whatever order the entities were made in: a prop is placed after the
// attachment that places its target (or an ancestor of its target), so a socketed prop may carry a socket.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/AnimationLibrary.hpp"
#include "core/ComponentFields.hpp"
#include "core/Skeleton.hpp"

namespace Supersonic {

struct JointPose;

struct BoneAttachComponent {
    // The skinned entity whose joint this follows, by stable id (core/EntityIds.hpp). EMPTY (0) means the entity's hierarchy
    // parent, which is the form to use in a prefab: an id names an entity within one load of one scene.
    EntityRef skinned;

    // The joint's name in that entity's skeleton (the glTF node's name).
    std::string joint;

    // The prop's transform relative to the joint, in the joint's space: translation, Euler angles in radians (the order
    // TransformComponent uses) and scale.
    glm::vec3 offsetPosition{0.0f};
    glm::vec3 offsetRotation{0.0f};
    glm::vec3 offsetScale{1.0f};
};

struct SocketResult {
    uint32_t attached{0};    // attachments placed this frame
    uint32_t unresolved{0};  // attachments left where the transform pass put them (and not switched off)
};

class SocketSystem {
public:
    // The offset as a matrix: exactly TransformComponent{offsetPosition, offsetRotation, offsetScale}::getModelMatrix().
    static glm::mat4 OffsetMatrix(const BoneAttachComponent& attach);

    // The index of the joint named `name`, or -1. The FIRST joint of a name wins, and an empty name finds none: a joint with no
    // name, and a later joint whose name an earlier one has, cannot be the target of a socket (see DescribeJoint).
    static int FindJoint(const Skeleton& skeleton, const std::string& name);

    // What a joint is to a picker: the label to list it under and whether naming it reaches IT. A socket stores a joint's NAME
    // and FindJoint's first match wins, so only a joint that has a name and is the first of it can be chosen; any other is listed
    // (so a person sees the rig as it is) under a label that says why, with `targetable` false. Labels are distinct for distinct
    // joints (a picker may use one as an ImGui id: two widgets of one label share it). An index past the joints is not chosen.
    struct JointChoice {
        std::string label;
        bool targetable{false};
    };
    static JointChoice DescribeJoint(const Skeleton& skeleton, size_t index);

    // The presentation pass. Call once a frame after AnimationSystem::EvaluatePoses, which must itself follow the frame's
    // transform passes. Does nothing (one empty view test) when no entity has a BoneAttachComponent.
    static SocketResult Apply(entt::registry& registry, const AnimationLibrary& library);

    // Joint `joint`'s world matrix on `entity`'s skeleton, times `offset` (HK2): the entity's world matrix (with any socket the entity itself
    // rides placed) times the joint's model matrix from the LAST evaluated pose. FRAME scope, and one frame behind: a layer asks before this
    // frame's poses exist and reads last frame's, so it places a muzzle light or a flash and is never an input to a tick, the state hash or
    // a hit (a shot's origin comes from tick state). Nothing when the entity is switched off, has no rig or no pose yet, or has no such
    // joint; a name or an index the rig does not have is logged once.
    static std::optional<glm::mat4> JointWorld(entt::registry& registry, const AnimationLibrary& library, entt::entity entity,
                                               const std::string& joint, const glm::mat4& offset = glm::mat4(1.0f));
    static std::optional<glm::mat4> JointWorld(entt::registry& registry, const AnimationLibrary& library, entt::entity entity,
                                               int joint, const glm::mat4& offset = glm::mat4(1.0f));

    // The same two for a LAYER, which holds no library: the rigs are the ones the app published in the registry's context. Nothing where
    // none are published (a headless host poses nothing).
    static std::optional<glm::mat4> JointWorld(entt::registry& registry, entt::entity entity, const std::string& joint,
                                               const glm::mat4& offset = glm::mat4(1.0f));
    static std::optional<glm::mat4> JointWorld(entt::registry& registry, entt::entity entity, int joint,
                                               const glm::mat4& offset = glm::mat4(1.0f));

    // Where an entity that rides a socket, or hangs under one that does, is placed by it at the last evaluated pose: what the next Apply
    // would write for it if the pose did not move. Nothing for an entity that rides none, or whose socket cannot be placed: the transform
    // pass's answer holds, as it does while the rig has no pose yet (the first frame after a load). The particle system asks, so an emitter
    // at a muzzle spawns at the muzzle, one made this frame included.
    //
    // `live`, when given, is one entity's pose as it is being worked on, before its palette is composed: a socket on that entity reads it
    // instead of the palette of the frame before (inverse kinematics reaching for a prop the character being solved carries).
    struct LivePose {
        entt::entity entity{entt::null};
        const Skeleton* skeleton{nullptr};
        const std::vector<JointPose>* pose{nullptr};
    };
    static std::optional<glm::mat4> SocketedWorld(const entt::registry& registry, const AnimationLibrary& library, entt::entity entity,
                                                  const LivePose* live = nullptr);

    // Puts back every world matrix the last Apply replaced, bit for bit. Call at the top of the next frame, before anything
    // reads a world matrix. Harmless when there is nothing to put back.
    static void Restore(entt::registry& registry);
};

} // namespace Supersonic

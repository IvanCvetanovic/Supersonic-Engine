#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/PhysicsSystem.hpp"
#include "core/WorldShapes.hpp"

namespace Supersonic {

// THE PHYSICS WORLD, MADE VISIBLE.
//
// Colliders, joints and the last tick's contacts, written into the world-space shape buffer (core/WorldShapes.hpp) once a
// frame, just before the renderer consumes it. Until this, nothing showed what the solver was colliding with: a crate that
// would not fall, a hinge that would not swing and a trigger that never fired were all "the physics is wrong" and nothing
// could say which shape, where.
//
// OFF, and not part of any scene. Everything here is a view option, so none of it is a component, a RenderSettings field
// (written into scene files) or a PhysicsSettings field (read by the state hash): a scene must not be able to ship with
// debug lines on, and a hash must not see a view option. DebugDrawSettings and DebugDrawStats live in the registry's context,
// which survives a scene load, and nothing here is ever written by the simulation or read by it. The emitter only READS the
// registry (and the caches the solver reads through), draws no random number and reads no clock.
//
// THE PICTURE IS HELD TO THE SOLVER, not to the component's description of itself. PhysicsSystem places a collider by rules
// of its own - which of two colliders on one entity collides, which column of the world matrix is an axis, what a
// non-uniform scale does to a sphere, where a hull's origin is, that a heightfield has ONE scale - and the emitter repeats
// them rather than sharing them (a shared function would mean editing the solver's hot gather, and a bit change there is
// not worth a debug aid). A later change to those rules therefore makes the picture lie unless this follows, and
// tests/test_debugdraw.cpp is the guard: it asks the solver itself whether a probe just outside and just inside each drawn
// face touches.
//
// Where a line is drawn is where the frame SHOWS the body (the interpolated pose, through WorldTransformComponent), which
// between two ticks of a display faster than the tick is not the pose the solver last used.
//
// WHAT IT DOES NOT SHOW, known and measured rather than assumed:
//  * THE GROUND PLANE. PhysicsSettings::hasGroundPlane / groundPlaneY is a collider with no entity, and the solver resolves a body
//    against it directly rather than through a Contact, so it has no outline here and a body resting on it has no contact arrow
//    either. A body that rests on nothing drawn and has no contact is resting on the plane.
//  * A HEIGHTFIELD UNDER A NON-UNIFORM SCALE, along an axis whose scale is not the largest. The outline is the field the solver's
//    narrow phase has (ONE scale, the largest column's, in all three directions). The solver's broad phase box for a heightfield is
//    built from the per-axis world matrix instead, so a body beyond that box is never tested: under scale (1, 2, 3) the solver
//    collides in x only from -8.5 to 7.5 where the outline spans -25.5 to 22.5 (measured with a 17 x 17 field and a probe sphere).
//    The outline is right for a uniform scale and along the largest axis; the rest is the solver's inconsistency, not the
//    drawing's, and is left for the card that touches that rule. test_debugdraw holds the sideways extent where the two agree.

// What to draw, and how. The four switches (colliders, joints, contacts and hitboxes) are --debug-draw and the editor's View menu; the
// rest are knobs.
struct DebugDrawSettings {
    bool colliders{false};
    bool joints{false};
    bool contacts{false};

    // Draw into the overlay list (the depth test off) so an outline shows where geometry would hide it: inside an opaque mesh
    // or tile, or at the depth of the surface it is the shape of. Off, the lines are tested against the scene like any other
    // world shape. On is the default because a collider outline is wanted exactly there.
    bool throughGeometry{true};

    // A heightfield is drawn as a net of every `heightfieldStride`-th vertex in both directions (and the last), widened until
    // the drawing fits kHeightfieldLineBudget lines. 1 is every vertex.
    uint32_t heightfieldStride{4};

    // With the colliders on, the boxes of the leaves of each triangle mesh's tree as well (HP11).
    bool meshBvh{false};

    // A contact's arrow is 0.25 plus its penetration times this long.
    float contactScale{1.0f};

    // HP7: the hit zones bound to skeletons (core/HitboxSystem.hpp), the shapes its ray query sees. Last, so that the members before it
    // keep their places.
    bool hitboxes{false};

    // HS9: what the AI agents are thinking (core/AiDebug.hpp): path, target, links, velocity, perception cone. Appended.
    bool ai{false};

    // Draw `selected` and what is under it in the hierarchy, and nothing else, of every class: colliders, joints (either end), contacts
    // (either side), hit zones and the AI overlay with its labels. A `selected` that is null or destroyed draws nothing. The editor
    // (View > Debug Draw > Selected only) writes `selected` every frame it builds its UI; a game without the editor sets both itself.
    // There is no --debug-draw word for it: a command line has no selection. Appended.
    bool selectedOnly{false};
    entt::entity selected{entt::null};

    // Whether what belongs to `entity` is drawn under these settings: always, unless selectedOnly.
    bool Shows(const entt::registry& registry, entt::entity entity) const;

    bool Any() const { return colliders || joints || contacts || hitboxes || ai; }
};

// What the last emission drew, in lines (both lists), and what it could not fit. Written by the app after each emission and
// read by the editor's statistics panel (one frame late: the renderer clears the shapes once it has used them) and by the
// [DebugDraw] block of a --frames run.
struct DebugDrawStats {
    uint32_t colliderLines{0};
    uint32_t jointLines{0};
    uint32_t contactLines{0};
    // Lines a script drew through the plugin ABI's debug block. Always zero until that block lands (S22a's step 6 waits for the
    // ABI minor that carries it); kept so the struct, the editor row and the [DebugDraw] block do not change shape when it does.
    uint32_t scriptLines{0};
    // Vertices THIS emission asked for and WorldShapes refused because the buffer was full.
    uint32_t droppedVertices{0};
    // HP7: the lines of the hit zones.
    uint32_t hitboxLines{0};
    // HS9: the lines of the AI overlay.
    uint32_t aiLines{0};

    uint32_t TotalLines() const { return colliderLines + jointLines + contactLines + scriptLines + hitboxLines + aiLines; }
};

// The colour of each class. Display-intent values, every channel at or below 0.8: under LinearHdr a shape's colour is linear
// and goes through the tone map (a linear 0.8 comes out near 0.70 once encoded) and stays under the bloom threshold, and
// under DisplayEncoded the same numbers are display values that the composite only clamps - the same hues, somewhat brighter.
// The owner chooses the palette; these are a readable first one.
struct DebugDrawPalette {
    glm::vec4 staticBody{0.60f, 0.60f, 0.66f, 1.0f};    // a collider with no rigid body: level geometry
    glm::vec4 dynamicBody{0.30f, 0.78f, 0.32f, 1.0f};   // awake and simulated
    glm::vec4 sleeping{0.30f, 0.46f, 0.80f, 1.0f};      // a rigid body that has settled
    glm::vec4 kinematic{0.80f, 0.54f, 0.20f, 1.0f};     // moved by code
    glm::vec4 trigger{0.80f, 0.80f, 0.22f, 1.0f};       // a volume that reports and does not push (any of the above)
    glm::vec4 joint{0.22f, 0.74f, 0.76f, 1.0f};
    glm::vec4 jointBroken{0.80f, 0.16f, 0.16f, 1.0f};   // broken, and the far end of a Distance joint's strain
    glm::vec4 contact{0.80f, 0.24f, 0.62f, 1.0f};
    glm::vec4 hitbox{0.55f, 0.24f, 0.80f, 1.0f};        // a hit zone (HP7)
    // HS9, the AI overlay.
    glm::vec4 aiAgent{0.80f, 0.80f, 0.80f, 1.0f};       // the cross on an agent
    glm::vec4 aiPath{0.20f, 0.55f, 0.80f, 1.0f};        // the way it is going and where it ends
    glm::vec4 aiLink{0.80f, 0.56f, 0.34f, 1.0f};        // a line to an entity its blackboard names
    glm::vec4 aiPoint{0.80f, 0.80f, 0.45f, 1.0f};       // a point its blackboard holds
    glm::vec4 aiVelocity{0.35f, 0.80f, 0.35f, 1.0f};    // where it is moving
    glm::vec4 aiPreferred{0.20f, 0.60f, 0.45f, 1.0f};   // where the crowd says it wanted to move
    glm::vec4 aiPerception{0.64f, 0.64f, 0.24f, 1.0f};  // its cone
};

// The last tick's contacts, kept for the view.
//
// The app's per-frame list is cleared at the top of every simulating frame and refilled once per tick, so on a frame that runs
// no tick (a 30 Hz scene drawn at 60 frames a second, or a display faster than the tick) it is EMPTY, and a view drawn from it
// would blink on and off. The view keeps its own copy, REPLACED at the end of every tick (so it holds that whole tick's
// contacts, earlier physics substeps included) and cleared where the world it describes is gone: when the editor stops, and
// when a scene load succeeds. While paused it is kept, which is what a paused simulation shows: a frozen view of the last tick.
class DebugContactMemory {
public:
    // Replaces what is held: this tick's contacts are the last tick's for every frame until the next one.
    void OnTick(const std::vector<PhysicsSystem::Contact>& contacts) { m_held = contacts; }
    void Clear() { m_held.clear(); }
    const std::vector<PhysicsSystem::Contact>& Held() const { return m_held; }

private:
    std::vector<PhysicsSystem::Contact> m_held;
};

namespace DebugDraw {

// The most lines one heightfield may take, whatever its size: a 64 x 64 field must not eat the buffer.
constexpr uint32_t kHeightfieldLineBudget = 4096;

// The most edge lines one triangle mesh takes (every n-th edge past it), and the most lines its leaf boxes take.
constexpr uint32_t kMeshLineBudget = 8192;

// A hinge's arc is drawn this far from its anchor, and the spoke at the current angle reaches this far; the axis arrow is
// kHingeAxisLength long. World units, so they are small beside a door and large beside a hair clip: a debug aid.
constexpr float kHingeArcRadius = 0.35f;
constexpr float kHingeSpokeLength = 0.45f;
constexpr float kHingeAxisLength = 0.5f;

// Everything the settings ask for, into `shapes`, and what it added. `held` is the last tick's contacts (DebugContactMemory::
// Held()), or null for none. Never writes a component. The registry is not const because the hull and terrain caches the solver
// reads through are reached through it; call it between steps, never inside one.
DebugDrawStats Emit(entt::registry& registry, WorldShapes& shapes, const DebugDrawSettings& settings,
                    const std::vector<PhysicsSystem::Contact>* held, const DebugDrawPalette& palette = {});

// One class each, and the lines it added (both lists). Public so a game can draw one without the others. Each does its
// own work whatever the settings' switches say (only throughGeometry, heightfieldStride, contactScale and selectedOnly with
// selected are read; EmitColliderOf draws the entity it was given whatever selectedOnly says).
uint32_t EmitColliders(entt::registry& registry, WorldShapes& shapes, const DebugDrawSettings& settings,
                       const DebugDrawPalette& palette = {});
// The lines of ONE entity's effective collider (the solver's precedence), whatever its activation: for a caller that draws one chosen
// entity, as the editor's Collider tool does for a Hull or a Heightfield, whose outline is the debug view's. Returns the lines added;
// zero for an entity that is gone, has no world transform or has no collider.
uint32_t EmitColliderOf(entt::registry& registry, WorldShapes& shapes, entt::entity entity, const DebugDrawSettings& settings = {},
                        const DebugDrawPalette& palette = {});
uint32_t EmitJoints(entt::registry& registry, WorldShapes& shapes, const DebugDrawSettings& settings,
                    const DebugDrawPalette& palette = {});
uint32_t EmitContacts(entt::registry& registry, WorldShapes& shapes, const DebugDrawSettings& settings,
                      const std::vector<PhysicsSystem::Contact>& contacts, const DebugDrawPalette& palette = {});

// Where a contact is drawn from. PhysicsSystem::Contact has no point (the solver has one at the moment it pushes the contact,
// and a later card gives Contact a field for it), so this is the centre of the intersection of the two colliders' world
// bounding boxes: for a ball on a floor, the touching patch; for two overlapping boxes, inside the overlap. APPROXIMATE, and
// kept behind this one function so the exact point replaces it in one place. A large floor is right horizontally and not on a
// tilted surface, and a hull's bounds are the box of its box.
//
// False, with no throw, when either entity is gone or has lost its collider or transform: the held list names entities a
// script or the editor may have destroyed since the tick, and EnTT hands a recycled index a new version, so valid() catches
// a handle that was reused too.
bool ContactPoint(entt::registry& registry, const PhysicsSystem::Contact& contact, glm::vec3& outPoint);

// The two ends of a joint in world space, the way the solver places them: this entity's world origin plus its basis times
// `anchor`, and the connected body's the same with `connectedAnchor`, or `connectedAnchor` itself (a world position) when
// there is no connected body. `outHasB` is false when the joint names a connected body that is gone or has no transform, which
// the solver ignores the joint for. False when this entity has no transform.
bool JointAnchors(const entt::registry& registry, entt::entity joint, glm::vec3& outA, glm::vec3& outB, bool& outHasB);

// A hinge's geometry as the solver derives it (from the same lines of PhysicsSystem, filled into a Joints::Constraint):
// the world axis and the two reference directions, and the angle Joints::HingeAngle reads from them, which is A turned
// relative to B about the axis (zero where the references coincide). The arc and the spoke are drawn from `referenceB`.
struct HingeFrame {
    glm::vec3 anchor{0.0f};
    glm::vec3 axis{0.0f, 1.0f, 0.0f};
    glm::vec3 referenceA{1.0f, 0.0f, 0.0f};
    glm::vec3 referenceB{1.0f, 0.0f, 0.0f};
    float angle{0.0f};
    bool useLimit{false};
    float minAngle{0.0f};   // ordered, as the solver orders them
    float maxAngle{0.0f};
};
bool HingeFrameOf(const entt::registry& registry, entt::entity joint, HingeFrame& out);

// A Distance joint's line colour by its strain: the joint colour at the length it holds and the broken colour from a stretch or
// squeeze of a quarter of it, in between by how far.
glm::vec4 DistanceStrainColour(float length, float distance, const DebugDrawPalette& palette);

// The [DebugDraw] block a --frames run prints for the classes that were on: "[DebugDraw] Lines per frame over N frame(s),
// median and worst:" and a row ("  Collider lines: <median> (worst <worst>)") for each of colliders, joints, contacts and
// hitboxes that was on (zero shown: a view that drew nothing says so), a "  Dropped vertices" row if any frame dropped any, and, with the
// contacts on, "  Frames with contact lines: N of M". Empty when no class was on or there are no frames. A pure function of
// its inputs, which is the whole reason it is here and not in the app.
std::string FormatDebugDrawBlock(const std::vector<DebugDrawStats>& frames, const DebugDrawSettings& settings);

} // namespace DebugDraw

} // namespace Supersonic

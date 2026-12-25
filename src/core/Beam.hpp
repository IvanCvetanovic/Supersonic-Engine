#pragma once

// THE BEAM (HP9): a stretched quad between two points, for a tracer or a laser. It is drawn on the particle pass (HK14): a camera-facing quad with a gradient picture, sorted back to front
// with the particles and batched with what shares its picture, blend and lighting, with no shader and no pipeline of its own. Presentation only: nothing here is stepped, hashed or
// checkpointed, and the simulation reads none of it.
//
// The quad runs from a TAIL to a HEAD: the picture's u runs 0 at the tail to 1 at the head, and v across the width. `start` and `end` are in the entity's space (its world matrix applies).
// A beam with `trail` above 0 on an entity that also has a ProjectileComponent is a tracer instead: the head is where the projectile is and the tail is back along its velocity, at most
// `trail` metres and no further than where this leg of its flight began (where it was fired or last bounced, so it never passes back through what it bounced off); start and end are
// not read. The leg's start is noted around the mover (core/WeaponEffects.hpp); without it the tail is at most what speed times flight time gives.

#include <cstdint>
#include <optional>
#include <string>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Components.hpp"
#include "renderer/Frustum.hpp"

namespace Supersonic {

struct BeamComponent {
    glm::vec3 start{0.0f};
    glm::vec3 end{0.0f, 0.0f, -1.0f};
    float width{0.05f};                  // metres across
    glm::vec4 color{1.0f};               // linear; above 1 is HDR and blooms
    std::string texturePath;             // the gradient; "" is flat
    MaterialComponent::BlendMode blend{MaterialComponent::BlendMode::Additive};
    bool unlit{true};
    float trail{0.0f};                   // metres of tracer behind a projectile; 0 draws start to end

    // ---- runtime, resolved by RenderSystem::SyncResources: not scene data ----
    uint32_t textureID{0};
    uint32_t quadMeshID{0};

    // ---- runtime, kept by WeaponEffects around the mover: not scene data, not hashed, gone with a load ----
    glm::vec3 legStart{0.0f};            // where a tracer's trail may begin: where its projectile was fired or last bounced
    bool legStartKnown{false};
};

namespace Beams {

struct Segment {
    glm::vec3 tail{0.0f};
    glm::vec3 head{0.0f};
};

// The unit quad's matrix for a beam: its x from `tail` to `head` (the whole length), its y across the beam and `toEye`, `width` metres, and its front toward the eye. Nothing for a beam
// that cannot be drawn: no length, no width, or a number that is not finite. Seen end-on (or with no usable `toEye`) it still has a width in some direction across the beam. Pure.
std::optional<glm::mat4> Model(const glm::vec3& tail, const glm::vec3& head, float width, const glm::vec3& toEye);

// What faces a point: the camera for a perspective view, the reverse of the view direction for an orthographic one.
glm::vec3 ToEye(const Frustum& frustum, const glm::vec3& viewPosition, const glm::vec3& point);

// A tracer `age` seconds after it left `from` for `to` at `speed`: the head is `speed * age` along, stopping at `to`, and the tail is `length` behind where the head would be (a `length`
// that is not above 0 is the whole way). Nothing once the tail reaches `to`, or for a tracer that would never end (no distance, a speed that is not above 0, a number that is not
// finite). At age 0 it has no length. Pure.
std::optional<Segment> TracerSegment(const glm::vec3& from, const glm::vec3& to, float speed, float length, float age);

// The trail of a projectile at `position` moving at `velocity`, `flownSeconds` after it was fired: from there back along the velocity, at most `trail` metres and at most what it has
// flown. With `legStart` (where it was fired or last bounced) that is at most the straight distance from there, which is never more than it flew from it and keeps the tail on the near
// side of the surface it bounced off; without, at most speed x `flownSeconds`. A tail equal to the head (nothing to draw) for a projectile at rest, not yet moved, or with a velocity that
// is not finite. Pure.
Segment ProjectileTrail(const glm::vec3& position, const glm::vec3& velocity, float trail, float flownSeconds, const std::optional<glm::vec3>& legStart = std::nullopt);

// The two points the beam of `entity` is drawn between, in world space, as of the world matrices that are there (the resolved one, else the chain composed now). Nothing for an entity
// with no beam or no transform. A projectile's trail counts its flight in ticks of the simulation clock.
std::optional<Segment> SegmentOf(const entt::registry& registry, entt::entity entity);

} // namespace Beams

} // namespace Supersonic

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <entt/entt.hpp>

#include <glm/glm.hpp>

// HIT ZONES THAT FOLLOW A SKELETON (HP7). A collider belongs to an entity; a joint is not one. A HitboxSetComponent is a list of shapes, each
// bound to a joint of the pose the tick computes (HP5, core/SimAnimator.hpp), so that a ray or a projectile can say which part of a character it
// met. No entities and no solver bodies are made per zone.
//
// Nothing here does anything for a registry with no HitboxSetComponent.
namespace Supersonic {

// The most zones a scene file may give one entity; what is past it is dropped with a warning.
inline constexpr std::size_t kMaxHitboxes = 256;

enum class HitboxShape : std::uint8_t { Sphere, Capsule, Box };

struct Hitbox {
    std::string joint;                    // the rig's joint it moves with, by name (the first of the name)
    HitboxShape shape{HitboxShape::Capsule};

    // Where the shape is in the joint's space: a place, and Euler angles in radians in the Transform's convention (Rx * Ry * Rz). A capsule
    // runs along its own Y.
    glm::vec3 offset{0.0f};
    glm::vec3 rotation{0.0f};

    float radius{0.1f};                   // sphere and capsule
    float height{0.4f};                   // capsule: the TOTAL height, caps included, as CapsuleColliderComponent
    glm::vec3 halfExtent{0.1f};           // box

    std::uint32_t group{0};               // a number the game chooses (head, torso, limb, ...)
    float damage{1.0f};                   // the multiplier a hit on it reports
    std::uint32_t layer{1u};              // the bits a query's layerMask meets (CollisionLayer::kDefault)
};

// Authored: on the entity that has the skinned mesh and the simulated animator. Its zones are a pure function of that animator's state and the
// entity's transform, so there is nothing of them to save or to hash.
struct HitboxSetComponent {
    std::vector<Hitbox> hitboxes;
};

} // namespace Supersonic

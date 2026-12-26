#pragma once

// THE GLUE FROM A HIT TO WHAT IS SEEN AND HEARD (HP9): the muzzle flash, and the surface table's answer to where a shot landed.
//
// Everything here is presentation. An effect is made in the effects world (core/EffectsWorld.hpp) and a sound is a request on PresentationCueQueue, which the audio system drains on the
// frame: neither is read by the tick, neither is in the state hash, a checkpoint or a recording, and no simulation random stream is drawn from. A game that writes no code puts a
// WeaponFeedbackComponent on a projectile's prefab; a hitscan game, or one that wants its own rule, calls Muzzle and Impact itself. A registry with neither costs one empty view test.

#include <cstdint>
#include <string>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/SurfaceId.hpp"

namespace Supersonic {

// What a projectile (HP1) shows and sounds like. Read in the tick's `physics` step; authored, not hashed.
struct WeaponFeedbackComponent {
    std::string muzzlePrefab;            // played where and as the shot leaves, on its first tick; "" is none
    std::string surfaceTable;            // the table its hits read; "" is the game's own (SurfaceLibrary)
    bool impacts{true};                  // whether a hit plays the surface's effect and cue and leaves its decal
};

namespace WeaponEffects {

// The Euler rotation (radians, TransformComponent's) that turns +Y to `up`: how an impact stands on its surface and a flash along its shot. None for a zero or non-finite `up`.
glm::vec3 RotationFromUp(const glm::vec3& up);

struct ImpactSite {
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};      // out of the surface
    SurfaceId surface{kDefaultSurface};
    std::uint64_t counter{0};                // the cue's variation: a tick (or any count the caller keeps)
    std::uint64_t key{0};                    // and who made it (RandomService::EntitySalt of the shooter or the projectile)
    std::string table;                       // "" is the game's own surface table
    entt::entity on{entt::null};             // what was struck: the decal rides it (HP4). null: the decal stays in the world
};

// A flash: `prefab` in the effects world at `position`, +Y along `direction`. entt::null for no prefab or one that cannot be had. BeforeProjectiles makes a projectile's flash its
// shooter's (EffectsWorld::SetOwner), and Impact an impact what it struck's, so that the fog of war can hide them (core/FogExtras.hpp).
entt::entity Muzzle(entt::registry& simulation, const std::string& prefab, const glm::vec3& position, const glm::vec3& direction);

// What the surface table says for `site.surface` (the entry, else the table's entry 0, else the built-in default, which says nothing): its `impactEffect` in the effects world at the
// point with +Y along the normal, its `impactCue` on the presentation cue queue, and its `decal` in the decal pool (core/Decals.hpp) on `site.on`. A point that is not finite does none of
// them. The effect's root, or entt::null.
entt::entity Impact(entt::registry& simulation, const ImpactSite& site);

// The tick's two calls, around ProjectileSystem::Update: the flash of every projectile with a WeaponFeedbackComponent that the mover is about to move for the first time (a tick of
// `dt` seconds; one that is switched off, stopped, or not movable never flashes), and then the impact of every hit this tick that such a projectile made (a trigger makes none).
// They also note, for a projectile with a trailing BeamComponent (with feedback or without), where its leg of flight began (the spawn, then each bounce), which is where its trail stops.
void BeforeProjectiles(entt::registry& simulation, float dt);
void AfterProjectiles(entt::registry& simulation, std::uint64_t tick);

} // namespace WeaponEffects

} // namespace Supersonic

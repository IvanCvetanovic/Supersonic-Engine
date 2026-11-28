#pragma once

#include <entt/entt.hpp>

#include "core/Components.hpp"

namespace Supersonic {

class ParticleSystem {
public:
    // Stateless: every particle lives in its emitter's component, so the system
    // holds no process-global state and two emitters cannot starve each other.
    static void Update(entt::registry& registry, float deltaTime);

    // The velocity the spawn-th particle of an emitter is BORN with, as a pure function of (the root seed, the
    // emitter's salt, the spawn's number, the emitter's velocityRange). Three stateless draws -
    // RandomService::UnitFloat(Hash(key, 3 * spawn + j)), j = 0, 1, 2 for x, y and z, with
    // key = Hash(Mix64(rootSeed ^ NameKey("particles")), salt) - and the same expression the system always
    // used for what to do with them: x and z centred on 0 and scaled, y in [0.5, 0.5 + range). The salt is
    // RandomService::EntitySalt of the emitter's entity: its stable id when it has one, its slot otherwise,
    // never its handle.
    //
    // WHY NOT A STREAM. Particles run once per FRAME, on the frame's delta, after the tick loop and outside it, so
    // how many have spawned by a given tick depends on the frame rate, and a hashed stream drawn from here would make
    // the state hash a function of how many frames were drawn. A draw keyed by a count of SPAWNS is the same
    // number whenever it is made. The system reads the root seed from the registry's RandomService if there is one
    // and never creates one, so engine emitters cannot move a hash (a game's own seed still reseeds them: the
    // same scene under another run seed throws another fountain).
    //
    // X6 (emitter shapes, bursts) and S27 rewrite the same spawn loop: this is the single call site they extend.
    static glm::vec3 InitialVelocity(const ParticleEmitterComponent& emitter, uint64_t rootSeed, uint64_t emitterSalt,
                                     uint64_t spawnIndex);

    // The most particles one emitter keeps. maxParticles is a uint32 read out of a
    // scene file, and the particle vector was sized from it as it stood: a scene
    // saying four billion became a 200 GB allocation on the next tick. A million
    // is about 55 MB per emitter and a hundred times what any effect here uses.
    static constexpr size_t kMaxParticlesPerEmitter = size_t{1} << 20;
};

} // namespace Supersonic

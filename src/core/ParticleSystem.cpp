#include "core/Activation.hpp"
#include "core/ParticleSystem.hpp"
#include "core/JobSystem.hpp"
#include "core/Log.hpp"
#include "core/RandomService.hpp"
#include "core/SimCounts.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <vector>

namespace Supersonic {

glm::vec3 ParticleSystem::InitialVelocity(const ParticleEmitterComponent& emitter, uint64_t rootSeed,
                                          uint64_t emitterSalt, uint64_t spawnIndex) {
    // One key per (seed, emitter), then one hash per draw: the counter is 3 * spawn + axis, so no two draws of an
    // emitter share a number. The three draws are made in the order x, y, z by construction; the expression this
    // replaces took them as the three arguments of one constructor call, whose evaluation order C++ leaves
    // unspecified (GCC evaluates right to left, MSVC left to right), so the same seed gave a different fountain
    // on two compilers before the draws were ever different.
    const uint64_t key = RandomService::Hash(
        RandomService::Mix64(rootSeed ^ RandomService::NameKey("particles")), emitterSalt);
    const float ux = RandomService::UnitFloat(RandomService::Hash(key, 3u * spawnIndex + 0u));
    const float uy = RandomService::UnitFloat(RandomService::Hash(key, 3u * spawnIndex + 1u));
    const float uz = RandomService::UnitFloat(RandomService::Hash(key, 3u * spawnIndex + 2u));
    return glm::vec3((ux - 0.5f) * emitter.velocityRange.x,
                     uy * emitter.velocityRange.y + 0.5f,
                     (uz - 0.5f) * emitter.velocityRange.z);
}

void ParticleSystem::Update(entt::registry& registry, float deltaTime) {
    if (deltaTime <= 0.0f) return;

    // Split into a serial pass and a parallel one.
    //
    // Spawning cannot be spread across threads: it resizes the particle vector (and it used to draw
    // from a shared RNG, which is gone; the draws are stateless now, see InitialVelocity). Integration can - each particle reads and
    // writes only itself, and the emitter fields it consults are read-only by
    // then. That is where the cost is, since it touches every live particle
    // every frame while only a handful spawn.
    std::vector<ParticleEmitterComponent*> emitters;

    // The run's root seed, if a game or a script made a RandomService, else 0: read, never created, so a
    // registry with only engine emitters in it has no service and nothing in its hash.
    const RandomService* random = RandomService::Find(static_cast<const entt::registry&>(registry));
    const uint64_t rootSeed = random != nullptr ? random->RootSeed() : 0u;

    const bool anyInactive = Activation::Any(registry);

    auto view = registry.view<TransformComponent, ParticleEmitterComponent>();
    for (auto entity : view) {
        // A switched-off emitter neither emits nor moves what it has: its particles freeze where they were, and they
        // are not drawn either (RenderSystem). Skipped BEFORE it joins the list the integration pass walks.
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        const auto& transform = view.get<TransformComponent>(entity);
        auto& emitter = view.get<ParticleEmitterComponent>(entity);
        emitters.push_back(&emitter);

        // A ceiling, not a rounding: every size an effect really uses is exactly
        // what it asked for. maxParticles is a uint32 out of a scene file, and
        // the vector was sized from it as it stood.
        const size_t requested = std::max<size_t>(1, emitter.maxParticles);
        const size_t capacity = std::min(requested, kMaxParticlesPerEmitter);
        if (emitter.particles.size() != capacity) {
            // Inside the resize, so a clamped emitter says so once and not on
            // every frame.
            if (requested > capacity) {
                SUPERSONIC_LOG_WARN("ParticleSystem") << "An emitter asks for " << requested
                    << " particles; keeping " << capacity << "." << std::endl;
            }
            emitter.particles.resize(capacity);
        }

        // emitRate is particles per second; the accumulator turns that into
        // whole spawns without tying emission to frame rate.
        emitter.emitAccumulator += emitter.emitRate * deltaTime;
        int toSpawn = static_cast<int>(emitter.emitAccumulator);
        emitter.emitAccumulator -= static_cast<float>(toSpawn);

        // This emitter's identity for the draws: its stable id when it has one, its slot when it has none, and where it
        // IS. Taken once and only when there is something to spawn.
        //
        // WHERE IT IS is a world position (X6): a parented emitter's TransformComponent is local to its parent, and
        // used to be read as if it were world space. An emitter with no parent is its own local position, read directly
        // (no matrix, no resolved cache: that is last frame's here, the transform pass runs after this one), which is
        // what it always did, to the bit; a parented one is its chain composed as it stands now.
        uint64_t salt = 0;
        glm::vec3 origin = transform.position;
        bool haveSalt = false;

        for (auto& particle : emitter.particles) {
            if (toSpawn <= 0) break;
            if (particle.active) continue;

            if (!haveSalt) {
                salt = RandomService::EntitySalt(registry, entity);
                if (registry.all_of<HierarchyComponent>(entity)) {
                    origin = glm::vec3(TransformSystem::CurrentWorldMatrix(registry, entity)[3]);
                }
                haveSalt = true;
            }
            particle.position = origin;
            particle.velocity = InitialVelocity(emitter, rootSeed, salt, emitter.spawnCount++);
            particle.color = emitter.startColor;
            particle.lifetime = emitter.particleLifetime;
            particle.maxLifetime = std::max(0.0001f, emitter.particleLifetime);
            particle.active = true;
            --toSpawn;
        }

    }

    // Every emitter's integration is dispatched before anything is waited on, so
    // several emitters overlap rather than being handled one after another. Each
    // job writes only into its own emitter's vector, which is why this is safe
    // and the ECS iteration above is not.
    for (ParticleEmitterComponent* emitter : emitters) {
        const uint32_t count = static_cast<uint32_t>(emitter->particles.size());
        JobSystem::Dispatch(count, 512u, [emitter, deltaTime](JobSystem::JobArgs args) {
            Particle& particle = emitter->particles[args.jobIndex];
            if (!particle.active) return;

            particle.lifetime -= deltaTime;
            if (particle.lifetime <= 0.0f) {
                particle.active = false;
                return;
            }

            particle.velocity.y -= 1.5f * deltaTime; // light gravity
            particle.position += particle.velocity * deltaTime;

            // endColor is now actually used, rather than being dead data.
            const float t = 1.0f - (particle.lifetime / particle.maxLifetime);
            particle.color = glm::mix(emitter->startColor, emitter->endColor, glm::clamp(t, 0.0f, 1.0f));
        });
    }
    JobSystem::Wait();

    // What is alive now that the integration is done, for SimCounts when somebody asked (gauges: assigned, not added). Counted
    // after the wait because the jobs retire particles, and by one pass that exists only for the caller who asked.
    if (SimCounts* const sim = registry.ctx().find<SimCounts>()) {
        uint32_t live = 0;
        for (const ParticleEmitterComponent* emitter : emitters) {
            for (const Particle& particle : emitter->particles) {
                if (particle.active) ++live;
            }
        }
        sim->particleEmitters = static_cast<uint32_t>(emitters.size());
        sim->particlesLive = live;
    }
}

} // namespace Supersonic

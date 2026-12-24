#pragma once

#include <entt/entt.hpp>

#include <array>

#include "core/Components.hpp"

namespace Supersonic {

class AnimationLibrary;

class ParticleSystem {
public:
    // Stateless: every particle lives in its emitter's component, so the system
    // holds no process-global state and two emitters cannot starve each other.
    static void Update(entt::registry& registry, float deltaTime, const AnimationLibrary* library = nullptr);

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
    // The Legacy direction's velocity, the one expression every emitter had before X6: `SpawnParticle` calls it for an emitter whose
    // direction is Legacy, and it honours the emitter's `seed` through `DrawKey` (a seed of 0 is the key above, bit for bit).
    static glm::vec3 InitialVelocity(const ParticleEmitterComponent& emitter, uint64_t rootSeed, uint64_t emitterSalt,
                                     uint64_t spawnIndex);

    // ---- X6: spawning is a pure function ---------------------------------------------------------------------------------------------
    //
    // `Update` decides how many particles to spawn and into which slots; WHAT a spawn is - where it starts and how fast it goes - is
    // `SpawnParticle`, a function of integers, the keyed hash, IEEE `+ - * / sqrt` and `DetMath`, so one seed is the same fountain by
    // construction on every compiler and machine (floating-point contraction is off on `SupersonicCore`, every other operation is IEEE).
    // MEASURED: GCC 13.3 and Clang 18.1.3 on x86-64, and nothing else; MSVC, arm64 and the laptops' CPUs have not run it (the bit patterns
    // the tests pin were recorded on GCC; the handoff's V1 and V2 are the rows that will say whether they hold on the others).

    // Where an emitter IS when a particle is born, in the world: its position and its orientation (the columns of its world matrix,
    // normalised: scale is not applied). The orientation turns a shape's offsets and a non-Legacy direction into world space; the Legacy
    // velocity is never rotated, whatever the orientation.
    struct Placement {
        glm::vec3 origin{0.0f};
        glm::mat3 orientation{1.0f};
    };

    struct Spawn {
        glm::vec3 position{0.0f};
        glm::vec3 velocity{0.0f};
    };

    // The key every draw of one emitter hangs from. With `emitter.seed == 0`: `Hash(Mix64(rootSeed ^ NameKey("particles")), emitterSalt)`,
    // the key of every emitter before X6. With a seed: `Hash(Mix64(seed ^ NameKey("particles.seed")), 0)`, which reads neither the run's
    // seed nor the entity, so the same number is the same fountain in any scene and on any entity.
    static uint64_t DrawKey(const ParticleEmitterComponent& emitter, uint64_t rootSeed, uint64_t emitterSalt);

    // The spawnIndex-th particle of an emitter, given the key `DrawKey` made. A Point shape with the Legacy direction draws exactly what
    // an emitter drew before X6 (the position is `placement.origin`, no arithmetic; the velocity is `InitialVelocity`'s three draws).
    // Anything else draws from a second key, eight counters a spawn (position 0-2, direction 3-5, speed 6, 7 spare), so a Legacy emitter's
    // `3 * k + j` draws are never touched by the shape's.
    static Spawn SpawnParticle(const ParticleEmitterComponent& emitter, const Placement& placement, uint64_t key,
                               uint64_t spawnIndex);

    // The eight uniform draws in [0, 1) the shape stream gives the spawnIndex-th particle of the emitter whose `DrawKey` is `key`:
    // `UnitFloat(Hash(Mix64(key ^ NameKey("particles.shape")), 8 * spawnIndex + i))`. Public so a suite can pin the stream against a
    // second implementation and then check what each shape makes of the draws against a third; `SpawnParticle` is the only caller.
    static std::array<float, 8> ShapeDraws(uint64_t key, uint64_t spawnIndex);

    // ---- X6: bursts, duration, play control -------------------------------------------------------------------------------------
    //
    // What an emitter is DOING is its `playState` and `systemTime` (runtime, unhashed, not saved: presentation, like the pool). The calls
    // below are how a person (the inspector's preview row), a script (the emitter block of script ABI 14.13) or a game changes it; they
    // write those fields at once and nothing else, so none of them can reach `StateHash` or a replay file. `Update` advances the state by
    // the frame's delta.
    //
    //   Idle     never started. The first `Update` starts it when `playOnAwake` is set (so a default emitter is the emitter it always
    //            was: its first update is the arithmetic of one), and `Play` starts it whatever `playOnAwake` says.
    //   Playing  emits: `emitRate` over the time of the run, and the bursts at their times. A run of `duration` seconds (0: for ever) ends
    //            there, or starts again (`loop`, the bursts with it).
    //   Paused   emission AND motion are frozen: the pool is drawn where it is. `Play` resumes it.
    //   Stopped  emission has ended; the live particles finish their lives. `Play` starts a new run.
    //
    // A burst fires in the half-open window [t0, t1) of the run's time that a frame carries, so one float is the end of one window and the
    // start of the next and a burst is spent exactly once however the frames fall (no cursor to drift).

    // Idle or Stopped: a new run (time 0, the accumulator empty; with `prewarm` the next update first plays `particleLifetime` seconds of
    // it (at most ten minutes), serially, in at most 600 steps and fewer for a very large pool: `PlanPrewarm`). Paused: resumes. Playing: nothing (a script that calls it every tick must not restart a run).
    static void Play(ParticleEmitterComponent& emitter);
    // Playing: Paused. Anything else: nothing (an emitter that is not emitting has nothing to freeze that a later `Play` could resume).
    static void Pause(ParticleEmitterComponent& emitter);
    // Ends emission whatever the state (an Idle emitter that has not yet started will not start either). Live particles finish.
    static void Stop(ParticleEmitterComponent& emitter);
    // Kills the live particles. The state, the run's time and the accumulator are as they were.
    static void Clear(ParticleEmitterComponent& emitter);
    // Asks for `count` spawns, made by the next update that is not paused (also from an Idle or Stopped emitter: a one-shot puff from
    // an emitter that never plays). Adds to what is pending; saturates.
    static void Burst(ParticleEmitterComponent& emitter, uint32_t count);

    // Everything runtime back to what a freshly loaded component has: no pool, no spawns counted, an empty accumulator, Idle, no
    // pending burst, no prewarm owed. What `PlayMode::Play` does to every emitter on entering Play from Edit, so a pool built by the
    // Edit-mode preview never reaches a run (and the run is the same one a fresh load makes), and what ends a preview.
    static void ResetRuntime(ParticleEmitterComponent& emitter);
    static void EndPreview(ParticleEmitterComponent& emitter) { ResetRuntime(emitter); }

    // The Edit-mode preview: one emitter advanced by `deltaTime` the way `Update` advances it, except that an Idle emitter is NOT
    // started (the preview row's Play is what starts it). Its particles are integrated here, serially. Does nothing for an entity with no
    // emitter or no transform, or that is switched off (itself or an ancestor: `Activation`, as `Update` skips it). The editor calls it for
    // the selected emitter only.
    static void Preview(entt::registry& registry, entt::entity entity, float deltaTime, const AnimationLibrary* library = nullptr);

    // What a prewarm plays: `steps` equal steps of `stepTime` seconds (`steps` 0: nothing to play, a lifetime that is not a length of
    // time). The span is `particleLifetime` seconds up to `kMaxPrewarmSeconds`, in at most 600 steps, and the steps are cut so that
    // steps times the pool's slots stays within `kMaxPrewarmWork` (every step walks the whole pool): a pool of a million slots is a
    // few dozen coarse steps and not six hundred fine ones, which is seconds of a frozen editor. A pool that is not that large, and a
    // lifetime of up to ten minutes, are played exactly as they were before the cap.
    struct PrewarmPlan {
        int steps{0};
        float stepTime{0.0f};
    };
    static PrewarmPlan PlanPrewarm(float lifetime, size_t capacity);
    static constexpr float kMaxPrewarmSeconds = 600.0f;
    static constexpr uint64_t kMaxPrewarmWork = uint64_t{1} << 25;

    // The most cycles of one burst that are counted: a burst's cycle times are each evaluated, so the count is bounded.
    static constexpr uint32_t kMaxBurstCycles = 1024;

    // The most particles one emitter keeps. maxParticles is a uint32 read out of a
    // scene file, and the particle vector was sized from it as it stood: a scene
    // saying four billion became a 200 GB allocation on the next tick. A million
    // is about 55 MB per emitter and a hundred times what any effect here uses.
    static constexpr size_t kMaxParticlesPerEmitter = size_t{1} << 20;
};

} // namespace Supersonic

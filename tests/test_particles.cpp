// The particle system: what an emitter is allowed to ask for.
//
// ParticleSystem had no suite. Everything here is about the one number a scene
// file controls that sizes an allocation - maxParticles - because that is where
// a file's claim became memory with nothing in between.

#include "TestHarness.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/ParticleSystem.hpp"
#include "core/PlayMode.hpp"
#include "core/RandomService.hpp"
#include "core/StateHash.hpp"

#include <entt/entt.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

// BEGIN GOLDEN particles
// rootSeed 0, an entity with no stable id at index 3, velocityRange (1.7, 3.3, 0.9): the first eight
// initial velocities, as float bit patterns, for the k-th spawn k = 0..7.
constexpr uint32_t kFirstEightVelocities[8][3] = {
    {0x3F35E9C0u, 0x3FF8FEB5u, 0x3EA71591u},
    {0x3F39DE92u, 0x3FA9B34Eu, 0xBCE27F10u},
    {0xBEECAC07u, 0x3F7D9710u, 0x3E7E5303u},
    {0x3E49C10Eu, 0x3FB176D3u, 0xBCFCEB76u},
    {0x3D2D5BC7u, 0x3F2EEFCAu, 0x3E7EB1E0u},
    {0xBEBEDF65u, 0x3FC7E9DCu, 0xBEE2C70Eu},
    {0xBDB2CC4Au, 0x3F17E72Bu, 0x3DE47502u},
    {0xBF39D18Au, 0x4050C94Fu, 0x3E517183u},
};
constexpr uint32_t kSeedFiveFirstVelocity[3] = {0x3E676AF5u, 0x4005F3E4u, 0xBE598452u};
constexpr uint64_t kSeedSevenKey = 0x2FCB5F80979FEE39ull;
constexpr uint32_t kSeedSevenVelocities[3][3] = {
    {0xBEC2ABE6u, 0x3F9A1E67u, 0x3EA57A19u},
    {0x3EBCE176u, 0x4036A6A8u, 0xBDC3D862u},
    {0xBEAB14D9u, 0x4031AA38u, 0x3EAA57EBu},
};
constexpr uint32_t kSeedSevenShapeDraws[2][8] = {
    {0x3DF11D88u, 0x3E9669A8u, 0x3E3CF234u, 0x3E36AA10u, 0x3E96906Eu, 0x3F13200Au, 0x3E78C7D4u, 0x3F3E5EC8u},
    {0x3EDB56C8u, 0x3C81E7A0u, 0x3F7C7027u, 0x3DC575B0u, 0x3F619845u, 0x3ED32D70u, 0x3F515EBDu, 0x3F16BC95u},
};
// END GOLDEN particles

// A DEFAULT emitter run through Update as a whole (X6, step 1). Not made by tools/random_ref.py: these are what the
// UNMODIFIED code at 58e2008 produced (S8's keyed velocities, the position copied from the transform, the colour mix,
// gravity, the pool recycling), recorded BEFORE any X6 change, so every later step is shown against them. A pin that
// moves is a defect of the change that moved it, never a value to re-record. FNV-1a over the pool's bits in slot order
// (active, position, velocity, colour, lifetime, maxLifetime), after update 7 (no slot reused yet), 31 and 60 (recycled).
constexpr uint64_t kFingerprintAfter7 = 0x9a38fdf205f93687ull;
constexpr uint64_t kFingerprintAfter31 = 0xcc057375b69f69aeull;
constexpr uint64_t kFingerprintAfter60 = 0x51946e9b248a7116ull;
constexpr uint64_t kFingerprintSpawnCount = 57;
constexpr uint32_t kFingerprintAccumulatorBits = 0x3e444440u;
constexpr uint32_t kFingerprintLive = 36;

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

// An emitter that spawns a lot and keeps everything it spawns: a lifetime far longer than the run, so no slot
// is ever reused and particle k is the k-th spawn.
entt::entity addEmitter(entt::registry& registry, float rate, glm::vec3 where = glm::vec3(0.0f)) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = where;
    auto& emitter = registry.emplace<ParticleEmitterComponent>(entity);
    emitter.maxParticles = 64;
    emitter.emitRate = rate;
    emitter.particleLifetime = 1000.0f;
    emitter.velocityRange = glm::vec3(1.7f, 3.3f, 0.9f);
    return entity;
}

// Every live particle's velocity, as bits, in slot order.
std::vector<uint32_t> velocitiesOf(const ParticleEmitterComponent& emitter) {
    std::vector<uint32_t> bits;
    for (const Particle& particle : emitter.particles) {
        if (!particle.active) continue;
        bits.push_back(bitsOf(particle.velocity.x));
        bits.push_back(bitsOf(particle.velocity.y));
        bits.push_back(bitsOf(particle.velocity.z));
    }
    return bits;
}

// FNV-1a over a pool's bits, in slot order: every field a spawn or the integration writes.
uint64_t poolFingerprint(const ParticleEmitterComponent& emitter) {
    uint64_t hash = 0xCBF29CE484222325ull;
    const auto fold = [&hash](uint32_t word) {
        for (int shift = 0; shift < 32; shift += 8) {
            hash ^= (word >> shift) & 0xFFu;
            hash *= 0x100000001B3ull;
        }
    };
    for (const Particle& particle : emitter.particles) {
        fold(particle.active ? 1u : 0u);
        fold(bitsOf(particle.position.x)); fold(bitsOf(particle.position.y)); fold(bitsOf(particle.position.z));
        fold(bitsOf(particle.velocity.x)); fold(bitsOf(particle.velocity.y)); fold(bitsOf(particle.velocity.z));
        fold(bitsOf(particle.color.x)); fold(bitsOf(particle.color.y)); fold(bitsOf(particle.color.z)); fold(bitsOf(particle.color.w));
        fold(bitsOf(particle.lifetime));
        fold(bitsOf(particle.maxLifetime));
    }
    return hash;
}

} // namespace

static void testAnEmitterIsNotSizedFromAFilesClaim() {
    // maxParticles is a uint32 out of a scene. Four billion of the 56-byte
    // particles is over two hundred gigabytes, resized on the first tick after the
    // scene loaded.
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& emitter = registry.emplace<ParticleEmitterComponent>(entity);
    emitter.maxParticles = 4000000000u;
    emitter.emitRate = 0.0f;

    bool threw = false;
    try {
        ParticleSystem::Update(registry, 1.0f / 60.0f);
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK_MSG(!threw, "an absurd maxParticles is clamped, not thrown");
    CHECK_MSG(emitter.particles.size() == ParticleSystem::kMaxParticlesPerEmitter,
              "and the emitter keeps the most it is allowed");
}

static void testAnOrdinaryEmitterIsUntouched() {
    // The clamp is a ceiling and not a rounding: every size an effect uses is
    // exactly what it asked for.
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& emitter = registry.emplace<ParticleEmitterComponent>(entity);
    emitter.maxParticles = 256;
    emitter.emitRate = 0.0f;
    ParticleSystem::Update(registry, 1.0f / 60.0f);
    CHECK_EQ(static_cast<int>(emitter.particles.size()), 256);

    // At the ceiling itself: allowed in full.
    emitter.maxParticles = static_cast<uint32_t>(ParticleSystem::kMaxParticlesPerEmitter);
    ParticleSystem::Update(registry, 1.0f / 60.0f);
    CHECK(emitter.particles.size() == ParticleSystem::kMaxParticlesPerEmitter);
}

static void testAnEmitterWithNoRoomStillKeepsOne() {
    // The existing floor, unchanged by the ceiling above it.
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& emitter = registry.emplace<ParticleEmitterComponent>(entity);
    emitter.maxParticles = 0;
    emitter.emitRate = 0.0f;
    ParticleSystem::Update(registry, 1.0f / 60.0f);
    CHECK_EQ(static_cast<int>(emitter.particles.size()), 1);
}

static void testTheSecondPlayEmitsTheSameParticlesAsTheFirst() {
    // The generator was a function-static seeded 12345 and never reseeded, so a second Play (or a second
    // scene, or a second test in one process) continued from where the first stopped: the "same" emitter
    // threw different particles every time it was started. Two registries in ONE process, the same emitter,
    // the same deltas.
    entt::registry first;
    entt::registry second;
    const entt::entity a = addEmitter(first, 32.0f);
    const entt::entity b = addEmitter(second, 32.0f);
    for (int i = 0; i < 64; ++i) {
        ParticleSystem::Update(first, 1.0f / 64.0f);
    }
    for (int i = 0; i < 64; ++i) {
        ParticleSystem::Update(second, 1.0f / 64.0f);
    }
    const std::vector<uint32_t> fromFirst = velocitiesOf(first.get<ParticleEmitterComponent>(a));
    const std::vector<uint32_t> fromSecond = velocitiesOf(second.get<ParticleEmitterComponent>(b));
    CHECK_MSG(fromFirst.size() == 32 * 3, "the emitter threw 32 particles in a second");
    CHECK_MSG(fromFirst == fromSecond, "and the second run threw the same ones");
}

static void testStopThenPlayStartsTheEmitterOverThroughTheSceneLoad() {
    // The test above uses two fresh registries, which is true of the generator and says nothing about the mechanism
    // that makes a second Play start over IN ONE registry: spawnCount is runtime state that a scene load rebuilds from
    // nothing (it is in no codec), and Stop restores the scene through that same load. If it ever survived a Stop - a
    // codec field, a component that was kept across the load - the second Play would continue the first one's
    // sequence, which is the defect this card removed. So: one registry, Play, a second of particles, Stop, Play again.
    entt::registry registry;
    EntityIds::Attach(registry);
    EntityIds::Assign(registry, addEmitter(registry, 32.0f));
    const auto emitterOf = [](entt::registry& r) -> ParticleEmitterComponent& {
        return r.get<ParticleEmitterComponent>(*r.view<ParticleEmitterComponent>().begin());
    };

    PlayMode play;
    CHECK_MSG(play.Play(registry).ok, "Play");
    for (int i = 0; i < 64; ++i) ParticleSystem::Update(registry, 1.0f / 64.0f);
    const std::vector<uint32_t> firstPlay = velocitiesOf(emitterOf(registry));
    CHECK_MSG(emitterOf(registry).spawnCount == 32 && firstPlay.size() == 32 * 3, "the first Play threw 32 particles");

    // The control: without a Stop, another second CONTINUES the sequence (spawn 32 onward), so what follows is a
    // test that can tell a restart from a continuation.
    for (int i = 0; i < 64; ++i) ParticleSystem::Update(registry, 1.0f / 64.0f);
    CHECK_MSG(emitterOf(registry).spawnCount == 64, "without a Stop the count goes on");
    CHECK_MSG(velocitiesOf(emitterOf(registry)) != firstPlay, "and so do the particles");

    CHECK_MSG(play.Stop(registry).ok, "Stop");
    CHECK_MSG(emitterOf(registry).spawnCount == 0 && velocitiesOf(emitterOf(registry)).empty(),
              "Stop restores an emitter that has spawned nothing");

    CHECK_MSG(play.Play(registry).ok, "Play again");
    for (int i = 0; i < 64; ++i) ParticleSystem::Update(registry, 1.0f / 64.0f);
    CHECK_MSG(emitterOf(registry).spawnCount == 32, "the second Play spawned from the start again");
    CHECK_MSG(velocitiesOf(emitterOf(registry)) == firstPlay, "and threw the first Play's particles, to the bit");
    CHECK_MSG(play.Stop(registry).ok, "Stop");
}

static void testAnEmittersParticlesDoNotDependOnAnotherEmitter() {
    // One shared sequence meant that adding an emitter to a scene changed every other emitter's particles:
    // each one's k-th draw was the (k + the others' draws)-th of the process.
    entt::registry alone;
    const entt::entity onlyOne = addEmitter(alone, 32.0f);
    for (int i = 0; i < 64; ++i) ParticleSystem::Update(alone, 1.0f / 64.0f);

    entt::registry crowded;
    const entt::entity first = addEmitter(crowded, 32.0f);
    addEmitter(crowded, 20.0f, glm::vec3(5.0f, 0.0f, 0.0f));
    for (int i = 0; i < 64; ++i) ParticleSystem::Update(crowded, 1.0f / 64.0f);

    // Same index in the same registry shape, so the two have the same key: compare the first emitter of each.
    CHECK_MSG(velocitiesOf(alone.get<ParticleEmitterComponent>(onlyOne)) ==
                  velocitiesOf(crowded.get<ParticleEmitterComponent>(first)),
              "an emitter's particles do not depend on what other emitters the scene has");
}

static void testSpawnDrawsDoNotDependOnTheFrameRate() {
    // Binary-exact deltas, so the accumulator hands out exactly the same spawns whichever rate is used:
    // 64 updates of 1/64 and 128 of 1/128 are one second each, and an emitRate of 32 is 32 particles in it. The
    // lifetime is long enough that no slot is reused, so the k-th particle sits in slot k.
    entt::registry slow;
    entt::registry fast;
    const entt::entity a = addEmitter(slow, 32.0f);
    const entt::entity b = addEmitter(fast, 32.0f);
    for (int i = 0; i < 64; ++i) ParticleSystem::Update(slow, 1.0f / 64.0f);
    for (int i = 0; i < 128; ++i) ParticleSystem::Update(fast, 1.0f / 128.0f);

    const auto& slowEmitter = slow.get<ParticleEmitterComponent>(a);
    const auto& fastEmitter = fast.get<ParticleEmitterComponent>(b);
    CHECK_MSG(slowEmitter.spawnCount == 32 && fastEmitter.spawnCount == 32,
              "a second of 32 particles a second is 32 spawns at either rate");

    const uint64_t saltA = RandomService::EntitySalt(slow, a);
    const uint64_t saltB = RandomService::EntitySalt(fast, b);
    CHECK_MSG(saltA == saltB, "the two emitters are the same entity in the same kind of registry");
    for (uint64_t k = 0; k < 8; ++k) {
        const glm::vec3 one = ParticleSystem::InitialVelocity(slowEmitter, 0, saltA, k);
        const glm::vec3 two = ParticleSystem::InitialVelocity(fastEmitter, 0, saltB, k);
        CHECK_MSG(bitsOf(one.x) == bitsOf(two.x) && bitsOf(one.y) == bitsOf(two.y) && bitsOf(one.z) == bitsOf(two.z),
                  "the " + std::to_string(k) + "th initial velocity is the same at either rate");
    }

    // And what the system actually threw: integration only ever changes y (gravity), so a live particle's x and z
    // are what it was born with, to the bit, at either rate. y is not checked after ageing (it subtracts gravity
    // once per update, so it is not an exact quantity) - only through InitialVelocity above.
    bool allMatch = true;
    for (uint64_t k = 0; k < 32; ++k) {
        const glm::vec3 born = ParticleSystem::InitialVelocity(slowEmitter, 0, saltA, k);
        const Particle& s = slowEmitter.particles[static_cast<size_t>(k)];
        const Particle& f = fastEmitter.particles[static_cast<size_t>(k)];
        allMatch = allMatch && s.active && f.active && bitsOf(s.velocity.x) == bitsOf(born.x) &&
                   bitsOf(s.velocity.z) == bitsOf(born.z) && bitsOf(f.velocity.x) == bitsOf(born.x) &&
                   bitsOf(f.velocity.z) == bitsOf(born.z);
    }
    CHECK_MSG(allMatch, "every live particle's x and z are its draw's, at both frame rates");
}

static void testTheFirstEightSpawnsArePinnedAcrossStandardLibraries() {
    // THE LEG OF THE PROOF that makes the fountain the same picture on libstdc++, libc++ and the MSVC STL. The eight
    // velocities are bit patterns computed by tools/random_ref.py, not by this code: root seed 0, an emitter with no
    // stable id at slot 3 (salt 2^62 + 4), velocityRange (1.7, 3.3, 0.9).
    ParticleEmitterComponent emitter;
    emitter.velocityRange = glm::vec3(1.7f, 3.3f, 0.9f);
    const uint64_t salt = RandomService::kIndexSaltFlag | 4u;
    for (uint64_t k = 0; k < 8; ++k) {
        const glm::vec3 v = ParticleSystem::InitialVelocity(emitter, 0, salt, k);
        CHECK_MSG(bitsOf(v.x) == kFirstEightVelocities[k][0] && bitsOf(v.y) == kFirstEightVelocities[k][1] &&
                      bitsOf(v.z) == kFirstEightVelocities[k][2],
                  "initial velocity " + std::to_string(k));
    }

    // The seed is in the key: the same emitter under run seed 5.
    const glm::vec3 five = ParticleSystem::InitialVelocity(emitter, 5, salt, 0);
    CHECK_MSG(bitsOf(five.x) == kSeedFiveFirstVelocity[0] && bitsOf(five.y) == kSeedFiveFirstVelocity[1] &&
                  bitsOf(five.z) == kSeedFiveFirstVelocity[2],
              "the first velocity under run seed 5");

    // And through the whole system: the fourth entity of a registry (slot 3), with no id, throws exactly those. The
    // dummies stand in for the other three entities of a scene; x and z are untouched by integration.
    entt::registry registry;
    for (int i = 0; i < 3; ++i) (void)registry.create();
    const entt::entity entity = addEmitter(registry, 8.0f);
    CHECK_EQ(static_cast<int>(entt::to_entity(entity)), 3);
    ParticleSystem::Update(registry, 1.0f);
    const auto& live = registry.get<ParticleEmitterComponent>(entity);
    CHECK_MSG(live.spawnCount == 8, "a second at 8 a second is 8 spawns");
    bool match = true;
    for (size_t k = 0; k < 8; ++k) {
        match = match && bitsOf(live.particles[k].velocity.x) == kFirstEightVelocities[k][0] &&
                bitsOf(live.particles[k].velocity.z) == kFirstEightVelocities[k][2];
    }
    CHECK_MSG(match, "the system's own particles carry the pinned x and z");

    // Under a service whose root seed is 5, the same emitter throws the seed-5 fountain.
    entt::registry seeded;
    for (int i = 0; i < 3; ++i) (void)seeded.create();
    RandomService::Get(seeded).Reseed(5);
    const entt::entity again = addEmitter(seeded, 8.0f);
    ParticleSystem::Update(seeded, 1.0f);
    const auto& live5 = seeded.get<ParticleEmitterComponent>(again);
    CHECK_MSG(bitsOf(live5.particles[0].velocity.x) == kSeedFiveFirstVelocity[0] &&
                  bitsOf(live5.particles[0].velocity.z) == kSeedFiveFirstVelocity[2],
              "a run seed of 5 reseeds the fountain");
}

static void testAnEmittersDrawsFollowItsIdentityNotItsSlot() {
    // An emitter with a stable id is keyed by it: the same scene entity gets the same fountain whatever slot it
    // sits in, which is what lets an undo, a Stop after a run that churned entities, or a save leave the picture
    // alone. The same emitter without one is keyed by its slot, as the pinned values above are.
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity first = addEmitter(registry, 8.0f);
    const EntityIds::Id id = EntityIds::Assign(registry, first);
    CHECK_MSG(id != EntityIds::kNone, "the emitter is numbered");
    ParticleSystem::Update(registry, 1.0f);

    // The same id in a registry where the emitter sits in another slot.
    entt::registry other;
    EntityIds::Attach(other);
    for (int i = 0; i < 5; ++i) (void)other.create();
    const entt::entity moved = addEmitter(other, 8.0f);
    CHECK_MSG(EntityIds::AssignExact(other, moved, id), "given the same id");
    ParticleSystem::Update(other, 1.0f);

    CHECK_MSG(velocitiesOf(registry.get<ParticleEmitterComponent>(first)).size() == 8 * 3 &&
                  velocitiesOf(registry.get<ParticleEmitterComponent>(first)) ==
                      velocitiesOf(other.get<ParticleEmitterComponent>(moved)),
              "the same id throws the same fountain from another slot");
}

static void testEngineParticlesNeverTouchTheHashOrTheService() {
    // Particles are per-frame and cosmetic: how many have spawned by a given tick depends on the frame rate, so
    // they cannot be in the hash and cannot draw from a hashed stream. Updating emitters leaves the hash alone
    // and does not make a service or a stream.
    entt::registry registry;
    const entt::entity entity = addEmitter(registry, 60.0f);
    const uint64_t before = StateHash::Compute(registry);
    for (int i = 0; i < 90; ++i) ParticleSystem::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(registry.get<ParticleEmitterComponent>(entity).spawnCount > 0, "particles were thrown");
    CHECK_MSG(StateHash::Compute(registry) == before, "and the hash did not move");
    CHECK_MSG(RandomService::Find(registry) == nullptr, "no RandomService was made");

    // With a service that has no stream, none is made either, and the hash stays what it was.
    entt::registry withService;
    RandomService::Get(withService);
    addEmitter(withService, 60.0f);
    const uint64_t withBefore = StateHash::Compute(withService);
    for (int i = 0; i < 90; ++i) ParticleSystem::Update(withService, 1.0f / 60.0f);
    CHECK_MSG(RandomService::Get(withService).StreamCount() == 0, "no stream was made");
    CHECK_MSG(StateHash::Compute(withService) == withBefore, "and the hash did not move");
}

static void testADefaultEmitterThroughUpdateIsPinnedWhole() {
    // THE PIN EVERY LATER X6 STEP IS SHOWN AGAINST, and it cannot fail first: it was recorded from the unmodified code, so
    // there is no change for it to fail before. What it holds is the whole of a default emitter's behaviour through Update -
    // where a particle is born (the transform's position, which MOVES here), the S8 velocity, the colour mix, gravity, the
    // pool recycling a slot once its particle is old, and the accumulator's fraction - at deltas that are not one number
    // (a frame rate that wanders), in a registry where the emitter is the fourth entity and so has no id and a slot salt.
    entt::registry registry;
    for (int i = 0; i < 3; ++i) (void)registry.create();
    const entt::entity entity = registry.create();
    CHECK_EQ(static_cast<int>(entt::to_entity(entity)), 3);
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = glm::vec3(1.5f, -2.25f, 0.75f);
    auto& emitter = registry.emplace<ParticleEmitterComponent>(entity);
    emitter.maxParticles = 48;
    emitter.emitRate = 40.0f;
    emitter.particleLifetime = 0.9f;
    emitter.startColor = glm::vec4(1.0f, 0.5f, 0.25f, 1.0f);
    emitter.endColor = glm::vec4(0.0f, 0.5f, 1.0f, 0.0f);
    emitter.velocityRange = glm::vec3(1.7f, 3.3f, 0.9f);

    const float deltas[] = {1.0f / 60.0f, 1.0f / 30.0f, 1.0f / 64.0f, 0.05f, 1.0f / 128.0f, 1.0f / 48.0f, 0.02f};
    const size_t deltaCount = sizeof(deltas) / sizeof(deltas[0]);
    uint64_t fingerprint[3] = {0, 0, 0};
    for (size_t step = 1; step <= 60; ++step) {
        transform.position.x += 0.125f;
        ParticleSystem::Update(registry, deltas[(step - 1) % deltaCount]);
        if (step == 7) fingerprint[0] = poolFingerprint(emitter);
        if (step == 31) fingerprint[1] = poolFingerprint(emitter);
        if (step == 60) fingerprint[2] = poolFingerprint(emitter);
    }
    size_t live = 0;
    for (const Particle& particle : emitter.particles) live += particle.active ? 1u : 0u;

    CHECK_MSG(fingerprint[0] == kFingerprintAfter7, "after 7 updates, before any slot is reused");
    CHECK_MSG(fingerprint[1] == kFingerprintAfter31, "after 31 updates");
    CHECK_MSG(fingerprint[2] == kFingerprintAfter60, "after 60 updates, slots recycled");
    CHECK_MSG(emitter.spawnCount == kFingerprintSpawnCount, "the number of spawns");
    CHECK_MSG(bitsOf(emitter.emitAccumulator) == kFingerprintAccumulatorBits, "the accumulator's fraction");
    CHECK_MSG(live == kFingerprintLive, "the particles alive at the end");
}

// X6: an emitter's own `seed`. 0 is the engine's keyed fountain, every other number is one fountain anywhere.
static void testAnEmitterSeedIsOneFountainAnywhere() {
    ParticleEmitterComponent legacy;
    legacy.velocityRange = glm::vec3(1.7f, 3.3f, 0.9f);
    const uint64_t salt = RandomService::kIndexSaltFlag | 4u;

    // Seed 0 IS today's key, written out here by hand rather than called from the code under test.
    const uint64_t expectedLegacyKey =
        RandomService::Hash(RandomService::Mix64(uint64_t{5} ^ RandomService::NameKey("particles")), salt);
    CHECK_MSG(ParticleSystem::DrawKey(legacy, 5, salt) == expectedLegacyKey, "seed 0 keeps the run seed and the entity in the key");

    // A seed is its own key, pinned by a value computed in another language, and reads neither the run seed nor the entity.
    ParticleEmitterComponent seeded = legacy;
    seeded.seed = 7;
    CHECK_MSG(ParticleSystem::DrawKey(seeded, 5, salt) == kSeedSevenKey, "seed 7's key is the pinned one");
    CHECK_MSG(ParticleSystem::DrawKey(seeded, 0, 0) == kSeedSevenKey, "...whatever the run seed and the entity");
    CHECK_MSG(ParticleSystem::DrawKey(seeded, 999, salt + 12345) == kSeedSevenKey, "...another run seed and another entity");
    ParticleEmitterComponent other = seeded;
    other.seed = 8;
    CHECK_MSG(ParticleSystem::DrawKey(other, 5, salt) != kSeedSevenKey, "seed 8 is another fountain");
    CHECK_MSG(kSeedSevenKey != expectedLegacyKey, "a seeded key is not the unseeded one");

    // The first three velocities of seed 7, bit patterns of tools/random_ref.py, under two run seeds and two entities.
    for (const uint64_t rootSeed : {uint64_t{0}, uint64_t{5}, uint64_t{0xDEADBEEFull}}) {
        for (const uint64_t entitySalt : {salt, salt + 1, RandomService::kIndexSaltFlag | 99u}) {
            bool match = true;
            for (uint64_t k = 0; k < 3; ++k) {
                const glm::vec3 v = ParticleSystem::InitialVelocity(seeded, rootSeed, entitySalt, k);
                match = match && bitsOf(v.x) == kSeedSevenVelocities[k][0] && bitsOf(v.y) == kSeedSevenVelocities[k][1] &&
                        bitsOf(v.z) == kSeedSevenVelocities[k][2];
            }
            CHECK_MSG(match, "seed 7's first three velocities are the pinned ones, whatever the run seed and the entity");
        }
    }

    // The shape stream (X6): eight counters a spawn from a second key, pinned the same way. Its draws are what every shape and every
    // direction other than Legacy is made of, so this is the leg that does not depend on the shape code being right.
    for (uint64_t k = 0; k < 2; ++k) {
        const std::array<float, 8> draws = ParticleSystem::ShapeDraws(kSeedSevenKey, k);
        bool match = true;
        for (size_t i = 0; i < 8; ++i) match = match && bitsOf(draws[i]) == kSeedSevenShapeDraws[k][i];
        CHECK_MSG(match, "the shape stream's eight draws of spawn " + std::to_string(k) + " are the pinned ones");
    }

    // Through the whole system: two emitters in one registry given one seed throw one fountain; with seed 0 they do not.
    entt::registry registry;
    for (int i = 0; i < 3; ++i) (void)registry.create();
    RandomService::Get(registry).Reseed(12345);
    const entt::entity first = addEmitter(registry, 8.0f, glm::vec3(0.0f));
    const entt::entity second = addEmitter(registry, 8.0f, glm::vec3(4.0f, 0.0f, 0.0f));
    const entt::entity third = addEmitter(registry, 8.0f, glm::vec3(8.0f, 0.0f, 0.0f));
    registry.get<ParticleEmitterComponent>(first).seed = 7;
    registry.get<ParticleEmitterComponent>(second).seed = 7;
    ParticleSystem::Update(registry, 1.0f);
    const std::vector<uint32_t> a = velocitiesOf(registry.get<ParticleEmitterComponent>(first));
    const std::vector<uint32_t> b = velocitiesOf(registry.get<ParticleEmitterComponent>(second));
    const std::vector<uint32_t> c = velocitiesOf(registry.get<ParticleEmitterComponent>(third));
    CHECK_MSG(a.size() == 24 && a == b, "two emitters with one seed throw one fountain");
    CHECK_MSG(a != c, "an emitter with seed 0 throws its own entity's fountain");
    CHECK_MSG(a.size() >= 9 && a[0] == kSeedSevenVelocities[0][0] && a[3] == kSeedSevenVelocities[1][0] &&
                  a[6] == kSeedSevenVelocities[2][0],
              "and it is the pinned one");
}

static void testPlayDiscardsWhatTheEditorPreviewLeftInTheEmitter() {
    // The editor previews an emitter in Edit mode (X6, step 5): the pool, the accumulator, the spawn counter and the play state live in the
    // component, which the scene snapshot does not hold, so Play would otherwise begin with the previewed particles in the air and a spawn
    // counter that is not 0 (the fountain would start at the preview's k-th particle, not the first).
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity entity = addEmitter(registry, 32.0f);
    EntityIds::Assign(registry, entity);
    auto& emitter = registry.get<ParticleEmitterComponent>(entity);
    ParticleSystem::Play(emitter);
    for (int i = 0; i < 20; ++i) ParticleSystem::Preview(registry, entity, 1.0f / 60.0f);
    ParticleSystem::Burst(emitter, 5);
    CHECK_MSG(emitter.spawnCount > 0 && !emitter.particles.empty(), "the control: the preview left particles and a counter in the emitter");
    CHECK_MSG(emitter.playState != EmitterPlayState::Idle && emitter.pendingBurst == 5, "and a play state and a pending burst");

    PlayMode play;
    CHECK_MSG(play.Play(registry).ok, "Play");
    // The Play-mode registry is the live one (Play restores nothing), so the emitter is the same component.
    auto& live = registry.get<ParticleEmitterComponent>(entity);
    CHECK_MSG(live.spawnCount == 0 && live.particles.empty() && live.playState == EmitterPlayState::Idle && live.pendingBurst == 0 &&
                  live.systemTime == 0.0f,
              "Play begins with the emitter as a scene load makes it: nothing live, nothing counted, nothing pending, not started");
    CHECK_MSG(live.emitRate == 32.0f && live.maxParticles == emitter.maxParticles, "and what was authored is untouched");

    // Resuming a paused game is not entering Play: a pool in the air stays.
    for (int i = 0; i < 20; ++i) ParticleSystem::Update(registry, 1.0f / 60.0f);
    const uint32_t counted = live.spawnCount;
    play.Pause();
    CHECK_MSG(play.Play(registry).ok && live.spawnCount == counted && counted > 0, "Play out of a pause is a resume and keeps the pool");
    CHECK_MSG(play.Stop(registry).ok, "Stop");
}

static void runTests() {
    testPlayDiscardsWhatTheEditorPreviewLeftInTheEmitter();
    testAnEmitterSeedIsOneFountainAnywhere();
    testTheSecondPlayEmitsTheSameParticlesAsTheFirst();
    testStopThenPlayStartsTheEmitterOverThroughTheSceneLoad();
    testAnEmittersParticlesDoNotDependOnAnotherEmitter();
    testSpawnDrawsDoNotDependOnTheFrameRate();
    testTheFirstEightSpawnsArePinnedAcrossStandardLibraries();
    testAnEmittersDrawsFollowItsIdentityNotItsSlot();
    testEngineParticlesNeverTouchTheHashOrTheService();
    testADefaultEmitterThroughUpdateIsPinnedWhole();
    testAnEmitterIsNotSizedFromAFilesClaim();
    testAnOrdinaryEmitterIsUntouched();
    testAnEmitterWithNoRoomStillKeepsOne();
}

TEST_MAIN("test_particles", 84)

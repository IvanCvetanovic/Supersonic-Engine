// Emitters (X6): where a particle is born, how it is thrown, when it is emitted, and what a person or a script can ask of an emitter.
//
// test_particles holds what an emitter is ALLOWED to ask for and the pins of a default emitter (the S8 draws and the whole of a default
// emitter through Update, recorded before X6). This suite holds what X6 added on top of them: the spawn origin in world space, the refused
// records, the per-emitter seed, shapes and directions, bursts, play control, the Edit-mode preview, and the script block's engine side.
// Everything here is presentation - the frame's delta, outside the hash - so nothing in it may reach StateHash or the replay file.

#include "TestHarness.hpp"
#include "core/Components.hpp"
#include "core/ParticleSystem.hpp"
#include "core/RenderSystem.hpp"
#include "core/TransformSystem.hpp"

#include <entt/entt.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

bool sameBits(const glm::vec3& a, const glm::vec3& b) {
    return bitsOf(a.x) == bitsOf(b.x) && bitsOf(a.y) == bitsOf(b.y) && bitsOf(a.z) == bitsOf(b.z);
}

// An emitter that keeps everything it throws: a lifetime far beyond the run and a pool bigger than it fills.
entt::entity addEmitter(entt::registry& registry, float rate, glm::vec3 where = glm::vec3(0.0f)) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = where;
    auto& emitter = registry.emplace<ParticleEmitterComponent>(entity);
    emitter.maxParticles = 256;
    emitter.emitRate = rate;
    emitter.particleLifetime = 1000.0f;
    emitter.velocityRange = glm::vec3(1.7f, 3.3f, 0.9f);
    return entity;
}

const Particle* firstLive(const ParticleEmitterComponent& emitter) {
    for (const Particle& particle : emitter.particles) {
        if (particle.active) return &particle;
    }
    return nullptr;
}

} // namespace

// --- the spawn origin (step 1) ---------------------------------------------------------------------------------------------------------

static void testAParentedEmitterIsBornAtItsWorldPosition() {
    // The local position was used as if it were world space, so a child at (1, 2, 3) under a parent at (10, 20, 30) threw its
    // fountain from (1, 2, 3). The origin is where the emitter IS: the chain composed from the local transforms as they are now.
    entt::registry registry;
    const entt::entity parent = registry.create();
    registry.emplace<TransformComponent>(parent).position = glm::vec3(10.0f, 20.0f, 30.0f);
    const entt::entity child = addEmitter(registry, 64.0f, glm::vec3(1.0f, 2.0f, 3.0f));
    registry.emplace<HierarchyComponent>(child, parent);

    const float dt = 1.0f / 64.0f;
    ParticleSystem::Update(registry, dt);
    const auto& emitter = registry.get<ParticleEmitterComponent>(child);
    const Particle* born = firstLive(emitter);
    CHECK_MSG(born != nullptr, "the emitter threw a particle");
    if (born == nullptr) return;
    // One integration step has run on it (the same expression the system uses), so undo it with the particle's own velocity.
    const glm::vec3 origin = born->position - born->velocity * dt;
    CHECK_NEAR(origin.x, 11.0f);
    CHECK_NEAR(origin.y, 22.0f);
    CHECK_NEAR(origin.z, 33.0f);
}

static void testTheOriginIsTheChainAsItIsNowNotLastFramesResolve() {
    // WorldTransformComponent is the previous frame's resolve (the transform pass runs after the particle update). A parent moved
    // by this frame's tick must carry its child's particles with it THIS frame, as the audio listener's position does.
    entt::registry registry;
    const entt::entity parent = registry.create();
    registry.emplace<TransformComponent>(parent).position = glm::vec3(0.0f);
    const entt::entity child = addEmitter(registry, 64.0f, glm::vec3(1.0f, 0.0f, 0.0f));
    registry.emplace<HierarchyComponent>(child, parent);
    TransformSystem::UpdateWorldTransforms(registry);     // the cache now says the parent is at the origin

    registry.get<TransformComponent>(parent).position = glm::vec3(100.0f, 0.0f, 0.0f);   // a tick moved it; no resolve yet
    const float dt = 1.0f / 64.0f;
    ParticleSystem::Update(registry, dt);
    const auto& emitter = registry.get<ParticleEmitterComponent>(child);
    const Particle* born = firstLive(emitter);
    CHECK_MSG(born != nullptr, "the emitter threw a particle");
    if (born == nullptr) return;
    const glm::vec3 origin = born->position - born->velocity * dt;
    CHECK_NEAR(origin.x, 101.0f);
}

static void testARotatedAndScaledParentPlacesTheOriginThroughTheWholeChain() {
    entt::registry registry;
    const entt::entity grandparent = registry.create();
    auto& g = registry.emplace<TransformComponent>(grandparent);
    g.position = glm::vec3(5.0f, 0.0f, -2.0f);
    g.rotation = glm::vec3(0.0f, 1.5707964f, 0.0f);
    g.scale = glm::vec3(2.0f);
    const entt::entity parent = registry.create();
    registry.emplace<TransformComponent>(parent).position = glm::vec3(1.0f, 1.0f, 0.0f);
    registry.emplace<HierarchyComponent>(parent, grandparent);
    const entt::entity child = addEmitter(registry, 64.0f, glm::vec3(0.0f, 0.5f, 3.0f));
    registry.emplace<HierarchyComponent>(child, parent);

    const glm::mat4 world = registry.get<TransformComponent>(grandparent).getModelMatrix() *
                            registry.get<TransformComponent>(parent).getModelMatrix() *
                            registry.get<TransformComponent>(child).getModelMatrix();
    const glm::vec3 expected = glm::vec3(world[3]);

    const float dt = 1.0f / 64.0f;
    ParticleSystem::Update(registry, dt);
    const Particle* born = firstLive(registry.get<ParticleEmitterComponent>(child));
    CHECK_MSG(born != nullptr, "the emitter threw a particle");
    if (born == nullptr) return;
    const glm::vec3 origin = born->position - born->velocity * dt;
    CHECK_NEAR(origin.x, expected.x);
    CHECK_NEAR(origin.y, expected.y);
    CHECK_NEAR(origin.z, expected.z);
}

static void testAnUnparentedEmitterIsBornWhereItsTransformIsToTheBit() {
    // The pin of a default emitter says the same through a whole run; this is the single edge of the fix: an entity with no parent
    // reads NO matrix and NO resolved cache. A stale WorldTransformComponent that disagrees with the local position must not matter,
    // and a HierarchyComponent with no parent is no parent.
    for (int withEmptyHierarchy = 0; withEmptyHierarchy < 2; ++withEmptyHierarchy) {
        entt::registry registry;
        const entt::entity entity = addEmitter(registry, 64.0f, glm::vec3(1.25f, -2.5f, 0.375f));
        registry.emplace<WorldTransformComponent>(entity).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(900.0f));
        if (withEmptyHierarchy != 0) registry.emplace<HierarchyComponent>(entity, entt::null);

        const float dt = 1.0f / 64.0f;
        ParticleSystem::Update(registry, dt);
        const Particle* born = firstLive(registry.get<ParticleEmitterComponent>(entity));
        CHECK_MSG(born != nullptr, "the emitter threw a particle");
        if (born == nullptr) continue;
        const glm::vec3 origin = glm::vec3(1.25f, -2.5f, 0.375f);
        // The same two operations the system does to a newborn: it is placed, then moved by its velocity times the delta.
        const glm::vec3 expected = origin + born->velocity * dt;
        CHECK_MSG(sameBits(born->position, expected),
                  withEmptyHierarchy != 0 ? "an empty hierarchy link is no parent: born at the local position, to the bit"
                                          : "born at the local position, to the bit, whatever the resolved cache says");
    }
}

// The frame's instance buffer is 65,536 records for everything (`maxInstances`), and a particle takes one like a drawable. Before X6 the
// particle loop stopped at the first refusal and counted nothing. The arithmetic of what fits is pure; the frame reports what it refused.
static void testTheParticlesThatFitAreWhatTheBufferHasRoomFor() {
    using Fit = RenderSystem::ParticleRecordFit;
    const auto expectFit = [](size_t gathered, size_t used, uint32_t max, uint32_t fit, uint32_t refused, const char* what) {
        const Fit result = RenderSystem::ParticlesThatFit(gathered, used, max);
        CHECK_MSG(result.fit == fit && result.refused == refused, what);
    };

    expectFit(0, 0, 65536, 0, 0, "no particles: nothing fits and nothing is refused");
    expectFit(100, 0, 65536, 100, 0, "room to spare: every particle is drawn");
    expectFit(100, 65436, 65536, 100, 0, "exactly the room left: every particle is drawn, none refused");
    expectFit(100, 65437, 65536, 99, 1, "one record short: the last is refused");
    expectFit(100, 65536, 65536, 0, 100, "a full buffer: every particle is refused");
    expectFit(100, 70000, 65536, 0, 100, "a buffer already past its end is no room, not a wrap");
    expectFit(70000, 0, 65536, 65536, 4464, "an emitter alone larger than the buffer: the buffer's worth, the rest counted");
    expectFit(70000, 1000, 65536, 64536, 5464, "drawables ahead of the particles take their records first");
    expectFit(5, 0, 3, 3, 2, "a capacity of three, as a suite can set it");
    expectFit(5, 0, 0, 0, 5, "no capacity at all");
    // The two always add to what was gathered, and fit never passes the free room.
    for (size_t gathered : {0u, 1u, 7u, 65535u, 65536u, 65537u, 200000u}) {
        for (size_t used : {0u, 1u, 65535u, 65536u, 65537u}) {
            const Fit result = RenderSystem::ParticlesThatFit(gathered, used, 65536);
            const size_t room = used >= 65536 ? 0 : 65536 - used;
            CHECK_MSG(result.fit + result.refused == gathered, "fit and refused add up to what was gathered");
            CHECK_MSG(result.fit <= room, "fit never passes the room that is left");
            CHECK_MSG(result.fit == (gathered < room ? gathered : room), "fit is the smaller of the gathered and the room");
        }
    }
}

static void runTests() {
    testTheParticlesThatFitAreWhatTheBufferHasRoomFor();
    testAParentedEmitterIsBornAtItsWorldPosition();
    testTheOriginIsTheChainAsItIsNowNotLastFramesResolve();
    testARotatedAndScaledParentPlacesTheOriginThroughTheWholeChain();
    testAnUnparentedEmitterIsBornWhereItsTransformIsToTheBit();
}

TEST_MAIN("test_emitters", 129)

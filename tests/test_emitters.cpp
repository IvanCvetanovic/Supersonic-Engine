// Emitters (X6): where a particle is born, how it is thrown, when it is emitted, and what a person or a script can ask of an emitter.
//
// test_particles holds what an emitter is ALLOWED to ask for and the pins of a default emitter (the S8 draws and the whole of a default
// emitter through Update, recorded before X6). This suite holds what X6 added on top of them: the spawn origin in world space, the refused
// records, the per-emitter seed, shapes and directions, bursts, play control, the Edit-mode preview, and the script block's engine side.
// Everything here is presentation - the frame's delta, outside the hash - so nothing in it may reach StateHash or the replay file.

#include "TestHarness.hpp"
#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/Effects.hpp"
#include "core/EntityIds.hpp"
#include "core/ParticleSystem.hpp"
#include "core/RandomService.hpp"
#include "core/RenderSystem.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SimCounts.hpp"
#include "core/SpriteAnimationSystem.hpp"
#include "core/StateHash.hpp"
#include "core/TransformSystem.hpp"

#include <entt/entt.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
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

bool near(const glm::vec3& a, const glm::vec3& b, float tolerance = 1e-5f) {
    return std::fabs(a.x - b.x) <= tolerance && std::fabs(a.y - b.y) <= tolerance && std::fabs(a.z - b.z) <= tolerance;
}

// An emitter with a picture, an atlas and one live particle at `remaining` of its life (1 is newborn, 0 is about to die).
entt::entity texturedEmitter(entt::registry& registry, uint32_t columns, uint32_t rows, bool flip, float remaining = 1.0f) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& emitter = registry.emplace<ParticleEmitterComponent>(entity);
    emitter.texturePath = "sheet.png";
    emitter.atlasColumns = columns;
    emitter.atlasRows = rows;
    emitter.frameOverLife = flip;
    Particle particle;
    particle.lifetime = remaining;
    particle.maxLifetime = 1.0f;
    particle.active = true;
    emitter.particles.push_back(particle);
    return entity;
}

// The slot each live particle would be drawn with, in gather order.
std::vector<int32_t> gatheredSlots(const entt::registry& registry) {
    std::vector<RenderSystem::ParticleDraw> draws;
    RenderSystem::GatherParticleDraws(registry, glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f), draws);
    std::vector<int32_t> slots;
    for (const auto& draw : draws) slots.push_back(draw.uvSlot);
    return slots;
}

bool sameTransform(const UvTransform& a, const UvTransform& b) {
    return a.axes == b.axes && a.offset == b.offset;
}

UvTransform cellTransform(uint32_t columns, uint32_t rows, uint32_t cell) {
    glm::vec2 scale(1.0f);
    glm::vec2 offset(0.0f);
    SpriteAnimationSystem::CellTransform(columns, rows, cell, scale, offset);
    return MakeUvTransform(scale, 0.0f, offset);
}

} // namespace

// --- how a particle is blended and lit (HK14) -----------------------------------------------------------------------------------------

// The emitter's blend and unlit switches are part of each draw's key, so a run is cut where they change and the pass picks the pipeline and the flags from it.
static void testTheBlendAndTheUnlitSwitchGoIntoTheKey() {
    struct Look {
        MaterialComponent::BlendMode blend;
        bool unlit;
        BlendEquation equation;
    };
    const Look looks[] = {
        {MaterialComponent::BlendMode::Alpha, false, BlendEquation::Mix},
        {MaterialComponent::BlendMode::Additive, false, BlendEquation::Add},
        {MaterialComponent::BlendMode::Premultiplied, true, BlendEquation::Premultiplied},
        {MaterialComponent::BlendMode::Alpha, true, BlendEquation::Mix},
    };
    for (const Look& look : looks) {
        entt::registry registry;
        const entt::entity entity = texturedEmitter(registry, 1, 1, false);
        auto& emitter = registry.get<ParticleEmitterComponent>(entity);
        emitter.blend = look.blend;
        emitter.unlit = look.unlit;
        std::vector<RenderSystem::ParticleDraw> draws;
        RenderSystem::GatherParticleDraws(registry, glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f), draws);
        CHECK_EQ(draws.size(), size_t(1));
        if (draws.empty()) continue;
        CHECK_MSG(draws.front().key.blend == look.equation && draws.front().key.unlit == look.unlit, "the look is the key's");

        // An emitter with no picture has it too: a cube can be added up.
        emitter.texturePath.clear();
        RenderSystem::GatherParticleDraws(registry, glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f), draws);
        CHECK_EQ(draws.size(), size_t(1));
        if (draws.empty()) continue;
        CHECK_MSG(!draws.front().key.textured && draws.front().key.blend == look.equation && draws.front().key.unlit == look.unlit, "without a picture as well");
    }
}

// --- the sample effect (HK14) --------------------------------------------------------------------------------------------------------

// assets/prefabs/TexturedSpark.prefab is a whole effect: Effects::Play makes it, its picture is in the tree, its burst is drawn as additive unlit quads, and it
// ends itself after its second.
static void testTheSampleSparkIsATexturedAdditiveEffectThatEndsItself() {
    ScriptEngine::RegisterBuiltInScripts();   // the prefab's TimedDestroyScript
    entt::registry registry;
    EntityIds::Attach(registry);
    std::string message;
    const entt::entity root = Effects::Play(registry, "assets/prefabs/TexturedSpark.prefab", glm::vec3(0.0f), nullptr, EntityIds::kNone, &message);
    CHECK_MSG(root != entt::null, "the prefab plays: " + message);
    if (root == entt::null) return;
    const auto& emitter = registry.get<ParticleEmitterComponent>(root);
    CHECK_MSG(std::filesystem::exists(emitter.texturePath), "its picture is in the tree: " + emitter.texturePath);
    CHECK_MSG(emitter.blend == MaterialComponent::BlendMode::Additive && emitter.unlit, "additive and unlit");

    const float step = 1.0f / 60.0f;
    ParticleSystem::Update(registry, step);
    std::vector<RenderSystem::ParticleDraw> draws;
    RenderSystem::GatherParticleDraws(registry, glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f), draws);
    CHECK_EQ(draws.size(), size_t(24));
    CHECK_MSG(std::all_of(draws.begin(), draws.end(),
                          [](const RenderSystem::ParticleDraw& draw) { return draw.key.textured && draw.key.blend == BlendEquation::Add && draw.key.unlit; }),
              "every spark is a textured, additive, unlit quad");

    for (int tick = 0; tick < 200 && registry.valid(root); ++tick) {
        ScriptEngine::Update(registry, step);
        ScriptEngine::ApplyPendingCommands(registry);
    }
    CHECK_MSG(!registry.valid(root), "and the effect ends itself");
}

// --- the atlas cells of textured particles (HK14) ------------------------------------------------------------------------------------

// The atlas cells are UV-table slots, after the materials' (the identity is slot 0). One block per grid, so emitters that share a grid share it: a 16 x 16 flipbook
// and an 8 x 8 one ask for 256 + 64 = 320 slots, and every cell of a block is the cell SpriteAnimationSystem cuts.
static void testAnAtlasAsksForItsCellsAndOneGridIsAskedOnce() {
    entt::registry registry;
    const entt::entity big = texturedEmitter(registry, 16, 16, true);
    const entt::entity small = texturedEmitter(registry, 8, 8, true);
    std::vector<UvTransform> table{UvTransform{}};
    CHECK_EQ(RenderSystem::GatherParticleUvTransforms(registry, table, 4096), 0u);
    CHECK_EQ(table.size(), size_t(1 + 320));

    const auto& a = registry.get<ParticleEmitterComponent>(big);
    const auto& b = registry.get<ParticleEmitterComponent>(small);
    CHECK_EQ(a.uvSlotCount, 256u);
    CHECK_EQ(b.uvSlotCount, 64u);
    CHECK_MSG(a.uvSlotBase > 0 && b.uvSlotBase > 0, "no block sits on the identity");
    CHECK_MSG(a.uvSlotBase + 256 <= b.uvSlotBase || b.uvSlotBase + 64 <= a.uvSlotBase, "the blocks do not overlap");
    for (const uint32_t cell : {0u, 1u, 17u, 255u}) {
        CHECK_MSG(sameTransform(table[size_t(a.uvSlotBase) + cell], cellTransform(16, 16, cell)), "cell " + std::to_string(cell) + " of the 16 x 16 block");
    }
    CHECK_MSG(sameTransform(table[size_t(b.uvSlotBase) + 9], cellTransform(8, 8, 9)), "cell 9 of the 8 x 8 one");

    // A second emitter with a grid that is there already asks for nothing.
    const entt::entity again = texturedEmitter(registry, 16, 16, true);
    table.assign(1, UvTransform{});
    CHECK_EQ(RenderSystem::GatherParticleUvTransforms(registry, table, 4096), 0u);
    CHECK_EQ(table.size(), size_t(1 + 320));
    CHECK_EQ(registry.get<ParticleEmitterComponent>(again).uvSlotBase, registry.get<ParticleEmitterComponent>(big).uvSlotBase);
}

// What takes no slot: an emitter with no flipbook (its cell is 0, one slot when the sheet has more than one cell), no atlas, no picture, no live particle, or
// switched off.
static void testOnlyWhatIsDrawnTakesASlot() {
    entt::registry registry;
    const entt::entity still = texturedEmitter(registry, 4, 4, false);
    std::vector<UvTransform> table{UvTransform{}};
    RenderSystem::GatherParticleUvTransforms(registry, table, 4096);
    CHECK_EQ(table.size(), size_t(2));
    CHECK_MSG(sameTransform(table[1], cellTransform(4, 4, 0)), "the first cell, not the whole sheet");
    CHECK_EQ(registry.get<ParticleEmitterComponent>(still).uvSlotCount, 1u);

    registry.clear();
    const entt::entity whole = texturedEmitter(registry, 1, 1, true);
    const entt::entity degenerate = texturedEmitter(registry, 0, 4, true);
    const entt::entity plain = texturedEmitter(registry, 4, 4, true);
    registry.get<ParticleEmitterComponent>(plain).texturePath.clear();
    const entt::entity dead = texturedEmitter(registry, 4, 4, true);
    registry.get<ParticleEmitterComponent>(dead).particles.front().active = false;
    const entt::entity off = texturedEmitter(registry, 4, 4, true);
    Activation::SetActive(registry, off, false);
    table.assign(1, UvTransform{});
    RenderSystem::GatherParticleUvTransforms(registry, table, 4096);
    CHECK_EQ(table.size(), size_t(1));
    for (const entt::entity entity : {whole, degenerate, plain, dead, off}) {
        CHECK_EQ(registry.get<ParticleEmitterComponent>(entity).uvSlotCount, 0u);
    }
    CHECK_MSG(gatheredSlots(registry) == std::vector<int32_t>({0, 0, 0}), "what has no block is drawn with the identity");

    // What a block stops being: an emitter that held one and now takes none forgets it, so it cannot point into another's.
    registry.get<ParticleEmitterComponent>(whole).uvSlotBase = 7;
    registry.get<ParticleEmitterComponent>(whole).uvSlotCount = 3;
    table.assign(1, UvTransform{});
    RenderSystem::GatherParticleUvTransforms(registry, table, 4096);
    CHECK_EQ(registry.get<ParticleEmitterComponent>(whole).uvSlotCount, 0u);
}

// A table that is full gives the surplus cells the identity and counts them, so that the renderer says so (its own warning, once per change).
static void testCellsPastTheTableDropToTheIdentityAndAreCounted() {
    entt::registry registry;
    const entt::entity huge = texturedEmitter(registry, 64, 64, true);
    std::vector<UvTransform> table{UvTransform{}};
    CHECK_EQ(RenderSystem::GatherParticleUvTransforms(registry, table, 4096), 1u);
    CHECK_EQ(table.size(), size_t(4096));
    CHECK_EQ(registry.get<ParticleEmitterComponent>(huge).uvSlotCount, 4095u);

    const entt::entity late = texturedEmitter(registry, 8, 8, true);
    table.assign(1, UvTransform{});
    const uint32_t dropped = RenderSystem::GatherParticleUvTransforms(registry, table, 4096);
    CHECK_EQ(table.size(), size_t(4096));
    const auto& a = registry.get<ParticleEmitterComponent>(huge);
    const auto& b = registry.get<ParticleEmitterComponent>(late);
    CHECK_EQ(a.uvSlotCount + b.uvSlotCount, 4095u);
    CHECK_EQ(dropped, 4096u + 64u - 4095u);

    // A grid a scene can write that has more cells than a uint32 holds does not wrap to none.
    registry.clear();
    texturedEmitter(registry, 65536, 65536, true);
    table.assign(1, UvTransform{});
    CHECK_EQ(RenderSystem::GatherParticleUvTransforms(registry, table, 16), 0xFFFFFFF1u);   // 2^32 cells, 15 of them placed
    CHECK_EQ(table.size(), size_t(16));
    registry.clear();
    texturedEmitter(registry, 100000, 100000, true);
    table.assign(1, UvTransform{});
    CHECK_EQ(RenderSystem::GatherParticleUvTransforms(registry, table, 16), 0xFFFFFFFFu);   // and more dropped than a count holds says the most it can
}

// The frame is floor(age x cells), the age being the part of the particle's life already lived (lifetime counts down). No flipbook: cell 0.
static void testTheFrameFollowsTheAge() {
    entt::registry registry;
    for (const float remaining : {1.0f, 0.75f, 0.5f, 0.1f, 0.0f}) texturedEmitter(registry, 4, 1, true, remaining);
    std::vector<UvTransform> table{UvTransform{}};
    RenderSystem::GatherParticleUvTransforms(registry, table, 4096);
    std::vector<int32_t> slots = gatheredSlots(registry);
    CHECK_EQ(slots.size(), size_t(5));
    std::sort(slots.begin(), slots.end());
    const int32_t base = registry.get<ParticleEmitterComponent>(*registry.view<ParticleEmitterComponent>().begin()).uvSlotBase;
    CHECK_MSG(slots == std::vector<int32_t>({base, base + 1, base + 2, base + 3, base + 3}), "frames 0, 1, 2, 3 and the last at the very end");

    registry.clear();
    texturedEmitter(registry, 4, 1, false, 0.1f);
    table.assign(1, UvTransform{});
    RenderSystem::GatherParticleUvTransforms(registry, table, 4096);
    CHECK_MSG(gatheredSlots(registry) == std::vector<int32_t>({1}), "without a flipbook the particle keeps the first cell");
}

// --- the billboard of a textured particle (HK14) ---------------------------------------------------------------------------------------

// A textured particle is the unit quad (XY, facing +Z) placed to face the camera: its X axis the camera's right, its Y axis the camera's up, its +Z toward the
// eye, sized by the particle. The right and up are read from the frustum the frame culled with, so this checks them against the camera that made it: three
// cameras (straight down -Z, looking down as a strategy game does, oblique with a roll), perspective and orthographic, with Vulkan's flipped Y and without.
static void testABillboardFacesTheCameraAndIsSizedByTheParticle() {
    struct Camera {
        const char* name;
        glm::vec3 eye, target, up;
    };
    const Camera cameras[] = {
        {"down -z", glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f)},
        {"down at the ground", glm::vec3(0.0f, 10.0f, 0.001f), glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f)},
        {"oblique, rolled", glm::vec3(3.0f, 4.0f, 5.0f), glm::vec3(-1.0f, 0.0f, 0.5f), glm::vec3(0.3f, 1.0f, 0.1f)},
    };
    for (const Camera& c : cameras) {
        const glm::vec3 forward = glm::normalize(c.target - c.eye);
        const glm::vec3 right = glm::normalize(glm::cross(forward, c.up));
        const glm::vec3 up = glm::cross(right, forward);
        for (const bool orthographic : {false, true}) {
            for (const bool flipY : {false, true}) {
                const std::string label = std::string(c.name) + (orthographic ? " ortho" : " perspective") + (flipY ? " flipped" : "");
                glm::mat4 projection = orthographic ? glm::ortho(-4.0f, 4.0f, -3.0f, 3.0f, 0.1f, 100.0f)
                                                    : glm::perspective(glm::radians(55.0f), 1.6f, 0.1f, 100.0f);
                if (flipY) projection[1][1] *= -1.0f;
                const Frustum frustum = Frustum::FromMatrix(projection * glm::lookAt(c.eye, c.target, c.up));
                CHECK_MSG(near(frustum.RightDirection(), right), label + ": the right direction");
                CHECK_MSG(near(frustum.UpDirection(), up), label + ": the up direction");

                const glm::vec3 position(1.0f, 2.0f, -3.0f);
                const float size = 0.5f;
                const glm::mat4 model = RenderSystem::BillboardModel(position, size, frustum.RightDirection(), frustum.UpDirection());
                const auto at = [&](float x, float y) { return glm::vec3(model * glm::vec4(x, y, 0.0f, 1.0f)) - position; };
                CHECK_MSG(near(at(0.0f, 0.0f), glm::vec3(0.0f)), label + ": centred on the particle");
                CHECK_MSG(near(at(0.5f, 0.0f), right * size * 0.5f), label + ": +x of the quad is the camera's right, half a size out");
                CHECK_MSG(near(at(0.0f, 0.5f), up * size * 0.5f), label + ": +y of the quad is the camera's up");
                CHECK_MSG(near(glm::normalize(glm::mat3(model) * glm::vec3(0.0f, 0.0f, 1.0f)), -forward),
                          label + ": the quad's normal points back at the eye");
                CHECK_MSG(glm::determinant(glm::mat3(model)) > 0.0f, label + ": the basis is not mirrored");
            }
        }
    }
}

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

static bool sameMatrix(const glm::mat4& a, const glm::mat4& b) {
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            if (bitsOf(a[column][row]) != bitsOf(b[column][row])) return false;
        }
    }
    return true;
}

// The edges of `TransformSystem::CurrentWorldMatrix`, which the audio listener and the emitter's origin both read: an entity with no transform, one
// with no parent, and a hierarchy that is a loop. (The statement sweep found each of these deletions unnoticed: the audio suites and the cases above
// all use an entity with a transform and a chain that ends.)
static void testCurrentWorldMatrixAtItsEdges() {
    entt::registry registry;

    const entt::entity bare = registry.create();
    CHECK_MSG(sameMatrix(TransformSystem::CurrentWorldMatrix(registry, bare), glm::mat4(1.0f)), "an entity with no transform and no cache is the identity");
    registry.emplace<WorldTransformComponent>(bare).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(4.0f, 5.0f, 6.0f));
    CHECK_MSG(sameMatrix(TransformSystem::CurrentWorldMatrix(registry, bare), registry.get<WorldTransformComponent>(bare).matrix),
              "and with a cached world matrix it is that, there being nothing to compose");

    // Its own model matrix, to the bit: composing a chain of one multiplies the identity in, which turns a negative zero into a positive one.
    const entt::entity solo = registry.create();
    auto& soloTransform = registry.emplace<TransformComponent>(solo);
    soloTransform.position = glm::vec3(0.0f, 2.0f, -0.0f);
    soloTransform.rotation = glm::vec3(0.0f);
    CHECK_MSG(sameMatrix(TransformSystem::CurrentWorldMatrix(registry, solo), soloTransform.getModelMatrix()),
              "an entity with no parent is its own model matrix to the bit, negative zeros included");

    // A hierarchy that is a loop is cut where it closes: the entity, then its parent, and no more (not the loop composed round to the chain's limit).
    const entt::entity a = registry.create();
    const entt::entity b = registry.create();
    registry.emplace<TransformComponent>(a).position = glm::vec3(1.0f, 0.0f, 0.0f);
    registry.emplace<TransformComponent>(b).position = glm::vec3(0.0f, 10.0f, 0.0f);
    registry.emplace<HierarchyComponent>(a, b);
    registry.emplace<HierarchyComponent>(b, a);
    const glm::mat4 once = registry.get<TransformComponent>(b).getModelMatrix() * registry.get<TransformComponent>(a).getModelMatrix();
    CHECK_MSG(sameMatrix(TransformSystem::CurrentWorldMatrix(registry, a), once), "a loop in the hierarchy is composed once, from where it closes");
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

// What the frame reports of the refused: both counters, added to what they held (a frame may count other refusals first).
static void testTheRefusedParticlesAreCountedInBothCounters() {
    RenderSystem::Stats stats;
    stats.dropped = 3u;
    stats.particlesDropped = 0u;
    RenderSystem::CountRefusedParticles(stats, RenderSystem::ParticlesThatFit(70000, 1000, 65536));
    CHECK_MSG(stats.particlesDropped == 5464u, "the particles that had no record are counted apart");
    CHECK_MSG(stats.dropped == 3u + 5464u, "and are added to the Dropped draws the frame already had");
    RenderSystem::CountRefusedParticles(stats, RenderSystem::ParticlesThatFit(100, 0, 65536));
    CHECK_MSG(stats.particlesDropped == 5464u && stats.dropped == 3u + 5464u, "a frame that refused none adds nothing");
}

// ---- shapes and directions (X6, steps 2 and 3) ---------------------------------------------------------------------------------------
//
// Every sample is a function of the shape stream's eight draws (`ParticleSystem::ShapeDraws`, pinned against a Python implementation in
// test_particles). The cases below hold what the shapes make of them three ways: properties of the samples (inside, on the boundary,
// uniform), an oracle written here in double precision with libm from the same draws, and the orientation.

using Draws = std::array<float, 8>;
constexpr double kPi = 3.14159265358979323846;

ParticleEmitterComponent shapedEmitter(EmitterShape shape, glm::vec3 size, bool shell = false) {
    ParticleEmitterComponent emitter;
    emitter.seed = 7;  // its key reads neither the run seed nor an entity: one fountain wherever this runs
    emitter.shape = shape;
    emitter.shapeSize = size;
    emitter.shapeShell = shell;
    return emitter;
}

uint64_t keyOf(const ParticleEmitterComponent& emitter) { return ParticleSystem::DrawKey(emitter, 0, 0); }

ParticleSystem::Spawn spawnOf(const ParticleEmitterComponent& emitter, uint64_t k,
                              const ParticleSystem::Placement& placement = ParticleSystem::Placement{}) {
    return ParticleSystem::SpawnParticle(emitter, placement, keyOf(emitter), k);
}

double lengthOf(const glm::vec3& v) { return std::sqrt(double(v.x) * v.x + double(v.y) * v.y + double(v.z) * v.z); }

bool near(const glm::vec3& a, const glm::dvec3& b, double tolerance) {
    return std::fabs(a.x - b.x) <= tolerance && std::fabs(a.y - b.y) <= tolerance && std::fabs(a.z - b.z) <= tolerance;
}

// What a shape makes of its draws, in double precision with libm: a second implementation, not a copy of the first.
struct Local {
    glm::dvec3 position{0.0};
    glm::dvec3 outward{0.0};
    bool hasOutward{false};
};

Local oracleShape(EmitterShape shape, glm::dvec3 size, bool shell, double coneDegrees, const Draws& d) {
    Local out;
    const double u0 = d[0], u1 = d[1], u2 = d[2];
    switch (shape) {
    case EmitterShape::Point:
        break;
    case EmitterShape::Sphere:
    case EmitterShape::Hemisphere: {
        const double c = shape == EmitterShape::Sphere ? 2.0 * u0 - 1.0 : u0;
        const double phi = 2.0 * kPi * u1;
        const double s = std::sqrt(1.0 - c * c);
        const glm::dvec3 unit(s * std::cos(phi), c, s * std::sin(phi));
        const double radius = shell ? size.x : size.x * std::cbrt(u2);
        out.position = unit * radius;
        out.outward = unit;
        out.hasOutward = true;
        break;
    }
    case EmitterShape::Cone: {
        const double rho = shell ? 1.0 : std::sqrt(u0);
        const double phi = 2.0 * kPi * u1;
        out.position = glm::dvec3(size.x * rho * std::cos(phi), 0.0, size.x * rho * std::sin(phi));
        const double tilt = coneDegrees * kPi / 180.0 * rho;
        out.outward = glm::dvec3(std::sin(tilt) * std::cos(phi), std::cos(tilt), std::sin(tilt) * std::sin(phi));
        out.hasOutward = true;
        break;
    }
    case EmitterShape::Box: {
        if (!shell) {
            out.position = glm::dvec3((2 * u0 - 1) * size.x, (2 * u1 - 1) * size.y, (2 * u2 - 1) * size.z);
        } else {
            const double ax = size.y * size.z, ay = size.x * size.z, az = size.x * size.y;
            const double total = ax + ay + az;
            const double t = u2 * total;
            int axis = t < ax ? 0 : (t < ax + ay ? 1 : 2);
            if (axis == 2 && !(az > 0)) axis = ay > 0 ? 1 : 0;
            const double start = axis == 0 ? 0.0 : (axis == 1 ? ax : ax + ay);
            const double length = axis == 0 ? ax : (axis == 1 ? ay : az);
            const double f = length > 0 ? std::min(1.0, std::max(0.0, (t - start) / length)) : 0.5;
            const double sign = f < 0.5 ? -1.0 : 1.0;
            const double a = 2 * u0 - 1, b = 2 * u1 - 1;
            if (axis == 0) out.position = glm::dvec3(sign * size.x, a * size.y, b * size.z);
            else if (axis == 1) out.position = glm::dvec3(a * size.x, sign * size.y, b * size.z);
            else out.position = glm::dvec3(a * size.x, b * size.y, sign * size.z);
        }
        const double length = std::sqrt(glm::dot(out.position, out.position));
        if (length * length > 1e-24) { out.outward = out.position / length; out.hasOutward = true; }
        break;
    }
    case EmitterShape::Circle: {
        const double rho = shell ? 1.0 : std::sqrt(u0);
        const double phi = 2.0 * kPi * u1;
        out.position = glm::dvec3(size.x * rho * std::cos(phi), size.x * rho * std::sin(phi), 0.0);
        out.outward = glm::dvec3(std::cos(phi), std::sin(phi), 0.0);
        out.hasOutward = true;
        break;
    }
    case EmitterShape::Rectangle: {
        if (!shell) {
            out.position = glm::dvec3((2 * u0 - 1) * size.x, (2 * u1 - 1) * size.y, 0.0);
        } else {
            const double t = u2 * (size.x + size.y);
            if (t < size.x) {
                const double f = size.x > 0 ? t / size.x : 0.5;
                out.position = glm::dvec3((2 * u0 - 1) * size.x, (f < 0.5 ? -1.0 : 1.0) * size.y, 0.0);
            } else {
                const double f = size.y > 0 ? std::min(1.0, (t - size.x) / size.y) : 0.5;
                out.position = glm::dvec3((f < 0.5 ? -1.0 : 1.0) * size.x, (2 * u1 - 1) * size.y, 0.0);
            }
        }
        const double length = std::sqrt(glm::dot(out.position, out.position));
        if (length * length > 1e-24) { out.outward = out.position / length; out.hasOutward = true; }
        break;
    }
    case EmitterShape::Edge:
        out.position = glm::dvec3((2 * u0 - 1) * size.x, 0.0, 0.0);
        if (out.position.x != 0.0) { out.outward = glm::dvec3(out.position.x > 0 ? 1.0 : -1.0, 0.0, 0.0); out.hasOutward = true; }
        break;
    }
    return out;
}

constexpr EmitterShape kAllShapes[] = {EmitterShape::Point, EmitterShape::Sphere, EmitterShape::Hemisphere, EmitterShape::Cone,
                                       EmitterShape::Box,   EmitterShape::Circle, EmitterShape::Rectangle,  EmitterShape::Edge};

static void testEveryShapeMakesWhatItsDrawsSay() {
    // The same draws, run through the oracle: every shape, in the volume and on the shell, for fifty spawns each.
    const glm::vec3 size(1.5f, 0.75f, 2.25f);
    int compared = 0;
    for (const EmitterShape shape : kAllShapes) {
        for (int shell = 0; shell < 2; ++shell) {
            ParticleEmitterComponent emitter = shapedEmitter(shape, size, shell != 0);
            emitter.coneAngle = 35.0f;
            emitter.direction = EmitterDirection::Outward;
            emitter.speedMin = 1.25f;
            emitter.speedMax = 3.5f;
            const uint64_t key = keyOf(emitter);
            bool positionsAgree = true, directionsAgree = true, speedsAgree = true;
            for (uint64_t k = 0; k < 50; ++k) {
                const Draws d = ParticleSystem::ShapeDraws(key, k);
                const Local local = oracleShape(shape, size, shell != 0, 35.0, d);
                const ParticleSystem::Spawn spawn = spawnOf(emitter, k);
                positionsAgree = positionsAgree && near(spawn.position, local.position, 2e-5);

                // Outward: the shape's outward, or a direction drawn from draws 3 and 4 where the shape has none here.
                glm::dvec3 expected = local.outward;
                if (!local.hasOutward) {
                    const double c = 2.0 * d[3] - 1.0, phi = 2.0 * kPi * d[4], s = std::sqrt(1.0 - c * c);
                    expected = glm::dvec3(s * std::cos(phi), c, s * std::sin(phi));
                }
                const double speed = 1.25 + double(d[6]) * (3.5 - 1.25);
                const double length = lengthOf(spawn.velocity);
                speedsAgree = speedsAgree && std::fabs(length - speed) <= 2e-5 * std::max(1.0, speed);
                directionsAgree = directionsAgree && near(spawn.velocity / float(length), expected, 2e-5);
                ++compared;
            }
            const std::string name = "shape " + std::to_string(static_cast<int>(shape)) + (shell != 0 ? " shell" : " volume");
            CHECK_MSG(positionsAgree, name + ": positions are the oracle's");
            CHECK_MSG(directionsAgree, name + ": the outward direction is the oracle's");
            CHECK_MSG(speedsAgree, name + ": the speed is speedMin + draw 6 of the range");
        }
    }
    CHECK_EQ(compared, 8 * 2 * 50);
}

static void testEveryShapesSamplesAreInsideItsVolume() {
    constexpr int kN = 4000;
    constexpr float kTolerance = 1.00002f;

    {   // Sphere: inside, reaches the surface, and uniform in volume (the mean of (r/R)^3 is one half).
        const ParticleEmitterComponent emitter = shapedEmitter(EmitterShape::Sphere, glm::vec3(2.0f, 0.0f, 0.0f));
        double maxRadius = 0.0, meanCube = 0.0;
        for (uint64_t k = 0; k < kN; ++k) {
            const double r = lengthOf(spawnOf(emitter, k).position);
            maxRadius = std::max(maxRadius, r);
            meanCube += std::pow(r / 2.0, 3.0) / kN;
        }
        CHECK_MSG(maxRadius <= 2.0 * kTolerance && maxRadius > 1.9, "a sphere's samples fill it to the radius and no further");
        CHECK_MSG(std::fabs(meanCube - 0.5) < 0.03, "a sphere is filled uniformly by volume");
    }
    {   // Hemisphere: the +Y half only, and the mean height of a half ball is 3/8 of the radius.
        const ParticleEmitterComponent emitter = shapedEmitter(EmitterShape::Hemisphere, glm::vec3(2.0f, 0.0f, 0.0f));
        double maxRadius = 0.0, minY = 1e9, meanY = 0.0;
        for (uint64_t k = 0; k < kN; ++k) {
            const glm::vec3 p = spawnOf(emitter, k).position;
            maxRadius = std::max(maxRadius, lengthOf(p));
            minY = std::min<double>(minY, p.y);
            meanY += double(p.y) / kN;
        }
        CHECK_MSG(maxRadius <= 2.0 * kTolerance && minY >= 0.0, "a hemisphere is the +Y half of its ball");
        CHECK_MSG(std::fabs(meanY - 0.75) < 0.05, "a hemisphere is filled uniformly by volume (mean height 3/8 of the radius)");
    }
    {   // Cone: a disc in XZ at the base.
        const ParticleEmitterComponent emitter = shapedEmitter(EmitterShape::Cone, glm::vec3(1.5f, 0.0f, 0.0f));
        double maxRadius = 0.0, meanSquare = 0.0;
        bool flat = true;
        for (uint64_t k = 0; k < kN; ++k) {
            const glm::vec3 p = spawnOf(emitter, k).position;
            flat = flat && p.y == 0.0f;
            const double r = std::sqrt(double(p.x) * p.x + double(p.z) * p.z);
            maxRadius = std::max(maxRadius, r);
            meanSquare += (r / 1.5) * (r / 1.5) / kN;
        }
        CHECK_MSG(flat && maxRadius <= 1.5 * kTolerance && maxRadius > 1.4, "a cone's base is a disc in the XZ plane");
        CHECK_MSG(std::fabs(meanSquare - 0.5) < 0.03, "a disc is filled uniformly by area");
    }
    {   // Box: half-extents, uniform per axis.
        const ParticleEmitterComponent emitter = shapedEmitter(EmitterShape::Box, glm::vec3(0.5f, 1.0f, 2.0f));
        bool inside = true;
        double meanX = 0.0, meanY = 0.0, meanZ = 0.0;
        for (uint64_t k = 0; k < kN; ++k) {
            const glm::vec3 p = spawnOf(emitter, k).position;
            inside = inside && std::fabs(p.x) <= 0.5f && std::fabs(p.y) <= 1.0f && std::fabs(p.z) <= 2.0f;
            meanX += std::fabs(p.x) / 0.5 / kN; meanY += std::fabs(p.y) / 1.0 / kN; meanZ += std::fabs(p.z) / 2.0 / kN;
        }
        CHECK_MSG(inside, "a box's samples stay inside its half-extents");
        CHECK_MSG(std::fabs(meanX - 0.5) < 0.03 && std::fabs(meanY - 0.5) < 0.03 && std::fabs(meanZ - 0.5) < 0.03,
                  "a box is filled uniformly on each axis");
    }
    {   // Circle: a disc in XY.
        const ParticleEmitterComponent emitter = shapedEmitter(EmitterShape::Circle, glm::vec3(1.5f, 0.0f, 0.0f));
        double maxRadius = 0.0, meanSquare = 0.0;
        bool flat = true;
        for (uint64_t k = 0; k < kN; ++k) {
            const glm::vec3 p = spawnOf(emitter, k).position;
            flat = flat && p.z == 0.0f;
            const double r = std::sqrt(double(p.x) * p.x + double(p.y) * p.y);
            maxRadius = std::max(maxRadius, r);
            meanSquare += (r / 1.5) * (r / 1.5) / kN;
        }
        CHECK_MSG(flat && maxRadius <= 1.5 * kTolerance && maxRadius > 1.4, "a circle is a disc in the XY plane");
        CHECK_MSG(std::fabs(meanSquare - 0.5) < 0.03, "a circle is filled uniformly by area");
    }
    {   // Rectangle: half-extents x and y in XY.
        const ParticleEmitterComponent emitter = shapedEmitter(EmitterShape::Rectangle, glm::vec3(1.0f, 2.0f, 9.0f));
        bool inside = true;
        double meanX = 0.0, meanY = 0.0;
        for (uint64_t k = 0; k < kN; ++k) {
            const glm::vec3 p = spawnOf(emitter, k).position;
            inside = inside && p.z == 0.0f && std::fabs(p.x) <= 1.0f && std::fabs(p.y) <= 2.0f;
            meanX += std::fabs(p.x) / 1.0 / kN; meanY += std::fabs(p.y) / 2.0 / kN;
        }
        CHECK_MSG(inside, "a rectangle lies in the XY plane inside its half-extents, and ignores shapeSize.z");
        CHECK_MSG(std::fabs(meanX - 0.5) < 0.03 && std::fabs(meanY - 0.5) < 0.03, "a rectangle is filled uniformly");
    }
    {   // Edge: along X.
        const ParticleEmitterComponent emitter = shapedEmitter(EmitterShape::Edge, glm::vec3(3.0f, 5.0f, 7.0f));
        bool onTheLine = true, sawNegative = false, sawPositive = false;
        double meanAbs = 0.0;
        for (uint64_t k = 0; k < kN; ++k) {
            const glm::vec3 p = spawnOf(emitter, k).position;
            onTheLine = onTheLine && p.y == 0.0f && p.z == 0.0f && std::fabs(p.x) <= 3.0f;
            sawNegative = sawNegative || p.x < 0.0f;
            sawPositive = sawPositive || p.x > 0.0f;
            meanAbs += std::fabs(p.x) / 3.0 / kN;
        }
        CHECK_MSG(onTheLine && sawNegative && sawPositive, "an edge is a line along X through the emitter, both ways");
        CHECK_MSG(std::fabs(meanAbs - 0.5) < 0.03, "an edge is filled uniformly");
    }
    {   // Point: the placement's origin, to the bit, whatever the size says.
        ParticleSystem::Placement placement;
        placement.origin = glm::vec3(1.0f, 2.0f, 3.0f);
        const ParticleEmitterComponent emitter = shapedEmitter(EmitterShape::Point, glm::vec3(9.0f));
        bool atOrigin = true;
        for (uint64_t k = 0; k < 100; ++k) atOrigin = atOrigin && sameBits(spawnOf(emitter, k, placement).position, placement.origin);
        CHECK_MSG(atOrigin, "a point shape is the emitter's position to the bit");
    }
    {   // A negative size is the same shape (a half-extent is a length), and a size that is not a number is nothing.
        const ParticleEmitterComponent positive = shapedEmitter(EmitterShape::Box, glm::vec3(1.0f, 2.0f, 3.0f));
        const ParticleEmitterComponent negative = shapedEmitter(EmitterShape::Box, glm::vec3(-1.0f, -2.0f, -3.0f));
        ParticleEmitterComponent broken = shapedEmitter(EmitterShape::Box, glm::vec3(std::nanf(""), 2.0f, INFINITY));
        bool same = true, finite = true;
        for (uint64_t k = 0; k < 50; ++k) {
            same = same && sameBits(spawnOf(positive, k).position, spawnOf(negative, k).position);
            const glm::vec3 p = spawnOf(broken, k).position;
            finite = finite && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) && p.x == 0.0f && p.z == 0.0f;
        }
        CHECK_MSG(same, "a negative half-extent is its length");
        CHECK_MSG(finite, "a size that is not a number is zero, never a NaN in a particle");
    }
}

static void testTheShellIsTheBoundary() {
    constexpr int kN = 3000;
    const auto onShell = [](EmitterShape shape, glm::vec3 size, auto&& distanceFromBoundary) {
        const ParticleEmitterComponent emitter = shapedEmitter(shape, size, true);
        double worst = 0.0;
        for (uint64_t k = 0; k < kN; ++k) worst = std::max(worst, std::fabs(double(distanceFromBoundary(spawnOf(emitter, k).position))));
        return worst;
    };
    CHECK_MSG(onShell(EmitterShape::Sphere, glm::vec3(2.0f, 0, 0), [](glm::vec3 p) { return lengthOf(p) - 2.0; }) < 1e-4,
              "a sphere's shell is its surface");
    CHECK_MSG(onShell(EmitterShape::Hemisphere, glm::vec3(2.0f, 0, 0), [](glm::vec3 p) { return lengthOf(p) - 2.0; }) < 1e-4,
              "a hemisphere's shell is its curved surface");
    CHECK_MSG(onShell(EmitterShape::Cone, glm::vec3(1.5f, 0, 0),
                      [](glm::vec3 p) { return std::sqrt(double(p.x) * p.x + double(p.z) * p.z) - 1.5; }) < 1e-4,
              "a cone's shell is its rim");
    CHECK_MSG(onShell(EmitterShape::Circle, glm::vec3(1.5f, 0, 0),
                      [](glm::vec3 p) { return std::sqrt(double(p.x) * p.x + double(p.y) * p.y) - 1.5; }) < 1e-4,
              "a circle's shell is its circumference");

    {   // Box: every sample on a face, inside the box, and the faces visited in proportion to their area and both signs.
        const glm::vec3 half(1.0f, 2.0f, 3.0f);
        const ParticleEmitterComponent emitter = shapedEmitter(EmitterShape::Box, half, true);
        int count[3][2] = {};
        bool onAFace = true;
        for (uint64_t k = 0; k < 6000; ++k) {
            const glm::vec3 p = spawnOf(emitter, k).position;
            const bool xFace = std::fabs(std::fabs(p.x) - half.x) < 1e-5f;
            const bool yFace = std::fabs(std::fabs(p.y) - half.y) < 1e-5f;
            const bool zFace = std::fabs(std::fabs(p.z) - half.z) < 1e-5f;
            onAFace = onAFace && (xFace || yFace || zFace) && std::fabs(p.x) <= half.x * 1.00001f &&
                      std::fabs(p.y) <= half.y * 1.00001f && std::fabs(p.z) <= half.z * 1.00001f;
            if (xFace) ++count[0][p.x > 0.0f ? 1 : 0];
            else if (yFace) ++count[1][p.y > 0.0f ? 1 : 0];
            else if (zFace) ++count[2][p.z > 0.0f ? 1 : 0];
        }
        CHECK_MSG(onAFace, "a box's shell is on its faces");
        // Areas: x faces 4*2*3 = 24 of 88... as fractions of the six faces, 6 : 3 : 2 over 11, each split between its two signs.
        const double total = 6000.0;
        CHECK_MSG(std::fabs((count[0][0] + count[0][1]) / total - 6.0 / 11.0) < 0.03, "the x faces are visited by their share of the area");
        CHECK_MSG(std::fabs((count[1][0] + count[1][1]) / total - 3.0 / 11.0) < 0.03, "the y faces are visited by their share of the area");
        CHECK_MSG(std::fabs((count[2][0] + count[2][1]) / total - 2.0 / 11.0) < 0.03, "the z faces are visited by their share of the area");
        CHECK_MSG(std::fabs(count[0][0] - count[0][1]) < 0.1 * (count[0][0] + count[0][1]) &&
                      std::fabs(count[1][0] - count[1][1]) < 0.15 * (count[1][0] + count[1][1]) &&
                      std::fabs(count[2][0] - count[2][1]) < 0.2 * (count[2][0] + count[2][1]),
                  "each face pair is visited about equally on its two sides");
    }
    {   // Rectangle: the perimeter, in proportion to the edge lengths.
        const ParticleEmitterComponent emitter = shapedEmitter(EmitterShape::Rectangle, glm::vec3(1.0f, 3.0f, 0.0f), true);
        int horizontal = 0;
        bool onEdge = true;
        for (uint64_t k = 0; k < 4000; ++k) {
            const glm::vec3 p = spawnOf(emitter, k).position;
            const bool top = std::fabs(std::fabs(p.y) - 3.0f) < 1e-5f, side = std::fabs(std::fabs(p.x) - 1.0f) < 1e-5f;
            onEdge = onEdge && (top || side) && p.z == 0.0f && std::fabs(p.x) <= 1.00001f && std::fabs(p.y) <= 3.00001f;
            if (top && !side) ++horizontal;
        }
        CHECK_MSG(onEdge, "a rectangle's shell is its perimeter");
        CHECK_MSG(std::fabs(horizontal / 4000.0 - 0.25) < 0.04, "the long edges take their share of the perimeter (1 : 3)");
    }
    {   // An edge and a point have no interior to leave out: the shell flag changes nothing, to the bit.
        const ParticleEmitterComponent edgeShell = shapedEmitter(EmitterShape::Edge, glm::vec3(3.0f, 0, 0), true);
        const ParticleEmitterComponent edgeVolume = shapedEmitter(EmitterShape::Edge, glm::vec3(3.0f, 0, 0), false);
        const ParticleEmitterComponent pointShell = shapedEmitter(EmitterShape::Point, glm::vec3(3.0f), true);
        bool same = true;
        for (uint64_t k = 0; k < 50; ++k) {
            same = same && sameBits(spawnOf(edgeShell, k).position, spawnOf(edgeVolume, k).position) &&
                   sameBits(spawnOf(pointShell, k).position, glm::vec3(0.0f));
        }
        CHECK_MSG(same, "the shell flag does not change an edge or a point");
    }
    {   // A box with no thickness has faces of no area but still a shell (a line or a plane): never a NaN.
        const ParticleEmitterComponent flat = shapedEmitter(EmitterShape::Box, glm::vec3(2.0f, 1.0f, 0.0f), true);
        const ParticleEmitterComponent line = shapedEmitter(EmitterShape::Box, glm::vec3(2.0f, 0.0f, 0.0f), true);
        const ParticleEmitterComponent nothing = shapedEmitter(EmitterShape::Box, glm::vec3(0.0f), true);
        bool finite = true;
        for (uint64_t k = 0; k < 200; ++k) {
            for (const ParticleEmitterComponent* e : {&flat, &line, &nothing}) {
                const glm::vec3 p = spawnOf(*e, k).position;
                finite = finite && std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
            }
            finite = finite && spawnOf(flat, k).position.z == 0.0f && spawnOf(line, k).position.y == 0.0f &&
                     sameBits(spawnOf(nothing, k).position, glm::vec3(0.0f));
        }
        CHECK_MSG(finite, "a flat or empty box's shell is finite and where it must be");
    }
}

static void testDirections() {
    constexpr int kN = 4000;
    {   // Outward from a sphere's surface: away from the centre, at a speed in range.
        ParticleEmitterComponent emitter = shapedEmitter(EmitterShape::Sphere, glm::vec3(2.0f, 0, 0), true);
        emitter.direction = EmitterDirection::Outward;
        emitter.speedMin = 1.5f;
        emitter.speedMax = 1.5f;
        bool away = true, speed = true;
        for (uint64_t k = 0; k < 500; ++k) {
            const ParticleSystem::Spawn spawn = spawnOf(emitter, k);
            speed = speed && std::fabs(lengthOf(spawn.velocity) - 1.5) < 1e-5;
            away = away && near(spawn.velocity / 1.5f, glm::dvec3(spawn.position) / 2.0, 1e-4);
        }
        CHECK_MSG(speed, "a speed range of one number is that number");
        CHECK_MSG(away, "outward from a sphere's surface is along the radius, away from the centre");
    }
    {   // A point has no outward: a direction is drawn, uniform on the sphere, at a speed in [min, max).
        ParticleEmitterComponent emitter = shapedEmitter(EmitterShape::Point, glm::vec3(0.0f));
        emitter.direction = EmitterDirection::Outward;
        emitter.speedMin = 1.0f;
        emitter.speedMax = 3.0f;
        glm::dvec3 mean(0.0);
        double meanSpeed = 0.0, minSpeed = 1e9, maxSpeed = 0.0;
        for (uint64_t k = 0; k < kN; ++k) {
            const glm::vec3 v = spawnOf(emitter, k).velocity;
            const double speed = lengthOf(v);
            mean += glm::dvec3(v) / speed / double(kN);
            meanSpeed += speed / kN;
            minSpeed = std::min(minSpeed, speed);
            maxSpeed = std::max(maxSpeed, speed);
        }
        CHECK_MSG(lengthOf(glm::vec3(mean)) < 0.05, "a point's outward directions average to nothing: they point everywhere");
        CHECK_MSG(minSpeed >= 1.0 - 1e-5 && maxSpeed < 3.0 + 1e-5 && std::fabs(meanSpeed - 2.0) < 0.05,
                  "speeds are spread over [speedMin, speedMax)");
    }
    {   // The cone: from the base, a particle leaves along the wall's direction scaled by where on the base it started.
        ParticleEmitterComponent emitter = shapedEmitter(EmitterShape::Cone, glm::vec3(1.0f, 0, 0), true);
        emitter.direction = EmitterDirection::Outward;
        emitter.coneAngle = 40.0f;
        emitter.speedMin = emitter.speedMax = 2.0f;
        bool atTheWall = true;
        for (uint64_t k = 0; k < 200; ++k) {
            const glm::vec3 v = spawnOf(emitter, k).velocity;
            const double angle = std::acos(std::min(1.0, std::max(-1.0, double(v.y) / 2.0))) * 180.0 / kPi;
            atTheWall = atTheWall && std::fabs(angle - 40.0) < 0.01;
        }
        CHECK_MSG(atTheWall, "from a cone's rim a particle leaves at the cone's angle from its axis");
    }
    {   // Axis: the normalised axis, whatever its length, at a speed in range; a zero axis is up.
        ParticleEmitterComponent emitter;
        emitter.seed = 7;
        emitter.direction = EmitterDirection::Axis;
        emitter.directionAxis = glm::vec3(0.0f, 0.0f, 5.0f);
        emitter.speedMin = 1.0f;
        emitter.speedMax = 2.0f;
        bool along = true, inRange = true;
        double mean = 0.0;
        for (uint64_t k = 0; k < kN; ++k) {
            const glm::vec3 v = spawnOf(emitter, k).velocity;
            along = along && v.x == 0.0f && v.y == 0.0f;
            inRange = inRange && v.z >= 1.0f && v.z < 2.0f;
            mean += double(v.z) / kN;
        }
        CHECK_MSG(along && inRange, "an axis of any length is the direction, and the speed is in [speedMin, speedMax)");
        CHECK_MSG(std::fabs(mean - 1.5) < 0.03, "speeds are uniform over the range");
        emitter.directionAxis = glm::vec3(0.0f);
        CHECK_MSG(spawnOf(emitter, 0).velocity.x == 0.0f && spawnOf(emitter, 0).velocity.z == 0.0f && spawnOf(emitter, 0).velocity.y >= 1.0f,
                  "a zero axis is +Y");
        emitter.directionAxis = glm::vec3(std::nanf(""), 0.0f, 0.0f);
        const glm::vec3 broken = spawnOf(emitter, 0).velocity;
        CHECK_MSG(std::isfinite(broken.x) && std::isfinite(broken.y) && std::isfinite(broken.z) && broken.y >= 1.0f,
                  "an axis that is not a number is +Y, never a NaN velocity");
    }
    {   // Spread: inside the cap about the axis, uniform in solid angle (the mean cosine is (1 + cos a) / 2).
        ParticleEmitterComponent emitter;
        emitter.seed = 7;
        emitter.direction = EmitterDirection::Spread;
        emitter.directionAxis = glm::vec3(1.0f, 1.0f, 0.0f);
        emitter.coneAngle = 30.0f;
        emitter.speedMin = emitter.speedMax = 2.0f;
        const glm::dvec3 axis = glm::dvec3(1.0, 1.0, 0.0) / std::sqrt(2.0);
        double minCosine = 1.0, meanCosine = 0.0;
        for (uint64_t k = 0; k < kN; ++k) {
            const glm::vec3 v = spawnOf(emitter, k).velocity;
            const double cosine = glm::dot(glm::dvec3(v) / lengthOf(v), axis);
            minCosine = std::min(minCosine, cosine);
            meanCosine += cosine / kN;
        }
        const double capCosine = std::cos(30.0 * kPi / 180.0);
        CHECK_MSG(minCosine >= capCosine - 1e-5, "a spread stays inside its cap");
        CHECK_MSG(minCosine < capCosine + 0.01, "a spread reaches the edge of its cap");
        CHECK_MSG(std::fabs(meanCosine - (1.0 + capCosine) / 2.0) < 0.01, "a spread is uniform over the cap");

        emitter.coneAngle = 0.0f;
        bool exact = true;
        for (uint64_t k = 0; k < 100; ++k) {
            exact = exact && near(spawnOf(emitter, k).velocity / 2.0f, axis, 1e-6);
        }
        CHECK_MSG(exact, "a spread of no angle is the axis");

        emitter.coneAngle = 180.0f;
        glm::dvec3 mean(0.0);
        for (uint64_t k = 0; k < kN; ++k) {
            const glm::vec3 v = spawnOf(emitter, k).velocity;
            mean += glm::dvec3(v) / lengthOf(v) / double(kN);
        }
        CHECK_MSG(lengthOf(glm::vec3(mean)) < 0.05, "a spread of 180 degrees is every direction");
    }
}

// The emitter's frame: a shape's offsets and every non-Legacy velocity are turned by the world orientation, and the Legacy velocity never.
static void testTheEmittersOrientationTurnsItsShapeAndDirection() {
    // Rotated a quarter turn about Z: X -> Y, Y -> -X.
    ParticleSystem::Placement turned;
    turned.origin = glm::vec3(10.0f, 0.0f, 0.0f);
    turned.orientation = glm::mat3(glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f));

    ParticleEmitterComponent edge = shapedEmitter(EmitterShape::Edge, glm::vec3(2.0f, 0, 0));
    edge.direction = EmitterDirection::Axis;
    edge.directionAxis = glm::vec3(1.0f, 0.0f, 0.0f);
    edge.speedMin = edge.speedMax = 3.0f;
    bool alongY = true, thrownUp = true;
    for (uint64_t k = 0; k < 100; ++k) {
        const ParticleSystem::Spawn spawn = spawnOf(edge, k, turned);
        alongY = alongY && spawn.position.x == 10.0f && std::fabs(spawn.position.y) <= 2.0f && spawn.position.z == 0.0f;
        thrownUp = thrownUp && spawn.velocity.x == 0.0f && spawn.velocity.y == 3.0f && spawn.velocity.z == 0.0f;
    }
    CHECK_MSG(alongY, "an edge along the emitter's X lies along world Y when the emitter is turned a quarter about Z");
    CHECK_MSG(thrownUp, "an axis of the emitter's X is thrown along world Y");

    // A Spread about the emitter's +Y, turned, is a Spread about the world's -X.
    ParticleEmitterComponent spread;
    spread.seed = 7;
    spread.direction = EmitterDirection::Spread;
    spread.coneAngle = 10.0f;
    spread.speedMin = spread.speedMax = 1.0f;
    double lowest = 1.0;
    for (uint64_t k = 0; k < 200; ++k) lowest = std::min<double>(lowest, -spawnOf(spread, k, turned).velocity.x);
    CHECK_MSG(lowest >= std::cos(10.0 * kPi / 180.0) - 1e-5, "a spread turns with the emitter");

    // LEGACY NEVER TURNS: the same velocity bits turned or not (and the same particle, whatever the shape).
    ParticleEmitterComponent legacy;
    legacy.velocityRange = glm::vec3(1.7f, 3.3f, 0.9f);
    ParticleSystem::Placement upright;
    upright.origin = turned.origin;
    bool unturned = true;
    for (uint64_t k = 0; k < 50; ++k) unturned = unturned && sameBits(spawnOf(legacy, k, turned).velocity, spawnOf(legacy, k, upright).velocity);
    CHECK_MSG(unturned, "the Legacy velocity is in world axes whatever the emitter's orientation");

    // Through Update: a TransformComponent turned a quarter about Z, scaled by five (which is not applied).
    entt::registry registry;
    const entt::entity entity = addEmitter(registry, 64.0f);
    auto& transform = registry.get<TransformComponent>(entity);
    transform.position = glm::vec3(10.0f, 0.0f, 0.0f);
    transform.rotation = glm::vec3(0.0f, 0.0f, static_cast<float>(kPi / 2.0));
    transform.scale = glm::vec3(5.0f);
    auto& emitter = registry.get<ParticleEmitterComponent>(entity);
    emitter = edge;
    emitter.maxParticles = 256;
    emitter.emitRate = 64.0f;
    emitter.particleLifetime = 1000.0f;
    const float dt = 1.0f / 64.0f;
    ParticleSystem::Update(registry, dt);
    bool pass = true;
    size_t seen = 0;
    for (const Particle& particle : emitter.particles) {
        if (!particle.active) continue;
        ++seen;
        // Born on the line x = 10 along Y (to the turn's own rounding), within the half-length, not five times it; thrown along +Y.
        pass = pass && std::fabs(particle.position.x - 10.0f) < 1e-4f && std::fabs(particle.position.y) <= 2.0f + 3.0f * dt &&
               std::fabs(particle.velocity.x) < 1e-4f && std::fabs(particle.velocity.z) < 1e-4f &&
               std::fabs(particle.velocity.y - (3.0f - 1.5f * dt)) < 1e-4f;
    }
    CHECK_MSG(seen == 1 && pass, "through Update: an emitter turned and scaled places its shape by the turn alone");

    // A scale of zero has no direction in its columns: the orientation falls back to the world's axes, finite.
    entt::registry degenerate;
    const entt::entity flat = addEmitter(degenerate, 64.0f);
    degenerate.get<TransformComponent>(flat).scale = glm::vec3(0.0f);
    degenerate.get<ParticleEmitterComponent>(flat) = edge;
    degenerate.get<ParticleEmitterComponent>(flat).emitRate = 64.0f;
    degenerate.get<ParticleEmitterComponent>(flat).maxParticles = 8;
    ParticleSystem::Update(degenerate, dt);
    bool finite = false;
    for (const Particle& particle : degenerate.get<ParticleEmitterComponent>(flat).particles) {
        if (!particle.active) continue;
        finite = std::isfinite(particle.position.x) && std::isfinite(particle.velocity.x) && std::fabs(particle.velocity.x - 3.0f) < 1e-5f;
    }
    CHECK_MSG(finite, "a scale of zero does not make a NaN of the orientation");

    // And through a parent: the child's frame is the chain's.
    entt::registry parented;
    const entt::entity parent = parented.create();
    auto& parentTransform = parented.emplace<TransformComponent>(parent);
    parentTransform.position = glm::vec3(10.0f, 0.0f, 0.0f);
    parentTransform.rotation = glm::vec3(0.0f, 0.0f, static_cast<float>(kPi / 2.0));
    const entt::entity child = addEmitter(parented, 64.0f);
    parented.emplace<HierarchyComponent>(child, parent);
    parented.get<ParticleEmitterComponent>(child) = edge;
    parented.get<ParticleEmitterComponent>(child).emitRate = 64.0f;
    parented.get<ParticleEmitterComponent>(child).maxParticles = 8;
    ParticleSystem::Update(parented, dt);
    bool inChain = false;
    for (const Particle& particle : parented.get<ParticleEmitterComponent>(child).particles) {
        if (!particle.active) continue;
        inChain = std::fabs(particle.position.x - 10.0f) < 1e-4f && std::fabs(particle.velocity.y - (3.0f - 1.5f * dt)) < 1e-4f;
    }
    CHECK_MSG(inChain, "a parented emitter's shape and direction are turned by the whole chain");
}

static void testASpawnIsAPureFunctionOfItsInputs() {
    ParticleEmitterComponent emitter = shapedEmitter(EmitterShape::Sphere, glm::vec3(2.0f, 0, 0));
    emitter.direction = EmitterDirection::Spread;
    emitter.coneAngle = 50.0f;
    // k = 5 first, then 0..5, then 5 again: the same bits each time (nothing is carried between spawns).
    const ParticleSystem::Spawn first = spawnOf(emitter, 5);
    for (uint64_t k = 0; k <= 5; ++k) (void)spawnOf(emitter, k);
    const ParticleSystem::Spawn again = spawnOf(emitter, 5);
    CHECK_MSG(sameBits(first.position, again.position) && sameBits(first.velocity, again.velocity), "a spawn is a function of its inputs");

    // Distinct spawns are distinct, and a different seed is a different particle.
    CHECK_MSG(!sameBits(spawnOf(emitter, 0).position, spawnOf(emitter, 1).position), "the k-th and the (k+1)-th spawn differ");
    ParticleEmitterComponent other = emitter;
    other.seed = 8;
    CHECK_MSG(!sameBits(spawnOf(emitter, 3).position, spawnOf(other, 3).position), "another seed is another particle");

    // A default emitter's spawn is exactly what the system always did: the placement's origin, to the bit, and InitialVelocity's three draws.
    ParticleEmitterComponent legacy;
    legacy.velocityRange = glm::vec3(1.7f, 3.3f, 0.9f);
    ParticleSystem::Placement placement;
    placement.origin = glm::vec3(1.5f, -2.25f, 0.75f);
    const uint64_t salt = RandomService::kIndexSaltFlag | 4u;
    const uint64_t key = ParticleSystem::DrawKey(legacy, 3, salt);
    bool same = true;
    for (uint64_t k = 0; k < 20; ++k) {
        const ParticleSystem::Spawn spawn = ParticleSystem::SpawnParticle(legacy, placement, key, k);
        same = same && sameBits(spawn.position, placement.origin) && sameBits(spawn.velocity, ParticleSystem::InitialVelocity(legacy, 3, salt, k));
    }
    CHECK_MSG(same, "a default emitter's spawn is its origin and InitialVelocity, to the bit");

    // The Legacy velocity of a shaped emitter is the Legacy velocity (the shape moves where it starts, not how it is thrown).
    ParticleEmitterComponent shapedLegacy = legacy;
    shapedLegacy.shape = EmitterShape::Box;
    bool thrownAlike = true, startedApart = false;
    for (uint64_t k = 0; k < 20; ++k) {
        const ParticleSystem::Spawn spawn = ParticleSystem::SpawnParticle(shapedLegacy, placement, key, k);
        thrownAlike = thrownAlike && sameBits(spawn.velocity, ParticleSystem::InitialVelocity(legacy, 3, salt, k));
        startedApart = startedApart || !sameBits(spawn.position, placement.origin);
    }
    CHECK_MSG(thrownAlike && startedApart, "a shape with the Legacy direction changes where a particle starts and not how it is thrown");
}

// The accumulator's guards: finite arithmetic is unchanged (test_particles pins it) and what was undefined is now nothing.
static void testTheAccumulatorSurvivesWhatWasUndefined() {
    const float dt = 1.0f / 60.0f;
    {   // A time that is not a time.
        entt::registry registry;
        const entt::entity entity = addEmitter(registry, 600.0f);
        ParticleSystem::Update(registry, std::nanf(""));
        ParticleSystem::Update(registry, -1.0f);
        ParticleSystem::Update(registry, 0.0f);
        const auto& emitter = registry.get<ParticleEmitterComponent>(entity);
        CHECK_MSG(emitter.spawnCount == 0 && bitsOf(emitter.emitAccumulator) == bitsOf(0.0f), "a delta that is not positive does nothing");
    }
    {   // A rate that is not a number, an infinite delta: no spawn and an accumulator that is a number.
        entt::registry registry;
        const entt::entity entity = addEmitter(registry, std::nanf(""));
        ParticleSystem::Update(registry, dt);
        auto& emitter = registry.get<ParticleEmitterComponent>(entity);
        CHECK_MSG(emitter.spawnCount == 0 && emitter.emitAccumulator == 0.0f, "a NaN rate spawns nothing and leaves no NaN behind");
        emitter.emitRate = 60.0f;
        ParticleSystem::Update(registry, INFINITY);
        CHECK_MSG(emitter.spawnCount == 0 && emitter.emitAccumulator == 0.0f, "an infinite delta spawns nothing and leaves no infinity behind");
        ParticleSystem::Update(registry, 0.5f);
        CHECK_MSG(emitter.spawnCount == 30, "and the emitter is as healthy as before: half a second at 60 a second is 30");
    }
    {   // A negative rate is no debt.
        entt::registry registry;
        const entt::entity entity = addEmitter(registry, -1000.5f);
        ParticleSystem::Update(registry, 1.0f);
        auto& emitter = registry.get<ParticleEmitterComponent>(entity);
        CHECK_MSG(emitter.spawnCount == 0 && emitter.emitAccumulator == 0.0f, "a negative rate spawns nothing");
        emitter.emitRate = 60.0f;
        ParticleSystem::Update(registry, 0.5f);
        CHECK_MSG(emitter.spawnCount == 30, "and leaves no debt for the first positive rate to repay");
    }
    {   // A rate that outruns an int: the pool fills and nothing overflows.
        entt::registry registry;
        const entt::entity entity = addEmitter(registry, 1.0e30f);
        ParticleSystem::Update(registry, 1.0f);
        const auto& emitter = registry.get<ParticleEmitterComponent>(entity);
        CHECK_MSG(emitter.spawnCount == 256 && std::isfinite(emitter.emitAccumulator), "a rate past an int fills the pool and nothing more");
    }
}

// ---- bursts, duration, loop, prewarm and play control (X6, step 4) ---------------------------------------------------------------------

// An emitter that spawns nothing of its own (a rate of zero) unless the case says so, in a pool big enough that nothing is recycled.
struct Rig {
    entt::registry registry;
    entt::entity entity{entt::null};

    explicit Rig(float rate = 0.0f, uint32_t pool = 4096u, float lifetime = 1000.0f) {
        entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        auto& emitter = registry.emplace<ParticleEmitterComponent>(entity);
        emitter.maxParticles = pool;
        emitter.emitRate = rate;
        emitter.particleLifetime = lifetime;
        emitter.velocityRange = glm::vec3(1.0f, 1.0f, 1.0f);
    }
    ParticleEmitterComponent& emitter() { return registry.get<ParticleEmitterComponent>(entity); }
    void step(float dt) { ParticleSystem::Update(registry, dt); }
    size_t live() {
        size_t count = 0;
        for (const Particle& particle : emitter().particles) count += particle.active ? 1u : 0u;
        return count;
    }
};

// The same total time cut into frames in different ways, deterministically (a small LCG, so no standard-library distribution is involved).
std::vector<float> splitTime(float total, int style, uint32_t seed) {
    std::vector<float> frames;
    float done = 0.0f;
    uint32_t state = seed * 2654435761u + 12345u;
    while (done < total) {
        float dt = 1.0f / 60.0f;
        if (style == 1) dt = 0.13f;
        if (style == 2) dt = total;  // one frame
        if (style == 3) {
            state = state * 1664525u + 1013904223u;
            dt = 0.0005f + 0.03f * static_cast<float>(state >> 8) / 16777216.0f;
        }
        if (style == 4) dt = 1.0f / 64.0f;  // exact in binary: the sums are exact
        frames.push_back(dt);
        done += dt;
    }
    return frames;
}

static void testABurstIsSpentExactlyOnceHoweverTheFramesFall() {
    for (int style = 0; style < 5; ++style) {
        for (uint32_t seed = 0; seed < (style == 3 ? 40u : 1u); ++seed) {
            Rig rig;
            rig.emitter().bursts = {EmitterBurst{0.5f, 7u, 1u, 0.1f}};
            bool onTime = true;
            for (const float dt : splitTime(1.2f, style, seed)) {
                rig.step(dt);
                // Fired in the frame whose window [t0, t1) holds 0.5, so once the run's time is past it and never before.
                const uint64_t expected = rig.emitter().systemTime > 0.5f ? 7u : 0u;
                onTime = onTime && rig.emitter().spawnCount == expected;
            }
            CHECK_MSG(onTime, "style " + std::to_string(style) + " seed " + std::to_string(seed) + ": a burst fires in the frame that carries its time, once");
            CHECK_MSG(rig.emitter().spawnCount == 7u, "and the particles it threw are seven");
        }
    }
    // A burst at exactly the run's first instant fires in the first frame; one at exactly a frame boundary fires in the frame that starts there.
    Rig rig;
    rig.emitter().bursts = {EmitterBurst{0.0f, 3u, 1u, 0.1f}, EmitterBurst{0.25f, 4u, 1u, 0.1f}};
    rig.step(0.25f);
    CHECK_MSG(rig.emitter().spawnCount == 3u, "time 0 fires in the first frame, and time 0.25 does not fire in the frame that ENDS at 0.25");
    rig.step(0.25f);
    CHECK_MSG(rig.emitter().spawnCount == 7u, "it fires in the frame that starts at 0.25");
}

static void testABurstsCyclesAndIntervalAndTheCapsOnThem() {
    Rig rig;
    rig.emitter().bursts = {EmitterBurst{0.2f, 3u, 4u, 0.25f}};   // 0.2, 0.45, 0.7, 0.95
    for (int i = 0; i < 32; ++i) rig.step(1.0f / 64.0f);          // to t = 0.5
    CHECK_MSG(rig.emitter().spawnCount == 6u, "two cycles of three by half a second");
    for (int i = 0; i < 32; ++i) rig.step(1.0f / 64.0f);          // to t = 1.0
    CHECK_MSG(rig.emitter().spawnCount == 12u, "four cycles of three by one second");
    for (int i = 0; i < 64; ++i) rig.step(1.0f / 64.0f);
    CHECK_MSG(rig.emitter().spawnCount == 12u, "and no more: an endless run does not repeat its bursts");

    Rig zeroCycles;
    zeroCycles.emitter().bursts = {EmitterBurst{0.0f, 5u, 0u, 0.1f}};
    zeroCycles.step(0.1f);
    CHECK_MSG(zeroCycles.emitter().spawnCount == 5u, "a cycle count of zero is one cycle");

    Rig noInterval;
    noInterval.emitter().bursts = {EmitterBurst{0.0f, 2u, 3u, 0.0f}};
    noInterval.step(0.1f);
    CHECK_MSG(noInterval.emitter().spawnCount == 6u, "an interval of zero puts every cycle at one instant");

    Rig huge(0.0f, 8192u);
    huge.emitter().bursts = {EmitterBurst{0.0f, 2u, 4000000000u, 0.0f}};
    huge.step(0.1f);
    CHECK_MSG(huge.emitter().spawnCount == 2u * ParticleSystem::kMaxBurstCycles, "a burst's cycles are capped, so a hand-edited file cannot stall a frame");

    Rig notANumber;
    notANumber.emitter().bursts = {EmitterBurst{std::nanf(""), 5u, 1u, 0.1f}, EmitterBurst{0.0f, 1u, 2u, std::nanf("")}};
    notANumber.step(1.0f);
    CHECK_MSG(notANumber.emitter().spawnCount == 1u, "a burst that is not at a time never fires, and a cycle that is not at one does not either");
}

static void testALoopingRunWrapsAndTheBurstsWithIt() {
    for (int style = 0; style < 5; ++style) {
        Rig rig(100.0f);
        auto& emitter = rig.emitter();
        emitter.duration = 0.5f;
        emitter.loop = true;
        emitter.bursts = {EmitterBurst{0.125f, 2u, 1u, 0.1f}};
        bool inRun = true;
        double elapsed = 0.0;
        for (const float dt : splitTime(2.3f, style, 5u)) {
            rig.step(dt);
            elapsed += dt;
            inRun = inRun && emitter.systemTime >= 0.0f && emitter.systemTime < 0.5f && emitter.playState == EmitterPlayState::Playing;
        }
        // Over `elapsed` seconds (a frame or so past 2.3): the rate's particles (the accumulator keeps the fraction, so a whole number
        // within one of rate x time) and the burst of two at 0.125 of every pass of 0.5 seconds that began before the end.
        const uint64_t passes = static_cast<uint64_t>(std::floor((elapsed - 0.125) / 0.5)) + 1u;
        const double fromRate = 100.0 * elapsed;
        const uint64_t spawned = emitter.spawnCount;
        CHECK_MSG(inRun, "style " + std::to_string(style) + ": the run's time stays inside the duration and the emitter keeps playing");
        CHECK_MSG(double(spawned) >= fromRate - 2.0 + 2.0 * double(passes) && double(spawned) <= fromRate + 2.0 + 2.0 * double(passes),
                  "style " + std::to_string(style) + ": the rate and the bursts of every pass, got " + std::to_string(spawned));
    }
    // A frame longer than the run goes round it more than once, and spends each pass.
    Rig rig(100.0f);
    rig.emitter().duration = 0.5f;
    rig.emitter().bursts = {EmitterBurst{0.25f, 3u, 1u, 0.1f}};
    rig.step(2.0f);   // four runs
    CHECK_MSG(rig.emitter().spawnCount == 200u + 12u, "one frame of four runs spends four runs: 200 from the rate and 4 x 3 bursts");
}

static void testANonLoopingRunEndsInsideAFrameAndSpendsOnlyWhatIsInsideIt() {
    Rig rig(100.0f);
    auto& emitter = rig.emitter();
    emitter.duration = 0.5f;
    emitter.loop = false;
    emitter.bursts = {EmitterBurst{0.25f, 5u, 1u, 0.1f}, EmitterBurst{0.75f, 9u, 1u, 0.1f}};
    rig.step(2.0f);
    CHECK_MSG(emitter.spawnCount == 50u + 5u, "half a second of a two-second frame: 50 from the rate, the burst inside it, and not the one after it");
    CHECK_MSG(emitter.playState == EmitterPlayState::Stopped && emitter.systemTime == 0.5f, "and the run is over");
    rig.step(1.0f);
    CHECK_MSG(emitter.spawnCount == 55u, "a finished run emits nothing more");

    // A frame that ends exactly at the end of the run ends it.
    Rig exact(64.0f);
    exact.emitter().duration = 0.5f;
    exact.emitter().loop = false;
    for (int i = 0; i < 31; ++i) exact.step(1.0f / 64.0f);
    CHECK_MSG(exact.emitter().playState == EmitterPlayState::Playing, "31 of 32 frames in, still playing");
    exact.step(1.0f / 64.0f);
    CHECK_MSG(exact.emitter().playState == EmitterPlayState::Stopped && exact.emitter().spawnCount == 32u, "the 32nd frame ends the run, having spent it all");

    // Play starts it again from nothing.
    ParticleSystem::Play(exact.emitter());
    CHECK_MSG(exact.emitter().playState == EmitterPlayState::Playing && exact.emitter().systemTime == 0.0f, "Play after the end is a new run");

    // A duration that is not a duration is no duration.
    for (const float bad : {-1.0f, std::nanf(""), 0.0f}) {
        Rig endless(64.0f);
        endless.emitter().duration = bad;
        endless.emitter().loop = false;
        for (int i = 0; i < 128; ++i) endless.step(1.0f / 64.0f);
        CHECK_MSG(endless.emitter().playState == EmitterPlayState::Playing && endless.emitter().spawnCount == 128u, "a duration of zero, below zero or not a number is for ever");
    }
}

static void testPlayControlStateTransitions() {
    using S = EmitterPlayState;
    struct Row { S from; S afterPlay, afterPause, afterStop; };
    const Row rows[] = {
        {S::Idle, S::Playing, S::Idle, S::Stopped},
        {S::Playing, S::Playing, S::Paused, S::Stopped},
        {S::Paused, S::Playing, S::Paused, S::Stopped},
        {S::Stopped, S::Playing, S::Stopped, S::Stopped},
    };
    for (const Row& row : rows) {
        const std::string name = "from state " + std::to_string(static_cast<int>(row.from));
        ParticleEmitterComponent emitter;
        emitter.playState = row.from; emitter.systemTime = 1.25f; emitter.emitAccumulator = 0.5f;
        ParticleSystem::Play(emitter);
        CHECK_MSG(emitter.playState == row.afterPlay, name + ": Play");
        emitter = ParticleEmitterComponent{}; emitter.playState = row.from;
        ParticleSystem::Pause(emitter);
        CHECK_MSG(emitter.playState == row.afterPause, name + ": Pause");
        emitter = ParticleEmitterComponent{}; emitter.playState = row.from;
        ParticleSystem::Stop(emitter);
        CHECK_MSG(emitter.playState == row.afterStop, name + ": Stop");
    }

    // Play on a run in progress or a paused one does not restart it; on an idle or a finished one it does.
    ParticleEmitterComponent playing;
    playing.playState = S::Playing; playing.systemTime = 1.25f; playing.emitAccumulator = 0.5f;
    ParticleSystem::Play(playing);
    CHECK_MSG(playing.systemTime == 1.25f && playing.emitAccumulator == 0.5f, "Play on a playing emitter leaves its run alone");
    playing.playState = S::Paused;
    ParticleSystem::Play(playing);
    CHECK_MSG(playing.playState == S::Playing && playing.systemTime == 1.25f && playing.emitAccumulator == 0.5f, "Play on a paused emitter resumes the run it was in");
    playing.playState = S::Stopped;
    ParticleSystem::Play(playing);
    CHECK_MSG(playing.systemTime == 0.0f && playing.emitAccumulator == 0.0f, "Play on a stopped emitter begins a new run");

    // A run that is stopped owes nothing: the prewarm Play asked for and no update has played yet is cancelled with the run, not left in the component
    // for whatever resumes it. (No path reads it again before Play has made it afresh, so this is the component's own invariant and not a visible
    // behaviour: the statement sweep found it unobserved.)
    ParticleEmitterComponent prewarmed;
    prewarmed.prewarm = true;
    ParticleSystem::Play(prewarmed);
    CHECK_MSG(prewarmed.prewarmPending, "the control: a prewarming emitter that was started owes its prewarm");
    ParticleSystem::Stop(prewarmed);
    CHECK_MSG(!prewarmed.prewarmPending && prewarmed.playState == S::Stopped, "Stop cancels what the run owed");

    // Clear touches the live particles and nothing else.
    ParticleEmitterComponent cleared;
    cleared.playState = S::Paused; cleared.systemTime = 2.0f; cleared.emitAccumulator = 0.75f; cleared.pendingBurst = 3u; cleared.spawnCount = 40u;
    cleared.particles.resize(4);
    cleared.particles[1].active = true; cleared.particles[3].active = true;
    ParticleSystem::Clear(cleared);
    bool noneAlive = true;
    for (const Particle& particle : cleared.particles) noneAlive = noneAlive && !particle.active;
    CHECK_MSG(noneAlive && cleared.particles.size() == 4u, "Clear kills every live particle and keeps the pool");
    CHECK_MSG(cleared.playState == S::Paused && cleared.systemTime == 2.0f && cleared.emitAccumulator == 0.75f && cleared.pendingBurst == 3u && cleared.spawnCount == 40u,
              "and changes no other state");

    // Burst adds, and saturates.
    ParticleEmitterComponent bursting;
    ParticleSystem::Burst(bursting, 5u);
    ParticleSystem::Burst(bursting, 7u);
    CHECK_MSG(bursting.pendingBurst == 12u, "Burst adds to what is pending");
    ParticleSystem::Burst(bursting, 0xFFFFFFFFu);
    CHECK_MSG(bursting.pendingBurst == 0xFFFFFFFFu, "and saturates instead of wrapping to a small number");
}

static void testPauseFreezesStopLetsTheLiveFinishAndClearKills() {
    Rig rig(64.0f, 4096u, 2.0f);
    for (int i = 0; i < 64; ++i) rig.step(1.0f / 64.0f);
    const size_t liveBefore = rig.live();
    CHECK_MSG(liveBefore > 40u, "the emitter was throwing");

    auto& emitter = rig.emitter();
    ParticleSystem::Pause(emitter);
    std::vector<Particle> frozen = emitter.particles;
    const uint64_t spawned = emitter.spawnCount;
    const float accumulator = emitter.emitAccumulator;
    const float time = emitter.systemTime;
    SimCounts counts;
    rig.registry.ctx().emplace<SimCounts>(counts);
    for (int i = 0; i < 40; ++i) rig.step(1.0f / 64.0f);
    bool same = emitter.particles.size() == frozen.size();
    for (size_t i = 0; same && i < frozen.size(); ++i) {
        same = sameBits(emitter.particles[i].position, frozen[i].position) && sameBits(emitter.particles[i].velocity, frozen[i].velocity) &&
               bitsOf(emitter.particles[i].lifetime) == bitsOf(frozen[i].lifetime) && emitter.particles[i].active == frozen[i].active;
    }
    CHECK_MSG(same, "a paused emitter's pool is exactly where it was: no emission and no motion, not even a life spent");
    CHECK_MSG(emitter.spawnCount == spawned && bitsOf(emitter.emitAccumulator) == bitsOf(accumulator) && bitsOf(emitter.systemTime) == bitsOf(time),
              "and its run did not advance");
    CHECK_MSG(rig.registry.ctx().get<SimCounts>().particlesLive == liveBefore && rig.registry.ctx().get<SimCounts>().particleEmitters == 1u,
              "the live count a paused emitter reports is its frozen pool");

    ParticleSystem::Play(emitter);
    rig.step(1.0f / 64.0f);
    CHECK_MSG(emitter.spawnCount > spawned, "Play resumes it");

    // Stop: nothing new, and what is alive finishes (a lifetime of two seconds).
    ParticleSystem::Stop(emitter);
    const uint64_t atStop = emitter.spawnCount;
    for (int i = 0; i < 64; ++i) rig.step(1.0f / 64.0f);
    CHECK_MSG(emitter.spawnCount == atStop, "a stopped emitter spawns nothing");
    CHECK_MSG(rig.live() > 0u && rig.live() < liveBefore, "and its live particles are dying, not dead");
    for (int i = 0; i < 128; ++i) rig.step(1.0f / 64.0f);
    CHECK_MSG(rig.live() == 0u, "and every one finishes its life");

    // Clear: kills at once, and the emitter goes on emitting.
    ParticleSystem::Play(emitter);
    for (int i = 0; i < 16; ++i) rig.step(1.0f / 64.0f);
    CHECK_MSG(rig.live() > 0u, "playing again");
    ParticleSystem::Clear(emitter);
    CHECK_MSG(rig.live() == 0u, "Clear kills them all at once");
    rig.step(1.0f / 64.0f);
    CHECK_MSG(rig.live() > 0u, "and emission carries on");
}

static void testABurstWaitsForAPauseAndIsSpentByAnIdleOrStoppedEmitter() {
    Rig paused;
    paused.step(1.0f / 64.0f);  // starts it (playOnAwake)
    ParticleSystem::Pause(paused.emitter());
    ParticleSystem::Burst(paused.emitter(), 5u);
    paused.step(0.1f);
    CHECK_MSG(paused.emitter().spawnCount == 0u && paused.emitter().pendingBurst == 5u, "a burst asked for while paused waits");
    ParticleSystem::Play(paused.emitter());
    paused.step(1.0f / 64.0f);
    CHECK_MSG(paused.emitter().spawnCount == 5u && paused.emitter().pendingBurst == 0u, "and is spent by the first update that is not paused");

    Rig idle;
    idle.emitter().playOnAwake = false;
    ParticleSystem::Burst(idle.emitter(), 4u);
    idle.step(1.0f / 64.0f);
    CHECK_MSG(idle.emitter().spawnCount == 4u && idle.emitter().playState == EmitterPlayState::Idle, "an emitter that never plays can still throw a one-shot puff, and stays idle");

    Rig stopped(100.0f);
    stopped.step(0.1f);
    ParticleSystem::Stop(stopped.emitter());
    const uint64_t atStop = stopped.emitter().spawnCount;
    ParticleSystem::Burst(stopped.emitter(), 6u);
    stopped.step(0.1f);
    CHECK_MSG(stopped.emitter().spawnCount == atStop + 6u && stopped.emitter().playState == EmitterPlayState::Stopped, "a stopped emitter throws a burst asked for and nothing of its own");

    Rig small(0.0f, 16u);
    ParticleSystem::Burst(small.emitter(), 100u);
    small.step(0.1f);
    CHECK_MSG(small.emitter().spawnCount == 16u && small.emitter().pendingBurst == 0u, "a burst bigger than the pool throws what fits and is spent, not carried");
}

static void testPlayOnAwakeAndTheFirstUpdate() {
    Rig waits(64.0f);
    waits.emitter().playOnAwake = false;
    for (int i = 0; i < 20; ++i) waits.step(1.0f / 64.0f);
    CHECK_MSG(waits.emitter().spawnCount == 0u && waits.emitter().playState == EmitterPlayState::Idle && waits.emitter().emitAccumulator == 0.0f,
              "an emitter that does not play on awake does nothing until it is played");
    ParticleSystem::Play(waits.emitter());
    waits.step(1.0f / 64.0f);
    CHECK_MSG(waits.emitter().spawnCount == 1u, "Play starts it, and its first update is an ordinary one");

    Rig awake(64.0f);
    CHECK_MSG(awake.emitter().playState == EmitterPlayState::Idle, "a fresh emitter is idle");
    awake.step(1.0f / 64.0f);
    CHECK_MSG(awake.emitter().playState == EmitterPlayState::Playing && awake.emitter().spawnCount == 1u, "and its first update starts it and spends that update's time");

    // Stop before the first update: it does not start on its own afterwards.
    Rig stoppedFirst(64.0f);
    ParticleSystem::Stop(stoppedFirst.emitter());
    for (int i = 0; i < 10; ++i) stoppedFirst.step(1.0f / 64.0f);
    CHECK_MSG(stoppedFirst.emitter().spawnCount == 0u, "an emitter stopped before it started does not start");
}

static void testPrewarmFillsThePoolAtTheStartOfARun() {
    Rig plain(64.0f, 4096u, 1.0f);
    plain.step(1.0f / 64.0f);
    CHECK_MSG(plain.live() == 1u, "without prewarm the first update has made one particle");

    Rig warm(64.0f, 4096u, 1.0f);
    warm.emitter().prewarm = true;
    warm.step(1.0f / 64.0f);
    CHECK_MSG(warm.live() >= 60u && warm.live() <= 68u, "with prewarm the pool is as full as it is a lifetime in (64 a second for one second), got " + std::to_string(warm.live()));
    const size_t afterFirst = warm.live();
    warm.step(1.0f / 64.0f);
    CHECK_MSG(warm.live() >= afterFirst - 2u && warm.live() <= afterFirst + 2u, "and the second update does not warm it again");

    // The same prewarm twice is the same pool, bit for bit.
    Rig again(64.0f, 4096u, 1.0f);
    again.emitter().prewarm = true;
    again.step(1.0f / 64.0f);
    bool same = again.emitter().particles.size() == warm.emitter().particles.size();
    Rig reference(64.0f, 4096u, 1.0f);
    reference.emitter().prewarm = true;
    reference.step(1.0f / 64.0f);
    for (size_t i = 0; same && i < again.emitter().particles.size(); ++i) {
        same = sameBits(again.emitter().particles[i].position, reference.emitter().particles[i].position) &&
               again.emitter().particles[i].active == reference.emitter().particles[i].active;
    }
    CHECK_MSG(same, "a prewarm is deterministic");

    // A lifetime of a hundred seconds is warmed in at most 600 steps and still finishes.
    Rig longLived(64.0f, 8192u, 100.0f);
    longLived.emitter().prewarm = true;
    longLived.step(1.0f / 64.0f);
    CHECK_MSG(longLived.live() >= 4096u, "a long lifetime is warmed over a bounded number of steps and the pool is still full of it");

    // A run that has an end is not warmed; a looping one is; a stopped one is warmed again by Play.
    Rig ends(64.0f, 4096u, 1.0f);
    ends.emitter().prewarm = true;
    ends.emitter().duration = 5.0f;
    ends.emitter().loop = false;
    ends.step(1.0f / 64.0f);
    CHECK_MSG(ends.live() == 1u, "a run that ends is not prewarmed");
    Rig loops(64.0f, 4096u, 1.0f);
    loops.emitter().prewarm = true;
    loops.emitter().duration = 5.0f;
    loops.step(1.0f / 64.0f);
    CHECK_MSG(loops.live() >= 60u, "a looping run is");
    ParticleSystem::Stop(loops.emitter());
    ParticleSystem::Clear(loops.emitter());
    ParticleSystem::Play(loops.emitter());
    loops.step(1.0f / 64.0f);
    CHECK_MSG(loops.live() >= 60u, "and each new run is warmed again");

    // A prewarm does not spend a burst that was asked for: it is the run's past, not a request.
    Rig pending(0.0f, 4096u, 1.0f);
    pending.emitter().prewarm = true;
    ParticleSystem::Burst(pending.emitter(), 9u);
    pending.step(1.0f / 64.0f);
    CHECK_MSG(pending.emitter().pendingBurst == 0u && pending.emitter().spawnCount == 9u, "a pending burst is spent once, by the real update");
}

// A prewarm is the run's own past: `lifetime` seconds of the same step an update takes (rate, bursts, spawns, integration), played at once. So an emitter
// that prewarms and is updated once is, to the bit, an emitter that did not and was updated 120 times of a sixtieth of a second and once more; it is played
// once and not again (a second frame is one more step, not another two seconds), and a lifetime that is not a length of time is not played at all.
static void testAPrewarmIsTheStepsOfTheRunItReplacesAndIsPlayedOnce() {
    const float dt = 1.0f / 60.0f;
    for (const int later : {0, 7}) {
        Rig warm(60.0f, 4096u, 2.0f);
        warm.emitter().prewarm = true;
        for (int i = 0; i < 1 + later; ++i) warm.step(dt);
        Rig stepped(60.0f, 4096u, 2.0f);
        for (int i = 0; i < 121 + later; ++i) stepped.step(dt);

        const ParticleEmitterComponent& a = warm.emitter();
        const ParticleEmitterComponent& b = stepped.emitter();
        const std::string when = " (" + std::to_string(later) + " frames after the first)";
        CHECK_MSG(a.spawnCount == b.spawnCount && a.spawnCount > 100u, "the same particles were thrown" + when);
        CHECK_MSG(bitsOf(a.systemTime) == bitsOf(b.systemTime) && bitsOf(a.emitAccumulator) == bitsOf(b.emitAccumulator), "on the same clock and the same accumulator" + when);
        CHECK_MSG(!a.prewarmPending, "and nothing is owed any more" + when);
        bool same = a.particles.size() == b.particles.size();
        for (size_t i = 0; same && i < a.particles.size(); ++i) {
            const Particle& x = a.particles[i];
            const Particle& y = b.particles[i];
            same = x.active == y.active && sameBits(x.position, y.position) && sameBits(x.velocity, y.velocity) && bitsOf(x.lifetime) == bitsOf(y.lifetime);
        }
        CHECK_MSG(same, "every particle is where, as fast and as old as the stepped run's" + when);
    }

    // A lifetime that is not a length of time warms nothing: the clock after the first frame is that frame and no more.
    for (const float lifetime : {std::nanf(""), std::numeric_limits<float>::infinity(), 0.0f, -3.0f}) {
        Rig odd(60.0f, 64u, lifetime);
        odd.emitter().prewarm = true;
        odd.step(dt);
        CHECK_MSG(bitsOf(odd.emitter().systemTime) == bitsOf(dt), "a lifetime of " + std::to_string(lifetime) + " is not warmed");
    }
}

// What is not a frame is not stepped: no time, time going back and not a number leave the emitter as it was. (An update was already guarded; the
// preview, which the editor calls with ImGui's delta, was written to the same rule.)
static void testAFrameThatIsNotATimeChangesNothing() {
    Rig rig(10.0f, 256u, 1.0f);
    for (int i = 0; i < 20; ++i) rig.step(1.0f / 60.0f);
    ParticleSystem::Burst(rig.emitter(), 3u);   // pending, so that a step that ran would show
    const auto snapshot = [&rig]() {
        const ParticleEmitterComponent& e = rig.emitter();
        std::string text = std::to_string(e.spawnCount) + "," + std::to_string(bitsOf(e.systemTime)) + "," + std::to_string(bitsOf(e.emitAccumulator)) + "," +
                           std::to_string(e.pendingBurst) + "," + std::to_string(static_cast<int>(e.playState)) + ";";
        for (const Particle& p : e.particles) {
            text += std::to_string(p.active) + "," + std::to_string(bitsOf(p.position.x)) + "," + std::to_string(bitsOf(p.position.y)) + "," +
                    std::to_string(bitsOf(p.lifetime)) + ";";
        }
        return text;
    };
    CHECK_MSG(rig.emitter().emitAccumulator != 0.0f && rig.emitter().spawnCount > 0u, "the control: the emitter is mid-run, with a fraction in its accumulator");
    const std::string before = snapshot();
    for (const float bad : {0.0f, -0.5f, std::nanf("")}) {
        rig.step(bad);
        CHECK_MSG(snapshot() == before, "an update of " + std::to_string(bad) + " seconds changes nothing");
        ParticleSystem::Preview(rig.registry, rig.entity, bad);
        CHECK_MSG(snapshot() == before, "and so does a preview of it");
    }
    rig.step(1.0f / 60.0f);
    CHECK_MSG(snapshot() != before, "while a real frame does");
}

static void testTheControlsAndTheBurstsNeverReachTheHash() {
    Rig rig(60.0f);
    rig.registry.emplace<TagComponent>(rig.entity, "E");
    rig.emitter().bursts = {EmitterBurst{0.1f, 5u, 3u, 0.1f}};
    rig.emitter().duration = 0.5f;
    const uint64_t before = StateHash::Compute(rig.registry);
    for (int i = 0; i < 90; ++i) {
        if (i == 10) ParticleSystem::Pause(rig.emitter());
        if (i == 20) ParticleSystem::Play(rig.emitter());
        if (i == 30) ParticleSystem::Burst(rig.emitter(), 4u);
        if (i == 40) ParticleSystem::Clear(rig.emitter());
        if (i == 50) ParticleSystem::Stop(rig.emitter());
        if (i == 60) ParticleSystem::Play(rig.emitter());
        rig.step(1.0f / 60.0f);
    }
    CHECK_MSG(rig.emitter().spawnCount > 0u, "particles were thrown");
    CHECK_MSG(StateHash::Compute(rig.registry) == before, "and the hash did not move");
    CHECK_MSG(RandomService::Find(rig.registry) == nullptr, "no RandomService was made");
}

static void testResetRuntimeLeavesAFreshComponentAndKeepsWhatWasAuthored() {
    Rig rig(64.0f);
    auto& emitter = rig.emitter();
    emitter.shape = EmitterShape::Sphere;
    emitter.bursts = {EmitterBurst{0.1f, 5u, 1u, 0.1f}};
    emitter.seed = 9u;
    for (int i = 0; i < 30; ++i) rig.step(1.0f / 64.0f);
    ParticleSystem::Burst(emitter, 3u);
    ParticleSystem::Pause(emitter);
    // A rate that is a whole number a frame leaves the accumulator at exactly 0 and a started run owes no prewarm, so set both by hand: a reset that
    // forgot either would otherwise be indistinguishable from one that cleared it (the statement sweep found each deletion unnoticed).
    emitter.emitAccumulator = 0.75f;
    emitter.prewarmPending = true;
    ParticleSystem::ResetRuntime(emitter);
    CHECK_MSG(emitter.particles.empty() && emitter.spawnCount == 0u && emitter.emitAccumulator == 0.0f && emitter.playState == EmitterPlayState::Idle &&
                  emitter.systemTime == 0.0f && emitter.pendingBurst == 0u && !emitter.prewarmPending,
              "everything runtime is a fresh component's");
    CHECK_MSG(emitter.shape == EmitterShape::Sphere && emitter.seed == 9u && emitter.bursts.size() == 1u && emitter.emitRate == 64.0f, "and everything authored is kept");

    // The same emitter reset and run again is the run it was the first time, particle for particle.
    Rig first(64.0f);
    first.emitter().seed = 9u;
    for (int i = 0; i < 30; ++i) first.step(1.0f / 64.0f);
    Rig second(64.0f);
    second.emitter().seed = 9u;
    for (int i = 0; i < 17; ++i) second.step(1.0f / 64.0f);
    ParticleSystem::ResetRuntime(second.emitter());
    for (int i = 0; i < 30; ++i) second.step(1.0f / 64.0f);
    bool same = first.emitter().spawnCount == second.emitter().spawnCount && first.emitter().particles.size() == second.emitter().particles.size();
    for (size_t i = 0; same && i < first.emitter().particles.size(); ++i) {
        same = sameBits(first.emitter().particles[i].position, second.emitter().particles[i].position) &&
               sameBits(first.emitter().particles[i].velocity, second.emitter().particles[i].velocity);
    }
    CHECK_MSG(same, "a reset emitter runs the run a fresh one does");
}

static void testThePreviewIsAnUpdateThatDoesNotStartAnIdleEmitter() {
    // An idle emitter is not started by it, and nothing else in the registry is touched.
    Rig rig(64.0f);
    const entt::entity other = rig.registry.create();
    rig.registry.emplace<TransformComponent>(other);
    rig.registry.emplace<ParticleEmitterComponent>(other).emitRate = 64.0f;
    for (int i = 0; i < 10; ++i) ParticleSystem::Preview(rig.registry, rig.entity, 1.0f / 64.0f);
    CHECK_MSG(rig.emitter().spawnCount == 0u && rig.emitter().playState == EmitterPlayState::Idle, "a preview does not start an idle emitter");

    // Started by Play, a previewed emitter runs exactly as an updated one does, bit for bit, and the other emitter does not move.
    ParticleSystem::Play(rig.emitter());
    Rig reference(64.0f);
    ParticleSystem::Play(reference.emitter());
    for (int i = 0; i < 40; ++i) {
        ParticleSystem::Preview(rig.registry, rig.entity, 1.0f / 64.0f);
        reference.step(1.0f / 64.0f);
    }
    bool same = rig.emitter().spawnCount == reference.emitter().spawnCount && rig.emitter().particles.size() == reference.emitter().particles.size();
    for (size_t i = 0; same && i < rig.emitter().particles.size(); ++i) {
        const Particle& a = rig.emitter().particles[i];
        const Particle& b = reference.emitter().particles[i];
        same = a.active == b.active && sameBits(a.position, b.position) && sameBits(a.velocity, b.velocity) && sameBits(glm::vec3(a.color), glm::vec3(b.color)) &&
               bitsOf(a.lifetime) == bitsOf(b.lifetime);
    }
    CHECK_MSG(same && rig.emitter().spawnCount == 40u, "a previewed emitter is the emitter an update makes");
    CHECK_MSG(rig.registry.get<ParticleEmitterComponent>(other).spawnCount == 0u && rig.registry.get<ParticleEmitterComponent>(other).particles.empty(),
              "and a preview of one emitter touches no other");

    // A burst asked for is spent by a preview of an idle emitter; entities without an emitter or a transform are no-ops.
    ParticleSystem::Burst(rig.registry.get<ParticleEmitterComponent>(other), 3u);
    ParticleSystem::Preview(rig.registry, other, 1.0f / 64.0f);
    CHECK_MSG(rig.registry.get<ParticleEmitterComponent>(other).spawnCount == 3u, "a preview spends a burst");
    const entt::entity bare = rig.registry.create();
    ParticleSystem::Preview(rig.registry, bare, 0.1f);
    rig.registry.emplace<ParticleEmitterComponent>(bare);
    ParticleSystem::Preview(rig.registry, bare, 0.1f);
    CHECK_MSG(rig.registry.get<ParticleEmitterComponent>(bare).spawnCount == 0u, "an entity with no transform is not previewed");
    ParticleSystem::Preview(rig.registry, rig.entity, std::nanf(""));
    ParticleSystem::Preview(rig.registry, rig.entity, -1.0f);
    CHECK_MSG(rig.emitter().spawnCount == 40u, "and a delta that is not positive does nothing");
}

// ---- the review pass of step 1 to 5 ---------------------------------------------------------------------------------------------------

// A prewarm plays `particleLifetime` seconds in at most 600 steps, and every step walks the whole pool: with the pool a scene may ask for (a million slots)
// and a lifetime that is no longer held to 0.1..10 by the inspector, that was six hundred full walks (about three seconds of a frozen editor on Play) and, for
// a lifetime of 1e30, steps of 1.6e27 seconds that threw every particle to infinity. The span is capped at ten minutes and the steps at a work budget, and for
// every pool and lifetime an effect really uses the plan is the one it always was.
static void testAPrewarmIsBoundedInSpanAndInWork() {
    // What an ordinary effect gets is what it always got, to the bit.
    const ParticleSystem::PrewarmPlan ordinary = ParticleSystem::PlanPrewarm(2.0f, 4096u);
    CHECK_MSG(ordinary.steps == 120 && bitsOf(ordinary.stepTime) == bitsOf(2.0f / 120.0f), "two seconds in a pool of 4096 is 120 steps of a sixtieth");
    const ParticleSystem::PrewarmPlan longer = ParticleSystem::PlanPrewarm(100.0f, 8192u);
    CHECK_MSG(longer.steps == 600 && bitsOf(longer.stepTime) == bitsOf(100.0f / 600.0f), "a hundred seconds is 600 steps, the cap the card names");
    const ParticleSystem::PrewarmPlan edge = ParticleSystem::PlanPrewarm(600.0f, 256u);
    CHECK_MSG(edge.steps == 600 && bitsOf(edge.stepTime) == bitsOf(1.0f), "ten minutes is the longest lifetime that is played whole");
    const ParticleSystem::PrewarmPlan biggest = ParticleSystem::PlanPrewarm(1.0f, static_cast<size_t>(ParticleSystem::kMaxPrewarmWork / 60u));
    CHECK_MSG(biggest.steps == 60 && bitsOf(biggest.stepTime) == bitsOf(1.0f / 60.0f), "and a pool whose 60 steps are exactly the budget loses none of them");

    // A lifetime past ten minutes plays ten minutes, so a step is never longer than a second and a position stays a number.
    for (const float lifetime : {601.0f, 1.0e6f, 1.0e30f, std::numeric_limits<float>::max()}) {
        const ParticleSystem::PrewarmPlan plan = ParticleSystem::PlanPrewarm(lifetime, 256u);
        CHECK_MSG(plan.steps == 600 && bitsOf(plan.stepTime) == bitsOf(1.0f), "a lifetime of " + std::to_string(lifetime) + " is played as ten minutes in 600 steps of a second");
    }

    // The work is bounded for every pool and lifetime: at least one step, and the steps times the pool's slots within the budget (or the one step, if the pool alone is
    // over it).
    int unbounded = 0;
    for (const size_t capacity : {size_t{1}, size_t{1000}, size_t{55924}, size_t{55925}, size_t{100000}, size_t{559240}, size_t{1} << 20}) {
        for (const float lifetime : {0.01f, 0.5f, 2.0f, 10.0f, 100.0f, 1.0e30f}) {
            const ParticleSystem::PrewarmPlan plan = ParticleSystem::PlanPrewarm(lifetime, capacity);
            const uint64_t work = uint64_t(plan.steps) * capacity;
            if (plan.steps < 1 || work > std::max<uint64_t>(ParticleSystem::kMaxPrewarmWork, capacity)) ++unbounded;
        }
    }
    CHECK_MSG(unbounded == 0, "no pool and lifetime is played for more than the work budget (" + std::to_string(unbounded) + " were)");
    const ParticleSystem::PrewarmPlan huge = ParticleSystem::PlanPrewarm(2.0f, size_t{1} << 20);
    CHECK_MSG(huge.steps == 32 && bitsOf(huge.stepTime) == bitsOf(2.0f / 32.0f), "a million slots is 32 coarse steps, not 120 fine ones");

    // A pool that alone is past the budget (a caller of the function: the system's own pool is held to 2^20 slots) still gets its one step, and a pool of no
    // slots is a pool of one.
    CHECK_MSG(ParticleSystem::PlanPrewarm(2.0f, size_t{1} << 26).steps == 1 && ParticleSystem::PlanPrewarm(2.0f, 0u).steps == 120,
              "a pool past the budget is one step, an empty one is as a pool of one slot");

    // A lifetime that is not a length of time has nothing to play.
    for (const float lifetime : {std::nanf(""), std::numeric_limits<float>::infinity(), 0.0f, -3.0f}) {
        CHECK_MSG(ParticleSystem::PlanPrewarm(lifetime, 256u).steps == 0, "a lifetime of " + std::to_string(lifetime) + " plays nothing");
    }

    // Through the system: an emitter that lives for ever and is prewarmed has a pool of numbers, where the steps of 1.6e27 seconds had made them infinite.
    Rig forever(64.0f, 256u, 1.0e30f);
    forever.emitter().prewarm = true;
    forever.step(1.0f / 64.0f);
    bool finite = forever.live() > 0u;
    for (const Particle& particle : forever.emitter().particles) {
        if (!particle.active) continue;
        finite = finite && std::isfinite(particle.position.x) && std::isfinite(particle.position.y) && std::isfinite(particle.position.z) &&
                 std::isfinite(particle.velocity.y);
    }
    CHECK_MSG(finite && forever.live() == 256u, "a prewarm of a lifetime that never ends fills the pool with particles that are somewhere");
}

// The inspector's tooltip for Max Particles said a spawn with no free slot recycles the oldest. It does not: the spawn is not made, and does not count.
static void testASpawnWithNoFreeSlotIsDroppedAndTheOldestIsNotRecycled() {
    Rig rig(100.0f, 10u, 1000.0f);
    for (int i = 0; i < 120; ++i) rig.step(1.0f / 60.0f);   // two seconds: far more than ten spawns
    CHECK_MSG(rig.live() == 10u && rig.emitter().spawnCount == 10u, "the pool is full and the spawns that found no slot were not counted");
    const Particle first = rig.emitter().particles[0];
    const float firstLifetime = first.lifetime;
    ParticleSystem::Burst(rig.emitter(), 50u);
    rig.step(1.0f / 60.0f);
    CHECK_MSG(rig.emitter().spawnCount == 10u && rig.live() == 10u, "a burst of fifty into a full pool adds nothing");
    CHECK_MSG(rig.emitter().particles[0].lifetime < firstLifetime && rig.emitter().particles[0].lifetime > 900.0f,
              "and the oldest particle is still the one that was born first, one frame older (not replaced by a new one)");
}

// An update skips a switched-off emitter (it neither emits nor moves what it has, and RenderSystem draws none of it); the Edit-mode preview is the same
// update for one emitter and is skipped the same way, whether the entity or an ancestor carries the tag, and picks up where it was when it is switched back on.
static void testAPreviewOfASwitchedOffEmitterIsNothing() {
    Rig rig(64.0f);
    ParticleSystem::Play(rig.emitter());
    for (int i = 0; i < 10; ++i) ParticleSystem::Preview(rig.registry, rig.entity, 1.0f / 64.0f);
    CHECK_MSG(rig.emitter().spawnCount == 10u, "the premise: a preview of an emitter that is on spawns");
    const ParticleEmitterComponent before = rig.emitter();

    CHECK(Activation::SetActive(rig.registry, rig.entity, false));
    for (int i = 0; i < 10; ++i) ParticleSystem::Preview(rig.registry, rig.entity, 1.0f / 64.0f);
    const ParticleEmitterComponent& off = rig.emitter();
    bool same = off.spawnCount == before.spawnCount && bitsOf(off.systemTime) == bitsOf(before.systemTime) && bitsOf(off.emitAccumulator) == bitsOf(before.emitAccumulator) &&
                off.particles.size() == before.particles.size();
    for (size_t i = 0; same && i < off.particles.size(); ++i) {
        same = off.particles[i].active == before.particles[i].active && sameBits(off.particles[i].position, before.particles[i].position) &&
               bitsOf(off.particles[i].lifetime) == bitsOf(before.particles[i].lifetime);
    }
    CHECK_MSG(same, "a switched-off emitter is not previewed: no spawn, no clock, no motion");

    CHECK(Activation::SetActive(rig.registry, rig.entity, true));
    ParticleSystem::Preview(rig.registry, rig.entity, 1.0f / 64.0f);
    CHECK_MSG(rig.emitter().spawnCount == 11u, "and switched back on it carries on from where it stopped");

    // An ancestor's tag is the entity's.
    Rig under(64.0f);
    const entt::entity parent = under.registry.create();
    under.registry.emplace<TransformComponent>(parent);
    under.registry.emplace<HierarchyComponent>(under.entity, parent);
    ParticleSystem::Play(under.emitter());
    CHECK(Activation::SetActive(under.registry, parent, false));
    for (int i = 0; i < 10; ++i) ParticleSystem::Preview(under.registry, under.entity, 1.0f / 64.0f);
    CHECK_MSG(under.emitter().spawnCount == 0u, "an emitter under a switched-off parent is not previewed either");
}

static void runTests() {
    testABurstIsSpentExactlyOnceHoweverTheFramesFall();
    testABurstsCyclesAndIntervalAndTheCapsOnThem();
    testALoopingRunWrapsAndTheBurstsWithIt();
    testANonLoopingRunEndsInsideAFrameAndSpendsOnlyWhatIsInsideIt();
    testPlayControlStateTransitions();
    testPauseFreezesStopLetsTheLiveFinishAndClearKills();
    testABurstWaitsForAPauseAndIsSpentByAnIdleOrStoppedEmitter();
    testPlayOnAwakeAndTheFirstUpdate();
    testPrewarmFillsThePoolAtTheStartOfARun();
    testTheControlsAndTheBurstsNeverReachTheHash();
    testAPrewarmIsTheStepsOfTheRunItReplacesAndIsPlayedOnce();
    testAFrameThatIsNotATimeChangesNothing();
    testResetRuntimeLeavesAFreshComponentAndKeepsWhatWasAuthored();
    testThePreviewIsAnUpdateThatDoesNotStartAnIdleEmitter();
    testEveryShapeMakesWhatItsDrawsSay();
    testEveryShapesSamplesAreInsideItsVolume();
    testTheShellIsTheBoundary();
    testDirections();
    testTheEmittersOrientationTurnsItsShapeAndDirection();
    testASpawnIsAPureFunctionOfItsInputs();
    testTheAccumulatorSurvivesWhatWasUndefined();
    testTheParticlesThatFitAreWhatTheBufferHasRoomFor();
    testTheRefusedParticlesAreCountedInBothCounters();
    testAParentedEmitterIsBornAtItsWorldPosition();
    testTheOriginIsTheChainAsItIsNowNotLastFramesResolve();
    testARotatedAndScaledParentPlacesTheOriginThroughTheWholeChain();
    testAnUnparentedEmitterIsBornWhereItsTransformIsToTheBit();
    testCurrentWorldMatrixAtItsEdges();
    testAPrewarmIsBoundedInSpanAndInWork();
    testASpawnWithNoFreeSlotIsDroppedAndTheOldestIsNotRecycled();
    testAPreviewOfASwitchedOffEmitterIsNothing();
    testABillboardFacesTheCameraAndIsSizedByTheParticle();
    testTheBlendAndTheUnlitSwitchGoIntoTheKey();
    testTheSampleSparkIsATexturedAdditiveEffectThatEndsItself();
    testAnAtlasAsksForItsCellsAndOneGridIsAskedOnce();
    testOnlyWhatIsDrawnTakesASlot();
    testCellsPastTheTableDropToTheIdentityAndAreCounted();
    testTheFrameFollowsTheAge();
}

TEST_MAIN("test_emitters", 474)

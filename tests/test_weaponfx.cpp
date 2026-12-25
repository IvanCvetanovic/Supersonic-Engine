// THE WEAPON EFFECTS KIT (HP9): the beam (core/Beam.hpp), the effects world (core/EffectsWorld.hpp), the glue from a hit to the surface table (core/WeaponEffects.hpp) and the sample assets.
//
// Everything here is CPU: the geometry, what is gathered for the particle pass, the codec, the lifetimes and the isolation of the effects from the state hash. That the beam reaches the screen
// is test_gpupass's.

#include "TestHarness.hpp"

#include "core/Beam.hpp"
#include "core/Effects.hpp"
#include "core/EffectsWorld.hpp"
#include "core/SceneManager.hpp"
#include "core/StateHash.hpp"
#include "core/Components.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/RenderSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "renderer/Frustum.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

bool nearVec(const glm::vec3& a, const glm::vec3& b, float eps = 1e-5f) {
    return test::nearly(a.x, b.x, eps) && test::nearly(a.y, b.y, eps) && test::nearly(a.z, b.z, eps);
}

std::string show(const glm::vec3& v) { return "(" + std::to_string(v.x) + ", " + std::to_string(v.y) + ", " + std::to_string(v.z) + ")"; }

glm::vec3 apply(const glm::mat4& m, const glm::vec3& local) { return glm::vec3(m * glm::vec4(local, 1.0f)); }

// A camera five metres up the +Z axis looking down -Z.
Frustum perspectiveView() {
    const glm::mat4 view = glm::lookAt(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    return Frustum::FromMatrix(glm::perspectiveRH_ZO(1.0f, 1.0f, 0.1f, 100.0f) * view);
}

// --- the geometry ------------------------------------------------------------------------------------------------------------------------

void testTheBeamQuadRunsFromTailToHead() {
    const glm::vec3 tail(1.0f, 0.0f, 0.0f);
    const glm::vec3 head(5.0f, 0.0f, 0.0f);
    const std::optional<glm::mat4> model = Beams::Model(tail, head, 0.5f, glm::vec3(0.0f, 0.0f, 3.0f));
    CHECK(model.has_value());
    if (!model) return;
    // The unit quad's left edge is at the tail and its right edge at the head (u runs tail to head), and its top is half a width above the axis.
    CHECK_MSG(nearVec(apply(*model, {-0.5f, 0.0f, 0.0f}), tail), show(apply(*model, {-0.5f, 0.0f, 0.0f})));
    CHECK_MSG(nearVec(apply(*model, {0.5f, 0.0f, 0.0f}), head), show(apply(*model, {0.5f, 0.0f, 0.0f})));
    CHECK_MSG(nearVec(apply(*model, {0.0f, 0.5f, 0.0f}), glm::vec3(3.0f, 0.25f, 0.0f)), show(apply(*model, {0.0f, 0.5f, 0.0f})));
    CHECK_MSG(nearVec(apply(*model, {0.0f, -0.5f, 0.0f}), glm::vec3(3.0f, -0.25f, 0.0f)), show(apply(*model, {0.0f, -0.5f, 0.0f})));
    // Its front (+z) is toward the eye, so the quad's winding is the particle quad's.
    CHECK(glm::dot(glm::vec3((*model)[2]), glm::vec3(0.0f, 0.0f, 1.0f)) > 0.0f);
    // The control: the two points swapped put the other end at u = 0.
    const std::optional<glm::mat4> swapped = Beams::Model(head, tail, 0.5f, glm::vec3(0.0f, 0.0f, 3.0f));
    CHECK(swapped && nearVec(apply(*swapped, {-0.5f, 0.0f, 0.0f}), head));
}

void testTheBeamQuadIsAcrossTheEyeAtAnyAngle() {
    const glm::vec3 tail(-1.0f, 2.0f, -3.0f);
    const glm::vec3 head(4.0f, -1.0f, -9.0f);
    const glm::vec3 eye(0.5f, 4.0f, 2.0f);
    const std::optional<glm::mat4> model = Beams::Model(tail, head, 0.2f, eye);
    CHECK(model.has_value());
    if (!model) return;
    const glm::vec3 axis = glm::normalize(head - tail);
    const glm::vec3 across = glm::vec3((*model)[1]);
    CHECK_MSG(std::fabs(glm::dot(glm::normalize(across), axis)) < 1e-5f, "across the beam");
    CHECK_MSG(std::fabs(glm::dot(glm::normalize(across), glm::normalize(eye))) < 1e-5f, "and across the eye");
    CHECK_MSG(test::nearly(glm::length(across), 0.2f, 1e-5f), "as wide as asked");
    CHECK(nearVec(apply(*model, {-0.5f, 0.0f, 0.0f}), tail) && nearVec(apply(*model, {0.5f, 0.0f, 0.0f}), head));
}

void testADegenerateBeamIsSkippedOrFinite() {
    const glm::vec3 a(0.0f);
    const glm::vec3 b(0.0f, 0.0f, -4.0f);
    const glm::vec3 eye(0.0f, 0.0f, 1.0f);
    CHECK(!Beams::Model(a, a, 0.1f, eye));                       // no length
    CHECK(!Beams::Model(a, b, 0.0f, eye));                       // no width
    CHECK(!Beams::Model(a, b, -1.0f, eye));
    CHECK(!Beams::Model(a, b, kNaN, eye));
    CHECK(!Beams::Model(a, glm::vec3(kNaN), 0.1f, eye));
    CHECK(!Beams::Model(glm::vec3(std::numeric_limits<float>::infinity()), b, 0.1f, eye));
    // Seen end-on, or with no eye at all, the quad still has a width in some direction across the beam and nothing is a NaN.
    for (const glm::vec3& view : {glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f), glm::vec3(kNaN)}) {
        const std::optional<glm::mat4> model = Beams::Model(a, b, 0.1f, view);
        CHECK(model.has_value());
        if (!model) continue;
        bool finite = true;
        for (int c = 0; c < 4; ++c) {
            for (int r = 0; r < 4; ++r) finite = finite && std::isfinite((*model)[c][r]);
        }
        CHECK(finite);
        CHECK(test::nearly(glm::length(glm::vec3((*model)[1])), 0.1f, 1e-5f));
    }
    // A vertical beam seen along its own axis: the fallback must not be the beam's own direction.
    const std::optional<glm::mat4> up = Beams::Model(a, glm::vec3(0.0f, 2.0f, 0.0f), 0.1f, glm::vec3(0.0f, 1.0f, 0.0f));
    CHECK(up && test::nearly(glm::dot(glm::vec3((*up)[1]), glm::vec3(0.0f, 1.0f, 0.0f)), 0.0f, 1e-5f));
}

void testTheEyeIsTheCameraOfAPerspectiveViewAndTheViewDirectionOfAnOrthographicOne() {
    const glm::vec3 camera(0.0f, 0.0f, 5.0f);
    const glm::mat4 view = glm::lookAtRH(camera, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    const Frustum perspective = Frustum::FromMatrix(glm::perspectiveRH_ZO(1.0f, 1.0f, 0.1f, 100.0f) * view);
    const Frustum ortho = Frustum::FromMatrix(glm::orthoRH_ZO(-4.0f, 4.0f, -3.0f, 3.0f, 0.1f, 100.0f) * view);
    CHECK(!perspective.IsOrthographic());
    CHECK(ortho.IsOrthographic());
    const glm::vec3 point(3.0f, -1.0f, 0.0f);
    CHECK(nearVec(Beams::ToEye(perspective, camera, point), camera - point));
    CHECK(nearVec(Beams::ToEye(ortho, camera, point), glm::vec3(0.0f, 0.0f, 1.0f)));
}

void testATracerTravelsFromItsStartToItsEnd() {
    const glm::vec3 from(0.0f);
    const glm::vec3 to(10.0f, 0.0f, 0.0f);
    // At 20 m/s with a 2 m tail: at 0.25 s the head is at 5 and the tail at 3.
    const std::optional<Beams::Segment> mid = Beams::TracerSegment(from, to, 20.0f, 2.0f, 0.25f);
    CHECK(mid && nearVec(mid->head, {5.0f, 0.0f, 0.0f}) && nearVec(mid->tail, {3.0f, 0.0f, 0.0f}));
    // The control: twice the speed is twice as far.
    const std::optional<Beams::Segment> fast = Beams::TracerSegment(from, to, 40.0f, 2.0f, 0.25f);
    CHECK(fast && nearVec(fast->head, {10.0f, 0.0f, 0.0f}) && nearVec(fast->tail, {8.0f, 0.0f, 0.0f}));
    // Near the start the tail is at the start; the head stops at the end while the tail catches it up; then it is gone.
    const std::optional<Beams::Segment> young = Beams::TracerSegment(from, to, 20.0f, 2.0f, 0.05f);
    CHECK(young && nearVec(young->head, {1.0f, 0.0f, 0.0f}) && nearVec(young->tail, from));
    const std::optional<Beams::Segment> landed = Beams::TracerSegment(from, to, 20.0f, 2.0f, 0.55f);
    CHECK(landed && nearVec(landed->head, to) && nearVec(landed->tail, {9.0f, 0.0f, 0.0f}));
    CHECK(!Beams::TracerSegment(from, to, 20.0f, 2.0f, 0.6f));
    // No length asked: the whole path, then it catches up over the same time.
    const std::optional<Beams::Segment> whole = Beams::TracerSegment(from, to, 10.0f, 0.0f, 1.0f);
    CHECK(whole && nearVec(whole->head, to) && nearVec(whole->tail, from));
    CHECK(!Beams::TracerSegment(from, to, 10.0f, 0.0f, 2.0f));
    // What would never end is not made.
    CHECK(!Beams::TracerSegment(from, to, 0.0f, 2.0f, 0.1f));
    CHECK(!Beams::TracerSegment(from, to, -5.0f, 2.0f, 0.1f));
    CHECK(!Beams::TracerSegment(from, to, kNaN, 2.0f, 0.1f));
    CHECK(!Beams::TracerSegment(from, from, 10.0f, 2.0f, 0.1f));
    CHECK(!Beams::TracerSegment(from, to, 10.0f, kNaN, 0.1f));
}

void testAProjectileTrailEndsAtTheProjectileAndNeverReachesBehindWhereItWasFired() {
    const glm::vec3 at(6.0f, 1.0f, 0.0f);
    const glm::vec3 velocity(30.0f, 0.0f, 0.0f);
    const Beams::Segment longFlight = Beams::ProjectileTrail(at, velocity, 2.0f, 0.5f);
    CHECK(nearVec(longFlight.head, at) && nearVec(longFlight.tail, {4.0f, 1.0f, 0.0f}));
    // One tick after firing it has flown half a metre, so the tail is that far and no further.
    const Beams::Segment young = Beams::ProjectileTrail(at, velocity, 2.0f, 1.0f / 60.0f);
    CHECK(nearVec(young.tail, {5.5f, 1.0f, 0.0f}));
    // At rest, not yet moved, or with a bad velocity, there is nothing to draw (tail == head).
    CHECK(nearVec(Beams::ProjectileTrail(at, glm::vec3(0.0f), 2.0f, 1.0f).tail, at));
    CHECK(nearVec(Beams::ProjectileTrail(at, velocity, 2.0f, 0.0f).tail, at));
    CHECK(nearVec(Beams::ProjectileTrail(at, glm::vec3(kNaN), 2.0f, 1.0f).tail, at));
}

// --- the component on an entity ----------------------------------------------------------------------------------------------------------

entt::entity addBeam(entt::registry& registry, const glm::vec3& position, const glm::vec3& start, const glm::vec3& end) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    BeamComponent& beam = registry.emplace<BeamComponent>(entity);
    beam.start = start;
    beam.end = end;
    beam.width = 0.1f;
    return entity;
}

void testABeamIsReadInItsEntitysSpace() {
    entt::registry registry;
    const entt::entity entity = addBeam(registry, {1.0f, 2.0f, 3.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -4.0f});
    std::optional<Beams::Segment> segment = Beams::SegmentOf(registry, entity);
    CHECK(segment && nearVec(segment->tail, {1.0f, 2.0f, 3.0f}) && nearVec(segment->head, {1.0f, 2.0f, -1.0f}));
    // Turned a quarter turn about +y, its -z end is now toward -x.
    registry.get<TransformComponent>(entity).rotation = {0.0f, glm::half_pi<float>(), 0.0f};
    segment = Beams::SegmentOf(registry, entity);
    CHECK_MSG(segment && nearVec(segment->head, {-3.0f, 2.0f, 3.0f}, 1e-4f), segment ? show(segment->head) : "none");
    // A projectile with a trail is drawn behind it whatever start and end say.
    BeamComponent& beam = registry.get<BeamComponent>(entity);
    beam.trail = 2.0f;
    ProjectileComponent& projectile = registry.emplace<ProjectileComponent>(entity);
    projectile.velocity = {60.0f, 0.0f, 0.0f};
    projectile.ticksAlive = 60;
    segment = Beams::SegmentOf(registry, entity);
    CHECK_MSG(segment && nearVec(segment->head, {1.0f, 2.0f, 3.0f}) && nearVec(segment->tail, {-1.0f, 2.0f, 3.0f}), segment ? show(segment->tail) : "none");
    // The control: with no trail asked, the authored ends stand even on a projectile.
    beam.trail = 0.0f;
    segment = Beams::SegmentOf(registry, entity);
    CHECK(segment && !nearVec(segment->tail, {-1.0f, 2.0f, 3.0f}));
    // And with no transform there is nowhere to draw.
    registry.remove<TransformComponent>(entity);
    CHECK(!Beams::SegmentOf(registry, entity));
}

void testTheBeamIsGatheredWithTheParticlePass() {
    entt::registry registry;
    const glm::vec3 camera(0.0f, 0.0f, 5.0f);
    const glm::mat4 view = glm::lookAtRH(camera, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    const Frustum frustum = Frustum::FromMatrix(glm::perspectiveRH_ZO(1.0f, 1.0f, 0.1f, 100.0f) * view);

    std::vector<RenderSystem::ParticleDraw> draws;
    std::vector<glm::mat4> models;
    RenderSystem::GatherEffectDraws(registry, frustum, camera, draws, models);
    CHECK(draws.empty() && models.empty());

    const entt::entity beam = addBeam(registry, {0.0f, 0.0f, -2.0f}, {-1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    registry.get<BeamComponent>(beam).color = {4.0f, 2.0f, 1.0f, 0.5f};
    registry.get<BeamComponent>(beam).textureID = 7;
    registry.get<BeamComponent>(beam).quadMeshID = 3;
    RenderSystem::GatherEffectDraws(registry, frustum, camera, draws, models);
    CHECK_EQ(draws.size(), size_t{1});
    CHECK_EQ(models.size(), size_t{1});
    if (draws.size() != 1 || models.size() != 1) return;
    const RenderSystem::ParticleDraw& draw = draws[0];
    CHECK_EQ(draw.model, 0);
    CHECK(draw.color == glm::vec4(4.0f, 2.0f, 1.0f, 0.5f));
    CHECK(draw.key.textured && draw.key.textureID == 7 && draw.key.meshID == 3 && draw.key.unlit);
    CHECK(draw.key.blend == BlendEquation::Add);
    CHECK_MSG(test::nearly(draw.viewDepth, 7.0f, 1e-4f), std::to_string(draw.viewDepth));
    CHECK(nearVec(apply(models[0], {-0.5f, 0.0f, 0.0f}), {-1.0f, 0.0f, -2.0f}) && nearVec(apply(models[0], {0.5f, 0.0f, 0.0f}), {1.0f, 0.0f, -2.0f}));

    // A particle and a switched-off beam: the particle's draw is exactly what GatherParticleDraws makes, and the beam is not there.
    const entt::entity emitter = registry.create();
    registry.emplace<TransformComponent>(emitter);
    ParticleEmitterComponent& e = registry.emplace<ParticleEmitterComponent>(emitter);
    Particle particle;
    particle.position = {0.0f, 1.0f, 0.0f};
    particle.lifetime = 1.0f;
    particle.maxLifetime = 1.0f;
    particle.active = true;
    e.particles.push_back(particle);
    registry.emplace<InactiveComponent>(beam);
    RenderSystem::GatherEffectDraws(registry, frustum, camera, draws, models);
    std::vector<RenderSystem::ParticleDraw> alone;
    RenderSystem::GatherParticleDraws(registry, camera, frustum.ViewDirection(), alone);
    CHECK_EQ(draws.size(), size_t{1});
    CHECK_EQ(alone.size(), size_t{1});
    CHECK(models.empty());
    CHECK(!draws.empty() && !alone.empty() && draws[0].model == -1 && draws[0].position == alone[0].position && draws[0].viewDepth == alone[0].viewDepth);
    registry.remove<InactiveComponent>(beam);
    RenderSystem::GatherEffectDraws(registry, frustum, camera, draws, models);
    CHECK_EQ(draws.size(), size_t{2});   // the control: the same beam on again is gathered
    CHECK(draws.size() == 2 && draws[1].gathered == 1);
}

void testTheBeamIsWrittenToASceneAndReadBack() {
    entt::registry registry;
    const entt::entity entity = addBeam(registry, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, -6.0f});
    registry.emplace<TagComponent>(entity, TagComponent{"Laser"});
    BeamComponent& beam = registry.get<BeamComponent>(entity);
    beam.color = {3.0f, 0.25f, 0.125f, 0.5f};
    beam.width = 0.25f;
    beam.texturePath = "assets/textures/weapons/beam.png";
    beam.blend = MaterialComponent::BlendMode::Premultiplied;
    beam.unlit = false;
    beam.trail = 1.5f;
    beam.textureID = 9;   // resolved by the renderer: not scene data

    const std::string text = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(text.find("\"Beam\"") != std::string::npos, text);
    entt::registry back;
    CHECK(SceneSerializer::DeserializeFromString(back, text).ok);
    CHECK_EQ(back.view<BeamComponent>().size(), size_t{1});
    for (auto [e, read] : back.view<BeamComponent>().each()) {
        CHECK(read.start == beam.start && read.end == beam.end && read.color == beam.color);
        CHECK(read.width == 0.25f && read.trail == 1.5f && read.unlit == false);
        CHECK(read.texturePath == beam.texturePath && read.blend == MaterialComponent::BlendMode::Premultiplied);
        CHECK_EQ(read.textureID, uint32_t{0});
    }

    // What the defaults leave unwritten is read back as the defaults, and an entity with no beam has no key.
    entt::registry plain;
    const entt::entity bare = addBeam(plain, {}, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
    plain.get<BeamComponent>(bare).width = BeamComponent{}.width;
    plain.emplace<TagComponent>(bare, TagComponent{"Bare"});
    const std::string short_ = SceneSerializer::SerializeToString(plain);
    CHECK_MSG(short_.find("Trail") == std::string::npos && short_.find("\"Unlit\"") == std::string::npos, short_);
    entt::registry again;
    CHECK(SceneSerializer::DeserializeFromString(again, short_).ok);
    for (auto [e, read] : again.view<BeamComponent>().each()) {
        CHECK(read.unlit && read.blend == MaterialComponent::BlendMode::Additive && read.trail == 0.0f && read.texturePath.empty());
    }
    entt::registry none;
    const entt::entity empty = none.create();
    none.emplace<TransformComponent>(empty);
    none.emplace<TagComponent>(empty, TagComponent{"Nothing"});
    CHECK(SceneSerializer::SerializeToString(none).find("Beam") == std::string::npos);
}

// ---- the effects world (HP9, step 3) ----------------------------------------------------------------------------------------------

// A prefab written into a folder of this process's own: a root with a burst of `count` particles and a Lifetime of `lifetime` seconds (none when below zero).
std::string writeEffectPrefab(const std::string& stem, float lifetime, uint32_t count = 6, uint32_t seed = 0) {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "supersonic_test_weaponfx";
    std::filesystem::create_directories(folder);
    const std::filesystem::path path = folder / (stem + ".prefab");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "{\n \"Version\": 2, \"Tag\": \"" << stem << "\",\n"
        << " \"Transform\": {\"Position\": [0,0,0], \"Rotation\": [0,0,0], \"Scale\": [1,1,1]},\n";
    if (lifetime >= 0.0f) out << " \"Script\": {\"Name\": \"TimedDestroyScript\", \"Enabled\": true, \"Parameters\": {\"Lifetime\": " << lifetime << "}},\n";
    out << " \"ParticleEmitter\": {\"MaxParticles\": 32, \"EmitRate\": 0, \"ParticleLifetime\": 1.0, \"VelocityRange\": [0.5, 0.5, 0.5], \"Loop\": false,\n"
        << "  \"Bursts\": [{\"Time\": 0, \"Count\": " << count << ", \"Cycles\": 1, \"Interval\": 0.1}]" << (seed ? ", \"Seed\": " + std::to_string(seed) : "") << "},\n"
        << " \"HasRenderable\": false\n}\n";
    return path.generic_string();
}

size_t liveParticles(const entt::registry& registry) {
    size_t n = 0;
    for (auto [entity, emitter] : registry.view<ParticleEmitterComponent>().each()) {
        for (const Particle& particle : emitter.particles) n += particle.active ? 1 : 0;
    }
    return n;
}

size_t entityCount(const entt::registry& registry) {
    size_t n = 0;
    for (const entt::entity entity : registry.view<entt::entity>()) { (void)entity; ++n; }
    return n;
}

void testAnEffectIsNotInTheSimulationAndCannotMoveItsHash() {
    const std::string prefab = writeEffectPrefab("spark", 0.5f);
    entt::registry sim;
    const entt::entity box = sim.create();
    sim.emplace<TransformComponent>(box).position = {1.0f, 2.0f, 3.0f};
    sim.emplace<TagComponent>(box, TagComponent{"Box"});
    const uint64_t before = StateHash::Compute(sim);
    const std::string scene = SceneSerializer::SerializeToString(sim);

    CHECK(EffectsWorld::Find(sim) == nullptr);   // nothing is made for a registry that never asks
    EffectsWorld::Advance(sim, 0.1f);
    CHECK(EffectsWorld::Find(sim) == nullptr);

    EffectsWorld& effects = EffectsWorld::For(sim);
    const entt::entity root = effects.Play(prefab, {4.0f, 5.0f, 6.0f});
    CHECK(root != entt::null && effects.Registry().valid(root));
    if (root == entt::null) return;
    CHECK(effects.Registry().get<TransformComponent>(root).position == glm::vec3(4.0f, 5.0f, 6.0f));
    CHECK_EQ(effects.Live(), size_t{1});
    EffectsWorld::Advance(sim, 0.1f);
    CHECK_EQ(liveParticles(effects.Registry()), size_t{6});   // the burst is alive in the effects world
    CHECK_EQ(entityCount(sim), size_t{1});
    CHECK(StateHash::Compute(sim) == before);
    CHECK(SceneSerializer::SerializeToString(sim) == scene);

    // The control: the same effect played into the simulation does move the hash.
    entt::registry other;
    const entt::entity copy = other.create();
    other.emplace<TransformComponent>(copy).position = {1.0f, 2.0f, 3.0f};
    other.emplace<TagComponent>(copy, TagComponent{"Box"});
    CHECK(StateHash::Compute(other) == before);
    CHECK(Effects::Play(other, prefab, {4.0f, 5.0f, 6.0f}) != entt::null);
    CHECK(StateHash::Compute(other) != before);
}

void testAnEffectEndsWithItsLifetime() {
    entt::registry sim;
    EffectsWorld& effects = EffectsWorld::For(sim);
    const entt::entity quarter = effects.Play(writeEffectPrefab("quarter", 0.25f), {});
    const entt::entity plain = effects.Play(writeEffectPrefab("plain", -1.0f), {});
    CHECK_EQ(effects.Live(), size_t{2});
    for (int i = 0; i < 100; ++i) EffectsWorld::Advance(sim, 0.0f);   // no time, no ageing: a pause, a hit-stop
    CHECK_EQ(effects.Live(), size_t{2});
    EffectsWorld::Advance(sim, 0.1f);
    EffectsWorld::Advance(sim, 0.1f);
    CHECK(effects.Registry().valid(quarter));
    EffectsWorld::Advance(sim, 0.1f);
    CHECK(!effects.Registry().valid(quarter));   // 0.3 s of 0.25
    CHECK(effects.Registry().valid(plain));
    CHECK_EQ(effects.Live(), size_t{1});
    for (int i = 0; i < 6; ++i) EffectsWorld::Advance(sim, 0.1f);
    CHECK(effects.Registry().valid(plain));      // 0.9 s: no parameter is a second
    EffectsWorld::Advance(sim, 0.2f);
    CHECK(!effects.Registry().valid(plain));
    CHECK_EQ(effects.Live(), size_t{0});
}

void testTheOldestEffectIsDroppedPastTheCap() {
    const std::string prefab = writeEffectPrefab("many", 10.0f, 1);
    entt::registry sim;
    EffectsWorld& effects = EffectsWorld::For(sim);
    std::vector<entt::entity> roots;
    for (size_t i = 0; i < EffectsWorld::kMaxEffects; ++i) roots.push_back(effects.Play(prefab, {}));
    CHECK_EQ(effects.Live(), EffectsWorld::kMaxEffects);
    CHECK_EQ(effects.Dropped(), uint64_t{0});   // the control: at the cap nothing is dropped
    for (size_t i = 0; i < 3; ++i) roots.push_back(effects.Play(prefab, {}));
    CHECK_EQ(effects.Live(), EffectsWorld::kMaxEffects);
    CHECK_EQ(effects.Dropped(), uint64_t{3});
    CHECK(!effects.Registry().valid(roots[0]) && !effects.Registry().valid(roots[2]));
    CHECK(effects.Registry().valid(roots[3]) && effects.Registry().valid(roots.back()));
    CHECK(effects.Play("no/such/file.prefab", {}) == entt::null);
    CHECK_EQ(effects.Live(), EffectsWorld::kMaxEffects);   // one that cannot be had drops nothing
}

void testANewSceneClearsTheEffects() {
    const std::string prefab = writeEffectPrefab("cleared", 10.0f);
    entt::registry sim;
    sim.ctx().emplace<SceneGeneration>().value = 3;
    EffectsWorld::For(sim).Play(prefab, {});
    EffectsWorld::Advance(sim, 0.1f);
    CHECK_EQ(EffectsWorld::Find(sim)->Live(), size_t{1});
    ++sim.ctx().get<SceneGeneration>().value;   // a load, an undo, a Stop
    EffectsWorld::Advance(sim, 0.1f);
    CHECK_EQ(EffectsWorld::Find(sim)->Live(), size_t{0});
    CHECK(EffectsWorld::For(sim).Play(prefab, {}) != entt::null);
    CHECK_EQ(EffectsWorld::Find(sim)->Live(), size_t{1});
}

void testEveryEffectHasItsOwnSeedAndTheSameRunTheSameOnes() {
    const std::string free = writeEffectPrefab("free", 1.0f);
    const std::string seeded = writeEffectPrefab("seeded", 1.0f, 6, 7);
    const auto seeds = [&](const std::string& prefab) {
        entt::registry sim;
        EffectsWorld& effects = EffectsWorld::For(sim);
        std::vector<uint32_t> out;
        for (int i = 0; i < 4; ++i) {
            const entt::entity root = effects.Play(prefab, {});
            out.push_back(root == entt::null ? 0u : effects.Registry().get<ParticleEmitterComponent>(root).seed);
        }
        return out;
    };
    const std::vector<uint32_t> first = seeds(free);
    CHECK(first[0] != 0 && first[0] != first[1] && first[1] != first[2] && first[2] != first[3]);
    CHECK(seeds(free) == first);
    CHECK(seeds(seeded) == std::vector<uint32_t>(4, 7u));   // an authored seed is kept
}

void testAnEffectFollowsItsTarget() {
    const std::string prefab = writeEffectPrefab("follow", 5.0f);
    entt::registry sim;
    const entt::entity gun = sim.create();
    auto& transform = sim.emplace<TransformComponent>(gun);
    transform.position = {1.0f, 2.0f, 3.0f};
    transform.rotation = {0.0f, 1.5707963f, 0.0f};
    EffectsWorld& effects = EffectsWorld::For(sim);
    const entt::entity root = effects.Play(prefab, {});
    CHECK(root != entt::null);
    if (root == entt::null) return;
    effects.Registry().get<TransformComponent>(root).scale = glm::vec3(2.0f);
    CHECK(effects.Follow(root, gun));
    CHECK(!effects.Follow(entt::null, gun));
    EffectsWorld::Advance(sim, 0.1f);
    CHECK(nearVec(effects.Registry().get<TransformComponent>(root).position, {1.0f, 2.0f, 3.0f}));
    CHECK(nearVec(effects.Registry().get<TransformComponent>(root).scale, glm::vec3(2.0f)));
    CHECK(nearVec(effects.Registry().get<TransformComponent>(root).rotation, {0.0f, 1.5707963f, 0.0f}, 1e-4f));
    sim.get<TransformComponent>(gun).position = {4.0f, 0.0f, 0.0f};
    EffectsWorld::Advance(sim, 0.1f);
    CHECK(nearVec(effects.Registry().get<TransformComponent>(root).position, {4.0f, 0.0f, 0.0f}));
    sim.destroy(gun);
    EffectsWorld::Advance(sim, 0.1f);
    CHECK(effects.Registry().valid(root));   // a dead target leaves it where it was
    CHECK(nearVec(effects.Registry().get<TransformComponent>(root).position, {4.0f, 0.0f, 0.0f}));
}

void testATracerEffectTravelsAndEnds() {
    entt::registry sim;
    EffectsWorld& effects = EffectsWorld::For(sim);
    BeamComponent style;
    style.width = 0.1f;
    style.trail = 2.0f;
    style.color = {5.0f, 3.0f, 1.0f, 1.0f};
    CHECK(effects.Tracer({}, {}, 10.0f, style) == entt::null);
    CHECK(effects.Tracer({}, {0.0f, 0.0f, -8.0f}, 0.0f, style) == entt::null);
    CHECK_EQ(effects.Live(), size_t{0});
    const entt::entity tracer = effects.Tracer({}, {0.0f, 0.0f, -8.0f}, 10.0f, style);
    CHECK(tracer != entt::null);
    if (tracer == entt::null) return;
    EffectsWorld::Advance(sim, 0.3f);
    const BeamComponent& beam = effects.Registry().get<BeamComponent>(tracer);
    CHECK(nearVec(beam.start, {0.0f, 0.0f, -1.0f}) && nearVec(beam.end, {0.0f, 0.0f, -3.0f}));
    CHECK(beam.color == style.color && beam.width == style.width);
    EffectsWorld::Advance(sim, 0.5f);
    CHECK(effects.Registry().valid(tracer));   // 8 m travelled of 8 + 2
    EffectsWorld::Advance(sim, 0.3f);
    CHECK(!effects.Registry().valid(tracer));
    CHECK_EQ(effects.Live(), size_t{0});
}

void testTheRendererReadsBothWorlds() {
    const std::string prefab = writeEffectPrefab("drawn", 5.0f, 3);
    entt::registry sim;
    const Frustum frustum = perspectiveView();
    const glm::vec3 camera(0.0f, 0.0f, 5.0f);
    const entt::entity emitterEntity = sim.create();
    sim.emplace<TransformComponent>(emitterEntity);
    ParticleEmitterComponent& emitter = sim.emplace<ParticleEmitterComponent>(emitterEntity);
    Particle particle;
    particle.active = true;
    particle.maxLifetime = 1.0f;
    particle.lifetime = 1.0f;
    emitter.particles.push_back(particle);

    std::vector<RenderSystem::ParticleDraw> draws;
    std::vector<glm::mat4> models;
    RenderSystem::GatherEffectDraws(sim, frustum, camera, draws, models, nullptr);
    CHECK_EQ(draws.size(), size_t{1});

    EffectsWorld& effects = EffectsWorld::For(sim);
    effects.Play(prefab, {0.0f, 1.0f, 0.0f});
    BeamComponent style;
    effects.Tracer({}, {4.0f, 0.0f, 0.0f}, 8.0f, style);
    EffectsWorld::Advance(sim, 0.1f);
    RenderSystem::GatherEffectDraws(sim, frustum, camera, draws, models, &effects.Registry());
    CHECK_EQ(draws.size(), size_t{1 + 3 + 1});
    CHECK_EQ(models.size(), size_t{1});
    size_t beams = 0;
    for (size_t i = 0; i < draws.size(); ++i) {
        CHECK_EQ(draws[i].gathered, static_cast<uint32_t>(i));
        beams += draws[i].model >= 0 ? 1 : 0;
    }
    CHECK_EQ(beams, size_t{1});
}

// ---- the light pulse and the cosmetic lights (HP9, step 4) -------------------------------------------------------------------------

std::string writeLightPrefab(const std::string& stem, float lifetime, float intensity, float pulse, int type = 1) {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "supersonic_test_weaponfx";
    std::filesystem::create_directories(folder);
    const std::filesystem::path path = folder / (stem + ".prefab");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "{\"Version\": 2, \"Tag\": \"" << stem << "\", \"Transform\": {\"Position\": [0,0,0]},\n"
        << " \"Script\": {\"Name\": \"TimedDestroyScript\", \"Enabled\": true, \"Parameters\": {\"Lifetime\": " << lifetime << "}},\n"
        << " \"Light\": {\"Type\": " << type << ", \"Color\": [1, 0.5, 0.25], \"Intensity\": " << intensity << ", \"Range\": 6, \"CastsShadow\": true},\n";
    if (pulse > 0.0f) out << " \"LightPulse\": {\"Duration\": " << pulse << "},\n";
    out << " \"HasRenderable\": false}\n";
    return path.generic_string();
}

#define CHECK_NEARLY(a, b) CHECK_MSG(test::nearly((a), (b), 1e-4f), std::to_string(a) + " is not " + std::to_string(b))

float intensityOf(const EffectsWorld& effects, entt::entity entity) { return effects.Registry().get<LightComponent>(entity).intensity; }

void testAPulseFadesALightToNothingOverItsDuration() {
    entt::registry sim;
    EffectsWorld& effects = EffectsWorld::For(sim);
    const entt::entity pulsed = effects.Play(writeLightPrefab("pulsed", 1.0f, 8.0f, 0.2f), {});
    const entt::entity steady = effects.Play(writeLightPrefab("steady", 1.0f, 8.0f, 0.0f), {});
    CHECK(pulsed != entt::null && steady != entt::null);
    if (pulsed == entt::null || steady == entt::null) return;
    CHECK(effects.Registry().all_of<LightPulseComponent>(pulsed));
    CHECK_NEARLY(intensityOf(effects, pulsed), 8.0f);
    EffectsWorld::Advance(sim, 0.05f);
    CHECK_NEARLY(intensityOf(effects, pulsed), 6.0f);
    EffectsWorld::Advance(sim, 0.05f);
    CHECK_NEARLY(intensityOf(effects, pulsed), 4.0f);
    CHECK_NEARLY(intensityOf(effects, steady), 8.0f);   // the control: no pulse, no fade
    for (int i = 0; i < 3; ++i) EffectsWorld::Advance(sim, 0.05f);
    CHECK_NEARLY(intensityOf(effects, pulsed), 0.0f);

    // A light of the simulation is not pulsed by it.
    const entt::entity lamp = sim.create();
    sim.emplace<LightComponent>(lamp).intensity = 3.0f;
    sim.emplace<LightPulseComponent>(lamp).duration = 0.1f;
    EffectsWorld::Advance(sim, 0.05f);
    CHECK_NEARLY(sim.get<LightComponent>(lamp).intensity, 3.0f);
}

void testTheCosmeticLightsAreTheLiveOnesNewestFirst() {
    entt::registry sim;
    EffectsWorld& effects = EffectsWorld::For(sim);
    const entt::entity first = effects.Play(writeLightPrefab("first", 5.0f, 2.0f, 0.0f), {});
    const entt::entity sun = effects.Play(writeLightPrefab("sun", 5.0f, 2.0f, 0.0f, 0), {});
    const entt::entity dark = effects.Play(writeLightPrefab("dark", 5.0f, 0.0f, 0.0f), {});
    const entt::entity spot = effects.Play(writeLightPrefab("spot", 5.0f, 2.0f, 0.0f, 2), {});
    const entt::entity off = effects.Play(writeLightPrefab("off", 5.0f, 2.0f, 0.0f), {});
    CHECK(first != entt::null && sun != entt::null && dark != entt::null && spot != entt::null && off != entt::null);
    if (off == entt::null || spot == entt::null) return;
    effects.Registry().emplace<InactiveComponent>(off);
    const std::vector<entt::entity> lights = effects.Lights(16);
    CHECK_EQ(lights.size(), size_t{2});   // no directional, no dark one, none switched off
    CHECK(lights.size() == 2 && lights[0] == spot && lights[1] == first);
    CHECK_EQ(effects.Lights(1).size(), size_t{1});
    CHECK(effects.Lights(1).size() == 1 && effects.Lights(1)[0] == spot);
    CHECK(effects.Lights(0).empty());
}

void runTests() {
    testTheBeamQuadRunsFromTailToHead();
    testTheBeamQuadIsAcrossTheEyeAtAnyAngle();
    testADegenerateBeamIsSkippedOrFinite();
    testTheEyeIsTheCameraOfAPerspectiveViewAndTheViewDirectionOfAnOrthographicOne();
    testATracerTravelsFromItsStartToItsEnd();
    testAProjectileTrailEndsAtTheProjectileAndNeverReachesBehindWhereItWasFired();
    testABeamIsReadInItsEntitysSpace();
    testTheBeamIsGatheredWithTheParticlePass();
    testTheBeamIsWrittenToASceneAndReadBack();
    testAnEffectIsNotInTheSimulationAndCannotMoveItsHash();
    testAnEffectEndsWithItsLifetime();
    testTheOldestEffectIsDroppedPastTheCap();
    testANewSceneClearsTheEffects();
    testEveryEffectHasItsOwnSeedAndTheSameRunTheSameOnes();
    testAnEffectFollowsItsTarget();
    testATracerEffectTravelsAndEnds();
    testTheRendererReadsBothWorlds();
    testAPulseFadesALightToNothingOverItsDuration();
    testTheCosmeticLightsAreTheLiveOnesNewestFirst();
}

} // namespace

TEST_MAIN("test_weaponfx", 152)

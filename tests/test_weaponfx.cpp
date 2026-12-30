// THE WEAPON EFFECTS KIT (HP9): the beam (core/Beam.hpp), the effects world (core/EffectsWorld.hpp), the glue from a hit to the surface table (core/WeaponEffects.hpp) and the sample assets.
//
// Everything here is CPU: the geometry, what is gathered for the particle pass, the codec, the lifetimes and the isolation of the effects from the state hash. That the beam reaches the screen
// is test_gpupass's.

#include "TestHarness.hpp"

#include "core/Beam.hpp"
#include "core/Decals.hpp"
#include "core/HitboxSystem.hpp"
#include "core/Effects.hpp"
#include "core/EffectsWorld.hpp"
#include "core/SceneManager.hpp"
#include "core/AnimationFeedback.hpp"
#include "core/EntityIds.hpp"
#include "core/LaunchOptions.hpp"
#include "core/LightSelection.hpp"
#include "core/MaterialLibrary.hpp"
#include "core/RandomService.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SimulationHost.hpp"
#include "core/SoundCue.hpp"
#include "core/SurfaceTable.hpp"
#include "core/WeaponEffects.hpp"
#include "core/StateHash.hpp"
#include "core/Components.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/RenderSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "renderer/Frustum.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <utility>
#include <iterator>
#include <map>
#include <memory>
#include <set>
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
    // With the start of the leg known, the trail is the distance from there when that is less, however long it has been in the air.
    CHECK(nearVec(Beams::ProjectileTrail(at, velocity, 4.0f, 1.0f, glm::vec3(4.5f, 1.0f, 0.0f)).tail, {4.5f, 1.0f, 0.0f}));
    CHECK(nearVec(Beams::ProjectileTrail(at, velocity, 1.0f, 1.0f, glm::vec3(0.0f, 1.0f, 0.0f)).tail, {5.0f, 1.0f, 0.0f}));
    // A drawn head still short of the point it bounced at (between two ticks), already moving the other way: the tail stops at that point, not past it.
    const Beams::Segment between = Beams::ProjectileTrail({0.5f, 0.0f, 0.0f}, {-30.0f, 0.0f, 0.0f}, 4.0f, 1.0f, glm::vec3(0.88f, 0.0f, 0.0f));
    CHECK(nearVec(between.tail, {0.88f, 0.0f, 0.0f}));
    // A start that is not a number is not used.
    CHECK(nearVec(Beams::ProjectileTrail(at, velocity, 2.0f, 0.5f, glm::vec3(kNaN)).tail, {4.0f, 1.0f, 0.0f}));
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

// What the renderer does in a frame: it asks for the world with Find and gathers what is there. A replaced scene must show nothing even when no Advance has run since, which is the
// editor's edit mode after a Stop, an undo or opening a scene (the simulation does not run there), and the frame a load happens in.
void testAReplacedSceneShowsNoEffectsBeforeTheNextAdvance() {
    const std::string prefab = writeEffectPrefab("stopped", 10.0f);
    const Frustum frustum = perspectiveView();
    const glm::vec3 camera(0.0f, 0.0f, 5.0f);
    const auto played = [&](entt::registry& sim) {
        sim.ctx().emplace<SceneGeneration>().value = 3;
        EffectsWorld& effects = EffectsWorld::For(sim);
        const entt::entity root = effects.Play(prefab, {});
        effects.Registry().emplace<LightComponent>(root).type = static_cast<int>(LightType::Point);
        BeamComponent style;
        style.trail = 2.0f;
        CHECK(effects.Tracer({}, {0.0f, 0.0f, -40.0f}, 100.0f, style) != entt::null);
        EffectsWorld::Advance(sim, 0.1f);
    };
    const auto frame = [&](const entt::registry& sim, size_t& particles, size_t& lights) {
        const EffectsWorld* world = EffectsWorld::Find(sim);
        std::vector<RenderSystem::ParticleDraw> draws;
        std::vector<glm::mat4> models;
        entt::registry scene;
        RenderSystem::GatherEffectDraws(scene, frustum, camera, draws, models, world != nullptr ? &world->Registry() : nullptr);
        particles = draws.size();
        lights = world != nullptr ? world->Lights(8).size() : 0;
    };

    entt::registry sim;
    played(sim);
    size_t particles = 0;
    size_t lights = 0;
    frame(sim, particles, lights);
    CHECK(particles > 0 && lights == 1);   // the control: the same frame before the scene is replaced does show them
    ++sim.ctx().get<SceneGeneration>().value;
    frame(sim, particles, lights);
    CHECK_EQ(particles, size_t{0});
    CHECK_EQ(lights, size_t{0});

    // And the renderer's other question, through the pointer that can change the world: it empties it.
    entt::registry second;
    played(second);
    CHECK_EQ(EffectsWorld::Find(second)->Live(), size_t{2});
    ++second.ctx().get<SceneGeneration>().value;
    CHECK(EffectsWorld::Find(second) != nullptr && EffectsWorld::Find(second)->Live() == 0);
    CHECK(liveParticles(EffectsWorld::Find(second)->Registry()) == 0);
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
    CHECK(effects.Follow(sim, root, gun));
    CHECK(!effects.Follow(sim, entt::null, gun));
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

// A hitscan shot at a wall a few metres off: the first frame a tracer is drawn is already a whole frame after it left, which at a tracer's speed is past the target. It is drawn once, its
// last stretch ending on the target, and gone at the next.
void testATracerNearerThanAFramesTravelIsSeenOnce() {
    constexpr float kFrame = 1.0f / 60.0f;
    struct Shot {
        float distance;
        float speed;
    };
    for (const Shot shot : {Shot{5.0f, 600.0f}, Shot{8.0f, 900.0f}, Shot{1.0f, 600.0f}, Shot{9.0f, 600.0f}}) {
        entt::registry sim;
        EffectsWorld& effects = EffectsWorld::For(sim);
        BeamComponent style;
        style.trail = 2.0f;
        const glm::vec3 to(0.0f, 0.0f, -shot.distance);
        const entt::entity tracer = effects.Tracer({}, to, shot.speed, style);
        CHECK(tracer != entt::null);
        EffectsWorld::Advance(sim, 0.0f);   // a paused frame draws nothing and does not use up the first one
        EffectsWorld::Advance(sim, kFrame);
        CHECK_MSG(effects.Registry().valid(tracer), "drawn on its first frame at " + std::to_string(shot.distance));
        if (!effects.Registry().valid(tracer)) continue;
        const BeamComponent& beam = effects.Registry().get<BeamComponent>(tracer);
        CHECK_MSG(nearVec(beam.end, to), "ends on the target: " + show(beam.end));
        const float expected = std::min(2.0f, shot.distance);
        CHECK_MSG(test::nearly(glm::length(beam.end - beam.start), expected, 1e-4f), "a full stretch: " + show(beam.start));
        EffectsWorld::Advance(sim, kFrame);
        CHECK(!effects.Registry().valid(tracer));
        CHECK_EQ(effects.Live(), size_t{0});
    }

    // A frame long enough to pass any distance still shows it once, and one far enough to be on its way is drawn where it is.
    entt::registry sim;
    EffectsWorld& effects = EffectsWorld::For(sim);
    BeamComponent style;
    style.trail = 2.0f;
    const entt::entity hitched = effects.Tracer({}, {0.0f, 0.0f, -40.0f}, 600.0f, style);
    EffectsWorld::Advance(sim, 1.0f);
    CHECK(effects.Registry().valid(hitched) && nearVec(effects.Registry().get<BeamComponent>(hitched).end, {0.0f, 0.0f, -40.0f}));
    EffectsWorld::Advance(sim, kFrame);
    CHECK(!effects.Registry().valid(hitched));
    const entt::entity far = effects.Tracer({}, {0.0f, 0.0f, -40.0f}, 600.0f, style);
    EffectsWorld::Advance(sim, kFrame);
    CHECK(effects.Registry().valid(far));
    CHECK(nearVec(effects.Registry().get<BeamComponent>(far).start, {0.0f, 0.0f, -8.0f}) && nearVec(effects.Registry().get<BeamComponent>(far).end, {0.0f, 0.0f, -10.0f}));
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

// ---- the glue from a shot and a hit to what is seen and heard (HP9, step 5) ---------------------------------------------------

constexpr float kTick = 1.0f / 60.0f;

std::filesystem::path weaponFolder() {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "supersonic_test_weaponfx";
    std::filesystem::create_directories(folder);
    return folder;
}

// A casing's prefab: a short beam along its own x (so a tumble of the entity turns it) and a lifetime.
std::string writeCasingPrefab(const std::string& stem, float lifetime) {
    const std::filesystem::path path = weaponFolder() / (stem + ".prefab");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "{\n \"Version\": 2, \"Tag\": \"" << stem << "\",\n"
        << " \"Transform\": {\"Position\": [0,0,0], \"Rotation\": [0,0,0], \"Scale\": [1,1,1]},\n"
        << " \"Script\": {\"Name\": \"TimedDestroyScript\", \"Enabled\": true, \"Parameters\": {\"Lifetime\": " << lifetime << "}},\n"
        << " \"Beam\": {\"Start\": [-0.015,0,0], \"End\": [0.015,0,0], \"Width\": 0.012},\n"
        << " \"HasRenderable\": false\n}\n";
    return path.generic_string();
}

std::string writeSurfaces(const std::string& stem, const std::string& effect, const std::string& cue, const std::string& decal = {}) {
    const std::filesystem::path path = weaponFolder() / (stem + ".surfaces");
    std::ofstream(path, std::ios::binary | std::ios::trunc)
        << "{\"Version\": 1, \"Surfaces\": [{\"Id\": 1, \"Name\": \"metal\", \"ImpactEffect\": \"" << effect << "\", \"ImpactCue\": \"" << cue << "\", \"Decal\": \"" << decal << "\"}]}\n";
    return path.generic_string();
}

std::string writeHoleMaterial() {
    const std::filesystem::path path = weaponFolder() / "hole.material";
    std::ofstream(path, std::ios::binary | std::ios::trunc) << "{\"Version\": 2, \"Material\": \"hole\", \"Albedo\": [0.1, 0.1, 0.1, 1.0]}\n";
    return path.generic_string();
}

std::vector<DecalDraw> decalsOf(const entt::registry& registry) {
    std::vector<DecalDraw> out;
    if (const DecalPool* pool = DecalPool::Find(registry)) pool->Gather(registry, out);
    return out;
}

entt::entity place(entt::registry& registry, const char* name, const glm::vec3& position) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, TagComponent{name});
    registry.emplace<TransformComponent>(entity).position = position;
    EntityIds::Assign(registry, entity);
    return entity;
}

entt::entity metalWall(entt::registry& registry, const glm::vec3& centre) {
    const entt::entity wall = place(registry, "Wall", centre);
    registry.emplace<BoxColliderComponent>(wall).size = glm::vec3(0.2f, 4.0f, 4.0f);
    registry.emplace<PhysicsMaterialComponent>(wall).surface = 1;
    return wall;
}

entt::entity bullet(entt::registry& registry, const glm::vec3& position, const glm::vec3& velocity) {
    const entt::entity shot = place(registry, "Shot", position);
    auto& p = registry.emplace<ProjectileComponent>(shot);
    p.velocity = velocity;
    p.gravityScale = 0.0f;
    p.radius = 0.02f;
    return shot;
}

// One tick as the driver runs it: the flashes, the mover, the impacts, the destroys.
void shootingTick(entt::registry& registry, uint64_t tick) {
    WeaponEffects::BeforeProjectiles(registry, kTick);
    ProjectileSystem::Update(registry, kTick);
    WeaponEffects::AfterProjectiles(registry, tick);
    ScriptEngine::ApplyPendingCommands(registry);
}

std::vector<glm::vec3> effectPositions(const entt::registry& simulation) {
    std::vector<glm::vec3> out;
    const EffectsWorld* world = EffectsWorld::Find(simulation);
    if (world == nullptr) return out;
    for (auto [entity, transform] : world->Registry().view<TransformComponent>().each()) out.push_back(transform.position);
    return out;
}

glm::vec3 upOfOnlyEffect(const entt::registry& simulation) {
    const EffectsWorld* world = EffectsWorld::Find(simulation);
    const auto placed = world->Registry().view<TransformComponent>();
    const entt::entity entity = placed.front();
    return entity == entt::null ? glm::vec3(0.0f) : glm::normalize(glm::vec3(placed.get<TransformComponent>(entity).getModelMatrix()[1]));
}

void testTheRotationStandsPlusYOnTheDirection() {
    for (const glm::vec3& direction : {glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, -1, 0), glm::vec3(0, 0, 1), glm::vec3(0, 0, -1),
                                       glm::vec3(1, 2, -3), glm::vec3(-0.5f, -1.0f, 0.25f)}) {
        TransformComponent transform;
        transform.rotation = WeaponEffects::RotationFromUp(direction * 3.0f);
        const glm::vec3 up = glm::normalize(glm::vec3(transform.getModelMatrix()[1]));
        CHECK_MSG(glm::length(up - glm::normalize(direction)) < 1e-4f, "+Y goes to " + std::to_string(direction.x) + " " + std::to_string(direction.y) + " " + std::to_string(direction.z));
    }
    CHECK(WeaponEffects::RotationFromUp(glm::vec3(0.0f)) == glm::vec3(0.0f));
    CHECK(WeaponEffects::RotationFromUp(glm::vec3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f)) == glm::vec3(0.0f));
}

void testAShotFlashesOnceWhereItLeaves() {
    const std::string flash = writeEffectPrefab("flash", 5.0f);
    entt::registry sim;
    EntityIds::Attach(sim);
    const entt::entity shot = bullet(sim, {1.0f, 2.0f, 3.0f}, {10.0f, 0.0f, 0.0f});
    sim.emplace<WeaponFeedbackComponent>(shot).muzzlePrefab = flash;
    shootingTick(sim, 0);
    CHECK_EQ(effectPositions(sim).size(), size_t{1});
    if (effectPositions(sim).size() == 1) {
        CHECK(effectPositions(sim)[0] == glm::vec3(1.0f, 2.0f, 3.0f));   // where it left, not where it got to
        CHECK(glm::length(upOfOnlyEffect(sim) - glm::vec3(1.0f, 0.0f, 0.0f)) < 1e-4f);
    }
    shootingTick(sim, 1);
    CHECK_EQ(effectPositions(sim).size(), size_t{1});   // once

    // A shot that the mover will not move makes no flash, or it would make one every tick: switched off, a dynamic body, already stopped.
    for (int kind = 0; kind < 3; ++kind) {
        entt::registry still;
        EntityIds::Attach(still);
        const entt::entity other = bullet(still, {0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f});
        still.emplace<WeaponFeedbackComponent>(other).muzzlePrefab = flash;
        if (kind == 0) still.emplace<InactiveComponent>(other);
        if (kind == 1) still.emplace<RigidBodyComponent>(other).isKinematic = false;
        if (kind == 2) still.get<ProjectileComponent>(other).stopped = true;
        shootingTick(still, 0);
        shootingTick(still, 1);
        CHECK_MSG(effectPositions(still).empty(), "kind " + std::to_string(kind));
    }

    // And a tick of no length moves nothing, so flashes nothing.
    entt::registry frozen;
    EntityIds::Attach(frozen);
    const entt::entity held = bullet(frozen, {0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f});
    frozen.emplace<WeaponFeedbackComponent>(held).muzzlePrefab = flash;
    WeaponEffects::BeforeProjectiles(frozen, 0.0f);
    CHECK(effectPositions(frozen).empty());
}

void testAHitPlaysTheSurfacesEffectAndItsCue() {
    const std::string impact = writeEffectPrefab("impact", 5.0f);
    const std::string other = writeEffectPrefab("other", 5.0f);
    const std::string table = writeSurfaces("game", impact, "sounds/ping.cue");
    const std::string mine = writeSurfaces("mine", other, "sounds/thud.cue");

    const auto fire = [&](const std::string& tableOfShot, bool impacts, bool feedback, bool trigger) {
        entt::registry* sim = new entt::registry;
        EntityIds::Attach(*sim);
        SurfaceLibrary::For(*sim).SetPath(table);
        const entt::entity wall = metalWall(*sim, {1.0f, 0.0f, 0.0f});
        if (trigger) sim->get<BoxColliderComponent>(wall).isTrigger = true;
        const entt::entity shot = bullet(*sim, {0.0f, 0.0f, 0.0f}, {600.0f, 0.0f, 0.0f});
        if (trigger) sim->get<ProjectileComponent>(shot).hitTriggers = true;
        if (feedback) {
            auto& f = sim->emplace<WeaponFeedbackComponent>(shot);
            f.impacts = impacts;
            f.surfaceTable = tableOfShot;
        }
        shootingTick(*sim, 7);
        return std::unique_ptr<entt::registry>(sim);
    };

    const auto plain = fire("", true, true, false);
    CHECK_EQ(effectPositions(*plain).size(), size_t{1});
    if (effectPositions(*plain).size() == 1) {
        CHECK_MSG(std::fabs(effectPositions(*plain)[0].x - 0.9f) < 0.03f, "at the wall's face: " + std::to_string(effectPositions(*plain)[0].x));
        CHECK(glm::length(upOfOnlyEffect(*plain) - glm::vec3(-1.0f, 0.0f, 0.0f)) < 1e-3f);   // out of the surface
    }
    const PresentationCueQueue* queue = PresentationCueQueue::Find(*plain);
    CHECK(queue != nullptr && queue->requests.size() == 1);
    if (queue != nullptr && queue->requests.size() == 1) {
        CHECK_MSG(queue->requests[0].cue == "sounds/ping.cue", queue->requests[0].cue);
        CHECK_EQ(queue->requests[0].counter, uint64_t{7});
        CHECK(!effectPositions(*plain).empty() && queue->requests[0].position == effectPositions(*plain)[0]);
    }

    // A shot with a table of its own reads that one.
    const auto own = fire(mine, true, true, false);
    CHECK_EQ(effectPositions(*own).size(), size_t{1});
    const PresentationCueQueue* ownQueue = PresentationCueQueue::Find(*own);
    CHECK(ownQueue != nullptr && ownQueue->requests.size() == 1 && ownQueue->requests[0].cue == "sounds/thud.cue");

    // Nothing for a shot that asks for none, one that has no feedback at all, and one that met a trigger.
    CHECK(effectPositions(*fire("", false, true, false)).empty());
    CHECK(effectPositions(*fire("", true, false, false)).empty());
    CHECK(effectPositions(*fire("", true, true, true)).empty());
    CHECK(PresentationCueQueue::Find(*fire("", false, true, false)) == nullptr);
}

void testTheGlueMovesNoHashAndTouchesNoSimulationStream() {
    const std::string impact = writeEffectPrefab("impact", 5.0f);
    const std::string table = writeSurfaces("game", impact, "sounds/ping.cue", writeHoleMaterial());
    const auto run = [&](bool glue) {
        entt::registry sim;
        EntityIds::Attach(sim);
        SurfaceLibrary::For(sim).SetPath(table);
        metalWall(sim, {1.0f, 0.0f, 0.0f});
        const entt::entity shot = bullet(sim, {0.0f, 0.0f, 0.0f}, {30.0f, 0.0f, 0.0f});   // hits on the second tick
        auto& f = sim.emplace<WeaponFeedbackComponent>(shot);
        f.muzzlePrefab = impact;
        f.casingPrefab = writeCasingPrefab("glue_casing", 30.0f);
        std::vector<uint64_t> hashes;
        for (uint64_t tick = 0; tick < 4; ++tick) {
            if (glue) WeaponEffects::BeforeProjectiles(sim, kTick);
            ProjectileSystem::Update(sim, kTick);
            if (glue) WeaponEffects::AfterProjectiles(sim, tick);
            ScriptEngine::ApplyPendingCommands(sim);
            hashes.push_back(StateHash::Compute(sim));
        }
        const bool made = EffectsWorld::Find(sim) != nullptr && EffectsWorld::Find(sim)->Live() > 0 && decalsOf(sim).size() == 1;
        return std::make_pair(hashes, made);
    };
    const auto without = run(false);
    const auto with = run(true);
    CHECK(with.second && !without.second);                 // the control: the glue did make effects
    CHECK(with.first == without.first);
    CHECK(with.first.front() != with.first.back());        // and the hash does move with the world
}

// The driver calls the glue: a headless run of a scene with a gun shot and a metal wall.
// The trail of a projectile is laid back along its velocity, but never past where this leg of its flight began: where it was fired, or where it last bounced. After a bounce the old length
// put the tail straight through the surface it had just left, and a falling shot's (speed x time is twice what it fell) reached above the gun.
void testATrailNeverReachesPastWhereItsLegBegan() {
    const auto shot = [](entt::registry& sim, const glm::vec3& at, const glm::vec3& velocity, float trail) {
        const entt::entity entity = bullet(sim, at, velocity);
        BeamComponent& beam = sim.emplace<BeamComponent>(entity);
        beam.trail = trail;
        return entity;
    };
    const auto segment = [](const entt::registry& sim, entt::entity entity) { return *Beams::SegmentOf(sim, entity); };

    // A wall face at x = 0.9, a shot that bounces off it: the tail stops at the point it bounced from and grows from there to the whole trail.
    entt::registry sim;
    EntityIds::Attach(sim);
    metalWall(sim, {1.0f, 0.0f, 0.0f});
    const entt::entity bouncer = shot(sim, {0.0f, 0.0f, 0.0f}, {30.0f, 0.0f, 0.0f}, 4.0f);
    sim.get<ProjectileComponent>(bouncer).bounceCount = 1;
    const float face = 0.9f;
    bool bounced = false;
    for (int tick = 0; tick < 12; ++tick) {
        shootingTick(sim, static_cast<uint64_t>(tick));
        const Beams::Segment drawn = segment(sim, bouncer);
        CHECK_MSG(drawn.head.x <= face && drawn.tail.x <= face, "tick " + std::to_string(tick) + " tail " + show(drawn.tail) + " head " + show(drawn.head));
        bounced = bounced || sim.get<ProjectileComponent>(bouncer).bounced == 1;
        if (bounced) {
            // The turning point: 0.02 m (the radius) and the skin off the face. Behind the head, towards it, and no further than it.
            const float flown = (face - 0.02f - kProjectileSkin) - drawn.head.x;
            CHECK_MSG(test::nearly(drawn.tail.x - drawn.head.x, std::min(4.0f, flown), 1e-3f), "tick " + std::to_string(tick) + " tail " + show(drawn.tail));
        }
    }
    CHECK(bounced);
    CHECK(segment(sim, bouncer).head.x < -2.0f);   // it flew on long enough for the tail to leave the wall behind

    // Straight flight is as it was: the distance it has flown, then the whole trail.
    entt::registry open;
    EntityIds::Attach(open);
    const entt::entity straight = shot(open, {0.0f, 0.0f, 0.0f}, {30.0f, 0.0f, 0.0f}, 4.0f);
    shootingTick(open, 0);
    CHECK(test::nearly(segment(open, straight).head.x - segment(open, straight).tail.x, 0.5f));
    for (int tick = 1; tick < 12; ++tick) shootingTick(open, static_cast<uint64_t>(tick));
    CHECK(test::nearly(segment(open, straight).head.x - segment(open, straight).tail.x, 4.0f));

    // A shot that falls from rest: what it has fallen is the most the trail can show.
    entt::registry falling;
    EntityIds::Attach(falling);
    const entt::entity dropped = shot(falling, {0.0f, 10.0f, 0.0f}, {}, 4.0f);
    falling.get<ProjectileComponent>(dropped).gravityScale = 1.0f;
    for (int tick = 0; tick < 30; ++tick) {
        shootingTick(falling, static_cast<uint64_t>(tick));
        const Beams::Segment drawn = segment(falling, dropped);
        CHECK_MSG(drawn.tail.y <= 10.0f + 1e-4f, "tick " + std::to_string(tick) + " tail " + show(drawn.tail));
    }
    CHECK(test::nearly(segment(falling, dropped).tail.y, 10.0f, 1e-3f) && segment(falling, dropped).head.y < 9.0f);

    // A beam put on a shot that is already flying (or one restored without its runtime) starts its trail where it is, not somewhere behind it.
    entt::registry late;
    EntityIds::Attach(late);
    const entt::entity bare = bullet(late, {0.0f, 0.0f, 0.0f}, {30.0f, 0.0f, 0.0f});
    for (int tick = 0; tick < 10; ++tick) shootingTick(late, static_cast<uint64_t>(tick));
    late.emplace<BeamComponent>(bare).trail = 4.0f;
    shootingTick(late, 10);
    CHECK_MSG(test::nearly(segment(late, bare).head.x - segment(late, bare).tail.x, 0.5f), show(segment(late, bare).tail));

    // A beam with no trail, and one on nothing that flies, are left alone.
    entt::registry plain;
    EntityIds::Attach(plain);
    const entt::entity laser = shot(plain, {0.0f, 0.0f, 0.0f}, {30.0f, 0.0f, 0.0f}, 0.0f);
    const entt::entity fixed = place(plain, "Laser", {0.0f, 0.0f, 0.0f});
    plain.emplace<BeamComponent>(fixed).trail = 4.0f;
    shootingTick(plain, 0);
    CHECK(segment(plain, laser).tail == glm::vec3(plain.get<TransformComponent>(laser).position));
    CHECK(segment(plain, fixed).head == glm::vec3(0.0f, 0.0f, -1.0f));
}

void testTheTickCallsTheGlue() {
    const std::string flash = writeEffectPrefab("flash", 30.0f);
    const std::string impact = writeEffectPrefab("impact", 30.0f);
    const std::string table = writeSurfaces("game", impact, "sounds/ping.cue", writeHoleMaterial());
    const auto sceneWith = [&](bool feedback) {
        entt::registry sim;
        EntityIds::Attach(sim);
        metalWall(sim, {1.0f, 0.0f, 0.0f});
        const entt::entity shot = bullet(sim, {0.0f, 0.0f, 0.0f}, {600.0f, 0.0f, 0.0f});
        if (feedback) {
            auto& f = sim.emplace<WeaponFeedbackComponent>(shot);
            f.muzzlePrefab = flash;
            f.surfaceTable = table;
        }
        const std::filesystem::path path = weaponFolder() / (feedback ? "gun.scene" : "quiet.scene");
        CHECK(SceneSerializer::Serialize(sim, path.generic_string()).ok);
        return path.generic_string();
    };
    for (const bool feedback : {true, false}) {
        LaunchOptions options;
        options.headless = true;
        options.scenePath = sceneWith(feedback);
        options.maxFrames = 100;
        options.fixedDelta = kTick;
        SimulationHost host(options);
        host.RunFrames(3);
        const size_t made = EffectsWorld::Find(host.Registry()) != nullptr ? EffectsWorld::Find(host.Registry())->Live() : 0;
        CHECK_EQ(made, feedback ? size_t{2} : size_t{0});   // the flash and the hit
        CHECK_EQ(decalsOf(host.Registry()).size(), feedback ? size_t{1} : size_t{0});
    }
}

// The same scene run headless with and without the weapon's feedback: the flash, the hit, the cue and the hole are all made, and the state hash is the same after every frame. The control:
// another projectile velocity ends on another hash, so the hash does see the shot.
void testAHeadlessRunWithEffectsAndDecalsHashesAsWithout() {
    const std::string flash = writeEffectPrefab("flash", 30.0f);
    const std::string impact = writeEffectPrefab("impact", 30.0f);
    const std::string table = writeSurfaces("game", impact, "sounds/ping.cue", writeHoleMaterial());
    const auto run = [&](const char* name, bool feedback, float speed, size_t& decals, size_t& effects) {
        {
            entt::registry sim;
            EntityIds::Attach(sim);
            metalWall(sim, {1.0f, 0.0f, 0.0f});
            const entt::entity shot = bullet(sim, {0.0f, 0.0f, 0.0f}, {speed, 0.0f, 0.0f});   // at 30 m/s it hits on the second tick
            if (feedback) {
                auto& f = sim.emplace<WeaponFeedbackComponent>(shot);
                f.muzzlePrefab = flash;
                f.surfaceTable = table;
            }
            CHECK(SceneSerializer::Serialize(sim, (weaponFolder() / name).generic_string()).ok);
        }
        LaunchOptions options;
        options.headless = true;
        options.scenePath = (weaponFolder() / name).generic_string();
        options.maxFrames = 100;
        options.fixedDelta = kTick;
        SimulationHost host(options);
        std::vector<uint64_t> hashes;
        for (int frame = 0; frame < 6; ++frame) {
            host.RunFrames(1);
            hashes.push_back(host.Hash());
        }
        decals = decalsOf(host.Registry()).size();
        const EffectsWorld* world = EffectsWorld::Find(host.Registry());
        effects = world != nullptr ? world->Live() : 0;
        return hashes;
    };
    size_t decals = 0;
    size_t effects = 0;
    const std::vector<uint64_t> with = run("hash_with.scene", true, 30.0f, decals, effects);
    CHECK_MSG(decals == 1 && effects == 2, std::to_string(decals) + " decals, " + std::to_string(effects) + " effects");   // the flash and the hit
    const std::vector<uint64_t> without = run("hash_without.scene", false, 30.0f, decals, effects);
    CHECK(decals == 0 && effects == 0);
    CHECK(with == without);
    const std::vector<uint64_t> faster = run("hash_faster.scene", true, 45.0f, decals, effects);
    CHECK(faster != with);
}

// ---- the decal of a hit (HP4) ----------------------------------------------------------------------------------------------------

void testAHitLeavesADecalOnWhatItStruck() {
    const std::string impact = writeEffectPrefab("impact", 5.0f);
    const std::string hole = writeHoleMaterial();
    const std::string table = writeSurfaces("holes", impact, "sounds/ping.cue", hole);
    const std::string bare = writeSurfaces("bare", "", "", hole);        // a decal is enough: no effect and no cue
    const std::string none = writeSurfaces("none", impact, "sounds/ping.cue");

    const auto fire = [&](const std::string& shotTable, bool impacts, bool feedback, bool trigger, bool zones) {
        entt::registry* sim = new entt::registry;
        EntityIds::Attach(*sim);
        const entt::entity wall = metalWall(*sim, {1.0f, 0.0f, 0.0f});
        if (trigger) sim->get<BoxColliderComponent>(wall).isTrigger = true;
        if (zones) sim->emplace<HitboxSetComponent>(wall);
        const entt::entity shot = bullet(*sim, {0.0f, 0.0f, 0.0f}, {600.0f, 0.0f, 0.0f});
        if (trigger) sim->get<ProjectileComponent>(shot).hitTriggers = true;
        if (feedback) {
            auto& f = sim->emplace<WeaponFeedbackComponent>(shot);
            f.impacts = impacts;
            f.surfaceTable = shotTable;
        }
        shootingTick(*sim, 7);
        return std::unique_ptr<entt::registry>(sim);
    };

    for (const std::string& one : {table, bare}) {
        const auto sim = fire(one, true, true, false, false);
        const std::vector<DecalDraw> draws = decalsOf(*sim);
        CHECK_MSG(draws.size() == 1, one);
        if (draws.size() != 1) continue;
        const glm::vec3 at = glm::vec3(draws[0].model[3]);
        CHECK_MSG(std::fabs(at.x - 0.898f) < 0.001f && std::fabs(at.y) < 0.03f && std::fabs(at.z) < 0.03f, "on the wall's face, off it by the offset: " + std::to_string(at.x));
        CHECK(glm::length(glm::normalize(glm::vec3(draws[0].model[2])) - glm::vec3(-1.0f, 0.0f, 0.0f)) < 1e-3f);
        const bool rides = sim->valid(draws[0].on) && sim->get<TagComponent>(draws[0].on).tag == "Wall";
        CHECK_MSG(rides, "it rides what was struck");
        if (!rides) continue;
        // The wall moves and the hole goes with it.
        sim->get<TransformComponent>(draws[0].on).position.y = 2.0f;
        const std::vector<DecalDraw> moved = decalsOf(*sim);
        CHECK(moved.size() == 1 && std::fabs(glm::vec3(moved[0].model[3]).y - (at.y + 2.0f)) < 1e-4f);
    }
    // No pool at all for a table with no decal (the control), and none for a shot that asks for no impacts, one with no feedback, one that met a trigger, and a surface with hit zones.
    CHECK(DecalPool::Find(*fire(none, true, true, false, false)) == nullptr);
    CHECK(decalsOf(*fire(table, false, true, false, false)).empty());
    CHECK(decalsOf(*fire(table, true, false, false, false)).empty());
    CHECK(decalsOf(*fire(table, true, true, true, false)).empty());
    CHECK(decalsOf(*fire(table, true, true, false, true)).empty());
}

// A hitscan game calls Impact itself: `on` says what the decal sticks to.
void testImpactLeavesADecalForAHitscanGame() {
    const std::string hole = writeHoleMaterial();
    const std::string table = writeSurfaces("hitscan", "", "", hole);
    entt::registry sim;
    EntityIds::Attach(sim);
    const entt::entity wall = metalWall(sim, {1.0f, 0.0f, 0.0f});
    WeaponEffects::ImpactSite site;
    site.point = glm::vec3(0.9f, 0.0f, 0.0f);
    site.normal = glm::vec3(-1.0f, 0.0f, 0.0f);
    site.surface = 1;
    site.table = table;
    WeaponEffects::Impact(sim, site);
    std::vector<DecalDraw> draws = decalsOf(sim);
    CHECK_MSG(draws.size() == 1 && draws[0].on == entt::null, "with nothing named it stays in the world");
    site.on = wall;
    WeaponEffects::Impact(sim, site);
    draws = decalsOf(sim);
    CHECK(draws.size() == 2 && draws[1].on == wall);
}

// ---- the shipped samples (HP9, step 6) -----------------------------------------------------------------------------------------

std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::map<std::string, int> effectTags(const entt::registry& simulation) {
    std::map<std::string, int> out;
    const EffectsWorld* world = EffectsWorld::Find(simulation);
    if (world == nullptr) return out;
    for (auto [entity, tag] : world->Registry().view<TagComponent>().each()) ++out[tag.tag];
    return out;
}

void testTheSampleSurfaceTableAndPrefabsAreWhatTheyShouldBe() {
    SurfaceTable table;
    std::string error;
    CHECK_MSG(SurfaceTable::Parse(slurp("assets/materials/weapons.surfaces"), table, error), error);
    CHECK_EQ(table.Entries().size(), size_t{3});
    for (const SurfaceEntry& entry : table.Entries()) {
        CHECK_MSG(std::filesystem::exists(entry.impactEffect), entry.impactEffect);
        SoundCue cue;
        CHECK_MSG(SoundCue::Parse(slurp(entry.impactCue), entry.impactCue, cue, error), entry.impactCue + ": " + error);
        CHECK(!cue.clips.empty());
        for (const SoundCueClip& clip : cue.clips) CHECK_MSG(std::filesystem::file_size(clip.path) > 44, clip.path);
        // And a bullet hole (HP4): a material that loads, whose picture is there, with an alpha to cut it out of the wall (PNG colour type 6).
        MaterialLibrary materials;
        const MaterialAsset* hole = materials.Get(materials.Acquire(entry.decal));
        CHECK_MSG(hole != nullptr, entry.name + ": " + entry.decal);
        if (hole != nullptr) {
            const std::string picture = slurp(hole->albedoTexturePath);
            CHECK_MSG(picture.size() > 26 && picture[25] == 6, "an RGBA png at " + hole->albedoTexturePath);
        }
        CHECK_MSG(entry.decalSize > 0.0f && entry.decalSize < 1.0f, entry.name);
    }

    entt::registry sim;
    EffectsWorld& effects = EffectsWorld::For(sim);
    for (const char* path : {"assets/prefabs/weapons/muzzle_flash.prefab", "assets/prefabs/weapons/impact_metal.prefab", "assets/prefabs/weapons/impact_dirt.prefab",
                             "assets/prefabs/weapons/impact_concrete.prefab"}) {
        const entt::entity root = effects.Play(path, {});
        CHECK_MSG(root != entt::null, path);
        if (root == entt::null) continue;
        const auto* emitter = effects.Registry().try_get<ParticleEmitterComponent>(root);
        CHECK_MSG(emitter != nullptr, path);
        if (emitter != nullptr) {
            CHECK_MSG(std::filesystem::exists(emitter->texturePath), emitter->texturePath);
            CHECK(!emitter->bursts.empty());
        }
    }
    // The flash is a four-cell atlas played over its life, added to the light behind it, with a light that pulses; the metal hit throws sparks into a cone.
    const entt::entity flash = effects.Play("assets/prefabs/weapons/muzzle_flash.prefab", {});
    if (flash != entt::null) {
        const auto& emitter = effects.Registry().get<ParticleEmitterComponent>(flash);
        CHECK(emitter.atlasColumns == 2 && emitter.atlasRows == 2 && emitter.frameOverLife && emitter.unlit);
        CHECK(emitter.blend == MaterialComponent::BlendMode::Additive);
        CHECK_MSG((effects.Registry().all_of<LightComponent, LightPulseComponent>(flash)), "a light that pulses");
    }
    const entt::entity metal = effects.Play("assets/prefabs/weapons/impact_metal.prefab", {});
    if (metal != entt::null) {
        const auto& emitter = effects.Registry().get<ParticleEmitterComponent>(metal);
        CHECK(emitter.coneAngle == 70.0f && emitter.speedMax > emitter.speedMin && emitter.speedMax == 4.0f);
        CHECK(emitter.direction == EmitterDirection::Spread);
    }
}

void testTheSampleCasingIsAShortBeamThatLasts() {
    entt::registry sim;
    EffectsWorld& effects = EffectsWorld::For(sim);
    const entt::entity casing = effects.Casing("assets/prefabs/weapons/casing.prefab", {}, {}, {});
    CHECK(casing != entt::null);
    if (casing == entt::null) return;
    const auto* beam = effects.Registry().try_get<BeamComponent>(casing);
    CHECK(beam != nullptr && beam->blend == MaterialComponent::BlendMode::Alpha && beam->width < 0.03f);
    if (beam != nullptr) CHECK(glm::distance(beam->start, beam->end) < 0.05f && beam->start.y == 0.0f && beam->end.y == 0.0f);   // lies flat at rest
    for (int i = 0; i < 150; ++i) EffectsWorld::Advance(sim, kTick);
    CHECK(effects.Registry().valid(casing));   // 2.5 s of 3
}

// A light on the struck surface lights none of it (N.L is 0 all over that plane), so a sample impact's flash has to stand off it, on a wall as on a floor. Looked at both right after the
// effect is played, when a layer may draw before the next Advance, and after one.
void testASampleImpactsLightStandsOffTheSurfaceItHit() {
    entt::registry sim;
    size_t lit = 0;
    for (SurfaceId surface : {SurfaceId{1}, SurfaceId{2}, SurfaceId{3}}) {
        for (const glm::vec3& normal : {glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f)}) {
            EffectsWorld::For(sim).Clear();
            WeaponEffects::ImpactSite site;
            site.point = glm::vec3(3.0f, 2.0f, 1.0f);
            site.normal = normal;
            site.surface = surface;
            site.table = "assets/materials/weapons.surfaces";
            CHECK(WeaponEffects::Impact(sim, site) != entt::null);
            for (int advanced = 0; advanced < 2; ++advanced) {
                if (advanced != 0) EffectsWorld::Advance(sim, 0.01f);
                const EffectsWorld& effects = EffectsWorld::For(sim);
                for (const entt::entity light : effects.Lights(8)) {
                    const float off = glm::dot(LightWorldPosition(effects.Registry(), light) - site.point, normal);
                    CHECK_MSG(off > 0.1f, "surface " + std::to_string(surface) + ", " + std::to_string(off) + " m off it, advanced " + std::to_string(advanced));
                    ++lit;
                }
            }
        }
    }
    CHECK_EQ(lit, size_t{4});   // the metal hit's, on the wall and on the floor, twice each: a test with no light would pass empty
}

// A weapon's own table is read by the effects world and kept. The asset watcher says its file changed, and the next hit reads it again.
void testAWeaponsTableIsReadAgainWhenItsFileChanges() {
    const std::string table = writeSurfaces("reload", "", "assets/audio/before.cue");
    entt::registry sim;
    EffectsWorld& effects = EffectsWorld::For(sim);
    CHECK_MSG(!effects.ReloadTable(table), "a table nothing has read is not held");
    WeaponEffects::ImpactSite site;
    site.surface = 1;
    site.table = table;
    WeaponEffects::Impact(sim, site);
    CHECK_MSG(effects.Table(table).Table().Get(1).impactCue == "assets/audio/before.cue", "the first hit read the file");
    writeSurfaces("reload", "", "assets/audio/after.cue");
    CHECK_MSG(effects.Table(table).Table().Get(1).impactCue == "assets/audio/before.cue", "and the table is kept: nothing reads the file again by itself");
    CHECK(effects.ReloadTable(table));
    CHECK_MSG(!effects.ReloadTable("assets/materials/other.surfaces"), "another path is not this table");
    PresentationCueQueue::For(sim).requests.clear();
    WeaponEffects::Impact(sim, site);
    const PresentationCueQueue* queue = PresentationCueQueue::Find(sim);
    CHECK_MSG(queue != nullptr && queue->requests.size() == 1 && queue->requests[0].cue == "assets/audio/after.cue", "the next hit reads the new file");
}

void testTheSampleSceneShootsThreeWalls() {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = "assets/scenes/WeaponEffects.scene";
    options.maxFrames = 1000;
    options.fixedDelta = kTick;
    CHECK_MSG(std::filesystem::exists(options.scenePath), "the sample scene");
    if (!std::filesystem::exists(options.scenePath)) return;
    SimulationHost host(options);
    host.RunFrames(150);
    CHECK_EQ(decalsOf(host.Registry()).size(), size_t{3});   // a hole in each wall, riding it
    for (const DecalDraw& d : decalsOf(host.Registry())) CHECK(d.on != entt::null);
    const std::map<std::string, int> tags = effectTags(host.Registry());
    CHECK_EQ(tags.count("MuzzleFlash") ? tags.at("MuzzleFlash") : 0, 3);
    for (const char* name : {"ImpactMetal", "ImpactDirt", "ImpactConcrete"}) CHECK_MSG(tags.count(name) && tags.at(name) == 1, name);
    std::set<std::string> cues;
    if (const PresentationCueQueue* queue = PresentationCueQueue::Find(host.Registry())) {
        for (const PresentationCueRequest& request : queue->requests) cues.insert(request.cue);
    }
    CHECK_EQ(cues.size(), size_t{3});
    size_t beams = 0;
    for (auto [entity, beam] : host.Registry().view<BeamComponent>().each()) {
        ++beams;
        CHECK_MSG(beam.texturePath.empty() || std::filesystem::exists(beam.texturePath), beam.texturePath);
    }
    CHECK(beams >= 1);
}

// ---- shell casings (HP9) -----------------------------------------------------------------------------------------------------------

void testACasingFliesBouncesAndComesToRest() {
    const std::string prefab = writeCasingPrefab("casing", 30.0f);
    entt::registry sim;
    const uint64_t before = StateHash::Compute(sim);
    EffectsWorld& effects = EffectsWorld::For(sim);
    CasingMotion motion;
    motion.velocity = {1.0f, 2.0f, 0.0f};
    motion.spin = {3.0f, 1.0f, 7.0f};
    motion.floor = -1.0f;
    const entt::entity casing = effects.Casing(prefab, {0.0f, 0.0f, 0.0f}, {0.1f, 0.2f, 0.3f}, motion);
    CHECK(casing != entt::null);
    if (casing == entt::null) return;
    const auto position = [&] { return effects.Registry().get<TransformComponent>(casing).position; };
    const auto rotation = [&] { return effects.Registry().get<TransformComponent>(casing).rotation; };
    CHECK(position() == glm::vec3(0.0f) && rotation() == glm::vec3(0.1f, 0.2f, 0.3f));
    EffectsWorld::Advance(sim, 0.0f);   // no time, no flight
    CHECK(position() == glm::vec3(0.0f));

    EffectsWorld::Advance(sim, kTick);
    CHECK_MSG(position().x > 0.0f && position().y > 0.0f && position().x == position().x, show(position()));
    CHECK(rotation() != glm::vec3(0.1f, 0.2f, 0.3f));   // it tumbles
    float highest = position().y;
    float lowest = position().y;
    bool rose = false;       // after it had come down to the floor, it went up again: a bounce
    bool touched = false;
    for (int i = 0; i < 600; ++i) {
        const float y = position().y;
        EffectsWorld::Advance(sim, kTick);
        highest = std::max(highest, position().y);
        lowest = std::min(lowest, position().y);
        touched = touched || position().y <= motion.floor + motion.radius + 1e-5f;
        rose = rose || (touched && position().y > y + 1e-4f);
    }
    CHECK_MSG(highest > 0.1f, std::to_string(highest));                 // 2 m/s up is about 20 cm
    CHECK_MSG(lowest >= motion.floor + motion.radius - 1e-5f, std::to_string(lowest));   // never through the floor
    CHECK(rose);
    // Come to rest, lying flat (no tilt about x or z), and it stays there.
    CHECK_MSG(test::nearly(position().y, motion.floor + motion.radius, 1e-5f), show(position()));
    CHECK_MSG(rotation().x == 0.0f && rotation().z == 0.0f, show(rotation()));
    const glm::vec3 rest = position();
    const glm::vec3 lying = rotation();
    EffectsWorld::Advance(sim, 0.5f);
    CHECK(position() == rest && rotation() == lying);
    CHECK(StateHash::Compute(sim) == before);   // none of it is the simulation's

    // Without a floor it goes on falling, and it ends with its lifetime.
    CasingMotion falling;
    falling.velocity = {0.0f, 1.0f, 0.0f};
    const entt::entity gone = effects.Casing(writeCasingPrefab("brief", 0.5f), {}, {}, falling);
    for (int i = 0; i < 25; ++i) EffectsWorld::Advance(sim, kTick);
    CHECK(effects.Registry().valid(gone) && effects.Registry().get<TransformComponent>(gone).position.y < -0.3f);
    for (int i = 0; i < 10; ++i) EffectsWorld::Advance(sim, kTick);
    CHECK(!effects.Registry().valid(gone));
}

void testACasingPastItsCapTakesACasingsPlaceInAFullWorld() {
    const std::string brass = writeCasingPrefab("full_brass", 30.0f);
    const std::string hit = writeEffectPrefab("full_hit", 30.0f);
    entt::registry sim;
    EffectsWorld& effects = EffectsWorld::For(sim);
    std::vector<entt::entity> others;
    for (size_t i = 0; i < EffectsWorld::kMaxEffects - EffectsWorld::kMaxCasings; ++i) others.push_back(effects.Play(hit, {}));
    std::vector<entt::entity> casings;
    for (size_t i = 0; i < EffectsWorld::kMaxCasings; ++i) casings.push_back(effects.Casing(brass, {}, {}, {}));
    CHECK_EQ(effects.Live(), EffectsWorld::kMaxEffects);
    CHECK_EQ(effects.Dropped(), uint64_t{0});   // the control: full, and nothing gone yet
    const entt::entity next = effects.Casing(brass, {}, {}, {});
    CHECK_EQ(effects.Live(), EffectsWorld::kMaxEffects);
    CHECK_EQ(effects.Dropped(), uint64_t{1});
    CHECK_MSG(effects.Registry().valid(others.front()), "the oldest effect that is no casing stays");
    CHECK(!effects.Registry().valid(casings[0]) && effects.Registry().valid(casings[1]) && effects.Registry().valid(next));
    // A casing that cannot be had drops nothing.
    CHECK(effects.Casing("no/such/file.prefab", {}, {}, {}) == entt::null);
    CHECK_EQ(effects.Live(), EffectsWorld::kMaxEffects);
    CHECK_EQ(effects.Dropped(), uint64_t{1});
    CHECK(effects.Registry().valid(casings[1]));
    // What is not a casing still takes the oldest of all.
    CHECK(effects.Play(hit, {}) != entt::null);
    CHECK_EQ(effects.Live(), EffectsWorld::kMaxEffects);
    CHECK(!effects.Registry().valid(others.front()));
}

// A full world with fewer than the casings' cap of them: a casing still costs only a casing its place, and with none there it is not made.
void testACasingNeverCostsAHitItsPlaceInAFullWorld() {
    const std::string brass = writeCasingPrefab("never_brass", 30.0f);
    const std::string hit = writeEffectPrefab("never_hit", 30.0f);
    entt::registry sim;
    EffectsWorld& effects = EffectsWorld::For(sim);
    std::vector<entt::entity> hits;
    for (size_t i = 0; i < EffectsWorld::kMaxEffects; ++i) hits.push_back(effects.Play(hit, {}));
    CHECK_EQ(effects.Live(), EffectsWorld::kMaxEffects);
    CHECK_MSG(effects.Casing(brass, {}, {}, {}) == entt::null, "no casing to take the place of: the casing is not made");
    CHECK_EQ(effects.Live(), EffectsWorld::kMaxEffects);
    CHECK_EQ(effects.Dropped(), uint64_t{1});   // it is the casing that was dropped
    CHECK_MSG(effects.Registry().valid(hits.front()), "the oldest hit stays");
    CHECK_EQ(effects.Registry().view<TransformComponent>().size(), EffectsWorld::kMaxEffects);   // and nothing of the casing is left behind

    // One casing among them: the next takes its place, not a hit's.
    entt::registry again;
    EffectsWorld& full = EffectsWorld::For(again);
    std::vector<entt::entity> others;
    for (size_t i = 0; i + 1 < EffectsWorld::kMaxEffects; ++i) others.push_back(full.Play(hit, {}));
    const entt::entity first = full.Casing(brass, {}, {}, {});
    CHECK(first != entt::null);
    CHECK_EQ(full.Live(), EffectsWorld::kMaxEffects);
    CHECK_EQ(full.Dropped(), uint64_t{0});
    const entt::entity second = full.Casing(brass, {}, {}, {});
    CHECK(second != entt::null && full.Registry().valid(second));
    CHECK_EQ(full.Live(), EffectsWorld::kMaxEffects);
    CHECK_EQ(full.Dropped(), uint64_t{1});
    CHECK(!full.Registry().valid(first));
    CHECK_MSG(full.Registry().valid(others.front()), "the oldest hit stays");
}

void testTheOldestCasingIsDroppedPastTheirOwnCap() {
    const std::string prefab = writeCasingPrefab("many_casings", 30.0f);
    entt::registry sim;
    EffectsWorld& effects = EffectsWorld::For(sim);
    const entt::entity other = effects.Play(writeEffectPrefab("kept", 30.0f), {});   // not a casing: casings do not push it out
    std::vector<entt::entity> casings;
    for (size_t i = 0; i < EffectsWorld::kMaxCasings; ++i) casings.push_back(effects.Casing(prefab, {}, {}, {}));
    CHECK_EQ(effects.Live(), EffectsWorld::kMaxCasings + 1);
    CHECK_EQ(effects.Dropped(), uint64_t{0});
    for (int i = 0; i < 3; ++i) casings.push_back(effects.Casing(prefab, {}, {}, {}));
    CHECK_EQ(effects.Live(), EffectsWorld::kMaxCasings + 1);
    CHECK_EQ(effects.Dropped(), uint64_t{3});
    CHECK(effects.Registry().valid(other));
    CHECK(!effects.Registry().valid(casings[0]) && !effects.Registry().valid(casings[2]));
    CHECK(effects.Registry().valid(casings[3]) && effects.Registry().valid(casings.back()));
    CHECK(effects.Casing("no/such/file.prefab", {}, {}, {}) == entt::null);
    CHECK_EQ(effects.Live(), EffectsWorld::kMaxCasings + 1);
}

// The one casing in the effects world (there is at most one in these scenes).
entt::entity theCasing(const entt::registry& sim) {
    const EffectsWorld* world = EffectsWorld::Find(sim);
    if (world == nullptr) return entt::null;
    return world->Registry().view<BeamComponent, TransformComponent>().front();
}

void testAShotThrowsACasingFromItsPort() {
    const std::string prefab = writeCasingPrefab("thrown", 30.0f);
    const auto fire = [&](const glm::vec3& velocity, bool shooterBox) {
        auto sim = std::make_unique<entt::registry>();
        EntityIds::Attach(*sim);
        const entt::entity floor = place(*sim, "Floor", {0.0f, -2.0f, 0.0f});
        sim->emplace<BoxColliderComponent>(floor).size = glm::vec3(20.0f, 1.0f, 20.0f);   // its top at -1.5
        const entt::entity shot = bullet(*sim, {0.0f, 0.0f, 0.0f}, velocity);
        if (shooterBox) {
            // The shooter, under the port: it is not the floor the casing lands on.
            const entt::entity shooter = place(*sim, "Shooter", {0.0f, -0.6f, 0.25f});
            sim->emplace<BoxColliderComponent>(shooter).size = glm::vec3(1.0f, 0.5f, 1.0f);
            sim->get<ProjectileComponent>(shot).owner.id = EntityIds::Assign(*sim, shooter);
        }
        auto& feedback = sim->emplace<WeaponFeedbackComponent>(shot);
        feedback.casingPrefab = prefab;
        feedback.casingOffset = {0.2f, 0.1f, -0.3f};     // right, up, forward
        feedback.casingVelocity = {1.0f, 0.5f, 0.0f};
        return sim;
    };

    // Firing along -Z, right is +X; the port is 0.2 right, 0.1 up and 0.3 back.
    const auto ahead = fire({0.0f, 0.0f, -10.0f}, false);
    shootingTick(*ahead, 0);
    const EffectsWorld* world = EffectsWorld::Find(*ahead);
    CHECK(world != nullptr && world->Live() == 1);
    const entt::entity casing = theCasing(*ahead);
    CHECK(casing != entt::null);
    if (casing == entt::null) return;
    const glm::vec3 port(0.2f, 0.1f, 0.3f);
    CHECK_MSG(nearVec(world->Registry().get<TransformComponent>(casing).position, port, 1e-5f), show(world->Registry().get<TransformComponent>(casing).position));
    shootingTick(*ahead, 1);
    CHECK_EQ(world->Live(), size_t{1});   // once a shot

    EffectsWorld::Advance(*ahead, kTick);
    const glm::vec3 moved = world->Registry().get<TransformComponent>(casing).position - port;
    CHECK_MSG(moved.x > 0.0f && std::fabs(moved.x - 1.0f * kTick) < 0.25f * kTick, show(moved));   // out to the right, varied by up to a fifth
    CHECK_MSG(moved.y > 0.0f, show(moved));
    for (int i = 0; i < 300; ++i) EffectsWorld::Advance(*ahead, kTick);
    CHECK_MSG(std::fabs(world->Registry().get<TransformComponent>(casing).position.y - (-1.5f + CasingMotion{}.radius)) < 1e-4f, show(world->Registry().get<TransformComponent>(casing).position));

    // Firing along +X, right is +Z and back is -X.
    const auto east = fire({10.0f, 0.0f, 0.0f}, false);
    shootingTick(*east, 0);
    const entt::entity eastward = theCasing(*east);
    CHECK(eastward != entt::null);
    if (eastward != entt::null) {
        const glm::vec3 at = EffectsWorld::Find(*east)->Registry().get<TransformComponent>(eastward).position;
        CHECK_MSG(nearVec(at, {-0.3f, 0.1f, 0.2f}, 1e-5f), show(at));
    }

    // The shooter's own box, under the port, is not the floor.
    const auto owned = fire({0.0f, 0.0f, -10.0f}, true);
    shootingTick(*owned, 0);
    for (int i = 0; i < 300; ++i) EffectsWorld::Advance(*owned, kTick);
    const entt::entity dropped = theCasing(*owned);
    CHECK(dropped != entt::null);
    if (dropped != entt::null) {
        const glm::vec3 at = EffectsWorld::Find(*owned)->Registry().get<TransformComponent>(dropped).position;
        CHECK_MSG(std::fabs(at.y - (-1.5f + CasingMotion{}.radius)) < 1e-4f, show(at));
    }

    // A scene that stands on the world ground plane, with no floor of its own, catches them on it.
    entt::registry planed;
    planed.ctx().emplace<PhysicsSettings>().hasGroundPlane = true;
    planed.ctx().get<PhysicsSettings>().groundPlaneY = -0.5f;
    WeaponEffects::EjectSite onPlane;
    onPlane.prefab = prefab;
    const entt::entity planted = WeaponEffects::Eject(planed, onPlane);
    for (int i = 0; i < 300; ++i) EffectsWorld::Advance(planed, kTick);
    CHECK(planted != entt::null && test::nearly(EffectsWorld::Find(planed)->Registry().get<TransformComponent>(planted).position.y, -0.5f + CasingMotion{}.radius, 1e-4f));

    // Two shots are thrown differently (their own keys), and the same shot the same.
    const auto velocityAfter = [&](uint64_t key) {
        entt::registry sim;
        WeaponEffects::EjectSite site;
        site.prefab = prefab;
        site.key = key;
        const entt::entity e = WeaponEffects::Eject(sim, site);
        CHECK(e != entt::null);
        EffectsWorld::Advance(sim, kTick);
        return e != entt::null ? EffectsWorld::Find(sim)->Registry().get<TransformComponent>(e).position : glm::vec3(0.0f);
    };
    CHECK(velocityAfter(1) == velocityAfter(1));
    CHECK(velocityAfter(1) != velocityAfter(2));
    entt::registry none;
    CHECK(WeaponEffects::Eject(none, {}) == entt::null);
    CHECK(EffectsWorld::Find(none) == nullptr);
}

void testTheCasingSettingsAreSavedAndLoaded() {
    entt::registry sim;
    const entt::entity shot = bullet(sim, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    sim.emplace<WeaponFeedbackComponent>(shot);
    CHECK(SceneSerializer::SerializeToString(sim).find("Casing") == std::string::npos);   // nothing new without one
    auto& feedback = sim.get<WeaponFeedbackComponent>(shot);
    feedback.casingPrefab = "assets/prefabs/weapons/casing.prefab";
    feedback.casingOffset = {0.5f, 0.25f, -1.0f};
    feedback.casingVelocity = {3.0f, 2.0f, 1.0f};
    entt::registry again;
    CHECK(SceneSerializer::DeserializeFromString(again, SceneSerializer::SerializeToString(sim)).ok);
    size_t read = 0;
    for (auto [e, f] : again.view<WeaponFeedbackComponent>().each()) {
        ++read;
        CHECK(f.casingPrefab == feedback.casingPrefab && f.casingOffset == feedback.casingOffset && f.casingVelocity == feedback.casingVelocity);
    }
    CHECK_EQ(read, size_t{1});
}

void runTests() {
    const ::test::OwnTempFolder ownTemp("weaponfx");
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
    testAReplacedSceneShowsNoEffectsBeforeTheNextAdvance();
    testEveryEffectHasItsOwnSeedAndTheSameRunTheSameOnes();
    testAnEffectFollowsItsTarget();
    testATracerEffectTravelsAndEnds();
    testATracerNearerThanAFramesTravelIsSeenOnce();
    testTheRendererReadsBothWorlds();
    testAPulseFadesALightToNothingOverItsDuration();
    testTheCosmeticLightsAreTheLiveOnesNewestFirst();
    testTheRotationStandsPlusYOnTheDirection();
    testAShotFlashesOnceWhereItLeaves();
    testAHitPlaysTheSurfacesEffectAndItsCue();
    testTheGlueMovesNoHashAndTouchesNoSimulationStream();
    testATrailNeverReachesPastWhereItsLegBegan();
    testTheTickCallsTheGlue();
    testAHeadlessRunWithEffectsAndDecalsHashesAsWithout();
    testAHitLeavesADecalOnWhatItStruck();
    testImpactLeavesADecalForAHitscanGame();
    testTheSampleSurfaceTableAndPrefabsAreWhatTheyShouldBe();
    testASampleImpactsLightStandsOffTheSurfaceItHit();
    testTheSampleSceneShootsThreeWalls();
    testAWeaponsTableIsReadAgainWhenItsFileChanges();
    testACasingFliesBouncesAndComesToRest();
    testTheOldestCasingIsDroppedPastTheirOwnCap();
    testACasingPastItsCapTakesACasingsPlaceInAFullWorld();
    testACasingNeverCostsAHitItsPlaceInAFullWorld();
    testAShotThrowsACasingFromItsPort();
    testTheCasingSettingsAreSavedAndLoaded();
    testTheSampleCasingIsAShortBeamThatLasts();
}

} // namespace

TEST_MAIN("test_weaponfx", 420)

// THE WEAPON EFFECTS KIT (HP9): the beam (core/Beam.hpp), the effects world (core/EffectsWorld.hpp), the glue from a hit to the surface table (core/WeaponEffects.hpp) and the sample assets.
//
// Everything here is CPU: the geometry, what is gathered for the particle pass, the codec, the lifetimes and the isolation of the effects from the state hash. That the beam reaches the screen
// is test_gpupass's.

#include "TestHarness.hpp"

#include "core/Beam.hpp"
#include "core/Components.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/RenderSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "renderer/Frustum.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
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
}

} // namespace

TEST_MAIN("test_weaponfx", 76)

// The speed suite: what the simulation did, counted, so that a workload that moved can be told from
// a machine that was slow. Counts are asserted; milliseconds are never (tools/speed.py records those
// per machine and only warns).
//
// SimCounts (core/SimCounts.hpp) first: the hand-counted scenes, gauges against flows, and the claim
// that an unasked-for run is the run it always was.

#include "TestHarness.hpp"

#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/Components.hpp"
#include "core/GpuTimings.hpp"
#include "core/ParticleSystem.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/RunReport.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SimCounts.hpp"
#include "core/TransformSystem.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

constexpr float kDt = 1.0f / 60.0f;

entt::entity addStaticBox(entt::registry& registry, glm::vec3 position, glm::vec3 size) {
    const auto entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = position;
    registry.emplace<BoxColliderComponent>(entity).size = size;
    return entity;
}

entt::entity addBox(entt::registry& registry, glm::vec3 position) {
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    registry.emplace<RigidBodyComponent>(entity);
    registry.emplace<BoxColliderComponent>(entity);
    return entity;
}

entt::entity addSphere(entt::registry& registry, glm::vec3 position, float radius) {
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    registry.emplace<RigidBodyComponent>(entity);
    registry.emplace<SphereColliderComponent>(entity).radius = radius;
    return entity;
}

// Three static slabs far apart; a sphere resting on each of the first two; a sleeping box on the
// third; and a distance joint from the second sphere to a point in the world. Every number below is
// counted from this construction, not read off a run.
struct HandCounted {
    entt::registry registry;
    entt::entity firstSphere{entt::null};
    entt::entity secondSphere{entt::null};
    entt::entity sleeper{entt::null};
};

void buildHandCounted(HandCounted& scene) {
    auto& registry = scene.registry;
    addStaticBox(registry, glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(10.0f, 1.0f, 10.0f));
    addStaticBox(registry, glm::vec3(30.0f, 0.0f, 0.0f), glm::vec3(10.0f, 1.0f, 10.0f));
    addStaticBox(registry, glm::vec3(60.0f, 0.0f, 0.0f), glm::vec3(10.0f, 1.0f, 10.0f));

    // Bottom at y = 0.5, the top of the slab: touching, and gravity presses it in during the step.
    scene.firstSphere = addSphere(registry, glm::vec3(0.0f, 1.0f, 0.0f), 0.5f);
    scene.secondSphere = addSphere(registry, glm::vec3(30.0f, 1.0f, 0.0f), 0.5f);

    scene.sleeper = addBox(registry, glm::vec3(60.0f, 1.0f, 0.0f));
    auto& body = registry.get<RigidBodyComponent>(scene.sleeper);
    body.isSleeping = true;
    body.sleepPosition = glm::vec3(60.0f, 1.0f, 0.0f);

    auto& joint = registry.emplace<JointComponent>(scene.secondSphere);
    joint.type = JointComponent::Type::Distance;
    joint.connectedBody = entt::null;
    joint.connectedAnchor = glm::vec3(30.0f, 4.0f, 0.0f);
    joint.distance = 3.0f;
}

void testAHandCountedSceneGivesTheCountsAHandCountGives() {
    // Fails under: a counter that is never written (every field zero), or written at the wrong point (a gauge taken
    // before the gather, a pair count taken before the sweep).
    HandCounted scene;
    buildHandCounted(scene);
    auto& sim = scene.registry.ctx().emplace<SimCounts>();

    PhysicsSystem::Update(scene.registry, kDt);

    CHECK_EQ(sim.colliders, 6u);          // 3 slabs, 2 spheres, 1 box
    CHECK_EQ(sim.staticBodies, 3u);       // the slabs have no rigid body
    CHECK_EQ(sim.kinematicBodies, 0u);
    CHECK_EQ(sim.awakeBodies, 2u);        // the two spheres
    CHECK_EQ(sim.sleepingBodies, 1u);     // the box that was put to sleep
    // Overlapping bounds, by hand: sphere 1 with slab 1, sphere 2 with slab 2, the sleeper with slab 3. The slabs are
    // thirty units apart, and two immovable bodies never form a pair. A sleeper still pairs (its contact is reported, it
    // only does not respond), so it is counted.
    CHECK_EQ(sim.broadphasePairs, 3u);
    CHECK_EQ(sim.contactPoints, 2u);      // one point for each sphere on its slab; the sleeper has no response
    CHECK_EQ(sim.triggerOverlaps, 0u);
    CHECK_EQ(sim.joints, 1u);
    CHECK_EQ(sim.physicsSteps, 1u);
}

void testATriggerOverlapIsCountedAndAKinematicBodyIsNamed() {
    entt::registry registry;
    auto& sim = registry.ctx().emplace<SimCounts>();

    // A trigger volume with a body inside it, and a kinematic platform far away.
    const auto volume = registry.create();
    registry.emplace<TransformComponent>(volume).position = glm::vec3(0.0f, 0.0f, 0.0f);
    auto& box = registry.emplace<BoxColliderComponent>(volume);
    box.size = glm::vec3(4.0f);
    box.isTrigger = true;
    const auto visitor = addSphere(registry, glm::vec3(0.0f), 0.5f);
    registry.get<RigidBodyComponent>(visitor).useGravity = false;

    const auto platform = addBox(registry, glm::vec3(50.0f, 0.0f, 0.0f));
    registry.get<RigidBodyComponent>(platform).isKinematic = true;

    PhysicsSystem::Update(registry, kDt);

    CHECK_EQ(sim.colliders, 3u);
    CHECK_EQ(sim.staticBodies, 1u);       // the trigger volume has no rigid body
    CHECK_EQ(sim.kinematicBodies, 1u);
    CHECK_EQ(sim.awakeBodies, 1u);
    CHECK_EQ(sim.triggerOverlaps, 1u);
    CHECK_EQ(sim.contactPoints, 0u);      // a trigger reports the overlap and lets the body pass
}

void testAStepWithNothingToSolveStillReportsWhatItKnew() {
    // The pendulum: one static anchor and a bob with a joint and no collider. One collider is fewer than two, so there is
    // no sweep; the joint is still built and solved. Fails under: a count written only after the early-out.
    entt::registry registry;
    auto& sim = registry.ctx().emplace<SimCounts>();

    const auto anchor = addStaticBox(registry, glm::vec3(0.0f, 10.0f, 0.0f), glm::vec3(1.0f));
    const auto bob = registry.create();
    registry.emplace<TransformComponent>(bob).position = glm::vec3(2.0f, 10.0f, 0.0f);
    registry.emplace<RigidBodyComponent>(bob);
    auto& joint = registry.emplace<JointComponent>(bob);
    joint.type = JointComponent::Type::Distance;
    joint.connectedBody = anchor;
    joint.distance = 2.0f;

    PhysicsSystem::Update(registry, kDt);

    CHECK_EQ(sim.colliders, 1u);
    CHECK_EQ(sim.staticBodies, 1u);
    CHECK_EQ(sim.joints, 1u);
    CHECK_EQ(sim.broadphasePairs, 0u);
    CHECK_EQ(sim.physicsSteps, 1u);

    // And a scene with no joint and nothing touching, which takes the "nothing to solve" return itself.
    entt::registry quiet;
    auto& quietSim = quiet.ctx().emplace<SimCounts>();
    addStaticBox(quiet, glm::vec3(0.0f), glm::vec3(1.0f));
    addSphere(quiet, glm::vec3(0.0f, 50.0f, 0.0f), 0.5f);
    PhysicsSystem::Update(quiet, kDt);
    CHECK_EQ(quietSim.colliders, 2u);
    CHECK_EQ(quietSim.awakeBodies, 1u);
    CHECK_EQ(quietSim.broadphasePairs, 0u);
    CHECK_EQ(quietSim.contactPoints, 0u);
    CHECK_EQ(quietSim.joints, 0u);
    CHECK_EQ(quietSim.physicsSteps, 1u);
}

void testAZeroDeltaWritesNothing() {
    // The early exit at the top of Update, before anything has been looked at. Fails under: physicsSteps counted
    // before the delta check, or a gauge assigned from an empty gather.
    HandCounted scene;
    buildHandCounted(scene);
    auto& sim = scene.registry.ctx().emplace<SimCounts>();

    PhysicsSystem::Update(scene.registry, 0.0f);
    CHECK_MSG(sim == SimCounts{}, "a call with a delta of zero leaves every field at zero");
    PhysicsSystem::Update(scene.registry, -1.0f);
    CHECK_MSG(sim == SimCounts{}, "and so does a negative one");
}

void testGaugesAssignAndFlowsSumAndResetClears() {
    // Two physics steps and two transform passes without a Reset in between. The flows are the sums of what each call did
    // alone; the gauges are the last call's, which the scene makes different from the first by removing a body between them.
    // Fails under: a gauge that adds (colliders would read the sum), a flow that assigns (the last call's value alone).
    //
    // What each call gives ALONE, from a reference run with a Reset between them. The build is deterministic, so a second
    // registry built the same way and stepped the same way is in the same state at each call.
    SimCounts firstAlone;
    SimCounts secondAlone;
    {
        HandCounted reference;
        buildHandCounted(reference);
        auto& sim = reference.registry.ctx().emplace<SimCounts>();
        PhysicsSystem::Update(reference.registry, kDt);
        firstAlone = sim;
        reference.registry.destroy(reference.firstSphere);
        sim.Reset();
        PhysicsSystem::Update(reference.registry, kDt);
        secondAlone = sim;
    }

    HandCounted twice;
    buildHandCounted(twice);
    auto& total = twice.registry.ctx().emplace<SimCounts>();
    PhysicsSystem::Update(twice.registry, kDt);
    twice.registry.destroy(twice.firstSphere);
    PhysicsSystem::Update(twice.registry, kDt);

    CHECK_EQ(total.physicsSteps, 2u);
    CHECK_EQ(total.broadphasePairs, firstAlone.broadphasePairs + secondAlone.broadphasePairs);
    CHECK_EQ(total.contactPoints, firstAlone.contactPoints + secondAlone.contactPoints);
    CHECK_MSG(secondAlone.broadphasePairs < firstAlone.broadphasePairs,
              "the scene was made so the two calls differ (a sphere and its pair are gone)");
    CHECK_EQ(total.colliders, secondAlone.colliders);
    CHECK_EQ(total.colliders, 5u);
    CHECK_EQ(total.awakeBodies, secondAlone.awakeBodies);
    CHECK_EQ(total.awakeBodies, 1u);

    // Two transform passes: the flows are sums, and there is no gauge in them.
    entt::registry registry;
    auto& counts = registry.ctx().emplace<SimCounts>();
    const auto parent = registry.create();
    registry.emplace<TransformComponent>(parent);
    for (int i = 0; i < 2; ++i) {
        const auto child = registry.create();
        registry.emplace<TransformComponent>(child);
        registry.emplace<HierarchyComponent>(child, parent);
    }
    for (int i = 0; i < 3; ++i) registry.emplace<TransformComponent>(registry.create());
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_EQ(counts.transformPasses, 1u);
    CHECK_EQ(counts.transformsResolved, 6u);  // a parent, two children and three roots: each composed once
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_EQ(counts.transformPasses, 2u);
    CHECK_EQ(counts.transformsResolved, 12u);

    total.Reset();
    counts.Reset();
    CHECK_MSG(total == SimCounts{} && counts == SimCounts{}, "Reset puts every field back to zero");
}

void testParticlesAreGaugesAndScriptsAreAFlow() {
    // Fails under: an emitter count or a live count that adds across calls (30 where 20 is alive), a script counted that
    // did not run (a disabled one, one whose name resolves to nothing).
    entt::registry registry;
    auto& sim = registry.ctx().emplace<SimCounts>();

    const auto fountain = registry.create();
    registry.emplace<TransformComponent>(fountain);
    auto& emitter = registry.emplace<ParticleEmitterComponent>(fountain);
    emitter.maxParticles = 64;
    emitter.emitRate = 100.0f;
    emitter.particleLifetime = 5.0f;

    ParticleSystem::Update(registry, 0.1f);
    CHECK_EQ(sim.particleEmitters, 1u);
    CHECK_EQ(sim.particlesLive, 10u);     // a hundred a second for a tenth of one
    ParticleSystem::Update(registry, 0.1f);
    CHECK_EQ(sim.particleEmitters, 1u);
    CHECK_MSG(sim.particlesLive == 20u, "the second call says what is alive now (20), not 10 more than before it");

    ScriptEngine::RegisterBuiltInScripts();
    const auto addScript = [&](const char* name, bool enabled) {
        const auto entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        auto& script = registry.emplace<ScriptComponent>(entity);
        script.scriptName = name;
        script.isEnabled = enabled;
    };
    addScript("SpinnerScript", true);
    addScript("RotatorScript", true);
    addScript("RotatorScript", false);          // disabled: not run
    addScript("NoSuchScriptAnywhere", true);    // resolves to nothing: not run
    sim.Reset();
    ScriptEngine::Update(registry, kDt);
    CHECK_EQ(sim.scriptsRun, 2u);
    ScriptEngine::Update(registry, kDt);
    CHECK_EQ(sim.scriptsRun, 4u);               // a flow: two ticks, two scripts each
}

uint64_t foldBodies(entt::registry& registry) {
    uint64_t hash = 1469598103934665603ull;
    const auto mix = [&](const void* data, size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < size; ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
    };
    for (auto [entity, transform, body] : registry.view<TransformComponent, RigidBodyComponent>().each()) {
        (void)entity;
        mix(&transform.position, sizeof(transform.position));
        mix(&transform.rotation, sizeof(transform.rotation));
        mix(&body.velocity, sizeof(body.velocity));
        mix(&body.angularVelocity, sizeof(body.angularVelocity));
        mix(&body.isSleeping, sizeof(body.isSleeping));
    }
    return hash;
}

void testNothingIsWrittenWhenNobodyAsked() {
    // No SimCounts in the context: no system adds one, and the registry's context is what it was.
    HandCounted scene;
    buildHandCounted(scene);

    PhysicsSystem::Update(scene.registry, kDt);
    TransformSystem::UpdateWorldTransforms(scene.registry);
    ParticleSystem::Update(scene.registry, kDt);
    AnimationLibrary library;
    AnimationSystem::Advance(scene.registry, library, kDt);
    AnimationSystem::EvaluatePoses(scene.registry, library);
    ScriptEngine::Update(scene.registry, kDt);
    CHECK_MSG(scene.registry.ctx().find<SimCounts>() == nullptr,
              "no system emplaces SimCounts: asking is the caller's act");

    // And asking changes no result: 120 physics steps of the same scene, with and without it, to the bit.
    const auto run = [](bool asked) {
        HandCounted run;
        buildHandCounted(run);
        // A pile as well, so that the solver, the sleep rule and the joint all have something to do.
        for (int i = 0; i < 6; ++i) addBox(run.registry, glm::vec3(0.1f * static_cast<float>(i), 1.5f + 1.2f * static_cast<float>(i), 0.0f));
        if (asked) run.registry.ctx().emplace<SimCounts>();
        for (int i = 0; i < 120; ++i) PhysicsSystem::Update(run.registry, kDt);
        return foldBodies(run.registry);
    };
    CHECK_MSG(run(false) == run(true), "120 steps leave the same bits in every body with SimCounts present");
}

// ---- The text of a --frames run ------------------------------------------------------------------------------------------
//
// The blocks used to be printed in line by SupersonicApp::Run, where nothing could look at their wording without a device and a
// window. They are pure functions now, and these expected strings are the text the in-line code printed (the [Profiler] and
// [Counts] ones were checked against a real run of the engine before the move), plus the rows this card adds.

RenderSystem::Stats statsOf(uint32_t drawn, uint32_t drawCalls, uint32_t particles, uint32_t shadowDrawn, uint32_t dropped) {
    RenderSystem::Stats stats;
    stats.drawn = drawn;
    stats.drawCalls = drawCalls;
    stats.particlesDrawn = particles;
    stats.shadowDrawn = shadowDrawn;
    stats.dropped = dropped;
    return stats;
}

void testTheCountsBlockIsTheOldTextAndNamesDroppedDraws() {
    // Five frames. "Drawables culled" is zero all run and left out, as it always was. The median of an even or odd count is
    // the element at size/2 of the sorted column (an upper median for an even count), which is what nth_element picked.
    const std::vector<RenderSystem::Stats> frames = {
        statsOf(9, 11, 5, 36, 0), statsOf(9, 11, 10, 48, 0), statsOf(9, 11, 5, 36, 0),
        statsOf(9, 11, 5, 36, 0), statsOf(9, 11, 5, 36, 0)};
    CHECK_MSG(RunReport::FormatCountsBlock(frames) ==
                  "[Counts] Per frame over 5 frame(s), median and worst:\n"
                  "  Drawables drawn: 9 (worst 9)\n"
                  "  Draw calls: 11 (worst 11)\n"
                  "  Particles: 5 (worst 10)\n"
                  "  Shadow casters: 36 (worst 48)\n",
              RunReport::FormatCountsBlock(frames));

    // The refusal counter. Zero all run: no row, which is the normal case and why a parser must not read a missing row as
    // anything until it has seen a row that is always there ("Drawables drawn").
    CHECK_MSG(RunReport::FormatCountsBlock(frames).find("Dropped draws") == std::string::npos,
              "a run that dropped nothing prints no 'Dropped draws' row");

    // One frame in five refused three draws: the median is still zero and the worst is not, so the row appears, and a
    // draw the renderer declined to make is something a script can assert on.
    std::vector<RenderSystem::Stats> refused = frames;
    refused[2].dropped = 3;
    const std::string text = RunReport::FormatCountsBlock(refused);
    CHECK_MSG(text.find("  Dropped draws: 0 (worst 3)\n") != std::string::npos, text);
    CHECK_MSG(text.rfind("  Dropped draws") > text.rfind("  Shadow casters"),
              "the new row comes last, so the rows a parser already reads keep their places");

    CHECK_MSG(RunReport::FormatCountsBlock({}).empty(), "no samples, no block (the old code printed none either)");
}

void testTheSimBlockPrintsMedianAndWorstPerField() {
    std::vector<SimCounts> frames(3);
    for (size_t i = 0; i < frames.size(); ++i) {
        frames[i].colliders = 6;
        frames[i].physicsSteps = 1;
        frames[i].transformPasses = 2;
        frames[i].transformsResolved = 40;
    }
    frames[0].broadphasePairs = 3;
    frames[1].broadphasePairs = 5;
    frames[2].broadphasePairs = 4;
    frames[1].transformsResolved = 41;

    const std::string text = RunReport::FormatSimBlock(frames);
    CHECK_MSG(text ==
                  "[Sim] Per frame over 3 frame(s), median and worst:\n"
                  "  Colliders: 6 (worst 6)\n"
                  "  Physics steps: 1 (worst 1)\n"
                  "  Broadphase pairs: 4 (worst 5)\n"
                  "  Transform passes: 2 (worst 2)\n"
                  "  Transforms resolved: 40 (worst 41)\n",
              text);
    CHECK_MSG(RunReport::FormatSimBlock({}).empty(), "no samples, no block");
}

void testTheProfilerBlockKeepsItsWordingAndItsSkipRule() {
    using Sample = std::array<double, Profiler::kZoneCount>;
    std::vector<Sample> frames(3, Sample{});
    const auto physics = static_cast<size_t>(ProfileZone::Physics);
    const auto audio = static_cast<size_t>(ProfileZone::Audio);
    const auto scripts = static_cast<size_t>(ProfileZone::Scripts);
    frames[0][physics] = 0.5;
    frames[1][physics] = 0.25;
    frames[2][physics] = 0.125;
    frames[1][audio] = 0.004;     // under both thresholds: left out
    frames[2][scripts] = 0.25;    // a median of zero but a worst of a quarter of a millisecond: kept, on frame 3

    const std::string text = RunReport::FormatProfilerBlock(frames, "release");
    CHECK_MSG(text ==
                  "[Profiler] CPU cost per frame over 3 frame(s), median and worst (release):\n"
                  "  Physics: 0.25 ms (worst 0.5 on frame 1)\n"
                  "  Scripts: 0 ms (worst 0.25 on frame 3)\n",
              text);
}

void testTheGpuBlockHasARowPerZone() {
    std::vector<GpuTimings> frames;
    for (uint64_t frame = 3; frame <= 5; ++frame) {
        GpuTimings timings;
        timings.valid = true;
        timings.frame = frame;
        timings.ms[static_cast<size_t>(GpuZone::Shadow)] = 0.25f;
        timings.ms[static_cast<size_t>(GpuZone::Scene)] = 1.0f * static_cast<float>(frame);
        timings.ms[static_cast<size_t>(GpuZone::Total)] = 2.0f * static_cast<float>(frame);
        frames.push_back(timings);
    }
    GpuTimings unread;                       // a frame whose read did not come back: not part of any median
    unread.ms[static_cast<size_t>(GpuZone::Scene)] = 1000.0f;
    frames.push_back(unread);

    const std::string text = RunReport::FormatGpuBlock(frames, "");
    CHECK_MSG(text ==
                  "[Gpu] GPU time per frame over 3 frame(s) with a timestamp read, median and worst:\n"
                  "  Shadow: 0.25 ms (worst 0.25 on frame 3)\n"
                  "  Scene: 4 ms (worst 5 on frame 5)\n"
                  "  Post: 0 ms (worst 0 on frame 3)\n"
                  "  Overlay: 0 ms (worst 0 on frame 3)\n"
                  "  UI: 0 ms (worst 0 on frame 3)\n"
                  "  Total: 8 ms (worst 10 on frame 5)\n",
              text);

    // Nothing read: the block says so, and says why when it was told.
    const std::string none = RunReport::FormatGpuBlock({unread}, "the queue family has no timestamp bits");
    CHECK_MSG(none == "[Gpu] No GPU timestamp was read: the queue family has no timestamp bits\n", none);
    CHECK_MSG(RunReport::FormatGpuBlock({}, "").rfind("[Gpu] No GPU timestamp was read", 0) == 0,
              "an empty run says it read nothing rather than printing an empty table");
}

void testTicksBecomeMillisecondsMaskedToTheValidBits() {
    // A counter of 36 valid bits wraps every 2^36 ticks. The caller subtracts the two stamps in 64-bit arithmetic, which
    // wraps at 2^64, and the mask puts the difference back into the counter's own modulus: a wrapped counter gives the small
    // difference and not a number near 2^64. Fails under: a conversion that does not mask.
    const uint64_t wrapAt36 = uint64_t{1} << 36;
    const uint64_t before = wrapAt36 - 100;
    const uint64_t after = 50;                       // the counter wrapped between the two stamps
    const float ms = TicksToMs(after - before, 36, 1000.0f);   // 150 ticks of a microsecond each
    CHECK_NEAR(ms, 0.15f);

    CHECK_NEAR(TicksToMs(1000000u, 64, 1.0f), 1.0f);           // a million nanoseconds
    CHECK_NEAR(TicksToMs(2000000u, 64, 10.0f), 20.0f);         // a period of ten nanoseconds
    const float wide = TicksToMs(uint64_t{1} << 40, 64, 1.0f);   // 64 valid bits: no mask, and no shift by 64 to make one
    CHECK_MSG(wide > 1099000.0f && wide < 1100000.0f, std::to_string(wide));   // 2^40 ns, in ms
    CHECK_MSG(TicksToMs(1000u, 0, 1.0f) < 0.0f, "zero valid bits means the queue cannot stamp: invalid, never zero");
    CHECK_MSG(TicksToMs(1000u, 36, 0.0f) < 0.0f, "and a period of zero is no clock");
}

void testTheRingReturnsFrameNMinusTwoAndNeverTwiceAndNeverAnUnwrittenSlot() {
    // Two frames in flight: frame N uses slot N % 2, and when its slot comes round the results in it are those of frame
    // N - 2. The read is at the top of DrawFrame and the write at the end of a recording that happened.
    GpuTimerRing ring;
    uint64_t frame = 0;
    CHECK_MSG(!ring.Take(0, frame), "nothing has been written: the first two frames read nothing");
    ring.Wrote(0, 0);
    CHECK_MSG(!ring.Take(1, frame), "slot 1 has not been written either");
    ring.Wrote(1, 1);

    CHECK(ring.Take(0, frame));
    CHECK_EQ(frame, uint64_t{0});                       // frame 2's read is of frame 0
    ring.Wrote(0, 2);
    CHECK(ring.Take(1, frame));
    CHECK_EQ(frame, uint64_t{1});                       // frame 3's read is of frame 1
    ring.Wrote(1, 3);

    CHECK_MSG(ring.Take(0, frame) && frame == 2, "frame 4 reads frame 2");
    // Frame 4 returns before it records (an out-of-date swapchain): it never calls Wrote. The slot was consumed, so the
    // next visit to it finds nothing instead of re-reading frame 2's results as if they were frame 4's.
    CHECK_MSG(!ring.Take(0, frame), "the same slot read twice is invalid the second time");
    CHECK(ring.Take(1, frame));
    CHECK_EQ(frame, uint64_t{3});
    ring.Wrote(1, 5);

    CHECK_MSG(!ring.Take(0, frame), "a slot whose recording was skipped by an early return reads as invalid");
    ring.Wrote(0, 6);
    CHECK(ring.Take(1, frame));
    CHECK_EQ(frame, uint64_t{5});

    // A reset puts the ring back to knowing nothing (a swapchain rebuild drops the pools along with everything else).
    ring.Wrote(0, 8);
    ring.Clear();
    CHECK_MSG(!ring.Take(0, frame), "a cleared ring reads nothing");
}

} // namespace

static void runTests() {
    testAHandCountedSceneGivesTheCountsAHandCountGives();
    testATriggerOverlapIsCountedAndAKinematicBodyIsNamed();
    testAStepWithNothingToSolveStillReportsWhatItKnew();
    testAZeroDeltaWritesNothing();
    testGaugesAssignAndFlowsSumAndResetClears();
    testParticlesAreGaugesAndScriptsAreAFlow();
    testNothingIsWrittenWhenNobodyAsked();
    testTheCountsBlockIsTheOldTextAndNamesDroppedDraws();
    testTheSimBlockPrintsMedianAndWorstPerField();
    testTheProfilerBlockKeepsItsWordingAndItsSkipRule();
    testTheGpuBlockHasARowPerZone();
    testTicksBecomeMillisecondsMaskedToTheValidBits();
    testTheRingReturnsFrameNMinusTwoAndNeverTwiceAndNeverAnUnwrittenSlot();
}

TEST_MAIN("test_speed", 40)

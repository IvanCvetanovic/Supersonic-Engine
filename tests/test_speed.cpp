// The speed suite: what the simulation did, counted, so that a workload that moved can be told from
// a machine that was slow. Counts are asserted; milliseconds are never (tools/speed.py records those
// per machine and only warns).
//
// SimCounts (core/SimCounts.hpp) first: the hand-counted scenes, gauges against flows, and the claim
// that an unasked-for run is the run it always was.

// This suite replaces the global operator new to count allocations (tests/AllocationCounter.hpp), in optimised builds without a
// sanitizer only; the definition must come before anything that might allocate.
#define SUPERSONIC_DEFINE_ALLOCATION_COUNTER
#include "AllocationCounter.hpp"

#include "TestHarness.hpp"

#include "SpeedCounts.hpp"
#include "SpeedScenes.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/AnimationSystem.hpp"
#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/GpuTimings.hpp"
#include "core/Json.hpp"
#include "core/Light2D.hpp"
#include "core/ParticleSystem.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/RunReport.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SimCounts.hpp"
#include "core/TransformSystem.hpp"
#include "renderer/ImageFrames.hpp"
#include "renderer/VulkanRenderer.hpp"

#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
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
        HandCounted piled;
        buildHandCounted(piled);
        // A pile as well, so that the solver, the sleep rule and the joint all have something to do.
        for (int i = 0; i < 6; ++i) addBox(piled.registry, glm::vec3(0.1f * static_cast<float>(i), 1.5f + 1.2f * static_cast<float>(i), 0.0f));
        if (asked) piled.registry.ctx().emplace<SimCounts>();
        for (int i = 0; i < 120; ++i) PhysicsSystem::Update(piled.registry, kDt);
        return foldBodies(piled.registry);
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

    // The skins left out of the joint palette (HK1): the same rule as the refused draws, and after them, so every row a parser read stays.
    std::vector<RenderSystem::Stats> frozen = refused;
    frozen[1].skinnedDropped = 7;
    const std::string left = RunReport::FormatCountsBlock(frozen);
    CHECK_MSG(left.find("  Skinned dropped: 0 (worst 7)\n") != std::string::npos, left);
    CHECK_MSG(left.rfind("  Skinned dropped") > left.rfind("  Dropped draws"), "the newest row is the last");
    CHECK_MSG(RunReport::FormatCountsBlock(refused).find("Skinned dropped") == std::string::npos,
              "a run that left no skin out prints no 'Skinned dropped' row");

    // Levels of detail (HK3): a row per level drawn and the triangles drawn, after every other, only when a frame had a level.
    std::vector<RenderSystem::Stats> levelled = frozen;
    for (RenderSystem::Stats& frame : levelled) {
        frame.lodDrawn0 = 1;
        frame.lodDrawn1 = 3;
        frame.lodDrawn2 = 2;
        frame.lodDrawnFar = 4;
        frame.lodTriangles = 1234;
    }
    const std::string levels = RunReport::FormatCountsBlock(levelled);
    for (const char* row : {"  LOD 0 drawn: 1 (worst 1)\n", "  LOD 1 drawn: 3 (worst 3)\n", "  LOD 2 drawn: 2 (worst 2)\n",
                            "  LOD 3+ drawn: 4 (worst 4)\n", "  Triangles drawn: 1234 (worst 1234)\n"}) {
        CHECK_MSG(levels.find(row) != std::string::npos, levels);
    }
    CHECK_MSG(levels.rfind("  LOD 0 drawn") > levels.rfind("  Skinned dropped") && levels.rfind("  Triangles drawn") > levels.rfind("  LOD 3+ drawn"),
              "the newest rows are the last");
    CHECK_MSG(left.find("LOD ") == std::string::npos && left.find("Triangles drawn") == std::string::npos, "a run with no level prints none");

    // A surface shader that was not built (HK9): after every row before it, and only when a frame had one.
    std::vector<RenderSystem::Stats> stock = levelled;
    stock[3].surfaceFallbacks = 2;
    const std::string fallbacks = RunReport::FormatCountsBlock(stock);
    CHECK_MSG(fallbacks.find("  Surface shader fallbacks: 0 (worst 2)\n") != std::string::npos, fallbacks);
    CHECK_MSG(fallbacks.rfind("  Surface shader fallbacks") > fallbacks.rfind("  Triangles drawn"), "the newest row is the last");
    CHECK_MSG(levels.find("Surface shader") == std::string::npos, "a run with no fallback prints none");

    // The particle draws of a frame that needed more than one (HK14): last again, and only when a frame had them.
    std::vector<RenderSystem::Stats> cut = stock;
    cut[3].particleRuns = 5;
    const std::string runs = RunReport::FormatCountsBlock(cut);
    CHECK_MSG(runs.find("  Particle runs: 0 (worst 5)\n") != std::string::npos, runs);
    CHECK_MSG(runs.rfind("  Particle runs") > runs.rfind("  Surface shader fallbacks"), "the newest row is the last");
    CHECK_MSG(fallbacks.find("Particle runs") == std::string::npos, "a run whose particles were one draw prints none");

    // HK15: the HUD's element visits. Left out when zero all run (every scene with no HUD), and LAST when there are any, after the refusal counter.
    CHECK_MSG(text.find("UI element visits") == std::string::npos, "no HUD, no row");
    std::vector<RenderSystem::Stats> withHud = refused;
    for (auto& frame : withHud) frame.uiElementVisits = 80;
    const std::string hud = RunReport::FormatCountsBlock(withHud);
    CHECK_MSG(hud.find("  UI element visits: 80 (worst 80)\n") != std::string::npos, hud);
    CHECK_MSG(hud.rfind("  UI element visits") > hud.rfind("  Dropped draws"), "last, so the rows a parser reads keep their places");

    // HP4: the decal quads drawn. Left out with none, and after the HUD's row, last.
    CHECK_MSG(hud.find("Decals") == std::string::npos, "a run with no decal prints no row");
    std::vector<RenderSystem::Stats> holed = withHud;
    for (auto& frame : holed) frame.decalsDrawn = 7;
    const std::string decals = RunReport::FormatCountsBlock(holed);
    CHECK_MSG(decals.find("  Decals: 7 (worst 7)\n") != std::string::npos, decals);
    CHECK_MSG(decals.rfind("  Decals") > decals.rfind("  UI element visits"), "the newest row is the last");

    // HP2: the second views. Left out when zero all run (one camera, every renderable on the layers it draws), and after the UI's row when there are any.
    CHECK_MSG(text.find("Overlay") == std::string::npos && text.find("Layer hidden") == std::string::npos, "no view rows without a second camera or a mask");
    std::vector<RenderSystem::Stats> viewed = withHud;
    for (auto& frame : viewed) {
        frame.overlayViews = 1;
        frame.overlayDrawn = 3;
        frame.layerHidden = 2;
    }
    const std::string views = RunReport::FormatCountsBlock(viewed);
    CHECK_MSG(views.find("  Overlay views: 1 (worst 1)\n") != std::string::npos, views);
    CHECK_MSG(views.find("  Overlay drawn: 3 (worst 3)\n") != std::string::npos, views);
    CHECK_MSG(views.find("  Layer hidden: 2 (worst 2)\n") != std::string::npos, views);
    CHECK_MSG(views.rfind("  Overlay views") > views.rfind("  UI element visits"), "after the rows a parser already reads");

    // HP3: render textures. No row with none; drawn, skipped and pixels, last, when a frame had one (entities drawn in them are in "Drawn").
    CHECK_MSG(views.find("Render texture") == std::string::npos, "no render texture row without one");
    std::vector<RenderSystem::Stats> rendered = viewed;
    for (auto& frame : rendered) {
        frame.renderTextureViews = 1;
        frame.renderTextureSkipped = 2;
        frame.renderTextureDrawn = 5;
        frame.renderTexturePixels = 4096;
    }
    const std::string pictures = RunReport::FormatCountsBlock(rendered);
    CHECK_MSG(pictures.find("  Render textures: 1 (worst 1)\n  Render textures skipped: 2 (worst 2)\n  Render texture pixels: 4096 (worst 4096)\n") != std::string::npos, pictures);
    CHECK_MSG(pictures.rfind("  Render textures:") > pictures.rfind("  Layer hidden"), "after the rows a parser already reads");

    CHECK_MSG(RunReport::FormatCountsBlock({}).empty(), "no samples, no block (the old code printed none either)");

    // HK13: the HUD image copies. None, no rows (the four speed scenes draw no UI image, so their counts do not move); some, three rows after "Dropped draws".
    CHECK_MSG(RunReport::FormatCountsBlock(frames).find("UI ") == std::string::npos, "a run that updated no HUD image prints no UI row");
    std::vector<RenderSystem::Stats> updated = refused;
    for (RenderSystem::Stats& frame : updated) {
        frame.uiUploadsRecorded = 2;
        frame.uiUploadBytes = 524288;
    }
    updated[0].uiUploadsPending = 1;
    const std::string rows = RunReport::FormatCountsBlock(updated);
    CHECK_MSG(rows.find("  Dropped draws: 0 (worst 3)\n  UI image uploads: 2 (worst 2)\n  UI upload bytes: 524288 (worst 524288)\n  UI uploads waiting: 0 (worst 1)\n") != std::string::npos, rows);

    // HK6: the depth prepass. None asked, no row; asked, one row after the UI's.
    CHECK_MSG(RunReport::FormatCountsBlock(frames).find("Depth prepass") == std::string::npos, "a run that asked for no scene depth prints no prepass row");
    std::vector<RenderSystem::Stats> prepassed = updated;
    for (RenderSystem::Stats& frame : prepassed) frame.depthPrepassDraws = 3;
    const std::string withPrepass = RunReport::FormatCountsBlock(prepassed);
    CHECK_MSG(withPrepass.find("  UI uploads waiting: 0 (worst 1)\n  Depth prepass draws: 3 (worst 3)\n") != std::string::npos, withPrepass);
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

// ---- Which frame a swapchain image still has to be waited for ---------------------------------------------------------------

void testAnImageTakenInTurnIsNeverWaitedFor() {
    // Two frames in flight over three images taken in turn: when an image comes round, the frame that drew into it is three
    // submissions old, and the slot's own fence wait has already covered it. Its slot's fence belongs by now to the frame just
    // before this one, so waiting on it would let the CPU run no further ahead than one frame.
    ImageFrames frames(2);
    frames.Reset(3);
    int waits = 0;
    for (std::uint32_t frame = 0; frame < 12; ++frame) {
        if (frames.SlotToWaitOn(frame % 3)) ++waits;
        frames.Submitted(frame % 3, frame % 2);
    }
    CHECK_EQ(waits, 0);

    // Control: an image drawn by the frame just before this one is the one case its slot's fence wait has not covered.
    frames.Submitted(1, 0);
    const std::optional<std::uint32_t> same = frames.SlotToWaitOn(1);
    CHECK_MSG(same.has_value() && *same == 0, "an image taken twice running waits for the slot that drew it");
    CHECK_MSG(!frames.SlotToWaitOn(0), "and no other image does");
    frames.Submitted(2, 1);
    CHECK_MSG(!frames.SlotToWaitOn(1), "one submission later the slot's own wait covers it");

    // With three slots, the two newest submissions may still be running.
    ImageFrames three(3);
    three.Reset(4);
    three.Submitted(0, 0);
    three.Submitted(1, 1);
    CHECK(three.SlotToWaitOn(0).has_value() && *three.SlotToWaitOn(0) == 0);
    CHECK(three.SlotToWaitOn(1).has_value() && *three.SlotToWaitOn(1) == 1);
    three.Submitted(2, 2);
    CHECK(!three.SlotToWaitOn(0));
    CHECK(three.SlotToWaitOn(1).has_value());

    // A swapchain rebuild waits for the device and makes new fences: nothing is left to wait for.
    frames.Reset(3);
    for (std::size_t image = 0; image < 3; ++image) CHECK(!frames.SlotToWaitOn(image));
}

// ---- The four scenes ------------------------------------------------------------------------------------------------------
//
// Each is built from a fixed seed (tests/SpeedScenes.hpp) and stepped for its own number of frames; the SimCounts of the last
// frame, and the flows summed over the run, must equal what tools/speed/counts.json records. The counts do not depend on the
// compiler or the machine, which is the whole claim: the first run on the owner's MSVC laptop is the first cross-compiler check of it.

constexpr const char* kCountsFile = "tools/speed/counts.json";
constexpr uint32_t kPaletteCapacity = VulkanRenderer::kDefaultSkinPaletteMatrices;

struct Ran {
    std::vector<SpeedCounts::SceneRun> runs;
    std::vector<std::string> skipped;
    std::vector<std::pair<std::string, SpeedScenes::AllocationSample>> allocations;
    double seconds{0.0};
    // The properties each scene is meant to have beyond its counts (a light gathered, a palette that fits).
    bool lit2dRan{false};
    uint32_t lit2dLights{0}, lit2dLightsDropped{0}, lit2dStrips{0}, lit2dStripsDropped{0};
    uint32_t characterMatrices{0}, charactersUnskinned{0}, charactersDropped{0};
};

bool optimisedBuild() {
#ifdef NDEBUG
    return true;
#else
    return false;
#endif
}

const Ran& ranScenes() {
    static const Ran ran = [] {
        Ran out;
        const auto started = std::chrono::steady_clock::now();
        for (const SpeedScenes::SceneSpec& spec : SpeedScenes::kScenes) {
            // A build with checked iterators (MSVC Debug) is between three and two hundred times slower, and the heavy scenes
            // are a thousand bodies for two hundred and forty frames and three hundred skinned characters: the suite says so
            // and leaves them to the optimised and sanitizer builds, which assert everything.
            if (spec.heavy && !optimisedBuild()) {
                std::cout << "test_speed: SKIPPED the scene " << spec.name
                          << " in a build without NDEBUG (checked iterators make it too slow; the optimised and ASan builds run it)\n";
                out.skipped.push_back(spec.name);
                continue;
            }
            entt::registry registry;
            AnimationLibrary library;
            const std::string name = spec.name;
            if (name == "cubes_10k") SpeedScenes::BuildCubes10k(registry);
            else if (name == "bodies_1k") SpeedScenes::BuildBodies1k(registry);
            else if (name == "characters_300") {
                SpeedScenes::BuildCharacters300(registry);
                SpeedScenes::PrepareCharacters(registry, library);
            } else if (name == "lit2d") SpeedScenes::BuildLit2D(registry, true);

            SpeedCounts::SceneRun run;
            run.name = name;
            run.ticks = spec.ticks;
            run.counts = SpeedScenes::RunScene(registry, library, spec.ticks,
                                               Allocations::Countable() ? &Allocations::Count : nullptr);
            out.allocations.emplace_back(name, run.counts.allocations);
            out.runs.push_back(run);

            if (name == "lit2d") {
                out.lit2dRan = true;
                std::vector<GpuLight2D> lights;
                std::vector<entt::entity> owners;
                std::vector<glm::uvec2> ranges;
                std::vector<GpuShadow2D> strips;
                out.lit2dLights = Light2D::GatherLights2D(registry, lights, kMaxLights2D, &out.lit2dLightsDropped, &owners);
                out.lit2dStrips = Light2D::GatherShadows2D(registry, owners, ranges, strips, kMaxShadows2D, &out.lit2dStripsDropped);
            }
            if (name == "characters_300") {
                std::vector<glm::mat4> palette;
                out.characterMatrices = AnimationSystem::GatherPalettes(registry, palette, kPaletteCapacity, &out.charactersDropped);
                for (auto [entity, skin] : registry.view<SkinnedMeshComponent>().each()) {
                    (void)entity;
                    if (skin.paletteBase < 0) ++out.charactersUnskinned;
                }
            }
        }
        out.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        return out;
    }();
    return ran;
}

bool readCountsFile(Json::Value& out, std::string& error) {
    std::ifstream file(kCountsFile, std::ios::binary);
    if (!file) {
        error = std::string(kCountsFile) + " does not exist (run the suite from the repository root)";
        return false;
    }
    std::stringstream text;
    text << file.rdbuf();
    return Json::Parse(text.str(), out, error);
}

void testTheFourScenesHoldTheirCounts() {
    // Fails under: any change to what a system counts, to how many of a thing a scene builds, or to the work the engine does
    // for one of these scenes - which is what this file is for - and under a counts file that is missing or has no entry for a
    // scene that ran (a suite that passes having compared nothing).
    const Ran& ran = ranScenes();
    std::cout << "test_speed: the scenes took " << ran.seconds << " s"
              << (optimisedBuild() ? " (optimised build)" : " (build without NDEBUG)") << "\n";

    Json::Value file;
    std::string error;
    CHECK_MSG(readCountsFile(file, error), error);
    if (error.empty()) {
        const SpeedCounts::Comparison comparison = SpeedCounts::Compare(file, ran.runs, ran.skipped);
        for (const std::string& failure : comparison.failures) {
            CHECK_MSG(false, failure);
        }
        for (const std::string& warning : comparison.warnings) std::cout << "test_speed: warning: " << warning << "\n";
        CHECK_MSG(comparison.Ok(), "the counts differ from " + std::string(kCountsFile) +
                  "; what was counted, to paste after a move that is meant:\n" + SpeedCounts::CpuSectionJson(ran.runs));
        CHECK_MSG(!ran.runs.empty(), "at least one scene ran");
    }

    // What each scene is for, beyond its numbers: the claims the card makes about it, which a number alone would not say if the
    // scene quietly stopped being what it is.
    for (const SpeedCounts::SceneRun& run : ran.runs) {
        const SimCounts& last = run.counts.last;
        if (run.name == "cubes_10k") {
            CHECK_EQ(last.transformsResolved, 2u * (10000u + 2u));   // ten thousand cubes, a camera and a sun, twice a frame
            CHECK_EQ(last.colliders, 0u);
        } else if (run.name == "bodies_1k") {
            CHECK_EQ(last.colliders, 1001u);                       // a thousand bodies and the floor they stand on
            CHECK_EQ(last.staticBodies, 1u);
            CHECK_EQ(last.awakeBodies + last.sleepingBodies, 1000u);
            CHECK_MSG(last.awakeBodies > 0u && last.sleepingBodies > 0u,
                      "after 300 frames some stacks have settled and slept and most have not: both counts are in the record");
            CHECK_MSG(last.contactPoints > 0u && last.broadphasePairs > 0u, "a thousand bodies in columns touch");
        } else if (run.name == "characters_300") {
            CHECK_EQ(last.animatorsAdvanced, 300u);
            CHECK_EQ(last.posesEvaluated, 300u);
        }
    }
    // Keyed on the scene having run, not on what it gathered: a lit2d that quietly lit nothing gathers nothing, and a check that
    // is skipped when the numbers are zero would skip exactly then (measured: with every lamp disabled the suite passed).
    if (ran.lit2dRan) {
        CHECK_EQ(ran.lit2dLights, 48u);                    // under kMaxLights2D (64): none dropped
        CHECK_EQ(ran.lit2dLightsDropped, 0u);
        CHECK_EQ(ran.lit2dStrips, 64u);                    // under kMaxShadows2D (256): all kept
        CHECK_EQ(ran.lit2dStripsDropped, 0u);
    }
    for (const SpeedCounts::SceneRun& run : ran.runs) {
        if (run.name != "characters_300") continue;
        CHECK_EQ(ran.characterMatrices, 600u);             // three hundred characters of two joints, under the palette
        CHECK_MSG(ran.characterMatrices < kPaletteCapacity, "the palette holds them all");
        CHECK_EQ(ran.charactersUnskinned, 0u);             // a character past the palette would silently draw unskinned
        CHECK_EQ(ran.charactersDropped, 0u);               // and the engine's own count of those says the same
    }
}

// The entity built first among those that have a `Component` (entities are numbered in the order they are created).
template <typename Component>
entt::entity firstBuilt(entt::registry& registry) {
    entt::entity first = entt::null;
    for (auto [entity, component] : registry.view<Component>().each()) {
        (void)component;
        if (first == entt::null || entt::to_integral(entity) < entt::to_integral(first)) first = entity;
    }
    return first;
}

void testASceneDrawsItsRandomNumbersInTheOrderTheSourceNamesThem() {
    // THE LAYOUT OF A SCENE IS THE SAME ON EVERY COMPILER. A builder that draws two random numbers inside one argument list
    // (glm::vec3(a + random.Range(..), y, b + random.Range(..))) has no order: GCC evaluates arguments right to left and
    // Clang left to right, so the x and z of every body swapped between them, bodies_1k stepped differently, and every count
    // after it was a property of the compiler. The first body's and the first sprite's draws are checked against a generator
    // read one number at a time, in the order the layout loops promise. Fails under: any builder that puts two draws in one
    // expression (measured: GCC gave the x the second number and the z the first).
    {
        entt::registry registry;
        SpeedScenes::BuildBodies1k(registry);
        SpeedScenes::Seeded expected(7u);
        const float jitterX = expected.Range(-0.15f, 0.15f);
        const float jitterZ = expected.Range(-0.15f, 0.15f);
        const float red = expected.Range(0.3f, 1.0f);
        const float green = expected.Range(0.3f, 1.0f);
        const float blue = expected.Range(0.3f, 1.0f);

        const entt::entity body = firstBuilt<RigidBodyComponent>(registry);
        CHECK(body != entt::null);
        const glm::vec3 position = registry.get<TransformComponent>(body).position;
        CHECK_MSG(position.x == jitterX && position.z == jitterZ,
                  "the first body's sideways nudges are the generator's first and second numbers, x then z: x " +
                      std::to_string(position.x) + " z " + std::to_string(position.z) + ", wanted " + std::to_string(jitterX) + " " +
                      std::to_string(jitterZ));
        const glm::vec4 colour = registry.get<MaterialComponent>(body).albedoColor;
        CHECK_MSG(colour.r == red && colour.g == green && colour.b == blue,
                  "and its colour is the third, fourth and fifth, red then green then blue");
    }
    {
        entt::registry registry;
        SpeedScenes::BuildLit2D(registry, false);
        SpeedScenes::Seeded expected(11u);
        const float red = expected.Range(0.4f, 1.0f);
        const float green = expected.Range(0.4f, 1.0f);
        const float blue = expected.Range(0.4f, 1.0f);
        for (int skipped = 3; skipped < 64 * 32 * 3; ++skipped) expected.Unit();   // the other 2,047 sprites' colours
        const float lampRed = expected.Range(0.5f, 1.0f);
        const float lampGreen = expected.Range(0.5f, 1.0f);
        const float lampBlue = expected.Range(0.5f, 1.0f);

        entt::entity sprite = entt::null;
        for (auto [entity, material] : registry.view<MaterialComponent>().each()) {
            if (material.sprite2D.enabled && (sprite == entt::null || entt::to_integral(entity) < entt::to_integral(sprite))) sprite = entity;
        }
        CHECK(sprite != entt::null);
        const glm::vec4 colour = registry.get<MaterialComponent>(sprite).albedoColor;
        CHECK_MSG(colour.r == red && colour.g == green && colour.b == blue, "the first sprite's colour is the generator's first three numbers in order");

        const entt::entity lamp = firstBuilt<Light2DComponent>(registry);
        CHECK(lamp != entt::null);
        const glm::vec3 lampColour = registry.get<Light2DComponent>(lamp).color;
        CHECK_MSG(lampColour.r == lampRed && lampColour.g == lampGreen && lampColour.b == lampBlue,
                  "and the first lamp's colour the three numbers after all the sprites', in order");
    }
}

void testTheTenMaterialVariantOfTheCubesIsTenBatchesOfTheSameGrid() {
    // BuildCubes10k(registry, true) is the grid with ten different materials cycled through it, to break the draw batches the
    // one-material grid is a single run of. Nothing else builds it, so this is the only thing that holds it to its claim: ten
    // distinct materials, the same ten thousand cubes in the same places (so the same work for every system that is not the
    // draw), and every texture it names a file that is there.
    entt::registry plain;
    SpeedScenes::BuildCubes10k(plain);
    entt::registry mixed;
    SpeedScenes::BuildCubes10k(mixed, true);

    std::set<std::string> materials;
    std::set<std::string> files;
    size_t cubes = 0;
    for (auto [entity, material] : mixed.view<MaterialComponent>().each()) {
        materials.insert(material.albedoTexturePath + "|" + material.normalTexturePath + "|" + (material.unlit ? "unlit" : "lit"));
        for (const std::string& path : {material.albedoTexturePath, material.normalTexturePath}) {
            if (!path.empty()) files.insert(path);
        }
        if (mixed.all_of<MeshComponent>(entity)) ++cubes;
    }
    CHECK_EQ(materials.size(), size_t{10});
    CHECK_EQ(cubes, size_t{10000});
    CHECK_MSG(!files.empty(), "the variant names textures, or it breaks no batch that a colour does not");
    for (const std::string& path : files) {
        CHECK_MSG(std::ifstream(path, std::ios::binary).good(), "the texture " + path + " does not exist (run from the repository root)");
    }

    // The same positions: every transform of the grid is where the plain grid has it, and the plain grid has one material.
    std::set<std::string> plainMaterials;
    for (auto [entity, material] : plain.view<MaterialComponent>().each()) {
        (void)entity;
        plainMaterials.insert(material.albedoTexturePath + "|" + material.normalTexturePath + "|" + (material.unlit ? "unlit" : "lit"));
    }
    CHECK_EQ(plainMaterials.size(), size_t{1});
    const auto positionsOf = [](entt::registry& registry) {
        std::vector<glm::vec3> positions;
        for (auto [entity, transform, mesh] : registry.view<TransformComponent, MeshComponent>().each()) {
            (void)entity;
            (void)mesh;
            positions.push_back(transform.position);
        }
        return positions;
    };
    CHECK_MSG(positionsOf(plain) == positionsOf(mixed), "the variant changes the materials and nothing about where the cubes are");
}

void testTheComparatorCatchesAMove() {
    // A harness that cannot detect a move is the failure this repository has shipped before (AGENTS.md, on verify-replay):
    // feed the comparator the cpu section this run writes (which the previous case showed equal to the committed one) with ONE
    // number changed by one, and it must fail naming the entry and both numbers, exactly.
    const Ran& ran = ranScenes();
    if (ran.runs.empty()) return;

    const std::string text = SpeedCounts::CpuSectionJson(ran.runs);
    Json::Value agreeing;
    std::string error;
    CHECK_MSG(Json::Parse("{\n" + text + "\n}", agreeing, error), error);
    CHECK_MSG(SpeedCounts::Compare(agreeing, ran.runs, ran.skipped).Ok(), "the file written from a run agrees with that run");

    // Every number in turn, bumped by one: each must fail, and name its scene and field.
    size_t perturbed = 0;
    for (size_t at = 0; at < text.size(); ++at) {
        if (text[at] != ':' || at + 2 >= text.size() || !std::isdigit(static_cast<unsigned char>(text[at + 2]))) continue;
        size_t end = at + 2;
        while (end < text.size() && std::isdigit(static_cast<unsigned char>(text[end]))) ++end;
        const uint64_t value = std::stoull(text.substr(at + 2, end - (at + 2)));
        std::string moved = text;
        moved.replace(at + 2, end - (at + 2), std::to_string(value + 1));
        Json::Value file;
        CHECK(Json::Parse("{\n" + moved + "\n}", file, error));
        const SpeedCounts::Comparison comparison = SpeedCounts::Compare(file, ran.runs, ran.skipped);
        CHECK_MSG(!comparison.Ok(), "one number moved by one was not noticed, at byte " + std::to_string(at));
        bool named = false;
        for (const std::string& failure : comparison.failures) {
            // Both numbers, as integers: a count over a million must not be printed as 1.03668e+06.
            named = named || (failure.find("cpu.") == 0 && failure.find("the file says " + std::to_string(value + 1)) != std::string::npos);
        }
        CHECK_MSG(named, "and the failure names a scene, a field and the file's number exactly: " +
                             (comparison.failures.empty() ? std::string("(no failure)") : comparison.failures.front()));
        ++perturbed;
    }
    // Every number the section holds: per scene its ticks, every gauge and flow of the last frame, and every flow of the sum.
    size_t flows = 0;
    for (const SimCountsField& field : kSimCountsFields) flows += field.gauge ? 0 : 1;
    CHECK_EQ(perturbed, ran.runs.size() * (1 + kSimCountsFields.size() + flows));

    // A scene that ran and is not in the file fails; one the file lists that did not run only warns; a skipped scene is neither.
    Json::Value without;
    CHECK(Json::Parse("{\"cpu\": {}}", without, error));
    const SpeedCounts::Comparison unrecorded = SpeedCounts::Compare(without, ran.runs, ran.skipped);
    CHECK_MSG(!unrecorded.Ok() && unrecorded.failures.size() == ran.runs.size(), "a scene with no entry fails");

    std::vector<SpeedCounts::SceneRun> fewer(ran.runs.begin(), ran.runs.end() - 1);
    const SpeedCounts::Comparison extra = SpeedCounts::Compare(agreeing, fewer, {});
    CHECK_MSG(extra.Ok() && !extra.warnings.empty(), "an entry the run did not produce warns and does not fail");
    const SpeedCounts::Comparison declined = SpeedCounts::Compare(agreeing, fewer, {ran.runs.back().name});
    CHECK_MSG(declined.Ok() && declined.warnings.empty(), "a scene the build declined to run is not warned about");

    Json::Value nothing;
    CHECK(Json::Parse("{}", nothing, error));
    CHECK_MSG(!SpeedCounts::Compare(nothing, ran.runs, {}).Ok(), "a file with no cpu section fails");
}

void testAllocationCeilings() {
    // The number of allocations a call makes depends on the standard library, so it is asserted only as a CEILING (the
    // recorded number x 1.10 + 8), keyed by toolchain, and only where it can be counted: an optimised build without a sanitizer.
    // The ceiling function itself is checked everywhere.
    CHECK_EQ(Allocations::CeilingFor(0), uint64_t{8});
    CHECK_EQ(Allocations::CeilingFor(100), uint64_t{118});
    CHECK_EQ(Allocations::CeilingFor(105), uint64_t{124});    // 115.5 rounded up to 116, and eight
    CHECK_MSG(Allocations::CeilingFor(1000) < 1109u && Allocations::CeilingFor(1000) >= 1108u,
              "ten per cent and eight: " + std::to_string(Allocations::CeilingFor(1000)));

    const std::string toolchain = Allocations::ToolchainId();
    if (!Allocations::Countable()) {
        std::cout << "test_speed: allocations not counted (" << Allocations::WhyNotCounted() << "); toolchain " << toolchain << "\n";
        return;
    }

    // THE COUNTER CAN SEE. Ceilings are upper bounds only: a counter that reads zero everywhere (the replacement not linked,
    // not taking effect, or MSVC treating it differently) passes every one of them while reporting a wonderful number. So two
    // things are required of it first. It must rise across an allocation made on purpose (the pointer goes through a volatile
    // store, so that the compiler may not elide the pair), and it must have seen the allocations the physics step is known to
    // make (PhysicsSystem::Update builds local vectors per call, so a thousand bodies are not zero: the card says the number to
    // guard is the baseline, not zero). If the step ever stops allocating, this check is the one to retire, with the recorded 0.
    {
        static void* volatile sink = nullptr;
        const uint64_t before = Allocations::Count();
        sink = ::operator new(64);
        const uint64_t after = Allocations::Count();
        ::operator delete(sink);
        sink = nullptr;
        CHECK_MSG(after > before, "the allocation counter did not move across an operator new: it counts nothing here (" +
                                      std::to_string(before) + " then " + std::to_string(after) + ")");
    }
    const Ran& ran = ranScenes();
    for (const auto& [scene, sample] : ran.allocations) {
        if (scene == "bodies_1k") {
            CHECK_MSG(sample.physics > 0u, "a thousand bodies' physics step allocates (its local vectors), and the counter saw none: "
                                           "it is not counting what the engine allocates");
        }
    }
    Json::Value file;
    std::string error;
    if (!readCountsFile(file, error)) {
        CHECK_MSG(false, error);
        return;
    }
    const Json::Value& recorded = file["allocations"][toolchain];

    std::ostringstream measured;
    measured << "    \"" << toolchain << "\": {\n";
    for (size_t i = 0; i < ran.allocations.size(); ++i) {
        const auto& [scene, sample] = ran.allocations[i];
        measured << "      \"" << scene << "\": {\"physics\": " << sample.physics << ", \"transform\": " << sample.transform
                 << ", \"poses\": " << sample.poses << "}" << (i + 1 < ran.allocations.size() ? "," : "") << "\n";
    }
    measured << "    }";

    if (!recorded.IsObject()) {
        // Not a pass: the numbers are printed so whoever runs this toolchain can record them, and the line says what is missing.
        std::cout << "test_speed: NOT CHECKED: no allocation ceiling is recorded for " << toolchain
                  << " in " << kCountsFile << ". Measured (the steady state, the most in any of the last "
                  << SpeedScenes::kSteadyStateFrames << " frames), to record under \"allocations\":\n" << measured.str() << "\n";
        return;
    }
    for (const auto& [scene, sample] : ran.allocations) {
        const Json::Value& entry = recorded[scene];
        if (!entry.IsObject()) {
            CHECK_MSG(false, "allocations." + toolchain + "." + scene + ": no recorded ceiling for a scene that ran:\n" + measured.str());
            continue;
        }
        const struct { const char* name; uint64_t value; } systems[] = {
            {"physics", sample.physics}, {"transform", sample.transform}, {"poses", sample.poses}};
        for (const auto& system : systems) {
            const uint64_t baseline = static_cast<uint64_t>(entry[system.name].AsNumber(0.0));
            CHECK_MSG(system.value <= Allocations::CeilingFor(baseline),
                      scene + " " + system.name + ": " + std::to_string(system.value) + " allocations in a frame, over the ceiling of " +
                      std::to_string(Allocations::CeilingFor(baseline)) + " (recorded " + std::to_string(baseline) + " for " + toolchain + ")");
        }
    }
}

// Work with nothing to do costs nothing. The review of card S5 found two places where a hierarchical world paid a whole pass over its
// hierarchy (a child map of every parented entity: an allocation, a sort) for an answer that was already known: a tick with any queued
// command and NO destroy (the script engine hands CollectSubtrees an empty list of roots), and a SetActive(true) on an entity that was
// already on. Neither changes a result, so a count is the only way to see them: allocations, which are counted only where they can be
// (an optimised build without a sanitizer) and are asserted as exact zeros, with a control that the same call WITH something to do
// does allocate, because a counter that reads zero everywhere would pass.
void testWorkWithNothingToDoAllocatesNothing() {
    if (!Allocations::Countable()) {
        std::cout << "test_speed: nothing-to-do allocations not counted (" << Allocations::WhyNotCounted() << ")\n";
        return;
    }
    entt::registry registry;
    const entt::entity root = registry.create();
    registry.emplace<TransformComponent>(root);
    std::vector<entt::entity> leaves;
    for (int i = 0; i < 200; ++i) {
        const entt::entity leaf = registry.create();
        registry.emplace<TransformComponent>(leaf);
        registry.emplace<HierarchyComponent>(leaf, root);
        registry.emplace<InterpolatedTransformComponent>(leaf);
        leaves.push_back(leaf);
    }

    std::vector<entt::entity> out;
    out.reserve(1024);
    const std::vector<entt::entity> none;
    const std::vector<entt::entity> one{root};

    uint64_t before = Allocations::Count();
    TransformSystem::CollectSubtrees(registry, none, out);
    uint64_t after = Allocations::Count();
    CHECK_MSG(after == before, "collecting the subtrees of NO roots allocates nothing in a world with a hierarchy: " + std::to_string(after - before));
    CHECK(out.empty());

    before = Allocations::Count();
    TransformSystem::CollectSubtrees(registry, one, out);
    after = Allocations::Count();
    CHECK_MSG(after > before && out.size() == 201, "(the control) one root does build the child map, and the counter sees it: " + std::to_string(after - before));

    before = Allocations::Count();
    const bool changed = Activation::SetActive(registry, leaves.front(), true);
    after = Allocations::Count();
    CHECK(!changed);
    CHECK_MSG(after == before, "SetActive(true) on an entity that is already on allocates nothing: " + std::to_string(after - before));

    // A LEAF switched on (a pooled bullet) forgets its drawing history with one pass over the parent links and no allocation...
    Activation::SetActive(registry, leaves.front(), false);
    before = Allocations::Count();
    CHECK(Activation::SetActive(registry, leaves.front(), true));
    after = Allocations::Count();
    CHECK_MSG(after == before, "a leaf switched on in an interpolated hierarchy builds no child map: " + std::to_string(after - before));

    // ...where a PARENT does walk its subtree, which is the control that shows the zero above is the shortcut and not a counter that sees nothing.
    Activation::SetActive(registry, root, false);
    before = Allocations::Count();
    CHECK(Activation::SetActive(registry, root, true));
    after = Allocations::Count();
    CHECK_MSG(after > before, "(the control) a parent switched on does walk its subtree, and the counter sees that: " + std::to_string(after - before));

    // Where NOTHING in the registry is interpolated there is no history to forget, and even a parent with children switched on walks nothing
    // (the statement sweep of Activation.cpp found this early-out held by no case: deleting it changed no result, only the cost).
    entt::registry plain;
    const entt::entity plainRoot = plain.create();
    plain.emplace<TransformComponent>(plainRoot);
    for (int i = 0; i < 50; ++i) {
        const entt::entity child = plain.create();
        plain.emplace<TransformComponent>(child);
        plain.emplace<HierarchyComponent>(child, plainRoot);
    }
    Activation::SetActive(plain, plainRoot, false);
    before = Allocations::Count();
    CHECK(Activation::SetActive(plain, plainRoot, true));
    after = Allocations::Count();
    CHECK_MSG(after == before, "a parent switched on in a world with nothing interpolated builds no child map: " + std::to_string(after - before));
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
    testAnImageTakenInTurnIsNeverWaitedFor();
    testASceneDrawsItsRandomNumbersInTheOrderTheSourceNamesThem();
    testTheFourScenesHoldTheirCounts();
    testTheTenMaterialVariantOfTheCubesIsTenBatchesOfTheSameGrid();
    testTheComparatorCatchesAMove();
    testAllocationCeilings();
    testWorkWithNothingToDoAllocatesNothing();
}

TEST_MAIN("test_speed", 120)

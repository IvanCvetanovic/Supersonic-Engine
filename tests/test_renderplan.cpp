// What a pass costs, decided before any of it is recorded.
//
// This engine's own plan says "assert counts, never milliseconds", against a
// suite count that has never asserted on any cost quantity at all. The reason
// was structural rather than an oversight: every number the renderer produces
// came out of a five-hundred-line function needing a command buffer, a device
// and two registries, so the only way to read one was to launch the editor and
// look at a panel. "One draw call per drawable" was false for a year and
// nothing could have said so.
//
// PlanPass is the decision pulled out of that function - which draws become one
// call, and what has to be bound between them. It is pure, so the properties
// below are asserted rather than argued:
//
//   a run of identical draws is ONE call, which is the whole of what batching
//   buys and the number instancing moved;
//   a batch closes on every change that has to be bound, and on nothing else,
//   because a batch that closes too eagerly costs calls and one that closes too
//   late draws the wrong thing with the wrong state;
//   the order is never re-sorted, because the opaque pass carries an authored
//   sortKey and the blended pass carries a back-to-front depth order that is
//   the difference between a correct frame and a wrong one;
//   a full instance buffer drops draws and says how many, which is a path no
//   fixture can reach at sixty-five thousand drawables and every test here can
//   reach with a capacity of three.

#include "TestHarness.hpp"

#include "core/Lod.hpp"
#include "core/RenderSystem.hpp"
#include "renderer/MaterialSetLedger.hpp"
#include "renderer/MeshRegistry.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

using PassDraw = RenderSystem::PassDraw;
using PassBatch = RenderSystem::PassBatch;
using PassPlan = RenderSystem::PassPlan;

PassDraw draw(uint64_t mesh, uint64_t material, uint32_t firstIndex = 0,
              uint32_t indexCount = 36) {
    return PassDraw{ mesh, firstIndex, indexCount, material };
}

// Every draw in one call, so a test names only what it is varying.
constexpr uint32_t kPlenty = 1024;

PassPlan plan(const std::vector<PassDraw>& draws, uint32_t firstInstance = 0,
              uint32_t capacity = kPlenty) {
    return RenderSystem::PlanPass(draws, firstInstance, capacity);
}

std::string describe(const PassPlan& p) {
    std::string out = std::to_string(p.DrawCalls()) + " call(s):";
    for (const PassBatch& batch : p.batches) {
        out += " [mesh " + std::to_string(batch.meshKey) + " mat " +
               std::to_string(batch.materialKey) + " x" + std::to_string(batch.instanceCount) +
               " @" + std::to_string(batch.firstInstance) + "]";
    }
    return out;
}

} // namespace

// --- a game's own surface shader (HK9) ---------------------------------------

static void testAChangeOfSurfaceShaderEndsABatchAndNothingElseDoes() {
    std::vector<PassDraw> draws{draw(1, 1), draw(1, 1), draw(1, 1), draw(1, 1), draw(1, 1)};
    CHECK_MSG(plan(draws).DrawCalls() == 1 && PassDraw{}.surfaceShader == 0, "with no shader named: one call, as before");

    draws[2].surfaceShader = 2;
    draws[3].surfaceShader = 2;
    const PassPlan split = plan(draws);
    CHECK_MSG(split.DrawCalls() == 3, describe(split));
    if (split.batches.size() == 3) {
        CHECK(split.batches[0].surfaceShader == 0 && split.batches[0].instanceCount == 2);
        CHECK(split.batches[1].surfaceShader == 2 && split.batches[1].instanceCount == 2 && split.batches[1].firstInstance == 2);
        CHECK(split.batches[2].surfaceShader == 0 && split.batches[2].instanceCount == 1 && split.batches[2].firstInstance == 4);
        CHECK_MSG(!split.batches[1].bindsMesh && !split.batches[1].bindsMaterial, "another shader rebinds no mesh and no maps");
    }
    CHECK_EQ(split.meshBinds, 1u);
    CHECK_EQ(split.materialBinds, 1u);
}

// --- level of detail (HK3): which mesh a unit is drawn with ----------------

using Level = LodStateComponent::Level;

// Two levels beyond the entity's own mesh: the second mesh from 10 units, the third from 30.
const std::vector<Level> kLevels = {{10.0f, 7u, false}, {30.0f, 8u, false}};

static void testADistanceSweepingOutAndBackSwitchesOnceEachWayPerBoundary() {
    uint32_t level = 0;
    std::vector<std::pair<uint32_t, float>> switches;
    const auto step = [&](float distance) {
        const uint32_t next = Lod::Select(distance, level, kLevels, 0.1f);
        if (next != level) switches.push_back({next, distance});
        level = next;
    };
    for (int i = 0; i <= 400; ++i) step(static_cast<float>(i) * 0.1f);
    for (int i = 400; i >= 0; --i) step(static_cast<float>(i) * 0.1f);

    CHECK_EQ(switches.size(), size_t{4});
    if (switches.size() != 4) return;
    CHECK_MSG(switches[0].first == 1 && std::fabs(switches[0].second - 10.0f) < 0.05f, "up at 10");
    CHECK_MSG(switches[1].first == 2 && std::fabs(switches[1].second - 30.0f) < 0.05f, "up at 30");
    CHECK_MSG(switches[2].first == 1 && switches[2].second < 27.0f && switches[2].second > 26.8f, "down below 30 x 0.9");
    CHECK_MSG(switches[3].first == 0 && switches[3].second < 9.0f && switches[3].second > 8.8f, "down below 10 x 0.9");
}

static void testAUnitOnABoundaryDoesNotFlickerAndTheHysteresisIsWhatStopsIt() {
    // Plus and minus one percent around the first boundary, a hundred times.
    const auto switchesWith = [](float hysteresis, uint32_t from) {
        uint32_t level = from;
        int count = 0;
        for (int i = 0; i < 200; ++i) {
            const float distance = (i % 2 == 0) ? 10.1f : 9.9f;
            const uint32_t next = Lod::Select(distance, level, kLevels, hysteresis);
            if (next != level) ++count;
            level = next;
        }
        return count;
    };
    CHECK_EQ(switchesWith(0.1f, 1), 0);
    CHECK_EQ(switchesWith(0.1f, 0), 1);   // once, up, and it stays up
    // THE CONTROL: with no hysteresis the same oscillation switches every time, so the zero above is the hysteresis' doing.
    CHECK_EQ(switchesWith(0.0f, 1), 199);
}

static void testTheChoiceIsOneAnswerAndReadsItsInputs() {
    // A camera cut: two boundaries in one call, both ways.
    CHECK_EQ(Lod::Select(100.0f, 0, kLevels, 0.1f), 2u);
    CHECK_EQ(Lod::Select(1.0f, 2, kLevels, 0.1f), 0u);
    // At the boundary is past it; a level with nothing beyond is the entity's own mesh.
    CHECK_EQ(Lod::Select(10.0f, 0, kLevels, 0.0f), 1u);
    CHECK_EQ(Lod::Select(9.999f, 0, kLevels, 0.0f), 0u);
    CHECK_EQ(Lod::Select(500.0f, 0, {}, 0.1f), 0u);
    CHECK_EQ(Lod::Select(500.0f, 3, {}, 0.1f), 0u);   // a level that no longer exists is not kept
    CHECK_EQ(Lod::Select(5.0f, 9, kLevels, 0.1f), 0u);
    // A distance that is not a number keeps what it was; an infinite one is the farthest.
    CHECK_EQ(Lod::Select(std::numeric_limits<float>::quiet_NaN(), 1, kLevels, 0.1f), 1u);
    CHECK_EQ(Lod::Select(std::numeric_limits<float>::infinity(), 0, kLevels, 0.1f), 2u);
    // A hysteresis outside [0, 1) is pinned into it: never a level that cannot come back.
    CHECK_EQ(Lod::Select(5.0f, 1, kLevels, 5.0f), 1u);
    CHECK_EQ(Lod::Select(0.0f, 1, kLevels, 5.0f), 0u);
    CHECK_EQ(Lod::Select(9.99f, 1, kLevels, -1.0f), 0u);
    CHECK_EQ(Lod::Select(9.99f, 1, kLevels, std::numeric_limits<float>::quiet_NaN()), 0u);
}

// One entity with resolved levels at `x`, its box centred `offset` away from its origin.
entt::entity lodEntity(entt::registry& registry, float x, const glm::vec3& offset = glm::vec3(0.0f)) {
    const entt::entity entity = registry.create();
    registry.emplace<LodComponent>(entity);
    auto& state = registry.emplace<LodStateComponent>(entity);
    state.levels = kLevels;
    auto& renderable = registry.emplace<RenderableComponent>(entity);
    renderable.localBoundsMin = offset - glm::vec3(1.0f);
    renderable.localBoundsMax = offset + glm::vec3(1.0f);
    registry.emplace<WorldTransformComponent>(entity).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(x, 0.0f, 0.0f));
    return entity;
}

static void testTheFramesSelectionMeasuresFromTheCameraToTheCentreOfTheBox() {
    entt::registry registry;
    const entt::entity near = lodEntity(registry, 5.0f);
    const entt::entity middle = lodEntity(registry, 20.0f);
    const entt::entity far = lodEntity(registry, 40.0f);
    // Origin at 40, box centred at -35 from it: 5 units from the camera, so it is the near one.
    const entt::entity offset = lodEntity(registry, 40.0f, glm::vec3(-35.0f, 0.0f, 0.0f));
    // A scaled world matrix moves the centre: local (3, 0, 0) times 5 is 15 away.
    const entt::entity scaled = lodEntity(registry, 0.0f, glm::vec3(3.0f, 0.0f, 0.0f));
    registry.get<WorldTransformComponent>(scaled).matrix = glm::scale(glm::mat4(1.0f), glm::vec3(5.0f));
    const entt::entity off = lodEntity(registry, 40.0f);
    registry.emplace<InactiveComponent>(off);
    registry.get<LodStateComponent>(off).level = 1;

    Lod::Update(registry, glm::vec3(0.0f));
    CHECK_EQ(registry.get<LodStateComponent>(near).level, 0u);
    CHECK_EQ(registry.get<LodStateComponent>(middle).level, 1u);
    CHECK_EQ(registry.get<LodStateComponent>(far).level, 2u);
    CHECK_EQ(registry.get<LodStateComponent>(offset).level, 0u);
    CHECK_EQ(registry.get<LodStateComponent>(scaled).level, 1u);
    CHECK_MSG(registry.get<LodStateComponent>(off).level == 1u, "a switched-off entity keeps the level it had");

    // The camera moves and the choice follows it, through the same hysteresis as Select's.
    Lod::Update(registry, glm::vec3(20.0f, 0.0f, 0.0f));
    CHECK_EQ(registry.get<LodStateComponent>(middle).level, 0u);
    CHECK_EQ(registry.get<LodStateComponent>(near).level, 1u);
    CHECK_EQ(registry.get<LodStateComponent>(far).level, 1u);

    // The hysteresis is the component's own.
    registry.get<LodComponent>(far).hysteresis = 0.0f;
    registry.get<LodStateComponent>(far).level = 2;
    Lod::Update(registry, glm::vec3(10.5f, 0.0f, 0.0f));
    CHECK_EQ(registry.get<LodStateComponent>(far).level, 1u);
    CHECK(registry.get<LodStateComponent>(far).Current() != nullptr && registry.get<LodStateComponent>(far).Current()->meshID == 7u);
    CHECK(registry.get<LodStateComponent>(middle).Current() == nullptr);

    // A component taken away is not chosen for again (its state is the resolver's to remove).
    registry.remove<LodComponent>(middle);
    registry.get<LodStateComponent>(middle).level = 2;
    Lod::Update(registry, glm::vec3(20.0f, 0.0f, 0.0f));
    CHECK_EQ(registry.get<LodStateComponent>(middle).level, 2u);
}

static void testALevelSharesItsUnitsRigOrItIsNotThatRig() {
    // The palette is built from the UNIT's inverse binds and a level's vertices index into it, so a level's rig is the unit's or it is nothing.
    Skeleton unit;
    unit.joints.resize(2);
    unit.joints[0].name = "root";
    unit.joints[1].name = "tip";
    unit.joints[1].parent = 0;
    unit.joints[1].inverseBind = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -1.0f, 0.0f));

    CHECK(Lod::RigMatches(unit, unit));
    const auto with = [&](const std::function<void(Skeleton&)>& change) {
        Skeleton level = unit;
        change(level);
        return Lod::RigMatches(unit, level);
    };
    CHECK_MSG(with([](Skeleton& s) { s.joints[1].inverseBind[3][1] += 0.0005f; }), "two exporters' last digits are the same rig");
    CHECK_MSG(with([](Skeleton& s) { s.joints[1].restTranslation.y = 7.0f; }), "the rest pose is not compared: the palette is built from the unit's");
    CHECK_MSG(!with([](Skeleton& s) { s.joints[1].name = "head"; }), "another joint name");
    CHECK_MSG(!with([](Skeleton& s) { s.joints[1].parent = -1; }), "another parent");
    CHECK_MSG(!with([](Skeleton& s) { s.joints[1].inverseBind[3][1] += 0.01f; }), "another bind pose");
    CHECK_MSG(!with([](Skeleton& s) { s.joints[0].inverseBind[0][0] = std::numeric_limits<float>::quiet_NaN(); }), "a bind that is not a number");
    CHECK_MSG(!with([](Skeleton& s) { s.joints.pop_back(); }), "fewer joints");
    CHECK_MSG(!with([](Skeleton& s) { s.joints.push_back(s.joints[1]); }), "more joints");
}

// --- the run-length rule ---------------------------------------------------

static void testNothingIsNoCallsAndNoBinds() {
    const PassPlan p = plan({});
    CHECK_EQ(p.DrawCalls(), 0u);
    CHECK_EQ(p.meshBinds, 0u);
    CHECK_EQ(p.materialBinds, 0u);
    CHECK_EQ(p.instances, 0u);
    CHECK_MSG(p.dropped == 0u, "an empty pass has dropped nothing, not everything");
}

static void testTenThousandIdenticalDrawsAreOneCallAndTwoBinds() {
    // The property instancing exists for, and the one the draw-call counter was
    // added to make observable. Ten thousand cubes sharing a mesh and a material
    // are one call, one mesh bind and one material bind - and before instancing
    // they were ten thousand calls, which is the measurement that moved.
    std::vector<PassDraw> draws;
    for (int i = 0; i < 10000; ++i) draws.push_back(draw(7, 3));

    // The real buffer holds 65,536. Named here rather than taken from kPlenty,
    // whose whole job is to be bigger than the handful of draws every other
    // case uses - the first version of this test took it and silently measured
    // the capacity limit instead of the batching.
    const PassPlan p = plan(draws, 0, 65536);
    CHECK_EQ(p.DrawCalls(), 1u);
    CHECK_EQ(p.meshBinds, 1u);
    CHECK_EQ(p.materialBinds, 1u);
    CHECK_EQ(p.instances, 10000u);
    CHECK_EQ(p.batches[0].instanceCount, 10000u);
    CHECK_EQ(p.batches[0].firstInstance, 0u);
    CHECK_MSG(p.batches[0].bindsMesh && p.batches[0].bindsMaterial,
              "the first batch of a pass binds both, because nothing was bound before it");
}

static void testAMeshChangeClosesTheBatch() {
    const PassPlan p = plan({ draw(1, 5), draw(1, 5), draw(2, 5), draw(2, 5) });
    CHECK_MSG(p.DrawCalls() == 2u, describe(p));
    CHECK_EQ(p.meshBinds, 2u);
    CHECK_MSG(p.materialBinds == 1u, "the material never changed, so it is bound once");
    CHECK_EQ(p.batches[0].instanceCount, 2u);
    CHECK_EQ(p.batches[1].instanceCount, 2u);
    CHECK_MSG(p.batches[1].bindsMesh, "the second batch rebinds the mesh");
    CHECK_MSG(!p.batches[1].bindsMaterial, "and does not rebind the material");
}

static void testAMaterialChangeClosesTheBatch() {
    const PassPlan p = plan({ draw(1, 5), draw(1, 6), draw(1, 6) });
    CHECK_MSG(p.DrawCalls() == 2u, describe(p));
    CHECK_MSG(p.meshBinds == 1u, "one mesh throughout");
    CHECK_EQ(p.materialBinds, 2u);
    CHECK_MSG(!p.batches[1].bindsMesh && p.batches[1].bindsMaterial,
              "only what changed is rebound");
}

static void testAnIndexRangeChangeClosesTheBatchWithNoBindAtAll() {
    // The multi-surface case: one mesh, one material, two ranges. Nothing is
    // rebound and it is still two calls, because the range is what the call
    // NAMES rather than something bound before it. A batcher keyed only on
    // binds would merge these and draw one surface twice.
    const PassPlan p = plan({ draw(1, 5, 0, 12), draw(1, 5, 12, 24) });
    CHECK_MSG(p.DrawCalls() == 2u, describe(p));
    CHECK_EQ(p.meshBinds, 1u);
    CHECK_EQ(p.materialBinds, 1u);
    CHECK_MSG(!p.batches[1].bindsMesh && !p.batches[1].bindsMaterial,
              "a range change costs a call and no bind");
    CHECK_EQ(p.batches[1].firstIndex, 12u);
    CHECK_EQ(p.batches[1].indexCount, 24u);
}

static void testAlternatingDrawsNeverBatchAndSayHowMuchThatCost() {
    // The pathological order, and the reason the opaque sort is by material
    // rather than by entity: interleaved materials cost a call and a bind each.
    std::vector<PassDraw> draws;
    for (int i = 0; i < 8; ++i) draws.push_back(draw(1, i % 2 == 0 ? 5 : 6));

    const PassPlan p = plan(draws);
    CHECK_EQ(p.DrawCalls(), 8u);
    CHECK_EQ(p.materialBinds, 8u);
    CHECK_MSG(p.meshBinds == 1u, "the mesh is the same one throughout");
    CHECK_EQ(p.instances, 8u);
}

static void testTheOrderIsNeverRearranged() {
    // CONSECUTIVE ONLY. Sorting these two draws together would make one call
    // out of three - and in the blended pass, where the order IS the depth
    // order, would composite the middle draw on the wrong side of them.
    const PassPlan p = plan({ draw(1, 5), draw(2, 6), draw(1, 5) });
    CHECK_MSG(p.DrawCalls() == 3u, describe(p));
    CHECK_EQ(p.batches[0].meshKey, 1u);
    CHECK_EQ(p.batches[1].meshKey, 2u);
    CHECK_EQ(p.batches[2].meshKey, 1u);
    CHECK_MSG(p.batches[2].bindsMesh,
              "coming back to a mesh binds it again; nothing is remembered but the last one");
}

// --- what the pass starts with ---------------------------------------------

static void testADrawThatIsAlreadyBoundBindsNothing() {
    // What lets a pass say it has bound its own mesh outside the loop, which
    // is exactly what the particle pass does.
    const PassPlan p = RenderSystem::PlanPass({ draw(9, 4), draw(9, 4) }, 0, kPlenty, 9, 4);
    CHECK_EQ(p.DrawCalls(), 1u);
    CHECK_MSG(p.meshBinds == 0u && p.materialBinds == 0u, "both were already bound");
    CHECK_MSG(!p.batches[0].bindsMesh && !p.batches[0].bindsMaterial,
              "and the batch says so, so the recorder does not bind them again");
}

static void testAPassWithNoMaterialSetBindsNoMaterial() {
    // Zero is what a null descriptor set meant to the loops this replaces: no
    // set to bind, and no batch closed for the lack of one.
    const PassPlan p = plan({ draw(1, 0), draw(1, 0), draw(1, 0) });
    CHECK_MSG(p.DrawCalls() == 1u, describe(p));
    CHECK_EQ(p.materialBinds, 0u);
    CHECK_MSG(p.meshBinds == 1u, "the mesh still binds");
}

// --- the instance buffer ---------------------------------------------------

static void testAPassStartsWhereTheOneBeforeItStopped() {
    // Three passes share one instance buffer, so a pass cannot number its own
    // records from zero - the second pass's first instance is the first pass's
    // count, and a firstInstance of zero here would make the blended pass draw
    // the opaque pass's transforms.
    const PassPlan p = plan({ draw(1, 5), draw(1, 5) }, 40);
    CHECK_EQ(p.batches[0].firstInstance, 40u);
    CHECK_EQ(p.batches[0].instanceCount, 2u);
    CHECK_EQ(p.instances, 2u);
}

static void testAFullBufferDropsTheRestAndCountsThem() {
    // Unreachable in a fixture: the buffer holds sixty-five thousand records
    // and the engine misses sixty hertz for other reasons long before that. A
    // capacity of three makes it a unit test.
    const PassPlan p = plan({ draw(1, 5), draw(1, 5), draw(1, 5), draw(1, 5), draw(1, 5) }, 0, 3);
    CHECK_EQ(p.instances, 3u);
    CHECK_EQ(p.dropped, 2u);
    CHECK_MSG(p.DrawCalls() == 1u, describe(p));
    CHECK_MSG(p.batches[0].instanceCount == 3u,
              "the batch names what was recorded, never what was asked for");
}

static void testAPassThatStartsFullBindsNothingAtAll() {
    const PassPlan p = plan({ draw(1, 5), draw(2, 6) }, 3, 3);
    CHECK_EQ(p.instances, 0u);
    CHECK_EQ(p.dropped, 2u);
    CHECK_EQ(p.DrawCalls(), 0u);

    // The opaque loop this replaces bound first and recorded second, so once
    // the instance buffer filled it went on binding meshes and descriptors for
    // draws it had already decided not to draw. A bind belonging to no batch
    // is waste in the one frame least able to afford it, and it is also the
    // one thing a plan cannot honestly describe, since a batch is where a bind
    // is named.
    CHECK_MSG(p.meshBinds == 0u && p.materialBinds == 0u,
              "nothing is drawn, so nothing is bound");
}

static void testADropDoesNotWeldTheDrawsAroundIt() {
    // The subtle one. With the middle draw dropped, the two survivors are no
    // longer adjacent in the buffer - and a batcher that merged them would
    // issue one call for three instances, two of which belong to somebody else.
    const PassPlan p = plan({ draw(1, 5), draw(2, 6), draw(1, 5) }, 0, 2);
    CHECK_EQ(p.instances, 2u);
    CHECK_EQ(p.dropped, 1u);
    CHECK_MSG(p.DrawCalls() == 2u, describe(p));
    CHECK_EQ(p.batches[0].firstInstance, 0u);
    CHECK_EQ(p.batches[1].firstInstance, 1u);

    uint32_t total = 0;
    for (const PassBatch& batch : p.batches) total += batch.instanceCount;
    CHECK_MSG(total == p.instances,
              "every record a batch names was actually written, and every record written is "
              "named by exactly one batch");
}

// --- degenerate ranges ------------------------------------------------------

static void testARangeWithNoIndicesDrawsNothingAndStillBinds() {
    // Unreachable today - BuildSections keeps only non-empty runs - and the
    // alternative if it ever happens is a drawIndexed of zero indices sitting
    // inside a batch whose other members are real.
    const PassPlan p = plan({ draw(1, 5, 0, 0), draw(1, 5) });
    CHECK_MSG(p.DrawCalls() == 1u, describe(p));
    CHECK_EQ(p.instances, 1u);
    CHECK_MSG(p.meshBinds == 1u, "the bind happened before the range was looked at");
    CHECK_MSG(p.batches[0].indexCount == 36u, "the batch is the draw that had indices");
}

// --- the invariants every plan holds ---------------------------------------

static void testEveryPlanIsContiguousAndAccountedFor() {
    // Run over a deliberately awkward sequence: repeats, changes of each kind,
    // a range change, an empty range and a drop.
    const std::vector<PassDraw> draws = {
        draw(1, 5), draw(1, 5), draw(1, 6), draw(2, 6), draw(2, 6, 12, 24),
        draw(2, 6, 12, 24), draw(1, 5, 0, 0), draw(1, 5), draw(3, 7), draw(3, 7),
    };

    for (uint32_t capacity = 0; capacity <= 12; ++capacity) {
        const PassPlan p = plan(draws, 0, capacity);

        uint32_t expected = 0;
        uint32_t total = 0;
        bool contiguous = true;
        for (const PassBatch& batch : p.batches) {
            if (batch.firstInstance != expected) contiguous = false;
            if (batch.instanceCount == 0) contiguous = false;
            expected = batch.firstInstance + batch.instanceCount;
            total += batch.instanceCount;
        }

        CHECK_MSG(contiguous, "batches name one contiguous run each, in order, at capacity " +
                                  std::to_string(capacity));
        CHECK_MSG(total == p.instances, "every record belongs to exactly one batch at capacity " +
                                            std::to_string(capacity));
        CHECK_MSG(p.instances <= capacity, "never more records than the buffer holds");
        CHECK_MSG(p.instances + p.dropped == 9u,
                  "nine of the ten draws have indices, and each was either recorded or "
                  "dropped, at capacity " + std::to_string(capacity));
    }
}

static void testMoreCapacityIsNeverFewerRecords() {
    const std::vector<PassDraw> draws = {
        draw(1, 5), draw(2, 5), draw(2, 5), draw(3, 9), draw(3, 9), draw(3, 9),
    };

    uint32_t previous = 0;
    for (uint32_t capacity = 0; capacity <= 8; ++capacity) {
        const PassPlan p = plan(draws, 0, capacity);
        CHECK_MSG(p.instances >= previous, "a bigger buffer never draws less");
        previous = p.instances;
    }
    CHECK_MSG(previous == 6u, "and at the top every draw is recorded");
}


// --- S15 step 5: what a sprite scene costs, counted ----------------------------
//
// The claim S15 had to put a number on: a sheet of N cells is ONE batch, and N separate PNGs are N material sets. A sprite is a quad mesh whose picture is the material's
// uv window, so the cell a sprite shows is not part of what a batch closes on (mesh, index range, material set) and the pictures it is drawn from are. The numbers
// below are the device-free ones: PlanPass over draws whose material key is what TextureRegistry::AcquireMaterialSet would hand back, decided by the same
// MaterialSets pieces the registry uses (ResolveKey, Key, Ledger) and held here by a model of its cache of a dozen lines. What this does NOT hold: the Vulkan
// allocation behind a set (needs a device), and the registry's own use of the pieces (a model of it cannot say the registry did not drift from the model; the
// pieces' own cases are test_materials').

namespace {

// AcquireMaterialSet's decisions without a device: the key it resolves to, the cache, the pool's ledger and the fallback it hands out when the pool is full.
struct SetCacheModel {
    static constexpr uint32_t kChecker = 1, kWhite = 0, kFlat = 2, kOrm = 3, kBlack = 4;
    uint32_t textureCount{5};   // the five built-ins, as the registry starts
    MaterialSets::Ledger ledger{MaterialSets::kMaxSets};
    std::map<MaterialSets::Key<5>, uint64_t> sets;
    uint64_t nextHandle{100};
    uint32_t refusedForRoom{0};

    // A new picture, as Acquire would give it an id.
    uint32_t newTexture() { return textureCount++; }

    uint64_t fallback() {
        const MaterialSets::Key<5> key{{kWhite, kFlat, kOrm, kBlack, kWhite}, false};
        const auto it = sets.find(key);
        return it == sets.end() ? 0 : it->second;
    }

    uint64_t acquire(uint32_t albedo, bool clampToEdge = false) {
        const MaterialSets::Key<5> key{
            MaterialSets::ResolveKey(std::array<uint32_t, 5>{albedo, kFlat, kOrm, kBlack, kWhite}, textureCount,
                                     std::array<uint32_t, 5>{kChecker, kFlat, kOrm, kBlack, kWhite}),
            clampToEdge};
        if (const auto it = sets.find(key); it != sets.end()) return it->second;
        if (!ledger.HasRoom()) {
            ++refusedForRoom;
            return fallback();
        }
        ledger.Taken();
        return sets[key] = nextHandle++;
    }
};

// What a scene of sprites asks the planner: one quad mesh, a draw per sprite, each with the set of the picture it is cut from.
std::vector<PassDraw> spriteDraws(SetCacheModel& cache, const std::vector<uint32_t>& pictures, uint64_t quadMesh = 7) {
    std::vector<PassDraw> draws;
    for (uint32_t picture : pictures) draws.push_back(draw(quadMesh, cache.acquire(picture), 0, 6));
    return draws;
}

} // namespace

static void testASheetOfSixtyFourCellsIsOneBatch() {
    SetCacheModel cache;
    const uint32_t sheet = cache.newTexture();
    // Sixty-four sprites, each a different cell of ONE sheet: the cell is the material's uv window and never part of the key.
    const PassPlan p = plan(spriteDraws(cache, std::vector<uint32_t>(64, sheet)));
    CHECK_MSG(p.DrawCalls() == 1u, describe(p));
    CHECK_EQ(p.meshBinds, 1u);
    CHECK_EQ(p.materialBinds, 1u);
    CHECK_EQ(p.instances, 64u);
    CHECK_MSG(cache.ledger.Live() == 1u && cache.sets.size() == 1u, "and one descriptor set in the pool for all of them");
}

static void testSixtyFourSeparatePicturesAreSixtyFourBatchesAndSets() {
    SetCacheModel cache;
    std::vector<uint32_t> pictures;
    for (int i = 0; i < 64; ++i) pictures.push_back(cache.newTexture());
    const PassPlan p = plan(spriteDraws(cache, pictures));
    CHECK_MSG(p.DrawCalls() == 64u, describe(p));
    CHECK_EQ(p.meshBinds, 1u);
    CHECK_MSG(p.materialBinds == 64u, "the mesh is bound once and the material 64 times: the cost of not using a sheet is in the material binds");
    CHECK_MSG(cache.ledger.Live() == 64u && cache.sets.size() == 64u, "and 64 sets in the pool");
    CHECK_MSG(p.dropped == 0u, "nothing is dropped for it");
}

static void testTwoSheetsInterleavedAreAsManyBatchesAsDrawsAndGroupedAreTwo() {
    SetCacheModel cache;
    const uint32_t a = cache.newTexture();
    const uint32_t b = cache.newTexture();
    std::vector<uint32_t> interleaved, grouped;
    for (int i = 0; i < 32; ++i) { interleaved.push_back(a); interleaved.push_back(b); }
    for (int i = 0; i < 32; ++i) grouped.push_back(a);
    for (int i = 0; i < 32; ++i) grouped.push_back(b);
    CHECK_MSG(plan(spriteDraws(cache, interleaved)).DrawCalls() == 64u, "two sheets drawn alternately close a batch on every draw: 64 calls");
    const PassPlan together = plan(spriteDraws(cache, grouped));
    CHECK_MSG(together.DrawCalls() == 2u && together.materialBinds == 2u, "the same 64 draws grouped by sheet are 2 calls: ORDER is what an author controls with a sort layer or a sort key, and the cost of getting it wrong is this number");
    CHECK_MSG(cache.ledger.Live() == 2u, "while the pool holds two sets either way");
}

static void testTheDrawOrderOfOneSheetNeverCostsABatch() {
    // A y-sorted or layered scene changes the ORDER of draws, and an order of draws that share a mesh and a set is one batch in any order.
    SetCacheModel cache;
    const uint32_t sheet = cache.newTexture();
    std::vector<PassDraw> draws = spriteDraws(cache, std::vector<uint32_t>(64, sheet));
    std::vector<PassDraw> reversed(draws.rbegin(), draws.rend());
    CHECK_MSG(plan(draws).DrawCalls() == 1u && plan(reversed).DrawCalls() == 1u, "any permutation of sprites from one sheet is one call");
}

static void testTheClampFlagIsAMaterialSetOfItsOwn() {
    SetCacheModel cache;
    const uint32_t sheet = cache.newTexture();
    const std::vector<PassDraw> draws = {draw(7, cache.acquire(sheet, false), 0, 6), draw(7, cache.acquire(sheet, true), 0, 6), draw(7, cache.acquire(sheet, false), 0, 6)};
    const PassPlan p = plan(draws);
    CHECK_MSG(cache.sets.size() == 2u && p.DrawCalls() == 3u, "one picture read repeated and clamped is two sets, and an alternation of them closes a batch each time: " + describe(p));
}

static void testThePoolIsFullAtAThousandAndTwentyFourPicturesAndTheRestShareTheFallback() {
    SetCacheModel cache;
    cache.acquire(SetCacheModel::kWhite);   // the plain white sprite's set, which is the fallback the registry hands out
    const uint64_t fallback = cache.fallback();
    CHECK_MSG(fallback != 0 && cache.ledger.Live() == 1u, "the white set is the first one in the pool");

    std::vector<uint32_t> pictures;
    for (uint32_t i = 0; i < MaterialSets::kMaxSets + 40; ++i) pictures.push_back(cache.newTexture());
    const std::vector<PassDraw> draws = spriteDraws(cache, pictures);

    CHECK_MSG(cache.ledger.Live() == MaterialSets::kMaxSets && !cache.ledger.HasRoom(), "the pool holds exactly 1024 sets, the white one among them");
    CHECK_MSG(cache.sets.size() == MaterialSets::kMaxSets, "and so does the cache");
    CHECK_MSG(cache.refusedForRoom == 40u + 1u, "the 40 pictures past the cap, and the one the white set displaced, were refused a set of their own");
    uint32_t onFallback = 0;
    for (const PassDraw& d : draws) if (d.materialKey == fallback) ++onFallback;
    CHECK_MSG(onFallback == 41u, "and are drawn with the fallback set (the engine logs an error once per refusal)");
    const PassPlan p = RenderSystem::PlanPass(draws, 0, 65536);
    CHECK_MSG(p.DrawCalls() == MaterialSets::kMaxSets, "so the 1,023 pictures with a set are a call each and the 41 that share the fallback are one more: 1,024 calls for 1,064 sprites");
}

int main() {
    testNothingIsNoCallsAndNoBinds();
    testTenThousandIdenticalDrawsAreOneCallAndTwoBinds();
    testAMeshChangeClosesTheBatch();
    testAMaterialChangeClosesTheBatch();
    testAnIndexRangeChangeClosesTheBatchWithNoBindAtAll();
    testAlternatingDrawsNeverBatchAndSayHowMuchThatCost();
    testTheOrderIsNeverRearranged();

    testADrawThatIsAlreadyBoundBindsNothing();
    testAPassWithNoMaterialSetBindsNoMaterial();

    testAPassStartsWhereTheOneBeforeItStopped();
    testAFullBufferDropsTheRestAndCountsThem();
    testAPassThatStartsFullBindsNothingAtAll();
    testADropDoesNotWeldTheDrawsAroundIt();

    testARangeWithNoIndicesDrawsNothingAndStillBinds();

    testEveryPlanIsContiguousAndAccountedFor();
    testMoreCapacityIsNeverFewerRecords();

    // S15 step 5.
    testASheetOfSixtyFourCellsIsOneBatch();
    testSixtyFourSeparatePicturesAreSixtyFourBatchesAndSets();
    testTwoSheetsInterleavedAreAsManyBatchesAsDrawsAndGroupedAreTwo();
    testTheDrawOrderOfOneSheetNeverCostsABatch();
    testTheClampFlagIsAMaterialSetOfItsOwn();
    testThePoolIsFullAtAThousandAndTwentyFourPicturesAndTheRestShareTheFallback();

    // HK9.
    testAChangeOfSurfaceShaderEndsABatchAndNothingElseDoes();

    // HK3.
    testADistanceSweepingOutAndBackSwitchesOnceEachWayPerBoundary();
    testAUnitOnABoundaryDoesNotFlickerAndTheHysteresisIsWhatStopsIt();
    testTheChoiceIsOneAnswerAndReadsItsInputs();
    testTheFramesSelectionMeasuresFromTheCameraToTheCentreOfTheBox();
    testALevelSharesItsUnitsRigOrItIsNotThatRig();

    return test::summary("test_renderplan", 191);
}

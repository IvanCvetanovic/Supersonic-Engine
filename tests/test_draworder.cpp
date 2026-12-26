// Explicit draw order for surfaces the depth buffer cannot separate.
//
// The renderer submitted opaque geometry in whatever order the registry handed
// it over and let depth decide the rest. That is correct for solids and decides
// NOTHING for coplanar quads - which is what a 2D game is made of, and which
// Godot orders by child index.
//
// Two properties matter and they pull against each other. A scene that sets no
// key must record in exactly the order it always did, or every existing scene
// is subtly re-ordered by a feature it does not use. And a scene that does set
// keys must be re-ordered by them. The first is asserted here rather than
// argued, because "a stable sort of equal keys is a no-op" is true of this
// implementation and is not a promise worth resting a hundred scenes on.
//
// Device-free by construction: OpaqueDraw carries buffer HANDLES by value, so a
// test can build one with no Vulkan device, no registry and no mesh registry.

#include "TestHarness.hpp"
#include "core/RenderSystem.hpp"
#include "renderer/MeshRegistry.hpp"
#include "renderer/VulkanPipeline.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <string>
#include <cmath>
#include <limits>
#include <random>
#include <vector>

using namespace Supersonic;

namespace {

RenderSystem::OpaqueDraw draw(uint32_t meshID, int32_t sortKey) {
    RenderSystem::OpaqueDraw d;
    d.meshID = meshID;
    d.sortKey = sortKey;
    return d;
}

std::vector<uint32_t> meshOrder(const std::vector<RenderSystem::OpaqueDraw>& draws) {
    std::vector<uint32_t> order;
    order.reserve(draws.size());
    for (const auto& d : draws) order.push_back(d.meshID);
    return order;
}

void testNoKeysMeansNoReorderAtAll() {
    // The property that let this land without re-checking every scene.
    std::vector<RenderSystem::OpaqueDraw> draws;
    for (uint32_t i = 0; i < 64; ++i) draws.push_back(draw(i, 0));

    const std::vector<uint32_t> before = meshOrder(draws);
    const bool sorted = RenderSystem::SortOpaqueDraws(draws);

    CHECK_MSG(!sorted, "with every key equal the sort must report that it did nothing");
    CHECK_MSG(meshOrder(draws) == before,
              "and must leave the list element for element as it was");
}

void testAHigherKeyIsSubmittedLater() {
    // Ascending, because the depth compare is lessOrEqual: at equal depth the
    // LATER fragment replaces the earlier one, so the higher key ends on top.
    // Getting this backwards draws the selection ring over the body, which
    // looks deliberate and is not.
    std::vector<RenderSystem::OpaqueDraw> draws{draw(10, 5), draw(20, 1), draw(30, 3)};

    CHECK_MSG(RenderSystem::SortOpaqueDraws(draws), "keys present means a reorder");

    const std::vector<uint32_t> order = meshOrder(draws);
    CHECK_EQ(order.size(), size_t{3});
    CHECK_MSG(order[0] == 20 && order[1] == 30 && order[2] == 10,
              "draws must come out in ascending key order");
}

void testEqualKeysKeepTheOrderTheyArrivedIn() {
    // Stability is what preserves run-length grouping by mesh and material.
    // The transparent pass gave that up for a distance sort and had to bind its
    // buffers unconditionally on every draw as a result; this must not.
    std::vector<RenderSystem::OpaqueDraw> draws{
        draw(1, 2), draw(2, 2), draw(3, 1), draw(4, 1), draw(5, 2),
    };

    CHECK(RenderSystem::SortOpaqueDraws(draws));

    const std::vector<uint32_t> order = meshOrder(draws);
    CHECK_MSG(order[0] == 3 && order[1] == 4, "the key-1 pair keeps its arrival order");
    CHECK_MSG(order[2] == 1 && order[3] == 2 && order[4] == 5,
              "and so does the key-2 run");
}

void testNegativeKeysSortBehindZero() {
    // Zero is "no opinion", not "the bottom". A background authored at -1 has
    // to land behind everything that never said anything.
    std::vector<RenderSystem::OpaqueDraw> draws{draw(1, 0), draw(2, -1), draw(3, 1)};

    CHECK(RenderSystem::SortOpaqueDraws(draws));

    const std::vector<uint32_t> order = meshOrder(draws);
    CHECK_MSG(order[0] == 2 && order[1] == 1 && order[2] == 3,
              "negative keys must sort behind the ones that hold no opinion");
}

void testAnEmptyListIsNotAReorder() {
    std::vector<RenderSystem::OpaqueDraw> draws;
    CHECK_MSG(!RenderSystem::SortOpaqueDraws(draws), "nothing to sort is not a sort");
}

// --- the blended pass ------------------------------------------------------
//
// The opaque pass above orders by an authored key. The blended one orders by
// DEPTH, and got it wrong in a way only an orthographic camera shows.

RenderSystem::TransparentDraw blended(float viewDepth, int32_t sortKey, uint32_t gathered) {
    RenderSystem::TransparentDraw draw;
    draw.viewDepth = viewDepth;
    draw.sortKey = sortKey;
    draw.gathered = gathered;
    return draw;
}

void testBlendedDrawsGoBackToFront() {
    std::vector<RenderSystem::TransparentDraw> draws{
        blended(2.0f, 0, 0), blended(9.0f, 0, 1), blended(5.0f, 0, 2)};

    RenderSystem::SortTransparentDraws(draws);

    CHECK_NEAR(draws[0].viewDepth, 9.0f);
    CHECK_NEAR(draws[1].viewDepth, 5.0f);
    CHECK_MSG(draws[2].viewDepth == 2.0f,
              "the nearest surface is drawn last, so it composites over the rest");
}

void testSomethingBehindTheCameraSortsBehind() {
    // What the squared distance lost. A square has no sign, so a quad four
    // units BEHIND the view sorted as though it were four in front - and under
    // a perspective camera the culler hid that, while an orthographic box does
    // not.
    std::vector<RenderSystem::TransparentDraw> draws{
        blended(4.0f, 0, 0), blended(-4.0f, 0, 1)};

    RenderSystem::SortTransparentDraws(draws);

    CHECK_MSG(draws[0].viewDepth == 4.0f, "the one in front of the camera is farther along the view");
    CHECK_MSG(draws[1].viewDepth == -4.0f, "and the one behind it sorts nearest, not equal to it");
}

void testCoplanarQuadsAreOrderedByTheirSortKey() {
    // THE 2D CASE, and the one the blended pass could not express. A lane of
    // quads at one depth has nothing to sort by, and the pass ignored sortKey
    // entirely - so the layering a 2D game is built out of was decided by
    // whatever std::sort did with equal elements.
    std::vector<RenderSystem::TransparentDraw> draws{
        blended(3.0f, 2, 0), blended(3.0f, 0, 1), blended(3.0f, 1, 2)};

    RenderSystem::SortTransparentDraws(draws);

    CHECK_EQ(draws[0].sortKey, 0);
    CHECK_EQ(draws[1].sortKey, 1);
    CHECK_MSG(draws[2].sortKey == 2, "a higher key draws later, which is to say on top");
}

void testDepthStillBeatsTheSortKey() {
    // The key breaks ties; it does not overrule depth. A background quad with a
    // high key must not jump in front of something genuinely nearer, or the
    // key would silently become a second, worse depth buffer.
    std::vector<RenderSystem::TransparentDraw> draws{
        blended(1.0f, 0, 0), blended(8.0f, 99, 1)};

    RenderSystem::SortTransparentDraws(draws);

    CHECK_MSG(draws[0].viewDepth == 8.0f, "the far one is still drawn first despite its key");
}

void testTwoDrawsAgreeingOnEverythingKeepGatherOrder() {
    // The order is TOTAL, so nothing is left to the standard library. Equal
    // depth and equal key is the ordinary case for a HUD built out of one
    // material, and introsort is free to permute equal elements - a flicker
    // with no cause in the scene.
    std::vector<RenderSystem::TransparentDraw> draws{
        blended(0.0f, 0, 0), blended(0.0f, 0, 1), blended(0.0f, 0, 2), blended(0.0f, 0, 3)};

    // Handed to the sort back to front, so a comparator that merely preserved
    // its input would not pass this.
    std::reverse(draws.begin(), draws.end());
    RenderSystem::SortTransparentDraws(draws);

    for (uint32_t i = 0; i < draws.size(); ++i) {
        CHECK_MSG(draws[i].gathered == i,
                  "draw " + std::to_string(i) + " is where it was gathered");
    }
}

// --- blends ----------------------------------------------------------------
//
// A glow is added rather than mixed, and that is a different pipeline, so the
// sorted blended list is recorded as runs of one blend. What must not happen is
// the list being grouped by blend: that saves binds, and draws a halo over a
// sprite nearer than it. A premultiplied sprite is a third pipeline, and the
// same rule holds for it.

using Blend = BlendEquation;

RenderSystem::TransparentDraw blendedAs(float viewDepth, uint32_t gathered, Blend blend) {
    RenderSystem::TransparentDraw draw = blended(viewDepth, 0, gathered);
    draw.blend = blend;
    return draw;
}

void testAHaloBetweenTwoSpritesIsThreeRuns() {
    // Gathered out of order so the sort has work to do. A sort that grouped by
    // blend would put the two mixed ones together and the halo at an end.
    std::vector<RenderSystem::TransparentDraw> draws{
        blendedAs(2.0f, 0, Blend::Mix), blendedAs(9.0f, 1, Blend::Mix), blendedAs(5.0f, 2, Blend::Add)};

    RenderSystem::SortTransparentDraws(draws);
    CHECK_NEAR(draws[0].viewDepth, 9.0f);
    CHECK_MSG(draws[1].blend == Blend::Add, "the halo stays between the two sprites, at its depth");
    CHECK_NEAR(draws[2].viewDepth, 2.0f);

    const std::vector<RenderSystem::BlendRun> runs = RenderSystem::BlendRuns(draws);
    CHECK_EQ(runs.size(), size_t{3});
    if (runs.size() == 3) {
        CHECK(runs[0].blend == Blend::Mix && runs[0].first == 0 && runs[0].count == 1);
        CHECK_MSG(runs[1].blend == Blend::Add && runs[1].first == 1 && runs[1].count == 1,
                  "one bind for the halo alone");
        CHECK(runs[2].blend == Blend::Mix && runs[2].first == 2 && runs[2].count == 1);
    }
}

void testAPremultipliedSpriteBetweenTwoPanesStaysBetweenThem() {
    // The case the third pipeline adds: a lit sprite, premultiplied, at a depth
    // between two mixed ones. Grouping it with either neighbour's pipeline
    // would draw it with the wrong equation; grouping by blend would move it.
    std::vector<RenderSystem::TransparentDraw> draws{
        blendedAs(1.0f, 0, Blend::Mix), blendedAs(4.0f, 1, Blend::Premultiplied),
        blendedAs(8.0f, 2, Blend::Mix)};

    RenderSystem::SortTransparentDraws(draws);
    CHECK_NEAR(draws[0].viewDepth, 8.0f);
    CHECK_MSG(draws[1].blend == Blend::Premultiplied && draws[1].gathered == 1,
              "the premultiplied sprite is drawn between the two panes, at its depth");
    CHECK_NEAR(draws[2].viewDepth, 1.0f);

    const std::vector<RenderSystem::BlendRun> runs = RenderSystem::BlendRuns(draws);
    CHECK_EQ(runs.size(), size_t{3});
    if (runs.size() == 3) {
        CHECK(runs[0].blend == Blend::Mix && runs[0].first == 0 && runs[0].count == 1);
        CHECK_MSG(runs[1].blend == Blend::Premultiplied && runs[1].first == 1 && runs[1].count == 1,
                  "its own run, so its own pipeline");
        CHECK(runs[2].blend == Blend::Mix && runs[2].first == 2 && runs[2].count == 1);
    }
}

void testThreeBlendsCutARunAtEveryChangeAndNowhereElse() {
    // All three equations in one frame, with neighbours alike. Runs are cut
    // where the equation changes, so two premultiplied sprites in a row share
    // one, and a mixed pane after an added glow after a premultiplied sprite
    // is three.
    std::vector<RenderSystem::TransparentDraw> draws{
        blendedAs(9.0f, 0, Blend::Premultiplied), blendedAs(8.0f, 1, Blend::Premultiplied),
        blendedAs(7.0f, 2, Blend::Add),           blendedAs(6.0f, 3, Blend::Mix),
        blendedAs(5.0f, 4, Blend::Mix),           blendedAs(4.0f, 5, Blend::Premultiplied)};
    RenderSystem::SortTransparentDraws(draws);

    const std::vector<RenderSystem::BlendRun> runs = RenderSystem::BlendRuns(draws);
    CHECK_EQ(runs.size(), size_t{4});
    if (runs.size() == 4) {
        CHECK(runs[0].blend == Blend::Premultiplied && runs[0].first == 0 && runs[0].count == 2);
        CHECK(runs[1].blend == Blend::Add && runs[1].first == 2 && runs[1].count == 1);
        CHECK(runs[2].blend == Blend::Mix && runs[2].first == 3 && runs[2].count == 2);
        CHECK(runs[3].blend == Blend::Premultiplied && runs[3].first == 5 && runs[3].count == 1);
    }

    uint32_t covered = 0;
    for (const RenderSystem::BlendRun& run : runs) covered += run.count;
    CHECK_MSG(covered == draws.size(), "the runs cover every draw exactly once");
}

void testEachMaterialBlendNamesItsEquation() {
    // One table between what a material says and what the pass binds. Alpha
    // is the default, so a material that never chose draws on the pipeline it
    // always drew on.
    CHECK(RenderSystem::EquationFor(MaterialComponent::BlendMode::Alpha) == Blend::Mix);
    CHECK(RenderSystem::EquationFor(MaterialComponent::BlendMode::Additive) == Blend::Add);
    CHECK(RenderSystem::EquationFor(MaterialComponent::BlendMode::Premultiplied) == Blend::Premultiplied);
    CHECK(RenderSystem::EquationFor(MaterialComponent{}.blend) == Blend::Mix);
    CHECK_MSG(RenderSystem::TransparentDraw{}.blend == Blend::Mix, "and an unset draw mixes");
}

// --- the depth bias (HK10) ----------------------------------------------------
//
// A groundBias material's draws are bound to a biased variant of their blend's pipeline, so the runs cut on the flag as
// well as on the blend. The ORDER is not touched: the recipe for a decal is a sorting layer below zero AND the bias, and
// a flag that moved a draw in the list would be a second meaning on it.

RenderSystem::TransparentDraw biasedAs(float viewDepth, uint32_t gathered, Blend blend, bool biased) {
    RenderSystem::TransparentDraw draw = blendedAs(viewDepth, gathered, blend);
    draw.biased = biased;
    return draw;
}

void testAListWithNoBiasedDrawGivesTheRunsOfToday() {
    // The same three blends in the same order as the premultiplied case above, with the flag nowhere set: the runs are
    // those of today, and every one of them says unbiased.
    std::vector<RenderSystem::TransparentDraw> draws{
        biasedAs(8.0f, 0, Blend::Mix, false), biasedAs(4.0f, 1, Blend::Premultiplied, false),
        biasedAs(1.0f, 2, Blend::Mix, false)};
    RenderSystem::SortTransparentDraws(draws);

    const std::vector<RenderSystem::BlendRun> runs = RenderSystem::BlendRuns(draws);
    CHECK_EQ(runs.size(), size_t{3});
    for (const RenderSystem::BlendRun& run : runs) CHECK(!run.biased);
    CHECK_MSG(!RenderSystem::TransparentDraw{}.biased, "and an unset draw is not biased");
    CHECK_MSG(!RenderSystem::BlendRun{}.biased, "nor an unset run");
}

void testABiasedDrawBetweenTwoUnbiasedOnesOfOneBlendIsThreeRuns() {
    // One blend throughout: only the flag differs, and the run is cut on each side of it.
    std::vector<RenderSystem::TransparentDraw> draws{
        biasedAs(8.0f, 0, Blend::Mix, false), biasedAs(4.0f, 1, Blend::Mix, true),
        biasedAs(1.0f, 2, Blend::Mix, false)};
    RenderSystem::SortTransparentDraws(draws);
    CHECK_MSG(draws[0].gathered == 0 && draws[1].gathered == 1 && draws[2].gathered == 2,
              "the order is by depth, the flag moves nothing");

    const std::vector<RenderSystem::BlendRun> runs = RenderSystem::BlendRuns(draws);
    CHECK_EQ(runs.size(), size_t{3});
    if (runs.size() == 3) {
        CHECK(!runs[0].biased && runs[0].first == 0 && runs[0].count == 1 && runs[0].blend == Blend::Mix);
        CHECK_MSG(runs[1].biased && runs[1].first == 1 && runs[1].count == 1 && runs[1].blend == Blend::Mix,
                  "one run for the biased draw alone");
        CHECK(!runs[2].biased && runs[2].first == 2 && runs[2].count == 1 && runs[2].blend == Blend::Mix);
    }
}

// A game's own surface shader (HK9) is its own pipeline, so the runs cut where it changes; the order is the depth's, as ever.
void testASurfaceShaderCutsTheRunsAndMovesNothing() {
    std::vector<RenderSystem::TransparentDraw> draws{
        blendedAs(8.0f, 0, Blend::Mix), blendedAs(7.0f, 1, Blend::Mix), blendedAs(6.0f, 2, Blend::Mix),
        blendedAs(5.0f, 3, Blend::Mix), blendedAs(4.0f, 4, Blend::Mix)};
    draws[1].surfaceShader = 2;
    draws[2].surfaceShader = 2;
    draws[3].surfaceShader = 1;
    std::vector<RenderSystem::TransparentDraw> plain = draws;
    for (auto& draw : plain) draw.surfaceShader = 0;
    RenderSystem::SortTransparentDraws(draws);
    RenderSystem::SortTransparentDraws(plain);
    for (size_t i = 0; i < draws.size(); ++i) CHECK_EQ(draws[i].gathered, plain[i].gathered);

    CHECK_MSG(RenderSystem::BlendRuns(plain).size() == 1, "with no shader, one run, as before");
    const std::vector<RenderSystem::BlendRun> runs = RenderSystem::BlendRuns(draws);
    CHECK_EQ(runs.size(), size_t{4});
    if (runs.size() == 4) {
        CHECK(runs[0].surfaceShader == 0 && runs[0].count == 1);
        CHECK(runs[1].surfaceShader == 2 && runs[1].first == 1 && runs[1].count == 2);
        CHECK(runs[2].surfaceShader == 1 && runs[2].first == 3 && runs[2].count == 1);
        CHECK(runs[3].surfaceShader == 0 && runs[3].first == 4 && runs[3].count == 1);
    }
    CHECK_MSG(RenderSystem::TransparentDraw{}.surfaceShader == 0 && RenderSystem::BlendRun{}.surfaceShader == 0 &&
                  RenderSystem::OpaqueDraw{}.surfaceShader == 0,
              "an unset draw or run names no shader");
}

void testBiasedNeighboursShareARunAndBlendStillCutsIt() {
    std::vector<RenderSystem::TransparentDraw> draws{
        biasedAs(9.0f, 0, Blend::Mix, true),  biasedAs(8.0f, 1, Blend::Mix, true),
        biasedAs(7.0f, 2, Blend::Add, true),  biasedAs(6.0f, 3, Blend::Add, false),
        biasedAs(5.0f, 4, Blend::Add, false), biasedAs(4.0f, 5, Blend::Premultiplied, false)};
    RenderSystem::SortTransparentDraws(draws);

    const std::vector<RenderSystem::BlendRun> runs = RenderSystem::BlendRuns(draws);
    CHECK_EQ(runs.size(), size_t{4});
    if (runs.size() == 4) {
        CHECK(runs[0].biased && runs[0].blend == Blend::Mix && runs[0].first == 0 && runs[0].count == 2);
        CHECK(runs[1].biased && runs[1].blend == Blend::Add && runs[1].first == 2 && runs[1].count == 1);
        CHECK(!runs[2].biased && runs[2].blend == Blend::Add && runs[2].first == 3 && runs[2].count == 2);
        CHECK(!runs[3].biased && runs[3].blend == Blend::Premultiplied && runs[3].first == 5 && runs[3].count == 1);
    }
}

void testTheBiasDoesNotEnterTheSort() {
    // A biased decal on a layer below zero stays below everything at layer 0 however near it is, and two lists that
    // differ only in the flag sort into the same order.
    std::vector<RenderSystem::TransparentDraw> draws{
        biasedAs(1.0f, 0, Blend::Mix, false), biasedAs(1.0f, 1, Blend::Mix, false),
        biasedAs(9.0f, 2, Blend::Mix, false), biasedAs(9.0f, 3, Blend::Mix, false)};
    draws[0].sortLayer = -1;
    draws[3].sortKey = -5;
    std::vector<RenderSystem::TransparentDraw> flagged = draws;
    for (RenderSystem::TransparentDraw& draw : flagged) draw.biased = true;
    flagged[1].biased = false;

    RenderSystem::SortTransparentDraws(draws);
    RenderSystem::SortTransparentDraws(flagged);
    CHECK_MSG(draws[0].gathered == 0 && flagged[0].gathered == 0, "layer -1 first, biased or not");
    for (size_t i = 0; i < draws.size(); ++i) CHECK_EQ(draws[i].gathered, flagged[i].gathered);
}

void testNeighboursThatBlendAlikeShareARun() {
    std::vector<RenderSystem::TransparentDraw> draws{
        blendedAs(9.0f, 0, Blend::Add), blendedAs(8.0f, 1, Blend::Add), blendedAs(7.0f, 2, Blend::Mix),
        blendedAs(6.0f, 3, Blend::Mix), blendedAs(5.0f, 4, Blend::Mix)};
    RenderSystem::SortTransparentDraws(draws);

    const std::vector<RenderSystem::BlendRun> runs = RenderSystem::BlendRuns(draws);
    CHECK_EQ(runs.size(), size_t{2});
    if (runs.size() == 2) {
        CHECK(runs[0].blend == Blend::Add && runs[0].first == 0 && runs[0].count == 2);
        CHECK(runs[1].blend == Blend::Mix && runs[1].first == 2 && runs[1].count == 3);
    }
}

void testAFrameWithNoGlowIsOneRun() {
    // Every scene written before the blend existed: one run, one bind, and the
    // pass it always recorded.
    std::vector<RenderSystem::TransparentDraw> draws{blended(3.0f, 0, 0), blended(2.0f, 0, 1),
                                                     blended(1.0f, 0, 2)};
    const std::vector<RenderSystem::BlendRun> runs = RenderSystem::BlendRuns(draws);
    CHECK_EQ(runs.size(), size_t{1});
    if (!runs.empty()) {
        CHECK(runs[0].blend == Blend::Mix);
        CHECK_EQ(runs[0].first, uint32_t{0});
        CHECK_EQ(runs[0].count, uint32_t{3});
    }
}

void testNothingBlendedIsNoRuns() {
    CHECK(RenderSystem::BlendRuns({}).empty());
}

void testAGlowAddsAndAPaneMixes() {
    VulkanPipelineOptions pane;
    pane.blendEnable = true;
    const vk::PipelineColorBlendAttachmentState mixed = ColorBlendFor(pane);
    CHECK(mixed.blendEnable == VK_TRUE);
    CHECK(mixed.srcColorBlendFactor == vk::BlendFactor::eSrcAlpha);
    CHECK_MSG(mixed.dstColorBlendFactor == vk::BlendFactor::eOneMinusSrcAlpha,
              "a pane mixes over what is behind it");

    VulkanPipelineOptions glow = pane;
    glow.blendEquation = BlendEquation::Add;
    const vk::PipelineColorBlendAttachmentState added = ColorBlendFor(glow);
    CHECK(added.blendEnable == VK_TRUE);
    CHECK(added.srcColorBlendFactor == vk::BlendFactor::eSrcAlpha);
    CHECK_MSG(added.dstColorBlendFactor == vk::BlendFactor::eOne,
              "a glow keeps all of what is behind it, and adds");
    CHECK(added.colorBlendOp == vk::BlendOp::eAdd);
    CHECK_MSG(added.srcAlphaBlendFactor == vk::BlendFactor::eZero &&
                  added.dstAlphaBlendFactor == vk::BlendFactor::eOne,
              "and leaves the destination's alpha as it was");

    // Without blendEnable the switch means nothing.
    VulkanPipelineOptions solid;
    solid.blendEquation = BlendEquation::Add;
    CHECK(ColorBlendFor(solid).blendEnable == VK_FALSE);
    solid.blendEquation = BlendEquation::Premultiplied;
    CHECK_MSG(ColorBlendFor(solid).blendEnable == VK_FALSE, "whichever equation it names");
}

// --- particles -------------------------------------------------------------
//
// The same order the blended pass needs, in the pass that needs it most. A
// particle has no authored sortKey and nothing can give it one, so there are
// two keys rather than three - and the tie is not a coincidence here but the
// ordinary case, because every particle a burst spawns leaves from the
// emitter's own position and their depths come out BIT-EQUAL.

RenderSystem::ParticleDraw puff(float viewDepth, uint32_t gathered) {
    RenderSystem::ParticleDraw draw;
    draw.viewDepth = viewDepth;
    draw.gathered = gathered;
    return draw;
}

void testParticlesGoBackToFront() {
    std::vector<RenderSystem::ParticleDraw> draws{puff(2.0f, 0), puff(9.0f, 1), puff(5.0f, 2)};

    RenderSystem::SortParticleDraws(draws);

    CHECK_NEAR(draws[0].viewDepth, 9.0f);
    CHECK_NEAR(draws[1].viewDepth, 5.0f);
    CHECK_MSG(draws[2].viewDepth == 2.0f,
              "the nearest particle is drawn last, so it composites over the rest");
}

void testAParticleBehindTheCameraSortsBehind() {
    // Signed depth, for the reason TransparentDraw gives. An emitter at the
    // camera throws particles both ways.
    std::vector<RenderSystem::ParticleDraw> draws{puff(4.0f, 0), puff(-4.0f, 1)};

    RenderSystem::SortParticleDraws(draws);

    CHECK_MSG(draws[0].viewDepth == 4.0f, "the one in front is farther along the view");
    CHECK_MSG(draws[1].viewDepth == -4.0f, "and the one behind sorts nearest, not equal to it");
}

void testABurstAtOneDepthKeepsGatherOrder() {
    // THE CASE THAT WAS BROKEN, and the reason this sort is now total. Twelve
    // particles spawned on one frame share a position exactly, so the old
    // single-float comparator handed twelve equal elements to std::sort - which
    // is permitted to order them however it likes, and is not required to do it
    // the same way twice. Two runs of one recording could differ, and the only
    // evidence would be the picture.
    std::vector<RenderSystem::ParticleDraw> draws;
    for (uint32_t i = 0; i < 12; ++i) draws.push_back(puff(3.0f, i));

    // Handed in backwards, so a comparator that merely preserved its input
    // would not pass this.
    std::reverse(draws.begin(), draws.end());
    RenderSystem::SortParticleDraws(draws);

    for (uint32_t i = 0; i < draws.size(); ++i) {
        CHECK_MSG(draws[i].gathered == i,
                  "particle " + std::to_string(i) + " is where it was gathered");
    }
}

void testTheParticleSortIsAPermutationToo() {
    // Size, not just order. A comparator that is not a strict weak ordering is
    // undefined behaviour rather than a wrong answer, and the shape that
    // usually takes is elements going missing.
    std::vector<RenderSystem::ParticleDraw> draws{
        puff(1.0f, 0), puff(1.0f, 1), puff(-2.0f, 2), puff(7.5f, 3), puff(1.0f, 4)};

    std::vector<uint32_t> before;
    for (const auto& d : draws) before.push_back(d.gathered);

    RenderSystem::SortParticleDraws(draws);

    std::vector<uint32_t> after;
    for (const auto& d : draws) after.push_back(d.gathered);

    CHECK_EQ(after.size(), before.size());
    std::sort(before.begin(), before.end());
    std::sort(after.begin(), after.end());
    CHECK_MSG(before == after, "every particle survives the sort");
}

// --- particle runs (HK14) --------------------------------------------------
//
// The particle pass is one instanced draw per RUN of consecutive particles with one key (texture, quad or cube, blend, unlit), cut from the SORTED list. It is a
// pure function, so the property that matters is checked with no device: the back-to-front order is never regrouped, so two keys that alternate are as many runs as
// particles and not two. What the draws look like on a device is test_gpupass's.

RenderSystem::ParticleKey plainKey() { return RenderSystem::ParticleKey{}; }

RenderSystem::ParticleDraw puffWith(const RenderSystem::ParticleKey& key, float viewDepth, uint32_t gathered) {
    RenderSystem::ParticleDraw draw = puff(viewDepth, gathered);
    draw.key = key;
    return draw;
}

std::vector<RenderSystem::ParticleRun> runsOf(const std::vector<RenderSystem::ParticleDraw>& draws) {
    std::vector<RenderSystem::ParticleRun> runs{{99u, 99u, {}}};   // a stale entry, which the planner must clear
    RenderSystem::PlanParticleRuns(draws, runs);
    return runs;
}

void testParticlesOfOneKindAreOneRun() {
    CHECK_MSG(runsOf({}).empty(), "no particles is no run, and the old contents of the list are gone");
    std::vector<RenderSystem::ParticleDraw> draws;
    for (uint32_t i = 0; i < 7; ++i) draws.push_back(puffWith(plainKey(), 3.0f, i));
    const auto runs = runsOf(draws);
    CHECK_EQ(runs.size(), size_t{1});
    CHECK(runs[0].first == 0 && runs[0].count == 7 && runs[0].key == plainKey());
}

// Every field of the key cuts a run, and only those: a difference of position, size, colour, depth or UV slot does not (the slot rides in each particle's own record).
void testEveryPartOfTheKeyCutsARunAndNothingElseDoes() {
    const auto two = [](const RenderSystem::ParticleKey& other) {
        std::vector<RenderSystem::ParticleDraw> draws{puffWith(plainKey(), 3.0f, 0), puffWith(other, 3.0f, 1)};
        return runsOf(draws).size();
    };
    RenderSystem::ParticleKey key = plainKey();
    key.textureID = 7;
    CHECK_MSG(two(key) == 2, "another texture");
    key = plainKey();
    key.meshID = 3;
    CHECK_MSG(two(key) == 2, "the quad and not the cube");
    key = plainKey();
    key.textured = true;
    CHECK_MSG(two(key) == 2, "with a texture and without");
    key = plainKey();
    key.blend = BlendEquation::Add;
    CHECK_MSG(two(key) == 2, "another blend");
    key = plainKey();
    key.unlit = true;
    CHECK_MSG(two(key) == 2, "unlit and lit");

    std::vector<RenderSystem::ParticleDraw> draws{puffWith(plainKey(), 9.0f, 0), puffWith(plainKey(), 1.0f, 1)};
    draws[1].position = glm::vec3(5.0f, 0.0f, 0.0f);
    draws[1].color = glm::vec4(0.0f);
    draws[1].size = 4.0f;
    draws[1].uvSlot = 12;
    CHECK_MSG(runsOf(draws).size() == 1, "where it is, how big, what colour and which cell are not in the key");
}

// The order is the point: the runs are cut from the sorted list, never the list grouped by key.
void testAlternatingKeysAreAsManyRunsAsParticlesInOrder() {
    RenderSystem::ParticleKey smoke = plainKey();
    smoke.textureID = 1;
    smoke.textured = true;
    RenderSystem::ParticleKey spark = smoke;
    spark.textureID = 2;
    spark.blend = BlendEquation::Add;
    std::vector<RenderSystem::ParticleDraw> draws;
    for (uint32_t i = 0; i < 6; ++i) draws.push_back(puffWith(i % 2 == 0 ? smoke : spark, static_cast<float>(10 - i), i));
    RenderSystem::SortParticleDraws(draws);
    const auto runs = runsOf(draws);
    CHECK_MSG(runs.size() == 6, "alternating keys are six runs, not two");
    for (uint32_t i = 0; i < runs.size(); ++i) {
        CHECK(runs[i].first == i && runs[i].count == 1 && runs[i].key == (i % 2 == 0 ? smoke : spark));
    }
}

// Equal depths are the rule after a burst: the sort puts them in gather order and the planner follows, so two emitters' bursts at one place are two runs, not eight.
void testABurstOfTwoEmittersAtOneDepthIsTwoRuns() {
    RenderSystem::ParticleKey other = plainKey();
    other.blend = BlendEquation::Premultiplied;
    std::vector<RenderSystem::ParticleDraw> draws;
    for (uint32_t i = 0; i < 8; ++i) draws.push_back(puffWith(i < 4 ? plainKey() : other, 3.0f, i));
    std::reverse(draws.begin(), draws.end());
    RenderSystem::SortParticleDraws(draws);
    const auto runs = runsOf(draws);
    CHECK_EQ(runs.size(), size_t{2});
    CHECK(runs[0].first == 0 && runs[0].count == 4 && runs[0].key == plainKey());
    CHECK(runs[1].first == 4 && runs[1].count == 4 && runs[1].key == other);
    // Every run is non-empty and they cover the list exactly once.
    uint32_t next = 0;
    for (const auto& run : runs) { CHECK(run.first == next && run.count > 0); next += run.count; }
    CHECK_EQ(next, uint32_t{8});
}

// What a batch costs on a device is test_gpupass's to see; the draw-call counter reports 2 for a twenty-thousand-particle scene that reported 20,001 before the
// particle pass was one instanced draw, and the frame is pixel-identical.

// --- What a frame COSTS, in quantities ------------------------------------
//
// The engine measured itself only in milliseconds. A millisecond threshold is
// flaky across machines and gets deleted within a month; "one draw call per
// drawable" is a property, and it is one this engine does not actually have -
// which nothing could see, because the only counter was of ENTITIES.

void testAModelWithOneSurfaceCostsOneDrawCall() {
    GpuMesh plain;
    plain.sections.resize(1);
    CHECK_EQ(RenderSystem::DrawCallsForMesh(&plain), uint32_t{1});

    // A mesh with NO sections takes the same path, which is the reason
    // GpuMesh::sections is documented as always having at least one: the draw
    // loop has no special case, so neither does this.
    GpuMesh sectionless;
    CHECK_EQ(RenderSystem::DrawCallsForMesh(&sectionless), uint32_t{1});

    // And a drawable whose mesh has gone is still bound and pushed - it simply
    // submits nothing. One call's worth of loop, as the loop does.
    CHECK_EQ(RenderSystem::DrawCallsForMesh(nullptr), uint32_t{1});
}

void testAMultiSurfaceModelCostsOneCallPerSurface() {
    // THE GAP BETWEEN DRAWABLES AND DRAW CALLS, which is what the counter
    // exists to make visible. One entity, one `drawn`, four submissions.
    //
    // Not hypothetical: the demo scene draws eight drawables in ten calls, and
    // HUSK has forty-eight multi-material models out of fifty-eight.
    GpuMesh model;
    model.sections.resize(4);
    CHECK_EQ(RenderSystem::DrawCallsForMesh(&model), uint32_t{4});

    GpuMesh pair;
    pair.sections.resize(2);
    CHECK_EQ(RenderSystem::DrawCallsForMesh(&pair), uint32_t{2});
}

void testSortingIsAPermutationAndLosesNothing() {
    // The suite asserted ORDER and never SIZE. A sort that dropped a draw -
    // a partition that forgot its tail, a unique that should not have been
    // there - reorders the survivors perfectly and every existing case passes.
    std::vector<RenderSystem::OpaqueDraw> draws;
    for (uint32_t i = 0; i < 64; ++i) draws.push_back(draw(i, static_cast<int32_t>(i % 7)));

    std::vector<uint32_t> before = meshOrder(draws);
    RenderSystem::SortOpaqueDraws(draws);
    std::vector<uint32_t> after = meshOrder(draws);

    CHECK_EQ(after.size(), before.size());

    // The same multiset, not merely the same count. Sorting both copies turns
    // "is a permutation" into one comparison.
    std::sort(before.begin(), before.end());
    std::sort(after.begin(), after.end());
    CHECK_MSG(before == after, "every draw that went in comes out, exactly once");
}

// --- numbers that are not depths --------------------------------------------
//
// An entity at NaN is culled as VISIBLE (a comparison against NaN is false, and the
// frustum test reads "not outside"), so a NaN depth reaches the sort. The comparators
// said `if (a != b) return a > b`, which is false in both directions against NaN: NaN
// "equals" every number while the numbers differ from each other. That is not a
// strict weak ordering, so std::sort's behaviour is undefined, and in practice the
// FINITE draws around it come out of order - a visible flicker in the blended pass.

void testANaNDepthSortsAfterEveryNumber() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    std::vector<RenderSystem::TransparentDraw> draws{
        blended(3.0f, 0, 0), blended(nan, 0, 1), blended(5.0f, 0, 2), blended(nan, 0, 3),
        blended(1.0f, 0, 4), blended(9.0f, 0, 5), blended(nan, 0, 6), blended(7.0f, 0, 7)};

    RenderSystem::SortTransparentDraws(draws);

    const float expected[] = {9.0f, 7.0f, 5.0f, 3.0f, 1.0f};
    for (size_t i = 0; i < 5; ++i) {
        CHECK_MSG(draws[i].viewDepth == expected[i],
                  "every real depth comes first, still back to front");
    }
    for (size_t i = 5; i < 8; ++i) CHECK_MSG(std::isnan(draws[i].viewDepth), "and the NaNs last");
    CHECK_MSG(draws[5].gathered == 1 && draws[6].gathered == 3 && draws[7].gathered == 6,
              "in gather order, so the order is total and nothing flickers");
}

void testANaNParticleDepthSortsAfterEveryNumber() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const auto particle = [](float depth, uint32_t gathered) {
        RenderSystem::ParticleDraw draw;
        draw.viewDepth = depth;
        draw.gathered = gathered;
        return draw;
    };
    std::vector<RenderSystem::ParticleDraw> draws{
        particle(2.0f, 0), particle(nan, 1), particle(8.0f, 2), particle(4.0f, 3), particle(nan, 4)};

    RenderSystem::SortParticleDraws(draws);

    CHECK(draws[0].viewDepth == 8.0f && draws[1].viewDepth == 4.0f && draws[2].viewDepth == 2.0f);
    CHECK(std::isnan(draws[3].viewDepth) && std::isnan(draws[4].viewDepth));
    CHECK(draws[3].gathered == 1 && draws[4].gathered == 4);
}

void testAManyDrawSortWithNaNsIsStillOrdered() {
    // Past the size where std::sort stops using insertion sort, where a comparator
    // that is not a strict weak ordering can run the partition off the end of the
    // range. A fixed seed, so a failure is the same failure every time.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    std::mt19937 rng(20261001u);
    std::uniform_real_distribution<float> depth(-50.0f, 500.0f);

    std::vector<RenderSystem::TransparentDraw> draws;
    for (uint32_t i = 0; i < 4000; ++i) {
        const bool isNaN = rng() % 10 == 0;
        // Here and below, one draw a statement, the last argument first: see tools/draw_order.py.
        const int32_t key = static_cast<int32_t>(rng() % 3);
        const float z = isNaN ? nan : depth(rng);
        draws.push_back(blended(z, key, i));
    }
    RenderSystem::SortTransparentDraws(draws);

    bool seenNaN = false;
    bool ordered = true;
    for (size_t i = 0; i < draws.size(); ++i) {
        if (std::isnan(draws[i].viewDepth)) { seenNaN = true; continue; }
        if (seenNaN) ordered = false;                                   // a number after a NaN
        if (i > 0 && !std::isnan(draws[i - 1].viewDepth) && draws[i - 1].viewDepth < draws[i].viewDepth) {
            ordered = false;                                           // not back to front
        }
    }
    CHECK_MSG(ordered, "4000 draws with 10% NaN: every number before every NaN, back to front");
    CHECK_EQ(static_cast<int>(draws.size()), 4000);
}

void testFiniteDepthsSortExactlyAsTheyAlwaysDid() {
    // The NaN handling must cost real data nothing. On finite depths the old
    // comparator was a total order, so its result is unique: compare against it,
    // copied here, over data full of ties on depth and on sortKey.
    std::mt19937 rng(7u);
    std::vector<RenderSystem::TransparentDraw> draws;
    for (uint32_t i = 0; i < 3000; ++i) {
        const int32_t key = static_cast<int32_t>(rng() % 4);
        const float z = static_cast<float>(rng() % 40) * 0.5f - 3.0f;
        draws.push_back(blended(z, key, i));
    }
    std::vector<RenderSystem::TransparentDraw> reference = draws;
    std::sort(reference.begin(), reference.end(),
              [](const RenderSystem::TransparentDraw& lhs, const RenderSystem::TransparentDraw& rhs) {
                  if (lhs.viewDepth != rhs.viewDepth) return lhs.viewDepth > rhs.viewDepth;
                  if (lhs.sortKey != rhs.sortKey) return lhs.sortKey < rhs.sortKey;
                  return lhs.gathered < rhs.gathered;
              });

    RenderSystem::SortTransparentDraws(draws);

    bool same = true;
    for (size_t i = 0; i < draws.size(); ++i) same = same && draws[i].gathered == reference[i].gathered;
    CHECK_MSG(same, "3000 finite draws, heavy in ties, come out in exactly the old order");
}

void testTheBlendedSortIsAPermutationToo() {
    // Same claim for the pass where losing one is least visible: a blended
    // draw that vanished leaves the scene behind it looking correct.
    std::vector<RenderSystem::TransparentDraw> draws;
    for (uint32_t i = 0; i < 32; ++i) {
        RenderSystem::TransparentDraw d;
        d.viewDepth = static_cast<float>((i * 7919u) % 100u);
        d.sortKey = static_cast<int32_t>(i % 5);
        d.gathered = i;
        draws.push_back(d);
    }

    std::vector<uint32_t> before;
    for (const auto& d : draws) before.push_back(d.gathered);

    RenderSystem::SortTransparentDraws(draws);

    std::vector<uint32_t> after;
    for (const auto& d : draws) after.push_back(d.gathered);

    CHECK_EQ(after.size(), before.size());
    std::sort(before.begin(), before.end());
    std::sort(after.begin(), after.end());
    CHECK_MSG(before == after, "every blended draw survives the sort");
}

// --- S15: the sorting layer and the y rank ------------------------------------
//
// A layer is the FIRST key of both passes. In the blended pass it overrules depth
// (a blended draw does not write depth, so draw order is the picture); sortKey
// still does not. The y rank is the fourth key, after sortKey: a lower world y is
// drawn later, and a draw without ySort ranks as the farthest of its group. The
// reference comparators below are written out longhand, as the existing
// "exactly as they always did" case writes the old one, so the production
// comparators are held against a second statement of the rule.

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

RenderSystem::TransparentDraw layered(float depth, int32_t layer, int32_t key, float yRank, uint32_t gathered) {
    RenderSystem::TransparentDraw d;
    d.viewDepth = depth;
    d.sortLayer = layer;
    d.sortKey = key;
    d.yRank = yRank;
    d.gathered = gathered;
    return d;
}

RenderSystem::OpaqueDraw opaqueDraw(uint32_t id, int32_t layer, int32_t key, float yRank) {
    RenderSystem::OpaqueDraw d;
    d.meshID = id;
    d.sortLayer = layer;
    d.sortKey = key;
    d.yRank = yRank;
    return d;
}

std::vector<uint32_t> gatheredOrder(const std::vector<RenderSystem::TransparentDraw>& draws) {
    std::vector<uint32_t> order;
    for (const auto& d : draws) order.push_back(d.gathered);
    return order;
}

void testALayerOverrulesDepthInTheBlendedPass() {
    // The far draw is in the higher layer, so it is drawn AFTER the near one: the
    // layer is what a HUD strip or a foreground fringe is made of. Depth is only
    // consulted inside a layer.
    std::vector<RenderSystem::TransparentDraw> draws{
        layered(9.0f, 1, 0, kInf, 0), layered(1.0f, 0, 0, kInf, 1), layered(5.0f, 1, 0, kInf, 2)};

    RenderSystem::SortTransparentDraws(draws);

    CHECK_MSG(gatheredOrder(draws) == (std::vector<uint32_t>{1, 0, 2}),
              "layer 0 first, then layer 1 back to front: " + std::to_string(draws[0].gathered) +
              std::to_string(draws[1].gathered) + std::to_string(draws[2].gathered));
}

void testALayerOutranksSortKeyToo() {
    // The key still orders only inside a layer: a huge key in layer 0 does not
    // pass a small one in layer 1.
    std::vector<RenderSystem::TransparentDraw> draws{
        layered(3.0f, 1, -50, kInf, 0), layered(3.0f, 0, 4000, kInf, 1)};

    RenderSystem::SortTransparentDraws(draws);

    CHECK_MSG(draws[0].gathered == 1 && draws[1].gathered == 0, "layer first, key second");
}

void testNegativeLayersSortBehindZero() {
    std::vector<RenderSystem::TransparentDraw> draws{
        layered(1.0f, 0, 0, kInf, 0), layered(9.0f, -1, 0, kInf, 1), layered(5.0f, -2, 0, kInf, 2)};

    RenderSystem::SortTransparentDraws(draws);

    CHECK_MSG(gatheredOrder(draws) == (std::vector<uint32_t>{2, 1, 0}),
              "-2 then -1 then 0, whatever the depths");
}

void testLayerZeroEverywhereIsTodaysBlendedOrder() {
    // The property that lets the layer land: a scene that sets no layer (and no
    // ySort) sorts exactly as before. The reference is the comparator copied from
    // before the layer existed, over data heavy in ties on depth and on key.
    std::mt19937 rng(15u);
    std::vector<RenderSystem::TransparentDraw> draws;
    for (uint32_t i = 0; i < 3000; ++i) {
        const int32_t key = static_cast<int32_t>(rng() % 4);
        const float z = static_cast<float>(rng() % 40) * 0.5f - 3.0f;
        draws.push_back(layered(z, 0, key, kInf, i));
    }
    std::vector<RenderSystem::TransparentDraw> reference = draws;
    std::sort(reference.begin(), reference.end(),
              [](const RenderSystem::TransparentDraw& lhs, const RenderSystem::TransparentDraw& rhs) {
                  if (lhs.viewDepth != rhs.viewDepth) return lhs.viewDepth > rhs.viewDepth;
                  if (lhs.sortKey != rhs.sortKey) return lhs.sortKey < rhs.sortKey;
                  return lhs.gathered < rhs.gathered;
              });

    RenderSystem::SortTransparentDraws(draws);

    CHECK_MSG(gatheredOrder(draws) == gatheredOrder(reference),
              "3000 draws with layer 0 and no y rank come out in exactly the old order");
}

void testTheLayeredBlendedOrderMatchesALonghandReference() {
    // Every key at once, finite data, many ties: the rule written out as a tuple
    // compare. Layer ascending, depth descending, key ascending, rank descending,
    // gather order.
    std::mt19937 rng(16u);
    std::vector<RenderSystem::TransparentDraw> draws;
    for (uint32_t i = 0; i < 2000; ++i) {
        const float rank = (rng() % 3 == 0) ? kInf : static_cast<float>(static_cast<int>(rng() % 9) - 4);
        const int32_t key = static_cast<int32_t>(rng() % 3);
        const int32_t layer = static_cast<int32_t>(rng() % 3) - 1;
        const float z = static_cast<float>(rng() % 5);
        draws.push_back(layered(z, layer, key, rank, i));
    }
    std::vector<RenderSystem::TransparentDraw> reference = draws;
    std::stable_sort(reference.begin(), reference.end(),
                     [](const RenderSystem::TransparentDraw& a, const RenderSystem::TransparentDraw& b) {
                         if (a.sortLayer != b.sortLayer) return a.sortLayer < b.sortLayer;
                         if (a.viewDepth != b.viewDepth) return a.viewDepth > b.viewDepth;
                         if (a.sortKey != b.sortKey) return a.sortKey < b.sortKey;
                         if (a.yRank != b.yRank) return a.yRank > b.yRank;
                         return false;   // stable: gather order
                     });

    RenderSystem::SortTransparentDraws(draws);

    CHECK_MSG(gatheredOrder(draws) == gatheredOrder(reference),
              "layer, depth, key, rank, gather order: 2000 draws, one answer");
}

void testALowerWorldYIsDrawnLater() {
    // Same layer, depth and key: the draws are told apart by y alone, and the one
    // lowest in the world (the nearest to the bottom of a +y-up screen) is last.
    std::vector<RenderSystem::TransparentDraw> draws{
        layered(0.0f, 0, 0, 3.0f, 0), layered(0.0f, 0, 0, -1.0f, 1), layered(0.0f, 0, 0, 2.0f, 2)};

    RenderSystem::SortTransparentDraws(draws);

    CHECK_MSG(gatheredOrder(draws) == (std::vector<uint32_t>{0, 2, 1}),
              "y 3, then y 2, then y -1 last, on top");
}

void testADrawWithoutYSortIsTheFarthestOfItsGroup() {
    std::vector<RenderSystem::TransparentDraw> draws{
        layered(0.0f, 0, 0, 2.0f, 0), layered(0.0f, 0, 0, kInf, 1), layered(0.0f, 0, 0, -3.0f, 2),
        layered(0.0f, 0, 0, kInf, 3)};

    RenderSystem::SortTransparentDraws(draws);

    CHECK_MSG(gatheredOrder(draws) == (std::vector<uint32_t>{1, 3, 0, 2}),
              "the two without ySort first, in gather order, then the ranked ones by y");
}

void testSortKeyOutranksTheYRank() {
    // An authored key keeps its meaning: y orders only the draws that share one.
    std::vector<RenderSystem::TransparentDraw> draws{
        layered(0.0f, 0, 1, 50.0f, 0), layered(0.0f, 0, 0, -50.0f, 1)};

    RenderSystem::SortTransparentDraws(draws);

    CHECK_MSG(draws[0].gathered == 1 && draws[1].gathered == 0,
              "key 0 before key 1 whatever the y: the key is not a tie-break of the rank");
}

void testDepthOutranksTheYRank() {
    std::vector<RenderSystem::TransparentDraw> draws{
        layered(1.0f, 0, 0, 100.0f, 0), layered(8.0f, 0, 0, -5.0f, 1)};

    RenderSystem::SortTransparentDraws(draws);

    CHECK_MSG(draws[0].gathered == 1, "the farther draw is first: depth is consulted before y");
}

void testEqualRanksKeepGatherOrder() {
    std::vector<RenderSystem::TransparentDraw> draws;
    for (uint32_t i = 0; i < 6; ++i) draws.push_back(layered(0.0f, 0, 0, 1.5f, i));
    std::reverse(draws.begin(), draws.end());

    RenderSystem::SortTransparentDraws(draws);

    CHECK_MSG(gatheredOrder(draws) == (std::vector<uint32_t>{0, 1, 2, 3, 4, 5}), "equal ranks: gather order");
}

void testANaNYRankIsDrawnLastAndTheOrderStaysTotal() {
    // An entity at NaN is culled as visible, so a NaN y reaches the sort. It must
    // not break the strict weak ordering (the finite draws around it would come
    // out of order): NaN ranks last, which is the nearest, ties among NaNs fall
    // to gather order.
    std::vector<RenderSystem::TransparentDraw> draws{
        layered(0.0f, 0, 0, 1.0f, 0), layered(0.0f, 0, 0, kNaN, 1), layered(0.0f, 0, 0, 5.0f, 2),
        layered(0.0f, 0, 0, kNaN, 3), layered(0.0f, 0, 0, -2.0f, 4), layered(0.0f, 0, 0, kInf, 5)};

    RenderSystem::SortTransparentDraws(draws);

    CHECK_MSG(gatheredOrder(draws) == (std::vector<uint32_t>{5, 2, 0, 4, 1, 3}),
              "inf, 5, 1, -2, then the NaNs in gather order");

    std::mt19937 rng(17u);
    std::vector<RenderSystem::TransparentDraw> many;
    for (uint32_t i = 0; i < 4000; ++i) {
        const float rank = (rng() % 10 == 0) ? kNaN : static_cast<float>(rng() % 50) * 0.25f;
        many.push_back(layered(0.0f, 0, 0, rank, i));
    }
    RenderSystem::SortTransparentDraws(many);
    bool ordered = true;
    bool seenNaN = false;
    for (size_t i = 0; i < many.size(); ++i) {
        if (std::isnan(many[i].yRank)) { seenNaN = true; continue; }
        if (seenNaN) ordered = false;
        if (i > 0 && !std::isnan(many[i - 1].yRank) && many[i - 1].yRank < many[i].yRank) ordered = false;
    }
    CHECK_MSG(ordered, "4000 draws with 10% NaN rank: every number before every NaN, high rank first");
}

void testYRankForIsTheOriginPlusTheOffsetOnlyWhenOn() {
    CHECK_MSG(RenderSystem::YRankFor(false, 5.0f, 1.0f) == kInf, "off: no rank, whatever the y and offset");
    CHECK_MSG(RenderSystem::YRankFor(false, -7.0f, 0.0f) == kInf, "off is the same for a negative y");
    CHECK_NEAR(RenderSystem::YRankFor(true, 5.0f, 0.0f), 5.0f);
    CHECK_NEAR(RenderSystem::YRankFor(true, 5.0f, -1.5f), 3.5f);
    CHECK_NEAR(RenderSystem::YRankFor(true, -2.0f, 0.5f), -1.5f);
    CHECK_MSG(std::isnan(RenderSystem::YRankFor(true, kNaN, 0.0f)), "a NaN y stays NaN (the comparator ranks it)");
    CHECK_MSG(std::isnan(RenderSystem::YRankFor(true, 1.0f, kNaN)), "and so does a NaN offset");
    CHECK_MSG(RenderSystem::kNoYRank == kInf, "the 'no y-sort' rank is +infinity, the farthest");
}

void testTheRankIsReadFromTheWorldMatrixsTranslationColumnsY() {
    // The gather needs a device-resident mesh, so what it passes to YRankFor is reached here through YRankOf. A world matrix with a different number in every
    // translation slot, and a scale and a rotation that put other numbers where a wrong index would look: y is the SECOND of the translation column, and nothing else.
    RenderableComponent sorted;
    sorted.ySort = true;
    sorted.ySortOffset = 0.25f;
    glm::mat4 world = glm::rotate(glm::mat4(1.0f), 0.7f, glm::vec3(0.0f, 0.0f, 1.0f));
    world = glm::scale(world, glm::vec3(3.0f, 5.0f, 7.0f));
    world[3] = glm::vec4(11.0f, -2.0f, 13.0f, 1.0f);
    CHECK_NEAR(RenderSystem::YRankOf(sorted, world), -1.75f);

    RenderableComponent plain;
    CHECK_MSG(RenderSystem::YRankOf(plain, world) == kInf, "a renderable that did not ask for a y-sort has no rank, whatever its matrix");
    plain.ySortOffset = 4.0f;
    CHECK_MSG(RenderSystem::YRankOf(plain, world) == kInf, "and an offset alone does not make one");

    sorted.ySortOffset = 0.0f;
    CHECK_NEAR(RenderSystem::YRankOf(sorted, glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 2.0f, 3.0f))), 2.0f);
    glm::mat4 parentedAndMoved = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 10.0f, 0.0f)) * glm::translate(glm::mat4(1.0f), glm::vec3(5.0f, -3.0f, 0.0f));
    CHECK_NEAR(RenderSystem::YRankOf(sorted, parentedAndMoved), 7.0f);
}

void testOpaqueLayerThenKeyThenRank() {
    std::vector<RenderSystem::OpaqueDraw> draws{
        opaqueDraw(1, 1, 0, kInf), opaqueDraw(2, 0, 5, kInf), opaqueDraw(3, 0, 0, kInf),
        opaqueDraw(4, 0, 0, 4.0f), opaqueDraw(5, 0, 0, -4.0f), opaqueDraw(6, 0, 0, kInf)};

    CHECK(RenderSystem::SortOpaqueDraws(draws));

    CHECK_MSG(meshOrder(draws) == (std::vector<uint32_t>{3, 6, 4, 5, 2, 1}),
              "layer 0: key 0 (no rank in gather order, then y 4, then y -4), key 5; then layer 1");
}

void testOpaqueSortIsStableOnEverything() {
    std::vector<RenderSystem::OpaqueDraw> draws;
    for (uint32_t i = 0; i < 12; ++i) draws.push_back(opaqueDraw(i, 2, 3, 1.0f));
    CHECK(RenderSystem::SortOpaqueDraws(draws));
    CHECK_MSG(meshOrder(draws) == (std::vector<uint32_t>{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}),
              "equal on every key: the gather order, untouched");
}

void testTheOpaqueEarlyOutFiresOnlyWhenNothingHasAnOpinion() {
    {
        std::vector<RenderSystem::OpaqueDraw> draws;
        for (uint32_t i = 0; i < 10; ++i) draws.push_back(opaqueDraw(i, 0, 0, kInf));
        const std::vector<uint32_t> before = meshOrder(draws);
        CHECK_MSG(!RenderSystem::SortOpaqueDraws(draws), "no layer, key or rank: nothing done");
        CHECK_MSG(meshOrder(draws) == before, "and the list untouched");
    }
    {
        std::vector<RenderSystem::OpaqueDraw> draws{opaqueDraw(0, 0, 0, kInf), opaqueDraw(1, -1, 0, kInf)};
        CHECK_MSG(RenderSystem::SortOpaqueDraws(draws), "one layer is an opinion");
        CHECK_MSG(draws[0].meshID == 1, "and it is honoured");
    }
    {
        std::vector<RenderSystem::OpaqueDraw> draws{opaqueDraw(0, 0, 0, kInf), opaqueDraw(1, 0, 0, 2.0f),
                                                    opaqueDraw(2, 0, 0, 1.0f)};
        CHECK_MSG(RenderSystem::SortOpaqueDraws(draws), "one finite rank is an opinion");
        CHECK_MSG(meshOrder(draws) == (std::vector<uint32_t>{0, 1, 2}), "no ySort first, then y 2, then y 1");
    }
    {
        std::vector<RenderSystem::OpaqueDraw> draws{opaqueDraw(0, 0, 0, kInf), opaqueDraw(1, 0, 0, kNaN),
                                                    opaqueDraw(2, 0, 0, 3.0f)};
        CHECK_MSG(RenderSystem::SortOpaqueDraws(draws), "a NaN rank is an opinion too");
        CHECK_MSG(meshOrder(draws) == (std::vector<uint32_t>{0, 2, 1}), "and the NaN is last");
    }
}

void testTheLayeredOpaqueOrderMatchesALonghandReference() {
    std::mt19937 rng(18u);
    std::vector<RenderSystem::OpaqueDraw> draws;
    for (uint32_t i = 0; i < 2000; ++i) {
        const float rank = (rng() % 3 == 0) ? kInf : static_cast<float>(static_cast<int>(rng() % 9) - 4);
        const int32_t key = static_cast<int32_t>(rng() % 3);
        const int32_t layer = static_cast<int32_t>(rng() % 3) - 1;
        draws.push_back(opaqueDraw(i, layer, key, rank));
    }
    std::vector<RenderSystem::OpaqueDraw> reference = draws;
    std::stable_sort(reference.begin(), reference.end(),
                     [](const RenderSystem::OpaqueDraw& a, const RenderSystem::OpaqueDraw& b) {
                         if (a.sortLayer != b.sortLayer) return a.sortLayer < b.sortLayer;
                         if (a.sortKey != b.sortKey) return a.sortKey < b.sortKey;
                         if (a.yRank != b.yRank) return a.yRank > b.yRank;
                         return false;
                     });

    CHECK(RenderSystem::SortOpaqueDraws(draws));

    CHECK_MSG(meshOrder(draws) == meshOrder(reference), "layer, key, rank, gather order: 2000 draws, one answer");
}

void testTheLayeredSortsAreAPermutation() {
    std::vector<RenderSystem::TransparentDraw> blendedDraws;
    std::vector<RenderSystem::OpaqueDraw> opaqueDraws;
    for (uint32_t i = 0; i < 64; ++i) {
        blendedDraws.push_back(layered(static_cast<float>(i % 7), static_cast<int32_t>(i % 3), static_cast<int32_t>(i % 5),
                                       (i % 4 == 0) ? kInf : static_cast<float>(i % 9), i));
        opaqueDraws.push_back(opaqueDraw(i, static_cast<int32_t>(i % 3), static_cast<int32_t>(i % 5),
                                         (i % 4 == 0) ? kInf : static_cast<float>(i % 9)));
    }
    RenderSystem::SortTransparentDraws(blendedDraws);
    RenderSystem::SortOpaqueDraws(opaqueDraws);

    std::vector<uint32_t> a = gatheredOrder(blendedDraws);
    std::vector<uint32_t> b = meshOrder(opaqueDraws);
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    bool same = a.size() == 64 && b.size() == 64;
    for (uint32_t i = 0; same && i < 64; ++i) same = a[i] == i && b[i] == i;
    CHECK_MSG(same, "every draw of both passes survives, exactly once");
}

void testAnUntouchedStatsBlockIsAllZeroes() {
    // The class of bug the renderer documents having shipped: a counter nobody
    // initialised read zero for every frame the engine ever rendered. Cheap to
    // state, and it is the check a new field is most likely to fail.
    const RenderSystem::Stats stats;
    CHECK_EQ(stats.drawn, uint32_t{0});
    CHECK_EQ(stats.culled, uint32_t{0});
    CHECK_EQ(stats.transparentDrawn, uint32_t{0});
    CHECK_EQ(stats.drawCalls, uint32_t{0});
    CHECK_EQ(stats.particlesDrawn, uint32_t{0});
    CHECK_EQ(stats.shadowDrawn, uint32_t{0});
    CHECK_EQ(stats.shadowCulled, uint32_t{0});
    CHECK_EQ(stats.skinnedMatrices, uint32_t{0});
    CHECK_EQ(stats.shadowPassesSkipped, uint32_t{0});
}

void runTests() {
    testBlendedDrawsGoBackToFront();
    testSomethingBehindTheCameraSortsBehind();
    testCoplanarQuadsAreOrderedByTheirSortKey();
    testDepthStillBeatsTheSortKey();
    testTwoDrawsAgreeingOnEverythingKeepGatherOrder();
    testAHaloBetweenTwoSpritesIsThreeRuns();
    testAPremultipliedSpriteBetweenTwoPanesStaysBetweenThem();
    testThreeBlendsCutARunAtEveryChangeAndNowhereElse();
    testEachMaterialBlendNamesItsEquation();
    testNeighboursThatBlendAlikeShareARun();
    testAFrameWithNoGlowIsOneRun();
    testNothingBlendedIsNoRuns();
    testAGlowAddsAndAPaneMixes();
    testAListWithNoBiasedDrawGivesTheRunsOfToday();
    testABiasedDrawBetweenTwoUnbiasedOnesOfOneBlendIsThreeRuns();
    testASurfaceShaderCutsTheRunsAndMovesNothing();
    testBiasedNeighboursShareARunAndBlendStillCutsIt();
    testTheBiasDoesNotEnterTheSort();
    testNoKeysMeansNoReorderAtAll();
    testAHigherKeyIsSubmittedLater();
    testEqualKeysKeepTheOrderTheyArrivedIn();
    testNegativeKeysSortBehindZero();
    testAnEmptyListIsNotAReorder();

    testParticlesGoBackToFront();
    testAParticleBehindTheCameraSortsBehind();
    testABurstAtOneDepthKeepsGatherOrder();
    testTheParticleSortIsAPermutationToo();
    testParticlesOfOneKindAreOneRun();
    testEveryPartOfTheKeyCutsARunAndNothingElseDoes();
    testAlternatingKeysAreAsManyRunsAsParticlesInOrder();
    testABurstOfTwoEmittersAtOneDepthIsTwoRuns();

    testAModelWithOneSurfaceCostsOneDrawCall();
    testAMultiSurfaceModelCostsOneCallPerSurface();
    testSortingIsAPermutationAndLosesNothing();
    testTheBlendedSortIsAPermutationToo();
    testANaNDepthSortsAfterEveryNumber();
    testANaNParticleDepthSortsAfterEveryNumber();
    testAManyDrawSortWithNaNsIsStillOrdered();
    testFiniteDepthsSortExactlyAsTheyAlwaysDid();
    testAnUntouchedStatsBlockIsAllZeroes();

    // S15: the sorting layer and the y rank.
    testALayerOverrulesDepthInTheBlendedPass();
    testALayerOutranksSortKeyToo();
    testNegativeLayersSortBehindZero();
    testLayerZeroEverywhereIsTodaysBlendedOrder();
    testTheLayeredBlendedOrderMatchesALonghandReference();
    testALowerWorldYIsDrawnLater();
    testADrawWithoutYSortIsTheFarthestOfItsGroup();
    testSortKeyOutranksTheYRank();
    testDepthOutranksTheYRank();
    testEqualRanksKeepGatherOrder();
    testANaNYRankIsDrawnLastAndTheOrderStaysTotal();
    testYRankForIsTheOriginPlusTheOffsetOnlyWhenOn();
    testTheRankIsReadFromTheWorldMatrixsTranslationColumnsY();
    testOpaqueLayerThenKeyThenRank();
    testOpaqueSortIsStableOnEverything();
    testTheOpaqueEarlyOutFiresOnlyWhenNothingHasAnOpinion();
    testTheLayeredOpaqueOrderMatchesALonghandReference();
    testTheLayeredSortsAreAPermutation();
}

} // namespace

TEST_MAIN("test_draworder", 180)

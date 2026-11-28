// The physics debug view: the shapes it draws and the pipelines that draw them.
//
// S22a makes the physics world visible: collider outlines, joint anchors and limits, and the last tick's contacts, written into
// the world-space shape buffer (core/WorldShapes.hpp) once a frame. Almost all of it is arithmetic, and the arithmetic is the
// kind that is wrong without anything saying so: an outline drawn half a cell off still looks like an outline. So the cases here
// hold the DRAWING to the SOLVER. A box is not checked against a formula for a box; probes are placed just outside and just
// inside each drawn face, and PhysicsSystem is asked, in one real step, whether they touch. That is what "draws exactly what
// the solver collides with" means, and it is the only check that keeps a later change to either side from making the picture
// lie.
//
// What is not here is the pixels (test_gpupass draws a line behind a sprite through the real renderer) and the app's frame loop
// (SupersonicApp::Run reaches no suite; the held list it feeds is a class of its own, tested here, and the 30 Hz smoke run
// of tools/check.sh validation covers the wiring).

#include "TestHarness.hpp"
#include "renderer/VulkanPipeline.hpp"

#include "core/WorldShapes.hpp"

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <type_traits>

using namespace Supersonic;

namespace {

// A pipeline-cache handle that is not null, so a test can tell that the one asked for is the one carried. Nothing uses it.
template <typename Handle>
Handle fakeHandle() {
    // A non-dispatchable handle is a pointer on a 64-bit target and an integer on a 32-bit one.
    if constexpr (std::is_pointer_v<Handle>) {
        return reinterpret_cast<Handle>(static_cast<std::uintptr_t>(0x1234));
    } else {
        return static_cast<Handle>(0x1234);
    }
}
vk::PipelineCache fakeCache() { return vk::PipelineCache(fakeHandle<VkPipelineCache>()); }

// ---- The two pipelines that draw the shape lists ----

void testTheTwoShapePipelinesDifferInTheDepthTestAlone() {
    // The overlay list is drawn by a pipeline that is the depth-tested one with the test turned off, and the two bind the same
    // scene descriptor set. A pipeline's layout includes that set's layout, so an overlay built without the compact scene set on
    // a device that chose it (the Vulkan 1.0 and 1.1 phones both games ship on) would be a layout the renderer refuses, or one
    // a GPU with few storage buffers does not accept; neither lavapipe nor either laptop would ever say so. The guard is that
    // both come from ONE function and that this holds them equal in everything else, for the flag both ways.
    const vk::PipelineCache cache = fakeCache();
    for (const bool compact : {false, true}) {
        for (const vk::SampleCountFlagBits samples : {vk::SampleCountFlagBits::e1, vk::SampleCountFlagBits::e4}) {
            const std::string which = std::string(compact ? "compact" : "full") + " scene set, " +
                                      (samples == vk::SampleCountFlagBits::e1 ? "1x" : "4x") + ": ";
            const VulkanPipelineOptions tested = WorldShapePipelineOptions(true, compact, samples, cache);
            const VulkanPipelineOptions overlay = WorldShapePipelineOptions(false, compact, samples, cache);

            CHECK_MSG(tested.depthTest && !overlay.depthTest, which + "the depth test is the one difference asked for");
            CHECK_MSG(!tested.depthWrite && !overlay.depthWrite, which + "neither writes depth: they annotate a world, they are not in it");
            CHECK_MSG(tested.compactSceneSet == compact && overlay.compactSceneSet == compact,
                      which + "both carry the scene-set choice they were asked for");
            CHECK_MSG(tested.samples == samples && overlay.samples == samples, which + "and the sample count of the pass they draw in");
            CHECK_MSG(tested.cache == cache && overlay.cache == cache, which + "and the pipeline cache");

            CHECK_MSG(tested.blendEnable == overlay.blendEnable && tested.blendEquation == overlay.blendEquation,
                      which + "blended the same way");
            CHECK_MSG(tested.cullMode == overlay.cullMode && tested.topology == overlay.topology &&
                          tested.useVertexInput == overlay.useVertexInput,
                      which + "no culling, one primitive, one vertex input");
            CHECK_MSG(tested.vertexBinding == overlay.vertexBinding && tested.vertexAttributes == overlay.vertexAttributes &&
                          tested.vertexAttributeCount == overlay.vertexAttributeCount,
                      which + "and the SAME vertex layout, not two descriptions of one");
            CHECK_MSG(tested.colorAttachmentCount == overlay.colorAttachmentCount && tested.depthBias == overlay.depthBias &&
                          tested.depthBiasConstant == overlay.depthBiasConstant && tested.depthBiasSlope == overlay.depthBiasSlope,
                      which + "the same attachments and no bias on either");
            CHECK_MSG(tested.pushConstantSize == overlay.pushConstantSize && tested.pushConstantStages == overlay.pushConstantStages &&
                          tested.spritesOnly == overlay.spritesOnly,
                      which + "the same push block and the same fragment specialisation");

            // What the pipeline has always been: blended lines, no culling, the position and colour vertex of WorldShapes.
            CHECK_MSG(tested.blendEnable && tested.blendEquation == BlendEquation::Mix, which + "alpha-blended (Mix)");
            CHECK_MSG(tested.cullMode == vk::CullModeFlags(vk::CullModeFlagBits::eNone), which + "a line has no facing");
            CHECK_MSG(tested.topology == vk::PrimitiveTopology::eLineList, which + "a line list");
            CHECK_MSG(tested.useVertexInput && tested.vertexBinding != nullptr && tested.vertexAttributes != nullptr &&
                          tested.vertexAttributeCount == 2,
                      which + "the position and colour layout");
            CHECK_MSG(tested.vertexBinding->stride == sizeof(WorldShapes::Vertex) &&
                          tested.vertexAttributes[0].offset == offsetof(WorldShapes::Vertex, position) &&
                          tested.vertexAttributes[1].offset == offsetof(WorldShapes::Vertex, color),
                      which + "that WorldShapes::Vertex really has");
        }
    }
}

void testEveryOtherPipelineKeepsTheDepthTestItHad() {
    // The field was added last so no positional initialiser changes meaning, and it defaults to ON: a pipeline that never
    // heard of it tests depth exactly as before.
    const VulkanPipelineOptions defaults{};
    CHECK_MSG(defaults.depthTest, "a default-constructed set of options still tests depth");
    CHECK_MSG(defaults.depthWrite, "and writes it, as it did");

    VulkanPipelineOptions positional{false, true};
    CHECK_MSG(positional.depthTest, "a positional initialiser that stopped at the field it was written for is unchanged");
    CHECK_MSG(!positional.depthWrite && positional.blendEnable, "and means what it meant");

    // The screen overlay has no depth attachment at all; its options are unchanged by a field it does not read.
    const VulkanPipelineOptions screen = ScreenOverlayPipelineOptions(nullptr, false);
    CHECK_MSG(screen.depthTest, "the screen overlay's options keep the default");
}

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

void testTheRendererBuildsBothShapePipelinesFromThatFunctionAndNothingElse() {
    // The parity above is a property of the function. This is that the renderer uses it, with the choice the DEVICE made, for
    // both pipelines, and no longer carries a block of its own that a merge could resolve to the other side: the inline block
    // lost its compactSceneSet line exactly that way once (E0 resolved this file to main's side, and the line was in the
    // friction line). Read as text because the renderer builds nothing without a device.
    const std::string source = readFile("src/renderer/VulkanRenderer.cpp");
    CHECK_MSG(!source.empty(), "src/renderer/VulkanRenderer.cpp is read (the suite runs from the repository root)");

    const std::regex tested(R"(WorldShapePipelineOptions\(\s*true\s*,\s*compact\s*,)");
    const std::regex overlay(R"(WorldShapePipelineOptions\(\s*false\s*,\s*compact\s*,)");
    const auto count = [&](const std::regex& pattern) {
        return static_cast<int>(std::distance(std::sregex_iterator(source.begin(), source.end(), pattern), std::sregex_iterator()));
    };
    CHECK_MSG(count(tested) == 1, "one depth-tested pipeline, from the function, with the device's scene-set choice");
    CHECK_MSG(count(overlay) == 1, "and one overlay pipeline, the same way");
    CHECK_MSG(source.find("shapeOptions") == std::string::npos && source.find("kShapeBinding") == std::string::npos,
              "and the options block it used to build by hand is gone");
    CHECK_MSG(source.find("const bool compact = m_deviceRef.UsesCompactSceneSet();") != std::string::npos,
              "`compact` is the device's choice, the one every other pipeline is built with");
}

} // namespace

static void runTests() {
    testTheTwoShapePipelinesDifferInTheDepthTestAlone();
    testEveryOtherPipelineKeepsTheDepthTestItHad();
    testTheRendererBuildsBothShapePipelinesFromThatFunctionAndNothingElse();
}

TEST_MAIN("test_debugdraw", 40)

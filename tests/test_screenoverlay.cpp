// The screen overlay: quads drawn over the finished image in display values.
//
// What a suite can hold without a device is the part a game relies on: that a
// quad lands where its fractions say, shows the part of its texture it names,
// keeps the order it was added in, is blended as a picture over what is behind
// it, and that the C++ statement of the vertex table is the one the shader
// actually carries. The pixels themselves need a device; the Magic Portals
// captures in the remaster's step 39 are where they were looked at.
//
// And the composite it is drawn over: the numbers BloomPass hands
// bloom_composite.frag for each RenderSettings::SceneEncoding, and that the
// shader's branches are numbered as the enum is (remaster step 43). And the CPU
// twin of the three post-chain shaders (renderer/CompositeMath.hpp): held to
// bytes worked out by hand and to the constants of the shaders it copies, so
// that test_gpupass can hold what BloomPass draws to it.

#include "TestHarness.hpp"
#include "core/Accessibility.hpp"
#include "core/Components.hpp"
#include "core/Decals.hpp"
#include "core/FiniteNumbers.hpp"
#include "core/Light2D.hpp"
#include "core/Log.hpp"
#include "core/MaterialSystem.hpp"
#include "core/RenderSettings.hpp"
#include "core/RenderSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScreenOverlay.hpp"
#include "core/ShaderNumbers.hpp"
#include "renderer/BloomPass.hpp"
#include "renderer/CompositeMath.hpp"
#include "renderer/FogHeight.hpp"
#include "renderer/PostPlan.hpp"
#include "renderer/SpotLight.hpp"
#include "renderer/VulkanPipeline.hpp"

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

bool near2(const glm::vec2& a, const glm::vec2& b, float eps = 1e-5f) {
    return std::fabs(a.x - b.x) <= eps && std::fabs(a.y - b.y) <= eps;
}

ScreenOverlay::Quad quadAt(const glm::vec2& min, const glm::vec2& max) {
    ScreenOverlay::Quad quad;
    quad.min = min;
    quad.max = max;
    return quad;
}

void testAWholeImageQuadCoversClipSpaceTopLeftFirst() {
    const ScreenOverlay::Quad whole = quadAt(glm::vec2(0.0f), glm::vec2(1.0f));
    // Vertex 0 is the top-left corner, and Vulkan's clip space puts the top of
    // the image at y = -1. A flip here would draw every HUD upside down.
    CHECK_MSG(near2(ScreenOverlay::CornerOf(whole, 0).clip, glm::vec2(-1.0f, -1.0f)), "top-left is (-1, -1)");
    CHECK_MSG(near2(ScreenOverlay::CornerOf(whole, 2).clip, glm::vec2(1.0f, 1.0f)), "bottom-right is (1, 1)");
    CHECK_MSG(near2(ScreenOverlay::CornerOf(whole, 5).clip, glm::vec2(-1.0f, 1.0f)), "bottom-left is (-1, 1)");
    CHECK_MSG(near2(ScreenOverlay::CornerOf(whole, 1).clip, glm::vec2(1.0f, -1.0f)), "top-right is (1, -1)");
}

void testACornerButtonLandsOnItsPixels() {
    // The Magic Portals pause button: 32 of 455.11 design units wide, flush in
    // the top-right corner of a 1280x720 image, which the original draws at
    // pixels 1190..1280 x 0..90.
    const glm::vec2 view(1280.0f / 2.8125f, 256.0f);
    const ScreenOverlay::Quad pause = quadAt(glm::vec2((view.x - 32.0f) / view.x, 0.0f),
                                             glm::vec2(1.0f, 32.0f / view.y));
    const glm::vec2 topLeftPx = (ScreenOverlay::CornerOf(pause, 0).clip + 1.0f) * 0.5f * glm::vec2(1280.0f, 720.0f);
    const glm::vec2 bottomRightPx =
        (ScreenOverlay::CornerOf(pause, 2).clip + 1.0f) * 0.5f * glm::vec2(1280.0f, 720.0f);
    CHECK_MSG(near2(topLeftPx, glm::vec2(1190.0f, 0.0f), 1e-2f), "its top-left pixel is (1190, 0)");
    CHECK_MSG(near2(bottomRightPx, glm::vec2(1280.0f, 90.0f), 1e-2f), "and it ends at (1280, 90)");
}

void testTheSixVerticesAreTwoTrianglesCoveringTheRectangle() {
    const ScreenOverlay::Quad quad = quadAt(glm::vec2(0.25f, 0.5f), glm::vec2(0.75f, 1.0f));
    // Each triangle's area, in fractions; together they must be the rectangle's,
    // with neither degenerate - a repeated corner would leave half a quad.
    const auto area = [&quad](int a, int b, int c) {
        const glm::vec2 p = ScreenOverlay::CornerOf(quad, a).clip;
        const glm::vec2 q = ScreenOverlay::CornerOf(quad, b).clip;
        const glm::vec2 r = ScreenOverlay::CornerOf(quad, c).clip;
        return 0.5f * std::fabs((q.x - p.x) * (r.y - p.y) - (r.x - p.x) * (q.y - p.y)) * 0.25f;
    };
    const float first = area(0, 1, 2);
    const float second = area(3, 4, 5);
    CHECK_MSG(first > 0.0f && second > 0.0f, "neither triangle is degenerate");
    CHECK_MSG(std::fabs(first + second - 0.5f * 0.5f) < 1e-5f,
              "and together they are the rectangle: " + std::to_string(first + second));
    CHECK_EQ(ScreenOverlay::kVerticesPerQuad, 6);
}

void testTheTextureRectangleRidesTheSameCorners() {
    // One glyph of a font page: the corner that is the quad's top-left samples
    // the cell's top-left.
    ScreenOverlay::Quad glyph = quadAt(glm::vec2(0.1f), glm::vec2(0.2f));
    glyph.uvMin = glm::vec2(0.5f, 0.25f);
    glyph.uvMax = glm::vec2(0.625f, 0.5f);
    CHECK_MSG(near2(ScreenOverlay::CornerOf(glyph, 0).uv, glm::vec2(0.5f, 0.25f)), "top-left samples uvMin");
    CHECK_MSG(near2(ScreenOverlay::CornerOf(glyph, 2).uv, glm::vec2(0.625f, 0.5f)), "bottom-right samples uvMax");
    CHECK_MSG(near2(ScreenOverlay::CornerOf(glyph, 7).uv, ScreenOverlay::CornerOf(glyph, 1).uv),
              "an index past five wraps rather than reading past the table");
}

void testATurnedQuadTurnsInSquarePixels() {
    // A 64 x 16 px arrow centred at (640, 360) on a 1280 x 720 image, turned 90
    // degrees counter-clockwise: in square pixels it stands 16 wide and 64 tall,
    // its right end - the first corner's right neighbour - now at the top.
    const glm::vec2 image(1280.0f, 720.0f);
    ScreenOverlay::Quad arrow = quadAt(glm::vec2(608.0f, 352.0f) / image, glm::vec2(672.0f, 368.0f) / image);
    arrow.basis = ScreenOverlay::Rotation(glm::radians(90.0f), image.x / image.y);
    const auto px = [&](int index) { return (ScreenOverlay::CornerOf(arrow, index).clip + 1.0f) * 0.5f * image; };
    CHECK_MSG(near2(px(0), glm::vec2(632.0f, 392.0f), 1e-3f), "the top-left corner turns down to (632, 392)");
    CHECK_MSG(near2(px(1), glm::vec2(632.0f, 328.0f), 1e-3f), "the top-right corner turns up to (632, 328)");
    CHECK_MSG(near2(px(2), glm::vec2(648.0f, 328.0f), 1e-3f), "the bottom-right corner to (648, 328)");
    CHECK_MSG(near2(px(5), glm::vec2(648.0f, 392.0f), 1e-3f), "and the bottom-left to (648, 392)");
    CHECK_MSG(near2(ScreenOverlay::CornerOf(arrow, 0).uv, glm::vec2(0.0f)), "the texture turns with it");

    // 23 degrees, the popup's arrow: every corner stays 33 px from the centre.
    arrow.basis = ScreenOverlay::Rotation(glm::radians(23.0f), image.x / image.y);
    bool round = true;
    for (int i = 0; i < ScreenOverlay::kVerticesPerQuad; ++i) {
        round = round && std::fabs(glm::length(px(i) - glm::vec2(640.0f, 360.0f)) - std::sqrt(32.0f * 32.0f + 8.0f * 8.0f)) < 1e-3f;
    }
    CHECK_MSG(round, "a turn keeps each corner's distance from the centre in pixels");
    CHECK_MSG(px(1).y < 360.0f - 8.0f, "and counter-clockwise lifts the right end");

    // Unturned, the identity, and the arithmetic is the one it always was.
    CHECK(ScreenOverlay::Rotation(0.0f, 16.0f / 9.0f) == glm::mat2(1.0f));
    const ScreenOverlay::Quad plain = quadAt(glm::vec2(0.1f, 0.2f), glm::vec2(0.3f, 0.7f));
    CHECK(ScreenOverlay::CornerOf(plain, 2).clip == glm::mix(plain.min, plain.max, glm::vec2(1.0f)) * 2.0f - 1.0f);
}

void testQuadsKeepTheOrderTheyWereAddedIn() {
    // No depth and no sort: the order of Add is the order of drawing, which is
    // what lets a game put a black between two of its own pictures.
    ScreenOverlay overlay;
    CHECK(overlay.Empty());
    for (int i = 0; i < 5; ++i) {
        ScreenOverlay::Quad quad;
        quad.color = glm::vec4(static_cast<float>(i));
        quad.texture = "layer" + std::to_string(i) + ".png";
        overlay.Add(quad);
    }
    CHECK_EQ(static_cast<int>(overlay.Quads().size()), 5);
    bool ordered = true;
    for (int i = 0; i < 5; ++i) {
        ordered = ordered && overlay.Quads()[static_cast<std::size_t>(i)].texture ==
                                 "layer" + std::to_string(i) + ".png";
    }
    CHECK_MSG(ordered, "quads come back in the order they were added");
}

void testClearEmptiesTheListAndTheDropCount() {
    ScreenOverlay overlay;
    for (std::size_t i = 0; i < ScreenOverlay::kMaxQuads + 3; ++i) overlay.Add(ScreenOverlay::Quad{});
    CHECK_EQ(overlay.Quads().size(), ScreenOverlay::kMaxQuads);
    CHECK_EQ(overlay.DroppedQuads(), std::size_t{3});
    overlay.Clear();
    CHECK(overlay.Empty());
    CHECK_EQ(overlay.DroppedQuads(), std::size_t{0});
}

void testTheOverlayBlendsAsAPictureOverWhatIsThere() {
    // The pipeline the renderer builds for it: blended, mixing rather than
    // adding. In display values that is exactly Ethanon's and ImGui's
    // src * a + dst * (1 - a), so a translucent white over a background b reads
    // a + (1 - a) * b whatever b is.
    VulkanPipelineOptions options{};
    options.blendEnable = true;
    const vk::PipelineColorBlendAttachmentState blend = ColorBlendFor(options);
    CHECK(blend.blendEnable == VK_TRUE);
    CHECK(blend.srcColorBlendFactor == vk::BlendFactor::eSrcAlpha);
    CHECK(blend.dstColorBlendFactor == vk::BlendFactor::eOneMinusSrcAlpha);
    CHECK(blend.colorBlendOp == vk::BlendOp::eAdd);
    CHECK_EQ(sizeof(ScreenOverlayPushConstants), std::size_t{64});
}

void testTheShaderCarriesTheSameVertexTable() {
    // screen_overlay.vert builds its corners from a table of its own, and
    // CornerOf states the same table in C++. Nothing would notice them
    // disagreeing but a picture with a triangle missing, so they are compared.
    std::ifstream file("assets/shaders/screen_overlay.vert");
    CHECK_MSG(file.good(), "assets/shaders/screen_overlay.vert opens (the suite runs from the project root)");
    if (!file.good()) return;
    std::stringstream text;
    text << file.rdbuf();
    const std::string source = text.str();
    const std::size_t table = source.find("kCorners[6]");
    CHECK_MSG(table != std::string::npos, "the shader declares kCorners[6]");
    if (table == std::string::npos) return;
    const std::size_t end = source.find(");", table);
    const std::string body = source.substr(table, end - table);
    const std::regex pair(R"(vec2\(\s*([0-9.]+)\s*,\s*([0-9.]+)\s*\))");
    std::vector<glm::vec2> corners;
    for (auto it = std::sregex_iterator(body.begin(), body.end(), pair); it != std::sregex_iterator(); ++it) {
        corners.emplace_back(std::stof((*it)[1].str()), std::stof((*it)[2].str()));
    }
    CHECK_EQ(static_cast<int>(corners.size()), ScreenOverlay::kVerticesPerQuad);
    const ScreenOverlay::Quad unit = quadAt(glm::vec2(0.0f), glm::vec2(1.0f));
    bool same = corners.size() == static_cast<std::size_t>(ScreenOverlay::kVerticesPerQuad);
    for (std::size_t i = 0; same && i < corners.size(); ++i) {
        same = near2(ScreenOverlay::CornerOf(unit, static_cast<int>(i)).uv, corners[i]);
    }
    CHECK_MSG(same, "and its six corners are CornerOf's, in the same order");

    // The turn: the push block's fourth vec4 is the basis ScreenOverlayPushConstants
    // sends after the colour, and the shader turns the corner about the centre the
    // way CornerOf does, only when the basis is not the identity.
    const std::size_t colour = source.find("vec4 color;");
    const std::size_t basis = source.find("vec4 basis;");
    CHECK_MSG(colour != std::string::npos && basis != std::string::npos && basis > colour &&
                  source.find("vec4", colour + 1) == basis,
              "the shader's push block carries vec4 basis straight after vec4 color");
    CHECK_MSG(source.find("if (quad.basis != vec4(1.0, 0.0, 0.0, 1.0))") != std::string::npos &&
                  source.find("at = centre + mat2(quad.basis.xy, quad.basis.zw) * (at - centre);") != std::string::npos,
              "and turns a corner about the rectangle's centre as CornerOf does, identity excepted");
}

void testTheCompositeUnderTheOverlayIsUnchangedByDefault() {
    // The overlay loads whatever the composite wrote. With every setting at its
    // default the composite must be handed exactly the four numbers it always
    // was - (intensity, exposure, 0, 0) - or every existing scene's pixels move
    // before the overlay draws a thing.
    BloomPass::Settings settings{};
    settings.intensity = 0.55f;
    settings.exposure = 1.0f;
    const glm::vec4 value = BloomPass::CompositeValue(settings);
    CHECK(BloomPass::RunsBloomChain(settings));
    CHECK_NEAR(value.x, 0.55f);
    CHECK_NEAR(value.y, 1.0f);
    CHECK_MSG(value.z == 0.0f && value.w == 0.0f, "the two new numbers are zero by default");
}

void testADisplayEncodedCompositeRunsNoBloomWhateverItsIntensity() {
    BloomPass::Settings settings{};
    settings.intensity = 2.0f;
    settings.exposure = 0.75f;
    settings.encoding = RenderSettings::SceneEncoding::DisplayEncoded;
    glm::vec4 value = BloomPass::CompositeValue(settings);
    CHECK_MSG(!BloomPass::RunsBloomChain(settings), "no bright or blur pass is recorded");
    CHECK_MSG(value.x == 0.0f, "and the composite adds no bloom, whatever the scene's intensity");
    CHECK_NEAR(value.y, 0.75f);
    CHECK_MSG(value.z == 2.0f, "DisplayEncoded reaches the shader as 2");
    CHECK_MSG(value.w == 0.0f, "quantisation is its own switch");

    settings.quantize = RenderSettings::OutputQuantize::Rgb565;
    value = BloomPass::CompositeValue(settings);
    CHECK_MSG(value.w == 1.0f, "and Rgb565 reaches it as 1");

    // Only DisplayEncoded skips the chain: a linear scene without a tone map
    // still has radiance above white for the bloom to find.
    settings.encoding = RenderSettings::SceneEncoding::LinearNoToneMap;
    value = BloomPass::CompositeValue(settings);
    CHECK(BloomPass::RunsBloomChain(settings));
    CHECK_NEAR(value.x, 2.0f);
    CHECK_MSG(value.z == 1.0f, "LinearNoToneMap reaches the shader as 1");
}

void testTheCompositeShaderBranchesOnTheEnumsNumbers() {
    // bloom_composite.frag picks its branch by comparing params.value.z with
    // thresholds of its own, and CompositeValue sends the enum's value. Each
    // mode must land in the branch of the same index, which a mode inserted in
    // the middle of the enum, or a threshold edited in the shader, would break
    // with nothing to show for it but a wrong picture.
    std::ifstream file("assets/shaders/bloom_composite.frag");
    CHECK_MSG(file.good(), "assets/shaders/bloom_composite.frag opens (the suite runs from the project root)");
    if (!file.good()) return;
    std::stringstream text;
    text << file.rdbuf();
    const std::string source = text.str();

    const std::regex threshold(R"(params\.value\.z\s*<\s*([0-9.]+))");
    std::vector<float> thresholds;
    for (auto it = std::sregex_iterator(source.begin(), source.end(), threshold); it != std::sregex_iterator(); ++it) {
        thresholds.push_back(std::stof((*it)[1].str()));
    }
    CHECK_EQ(static_cast<int>(thresholds.size()), 2);

    const RenderSettings::SceneEncoding modes[] = {RenderSettings::SceneEncoding::LinearHdr,
                                                   RenderSettings::SceneEncoding::LinearNoToneMap,
                                                   RenderSettings::SceneEncoding::DisplayEncoded};
    bool agree = thresholds.size() == 2;
    for (int i = 0; agree && i < 3; ++i) {
        BloomPass::Settings settings{};
        settings.encoding = modes[i];
        const float z = BloomPass::CompositeValue(settings).z;
        int branch = 0;
        for (float t : thresholds) branch += z < t ? 0 : 1;
        agree = branch == i;
    }
    CHECK_MSG(agree, "LinearHdr, LinearNoToneMap and DisplayEncoded take the shader's first, second and third branch");

    CHECK_MSG(source.find("params.value.w > 0.5") != std::string::npos, "the quantise switch is w above one half");
    CHECK_MSG(source.find("vec3(31.0, 63.0, 31.0)") != std::string::npos, "to 5, 6 and 5 bits");
}

// ---- The CPU twin of the post chain (renderer/CompositeMath.hpp) ----------------
//
// test_gpupass holds BloomPass's pictures to it. Here it is held to bytes worked
// out by hand, and to the constants of the three shaders it copies.

void testTheCompositeTwinWritesTheBytesTheShaderWrites() {
    const glm::vec3 none(0.0f);
    BloomPass::Settings settings{};
    settings.intensity = 0.0f;
    const auto bytes = [&](const glm::vec3& scene) {
        const glm::vec3 color = CompositeMath::Composite(scene, none, BloomPass::CompositeValue(settings));
        return glm::ivec3(CompositeMath::ToUnorm8(color.x), CompositeMath::ToUnorm8(color.y),
                          CompositeMath::ToUnorm8(color.z));
    };

    // LinearHdr: 1.0 is Reinhard's half, encoded.
    CHECK_MSG(bytes(glm::vec3(1.0f)) == glm::ivec3(186), "LinearHdr: a radiance of 1.0 is 186");

    // LinearNoToneMap: the same single encode over a clamp, so 1.0 is white and 0.5 is 186.
    settings.encoding = RenderSettings::SceneEncoding::LinearNoToneMap;
    CHECK_MSG(bytes(glm::vec3(1.0f)) == glm::ivec3(255), "LinearNoToneMap: 1.0 is white");
    CHECK_MSG(bytes(glm::vec3(0.5f)) == glm::ivec3(186), "and 0.5 is 186, the encode over no curve");
    CHECK_MSG(bytes(glm::vec3(3.0f)) == glm::ivec3(255), "and above white it is clipped");

    // Exposure multiplies the radiance, the bloom added to it included, before the curve or the clamp: the cases above are all at 1.0, where leaving it out
    // of the twin would not show.
    for (const auto encoding : {RenderSettings::SceneEncoding::LinearHdr, RenderSettings::SceneEncoding::LinearNoToneMap}) {
        const bool tone = encoding == RenderSettings::SceneEncoding::LinearHdr;
        const glm::vec4 value(0.5f, 2.0f, static_cast<float>(encoding), 0.0f);   // bloom at half strength, exposure 2
        // (0.25 + 0.5 x 0.5) x 2 is 1.0: Reinhard's half, encoded, or white.
        const glm::vec3 color = CompositeMath::Composite(glm::vec3(0.25f), glm::vec3(0.5f), value);
        CHECK_MSG(CompositeMath::ToUnorm8(color.x) == (tone ? 186 : 255), std::string(tone ? "LinearHdr" : "LinearNoToneMap") + " at exposure 2 reads " +
                                                                              std::to_string(CompositeMath::ToUnorm8(color.x)));
    }

    // DisplayEncoded: the numbers are already the picture's.
    settings.encoding = RenderSettings::SceneEncoding::DisplayEncoded;
    int wrong = 0;
    for (int k = 0; k <= 255; ++k) {
        if (bytes(glm::vec3(static_cast<float>(k) / 255.0f)) != glm::ivec3(k)) ++wrong;
    }
    CHECK_EQ(wrong, 0);
    settings.exposure = 0.5f;
    CHECK_MSG(bytes(glm::vec3(200.0f / 255.0f)) == glm::ivec3(100), "DisplayEncoded scales by the exposure");
    settings.exposure = 1.0f;

    // Rgb565: level 20 of 31 is read as 165 in red and blue; green has 63 levels and is read as 166.
    settings.quantize = RenderSettings::OutputQuantize::Rgb565;
    CHECK_MSG(bytes(glm::vec3(20.0f / 31.0f)) == glm::ivec3(165, 166, 165),
              "Rgb565: five bits of red and blue, six of green");
    // And the numbers in front of the quantise step are unchanged by it: the same value unquantised is not 165.
    settings.quantize = RenderSettings::OutputQuantize::None;
    CHECK_MSG(bytes(glm::vec3(20.0f / 31.0f)) == glm::ivec3(165), "20/31 is 164.516 of 255 and rounds to 165");
}

void testTheCompositeTwinsBrightPassAndBlurSum() {
    const auto near3 = [](const glm::vec3& a, const glm::vec3& b) {
        return std::fabs(a.x - b.x) <= 1e-5f && std::fabs(a.y - b.y) <= 1e-5f && std::fabs(a.z - b.z) <= 1e-5f;
    };
    // threshold 1, knee 0.5: the engine's defaults.
    CHECK_MSG(near3(CompositeMath::BrightPass(glm::vec3(4.0f), 1.0f, 0.5f), glm::vec3(3.0f)),
              "a brightness of 4 keeps what is above the threshold");
    CHECK_MSG(near3(CompositeMath::BrightPass(glm::vec3(0.4f), 1.0f, 0.5f), glm::vec3(0.0f)),
              "below the knee nothing is kept");
    CHECK_MSG(near3(CompositeMath::BrightPass(glm::vec3(1.0f), 1.0f, 0.5f), glm::vec3(0.125f)),
              "at the threshold the knee keeps soft * soft * knee");
    // Luminance, not the largest channel: a red of 4.0 is a brightness of 0.85.
    const glm::vec3 red = CompositeMath::BrightPass(glm::vec3(4.0f, 0.0f, 0.0f), 1.0f, 0.5f);
    CHECK_MSG(red.x > 0.2f && red.x < 0.4f && red.y == 0.0f && red.z == 0.0f,
              "a saturated red blooms far less than a white of the same level: " + std::to_string(red.x));

    CHECK_MSG(std::fabs(CompositeMath::BlurWeightSum() - 1.0005181f) <= 1e-6f && CompositeMath::BlurWeightSum() > 1.0f,
              "the blur's weights sum to about 1.0005, not 1: " + std::to_string(CompositeMath::BlurWeightSum()));
}

void testTheCompositeTwinCopiesTheShadersConstants() {
    const auto read = [](const char* path) {
        std::ifstream file(path);
        CHECK_MSG(file.good(), std::string(path) + " opens (the suite runs from the project root)");
        std::stringstream text;
        text << file.rdbuf();
        return text.str();
    };
    const auto has = [](const std::string& source, const char* statement) {
        CHECK_MSG(source.find(statement) != std::string::npos, std::string("the shader still says: ") + statement);
    };

    const std::string composite = read("assets/shaders/bloom_composite.frag");
    has(composite, "vec3 color = (scene + bloom * params.value.x) * max(params.value.y, 0.0001);");
    has(composite, "color = color / (color + vec3(1.0));");
    has(composite, "color = pow(color, vec3(1.0 / 2.2));");
    has(composite, "color = pow(clamp(color, 0.0, 1.0), vec3(1.0 / 2.2));");
    has(composite, "color = clamp(scene * max(params.value.y, 0.0001), 0.0, 1.0);");
    has(composite, "const vec3 levels = vec3(31.0, 63.0, 31.0);");
    has(composite, "color = floor(floor(color * levels + 0.5) * 255.0 / levels + 0.5) / 255.0;");

    const std::string bright = read("assets/shaders/bloom_bright.frag");
    has(bright, "float brightness = dot(color, vec3(0.2126, 0.7152, 0.0722));");
    has(bright, "float knee = max(params.value.y, 0.0001);");
    has(bright, "float soft = clamp((brightness - threshold + knee) / (2.0 * knee), 0.0, 1.0);");
    has(bright, "float contribution = max(brightness - threshold, 0.0);");
    has(bright, "contribution = max(contribution, soft * soft * knee);");
    has(bright, "float weight = brightness > 0.0001 ? contribution / brightness : 0.0;");

    const std::string blur = read("assets/shaders/bloom_blur.frag");
    const std::regex list(R"(weights\[5\]\s*=\s*float\[\]\(([^)]*)\))");
    std::smatch match;
    std::vector<float> weights;
    if (std::regex_search(blur, match, list)) {
        std::stringstream numbers(match[1].str());
        std::string item;
        while (std::getline(numbers, item, ',')) weights.push_back(std::stof(item));
    }
    CHECK_EQ(static_cast<int>(weights.size()), 5);
    CHECK_MSG(weights.size() == 5 && std::equal(weights.begin(), weights.end(), CompositeMath::kBlurWeights.begin()),
              "bloom_blur.frag's five weights are the twin's");

    // FXAA's twin, as far as text can hold it; test_gpupass holds the picture.
    const std::string fxaa = read("assets/shaders/fxaa.frag");
    has(fxaa, "const float kContrast = 0.125;");
    has(fxaa, "const float kContrastFloor = 0.0312;");
    has(fxaa, "const float kSinglePixel = 0.75;");
    has(fxaa, "const float kSteps[10] = float[10](1.0, 1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 4.0, 8.0);");
    has(fxaa, "float lumaOf(vec3 color) { return dot(color, vec3(0.299, 0.587, 0.114)); }");
    has(fxaa, "if (range < max(kContrastFloor, highest * kContrast)) return centre;");
    has(fxaa, "bool isHorizontal = horizontal >= vertical;");
    has(fxaa, "bool onBefore = abs(before - m) >= abs(after - m);");
    has(fxaa, "float enough = 0.25 * max(abs(before - m), abs(after - m));");
    has(fxaa, "float offset = endBelow != centreBelow ? 0.5 - nearest / span : 0.0;");
    has(fxaa, "float average = (2.0 * (n + s + w + e) + nw + ne + sw + se) / 12.0;");
    has(fxaa, "offset = max(offset, alone * alone * kSinglePixel);");
    CHECK(CompositeMath::kFxaaContrast == 0.125f && CompositeMath::kFxaaContrastFloor == 0.0312f && CompositeMath::kFxaaSinglePixel == 0.75f);
    CHECK((CompositeMath::kFxaaSteps == std::array<float, 10>{1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.5f, 2.0f, 2.0f, 4.0f, 8.0f}));
}

// ---- The finishing arithmetic (renderer/CompositeMath.hpp) ----------------------
//
// The pieces the finishing composite will use, on their own: the exact sRGB transfer, the vignette, the aberration's offset, the grain, the dither, the
// parametric grade and a colour matrix on a display value. No shader reads them yet; they are the statement the shader will be held to.

void testTheExactSrgbTransferIsTheStandards() {
    // IEC 61966-2-1: the linear segment up to 0.0031308, then 1.055 x^(1/2.4) - 0.055, and the inverse with its own threshold 0.04045.
    CHECK_MSG(CompositeMath::SrgbEncode(0.0f) == 0.0f, "black stays black");
    CHECK_MSG(std::fabs(CompositeMath::SrgbEncode(1.0f) - 1.0f) <= 1e-6f, "white stays white");
    CHECK_MSG(std::fabs(CompositeMath::SrgbEncode(0.001f) - 0.01292f) <= 1e-7f, "below the threshold the line 12.92 x");
    CHECK_MSG(std::fabs(CompositeMath::SrgbEncode(0.18f) - 0.461356f) <= 2e-6f, "18% grey is 0.461356");
    CHECK_MSG(std::fabs(CompositeMath::SrgbEncode(0.5f) - 0.735357f) <= 2e-6f, "one half is 0.735357");
    CHECK_MSG(CompositeMath::ToUnorm8(CompositeMath::SrgbEncode(0.5f)) == 188, "188, where pow(1/2.2) says 186");
    CHECK_MSG(std::fabs(CompositeMath::SrgbDecode(0.5f) - 0.214041f) <= 2e-6f, "and 0.5 of the display is 0.214041 of light");
    CHECK_MSG(std::fabs(CompositeMath::SrgbDecode(0.02f) - 0.02f / 12.92f) <= 1e-8f, "below 0.04045 the line");
    CHECK_MSG(std::fabs(CompositeMath::SrgbEncode(0.0031308f) - CompositeMath::SrgbEncode(std::nextafter(0.0031308f, 1.0f))) <= 1e-4f,
              "the two pieces meet at the threshold");
    int moved = 0;
    for (int k = 0; k <= 255; ++k) {
        if (CompositeMath::ToUnorm8(CompositeMath::SrgbEncode(CompositeMath::SrgbDecode(static_cast<float>(k) / 255.0f))) != k) ++moved;
    }
    CHECK_EQ(moved, 0);
}

void testTheVignetteFallsOffTowardsTheCorners() {
    // 1 - strength * smoothstep(1 - softness, 1, r), r the distance from the middle of the picture in halves of it: 1 at each corner.
    for (const glm::vec2& uv : {glm::vec2(0.0f), glm::vec2(1.0f, 0.0f), glm::vec2(0.0f, 1.0f), glm::vec2(1.0f)}) {
        CHECK_MSG(std::fabs(CompositeMath::Vignette(uv, 0.4f, 0.5f) - 0.6f) <= 1e-6f, "a corner loses the whole strength");
    }
    CHECK_MSG(CompositeMath::Vignette(glm::vec2(0.5f), 1.0f, 0.5f) == 1.0f, "the middle loses nothing");
    CHECK_MSG(CompositeMath::Vignette(glm::vec2(0.0f), 0.0f, 0.5f) == 1.0f, "nor does anything at strength 0");
    // Softness 0.5: the inner edge is at r 0.5, the half-way point of the fall at r 0.75.
    const auto atRadius = [](float r) { return glm::vec2(0.5f) + glm::vec2(0.5f) * r; };
    CHECK_MSG(CompositeMath::Vignette(atRadius(0.49f), 0.8f, 0.5f) == 1.0f, "inside the inner edge nothing is lost");
    CHECK_MSG(std::fabs(CompositeMath::Vignette(atRadius(0.75f), 0.8f, 0.5f) - 0.6f) <= 1e-6f, "half-way out, half of the strength");
    CHECK_MSG(std::fabs(CompositeMath::Vignette(glm::vec2(0.9f, 0.7f), 0.8f, 0.5f) - CompositeMath::Vignette(glm::vec2(0.1f, 0.3f), 0.8f, 0.5f)) <= 1e-6f,
              "the same on both sides");
    // Softness 0 is a hard edge, not a division by nothing (GLSL's smoothstep is undefined with equal edges, so both clamp it).
    CHECK_MSG(CompositeMath::Vignette(atRadius(0.9f), 0.8f, 0.0f) == 1.0f, "a hard edge keeps everything inside the corners");
    CHECK_MSG(std::fabs(CompositeMath::Vignette(glm::vec2(0.0f), 0.8f, 0.0f) - 0.2f) <= 1e-6f, "and takes the strength at the corner itself");
}

void testTheAberrationOffsetIsItsPixelsAtACorner() {
    const glm::vec2 size(200.0f, 100.0f);
    CHECK_MSG(CompositeMath::AberrationOffset(glm::vec2(0.5f), size, 4.0f) == glm::vec2(0.0f), "nothing moves in the middle");
    CHECK_MSG(CompositeMath::AberrationOffset(glm::vec2(1.0f), size, 0.0f) == glm::vec2(0.0f), "nor anywhere with no pixels");
    const glm::vec2 corner = CompositeMath::AberrationOffset(glm::vec2(1.0f), size, 4.0f) * size;
    CHECK_MSG(std::fabs(glm::length(corner) - 4.0f) <= 1e-4f, "four pixels long at a corner of a 200x100 picture: " + std::to_string(glm::length(corner)));
    CHECK_MSG(corner.x > 0.0f && corner.y > 0.0f && std::fabs(corner.x - 2.0f * corner.y) <= 1e-4f, "pointing away from the middle, in pixels");
    const glm::vec2 opposite = CompositeMath::AberrationOffset(glm::vec2(0.0f), size, 4.0f) * size;
    CHECK_MSG(std::fabs(opposite.x + corner.x) <= 1e-5f && std::fabs(opposite.y + corner.y) <= 1e-5f, "and the other way at the opposite corner");
    const glm::vec2 half = CompositeMath::AberrationOffset(glm::vec2(0.75f), size, 4.0f) * size;
    CHECK_MSG(std::fabs(half.x - 0.5f * corner.x) <= 1e-5f && std::fabs(half.y - 0.5f * corner.y) <= 1e-5f, "it grows in proportion to the distance");
}

void testTheGrainIsAnIntegerHashOfThePixelAndTheSeed() {
    // Pinned values, worked out apart from the header (python, the same integer arithmetic), so that a change to the hash is a change to this file
    // too: the shader has to say the same integers.
    CHECK_EQ(CompositeMath::GrainHash(0u, 0u, 0u), 3348245848u);
    CHECK_EQ(CompositeMath::GrainHash(1u, 0u, 0u), 834131454u);
    CHECK_EQ(CompositeMath::GrainHash(0u, 1u, 0u), 75255982u);
    CHECK_EQ(CompositeMath::GrainHash(0u, 0u, 1u), 793345275u);
    CHECK_EQ(CompositeMath::GrainHash(640u, 360u, 123456u), 338660913u);
    int changed = 0, nonZero = 0;
    float lowest = 1.0f, highest = -1.0f, sum = 0.0f;
    for (std::uint32_t y = 0; y < 64; ++y) {
        for (std::uint32_t x = 0; x < 64; ++x) {
            const float one = CompositeMath::Grain(x, y, 7u, 1.0f);
            const float other = CompositeMath::Grain(x, y, 8u, 1.0f);
            changed += one != other ? 1 : 0;
            nonZero += CompositeMath::Grain(x, y, 7u, 0.0f) != 0.0f ? 1 : 0;
            lowest = std::min(lowest, one);
            highest = std::max(highest, one);
            sum += one;
        }
    }
    CHECK_EQ(nonZero, 0);
    CHECK_MSG(changed > 4000, "another seed is another picture: " + std::to_string(changed) + " of 4096 pixels changed");
    CHECK_MSG(lowest >= -1.0f && highest < 1.0f && lowest < -0.99f && highest > 0.99f,
              "the noise spans [-1, 1): " + std::to_string(lowest) + " to " + std::to_string(highest));
    CHECK_MSG(std::fabs(sum / 4096.0f) < 0.05f, "with no lean: the mean is " + std::to_string(sum / 4096.0f));
    CHECK_MSG(std::fabs(CompositeMath::Grain(3u, 5u, 7u, 0.5f) - 0.5f * CompositeMath::Grain(3u, 5u, 7u, 1.0f)) <= 1e-7f,
              "and the strength scales it");
}

void testTheDitherIsTheFourByFourBayerMatrix() {
    std::array<int, 16> seen{};
    for (const std::uint8_t level : CompositeMath::kBayer4) {
        if (level < 16) seen[level] += 1;
    }
    CHECK_MSG(std::all_of(seen.begin(), seen.end(), [](int n) { return n == 1; }), "sixteen levels, each once");
    // The recursive Bayer form: M4[y][x] = 4 * M2[y % 2][x % 2] + M2[y / 2][x / 2], with M2 = {{0, 2}, {3, 1}}.
    const int two[2][2] = {{0, 2}, {3, 1}};
    int wrong = 0;
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) wrong += CompositeMath::kBayer4[static_cast<std::size_t>(y * 4 + x)] != 4 * two[y % 2][x % 2] + two[y / 2][x / 2] ? 1 : 0;
    }
    CHECK_EQ(wrong, 0);
    float sum = 0.0f, widest = 0.0f;
    for (std::uint32_t y = 0; y < 4; ++y) {
        for (std::uint32_t x = 0; x < 4; ++x) {
            const float offset = CompositeMath::DitherOffset(x, y);
            sum += offset;
            widest = std::max(widest, std::fabs(offset));
            CHECK_MSG(offset == CompositeMath::DitherOffset(x + 4u, y + 8u), "the pattern repeats every four pixels");
        }
    }
    CHECK_MSG(std::fabs(sum) <= 1e-7f, "no lean: the sixteen offsets sum to nothing");
    CHECK_MSG(std::fabs(widest - 15.0f / 32.0f / 255.0f) <= 1e-9f, "and reach 15/32 of one 8-bit step, under half of it");
}

// The properties a grade keeps. A function, so that a grade with two of its parameters swapped can be shown to break them.
template <typename Fn>
int gradeProblems(Fn&& grade) {
    int problems = 0;
    const auto near3 = [](const glm::vec3& a, const glm::vec3& b) { return glm::all(glm::lessThanEqual(glm::abs(a - b), glm::vec3(1e-5f))); };
    const CompositeMath::Grade identity;
    for (int k = 0; k <= 255; ++k) {
        const glm::vec3 level(static_cast<float>(k) / 255.0f);
        if (CompositeMath::ToUnorm8(grade(level, identity).x) != k) ++problems;
    }
    // Lift raises black and keeps white.
    CompositeMath::Grade lifted;
    lifted.lift = glm::vec3(0.2f);
    if (!near3(grade(glm::vec3(0.0f), lifted), glm::vec3(0.2f))) ++problems;
    if (!near3(grade(glm::vec3(1.0f), lifted), glm::vec3(1.0f))) ++problems;
    // Gain scales white and keeps black.
    CompositeMath::Grade gained;
    gained.gain = glm::vec3(0.5f);
    if (!near3(grade(glm::vec3(1.0f), gained), glm::vec3(0.5f))) ++problems;
    if (!near3(grade(glm::vec3(0.0f), gained), glm::vec3(0.0f))) ++problems;
    if (!near3(grade(glm::vec3(0.5f), gained), glm::vec3(0.25f))) ++problems;
    // Gamma is a power of 1/gamma: 2 takes a quarter to a half, and keeps black and white.
    CompositeMath::Grade curved;
    curved.gamma = glm::vec3(2.0f);
    if (!near3(grade(glm::vec3(0.25f), curved), glm::vec3(0.5f))) ++problems;
    if (!near3(grade(glm::vec3(1.0f), curved), glm::vec3(1.0f))) ++problems;
    // Saturation 0 is grey of the colour's own luma (Rec. 709 weights).
    CompositeMath::Grade grey;
    grey.saturation = 0.0f;
    if (!near3(grade(glm::vec3(1.0f, 0.0f, 0.0f), grey), glm::vec3(0.2126f))) ++problems;
    if (!near3(grade(glm::vec3(0.2f, 0.6f, 0.4f), grey), glm::vec3(0.2126f * 0.2f + 0.7152f * 0.6f + 0.0722f * 0.4f))) ++problems;
    // Each channel has its own three numbers, and the result is held to [0, 1].
    CompositeMath::Grade red;
    red.gain = glm::vec3(3.0f, 1.0f, 1.0f);
    red.lift = glm::vec3(0.0f, -0.5f, 0.0f);
    if (!near3(grade(glm::vec3(0.5f), red), glm::vec3(1.0f, 0.25f, 0.5f))) ++problems;
    if (!near3(grade(glm::vec3(0.0f), red), glm::vec3(0.0f))) ++problems;
    return problems;
}

void testTheParametricGradeKeepsItsProperties() {
    const auto real = [](const glm::vec3& color, const CompositeMath::Grade& grade) { return CompositeMath::ApplyGrade(color, grade); };
    CHECK_EQ(gradeProblems(real), 0);
    // Control: gamma and gain swapped must break them, or the properties say nothing about which is which.
    const auto swapped = [](const glm::vec3& color, CompositeMath::Grade grade) {
        std::swap(grade.gamma, grade.gain);
        return CompositeMath::ApplyGrade(color, grade);
    };
    CHECK_MSG(gradeProblems(swapped) > 0, "a grade with gamma and gain swapped breaks them");
}

// How many of the checks below a matrix application fails: white stays white for every filter, and protanopia's published rows show in what red becomes.
template <typename Fn>
int colourMatrixProblems(Fn&& apply) {
    int problems = 0;
    for (const auto mode : {ColourVision::None, ColourVision::Protanopia, ColourVision::Deuteranopia,
                            ColourVision::Tritanopia}) {
        for (const bool daltonise : {false, true}) {
            const glm::vec3 white = apply(glm::vec3(1.0f), Accessibility::ColourFilterMatrix(mode, daltonise));
            if (CompositeMath::ToUnorm8(white.x) != 255 || CompositeMath::ToUnorm8(white.y) != 255 || CompositeMath::ToUnorm8(white.z) != 255) ++problems;
        }
    }
    const glm::vec3 seen = apply(glm::vec3(1.0f, 0.0f, 0.0f), Accessibility::ColourFilterMatrix(ColourVision::Protanopia, false));
    const glm::vec3 light(CompositeMath::SrgbDecode(seen.x), CompositeMath::SrgbDecode(seen.y), CompositeMath::SrgbDecode(seen.z));
    if (std::fabs(light.x - 0.152286f) > 1e-5f || std::fabs(light.y - 0.114503f) > 1e-5f || light.z > 1e-6f) ++problems;
    return problems;
}

void testAColourMatrixIsAppliedToTheLight() {
    int moved = 0;
    for (int k = 0; k <= 255; ++k) {
        const glm::vec3 level(static_cast<float>(k) / 255.0f);
        if (CompositeMath::ToUnorm8(CompositeMath::ApplyColourMatrix(level, glm::mat3(1.0f)).y) != k) ++moved;
    }
    CHECK_EQ(moved, 0);
    const auto real = [](const glm::vec3& encoded, const glm::mat3& matrix) { return CompositeMath::ApplyColourMatrix(encoded, matrix); };
    CHECK_EQ(colourMatrixProblems(real), 0);
    // Control: the transposed matrix is another filter.
    const auto transposed = [](const glm::vec3& encoded, const glm::mat3& matrix) {
        return CompositeMath::ApplyColourMatrix(encoded, glm::transpose(matrix));
    };
    CHECK_MSG(colourMatrixProblems(transposed) > 0, "a transposed matrix fails");
}

// ---- Which passes the chain records (renderer/PostPlan.hpp) ----------------------

std::vector<PostStage> plannedFor(const BloomPass::Settings& settings) {
    const PostPlan plan = PlanFor(settings);
    return std::vector<PostStage>(plan.begin(), plan.end());
}

void testThePlanRunsTheBloomPassesOnlyWhereTheyAddSomething() {
    const std::vector<PostStage> chain{PostStage::Bright, PostStage::BlurAcross, PostStage::BlurDown,
                                       PostStage::CompositeWithBloom};
    const std::vector<PostStage> alone{PostStage::CompositeSceneOnly};
    using Encoding = RenderSettings::SceneEncoding;

    BloomPass::Settings settings{};   // LinearHdr at the engine's own intensity
    CHECK_MSG(plannedFor(settings) == chain,
              "a LinearHdr scene: bright, blur across, blur down, then the composite with their bloom");
    settings.encoding = Encoding::LinearNoToneMap;
    CHECK_MSG(plannedFor(settings) == chain, "a linear scene with no tone map blooms too");

    settings.encoding = Encoding::DisplayEncoded;
    CHECK_MSG(plannedFor(settings) == alone, "a DisplayEncoded scene: the composite alone");
    settings.intensity = 2.0f;
    CHECK_MSG(plannedFor(settings) == alone, "whatever its intensity");

    settings = {};
    settings.intensity = 0.0f;
    CHECK_MSG(plannedFor(settings) == alone, "a bloom of exactly nothing: the composite alone");
    settings.intensity = 1e-4f;
    CHECK_MSG(plannedFor(settings) == chain, "and any other intensity, however small, records the chain");
    settings.intensity = -0.5f;
    CHECK_MSG(plannedFor(settings) == chain, "a negative one too: the early-out is for exactly zero");

    // Nothing else chooses a pass: the composite takes them as numbers.
    settings = {};
    settings.exposure = 0.0f;
    settings.threshold = 1000.0f;
    settings.softKnee = 0.0f;
    settings.quantize = RenderSettings::OutputQuantize::Rgb565;
    CHECK_MSG(plannedFor(settings) == chain, "the exposure, the threshold, the knee and the quantise step choose no pass");
}

void testAPlanWithoutBloomSendsTheCompositeAnIntensityOfZero() {
    // A plan that records no bloom binds the scene where the composite reads it, so an intensity that was not zero would add the scene to itself.
    using Encoding = RenderSettings::SceneEncoding;
    for (const Encoding encoding : {Encoding::LinearHdr, Encoding::LinearNoToneMap, Encoding::DisplayEncoded}) {
        for (const float intensity : {0.0f, 0.55f, 2.0f}) {
            BloomPass::Settings settings{};
            settings.encoding = encoding;
            settings.intensity = intensity;
            const std::vector<PostStage> plan = plannedFor(settings);
            if (plan.empty()) {
                CHECK_MSG(false, "a plan is never empty: the composite writes the image the overlay loads");
                continue;
            }
            const PostStage last = plan.back();
            CHECK_MSG(last == PostStage::CompositeWithBloom || last == PostStage::CompositeSceneOnly, "and ends with the composite");
            if (last == PostStage::CompositeSceneOnly) {
                CHECK_MSG(BloomPass::CompositeValue(settings).x == 0.0f,
                          "a composite with no bloom is sent an intensity of zero");
            }
        }
    }
}

// ---- The finishing composite (card S21 B1) ---------------------------------------
//
// Which frames take bloom_composite_fx.frag, what it is pushed, what a render texture keeps, its CPU twin, and the constants it copies from the
// operators' sources (third_party/tonemapping). test_gpupass holds its pictures to the twin. The parametric grade (HK6 stage A) is part of it.

std::string textOf(const char* path) {
    std::ifstream file(path);
    CHECK_MSG(file.good(), std::string(path) + " opens (the suite runs from the project root)");
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

void testOnlyWhatIsAskedForTakesTheFinishingComposite() {
    using Encoding = RenderSettings::SceneEncoding;
    using ToneMap = RenderSettings::ToneMap;
    using Transfer = RenderSettings::OutputTransfer;
    const auto with = [](const auto& change) {
        BloomPass::Settings settings{};
        change(settings);
        return settings;
    };
    const float nan = std::numeric_limits<float>::quiet_NaN();

    const std::vector<std::pair<const char*, BloomPass::Settings>> asked{
        {"a vignette, however faint", with([](auto& s) { s.vignette = 1e-9f; })},
        {"grain", with([](auto& s) { s.grain = 0.01f; })},
        {"aberration", with([](auto& s) { s.chromaticAberration = 1.0f; })},
        {"dithering", with([](auto& s) { s.dither = true; })},
        {"ACES", with([](auto& s) { s.toneMap = ToneMap::Aces; })},
        {"Khronos PBR Neutral", with([](auto& s) { s.toneMap = ToneMap::KhronosNeutral; })},
        {"AgX", with([](auto& s) { s.toneMap = ToneMap::AgX; })},
        {"the sRGB transfer in LinearHdr", with([](auto& s) { s.transfer = Transfer::Srgb; })},
        {"the sRGB transfer in LinearNoToneMap",
         with([](auto& s) { s.transfer = Transfer::Srgb; s.encoding = Encoding::LinearNoToneMap; })},
        {"a vignette on a DisplayEncoded scene",
         with([](auto& s) { s.vignette = 0.5f; s.encoding = Encoding::DisplayEncoded; })},
        {"dithering a DisplayEncoded scene",
         with([](auto& s) { s.dither = true; s.encoding = Encoding::DisplayEncoded; })},
        {"a lift", with([](auto& s) { s.grade.lift = {0.01f, 0.0f, 0.0f}; })},
        {"a gamma", with([](auto& s) { s.grade.gamma = {1.0f, 1.2f, 1.0f}; })},
        {"a gain", with([](auto& s) { s.grade.gain = {1.0f, 1.0f, 0.9f}; })},
        {"a saturation", with([](auto& s) { s.grade.saturation = 0.5f; })},
        {"a colour-vision filter", with([](auto& s) { s.colourVision = ColourVision::Protanopia; })},
        {"a colour-vision filter on a DisplayEncoded scene", with([](auto& s) {
             s.colourVision = ColourVision::Tritanopia;
             s.encoding = Encoding::DisplayEncoded;
         })},
        {"a grade on a DisplayEncoded scene, where it is needed most",
         with([](auto& s) { s.grade.saturation = 0.0f; s.encoding = Encoding::DisplayEncoded; })},
    };
    for (const auto& [name, settings] : asked) CHECK_MSG(NeedsFinishing(settings), std::string("takes the finishing composite: ") + name);

    const std::vector<std::pair<const char*, BloomPass::Settings>> notAsked{
        {"the defaults", BloomPass::Settings{}},
        {"an operator in LinearNoToneMap, which has no tone map",
         with([](auto& s) { s.toneMap = ToneMap::AgX; s.encoding = Encoding::LinearNoToneMap; })},
        {"an operator and a transfer in DisplayEncoded, whose numbers are display values",
         with([](auto& s) { s.toneMap = ToneMap::Aces; s.transfer = Transfer::Srgb; s.encoding = Encoding::DisplayEncoded; })},
        {"dithering under Rgb565, where it is never done",
         with([](auto& s) { s.dither = true; s.quantize = RenderSettings::OutputQuantize::Rgb565; })},
        {"negative strengths", with([](auto& s) { s.vignette = -1.0f; s.grain = -0.1f; s.chromaticAberration = -2.0f; })},
        {"strengths that are not numbers", with([nan](auto& s) { s.vignette = nan; s.grain = nan; s.chromaticAberration = nan; })},
        {"a grade of numbers that are not finite", with([nan](auto& s) {
             const float inf = std::numeric_limits<float>::infinity();
             s.grade.lift = {nan, inf, -inf};
             s.grade.gamma = {nan, nan, inf};
             s.grade.gain = {inf, nan, -inf};
             s.grade.saturation = nan;
         })},
        {"a softness or a seed alone, which change nothing without their effect",
         with([](auto& s) { s.vignetteSoftness = 0.1f; s.grainSeed = 123u; })},
        {"the bloom, exposure and quantising, which the plain composite draws",
         with([](auto& s) { s.intensity = 2.0f; s.exposure = 0.25f; s.quantize = RenderSettings::OutputQuantize::Rgb565; })},
    };
    for (const auto& [name, settings] : notAsked) CHECK_MSG(!NeedsFinishing(settings), std::string("stays on the plain composite: ") + name);

    // The plan takes the answer: the same passes, with the other composite at the end.
    BloomPass::Settings finishing{};
    finishing.vignette = 0.5f;
    CHECK_MSG((plannedFor(finishing) == std::vector<PostStage>{PostStage::Bright, PostStage::BlurAcross, PostStage::BlurDown,
                                                               PostStage::FinishingWithBloom}),
              "with bloom: the bloom passes and then the finishing composite");
    finishing.intensity = 0.0f;
    CHECK_MSG((plannedFor(finishing) == std::vector<PostStage>{PostStage::FinishingSceneOnly}), "a bloom of nothing: the finishing composite alone");
    finishing.intensity = 0.55f;
    finishing.encoding = Encoding::DisplayEncoded;
    CHECK_MSG((plannedFor(finishing) == std::vector<PostStage>{PostStage::FinishingSceneOnly}), "a DisplayEncoded scene too");
}

void testTheFinishingCompositeIsPushedItsSettings() {
    BloomPass::Settings settings{};
    settings.toneMap = RenderSettings::ToneMap::AgX;
    settings.transfer = RenderSettings::OutputTransfer::Srgb;
    settings.chromaticAberration = 2.5f;
    settings.dither = true;
    settings.vignette = 0.75f;
    settings.vignetteSoftness = 0.25f;
    settings.grain = 0.02f;
    settings.grainSeed = 0x01000007u;
    CHECK_MSG(BloomPass::EffectsValue(settings) == glm::vec4(3.0f, 1.0f, 2.5f, 1.0f), "the operator, the transfer, the pixels and the dithering");
    CHECK_MSG(BloomPass::FinishValue(settings) == glm::vec4(0.75f, 0.25f, 0.02f, 7.0f),
              "the vignette, its softness, the grain and the seed, kept below 2^24 so a float holds it");
    settings.quantize = RenderSettings::OutputQuantize::Rgb565;
    CHECK_MSG(BloomPass::EffectsValue(settings).w == 0.0f, "no dithering under Rgb565");
    settings.vignette = -0.5f;
    settings.grain = std::numeric_limits<float>::quiet_NaN();
    settings.chromaticAberration = -1.0f;
    CHECK_MSG(BloomPass::EffectsValue(settings).z == 0.0f && BloomPass::FinishValue(settings).x == 0.0f && BloomPass::FinishValue(settings).z == 0.0f,
              "a strength that is not above zero is pushed as zero");

    CHECK_EQ(BloomPass::GrainSeed(0.0), 0u);
    CHECK_EQ(BloomPass::GrainSeed(1.0), 60u);
    CHECK_EQ(BloomPass::GrainSeed(0.5), 30u);
    CHECK_EQ(BloomPass::GrainSeed(4095.0), 245700u);
    CHECK_EQ(BloomPass::GrainSeed(-1.0), 0u);
    CHECK_EQ(BloomPass::GrainSeed(std::numeric_limits<double>::infinity()), 0u);
}

// A finishing number that is not finite (a hand-edited 1e999 loads as infinity, and so does 1e300 once it is a float) asks for nothing and cannot reach
// the finishing shader, where infinity times nothing and infinity over infinity are NaN: a strength is taken as 0 and the softness as its default. The
// aberration and the softness are also held to 65536, because the largest float is finite and the shader doubles the one and divides by the other. A
// save writes what was drawn.
void testAFinishingNumberThatIsNotFiniteCannotReachTheShader() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float largest = std::numeric_limits<float>::max();
    const auto finite4 = [](const glm::vec4& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w); };
    // What the finishing twin makes of a mid grey at the middle of the picture and at a corner.
    const auto pictureOf = [](const BloomPass::Settings& s, const glm::vec2& uv) {
        return CompositeMath::CompositeFx(glm::vec3(0.5f), glm::vec3(0.0f), BloomPass::CompositeValue(s), BloomPass::EffectsValue(s),
                                          BloomPass::FinishValue(s), uv, 3u, 5u);
    };
    const auto finiteEverywhere = [&](const BloomPass::Settings& s) {
        const glm::vec2 size(1920.0f, 1080.0f);
        for (const glm::vec2 uv : {glm::vec2(0.5f), glm::vec2(1.0f), glm::vec2(0.0f), glm::vec2(0.5f, 0.0f)}) {
            const glm::vec3 c = pictureOf(s, uv);
            const glm::vec2 offset = CompositeMath::AberrationOffset(uv, size, BloomPass::EffectsValue(s).z);
            if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z) || !std::isfinite(offset.x) || !std::isfinite(offset.y)) return false;
        }
        return finite4(BloomPass::FinishValue(s)) && finite4(BloomPass::EffectsValue(s));
    };

    for (const float bad : {nan, inf, -inf}) {
        BloomPass::Settings strengths{};
        strengths.vignette = bad;
        strengths.grain = bad;
        strengths.chromaticAberration = bad;
        CHECK_MSG(BloomPass::FinishValue(strengths).x == 0.0f && BloomPass::FinishValue(strengths).z == 0.0f && BloomPass::EffectsValue(strengths).z == 0.0f,
                  "a strength that is not a finite number is 0: " + std::to_string(bad));
        CHECK_MSG(!NeedsFinishing(strengths), "and asks for no finishing composite: " + std::to_string(bad));
        CHECK_MSG(finiteEverywhere(strengths), "the picture stays a number: " + std::to_string(bad));

        BloomPass::Settings soft{};
        soft.vignette = 0.75f;
        soft.vignetteSoftness = bad;
        CHECK_MSG(BloomPass::FinishValue(soft).y == 0.5f, "a softness that is not a finite number is the default: " + std::to_string(bad));
        CHECK_MSG(finiteEverywhere(soft), "with it the picture stays a number: " + std::to_string(bad));
    }

    // The largest finite float, each alone and all at once.
    for (int which = 0; which < 5; ++which) {
        BloomPass::Settings huge{};
        huge.vignette = which == 0 || which == 4 ? largest : 0.5f;
        if (which == 1 || which == 4) huge.vignetteSoftness = largest;
        if (which == 2 || which == 4) huge.grain = largest;
        if (which == 3 || which == 4) huge.chromaticAberration = largest;
        CHECK_MSG(finiteEverywhere(huge), "the largest float leaves the picture a number: case " + std::to_string(which));
    }
    BloomPass::Settings wide{};
    wide.chromaticAberration = largest;
    CHECK_EQ(BloomPass::EffectsValue(wide).z, BloomPass::kMaxAberrationPixels);
    wide.chromaticAberration = 40000.0f;
    CHECK_MSG(BloomPass::EffectsValue(wide).z == 40000.0f, "a length under the bound is pushed as it is written");
    // A softness as wide as a float would have the shader divide by it, which one device rounds to all of the strength and another to none.
    wide.vignetteSoftness = largest;
    CHECK_EQ(BloomPass::FinishValue(wide).y, BloomPass::kMaxVignetteSoftness);
    wide.vignetteSoftness = 2.5f;
    CHECK_MSG(BloomPass::FinishValue(wide).y == 2.5f, "a softness under the bound is pushed as it is written");

    // What a scene file can hold, through the loader and into what the renderer is handed.
    entt::registry registry;
    const auto result = SceneSerializer::DeserializeFromString(
        registry, R"({"Rendering": {"Vignette": 1e999, "VignetteSoftness": 1e999, "Grain": 1e300, "ChromaticAberration": -1e999}, "Entities": []})");
    CHECK_MSG(result.ok, "the scene loads");
    const RenderSettings* rendering = registry.ctx().find<RenderSettings>();
    CHECK_MSG(rendering != nullptr && std::isinf(rendering->vignette) && std::isinf(rendering->vignetteSoftness) && std::isinf(rendering->grain) &&
                  std::isinf(rendering->chromaticAberration),
              "control: the file's numbers load as infinities, which is what the push constants must not carry");
    const BloomPass::Settings loaded = PostSettingsFor(rendering, 0.0, ColourVision::None);
    CHECK_MSG(BloomPass::FinishValue(loaded) == glm::vec4(0.0f, 0.5f, 0.0f, 0.0f) && BloomPass::EffectsValue(loaded).z == 0.0f,
              "so the loaded scene asks for no vignette, grain or aberration");

    // A save of that scene asks for the same. A number that is not finite is written as the largest float (core/FiniteNumbers), which is finite and,
    // read back, would draw at full strength: the writer puts the default in its place, which is what it drew, and says so to a watcher.
    const SubstitutionWatch substitutions;
    const std::string saved = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(substitutions.Count() > 0, "a checkpoint of this world is still refused: the text does not hold these numbers");
    for (const char* key : {"\"Vignette\"", "\"VignetteSoftness\"", "\"Grain\"", "\"ChromaticAberration\""}) {
        CHECK_MSG(saved.find(key) == std::string::npos, std::string("nothing is written for ") + key);
    }
    entt::registry again;
    CHECK_MSG(SceneSerializer::DeserializeFromString(again, saved).ok, "the saved scene loads");
    const BloomPass::Settings reloaded = PostSettingsFor(again.ctx().find<RenderSettings>(), 0.0, ColourVision::None);
    CHECK_MSG(BloomPass::FinishValue(reloaded) == glm::vec4(0.0f, 0.5f, 0.0f, 0.0f) && BloomPass::EffectsValue(reloaded).z == 0.0f &&
                  !NeedsFinishing(reloaded),
              "and saved and read back it still asks for none");
}

// The writer says which number it did not write: one warning for each, naming it, and none for a finite one.
void testAFinishingNumberSavedAsAnotherIsWarnedAbout() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const auto warnings = []() {
        std::vector<std::string> lines;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.level == Log::Level::Warning) lines.push_back("[" + entry.category + "] " + entry.message);
        }
        return lines;
    };
    const auto naming = [](const std::vector<std::string>& lines, const std::string& field) {
        return std::count_if(lines.begin(), lines.end(), [&](const std::string& line) {
            return line.rfind("[SceneSerializer] ", 0) == 0 && line.find(field + " was ") != std::string::npos;
        });
    };

    entt::registry registry;
    RenderSettings& rendering = registry.ctx().emplace<RenderSettings>();
    rendering.vignette = 0.5f;
    rendering.grade.lift = {0.1f, 0.0f, 0.0f};
    rendering.grade.saturation = 1e30f;
    Log::Clear();
    SceneSerializer::SerializeToString(registry);
    CHECK_MSG(warnings().empty(), "finite numbers, however large, are written without a word");

    rendering.vignette = inf;
    rendering.vignetteSoftness = nan;
    rendering.grain = -inf;
    rendering.chromaticAberration = inf;
    rendering.grade.lift = {nan, 0.0f, 0.0f};
    rendering.grade.gamma = {1.0f, inf, 1.0f};
    rendering.grade.gain = {1.0f, 1.0f, -inf};
    rendering.grade.saturation = nan;
    const SubstitutionWatch substitutions;
    Log::Clear();
    SceneSerializer::SerializeToString(registry);
    const std::vector<std::string> said = warnings();
    for (const char* field : {"Rendering.Vignette", "Rendering.VignetteSoftness", "Rendering.Grain", "Rendering.ChromaticAberration",
                              "Rendering.Grade.Lift[0]", "Rendering.Grade.Gamma[1]", "Rendering.Grade.Gain[2]", "Rendering.Grade.Saturation"}) {
        CHECK_MSG(naming(said, field) == 1, std::string("one warning names ") + field);
    }
    CHECK_MSG(said.size() == 8, "and there is no other: " + std::to_string(said.size()));
    CHECK_MSG(substitutions.Count() == 8 && substitutions.Named() == "Rendering.Vignette", "a watcher is told of each, and the first by name");
}

// FXAA (S21 B2): a pass of its own after the composite, only on a single-sampled target, and no reason for the finishing composite.
void testFxaaFollowsTheCompositeOnlyOnASingleSample() {
    BloomPass::Settings plain{};
    BloomPass::Settings smooth{};
    smooth.fxaa = true;
    CHECK_MSG(!NeedsFinishing(smooth), "FXAA asks nothing of the composite");
    CHECK_MSG(BloomPass::RunsFxaa(smooth, true) && !BloomPass::RunsFxaa(smooth, false) && !BloomPass::RunsFxaa(plain, true),
              "it runs when asked for, on one sample");
    const auto steps = [](const PostPlan& plan) { return std::vector<PostStage>(plan.begin(), plan.end()); };
    CHECK_MSG(steps(PlanFor(smooth)) == steps(PlanFor(plain)), "a multisampled target's plan is as without it");
    CHECK_MSG(steps(PlanFor(plain, true)) == steps(PlanFor(plain)), "and so is one that does not ask");
    CHECK_MSG((steps(PlanFor(smooth, true)) == std::vector<PostStage>{PostStage::Bright, PostStage::BlurAcross, PostStage::BlurDown,
                                                                      PostStage::CompositeWithBloom, PostStage::Fxaa}),
              "on one sample it follows the composite");
    smooth.encoding = RenderSettings::SceneEncoding::DisplayEncoded;
    smooth.dither = true;
    CHECK_MSG((steps(PlanFor(smooth, true)) == std::vector<PostStage>{PostStage::FinishingSceneOnly, PostStage::Fxaa}),
              "whichever composite ran, with or without bloom");
    CHECK_MSG(!BloomPass::ForRenderTexture(smooth).fxaa, "a render texture is never anti-aliased by FXAA");

    // The shader's push block opens as the C++ pushes it, and its 5/6/5 quantise is the composite's.
    const std::string shader = textOf("assets/shaders/fxaa.frag");
    CHECK_MSG(shader.find("vec4 value;") != std::string::npos, "one vec4 is pushed");
    const std::string quantise = "color = floor(floor(color * levels + 0.5) * 255.0 / levels + 0.5) / 255.0;";
    CHECK_MSG(shader.find(quantise) != std::string::npos && textOf("assets/shaders/bloom_composite.frag").find(quantise) != std::string::npos,
              "the quantise is the composite's, line for line");
}

void testTheGradeIsPushedInThreeVectors() {
    BloomPass::Settings settings{};
    const BloomPass::GradeValues identity = BloomPass::GradeValue(settings);
    CHECK(identity.lift == glm::vec4(0.0f, 0.0f, 0.0f, 1.0f) && identity.gamma == glm::vec4(1.0f, 1.0f, 1.0f, 0.0f) &&
          identity.gain == glm::vec4(1.0f, 1.0f, 1.0f, 0.0f));
    CHECK_MSG(!BloomPass::IsGraded(settings), "the default grade changes nothing");

    settings.grade.lift = {0.1f, 0.2f, 0.3f};
    settings.grade.saturation = 0.5f;
    settings.grade.gamma = {1.1f, 1.2f, 1.3f};
    settings.grade.gain = {0.7f, 0.8f, 0.9f};
    const BloomPass::GradeValues graded = BloomPass::GradeValue(settings);
    CHECK_MSG(graded.lift == glm::vec4(0.1f, 0.2f, 0.3f, 0.5f), "lift, and the saturation in the fourth lane");
    CHECK_MSG(graded.gamma == glm::vec4(1.1f, 1.2f, 1.3f, 0.0f) && graded.gain == glm::vec4(0.7f, 0.8f, 0.9f, 0.0f), "gamma and gain");
    CHECK(BloomPass::IsGraded(settings));

    // A component that is not a finite number is the identity's, one at a time, and the others stay.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    settings.grade.lift = {nan, 0.2f, inf};
    settings.grade.saturation = -inf;
    settings.grade.gamma = {1.1f, nan, 1.3f};
    settings.grade.gain = {inf, 0.8f, nan};
    const BloomPass::GradeValues cleaned = BloomPass::GradeValue(settings);
    CHECK(cleaned.lift == glm::vec4(0.0f, 0.2f, 0.0f, 1.0f));
    CHECK(cleaned.gamma == glm::vec4(1.1f, 1.0f, 1.3f, 0.0f) && cleaned.gain == glm::vec4(1.0f, 0.8f, 1.0f, 0.0f));

    // And through a save: the grade a loaded scene is drawn with is the grade its saved copy is drawn with, not the largest float a number that is not
    // finite would otherwise be written as.
    entt::registry registry;
    CHECK(SceneSerializer::DeserializeFromString(registry, R"({"Rendering": {"Grade": {"Lift": [1e999, 0.1, 0], "Gamma": [1.2, 1e999, 1],
                                                 "Gain": [0.5, 1, -1e999], "Saturation": 1e999}}, "Entities": []})")
              .ok);
    const RenderSettings* rendering = registry.ctx().find<RenderSettings>();
    CHECK_MSG(rendering != nullptr && std::isinf(rendering->grade.lift[0]) && std::isinf(rendering->grade.saturation),
              "control: the file's numbers load as infinities");
    const BloomPass::GradeValues loaded = BloomPass::GradeValue(PostSettingsFor(rendering, 0.0, ColourVision::None));
    const SubstitutionWatch substitutions;
    entt::registry again;
    CHECK(SceneSerializer::DeserializeFromString(again, SceneSerializer::SerializeToString(registry)).ok);
    CHECK_MSG(substitutions.Count() > 0, "a checkpoint of this world is still refused: the text does not hold these numbers");
    const BloomPass::GradeValues reloaded = BloomPass::GradeValue(PostSettingsFor(again.ctx().find<RenderSettings>(), 0.0, ColourVision::None));
    CHECK_MSG(reloaded.lift == loaded.lift && reloaded.gamma == loaded.gamma && reloaded.gain == loaded.gain, "and the saved grade draws as the loaded one");
}

// The finishing twin grades the encoded picture, before the vignette, the grain and the dithering.
void testTheFinishingTwinGradesAfterTheEncoding() {
    using Encoding = RenderSettings::SceneEncoding;
    const CompositeMath::Grade grade{glm::vec3(0.1f, 0.0f, -0.05f), glm::vec3(1.4f, 1.0f, 0.8f), glm::vec3(0.9f, 1.1f, 1.0f), 1.3f};
    const glm::vec3 scenes[] = {{0.0f, 0.0f, 0.0f}, {0.01f, 0.2f, 0.9f}, {1.0f, 3.0f, 12.0f}};
    const glm::vec3 bloom(0.25f, 0.5f, 0.125f);
    int wrong = 0;
    int unchanged = 0;
    for (const Encoding encoding : {Encoding::LinearHdr, Encoding::LinearNoToneMap, Encoding::DisplayEncoded}) {
        BloomPass::Settings settings{};
        settings.encoding = encoding;
        settings.exposure = 1.25f;
        BloomPass::Settings graded = settings;
        graded.grade.lift = {grade.lift.x, grade.lift.y, grade.lift.z};
        graded.grade.gamma = {grade.gamma.x, grade.gamma.y, grade.gamma.z};
        graded.grade.gain = {grade.gain.x, grade.gain.y, grade.gain.z};
        graded.grade.saturation = grade.saturation;
        const BloomPass::GradeValues values = BloomPass::GradeValue(graded);
        for (const glm::vec3& scene : scenes) {
            const auto fx = [&](const BloomPass::Settings& s, const BloomPass::GradeValues& g) {
                return CompositeMath::CompositeFx(scene, bloom, BloomPass::CompositeValue(s), BloomPass::EffectsValue(s), BloomPass::FinishValue(s),
                                                  glm::vec2(0.5f), 1u, 2u, g.lift, g.gamma, g.gain);
            };
            const glm::vec3 encoded = fx(settings, BloomPass::GradeValues{});
            const glm::vec3 got = fx(graded, values);
            const glm::vec3 want = CompositeMath::ApplyGrade(encoded, grade);
            if (glm::any(glm::greaterThan(glm::abs(got - want), glm::vec3(1e-6f)))) ++wrong;
            if (got == encoded) ++unchanged;
        }
    }
    CHECK_MSG(wrong == 0, "the graded picture is the grade of the encoded one, in every encoding");
    CHECK_MSG(unchanged < 9, "control: and not the ungraded picture");

    // The vignette is applied after the grade: a lift raises black, and a full vignette still takes a corner to black.
    BloomPass::Settings settings{};
    settings.grade.lift = {0.5f, 0.5f, 0.5f};
    settings.vignette = 1.0f;
    settings.vignetteSoftness = 0.5f;
    const BloomPass::GradeValues values = BloomPass::GradeValue(settings);
    const glm::vec3 corner = CompositeMath::CompositeFx(glm::vec3(0.0f), glm::vec3(0.0f), BloomPass::CompositeValue(settings),
                                                        BloomPass::EffectsValue(settings), BloomPass::FinishValue(settings), glm::vec2(1.0f, 1.0f),
                                                        0u, 0u, values.lift, values.gamma, values.gain);
    CHECK_MSG(corner == glm::vec3(0.0f), "a full vignette at a corner is black even with a lifted black");
}

// The colour-vision filter (HU10): its mode in the grade gamma's spare lane, the twin's daltonised picture, and the shader's rows held to the matrices.
void testTheColourVisionFilterIsTheAccessibilityMatrix() {
    const ColourVision modes[] = {ColourVision::Protanopia, ColourVision::Deuteranopia, ColourVision::Tritanopia};
    for (const ColourVision mode : modes) {
        BloomPass::Settings settings{};
        settings.colourVision = mode;
        CHECK_MSG(BloomPass::GradeValue(settings).gamma.w == static_cast<float>(mode), "the mode in gamma's fourth lane");
        CHECK_MSG(!BloomPass::IsGraded(settings), "a filter is not a grade");
    }
    BloomPass::Settings out{};
    out.colourVision = static_cast<ColourVision>(9);
    CHECK_MSG(BloomPass::GradeValue(out).gamma.w == 0.0f, "a mode that is none of them filters nothing");

    // The twin daltonises the graded, encoded picture, in every encoding.
    for (const ColourVision mode : modes) {
        BloomPass::Settings settings{};
        settings.grade.saturation = 1.2f;
        const glm::vec3 scene(0.7f, 0.2f, 0.4f);
        const auto fx = [&](const BloomPass::Settings& s) {
            const BloomPass::GradeValues g = BloomPass::GradeValue(s);
            return CompositeMath::CompositeFx(scene, glm::vec3(0.0f), BloomPass::CompositeValue(s), BloomPass::EffectsValue(s),
                                              BloomPass::FinishValue(s), glm::vec2(0.5f), 0u, 0u, g.lift, g.gamma, g.gain);
        };
        const glm::vec3 before = fx(settings);
        settings.colourVision = mode;
        const glm::vec3 want = CompositeMath::ApplyColourMatrix(before, Accessibility::ColourFilterMatrix(mode, true));
        CHECK_MSG(!glm::any(glm::greaterThan(glm::abs(fx(settings) - want), glm::vec3(1e-6f))), "the twin daltonises what it would have drawn");
        CHECK_MSG(glm::any(glm::greaterThan(glm::abs(want - before), glm::vec3(0.01f))), "control: and that moves this colour");
    }

    // The nine rows in the shader, mode by mode, against the C++ matrices.
    const std::string fx = textOf("assets/shaders/bloom_composite_fx.frag");
    const std::size_t start = fx.find("const vec3 kDaltonise[9] = vec3[9](");
    CHECK_MSG(start != std::string::npos, "bloom_composite_fx.frag holds its matrices in kDaltonise");
    if (start == std::string::npos) return;
    const std::string table = fx.substr(start, fx.find(";", start) - start);
    std::vector<glm::vec3> rows;
    for (std::size_t at = table.find("vec3(", table.find('(') + 1); at != std::string::npos; at = table.find("vec3(", at + 1)) {
        float x = 0.0f, y = 0.0f, z = 0.0f;
        std::istringstream in(table.substr(at + 5));   // past "vec3("
        char first = 0, second = 0;
        if (in >> x >> first >> y >> second >> z && first == ',' && second == ',') rows.emplace_back(x, y, z);
    }
    CHECK_EQ(rows.size(), std::size_t{9});
    if (rows.size() != 9) return;
    int wrong = 0;
    for (int m = 0; m < 3; ++m) {
        const glm::mat3 matrix = Accessibility::ColourFilterMatrix(modes[m], true);
        for (int r = 0; r < 3; ++r) {
            const glm::vec3 want(matrix[0][r], matrix[1][r], matrix[2][r]);   // glm is column first; the shader's rows are dotted with the light
            if (glm::any(glm::greaterThan(glm::abs(rows[static_cast<std::size_t>(m * 3 + r)] - want), glm::vec3(2e-6f)))) ++wrong;
        }
    }
    CHECK_MSG(wrong == 0, "the shader's rows are Accessibility::ColourFilterMatrix's, row by row: " + std::to_string(wrong) + " wrong");
    for (const char* text : {"0.04045", "(display + 0.055) / 1.055", "vec3(2.4)", "params.gamma.w > 0.5"}) {
        CHECK_MSG(fx.find(text) != std::string::npos, std::string("bloom_composite_fx.frag has ") + text);
    }
}

void testThePostSettingsCarryEverySceneSetting() {
    RenderSettings scene;
    scene.bloomThreshold = 2.0f;
    scene.bloomSoftKnee = 0.25f;
    scene.bloomIntensity = 0.125f;
    scene.exposure = 1.5f;
    scene.encoding = RenderSettings::SceneEncoding::LinearNoToneMap;
    scene.quantize = RenderSettings::OutputQuantize::Rgb565;
    scene.toneMap = RenderSettings::ToneMap::KhronosNeutral;
    scene.transfer = RenderSettings::OutputTransfer::Srgb;
    scene.vignette = 0.5f;
    scene.vignetteSoftness = 0.75f;
    scene.grain = 0.03f;
    scene.chromaticAberration = 1.25f;
    scene.dither = true;
    scene.fxaa = true;
    scene.grade.lift = {0.1f, 0.2f, 0.3f};
    scene.grade.gamma = {1.1f, 1.2f, 1.3f};
    scene.grade.gain = {0.7f, 0.8f, 0.9f};
    scene.grade.saturation = 0.25f;
    const BloomPass::Settings s = PostSettingsFor(&scene, 2.0, ColourVision::Deuteranopia);
    CHECK_MSG(s.grade == scene.grade, "the grade");
    CHECK_MSG(s.colourVision == ColourVision::Deuteranopia, "and the player's colour-vision mode");
    CHECK(s.threshold == 2.0f && s.softKnee == 0.25f && s.intensity == 0.125f && s.exposure == 1.5f);
    CHECK(s.encoding == scene.encoding && s.quantize == scene.quantize);
    CHECK(s.toneMap == scene.toneMap && s.transfer == scene.transfer);
    CHECK(s.vignette == 0.5f && s.vignetteSoftness == 0.75f && s.grain == 0.03f && s.chromaticAberration == 1.25f && s.dither && s.fxaa);
    CHECK_EQ(s.grainSeed, 120u);
    const BloomPass::Settings none = PostSettingsFor(nullptr, 2.0, ColourVision::Tritanopia);
    CHECK_MSG(none.colourVision == ColourVision::Tritanopia, "which a scene with no look does not lose");
    CHECK_MSG(none.intensity == BloomPass::Settings{}.intensity && NeedsFinishing(none),
              "a registry with no look takes the pass's defaults, and the filter still asks for the finishing composite");
    CHECK_MSG(!NeedsFinishing(PostSettingsFor(nullptr, 2.0, ColourVision::None)), "with neither, the plain composite");
}

// The app pushes PostSettingsFor(the scene's look, the frame clock, the player's mode), and the mode has to arrive in the number the shader reads
// (gamma.w). The app's own call is in its frame loop, which no suite constructs, so that line is held as text.
void testThePlayersColourVisionModeReachesTheShader() {
    for (const ColourVision mode : {ColourVision::None, ColourVision::Protanopia, ColourVision::Deuteranopia, ColourVision::Tritanopia}) {
        const std::string name = "mode " + std::to_string(static_cast<int>(mode));
        entt::registry registry;
        AccessibilitySettings player;
        player.colourVision = mode;
        registry.ctx().insert_or_assign(player);
        registry.ctx().insert_or_assign(RenderSettings{});
        const BloomPass::Settings pushed = PostSettingsFor(registry.ctx().find<RenderSettings>(), 0.0, Accessibility::Of(registry).colourVision);
        CHECK_MSG(BloomPass::GradeValue(pushed).gamma.w == static_cast<float>(mode), "the player's mode is the shader's number: " + name);
        CHECK_MSG(NeedsFinishing(pushed) == (mode != ColourVision::None), "and takes the finishing composite when there is one: " + name);
    }

    std::string app;
    for (const char c : textOf("src/core/SupersonicApp.cpp")) {
        if (c != ' ' && c != '\n' && c != '\r' && c != '\t') app += c;
    }
    CHECK_MSG(app.find("bloom->SetSettings(PostSettingsFor(m_registry.ctx().find<RenderSettings>(),clock!=nullptr?clock->real:0.0,"
                       "Accessibility::Of(m_registry).colourVision));") != std::string::npos,
              "the app hands the pass the scene's look, the clock's real seconds and the player's mode");
}

void testARenderTextureKeepsTheLookAndDropsTheScreensEffects() {
    BloomPass::Settings main{};
    main.exposure = 0.5f;
    main.toneMap = RenderSettings::ToneMap::Aces;
    main.transfer = RenderSettings::OutputTransfer::Srgb;
    main.dither = true;
    main.vignette = 0.5f;
    main.grain = 0.1f;
    main.chromaticAberration = 3.0f;
    main.grade.saturation = 0.25f;
    main.grade.lift = {0.1f, 0.0f, 0.0f};
    main.colourVision = ColourVision::Protanopia;
    const BloomPass::Settings texture = BloomPass::ForRenderTexture(main);
    CHECK_MSG(texture.colourVision == ColourVision::Protanopia,
              "the player's filter stays: the HUD and the screen overlay show the composited picture after the view is filtered, and nothing filters it then");
    CHECK_MSG(texture.grade == main.grade, "the grade is part of the look, as the exposure and the operator are");
    CHECK(texture.vignette == 0.0f && texture.grain == 0.0f && texture.chromaticAberration == 0.0f);
    CHECK_MSG(texture.exposure == 0.5f && texture.toneMap == main.toneMap && texture.transfer == main.transfer && texture.dither,
              "and keeps the exposure, the operator, the transfer and the dithering");
}

// The operators against their sources' formulae, worked outside the engine (python, from the files in third_party/tonemapping).
void testTheToneOperatorsAreTheirSourcesFormulae() {
    const struct {
        glm::vec3 in, aces, neutral, agx;
    } rows[] = {
        {{0.18f, 0.18f, 0.18f}, {0.266899f, 0.266899f, 0.266899f}, {0.14f, 0.14f, 0.14f}, {0.214549f, 0.214502f, 0.214499f}},
        {{1.0f, 1.0f, 1.0f}, {0.803797f, 0.803797f, 0.803797f}, {0.869091f, 0.869091f, 0.869091f}, {0.590229f, 0.590136f, 0.590102f}},
        {{4.0f, 0.5f, 0.1f}, {0.973417f, 0.616307f, 0.125840f}, {0.983256f, 0.382473f, 0.313812f}, {0.986347f, 0.524875f, 0.354265f}},
        {{0.01f, 0.02f, 0.03f}, {0.003770f, 0.010499f, 0.019758f}, {0.000625f, 0.010625f, 0.020625f}, {0.005867f, 0.019272f, 0.032725f}},
        {{2.0f, 0.5f, 0.1f}, {0.914855f, 0.616307f, 0.125840f}, {0.96f, 0.321136f, 0.150772f}, {0.816277f, 0.453794f, 0.263061f}},
    };
    const auto close = [](const glm::vec3& a, const glm::vec3& b, float eps) {
        return std::fabs(a.r - b.r) <= eps && std::fabs(a.g - b.g) <= eps && std::fabs(a.b - b.b) <= eps;
    };
    for (const auto& row : rows) {
        const std::string at = "at (" + std::to_string(row.in.r) + ", " + std::to_string(row.in.g) + ", " + std::to_string(row.in.b) + ")";
        CHECK_MSG(close(CompositeMath::ToneAces(row.in), row.aces, 2e-6f), "ACES " + at);
        CHECK_MSG(close(CompositeMath::ToneKhronosNeutral(row.in), row.neutral, 2e-6f), "Khronos PBR Neutral " + at);
        CHECK_MSG(close(CompositeMath::ToneAgX(row.in), row.agx, 5e-5f), "AgX " + at);
        CHECK_MSG(close(CompositeMath::ToneReinhard(row.in), row.in / (row.in + 1.0f), 1e-7f), "Reinhard " + at);
    }
}

void testTheFinishingTwinWithNothingAskedIsThePlainComposite() {
    using Encoding = RenderSettings::SceneEncoding;
    const glm::vec3 scenes[] = {{0.0f, 0.0f, 0.0f}, {0.01f, 0.2f, 0.9f}, {1.0f, 3.0f, 12.0f}};
    const glm::vec3 bloom(0.25f, 0.5f, 0.125f);
    bool same = true;
    for (const Encoding encoding : {Encoding::LinearHdr, Encoding::LinearNoToneMap, Encoding::DisplayEncoded}) {
        for (const auto quantize : {RenderSettings::OutputQuantize::None, RenderSettings::OutputQuantize::Rgb565}) {
            BloomPass::Settings settings{};
            settings.encoding = encoding;
            settings.quantize = quantize;
            settings.exposure = 1.25f;
            for (const glm::vec3& scene : scenes) {
                const glm::vec4 value = BloomPass::CompositeValue(settings);
                const glm::vec3 plain = CompositeMath::Composite(scene, bloom, value);
                const glm::vec3 fx = CompositeMath::CompositeFx(scene, bloom, value, BloomPass::EffectsValue(settings),
                                                                BloomPass::FinishValue(settings), glm::vec2(0.1f, 0.9f), 3u, 5u);
                same = same && glm::clamp(plain, 0.0f, 1.0f) == fx;
            }
        }
    }
    CHECK_MSG(same, "with nothing asked for, the finishing composite writes what the plain one writes, every encoding and quantising");

    // And the effects are applied after the encoding: a full vignette makes a corner black whatever the radiance, and the grain is then added to it.
    BloomPass::Settings settings{};
    settings.vignette = 1.0f;
    settings.vignetteSoftness = 0.5f;
    const auto corner = [&](const BloomPass::Settings& s, std::uint32_t x, std::uint32_t y) {
        return CompositeMath::CompositeFx(glm::vec3(4.0f), glm::vec3(0.0f), BloomPass::CompositeValue(s), BloomPass::EffectsValue(s),
                                          BloomPass::FinishValue(s), glm::vec2(1.0f, 1.0f), x, y);
    };
    CHECK_MSG(corner(settings, 0u, 0u) == glm::vec3(0.0f), "a full vignette at a corner is black");
    settings.grain = 0.1f;
    settings.grainSeed = 9u;
    const float noise = CompositeMath::Grain(2u, 3u, 9u, 0.1f);
    CHECK_MSG(corner(settings, 2u, 3u) == glm::vec3(std::clamp(noise, 0.0f, 1.0f)), "and the grain goes on top of the darkened picture");
    settings.vignette = 0.0f;
    settings.grain = 0.0f;
    settings.dither = true;
    const glm::vec3 flat = CompositeMath::Composite(glm::vec3(0.5f), glm::vec3(0.0f), BloomPass::CompositeValue(settings));
    const glm::vec3 dithered = CompositeMath::CompositeFx(glm::vec3(0.5f), glm::vec3(0.0f), BloomPass::CompositeValue(settings),
                                                          BloomPass::EffectsValue(settings), BloomPass::FinishValue(settings),
                                                          glm::vec2(0.5f), 1u, 2u);
    CHECK_MSG(dithered == flat + glm::vec3(CompositeMath::DitherOffset(1u, 2u)), "dithering adds the Bayer step of the pixel");
}

void testTheFinishingShaderCarriesItsSourcesConstants() {
    const std::string fx = textOf("assets/shaders/bloom_composite_fx.frag");
    const std::string neutral = textOf("third_party/tonemapping/pbrNeutral.glsl");
    const std::string three = textOf("third_party/tonemapping/three-tonemapping_pars_fragment.glsl.js");
    const std::string bgfx = textOf("third_party/tonemapping/bgfx-shaderlib.sh");
    const auto both = [&fx](const std::string& source, const char* number, const char* where) {
        CHECK_MSG(source.find(number) != std::string::npos, std::string(where) + " has " + number);
        CHECK_MSG(fx.find(number) != std::string::npos, std::string("and bloom_composite_fx.frag copies it: ") + number);
    };
    for (const char* number : {"0.8 - 0.04", "0.15", "6.25 * x * x", "0.08", "0.04"}) both(neutral, number, "pbrNeutral.glsl");
    for (const char* number : {"0.856627153315983", "0.137318972929847", "0.11189821299995", "0.0951212405381588", "0.761241990602591",
                               "0.0767994186031903", "0.0482516061458583", "0.101439036467562", "0.811302368396859", "1.1271005818144368",
                               "0.1413297634984383", "0.14132976349843826", "0.11060664309660323", "1.157823702216272",
                               "0.11060664309660294", "0.016493938717834573", "0.016493938717834257", "1.2519364065950405", "12.47393",
                               "4.026069", "15.5", "40.14", "31.96", "6.868", "0.4298", "0.1191", "0.00232", "0.6274", "0.0691", "0.0164",
                               "0.3293", "0.9195", "0.0880", "0.0433", "0.0113", "0.8956", "1.6605", "0.1246", "0.0182", "0.5876", "1.1329",
                               "0.1006", "0.0728", "0.0083", "1.1187"}) {
        both(three, number, "three's tone mapping");
    }
    for (const char* number : {"2.51", "0.03", "2.43", "0.59", "0.14"}) both(bgfx, number, "bgfx's toAcesFilmic");
    // The grade (HK6 stage A), which CompositeMath::ApplyGrade mirrors.
    for (const char* text : {"params.gain.rgb * (color + params.lift.rgb * (vec3(1.0) - color))", "vec3(1.0) / max(params.gamma.rgb, vec3(1e-3))",
                             "dot(c, vec3(0.2126, 0.7152, 0.0722))", "mix(vec3(luma), c, params.lift.a)"}) {
        CHECK_MSG(fx.find(text) != std::string::npos, std::string("bloom_composite_fx.frag has ") + text);
    }

    // And the engine's own parts, which the CPU twin mirrors.
    for (const char* text : {"0x8DA6B343u", "0xD8163841u", "0xCB1AB31Fu", "0x27D4EB2Fu", "0x7FEB352Du", "0x846CA68Bu",
                             "float[16](0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0, 7.0, 13.0, 5.0)",
                             "vec3(1.0 / 2.2)", "vec3(0.0031308)", "12.92 * linear", "1.055 * pow(linear, vec3(1.0 / 2.4)) - 0.055",
                             "params.value.w > 0.5", "vec3(31.0, 63.0, 31.0)", "params.effects.x < 0.5", "params.effects.x < 1.5",
                             "params.effects.x < 2.5", "params.effects.y < 0.5", "params.value.z < 0.5", "params.value.z < 1.5"}) {
        CHECK_MSG(fx.find(text) != std::string::npos, std::string("bloom_composite_fx.frag has ") + text);
    }
    CHECK_EQ(static_cast<int>(RenderSettings::ToneMap::AgX), 3);
    CHECK_EQ(static_cast<int>(RenderSettings::OutputTransfer::Srgb), 1);
}

void testThePlacementDecidesWhereTheOverlayIsDrawn() {
    // A game that sets nothing draws into the picture, whatever the picture's
    // size; WindowWhenScaled leaves the picture only when it is not the image's
    // size, down to one line; Window leaves it always; and no extent of zero is
    // a picture to decide about.
    CHECK_MSG(ScreenOverlay::Placement{} == ScreenOverlay::Placement::Picture, "the default is the picture");
    using P = ScreenOverlay::Placement;
    const glm::uvec2 window(1340u, 800u);
    const struct {
        P placement;
        glm::uvec2 picture;
        glm::uvec2 image;
        bool atWindow;
        const char* what;
    } rows[] = {
        {P::Picture, window, window, false, "Picture, the picture at the image's size"},
        {P::Picture, glm::uvec2(402u, 240u), window, false, "Picture, a picture at 0.3"},
        {P::Picture, glm::uvec2(1340u, 799u), window, false, "Picture, a picture one line short"},
        {P::Picture, glm::uvec2(0u, 800u), window, false, "Picture, no picture"},
        {P::Picture, window, glm::uvec2(0u, 0u), false, "Picture, no image"},
        {P::WindowWhenScaled, window, window, false, "WindowWhenScaled, the picture at the image's size"},
        {P::WindowWhenScaled, glm::uvec2(402u, 240u), window, true, "WindowWhenScaled, a picture at 0.3"},
        {P::WindowWhenScaled, glm::uvec2(1340u, 799u), window, true, "WindowWhenScaled, a picture one line short"},
        {P::WindowWhenScaled, glm::uvec2(0u, 800u), window, false, "WindowWhenScaled, no picture"},
        {P::WindowWhenScaled, window, glm::uvec2(0u, 0u), false, "WindowWhenScaled, no image"},
        {P::Window, window, window, true, "Window, the picture at the image's size"},
        {P::Window, glm::uvec2(402u, 240u), window, true, "Window, a picture at 0.3"},
        {P::Window, glm::uvec2(1340u, 799u), window, true, "Window, a picture one line short"},
        {P::Window, glm::uvec2(0u, 800u), window, false, "Window, no picture"},
        {P::Window, window, glm::uvec2(0u, 0u), false, "Window, no image"},
    };
    for (const auto& row : rows) {
        CHECK_MSG(ScreenOverlay::AtWindowResolution(row.placement, row.picture, row.image) == row.atWindow, row.what);
    }
}

void testTheWindowRectIsWhereThePictureIsShown() {
    using Rect = ScreenOverlay::WindowRect;
    const auto viewportIs = [](const Rect& rect, glm::vec2 offset, glm::vec2 extent) {
        return near2(rect.offset, offset) && near2(rect.extent, extent);
    };
    const auto scissorIs = [](const Rect& rect, glm::ivec2 offset, glm::uvec2 extent) {
        return rect.scissorOffset == offset && rect.scissorExtent == extent;
    };
    const glm::uvec2 tablet(1340u, 800u);

    // The game view: the picture shown edge to edge on a 1340x800 window.
    Rect rect = ScreenOverlay::WindowRectFor(glm::vec2(0.0f), glm::vec2(1340.0f, 800.0f), glm::vec2(0.0f),
                                             glm::vec2(1.0f), tablet);
    CHECK(rect.visible);
    CHECK_MSG(viewportIs(rect, glm::vec2(0.0f), glm::vec2(1340.0f, 800.0f)), "the viewport is the window");
    CHECK_MSG(scissorIs(rect, glm::ivec2(0), tablet), "and so is the scissor");

    // A retina display: ImGui's points are half the framebuffer's pixels.
    rect = ScreenOverlay::WindowRectFor(glm::vec2(0.0f), glm::vec2(670.0f, 400.0f), glm::vec2(0.0f), glm::vec2(2.0f),
                                        tablet);
    CHECK_MSG(rect.visible && viewportIs(rect, glm::vec2(0.0f), glm::vec2(1340.0f, 800.0f)),
              "at a framebuffer scale of 2 the viewport is in pixels");
    CHECK(scissorIs(rect, glm::ivec2(0), tablet));

    // An image placed inside the display, whose own origin is not (0, 0).
    rect = ScreenOverlay::WindowRectFor(glm::vec2(150.0f, 100.0f), glm::vec2(450.0f, 300.0f), glm::vec2(100.0f, 50.0f),
                                        glm::vec2(1.0f), tablet);
    CHECK_MSG(rect.visible && viewportIs(rect, glm::vec2(50.0f, 50.0f), glm::vec2(300.0f, 200.0f)),
              "the display's origin is taken off");
    CHECK(scissorIs(rect, glm::ivec2(50, 50), glm::uvec2(300u, 200u)));

    // Half off the framebuffer: the quads are fractions of the WHOLE image, so
    // the viewport keeps it whole, and only the scissor is clamped.
    rect = ScreenOverlay::WindowRectFor(glm::vec2(-670.0f, 0.0f), glm::vec2(670.0f, 800.0f), glm::vec2(0.0f),
                                        glm::vec2(1.0f), tablet);
    CHECK(rect.visible);
    CHECK_MSG(viewportIs(rect, glm::vec2(-670.0f, 0.0f), glm::vec2(1340.0f, 800.0f)), "the viewport is not clamped");
    CHECK_MSG(scissorIs(rect, glm::ivec2(0), glm::uvec2(670u, 800u)), "the scissor is");
    rect = ScreenOverlay::WindowRectFor(glm::vec2(670.0f, 400.0f), glm::vec2(2010.0f, 1200.0f), glm::vec2(0.0f),
                                        glm::vec2(1.0f), tablet);
    CHECK_MSG(rect.visible && scissorIs(rect, glm::ivec2(670, 400), glm::uvec2(670u, 400u)),
              "off the bottom-right too");

    // Nothing to draw: an empty image, one wholly off the framebuffer, no framebuffer.
    CHECK(!ScreenOverlay::WindowRectFor(glm::vec2(10.0f), glm::vec2(10.0f, 50.0f), glm::vec2(0.0f), glm::vec2(1.0f),
                                        tablet).visible);
    CHECK(!ScreenOverlay::WindowRectFor(glm::vec2(-500.0f, 0.0f), glm::vec2(-10.0f, 800.0f), glm::vec2(0.0f),
                                        glm::vec2(1.0f), tablet).visible);
    CHECK(!ScreenOverlay::WindowRectFor(glm::vec2(0.0f), glm::vec2(1340.0f, 800.0f), glm::vec2(0.0f), glm::vec2(1.0f),
                                        glm::uvec2(0u)).visible);

    // A fractional edge is rounded outwards, so a pixel whose centre the image
    // covers is not cut by the scissor.
    rect = ScreenOverlay::WindowRectFor(glm::vec2(0.5f, 0.5f), glm::vec2(100.25f, 50.75f), glm::vec2(0.0f),
                                        glm::vec2(1.0f), tablet);
    CHECK(scissorIs(rect, glm::ivec2(0), glm::uvec2(101u, 51u)));
}

void testTheWindowPipelineBlendsAsImGuiDoes() {
    // On the window the overlay is drawn over the picture ImGui has just drawn,
    // and the claim that an opaque HUD pixel is the same on both paths, and a
    // translucent one mixes the same way, rests on the two blends being one.
    // ImGui's is in its backend's source (imgui_impl_vulkan.cpp, the pipeline it
    // builds: color_attachment[0]), which is read here, as the shaders are.
    std::ifstream file("third_party/imgui/backends/imgui_impl_vulkan.cpp");
    CHECK_MSG(file.good(), "third_party/imgui/backends/imgui_impl_vulkan.cpp opens (the suite runs from the project root)");
    if (!file.good()) return;
    std::stringstream text;
    text << file.rdbuf();
    const std::string source = text.str();

    const std::map<std::string, int> constants = {
        {"VK_TRUE", static_cast<int>(VK_TRUE)},
        {"VK_FALSE", static_cast<int>(VK_FALSE)},
        {"VK_BLEND_FACTOR_ZERO", static_cast<int>(VK_BLEND_FACTOR_ZERO)},
        {"VK_BLEND_FACTOR_ONE", static_cast<int>(VK_BLEND_FACTOR_ONE)},
        {"VK_BLEND_FACTOR_SRC_ALPHA", static_cast<int>(VK_BLEND_FACTOR_SRC_ALPHA)},
        {"VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA", static_cast<int>(VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA)},
        {"VK_BLEND_OP_ADD", static_cast<int>(VK_BLEND_OP_ADD)},
    };
    const auto imguiValue = [&](const std::string& field) {
        const std::regex line("color_attachment\\[0\\]\\." + field + R"(\s*=\s*(VK_[A-Z_]+)\s*;)");
        std::smatch match;
        if (!std::regex_search(source, match, line)) return -1;
        const auto known = constants.find(match[1].str());
        return known == constants.end() ? -1 : known->second;
    };

    const VulkanPipelineOptions options = ScreenOverlayPipelineOptions(nullptr, false);
    const vk::PipelineColorBlendAttachmentState blend = ColorBlendFor(options);
    CHECK_MSG(imguiValue("blendEnable") == static_cast<int>(blend.blendEnable), "both blend");
    CHECK_MSG(imguiValue("srcColorBlendFactor") == static_cast<int>(blend.srcColorBlendFactor), "colour from the source's alpha");
    CHECK_MSG(imguiValue("dstColorBlendFactor") == static_cast<int>(blend.dstColorBlendFactor), "over one minus it");
    CHECK_MSG(imguiValue("colorBlendOp") == static_cast<int>(blend.colorBlendOp), "added");
    CHECK_MSG(imguiValue("srcAlphaBlendFactor") == static_cast<int>(blend.srcAlphaBlendFactor), "alpha taken whole");
    CHECK_MSG(imguiValue("dstAlphaBlendFactor") == static_cast<int>(blend.dstAlphaBlendFactor), "over one minus it");
    CHECK_MSG(imguiValue("alphaBlendOp") == static_cast<int>(blend.alphaBlendOp), "added");

    // And the rest of the shape both overlay pipelines are built with: what the
    // picture's pipeline always was.
    CHECK_MSG(options.blendEnable && !options.depthWrite &&
                  options.cullMode == vk::CullModeFlags(vk::CullModeFlagBits::eNone) &&
                  !options.useVertexInput && options.samples == vk::SampleCountFlagBits::e1 &&
                  options.pushConstantSize == sizeof(ScreenOverlayPushConstants) &&
                  options.blendEquation == BlendEquation::Mix,
              "blended (Mix), no depth, no vertices, one sample, the quad's push block");

    // And the scene-set choice rides in the options, with no default: a pipeline's layout includes set 0's, so an overlay
    // built with the other choice than the scene pipelines asks the fragment stage for more storage buffers than the
    // compact set exists to stay under, and nothing on a GPU that allows many would ever say so.
    const VulkanPipelineOptions compact = ScreenOverlayPipelineOptions(nullptr, true);
    CHECK_MSG(compact.compactSceneSet && !options.compactSceneSet, "the flag asked is the flag carried, both ways");
    CHECK_MSG(compact.blendEnable == options.blendEnable && compact.depthWrite == options.depthWrite &&
                  compact.cullMode == options.cullMode && compact.useVertexInput == options.useVertexInput &&
                  compact.samples == options.samples && compact.pushConstantSize == options.pushConstantSize &&
                  compact.blendEquation == options.blendEquation,
              "and nothing else differs between the two");
}

// ---- Numbers of the scene that are not finite, or are far out, on their way to the shaders ----------------------------------------------
//
// The shaders' arithmetic is taken step by step in 32-bit floats here rather than through CompositeMath alone: the twin ends in clamps, which hide an
// infinity, and glm::max and glm::clamp may hide a NaN.

bool finiteAll(const glm::vec2& v) { return std::isfinite(v.x) && std::isfinite(v.y); }
bool finiteAll(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool finiteAll(const glm::vec4& v) { return finiteAll(glm::vec2(v.x, v.y)) && finiteAll(glm::vec2(v.z, v.w)); }

// Zero, ordinary numbers, the edges of a half float and of the bounds, far past them, both signs, and the three that are not numbers.
std::vector<float> extremeNumbers() {
    const float largest = std::numeric_limits<float>::max();
    const float inf = std::numeric_limits<float>::infinity();
    std::vector<float> numbers{0.0f, -0.0f, std::numeric_limits<float>::quiet_NaN()};
    for (const float n : {1e-45f, 1e-30f, 1e-3f, 0.01f, 0.5f, 0.99f, 1.0f, 2.0f, 10.0f, 1000.0f, 65504.0f, 65536.0f, 1e5f, 1e9f, 1e19f, 1e38f, largest, inf}) {
        numbers.push_back(n);
        numbers.push_back(-n);
    }
    return numbers;
}

// What the grade can be handed: the encoded picture, [0, 1] and a hair over it, grey and not.
const std::vector<glm::vec3>& gradeInputs() {
    static const std::vector<glm::vec3> inputs{glm::vec3(0.0f),  glm::vec3(1e-6f),          glm::vec3(0.5f),           glm::vec3(0.99f),
                                               glm::vec3(1.0f),  glm::vec3(1.0f + 1.0f / 131072.0f),
                                               {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},      {0.0f, 0.0f, 1.0f},        {0.2f, 0.7f, 1.0f}};
    return inputs;
}

// bloom_composite_fx.frag's graded() on every input, with the pushed numbers. mix() in both of the ways a compiler may lower it.
bool gradeStaysFinite(const BloomPass::GradeValues& g) {
    if (!finiteAll(g.lift) || !finiteAll(g.gamma) || !finiteAll(g.gain)) return false;
    for (const glm::vec3& color : gradeInputs()) {
        const glm::vec3 lifted = glm::vec3(g.gain) * (color + glm::vec3(g.lift) * (glm::vec3(1.0f) - color));
        if (!finiteAll(lifted)) return false;
        const glm::vec3 c = glm::pow(glm::max(lifted, glm::vec3(0.0f)), glm::vec3(1.0f) / glm::max(glm::vec3(g.gamma), glm::vec3(1e-3f)));
        const float luma = glm::dot(c, glm::vec3(0.2126f, 0.7152f, 0.0722f));
        const glm::vec3 oneWay = glm::vec3(luma) * (1.0f - g.lift.w) + c * g.lift.w;
        const glm::vec3 otherWay = glm::vec3(luma) + (c - glm::vec3(luma)) * g.lift.w;
        if (!finiteAll(c) || !std::isfinite(luma) || !finiteAll(oneWay) || !finiteAll(otherWay)) return false;
    }
    return true;
}

BloomPass::Settings gradedWith(const std::array<float, 3>& lift, const std::array<float, 3>& gamma, const std::array<float, 3>& gain,
                               float saturation) {
    BloomPass::Settings settings{};
    settings.grade.lift = lift;
    settings.grade.gamma = gamma;
    settings.grade.gain = gain;
    settings.grade.saturation = saturation;
    return settings;
}

void testNoGradeMakesAPixelThatIsNotANumber() {
    const float largest = std::numeric_limits<float>::max();

    // The ones found by hand, each a number a scene file can hold.
    struct Case {
        const char* name;
        BloomPass::Settings settings;
    };
    const Case cases[] = {
        {"gamma 0 with a gain above 1", gradedWith({0, 0, 0}, {0, 1, 1}, {2, 1, 1}, 1.0f)},
        {"a gain of 1e20 with gamma a half", gradedWith({0, 0, 0}, {0.5f, 0.5f, 0.5f}, {1e20f, 1e20f, 1e20f}, 1.0f)},
        {"a lift of 3e38 with a gain of 2", gradedWith({3e38f, 0, 0}, {1, 1, 1}, {2, 1, 1}, 1.0f)},
        {"a lift and a gain of -3e38", gradedWith({-3e38f, -3e38f, -3e38f}, {1, 1, 1}, {-3e38f, -3e38f, -3e38f}, 1.0f)},
        {"the largest saturation", gradedWith({0, 0, 0}, {1, 1, 1}, {1, 1, 1}, largest)},
        {"the least saturation", gradedWith({0, 0, 0}, {1, 1, 1}, {1, 1, 1}, -largest)},
        {"everything large at once", gradedWith({largest, largest, largest}, {0, 0, 0}, {largest, largest, largest}, largest)},
    };
    for (const Case& c : cases) {
        CHECK_MSG(gradeStaysFinite(BloomPass::GradeValue(c.settings)), std::string("the grade stays a number: ") + c.name);
    }

    // Every lift with every gamma, gain and saturation, the three channels alike: the worst the luma mix can be handed.
    const std::vector<float> numbers = extremeNumbers();
    long long swept = 0;
    long long broken = 0;
    for (const float lift : numbers) {
        for (const float gamma : numbers) {
            for (const float gain : numbers) {
                for (const float saturation : numbers) {
                    ++swept;
                    const BloomPass::Settings s = gradedWith({lift, lift, lift}, {gamma, gamma, gamma}, {gain, gain, gain}, saturation);
                    if (!gradeStaysFinite(BloomPass::GradeValue(s))) ++broken;
                }
            }
        }
    }
    CHECK_MSG(broken == 0, std::to_string(broken) + " of " + std::to_string(swept) + " grades make something that is not a number");
    CHECK_MSG(swept > 2000000, "control: the sweep ran");

    // And channels that differ, drawn from the same numbers, a draw a statement.
    std::uint32_t state = 0x9E3779B9u;
    const auto draw = [&]() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return numbers[state % numbers.size()];
    };
    long long mixed = 0;
    for (int i = 0; i < 200000; ++i) {
        std::array<float, 3> lift{};
        std::array<float, 3> gamma{};
        std::array<float, 3> gain{};
        for (std::size_t channel = 0; channel < 3; ++channel) {
            lift[channel] = draw();
            gamma[channel] = draw();
            gain[channel] = draw();
        }
        const float saturation = draw();
        if (!gradeStaysFinite(BloomPass::GradeValue(gradedWith(lift, gamma, gain, saturation)))) ++mixed;
    }
    CHECK_MSG(mixed == 0, std::to_string(mixed) + " grades with channels that differ make something that is not a number");

    // The scene the Outcome of W6-2 names, through the loader and into the push block.
    entt::registry registry;
    CHECK(SceneSerializer::DeserializeFromString(registry, R"({"Rendering": {"Grade": {"Gamma": [0, 1, 1], "Gain": [2, 1, 1]}}, "Entities": []})").ok);
    CHECK_MSG(gradeStaysFinite(BloomPass::GradeValue(PostSettingsFor(registry.ctx().find<RenderSettings>(), 0.0, ColourVision::None))),
              "a loaded scene with that grade draws a number");
}

// Nothing a person would set is moved: the pushed numbers are the scene's own, to the bit.
void testAnOrdinaryGradeAndPostNumberArePushedAsWritten() {
    std::uint32_t state = 0x2545F491u;
    const auto between = [&](float lowest, float highest) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return lowest + (highest - lowest) * (static_cast<float>(state >> 8) / 16777216.0f);
    };
    int gradesMoved = 0;
    int numbersMoved = 0;
    for (int i = 0; i < 100000; ++i) {
        BloomPass::Settings s{};
        for (std::size_t channel = 0; channel < 3; ++channel) {
            s.grade.lift[channel] = between(-1.0f, 1.0f);
            s.grade.gamma[channel] = between(0.1f, 5.0f);
            s.grade.gain[channel] = between(0.0f, 8.0f);
        }
        s.grade.saturation = between(0.0f, 4.0f);
        const BloomPass::GradeValues g = BloomPass::GradeValue(s);
        const bool same = g.lift == glm::vec4(s.grade.lift[0], s.grade.lift[1], s.grade.lift[2], s.grade.saturation) &&
                          g.gamma == glm::vec4(s.grade.gamma[0], s.grade.gamma[1], s.grade.gamma[2], 0.0f) &&
                          g.gain == glm::vec4(s.grade.gain[0], s.grade.gain[1], s.grade.gain[2], 0.0f);
        if (!same) ++gradesMoved;

        s.threshold = between(0.0f, 10.0f);
        s.softKnee = between(0.0f, 1.0f);
        s.intensity = between(0.0f, 4.0f);
        s.exposure = between(0.01f, 8.0f);
        if (BloomPass::BrightValue(s) != glm::vec2(s.threshold, s.softKnee) ||
            BloomPass::CompositeValue(s) != glm::vec4(s.intensity, s.exposure, 0.0f, 0.0f)) {
            ++numbersMoved;
        }
    }
    CHECK_MSG(gradesMoved == 0, std::to_string(gradesMoved) + " ordinary grades are pushed as something else");
    CHECK_MSG(numbersMoved == 0, std::to_string(numbersMoved) + " ordinary sets of post numbers are pushed as something else");

    // A very steep gamma on a channel that never passes 1 cannot overflow, and is left alone.
    const BloomPass::Settings steep = gradedWith({0, 0, 0}, {0, 0, 0}, {1, 0.5f, 1}, 1.0f);
    CHECK(glm::vec3(BloomPass::GradeValue(steep).gamma) == glm::vec3(0.0f));
}

void testNoExposureOrBloomNumberMakesAPixelThatIsNotANumber() {
    using Encoding = RenderSettings::SceneEncoding;
    using ToneMap = RenderSettings::ToneMap;
    const std::vector<float> numbers = extremeNumbers();

    // The bright pass, on a scene up to 51000 a channel: finite, and inside a half float, which is what its target is.
    const glm::vec3 lit[] = {glm::vec3(0.0f), glm::vec3(1e-3f), glm::vec3(1.0f), glm::vec3(51000.0f), {51000.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 51000.0f}};
    long long brightBroken = 0;
    for (const float threshold : numbers) {
        for (const float softKnee : numbers) {
            BloomPass::Settings s{};
            s.threshold = threshold;
            s.softKnee = softKnee;
            const glm::vec2 value = BloomPass::BrightValue(s);
            if (!finiteAll(value)) {
                ++brightBroken;
                continue;
            }
            const float knee = std::max(value.y, 0.0001f);
            for (const glm::vec3& color : lit) {
                const float brightness = glm::dot(color, glm::vec3(0.2126f, 0.7152f, 0.0722f));
                const float soft = (brightness - value.x + knee) / (2.0f * knee);
                const glm::vec3 kept = CompositeMath::BrightPass(color, value.x, value.y);
                if (!std::isfinite(soft) || !finiteAll(kept) || glm::any(glm::greaterThan(kept, glm::vec3(65504.0f)))) ++brightBroken;
            }
        }
    }
    CHECK_MSG(brightBroken == 0, std::to_string(brightBroken) + " bright passes make something a half float cannot hold");

    // The composite, on the largest scene and bloom a half float holds, through every encoding and operator.
    long long compositeBroken = 0;
    for (const float exposure : numbers) {
        for (const float intensity : numbers) {
            for (const Encoding encoding : {Encoding::LinearHdr, Encoding::LinearNoToneMap, Encoding::DisplayEncoded}) {
                BloomPass::Settings s{};
                s.encoding = encoding;
                s.exposure = exposure;
                s.intensity = intensity;
                const glm::vec4 value = BloomPass::CompositeValue(s);
                if (!finiteAll(value)) {
                    ++compositeBroken;
                    continue;
                }
                for (const float light : {0.0f, 0.5f, 65504.0f}) {
                    const glm::vec3 scene(light, 0.0f, light);
                    const glm::vec3 bloom(light);
                    const glm::vec3 exposed = (scene + bloom * value.x) * std::max(value.y, 0.0001f);
                    // ACES squares what it is handed, so that must stay a float too.
                    if (!finiteAll(exposed) || !finiteAll(exposed * (2.51f * exposed + glm::vec3(0.03f)))) ++compositeBroken;
                    if (!finiteAll(CompositeMath::Composite(scene, bloom, value))) ++compositeBroken;
                    for (const ToneMap toneMap : {ToneMap::Aces, ToneMap::KhronosNeutral, ToneMap::AgX}) {
                        BloomPass::Settings mapped = s;
                        mapped.toneMap = toneMap;
                        const BloomPass::GradeValues g = BloomPass::GradeValue(mapped);
                        const glm::vec3 out = CompositeMath::CompositeFx(scene, bloom, value, BloomPass::EffectsValue(mapped),
                                                                         BloomPass::FinishValue(mapped), glm::vec2(0.5f), 0u, 0u, g.lift, g.gamma,
                                                                         g.gain);
                        if (!finiteAll(out)) ++compositeBroken;
                    }
                }
            }
        }
    }
    CHECK_MSG(compositeBroken == 0, std::to_string(compositeBroken) + " composites make something that is not a number");

    // What each number that is not finite, or is far out, is drawn as.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float largest = std::numeric_limits<float>::max();
    BloomPass::Settings bad{};
    bad.exposure = nan;
    bad.intensity = nan;
    bad.threshold = nan;
    bad.softKnee = nan;
    CHECK_MSG(BloomPass::CompositeValue(bad) == BloomPass::CompositeValue(BloomPass::Settings{}) &&
                  BloomPass::BrightValue(bad) == BloomPass::BrightValue(BloomPass::Settings{}),
              "a number that is not one is drawn as the default");
    bad.intensity = -1.5f;
    CHECK_MSG(BloomPass::CompositeValue(bad).x == 0.0f, "a bloom that would take light away adds none");
    bad.softKnee = inf;
    CHECK_MSG(BloomPass::BrightValue(bad).y == 0.5f, "an endless knee is the default");
    bad.softKnee = largest;
    CHECK_MSG(BloomPass::BrightValue(bad).y == 0.5f, "and so is what a save writes for one");

    // A save writes an infinity as the largest float, and the loaded scene must draw as the unsaved one did.
    entt::registry registry;
    CHECK(SceneSerializer::DeserializeFromString(registry, R"({"Rendering": {"Exposure": 1e999, "BloomIntensity": 1e999, "BloomThreshold": -1e999,
                                                 "BloomSoftKnee": 1e999}, "Entities": []})")
              .ok);
    const BloomPass::Settings loaded = PostSettingsFor(registry.ctx().find<RenderSettings>(), 0.0, ColourVision::None);
    CHECK_MSG(std::isinf(loaded.exposure) && std::isinf(loaded.intensity) && std::isinf(loaded.threshold) && std::isinf(loaded.softKnee),
              "control: the file's numbers load as infinities");
    CHECK_MSG(finiteAll(BloomPass::CompositeValue(loaded)) && finiteAll(BloomPass::BrightValue(loaded)), "what is pushed is finite");
    entt::registry again;
    CHECK(SceneSerializer::DeserializeFromString(again, SceneSerializer::SerializeToString(registry)).ok);
    const BloomPass::Settings reloaded = PostSettingsFor(again.ctx().find<RenderSettings>(), 0.0, ColourVision::None);
    CHECK_MSG(BloomPass::CompositeValue(reloaded) == BloomPass::CompositeValue(loaded) &&
                  BloomPass::BrightValue(reloaded) == BloomPass::BrightValue(loaded),
              "and the saved scene draws as the loaded one");
}

// The scene's own numbers, where the CPU hands them to a shader: an emissive strength, a light's intensity or a fog colour that is not finite
// (1e999 in a file, or a script's arithmetic) left pixels that are not numbers, which are drawn black.
void testTheScenesNumbersAreBoundedOnTheirWayToTheShaders() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float largest = std::numeric_limits<float>::max();
    const auto colour = [](const glm::vec3& c) {
        return finiteAll(c) && !glm::any(glm::lessThan(c, glm::vec3(0.0f))) && !glm::any(glm::greaterThan(c, glm::vec3(ShaderNumbers::kMaxColour)));
    };

    // The push block of a draw: the material's emission, a surface's, and a highlight's glow.
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& material = registry.emplace<MaterialComponent>(entity);
    for (const float bad : {nan, inf, -inf, largest, -largest, 3.40282e38f, 1e30f, -5.0f}) {
        const std::string which = std::to_string(bad);
        material.emissiveColor = glm::vec3(1.0f, 0.5f, 0.0f);
        material.emissiveStrength = bad;
        CHECK_MSG(colour(glm::vec3(RenderSystem::BuildRecord(registry, entity, glm::mat4(1.0f)).emissive)), "an emissive strength of " + which);
        material.emissiveColor = glm::vec3(bad, 0.5f, 0.0f);
        material.emissiveStrength = 2.0f;
        CHECK_MSG(colour(glm::vec3(RenderSystem::BuildRecord(registry, entity, glm::mat4(1.0f)).emissive)), "an emissive colour of " + which);
        MeshMaterial section{};
        section.present = true;
        section.emissiveColor = glm::vec3(1.0f);
        section.emissiveStrength = bad;
        CHECK_MSG(colour(glm::vec3(RenderSystem::BuildRecord(registry, entity, glm::mat4(1.0f), &section).emissive)),
                  "a surface's emissive strength of " + which);
        HighlightComponent highlight;
        highlight.glow = glm::vec3(bad);
        PushConstantData lit{};
        RenderSystem::ApplyHighlight(highlight, lit);
        CHECK_MSG(finiteAll(lit.emissive) && finiteAll(lit.albedoColor), "a glow of " + which);
    }
    material.emissiveColor = glm::vec3(0.3f, 0.7f, 1.0f);
    material.emissiveStrength = 4.0f;
    CHECK_MSG(glm::vec3(RenderSystem::BuildRecord(registry, entity, glm::mat4(1.0f)).emissive) == material.emissiveColor * material.emissiveStrength,
              "an ordinary emission is pushed to the bit");

    // The 2D lights: colour and intensity are folded on the CPU.
    auto& lamp = registry.emplace<Light2DComponent>(entity);
    lamp.range = 4.0f;
    for (const float bad : {nan, inf, -inf, largest, 3.40282e38f, 1e30f}) {
        for (const bool inColour : {false, true}) {
            lamp.color = inColour ? glm::vec3(bad, 1.0f, 1.0f) : glm::vec3(1.0f, 0.5f, 0.0f);
            lamp.intensity = inColour ? 2.0f : bad;
            std::vector<GpuLight2D> out;
            Light2D::GatherLights2D(registry, out, kMaxLights2D);
            CHECK_MSG(std::all_of(out.begin(), out.end(), [](const GpuLight2D& packed) { return finiteAll(packed.color); }),
                      "a 2D light of " + std::to_string(bad) + (inColour ? " in its colour" : " for its intensity"));
        }
    }
    lamp.color = glm::vec3(1.0f);
    lamp.intensity = 1e30f;
    std::vector<GpuLight2D> bright;
    Light2D::GatherLights2D(registry, bright, kMaxLights2D);
    CHECK_MSG(bright.size() == 1 && bright[0].color == glm::vec3(ShaderNumbers::kMaxColour), "a vast finite one is held, not dropped");
    lamp.color = glm::vec3(1e30f);
    bright.clear();
    Light2D::GatherLights2D(registry, bright, kMaxLights2D);
    CHECK_MSG(bright.size() == 1 && bright[0].color == glm::vec3(ShaderNumbers::kMaxColour), "and so is the product of a vast colour and a vast intensity");
    lamp.color = glm::vec3(1.0f, 0.5f, 0.1f);
    lamp.intensity = 3.0f;
    std::vector<GpuLight2D> ordinary;
    Light2D::GatherLights2D(registry, ordinary, kMaxLights2D);
    CHECK_MSG(ordinary.size() == 1 && ordinary[0].color == lamp.color * lamp.intensity, "an ordinary 2D light is packed to the bit");

    // The colour the view is cleared to.
    RenderSettings look;
    look.encoding = RenderSettings::SceneEncoding::DisplayEncoded;   // the authored colour, verbatim
    look.backgroundColor[0] = -0.5f;
    look.backgroundColor[1] = inf;
    look.backgroundColor[2] = 1e30f;
    CHECK_MSG((RenderSettings::SceneClearColor(&look) == std::array<float, 3>{0.0f, 0.0f, ShaderNumbers::kMaxColour}), "a clear colour is one a picture can hold");
    look.backgroundColor[0] = nan;
    CHECK(RenderSettings::SceneClearColor(&look)[0] == 0.0f);

    // What the renderer uploads for a light and for the fog.
    const float fogColour[3] = {0.55f, 0.6f, 0.68f};
    const float badColour[3] = {inf, -1.0f, nan};
    CHECK_MSG(ShaderNumbers::Light(glm::vec3(1.0f, 0.95f, 0.85f), 1.2f) == glm::vec4(1.0f, 0.95f, 0.85f, 1.2f), "an ordinary light is uploaded to the bit");
    CHECK_MSG(ShaderNumbers::Light(glm::vec3(1.0f), -2.0f).w == -2.0f, "a light that takes light away still does");
    CHECK_MSG(ShaderNumbers::Light(glm::vec3(1.0f), 1e30f).w == ShaderNumbers::kMaxColour && ShaderNumbers::Light(glm::vec3(1.0f), -1e30f).w == -ShaderNumbers::kMaxColour,
              "a vast intensity is held either way");
    CHECK_MSG(ShaderNumbers::Colour(glm::vec3(-1.0f, 0.0f, 0.0f), -2.0f) == glm::vec3(0.0f), "a colour below none is none before its factor, or the two signs would make light");
    CHECK_MSG(ShaderNumbers::Colour(glm::vec3(ShaderNumbers::kMaxColour), 1e35f) == glm::vec3(ShaderNumbers::kMaxColour), "and a factor too large to multiply by is not used");
    CHECK_MSG(ShaderNumbers::Light(glm::vec3(inf, nan, -1.0f), inf) == glm::vec4(0.0f), "nothing that is not a number, and no colour below none");
    CHECK_MSG(ShaderNumbers::Light(glm::vec3(1e30f), largest) == glm::vec4(glm::vec3(ShaderNumbers::kMaxColour), 0.0f),
              "a vast colour is held, and the largest float is the infinity it was saved from");
    CHECK_MSG(ShaderNumbers::Fog(fogColour, 0.02f) == glm::vec4(0.55f, 0.6f, 0.68f, 0.02f), "ordinary fog is uploaded to the bit");
    CHECK_MSG(ShaderNumbers::Fog(badColour, nan) == glm::vec4(0.0f), "fog that is not a number is none");
    CHECK(ShaderNumbers::Fog(fogColour, -inf).w == 0.0f);
    for (const float thick : {inf, largest, 3.40282e38f}) {
        const float density = ShaderNumbers::Fog(fogColour, thick).w;
        CHECK_MSG(density == ShaderNumbers::kMaxFogDensity, "endless fog is the thickest");
        // Far above a mist layer, where its mean density is too small for a float: nothing times an endless density is not a number.
        CHECK_MSG(std::isfinite(FogVisibility(glm::vec3(0.0f, 1000.0f, 0.0f), glm::vec3(0.0f, 1000.0f, 50.0f), density, 0.0f, 1.0f)),
                  "and the shader's arithmetic stays a number with it");
    }

    // The fog, the lights and the environments are uploaded by the renderer, which builds nothing without a device: read as text that it takes them
    // through core/ShaderNumbers.hpp and no other way.
    const std::string renderer = textOf("src/renderer/VulkanRenderer.cpp");
    const auto times = [&](const std::string& text) {
        int count = 0;
        for (std::size_t at = renderer.find(text); at != std::string::npos; at = renderer.find(text, at + 1)) ++count;
        return count;
    };
    CHECK_MSG(times("ShaderNumbers::Fog(rendering->fogColor, rendering->fogDensity)") == 1, "the fog");
    CHECK_MSG(times("ShaderNumbers::Light(light.color, light.intensity)") == 3, "the scene's lights and the effects'");
    CHECK_MSG(times("glm::vec4(light.color, light.intensity)") == 0, "and none past it");
    CHECK_MSG(times("ShaderNumbers::Colour(source.ambient)") == 1 && times("ShaderNumbers::Colour(source.ambientGround)") == 1, "the ambient");
    CHECK_MSG(times("intensity = ShaderNumbers::Colour(intensity);") == 1, "an environment's intensity, before it is asked for");
    // The bright pass's push and the environment a level change bakes ahead are read the same way: the first takes BrightValue, and the second
    // holds the intensity as the renderer does when it looks the bake up, or a bake past a bound would be made and never taken.
    CHECK_MSG(textOf("src/renderer/BloomPass.cpp").find("params.value = glm::vec4(BrightValue(m_settings), 0.0f, 0.0f);") != std::string::npos, "the bright pass");
    CHECK_MSG(textOf("src/core/SceneManager.cpp").find("const float held = ShaderNumbers::Colour(intensity);") != std::string::npos, "the environment baked ahead");
}

// A spot's half angles and a light's aim: a cosine or a normalize of one that is not finite is not a number, and both go to the shader.
void testALightsAimAndAnglesAreNumbers() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float largest = std::numeric_limits<float>::max();
    const float pi = glm::pi<float>();
    const glm::vec3 down(0.0f, -1.0f, 0.0f);

    // Nothing with no usable length is normalized: not finite, or finite with a length that is not.
    for (const glm::vec3& bad : {glm::vec3(inf, 0.0f, 0.0f), glm::vec3(0.0f, -inf, 0.0f), glm::vec3(nan, 1.0f, 0.0f), glm::vec3(3e38f, 3e38f, 3e38f),
                                 glm::vec3(2e19f, 0.0f, 0.0f), glm::vec3(0.0f, largest, 0.0f), glm::vec3(0.0f)}) {
        CHECK_MSG(ShaderNumbers::Aim(bad, down) == down,
                  "the fallback aim for (" + std::to_string(bad.x) + ", " + std::to_string(bad.y) + ", " + std::to_string(bad.z) + ")");
    }
    CHECK(ShaderNumbers::Aim(glm::vec3(1e18f, 0.0f, 0.0f), down) == glm::vec3(1.0f, 0.0f, 0.0f));

    // A half angle that is not finite, or is what a save writes for an infinity, is the component's default; a finite one is held to half a turn either way.
    const float inner = LightComponent{}.innerAngle;
    const float outer = LightComponent{}.outerAngle;
    for (const float bad : {nan, inf, -inf, largest, -largest}) {
        const ShaderNumbers::HalfAngles narrow = ShaderNumbers::SpotHalfAngles(bad, 1.0f, inner, outer);
        CHECK_MSG(narrow.inner == inner && narrow.outer == 1.0f, "an inner angle of " + std::to_string(bad));
        const ShaderNumbers::HalfAngles wide = ShaderNumbers::SpotHalfAngles(0.1f, bad, inner, outer);
        CHECK_MSG(wide.inner == 0.1f && wide.outer == outer, "an outer angle of " + std::to_string(bad));
    }
    const ShaderNumbers::HalfAngles far = ShaderNumbers::SpotHalfAngles(-1e30f, 10.0f, inner, outer);
    CHECK(far.inner == -pi && far.outer == pi);

    // Ordinary ones reach the shader as they did, to the bit, and in either order.
    std::uint32_t state = 0x6C078965u;
    const auto between = [&](float lowest, float highest) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return lowest + (highest - lowest) * (static_cast<float>(state >> 8) / 16777216.0f);
    };
    int moved = 0;
    for (int i = 0; i < 100000; ++i) {
        const float a = between(-pi, pi);
        const float b = between(-pi, pi);
        const ShaderNumbers::HalfAngles held = ShaderNumbers::SpotHalfAngles(a, b, inner, outer);
        if (held.inner != std::min(a, b) || held.outer != std::max(a, b)) ++moved;
        const float x = between(-3.0f, 3.0f);
        const float y = between(-3.0f, 3.0f);
        const float z = between(-3.0f, 3.0f);
        const glm::vec3 direction(x, y, z);
        if (glm::length(direction) > 1e-4f && ShaderNumbers::Aim(direction, down) != glm::normalize(direction)) ++moved;
    }
    CHECK_MSG(moved == 0, std::to_string(moved) + " ordinary aims or angles are uploaded as something else");

    // Every pair of angles and every aim built of the extreme numbers: the cosines and the shadow's view-projection stay numbers.
    const std::vector<float> numbers = extremeNumbers();
    long long broken = 0;
    for (const float a : numbers) {
        for (const float b : numbers) {
            const ShaderNumbers::HalfAngles held = ShaderNumbers::SpotHalfAngles(a, b, inner, outer);
            const glm::vec3 aim = ShaderNumbers::Aim(glm::vec3(a, b, 0.5f), down);
            const glm::mat4 viewProj = SpotLight::BuildViewProj(glm::vec3(1.0f, 2.0f, 3.0f), aim, held.outer, 25.0f);
            bool finite = std::isfinite(std::cos(held.inner)) && std::isfinite(std::cos(held.outer)) && finiteAll(aim);
            for (int column = 0; column < 4; ++column) finite = finite && finiteAll(viewProj[column]);
            if (!finite) ++broken;
        }
    }
    CHECK_MSG(broken == 0, std::to_string(broken) + " spots are uploaded as something that is not a number");

    // The renderer takes every one of them through these and no other way (it builds nothing without a device, so its text is read).
    const std::string renderer = textOf("src/renderer/VulkanRenderer.cpp");
    const auto times = [&](const std::string& text) {
        int count = 0;
        for (std::size_t at = renderer.find(text); at != std::string::npos; at = renderer.find(text, at + 1)) ++count;
        return count;
    };
    CHECK_MSG(times("ShaderNumbers::Aim(light.direction") == 3 && times("light.direction") == 3, "the three aims: spot, directional and effect");
    CHECK_MSG(times("ShaderNumbers::SpotHalfAngles(light.innerAngle, light.outerAngle,") == 2 && times("light.innerAngle") == 2 &&
                  times("light.outerAngle") == 2,
              "the spot's angles and the effect spot's");
}

// A material's occlusion numbers and UV transform, where they go into a push block or the transform table.
void testAMaterialsOcclusionAndUvTransformAreNumbers() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float largest = std::numeric_limits<float>::max();

    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& material = registry.emplace<MaterialComponent>(entity);
    MeshMaterial section{};
    section.present = true;
    DecalDraw decal{};
    DecalLook look{};
    const auto lit = [&](float ao, float strength) {
        material.ao = ao;
        material.occlusionStrength = strength;
        return RenderSystem::BuildRecord(registry, entity, glm::mat4(1.0f));
    };
    for (const float bad : {nan, inf, -inf, largest, -largest}) {
        const std::string which = std::to_string(bad);
        CHECK_MSG(lit(bad, 0.5f).material.z == 1.0f, "an ao of " + which);
        CHECK_MSG(lit(0.5f, bad).emissive.w == 1.0f, "an occlusion strength of " + which);
        section.occlusionStrength = bad;
        CHECK_MSG(RenderSystem::BuildRecord(registry, entity, glm::mat4(1.0f), &section).emissive.w == 1.0f, "a surface's occlusion strength of " + which);
        look.asset.ao = bad;
        look.asset.occlusionStrength = bad;
        const PushConstantData record = RenderSystem::DecalRecord(decal, look, 0);
        CHECK_MSG(record.material.z == 1.0f && record.emissive.w == 1.0f, "a decal's ao and occlusion strength of " + which);
    }
    for (const float ordinary : {0.0f, 0.3f, 1.0f, 2.5f, -1.0f, 1e30f}) {
        const std::string which = std::to_string(ordinary);
        const PushConstantData pushed = lit(ordinary, ordinary);
        CHECK_MSG(pushed.material.z == ordinary && pushed.emissive.w == ordinary, "a finite ao and strength of " + which + " are pushed as they are");
        section.occlusionStrength = ordinary;
        CHECK_MSG(RenderSystem::BuildRecord(registry, entity, glm::mat4(1.0f), &section).emissive.w == ordinary, "and a surface's " + which);
        look.asset.ao = ordinary;
        look.asset.occlusionStrength = ordinary;
        const PushConstantData record = RenderSystem::DecalRecord(decal, look, 0);
        CHECK_MSG(record.material.z == ordinary && record.emissive.w == ordinary, "and a decal's " + which);
    }

    // The UV transform: a number that is not finite is the default's (scale 1, rotation 0, offset 0), one number at a time.
    const UvTransform identity{};
    for (const float bad : {nan, inf, -inf, largest}) {
        const std::string which = std::to_string(bad);
        const UvTransform all = MakeUvTransform(glm::vec2(bad), bad, glm::vec2(bad));
        CHECK_MSG(all.axes == identity.axes && all.offset == identity.offset, "a transform of nothing but " + which);
        const UvTransform some = MakeUvTransform(glm::vec2(bad, 0.5f), bad, glm::vec2(0.25f, bad));
        CHECK_MSG(some.axes == glm::vec4(1.0f, 0.0f, 0.0f, 0.5f) && some.offset == glm::vec4(0.25f, 0.0f, 0.0f, 0.0f),
                  "the other numbers beside " + which + " are kept");
    }
    std::uint32_t state = 0x41C64E6Du;
    const auto between = [&](float lowest, float highest) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return lowest + (highest - lowest) * (static_cast<float>(state >> 8) / 16777216.0f);
    };
    int moved = 0;
    for (int i = 0; i < 100000; ++i) {
        const float sx = between(-8.0f, 8.0f);
        const float sy = between(-8.0f, 8.0f);
        const float turn = between(-1000.0f, 1000.0f);
        const float ox = between(-1000.0f, 1000.0f);
        const float oy = between(-1000.0f, 1000.0f);
        const float c = std::cos(turn);
        const float n = std::sin(turn);
        const UvTransform made = MakeUvTransform(glm::vec2(sx, sy), turn, glm::vec2(ox, oy));
        if (made.axes != glm::vec4(c * sx, n * sx, -n * sy, c * sy) || made.offset != glm::vec4(ox, oy, 0.0f, 0.0f)) ++moved;
    }
    CHECK_MSG(moved == 0, std::to_string(moved) + " ordinary UV transforms are made as something else");

    // And the frame's table, which the scene pass reads.
    material.uvScale = glm::vec2(nan, inf);
    material.uvRotation = -inf;
    material.uvOffset = glm::vec2(nan);
    std::vector<UvTransform> table;
    MaterialSystem::GatherUvTransforms(registry, table, 16);
    bool allIdentity = !table.empty();
    for (const UvTransform& entry : table) allIdentity = allIdentity && entry.axes == identity.axes && entry.offset == identity.offset;
    CHECK_MSG(allIdentity && table.size() == 2, "a material that asks for nonsense draws untransformed from its own slot");
}

// The number the writer replaces is said once, not on every undo snapshot (every eighth idle frame), until it has been written finite again.
void testASubstitutedNumberIsSaidOnceUntilItIsFiniteAgain() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const auto warnings = [](const std::string& field) {
        int count = 0;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.level == Log::Level::Warning && entry.category == "SceneSerializer" && entry.message.find(field + " was ") != std::string::npos) ++count;
        }
        return count;
    };
    entt::registry registry;
    RenderSettings& rendering = registry.ctx().emplace<RenderSettings>();
    rendering.grain = inf;
    const SubstitutionWatch substitutions;
    Log::Clear();
    for (int write = 0; write < 3; ++write) SceneSerializer::SerializeSnapshot(registry);
    CHECK_MSG(warnings("Rendering.Grain") == 1, "one warning over three writes: " + std::to_string(warnings("Rendering.Grain")));
    CHECK_MSG(substitutions.Count() == 3, "and every write still counts it: " + std::to_string(substitutions.Count()));

    rendering.vignette = nan;
    SceneSerializer::SerializeSnapshot(registry);
    CHECK_MSG(warnings("Rendering.Vignette") == 1 && warnings("Rendering.Grain") == 1, "another field has its own");

    rendering.grain = 0.2f;
    SceneSerializer::SerializeSnapshot(registry);
    rendering.grain = -inf;
    SceneSerializer::SerializeSnapshot(registry);
    SceneSerializer::SerializeSnapshot(registry);
    CHECK_MSG(warnings("Rendering.Grain") == 2, "a new warning once it has been finite in between: " + std::to_string(warnings("Rendering.Grain")));
    CHECK_MSG(warnings("Rendering.Vignette") == 1, "and the one still not finite is not said again");
}

// The bloom's and the exposure's NaN draws the default (BloomPass), so it is saved as the default: written as 0 it drew differently once loaded (an exposure
// of 0 is black). An infinity is still written as the largest float, which draws the same bound.
void testANaNPostNumberIsSavedAsTheDefaultItDraws() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    entt::registry registry;
    RenderSettings& rendering = registry.ctx().emplace<RenderSettings>();
    rendering.exposure = nan;
    rendering.bloomIntensity = nan;
    rendering.bloomThreshold = nan;
    rendering.bloomSoftKnee = nan;
    const auto drawn = [](const entt::registry& world) {
        const BloomPass::Settings s = PostSettingsFor(world.ctx().find<RenderSettings>(), 0.0, ColourVision::None);
        return std::make_pair(BloomPass::CompositeValue(s), BloomPass::BrightValue(s));
    };
    const auto before = drawn(registry);

    const SubstitutionWatch substitutions;
    Log::Clear();
    const std::string saved = SceneSerializer::SerializeToString(registry);
    CHECK_MSG(substitutions.Count() == 4, "a checkpoint is still told of each: " + std::to_string(substitutions.Count()));
    int said = 0;
    for (const char* field : {"Rendering.Exposure", "Rendering.BloomIntensity", "Rendering.BloomThreshold", "Rendering.BloomSoftKnee"}) {
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.category == "SceneSerializer" && entry.message.find(std::string(field) + " was ") != std::string::npos) ++said;
        }
    }
    CHECK_MSG(said == 4, "and the log names them: " + std::to_string(said));

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, saved).ok);
    const RenderSettings* after = loaded.ctx().find<RenderSettings>();
    CHECK(after != nullptr);
    if (after == nullptr) return;
    const RenderSettings defaults;
    CHECK_MSG(after->exposure == defaults.exposure && after->bloomIntensity == defaults.bloomIntensity &&
                  after->bloomThreshold == defaults.bloomThreshold && after->bloomSoftKnee == defaults.bloomSoftKnee,
              "the four are saved as their defaults: " + std::to_string(after->exposure) + " " + std::to_string(after->bloomIntensity) + " " +
                  std::to_string(after->bloomThreshold) + " " + std::to_string(after->bloomSoftKnee));
    CHECK_MSG(drawn(loaded) == before, "and the saved scene draws as the unsaved one");

    // An infinity stays the largest float, either sign, and draws as before.
    rendering.exposure = inf;
    rendering.bloomIntensity = inf;
    rendering.bloomThreshold = -inf;
    rendering.bloomSoftKnee = -inf;
    CHECK_MSG(BloomPass::BrightValue(PostSettingsFor(&rendering, 0.0, ColourVision::None)).y == 0.0f, "a knee of minus infinity is 0, not the default");
    const auto endless = drawn(registry);
    entt::registry again;
    CHECK(SceneSerializer::DeserializeFromString(again, SceneSerializer::SerializeToString(registry)).ok);
    const RenderSettings* kept = again.ctx().find<RenderSettings>();
    CHECK_MSG(kept != nullptr && kept->exposure >= ShaderNumbers::kEndless && kept->bloomIntensity >= ShaderNumbers::kEndless &&
                  kept->bloomThreshold <= -ShaderNumbers::kEndless && kept->bloomSoftKnee <= -ShaderNumbers::kEndless,
              "an infinity is written as the largest float, to six digits, not as the default");
    CHECK(drawn(again) == endless);
}

// The largest colour uploaded has to survive the blur: each pass multiplies a flat colour by its weights' sum, a hair over 1, and a half float rounds
// what passes its largest to infinity.
void testAColourAtTheLimitStaysAHalfFloatThroughTheBlur() {
    const float halfMax = 65504.0f;
    int passes = 0;
    for (const PostStage step : PlanFor(BloomPass::Settings{})) {
        if (step == PostStage::BlurAcross || step == PostStage::BlurDown) ++passes;
    }
    CHECK_EQ(passes, 2);
    float most = ShaderNumbers::kMaxColour;
    for (int pass = 0; pass < passes; ++pass) most *= CompositeMath::BlurWeightSum();
    CHECK_MSG(most <= halfMax, "the largest colour, through the blur: " + std::to_string(most));
    CHECK_MSG(halfMax * CompositeMath::BlurWeightSum() >= 65520.0f, "control: the half float's largest would round to infinity after one pass");

    // And through the bright pass first, at thresholds from 0 up (below 0 the pass lifts a pixel, which no headroom here covers).
    const float c = ShaderNumbers::kMaxColour;
    for (const glm::vec3& color : {glm::vec3(c), glm::vec3(c, 0.0f, 0.0f), glm::vec3(0.0f, c, 0.0f), glm::vec3(0.0f, 0.0f, c)}) {
        for (const float threshold : {0.0f, 1.0f, 10.0f, 1000.0f}) {
            for (const float knee : {0.0f, 0.5f, BloomPass::kMaxBloomKnee}) {
                glm::vec3 kept = CompositeMath::BrightPass(color, threshold, knee);
                for (int pass = 0; pass < passes; ++pass) kept *= CompositeMath::BlurWeightSum();
                CHECK(!glm::any(glm::greaterThan(kept, glm::vec3(halfMax))));
            }
        }
    }

    // A gamma as large as a scene can write is pushed as at most 65536.
    const BloomPass::GradeValues steep = BloomPass::GradeValue(gradedWith({0, 0, 0}, {3e38f, 3e38f, 3e38f}, {1, 1, 1}, 1.0f));
    CHECK(glm::vec3(steep.gamma) == glm::vec3(BloomPass::kMaxGradeStrength));

    // The environment's intensity is bounded before the slot is asked for, in the source: a NaN equals nothing and would be loaded again every frame.
    const std::string renderer = textOf("src/renderer/VulkanRenderer.cpp");
    const std::size_t function = renderer.find("void VulkanRenderer::askEnvironmentSlot(");
    const std::size_t end = renderer.find("\nvoid VulkanRenderer::", function + 1);
    const std::size_t bound = renderer.find("intensity = ShaderNumbers::Colour(intensity);", function);
    const std::size_t ask = renderer.find(".Ask(", function);
    CHECK_MSG(function != std::string::npos && end != std::string::npos && bound < end && ask < end && bound < ask,
              "askEnvironmentSlot bounds the intensity before .Ask(");
}

} // namespace

static void runTests() {
    testAWholeImageQuadCoversClipSpaceTopLeftFirst();
    testACornerButtonLandsOnItsPixels();
    testTheSixVerticesAreTwoTrianglesCoveringTheRectangle();
    testTheTextureRectangleRidesTheSameCorners();
    testATurnedQuadTurnsInSquarePixels();
    testQuadsKeepTheOrderTheyWereAddedIn();
    testClearEmptiesTheListAndTheDropCount();
    testTheOverlayBlendsAsAPictureOverWhatIsThere();
    testTheShaderCarriesTheSameVertexTable();
    testTheCompositeUnderTheOverlayIsUnchangedByDefault();
    testADisplayEncodedCompositeRunsNoBloomWhateverItsIntensity();
    testTheCompositeShaderBranchesOnTheEnumsNumbers();
    testTheCompositeTwinWritesTheBytesTheShaderWrites();
    testTheCompositeTwinsBrightPassAndBlurSum();
    testTheCompositeTwinCopiesTheShadersConstants();
    testTheExactSrgbTransferIsTheStandards();
    testTheVignetteFallsOffTowardsTheCorners();
    testTheAberrationOffsetIsItsPixelsAtACorner();
    testTheGrainIsAnIntegerHashOfThePixelAndTheSeed();
    testTheDitherIsTheFourByFourBayerMatrix();
    testTheParametricGradeKeepsItsProperties();
    testAColourMatrixIsAppliedToTheLight();
    testThePlanRunsTheBloomPassesOnlyWhereTheyAddSomething();
    testAPlanWithoutBloomSendsTheCompositeAnIntensityOfZero();
    testOnlyWhatIsAskedForTakesTheFinishingComposite();
    testTheFinishingCompositeIsPushedItsSettings();
    testAFinishingNumberThatIsNotFiniteCannotReachTheShader();
    testAFinishingNumberSavedAsAnotherIsWarnedAbout();
    testFxaaFollowsTheCompositeOnlyOnASingleSample();
    testTheGradeIsPushedInThreeVectors();
    testNoGradeMakesAPixelThatIsNotANumber();
    testAnOrdinaryGradeAndPostNumberArePushedAsWritten();
    testNoExposureOrBloomNumberMakesAPixelThatIsNotANumber();
    testTheScenesNumbersAreBoundedOnTheirWayToTheShaders();
    testALightsAimAndAnglesAreNumbers();
    testAMaterialsOcclusionAndUvTransformAreNumbers();
    testASubstitutedNumberIsSaidOnceUntilItIsFiniteAgain();
    testANaNPostNumberIsSavedAsTheDefaultItDraws();
    testAColourAtTheLimitStaysAHalfFloatThroughTheBlur();
    testTheColourVisionFilterIsTheAccessibilityMatrix();
    testTheFinishingTwinGradesAfterTheEncoding();
    testThePostSettingsCarryEverySceneSetting();
    testThePlayersColourVisionModeReachesTheShader();
    testARenderTextureKeepsTheLookAndDropsTheScreensEffects();
    testTheToneOperatorsAreTheirSourcesFormulae();
    testTheFinishingTwinWithNothingAskedIsThePlainComposite();
    testTheFinishingShaderCarriesItsSourcesConstants();

    testThePlacementDecidesWhereTheOverlayIsDrawn();
    testTheWindowRectIsWhereThePictureIsShown();
    testTheWindowPipelineBlendsAsImGuiDoes();
}

TEST_MAIN("test_screenoverlay", 197)

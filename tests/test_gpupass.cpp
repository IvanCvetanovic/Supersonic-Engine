// What the engine's own passes put in an image, read back and held against something
// worked out on the CPU.
//
// Until this suite nothing in the repository looked at a pixel the engine produced:
// test_device reads back an UPLOADED texture, and test_screenoverlay and test_materials
// read the shaders' TEXT. A pass could draw nothing, or the wrong thing, and every
// suite stayed green; tools/verify-frames.sh proves only that a scene renders the same
// twice. This is the first place a wrong picture can fail a test.
//
// THE RULE, and the reason for the shape of every check below: a picture is compared
// with an ORACLE - an analytic depth, the CPU twin of a shader (core/Light2D.hpp), a
// blend worked out by hand - within a tolerance this file states, and NEVER with a
// recorded value. Two GPUs disagree about the last bit of a filtered sample, so a golden
// recorded on one is a fact about that GPU, and the day it fails nobody can say whether
// the engine or the driver moved. A check that fails here is a difference from
// arithmetic, and it says by how much and where.
//
// Two tiers (tests/GpuHarness.hpp, tests/FrameHarness.hpp): the depth check drives ONE
// pass of its own on the device and reads the image back, and the post chain cases drive
// BloomPass on an image of their own, held to its CPU twin (renderer/CompositeMath.hpp);
// the others render a registry through the real renderer and read the composited picture.
//
// Every oracle check has a way to fail built into it. A comparison that passes on a
// picture that is simply blank proves nothing, so each states what its oracle expects
// the pass to ADD (a light's contribution, a shadow's darkening, an HDR value above
// white) and requires that to be visible, before it compares: the arithmetic is held to
// the picture, and the picture is held to showing something.
//
// Working directory: the repository root, as for test_materials - shaders resolve
// against it. Skipped (exit 77) where there is no Vulkan device; SUPERSONIC_REQUIRE_DEVICE
// makes that a failure, SUPERSONIC_REQUIRE_VALIDATION makes a run without the validation
// layers one (tests/DeviceFixture.hpp).

#include "TestHarness.hpp"
#include "DeviceFixture.hpp"
#include "FrameHarness.hpp"
#include "core/AnimationBudget.hpp"
#include "core/ShadowQualityControl.hpp"
#include "core/Activation.hpp"
#include "core/SceneDepthControl.hpp"
#include "renderer/SceneDepth.hpp"
#include "GpuHarness.hpp"
#include "SpirvFixtures.hpp"

#include "core/Components.hpp"
#include "core/Beam.hpp"
#include "core/Decals.hpp"
#include "core/Highlight.hpp"
#include "core/EffectsWorld.hpp"
#include "core/UICanvas.hpp"
#include "core/UISystem.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/ImagePixels.hpp"
#include "core/CursorShape.hpp"
#include "core/Input.hpp"
#include "core/Log.hpp"
#include "core/Light2D.hpp"
#include "core/ModelLoader.hpp"
#include "core/PresentChoice.hpp"
#include "core/Profiler.hpp"
#include "core/RenderSettings.hpp"
#include "core/ScreenOverlay.hpp"
#include "core/SoilBlend.hpp"
#include "core/LightSelection.hpp"
#include "core/SimulationClock.hpp"
#include "core/SurfaceClock.hpp"
#include "renderer/CompositeMath.hpp"
#include "renderer/DebugLabels.hpp"
#include "renderer/FogHeight.hpp"
#include "renderer/MeshRegistry.hpp"
#include "renderer/PointShadowMap.hpp"
#include "renderer/PostPlan.hpp"
#include "renderer/ScreenCapture.hpp"
#include "renderer/ShadowMap.hpp"
#include "renderer/SurfaceSamples.hpp"
#include "renderer/SurfaceShaders.hpp"
#include "renderer/UIImageStore.hpp"
#include "renderer/VulkanBuffer.hpp"
#include "renderer/VulkanImage.hpp"
#include "renderer/VulkanPipeline.hpp"
#include "renderer/VulkanRenderer.hpp"
#include "renderer/VulkanSwapchain.hpp"
#include "platform/InputPolling.hpp"

#include <stb_image.h>
#include <stb_image_write.h>

#include "imgui.h"

#if SUPERSONIC_WINDOW_GLFW
#include <GLFW/glfw3.h>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using namespace Supersonic;
using namespace Supersonic::test;
namespace fs = std::filesystem;

namespace {

// ---- The scene every renderer check draws -----------------------------------------

// The scene target is square and small, and the camera orthographic: sixteen pixels to a
// world unit, so a sprite three units wide is 48 pixels and a pixel centre's world position is
// plain arithmetic (worldAt).
constexpr uint32_t kSize = 64;
constexpr float kOrthoHeight = 4.0f;

CameraComponent sceneCamera() {
    CameraComponent camera;
    camera.projection = CameraComponent::Projection::Orthographic;
    camera.orthoHeight = kOrthoHeight;
    camera.aspect = 1.0f;
    camera.nearPlane = 0.1f;
    camera.farPlane = 100.0f;
    camera.position = glm::vec3(0.0f, 0.0f, 10.0f);
    camera.front = glm::vec3(0.0f, 0.0f, -1.0f);
    camera.up = glm::vec3(0.0f, 1.0f, 0.0f);
    camera.right = glm::vec3(1.0f, 0.0f, 0.0f);
    return camera;
}

// The world xy under the centre of pixel (px, py), row 0 on top: +y world is up the picture.
glm::vec2 worldAt(uint32_t px, uint32_t py) {
    const float u = (static_cast<float>(px) + 0.5f) / static_cast<float>(kSize);
    const float v = (static_cast<float>(py) + 0.5f) / static_cast<float>(kSize);
    return glm::vec2((u - 0.5f) * kOrthoHeight, (0.5f - v) * kOrthoHeight);
}

// A file of this process's own in the temp directory, which the caller removes.
fs::path scratchFile(const std::string& stem, const std::string& extension) {
    return fs::temp_directory_path() /
           ("supersonic-gpupass-" + stem + "-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + extension);
}

// A scene whose numbers are display values (RenderSettings::SceneEncoding): nothing de-encodes
// a colour and the composite only clamps, so what a shader writes is what is read back, and a
// flat background is its authored colour. No sky.
void displayEncodedScene(entt::registry& registry, const glm::vec3& background) {
    RenderSettings settings;
    settings.encoding = RenderSettings::SceneEncoding::DisplayEncoded;
    settings.background = RenderSettings::Background::Color;
    settings.backgroundColor[0] = background.x;
    settings.backgroundColor[1] = background.y;
    settings.backgroundColor[2] = background.z;
    registry.ctx().insert_or_assign<RenderSettings>(RenderSettings(settings));
}

// The same flat background in a linear scene: the HDR chain, with no sky behind the quads.
void linearScene(entt::registry& registry) {
    RenderSettings settings;
    settings.background = RenderSettings::Background::Color;
    settings.backgroundColor[0] = 0.0f;
    settings.backgroundColor[1] = 0.0f;
    settings.backgroundColor[2] = 0.0f;
    registry.ctx().insert_or_assign<RenderSettings>(RenderSettings(settings));
}

// A quad, `size` world units across, centred on `centre`, drawn with `material`.
entt::entity addQuad(entt::registry& registry, const glm::vec2& centre, const glm::vec2& size,
                     const MaterialComponent& material) {
    const entt::entity entity = registry.create();
    TransformComponent& transform = registry.emplace<TransformComponent>(entity);
    transform.position = glm::vec3(centre.x, centre.y, 0.0f);
    transform.scale = glm::vec3(size.x, size.y, 1.0f);
    registry.emplace<MeshComponent>(entity, "Quad", "", 0u, 0u);
    registry.emplace<MaterialComponent>(entity, material);
    registry.emplace<RenderableComponent>(entity);
    return entity;
}

// An unlit quad of one flat colour, which may exceed 1.0: the unlit exit does not clamp it.
MaterialComponent flatColor(const glm::vec3& color) {
    MaterialComponent material;
    material.unlit = true;
    material.albedoColor = glm::vec4(color, 1.0f);
    return material;
}

// The 2D sprite a light reaches (MaterialComponent::Sprite2DLight).
struct LitSprite {
    glm::vec3 tint{1.0f};
    glm::vec3 ambient{1.0f};
    uint8_t mask{1};
    float height{0.0f};
    // The normal map's one texel, as the bytes the file holds (a flat map is 128, 128, 255).
    std::array<uint8_t, 3> normalTexel{128, 128, 255};
    float specularStrength{0.0f};
    float specularPower{50.0f};
    bool shadows{false};
};

// A 1x1 PNG of `texel`: the smallest normal map, which every fragment samples at exactly that value
// whatever the filter and the wrap.
fs::path writeNormalMap(const std::array<uint8_t, 3>& texel) {
    const fs::path path = scratchFile("normal", ".png");
    const uint8_t rgba[4] = {texel[0], texel[1], texel[2], 255};
    std::string error;
    if (!ScreenCapture::WriteRgbaPng(rgba, 1, 1, path.string(), error)) {
        throw std::runtime_error("could not write " + path.string() + ": " + error);
    }
    return path;
}

MaterialComponent spriteMaterial(const LitSprite& sprite, const fs::path& normalMap) {
    MaterialComponent material;
    material.unlit = true;
    material.albedoColor = glm::vec4(sprite.tint, 1.0f);
    if (sprite.normalTexel != std::array<uint8_t, 3>{128, 128, 255}) material.normalTexturePath = normalMap.string();
    MaterialComponent::Sprite2DLight& light = material.sprite2D;
    light.enabled = true;
    light.ambient = sprite.ambient;
    light.lightMask = sprite.mask;
    light.height = sprite.height;
    light.specularStrength = sprite.specularStrength;
    light.specularPower = sprite.specularPower;
    light.lightShadows = sprite.shadows;
    return material;
}

entt::entity addLight(entt::registry& registry, const glm::vec2& at, const Light2DComponent& light) {
    const entt::entity entity = registry.create();
    TransformComponent& transform = registry.emplace<TransformComponent>(entity);
    transform.position = glm::vec3(at.x, at.y, 0.0f);
    registry.emplace<Light2DComponent>(entity, light);
    return entity;
}

// What the shader should have written for `sprite` at world position `world`, in display values
// 0..1: the base (texel x tint x ambient, clamped), plus each light's clamped add - the CPU twin's
// Contribution, or SpecularContribution with a highlight - times what of that light survives its
// shadow strips when the sprite takes them. The gather is the renderer's own (GatherLights2D and
// GatherShadows2D), so what the twin is shown is what the shader is.
struct Oracle {
    std::vector<GpuLight2D> lights;
    std::vector<glm::uvec2> ranges;
    std::vector<GpuShadow2D> strips;
    const Light2DShadowMask* mask{nullptr};

    explicit Oracle(entt::registry& registry) {
        std::vector<entt::entity> entities;
        Light2D::GatherLights2D(registry, lights, kMaxLights2D, nullptr, &entities);
        Light2D::GatherShadows2D(registry, entities, ranges, strips, kMaxShadows2D);
        mask = registry.ctx().find<Light2DShadowMask>();
    }

    glm::vec3 Base(const LitSprite& sprite) const { return glm::clamp(sprite.tint * sprite.ambient, 0.0f, 1.0f); }

    // The sum of the lights' adds alone, before the base and the final clamp.
    glm::vec3 Lit(const LitSprite& sprite, const glm::mat4& model, const glm::vec2& world) const {
        const glm::vec3 encoded = glm::vec3(sprite.normalTexel[0], sprite.normalTexel[1], sprite.normalTexel[2]) / 255.0f;
        const glm::vec3 normal = Light2D::WorldNormal(encoded, false, model);
        const glm::vec3 surface(world.x, world.y, sprite.height);
        Light2D::Highlight highlight;
        highlight.gloss = glm::vec3(1.0f) * sprite.specularStrength;   // the default gloss map is white, the albedo's alpha 1
        highlight.power = sprite.specularPower;
        highlight.eyeMirrorY = 0.0f;                                    // no Light2DEye in the registry: the header's zeros
        highlight.eyeHeight = 0.0f;

        glm::vec3 lit(0.0f);
        for (size_t i = 0; i < lights.size(); ++i) {
            glm::vec3 add = sprite.specularStrength > 0.0f
                                ? Light2D::SpecularContribution(lights[i], sprite.mask, surface, normal, sprite.tint, highlight)
                                : Light2D::Contribution(lights[i], sprite.mask, surface, normal, sprite.tint);
            // The shader takes the strips only with the sprite's switch and a frame that has any.
            if (sprite.shadows && !strips.empty()) {
                add *= Light2D::ShadowKeep(strips, ranges[i], mask != nullptr ? mask->alpha.data() : nullptr,
                                           mask != nullptr ? mask->width : 0u, mask != nullptr ? mask->height : 0u,
                                           world);
            }
            lit += add;
        }
        return lit;
    }

    glm::vec3 Expected(const LitSprite& sprite, const glm::mat4& model, const glm::vec2& world) const {
        return glm::clamp(Base(sprite) + Lit(sprite, model, world), 0.0f, 1.0f);
    }
};

// The nine pixels every lit-sprite check samples: a three by three grid well inside a sprite three
// units wide centred on the origin (its pixels run 8 to 56).
const std::array<glm::uvec2, 9> kNinePoints = {{{14, 14}, {32, 14}, {50, 14}, {14, 32}, {32, 32},
                                                {50, 32}, {14, 50}, {32, 50}, {50, 50}}};

// Whether a byte is within `tolerance` counts of the value an oracle gives in 0..1.
bool nearByte(uint8_t actual, float expected, float tolerance) {
    return std::fabs(static_cast<float>(actual) - expected * 255.0f) <= tolerance;
}

std::string describePixel(const Image8& image, uint32_t x, uint32_t y) {
    return "(" + std::to_string(image.At(x, y, 0)) + "," + std::to_string(image.At(x, y, 1)) + "," +
           std::to_string(image.At(x, y, 2)) + ")";
}

std::string describeColor(const glm::vec3& c) {
    return "(" + std::to_string(c.x * 255.0f) + "," + std::to_string(c.y * 255.0f) + "," + std::to_string(c.z * 255.0f) + ")";
}

// The largest difference, in 8-bit counts, between the picture and the oracle over the nine points and three
// channels. Printed by every comparison so that a person comparing two GPUs sees how much margin a pass had against
// its tolerance, and used to show that a wrong oracle is seen.
float worstDeviation(const Image8& picture, const Oracle& oracle, const LitSprite& sprite, const glm::mat4& model) {
    float worst = 0.0f;
    for (const glm::uvec2& point : kNinePoints) {
        const glm::vec3 expected = oracle.Expected(sprite, model, worldAt(point.x, point.y));
        for (uint32_t c = 0; c < 3; ++c) {
            worst = std::max(worst, std::fabs(static_cast<float>(picture.At(point.x, point.y, c)) -
                                              expected[static_cast<int>(c)] * 255.0f));
        }
    }
    return worst;
}

// Compares the nine points of a rendered picture with the oracle. Returns how many of the nine had a
// visible light term (the oracle's lit part above `visible` counts), for the caller to require.
int compareNinePoints(const char* what, const Image8& picture, const Oracle& oracle, const LitSprite& sprite,
                      const glm::mat4& model, float tolerance, float visible = 8.0f / 255.0f) {
    std::printf("  %s: worst deviation from the CPU twin %.2f/255 over nine points (tolerance %.1f)\n", what,
                worstDeviation(picture, oracle, sprite, model), tolerance);
    int withLight = 0;
    for (const glm::uvec2& point : kNinePoints) {
        const glm::vec2 world = worldAt(point.x, point.y);
        const glm::vec3 expected = oracle.Expected(sprite, model, world);
        const glm::vec3 lit = oracle.Lit(sprite, model, world);
        if (std::max({lit.x, lit.y, lit.z}) > visible) ++withLight;
        for (uint32_t c = 0; c < 3; ++c) {
            CHECK_MSG(nearByte(picture.At(point.x, point.y, c), expected[static_cast<int>(c)], tolerance),
                      std::string(what) + ": pixel (" + std::to_string(point.x) + "," + std::to_string(point.y) +
                          ") channel " + std::to_string(c) + " is " + describePixel(picture, point.x, point.y) +
                          ", the CPU twin gives " + describeColor(expected) + " (world " +
                          std::to_string(world.x) + "," + std::to_string(world.y) + ")");
        }
    }
    return withLight;
}

glm::mat4 modelOf(entt::registry& registry, entt::entity entity) {
    return registry.get<TransformComponent>(entity).getModelMatrix();
}

// ---- The helpers themselves (CPU, and a clear) --------------------------------------

void testTheImageDiffCanSeeADifference() {
    // A harness that cannot report a difference passes everything, so the diff is checked first,
    // against images built here: equal, one byte apart, a larger step, a step within the tolerance,
    // and a shape that does not match.
    Image8 a{8, 6, 4, std::vector<uint8_t>(8 * 6 * 4, 100)};
    Image8 b = a;

    const ImageDiff same = DiffImages(a, b);
    CHECK_MSG(same.Identical() && same.differing == 0 && same.maxDelta == 0.0, "equal images differ nowhere");

    b.data[(static_cast<size_t>(4) * 8 + 5) * 4 + 2] += 1;   // pixel (5, 4), blue, one byte
    const ImageDiff one = DiffImages(a, b);
    CHECK_EQ(one.differing, uint64_t{1});
    CHECK_MSG(one.x0 == 5 && one.y0 == 4 && one.x1 == 5 && one.y1 == 4,
              "a one-byte change is one pixel, and its box is that pixel: " + one.Describe());
    CHECK_NEAR(static_cast<float>(one.maxDelta), 1.0f);

    b.data[(static_cast<size_t>(1) * 8 + 2) * 4 + 0] += 37;  // pixel (2, 1), red, a larger step
    const ImageDiff two = DiffImages(a, b);
    CHECK_EQ(two.differing, uint64_t{2});
    CHECK_NEAR(static_cast<float>(two.maxDelta), 37.0f);
    CHECK_MSG(two.x0 == 2 && two.y0 == 1 && two.x1 == 5 && two.y1 == 4, "the box holds both: " + two.Describe());

    const ImageDiff tolerant = DiffImages(a, b, 1.0);
    CHECK_MSG(tolerant.differing == 1 && tolerant.x0 == 2 && tolerant.y0 == 1,
              "within a tolerance of one the single byte is ignored and the step is not: " + tolerant.Describe());

    Image8 other{8, 7, 4, std::vector<uint8_t>(8 * 7 * 4, 100)};
    CHECK_MSG(!DiffImages(a, other).sameShape, "images of different sizes do not compare");

    // CountIf and RegionMean, on the same picture.
    CHECK_EQ(CountIf(a, [&](uint32_t x, uint32_t) { return x < 3; }), uint64_t{3 * 6});
    CHECK_NEAR(static_cast<float>(RegionMean(b, 5, 4, 6, 5, 2)), 101.0f);
    CHECK_NEAR(static_cast<float>(RegionMean(a, 0, 0, 8, 6, 0)), 100.0f);
}

void testTheImageDiffSeesNotANumberAndInfinity() {
    // NaN is how an HDR pass classically goes wrong (a divide of zero by zero in a tone map or a blur's
    // weights), and a float image is a supported instantiation of the diff. With plain arithmetic a NaN
    // delta fails every comparison, so it is neither "larger than the tolerance" nor larger than the running
    // maximum: an image of nothing but NaN diffed as identical to zeros. A NaN is never equal to anything,
    // itself included; an infinity equals only the same infinity; and a difference that is not a number or
    // not finite is an INFINITE difference, whatever the tolerance.
    constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();
    const ImageF zeros{4, 3, 4, std::vector<float>(4 * 3 * 4, 0.0f)};
    const auto pixelIndex = [](uint32_t x, uint32_t y, uint32_t c) { return (static_cast<size_t>(y) * 4 + x) * 4 + c; };

    ImageF oneNan = zeros;
    oneNan.data[pixelIndex(3, 2, 2)] = kNan;
    const ImageDiff single = DiffImages(zeros, oneNan);
    CHECK_MSG(!single.Identical() && single.differing == 1 && single.x0 == 3 && single.y0 == 2 && single.x1 == 3 &&
                  single.y1 == 2,
              "one NaN channel is one differing pixel, and its box is that pixel: " + single.Describe());
    CHECK_MSG(std::isinf(single.maxDelta), "and the largest difference is infinite, not NaN and not zero: " +
                                               std::to_string(single.maxDelta));
    CHECK_MSG(DiffImages(zeros, oneNan, 1.0e30).differing == 1, "no tolerance excuses a NaN");
    CHECK_MSG(DiffImages(oneNan, zeros).differing == 1, "and it does not matter which side holds it");

    ImageF allNan = zeros;
    std::fill(allNan.data.begin(), allNan.data.end(), kNan);
    const ImageDiff everything = DiffImages(zeros, allNan);
    CHECK_MSG(everything.differing == zeros.PixelCount() && !everything.Identical(),
              "an image of nothing but NaN is not the image of zeros: " + everything.Describe());
    CHECK_MSG(DiffImages(allNan, allNan).differing == zeros.PixelCount(),
              "a NaN is not equal to itself either, so a NaN picture cannot pass by being compared with a copy of "
              "itself");

    // The route a NaN really takes into a float image: a half the GPU wrote.
    std::vector<uint8_t> halves(4 * 3 * 4 * 2, 0);
    halves[(pixelIndex(1, 1, 0)) * 2 + 1] = 0x7E;   // the half 0x7E00, a quiet NaN
    const ImageDiff decoded = DiffImages(zeros, ToFloat16x4(halves, 4, 3));
    CHECK_MSG(decoded.differing == 1 && decoded.x0 == 1 && decoded.y0 == 1,
              "a half-float NaN decoded by the HDR reader is seen: " + decoded.Describe());

    ImageF oneInf = zeros;
    oneInf.data[pixelIndex(0, 0, 0)] = kInf;
    CHECK_MSG(DiffImages(zeros, oneInf).differing == 1 && std::isinf(DiffImages(zeros, oneInf).maxDelta),
              "an infinity against a finite value is a difference");
    CHECK_MSG(DiffImages(oneInf, oneInf).Identical(), "the same infinity in the same place is not");
    ImageF negativeInf = zeros;
    negativeInf.data[pixelIndex(0, 0, 0)] = -kInf;
    CHECK_MSG(DiffImages(oneInf, negativeInf).differing == 1, "and opposite infinities are");
    CHECK_MSG(DiffImages(zeros, oneInf, 1.0e30).differing == 1, "no finite tolerance excuses an infinity");

    // The finite behaviour is as it was.
    ImageF nearly = zeros;
    nearly.data[pixelIndex(2, 1, 1)] = 0.25f;
    CHECK_MSG(DiffImages(zeros, nearly, 0.5).Identical() && DiffImages(zeros, nearly).differing == 1,
              "a finite step is still judged against the tolerance");
}

void testHalfFloatsDecodeExactly() {
    // The HDR reader has no other check than this: a half is sign, five exponent bits and ten of
    // mantissa, and the values the engine writes (1, 3, an emissive 3.0, a halved 0.5) are
    // representable exactly.
    CHECK_NEAR(HalfToFloat(0x3C00), 1.0f);
    CHECK_NEAR(HalfToFloat(0x4200), 3.0f);
    CHECK_NEAR(HalfToFloat(0x3800), 0.5f);
    CHECK_NEAR(HalfToFloat(0xC000), -2.0f);
    CHECK_NEAR(HalfToFloat(0x0000), 0.0f);
    CHECK_NEAR(HalfToFloat(0x0001), 5.9604645e-8f);             // the smallest subnormal, 2^-24
    CHECK_NEAR(HalfToFloat(0x7BFF), 65504.0f);                  // the largest finite half
    CHECK_MSG(std::isinf(HalfToFloat(0x7C00)), "an exponent of all ones with no mantissa is infinity");
    CHECK_MSG(std::isnan(HalfToFloat(0x7E00)), "and with a mantissa is not a number");
}

void testAnR8ImageReadsBackWhatWasCleared(DeviceFixture& f) {
    // No engine pass writes an R8 image yet (the signed-distance and mask passes that will do), so the
    // reader is checked against a clear, which is exact in UNORM: 0.2 is 51, 0.6 is 153, 1.0 is 255.
    // Two values, so a reader that returned one constant would fail one of them.
    constexpr uint32_t kW = 8;
    constexpr uint32_t kH = 4;
    // eSampled as well, though nothing samples it: VulkanImage always makes a view, and a view of an image whose
    // usage is the transfer pair alone is invalid (VUID-VkImageViewCreateInfo-image-04441) - which only the
    // validation layers say, and which the Release tree, with them off, passed over.
    VulkanImage image(*f.device, kW, kH, vk::Format::eR8Unorm,
                      vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst |
                          vk::ImageUsageFlagBits::eTransferSrc,
                      vk::ImageAspectFlagBits::eColor);

    const auto clearTo = [&](float value, vk::ImageLayout from) {
        OneShot(f, [&](vk::CommandBuffer cmd) {
            vk::ImageMemoryBarrier toClear{};
            toClear.oldLayout = from;
            toClear.newLayout = vk::ImageLayout::eTransferDstOptimal;
            toClear.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toClear.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toClear.image = image.GetImage();
            toClear.subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
            toClear.srcAccessMask = vk::AccessFlags{};
            toClear.dstAccessMask = vk::AccessFlagBits::eTransferWrite;
            cmd.pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eTransfer, {}, {}, {},
                                toClear);
            const vk::ClearColorValue color{std::array<float, 4>{value, 0.0f, 0.0f, 0.0f}};
            const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
            cmd.clearColorImage(image.GetImage(), vk::ImageLayout::eTransferDstOptimal, color, range);
        });
    };

    clearTo(0.2f, vk::ImageLayout::eUndefined);
    {
        const Image8 read = ToR8(ReadImage(f, image.GetImage(), vk::Format::eR8Unorm, kW, kH,
                                           vk::ImageLayout::eTransferDstOptimal), kW, kH);
        CHECK_EQ(read.PixelCount(), size_t{kW * kH});
        CHECK_EQ(CountIf(read, [&](uint32_t x, uint32_t y) { return read.At(x, y) == 51; }), uint64_t{kW * kH});
    }
    // The read left it where it found it, so it can be cleared again from there.
    clearTo(0.6f, vk::ImageLayout::eTransferDstOptimal);
    {
        const Image8 read = ToR8(ReadImage(f, image.GetImage(), vk::Format::eR8Unorm, kW, kH,
                                           vk::ImageLayout::eTransferDstOptimal), kW, kH);
        CHECK_EQ(CountIf(read, [&](uint32_t x, uint32_t y) { return read.At(x, y) == 153; }), uint64_t{kW * kH});
    }
}

// ---- A depth pass of the test's own ------------------------------------------------

void testDepthReadsBackTheAnalyticDepth(DeviceFixture& f) {
    // A depth-only draw through the engine's own shadow shaders and push block, into a D32 image of
    // the test's, read back and compared with the depth worked out by hand. Perspective, zero-to-one,
    // for a point Z in front of the eye:   depth = far (Z - near) / ((far - near) Z).
    constexpr uint32_t kDepthSize = 64;
    const vk::PhysicalDevice physical = f.device->GetPhysicalDevice();
    const vk::FormatFeatureFlags needed =
        vk::FormatFeatureFlagBits::eDepthStencilAttachment | vk::FormatFeatureFlagBits::eTransferSrc;
    const bool supported =
        (physical.getFormatProperties(vk::Format::eD32Sfloat).optimalTilingFeatures & needed) == needed;
    CHECK_MSG(supported, "D32Sfloat is usable as a depth attachment and a copy source on this device");
    if (!supported) return;

    vk::Device device = f.device->GetDevice();
    VulkanImage depth(*f.device, kDepthSize, kDepthSize, vk::Format::eD32Sfloat,
                      vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eTransferSrc,
                      vk::ImageAspectFlagBits::eDepth);

    vk::AttachmentDescription attachment{};
    attachment.format = vk::Format::eD32Sfloat;
    attachment.samples = vk::SampleCountFlagBits::e1;
    attachment.loadOp = vk::AttachmentLoadOp::eClear;
    attachment.storeOp = vk::AttachmentStoreOp::eStore;
    attachment.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
    attachment.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
    attachment.initialLayout = vk::ImageLayout::eUndefined;
    attachment.finalLayout = vk::ImageLayout::eDepthStencilAttachmentOptimal;
    vk::AttachmentReference reference{0, vk::ImageLayout::eDepthStencilAttachmentOptimal};
    vk::SubpassDescription subpass{};
    subpass.pipelineBindPoint = vk::PipelineBindPoint::eGraphics;
    subpass.pDepthStencilAttachment = &reference;
    vk::RenderPassCreateInfo passInfo{};
    passInfo.attachmentCount = 1;
    passInfo.pAttachments = &attachment;
    passInfo.subpassCount = 1;
    passInfo.pSubpasses = &subpass;
    const vk::RenderPass pass = device.createRenderPass(passInfo);

    const vk::ImageView view = depth.GetImageView();
    vk::FramebufferCreateInfo framebufferInfo{};
    framebufferInfo.renderPass = pass;
    framebufferInfo.attachmentCount = 1;
    framebufferInfo.pAttachments = &view;
    framebufferInfo.width = kDepthSize;
    framebufferInfo.height = kDepthSize;
    framebufferInfo.layers = 1;
    const vk::Framebuffer framebuffer = device.createFramebuffer(framebufferInfo);

    // The shadow pass's pipeline, as the renderer builds it (VulkanRenderer.cpp) but without the depth
    // bias, so the value written is the geometry's and not the geometry's plus an offset.
    VulkanPipeline::Options options{};
    options.compactSceneSet = f.device->UsesCompactSceneSet();
    options.colorAttachmentCount = 0;
    options.depthBias = false;
    options.cullMode = vk::CullModeFlagBits::eNone;
    options.pushConstantSize = static_cast<uint32_t>(sizeof(ShadowPushConstantData));
    options.pushConstantStages = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
    VulkanPipeline pipeline(device, pass, "assets/shaders/shadow_vert.spv", "assets/shaders/shadow_frag.spv", options);

    // shadow.vert names the joint palette (scene set, binding 2) whether or not a draw skins, and a
    // descriptor a shader names has to be valid: one set from the pipeline's own layout, with that one
    // binding written. The rest are not statically used, so they are not.
    std::vector<vk::DescriptorPoolSize> sizes = {{vk::DescriptorType::eUniformBuffer, 8},
                                                  {vk::DescriptorType::eCombinedImageSampler, 32},
                                                  {vk::DescriptorType::eStorageBuffer, 16},
                                                  {vk::DescriptorType::eSampledImage, VulkanPipeline::kSampledImagesPerSceneSet}};
    vk::DescriptorPoolCreateInfo poolInfo{};
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = static_cast<uint32_t>(sizes.size());
    poolInfo.pPoolSizes = sizes.data();
    const vk::DescriptorPool descriptorPool = device.createDescriptorPool(poolInfo);
    const vk::DescriptorSetLayout setLayout = pipeline.GetSceneSetLayout();
    vk::DescriptorSetAllocateInfo allocate{};
    allocate.descriptorPool = descriptorPool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &setLayout;
    const vk::DescriptorSet set = device.allocateDescriptorSets(allocate)[0];
    VulkanBuffer palette(f.device->GetAllocator(), 256, vk::BufferUsageFlagBits::eStorageBuffer, VMA_MEMORY_USAGE_CPU_TO_GPU);
    const std::vector<uint8_t> zeros(256, 0);
    palette.UploadData(zeros.data(), zeros.size());
    const vk::DescriptorBufferInfo bufferInfo{palette.GetBuffer(), 0, VK_WHOLE_SIZE};
    vk::WriteDescriptorSet write{};
    write.dstSet = set;
    write.dstBinding = 2;
    write.descriptorCount = 1;
    write.descriptorType = vk::DescriptorType::eStorageBuffer;
    write.pBufferInfo = &bufferInfo;
    device.updateDescriptorSets(write, {});

    // Two quads facing the eye, a small one near and a large one behind it, both centred on the axis.
    MeshRegistry meshes(*f.device, f.pool);
    MeshData quad;
    CHECK(ModelLoader::GenerateQuad(1.0f, 1.0f, quad));
    const uint32_t quadId = meshes.Upload("gpupass:depth-quad", quad);
    const GpuMesh* mesh = meshes.Get(quadId);
    CHECK_MSG(mesh != nullptr && mesh->vertexBuffer != nullptr && mesh->indexBuffer != nullptr, "the quad uploads");
    if (mesh == nullptr) { device.waitIdle(); return; }

    CameraComponent eye;
    eye.projection = CameraComponent::Projection::Perspective;
    eye.fov = 90.0f;
    eye.aspect = 1.0f;
    eye.nearPlane = 0.1f;
    eye.farPlane = 10.0f;
    eye.position = glm::vec3(0.0f);
    eye.front = glm::vec3(0.0f, 0.0f, -1.0f);
    eye.up = glm::vec3(0.0f, 1.0f, 0.0f);
    const glm::mat4 viewProj = eye.getProjectionMatrix() * eye.getViewMatrix();

    struct Draw { float distance; float size; };
    const Draw nearQuad{2.0f, 1.0f};   // covers ndc +-0.25: pixels 24..40
    const Draw farQuad{4.0f, 4.0f};    // covers ndc +-0.50: pixels 16..48

    const auto analytic = [&](float z) {
        return static_cast<double>(eye.farPlane) * (z - eye.nearPlane) /
               (static_cast<double>(eye.farPlane - eye.nearPlane) * z);
    };

    const auto render = [&](const std::vector<Draw>& draws) {
        OneShot(f, [&](vk::CommandBuffer cmd) {
            vk::ClearValue clear = vk::ClearDepthStencilValue{1.0f, 0};
            vk::RenderPassBeginInfo begin{};
            begin.renderPass = pass;
            begin.framebuffer = framebuffer;
            begin.renderArea = vk::Rect2D{{0, 0}, {kDepthSize, kDepthSize}};
            begin.clearValueCount = 1;
            begin.pClearValues = &clear;
            cmd.beginRenderPass(begin, vk::SubpassContents::eInline);
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.GetPipeline());
            const vk::Viewport viewport{0.0f, 0.0f, static_cast<float>(kDepthSize), static_cast<float>(kDepthSize), 0.0f, 1.0f};
            const vk::Rect2D scissor{{0, 0}, {kDepthSize, kDepthSize}};
            cmd.setViewport(0, viewport);
            cmd.setScissor(0, scissor);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.GetLayout(), 0, set, {});
            const vk::DeviceSize offset = 0;
            const vk::Buffer vertexBuffer = mesh->vertexBuffer->GetBuffer();
            cmd.bindVertexBuffers(0, vertexBuffer, offset);
            cmd.bindIndexBuffer(mesh->indexBuffer->GetBuffer(), 0, vk::IndexType::eUint32);
            for (const Draw& draw : draws) {
                ShadowPushConstantData push{};
                push.viewProjModel = viewProj *
                                     glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -draw.distance)) *
                                     glm::scale(glm::mat4(1.0f), glm::vec3(draw.size, draw.size, 1.0f));
                cmd.pushConstants(pipeline.GetLayout(), vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
                                  0, static_cast<uint32_t>(sizeof(ShadowPushConstantData)), &push);
                cmd.drawIndexed(mesh->indexCount, 1, 0, 0, 0);
            }
            cmd.endRenderPass();
        });
        return ToDepth32(ReadImage(f, depth.GetImage(), vk::Format::eD32Sfloat, kDepthSize, kDepthSize,
                                   vk::ImageLayout::eDepthStencilAttachmentOptimal, vk::ImageAspectFlagBits::eDepth),
                         kDepthSize, kDepthSize);
    };

    constexpr float kTolerance = 1.0e-5f;
    // The near quad drawn first and the far one behind it: the far one must not overwrite it. Then the
    // other way round: the nearer depth wins whichever order they come in.
    const std::vector<std::vector<Draw>> orders = {{nearQuad, farQuad}, {farQuad, nearQuad}};
    for (size_t order = 0; order < orders.size(); ++order) {
        const ImageF image = render(orders[order]);
        const std::string which = order == 0 ? "near drawn first" : "far drawn first";
        CHECK_NEAR(image.At(32, 32), static_cast<float>(analytic(nearQuad.distance)));   // under both: the nearer
        CHECK_MSG(std::fabs(image.At(32, 32) - analytic(nearQuad.distance)) <= kTolerance,
                  which + ": the centre holds the near quad's depth " + std::to_string(analytic(nearQuad.distance)) +
                      ", read " + std::to_string(image.At(32, 32)));
        CHECK_MSG(std::fabs(image.At(20, 32) - analytic(farQuad.distance)) <= kTolerance,
                  which + ": left of the near quad only the far one covers, " +
                      std::to_string(analytic(farQuad.distance)) + ", read " + std::to_string(image.At(20, 32)));
        CHECK_MSG(std::fabs(image.At(44, 32) - analytic(farQuad.distance)) <= kTolerance,
                  which + ": and to the right of it, read " + std::to_string(image.At(44, 32)));
        CHECK_MSG(image.At(4, 4) == 1.0f, which + ": outside both is the clear value, read " + std::to_string(image.At(4, 4)));
        // The oracle must tell the two depths apart, or the order checks above are the same check.
        CHECK_MSG(analytic(farQuad.distance) - analytic(nearQuad.distance) > 0.01, "the two depths differ visibly");
    }

    device.waitIdle();
    device.destroyDescriptorPool(descriptorPool);
    device.destroyFramebuffer(framebuffer);
    device.destroyRenderPass(pass);
}

// ---- What a depth sampler reads: the shadow maps' ----------------------------------

// The shadow maps are read inside the light loop, where the control flow differs from pixel to pixel, so the derivatives a texture() read takes there are
// undefined. A map has one mip level and the same filter both ways, so anisotropy is the only way a derivative could reach the value read: a depth sampler
// therefore takes none (VulkanImage::makeSampler). The scene shader reads the maps at level 0 besides (test_materials holds that); this case is about the
// sampler, whoever reads through it.
//
// A 64 x 64 depth picture, 0.25 in columns 3 and 4 of every eight and 0.75 elsewhere, is drawn into 8 x 64 with the screen overlay's shaders (an implicit-LOD
// texture() in uniform control flow): eight texels a pixel across, one down. A read with no anisotropy lands on columns 8i+3 and 8i+4 at every pixel centre,
// 0.25 exactly (64). An anisotropic one averages along the long side of the footprint and reads far more. A sampler the test makes itself, with anisotropy on,
// must show that difference on this device first, or the case says it could not look.
//
// The samplers held to 64 are the shadow maps' own (ShadowMap, which makes the sun's cascades and the spot lamps' array, and PointShadowMap, the point lamps'
// cubes) and the one VulkanImage makes, with either filter, for every depth format this device can sample.
void testADepthSamplerTakesNoAnisotropy(DeviceFixture& f) {
    if (!f.device->SupportsAnisotropy()) {
        ::test::notChecked("this device has no anisotropic filtering, so no depth sampler here could have had it");
        return;
    }
    const vk::PhysicalDevice physical = f.device->GetPhysicalDevice();
    const auto has = [&](vk::Format format, vk::FormatFeatureFlags features) {
        return (physical.getFormatProperties(format).optimalTilingFeatures & features) == features;
    };
    constexpr auto kSampled = vk::FormatFeatureFlagBits::eSampledImage;
    constexpr auto kLinear = vk::FormatFeatureFlagBits::eSampledImageFilterLinear;
    if (!has(vk::Format::eD32Sfloat, kSampled | vk::FormatFeatureFlagBits::eDepthStencilAttachment)) {
        ::test::notChecked("D32Sfloat cannot be both a depth attachment and sampled here, so the picture cannot be made");
        return;
    }

    constexpr uint32_t kIn = 64, kOutW = 8, kOutH = 64;
    constexpr int kAlone = 64;      // 0.25 alone, as UNORM8
    constexpr int kSeen = 80;       // and at least this much of the 0.75 around it means the read averaged
    std::vector<float> depthTexels(kIn * kIn);
    std::vector<uint8_t> greyTexels(kIn * kIn);
    for (uint32_t y = 0; y < kIn; ++y) {
        for (uint32_t x = 0; x < kIn; ++x) {
            const bool low = x % 8 == 3 || x % 8 == 4;
            depthTexels[y * kIn + x] = low ? 0.25f : 0.75f;
            greyTexels[y * kIn + x] = low ? 64 : 191;
        }
    }

    vk::Device device = f.device->GetDevice();
    const auto fill = [&](VulkanImage& image, vk::ImageAspectFlags aspect, const void* texels, size_t bytes, vk::ImageLayout readAs) {
        VulkanBuffer staging(f.device->GetAllocator(), bytes, vk::BufferUsageFlagBits::eTransferSrc, VMA_MEMORY_USAGE_CPU_TO_GPU);
        staging.UploadData(texels, bytes);
        OneShot(f, [&](vk::CommandBuffer cmd) {
            vk::ImageMemoryBarrier b{};
            b.image = image.GetImage();
            b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.subresourceRange = vk::ImageSubresourceRange{aspect, 0, 1, 0, 1};
            b.oldLayout = vk::ImageLayout::eUndefined;
            b.newLayout = vk::ImageLayout::eTransferDstOptimal;
            b.dstAccessMask = vk::AccessFlagBits::eTransferWrite;
            cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe, vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, b);
            vk::BufferImageCopy copy{};
            copy.imageSubresource = vk::ImageSubresourceLayers{aspect, 0, 0, 1};
            copy.imageExtent = vk::Extent3D{kIn, kIn, 1};
            cmd.copyBufferToImage(staging.GetBuffer(), image.GetImage(), vk::ImageLayout::eTransferDstOptimal, copy);
            b.oldLayout = vk::ImageLayout::eTransferDstOptimal;
            b.newLayout = readAs;
            b.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
            b.dstAccessMask = vk::AccessFlagBits::eShaderRead;
            cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eFragmentShader, {}, {}, {}, b);
        });
    };
    constexpr auto kDepthReadAs = vk::ImageLayout::eDepthStencilReadOnlyOptimal;   // the layout the shadow maps are read in
    VulkanImage depthPicture(*f.device, kIn, kIn, vk::Format::eD32Sfloat,
                             vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst |
                                 vk::ImageUsageFlagBits::eDepthStencilAttachment,
                             vk::ImageAspectFlagBits::eDepth);
    fill(depthPicture, vk::ImageAspectFlagBits::eDepth, depthTexels.data(), depthTexels.size() * sizeof(float), kDepthReadAs);
    VulkanImage greyPicture(*f.device, kIn, kIn, vk::Format::eR8Unorm,
                            vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst);
    fill(greyPicture, vk::ImageAspectFlagBits::eColor, greyTexels.data(), greyTexels.size(), vk::ImageLayout::eShaderReadOnlyOptimal);

    VulkanImage target(*f.device, kOutW, kOutH, vk::Format::eR8G8B8A8Unorm,
                       vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc);
    vk::AttachmentDescription attachment{};
    attachment.format = vk::Format::eR8G8B8A8Unorm;
    attachment.samples = vk::SampleCountFlagBits::e1;
    attachment.loadOp = vk::AttachmentLoadOp::eClear;
    attachment.storeOp = vk::AttachmentStoreOp::eStore;
    attachment.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
    attachment.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
    attachment.initialLayout = vk::ImageLayout::eUndefined;
    attachment.finalLayout = vk::ImageLayout::eColorAttachmentOptimal;
    vk::AttachmentReference reference{0, vk::ImageLayout::eColorAttachmentOptimal};
    vk::SubpassDescription subpass{};
    subpass.pipelineBindPoint = vk::PipelineBindPoint::eGraphics;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &reference;
    vk::RenderPassCreateInfo passInfo{};
    passInfo.attachmentCount = 1;
    passInfo.pAttachments = &attachment;
    passInfo.subpassCount = 1;
    passInfo.pSubpasses = &subpass;
    const vk::RenderPass pass = device.createRenderPass(passInfo);
    const vk::ImageView targetView = target.GetImageView();
    vk::FramebufferCreateInfo framebufferInfo{};
    framebufferInfo.renderPass = pass;
    framebufferInfo.attachmentCount = 1;
    framebufferInfo.pAttachments = &targetView;
    framebufferInfo.width = kOutW;
    framebufferInfo.height = kOutH;
    framebufferInfo.layers = 1;
    const vk::Framebuffer framebuffer = device.createFramebuffer(framebufferInfo);

    {
        VulkanPipeline pipeline(device, pass, "assets/shaders/screen_overlay_vert.spv", "assets/shaders/screen_overlay_frag.spv",
                                ScreenOverlayPipelineOptions(nullptr, f.device->UsesCompactSceneSet()));
        const vk::DescriptorPoolSize size{vk::DescriptorType::eCombinedImageSampler, 16};
        vk::DescriptorPoolCreateInfo poolInfo{};
        poolInfo.maxSets = 1;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = &size;
        const vk::DescriptorPool pool = device.createDescriptorPool(poolInfo);
        const vk::DescriptorSetLayout setLayout = pipeline.GetMaterialSetLayout();
        vk::DescriptorSetAllocateInfo allocate{};
        allocate.descriptorPool = pool;
        allocate.descriptorSetCount = 1;
        allocate.pSetLayouts = &setLayout;
        const vk::DescriptorSet set = device.allocateDescriptorSets(allocate)[0];

        // The smallest and the largest value of the picture drawn through `sampler`. OneShot waits for the queue, so the one set is rewritten between draws.
        struct Read {
            int low{255};
            int high{0};
        };
        const auto read = [&](vk::Sampler sampler, const VulkanImage& picture, vk::ImageLayout readAs) {
            const vk::DescriptorImageInfo info{sampler, picture.GetImageView(), readAs};
            vk::WriteDescriptorSet write{};
            write.dstSet = set;
            write.dstBinding = 0;
            write.descriptorCount = 1;
            write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
            write.pImageInfo = &info;
            device.updateDescriptorSets(write, {});
            OneShot(f, [&](vk::CommandBuffer cmd) {
                const vk::ClearValue clear = vk::ClearColorValue{std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}};
                vk::RenderPassBeginInfo begin{};
                begin.renderPass = pass;
                begin.framebuffer = framebuffer;
                begin.renderArea = vk::Rect2D{{0, 0}, {kOutW, kOutH}};
                begin.clearValueCount = 1;
                begin.pClearValues = &clear;
                cmd.beginRenderPass(begin, vk::SubpassContents::eInline);
                cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.GetPipeline());
                cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(kOutW), static_cast<float>(kOutH), 0.0f, 1.0f});
                cmd.setScissor(0, vk::Rect2D{{0, 0}, {kOutW, kOutH}});
                cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.GetLayout(), 1, set, {});
                const ScreenOverlayPushConstants push{};   // the whole target, the whole picture, white
                cmd.pushConstants(pipeline.GetLayout(), vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, 0,
                                  static_cast<uint32_t>(sizeof(push)), &push);
                cmd.draw(6, 1, 0, 0);
                cmd.endRenderPass();
            });
            const Image8 pixels = ToRgba8(ReadImage(f, target.GetImage(), vk::Format::eR8G8B8A8Unorm, kOutW, kOutH,
                                                    vk::ImageLayout::eColorAttachmentOptimal),
                                          kOutW, kOutH);
            Read result;
            for (uint32_t y = 0; y < kOutH; ++y) {
                for (uint32_t x = 0; x < kOutW; ++x) {
                    result.low = std::min(result.low, static_cast<int>(pixels.At(x, y, 0)));
                    result.high = std::max(result.high, static_cast<int>(pixels.At(x, y, 0)));
                }
            }
            return result;
        };
        const auto span = [](const Read& r) { return std::to_string(r.low) + ".." + std::to_string(r.high); };
        const auto alone = [](const Read& r) { return r.low >= kAlone - 2 && r.high <= kAlone + 2; };

        // The sensor: a sampler of the test's own, the engine's in its filter, wrap and mip mode, with its anisotropy chosen here. Off, it reads 0.25 alone (or the picture and the
        // target are not what the case says); on, it must read the average, or this device shows nothing this case could see.
        const auto sensor = [&](vk::Filter filter) {
            const auto make = [&](bool anisotropy) {
                vk::SamplerCreateInfo info{};
                info.magFilter = filter;
                info.minFilter = filter;
                info.mipmapMode = VulkanImage::MipmapModeFor(filter);
                info.addressModeU = vk::SamplerAddressMode::eClampToEdge;
                info.addressModeV = vk::SamplerAddressMode::eClampToEdge;
                info.addressModeW = vk::SamplerAddressMode::eClampToEdge;
                info.anisotropyEnable = anisotropy ? VK_TRUE : VK_FALSE;
                info.maxAnisotropy = anisotropy ? f.device->MaxAnisotropy() : 1.0f;
                info.maxLod = 1.0f;
                return device.createSampler(info);
            };
            const vk::Sampler off = make(false);
            const vk::Sampler on = make(true);
            const Read without = read(off, depthPicture, kDepthReadAs);
            const Read with = read(on, depthPicture, kDepthReadAs);
            device.destroySampler(off);
            device.destroySampler(on);
            const std::string name = filter == vk::Filter::eLinear ? "linear" : "nearest";
            std::printf("  a %s depth read, the test's own sampler: anisotropy off %s, on %s\n", name.c_str(), span(without).c_str(), span(with).c_str());
            CHECK_MSG(alone(without), "a " + name + " sampler with no anisotropy reads 0.25 alone (" + std::to_string(kAlone) + "), read " + span(without));
            const bool sees = with.low >= kSeen;
            if (!sees) {
                ::test::notChecked("anisotropy changes nothing a " + name + " depth read shows on this device (read " + span(with) + "), so its " +
                                   name + " depth samplers cannot be told apart here");
            }
            return sees;
        };
        const bool linearPicture = has(vk::Format::eD32Sfloat, kLinear);
        if (!linearPicture) ::test::notChecked("D32Sfloat cannot be filtered linearly here, so no linear depth sampler can be read");
        const bool seesLinear = linearPicture && sensor(vk::Filter::eLinear);
        const bool seesNearest = sensor(vk::Filter::eNearest);

        const auto holds = [&](vk::Sampler sampler, const std::string& whose) {
            const Read r = read(sampler, depthPicture, kDepthReadAs);
            std::printf("  %s: reads %s\n", whose.c_str(), span(r).c_str());
            CHECK_MSG(alone(r), whose + " averages nothing: it reads 0.25 alone (" + std::to_string(kAlone) + "), read " + span(r));
        };
        {
            // The maps themselves, at any size: what is asked about is the sampler each makes.
            const ShadowMap cascades(*f.device, 16, kShadowCascadeCount, "gpupass sampler probe");
            const bool linearMaps = has(vk::Format::eD32Sfloat, kLinear);   // ShadowMap's own rule, on D32Sfloat
            if (linearMaps ? seesLinear : seesNearest) holds(cascades.GetSampler(), "the sun's cascades' and the spot maps' sampler (ShadowMap)");
            const PointShadowMap cubes(*f.device, 16, 1);
            if (seesNearest) holds(cubes.GetDescriptorInfos().front().sampler, "the point lamps' cubes' sampler (PointShadowMap)");
        }
        // Every depth format the maps could be made in, or fall back to, with either filter. The sampler is VulkanImage's for an image of that format; the picture it
        // reads is the D32 one, because a sampler is not bound to a format.
        for (const vk::Format format : {vk::Format::eD16Unorm, vk::Format::eD32Sfloat, vk::Format::eX8D24UnormPack32, vk::Format::eD16UnormS8Uint,
                                        vk::Format::eD24UnormS8Uint, vk::Format::eD32SfloatS8Uint}) {
            if (!has(format, kSampled)) {   // optional formats: nothing can be made, and nothing read, in one a device does not sample
                // Said, so that a log tells which formats were held. Not notChecked(): there is no sampler here that could be wrong.
                std::printf("  VulkanImage's samplers for %s: this device does not sample the format, so there are none to read\n",
                            vk::to_string(format).c_str());
                continue;
            }
            for (const vk::Filter filter : {vk::Filter::eLinear, vk::Filter::eNearest}) {
                if (!(filter == vk::Filter::eLinear ? seesLinear : seesNearest)) continue;
                VulkanImage image(*f.device, 4, 4, format, vk::ImageUsageFlagBits::eSampled, vk::ImageAspectFlagBits::eDepth);
                image.CreateSampler(filter, vk::SamplerAddressMode::eClampToEdge);
                holds(image.GetSampler(), "VulkanImage's " + std::string(filter == vk::Filter::eLinear ? "linear" : "nearest") + " sampler for " +
                                              vk::to_string(format));
            }
        }
        // And a linear COLOUR sampler keeps its anisotropy, so this is a rule about depth and not about every sampler.
        if (seesLinear) {
            greyPicture.CreateSampler(vk::Filter::eLinear, vk::SamplerAddressMode::eClampToEdge);
            const Read r = read(greyPicture.GetSampler(), greyPicture, vk::ImageLayout::eShaderReadOnlyOptimal);
            std::printf("  VulkanImage's linear sampler for a colour picture: reads %s\n", span(r).c_str());
            CHECK_MSG(r.low >= kSeen, "a linear colour sampler keeps its anisotropy (reads at least " + std::to_string(kSeen) + "), read " + span(r));
        }

        device.waitIdle();
        device.destroyDescriptorPool(pool);
    }
    device.destroyFramebuffer(framebuffer);
    device.destroyRenderPass(pass);
}

// ---- Through the renderer ---------------------------------------------------------

void testResetSceneRestoresTheContextTheRendererReads(FrameHarness& h) {
    // One harness serves a whole suite, so what a case leaves in the registry's context is what the next one
    // starts from: a look, an environment or a runtime-only 2D light entry that a later case did not set would
    // be drawn with anyway, and the failure would be in a picture that has no reason to be wrong. Each entry the
    // renderer and the systems it runs read with ctx().find<>() (RenderSettings and EnvironmentSettings in
    // VulkanRenderer::DrawFrame, the three Light2D entries in Light2D.cpp) is set here, and must be absent after.
    entt::registry& registry = h.Registry();
    registry.ctx().insert_or_assign<RenderSettings>(RenderSettings{});
    registry.ctx().insert_or_assign<EnvironmentSettings>(EnvironmentSettings{"assets/not-an-environment.hdr", 3.0f});
    registry.ctx().insert_or_assign<Light2DShadowMask>(Light2DShadowMask{1, 1, {1.0f}});
    registry.ctx().insert_or_assign<Light2DEye>(Light2DEye{1.0f, 2.0f});
    registry.ctx().insert_or_assign<Light2DAlphaTest>(Light2DAlphaTest{2.0f});
    const entt::entity leftover = registry.create();
    CHECK_MSG(registry.valid(leftover), "a case left an entity behind");

    h.ResetScene();

    CHECK_MSG(registry.ctx().find<RenderSettings>() == nullptr, "RenderSettings is gone after a reset");
    CHECK_MSG(registry.ctx().find<EnvironmentSettings>() == nullptr,
              "EnvironmentSettings is gone after a reset (the renderer reads it every frame: a case's HDRI would "
              "light the next case)");
    CHECK_MSG(registry.ctx().find<Light2DShadowMask>() == nullptr, "Light2DShadowMask is gone after a reset");
    CHECK_MSG(registry.ctx().find<Light2DEye>() == nullptr, "Light2DEye is gone after a reset");
    CHECK_MSG(registry.ctx().find<Light2DAlphaTest>() == nullptr, "Light2DAlphaTest is gone after a reset");
    CHECK_MSG(!registry.valid(leftover) && registry.storage<entt::entity>().free_list() == 0,
              "no entity survives a reset");

    // What the harness publishes for the renderer is back, since a reset must leave a scene that can be drawn.
    const auto* shapes = registry.ctx().find<WorldShapes*>();
    const auto* overlay = registry.ctx().find<ScreenOverlay*>();
    CHECK_MSG(shapes != nullptr && *shapes == &h.Shapes() && overlay != nullptr && *overlay == &h.Overlay(),
              "the harness's own shape and overlay lists are published again");
    CHECK_MSG(registry.ctx().find<MeshRegistry*>() != nullptr && registry.ctx().find<TextureRegistry*>() != nullptr &&
                  registry.ctx().find<UIImageStore*>() != nullptr,
              "and so are the renderer's registries");
}

bool fileExists(const fs::path& path) {
    std::error_code ec;
    return fs::exists(path, ec);
}

// S13: the UI image store reads an image FILE by path, once, with the filter its .meta asks for, and forgets it on Invalidate. The picture on the screen
// (that a Nearest .meta draws crisp) is the owner's to look at; what is held here is the store's own bookkeeping against a real device and ImGui's Vulkan
// backend, which is the half the headless suites cannot reach (a descriptor made, destroyed through the deferred queue, made again).
void testAnImageByPathIsReadOnceAndForgottenOnInvalidate(DeviceFixture& f, FrameHarness& h) {
    UIImageStore& store = h.Renderer().GetUIImageStore();
    const fs::path directory = scratchFile("uiimages", "");
    std::error_code ec;
    fs::create_directories(directory, ec);
    const auto writePng = [&](const fs::path& path, int width, int height, uint8_t red) {
        std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4, 0);
        for (size_t i = 0; i < pixels.size(); i += 4) { pixels[i] = red; pixels[i + 3] = 255; }
        stbi_write_png(path.generic_string().c_str(), width, height, 4, pixels.data(), width * 4);
    };
    const fs::path crest = directory / "crest.png";
    writePng(crest, 8, 4, 200);
    const std::string key = crest.generic_string();

    const size_t imagesBefore = store.Count();
    CHECK_MSG(!store.HasPath(key) && store.PathCount() == 0, "nothing is read until it is asked for");
    const UIImageStore::PathImage first = store.Acquire(key);
    CHECK_MSG(first.handle != 0 && first.width == 8 && first.height == 4, "a PNG by path is read and uploaded at its own size");
    CHECK_MSG(store.Has(first.handle) && store.Count() == imagesBefore + 1, "as one image of the store");
    const UIImageStore::PathImage again = store.Acquire(key);
    CHECK_MSG(again.handle == first.handle && store.Count() == imagesBefore + 1, "and asked for again it is the same image, not a second upload");
    CHECK_MSG(store.SizeOf(key) == glm::vec2(8.0f, 4.0f), "SizeOf answers the file's size");
    CHECK_MSG(store.Resolver()(key).size == glm::vec2(8.0f, 4.0f) && store.Resolver()(key).texture == first.handle,
              "and so does the resolver the app publishes, width first (the file is not square)");
    std::string spelled = key;   // the same file with Windows separators: AssetDatabase::NormalisePath is the one spelling of a path
    std::replace(spelled.begin(), spelled.end(), '/', '\\');
    CHECK_MSG(store.Acquire(spelled).handle == first.handle, "another spelling of the same file is the same image");
    CHECK_MSG(store.HasPath(spelled), "and HasPath knows it under that spelling");

    // A file that cannot be used is a failure, cached: it is not read again, and it is not an image.
    const std::string missing = (directory / "absent.png").generic_string();
    CHECK_MSG(store.Acquire(missing).handle == 0 && store.HasPath(missing), "a missing file answers no handle and is remembered as a failure");
    CHECK_MSG(store.SizeOf(missing) == glm::vec2(0.0f), "with no size");
    CHECK_MSG(store.Count() == imagesBefore + 1, "and no image was made for it");
    CHECK_MSG(store.Acquire("").handle == 0 && !store.HasPath(""), "an empty path is not even a failure to remember");
    CHECK_MSG(store.Acquire("./").handle == 0 && !store.HasPath("./"), "and neither is one that normalises to nothing");

    // A failure is said once, in the log, and not again by every frame that asks.
    {
        const std::string neverMade = (directory / "never_made.png").generic_string();
        Log::Clear();
        store.Acquire(neverMade);
        store.Acquire(neverMade);
        store.Acquire(neverMade);
        int said = 0;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.level == Log::Level::Error && entry.category == "UIImageStore" && entry.message.find("Could not load the UI image '" + neverMade + "'") != std::string::npos) ++said;
        }
        CHECK_MSG(said == 1, "a file that cannot be read is logged once however often it is asked for (logged " + std::to_string(said) + " times)");
        store.Invalidate(neverMade);
    }

    // A picture wider than the device can make an image of is a failure with its reason logged, never an upload: one texel high, so the file stays small.
    {
        const uint32_t limit = f.device->GetPhysicalDevice().getProperties().limits.maxImageDimension2D;
        if (limit < 70000u) {
            const fs::path tooWide = directory / "too_wide.png";
            const int width = static_cast<int>(limit) + 1;
            std::vector<uint8_t> row(static_cast<size_t>(width) * 4, 255);
            stbi_write_png(tooWide.generic_string().c_str(), width, 1, 4, row.data(), width * 4);
            const size_t before = store.Count();
            CHECK_MSG(store.Acquire(tooWide.generic_string()).handle == 0 && store.Count() == before,
                      "an image of " + std::to_string(width) + " texels across, one more than this device allows, is not uploaded");
            CHECK_MSG(store.HasPath(tooWide.generic_string()), "and is remembered as a failure, so it is not decoded again");
            store.Invalidate(tooWide.generic_string());
        } else {
            ::test::notChecked("an image wider than the device limit (the limit, " + std::to_string(limit) + ", is too large to write a file past it)");
        }
    }

    // The file is rewritten at another size and the watcher invalidates it: the next ask reads the new file, and the old image is gone from the store.
    writePng(crest, 16, 16, 40);
    CHECK_MSG(store.Invalidate(spelled), "Invalidate finds the path under any spelling");
    CHECK_MSG(!store.Has(first.handle) && store.Count() == imagesBefore, "the old image left the store");
    CHECK_MSG(!store.Invalidate(spelled), "and a second Invalidate has nothing to forget");
    const UIImageStore::PathImage reread = store.Acquire(key);
    CHECK_MSG(reread.handle != 0 && reread.width == 16 && reread.height == 16, "the next ask reads the file as it is now");
    CHECK_MSG(store.Invalidate(missing) && !store.HasPath(missing), "a failure is forgotten too, so a file that appears is read");
    writePng(directory / "absent.png", 2, 2, 90);
    CHECK_MSG(store.Acquire(missing).handle != 0, "and the file that appeared is read");

    // A .meta asking for Nearest is read into the answer (UISystem switches the backend's sampler on it; the pixels of that are the next case's).
    const fs::path pixel = directory / "pixel.png";
    writePng(pixel, 8, 8, 255);
    {
        std::ofstream meta(directory / "pixel.png.meta");
        meta << "{\n  \"Guid\": \"4a1b2c3d4e5f60718293a4b5c6d7e8f9\",\n  \"Hash\": \"0\",\n  \"Filter\": \"nearest\"\n}\n";
    }
    Log::Clear();
    const UIImageStore::PathImage art = store.Acquire(pixel.generic_string());
    bool saidNearest = false;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.category == "UIImageStore" && entry.message.find("nearest filtering, as its .meta asks") != std::string::npos) saidNearest = true;
    }
    CHECK_MSG(saidNearest, "an image made Nearest says so in the log, so that a picture that comes out crisp or smooth can be traced to its .meta");
    CHECK_MSG(art.handle != 0 && art.width == 8 && art.height == 8 && art.nearest, "an image whose .meta says Nearest is made as any other, and says so");
    CHECK_MSG(!first.nearest && !reread.nearest, "one whose does not is not");
    CHECK_MSG(store.Resolver()(pixel.generic_string()).nearest && store.Resolver()(pixel.generic_string()).texture == art.handle &&
                  store.Resolver()(pixel.generic_string()).size == glm::vec2(8.0f, 8.0f),
              "and the resolver the app publishes answers the same handle, size and filter");

    // Destroying an image by its handle takes its path with it.
    store.Destroy(art.handle);
    CHECK_MSG(!store.HasPath(pixel.generic_string()), "a path whose image was destroyed is not remembered with a dead handle");

    // Every image the test made leaves the store, then the device frees them once no frame can name them.
    for (const char* name : {"crest.png", "absent.png"}) store.Invalidate((directory / name).generic_string());
    CHECK_MSG(store.Count() == imagesBefore && store.PathCount() == 0, "the store is as it was found");
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    fs::remove_all(directory, ec);
}

// S13, on the real pass: the .meta's filter reaches the picture, through everything that stands between a scene and the pixels. A UIImage component names a
// two-texel PNG (left red, right blue) and is drawn at 64 times its width by UISystem::Render, which asks the real store (the resolver the app publishes) for
// it and draws it through ImGui's Vulkan backend into the window's swapchain, which is read back. Nearest keeps every pixel one of the two colours; linear
// blends between the texel centres, so a pixel a quarter of the way across the pair is a mixture. It is the one place the .meta, UIImageFiles::Load, the
// store, UISystem's switch of the backend's sampler and the backend meet, held against the pixels and not against any recorded picture. (It exists because
// the first version of this card handed the filter to the image's own sampler, which the vendored backend ignores: both pictures came out linear.)
void testAPathImageIsSampledAsItsMetaAsksOnTheRealPass(DeviceFixture& f) {
    // Its own renderer, with a readable swapchain (the shared harness's is not), and gone before the next is built.
    FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1, true, 64, true);
    VulkanRenderer& renderer = h.Renderer();
    if (!renderer.CanCaptureSwapchain()) {
        ::test::notChecked("a nearest image drawn on the real pass: this surface's swapchain cannot be read back");
        return;
    }
    UIImageStore& store = renderer.GetUIImageStore();
    const fs::path directory = scratchFile("uiimages-pass", "");
    std::error_code ec;
    fs::create_directories(directory, ec);
    const std::vector<uint8_t> twoTexels = {255, 0, 0, 255, 0, 0, 255, 255};   // red, blue
    const auto write = [&](const char* name, bool nearest) {
        const fs::path png = directory / name;
        stbi_write_png(png.generic_string().c_str(), 2, 1, 4, twoTexels.data(), 8);
        if (nearest) {
            std::ofstream meta(directory / (std::string(name) + ".meta"));
            meta << "{\n  \"Guid\": \"5a1b2c3d4e5f60718293a4b5c6d7e8f9\",\n  \"Hash\": \"0\",\n  \"Filter\": \"nearest\"\n}\n";
        }
        return png.generic_string();
    };
    const std::string crispPath = write("crisp.png", true);
    const std::string smoothPath = write("smooth.png", false);

    // The registry the app would have: the store's own resolver, a scale of exactly one (the reference height is the rectangle's), and three pictures one above
    // another, the Nearest one between two linear ones, so that the switch back to linear after it is held too.
    entt::registry& registry = h.Registry();
    registry.ctx().insert_or_assign<UIImageResolver>(store.Resolver());
    UICanvas::UIScaleSettings scale;
    scale.referenceHeight = 64.0f;
    registry.ctx().insert_or_assign<UICanvas::UIScaleSettings>(UICanvas::UIScaleSettings(scale));
    const auto addImage = [&](const std::string& path, float y) {
        const auto entity = registry.create();
        auto& image = registry.emplace<UIImageComponent>(entity);
        image.path = path;
        image.anchor = UIAnchor::TopLeft;
        image.offset = glm::vec2(0.0f, y);
        image.size = glm::vec2(64.0f, 16.0f);
    };
    addImage(smoothPath, 0.0f);
    addImage(crispPath, 20.0f);
    addImage(smoothPath, 40.0f);
    const std::vector<int> rows = {8, 28, 48};   // the middle of each picture

    const CameraComponent camera = sceneCamera();
    struct Pixel { int r, g, b; };
    std::vector<uint8_t> rgba;
    uint32_t width = 0, height = 0;
    const auto drawFrame = [&] {
        h.Offscreen().ApplyPendingResize();
        renderer.CaptureSwapchainThisFrame();
        renderer.NewImGuiFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(64.0f, 64.0f));
        ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs);
        UICanvas::UIPointer pointer;
        pointer.position = glm::vec2(-4000.0f);
        UISystem::Render(registry, UIRect{glm::vec2(0.0f), glm::vec2(64.0f, 64.0f)}, pointer, UICanvas::UIKeyboard{}, glm::mat4(1.0f));
        ImGui::End();
        ImGui::Render();
        renderer.DrawFrame(registry, h.Offscreen(), ImGui::GetDrawData(), camera);
        f.device->GetDevice().waitIdle();
        std::string error;
        if (!renderer.ReadSwapchainCapture(rgba, width, height, error)) CHECK_MSG(false, "the swapchain was read back: " + error);
    };
    const auto pixel = [&](int x, int y) -> Pixel {
        if (rgba.empty() || static_cast<int>(width) <= x || static_cast<int>(height) <= y) return Pixel{-1, -1, -1};
        const size_t at = (static_cast<size_t>(y) * width + static_cast<size_t>(x)) * 4;
        return Pixel{rgba[at], rgba[at + 1], rgba[at + 2]};
    };

    // Twice: the first frame an image is used in is the one that records its descriptor.
    drawFrame();
    drawFrame();
    const Pixel smoothLeft = pixel(24, rows[0]), smoothRight = pixel(40, rows[0]);
    const Pixel nearLeft = pixel(24, rows[1]), nearRight = pixel(40, rows[1]);
    const Pixel laterLeft = pixel(24, rows[2]), laterRight = pixel(40, rows[2]);
    const Pixel edgeLeft = pixel(8, rows[0]), edgeRight = pixel(56, rows[0]);
    const auto pure = [](const Pixel& p, int r, int b) { return p.r == r && p.g == 0 && p.b == b; };
    const auto mixed = [](const Pixel& p) { return p.r > 0 && p.r < 255 && p.b > 0 && p.b < 255; };
    const auto text = [](const Pixel& p) { return std::to_string(p.r) + "," + std::to_string(p.b); };
    CHECK_MSG(pure(nearLeft, 255, 0) && pure(nearRight, 0, 255),
              "Nearest: a quarter and three quarters of the way across are the left texel and the right texel, whole (got " + text(nearLeft) + " and " + text(nearRight) + ")");
    CHECK_MSG(mixed(smoothLeft) && mixed(smoothRight),
              "linear (no .meta): the same two pixels are mixtures of the two texels (got " + text(smoothLeft) + " and " + text(smoothRight) + ")");
    CHECK_MSG(smoothLeft.r > smoothRight.r && smoothLeft.b < smoothRight.b, "and the mixture leans toward the nearer texel on each side");
    CHECK_MSG(mixed(laterLeft) && mixed(laterRight), "a linear picture drawn AFTER the Nearest one is linear again (got " + text(laterLeft) + " and " + text(laterRight) + ")");
    CHECK_MSG(pure(edgeLeft, 255, 0) && pure(edgeRight, 0, 255), "linear is clamped to the edge: beyond the outer texel centres the colour is the texel's, whole");

    registry.ctx().erase<UIImageResolver>();
    registry.ctx().erase<UICanvas::UIScaleSettings>();
    registry.clear();
    store.Invalidate(crispPath);
    store.Invalidate(smoothPath);
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    fs::remove_all(directory, ec);
}

// ---- HK13: a HUD image updated without stopping the GPU --------------------------------------------------------------

// What the window shows after one frame in which only ImGui draws: the harness's renderer, ImGui's background list and the swapchain read back. The swapchain is
// cleared to (26, 26, 26) before ImGui, so what is outside an image is that.
struct UIPicture {
    std::vector<uint8_t> rgba;
    uint32_t width{0};
    uint32_t height{0};

    std::array<int, 4> at(int x, int y) const {
        if (x < 0 || y < 0 || static_cast<uint32_t>(x) >= width || static_cast<uint32_t>(y) >= height) return {-1, -1, -1, -1};
        const size_t i = (static_cast<size_t>(y) * width + static_cast<size_t>(x)) * 4;
        return {rgba[i], rgba[i + 1], rgba[i + 2], rgba[i + 3]};
    }
};

// One image drawn at whole pixels [x, x+w) x [y, y+h), white tinted, on the background list.
struct UIDraw {
    uint64_t handle{0};
    float x{0.0f};
    float y{0.0f};
    float w{0.0f};
    float h{0.0f};
};

UIPicture drawUIImages(DeviceFixture& f, FrameHarness& h, const std::vector<UIDraw>& draws) {
    VulkanRenderer& renderer = h.Renderer();
    h.Offscreen().ApplyPendingResize();
    renderer.CaptureSwapchainThisFrame();
    renderer.NewImGuiFrame();
    for (const UIDraw& d : draws) {
        ImGui::GetBackgroundDrawList()->AddImage(static_cast<ImTextureID>(d.handle), ImVec2(d.x, d.y), ImVec2(d.x + d.w, d.y + d.h));
    }
    ImGui::Render();
    renderer.DrawFrame(h.Registry(), h.Offscreen(), ImGui::GetDrawData(), sceneCamera());
    f.device->GetDevice().waitIdle();
    UIPicture picture;
    std::string error;
    if (!renderer.ReadSwapchainCapture(picture.rgba, picture.width, picture.height, error)) CHECK_MSG(false, "the swapchain was read back: " + error);
    return picture;
}

// width x height RGBA8, every texel a different colour, opaque, and `seed` in the blue channel so two patterns differ everywhere.
std::vector<uint8_t> uiPattern(uint32_t width, uint32_t height, uint8_t seed) {
    std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t i = (static_cast<size_t>(y) * width + x) * 4;
            pixels[i] = static_cast<uint8_t>((x * 29u + 17u) & 0xffu);
            pixels[i + 1] = static_cast<uint8_t>((y * 37u + 5u) & 0xffu);
            pixels[i + 2] = seed;
            pixels[i + 3] = 255;
        }
    }
    return pixels;
}

// The image drawn at (x, y) at its own size is the image's bytes, pixel for pixel: the CPU oracle. A count of the pixels that differ.
size_t pixelsThatDiffer(const UIPicture& picture, const std::vector<uint8_t>& image, uint32_t width, uint32_t height, int x, int y) {
    size_t differ = 0;
    for (uint32_t py = 0; py < height; ++py) {
        for (uint32_t px = 0; px < width; ++px) {
            const size_t i = (static_cast<size_t>(py) * width + px) * 4;
            const std::array<int, 4> got = picture.at(x + static_cast<int>(px), y + static_cast<int>(py));
            if (got[0] != image[i] || got[1] != image[i + 1] || got[2] != image[i + 2]) ++differ;
        }
    }
    return differ;
}

// An update used to wait for the GPU three times (two layout transitions and a copy, each its own submit and waitIdle). It is now a copy on the CPU, recorded into the
// next frame's command buffer, so it waits on nothing; the picture says the pixels still arrive.
void testAUIImageUpdateWaitsOnNothingAndReachesTheScreen(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1, true, 64, true);
    if (!h.Renderer().CanCaptureSwapchain()) {
        ::test::notChecked("an updated HUD image read back from the screen: this surface's swapchain cannot be read back");
        return;
    }
    UIImageStore& store = h.Renderer().GetUIImageStore();
    const std::vector<uint8_t> first = uiPattern(8, 8, 10);
    const std::vector<uint8_t> second = uiPattern(8, 8, 200);
    const uint64_t handle = store.Create(first.data(), 8, 8);
    CHECK_MSG(handle != 0, "an image is made");
    if (handle == 0) return;

    drawUIImages(f, h, {{handle, 4.0f, 4.0f, 8.0f, 8.0f}});   // the first frame an image is used in records its descriptor
    const UIPicture before = drawUIImages(f, h, {{handle, 4.0f, 4.0f, 8.0f, 8.0f}});
    CHECK_MSG(pixelsThatDiffer(before, first, 8, 8, 4, 4) == 0, "the control: what Create was given is on the screen, pixel for pixel");

    Profiler::BeginFrame();
    const bool updated = store.Update(handle, second.data(), 8, 8);
    const int drains = Profiler::QueueDrains();
    CHECK_MSG(updated, "the update is accepted");
    CHECK_MSG(drains == 0, "an update waits on the queue " + std::to_string(drains) + " time(s)");

    const UIPicture after = drawUIImages(f, h, {{handle, 4.0f, 4.0f, 8.0f, 8.0f}});
    CHECK_MSG(pixelsThatDiffer(after, second, 8, 8, 4, 4) == 0,
              "the new pixels are on the screen in the frame after the update: " + std::to_string(pixelsThatDiffer(after, second, 8, 8, 4, 4)) + " differ");

    store.Destroy(handle);
}


// What Update holds until a frame records it: the newest pixels for each handle, nothing for a size that does not match, and nothing for an image that is destroyed or
// invalidated before the frame that would have copied it. A frame that is not drawn keeps the copies.
void testAnUpdateIsHeldUntilAFrameRecordsItAndDroppedWithItsImage(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1, true, 64, true);
    if (!h.Renderer().CanCaptureSwapchain()) {
        ::test::notChecked("held HUD updates read back from the screen: this surface's swapchain cannot be read back");
        return;
    }
    UIImageStore& store = h.Renderer().GetUIImageStore();
    const std::vector<uint8_t> a = uiPattern(8, 8, 1);
    const std::vector<uint8_t> b = uiPattern(8, 8, 2);
    const std::vector<uint8_t> c = uiPattern(8, 8, 3);
    const uint64_t handle = store.Create(a.data(), 8, 8);
    CHECK(handle != 0);
    if (handle == 0) return;
    CHECK_MSG(store.PendingUploads() == 0, "an image that was only made owes no copy");
    drawUIImages(f, h, {{handle, 4.0f, 4.0f, 8.0f, 8.0f}});

    // What does not match the image is refused and held nowhere.
    const std::vector<uint8_t> big = uiPattern(9, 8, 4);
    CHECK_MSG(!store.Update(handle, big.data(), 9, 8), "a change of size is refused");
    CHECK_MSG(!store.Update(handle, nullptr, 8, 8), "no pixels is refused");
    CHECK_MSG(!store.Update(handle + 12345, a.data(), 8, 8), "a handle that is not one of the store's is refused");
    CHECK_EQ(store.PendingUploads(), size_t{0});

    // The latest update of a handle wins, and it is one copy however many times it was said.
    CHECK(store.Update(handle, b.data(), 8, 8));
    CHECK(store.Update(handle, c.data(), 8, 8));
    CHECK_EQ(store.PendingUploads(), size_t{1});
    const UIPicture latest = drawUIImages(f, h, {{handle, 4.0f, 4.0f, 8.0f, 8.0f}});
    CHECK_MSG(pixelsThatDiffer(latest, c, 8, 8, 4, 4) == 0, "the last of two updates is the one on the screen");
    CHECK_MSG(store.PendingUploads() == 0, "a frame that was drawn has recorded the copy");

    // A frame that is not drawn keeps it: a present mode asked for rebuilds the swapchain and returns before anything is recorded.
    CHECK(store.Update(handle, a.data(), 8, 8));
    h.Renderer().RequestPresentPreference(PresentPreference::Vsync);
    CHECK_MSG(h.Swapchain().PreferenceOwed(), "the rebuild is owed");
    h.Render(sceneCamera());
    CHECK_MSG(!h.Swapchain().PreferenceOwed(), "and that frame only rebuilt");
    CHECK_MSG(store.PendingUploads() == 1, "a frame that records nothing keeps the copy");
    const UIPicture afterRebuild = drawUIImages(f, h, {{handle, 4.0f, 4.0f, 8.0f, 8.0f}});
    CHECK_MSG(pixelsThatDiffer(afterRebuild, a, 8, 8, 4, 4) == 0, "and the next drawn frame makes it");
    h.Renderer().RequestPresentPreference(PresentPreference::Auto);
    h.Render(sceneCamera());

    // Destroy and Invalidate drop the copy with the image, so nothing is written into an image that is being freed.
    CHECK(store.Update(handle, b.data(), 8, 8));
    store.Destroy(handle);
    CHECK_MSG(store.PendingUploads() == 0, "a destroyed image's copy is dropped");

    const fs::path directory = scratchFile("uiimages-held", "");
    std::error_code ec;
    fs::create_directories(directory, ec);
    const fs::path png = directory / "held.png";
    stbi_write_png(png.generic_string().c_str(), 8, 8, 4, a.data(), 8 * 4);
    const UIImageStore::PathImage held = store.Acquire(png.generic_string());
    CHECK(held.handle != 0);
    CHECK(store.Update(held.handle, b.data(), 8, 8));
    CHECK_EQ(store.PendingUploads(), size_t{1});
    CHECK(store.Invalidate(png.generic_string()));
    CHECK_MSG(store.PendingUploads() == 0, "an invalidated image's copy is dropped");
    drawUIImages(f, h, {});
    drawUIImages(f, h, {});   // two more frames: what was deferred is collected, and no freed image was named
    fs::remove_all(directory, ec);
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
}

// A per-frame budget: what does not fit waits for the next frame, the oldest first, and one image always goes, however large, or an image bigger than the budget
// would wait for ever. The deferral is said once.
void testUploadsPastTheFramesBudgetWaitForTheNextFrame(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1, true, 64, true);
    if (!h.Renderer().CanCaptureSwapchain()) {
        ::test::notChecked("the HUD upload budget read back from the screen: this surface's swapchain cannot be read back");
        return;
    }
    UIImageStore& store = h.Renderer().GetUIImageStore();
    CHECK_EQ(store.UploadBudget(), static_cast<vk::DeviceSize>(8u * 1024u * 1024u));
    const std::vector<uint8_t> oldA = uiPattern(8, 8, 1), newA = uiPattern(8, 8, 2), newerA = uiPattern(8, 8, 3);
    const std::vector<uint8_t> oldB = uiPattern(8, 8, 4), newB = uiPattern(8, 8, 5);
    const uint64_t first = store.Create(oldA.data(), 8, 8);
    const uint64_t second = store.Create(oldB.data(), 8, 8);
    CHECK(first != 0 && second != 0);
    if (first == 0 || second == 0) return;
    const std::vector<UIDraw> both = {{first, 4.0f, 4.0f, 8.0f, 8.0f}, {second, 20.0f, 4.0f, 8.0f, 8.0f}};
    drawUIImages(f, h, both);

    Log::Clear();
    const auto saidDeferred = [] {
        int said = 0;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.category == "UIImageStore" && entry.message.find("upload budget") != std::string::npos) ++said;
        }
        return said;
    };
    store.SetUploadBudget(8 * 8 * 4);   // room for one of them
    CHECK(store.Update(first, newA.data(), 8, 8));
    CHECK(store.Update(second, newB.data(), 8, 8));
    CHECK(store.Update(first, newerA.data(), 8, 8));   // said again: the newest wins, and it keeps its place in the line
    CHECK_EQ(store.PendingUploads(), size_t{2});

    const UIPicture one = drawUIImages(f, h, both);
    CHECK_EQ(h.Renderer().GetRenderStats().uiUploadsRecorded, 1u);
    CHECK_EQ(h.Renderer().GetRenderStats().uiUploadBytes, 8u * 8u * 4u);
    CHECK_EQ(h.Renderer().GetRenderStats().uiUploadsPending, 1u);
    CHECK_MSG(pixelsThatDiffer(one, newerA, 8, 8, 4, 4) == 0, "the oldest goes first, with the newest pixels it was given");
    CHECK_MSG(pixelsThatDiffer(one, oldB, 8, 8, 20, 4) == 0, "what does not fit waits");
    CHECK_EQ(store.PendingUploads(), size_t{1});
    CHECK_EQ(saidDeferred(), 1);

    CHECK(store.Update(first, newA.data(), 8, 8));   // a new one behind the one that waits
    const UIPicture two = drawUIImages(f, h, both);
    CHECK_MSG(pixelsThatDiffer(two, newB, 8, 8, 20, 4) == 0, "the one that waited goes next");
    CHECK_MSG(pixelsThatDiffer(two, newerA, 8, 8, 4, 4) == 0, "and the newer update waits behind it");
    CHECK_EQ(store.PendingUploads(), size_t{1});

    const UIPicture three = drawUIImages(f, h, both);
    CHECK_MSG(pixelsThatDiffer(three, newA, 8, 8, 4, 4) == 0, "until it too is written");
    CHECK_EQ(store.PendingUploads(), size_t{0});
    CHECK_MSG(saidDeferred() == 1, "the deferral is said once, not every frame it happens");

    // A frame with nothing to copy says nothing.
    drawUIImages(f, h, both);
    CHECK_EQ(h.Renderer().GetRenderStats().uiUploadsRecorded, 0u);
    CHECK_EQ(h.Renderer().GetRenderStats().uiUploadBytes, 0u);
    CHECK_EQ(h.Renderer().GetRenderStats().uiUploadsPending, 0u);

    // Larger than the whole budget: it still goes, one a frame.
    store.SetUploadBudget(1);
    CHECK(store.Update(first, oldA.data(), 8, 8));
    CHECK(store.Update(second, oldB.data(), 8, 8));
    const UIPicture four = drawUIImages(f, h, both);
    CHECK_MSG(pixelsThatDiffer(four, oldA, 8, 8, 4, 4) == 0, "an image over the budget is written all the same");
    CHECK_EQ(store.PendingUploads(), size_t{1});
    const UIPicture five = drawUIImages(f, h, both);
    CHECK_MSG(pixelsThatDiffer(five, oldB, 8, 8, 20, 4) == 0, "and the next one the frame after");
    CHECK_EQ(store.PendingUploads(), size_t{0});

    // A much bigger image than any before: the staging buffer of the slot grows and the picture is still the image.
    store.SetUploadBudget(UIImageStore::kDefaultUploadBudget);
    const std::vector<uint8_t> wideOld = uiPattern(64, 64, 7), wideNew = uiPattern(64, 64, 9);
    const uint64_t wide = store.Create(wideOld.data(), 64, 64);
    CHECK(wide != 0);
    CHECK(store.Update(wide, wideNew.data(), 64, 64));
    const UIPicture grown = drawUIImages(f, h, {{wide, 0.0f, 0.0f, 64.0f, 64.0f}});
    CHECK_MSG(pixelsThatDiffer(grown, wideNew, 64, 64, 0, 0) == 0, "after the staging buffer grew, the large image is whole");

    store.Destroy(first);
    store.Destroy(second);
    store.Destroy(wide);
}


// ---- HK13: mips for a HUD image ---------------------------------------------------------------------------------------

// Red where x is a multiple of 8, green where y is, blue 128: sampled 8:1 at level 0 (between texels 8x+3 and 8x+4) it is black with blue; averaged down it is 32 red and
// 32 green. So the two ways of drawing small differ in every pixel, and the chain's level 3 says exactly what the mipped one must show.
std::vector<uint8_t> stripes(uint32_t size) {
    std::vector<uint8_t> pixels(static_cast<size_t>(size) * size * 4);
    for (uint32_t y = 0; y < size; ++y) {
        for (uint32_t x = 0; x < size; ++x) {
            const size_t i = (static_cast<size_t>(y) * size + x) * 4;
            pixels[i] = x % 8 == 0 ? 255 : 0;
            pixels[i + 1] = y % 8 == 0 ? 255 : 0;
            pixels[i + 2] = 128;
            pixels[i + 3] = 255;
        }
    }
    return pixels;
}

// Every level of an image read back from the device, against level 0 and the chain BuildMipChain makes of it, byte for byte.
size_t levelsThatDiffer(DeviceFixture& f, const VulkanImage& image, const std::vector<uint8_t>& level0, uint32_t width, uint32_t height) {
    std::vector<std::vector<uint8_t>> expected = ImagePixels::BuildMipChain(level0.data(), width, height);
    expected.insert(expected.begin(), level0);
    size_t differ = 0;
    for (uint32_t level = 0; level < expected.size(); ++level) {
        const std::vector<uint8_t> got = ReadImage(f, image.GetImage(), vk::Format::eR8G8B8A8Unorm, width, height,
                                                   vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageAspectFlagBits::eColor, level);
        if (got != expected[level]) ++differ;
    }
    return differ;
}

void testAHudImageWithMipsIsDrawnSmallThroughTheChain(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1, true, 64, true);
    if (!h.Renderer().CanCaptureSwapchain()) {
        ::test::notChecked("a mipped HUD image read back from the screen: this surface's swapchain cannot be read back");
        return;
    }
    UIImageStore& store = h.Renderer().GetUIImageStore();
    const std::vector<uint8_t> first = stripes(256);
    const uint64_t plain = store.Create(first.data(), 256, 256);
    const uint64_t mipped = store.Create(first.data(), 256, 256, true);
    CHECK(plain != 0 && mipped != 0);
    if (plain == 0 || mipped == 0) return;
    CHECK_MSG(store.ImageOf(plain)->GetMipLevels() == 1, "an image that did not ask is one level, as it was");
    CHECK_EQ(store.ImageOf(mipped)->GetMipLevels(), 9u);
    CHECK_MSG(levelsThatDiffer(f, *store.ImageOf(mipped), first, 256, 256) == 0, "every level of the chain is what BuildMipChain makes of the picture");

    const std::vector<uint8_t> level3 = ImagePixels::BuildMipChain(first.data(), 256, 256)[2];
    const std::vector<UIDraw> small = {{plain, 0.0f, 0.0f, 32.0f, 32.0f}, {mipped, 40.0f, 0.0f, 32.0f, 32.0f}};
    drawUIImages(f, h, small);
    const UIPicture picture = drawUIImages(f, h, small);
    size_t plainWrong = 0;
    size_t mippedWrong = 0;
    size_t alike = 0;
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 32; ++x) {
            const std::array<int, 4> a = picture.at(x, y);
            const std::array<int, 4> b = picture.at(40 + x, y);
            // Level 0 sampled bilinearly half way between texels 8x+3 and 8x+4, both ways: none of the four is a stripe.
            if (std::abs(a[0]) > 1 || std::abs(a[1]) > 1 || std::abs(a[2] - 128) > 1) ++plainWrong;
            const size_t i = (static_cast<size_t>(y) * 32 + x) * 4;
            if (std::abs(b[0] - level3[i]) > 1 || std::abs(b[1] - level3[i + 1]) > 1 || std::abs(b[2] - level3[i + 2]) > 1) ++mippedWrong;
            if (a == b) ++alike;
        }
    }
    CHECK_MSG(plainWrong == 0, "without mips the small picture is level 0 sampled, as before: " + std::to_string(plainWrong) + " pixels differ");
    CHECK_MSG(mippedWrong == 0, "with mips it is the chain's level 3: " + std::to_string(mippedWrong) + " pixels differ");
    CHECK_MSG(alike == 0, "and the two differ everywhere: " + std::to_string(alike) + " pixels alike");

    // An update rebuilds the whole chain, in the copy the next frame records.
    std::vector<uint8_t> second = stripes(256);
    for (size_t i = 0; i < second.size(); i += 4) second[i + 2] = static_cast<uint8_t>((i / 4) % 251);
    CHECK(store.Update(mipped, second.data(), 256, 256));
    drawUIImages(f, h, small);
    CHECK_EQ(h.Renderer().GetRenderStats().uiUploadsRecorded, 1u);
    CHECK_EQ(h.Renderer().GetRenderStats().uiUploadBytes, static_cast<uint32_t>(ImagePixels::MipChainBytes(256, 256, 9)));
    CHECK_MSG(levelsThatDiffer(f, *store.ImageOf(mipped), second, 256, 256) == 0, "every level is the new picture's after the update");

    // An image that is not a power of two: the chain's sizes are Vulkan's.
    const std::vector<uint8_t> odd = uiPattern(21, 10, 99);
    const uint64_t oddHandle = store.Create(odd.data(), 21, 10, true);
    CHECK(oddHandle != 0);
    CHECK_EQ(store.ImageOf(oddHandle)->GetMipLevels(), 5u);
    CHECK_MSG(levelsThatDiffer(f, *store.ImageOf(oddHandle), odd, 21, 10) == 0, "21 x 10 halves to 10 x 5, 5 x 2, 2 x 1 and 1 x 1");

    // The budget counts every level: two chains do not fit a budget that holds one and a level-0 picture.
    store.SetUploadBudget(ImagePixels::MipChainBytes(256, 256, 9) + 256 * 256 * 4);
    const uint64_t other = store.Create(first.data(), 256, 256, true);
    CHECK(other != 0);
    CHECK(store.Update(mipped, first.data(), 256, 256));
    CHECK(store.Update(other, second.data(), 256, 256));
    drawUIImages(f, h, small);
    CHECK_EQ(store.PendingUploads(), size_t{1});
    drawUIImages(f, h, small);
    CHECK_EQ(store.PendingUploads(), size_t{0});

    store.Destroy(plain);
    store.Destroy(mipped);
    store.Destroy(oddHandle);
    store.Destroy(other);
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
}

// The .meta asks by path: "Mipmaps": true makes a chain, Nearest refuses it and says so once, and an image with no .meta stays one level.
void testAPathImageHasMipsOnlyWhenItsMetaStatesThem(DeviceFixture& f, FrameHarness& h) {
    UIImageStore& store = h.Renderer().GetUIImageStore();
    const fs::path directory = scratchFile("uiimages-mips", "");
    std::error_code ec;
    fs::create_directories(directory, ec);
    const std::vector<uint8_t> pixels = stripes(16);
    const auto write = [&](const char* name, const std::string& keys) {
        const fs::path png = directory / name;
        stbi_write_png(png.generic_string().c_str(), 16, 16, 4, pixels.data(), 16 * 4);
        if (!keys.empty()) {
            std::ofstream meta(directory / (std::string(name) + ".meta"));
            meta << "{\n  \"Guid\": \"5a1b2c3d4e5f60718293a4b5c6d7e8f9\",\n  \"Hash\": \"0\",\n  " << keys << "\n}\n";
        }
        return png.generic_string();
    };
    const std::string none = write("none.png", "");
    const std::string asked = write("asked.png", "\"Mipmaps\": true");
    const std::string art = write("art.png", "\"Filter\": \"nearest\",\n  \"Mipmaps\": true");

    Log::Clear();
    const UIImageStore::PathImage first = store.Acquire(none);
    const UIImageStore::PathImage second = store.Acquire(asked);
    const UIImageStore::PathImage third = store.Acquire(art);
    store.Acquire(art);
    CHECK(first.handle != 0 && second.handle != 0 && third.handle != 0);
    if (first.handle != 0 && second.handle != 0 && third.handle != 0) {
        CHECK_EQ(store.ImageOf(first.handle)->GetMipLevels(), 1u);
        CHECK_EQ(store.ImageOf(second.handle)->GetMipLevels(), 5u);
        CHECK_MSG(store.ImageOf(third.handle)->GetMipLevels() == 1 && third.nearest, "nearest refuses the chain");
    }
    int said = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.category == "UIImageStore" && entry.message.find("art.png") != std::string::npos && entry.message.find("mip chain") != std::string::npos) ++said;
    }
    CHECK_MSG(said == 1, "the refusal is said once, however often the picture is asked for (said " + std::to_string(said) + " times)");

    store.Invalidate(none);
    store.Invalidate(asked);
    store.Invalidate(art);
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    fs::remove_all(directory, ec);
}


void testTheHarnessLeavesNoPipelineCacheFileBehind(DeviceFixture& f) {
    // The renderer saves its pipeline cache when it is destroyed, to the path the harness gave it, and the
    // harness is the one that made that path up. Every harness left a file in the temp directory for as long
    // as the machine was left alone, because the cleanup ran in the harness's destructor BODY, before the
    // renderer (a member) was destroyed and wrote the file again.
    //
    // First the control: the renderer on its own does leave a file, or "no file is left" below would pass
    // on a renderer that had stopped saving.
    const fs::path control = scratchFile("cache-control", ".cache");
    {
        VulkanSwapchain swapchain(*f.device, *f.window);
        VulkanRenderer renderer(*f.device, swapchain, *f.window, VulkanRenderer::UiStyleCallback{}, 64, control.string());
    }
    CHECK_MSG(fileExists(control), "a renderer on its own saves its pipeline cache when it is destroyed (the control)");
    std::error_code ec;
    fs::remove(control, ec);

    // A harness that was built, drawn with and destroyed.
    std::string path;
    {
        FrameHarness h(f, kSize, kSize);
        path = h.CachePath();
        h.Render(sceneCamera());
    }
    CHECK_MSG(!path.empty() && !fileExists(path) && !fileExists(path + ".tmp"),
              "no pipeline cache file is left in the temp directory by a harness: " + path);

    // A harness whose construction FAILS part-way is covered by the same rule (a constructor that throws destroys
    // the members already made, in the same order), and was checked once by hand (a harness built where the shaders
    // cannot be found, which left a file before). It is not a standing case: an engine constructor that throws leaks
    // the Vulkan objects it had already made, which the sanitizer run reports, and that is not this test's to hold.
}

void testTheScenePictureIsTheRightWayUp(FrameHarness& h) {
    // The first thing a renderer harness has to establish, or every later check is about a mirror
    // image: a quad in the upper right of the world is in the upper right of the picture, with the
    // lower left left as the background. DisplayEncoded, so the colour is exactly the authored one.
    h.ResetScene();
    entt::registry& registry = h.Registry();
    displayEncodedScene(registry, glm::vec3(0.0f));
    addQuad(registry, glm::vec2(1.0f, 1.0f), glm::vec2(1.0f, 1.0f), flatColor(glm::vec3(1.0f, 0.0f, 0.0f)));
    h.Render(sceneCamera());
    const Image8 picture = h.Composited();
    CHECK_EQ(picture.width, kSize);
    CHECK_EQ(picture.height, kSize);

    // World (1, 1) is pixel (48, 16).
    CHECK_MSG(picture.At(48, 16, 0) == 255 && picture.At(48, 16, 1) == 0 && picture.At(48, 16, 2) == 0,
              "the quad is red in the upper right: " + describePixel(picture, 48, 16));
    CHECK_MSG(picture.At(16, 48, 0) == 0 && picture.At(16, 16, 0) == 0 && picture.At(48, 48, 0) == 0,
              "and nowhere else: " + describePixel(picture, 16, 48) + describePixel(picture, 16, 16) +
                  describePixel(picture, 48, 48));
    // Its edges, a one-pixel tolerance for the rasteriser: sixteen pixels a unit makes it 16 wide.
    CHECK_NEAR(static_cast<float>(CountIf(picture, [&](uint32_t x, uint32_t y) { return picture.At(x, y, 0) > 128; })),
               16.0f * 16.0f);
}

// What a test records through the label functions: every begin and end, in order, with the depth each reached.
struct LabelLog {
    std::vector<std::string> begun;
    std::vector<int> depthAtBegin;   // how many regions were open when each began
    int depth{0};
    int deepest{0};
    int ends{0};
    int unmatchedEnds{0};
};
LabelLog g_labelLog;
PFN_vkCmdBeginDebugUtilsLabelEXT g_realBegin = nullptr;
PFN_vkCmdEndDebugUtilsLabelEXT g_realEnd = nullptr;

VKAPI_ATTR void VKAPI_CALL countingBegin(VkCommandBuffer commandBuffer, const VkDebugUtilsLabelEXT* label) {
    g_labelLog.begun.push_back(label->pLabelName != nullptr ? label->pLabelName : "");
    g_labelLog.depthAtBegin.push_back(g_labelLog.depth);
    g_labelLog.deepest = std::max(g_labelLog.deepest, ++g_labelLog.depth);
    if (g_realBegin != nullptr) g_realBegin(commandBuffer, label);
}
VKAPI_ATTR void VKAPI_CALL countingEnd(VkCommandBuffer commandBuffer) {
    ++g_labelLog.ends;
    if (g_labelLog.depth == 0) ++g_labelLog.unmatchedEnds;
    else --g_labelLog.depth;
    if (g_realEnd != nullptr) g_realEnd(commandBuffer);
}

size_t labelIndex(const std::string& name) {
    for (size_t i = 0; i < g_labelLog.begun.size(); ++i) {
        if (g_labelLog.begun[i] == name) return i;
    }
    return std::string::npos;
}

void testEveryLabelRegionOfAFrameIsClosedAndNamed(DeviceFixture& f, FrameHarness& h) {
    // The validation layers do not call an unclosed label region an error (a region may span command buffers), so the nesting
    // is checked here, by counting what the renderer records. Through the real functions where the instance has them, and
    // through counters alone where it does not, so the check runs on every build. A scene with a casting sun and a drawn
    // quad has cascades, the scene pass, the post-process chain and the ImGui pass; the point and spot passes are labelled by
    // the same construct and are not in this scene.
    h.ResetScene();
    entt::registry& registry = h.Registry();
    displayEncodedScene(registry, glm::vec3(0.0f));
    addQuad(registry, glm::vec2(1.0f, 1.0f), glm::vec2(1.0f, 1.0f), flatColor(glm::vec3(1.0f, 0.0f, 0.0f)));
    // A lit cube that casts, under a casting sun: the cascades have something to draw.
    const auto cube = registry.create();
    registry.emplace<TransformComponent>(cube);
    registry.emplace<MeshComponent>(cube).primitiveType = "Cube";
    registry.emplace<MaterialComponent>(cube);
    registry.emplace<RenderableComponent>(cube).castsShadow = true;
    const auto sun = registry.create();
    registry.emplace<TransformComponent>(sun);
    registry.emplace<LightComponent>(sun).castsShadow = true;
    VulkanRenderer& renderer = h.Renderer();

    const DebugLabels::Functions real = DebugLabels::Load(f.context->GetInstance(), f.context->HasDebugUtils());
    g_realBegin = real.begin;
    g_realEnd = real.end;
    DebugLabels::Functions counting;
    counting.begin = &countingBegin;
    counting.end = &countingEnd;
    renderer.UseDebugLabelFunctions(counting);
    g_labelLog = LabelLog{};

    // A world shape each frame (the renderer consumes and clears them), which is drawn inside the scene pass under its own label.
    for (int frame = 0; frame < 3; ++frame) {
        h.Shapes().AddLine(glm::vec3(-1.0f, -1.0f, 0.0f), glm::vec3(1.0f, 1.0f, 0.0f), glm::vec4(1.0f));
        h.Render(sceneCamera(), 1);
    }

    CHECK_MSG(!g_labelLog.begun.empty(), "a frame with labels on records some");
    CHECK_EQ(static_cast<int>(g_labelLog.begun.size()), g_labelLog.ends);
    CHECK_MSG(g_labelLog.depth == 0, "every region is closed: " + std::to_string(g_labelLog.depth) + " still open");
    CHECK_MSG(g_labelLog.unmatchedEnds == 0, "no end without its begin");
    CHECK_MSG(g_labelLog.deepest >= 2 && labelIndex("World shapes") != std::string::npos,
              "regions nest (the world shapes inside the scene): deepest " + std::to_string(g_labelLog.deepest));

    // Closed WHEN THEY SHOULD BE, not only closed by the end: the scene's region must be over before the post-process chain's
    // begins (a region closed late, or after the command buffer ended, would still balance the counts).
    const auto depthWhenBegun = [&](const std::string& name) {
        const size_t at = labelIndex(name);
        return at == std::string::npos ? -1 : g_labelLog.depthAtBegin[at];
    };
    CHECK_MSG(depthWhenBegun("Scene") == 0 && depthWhenBegun("Bloom and composite") == 0 && depthWhenBegun("ImGui") == 0,
              "the scene, the post-process chain and the ImGui pass are each recorded with no region open: " +
                  std::to_string(depthWhenBegun("Scene")) + " " + std::to_string(depthWhenBegun("Bloom and composite")) + " " +
                  std::to_string(depthWhenBegun("ImGui")));
    CHECK_MSG(depthWhenBegun("World shapes") == 1, "and the world shapes inside the scene's region");

    // The passes a person opening a capture looks for, in the order they are recorded.
    const size_t scene = labelIndex("Scene");
    const size_t post = labelIndex("Bloom and composite");
    const size_t imgui = labelIndex("ImGui");
    CHECK_MSG(scene != std::string::npos && post != std::string::npos && imgui != std::string::npos,
              "Scene, Bloom and composite and ImGui are all named");
    CHECK_MSG(scene < post && post < imgui, "and recorded in that order");
    // A cascade whose depth pass is cached (nothing changed in its frustum) is not recorded and not labelled, so which cascades
    // appear is the cache's business; that some do, and before the scene, is the claim.
    std::string recorded;
    size_t firstCascade = std::string::npos;
    for (size_t i = 0; i < g_labelLog.begun.size(); ++i) {
        recorded += "[" + g_labelLog.begun[i] + "]";
        if (firstCascade == std::string::npos && g_labelLog.begun[i].rfind("Shadow cascade ", 0) == 0) firstCascade = i;
    }
    CHECK_MSG(firstCascade != std::string::npos && firstCascade < scene,
              "a casting sun has a cascade named, before the scene; recorded: " + recorded);

    // Back to the instance's own, and off.
    renderer.SetDebugLabels(false);
    g_realBegin = nullptr;
    g_realEnd = nullptr;
}

void testGpuTimersAreOffUntilAskedAndReadTwoFramesLate(FrameHarness& h) {
    // The renderer's timestamp queries, through the real DrawFrame. Off by default: no timer, no query pool, no timings. Asked
    // for, each frame stamps six points between its passes into its slot's pool, and the read at the top of a frame is of the
    // frame two before it (the in-flight fence just waited on is that frame's), so the first two frames read nothing.
    // The values are software time on lavapipe and say nothing about a GPU; what is checked is the plumbing: finite, not
    // negative, the total the sum of its parts, the frame numbers consecutive and two behind.
    h.ResetScene();
    entt::registry& registry = h.Registry();
    displayEncodedScene(registry, glm::vec3(0.0f));
    addQuad(registry, glm::vec2(1.0f, 1.0f), glm::vec2(1.0f, 1.0f), flatColor(glm::vec3(1.0f, 0.0f, 0.0f)));
    VulkanRenderer& renderer = h.Renderer();

    CHECK_MSG(!renderer.GpuTimersActive(), "no timer exists until it is asked for");
    h.Render(sceneCamera(), 3);
    CHECK_MSG(!renderer.GetGpuTimings().valid, "and with none a frame carries no timing");

    renderer.SetGpuTimers(true);
    if (!renderer.GpuTimersActive()) {
        std::printf("test_gpupass: GPU timers NOT CHECKED on this device: %s\n", renderer.GpuTimersUnavailableReason().c_str());
        CHECK_MSG(!renderer.GpuTimersUnavailableReason().empty(), "a device that cannot time says why");
        return;
    }
    CHECK_MSG(renderer.GpuTimersUnavailableReason().empty(), "an active timer has nothing to excuse");

    std::vector<GpuTimings> read;
    for (int i = 0; i < 7; ++i) {
        h.Render(sceneCamera(), 1);
        read.push_back(renderer.GetGpuTimings());
    }
    CHECK_MSG(!read[0].valid && !read[1].valid, "the first two frames after asking read nothing: nothing was stamped two frames ago");
    for (size_t i = 2; i < read.size(); ++i) {
        const GpuTimings& timings = read[i];
        CHECK_MSG(timings.valid, "frame " + std::to_string(i) + " read the frame two before it");
        if (!timings.valid) continue;
        float sum = 0.0f;
        for (size_t zone = 0; zone + 1 < kGpuZoneCount; ++zone) {
            CHECK_MSG(std::isfinite(timings.ms[zone]) && timings.ms[zone] >= 0.0f,
                      std::string(GpuZoneName(static_cast<GpuZone>(zone))) + " is a finite time that is not negative");
            sum += timings.ms[zone];
        }
        const float total = timings.ms[static_cast<size_t>(GpuZone::Total)];
        CHECK_MSG(total > 0.0f && std::fabs(total - sum) <= 1.0e-3f + 1.0e-3f * total,
                  "the total is the sum of the five zones: " + std::to_string(total) + " against " + std::to_string(sum));
        if (i > 2) CHECK_EQ(timings.frame, read[i - 1].frame + 1);
    }
    CHECK_MSG(read.back().frame + 2 == renderer.m_absoluteFrame,
              "a read is of the frame two before: " + std::to_string(read.back().frame) + " when frame " +
                  std::to_string(renderer.m_absoluteFrame) + " was drawn");

    renderer.SetGpuTimers(false);
    CHECK_MSG(!renderer.GpuTimersActive(), "turned off again, the pools are gone");
    h.Render(sceneCamera(), 1);
    CHECK_MSG(!renderer.GetGpuTimings().valid, "and nothing is read");
}

void testDebugLabelsChangeNoPixelAndNeedTheExtension(DeviceFixture& f, FrameHarness& h) {
    // Labels are for a capture tool: every pass in a frame is bracketed with a name, and a frame that carries them is the
    // frame without them, pixel for pixel. Under the validation layers an end with no begin, or a label recorded where one
    // may not be, is a validation ERROR that the suite's closing check counts (a region left open is not one: the next case
    // counts that). Where the instance has no
    // VK_EXT_debug_utils the request is refused rather than calling a function that is not there.
    h.ResetScene();
    entt::registry& registry = h.Registry();
    displayEncodedScene(registry, glm::vec3(0.0f));
    addQuad(registry, glm::vec2(1.0f, 1.0f), glm::vec2(1.0f, 1.0f), flatColor(glm::vec3(1.0f, 0.0f, 0.0f)));
    VulkanRenderer& renderer = h.Renderer();

    renderer.SetDebugLabels(false);
    CHECK_MSG(!renderer.DebugLabelsActive(), "labels are off when they are turned off");
    h.Render(sceneCamera());
    const Image8 plain = h.Composited();

    renderer.SetDebugLabels(true);
    if (!f.context->HasDebugUtils()) {
        CHECK_MSG(!renderer.DebugLabelsActive(), "an instance without VK_EXT_debug_utils cannot label, and says no");
        std::printf("test_gpupass: debug labels NOT CHECKED here: this instance has no VK_EXT_debug_utils (a build with the "
                    "validation layers on has it, and SUPERSONIC_TEST_DEBUG_LABELS=1 asks for it)\n");
        return;
    }
    CHECK_MSG(renderer.DebugLabelsActive(), "with the extension on the instance the labels are on");
    h.Render(sceneCamera(), 2);
    const Image8 labelled = h.Composited();
    const ImageDiff diff = DiffImages(plain, labelled);
    CHECK_MSG(diff.differing == 0, "a frame with labels is the frame without them: " + std::to_string(diff.differing) +
                                       " pixel(s) differ");
    renderer.SetDebugLabels(false);
}

std::vector<std::pair<vk::ObjectType, std::string>> g_objectNames;
std::map<uint64_t, std::string> g_lastNameOfObject;   // by handle: what a capture reads

VKAPI_ATTR VkResult VKAPI_CALL recordObjectName(VkDevice, const VkDebugUtilsObjectNameInfoEXT* info) {
    g_objectNames.emplace_back(static_cast<vk::ObjectType>(info->objectType), info->pObjectName != nullptr ? info->pObjectName : "");
    g_lastNameOfObject[info->objectHandle] = g_objectNames.back().second;
    return VK_SUCCESS;
}

void testTheImagesAndBuffersHaveNamesForACapture(DeviceFixture& f) {
    // S28's residual of the roadmap's F1: a capture's resource list reads "Scene depth" and "primitive:Cube vertices", not handles. The
    // device's naming function is replaced by one that records, before the renderer makes anything.
    const PFN_vkSetDebugUtilsObjectNameEXT was = f.device->UseObjectNameFunction(&recordObjectName);
    g_objectNames.clear();
    g_lastNameOfObject.clear();
    uint64_t uiImage = 0;
    // What a capture calls the image of a texture replaced in place, after the replace.
    std::string replaced = "<not made>";
    try {
        FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e4, /*sceneReadable*/ false);
        entt::registry& registry = h.Registry();
        displayEncodedScene(registry, glm::vec3(0.0f));
        MaterialComponent textured;
        textured.albedoTexturePath = "assets/textures/uv_grid.png";
        const entt::entity cube = addQuad(registry, glm::vec2(0.0f), glm::vec2(1.0f), textured);
        registry.get<MeshComponent>(cube).primitiveType = "Cube";
        for (const LightType kind : {LightType::Directional, LightType::Point, LightType::Spot}) {
            const entt::entity lamp = registry.create();
            registry.emplace<TransformComponent>(lamp).position = glm::vec3(0.0f, 0.0f, 4.0f);
            LightComponent& light = registry.emplace<LightComponent>(lamp);
            light.type = static_cast<int>(kind);
            light.direction = glm::vec3(0.0f, 0.0f, kind == LightType::Directional ? 1.0f : -1.0f);
            light.intensity = 1.0f;
            light.range = 30.0f;
            light.castsShadow = true;
        }
        const std::vector<uint8_t> white(16, 255);
        uiImage = h.Renderer().GetUIImageStore().Create(white.data(), 2, 2);
        h.Shapes().AddLine(glm::vec3(-1.0f, -1.0f, 0.0f), glm::vec3(1.0f, 1.0f, 0.0f), glm::vec4(1.0f));
        h.Render(sceneCamera(), 2);

        // A game's generated picture (a fog-of-war overlay): made once, then written again in place.
        TextureRegistry& textures = h.Renderer().GetTextureRegistry();
        const std::vector<uint8_t> grey(64, 128);
        const uint32_t fog = textures.UploadRGBA("data:probe/fog-of-war", white.data(), 2, 2, false);
        CHECK(textures.ReplaceRGBA(fog, grey.data(), 4, 4, false));
        if (const VulkanImage* image = textures.ImageOf(fog)) {
            replaced = g_lastNameOfObject[reinterpret_cast<uint64_t>(static_cast<VkImage>(image->GetImage()))];
        }
    } catch (...) {
        f.device->UseObjectNameFunction(was);
        throw;
    }
    f.device->UseObjectNameFunction(was);

    const auto named = [](vk::ObjectType type, const std::string& part) {
        return std::any_of(g_objectNames.begin(), g_objectNames.end(),
                           [&](const auto& object) { return object.first == type && object.second.find(part) != std::string::npos; });
    };
    std::string all;
    for (const auto& object : g_objectNames) all += "[" + object.second + "]";
    for (const std::string& image : {std::string("Scene color"), std::string("Scene depth"), std::string("Scene resolve"),
                                     std::string("Bloom bright"), std::string("Bloom blur"), std::string("Composite output"),
                                     std::string("Shadow cascades"), std::string("Shadow spot maps"), std::string("Shadow point cube 0"),
                                     std::string("Environment irradiance"), std::string("Environment prefiltered"),
                                     std::string("assets/textures/uv_grid.png"), "UI image " + std::to_string(uiImage)}) {
        CHECK_MSG(named(vk::ObjectType::eImage, image), "an image called " + image + "; named: " + all);
    }
    for (const char* buffer : {"Frame uniforms 0", "Frame uniforms 1", "Joint palette 0", "Instances 0", "UV transforms 0", "Lights 0",
                               "Cluster ranges 0", "Light indices 0", "2D lights 0", "2D shadows 0", "World shape vertices",
                               "primitive:Cube vertices", "primitive:Cube indices"}) {
        CHECK_MSG(named(vk::ObjectType::eBuffer, buffer), std::string("a buffer called ") + buffer + "; named: " + all);
    }
    CHECK_MSG(replaced == "data:probe/fog-of-war", "a texture replaced in place keeps its key as its name: " + replaced);
    CHECK_MSG(std::none_of(g_objectNames.begin(), g_objectNames.end(), [](const auto& object) { return object.second.empty(); }),
              "no object is given an empty name");
}

void testAnHdrValueAboveWhiteReachesTheSceneTarget(DeviceFixture& f, vk::SampleCountFlagBits samples) {
    // A surface of radiance 3.0 leaves a channel of at least 2.9 in the scene target, which is RGBA16F:
    // a range above 1.0 survives to the image bloom and the tone map read. The first check that can see
    // it - an 8-bit picture is the tone map's output, and says only that something bright was there.
    const std::string label = samples == vk::SampleCountFlagBits::e1 ? "1x" : "4x";
    FrameHarness h(f, kSize, kSize, samples, /*sceneReadable*/ false);
    if (samples != vk::SampleCountFlagBits::e1) {
        CHECK_MSG(h.Offscreen().GetSampleCount() == samples,
                  label + ": the device offers this sample count (lavapipe and every desktop GPU have 4x)");
    }

    // THE DEFAULT IS NOT READABLE, at either creation site of the image: the one the single-sample target
    // draws into and the one a multisampled target resolves into. A phone's image keeps exactly today's usage.
    const vk::ImageUsageFlags before = h.Offscreen().GetSceneImageUsage();
    CHECK_MSG(!(before & vk::ImageUsageFlagBits::eTransferSrc),
              label + ": a scene image made without SetSceneReadable has no transfer-src usage");
    CHECK_MSG(static_cast<bool>(before & vk::ImageUsageFlagBits::eSampled),
              label + ": and is still sampled, which is what bloom reads it for");
    h.Offscreen().SetSceneReadable(true);
    const vk::ImageUsageFlags after = h.Offscreen().GetSceneImageUsage();
    CHECK_MSG(static_cast<bool>(after & vk::ImageUsageFlagBits::eTransferSrc),
              label + ": SetSceneReadable(true) adds it");
    CHECK_MSG(static_cast<bool>(after & vk::ImageUsageFlagBits::eSampled), label + ": and keeps the rest");
    h.Offscreen().SetSceneReadable(false);
    CHECK_MSG(!(h.Offscreen().GetSceneImageUsage() & vk::ImageUsageFlagBits::eTransferSrc),
              label + ": and (false) takes it away again");
    h.Offscreen().SetSceneReadable(true);

    entt::registry& registry = h.Registry();
    linearScene(registry);
    // 1.0 on the left (white), 3.0 on the right: the pair shows the tone map's compression too.
    addQuad(registry, glm::vec2(-1.0f, 0.0f), glm::vec2(1.5f, 1.5f), flatColor(glm::vec3(1.0f)));
    addQuad(registry, glm::vec2(1.0f, 0.0f), glm::vec2(1.5f, 1.5f), flatColor(glm::vec3(3.0f)));
    h.Render(sceneCamera());

    const ImageF scene = h.SceneHdr();
    const uint32_t y = kSize / 2;
    const uint32_t leftX = 16;    // world -1
    const uint32_t rightX = 48;   // world +1
    std::printf("  hdr %s: the 3.0 surface reads (%g, %g, %g) in the scene target, the 1.0 one (%g, %g, %g)\n", label.c_str(),
                scene.At(rightX, y, 0), scene.At(rightX, y, 1), scene.At(rightX, y, 2), scene.At(leftX, y, 0),
                scene.At(leftX, y, 1), scene.At(leftX, y, 2));
    for (uint32_t c = 0; c < 3; ++c) {
        CHECK_MSG(scene.At(rightX, y, c) >= 2.9f,
                  label + ": the 3.0 surface reads " + std::to_string(scene.At(rightX, y, c)) + " in channel " +
                      std::to_string(c) + " of the scene target, at least 2.9");
        CHECK_MSG(scene.At(rightX, y, c) <= 3.1f, label + ": and not more than it was drawn at");
        CHECK_MSG(std::fabs(scene.At(leftX, y, c) - 1.0f) <= 0.01f,
                  label + ": the white one beside it reads 1.0, read " + std::to_string(scene.At(leftX, y, c)));
    }

    // And the composite is not clipped to one value in a way that hides the difference: 3.0 and 1.0 are
    // different pictures after the tone map, though not by anything like a factor of three.
    const Image8 picture = h.Composited();
    CHECK_MSG(picture.At(rightX, y, 1) > picture.At(leftX, y, 1) &&
                  picture.At(rightX, y, 1) - picture.At(leftX, y, 1) >= 8,
              label + ": the composite tells the two apart: " + describePixel(picture, leftX, y) + " against " +
                  describePixel(picture, rightX, y));

    // A lit surface that EMITS 3.0 reaches the same range through the physically based path, which the compact
    // set (no lit surface) does not have.
    if (!f.device->UsesCompactSceneSet()) {
        h.ResetScene();
        linearScene(registry);
        MaterialComponent emitter;
        emitter.albedoColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        emitter.emissiveColor = glm::vec3(1.0f);
        emitter.emissiveStrength = 3.0f;
        addQuad(registry, glm::vec2(0.0f), glm::vec2(2.0f, 2.0f), emitter);
        h.Render(sceneCamera());
        const ImageF lit = h.SceneHdr();
        CHECK_MSG(lit.At(32, 32, 0) >= 2.9f && lit.At(32, 32, 1) >= 2.9f && lit.At(32, 32, 2) >= 2.9f,
                  label + ": an emissive surface of strength 3.0 reads " + std::to_string(lit.At(32, 32, 0)) + "," +
                      std::to_string(lit.At(32, 32, 1)) + "," + std::to_string(lit.At(32, 32, 2)) +
                      " in the scene target");
    }
}

// ---- BloomPass on a known picture -------------------------------------------------
//
// The post chain driven on its own: an RGBA16F image the test writes, BloomPass over it through a clamped linear sampler at one texel a pixel (so the sample
// is the texel), and the picture it writes read back and held to the CPU twin of the three shaders (renderer/CompositeMath.hpp). No scene and no renderer are
// involved, so a later change to the chain is compared with the same arithmetic. A comparison with a UNORM byte is within one level, because a driver may
// round either way (bloom_composite.frag records one that did), except where the value has no fraction to round.

// The smallest half float that is not below `value` (finite, not negative). HalfToFloat rises with the bit pattern over the positive ones, so a search finds it.
uint16_t halfAtOrAbove(float value) {
    uint16_t low = 0, high = 0x7BFF;   // 65504, the largest finite half
    while (low < high) {
        const uint16_t mid = static_cast<uint16_t>((low + high) / 2);
        if (HalfToFloat(mid) < value) low = static_cast<uint16_t>(mid + 1);
        else high = mid;
    }
    return low;
}

uint16_t halfNearest(float value) {
    const uint16_t above = halfAtOrAbove(value);
    if (above == 0) return above;
    const uint16_t below = static_cast<uint16_t>(above - 1);
    return HalfToFloat(above) - value <= value - HalfToFloat(below) ? above : below;
}

// What the image holds: the halves, four a pixel, row 0 on top. The twin is fed these, not the ramp the halves were made from.
struct KnownPicture {
    uint32_t width;
    uint32_t height;
    std::vector<uint16_t> halves;

    KnownPicture(uint32_t w, uint32_t h) : width(w), height(h), halves(static_cast<size_t>(w) * h * 4, 0) {}

    void Set(uint32_t x, uint32_t y, uint16_t r, uint16_t g, uint16_t b) {
        const size_t at = (static_cast<size_t>(y) * width + x) * 4;
        halves[at] = r;
        halves[at + 1] = g;
        halves[at + 2] = b;
        halves[at + 3] = halfAtOrAbove(1.0f);
    }

    glm::vec3 At(uint32_t x, uint32_t y) const {
        const size_t at = (static_cast<size_t>(y) * width + x) * 4;
        return glm::vec3(HalfToFloat(halves[at]), HalfToFloat(halves[at + 1]), HalfToFloat(halves[at + 2]));
    }
};

// `scene` uploaded as the RGBA16F image a BloomPass reads, with the clamped linear sampler it is read through.
std::unique_ptr<VulkanImage> uploadedScene(DeviceFixture& f, const KnownPicture& scene) {
    auto image = std::make_unique<VulkanImage>(*f.device, scene.width, scene.height, vk::Format::eR16G16B16A16Sfloat,
                                               vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
                                               vk::ImageAspectFlagBits::eColor);
    image->CreateSampler(vk::Filter::eLinear, vk::SamplerAddressMode::eClampToEdge);
    const vk::DeviceSize bytes = scene.halves.size() * sizeof(uint16_t);
    VulkanBuffer staging(f.device->GetAllocator(), bytes, vk::BufferUsageFlagBits::eTransferSrc, VMA_MEMORY_USAGE_CPU_ONLY);
    staging.UploadData(scene.halves.data(), bytes);
    vk::BufferImageCopy region{};
    region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    region.imageExtent = vk::Extent3D{scene.width, scene.height, 1};
    VulkanImage::UploadLayeredImage(*f.device, f.pool, staging.GetBuffer(), image->GetImage(), 1, 1, {region});
    return image;
}

Image8 readPost(DeviceFixture& f, const BloomPass& bloom, uint32_t width, uint32_t height) {
    return ToRgba8(ReadImage(f, bloom.GetOutputImage(), BloomPass::kOutputFormat, width, height, vk::ImageLayout::eShaderReadOnlyOptimal),
                   width, height);
}

// The picture BloomPass writes over `scene` with `settings`: the scene image uploaded, the chain recorded once, the output image read back.
// `singleSampled` is what the pass is built for (FXAA's image and row exist only then).
Image8 postChainOf(DeviceFixture& f, const KnownPicture& scene, const BloomPass::Settings& settings, bool singleSampled = false) {
    const std::unique_ptr<VulkanImage> image = uploadedScene(f, scene);
    BloomPass bloom(*f.device, scene.width, scene.height, image->GetImageView(), image->GetSampler(), nullptr, singleSampled);
    bloom.SetSettings(settings);
    OneShot(f, [&](vk::CommandBuffer cmd) { bloom.Record(cmd); });
    return readPost(f, bloom, scene.width, scene.height);
}

// What the twin writes over `scene`, with the same bloom under every pixel: Composite(scene, bloom, value), alpha 255.
Image8 twinOfChain(const KnownPicture& scene, const glm::vec3& bloom, const BloomPass::Settings& settings) {
    const glm::vec4 value = BloomPass::CompositeValue(settings);
    Image8 out{scene.width, scene.height, 4, std::vector<uint8_t>(static_cast<size_t>(scene.width) * scene.height * 4, 255)};
    for (uint32_t y = 0; y < scene.height; ++y) {
        for (uint32_t x = 0; x < scene.width; ++x) {
            const glm::vec3 color = CompositeMath::Composite(scene.At(x, y), bloom, value);
            for (uint32_t c = 0; c < 3; ++c) out.data[(static_cast<size_t>(y) * scene.width + x) * 4 + c] = CompositeMath::ToUnorm8(color[static_cast<int>(c)]);
        }
    }
    return out;
}

// Settings with no bloom to add, for the cases that hold the composite alone.
BloomPass::Settings compositeOnly(RenderSettings::SceneEncoding encoding, float exposure = 1.0f) {
    BloomPass::Settings settings{};
    settings.intensity = 0.0f;
    settings.encoding = encoding;
    settings.exposure = exposure;
    return settings;
}

void testTheCompositeAgreesWithItsCpuTwin(DeviceFixture& f) {
    constexpr uint32_t kSide = 16;   // 256 pixels, one level each
    KnownPicture radiance(kSide, kSide);   // what a linear scene holds: 0 to 2, 0 to 4 falling, 0 to a quarter (the steep end of the encode)
    KnownPicture levels(kSide, kSide);     // the smallest half not below k/255, for every k in each channel
    Image8 exact{kSide, kSide, 4, std::vector<uint8_t>(kSide * kSide * 4, 255)};
    int truncates = 0;
    for (uint32_t i = 0; i < kSide * kSide; ++i) {
        const float t = static_cast<float>(i) / 255.0f;
        radiance.Set(i % kSide, i / kSide, halfNearest(t * 2.0f), halfNearest((1.0f - t) * 4.0f), halfNearest(t * 0.25f));
        const uint32_t k[3] = {i, 255u - i, (i * 7u) % 256u};
        levels.Set(i % kSide, i / kSide, halfAtOrAbove(k[0] / 255.0f), halfAtOrAbove(k[1] / 255.0f), halfAtOrAbove(k[2] / 255.0f));
        for (uint32_t c = 0; c < 3; ++c) {
            exact.data[i * 4 + c] = static_cast<uint8_t>(k[c]);
            // What makes the exact case exact: both ways of converting the float to a byte give k.
            const float held = levels.At(i % kSide, i / kSide)[static_cast<int>(c)] * 255.0f;
            if (static_cast<uint32_t>(std::lround(held)) != k[c] || static_cast<uint32_t>(std::floor(held)) != k[c]) ++truncates;
        }
    }
    CHECK_EQ(truncates, 0);

    const auto holds = [&](const char* name, const Image8& picture, const Image8& oracle, double tolerance) {
        const ImageDiff diff = DiffImages(oracle, picture, tolerance);
        CHECK_MSG(diff.Identical(), std::string(name) + ": " + diff.Describe());
        std::printf("  post chain %s: largest difference from the twin %g\n", name, diff.maxDelta);
    };

    using Encoding = RenderSettings::SceneEncoding;
    for (const Encoding encoding : {Encoding::LinearHdr, Encoding::LinearNoToneMap}) {
        const bool tone = encoding == Encoding::LinearHdr;
        const BloomPass::Settings settings = compositeOnly(encoding);
        holds(tone ? "LinearHdr ramp" : "LinearNoToneMap ramp", postChainOf(f, radiance, settings), twinOfChain(radiance, glm::vec3(0.0f), settings), 1.0);
        // The same ramp with a tenth more exposure is the twin's at 1.1: the twin scales by the exposure as the shader does.
        const BloomPass::Settings raised = compositeOnly(encoding, 1.1f);
        const Image8 exposed = postChainOf(f, radiance, raised);
        holds(tone ? "LinearHdr ramp at exposure 1.1" : "LinearNoToneMap ramp at exposure 1.1", exposed, twinOfChain(radiance, glm::vec3(0.0f), raised), 1.0);
        // The control: and it must NOT be the twin's at 1.0, by more than the tolerance it was held to.
        const ImageDiff control = DiffImages(twinOfChain(radiance, glm::vec3(0.0f), settings), exposed, 1.0);
        CHECK_MSG(!control.Identical(), std::string("control: an exposure of 1.1 against the twin at 1.0 differs: ") + control.Describe());
        std::printf("  post chain control (%s, exposure 1.1 against 1.0): largest difference %g\n", tone ? "LinearHdr" : "LinearNoToneMap",
                    control.maxDelta);
    }

    // Each of the three with a picture that must NOT be it, by more than the tolerance it is held to: a tenth more exposure, and no quantise step at all.
    const auto differs = [&](const char* name, const Image8& picture, const Image8& oracle, double tolerance) {
        const ImageDiff diff = DiffImages(oracle, picture, tolerance);
        CHECK_MSG(!diff.Identical(), std::string("control: ") + name + " differs: " + diff.Describe());
        std::printf("  post chain control (%s): largest difference %g\n", name, diff.maxDelta);
    };

    BloomPass::Settings display = compositeOnly(Encoding::DisplayEncoded);
    holds("DisplayEncoded levels, exact", postChainOf(f, levels, display), exact, 0.0);
    display.exposure = 1.1f;
    differs("DisplayEncoded, exposure 1.1 against the levels", postChainOf(f, levels, display), exact, 0.0);
    display.exposure = 0.5f;
    const Image8 halfTwin = twinOfChain(levels, glm::vec3(0.0f), display);
    holds("DisplayEncoded levels at half exposure", postChainOf(f, levels, display), halfTwin, 1.0);
    display.exposure = 0.55f;
    differs("DisplayEncoded, exposure 0.55 against half", postChainOf(f, levels, display), halfTwin, 1.0);
    display.exposure = 1.0f;
    const Image8 unquantised = postChainOf(f, levels, display);
    display.quantize = RenderSettings::OutputQuantize::Rgb565;
    const Image8 quantisedTwin = twinOfChain(levels, glm::vec3(0.0f), display);
    holds("DisplayEncoded levels to 5/6/5, exact", postChainOf(f, levels, display), quantisedTwin, 0.0);
    differs("DisplayEncoded, unquantised against 5/6/5", unquantised, quantisedTwin, 0.0);
}

void testTheBloomChainAddsWhatTheTwinSays(DeviceFixture& f) {
    // A uniform picture stays uniform through both blurs, so the whole chain has a closed form: what the bright pass keeps of it, times the sum of the
    // blur's weights once for each direction.
    KnownPicture flat(32, 32);
    for (uint32_t y = 0; y < flat.height; ++y) {
        for (uint32_t x = 0; x < flat.width; ++x) {
            const uint16_t four = halfAtOrAbove(4.0f);
            flat.Set(x, y, four, four, four);
        }
    }
    BloomPass::Settings settings{};   // the engine's own threshold 1, knee 0.5, intensity 0.55, LinearHdr
    const float sum = CompositeMath::BlurWeightSum();
    const auto bloomOf = [&](const KnownPicture& scene, float softKnee) {
        return CompositeMath::BrightPass(scene.At(0, 0), settings.threshold, softKnee) * sum * sum;
    };
    const glm::vec3 bloom = bloomOf(flat, settings.softKnee);

    const Image8 picture = postChainOf(f, flat, settings);
    const ImageDiff diff = DiffImages(twinOfChain(flat, bloom, settings), picture, 2.0);
    CHECK_MSG(diff.Identical(), "a flat 4.0 blooms as the closed form says: " + diff.Describe());
    // And the bloom term is what the two tolerances leave room to see: without it the picture is about six levels darker, so a chain that did not run fails.
    const ImageDiff without = DiffImages(twinOfChain(flat, glm::vec3(0.0f), settings), picture, 2.0);
    CHECK_MSG(!without.Identical(), "control: the picture is not the one with no bloom: " + without.Describe());
    std::printf("  post chain bloom: %s from the closed form; without the bloom term the twin is %g levels away\n",
                describePixel(picture, 16, 16).c_str(), without.maxDelta);

    // A 4.0 is so far above the threshold that the knee barely counts there, so a bright pass pushed the wrong threshold or knee still read within those two
    // levels. A flat 1.0 is exactly the threshold, where only the knee keeps anything: held to one level, with the bloom and the knee each worth about three.
    KnownPicture atThreshold(32, 32);
    for (uint32_t y = 0; y < atThreshold.height; ++y) {
        for (uint32_t x = 0; x < atThreshold.width; ++x) {
            const uint16_t one = halfAtOrAbove(1.0f);
            atThreshold.Set(x, y, one, one, one);
        }
    }
    const Image8 kneePicture = postChainOf(f, atThreshold, settings);
    const ImageDiff kneeDiff = DiffImages(twinOfChain(atThreshold, bloomOf(atThreshold, settings.softKnee), settings), kneePicture, 1.0);
    CHECK_MSG(kneeDiff.Identical(), "a flat 1.0 blooms by the knee as the closed form says: " + kneeDiff.Describe());
    const ImageDiff noBloom = DiffImages(twinOfChain(atThreshold, glm::vec3(0.0f), settings), kneePicture, 1.0);
    CHECK_MSG(!noBloom.Identical(), "control: the picture is not the one with no bloom: " + noBloom.Describe());
    const ImageDiff noKnee = DiffImages(twinOfChain(atThreshold, bloomOf(atThreshold, 0.0f), settings), kneePicture, 1.0);
    CHECK_MSG(!noKnee.Identical(), "control: the picture is not the one of a bright pass with no knee: " + noKnee.Describe());
    std::printf("  post chain bloom at the threshold: %s from the closed form; without the bloom %g levels away, without the knee %g\n",
                describePixel(kneePicture, 16, 16).c_str(), noBloom.maxDelta, noKnee.maxDelta);
}

// Which passes a frame records. A chain that records its bright and blur passes where the plan leaves them out draws the same picture, because the composite
// is sent no bloom to add there, so the pictures above cannot hold this.
void testTheChainRecordsThePassesOfItsPlan(DeviceFixture& f) {
    KnownPicture flat(16, 16);
    VulkanImage image(*f.device, flat.width, flat.height, vk::Format::eR16G16B16A16Sfloat,
                      vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst, vk::ImageAspectFlagBits::eColor);
    image.CreateSampler(vk::Filter::eLinear, vk::SamplerAddressMode::eClampToEdge);
    const vk::DeviceSize bytes = flat.halves.size() * sizeof(uint16_t);
    VulkanBuffer staging(f.device->GetAllocator(), bytes, vk::BufferUsageFlagBits::eTransferSrc, VMA_MEMORY_USAGE_CPU_ONLY);
    staging.UploadData(flat.halves.data(), bytes);
    vk::BufferImageCopy region{};
    region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    region.imageExtent = vk::Extent3D{flat.width, flat.height, 1};
    VulkanImage::UploadLayeredImage(*f.device, f.pool, staging.GetBuffer(), image.GetImage(), 1, 1, {region});

    BloomPass bloom(*f.device, flat.width, flat.height, image.GetImageView(), image.GetSampler());
    std::vector<PostStage> recorded;
    bloom.SetPassObserver([&recorded](PostStage step) { recorded.push_back(step); });

    const std::vector<PostStage> chain{PostStage::Bright, PostStage::BlurAcross, PostStage::BlurDown, PostStage::CompositeWithBloom};
    const std::vector<PostStage> alone{PostStage::CompositeSceneOnly};
    const auto passesOf = [&](const BloomPass::Settings& settings) {
        bloom.SetSettings(settings);
        recorded.clear();
        OneShot(f, [&](vk::CommandBuffer cmd) { bloom.Record(cmd); });
        return recorded;
    };

    BloomPass::Settings settings{};   // the engine's own: LinearHdr with bloom
    CHECK_MSG(passesOf(settings) == chain, "a scene with bloom records the bright pass, the two blurs and the composite with them");
    settings.encoding = RenderSettings::SceneEncoding::DisplayEncoded;
    CHECK_MSG(passesOf(settings) == alone, "a DisplayEncoded scene records the composite alone");
    settings = {};
    settings.intensity = 0.0f;
    CHECK_MSG(passesOf(settings) == alone, "and so does a bloom of exactly nothing");
    // A scene that asks for finishing records the finishing composite in the plain one's place.
    const std::vector<PostStage> finished{PostStage::Bright, PostStage::BlurAcross, PostStage::BlurDown, PostStage::FinishingWithBloom};
    settings = {};
    settings.vignette = 0.5f;
    CHECK_MSG(passesOf(settings) == finished, "a scene with a vignette records the finishing composite");
    settings.intensity = 0.0f;
    CHECK_MSG(passesOf(settings) == std::vector<PostStage>{PostStage::FinishingSceneOnly}, "and without bloom, the finishing composite alone");
    settings = {};
    settings.grade.saturation = 0.5f;
    CHECK_MSG(passesOf(settings) == finished, "a scene with a grade records the finishing composite");
    settings.grade = RenderSettings::Grade{};
    CHECK_MSG(passesOf(settings) == chain, "and an identity grade the plain one");
    // And back, on the same pass: the plan is read at every record and not once.
    CHECK_MSG(passesOf(BloomPass::Settings{}) == chain, "turning the bloom on again records the chain again");
    // FXAA follows the composite only on a pass built for a single-sampled target.
    settings = {};
    settings.fxaa = true;
    CHECK_MSG(passesOf(settings) == chain, "a multisampled target records no FXAA");
    BloomPass single(*f.device, flat.width, flat.height, image.GetImageView(), image.GetSampler(), nullptr, true);
    single.SetPassObserver([&recorded](PostStage step) { recorded.push_back(step); });
    single.SetSettings(settings);
    recorded.clear();
    OneShot(f, [&](vk::CommandBuffer cmd) { single.Record(cmd); });
    CHECK_MSG((recorded == std::vector<PostStage>{PostStage::Bright, PostStage::BlurAcross, PostStage::BlurDown, PostStage::CompositeWithBloom,
                                                  PostStage::Fxaa}),
              "a single-sampled one records it after the composite");
}

// The picture sampled at `uv` as the composite's sampler does it: bilinear between texel centres, clamped to the edge.
glm::vec3 bilinearAt(const KnownPicture& picture, const glm::vec2& uv) {
    const glm::vec2 at = uv * glm::vec2(static_cast<float>(picture.width), static_cast<float>(picture.height)) - glm::vec2(0.5f);
    const glm::vec2 low = glm::floor(at);
    const glm::vec2 blend = at - low;
    const auto texel = [&picture](int x, int y) {
        return picture.At(static_cast<uint32_t>(std::clamp(x, 0, static_cast<int>(picture.width) - 1)),
                          static_cast<uint32_t>(std::clamp(y, 0, static_cast<int>(picture.height) - 1)));
    };
    const int x = static_cast<int>(low.x);
    const int y = static_cast<int>(low.y);
    return glm::mix(glm::mix(texel(x, y), texel(x + 1, y), blend.x), glm::mix(texel(x, y + 1), texel(x + 1, y + 1), blend.x), blend.y);
}

// What the finishing composite writes over `scene` (CompositeMath::CompositeFx), with the same bloom under every pixel; alpha 255.
Image8 twinOfFinishing(const KnownPicture& scene, const glm::vec3& bloom, const BloomPass::Settings& settings) {
    const glm::vec4 value = BloomPass::CompositeValue(settings);
    const glm::vec4 effects = BloomPass::EffectsValue(settings);
    const glm::vec4 finish = BloomPass::FinishValue(settings);
    const BloomPass::GradeValues grade = BloomPass::GradeValue(settings);
    const glm::vec2 size(static_cast<float>(scene.width), static_cast<float>(scene.height));
    Image8 out{scene.width, scene.height, 4, std::vector<uint8_t>(static_cast<size_t>(scene.width) * scene.height * 4, 255)};
    for (uint32_t y = 0; y < scene.height; ++y) {
        for (uint32_t x = 0; x < scene.width; ++x) {
            const glm::vec2 uv = (glm::vec2(static_cast<float>(x), static_cast<float>(y)) + glm::vec2(0.5f)) / size;
            glm::vec3 sampled = scene.At(x, y);
            if (effects.z > 0.0f) {
                const glm::vec2 offset = CompositeMath::AberrationOffset(uv, size, effects.z);
                sampled = glm::vec3(bilinearAt(scene, uv + offset).r, sampled.g, bilinearAt(scene, uv - offset).b);
            }
            const glm::vec3 color =
                CompositeMath::CompositeFx(sampled, bloom, value, effects, finish, uv, x, y, grade.lift, grade.gamma, grade.gain);
            for (uint32_t c = 0; c < 3; ++c) out.data[(static_cast<size_t>(y) * scene.width + x) * 4 + c] = CompositeMath::ToUnorm8(color[static_cast<int>(c)]);
        }
    }
    return out;
}

// The finishing composite (bloom_composite_fx.frag, card S21 B1) against its CPU twin: each operator, the sRGB transfer, the vignette, the grain and the
// aberration, each with a picture that must NOT be it.
void testTheFinishingCompositeAgreesWithItsCpuTwin(DeviceFixture& f) {
    using Encoding = RenderSettings::SceneEncoding;
    using ToneMap = RenderSettings::ToneMap;
    constexpr uint32_t kSide = 16;
    KnownPicture radiance(kSide, kSide);   // 0 to 2, 0 to 4 falling, 0 to a quarter, as the plain composite's case
    for (uint32_t i = 0; i < kSide * kSide; ++i) {
        const float t = static_cast<float>(i) / 255.0f;
        radiance.Set(i % kSide, i / kSide, halfNearest(t * 2.0f), halfNearest((1.0f - t) * 4.0f), halfNearest(t * 0.25f));
    }

    // Held to `settings`' twin within 2 levels, and not to `other`'s.
    const auto holds = [&](const char* name, const KnownPicture& scene, const BloomPass::Settings& settings, const BloomPass::Settings& other) {
        CHECK_MSG(NeedsFinishing(settings), std::string(name) + ": the finishing composite is the one that runs");
        const Image8 picture = postChainOf(f, scene, settings);
        const ImageDiff diff = DiffImages(twinOfFinishing(scene, glm::vec3(0.0f), settings), picture, 2.0);
        CHECK_MSG(diff.Identical(), std::string(name) + ": " + diff.Describe());
        const ImageDiff control = DiffImages(twinOfFinishing(scene, glm::vec3(0.0f), other), picture, 2.0);
        CHECK_MSG(!control.Identical(), std::string("control: ") + name + " is not the other picture: " + control.Describe());
        std::printf("  finishing %s: largest difference from the twin %g; the control %g\n", name, diff.maxDelta, control.maxDelta);
    };

    const BloomPass::Settings plain = compositeOnly(Encoding::LinearHdr);
    BloomPass::Settings settings = plain;
    settings.toneMap = ToneMap::Aces;
    holds("ACES", radiance, settings, plain);
    settings.toneMap = ToneMap::KhronosNeutral;
    holds("Khronos PBR Neutral", radiance, settings, plain);
    settings.toneMap = ToneMap::AgX;
    holds("AgX", radiance, settings, plain);

    settings = plain;
    settings.transfer = RenderSettings::OutputTransfer::Srgb;
    holds("the sRGB transfer", radiance, settings, plain);
    BloomPass::Settings noTone = compositeOnly(Encoding::LinearNoToneMap);
    BloomPass::Settings noToneSrgb = noTone;
    noToneSrgb.transfer = RenderSettings::OutputTransfer::Srgb;
    holds("the sRGB transfer without tone mapping", radiance, noToneSrgb, noTone);

    settings = noTone;
    settings.vignette = 0.6f;
    settings.vignetteSoftness = 0.8f;
    holds("a vignette", radiance, settings, noTone);

    settings = plain;
    settings.grain = 0.1f;
    settings.grainSeed = 1234;
    BloomPass::Settings reseeded = settings;
    reseeded.grainSeed = 1235;
    holds("grain", radiance, settings, reseeded);

    // Red and blue sampled either side of the pixel: a ramp in all three channels alike, so what differs between them is where each was sampled.
    KnownPicture ramp(32, 32);
    for (uint32_t y = 0; y < ramp.height; ++y) {
        for (uint32_t x = 0; x < ramp.width; ++x) {
            const uint16_t level = halfNearest(static_cast<float>(x) / 31.0f);
            ramp.Set(x, y, level, level, level);
        }
    }
    const BloomPass::Settings flatDisplay = compositeOnly(Encoding::DisplayEncoded);
    settings = flatDisplay;
    settings.chromaticAberration = 3.0f;
    holds("chromatic aberration", ramp, settings, flatDisplay);
    const Image8 split = postChainOf(f, ramp, settings);
    CHECK_MSG(split.At(30, 16, 0) > split.At(30, 16, 1) && split.At(30, 16, 1) > split.At(30, 16, 2),
              "at the right, red is sampled further out and blue further in: " + describePixel(split, 30, 16));
    CHECK_MSG(split.At(1, 16, 0) < split.At(1, 16, 1) && split.At(1, 16, 1) < split.At(1, 16, 2),
              "and at the left the other way round: " + describePixel(split, 1, 16));

    // All of them at once, under an exposure that is not 1.
    settings = compositeOnly(Encoding::LinearHdr, 0.8f);
    settings.toneMap = ToneMap::Aces;
    settings.transfer = RenderSettings::OutputTransfer::Srgb;
    settings.vignette = 0.5f;
    settings.grain = 0.05f;
    settings.grainSeed = 77;
    settings.dither = true;
    BloomPass::Settings unvignetted = settings;
    unvignetted.vignette = 0.0f;
    holds("all of them at once", radiance, settings, unvignetted);

    // With bloom: the closed form of the flat picture, through ACES, at half exposure so that the bloom is worth several levels.
    KnownPicture flat(32, 32);
    for (uint32_t y = 0; y < flat.height; ++y) {
        for (uint32_t x = 0; x < flat.width; ++x) {
            const uint16_t two = halfAtOrAbove(2.0f);
            flat.Set(x, y, two, two, two);
        }
    }
    BloomPass::Settings bloomed{};
    bloomed.exposure = 0.5f;
    bloomed.toneMap = ToneMap::Aces;
    const float sum = CompositeMath::BlurWeightSum();
    const glm::vec3 bloom = CompositeMath::BrightPass(flat.At(0, 0), bloomed.threshold, bloomed.softKnee) * sum * sum;
    const Image8 picture = postChainOf(f, flat, bloomed);
    const ImageDiff diff = DiffImages(twinOfFinishing(flat, bloom, bloomed), picture, 2.0);
    CHECK_MSG(diff.Identical(), "a flat 2.0 blooms into the finishing composite: " + diff.Describe());
    const ImageDiff without = DiffImages(twinOfFinishing(flat, glm::vec3(0.0f), bloomed), picture, 2.0);
    CHECK_MSG(!without.Identical(), "control: and not as though there were no bloom: " + without.Describe());
    std::printf("  finishing with bloom: largest difference from the twin %g; without the bloom %g\n", diff.maxDelta, without.maxDelta);

    // Aberration splits the bloom as it splits the scene. A bright square in the middle of black: beside it the scene is black at all three sample points,
    // so only the bloom is there, and it falls with distance from the square. Red is sampled further out and blue further in, so red is below green below
    // blue on either side. A bloom read unsplit would leave the three equal.
    KnownPicture square(32, 32);
    for (uint32_t y = 0; y < square.height; ++y) {
        for (uint32_t x = 0; x < square.width; ++x) {
            const bool inside = x >= 12 && x < 20 && y >= 12 && y < 20;
            const uint16_t level = halfAtOrAbove(inside ? 8.0f : 0.0f);
            square.Set(x, y, level, level, level);
        }
    }
    BloomPass::Settings glow = compositeOnly(Encoding::LinearNoToneMap);
    glow.intensity = 1.0f;
    glow.chromaticAberration = 6.0f;
    BloomPass::Settings unsplit = glow;
    unsplit.chromaticAberration = 0.0f;
    const Image8 splitGlow = postChainOf(f, square, glow);
    const Image8 whole = postChainOf(f, square, unsplit);
    for (const uint32_t x : {7u, 24u}) {
        CHECK_MSG(whole.At(x, 16, 0) == whole.At(x, 16, 2) && whole.At(x, 16, 1) > 8,
                  "control: without aberration the bloom beside the square is grey: " + describePixel(whole, x, 16));
        CHECK_MSG(splitGlow.At(x, 16, 1) > splitGlow.At(x, 16, 0) + 2 && splitGlow.At(x, 16, 2) > splitGlow.At(x, 16, 1) + 2,
                  "aberration splits the bloom too, red below green below blue: " + describePixel(splitGlow, x, 16));
        std::printf("  aberration on bloom at x %u: %s, unsplit %s\n", x, describePixel(splitGlow, x, 16).c_str(), describePixel(whole, x, 16).c_str());
    }
}

// A vignette too small to change a float forces the finishing composite, which then writes what the plain one writes: the two shaders cannot drift apart
// without one of these failing.
void testTheFinishingCompositeWithNothingToAddIsThePlainOne(DeviceFixture& f) {
    using Encoding = RenderSettings::SceneEncoding;
    constexpr uint32_t kSide = 16;
    KnownPicture radiance(kSide, kSide);
    KnownPicture levels(kSide, kSide);
    for (uint32_t i = 0; i < kSide * kSide; ++i) {
        const float t = static_cast<float>(i) / 255.0f;
        radiance.Set(i % kSide, i / kSide, halfNearest(t * 2.0f), halfNearest((1.0f - t) * 4.0f), halfNearest(t * 0.25f));
        levels.Set(i % kSide, i / kSide, halfAtOrAbove(t), halfAtOrAbove(1.0f - t), halfAtOrAbove(static_cast<float>((i * 7u) % 256u) / 255.0f));
    }

    const auto same = [&](const char* name, const KnownPicture& scene, const BloomPass::Settings& settings) {
        BloomPass::Settings forced = settings;
        forced.vignette = 1e-9f;
        CHECK_MSG(!NeedsFinishing(settings) && NeedsFinishing(forced), std::string(name) + ": one is the plain composite and one the finishing one");
        const Image8 plain = postChainOf(f, scene, settings);
        const ImageDiff diff = DiffImages(plain, postChainOf(f, scene, forced), 1.0);
        CHECK_MSG(diff.Identical(), std::string(name) + ": the finishing composite with nothing to add is the plain one: " + diff.Describe());
        BloomPass::Settings visible = settings;
        visible.vignette = 0.5f;
        const ImageDiff control = DiffImages(plain, postChainOf(f, scene, visible), 1.0);
        CHECK_MSG(!control.Identical(), std::string("control: ") + name + " with a vignette that shows is not: " + control.Describe());
        std::printf("  finishing with nothing to add, %s: %g from the plain composite\n", name, diff.maxDelta);
    };

    same("LinearHdr", radiance, compositeOnly(Encoding::LinearHdr, 1.1f));
    same("LinearNoToneMap", radiance, compositeOnly(Encoding::LinearNoToneMap));
    same("DisplayEncoded", levels, compositeOnly(Encoding::DisplayEncoded));
    BloomPass::Settings cut = compositeOnly(Encoding::DisplayEncoded);
    cut.quantize = RenderSettings::OutputQuantize::Rgb565;
    same("DisplayEncoded to 5/6/5", levels, cut);
    KnownPicture flat(32, 32);
    for (uint32_t y = 0; y < flat.height; ++y) {
        for (uint32_t x = 0; x < flat.width; ++x) {
            const uint16_t two = halfAtOrAbove(2.0f);
            flat.Set(x, y, two, two, two);
        }
    }
    same("LinearHdr with bloom", flat, BloomPass::Settings{});
}

// The parametric grade (HK6 stage A) against its CPU twin, in LinearHdr and DisplayEncoded, within one level: every one of the ten numbers away from the
// identity, so that an identity grade, which could not tell a shader that grades from one that does not, is not what is held. The control swaps gamma and
// gain in the twin.
void testTheGradeAgreesWithItsCpuTwin(DeviceFixture& f) {
    using Encoding = RenderSettings::SceneEncoding;
    constexpr uint32_t kSide = 16;
    KnownPicture radiance(kSide, kSide);
    KnownPicture levels(kSide, kSide);
    for (uint32_t i = 0; i < kSide * kSide; ++i) {
        const float t = static_cast<float>(i) / 255.0f;
        radiance.Set(i % kSide, i / kSide, halfNearest(t * 2.0f), halfNearest((1.0f - t) * 4.0f), halfNearest(t * 0.25f));
        levels.Set(i % kSide, i / kSide, halfAtOrAbove(t), halfAtOrAbove(1.0f - t), halfAtOrAbove(static_cast<float>((i * 7u) % 256u) / 255.0f));
    }
    const auto graded = [](BloomPass::Settings settings) {
        settings.grade.lift = {0.08f, -0.04f, 0.12f};
        settings.grade.gamma = {1.6f, 0.9f, 0.7f};
        settings.grade.gain = {0.8f, 1.2f, 0.95f};
        settings.grade.saturation = 1.35f;
        return settings;
    };
    for (const auto& [name, encoding, scene] : {std::tuple<const char*, Encoding, const KnownPicture*>{"LinearHdr", Encoding::LinearHdr, &radiance},
                                                {"DisplayEncoded", Encoding::DisplayEncoded, &levels}}) {
        const BloomPass::Settings plain = compositeOnly(encoding);
        const BloomPass::Settings settings = graded(plain);
        CHECK_MSG(NeedsFinishing(settings), std::string(name) + ": the finishing composite is the one that runs");
        const Image8 picture = postChainOf(f, *scene, settings);
        const ImageDiff diff = DiffImages(twinOfFinishing(*scene, glm::vec3(0.0f), settings), picture, 1.0);
        CHECK_MSG(diff.Identical(), std::string(name) + ": the graded picture is the twin's: " + diff.Describe());
        BloomPass::Settings swapped = settings;
        std::swap(swapped.grade.gamma, swapped.grade.gain);
        const ImageDiff control = DiffImages(twinOfFinishing(*scene, glm::vec3(0.0f), swapped), picture, 1.0);
        CHECK_MSG(!control.Identical(), std::string("control: ") + name + " with gamma and gain swapped is not it: " + control.Describe());
        const ImageDiff ungraded = DiffImages(twinOfFinishing(*scene, glm::vec3(0.0f), plain), picture, 1.0);
        CHECK_MSG(!ungraded.Identical(), std::string("control: ") + name + " without the grade is not it: " + ungraded.Describe());
        std::printf("  grade %s: largest difference from the twin %g; swapped %g; without %g\n", name, diff.maxDelta, control.maxDelta, ungraded.maxDelta);
    }
}

// Each pixel of an 8-bit picture put through `matrix` as ApplyColourMatrix applies one to a display value.
Image8 filteredByHand(Image8 image, const glm::mat3& matrix) {
    for (uint32_t y = 0; y < image.height; ++y) {
        for (uint32_t x = 0; x < image.width; ++x) {
            const glm::vec3 before(image.At(x, y, 0) / 255.0f, image.At(x, y, 1) / 255.0f, image.At(x, y, 2) / 255.0f);
            const glm::vec3 after = CompositeMath::ApplyColourMatrix(before, matrix);
            const std::size_t at = (static_cast<std::size_t>(y) * image.width + x) * image.channels;
            for (int c = 0; c < 3; ++c) image.data[at + static_cast<std::size_t>(c)] = static_cast<uint8_t>(CompositeMath::ToUnorm8(after[c]));
        }
    }
    return image;
}

// The colour-vision filter (HU10) of each mode, on the GPU, against its CPU twin in LinearHdr and DisplayEncoded within two levels, on a picture whose
// red, green and blue differ. The control applies the matrix transposed to the unfiltered twin.
void testTheColourVisionFilterAgreesWithItsCpuTwin(DeviceFixture& f) {
    using Encoding = RenderSettings::SceneEncoding;
    constexpr uint32_t kSide = 16;
    KnownPicture radiance(kSide, kSide);
    KnownPicture levels(kSide, kSide);
    for (uint32_t i = 0; i < kSide * kSide; ++i) {
        const float a = static_cast<float>(i % kSide) / 15.0f;
        const float b = static_cast<float>(i / kSide) / 15.0f;
        radiance.Set(i % kSide, i / kSide, halfNearest(a * 2.0f), halfNearest(b * 1.5f), halfNearest((1.0f - a) * 0.8f));
        levels.Set(i % kSide, i / kSide, halfAtOrAbove(a), halfAtOrAbove(b), halfAtOrAbove(1.0f - a));
    }
    for (const auto& [name, encoding, scene] : {std::tuple<const char*, Encoding, const KnownPicture*>{"LinearHdr", Encoding::LinearHdr, &radiance},
                                                {"DisplayEncoded", Encoding::DisplayEncoded, &levels}}) {
        const BloomPass::Settings plain = compositeOnly(encoding);
        for (const ColourVision mode : {ColourVision::Protanopia, ColourVision::Deuteranopia, ColourVision::Tritanopia}) {
            BloomPass::Settings settings = plain;
            settings.colourVision = mode;
            const std::string label = std::string(name) + ", mode " + std::to_string(static_cast<int>(mode));
            CHECK_MSG(NeedsFinishing(settings), label + ": the finishing composite is the one that runs");
            const Image8 picture = postChainOf(f, *scene, settings);
            const ImageDiff diff = DiffImages(twinOfFinishing(*scene, glm::vec3(0.0f), settings), picture, 2.0);
            CHECK_MSG(diff.Identical(), label + ": the filtered picture is the twin's: " + diff.Describe());
            // The unfiltered picture, filtered by hand with the matrix transposed.
            const Image8 transposed = filteredByHand(twinOfFinishing(*scene, glm::vec3(0.0f), plain),
                                                     glm::transpose(Accessibility::ColourFilterMatrix(mode, true)));
            const ImageDiff control = DiffImages(transposed, picture, 2.0);
            CHECK_MSG(!control.Identical(), std::string("control: ") + label + " with the matrix transposed is not it: " + control.Describe());
            std::printf("  colour vision %s: largest difference from the twin %g; transposed %g\n", label.c_str(), diff.maxDelta, control.maxDelta);

            // The filter comes before the vignette and the grain: the same settings, filtered after them, are another picture.
            BloomPass::Settings vignetted = settings;
            vignetted.vignette = 0.9f;
            vignetted.vignetteSoftness = 1.0f;
            BloomPass::Settings grained = settings;
            grained.grain = 0.15f;
            grained.grainSeed = 99;
            for (const auto& [what, both] : {std::pair<const char*, BloomPass::Settings>{" with a vignette", vignetted}, {" with grain", grained}}) {
                const Image8 finished = postChainOf(f, *scene, both);
                const ImageDiff off = DiffImages(twinOfFinishing(*scene, glm::vec3(0.0f), both), finished, 2.0);
                CHECK_MSG(off.Identical(), label + what + ": the picture is the twin's: " + off.Describe());
                BloomPass::Settings unfiltered = both;
                unfiltered.colourVision = ColourVision::None;
                const Image8 last = filteredByHand(twinOfFinishing(*scene, glm::vec3(0.0f), unfiltered), Accessibility::ColourFilterMatrix(mode, true));
                const ImageDiff after = DiffImages(last, finished, 2.0);
                CHECK_MSG(!after.Identical(), std::string("control: ") + label + what + ", filtered after it, is not the picture: " + after.Describe());
                std::printf("  colour vision %s%s: largest difference from the twin %g; filtered after %g\n", label.c_str(), what, off.maxDelta, after.maxDelta);
            }
        }
    }
}

// Dithering a slope of two levels over 64 pixels: the means of 4x4 blocks take more values, and lie nearer the slope, than without it.
void testDitheringSpreadsAShallowSlope(DeviceFixture& f) {
    constexpr uint32_t kSide = 64;
    KnownPicture slope(kSide, kSide);
    const auto levelAt = [](uint32_t x) { return 100.0f + 2.0f * static_cast<float>(x) / 63.0f; };
    for (uint32_t y = 0; y < kSide; ++y) {
        for (uint32_t x = 0; x < kSide; ++x) {
            const uint16_t level = halfNearest(levelAt(x) / 255.0f);
            slope.Set(x, y, level, level, level);
        }
    }
    const BloomPass::Settings plain = compositeOnly(RenderSettings::SceneEncoding::DisplayEncoded);
    BloomPass::Settings dithered = plain;
    dithered.dither = true;

    const auto blocks = [&levelAt](const Image8& picture, std::set<int>& sums, float& worst) {
        worst = 0.0f;
        for (uint32_t by = 0; by < kSide / 4; ++by) {
            for (uint32_t bx = 0; bx < kSide / 4; ++bx) {
                int sum = 0;
                float truth = 0.0f;
                for (uint32_t y = 0; y < 4; ++y) {
                    for (uint32_t x = 0; x < 4; ++x) {
                        sum += picture.At(bx * 4 + x, by * 4 + y, 0);
                        truth += levelAt(bx * 4 + x);
                    }
                }
                sums.insert(sum);
                worst = std::max(worst, std::fabs(static_cast<float>(sum) - truth) / 16.0f);
            }
        }
    };
    std::set<int> before, after;
    float worstBefore = 0.0f, worstAfter = 0.0f;
    blocks(postChainOf(f, slope, plain), before, worstBefore);
    const Image8 picture = postChainOf(f, slope, dithered);
    blocks(picture, after, worstAfter);
    CHECK_MSG(after.size() > before.size(), "dithered block means take more values: " + std::to_string(after.size()) + " against " + std::to_string(before.size()));
    CHECK_MSG(worstAfter < worstBefore, "and lie nearer the slope: " + std::to_string(worstAfter) + " against " + std::to_string(worstBefore));
    const ImageDiff diff = DiffImages(twinOfFinishing(slope, glm::vec3(0.0f), dithered), picture, 1.0);
    CHECK_MSG(diff.Identical(), "and the dithered slope is the twin's: " + diff.Describe());
    std::printf("  finishing dither: %zu block means against %zu without it, at most %g levels from the slope against %g; %g from the twin\n", after.size(),
                before.size(), worstAfter, worstBefore, diff.maxDelta);
}

// Whether the 3x3 neighbourhood of (x, y), clamped at the edges, is one colour: there FXAA finds no contrast, and must copy the pixel.
bool neighbourhoodIsOneColour(const Image8& picture, uint32_t x, uint32_t y) {
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            const auto nx = static_cast<uint32_t>(std::clamp(static_cast<int>(x) + dx, 0, static_cast<int>(picture.width) - 1));
            const auto ny = static_cast<uint32_t>(std::clamp(static_cast<int>(y) + dy, 0, static_cast<int>(picture.height) - 1));
            for (uint32_t c = 0; c < 3; ++c) {
                if (picture.At(nx, ny, c) != picture.At(x, y, c)) return false;
            }
        }
    }
    return true;
}

// The mean of the 5x5 neighbourhood: a filter that anti-aliases an edge and also blurs what is near it, the control for the flat-pixel check.
Image8 boxBlurred(const Image8& picture) {
    Image8 out = picture;
    for (uint32_t y = 0; y < picture.height; ++y) {
        for (uint32_t x = 0; x < picture.width; ++x) {
            for (uint32_t c = 0; c < 3; ++c) {
                int sum = 0;
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        sum += picture.At(static_cast<uint32_t>(std::clamp(static_cast<int>(x) + dx, 0, static_cast<int>(picture.width) - 1)),
                                          static_cast<uint32_t>(std::clamp(static_cast<int>(y) + dy, 0, static_cast<int>(picture.height) - 1)), c);
                    }
                }
                out.data[(static_cast<size_t>(y) * picture.width + x) * 4 + c] = static_cast<uint8_t>((sum + 12) / 25);
            }
        }
    }
    return out;
}

struct EdgeCounts {
    int flat{0};        // pixels of `before` whose neighbourhood is one colour
    int flatMoved{0};   // of those, the ones `after` does not give back exactly
    int between{0};     // pixels of `after` that are neither of the two colours (red channel more than 8 from either end of `low` to `high`)
};

EdgeCounts countEdges(const Image8& before, const Image8& after, int low, int high) {
    EdgeCounts counts;
    for (uint32_t y = 0; y < before.height; ++y) {
        for (uint32_t x = 0; x < before.width; ++x) {
            const int red = after.At(x, y, 0);
            if (red > low + 8 && red < high - 8) ++counts.between;
            if (!neighbourhoodIsOneColour(before, x, y)) continue;
            ++counts.flat;
            for (uint32_t c = 0; c < 3; ++c) {
                if (after.At(x, y, c) != before.At(x, y, c)) {
                    ++counts.flatMoved;
                    break;
                }
            }
        }
    }
    return counts;
}

// fxaa.frag run over `picture`, an R8G8B8A8Unorm image as the composite's, into a 32-bit float target of the test's own, so that what the shader writes is
// read before any store rounds it: the engine's own blob, the same push constant (one texel, no quantise), the same kind of sampler as BloomPass's (linear,
// clamped). Nothing when the device cannot draw into R32G32B32A32Sfloat.
std::optional<ImageF> fxaaInFloats(DeviceFixture& f, const Image8& picture) {
    constexpr vk::Format kFloats = vk::Format::eR32G32B32A32Sfloat;
    const vk::FormatFeatureFlags needed = vk::FormatFeatureFlagBits::eColorAttachment | vk::FormatFeatureFlagBits::eTransferSrc;
    if ((f.device->GetPhysicalDevice().getFormatProperties(kFloats).optimalTilingFeatures & needed) != needed) return std::nullopt;
    vk::Device device = f.device->GetDevice();

    VulkanImage source(*f.device, picture.width, picture.height, vk::Format::eR8G8B8A8Unorm,
                       vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst, vk::ImageAspectFlagBits::eColor);
    VulkanBuffer staging(f.device->GetAllocator(), picture.data.size(), vk::BufferUsageFlagBits::eTransferSrc, VMA_MEMORY_USAGE_CPU_ONLY);
    staging.UploadData(picture.data.data(), picture.data.size());
    vk::BufferImageCopy region{};
    region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eColor, 0, 0, 1};
    region.imageExtent = vk::Extent3D{picture.width, picture.height, 1};
    VulkanImage::UploadLayeredImage(*f.device, f.pool, staging.GetBuffer(), source.GetImage(), 1, 1, {region});
    VulkanImage target(*f.device, picture.width, picture.height, kFloats,
                       vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc, vk::ImageAspectFlagBits::eColor);

    vk::SamplerCreateInfo samplerInfo{};
    samplerInfo.magFilter = vk::Filter::eLinear;
    samplerInfo.minFilter = vk::Filter::eLinear;
    samplerInfo.addressModeU = vk::SamplerAddressMode::eClampToEdge;
    samplerInfo.addressModeV = vk::SamplerAddressMode::eClampToEdge;
    samplerInfo.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    samplerInfo.mipmapMode = vk::SamplerMipmapMode::eLinear;
    const vk::Sampler sampler = device.createSampler(samplerInfo);

    vk::AttachmentDescription attachment{};
    attachment.format = kFloats;
    attachment.samples = vk::SampleCountFlagBits::e1;
    attachment.loadOp = vk::AttachmentLoadOp::eDontCare;
    attachment.storeOp = vk::AttachmentStoreOp::eStore;
    attachment.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
    attachment.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
    attachment.initialLayout = vk::ImageLayout::eUndefined;
    attachment.finalLayout = vk::ImageLayout::eColorAttachmentOptimal;
    vk::AttachmentReference reference{0, vk::ImageLayout::eColorAttachmentOptimal};
    vk::SubpassDescription subpass{};
    subpass.pipelineBindPoint = vk::PipelineBindPoint::eGraphics;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &reference;
    vk::RenderPassCreateInfo passInfo{};
    passInfo.attachmentCount = 1;
    passInfo.pAttachments = &attachment;
    passInfo.subpassCount = 1;
    passInfo.pSubpasses = &subpass;
    const vk::RenderPass pass = device.createRenderPass(passInfo);

    const vk::ImageView targetView = target.GetImageView();
    vk::FramebufferCreateInfo framebufferInfo{};
    framebufferInfo.renderPass = pass;
    framebufferInfo.attachmentCount = 1;
    framebufferInfo.pAttachments = &targetView;
    framebufferInfo.width = picture.width;
    framebufferInfo.height = picture.height;
    framebufferInfo.layers = 1;
    const vk::Framebuffer framebuffer = device.createFramebuffer(framebufferInfo);

    vk::DescriptorSetLayoutBinding binding{0, vk::DescriptorType::eCombinedImageSampler, 1, vk::ShaderStageFlagBits::eFragment};
    vk::DescriptorSetLayoutCreateInfo setLayoutInfo{};
    setLayoutInfo.bindingCount = 1;
    setLayoutInfo.pBindings = &binding;
    const vk::DescriptorSetLayout setLayout = device.createDescriptorSetLayout(setLayoutInfo);
    const vk::PushConstantRange range{vk::ShaderStageFlagBits::eFragment, 0, static_cast<uint32_t>(sizeof(glm::vec4))};
    vk::PipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &setLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &range;
    const vk::PipelineLayout layout = device.createPipelineLayout(layoutInfo);

    const auto moduleOf = [&device](const char* path) {
        std::ifstream file(path, std::ios::binary);
        const std::vector<char> code((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if (code.empty() || code.size() % 4 != 0) throw std::runtime_error(std::string("not a SPIR-V blob: ") + path);
        std::vector<uint32_t> words(code.size() / 4);
        std::memcpy(words.data(), code.data(), code.size());
        vk::ShaderModuleCreateInfo info{};
        info.codeSize = code.size();
        info.pCode = words.data();
        return device.createShaderModule(info);
    };
    const vk::ShaderModule vertex = moduleOf("assets/shaders/fullscreen_vert.spv");
    const vk::ShaderModule fragment = moduleOf("assets/shaders/fxaa.spv");
    std::array<vk::PipelineShaderStageCreateInfo, 2> stages{};
    stages[0].stage = vk::ShaderStageFlagBits::eVertex;
    stages[0].module = vertex;
    stages[0].pName = "main";
    stages[1].stage = vk::ShaderStageFlagBits::eFragment;
    stages[1].module = fragment;
    stages[1].pName = "main";
    vk::PipelineVertexInputStateCreateInfo vertexInput{};
    vk::PipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.topology = vk::PrimitiveTopology::eTriangleList;
    vk::PipelineViewportStateCreateInfo viewportState{};
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;
    vk::PipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.polygonMode = vk::PolygonMode::eFill;
    rasterizer.cullMode = vk::CullModeFlagBits::eNone;
    rasterizer.lineWidth = 1.0f;
    vk::PipelineMultisampleStateCreateInfo multisampling{};
    multisampling.rasterizationSamples = vk::SampleCountFlagBits::e1;
    vk::PipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB |
                           vk::ColorComponentFlagBits::eA;
    vk::PipelineColorBlendStateCreateInfo blending{};
    blending.attachmentCount = 1;
    blending.pAttachments = &blend;
    const std::array<vk::DynamicState, 2> dynamicStates{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic{};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamicStates.data();
    vk::GraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = stages.data();
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pColorBlendState = &blending;
    pipelineInfo.pDynamicState = &dynamic;
    pipelineInfo.layout = layout;
    pipelineInfo.renderPass = pass;
    const auto made = device.createGraphicsPipeline(nullptr, pipelineInfo);
    if (made.result != vk::Result::eSuccess) throw std::runtime_error("the float FXAA pipeline was not made");
    const vk::Pipeline pipeline = made.value;

    const vk::DescriptorPoolSize poolSize{vk::DescriptorType::eCombinedImageSampler, 1};
    vk::DescriptorPoolCreateInfo poolInfo{};
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    const vk::DescriptorPool descriptorPool = device.createDescriptorPool(poolInfo);
    vk::DescriptorSetAllocateInfo allocate{};
    allocate.descriptorPool = descriptorPool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &setLayout;
    const vk::DescriptorSet set = device.allocateDescriptorSets(allocate)[0];
    const vk::DescriptorImageInfo imageInfo{sampler, source.GetImageView(), vk::ImageLayout::eShaderReadOnlyOptimal};
    vk::WriteDescriptorSet write{};
    write.dstSet = set;
    write.descriptorCount = 1;
    write.descriptorType = vk::DescriptorType::eCombinedImageSampler;
    write.pImageInfo = &imageInfo;
    device.updateDescriptorSets(write, {});

    OneShot(f, [&](vk::CommandBuffer cmd) {
        vk::RenderPassBeginInfo begin{};
        begin.renderPass = pass;
        begin.framebuffer = framebuffer;
        begin.renderArea = vk::Rect2D{{0, 0}, {picture.width, picture.height}};
        cmd.beginRenderPass(begin, vk::SubpassContents::eInline);
        cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(picture.width), static_cast<float>(picture.height), 0.0f, 1.0f});
        cmd.setScissor(0, vk::Rect2D{{0, 0}, {picture.width, picture.height}});
        cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, 0, set, {});
        const glm::vec4 push(1.0f / static_cast<float>(picture.width), 1.0f / static_cast<float>(picture.height), 0.0f, 0.0f);
        cmd.pushConstants(layout, vk::ShaderStageFlagBits::eFragment, 0, static_cast<uint32_t>(sizeof push), &push);
        cmd.draw(3, 1, 0, 0);
        cmd.endRenderPass();
    });
    const ImageF out = ToFloat32x4(ReadImage(f, target.GetImage(), kFloats, picture.width, picture.height, vk::ImageLayout::eColorAttachmentOptimal),
                                   picture.width, picture.height);

    device.destroyPipeline(pipeline);
    device.destroyShaderModule(vertex);
    device.destroyShaderModule(fragment);
    device.destroyDescriptorPool(descriptorPool);
    device.destroyPipelineLayout(layout);
    device.destroyDescriptorSetLayout(setLayout);
    device.destroyFramebuffer(framebuffer);
    device.destroyRenderPass(pass);
    device.destroySampler(sampler);
    return out;
}

// FXAA (S21 B2) on a known picture: a hard edge of slope a quarter in a DisplayEncoded scene, where the composite writes the levels exactly.
void testFxaaSmoothsAnEdgeAndLeavesFlatPixels(DeviceFixture& f) {
    constexpr uint32_t kSide = 64;
    const auto edgeOf = [](float below, float above) {
        KnownPicture picture(kSide, kSide);
        for (uint32_t y = 0; y < kSide; ++y) {
            for (uint32_t x = 0; x < kSide; ++x) {
                const uint16_t level = halfNearest(4 * y > x + 80 ? above : below);
                picture.Set(x, y, level, level, level);
            }
        }
        return picture;
    };
    const KnownPicture edge = edgeOf(0.0f, 1.0f);
    const BloomPass::Settings off = compositeOnly(RenderSettings::SceneEncoding::DisplayEncoded);
    BloomPass::Settings on = off;
    on.fxaa = true;
    const Image8 before = postChainOf(f, edge, off, true);
    const Image8 after = postChainOf(f, edge, on, true);
    const EdgeCounts counts = countEdges(before, after, 0, 255);
    CHECK_MSG(counts.flat > static_cast<int>(kSide * kSide * 3 / 4), "most of the picture is flat: " + std::to_string(counts.flat));
    CHECK_MSG(counts.flatMoved == 0, "and FXAA gives every flat pixel back to the byte: " + std::to_string(counts.flatMoved) + " moved");
    CHECK_MSG(counts.between >= 32, "while the edge gets values between its two sides: " + std::to_string(counts.between) + " pixels");
    CHECK_MSG(countEdges(before, before, 0, 255).between == 0, "control: without it there are none");
    const EdgeCounts blurred = countEdges(before, boxBlurred(before), 0, 255);
    CHECK_MSG(blurred.flatMoved > 0, "control: a blur of radius two moves flat pixels, so the flat check can fail");
    // An edge too faint to be one is left as it is, by each threshold alone: a step of 7 levels in the dark (under the floor of 0.0312, though over an
    // eighth of the brighter side), and one of 20 levels in the light (under an eighth of the brighter side, though over the floor).
    for (const auto& [below, above] : {std::pair<float, float>{40.0f, 47.0f}, std::pair<float, float>{200.0f, 220.0f}}) {
        const KnownPicture faint = edgeOf(below / 255.0f, above / 255.0f);
        const ImageDiff diff = DiffImages(postChainOf(f, faint, off, true), postChainOf(f, faint, on, true), 0.0);
        CHECK_MSG(diff.Identical(), "a faint edge, " + std::to_string(below) + " against " + std::to_string(above) + ", is left alone: " + diff.Describe());
    }
    const ImageDiff ignored = DiffImages(before, postChainOf(f, edge, on, false), 0.0);
    CHECK_MSG(ignored.Identical(), "a pass for a multisampled target ignores the key: " + ignored.Describe());
    std::printf("  fxaa: %d pixels between the two sides, %d of %d flat pixels moved (a radius two blur moves %d)\n", counts.between, counts.flatMoved,
                counts.flat, blurred.flatMoved);

    // One pass, the key flipped from one record to the next inside a single command buffer: each record gives what its setting gives, and
    // synchronization validation sees the two images change hands.
    const std::unique_ptr<VulkanImage> image = uploadedScene(f, edge);
    BloomPass bloom(*f.device, kSide, kSide, image->GetImageView(), image->GetSampler(), nullptr, true);
    const auto record = [&](const std::vector<const BloomPass::Settings*>& order) {
        OneShot(f, [&](vk::CommandBuffer cmd) {
            for (const BloomPass::Settings* settings : order) {
                bloom.SetSettings(*settings);
                bloom.Record(cmd);
            }
        });
        return readPost(f, bloom, kSide, kSide);
    };
    CHECK_MSG(DiffImages(after, record({&on, &off, &on}), 0.0).Identical(), "on, off, on in one command buffer ends on the anti-aliased picture");
    CHECK_MSG(DiffImages(before, record({&off, &on, &off}), 0.0).Identical(), "and off, on, off on the plain one");

    // Under Rgb565 FXAA does the quantise the composite would have done, so the picture it writes holds only 5/6/5 readings, and it is the quantise of
    // what FXAA computes over the composite's unquantised picture: the composite in front of it did not quantise first. That is FXAA's own value, not the
    // 8-bit picture it writes without Rgb565: quantising that rounds twice, and where a GPU filters finer than 8 bits (RADV, its 8-bit store and then
    // 5/6/5) the two part at a value next to a boundary. So the value is read from a float target of the test's own (fxaaInFloats).
    const KnownPicture levels = edgeOf(101.0f / 255.0f, 181.0f / 255.0f);
    BloomPass::Settings onQuantised = on;
    onQuantised.quantize = RenderSettings::OutputQuantize::Rgb565;
    const Image8 composited = postChainOf(f, levels, off, true);
    const Image8 plain = postChainOf(f, levels, on, true);
    const Image8 quantised = postChainOf(f, levels, onQuantised, true);
    const std::optional<ImageF> computed = fxaaInFloats(f, composited);
    if (!computed) {
        ::test::notChecked("FXAA under Rgb565 against what it computes: this device cannot draw into R32G32B32A32Sfloat");
        return;
    }
    const auto to565 = [](float value, int steps) {
        const float level = std::floor(value * static_cast<float>(steps) + 0.5f);
        return static_cast<int>(std::floor(level * 255.0f / static_cast<float>(steps) + 0.5f));
    };
    int notQuantised = 0, notOfTheValue = 0, plainElsewhere = 0, plainOffGrid = 0, twiceDiffers = 0, filtered = 0;
    for (uint32_t y = 0; y < kSide; ++y) {
        for (uint32_t x = 0; x < kSide; ++x) {
            for (uint32_t c = 0; c < 3; ++c) {
                const int steps = c == 1 ? 63 : 31;
                const int value = quantised.At(x, y, c);
                const float exact = computed->At(x, y, c);
                if (to565(static_cast<float>(value) / 255.0f, steps) != value) ++notQuantised;
                if (to565(exact, steps) != value) ++notOfTheValue;
                // The picture FXAA writes without Rgb565 is that value stored: within a step of it, whichever way the driver rounds.
                if (!(std::fabs(static_cast<float>(plain.At(x, y, c)) - 255.0f * exact) < 1.0f)) ++plainElsewhere;
                if (to565(static_cast<float>(plain.At(x, y, c)) / 255.0f, steps) != plain.At(x, y, c)) ++plainOffGrid;
                if (to565(static_cast<float>(plain.At(x, y, c)) / 255.0f, steps) != value) ++twiceDiffers;
                if (std::fabs(255.0f * exact - static_cast<float>(composited.At(x, y, c))) > 1.0f) ++filtered;
            }
        }
    }
    CHECK_MSG(plainElsewhere == 0, "the float target holds what FXAA writes without Rgb565: " + std::to_string(plainElsewhere) + " values are not");
    CHECK_MSG(filtered > 0, "control: and it is not the composite's picture unchanged");
    CHECK_MSG(notQuantised == 0, "every value is a 5/6/5 reading: " + std::to_string(notQuantised) + " are not");
    CHECK_MSG(notOfTheValue == 0, "and the quantise of what FXAA computes: " + std::to_string(notOfTheValue) + " differ");
    CHECK_MSG(plainOffGrid > 0, "control: without Rgb565 the levels are not 5/6/5 readings");
    std::printf("  fxaa rgb565: %d values differ from the quantise of the 8-bit picture (rounding twice), 0 allowed from the value itself\n", twiceDiffers);
}

// An 8-bit picture through a linear, edge-clamped sampler at `uv`, at full precision; a GPU keeps its weights to subTexelPrecisionBits.
glm::vec3 bilinearBytes(const Image8& picture, const glm::vec2& uv) {
    const glm::vec2 at = uv * glm::vec2(static_cast<float>(picture.width), static_cast<float>(picture.height)) - glm::vec2(0.5f);
    const glm::vec2 low = glm::floor(at);
    const glm::vec2 blend = at - low;
    const auto texel = [&picture](int x, int y) {
        const auto cx = static_cast<uint32_t>(std::clamp(x, 0, static_cast<int>(picture.width) - 1));
        const auto cy = static_cast<uint32_t>(std::clamp(y, 0, static_cast<int>(picture.height) - 1));
        return glm::vec3(picture.At(cx, cy, 0), picture.At(cx, cy, 1), picture.At(cx, cy, 2)) / 255.0f;
    };
    const int x = static_cast<int>(low.x);
    const int y = static_cast<int>(low.y);
    return glm::mix(glm::mix(texel(x, y), texel(x + 1, y), blend.x), glm::mix(texel(x, y + 1), texel(x + 1, y + 1), blend.x), blend.y);
}

// The FXAA output over a picture of the two colours below (hi wherever `above`), a DisplayEncoded scene so that the composite hands FXAA the bytes
// written here, with the composite alone beside it.
struct FxaaOver {
    Image8 before;
    Image8 after;
};
FxaaOver fxaaOver(DeviceFixture& f, uint32_t side, const std::array<int, 3>& lo, const std::array<int, 3>& hi,
                  const std::function<bool(uint32_t, uint32_t)>& above) {
    KnownPicture picture(side, side);
    for (uint32_t y = 0; y < side; ++y) {
        for (uint32_t x = 0; x < side; ++x) {
            const std::array<int, 3>& c = above(x, y) ? hi : lo;
            picture.Set(x, y, halfNearest(c[0] / 255.0f), halfNearest(c[1] / 255.0f), halfNearest(c[2] / 255.0f));
        }
    }
    const BloomPass::Settings off = compositeOnly(RenderSettings::SceneEncoding::DisplayEncoded);
    BloomPass::Settings on = off;
    on.fxaa = true;
    return FxaaOver{postChainOf(f, picture, off, true), postChainOf(f, picture, on, true)};
}

// fxaa.frag against its CPU twin (CompositeMath::Fxaa), pixel by pixel, over a picture of edges both ways and both sides up, at slopes of an eighth, a
// quarter, one and four, with single pixels and lines one wide; three channels of different contrast. The tolerance is the GPU's filter: a weight kept to
// subTexelPrecisionBits is off by 2^-bits of a step at most, plus one for the two 8-bit roundings.
//
// Some of FXAA's comparisons are exact ties on a picture like this (the two directions of a corner; the 2x2 sample at a step against the walk's end
// threshold), and which side of one a device's float sum falls is its last bit. So the twin runs on the picture as it is and 64 more times with every
// sample nudged by a hundred-thousandth, and the device's pixel must be one of the pixels those runs give.
void testFxaaAgreesWithItsCpuTwin(DeviceFixture& f) {
    constexpr uint32_t kSide = 64;
    constexpr int kNudges = 64;
    const std::array<int, 3> lo{20, 40, 60};
    const std::array<int, 3> hi{220, 200, 100};   // every channel's contrast divides by four, so a quarter of it is a whole byte
    const auto above = [](uint32_t x, uint32_t y) {
        const float px = static_cast<float>(x) + 0.5f;
        const float py = static_cast<float>(y) + 0.5f;
        if (y < 16) return py > px / 8.0f + 4.0f;                                   // near horizontal, hi below
        if (y < 32) return x < 32 ? px > (py - 16.0f) / 4.0f + 14.0f : px < 50.0f - (py - 16.0f) / 4.0f;   // near vertical, hi right and hi left
        if (y < 48) return x < 32 ? py - 32.0f < px / 4.0f + 4.0f : py - 32.0f > px - 40.0f;                // a quarter, hi above; and the diagonal
        if (y == 52) return x >= 8 && x < 40;                                       // a line one pixel high
        if (x == 48 && y > 49) return true;                                         // and one wide
        return y >= 55 && x < 44 && x % 9 == 4 && y % 6 == 1;                       // single pixels
    };
    const FxaaOver drawn = fxaaOver(f, kSide, lo, hi, above);

    const uint32_t bits = f.device->GetPhysicalDevice().getProperties().limits.subTexelPrecisionBits;
    const float tolerance = 1.0f + 255.0f / static_cast<float>(1u << std::min(bits, 16u));
    const glm::vec2 texel(1.0f / kSide);
    const auto channelDistance = [&drawn](const glm::vec3& twin, uint32_t x, uint32_t y) {
        float worst = 0.0f;
        for (int c = 0; c < 3; ++c) {
            worst = std::max(worst, std::fabs(255.0f * twin[c] - static_cast<float>(drawn.after.At(x, y, static_cast<uint32_t>(c)))));
        }
        return worst;
    };
    int off = 0, moved = 0, open = 0;
    float worst = 0.0f;
    std::string first;
    for (uint32_t y = 0; y < kSide; ++y) {
        for (uint32_t x = 0; x < kSide; ++x) {
            const glm::vec2 uv = (glm::vec2(static_cast<float>(x), static_cast<float>(y)) + glm::vec2(0.5f)) / static_cast<float>(kSide);
            const glm::vec3 centre(drawn.before.At(x, y, 0) / 255.0f, drawn.before.At(x, y, 1) / 255.0f, drawn.before.At(x, y, 2) / 255.0f);
            const glm::vec3 twin = CompositeMath::Fxaa(uv, texel, centre, [&drawn](const glm::vec2& at) { return bilinearBytes(drawn.before, at); });
            float nearest = channelDistance(twin, x, y);
            bool decided = true;
            for (int k = 1; k <= kNudges; ++k) {
                const auto nudged = [&drawn, k](const glm::vec2& at) {
                    uint32_t bitsOfAt[2];
                    std::memcpy(bitsOfAt, &at, sizeof bitsOfAt);
                    const uint32_t h = CompositeMath::GrainHash(bitsOfAt[0], bitsOfAt[1], static_cast<uint32_t>(k));
                    return bilinearBytes(drawn.before, at) + glm::vec3((static_cast<float>(h >> 8) / 8388608.0f - 1.0f) * 1e-5f);
                };
                const glm::vec3 other = CompositeMath::Fxaa(uv, texel, centre, nudged);
                nearest = std::min(nearest, channelDistance(other, x, y));
                if (glm::any(glm::greaterThan(glm::abs(other - twin), glm::vec3(1.0f / 255.0f)))) decided = false;
            }
            worst = std::max(worst, nearest);
            if (nearest > tolerance) {
                ++off;
                if (first.empty()) {
                    first = "the first at " + std::to_string(x) + "," + std::to_string(y) + ": " + describePixel(drawn.after, x, y) + " against " +
                            describeColor(twin) + " from " + describePixel(drawn.before, x, y);
                }
            }
            if (!decided) ++open;
            if (std::fabs(255.0f * twin.r - static_cast<float>(drawn.before.At(x, y, 0))) > tolerance) ++moved;
        }
    }
    CHECK_MSG(off == 0, "FXAA's picture is its twin's: " + std::to_string(off) + " pixels are further than " + std::to_string(tolerance) + "; " + first);
    CHECK_MSG(moved >= 200, "control: the twin moves the picture, or agreeing with it says nothing: " + std::to_string(moved) + " pixels");
    CHECK_MSG(open < static_cast<int>(kSide * kSide / 50), "and only a few pixels hang on a tie: " + std::to_string(open));
    std::printf("  fxaa twin: largest difference %g (tolerance %g), %d pixels moved by more, %d on a tie\n", worst, tolerance, moved, open);
}

// The walk along an edge, as the picture shows it, with no twin: on an edge of slope an eighth, what each column of a step holds in the step's two pixels
// is the area of that column the true line leaves above it. FXAA finds the step's two ends and blends by the distance to the nearer (Lottes: an offset
// of a half less that distance over the span), which over a step of eight is a ramp of one ninth a column where the line's is one eighth: within 0.2 of the
// line at every column, both ways and both sides up. A walk that is not made, that goes across the edge instead of along it, or whose end test is turned
// round leaves a column 0.3 or more from it.
void testFxaaRampsAStepAsTheLineCrossesIt(DeviceFixture& f) {
    constexpr uint32_t kSide = 64;
    constexpr int kLo = 30, kHi = 222;
    constexpr float kOffset = 20.0f;
    const auto lineAt = [](int along) { return (static_cast<float>(along) + 0.5f) / 8.0f + kOffset; };
    for (const bool vertical : {false, true}) {
        for (const bool hiBeyond : {true, false}) {
            const std::string label = std::string(vertical ? "near vertical" : "near horizontal") + (hiBeyond ? ", hi beyond the line" : ", hi before it");
            const FxaaOver drawn = fxaaOver(f, kSide, {kLo, kLo, kLo}, {kHi, kHi, kHi}, [&](uint32_t x, uint32_t y) {
                const int along = static_cast<int>(vertical ? y : x);
                const float across = static_cast<float>(vertical ? x : y) + 0.5f;
                return (across > lineAt(along)) == hiBeyond;
            });
            const auto pixel = [&](int along, int across) {
                return static_cast<float>(drawn.after.At(static_cast<uint32_t>(vertical ? across : along), static_cast<uint32_t>(vertical ? along : across)));
            };
            int steps = 0;
            float worst = 0.0f, backwards = 0.0f;
            std::string at;
            // Every step of eight that lies well inside the picture, so that its ends are steps and not the picture's edge.
            for (int a = 8; a + 7 <= 55; ++a) {
                const int row = static_cast<int>(std::floor(lineAt(a) - 0.5f));
                if (static_cast<int>(std::floor(lineAt(a - 1) - 0.5f)) == row) continue;
                ++steps;
                float last = 0.0f;
                for (int i = 0; i < 8; ++i) {
                    const float held = (pixel(a + i, row) + pixel(a + i, row + 1) - 2.0f * kLo) / static_cast<float>(kHi - kLo);
                    const float beyond = static_cast<float>(row + 2) - lineAt(a + i);
                    const float area = hiBeyond ? beyond : 2.0f - beyond;
                    if (std::fabs(held - area) > worst) {
                        worst = std::fabs(held - area);
                        at = "column " + std::to_string(a + i) + " holds " + std::to_string(held) + " for an area of " + std::to_string(area);
                    }
                    if (i > 0) backwards = std::max(backwards, hiBeyond ? held - last : last - held);
                    last = held;
                }
            }
            CHECK_MSG(steps >= 4, label + ": the picture has steps of eight: " + std::to_string(steps));
            CHECK_MSG(worst <= 0.2f, label + ": each column holds the line's area within 0.2: " + at);
            CHECK_MSG(backwards <= 0.03f, label + ": and the ramp never runs back: " + std::to_string(backwards));
            std::printf("  fxaa ramp %s: %d steps, at most %g from the line's area, %g backwards\n", label.c_str(), steps, worst, backwards);
        }
    }
}

// The same through the renderer: a turned quad on one sample is smoothed where its edges are and nowhere else, on four samples the key changes
// nothing, the screen overlay is drawn after it, and a resize with it on goes through.
// A render texture never runs FXAA (BloomPass::ForRenderTexture), so its post chain makes no image for it; a view on one sample does.
void testARenderTexturesChainMakesNoFxaaImage(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1);
    CHECK_MSG(h.Offscreen().GetBloom()->HasFxaaImage(), "control: a view on one sample makes FXAA's image");
    RenderTextureTargets targets(*f.device, h.Renderer().GetTextureRegistry(), h.Renderer().GetUIImageStore());
    RenderTextures::Target wanted;
    wanted.name = "t";
    wanted.width = 64;
    wanted.height = 64;
    targets.Sync({wanted}, vk::SampleCountFlagBits::e1, nullptr);
    RenderTextureTargets::Picture* picture = targets.Find("t");
    CHECK_MSG(picture != nullptr && picture->target->GetBloom() != nullptr, "the picture has a post chain");
    if (picture == nullptr || picture->target->GetBloom() == nullptr) return;
    CHECK_MSG(!picture->target->GetBloom()->HasFxaaImage(), "a render texture's chain makes no FXAA image on one sample either");
}

void testFxaaOnARenderedFrame(DeviceFixture& f) {
    const auto draw = [](FrameHarness& h, bool fxaa) {
        h.ResetScene();
        entt::registry& registry = h.Registry();
        displayEncodedScene(registry, glm::vec3(0.1f));
        registry.ctx().find<RenderSettings>()->fxaa = fxaa;
        const entt::entity quad = addQuad(registry, glm::vec2(0.0f), glm::vec2(2.0f), flatColor(glm::vec3(0.9f)));
        registry.get<TransformComponent>(quad).rotation.z = 0.3f;
        // An opaque mark in a corner, over flat background: its own hard edges must stay hard.
        ScreenOverlay::Quad mark;
        mark.min = glm::vec2(0.05f, 0.05f);
        mark.max = glm::vec2(0.2f, 0.2f);
        mark.color = glm::vec4(1.0f);
        h.Overlay().Add(mark);
        h.Render(sceneCamera());
        return h.Composited();
    };
    {
        FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1);
        const Image8 before = draw(h, false);
        const Image8 after = draw(h, true);
        const EdgeCounts counts = countEdges(before, after, 26, 230);
        CHECK_MSG(counts.between > countEdges(before, before, 26, 230).between, "the quad's edges are smoothed: " + std::to_string(counts.between));
        CHECK_MSG(counts.flat > 0, "and there are flat pixels to hold");
        // The mark is drawn over the finished picture, so it and the pixels around it are the same with the key on and off; the flat check is
        // made on the rest.
        const uint32_t edge = kSize / 4;
        int markMoved = 0, restMoved = 0;
        for (uint32_t y = 0; y < kSize; ++y) {
            for (uint32_t x = 0; x < kSize; ++x) {
                const bool moved = after.At(x, y, 0) != before.At(x, y, 0);
                if (x < edge && y < edge) markMoved += moved ? 1 : 0;
                else if (moved && neighbourhoodIsOneColour(before, x, y)) ++restMoved;
            }
        }
        CHECK_MSG(before.At(kSize / 8, kSize / 8, 0) == 255, "the mark is drawn: " + describePixel(before, kSize / 8, kSize / 8));
        CHECK_MSG(markMoved == 0, "FXAA runs before the screen overlay: " + std::to_string(markMoved) + " pixels of the mark's corner moved");
        CHECK_MSG(restMoved == 0, "no flat pixel moved: " + std::to_string(restMoved));
        std::printf("  fxaa rendered: %d pixels between the quad and the background\n", counts.between);

        h.Offscreen().RequestResize(48, 40);
        const Image8 small = draw(h, false);
        CHECK_MSG(small.width == 48 && small.height == 40, "the target was resized");
        const Image8 smallAfter = draw(h, true);
        CHECK_MSG(countEdges(small, smallAfter, 26, 230).between > countEdges(small, small, 26, 230).between,
                  "and after a resize, with its new image, FXAA still smooths");
    }
    {
        FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e4);
        const Image8 before = draw(h, false);
        const ImageDiff diff = DiffImages(before, draw(h, true), 0.0);
        CHECK_MSG(diff.Identical(), "on a multisampled target the key is ignored: " + diff.Describe());
    }
}

// An edge through the middle of a pixel, drawn at four samples: the scene's resolve averages the radiance BEFORE the composite tone maps it, so a half covered
// pixel of a white surface is the tone map of 0.5 (155), not the mean of two tone mapped samples (93).
void testAHalfCoveredEdgeIsResolvedBeforeTheToneMap(DeviceFixture& f) {
    if (!f.device->GetPhysicalDevice().getProperties().limits.standardSampleLocations) {
        std::printf("test_gpupass: the resolve before the tone map NOT CHECKED here: this device has no standardSampleLocations, so where its four samples "
                    "lie is not known\n");
        return;
    }
    // World x = 0.03125 is the centre of pixel column 32, so the quad covers two of that column's four standard samples.
    const auto draw = [&](FrameHarness& h) {
        entt::registry& registry = h.Registry();
        linearScene(registry);
        registry.ctx().find<RenderSettings>()->bloomIntensity = 0.0f;   // the soft knee would let a 1.0 surface bloom into the column
        addQuad(registry, glm::vec2(0.03125f - 1.0f, 0.0f), glm::vec2(2.0f, 2.0f), flatColor(glm::vec3(1.0f)));
        h.Render(sceneCamera());
    };
    const glm::vec4 value = BloomPass::CompositeValue(compositeOnly(RenderSettings::SceneEncoding::LinearHdr));
    const int expected = CompositeMath::ToUnorm8(CompositeMath::Composite(glm::vec3(0.5f), glm::vec3(0.0f), value).x);
    CHECK_EQ(expected, 155);
    const auto isExpected = [expected](int read) { return std::abs(read - expected) <= 1; };
    constexpr uint32_t kColumn = 32, kRow = 32;
    {
        FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e4);
        CHECK_MSG(h.Offscreen().GetSampleCount() == vk::SampleCountFlagBits::e4,
                  "the device offers four samples (lavapipe and every desktop GPU do)");
        draw(h);
        const float scene = h.SceneHdr().At(kColumn, kRow, 0);
        const Image8 picture = h.Composited();
        CHECK_MSG(std::fabs(scene - 0.5f) <= 0.01f, "two of four samples covered: the scene texel reads " + std::to_string(scene));
        CHECK_MSG(isExpected(picture.At(kColumn, kRow, 0)), "and the picture is the tone map of that: " + describePixel(picture, kColumn, kRow));
        CHECK_MSG(std::abs(static_cast<int>(picture.At(kColumn - 1, kRow, 0)) - 186) <= 1,
                  "the column inside the edge is white's 186: " + describePixel(picture, kColumn - 1, kRow));
        CHECK_MSG(picture.At(kColumn + 1, kRow, 0) <= 1, "and the one outside is the background: " + describePixel(picture, kColumn + 1, kRow));
        std::printf("  resolve 4x: scene %g, picture %d\n", scene, static_cast<int>(picture.At(kColumn, kRow, 0)));
    }
    {
        // The control: at one sample the edge pixel is covered or it is not, so the same expectation cannot hold.
        FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1);
        draw(h);
        const Image8 picture = h.Composited();
        const int read = picture.At(kColumn, kRow, 0);
        CHECK_MSG(!isExpected(read) && (read <= 1 || std::abs(read - 186) <= 1),
                  "control: at one sample the column is 186 or 0, never the half covered value: " + describePixel(picture, kColumn, kRow));
        std::printf("  resolve 1x (control): picture %d\n", read);
    }
}

void testTheScreenOverlayBlendsInDisplayValues(FrameHarness& h) {
    // White at alpha 0.47 over a flat background lands at  bg x (1 - 0.47) + 1 x 0.47  in display values,
    // whatever the background is: the property ARCHITECTURE.md describes, which test_screenoverlay can only
    // check by reading the shader's text. Over mid grey and over near black, so that a blend that depended
    // on the picture behind it (a linear blend, a tone map over it) could not satisfy both. The left
    // half of the picture has no quad and is read as the background itself.
    constexpr float kAlpha = 0.47f;
    for (const float background : {0.5f, 0.04f}) {
        h.ResetScene();
        displayEncodedScene(h.Registry(), glm::vec3(background));
        ScreenOverlay::Quad quad;
        quad.min = glm::vec2(0.5f, 0.0f);
        quad.max = glm::vec2(1.0f, 1.0f);
        quad.color = glm::vec4(1.0f, 1.0f, 1.0f, kAlpha);
        h.Overlay().Add(quad);
        h.Render(sceneCamera());
        const Image8 picture = h.Composited();

        // Within one count of the authored colour, not exactly it: 0.5 is 127.5 counts, a tie, and which way a GPU
        // rounds a tie when it converts a float to an 8-bit UNORM value is the driver's choice (lavapipe gives 128;
        // one that rounds down gives 127). The one-count tolerance is this file's rule for a comparison with an
        // oracle (see the header), and nothing below depends on which it was: the blend is held to the background
        // as READ.
        const int expectedBackground = static_cast<int>(std::lround(background * 255.0f));
        for (uint32_t c = 0; c < 3; ++c) {
            CHECK_MSG(std::abs(static_cast<int>(picture.At(8, 32, c)) - expectedBackground) <= 1,
                      "the half with no quad is the background, " + std::to_string(expectedBackground) +
                          " give or take one, read " + std::to_string(picture.At(8, 32, c)));
            const float expected = static_cast<float>(picture.At(8, 32, c)) * (1.0f - kAlpha) + 255.0f * kAlpha;
            CHECK_MSG(std::fabs(static_cast<float>(picture.At(56, 32, c)) - expected) <= 1.0f,
                      "over a background of " + std::to_string(background) + " channel " + std::to_string(c) +
                          " is " + std::to_string(picture.At(56, 32, c)) + ", the display-space blend is " +
                          std::to_string(expected));
        }
        // The blend moved the pixel, or the check would pass on an overlay that did not draw.
        CHECK_MSG(std::abs(static_cast<int>(picture.At(56, 32, 0)) - static_cast<int>(picture.At(8, 32, 0))) >= 20,
                  "the overlay changed the picture under it");
    }
}

void testAnOverlayLineShowsThroughGeometryAndADepthTestedLineDoesNot(FrameHarness& h) {
    // The world-shape layer's second list (WorldShapePass::Overlay) is drawn with the depth test OFF, for a line that has to show
    // where geometry would hide it: a collider's outline inside the opaque mesh it belongs to. Three things to hold, each
    // against colours worked out by hand (a display-encoded scene, alpha 1 for the line, so a pixel the line covers IS the
    // line's colour):
    //   - an opaque quad in FRONT of a line hides it in the depth-tested list and does not in the overlay list;
    //   - where nothing is in front, both lists draw it;
    //   - a BLENDED quad in front of a depth-tested line does not hide it, because a blended draw writes no depth. That is
    //     the case an early rationale for the overlay got wrong: the overlay is for opaque geometry and for equal depth,
    //     and a blended 2D sprite needs no help.
    // The line sits half a pixel off a row's edge, so no rasteriser's tie-break decides which row it lands in; the checks look
    // at a band of rows around it.
    constexpr float kLineY = 0.03f;
    constexpr float kBehind = -2.0f;   // the quad is at z = 0 and the camera at z = +10: behind is further from the camera
    const glm::vec4 green(0.0f, 1.0f, 0.0f, 1.0f);

    const auto isGreen = [](const Image8& picture, uint32_t x, uint32_t y) {
        return picture.At(x, y, 0) < 24 && picture.At(x, y, 1) > 230 && picture.At(x, y, 2) < 24;
    };
    // Green pixels in the band of rows around the line, over the columns [x0, x1).
    const auto greenIn = [&](const Image8& picture, uint32_t x0, uint32_t x1) {
        int count = 0;
        for (uint32_t y = 29; y <= 34; ++y) {
            for (uint32_t x = x0; x < x1; ++x) count += isGreen(picture, x, y) ? 1 : 0;
        }
        return count;
    };
    const auto draw = [&](WorldShapePass pass, const MaterialComponent& quad) {
        h.ResetScene();
        displayEncodedScene(h.Registry(), glm::vec3(0.2f));
        addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(2.0f, 2.0f), quad);
        // From x = -1.5 to 1.5: columns 8 to 56, so columns 16 to 48 are behind the quad and 8 to 16 and 48 to 56 are clear.
        h.Shapes().AddLine(glm::vec3(-1.5f, kLineY, kBehind), glm::vec3(1.5f, kLineY, kBehind), green, pass);
        h.Render(sceneCamera());
        return h.Composited();
    };

    // The quad's own colour where the line is not: it is drawn, and it is opaque red.
    const auto redAt = [](const Image8& picture, uint32_t x, uint32_t y) {
        return picture.At(x, y, 0) > 230 && picture.At(x, y, 1) < 24 && picture.At(x, y, 2) < 24;
    };

    const Image8 overlay = draw(WorldShapePass::Overlay, flatColor(glm::vec3(1.0f, 0.0f, 0.0f)));
    const Image8 tested = draw(WorldShapePass::DepthTested, flatColor(glm::vec3(1.0f, 0.0f, 0.0f)));
    CHECK_MSG(redAt(overlay, 32, 22) && redAt(tested, 32, 22), "the opaque quad is drawn, red, away from the line");
    CHECK_MSG(greenIn(overlay, 20, 44) >= 24, "an overlay line shows through the opaque quad in front of it: " +
                                                   std::to_string(greenIn(overlay, 20, 44)) + " green pixels in the band");
    CHECK_MSG(greenIn(tested, 20, 44) == 0, "the same line in the depth-tested list is hidden by it: " +
                                                std::to_string(greenIn(tested, 20, 44)) + " green pixels in the band");
    CHECK_MSG(greenIn(overlay, 9, 15) >= 6 && greenIn(tested, 9, 15) >= 6,
              "and in the clear area both lists draw it, in the line's own colour: " + std::to_string(greenIn(overlay, 9, 15)) +
                  " and " + std::to_string(greenIn(tested, 9, 15)));
    CHECK_MSG(greenIn(overlay, 49, 55) >= 6 && greenIn(tested, 49, 55) >= 6, "on both sides of the quad");

    // Blended: red at half alpha over the grey. It writes no depth, so the depth-tested line behind it is drawn over it.
    MaterialComponent blended = flatColor(glm::vec3(1.0f, 0.0f, 0.0f));
    blended.transparent = true;
    blended.albedoColor.a = 0.5f;
    const Image8 behindBlended = draw(WorldShapePass::DepthTested, blended);
    CHECK_MSG(greenIn(behindBlended, 20, 44) >= 24,
              "a depth-tested line behind a BLENDED quad is not hidden by it: " + std::to_string(greenIn(behindBlended, 20, 44)) +
                  " green pixels in the band");
    // And the blended quad really was drawn there: half red over the grey 0.2 (51), (153, 25.5, 25.5), within two counts.
    CHECK_MSG(std::abs(static_cast<int>(behindBlended.At(32, 22, 0)) - 153) <= 2 &&
                  std::abs(static_cast<int>(behindBlended.At(32, 22, 1)) - 26) <= 2,
              "the blended quad is there, half red over the background: " + describePixel(behindBlended, 32, 22));
}

void testAFrameThatIsNotDrawnDropsTheShapesEmittedForIt(DeviceFixture& f, FrameHarness& h) {
    // DrawFrame consumes and clears the world shapes in the frame it DRAWS. A frame that is not drawn - the window was resized
    // (the swapchain is recreated and the frame returns), the swapchain was out of date at acquire, the surface was lost - left
    // before that point with the shapes still in the buffer, so the next frame appended its own on top: the same lines drawn
    // twice, and for a view that fills the shared ceiling (the physics debug view of a big scene), the next emission refused
    // whole. Nothing emitted every frame had exercised it before. The shapes are for the frame they were emitted for.
#if SUPERSONIC_WINDOW_GLFW
    h.ResetScene();
    displayEncodedScene(h.Registry(), glm::vec3(0.0f));
    const glm::vec4 green(0.0f, 1.0f, 0.0f, 1.0f);
    h.Render(sceneCamera());
    h.Shapes().AddLine(glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), green);
    h.Render(sceneCamera());
    CHECK_MSG(h.Shapes().Empty(), "a frame that is drawn consumes the shapes emitted for it");

    // The window's size changes: the callback raises the flag, and the next DrawFrame recreates the swapchain and returns.
    GLFWwindow* native = f.window->GetNativeWindow();
    int width = 0;
    int height = 0;
    glfwGetWindowSize(native, &width, &height);
    glfwSetWindowSize(native, width + 16, height + 16);
    f.window->PollEvents();
    // A window system delivers the resize as an event some time after the request (an X server does, to a window that is not
    // mapped); wait for it, a little at a time, rather than assume it is here.
    for (int attempt = 0; attempt < 20 && !f.window->IsResized(); ++attempt) glfwWaitEventsTimeout(0.1);
    if (!f.window->IsResized()) {
        std::printf("test_gpupass: the not-drawn-frame case NOT CHECKED here: this window system raised no resize for a hidden window\n");
        return;
    }
    h.Shapes().AddLine(glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), green);
    h.Shapes().AddLine(glm::vec3(-1.0f, 0.5f, 0.0f), glm::vec3(1.0f, 0.5f, 0.0f), green, WorldShapePass::Overlay);
    h.Render(sceneCamera());
    CHECK_MSG(!f.window->IsResized(), "the frame did take the early return: the swapchain was recreated and the flag taken");
    CHECK_MSG(h.Shapes().Empty() && h.Shapes().DroppedVertices() == 0,
              "a frame that was not drawn does not keep the shapes emitted for it: " + std::to_string(h.Shapes().Vertices().size()) +
                  " depth-tested and " + std::to_string(h.Shapes().OverlayVertices().size()) + " overlay vertices left");

    // And the next frame draws only its own.
    h.Shapes().AddLine(glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), green);
    h.Render(sceneCamera());
    CHECK_MSG(h.Shapes().Empty(), "the frame after it draws and consumes its own");
#else
    (void)f;
    (void)h;
#endif
}

// What a swapchain was built with, by the name it reports, as the pure rule would choose it from what the surface lists.
PresentMode presentModeNamed(const std::string& name) {
    for (const PresentMode mode : {PresentMode::Immediate, PresentMode::Mailbox, PresentMode::Fifo, PresentMode::FifoRelaxed}) {
        if (name == PresentModeName(mode)) return mode;
    }
    return PresentMode::Fifo;
}

void testAPresentRequestRebuildsTheSwapchainOnceAndTheShapePipelinesSurviveIt(FrameHarness& h) {
    // S9. The swapchain takes a present preference, builds it, counts its builds, and a request equal to what is in force costs
    // nothing: DrawFrame does not draw in the frame it rebuilds in, so a game that re-asked every frame would otherwise see
    // nothing drawn. And the rebuild leaves the scene's own pipelines alone: the physics debug view's two shape pipelines (the
    // depth-tested one and the overlay one, S22a) are built against the OFFSCREEN pass and must draw exactly as before it.
    VulkanSwapchain& swapchain = h.Swapchain();
    VulkanRenderer& renderer = h.Renderer();
    const glm::vec4 green(0.0f, 1.0f, 0.0f, 1.0f);

    h.ResetScene();
    displayEncodedScene(h.Registry(), glm::vec3(0.2f));
    h.Render(sceneCamera());

    std::vector<PresentMode> offered;
    for (const std::string& name : swapchain.PresentModesOffered()) offered.push_back(presentModeNamed(name));
    CHECK_MSG(!offered.empty() && std::find(offered.begin(), offered.end(), PresentMode::Fifo) != offered.end(),
              "the surface lists its modes, and FIFO is among them (the specification guarantees it)");
    CHECK_MSG(swapchain.Preference() == PresentPreference::Auto && !swapchain.PreferenceOwed(), "built as Auto, as every swapchain has been");
    CHECK_MSG(swapchain.PresentModeName() == PresentModeName(ChoosePresentMode(PresentPreference::Auto, offered).mode),
              "and Auto is the old rule on this surface: " + swapchain.PresentModeName());
    const uint32_t builds = swapchain.BuildCount();
    CHECK_MSG(builds >= 1, "the swapchain counts its builds, and has made one");

    // A request equal to what is in force: nothing is owed, nothing is rebuilt, and the frame is drawn (its shapes consumed).
    for (int i = 0; i < 5; ++i) renderer.RequestPresentPreference(PresentPreference::Auto);
    CHECK_MSG(!swapchain.PreferenceOwed(), "five requests for the preference in force owe nothing");
    h.Shapes().AddLine(glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), green);
    h.Render(sceneCamera());
    CHECK_MSG(h.Shapes().Empty() && swapchain.BuildCount() == builds, "so the frame is drawn, and the swapchain is the one it was");

    // A different one, asked for many times: owed once, built once, in the frame that is not drawn.
    for (int i = 0; i < 5; ++i) renderer.RequestPresentPreference(PresentPreference::Vsync);
    CHECK_MSG(swapchain.PreferenceOwed() && swapchain.Preference() == PresentPreference::Auto,
              "owed until built (what it is built with is still Auto)");
    h.Shapes().AddLine(glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), green);
    h.Shapes().AddLine(glm::vec3(-1.0f, 0.5f, 0.0f), glm::vec3(1.0f, 0.5f, 0.0f), green, WorldShapePass::Overlay);
    h.Render(sceneCamera());
    CHECK_MSG(swapchain.BuildCount() == builds + 1 && !swapchain.PreferenceOwed() && swapchain.Preference() == PresentPreference::Vsync,
              "one rebuild, and nothing owed after it: " + std::to_string(swapchain.BuildCount() - builds) + " build(s)");
    CHECK_MSG(swapchain.PresentModeName() == "Fifo", "Vsync is FIFO: " + swapchain.PresentModeName());
    CHECK_MSG(h.Shapes().Empty() && h.Shapes().DroppedVertices() == 0,
              "the frame the rebuild happened in is not drawn, and drops the shapes emitted for it, as a resize does");
    h.Render(sceneCamera());
    CHECK_MSG(swapchain.BuildCount() == builds + 1, "and the next frame draws on the new swapchain without another");

    // BOTH shape pipelines still draw on it: a green line BEHIND an opaque red quad shows through it in the overlay list and is
    // hidden from it in the depth-tested one (S22a's own case, on the rebuilt swapchain).
    constexpr float kLineY = 0.03f;
    const auto greenBand = [&](WorldShapePass pass) {
        h.ResetScene();
        displayEncodedScene(h.Registry(), glm::vec3(0.2f));
        addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(2.0f, 2.0f), flatColor(glm::vec3(1.0f, 0.0f, 0.0f)));
        h.Shapes().AddLine(glm::vec3(-1.5f, kLineY, -2.0f), glm::vec3(1.5f, kLineY, -2.0f), green, pass);
        h.Render(sceneCamera());
        const Image8 picture = h.Composited();
        int count = 0;
        for (uint32_t y = 29; y <= 34; ++y) {
            for (uint32_t x = 20; x < 44; ++x) {
                count += (picture.At(x, y, 0) < 24 && picture.At(x, y, 1) > 230 && picture.At(x, y, 2) < 24) ? 1 : 0;
            }
        }
        return count;
    };
    CHECK_MSG(greenBand(WorldShapePass::Overlay) >= 24, "after the rebuild the overlay pipeline still draws through the quad");
    CHECK_MSG(greenBand(WorldShapePass::DepthTested) == 0, "and the depth-tested one is still hidden by it");

    // Each preference builds what the pure rule chooses from what this surface lists; the way back to Auto is the old rule again.
    for (const PresentPreference preference : {PresentPreference::Uncapped, PresentPreference::Adaptive, PresentPreference::Auto}) {
        std::vector<PresentMode> now;
        for (const std::string& name : swapchain.PresentModesOffered()) now.push_back(presentModeNamed(name));
        const uint32_t before = swapchain.BuildCount();
        renderer.RequestPresentPreference(preference);
        h.Render(sceneCamera());
        CHECK_MSG(swapchain.BuildCount() == before + 1, std::string("a rebuild for ") + PresentPreferenceName(preference));
        const PresentChoice choice = ChoosePresentMode(preference, now);
        CHECK_MSG(swapchain.PresentModeName() == PresentModeName(choice.mode),
                  std::string("asked ") + PresentPreferenceName(preference) + ", this surface gives " + swapchain.PresentModeName() +
                      ", the rule says " + PresentModeName(choice.mode));
    }
    h.Render(sceneCamera());
    CHECK_MSG(h.Shapes().Empty(), "and drawing carries on");
}

void testACursorModeChangedBehindTheEnginesBackIsFoundAndPutBack(DeviceFixture& f) {
    // S9 (the diagnostic half of the ImGui cursor finding). The engine applies the cursor mode once and caches what it applied,
    // and ImGui's GLFW backend writes the cursor mode itself every frame (ImGui_ImplGlfw_UpdateMouseCursor, called from
    // NewFrame): so by the source reading a Hidden pointer was put back to the normal arrow within the frame it was applied, and
    // the engine never knew. ApplyCursorMode now asks the window what it HOLDS and, when that is not what the engine last
    // applied, counts it, says so once, and applies the mode again. This is that, with the window written to directly where the
    // backend would have written. (A hidden window under Xvfb has no focus, so the engine's own request is Normal here; the
    // detection does not depend on the mode, only on the window's holding something else.)
#if SUPERSONIC_WINDOW_GLFW
    GLFWwindow* native = f.window->GetNativeWindow();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    InputPolling::ApplyCursorMode(*f.window);   // the engine has applied what it wants and knows it
    CHECK_MSG(glfwGetInputMode(native, GLFW_CURSOR) == GLFW_CURSOR_NORMAL, "the window holds the arrow");

    const int before = InputPolling::CursorModeOverrides();
    InputPolling::ApplyCursorMode(*f.window);
    InputPolling::ApplyCursorMode(*f.window);
    CHECK_MSG(InputPolling::CursorModeOverrides() == before, "a window nobody touched is found as it was left (the control)");

    glfwSetInputMode(native, GLFW_CURSOR, GLFW_CURSOR_HIDDEN);   // what the backend does to a mode that is not Locked
    InputPolling::ApplyCursorMode(*f.window);
    CHECK_MSG(InputPolling::CursorModeOverrides() == before + 1, "a mode changed behind the engine's back is counted");
    CHECK_MSG(glfwGetInputMode(native, GLFW_CURSOR) == GLFW_CURSOR_NORMAL, "and put back");
    InputPolling::ApplyCursorMode(*f.window);
    CHECK_MSG(InputPolling::CursorModeOverrides() == before + 1, "once it is back, nothing more is found");

    glfwSetInputMode(native, GLFW_CURSOR, GLFW_CURSOR_HIDDEN);
    InputPolling::ApplyCursorMode(*f.window);
    glfwSetInputMode(native, GLFW_CURSOR, GLFW_CURSOR_HIDDEN);
    InputPolling::ApplyCursorMode(*f.window);
    CHECK_MSG(InputPolling::CursorModeOverrides() == before + 3, "every occurrence is counted");

    int warned = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level == Log::Level::Warning && entry.category == "Input" &&
            entry.message.find("behind the engine's back") != std::string::npos) {
            ++warned;
        }
    }
    CHECK_MSG(warned == 1, "and said once, not once a frame: " + std::to_string(warned) + " warning(s)");
    CHECK_MSG(glfwGetInputMode(native, GLFW_CURSOR) == GLFW_CURSOR_NORMAL, "the window ends as the engine wants it");
#else
    (void)f;
#endif
}

void testTheEngineOwnedShapeStopsImGuiWritingTheCursorMode(DeviceFixture& f, FrameHarness& h) {
    // S9, the fix half of the ImGui finding, against the REAL backend on the fixture's window. ImGui_ImplGlfw_NewFrame runs
    // ImGui_ImplGlfw_UpdateMouseCursor, which ends in glfwSetInputMode(GLFW_CURSOR, GLFW_CURSOR_NORMAL) for any mode but
    // DISABLED unless ImGuiConfigFlags_NoMouseCursorChange is set. The window is written to Hidden the way the engine applies it,
    // one ImGui frame is run, and what the window holds is read: Normal without the flag (the finding, which is now seen and not
    // only read), still Hidden with it. The flag is set by the app's own helper from the effective mode, so the case also holds
    // that an engine-owned shape sets it and a vetoed one clears it. What the OS pointer then looks like is the owner's
    // laptops' (the f0 pair): this is the state GLFW stores.
#if SUPERSONIC_WINDOW_GLFW
    GLFWwindow* native = f.window->GetNativeWindow();
    const auto oneImGuiFrame = [&] {
        h.Renderer().NewImGuiFrame();
        ImGui::Render();
    };

    // A window no frame of ImGui's has touched yet may hold anything: settle it.
    glfwSetInputMode(native, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
    oneImGuiFrame();

    // The finding: with the engine claiming nothing, ImGui puts a Hidden pointer back.
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    ApplyCursorShapeOwnership(ImGui::GetIO());
    CHECK_MSG((ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NoMouseCursorChange) == 0, "in Normal the engine claims nothing");
    glfwSetInputMode(native, GLFW_CURSOR, GLFW_CURSOR_HIDDEN);
    oneImGuiFrame();
    CHECK_MSG(glfwGetInputMode(native, GLFW_CURSOR) == GLFW_CURSOR_NORMAL,
              "without the flag the backend wrote Normal over a Hidden pointer within one frame (the finding)");

    // The fix: the engine owns the shape of a Hidden pointer, the helper sets the flag, and the backend leaves the window alone.
    Input::SetCursorMode(CursorMode::Hidden);
    ApplyCursorShapeOwnership(ImGui::GetIO());
    CHECK_MSG((ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NoMouseCursorChange) != 0, "a Hidden pointer sets the flag");
    glfwSetInputMode(native, GLFW_CURSOR, GLFW_CURSOR_HIDDEN);
    for (int frame = 0; frame < 5; ++frame) oneImGuiFrame();
    CHECK_MSG(glfwGetInputMode(native, GLFW_CURSOR) == GLFW_CURSOR_HIDDEN, "with the flag, five frames later it is still Hidden");

    // Back to Normal hands the shape back: the flag is cleared, and the backend writes Normal again (it invalidated its cached
    // cursor on the early return, so it also sets the arrow).
    Input::SetCursorMode(CursorMode::Normal);
    ApplyCursorShapeOwnership(ImGui::GetIO());
    CHECK_MSG((ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NoMouseCursorChange) == 0, "returning to Normal clears the flag");
    oneImGuiFrame();
    CHECK_MSG(glfwGetInputMode(native, GLFW_CURSOR) == GLFW_CURSOR_NORMAL, "and ImGui owns the pointer's shape again");

    // A request the host vetoes is Normal: ImGui keeps the shape (the editor's text caret and resize arrows).
    Input::SetCursorMode(CursorMode::Hidden);
    Input::SuppressCursorCapture(true);
    ApplyCursorShapeOwnership(ImGui::GetIO());
    CHECK_MSG((ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NoMouseCursorChange) == 0, "a vetoed request claims nothing");
    Input::SuppressCursorCapture(false);
    Input::SetCursorMode(CursorMode::Normal);
    ApplyCursorShapeOwnership(ImGui::GetIO());
    glfwSetInputMode(native, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
#else
    (void)f;
    (void)h;
#endif
}

// HK5 step 2: how far the sun's shadows reach is the scene's (RenderSettings::shadowDistance), handed to the cascades. A floor 110 units in front of the camera and a
// caster 20 units in front of it, lit at 45 degrees from the right, so that the caster's shadow falls in the middle of the picture. A reach of 60 (what a scene that says
// nothing gets) leaves the floor lit; a reach of 200 shadows it; and naming 60 and 0.85 is the picture of naming neither. The oracle is the geometry: inside the shadow the
// floor is darker than beside it, never a recorded picture.
void testTheSunsShadowReachesAsFarAsTheSceneSays(DeviceFixture& f, FrameHarness& h) {
    if (f.device->UsesCompactSceneSet()) return;   // no lit surface, so no shadow to look at
    h.ResetScene();
    entt::registry& registry = h.Registry();
    linearScene(registry);

    CameraComponent camera = sceneCamera();
    camera.orthoHeight = 40.0f;   // the picture is x and y from -20 to 20
    camera.farPlane = 150.0f;

    MaterialComponent matte;
    matte.albedoColor = glm::vec4(1.0f);
    matte.roughness = 1.0f;
    matte.metallic = 0.0f;
    const entt::entity floorQuad = addQuad(registry, glm::vec2(0.0f), glm::vec2(60.0f, 60.0f), matte);
    registry.get<TransformComponent>(floorQuad).position.z = -100.0f;
    registry.get<RenderableComponent>(floorQuad).castsShadow = false;
    // The caster stands to the right: its shadow falls 20 units to the left of it, on x = 0, and the camera sees past it. A slab and not a quad: the shadow pass culls front
    // faces, so a single-sided quad lit from its front is not in it.
    const entt::entity caster = addQuad(registry, glm::vec2(20.0f, 0.0f), glm::vec2(14.0f, 14.0f), matte);
    registry.get<MeshComponent>(caster).primitiveType = "Cube";
    registry.get<TransformComponent>(caster).position.z = -80.0f;
    registry.get<RenderableComponent>(caster).castsShadow = true;

    const entt::entity sun = registry.create();
    registry.emplace<TransformComponent>(sun);
    LightComponent& light = registry.emplace<LightComponent>(sun);
    light.direction = glm::vec3(1.0f, 0.0f, 1.0f);
    light.color = glm::vec3(1.0f);
    light.intensity = 2.0f;
    light.castsShadow = true;

    const auto picture = [&](float distance, float lambda) {
        RenderSettings settings = registry.ctx().get<RenderSettings>();
        settings.shadowDistance = distance;
        settings.shadowSplitLambda = lambda;
        registry.ctx().insert_or_assign<RenderSettings>(RenderSettings(settings));
        h.Render(camera);
        return h.SceneHdr();
    };
    // Green of the floor at the shadow's centre (the middle of the picture) and beside it (world x = -15).
    const auto inside = [](const ImageF& scene) { return scene.At(32, 32, 1); };
    const auto beside = [](const ImageF& scene) { return scene.At(8, 32, 1); };

    h.Render(camera);
    const ImageF silent = h.SceneHdr();
    CHECK_MSG(std::fabs(inside(silent) - beside(silent)) < 0.02f * beside(silent),
              "at the default 60 units a floor 110 away is lit: " + std::to_string(inside(silent)) + " beside " + std::to_string(beside(silent)));
    CHECK_MSG(beside(silent) > 0.2f, "and lit enough for a shadow to show: " + std::to_string(beside(silent)));

    const ImageF named = picture(60.0f, 0.85f);
    bool samePixels = true;
    for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) {
            for (uint32_t c = 0; c < 4; ++c) samePixels = samePixels && silent.At(x, y, c) == named.At(x, y, c);
        }
    }
    CHECK_MSG(samePixels, "naming 60 and 0.85 is the picture of naming neither");

    // The camera's own far plane (150) caps a reach of 500, which is said once, not once a frame.
    std::ostringstream captured;
    std::streambuf* const previous = std::cout.rdbuf(captured.rdbuf());
    const ImageF far = picture(500.0f, 0.85f);
    h.Render(camera, 3);
    std::cout.rdbuf(previous);
    std::cout << captured.str();
    size_t said = 0;
    const std::string log = captured.str();
    for (size_t at = log.find("Sun shadows reach"); at != std::string::npos; at = log.find("Sun shadows reach", at + 1)) ++said;
    CHECK_EQ(said, size_t{1});
    CHECK_MSG(inside(far) < 0.7f * beside(far), "a reach past the floor shadows it: " + std::to_string(inside(far)) + " beside " + std::to_string(beside(far)));
    CHECK_MSG(std::fabs(beside(far) - beside(silent)) < 0.02f * beside(silent), "and what is beside the shadow is lit as before");

    // The split lambda reaches the cascades too: it moves the texel grid under the shadow's edge.
    const ImageF even = picture(150.0f, 0.0f);
    const ImageF bunched = picture(150.0f, 1.0f);
    bool differs = false;
    for (uint32_t y = 0; y < kSize && !differs; ++y) {
        for (uint32_t x = 0; x < kSize && !differs; ++x) differs = std::fabs(even.At(x, y, 1) - bunched.At(x, y, 1)) > 0.01f;
    }
    CHECK_MSG(differs, "splits spaced evenly and logarithmically draw different edges");

    // A player's cap (ShadowQualityControl) shortens what the scene asks, and taking the cap away gives it back.
    ShadowQualityControl control;
    control.RequestDistanceCap(60.0f);
    h.Renderer().ApplyShadowQuality(control);
    const ImageF capped = picture(500.0f, 0.85f);
    CHECK_MSG(std::fabs(inside(capped) - beside(capped)) < 0.02f * beside(capped), "a cap of 60 leaves the floor lit: " + std::to_string(inside(capped)) + " beside " + std::to_string(beside(capped)));
    control.RequestDistanceCap(0.0f);
    h.Renderer().ApplyShadowQuality(control);
    const ImageF uncapped = picture(500.0f, 0.85f);
    CHECK_MSG(inside(uncapped) < 0.7f * beside(uncapped), "and no cap, shadowed again: " + std::to_string(inside(uncapped)) + " beside " + std::to_string(beside(uncapped)));
}

// HK5 step 3: a point lamp's cube at its own size, and its shadow where the geometry says. A thin slab between the lamp and a floor: the slab's edges projected from the lamp
// give the shadow's edges on the floor, and the floor pixels inside them are dark and those outside lit, at every cube size. Compared against the same scene with the slab not
// casting, so that the lamp's falloff is no part of the oracle.
void testAPointLampsShadowIsWhereTheGeometrySaysAtEveryCubeSize(DeviceFixture& f) {
    if (f.device->UsesCompactSceneSet()) return;   // no lit surface
    for (const uint32_t size : {512u, 1024u, 3072u}) {
        const std::string label = std::to_string(size) + " cube";
        const ShadowMapSizes sizes{64, size, 64};
        FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1, true, 64, false, &sizes);
        CHECK_MSG(h.Renderer().GetShadowMapSizes() == sizes, label + ": the maps are the sizes asked for");

        entt::registry& registry = h.Registry();
        linearScene(registry);
        CameraComponent camera = sceneCamera();
        camera.orthoHeight = 8.0f;   // the picture is x and y from -4 to 4
        MaterialComponent matte;
        matte.albedoColor = glm::vec4(1.0f);
        matte.roughness = 1.0f;
        matte.metallic = 0.0f;
        const entt::entity floorQuad = addQuad(registry, glm::vec2(0.0f), glm::vec2(12.0f, 12.0f), matte);
        registry.get<RenderableComponent>(floorQuad).castsShadow = false;
        // 0.6 wide at z = 2, halfway between a lamp at (-1, 0, 4) and the floor, and thin, so that its silhouette is its face: its shadow is x in [0.4, 1.6], y in [-0.6, 0.6].
        const entt::entity slab = addQuad(registry, glm::vec2(0.0f), glm::vec2(0.6f, 0.6f), matte);
        registry.get<MeshComponent>(slab).primitiveType = "Cube";
        registry.get<TransformComponent>(slab).position.z = 2.0f;
        registry.get<TransformComponent>(slab).scale.z = 0.01f;

        const entt::entity lamp = registry.create();
        registry.emplace<TransformComponent>(lamp).position = glm::vec3(-1.0f, 0.0f, 4.0f);
        LightComponent& light = registry.emplace<LightComponent>(lamp);
        light.type = static_cast<int>(LightType::Point);
        light.color = glm::vec3(1.0f);
        light.intensity = 40.0f;
        light.range = 30.0f;
        light.castsShadow = true;

        registry.get<RenderableComponent>(slab).castsShadow = false;
        h.Render(camera);
        const ImageF open = h.SceneHdr();
        registry.get<RenderableComponent>(slab).castsShadow = true;
        h.Render(camera);
        const ImageF shadowed = h.SceneHdr();

        // The floor along y = 0 and along the middle of the shadow (x = 1.0): each pixel a margin clear of an edge is held to the geometry.
        const float edgeX0 = -1.0f + 0.7f * (4.0f / 2.005f), edgeX1 = -1.0f + 1.3f * (4.0f / 1.995f);
        const float edgeY = 0.3f * (4.0f / 1.995f);
        constexpr float kMargin = 0.15f;
        int dark = 0, litOutside = 0, wrong = 0;
        std::string first;
        const auto judge = [&](uint32_t px, uint32_t py) {
            const glm::vec2 at((static_cast<float>(px) + 0.5f) / 64.0f * 8.0f - 4.0f, 4.0f - (static_cast<float>(py) + 0.5f) / 64.0f * 8.0f);
            if (std::fabs(at.x) < 0.45f && std::fabs(at.y) < 0.45f) return;   // the slab itself is what the camera sees there
            const float ratio = shadowed.At(px, py, 1) / std::max(open.At(px, py, 1), 1e-4f);
            const bool inside = at.x > edgeX0 + kMargin && at.x < edgeX1 - kMargin && std::fabs(at.y) < edgeY - kMargin;
            const bool outside = at.x < edgeX0 - kMargin || at.x > edgeX1 + kMargin || std::fabs(at.y) > edgeY + kMargin;
            if (inside && ratio < 0.5f) ++dark;
            else if (outside && ratio > 0.95f) ++litOutside;
            else if (inside || outside) {
                ++wrong;
                if (first.empty()) first = "(" + std::to_string(at.x) + ", " + std::to_string(at.y) + ") ratio " + std::to_string(ratio);
            }
        };
        for (uint32_t px = 0; px < kSize; ++px) judge(px, 31);
        for (uint32_t py = 0; py < kSize; ++py) judge(40, py);   // x = 1.0625
        CHECK_MSG(wrong == 0, label + ": every pixel clear of an edge agrees with the geometry, first " + first);
        CHECK_MSG(dark >= 10 && litOutside >= 60, label + ": and both kinds were looked at: " + std::to_string(dark) + " dark, " + std::to_string(litOutside) + " lit");
    }
}

// HK5 step 4: the maps replaced while the renderer runs. A pass does not know the size of its map, so only the renderer forgetting what it had drawn makes the new images
// hold the shadow; a replacement by the same sizes is nothing; one that fails keeps the old maps; and the sizes come from ShadowQualityControl, where 0 is the launch's. The sizes
// are read off the images too (GetShadowImageShape), since a renderer that recorded a new size and kept drawing into the old image would pass every check of the numbers.
void testTheShadowMapsAreReplacedAtRunTime(DeviceFixture& f) {
    if (f.device->UsesCompactSceneSet()) return;   // no lit surface
    const ShadowMapSizes small{64, 64, 64};
    // A launch at a stated size says the size, and claims nothing about what the game casts: --shadow-maps 4096 states a size too.
    std::ostringstream launch;
    std::streambuf* const beforeLaunch = std::cout.rdbuf(launch.rdbuf());
    FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1, true, 64, false, &small);
    std::cout.rdbuf(beforeLaunch);
    CHECK_MSG(launch.str().find("Shadow maps at 64x64") != std::string::npos && launch.str().find("casts no shadow") == std::string::npos, launch.str());
    VulkanRenderer& renderer = h.Renderer();

    // The images at these sides: the sun's, the point lamps' cubes and the spot lamps' array.
    const auto madeAt = [&](uint32_t sun, uint32_t lamps, const std::string& when) {
        const VulkanRenderer::ShadowImageShape shape = renderer.GetShadowImageShape();
        CHECK_MSG(shape.sunSide == sun && shape.cubeSide == lamps && shape.spotSide == lamps,
                  when + ": the images are " + std::to_string(shape.sunSide) + ", " + std::to_string(shape.cubeSide) + " and " + std::to_string(shape.spotSide));
    };
    madeAt(64, 64, "at launch");

    for (const LightType kind : {LightType::Directional, LightType::Point, LightType::Spot}) {
        const std::string name = kind == LightType::Directional ? "the sun" : kind == LightType::Point ? "a point lamp" : "a spot lamp";
        h.ResetScene();
        entt::registry& registry = h.Registry();
        linearScene(registry);
        CameraComponent camera = sceneCamera();
        camera.orthoHeight = 8.0f;
        MaterialComponent matte;
        matte.albedoColor = glm::vec4(1.0f);
        matte.roughness = 1.0f;
        matte.metallic = 0.0f;
        const entt::entity floorQuad = addQuad(registry, glm::vec2(0.0f), glm::vec2(12.0f, 12.0f), matte);
        registry.get<RenderableComponent>(floorQuad).castsShadow = false;
        // The cube-size test's slab and lamp: its shadow is x in [0.4, 1.6], y in [-0.6, 0.6]. The sun's cascades are far coarser than a lamp's map at 64, so its slab is wider
        // and its shadow x in [0.31, 1.81], y in [-0.75, 0.75].
        const entt::entity slab = addQuad(registry, glm::vec2(0.0f), glm::vec2(kind == LightType::Directional ? 1.5f : 0.6f, kind == LightType::Directional ? 1.5f : 0.6f), matte);
        registry.get<MeshComponent>(slab).primitiveType = "Cube";
        registry.get<TransformComponent>(slab).position.z = 2.0f;
        registry.get<TransformComponent>(slab).scale.z = 0.01f;
        const entt::entity lamp = registry.create();
        registry.emplace<TransformComponent>(lamp).position = glm::vec3(-1.0f, 0.0f, 4.0f);
        LightComponent& light = registry.emplace<LightComponent>(lamp);
        light.type = static_cast<int>(kind);
        // A spot's aim; a point lamp has none. A sun's points at the sun, from the left, so that what stands 2 above the floor shadows 1.06 to the right of itself.
        light.direction = kind == LightType::Directional ? glm::vec3(-0.53f, 0.0f, 1.0f) : glm::vec3(0.25f, 0.0f, -1.0f);
        light.innerAngle = 0.7f;
        light.outerAngle = 0.85f;
        light.color = glm::vec3(1.0f);
        light.intensity = kind == LightType::Directional ? 2.0f : 40.0f;
        light.range = 30.0f;
        light.castsShadow = true;

        registry.get<RenderableComponent>(slab).castsShadow = false;
        h.Render(camera);
        const ImageF open = h.SceneHdr();
        registry.get<RenderableComponent>(slab).castsShadow = true;

        // The middle of the shadow (x 1.06, y 0.06) is dark and a floor pixel beside it (y 1.5) is lit, as much as with nothing casting.
        const auto held = [&](const std::string& when) {
            h.Render(camera);
            const ImageF scene = h.SceneHdr();
            const float inside = scene.At(40, 31, 1) / std::max(open.At(40, 31, 1), 1e-4f);
            const float outside = scene.At(40, 20, 1) / std::max(open.At(40, 20, 1), 1e-4f);
            CHECK_MSG(inside < 0.5f && outside > 0.9f, name + " " + when + ": ratio " + std::to_string(inside) + " in the shadow, " + std::to_string(outside) + " beside it");
        };
        held("at 64");

        const uint64_t before = renderer.ShadowRebuilds();
        CHECK(renderer.ApplyShadowResolution(ShadowMapSizes{128, 128, 128}));
        CHECK_EQ(renderer.ShadowRebuilds(), before + 1);
        CHECK(renderer.GetShadowMapSizes() == (ShadowMapSizes{128, 128, 128}));
        madeAt(128, 128, name + " at 128");
        held("at 128, replaced");
        CHECK(renderer.ApplyShadowResolution(ShadowMapSizes{128, 128, 128}));
        CHECK_EQ(renderer.ShadowRebuilds(), before + 1);   // the same sizes are nothing

        renderer.FailNextShadowRebuildForTest();
        std::ostringstream captured;
        std::streambuf* const previous = std::cerr.rdbuf(captured.rdbuf());
        const bool made = renderer.ApplyShadowResolution(ShadowMapSizes{256, 256, 256});
        std::cerr.rdbuf(previous);
        CHECK(!made);
        CHECK_MSG(captured.str().find("could not be replaced") != std::string::npos && captured.str().find("256") != std::string::npos, captured.str());
        CHECK_EQ(renderer.ShadowRebuilds(), before + 1);
        CHECK(renderer.GetShadowMapSizes() == (ShadowMapSizes{128, 128, 128}));
        madeAt(128, 128, name + " after a replacement that failed");
        held("after a replacement that failed");

        CHECK(renderer.ApplyShadowResolution(small));
        madeAt(64, 64, name + " back at 64");
        held("back at 64");
    }

    // A size under 16 is 16.
    CHECK(renderer.ApplyShadowResolution(ShadowMapSizes{1, 8, 15}));
    CHECK(renderer.GetShadowMapSizes() == (ShadowMapSizes{16, 16, 16}));
    CHECK(renderer.ApplyShadowResolution(small));

    ShadowQualityControl control;
    const uint64_t before = renderer.ShadowRebuilds();
    renderer.ApplyShadowQuality(control);
    CHECK(control.CurrentSizes() == small && renderer.ShadowRebuilds() == before);
    control.RequestMapSizes(128, 32);
    renderer.ApplyShadowQuality(control);
    CHECK(renderer.GetShadowMapSizes() == (ShadowMapSizes{128, 32, 32}) && control.CurrentSizes() == renderer.GetShadowMapSizes());
    madeAt(128, 32, "what the control asked for");
    control.RequestMapSizes(0, 32);   // 0: the launch's
    renderer.ApplyShadowQuality(control);
    CHECK(renderer.GetShadowMapSizes() == (ShadowMapSizes{64, 32, 32}));
    control.RequestMapSizes(0, 0);
    renderer.ApplyShadowQuality(control);
    CHECK(renderer.GetShadowMapSizes() == small && renderer.ShadowRebuilds() == before + 3);
}

void testABiasedPipelineIsBuiltOnlyWhenADrawAsksForIt(FrameHarness& h) {
    // HK10: the three depth-biased variants are built on first use, so that a game that never sets a material's groundBias
    // pays for none of them. Counted on the renderer, and drawn through (the validation layers, where they are on, look at
    // every draw of this process: CheckValidationSilent at the end).
    h.ResetScene();
    CHECK_MSG(h.Renderer().GetBiasedPipelineCount() == 0, "no variant exists before anything is drawn");

    using BlendMode = MaterialComponent::BlendMode;
    const auto draw = [&](BlendMode blend, bool transparent, bool bias) {
        h.ResetScene();
        displayEncodedScene(h.Registry(), glm::vec3(0.2f));
        MaterialComponent material = flatColor(glm::vec3(0.5f, 0.25f, 0.75f));
        material.transparent = transparent;
        material.blend = blend;
        material.albedoColor.a = 0.5f;
        material.groundBias = bias;
        addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(2.0f, 2.0f), material);
        h.Render(sceneCamera());
    };

    draw(BlendMode::Alpha, true, false);
    draw(BlendMode::Additive, true, false);
    draw(BlendMode::Premultiplied, true, false);
    draw(BlendMode::Alpha, false, true);
    CHECK_MSG(h.Renderer().GetBiasedPipelineCount() == 0,
              "blended surfaces without the bias, and an opaque one with it, build no variant");

    draw(BlendMode::Alpha, true, true);
    CHECK_MSG(h.Renderer().GetBiasedPipelineCount() == 1, "the first biased draw builds the mixing variant");
    draw(BlendMode::Additive, true, true);
    draw(BlendMode::Premultiplied, true, true);
    CHECK_MSG(h.Renderer().GetBiasedPipelineCount() == 3, "and each other blend its own");
    draw(BlendMode::Alpha, true, true);
    draw(BlendMode::Additive, true, true);
    CHECK_MSG(h.Renderer().GetBiasedPipelineCount() == 3, "and none is built twice");
}

// HK9: a material that names a game's own fragment shader is drawn with it, and one whose shader cannot be built is drawn with the stock one.
// The shader (tests/SpirvFixtures.hpp) writes (record.albedoColor.r, world seconds, real seconds), so the picture shows the record carrying the
// material's numbers and the scene block carrying the clock. Every shader is built by the renderer's own registry, from a .spv on disk.
void testAMaterialNamingItsOwnShaderIsDrawnWithItAndABrokenOneIsNot(DeviceFixture& f, FrameHarness& h) {
    const std::string dir = scratchFile("surface", "").string();
    fs::create_directories(dir);
    const std::string good = dir + "/good.spv";
    const std::vector<char> code = SpirvFixtures::fragment(static_cast<uint32_t>(offsetof(UniformBufferObject, surfaceClock))).bytes();
    SpirvFixtures::write(good, code);
    std::vector<char> odd = code;
    odd.pop_back();
    SpirvFixtures::write(dir + "/odd.spv", odd);
    // A whole number of words with the entry point in it, cut off in the types: a partly written file.
    std::vector<char> cut = code;
    cut.resize(cut.size() / 2 / 4 * 4);
    SpirvFixtures::write(dir + "/cut.spv", cut);

    // What each quad is drawn from: stock grey, or the shader's numbers.
    const auto scene = [&](const std::string& path, bool transparent) {
        h.ResetScene();
        displayEncodedScene(h.Registry(), glm::vec3(0.0f));
        SurfaceClock& clock = SurfaceClock::Get(h.Registry());
        clock = SurfaceClock{};
        clock.Advance(0.4, 0.6);
        MaterialComponent material = flatColor(glm::vec3(0.5f));
        material.surfaceShaderPath = path;
        material.surfaceParams[0] = glm::vec4(0.2f);
        material.transparent = transparent;
        // Three quads of one mesh and maps, the middle one the shader's, so the pass must bind the shader and then the stock one again.
        MaterialComponent stock = flatColor(glm::vec3(0.5f));
        stock.transparent = transparent;
        addQuad(h.Registry(), glm::vec2(-1.2f, 0.0f), glm::vec2(0.8f), stock);
        addQuad(h.Registry(), glm::vec2(0.0f, 0.0f), glm::vec2(0.8f), material);
        addQuad(h.Registry(), glm::vec2(1.2f, 0.0f), glm::vec2(0.8f), stock);
        h.Render(sceneCamera());
        return h.Composited();
    };
    const auto isColor = [](const Image8& image, uint32_t x, int r, int g, int b) {
        return std::abs(image.At(x, kSize / 2, 0) - r) <= 1 && std::abs(image.At(x, kSize / 2, 1) - g) <= 1 &&
               std::abs(image.At(x, kSize / 2, 2) - b) <= 1;
    };
    const uint32_t left = 13, middle = 32, right = 51;

    // A compact scene set offers no surface shaders (SurfaceShaders::Acquire says so): such a material is drawn with the stock shader and counted.
    const bool offered = !f.device->UsesCompactSceneSet();
    const size_t built = offered ? 2u : 0u;
    for (const bool transparent : {false, true}) {
        const std::string label = transparent ? "blended" : "opaque";
        const Image8 picture = scene(good, transparent);
        const bool shaded = offered ? isColor(picture, middle, 51, 102, 153) : isColor(picture, middle, 128, 128, 128);
        CHECK_MSG(shaded, label + ": the shader's colour, or the stock one where none is offered: " + describePixel(picture, middle, kSize / 2));
        CHECK_MSG(isColor(picture, left, 128, 128, 128) && isColor(picture, right, 128, 128, 128),
                  label + ": the stock quads beside it are the stock colour: " + describePixel(picture, left, kSize / 2) +
                      describePixel(picture, right, kSize / 2));
        CHECK_EQ(h.Renderer().GetRenderStats().surfaceFallbacks, offered ? 0u : 1u);
    }
    CHECK_MSG(h.Renderer().GetSurfaceShaders()->Built() == built, "one pipeline a state: opaque and blended");

    for (const std::string& bad : {dir + "/missing.spv", dir + "/odd.spv", dir + "/cut.spv"}) {
        const Image8 picture = scene(bad, false);
        CHECK_MSG(isColor(picture, middle, 128, 128, 128), bad + ": drawn with the stock shader: " + describePixel(picture, middle, kSize / 2));
        CHECK_MSG(h.Renderer().GetRenderStats().surfaceFallbacks == 1, bad + ": one fallback counted");
    }
    CHECK_MSG(h.Renderer().GetSurfaceShaders()->Built() == built, "nothing was built for them");

    // Ids stand across a rebuild of the passes' pipelines, which this renderer does when its render pass is replaced.
    SurfaceShaders registry(
        [&f, &h](const std::string& path, const SurfaceVariant&) {
            VulkanPipeline::Options options{};
            return std::make_unique<VulkanPipeline>(f.device->GetDevice(), h.Offscreen().GetRenderPass(), "assets/shaders/vert.spv", path, options);
        },
        true);
    const uint32_t id = registry.Resolve(good, {});
    CHECK_MSG(id != 0 && registry.Resolve(good, {}) == id && registry.Built() == 1, "built once, one id");
    uint32_t rebuilt = 0;
    registry.Rebuild([&f, &h, &rebuilt](const std::string& path, const SurfaceVariant&) {
        ++rebuilt;
        VulkanPipeline::Options options{};
        return std::make_unique<VulkanPipeline>(f.device->GetDevice(), h.Offscreen().GetRenderPass(), "assets/shaders/vert.spv", path, options);
    });
    CHECK_MSG(rebuilt == 1 && registry.Built() == 1 && registry.Find(id, {}) != nullptr, "rebuilt under the same id");
    fs::remove_all(dir);
}

// HK9, step 5: the engine's three sample surface shaders against their CPU twins (renderer/SurfaceSamples.hpp). One quad turned about y, so that the rim
// of the hologram and the shield changes across it, drawn alone over a flat backdrop, read back from the HDR scene image at nine pixels and at two
// values of the world clock, and once in fog, which each sample applies as its header says: the lava and the hologram mix towards the fog colour, the
// shield is only dimmed. The backdrop is unlit, which fog leaves alone. The compiled samples are read from assets/shaders, where the engine's shader
// build writes them.
void testTheSampleSurfaceShadersAgreeWithTheirTwins(DeviceFixture& f, FrameHarness& h) {
    namespace Samples = Supersonic::SurfaceSamples;
    constexpr float kTurn = 0.9f;
    constexpr float kTolerance = 0.01f;
    constexpr float kFogDensity = 0.08f;   // about a third of the surface's own colour is lost at the ten units to it
    const glm::vec3 kFogColour(0.0f, 0.0f, 1.0f);
    const glm::vec3 kBackdrop(0.1f, 0.3f, 0.2f);
    const std::array<std::array<uint32_t, 2>, 9> points{{{{16, 16}}, {{32, 16}}, {{48, 16}}, {{16, 32}}, {{32, 32}}, {{48, 32}}, {{16, 48}}, {{32, 48}}, {{48, 48}}}};

    enum class Blend { Opaque, Alpha, Additive };
    struct Sample {
        const char* path;
        Blend blend;
        glm::vec4 param0;
        glm::vec4 param1;
        glm::vec4 (*twin)(const Samples::Fragment&);
    };
    const std::array<Sample, 3> samples{{
        {"assets/shaders/surface_lava.spv", Blend::Opaque, glm::vec4(2.0f, 0.6f, 0.1f, 0.45f), glm::vec4(0.05f, 0.02f, 0.01f, 0.35f), &Samples::Lava},
        {"assets/shaders/surface_hologram.spv", Blend::Alpha, glm::vec4(0.2f, 0.8f, 1.0f, 0.4f), glm::vec4(2.0f, 0.7f, 0.3f, 0.6f), &Samples::Hologram},
        {"assets/shaders/surface_shield.spv", Blend::Additive, glm::vec4(0.6f, 0.3f, 1.5f, 0.8f), glm::vec4(0.7f, 0.6f, 2.0f, 0.0f), &Samples::Shield},
    }};

    const bool offered = !f.device->UsesCompactSceneSet();
    for (const Sample& sample : samples) {
        const std::string label = fs::path(sample.path).stem().string();
        if (!fs::exists(sample.path)) {
            ::test::notChecked(label + ": " + sample.path + " is not built here");
            continue;
        }

        // One picture: the backdrop, and in front of it the turned quad.
        glm::mat4 model(1.0f);
        const auto draw = [&](double worldTime, const std::string& path, float fogDensity = 0.0f) {
            h.ResetScene();
            linearScene(h.Registry());
            RenderSettings& settings = h.Registry().ctx().get<RenderSettings>();
            settings.fogDensity = fogDensity;
            for (int c = 0; c < 3; ++c) settings.fogColor[c] = kFogColour[c];
            SurfaceClock& clock = SurfaceClock::Get(h.Registry());
            clock = SurfaceClock{};
            clock.Advance(worldTime, 0.0);
            const entt::entity backdrop = addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(kOrthoHeight + 1.0f), flatColor(kBackdrop));
            h.Registry().get<TransformComponent>(backdrop).position.z = -10.0f;
            MaterialComponent material = flatColor(glm::vec3(0.5f));
            material.surfaceShaderPath = path;
            material.surfaceParams[0] = sample.param0;
            material.surfaceParams[1] = sample.param1;
            material.transparent = sample.blend != Blend::Opaque;
            material.blend = sample.blend == Blend::Additive ? MaterialComponent::BlendMode::Additive : MaterialComponent::BlendMode::Alpha;
            const entt::entity quad = addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(8.0f, kOrthoHeight + 1.0f), material);
            TransformComponent& transform = h.Registry().get<TransformComponent>(quad);
            transform.rotation.y = kTurn;
            model = transform.getModelMatrix();
            h.Render(sceneCamera());
            return h.SceneHdr();
        };

        // What the picture should read at a pixel: the twin at the point of the quad under it, blended as the material says over the backdrop.
        // In fog, `addsColour` is the shield mixed towards the fog colour as the other two are, which it must not be.
        const auto expected = [&](const std::array<uint32_t, 2>& pixel, float worldTime, const glm::vec4& param0, const glm::vec4& param1,
                                  float fogDensity, bool addsColour) {
            const glm::vec3 normal = glm::normalize(glm::vec3(model[2]));
            const glm::vec3 origin(model[3]);
            const glm::vec2 flat = worldAt(pixel[0], pixel[1]);
            const glm::vec3 start(flat.x, flat.y, 10.0f);
            const glm::vec3 along(0.0f, 0.0f, -1.0f);
            const float t = glm::dot(origin - start, normal) / glm::dot(along, normal);

            Samples::Fragment fragment;
            fragment.world = start + along * t;
            fragment.normal = normal;
            fragment.camera = sceneCamera().position;
            fragment.worldTime = worldTime;
            fragment.param0 = param0;
            fragment.param1 = param1;
            glm::vec4 out = sample.twin(fragment);
            const float clear = FogVisibility(fragment.camera, fragment.world, fogDensity, 0.0f, 0.0f);
            const bool dimmed = sample.blend == Blend::Additive && !addsColour;
            out = glm::vec4(dimmed ? glm::vec3(out) * clear : glm::mix(kFogColour, glm::vec3(out), clear), out.a);
            if (sample.blend == Blend::Additive) return kBackdrop + glm::vec3(out) * out.a;
            if (sample.blend == Blend::Alpha) return glm::vec3(out) * out.a + kBackdrop * (1.0f - out.a);
            return glm::vec3(out);
        };
        const auto worst = [&](const ImageF& picture, float worldTime, const glm::vec4& param0, const glm::vec4& param1, float fogDensity = 0.0f,
                               bool addsColour = false) {
            float difference = 0.0f;
            for (const auto& pixel : points) {
                const glm::vec3 want = expected(pixel, worldTime, param0, param1, fogDensity, addsColour);
                for (uint32_t c = 0; c < 3; ++c) difference = std::max(difference, std::fabs(picture.At(pixel[0], pixel[1], c) - want[c]));
            }
            return difference;
        };

        constexpr double kFirst = 0.4, kSecond = 2.9;
        const ImageF first = draw(kFirst, sample.path);
        if (!offered) {
            // A compact scene set offers no surface shaders: the quad is the stock flat colour, blended as the material says (an additive one adds it to the
            // backdrop), and the fallback is counted.
            const float stockRed = sample.blend == Blend::Additive ? kBackdrop.r + 0.5f : 0.5f;
            CHECK_MSG(std::fabs(first.At(32, 32, 0) - stockRed) <= kTolerance,
                      label + ": drawn with the stock shader, reads " + std::to_string(first.At(32, 32, 0)));
            CHECK_MSG(h.Renderer().GetRenderStats().surfaceFallbacks == 1, label + ": one fallback counted");
            continue;
        }
        CHECK_MSG(h.Renderer().GetRenderStats().surfaceFallbacks == 0, label + ": drawn with its own shader");
        const float atFirst = worst(first, static_cast<float>(kFirst), sample.param0, sample.param1);
        CHECK_MSG(atFirst <= kTolerance, label + ": the twin at the first time, worst difference " + std::to_string(atFirst));

        // The controls: each must be seen to be wrong, or the check above could not fail.
        const glm::vec4 shifted0(sample.param0.y, sample.param0.z, sample.param0.w, sample.param0.x);
        CHECK_MSG(worst(first, static_cast<float>(kFirst), shifted0, sample.param1) > kTolerance, label + ": the twin with its first lanes shifted does not match");
        CHECK_MSG(worst(first, static_cast<float>(kFirst), sample.param1, sample.param0) > kTolerance, label + ": the twin with the two vectors swapped does not match");

        const ImageF second = draw(kSecond, sample.path);
        const float atSecond = worst(second, static_cast<float>(kSecond), sample.param0, sample.param1);
        CHECK_MSG(atSecond <= kTolerance, label + ": the twin at the second time, worst difference " + std::to_string(atSecond));
        CHECK_MSG(worst(second, static_cast<float>(kFirst), sample.param0, sample.param1) > kTolerance, label + ": the picture moved with the clock");

        const ImageF fogged = draw(kFirst, sample.path, kFogDensity);
        const float inFog = worst(fogged, static_cast<float>(kFirst), sample.param0, sample.param1, kFogDensity);
        CHECK_MSG(inFog <= kTolerance, label + ": the twin in fog, worst difference " + std::to_string(inFog));
        CHECK_MSG(worst(fogged, static_cast<float>(kFirst), sample.param0, sample.param1) > kTolerance, label + ": control: the fogged picture is not the clear one");
        if (sample.blend == Blend::Additive) {
            CHECK_MSG(worst(fogged, static_cast<float>(kFirst), sample.param0, sample.param1, kFogDensity, true) > kTolerance,
                      label + ": control: the fog dims what it adds and adds no fog colour");
        }

        const ImageF stock = draw(kFirst, std::string());
        CHECK_MSG(worst(stock, static_cast<float>(kFirst), sample.param0, sample.param1) > kTolerance, label + ": the stock picture is not the twin's");
    }
}

// HK10's calibrated oracle. A ground quad and a decal quad in one plane, the decal pushed AWAY from the camera by a gap the test finds
// itself: it doubles the gap from a ten-millionth of a unit until the unbiased decal stops showing through the ground, which is the
// smallest depth difference this rasteriser can tell, so the number is not tied to one driver. A biased decal at that gap must be
// drawn (within 1/255 of its blend), at two distances, under all three blends. A z-fighting picture is not an oracle: this is.
// Controls: with no bias the decal is gone at the gap; a material that is not blended ignores the flag; a nearer opaque quad still
// hides a biased decal (the bias removes a tie, it does not see through geometry); and on a tilted plane the bias reaches half a
// pixel of the surface's own depth slope, which the constant alone does not (the slope term).
// A material with a surface shader of its own (HK9) is drawn by that shader's own blended pipelines, so the same is asked of them.
void testTheGroundBiasRemovesATieAtAnyDistance(DeviceFixture& f, FrameHarness& h) {
    using BlendMode = MaterialComponent::BlendMode;
    const glm::vec3 groundColor(0.2f, 0.6f, 0.2f);
    const glm::vec3 decalColor(0.9f, 0.1f, 0.2f);
    const glm::vec3 blockerColor(0.1f, 0.2f, 0.9f);
    constexpr float kAlpha = 0.5f;
    // The surface shader (tests/SpirvFixtures.hpp) writes (surfaceParams[0].r, world seconds, real seconds, 1): kOwnColor, with the clock below.
    const glm::vec3 kOwnColor(0.2f, 0.4f, 0.6f);
    const std::string dir = scratchFile("surface-bias", "").string();
    fs::create_directories(dir);
    const std::string shader = dir + "/own.spv";
    SpirvFixtures::write(shader, SpirvFixtures::fragment(static_cast<uint32_t>(offsetof(UniformBufferObject, surfaceClock))).bytes());

    struct Decal {
        bool transparent{true};
        BlendMode blend{BlendMode::Alpha};
        bool bias{false};
        bool own{false};  // drawn with the surface shader
    };
    struct Shot {
        float cameraZ{10.0f};
        float tilt{0.0f};  // radians about x, both quads
    };
    const auto render = [&](const Shot& shot, float gap, const Decal& decal, bool blocker) {
        h.ResetScene();
        displayEncodedScene(h.Registry(), glm::vec3(0.0f));
        const auto place = [&](entt::entity entity, float z, float tilt) {
            TransformComponent& transform = h.Registry().get<TransformComponent>(entity);
            transform.position.z = z;
            transform.rotation.x = tilt;
        };
        place(addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(2.0f), flatColor(groundColor)), 0.0f, shot.tilt);
        MaterialComponent material = flatColor(decalColor);
        material.albedoColor.a = kAlpha;
        material.transparent = decal.transparent;
        material.blend = decal.blend;
        material.groundBias = decal.bias;
        if (decal.own) {
            material.surfaceShaderPath = shader;
            material.surfaceParams[0] = glm::vec4(kOwnColor.x);
            SurfaceClock& clock = SurfaceClock::Get(h.Registry());
            clock = SurfaceClock{};
            clock.Advance(kOwnColor.y, kOwnColor.z);
        }
        place(addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(2.0f), material), -gap, shot.tilt);
        if (blocker) place(addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(0.5f), flatColor(blockerColor)), 2.0f, 0.0f);
        CameraComponent camera = sceneCamera();
        camera.position.z = shot.cameraZ;
        h.Render(camera);
        return h.Composited();
    };

    // The centre pixel against a display colour, within one level.
    const auto reads = [](const Image8& picture, const glm::vec3& color) {
        for (uint32_t c = 0; c < 3; ++c) {
            const int expected = static_cast<int>(std::lround(std::min(color[static_cast<glm::length_t>(c)], 1.0f) * 255.0f));
            if (std::abs(static_cast<int>(picture.At(32, 32, c)) - expected) > 1) return false;
        }
        return true;
    };
    const glm::vec3 mixed = decalColor * kAlpha + groundColor * (1.0f - kAlpha);
    const glm::vec3 added = decalColor * kAlpha + groundColor;

    const Decal plain{true, BlendMode::Alpha, false};
    const Decal biased{true, BlendMode::Alpha, true};

    const auto check = [&](const Shot& shot, const std::string& label) {
        const Image8 tie = render(shot, 0.0f, plain, false);
        CHECK_MSG(reads(tie, mixed), label + ": at no gap the unbiased decal passes the lessOrEqual test and is drawn: " +
                                         describePixel(tie, 32, 32));

        float gap = 1e-7f;
        while (gap < 0.05f && !reads(render(shot, gap, plain, false), groundColor)) gap *= 2.0f;
        CHECK_MSG(gap < 0.05f, label + ": a gap at which the unbiased decal is hidden was found");
        std::printf("  ground bias %s: the unbiased decal is hidden from a gap of %g world units\n", label.c_str(), gap);

        const Image8 unbiased = render(shot, gap, plain, false);
        CHECK_MSG(reads(unbiased, groundColor), label + ": unbiased, the pixel is the ground's: " + describePixel(unbiased, 32, 32));
        const Image8 mix = render(shot, gap, biased, false);
        CHECK_MSG(reads(mix, mixed), label + ": biased, it is the decal mixed over the ground: " + describePixel(mix, 32, 32));
        const Image8 add = render(shot, gap, Decal{true, BlendMode::Additive, true}, false);
        CHECK_MSG(reads(add, added), label + ": the biased additive variant: " + describePixel(add, 32, 32));
        const Image8 pre = render(shot, gap, Decal{true, BlendMode::Premultiplied, true}, false);
        CHECK_MSG(reads(pre, mixed), label + ": the biased premultiplied variant: " + describePixel(pre, 32, 32));

        const Image8 solid = render(shot, gap, Decal{false, BlendMode::Alpha, true}, false);
        CHECK_MSG(reads(solid, groundColor), label + ": the flag on a surface that is not blended changes nothing: " +
                                                 describePixel(solid, 32, 32));
        const Image8 hidden = render(shot, gap, biased, true);
        CHECK_MSG(reads(hidden, blockerColor), label + ": and a nearer opaque quad still hides a biased decal: " +
                                                   describePixel(hidden, 32, 32));

        // A compact scene set offers no surface shaders, and there the draw is the stock one.
        if (f.device->UsesCompactSceneSet()) return;
        for (const BlendMode blend : {BlendMode::Alpha, BlendMode::Additive, BlendMode::Premultiplied}) {
            const std::string what = label + ", a surface shader, blend " + std::to_string(static_cast<int>(blend)) + ": ";
            const glm::vec3 want = blend == BlendMode::Additive ? kOwnColor + groundColor : kOwnColor;
            const Image8 own = render(shot, gap, Decal{true, blend, true, true}, false);
            CHECK_MSG(reads(own, want), what + "biased, the shader's colour over the ground: " + describePixel(own, 32, 32));
            CHECK_EQ(h.Renderer().GetRenderStats().surfaceFallbacks, 0u);
            const Image8 control = render(shot, gap, Decal{true, blend, false, true}, false);
            CHECK_MSG(reads(control, groundColor), what + "CONTROL unbiased, the ground: " + describePixel(control, 32, 32));
        }
    };

    check(Shot{10.0f, 0.0f}, "10 units away");
    check(Shot{60.0f, 0.0f}, "60 units away");
    const float tilt = glm::radians(60.0f);
    check(Shot{10.0f, tilt}, "tilted 60 degrees");

    // The slope term: a gap of half a pixel of this plane's own depth slope (one row is a sixteenth of a unit up, so tan(tilt)/16
    // further away), which is thousands of times the gap above and which only a slope factor reaches.
    const Shot slope{10.0f, tilt};
    const float halfPixel = 0.5f * std::tan(tilt) / 16.0f;
    const Image8 gone = render(slope, halfPixel, plain, false);
    CHECK_MSG(reads(gone, groundColor), "half a pixel of slope behind, unbiased: the ground: " + describePixel(gone, 32, 32));
    const Image8 reached = render(slope, halfPixel, biased, false);
    CHECK_MSG(reads(reached, mixed), "and the biased decal reaches it by its slope factor: " + describePixel(reached, 32, 32));
    if (!f.device->UsesCompactSceneSet()) {
        const Image8 own = render(slope, halfPixel, Decal{true, BlendMode::Alpha, true, true}, false);
        CHECK_MSG(reads(own, kOwnColor), "as does one with a surface shader: " + describePixel(own, 32, 32));
    }
    fs::remove_all(dir);
}

// --- textured particles (HK14) --------------------------------------------------------------------------------------------------------

// A picture of `width` x `height` RGBA texels, row 0 the top, in a file of this process's own.
fs::path writeTexels(const std::string& stem, uint32_t width, uint32_t height, const std::vector<uint8_t>& rgba) {
    const fs::path path = scratchFile(stem, ".png");
    std::string error;
    if (!ScreenCapture::WriteRgbaPng(rgba.data(), width, height, path.string(), error)) {
        throw std::runtime_error("could not write " + path.string() + ": " + error);
    }
    return path;
}

// One emitter with one live particle at `position`: `size` across, of `color`, at `remaining` of its life (1 is newborn).
entt::entity addParticle(entt::registry& registry, const glm::vec3& position, float size, const glm::vec4& color, float remaining = 1.0f) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    ParticleEmitterComponent& emitter = registry.emplace<ParticleEmitterComponent>(entity);
    emitter.particleSize = size;
    Particle particle;
    particle.position = position;
    particle.color = color;
    particle.lifetime = remaining;
    particle.maxLifetime = 1.0f;
    particle.active = true;
    emitter.particles.push_back(particle);
    return entity;
}

// The largest difference between two pictures of one size, over every pixel and channel.
int largestDifference(const Image8& a, const Image8& b) {
    int largest = 0;
    for (uint32_t y = 0; y < a.height; ++y) {
        for (uint32_t x = 0; x < a.width; ++x) {
            for (uint32_t c = 0; c < 3; ++c) {
                largest = std::max(largest, std::abs(static_cast<int>(a.At(x, y, c)) - static_cast<int>(b.At(x, y, c))));
            }
        }
    }
    return largest;
}

// A textured particle is a quad facing the camera with its picture. It must be, to the pixel, what a Quad mesh of the same size at the same place with the same
// texture, colour and lighting is: two renders of this run, never a recorded one. The footprint and the four texels are held too, so two blank pictures, a picture
// upside down or a cube would fail.
void testATexturedParticleIsAQuadFacingTheCamera(FrameHarness& h) {
    // Red and green on the top row, blue and white below.
    const fs::path picture = writeTexels("particle4", 2, 2, {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255});
    const glm::vec3 background(0.1f);

    h.ResetScene();
    displayEncodedScene(h.Registry(), background);
    const entt::entity emitter = addParticle(h.Registry(), glm::vec3(0.0f), 2.0f, glm::vec4(1.0f));
    h.Registry().get<ParticleEmitterComponent>(emitter).texturePath = picture.generic_string();
    h.Render(sceneCamera());
    const Image8 particle = h.Composited();

    h.ResetScene();
    displayEncodedScene(h.Registry(), background);
    MaterialComponent material;
    material.albedoTexturePath = picture.generic_string();
    material.transparent = true;
    material.clampToEdge = true;
    material.roughness = 1.0f;
    material.metallic = 0.0f;
    material.ao = 1.0f;
    addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(2.0f), material);
    h.Render(sceneCamera());
    const Image8 quad = h.Composited();

    h.ResetScene();
    displayEncodedScene(h.Registry(), background);
    addParticle(h.Registry(), glm::vec3(0.0f), 2.0f, glm::vec4(1.0f));
    h.Render(sceneCamera());
    const Image8 cube = h.Composited();

    CHECK_MSG(largestDifference(particle, quad) <= 1,
              "a textured particle is the quad mesh's picture: largest difference " + std::to_string(largestDifference(particle, quad)));
    // The quad is pixels 16 to 48 (size 2 of a 4 unit, 64 pixel view): outside it, the background; inside, the four texels in their quarters, the right way up.
    const uint8_t back = particle.At(8, 8, 0);
    for (uint32_t c = 0; c < 3; ++c) CHECK_MSG(std::abs(static_cast<int>(particle.At(8, 8, c)) - static_cast<int>(background.x * 255.0f)) <= 1, "outside the quad");
    const auto dominant = [&](uint32_t x, uint32_t y, uint32_t channel) {
        for (uint32_t c = 0; c < 3; ++c) {
            if (c != channel && particle.At(x, y, channel) < particle.At(x, y, c) + 20) return false;
        }
        return particle.At(x, y, channel) > back + 20;
    };
    CHECK_MSG(dominant(18, 18, 0), "the top left quarter is the red texel: " + describePixel(particle, 18, 18));
    CHECK_MSG(dominant(45, 18, 1), "the top right is the green one: " + describePixel(particle, 45, 18));
    CHECK_MSG(dominant(18, 45, 2), "the bottom left is the blue one: " + describePixel(particle, 18, 45));
    CHECK_MSG(particle.At(45, 45, 0) > back + 20 && particle.At(45, 45, 1) > back + 20 && particle.At(45, 45, 2) > back + 20,
              "and the bottom right the white one: " + describePixel(particle, 45, 45));
    CHECK_MSG(largestDifference(particle, cube) > 20, "an emitter with no texture draws the cube it always did, not this picture");
    std::error_code ec;
    fs::remove(picture, ec);
}

// A beam (HP9) is a quad from its tail to its head, turned to the eye. Seen square on it is, to the pixel, the Quad mesh of the same size with the same picture: u runs from
// the tail to the head, so a beam drawn the other way round shows its picture turned half a turn, which is what the second render holds.
void testABeamIsAQuadFromItsTailToItsHead(DeviceFixture& f, FrameHarness& h) {
    const fs::path picture = writeTexels("beam4", 2, 2, {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255});
    const glm::vec3 background(0.1f);
    const auto beamOf = [&](float fromX, bool unlit) {
        h.ResetScene();
        displayEncodedScene(h.Registry(), background);
        const entt::entity entity = h.Registry().create();
        h.Registry().emplace<TransformComponent>(entity);
        BeamComponent& beam = h.Registry().emplace<BeamComponent>(entity);
        beam.start = glm::vec3(fromX, 0.0f, 0.0f);
        beam.end = glm::vec3(-fromX, 0.0f, 0.0f);
        beam.width = 2.0f;
        beam.blend = MaterialComponent::BlendMode::Alpha;
        beam.unlit = unlit;
        beam.texturePath = picture.generic_string();
        h.Render(sceneCamera());
        return h.Composited();
    };

    h.ResetScene();
    displayEncodedScene(h.Registry(), background);
    MaterialComponent material;
    material.albedoTexturePath = picture.generic_string();
    material.transparent = true;
    material.clampToEdge = true;
    material.roughness = 1.0f;
    material.metallic = 0.0f;
    material.ao = 1.0f;
    addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(2.0f), material);
    h.Render(sceneCamera());
    const Image8 quad = h.Composited();

    const Image8 forward = beamOf(-1.0f, false);
    CHECK_MSG(largestDifference(forward, quad) <= 1, "a beam seen square on is the quad mesh's picture: largest difference " + std::to_string(largestDifference(forward, quad)));
    const Image8 backward = beamOf(1.0f, false);
    CHECK_MSG(largestDifference(backward, quad) > 20, "and drawn from the other end it is turned round");
    CHECK_MSG(backward.At(45, 45, 0) > backward.At(45, 45, 1) + 20 && backward.At(45, 45, 0) > backward.At(45, 45, 2) + 20,
              "the red texel is at the tail's end, turned half a turn: " + describePixel(backward, 45, 45));
    // The effects world's beams (a tracer there) are resolved and drawn as the simulation's are.
    h.ResetScene();
    displayEncodedScene(h.Registry(), background);
    BeamComponent style;
    style.width = 2.0f;
    style.blend = MaterialComponent::BlendMode::Alpha;
    style.unlit = false;
    style.texturePath = picture.generic_string();
    EffectsWorld::For(h.Registry()).Clear();
    EffectsWorld::For(h.Registry()).Tracer(glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 20.0f, style);
    EffectsWorld::Advance(h.Registry(), 0.1f);
    h.Render(sceneCamera());
    const Image8 effect = h.Composited();
    CHECK_MSG(largestDifference(effect, forward) <= 1, "a tracer of the effects world is the same picture: largest difference " + std::to_string(largestDifference(effect, forward)));
    EffectsWorld::For(h.Registry()).Clear();
    h.Render(sceneCamera());
    CHECK_MSG(largestDifference(h.Composited(), forward) > 20, "and gone when the effects are cleared");

    // Unlit (the default) the picture is its own colours, whatever the light.
    const Image8 glowing = beamOf(-1.0f, true);
    CHECK_MSG(glowing.At(18, 18, 0) > 245 && glowing.At(18, 18, 1) < 10, "unlit, the red texel is red: " + describePixel(glowing, 18, 18));
    if (f.device->UsesCompactSceneSet()) {
        // The compact set has no lit surface: a lit beam is drawn as an unlit one.
        CHECK_MSG(largestDifference(glowing, forward) <= 1, "compact, lit and unlit are one picture: largest difference " + std::to_string(largestDifference(glowing, forward)));
    } else {
        CHECK_MSG(largestDifference(glowing, forward) > 20, "and it is not what the light made of it");
    }
    std::error_code ec;
    fs::remove(picture, ec);
}

// A flash's light (HP9) lights the scene: it is added after the simulation's lights, into the slots they left, and it is gone when the effect is.
void testAnEffectsLightLightsTheScene(DeviceFixture& f, FrameHarness& h) {
    const fs::path prefab = scratchFile("flashlight", ".prefab");
    std::ofstream(prefab, std::ios::binary) << "{\"Version\": 2, \"Tag\": \"Flash\", \"Transform\": {\"Position\": [0,0,0]},\n"
                                               " \"Script\": {\"Name\": \"TimedDestroyScript\", \"Enabled\": true, \"Parameters\": {\"Lifetime\": 5}},\n"
                                               " \"Light\": {\"Type\": 1, \"Color\": [1, 1, 1], \"Intensity\": 6, \"Range\": 6, \"CastsShadow\": false},\n \"HasRenderable\": false}\n";
    const auto picture = [&](bool flash) {
        h.ResetScene();
        displayEncodedScene(h.Registry(), glm::vec3(0.1f));
        MaterialComponent material;
        material.albedoColor = glm::vec4(0.15f, 0.15f, 0.15f, 1.0f);
        material.roughness = 1.0f;
        material.metallic = 0.0f;
        addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(3.0f), material);
        EffectsWorld::For(h.Registry()).Clear();
        if (flash) EffectsWorld::For(h.Registry()).Play(prefab.generic_string(), glm::vec3(0.0f, 0.0f, 1.0f));
        EffectsWorld::Advance(h.Registry(), 0.01f);
        h.Render(sceneCamera());
        return h.Composited();
    };
    const Image8 dark = picture(false);
    const Image8 lit = picture(true);
    const Image8 after = picture(false);
    if (f.device->UsesCompactSceneSet()) {
        // The compact set has no lit surface, so a light changes nothing.
        CHECK_MSG(largestDifference(dark, lit) <= 1, "compact, a flash changes nothing: " + describePixel(lit, 32, 32) + " against " + describePixel(dark, 32, 32));
    } else {
        CHECK_MSG(lit.At(32, 32, 0) > dark.At(32, 32, 0) + 20, "a flash in front of the quad brightens it: " + describePixel(lit, 32, 32) + " against " + describePixel(dark, 32, 32));
    }
    CHECK_MSG(largestDifference(dark, after) <= 1, "and it is gone with the effect");
    std::error_code ec;
    fs::remove(prefab, ec);
}

// Decals (HP4) are blended quads where their placement says, over the surface they lie on and under what is nearer, faded as they age, carried by what
// they are on, biased so that a tie with the surface is theirs, and counted. Each picture has its control: without the decal the pixel is the wall's.
void testDecalsAreDrawnOnTheirSurfaces(DeviceFixture& f, FrameHarness& h) {
    const glm::vec3 wallColor(0.2f, 0.6f, 0.2f);
    const glm::vec3 decalColor(0.9f, 0.1f, 0.2f);
    const glm::vec3 blockerColor(0.1f, 0.2f, 0.9f);

    const auto quadAtDepth = [&](float z, const MaterialComponent& material) {
        const entt::entity entity = addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(0.5f), material);
        h.Registry().get<TransformComponent>(entity).position.z = z;
    };

    struct Shot {
        Image8 picture;
        uint32_t decals{0};
        uint32_t draws{0};
    };
    const auto render = [&](const std::function<void(entt::entity, DecalPool&)>& decorate, bool blocker = false) {
        h.ResetScene();
        displayEncodedScene(h.Registry(), glm::vec3(0.0f));
        const entt::entity wall = addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(2.0f), flatColor(wallColor));
        if (blocker) quadAtDepth(1.0f, flatColor(blockerColor));
        h.Registry().ctx().insert_or_assign<SimulationClock>(SimulationClock{});
        decorate(wall, DecalPool::For(h.Registry()));
        h.Render(sceneCamera());
        const RenderSystem::Stats stats = h.Renderer().GetRenderStats();
        return Shot{h.Composited(), stats.decalsDrawn, stats.drawCalls};
    };
    const auto square = [&](float x, const glm::vec4& color, float size = 0.5f) {
        DecalSpawn spawn;
        spawn.point = glm::vec3(x, 0.0f, 0.0f);
        spawn.normal = glm::vec3(0.0f, 0.0f, 1.0f);
        spawn.size = size;
        spawn.color = color;
        spawn.unlit = true;
        return spawn;
    };
    const auto reads = [](const Image8& picture, uint32_t x, uint32_t y, const glm::vec3& color) {
        for (uint32_t c = 0; c < 3; ++c) {
            const int expected = static_cast<int>(std::lround(std::min(color[static_cast<glm::length_t>(c)], 1.0f) * 255.0f));
            if (std::abs(static_cast<int>(picture.At(x, y, c)) - expected) > 1) return false;
        }
        return true;
    };
    const glm::vec4 opaqueRed(decalColor, 1.0f);
    const glm::vec4 halfRed(decalColor, 0.5f);
    const glm::vec3 mixed = decalColor * 0.5f + wallColor * 0.5f;

    // The control, then the decal: the centre of the wall is the decal's, a pixel of the wall beside it is the wall's.
    const Shot bare = render([](entt::entity, DecalPool&) {});
    CHECK_MSG(reads(bare.picture, 32, 32, wallColor) && bare.decals == 0, "without a decal the wall is bare: " + describePixel(bare.picture, 32, 32));
    const Shot on = render([&](entt::entity, DecalPool& pool) { pool.Spawn(h.Registry(), square(0.0f, opaqueRed)); });
    CHECK_MSG(reads(on.picture, 32, 32, decalColor), "the decal is drawn on the wall: " + describePixel(on.picture, 32, 32));
    CHECK_MSG(reads(on.picture, 22, 32, wallColor) && reads(on.picture, 32, 22, wallColor), "and only where it lies: " + describePixel(on.picture, 22, 32));
    CHECK_MSG(on.decals == 1 && on.draws == bare.draws + 1, "one decal counted, one more draw call: " + std::to_string(on.decals) + ", " + std::to_string(on.draws));
    CHECK_MSG(h.Renderer().GetBiasedPipelineCount() >= 1, "it is drawn by a biased variant");

    // Over a wall that shares its depth, and even a little behind it: the depth bias gives it the tie. The gap is found, as in the ground-bias case, as
    // the first at which an unbiased blended quad behind the wall is hidden.
    float gap = 1e-7f;
    const auto behind = [&](float depth) {
        h.ResetScene();
        displayEncodedScene(h.Registry(), glm::vec3(0.0f));
        addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(2.0f), flatColor(wallColor));
        MaterialComponent material = flatColor(decalColor);
        material.transparent = true;
        quadAtDepth(-depth, material);
        h.Render(sceneCamera());
        return h.Composited();
    };
    while (gap < 0.05f && !reads(behind(gap), 32, 32, wallColor)) gap *= 2.0f;
    CHECK_MSG(gap < 0.05f, "a gap at which the unbiased quad is hidden was found");
    const Shot tied = render([&](entt::entity, DecalPool& pool) {
        pool.settings.offset = -gap;
        pool.Spawn(h.Registry(), square(0.0f, opaqueRed));
    });
    CHECK_MSG(reads(tied.picture, 32, 32, decalColor), "a decal that gap behind the wall is still over it: " + describePixel(tied.picture, 32, 32));
    const Shot sunk = render([&](entt::entity, DecalPool& pool) {
        pool.settings.offset = -0.5f;
        pool.Spawn(h.Registry(), square(0.0f, opaqueRed));
    });
    CHECK_MSG(reads(sunk.picture, 32, 32, wallColor), "and half a unit behind it is hidden: the depth test is on: " + describePixel(sunk.picture, 32, 32));

    // Nearer geometry hides it.
    const Shot hidden = render([&](entt::entity, DecalPool& pool) { pool.Spawn(h.Registry(), square(0.0f, opaqueRed)); }, true);
    CHECK_MSG(reads(hidden.picture, 32, 32, blockerColor), "a nearer quad covers it: " + describePixel(hidden.picture, 32, 32));

    // Alpha, additive, and age: a decal at the middle of its fade is half there.
    const Shot half = render([&](entt::entity, DecalPool& pool) { pool.Spawn(h.Registry(), square(0.0f, halfRed)); });
    CHECK_MSG(reads(half.picture, 32, 32, mixed), "half transparent, it is mixed with the wall: " + describePixel(half.picture, 32, 32));
    const Shot added = render([&](entt::entity, DecalPool& pool) {
        DecalSpawn spawn = square(0.0f, halfRed);
        spawn.blend = MaterialComponent::BlendMode::Additive;
        pool.Spawn(h.Registry(), spawn);
    });
    CHECK_MSG(reads(added.picture, 32, 32, decalColor * 0.5f + wallColor), "additive, it is added: " + describePixel(added.picture, 32, 32));
    const Shot fading = render([&](entt::entity, DecalPool& pool) {
        DecalSpawn spawn = square(0.0f, opaqueRed);
        spawn.lifetimeTicks = 100;
        spawn.fadeTicks = 20;
        pool.Spawn(h.Registry(), spawn);
        h.Registry().ctx().get<SimulationClock>().tick = 90;
    });
    CHECK_MSG(reads(fading.picture, 32, 32, mixed), "halfway through its fade it is half there: " + describePixel(fading.picture, 32, 32));
    const Shot gone = render([&](entt::entity, DecalPool& pool) {
        DecalSpawn spawn = square(0.0f, opaqueRed);
        spawn.lifetimeTicks = 100;
        pool.Spawn(h.Registry(), spawn);
        h.Registry().ctx().get<SimulationClock>().tick = 100;
    });
    CHECK_MSG(reads(gone.picture, 32, 32, wallColor) && gone.decals == 0, "over, it is gone: " + describePixel(gone.picture, 32, 32));

    // Carried by what it is on: the wall moves half a unit and the decal goes with it.
    const Shot moved = render([&](entt::entity wall, DecalPool& pool) {
        TransformSystem::UpdateWorldTransforms(h.Registry());
        DecalSpawn spawn = square(0.0f, opaqueRed);
        spawn.on = wall;
        pool.Spawn(h.Registry(), spawn);
        h.Registry().get<TransformComponent>(wall).position.x = 0.5f;
    });
    CHECK_MSG(reads(moved.picture, 40, 32, decalColor) && reads(moved.picture, 28, 32, wallColor),
              "the decal moved with the wall: " + describePixel(moved.picture, 40, 32) + " and " + describePixel(moved.picture, 28, 32));

    // Off the screen it is culled; newest is on top.
    const Shot away = render([&](entt::entity, DecalPool& pool) { pool.Spawn(h.Registry(), square(50.0f, opaqueRed)); });
    CHECK_MSG(away.decals == 0 && away.draws == bare.draws, "a decal outside the view is not drawn");
    const Shot stacked = render([&](entt::entity, DecalPool& pool) {
        pool.Spawn(h.Registry(), square(0.0f, glm::vec4(blockerColor, 1.0f)));
        pool.Spawn(h.Registry(), square(0.0f, opaqueRed));
    });
    CHECK_MSG(stacked.decals == 2 && reads(stacked.picture, 32, 32, decalColor), "the newer decal is on top: " + describePixel(stacked.picture, 32, 32));
    const Shot reversed = render([&](entt::entity, DecalPool& pool) {
        pool.Spawn(h.Registry(), square(0.0f, opaqueRed));
        pool.Spawn(h.Registry(), square(0.0f, glm::vec4(blockerColor, 1.0f)));
    });
    CHECK_MSG(reads(reversed.picture, 32, 32, blockerColor), "and the other way round the other: " + describePixel(reversed.picture, 32, 32));

    // Under other blended surfaces: a pane of glass in front of the wall, in the scene's layer 0 or in the decals' own -1, is drawn over the decal; a
    // pool set above it draws the decal over the glass.
    const glm::vec3 glassMix = blockerColor * 0.5f + decalColor * 0.5f;
    const auto glazed = [&](std::int32_t glassLayer, std::int32_t poolLayer) {
        return render([&](entt::entity, DecalPool& pool) {
            pool.settings.sortLayer = poolLayer;
            pool.Spawn(h.Registry(), square(0.0f, opaqueRed));
            MaterialComponent glass = flatColor(blockerColor);
            glass.transparent = true;
            glass.albedoColor.a = 0.5f;
            const entt::entity pane = addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(0.5f), glass);
            h.Registry().get<TransformComponent>(pane).position.z = 0.5f;
            h.Registry().get<RenderableComponent>(pane).sortLayer = glassLayer;
        });
    };
    CHECK_MSG(reads(glazed(0, -1).picture, 32, 32, glassMix), "a pane in layer 0 is over the decal: " + describePixel(glazed(0, -1).picture, 32, 32));
    CHECK_MSG(reads(glazed(-1, -1).picture, 32, 32, glassMix), "so is a pane in the decals' layer: " + describePixel(glazed(-1, -1).picture, 32, 32));
    CHECK_MSG(reads(glazed(0, 1).picture, 32, 32, decalColor), "a pool above layer 0 draws over it: " + describePixel(glazed(0, 1).picture, 32, 32));

    // A material's texture: a picture with a transparent left half, resolved by the sync as a surface's is.
    const fs::path picture = writeTexels("decal2", 2, 2, {0, 0, 255, 0, 0, 0, 255, 255, 0, 0, 255, 0, 0, 0, 255, 255});
    const fs::path materialPath = scratchFile("decalpicture", ".material");
    std::ofstream(materialPath, std::ios::binary) << "{\"Version\": 2, \"Material\": \"hole\", \"AlbedoTexture\": \"" << picture.generic_string() << "\"}\n";
    const Shot textured = render([&](entt::entity, DecalPool& pool) {
        DecalSpawn spawn = square(0.0f, glm::vec4(1.0f), 1.0f);
        spawn.material = materialPath.generic_string();
        pool.Spawn(h.Registry(), spawn);
    });
    CHECK_MSG(reads(textured.picture, 26, 32, wallColor) && reads(textured.picture, 37, 32, glm::vec3(0.0f, 0.0f, 1.0f)),
              "the material's picture, its clear half showing the wall: " + describePixel(textured.picture, 26, 32) + " and " + describePixel(textured.picture, 37, 32));

    // A DECAL ENTITY (DecalComponent) is drawn as the pool's records are, its material's picture read by the pool's housekeeping in the sync; and both kinds are left out past the
    // pool's cull distance.
    const auto entityDecal = [&](const std::string& material, float maxDistance) {
        return render([&](entt::entity, DecalPool& pool) {
            pool.settings.maxDistance = maxDistance;
            const entt::entity mark = h.Registry().create();
            h.Registry().emplace<TransformComponent>(mark);
            DecalComponent decal;
            decal.materialPath = material;
            decal.size = glm::vec2(1.0f);
            decal.color = material.empty() ? opaqueRed : glm::vec4(1.0f);
            decal.unlit = true;
            h.Registry().emplace<DecalComponent>(mark, decal);
        });
    };
    const Shot placed = entityDecal("", 0.0f);
    CHECK_MSG(reads(placed.picture, 32, 32, decalColor) && placed.decals == 1, "a decal entity is drawn on the wall: " + describePixel(placed.picture, 32, 32));
    const Shot pictured = entityDecal(materialPath.generic_string(), 100.0f);
    CHECK_MSG(reads(pictured.picture, 26, 32, wallColor) && reads(pictured.picture, 37, 32, glm::vec3(0.0f, 0.0f, 1.0f)),
              "its material's picture: " + describePixel(pictured.picture, 26, 32) + " and " + describePixel(pictured.picture, 37, 32));
    const Shot far = entityDecal("", 0.01f);
    CHECK_MSG(reads(far.picture, 32, 32, wallColor) && far.decals == 0, "past the cull distance it is not drawn: " + describePixel(far.picture, 32, 32));
    const Shot farRecord = render([&](entt::entity, DecalPool& pool) {
        pool.settings.maxDistance = 0.01f;
        pool.Spawn(h.Registry(), square(0.0f, opaqueRed));
    });
    CHECK_MSG(reads(farRecord.picture, 32, 32, wallColor) && farRecord.decals == 0, "nor is a pool record: " + describePixel(farRecord.picture, 32, 32));
    std::error_code ec;
    fs::remove(picture, ec);
    fs::remove(materialPath, ec);

    // Lit, a decal is shaded like any surface: with no light in the scene it does not show its own colour.
    const Shot lit = render([&](entt::entity, DecalPool& pool) {
        DecalSpawn spawn = square(0.0f, glm::vec4(1.0f, 1.0f, 1.0f, 1.0f));
        spawn.unlit = false;
        pool.Spawn(h.Registry(), spawn);
    });
    if (f.device->UsesCompactSceneSet()) {
        // The compact set has no lit surface: a lit decal shows its own colour.
        CHECK_MSG(lit.decals == 1 && reads(lit.picture, 32, 32, glm::vec3(1.0f)), "compact, it is drawn unlit: " + describePixel(lit.picture, 32, 32));
    } else {
        CHECK_MSG(lit.decals == 1 && !reads(lit.picture, 32, 32, wallColor) && !reads(lit.picture, 32, 32, glm::vec3(1.0f)),
                  "lit, it is drawn and shaded: " + describePixel(lit.picture, 32, 32));
    }
    h.ResetScene();
    h.Registry().ctx().erase<SimulationClock>();
}

// HP4 with HP2: a decal is on the render layers of what it lies on (one on nothing, on the default layer), so a view that does not share them does not draw it.
// Without that, an overlay view that had cleared the depth drew every decal of the world a second time, over what it held.
void testADecalIsOnTheLayersOfWhatItLiesOn(FrameHarness& h) {
    const glm::vec3 wallColor(0.2f, 0.6f, 0.2f);
    const glm::vec3 heldColor(0.1f, 0.2f, 0.9f);
    const glm::vec3 decalColor(0.9f, 0.1f, 0.2f);

    CameraComponent world = sceneCamera();
    world.renderLayerMask = 1u;
    CameraComponent held = sceneCamera();
    held.renderLayerMask = 2u;
    held.clearMode = CameraClearMode::DepthOnly;

    enum class On { Wall, Nothing, Held };
    struct Shot {
        Image8 picture;
        uint32_t decals{0};
    };
    // A wall on layer 1 and, behind it, a smaller quad on layer 2; one decal in the middle of the picture, smaller than both.
    const auto render = [&](On on, const CameraComponent& main, const std::vector<CameraComponent>& overlays) {
        h.ResetScene();
        displayEncodedScene(h.Registry(), glm::vec3(0.0f));
        const entt::entity wall = addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(2.0f), flatColor(wallColor));
        const entt::entity item = addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(1.0f), flatColor(heldColor));
        h.Registry().get<TransformComponent>(item).position.z = -2.0f;
        h.Registry().get<RenderableComponent>(item).renderLayers = 2u;
        h.Registry().ctx().insert_or_assign<SimulationClock>(SimulationClock{});
        TransformSystem::UpdateWorldTransforms(h.Registry());
        DecalSpawn spawn;
        spawn.point = glm::vec3(0.0f, 0.0f, on == On::Held ? -2.0f : 0.0f);
        spawn.normal = glm::vec3(0.0f, 0.0f, 1.0f);
        spawn.size = 0.5f;
        spawn.color = glm::vec4(decalColor, 1.0f);
        spawn.unlit = true;
        if (on == On::Wall) spawn.on = wall;
        if (on == On::Held) spawn.on = item;
        DecalPool::For(h.Registry()).Spawn(h.Registry(), spawn);
        h.Render(main, overlays, 3);   // past both frames in flight
        return Shot{h.Composited(), h.Renderer().GetRenderStats().decalsDrawn};
    };
    const auto reads = [](const Image8& picture, const glm::vec3& color) {
        for (uint32_t c = 0; c < 3; ++c) {
            const int expected = static_cast<int>(std::lround(color[static_cast<glm::length_t>(c)] * 255.0f));
            if (std::abs(static_cast<int>(picture.At(32, 32, c)) - expected) > 1) return false;
        }
        return true;
    };

    const Shot plain = render(On::Wall, world, {});
    CHECK_MSG(reads(plain.picture, decalColor) && plain.decals == 1, "CONTROL: the decal on the wall is drawn: " + describePixel(plain.picture, 32, 32));
    const Shot over = render(On::Wall, world, {held});
    CHECK_MSG(reads(over.picture, heldColor) && over.decals == 1,
              "the overlay does not draw the wall's decal over what it holds: " + describePixel(over.picture, 32, 32) + ", " + std::to_string(over.decals));
    const Shot free = render(On::Nothing, world, {held});
    CHECK_MSG(reads(free.picture, heldColor) && free.decals == 1,
              "nor a decal that lies on nothing, which is on the default layer: " + describePixel(free.picture, 32, 32));
    const Shot carried = render(On::Held, world, {held});
    CHECK_MSG(reads(carried.picture, decalColor) && carried.decals == 1,
              "a decal on what the overlay holds is drawn by the overlay: " + describePixel(carried.picture, 32, 32) + ", " + std::to_string(carried.decals));
    const Shot unheld = render(On::Held, world, {});
    CHECK_MSG(reads(unheld.picture, wallColor) && unheld.decals == 0, "and by no view that does not draw what it is on: " + std::to_string(unheld.decals));
    const Shot elsewhere = render(On::Wall, held, {});
    CHECK_MSG(reads(elsewhere.picture, heldColor) && elsewhere.decals == 0, "a main view without the wall's layer draws neither: " + std::to_string(elsewhere.decals));
    h.ResetScene();
    h.Registry().ctx().erase<SimulationClock>();
}

// The largest difference between two pictures over the pixels [x0, x1) x [y0, y1).
int largestDifferenceIn(const Image8& a, const Image8& b, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
    int largest = 0;
    for (uint32_t y = y0; y < y1; ++y) {
        for (uint32_t x = x0; x < x1; ++x) {
            for (uint32_t c = 0; c < 3; ++c) {
                largest = std::max(largest, std::abs(static_cast<int>(a.At(x, y, c)) - static_cast<int>(b.At(x, y, c))));
            }
        }
    }
    return largest;
}

// A sheet of four cells played over a particle's life: newborn it shows the first (red), near its end the last (white). A flipbook that never advanced, or cells
// cut wrong, fails; so does one that shows the whole sheet. The oracle is this run's own: the same particle with a picture of the cell's colour alone. Only the
// inside of the quad is held: the sampler blends a cell's edge with its neighbour's, as any sheet's cells must be padded against.
void testAParticleAtlasPlaysOverItsLife(FrameHarness& h) {
    std::vector<uint8_t> texels(32 * 32 * 4, 255);
    const std::array<std::array<uint8_t, 3>, 4> cellColours = {{{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 255}}};
    for (uint32_t y = 0; y < 32; ++y) {
        for (uint32_t x = 0; x < 32; ++x) {
            const auto& colour = cellColours[(y / 16) * 2 + x / 16];
            for (uint32_t c = 0; c < 3; ++c) texels[(y * 32 + x) * 4 + c] = colour[c];
        }
    }
    const fs::path sheet = writeTexels("sheet4", 32, 32, texels);
    const fs::path red = writeTexels("red1", 1, 1, {255, 0, 0, 255});
    const fs::path white = writeTexels("white1", 1, 1, {255, 255, 255, 255});
    const auto render = [&](const fs::path& picture, uint32_t cells, float remaining, bool flip) {
        h.ResetScene();
        displayEncodedScene(h.Registry(), glm::vec3(0.1f));
        const entt::entity emitter = addParticle(h.Registry(), glm::vec3(0.0f), 2.0f, glm::vec4(1.0f), remaining);
        auto& e = h.Registry().get<ParticleEmitterComponent>(emitter);
        e.texturePath = picture.generic_string();
        e.atlasColumns = cells;
        e.atlasRows = cells;
        e.frameOverLife = flip;
        h.Render(sceneCamera());
        return h.Composited();
    };

    // Newborn: the first cell, over the quad (pixels 16 to 48): its inner half.
    const Image8 born = render(sheet, 2, 1.0f, true);
    CHECK_MSG(largestDifferenceIn(born, render(red, 1, 1.0f, false), 24, 24, 40, 40) <= 2, "newborn is the red cell: " + describePixel(born, 30, 30));
    CHECK_MSG(largestDifferenceIn(born, render(white, 1, 1.0f, false), 24, 24, 40, 40) > 20, "and not the white one");
    // Near the end the particle is 0.15 of its size (the gather's floor), 4.8 pixels across: its middle pixel.
    const Image8 dying = render(sheet, 2, 0.1f, true);
    CHECK_MSG(largestDifferenceIn(dying, render(white, 1, 0.1f, false), 31, 31, 33, 33) <= 2, "at the end the last cell: " + describePixel(dying, 32, 32));
    CHECK_MSG(largestDifferenceIn(dying, render(red, 1, 0.1f, false), 31, 31, 33, 33) > 20, "which is not the first");
    const Image8 still = render(sheet, 2, 0.1f, false);
    CHECK_MSG(largestDifferenceIn(still, render(red, 1, 0.1f, false), 31, 31, 33, 33) <= 2,
              "with no flipbook every particle shows the first cell: " + describePixel(still, 32, 32));
    std::error_code ec;
    for (const fs::path& path : {sheet, red, white}) fs::remove(path, ec);
}

// How a particle meets what is behind it. The particle is unlit, a one-texel picture of a known colour at half alpha over a grey background, so the answer is
// written down: Alpha mixes it, Additive adds it, and Premultiplied (the shader multiplies the colour by alpha) lands where Alpha does. A pass that bound the
// Mix pipeline for all three, or bound the premultiplied one without saying so to the shader, or lit what should not be, fails.
void testABlendedParticleMeetsTheBackgroundAsItsModeSays(FrameHarness& h) {
    const fs::path picture = writeTexels("tint1", 1, 1, {200, 100, 50, 255});
    struct Case {
        const char* name;
        MaterialComponent::BlendMode blend;
    };
    for (const Case& c : {Case{"Alpha", MaterialComponent::BlendMode::Alpha}, Case{"Additive", MaterialComponent::BlendMode::Additive},
                          Case{"Premultiplied", MaterialComponent::BlendMode::Premultiplied}}) {
        h.ResetScene();
        displayEncodedScene(h.Registry(), glm::vec3(0.1f));
        const entt::entity emitter = addParticle(h.Registry(), glm::vec3(0.0f), 2.0f, glm::vec4(1.0f, 1.0f, 1.0f, 0.5f));
        auto& e = h.Registry().get<ParticleEmitterComponent>(emitter);
        e.texturePath = picture.generic_string();
        e.blend = c.blend;
        e.unlit = true;
        h.Render(sceneCamera());
        const Image8 image = h.Composited();
        const std::array<int, 3> colour = {200, 100, 50};
        for (uint32_t channel = 0; channel < 3; ++channel) {
            const double behind = image.At(8, 8, channel);
            const double source = colour[channel] * 0.5;
            const double expected = c.blend == MaterialComponent::BlendMode::Additive ? source + behind : source + behind * 0.5;
            CHECK_MSG(std::abs(static_cast<double>(image.At(32, 32, channel)) - expected) <= 1.5,
                      std::string(c.name) + ": " + describePixel(image, 32, 32) + " over " + describePixel(image, 8, 8));
        }
    }
    std::error_code ec;
    fs::remove(picture, ec);
}

// --- the emissive map (HK12) ----------------------------------------------------------------------------------------------------------

// A scene nothing lights: one directional light of no intensity with a black sky and ground (a scene with no light at all would be handed the renderer's own
// key light), no environment and no fog. A lit surface drawn in it has the emission it adds and nothing else, so the HDR scene image can be read as that emission.
void unlitByAnything(entt::registry& registry) {
    linearScene(registry);
    const entt::entity sun = registry.create();
    registry.emplace<TransformComponent>(sun);
    LightComponent& light = registry.emplace<LightComponent>(sun);
    light.intensity = 0.0f;
    light.ambient = glm::vec3(0.0f);
    light.ambientGround = glm::vec3(0.0f);
    light.castsShadow = false;
}

// A byte of an sRGB texture as the number the sampler returns for it: what a colour texture reads in a LinearHdr scene.
float linearOfSrgbByte(uint8_t byte) {
    const float c = static_cast<float>(byte) / 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// A lit surface's emissive map glows with texel x emissiveColor x emissiveStrength, and nothing else: the whole of a 64 x 64 quad over the 64 x 64 picture, one texel
// to a pixel, in the HDR scene image against arithmetic (a value of 3.0 is one of them, which the float target keeps). The tolerance is 1/255 of a texel, so of a
// channel's colour x strength and never less than 1/255: a sampler's sRGB decode is allowed that much error in the texel, and lavapipe uses a little of it. The map is
// four blocks, one of them a mid tone, so that a map read without its sRGB decode, mirrored, or left out is a different picture. The controls are the same surface with the map taken
// away, which glows with the colour and strength everywhere (the record's switch is off and the overlay slot holds black), and the same surface with a picture in the
// overlay slot but no switch (a lit surface never read its overlay), which glows with the colour and strength too. Needs the scene shader of HK12 step 2 (shader batch W6-1).
void testAnEmissiveMapGlowsWhereItsTextureSays(DeviceFixture& f, FrameHarness& h) {
    // The compact scene set draws no lit surface at all.
    if (f.device->UsesCompactSceneSet()) return;

    // Red, green, a mid tone and white, a quarter of the picture each; row 0 the top.
    const std::array<std::array<uint8_t, 3>, 4> blocks = {{{255, 0, 0}, {0, 255, 0}, {128, 188, 64}, {255, 255, 255}}};
    const auto blockAt = [&](uint32_t x, uint32_t y) -> const std::array<uint8_t, 3>& { return blocks[(y / 32) * 2 + x / 32]; };
    std::vector<uint8_t> texels(64 * 64 * 4, 255);
    for (uint32_t y = 0; y < 64; ++y) {
        for (uint32_t x = 0; x < 64; ++x) {
            for (uint32_t c = 0; c < 3; ++c) texels[(y * 64 + x) * 4 + c] = blockAt(x, y)[c];
        }
    }
    const fs::path map = writeTexels("glow64", 64, 64, texels);

    const glm::vec3 colour(1.0f, 0.5f, 0.25f);
    const float strength = 3.0f;
    const glm::vec3 whole = colour * strength;   // (3, 1.5, 0.75): the emission of a white texel, and of the surface with no map

    const auto render = [&](const std::function<void(MaterialComponent&)>& change) {
        h.ResetScene();
        unlitByAnything(h.Registry());
        MaterialComponent material;
        material.albedoColor = glm::vec4(0.5f, 0.2f, 0.9f, 1.0f);   // nothing lights it, so it shows only if the emission is scaled by it
        material.emissiveColor = colour;
        material.emissiveStrength = strength;
        change(material);
        addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(kOrthoHeight), material);
        h.Render(sceneCamera());
        return h.SceneHdr();
    };

    // The largest difference, over every pixel and channel, between the picture and `expected(x, y)`, in texels: a difference over that channel's colour x
    // strength (and never over less than 1), so that 1/255 means a texel's 1/255 whatever the surface is scaled by.
    const auto worstOf = [&](const ImageF& image, const std::function<glm::vec3(uint32_t, uint32_t)>& expected) {
        float worst = 0.0f;
        for (uint32_t y = 0; y < kSize; ++y) {
            for (uint32_t x = 0; x < kSize; ++x) {
                const glm::vec3 want = expected(x, y);
                for (int c = 0; c < 3; ++c) {
                    worst = std::max(worst, std::fabs(image.At(x, y, static_cast<uint32_t>(c)) - want[c]) / std::max(whole[c], 1.0f));
                }
            }
        }
        return worst;
    };
    const auto describeAt = [](const ImageF& image, uint32_t x, uint32_t y) {
        return "(" + std::to_string(image.At(x, y, 0)) + ", " + std::to_string(image.At(x, y, 1)) + ", " + std::to_string(image.At(x, y, 2)) + ")";
    };
    const float tolerance = 1.0f / 255.0f;
    const auto texelEmission = [&](uint32_t x, uint32_t y) {
        const std::array<uint8_t, 3>& block = blockAt(x, y);
        return glm::vec3(linearOfSrgbByte(block[0]), linearOfSrgbByte(block[1]), linearOfSrgbByte(block[2])) * whole;
    };
    const auto allOfIt = [&](uint32_t, uint32_t) { return whole; };

    const ImageF mapped = render([&](MaterialComponent& material) { material.emissiveTexturePath = map.generic_string(); });
    const float worst = worstOf(mapped, texelEmission);
    std::printf("  emissive map: worst difference %.5f of a texel from texel x colour x strength (tolerance %.5f); the white block reads %s, the mid tone %s\n", worst,
                tolerance, describeAt(mapped, 48, 48).c_str(), describeAt(mapped, 16, 48).c_str());
    CHECK_MSG(worst <= tolerance, "a mapped surface is texel x colour x strength: worst difference " + std::to_string(worst) + "; red block " +
                                      describeAt(mapped, 16, 16) + ", green " + describeAt(mapped, 48, 16) + ", mid tone " + describeAt(mapped, 16, 48) +
                                      ", white " + describeAt(mapped, 48, 48));
    CHECK_MSG(mapped.At(48, 48, 0) >= 2.9f, "and the white block keeps a value above 1.0: " + describeAt(mapped, 48, 48));
    CHECK_MSG(mapped.At(48, 16, 0) <= tolerance, "a texel with no red emits no red: " + describeAt(mapped, 48, 16));

    // The map is read through the surface's UV transform like every other: shifted half a picture to the right, the left half shows what the right showed.
    const ImageF shifted = render([&](MaterialComponent& material) {
        material.emissiveTexturePath = map.generic_string();
        material.uvOffset = glm::vec2(0.5f, 0.0f);
    });
    const float shiftedWorst = worstOf(shifted, [&](uint32_t x, uint32_t y) { return texelEmission((x + 32) % 64, y); });
    CHECK_MSG(shiftedWorst <= tolerance, "a shifted map is shifted: worst difference " + std::to_string(shiftedWorst) + "; left of the top row " +
                                             describeAt(shifted, 16, 16));

    // The control: no map, no switch, and the surface glows with the colour and strength everywhere, as it did before there was a map.
    const ImageF constant = render([](MaterialComponent&) {});
    const float constantWorst = worstOf(constant, allOfIt);
    CHECK_MSG(constantWorst <= tolerance, "with no map the whole surface is colour x strength: worst difference " + std::to_string(constantWorst) + ", " +
                                              describeAt(constant, 16, 16));
    CHECK_MSG(worstOf(mapped, allOfIt) > 0.5f, "and the mapped picture is not that picture");

    // The switch alone decides: a picture in the overlay slot, which a lit surface never read, glows nowhere without it.
    const ImageF overlaid = render([&](MaterialComponent& material) { material.overlayTexturePath = map.generic_string(); });
    const float overlaidWorst = worstOf(overlaid, allOfIt);
    CHECK_MSG(overlaidWorst <= tolerance, "an overlay map is not an emissive map: worst difference " + std::to_string(overlaidWorst) + ", " +
                                              describeAt(overlaid, 16, 16));

    std::error_code ec;
    fs::remove(map, ec);
}

// --- height fog (HK7) ------------------------------------------------------------------------------------------------------------------

// The drawn mist against its CPU twin (renderer/FogHeight.hpp, which test_cascades holds to a numeric integration). A lit surface that nothing lights and that
// emits (0, 2, 0) draws exactly that, so a red fog leaves a pixel at (1 - v, 2 v, 0) where v is what comes through: two readings of v a pixel, held to the
// twin's at the point of the surface under that pixel's centre. The surface is a sheet that leans away from a level orthographic camera, so that a row of the
// picture is one height and one depth and the rows run from the camera's distance outwards; the camera and the base are placed so that the rays of one view or
// another are wholly in the layer, wholly above it, across it, and level enough for the series. The controls: a falloff of 0 is the distance fog, the same picture
// whether or not a base was named, and a mist picture is far from the distance fog's. Needs the scene shader of HK7 step 4 (shader batch W6-1).
void testTheDrawnMistIsTheTwins(DeviceFixture& f, FrameHarness& h) {
    if (f.device->UsesCompactSceneSet()) return;   // no lit surface, so no fog

    const glm::vec3 fogColour(1.0f, 0.0f, 0.0f);
    const glm::vec3 emitted(0.0f, 2.0f, 0.0f);
    const float lean = glm::radians(55.0f);   // the sheet's top leans away from the camera by this

    struct View {
        const char* name;
        float eyeY;   // the camera's height, and the middle of the picture
        float density;
        float base;
        float falloff;
    };
    const View views[] = {
        {"the camera inside the layer", 0.0f, 0.12f, 0.3f, 1.5f},
        {"the camera above the layer", 1.6f, 0.12f, 0.0f, 0.75f},
        {"across the layer from close above", 0.0f, 0.14f, -0.9f, 2.0f},
        // Every ray so nearly level for this falloff that the whole picture takes the series, far from x = 0 where any series agrees.
        {"a thin falloff, every ray in the series", 0.0f, 0.12f, -10.0f, 0.02f},
    };

    const auto render = [&](const View& view, float base, float falloff) {
        h.ResetScene();
        entt::registry& registry = h.Registry();
        unlitByAnything(registry);
        RenderSettings settings = registry.ctx().get<RenderSettings>();
        settings.fogDensity = view.density;
        for (int c = 0; c < 3; ++c) settings.fogColor[c] = fogColour[c];
        settings.fogBaseHeight = base;
        settings.fogHeightFalloff = falloff;
        registry.ctx().insert_or_assign<RenderSettings>(RenderSettings(settings));
        MaterialComponent material;
        material.emissiveColor = emitted / 2.0f;
        material.emissiveStrength = 2.0f;
        const entt::entity sheet = addQuad(registry, glm::vec2(0.0f, view.eyeY), glm::vec2(kOrthoHeight + 1.0f, (kOrthoHeight + 1.0f) / std::cos(lean)), material);
        registry.get<TransformComponent>(sheet).rotation.x = -lean;
        CameraComponent camera = sceneCamera();
        camera.position.y = view.eyeY;
        h.Render(camera);
        return h.SceneHdr();
    };
    // The point of the sheet under a pixel's centre, and the camera it is seen from.
    const auto pointAt = [&](const View& view, uint32_t x, uint32_t y) {
        const glm::vec2 flat = worldAt(x, y);
        const float up = flat.y;   // from the camera's height
        return glm::vec3(flat.x, view.eyeY + up, -up * std::tan(lean));
    };
    const auto eyeOf = [](const View& view) { return glm::vec3(0.0f, view.eyeY, 10.0f); };

    // What the picture reads for v at a pixel, both ways, against `expected`: the largest difference over every pixel.
    const auto worstOf = [&](const View& view, const ImageF& image, float base, float falloff, uint32_t& atX, uint32_t& atY) {
        float worst = 0.0f;
        for (uint32_t y = 0; y < kSize; ++y) {
            for (uint32_t x = 0; x < kSize; ++x) {
                const float v = FogVisibility(eyeOf(view), pointAt(view, x, y), view.density, base, falloff);
                const float off = std::max({std::fabs(image.At(x, y, 0) - (1.0f - v)), std::fabs(image.At(x, y, 1) / emitted.g - v), std::fabs(image.At(x, y, 2))});
                if (!(off <= worst)) {
                    worst = off;
                    atX = x;
                    atY = y;
                }
            }
        }
        return worst;
    };
    const auto describeAt = [](const ImageF& image, uint32_t x, uint32_t y) {
        return "(" + std::to_string(image.At(x, y, 0)) + ", " + std::to_string(image.At(x, y, 1)) + ", " + std::to_string(image.At(x, y, 2)) + ") at (" +
               std::to_string(x) + ", " + std::to_string(y) + ")";
    };

    const float tolerance = 1.0f / 255.0f;
    size_t wholly = 0, above = 0, across = 0, series = 0;
    for (const View& view : views) {
        // Which of the closed form's cases this view's pixels take, worked from the geometry and not from the picture.
        for (uint32_t y = 0; y < kSize; ++y) {
            const float h1 = view.eyeY, h2 = pointAt(view, 0, y).y;
            const float low = std::min(h1, h2), high = std::max(h1, h2);
            if (high <= view.base) ++wholly;
            else if (low >= view.base) ++above;
            else ++across;
            const float rise = low >= view.base ? high - low : high - view.base;
            if (high > view.base && view.falloff * rise < kFogSeriesBelow) ++series;
        }

        const ImageF mist = render(view, view.base, view.falloff);
        uint32_t mistX = 0, mistY = 0;
        const float worst = worstOf(view, mist, view.base, view.falloff, mistX, mistY);
        const ImageF distance = render(view, view.base, 0.0f);
        uint32_t distanceX = 0, distanceY = 0;
        const float distanceWorst = worstOf(view, distance, view.base, 0.0f, distanceX, distanceY);
        const ImageF named = render(view, 1234.0f, 0.0f);
        std::printf("  height fog, %s: worst difference %.5f in the mist and %.5f with no falloff (tolerance %.5f)\n", view.name, worst, distanceWorst, tolerance);
        CHECK_MSG(worst <= tolerance, std::string("height fog, ") + view.name + ": worst difference " + std::to_string(worst) + ", the picture reads " +
                                          describeAt(mist, mistX, mistY) + ", the twin's visibility there is " +
                                          std::to_string(FogVisibility(eyeOf(view), pointAt(view, mistX, mistY), view.density, view.base, view.falloff)));
        CHECK_MSG(distanceWorst <= tolerance, std::string("height fog, ") + view.name + ", no falloff: the distance fog, worst difference " +
                                                  std::to_string(distanceWorst) + ", " + describeAt(distance, distanceX, distanceY));
        CHECK_MSG(DiffImages(distance, named, 0.0).differing == 0, std::string("height fog, ") + view.name + ": a base with no falloff changes nothing");
        CHECK_MSG(DiffImages(mist, distance, 0.05).differing > kSize * kSize / 4, std::string("height fog, ") + view.name +
                                                                                       ": the mist picture is far from the distance fog's (" +
                                                                                       std::to_string(DiffImages(mist, distance, 0.05).differing) + " pixels)");
    }
    CHECK_MSG(wholly > 0 && above > 0 && across > 0 && series > 0, "the views hold rays wholly in the layer (" + std::to_string(wholly) +
                                                                     " rows), above it (" + std::to_string(above) + "), across it (" +
                                                                     std::to_string(across) + ") and level enough for the series (" + std::to_string(series) + ")");
}

// --- the soil blend (HK11) ------------------------------------------------------------------------------------------------------------

// A picture of `width` x `height` RGBA texels, row 0 the top: what one of the test's maps holds, and how the sampler reads it, bilinear and repeating
// (a colour texture is decoded to linear before the filter, a data texture is not).
struct Texels {
    uint32_t width{1};
    uint32_t height{1};
    std::vector<uint8_t> rgba;

    glm::vec4 Sample(const glm::vec2& uv, bool colour) const {
        const glm::vec2 at = uv * glm::vec2(static_cast<float>(width), static_cast<float>(height)) - glm::vec2(0.5f);
        const glm::vec2 low = glm::floor(at);
        const glm::vec2 frac = at - low;
        const auto texel = [&](int x, int y) {
            const int w = static_cast<int>(width);
            const int hgt = static_cast<int>(height);
            const size_t i = 4 * static_cast<size_t>(((y % hgt + hgt) % hgt) * w + ((x % w + w) % w));
            glm::vec4 value;
            for (int c = 0; c < 4; ++c) value[c] = static_cast<float>(rgba[i + static_cast<size_t>(c)]) / 255.0f;
            if (colour) {
                for (int c = 0; c < 3; ++c) value[c] = linearOfSrgbByte(rgba[i + static_cast<size_t>(c)]);
            }
            return value;
        };
        const int x = static_cast<int>(low.x);
        const int y = static_cast<int>(low.y);
        const glm::vec4 top = glm::mix(texel(x, y), texel(x + 1, y), frac.x);
        const glm::vec4 bottom = glm::mix(texel(x, y + 1), texel(x + 1, y + 1), frac.x);
        return glm::mix(top, bottom, frac.y);
    }
};

Texels oneColour(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) { return Texels{1, 1, {r, g, b, a}}; }

// A lit surface whose soil blend is on holds, at every pixel, the weight map's shares of the four soils (core/SoilBlend.hpp, the CPU twin) as its albedo,
// times the material's tint, lit like any other surface: a 64 x 64 quad over the 64 x 64 picture, one mesh UV to a pixel, in the HDR scene image. The
// lighting is measured rather than assumed: the same surface with no map and a black, then a white, tint gives what a pixel holds at an albedo of nothing
// and of one (the lit sum is linear in the albedo: the diffuse terms scale with it and the specular ones do not read it at metallic 0), and the blend's
// pixel must be that line at the twin's albedo, within 1/255 of a texel. Every filtered read of these maps falls on a whole 64th of a texel, which a sampler's
// subtexel precision holds exactly, so what is left is its rounding. The light comes straight along the quad's normal and the sky and ground are one
// colour, so that the tilt the neutral normal map gives the two references (128 is not quite zero) does not show; a soil read as a normal map, or as an
// ORM map, moves a pixel far more than the tolerance. On the compact scene set, which draws a lit surface unlit, the references are black and one and the
// same check holds the mix itself. Needs the scene shader of HK11 step 3 (shader batch W6-1).
void testASoilBlendIsTheWeightsTimesTheSoils(FrameHarness& h) {
    const auto lightTheScene = [&]() {
        h.ResetScene();
        linearScene(h.Registry());
        const entt::entity sun = h.Registry().create();
        h.Registry().emplace<TransformComponent>(sun);
        LightComponent& light = h.Registry().emplace<LightComponent>(sun);
        light.direction = glm::vec3(0.0f, 0.0f, 1.0f);
        light.color = glm::vec3(1.0f);
        light.intensity = 1.0f;
        light.ambient = glm::vec3(0.25f);
        light.ambientGround = glm::vec3(0.25f);
        light.castsShadow = false;
    };
    const auto surface = [](const glm::vec3& tint) {
        MaterialComponent material;
        material.albedoColor = glm::vec4(tint, 1.0f);
        material.roughness = 0.6f;
        material.metallic = 0.0f;
        return material;
    };
    const auto render = [&](const MaterialComponent& material) {
        lightTheScene();
        addQuad(h.Registry(), glm::vec2(0.0f), glm::vec2(kOrthoHeight), material);
        h.Render(sceneCamera());
        return h.SceneHdr();
    };

    const ImageF none = render(surface(glm::vec3(0.0f)));
    const ImageF full = render(surface(glm::vec3(1.0f)));

    const std::array<Texels, 4> flat = {oneColour(200, 40, 40), oneColour(40, 200, 40), oneColour(40, 40, 200), oneColour(190, 190, 60)};
    // A quadrant each of the map: A top left, B top right, C bottom left, D bottom right, the corners of the picture pure and its middle an even mix.
    const Texels quadrants{2, 2, {255, 0, 0, 0, 0, 255, 0, 0, 0, 0, 255, 0, 0, 0, 0, 255}};
    // Four texels wide and two high, A to D along the top and back along the bottom: the half texel is each axis's own.
    const Texels wide{4, 2, {255, 0, 0, 0, 0, 255, 0, 0, 0, 0, 255, 0, 0, 0, 0, 255,
                             0, 0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 0}};
    // One texel each, so no filter is between the map and the sum: shares that add to more than one and to less, and nothing painted at all.
    const Texels over = oneColour(255, 255, 255, 255);
    const Texels under = oneColour(64, 0, 64, 0);
    const Texels nothing = oneColour(0, 0, 0, 0);
    const Texels faint = oneColour(10, 20, 30, 40);
    // Soil A in two by two texels, two dark and two light, for the repeat.
    std::array<Texels, 4> checkered = flat;
    checkered[0] = Texels{2, 2, {40, 40, 40, 255, 220, 220, 220, 255, 220, 220, 220, 255, 40, 40, 40, 255}};
    // Columns 1 and 2 of every four are soil A, 0 and 3 are soil B: a pixel of the picture is four columns wide and its centre falls between columns 1 and 2,
    // so the base level reads soil A everywhere, where a minified read of a smaller level would read half of each.
    Texels fine{256, 256, std::vector<uint8_t>(256 * 256 * 4, 0)};
    for (size_t y = 0; y < 256; ++y) {
        for (size_t x = 0; x < 256; ++x) {
            const size_t i = 4 * (y * 256 + x);
            fine.rgba[i + ((x % 4 == 1 || x % 4 == 2) ? 0 : 1)] = 255;
        }
    }

    struct Case {
        const char* name;
        const Texels* weights;
        const std::array<Texels, 4>* soils;
        float scale;
        glm::vec3 tint;
    };
    const Case cases[] = {
        {"pure corners and an even mix", &quadrants, &flat, 1.0f, glm::vec3(1.0f)},
        {"a tint multiplies the mix", &quadrants, &flat, 1.0f, glm::vec3(0.5f, 1.0f, 0.25f)},
        {"the half texel is each axis's own", &wide, &flat, 1.0f, glm::vec3(1.0f)},
        {"shares over one are divided by their sum", &over, &flat, 1.0f, glm::vec3(1.0f)},
        {"shares under one are divided by their sum", &under, &flat, 1.0f, glm::vec3(1.0f)},
        {"nothing painted is the first soil", &nothing, &flat, 1.0f, glm::vec3(1.0f)},
        {"a faint texel is a full share", &faint, &flat, 1.0f, glm::vec3(1.0f)},
        {"each soil repeats Scale times", &quadrants, &checkered, 4.0f, glm::vec3(1.0f)},
        {"the weight map is read at its base level", &fine, &flat, 1.0f, glm::vec3(1.0f)},
    };

    for (const Case& test : cases) {
        std::vector<fs::path> files = {writeTexels("soilweights", test.weights->width, test.weights->height, test.weights->rgba)};
        for (const Texels& soil : *test.soils) files.push_back(writeTexels("soil", soil.width, soil.height, soil.rgba));

        MaterialComponent material = surface(test.tint);
        material.soilBlend.enabled = true;
        material.soilBlend.weightMapPath = files[0].generic_string();
        material.soilBlend.soilAPath = files[1].generic_string();
        material.soilBlend.soilBPath = files[2].generic_string();
        material.soilBlend.soilCPath = files[3].generic_string();
        material.soilBlend.soilDPath = files[4].generic_string();
        material.soilBlend.scale = test.scale;
        const ImageF image = render(material);

        const auto expectedAlbedo = [&](uint32_t x, uint32_t y) {
            const glm::vec2 meshUv((static_cast<float>(x) + 0.5f) / static_cast<float>(kSize), (static_cast<float>(y) + 0.5f) / static_cast<float>(kSize));
            const glm::ivec2 mapSize(static_cast<int>(test.weights->width), static_cast<int>(test.weights->height));
            const glm::vec4 shares = SoilBlendMath::Weights(test.weights->Sample(SoilBlendMath::WeightUv(meshUv, mapSize), false));
            const glm::vec2 soilUv = SoilBlendMath::SoilUv(meshUv, test.scale);
            const std::array<Texels, 4>& soils = *test.soils;
            return glm::vec3(SoilBlendMath::Mix(shares, soils[0].Sample(soilUv, true), soils[1].Sample(soilUv, true), soils[2].Sample(soilUv, true),
                                                soils[3].Sample(soilUv, true))) *
                   test.tint;
        };

        float worst = 0.0f;
        uint32_t worstX = 0;
        uint32_t worstY = 0;
        for (uint32_t y = 0; y < kSize; ++y) {
            for (uint32_t x = 0; x < kSize; ++x) {
                const glm::vec3 albedo = expectedAlbedo(x, y);
                for (int c = 0; c < 3; ++c) {
                    const auto channel = static_cast<uint32_t>(c);
                    // What an albedo of one adds to a pixel: the difference in albedo a pixel's difference is measured in.
                    const float perAlbedo = full.At(x, y, channel) - none.At(x, y, channel);
                    const float want = none.At(x, y, channel) + albedo[c] * perAlbedo;
                    const float off = std::fabs(image.At(x, y, channel) - want) / std::max(perAlbedo, 0.05f);
                    if (!(off <= worst)) {
                        worst = off;
                        worstX = x;
                        worstY = y;
                    }
                }
            }
        }
        const glm::vec3 at = expectedAlbedo(worstX, worstY);
        const float tolerance = 1.0f / 255.0f;
        std::printf("  soil blend, %s: worst difference %.5f of an albedo (tolerance %.5f)\n", test.name, worst, tolerance);
        CHECK_MSG(worst <= tolerance, std::string("soil blend, ") + test.name + ": worst difference " + std::to_string(worst) + " at (" +
                                          std::to_string(worstX) + ", " + std::to_string(worstY) + "), the picture reads (" +
                                          std::to_string(image.At(worstX, worstY, 0)) + ", " + std::to_string(image.At(worstX, worstY, 1)) + ", " +
                                          std::to_string(image.At(worstX, worstY, 2)) + ") where the twin's albedo (" + std::to_string(at.x) + ", " +
                                          std::to_string(at.y) + ", " + std::to_string(at.z) + ") gives (" +
                                          std::to_string(none.At(worstX, worstY, 0) + at.x * (full.At(worstX, worstY, 0) - none.At(worstX, worstY, 0))) + ", " +
                                          std::to_string(none.At(worstX, worstY, 1) + at.y * (full.At(worstX, worstY, 1) - none.At(worstX, worstY, 1))) + ", " +
                                          std::to_string(none.At(worstX, worstY, 2) + at.z * (full.At(worstX, worstY, 2) - none.At(worstX, worstY, 2))) + ")");

        // The control: the same material with the block switched off is the surface of its own maps (none here: white, times the tint).
        if (&test == &cases[0]) {
            material.soilBlend.enabled = false;
            const ImageF off = render(material);
            CHECK_MSG(DiffImages(off, full, 1.0e-4).differing == 0, "with the block off the surface is its own maps, not the soils");
            CHECK_MSG(DiffImages(image, full, 0.05).differing > kSize * kSize / 2, "and the blended picture is not that picture");
        }

        std::error_code ec;
        for (const fs::path& file : files) fs::remove(file, ec);
    }
}

void testTheLight2dShaderAgreesWithItsCpuTwin(FrameHarness& h) {
    // A sprite lit by one Light2DComponent in a display-encoded scene, nine pixels against the CPU twin
    // (Light2D::Contribution): the arithmetic the shader runs and the suites could only read.
    const fs::path tilted = writeNormalMap({200, 140, 180});

    Light2DComponent lamp;
    lamp.color = glm::vec3(1.0f, 0.8f, 0.6f);
    lamp.intensity = 1.5f;
    lamp.range = 3.0f;
    lamp.height = 0.8f;
    lamp.layers = 1;

    struct Case { const char* what; LitSprite sprite; float range; };
    LitSprite flat;
    flat.tint = glm::vec3(0.9f, 0.6f, 0.3f);
    flat.ambient = glm::vec3(0.4f);
    LitSprite slanted = flat;
    slanted.normalTexel = {200, 140, 180};
    LitSprite glossy = slanted;
    glossy.specularStrength = 0.7f;
    glossy.specularPower = 8.0f;
    LitSprite unreached = flat;
    unreached.mask = 2;    // the lamp's layers share no bit with this
    LitSprite unlit = flat;
    unlit.mask = 0;        // no layer at all: the shader neither samples the normal map nor walks the lights

    const Case cases[] = {
        {"a flat normal map", flat, 3.0f},
        {"a tilted normal map", slanted, 3.0f},
        {"a highlight", glossy, 3.0f},
        {"a short range, so some points are beyond it", flat, 1.2f},
        {"a mask the lamp does not share", unreached, 3.0f},
        {"a light mask of zero", unlit, 3.0f},
    };

    for (const Case& test : cases) {
        h.ResetScene();
        entt::registry& registry = h.Registry();
        displayEncodedScene(registry, glm::vec3(0.0f));
        const entt::entity sprite = addQuad(registry, glm::vec2(0.0f), glm::vec2(3.0f, 3.0f), spriteMaterial(test.sprite, tilted));
        Light2DComponent light = lamp;
        light.range = test.range;
        addLight(registry, glm::vec2(0.5f, 0.3f), light);
        h.Render(sceneCamera());
        const Image8 picture = h.Composited();

        const Oracle oracle(registry);
        const glm::mat4 model = modelOf(registry, sprite);
        const int withLight = compareNinePoints(test.what, picture, oracle, test.sprite, model, 2.0f);

        // THE CONTROL: the same picture against an oracle whose lamp is 30% dimmer must NOT match, or a
        // tolerance of 2/255 would be too loose to see a lamp that was simply wrong.
        if (test.sprite.mask == lamp.layers && withLight >= 5) {
            Oracle dimmer = oracle;
            for (GpuLight2D& gpu : dimmer.lights) gpu.color *= 0.7f;
            const float seen = worstDeviation(picture, dimmer, test.sprite, model);
            CHECK_MSG(seen > 4.0f, std::string(test.what) + ": an oracle with the lamp 30% dimmer is seen: it deviates by " +
                                       std::to_string(seen) + "/255, against a tolerance of 2");
        }

        const std::string name = test.what;
        if (test.sprite.mask != lamp.layers) {
            CHECK_MSG(withLight == 0, name + ": the twin gives the lamp nothing on a sprite it does not reach");
        } else if (test.range < 2.0f) {
            // Some of the nine are past the range and add exactly nothing, and the rest are lit.
            int beyond = 0;
            for (const glm::uvec2& point : kNinePoints) {
                const glm::vec2 world = worldAt(point.x, point.y);
                const glm::vec3 lit = oracle.Lit(test.sprite, model, world);
                if (lit == glm::vec3(0.0f)) {
                    ++beyond;
                    CHECK_MSG(nearByte(picture.At(point.x, point.y, 0), oracle.Base(test.sprite).x, 1.0f),
                              name + ": a point past the range is the unlit base, read " + describePixel(picture, point.x, point.y));
                }
            }
            CHECK_MSG(beyond >= 3 && withLight >= 1,
                      name + ": the range splits the nine, " + std::to_string(beyond) + " beyond it and " +
                          std::to_string(withLight) + " visibly lit");
        } else {
            CHECK_MSG(withLight >= 5, name + ": the lamp visibly lights at least five of the nine points, " +
                                          std::to_string(withLight));
        }
    }

    // A highlight is more than the diffuse term alone, or the check on it would be the check above.
    {
        h.ResetScene();
        entt::registry& registry = h.Registry();
        displayEncodedScene(registry, glm::vec3(0.0f));
        const entt::entity sprite = addQuad(registry, glm::vec2(0.0f), glm::vec2(3.0f, 3.0f), spriteMaterial(glossy, tilted));
        addLight(registry, glm::vec2(0.5f, 0.3f), lamp);
        const Oracle oracle(registry);
        LitSprite matte = glossy;
        matte.specularStrength = 0.0f;
        float biggest = 0.0f;
        for (const glm::uvec2& point : kNinePoints) {
            const glm::vec2 world = worldAt(point.x, point.y);
            const glm::vec3 shiny = oracle.Lit(glossy, modelOf(registry, sprite), world);
            const glm::vec3 dull = oracle.Lit(matte, modelOf(registry, sprite), world);
            biggest = std::max(biggest, std::max({shiny.x - dull.x, shiny.y - dull.y, shiny.z - dull.z}));
        }
        CHECK_MSG(biggest > 8.0f / 255.0f, "the highlight adds more than the diffuse term at some point (the largest is " +
                                               std::to_string(biggest * 255.0f) + "/255)");
    }
    std::error_code ec;
    fs::remove(tilted, ec);
}

// HS20: a highlight on a 2D sprite. shadeSprite2D clamps a sprite's own colour (texel x albedoColor, the glow inside it) to 1, so a highlight can darken it or raise it to
// white and never past it: no bloom from the highlight, and a white texel is not brightened at all. The same highlight on a plain unlit quad beside it goes far above 1,
// which is what shows that it reaches the draw and that the clamp is the sprite path's. Read in the HDR scene target, where nothing later clamps a value.
void testAHighlightOnASpriteStopsAtWhite(FrameHarness& h) {
    h.ResetScene();
    entt::registry& registry = h.Registry();
    linearScene(registry);

    LitSprite white;
    white.mask = 0;    // no 2D light reaches it: the base alone
    LitSprite grey = white;
    grey.tint = glm::vec3(0.5f);
    const glm::vec2 size(0.8f, 0.8f);
    const entt::entity plain = addQuad(registry, glm::vec2(-1.5f, 0.5f), size, spriteMaterial(white, {}));
    const entt::entity bright = addQuad(registry, glm::vec2(-0.5f, 0.5f), size, spriteMaterial(white, {}));
    const entt::entity darker = addQuad(registry, glm::vec2(0.5f, 0.5f), size, spriteMaterial(white, {}));
    const entt::entity flat = addQuad(registry, glm::vec2(1.5f, 0.5f), size, flatColor(glm::vec3(1.0f)));
    const entt::entity greyBright = addQuad(registry, glm::vec2(-1.5f, -0.5f), size, spriteMaterial(grey, {}));
    const entt::entity greyRaised = addQuad(registry, glm::vec2(-0.5f, -0.5f), size, spriteMaterial(grey, {}));

    HighlightStyle strong;
    strong.tint = glm::vec3(3.0f);
    strong.glow = glm::vec3(4.0f);
    HighlightStyle green;
    green.tint = glm::vec3(0.6f, 1.0f, 0.6f);
    HighlightStyle half;
    half.tint = glm::vec3(1.5f);
    const std::array<entt::entity, 3> strongly{bright, flat, greyBright};
    const std::array<entt::entity, 1> greened{darker};
    const std::array<entt::entity, 1> raised{greyRaised};
    const std::array<HighlightGroup, 3> groups{HighlightGroup{strongly, strong}, HighlightGroup{greened, green}, HighlightGroup{raised, half}};
    Highlights::Apply(registry, groups, 0.0);
    CHECK_EQ(registry.view<HighlightComponent>().size(), 5u);
    CHECK(!registry.all_of<HighlightComponent>(plain));

    h.Render(sceneCamera());
    const ImageF scene = h.SceneHdr();
    const auto reads = [&](uint32_t x, uint32_t y, const glm::vec3& expected, const char* what) {
        for (uint32_t c = 0; c < 3; ++c) {
            CHECK_MSG(std::fabs(scene.At(x, y, c) - expected[static_cast<int>(c)]) <= 0.01f,
                      std::string(what) + ": channel " + std::to_string(c) + " of the scene target reads " + std::to_string(scene.At(x, y, c)));
        }
    };
    // Pixel centres of the quads at x = -1.5, -0.5, 0.5, 1.5 and y = 0.5, -0.5 (sixteen pixels to a unit, row 0 on top).
    reads(8, 24, glm::vec3(1.0f), "a white sprite with no highlight");
    reads(24, 24, glm::vec3(1.0f), "a white sprite with tint 3 and glow 4 is the white it was");
    reads(40, 24, glm::vec3(0.6f, 1.0f, 0.6f), "a tint below 1 in some channel is what shows on a white sprite");
    reads(56, 24, glm::vec3(7.0f), "control: the same highlight on a plain unlit quad is 1 x 3 + 4");
    reads(8, 40, glm::vec3(1.0f), "a grey sprite is raised to white and no further");
    reads(24, 40, glm::vec3(0.75f), "a grey sprite under tint 1.5 is brighter below white");

    // Under a 2D light the tint multiplies that light's add too (RenderSystem::ApplyHighlight): each add is clamped to 1, their sum with the base is not, so there
    // the highlight can raise a sprite that the lamp already took above white.
    Light2DComponent lamp;
    lamp.intensity = 0.5f;
    lamp.range = 3.0f;
    lamp.height = 0.8f;
    float seen[2] = {0.0f, 0.0f};
    for (int highlighted = 0; highlighted < 2; ++highlighted) {
        h.ResetScene();
        linearScene(registry);
        LitSprite lit = white;
        lit.mask = 1;
        const entt::entity sprite = addQuad(registry, glm::vec2(0.0f), glm::vec2(2.0f, 2.0f), spriteMaterial(lit, {}));
        addLight(registry, glm::vec2(0.0f), lamp);
        const std::array<entt::entity, 1> one{sprite};
        HighlightStyle tinted;
        tinted.tint = glm::vec3(3.0f);
        const std::array<HighlightGroup, 1> group{HighlightGroup{one, tinted}};
        if (highlighted != 0) Highlights::Apply(registry, group, 0.0);
        h.Render(sceneCamera());
        seen[highlighted] = h.SceneHdr().At(32, 32, 0);
    }
    std::printf("  highlight on a lit sprite: %g without, %g with tint 3\n", seen[0], seen[1]);
    CHECK_MSG(seen[0] > 1.2f && seen[0] < 1.8f, "the lamp takes the plain sprite above white, by less than a whole add: " + std::to_string(seen[0]));
    CHECK_MSG(std::fabs(seen[1] - 2.0f) <= 0.01f, "with tint 3 the base is still 1 and the add is clamped at 1: " + std::to_string(seen[1]));
}

void testLight2dShadowStripsAgreeWithShadowKeep(FrameHarness& h) {
    // The coverage a scene file cannot author: Light2DShadowsComponent and Light2DShadowMask are runtime-only, so
    // a code-built registry gives a light one strip and the frame a mask. The pixel inside the strip is the
    // base plus the light's add scaled by Light2D::ShadowKeep; outside it the add is whole; and a sprite that
    // has not asked for shadows ignores the strip.
    Light2DComponent lamp;
    lamp.color = glm::vec3(1.0f);
    lamp.intensity = 1.6f;
    lamp.range = 4.0f;
    lamp.height = 0.8f;

    // A strip over the right half of the sprite, x from 0.3 to 1.4 and y from -1.4 to 1.4: the corners in
    // kShadowStripUv's order, so u runs along x and v along y.
    const float x0 = 0.3f, x1 = 1.4f, y0 = -1.4f, y1 = 1.4f;
    Light2DShadowsComponent shadows;
    Light2DShadowsComponent::Strip strip;
    strip.corners[0] = glm::vec2(x0, y0);
    strip.corners[1] = glm::vec2(x0, y1);
    strip.corners[2] = glm::vec2((x0 + x1) * 0.5f, y0);
    strip.corners[3] = glm::vec2(x1, y1);
    strip.corners[4] = glm::vec2(x1, y0);
    strip.opacity = 0.8f;
    shadows.strips.push_back(strip);

    // A mask of eight by two texels that is clear on the left of the strip's u and solid on the right.
    Light2DShadowMask mask;
    mask.width = 8;
    mask.height = 2;
    mask.alpha = {0.0f, 0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 1.0f, 1.0f,
                  0.0f, 0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 1.0f, 1.0f};

    LitSprite shadowed;
    shadowed.tint = glm::vec3(0.8f, 0.7f, 0.6f);
    shadowed.ambient = glm::vec3(0.3f);
    shadowed.shadows = true;
    LitSprite ignoring = shadowed;
    ignoring.shadows = false;

    const fs::path unused = scratchFile("unused", ".png");   // a flat map: never written, never read
    for (const LitSprite& test : {shadowed, ignoring}) {
        h.ResetScene();
        entt::registry& registry = h.Registry();
        displayEncodedScene(registry, glm::vec3(0.0f));
        const entt::entity sprite = addQuad(registry, glm::vec2(0.0f), glm::vec2(3.0f, 3.0f), spriteMaterial(test, unused));
        const entt::entity light = addLight(registry, glm::vec2(-0.4f, 0.2f), lamp);
        registry.emplace<Light2DShadowsComponent>(light, shadows);
        registry.ctx().insert_or_assign<Light2DShadowMask>(Light2DShadowMask(mask));
        h.Render(sceneCamera());
        const Image8 picture = h.Composited();
        const Oracle oracle(registry);
        const glm::mat4 model = modelOf(registry, sprite);

        const std::string name = test.shadows ? "a sprite that takes shadows" : "a sprite that does not";
        compareNinePoints(name.c_str(), picture, oracle, test, model, 2.0f);

        // Which of the nine the strip reaches, by the twin itself, and how much it takes away there.
        int inside = 0;
        int outside = 0;
        for (const glm::uvec2& point : kNinePoints) {
            const glm::vec2 world = worldAt(point.x, point.y);
            const float keep = Light2D::ShadowKeep(oracle.strips, oracle.ranges[0], mask.alpha.data(), mask.width,
                                                   mask.height, world);
            const bool covered = world.x >= x0 && world.x <= x1;
            if (covered && keep <= 0.9f) ++inside;
            if (!covered) {
                ++outside;
                CHECK_MSG(keep == 1.0f, "a point outside the strip keeps all of the light, " + std::to_string(keep));
            }
        }
        CHECK_MSG(inside >= 2, name + ": the strip visibly darkens at least two of the nine (" + std::to_string(inside) + ")");
        CHECK_MSG(outside >= 3, name + ": and at least three are outside it (" + std::to_string(outside) + ")");

        // Inside the strip, the pixel is the base plus the add times the keep; the same pixel with the shadows
        // switched off in the oracle is brighter, and the GPU matches the one the sprite asked for.
        const glm::uvec2 probe(44, 32);   // world (1.0, 0): inside the strip
        const glm::vec2 world = worldAt(probe.x, probe.y);
        const glm::vec3 whole = glm::clamp(oracle.Base(shadowed) + oracle.Lit(ignoring, model, world), 0.0f, 1.0f);
        const glm::vec3 kept = glm::clamp(oracle.Base(shadowed) + oracle.Lit(shadowed, model, world), 0.0f, 1.0f);
        CHECK_MSG(kept.x < whole.x - 8.0f / 255.0f, "the oracle's shadowed value is darker than the unshadowed one at the probe");
        const glm::vec3 wanted = test.shadows ? kept : whole;
        const glm::vec3 refused = test.shadows ? whole : kept;
        CHECK_MSG(nearByte(picture.At(probe.x, probe.y, 0), wanted.x, 2.0f),
                  name + ": the probe pixel is " + describePixel(picture, probe.x, probe.y) + ", wanted " + describeColor(wanted));
        CHECK_MSG(!nearByte(picture.At(probe.x, probe.y, 0), refused.x, 2.0f),
                  name + ": and is not the other answer, " + describeColor(refused));
    }

    // The next case must not inherit the mask: it is a context entry, which a registry clear leaves.
    h.ResetScene();
    CHECK_MSG(h.Registry().ctx().find<Light2DShadowMask>() == nullptr, "a reset scene has no shadow mask left over");
}

void testWritePngAndReadRgbaAgree(FrameHarness& h, DeviceFixture& f) {
    // ScreenCapture::WritePng is ReadRgba plus a forced alpha and a PNG encode, and splitting it must not
    // have changed its file: the PNG decodes to the very bytes ReadRgba returns, with alpha 255.
    h.ResetScene();
    displayEncodedScene(h.Registry(), glm::vec3(0.1f, 0.2f, 0.3f));
    addQuad(h.Registry(), glm::vec2(0.5f, -0.5f), glm::vec2(1.7f, 1.1f), flatColor(glm::vec3(0.9f, 0.4f, 0.2f)));
    h.Render(sceneCamera());

    const vk::Image presented = h.Offscreen().GetPresentedImage();
    std::vector<uint8_t> rgba;
    std::string error;
    CHECK_MSG(ScreenCapture::ReadRgba(*f.device, f.pool, presented, kSize, kSize, rgba, error), "ReadRgba reads: " + error);
    CHECK_EQ(rgba.size(), static_cast<size_t>(kSize) * kSize * 4);

    const fs::path png = scratchFile("capture", ".png");
    CHECK_MSG(ScreenCapture::WritePng(*f.device, f.pool, presented, kSize, kSize, png.string(), error),
              "WritePng writes: " + error);
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char* decoded = stbi_load(png.string().c_str(), &width, &height, &channels, 4);
    CHECK_MSG(decoded != nullptr, "and the file decodes");
    if (decoded != nullptr) {
        CHECK_MSG(width == static_cast<int>(kSize) && height == static_cast<int>(kSize), "at the picture's size");
        std::vector<uint8_t> forced = rgba;
        for (size_t i = 3; i < forced.size(); i += 4) forced[i] = 255;
        CHECK_MSG(std::memcmp(decoded, forced.data(), forced.size()) == 0,
                  "the PNG is ReadRgba's bytes with alpha forced to 255, byte for byte");
        // The picture is not all one value, so the equality is not a comparison of blanks.
        const Image8 picture = ToRgba8(rgba, kSize, kSize);
        CHECK_MSG(CountIf(picture, [&](uint32_t x, uint32_t y) { return picture.At(x, y, 0) > 150; }) > 100,
                  "and the picture has the quad in it");
        stbi_image_free(decoded);
    }
    std::error_code ec;
    fs::remove(png, ec);

    // ReadRgba does not touch the alpha: the composite's own is read as it is.
    const Image8 raw = ToRgba8(rgba, kSize, kSize);
    CHECK_MSG(raw.At(0, 0, 3) == 255, "the composite writes an opaque alpha, which ReadRgba leaves as it found it");
}

void testReadRgbaLeavesAlphaAndWritePngForcesIt(DeviceFixture& f) {
    // The composite writes an opaque alpha, so a picture of it cannot tell a reader that keeps the alpha from one that
    // forces it. An image of the test's own, cleared to a half-transparent colour, can: ReadRgba returns the device's
    // bytes untouched (alpha about 128), and WritePng's file is the same colour at alpha 255.
    constexpr uint32_t kW = 8;
    constexpr uint32_t kH = 8;
    VulkanImage image(*f.device, kW, kH, vk::Format::eR8G8B8A8Unorm,
                      vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst |
                          vk::ImageUsageFlagBits::eTransferSrc,
                      vk::ImageAspectFlagBits::eColor);
    OneShot(f, [&](vk::CommandBuffer cmd) {
        const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
        vk::ImageMemoryBarrier barrier{};
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image.GetImage();
        barrier.subresourceRange = range;
        barrier.oldLayout = vk::ImageLayout::eUndefined;
        barrier.newLayout = vk::ImageLayout::eTransferDstOptimal;
        barrier.dstAccessMask = vk::AccessFlagBits::eTransferWrite;
        cmd.pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, barrier);
        cmd.clearColorImage(image.GetImage(), vk::ImageLayout::eTransferDstOptimal,
                            vk::ClearColorValue{std::array<float, 4>{0.2f, 0.4f, 0.6f, 0.5f}}, range);
        // Where the composite leaves its output, which is where both readers expect an image to be.
        barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
        barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
        barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;
        cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eFragmentShader, {}, {}, {}, barrier);
    });

    std::vector<uint8_t> rgba;
    std::string error;
    CHECK_MSG(ScreenCapture::ReadRgba(*f.device, f.pool, image.GetImage(), kW, kH, rgba, error), "ReadRgba reads: " + error);
    CHECK_EQ(rgba.size(), static_cast<size_t>(kW) * kH * 4);
    if (rgba.size() == static_cast<size_t>(kW) * kH * 4) {
        CHECK_MSG(rgba[0] == 51 && rgba[1] == 102 && rgba[2] == 153, "the colour is the one cleared to: " +
                                                                         std::to_string(rgba[0]) + "," + std::to_string(rgba[1]) + "," + std::to_string(rgba[2]));
        CHECK_MSG(rgba[3] == 127 || rgba[3] == 128, "and its alpha is left as the device holds it, about half: " + std::to_string(rgba[3]));
    }

    const fs::path png = scratchFile("alpha", ".png");
    CHECK_MSG(ScreenCapture::WritePng(*f.device, f.pool, image.GetImage(), kW, kH, png.string(), error), "WritePng writes: " + error);
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char* decoded = stbi_load(png.string().c_str(), &width, &height, &channels, 4);
    CHECK_MSG(decoded != nullptr, "and the file decodes");
    if (decoded != nullptr) {
        CHECK_MSG(decoded[0] == 51 && decoded[1] == 102 && decoded[2] == 153 && decoded[3] == 255,
                  "the file holds that colour at alpha 255: " + std::to_string(decoded[0]) + "," + std::to_string(decoded[1]) + "," +
                      std::to_string(decoded[2]) + "," + std::to_string(decoded[3]));
        stbi_image_free(decoded);
    }
    std::error_code ec;
    fs::remove(png, ec);

    // A failure is a refusal, not a throw, and leaves `out` alone.
    std::vector<uint8_t> untouched = {1, 2, 3};
    CHECK_MSG(!ScreenCapture::ReadRgba(*f.device, f.pool, vk::Image{}, kW, kH, untouched, error) && untouched.size() == 3,
              "no image is refused with a reason and leaves the output alone: " + error);
    CHECK_MSG(!ScreenCapture::ReadRgba(*f.device, f.pool, image.GetImage(), 0, kH, untouched, error) && untouched.size() == 3,
              "and so is a size of zero: " + error);
}

// Runs one case, turning an exception (a Vulkan error, a harness that could not read what it was asked to)
// into a failure that names the case rather than an aborted suite.
void guarded(const char* name, const std::function<void()>& body) {
    try {
        body();
    } catch (const std::exception& error) {
        CHECK_MSG(false, std::string(name) + " threw: " + error.what());
    }
}


// HK8's scene: a floor, and two lamps of one kind, each with a slab of its own between it and the floor and its own shadow on it (at x = -2 and 2), and a picture of it with neither slab casting.
struct TwoLamps {
    CameraComponent camera;
    std::vector<entt::entity> slabs, lamps;   // left, then right
    bool leftFirst{false};                    // the left lamp is the one SelectLights gives the first slot
    ImageF open;
};

TwoLamps twoLamps(FrameHarness& h, LightType kind) {
    TwoLamps made;
    entt::registry& registry = h.Registry();
    linearScene(registry);
    made.camera = sceneCamera();
    made.camera.orthoHeight = 8.0f;   // the picture is x and y from -4 to 4
    MaterialComponent matte;
    matte.albedoColor = glm::vec4(1.0f);
    matte.roughness = 1.0f;
    matte.metallic = 0.0f;
    const entt::entity floorQuad = addQuad(registry, glm::vec2(0.0f), glm::vec2(12.0f, 12.0f), matte);
    registry.get<RenderableComponent>(floorQuad).castsShadow = false;
    for (const float side : {-1.0f, 1.0f}) {
        // 0.6 wide at z = 2, between a lamp at (-3 or 3, 0, 4) and the floor: the shadow's middle is at x = -2 or 2.
        const entt::entity slab = addQuad(registry, glm::vec2(2.5f * side, 0.0f), glm::vec2(0.6f, 0.6f), matte);
        registry.get<MeshComponent>(slab).primitiveType = "Cube";
        registry.get<TransformComponent>(slab).position.z = 2.0f;
        registry.get<TransformComponent>(slab).scale.z = 0.01f;
        made.slabs.push_back(slab);
        const entt::entity lamp = registry.create();
        registry.emplace<TransformComponent>(lamp).position = glm::vec3(3.0f * side, 0.0f, 4.0f);
        LightComponent& light = registry.emplace<LightComponent>(lamp);
        light.type = static_cast<int>(kind);
        light.direction = glm::vec3(-side * 0.25f, 0.0f, -1.0f);   // a spot's aim, inward; a point lamp has none
        light.innerAngle = 0.7f;
        light.outerAngle = 0.85f;
        light.color = glm::vec3(1.0f);
        light.intensity = 40.0f;
        light.range = 30.0f;
        light.castsShadow = true;
        made.lamps.push_back(lamp);
        // A speck of a caster in each of the six directions, well clear of the floor spots looked at: a cube face no caster reaches is not recorded at all, however the lamp moves, and
        // the pass counts are of faces that are.
        for (const glm::vec3 away : {glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, -1, 0), glm::vec3(0, 0, 1), glm::vec3(0, 0, -1)}) {
            const entt::entity speck = addQuad(registry, glm::vec2(0.0f), glm::vec2(0.05f), matte);
            registry.get<MeshComponent>(speck).primitiveType = "Cube";
            registry.get<TransformComponent>(speck).position = glm::vec3(3.0f * side, 0.0f, 4.0f) + 0.5f * away;
            registry.get<TransformComponent>(speck).scale.z = 0.05f;
        }
    }
    const std::vector<entt::entity> order = SelectLights(registry, made.camera.position, 256);
    CHECK_EQ(order.size(), size_t{2});
    made.leftFirst = order.front() == made.lamps[0];
    for (const entt::entity slab : made.slabs) registry.get<RenderableComponent>(slab).castsShadow = false;
    h.Render(made.camera);
    made.open = h.SceneHdr();
    for (const entt::entity slab : made.slabs) registry.get<RenderableComponent>(slab).castsShadow = true;
    return made;
}

// Each shadow's middle, against the picture with nothing casting: dark where `left` and `right` say it is there, as lit as the open floor where they say it is not.
void shadowsAre(FrameHarness& h, const TwoLamps& scene, const std::string& what, bool left, bool right) {
    h.Render(scene.camera);
    const ImageF now = h.SceneHdr();
    const uint32_t sample[2] = {18, 45};   // x = -1.69 and 1.69, clear of the slabs' own pixels
    for (size_t which = 0; which < 2; ++which) {
        const bool wanted = which == 0 ? left : right;
        const float ratio = now.At(sample[which], 31, 1) / std::max(scene.open.At(sample[which], 31, 1), 1e-4f);
        CHECK_MSG(wanted ? ratio < 0.6f : ratio > 0.9f, what + ": " + (which == 0 ? "left" : "right") + (wanted ? " is shadowed" : " is lit") + ", ratio " + std::to_string(ratio));
    }
}

// HK8 step 1: a budget below the capacity turns the lamps past it into non-casters, for point lamps and for spot lamps: two shadows at the default, only the first lamp's (SelectLights'
// order, which is what gives the slots) at one, none at zero. The passes are counted two ways: by the labels the renderer records around each depth pass when every lamp has moved (six
// for a point lamp that may cast, one for a spot lamp, none for a lamp past the budget), and by the statistics, whose total is the budget's and whose "saved" in a still frame is that
// total (a map outside the budget is not a pass saved).
void testTheLampBudgetDecidesWhoCasts(DeviceFixture& f) {
    if (f.device->UsesCompactSceneSet()) return;   // no lit surface
    const ShadowMapSizes small{64, 64, 64};
    for (const LightType kind : {LightType::Point, LightType::Spot}) {
        const std::string name = kind == LightType::Point ? "point lamps" : "spot lamps";
        const ShadowCasterBudget two{2, 2}, one{1, 1}, none{0, 0};
        FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1, true, 64, false, &small);
        VulkanRenderer& renderer = h.Renderer();
        const TwoLamps scene = twoLamps(h, kind);
        entt::registry& registry = h.Registry();

        shadowsAre(h, scene, name + " at two", true, true);
        CHECK(renderer.ApplyShadowCasterBudget(one));
        CHECK(renderer.GetShadowCasterBudget() == one);
        shadowsAre(h, scene, name + " at one", scene.leftFirst, !scene.leftFirst);
        CHECK(renderer.ApplyShadowCasterBudget(none));
        shadowsAre(h, scene, name + " at none", false, false);
        CHECK(renderer.ApplyShadowCasterBudget(two));
        shadowsAre(h, scene, name + " back at two", true, true);

        // The passes, when every lamp has moved: a lamp's own, six for a cube and one for a spot.
        const std::string mark = kind == LightType::Point ? "Shadow point slot " : "Shadow spot slot ";
        const size_t perLamp = kind == LightType::Point ? 6 : 1;
        DebugLabels::Functions counting;
        counting.begin = &countingBegin;
        counting.end = &countingEnd;
        renderer.UseDebugLabelFunctions(counting);
        const auto recorded = [&]() {
            for (const entt::entity lamp : scene.lamps) registry.get<TransformComponent>(lamp).position.y += 0.001f;
            g_labelLog = LabelLog{};
            h.Render(scene.camera);
            size_t passes = 0;
            for (const std::string& label : g_labelLog.begun) passes += label.rfind(mark, 0) == 0 ? 1 : 0;
            return passes;
        };
        struct Row { ShadowCasterBudget budget; size_t lamps; };
        for (const Row& row : {Row{two, 2}, Row{one, 1}, Row{none, 0}, Row{two, 2}}) {
            CHECK(renderer.ApplyShadowCasterBudget(row.budget));
            recorded();   // the frame a lamp loses its slot in also records the clear of its map
            CHECK_EQ(recorded(), row.lamps * perLamp);
            CHECK_EQ(renderer.GetRenderStats().shadowPasses, ShadowSettings::PassCount(row.budget));
            h.Render(scene.camera);   // nothing moves: every pass of the budget is saved, and no more than that
            CHECK_EQ(renderer.GetRenderStats().shadowPassesSkipped, ShadowSettings::PassCount(row.budget));
        }
        renderer.SetDebugLabels(false);
    }
}

// HK8 steps 2 and 3: four lamps of one kind over a floor, one toward each corner, each with a slab of its own between it and the floor and so its own shadow. A lamp's range ends short of
// the other three shadows (the shader skips a lamp past it), so each shadow is its own lamp's alone: a lamp that does not cast leaves it as lit as with no slab.
struct FourLamps {
    CameraComponent camera;
    std::array<entt::entity, 4> slabs{}, lamps{};
    std::array<size_t, 4> slot{};   // where SelectLights' order, which gives the slots, puts lamp i
    ImageF open;                    // the picture with no slab casting
};

// Lamp i's corner: (-1, -1), (1, -1), (-1, 1), (1, 1). Its shadow's middle is 2 x the corner and 0.6 either side of it; the pixel looked at is at 1.69 x the corner, clear of the slab's own.
constexpr std::array<std::array<float, 2>, 4> kCorners{{{-1.0f, -1.0f}, {1.0f, -1.0f}, {-1.0f, 1.0f}, {1.0f, 1.0f}}};
constexpr std::array<std::array<uint32_t, 2>, 4> kCornerPixels{{{18, 45}, {45, 45}, {18, 18}, {45, 18}}};
// What a spot lamp aims off its shadow's middle: four different ways, so that each shadow is at its own place in its own map. A shadow read from another lamp's layer then finds no
// occluder there; with all four aimed at their shadows the maps would be alike and a wrong layer would draw the right picture.
constexpr std::array<std::array<float, 2>, 4> kAimOffsets{{{1.2f, 0.0f}, {0.0f, 1.2f}, {-1.2f, 0.0f}, {0.0f, -1.2f}}};

FourLamps fourLamps(FrameHarness& h, LightType kind) {
    FourLamps made;
    entt::registry& registry = h.Registry();
    linearScene(registry);
    made.camera = sceneCamera();
    made.camera.orthoHeight = 8.0f;   // the picture is x and y from -4 to 4
    MaterialComponent matte;
    matte.albedoColor = glm::vec4(1.0f);
    matte.roughness = 1.0f;
    matte.metallic = 0.0f;
    const entt::entity floorQuad = addQuad(registry, glm::vec2(0.0f), glm::vec2(12.0f, 12.0f), matte);
    registry.get<RenderableComponent>(floorQuad).castsShadow = false;
    for (size_t i = 0; i < 4; ++i) {
        const glm::vec2 corner(kCorners[i][0], kCorners[i][1]);
        // 0.6 wide at z = 2, halfway between the lamp at (3 x the corner, 4) and the floor: the shadow's middle is at 2 x the corner.
        const entt::entity slab = addQuad(registry, 2.5f * corner, glm::vec2(0.6f, 0.6f), matte);
        registry.get<MeshComponent>(slab).primitiveType = "Cube";
        registry.get<TransformComponent>(slab).position.z = 2.0f;
        registry.get<TransformComponent>(slab).scale.z = 0.01f;
        made.slabs[i] = slab;
        const glm::vec3 at(3.0f * corner, 4.0f);
        const entt::entity lamp = registry.create();
        registry.emplace<TransformComponent>(lamp).position = at;
        LightComponent& light = registry.emplace<LightComponent>(lamp);
        light.type = static_cast<int>(kind);
        light.direction = glm::vec3(2.0f * corner + glm::vec2(kAimOffsets[i][0], kAimOffsets[i][1]), 0.0f) - at;   // a spot's aim; a point lamp has none
        light.innerAngle = 0.7f;
        light.outerAngle = 0.85f;
        light.color = glm::vec3(1.0f);
        light.intensity = 100.0f;
        light.range = 5.5f;   // its own shadow is 4.4 to 4.6 away, the nearest of the others 6.3
        light.castsShadow = true;
        made.lamps[i] = lamp;
        // A speck of a caster beside and above the lamp, as in twoLamps: a cube face no caster reaches is not recorded at all, and the pass counts are of faces that are. None below: the slab is
        // on that face, and a speck there would throw a shadow of its own on the floor.
        for (const glm::vec3 away : {glm::vec3(1, 0, 0), glm::vec3(-1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, -1, 0), glm::vec3(0, 0, 1)}) {
            const entt::entity speck = addQuad(registry, glm::vec2(0.0f), glm::vec2(0.05f), matte);
            registry.get<MeshComponent>(speck).primitiveType = "Cube";
            registry.get<TransformComponent>(speck).position = at + 0.5f * away;
            registry.get<TransformComponent>(speck).scale.z = 0.05f;
        }
    }
    const std::vector<entt::entity> order = SelectLights(registry, made.camera.position, 256);
    CHECK_EQ(order.size(), size_t{4});
    for (size_t i = 0; i < 4; ++i) {
        made.slot[i] = static_cast<size_t>(std::find(order.begin(), order.end(), made.lamps[i]) - order.begin());
    }
    for (const entt::entity slab : made.slabs) registry.get<RenderableComponent>(slab).castsShadow = false;
    h.Render(made.camera);
    made.open = h.SceneHdr();
    for (const entt::entity slab : made.slabs) registry.get<RenderableComponent>(slab).castsShadow = true;
    return made;
}

// Lamp i's shadow is there when its slot is below `casting`, and the floor there is as lit as with no slab when it is not. Returns the picture.
ImageF fourShadowsAre(FrameHarness& h, const FourLamps& scene, const std::string& what, size_t casting) {
    h.Render(scene.camera);
    const ImageF now = h.SceneHdr();
    for (size_t i = 0; i < 4; ++i) {
        const uint32_t x = kCornerPixels[i][0], y = kCornerPixels[i][1];
        const float open = scene.open.At(x, y, 1);
        const float ratio = now.At(x, y, 1) / std::max(open, 1e-4f);
        const bool wanted = scene.slot[i] < casting;
        CHECK_MSG(open > 0.5f, what + ": lamp " + std::to_string(i) + " lights its corner, " + std::to_string(open));
        CHECK_MSG(wanted ? ratio < 0.6f : ratio > 0.9f, what + ": lamp " + std::to_string(i) + " (slot " + std::to_string(scene.slot[i]) + ")" +
                                                            (wanted ? " is shadowed" : " is lit") + ", ratio " + std::to_string(ratio));
    }
    return now;
}

// HK8 steps 2 and 3: a budget past two gives the third and fourth lamp of a kind a shadow of its own, and one of two gives them none, without touching the first two shadows. The pictures at
// a budget of two and of four differ only around the shadows of the lamps beyond the second. The passes are those of four lamps, by the labels and by the statistics, and a renderer built
// with the budget draws what one raised to it does.
void testFourLampsCastTheirOwnShadows(DeviceFixture& f, LightType kind) {
    if (f.device->UsesCompactSceneSet()) return;   // no lit surface
    const bool point = kind == LightType::Point;
    const std::string name = point ? "four point lamps" : "four spot lamps";
    const ShadowMapSizes small{64, 64, 64};
    const ShadowCasterBudget two{2, 2}, three = point ? ShadowCasterBudget{3, 2} : ShadowCasterBudget{2, 3}, four = point ? ShadowCasterBudget{4, 2} : ShadowCasterBudget{2, 4};
    ImageF atFour;
    {
        FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1, true, 64, false, &small);
        VulkanRenderer& renderer = h.Renderer();
        const FourLamps scene = fourLamps(h, kind);
        const ImageF atTwo = fourShadowsAre(h, scene, name + " at the default two", 2);

        CHECK(renderer.ApplyShadowCasterBudget(four));
        CHECK(renderer.GetShadowCasterBudget() == four);
        const VulkanRenderer::ShadowImageShape shape = renderer.GetShadowImageShape();
        CHECK_MSG((point ? shape.cubes : shape.spotLayers) == 4u, name + ": four maps, " + std::to_string(point ? shape.cubes : shape.spotLayers));
        atFour = fourShadowsAre(h, scene, name + " at four", 4);

        // The first two shadows are where they were: every pixel that changed is by the shadow of a lamp past the second (the shadow, its soft edge and its slab), and each of those two changed.
        std::array<size_t, 4> changed{};
        size_t elsewhere = 0;
        for (uint32_t py = 0; py < kSize; ++py) {
            for (uint32_t px = 0; px < kSize; ++px) {
                bool differs = false;
                for (int c = 0; c < 3; ++c) differs = differs || atTwo.At(px, py, c) != atFour.At(px, py, c);
                if (!differs) continue;
                const glm::vec2 at((static_cast<float>(px) + 0.5f) / 8.0f - 4.0f, 4.0f - (static_cast<float>(py) + 0.5f) / 8.0f);
                bool accounted = false;
                for (size_t i = 0; i < 4; ++i) {
                    const glm::vec2 centre = 2.0f * glm::vec2(kCorners[i][0], kCorners[i][1]);   // the shadow's middle; the soft edge of a 64-texel spot map reaches 1.1 from it
                    if (scene.slot[i] >= 2 && std::fabs(at.x - centre.x) <= 1.1f && std::fabs(at.y - centre.y) <= 1.1f) {
                        ++changed[i];
                        accounted = true;
                    }
                }
                if (!accounted) ++elsewhere;
            }
        }
        CHECK_MSG(elsewhere == 0, name + ": only the shadows past the second changed, " + std::to_string(elsewhere) + " pixel(s) elsewhere");
        for (size_t i = 0; i < 4; ++i) {
            if (scene.slot[i] >= 2) CHECK_MSG(changed[i] >= 20, name + ": lamp " + std::to_string(i) + "'s shadow appeared, " + std::to_string(changed[i]) + " pixel(s)");
        }

        CHECK(renderer.ApplyShadowCasterBudget(three));
        fourShadowsAre(h, scene, name + " lowered to three", 3);
        CHECK(renderer.ApplyShadowCasterBudget(two));
        const ImageF again = fourShadowsAre(h, scene, name + " back at two", 2);
        size_t differ = 0;
        for (uint32_t py = 0; py < kSize; ++py) {
            for (uint32_t px = 0; px < kSize; ++px) {
                for (int c = 0; c < 3; ++c) differ += again.At(px, py, c) != atTwo.At(px, py, c) ? 1 : 0;
            }
        }
        CHECK_EQ(differ, size_t{0});

        // The passes, when every lamp has moved: six for a cube and one for a spot, for each of the four.
        CHECK(renderer.ApplyShadowCasterBudget(four));
        entt::registry& registry = h.Registry();
        const std::string mark = point ? "Shadow point slot " : "Shadow spot slot ";
        DebugLabels::Functions counting;
        counting.begin = &countingBegin;
        counting.end = &countingEnd;
        renderer.UseDebugLabelFunctions(counting);
        const auto recorded = [&]() {
            for (const entt::entity lamp : scene.lamps) registry.get<TransformComponent>(lamp).position.y += 0.001f;
            g_labelLog = LabelLog{};
            h.Render(scene.camera);
            size_t passes = 0;
            for (const std::string& label : g_labelLog.begun) passes += label.rfind(mark, 0) == 0 ? 1 : 0;
            return passes;
        };
        recorded();   // the maps were kept at two, so the lamps past it are drawn again
        CHECK_EQ(recorded(), size_t{4} * (point ? 6u : 1u));
        CHECK_EQ(renderer.GetRenderStats().shadowPasses, ShadowSettings::PassCount(four));
        h.Render(scene.camera);   // nothing moves: every pass of the budget is saved
        CHECK_EQ(renderer.GetRenderStats().shadowPassesSkipped, ShadowSettings::PassCount(four));
        renderer.SetDebugLabels(false);
    }
    // A renderer built for the budget draws what one raised to it did.
    FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1, true, 64, false, &small, &four);
    const FourLamps scene = fourLamps(h, kind);
    const ImageF built = fourShadowsAre(h, scene, name + " built at four", 4);
    size_t differ = 0;
    for (uint32_t py = 0; py < kSize; ++py) {
        for (uint32_t px = 0; px < kSize; ++px) {
            for (int c = 0; c < 3; ++c) differ += built.At(px, py, c) != atFour.At(px, py, c) ? 1 : 0;
        }
    }
    CHECK_EQ(differ, size_t{0});
}

// HK7 step 3: the mist layer's two numbers reach the scene block beside the fog's colour and density, zero when the scene has no layer. A layer that covers
// the whole ray is the distance fog, so the picture is that fog's however the shader reads the numbers. The drawn layer itself is the next case's (step 5).
void testTheMistLayerIsHandedToTheSceneBlock(DeviceFixture& f, FrameHarness& h) {
    if (f.device->UsesCompactSceneSet()) return;   // no lit surface, so no fog
    h.ResetScene();
    entt::registry& registry = h.Registry();
    linearScene(registry);
    MaterialComponent matte;
    matte.albedoColor = glm::vec4(1.0f);
    matte.roughness = 1.0f;
    matte.metallic = 0.0f;
    addQuad(registry, glm::vec2(0.0f), glm::vec2(4.0f, 4.0f), matte);

    const auto render = [&](float density, float base, float falloff) {
        RenderSettings settings = registry.ctx().get<RenderSettings>();
        settings.fogDensity = density;
        settings.fogColor[0] = 1.0f;
        settings.fogColor[1] = 0.0f;
        settings.fogColor[2] = 0.0f;
        settings.fogBaseHeight = base;
        settings.fogHeightFalloff = falloff;
        registry.ctx().insert_or_assign<RenderSettings>(RenderSettings(settings));
        h.Render(sceneCamera());
        return h.SceneHdr();
    };
    const auto lanes = [&]() { return h.Renderer().GetLastSceneUniforms().fogHeight; };
    const auto colour = [&]() { return h.Renderer().GetLastSceneUniforms().fogColorAndDensity; };

    const ImageF clear = render(0.0f, 0.0f, 0.0f);
    const ImageF distance = render(0.1f, 0.0f, 0.0f);
    CHECK(lanes() == glm::vec4(0.0f));
    CHECK(colour() == glm::vec4(1.0f, 0.0f, 0.0f, 0.1f));
    CHECK_MSG(distance.At(kSize / 2, kSize / 2, 1) < 0.9f * clear.At(kSize / 2, kSize / 2, 1), "the control: the distance fog is seen");

    // A layer above everything here: camera and quad are both below its base.
    const ImageF covered = render(0.1f, 100.0f, 0.5f);
    CHECK(lanes() == glm::vec4(100.0f, 0.5f, 0.0f, 0.0f));
    CHECK(colour() == glm::vec4(1.0f, 0.0f, 0.0f, 0.1f));
    size_t different = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) {
            for (int c = 0; c < 3; ++c) different += covered.At(x, y, c) != distance.At(x, y, c) ? 1 : 0;
        }
    }
    CHECK_EQ(different, size_t{0});

    render(0.1f, 100.0f, 0.0f);
    CHECK_MSG(lanes() == glm::vec4(0.0f), "a base with no falloff is no layer");

    // A scene with no settings at all writes no fog and no layer.
    registry.ctx().erase<RenderSettings>();
    h.Render(sceneCamera());
    CHECK(lanes() == glm::vec4(0.0f));
    CHECK(colour() == glm::vec4(0.0f));
}

// HK8 step 4: the lamps' maps are made for the budget. A budget of 1 has one cube and one spot layer, 0 has one minimum-size placeholder of each (the shader's descriptors must name an image),
// and the sizes a game asked for are still what it is told. A budget raised past what there is room for replaces the maps between frames, one lowered keeps them, a new size makes them for the
// budget there is, and a replacement that fails keeps the maps and the budget there were.
void testTheLampShadowMapsAreMadeForTheBudget(DeviceFixture& f) {
    if (f.device->UsesCompactSceneSet()) return;   // no lit surface
    const ShadowMapSizes small{64, 64, 64};
    const ShadowCasterBudget two{2, 2}, one{1, 1}, none{0, 0};
    const auto shaped = [](VulkanRenderer& renderer, uint32_t cubes, uint32_t cubeSide, uint32_t layers, uint32_t spotSide, const std::string& when) {
        const VulkanRenderer::ShadowImageShape shape = renderer.GetShadowImageShape();
        CHECK_MSG(shape.cubes == cubes && shape.cubeSide == cubeSide && shape.spotLayers == layers && shape.spotSide == spotSide,
                  when + ": " + std::to_string(shape.cubes) + " cube(s) of " + std::to_string(shape.cubeSide) + ", " + std::to_string(shape.spotLayers) + " spot layer(s) of " + std::to_string(shape.spotSide));
        // Every element of the shader's cube array is written whatever the cubes: an unwritten one is undefined behaviour, which validation does not see through a computed index.
        CHECK_MSG(shape.cubeDescriptors == ShadowSettings::kPointCasters, when + ": " + std::to_string(shape.cubeDescriptors) + " cube descriptor(s) written");
    };
    {
        FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1, true, 64, false, &small);
        shaped(h.Renderer(), 2, 64, 2, 64, "at the default");
    }
    {
        const ShadowCasterBudget uneven{1, 0};
        FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1, true, 64, false, &small, &uneven);
        shaped(h.Renderer(), 1, 64, 1, 16, "made with one point lamp and no spot");
        CHECK(h.Renderer().GetShadowMapSizes() == small);
    }
    for (const LightType kind : {LightType::Point, LightType::Spot}) {
        const std::string name = kind == LightType::Point ? "point lamps" : "spot lamps";
        FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1, true, 64, false, &small, &none);
        VulkanRenderer& renderer = h.Renderer();
        shaped(renderer, 1, 16, 1, 16, "made for no lamp");
        CHECK(renderer.GetShadowMapSizes() == small && renderer.GetShadowCasterBudget() == none);
        const TwoLamps scene = twoLamps(h, kind);
        shadowsAre(h, scene, name + " made for none", false, false);

        const uint64_t before = renderer.ShadowRebuilds();
        renderer.FailNextShadowRebuildForTest();
        std::ostringstream captured;
        std::streambuf* const previous = std::cerr.rdbuf(captured.rdbuf());
        const bool raised = renderer.ApplyShadowCasterBudget(two);
        std::cerr.rdbuf(previous);
        CHECK(!raised);
        CHECK_MSG(captured.str().find("could not be replaced") != std::string::npos, captured.str());
        CHECK(renderer.GetShadowCasterBudget() == none && renderer.ShadowRebuilds() == before);
        shaped(renderer, 1, 16, 1, 16, "after a raise that failed");
        shadowsAre(h, scene, name + " after a raise that failed", false, false);

        CHECK(renderer.ApplyShadowCasterBudget(one));
        CHECK_EQ(renderer.ShadowRebuilds(), before + 1);
        shaped(renderer, 1, 64, 1, 64, "raised to one");
        shadowsAre(h, scene, name + " raised to one", scene.leftFirst, !scene.leftFirst);
        CHECK(renderer.ApplyShadowCasterBudget(two));
        CHECK_EQ(renderer.ShadowRebuilds(), before + 2);
        shaped(renderer, 2, 64, 2, 64, "raised to two");
        shadowsAre(h, scene, name + " raised to two", true, true);

        // Lowered: the maps are kept, and the lamps past the number stop casting.
        const ShadowCasterBudget pointOnly{1, 0};
        CHECK(renderer.ApplyShadowCasterBudget(pointOnly));
        CHECK_EQ(renderer.ShadowRebuilds(), before + 2);
        shaped(renderer, 2, 64, 2, 64, "lowered");
        shadowsAre(h, scene, name + " lowered", kind == LightType::Point && scene.leftFirst, kind == LightType::Point && !scene.leftFirst);

        // A new point size makes the cubes again for the budget there is (one), and leaves the spot array, whose size is unchanged.
        CHECK(renderer.ApplyShadowResolution(ShadowMapSizes{64, 128, 64}));
        CHECK_EQ(renderer.ShadowRebuilds(), before + 3);
        shaped(renderer, 1, 128, 2, 64, "a new cube size");
        shadowsAre(h, scene, name + " at a new cube size", kind == LightType::Point && scene.leftFirst, kind == LightType::Point && !scene.leftFirst);

        // And the control's requests reach the same place, two at once as one replacement.
        ShadowQualityControl control;
        control.RequestCasterBudget(2, 2);
        control.RequestMapSizes(64, 64);
        renderer.ApplyShadowQuality(control);
        CHECK_EQ(renderer.ShadowRebuilds(), before + 4);
        CHECK(control.CurrentBudget() == two && control.CurrentSizes() == renderer.GetShadowMapSizes());
        shaped(renderer, 2, 64, 2, 64, "through the control");
        shadowsAre(h, scene, name + " through the control", true, true);
    }
}

// ---- HK6 stage B step 7: the depth prepass ------------------------------------------------------------------------------------------

// What a consumer of the prepass does, inside the frame that wrote it: waits on the FRAGMENT stage, where a shader would read, and copies the depth out.
// Only the renderer's own barrier after the pass makes that wait enough, so synchronization validation reports a barrier left out, and plain
// validation reports the layout it would have left behind.
struct DepthCopy {
    DeviceFixture& f;
    std::unique_ptr<VulkanBuffer> host;
    uint32_t width{0};
    uint32_t height{0};
    int records{0};

    void Record(vk::CommandBuffer cmd, vk::Image image, uint32_t w, uint32_t h) {
        width = w;
        height = h;
        ++records;
        host = std::make_unique<VulkanBuffer>(f.device->GetAllocator(), vk::DeviceSize{w} * h * 4, vk::BufferUsageFlagBits::eTransferDst,
                                              VMA_MEMORY_USAGE_GPU_TO_CPU, VMA_ALLOCATION_CREATE_MAPPED_BIT);
        const auto barrier = [&](vk::ImageLayout from, vk::ImageLayout to, vk::PipelineStageFlags srcStage, vk::AccessFlags srcAccess,
                                 vk::PipelineStageFlags dstStage, vk::AccessFlags dstAccess) {
            vk::ImageMemoryBarrier b{};
            b.oldLayout = from;
            b.newLayout = to;
            b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = image;
            b.subresourceRange = vk::ImageSubresourceRange{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
            b.srcAccessMask = srcAccess;
            b.dstAccessMask = dstAccess;
            cmd.pipelineBarrier(srcStage, dstStage, {}, {}, {}, b);
        };
        barrier(vk::ImageLayout::eDepthStencilReadOnlyOptimal, vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits::eFragmentShader,
                vk::AccessFlags{}, vk::PipelineStageFlagBits::eTransfer, vk::AccessFlagBits::eTransferRead);
        vk::BufferImageCopy region{};
        region.imageSubresource = vk::ImageSubresourceLayers{vk::ImageAspectFlagBits::eDepth, 0, 0, 1};
        region.imageExtent = vk::Extent3D{w, h, 1};
        cmd.copyImageToBuffer(image, vk::ImageLayout::eTransferSrcOptimal, host->GetBuffer(), region);
        barrier(vk::ImageLayout::eTransferSrcOptimal, vk::ImageLayout::eDepthStencilReadOnlyOptimal, vk::PipelineStageFlagBits::eTransfer,
                vk::AccessFlags{}, vk::PipelineStageFlagBits::eFragmentShader, vk::AccessFlagBits::eShaderRead);
    }

    std::vector<float> Read() const {
        vmaInvalidateAllocation(f.device->GetAllocator(), host->GetAllocation(), 0, VK_WHOLE_SIZE);
        std::vector<float> out(size_t{width} * height);
        std::memcpy(out.data(), host->GetMappedData(), out.size() * sizeof(float));
        return out;
    }
};

// Where a world point lands, through the camera's own matrices: its pixel on a w x h target and the depth it is written with.
struct Projected {
    uint32_t x;
    uint32_t y;
    float depth;
};
Projected projectTo(const CameraComponent& camera, const glm::vec3& world, uint32_t w, uint32_t h) {
    const glm::vec4 clip = camera.getProjectionMatrix() * camera.getViewMatrix() * glm::vec4(world, 1.0f);
    const glm::vec3 ndc = glm::vec3(clip) / clip.w;
    return Projected{static_cast<uint32_t>((ndc.x * 0.5f + 0.5f) * static_cast<float>(w)),
                     static_cast<uint32_t>((ndc.y * 0.5f + 0.5f) * static_cast<float>(h)), ndc.z};
}

entt::entity addQuadAt(entt::registry& registry, const glm::vec3& centre, const glm::vec2& size, const MaterialComponent& material) {
    const entt::entity entity = addQuad(registry, glm::vec2(centre), size, material);
    registry.get<TransformComponent>(entity).position.z = centre.z;
    return entity;
}

// The scene the pictures below look at: an opaque plane at z = 0, an opaque quad in front of it that casts no shadow, and in front of both a
// blended quad and a cut-out one, neither of which the prepass may write.
struct DepthScene {
    glm::vec3 plane{0.0f, 0.0f, 0.0f};
    glm::vec3 near{0.6f, 0.6f, 1.0f};
    glm::vec3 glass{-0.6f, -0.6f, 2.0f};
    glm::vec3 cut{-0.6f, 0.6f, 2.0f};
    glm::vec3 nowhere{1.9f, 1.9f, 0.0f};   // outside every quad, so the clear value
};
void buildDepthScene(entt::registry& registry, const DepthScene& at) {
    linearScene(registry);
    addQuadAt(registry, at.plane, glm::vec2(3.0f), flatColor(glm::vec3(0.2f, 0.4f, 0.6f)));
    const entt::entity near = addQuadAt(registry, at.near, glm::vec2(0.8f), flatColor(glm::vec3(0.9f, 0.1f, 0.1f)));
    registry.get<RenderableComponent>(near).castsShadow = false;
    MaterialComponent glass = flatColor(glm::vec3(0.1f, 0.9f, 0.1f));
    glass.transparent = true;
    glass.albedoColor.a = 0.5f;
    addQuadAt(registry, at.glass, glm::vec2(0.6f), glass);
    MaterialComponent cut = flatColor(glm::vec3(0.9f, 0.9f, 0.1f));
    cut.alphaCutoff = 0.5f;   // every texel passes it; the prepass leaves the surface out all the same
    addQuadAt(registry, at.cut, glm::vec2(0.6f), cut);
}

void testTheDepthPrepassRunsOnlyWhenAskedAndChangesNoPicture(DeviceFixture& f) {
    DepthCopy copy{f, nullptr};
    FrameHarness h(f, kSize, kSize);
    const DepthScene at;
    buildDepthScene(h.Registry(), at);
    VulkanRenderer& renderer = h.Renderer();
    renderer.SetAfterSceneDepthForTest([&](vk::CommandBuffer cmd, vk::Image image, uint32_t w, uint32_t h2) { copy.Record(cmd, image, w, h2); });

    CameraComponent perspective = sceneCamera();
    perspective.projection = CameraComponent::Projection::Perspective;
    perspective.fov = 45.0f;
    perspective.position = glm::vec3(0.0f, 0.0f, 6.0f);
    perspective.nearPlane = 0.5f;
    perspective.farPlane = 50.0f;

    for (const CameraComponent& camera : {sceneCamera(), perspective}) {
        const bool orthographic = camera.isOrthographic();
        const std::string name = orthographic ? "orthographic" : "perspective";

        const int before = copy.records;
        h.Render(camera);
        CHECK_MSG(renderer.GetRenderStats().depthPrepassDraws == 0 && copy.records == before, name + ": nothing asked, nothing recorded");
        CHECK_MSG(renderer.GetSceneDepthExtent() == vk::Extent2D(1, 1), name + ": and binding 14 reads the stand-in");
        const ImageF without = h.SceneHdr();

        renderer.RequestSceneDepth();
        h.Render(camera);
        CHECK_MSG(renderer.GetRenderStats().depthPrepassDraws == 2, name + ": the plane and the quad in front of it, not the blended or cut-out one, counted " +
                                                                       std::to_string(renderer.GetRenderStats().depthPrepassDraws));
        CHECK_MSG(copy.records == before + 1, name + ": the prepass was recorded once");
        CHECK_MSG(renderer.GetSceneDepthExtent() == vk::Extent2D(kSize, kSize), name + ": binding 14 reads the image the prepass wrote");
        const ImageF with = h.SceneHdr();
        CHECK_MSG(without.data == with.data, name + ": the scene picture is the same, bit for bit");

        const std::vector<float> depth = copy.Read();
        CHECK(copy.width == kSize && copy.height == kSize);
        const auto at_ = [&](const Projected& p) { return depth[size_t{p.y} * copy.width + p.x]; };
        const Projected plane = projectTo(camera, at.plane + glm::vec3(0.9f, -0.9f, 0.0f), kSize, kSize);
        const Projected near = projectTo(camera, at.near, kSize, kSize);
        const Projected glass = projectTo(camera, at.glass, kSize, kSize);
        const Projected cut = projectTo(camera, at.cut, kSize, kSize);
        CHECK_MSG(std::abs(at_(plane) - plane.depth) < 1e-5f, name + ": the plane's depth, read " + std::to_string(at_(plane)));
        CHECK_MSG(std::abs(at_(near) - near.depth) < 1e-5f, name + ": the quad in front of it, though it casts no shadow, read " + std::to_string(at_(near)));
        // Behind the blended and the cut-out quads is the plane, at the plane's own depth: a plane facing the eye has one depth everywhere.
        CHECK_MSG(std::abs(at_(glass) - plane.depth) < 1e-5f, name + ": a blended surface writes nothing, read " + std::to_string(at_(glass)));
        CHECK_MSG(std::abs(at_(cut) - plane.depth) < 1e-5f, name + ": a cut-out surface is not in the prepass, read " + std::to_string(at_(cut)));
        CHECK_MSG(std::abs(at_(plane) - at_(near)) > 1e-3f, name + ": and the two depths differ, so the order of the two is read");
        CHECK_MSG(depth[0] == 1.0f, name + ": where nothing is, the far plane");
        // The contract's formula, on the depth that was really written.
        const float n = camera.nearPlane, farPlane = camera.farPlane;
        const float distance = SceneDepth::ViewDistance(at_(plane), n, farPlane, orthographic);
        CHECK_MSG(std::abs(distance - camera.position.z) < 1e-2f, name + ": the read depth gives the eye's distance to the plane, " + std::to_string(distance));
    }

    // Asked through the registry, as a game asks: taken by one frame, and the next records nothing again.
    SceneDepthControl control;
    h.Registry().ctx().insert_or_assign<SceneDepthControl*>(&control);
    control.Request();
    h.Render(sceneCamera());
    CHECK_EQ(renderer.GetRenderStats().depthPrepassDraws, uint32_t{2});
    CHECK_MSG(!control.Requested(), "a request is for one frame");
    const int after = copy.records;
    h.Render(sceneCamera());
    CHECK(renderer.GetRenderStats().depthPrepassDraws == 0 && copy.records == after);
    h.Registry().ctx().erase<SceneDepthControl*>();
    // Both frames in flight go back to the stand-in, one after the other.
    for (int i = 0; i < 2; ++i) {
        h.Render(sceneCamera());
        CHECK(renderer.GetSceneDepthExtent() == vk::Extent2D(1, 1));
    }

    // A target of another size: the image is made again at it.
    h.Offscreen().RequestResize(96, 48);
    CameraComponent wide = sceneCamera();
    wide.aspect = 2.0f;
    renderer.RequestSceneDepth();
    h.Render(wide, 2);
    renderer.RequestSceneDepth();
    h.Render(wide);
    CHECK(copy.width == 96 && copy.height == 48);
    CHECK(renderer.GetSceneDepthExtent() == vk::Extent2D(96, 48));
    if (copy.width == 96 && copy.height == 48) {
        const std::vector<float> depth = copy.Read();
        const Projected centre = projectTo(wide, at.plane, 96, 48);
        CHECK(std::abs(depth[size_t{centre.y} * 96 + centre.x] - centre.depth) < 1e-5f);
    }
    renderer.SetAfterSceneDepthForTest({});
}

// Two materials in one file, the cut-out one FIRST: a whole-mesh draw, or the first section's, would write the holes.
const char* kCutThenSolidGltf = R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "nodes": [ 0 ] } ],
  "nodes": [ { "mesh": 0 } ],
  "materials": [ { "name": "leaf", "alphaMode": "MASK", "alphaCutoff": 0.5 }, { "name": "trunk" } ],
  "meshes": [ { "primitives": [
      { "attributes": { "POSITION": 0, "COLOR_0": 1 }, "indices": 2, "material": 0 },
      { "attributes": { "POSITION": 0, "COLOR_0": 1 }, "indices": 2, "material": 1 } ] } ],
  "buffers": [ { "byteLength": 56,
      "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA/wAA/wD/AP8AAP//AAABAAIAAAA=" } ],
  "bufferViews": [
      { "buffer": 0, "byteOffset": 0,  "byteLength": 36 },
      { "buffer": 0, "byteOffset": 36, "byteLength": 12 },
      { "buffer": 0, "byteOffset": 48, "byteLength": 6 } ],
  "accessors": [
      { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0,0,0], "max": [1,1,0] },
      { "bufferView": 1, "componentType": 5121, "count": 3, "type": "VEC4", "normalized": true },
      { "bufferView": 2, "componentType": 5123, "count": 3, "type": "SCALAR" } ]
})";

void testTheDepthPrepassGathersTheOpaqueSurfacesOnly(DeviceFixture& f) {
    const fs::path model = scratchFile("cut-then-solid", ".gltf");
    std::ofstream(model, std::ios::binary) << kCutThenSolidGltf;

    FrameHarness h(f, kSize, kSize);
    entt::registry& registry = h.Registry();
    linearScene(registry);
    const entt::entity plain = addQuad(registry, glm::vec2(0.0f), glm::vec2(1.0f), flatColor(glm::vec3(1.0f)));
    const entt::entity hidden = addQuad(registry, glm::vec2(0.0f), glm::vec2(1.0f), flatColor(glm::vec3(1.0f)));
    registry.get<RenderableComponent>(hidden).isVisible = false;
    const entt::entity off = addQuad(registry, glm::vec2(0.0f), glm::vec2(1.0f), flatColor(glm::vec3(1.0f)));
    Activation::SetActive(registry, off, false);
    std::vector<entt::entity> skinned;
    for (int i = 0; i < 2; ++i) {
        const entt::entity rig = addQuad(registry, glm::vec2(0.0f), glm::vec2(1.0f), flatColor(glm::vec3(1.0f)));
        registry.emplace<SkinnedMeshComponent>(rig).jointMatrices.assign(3, glm::mat4(1.0f));
        skinned.push_back(rig);
    }
    const entt::entity tree = registry.create();
    registry.emplace<TransformComponent>(tree);
    registry.emplace<MeshComponent>(tree, "Custom", model.string(), 0u, 0u);
    registry.emplace<MaterialComponent>(tree, flatColor(glm::vec3(1.0f)));
    registry.emplace<RenderableComponent>(tree);

    h.Render(sceneCamera());

    MeshRegistry& meshes = h.Renderer().GetMeshRegistry();
    const GpuMesh* loaded = meshes.Get(registry.get<RenderableComponent>(tree).meshID);
    const bool twoSections = loaded != nullptr && loaded->sections.size() == 2 && loaded->sections[0].material.alphaCutoff > 0.0f &&
                             loaded->sections[1].material.alphaCutoff == 0.0f;
    CHECK_MSG(twoSections, "the model is two sections, the cut-out one first");

    std::vector<RenderSystem::ShadowCaster> draws;
    RenderSystem::GatherDepthPrepassDraws(registry, meshes, draws);
    CHECK_EQ(draws.size(), size_t{4});   // the plain quad, the two rigs, the trunk
    if (draws.size() != 4 || !twoSections) return;
    int rigs = 0, trunks = 0;
    for (const RenderSystem::ShadowCaster& draw : draws) {
        CHECK(draw.alphaCutoff == 0.0f);
        CHECK(!draw.materialSet);
        if (draw.meshID == registry.get<RenderableComponent>(tree).meshID) {
            ++trunks;
            CHECK_MSG(draw.firstIndex == loaded->sections[1].firstIndex && draw.indexCount == loaded->sections[1].indexCount,
                      "the trunk's run of indices, not the whole mesh and not the leaves'");
        }
        for (const entt::entity rig : skinned) {
            const auto& skin = registry.get<SkinnedMeshComponent>(rig);
            if (draw.skinPaletteBase == static_cast<uint32_t>(skin.paletteBase) && draw.skinJointCount == 3) ++rigs;
        }
    }
    CHECK_EQ(trunks, 1);
    CHECK_MSG(rigs == 2 && registry.get<SkinnedMeshComponent>(skinned[1]).paletteBase != registry.get<SkinnedMeshComponent>(skinned[0]).paletteBase,
              "each rig carries its own slice of the joint palette, and they differ");
    CHECK(registry.valid(plain));
    std::error_code ec;
    fs::remove(model, ec);
}

// The prepass draws what the scene pass draws: the level of detail's mesh (HK3), and a soil-blended ground whole (HK11), whose albedo slot holds a
// weight map and whose alpha cutoff does not cut, as the scene record and the shadow casters have it.
void testTheDepthPrepassDrawsTheLevelAndTheBlendedGroundTheSceneDraws(DeviceFixture& f) {
    const fs::path model = scratchFile("cut-then-solid-ground", ".gltf");
    std::ofstream(model, std::ios::binary) << kCutThenSolidGltf;

    FrameHarness h(f, kSize, kSize);
    entt::registry& registry = h.Registry();
    linearScene(registry);
    const entt::entity levelled = addQuad(registry, glm::vec2(-1.0f, 0.0f), glm::vec2(1.0f), flatColor(glm::vec3(1.0f)));
    const entt::entity box = registry.create();   // the level's mesh, hidden once it is uploaded
    registry.emplace<TransformComponent>(box);
    registry.emplace<MeshComponent>(box, "Cube", "", 0u, 0u);
    registry.emplace<MaterialComponent>(box, flatColor(glm::vec3(1.0f)));
    registry.emplace<RenderableComponent>(box);
    MaterialComponent cutting = flatColor(glm::vec3(1.0f));
    cutting.alphaCutoff = 0.5f;
    const entt::entity ground = addQuad(registry, glm::vec2(1.0f, 0.0f), glm::vec2(1.0f), cutting);
    addQuad(registry, glm::vec2(0.0f, 1.0f), glm::vec2(1.0f), cutting);   // the control: a cut-out surface, in no prepass
    const entt::entity tree = registry.create();   // two sections, blended or not: its sections are cut with the entity's cutoff
    registry.emplace<TransformComponent>(tree).position = glm::vec3(0.0f, -1.0f, 0.0f);
    registry.emplace<MeshComponent>(tree, "Custom", model.string(), 0u, 0u);
    registry.emplace<MaterialComponent>(tree, cutting);
    registry.emplace<RenderableComponent>(tree);

    h.Render(sceneCamera());

    MeshRegistry& meshes = h.Renderer().GetMeshRegistry();
    const uint32_t cube = registry.get<RenderableComponent>(box).meshID;
    const uint32_t quad = registry.get<RenderableComponent>(levelled).meshID;
    CHECK_MSG(cube != quad && meshes.Get(cube) != nullptr, "the level's mesh is another one");
    registry.get<RenderableComponent>(box).isVisible = false;
    LodStateComponent& state = registry.emplace<LodStateComponent>(levelled);
    state.levels = {{0.0f, cube, false}};
    state.level = 1;
    registry.get<RenderableComponent>(ground).soilBlended = true;   // what the sync sets when the shader samples the soils
    registry.get<RenderableComponent>(tree).soilBlended = true;

    std::vector<RenderSystem::ShadowCaster> draws;
    RenderSystem::GatherDepthPrepassDraws(registry, meshes, draws);
    CHECK_EQ(draws.size(), size_t{2});
    int levels = 0, grounds = 0;
    for (const RenderSystem::ShadowCaster& draw : draws) {
        if (draw.model[3].x < -0.5f) {
            ++levels;
            CHECK_MSG(draw.meshID == cube && meshes.Get(cube) != nullptr && draw.indexCount == meshes.Get(cube)->indexCount,
                      "the level's mesh, as the scene pass draws it, not the entity's own");
        }
        if (draw.model[3].x > 0.5f) ++grounds;
    }
    CHECK_EQ(levels, 1);
    CHECK_MSG(grounds == 1, "a soil-blended ground is solid whatever its cutoff says");
    std::error_code ec;
    fs::remove(model, ec);
}

// HP2: a view draws the renderables whose layers its camera's mask shares, in the gather of the draws, in the gather of the depth prepass and in the picture; what
// the mask left out is counted.
void testAViewGathersAndDrawsTheLayersOfItsMaskOnly(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize);
    entt::registry& registry = h.Registry();
    displayEncodedScene(registry, glm::vec3(0.0f));
    // Four quads in a row, 0.8 wide: on layer 1, layer 2, both, none. The picture spans x from -2 to 2.
    const auto quad = [&](float x, uint32_t layers) {
        const entt::entity entity = addQuad(registry, glm::vec2(x, 0.0f), glm::vec2(0.8f), flatColor(glm::vec3(1.0f)));
        registry.get<RenderableComponent>(entity).renderLayers = layers;
        return entity;
    };
    quad(-1.5f, 1u);
    const entt::entity two = quad(-0.5f, 2u);
    quad(0.5f, 3u);
    quad(1.5f, 0u);
    h.Render(sceneCamera());

    MeshRegistry& meshes = h.Renderer().GetMeshRegistry();
    const Frustum everything = Frustum::FromMatrix(sceneCamera().getProjectionMatrix() * sceneCamera().getViewMatrix());
    const auto gathered = [&](uint32_t mask, RenderSystem::Stats& stats) {
        std::vector<RenderSystem::OpaqueDraw> opaque;
        std::vector<RenderSystem::TransparentDraw> blended;
        RenderSystem::GatherDraws(registry, meshes, everything, glm::vec3(0.0f, 0.0f, 10.0f), stats, opaque, blended, mask);
        std::vector<float> xs;
        for (const RenderSystem::OpaqueDraw& draw : opaque) xs.push_back(draw.matrix[3].x);
        std::sort(xs.begin(), xs.end());
        return xs;
    };
    const auto expect = [&](uint32_t mask, const std::vector<float>& xs, uint32_t hidden, const char* what) {
        RenderSystem::Stats stats{};
        CHECK_MSG(gathered(mask, stats) == xs, std::string("the draws of ") + what);
        CHECK_MSG(stats.layerHidden == hidden, std::string("what the mask hid, ") + what + ": " + std::to_string(stats.layerHidden));
        CHECK_MSG(stats.drawn == static_cast<uint32_t>(xs.size()), std::string("drawn counts what the mask let through, ") + what);
    };
    expect(1u, {-1.5f, 0.5f}, 2, "layer 1");
    expect(2u, {-0.5f, 0.5f}, 2, "layer 2");
    expect(kAllRenderLayers, {-1.5f, -0.5f, 0.5f}, 1, "every layer (a renderable on none is drawn by no camera)");
    expect(4u, {}, 4, "a layer nobody is on");

    std::vector<RenderSystem::ShadowCaster> draws;
    RenderSystem::GatherDepthPrepassDraws(registry, meshes, draws, 2u);
    CHECK_EQ(draws.size(), size_t{2});
    RenderSystem::GatherDepthPrepassDraws(registry, meshes, draws);
    CHECK_EQ(draws.size(), size_t{3});

    // The picture: the quad on layer 2 is at x = -0.5, pixel 24 of 64.
    CameraComponent camera = sceneCamera();
    h.Render(camera);
    const Image8 all = h.Composited();
    CHECK(all.At(24, 32, 0) > 200);
    camera.renderLayerMask = 1u;
    h.Render(camera);
    const Image8 masked = h.Composited();
    CHECK_MSG(masked.At(24, 32, 0) < 40, "a camera that does not share the quad's layer does not draw it: " + std::to_string(masked.At(24, 32, 0)));
    CHECK_MSG(masked.At(8, 32, 0) > 200, "and draws the quads it shares one with");
    CHECK_EQ(h.Renderer().GetRenderStats().layerHidden, 2u);
    CHECK_EQ(h.Renderer().GetRenderStats().drawn, 2u);

    // CONTROL: the picture changed only because of the mask.
    registry.get<RenderableComponent>(two).renderLayers = 1u;
    h.Render(camera);
    CHECK(h.Composited().At(24, 32, 0) > 200);
}

// HP2: a view-model. The world camera draws layer 1 and the overlay draws layer 2 over it after a depth-only clear, so what it holds is never cut off by the
// world; with no clear, with no overlay, or with the world in the overlay's own mask, the wall hides it again. Two overlays draw in the order given.
void testAViewModelIsDrawnOverTheWorldAfterADepthClear(FrameHarness& h) {
    h.ResetScene();
    entt::registry& registry = h.Registry();
    displayEncodedScene(registry, glm::vec3(0.0f));
    // A red wall at z = 0 over the middle half of the picture (pixels 16 to 48), and behind it a green quad (24 to 40) on layer 2 and a blue one on layer 4.
    const auto quad = [&](float size, float z, const glm::vec3& color, uint32_t layers) {
        const entt::entity entity = addQuad(registry, glm::vec2(0.0f), glm::vec2(size), flatColor(color));
        registry.get<TransformComponent>(entity).position.z = z;
        registry.get<RenderableComponent>(entity).renderLayers = layers;
    };
    quad(2.0f, 0.0f, glm::vec3(1.0f, 0.0f, 0.0f), 1u);
    quad(1.0f, -2.0f, glm::vec3(0.0f, 1.0f, 0.0f), 2u);
    quad(0.5f, -4.0f, glm::vec3(0.0f, 0.0f, 1.0f), 4u);

    CameraComponent world = sceneCamera();
    world.renderLayerMask = 1u;
    CameraComponent held = sceneCamera();
    held.renderLayerMask = 2u;
    held.clearMode = CameraClearMode::DepthOnly;
    CameraComponent holdsBlue = held;
    holdsBlue.renderLayerMask = 4u;

    const auto is = [](const Image8& picture, uint32_t x, uint32_t y, int r, int g, int b) {
        return std::abs(int{picture.At(x, y, 0)} - r) < 24 && std::abs(int{picture.At(x, y, 1)} - g) < 24 &&
               std::abs(int{picture.At(x, y, 2)} - b) < 24;
    };
    const auto draw = [&](const std::vector<CameraComponent>& overlays) {
        h.Render(world, overlays, 3);   // past both frames in flight
        return h.Composited();
    };

    const Image8 over = draw({held});
    CHECK_MSG(is(over, 32, 32, 0, 255, 0), "the held quad is drawn over the wall in front of it");
    CHECK_MSG(is(over, 20, 20, 255, 0, 0), "and the wall is there around it");
    CHECK_EQ(h.Renderer().GetRenderStats().overlayViews, 1u);
    CHECK_EQ(h.Renderer().GetRenderStats().overlayDrawn, 1u);
    CHECK_EQ(h.Renderer().GetRenderStats().drawn, 2u);
    CHECK_MSG(h.Renderer().GetRenderStats().layerHidden == 4u, "the world camera hides two and the overlay hides two: " +
                                                                   std::to_string(h.Renderer().GetRenderStats().layerHidden));

    // CONTROLS: each way of not clearing the depth, or not drawing over, hides it.
    CameraComponent noClear = held;
    noClear.clearMode = CameraClearMode::None;
    CHECK_MSG(is(draw({noClear}), 32, 32, 255, 0, 0), "with no clear the wall hides it");
    CHECK_MSG(is(draw({}), 32, 32, 255, 0, 0), "with no overlay there is nothing over the wall");
    CameraComponent everything = held;
    everything.renderLayerMask = 1u | 2u;
    CHECK_MSG(is(draw({everything}), 32, 32, 255, 0, 0), "a view that draws the wall itself hides it behind the wall, clear or not");

    // Two overlays: each clears depth, so the last one drawn is on top; in the other order the other is.
    CHECK_MSG(is(draw({held, holdsBlue}), 32, 32, 0, 0, 255), "the second overlay is drawn over the first");
    CHECK_MSG(is(draw({holdsBlue, held}), 32, 32, 0, 255, 0), "and in the other order the other is on top");
    // Four is the most: a fifth is left out rather than overflowing anything.
    CHECK_EQ(h.Renderer().GetRenderStats().overlayViews, 2u);
    draw({held, held, held, held, holdsBlue});
    CHECK_EQ(h.Renderer().GetRenderStats().overlayViews, 4u);
    CHECK_MSG(is(h.Composited(), 32, 32, 0, 255, 0), "the fifth was not drawn");
}

// HP2: splitting a scene between the main view and a second view of the same lens changes no pixel: lights, the clustered lamp, shadows and the floor the overlay
// shares are the same in both. And an overlay of another lens lights what it draws as a main view of that lens would, which is its own cluster grid at work.
void testAnOverlayViewIsLitAndShadowedAsTheMainViewWouldBe(DeviceFixture& f) {
    if (f.device->UsesCompactSceneSet()) return;   // no lit surface
    FrameHarness h(f, kSize, kSize);
    entt::registry& registry = h.Registry();
    linearScene(registry);
    MaterialComponent matte;
    matte.albedoColor = glm::vec4(1.0f);
    matte.roughness = 1.0f;
    matte.metallic = 0.0f;
    const entt::entity floorQuad = addQuad(registry, glm::vec2(0.0f), glm::vec2(12.0f, 12.0f), matte);
    registry.get<RenderableComponent>(floorQuad).castsShadow = false;
    const entt::entity slab = addQuad(registry, glm::vec2(0.0f), glm::vec2(0.9f, 0.9f), matte);
    registry.get<MeshComponent>(slab).primitiveType = "Cube";
    registry.get<TransformComponent>(slab).position.z = 2.0f;
    registry.get<TransformComponent>(slab).scale.z = 0.01f;
    registry.get<RenderableComponent>(slab).renderLayers = 2u;

    const entt::entity sun = registry.create();
    registry.emplace<TransformComponent>(sun);
    LightComponent& sunlight = registry.emplace<LightComponent>(sun);
    sunlight.direction = glm::vec3(-0.53f, 0.0f, 1.0f);
    sunlight.intensity = 1.0f;
    sunlight.castsShadow = true;
    const entt::entity lamp = registry.create();
    registry.emplace<TransformComponent>(lamp).position = glm::vec3(-1.0f, 0.0f, 4.0f);
    LightComponent& point = registry.emplace<LightComponent>(lamp);
    point.type = static_cast<int>(LightType::Point);
    point.color = glm::vec3(1.0f);
    point.intensity = 40.0f;
    point.range = 30.0f;
    point.castsShadow = true;

    CameraComponent camera = sceneCamera();
    camera.orthoHeight = 8.0f;
    h.Render(camera, 3);
    const ImageF one = h.SceneHdr();
    CameraComponent ground = camera;
    ground.renderLayerMask = 1u;
    CameraComponent above = camera;
    above.renderLayerMask = 2u;
    above.clearMode = CameraClearMode::None;
    h.Render(ground, {above}, 3);
    const ImageDiff same = DiffImages(one, h.SceneHdr());
    CHECK_MSG(same.Identical(), "split between two views of one lens, the picture is the one view's: " + std::to_string(same.differing) +
                                    " pixels, at most " + std::to_string(same.maxDelta));
    CameraComponent wider = above;
    wider.orthoHeight = 9.0f;
    h.Render(ground, {wider}, 3);
    CHECK_MSG(!DiffImages(one, h.SceneHdr()).Identical(), "CONTROL: another lens in the overlay draws another picture");

    // Another lens: a perspective view-model over an orthographic world, lit by a small lamp beside it that the world's own view is too narrow to see at all, so the
    // main view's froxels list it nowhere: only the overlay's own froxels can light the object with it.
    registry.destroy(sun);
    registry.get<TransformComponent>(lamp).position = glm::vec3(1.4f, 1.4f, 2.6f);
    registry.get<LightComponent>(lamp).range = 0.8f;
    registry.get<LightComponent>(lamp).castsShadow = false;
    registry.get<TransformComponent>(slab).position = glm::vec3(0.0f, 0.0f, 2.0f);
    registry.get<TransformComponent>(slab).scale = glm::vec3(4.0f, 4.0f, 0.01f);
    CameraComponent narrow = ground;
    narrow.orthoHeight = 1.0f;
    CameraComponent lens = sceneCamera();
    lens.projection = CameraComponent::Projection::Perspective;
    lens.fov = 45.0f;
    lens.renderLayerMask = 2u;
    lens.clearMode = CameraClearMode::DepthOnly;
    h.Render(lens, 3);
    const ImageF alone = h.SceneHdr();
    h.Render(narrow, {lens}, 3);
    const ImageF overlaid = h.SceneHdr();
    CameraComponent otherLens = lens;
    otherLens.fov = 50.0f;
    h.Render(narrow, {otherLens}, 3);
    const ImageF other = h.SceneHdr();
    int covered = 0, wrong = 0, moved = 0, lit = 0;
    for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) {
            if (alone.At(x, y, 1) <= 0.0f) continue;   // the lens's own picture is black where its object is not
            ++covered;
            if (alone.At(x, y, 1) > 0.2f) ++lit;
            if (std::fabs(overlaid.At(x, y, 1) - alone.At(x, y, 1)) > 1e-3f) ++wrong;
            if (std::fabs(other.At(x, y, 1) - alone.At(x, y, 1)) > 1e-3f) ++moved;
        }
    }
    CHECK_MSG(covered > 200 && lit > 20, "the object is in the picture and the lamp is on part of it: " + std::to_string(covered) + ", " + std::to_string(lit));
    CHECK_MSG(wrong == 0, "drawn as an overlay it is lit as the lens's own main view lights it: " + std::to_string(wrong) + " pixels differ");
    CHECK_MSG(moved > 0, "CONTROL: another field of view differs: " + std::to_string(moved));
}

} // namespace

// A texture whose .meta says Nearest shows its texels whole on a surface, however large or squashed it is drawn: every pixel of a quad with a 2 x 2 checker is one
// of the four texel colours, never a mixture. (Anisotropy left on the sampler made lavapipe filter it bilinearly.) The control: with no .meta the same quad mixes.
// ---- HP3: render textures --------------------------------------------------------------------------------------------------------------------------

// A camera drawing into a picture: the suite's own lens, looking down -Z from `position`.
entt::entity addTargetCamera(entt::registry& registry, const glm::vec3& position, const std::string& name, uint32_t side = 64) {
    const entt::entity entity = registry.create();
    CameraComponent& camera = registry.emplace<CameraComponent>(entity, sceneCamera());
    camera.position = position;
    camera.targetTexture = name;
    camera.targetWidth = side;
    camera.targetHeight = side;
    return entity;
}

// A surface wearing a picture, unlit: what it shows is the texel.
MaterialComponent wearing(const std::string& path) {
    MaterialComponent material = flatColor(glm::vec3(1.0f));
    material.albedoTexturePath = path;
    return material;
}

void checkHdr(const ImageF& image, uint32_t x, uint32_t y, const glm::vec3& want, const std::string& what) {
    bool near = true;
    for (uint32_t c = 0; c < 3; ++c) near = near && std::fabs(image.At(x, y, c) - want[static_cast<int>(c)]) < 0.02f;
    CHECK_MSG(near, what + ": pixel (" + std::to_string(x) + ", " + std::to_string(y) + ") is (" + std::to_string(image.At(x, y, 0)) + ", " + std::to_string(image.At(x, y, 1)) +
                        ", " + std::to_string(image.At(x, y, 2)) + "), wanted (" + std::to_string(want.x) + ", " + std::to_string(want.y) + ", " + std::to_string(want.z) + ")");
}

const glm::vec3 kRed(1.0f, 0.0f, 0.0f), kGreen(0.0f, 1.0f, 0.0f), kBlue(0.0f, 0.0f, 1.0f), kNone(0.0f);

// The thing a camera at (100, 0, 10) looks at, far outside the main view: a square wider than its picture.
entt::entity addSubject(entt::registry& registry, const glm::vec3& color) {
    return addQuad(registry, glm::vec2(100.0f, 0.0f), glm::vec2(10.0f), flatColor(color));
}
const glm::vec3 kWatcher(100.0f, 0.0f, 10.0f);

void testAMonitorShowsWhatItsCameraSees(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize);
    entt::registry& registry = h.Registry();
    linearScene(registry);
    addSubject(registry, kRed);
    addQuad(registry, glm::vec2(0.0f), glm::vec2(2.0f), wearing("rt:t"));   // pixels 16 to 48

    h.Render(sceneCamera(), 2);
    checkHdr(h.SceneHdr(), 32, 32, kNone, "no camera names the picture: black, not a failed file's checkerboard");
    CHECK_EQ(h.Renderer().GetRenderStats().renderTextureViews, 0u);

    const entt::entity camera = addTargetCamera(registry, kWatcher, "t");
    h.Render(sceneCamera());
    checkHdr(h.SceneHdr(), 32, 32, kRed, "the monitor shows what the camera sees");
    checkHdr(h.SceneHdr(), 20, 44, kRed, "all over it");
    checkHdr(h.SceneHdr(), 4, 4, kNone, "and the rest of the main view is untouched");
    const RenderSystem::Stats& stats = h.Renderer().GetRenderStats();
    CHECK_EQ(stats.renderTextureViews, 1u);
    CHECK_EQ(stats.renderTextureSkipped, 0u);
    CHECK_EQ(stats.renderTextureDrawn, 1u);
    CHECK_EQ(stats.renderTexturePixels, 64u * 64u);
    TextureRegistry& textures = h.Renderer().GetTextureRegistry();
    const uint32_t id = textures.Acquire("rt:t", true, textures.GetCheckerTexture());
    uint32_t width = 0, height = 0;
    CHECK_MSG(textures.PixelSize(id, width, height) && width == 64 && height == 64, "the picture has the camera's size");
    // A game's own upload keys ("srgb:" or "data:" and a name of its own, used as written) do not collide with a picture's: "t" is another id, and a game that keyed its
    // own upload as a picture's path would be spelled keeps getting its upload.
    const std::array<uint8_t, 4> white = {255, 255, 255, 255};
    CHECK(textures.UploadRGBA("srgb:t", white.data(), 1, 1) != id);
    const uint32_t spelled = textures.UploadRGBA("srgb:rt:spelled", white.data(), 1, 1);
    CHECK(textures.Acquire("rt:spelled", true, textures.GetCheckerTexture()) == spelled);
    CHECK(textures.Acquire("rt:t", true, textures.GetCheckerTexture()) == id);

    // What the target's camera sees nothing of is the scene's background, as the main view's is.
    RenderSettings settings = registry.ctx().get<RenderSettings>();
    settings.backgroundColor[2] = 0.5f;
    registry.ctx().insert_or_assign<RenderSettings>(RenderSettings(settings));
    registry.get<CameraComponent>(camera).position = glm::vec3(300.0f, 0.0f, 10.0f);
    h.Render(sceneCamera());
    checkHdr(h.SceneHdr(), 32, 32, glm::vec3(0.0f, 0.0f, 0.5f), "cleared to the scene's colour");
    registry.get<CameraComponent>(camera).position = kWatcher;
    settings.backgroundColor[2] = 0.0f;
    registry.ctx().insert_or_assign<RenderSettings>(RenderSettings(settings));
    h.Render(sceneCamera());
    checkHdr(h.SceneHdr(), 32, 32, kRed, "and back");

    // CONTROL: a camera of another name draws nothing this monitor shows.
    registry.get<CameraComponent>(camera).targetTexture = "u";
    h.Render(sceneCamera());
    checkHdr(h.SceneHdr(), 32, 32, kNone, "another name is another picture");
    registry.get<CameraComponent>(camera).targetTexture = "rt:t";   // the prefix may be written
    h.Render(sceneCamera());
    checkHdr(h.SceneHdr(), 32, 32, kRed, "the name again, with its prefix");

    const uint64_t generation = textures.Generation();
    registry.destroy(camera);
    h.Render(sceneCamera());
    checkHdr(h.SceneHdr(), 32, 32, kNone, "with the camera gone the picture is black");
    CHECK_EQ(h.Renderer().GetRenderStats().renderTextureViews, 0u);
    CHECK_MSG(textures.Generation() != generation, "whoever cached a set of the old picture is told");
    addTargetCamera(registry, kWatcher, "t");
    h.Render(sceneCamera());
    checkHdr(h.SceneHdr(), 32, 32, kRed, "and a new camera makes it again");
}

// What the next pose pass judges a crowd by (HS14) holds every view the frame draws: a picture something shows is one, a picture nothing shows is not.
void testAShownPictureIsAViewForTheAnimationBudget(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize);
    entt::registry& registry = h.Registry();
    linearScene(registry);
    AnimationBudget::Get(registry).offscreenInterval = 0;
    addTargetCamera(registry, kWatcher, "t");
    h.Render(sceneCamera());
    const AnimationView* view = registry.ctx().find<AnimationView>();
    CHECK(view != nullptr);
    if (view == nullptr) return;
    CHECK_EQ(view->also.size(), 0u);
    addQuad(registry, glm::vec2(0.0f), glm::vec2(2.0f), wearing("rt:t"));
    h.Render(sceneCamera(), 2);
    view = registry.ctx().find<AnimationView>();
    CHECK(view != nullptr && view->also.size() == 1u && view->also[0].position == kWatcher);
}

void testATargetNothingShowsIsNotDrawn(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize);
    entt::registry& registry = h.Registry();
    linearScene(registry);
    addSubject(registry, kRed);
    const entt::entity camera = addTargetCamera(registry, kWatcher, "t");
    const auto drawn = [&](const CameraComponent& main, const char* what, uint32_t views) {
        h.Render(main);
        const RenderSystem::Stats& stats = h.Renderer().GetRenderStats();
        CHECK_MSG(stats.renderTextureViews == views && stats.renderTextureSkipped == 1u - views,
                  std::string(what) + ": drawn " + std::to_string(stats.renderTextureViews) + ", skipped " + std::to_string(stats.renderTextureSkipped));
    };
    drawn(sceneCamera(), "no surface names it", 0);

    const entt::entity monitor = addQuad(registry, glm::vec2(50.0f, 0.0f), glm::vec2(2.0f), wearing("rt:t"));
    drawn(sceneCamera(), "a surface outside the view names it", 0);
    registry.get<TransformComponent>(monitor).position.x = 0.0f;
    drawn(sceneCamera(), "CONTROL: in the view it is drawn", 1);
    registry.get<RenderableComponent>(monitor).isVisible = false;
    drawn(sceneCamera(), "a hidden surface", 0);
    registry.get<RenderableComponent>(monitor).isVisible = true;
    registry.get<RenderableComponent>(monitor).renderLayers = 2u;
    CameraComponent narrow = sceneCamera();
    narrow.renderLayerMask = 1u;
    drawn(narrow, "a surface on a layer the main view does not draw", 0);
    drawn(sceneCamera(), "which a view of every layer does", 1);
    registry.get<RenderableComponent>(monitor).renderLayers = 1u;
    // A view over the main one counts as much as the main one.
    CameraComponent above = sceneCamera();
    above.renderLayerMask = 4u;
    CameraComponent below = sceneCamera();
    below.renderLayerMask = 1u;
    registry.get<RenderableComponent>(monitor).renderLayers = 4u;
    h.Render(below, {above}, 1);
    CHECK_EQ(h.Renderer().GetRenderStats().renderTextureViews, 1u);

    registry.destroy(monitor);
    drawn(sceneCamera(), "destroyed", 0);
    const entt::entity smoke = registry.create();
    registry.emplace<TransformComponent>(smoke);
    registry.emplace<ParticleEmitterComponent>(smoke).texturePath = "rt:t";
    drawn(sceneCamera(), "a particle emitter wearing it", 1);
    Activation::SetActive(registry, smoke, false);
    drawn(sceneCamera(), "an inactive one does not", 0);
    Activation::SetActive(registry, smoke, true);
    registry.destroy(smoke);
    // The camera's own state: a switched-off camera draws nothing at all.
    addQuad(registry, glm::vec2(0.0f), glm::vec2(2.0f), wearing("rt:t"));
    drawn(sceneCamera(), "a surface again", 1);
    registry.get<CameraComponent>(camera).enabled = false;
    drawn(sceneCamera(), "a disabled camera", 0);
    checkHdr(h.SceneHdr(), 32, 32, kRed, "whose picture keeps what it had");
}

void testTheIntervalKeepsTheOldPicture(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize);
    entt::registry& registry = h.Registry();
    linearScene(registry);
    const entt::entity subject = addSubject(registry, kRed);
    addQuad(registry, glm::vec2(0.0f), glm::vec2(2.0f), wearing("rt:t"));
    const entt::entity camera = addTargetCamera(registry, kWatcher, "t");
    registry.get<CameraComponent>(camera).targetInterval = 3;

    const auto paint = [&](const glm::vec3& color) { registry.get<MaterialComponent>(subject).albedoColor = glm::vec4(color, 1.0f); };
    const auto step = [&](const glm::vec3& want, uint32_t views, const std::string& what) {
        h.Render(sceneCamera());
        checkHdr(h.SceneHdr(), 32, 32, want, what);
        CHECK_MSG(h.Renderer().GetRenderStats().renderTextureViews == views, what + ": views " + std::to_string(h.Renderer().GetRenderStats().renderTextureViews));
    };
    step(kRed, 1, "a new picture is drawn at once");
    paint(kGreen);
    step(kRed, 0, "one frame later, the old one");
    step(kRed, 0, "two frames later");
    step(kGreen, 1, "three frames later it is drawn again");

    // CONTROL: at an interval of one every frame draws.
    registry.get<CameraComponent>(camera).targetInterval = 1;
    paint(kBlue);
    step(kBlue, 1, "interval one");
    paint(kRed);
    step(kRed, 1, "and again");
}

void testATargetSeesNoTargetAndSurvivesAResize(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize);
    entt::registry& registry = h.Registry();
    linearScene(registry);
    addSubject(registry, kRed);
    // In front of the subject, inside the watcher's picture (16 pixels to a unit there too): a surface wearing the watcher's own picture, in the middle, and one
    // wearing another target's, to its right.
    const entt::entity itself = addQuadAt(registry, glm::vec3(100.0f, 0.0f, 1.0f), glm::vec2(1.0f), wearing("rt:t"));
    addQuadAt(registry, glm::vec3(101.25f, 0.0f, 1.0f), glm::vec2(1.0f), wearing("rt:u"));
    addQuad(registry, glm::vec2(200.0f, 0.0f), glm::vec2(10.0f), flatColor(kGreen));
    addQuad(registry, glm::vec2(0.0f), glm::vec2(2.0f), wearing("rt:t"));
    addQuad(registry, glm::vec2(0.0f, 1.5f), glm::vec2(0.5f), wearing("rt:u"));   // the main view shows the other one too, so it is drawn
    const entt::entity camera = addTargetCamera(registry, kWatcher, "t");
    addTargetCamera(registry, glm::vec3(200.0f, 0.0f, 10.0f), "u");

    h.Render(sceneCamera(), 3);   // several frames: a picture of itself would be seen a frame late
    ImageF picture = h.SceneHdr();
    checkHdr(picture, 32, 32, kNone, "the surface in the middle of the watcher's view shows black, not the watcher's own picture");
    checkHdr(picture, 42, 32, kNone, "and the one showing the other picture too: pictures do not see pictures");
    checkHdr(picture, 20, 32, kRed, "beside them the subject");
    checkHdr(picture, 32, 8, kGreen, "CONTROL: the other picture is drawn, and the main view shows it");
    CHECK_EQ(h.Renderer().GetRenderStats().renderTextureViews, 2u);

    registry.get<MaterialComponent>(itself).albedoTexturePath.clear();
    h.Render(sceneCamera());
    checkHdr(h.SceneHdr(), 32, 32, glm::vec3(1.0f), "CONTROL: the same surface without a picture is white");
    registry.get<MaterialComponent>(itself).albedoTexturePath = "rt:t";

    TextureRegistry& textures = h.Renderer().GetTextureRegistry();
    const uint64_t generation = textures.Generation();
    registry.get<CameraComponent>(camera).targetWidth = 128;
    registry.get<CameraComponent>(camera).targetHeight = 128;
    h.Render(sceneCamera(), 3);
    picture = h.SceneHdr();
    checkHdr(picture, 32, 32, kNone, "after a resize the picture is right: the surface showing itself");
    checkHdr(picture, 20, 32, kRed, "and the subject");
    CHECK_EQ(h.Renderer().GetRenderStats().renderTexturePixels, 128u * 128u + 64u * 64u);
    CHECK(textures.Generation() != generation);
    uint32_t width = 0, height = 0;
    CHECK(textures.PixelSize(textures.Acquire("rt:t", true, textures.GetCheckerTexture()), width, height) && width == 128 && height == 128);
}

// The composited picture: what a screen overlay quad and a HUD image show. A quad or a UI command drawing it is enough to have it drawn.
// A render texture is composited with the main view's look and not the screen's effects (BloomPass::ForRenderTexture), through the renderer: the
// operator, the grade and the player's colour-vision filter reach it, the vignette does not. A surface in the view that wears the picture samples
// its scene image, so there it is composited once, with the view around it.
void testAPictureIsCompositedWithoutTheScreensEffects(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize);
    entt::registry& registry = h.Registry();
    linearScene(registry);
    RenderSettings settings = registry.ctx().get<RenderSettings>();
    settings.bloomIntensity = 0.0f;
    settings.toneMap = RenderSettings::ToneMap::Aces;
    settings.vignette = 0.9f;
    settings.vignetteSoftness = 1.0f;
    settings.grade.gain = {1.0f, 0.5f, 1.0f};   // green halved, so that what is graded shows in green and not in red
    registry.ctx().insert_or_assign<RenderSettings>(RenderSettings(settings));
    AccessibilitySettings player;
    player.colourVision = ColourVision::Protanopia;
    registry.ctx().insert_or_assign<AccessibilitySettings>(AccessibilitySettings(player));
    addQuad(registry, glm::vec2(0.0f), glm::vec2(10.0f), flatColor(glm::vec3(0.6f)));   // the whole main view
    addSubject(registry, glm::vec3(0.3f));
    addTargetCamera(registry, kWatcher, "t");
    h.Render(sceneCamera(), 2);
    const Image8 main = h.Composited();
    CHECK_MSG(main.At(32, 32, 0) - main.At(1, 1, 0) > 30, "control: the main view is vignetted, its corner darker than its middle: " +
                                                              describePixel(main, 1, 1) + " against " + describePixel(main, 32, 32));

    ScreenOverlay::Quad quad;
    quad.texture = "rt:t";
    h.Overlay().Add(quad);   // the whole view shows the picture, in this frame only
    h.Render(sceneCamera());
    CHECK_EQ(h.Renderer().GetRenderStats().renderTextureViews, 1u);
    const Image8 shown = h.Composited();

    // What the composite makes of a flat linear colour here: ACES, the 2.2 power, the grade, then the player's filter.
    const auto look = [](float linear, bool filtered) {
        const float display = std::pow(CompositeMath::ToneAces(glm::vec3(linear)).r, 1.0f / 2.2f);
        const CompositeMath::Grade grade{glm::vec3(0.0f), glm::vec3(1.0f), glm::vec3(1.0f, 0.5f, 1.0f), 1.0f};
        const glm::vec3 graded = CompositeMath::ApplyGrade(glm::vec3(display), grade);
        return filtered ? CompositeMath::ApplyColourMatrix(graded, Accessibility::ColourFilterMatrix(ColourVision::Protanopia, true)) : graded;
    };
    const auto reads = [](const Image8& image, uint32_t x, uint32_t y, const glm::vec3& want) {
        bool near = true;
        for (uint32_t c = 0; c < 3; ++c) near = near && std::abs(static_cast<int>(image.At(x, y, c)) - static_cast<int>(CompositeMath::ToUnorm8(want[static_cast<int>(c)]))) <= 2;
        return near;
    };
    const auto wanted = [](const glm::vec3& want) {
        return ", wanted (" + std::to_string(CompositeMath::ToUnorm8(want.r)) + "," + std::to_string(CompositeMath::ToUnorm8(want.g)) + "," +
               std::to_string(CompositeMath::ToUnorm8(want.b)) + ")";
    };
    CHECK_MSG(std::abs(static_cast<int>(CompositeMath::ToUnorm8(look(0.3f, true).g)) - static_cast<int>(CompositeMath::ToUnorm8(look(0.3f, false).g))) > 4,
              "control: the filter moves the picture's green by more than the tolerance");
    CHECK_MSG(reads(main, 32, 32, look(0.6f, true)), "the main view is graded and filtered: " + describePixel(main, 32, 32) + wanted(look(0.6f, true)));
    CHECK_MSG(reads(shown, 32, 32, look(0.3f, true)),
              "and so is the picture an overlay quad shows, which nothing filters after the view: " + describePixel(shown, 32, 32) + wanted(look(0.3f, true)));
    CHECK_MSG(std::abs(shown.At(1, 1, 0) - shown.At(32, 32, 0)) <= 1,
              "and its corner is not vignetted: " + describePixel(shown, 1, 1) + " against " + describePixel(shown, 32, 32));

    // A surface in the main view wearing the picture samples its scene image, so it is graded and filtered once, as the view around it is.
    const entt::entity monitor = addQuad(registry, glm::vec2(0.0f), glm::vec2(1.0f), wearing("rt:t"));
    registry.get<TransformComponent>(monitor).position.z = 1.0f;
    h.Render(sceneCamera(), 2);
    const Image8 worn = h.Composited();
    CHECK_MSG(reads(worn, 32, 32, look(0.3f, true)), "a surface wearing the picture is composited once: " + describePixel(worn, 32, 32) + wanted(look(0.3f, true)));
}

void testAPictureReachesTheOverlayAndTheHud(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1, true, 64, true);   // the window can be read back, for the HUD's picture
    entt::registry& registry = h.Registry();
    linearScene(registry);
    addSubject(registry, glm::vec3(1.0f, 0.25f, 0.0f));
    CameraComponent eye = sceneCamera();
    eye.position = kWatcher;
    h.Render(eye);   // the reference: the main view looking straight at the subject
    const Image8 direct = h.Composited();
    const std::array<int, 3> want = {direct.At(32, 32, 0), direct.At(32, 32, 1), direct.At(32, 32, 2)};
    CHECK_MSG(want[0] > 100 && want[1] > 20 && want[2] < 10, "the reference is an orange picture");
    addTargetCamera(registry, kWatcher, "t");

    const auto views = [&h] { return h.Renderer().GetRenderStats().renderTextureViews; };
    const auto showsWanted = [&](const Image8& image, const std::string& what) {
        bool near = true;
        for (uint32_t c = 0; c < 3; ++c) near = near && std::abs(static_cast<int>(image.At(32, 32, c)) - want[c]) <= 2;
        CHECK_MSG(near, what + ": " + describePixel(image, 32, 32) + ", wanted (" + std::to_string(want[0]) + "," + std::to_string(want[1]) + "," + std::to_string(want[2]) + ")");
    };

    h.Render(sceneCamera());
    CHECK_EQ(views(), 0u);   // nothing shows it yet
    ScreenOverlay::Quad quad;
    quad.texture = "rt:t";
    h.Overlay().Add(quad);
    h.Render(sceneCamera());
    CHECK_EQ(views(), 1u);
    showsWanted(h.Composited(), "an overlay quad shows the composited picture");
    h.Overlay().Add(quad);
    ScreenOverlay::Quad other;
    other.texture = "rt:u";
    h.Overlay().Add(other);   // drawn over: no camera, so black
    h.Render(sceneCamera());
    const Image8 covered = h.Composited();
    CHECK_MSG(covered.At(32, 32, 0) == 0 && covered.At(32, 32, 1) == 0 && covered.At(32, 32, 2) == 0, "a picture with no camera is black on the overlay: " + describePixel(covered, 32, 32));

    // The HUD's path: by name through the UI image store, and a command drawing it.
    UIImageStore& images = h.Renderer().GetUIImageStore();
    const UIImageResolver resolve = images.Resolver();
    const UIImageInfo info = resolve("rt:t");
    CHECK_MSG(info.texture != 0 && info.size.x == 64.0f && info.size.y == 64.0f, "the HUD resolves the picture, at its size");
    CHECK_MSG(resolve("rt:nobody").texture == 0, "a picture with no camera is nothing to the HUD");
    h.Render(sceneCamera());
    CHECK_EQ(views(), 0u);   // resolved is not drawn
    if (!h.Renderer().CanCaptureSwapchain()) {
        ::test::notChecked("a render texture on the HUD read back from the screen: this surface's swapchain cannot be read back");
        return;
    }

    const UIPicture shown = drawUIImages(f, h, {UIDraw{info.texture, 0.0f, 0.0f, 64.0f, 64.0f}});
    CHECK_EQ(views(), 1u);
    bool near = true;
    for (int c = 0; c < 3; ++c) near = near && std::abs(shown.at(32, 32)[static_cast<std::size_t>(c)] - want[static_cast<std::size_t>(c)]) <= 2;
    CHECK_MSG(near, "a UI command drawing the picture shows it: (" + std::to_string(shown.at(32, 32)[0]) + "," + std::to_string(shown.at(32, 32)[1]) + "," +
                        std::to_string(shown.at(32, 32)[2]) + ")");

    // The camera goes: the HUD has nothing, and nothing is left of the entry.
    for (const entt::entity camera : std::vector<entt::entity>(registry.view<CameraComponent>().begin(), registry.view<CameraComponent>().end())) registry.destroy(camera);
    h.Render(sceneCamera());
    CHECK(resolve("rt:t").texture == 0);
}

// Which way up: a red square above the middle of what the target's camera sees is above the middle of the screen that shows it, and of an overlay quad over the whole view.
void testAPictureIsUpright(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize);
    entt::registry& registry = h.Registry();
    linearScene(registry);
    addQuad(registry, glm::vec2(100.0f, 1.0f), glm::vec2(1.0f), flatColor(kRed));   // the target's camera sees y from -2 to 2
    addQuad(registry, glm::vec2(0.0f), glm::vec2(2.0f), wearing("rt:t"));   // pixels 16 to 48
    addTargetCamera(registry, kWatcher, "t");
    h.Render(sceneCamera());
    checkHdr(h.SceneHdr(), 32, 24, kRed, "on a surface: the square is in the upper half");
    checkHdr(h.SceneHdr(), 32, 40, kNone, "on a surface: and not in the lower one");

    ScreenOverlay::Quad quad;
    quad.texture = "rt:t";
    h.Overlay().Add(quad);   // the whole view
    h.Render(sceneCamera());
    const Image8 shown = h.Composited();
    CHECK_MSG(shown.At(32, 16, 0) > 100, "on the overlay: the square is in the upper half: " + describePixel(shown, 32, 16));
    CHECK_MSG(shown.At(32, 48, 0) < 10, "on the overlay: and not in the lower one: " + describePixel(shown, 32, 48));
}

void testAScopeFollowsTheMainView(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize);
    entt::registry& registry = h.Registry();
    linearScene(registry);
    addQuad(registry, glm::vec2(0.0f), glm::vec2(0.5f), flatColor(kRed));       // the middle of the main view
    addQuad(registry, glm::vec2(1.25f, 0.0f), glm::vec2(1.0f), wearing("rt:s"));   // to its right: pixels 44 to 60
    const entt::entity camera = addTargetCamera(registry, glm::vec3(100.0f, 0.0f, 10.0f), "s");
    registry.get<CameraComponent>(camera).orthoHeight = 0.5f;   // a zoom: the red square fills it
    registry.get<CameraComponent>(camera).targetFollowsMain = true;
    h.Render(sceneCamera(), 2);
    checkHdr(h.SceneHdr(), 46, 26, kRed, "the scope shows the middle of the view, magnified");
    checkHdr(h.SceneHdr(), 58, 38, kRed, "all of it");
    registry.get<CameraComponent>(camera).targetFollowsMain = false;
    h.Render(sceneCamera(), 2);
    checkHdr(h.SceneHdr(), 46, 26, kNone, "CONTROL: not following, it looks from where the camera component is, at nothing");
}

// A cut-out surface wearing a picture and casting a shadow is sampled by the shadow passes, which are recorded BEFORE the pictures. A new picture, and one a resize has
// just made, has to be in a layout a sampler may read by then (the validation tree's layers say so, and the closing check counts them); and the picture's holes can
// change with what it shows, so a shadow pass that cuts against it is not served from the cache in a frame after it was drawn.
void testACutOutSurfaceWearingAPictureCastsAShadow(DeviceFixture& f) {
    FrameHarness h(f, kSize, kSize);
    entt::registry& registry = h.Registry();
    linearScene(registry);
    addSubject(registry, kRed);
    MaterialComponent cut = wearing("rt:t");
    cut.alphaCutoff = 0.5f;
    const entt::entity monitor = addQuad(registry, glm::vec2(0.0f), glm::vec2(2.0f), cut);
    registry.get<RenderableComponent>(monitor).castsShadow = true;
    const entt::entity sun = registry.create();
    registry.emplace<TransformComponent>(sun);
    LightComponent& light = registry.emplace<LightComponent>(sun);
    light.direction = glm::vec3(0.3f, 0.3f, 1.0f);
    light.castsShadow = true;
    const entt::entity camera = addTargetCamera(registry, kWatcher, "t");

    const uint32_t before = VulkanContext::ValidationErrorCount();
    h.Render(sceneCamera(), 3);
    registry.get<CameraComponent>(camera).targetWidth = 128;
    registry.get<CameraComponent>(camera).targetHeight = 128;
    h.Render(sceneCamera(), 3);
    CHECK_EQ(VulkanContext::ValidationErrorCount(), before);
    CHECK_EQ(h.Renderer().GetRenderStats().renderTextureViews, 1u);
    const uint32_t passes = h.Renderer().GetRenderStats().shadowPasses;
    const uint32_t redrawn = h.Renderer().GetRenderStats().shadowPassesSkipped;
    CHECK_MSG(redrawn < passes, "a pass that cuts against a redrawn picture is recorded again: " + std::to_string(redrawn) + " of " + std::to_string(passes) + " skipped");

    // The picture not drawn (its camera off) is the picture as it was, and the passes are served from the cache again.
    registry.get<CameraComponent>(camera).enabled = false;
    h.Render(sceneCamera(), 3);
    CHECK_EQ(h.Renderer().GetRenderStats().renderTextureViews, 0u);
    CHECK_EQ(h.Renderer().GetRenderStats().shadowPassesSkipped, passes);

    // CONTROL: a surface that cuts nothing reads no picture, so a redrawn one changes no pass.
    registry.get<CameraComponent>(camera).enabled = true;
    registry.get<MaterialComponent>(monitor).alphaCutoff = 0.0f;
    h.Render(sceneCamera(), 3);
    CHECK_EQ(h.Renderer().GetRenderStats().renderTextureViews, 1u);
    CHECK_EQ(h.Renderer().GetRenderStats().shadowPassesSkipped, passes);
}

void testANearestTextureShowsItsTexelsWholeOnASurface(FrameHarness& h) {
    // Red and green on the top row, blue and white below: 0 and 255 only, so the sRGB round trip changes none of them.
    const std::vector<uint8_t> checker = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    const fs::path crisp = writeTexels("nearest4", 2, 2, checker);
    const fs::path smooth = writeTexels("smooth4", 2, 2, checker);
    {
        std::ofstream meta(crisp.string() + ".meta", std::ios::binary);
        meta << "{\n  \"Guid\": \"6b2c3d4e5f60718293a4b5c6d7e8f9a0\",\n  \"Hash\": \"0\",\n  \"Filter\": \"nearest\"\n}\n";
    }
    const glm::vec3 background(0.1f);

    struct Shape {
        const char* name;
        glm::vec2 size;     // world units: 16 pixels each
        float tilt;         // about the x axis, radians
    };
    // 24 pixels a texel; then squashed to 3 pixels a texel one way (an anisotropic footprint); then leaning back.
    const Shape shapes[] = {{"square", {3.0f, 3.0f}, 0.0f}, {"squashed", {3.0f, 0.375f}, 0.0f}, {"leaning", {3.0f, 3.0f}, 1.2f}};
    for (const Shape& shape : shapes) {
        for (const bool nearest : {true, false}) {
            h.ResetScene();
            displayEncodedScene(h.Registry(), background);
            MaterialComponent material;
            material.unlit = true;
            material.clampToEdge = true;
            material.albedoTexturePath = (nearest ? crisp : smooth).generic_string();
            const entt::entity quad = addQuad(h.Registry(), glm::vec2(0.0f), shape.size, material);
            h.Registry().get<TransformComponent>(quad).rotation.x = shape.tilt;
            h.Render(sceneCamera());
            const Image8 picture = h.Composited();
            uint32_t covered = 0, mixed = 0;
            std::string first;
            for (uint32_t y = 0; y < kSize; ++y) {
                for (uint32_t x = 0; x < kSize; ++x) {
                    const uint8_t r = picture.At(x, y, 0), g = picture.At(x, y, 1), b = picture.At(x, y, 2);
                    // The background is a grey near 26; every pixel of the quad has a channel at 255 or is a mixture.
                    if (std::abs(static_cast<int>(r) - 26) <= 1 && std::abs(static_cast<int>(g) - 26) <= 1 && std::abs(static_cast<int>(b) - 26) <= 1) continue;
                    ++covered;
                    const bool texel = (r == 255 && g == 0 && b == 0) || (r == 0 && g == 255 && b == 0) || (r == 0 && g == 0 && b == 255) ||
                                       (r == 255 && g == 255 && b == 255);
                    if (!texel && mixed++ == 0) first = "(" + std::to_string(x) + "," + std::to_string(y) + ") is " + describePixel(picture, x, y);
                }
            }
            const std::string what = std::string(shape.name) + (nearest ? ", Nearest" : ", linear") + ": " + std::to_string(mixed) + " of " +
                                     std::to_string(covered) + " pixels are not a texel's colour" + (first.empty() ? "" : ", first " + first);
            CHECK_MSG(covered >= 200, what);
            if (nearest) CHECK_MSG(mixed == 0, what);
            else CHECK_MSG(mixed > covered / 4, what);
            std::printf("  %s\n", what.c_str());
        }
    }
    std::error_code ec;
    for (const fs::path& path : {crisp, smooth}) {
        fs::remove(path, ec);
        fs::remove(path.string() + ".meta", ec);
    }
}

int main() {
    const std::unique_ptr<DeviceFixture> fixture = StartDeviceSuite("test_gpupass");
    DeviceFixture& f = *fixture;

    guarded("the image diff", [] { testTheImageDiffCanSeeADifference(); });
    guarded("the image diff and NaN", [] { testTheImageDiffSeesNotANumberAndInfinity(); });
    guarded("half floats", [] { testHalfFloatsDecodeExactly(); });
    guarded("R8", [&] { testAnR8ImageReadsBackWhatWasCleared(f); });
    guarded("depth", [&] { testDepthReadsBackTheAnalyticDepth(f); });
    guarded("depth sampler anisotropy", [&] { testADepthSamplerTakesNoAnisotropy(f); });
    guarded("readrgba", [&] { testReadRgbaLeavesAlphaAndWritePngForcesIt(f); });
    guarded("the cache file", [&] { testTheHarnessLeavesNoPipelineCacheFileBehind(f); });
    guarded("cursor behind the back", [&] { testACursorModeChangedBehindTheEnginesBackIsFoundAndPutBack(f); });

    // One renderer for the pictures that need only one sample, built once: about twenty-five pipelines are
    // compiled from SPIR-V when it is, seconds on a software device. It goes out of scope before the next is
    // built, which is itself checked - a second renderer after the first is torn down, in one process, with ImGui's
    // global context made and destroyed in between.
    guarded("pictures at 1x", [&] {
        {
            FrameHarness h(f, kSize, kSize, vk::SampleCountFlagBits::e1);
            guarded("reset", [&] { testResetSceneRestoresTheContextTheRendererReads(h); });
            guarded("ui image by path", [&] { testAnImageByPathIsReadOnceAndForgottenOnInvalidate(f, h); });
            guarded("ui image mips by path", [&] { testAPathImageHasMipsOnlyWhenItsMetaStatesThem(f, h); });
            guarded("orientation", [&] { testTheScenePictureIsTheRightWayUp(h); });
            guarded("overlay", [&] { testTheScreenOverlayBlendsInDisplayValues(h); });
            guarded("shape overlay", [&] { testAnOverlayLineShowsThroughGeometryAndADepthTestedLineDoesNot(h); });
            guarded("view model", [&] { testAViewModelIsDrawnOverTheWorldAfterADepthClear(h); });
            guarded("biased pipelines", [&] { testABiasedPipelineIsBuiltOnlyWhenADrawAsksForIt(h); });
            guarded("textured particle", [&] { testATexturedParticleIsAQuadFacingTheCamera(h); });
            guarded("beam", [&] { testABeamIsAQuadFromItsTailToItsHead(f, h); });
            guarded("effect light", [&] { testAnEffectsLightLightsTheScene(f, h); });
            guarded("decals", [&] { testDecalsAreDrawnOnTheirSurfaces(f, h); });
            guarded("decals and layers", [&] { testADecalIsOnTheLayersOfWhatItLiesOn(h); });
            guarded("nearest texels", [&] { testANearestTextureShowsItsTexelsWholeOnASurface(h); });
            guarded("particle atlas", [&] { testAParticleAtlasPlaysOverItsLife(h); });
            guarded("particle blend", [&] { testABlendedParticleMeetsTheBackgroundAsItsModeSays(h); });
            guarded("emissive map", [&] { testAnEmissiveMapGlowsWhereItsTextureSays(f, h); });
            guarded("soil blend", [&] { testASoilBlendIsTheWeightsTimesTheSoils(h); });
            guarded("surface shaders", [&] { testAMaterialNamingItsOwnShaderIsDrawnWithItAndABrokenOneIsNot(f, h); });
            guarded("surface samples", [&] { testTheSampleSurfaceShadersAgreeWithTheirTwins(f, h); });
            // After the surface shaders, whose test counts the pipelines built for them: this one builds its own.
            guarded("ground bias", [&] { testTheGroundBiasRemovesATieAtAnyDistance(f, h); });
            guarded("light2d", [&] { testTheLight2dShaderAgreesWithItsCpuTwin(h); });
            guarded("shadow strips", [&] { testLight2dShadowStripsAgreeWithShadowKeep(h); });
            guarded("sun shadow reach", [&] { testTheSunsShadowReachesAsFarAsTheSceneSays(f, h); });
            guarded("mist layer uniforms", [&] { testTheMistLayerIsHandedToTheSceneBlock(f, h); });
            guarded("height fog", [&] { testTheDrawnMistIsTheTwins(f, h); });
            guarded("png", [&] { testWritePngAndReadRgbaAgree(h, f); });
            guarded("gpu timers", [&] { testGpuTimersAreOffUntilAskedAndReadTwoFramesLate(h); });
            guarded("debug labels", [&] { testDebugLabelsChangeNoPixelAndNeedTheExtension(f, h); });
            guarded("label nesting", [&] { testEveryLabelRegionOfAFrameIsClosedAndNamed(f, h); });
            guarded("not drawn", [&] { testAFrameThatIsNotDrawnDropsTheShapesEmittedForIt(f, h); });
            guarded("present mode", [&] { testAPresentRequestRebuildsTheSwapchainOnceAndTheShapePipelinesSurviveIt(h); });
            guarded("cursor shape", [&] { testTheEngineOwnedShapeStopsImGuiWritingTheCursorMode(f, h); });
            guarded("highlight on a sprite", [&] { testAHighlightOnASpriteStopsAtWhite(h); });
        }
        guarded("ui image on the pass", [&] { testAPathImageIsSampledAsItsMetaAsksOnTheRealPass(f); });
        guarded("ui image update", [&] { testAUIImageUpdateWaitsOnNothingAndReachesTheScreen(f); });
        guarded("ui image held", [&] { testAnUpdateIsHeldUntilAFrameRecordsItAndDroppedWithItsImage(f); });
        guarded("ui image budget", [&] { testUploadsPastTheFramesBudgetWaitForTheNextFrame(f); });
        guarded("ui image mips", [&] { testAHudImageWithMipsIsDrawnSmallThroughTheChain(f); });
        guarded("object names", [&] { testTheImagesAndBuffersHaveNamesForACapture(f); });
        guarded("hdr 1x", [&] { testAnHdrValueAboveWhiteReachesTheSceneTarget(f, vk::SampleCountFlagBits::e1); });
        guarded("hdr 4x", [&] { testAnHdrValueAboveWhiteReachesTheSceneTarget(f, vk::SampleCountFlagBits::e4); });
        guarded("composite against its twin", [&] { testTheCompositeAgreesWithItsCpuTwin(f); });
        guarded("bloom against its twin", [&] { testTheBloomChainAddsWhatTheTwinSays(f); });
        guarded("resolve before the tone map", [&] { testAHalfCoveredEdgeIsResolvedBeforeTheToneMap(f); });
        guarded("passes of the plan", [&] { testTheChainRecordsThePassesOfItsPlan(f); });
        guarded("finishing against its twin", [&] { testTheFinishingCompositeAgreesWithItsCpuTwin(f); });
        guarded("finishing with nothing to add", [&] { testTheFinishingCompositeWithNothingToAddIsThePlainOne(f); });
        guarded("grade against its twin", [&] { testTheGradeAgreesWithItsCpuTwin(f); });
        guarded("colour vision against its twin", [&] { testTheColourVisionFilterAgreesWithItsCpuTwin(f); });
        guarded("finishing dither", [&] { testDitheringSpreadsAShallowSlope(f); });
        guarded("finishing and render textures", [&] { testAPictureIsCompositedWithoutTheScreensEffects(f); });
        guarded("fxaa on a known edge", [&] { testFxaaSmoothsAnEdgeAndLeavesFlatPixels(f); });
        guarded("fxaa against its twin", [&] { testFxaaAgreesWithItsCpuTwin(f); });
        guarded("fxaa on a long step", [&] { testFxaaRampsAStepAsTheLineCrossesIt(f); });
        guarded("fxaa on a rendered frame", [&] { testFxaaOnARenderedFrame(f); });
        guarded("a render texture's chain", [&] { testARenderTexturesChainMakesNoFxaaImage(f); });
        guarded("point shadow sizes", [&] { testAPointLampsShadowIsWhereTheGeometrySaysAtEveryCubeSize(f); });
        guarded("shadow resize", [&] { testTheShadowMapsAreReplacedAtRunTime(f); });
        guarded("shadow lamp budget", [&] { testTheLampBudgetDecidesWhoCasts(f); });
        guarded("shadow lamp memory", [&] { testTheLampShadowMapsAreMadeForTheBudget(f); });
        guarded("four spot shadows", [&] { testFourLampsCastTheirOwnShadows(f, LightType::Spot); });
        guarded("four point shadows", [&] { testFourLampsCastTheirOwnShadows(f, LightType::Point); });
        guarded("depth prepass gather", [&] { testTheDepthPrepassGathersTheOpaqueSurfacesOnly(f); });
        guarded("depth prepass geometry", [&] { testTheDepthPrepassDrawsTheLevelAndTheBlendedGroundTheSceneDraws(f); });
        guarded("depth prepass", [&] { testTheDepthPrepassRunsOnlyWhenAskedAndChangesNoPicture(f); });
        guarded("view layers", [&] { testAViewGathersAndDrawsTheLayersOfItsMaskOnly(f); });
        guarded("overlay view lighting", [&] { testAnOverlayViewIsLitAndShadowedAsTheMainViewWouldBe(f); });
        guarded("render texture", [&] { testAMonitorShowsWhatItsCameraSees(f); });
        guarded("render texture skip", [&] { testATargetNothingShowsIsNotDrawn(f); });
        guarded("render texture as a view", [&] { testAShownPictureIsAViewForTheAnimationBudget(f); });
        guarded("render texture interval", [&] { testTheIntervalKeepsTheOldPicture(f); });
        guarded("render texture feedback and resize", [&] { testATargetSeesNoTargetAndSurvivesAResize(f); });
        guarded("render texture scope", [&] { testAScopeFollowsTheMainView(f); });
        guarded("render texture cut-out shadow", [&] { testACutOutSurfaceWearingAPictureCastsAShadow(f); });
        guarded("render texture upright", [&] { testAPictureIsUpright(f); });
        guarded("render texture overlay and HUD", [&] { testAPictureReachesTheOverlayAndTheHud(f); });
    });

    CheckValidationSilent();
    return ::test::summary("test_gpupass", 300);
}

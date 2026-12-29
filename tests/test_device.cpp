// The engine against a real Vulkan device.
//
// Everything in this suite runs on whatever device the machine has - a GPU, or
// Mesa's lavapipe in software - and is SKIPPED (exit code 77, which ctest lists as
// Skipped) where there is none. See DeviceFixture.hpp.
//
// What is checked is the engine's own behaviour, not a driver's: the code in the
// renderer that talks to the device had no test at all, and the hardening pass and
// the review after it fixed a use-after-free, a texture registry that handed its
// own fallback image to a caller, and a slot leak - all "from reading the code",
// with nothing able to run them.

#include "TestHarness.hpp"
#include "DeviceFixture.hpp"
#include "FrameHarness.hpp"
#include "GpuHarness.hpp"
#include "HeightmapTestFiles.hpp"

#include "core/Activation.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/AssetPrefetch.hpp"
#include "core/Components.hpp"
#include "core/EnvironmentBake.hpp"
#include "core/EnvironmentCache.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/Lod.hpp"
#include "core/Log.hpp"
#include "core/MeshData.hpp"
#include "core/ModelLoader.hpp"
#include "core/HeightmapImage.hpp"
#include "core/HeightmapTerrainSystem.hpp"
#include "core/NineSliceSystem.hpp"
#include "core/JobSystem.hpp"
#include "core/Profiler.hpp"
#include "core/RenderSystem.hpp"
#include "core/ResourceLedger.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneSerializer.hpp"
#include "core/TransformSystem.hpp"
#include "renderer/BloomPass.hpp"
#include "renderer/DebugLabels.hpp"
#include "renderer/MeshRegistry.hpp"
#include "renderer/PipelineCache.hpp"
#include "renderer/TextureRegistry.hpp"
#include "renderer/VulkanBuffer.hpp"
#include "renderer/VulkanImage.hpp"
#include "renderer/VulkanPipeline.hpp"
#include "renderer/SceneLimits.hpp"

#include <bit>
#include <glm/gtc/matrix_transform.hpp>

#include <stb_image_write.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

using namespace Supersonic;
using Supersonic::test::DeviceFixture;
using Supersonic::test::ReadImage;
namespace fs = std::filesystem;

namespace {

// Every file the suite writes is under a folder of this process's own, which main removes when it is done. The names were fixed once, so two copies of the suite run side by side (the
// release and the sanitizer trees) removed one another's files between writing and reading them.
const fs::path& scratchRoot() {
#if defined(_WIN32)
    static const fs::path root = fs::temp_directory_path() / ("supersonic_test_device_" + std::to_string(_getpid()));
#else
    static const fs::path root = fs::temp_directory_path() / ("supersonic_test_device_" + std::to_string(getpid()));
#endif
    return root;
}

// The layout the material descriptor sets use: kMaterialBindingCount combined image
// samplers, read in the fragment stage. Built here rather than taken from
// VulkanPipeline, which would need a render pass and shaders to exist.
vk::DescriptorSetLayout makeMaterialLayout(vk::Device device) {
    std::array<vk::DescriptorSetLayoutBinding, VulkanPipeline::kMaterialBindingCount> bindings{};
    for (uint32_t i = 0; i < bindings.size(); ++i) {
        bindings[i].binding = i;
        bindings[i].descriptorType = vk::DescriptorType::eCombinedImageSampler;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = vk::ShaderStageFlagBits::eFragment;
    }
    vk::DescriptorSetLayoutCreateInfo info{};
    info.bindingCount = static_cast<uint32_t>(bindings.size());
    info.pBindings = bindings.data();
    return device.createDescriptorSetLayout(info);
}

// Reads one mip level of an RGBA8 image that is in ShaderReadOnlyOptimal back to the host: GpuHarness.hpp's
// reader, which this suite's own private copy became (and which leaves the image in the layout it found it in).
std::vector<uint8_t> readBack(DeviceFixture& f, vk::Image image, uint32_t width, uint32_t height,
                              uint32_t level) {
    return ReadImage(f, image, vk::Format::eR8G8B8A8Unorm, width, height, vk::ImageLayout::eShaderReadOnlyOptimal,
                     vk::ImageAspectFlagBits::eColor, level);
}

} // namespace

static void testAnUploadedImageReadsBackWhatWasUploaded(DeviceFixture& f) {
    // The upload path every texture takes: staging buffer, a layout transition, a
    // copy, a transition to shader-read. Four by four, every texel a different
    // value, UNORM so no transfer function touches the bytes - what comes back is
    // what went in, on any device.
    constexpr uint32_t kSize = 4;
    std::vector<uint8_t> pixels(kSize * kSize * 4);
    for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = static_cast<uint8_t>(i * 7 + 3);

    VulkanBuffer staging(f.device->GetAllocator(), pixels.size(),
                         vk::BufferUsageFlagBits::eTransferSrc, VMA_MEMORY_USAGE_CPU_ONLY);
    staging.UploadData(pixels.data(), pixels.size());

    VulkanImage image(*f.device, kSize, kSize, vk::Format::eR8G8B8A8Unorm,
                      vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst |
                          vk::ImageUsageFlagBits::eTransferSrc,
                      vk::ImageAspectFlagBits::eColor, 1, vk::SampleCountFlagBits::e1, false,
                      /*generateMipmaps*/ false);

    VulkanImage::TransitionLayout(*f.device, f.pool, image.GetImage(), vk::ImageLayout::eUndefined,
                                  vk::ImageLayout::eTransferDstOptimal);
    VulkanImage::CopyBufferToImage(*f.device, f.pool, staging.GetBuffer(), image.GetImage(), kSize, kSize);
    VulkanImage::TransitionLayout(*f.device, f.pool, image.GetImage(),
                                  vk::ImageLayout::eTransferDstOptimal,
                                  vk::ImageLayout::eShaderReadOnlyOptimal);

    const std::vector<uint8_t> back = readBack(f, image.GetImage(), kSize, kSize, 0);
    CHECK_EQ(back.size(), pixels.size());
    CHECK_MSG(back == pixels, "an uploaded 4x4 image reads back byte for byte");
}

static void testAMipChainEndsInTheAverageOfWhatItWasBuiltFrom(DeviceFixture& f) {
    // GenerateMipmaps blits each level from the one above and leaves every level in
    // shader-read. A flat colour has the same average at every level, so the 1x1 at
    // the bottom is that colour - to within the one count a filtered blit may round
    // by, which differs between drivers and is why this is not an exact compare.
    constexpr uint32_t kSize = 8;
    constexpr uint32_t kLevels = 4;   // 8, 4, 2, 1
    std::vector<uint8_t> pixels(kSize * kSize * 4);
    for (size_t i = 0; i < pixels.size(); i += 4) {
        pixels[i + 0] = 200; pixels[i + 1] = 100; pixels[i + 2] = 50; pixels[i + 3] = 255;
    }

    VulkanBuffer staging(f.device->GetAllocator(), pixels.size(),
                         vk::BufferUsageFlagBits::eTransferSrc, VMA_MEMORY_USAGE_CPU_ONLY);
    staging.UploadData(pixels.data(), pixels.size());

    VulkanImage image(*f.device, kSize, kSize, vk::Format::eR8G8B8A8Unorm,
                      vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst |
                          vk::ImageUsageFlagBits::eTransferSrc,
                      vk::ImageAspectFlagBits::eColor, 1, vk::SampleCountFlagBits::e1, false,
                      /*generateMipmaps*/ true);
    CHECK_EQ(image.GetMipLevels(), kLevels);

    VulkanImage::TransitionLayout(*f.device, f.pool, image.GetImage(), vk::ImageLayout::eUndefined,
                                  vk::ImageLayout::eTransferDstOptimal);
    VulkanImage::CopyBufferToImage(*f.device, f.pool, staging.GetBuffer(), image.GetImage(), kSize, kSize);
    const bool filtered = VulkanImage::GenerateMipmaps(*f.device, f.pool, image.GetImage(),
                                                       vk::Format::eR8G8B8A8Unorm, kSize, kSize,
                                                       image.GetMipLevels());
    CHECK_MSG(filtered, "R8G8B8A8Unorm can be linearly filtered, so the chain is built");

    const std::vector<uint8_t> top = readBack(f, image.GetImage(), kSize, kSize, kLevels - 1);
    CHECK_EQ(top.size(), size_t{4});
    if (top.size() == 4) {
        CHECK_MSG(std::abs(int(top[0]) - 200) <= 1 && std::abs(int(top[1]) - 100) <= 1 &&
                      std::abs(int(top[2]) - 50) <= 1 && top[3] == 255,
                  "the 1x1 level of a flat colour is that colour");
    }
}

static void testAReplacedTextureLeavesTheTableTheSizeItWas(DeviceFixture& f) {
    // ReplaceRGBA uploads the new pixels as a scratch texture, moves its image under
    // the id being replaced, and used to leave the scratch slot behind holding
    // nothing: one dead slot per call, which for a texture replaced every frame is a
    // slot a frame.
    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        std::vector<uint8_t> red(4 * 4 * 4, 0);
        for (size_t i = 0; i < red.size(); i += 4) { red[i] = 255; red[i + 3] = 255; }
        std::vector<uint8_t> blue(4 * 4 * 4, 0);
        for (size_t i = 0; i < blue.size(); i += 4) { blue[i + 2] = 255; blue[i + 3] = 255; }

        const uint32_t id = textures.UploadRGBA("device-test:dynamic", red.data(), 4, 4, false);
        const size_t before = textures.Size();
        for (int i = 0; i < 5; ++i) {
            CHECK_MSG(textures.ReplaceRGBA(id, (i % 2 == 0 ? blue : red).data(), 4, 4, false),
                      "a replace of a user texture succeeds");
        }
        CHECK_EQ(textures.Size(), before);
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    f.device->GetDevice().destroyDescriptorSetLayout(layout);
}

static void testAPixelSizeIsTheSizeATextureWasUploadedAt(DeviceFixture& f) {
    // The world nine-slice (S15) turns a border in texture pixels into world units and needs the texture's size to do it. The size has to follow the id through the
    // events that change what an id holds: an upload, a replace at another size, an invalidate (a re-import), and an id that never named anything.
    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        uint32_t width = 77, height = 88;

        std::vector<uint8_t> small(4 * 2 * 4, 200);
        const uint32_t id = textures.UploadRGBA("srgb:device-test:pixelsize", small.data(), 4, 2, false);
        CHECK_MSG(textures.PixelSize(id, width, height), "an uploaded texture has a size");
        CHECK_MSG(width == 4 && height == 2, "the width and the height it was uploaded at, not swapped");

        width = 77; height = 88;
        CHECK_MSG(textures.PixelSize(textures.GetWhiteTexture(), width, height) && width == 1 && height == 1, "a built-in is 1x1");
        width = 77; height = 88;
        CHECK_MSG(textures.PixelSize(textures.GetCheckerTexture(), width, height) && width >= 1 && height >= 1, "and so is the checkerboard a size, whatever it is");

        std::vector<uint8_t> wide(8 * 3 * 4, 100);
        CHECK(textures.ReplaceRGBA(id, wide.data(), 8, 3, false));
        CHECK_MSG(textures.PixelSize(id, width, height) && width == 8 && height == 3, "a replace at another size is the new size");

        width = 77; height = 88;
        CHECK_MSG(!textures.PixelSize(static_cast<uint32_t>(textures.Size()) + 5, width, height), "an id that names nothing has no size");
        CHECK_MSG(width == 77 && height == 88, "and leaves the outputs as they were");
        CHECK_MSG(!textures.PixelSize(0xFFFFFFFFu, width, height), "the invalid id too");

        CHECK_MSG(textures.Invalidate("device-test:pixelsize"), "the texture is invalidated under the key a loaded file has, as a re-import does");
        CHECK_MSG(!textures.PixelSize(id, width, height), "and its old id has no size: the image is gone, and a nine-slice must not bake against it");
        CHECK_MSG(width == 77 && height == 88, "leaving the outputs alone");
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    f.device->GetDevice().destroyDescriptorSetLayout(layout);
}

static void testANineSliceKeepsItsOwnMeshAndBoundsWhenOnlyItsResolveChanges(DeviceFixture& f) {
    // RenderSystem::SyncResources resolves every renderable's mesh in a loop and then, after it, lets NineSliceSystem::Sync own a nine-slice's. The loop's tail
    // refreshes the renderable's bounds from whatever mesh id it holds, so a re-resolve that gave a nine-slice the cube (or a MeshComponent's primitive) would
    // leave the cube's box on it for a frame whose bake is unchanged, and Sync - which writes the bounds only when it bakes - would not put it back. Run for real
    // because MeshRegistry needs a device: the suite that held the tilemap's half of this recorded that it could not.
    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        MeshRegistry meshes(*f.device, f.pool);

        const std::vector<uint8_t> pixels(16 * 16 * 4, 255);
        const uint32_t pictureA = textures.UploadRGBA("srgb:device-test:nine-a", pixels.data(), 16, 16, false);
        const uint32_t pictureB = textures.UploadRGBA("srgb:device-test:nine-b", pixels.data(), 16, 16, false);
        CHECK_MSG(pictureA != pictureB, "two pictures of one size, so that swapping them changes what the renderable resolves and not what the slice bakes");

        entt::registry registry;
        const entt::entity entity = registry.create();
        auto& renderable = registry.emplace<RenderableComponent>(entity);
        auto& material = registry.emplace<MaterialComponent>(entity);
        material.albedoTexturePath = "device-test:nine-a";
        auto& slice = registry.emplace<NineSliceComponent>(entity);
        slice.size = glm::vec2(4.0f, 2.0f);
        slice.border = NineSliceComponent::Border{4.0f, 4.0f, 4.0f, 4.0f};
        slice.pixelsPerUnit = 16.0f;

        const auto boxIsTheSlices = [&](const char* when) {
            CHECK_MSG(renderable.localBoundsMin == glm::vec3(-2.0f, -1.0f, 0.0f) && renderable.localBoundsMax == glm::vec3(2.0f, 1.0f, 0.0f),
                      std::string("the renderable's box is the slice's, 4 by 2 about its middle, ") + when);
        };

        RenderSystem::SyncResources(registry, meshes, textures);
        const uint32_t sliceMesh = renderable.meshID;
        CHECK_MSG(sliceMesh != MeshRegistry::kInvalidMesh && sliceMesh != meshes.GetCubeMesh(), "a nine-slice is given a mesh of its own, not the cube");
        CHECK_MSG(sliceMesh == meshes.Find(NineSliceSystem::MeshKey(entity)), "under the key the system names");
        CHECK_MSG(renderable.albedoTextureID == pictureA, "and the picture the material names, resolved by the loop");
        boxIsTheSlices("on its first frame");
        const GpuMesh* gpu = meshes.Get(sliceMesh);
        CHECK_MSG(gpu != nullptr && gpu->indexCount == 9 * 6, "nine patches of six indices");

        // The picture is swapped for another of the same size: the entity re-resolves (its signature moved), the bake does not (its hash did not).
        material.albedoTexturePath = "device-test:nine-b";
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(renderable.albedoTextureID == pictureB, "the loop did re-resolve the picture");
        CHECK_MSG(renderable.meshID == sliceMesh, "and the slice kept its mesh");
        boxIsTheSlices("on the frame its picture changed");

        // A MeshComponent beside it is ignored, as a tilemap's is: the loop's primitive branch would hand it a cube.
        auto& mesh = registry.emplace<MeshComponent>(entity);
        mesh.primitiveType = "Cube";
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(renderable.meshID == sliceMesh, "a MeshComponent on the same entity does not take the mesh");
        boxIsTheSlices("with a MeshComponent beside it");

        // A box that bakes to nothing draws nothing: the invalid id, not the cube the loop's fallback would give it.
        slice.size = glm::vec2(0.0f, 0.0f);
        material.albedoTexturePath = "device-test:nine-a";
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(renderable.meshID == MeshRegistry::kInvalidMesh, "a slice with nothing to draw is the invalid mesh, which draws nothing");
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    f.device->GetDevice().destroyDescriptorSetLayout(layout);
}

static void testAMeshKeyUploadedAfterTheFirstSyncIsDrawnThen(DeviceFixture& f) {
    // MeshComponent::meshKey says: a key naming nothing yet draws nothing, and a game that uploads on its second frame draws on that frame. The resolve ran once, on the
    // entity's first frame, and nothing moved its signature when the key was uploaded later: RenderableComponent::meshID starts at 0, which is the built-in cube, so the
    // entity drew a cube for good (tests/strategy_view_host.cpp found it with a fog overlay built after the first sync).
    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        MeshRegistry meshes(*f.device, f.pool);

        MeshData triangle;
        triangle.vertices.resize(3);
        triangle.vertices[1].pos = glm::vec3(1.0f, 0.0f, 0.0f);
        triangle.vertices[2].pos = glm::vec3(0.0f, 1.0f, 0.0f);
        triangle.indices = {0, 1, 2};
        triangle.boundsMin = glm::vec3(0.0f);
        triangle.boundsMax = glm::vec3(1.0f, 1.0f, 0.0f);

        entt::registry registry;
        const entt::entity entity = registry.create();
        auto& renderable = registry.emplace<RenderableComponent>(entity);
        auto& mesh = registry.emplace<MeshComponent>(entity);
        mesh.meshKey = "device-test:built-late";

        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(renderable.meshID == MeshRegistry::kInvalidMesh, "a key that names nothing yet draws nothing, not the cube");
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(renderable.meshID == MeshRegistry::kInvalidMesh, "and still nothing while it is not there");

        const uint32_t first = meshes.Upload("device-test:built-late", triangle);
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(renderable.meshID == first, "the geometry is drawn on the first sync after it is uploaded");
        CHECK_MSG(renderable.localBoundsMax == triangle.boundsMax, "with its box, not the cube's");

        // From one uploaded key to one that is not there yet: the old geometry stays until the new one is (no frame of nothing in between).
        mesh.meshKey = "device-test:built-later";
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(renderable.meshID == first, "a switch to a key not uploaded yet keeps what was drawn");
        const uint32_t second = meshes.Upload("device-test:built-later", triangle);
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(renderable.meshID == second && second != first, "and takes the new geometry when it is there");
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    f.device->GetDevice().destroyDescriptorSetLayout(layout);
}

static void testRemovingANineSliceHandsTheEntityBackToWhatItDrawsWithoutOne(DeviceFixture& f) {
    // The Inspector's "Remove Component" (and any code that removes the component) left the renderable holding the nine-slice's last mesh: the resource signature does
    // not see a nine-slice, so nothing re-resolved the entity until some other upload moved the mesh generation, and the panel kept drawing on an entity that no longer
    // had one. The entity goes back to what it would draw if it had never had the component: the built-in cube for a renderable with no MeshComponent, and the mesh its
    // MeshComponent names for one with.
    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        MeshRegistry meshes(*f.device, f.pool);

        const std::vector<uint8_t> pixels(16 * 16 * 4, 255);
        textures.UploadRGBA("srgb:device-test:nine-gone", pixels.data(), 16, 16, false);

        entt::registry registry;
        const auto makeSlice = [&](const char* primitive) {
            const entt::entity entity = registry.create();
            registry.emplace<RenderableComponent>(entity);
            registry.emplace<MaterialComponent>(entity).albedoTexturePath = "device-test:nine-gone";
            auto& slice = registry.emplace<NineSliceComponent>(entity);
            slice.size = glm::vec2(4.0f, 2.0f);
            slice.border = NineSliceComponent::Border{4.0f, 4.0f, 4.0f, 4.0f};
            if (primitive != nullptr) registry.emplace<MeshComponent>(entity).primitiveType = primitive;
            return entity;
        };
        const entt::entity bare = makeSlice(nullptr);
        const entt::entity withMesh = makeSlice("Sphere");

        RenderSystem::SyncResources(registry, meshes, textures);
        const uint32_t bareSliceMesh = registry.get<RenderableComponent>(bare).meshID;
        const uint32_t withSliceMesh = registry.get<RenderableComponent>(withMesh).meshID;
        CHECK_MSG(bareSliceMesh != MeshRegistry::kInvalidMesh && bareSliceMesh != meshes.GetCubeMesh() && bareSliceMesh == meshes.Find(NineSliceSystem::MeshKey(bare)),
                  "before the removal the bare entity draws its nine-slice's mesh");
        CHECK_MSG(withSliceMesh == meshes.Find(NineSliceSystem::MeshKey(withMesh)), "and so does the one with a MeshComponent, which the slice outranks");

        registry.remove<NineSliceComponent>(bare);
        registry.remove<NineSliceComponent>(withMesh);
        RenderSystem::SyncResources(registry, meshes, textures);

        const auto& bareRenderable = registry.get<RenderableComponent>(bare);
        CHECK_MSG(bareRenderable.meshID == meshes.GetCubeMesh(), "a renderable with no MeshComponent that lost its nine-slice draws the built-in cube, as it would have without one");
        const GpuMesh* cube = meshes.Get(meshes.GetCubeMesh());
        CHECK_MSG(cube != nullptr && bareRenderable.localBoundsMin == cube->boundsMin && bareRenderable.localBoundsMax == cube->boundsMax,
                  "with the cube's bounds, not the panel's");

        const uint32_t sphere = meshes.Acquire("Sphere", "");
        CHECK_MSG(registry.get<RenderableComponent>(withMesh).meshID == sphere, "and one with a MeshComponent draws the mesh it names, which the slice had been outranking");

        // Nothing else moved: a settled frame is as cheap as it was.
        const uint32_t before = bareRenderable.meshID;
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(registry.get<RenderableComponent>(bare).meshID == before, "a second frame leaves the entity where it is");

        // A slice that is destroyed WITH its entity, or a registry cleared with slices in it, is not a removal anybody needs to answer: nothing throws and nothing dangles.
        registry.emplace<NineSliceComponent>(bare).size = glm::vec2(2.0f, 2.0f);
        RenderSystem::SyncResources(registry, meshes, textures);
        registry.destroy(bare);
        registry.clear();
        CHECK_MSG(registry.storage<NineSliceComponent>().empty(), "an entity destroyed with its slice, and a cleared registry, are survived");
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    f.device->GetDevice().destroyDescriptorSetLayout(layout);
}


static void testAHeightmapTerrainKeepsItsOwnMeshAndHandsBackWhatItDrawsWithoutOne(DeviceFixture& f) {
    // RenderSystem::SyncResources lets HeightmapTerrainSystem::Sync decide the mesh of an entity whose MeshComponent is the "Heightmap" primitive (S25), and the
    // resolve loop after it must leave that mesh alone: its primitive branch would otherwise ask MeshRegistry::Acquire for a primitive it has never heard of and
    // draw the cube. Run for real because MeshRegistry needs a device (test_heightmap holds the sync's decisions on a fake).
    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    const fs::path folder = scratchRoot() / "heightmap";
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        MeshRegistry meshes(*f.device, f.pool);

        // 5 x 4 samples that rise along x: 0, 10000, ... 40000 of 65535.
        std::vector<uint16_t> samples;
        for (int z = 0; z < 4; ++z) {
            for (int x = 0; x < 5; ++x) samples.push_back(static_cast<uint16_t>(x * 10000));
        }
        const fs::path file = folder / "ridge.r16";
        CHECK_MSG(heightmapfiles::writeBytes(file, heightmapfiles::rawBytes16(samples)), "the raw file is written");

        entt::registry registry;
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        auto& mesh = registry.emplace<MeshComponent>(entity);
        mesh.primitiveType = HeightmapTerrainSystem::kPrimitive;
        auto& renderable = registry.emplace<RenderableComponent>(entity);
        auto& terrain = registry.emplace<HeightfieldColliderComponent>(entity);
        terrain.sourcePath = file.generic_string();
        terrain.width = 5;
        terrain.depth = 4;
        terrain.heightScale = 2.0f;

        RenderSystem::SyncResources(registry, meshes, textures);
        const uint32_t terrainMesh = renderable.meshID;
        CHECK_MSG(terrainMesh != MeshRegistry::kInvalidMesh && terrainMesh != meshes.GetCubeMesh(), "a heightmap terrain is given a mesh of its own, not the cube");
        CHECK_MSG(terrainMesh == meshes.Find(HeightmapTerrainSystem::MeshKey(entity)), "under the key the system names");
        const GpuMesh* gpu = meshes.Get(terrainMesh);
        CHECK_MSG(gpu != nullptr && gpu->indexCount == 4 * 3 * 6, "twelve cells of six indices");
        // The grid is centred the way the collider's is: x from -5/2 to 4 - 5/2, z from -4/2 to 3 - 4/2, and the highest sample is 40000 of 65535 of the scale.
        const float top = Heightmap::HeightOf(40000, 65535, 2.0f);
        CHECK_MSG(renderable.localBoundsMin == glm::vec3(-2.5f, 0.0f, -2.0f) && renderable.localBoundsMax == glm::vec3(1.5f, top, 1.0f),
                  "and the renderable's box is the terrain's, from the mesh the loop read back");

        // A settled frame costs the mesh nothing, and a new scale is a replace behind the same id with a taller box.
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(renderable.meshID == terrainMesh, "a second frame leaves the entity where it is");
        terrain.heightScale = 4.0f;
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(renderable.meshID == terrainMesh && renderable.localBoundsMax.y == Heightmap::HeightOf(40000, 65535, 4.0f), "a new scale replaces the mesh behind its id, and the box follows");

        // The primitive is changed to a sphere, then the MeshComponent is taken off: each hands the entity back to what it draws without a terrain.
        mesh.primitiveType = "Sphere";
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(renderable.meshID == meshes.Acquire("Sphere", ""), "a MeshComponent that stopped naming the terrain draws the mesh it names now");
        mesh.primitiveType = HeightmapTerrainSystem::kPrimitive;
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(renderable.meshID == terrainMesh, "and when it names the terrain again, the terrain's mesh is still there");
        registry.remove<MeshComponent>(entity);
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(renderable.meshID == meshes.GetCubeMesh(), "a renderable that lost its MeshComponent draws the built-in cube, not the terrain it used to");

        // A terrain with no collider to read draws nothing: the invalid id, and not the cube the loop would give an unknown primitive.
        registry.emplace<MeshComponent>(entity).primitiveType = HeightmapTerrainSystem::kPrimitive;
        registry.remove<HeightfieldColliderComponent>(entity);
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(renderable.meshID == MeshRegistry::kInvalidMesh, "a heightmap terrain with nothing to read is the invalid mesh, which draws nothing");
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    f.device->GetDevice().destroyDescriptorSetLayout(layout);
    fs::remove_all(folder, ec);
}

static void testTheGatherHandsTheSortsTheLayerAndTheRankOfEachRenderable(DeviceFixture& f) {
    // RenderSystem::GatherDraws is the step from a renderable to a draw record, and S15 adds to it the sorting layer and the y rank the two sorts read. The sorts are pure
    // functions with suites of their own, and the codec has its own; what NO other case holds is that the gather hands the sort the renderable's values - a gather that
    // passed 0 for the layer, or the no-rank sentinel for the rank, or forgot to sort, passed every suite that did not run it. It runs here on a real mesh registry (a draw
    // record holds the mesh's buffers) with an orthographic camera looking down -z from z = 10, and the order each list comes back in is the order its pass will record.
    // Every case is built in BOTH creation orders (the registry's view order is the reverse of one of them), so a list that was not sorted cannot match by luck.
    {
        MeshRegistry meshes(*f.device, f.pool);
        const glm::vec3 eye(0.0f, 0.0f, 10.0f);
        const Frustum frustum = Frustum::FromMatrix(glm::orthoRH_ZO(-20.0f, 20.0f, -20.0f, 20.0f, 0.1f, 100.0f) *
                                                    glm::lookAt(eye, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f)));

        struct Spec {
            float x{0.0f}, y{0.0f}, z{0.0f};
            int32_t layer{0};
            bool ySort{false};
            float offset{0.0f};
            bool blended{false};
            int32_t sortKey{0};
        };
        struct Gathered {
            std::vector<size_t> opaque;   // spec indices, in the order the opaque pass records
            std::vector<size_t> blended;  // and the blended pass
            std::vector<RenderSystem::OpaqueDraw> opaqueDraws;
            std::vector<RenderSystem::TransparentDraw> blendedDraws;
            RenderSystem::Stats stats;
        };
        const auto gather = [&](const std::vector<Spec>& specs, bool reverse) {
            entt::registry registry;
            std::map<entt::entity, size_t> which;
            for (size_t n = 0; n < specs.size(); ++n) {
                const size_t i = reverse ? specs.size() - 1 - n : n;
                const Spec& spec = specs[i];
                const entt::entity entity = registry.create();
                which[entity] = i;
                registry.emplace<WorldTransformComponent>(entity).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(spec.x, spec.y, spec.z));
                auto& renderable = registry.emplace<RenderableComponent>(entity);
                renderable.meshID = meshes.GetCubeMesh();
                renderable.sortLayer = spec.layer;
                renderable.ySort = spec.ySort;
                renderable.ySortOffset = spec.offset;
                renderable.sortKey = spec.sortKey;
                if (spec.blended) registry.emplace<MaterialComponent>(entity).transparent = true;
            }
            Gathered out;
            std::vector<RenderSystem::OpaqueDraw> opaque;
            std::vector<RenderSystem::TransparentDraw> blended;
            RenderSystem::GatherDraws(registry, meshes, frustum, eye, out.stats, opaque, blended);
            for (const auto& draw : opaque) out.opaque.push_back(which.at(draw.entity));
            for (const auto& draw : blended) out.blended.push_back(which.at(draw.entity));
            out.opaqueDraws = opaque;
            out.blendedDraws = blended;
            return out;
        };
        const auto describe = [](const std::vector<size_t>& order) {
            std::string text;
            for (size_t i : order) text += std::to_string(i) + " ";
            return text;
        };

        for (const bool reverse : {false, true}) {
            const std::string how = reverse ? " (built in reverse)" : " (built in order)";

            // The sorting layer: ascending, and the opaque list is sorted by it.
            const std::vector<Spec> layers = {{-3, 0, 0, 5}, {0, 0, 0, 0}, {3, 0, 0, -3}};
            const Gathered byLayer = gather(layers, reverse);
            CHECK_MSG((byLayer.opaque == std::vector<size_t>{2, 1, 0}), "the opaque list comes back by sorting layer, lowest first: " + describe(byLayer.opaque) + how);
            CHECK_MSG(byLayer.opaqueDraws.size() == 3 && byLayer.opaqueDraws[0].sortLayer == -3 && byLayer.opaqueDraws[1].sortLayer == 0 && byLayer.opaqueDraws[2].sortLayer == 5,
                      "each record carries the renderable's layer" + how);

            // The y rank: a HIGHER world y is drawn first within a layer, an offset moves the origin, and a draw with no y-sort is the farthest of those that tie.
            const std::vector<Spec> ranks = {{-3, 2, 0, 0, true}, {0, 0, 0, 0, true}, {3, -2, 0, 0, true}, {6, -5, 0, 0, true, 9.0f}, {-6, 8, 0, 0, false}};
            const Gathered byRank = gather(ranks, reverse);
            CHECK_MSG((byRank.opaque == std::vector<size_t>{4, 3, 0, 1, 2}), "the opaque list comes back by y rank, highest first, an offset counted, a draw with no y-sort first of all: " + describe(byRank.opaque) + how);
            bool ranksAreTheRenderables = byRank.opaqueDraws.size() == 5;
            for (size_t n = 0; ranksAreTheRenderables && n < byRank.opaqueDraws.size(); ++n) {
                const Spec& spec = ranks[byRank.opaque[n]];
                ranksAreTheRenderables = byRank.opaqueDraws[n].yRank == RenderSystem::YRankFor(spec.ySort, spec.y, spec.offset);
            }
            CHECK_MSG(ranksAreTheRenderables, "each record carries the rank YRankFor gives its renderable's switch, height and offset" + how);

            // And the sort key still comes before the rank, as it did before S15 added one.
            const std::vector<Spec> keys = {{-3, 5, 0, 0, true, 0.0f, false, 1}, {0, -5, 0, 0, true, 0.0f, false, 0}};
            CHECK_MSG((gather(keys, reverse).opaque == std::vector<size_t>{1, 0}), "a lower sortKey is drawn first whatever the ranks say" + how);

            // The blended list: the layer overrules the depth (the far one is drawn first without one, and last with one), then the rank breaks a tie.
            const std::vector<Spec> depth = {{-3, 0, 5, 0, false, 0.0f, true}, {3, 0, -5, 0, false, 0.0f, true}};
            const Gathered byDepth = gather(depth, reverse);
            CHECK_MSG((byDepth.blended == std::vector<size_t>{1, 0}) && byDepth.opaque.empty(), "with no layer the blended list is back to front, the far one first: " + describe(byDepth.blended) + how);
            const std::vector<Spec> depthLayered = {{-3, 0, 5, 0, false, 0.0f, true}, {3, 0, -5, 1, false, 0.0f, true}};
            const Gathered byDepthLayered = gather(depthLayered, reverse);
            CHECK_MSG((byDepthLayered.blended == std::vector<size_t>{0, 1}), "a higher layer is drawn after a lower one though it is farther: " + describe(byDepthLayered.blended) + how);
            CHECK_MSG(byDepthLayered.blendedDraws.size() == 2 && byDepthLayered.blendedDraws[0].sortLayer == 0 && byDepthLayered.blendedDraws[1].sortLayer == 1,
                      "each blended record carries the renderable's layer" + how);

            const std::vector<Spec> blendedRanks = {{-3, 1, 0, 0, true, 0.0f, true}, {0, -1, 0, 0, true, 0.0f, true}, {3, 0, 0, 0, true, 0.0f, true}, {6, 4, 0, 0, false, 0.0f, true}};
            const Gathered blendedByRank = gather(blendedRanks, reverse);
            CHECK_MSG((blendedByRank.blended == std::vector<size_t>{3, 0, 2, 1}), "blended draws at one depth come back by y rank, highest first, one with no y-sort first of all: " + describe(blendedByRank.blended) + how);
            bool blendedRanksAreTheRenderables = blendedByRank.blendedDraws.size() == 4;
            for (size_t n = 0; blendedRanksAreTheRenderables && n < blendedByRank.blendedDraws.size(); ++n) {
                const Spec& spec = blendedRanks[blendedByRank.blended[n]];
                blendedRanksAreTheRenderables = blendedByRank.blendedDraws[n].yRank == RenderSystem::YRankFor(spec.ySort, spec.y, spec.offset);
            }
            CHECK_MSG(blendedRanksAreTheRenderables, "each blended record carries its renderable's rank" + how);
        }

        // Equal in everything the scene said, blended draws come back in the order they were GATHERED (the last key of the sort: the registry's view order, which is not a
        // contract but is today's and is what a frame without opinions has always drawn). Forty of them, because a sort that was free to reorder equal elements would leave
        // three alone and would not leave forty.
        {
            entt::registry registry;
            for (int i = 0; i < 40; ++i) {
                const entt::entity entity = registry.create();
                registry.emplace<WorldTransformComponent>(entity).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(static_cast<float>(i % 5) * 0.001f, 0.0f, 0.0f));
                registry.emplace<RenderableComponent>(entity).meshID = meshes.GetCubeMesh();
                registry.emplace<MaterialComponent>(entity).transparent = true;
            }
            std::vector<entt::entity> viewOrder;
            for (const entt::entity entity : registry.view<WorldTransformComponent, RenderableComponent>()) viewOrder.push_back(entity);

            RenderSystem::Stats ties;
            std::vector<RenderSystem::OpaqueDraw> none;
            std::vector<RenderSystem::TransparentDraw> sorted;
            RenderSystem::GatherDraws(registry, meshes, frustum, eye, ties, none, sorted);
            bool inGatherOrder = sorted.size() == viewOrder.size();
            for (size_t i = 0; inGatherOrder && i < sorted.size(); ++i) inGatherOrder = sorted[i].entity == viewOrder[i] && sorted[i].gathered == i;
            CHECK_MSG(inGatherOrder, "blended draws that agree on everything come back in the order they were gathered, each carrying the index it was gathered at");
        }

        // groundBias (HK10) rides the blended record and nothing else: a blended draw that asks for it says so, one that does not says not, and an opaque surface that
        // asks for it is an ordinary opaque draw (the opaque record has no such field, and the material says it is not blended).
        {
            entt::registry registry;
            const auto add = [&](float x, bool transparent, bool bias) {
                const entt::entity entity = registry.create();
                registry.emplace<WorldTransformComponent>(entity).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(x, 0.0f, 0.0f));
                registry.emplace<RenderableComponent>(entity).meshID = meshes.GetCubeMesh();
                auto& material = registry.emplace<MaterialComponent>(entity);
                material.transparent = transparent;
                material.groundBias = bias;
                return entity;
            };
            const entt::entity biased = add(-4.0f, true, true);
            const entt::entity plain = add(0.0f, true, false);
            const entt::entity solid = add(4.0f, false, true);
            RenderSystem::Stats stats;
            std::vector<RenderSystem::OpaqueDraw> opaque;
            std::vector<RenderSystem::TransparentDraw> transparent;
            RenderSystem::GatherDraws(registry, meshes, frustum, eye, stats, opaque, transparent);
            CHECK_MSG(opaque.size() == 1 && opaque[0].entity == solid && transparent.size() == 2,
                      "an opaque surface with groundBias is gathered as an opaque draw");
            bool carried = transparent.size() == 2;
            for (const RenderSystem::TransparentDraw& draw : transparent) carried = carried && draw.biased == (draw.entity == biased);
            CHECK_MSG(carried, "the blended record carries the material's groundBias, set and unset");
            (void)plain;
        }

        // What the gather leaves out, and counts: a box outside the frustum is culled, an invisible renderable, a switched-off entity and one whose mesh id names nothing
        // are not gathered, and a blended draw is counted as such. A list that is not empty on entry is cleared, not appended to.
        entt::registry registry;
        const auto add = [&](float x, float y) {
            const entt::entity entity = registry.create();
            registry.emplace<WorldTransformComponent>(entity).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(x, y, 0.0f));
            registry.emplace<RenderableComponent>(entity).meshID = meshes.GetCubeMesh();
            return entity;
        };
        const entt::entity seen = add(0.0f, 0.0f);
        const entt::entity blended = add(2.0f, 0.0f);
        registry.emplace<MaterialComponent>(blended).transparent = true;
        add(1000.0f, 0.0f);
        registry.get<RenderableComponent>(add(4.0f, 0.0f)).isVisible = false;
        Activation::SetActive(registry, add(6.0f, 0.0f), false);
        registry.get<RenderableComponent>(add(8.0f, 0.0f)).meshID = MeshRegistry::kInvalidMesh;

        RenderSystem::Stats stats;
        std::vector<RenderSystem::OpaqueDraw> opaque(3);
        std::vector<RenderSystem::TransparentDraw> transparent(3);
        RenderSystem::GatherDraws(registry, meshes, frustum, eye, stats, opaque, transparent);
        CHECK_MSG(opaque.size() == 1 && opaque[0].entity == seen && transparent.size() == 1 && transparent[0].entity == blended,
                  "one opaque and one blended draw are gathered, from lists that held other things before");
        CHECK_MSG(stats.drawn == 2 && stats.culled == 1 && stats.transparentDrawn == 1,
                  "and the stats say two drawn (one of them blended) and one culled: the invisible, the switched-off and the mesh-less are not counted at all");
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
}

// HK12: the sync puts a lit surface's emissive map in the overlay slot and says so on the renderable, which the record reads. Which id is in the slot, and
// whether the switch says so, is what a mistake here would get wrong without any record test noticing: the map is resolved on a real texture registry.
static void testAnEmissiveMapTakesTheOverlaySlotOfALitSurface(DeviceFixture& f) {
    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        MeshRegistry meshes(*f.device, f.pool);
        entt::registry registry;
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        registry.emplace<MeshComponent>(entity).primitiveType = "Cube";
        registry.emplace<RenderableComponent>(entity);
        registry.emplace<MaterialComponent>(entity);
        TransformSystem::UpdateWorldTransforms(registry);

        const std::string glow = "assets/textures/uv_grid.png";
        const std::string other = "assets/textures/floor_tiles.png";
        const auto sync = [&] { RenderSystem::SyncResources(registry, meshes, textures); };
        const auto slot = [&] { return registry.get<RenderableComponent>(entity).overlayTextureID; };
        const auto mapped = [&] { return registry.get<RenderableComponent>(entity).emissiveMapped; };
        const auto bit = [&] { return (RenderSystem::BuildRecord(registry, entity, glm::mat4(1.0f)).flags & PushConstantData::kEmissiveMap) != 0; };

        sync();
        CHECK_MSG(slot() == textures.GetBlackTexture() && !mapped() && !bit(), "a surface that names neither has black in the slot and no switch");

        auto& material = registry.get<MaterialComponent>(entity);
        material.emissiveTexturePath = glow;
        sync();
        const uint32_t glowID = textures.Acquire(glow, true, textures.GetBlackTexture());
        CHECK_MSG(glowID != textures.GetBlackTexture(), "the map itself was loaded, so the checks below can tell it from the fallback");
        CHECK_MSG(slot() == glowID && mapped() && bit(), "a lit surface's map takes the overlay slot, and the record says so");

        // The overlay it also names is not read by a lit surface, so the map wins it.
        material.overlayTexturePath = other;
        sync();
        CHECK_MSG(slot() == glowID, "over the overlay the material names too");

        // Another map is another texture, which the sync only sees because the path is in the signature.
        material.overlayTexturePath.clear();
        material.emissiveTexturePath = other;
        sync();
        CHECK_MSG(slot() == textures.Acquire(other, true, textures.GetBlackTexture()) && slot() != glowID && mapped(), "a changed path re-resolves");

        // A missing file glows nowhere: the slot holds black, not the checkerboard and not white.
        material.emissiveTexturePath = "assets/textures/no_such_glow.png";
        sync();
        CHECK_MSG(slot() == textures.GetBlackTexture() && mapped() && bit(), "an unreadable map is black");

        // Unlit, the surface adds no emission, so it takes its overlay back and drops the switch.
        material.emissiveTexturePath = glow;
        material.overlayTexturePath = other;
        material.unlit = true;
        sync();
        CHECK_MSG(slot() == textures.Acquire(other, true, textures.GetBlackTexture()) && !mapped() && !bit(), "an unlit surface uses its overlay and sets nothing");
        material.unlit = false;
        sync();
        CHECK_MSG(slot() == glowID && mapped(), "lit again, the map is back");

        // With no material at all nothing is left behind.
        registry.remove<MaterialComponent>(entity);
        sync();
        CHECK_MSG(slot() == textures.GetBlackTexture() && !mapped() && !bit(), "a surface that lost its material holds black and no switch");
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    f.device->GetDevice().destroyDescriptorSetLayout(layout);
}

// HK11: the sync hands the five map slots to a soil blend in binding order, weight map first and read as data. A block that is off changes nothing.
static void testASoilBlendTakesTheFiveSlots(DeviceFixture& f) {
    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        MeshRegistry meshes(*f.device, f.pool);

        const std::string weights = "assets/textures/uv_grid.png";
        const std::string soilA = "assets/textures/floor_tiles.png";
        const std::string soilB = "assets/textures/spark.png";
        const std::string soilC = "assets/textures/tiles_normal.png";
        const std::string soilD = "assets/textures/uv_grid.png";

        // One ground with every map the material has, and a soil block over them.
        const auto ground = [&](entt::registry& registry) {
            const entt::entity entity = registry.create();
            registry.emplace<TransformComponent>(entity);
            registry.emplace<MeshComponent>(entity).primitiveType = "Cube";
            registry.emplace<RenderableComponent>(entity);
            MaterialComponent& material = registry.emplace<MaterialComponent>(entity);
            material.albedoTexturePath = "assets/textures/floor_tiles.png";
            material.normalTexturePath = "assets/textures/tiles_normal.png";
            material.ormTexturePath = "assets/textures/spark.png";
            material.overlayTexturePath = "assets/textures/uv_grid.png";
            material.glossTexturePath = "assets/textures/spark.png";
            material.emissiveTexturePath = "assets/textures/uv_grid.png";
            material.clampToEdge = true;
            material.alphaCutoff = 0.5f;
            material.soilBlend.enabled = true;
            material.soilBlend.weightMapPath = weights;
            material.soilBlend.soilAPath = soilA;
            material.soilBlend.soilBPath = soilB;
            material.soilBlend.soilCPath = soilC;
            material.soilBlend.soilDPath = soilD;
            material.soilBlend.scale = 8.0f;
            return entity;
        };
        const auto slots = [](const RenderableComponent& r) {
            return std::array<uint32_t, 5>{r.albedoTextureID, r.normalTextureID, r.ormTextureID, r.overlayTextureID, r.glossTextureID};
        };

        // Switched off, the block changes nothing: the same ids as the same ground without it, the emissive map still in the overlay slot.
        {
            entt::registry registry;
            const entt::entity off = ground(registry);
            registry.get<MaterialComponent>(off).soilBlend.enabled = false;
            const entt::entity plain = ground(registry);
            registry.get<MaterialComponent>(plain).soilBlend = {};
            TransformSystem::UpdateWorldTransforms(registry);
            RenderSystem::SyncResources(registry, meshes, textures);
            const auto& a = registry.get<RenderableComponent>(off);
            const auto& b = registry.get<RenderableComponent>(plain);
            CHECK_MSG(slots(a) == slots(b) && !a.soilBlended && a.emissiveMapped && b.emissiveMapped, "a block that is off is not there");
            const PushConstantData one = RenderSystem::BuildRecord(registry, off, glm::mat4(1.0f));
            const PushConstantData other = RenderSystem::BuildRecord(registry, plain, glm::mat4(1.0f));
            CHECK_MSG(std::memcmp(&one, &other, sizeof(one)) == 0, "and the record is the same, byte for byte");
        }

        entt::registry registry;
        const entt::entity first = ground(registry);
        const entt::entity second = ground(registry);
        TransformSystem::UpdateWorldTransforms(registry);
        RenderSystem::SyncResources(registry, meshes, textures);

        const uint32_t expectedWeights = textures.Acquire(weights, false, textures.GetWhiteTexture());
        const std::array<uint32_t, 5> expected{expectedWeights, textures.Acquire(soilA, true, textures.GetCheckerTexture()), textures.Acquire(soilB, true, textures.GetCheckerTexture()),
                                               textures.Acquire(soilC, true, textures.GetCheckerTexture()), textures.Acquire(soilD, true, textures.GetCheckerTexture())};
        CHECK_MSG(expectedWeights != textures.Acquire(weights, true, textures.GetWhiteTexture()), "the same file as data and as colour are two uploads, so the slot below can tell them apart");
        const RenderableComponent& renderable = registry.get<RenderableComponent>(first);
        CHECK_MSG(slots(renderable) == expected, "weight map as data, then soils A to D as colour, in binding order");
        CHECK_MSG(renderable.soilBlended && !renderable.emissiveMapped, "the block takes the overlay slot too, so the emissive map is not used");
        const PushConstantData record = RenderSystem::BuildRecord(registry, first, glm::mat4(1.0f));
        CHECK_MSG((record.flags & PushConstantData::kSoilBlend) != 0 && (record.flags & PushConstantData::kEmissiveMap) == 0 && std::bit_cast<float>(record.skinJointCount) == 8.0f,
                  "and the record says so, with the scale");

        // Two entities with the same block are one material set, and the set repeats whatever clampToEdge says, as a cut-out caster has none.
        RenderSystem::Stats stats;
        std::vector<RenderSystem::OpaqueDraw> opaque;
        std::vector<RenderSystem::TransparentDraw> blendedDraws;
        const Frustum everything = Frustum::FromMatrix(glm::orthoRH_ZO(-1000.0f, 1000.0f, -1000.0f, 1000.0f, -1000.0f, 1000.0f));
        RenderSystem::GatherDraws(registry, meshes, everything, glm::vec3(0.0f), stats, opaque, blendedDraws);
        CHECK_EQ(opaque.size(), size_t{2});
        const size_t setsBefore = textures.MaterialSetCount();
        for (const auto& draw : opaque) {
            CHECK_MSG(!draw.clampToEdge, "a soil repeats");
            textures.AcquireMaterialSet(draw.albedoTextureID, draw.normalTextureID, draw.ormTextureID, draw.overlayTextureID, draw.glossTextureID, draw.clampToEdge);
        }
        CHECK_EQ(textures.MaterialSetCount(), setsBefore + 1);
        std::vector<RenderSystem::ShadowCaster> casters;
        RenderSystem::GatherShadowCasters(registry, meshes, textures, casters);
        CHECK_EQ(casters.size(), size_t{2});
        for (const RenderSystem::ShadowCaster& caster : casters) {
            CHECK_MSG(caster.alphaCutoff == 0.0f && !caster.materialSet, "a blended ground casts solid: its weight map's alpha is not a cut-out");
        }

        // What is missing: an unnamed soil is white, a missing file the checkerboard, a missing weight map white (an even mix).
        MaterialComponent& material = registry.get<MaterialComponent>(first);
        material.soilBlend.soilAPath.clear();
        material.soilBlend.soilBPath = "assets/textures/no_such_soil.png";
        material.soilBlend.weightMapPath = "assets/textures/no_such_weights.png";
        RenderSystem::SyncResources(registry, meshes, textures);
        const auto missing = slots(registry.get<RenderableComponent>(first));
        CHECK_MSG(missing[0] == textures.GetWhiteTexture() && missing[1] == textures.GetWhiteTexture() && missing[2] == textures.GetCheckerTexture(),
                  "white for the weights and an unnamed soil, the checkerboard for a soil that is not there");

        // A skin takes the block's slots back, and the sync sees it: the signature carries it.
        material.soilBlend.weightMapPath = weights;
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK(registry.get<RenderableComponent>(first).soilBlended);
        registry.emplace<SkinnedMeshComponent>(first);
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(!registry.get<RenderableComponent>(first).soilBlended && registry.get<RenderableComponent>(first).albedoTextureID == textures.Acquire(material.albedoTexturePath, true, textures.GetCheckerTexture()),
                  "a skinned draw goes back to the material's own maps");
        registry.remove<SkinnedMeshComponent>(first);
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK(registry.get<RenderableComponent>(first).soilBlended);

        // And with no material at all nothing is left behind.
        registry.remove<MaterialComponent>(first);
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(!registry.get<RenderableComponent>(first).soilBlended && registry.get<RenderableComponent>(second).soilBlended, "the switch goes with the material");
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    f.device->GetDevice().destroyDescriptorSetLayout(layout);
}

// HK11: a mesh of several surfaces draws each with its file's own maps, so a soil block on one does nothing: the slots, the sampler and the shadow are
// those of the same entity without it. A cut-out entity keeps the cut in its shadow, and a clamped one stays clamped.
static void testASoilBlockDoesNothingToAMeshOfSeveralSurfaces(DeviceFixture& f) {
    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        MeshRegistry meshes(*f.device, f.pool);
        entt::registry registry;

        const std::string several = "tests/fixtures/lod_mid.gltf";
        const auto ground = [&](const std::string& file, bool block) {
            const entt::entity entity = registry.create();
            registry.emplace<TransformComponent>(entity);
            MeshComponent& mesh = registry.emplace<MeshComponent>(entity);
            mesh.primitiveType = "Cube";
            mesh.filePath = file;
            registry.emplace<RenderableComponent>(entity);
            MaterialComponent& material = registry.emplace<MaterialComponent>(entity);
            material.albedoTexturePath = "assets/textures/floor_tiles.png";
            material.clampToEdge = true;
            material.alphaCutoff = 0.5f;
            material.soilBlend.enabled = block;
            material.soilBlend.weightMapPath = "assets/textures/uv_grid.png";
            material.soilBlend.soilAPath = "assets/textures/spark.png";
            return entity;
        };
        const auto slots = [&](entt::entity e) {
            const RenderableComponent& r = registry.get<RenderableComponent>(e);
            return std::array<uint32_t, 5>{r.albedoTextureID, r.normalTextureID, r.ormTextureID, r.overlayTextureID, r.glossTextureID};
        };
        const entt::entity with = ground(several, true);
        const entt::entity without = ground(several, false);
        TransformSystem::UpdateWorldTransforms(registry);
        RenderSystem::SyncResources(registry, meshes, textures);

        const GpuMesh* mesh = meshes.Get(registry.get<RenderableComponent>(with).meshID);
        CHECK_MSG(mesh != nullptr && mesh->sections.size() == 2, "the model has two surfaces");
        CHECK_MSG(!registry.get<RenderableComponent>(with).soilBlended && slots(with) == slots(without), "the block takes no slot");

        RenderSystem::Stats stats;
        std::vector<RenderSystem::OpaqueDraw> opaque;
        std::vector<RenderSystem::TransparentDraw> blendedDraws;
        const Frustum everything = Frustum::FromMatrix(glm::orthoRH_ZO(-1000.0f, 1000.0f, -1000.0f, 1000.0f, -1000.0f, 1000.0f));
        RenderSystem::GatherDraws(registry, meshes, everything, glm::vec3(0.0f), stats, opaque, blendedDraws);
        CHECK_EQ(opaque.size(), size_t{2});
        for (const auto& draw : opaque) CHECK_MSG(draw.clampToEdge, "the material's sampler is kept, since no soil is sampled");

        std::vector<RenderSystem::ShadowCaster> casters;
        RenderSystem::GatherShadowCasters(registry, meshes, textures, casters);
        CHECK_EQ(casters.size(), size_t{2});
        for (const RenderSystem::ShadowCaster& caster : casters) {
            CHECK_MSG(caster.alphaCutoff == 0.5f && caster.materialSet, "a cut-out entity casts its cut, as it does without the block");
        }

        // A ground of one surface that is given a model of several hands the slots back, and takes them again when it goes back.
        const entt::entity one = ground("", true);
        TransformSystem::UpdateWorldTransforms(registry);
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(registry.get<RenderableComponent>(one).soilBlended, "a mesh of one surface is blended");
        registry.get<MeshComponent>(one).filePath = several;
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(!registry.get<RenderableComponent>(one).soilBlended && slots(one) == slots(without), "not once the model has several");
        registry.get<MeshComponent>(one).filePath.clear();
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(registry.get<RenderableComponent>(one).soilBlended, "and again once it has one");
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    f.device->GetDevice().destroyDescriptorSetLayout(layout);
}

// HK9: A DRAW THAT NAMES NO SURFACE SHADER WRITES THE RECORD IT WROTE BEFORE. The digests were taken with the gather and the record builder as they stood
// before this item (the builder only moved, out of RenderSystem.cpp's anonymous namespace), over every draw of the two reference scenes, expanded by
// section as the pass expands them. A digest covers what the material decides (colour, factors, emission, flags, probe, skin); the model matrix is
// held equal to the draw's own, since its bits come from the C library's trigonometry and differ between compilers.
static void testTheReferenceScenesWriteTheRecordsTheyWroteBefore(DeviceFixture& f) {
    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        MeshRegistry meshes(*f.device, f.pool);
        const Frustum everything = Frustum::FromMatrix(glm::orthoRH_ZO(-1000.0f, 1000.0f, -1000.0f, 1000.0f, -1000.0f, 1000.0f));

        struct Expected {
            const char* scene;
            size_t draws;
            uint64_t digest;
        };
        // The fixtures' digests were taken before the emissive map (HK12), so that they hold for HK11 too: a scene that names neither writes the records
        // it wrote, and none of bits 28 to 30 of its flags.
        for (const Expected& expected : {Expected{"assets/scenes/AllPasses.scene", 14, 0x864c097631537a82ull},
                                         Expected{"assets/scenes/MainScene.scene", 10, 0x943d9859ac52e072ull},
                                         Expected{"tests/fixtures/ibl_flat.scene", 5, 0xfb8a5b4ce1d1ba0full},
                                         Expected{"tests/fixtures/probe_box.scene", 5, 0xeb5b355d273474e1ull},
                                         Expected{"tests/fixtures/spot_shadow.scene", 4, 0x719cbee8a20d7de0ull},
                                         Expected{"tests/fixtures/sun_noshadow.scene", 4, 0xe848b332969532a9ull},
                                         Expected{"tests/fixtures/cutout.scene", 3, 0xf0e7eb2e4a9728b2ull},
                                         Expected{"tests/fixtures/skinned_caster.scene", 3, 0xea7ca7658ff186c3ull},
                                         Expected{"tests/fixtures/light2d_sprite.scene", 3, 0xd92feeddc178febcull},
                                         Expected{"tests/fixtures/light2d_standup_gloss.scene", 3, 0x5000653345dc4fecull},
                                         Expected{"tests/fixtures/sprites_displayencoded.scene", 5, 0x787222b06e9cf84cull},
                                         Expected{"tests/fixtures/skin_crowd.scene", 14, 0x8cd2d2fb52b53a39ull},
                                         Expected{"tests/fixtures/lod.scene", 7, 0x8d1aee4d8b1c516dull},
                                         Expected{"tests/fixtures/decal_ground.scene", 3, 0x2893b4b8782ad8adull}}) {
            entt::registry registry;
            const SerializationResult loaded = SceneSerializer::Deserialize(registry, expected.scene);
            CHECK_MSG(loaded.ok, std::string(expected.scene) + " loads: " + loaded.message);
            TransformSystem::UpdateWorldTransforms(registry);
            RenderSystem::SyncResources(registry, meshes, textures);

            RenderSystem::Stats stats;
            std::vector<RenderSystem::OpaqueDraw> opaque;
            std::vector<RenderSystem::TransparentDraw> blended;
            RenderSystem::GatherDraws(registry, meshes, everything, glm::vec3(0.0f), stats, opaque, blended);

            // Keyed by entity and section, so that the order a sort puts draws in is not part of the digest.
            std::map<std::pair<uint32_t, uint32_t>, PushConstantData> records;
            bool matrices = true;
            const auto add = [&](entt::entity entity, uint32_t section, const glm::mat4& matrix, const MeshMaterial* surface) {
                const PushConstantData record = RenderSystem::BuildRecord(registry, entity, matrix, surface);
                matrices = matrices && std::memcmp(&record.model, &matrix, sizeof(glm::mat4)) == 0;
                records[{entt::to_integral(entity), section}] = record;
            };
            for (const auto& draw : opaque) {
                const GpuMesh* mesh = meshes.Get(draw.meshID);
                if (mesh != nullptr && mesh->sections.size() > 1) {
                    for (uint32_t i = 0; i < mesh->sections.size(); ++i) add(draw.entity, i, draw.matrix, &mesh->sections[i].material);
                } else {
                    add(draw.entity, 0, draw.matrix, nullptr);
                }
            }
            for (const auto& draw : blended) add(draw.entity, 0, draw.matrix, nullptr);

            uint64_t digest = 1469598103934665603ull;
            const auto mix = [&](const void* bytes, size_t size) {
                const auto* at = static_cast<const unsigned char*>(bytes);
                for (size_t i = 0; i < size; ++i) digest = (digest ^ at[i]) * 1099511628211ull;
            };
            for (const auto& [key, record] : records) {
                mix(&key.first, sizeof(key.first));
                mix(&key.second, sizeof(key.second));
                mix(&record.albedoColor, sizeof(record.albedoColor));
                mix(&record.material, sizeof(record.material));
                mix(&record.emissive, sizeof(record.emissive));
                mix(&record.skinPaletteBase, sizeof(record.skinPaletteBase));
                mix(&record.skinJointCount, sizeof(record.skinJointCount));
                mix(&record.probeIndex, sizeof(record.probeIndex));
                mix(&record.flags, sizeof(record.flags));
            }
            bool newBitsClear = true;
            for (const auto& [key, record] : records) newBitsClear = newBitsClear && (record.flags & (7 << 28)) == 0;
            CHECK_MSG(newBitsClear, std::string(expected.scene) + ": no record sets bit 28, 29 or 30 of its flags, which no scene asked for");
            CHECK_MSG(matrices, std::string(expected.scene) + ": every record carries its draw's own matrix");
            std::printf("  records of %s: %zu draws, digest 0x%016llx\n", expected.scene, records.size(), static_cast<unsigned long long>(digest));
            CHECK_EQ(records.size(), expected.draws);
            CHECK_MSG(digest == expected.digest, std::string(expected.scene) + ": the records are the ones pinned before the change");
        }
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    f.device->GetDevice().destroyDescriptorSetLayout(layout);
}

static void testARefusedUploadDoesNotStealTheFallbackImage(DeviceFixture& f) {
    // An image larger than the device can make is refused, and UploadRGBA answers a
    // refusal with the CHECKERBOARD's id. ReplaceRGBA took that answer for its
    // scratch texture, moved the checker's own image under the id being replaced,
    // and left the checker's slot empty - so every later fallback to it threw
    // mid-frame. A refusal is now a refusal, and the checker still has its image.
    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        const uint32_t checker = textures.GetCheckerTexture();

        const std::array<uint8_t, 4> one = {10, 20, 30, 255};
        const uint32_t id = textures.UploadRGBA("device-test:victim", one.data(), 1, 1, false);

        const uint32_t tooWide =
            f.device->GetPhysicalDevice().getProperties().limits.maxImageDimension2D + 1;
        std::vector<uint8_t> unread(4, 0);   // refused before a pixel is read
        CHECK_MSG(!textures.ReplaceRGBA(id, unread.data(), tooWide, 1, false),
                  "an image the device cannot hold is refused");

        // The checker still has an image: a descriptor set that names it builds. A
        // slot left empty throws "Material references a texture that does not exist".
        bool built = true;
        try {
            textures.AcquireMaterialSet(checker, textures.GetCheckerTexture(), checker, checker, checker);
        } catch (const std::exception&) {
            built = false;
        }
        CHECK_MSG(built, "the fallback texture still has its image after a refused replace");
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    f.device->GetDevice().destroyDescriptorSetLayout(layout);
}

static void testAReplacedMeshKeepsItsId(DeviceFixture& f) {
    MeshRegistry meshes(*f.device, f.pool);

    MeshData cube;
    CHECK(ModelLoader::GenerateCube(1.0f, cube));
    const uint32_t id = meshes.Upload("device-test:mesh", cube);
    CHECK_MSG(id != MeshRegistry::kInvalidMesh, "a mesh uploads");
    const GpuMesh* first = meshes.Get(id);
    CHECK_MSG(first != nullptr && first->indexCount == cube.indices.size(), "with its index count");

    MeshData bigger;
    CHECK(ModelLoader::GenerateCube(2.0f, bigger));
    bigger.indices.insert(bigger.indices.end(), cube.indices.begin(), cube.indices.end());
    CHECK_MSG(meshes.Replace(id, bigger), "its geometry can be replaced");
    const GpuMesh* second = meshes.Get(id);
    CHECK_MSG(second != nullptr && second->indexCount == bigger.indices.size(),
              "behind the same id, with the new index count");
    CHECK_MSG(meshes.Find("device-test:mesh") == id, "and the key still answers to it");

    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
}

static void testAHostVisibleMeshIsWrittenWithoutWaitingOnTheQueue(DeviceFixture& f) {
    // A mesh a game rewrites while it plays - a projected shadow strip, rebuilt on every frame its light moves - went
    // through the staged path: two copies, each followed by a wait for the graphics queue to go idle, up to hundreds
    // of waits a second in a game's menu while a light followed a finger. MeshResidency::HostVisible writes it into
    // mapped memory instead. What must hold: no wait at all; the bytes in the buffers' mapped memory; a
    // Replace that puts the new geometry into NEW buffers (a frame in flight may still be reading the old ones, and
    // the shadow pass tells meshes apart by their buffer handles) and queues the old ones for the deferred destroy
    // rather than freeing them; and a default upload that still waits - the negative control, without which the
    // zeros could come from a counter that never counts.
    MeshRegistry meshes(*f.device, f.pool);   // its fallback cube is staged, so every count starts after it

    // A shadow strip's shape: five vertices, three triangles.
    const std::array<glm::vec2, 5> corners = {glm::vec2(0.0f, 0.0f), glm::vec2(0.0f, 1.0f), glm::vec2(0.5f, 0.0f),
                                              glm::vec2(1.0f, 1.0f), glm::vec2(1.0f, 0.0f)};
    MeshData strip;
    for (const glm::vec2& corner : corners) {
        Vertex v{};
        v.pos = glm::vec3(corner * glm::vec2(40.0f, 120.0f), 0.0f);
        v.normal = glm::vec3(0.0f, 0.0f, 1.0f);
        v.color = glm::vec3(1.0f);
        v.texCoord = corner;
        strip.vertices.push_back(v);
    }
    strip.indices = {0, 1, 2, 2, 1, 3, 2, 3, 4};
    strip.computeBounds();

    // What a buffer's mapping holds, byte for byte against what was handed in.
    const auto holds = [](const VulkanBuffer* buffer, const void* bytes, size_t size) {
        return buffer != nullptr && buffer->GetMappedData() != nullptr &&
               buffer->GetSize() == static_cast<vk::DeviceSize>(size) &&
               std::memcmp(buffer->GetMappedData(), bytes, size) == 0;
    };

    // Upload.
    Profiler::BeginFrame();
    const uint32_t id = meshes.Upload("device-test:strip", strip, MeshResidency::HostVisible);
    const int uploadDrains = Profiler::QueueDrains();
    CHECK_MSG(uploadDrains == 0,
              "a host-visible upload waited on the queue " + std::to_string(uploadDrains) + " time(s)");
    const GpuMesh* uploaded = meshes.Get(id);
    CHECK_MSG(uploaded != nullptr && uploaded->residency == MeshResidency::HostVisible, "the mesh is host-visible");
    CHECK_MSG(uploaded != nullptr && uploaded->vertexBuffer != nullptr && uploaded->indexBuffer != nullptr &&
                  uploaded->vertexBuffer->GetMappedData() != nullptr &&
                  uploaded->indexBuffer->GetMappedData() != nullptr,
              "both of its buffers are mapped");
    CHECK_MSG(uploaded != nullptr &&
                  holds(uploaded->vertexBuffer.get(), strip.vertices.data(), sizeof(Vertex) * strip.vertices.size()),
              "its vertex buffer holds the vertices");
    CHECK_MSG(uploaded != nullptr &&
                  holds(uploaded->indexBuffer.get(), strip.indices.data(), sizeof(uint32_t) * strip.indices.size()),
              "its index buffer holds the indices");
    CHECK_MSG(uploaded != nullptr && uploaded->indexCount == strip.indices.size(), "with its index count");

    // Replace, with the far corner moved (as a light moving past moves it) and one triangle fewer, so that the
    // index count and both ends of the bounds have to follow.
    const VulkanBuffer* oldVertex = uploaded != nullptr ? uploaded->vertexBuffer.get() : nullptr;
    const VulkanBuffer* oldIndex = uploaded != nullptr ? uploaded->indexBuffer.get() : nullptr;
    const vk::Buffer oldVertexHandle = oldVertex != nullptr ? oldVertex->GetBuffer() : vk::Buffer{};
    const vk::Buffer oldIndexHandle = oldIndex != nullptr ? oldIndex->GetBuffer() : vk::Buffer{};
    const size_t pendingBeforeReplace = f.device->PendingDestroyCount();
    const size_t slotsBeforeReplace = meshes.Size();
    const uint64_t generationBeforeReplace = meshes.Generation();

    MeshData moved = strip;
    moved.vertices[4].pos += glm::vec3(25.0f, -10.0f, 0.0f);
    moved.indices = {0, 1, 2, 2, 1, 3};
    moved.computeBounds();

    Profiler::BeginFrame();
    const bool replaced = meshes.Replace(id, moved);
    const int replaceDrains = Profiler::QueueDrains();
    CHECK_MSG(replaced, "a host-visible mesh can be replaced");
    CHECK_MSG(replaceDrains == 0,
              "a host-visible replace waited on the queue " + std::to_string(replaceDrains) + " time(s)");
    // Old and new compared as values only: the old buffers sit in the deferred-destroy queue, still alive, so
    // nothing can have been given their addresses or their handles.
    const GpuMesh* rebuilt = meshes.Get(id);
    CHECK_MSG(rebuilt != nullptr && rebuilt->vertexBuffer != nullptr && rebuilt->indexBuffer != nullptr &&
                  rebuilt->vertexBuffer.get() != oldVertex && rebuilt->indexBuffer.get() != oldIndex,
              "the new geometry is in new buffers, not written over the old ones");
    CHECK_MSG(rebuilt != nullptr && rebuilt->vertexBuffer != nullptr && rebuilt->indexBuffer != nullptr &&
                  rebuilt->vertexBuffer->GetBuffer() != oldVertexHandle &&
                  rebuilt->indexBuffer->GetBuffer() != oldIndexHandle,
              "with new handles, which the shadow pass's signature sees");
    CHECK_EQ(f.device->PendingDestroyCount(), pendingBeforeReplace + 1);   // the old pair queued, not freed
    CHECK_EQ(meshes.Size(), slotsBeforeReplace);                           // no slot spent on the way
    CHECK_EQ(meshes.Generation(), generationBeforeReplace + 1);            // so cached resolves look again
    CHECK_MSG(rebuilt != nullptr &&
                  holds(rebuilt->vertexBuffer.get(), moved.vertices.data(), sizeof(Vertex) * moved.vertices.size()),
              "the new vertex buffer holds the moved vertices");
    CHECK_MSG(rebuilt != nullptr &&
                  holds(rebuilt->indexBuffer.get(), moved.indices.data(), sizeof(uint32_t) * moved.indices.size()),
              "the new index buffer holds the shorter index list");
    CHECK_MSG(rebuilt != nullptr && rebuilt->indexCount == moved.indices.size(), "the index count follows");
    CHECK_MSG(rebuilt != nullptr && rebuilt->boundsMin == moved.boundsMin && rebuilt->boundsMax == moved.boundsMax,
              "and so do the bounds");
    CHECK_MSG(rebuilt != nullptr && rebuilt->residency == MeshResidency::HostVisible,
              "a replace keeps the mesh host-visible");

    // Invalidate hands host-visible buffers to the deferred-destroy queue as it does any others.
    const size_t pendingBeforeInvalidate = f.device->PendingDestroyCount();
    CHECK_MSG(meshes.Invalidate("device-test:strip"), "a host-visible mesh can be invalidated");
    CHECK_MSG(meshes.Find("device-test:strip") == MeshRegistry::kInvalidMesh, "and its key no longer answers");
    CHECK_EQ(f.device->PendingDestroyCount(), pendingBeforeInvalidate + 1);

    // The negative control: the same strip on the default path waits twice to upload and twice to replace.
    Profiler::BeginFrame();
    const uint32_t staged = meshes.Upload("device-test:staged-strip", strip);
    const bool stagedReplaced = meshes.Replace(staged, moved);
    const int stagedDrains = Profiler::QueueDrains();
    CHECK_MSG(stagedReplaced, "a staged mesh can be replaced");
    CHECK_MSG(stagedDrains == 4,
              "the staged path waits twice to upload and twice to replace; it waited " +
                  std::to_string(stagedDrains) + " time(s)");
    const GpuMesh* stagedMesh = meshes.Get(staged);
    CHECK_MSG(stagedMesh != nullptr && stagedMesh->residency == MeshResidency::DeviceLocal &&
                  stagedMesh->vertexBuffer != nullptr && stagedMesh->vertexBuffer->GetMappedData() == nullptr,
              "a default upload is device-local and unmapped, as every mesh was before");

    // An upload under a key already cached is that mesh as it is: no new buffers, no wait, the same residency.
    Profiler::BeginFrame();
    const uint32_t again = meshes.Upload("device-test:staged-strip", strip, MeshResidency::HostVisible);
    const int againDrains = Profiler::QueueDrains();
    CHECK_MSG(again == staged && againDrains == 0, "an upload under a cached key answers with that mesh");
    const GpuMesh* still = meshes.Get(staged);
    CHECK_MSG(still != nullptr && still->residency == MeshResidency::DeviceLocal,
              "and leaves its residency as its first upload made it");

    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
}

static void testThePipelineCacheWritesAFileAndReadsItBack(DeviceFixture& f) {
    const fs::path path = scratchRoot() / "pipeline.cache";
    std::error_code ec;
    fs::create_directories(scratchRoot(), ec);
    fs::remove(path, ec);

    {
        PipelineCache cache(*f.device, path.string());
        CHECK_MSG(static_cast<bool>(cache.Get()), "a cache is created");
        cache.Save();
    }
    CHECK_MSG(fs::exists(path, ec), "Save writes the cache to disk");
    // The 32-byte header every Vulkan pipeline cache blob starts with. file_size answers uintmax_t(-1) for a file that is
    // not there, so the error is asked for too. A driver must report what it wrote: Mesa's lavapipe 26.2.4 to 26.2.6
    // reports 20 of these 32 bytes, and fails here and below (fixed in 26.2.7).
    std::error_code savedError;
    const auto savedBytes = fs::file_size(path, savedError);
    CHECK_MSG(!savedError && savedBytes >= 32,
              "and it holds at least the header: " +
                  (savedError ? std::string("there is no file") : std::to_string(savedBytes) + " bytes"));

    {
        // The next run reads it: validated against vendor, device and driver, and
        // accepted for the same device.
        PipelineCache again(*f.device, path.string());
        CHECK_MSG(static_cast<bool>(again.Get()), "a second cache is created");
        // Get() cannot tell loading the file from starting empty - a blob the header
        // check refuses still gives a valid, empty cache - so ask how much it took.
        std::error_code sizeError;
        const auto onDisk = static_cast<size_t>(fs::file_size(path, sizeError));
        CHECK_MSG(again.LoadedBytes() == onDisk && onDisk >= 32,
                  "and it accepted the file it was handed: " + std::to_string(again.LoadedBytes()) +
                      " bytes loaded of " + std::to_string(onDisk));
    }

    // A file from another device is refused, not handed to the driver: flip a byte of
    // the vendor id in the header, and the cache starts empty. This is the negative
    // control for the check above - without it that check passes on a loader that
    // accepts everything.
    {
        std::vector<char> blob;
        {
            std::ifstream in(path, std::ios::binary);
            blob.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        if (blob.size() >= 32) {
            blob[8] = static_cast<char>(blob[8] ^ 0x5A);   // VkPipelineCacheHeaderVersionOne::vendorID
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out.write(blob.data(), static_cast<std::streamsize>(blob.size()));
        }
        PipelineCache foreign(*f.device, path.string());
        CHECK_MSG(static_cast<bool>(foreign.Get()), "a cache is still made from a file for another device");
        CHECK_MSG(foreign.LoadedBytes() == 0, "but none of that file is used");
    }
    fs::remove(path, ec);
}

static void testADeferredDestroyWaitsForTheFrameItWasQueuedOn(DeviceFixture& f) {
    // The rule that makes freeing a resource safe while earlier frames may still be
    // reading it: a deleter queued on frame N runs once frame N is complete, not
    // before. Everything that frees a GPU object mid-run (UIImageStore::Destroy,
    // texture and mesh replacement, a material set going back to its pool) rides on
    // it.
    int ran = 0;
    f.device->SetFrameNumber(100);
    f.device->DeferDestroy([&ran] { ++ran; });
    f.device->DeferDestroy([&ran] { ++ran; });
    CHECK_EQ(f.device->PendingDestroyCount(), size_t{2});

    f.device->CollectGarbage(99);
    CHECK_MSG(ran == 0, "a frame earlier than the one it was queued on frees nothing");
    f.device->CollectGarbage(100);
    CHECK_MSG(ran == 2, "the frame it was queued on frees it");
    CHECK_EQ(f.device->PendingDestroyCount(), size_t{0});

    // Queued, then flushed at shutdown without the frame ever completing.
    f.device->SetFrameNumber(200);
    f.device->DeferDestroy([&ran] { ++ran; });
    f.device->FlushDeferredDestroys();
    CHECK_MSG(ran == 3, "a flush runs what is still queued");
}

// The screen overlay's two pipelines (the picture's and the window's) are built from ScreenOverlayPipelineOptions with the
// scene-set choice the DEVICE made, and the renderer throws when any pipeline disagrees with it. Here the overlay pipeline
// is built both ways on this device: each answers the choice it was asked, and each layout builds (VulkanPipeline.cpp
// throws when a layout disagrees with renderer/SceneLimits.hpp's constants). Nothing in a pipeline's layout depends on the
// GPU, so this runs the same on every device; whether a GPU that allows only four storage buffers REFUSES the full set's
// layout is the one thing it cannot say, and only such a device (a phone) can.
static void testTheOverlayPipelineFollowsTheSceneSetTheDeviceChose(DeviceFixture& f) {
    const bool chose = f.device->UsesCompactSceneSet();
    const vk::RenderPass pass = BloomPass::MakeOverlayRenderPass(f.device->GetDevice());
    for (const bool asked : {chose, !chose}) {
        const std::string which = asked ? "the compact set" : "the full set";
        std::unique_ptr<VulkanPipeline> pipeline;
        try {
            pipeline = std::make_unique<VulkanPipeline>(
                f.device->GetDevice(), pass, "assets/shaders/screen_overlay_vert.spv",
                "assets/shaders/screen_overlay_frag.spv", ScreenOverlayPipelineOptions(vk::PipelineCache{}, asked));
        } catch (const std::exception& error) {
            CHECK_MSG(false, "the overlay pipeline built with " + which + " threw: " + error.what());
            continue;
        }
        CHECK_MSG(pipeline->UsesCompactSceneSet() == asked, "the pipeline answers the choice it was asked: " + which);
        CHECK_MSG(static_cast<bool>(pipeline->GetPipeline()) && static_cast<bool>(pipeline->GetLayout()),
                  "and was built with " + which);
    }
    f.device->GetDevice().destroyRenderPass(pass);
}

// VulkanBuffer::UploadData with an offset: what the world-space shape layer puts its overlay list after its depth-tested one with,
// in one buffer. It writes where it was asked and nowhere else, and refuses a range that is not inside the buffer without
// writing any of it - including a size so large that offset + size wraps past zero and would land at the start.
static void testAnUploadWithAnOffsetWritesThereAndRefusesPastTheEnd(DeviceFixture& f) {
    constexpr vk::DeviceSize kSize = 64;
    VulkanBuffer buffer(f.device->GetAllocator(), kSize, vk::BufferUsageFlagBits::eVertexBuffer, VMA_MEMORY_USAGE_CPU_ONLY,
                        VMA_ALLOCATION_CREATE_MAPPED_BIT);
    const std::vector<uint8_t> filler(kSize, 0xAA);
    buffer.UploadData(filler.data(), kSize);

    std::vector<uint8_t> bytes(16);
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<uint8_t>(i + 1);
    buffer.UploadData(bytes.data(), bytes.size(), 24);

    const auto* mapped = static_cast<const uint8_t*>(buffer.GetMappedData());
    CHECK_MSG(mapped != nullptr, "the buffer is mapped");
    if (mapped == nullptr) return;
    bool before = true;
    bool after = true;
    bool there = true;
    for (size_t i = 0; i < 24; ++i) before = before && mapped[i] == 0xAA;
    for (size_t i = 0; i < 16; ++i) there = there && mapped[24 + i] == static_cast<uint8_t>(i + 1);
    for (size_t i = 40; i < kSize; ++i) after = after && mapped[i] == 0xAA;
    CHECK_MSG(before && after, "nothing outside the range asked for was written");
    CHECK_MSG(there, "and the bytes are where the offset said");

    // The same call with no offset is the old call: from the start.
    buffer.UploadData(bytes.data(), 4);
    CHECK_MSG(mapped[0] == 1 && mapped[3] == 4 && mapped[4] == 0xAA, "UploadData(data, size) still writes at 0");

    const auto refused = [&](vk::DeviceSize size, vk::DeviceSize offset) {
        try {
            buffer.UploadData(bytes.data(), size, offset);
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    CHECK_MSG(refused(16, 49), "one byte past the end is refused");
    CHECK_MSG(refused(1, kSize), "a byte at the end is refused");
    CHECK_MSG(refused(0, kSize + 1), "an offset past the end is refused even for nothing");
    CHECK_MSG(refused(~vk::DeviceSize{0}, 8), "a size that would wrap offset + size is refused, not written at the start");
    CHECK_MSG(!refused(16, 48), "the last 16 bytes are fine");
    CHECK_MSG(!refused(0, kSize), "and nothing at the end is nothing, not an error");
    CHECK_MSG(mapped[48] == 1 && mapped[63] == 16, "the last 16 bytes were written");
    CHECK_MSG(mapped[4] == 0xAA, "and the refused ones wrote nothing");
}

// The settings a run can ask for (SUPERSONIC_TEST_VULKAN_1_0, SUPERSONIC_TEST_COMPACT_SCENE: DeviceFixture.hpp) are
// each checked to have taken effect before the suite starts, and ended the run if not. That check is only worth
// something if it CAN say no, so here it is asked the other way round: pretend the setting was asked for, and the
// answer must be "it did not" exactly when this run did not set it up - and "fine" when it did.
static void testTheSettingsCheckCanTellASettingThatDidNotTakeEffect(DeviceFixture& f) {
    const bool oneZero = f.context->GetApiVersion() == VK_API_VERSION_1_0;
    const bool compact = f.device->UsesCompactSceneSet();
    const bool wasOneZero = f.askedVulkanOneZero;
    const bool wasCompact = f.askedCompactScene;

    f.askedVulkanOneZero = true;
    f.askedCompactScene = wasCompact;
    const std::string oneZeroProblem = f.SettingsProblem();
    CHECK_MSG(oneZeroProblem.empty() == oneZero,
              "asking for a 1.0 instance is a problem exactly when the instance is not 1.0: " + oneZeroProblem);
    CHECK_MSG(oneZero || oneZeroProblem.find("SUPERSONIC_TEST_VULKAN_1_0") != std::string::npos,
              "and the problem names the setting: " + oneZeroProblem);

    f.askedVulkanOneZero = wasOneZero;
    f.askedCompactScene = true;
    const std::string compactProblem = f.SettingsProblem();
    CHECK_MSG(compactProblem.empty() == compact,
              "asking for the compact set is a problem exactly when the device did not choose it: " + compactProblem);
    CHECK_MSG(compact || compactProblem.find("SUPERSONIC_TEST_COMPACT_SCENE") != std::string::npos,
              "and the problem names the setting: " + compactProblem);

    f.askedVulkanOneZero = wasOneZero;
    f.askedCompactScene = wasCompact;
    CHECK_MSG(f.SettingsProblem().empty(), "and this run's own settings took effect, or it would have ended");
}

// The control for the synchronization-validation legs of `tools/check.sh validation` (SUPERSONIC_TEST_SYNC_HAZARD,
// the one switch this suite reads that the others do not). Those legs set VK_LAYER_VALIDATE_SYNC=1 and read "0 errors"
// off a run, which means something only if the layer honours the switch: a newer layer that renamed it would report
// nothing and the leg would pass exactly as the plain one does. So this mode does NOTHING ELSE than make one hazard on
// purpose (GpuHarness.hpp, ProvokeSynchronizationHazard) and require the layer to have reported it. The step runs it
// twice: with the switch on, where it must pass, and with it off, where it must FAIL saying the hazard was not
// reported (which also shows that what it reports is the synchronization validation and nothing else).
int runTheSynchronizationHazardControl(DeviceFixture& f) {
    const unsigned before = VulkanContext::ValidationErrorCount();
    Supersonic::test::ProvokeSynchronizationHazard(f);
    const unsigned reported = VulkanContext::ValidationErrorCount() - before;
    std::printf("synchronization hazard control: %u validation error(s) reported for one deliberate hazard\n", reported);
    CHECK_MSG(reported > 0,
              "synchronization validation did not report a deliberate write-after-write hazard: VK_LAYER_VALIDATE_SYNC "
              "is not set, or the validation layer in use does not honour it, so a run that sets it checks nothing");
    return ::test::summary("test_device (synchronization hazard control)", 1);
}

// VK_EXT_debug_utils is the one instance extension S28's capture labels add, and it reaches a phone's instance creation, where an
// older loader or a driver may mishandle the label calls. So it is requested only when asked (the constructor's last
// parameter: `--debug-labels`, GameManifest::debugLabels) or when the validation layers want it, and only if the loader
// offers it. And the functions are looked up, never linked, and every one is null where the extension is not on the instance.
static bool loaderOffersDebugUtils() {
    uint32_t count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> extensions(count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, extensions.data());
    extensions.resize(count);
    for (const VkExtensionProperties& extension : extensions) {
        if (std::strcmp(extension.extensionName, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0) return true;
    }
    return false;
}

static void testDebugUtilsIsRequestedOnlyWhenAskedAndOffered(DeviceFixture& f) {
    const bool offered = loaderOffersDebugUtils();
    bool underValidation = SUPERSONIC_ENABLE_VALIDATION != 0; // not const: a constant condition is a warning under MSVC (C4127)

    // Asked for: on when the loader offers it. Not asked: on only under validation, which has always requested it.
    VulkanContext asked(f.window->GetRequiredExtensions(), false, true);
    CHECK_MSG(asked.HasDebugUtils() == offered, "a request is met when the loader offers the extension, and only then");
    VulkanContext plain(f.window->GetRequiredExtensions(), false, false);
    CHECK_MSG(plain.HasDebugUtils() == (underValidation && offered) || plain.HasDebugUtils() == underValidation,
              "without the request the extension is on only because the validation layers want it");
    if (!underValidation) CHECK_MSG(!plain.HasDebugUtils(), "so a build without validation, asked for nothing, requests nothing");

    // The functions: all four non-null where the instance has the extension, all null where it does not.
    const DebugLabels::Functions with = DebugLabels::Load(asked.GetInstance(), asked.HasDebugUtils());
    if (asked.HasDebugUtils()) {
        CHECK_MSG(with.begin != nullptr && with.end != nullptr && with.insert != nullptr && with.setObjectName != nullptr,
                  "every label function is found on an instance that has the extension");
    } else {
        CHECK_MSG(with.begin == nullptr && with.end == nullptr && with.insert == nullptr && with.setObjectName == nullptr,
                  "and none is returned for an instance that has not");
    }
    const DebugLabels::Functions without = DebugLabels::Load(plain.GetInstance(), false);
    CHECK_MSG(without.begin == nullptr && without.end == nullptr && without.insert == nullptr && without.setObjectName == nullptr,
              "a loader that is told the extension is off is not asked for its functions");

    // A scope over null functions opens nothing (and over a command buffer that is not recording it cannot be tried: that every
    // region the renderer records is closed, and in order, is counted by test_gpupass).
    DebugLabels::Scope nothing(DebugLabels::Functions{}, vk::CommandBuffer{}, "never recorded");
    CHECK_MSG(!nothing.IsOpen(), "a scope over no functions does nothing, and so has nothing to close");
}


namespace {

// A flat Radiance file: every texel the one RGBE value, written uncompressed (the reader takes both forms; the first texel's bytes must not look like
// the run-length marker, which no value here does).
void writeFlatRadiance(const fs::path& path, const unsigned char rgbe[4]) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 4 +X 8\n";
    for (int texel = 0; texel < 8 * 4; ++texel) file.write(reinterpret_cast<const char*>(rgbe), 4);
}

void writeSolidPng(const fs::path& path, int width, int height, uint8_t red) {
    std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4, 0);
    for (size_t i = 0; i < pixels.size(); i += 4) { pixels[i] = red; pixels[i + 3] = 255; }
    stbi_write_png(path.generic_string().c_str(), width, height, 4, pixels.data(), width * 4);
}

void writeTextFile(const fs::path& path, const char* text) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << text;
}

} // namespace

static void testAnEditedTextureMeshAndHdriAreReadAgainAfterInvalidation(DeviceFixture& f) {
    // S31. The asset watcher's callback tells each registry a file changed; what each does with that is what makes an edit visible, and no case ran them on a
    // real file. Each leg: a file read, the same path edited and asked for again (the cached answer: an edit alone changes nothing, which is the bug
    // hot reload exists for), the path invalidated as the watcher's callback does, and asked for once more (the edited file).
    const fs::path folder = scratchRoot() / "reload";
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);

    // --- A texture, by its size: the registry's width and height are what the file said when it was read.
    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        const std::string path = (folder / "edited.png").generic_string();
        writeSolidPng(path, 2, 2, 200);
        const uint32_t first = textures.Acquire(path, true, textures.GetCheckerTexture());
        uint32_t width = 0, height = 0;
        CHECK_MSG(textures.PixelSize(first, width, height) && width == 2 && height == 2, "a PNG is read at the size the file has");

        writeSolidPng(path, 5, 3, 50);   // edited in another program
        const uint32_t cached = textures.Acquire(path, true, textures.GetCheckerTexture());
        CHECK_MSG(cached == first && textures.PixelSize(cached, width, height) && width == 2 && height == 2, "asked for again, the edit changes nothing: the path is cached");

        CHECK_MSG(textures.Invalidate(path), "the watcher's call reaches the entry the path was read under (the colour-space prefix is the registry's own)");
        const uint32_t second = textures.Acquire(path, true, textures.GetCheckerTexture());
        CHECK_MSG(textures.PixelSize(second, width, height) && width == 5 && height == 3, "and the next ask reads the edited file");
        CHECK_MSG(!textures.Invalidate((folder / "never_loaded.png").generic_string()), "a path nobody loaded is no registry's to reload");
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    f.device->GetDevice().destroyDescriptorSetLayout(layout);

    // --- A mesh, by its index count.
    {
        MeshRegistry meshes(*f.device, f.pool);
        const std::string path = (folder / "edited.obj").generic_string();
        writeTextFile(path, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
        const uint32_t first = meshes.Acquire("", path);
        const GpuMesh* mesh = meshes.Get(first);
        CHECK_MSG(mesh != nullptr && mesh->indexCount == 3, "a one-triangle OBJ is read as three indices");

        writeTextFile(path, "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\nf 1 2 3\nf 2 4 3\n");
        const uint32_t cached = meshes.Acquire("", path);
        CHECK_MSG(cached == first && meshes.Get(cached) != nullptr && meshes.Get(cached)->indexCount == 3, "asked for again, the edit changes nothing");

        CHECK_MSG(meshes.Invalidate("file:" + path), "the watcher's call names the mesh's key (\"file:\" and the path), which is how the registry keys a file");
        const uint32_t second = meshes.Acquire("", path);
        CHECK_MSG(meshes.Get(second) != nullptr && meshes.Get(second)->indexCount == 6, "and the next ask reads the edited file");
        CHECK_MSG(!meshes.Invalidate(path), "the bare path is not the key: the call the watcher makes is not that one");
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();

    // --- An HDRI, through the real renderer: the scene's sky IS the environment, so the middle of the picture is its colour.
    {
        Supersonic::test::FrameHarness harness(f, 32, 32);
        const std::string path = (folder / "edited.hdr").generic_string();
        const unsigned char red[4] = {200, 20, 20, 130};
        const unsigned char blue[4] = {20, 20, 200, 130};
        writeFlatRadiance(path, red);
        harness.Registry().ctx().insert_or_assign<EnvironmentSettings>(EnvironmentSettings{path, 1.0f});

        CameraComponent camera;
        camera.aspect = 1.0f;
        camera.nearPlane = 0.1f;
        camera.farPlane = 100.0f;
        camera.position = glm::vec3(0.0f, 0.0f, 10.0f);
        camera.front = glm::vec3(0.0f, 0.0f, -1.0f);
        camera.up = glm::vec3(0.0f, 1.0f, 0.0f);
        camera.right = glm::vec3(1.0f, 0.0f, 0.0f);

        const auto middle = [&](double& r, double& b) {
            const Supersonic::test::ImageF picture = harness.SceneHdr();
            r = Supersonic::test::RegionMean(picture, 12, 12, 20, 20, 0);
            b = Supersonic::test::RegionMean(picture, 12, 12, 20, 20, 2);
        };
        // The compact scene set (a GPU that allows few storage buffers, or SUPERSONIC_TEST_COMPACT_SCENE=1) has no sky and no lit surface, so there is no picture of the environment to read: the
        // slot is still built and invalidated there (the renderer's answers and its log line are held either way), and what is not held is the colour. The first run of the validation step's
        // compact leg found it out: the middle of the picture was black, r and b equal.
        const bool seesTheSky = !f.device->UsesCompactSceneSet();
        double r = 0.0, b = 0.0;
        Log::Clear();
        harness.Render(camera, 2);
        middle(r, b);
        bool fullSize = false;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.message.find(path + " (8x4) into a 256 cube with 5 roughness levels.") != std::string::npos) fullSize = true;
        }
        CHECK_MSG(fullSize, "a renderer nobody told otherwise bakes at the probe's sizes, and says them");
        if (seesTheSky) CHECK_MSG(r > 2.0 * b && r > 0.1, "a scene whose HDRI is red is lit, and its sky drawn, red (r " + std::to_string(r) + ", b " + std::to_string(b) + ")");

        writeFlatRadiance(path, blue);   // edited in another program
        harness.Render(camera, 2);
        middle(r, b);
        if (seesTheSky) CHECK_MSG(r > 2.0 * b, "an edit alone changes nothing: the slot was built from this path and the scene still names it (r " + std::to_string(r) + ", b " + std::to_string(b) + ")");

        Log::Clear();
        CHECK_MSG(harness.Renderer().InvalidateEnvironment(path), "the renderer says a slot held the file");
        CHECK_MSG(!harness.Renderer().InvalidateEnvironment((folder / "never_loaded.hdr").generic_string()), "and says no for a file no slot was built from");
        harness.Render(camera, 2);
        middle(r, b);
        if (seesTheSky) CHECK_MSG(b > 2.0 * r && b > 0.1, "and the next frame reads the edited file: the same sky, blue (r " + std::to_string(r) + ", b " + std::to_string(b) + ")");
        bool timed = false;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.category == "VulkanRenderer" && entry.message.find(path + " changed on disk and was read again in ") != std::string::npos) timed = true;
        }
        CHECK_MSG(timed, "and the reload says how long it took, because it is seconds of work done inside a frame");

        const unsigned char green[4] = {20, 200, 20, 130};
        Log::Clear();
        writeFlatRadiance(path, green);
        harness.Render(camera, 2);
        bool again = false;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.message.find("read again") != std::string::npos) again = true;
        }
        CHECK_MSG(!again, "and a further edit with no invalidation is not read: nothing re-reads a file by itself, the watcher's call is the one trigger");

        // A file edited into one that will not read (a tool that truncated it and had not yet written the rest, or a format the loader refuses): the slot keeps the cubes it
        // had and the scene is still lit by them. The review of S31 found it dropped to the analytic hemisphere while the log line, the comments and UPGRADING said otherwise.
        const auto channelsOfMiddle = [&](double& meanRed, double& meanGreen, double& meanBlue) {
            const Supersonic::test::ImageF picture = harness.SceneHdr();
            meanRed = Supersonic::test::RegionMean(picture, 12, 12, 20, 20, 0);
            meanGreen = Supersonic::test::RegionMean(picture, 12, 12, 20, 20, 1);
            meanBlue = Supersonic::test::RegionMean(picture, 12, 12, 20, 20, 2);
        };
        writeTextFile(path, "this is not a radiance file");
        Log::Clear();
        CHECK_MSG(harness.Renderer().InvalidateEnvironment(path), "the renderer says a slot held the garbled file too");
        harness.Render(camera, 2);
        bool kept = false;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.category == "VulkanRenderer" && entry.message.find(path + " changed on disk and was read again in ") != std::string::npos &&
                entry.message.find("the slot keeps the cubes it had") != std::string::npos) kept = true;
        }
        CHECK_MSG(kept, "a file that will not read says so, and that the slot keeps its cubes");
        double gr = 0.0, gg = 0.0, gb = 0.0;
        channelsOfMiddle(gr, gg, gb);
        if (seesTheSky) CHECK_MSG(gb > 2.0 * gr && gb > 0.1, "and the scene is still lit, and its sky still drawn, by the last cubes that read: blue, not the analytic grey (r " + std::to_string(gr) + ", b " + std::to_string(gb) + ")");

        Log::Clear();
        harness.Render(camera, 2);
        again = false;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.message.find("read again") != std::string::npos) again = true;
        }
        CHECK_MSG(!again, "the failed file is tried once: the frames after it do not read it again");

        writeFlatRadiance(path, green);   // saved again, whole this time
        CHECK_MSG(harness.Renderer().InvalidateEnvironment(path), "the next save is announced as the first was");
        harness.Render(camera, 2);
        channelsOfMiddle(gr, gg, gb);
        if (seesTheSky) CHECK_MSG(gg > 2.0 * gr && gg > 2.0 * gb && gg > 0.1, "and read: the sky is green (r " + std::to_string(gr) + ", g " + std::to_string(gg) + ", b " + std::to_string(gb) + ")");
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    fs::remove_all(folder, ec);
}

// S21 A2: in background mode an HDRI or a probe is read and convolved in a job, and arrives some frames later.

namespace {

// The bake hook's gate: a background bake runs it before it bakes, and waits there until the test opens it or the bake is cancelled, with a deadline so
// that a renderer that does neither cannot hang the suite.
struct EnvironmentGate {
    std::atomic<bool> open{false};
    std::atomic<int> entered{0};
    std::atomic<int> cancelled{0};
};

std::function<void(const std::atomic<bool>&)> holdAt(const std::shared_ptr<EnvironmentGate>& gate) {
    return [gate](const std::atomic<bool>& cancel) {
        ++gate->entered;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (!gate->open && !cancel && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (cancel) ++gate->cancelled;
    };
}

template <typename Condition>
bool waitUntil(const Condition& met, int seconds = 10) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (!met()) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

// Frames until nothing is waiting to be loaded.
bool renderUntilLoaded(Supersonic::test::FrameHarness& harness, const CameraComponent& camera) {
    return waitUntil([&] {
        harness.Render(camera, 1);
        return !harness.Renderer().EnvironmentLoadPending();
    }, 60);
}

size_t logged(const std::string& text) {
    size_t count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.message.find(text) != std::string::npos) ++count;
    }
    return count;
}

size_t loggedErrorsOfTheProbe() {
    size_t count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.category == "EnvironmentProbe" && entry.level == Log::Level::Error) ++count;
    }
    return count;
}

size_t cacheFiles(const fs::path& folder) {
    std::error_code ec;
    size_t count = 0;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() == ".ibl") ++count;
    }
    return count;
}

} // namespace

static void testAnEnvironmentLoadedInTheBackgroundArrivesLaterAsTheSynchronousOneWould(DeviceFixture& f) {
    using Loading = VulkanRenderer::EnvironmentLoading;
    const fs::path folder = scratchRoot() / "background";
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    const unsigned char red[4] = {200, 20, 20, 130};
    const unsigned char blue[4] = {20, 20, 200, 130};
    const std::string redPath = (folder / "red.hdr").generic_string();
    const std::string bluePath = (folder / "blue.hdr").generic_string();
    writeFlatRadiance(redPath, red);
    writeFlatRadiance(bluePath, blue);

    CameraComponent camera;
    camera.aspect = 1.0f;
    camera.nearPlane = 0.1f;
    camera.farPlane = 100.0f;
    camera.position = glm::vec3(0.0f, 0.0f, 10.0f);
    camera.front = glm::vec3(0.0f, 0.0f, -1.0f);
    camera.up = glm::vec3(0.0f, 1.0f, 0.0f);
    camera.right = glm::vec3(1.0f, 0.0f, 0.0f);

    const bool seesTheSky = !f.device->UsesCompactSceneSet();   // as the case above: the compact set draws no sky
    const auto isRed = [](const Supersonic::test::ImageF& picture) {
        const double r = Supersonic::test::RegionMean(picture, 12, 12, 20, 20, 0);
        const double b = Supersonic::test::RegionMean(picture, 12, 12, 20, 20, 2);
        return r > 2.0 * b && r > 0.1;
    };
    const auto isBlue = [](const Supersonic::test::ImageF& picture) {
        const double r = Supersonic::test::RegionMean(picture, 12, 12, 20, 20, 0);
        const double b = Supersonic::test::RegionMean(picture, 12, 12, 20, 20, 2);
        return b > 2.0 * r && b > 0.1;
    };
    const auto environment = [](Supersonic::test::FrameHarness& harness, const std::string& path, float intensity = 1.0f) {
        harness.Registry().ctx().insert_or_assign<EnvironmentSettings>(EnvironmentSettings{path, intensity});
    };
    // Small cubes for every renderer of this case: a panorama of one colour draws the same picture from them, and this case bakes a dozen times. At the
    // probe's own sizes it took the suite past its five minutes under AddressSanitizer.
    const EnvironmentBake::Sizes smallSizes{/*source*/ 64, /*irradiance*/ 4, /*prefiltered*/ 32, /*levels*/ 5};
    const auto small = [&smallSizes](Supersonic::test::FrameHarness& harness) { harness.Renderer().SetEnvironmentBakeSizes(smallSizes); };
    const std::string smallSaid = "(8x4) into a 32 cube with 5 roughness levels";

    // A harness in background mode whose bakes wait at `gate`.
    const auto background = [&small](Supersonic::test::FrameHarness& harness, const std::shared_ptr<EnvironmentGate>& gate, const fs::path& cache = {}) {
        small(harness);
        harness.Renderer().SetEnvironmentLoading(Loading::Background, cache);
        harness.Renderer().SetEnvironmentBakeHook(holdAt(gate));
    };

    // Without a pool Submit runs the job on the spot, and a held one would never be released.
    JobSystem::Initialize(2);
    CHECK_EQ(JobSystem::ThreadCount(), 2u);

    // What the frame that asks draws when it does the work itself.
    Supersonic::test::Image8 synchronous;
    Supersonic::test::ImageF synchronousHdr;
    {
        Supersonic::test::FrameHarness harness(f, 32, 32);
        small(harness);
        environment(harness, redPath);
        Log::Clear();
        harness.Render(camera, 2);
        CHECK_MSG(logged(smallSaid) == 1u, "the sizes it was given are the sizes it bakes on the frame thread");
        synchronous = harness.Composited();
        synchronousHdr = harness.SceneHdr();
        CHECK_MSG(!harness.Renderer().EnvironmentLoadPending(), "synchronous mode, the default, leaves nothing waiting");
    }

    // --- A first load arrives later, and is the same picture; then an edit is read again, with the old cubes lighting meanwhile.
    {
        Supersonic::test::FrameHarness harness(f, 32, 32);
        const auto gate = std::make_shared<EnvironmentGate>();
        background(harness, gate);
        const auto& slots = harness.Renderer().GetEnvironmentSlots();
        environment(harness, redPath);
        Log::Clear();
        harness.Render(camera, 2);
        CHECK_MSG(waitUntil([&] { return gate->entered == 1; }), "the bake runs as a job");
        CHECK_MSG(harness.Renderer().EnvironmentLoadPending() && !slots.HasMap(0), "while it runs the slot holds no map and a load is waiting");
        if (seesTheSky) CHECK_MSG(!isRed(harness.SceneHdr()), "and the scene is not yet red: it is lit as without an HDRI");
        CHECK_EQ(logged("Loaded " + redPath), size_t{0});

        gate->open = true;
        CHECK_MSG(renderUntilLoaded(harness, camera), "the finished bake is applied by a later frame");
        CHECK_MSG(slots.HasMap(0) && slots.Path(0) == redPath && logged("Loaded " + redPath) == 1u, "adopted once");
        CHECK_MSG(logged(smallSaid) == 1u, "and the job baked them too");
        if (seesTheSky) CHECK_MSG(isRed(harness.SceneHdr()), "and the scene is red");
        CHECK_MSG(harness.Composited().data == synchronous.data, "the picture is the synchronous one, byte for byte");
        CHECK_MSG(harness.SceneHdr().data == synchronousHdr.data, "and so is the linear one");
        CHECK_EQ(gate->entered.load(), 1);

        // Edited on disk: the old cubes light the scene until the new ones arrive.
        writeFlatRadiance(redPath, blue);
        gate->open = false;
        Log::Clear();
        CHECK(harness.Renderer().InvalidateEnvironment(redPath));
        harness.Render(camera, 2);
        CHECK_MSG(waitUntil([&] { return gate->entered == 2; }), "the re-read is a job as well");
        CHECK_MSG(slots.HasMap(0), "the slot keeps its map while it runs");
        if (seesTheSky) CHECK_MSG(isRed(harness.SceneHdr()), "and the scene is still lit by the old cubes");
        CHECK_EQ(logged("changed on disk and was read again"), size_t{0});
        gate->open = true;
        CHECK(renderUntilLoaded(harness, camera));
        CHECK_MSG(logged(redPath + " changed on disk and was read again in ") == 1u, "the line is written when the result is applied");
        if (seesTheSky) CHECK_MSG(isBlue(harness.SceneHdr()), "and the edited file lights it");
        writeFlatRadiance(redPath, red);
    }

    // --- The file changes while its first load is held: that result is not adopted.
    {
        Supersonic::test::FrameHarness harness(f, 32, 32);
        const auto gate = std::make_shared<EnvironmentGate>();
        background(harness, gate);
        const std::string path = (folder / "swapped.hdr").generic_string();
        writeFlatRadiance(path, red);
        environment(harness, path);
        Log::Clear();
        harness.Render(camera, 1);
        CHECK(waitUntil([&] { return gate->entered == 1; }));
        writeFlatRadiance(path, blue);
        CHECK_MSG(harness.Renderer().InvalidateEnvironment(path), "a path that is only being loaded is still a slot's file");
        harness.Render(camera, 1);
        CHECK_MSG(waitUntil([&] { return gate->cancelled == 1; }), "the superseded bake is told to stop");
        CHECK_MSG(waitUntil([&] { return gate->entered == 2; }), "and the file is read again");
        CHECK_EQ(logged("Loaded " + path), size_t{0});
        gate->open = true;
        CHECK(renderUntilLoaded(harness, camera));
        CHECK_MSG(logged("Loaded " + path) == 1u, "only the second result is adopted");
        CHECK_EQ(loggedErrorsOfTheProbe(), size_t{0});
        if (seesTheSky) CHECK_MSG(isBlue(harness.SceneHdr()), "it is the edited file");
    }

    // --- Another file is asked for while the first is held, and then none: neither earlier result is adopted, and only an adopted one is cached.
    {
        Supersonic::test::FrameHarness harness(f, 32, 32);
        const auto gate = std::make_shared<EnvironmentGate>();
        const fs::path cache = folder / "cache_superseded";
        background(harness, gate, cache);
        const auto& slots = harness.Renderer().GetEnvironmentSlots();
        environment(harness, redPath);
        Log::Clear();
        harness.Render(camera, 1);
        CHECK(waitUntil([&] { return gate->entered == 1; }));
        environment(harness, bluePath);
        harness.Render(camera, 1);
        CHECK_MSG(waitUntil([&] { return gate->cancelled == 1; }), "a change of path stops the first");
        CHECK(waitUntil([&] { return gate->entered == 2; }));
        gate->open = true;
        CHECK(renderUntilLoaded(harness, camera));
        JobSystem::Wait();   // the write of the cache file is a job of its own
        CHECK_MSG(logged("Loaded " + redPath) == 0u && logged("Loaded " + bluePath) == 1u, "only the file the scene asks for is adopted");
        CHECK_MSG(cacheFiles(cache) == 1u, "and only it is written to the cache");

        gate->open = false;
        environment(harness, redPath);
        harness.Render(camera, 1);
        CHECK(waitUntil([&] { return gate->entered == 3; }));
        environment(harness, "");
        harness.Render(camera, 1);
        CHECK_MSG(!harness.Renderer().EnvironmentLoadPending() && !slots.HasMap(0) && slots.Path(0).empty(), "no HDRI is the black cube at once, in both modes");
        CHECK(waitUntil([&] { return gate->cancelled == 2; }));
        gate->open = true;
        for (int frame = 0; frame < 3; ++frame) harness.Render(camera, 1);
        JobSystem::Wait();
        harness.Render(camera, 2);
        CHECK_MSG(!slots.HasMap(0) && logged("Loaded " + redPath) == 0u && cacheFiles(cache) == 1u, "and the load it replaced is not adopted");
    }

    // --- A probe switched off before its first load ends is not given it.
    const auto probeAt = [](entt::registry& registry, const std::string& path) {
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        registry.emplace<ReflectionProbeComponent>(entity).hdriPath = path;
        return entity;
    };
    const auto cubeAtOrigin = [](entt::registry& registry) {
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        registry.emplace<MeshComponent>(entity).primitiveType = "Cube";
        registry.emplace<RenderableComponent>(entity);
        registry.emplace<MaterialComponent>(entity);
        return entity;
    };
    {
        Supersonic::test::FrameHarness harness(f, 32, 32);
        const auto gate = std::make_shared<EnvironmentGate>();
        background(harness, gate);
        const auto& slots = harness.Renderer().GetEnvironmentSlots();
        entt::registry& registry = harness.Registry();
        const entt::entity probe = probeAt(registry, redPath);
        const entt::entity cube = cubeAtOrigin(registry);
        Log::Clear();
        harness.Render(camera, 1);
        CHECK(waitUntil([&] { return gate->entered == 1; }));
        CHECK_MSG(registry.get<ReflectionProbeComponent>(probe).resolvedSlot == 1 && registry.get<RenderableComponent>(cube).probeSlot == 0,
                  "a probe whose file is loading has its slot and lights nothing yet");
        Activation::SetActive(registry, probe, false);
        harness.Render(camera, 1);
        CHECK_MSG(!harness.Renderer().EnvironmentLoadPending(), "a slot no probe claims waits for nothing");
        CHECK(waitUntil([&] { return gate->cancelled == 1; }));
        gate->open = true;
        for (int frame = 0; frame < 3; ++frame) harness.Render(camera, 1);
        JobSystem::Wait();
        harness.Render(camera, 2);
        CHECK_MSG(!slots.HasMap(1) && slots.Path(1).empty() && logged("Loaded " + redPath) == 0u, "and the result of a probe that is gone is not adopted");
    }

    // --- A slot handed to another probe holds the old cubes while it loads, and the new probe is not placed until they are its own.
    {
        Supersonic::test::FrameHarness harness(f, 32, 32);
        const auto gate = std::make_shared<EnvironmentGate>();
        background(harness, gate);
        const auto& slots = harness.Renderer().GetEnvironmentSlots();
        entt::registry& registry = harness.Registry();
        const entt::entity first = probeAt(registry, redPath);
        const entt::entity second = probeAt(registry, bluePath);
        const entt::entity cube = cubeAtOrigin(registry);
        Activation::SetActive(registry, second, false);
        gate->open = true;
        CHECK(renderUntilLoaded(harness, camera));
        CHECK_MSG(registry.get<RenderableComponent>(cube).probeSlot == 1 && slots.Path(1) == redPath, "the first probe lights the cube");

        gate->open = false;
        Activation::SetActive(registry, first, false);
        Activation::SetActive(registry, second, true);
        harness.Render(camera, 1);
        CHECK(waitUntil([&] { return gate->entered == 2; }));
        CHECK_MSG(registry.get<ReflectionProbeComponent>(second).resolvedSlot == 1 && slots.HasMap(1) && slots.Path(1) == redPath,
                  "the second probe has the slot, which still holds the first's cubes");
        CHECK_MSG(registry.get<RenderableComponent>(cube).probeSlot == 0, "and is not placed: the room would be lit by another room's environment");
        gate->open = true;
        CHECK(renderUntilLoaded(harness, camera));
        harness.Render(camera, 1);
        CHECK_MSG(registry.get<RenderableComponent>(cube).probeSlot == 1 && slots.Path(1) == bluePath, "until its own arrive");

        gate->open = false;
        CHECK(harness.Renderer().InvalidateEnvironment(bluePath));
        harness.Render(camera, 1);
        CHECK(waitUntil([&] { return gate->entered == 3; }));
        CHECK_MSG(registry.get<RenderableComponent>(cube).probeSlot == 1, "a re-read of the probe's own file is still placed, with the old cubes");
        gate->open = true;
        CHECK(renderUntilLoaded(harness, camera));
    }

    // --- A renderer destroyed while a bake is held: it cancels it and does not wait for it.
    {
        const auto gate = std::make_shared<EnvironmentGate>();
        {
            Supersonic::test::FrameHarness harness(f, 32, 32);
            background(harness, gate);
            environment(harness, redPath);
            harness.Render(camera, 1);
            CHECK(waitUntil([&] { return gate->entered == 1; }));
        }
        CHECK_MSG(waitUntil([&] { return gate->cancelled == 1; }, 5), "the renderer's destructor cancelled it");
        gate->open = true;
    }

    // --- A job that throws is recorded as no map, once.
    {
        Supersonic::test::FrameHarness harness(f, 32, 32);
        const auto calls = std::make_shared<std::atomic<int>>(0);
        harness.Renderer().SetEnvironmentLoading(Loading::Background, {});
        harness.Renderer().SetEnvironmentBakeHook([calls](const std::atomic<bool>&) {
            ++*calls;
            throw std::runtime_error("the bake failed on purpose");
        });
        const auto& slots = harness.Renderer().GetEnvironmentSlots();
        environment(harness, redPath);
        Log::Clear();
        CHECK(renderUntilLoaded(harness, camera));
        for (int frame = 0; frame < 4; ++frame) harness.Render(camera, 1);
        CHECK_MSG(!slots.HasMap(0) && slots.Path(0) == redPath && *calls == 1, "recorded as tried, with no map, and not started again");
        CHECK_MSG(logged("the bake failed on purpose") >= 1u && loggedErrorsOfTheProbe() == 1u, "and said so once");
    }

    // --- A bake that FINISHED and was superseded before any frame applied it: its cubes are thrown away, and nothing of it is written. A load stopped while it
    // is held never has cubes to write, so only a finished one can show that what is cached is what was adopted.
    {
        const fs::path cache = folder / "cache_finished";
        Supersonic::test::FrameHarness harness(f, 32, 32);
        const auto gate = std::make_shared<EnvironmentGate>();
        background(harness, gate, cache);
        const auto& slots = harness.Renderer().GetEnvironmentSlots();
        environment(harness, redPath);
        Log::Clear();
        harness.Render(camera, 1);
        CHECK(waitUntil([&] { return gate->entered == 1; }));
        gate->open = true;
        JobSystem::Wait();   // the bake is done; no frame has applied it
        environment(harness, bluePath);
        harness.Render(camera, 1);
        CHECK_MSG(logged("Loaded " + redPath) == 0u && !slots.HasMap(0), "the finished result of a file the scene no longer names is dropped");
        CHECK(renderUntilLoaded(harness, camera));
        CHECK_MSG(slots.Path(0) == bluePath && slots.HasMap(0), "and the one it does name arrives");
        JobSystem::Wait();   // the write of the cache file is a job of its own

        std::ifstream blueFile(bluePath, std::ios::binary);
        const std::string blueBytes((std::istreambuf_iterator<char>(blueFile)), std::istreambuf_iterator<char>());
        EnvironmentBake::Baked kept;
        CHECK_MSG(cacheFiles(cache) == 1u, "one file is written, not one for each bake that finished: " + std::to_string(cacheFiles(cache)));
        CHECK_MSG(EnvironmentCache::Load(cache, EnvironmentCache::Key(blueBytes, 1.0f, smallSizes), smallSizes, kept),
                  "and it is the one that was adopted");
    }

    // --- The disk cache, through the renderer.
    {
        const fs::path cache = folder / "cache";
        {
            Supersonic::test::FrameHarness harness(f, 32, 32);
            small(harness);
            harness.Renderer().SetEnvironmentLoading(Loading::Background, cache);
            environment(harness, redPath);
            Log::Clear();
            CHECK(renderUntilLoaded(harness, camera));
            JobSystem::Wait();
            CHECK_MSG(cacheFiles(cache) == 1u && logged("from the cache") == 0u, "the first load computes and then writes");
        }
        std::error_code ignored;
        fs::file_time_type written{};
        for (fs::directory_iterator it(cache, ignored), end; !ignored && it != end; it.increment(ignored)) written = fs::last_write_time(it->path(), ignored);
        {
            Supersonic::test::FrameHarness harness(f, 32, 32);
            small(harness);
            harness.Renderer().SetEnvironmentLoading(Loading::Background, cache);
            environment(harness, redPath);
            Log::Clear();
            CHECK(renderUntilLoaded(harness, camera));
            JobSystem::Wait();
            CHECK_MSG(logged("from the cache") == 1u && logged("Loaded " + redPath) == 1u, "the second reads it back");
            CHECK_MSG(harness.Composited().data == synchronous.data && harness.SceneHdr().data == synchronousHdr.data,
                      "and draws what the computed one drew, byte for byte");
            for (fs::directory_iterator it(cache, ignored), end; !ignored && it != end; it.increment(ignored)) {
                CHECK_MSG(fs::last_write_time(it->path(), ignored) == written, "what came from the cache is not written again");
            }
        }
        // A load that has finished is not installed by the frame that asks for something else: a frame asks before it applies. The wait on the pool makes sure
        // that the job (which reads the cache) has finished, and no frame has applied it.
        {
            Supersonic::test::FrameHarness harness(f, 32, 32);
            const auto gate = std::make_shared<EnvironmentGate>();
            background(harness, gate, cache);
            const auto& slots = harness.Renderer().GetEnvironmentSlots();
            environment(harness, redPath);
            harness.Render(camera, 1);
            CHECK(waitUntil([&] { return gate->entered == 1; }));
            gate->open = true;
            JobSystem::Wait();
            environment(harness, bluePath);
            Log::Clear();
            harness.Render(camera, 1);
            CHECK_MSG(logged("Loaded " + redPath) == 0u && !slots.HasMap(0), "the finished result of the file the scene no longer names is dropped");
            CHECK(renderUntilLoaded(harness, camera));
            CHECK_MSG(slots.Path(0) == bluePath && slots.HasMap(0), "and the one it does name arrives");
            JobSystem::Wait();
        }
    }

    JobSystem::Shutdown();
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    fs::remove_all(folder, ec);
}

// S21 and X4: the bake a SceneManager::Prepare asked for is the one the renderer adopts, in both loading modes, and it is not made twice.
static void testAnEnvironmentBakedAheadIsAdoptedAndNotBakedAgain(DeviceFixture& f) {
    using Loading = VulkanRenderer::EnvironmentLoading;
    const fs::path folder = scratchRoot() / "ahead";
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    const unsigned char red[4] = {200, 20, 20, 130};
    const std::string redPath = (folder / "red.hdr").generic_string();
    const std::string absentPath = (folder / "absent.hdr").generic_string();
    const fs::path baked = folder / "ibl";
    writeFlatRadiance(redPath, red);

    CameraComponent camera;
    camera.aspect = 1.0f;
    camera.nearPlane = 0.1f;
    camera.farPlane = 100.0f;
    camera.position = glm::vec3(0.0f, 0.0f, 10.0f);
    camera.front = glm::vec3(0.0f, 0.0f, -1.0f);
    camera.up = glm::vec3(0.0f, 1.0f, 0.0f);
    camera.right = glm::vec3(1.0f, 0.0f, 0.0f);

    const EnvironmentBake::Sizes smallSizes{/*source*/ 64, /*irradiance*/ 4, /*prefiltered*/ 32, /*levels*/ 5};
    AssetPrefetch& cache = AssetPrefetch::Get();
    cache.ResetForTest();
    JobSystem::Initialize(2);

    Supersonic::test::Image8 plain;
    {
        Supersonic::test::FrameHarness harness(f, 32, 32);
        harness.Renderer().SetEnvironmentBakeSizes(smallSizes);
        harness.Registry().ctx().insert_or_assign<EnvironmentSettings>(EnvironmentSettings{redPath, 1.0f});
        harness.Render(camera, 2);
        plain = harness.Composited();
    }

    for (const Loading mode : {Loading::Synchronous, Loading::Background}) {
        const bool background = mode == Loading::Background;
        cache.ResetForTest();
        cache.SetEnabled(true);
        if (background) cache.SetEnvironmentCacheFolder(baked);
        // The real bake, behind a gate, so that the renderer is met with a worker still on it.
        const auto gate = std::make_shared<EnvironmentGate>();
        PrefetchDecoders decoders;
        decoders.environment = [gate](const std::string& path, float intensity, const EnvironmentBake::Sizes& sizes, const std::atomic<bool>& cancel,
                                      const fs::path& cacheFolder, EnvironmentBake::Baked& out) {
            holdAt(gate)(cancel);
            out = EnvironmentBake::Bake(path, intensity, sizes, true, &cancel, cacheFolder);
            return out.ok;
        };
        cache.SetDecoders(decoders);
        CHECK(cache.RequestEnvironment(redPath, 1.0f, smallSizes));
        CHECK(waitUntil([&] { return gate->entered == 1; }));

        const auto own = std::make_shared<EnvironmentGate>();   // the renderer's own bakes
        own->open = true;
        Supersonic::test::FrameHarness harness(f, 32, 32);
        harness.Renderer().SetEnvironmentBakeSizes(smallSizes);
        harness.Renderer().SetEnvironmentLoading(mode, background ? baked : fs::path{});
        harness.Renderer().SetEnvironmentBakeHook(holdAt(own));
        harness.Registry().ctx().insert_or_assign<EnvironmentSettings>(EnvironmentSettings{redPath, 1.0f});
        const auto& slots = harness.Renderer().GetEnvironmentSlots();
        Log::Clear();
        if (background) {
            harness.Render(camera, 2);
            CHECK_MSG(harness.Renderer().EnvironmentLoadPending() && !slots.HasMap(0) && own->entered == 0, "while the bake ahead runs, the slot waits for it and starts none of its own");
            gate->open = true;
            CHECK(renderUntilLoaded(harness, camera));
        } else {
            std::thread opener([gate] {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                gate->open = true;
            });
            harness.Render(camera, 2);
            opener.join();
        }
        CHECK_MSG(slots.HasMap(0) && slots.Path(0) == redPath && logged("Loaded " + redPath) == 1u, "the slot holds it, adopted once");
        CHECK_MSG(cache.StateOf(PrefetchKind::Environment, AssetPrefetch::EnvironmentKey(redPath, 1.0f, smallSizes)) == PrefetchState::Installed && cache.GetCounts().hits == 1u,
                  "taken from the decode cache");
        CHECK_MSG(own->entered == 0, "and the renderer baked nothing");
        CHECK_MSG(harness.Composited().data == plain.data, "and the picture is the one a renderer that bakes its own draws");
        if (background) CHECK_MSG(waitUntil([&] { return cacheFiles(baked) == 1u; }), "what was adopted is kept on disk, as a bake of the renderer's own is");
    }

    // A bake ahead that failed is not waited for and not believed: the renderer loads for itself and says why.
    {
        cache.ResetForTest();
        cache.SetEnabled(true);
        CHECK(cache.RequestEnvironment(absentPath, 1.0f, smallSizes));
        JobSystem::Wait();
        const auto own = std::make_shared<EnvironmentGate>();
        own->open = true;
        Supersonic::test::FrameHarness harness(f, 32, 32);
        harness.Renderer().SetEnvironmentBakeSizes(smallSizes);
        harness.Renderer().SetEnvironmentLoading(Loading::Background, {});
        harness.Renderer().SetEnvironmentBakeHook(holdAt(own));
        harness.Registry().ctx().insert_or_assign<EnvironmentSettings>(EnvironmentSettings{absentPath, 1.0f});
        Log::Clear();
        harness.Render(camera, 1);
        CHECK(renderUntilLoaded(harness, camera));
        CHECK_MSG(own->entered == 1 && !harness.Renderer().GetEnvironmentSlots().HasMap(0) && loggedErrorsOfTheProbe() == 1u, "its own load, and its own error");
    }

    cache.ResetForTest();
    JobSystem::Shutdown();
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    fs::remove_all(folder, ec);
}

// X4, step 3 and 4: what a worker decoded ahead of the request is installed by the registries as what they read on the main thread is, and a failure is the registry's own.
static void testAPrefetchedPictureAndModelAreInstalledAsThoseReadOnTheMainThreadAre(DeviceFixture& f) {
    const fs::path folder = scratchRoot() / "prefetch";
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    const std::string picture = (folder / "wall.png").generic_string();
    const std::string absent = (folder / "gone.png").generic_string();
    const std::string model = "assets/models/embedded_textures.glb";
    writeSolidPng(picture, 5, 3, 90);

    AssetPrefetch& cache = AssetPrefetch::Get();
    cache.ResetForTest();
    const auto loadLine = [](const std::string& path) {
        std::string line;
        for (const Log::Entry& entry : Log::Snapshot()) {
            if (entry.category == "TextureRegistry" && entry.message.find("Loaded " + path) != std::string::npos) line = entry.message;
        }
        return line;
    };
    const auto errorsAbout = [](const std::string& needle) {
        int count = 0;
        for (const Log::Entry& entry : Log::Snapshot()) count += entry.level == Log::Level::Error && entry.message.find(needle) != std::string::npos ? 1 : 0;
        return count;
    };

    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    std::string plainLine;
    uint32_t plainWidth = 0, plainHeight = 0;
    uint32_t plainIndexCount = 0;
    size_t plainSections = 0;
    {
        // The registries as they were: the cache is off.
        TextureRegistry textures(*f.device, f.pool, layout);
        MeshRegistry meshes(*f.device, f.pool);
        Log::Clear();
        const uint32_t id = textures.Acquire(picture, true, textures.GetCheckerTexture());
        CHECK(textures.PixelSize(id, plainWidth, plainHeight));
        plainLine = loadLine(picture);
        const uint32_t meshId = meshes.Acquire("", model);
        const GpuMesh* mesh = meshes.Get(meshId);
        CHECK_MSG(mesh != nullptr && mesh->indexCount > 0, "the model is read by the registry as it always was");
        if (mesh) { plainIndexCount = mesh->indexCount; plainSections = mesh->sections.size(); }
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    CHECK_MSG(!plainLine.empty(), "the registry says what it loaded");

    JobSystem::Initialize(2);
    cache.SetEnabled(true);
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        MeshRegistry meshes(*f.device, f.pool);
        CHECK(cache.RequestTexture(picture, true));
        CHECK(cache.RequestMesh(model));
        CHECK(cache.RequestTexture(absent, true));
        Log::Clear();
        const size_t before = textures.Size();
        const uint32_t id = textures.Acquire(picture, true, textures.GetCheckerTexture());
        uint32_t width = 0, height = 0;
        CHECK_MSG(textures.PixelSize(id, width, height) && width == plainWidth && height == plainHeight && textures.Size() == before + 1, "the same picture, one upload");
        CHECK_MSG(loadLine(picture) == plainLine, "and the same line in the log: " + loadLine(picture));
        CHECK_MSG(cache.StateOf(PrefetchKind::Texture, AssetPrefetch::TextureKey(picture, true)) == PrefetchState::Installed, "the entry was the one the registry took");

        const uint32_t meshId = meshes.Acquire("", model);
        const GpuMesh* mesh = meshes.Get(meshId);
        CHECK_MSG(mesh != nullptr && mesh->indexCount == plainIndexCount && mesh->sections.size() == plainSections, "the model is the same mesh with the same sections");
        CHECK_MSG(cache.StateOf(PrefetchKind::Mesh, AssetPrefetch::MeshKey(model)) == PrefetchState::Installed, "from the cache");

        // A decode that failed on the worker is the registry's own failure: it logs it, caches the CALLER'S fallback against the key, and does not retry.
        Log::Clear();
        const uint32_t fallback = textures.GetCheckerTexture();
        cache.WaitFor(PrefetchKind::Texture, AssetPrefetch::TextureKey(absent, true));   // the worker may still be on it
        CHECK(cache.StateOf(PrefetchKind::Texture, AssetPrefetch::TextureKey(absent, true)) == PrefetchState::Failed);
        CHECK_MSG(textures.Acquire(absent, true, fallback) == fallback, "a picture that did not decode is the fallback");
        CHECK_MSG(textures.Acquire(absent, true, fallback) == fallback && errorsAbout("Could not load") == 1, "said once and cached, as it always was");

        // A decode of bytes that have since changed is dropped by the invalidate that announces the change.
        writeSolidPng(picture, 4, 4, 10);
        CHECK(cache.RequestTexture(picture, true));   // Installed -> a new decode, of the edited file
        JobSystem::Wait();                             // finished reading it, so the next write cannot tear it
        writeSolidPng(picture, 6, 2, 10);              // edited again before it was taken
        CHECK_MSG(textures.Invalidate(picture), "the watcher's call reaches the entry");
        CHECK_MSG(cache.StateOf(PrefetchKind::Texture, AssetPrefetch::TextureKey(picture, true)) == PrefetchState::None, "and drops the decode of the old bytes");
        const uint32_t again = textures.Acquire(picture, true, fallback);
        CHECK_MSG(textures.PixelSize(again, width, height) && width == 6 && height == 2, "so the next ask reads the file as it is now");

        // The same for a model: the registry's Invalidate drops the parse of the old bytes from the cache, whether or not it holds the model.
        CHECK(cache.RequestMesh(model));   // Installed -> a new parse
        JobSystem::Wait();
        CHECK_MSG(cache.StateOf(PrefetchKind::Mesh, AssetPrefetch::MeshKey(model)) == PrefetchState::Ready, "a model asked for again is parsed again");
        CHECK_MSG(meshes.Invalidate(AssetPrefetch::MeshKey(model)), "the watcher's call reaches the model");
        CHECK_MSG(cache.StateOf(PrefetchKind::Mesh, AssetPrefetch::MeshKey(model)) == PrefetchState::None, "and drops the parse of the old bytes");
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();

    // The budget: PrewarmStep asks the registries (through installers like the app's) for what is Ready, so many uploads a call and no more.
    cache.ResetForTest();
    cache.SetEnabled(true);
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        MeshRegistry meshes(*f.device, f.pool);
        cache.SetInstaller(PrefetchKind::Mesh, [&meshes](const PrefetchEntryInfo& entry) { meshes.Acquire("", entry.path); });
        cache.SetInstaller(PrefetchKind::Texture, [&textures](const PrefetchEntryInfo& entry) { textures.Prewarm(entry.path, entry.srgb); });   // the app's installer
        const std::string second = (folder / "floor.png").generic_string();
        writeSolidPng(second, 2, 2, 40);
        CHECK(cache.RequestTexture(picture, true));
        CHECK(cache.RequestTexture(second, false));
        CHECK(cache.RequestMesh(model));
        JobSystem::Wait();
        SceneManager manager;
        const size_t before = textures.Size();
        CHECK_EQ(manager.PrewarmStep(2), size_t{2});
        CHECK_MSG(meshes.Get(meshes.Acquire("", model)) != nullptr && textures.Size() == before + 1,
                  "two uploads: the model first, then the first picture asked for");
        CHECK_EQ(manager.PrewarmStep(5), size_t{1});
        CHECK_MSG(textures.Size() == before + 2, "and the third on the next call");
        CHECK_EQ(manager.PrewarmStep(5), size_t{0});
        cache.SetInstaller(PrefetchKind::Mesh, nullptr);
        cache.SetInstaller(PrefetchKind::Texture, nullptr);
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    f.device->GetDevice().destroyDescriptorSetLayout(layout);
    JobSystem::Shutdown();
    cache.ResetForTest();
    fs::remove_all(folder, ec);
}

// X4, review pass finding 6. A prefetched picture the DEVICE refuses (wider than maxImageDimension2D) is a failure, and a failure is cached against the key with the fallback of the
// consumer that asked: a normal map's flat normal, an ORM's neutral, an albedo's checker. The app's first installer asked for every picture with the checker, so a run with the cache on
// cached the checker where a run with it off cached the flat normal, and drew another picture. The installer is Prewarm now, which leaves a refused picture to the consumer's own Acquire.
static void testAPrefetchedPictureTheDeviceRefusesKeepsTheConsumersOwnFallback(DeviceFixture& f) {
    const fs::path folder = scratchRoot() / "prefetch_refused";
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    const uint32_t tooWide = f.device->GetPhysicalDevice().getProperties().limits.maxImageDimension2D + 1;
    const std::string wide = (folder / "wide_normal.png").generic_string();
    writeSolidPng(wide, static_cast<int>(tooWide), 1, 128);
    const auto errorsAbout = [](const std::string& needle) {
        int count = 0;
        for (const Log::Entry& entry : Log::Snapshot()) count += entry.level == Log::Level::Error && entry.message.find(needle) != std::string::npos ? 1 : 0;
        return count;
    };

    AssetPrefetch& cache = AssetPrefetch::Get();
    cache.ResetForTest();
    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    int plainErrors = 0;
    {
        // The cache is off: the registry reads the file itself, says why it cannot use it and answers with the caller's fallback, which it keeps for the key.
        TextureRegistry textures(*f.device, f.pool, layout);
        Log::Clear();
        CHECK_MSG(textures.Acquire(wide, false, textures.GetFlatNormalTexture()) == textures.GetFlatNormalTexture(), "cache off: a normal map the device cannot hold is the flat normal");
        CHECK_MSG(textures.Acquire(wide, false, textures.GetCheckerTexture()) == textures.GetFlatNormalTexture(), "and the first asker's fallback is the one kept for the key");
        plainErrors = errorsAbout(wide);
        CHECK_EQ(plainErrors, 1);
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();

    JobSystem::Initialize(2);
    cache.SetEnabled(true);
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        cache.SetInstaller(PrefetchKind::Texture, [&textures](const PrefetchEntryInfo& entry) { textures.Prewarm(entry.path, entry.srgb); });   // the app's installer
        CHECK(cache.RequestTexture(wide, false));
        cache.WaitFor(PrefetchKind::Texture, AssetPrefetch::TextureKey(wide, false));
        CHECK_MSG(cache.StateOf(PrefetchKind::Texture, AssetPrefetch::TextureKey(wide, false)) == PrefetchState::Ready, "the worker decoded it: the device's limit is not the decoder's");
        const size_t before = textures.Size();
        Log::Clear();
        SceneManager manager;
        manager.PrewarmStep(8);
        CHECK_MSG(textures.Size() == before && errorsAbout(wide) == 0, "the prewarm uploaded nothing for it and said nothing: the consumer's Acquire is the one that decides");
        CHECK_MSG(textures.Acquire(wide, false, textures.GetFlatNormalTexture()) == textures.GetFlatNormalTexture(), "cache on: the same normal map is the same flat normal, not the checker");
        CHECK_MSG(textures.Acquire(wide, false, textures.GetCheckerTexture()) == textures.GetFlatNormalTexture(), "and the first asker's fallback is the one kept, as with the cache off");
        CHECK_MSG(errorsAbout(wide) == plainErrors, "with the same one line in the log: " + std::to_string(errorsAbout(wide)));

        // What Prewarm ANSWERS (the app's installer ignores it, so the answers are held here, by the review pass's mutants): false for a picture nobody asked the cache for (a prewarm
        // reads no file itself), true for a ready one it uploaded, false for a key the registry already holds although the cache has a ready entry for it.
        const std::string small = (folder / "small.png").generic_string();
        writeSolidPng(small, 2, 2, 90);
        const size_t held = textures.Size();
        CHECK_MSG(!textures.Prewarm(small, true) && textures.Size() == held, "a picture the cache was never asked for is not uploaded by a prewarm, which reads no file itself");
        CHECK(cache.RequestTexture(small, true));
        cache.WaitFor(PrefetchKind::Texture, AssetPrefetch::TextureKey(small, true));
        CHECK_MSG(textures.Prewarm(small, true) && textures.Size() == held + 1, "a ready one is uploaded and the answer is true");
        CHECK(cache.RequestTexture(small, true));
        cache.WaitFor(PrefetchKind::Texture, AssetPrefetch::TextureKey(small, true));
        CHECK_MSG(!textures.Prewarm(small, true) && textures.Size() == held + 1, "a key the registry holds is not uploaded twice, though the cache has a ready entry for it");
        cache.SetInstaller(PrefetchKind::Texture, nullptr);
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    f.device->GetDevice().destroyDescriptorSetLayout(layout);
    JobSystem::Shutdown();
    cache.ResetForTest();
    fs::remove_all(folder, ec);
}

// HK6 step 8: the scene stage's samplers and sampled images against what this GPU allows, printed so the next consumer of a binding sees the margin.
static void testTheSceneStagesBudgetFitsThisGpu(DeviceFixture& f) {
    const vk::PhysicalDeviceLimits limits = f.device->GetPhysicalDevice().getProperties().limits;
    std::cout << "test_device: the scene stage uses " << kSceneFragmentSampledImages << " sampled images of "
              << limits.maxPerStageDescriptorSampledImages << " a stage and " << kSceneFragmentSamplers << " samplers of "
              << limits.maxPerStageDescriptorSamplers << std::endl;
    CHECK(limits.maxPerStageDescriptorSampledImages >= kSceneFragmentSampledImages);
    CHECK(limits.maxPerStageDescriptorSamplers >= kSceneFragmentSamplers);
}

// HK3. A level's file is resolved to a mesh id with its surfaces' textures, levels are sorted by distance, one that does not load is refused, one with another rig
// is ignored on a rigged unit unless it is drawn unskinned, and both gathers draw the mesh of the level Lod::Update chose from the camera's distance: three units at
// three distances, three meshes. Without a level (before the choice, or with the component gone) the entity's own mesh is drawn, as it always was.
static void testALevelOfDetailIsResolvedAndBothGathersDrawTheMeshForTheDistance(DeviceFixture& f) {
    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        MeshRegistry meshes(*f.device, f.pool);
        AnimationLibrary rigs;
        entt::registry registry;

        const std::string high = "tests/fixtures/lod_high.gltf", mid = "tests/fixtures/lod_mid.gltf", low = "tests/fixtures/lod_low.gltf";
        const auto unit = [&](float x, const std::string& mesh, std::vector<LodLevel> levels) {
            const entt::entity e = registry.create();
            registry.emplace<WorldTransformComponent>(e).matrix = glm::translate(glm::mat4(1.0f), glm::vec3(x, 0.0f, 0.0f));
            registry.emplace<MeshComponent>(e).filePath = mesh;
            registry.emplace<RenderableComponent>(e);
            registry.emplace<LodComponent>(e).levels = std::move(levels);
            return e;
        };
        // Authored out of order on purpose: the resolver sorts them.
        const std::vector<LodLevel> twoLevels = {{low, 12.0f, false}, {mid, 8.0f, false}};
        const entt::entity near = unit(5.0f, high, twoLevels);
        const entt::entity middle = unit(10.0f, high, twoLevels);
        const entt::entity far = unit(15.0f, high, twoLevels);
        const entt::entity pane = unit(10.5f, high, twoLevels);
        registry.emplace<MaterialComponent>(pane).transparent = true;
        const entt::entity broken = unit(20.0f, high, {{"tests/fixtures/there_is_no_such.gltf", 1.0f, false}, {"", 2.0f, false}, {mid, 3.0f, false}});
        const entt::entity rigged = unit(25.0f, "assets/models/bender.gltf",
                                         {{"tests/fixtures/crowd_rig.gltf", 1.0f, false}, {mid, 2.0f, false}, {"tests/fixtures/crowd_rig.gltf", 3.0f, true},
                                          {"assets/models/bender_u16.gltf", 4.0f, false}});
        registry.emplace<SkinnedMeshComponent>(rigged).jointMatrices.assign(2, glm::mat4(1.0f));

        RenderSystem::SyncResources(registry, meshes, textures, &rigs);

        const uint32_t highId = meshes.Acquire("", high), midId = meshes.Acquire("", mid), lowId = meshes.Acquire("", low);
        CHECK_MSG(highId != meshes.GetCubeMesh() && midId != meshes.GetCubeMesh() && lowId != meshes.GetCubeMesh() && highId != midId && midId != lowId,
                  "the three fixture models load, as three meshes");
        const auto levelsOf = [&](entt::entity e) {
            const auto* state = registry.try_get<LodStateComponent>(e);
            std::vector<std::pair<uint32_t, float>> out;
            if (state != nullptr) {
                for (const auto& level : state->levels) out.push_back({level.meshID, level.distance});
            }
            return out;
        };
        CHECK_MSG((levelsOf(near) == std::vector<std::pair<uint32_t, float>>{{midId, 8.0f}, {lowId, 12.0f}}), "the levels resolve, nearest first");
        CHECK_MSG((levelsOf(broken) == std::vector<std::pair<uint32_t, float>>{{midId, 3.0f}}), "a file that does not load and an empty path are no level");
        const auto riggedLevels = levelsOf(rigged);
        CHECK_MSG(riggedLevels.size() == 2 && riggedLevels[0].second == 3.0f && riggedLevels[1].second == 4.0f,
                  "another rig and a mesh with no rig are ignored; the same rig is used, and an unskinned one whatever its rig: " + std::to_string(riggedLevels.size()));
        const GpuMesh* gpuMid = meshes.Get(midId);
        CHECK_MSG(gpuMid != nullptr && gpuMid->sections.size() == 2 && gpuMid->sectionTextureGeneration == textures.Generation(),
                  "a level's surfaces have their textures resolved, though no entity's own mesh is it");

        const glm::vec3 eye(0.0f, 0.0f, 10.0f);
        const Frustum frustum = Frustum::FromMatrix(glm::orthoRH_ZO(-40.0f, 40.0f, -40.0f, 40.0f, 0.1f, 100.0f) *
                                                    glm::lookAt(eye, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f)));
        RenderSystem::Stats stats;   // of the last gather
        const auto drawn = [&](std::vector<RenderSystem::OpaqueDraw>& opaque, std::vector<RenderSystem::TransparentDraw>& blended) {
            stats = {};
            RenderSystem::GatherDraws(registry, meshes, frustum, eye, stats, opaque, blended);
            std::map<entt::entity, uint32_t> ids;
            for (const auto& draw : opaque) ids[draw.entity] = draw.meshID;
            return ids;
        };
        const auto cast = [&]() {
            std::vector<RenderSystem::ShadowCaster> casters;
            RenderSystem::GatherShadowCasters(registry, meshes, textures, casters);
            std::multiset<uint32_t> ids;
            for (const auto& caster : casters) ids.insert(caster.meshID);
            return ids;
        };
        std::vector<RenderSystem::OpaqueDraw> opaque;
        std::vector<RenderSystem::TransparentDraw> blended;

        std::map<entt::entity, uint32_t> ids = drawn(opaque, blended);
        CHECK_MSG(ids[near] == highId && ids[middle] == highId && ids[far] == highId && ids[broken] == highId, "before a choice every unit draws its own mesh");
        CHECK_MSG(stats.lodDrawn0 == 6 && stats.lodDrawn1 == 0 && stats.lodDrawn2 == 0 && stats.lodDrawnFar == 0, "every unit with levels is counted at level 0");

        Lod::Update(registry, glm::vec3(0.0f));
        ids = drawn(opaque, blended);
        CHECK_MSG(ids[near] == highId && ids[middle] == midId && ids[far] == lowId, "three distances, three meshes");
        CHECK_MSG(ids[broken] == midId, "the one usable level of the broken unit");
        CHECK_MSG(blended.size() == 1 && blended[0].mesh == meshes.Get(midId), "the blended pass draws the level's mesh too");
        // Counted by level, blended and opaque: the near unit; the middle, the pane and the broken one; the far one and the rigged one. And the
        // triangles of everything drawn, so what the levels save can be read.
        CHECK_MSG(stats.lodDrawn0 == 1 && stats.lodDrawn1 == 3 && stats.lodDrawn2 == 2 && stats.lodDrawnFar == 0,
                  "levels drawn: " + std::to_string(stats.lodDrawn0) + " " + std::to_string(stats.lodDrawn1) + " " + std::to_string(stats.lodDrawn2));
        uint32_t triangles = blended.empty() ? 0u : blended[0].mesh->indexCount / 3;
        for (const auto& draw : opaque) triangles += draw.indexCount / 3;
        CHECK_MSG(meshes.Get(highId)->indexCount == 768 && meshes.Get(lowId)->indexCount == 18 && stats.lodTriangles == triangles,
                  "the triangles of the meshes drawn: " + std::to_string(stats.lodTriangles));
        for (const auto& draw : opaque) {
            const GpuMesh* mesh = meshes.Get(draw.meshID);
            CHECK_MSG(mesh != nullptr && draw.indexCount == mesh->indexCount && draw.vertexBuffer == mesh->vertexBuffer->GetBuffer(),
                      "a record's buffers and count are the drawn mesh's");
        }
        const std::multiset<uint32_t> casters = cast();
        CHECK_MSG(casters.count(highId) == 1 && casters.count(midId) == 2 && casters.count(lowId) == 1,
                  "the shadow casters are the meshes the scene draws (the pane is blended and casts none)");

        // A level's path edited is read again; a component removed hands the entity back to its own mesh.
        registry.get<LodComponent>(far).levels[0].filePath = mid;
        RenderSystem::SyncResources(registry, meshes, textures, &rigs);
        Lod::Update(registry, glm::vec3(0.0f));
        ids = drawn(opaque, blended);
        CHECK_MSG(ids[far] == midId, "an edited level path is resolved again");

        // The state holds copies of the distances, the unit's rig decision and the unskinned marks, and ids into the registry: each of those inputs resolves it
        // again. A distance edited in the inspector, then put back.
        registry.get<LodComponent>(near).levels[0].distance = 30.0f;   // levels[0] is the low one, authored first
        RenderSystem::SyncResources(registry, meshes, textures, &rigs);
        CHECK_MSG((levelsOf(near) == std::vector<std::pair<uint32_t, float>>{{midId, 8.0f}, {lowId, 30.0f}}), "an edited distance is resolved again");
        registry.get<LodComponent>(near).levels[0].distance = 12.0f;
        // The unit's own file: a mesh with no rig makes the unit unrigged, so the levels the rig refused are taken.
        registry.get<MeshComponent>(rigged).filePath = mid;
        RenderSystem::SyncResources(registry, meshes, textures, &rigs);
        CHECK_MSG(levelsOf(rigged).size() == 4, "a changed file on the unit resolves its levels again: " + std::to_string(levelsOf(rigged).size()));
        registry.get<MeshComponent>(rigged).filePath = "assets/models/bender.gltf";
        RenderSystem::SyncResources(registry, meshes, textures, &rigs);
        // The unskinned mark: without it the crowd rig's level at 3.0 is a skinned one with another rig, and refused.
        registry.get<LodComponent>(rigged).levels[2].unskinned = false;
        RenderSystem::SyncResources(registry, meshes, textures, &rigs);
        CHECK_MSG(levelsOf(rigged).size() == 1 && levelsOf(rigged)[0].second == 4.0f, "a changed unskinned mark is resolved again");
        registry.get<LodComponent>(rigged).levels[2].unskinned = true;
        // A caller that stops having a rig library (the state is not removed first): the unit takes only its unskinned level.
        RenderSystem::SyncResources(registry, meshes, textures, &rigs);
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK_MSG(levelsOf(rigged).size() == 1 && levelsOf(rigged)[0].second == 3.0f, "a caller with no rig library resolves it again");
        RenderSystem::SyncResources(registry, meshes, textures, &rigs);
        // A level mesh hot reloaded (MeshRegistry::Invalidate): the new upload's id, not the one that has no buffers any more.
        CHECK_MSG(meshes.Invalidate("file:" + mid), "the mid level's mesh was cached");
        RenderSystem::SyncResources(registry, meshes, textures, &rigs);
        const uint32_t reloadedMid = meshes.Acquire("", mid);
        CHECK_MSG(reloadedMid != midId && levelsOf(near).size() == 2 && levelsOf(near)[0].first == reloadedMid,
                  "a reloaded level mesh is resolved again");
        registry.remove<LodComponent>(far);
        registry.get<LodComponent>(middle).levels.clear();
        RenderSystem::SyncResources(registry, meshes, textures, &rigs);
        CHECK_MSG(registry.try_get<LodStateComponent>(far) == nullptr && registry.try_get<LodStateComponent>(middle) == nullptr,
                  "a component removed, or left with no levels, takes its state with it");
        Lod::Update(registry, glm::vec3(0.0f));
        ids = drawn(opaque, blended);
        CHECK_MSG(ids[far] == highId && ids[middle] == highId, "and the entity draws its own mesh");
        registry.clear<LodStateComponent>();
        drawn(opaque, blended);
        CHECK_MSG(stats.lodDrawn0 == 0 && stats.lodDrawn1 == 0 && stats.lodDrawn2 == 0 && stats.lodTriangles == 0, "a scene with no levels counts none");

        // A caller with no rig library cannot compare rigs: a rigged unit then takes only its unskinned levels.
        registry.remove<LodStateComponent>(rigged);
        RenderSystem::SyncResources(registry, meshes, textures);
        const auto unchecked = levelsOf(rigged);
        CHECK_MSG(unchecked.size() == 1 && unchecked[0].second == 3.0f, "without a rig library only the unskinned level");
    }
    f.device->GetDevice().destroyDescriptorSetLayout(layout);
}

// HK1. A crowd of 750 two-joint skins is 1,500 matrices, past the 1,024 the palette used to hold. With a budget that fits them the probe (made
// first, so packed LAST) is drawn from a base past 1,024, which only a buffer and a descriptor range of the new size can serve: its two matrices
// move it two units to the right, and the picture must show it there. With the old size the on-screen probe is served first and the others are
// left out, counted.
static void testASkinCrowdFitsTheBudgetAndDrawsPastTheFirstThousandMatrices(DeviceFixture& f) {
    for (const uint32_t budget : {2048u, 1024u}) {
        Supersonic::test::FrameHarness harness(f, 64, 64, vk::SampleCountFlagBits::e1, true, 64, false, nullptr, nullptr, budget);
        entt::registry& registry = harness.Registry();

        const entt::entity probe = registry.create();
        registry.emplace<TransformComponent>(probe);
        registry.emplace<MeshComponent>(probe).filePath = "assets/models/bender.gltf";
        MaterialComponent& material = registry.emplace<MaterialComponent>(probe);
        material.unlit = true;
        material.albedoColor = glm::vec4(1.0f, 0.2f, 0.2f, 1.0f);
        registry.emplace<RenderableComponent>(probe);
        registry.emplace<SkinnedMeshComponent>(probe).jointMatrices.assign(2, glm::mat4(1.0f));
        for (int i = 0; i < 749; ++i) {   // nothing to draw: they only ask for their two matrices
            registry.emplace<SkinnedMeshComponent>(registry.create()).jointMatrices.assign(2, glm::mat4(1.0f));
        }

        CameraComponent camera;
        camera.aspect = 1.0f;
        camera.nearPlane = 0.1f;
        camera.farPlane = 100.0f;
        camera.position = glm::vec3(0.0f, 1.0f, 10.0f);
        camera.front = glm::vec3(0.0f, 0.0f, -1.0f);
        camera.up = glm::vec3(0.0f, 1.0f, 0.0f);
        camera.right = glm::vec3(1.0f, 0.0f, 0.0f);

        // The red channel in the middle (where the probe stands) and at x = +2 (where the matrices will carry it).
        const auto look = [&](double& middle, double& right) {
            harness.Render(camera);
            const Supersonic::test::ImageF picture = harness.SceneHdr();
            middle = Supersonic::test::RegionMean(picture, 31, 28, 33, 36, 0);
            right = Supersonic::test::RegionMean(picture, 46, 28, 48, 36, 0);
        };

        double inPlace = 0.0, away = 0.0;
        look(inPlace, away);
        CHECK_MSG(inPlace > 0.5 && inPlace > away + 0.3, "the model is drawn in the middle, and nothing is at its right");

        registry.get<SkinnedMeshComponent>(probe).jointMatrices.assign(2, glm::translate(glm::mat4(1.0f), glm::vec3(2.0f, 0.0f, 0.0f)));
        double middle = 0.0, right = 0.0;
        look(middle, right);
        CHECK_MSG(right > 0.5 && right > middle + 0.3, "its matrices carry it to the right, so the palette it was served from is the one it reads");

        const RenderSystem::Stats& stats = harness.Renderer().GetRenderStats();
        const int32_t base = registry.get<SkinnedMeshComponent>(probe).paletteBase;
        if (budget == 2048u) {
            CHECK_EQ(stats.skinnedMatrices, 1500u);
            CHECK_EQ(stats.skinnedDropped, 0u);
            CHECK_EQ(base, 1498);
        } else {
            CHECK_EQ(stats.skinnedMatrices, 1024u);
            CHECK_EQ(stats.skinnedDropped, 238u);
            CHECK_EQ(base, 0);   // on screen, so served first
        }
        f.device->GetDevice().waitIdle();
    }
}

// HK1. When the palette is too small, the skins ANY camera of the frame draws are served first: the main view's, an overlay camera's (HP2) and that of a
// picture something shows (HP3). The skin nobody sees was made last, so registry order serves it first and it takes all but one matrix of the room.
static void testAFullPaletteServesEveryCameraThatDraws(DeviceFixture& f) {
    Supersonic::test::FrameHarness harness(f, 64, 64, vk::SampleCountFlagBits::e1, true, 64, false, nullptr, nullptr, 1024);
    entt::registry& registry = harness.Registry();

    // A two-joint model a hundred units to the right of the main view.
    const entt::entity unit = registry.create();
    registry.emplace<TransformComponent>(unit).position = glm::vec3(100.0f, 0.0f, 0.0f);
    registry.emplace<MeshComponent>(unit).filePath = "assets/models/bender.gltf";
    registry.emplace<MaterialComponent>(unit).unlit = true;
    registry.emplace<RenderableComponent>(unit);
    registry.emplace<SkinnedMeshComponent>(unit).jointMatrices.assign(2, glm::mat4(1.0f));
    // Nothing to draw: it only asks for its matrices.
    registry.emplace<SkinnedMeshComponent>(registry.create()).jointMatrices.assign(1023, glm::mat4(1.0f));

    CameraComponent camera;
    camera.aspect = 1.0f;
    camera.nearPlane = 0.1f;
    camera.farPlane = 100.0f;
    camera.position = glm::vec3(0.0f, 1.0f, 10.0f);
    camera.front = glm::vec3(0.0f, 0.0f, -1.0f);
    camera.up = glm::vec3(0.0f, 1.0f, 0.0f);
    camera.right = glm::vec3(1.0f, 0.0f, 0.0f);
    CameraComponent other = camera;
    other.position = glm::vec3(100.0f, 1.0f, 10.0f);
    other.clearMode = CameraClearMode::DepthOnly;

    const auto base = [&](const std::vector<CameraComponent>& overlays) {
        harness.Render(camera, overlays, 1);
        return registry.get<SkinnedMeshComponent>(unit).paletteBase;
    };
    const RenderSystem::Stats& stats = harness.Renderer().GetRenderStats();

    CHECK_MSG(base({}) == -1 && stats.skinnedDropped == 1, "CONTROL: nothing draws it, so registry order leaves it out");
    CHECK_MSG(base({other}) == 0 && stats.skinnedDropped == 1, "an overlay camera draws it, so it is served first and the unseen one is left out");
    CameraComponent blind = other;
    blind.renderLayerMask = 2u;
    CHECK_MSG(base({blind}) == -1, "CONTROL: an overlay that does not draw its layer does not see it");
    registry.get<RenderableComponent>(unit).renderLayers = 2u;
    CHECK_MSG(base({blind}) == 0, "and one that does, does: the unit is on its layer alone");
    registry.get<RenderableComponent>(unit).renderLayers = 1u;

    // A portrait: a camera drawing into a picture, which counts while something on screen shows it.
    const entt::entity portrait = registry.create();
    CameraComponent& lens = registry.emplace<CameraComponent>(portrait, other);
    lens.targetTexture = "portrait";
    lens.targetWidth = 16;
    lens.targetHeight = 16;
    lens.clearMode = CameraClearMode::Colour;
    CHECK_MSG(base({}) == -1, "CONTROL: nothing on screen shows the picture");
    const entt::entity screen = registry.create();
    registry.emplace<TransformComponent>(screen);
    registry.emplace<MeshComponent>(screen).primitiveType = "Quad";
    MaterialComponent& shown = registry.emplace<MaterialComponent>(screen);
    shown.unlit = true;
    shown.albedoTexturePath = "rt:portrait";
    registry.emplace<RenderableComponent>(screen);
    base({});   // the first frame makes the picture
    CHECK_MSG(base({}) == 0 && stats.skinnedDropped == 1, "a picture on screen draws it, so it is served first");
    f.device->GetDevice().waitIdle();
}

// HU13. A trim lets go of the pictures and models nothing names and reads each again, under the same id, on its next use. The oracle for the memory is
// VMA's own count of what is allocated, which the registries' figures must account for to the byte; for "the same picture" it is the image read back.
static void testUnusedTexturesAndMeshesAreLetGoAndComeBackUnderTheSameIds(DeviceFixture& f) {
    const fs::path folder = scratchRoot() / "ledger";
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    const std::string kept = (folder / "kept.png").generic_string();
    const std::string freed = (folder / "freed.png").generic_string();
    const std::string model = (folder / "free.obj").generic_string();
    writeSolidPng(kept, 32, 32, 40);
    writeSolidPng(freed, 64, 64, 200);
    writeTextFile(model, "v 0 0 0\nv 1 0 0\nv 0 2 0\nf 1 2 3\n");

    const auto allocated = [&f] {
        f.device->GetDevice().waitIdle();
        f.device->FlushDeferredDestroys();
        VmaTotalStatistics statistics{};
        vmaCalculateStatistics(f.device->GetAllocator(), &statistics);
        return static_cast<uint64_t>(statistics.total.statistics.allocationBytes);
    };
    const vk::DescriptorSetLayout layout = makeMaterialLayout(f.device->GetDevice());
    {
        TextureRegistry textures(*f.device, f.pool, layout);
        MeshRegistry meshes(*f.device, f.pool);
        const uint32_t keptID = textures.Acquire(kept, true, textures.GetCheckerTexture());
        const uint32_t freedID = textures.Acquire(freed, true, textures.GetCheckerTexture());
        const uint32_t meshID = meshes.Acquire("", model);
        const uint32_t white = textures.GetWhiteTexture();
        CHECK(textures.AcquireMaterialSet(freedID, white, white, white, white));
        CHECK(textures.AcquireMaterialSet(keptID, white, white, white, white));
        CHECK_EQ(textures.MaterialSetsInPool(), size_t{2});
        const auto original = readBack(f, textures.ImageOf(freedID) ? textures.ImageOf(freedID)->GetImage() : vk::Image{}, 64, 64, 0);
        const glm::vec3 boundsMax = meshes.Get(meshID)->boundsMax;
        const uint64_t textureGeneration = textures.Generation();
        const uint64_t meshGeneration = meshes.Generation();

        ResourceSource* const sources[] = {&textures, &meshes};
        ResourceReferences references;
        references.textureIds[keptID] = 1;
        std::vector<ResourceEntry> entries = ResourceLedger::Collect(sources, references);
        uint64_t freedBytes = 0, meshBytes = 0;
        for (const ResourceEntry& entry : entries) {
            if (entry.kind == ResourceKind::Texture && entry.id == freedID) freedBytes = entry.bytes;
            if (entry.kind == ResourceKind::Mesh && entry.id == meshID) meshBytes = entry.bytes;
            if (entry.kind == ResourceKind::Texture && entry.id == white) CHECK(!entry.evictable);
            if (entry.kind == ResourceKind::Mesh && entry.id == meshes.GetCubeMesh()) CHECK(!entry.evictable);
        }
        CHECK(freedBytes >= 64u * 64u * 4u);   // its whole chain, as VMA allocated it
        CHECK(meshBytes > 0);

        const uint64_t before = allocated();
        const TrimResult trimmed = ResourceLedger::Trim(sources, references, ResourceBudget::UnloadUnused());
        CHECK_EQ(trimmed.evicted.size(), size_t{2});
        CHECK_EQ(trimmed.gpuBytesFreed, freedBytes + meshBytes);
        CHECK_EQ(before - allocated(), trimmed.gpuBytesFreed);
        CHECK(textures.IsEvicted(freedID));
        CHECK(!textures.IsEvicted(keptID));   // the control: what is named stays
        CHECK_EQ(textures.MaterialSetsInPool(), size_t{1});   // the set naming the freed picture went back to the pool
        CHECK(meshes.IsEvicted(meshID));
        CHECK(meshes.Get(meshID) && meshes.Get(meshID)->indexCount == 0);
        CHECK(meshes.Get(meshID)->boundsMax == boundsMax);   // what culling and picking read stays
        uint32_t width = 0, height = 0;
        CHECK(textures.PixelSize(freedID, width, height) && width == 64 && height == 64);   // and what a nine-slice is cut against
        CHECK_EQ(textures.Generation(), textureGeneration);   // no id stopped meaning what it meant
        CHECK_EQ(meshes.Generation(), meshGeneration);
        CHECK_EQ(textures.Evictions(), uint64_t{1});
        CHECK_EQ(meshes.Evictions(), uint64_t{1});

        // Asked for again, each comes back under its id, byte for byte.
        CHECK_EQ(textures.Acquire(freed, true, textures.GetCheckerTexture()), freedID);
        CHECK(!textures.IsEvicted(freedID));
        const auto again = readBack(f, textures.ImageOf(freedID) ? textures.ImageOf(freedID)->GetImage() : vk::Image{}, 64, 64, 0);
        CHECK(again == original && again.size() == 64u * 64u * 4u);
        CHECK_EQ(meshes.Acquire("", model), meshID);
        CHECK(meshes.Get(meshID)->indexCount == 3);
        CHECK_EQ(allocated(), before);

        // A material set asked for an evicted picture reads it back first: a game may draw with an id no component holds.
        ResourceLedger::Trim(sources, references, ResourceBudget::UnloadUnused());
        CHECK(textures.IsEvicted(freedID));
        CHECK(textures.AcquireMaterialSet(freedID, white, white, white, white));
        CHECK(!textures.IsEvicted(freedID));

        // A renderable resolved before the trim keeps its ids (they were set by hand: nothing resolves them again), and the sync puts the pictures back under
        // them before the frame is recorded. One switched off waits, and one nothing holds stays out.
        entt::registry registry;
        const entt::entity drawn = registry.create();
        registry.emplace<RenderableComponent>(drawn);
        RenderSystem::SyncResources(registry, meshes, textures);
        const uint32_t otherID = textures.Acquire(kept, false, textures.GetCheckerTexture());
        registry.get<RenderableComponent>(drawn).albedoTextureID = freedID;
        registry.get<RenderableComponent>(drawn).meshID = meshID;
        ResourceLedger::Trim(sources, ResourceReferences{}, ResourceBudget::UnloadUnused());
        CHECK(textures.IsEvicted(freedID) && textures.IsEvicted(otherID) && meshes.IsEvicted(meshID));
        RenderSystem::SyncResources(registry, meshes, textures);
        CHECK(!textures.IsEvicted(freedID));
        CHECK(!meshes.IsEvicted(meshID));
        CHECK(textures.IsEvicted(otherID));
        CHECK_EQ(registry.get<RenderableComponent>(drawn).albedoTextureID, freedID);
        CHECK_EQ(registry.get<RenderableComponent>(drawn).meshID, meshID);

        // Replaced pixels have no file to come back from, so they are not let go.
        const std::array<uint8_t, 4> pixel{1, 2, 3, 255};
        CHECK(textures.ReplaceRGBA(freedID, pixel.data(), 1, 1, true));
        ResourceLedger::Trim(sources, ResourceReferences{}, ResourceBudget::UnloadUnused());
        CHECK(!textures.IsEvicted(freedID));

        // A file invalidated while its picture is out: the holder of the old id draws the slot's neutral, not an exception.
        const uint32_t reloaded = textures.Acquire(kept, true, textures.GetCheckerTexture());
        CHECK_EQ(reloaded, keptID);
        ResourceLedger::Trim(sources, ResourceReferences{}, ResourceBudget::UnloadUnused());
        CHECK(textures.IsEvicted(keptID));
        CHECK(textures.Invalidate(kept));
        CHECK(!textures.IsEvicted(keptID));
        CHECK(textures.AcquireMaterialSet(keptID, white, white, white, white));
        // And a file gone while its picture was out: the next ask is the caller's fallback, as for any missing file, and the old id draws the neutral.
        const uint32_t fresh = textures.Acquire(kept, true, textures.GetCheckerTexture());
        CHECK(fresh != keptID);
        ResourceLedger::Trim(sources, ResourceReferences{}, ResourceBudget::UnloadUnused());
        ResourceLedger::Trim(sources, ResourceReferences{}, ResourceBudget::UnloadUnused());
        fs::remove(kept, ec);
        fs::remove(model, ec);
        CHECK_EQ(textures.Acquire(kept, true, textures.GetCheckerTexture()), textures.GetCheckerTexture());
        CHECK(textures.AcquireMaterialSet(fresh, white, white, white, white));
        CHECK(!textures.IsEvicted(fresh));
        CHECK(meshes.IsEvicted(meshID));
        CHECK_EQ(meshes.Acquire("", model), meshes.GetCubeMesh());
        CHECK(!meshes.IsEvicted(meshID));
    }
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    f.device->GetDevice().destroyDescriptorSetLayout(layout);
}

// HU13. The figures a report prints: the allocator's own count in each heap, and the driver's budget where the device offers VK_EXT_memory_budget.
static void testTheMemoryFiguresAreTheAllocatorsAndTheDrivers(DeviceFixture& f) {
    bool offered = false;
    for (const vk::ExtensionProperties& extension : f.device->GetPhysicalDevice().enumerateDeviceExtensionProperties()) {
        if (std::string(extension.extensionName.data()) == VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) offered = true;
    }
    const bool speaks11 = f.device->GetPhysicalDevice().getProperties().apiVersion >= VK_API_VERSION_1_1 &&
                          f.device->GetInstanceApiVersion() >= VK_API_VERSION_1_1;
    CHECK_EQ(f.device->HasMemoryBudget(), offered && speaks11);

    const auto allocated = [](const MemoryFigures& figures) {
        uint64_t total = 0;
        for (const MemoryHeapFigure& heap : figures.heaps) total += heap.allocatedBytes;
        return total;
    };
    const auto statistics = [&f] {
        VmaTotalStatistics total{};
        vmaCalculateStatistics(f.device->GetAllocator(), &total);
        return static_cast<uint64_t>(total.total.statistics.allocationBytes);
    };
    f.device->GetDevice().waitIdle();
    f.device->FlushDeferredDestroys();
    const MemoryFigures before = f.device->MemoryHeaps();
    CHECK_EQ(before.driverBudget, f.device->HasMemoryBudget());
    CHECK_EQ(before.heaps.size(), size_t{f.device->GetPhysicalDevice().getMemoryProperties().memoryHeapCount});
    bool anyDeviceLocal = false;
    for (const MemoryHeapFigure& heap : before.heaps) {
        anyDeviceLocal = anyDeviceLocal || heap.deviceLocal;
        CHECK(heap.sizeBytes > 0);
        CHECK(heap.budgetBytes > 0);
        CHECK(heap.blockBytes >= heap.allocatedBytes);
    }
    CHECK(anyDeviceLocal);
    CHECK_EQ(allocated(before), statistics());
    {
        const uint64_t size = 8u * 1024u * 1024u;
        VulkanBuffer big(f.device->GetAllocator(), size, vk::BufferUsageFlagBits::eVertexBuffer, VMA_MEMORY_USAGE_GPU_ONLY);
        const MemoryFigures during = f.device->MemoryHeaps();
        CHECK_EQ(allocated(during) - allocated(before), big.GetAllocationBytes());
        CHECK(big.GetAllocationBytes() >= size);
    }
    CHECK_EQ(allocated(f.device->MemoryHeaps()), allocated(before));
}

int main() {
    // The device, or the end of the process with the right verdict (a skip, a failure, a setting that did not
    // take effect, validation required and not loaded): tests/DeviceFixture.hpp, StartDeviceSuite.
    const std::unique_ptr<DeviceFixture> fixture = Supersonic::test::StartDeviceSuite("test_device");

    // The control mode runs instead of the suite, because its whole point is an error the suite must never report.
    if (Supersonic::test::EnvironmentFlag("SUPERSONIC_TEST_SYNC_HAZARD")) return runTheSynchronizationHazardControl(*fixture);

    testTheSceneStagesBudgetFitsThisGpu(*fixture);
    testAnUploadedImageReadsBackWhatWasUploaded(*fixture);
    testAMipChainEndsInTheAverageOfWhatItWasBuiltFrom(*fixture);
    testAReplacedTextureLeavesTheTableTheSizeItWas(*fixture);
    testAPixelSizeIsTheSizeATextureWasUploadedAt(*fixture);
    testANineSliceKeepsItsOwnMeshAndBoundsWhenOnlyItsResolveChanges(*fixture);
    testAMeshKeyUploadedAfterTheFirstSyncIsDrawnThen(*fixture);
    testRemovingANineSliceHandsTheEntityBackToWhatItDrawsWithoutOne(*fixture);
    testAHeightmapTerrainKeepsItsOwnMeshAndHandsBackWhatItDrawsWithoutOne(*fixture);
    testTheGatherHandsTheSortsTheLayerAndTheRankOfEachRenderable(*fixture);
    testTheReferenceScenesWriteTheRecordsTheyWroteBefore(*fixture);
    testAnEmissiveMapTakesTheOverlaySlotOfALitSurface(*fixture);
    testASoilBlendTakesTheFiveSlots(*fixture);
    testASoilBlockDoesNothingToAMeshOfSeveralSurfaces(*fixture);
    testARefusedUploadDoesNotStealTheFallbackImage(*fixture);
    testAReplacedMeshKeepsItsId(*fixture);
    testAHostVisibleMeshIsWrittenWithoutWaitingOnTheQueue(*fixture);
    testThePipelineCacheWritesAFileAndReadsItBack(*fixture);
    testADeferredDestroyWaitsForTheFrameItWasQueuedOn(*fixture);
    testTheOverlayPipelineFollowsTheSceneSetTheDeviceChose(*fixture);
    testAnUploadWithAnOffsetWritesThereAndRefusesPastTheEnd(*fixture);
    testTheSettingsCheckCanTellASettingThatDidNotTakeEffect(*fixture);
    testDebugUtilsIsRequestedOnlyWhenAskedAndOffered(*fixture);
    testAnEditedTextureMeshAndHdriAreReadAgainAfterInvalidation(*fixture);
    testAnEnvironmentLoadedInTheBackgroundArrivesLaterAsTheSynchronousOneWould(*fixture);
    testAnEnvironmentBakedAheadIsAdoptedAndNotBakedAgain(*fixture);
    testAPrefetchedPictureAndModelAreInstalledAsThoseReadOnTheMainThreadAre(*fixture);
    testAPrefetchedPictureTheDeviceRefusesKeepsTheConsumersOwnFallback(*fixture);
    testALevelOfDetailIsResolvedAndBothGathersDrawTheMeshForTheDistance(*fixture);
    testASkinCrowdFitsTheBudgetAndDrawsPastTheFirstThousandMatrices(*fixture);
    testAFullPaletteServesEveryCameraThatDraws(*fixture);
    testUnusedTexturesAndMeshesAreLetGoAndComeBackUnderTheSameIds(*fixture);
    testTheMemoryFiguresAreTheAllocatorsAndTheDrivers(*fixture);

    // Everything above ran under whatever validation layers the build asked for
    // (SUPERSONIC_ENABLE_VALIDATION), whose callback only COUNTS errors - it is the
    // engine's main that turns the count into an exit code. This suite has no main of
    // the engine's, so it asks. Zero in a build with no layers, trivially, and the line
    // it prints says so (and SUPERSONIC_REQUIRE_VALIDATION refuses such a build outright).
    Supersonic::test::CheckValidationSilent();
    std::error_code swept;
    fs::remove_all(scratchRoot(), swept);

    // The floor is the count UNDER the validation layers: one check (that a build with no layers, asked for nothing, requests no debug
    // extension) exists only without them, so the suite makes 141 checks in a tree with none and 140 in the validation tree. S15's review pass
    // set 141 from the first and `tools/check.sh validation` failed it as "skipped work" at 140; a floor that one of the two legs cannot reach
    // is not a floor. The same holds for the compact scene set: its legs make no colour check where no sky is drawn (the HDRI case's, S31), so the floor is the
    // count of the validation tree on the compact set. Measured at the review pass of S31 (GCC 13.3, Release, lavapipe): 164 with no layers, 159 with no layers
    // and SUPERSONIC_TEST_COMPACT_SCENE=1; the layers take one off each (163 and 158), which was the floor. X4 step 3's prefetch case adds 26 checks to every leg
    // and its closing pass four more, the mesh cache's Invalidate (measured with no layers, GCC 13.3, Release, lavapipe: 194 plain and 189 with
    // SUPERSONIC_TEST_COMPACT_SCENE=1, 194 with SUPERSONIC_TEST_VULKAN_1_0=1); the layers take one off the compact one, 188, which was the floor. The review pass's case of a picture the device
    // refuses (finding 6) adds nine to every leg and the answers of `Prewarm` (what the sweep and the mutants asked for) five more (measured the same way, GCC 13.3, Release, lavapipe:
    // 208 plain, 203 with SUPERSONIC_TEST_COMPACT_SCENE=1, 208 with SUPERSONIC_TEST_VULKAN_1_0=1), so the floor is 202. Those cases have no check that depend on the layers or
    // the scene set, so the one the layers take off is the same one; the validation tree itself was NOT built or run at this pass (it needs a tree of its own).
    // S25 step 4's case of the heightmap terrain through the real mesh registry adds eleven checks to every leg (measured the same way, GCC 13.3, Release, lavapipe: 219 plain,
    // 214 with SUPERSONIC_TEST_COMPACT_SCENE=1, 219 with SUPERSONIC_TEST_VULKAN_1_0=1), none of which depends on the layers or the scene set, so the floor is 213.
    // HK3's level of detail case adds nineteen (measured with no layers, GCC 13.3, Release, lavapipe: 248 with it and 229 without), none of which depends on
    // the layers or the scene set, so the floor is 232.
    // S21 A2's case of the environment loaded in the background adds 70 checks, five of them of the sky's colour, which the compact scene set does not make, so
    // the floor rises by 65.
    // HU13's case of the registries letting go and reading back adds fifty, none of which depends on the layers or the scene set, so the floor rises to 356;
    // its memory figures add eight and three a heap, so eleven at least: 367.
    return ::test::summary("test_device", 367);
}

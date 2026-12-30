#pragma once

// A whole scene through the real renderer, in a test process: tier B of the GPU-pass
// test harness (GpuHarness.hpp is tier A, one pass at a time).
//
// A FrameHarness is built on a DeviceFixture and holds what the app holds to draw a
// frame - the swapchain on the fixture's hidden window, a VulkanRenderer, a
// VulkanOffscreen scene target - and a registry the test fills. Render() runs the part
// of the app's frame a picture depends on (world transforms, resource sync, DrawFrame)
// and Composited() / SceneHdr() read the result back. The test then holds those pixels
// against a CPU ORACLE with a tolerance (see GpuHarness.hpp for why never a recorded
// value).
//
// WHAT IT IS NOT. It is not the app: no input, no simulation, no clock, no ImGui frame
// (DrawFrame is handed null draw data, which its swapchain pass guards), no editor
// camera. The camera is the test's and fixed; a test that wants a tick count steps the
// registry itself. Nothing the simulation hashes is read from, or written by, a picture.
//
// COST. The renderer compiles about twenty-five pipelines from SPIR-V when it is built
// (a quarter of a second on lavapipe, GCC 13.3, Mesa 25.2: the scene pipeline's four
// blend variants are 40 ms each and everything else a few), so the cases that can share a
// harness should: build one and clear the registry between them (ResetScene). A case that
// needs a different one (another sample count, a target that is not readable) builds its
// own, after the first is gone. The pipeline cache the renderer writes goes to a file of
// this harness's own under the temp directory, never the working directory's cache/, which
// a developer's editor reads, and the harness removes it once the renderer that wrote it
// has been destroyed (CachePath() says where).
//
// WHAT THE SPIKE FOUND (whether a renderer can be built and driven inside a test
// process was unverified when this was written, and it can):
//   - DrawFrame takes null draw data with no NewImGuiFrame: the swapchain pass guards
//     on it, and the ImGui backend's state is made by the renderer's constructor.
//   - A second renderer can be built after the first is torn down, in one process: ImGui's
//     global context is made and destroyed with each. test_gpupass builds several in turn.
//   - The renderer's pipeline cache path was hardwired relative to the working directory
//     (`cache/pipeline_cache.bin`), which for a suite is the repository root: so it is a
//     constructor parameter now (VulkanRenderer's `pipelineCachePath`), and this names a
//     file of its own. The renderer SAVES that file as it is destroyed, so the harness
//     cannot remove it from its own destructor body (the renderer is a member and goes
//     after the body): a member declared before the renderer does. A constructor that
//     throws part-way destroys the members already made in the same order, so that is
//     covered by the same rule (checked once by hand, not by a standing case: an engine
//     constructor that throws leaks the Vulkan objects it had made, which is not a harness
//     test's to hold).
//   - DrawFrame does not push the scene's look to the composite; the app does, every
//     frame, from the registry's RenderSettings (applyRenderSettings below). Without it
//     a DisplayEncoded scene is tone mapped as if it were linear radiance.
//   - The HDR scene image and the composited image are both left in
//     eShaderReadOnlyOptimal by a frame, which is what the readers are given.
//   - The scene image's usage is chosen when the image is made, and the target's
//     constructor makes it before a caller can ask for anything: SetSceneReadable
//     therefore rebuilds the target when it changes the setting.

#include "GpuHarness.hpp"

#include "imgui.h"

#include "core/Components.hpp"
#include "core/Decals.hpp"
#include "core/EnvironmentSettings.hpp"
#include "core/Light2D.hpp"
#include "core/RenderSettings.hpp"
#include "core/RenderSystem.hpp"
#include "core/ScreenOverlay.hpp"
#include "core/SurfaceClock.hpp"
#include "core/TransformSystem.hpp"
#include "core/WorldShapes.hpp"
#include "renderer/PostPlan.hpp"
#include "renderer/ScreenCapture.hpp"
#include "renderer/VulkanOffscreen.hpp"
#include "renderer/VulkanRenderer.hpp"
#include "renderer/VulkanSwapchain.hpp"

#include <entt/entt.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace Supersonic::test {

class FrameHarness {
public:
    // `samples` caps the scene target's multisampling (the device's best up to it:
    // lavapipe offers 1x and 4x). `shadowResolution` is the renderer's shadow map size;
    // small, because nothing here looks at a shadow map and a default one is megabytes.
    FrameHarness(DeviceFixture& fixture, uint32_t width, uint32_t height,
                 vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e1, bool sceneReadable = true,
                 uint32_t shadowResolution = 64, bool swapchainReadable = false, const ShadowMapSizes* shadowSizes = nullptr,
                 const ShadowCasterBudget* shadowBudget = nullptr,
                 uint32_t skinPaletteMatrices = VulkanRenderer::kDefaultSkinPaletteMatrices)
        : m_fixture(fixture) {
        // `swapchainReadable` (S13): the window's images can be copied from, so a case can read what the ImGui pass drew (VulkanRenderer::CaptureSwapchainThisFrame).
        m_swapchain = std::make_unique<VulkanSwapchain>(*fixture.device, *fixture.window, swapchainReadable);
        // `shadowSizes` (HK5) gives each kind of shadow map its own size, in place of shadowResolution; `shadowBudget` (HK8) how many lamps may cast;
        // `skinPaletteMatrices` (HK1) the joint palette's size.
        if (shadowBudget != nullptr) {
            const ShadowMapSizes sizes = shadowSizes != nullptr ? *shadowSizes : ShadowSettings::Resolve(shadowResolution, 0);
            m_renderer = std::make_unique<VulkanRenderer>(*fixture.device, *m_swapchain, *fixture.window, VulkanRenderer::UiStyleCallback{},
                                                          sizes, *shadowBudget, m_cacheFile.Path(), skinPaletteMatrices);
        } else {
            m_renderer = shadowSizes != nullptr
                             ? std::make_unique<VulkanRenderer>(*fixture.device, *m_swapchain, *fixture.window,
                                                                VulkanRenderer::UiStyleCallback{}, *shadowSizes, m_cacheFile.Path(),
                                                                skinPaletteMatrices)
                             : std::make_unique<VulkanRenderer>(*fixture.device, *m_swapchain, *fixture.window,
                                                                VulkanRenderer::UiStyleCallback{}, shadowResolution, m_cacheFile.Path(),
                                                                skinPaletteMatrices);
        }
        // The renderer's ImGui context would otherwise read and rewrite the imgui.ini of wherever the suite is run from: a developer's editor layout.
        ImGui::GetIO().IniFilename = nullptr;

        // The target is built the way the app builds it (SupersonicApp.cpp): the cache first,
        // so its bloom chain compiles from it; readable before the first resize, because the
        // usage is chosen when the image is made.
        m_offscreen = std::make_unique<VulkanOffscreen>(*fixture.device, width, height, samples);
        m_offscreen->SetPipelineCache(m_renderer->GetPipelineCache());
        if (sceneReadable) m_offscreen->SetSceneReadable(true);
        m_renderer->SetOffscreenRenderPass(m_offscreen->GetRenderPass(), m_offscreen->GetSampleCount());
        // As the app does: labels wherever the instance has VK_EXT_debug_utils (the validation layers want it, so every device
        // suite in the validation tree records them, and the layers see an end with no begin; that they nest is counted by
        // test_gpupass).
        m_renderer->SetDebugLabels(fixture.context->HasDebugUtils());

        publishContext();
    }

    ~FrameHarness() {
        // Everything the GPU may still be using, before it goes: the offscreen target hands a
        // descriptor back to ImGui's backend, which the renderer owns, so it is destroyed
        // first (members go in reverse order of declaration, as the app's do).
        m_fixture.device->GetDevice().waitIdle();
        m_registry.clear();
        // The pipeline cache file is NOT removed here: the renderer saves it as it is destroyed, which is after this
        // body. m_cacheFile, the first member, goes last (see PipelineCacheFile).
    }

    FrameHarness(const FrameHarness&) = delete;
    FrameHarness& operator=(const FrameHarness&) = delete;

    entt::registry& Registry() { return m_registry; }
    const std::string& CachePath() const { return m_cacheFile.Path(); }
    VulkanRenderer& Renderer() { return *m_renderer; }
    VulkanSwapchain& Swapchain() { return *m_swapchain; }
    VulkanOffscreen& Offscreen() { return *m_offscreen; }
    ScreenOverlay& Overlay() { return m_overlay; }
    WorldShapes& Shapes() { return m_shapes; }
    uint32_t Width() const { return m_offscreen->GetWidth(); }
    uint32_t Height() const { return m_offscreen->GetHeight(); }

    // Draws `frames` frames of the registry through `camera`. Each is what the app does
    // between the simulation and the readback: world transforms, the sync that gives
    // every renderable its GPU mesh and texture, and DrawFrame. More than one frame is
    // for a scene that needs it (a texture's first use is uploaded in the frame that
    // asks), never for averaging: the picture of a still scene is the same every frame.
    void Render(const CameraComponent& camera, int frames = 1) { Render(camera, {}, frames); }

    // The same with views drawn over the camera's own (HP2), each a camera as CameraViews::ComposeOverlays makes them.
    void Render(const CameraComponent& camera, const std::vector<CameraComponent>& overlays, int frames) {
        for (int i = 0; i < frames; ++i) {
            m_offscreen->ApplyPendingResize();
            applyRenderSettings();
            TransformSystem::UpdateWorldTransforms(m_registry);
            RenderSystem::SyncResources(m_registry, m_renderer->GetMeshRegistry(), m_renderer->GetTextureRegistry(), nullptr,
                                        m_renderer->GetSurfaceShaders());
            m_renderer->DrawFrame(m_registry, *m_offscreen, nullptr, camera, overlays);
        }
        // The readers below wait; this is for a caller that reads through another path.
        m_fixture.device->GetDevice().waitIdle();
    }

    // The composited picture: tone mapped and encoded (or, in a DisplayEncoded scene,
    // clamped), with the screen overlay over it. R8G8B8A8Unorm, as --screenshot reads it
    // (ScreenCapture::ReadRgba), alpha as the composite wrote it.
    Image8 Composited() {
        std::vector<uint8_t> rgba;
        std::string error;
        if (!ScreenCapture::ReadRgba(*m_fixture.device, m_fixture.pool, m_offscreen->GetPresentedImage(), Width(),
                                     Height(), rgba, error)) {
            throw std::runtime_error("FrameHarness::Composited: " + error);
        }
        return ToRgba8(rgba, Width(), Height());
    }

    // The scene target before the composite: linear radiance in a LinearHdr scene, so a
    // value above 1.0 is still above 1.0 here. Needs the target built readable (the
    // constructor's `sceneReadable`, the default); the resolve image when multisampled.
    ImageF SceneHdr() {
        const vk::Image image = m_offscreen->GetSceneImage();
        if (!image) throw std::runtime_error("FrameHarness::SceneHdr: no scene image");
        // The scene render pass leaves it in shader-read, for the bloom chain to sample.
        const std::vector<uint8_t> raw = ReadImage(m_fixture, image, VulkanOffscreen::kColorFormat, Width(), Height(),
                                                   vk::ImageLayout::eShaderReadOnlyOptimal);
        return ToFloat16x4(raw, Width(), Height());
    }

    // An empty scene again: no entities, and the context entries the renderer reads put
    // back as a fresh scene has them (the scene's look and environment, and the runtime-only
    // 2D light state a case may have set). The renderer, the target and every pipeline stay.
    void ResetScene() {
        m_fixture.device->GetDevice().waitIdle();
        m_registry.clear();
        m_registry.ctx().erase<RenderSettings>();
        m_registry.ctx().erase<EnvironmentSettings>();
        m_registry.ctx().erase<Light2DShadowMask>();
        m_registry.ctx().erase<Light2DEye>();
        m_registry.ctx().erase<Light2DAlphaTest>();
        m_registry.ctx().erase<DecalPool>();
        m_overlay.Clear();
        m_shapes.Clear();
        publishContext();
    }

private:
    // The scene's look, handed to the pass that applies it, as the app does every frame (SupersonicApp.cpp, "The
    // scene's look"): DrawFrame reads RenderSettings for the clear colour, the fog and the sky, but the composite's
    // encoding, exposure and bloom are the target's, set from outside. Left out, a DisplayEncoded scene is tone mapped
    // as if it were linear radiance and no test of display values could pass.
    void applyRenderSettings() {
        BloomPass* bloom = m_offscreen->GetBloom();
        if (bloom == nullptr) return;
        const auto* clock = m_registry.ctx().find<SurfaceClock>();
        bloom->SetSettings(PostSettingsFor(m_registry.ctx().find<RenderSettings>(), clock != nullptr ? clock->real : 0.0,
                                           Accessibility::Of(m_registry).colourVision));
    }

    // What the app publishes into the registry's context for the renderer and the
    // systems to find (SupersonicApp.cpp, near "WorldShapes*"): pointers into things this
    // object owns, which outlive any scene.
    void publishContext() {
        m_registry.ctx().insert_or_assign<WorldShapes*>(&m_shapes);
        m_registry.ctx().insert_or_assign<ScreenOverlay*>(&m_overlay);
        m_registry.ctx().insert_or_assign<UIImageStore*>(&m_renderer->GetUIImageStore());
        m_registry.ctx().insert_or_assign<MeshRegistry*>(&m_renderer->GetMeshRegistry());
        m_registry.ctx().insert_or_assign<TextureRegistry*>(&m_renderer->GetTextureRegistry());
    }

    // Where the renderer's pipeline cache is saved, and the owner of removing it. DECLARED FIRST, so it is destroyed
    // LAST: after the renderer, whose PipelineCache writes the file in its destructor. A constructor that throws
    // part-way destroys the members already made in the same order, so this covers that too.
    class PipelineCacheFile {
    public:
        PipelineCacheFile() : m_path(ownName()) {}
        ~PipelineCacheFile() {
            std::error_code ec;
            std::filesystem::remove(m_path, ec);
            std::filesystem::remove(m_path + ".tmp", ec);   // the save writes this first and renames it
        }
        PipelineCacheFile(const PipelineCacheFile&) = delete;
        PipelineCacheFile& operator=(const PipelineCacheFile&) = delete;
        const std::string& Path() const { return m_path; }

    private:
        // A path of this harness's own in the temp directory: the default is relative to the working directory, which
        // for a suite is the repository root, where a developer's editor keeps the one that matters (cache/ is
        // ignored by git, and shared by every run).
        static std::string ownName() {
            static std::atomic<unsigned> counter{0};
            return (std::filesystem::temp_directory_path() /
                    ("supersonic-frameharness-" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                     std::to_string(counter.fetch_add(1)) + ".cache"))
                .string();
        }

        std::string m_path;
    };

    PipelineCacheFile m_cacheFile;
    DeviceFixture& m_fixture;
    std::unique_ptr<VulkanSwapchain> m_swapchain;
    std::unique_ptr<VulkanRenderer> m_renderer;
    std::unique_ptr<VulkanOffscreen> m_offscreen;
    ScreenOverlay m_overlay;
    WorldShapes m_shapes;
    entt::registry m_registry;
};

} // namespace Supersonic::test
